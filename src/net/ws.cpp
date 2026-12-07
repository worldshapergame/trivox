#include "net/ws.h"
#include <cstring>
#include <mbedtls/sha1.h>
#include "core/util.h"
#include "net/crypto.h"
#include "net/tls.h"

namespace {
constexpr size_t kMaxMessage = 1 << 20;
constexpr size_t kMaxHeaders = 16384;
}  // namespace

bool WsUrl::parse(const std::string& url) {
  std::string rest;
  if (url.rfind("wss://", 0) == 0) { tls = true; port = 443; rest = url.substr(6); }
  else if (url.rfind("ws://", 0) == 0) { tls = false; port = 80; rest = url.substr(5); }
  else return false;
  size_t slash = rest.find('/');
  std::string hostPort = rest.substr(0, slash);
  path = slash == std::string::npos ? "/" : rest.substr(slash);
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
  return !host.empty() && port > 0 && port < 65536;
}

bool WebSocket::open(const std::string& url, int timeoutMs) {
  close();
  err_.clear();
  WsUrl u;
  if (!u.parse(url)) { err_ = "bad address"; return false; }
  if (u.tls) s_ = std::make_unique<TlsConn>();
  else s_ = std::make_unique<TcpConn>();
  s_->setCancel(cancel_);
  double t0 = nowSeconds();
  if (!s_->connect(u.host, u.port, timeoutMs)) {
    err_ = s_->error().empty() ? "can't connect" : s_->error();
    s_.reset();
    return false;
  }
  uint8_t nonce[16];
  randomBytes(nonce, sizeof(nonce));
  std::string key = base64Encode(std::vector<uint8_t>(nonce, nonce + 16));
  bool defaultPort = u.port == (u.tls ? 443 : 80);
  std::string hostHeader = u.host.find(':') != std::string::npos ? "[" + u.host + "]" : u.host;
  if (!defaultPort) hostHeader += ":" + std::to_string(u.port);
  std::string req = "GET " + u.path + " HTTP/1.1\r\nHost: " + hostHeader +
                    "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
                    "\r\nSec-WebSocket-Version: 13\r\nUser-Agent: " TRIVOX_NAME "/" TRIVOX_VERSION "\r\n\r\n";
  if (!s_->sendAll((const uint8_t*)req.data(), req.size())) { err_ = "can't send"; close(); return false; }
  // the reply's headers; anything after them is already WebSocket data
  std::string head;
  rx_.clear();
  while (true) {
    size_t end = head.find("\r\n\r\n");
    if (end != std::string::npos) {
      rx_.assign(head.begin() + (long)end + 4, head.end());
      head.resize(end + 2);
      break;
    }
    if (head.size() > kMaxHeaders) { err_ = "bad reply"; close(); return false; }
    int left = timeoutMs - (int)((nowSeconds() - t0) * 1000);
    if (left <= 0) { err_ = "no reply"; close(); return false; }
    if (cancel_ && cancel_->load()) { err_ = "stopped"; close(); return false; }
    uint8_t buf[4096];
    int k = s_->recvSome(buf, sizeof(buf), std::min(left, 200));
    if (k < 0) { err_ = "closed during the handshake"; close(); return false; }
    head.append((const char*)buf, (size_t)k);
  }
  // HTTP/1.1 101, and the accept value for our key
  if (head.compare(0, 9, "HTTP/1.1 ") != 0 || head.compare(9, 3, "101") != 0) {
    err_ = "refused: " + head.substr(0, head.find('\r'));
    close();
    return false;
  }
  std::string want;
  {
    std::string k2 = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t h[20];
    mbedtls_sha1((const unsigned char*)k2.data(), k2.size(), h);
    want = base64Encode(std::vector<uint8_t>(h, h + 20));
  }
  bool accepted = false;
  for (auto& line : strSplit(head, '\n')) {
    size_t c = line.find(':');
    if (c == std::string::npos) continue;
    if (strLower(strTrim(line.substr(0, c))) == "sec-websocket-accept" && strTrim(line.substr(c + 1)) == want)
      accepted = true;
  }
  if (!accepted) { err_ = "not a WebSocket server"; close(); return false; }
  partial_.clear();
  inPartial_ = false;
  return true;
}

namespace {
std::vector<uint8_t> frame(uint8_t opcode, const uint8_t* d, size_t n) {
  std::vector<uint8_t> f;
  f.reserve(n + 14);
  f.push_back(0x80 | opcode);  // one whole frame
  if (n < 126) f.push_back(0x80 | (uint8_t)n);
  else if (n < 65536) { f.push_back(0x80 | 126); f.push_back((uint8_t)(n >> 8)); f.push_back((uint8_t)n); }
  else {
    f.push_back(0x80 | 127);
    for (int i = 7; i >= 0; i--) f.push_back((uint8_t)((uint64_t)n >> (i * 8)));
  }
  uint8_t mask[4];  // a client masks everything it sends
  randomBytes(mask, 4);
  f.insert(f.end(), mask, mask + 4);
  for (size_t i = 0; i < n; i++) f.push_back(d[i] ^ mask[i & 3]);
  return f;
}
}  // namespace

bool WebSocket::sendFrame(uint8_t opcode, const uint8_t* d, size_t n) {
  if (!isOpen()) return false;
  auto f = frame(opcode, d, n);
  if (!s_->sendAll(f.data(), f.size())) { err_ = "send failed"; close(); return false; }
  return true;
}

bool WebSocket::sendText(const std::string& s) { return sendFrame(1, (const uint8_t*)s.data(), s.size()); }
bool WebSocket::ping() { return sendFrame(9, nullptr, 0); }

int WebSocket::recv(std::string& out, int timeoutMs) {
  double t0 = nowSeconds();
  while (true) {
    // whole frames already here
    while (rx_.size() >= 2) {
      uint8_t op = rx_[0] & 0x0F;
      bool fin = rx_[0] & 0x80;
      bool masked = rx_[1] & 0x80;
      uint64_t len = rx_[1] & 0x7F;
      size_t at = 2;
      if (len == 126) {
        if (rx_.size() < 4) break;
        len = (uint64_t)rx_[2] << 8 | rx_[3];
        at = 4;
      } else if (len == 127) {
        if (rx_.size() < 10) break;
        len = 0;
        for (int i = 0; i < 8; i++) len = len << 8 | rx_[2 + (size_t)i];
        at = 10;
      }
      if (len > kMaxMessage) { err_ = "message too big"; close(); return -1; }
      uint8_t mask[4] = {0, 0, 0, 0};
      if (masked) {
        if (rx_.size() < at + 4) break;
        memcpy(mask, rx_.data() + at, 4);
        at += 4;
      }
      if (rx_.size() < at + len) break;
      std::string payload((const char*)rx_.data() + at, (size_t)len);
      if (masked)
        for (size_t i = 0; i < payload.size(); i++) payload[i] = (char)(payload[i] ^ mask[i & 3]);
      rx_.erase(rx_.begin(), rx_.begin() + (long)(at + len));
      if (op == 8) {  // close: answered (in close), and that is the end
        err_ = "closed by the server";
        if (payload.size() > 2) err_ += ": " + payload.substr(2);
        close();
        return -1;
      }
      if (op == 9) { sendFrame(10, (const uint8_t*)payload.data(), payload.size()); continue; }  // ping
      if (op == 10) continue;                                                                     // pong
      if (op == 1 || op == 2) {
        if (fin) { out = std::move(payload); return 1; }
        partial_ = std::move(payload);
        inPartial_ = true;
      } else if (op == 0 && inPartial_) {
        partial_ += payload;
        if (partial_.size() > kMaxMessage) { err_ = "message too big"; close(); return -1; }
        if (fin) {
          inPartial_ = false;
          out = std::move(partial_);
          partial_.clear();
          return 1;
        }
      }
    }
    if (!isOpen()) return -1;
    int left = timeoutMs - (int)((nowSeconds() - t0) * 1000);
    uint8_t buf[8192];
    int k = s_->recvSome(buf, sizeof(buf), std::max(0, left));
    if (k < 0) { err_ = "connection lost"; close(); return -1; }
    if (k == 0) {
      if (left <= 0) return 0;
      continue;
    }
    rx_.insert(rx_.end(), buf, buf + k);
  }
}

void WebSocket::close() {
  std::unique_ptr<Stream> s = std::move(s_);
  if (s && s->open()) {
    uint8_t normal[2] = {0x03, 0xE8};  // 1000: done
    auto f = frame(8, normal, 2);
    s->sendAll(f.data(), f.size());
  }
  if (s) s->close();
  rx_.clear();
}
