// Runs a dessen app against the FreeInk SDK: drawing syscalls go to a
// freeink::ui::DrawTarget, events come from a freeink::ui::InputSnapshot. Any
// firmware built on FreeInkUI can host apps with this; the apps themselves
// contain no SDK code.
#pragma once
#include <FreeInkUICore.h>

#include "../sdk/dessen_abi.h"
#include "../vm/dessen_vm.h"
#include "DessenServices.h"

namespace dessen {

enum class State : uint8_t {
  Running, // call step() again
  Waiting, // blocked until the next input event
  Busy,    // an async call is in flight; call step() again to poll it
  Launch,  // the app asked the host to open a firmware screen and exit
  Exited,
  Faulted,
};

// What a launcher/home app asked the host to open (see State::Launch). The host
// opens the screen and tears the app down; the app does not resume.
enum class Launch : uint8_t { None, Reader, Settings, Browser, Home, App };

class Services;

class FreeInkHost {
 public:
  // `mem` already holds the app image in its first `len` bytes (read it from
  // storage straight into the block) and is `memCap` bytes long. The caller
  // owns it and must keep it alive while the app runs.
  bool load(uint8_t* mem, uint32_t len, uint32_t memCap);

  // Call once per UI loop tick. Runs the app until it waits for input, asks
  // for a refresh, exits, faults, or has used `budget` instructions, so a
  // runaway app cannot stall the firmware.
  //
  // The app's coordinate space is device.safeRect(): it cannot draw under a
  // bezel, and taps outside the safe area are not delivered.
  // A touch swipe for this step. dessen carries it itself rather than on the
  // shared InputSnapshot, since the SDK has no vertical-swipe field and nothing
  // outside dessen needs one.
  enum Swipe { SwipeNone = 0, SwipeUp, SwipeDown, SwipeLeft, SwipeRight };
  State step(freeink::ui::DrawTarget& target, const freeink::ui::DeviceContext& device,
             const freeink::ui::InputSnapshot& input, Swipe swipe = SwipeNone, uint32_t budget = 200000);

  // The input passed to the next step() came from a Left or Right key, not Up
  // or Down, so its PREV/NEXT carries DSN_EV_SIDEWAYS. A firmware that folds
  // both pairs into InputSnapshot::prev/next calls this just before that step;
  // the step consumes it whatever state the app is in.
  void markSideways() { sideways_ = true; }

  // The Confirm passed to the next step() was held past the firmware's long
  // press, so its CONFIRM carries DSN_EV_HELD. Called just before that step,
  // and consumed by it, as markSideways is.
  void markHeld() { held_ = true; }

  // Entropy for the app's random() call, e.g. esp_random. Without one the
  // app gets a weak fallback sequence, fine for tests and nothing else.
  void setRandom(uint32_t (*source)()) { random_ = source; }

  // Whether the board has PSRAM, for dsn_device's has_psram: the host's own
  // answer, the one it checks a manifest's "requires" against. None until set.
  void setPsram(bool has) { psram_ = has; }

  // Install the capability services (storage, crypto, net, clock, board, text
  // input). Without them every capability call returns DSN_ERR_UNAVAILABLE.
  // The caller owns the pointer and must outlive the host.
  void setServices(Services* services) { services_ = services; }

  // Async helpers, called from the generated dispatch. Each prepares the call,
  // then either completes synchronously (sets x[10], returns 0 to keep running)
  // or parks the app (returns kBusy). Not for direct use.
  int beginNet(const uint8_t* head, uint32_t headLen, const uint8_t* body, uint32_t bodyLen, uint8_t* resp,
               uint32_t respCap);
  int beginFetch(const uint8_t* url, uint32_t urlLen, const uint8_t* dest, uint32_t destLen);
  int beginDownload(const uint8_t* request, uint32_t requestLen, const uint8_t* body, uint32_t bodyLen,
                    const uint8_t* dest, uint32_t destLen);
  const ResponseHead& responseHead() const { return head_; }  // http_response_head
  int beginBackground(const uint8_t* request, uint32_t requestLen, const uint8_t* body, uint32_t bodyLen,
                      const uint8_t* dest, uint32_t destLen);   // download_start
  int downloadStatus(uint8_t* progress, uint32_t cap) const;  // download_status
  int beginDownloadCancel();                                   // download_cancel
  int beginTextInput(const char* prompt, const uint8_t* initial, uint32_t initialLen, uint8_t* out, uint32_t cap);
  int beginKeygen(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap);
  int beginWifi();
  int requestLaunch(int kind, const uint8_t* path, uint32_t pathLen); // open_book/settings/browser
  int requestLaunchHome(int dest);                                   // open_home
  int setClip(int32_t x, int32_t y, int32_t w, int32_t h);           // set_clip
  int buttonHints(const uint8_t* labels, uint32_t len);              // button_hints
  int panicked(const uint8_t* text, uint32_t len);                   // panic
  Services* services() const { return services_; }

  // After step() returns State::Launch, what the app asked to open and (for the
  // reader) the book path. The host acts on these, then discards the app.
  Launch launch() const { return launch_; }
  const char* launchPath() const { return launchPath_; }
  int launchHomeDest() const { return launchHomeDest_; } // DSN_HOME_* for Launch::Home

  // A background download (download_start) runs: the app is not parked for
  // it, so the host keeps handing it input and stepping it, and steps it when
  // Services::downloadMoved or poll() has news. When the app ends (exit,
  // panic, a fault, an open_* launch) the binding has already called
  // Services::downloadCancel; the host lets the transfer unwind before it
  // drops its services. The transfer never touches the app's memory.
  bool downloadRunning() const { return background_; }

  // True once after the app asked for the panel to be updated.
  bool takeRefreshRequest() {
    const bool r = refresh_;
    refresh_ = false;
    return r;
  }
  State state() const { return state_; }
  int exitCode() const { return static_cast<int>(vm_.x[10]); }
  // Why the app panicked, once it ended through the panic call (exit code
  // DSN_EXIT_PANIC): its text, printable and bounded. Empty otherwise.
  const char* panicMessage() const { return panic_; }
  const dvm_t& vm() const { return vm_; } // fault_addr, pc, icount for diagnostics

 private:
  static int onEcall(dvm_t* vm, void* self);
  uint32_t nextRandom();

  dvm_t vm_{};
  State state_ = State::Exited;
  bool refresh_ = false;
  uint32_t (*random_)() = nullptr;
  uint32_t fallbackSeed_ = 0x9e3779b9u;
  Services* services_ = nullptr;
  // What came back for the last request, and whether the async call in flight
  // is a download, whose 401 or 403 the binding itself makes DSN_ERR_DENIED.
  ResponseHead head_;
  bool downloading_ = false;
  // The background download: running (until poll() gave its end), its app
  // parked in download_cancel, an event owed, its end (DSN_PENDING while it
  // runs, DSN_ERR_UNAVAILABLE before the first), and its last progress. Its
  // POST body is copied here, as the app runs on.
  bool background_ = false, cancelling_ = false, news_ = false;
  int end_ = DSN_ERR_UNAVAILABLE;
  uint32_t received_ = 0, total_ = 0;
  std::unique_ptr<uint8_t[]> body_;
  uint32_t downloadEvent();
  bool refused();  // DSN_ERR_BUSY for an async call while a background download runs
  void ended(int code);
  int finished(int code);
  int startDownload(char* text, uint32_t len, const uint8_t* body, uint32_t bodyLen, const uint8_t* dest,
                    uint32_t destLen);
  Launch launch_ = Launch::None;
  char launchPath_[DSN_BOOK_PATH_MAX + 1] = {0};
  int launchHomeDest_ = 0;
  freeink::ui::DrawTarget* target_ = nullptr;
  freeink::ui::DeviceContext device_{};
  freeink::ui::Rect clip_{};      // the app's clip, panel coordinates
  freeink::ui::Rect outerClip_{}; // the firmware's, restored after each step
  bool clipped_ = false;
  bool clipTouched_ = false;
  bool sideways_ = false;
  bool held_ = false;
  bool psram_ = false;
  // The panic call's text.
  char panic_[DSN_PANIC_TEXT_MAX + 1] = {0};

 public:
  void randomBytesInto(uint8_t* out, uint32_t n); // fills from service or fallback
};

} // namespace dessen
