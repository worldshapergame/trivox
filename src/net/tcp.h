#pragma once
// A blocking TCP connection with timeouts (Windows, Linux, Android): just what the signalling client needs.
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <string>

void netStartup();  // sockets ready (Windows needs it once)

// A byte stream to a server: plain TCP here, TLS in net/tls.h.
class Stream {
 public:
  virtual ~Stream() = default;
  virtual bool connect(const std::string& host, int port, int timeoutMs) = 0;
  virtual bool sendAll(const uint8_t* d, size_t n) = 0;
  virtual int recvSome(uint8_t* buf, size_t n, int timeoutMs) = 0;  // > 0 bytes, 0 nothing yet, < 0 closed or failed
  virtual void close() = 0;
  virtual bool open() const = 0;
  virtual std::string error() const { return ""; }  // why connect failed
  // a flag that, once set, makes connect give up within a tenth of a second (its link is being stopped)
  void setCancel(const std::atomic<bool>* c) { cancel_ = c; }

 protected:
  bool cancelled() const { return cancel_ && cancel_->load(); }
  const std::atomic<bool>* cancel_ = nullptr;
};

class TcpConn : public Stream {
 public:
  ~TcpConn() override { close(); }
  bool connect(const std::string& host, int port, int timeoutMs) override;
  bool sendAll(const uint8_t* d, size_t n) override;
  int recvSome(uint8_t* buf, size_t n, int timeoutMs) override;
  void close() override;
  bool open() const override { return fd_ >= 0; }

 private:
  long long fd_ = -1;
};
