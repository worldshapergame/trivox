#pragma once
// Signalling: how friends who type the same room code find each other before they connect directly.
// The notes they swap (who wants to join, how to reach each other) travel through free public servers:
//  - Nostr relays (net/nostr.h): WebSocket over TLS on port 443, which almost every network allows;
//  - MQTT brokers (net/mqtt.h), over TLS, as a second path.
// Every note is sealed with the room code's key (net/crypto.h), so the servers see neither the code nor what is
// said. Every server gets every note; one being down does not matter, and the copies that arrive through more
// than one are dropped.
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class SignalLink {
 public:
  using Handler = std::function<void(const std::string& topic, std::vector<uint8_t> payload)>;
  virtual ~SignalLink() = default;
  virtual void subscribe(const std::string& topic) = 0;
  virtual void publish(const std::string& topic, const std::vector<uint8_t>& payload) = 0;
  virtual bool connected() const = 0;
  virtual std::string name() const = 0;
  virtual std::string problem() const = 0;  // why it is not connected ("" if it is, or has not tried yet)
};

struct SignalServer {
  enum Kind { Nostr, Mqtt } kind = Nostr;
  std::string address;  // wss://host for a relay; host:port for a broker
  bool tls = true;      // (brokers)
  std::string label() const;
};

class Signal {
 public:
  // The servers in use. TRIVOX_NOSTR=wss://a,wss://b and TRIVOX_MQTT=mqtts://host:port,host:port replace the
  // public ones (tests); "none" leaves that kind out.
  static std::vector<SignalServer> servers();
  static std::unique_ptr<SignalLink> makeLink(const SignalServer& s, SignalLink::Handler h);
  ~Signal() { stop(); }
  void start(const uint8_t key[32]);
  void start(const uint8_t key[32], const std::vector<SignalServer>& servers);
  void stop();
  void listen(const std::string& topic);
  void send(const std::string& topic, const std::vector<uint8_t>& plain);
  // decrypted messages that arrived since the last call (topic, payload)
  std::vector<std::pair<std::string, std::vector<uint8_t>>> poll();
  int connectedCount() const;
  int linkCount() const { return (int)links_.size(); }
  struct LinkState {
    std::string name;
    bool connected;
    std::string problem;
  };
  std::vector<LinkState> states() const;
  bool running() const { return !links_.empty(); }
  double startedAt = 0;

 private:
  std::vector<std::unique_ptr<SignalLink>> links_;
  uint8_t key_[32] = {};
  std::mutex mu_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> in_;
  std::set<std::string> seen_;  // nonces of messages already taken (the same message comes from every server)
};
