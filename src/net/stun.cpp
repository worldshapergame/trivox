#include "net/stun.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include "core/util.h"
#include "net/crypto.h"
#include "net/tcp.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#define BADSOCK INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define CLOSESOCK ::close
#define BADSOCK (-1)
#endif

std::string ipv6Text(const uint8_t a[16]) {
  // RFC 5952: the longest run of two or more zero groups becomes "::"
  char b[8];
  int g[8], best = -1, bestLen = 1;
  for (int i = 0; i < 8; i++) g[i] = a[2 * i] << 8 | a[2 * i + 1];
  for (int i = 0; i < 8;) {
    int j = i;
    while (j < 8 && g[j] == 0) j++;
    if (j - i > bestLen) { best = i; bestLen = j - i; }
    i = j > i ? j : i + 1;
  }
  std::string r;
  for (int i = 0; i < 8; i++) {
    if (i == best) { r += "::"; i += bestLen - 1; continue; }
    snprintf(b, sizeof(b), "%s%x", r.empty() || r.back() == ':' ? "" : ":", g[i]);
    r += b;
  }
  return r;
}

static std::string ipString(const sockaddr* sa, bool withPort) {
  char b[80];
  if (sa->sa_family == AF_INET) {
    auto* s = (const sockaddr_in*)sa;
    const uint8_t* a = (const uint8_t*)&s->sin_addr;
    snprintf(b, sizeof(b), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    std::string r = b;
    return withPort ? r + ":" + std::to_string(ntohs(s->sin_port)) : r;
  }
  if (sa->sa_family == AF_INET6) {
    auto* s = (const sockaddr_in6*)sa;
    std::string r = ipv6Text((const uint8_t*)&s->sin6_addr);
    return withPort ? "[" + r + "]:" + std::to_string(ntohs(s->sin6_port)) : r;
  }
  return "";
}

namespace {
const uint8_t kCookie[4] = {0x21, 0x12, 0xA4, 0x42};


struct Target {
  std::string name;  // host:port
  int family;
  sockaddr_storage addr;
  socklen_t len;
  uint8_t txid[12];
  std::string mapped;
  double lastSent = -1, answeredAt = 0;
};
}  // namespace

const char* natName(NatReport::Mapping m) {
  switch (m) {
    case NatReport::Open: return "open";
    case NatReport::Moderate: return "moderate";
    case NatReport::Strict: return "strict";
    default: return "unknown";
  }
}

std::vector<StunServer> stunServers() {
  const char* env = getenv("TRIVOX_STUN");
  std::vector<StunServer> r;
  if (env && *env) {
    if (std::string(env) == "none") return r;
    for (auto e : strSplit(env, ',')) {
      e = strTrim(e);
      if (e.empty()) continue;
      size_t c = e.rfind(':');
      if (e[0] == '[') {  // [IPv6]:port
        size_t close = e.find(']');
        std::string h = e.substr(1, close - 1);
        int p = close + 1 < e.size() && e[close + 1] == ':' ? atoi(e.c_str() + close + 2) : 3478;
        r.push_back({h, p});
      } else if (c == std::string::npos || e.find(':') != c) {
        r.push_back({e, 3478});
      } else {
        r.push_back({e.substr(0, c), atoi(e.c_str() + c + 1)});
      }
    }
    return r;
  }
  // free public servers; two companies' at least, so the mapping can be compared between different addresses
  return {{"stun.l.google.com", 19302}, {"stun.cloudflare.com", 3478}, {"stun1.l.google.com", 19302},
          {"global.stun.twilio.com", 3478}, {"stun.nextcloud.com", 443}};
}

std::vector<uint8_t> stunRequest(const uint8_t txid[12]) {
  std::vector<uint8_t> m(20, 0);
  m[1] = 0x01;  // binding request, no attributes
  memcpy(&m[4], kCookie, 4);
  memcpy(&m[8], txid, 12);
  return m;
}

std::string stunMappedAddress(const uint8_t* d, size_t n, const uint8_t txid[12]) {
  if (n < 20 || d[0] != 0x01 || d[1] != 0x01) return "";  // binding success
  size_t len = (size_t)d[2] << 8 | d[3];
  if (20 + len > n || memcmp(d + 4, kCookie, 4) != 0 || memcmp(d + 8, txid, 12) != 0) return "";
  std::string plain, xored;
  size_t at = 20, end = 20 + len;
  while (at + 4 <= end) {
    unsigned type = (unsigned)d[at] << 8 | d[at + 1], alen = (unsigned)d[at + 2] << 8 | d[at + 3];
    const uint8_t* v = d + at + 4;
    if (at + 4 + alen > end) break;
    bool x = type == 0x0020;  // XOR-MAPPED-ADDRESS (MAPPED-ADDRESS is 0x0001)
    if ((x || type == 0x0001) && alen >= 8) {
      int port = (v[2] << 8 | v[3]) ^ (x ? 0x2112 : 0);
      sockaddr_storage ss;
      memset(&ss, 0, sizeof(ss));
      if (v[1] == 1) {
        auto* s = (sockaddr_in*)&ss;
        s->sin_family = AF_INET;
        s->sin_port = htons((uint16_t)port);
        uint8_t* a = (uint8_t*)&s->sin_addr;
        for (int i = 0; i < 4; i++) a[i] = v[4 + i] ^ (x ? kCookie[i] : 0);
      } else if (v[1] == 2 && alen >= 20) {
        auto* s = (sockaddr_in6*)&ss;
        s->sin6_family = AF_INET6;
        s->sin6_port = htons((uint16_t)port);
        uint8_t* a = (uint8_t*)&s->sin6_addr;
        for (int i = 0; i < 16; i++) a[i] = v[4 + i] ^ (x ? (i < 4 ? kCookie[i] : txid[i - 4]) : 0);
      } else {
        at += 4 + ((alen + 3) & ~3u);
        continue;
      }
      (x ? xored : plain) = ipString((const sockaddr*)&ss, true);
    }
    at += 4 + ((alen + 3) & ~3u);
  }
  return !xored.empty() ? xored : plain;
}

NatReport probeNat(int timeoutMs) {
  netStartup();
  NatReport r;
  auto servers = stunServers();
  if (servers.empty()) return r;
  std::vector<Target> targets;
  sock_t socks[2] = {BADSOCK, BADSOCK};
  const int fams[2] = {AF_INET, AF_INET6};
  for (int f = 0; f < 2; f++) {
    socks[f] = socket(fams[f], SOCK_DGRAM, IPPROTO_UDP);
    if (socks[f] == BADSOCK) continue;
    if (fams[f] == AF_INET6) {
      int one = 1;
      setsockopt(socks[f], IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&one, sizeof(one));
    }
    for (auto& s : servers) {
      addrinfo hints, *res = nullptr;
      memset(&hints, 0, sizeof(hints));
      hints.ai_family = fams[f];
      hints.ai_socktype = SOCK_DGRAM;
      std::string ps = std::to_string(s.port);
      if (getaddrinfo(s.host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) continue;
      Target t;
      t.name = s.host + ":" + ps;
      t.family = fams[f];
      memcpy(&t.addr, res->ai_addr, res->ai_addrlen);
      t.len = (socklen_t)res->ai_addrlen;
      randomBytes(t.txid, 12);
      targets.push_back(t);
      freeaddrinfo(res);
    }
  }
  for (auto& t : targets) r.asked += t.family == AF_INET;
  double t0 = nowSeconds();
  while (true) {
    double now = nowSeconds();
    if (now - t0 > timeoutMs / 1000.0) break;
    bool all4 = true, any6 = false, has6 = false;
    for (auto& t : targets) {
      if (t.family == AF_INET && t.mapped.empty()) all4 = false;
      if (t.family == AF_INET6) { has6 = true; any6 |= !t.mapped.empty(); }
    }
    if (all4 && (any6 || !has6 || now - t0 > 1.5)) break;
    for (auto& t : targets) {  // ask (again: UDP may lose it) every half second
      if (!t.mapped.empty() || now - t.lastSent < 0.5) continue;
      auto req = stunRequest(t.txid);
      sock_t s = socks[t.family == AF_INET6 ? 1 : 0];
      sendto(s, (const char*)req.data(), (int)req.size(), 0, (const sockaddr*)&t.addr, t.len);
      t.lastSent = now;
    }
    fd_set rf;
    FD_ZERO(&rf);
    sock_t mx = 0;
    for (sock_t s : socks)
      if (s != BADSOCK) { FD_SET(s, &rf); mx = std::max(mx, s); }
    timeval tv{0, 100000};
    if (select((int)mx + 1, &rf, nullptr, nullptr, &tv) <= 0) continue;
    for (sock_t s : socks) {
      if (s == BADSOCK || !FD_ISSET(s, &rf)) continue;
      uint8_t buf[1500];
      int k = (int)recv(s, (char*)buf, sizeof(buf), 0);
      if (k <= 0) continue;
      for (auto& t : targets) {
        if (!t.mapped.empty()) continue;
        std::string m = stunMappedAddress(buf, (size_t)k, t.txid);
        if (!m.empty()) { t.mapped = m; t.answeredAt = nowSeconds(); }
      }
    }
  }
  // what the answers say
  std::map<std::string, std::string> seen;  // server address -> our mapped address (IPv4)
  double first = 1e30;
  for (auto& t : targets) {
    if (t.mapped.empty()) continue;
    if (t.family == AF_INET6) { r.ipv6 = true; continue; }
    r.answered++;
    r.udp = true;
    seen[ipString((const sockaddr*)&t.addr, false)] = t.mapped;
    if (t.answeredAt < first) {
      first = t.answeredAt;
      r.stunServer = t.name;
      r.publicAddress = t.mapped;
    }
  }
  if (r.udp) {
    // our own address towards the internet: the same as the outside one means no NAT at all
    std::string local;
    for (auto& t : targets) {
      if (t.family != AF_INET || t.mapped.empty()) continue;
      sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      if (s == BADSOCK) break;
      sockaddr_storage me;
      socklen_t ml = sizeof(me);
      if (connect(s, (const sockaddr*)&t.addr, t.len) == 0 && getsockname(s, (sockaddr*)&me, &ml) == 0)
        local = ipString((const sockaddr*)&me, false);
      CLOSESOCK(s);
      break;
    }
    std::string pubIp = r.publicAddress.substr(0, r.publicAddress.rfind(':'));
    bool same = true;
    for (auto& kv : seen) same = same && kv.second == r.publicAddress;
    if (!local.empty() && local == pubIp) r.mapping = NatReport::Open;
    else if (seen.size() >= 2) r.mapping = same ? NatReport::Moderate : NatReport::Strict;
  }
  for (sock_t s : socks)
    if (s != BADSOCK) CLOSESOCK(s);
  return r;
}

// ------------------------------------------------------------------ the shared probe
namespace {
struct Probe {
  std::mutex mu;
  std::thread th;
  bool running = false, done = false;
  double endedAt = -1e9;
  NatReport report;
  ~Probe() {
    if (th.joinable()) th.join();
  }
};
Probe& probe() {
  static Probe p;
  return p;
}
}  // namespace

void natProbeStart() {
  Probe& p = probe();
  std::lock_guard<std::mutex> l(p.mu);
  if (p.running || (p.done && nowSeconds() - p.endedAt < 300)) return;
  if (p.th.joinable()) p.th.join();
  p.running = true;
  p.th = std::thread([&p] {
    NatReport r = probeNat(3000);
    std::lock_guard<std::mutex> l2(p.mu);
    p.report = r;
    p.running = false;
    p.done = true;
    p.endedAt = nowSeconds();
    logInfo("[net] network: UDP %s, mapping %s, IPv6 %s%s%s", r.udp ? "works" : "blocked", natName(r.mapping),
            r.ipv6 ? "works" : "no", r.stunServer.empty() ? "" : ", STUN via ", r.stunServer.c_str());
  });
}

bool natProbeReady(NatReport* out) {
  Probe& p = probe();
  std::lock_guard<std::mutex> l(p.mu);
  if (!p.done) return false;  // (while a new probe runs, the last one's report stands)
  if (out) *out = p.report;
  return true;
}

std::string stunServerForIce() {
  NatReport r;
  return natProbeReady(&r) ? r.stunServer : "";
}
