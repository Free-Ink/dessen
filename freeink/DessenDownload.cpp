#include "DessenDownload.h"

// Nothing to build without SecureNet: a firmware that does not link it keeps
// its own downloadStart, and the library still compiles.
#if __has_include(<ResumableFetch.h>)

#include <ResumableFetch.h>
#include <string.h>
#include <strings.h>

#include <string>

namespace dessen {
namespace {

using freeink::SecureHttpClient;

// The result is the byte count as an int, and kPending is not a count.
constexpr size_t kMaxBytes = static_cast<size_t>(kPending) - 1;

struct Outcome {
  int status = -1;  // the last answer's, -1 for none
  bool complete = false;
  bool aborted = false;
};

// Each request's client settings. The app's headers go only to the URL it
// named: a redirect to another server (or to plain http) carries none of
// them, so its credentials never leave the origin they were meant for.
void setUp(SecureHttpClient& http, const Download& request, const DownloadPort& port, bool sameOrigin) {
  http.setTimeout(port.timeoutMs);
  if (port.rootCA) {
    http.setCACert(port.rootCA);
  } else {
    http.setInsecure();
  }
  if (port.userAgent) http.setUserAgent(port.userAgent);
  if (!sameOrigin) return;
  request.eachHeader([&http](const char* name, const char* value) {
    // addHeader would send a second User-Agent beside the client's own,
    // which strict servers refuse; setUserAgent replaces it.
    if (strcasecmp(name, "User-Agent") == 0) {
      http.setUserAgent(value);
    } else {
      http.addHeader(name, value);
    }
  });
}

void report(const SecureHttpClient& http, ResponseHead& head) {
  head.status(http.getStatus());
  for (const auto& header : http.getHeaders()) head.header(header.first.c_str(), header.second.c_str());
}

// A GET's client is made and gone inside fetchResumable: its progress
// callback, at an answer's first body bytes, is the one point its headers can
// be read (an error page's as a 2xx's), once per answer.
void watch(SecureHttpClient& http, ResponseHead& head) {
  http.setProgressCallback([&http, &head, seen = false](size_t, size_t) mutable {
    if (!seen) report(http, head);
    seen = true;
    return true;
  });
}


}  // namespace

int runDownload(const Download& request, ResponseHead& head, DownloadPort& port, const bool* cancel) {
  const std::string dest = request.dest, part = dest + ".part";
  if (!port.open(part.c_str())) return DSN_ERR_IO;
  size_t saved = 0;
  bool tooBig = false;
  const auto keep = [&](const uint8_t* data, size_t len) {
    if (len > kMaxBytes - saved) {
      tooBig = true;
      return false;
    }
    if (!port.write(data, len)) return false;  // the transfer stops short: not complete
    saved += len;
    return true;
  };

  // SecureNet's abort check, run while it waits: the port polls first, so a
  // cancel it reads from the firmware's input lands in the same wait.
  const auto stop = [&port, cancel] {
    port.poll();
    return cancel && *cancel;
  };
  Outcome outcome;
  port.transfer(true);
  if (strcmp(request.method, "POST") == 0) {
    SecureHttpClient http;
    if (http.begin(request.url)) {
      setUp(http, request, port, true);
      bool typed = false;
      request.eachHeader([&typed](const char* name, const char*) { typed |= strcasecmp(name, "Content-Type") == 0; });
      // net_request's default, so a form posts the same through either call.
      if (!typed) http.addHeader("Content-Type", "application/x-www-form-urlencoded");
      outcome.status = http.sendRequest(
          "POST", request.body, request.bodyLen,
          [&](const uint8_t* data, size_t len) {
            const int status = http.getStatus();
            if (status < 200 || status >= 300) return true;  // an error page: read, never saved
            if (!keep(data, len)) return false;
            port.progress(saved, http.hasContentLength() ? http.getContentLength() : 0);
            return true;
          },
          stop);
      if (outcome.status > 0) report(http, head);  // every answer, with a body or not
      outcome.aborted = http.aborted();
      outcome.complete = http.responseComplete();
    }
  } else {
    freeink::FetchSink sink;
    sink.write = keep;
    // The server ignored the Range: start the file again.
    sink.rewind = [&] {
      port.close();
      saved = 0;
      return port.open(part.c_str());
    };
    sink.progress = [&port](size_t bytes, size_t total) { port.progress(bytes, total); };
    const freeink::FetchResult result = freeink::fetchResumable(
        request.url, {},
        [&](SecureHttpClient& http, bool sameOrigin) {
          setUp(http, request, port, sameOrigin);
          watch(http, head);
        },
        sink, stop);
    outcome.status = result.status;
    outcome.complete = result.complete;
    outcome.aborted = result.aborted;
  }
  port.transfer(false);
  port.close();
  // A GET answer with no body never reached watch(): its status, alone.
  if (outcome.status != head.status()) head.status(outcome.status);

  const int code = outcome.aborted ? DSN_ERR_CANCELLED
                   : tooBig        ? DSN_ERR_TOO_BIG
                   : !outcome.complete || outcome.status < 200 || outcome.status > 299 ? DSN_ERR_IO
                                                                                      : static_cast<int>(saved);
  if (code < 0 || !port.replace(part.c_str(), dest.c_str())) {
    port.remove(part.c_str());
    return code < 0 ? code : DSN_ERR_IO;
  }
  return code;
}

}  // namespace dessen

#endif  // __has_include(<ResumableFetch.h>)
