#include "net/signal.h"
#include <cstdlib>
#include <cstring>
#include "core/util.h"
#include "net/crypto.h"
#include "net/mqtt.h"
#include "net/nostr.h"

namespace {
// Free public relays that pass on ephemeral events without sign-up or proof of work (checked by CI's live job)
const char* kRelays[] = {"wss://relay.damus.io", "wss://nos.lol", "wss://relay.primal.net",
                         "wss://nostr.mom", "wss://relay.nostr.net", "wss://offchain.pub"};
// Public MQTT brokers on TLS, with certificates from public authorities
struct Broker {
  const char* host;
  int port;
};
const Broker kBrokers[] = {{"broker.hivemq.com", 8883}, {"broker.emqx.io", 8883}, {"test.mosquitto.org", 8886}};
}  // namespace

std::string SignalServer::label() const {
  if (kind == Nostr) return address;
  return (tls ? "mqtts://" : "mqtt://") + address;
}

std::vector<SignalServer> Signal::servers() {
  std::vector<SignalServer> r;
  const char* n = getenv("TRIVOX_NOSTR");
  if (n && *n) {
    if (strcmp(n, "none") != 0)
      for (auto& e : strSplit(n, ','))
        if (!strTrim(e).empty()) r.push_back({SignalServer::Nostr, strTrim(e), true});
  } else {
    for (const char* u : kRelays) r.push_back({SignalServer::Nostr, u, true});
  }
  const char* m = getenv("TRIVOX_MQTT");
  if (m && *m) {
    if (strcmp(m, "none") != 0) {
      for (auto e : strSplit(m, ',')) {
        e = strTrim(e);
        bool tls = false;
        if (e.rfind("mqtts://", 0) == 0) { tls = true; e = e.substr(8); }
        else if (e.rfind("mqtt://", 0) == 0) e = e.substr(7);
        if (e.empty()) continue;
        if (e.find(':') == std::string::npos) e += tls ? ":8883" : ":1883";
        r.push_back({SignalServer::Mqtt, e, tls});
      }
    }
  } else {
    for (auto& b : kBrokers) r.push_back({SignalServer::Mqtt, std::string(b.host) + ":" + std::to_string(b.port), true});
  }
  return r;
}

std::unique_ptr<SignalLink> Signal::makeLink(const SignalServer& s, SignalLink::Handler h) {
  if (s.kind == SignalServer::Nostr) return std::make_unique<NostrLink>(s.address, std::make_shared<NostrKey>(), h);
  size_t c = s.address.rfind(':');
  return std::make_unique<MqttLink>(s.address.substr(0, c), atoi(s.address.c_str() + c + 1), s.tls, h);
}

void Signal::start(const uint8_t key[32]) { start(key, servers()); }

void Signal::start(const uint8_t key[32], const std::vector<SignalServer>& list) {
  stop();
  memcpy(key_, key, 32);
  startedAt = nowSeconds();
  auto nostrKey = std::make_shared<const NostrKey>();  // one throwaway identity for this session
  for (auto& s : list) {
    SignalLink::Handler h = [this](const std::string& topic, std::vector<uint8_t> payload) {
      if (payload.size() < 28) return;
      std::string nonce((const char*)payload.data(), 12);
      std::vector<uint8_t> plain;
      std::lock_guard<std::mutex> lk(mu_);
      if (seen_.count(nonce)) return;
      if (!openBox(key_, payload, plain)) return;
      seen_.insert(nonce);
      if (seen_.size() > 4096) seen_.clear();
      in_.push_back({topic, std::move(plain)});
    };
    if (s.kind == SignalServer::Nostr) links_.push_back(std::make_unique<NostrLink>(s.address, nostrKey, h));
    else links_.push_back(makeLink(s, h));
  }
}

void Signal::stop() {
  links_.clear();
  std::lock_guard<std::mutex> l(mu_);
  in_.clear();
  seen_.clear();
}

void Signal::listen(const std::string& topic) {
  for (auto& l : links_) l->subscribe(topic);
}

void Signal::send(const std::string& topic, const std::vector<uint8_t>& plain) {
  auto box = sealBox(key_, plain);
  {
    std::lock_guard<std::mutex> l(mu_);
    seen_.insert(std::string((const char*)box.data(), 12));  // our own message comes back to us: skip it
  }
  for (auto& l : links_) l->publish(topic, box);
}

std::vector<std::pair<std::string, std::vector<uint8_t>>> Signal::poll() {
  std::lock_guard<std::mutex> l(mu_);
  std::vector<std::pair<std::string, std::vector<uint8_t>>> r;
  r.swap(in_);
  return r;
}

int Signal::connectedCount() const {
  int n = 0;
  for (auto& l : links_) n += l->connected();
  return n;
}

std::vector<Signal::LinkState> Signal::states() const {
  std::vector<LinkState> r;
  for (auto& l : links_) r.push_back({l->name(), l->connected(), l->problem()});
  return r;
}
