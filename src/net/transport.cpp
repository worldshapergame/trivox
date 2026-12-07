#include "net/transport.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <juice/juice.h>
#include "core/util.h"
#include "ikcp.h"
#include "net/portmap.h"
#include "net/stun.h"

namespace {
constexpr uint32_t kConv = 0x54565831;  // "TVX1"
constexpr size_t kMaxMessage = 64u << 20;
}  // namespace

Peer::Peer() {}

Peer::~Peer() {
  if (agent_) juice_destroy(agent_);  // no more callbacks after this
  agent_ = nullptr;
  if (map_ && localPort_ > 0) PortMapper::get().unmap(localPort_);
  std::lock_guard<std::mutex> l(mu_);
  if (kcp_) ikcp_release(kcp_);
  kcp_ = nullptr;
}

void Peer::onState(juice_agent* a, int state, void* user) {
  (void)a;
  Peer* p = (Peer*)user;
  p->state_ = state;
  if (state == JUICE_STATE_CONNECTED || state == JUICE_STATE_COMPLETED) p->lastHeard_ = nowSeconds();
}
void Peer::onGathered(juice_agent*, void* user) { ((Peer*)user)->gathered_ = true; }
void Peer::onRecv(juice_agent*, const char* data, size_t size, void* user) {
  Peer* p = (Peer*)user;
  uint8_t type = 0;
  std::vector<uint8_t> plain;
  if (!p->cipher_.open((const uint8_t*)data, size, type, plain)) return;  // not from the other player: dropped
  p->lastHeard_ = nowSeconds();
  std::lock_guard<std::mutex> l(p->inMu_);
  if (type == 0) p->rawIn_.push_back(std::move(plain));
  else if (type == 1 && p->dgrams_.size() < 512) p->dgrams_.push_back(std::move(plain));
}
void Peer::sendSealed(uint8_t type, const uint8_t* d, size_t n) {
  uint8_t tmp[1600];
  if (!agent_ || n + LinkCipher::kOverhead > sizeof(tmp)) return;
  size_t m = cipher_.seal(type, d, n, tmp);
  if (m) juice_send(agent_, (const char*)tmp, m);
}
int Peer::kcpOut(const char* buf, int len, IKCPCB*, void* user) {
  if (len > 0) ((Peer*)user)->sendSealed(0, (const uint8_t*)buf, (size_t)len);
  return 0;
}

bool Peer::start(const uint8_t roomKey[32]) {
  memcpy(roomKey_, roomKey, 32);
  juice_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
  // the STUN server that answered the network probe first (net/stun.h), else the first in the list
  std::string stun = stunServerForIce();
  auto servers = stunServers();
  if (stun.empty() && !servers.empty()) stun = servers[0].host + ":" + std::to_string(servers[0].port);
  size_t colon = stun.rfind(':');
  if (servers.empty() || colon == std::string::npos) {
    cfg.stun_server_host = nullptr;
  } else {
    stunHost_ = stun.substr(0, colon);
    if (!stunHost_.empty() && stunHost_[0] == '[') stunHost_ = stunHost_.substr(1, stunHost_.size() - 2);
    cfg.stun_server_host = stunHost_.c_str();
    cfg.stun_server_port = (uint16_t)atoi(stun.c_str() + colon + 1);
  }
  cfg.cb_state_changed = [](juice_agent_t* a, juice_state_t s, void* u) { onState(a, (int)s, u); };
  cfg.cb_gathering_done = [](juice_agent_t* a, void* u) { onGathered(a, u); };
  cfg.cb_recv = [](juice_agent_t* a, const char* d, size_t n, void* u) { onRecv(a, d, n, u); };
  cfg.user_ptr = this;
  {
    std::lock_guard<std::mutex> l(mu_);
    kcp_ = ikcp_create(kConv, this);
    ikcp_setoutput(kcp_, [](const char* b, int n, ikcpcb* k, void* u) { return kcpOut(b, n, k, u); });
    ikcp_nodelay(kcp_, 1, 10, 2, 1);
    ikcp_wndsize(kcp_, 512, 512);
    ikcp_setmtu(kcp_, 1176);  // + the cipher's 25 bytes: 1201 on the wire, as before
    kcp_->stream = 1;
    kcp_->rx_minrto = 30;
  }
  agent_ = juice_create(&cfg);
  if (!agent_) return false;
  if (juice_gather_candidates(agent_) != 0) return false;
  started_ = nowSeconds();
  // ask the router to forward the port ICE listens on: a strict network on the other side can then still reach us
  localPort_ = hostPort(localDescription());
  const char* off = getenv("TRIVOX_PORTMAP");
  if (localPort_ > 0 && !(off && std::string(off) == "none")) {
    map_ = std::make_shared<MapState>();
    auto m = map_;
    PortMapper::get().map(localPort_, [m](const PortMap& r) {
      std::lock_guard<std::mutex> l(m->mu);
      if (r.ok) m->candidate = mappedCandidate(r.externalIp, r.externalPort);
      m->done = true;
    });
  }
  return true;
}

int Peer::hostPort(const std::string& sdp) {
  for (auto& line : strSplit(sdp, '\n')) {
    if (line.rfind("a=candidate:", 0) != 0 || line.find(" typ host") == std::string::npos) continue;
    auto f = strSplit(strTrim(line), ' ');
    if (f.size() >= 6) return atoi(f[5].c_str());
  }
  return 0;
}

std::string Peer::mappedCandidate(const std::string& ip, int port) {
  // between a host address and one a STUN server saw: (110 << 24) + (65535 << 8) + (256 - component 1)
  return "a=candidate:tvxmap 1 UDP 1862270975 " + ip + " " + std::to_string(port) + " typ srflx raddr 0.0.0.0 rport 0";
}

bool Peer::gathered() const {
  if (!gathered_.load()) return false;
  if (!map_) return true;
  std::lock_guard<std::mutex> l(map_->mu);
  return map_->done || nowSeconds() - started_ > 3.0;
}

std::string Peer::localDescription() {
  char buf[JUICE_MAX_SDP_STRING_LEN];
  if (!agent_ || juice_get_local_description(agent_, buf, sizeof(buf)) != 0) return "";
  std::string d = buf;
  std::string extra;
  if (map_) {
    std::lock_guard<std::mutex> l(map_->mu);
    extra = map_->candidate;
  }
  if (!extra.empty()) {  // the router's forwarded port, with the other candidates
    size_t end = d.find("a=end-of-candidates");
    if (end == std::string::npos) d += extra + "\r\n";
    else d.insert(end, extra + "\r\n");
  }
  return d;
}

bool Peer::setRemote(const std::string& sdp) {
  if (!agent_) return false;
  char local[JUICE_MAX_SDP_STRING_LEN];
  if (juice_get_local_description(agent_, local, sizeof(local)) != 0) return false;
  if (!cipher_.setKeys(roomKey_, local, sdp)) return false;
  if (juice_set_remote_description(agent_, sdp.c_str()) != 0) return false;
  juice_set_remote_gathering_done(agent_);
  return true;
}

bool Peer::connected() const { int s = state_.load(); return s == JUICE_STATE_CONNECTED || s == JUICE_STATE_COMPLETED; }
bool Peer::failed() const { return state_.load() == JUICE_STATE_FAILED; }

std::string Peer::route() {
  char a[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], b[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
  if (!agent_ || juice_get_selected_addresses(agent_, a, sizeof(a), b, sizeof(b)) != 0) return "a direct connection";
  return std::string(a) + " <-> " + b;
}

void Peer::send(const std::vector<uint8_t>& msg) {
  if (msg.size() > kMaxMessage) return;
  uint8_t hdr[4] = {(uint8_t)msg.size(), (uint8_t)(msg.size() >> 8), (uint8_t)(msg.size() >> 16), (uint8_t)(msg.size() >> 24)};
  std::lock_guard<std::mutex> l(mu_);
  if (!kcp_) return;
  ikcp_send(kcp_, (const char*)hdr, 4);
  // KCP takes at most 127 segments per call in stream mode: hand it big messages in parts
  const size_t kPart = 96 * 1024;
  for (size_t off = 0; off < msg.size(); off += kPart)
    ikcp_send(kcp_, (const char*)msg.data() + off, (int)std::min(kPart, msg.size() - off));
}

void Peer::sendDatagram(const std::vector<uint8_t>& msg) {
  if (msg.size() > 1150) return;
  sendSealed(1, msg.data(), msg.size());
}

size_t Peer::backlog() {
  std::lock_guard<std::mutex> l(mu_);
  return kcp_ ? (size_t)ikcp_waitsnd(kcp_) * kcp_->mss : 0;
}

bool Peer::takeMessage(std::vector<uint8_t>& out) {
  std::lock_guard<std::mutex> l(mu_);
  if (msgs_.empty()) return false;
  out = std::move(msgs_.front());
  msgs_.pop_front();
  return true;
}
bool Peer::takeDatagram(std::vector<uint8_t>& out) {
  std::lock_guard<std::mutex> l(inMu_);
  if (dgrams_.empty()) return false;
  out = std::move(dgrams_.front());
  dgrams_.pop_front();
  return true;
}

void Peer::pump(uint32_t nowMs) {
  if (connected() && nowMs - lastPing_ > 1000 && agent_) {
    lastPing_ = nowMs;
    sendSealed(2, nullptr, 0);  // keeps the path open through routers and tells the other side we are here
  }
  std::deque<std::vector<uint8_t>> segs;
  {
    std::lock_guard<std::mutex> l(inMu_);
    segs.swap(rawIn_);
  }
  std::lock_guard<std::mutex> l(mu_);
  if (!kcp_) return;
  for (auto& seg : segs) ikcp_input(kcp_, (const char*)seg.data(), (long)seg.size());
  ikcp_update(kcp_, nowMs);
  // the stream -> whole messages
  for (;;) {
    int n = ikcp_peeksize(kcp_);
    if (n <= 0) break;
    size_t at = stream_.size();
    stream_.resize(at + (size_t)n);
    int got = ikcp_recv(kcp_, (char*)stream_.data() + at, n);
    if (got < 0) { stream_.resize(at); break; }
    stream_.resize(at + (size_t)got);
  }
  size_t pos = 0;
  while (stream_.size() - pos >= 4) {
    const uint8_t* h = stream_.data() + pos;
    size_t len = (size_t)h[0] | (size_t)h[1] << 8 | (size_t)h[2] << 16 | (size_t)h[3] << 24;
    if (len > kMaxMessage) { stream_.clear(); pos = 0; state_ = JUICE_STATE_FAILED; break; }
    if (stream_.size() - pos - 4 < len) break;
    msgs_.emplace_back(h + 4, h + 4 + len);
    pos += 4 + len;
  }
  if (pos) stream_.erase(stream_.begin(), stream_.begin() + (long)pos);
}

// ------------------------------------------------------------------ PeerPump
void PeerPump::add(std::shared_ptr<Peer> p) {
  std::lock_guard<std::mutex> l(mu_);
  peers_.push_back(std::move(p));
  if (!thread_.joinable()) {
    stop_ = false;
    thread_ = std::thread([this] { run(); });
  }
}
void PeerPump::remove(const std::shared_ptr<Peer>& p) {
  std::lock_guard<std::mutex> l(mu_);
  peers_.erase(std::remove(peers_.begin(), peers_.end(), p), peers_.end());
}
void PeerPump::stop() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
  std::lock_guard<std::mutex> l(mu_);
  peers_.clear();
}
void PeerPump::run() {
  auto t0 = std::chrono::steady_clock::now();
  while (!stop_) {
    std::vector<std::shared_ptr<Peer>> ps;
    {
      std::lock_guard<std::mutex> l(mu_);
      ps = peers_;
    }
    uint32_t ms = (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    for (auto& p : ps) p->pump(ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }
}
