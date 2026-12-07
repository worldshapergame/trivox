#include "net/netcheck.h"
#include <chrono>
#include "core/util.h"
#include "net/crypto.h"

std::string NetCheckResult::summary() const {
  if (!done) return "Checking...";
  if (servers > 0 && reached == 0)
    return "Can't reach the room servers, so friends can't find this device. Check that it's online; some networks "
           "(schools, offices) block them.";
  if (!nat.udp && nat.asked > 0)
    return "This network blocks the direct connections the game uses (UDP), so playing together won't work here. "
           "Try another network, such as mobile data or a phone's hotspot.";
  if (nat.mapping == NatReport::Open || (!router.method.empty() && !router.behindAnotherNat))
    return "Friends can connect to this device from anywhere.";
  if (nat.mapping == NatReport::Strict)
    return std::string("This network is strict: friends on most home Wi-Fi can connect, but two strict networks (often "
                       "mobile data) can't reach each other. If a friend can't connect, one of you can try Wi-Fi or a "
                       "phone's hotspot.") +
           (nat.ipv6 ? " IPv6 works here, which helps with friends who have it too." : "");
  if (nat.mapping == NatReport::Moderate) return "Friends can connect to this device from almost any network.";
  return "Friends on most networks can connect to this device.";
}

NetCheck::~NetCheck() {
  cancel_ = true;
  if (th_.joinable()) th_.join();
}

NetCheckResult NetCheck::result() {
  std::lock_guard<std::mutex> l(mu_);
  return r_;
}

void NetCheck::start() {
  if (running_) return;
  if (th_.joinable()) th_.join();
  {
    std::lock_guard<std::mutex> l(mu_);
    r_ = NetCheckResult();
  }
  running_ = true;
  cancel_ = false;
  PortMapper::get().discover();
  th_ = std::thread([this] {
    // the room servers: connect to each with a throwaway key
    std::thread servers([this] {
      Signal sig;
      uint8_t key[32];
      randomBytes(key, 32);
      sig.start(key);
      sig.listen("check-" + randomHex(8));
      double t0 = nowSeconds();
      while (!cancel_ && nowSeconds() - t0 < 10 && sig.connectedCount() < sig.linkCount())
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      std::lock_guard<std::mutex> l(mu_);
      r_.links = sig.states();
      r_.servers = sig.linkCount();
      r_.reached = sig.connectedCount();
      r_.serversDone = true;
    });
    std::thread nat([this] {
      NatReport n = probeNat(3000);
      std::lock_guard<std::mutex> l(mu_);
      r_.nat = n;
      r_.natDone = true;
    });
    // the router's search runs on the port mapper's thread: wait for a fresh answer
    double t0 = nowSeconds();
    PortMapper::Status st;
    while (!cancel_ && nowSeconds() - t0 < 6) {
      st = PortMapper::get().status();
      if (st.searched) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    {
      std::lock_guard<std::mutex> l(mu_);
      r_.router = st;
      r_.routerDone = true;
    }
    nat.join();
    servers.join();
    std::lock_guard<std::mutex> l(mu_);
    r_.done = true;
    running_ = false;
  });
}
