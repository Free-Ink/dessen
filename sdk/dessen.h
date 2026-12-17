// dessen app SDK. Freestanding: no libc. The dsn_* calls come from
// dessen_calls.h, generated from abi/freeink.api; this file only adds a few
// conveniences on top.
#pragma once
#include "dessen_abi.h"
#include "dessen_calls.h"

static inline int dsn_screen_width(void) { return (int)(dsn_screen() >> 16); }
static inline int dsn_screen_height(void) { return (int)(dsn_screen() & 0xffff); }

// One line of text in the small font, from (x, y) to the right screen edge.
static inline void dsn_text(int x, int y, const char *s) {
  int len = 0;
  while (s[len]) len++;
  dsn_text_box(x, y, 0, 0, s, len, DSN_FONT_SMALL, DSN_ALIGN_LEFT, 1, 0);
}

// ---- The app-side layer ------------------------------------------------------
// Plain C over the calls, static inline like the rest: an app pays only for
// what it calls. docs/writing-apps.md, "The app-side layer", shows them in use.

static inline int dsn__len(const char *s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}
// The n bytes at p, little-endian.
static inline unsigned dsn__le(const unsigned char *p, int n) {
  unsigned v = 0;
  while (n--) v = v << 8 | p[n];
  return v;
}

// Requests. The request text the host takes ("GET <url>\n", then a
// "Name:value\n" line per header) is built in a buffer the app owns, and its
// length is threaded through the calls: each returns the new length, or a
// DSN_ERR_* that the later ones pass on without calling the host
// (DSN_ERR_TOO_BIG: it did not fit; DSN_ERR_INVALID: a CR or LF in a part).
//
//   char buf[512];
//   int n = dsn_request_get(buf, sizeof buf, "https://example.org/book.epub");
//   n = dsn_request_header(buf, sizeof buf, n, "Authorization", auth);
//   int saved = dsn_request_save(buf, n, "/books/book.epub");

// Appends text, then end, to the len bytes of a request in buf.
static inline int dsn__request_put(char *buf, int cap, int len, const char *text, char end) {
  if (len < 0) return len;
  for (;; text++) {
    char c = *text;
    if (c == '\n' || c == '\r') return DSN_ERR_INVALID;
    if (len >= cap) return DSN_ERR_TOO_BIG;
    buf[len++] = c ? c : end;
    if (!c) return len;
  }
}
static inline int dsn_request_get(char *buf, int cap, const char *url) {
  return dsn__request_put(buf, cap, dsn__request_put(buf, cap, 0, "GET", ' '), url, '\n');
}
static inline int dsn_request_post(char *buf, int cap, const char *url) {
  return dsn__request_put(buf, cap, dsn__request_put(buf, cap, 0, "POST", ' '), url, '\n');
}
// Adds "name:value". The host refuses the headers its HTTP client sets
// itself (Host, Connection, Content-Length, Transfer-Encoding).
static inline int dsn_request_header(char *buf, int cap, int len, const char *name, const char *value) {
  return dsn__request_put(buf, cap, dsn__request_put(buf, cap, len, name, ':'), value, '\n');
}
// dsn_net_request: the answer goes after the request in buf, then its body
// is moved to the front of buf. Returns the body's length, with *status the
// HTTP status (any: a 401 or a 404 is a status here), or a DSN_ERR_*.
static inline int dsn_request_send(char *buf, int cap, int len, const void *body, int body_len, int *status) {
  if (len < 0) return len;
  unsigned char *answer = (unsigned char *)buf + len;
  int n = dsn_net_request(buf, len, body, body_len, answer, cap - len);
  if (n < 0) return n;
  *status = answer[0] << 8 | answer[1];
  const unsigned char *from = answer + 4 + (answer[2] << 8 | answer[3]);
  for (int i = 0; i < n; i++) buf[i] = (char)from[i];
  return n;
}
// dsn_fetch_to_sd: a GET's body saved to dest (a NUL-terminated path),
// streamed, whole or not at all. The bytes saved, or DSN_ERR_DENIED (the
// server's 401 or 403), DSN_ERR_CANCELLED (Back or Home), DSN_ERR_IO,
// DSN_ERR_TOO_BIG or DSN_ERR_INVALID. It blocks: draw what the reader sees first.
static inline int dsn_request_save(const char *buf, int len, const char *dest) {
  if (len < 0) return len;
  return dsn_fetch_to_sd(buf, len, dest, dsn__len(dest));
}

// The app's own files, flat in its folder (dsn_fs_app_dir), since no call
// makes folders: settings at <folder>/<name>, a cache at <folder>/cache-<name>.
// Writes the path, NUL-terminated, into out: its length, or DSN_ERR_INVALID
// (a name empty or with a '/') or DSN_ERR_TOO_BIG.
static inline int dsn__app_path(const char *prefix, const char *name, char *out, int cap) {
  if (!*name) return DSN_ERR_INVALID;
  int n = dsn_fs_app_dir(out, cap);
  if (n < 0) return n;
  out[n++] = '/';
  for (int part = 0; part < 2; part++)
    for (const char *s = part ? name : prefix; *s; s++) {
      if (*s == '/') return DSN_ERR_INVALID;
      if (n + 1 >= cap) return DSN_ERR_TOO_BIG;
      out[n++] = *s;
    }
  out[n] = 0;
  return n;
}
static inline int dsn_config_path(const char *name, char *out, int cap) { return dsn__app_path("", name, out, cap); }
static inline int dsn_cache_path(const char *name, char *out, int cap) { return dsn__app_path("cache-", name, out, cap); }

// A bounded cache: at most `slots` files (1 to 64; a count outside is taken
// as the nearer end), the least recently used one reused when it is full.
// The files are named by slot, <folder>/cache-<name>-<n> with n from 0 to
// slots - 1, so the folder never holds more and nothing is listed; the index,
// <folder>/cache-<name>.index, is a format byte (1), then 5 bytes an entry
// (the key's 32-bit FNV-1a hash, little-endian, and its slot), least recently
// used first. A missing, short or damaged index is an empty cache; one that
// holds a key twice keeps its last entry. Two keys with the same hash share
// an entry. Fewer slots than before drop the entries
// in the slots past them and delete their files. Each call reads and may
// rewrite the index, with 321 bytes of it on its stack; `out` (a path, as
// dsn_cache_path's) is where the path goes, and scratch.
//
//   char bmp[64];
//   int n = dsn_cache_get("pictures", 32, url, bmp, sizeof bmp);
//   if (n == 0 && (n = dsn_cache_put("pictures", 32, url, bmp, sizeof bmp)) > 0 &&
//       dsn_image_convert(src, src_len, bmp, n, 200) < 0) {
//     dsn_cache_remove("pictures", 32, url, bmp, sizeof bmp);
//     n = 0;
//   }
//   if (n > 0) dsn_image_draw(bmp, 20, 40);

// Ends the path at base with "-<slot>" or, for a slot below 0, ".index".
static inline int dsn__cache_file(char *out, int n, int slot) {
  char digits[] = {'-', (char)('0' + slot / 10), (char)('0' + slot % 10), 0};
  const char *t = slot < 0 ? ".index" : slot < 10 ? (digits[1] = digits[2], digits[2] = 0, digits) : digits;
  while (*t) out[n++] = *t++;
  out[n] = 0;
  return n;
}
// op: 0 get, 1 put, 2 remove.
static inline int dsn__cache(int op, const char *name, int slots, const char *key, char *out, int cap) {
  unsigned char index[1 + 5 * 64], probe;
  unsigned hash = 0x811c9dc5u;
  for (const char *k = key; *k; k++) hash = (hash ^ (unsigned char)*k) * 0x01000193u;
  slots = slots < 1 ? 1 : slots > 64 ? 64 : slots;
  const int base = dsn__app_path("cache-", name, out, cap);
  if (base < 0) return base;
  if (base + 7 > cap) return DSN_ERR_TOO_BIG;  // ".index" and its NUL
  int len = dsn_fs_read(out, dsn__cache_file(out, base, -1), index, sizeof index), kept = 1, slot = -1, last = 0, at;
  if (len < 1 || index[0] != 1 || (len - 1) % 5) len = 1;
  // The entries kept, packed, without key's: its slot is the last of its
  // entries (a damaged index may hold more), and whether that was the most
  // recently used. Entries in slots past `slots` go, with their files.
  for (at = 1; at < len; at += 5) {
    if (index[at + 4] >= slots) {
      dsn_fs_delete(out, dsn__cache_file(out, base, index[at + 4]));
    } else if (dsn__le(index + at, 4) == hash) {
      slot = index[at + 4], last = at + 5 >= len;
    } else {
      for (int i = 0; i < 5; i++) index[kept + i] = index[at + i];
      kept += 5;
    }
  }
  len = kept;
  if (slot < 0 && op != 1) return 0;
  if (slot < 0 && len > 5 * slots) {  // full: the least recently used makes room
    slot = index[5];
    for (at = 1; at + 5 < len; at++) index[at] = index[at + 5];
    len -= 5;
  } else if (slot < 0)
    for (slot = 0;; slot++) {  // fewer entries than slots: an unused one
      for (at = 1; at < len && index[at + 4] != slot; at += 5) {}
      if (at >= len) break;
    }
  int n = dsn__cache_file(out, base, slot), keep = op != 2;
  if (op == 0) {
    keep = dsn_fs_read_at(out, n, 0, &probe, 1) >= 0;
    if (keep && last) return n;  // already the most recently used
  } else
    dsn_fs_delete(out, n);
  if (keep) {
    for (at = 0; at < 4; at++) index[len + at] = (unsigned char)(hash >> 8 * at);
    index[len + 4] = (unsigned char)slot;
    len += 5;
  }
  index[0] = 1;
  const int saved = dsn_fs_write(out, dsn__cache_file(out, base, -1), index, len);
  if (op == 1 && saved < 0) return saved;
  return keep ? dsn__cache_file(out, base, slot) : 0;
}
// The path of key's file, as it was put: its length, or 0 when the cache
// does not hold it (or its file is gone), or a DSN_ERR_*. A hit becomes the
// most recently used.
static inline int dsn_cache_get(const char *name, int slots, const char *key, char *out, int cap) {
  return dsn__cache(0, name, slots, key, out, cap);
}
// A slot for key, its file deleted, for the app to write: the path's length,
// or a DSN_ERR_*. The key's own slot when it has one, else an unused one,
// else the least recently used one's. On a failed write, dsn_cache_remove.
static inline int dsn_cache_put(const char *name, int slots, const char *key, char *out, int cap) {
  return dsn__cache(1, name, slots, key, out, cap);
}
// Drops key and deletes its file: 0, or a DSN_ERR_* (a name it refuses).
static inline int dsn_cache_remove(const char *name, int slots, const char *key, char *out, int cap) {
  return dsn__cache(2, name, slots, key, out, cap);
}

// What the board must have. dsn_require returns when it has every need asked
// for (DSN_NEED_*, or-ed); else it says what is missing, waits for a key or a
// tap and ends the app with DSN_EXIT_NEEDS (103), "this board cannot drive
// the app". A
// manifest's "requires" lets a launcher leave the app out before it runs;
// this is for an app a host started anyway.
#define DSN_NEED_TOUCH 1
#define DSN_NEED_BUTTONS 2
#define DSN_NEED_PSRAM 4
static inline void dsn_require(int needs) {
  dsn_device_info info;  // the host writes all of it
  dsn_device(&info, sizeof info);
  const char *missing = 0;
  if ((needs & DSN_NEED_TOUCH) && !info.has_touch) missing = "This app needs a touch screen.";
  else if ((needs & DSN_NEED_BUTTONS) && !info.has_buttons) missing = "This app needs buttons.";
  else if ((needs & DSN_NEED_PSRAM) && !info.has_psram) missing = "This app needs more memory than this reader has.";
  if (!missing) return;
  int line = dsn_line_height(DSN_FONT_BODY);
  dsn_clear();
  dsn_text_box(line, (dsn_screen_height() - 3 * line) / 2, dsn_screen_width() - 2 * line, 3 * line, missing,
               dsn__len(missing), DSN_FONT_BODY, DSN_ALIGN_CENTER, 3, 0);
  dsn_refresh();
  dsn_wait_event();
  dsn_exit(DSN_EXIT_NEEDS);
  for (;;) {}
}

// Ends the app with DSN_EXIT_PANIC, leaving text in crash_report.txt in its folder,
// where a device keeps it, and handing it to the desktop call (6), with which
// the runner says it. (This takes the place of the generated wrapper.)
static inline __attribute__((noreturn)) void dsn_panic(const void *text, int text_len) {
  char path[256];
  int n = dsn__app_path("", "crash_report.txt", path, sizeof path);
  if (n > 0) dsn_fs_write(path, n, text, text_len);
  dsn_call2(DSN_SYS_PANIC, (long)text, text_len);
  dsn_exit(DSN_EXIT_PANIC);
  for (;;) {}
}

// Pictures. image_convert makes a JPEG or PNG a 1-bit BMP on the card;
// dsn_image_draw draws such a BMP with its top-left corner at (x, y), at its
// own size: its rectangle white, then its ink black. It reads and draws it in
// strips of rows through a 512-byte buffer on its stack, so the picture never
// sits in app memory. Rows top-down or bottom-up, either palette order. 0, or
// DSN_ERR_IO (no such file), DSN_ERR_FORMAT (not an uncompressed 1-bit BMP),
// DSN_ERR_TOO_BIG (wider than 4,096 pixels). Strips off the top or the bottom
// of the screen are not read.
//
//   if (dsn_image_convert("/books/cover.jpg", 16, "/app/cover.bmp", 14, 200) == 0)
//     dsn_image_draw("/app/cover.bmp", 20, 40);
static inline int dsn_image_draw(const char *bmp_path, int x, int y) {
  unsigned char strip[512];
  const int len = dsn__len(bmp_path);
  int n = dsn_fs_read_at(bmp_path, len, 0, strip, 54);
  if (n < 0) return n;
  const unsigned offset = dsn__le(strip + 10, 4);
  const int w = (int)dsn__le(strip + 18, 4), h = (int)dsn__le(strip + 22, 4);
  // At 26, one plane and one bit a pixel; at 30, no compression.
  if (n < 54 || strip[0] != 'B' || strip[1] != 'M' || dsn__le(strip + 26, 4) != 0x10001 || dsn__le(strip + 30, 4) ||
      w <= 0 || h == 0 || h < -32767 || h > 32767)
    return DSN_ERR_FORMAT;
  if (w > 8 * (int)sizeof strip) return DSN_ERR_TOO_BIG;
  // The first palette entry, after the info header: dark, its clear bits are ink.
  if (dsn_fs_read_at(bmp_path, len, 14 + dsn__le(strip + 14, 4), strip, 4) != 4) return DSN_ERR_FORMAT;
  const int format = strip[0] + strip[1] + strip[2] < 384 ? DSN_BITMAP_MASK : DSN_BITMAP_BW;
  const int rows = h < 0 ? -h : h, stride = (w + 31) / 32 * 4, bytes = (w + 7) / 8;
  const int per = (int)sizeof strip / stride, bottom = dsn_screen_height();
  dsn_fill(x, y, w, rows, DSN_WHITE);
  for (int top = 0; top < rows; top += per) {
    const int count = rows - top < per ? rows - top : per;
    if (y + top + count <= 0 || y + top >= bottom) continue;
    // A bottom-up file (h > 0) keeps these rows the other way round.
    const int first = h < 0 ? top : rows - top - count;
    n = dsn_fs_read_at(bmp_path, len, offset + (unsigned)(first * stride), strip, count * stride);
    if (n != count * stride) return n < 0 ? n : DSN_ERR_FORMAT;
    for (int row = 1; row < count; row++)  // each row's padding dropped
      for (int i = 0; i < bytes; i++) strip[row * bytes + i] = strip[row * stride + i];
    for (int row = 0; h > 0 && row < count / 2; row++)
      for (int i = 0; i < bytes; i++) {
        unsigned char *a = strip + row * bytes + i, *b = strip + (count - 1 - row) * bytes + i, keep = *a;
        *a = *b, *b = keep;
      }
    dsn_bitmap(x, y + top, w, count, strip, count * bytes, w, count, format, DSN_BITMAP_CENTER, DSN_BLACK, 0);
  }
  return 0;
}
