// The desktop runner's picture of the screen: FreeInk's own framebuffer
// target (DisplayTarget: real glyphs, dithered grays, bitmaps), and the last
// frame the app refreshed as a 1-bit PNG. DESSEN_SNAPSHOT=<file.png> turns it
// on in the runner; the screen tests, in the Dessen CLI's dsn, compare it.
#pragma once
#include <FreeInkUIDisplayTarget.h>

#include <cstdint>
#include <vector>

#include "Png.h"

// The fonts the pictures are drawn with: FreeInk's bundled Noto Sans for body
// text (34 px lines) and its gallery fonts for the small (18 px) and title
// (43 px) slots. Not the firmware's own fonts (an X4's are Ubuntu 10 and 12,
// 24 and 29 px lines; docs/renderer-differences.md), but real glyph metrics:
// text that stops fitting shows.
#include <gallery_font.h>          // $(FREEINK_SDK)/libs/ui/FreeInkUI/tools
#include <keyboard_gallery_font.h>

struct Snapshot {
  int16_t width, height, rowBytes;
  std::vector<uint8_t> fb, shown;
  freeink::ui::DisplayTarget target;

  // A white page the size of the screen, drawn as is (no rotation).
  Snapshot(int16_t w, int16_t h)
      : width(w), height(h), rowBytes(static_cast<int16_t>((w + 7) / 8)), fb(static_cast<size_t>(rowBytes) * h, 0xFF),
        target(fb.data(), w, h, rowBytes, freeink::ui::Orientation::LandscapeCounterClockwise) {
    target.setFont(0, freeink::ui::kNotoSansSmallFont);
    target.setFont(1, freeink::ui::kNotoSansFont);
    target.setFont(2, freeink::ui::kKeyboardGalleryFont);
  }

  void refreshed() { shown = fb; }

  // The last refreshed frame as a PNG: 1-bit grayscale, a set bit white, as in
  // the framebuffer. Empty when nothing was refreshed.
  std::vector<uint8_t> png() const {
    if (shown.empty()) return {};
    return dessen::png::encodeGray1(shown.data(), width, height, rowBytes);
  }

  // png() written to `path`. False when nothing was refreshed or the file fails.
  bool write(const char* path) const {
    const std::vector<uint8_t> data = png();
    return !data.empty() && dessen::png::writeFile(path, data);
  }
};
