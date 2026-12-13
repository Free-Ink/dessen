// Exercises every drawing call once and checks the values that come back.
// Exits 0 on pass, or the number of the first failed check. Used by the tests.
#include "dessen.h"

static const unsigned char smiley[8] = {0x3c, 0x42, 0xa5, 0x81, 0xa5, 0x99, 0x42, 0x3c};

#define CHECK(n, cond) \
  if (!(cond)) return n

int main(void) {
  int w = dsn_screen_width(), h = dsn_screen_height();
  CHECK(1, w > 0 && h > 0);
  dsn_device_info d;
  CHECK(10, dsn_device(&d, sizeof d) == sizeof d && d.width == w && d.height == h);
  CHECK(11, d.panel_width == w + d.inset_left + d.inset_right && d.panel_height == h + d.inset_top + d.inset_bottom);
  dsn_clear();
  dsn_fill_round(10, 10, 50, 30, DSN_BLACK, 6, DSN_CORNERS_ALL);
  dsn_stroke(-20, -20, 60, 60, DSN_BLACK, 3, 0, DSN_CORNERS_ALL); // partly off screen: clipped
  dsn_triangle(100, 10, 140, 60, 60, 60, DSN_DARK_GRAY);
  dsn_line(-5, -5, w + 100, h + 100, 2, DSN_BLACK); // crosses two edges: cut, not bent
  // Across an edge: cut there, with no false corner or side where it is cut.
  dsn_fill_round(-10, 100, 60, 40, DSN_BLACK, 8, DSN_CORNERS_ALL);
  dsn_stroke(w - 30, 200, 60, 40, DSN_BLACK, 2, 8, DSN_CORNERS_ALL);
  dsn_triangle(-40, 300, 40, 300, 0, 360, DSN_BLACK);
  dsn_stroke(10, 400, 6, 6, DSN_BLACK, 3, 0, DSN_CORNERS_ALL); // half the side: filled
  // Hostile sizes, each of which once hung the host or drew nothing: a corner
  // at the 16-bit limit, a fill as big as the ABI allows, and huge shapes
  // whose small visible part must still be drawn.
  dsn_line(-10, 0, 10, 798, 2, DSN_BLACK); // its cut falls at y = 438.9: rounded, not truncated
  dsn_triangle(0, 0, 10, 0, 0, 32767, DSN_BLACK);
  dsn_fill_round(-32000, -32000, 32767, 32767, DSN_BLACK, 1, DSN_CORNERS_ALL);
  dsn_fill_round(10, 300, 40, 32767, DSN_BLACK, 4, DSN_CORNERS_ALL);
  dsn_stroke(400, 10, 32767, 100, DSN_BLACK, 3, 0, DSN_CORNERS_ALL);
  // A stretch as big as the ABI allows, across two edges: sampled where it
  // shows, not walked whole.
  CHECK(31, dsn_bitmap(-32000, -32000, 32767, 32767, smiley, 8, 8, 8, DSN_BITMAP_MASK, DSN_BITMAP_STRETCH, DSN_BLACK, 0) == 0);
  // A crossing shape stays inside the app's own clip.
  dsn_set_clip(100, 100, 50, 50);
  dsn_fill_round(-10, 0, 200, 200, DSN_BLACK, 4, DSN_CORNERS_ALL);
  dsn_set_clip(0, 0, -1, -1);
  // Grey hairlines on an odd row and an odd column, square and rounded, in a
  // strip nothing else reaches: each must show (the test reads the picture).
  dsn_fill(150, 781, 100, 1, DSN_LIGHT_GRAY);
  dsn_fill(261, 771, 1, 25, DSN_LIGHT_GRAY);
  dsn_fill_round(150, 793, 100, 1, DSN_LIGHT_GRAY, 4, DSN_CORNERS_ALL);
  dsn_fill(150, 701, 100, 1, DSN_LIGHT_GRAY); // over black: replaces it, as any fill
  // Bitmaps across an edge, turned, in the same strip: laid out by their full
  // rect, as the SDK lays them out (the test compares the pixels).
  CHECK(32, dsn_bitmap(w - 40, h - 32, 96, 24, smiley, 8, 8, 8, DSN_BITMAP_MASK, DSN_BITMAP_STRETCH, DSN_BLACK, 1) == 0);
  CHECK(33, dsn_bitmap(300, h - 6, 20, 12, smiley, 8, 8, 8, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 2) == 0);

  int lh = dsn_line_height(DSN_FONT_BODY);
  unsigned m = dsn_measure_text("abcd", 4, DSN_FONT_BODY, 0);
  CHECK(2, lh > 0 && (int)(m & 0xffff) == lh && (m >> 16) > 0);
  CHECK(3, dsn_text_box(0, 100, w, 3 * lh, "wrapped and centred", 19, DSN_FONT_BODY, DSN_ALIGN_CENTER, 3, DSN_TEXT_BOLD) == 0);
  CHECK(4, dsn_text_box(0, h + 50, 0, 0, "off screen", 10, 0, 0, 1, 0) == -1);
  CHECK(5, dsn_text_box(0, 0, 0, 0, (const char *)0x7fffffff, 4, 0, 0, 1, 0) == -1); // bad pointer

  CHECK(6, dsn_bitmap(200, 10, 8, 8, smiley, sizeof smiley, 8, 8, DSN_BITMAP_MASK, DSN_BITMAP_CENTER, DSN_BLACK, 0) == 0);
  CHECK(7, dsn_bitmap(200, 10, 8, 8, smiley, 4, 8, 8, DSN_BITMAP_MASK, 0, DSN_BLACK, 0) == -1);      // buffer too short
  CHECK(8, dsn_bitmap(w - 4, 10, 8, 8, smiley, 8, 8, 8, DSN_BITMAP_MASK, 0, DSN_BLACK, 0) == 0);     // partly off screen: clipped
  CHECK(15, dsn_bitmap(w + 10, 10, 8, 8, smiley, 8, 8, 8, DSN_BITMAP_MASK, 0, DSN_BLACK, 0) == -1);  // fully off screen: refused
  CHECK(9, dsn_bitmap(200, 10, 8, 8, smiley, 8, 8, 8, 9, 0, DSN_BLACK, 0) == -1);                    // unknown format

  static unsigned char large[32768];
  CHECK(12, dsn_bitmap(200, 10, 8, 8, large, sizeof large, 32768, 1, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0) == -1);
  CHECK(13, dsn_bitmap(200, 10, 8, 8, large, sizeof large, 1, 32768, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0) == -1);
  CHECK(14, dsn_bitmap(200, 10, 0, 0, smiley, sizeof smiley, 8, 8, DSN_BITMAP_BW, DSN_BITMAP_CENTER, DSN_BLACK, 0) == -1);

  // Button hints: the host's band fits the drawable area, and labels it
  // cannot draw are refused (a fifth line, a control byte, an overlong one).
  CHECK(21, d.hint_height <= h);
  if (d.hint_height > 0) dsn_fill(0, h - d.hint_height, 7, d.hint_height, DSN_BLACK); // marks the band for the test
  CHECK(22, dsn_button_hints((const uint8_t*)"Back\nSelect\n\nNext", 17) == 0);
  CHECK(23, dsn_button_hints((const uint8_t*)"a\nb\nc\nd\ne", 9) == -1);
  CHECK(24, dsn_button_hints((const uint8_t*)"a\tb", 3) == -1);
  CHECK(25, dsn_button_hints((const uint8_t*)"0123456789012345678901234567890123", 34) == -1);

  // Clipping: limited to a rectangle, lifted by a negative width, and a clip
  // entirely off screen lets nothing through rather than everything.
  CHECK(16, dsn_set_clip(20, 20, 100, 50) == 0);
  dsn_fill(0, 0, w, h, DSN_SCRIM);
  CHECK(17, dsn_set_clip(0, 0, -1, -1) == 0);
  CHECK(18, dsn_set_clip(w + 10, 0, 10, 10) == 0);
  CHECK(19, dsn_set_clip(0, 0, -1, 0) == 0);
  CHECK(20, dsn_set_clip(10, 10, 20, 20) == 0); // left set: the host restores its own clip at exit

  // Reports for tests (dsn_describe): what is drawn where. A device ignores
  // them (0); the desktop records them and refuses a malformed one (-1), so a
  // bad report is only checked not to succeed silently somewhere it records.
  static const char go[] = "button\nGo\nstyle=prominent\nnote=a b|c%";
  CHECK(26, dsn_describe(10, 10, 50, 30, go, sizeof go - 1) == 0);
  CHECK(27, dsn_describe(-20, 400, 60, 20, "rule", 4) == 0);  // cut like a draw: 0,400 40x20
  CHECK(28, dsn_describe(0, 0, 10, 10, "Not A Word", 10) <= 0);
  CHECK(29, dsn_describe(0, 0, 10, 10, (const void*)0x7ffffff0, 16) <= 0);  // outside the app
  CHECK(30, dsn_describe(10, 60, 40, 20, "text\nHi", 7) == 0);  // words: checkable, never required
  // The board's PSRAM, as dsn_device says it, for the host's test to check.
  static const char psram[] = "board\n\npsram=0";
  char board[sizeof psram];
  for (unsigned i = 0; i < sizeof psram; i++) board[i] = psram[i];
  board[sizeof psram - 2] = d.has_psram ? '1' : '0';
  CHECK(31, dsn_describe(0, 0, 10, 10, board, sizeof board - 1) == 0);

  dsn_refresh();
  return 0;
}
