// One run of a dessen app on the desktop: the VM, the FreeInk binding, the
// desktop services, the recording draw target and, when asked, FreeInk's own
// framebuffer (Snapshot). The runner (main.cpp) drives one from stdin; the
// Dessen CLI's dsn, which compiles this in, from text, pausing when the text
// runs out.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "DesktopServices.h"
#include "DessenFreeInk.h"
#include "Input.h"
#include "Snapshot.h"
#include "TraceTarget.h"

namespace dessen {

struct RunConfig {
  std::string image;     // the app's .bin
  int16_t width = 800, height = 480;
  bool hasTouch = false, hasButtons = true;
  bool psram = false;
  // The manifest whose "requires" the board must meet. Empty: a manifest.json
  // beside the image, if there is one (the SD-card layout).
  std::string manifest;
  uint32_t seed = 0;     // 0: the OS's randomness; else the binding's xorshift from it
  long long now = -1;    // the clock stopped here; -1: DESSEN_NOW or the real clock
  std::string fsRoot, netRoot;
  bool hints = false, covers = false;
  bool detail = false;   // every argument of every draw call (the screen tests)
  bool snapshot = false; // draw through FreeInk's framebuffer and measure with its fonts
  bool echo = true;      // print the trace as it comes; off, it is kept in lines()
};

class Session {
 public:
  explicit Session(const RunConfig& config);
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // Loads the image and checks the manifest. 0, or the runner's exit status
  // (2: a bad image or manifest, DSN_EXIT_NEEDS: the board cannot drive the
  // app) with the reason in error(). Makes the app's folder in the storage
  // root when it is not there, as a device always has it.
  int start();
  // Runs until the app waits for an event the input does not have yet, or ends.
  void run();

  Input input;
  bool ended() const { return ended_; }
  // The runner's exit status: the app's exit code, 101/102 on a fault, 0 when
  // it is waiting or launched something.
  int status() const;
  // What the runner prints on stderr at the end: a fault, or the reason start failed.
  const std::string& error() const { return error_; }
  // Kept when echo is off: each draw call, "refresh", and "[...]" notes.
  const std::vector<std::string>& lines() const { return target_.ops; }
  int lineHeight(int font) const { return target_.lineHeight(static_cast<freeink::ui::FontId>(font)); }
  // The last refreshed frame as a PNG, empty when none.
  std::vector<uint8_t> png() const { return snapshot_ ? snapshot_->png() : std::vector<uint8_t>(); }
  const Snapshot* snapshot() const { return snapshot_.get(); }

  // The rect the app gave back_button (panel pixels; empty when none): where
  // a tap is Back, for a test that taps the way back while no frame shows it.
  const freeink::ui::Rect& backButton() const { return services_.backButtonRect(); }

  FreeInkHost& host() { return host_; }
  uint8_t* memory() { return mem_.data(); }

 private:
  void emit(const std::string& line);
  void show();  // the frame reaches the panel

  RunConfig config_;
  std::vector<uint8_t> mem_;
  freeink::ui::DeviceContext screen_;
  FreeInkHost host_;
  DesktopServices services_;
  TraceTarget target_;
  std::unique_ptr<Snapshot> snapshot_;
  freeink::ui::InputSnapshot in_{};
  FreeInkHost::Swipe swipe_ = FreeInkHost::SwipeNone;
  bool waiting_ = false, ended_ = false;
  bool backAfterCancel_ = false;  // Back stopped a download: the app gets it once it waits
  // The app refreshed between that stop and its Back: the frame is held off
  // the panel ("# held"), shown only if the Back draws nothing ("# unheld").
  bool holding_ = false;
  std::string error_;
};

}  // namespace dessen
