// Capabilities a host grants to dessen apps: storage, crypto, network, clock,
// text input, board sensors. The firmware and the desktop runner each subclass
// this and install it with FreeInkHost::setServices(). An un-overridden method
// returns DSN_ERR_UNAVAILABLE, which is how an app feature-detects at runtime.
//
// Nothing here names any protocol, vendor, or format: these are generic
// primitives. All buffers are host pointers the binding already bounds-checked
// against guest memory; the VM is parked for the duration of a call, so a
// buffer handed to an async *Start stays valid until its poll() completes. The
// one exception is a background download (download_start): the app runs on,
// so the binding hands downloadStart copies of its own, valid until poll()
// reports the end.
#pragma once
#include <stdint.h>
#include <string.h>

#include <memory>

#include "../sdk/dessen_abi.h"

namespace freeink::ui {
class DrawTarget;
struct Rect;
}

namespace dessen {

// Returned by an async *Start/poll when work is still in flight. Not a valid
// length (no app buffer is 2 GiB), so it never collides with a real result.
static constexpr int kPending = 0x7fffffff;

// A download an app asked for (http_request_to_sd), already checked by the
// binding, so a host forwards it without parsing: the method is GET or POST,
// the URL has no space or control byte, and each header is a token name with
// a printable value, never one of the four the HTTP client sets itself.
// Strings live only until downloadStart returns: copy them. `body` is valid
// until poll() completes (app memory for http_request_to_sd, the binding's
// copy for a background download).
struct Download {
  const char* method;
  const char* url;
  const char* headers;  // "name\0value\0" pairs, ending at an empty name
  const uint8_t* body;  // empty for a GET
  uint32_t bodyLen;
  const char* dest;     // a checked storage path

  template <class Each>  // Each(const char* name, const char* value)
  void eachHeader(Each&& each) const {
    for (const char* name = headers; *name;) {
      const char* value = name + strlen(name) + 1;
      each(name, value);
      name = value + strlen(value) + 1;
    }
  }
};

// Where a download's answers go (downloadStart; runDownload in
// DessenDownload.h hands them itself), as they come: status() at each answer
// (a redirect's too: each starts over), then header() for each of its
// headers. The binding keeps the last for http_response_head, in a format it
// owns, so every firmware gives an app the same text whatever its HTTP
// client. Not calling status() means no answer.
class ResponseHead {
 public:
  void status(int code);
  void header(const char* name, const char* value);

  // ---- the binding's side ----
  void begin();                                // a new request: no answer yet
  int status() const { return status_; }       // 0 when there was none
  int copyTo(uint8_t* out, uint32_t cap) const;  // http_response_head

 private:
  static constexpr uint32_t kLinesMax = DSN_RESPONSE_HEAD_MAX - 5;  // after "599\r\n"
  // Made at the first request, so an app that never asks pays nothing.
  std::unique_ptr<char[]> lines_;
  uint32_t length_ = 0;
  int status_ = 0;
  bool full_ = false;
};

class Services {
 public:
  virtual ~Services() = default;

  // ---- core ----
  virtual uint32_t timeNow() { return 0; }                          // Unix seconds, 0 = unknown
  virtual int clock(uint8_t*) { return -4; }  // 8 bytes local time: u16 year, u8 month,day,hour,min,sec,wday
  virtual bool randomBytes(uint8_t*, uint32_t) { return false; }    // false -> binding's fallback RNG
  virtual int deviceId(char*, uint32_t) { return -4; }             // stable printable id; length or err
  virtual int locale(char*, uint32_t) { return -4; }               // BCP47 UI language code, e.g. "en"; length or err

  // ---- button hints ----  the host's own, in its own look and place
  // Height of the band along the bottom of the panel (as it is turned now)
  // where drawButtonHints() draws, in panel pixels. 0 when this device shows
  // no hints: a touch board, no keys, or keys not along the bottom.
  virtual int buttonHintsHeight() { return 0; }
  // Labels for back, confirm, previous and next, each NUL-terminated and
  // printable; "" is no hint for that action. Drawn into `target` (or the
  // screen it stands for) over what the app has drawn so far. `band` is the
  // panel-coordinate band buttonHintsHeight() described.
  virtual void drawButtonHints(freeink::ui::DrawTarget&, const freeink::ui::Rect&, const char* const[4]) {}
  // dsn_describe: an app's report of what it drew in `rect` (panel pixels,
  // already cut to the safe area), `len` bounds-checked bytes. Only for tests:
  // a device ignores it. 0, or DSN_ERR_INVALID for a report the host refuses.
  virtual int describe(const freeink::ui::Rect&, const uint8_t*, uint32_t) { return 0; }

  // ---- storage (synchronous) ----  return bytes produced, or a DSN_ERR_*
  virtual int fsRead(const char*, uint8_t*, uint32_t) { return -4; }
  // Up to `cap` bytes starting at `offset`; 0 at or past the end of the file.
  virtual int fsReadAt(const char*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int fsWrite(const char*, const uint8_t*, uint32_t) { return -4; }
  virtual int fsList(const char*, char*, uint32_t) { return -4; }
  virtual int fsDelete(const char*) { return -4; }
  virtual int fsAppDir(char*, uint32_t) { return -4; }
  // Makes the folder at `path` if it is missing (its parent exists): 0 when
  // the folder is there after.
  virtual int fsMakeDir(const char*) { return -4; }
  // Store an opaque key for a content path (host-specific key store). `expires`
  // is Unix seconds, 0 = none.
  virtual int keystore(const char*, const uint8_t*, uint32_t, uint32_t) { return -4; }
  // dsn_image_draw: decode the JPEG or PNG at `path`, fit it to maxW x maxH
  // (1..DSN_IMAGE_BOX_MAX, keeping its shape) and dither it to 1 bit, in the
  // host's memory, never the app's: sets `pixels` to its rows of (w + 7) / 8
  // bytes, a set bit ink, and returns w << 16 | h, or DSN_ERR_IO (not there),
  // DSN_ERR_FORMAT or DSN_ERR_NO_MEMORY (no room for the decoder or pixels).
  // They stay valid until the next call or the app's end; a host keeps the
  // last picture to give it again, without decoding, for the same path, box,
  // file size and modification time.
  virtual int imagePixels(const char*, uint32_t, uint32_t, const uint8_t*&) { return -4; }

  // ---- launcher / home ----  for an app set as the device's home screen
  // Recent books, newline-separated records of "path\ttitle\tauthor\tpercent".
  virtual int recents(char*, uint32_t) { return -4; }
  // A window of up to DSN_SHELF_PAGE_MAX rows, recently opened first, then
  // recently added. The same path never appears in both groups. Uses recents()
  // format with percent set to -1, or a blank line for an unreadable row.
  // Returns bytes of complete lines, zero past the end, or DSN_ERR_*.
  virtual int recentShelf(uint32_t, uint32_t, char*, uint32_t) { return -4; }
  // Saved reading progress for a book: 0-100, or -1 if none.
  virtual int bookProgress(const char*) { return -1; }
  // A book's cover as a 1-bit bitmap scaled to `height`: writes {u16 w, u16 h}
  // then w*h MSB-first bits. Returns bytes written, 0 if the book has no cover,
  // or DSN_ERR_UNAVAILABLE where covers aren't supported (no PSRAM). May be slow
  // the first time (the cover is decoded and cached), so request one per redraw.
  virtual int bookCover(const char*, uint32_t, uint8_t*, uint32_t) { return -4; }

  // ---- crypto (synchronous) ----  return bytes written, or a DSN_ERR_*
  virtual int hash(int, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int aesCbc(int, const uint8_t*, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }  // keyiv = 32 bytes
  virtual int rsaEncrypt(const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int rsaDecrypt(int, const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int rsaSign(int, const uint8_t*, uint32_t, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int pkcs12Parse(const uint8_t*, uint32_t, const char*, uint8_t*, uint32_t) { return -4; }

  // ---- board (synchronous) ----
  virtual int backlightSet(int, int) { return -4; }
  virtual int backlightGet() { return -4; }
  virtual int battery() { return -4; }
  virtual int haptic(int, int) { return -4; }
  virtual int accel(uint8_t*) { return -4; }  // 6 bytes: int16 x,y,z milli-g, LE

  // Bring up Wi-Fi by attempting the device's saved networks. Async: returns
  // kPending, then poll() reports 0 (connected) or a DSN_ERR_*. A no-op that
  // returns 0 immediately when already connected.
  virtual int wifiConnectStart() { return -4; }

  // ---- async: Start returns a final code, or kPending (then poll() each tick).
  //            The out buffer passed to Start is filled by the service. ----
  // keygen fills both buffers; its final code packs pubLen << 16 | privLen.
  virtual int keygenStart(uint32_t, uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int netStart(const char*, const uint8_t*, uint32_t, uint8_t*, uint32_t) { return -4; }
  virtual int fetchStart(const char*, const char*) { return -4; }
  // http_request_to_sd, beside fetchStart so a firmware's fetch_to_sd stays
  // as it is: the response body saved at `dest` whole or not at all. Bytes
  // written, or DSN_ERR_CANCELLED (the reader stopped it), DSN_ERR_TOO_BIG,
  // DSN_ERR_IO (no answer, or not a 2xx: the binding makes a 401 or 403
  // DSN_ERR_DENIED from the head). A firmware with SecureNet keeps the
  // request and calls runDownload (DessenDownload.h) where it runs network
  // work, rather than download it itself. The host draws nothing for it.
  //
  // The same call starts a background download (download_start): the app
  // then runs on while it runs, FreeInkHost::downloadRunning() is true, and
  // the host keeps handing the app its input and stepping it. poll() is
  // asked at each such step and reports the end as for http_request_to_sd.
  virtual int downloadStart(const Download&, ResponseHead&) { return -4; }
  // The background download moved: the bytes saved and the whole size (0
  // unknown). Asked at each step while the app waits on it; true when there
  // is news since the last true. A host answers true once the size is known,
  // then about once a second while bytes come (poll() reports the end), and
  // steps the app when it has news, so DSN_EV_DOWNLOAD reaches it.
  virtual bool downloadMoved(uint32_t&, uint32_t&) { return false; }
  // Stop the download in flight (download_cancel, or the app is ending); poll()
  // then reports DSN_ERR_CANCELLED once the transfer has unwound, with no file
  // kept, or its end if it ended first. Called from where the app steps, so a
  // host that runs the transfer elsewhere sets a flag that transfer reads.
  virtual void downloadCancel() {}
  // The keyboard opens on `initial` (initialLen bytes, not NUL-terminated,
  // never more than cap; empty for text_input) and answers into out.
  virtual int textInputStart(const char*, const char*, uint32_t, char*, uint32_t) { return -4; }
  // Poll the single outstanding async op. Returns kPending or a final code; on a
  // two-output op (keygen) sets the secondary length via the op's own state.
  virtual int poll() { return -4; }
};

}  // namespace dessen
