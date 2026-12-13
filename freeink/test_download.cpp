// runDownload (DessenDownload.cpp), the device's download, over SecureNet's
// scripted host transport (the FreeInk SDK's libs/network/SecureNet/test/host
// stubs): each connection takes the next scripted reply, and every request is
// recorded. No TLS and no sockets, so these are http:// URLs.
#include <SecureClient.h>
#include <WiFiClient.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "DessenDownload.h"

// SecureClient is only reached for https, which these tests leave alone.
namespace freeink {
SecureClient::~SecureClient() = default;
void SecureClient::setCACert(const char*) {}
void SecureClient::setInsecure() {}
int SecureClient::connect(IPAddress, uint16_t) { return 0; }
int SecureClient::connect(const char*, uint16_t) { return 0; }
size_t SecureClient::write(uint8_t) { return 0; }
size_t SecureClient::write(const uint8_t*, size_t) { return 0; }
int SecureClient::available() { return 0; }
int SecureClient::read() { return -1; }
int SecureClient::read(uint8_t*, size_t) { return -1; }
int SecureClient::peek() { return -1; }
void SecureClient::flush() {}
void SecureClient::stop() {}
uint8_t SecureClient::connected() { return 0; }
bool SecureClient::tls13Available() { return false; }
bool hostResolves(const char*) { return true; }
}  // namespace freeink

namespace {

// A card in memory, recording what the download did to it.
struct Card : dessen::DownloadPort {
  std::map<std::string, std::string> files;
  std::string openPath;
  bool failOpen = false, failWrite = false, failReplace = false;
  size_t writes = 0;  // bytes write() was handed
  std::vector<bool> transfers;
  std::vector<size_t> seen;  // progress: bytes saved
  std::vector<size_t> totals;  // progress: the whole size
  bool* cancelAt = nullptr;  // set when progress first reports
  size_t cancelAfter = 0;
  bool* cancelOnPoll = nullptr;  // set from poll(), as a tap read while the server is silent
  size_t polls = 0;

  bool open(const char* path) override {
    if (failOpen) return false;
    assert(openPath.empty());
    openPath = path;
    files[path].clear();
    return true;
  }
  bool write(const uint8_t* data, size_t len) override {
    assert(!openPath.empty());
    writes += len;
    if (failWrite) return false;
    files[openPath].append(reinterpret_cast<const char*>(data), len);
    return true;
  }
  void close() override { openPath.clear(); }
  void remove(const char* path) override {
    assert(openPath != path);  // closed before it goes
    files.erase(path);
  }
  bool replace(const char* from, const char* to) override {
    assert(openPath.empty() && files.count(from));
    if (failReplace) return false;
    files[to] = files[from];
    files.erase(from);
    return true;
  }
  void transfer(bool starting) override { transfers.push_back(starting); }
  void progress(size_t bytes, size_t total) override {
    seen.push_back(bytes);
    totals.push_back(total);
    if (cancelAt && bytes >= cancelAfter) *cancelAt = true;
  }
  void poll() override {
    polls++;
    if (cancelOnPoll) *cancelOnPoll = true;
  }
};

void serve(std::initializer_list<const char*> replies) {
  FakeNet::replies().assign(replies.begin(), replies.end());
  FakeNet::requests().clear();
  FakeNet::hosts().clear();
}

const std::string& sent(size_t index) { return FakeNet::requests().at(index); }

size_t count(const std::string& text, const std::string& part) {
  size_t found = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) found++;
  return found;
}

std::string headOf(const dessen::ResponseHead& head) {
  uint8_t out[DSN_RESPONSE_HEAD_MAX];
  const int len = head.copyTo(out, sizeof out);
  return len < 0 ? std::to_string(len) : std::string(reinterpret_cast<char*>(out), len);
}

// A request as the binding hands it: headers "name\0value\0", ending at "\0".
int run(Card& card, dessen::ResponseHead& head, const char* method, const char* url, const std::string& headers,
        const char* body = "", const bool* cancel = nullptr) {
  const std::string block = headers + std::string(1, '\0');
  const dessen::Download request{method,   url, block.c_str(), reinterpret_cast<const uint8_t*>(body),
                                 static_cast<uint32_t>(std::string(body).size()), "/book.epub"};
  head.begin();
  return dessen::runDownload(request, head, card, cancel);
}

const std::string kAuth = std::string("Authorization\0Basic dTpw\0", 25);

}  // namespace

int main() {
  // A GET: the body saved whole under dest, the app's headers sent, the head
  // the answer's, the transfer hook around it all.
  {
    Card card;
    card.userAgent = "Reader/1";
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Type: application/epub+zip\r\nX-Check: yes\r\nContent-Length: 5\r\n\r\nhello"});
    assert(run(card, head, "GET", "http://a/book", kAuth) == 5);
    assert(card.files.size() == 1 && card.files["/book.epub"] == "hello");
    assert(count(sent(0), "GET /book HTTP/1.1\r\n") == 1 && count(sent(0), "Authorization: Basic dTpw\r\n") == 1);
    assert(count(sent(0), "User-Agent: Reader/1\r\n") == 1);
    assert(headOf(head) == "200\r\ncontent-type: application/epub+zip\r\nx-check: yes\r\ncontent-length: 5\r\n");
    assert((card.transfers == std::vector<bool>{true, false}) && card.seen.back() == 5);
  }
  // The app's User-Agent replaces the firmware's: one header, never two.
  {
    Card card;
    card.userAgent = "Reader/1";
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nx"});
    assert(run(card, head, "GET", "http://a/x", std::string("User-Agent\0App/2\0", 17)) == 1);
    assert(count(sent(0), "User-Agent:") == 1 && count(sent(0), "User-Agent: App/2\r\n") == 1);
  }
  // A 401: DSN_ERR_IO (the binding names it), no file, the challenge in the head.
  {
    Card card;
    card.files["/book.epub"] = "older";
    dessen::ResponseHead head;
    serve({"HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"t\"\r\nContent-Length: 4\r\n\r\nnope"});
    assert(run(card, head, "GET", "http://a/x", "") == DSN_ERR_IO);
    assert(card.files.size() == 1 && card.files["/book.epub"] == "older");  // the older file untouched
    assert(headOf(head) == "401\r\nwww-authenticate: Basic realm=\"t\"\r\ncontent-length: 4\r\n");
  }
  // An answer with no body: its status alone (the documented limit).
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic\r\nContent-Length: 0\r\n\r\n"});
    assert(run(card, head, "GET", "http://a/x", "") == DSN_ERR_IO);
    assert(card.files.empty() && headOf(head) == "401\r\n");
  }
  // A 2xx with an empty body is a whole, empty file.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"});
    assert(run(card, head, "GET", "http://a/x", "") == 0);
    assert(card.files.size() == 1 && card.files.count("/book.epub") && card.files["/book.epub"].empty());
  }
  // A body cut short goes on with a Range request; the head is the last answer's.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n01234",
           "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 5-9/10\r\nContent-Length: 5\r\n\r\n56789"});
    assert(run(card, head, "GET", "http://a/x", kAuth) == 10);
    assert(card.files["/book.epub"] == "0123456789" && count(sent(1), "Range: bytes=5-\r\n") == 1);
    // Progress only grows across the resume, against the whole size: what a
    // background download's news (and its app's bar) is made of.
    assert(card.seen.size() >= 2 && std::is_sorted(card.seen.begin(), card.seen.end()) && card.seen.back() == 10);
    assert(std::all_of(card.totals.begin(), card.totals.end(), [](size_t total) { return total == 10; }));
    assert(count(sent(1), "Authorization: Basic dTpw\r\n") == 1);
    assert(headOf(head).rfind("206\r\ncontent-range: bytes 5-9/10\r\n", 0) == 0);
  }
  // A server that ignores the Range: the file starts again.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n01234",
           "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabcdefghij"});
    assert(run(card, head, "GET", "http://a/x", "") == 10);
    assert(card.files.size() == 1 && card.files["/book.epub"] == "abcdefghij");
  }
  // A redirect to another server carries none of the app's headers.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 302 Found\r\nLocation: http://b/y\r\nContent-Length: 0\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"});
    assert(run(card, head, "GET", "http://a/x", kAuth) == 2);
    assert(count(sent(0), "Authorization:") == 1 && count(sent(1), "Authorization:") == 0);
    assert(headOf(head) == "200\r\ncontent-length: 2\r\n");
  }
  // Cancelled from the progress hook: DSN_ERR_CANCELLED, and neither the file
  // nor its .part is left.
  {
    Card card;
    bool cancel = false;
    card.cancelAt = &cancel;
    card.cancelAfter = 1;
    FakeNet::holdOpen() = true;  // the rest of the body is still coming
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123"});
    assert(run(card, head, "GET", "http://a/x", "", "", &cancel) == DSN_ERR_CANCELLED);
    FakeNet::holdOpen() = false;
    assert(card.files.empty() && (card.transfers == std::vector<bool>{true, false}));
  }
  // Storage that fails: DSN_ERR_IO, nothing left, and nothing asked of the
  // network when the file cannot even be made.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
    card.failWrite = true;
    assert(run(card, head, "GET", "http://a/x", "") == DSN_ERR_IO && card.files.empty());
    card.failWrite = false;
    card.failOpen = true;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
    assert(run(card, head, "GET", "http://a/x", "") == DSN_ERR_IO && FakeNet::requests().empty());
    card.failOpen = false;
    card.failReplace = true;  // the whole body, but it cannot be put in place
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"});
    assert(run(card, head, "GET", "http://a/x", "") == DSN_ERR_IO && card.files.empty());
  }
  // A POST: one attempt, its body and headers sent, the form encoding when
  // the app names no Content-Type, the answer saved.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nX-Posted: 1\r\nContent-Length: 5\r\n\r\ntoken"});
    assert(run(card, head, "POST", "http://a/token", kAuth, "a=1") == 5);
    assert(card.files["/book.epub"] == "token" && card.seen.back() == 5);
    assert(count(sent(0), "POST /token HTTP/1.1\r\n") == 1 && count(sent(0), "Authorization: Basic dTpw\r\n") == 1);
    assert(count(sent(0), "Content-Type: application/x-www-form-urlencoded\r\n") == 1);
    assert(sent(0).size() >= 3 && sent(0).compare(sent(0).size() - 3, 3, "a=1") == 0);
    assert(headOf(head) == "200\r\nx-posted: 1\r\ncontent-length: 5\r\n");
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"});
    assert(run(card, head, "POST", "http://a/token", std::string("Content-Type\0text/plain\0", 24), "b") == 2);
    assert(count(sent(0), "Content-Type:") == 1 && count(sent(0), "Content-Type: text/plain\r\n") == 1);
  }
  // A refused POST: DSN_ERR_IO, no file, its head; a POST is never retried.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 403 Forbidden\r\nX-Why: no-auth\r\nContent-Length: 2\r\n\r\nno",
           "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"});
    assert(run(card, head, "POST", "http://a/token", "", "a=1") == DSN_ERR_IO);
    assert(card.files.empty() && FakeNet::requests().size() == 1 && card.writes == 0);  // an error page is never written
    assert(headOf(head) == "403\r\nx-why: no-auth\r\ncontent-length: 2\r\n");
    // A POST answer with no body still gives its headers: its client is at hand.
    serve({"HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Bearer\r\nContent-Length: 0\r\n\r\n"});
    assert(run(card, head, "POST", "http://a/token", "", "a=1") == DSN_ERR_IO && card.files.empty());
    assert(headOf(head) == "401\r\nwww-authenticate: Bearer\r\ncontent-length: 0\r\n");
  }
  // A POST cancelled from the progress hook.
  {
    Card card;
    bool cancel = false;
    card.cancelAt = &cancel;
    card.cancelAfter = 1;
    FakeNet::holdOpen() = true;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123"});
    assert(run(card, head, "POST", "http://a/token", "", "a=1", &cancel) == DSN_ERR_CANCELLED);
    FakeNet::holdOpen() = false;
    assert(card.files.empty());
  }
  // A server that answers and then sends nothing: progress never runs, so a
  // cancel comes only through poll(). GET and POST stop in that wait, with no
  // file and no .part; without the poll they would sit out the 2 s timeout as
  // DSN_ERR_IO.
  for (const char* method : {"GET", "POST"}) {
    Card card;
    card.timeoutMs = 2000;
    bool cancel = false;
    card.cancelOnPoll = &cancel;
    FakeNet::holdOpen() = true;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n"});
    assert(run(card, head, method, "http://a/x", "", "a=1", &cancel) == DSN_ERR_CANCELLED);
    FakeNet::holdOpen() = false;
    assert(card.polls > 0 && card.seen.empty() && card.files.empty());
  }
  // A POST answer cut short is not saved.
  {
    Card card;
    dessen::ResponseHead head;
    serve({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n01234"});
    assert(run(card, head, "POST", "http://a/token", "", "a=1") == DSN_ERR_IO && card.files.empty());
  }
  puts("test_download: PASS");
  return 0;
}
