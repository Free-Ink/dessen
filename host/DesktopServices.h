// Desktop implementations of the dessen capability services, for the runner and
// the tests. Crypto is backed by libcrypto; storage by a real directory; network
// by offline fixtures; text input by stdin. Nothing here is firmware — it exists
// so apps and the binding are testable on a workstation.
#pragma once
// The desktop has the desktop calls (describe, panic): every file of a
// desktop build is compiled with DESSEN_DESKTOP, the binding's included.
#ifndef DESSEN_DESKTOP
#error "build the desktop runner with -DDESSEN_DESKTOP"
#endif
#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

#include <FreeInkUICore.h>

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

  // back_button: the rect is kept, in panel pixels (empty: none), and the
  // runner turns a tap inside it into Back (backTapped), as a device does,
  // whether the app waits for an event or a download has stalled.
  int backButton(const freeink::ui::Rect& rect) override;
  bool backTapped(int x, int y) const;
  const freeink::ui::Rect& backButtonRect() const { return back_; }

  // fetch_progress: the next download hands onProgress the part of the bar to
  // fill: all of it once, since a fixture arrives at once, or the left half
  // for one that stalls, so a test can see the bar on its way.
  int fetchProgress(const freeink::ui::Rect& rect) override;
  std::function<void(const freeink::ui::Rect&)> onProgress;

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
  int keystore(const char* path, const uint8_t* key, uint32_t n, uint32_t expires) override;
  // image_convert: the file decoded with stb_image and made the firmware's
  // BMP (host/Image.h). As on a device, whose converter picks by the name, a
  // .bmp is copied as it is and a name without .jpg, .jpeg or .png is
  // DSN_ERR_FORMAT.
  int imageConvert(const char* src, const char* dest, uint32_t height) override;
  // Makes the app's folder (`appDir`) under the storage root when it is not
  // there, as a device always has it, so a test's storage needs no empty one.
  void makeAppFolder();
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
  int describe(const freeink::ui::Rect& rect, const uint8_t* report, uint32_t len) override;  // a desktop call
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
  // async: the desktop completes them at once, but for a stalled download.
  // Network fixtures, read from `netRoot`: <host><path> is the body and
  // <...>.status its status (200 without). fetch_to_sd also reads
  // <...>.require, the request headers it needs, by name and exact value:
  // without one, the answer is a 401 (DSN_ERR_DENIED, as a 403 is), and
  // <...>.stall: a server gone silent, so the download waits (kPending) until
  // the reader stops it with Back (DSN_ERR_CANCELLED). Only a 2xx is saved.
  int netStart(const char* request, uint32_t len, const uint8_t* body, uint32_t bn, uint8_t* resp,
               uint32_t cap) override;
  int fetchStart(const char* request, uint32_t len, const char* dest) override;
  int poll() override;
  // The download in flight has stalled: it moves no more until it is
  // cancelled, so the runner reads its input, and Back cancels it.
  bool downloadStalled() const { return stalled_; }
  void downloadCancel() { cancelled_ = stalled_; }
  int textInputStart(const char* prompt, char* out, uint32_t cap) override;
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
  std::string fsRoot_, appDir_, netRoot_;
  bool stalled_ = false, cancelled_ = false;  // the stalled download, and whether Back stopped it
  freeink::ui::Rect back_{};                  // back_button's rect, panel pixels
  freeink::ui::Rect bar_{};                   // fetch_progress's, for the next download
};

}  // namespace dessen
