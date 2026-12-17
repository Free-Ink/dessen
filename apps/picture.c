// image_convert on a device: converts the pictures in its own folder (a
// cover-sized JPEG and PNG, and a large JPEG) to 1-bit BMPs, draws each, and
// says how long the conversion took, in whole seconds (dsn_time), so right to
// within a second (0 s throughout when the reader's clock is unset).
// Confirm, Next or a tap: the next picture, converted afresh. Back: leave.
// A conversion the board cannot make shows its error code: -7 (FORMAT) is
// also what the converter gives when the heap is too short (its log says so).
#include "dessen.h"

static const char *const pictures[] = {"cover.jpg", "cover.png", "large.jpg"};
#define PICTURES 3

static int number(char *out, int value) {  // value >= -99, as text; its length
  int n = 0;
  if (value < 0) out[n++] = '-', value = -value;
  char digits[8];
  int count = 0;
  do digits[count++] = (char)('0' + value % 10), value /= 10;
  while (value);
  while (count) out[n++] = digits[--count];
  return n;
}

static int append(char *out, int n, const char *text) {
  while (*text) out[n++] = *text++;
  return n;
}

int main(void) {
  const int w = dsn_screen_width(), h = dsn_screen_height();
  const int margin = 16, line = dsn_line_height(DSN_FONT_BODY);
  const int bar = line + 16, top = 8 + bar + 8, bottom = h - margin - line;
  char src[128], dest[128], text[96];
  for (int index = 0;; index = (index + 1) % PICTURES) {
    const char *name = pictures[index];
    int n = dsn_config_path(name, src, sizeof src);
    if (n < 0 || dsn_cache_path("picture.bmp", dest, sizeof dest) < 0) dsn_exit(1);
    dsn_fs_delete(dest, dsn__len(dest));

    dsn_clear();
    n = append(text, 0, "Converting ");
    n = append(text, n, name);
    dsn_text_box(margin, 8, w - 2 * margin, bar, "Picture", 7, DSN_FONT_BODY, DSN_ALIGN_LEFT, 1, 0);
    dsn_line(margin, 8 + bar, w - margin, 8 + bar, 1, DSN_BLACK);
    dsn_text_box(margin, bottom, w - 2 * margin, line, text, n, DSN_FONT_BODY, DSN_ALIGN_LEFT, 1, 0);
    dsn_refresh();

    const unsigned start = dsn_time();
    const int result = dsn_image_convert(src, dsn__len(src), dest, dsn__len(dest), bottom - 8 - top);
    const int seconds = (int)(dsn_time() - start);

    dsn_clear();
    dsn_text_box(margin, 8, w - 2 * margin, bar, "Picture", 7, DSN_FONT_BODY, DSN_ALIGN_LEFT, 1, 0);
    dsn_line(margin, 8 + bar, w - margin, 8 + bar, 1, DSN_BLACK);
    n = append(text, 0, name);
    if (result == 0) {
      dsn_image_draw(dest, margin, top);
      n = append(text, n, ": ");
      n += number(text + n, seconds);
      n = append(text, n, " s. Confirm: next");
    } else {
      n = append(text, n, ": error ");
      n += number(text + n, result);
      n = append(text, n, ". Confirm: next");
    }
    dsn_text_box(margin, bottom, w - 2 * margin, line, text, n, DSN_FONT_BODY, DSN_ALIGN_LEFT, 1, 0);
    dsn_refresh();

    for (;;) {
      const unsigned event = DSN_EV_TYPE(dsn_wait_event());  // a tap carries its x, y above the type
      if (event == DSN_EV_BACK) dsn_exit(0);
      if (event == DSN_EV_CONFIRM || event == DSN_EV_NEXT || event == DSN_EV_TAP) break;
    }
  }
}
