#include "net/http.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include "net/tcp.h"

namespace {
double msNow() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}
constexpr size_t kMaxBody = 64u << 20;
}  // namespace

bool httpParseUrl(const std::string& url, std::string& host, int& port, std::string& path) {
  const std::string pre = "http://";
  if (url.size() <= pre.size() || lower(url.substr(0, pre.size())) != pre) return false;
  std::string rest = url.substr(pre.size());
  size_t slash = rest.find('/');
  std::string hp = slash == std::string::npos ? rest : rest.substr(0, slash);
  path = slash == std::string::npos ? "/" : rest.substr(slash);
  port = 80;
  if (!hp.empty() && hp[0] == '[') {  // [::1]:11434
    size_t close = hp.find(']');
    if (close == std::string::npos) return false;
    host = hp.substr(1, close - 1);
    if (close + 1 < hp.size()) {
      if (hp[close + 1] != ':') return false;
      port = std::atoi(hp.c_str() + close + 2);
    }
  } else {
    size_t colon = hp.rfind(':');
    host = colon == std::string::npos ? hp : hp.substr(0, colon);
    if (colon != std::string::npos) port = std::atoi(hp.c_str() + colon + 1);
  }
  return !host.empty() && port > 0 && port < 65536;
}

HttpResponse httpFetch(const HttpRequest& req, const std::atomic<bool>* cancel,
                       const std::function<bool(const char*, size_t)>& onBody) {
  HttpResponse res;
  std::string host, path;
  int port = 0;
  if (!httpParseUrl(req.url, host, port, path)) {
    res.error = "not an http:// address: " + req.url;
    return res;
  }
  netStartup();
  TcpConn c;
  c.setCancel(cancel);
  if (!c.connect(host, port, req.connectTimeoutMs)) {
    res.error = "no answer from " + host + ":" + std::to_string(port) + (c.error().empty() ? "" : " (" + c.error() + ")");
    return res;
  }
  std::string head = req.method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) +
                     "\r\nUser-Agent: Trivox\r\nAccept: */*\r\nConnection: close\r\n";
  if (req.method != "GET" || !req.body.empty())
    head += "Content-Type: " + req.contentType + "\r\nContent-Length: " + std::to_string(req.body.size()) + "\r\n";
  head += "\r\n";
  if (!c.sendAll((const uint8_t*)head.data(), head.size()) ||
      (!req.body.empty() && !c.sendAll((const uint8_t*)req.body.data(), req.body.size()))) {
    res.error = "the request could not be sent";
    return res;
  }

  // the answer: its head, then the body (by Content-Length, chunked, or until the server closes)
  const double deadline = msNow() + req.timeoutMs;
  std::string buf;
  bool headDone = false, chunked = false, stopped = false;
  long long length = -1;
  long long chunkLeft = -1;  // chunked: bytes left of this chunk (-1: its size line comes next; -2: the end)
  std::string pending;       // chunked: bytes not yet worked through
  size_t got = 0;
  auto deliver = [&](const char* d, size_t n) {
    if (!n || stopped) return;
    got += n;
    if (res.body.size() + n <= kMaxBody) res.body.append(d, n);
    if (onBody && !onBody(d, n)) stopped = true;
  };
  auto dechunk = [&]() {
    for (;;) {
      if (chunkLeft == -2) return;
      if (chunkLeft == -1) {
        size_t eol = pending.find("\r\n");
        if (eol == std::string::npos) return;
        std::string line = pending.substr(0, eol);
        pending.erase(0, eol + 2);
        if (line.empty()) continue;  // (the CRLF after a chunk's data)
        chunkLeft = std::strtoll(line.c_str(), nullptr, 16);
        if (chunkLeft == 0) {
          chunkLeft = -2;
          return;
        }
      }
      size_t take = std::min<size_t>((size_t)chunkLeft, pending.size());
      if (!take) return;
      deliver(pending.data(), take);
      pending.erase(0, take);
      chunkLeft -= (long long)take;
      if (chunkLeft == 0) chunkLeft = -1;
    }
  };
  uint8_t tmp[16384];
  for (;;) {
    if (cancel && cancel->load()) {
      res.error = "stopped";
      return res;
    }
    if (stopped || (headDone && chunked && chunkLeft == -2) || (headDone && !chunked && length >= 0 && (long long)got >= length))
      break;
    if (msNow() > deadline) {
      res.error = "no full answer within " + std::to_string(req.timeoutMs / 1000) + " s";
      return res;
    }
    int n = c.recvSome(tmp, sizeof tmp, 100);
    if (n == 0) continue;
    if (n < 0) {
      if (!headDone) {
        res.error = "the server closed the connection without an answer";
        return res;
      }
      if (chunked && chunkLeft != -2) res.error = "the answer was cut off";
      break;  // (closed: the end of a body with no length)
    }
    if (!headDone) {
      buf.append((const char*)tmp, (size_t)n);
      size_t end = buf.find("\r\n\r\n");
      if (end == std::string::npos) {
        if (buf.size() > 65536) {
          res.error = "the answer's head is too long";
          return res;
        }
        continue;
      }
      headDone = true;
      std::string h = buf.substr(0, end);
      std::string rest = buf.substr(end + 4);
      buf.clear();
      size_t sp = h.find(' ');
      res.status = sp == std::string::npos ? 0 : std::atoi(h.c_str() + sp + 1);
      size_t at = h.find("\r\n");
      while (at != std::string::npos) {
        size_t next = h.find("\r\n", at + 2);
        std::string line = h.substr(at + 2, next == std::string::npos ? std::string::npos : next - at - 2);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
          std::string k = lower(line.substr(0, colon)), v = line.substr(colon + 1);
          while (!v.empty() && v[0] == ' ') v.erase(0, 1);
          if (k == "content-length") length = std::atoll(v.c_str());
          if (k == "transfer-encoding" && lower(v).find("chunked") != std::string::npos) chunked = true;
        }
        at = next;
      }
      if (chunked) {
        pending = rest;
        dechunk();
      } else {
        deliver(rest.data(), rest.size());
      }
      continue;
    }
    if (chunked) {
      pending.append((const char*)tmp, (size_t)n);
      dechunk();
    } else {
      deliver((const char*)tmp, (size_t)n);
    }
  }
  if (!headDone) res.error = "no answer";
  return res;
}
