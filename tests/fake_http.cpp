#include "fake_http.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <thread>
#include "net/tcp.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
static const sock_t kNoSock = INVALID_SOCKET;
static void closeSock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
static const sock_t kNoSock = -1;
static void closeSock(sock_t s) { ::close(s); }
#endif

struct FakeHttp::Impl {
  Answer answer;
  sock_t ls = kNoSock;
  int port = 0;
  std::atomic<bool> stop{false};
  std::atomic<int> served{0};
  std::thread th;

  static bool readable(sock_t s, int ms) {
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(s, &rs);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select((int)s + 1, &rs, nullptr, nullptr, &tv) > 0;
  }
  void serve(sock_t c) {
    std::string in;
    char buf[4096];
    size_t headEnd = std::string::npos, need = 0;
    for (int idle = 0; idle < 50 && !stop;) {  // (5 s without a byte: give up)
      if (!readable(c, 100)) { idle++; continue; }
      int n = (int)recv(c, buf, sizeof buf, 0);
      if (n <= 0) break;
      idle = 0;
      in.append(buf, (size_t)n);
      if (headEnd == std::string::npos && (headEnd = in.find("\r\n\r\n")) != std::string::npos) {
        std::string head = in.substr(0, headEnd);
        for (char& ch : head) ch = (char)std::tolower((unsigned char)ch);
        size_t cl = head.find("content-length:");
        need = cl == std::string::npos ? 0 : (size_t)std::strtoul(head.c_str() + cl + 15, nullptr, 10);
      }
      if (headEnd != std::string::npos && in.size() >= headEnd + 4 + need) break;
    }
    if (headEnd == std::string::npos) { closeSock(c); return; }
    size_t sp1 = in.find(' '), sp2 = in.find(' ', sp1 + 1);
    std::string path = sp1 == std::string::npos || sp2 == std::string::npos ? "/" : in.substr(sp1 + 1, sp2 - sp1 - 1);
    int status = 200;
    std::string body = answer(path, in.substr(headEnd + 4, need), status);
    std::string out = "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\nContent-Length: " +
                      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    for (size_t at = 0; at < out.size();) {
      int n = (int)send(c, out.data() + at, (int)(out.size() - at), 0);
      if (n <= 0) break;
      at += (size_t)n;
    }
    served++;
    closeSock(c);
  }
};

FakeHttp::FakeHttp(Answer answer) : p_(new Impl) {
  netStartup();
  p_->answer = std::move(answer);
  p_->ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (p_->ls == kNoSock) return;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  socklen_t len = sizeof a;
  if (bind(p_->ls, (sockaddr*)&a, sizeof a) != 0 || listen(p_->ls, 8) != 0 || getsockname(p_->ls, (sockaddr*)&a, &len) != 0) {
    closeSock(p_->ls);
    p_->ls = kNoSock;
    return;
  }
  p_->port = ntohs(a.sin_port);
  Impl* p = p_.get();
  p_->th = std::thread([p] {
    while (!p->stop) {
      if (!Impl::readable(p->ls, 100)) continue;
      sock_t c = accept(p->ls, nullptr, nullptr);
      if (c != kNoSock) p->serve(c);
    }
  });
}

FakeHttp::~FakeHttp() {
  p_->stop = true;
  if (p_->th.joinable()) p_->th.join();
  if (p_->ls != kNoSock) closeSock(p_->ls);
}

int FakeHttp::port() const { return p_->port; }
int FakeHttp::requests() const { return p_->served; }
