#pragma once
// One connection to another player. ICE (libjuice) finds a direct UDP path between the two devices through home
// routers and phone networks, using a public STUN server to learn each side's outside address; nothing passes
// through a server once connected. KCP on top makes a reliable, ordered stream of messages (world data, edits,
// chat); the latest player positions go as plain datagrams, where a lost one is simply replaced by the next.
//
// Datagram types (first byte): 0 KCP segment, 1 unreliable message, 2 keep-alive. Every datagram is encrypted and
// authenticated with a key made from the room code (LinkCipher, net/crypto.h); anything else is dropped.
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "net/crypto.h"

struct juice_agent;
struct IKCPCB;

class Peer {
 public:
  Peer();
  ~Peer();
  bool start(const uint8_t roomKey[32]); // gather this side's addresses (and ask the router to forward a port)
  bool gathered() const;                 // addresses known (the router's answer too, or it took over 3 s)
  std::string localDescription();        // what the other side needs (after gathering, or partial)
  bool setRemote(const std::string& sdp);  // (also makes the link's keys: false if the description has no ICE credentials)
  bool connected() const;
  bool failed() const;
  std::string route();                   // the chosen addresses (diagnostics)
  // main thread
  void send(const std::vector<uint8_t>& msg);          // reliable, ordered
  void sendDatagram(const std::vector<uint8_t>& msg);  // unreliable
  size_t backlog();                                    // reliable data still on its way (bytes, roughly)
  bool takeMessage(std::vector<uint8_t>& out);
  bool takeDatagram(std::vector<uint8_t>& out);
  double lastHeard() const { return lastHeard_.load(); }
  // network thread
  void pump(uint32_t nowMs);
  // (tests) the port ICE listens on, from a description; the candidate line for a router's forwarded port
  static int hostPort(const std::string& sdp);
  static std::string mappedCandidate(const std::string& ip, int port);

 private:
  static void onState(juice_agent* a, int state, void* user);
  static void onGathered(juice_agent* a, void* user);
  static void onRecv(juice_agent* a, const char* data, size_t size, void* user);
  static int kcpOut(const char* buf, int len, IKCPCB* kcp, void* user);
  void sendSealed(uint8_t type, const uint8_t* p, size_t n);
  juice_agent* agent_ = nullptr;
  IKCPCB* kcp_ = nullptr;
  uint8_t roomKey_[32] = {0};
  LinkCipher cipher_;
  // Two locks so that no lock is held both while the ICE thread waits on ours and while we call into ICE:
  // inMu_ only guards what the ICE thread hands over; mu_ guards KCP (which sends through ICE).
  std::mutex mu_;
  std::mutex inMu_;
  std::deque<std::vector<uint8_t>> rawIn_;  // KCP segments from the ICE thread (inMu_)
  std::vector<uint8_t> stream_;
  std::deque<std::vector<uint8_t>> msgs_;    // (mu_)
  std::deque<std::vector<uint8_t>> dgrams_;  // (inMu_)
  std::atomic<int> state_{0};
  std::atomic<bool> gathered_{false};
  std::atomic<double> lastHeard_{0};
  uint32_t lastPing_ = 0;
  std::string stunHost_;
  double started_ = 0;
  int localPort_ = 0;
  struct MapState {  // the router's answer (it comes on the port mapper's thread)
    std::mutex mu;
    bool done = false;
    std::string candidate;
  };
  std::shared_ptr<MapState> map_;
};

// Runs every peer's KCP clock on one background thread (so a slow frame never stalls the connection).
class PeerPump {
 public:
  ~PeerPump() { stop(); }
  void add(std::shared_ptr<Peer> p);
  void remove(const std::shared_ptr<Peer>& p);
  void stop();

 private:
  void run();
  std::mutex mu_;
  std::vector<std::shared_ptr<Peer>> peers_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
};
