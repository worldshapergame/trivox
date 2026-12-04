#pragma once
// A blocking TCP connection with timeouts (Windows, Linux, Android): just what the signalling client needs.
#include <cstdint>
#include <cstddef>
#include <string>

void netStartup();  // sockets ready (Windows needs it once)

class TcpConn {
 public:
  ~TcpConn() { close(); }
  bool connect(const std::string& host, int port, int timeoutMs);
  bool sendAll(const uint8_t* d, size_t n);
  int recvSome(uint8_t* buf, size_t n, int timeoutMs);  // > 0 bytes, 0 nothing yet, < 0 closed or failed
  void close();
  bool open() const { return fd_ >= 0; }

 private:
  long long fd_ = -1;
};
