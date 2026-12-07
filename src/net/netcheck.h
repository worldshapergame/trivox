#pragma once
// The connection check under Play together: what this device's network allows, in plain words. It reaches for the
// room servers (net/signal.h), asks the STUN servers how the network maps addresses (net/stun.h) and looks for a
// router that forwards ports (net/portmap.h), all at once, in about ten seconds.
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "net/portmap.h"
#include "net/signal.h"
#include "net/stun.h"

struct NetCheckResult {
  bool done = false;
  bool serversDone = false, natDone = false, routerDone = false;
  int servers = 0, reached = 0;
  std::vector<Signal::LinkState> links;
  NatReport nat;
  PortMapper::Status router;
  // the verdict: how friends can reach this device, and what to try if they can't
  std::string summary() const;
};

class NetCheck {
 public:
  ~NetCheck();
  void start();
  bool running() const { return running_.load(); }
  NetCheckResult result();

 private:
  std::thread th_;
  std::atomic<bool> running_{false}, cancel_{false};
  std::mutex mu_;
  NetCheckResult r_;
};
