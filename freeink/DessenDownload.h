#pragma once
// http_request_to_sd's HTTP download, for any FreeInk firmware: over the
// FreeInk SDK's own network library (SecureNet's fetchResumable and
// SecureHttpClient), so a firmware gets the download, its staging and
// http_response_head without writing an HTTP client of its own, and every
// firmware saves and reports a download the same way. A firmware lends only
// what is its own (DownloadPort): its storage, a hook around the transfer,
// its User-Agent, timeout and trust, and where its input and progress go.
//
// Built where SecureNet is: a firmware, and make test (over SecureNet's
// scripted host transport). The desktop runner answers from fixtures instead.

#include <stddef.h>
#include <stdint.h>

#include "DessenServices.h"

namespace dessen {

class DownloadPort {
 public:
  // Storage for the body: open() creates or empties a file for writing
  // (never called while one is open), write() appends to it, close() closes
  // it (harmless when none is open).
  // The body goes to "<dest>.part" and replace() renames it over `dest` only
  // once it is whole, so a failed or cancelled download leaves no file and
  // never touches an older one.
  virtual bool open(const char* path) = 0;
  virtual bool write(const uint8_t* data, size_t len) = 0;
  virtual void close() = 0;
  virtual void remove(const char* path) = 0;
  virtual bool replace(const char* from, const char* to) = 0;
  // Called with true before the transfer and false after it, for what a
  // firmware keeps up meanwhile (CrossPoint: Wi-Fi out of power save).
  virtual void transfer(bool) {}
  // After each part of the body: bytes saved, and the whole size (0 when
  // the server gave none). It only grows, but for a server that ignored a
  // resume, where the file starts again from 0. For a
  // background download's news (Services::downloadMoved), and for a
  // firmware that reads its input here to set the cancel flag runDownload()
  // polls. The host draws nothing over the app for it.
  virtual void progress(size_t, size_t) {}
  // Called every few milliseconds while the transfer waits on the server,
  // body or not, before the cancel flag is read: progress() alone falls
  // silent while a server sends nothing, and a firmware that reads its input
  // there would miss a tap. A port throttles what it does here.
  virtual void poll() {}

  const char* userAgent = nullptr;  // the app's own User-Agent header replaces it
  uint32_t timeoutMs = 60000;       // each socket wait
  const char* rootCA = nullptr;     // PEM; nullptr skips the server's certificate check

 protected:
  ~DownloadPort() = default;
};

// Runs `request` (as Services::downloadStart got it; the strings must still
// be valid) to its end and returns the bytes saved at request.dest, or
// DSN_ERR_CANCELLED (*cancel became true), DSN_ERR_TOO_BIG or DSN_ERR_IO (a
// non-2xx answer too: the binding makes a 401 or 403 DSN_ERR_DENIED). A GET
// resumes a body cut short with a Range request; a POST is one attempt. The
// answer goes to `head`: a POST's whole, a GET's with its first body bytes
// (the one point SecureNet shows a GET's headers), so a GET answer with no
// body leaves only its status. Blocks; run it where a firmware runs network
// work.
int runDownload(const Download& request, ResponseHead& head, DownloadPort& port, const bool* cancel);

}  // namespace dessen
