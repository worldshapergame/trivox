#pragma once
// TLS over TcpConn (Mbed TLS): the server's certificate must chain to a root the system trusts and name the host.
// The roots come from the system: Android's certificate store (the updatable one on Android 14+), Windows' root
// store (and, when a root is not in it yet, Windows' own check, which fetches it), or the usual bundle on Linux.
// SSL_CERT_FILE names a PEM file to trust instead (tests: a local relay with its own certificate authority).
#include <memory>
#include <string>
#include "net/tcp.h"

class TlsConn : public Stream {
 public:
  TlsConn();
  ~TlsConn() override;
  bool connect(const std::string& host, int port, int timeoutMs) override;
  bool sendAll(const uint8_t* d, size_t n) override;
  int recvSome(uint8_t* buf, size_t n, int timeoutMs) override;
  void close() override;
  bool open() const override;
  std::string error() const override { return err_; }

  struct Impl;

 private:
  std::unique_ptr<Impl> p_;
  std::string err_;
};

// how many trusted roots were found (loads them on first use); diagnostics and tests
int tlsTrustedRoots();
