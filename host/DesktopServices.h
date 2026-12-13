// Desktop implementations of the dessen capability services, for the runner and
// the tests. Crypto is backed by libcrypto; storage by a real directory; network
// by offline fixtures; text input by stdin. Nothing here is firmware — it exists
// so apps and the binding are testable on a workstation.
#pragma once
#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

#include "DessenServices.h"
#include "Input.h"

namespace dessen {

class DesktopServices : public Services {
 public:
  // `fsRoot` is the directory the app's "/..." paths resolve under; `appDir` is
  // what fs_app_dir reports. `netRoot` (optional) maps requests to fixture files.
  explicit DesktopServices(std::string fsRoot, std::string appDir = "/app", std::string netRoot = "");

  // Button hints, as a buttons-only board would show them: `hintHeight`
  // pixels along the bottom, four equal boxes. 0 (the default) shows none.
  int hintHeight = 0;
  int buttonHintsHeight() override { return hintHeight; }
  void drawButtonHints(freeink::ui::DrawTarget& target, const freeink::ui::Rect& band,
                       const char* const labels[4]) override;

  // core
  uint32_t timeNow() override;
  int clock(uint8_t* out) override;
  bool randomBytes(uint8_t* out, uint32_t n) override;
  int deviceId(char* out, uint32_t cap) override;
  int locale(char* out, uint32_t cap) override;
  // storage
  int fsRead(const char* path, uint8_t* out, uint32_t cap) override;
  int fsReadAt(const char* path, uint32_t offset, uint8_t* out, uint32_t cap) override;
  int fsWrite(const char* path, const uint8_t* data, uint32_t n) override;
  int fsList(const char* path, char* out, uint32_t cap) override;
  int fsDelete(const char* path) override;
  int fsAppDir(char* out, uint32_t cap) override;
  int fsMakeDir(const char* path) override;
  int keystore(const char* path, const uint8_t* key, uint32_t n, uint32_t expires) override;
  // image_draw's picture, decoded as the firmware does (host/Image.h), so a
  // screen test shows a cover as a device would; kept for the next call with
  // the same path, box and file (device, inode, size, modification time).
  int imagePixels(const char* path, uint32_t maxW, uint32_t maxH, const uint8_t*& pixels) override;
  int pictureDecodes = 0; // how often imagePixels decoded, for tests
  // launcher/home
  int recents(char* out, uint32_t cap) override;
  int recentShelf(uint32_t first, uint32_t count, char* out, uint32_t cap) override;
  // The desktop has no covers. With fakeCovers set it makes one, a 3:4 portrait
  // as tall as asked (the widest cover an app takes; the firmware gives each at
  // its book's own shape), so an app's cover buffers are measured at their worst.
  int bookCover(const char*, uint32_t height, uint8_t* out, uint32_t cap) override;
  bool fakeCovers = false;
  // The clock stopped at these unix seconds (the screen tests); -1 reads DESSEN_NOW,
  // else the real clock.
  long long fixedNow = -1;
  // Where text prompts read their answer; stdin when not set.
  Input* input = nullptr;
  // dsn_describe: a report is checked (host/Describe.h) and, when it reads,
  // handed here as its trace line; the runner puts it in the trace.
  std::function<void(const std::string&)> onDescribe;
  int describe(const freeink::ui::Rect& rect, const uint8_t* report, uint32_t len) override;
  int bookProgress(const char* path) override;
  // crypto
  int hash(int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int aesCbc(int flags, const uint8_t* keyiv, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int rsaEncrypt(const uint8_t* cert, uint32_t cn, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int rsaDecrypt(int flags, const uint8_t* priv, uint32_t pn, const uint8_t* data, uint32_t n, uint8_t* out,
                 uint32_t cap) override;
  int rsaSign(int algo, const uint8_t* priv, uint32_t pn, const uint8_t* digest, uint32_t dn, uint8_t* out,
              uint32_t cap) override;
  int pkcs12Parse(const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) override;
  // board (stubs that record state so tests can assert on it)
  int backlightSet(int brightness, int warm) override;
  int backlightGet() override;
  int battery() override;
  int haptic(int ms, int intensity) override;
  int accel(uint8_t* out) override;
  int wifiConnectStart() override;
  // async — desktop completes them synchronously, but for a download
  // Network fixtures, read from `netRoot`: <host><path> is the body and
  // <...>.status its status (200 without; fetch_to_sd reads the body
  // only). A download (http_request_to_sd, download_start) also reads
  // <...>.headers, the response headers ("Name: value" lines), and
  // <...>.require, the request headers it needs, by name and exact value:
  // without one, the answer is a 401. Its body comes in poll()'s steps:
  // the head, then a quarter at each (downloadMoved reports after each), and
  // <...>.stall, a byte count, stops it there for good, as a server gone
  // silent, until it is cancelled. A `Transfer-Encoding: chunked` in .headers
  // gives no size (total 0).
  int netStart(const char* head, const uint8_t* body, uint32_t bn, uint8_t* resp, uint32_t cap) override;
  int fetchStart(const char* url, const char* dest) override;
  int downloadStart(const Download& download, ResponseHead& response) override;
  int poll() override;
  bool downloadMoved(uint32_t& received, uint32_t& total) override;
  void downloadCancel() override;
  // The download in flight has stopped at its .stall: it moves no more until
  // it is cancelled, so the runner reads its input.
  bool downloadStalled() const;
  int textInputStart(const char* prompt, const char* initial, uint32_t initialLen, char* out, uint32_t cap) override;
  int keygenStart(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) override;

  // Recorded board state, for assertions.
  int lastBrightness = -1, lastWarm = -1, lastHapticMs = -1, lastHapticIntensity = -1;
  int batteryPercent = 72, batteryPower = 2 /*charging*/;
  int16_t accelXYZ[3] = {0, 0, 1000}; // flat, 1 g on z
  // Recent-books fixture: records of "path\ttitle\tauthor\tpercent", newline-separated.
  std::string recentsFixture =
      "/books/dune.epub\tDune\tFrank Herbert\t37\n/books/hyperion.epub\tHyperion\tDan Simmons\t5\n";
  // Recently added books in newest-first order.
  std::string addedFixture =
      "/books/dune.epub\tDune\tFrank Herbert\t-1\n/books/neuromancer.epub\tNeuromancer\tWilliam Gibson\t-1\n";
  // The host's data, read from the storage root in place of the fixtures
  // above, so a test gives an app the device it needs by writing files, as it
  // gives it storage. One file so far: <fsRoot>/.dessen/shelf.tsv, the shelf.
  // A book a line, "path\ttitle\tauthor\tprogress": a path of 1 to 511 bytes
  // from "/", a title and an author of up to 255 bytes, and a progress of 0 to
  // 100 for a book opened (a recent book, listed first, in the file's order)
  // or -1 for one only added (listed after them). A blank line is an entry the
  // firmware could not read, among the added ones; an empty file, no books.
  // Without the file (or without storage) the fixtures stay. False, with the
  // file and line in `error`, for a file that is not that.
  bool readHostData(std::string& error);
  static constexpr const char* kShelfFile = "/.dessen/shelf.tsv";

 private:
  time_t desktopNow() const;
  int imageLoad(const char* path, uint32_t maxW, uint32_t maxH, uint8_t* out, uint32_t cap); // into `out`
  // imagePixels' last picture: its rows, what it was made from, its size.
  std::vector<uint8_t> picture_;
  std::string pictureKey_;
  int pictureSize_ = 0;
  std::string fsRoot_, appDir_, netRoot_;
  // The download in flight: its whole body, where it stops, whether its size
  // is said, where it is saved; poll()'s steps so far, the bytes come and
  // the bytes downloadMoved last reported.
  struct Transfer {
    std::vector<uint8_t> body;
    size_t stall = 0;
    bool sized = true, active = false, cancelled = false;
    std::string dest;
    size_t steps = 0, received = 0, reported = SIZE_MAX;
  };
  Transfer transfer_;
};

}  // namespace dessen
