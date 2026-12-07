#include "net/portmap.h"
#include <cstdlib>
#include <cstring>
#include "core/util.h"
#include "net/crypto.h"
#include "net/tcp.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#endif
#include <natpmp.h>
#include <miniupnpc.h>
#include <upnpcommands.h>

namespace {
bool privateIp(const std::string& ip) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (sscanf(ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return true;
  return a == 10 || a == 127 || a == 0 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
         (a == 100 && b >= 64 && b < 128) || (a == 169 && b == 254);
}

std::string ipv4(uint32_t networkOrder) {
  const uint8_t* p = (const uint8_t*)&networkOrder;
  char b[32];
  snprintf(b, sizeof(b), "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
  return b;
}

// libnatpmp answers asynchronously: wait for the answer (retrying as it does), at most maxSec
int natpmpWait(natpmp_t* n, natpmpresp_t* resp, double maxSec) {
  double t0 = nowSeconds();
  int r;
  do {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(n->s, &fds);
    timeval tv;
    getnatpmprequesttimeout(n, &tv);
    if (tv.tv_sec > 0 || tv.tv_usec > 250000) { tv.tv_sec = 0; tv.tv_usec = 250000; }
    select(n->s + 1, &fds, nullptr, nullptr, &tv);
    r = readnatpmpresponseorretry(n, resp);
  } while (r == NATPMP_TRYAGAIN && nowSeconds() - t0 < maxSec);
  return r;
}

bool natpmpOpen(natpmp_t* n, const std::string& gateway) {
  if (gateway.empty()) return initnatpmp(n, 0, 0) >= 0;
  return initnatpmp(n, 1, (in_addr_t)inet_addr(gateway.c_str())) >= 0;
}
}  // namespace

PortMapper& PortMapper::get() {
  static PortMapper m;
  return m;
}

PortMapper::PortMapper() {
  th_ = std::thread([this] { run(); });
}

PortMapper::~PortMapper() {
  {
    std::lock_guard<std::mutex> l(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (th_.joinable()) th_.join();
}

void PortMapper::run() {
  netStartup();
  while (true) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> l(mu_);
      cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
      if (jobs_.empty()) return;  // (stopping, and nothing left to do)
      job = std::move(jobs_.front());
      jobs_.pop_front();
    }
    job();
  }
}

void PortMapper::discover() {
  std::lock_guard<std::mutex> l(mu_);
  if (stop_) return;
  jobs_.push_back([this] {
    if (nowSeconds() - searchedAt_ > 600) search();
  });
  cv_.notify_all();
}

void PortMapper::map(int localPort, std::function<void(const PortMap&)> done) {
  std::lock_guard<std::mutex> l(mu_);
  if (stop_) return;
  jobs_.push_back([this, localPort, done] {
    PortMap m = mapNow(localPort);
    if (done) done(m);
  });
  cv_.notify_all();
}

void PortMapper::unmap(int localPort) {
  std::lock_guard<std::mutex> l(mu_);
  if (stop_) return;
  jobs_.push_back([this, localPort] {
    auto it = live_.find(localPort);
    if (it == live_.end()) return;
    unmapNow(it->second);
    live_.erase(it);
  });
  cv_.notify_all();
}

PortMapper::Status PortMapper::status() {
  std::lock_guard<std::mutex> l(pubMu_);
  return published_;
}

void PortMapper::shutdown() {
  {
    std::lock_guard<std::mutex> l(mu_);
    if (stop_) return;
    jobs_.push_back([this] {
      for (auto& kv : live_) unmapNow(kv.second);
      live_.clear();
    });
    stop_ = true;
  }
  cv_.notify_all();
  if (th_.joinable()) th_.join();
}

void PortMapper::search() {
  searchedAt_ = nowSeconds();
  status_ = Status();
  status_.searched = true;
  upnpControl_.clear();
  natpmpGateway_.clear();
  const char* u = getenv("TRIVOX_UPNP");
  if (!u || strcmp(u, "none") != 0) {
    UPNPUrls urls;
    IGDdatas data;
    memset(&urls, 0, sizeof(urls));
    memset(&data, 0, sizeof(data));
    char lan[64] = {0}, wan[64] = {0};
    int r = 0;
    if (u && *u) {  // a known device (tests)
      if (UPNP_GetIGDFromUrl(u, &urls, &data, lan, sizeof(lan))) {
        r = UPNP_CONNECTED_IGD;
        if (UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, wan) != UPNPCOMMAND_SUCCESS) r = UPNP_DISCONNECTED_IGD;
        else if (privateIp(wan) && !getenv("TRIVOX_UPNP_PRIVATE_OK")) r = UPNP_PRIVATEIP_IGD;
      }
    } else {
      int err = 0;
      UPNPDev* devs = upnpDiscover(2000, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &err);
      if (devs) {
        r = UPNP_GetValidIGD(devs, &urls, &data, lan, sizeof(lan), wan, sizeof(wan));
        freeUPNPDevlist(devs);
      }
    }
    if (r == UPNP_CONNECTED_IGD) {
      upnpControl_ = urls.controlURL ? urls.controlURL : "";
      upnpService_ = data.first.servicetype;
      status_.method = "UPnP";
      status_.externalIp = wan;
      lanIp_ = lan;
    } else if (r == UPNP_PRIVATEIP_IGD) {
      status_.behindAnotherNat = true;  // forwarding there would not reach the internet
      status_.externalIp = wan;
    }
    if (r) FreeUPNPUrls(&urls);
  }
  const char* g = getenv("TRIVOX_NATPMP");
  if (status_.method.empty() && !status_.behindAnotherNat && (!g || strcmp(g, "none") != 0)) {
    natpmp_t n;
    std::string gw = g ? g : "";
    if (natpmpOpen(&n, gw)) {
      natpmpresp_t resp;
      if (sendpublicaddressrequest(&n) >= 0 && natpmpWait(&n, &resp, 2.0) >= 0 &&
          resp.type == NATPMP_RESPTYPE_PUBLICADDRESS) {
        std::string ext = ipv4(resp.pnu.publicaddress.addr.s_addr);
        if (privateIp(ext) && !getenv("TRIVOX_UPNP_PRIVATE_OK")) {
          status_.behindAnotherNat = true;
        } else {
          natpmpGateway_ = ipv4(n.gateway);
          status_.method = "NAT-PMP";
        }
        status_.externalIp = ext;
      }
      closenatpmp(&n);
    }
  }
  {
    std::lock_guard<std::mutex> l(pubMu_);
    published_ = status_;
  }
  logInfo("[net] router: %s%s%s", status_.method.empty() ? "no port forwarding" : status_.method.c_str(),
          status_.externalIp.empty() ? "" : ", outside address ", status_.externalIp.c_str());
}

PortMap PortMapper::mapNow(int localPort) {
  if (nowSeconds() - searchedAt_ > 600) search();
  PortMap m;
  m.localPort = localPort;
  m.method = status_.method;
  m.externalIp = status_.externalIp;
  m.lanIp = lanIp_;
  if (status_.method == "UPnP") {
    std::string in = std::to_string(localPort);
    for (int attempt = 0; attempt < 4 && !m.ok; attempt++) {
      uint8_t rnd[2];
      randomBytes(rnd, 2);
      int ext = attempt == 0 ? localPort : 20000 + ((rnd[0] << 8 | rnd[1]) % 40000);
      std::string es = std::to_string(ext);
      int r = UPNP_AddPortMapping(upnpControl_.c_str(), upnpService_.c_str(), es.c_str(), in.c_str(), lanIp_.c_str(),
                                  "Trivox", "UDP", nullptr, "7200");
      if (r == 725)  // only permanent mappings: it is removed when the connection ends
        r = UPNP_AddPortMapping(upnpControl_.c_str(), upnpService_.c_str(), es.c_str(), in.c_str(), lanIp_.c_str(),
                                "Trivox", "UDP", nullptr, "0");
      if (r == UPNPCOMMAND_SUCCESS) {
        m.ok = true;
        m.externalPort = ext;
      } else if (r != 718) {  // (718: that outside port is taken; another is worth a try)
        logInfo("[net] the router refused to forward a port (UPnP error %d)", r);
        break;
      }
    }
  } else if (status_.method == "NAT-PMP") {
    natpmp_t n;
    if (natpmpOpen(&n, natpmpGateway_)) {
      natpmpresp_t resp;
      if (sendnewportmappingrequest(&n, NATPMP_PROTOCOL_UDP, (uint16_t)localPort, (uint16_t)localPort, 7200) >= 0 &&
          natpmpWait(&n, &resp, 2.0) >= 0 && resp.type == NATPMP_RESPTYPE_UDPPORTMAPPING) {
        m.ok = true;
        m.externalPort = resp.pnu.newportmapping.mappedpublicport;
      }
      closenatpmp(&n);
    }
  }
  if (m.ok) {
    live_[localPort] = m;
    logInfo("[net] the router forwards %s:%d to port %d (%s)", m.externalIp.c_str(), m.externalPort, localPort, m.method.c_str());
  }
  return m;
}

void PortMapper::unmapNow(const PortMap& m) {
  if (m.method == "UPnP" && !upnpControl_.empty()) {
    std::string es = std::to_string(m.externalPort);
    UPNP_DeletePortMapping(upnpControl_.c_str(), upnpService_.c_str(), es.c_str(), "UDP", nullptr);
  } else if (m.method == "NAT-PMP" && !natpmpGateway_.empty()) {
    natpmp_t n;
    if (natpmpOpen(&n, natpmpGateway_)) {
      natpmpresp_t resp;
      if (sendnewportmappingrequest(&n, NATPMP_PROTOCOL_UDP, (uint16_t)m.localPort, 0, 0) >= 0) natpmpWait(&n, &resp, 1.0);
      closenatpmp(&n);
    }
  }
}
