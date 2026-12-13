// Host check for the FreeInk binding: runs real app binaries against a
// recording DrawTarget. Usage: test_host hello oob lightsout dice sudoku drawtest asynctest home (.bin)
#include <algorithm>
#include <cassert>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <tuple>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

#include <openssl/evp.h>
#include <openssl/pkcs12.h>
#include <openssl/x509.h>

#include "../host/DesktopServices.h"
#include "../host/Manifest.h"
#include "../host/Snapshot.h"
#include "../host/TraceTarget.h"
#include "../sdk/dessen_abi.h"
#include "DessenFreeInk.h"
#include "DessenServices.h"

using namespace freeink::ui;

static uint8_t mem[64 * 1024];
static uint8_t mem2[64 * 1024]; // a second app for the async-path test

// A network service that always parks (returns kPending) and completes after a
// fixed number of poll()s, writing a canned response. Exercises the kBusy path
// without a real network — the app (asynctest) can't tell it was delayed.
// Its download answers 401, which the binding, not the service, makes
// DSN_ERR_DENIED.
struct ParkingNet : dessen::Services {
  int ticks = 3;
  int countdown = 0;
  uint8_t* resp = nullptr;
  uint32_t cap = 0;
  int polls = 0;
  dessen::ResponseHead* head = nullptr;
  bool download = false;
  int netStart(const char*, const uint8_t*, uint32_t, uint8_t* r, uint32_t c) override {
    resp = r;
    cap = c;
    download = false;
    countdown = ticks;
    return dessen::kPending;
  }
  int downloadStart(const dessen::Download&, dessen::ResponseHead& h) override {
    head = &h;
    download = true;
    starts++;
    countdown = starts == 4 ? 1000 : ticks;  // the last runs on until the app ends
    moves = 0;
    cancelled = false;
    return dessen::kPending;
  }
  // A background download moves 10 bytes of 100 at each poll it is still
  // running at; a cancel ends it at the next poll.
  int starts = 0, moves = 0, cancels = 0;
  bool cancelled = false, moved = false;
  bool downloadMoved(uint32_t& received, uint32_t& total) override {
    if (!moved) return false;
    moved = false;
    received = 10u * static_cast<uint32_t>(moves), total = 100;
    return true;
  }
  void downloadCancel() override {
    cancels++;
    cancelled = true;
  }
  int poll() override {
    polls++;
    if (download && cancelled) return DSN_ERR_CANCELLED;
    if (--countdown > 0) {
      moves++, moved = true;
      return dessen::kPending;
    }
    if (download) {
      head->status(401);
      head->header("WWW-Authenticate", "Basic realm=\"t\"");
      return DSN_ERR_IO;
    }
    static const uint8_t canned[] = {0x00, 0xC8, 0x00, 0x00, 'r', 'e', 'a', 'd', 'y'}; // 200, "ready"
    if (sizeof canned > cap) return DSN_ERR_TOO_BIG;
    memcpy(resp, canned, sizeof canned);
    return 5; // body length
  }
};

// Reports a desktop refuses: anything but kind, label, key=value lines of
// printable text within the limits (sdk/dessen_abi.h).
static void testDescribe(dessen::DesktopServices& svc) {
  const Rect r{0, 0, 10, 10};
  const auto says = [&](const std::string& s) {
    return svc.describe(r, reinterpret_cast<const uint8_t*>(s.data()), static_cast<uint32_t>(s.size()));
  };
  assert(says("text") == 0 && says("text\n") == 0 && says("text\nHello") == 0 && says("progress\n\nvalue=3") == 0);
  assert(says("") == DSN_ERR_INVALID);                                // no kind
  assert(says("Text") == DSN_ERR_INVALID);                            // not a word
  assert(says("two words") == DSN_ERR_INVALID);
  assert(says(std::string(DSN_DESCRIBE_WORD_MAX + 1, 'k')) == DSN_ERR_INVALID);
  assert(says(std::string(DSN_DESCRIBE_WORD_MAX, 'k')) == 0);
  assert(says("text\nbad\tlabel") == DSN_ERR_INVALID);                // a control byte
  assert(says("text\n" + std::string(DSN_DESCRIBE_LABEL_MAX + 1, 'a')) == DSN_ERR_INVALID);
  assert(says("text\n" + std::string(DSN_DESCRIBE_LABEL_MAX, 'a')) == 0);
  assert(says("text\nx\nnovalue") == DSN_ERR_INVALID);               // not key=value
  assert(says("text\nx\nBad=1") == DSN_ERR_INVALID);
  assert(says("text\nx\na=1\na=2") == DSN_ERR_INVALID);               // a key twice
  assert(says("text\nx\na=" + std::string(DSN_DESCRIBE_VALUE_MAX + 1, 'v')) == DSN_ERR_INVALID);
  std::string many = "list\nx";
  for (int i = 0; i <= DSN_DESCRIBE_PROPS_MAX; ++i) many += "\nk" + std::to_string(i) + "=1";
  assert(says(many) == DSN_ERR_INVALID);                              // one property too many
  std::string big = "text\n" + std::string(150, 'a');  // every part within its limit, the whole over 512
  for (int i = 0; i < 4; ++i) big += "\nk" + std::to_string(i) + "=" + std::string(90, 'v');
  assert(big.size() > DSN_DESCRIBE_MAX && says(big) == DSN_ERR_INVALID);
  assert(says(big.substr(0, big.size() - 30)) == 0);
  assert(says("text\nbell\x07") == DSN_ERR_INVALID && says("text\nx\na=del\x7f") == DSN_ERR_INVALID);
  assert(svc.describe(r, nullptr, 16) == DSN_ERR_INVALID);            // a buffer outside the app
  assert(says(std::string("text\0x", 6)) == DSN_ERR_INVALID);          // a NUL inside
}

static void testAsync(const char* appPath) {
  FILE* f = fopen(appPath, "rb");
  assert(f && "asynctest.bin missing");
  const uint32_t n = static_cast<uint32_t>(fread(mem2, 1, sizeof mem2, f));
  fclose(f);
  ParkingNet net;
  dessen::FreeInkHost host;
  assert(host.load(mem2, n, sizeof mem2));
  host.setServices(&net);
  TraceTarget target;
  DeviceContext dev;
  dev.width = 400;
  dev.height = 300;
  InputSnapshot none, back, confirm;
  back.back = true, confirm.confirm = true;
  int busyTicks = 0;
  dessen::State st = dessen::State::Running;
  // The app checks the rest itself; it ends while its last background
  // download runs, on Back.
  const auto run = [&](const InputSnapshot& end) {
    for (int i = 0; i < 200; i++) {
      const bool last = net.starts == 4 && st == dessen::State::Waiting;
      assert(!last || host.downloadRunning());
      st = host.step(target, dev, last ? end : none);
      if (st == dessen::State::Busy) busyTicks++;
      if (st != dessen::State::Running && st != dessen::State::Waiting && st != dessen::State::Busy) break;
    }
  };
  run(back);
  assert(st == dessen::State::Exited);
  assert(host.exitCode() == 0);    // app validated the canned response
  assert(busyTicks >= 2);          // it really parked across ticks
  assert(net.polls >= 3);
  assert(net.cancels == 2);        // download_cancel, then the exit
  assert(host.load(mem2, n, sizeof mem2));
  assert(host.responseHead().status() == 0 && !host.downloadRunning());  // a new app hears nothing of the last one's
  // Opening a book stops it too.
  net = ParkingNet();
  st = dessen::State::Running;
  run(confirm);
  assert(st == dessen::State::Launch && host.launch() == dessen::Launch::Reader && net.cancels == 2);
}

// Round-trips a PKCS#12 through DesktopServices::pkcs12Parse and checks the blob
// layout (u16 key length, PKCS#8 key DER, X.509 cert DER).
static void testPkcs12() {
  EVP_PKEY* key = EVP_RSA_gen(1024);
  assert(key);
  X509* cert = X509_new();
  ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
  X509_gmtime_adj(X509_getm_notBefore(cert), 0);
  X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
  X509_set_pubkey(cert, key);
  X509_NAME* name = X509_get_subject_name(cert);
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("t"), -1, -1, 0);
  X509_set_issuer_name(cert, name);
  assert(X509_sign(cert, key, EVP_sha256()));
  PKCS12* p12 = PKCS12_create("pw", "f", key, cert, nullptr, 0, 0, 0, 0, 0);
  assert(p12);
  uint8_t* der = nullptr;
  const int dl = i2d_PKCS12(p12, &der);
  assert(dl > 0);

  dessen::DesktopServices svc(".");
  uint8_t blob[4096];
  int bl = svc.pkcs12Parse(der, dl, "pw", blob, sizeof blob);
  assert(bl > 4);
  const uint32_t keyLen = blob[0] << 8 | blob[1];
  assert(2 + keyLen < static_cast<uint32_t>(bl));
  const uint8_t* kp = blob + 2;
  EVP_PKEY* reKey = d2i_AutoPrivateKey(nullptr, &kp, keyLen);
  assert(reKey); // the key DER re-parses
  const uint8_t* cp = blob + 2 + keyLen;
  X509* reCert = d2i_X509(nullptr, &cp, bl - 2 - keyLen);
  assert(reCert); // the cert DER re-parses
  // wrong password is refused
  assert(svc.pkcs12Parse(der, dl, "wrong", blob, sizeof blob) < 0);

  EVP_PKEY_free(reKey);
  X509_free(reCert);
  OPENSSL_free(der);
  PKCS12_free(p12);
  X509_free(cert);
  EVP_PKEY_free(key);
}

static uint32_t readApp(const char* path) {
  FILE* f = fopen(path, "rb");
  assert(f && "app binary missing");
  const size_t n = fread(mem, 1, sizeof mem, f);
  fclose(f);
  return static_cast<uint32_t>(n);
}

// image_draw: apps/imagedraw.c on a copy of apps/imagetest, drawn through
// FreeInk's framebuffer: each picture where the call put it, cut to the
// screen and the app's clip; the desktop decodes a picture once for the
// same path, box and file.
static void testImageDraw(const char* app) {
  namespace fs = std::filesystem;
  std::string prefix = (fs::temp_directory_path() / "dessen-imagedraw-XXXXXX").string();
  assert(mkdtemp(prefix.data()));
  for (const auto& entry : fs::directory_iterator("apps/imagetest")) fs::copy(entry.path(), prefix);
  DeviceContext screen;
  screen.width = 480, screen.height = 800;
  TraceTarget target;
  Snapshot picture(480, 800);
  target.also = &picture.target;
  dessen::DesktopServices services(prefix);
  dessen::FreeInkHost host;
  host.setServices(&services);
  InputSnapshot none;
  assert(host.load(mem, readApp(app), sizeof mem));
  while (host.step(target, screen, none) == dessen::State::Running) {}
  assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
  fs::remove_all(prefix);
  const auto inked = [&](int x, int y) { return !(picture.fb[y * picture.rowBytes + x / 8] & (0x80 >> (x % 8))); };
  // The 60 x 90 PNG at 10,20: black then white in its top 60 rows.
  assert(inked(10, 20) && inked(39, 79) && !inked(40, 20) && !inked(69, 79) && !inked(9, 20) && !inked(10, 19));
  // Centred in 120 x 90 at 100: from 130, with paper either side.
  assert(!inked(129, 30) && inked(130, 30) && inked(159, 30) && !inked(160, 30));
  // The JPEG fitted to 20 x 30, centred in 30 x 30 at 240: from 245.
  assert(!inked(244, 25) && inked(246, 25) && !inked(262, 25));
  // Across the right edge at 450: its black half fills the last 30 columns.
  for (int x = 450; x < 480; x++) assert(inked(x, 210) && !inked(x, 199));
  // Under the clip of rows 400 to 439: drawn at 380, only those rows show.
  for (int x = 10; x < 70; x++) assert(!inked(x, 399) && inked(x, 400) == (x < 40) && !inked(x, 445));
  // Over black: the white half painted white, or (transparent) left black.
  for (int y = 110; y < 170; y++) {
    assert(inked(310, y) && !inked(345, y) && !inked(359, y) && inked(360, y));
    assert(inked(390, y) && inked(425, y) && inked(439, y));
  }
  // The progressive JPEG, decoded at an eighth and smoothed up as a device
  // does: only its corners are sure. The JPEG at 120 x 180: black left, white
  // right, its grey dithered to near half ink.
  assert(inked(11, 121) && !inked(28, 121));
  assert(inked(104, 124) && inked(150, 220) && !inked(170, 220) && !inked(215, 124));
  int grey = 0;
  for (int y = 242; y < 300; y++)
    for (int x = 100; x < 220; x++) grey += inked(x, y);
  assert(grey * 100 / (58 * 120) >= 30 && grey * 100 / (58 * 120) <= 70);
  // One picture is kept: decoded were note.jpg, interlaced.png, the PNG at
  // 60 x 90 and 120 x 90, the JPEG, the PNG at 60 x 90 again (at the edge),
  // the progressive JPEG, the JPEG at 120 x 180 and /swap.img twice; the
  // clipped one was kept and drawn over black.
  assert(services.pictureDecodes == 10);
}

static void testDesktopStorage() {
  namespace fs = std::filesystem;
  std::string prefix = (fs::temp_directory_path() / "dessen-storage-XXXXXX").string();
  assert(mkdtemp(prefix.data()));
  const fs::path base = prefix, storage = base / "storage", fixtures = base / "fixtures";
  fs::create_directory(storage);
  fs::create_directories(fixtures / "example.test");
  fs::create_directory_symlink(fixtures, storage / "redirect");
  fs::create_symlink(fixtures / "example.test" / "book", storage / "link");

  dessen::DesktopServices service(storage.string(), "/app", fixtures.string());
  dessen::DesktopServices fixtureWriter(fixtures.string());
  const uint8_t original[] = {1, 2, 3};
  const uint8_t replacement[128] = {};
  uint8_t output[sizeof replacement];
  assert(service.fsWrite("/saved", original, sizeof original) == 0);
  assert(fixtureWriter.fsWrite("/example.test/book", replacement, sizeof replacement) == 0);
  assert(service.fsRead("/link", output, sizeof output) == DSN_ERR_IO);
  assert(service.fsWrite("/redirect/untouched", original, sizeof original) == DSN_ERR_IO);
  assert(!fs::exists(fixtures / "untouched"));
  assert(service.fetchStart("https://example.test/book", "/link") == DSN_ERR_IO);
  assert(dessen::DesktopServices("").fsRead("/saved", output, sizeof output) == DSN_ERR_UNAVAILABLE);

  struct rlimit oldLimit;
  assert(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
  const struct rlimit shortLimit{16, oldLimit.rlim_max};
  const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
  assert(oldHandler != SIG_ERR && setrlimit(RLIMIT_FSIZE, &shortLimit) == 0);
  assert(service.fsWrite("/saved", replacement, sizeof replacement) == DSN_ERR_IO);
  assert(service.fetchStart("https://example.test/book", "/saved") == DSN_ERR_IO);
  assert(setrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
  std::signal(SIGXFSZ, oldHandler);
  assert(service.fsRead("/saved", output, sizeof output) == sizeof original);
  assert(memcmp(output, original, sizeof original) == 0);
  assert(std::distance(fs::directory_iterator(storage), fs::directory_iterator()) == 3);
  assert(service.fetchStart("https://example.test/book", "/saved") == sizeof replacement);
  assert(service.fsRead("/saved", output, sizeof output) == sizeof replacement);

  // A URL's fixture file has the characters Windows forbids in a file name as
  // %XX, so fixtures check out anywhere; the URL's own characters never name it.
  const auto fixture = [&](const char* name, const char* text) {
    FILE* file = fopen((fixtures / "example.test" / name).c_str(), "wb");
    assert(file && fputs(text, file) >= 0 && fclose(file) == 0);
  };
  fixture("export-link%3Ftz=0", "query");
  fixture("a%3Ab%2Ac%22d%3Ce%3Ef%7Cg%5Ch%09i", "forbidden");
  fixture("plain?tz=0", "unencoded");
  uint8_t answer[64];
  const auto get = [&](const char* url) {
    const std::string head = std::string("GET ") + url + "\n";
    const int len = service.netStart(head.c_str(), nullptr, 0, answer, sizeof answer);
    return len < 0 ? std::to_string(len) : std::string(reinterpret_cast<char*>(answer) + 4, len); // after the status
  };
  assert(get("https://example.test/export-link?tz=0") == "query");
  assert(get("https://example.test/a:b*c\"d<e>f|g\\h\ti") == "forbidden");
  assert(get("https://example.test/plain?tz=0") == std::to_string(DSN_ERR_IO));
  assert(service.fetchStart("https://example.test/export-link?tz=0", "/query") == 5);
  fs::remove_all(base);
}

// The host's data comes from the storage root by one rule: .dessen/shelf.tsv,
// when there is one, is the shelf; without it the fixtures stay. The opened
// books (a progress) are the recents and come first; a bad line is refused
// with its number, before anything is replaced.
static void testShelfFile() {
  namespace fs = std::filesystem;
  std::string prefix = (fs::temp_directory_path() / "dessen-shelf-XXXXXX").string();
  assert(mkdtemp(prefix.data()));
  const fs::path root = prefix;
  const auto write = [&](const std::string& text) {
    FILE* file = fopen((root / ".dessen" / "shelf.tsv").c_str(), "wb");
    assert(file && fwrite(text.data(), 1, text.size(), file) == text.size() && fclose(file) == 0);
  };
  std::string error;
  dessen::DesktopServices none(""), bare(root.string());
  const std::string recents = none.recentsFixture, added = none.addedFixture;
  assert(none.readHostData(error) && bare.readHostData(error) && error.empty());
  assert(bare.recentsFixture == recents && bare.addedFixture == added);

  fs::create_directory(root / ".dessen");
  write("");
  dessen::DesktopServices empty(root.string());
  char row[DSN_SHELF_RECORD_MAX];
  assert(empty.readHostData(error));
  assert(empty.recentShelf(0, 1, row, sizeof row) == 0 && empty.recents(row, sizeof row) == 0);

  // The longest record a shelf holds, among an added book, a blank entry and
  // a second opened one: opened first, in the file's order.
  const std::string longest = "/" + std::string(DSN_BOOK_PATH_MAX - 1, 'p') + "\t" + std::string(255, 't') + "\t" +
                              std::string(255, 'a');
  write("/books/added.epub\tAdded\tA. Writer\t-1\n" + longest + "\t100\n\n/books/b.epub\tB\t\t0");
  dessen::DesktopServices shelf(root.string());
  assert(shelf.readHostData(error));
  assert(shelf.recentsFixture == longest + "\t100\n/books/b.epub\tB\t\t0\n");
  std::vector<std::string> rows;
  for (int index = 0;; ++index) {
    const int len = shelf.recentShelf(index, 1, row, sizeof row);
    if (len <= 0) break;
    rows.emplace_back(row, len);
  }
  assert(rows.size() == 4 && rows[0] == longest + "\t-1\n" && rows[1] == "/books/b.epub\tB\t\t-1\n");
  assert(rows[2] == "/books/added.epub\tAdded\tA. Writer\t-1\n" && rows[3] == "\n");
  assert(shelf.bookProgress("/books/b.epub") == 0 && shelf.bookProgress("/books/added.epub") == -1);

  // Each of these is refused, naming its line; the fixtures stay as they were.
  const char* bad[] = {"/books/a.epub Title Author 5",         "/books/a.epub\tTitle\tAuthor",
                       "/books/a.epub\tT\tA\t5\textra",        "books/a.epub\tT\tA\t5",
                       "\tT\tA\t5",                            "/books/a.epub\tT\tA\t101",
                       "/books/a.epub\tT\tA\t-2",                "/books/a.epub\tT\tA\tfive",
                       "/books/a.epub\tT\tA\t5\r"};
  for (const char* line : bad) {
    write("/books/fine.epub\tFine\tWriter\t5\n" + std::string(line) + "\n");
    dessen::DesktopServices refused(root.string());
    error.clear();
    assert(!refused.readHostData(error) && refused.recentsFixture == recents);
    assert(error.find(".dessen/shelf.tsv:2: a book is path<TAB>title<TAB>author<TAB>progress") != std::string::npos);
  }
  for (const std::string& line : {"/" + std::string(DSN_BOOK_PATH_MAX, 'p') + "\tT\tA\t5",
                                  "/b\t" + std::string(256, 't') + "\tA\t5", "/b\tT\t" + std::string(256, 'a') + "\t5"}) {
    write(line);
    dessen::DesktopServices refused(root.string());
    assert(!refused.readHostData(error) && error.find("shelf.tsv:1:") != std::string::npos);
  }
  fs::remove(root / ".dessen" / "shelf.tsv");
  fs::create_directory(root / ".dessen" / "shelf.tsv");
  dessen::DesktopServices folder(root.string());
  assert(!folder.readHostData(error) && error.find("shelf.tsv: not a file") != std::string::npos);
  fs::remove_all(root);
}

// DESSEN_COVERS' fake covers are the widest an app takes: 3:4, as tall as
// asked, refused when they do not fit.
static void testFakeCovers() {
  dessen::DesktopServices services("");
  uint8_t cover[1024];
  assert(services.bookCover("/books/dune.epub", 92, cover, sizeof cover) == 0);
  services.fakeCovers = true;
  assert(services.bookCover("/books/dune.epub", 92, cover, sizeof cover) == 4 + 9 * 92);
  assert((cover[0] | cover[1] << 8) == 69 && (cover[2] | cover[3] << 8) == 92);
  assert(services.bookCover("/books/dune.epub", 200, cover, sizeof cover) == DSN_ERR_TOO_BIG);
}

static void testHome(const char* path) {
  using Host = dessen::FreeInkHost;
  using State = dessen::State;
  struct HomeServices : dessen::DesktopServices {
    HomeServices() : DesktopServices("") {}
    int recentShelf(uint32_t first, uint32_t count, char* out, uint32_t cap) override {
      if (failAt == first) {
        memset(out, '?', cap);
        return DSN_ERR_IO;
      }
      return DesktopServices::recentShelf(first, count, out, cap);
    }
    uint32_t failAt = UINT32_MAX;
  } services;
  const std::string openedFixture = services.recentsFixture;
  const std::string addedFixture = services.addedFixture;
  char shelfRow[DSN_SHELF_RECORD_MAX];
  const int n = services.recentShelf(0, 1, shelfRow, sizeof shelfRow);
  assert(n > 0 && std::string(shelfRow, n) == "/books/dune.epub\tDune\tFrank Herbert\t-1\n");
  services.recentsFixture.clear();
  services.addedFixture.clear();
  const std::string longPath = "/" + std::string(254, 'd') + "/" + std::string(250, 'b') + ".epub";
  assert(longPath.size() == DSN_BOOK_PATH_MAX);
  for (int i = 1; i <= 65; ++i) {
    const std::string book = i == 65 ? longPath : "/books/" + std::to_string(i) + ".epub";
    services.addedFixture += book + "\tBook " + std::to_string(i) + "\t" + std::string(120, 'a') + "\t-1\n";
  }

  Host host;
  host.setServices(&services);
  TraceTarget target;
  DeviceContext dev;
  dev.width = 479;
  dev.height = 480;
  InputSnapshot none, next, confirm;
  next.next = true;
  confirm.confirm = true;
  auto wait = [&](InputSnapshot input, Host::Swipe swipe = Host::SwipeNone) {
    target.ops.clear();
    auto state = host.step(target, dev, input, swipe);
    while (state == State::Running) state = host.step(target, dev, none);
    assert(state == State::Waiting);
  };
  auto shows = [&](const std::string& text) {
    for (const auto& op : target.ops)
      if (op.find(text) != std::string::npos) return true;
    return false;
  };
  auto load = [&] {
    assert(host.load(mem, readApp(path), sizeof mem));
    wait(none);
  };

  load();
  assert(shows(" 1-2"));
  wait(none, Host::SwipeUp);
  assert(shows(" 3-4"));
  wait(none, Host::SwipeDown);
  assert(shows(" 1-2"));
  InputSnapshot edge;
  edge.touchReleased = true;
  edge.touchX = 478;
  edge.touchY = 450;
  assert(host.step(target, dev, edge) == State::Launch);
  assert(host.launch() == dessen::Launch::Home && host.launchHomeDest() == DSN_HOME_SETTINGS);

  load();
  for (int i = 0; i < 64; ++i) wait(next);
  assert(shows(" Book 65") && shows(" 65") && !shows(" 63-64"));
  wait(next);
  assert(host.step(target, dev, confirm) == State::Launch);
  assert(host.launchPath() == longPath);

  services.addedFixture.insert(0, "\n\n");
  load();
  assert(shows(" 1-2") && !shows(" Book "));
  wait(none, Host::SwipeUp);
  assert(shows(" 3-4") && shows(" Book 1"));

  services.addedFixture.erase(0, 2);
  services.failAt = 2;
  load();
  wait(none, Host::SwipeUp);
  assert(host.step(target, dev, confirm) == State::Launch);
  assert(std::string(host.launchPath()) == "/books/1.epub");
  services.failAt = UINT32_MAX;

  services.recentsFixture = openedFixture;
  services.addedFixture = addedFixture;
  load();
  assert(shows(" Dune") && shows("37%") && shows(" Hyperion") && !shows(" Neuromancer"));
  wait(none, Host::SwipeUp);
  assert(shows(" Neuromancer") && !shows(" Dune"));
  assert(host.step(target, dev, confirm) == State::Launch);
  assert(std::string(host.launchPath()) == "/books/neuromancer.epub");

  services.recentsFixture.resize(services.recentsFixture.find('\n') + 1);
  services.failAt = 0;
  load();
  assert(shows(" Dune") && !shows(" Neuromancer"));
  services.failAt = UINT32_MAX;
  wait(none, Host::SwipeUp);
  assert(shows(" Dune") && shows(" Neuromancer"));

  services.recentsFixture = openedFixture;
  services.addedFixture.clear();
  load();
  assert(shows(" Dune") && shows(" Hyperion"));
  wait(none, Host::SwipeUp);
  assert(host.step(target, dev, confirm) == State::Launch);
  assert(std::string(host.launchPath()) == "/books/dune.epub");
}

// The manifest's "requires": what the launcher checks before offering an app.
static void testManifest() {
  using dessen::meets;
  using dessen::parseRequires;
  unsigned needs = 7;
  assert(parseRequires(R"({"title":"Sudoku","description":"x"})", needs) && needs == 0);
  assert(parseRequires(R"({"requires": [ ]})", needs) && needs == 0);
  assert(parseRequires(R"({"title":"Sketch","requires": ["touch"]})", needs) && needs == dessen::NeedTouch);
  assert(parseRequires("{\"requires\":\n [\"touch\" , \"buttons\"]}", needs) &&
         needs == (dessen::NeedTouch | dessen::NeedButtons));
  // The word in a description, even quoted, is not the key.
  assert(parseRequires(R"({"description":"it \"requires\" nothing"})", needs) && needs == 0);
  // Malformed: not an array, not strings, unterminated, escapes, empty words.
  for (const char* bad : {R"({"requires":"touch"})", R"({"requires":[1]})", R"({"requires":["touch")",
                          R"({"requires":["to\uch"]})", R"({"requires":[""]})", R"({"requires":["touch",]})"})
    assert(!parseRequires(bad, needs));
  assert(parseRequires(R"({"requires":["psram"]})", needs) && needs == dessen::NeedPsram);
  // A board meets what it has; nobody meets what this host does not know.
  assert(meets(0, false, true, false) && meets(0, true, false, false));
  assert(!meets(dessen::NeedTouch, false, true, true) && meets(dessen::NeedTouch, true, false, false));
  assert(!meets(dessen::NeedButtons, true, false, true) &&
         meets(dessen::NeedButtons | dessen::NeedTouch, true, true, false));
  assert(!meets(dessen::NeedPsram, true, true, false) && meets(dessen::NeedPsram, false, false, true));
  assert(parseRequires(R"({"requires":["stylus"]})", needs) && !meets(needs, true, true, true));
}

// Keeps what the binding handed downloadStart, fetchStart or textInputStart,
// and answers with `reply`.
struct Recorder : dessen::Services {
  std::string method, url, dest, prompt, initial;
  uint32_t cap = 0;
  int inputs = 0;
  int textInputStart(const char* label, const char* text, uint32_t len, char*, uint32_t room) override {
    inputs++;
    prompt = label, initial.assign(text ? text : "", len), cap = room;
    return reply;
  }
  std::vector<std::pair<std::string, std::string>> headers;
  uint32_t bodyLen = 0;
  const uint8_t* body = nullptr;
  int calls = 0, fetches = 0, status = 0, reply = 7;
  int fetchStart(const char* address, const char* path) override {
    fetches++;
    url = address, dest = path;
    return reply;
  }
  int downloadStart(const dessen::Download& download, dessen::ResponseHead& head) override {
    calls++;
    method = download.method, url = download.url, dest = download.dest, bodyLen = download.bodyLen;
    body = download.body;
    headers.clear();
    download.eachHeader([&](const char* name, const char* value) { headers.emplace_back(name, value); });
    if (status) head.status(status);
    return reply;
  }
};

// text_input_with opens the keyboard on the app's text, cut to what the
// answer can hold; text_input opens it empty.
static void testTextInput() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  uint8_t out[4] = {};
  const std::string text = "abcdef";
  host.beginTextInput("Name", reinterpret_cast<const uint8_t*>(text.data()), 6, out, sizeof out);
  assert(rec.prompt == "Name" && rec.initial == "abcd" && rec.cap == 4 && host.exitCode() == 7);
  host.beginTextInput("Name", reinterpret_cast<const uint8_t*>(text.data()), 2, out, sizeof out);
  assert(rec.initial == "ab");
  host.beginTextInput("Name", nullptr, 0, out, sizeof out);
  assert(rec.initial.empty() && rec.inputs == 3);
}

// The binding checks a download's request text by net_request's rules and
// hands the firmware its parts; fetch_to_sd stays the firmware's fetchStart.
static void testRequests() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  const auto send = [&](const std::string& text, const std::string& body = "", const std::string& dest = "/b") {
    const auto bytes = [](const std::string& part) { return reinterpret_cast<const uint8_t*>(part.data()); };
    host.beginDownload(bytes(text), static_cast<uint32_t>(text.size()), bytes(body), static_cast<uint32_t>(body.size()),
                       bytes(dest), static_cast<uint32_t>(dest.size()));
    return host.exitCode();  // x[10], the call's result
  };
  using Pairs = std::vector<std::pair<std::string, std::string>>;
  assert(send("POST https://a.test/token\r\nAuthorization: Bearer t\r\nX-Two:\t two\r\nEmpty:\r\n\r\n", "a=1") == 7);
  assert(rec.method == "POST" && rec.url == "https://a.test/token" && rec.dest == "/b" && rec.bodyLen == 3);
  assert((rec.headers == Pairs{{"Authorization", "Bearer t"}, {"X-Two", "two"}, {"Empty", ""}}));
  assert(send("GET https://a.test/x") == 7 && rec.method == "GET" && rec.url == "https://a.test/x");
  assert(rec.headers.empty());
  assert(send("GET https://a.test/y\nAccept: */*\n") == 7 && (rec.headers == Pairs{{"Accept", "*/*"}}));
  assert(send("GET https://a.test/y\nContent: a\nHos: b\n") == 7);  // only the four whole names are refused
  assert((rec.headers == Pairs{{"Content", "a"}, {"Hos", "b"}}));
  const int calls = rec.calls;
  for (const char* bad : {"PUT https://a.test/x", "GET", "GET ", "get https://a.test/x", "GET https://a.test/ x",
                          "GET https://a.test/\x7f", "GET https://a.test/x\nHost: a.test",
                          "GET https://a.test/x\nhOsT: a",
                          "GET https://a.test/x\nConnection: close", "GET https://a.test/x\nContent-Length: 3",
                          "GET https://a.test/x\nTransfer-Encoding: chunked", "GET https://a.test/x\nNo colon",
                          "GET https://a.test/x\n: empty name", "GET https://a.test/x\nTwo words: x",
                          "GET https://a.test/x\nA: bell\x07", "GET https://a.test/x\n\nA: after a blank line"})
    assert(send(bad) == DSN_ERR_INVALID);
  assert(send(std::string("GET https://a.test/x\0", 21)) == DSN_ERR_INVALID);
  assert(send("GET https://a.test/x", "a body") == DSN_ERR_INVALID);  // a GET sends none
  assert(send("GET https://a.test/x", "", "/../x") == DSN_ERR_INVALID);
  assert(send("GET https://a.test/" + std::string(1006, 'p')) == DSN_ERR_INVALID);  // 1025 bytes
  assert(rec.calls == calls);
  assert(send("GET https://a.test/" + std::string(1005, 'p')) == 7 && rec.calls == calls + 1);  // 1024


  // A refusal after a 401 or 403 is the binding's DSN_ERR_DENIED; a Cancel stays one.
  for (auto [status, reply, want] : {std::tuple{401, DSN_ERR_IO, DSN_ERR_DENIED}, {403, DSN_ERR_IO, DSN_ERR_DENIED},
                                     {404, DSN_ERR_IO, DSN_ERR_IO}, {401, DSN_ERR_CANCELLED, DSN_ERR_CANCELLED},
                                     {0, DSN_ERR_IO, DSN_ERR_IO}, {200, 9, 9}}) {
    rec.status = status, rec.reply = reply;
    assert(send("GET https://a.test/x") == want);
  }

  // fetch_to_sd reaches fetchStart with the app's URL and dest, never
  // downloadStart; its result is the firmware's (a 401 is not made
  // DSN_ERR_DENIED), and it leaves no head, not even the last download's.
  rec.status = 401, rec.reply = DSN_ERR_IO;
  assert(send("GET https://a.test/x") == DSN_ERR_DENIED && host.responseHead().status() == 401);
  const int downloads = rec.calls;
  const std::string url = "https://a.test/book";
  host.beginFetch(reinterpret_cast<const uint8_t*>(url.data()), static_cast<uint32_t>(url.size()),
                  reinterpret_cast<const uint8_t*>("/book"), 5);
  assert(host.exitCode() == DSN_ERR_IO && rec.fetches == 1 && rec.url == url && rec.dest == "/book");
  assert(rec.calls == downloads && host.responseHead().status() == 0);
  rec.reply = 7;
  for (uint32_t length : {1024u, 1025u}) {  // fetchStart's URL buffer holds 1024 bytes
    const std::string longest = "https://a.test/" + std::string(length - 15, 'p');
    const auto* bytes = reinterpret_cast<const uint8_t*>(longest.data());
    host.beginFetch(bytes, length, reinterpret_cast<const uint8_t*>("/b"), 2);
    assert(host.exitCode() == (length == 1024 ? 7 : DSN_ERR_INVALID));
  }
  assert(rec.fetches == 2 && rec.calls == downloads);
}

// download_start: the checks of http_request_to_sd, its body copied (the app
// runs on and may reuse its buffer), a host that answers at once heard as an
// end, and download_status and download_cancel with nothing running.
static void testBackground() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  uint8_t progress[8];
  const auto start = [&](const std::string& text, const std::string& body) {
    host.beginBackground(reinterpret_cast<const uint8_t*>(text.data()), static_cast<uint32_t>(text.size()),
                         reinterpret_cast<const uint8_t*>(body.data()), static_cast<uint32_t>(body.size()),
                         reinterpret_cast<const uint8_t*>("/b"), 2);
    return host.exitCode();
  };
  assert(host.downloadStatus(progress, sizeof progress) == DSN_ERR_UNAVAILABLE);  // none started
  const std::string body(1024, 'q');
  assert(start("POST https://a.test/t", body) == 0 && rec.calls == 1 && rec.bodyLen == 1024);
  assert(rec.body != reinterpret_cast<const uint8_t*>(body.data()) && !memcmp(rec.body, body.data(), 1024));
  // Answered at once (7 bytes): not running, its end kept, the bytes as received.
  assert(!host.downloadRunning() && host.downloadStatus(progress, sizeof progress) == 7);
  assert(progress[0] == 7 && progress[4] == 7);
  assert(start("POST https://a.test/t", body + "q") == DSN_ERR_TOO_BIG && rec.calls == 1);
  assert(start("GET https://a.test/t", "a body") == DSN_ERR_INVALID && rec.calls == 1);
  assert(start("GET https://a.test/t\nHost: x", "") == DSN_ERR_INVALID && rec.calls == 1);
  rec.status = 403, rec.reply = DSN_ERR_IO;  // a refusal the head explains: DENIED, as for http_request_to_sd
  assert(start("GET https://a.test/t", "") == 0 && host.downloadStatus(progress, sizeof progress) == DSN_ERR_DENIED);
  rec.status = 0, rec.reply = DSN_ERR_UNAVAILABLE;  // no network: nothing started, said at once
  assert(start("GET https://a.test/t", "") == DSN_ERR_UNAVAILABLE);
  host.beginDownloadCancel();  // none runs: the last end, at once
  assert(host.exitCode() == DSN_ERR_DENIED);
}

static std::string headOf(const dessen::ResponseHead& head, uint32_t cap = DSN_RESPONSE_HEAD_MAX) {
  std::vector<uint8_t> out(cap);
  const int len = head.copyTo(out.data(), cap);
  return len < 0 ? std::to_string(len) : std::string(out.begin(), out.begin() + len);
}

// The head's text is the binding's: one format whatever a firmware's client.
static void testResponseHead() {
  dessen::ResponseHead head;
  assert(headOf(head) == std::to_string(DSN_ERR_UNAVAILABLE));  // nothing asked
  head.begin();
  head.header("Early", "x");  // before any answer: nothing to add it to
  assert(headOf(head) == std::to_string(DSN_ERR_UNAVAILABLE));
  head.status(99);
  assert(headOf(head) == std::to_string(DSN_ERR_UNAVAILABLE));
  head.status(301);
  head.header("Location", "https://b.test/");
  head.status(200);  // the redirect's answer is dropped: the last answer is the head
  head.header("Content-Type", "text/html; charset=utf-8");
  head.header("Bad Name", "x");
  head.header("X-Bell", "a\x07");
  head.header("X:Colon", "x");
  head.header("", "x");
  head.header("Set-Cookie", "a=1");
  head.header("set-cookie", "b=2");
  const std::string want = "200\r\ncontent-type: text/html; charset=utf-8\r\nset-cookie: a=1\r\nset-cookie: b=2\r\n";
  assert(headOf(head) == want);
  assert(headOf(head, 5) == "200\r\n" && headOf(head, 4) == std::to_string(DSN_ERR_TOO_BIG));
  assert(headOf(head, 45) == "200\r\ncontent-type: text/html; charset=utf-8\r\n");  // whole lines only
  assert(headOf(head, 44) == "200\r\n");
  head.status(600);  // not a status: the answer stays
  assert(headOf(head) == want);
  head.begin();  // the next request
  assert(headOf(head) == std::to_string(DSN_ERR_UNAVAILABLE));

  head.status(200);
  const std::string value(100, 'v');
  int kept = 0;
  for (int i = 0; i < 40; i++) head.header(("h" + std::to_string(i)).c_str(), value.c_str());
  const std::string full = headOf(head);
  for (size_t at = 0; (at = full.find("\r\n", at)) != std::string::npos; at += 2) kept++;
  assert(full.size() <= DSN_RESPONSE_HEAD_MAX && full.size() > DSN_RESPONSE_HEAD_MAX - 110);
  assert(full.compare(full.size() - 2, 2, "\r\n") == 0 && kept == 20);  // the status and 19 headers
  head.header("x", "y");  // once one is cut, the head ends: no later, shorter line
  assert(headOf(head) == full);
}

// The desktop answers from fixtures as a server would: .require's headers or
// a 401, .headers given back, a download saved only for a 2xx.
static void testHttpFixtures() {
  namespace fs = std::filesystem;
  std::string prefix = (fs::temp_directory_path() / "dessen-http-XXXXXX").string();
  assert(mkdtemp(prefix.data()));
  const fs::path base = prefix, storage = base / "storage", fixtures = base / "fixtures";
  fs::create_directory(storage);
  fs::create_directories(fixtures / "a.test");
  const auto file = [&](const char* name, const char* text) {
    FILE* out = fopen((fixtures / "a.test" / name).c_str(), "wb");
    assert(out && fputs(text, out) >= 0 && fclose(out) == 0);
  };
  file("book", "the book");
  file("book.require", "Authorization: Bearer right\n");
  file("book.headers", "WWW-Authenticate: Bearer realm=\"a\"\nContent-Type: application/epub+zip\n");
  file("gone", "x");
  file("gone.status", "410");
  dessen::DesktopServices service(storage.string(), "/app", fixtures.string());
  dessen::ResponseHead head;
  uint8_t saved[16];
  // A download's answer comes in steps: the head, then a quarter of the body
  // at each poll, each reported by downloadMoved.
  std::vector<std::pair<uint32_t, uint32_t>> moves;
  const auto finish = [&](int code) {
    moves.clear();
    for (int steps = 0; code == dessen::kPending && steps < 10; steps++) {
      code = service.poll();
      uint32_t received = 0, total = 0;
      if (service.downloadMoved(received, total)) moves.emplace_back(received, total);
    }
    return code;
  };
  const auto download = [&](const char* headers, const char* dest) {
    head.begin();
    return finish(
        service.downloadStart(dessen::Download{"GET", "https://a.test/book", headers, nullptr, 0, dest}, head));
  };
  assert(download("", "/none") == DSN_ERR_IO && !fs::exists(storage / "none"));
  assert(headOf(head) ==
         "401\r\nwww-authenticate: Bearer realm=\"a\"\r\ncontent-type: application/epub+zip\r\n");
  assert(download("authorization\0Bearer wrong\0", "/none") == DSN_ERR_IO && head.status() == 401);
  assert(download("Authorization\0Bearer right\0", "/book") == 8 && head.status() == 200);
  assert(service.fsRead("/book", saved, sizeof saved) == 8);
  using Moves = std::vector<std::pair<uint32_t, uint32_t>>;
  assert((moves == Moves{{0, 8}, {2, 8}, {4, 8}, {6, 8}}));  // the end is poll()'s
  // .stall: the answer stops there for good, until it is cancelled; nothing kept.
  file("book.stall", "5");
  head.begin();
  assert(service.downloadStart(dessen::Download{"GET", "https://a.test/book", "Authorization\0Bearer right\0",
                                                nullptr, 0, "/stalled"}, head) == dessen::kPending);
  assert(finish(dessen::kPending) == dessen::kPending && service.downloadStalled());
  assert((moves == Moves{{0, 8}, {2, 8}, {4, 8}, {5, 8}}));
  service.downloadCancel();
  assert(!service.downloadStalled() && service.poll() == DSN_ERR_CANCELLED && !fs::exists(storage / "stalled"));
  fs::remove(fixtures / "a.test" / "book.stall");
  // A chunked answer says no size.
  file("book.headers", "Transfer-Encoding: chunked\n");
  assert(download("Authorization\0Bearer right\0", "/book") == 8 && (moves.front() == std::pair{0u, 0u}));
  head.begin();
  assert(service.downloadStart(dessen::Download{"GET", "https://a.test/gone", "", nullptr, 0, "/gone"}, head) ==
         DSN_ERR_IO);
  assert(head.status() == 410 && !fs::exists(storage / "gone"));
  head.begin();  // no fixture: no answer at all, so no head
  assert(service.downloadStart(dessen::Download{"GET", "https://a.test/absent", "", nullptr, 0, "/absent"}, head) ==
         DSN_ERR_IO);
  assert(head.status() == 0 && !fs::exists(storage / "absent"));

  // net_request reads the same fixtures as before: .status only.
  uint8_t answer[64];
  const auto get = [&](const char* text) {
    const int len = service.netStart(text, nullptr, 0, answer, sizeof answer);
    return len < 0 ? len : answer[0] << 8 | answer[1];
  };
  assert(get("GET https://a.test/book\n") == 200);
  assert(get("GET https://a.test/gone\n") == 410);
  assert(get("GET https://a.test/absent\n") == DSN_ERR_IO);
  fs::remove_all(base);
}

int main(int argc, char** argv) {
  assert(argc == 10);
  DeviceContext screen;
  screen.width = 480, screen.height = 800;
  TraceTarget target;
  dessen::FreeInkHost host;
  InputSnapshot none;

  // hello: draws, asks for a refresh, then blocks until an event arrives.
  assert(host.load(mem, readApp(argv[1]), sizeof mem));
  assert(host.step(target, screen, none) == dessen::State::Running); // yielded at refresh
  assert(host.takeRefreshRequest() && !host.takeRefreshRequest());
  assert(host.step(target, screen, none) == dessen::State::Waiting);
  assert((target.ops == std::vector<std::string>{"fill 0,0 480x800 c1", "text 40,60 Hello from dessen",
                                                 "text 40,100 Press any button"}));
  const uint64_t idle = host.vm().icount;
  assert(host.step(target, screen, none) == dessen::State::Waiting); // no input: nothing runs
  assert(host.vm().icount == idle && target.ops.size() == 3);

  InputSnapshot back;
  back.back = true;
  assert(host.step(target, screen, back) == dessen::State::Exited);
  assert(host.exitCode() == DSN_EV_BACK);

  using Host = dessen::FreeInkHost;
  for (auto dir : {std::pair{Host::SwipeUp, DSN_EV_SWIPE_UP}, {Host::SwipeDown, DSN_EV_SWIPE_DOWN},
                   {Host::SwipeLeft, DSN_EV_SWIPE_LEFT}, {Host::SwipeRight, DSN_EV_SWIPE_RIGHT}}) {
    assert(host.load(mem, readApp(argv[1]), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    assert(host.step(target, screen, none, dir.first) == dessen::State::Exited);
    assert(host.exitCode() == dir.second);
  }
  for (bool left : {true, false}) {
    assert(host.load(mem, readApp(argv[1]), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    InputSnapshot snap;
    snap.swipeLeft = left;
    snap.swipeRight = !left;
    assert(host.step(target, screen, snap) == dessen::State::Exited);
    assert(host.exitCode() == (left ? DSN_EV_SWIPE_LEFT : DSN_EV_SWIPE_RIGHT));
  }

  // oob: a sandbox escape attempt ends as a fault, not a crash.
  assert(host.load(mem, readApp(argv[2]), sizeof mem));
  assert(host.step(target, screen, none) == dessen::State::Faulted);
  assert(host.vm().fault_addr == 0x10000000u);

  // lightsout: a tap inside the grid counts as one move and is redrawn.
  assert(host.load(mem, readApp(argv[3]), sizeof mem));
  while (host.step(target, screen, none) == dessen::State::Running) {}
  target.ops.clear();
  InputSnapshot tap;
  tap.touchReleased = true;
  tap.touchX = 240;
  tap.touchY = 280;
  while (host.step(target, screen, tap) == dessen::State::Running) tap = none;
  assert(host.state() == dessen::State::Waiting && host.takeRefreshRequest());
  bool counted = false;
  for (const auto& op : target.ops) counted |= op.find("Moves 1") != std::string::npos;
  assert(counted);

  // dice: tapping the d4 with the random source pinned to its maximum rolls a 4.
  assert(host.load(mem, readApp(argv[4]), sizeof mem));
  host.setRandom([]() -> uint32_t { return 0xffffffffu; });
  while (host.step(target, screen, none) == dessen::State::Running) {}
  assert(target.lines > 20); // the polyhedral outlines
  target.ops.clear();
  tap.touchReleased = true;
  tap.touchX = 72; // centre of the first die on a 480-wide screen
  tap.touchY = 112;
  while (host.step(target, screen, tap) == dessen::State::Running) tap = none;
  bool rolledFour = false;
  for (const auto& op : target.ops) rolledFour |= op.find("d4=4") != std::string::npos;
  assert(rolledFour);

  // sudoku: generation spans many budget slices, then the puzzle has 30 clues
  // (51 empty), and filling a cell from the number pad leaves 50.
  assert(host.load(mem, readApp(argv[5]), sizeof mem));
  host.setRandom(nullptr);
  target.ops.clear();
  int slices = 0;
  while (host.step(target, screen, none) == dessen::State::Running) slices++;
  assert(host.state() == dessen::State::Waiting && slices > 2);
  const auto shows = [&](const char* text) {
    for (const auto& op : target.ops)
      if (op.find(text) != std::string::npos) return true;
    return false;
  };
  assert(shows("51 cells left"));
  // 480x800: cell 49, grid_x 19, pad_w 44, pad_y 503. Find an empty cell by
  // tapping cells until a pad press changes the count.
  bool filled = false;
  for (int c = 0; c < 81 && !filled; c++) {
    for (int press = 0; press < 2; press++) {
      InputSnapshot t;
      t.touchReleased = true;
      t.touchX = static_cast<int16_t>(press ? 19 + 22 : 19 + (c % 9) * 49 + 24);
      t.touchY = static_cast<int16_t>(press ? 503 + 22 : 48 + (c / 9) * 49 + 24);
      target.ops.clear();
      while (host.step(target, screen, t) == dessen::State::Running) t = none;
    }
    filled = shows("50 cells left");
  }
  assert(filled);

  // drawtest: every drawing call reaches the target with clipped, unpacked
  // arguments, and bad input is refused (the app checks the return values).
  for (bool can : {true, false}) {
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    target.canClip = can, target.recordLines = true;
    while (host.step(target, screen, none) == dessen::State::Running) {}
    const auto follows = [&](std::vector<std::string> run) {
      for (size_t i = 0; i + run.size() <= target.ops.size(); i++)
        if (std::equal(run.begin(), run.end(), target.ops.begin() + static_cast<long>(i))) return true;
      return false;
    };
    const std::string back = "clip 0,0 32767x32767";
    if (can) {
      // A target that clips gets the shape under a clip of what shows, cut a
      // little outside the safe area: past the reach of its curve and stroke
      // (twice the radius, plus the stroke, plus 2), so what shows is the
      // whole shape's, and the SDK never walks far off the panel. A line is
      // cut half its brush plus 2 out, rounded to nearest from its own ends;
      // a triangle 4 out, as a fan.
      assert(follows({"clip 0,0 40x40", "stroke -5,-5 45x45 w3", back}));
      assert(follows({"clip 0,0 480x800", "line -3,-2 - 482,748 w2", back}));
      assert(follows({"clip 0,100 50x40", "fill -10,100 60x40 c4 r8", back}));
      assert(follows({"clip 450,200 30x40", "stroke 450,200 50x40 w2 r8", back}));
      assert(follows({"clip 0,0 480x800", "triangle -4,300 40,300 0,360", "triangle -4,300 0,360 -4,354", back}));
    } else {
      // One that cannot gets the host's own cuts: a line cut where its brush
      // stays inside, not bent; no rounded corner on a cut edge (k10: right
      // ones only); a stroke as the sides that show, with no false side along
      // the cut; a triangle as the polygon left, with no sliver.
      assert(follows({"triangle 100,10 140,60 60,60", "line 1,4 - 478,742 w2", "fill 0,100 50x40 c4 r8 k10"}));
      assert(follows({"fill 0,37 40x3 c4", "fill 37,0 3x37 c4", "triangle 100,10 140,60 60,60"}));
      assert(follows({"fill 450,200 30x2 c4", "fill 450,238 30x2 c4", "fill 450,202 2x36 c4",
                      "triangle 0,300 40,300 0,360", "fill 10,400 6x6 c4"}));
    }
    assert(shows("fill 10,400 6x6 c4")); // as wide as half a side: filled
    // Hostile sizes end, and draw their visible part: a corner at 32767 is
    // cut to the panel (4 out, under a clip), a 32767-wide fill walks the
    // panel and its reach, not a billion pixels, and two huge shapes whose
    // right or bottom once wrapped to nothing are drawn.
    if (can) {
      assert(follows({"clip 0,0 480x800", "line -3,279 - 10,798 w2", back, "clip 0,0 480x800", "triangle 0,0 10,0 10,803",
                      "triangle 0,0 10,803 0,803", back}));
      assert(follows({"clip 0,0 480x767", "fill -4,-4 488x771 c4 r1", back}));
      assert(follows({"clip 10,300 40x500", "fill 10,300 40x510 c4 r4", back}));
      assert(follows({"clip 400,10 80x100", "stroke 400,10 85x100 w3", back}));
      // Under the app's clip, a crossing shape is clipped to both, and the
      // app's clip is what comes back.
      assert(follows({"clip 100,100 50x50", "clip 100,100 50x50", "fill -10,0 200x200 c4 r4", "clip 100,100 50x50"}));
    } else {
      assert(follows({"line 1,439 - 10,798 w2", "triangle 0,0 10,0 10,799", "triangle 0,0 10,799 0,799", "fill 0,0 480x767 c4 r1 k0",
                      "fill 10,300 40x500 c4 r4 k3", "fill 400,10 80x3 c4"}));
    }
    // A 32767-wide stretch across two edges is sampled where it shows: one
    // run of rows, all on its last source row, not a billion pixels.
    assert(shows("bitmap 0,0 480x767 src 480x1"));
    // Nothing the target is handed lies far off the panel.
    for (const auto& op : target.ops) {
      if (op.rfind("clip", 0) == 0) continue;
      long n = 0;
      for (const char* c = op.c_str(); *c; c++)
        if ((*c == '-' && isdigit(c[1])) || (isdigit(*c) && (c == op.c_str() || !isdigit(c[-1])))) {
          n = strtol(c, nullptr, 10);
          assert(n > -64 && n < 1000);
          while (c[1] && isdigit(c[1])) c++;
        }
    }
  }
  target.canClip = true, target.recordLines = false;
  assert(host.load(mem, readApp(argv[6]), sizeof mem));
  target.ops.clear();
  target.lines = 0;
  while (host.step(target, screen, none) == dessen::State::Running) {}
  assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
  assert(shows("fill 10,10 50x30 c4 r6") && shows("stroke -5,-5 45x45 w3") && shows("triangle 100,10"));
  assert(shows("text 0,100 wrapped and centred") && shows("bitmap 200,10 8x8 src 8x8") && target.lines == 2);
  // set_clip: clipped to the safe area, the scrim dithers, a negative width
  // lifts the clip, an off-screen one is empty, and the firmware's clip is
  // back once the app stops.
  {
    const auto at = [&](const char* op) {
      for (size_t i = 0; i < target.ops.size(); i++) if (target.ops[i] == op) return static_cast<int>(i);
      return -1;
    };
    const int set = at("clip 20,20 100x50"), scrim = at("fill 0,0 480x800 c2 d"), none = at("clip 0,0 0x0");
    assert(set >= 0 && scrim == set + 1 && target.ops[scrim + 1] == "clip 0,0 32767x32767" && none > scrim);
    assert(target.ops.back() == "clip 0,0 32767x32767" && target.clip_.width == 32767);
  }

  // Grey hairlines: FreeInk's light gray inks even columns of even rows only,
  // so drawtest's grey lines on row 781, column 261 and (rounded) row 793
  // would draw nothing. Drawn through FreeInk's own framebuffer target, each
  // shows as every other pixel, where x + y is odd, and nothing beside it;
  // drawn over black (row 701), it replaces what was there, as a fill does.
  {
    Snapshot picture(480, 800);
    target.also = &picture.target;
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    target.also = nullptr;
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    const auto inked = [&](int x, int y) { return !(picture.fb[y * picture.rowBytes + x / 8] & (0x80 >> (x % 8))); };
    assert(inked(35, 25) && !inked(200, 775)); // drawtest's huge black fill, and the paper under it
    for (int i = 0; i < 100; i++) {
      assert(inked(150 + i, 781) == ((150 + i + 781) % 2 == 1) && !inked(150 + i, 780) && !inked(150 + i, 782));
      assert(inked(150 + i, 793) == ((150 + i + 793) % 2 == 1) && !inked(150 + i, 792) && !inked(150 + i, 794));
      assert(inked(150 + i, 701) == ((150 + i + 701) % 2 == 1) && inked(150 + i, 700) && inked(150 + i, 702));
    }
    for (int i = 0; i < 25; i++)
      assert(inked(261, 771 + i) == ((261 + 771 + i) % 2 == 1) && !inked(260, 771 + i) && !inked(262, 771 + i));
    // drawtest's bitmaps across the right and bottom edges, a turned stretch
    // and a turned centred one, are the pixels FreeInk's sampler draws for
    // their full rects.
    static const uint8_t smiley[8] = {0x3c, 0x42, 0xa5, 0x81, 0xa5, 0x99, 0x42, 0x3c};
    Snapshot sdk(480, 800);
    freeink::ui::BitmapRef face;
    face.data = smiley, face.width = 8, face.height = 8, face.progmem = false;
    face.format = freeink::ui::BitmapFormat::Mask1;
    sdk.target.bitmap(freeink::ui::Rect{440, 768, 96, 24}, face, freeink::ui::BitmapMode::Stretch,
                      freeink::ui::Paint::solid(freeink::ui::Color::Black), freeink::ui::Rotation::CW90);
    face.format = freeink::ui::BitmapFormat::BW1;
    sdk.target.bitmap(freeink::ui::Rect{300, 794, 20, 12}, face, freeink::ui::BitmapMode::Center,
                      freeink::ui::Paint::solid(freeink::ui::Color::Black), freeink::ui::Rotation::R180);
    const auto sdkInked = [&](int x, int y) { return !(sdk.fb[y * sdk.rowBytes + x / 8] & (0x80 >> (x % 8))); };
    int ink = 0;
    for (int y = 768; y < 800; y++)
      for (int x = 290; x < 480; x++)
        if (x < 330 || x >= 440) assert(inked(x, y) == sdkInked(x, y)), ink += inked(x, y);
    assert(ink > 100);
  }

  // Safe area: with bezel insets the app's (0,0) moves inside them, clear
  // still wipes the whole panel, and taps are reported in app coordinates.
  DeviceContext bezel = screen;
  bezel.safeArea = Insets{10, 20, 30, 40}; // top, right, bottom, left
  assert(host.load(mem, readApp(argv[1]), sizeof mem));
  target.ops.clear();
  while (host.step(target, bezel, none) == dessen::State::Running) {}
  assert((target.ops == std::vector<std::string>{"fill 0,0 480x800 c1", "text 80,70 Hello from dessen",
                                                 "text 80,110 Press any button"}));
  InputSnapshot edge;
  edge.touchReleased = true;
  edge.touchX = 5; // on the bezel: not delivered
  edge.touchY = 5;
  assert(host.step(target, bezel, edge) == dessen::State::Waiting);
  edge.touchX = 140; // app (100, 100)
  edge.touchY = 110;
  assert(host.step(target, bezel, edge) == dessen::State::Exited);
  assert(static_cast<uint32_t>(host.exitCode()) == (DSN_EV_TAP | 100u << 8 | 100u << 20));

  // drawtest again inside the bezel: it checks dsn_device() against dsn_screen(),
  // and its clip moves inside the bezel with everything else. Without hint
  // slots from the firmware it reports none (its own stroke is w3).
  assert(host.load(mem, readApp(argv[6]), sizeof mem));
  target.ops.clear();
  while (host.step(target, bezel, none) == dessen::State::Running) {}
  assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
  assert(shows("clip 60,30 100x50") && !shows(" w1"));
  // A crossing shape is cut and clipped in panel coordinates: the safe area
  // starts at 40,10, so the stroke at app -20,-20 is trimmed to app -5,-5.
  assert(shows("clip 40,10 40x40") && shows("stroke 35,5 45x45 w3"));

  // Button hints are the host's: dsn_device reports how much of its band
  // falls inside the app's area (40 px, less the 30 px bezel under it), and
  // the host draws the labels the app gives, skipping an empty one, outside
  // the app's clip. Without the band, the call draws nothing.
  {
    dessen::DesktopServices hints("");
    hints.hintHeight = 40;
    host.setServices(&hints);
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    while (host.step(target, bezel, none) == dessen::State::Running) {}
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    assert(shows("fill 40,760 7x10") && shows("stroke 0,760 120x40 w1") && shows("stroke 120,760 120x40 w1"));
    assert(!shows("stroke 240,760") && shows("stroke 360,760 120x40 w1"));
    hints.hintHeight = 0;
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    while (host.step(target, bezel, none) == dessen::State::Running) {}
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0 && !shows(",760 "));
    host.setServices(nullptr);
  }

  // dsn_describe: drawtest's two good reports are recorded in order, cut to
  // the screen like a draw, values escaped for the trace; its bad ones are
  // refused and leave nothing. Without services (a device) every call is a no-op.
  {
    dessen::DesktopServices described("");
    described.onDescribe = [&](const std::string& line) { target.ops.push_back(line); };
    host.setServices(&described);
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    while (host.step(target, screen, none) == dessen::State::Running) {}
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    std::vector<std::string> reports;
    for (const std::string& op : target.ops)
      if (op.rfind("describe ", 0) == 0) reports.push_back(op);
    assert((reports == std::vector<std::string>{"describe 10,10 50x30 button style=prominent note=a%20b%7Cc%25 | Go",
                                                "describe 0,400 40x20 rule | ", "describe 10,60 40x20 text | Hi",
                                                "describe 0,0 10x10 board psram=0 | "}));
    // dsn_device's has_psram is the host's answer: none until it says so.
    host.setPsram(true);
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    while (host.step(target, screen, none) == dessen::State::Running) {}
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    assert(std::find(target.ops.begin(), target.ops.end(), "describe 0,0 10x10 board psram=1 | ") != target.ops.end());
    host.setPsram(false);
    host.setServices(nullptr);
    testDescribe(described);
  }

  // A Left or Right key marks its PREV/NEXT sideways, once; DSN_EV_TYPE is unchanged.
  assert(host.load(mem, readApp(argv[1]), sizeof mem));
  while (host.step(target, screen, none) == dessen::State::Running) {}
  InputSnapshot left;
  left.prev = true;
  host.markSideways();
  assert(host.step(target, screen, left) == dessen::State::Exited);
  assert(static_cast<uint32_t>(host.exitCode()) == (DSN_EV_PREV | DSN_EV_SIDEWAYS));
  assert(DSN_EV_TYPE(static_cast<uint32_t>(host.exitCode())) == DSN_EV_PREV);

  // A held Confirm carries DSN_EV_HELD, once: the next Confirm is plain, and
  // a mark before any other key is dropped with that step.
  InputSnapshot confirm;
  confirm.confirm = true;
  for (const bool held : {true, false}) {
    assert(host.load(mem, readApp(argv[1]), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    if (held) host.markHeld();
    assert(host.step(target, screen, confirm) == dessen::State::Exited);
    const uint32_t ev = static_cast<uint32_t>(host.exitCode());
    assert(ev == (held ? (DSN_EV_CONFIRM | DSN_EV_HELD) : DSN_EV_CONFIRM));
    assert(DSN_EV_TYPE(ev) == DSN_EV_CONFIRM);
  }
  assert(host.load(mem, readApp(argv[1]), sizeof mem));
  while (host.step(target, screen, none) == dessen::State::Running) {}
  host.markHeld();
  assert(host.step(target, screen, left) == dessen::State::Exited);
  assert(static_cast<uint32_t>(host.exitCode()) == DSN_EV_PREV);

  // The panic call: the text's first DSN_PANIC_TEXT_MAX bytes, not cut
  // inside a UTF-8 character, control bytes as spaces; it ends the app with
  // DSN_EXIT_PANIC, and the next load forgets it.
  {
    const auto text = [](const char* bytes) { return reinterpret_cast<const uint8_t*>(bytes); };
    assert(host.load(mem, readApp(argv[1]), sizeof mem));
    assert(host.panicMessage()[0] == '\0');
    const char why[] = "bad\nstate\x7f at src/main.rs:12:5";
    assert(host.panicked(text(why), sizeof why - 1) == 1); // kExit
    assert(host.exitCode() == DSN_EXIT_PANIC);
    assert(strcmp(host.panicMessage(), "bad state  at src/main.rs:12:5") == 0);
    host.panicked(text(""), 0);
    assert(strcmp(host.panicMessage(), "no message") == 0);
    // All but one byte of 'x' then "é": the cut would split it, so it drops.
    std::string message(DSN_PANIC_TEXT_MAX - 1, 'x');
    message += "\xC3\xA9 and more";
    host.panicked(text(message.data()), static_cast<uint32_t>(message.size()));
    assert(host.panicMessage() == std::string(DSN_PANIC_TEXT_MAX - 1, 'x'));
    assert(host.load(mem, readApp(argv[1]), sizeof mem));
    assert(host.panicMessage()[0] == '\0');
  }

  // A truncated or garbage image is rejected.
  mem[0] ^= 0xff;
  assert(!host.load(mem, 16, sizeof mem));

  testAsync(argv[7]); // kBusy parking/poll path
  testPkcs12();       // PKCS#12 parse + blob layout
  testDesktopStorage();
  testRequests();
  testBackground();
  testTextInput();
  testResponseHead();
  testHttpFixtures();
  testHome(argv[8]);
  testImageDraw(argv[9]);
  testShelfFile();
  testFakeCovers();
  testManifest();

  puts("freeink binding: PASS");
  return 0;
}
