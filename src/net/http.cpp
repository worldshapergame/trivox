#include "net/http.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <vector>
#include "core/util.h"
#include "net/tls.h"

bool HttpUrl::parse(const std::string& url) {
  std::string rest;
  if (url.rfind("https://", 0) == 0) { tls = true; port = 443; rest = url.substr(8); }
  else if (url.rfind("http://", 0) == 0) { tls = false; port = 80; rest = url.substr(7); }
  else return false;
  size_t hash = rest.find('#');
  if (hash != std::string::npos) rest.resize(hash);
  size_t slash = rest.find_first_of("/?");
  std::string hostPort = rest.substr(0, slash);
  path = slash == std::string::npos ? "/" : rest.substr(slash);
  if (path[0] == '?') path = "/" + path;
  if (!hostPort.empty() && hostPort[0] == '[') {  // [IPv6]:port
    size_t close = hostPort.find(']');
    if (close == std::string::npos) return false;
    host = hostPort.substr(1, close - 1);
    if (close + 1 < hostPort.size()) {
      if (hostPort[close + 1] != ':') return false;
      port = atoi(hostPort.c_str() + close + 2);
    }
  } else {
    size_t colon = hostPort.find(':');
    host = hostPort.substr(0, colon);
    if (colon != std::string::npos) port = atoi(hostPort.c_str() + colon + 1);
  }
  for (char c : host + path)
    if ((unsigned char)c <= ' ' || c == 0x7f) return false;  // (nothing that would break the request line)
  return !host.empty() && port > 0 && port < 65536;
}

std::string httpResolve(const std::string& base, const std::string& loc) {
  if (loc.rfind("https://", 0) == 0 || loc.rfind("http://", 0) == 0) return loc;
  size_t scheme = base.find("://");
  if (scheme == std::string::npos) return loc;
  if (loc.rfind("//", 0) == 0) return base.substr(0, scheme + 1) + loc;
  size_t pathAt = base.find_first_of("/?#", scheme + 3);
  std::string origin = base.substr(0, pathAt);
  if (!loc.empty() && loc[0] == '/') return origin + loc;
  // relative to the folder of the base's path
  std::string path = pathAt == std::string::npos ? "/" : base.substr(pathAt);
  path = path.substr(0, path.find_first_of("?#"));
  if (path.empty() || path[0] != '/') path = "/" + path;
  return origin + path.substr(0, path.rfind('/') + 1) + loc;
}

namespace {
// buffered reading of one reply
struct Reader {
  Stream& s;
  const HttpGet& g;
  std::string& err;
  std::vector<uint8_t> buf;
  size_t pos = 0;
  bool closed = false;

  Reader(Stream& st, const HttpGet& gg, std::string& e) : s(st), g(gg), err(e) {}
  size_t avail() const { return buf.size() - pos; }
  // more bytes; false when the connection closed (closed set, err empty), was stopped or went quiet too long
  bool fill() {
    if (pos == buf.size()) { buf.clear(); pos = 0; }
    else if (pos > (1 << 16)) { buf.erase(buf.begin(), buf.begin() + (long)pos); pos = 0; }
    double deadline = nowSeconds() + g.timeoutMs / 1000.0;
    uint8_t tmp[16384];
    while (true) {
      if (g.cancel && g.cancel->load()) { err = "stopped"; return false; }
      int k = s.recvSome(tmp, sizeof(tmp), 200);
      if (k > 0) { buf.insert(buf.end(), tmp, tmp + k); return true; }
      if (k < 0) { closed = true; return false; }
      if (nowSeconds() > deadline) { err = "the server stopped answering"; return false; }
    }
  }
  // one line, without its CRLF
  bool line(std::string& out, size_t maxLen) {
    size_t from = pos;
    while (true) {
      for (size_t i = from; i + 1 < buf.size(); i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n') {
          out.assign((const char*)buf.data() + pos, i - pos);
          pos = i + 2;
          return true;
        }
      if (avail() > maxLen) { err = "a bad reply"; return false; }
      from = buf.size() > pos ? buf.size() - 1 : pos;
      size_t before = pos;
      if (!fill()) { if (err.empty()) err = "the connection closed early"; return false; }
      from -= std::min(from, before - pos);  // (fill may have moved the buffer down)
    }
  }
};
}  // namespace

bool HttpGet::fetchTo(const std::string& startUrl, const std::function<bool(const uint8_t*, size_t)>& sink) {
  status = 0;
  error.clear();
  errorBody.clear();
  replyHeaders.clear();
  tooBig = false;
  for (auto& h : headers)
    for (char c : h.first + h.second)
      if (c == '\r' || c == '\n' || c == 0) { error = "a bad request header"; return false; }
  std::string url = startUrl;
  HttpUrl first;
  if (!first.parse(url)) { error = "a bad address: " + url; return false; }
  for (int hop = 0;; hop++) {
    finalUrl = url;
    HttpUrl u;
    if (!u.parse(url)) { error = "a bad address: " + url; return false; }
    bool sameOrigin = u.tls == first.tls && strLower(u.host) == strLower(first.host) && u.port == first.port;
    std::unique_ptr<Stream> s;
    if (u.tls) s = std::make_unique<TlsConn>();
    else s = std::make_unique<TcpConn>();
    s->setCancel(cancel);
    if (!s->connect(u.host, u.port, timeoutMs)) {
      std::string why = s->error();
      error = "can't connect to " + u.host + (why.empty() || why == "can't connect" ? "" : ": " + why);
      return false;
    }
    bool defaultPort = u.port == (u.tls ? 443 : 80);
    std::string hostHeader = u.host.find(':') != std::string::npos ? "[" + u.host + "]" : u.host;
    if (!defaultPort) hostHeader += ":" + std::to_string(u.port);
    std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + hostHeader + "\r\nUser-Agent: " TRIVOX_NAME "/" TRIVOX_VERSION
                      "\r\nAccept: " + accept + "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
    if (sameOrigin)
      for (auto& h : headers) req += h.first + ": " + h.second + "\r\n";
    req += "\r\n";
    if (!s->sendAll((const uint8_t*)req.data(), req.size())) { error = "can't send to " + u.host; return false; }

    Reader r(*s, *this, error);
    std::string line;
    if (!r.line(line, 8192)) { error = u.host + ": " + error; return false; }
    // "HTTP/1.1 200 OK"
    if (line.compare(0, 5, "HTTP/") != 0 || line.size() < 12) { error = u.host + " sent a bad reply"; return false; }
    status = atoi(line.c_str() + line.find(' ') + 1);
    std::string location, encoding;
    long long length = -1;
    size_t headerBytes = 0;
    replyHeaders.clear();
    while (true) {
      if (!r.line(line, 16384)) { error = u.host + ": " + error; return false; }
      if (line.empty()) break;
      headerBytes += line.size();
      if (headerBytes > 65536) { error = u.host + " sent too many headers"; return false; }
      size_t c = line.find(':');
      if (c == std::string::npos) continue;
      std::string name = strLower(strTrim(line.substr(0, c))), value = strTrim(line.substr(c + 1));
      replyHeaders.emplace_back(name, value);
      if (name == "location") location = value;
      else if (name == "transfer-encoding") encoding = strLower(value);
      else if (name == "content-length") length = atoll(value.c_str());
    }
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      if (location.empty()) { error = u.host + " redirected nowhere"; return false; }
      if (hop >= maxRedirects) { error = "too many redirects"; return false; }
      url = httpResolve(url, location);
      continue;
    }
    if (status != 200) {
      error = status == 404 ? "not found" : strFormat("the server answered %d", status);
      // (the start of what it said, when that comes with a length: GitHub explains its refusals)
      if (length > 0 && encoding.empty()) {
        size_t want = (size_t)std::min<long long>(length, 4096);
        while (r.avail() < want && r.fill()) {}
        errorBody.assign((const char*)r.buf.data() + r.pos, std::min(want, r.avail()));
      }
      return false;
    }
    if (length >= 0 && (uint64_t)length > maxBytes) { error = "the download is too big"; tooBig = true; return false; }

    // the body
    uint64_t got = 0, total = length > 0 ? (uint64_t)length : 0;
    auto give = [&](const uint8_t* d, size_t n) {
      if (n == 0) return true;
      got += n;
      if (got > maxBytes) { error = "the download is too big"; tooBig = true; return false; }
      if (!sink(d, n)) { if (error.empty()) error = "could not keep the download"; return false; }
      if (progress) progress(got, total);
      return true;
    };
    if (encoding.find("chunked") != std::string::npos) {
      while (true) {
        if (!r.line(line, 1024)) { error = "the download was cut short (" + error + ")"; return false; }
        char* end = nullptr;
        unsigned long long n = strtoull(line.c_str(), &end, 16);
        if (end == line.c_str()) { error = u.host + " sent a bad reply"; return false; }
        if (n == 0) break;
        while (n > 0) {
          if (r.avail() == 0 && !r.fill()) { error = "the download was cut short" + (error.empty() ? "" : " (" + error + ")"); return false; }
          size_t take = (size_t)std::min<unsigned long long>(n, r.avail());
          if (!give(r.buf.data() + r.pos, take)) return false;
          r.pos += take;
          n -= take;
        }
        if (!r.line(line, 16) || !line.empty()) { error = "the download was cut short"; return false; }
      }
      // (trailers, if any, are not needed)
    } else if (length >= 0) {
      while (got < (uint64_t)length) {
        if (r.avail() == 0 && !r.fill()) { error = "the download was cut short" + (error.empty() ? "" : " (" + error + ")"); return false; }
        size_t take = (size_t)std::min<uint64_t>((uint64_t)length - got, r.avail());
        if (!give(r.buf.data() + r.pos, take)) return false;
        r.pos += take;
      }
    } else {
      // no length given: the body ends when the server closes the connection
      while (true) {
        if (r.avail() > 0) {
          size_t take = r.avail();
          if (!give(r.buf.data() + r.pos, take)) return false;
          r.pos += take;
        }
        if (!r.fill()) {
          if (r.closed) break;
          return false;
        }
      }
    }
    return true;
  }
}

std::string HttpGet::replyHeader(const std::string& lowerName) const {
  for (auto& h : replyHeaders)
    if (h.first == lowerName) return h.second;
  return "";
}

bool HttpGet::fetch(const std::string& url, std::string& body) {
  body.clear();
  return fetchTo(url, [&](const uint8_t* d, size_t n) {
    body.append((const char*)d, n);
    return true;
  });
}

bool HttpGet::fetchToFile(const std::string& url, const std::string& path) {
  std::string part = path + ".part";
  SDL_IOStream* io = SDL_IOFromFile(part.c_str(), "wb");
  if (!io) { error = "can't write " + part; return false; }
  bool ok = fetchTo(url, [&](const uint8_t* d, size_t n) {
    if (SDL_WriteIO(io, d, n) == n) return true;
    error = "can't write the download (is the storage full?)";
    return false;
  });
  ok = SDL_CloseIO(io) && ok;
  if (ok && !renameFile(part, path)) { error = "can't write " + path; ok = false; }
  if (!ok) removeFile(part);
  return ok;
}
