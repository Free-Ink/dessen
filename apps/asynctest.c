// Drives one async call. The app cannot tell whether the host answered at once
// or parked it for several ticks; it just reads the result. The host test backs
// this with a service that deliberately parks, exercising the kBusy path. Then
// a background download (download_start), which the app does not wait on:
// its events, its status, every async call refused while it runs, its cancel,
// and the app ending while it runs (Back exits, Confirm opens a book), which
// the host test sees stop it.
#include "dessen.h"

static unsigned le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static int waitDownload(void) {
  unsigned ev;
  do ev = dsn_wait_event();
  while (DSN_EV_TYPE(ev) != DSN_EV_DOWNLOAD);
  return 0;
}

int main(void) {
  unsigned char resp[64];
  int n = dsn_net_request("GET x\n", 6, "", 0, resp, sizeof resp);
  if (n != 5) return 1;
  if ((resp[0] << 8 | resp[1]) != 200) return 2;            // status
  const unsigned char *body = resp + 4;                     // hdrlen 0
  if (body[0] != 'r' || body[4] != 'y') return 3;           // "ready"
  // net_request has no head.
  char head[64];
  if (dsn_http_response_head(head, sizeof head) != DSN_ERR_UNAVAILABLE) return 4;
  // A parked download the server refused: DSN_ERR_DENIED, made by the binding,
  // and the head it was handed while the app was parked.
  if (dsn_http_request_to_sd("GET x", 5, "", 0, "/x", 2) != DSN_ERR_DENIED) return 5;
  static const char want[] = "401\r\nwww-authenticate: Basic realm=\"t\"\r\n";
  n = dsn_http_response_head(head, sizeof head);
  if (n != sizeof want - 1) return 6;
  for (int i = 0; i < n; i++)
    if (head[i] != want[i]) return 7;

  // Background: nothing started yet.
  unsigned char progress[8];
  if (dsn_download_status(progress, sizeof progress) != DSN_ERR_UNAVAILABLE) return 8;
  if (dsn_download_start("GET y", 5, "", 0, "/y", 2) != 0) return 9;
  // While it runs, every async call and the head wait for it.
  char text[8];
  if (dsn_net_request("GET x\n", 6, "", 0, resp, sizeof resp) != DSN_ERR_BUSY) return 10;
  if (dsn_fetch_to_sd("x", 1, "/x", 2) != DSN_ERR_BUSY) return 11;
  if (dsn_http_request_to_sd("GET x", 5, "", 0, "/x", 2) != DSN_ERR_BUSY) return 12;
  if (dsn_download_start("GET x", 5, "", 0, "/x", 2) != DSN_ERR_BUSY) return 13;
  if (dsn_wifi_connect() != DSN_ERR_BUSY) return 14;
  if (dsn_text_input("p", 1, text, sizeof text) != DSN_ERR_BUSY) return 15;
  if (dsn_text_input_with("p", 1, "a", 1, text, sizeof text) != DSN_ERR_BUSY) return 16;
  if (dsn_rsa_keygen(1024, resp, sizeof resp, resp, sizeof resp) != DSN_ERR_BUSY) return 17;
  if (dsn_http_response_head(head, sizeof head) != DSN_ERR_BUSY) return 18;
  if (dsn_download_status(progress, sizeof progress) != DSN_PENDING) return 19;
  // Its news, as events, until its end: the server's 401, DSN_ERR_DENIED.
  int events = 0, status;
  unsigned last = 0;
  do {
    waitDownload();
    events++;
    status = dsn_download_status(progress, sizeof progress);
    if (le32(progress + 4) != 100 || le32(progress) < last) return 20;
    last = le32(progress);
  } while (status == DSN_PENDING);
  if (status != DSN_ERR_DENIED || events != 3 || last != 20) return 21;
  if (dsn_download_status(progress, sizeof progress) != DSN_ERR_DENIED) return 22;  // kept
  if (dsn_http_response_head(head, sizeof head) != sizeof want - 1) return 23;      // its head, after it
  // A cancel parks the app until it has stopped.
  if (dsn_download_start("GET y", 5, "", 0, "/y", 2) != 0) return 24;
  if (dsn_download_cancel() != DSN_ERR_CANCELLED) return 25;
  if (dsn_download_status(progress, sizeof progress) != DSN_ERR_CANCELLED) return 26;
  if (dsn_download_cancel() != DSN_ERR_CANCELLED) return 27;  // none runs: its end, at once
  if (dsn_net_request("GET x\n", 6, "", 0, resp, sizeof resp) != 5) return 28;  // free again
  // The app ends while one runs.
  if (dsn_download_start("GET y", 5, "", 0, "/y", 2) != 0) return 29;
  unsigned ev;
  do ev = dsn_wait_event();
  while (DSN_EV_TYPE(ev) == DSN_EV_DOWNLOAD);
  if (DSN_EV_TYPE(ev) == DSN_EV_CONFIRM) dsn_open_book("/b.epub", 7);
  return 0;
}
