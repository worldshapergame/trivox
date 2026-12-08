#pragma once
// A small HTTP/1.1 client for downloads: GET over TLS (https://, certificates checked as in net/tls.h) or plain TCP
// (http://), following redirects (GitHub sends release downloads on to another host), with Content-Length or
// chunked bodies, a size limit, progress and a stop flag. Blocking: run it on a thread of its own.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct HttpUrl {
  bool tls = true;
  std::string host;
  int port = 443;
  std::string path = "/";  // with the query
  bool parse(const std::string& url);  // http(s)://host[:port][/path][?query]
};

// where a redirect's Location leads from the address that sent it (absolute, //host/..., /path or relative)
std::string httpResolve(const std::string& base, const std::string& location);

struct HttpGet {
  int timeoutMs = 20000;           // to connect, and the longest wait for more of the reply
  uint64_t maxBytes = 256ull << 20;  // a longer body is refused
  int maxRedirects = 8;
  const std::atomic<bool>* cancel = nullptr;
  std::function<void(uint64_t got, uint64_t total)> progress;  // total is 0 when the server does not say
  std::string accept = "*/*";
  // more request headers (such as Authorization), sent only to the first address's host and port: a redirect
  // elsewhere (GitHub sends downloads on to another host) goes without them, so a token stays with its server
  std::vector<std::pair<std::string, std::string>> headers;

  // after a request
  int status = 0;           // the last reply's HTTP status (0: no reply)
  std::string error;        // why it failed, in words; empty when it worked
  std::string finalUrl;     // where the body came from, after redirects
  bool tooBig = false;      // it failed because the body was longer than maxBytes
  std::vector<std::pair<std::string, std::string>> replyHeaders;  // the last reply's (names in lowercase)
  std::string replyHeader(const std::string& lowerName) const;     // (empty when it had none)
  std::string errorBody;    // the start of a reply that was not 200 (for its message), at most 4 KB

  // The body of a 200 reply: into memory, or written to a file (path + ".part" until it is complete, so a file
  // that exists is always whole). Any other status, a broken connection or a cut-short body fails.
  bool fetch(const std::string& url, std::string& body);
  bool fetchToFile(const std::string& url, const std::string& path);
  // the general form: every piece of the body goes to sink (false from it stops the download)
  bool fetchTo(const std::string& url, const std::function<bool(const uint8_t*, size_t)>& sink);
};
