// Exercises the async network calls against desktop fixtures. Exits 0 on pass,
// or the failing check number. Run with DESSEN_NET_ROOT (and DESSEN_FS_ROOT for
// fetch_to_sd). The app is written exactly as it would be on a device: it does
// not know or care whether the host answered immediately or parked it.
#include "dessen.h"

static int eq(const unsigned char *a, const char *b, int n) {
  for (int i = 0; i < n; i++)
    if (a[i] != (unsigned char)b[i]) return 0;
  return 1;
}

#define CHECK(n, cond) \
  if (!(cond)) return n

int main(void) {
  // net_request: resp = u16 status (BE), u16 hdr len (BE), headers, body.
  const char *head = "GET https://example.test/hello\n";
  unsigned char resp[256];
  int hlen = 0;
  while (head[hlen]) hlen++;
  int n = dsn_net_request(head, hlen, "", 0, resp, sizeof resp);
  CHECK(1, n >= 0);
  int status = resp[0] << 8 | resp[1];
  int hdrlen = resp[2] << 8 | resp[3];
  CHECK(2, status == 200);
  const unsigned char *body = resp + 4 + hdrlen;
  CHECK(3, n == 11 && eq(body, "hello world", 11));

  // a 404 fixture still returns the body and the real status
  const char *h2 = "GET https://example.test/missing\n";
  int h2len = 0;
  while (h2[h2len]) h2len++;
  n = dsn_net_request(h2, h2len, "", 0, resp, sizeof resp);
  CHECK(4, n >= 0 && (resp[0] << 8 | resp[1]) == 404);

  // fetch_to_sd streams a URL to a file without it passing through app memory
  int got = dsn_fetch_to_sd("https://example.test/book.bin", 29, "/fetched.bin", 12);
  CHECK(5, got > 0);
  unsigned char back[64];
  CHECK(6, dsn_fs_read("/fetched.bin", 12, back, sizeof back) == got);
  char seen[DSN_RESPONSE_HEAD_MAX];

  // http_request_to_sd: the fixture wants an Authorization; without it, a 401
  // is DSN_ERR_DENIED, no file is kept, and the head says why.
  static const char denied[] = "GET https://example.test/locked.bin\r\n";
  CHECK(7, dsn_http_request_to_sd(denied, sizeof denied - 1, "", 0, "/locked.bin", 11) == DSN_ERR_DENIED);
  CHECK(8, dsn_fs_read("/locked.bin", 11, back, sizeof back) < 0);
  static const char challenge[] = "401\r\nwww-authenticate: Basic realm=\"test\"\r\n";
  n = dsn_http_response_head(seen, sizeof seen);
  CHECK(9, n == sizeof challenge - 1 && eq((unsigned char *)seen, challenge, n));
  static const char allowed[] = "GET https://example.test/locked.bin\r\nAuthorization: Basic dTpw\r\n";
  got = dsn_http_request_to_sd(allowed, sizeof allowed - 1, "", 0, "/locked.bin", 11);
  CHECK(10, got == 6 && dsn_fs_read("/locked.bin", 11, back, sizeof back) == 6 && eq(back, "locked", 6));
  CHECK(11, dsn_http_response_head(seen, sizeof seen) > 5 && eq((unsigned char *)seen, "200\r\n", 5));
  // A request the binding refuses never reaches the network, and has no head.
  CHECK(12, dsn_http_request_to_sd("GET https://example.test/x\nHost: a", 34, "", 0, "/x", 2) == DSN_ERR_INVALID);
  CHECK(13, dsn_http_response_head(seen, sizeof seen) == DSN_ERR_UNAVAILABLE);
  // net_request has no head, and leaves none of the download before it.
  CHECK(14, dsn_http_request_to_sd(allowed, sizeof allowed - 1, "", 0, "/locked.bin", 11) == 6);
  CHECK(15, dsn_net_request(h2, h2len, "", 0, resp, sizeof resp) >= 0);
  CHECK(16, dsn_http_response_head(seen, sizeof seen) == DSN_ERR_UNAVAILABLE);
  // fetch_to_sd is the firmware's own fetch: no head either, and none of the
  // download before it.
  CHECK(17, dsn_http_request_to_sd(allowed, sizeof allowed - 1, "", 0, "/locked.bin", 11) == 6);
  CHECK(18, dsn_fetch_to_sd("https://example.test/book.bin", 29, "/fetched.bin", 12) > 0);
  CHECK(19, dsn_http_response_head(seen, sizeof seen) == DSN_ERR_UNAVAILABLE);
  return 0;
}
