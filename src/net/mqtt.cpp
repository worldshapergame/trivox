#include "net/mqtt.h"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include "core/util.h"
#include "net/crypto.h"
#include "net/tcp.h"

namespace {
void putLen(std::vector<uint8_t>& b, size_t n) {  // MQTT remaining length
  do {
    uint8_t d = n % 128;
    n /= 128;
    if (n) d |= 128;
    b.push_back(d);
  } while (n);
}
void putStr(std::vector<uint8_t>& b, const std::string& s) {
  b.push_back((uint8_t)(s.size() >> 8));
  b.push_back((uint8_t)(s.size() & 255));
  b.insert(b.end(), s.begin(), s.end());
}
std::vector<uint8_t> packet(uint8_t type, const std::vector<uint8_t>& body) {
  std::vector<uint8_t> p{type};
  putLen(p, body.size());
  p.insert(p.end(), body.begin(), body.end());
  return p;
}
}  // namespace

MqttLink::MqttLink(const std::string& host, int port, Handler h) : onMessage(std::move(h)), host_(host), port_(port) {
  thread_ = std::thread([this] { run(); });
}

MqttLink::~MqttLink() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}

void MqttLink::subscribe(const std::string& topic) {
  std::lock_guard<std::mutex> l(mu_);
  topics_.push_back(topic);
  topicsDirty_ = true;
}

void MqttLink::publish(const std::string& topic, const std::vector<uint8_t>& payload) {
  std::lock_guard<std::mutex> l(mu_);
  out_.push_back({topic, payload});
  while (out_.size() > 64) out_.pop_front();
}

void MqttLink::run() {
  int backoff = 1000;
  uint16_t packetId = 1;
  while (!stop_) {
    TcpConn c;
    if (!c.connect(host_, port_, 5000)) {
      for (int t = 0; t < backoff && !stop_; t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50));
      backoff = std::min(backoff * 2, 15000);
      continue;
    }
    // CONNECT: clean session, keep-alive 60 s, a random client id
    std::vector<uint8_t> body;
    putStr(body, "MQTT");
    body.push_back(4);     // protocol level 3.1.1
    body.push_back(0x02);  // clean session
    body.push_back(0);
    body.push_back(60);
    putStr(body, "trivox-" + randomHex(8));
    auto p = packet(0x10, body);
    bool ok = c.sendAll(p.data(), p.size());
    std::vector<uint8_t> rx;
    bool gotAck = false;
    double lastPing = nowSeconds(), lastRx = nowSeconds(), t0 = nowSeconds();
    {
      std::lock_guard<std::mutex> l(mu_);
      topicsDirty_ = true;  // (re)subscribe everything on this connection
    }
    while (ok && !stop_) {
      // send: subscriptions once acknowledged, then queued publishes, then a ping now and then
      if (gotAck) {
        std::vector<std::string> subs;
        std::deque<std::pair<std::string, std::vector<uint8_t>>> pubs;
        {
          std::lock_guard<std::mutex> l(mu_);
          if (topicsDirty_) { subs = topics_; topicsDirty_ = false; }
          pubs.swap(out_);
        }
        for (auto& t : subs) {
          std::vector<uint8_t> b{(uint8_t)(packetId >> 8), (uint8_t)(packetId & 255)};
          packetId = (uint16_t)(packetId % 60000 + 1);
          putStr(b, t);
          b.push_back(0);  // QoS 0
          auto sp = packet(0x82, b);
          ok &= c.sendAll(sp.data(), sp.size());
        }
        for (auto& m : pubs) {
          std::vector<uint8_t> b;
          putStr(b, m.first);
          b.insert(b.end(), m.second.begin(), m.second.end());
          auto pp = packet(0x30, b);
          ok &= c.sendAll(pp.data(), pp.size());
        }
        if (nowSeconds() - lastPing > 25) {
          uint8_t ping[2] = {0xC0, 0};
          ok &= c.sendAll(ping, 2);
          lastPing = nowSeconds();
        }
      } else if (nowSeconds() - t0 > 8) {
        ok = false;  // no CONNACK
      }
      if (nowSeconds() - lastRx > 75) ok = false;  // the broker went quiet
      uint8_t buf[4096];
      int k = c.recvSome(buf, sizeof(buf), 50);
      if (k < 0) { ok = false; break; }
      if (k > 0) {
        rx.insert(rx.end(), buf, buf + k);
        lastRx = nowSeconds();
      }
      // parse whole packets
      while (rx.size() >= 2) {
        size_t len = 0, mul = 1, i = 1;
        bool complete = false;
        while (i < rx.size() && i < 5) {
          len += (rx[i] & 127) * mul;
          mul *= 128;
          if (!(rx[i++] & 128)) { complete = true; break; }
        }
        if (!complete || rx.size() < i + len) break;
        uint8_t type = rx[0] & 0xF0;
        const uint8_t* b = rx.data() + i;
        if (type == 0x20) {  // CONNACK
          gotAck = len >= 2 && b[1] == 0;
          if (!gotAck) ok = false;
          else { connected_ = true; backoff = 1000; }
        } else if (type == 0x30 && len >= 2) {  // PUBLISH
          size_t tl = (size_t)b[0] << 8 | b[1];
          size_t off = 2 + tl;
          if ((rx[0] & 0x06) != 0) off += 2;  // QoS > 0: packet id
          if (off <= len && onMessage) onMessage(std::string((const char*)b + 2, tl), std::vector<uint8_t>(b + off, b + len));
        }
        rx.erase(rx.begin(), rx.begin() + (long)(i + len));
      }
    }
    connected_ = false;
    c.close();
    for (int t = 0; t < backoff && !stop_; t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

// ------------------------------------------------------------------ Signal
std::vector<std::pair<std::string, int>> Signal::brokers() {
  std::vector<std::pair<std::string, int>> r;
  if (const char* env = getenv("TRIVOX_MQTT")) {
    for (auto& e : strSplit(env, ',')) {
      size_t c = e.find(':');
      if (c == std::string::npos) r.push_back({e, 1883});
      else r.push_back({e.substr(0, c), atoi(e.c_str() + c + 1)});
    }
    if (!r.empty()) return r;
  }
  return {{"broker.hivemq.com", 1883}, {"broker.emqx.io", 1883}, {"test.mosquitto.org", 1883}};
}

void Signal::start(const uint8_t key[32]) {
  stop();
  memcpy(key_, key, 32);
  startedAt = nowSeconds();
  for (auto& b : brokers()) {
    auto l = std::make_unique<MqttLink>(b.first, b.second, [this](const std::string& topic, std::vector<uint8_t> payload) {
      if (payload.size() < 28) return;
      std::string nonce((const char*)payload.data(), 12);
      std::vector<uint8_t> plain;
      std::lock_guard<std::mutex> lk(mu_);
      if (seen_.count(nonce)) return;
      if (!openBox(key_, payload, plain)) return;
      seen_.insert(nonce);
      if (seen_.size() > 4096) seen_.clear();
      in_.push_back({topic, std::move(plain)});
    });
    links_.push_back(std::move(l));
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
