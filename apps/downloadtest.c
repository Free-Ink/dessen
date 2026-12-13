// A background download (download_start) against the desktop's fixtures, as
// an app with a progress popup runs one: it waits on events, reads
// download_status at each DSN_EV_DOWNLOAD, and stops on CONFIRM. Exits 0 on
// pass, or the failing check number. Run with DESSEN_NET_ROOT and
// DESSEN_FS_ROOT and "cb" on stdin (CONFIRM stops the background download,
// Back the blocking one at the end):
//   example.test/slow.bin  100 bytes, with slow.bin.stall saying 40
//   example.test/book.bin  19 bytes
//   example.test/locked.bin, wanting an Authorization (.require)
#include "dessen.h"

#define CHECK(n, cond) \
  if (!(cond)) return n

static unsigned le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static int len(const char *text) {
  int n = 0;
  while (text[n]) n++;
  return n;
}

static int start(const char *request, const char *dest) {
  return dsn_download_start(request, len(request), "", 0, dest, len(dest));
}

// The events of the download in flight, until it ends or a CONFIRM comes:
// how many came, and the last progress read.
static int events, status;
static unsigned received, total;
static unsigned stopped;  // the event that ended the wait, when not a download's

static void follow(void) {
  unsigned char progress[8];
  events = 0, stopped = 0;
  for (;;) {
    const unsigned ev = dsn_wait_event();
    if (DSN_EV_TYPE(ev) != DSN_EV_DOWNLOAD) {
      stopped = ev;
      return;
    }
    events++;
    status = dsn_download_status(progress, sizeof progress);
    if (le32(progress) < received) status = -100;  // progress never goes back
    received = le32(progress), total = le32(progress + 4);
    if (status != DSN_PENDING) return;
  }
}

int main(void) {
  unsigned char back[128];
  CHECK(1, dsn_download_status(back, 8) == DSN_ERR_UNAVAILABLE);

  // A server that goes silent at 40 of 100 bytes: the app runs on, hears the
  // head and two steps, and stops it on CONFIRM.
  CHECK(2, start("GET https://example.test/slow.bin\r\n", "/slow.bin") == 0);
  CHECK(3, dsn_download_status(back, 8) == DSN_PENDING);
  CHECK(4, dsn_http_request_to_sd("GET https://example.test/book.bin", 33, "", 0, "/b", 2) == DSN_ERR_BUSY);
  CHECK(5, dsn_http_response_head(back, sizeof back) == DSN_ERR_BUSY);
  follow();
  CHECK(6, DSN_EV_TYPE(stopped) == DSN_EV_CONFIRM && status == DSN_PENDING);
  CHECK(7, events == 3 && received == 40 && total == 100);
  CHECK(8, dsn_download_cancel() == DSN_ERR_CANCELLED);
  CHECK(9, dsn_download_status(back, 8) == DSN_ERR_CANCELLED);
  CHECK(10, dsn_fs_read("/slow.bin", 9, back, sizeof back) < 0);
  CHECK(11, dsn_fs_read("/slow.bin.part", 14, back, sizeof back) < 0);

  // A whole download: the head, three quarters, then the end, with no input.
  received = 0;
  CHECK(12, start("GET https://example.test/book.bin\r\n", "/book.bin") == 0);
  follow();
  CHECK(13, stopped == 0 && status == 19 && events == 5 && received == 19 && total == 19);
  CHECK(14, dsn_fs_read("/book.bin", 9, back, sizeof back) == 19);
  CHECK(15, dsn_download_status(back, 8) == 19);  // kept
  CHECK(16, dsn_http_response_head(back, sizeof back) >= 5 && back[0] == '2');

  // A refusal: DSN_ERR_DENIED from the 401, its head after it, no file.
  received = 0;
  CHECK(17, start("GET https://example.test/locked.bin", "/locked.bin") == 0);
  follow();
  CHECK(18, status == DSN_ERR_DENIED && events == 1);
  CHECK(19, dsn_http_response_head(back, sizeof back) >= 5 && back[0] == '4' && back[2] == '1');
  CHECK(20, dsn_fs_read("/locked.bin", 11, back, sizeof back) < 0);

  // No fixture: no answer at all, heard as an end all the same.
  CHECK(21, start("GET https://example.test/absent", "/absent") == 0);
  follow();
  CHECK(22, status == DSN_ERR_IO && events == 1);

  // A blocking download gone silent: the app's own "Loading" stays the last
  // frame (the host draws nothing), until Back stops it.
  dsn_clear();
  dsn_text_box(0, 0, 200, 40, "Loading", 7, DSN_FONT_BODY, 0, 1, 0);
  dsn_refresh();
  CHECK(23, dsn_http_request_to_sd("GET https://example.test/slow.bin", 33, "", 0, "/slow.bin", 9) == DSN_ERR_CANCELLED);
  CHECK(24, dsn_fs_read("/slow.bin", 9, back, sizeof back) < 0);
  dsn_text_box(0, 40, 200, 40, "Done", 4, DSN_FONT_BODY, 0, 1, 0);
  dsn_refresh();
  return 0;
}
