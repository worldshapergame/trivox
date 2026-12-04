#pragma once
// Signalling over public MQTT brokers (plain MQTT 3.1.1 on TCP, QoS 0). Friends who type the same room code meet
// on one topic; the messages they swap there (who wants to join, how to reach each other) are encrypted with the
// key of the room code (net/crypto.h). Several brokers are used at once, so one being down does not matter;
// copies that arrive through more than one are dropped.
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

class MqttLink {
 public:
  using Handler = std::function<void(const std::string& topic, std::vector<uint8_t> payload)>;
  // onMessage is called on the link's own thread
  MqttLink(const std::string& host, int port, Handler onMessage);
  ~MqttLink();
  void subscribe(const std::string& topic);
  void publish(const std::string& topic, const std::vector<uint8_t>& payload);
  bool connected() const { return connected_.load(); }
  std::string name() const { return host_ + ":" + std::to_string(port_); }
 private:
  Handler onMessage;
  void run();
  std::string host_;
  int port_;
  std::thread thread_;
  std::atomic<bool> stop_{false}, connected_{false};
  std::mutex mu_;
  std::vector<std::string> topics_;
  std::deque<std::pair<std::string, std::vector<uint8_t>>> out_;
  bool topicsDirty_ = false;
};

class Signal {
 public:
  // the brokers in use: TRIVOX_MQTT=host:port[,host:port...] replaces the public ones (tests)
  static std::vector<std::pair<std::string, int>> brokers();
  ~Signal() { stop(); }
  void start(const uint8_t key[32]);
  void stop();
  void listen(const std::string& topic);
  void send(const std::string& topic, const std::vector<uint8_t>& plain);
  // decrypted messages that arrived since the last call (topic, payload)
  std::vector<std::pair<std::string, std::vector<uint8_t>>> poll();
  int connectedCount() const;
  bool running() const { return !links_.empty(); }
  double startedAt = 0;

 private:
  std::vector<std::unique_ptr<MqttLink>> links_;
  uint8_t key_[32] = {};
  std::mutex mu_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> in_;
  std::set<std::string> seen_;  // nonces of messages already taken (the same message comes from every broker)
};
