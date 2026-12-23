#include "Session.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>

#include "Manifest.h"

namespace dessen {
namespace {

// The binding takes a plain function for its random numbers, so the seed is
// here; each session sets it as it starts, so every run of a walk draws the
// same numbers.
uint32_t seed = 0;
uint32_t seeded() { return seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; }
// The system's random numbers. std::random_device, not arc4random: glibc has
// arc4random only from 2.36, and dsn's Linux release builds on 2.35.
uint32_t osRandom() {
  static std::random_device device;
  return device();
}

// Why the VM refused an image (dvm_load), for the error line.
std::string refusal(int reason) {
  switch (reason) {
    case DVM_LOAD_VERSION:
      return "built against another dessen API version: rebuild the app with this SDK";
    case DVM_LOAD_RVC:
      return "built with compressed instructions (rv32imc), which this runtime leaves out "
             "(it is built without DVM_RVC): build the app for rv32im";
    default:
      return "not a valid dessen app";
  }
}

}  // namespace

Session::Session(const RunConfig& config)
    : input(config.echo ? stdin : nullptr), config_(config), mem_(1u << 20, 0),
      services_(config.fsRoot, "/app", config.netRoot) {
  screen_.width = config.width, screen_.height = config.height;
  screen_.hasTouch = config.hasTouch, screen_.hasButtons = config.hasButtons;
  target_.echo = config.echo;
  target_.detail = config.detail;
  services_.input = &input;
  services_.onDescribe = [this](const std::string& line) { target_.add(line); };
  services_.onProgress = [this](const freeink::ui::Rect& filled) {
    // The host's own drawing: not under the clip the app has set.
    const freeink::ui::Rect clip = target_.clipRect();
    target_.setClipRect({0, 0, screen_.width, screen_.height});
    target_.fill(filled, freeink::ui::Paint::solid(freeink::ui::Color::Black), 0, freeink::ui::CornersAll);
    target_.setClipRect(clip);
    if (!backAfterCancel_) show();  // else held, as the app's frame is
  };
  services_.fixedNow = config.now;
  if (config.hints) services_.hintHeight = 40;
  services_.fakeCovers = config.covers;
}

void Session::emit(const std::string& line) {
  if (config_.echo) puts(line.c_str());
  else target_.ops.push_back(line);
}

void Session::show() {
  emit("refresh");
  if (snapshot_) snapshot_->refreshed();
}

int Session::start() {
  if (!services_.readHostData(error_)) return ended_ = true, 2;
  services_.makeAppFolder();
  FILE* f = fopen(config_.image.c_str(), "rb");
  // As perror() words it: the runner printed it so before the session.
  if (!f) return error_ = config_.image + ": " + strerror(errno), ended_ = true, 2;
  const size_t len = fread(mem_.data(), 1, mem_.size(), f);
  const bool whole = feof(f);
  fclose(f);
  if (!whole) return error_ = "image larger than 1048576 bytes", ended_ = true, 2;

  std::string manifest = config_.manifest;
  if (manifest.empty()) {
    const size_t slash = config_.image.rfind('/');
    manifest = (slash == std::string::npos ? std::string() : config_.image.substr(0, slash + 1)) + "manifest.json";
    if (!std::ifstream(manifest)) manifest.clear();
  }
  if (!manifest.empty()) {
    std::ifstream in(manifest);
    if (!in) return error_ = manifest + ": " + strerror(errno), ended_ = true, 2;
    std::stringstream text;
    text << in.rdbuf();
    unsigned needs = 0;
    if (!parseRequires(text.str(), needs))
      return error_ = manifest + ": \"requires\" is not a list of words", ended_ = true, 2;
    if (!meets(needs, screen_.hasTouch, screen_.hasButtons, config_.psram))
      return error_ = manifest + ": this board cannot drive the app", ended_ = true, DSN_EXIT_NEEDS;
  }

  if (!host_.load(mem_.data(), static_cast<uint32_t>(len), static_cast<uint32_t>(mem_.size()))) {
    dvm_t refused;  // dvm_load says why, and changes nothing when it refuses
    return error_ = refusal(dvm_load(&refused, mem_.data(), static_cast<uint32_t>(len),
                                     static_cast<uint32_t>(mem_.size()))),
           ended_ = true, 2;
  }
  seed = config_.seed | (config_.seed ? 1 : 0);
  host_.setRandom(config_.seed ? seeded : osRandom);
  host_.setPsram(config_.psram);  // the board the manifest was checked against
  host_.setServices(&services_);
  if (config_.snapshot) {
    snapshot_ = std::make_unique<Snapshot>(screen_.width, screen_.height);
    target_.also = &snapshot_->target;
    if (config_.detail)
      emit("# line heights " + std::to_string(lineHeight(0)) + " " + std::to_string(lineHeight(1)) + " " +
           std::to_string(lineHeight(2)));
  }
  return 0;
}

void Session::run() {
  while (!ended_) {
    // A download gone silent (its fixture's .stall) moves no more: the input
    // decides. It parks the app, so only Back reaches it, and stops it, as on
    // a device; anything else is dropped. A tap on the app's back button
    // (back_button) is Back, there and everywhere, as on a device.
    const bool parked = services_.downloadStalled() && host_.state() == State::Busy;
    if (waiting_ && backAfterCancel_) {
      // The Back that stopped a download is the app's too, as on a device:
      // it does what Back does there once the app has had DSN_ERR_CANCELLED.
      waiting_ = backAfterCancel_ = false;
      in_.back = true;
    } else if (waiting_ || parked) {
      const int c = input.get();
      if (c == EOF) {
        // The runner stops here; a test may add more events and run again.
        if (config_.echo) ended_ = true;
        return;
      }
      waiting_ = false;
      in_.confirm = c == 'c' || c == 'C', in_.back = c == 'b', in_.prev = c == 'p', in_.next = c == 'n';
      if ((c == 't' || c == 'T') && input.point(in_.touchX, in_.touchY)) {
        if (c == 't' && services_.backTapped(in_.touchX, in_.touchY)) in_ = {}, in_.back = true;
        else in_.touchReleased = true, in_.longPress = c == 'T';
      }
      if (parked) {
        const bool back = in_.back;
        in_ = {};
        if (!back) continue;
        services_.downloadCancel();
        backAfterCancel_ = true;
      }
      if (c == 'C') host_.markHeld();
      if (c == '^') swipe_ = FreeInkHost::SwipeUp;
      if (c == 'v') swipe_ = FreeInkHost::SwipeDown;
      if (c == '<') swipe_ = FreeInkHost::SwipeLeft;
      if (c == '>') swipe_ = FreeInkHost::SwipeRight;
    }
    const State state = host_.step(target_, screen_, in_, swipe_, 1000000);
    in_ = {}, swipe_ = FreeInkHost::SwipeNone;
    if (host_.takeRefreshRequest()) {
      if (backAfterCancel_) {
        // The Back that stopped a download comes next: what the app shows
        // until then never reaches the panel, as on a device, and the screen
        // the Back leads to is the next one shown.
        emit("# held");
        holding_ = true;
      } else {
        show();
        holding_ = false;
      }
    }
    if (holding_ && !backAfterCancel_ && state == State::Waiting) {
      // The Back drew nothing to show and the app waits: the frame held for
      // it is shown now. An app the Back ended shows nothing more.
      emit("# unheld");
      show();
      holding_ = false;
    }
    if (state == State::Launch) {
      char note[DSN_BOOK_PATH_MAX + 32];
      if (host_.launch() == Launch::Home) {
        snprintf(note, sizeof note, "[launch home %d]", host_.launchHomeDest());
      } else {
        const char* k = host_.launch() == Launch::Reader     ? "reader"
                        : host_.launch() == Launch::Settings ? "settings"
                        : host_.launch() == Launch::App      ? "app"
                                                             : "browser";
        snprintf(note, sizeof note, "[launch %s %s]", k, host_.launchPath());
      }
      emit(note);
      ended_ = true;
      return;
    }
    if (state == State::Exited && config_.detail) emit("[exit " + std::to_string(host_.exitCode()) + "]");
    if (state == State::Exited || state == State::Faulted) {
      if (state == State::Exited && host_.panicMessage()[0]) error_ = std::string("app panicked: ") + host_.panicMessage();
      if (state == State::Faulted) {
        char fault[64];
        snprintf(fault, sizeof fault, "FAULT at 0x%08x (pc 0x%08x)", host_.vm().fault_addr, host_.vm().pc);
        error_ = fault;
      }
      ended_ = true;
      return;
    }
    if (state == State::Waiting) waiting_ = true;
  }
}

int Session::status() const {
  if (host_.state() == State::Faulted) return host_.vm().fault_addr != host_.vm().pc ? 101 : 102;
  return host_.state() == State::Exited ? host_.exitCode() & 0xff : 0;
}

}  // namespace dessen
