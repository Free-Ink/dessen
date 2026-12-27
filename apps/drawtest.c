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
  dsn_stroke(-20, -20, 60, 60, DSN_BLACK, 3, 0, DSN_CORNERS_ALL); // across two edges: the clip cuts it
  dsn_triangle(100, 10, 140, 60, 60, 60, DSN_DARK_GRAY);
  dsn_line(-5, -5, w + 100, h + 100, 2, DSN_BLACK); // across two edges
  dsn_fill_round(-10, 100, 60, 40, DSN_BLACK, 8, DSN_CORNERS_ALL);
  dsn_triangle(-40, 300, 40, 300, 0, 360, DSN_BLACK);
  // Hostile sizes: a rect as big as the ABI allows is cut 1,024 px outside
  // the safe area, so no SDK loop walks it whole; a point further than
  // 8,192 px out draws nothing.
  dsn_fill_round(-32000, -32000, 32767, 32767, DSN_BLACK, 1, DSN_CORNERS_ALL);
  dsn_stroke(400, 10, 32767, 100, DSN_BLACK, 3, 0, DSN_CORNERS_ALL);
  dsn_triangle(0, 0, 10, 0, 0, 32767, DSN_BLACK);
  dsn_line(-10, 0, 10, 9000, 2, DSN_BLACK);
  // A bitmap reaching past that is refused: its layout needs the whole rect.
  CHECK(31, dsn_bitmap(-32000, -32000, 32767, 32767, smiley, 8, 8, 8, DSN_BITMAP_MASK, DSN_BITMAP_STRETCH, DSN_BLACK, 0) == -1);
  // A crossing shape stays inside the app's own clip.
  dsn_set_clip(100, 100, 50, 50);
  dsn_fill_round(-10, 0, 200, 200, DSN_BLACK, 4, DSN_CORNERS_ALL);
  dsn_set_clip(0, 0, -1, -1);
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

  // The built-in font by size in points.
  int big = dsn_line_height(DSN_FONT_PT_MAX);
  CHECK(35, big > 0 && (int)(dsn_measure_text("abcd", 4, DSN_FONT_PT_MAX, 0) & 0xffff) == big);
  CHECK(36, dsn_text_box(0, 200, w, big, "22 points", 9, DSN_FONT_PT_MAX, DSN_ALIGN_LEFT, 1, 0) == 0);

  // Reader font slot + italic flag, and unknown-font fallback to SMALL.
  int rlh = dsn_line_height(DSN_FONT_READER);
  unsigned rm = dsn_measure_text("reader", 6, DSN_FONT_READER, DSN_TEXT_ITALIC);
  CHECK(37, rlh > 0 && (int)(rm & 0xffff) == rlh && (rm >> 16) > 0);
  CHECK(38, dsn_text_box(0, 250, w, rlh, "reader italic", 13, DSN_FONT_READER, DSN_ALIGN_LEFT, 1,
                         DSN_TEXT_BOLD | DSN_TEXT_ITALIC) == 0);
  CHECK(39, dsn_line_height(255) == dsn_line_height(DSN_FONT_SMALL));
  CHECK(40, dsn_text_box(0, 280, w, lh, "fallback", 8, 255, DSN_ALIGN_LEFT, 1, 0) == 0);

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

  // Reports for tests (dsn_describe, a desktop call): what is drawn where.
  // The desktop records them and refuses a malformed one (-1), so a bad
  // report is only checked not to succeed silently somewhere it records.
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
  CHECK(34, dsn_describe(0, 0, 10, 10, board, sizeof board - 1) == 0);

  // The back button: the host is handed each rect cut to the safe area
  // (test_host records them): inside, across the top-left corner, a width of
  // 0 (cleared), wholly off the screen (cleared), as big as the ABI allows.
  dsn_back_button(8, 8, 40, 40);
  dsn_back_button(-20, -10, 50, 40);
  dsn_back_button(8, 8, 0, 40);
  dsn_back_button(w + 10, 0, 40, 40);
  dsn_back_button(-32000, -32000, 32767, 32767);
  // image_convert: refused before the host sees it (heights 0, 1 and 2,049,
  // a relative path, a "..", the same file), then two the host is handed.
  dsn_image_convert("/a.png", 6, "/a.bmp", 6, 0);
  dsn_image_convert("/a.png", 6, "/a.bmp", 6, 1);
  dsn_image_convert("/a.png", 6, "/a.bmp", 6, 2049);
  dsn_image_convert("a.png", 5, "/a.bmp", 6, 90);
  dsn_image_convert("/a.png", 6, "/x/../a.bmp", 11, 90);
  dsn_image_convert("/a.png", 6, "/a.png", 6, 90);
  dsn_image_convert("/a.png", 6, "/a.bmp", 6, 2048);
  dsn_image_convert("/a.png", 6, "/b.bmp", 6, 2);

  dsn_refresh();
  return 0;
}
