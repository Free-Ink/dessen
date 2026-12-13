// dsn_image_draw from inside the VM, against the desktop decoder: a picture
// drawn straight into the frame, its pixels never in the app's memory. Run
// with DESSEN_FS_ROOT on a copy of apps/imagetest (it writes /swap.img);
// exits 0 on pass, or the number of the first failed check. freeink's
// test_host runs it too, and checks the pixels it drew (on a 480 x 800 screen).
//
// The fixtures (apps/imagetest) are one 60 x 90 picture: the top 60 rows
// black on the left half and white on the right, the bottom 30 rows mid grey
// (128). cover.jpg is a baseline JPEG of it, progressive.jpg a progressive one
// (cjpeg -quality 90, from a colour PPM), cover.png an RGBA PNG whose white is
// transparent (the colour counts, not the alpha), interlaced.png an Adam7 PNG
// (the device reads none) and note.jpg is text.
#include "dessen.h"

#define CHECK(n, cond) \
  if (!(cond)) return n
#define SIZE(w, h) ((w) << 16 | (h))

static unsigned char file[1024];

// Puts `from`'s bytes at /swap.img.
static int swap(const char *from, int len) {
  int n = dsn_fs_read(from, len, file, sizeof file);
  return n > 0 && dsn_fs_write("/swap.img", 9, file, n) == 0;
}

int main(void) {
  int w = dsn_screen_width(), h = dsn_screen_height();
  dsn_clear();

  // What the app may not ask.
  CHECK(1, dsn_image_draw("/cover.png", 10, 0, 0, 0, 90, 0) == DSN_ERR_INVALID);
  CHECK(2, dsn_image_draw("/cover.png", 10, 0, 0, 60, DSN_IMAGE_BOX_MAX + 1, 0) == DSN_ERR_INVALID);
  CHECK(3, dsn_image_draw("/cover.png", 10, 0, 0, 60, 90, 4) == DSN_ERR_INVALID);
  CHECK(4, dsn_image_draw("cover.png", 9, 0, 0, 60, 90, 0) == DSN_ERR_INVALID);
  CHECK(5, dsn_image_draw("/../cover.png", 13, 0, 0, 60, 90, 0) == DSN_ERR_INVALID);

  // What the host cannot give.
  CHECK(11, dsn_image_draw("/missing.png", 12, 0, 0, 60, 90, 0) == DSN_ERR_IO);
  CHECK(12, dsn_image_draw("/note.jpg", 9, 0, 0, 60, 90, 0) == DSN_ERR_FORMAT);
  CHECK(13, dsn_image_draw("/interlaced.png", 15, 0, 0, 60, 90, 0) == DSN_ERR_FORMAT);

  // A box that does not show is not decoded (a missing file is no error then):
  // off the screen, or outside the app's clip.
  CHECK(21, dsn_image_draw("/missing.png", 12, -200, 10, 60, 90, 0) == 0);
  CHECK(22, dsn_image_draw("/missing.png", 12, 0, h + 5, 60, 90, 0) == 0);
  dsn_set_clip(0, 0, 10, 10);
  CHECK(23, dsn_image_draw("/missing.png", 12, 20, 20, 60, 90, 0) == 0);
  dsn_set_clip(0, 0, -1, -1);

  // Drawn: top-left at its own size; centred in a wider box (at 130); fitted
  // down to 20 x 30 and centred in 30 x 30 (at 245); across the right edge;
  // under a clip of rows 400 to 439.
  CHECK(31, dsn_image_draw("/cover.png", 10, 10, 20, 60, 90, 0) == SIZE(60, 90));
  CHECK(32, dsn_image_draw("/cover.png", 10, 100, 20, 120, 90, DSN_IMAGE_CENTER) == SIZE(60, 90));
  CHECK(33, dsn_image_draw("/cover.jpg", 10, 240, 20, 30, 30, DSN_IMAGE_CENTER) == SIZE(20, 30));
  CHECK(34, dsn_image_draw("/cover.png", 10, w - 30, 200, 60, 90, 0) == SIZE(60, 90));
  dsn_set_clip(0, 400, w, 40);
  CHECK(35, dsn_image_draw("/cover.png", 10, 10, 380, 60, 90, 0) == SIZE(60, 90));
  dsn_set_clip(0, 0, -1, -1);

  // Over black: its white half painted white, or with DSN_IMAGE_TRANSPARENT
  // left black.
  dsn_fill(300, 110, 140, 90, DSN_BLACK);
  CHECK(36, dsn_image_draw("/cover.png", 10, 300, 110, 60, 90, 0) == SIZE(60, 90));
  CHECK(37, dsn_image_draw("/cover.png", 10, 380, 110, 60, 90, DSN_IMAGE_TRANSPARENT) == SIZE(60, 90));

  // A progressive JPEG (at 10, 120), and a picture fitted up as well as down:
  // a 120 x 400 box takes it at 120 x 180 (at 100, 120).
  CHECK(38, dsn_image_draw("/progressive.jpg", 16, 10, 120, 30, 30, 0) == SIZE(20, 30));
  CHECK(39, dsn_image_draw("/cover.jpg", 10, 100, 120, 120, 400, 0) == SIZE(120, 180));

  // Another file at the same path is read again, not the picture kept.
  CHECK(41, swap("/cover.png", 10) && dsn_image_draw("/swap.img", 9, 300, 300, 60, 90, 0) == SIZE(60, 90));
  CHECK(42, swap("/note.jpg", 9) && dsn_image_draw("/swap.img", 9, 300, 300, 60, 90, 0) == DSN_ERR_FORMAT);
  dsn_refresh();
  return 0;
}
