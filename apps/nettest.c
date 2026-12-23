// Exercises the async network calls against desktop fixtures. Exits 0 on pass,
// or the failing check number. Run with DESSEN_NET_ROOT (and DESSEN_FS_ROOT for
// fetch_to_sd), and "bb" on stdin: the Backs that stop the stalled downloads
// (each reaching the app afterwards, as Back), then
// "t10,10;t39,39;t40,40;t10,10;t5,5;t5,5;": taps on and off its back button
// (dsn_back_button), the first of which stops a third.
// The app is written exactly as it would be on a device: it does not know or
// care whether the host answered immediately or parked it. Most requests go
// through the SDK layer (dsn_request_*); the raw calls stay checked too, for
// the request formats the binding takes and refuses.
#include "dessen.h"

static int eq(const unsigned char *a, const char *b, int n) {
  for (int i = 0; i < n; i++)
    if (a[i] != (unsigned char)b[i]) return 0;
  return 1;
}

#define CHECK(n, cond) \
  if (!(cond)) return n

int main(void) {
  // dsn_request_send: the request, then the answer in one buffer; the body
  // comes back at its front.
  char req[256];
  int status = 0;
  int n = dsn_request_get(req, sizeof req, "https://example.test/hello");
  n = dsn_request_send(req, sizeof req, n, 0, 0, &status);
  CHECK(1, n >= 0);
  CHECK(2, status == 200);
  CHECK(3, n == 11 && eq((const unsigned char *)req, "hello world", 11));

  // net_request itself: resp = u16 status (BE), u16 hdr len (BE), headers, body.
  unsigned char resp[256];
  // a 404 fixture still returns the body and the real status
  const char *h2 = "GET https://example.test/missing\n";
  int h2len = 0;
  while (h2[h2len]) h2len++;
  n = dsn_net_request(h2, h2len, "", 0, resp, sizeof resp);
  CHECK(4, n == 4 && (resp[0] << 8 | resp[1]) == 404 && eq(resp + 4 + (resp[2] << 8 | resp[3]), "nope", 4));

  // dsn_request_save: a GET, streamed to a file without passing through app memory.
  n = dsn_request_get(req, sizeof req, "https://example.test/book.bin");
  int got = dsn_request_save(req, n, "/fetched.bin");
  CHECK(5, got == 19);
  unsigned char back[64];
  CHECK(6, dsn_fs_read("/fetched.bin", 12, back, sizeof back) == got && eq(back, "the book bytes here", 19));
  // An answer with no body is no download: DSN_ERR_IO, and the file there stays.
  n = dsn_request_get(req, sizeof req, "https://example.test/empty.bin");
  CHECK(50, dsn_request_save(req, n, "/fetched.bin") == DSN_ERR_IO);
  CHECK(51, dsn_fs_read("/fetched.bin", 12, back, sizeof back) == got);

  // The fixture wants an Authorization: without it, a 401 is DSN_ERR_DENIED
  // and no file is kept; with it, the download.
  int locked = dsn_request_get(req, sizeof req, "https://example.test/locked.bin");
  CHECK(7, dsn_request_save(req, locked, "/locked.bin") == DSN_ERR_DENIED);
  CHECK(8, dsn_fs_read("/locked.bin", 11, back, sizeof back) < 0);
  n = dsn_request_header(req, sizeof req, locked, "Authorization", "Basic dTpw");
  got = dsn_request_save(req, n, "/locked.bin");
  CHECK(25, got == 6 && dsn_fs_read("/locked.bin", 11, back, sizeof back) == 6 && eq(back, "locked", 6));
  CHECK(26, dsn_fs_delete("/locked.bin", 11) == 0);
  // The raw call takes CRLF lines, blanks before the value, a blank last line.
  static const char allowed[] = "GET https://example.test/locked.bin\r\nAccept: */*\r\nAuthorization: \t Basic dTpw\r\n\r\n";
  got = dsn_fetch_to_sd(allowed, sizeof allowed - 1, "/locked.bin", 11);
  CHECK(9, got == 6 && dsn_fs_read("/locked.bin", 11, back, sizeof back) == 6 && eq(back, "locked", 6));
  // A 403 is DSN_ERR_DENIED too; another status is DSN_ERR_IO.
  n = dsn_request_get(req, sizeof req, "https://example.test/forbidden.bin");
  CHECK(10, dsn_request_save(req, n, "/f") == DSN_ERR_DENIED);
  n = dsn_request_get(req, sizeof req, "https://example.test/missing");
  CHECK(11, dsn_request_save(req, n, "/f") == DSN_ERR_IO);
  CHECK(12, dsn_fs_read("/f", 2, back, sizeof back) < 0);

  // The layer refuses a line break in a part (no header can be slipped in)
  // and a request past its buffer, without calling the host; a POST sends its body.
  n = dsn_request_get(req, sizeof req, "https://example.test/book.bin");
  CHECK(27, dsn_request_header(req, sizeof req, n, "X-A", "1\nHost: b") == DSN_ERR_INVALID);
  CHECK(28, dsn_request_save(req, dsn_request_header(req, sizeof req, n, "X-A\r", "1"), "/x") == DSN_ERR_INVALID);
  CHECK(29, dsn_request_get(req, 29, "https://example.test/book") == DSN_ERR_TOO_BIG);
  n = dsn_request_get(req, 30, "https://example.test/book");  // exactly full
  CHECK(30, n == 30 && req[29] == '\n');
  n = dsn_request_post(req, sizeof req, "https://example.test/hello");
  n = dsn_request_header(req, sizeof req, n, "X-Note", "hi");
  CHECK(31, dsn_request_send(req, sizeof req, n, "a", 1, &status) == 11 && status == 200);
  n = dsn_request_get(req, sizeof req, "https://example.test/missing");
  CHECK(32, dsn_request_send(req, sizeof req, n, 0, 0, &status) == 4 && status == 404 && eq((const unsigned char *)req, "nope", 4));
  // An answer too big for what is left of the buffer: DSN_ERR_TOO_BIG.
  n = dsn_request_get(req, 40, "https://example.test/hello");
  CHECK(33, dsn_request_send(req, 40, n, 0, 0, &status) == DSN_ERR_TOO_BIG);

  static const char book[] = "GET https://example.test/book.bin\n";
  // Requests the binding refuses never reach the network: not a GET, a
  // header the HTTP client sets itself, a line that is not a header, no URL,
  // a control byte in the URL, a bad dest, a request past 1,024 bytes.
  static const char post[] = "POST https://example.test/book.bin\n";
  CHECK(13, dsn_fetch_to_sd(post, sizeof post - 1, "/x", 2) == DSN_ERR_INVALID);
  static const char host[] = "GET https://example.test/book.bin\nHost: a";
  CHECK(14, dsn_fetch_to_sd(host, sizeof host - 1, "/x", 2) == DSN_ERR_INVALID);
  static const char line[] = "GET https://example.test/book.bin\nno colon\n";
  CHECK(15, dsn_fetch_to_sd(line, sizeof line - 1, "/x", 2) == DSN_ERR_INVALID);
  CHECK(16, dsn_fetch_to_sd("GET ", 4, "/x", 2) == DSN_ERR_INVALID);
  CHECK(17, dsn_fetch_to_sd("GET https://example.test/\x01", 26, "/x", 2) == DSN_ERR_INVALID);
  CHECK(18, dsn_fetch_to_sd(book, sizeof book - 1, "/../x", 5) == DSN_ERR_INVALID);
  static char longer[1100];
  for (int i = 0; i < (int)sizeof longer; i++) longer[i] = i < 4 ? "GET "[i] : 'a';
  CHECK(19, dsn_fetch_to_sd(longer, sizeof longer, "/x", 2) == DSN_ERR_INVALID);
  CHECK(20, dsn_fs_read("/x", 2, back, sizeof back) < 0);
  // net_request takes the same format: PUT, a header, but no framing header.
  static const char put[] = "PUT https://example.test/hello\nX-Note: hi\n";
  CHECK(21, dsn_net_request(put, sizeof put - 1, "a", 1, resp, sizeof resp) == 11);
  static const char framed[] = "POST https://example.test/hello\nContent-Length: 1\n";
  CHECK(22, dsn_net_request(framed, sizeof framed - 1, "a", 1, resp, sizeof resp) == DSN_ERR_INVALID);

  // A server gone silent: the download waits until the reader stops it with
  // Back (the runner's input), and nothing is kept: the raw call, then the
  // layer's. The Back is the app's too: it comes next, to do what Back does.
  static const char slow[] = "GET https://example.test/slow.bin\n";
  CHECK(23, dsn_fetch_to_sd(slow, sizeof slow - 1, "/slow.bin", 9) == DSN_ERR_CANCELLED);
  CHECK(24, dsn_fs_read("/slow.bin", 9, back, sizeof back) < 0);
  CHECK(47, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);
  n = dsn_request_get(req, sizeof req, "https://example.test/slow.bin");
  CHECK(34, dsn_request_save(req, n, "/slow.bin") == DSN_ERR_CANCELLED);
  CHECK(35, dsn_fs_read("/slow.bin", 9, back, sizeof back) < 0);
  CHECK(48, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);

  // The back button: a tap on it is Back, so it stops a stalled download
  // (t10,10), and that Back comes next; a tap on it while the app waits is
  // Back too (t39,39); a tap past it is a tap
  // (t40,40). A width of 0 clears it (t10,10 is a tap again). A rect across
  // the corner is cut to the screen (t5,5 is Back); one wholly off it clears
  // it (t5,5 is a tap).
  CHECK(36, dsn_back_button(0, 0, 40, 40) == 0);
  n = dsn_request_get(req, sizeof req, "https://example.test/slow.bin");
  CHECK(37, dsn_request_save(req, n, "/slow.bin") == DSN_ERR_CANCELLED);
  CHECK(38, dsn_fs_read("/slow.bin", 9, back, sizeof back) < 0);
  CHECK(39, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);
  CHECK(49, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);
  unsigned event = dsn_wait_event();
  CHECK(40, DSN_EV_TYPE(event) == DSN_EV_TAP && DSN_EV_X(event) == 40 && DSN_EV_Y(event) == 40);
  CHECK(41, dsn_back_button(0, 0, 0, 40) == 0);
  CHECK(42, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_TAP);
  CHECK(43, dsn_back_button(-30, -30, 40, 40) == 0);
  CHECK(44, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);
  CHECK(45, dsn_back_button(-100, 0, 50, 40) == 0);
  CHECK(46, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_TAP);

  // The bar: the next download fills it (the desktop: at once), whatever the
  // app's clip, and only that one; a refused request leaves it for the next,
  // a failed one uses it up, and a stalled one leaves it half full until Back
  // stops it. The Makefile looks for each bar's fill in the trace, by its y.
  CHECK(52, dsn_fetch_progress(10, 100, 200, 8) == 0 && dsn_set_clip(0, 0, 5, 5) == 0);
  CHECK(53, dsn_fetch_to_sd(post, sizeof post - 1, "/x", 2) == DSN_ERR_INVALID);
  CHECK(54, dsn_fetch_to_sd(book, sizeof book - 1, "/fetched.bin", 12) == 19);
  CHECK(55, dsn_set_clip(0, 0, -1, 0) == 0);
  CHECK(56, dsn_fetch_to_sd(book, sizeof book - 1, "/fetched.bin", 12) == 19);
  CHECK(57, dsn_fetch_progress(10, 200, 200, 8) == 0);
  n = dsn_request_get(req, sizeof req, "https://example.test/forbidden.bin");
  CHECK(58, dsn_request_save(req, n, "/fetched.bin") == DSN_ERR_DENIED);
  CHECK(59, dsn_fetch_to_sd(book, sizeof book - 1, "/fetched.bin", 12) == 19);
  CHECK(60, dsn_fetch_progress(10, 300, 200, 8) == 0);
  CHECK(61, dsn_fetch_to_sd(slow, sizeof slow - 1, "/slow.bin", 9) == DSN_ERR_CANCELLED);
  CHECK(62, DSN_EV_TYPE(dsn_wait_event()) == DSN_EV_BACK);
  return 0;
}
