// image_convert and dsn_image_draw from inside the VM, against the desktop
// converter. Run with DESSEN_FS_ROOT on a copy of apps/imagetest; exits 0 on
// pass, or the number of the first failed check. freeink's test_host runs it
// too, and checks the pixels it drew (on a 480 x 800 screen).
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

static int convert(const char *src, const char *dest, int height) {
  return dsn_image_convert(src, dsn__len(src), dest, dsn__len(dest), height);
}

// The BMP's width and height (negative: top-down), from its header.
static int size(const char *path, int *w, int *h) {
  unsigned char head[26];
  if (dsn_fs_read_at(path, dsn__len(path), 0, head, sizeof head) != (int)sizeof head) return 0;
  *w = (int)dsn__le(head + 18, 4), *h = (int)dsn__le(head + 22, 4);
  return head[0] == 'B' && head[1] == 'M';
}

// A 16 x 4 BMP written bottom-up, white first in its palette (so its set bits
// are ink): from the top, a full row, then the left 4 pixels, the right 4,
// none. Each row is padded to 4 bytes.
static const unsigned char upside[62 + 16] = {
    'B', 'M', 78, 0, 0, 0, 0, 0, 0, 0, 62, 0, 0, 0, 40, 0, 0, 0, 16, 0, 0, 0, 4, 0, 0, 0, 1, 0, 1, 0,
    0, 0, 0, 0, 16, 0, 0, 0, 0x13, 0x0b, 0, 0, 0x13, 0x0b, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0,
    0xff, 0xff, 0xff, 0, 0, 0, 0, 0,  // palette: white, then black
    0x00, 0x00, 0, 0,                 // the bottom row first: none
    0x00, 0x0f, 0, 0,                 // the right 4
    0xf0, 0x00, 0, 0,                 // the left 4
    0xff, 0xff, 0, 0,                 // the top row: all
};

int main(void) {
  int w = dsn_screen_width(), h = dsn_screen_height(), bw = 0, bh = 0;

  // What the app may not ask: heights 0, 1 and 2,049, a relative path, a
  // "..", the same file for both.
  CHECK(1, convert("/cover.png", "/cover.bmp", 0) == DSN_ERR_INVALID);
  CHECK(2, convert("/cover.png", "/cover.bmp", 1) == DSN_ERR_INVALID);
  CHECK(3, convert("/cover.png", "/cover.bmp", 2049) == DSN_ERR_INVALID);
  CHECK(4, convert("cover.png", "/cover.bmp", 90) == DSN_ERR_INVALID);
  CHECK(5, convert("/cover.png", "/x/../cover.bmp", 90) == DSN_ERR_INVALID);
  CHECK(6, convert("/cover.png", "/cover.png", 90) == DSN_ERR_INVALID);
  CHECK(7, convert("/cover.png", "/COVER.PNG", 90) == DSN_ERR_INVALID);  // one file on FAT

  // What the host cannot give: no file (DSN_ERR_IO); text named .jpg, an
  // interlaced PNG, a name it does not know (DSN_ERR_FORMAT). Nothing is kept.
  CHECK(11, convert("/missing.png", "/x.bmp", 90) == DSN_ERR_IO);
  CHECK(12, convert("/note.jpg", "/x.bmp", 90) == DSN_ERR_FORMAT);
  CHECK(13, convert("/interlaced.png", "/x.bmp", 90) == DSN_ERR_FORMAT);
  CHECK(14, dsn_fs_write("/note.gif", 9, "GIF89a", 6) == 0 && convert("/note.gif", "/x.bmp", 90) == DSN_ERR_FORMAT);
  CHECK(15, !size("/x.bmp", &bw, &bh));

  // Made: the PNG at its own height, 60 x 90; the JPEG a third as tall, 20 x
  // 30; the progressive JPEG twice as tall, 120 x 180. Rows top-down.
  CHECK(21, convert("/cover.png", "/png.bmp", 90) == 0 && size("/png.bmp", &bw, &bh) && bw == 60 && bh == -90);
  CHECK(22, convert("/cover.jpg", "/jpg.bmp", 30) == 0 && size("/jpg.bmp", &bw, &bh) && bw == 20 && bh == -30);
  CHECK(23, convert("/progressive.jpg", "/big.bmp", 180) == 0 && size("/big.bmp", &bw, &bh) && bw == 120 && bh == -180);
  // The picture covers a box 0.6 of the height wide: at 200 the box is 120 x
  // 200, and the 60 x 90 picture, scaled by the larger of 120 / 60 and 200 /
  // 90, is 133 x 200.
  CHECK(24, convert("/cover.png", "/wide.bmp", 200) == 0 && size("/wide.bmp", &bw, &bh) && bw == 133 && bh == -200);
  // A BMP is copied as it is.
  CHECK(25, dsn_fs_write("/up.bmp", 7, upside, sizeof upside) == 0 && convert("/up.bmp", "/copy.bmp", 90) == 0 &&
                size("/copy.bmp", &bw, &bh) && bw == 16 && bh == 4);

  // Drawing: what it cannot draw.
  CHECK(31, dsn_image_draw("/missing.bmp", 0, 0) == DSN_ERR_IO);
  CHECK(32, dsn_image_draw("/cover.png", 0, 0) == DSN_ERR_FORMAT);

  // Drawn on black, so the white is seen: the PNG's BMP at 10,20; the JPEG's
  // at 100,20; the progressive one at 10,120; the bottom-up one at 200,20;
  // the PNG's across the right edge at 400 down, and across the top, where
  // its first strip (64 rows, all above the screen) is not read.
  dsn_fill(0, 0, w, h, DSN_BLACK);
  CHECK(41, dsn_image_draw("/png.bmp", 10, 20) == 0);
  CHECK(42, dsn_image_draw("/jpg.bmp", 100, 20) == 0);
  CHECK(43, dsn_image_draw("/big.bmp", 10, 120) == 0);
  CHECK(44, dsn_image_draw("/copy.bmp", 200, 20) == 0);
  CHECK(45, dsn_image_draw("/png.bmp", w - 30, 400) == 0);
  CHECK(46, dsn_image_draw("/png.bmp", 300, -70) == 0);
  dsn_refresh();
  return 0;
}
