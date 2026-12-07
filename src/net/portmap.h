#pragma once
// Asking the home router to forward a UDP port to this device, so that players whose own network is strict can still
// reach it: UPnP (most home routers; miniupnpc), else NAT-PMP (Apple's and some others; libnatpmp). Many routers
// allow it, many have it switched off, and phone networks never do: it is a bonus when it works. Mappings last two
// hours at most and are removed when the connection ends.
//
// Everything runs on the mapper's own thread. TRIVOX_UPNP=none / TRIVOX_NATPMP=none switch one off;
// TRIVOX_UPNP=http://.../desc.xml uses that device without searching, TRIVOX_NATPMP=a.b.c.d asks that gateway (tests).
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

struct PortMap {
  bool ok = false;
  std::string method;      // "UPnP" or "NAT-PMP"
  std::string externalIp;  // the router's outside address
  int externalPort = 0;
  std::string lanIp;       // this device's address on the router's side
  int localPort = 0;
};

class PortMapper {
 public:
  static PortMapper& get();
  ~PortMapper();
  void discover();  // look for the router now, in the background (once; again after ten minutes)
  // forward a UDP port of this device; done is called on the mapper's thread
  void map(int localPort, std::function<void(const PortMap&)> done);
  void unmap(int localPort);
  // what the last finished search found, for the connection check
  struct Status {
    bool searched = false;
    std::string method;     // "" when no router offered mapping
    std::string externalIp;
    bool behindAnotherNat = false;  // the router's outside address is itself private (e.g. carrier NAT)
  };
  Status status();
  void shutdown();  // remove every mapping now (at exit)

 private:
  PortMapper();
  void run();
  void search();
  PortMap mapNow(int localPort);
  void unmapNow(const PortMap& m);
  std::thread th_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> jobs_;
  bool stop_ = false;
  // (mapper thread)
  double searchedAt_ = -1e9;
  std::string upnpControl_, upnpService_, natpmpGateway_, lanIp_;
  Status status_;
  std::map<int, PortMap> live_;  // local port -> its mapping
  std::mutex pubMu_;
  Status published_;  // status_ once a search has ended
};
