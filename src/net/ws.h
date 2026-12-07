#pragma once
#include <atomic>
// A WebSocket client (RFC 6455) over TLS (wss://) or plain TCP (ws://): text messages, pings, closing.
// One thread uses it at a time.
#include <memory>
#include <string>
#include <vector>
#include "net/tcp.h"

struct WsUrl {
  bool tls = true;
  std::string host;
  int port = 443;
  std::string path = "/";
  bool parse(const std::string& url);  // ws://host[:port][/path] or wss://...
};

class WebSocket {
 public:
  bool open(const std::string& url, int timeoutMs);
  bool sendText(const std::string& s);
  bool ping();
  // one whole message: 1 with it in out, 0 none within timeoutMs, -1 the connection closed
  int recv(std::string& out, int timeoutMs);
  void close();
  bool isOpen() const { return s_ && s_->open(); }
  std::string error() const { return err_; }
  void setCancel(const std::atomic<bool>* c) { cancel_ = c; }  // see Stream::setCancel

 private:
  const std::atomic<bool>* cancel_ = nullptr;
  bool sendFrame(uint8_t opcode, const uint8_t* d, size_t n);
  std::unique_ptr<Stream> s_;
  std::vector<uint8_t> rx_;
  std::string partial_;      // a message arriving in pieces
  bool inPartial_ = false;
  std::string err_;
};
