#include "DessenFreeInk.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../sdk/dessen_abi.h"
#include "DessenServices.h"

namespace dessen {
namespace {

using namespace freeink::ui;

enum { kExit = 1, kWait, kYield, kBusy, kLaunch }; // positive stop codes for dvm_run
constexpr uint32_t kStrMax = 200;  // longest text an app can pass in one call
constexpr uint32_t kPathMax = 255; // longest storage path

// The app's view of the screen: the safe area's size, and where its top-left
// corner sits on the panel.
struct View {
  int16_t width, height, originX, originY;
};

View viewOf(const DeviceContext& device) {
  const Rect safe = device.safeRect();
  if (safe.empty() || safe.x < 0 || safe.y < 0 || safe.right() > device.width || safe.bottom() > device.height)
    return View{device.width, device.height, 0, 0}; // nonsense insets: use the whole panel
  return View{safe.width, safe.height, safe.x, safe.y};
}

uint32_t eventOf(const InputSnapshot& in, View view, FreeInkHost::Swipe swipe, bool sideways) {
  if (in.confirm) return DSN_EV_CONFIRM;
  if (in.back) return DSN_EV_BACK;
  switch (swipe) {
    case FreeInkHost::SwipeUp: return DSN_EV_SWIPE_UP;
    case FreeInkHost::SwipeDown: return DSN_EV_SWIPE_DOWN;
    case FreeInkHost::SwipeLeft: return DSN_EV_SWIPE_LEFT;
    case FreeInkHost::SwipeRight: return DSN_EV_SWIPE_RIGHT;
    default: break;
  }
  if (in.swipeLeft) return DSN_EV_SWIPE_LEFT;
  if (in.swipeRight) return DSN_EV_SWIPE_RIGHT;
  const uint32_t key = sideways ? DSN_EV_SIDEWAYS : 0;
  if (in.prev || in.focusPrev) return DSN_EV_PREV | key;
  if (in.next || in.focusNext) return DSN_EV_NEXT | key;
  if (in.touchReleased) {  // a tap, or a press-and-hold, both with coordinates
    const int32_t x = in.touchX - view.originX, y = in.touchY - view.originY;
    if (in.touchX < 0 || in.touchY < 0 || x < 0 || y < 0 || x >= view.width || y >= view.height) return 0;
    const uint32_t kind = in.longPress ? DSN_EV_LONG_PRESS : DSN_EV_TAP;
    return kind | (static_cast<uint32_t>(x) & 0xfff) << 8 | (static_cast<uint32_t>(y) & 0xfff) << 20;
  }
  return 0;
}

// --- Sanitizers. Everything an app passes is untrusted; these are the only
// --- way app values reach the draw target. Used by the generated dispatch.

// NUL-terminated host copy of guest text, cut at kStrMax. NULL if out of range.
const char* guestStr(dvm_t* vm, uint32_t addr, uint32_t len, char* buf) {
  if (len > kStrMax) len = kStrMax;
  const void* s = dvm_ptr(vm, addr, len);
  if (!s) return nullptr;
  memcpy(buf, s, len);
  buf[len] = '\0';
  return buf;
}

// App rectangle -> panel rectangle, clipped to the safe area. Empty if nothing is left.
Rect clip(int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  if (w <= 0 || h <= 0 || x >= view.width || y >= view.height) return Rect{};
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (w > view.width - x) w = view.width - x;
  if (h > view.height - y) h = view.height - y;
  if (w <= 0 || h <= 0) return Rect{};
  return Rect{static_cast<int16_t>(x + view.originX), static_cast<int16_t>(y + view.originY), static_cast<int16_t>(w),
              static_cast<int16_t>(h)};
}

// App point -> panel point, pinned inside the safe area (callers check it is non-empty).
Point pin(int32_t x, int32_t y, View view) {
  return Point{static_cast<int16_t>((x < 0 ? 0 : x >= view.width ? view.width - 1 : x) + view.originX),
               static_cast<int16_t>((y < 0 ? 0 : y >= view.height ? view.height - 1 : y) + view.originY)};
}

static_assert(offsetof(dsn_device_info, hint_height) == 22 && sizeof(dsn_device_info) == 24,
              "dsn_device_info is read by offset in other languages");

// `hints` is the host's band along the bottom of the panel; the app is told
// how much of it falls inside its drawable area.
uint32_t writeDeviceInfo(const DeviceContext& device, View view, int hints, uint8_t* out, uint32_t len) {
  dsn_device_info info{};
  info.width = static_cast<uint16_t>(view.width);
  info.height = static_cast<uint16_t>(view.height);
  info.panel_width = static_cast<uint16_t>(device.width);
  info.panel_height = static_cast<uint16_t>(device.height);
  info.inset_top = static_cast<uint16_t>(view.originY);
  info.inset_left = static_cast<uint16_t>(view.originX);
  info.inset_right = static_cast<uint16_t>(device.width - view.originX - view.width);
  info.inset_bottom = static_cast<uint16_t>(device.height - view.originY - view.height);
  info.min_touch = static_cast<uint16_t>(device.minTouchSize);
  info.has_touch = device.hasTouch;
  info.has_buttons = device.hasButtons;
  info.orientation = static_cast<uint8_t>(device.orientation);
  if (hints > 0) {
    const int32_t inside = view.originY + view.height - (device.height - hints);
    info.hint_height = static_cast<uint16_t>(inside < 0 ? 0 : inside > view.height ? view.height : inside);
  }
  const uint32_t n = len < sizeof info ? len : sizeof info; // older apps may ask for less
  memcpy(out, &info, n);
  return n;
}

// The overlap of two rectangles; zero-sized at a's corner when they do not meet.
Rect intersect(Rect a, Rect b) {
  const int32_t left = a.x > b.x ? a.x : b.x, top = a.y > b.y ? a.y : b.y;
  const int32_t right = a.right() < b.right() ? a.right() : b.right();
  const int32_t bottom = a.bottom() < b.bottom() ? a.bottom() : b.bottom();
  if (right <= left || bottom <= top) return Rect{a.x, a.y, 0, 0};
  return Rect{static_cast<int16_t>(left), static_cast<int16_t>(top), static_cast<int16_t>(right - left),
              static_cast<int16_t>(bottom - top)};
}

Paint paint(uint32_t color) {
  switch (color) {
    case DSN_BLACK: return Paint::solid(Color::Black);
    case DSN_LIGHT_GRAY: return Paint::solid(Color::LightGray);
    case DSN_DARK_GRAY: return Paint::solid(Color::DarkGray);
    case DSN_SCRIM: return Paint::dither(Color::LightGray);
    default: return Paint::solid(Color::White);
  }
}

// Fills `vis`, the visible part of an app rect `w` x `h`, in panel coordinates.
// FreeInk's light gray inks even columns of even rows only, so a grey area one
// pixel thin on an odd row or column would draw nothing. It is drawn as every
// other pixel in ink instead, where x + y is odd in app coordinates: the 50%
// checkerboard the other xpui backends draw grey with. Like any fill, it
// replaces what is under it. The tile starts at the rect, so its phase is
// picked from where the rect lies.
void fillArea(DrawTarget& target, View screen, int32_t w, int32_t h, Rect vis, uint32_t color) {
  if (vis.empty()) return;
  if (color != DSN_LIGHT_GRAY || (w > 1 && h > 1)) return target.fill(vis, paint(color));
  static constexpr uint8_t kEven[] = {0x80, 0x40}, kOdd[] = {0x40, 0x80};  // ink where x + y in the tile is even, odd
  const bool odd = ((vis.x - screen.originX + vis.y - screen.originY) & 1) != 0;
  target.fill(vis, Paint::solid(Color::White));
  target.fill(vis, Paint::bitmapFill(BitmapFill{BitmapRef{odd ? kEven : kOdd, 2, 2, BitmapFormat::BW1}, BitmapMode::Tile}));
}

// ---- Geometry crossing the safe area's edge. A target that can clip draws the
// ---- whole shape under a clip of the visible part, so the edge cuts it where
// ---- it crosses. FreeInk's clipping is optional per board, so without it the
// ---- host cuts the geometry itself: nothing unclipped ever reaches the SDK.

// The safe area as a panel rect.
Rect areaOf(View view) { return Rect{view.originX, view.originY, view.width, view.height}; }

bool inside(int32_t x, int32_t y, View view) { return x >= 0 && y >= 0 && x < view.width && y < view.height; }

// Whether x,y,w,h reaches past the safe area on any side.
bool crosses(int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  return x < 0 || y < 0 || x + w > view.width || y + h > view.height;
}

// Runs `draw` with the target clipped to `vis` within the clip already set
// (the app's, inside the firmware's), then restores that clip. False, with
// nothing drawn, when the target cannot clip.
template <typename Draw>
bool underClip(DrawTarget& target, Rect vis, Draw draw) {
  const Rect prev = target.clipRect();
  const Rect both = intersect(vis, prev);
  if (!target.setClipRect(both)) return false;
  if (!both.empty()) draw();
  target.setClipRect(prev);
  return true;
}

// The corners a cut leaves whole: one on an edge the safe area cut would be a
// false rounded corner at the panel's edge, so it is drawn square.
uint8_t wholeCorners(int32_t x, int32_t y, int32_t w, int32_t h, View view) {
  uint8_t keep = CornersAll;
  if (x < 0) keep &= ~(CornerTopLeft | CornerBottomLeft);
  if (y < 0) keep &= ~(CornerTopLeft | CornerTopRight);
  if (x + w > view.width) keep &= ~(CornerTopRight | CornerBottomRight);
  if (y + h > view.height) keep &= ~(CornerBottomLeft | CornerBottomRight);
  return keep;
}

// A box in app coordinates, both ends included, in 64 bits.
struct Box {
  int64_t x0, y0, x1, y1;
};

// The safe area grown by `by` on every side (shrunk, for a negative `by`).
Box around(View view, int64_t by) { return Box{-by, -by, view.width - 1 + by, view.height - 1 + by}; }

// n / d rounded to the nearest whole number, halves away from zero; d > 0.
int64_t nearest(int64_t n, int64_t d) { return n >= 0 ? (2 * n + d) / (2 * d) : -((-2 * n + d) / (2 * d)); }

// The app rect cut to the safe area grown by `by`, in panel coordinates. A
// shape whose curves and stroke lie within `by` of their own edges draws the
// same on the safe area from the cut rect as from the whole one, and the SDK
// never walks more than the panel plus `by` round it, however big the rect.
Rect trimmed(int32_t x, int32_t y, int32_t w, int32_t h, View view, int64_t by) {
  const Box box = around(view, by);
  const int64_t left = x > box.x0 ? x : box.x0, top = y > box.y0 ? y : box.y0;
  const int64_t right = int64_t{x} + w < box.x1 + 1 ? int64_t{x} + w : box.x1 + 1;
  const int64_t bottom = int64_t{y} + h < box.y1 + 1 ? int64_t{y} + h : box.y1 + 1;
  return Rect{static_cast<int16_t>(left + view.originX), static_cast<int16_t>(top + view.originY),
              static_cast<int16_t>(right - left), static_cast<int16_t>(bottom - top)};
}

// How far past the safe area a rect must reach for a cut to change nothing:
// twice the radius the SDK would draw (so a cut rect is never small enough
// to round less), plus the stroke.
int64_t reach(int32_t w, int32_t h, uint8_t radius, int32_t stroke) {
  const int32_t half = (w < h ? w : h) / 2;
  return 2 * (radius < half ? radius : half) + stroke + 2;
}

uint8_t radiusOf(uint32_t radius) { return static_cast<uint8_t>(radius > 255 ? 255 : radius); }

void fillRound(DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
               uint32_t radius, uint32_t corners) {
  const Rect vis = clip(x, y, w, h, screen);
  if (vis.empty()) return;
  const uint8_t r = radiusOf(radius);
  const auto keep = static_cast<uint8_t>(corners & CornersAll);
  if (r == 0 || w == 1 || h == 1) return fillArea(target, screen, w, h, vis, color);
  if (!crosses(x, y, w, h, screen)) return target.fill(vis, paint(color), r, keep);
  const Rect cut = trimmed(x, y, w, h, screen, reach(w, h, r, 0));
  if (underClip(target, vis, [&] { target.fill(cut, paint(color), r, keep); })) return;
  target.fill(vis, paint(color), r, keep & wholeCorners(x, y, w, h, screen));
}

void strokeRound(DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
                 uint32_t width, uint32_t radius, uint32_t corners) {
  if (w <= 0 || h <= 0) return;
  const int32_t wide = width < 1 ? 1 : width > 255 ? 255 : static_cast<int32_t>(width);
  // As wide as half a side, the outline is the whole shape, as Canvas promises.
  if (wide >= w - w / 2 || wide >= h - h / 2) return fillRound(target, screen, x, y, w, h, color, radius, corners);
  const Rect vis = clip(x, y, w, h, screen);
  if (vis.empty()) return;
  const uint8_t r = radiusOf(radius);
  const auto keep = static_cast<uint8_t>(corners & CornersAll);
  const auto stroke = static_cast<uint8_t>(wide);
  if (!crosses(x, y, w, h, screen)) return target.stroke(vis, paint(color), stroke, r, keep);
  const Rect cut = trimmed(x, y, w, h, screen, reach(w, h, r, wide));
  if (underClip(target, vis, [&] { target.stroke(cut, paint(color), stroke, r, keep); })) return;
  // No clip: the four sides as bands, each cut to the safe area, so no false
  // edge runs along a cut side. Its rounded corners are drawn square.
  const int32_t bands[4][4] = {{x, y, w, wide},
                               {x, y + h - wide, w, wide},
                               {x, y + wide, wide, h - 2 * wide},
                               {x + w - wide, y + wide, wide, h - 2 * wide}};
  for (const auto& b : bands)
    fillArea(target, screen, b[2], b[3], clip(b[0], b[1], b[2], b[3], screen), color);
}

// Cuts the segment to `box` (Liang-Barsky: both ends worked out from the
// original ones, rounded to nearest, so a steep line is never lost to
// rounding); false when none of it is inside. Every product fits 64 bits.
bool cutSegment(int64_t& ax, int64_t& ay, int64_t& bx, int64_t& by, Box box) {
  const int64_t dx = bx - ax, dy = by - ay;
  // The kept part runs from t = n0/d0 to t = n1/d1 of the way, d > 0.
  int64_t n0 = 0, d0 = 1, n1 = 1, d1 = 1;
  const int64_t p[4] = {-dx, dx, -dy, dy};
  const int64_t q[4] = {ax - box.x0, box.x1 - ax, ay - box.y0, box.y1 - ay};
  for (int i = 0; i < 4; i++) {
    if (p[i] == 0) {
      if (q[i] < 0) return false;
      continue;
    }
    // t = q / p, kept as a fraction with a positive denominator.
    const int64_t n = p[i] < 0 ? -q[i] : q[i], d = p[i] < 0 ? -p[i] : p[i];
    if (p[i] < 0) {
      if (n * d0 > n0 * d) n0 = n, d0 = d;
    } else if (n * d1 < n1 * d) {
      n1 = n, d1 = d;
    }
  }
  if (n0 * d1 > n1 * d0) return false;
  const int64_t x0 = ax, y0 = ay;
  ax = x0 + nearest(dx * n0, d0), ay = y0 + nearest(dy * n0, d0);
  bx = x0 + nearest(dx * n1, d1), by = y0 + nearest(dy * n1, d1);
  return true;
}

Point panel(int64_t x, int64_t y, View view) {
  return Point{static_cast<int16_t>(x + view.originX), static_cast<int16_t>(y + view.originY)};
}

void drawLine(DrawTarget& target, View screen, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t width,
              uint32_t color) {
  if (screen.width <= 0 || screen.height <= 0) return;
  const auto wide = static_cast<uint8_t>(width < 1 ? 1 : width > 8 ? 8 : width);
  // The SDK's brush reaches `half` past the line on every side.
  const int64_t half = wide / 2;
  int64_t ax = x0, ay = y0, bx = x1, by = y1;
  const Box inner = around(screen, -half);
  const auto within = [&](int64_t x, int64_t y) { return x >= inner.x0 && x <= inner.x1 && y >= inner.y0 && y <= inner.y1; };
  if (within(ax, ay) && within(bx, by)) return target.line(panel(ax, ay, screen), panel(bx, by, screen), wide, paint(color));
  // A target that clips draws it cut just outside the safe area, under the
  // clip; one that cannot, cut where its brush stays inside.
  int64_t gx0 = ax, gy0 = ay, gx1 = bx, gy1 = by;
  const bool shows = cutSegment(gx0, gy0, gx1, gy1, around(screen, half + 2));
  if (!shows) return;
  if (underClip(target, areaOf(screen),
                [&] { target.line(panel(gx0, gy0, screen), panel(gx1, gy1, screen), wide, paint(color)); }))
    return;
  if (inner.x0 <= inner.x1 && inner.y0 <= inner.y1 && cutSegment(ax, ay, bx, by, inner))
    target.line(panel(ax, ay, screen), panel(bx, by, screen), wide, paint(color));
}

// Cuts the triangle to `box` (Sutherland-Hodgman, crossings from the edge's
// own ends, rounded to nearest) and draws what is left as a fan: at most
// seven corners, so five triangles.
void cutTriangle(DrawTarget& target, View screen, const int32_t (&corners)[3][2], uint32_t color, Box box) {
  int64_t poly[9][2], next[9][2];
  int n = 3;
  for (int i = 0; i < 3; i++) poly[i][0] = corners[i][0], poly[i][1] = corners[i][1];
  // Edges as (axis, bound, keep below).
  const int64_t edges[4][3] = {{0, box.x0, 0}, {0, box.x1, 1}, {1, box.y0, 0}, {1, box.y1, 1}};
  for (const auto& e : edges) {
    const int axis = static_cast<int>(e[0]);
    const auto in = [&](const int64_t* p) { return e[2] ? p[axis] <= e[1] : p[axis] >= e[1]; };
    int m = 0;
    // A corner on the edge comes back as its own crossing: kept once.
    const auto keep = [&](int64_t x, int64_t y) {
      if (m && next[m - 1][0] == x && next[m - 1][1] == y) return;
      next[m][0] = x, next[m][1] = y, m++;
    };
    for (int i = 0; i < n; i++) {
      const int64_t* p = poly[i];
      const int64_t* q = poly[(i + 1) % n];
      if (in(p)) keep(p[0], p[1]);
      if (in(p) != in(q)) {
        const int other = 1 - axis;
        int64_t cut[2];
        cut[axis] = e[1];
        const int64_t d = q[axis] - p[axis];
        const int64_t n2 = (q[other] - p[other]) * (e[1] - p[axis]);
        cut[other] = p[other] + (d > 0 ? nearest(n2, d) : nearest(-n2, -d));
        keep(cut[0], cut[1]);
      }
    }
    if (m > 1 && next[m - 1][0] == next[0][0] && next[m - 1][1] == next[0][1]) m--;
    n = m;
    for (int i = 0; i < n; i++) poly[i][0] = next[i][0], poly[i][1] = next[i][1];
    if (n < 3) return;
  }
  for (int i = 1; i + 1 < n; i++)
    target.triangle(panel(poly[0][0], poly[0][1], screen), panel(poly[i][0], poly[i][1], screen),
                    panel(poly[i + 1][0], poly[i + 1][1], screen), paint(color));
}

void drawTriangle(DrawTarget& target, View screen, const int32_t (&corners)[3][2], uint32_t color) {
  if (screen.width <= 0 || screen.height <= 0) return;
  bool all = true;
  for (int i = 0; i < 3; i++) all = inside(corners[i][0], corners[i][1], screen) && all;
  if (all) return target.triangle(pin(corners[0][0], corners[0][1], screen), pin(corners[1][0], corners[1][1], screen),
                                  pin(corners[2][0], corners[2][1], screen), paint(color));
  // A target that clips gets the triangle cut a little outside the safe
  // area, where rounding the cut cannot show, and clips the rest exactly; one
  // that cannot gets it cut to the safe area itself. Either way the SDK never
  // sees a corner far off the panel: its loops would walk, or wrap, there.
  if (underClip(target, areaOf(screen), [&] { cutTriangle(target, screen, corners, color, around(screen, 4)); }))
    return;
  cutTriangle(target, screen, corners, color, around(screen, 0));
}

TextStyle textStyle(uint32_t font, uint32_t align, uint32_t maxLines, uint32_t flags) {
  TextStyle st;
  st.font = static_cast<FontId>(font <= DSN_FONT_TITLE ? font : DSN_FONT_SMALL);
  st.align = align == DSN_ALIGN_CENTER ? TextAlign::Center : align == DSN_ALIGN_RIGHT ? TextAlign::Right : TextAlign::Left;
  st.maxLines = static_cast<uint8_t>(maxLines < 1 ? 1 : maxLines > 16 ? 16 : maxLines);
  st.bold = flags & DSN_TEXT_BOLD;
  st.inverted = flags & DSN_TEXT_INVERTED;
  st.rotation = flags & DSN_TEXT_ROT_CW90 ? Rotation::CW90 : flags & DSN_TEXT_ROT_CCW90 ? Rotation::CCW90 : Rotation::None;
  return st;
}

// w <= 0 means "to the right screen edge"; h <= 0 means "as tall as maxLines".
uint32_t drawText(DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, const char* s,
                  TextStyle st) {
  const int16_t lh = target.lineHeight(st.font);
  if (w <= 0) w = screen.width - x;
  if (h <= 0) h = lh * st.maxLines;
  const Rect r = clip(x, y, w, h, screen);
  if (r.height < lh) return static_cast<uint32_t>(-1); // no room for even one line
  target.text(r, s, st);
  return 0;
}

// The part of a bitmap laid out in `full` that falls in `part`, a piece of
// it, drawn as FreeInk's sampler lays it out (forEachBitmapPixel: Center at
// native size or Stretch nearest-neighbour, then rotated) but walking only
// `part`: each run of rows that samples one source row goes to the target as
// a 1-bit row, 1:1 across and stretched down the run. A 32767-wide stretch
// across the edge costs what shows, not the billion pixels of its full rect.
void drawBitmapPart(DrawTarget& target, Rect full, Rect part, const BitmapRef& src, bool stretch, Paint ink,
                    Rotation rotation) {
  const bool turned = rotation == Rotation::CW90 || rotation == Rotation::CCW90;
  const int32_t bw = turned ? src.height : src.width, bh = turned ? src.width : src.height;
  const int32_t dw = stretch ? full.width : bw, dh = stretch ? full.height : bh;
  const int32_t x0 = full.x + (full.width - dw) / 2, y0 = full.y + (full.height - dh) / 2;
  const int32_t rowBytes = (src.width + 7) / 8;
  const auto inkAt = [&](int32_t sx, int32_t sy) {
    int32_t px = sx, py = sy;
    if (rotation == Rotation::CW90) px = sy, py = src.height - 1 - sx;
    else if (rotation == Rotation::R180) px = src.width - 1 - sx, py = src.height - 1 - sy;
    else if (rotation == Rotation::CCW90) px = src.width - 1 - sy, py = sx;
    const bool bit = (src.data[py * rowBytes + px / 8] >> (7 - px % 8)) & 1;
    return bit != (src.format == BitmapFormat::Mask1); // Mask1: a clear bit draws
  };
  constexpr int32_t piece = 2048; // pixels across per call
  uint8_t row[piece / 8];
  const int32_t top = part.y > y0 ? part.y : y0, bottom = part.bottom() < y0 + dh ? part.bottom() : y0 + dh;
  for (int32_t y = top; y < bottom;) {
    const int32_t sy = (y - y0) * bh / dh;
    int32_t end = y + 1;
    while (end < bottom && (end - y0) * bh / dh == sy) end++;
    for (int32_t x = part.x; x < part.right(); x += piece) {
      const int32_t n = part.right() - x < piece ? part.right() - x : piece;
      memset(row, 0, static_cast<size_t>(n + 7) / 8);
      bool any = false;
      for (int32_t i = 0; i < n; i++) {
        const int32_t dx = x + i - x0;
        if (dx < 0 || dx >= dw || !inkAt(dx * bw / dw, sy)) continue;
        row[i / 8] |= static_cast<uint8_t>(0x80 >> (i % 8));
        any = true;
      }
      BitmapRef line;
      line.data = row;
      line.width = static_cast<uint16_t>(n);
      line.height = 1;
      line.format = BitmapFormat::BW1;
      line.progmem = false;
      if (any)
        target.bitmap(Rect{static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(n),
                           static_cast<int16_t>(end - y)},
                      line, BitmapMode::Stretch, ink, Rotation::None);
    }
    y = end;
  }
}

uint32_t drawBitmap(DrawTarget& target, View screen, int32_t x, int32_t y, int32_t w, int32_t h, const uint8_t* data,
                    uint32_t dataLen, uint32_t bw, uint32_t bh, uint32_t format, uint32_t mode, uint32_t color,
                    uint32_t rotation) {
  // Visible safe-area portion: if nothing is on-screen (or the rect/source is
  // degenerate) there is nothing to draw. w/h are bounded to int16 so the
  // full-rect cast below can't overflow. FreeInk's sampler stores the source
  // dimensions in signed 16-bit fields.
  const Rect vis = clip(x, y, w, h, screen);
  if (vis.empty() || format > DSN_BITMAP_BW || mode > DSN_BITMAP_STRETCH || rotation > 3 ||
      bw == 0 || bh == 0 || bw > INT16_MAX || bh > INT16_MAX || w > INT16_MAX || h > INT16_MAX ||
      int64_t{x} + screen.originX < INT16_MIN || int64_t{y} + screen.originY < INT16_MIN ||
      int64_t{x} + screen.originX + w > INT16_MAX || int64_t{y} + screen.originY + h > INT16_MAX ||
      static_cast<uint64_t>((bw + 7) / 8) * bh > dataLen)
    return static_cast<uint32_t>(-1);
  BitmapRef ref;
  ref.data = data;
  ref.width = static_cast<uint16_t>(bw);
  ref.height = static_cast<uint16_t>(bh);
  ref.format = format == DSN_BITMAP_MASK ? BitmapFormat::Mask1 : BitmapFormat::BW1;
  ref.progmem = false;
  const BitmapMode bm = mode == DSN_BITMAP_STRETCH ? BitmapMode::Stretch : BitmapMode::Center;
  // The sampler lays the image out relative to its rect, so a partly-off-screen
  // bitmap keeps its FULL rect (right scale and centring); shrinking the rect
  // would distort or re-centre it. Handed whole, though, the SDK walks every
  // pixel of that rect, shown or not. So a bitmap that shows whole goes to
  // the target as it is, and one that does not is sampled here, over the part
  // that shows within the app's clip, the same way: on any target, clipping
  // or not, it lands where the full rect puts it.
  const Rect full{static_cast<int16_t>(x + screen.originX), static_cast<int16_t>(y + screen.originY),
                  static_cast<int16_t>(w), static_cast<int16_t>(h)};
  const Rect both = intersect(vis, target.clipRect()); // within the app's clip, not instead of it
  if (both.empty()) return 0;
  if (vis.width == w && vis.height == h) target.bitmap(full, ref, bm, paint(color), static_cast<Rotation>(rotation));
  else drawBitmapPart(target, full, both, ref, bm == BitmapMode::Stretch, paint(color), static_cast<Rotation>(rotation));
  return 0;
}


// ---- Capability sanitizers. Every app value reaches a Services method only
// ---- through one of these. Each rejects bad input rather than trusting it. ----

Services* svc(FreeInkHost& self) { return self.services(); }

// Copy a guest path (raw bytes) into `buf` with the storage path rules: it must
// start with '/', hold no empty / "." / ".." component and no control bytes,
// and fit kPathMax. Returns false (and leaves buf untouched) on any violation.
bool guestPath(const uint8_t* p, uint32_t len, char* buf, uint32_t maxLen = kPathMax) {
  if (!p || len == 0 || len > maxLen || p[0] != '/') return false;
  for (uint32_t i = 0; i < len; i++)
    if (p[i] < 0x20 || p[i] == 0x7f) return false;
  // No "." or ".." path component (between slashes or at the ends).
  uint32_t start = 1;
  for (uint32_t i = 1; i <= len; i++) {
    if (i == len || p[i] == '/') {
      const uint32_t n = i - start;
      if (n == 0 && i != len) return false;                       // empty component (// )
      if (n == 1 && p[start] == '.') return false;                // .
      if (n == 2 && p[start] == '.' && p[start + 1] == '.') return false; // ..
      start = i + 1;
    }
  }
  memcpy(buf, p, len);
  buf[len] = '\0';
  return true;
}

int svcDeviceId(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  return svc(self) ? svc(self)->deviceId(reinterpret_cast<char*>(out), cap) : DSN_ERR_UNAVAILABLE;
}

// One entry for every storage op; `mode` picks it. `out`/`outLen` is the app's
// output buffer (read buffer for 'w'/'k'); `offset` only used by 'R', `expires` by 'k'.
int svcFs(FreeInkHost& self, char mode, const uint8_t* path, uint32_t pathLen, uint8_t* out, uint32_t outLen,
          uint32_t offset, uint32_t expires) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[kPathMax + 1];
  if (mode != 'a' && !guestPath(path, pathLen, pbuf)) return DSN_ERR_INVALID;
  switch (mode) {
    case 'r': return s->fsRead(pbuf, out, outLen);
    case 'R': return s->fsReadAt(pbuf, offset, out, outLen);
    case 'w': return s->fsWrite(pbuf, out, outLen);
    case 'l': return s->fsList(pbuf, reinterpret_cast<char*>(out), outLen);
    case 'd': return s->fsDelete(pbuf);
    case 'a': return s->fsAppDir(reinterpret_cast<char*>(out), outLen);
    case 'k': return s->keystore(pbuf, out, outLen, expires);
    default: return DSN_ERR_INVALID;
  }
}

int svcHash(FreeInkHost& self, int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) {
  if (algo != DSN_HASH_SHA1 && algo != DSN_HASH_SHA256) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->hash(algo, data, n, out, cap) : DSN_ERR_UNAVAILABLE;
}

int svcAes(FreeInkHost& self, int flags, const uint8_t* keyiv, uint32_t kl, const uint8_t* data, uint32_t n,
           uint8_t* out, uint32_t cap) {
  if (kl != 32) return DSN_ERR_INVALID;  // key16 || iv16
  // CBC input must be block-aligned except when padding is added on encrypt.
  const bool blockAligned = (n & 15) == 0;
  const bool padEncrypt = (flags & DSN_AES_ENCRYPT) && !(flags & DSN_AES_NOPAD);
  if (!blockAligned && !padEncrypt) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->aesCbc(flags, keyiv, data, n, out, cap) : DSN_ERR_UNAVAILABLE;
}

// RSA encrypt/decrypt/sign share one entry; `op` picks it.
int svcRsa(FreeInkHost& self, char op, int flags, const uint8_t* key, uint32_t kl, const uint8_t* data, uint32_t n,
           uint8_t* out, uint32_t cap) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  switch (op) {
    case 'e': return s->rsaEncrypt(key, kl, data, n, out, cap);
    case 'd': return s->rsaDecrypt(flags, key, kl, data, n, out, cap);
    case 's': return s->rsaSign(flags, key, kl, data, n, out, cap);
    default: return DSN_ERR_INVALID;
  }
}

int svcPkcs12(FreeInkHost& self, const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) {
  if (!pass) return DSN_ERR_INVALID;
  return svc(self) ? svc(self)->pkcs12Parse(p12, n, pass, out, cap) : DSN_ERR_UNAVAILABLE;
}

int svcClock(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  if (cap < 8) return DSN_ERR_TOO_BIG;
  return svc(self) ? svc(self)->clock(out) : DSN_ERR_UNAVAILABLE;
}

int svcAccel(FreeInkHost& self, uint8_t* out, uint32_t cap) {
  if (cap < 6) return DSN_ERR_TOO_BIG;
  return svc(self) ? svc(self)->accel(out) : DSN_ERR_UNAVAILABLE;
}


int svcProgress(FreeInkHost& self, const uint8_t* path, uint32_t pathLen) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[DSN_BOOK_PATH_MAX + 1];
  if (!guestPath(path, pathLen, pbuf, DSN_BOOK_PATH_MAX)) return DSN_ERR_INVALID;
  return s->bookProgress(pbuf);
}

int svcBookCover(FreeInkHost& self, const uint8_t* path, uint32_t pathLen, uint32_t height,
                 uint8_t* pixels, uint32_t cap) {
  Services* s = svc(self);
  if (!s) return DSN_ERR_UNAVAILABLE;
  char pbuf[DSN_BOOK_PATH_MAX + 1];
  if (!guestPath(path, pathLen, pbuf, DSN_BOOK_PATH_MAX)) return DSN_ERR_INVALID;
  return s->bookCover(pbuf, height, pixels, cap);
}

} // namespace

uint32_t FreeInkHost::nextRandom() {
  if (random_) return random_();
  uint32_t s = fallbackSeed_; // xorshift32
  s ^= s << 13, s ^= s >> 17, s ^= s << 5;
  return fallbackSeed_ = s;
}

bool FreeInkHost::load(uint8_t* mem, uint32_t len, uint32_t memCap) {
  refresh_ = false;
  clipped_ = clipTouched_ = sideways_ = false;
  state_ = dvm_load(&vm_, mem, len, memCap) ? State::Running : State::Faulted;
  return state_ == State::Running;
}

void FreeInkHost::randomBytesInto(uint8_t* out, uint32_t n) {
  if (services_ && services_->randomBytes(out, n)) return;
  for (uint32_t i = 0; i < n; i++) out[i] = static_cast<uint8_t>(nextRandom());
}

State FreeInkHost::step(DrawTarget& target, const DeviceContext& device, const InputSnapshot& input, Swipe swipe,
                        uint32_t budget) {
  const bool sideways = sideways_; // about this step's input only, whatever the state
  sideways_ = false;
  if (state_ == State::Exited || state_ == State::Faulted) return state_;
  if (state_ == State::Busy) {
    const int code = services_ ? services_->poll() : DSN_ERR_IO;
    if (code == kPending) return state_; // still working; try again next tick
    vm_.x[10] = static_cast<uint32_t>(code); // result ready: resume the VM below
  } else if (state_ == State::Waiting) {
    const uint32_t ev = eventOf(input, viewOf(device), swipe, sideways);
    if (!ev) return state_;
    vm_.x[10] = ev; // wait_event's return value
  }
  target_ = &target;
  device_ = device;
  // The app's clip lives across steps; the firmware's is put back after each,
  // so nothing the firmware draws in between is clipped by the app.
  outerClip_ = target.clipRect();
  if (clipped_) target.setClipRect(intersect(clip_, outerClip_));
  const int rc = dvm_run(&vm_, budget, onEcall, this);
  if (clipped_ || clipTouched_) target.setClipRect(outerClip_);
  clipTouched_ = false;
  target_ = nullptr;
  state_ = rc == kExit     ? State::Exited
           : rc == kWait   ? State::Waiting
           : rc == kBusy   ? State::Busy
           : rc == kLaunch ? State::Launch
           : rc < 0        ? State::Faulted
                           : State::Running;
  return state_;
}

// Splits the app's labels into four printable, NUL-terminated strings and has
// the host draw them, outside the app's clip (the band is the host's, not the
// app's). Nothing to draw is not an error: a device without hints ignores it.
int FreeInkHost::buttonHints(const uint8_t* labels, uint32_t len) {
  char text[4][DSN_HINT_LABEL_MAX + 1] = {};
  uint32_t line = 0, used = 0;
  for (uint32_t i = 0; i < len; i++) {
    const uint8_t byte = labels[i];
    if (byte == '\n') {
      if (++line == 4) return -1;
      used = 0;
    } else if (byte < 0x20 || byte == 0x7f || used == DSN_HINT_LABEL_MAX) {
      return -1;
    } else {
      text[line][used++] = static_cast<char>(byte);
    }
  }
  const int height = services_ ? services_->buttonHintsHeight() : 0;
  if (!target_ || height <= 0 || height > device_.height) return 0;
  const char* const shown[4] = {text[0], text[1], text[2], text[3]};
  const Rect band{0, static_cast<int16_t>(device_.height - height), device_.width, static_cast<int16_t>(height)};
  if (clipped_) target_->setClipRect(outerClip_);
  services_->drawButtonHints(*target_, band, shown);
  if (clipped_) target_->setClipRect(intersect(clip_, outerClip_));
  return 0;
}

int FreeInkHost::setClip(int32_t x, int32_t y, int32_t w, int32_t h) {
  clipTouched_ = true;
  if (w < 0 || h < 0) {
    clipped_ = false;
    return target_->setClipRect(outerClip_) ? 0 : DSN_ERR_UNAVAILABLE;
  }
  const View view = viewOf(device_);
  Rect r = clip(x, y, w, h, view);
  if (r.empty()) r = Rect{view.originX, view.originY, 0, 0}; // a clip nothing gets through
  if (!target_->setClipRect(intersect(r, outerClip_))) {
    clipped_ = false;
    return DSN_ERR_UNAVAILABLE;
  }
  clip_ = r;
  clipped_ = true;
  return 0;
}

int FreeInkHost::requestLaunch(int kind, const uint8_t* path, uint32_t pathLen) {
  launch_ = kind == 1   ? Launch::Reader
            : kind == 2 ? Launch::Settings
            : kind == 3 ? Launch::Browser
            : kind == 4 ? Launch::App
                        : Launch::None;
  launchPath_[0] = '\0';
  if (launch_ == Launch::None) {
    vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
    return 0;
  }
  // Reader and App both carry a path the firmware opens; validate it here.
  if (launch_ == Launch::Reader || launch_ == Launch::App) {
    if (!guestPath(path, pathLen, launchPath_, DSN_BOOK_PATH_MAX)) {
      launch_ = Launch::None;
      vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
      return 0;
    }
  }
  return kLaunch;
}

// --- async entry points, called from the generated dispatch. Each either
// --- completes synchronously (sets x[10], returns 0) or parks (returns kBusy).
namespace {
inline uint32_t u(int code) { return static_cast<uint32_t>(code); }
}

int FreeInkHost::requestLaunchHome(int dest) {
  if (dest < 0 || dest > 5) {
    vm_.x[10] = static_cast<uint32_t>(DSN_ERR_INVALID);
    return 0;
  }
  launch_ = Launch::Home;
  launchHomeDest_ = dest;
  return kLaunch;
}

int FreeInkHost::beginNet(const uint8_t* head, uint32_t headLen, const uint8_t* body, uint32_t bodyLen, uint8_t* resp,
                          uint32_t respCap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  char hbuf[1025];
  if (headLen > sizeof hbuf - 1) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  memcpy(hbuf, head, headLen);
  hbuf[headLen] = '\0';
  const int code = services_->netStart(hbuf, body, bodyLen, resp, respCap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginFetch(const uint8_t* url, uint32_t urlLen, const uint8_t* dest, uint32_t destLen) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  char ubuf[1025], dbuf[kPathMax + 1];
  if (urlLen > sizeof ubuf - 1) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  if (!guestPath(dest, destLen, dbuf)) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  memcpy(ubuf, url, urlLen);
  ubuf[urlLen] = '\0';
  const int code = services_->fetchStart(ubuf, dbuf);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginTextInput(const char* prompt, uint8_t* out, uint32_t cap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  const int code = services_->textInputStart(prompt, reinterpret_cast<char*>(out), cap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginWifi() {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  const int code = services_->wifiConnectStart();
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::beginKeygen(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) {
  if (!services_) { vm_.x[10] = u(DSN_ERR_UNAVAILABLE); return 0; }
  if (bits != 1024 && bits != 2048) { vm_.x[10] = u(DSN_ERR_INVALID); return 0; }
  const int code = services_->keygenStart(bits, pub, pubCap, priv, privCap);
  if (code == kPending) return kBusy;
  vm_.x[10] = u(code);
  return 0;
}

int FreeInkHost::onEcall(dvm_t* vm, void* selfPtr) {
  auto& self = *static_cast<FreeInkHost*>(selfPtr);
  DrawTarget& target = *self.target_;
  const View screen = viewOf(self.device_);
  uint32_t* a = &vm->x[10];

  switch (vm->x[17]) {
#include "dessen_dispatch.inc"
    default: a[0] = static_cast<uint32_t>(-1); // unknown call
  }
  return 0;
}

} // namespace dessen
