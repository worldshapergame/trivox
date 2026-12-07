#include "net/tcp.h"
#include <algorithm>
#include <chrono>
#include <mutex>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
typedef int sock_t;
#define CLOSESOCK ::close
#endif

void netStartup() {
#ifdef _WIN32
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
  });
#endif
}

static void setBlocking(sock_t s, bool on) {
#ifdef _WIN32
  u_long nb = on ? 0 : 1;
  ioctlsocket(s, FIONBIO, &nb);
#else
  int fl = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, on ? (fl & ~O_NONBLOCK) : (fl | O_NONBLOCK));
#endif
}

bool TcpConn::connect(const std::string& host, int port, int timeoutMs) {
  netStartup();
  close();
  addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) return false;
  bool ok = false;
  // one deadline for all the addresses, shared so that one that never answers (often IPv6) leaves time for the rest
  auto start = std::chrono::steady_clock::now();
  int count = 0;
  for (addrinfo* a = res; a; a = a->ai_next) count++;
  for (addrinfo* a = res; a && !ok && !cancelled(); a = a->ai_next, count--) {
    sock_t s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
#ifdef _WIN32
    if (s == INVALID_SOCKET) continue;
#else
    if (s < 0) continue;
#endif
    setBlocking(s, false);
    int r = ::connect(s, a->ai_addr, (int)a->ai_addrlen);
    bool pending = false;
#ifdef _WIN32
    pending = r != 0 && WSAGetLastError() == WSAEWOULDBLOCK;
#else
    pending = r != 0 && errno == EINPROGRESS;
#endif
    if (r == 0) ok = true;
    else if (pending) {
      int spent = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
      int left = timeoutMs - spent;
      int budget = count > 1 ? std::min(left, std::max(2000, left / count)) : left;
      auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget);
      // a little at a time, so a stop is noticed
      while (!cancelled()) {
        int ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
        if (ms <= 0) break;
        fd_set wf;
        FD_ZERO(&wf);
        FD_SET(s, &wf);
        int slice = std::min(ms, 100);
        timeval tv{0, slice * 1000};
        int sr = select((int)s + 1, nullptr, &wf, nullptr, &tv);
        if (sr < 0) break;
        if (sr > 0) {
          int err = 0;
          socklen_t len = sizeof(err);
          getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &len);
          ok = err == 0;
          break;
        }
      }
    }
    if (ok) {
      setBlocking(s, true);
      int one = 1;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
      fd_ = (long long)s;
    } else {
      CLOSESOCK(s);
    }
  }
  freeaddrinfo(res);
  return ok;
}

bool TcpConn::sendAll(const uint8_t* d, size_t n) {
  if (fd_ < 0) return false;
  sock_t s = (sock_t)fd_;
  while (n > 0) {
#if defined(_WIN32)
    int k = ::send(s, (const char*)d, (int)n, 0);
#elif defined(MSG_NOSIGNAL)
    ssize_t k = ::send(s, d, n, MSG_NOSIGNAL);
#else
    ssize_t k = ::send(s, d, n, 0);
#endif
    if (k <= 0) return false;
    d += k;
    n -= (size_t)k;
  }
  return true;
}

int TcpConn::recvSome(uint8_t* buf, size_t n, int timeoutMs) {
  if (fd_ < 0) return -1;
  sock_t s = (sock_t)fd_;
  fd_set rf;
  FD_ZERO(&rf);
  FD_SET(s, &rf);
  timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
  int r = select((int)s + 1, &rf, nullptr, nullptr, &tv);
  if (r < 0) return -1;
  if (r == 0) return 0;
#ifdef _WIN32
  int k = ::recv(s, (char*)buf, (int)n, 0);
#else
  ssize_t k = ::recv(s, buf, n, 0);
#endif
  return k > 0 ? (int)k : -1;
}

void TcpConn::close() {
  if (fd_ >= 0) CLOSESOCK((sock_t)fd_);
  fd_ = -1;
}
