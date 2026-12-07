#pragma once
// A signalling link through an MQTT broker (MQTT 3.1.1, QoS 0, over TLS or plain TCP); see net/signal.h.
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "net/signal.h"

class MqttLink : public SignalLink {
 public:
  // onMessage is called on the link's own thread
  MqttLink(const std::string& host, int port, bool tls, Handler onMessage);
  ~MqttLink() override;
  void subscribe(const std::string& topic) override;
  void publish(const std::string& topic, const std::vector<uint8_t>& payload) override;
  bool connected() const override { return connected_.load(); }
  std::string name() const override { return (tls_ ? "mqtts://" : "mqtt://") + host_ + ":" + std::to_string(port_); }
  std::string problem() const override;

 private:
  Handler onMessage;
  void run();
  void setProblem(const std::string& p);
  std::string host_;
  int port_;
  bool tls_;
  std::thread thread_;
  std::atomic<bool> stop_{false}, connected_{false};
  mutable std::mutex mu_;
  std::vector<std::string> topics_;
  std::deque<std::pair<std::string, std::vector<uint8_t>>> out_;
  bool topicsDirty_ = false;
  std::string problem_;
};
