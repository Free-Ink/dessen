// Host check for the FreeInk binding: runs real app binaries against a
// recording DrawTarget. Usage: test_host hello oob lightsout dice sudoku drawtest asynctest home imagetest (.bin)
#include <algorithm>
#include <cassert>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <new>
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

alignas(4) static uint8_t mem[64 * 1024];
alignas(4) static uint8_t mem2[64 * 1024]; // a second app for the async-path test

// A network service that always parks (returns kPending) and completes after a
// fixed number of poll()s, writing a canned response. Exercises the kBusy path
// without a real network — the app (asynctest) can't tell it was delayed.
struct ParkingNet : dessen::Services {
  int ticks = 3;
  int countdown = 0;
  uint8_t* resp = nullptr;
  uint32_t cap = 0;
  int polls = 0;
  int netStart(const char*, uint32_t, const uint8_t*, uint32_t, uint8_t* r, uint32_t c) override {
    resp = r;
    cap = c;
    countdown = ticks;
    return dessen::kPending;
  }
  int poll() override {
    polls++;
    if (--countdown > 0) return dessen::kPending;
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

// An app's font: a menu font, the reader font, a size in points, or anything else (small).
static void testFonts() {
  dessen::FreeInkHost host;
  assert(host.fontFor(DSN_FONT_SMALL) == 0 && host.fontFor(DSN_FONT_BODY) == 1 && host.fontFor(DSN_FONT_TITLE) == 2);
  // Unbound reader font falls back to BODY; setReaderFont() binds a target slot.
  assert(host.fontFor(DSN_FONT_READER) == DSN_FONT_BODY);
  host.setReaderFont(8);
  assert(host.fontFor(DSN_FONT_READER) == 8);
  // No font by size: the nearest menu font.
  assert(host.fontFor(8) == DSN_FONT_SMALL && host.fontFor(12) == DSN_FONT_BODY && host.fontFor(22) == DSN_FONT_TITLE);
  int asked = 0;
  host.setPointFont([](void* context, uint8_t points) -> FontId {
    ++*static_cast<int*>(context);
    return static_cast<FontId>(100 + points);
  }, &asked);
  for (uint32_t pt = DSN_FONT_PT_MIN; pt <= DSN_FONT_PT_MAX; ++pt) assert(host.fontFor(pt) == 100 + pt);
  assert(asked == DSN_FONT_PT_MAX - DSN_FONT_PT_MIN + 1);
  for (const uint32_t bad : {4u, 7u, 23u, 255u, 0xffffffffu}) assert(host.fontFor(bad) == DSN_FONT_SMALL);
  assert(host.fontFor(DSN_FONT_TITLE) == 2 && host.fontFor(DSN_FONT_READER) == 8 &&
         asked == DSN_FONT_PT_MAX - DSN_FONT_PT_MIN + 1);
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
  InputSnapshot none;
  int busyTicks = 0;
  dessen::State st = dessen::State::Running;
  for (int i = 0; i < 50; i++) {
    st = host.step(target, dev, none);
    if (st == dessen::State::Busy) busyTicks++;
    if (st == dessen::State::Exited || st == dessen::State::Faulted) break;
  }
  assert(st == dessen::State::Exited);
  assert(host.exitCode() == 0);    // app validated the canned response
  assert(busyTicks >= 2);          // it really parked across ticks
  assert(net.polls >= 3);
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

// What was drawn, without the clips each step sets and puts back.
static std::vector<std::string> drawn(const std::vector<std::string>& ops) {
  std::vector<std::string> out;
  for (const std::string& op : ops)
    if (op.rfind("clip ", 0) != 0) out.push_back(op);
  return out;
}

static uint32_t readApp(const char* path) {
  FILE* f = fopen(path, "rb");
  assert(f && "app binary missing");
  const size_t n = fread(mem, 1, sizeof mem, f);
  fclose(f);
  return static_cast<uint32_t>(n);
}

// A GET of `url`, laid out as the binding hands a request to a host.
static std::string laidOut(const std::string& url) { return std::string("GET\0", 4) + url + std::string("\0\0", 2); }
static int fetchFrom(dessen::DesktopServices& service, const char* url, const char* dest) {
  const std::string request = laidOut(url);
  return service.fetchStart(request.data(), static_cast<uint32_t>(request.size()), dest);
}

// What the binding hands the host for back_button and image_convert, after
// its checks: drawtest's calls, recorded.
struct Recording : dessen::Services {
  std::vector<Rect> backs;
  std::vector<std::tuple<std::string, std::string, uint32_t>> converts;
  int backButton(const Rect& rect) override {
    backs.push_back(rect);
    return 0;
  }
  int imageConvert(const char* src, const char* dest, uint32_t height) override {
    converts.emplace_back(src, dest, height);
    return 0;
  }
};

static bool same(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// back_button's rect is cut to the safe area and moved into panel
// coordinates, as a draw's is: empty when nothing is left (the host clears
// it then); image_convert's height, paths and their difference are checked
// before the host is called.
static void testBackAndConvert(const char* drawtest) {
  for (const bool bezel : {false, true}) {
    DeviceContext screen;
    screen.width = 480, screen.height = 800;
    if (bezel) screen.safeArea = Insets{10, 20, 30, 40};  // top, right, bottom, left: the app's (0,0) at 40,10
    const int16_t left = bezel ? 40 : 0, top = bezel ? 10 : 0, wide = bezel ? 420 : 480, tall = bezel ? 760 : 800;
    TraceTarget target;
    Recording services;
    dessen::FreeInkHost host;
    host.setServices(&services);
    InputSnapshot none;
    assert(host.load(mem, readApp(drawtest), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    assert(services.backs.size() == 5);
    assert(same(services.backs[0], Rect{static_cast<int16_t>(left + 8), static_cast<int16_t>(top + 8), 40, 40}));
    assert(same(services.backs[1], Rect{left, top, 30, 30}));
    assert(services.backs[2].empty() && services.backs[3].empty());
    assert(same(services.backs[4], Rect{left, top, wide, static_cast<int16_t>(tall < 767 ? tall : 767)}));
    using Convert = std::tuple<std::string, std::string, uint32_t>;
    assert((services.converts == std::vector<Convert>{{"/a.png", "/a.bmp", 2048}, {"/a.png", "/b.bmp", 2}}));
  }
}

// image_convert and dsn_image_draw: apps/imagetest.c on a copy of
// apps/imagetest, drawn through FreeInk's framebuffer on black: each BMP where
// the app put it, a strip at a time, white where the picture is white.
static void testImageDraw(const char* app) {
  namespace fs = std::filesystem;
  std::string prefix = (fs::temp_directory_path() / "dessen-imagetest-XXXXXX").string();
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
  const auto share = [&](int left, int top, int wide, int tall) {
    int ink = 0;
    for (int y = top; y < top + tall; y++)
      for (int x = left; x < left + wide; x++) ink += inked(x, y);
    return ink * 100 / (wide * tall);
  };
  // The PNG's 60 x 90 at 10,20: black then white in its top 60 rows, its
  // grey dithered to near half ink; the black around it untouched.
  assert(inked(10, 20) && inked(39, 79) && !inked(40, 20) && !inked(69, 79) && inked(9, 20) && inked(70, 20));
  assert(share(40, 20, 30, 60) == 0 && share(10, 20, 30, 60) == 100);
  assert(share(10, 80, 60, 30) >= 30 && share(10, 80, 60, 30) <= 70);
  // The JPEG's 20 x 30 at 100,20.
  assert(inked(101, 25) && !inked(118, 25) && inked(120, 25));
  // The progressive JPEG's 120 x 180 at 10,120: only its corners are sure.
  assert(inked(11, 121) && !inked(128, 121) && inked(11, 238) && !inked(128, 238));
  assert(share(12, 242, 116, 56) >= 30 && share(12, 242, 116, 56) <= 70);
  // The bottom-up BMP at 200,20, white first in its palette: from the top, a
  // full row of ink, the left 4, the right 4, none.
  for (int x = 200; x < 216; x++) {
    assert(inked(x, 20) && inked(x, 21) == (x < 204) && inked(x, 22) == (x >= 212) && !inked(x, 23));
  }
  // Across the right edge at 450,400: its black half fills the last 30 columns.
  assert(share(450, 400, 30, 60) == 100 && share(450, 460, 30, 30) < 100);
  // Across the top at 300,-70: only its last 20 rows, grey, show.
  assert(share(300, 0, 60, 20) >= 30 && share(300, 0, 60, 20) <= 70 && share(300, 20, 60, 20) == 100);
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
  assert(fetchFrom(service, "https://example.test/book", "/link") == DSN_ERR_IO);
  assert(dessen::DesktopServices("").fsRead("/saved", output, sizeof output) == DSN_ERR_UNAVAILABLE);

  struct rlimit oldLimit;
  assert(getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
  const struct rlimit shortLimit{16, oldLimit.rlim_max};
  const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
  assert(oldHandler != SIG_ERR && setrlimit(RLIMIT_FSIZE, &shortLimit) == 0);
  assert(service.fsWrite("/saved", replacement, sizeof replacement) == DSN_ERR_IO);
  assert(fetchFrom(service, "https://example.test/book", "/saved") == DSN_ERR_IO);
  assert(setrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
  std::signal(SIGXFSZ, oldHandler);
  assert(service.fsRead("/saved", output, sizeof output) == sizeof original);
  assert(memcmp(output, original, sizeof original) == 0);
  assert(std::distance(fs::directory_iterator(storage), fs::directory_iterator()) == 3);
  assert(fetchFrom(service, "https://example.test/book", "/saved") == sizeof replacement);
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
    const std::string request = laidOut(url);
    const int len = service.netStart(request.data(), static_cast<uint32_t>(request.size()), nullptr, 0, answer,
                                     sizeof answer);
    return len < 0 ? std::to_string(len) : std::string(reinterpret_cast<char*>(answer) + 4, len); // after the status
  };
  assert(get("https://example.test/export-link?tz=0") == "query");
  assert(get("https://example.test/a:b*c\"d<e>f|g\\h\ti") == "forbidden");
  assert(get("https://example.test/plain?tz=0") == std::to_string(DSN_ERR_IO));
  assert(fetchFrom(service, "https://example.test/export-link?tz=0", "/query") == 5);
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

// Keeps what the binding handed netStart, fetchStart or textInputStart, the
// request taken apart as a host takes it, and answers with `reply`.
struct Recorder : dessen::Services {
  std::string method, url, dest, prompt;
  std::vector<std::pair<std::string, std::string>> headers;
  uint32_t cap = 0, bodyLen = 0;
  int nets = 0, fetches = 0, inputs = 0, reply = 7;
  void keep(const char* request, uint32_t len) {
    method = request;
    const char* at = request + method.size() + 1;
    url = at;
    at += url.size() + 1;
    headers.clear();
    while (*at) {
      const char* value = at + strlen(at) + 1;
      headers.emplace_back(at, value);
      at = value + strlen(value) + 1;
    }
    assert(at + 1 == request + len);  // the length covers the layout, its last NUL included
  }
  int netStart(const char* request, uint32_t len, const uint8_t*, uint32_t bn, uint8_t*, uint32_t) override {
    nets++;
    keep(request, len);
    bodyLen = bn;
    return reply;
  }
  int fetchStart(const char* request, uint32_t len, const char* path) override {
    fetches++;
    keep(request, len);
    dest = path;
    return reply;
  }
  int textInputStart(const char* label, char*, uint32_t room) override {
    inputs++;
    prompt = label, cap = room;
    return reply;
  }
};

// text_input opens the firmware's keyboard with the app's prompt and room.
static void testTextInput() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  uint8_t out[4] = {};
  host.beginTextInput("Name", out, sizeof out);
  assert(rec.prompt == "Name" && rec.cap == 4 && rec.inputs == 1 && host.exitCode() == 7);
}

// The binding checks a request once, by one set of rules, and hands the host
// its parts: net_request takes GET, POST, PUT or DELETE, fetch_to_sd only GET.
static void testRequests() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  const auto bytes = [](const std::string& part) { return reinterpret_cast<const uint8_t*>(part.data()); };
  const auto size = [](const std::string& part) { return static_cast<uint32_t>(part.size()); };
  const auto send = [&](const std::string& text, const std::string& body = "") {
    uint8_t resp[8];
    host.beginNet(bytes(text), size(text), bytes(body), size(body), resp, sizeof resp);
    return host.exitCode();  // x[10], the call's result
  };
  const auto fetch = [&](const std::string& text, const std::string& dest = "/b") {
    host.beginFetch(bytes(text), size(text), bytes(dest), size(dest));
    return host.exitCode();
  };
  using Pairs = std::vector<std::pair<std::string, std::string>>;
  assert(send("POST https://a.test/token\r\nAuthorization: Bearer t\r\nX-Two:\t two\r\nEmpty:\r\n\r\n", "a=1") == 7);
  assert(rec.method == "POST" && rec.url == "https://a.test/token" && rec.bodyLen == 3);
  assert((rec.headers == Pairs{{"Authorization", "Bearer t"}, {"X-Two", "two"}, {"Empty", ""}}));
  assert(send("GET https://a.test/x") == 7 && rec.method == "GET" && rec.url == "https://a.test/x");
  assert(rec.headers.empty());
  assert(send("PUT https://a.test/y\nAccept: */*\n") == 7 && rec.method == "PUT" && (rec.headers == Pairs{{"Accept", "*/*"}}));
  assert(send("DELETE https://a.test/y/7\nAccept: */*\n") == 7 && rec.method == "DELETE" && rec.url == "https://a.test/y/7" && rec.bodyLen == 0);
  assert(send("GET https://a.test/y\nContent: a\nHos: b\n") == 7);  // only the four whole names are refused
  assert((rec.headers == Pairs{{"Content", "a"}, {"Hos", "b"}}));
  const int nets = rec.nets;
  for (const char* bad : {"PATCH https://a.test/x", "DELETES https://a.test/x", "delete https://a.test/x", "DELETE", "GET", "GET ", "get https://a.test/x", "GET https://a.test/ x",
                          "GET https://a.test/\x7f", "GET https://a.test/x\nHost: a.test",
                          "GET https://a.test/x\nhOsT: a",
                          "GET https://a.test/x\nConnection: close", "GET https://a.test/x\nContent-Length: 3",
                          "GET https://a.test/x\nTransfer-Encoding: chunked", "GET https://a.test/x\nNo colon",
                          "GET https://a.test/x\n: empty name", "GET https://a.test/x\nTwo words: x",
                          "GET https://a.test/x\nA: bell\x07", "GET https://a.test/x\n\nA: after a blank line"}) {
    assert(send(bad) == DSN_ERR_INVALID);
    assert(fetch(bad) == DSN_ERR_INVALID);
  }
  assert(send(std::string("GET https://a.test/x\0", 21)) == DSN_ERR_INVALID);
  assert(send("GET https://a.test/" + std::string(4078, 'p')) == DSN_ERR_INVALID);  // 4097 bytes
  assert(rec.nets == nets && rec.fetches == 0);
  assert(send("GET https://a.test/" + std::string(4077, 'p')) == 7 && rec.nets == nets + 1);  // 4096

  // fetch_to_sd: the same layout, a GET only, a checked dest; the host's
  // answer (DSN_ERR_DENIED for a 401 or 403, DSN_ERR_CANCELLED) is the app's.
  assert(fetch("GET https://a.test/book\r\nAuthorization: Basic dTpw\r\n", "/books/b.epub") == 7);
  assert(rec.fetches == 1 && rec.method == "GET" && rec.url == "https://a.test/book" && rec.dest == "/books/b.epub");
  assert((rec.headers == Pairs{{"Authorization", "Basic dTpw"}}));
  for (const char* other : {"POST https://a.test/x", "PUT https://a.test/x", "DELETE https://a.test/x"}) assert(fetch(other) == DSN_ERR_INVALID);
  assert(fetch("GET https://a.test/x", "/../x") == DSN_ERR_INVALID && fetch("GET https://a.test/x", "b") == DSN_ERR_INVALID);
  assert(fetch("GET https://a.test/" + std::string(4078, 'p')) == DSN_ERR_INVALID && rec.fetches == 1);
  assert(fetch("GET https://a.test/" + std::string(4077, 'p')) == 7 && rec.fetches == 2);
  for (const int reply : {DSN_ERR_DENIED, DSN_ERR_CANCELLED, DSN_ERR_IO, 19}) {
    rec.reply = reply;
    assert(fetch("GET https://a.test/x") == reply);
  }
}

// The block the binding lays a request out in, watched: the one it holds, how
// many it took, its size, and whether the next one fails as on a full heap.
namespace requestBlock {
bool watch = false, failNext = false;
void* held = nullptr;
int taken = 0;
size_t size = 0;
} // namespace requestBlock

void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
  if (!requestBlock::watch) return std::malloc(n ? n : 1);
  if (requestBlock::failNext) { requestBlock::failNext = false; return nullptr; }
  assert(!requestBlock::held);  // never two at once
  requestBlock::held = std::malloc(n ? n : 1);
  requestBlock::taken++, requestBlock::size = n;
  return requestBlock::held;
}
void* operator new[](std::size_t n) {
  if (void* block = std::malloc(n ? n : 1)) return block;
  std::abort();
}
void operator delete[](void* block) noexcept {
  if (block && block == requestBlock::held) requestBlock::held = nullptr;
  std::free(block);
}
void operator delete[](void* block, std::size_t) noexcept { operator delete[](block); }

// A request past 1,024 bytes reaches the host whole, from a block sized to it
// that is gone when the call returns, whether the host answers, refuses or is
// still working; a block the heap cannot give is DSN_ERR_IO, and nothing is sent.
static void testLongRequests() {
  Recorder rec;
  dessen::FreeInkHost host;
  host.setServices(&rec);
  const auto bytes = [](const std::string& part) { return reinterpret_cast<const uint8_t*>(part.data()); };
  const auto size = [](const std::string& part) { return static_cast<uint32_t>(part.size()); };
  const auto send = [&](const std::string& text) {
    uint8_t resp[8];
    const int stop = host.beginNet(bytes(text), size(text), nullptr, 0, resp, sizeof resp);
    return stop ? -stop : host.exitCode();  // a parked call as its negative stop code
  };
  const auto fetch = [&](const std::string& text) {
    const std::string dest = "/b";
    const int stop = host.beginFetch(bytes(text), size(text), bytes(dest), size(dest));
    return stop ? -stop : host.exitCode();
  };
  using Pairs = std::vector<std::pair<std::string, std::string>>;
  requestBlock::watch = true;

  // A pre-signed storage URL, about 2,300 bytes, with its query intact.
  std::string signedUrl = "https://bucket.s3.a.test/books/1.epub?X-Amz-Algorithm=AWS4-HMAC-SHA256"
                          "&X-Amz-Credential=AKIA%2F20261221%2Fus-east-1%2Fs3%2Faws4_request&X-Amz-Signature=";
  while (signedUrl.size() < 2300) signedUrl += "0123456789abcdef";
  const std::string head = "GET " + signedUrl + "\r\nAuthorization: Bearer t\r\n\r\n";
  using Call = std::function<int(const std::string&)>;
  for (const Call& call : {Call(send), Call(fetch)}) {
    const int taken = requestBlock::taken;
    assert(call(head) == 7);
    assert(rec.url == signedUrl && (rec.headers == Pairs{{"Authorization", "Bearer t"}}));
    assert(requestBlock::taken == taken + 1 && requestBlock::size == head.size() + 2 && !requestBlock::held);
  }

  // Exactly 4,096 bytes with headers and a blank last line: every header kept.
  std::string full = "PUT https://a.test/x\r\nA: 1\r\nB: 2\r\n\r\n";
  full.insert(19, 4096 - full.size(), 'p');
  assert(full.size() == 4096 && send(full) == 7);
  assert(rec.method == "PUT" && rec.url.size() == 4096 - 20 && (rec.headers == Pairs{{"A", "1"}, {"B", "2"}}));
  assert(!requestBlock::held);

  // Past the limit, no block is taken at all; a refused request gives its back.
  const int nets = rec.nets, fetches = rec.fetches, taken = requestBlock::taken;
  assert(send(full + "x") == DSN_ERR_INVALID && fetch(std::string(5000, 'G')) == DSN_ERR_INVALID);
  assert(requestBlock::taken == taken);
  const std::string refused = "GET https://a.test/" + std::string(3000, 'p') + "\nHost: a.test";
  assert(send(refused) == DSN_ERR_INVALID && !requestBlock::held && requestBlock::taken == taken + 1);
  assert(send("") == DSN_ERR_INVALID && fetch("") == DSN_ERR_INVALID && !requestBlock::held);
  assert(rec.nets == nets && rec.fetches == fetches);

  // The host still working: the app parks, and the block is already gone.
  rec.reply = dessen::kPending;
  assert(send(head) < 0 && fetch(head) < 0 && !requestBlock::held);
  rec.reply = 7;

  // No room for the block: DSN_ERR_IO, nothing sent, and the next call works.
  for (const Call& call : {Call(send), Call(fetch)}) {
    requestBlock::failNext = true;
    assert(call(head) == DSN_ERR_IO && !requestBlock::held);
    assert(rec.nets == nets + 1 && rec.fetches == fetches + 1);
  }
  assert(send(head) == 7 && fetch(head) == 7 && !requestBlock::held);
  requestBlock::watch = false;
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
  assert((drawn(target.ops) == std::vector<std::string>{"fill 0,0 480x800 c1", "text 40,60 Hello from dessen",
                                                        "text 40,100 Press any button"}));
  // Each step draws under a clip of the safe area, put back after it; clear
  // lifts it to wipe the whole panel.
  assert((target.ops == std::vector<std::string>{"clip 0,0 480x800", "clip 0,0 32767x32767", "fill 0,0 480x800 c1",
                                                 "clip 0,0 480x800", "text 40,60 Hello from dessen",
                                                 "text 40,100 Press any button", "clip 0,0 32767x32767",
                                                 "clip 0,0 480x800", "clip 0,0 32767x32767"}));
  const uint64_t idle = host.vm().icount;
  assert(host.step(target, screen, none) == dessen::State::Waiting); // no input: nothing runs
  assert(host.vm().icount == idle && target.ops.size() == 9);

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
    // Every step draws under a clip of the safe area: a target that clips is
    // handed each shape whole, cut only 1,024 px outside the safe area so no
    // SDK loop walks a 32767-wide rect; a point more than 8,192 px out (the
    // triangle and line to y = 32767 and 9000) draws nothing.
    assert(!shows("triangle 0,0 10,0") && !shows("line -10,0"));
    if (can) {
      assert(host.exitCode() == 0);
      assert(follows({"clip 0,0 480x800", "clip 0,0 32767x32767", "fill 0,0 480x800 c1", "clip 0,0 480x800"}));
      assert(follows({"stroke -20,-20 60x60 w3", "triangle 100,10 140,60 60,60", "line -5,-5 - 580,900 w2",
                      "fill -10,100 60x40 c4 r8", "triangle -40,300 40,300 0,360", "fill -1024,-1024 1791x1791 c4 r1",
                      "stroke 400,10 1104x100 w3"}));
      // Under the app's clip, a crossing shape is clipped to both, and the
      // step's clip is what comes back.
      assert(follows({"clip 100,100 50x50", "fill -10,0 200x200 c4 r4", "clip 0,0 480x800"}));
    } else {
      // A target that cannot clip draws only what lies inside the safe area:
      // every shape across its edge is left out, never drawn past it, and a
      // bitmap across it is refused (-1), which drawtest's check 32 reports.
      assert(host.exitCode() == 32);
      assert((target.ops == std::vector<std::string>{"fill 0,0 480x800 c1", "fill 10,10 50x30 c4 r6",
                                                     "triangle 100,10 140,60 60,60"}));
    }
  }
  target.canClip = true, target.recordLines = false;
  assert(host.load(mem, readApp(argv[6]), sizeof mem));
  target.ops.clear();
  target.lines = 0;
  while (host.step(target, screen, none) == dessen::State::Running) {}
  assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
  assert(shows("fill 10,10 50x30 c4 r6") && shows("stroke -20,-20 60x60 w3") && shows("triangle 100,10"));
  assert(shows("text 0,100 wrapped and centred") && shows("bitmap 200,10 8x8 src 8x8") && target.lines == 1);
  // Check that DSN_FONT_READER reaches the target via setReaderFont (with italic
  // when FreeInkUI supports it) and that an invalid font id falls back to SMALL (0).
  {
    host.setReaderFont(8);
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    target.detail = true;
    while (host.step(target, screen, none) == dessen::State::Running) {}
    target.detail = false;
    host.setReaderFont(DSN_FONT_BODY);
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    // When FreeInkUI carries TextStyle::italic, TraceTarget records "bold italic";
    // against an older SDK pin without italic it records "bold".
    auto hasItalicField = [](auto* p) -> decltype(p->italic, std::true_type{}) { return {}; };
    auto checkItalic = [&](auto probe) {
      if constexpr (std::is_invocable_v<decltype(hasItalicField), decltype(probe)>) {
        assert(shows(" f8 left c4 m1 bold italic | reader italic"));
      } else {
        assert(shows(" f8 left c4 m1 bold | reader italic"));
      }
    };
    checkItalic(static_cast<freeink::ui::TextStyle*>(nullptr));
    assert(shows(" f0 left c4 m1 | fallback"));
    // Restore the short trace for the clip assertions below.
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    target.ops.clear();
    while (host.step(target, screen, none) == dessen::State::Running) {}
  }
  // set_clip: clipped to the safe area, the scrim dithers, a negative width
  // lifts the clip back to the safe area, an off-screen one is empty, and the
  // firmware's clip is back once the app stops.
  {
    const auto at = [&](const char* op) {
      for (size_t i = 0; i < target.ops.size(); i++) if (target.ops[i] == op) return static_cast<int>(i);
      return -1;
    };
    const int set = at("clip 20,20 100x50"), scrim = at("fill 0,0 480x800 c2 d"), none = at("clip 0,0 0x0");
    assert(set >= 0 && scrim == set + 1 && target.ops[scrim + 1] == "clip 0,0 480x800" && none > scrim);
    assert(target.ops.back() == "clip 0,0 32767x32767" && target.clip_.width == 32767);
  }

  // drawtest's picture, drawn through FreeInk's own framebuffer target.
  {
    Snapshot picture(480, 800);
    target.also = &picture.target;
    assert(host.load(mem, readApp(argv[6]), sizeof mem));
    while (host.step(target, screen, none) == dessen::State::Running) {}
    target.also = nullptr;
    assert(host.state() == dessen::State::Exited && host.exitCode() == 0);
    const auto inked = [&](int x, int y) { return !(picture.fb[y * picture.rowBytes + x / 8] & (0x80 >> (x % 8))); };
    assert(inked(35, 25) && !inked(200, 775)); // drawtest's huge black fill, cut at y 767, and the paper under it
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
  assert((drawn(target.ops) == std::vector<std::string>{"fill 0,0 480x800 c1", "text 80,70 Hello from dessen",
                                                        "text 80,110 Press any button"}));
  assert(target.ops[0] == "clip 40,10 420x760" && target.ops[1] == "clip 0,0 32767x32767");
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
  // A crossing shape is placed in panel coordinates, whole, under the step's
  // clip of the safe area (from 40,10): the stroke at app -20,-20.
  assert(shows("clip 40,10 420x760") && shows("stroke 20,-10 60x60 w3"));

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
  testBackAndConvert(argv[6]);
  testImageDraw(argv[9]);
  testFonts();
  testPkcs12();       // PKCS#12 parse + blob layout
  testDesktopStorage();
  testRequests();
  testLongRequests();
  testTextInput();
  testHome(argv[8]);
  testShelfFile();
  testFakeCovers();
  testManifest();

  puts("freeink binding: PASS");
  return 0;
}
