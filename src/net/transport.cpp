#include "net/transport.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <juice/juice.h>
#include "core/util.h"
#include "ikcp.h"

namespace {
constexpr uint32_t kConv = 0x54565831;  // "TVX1"
constexpr size_t kMaxMessage = 64u << 20;
}  // namespace

Peer::Peer() {}

Peer::~Peer() {
  if (agent_) juice_destroy(agent_);  // no more callbacks after this
  agent_ = nullptr;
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
  if (size < 1) return;
  p->lastHeard_ = nowSeconds();
  std::lock_guard<std::mutex> l(p->inMu_);
  if (data[0] == 0) p->rawIn_.emplace_back((const uint8_t*)data + 1, (const uint8_t*)data + size);
  else if (data[0] == 1 && p->dgrams_.size() < 512) p->dgrams_.emplace_back((const uint8_t*)data + 1, (const uint8_t*)data + size);
}
int Peer::kcpOut(const char* buf, int len, IKCPCB*, void* user) {
  Peer* p = (Peer*)user;
  if (!p->agent_) return 0;
  char tmp[1600];
  if (len + 1 > (int)sizeof(tmp)) return 0;
  tmp[0] = 0;
  memcpy(tmp + 1, buf, (size_t)len);
  juice_send(p->agent_, tmp, (size_t)len + 1);
  return 0;
}

bool Peer::start() {
  juice_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.concurrency_mode = JUICE_CONCURRENCY_MODE_POLL;
  const char* stun = getenv("TRIVOX_STUN");
  static std::string stunHost;
  if (stun && std::string(stun) == "none") {
    cfg.stun_server_host = nullptr;
  } else {
    stunHost = stun ? stun : "stun.l.google.com";
    cfg.stun_server_host = stunHost.c_str();
    cfg.stun_server_port = 19302;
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
    ikcp_setmtu(kcp_, 1200);
    kcp_->stream = 1;
    kcp_->rx_minrto = 30;
  }
  agent_ = juice_create(&cfg);
  if (!agent_) return false;
  return juice_gather_candidates(agent_) == 0;
}

std::string Peer::localDescription() {
  char buf[JUICE_MAX_SDP_STRING_LEN];
  if (!agent_ || juice_get_local_description(agent_, buf, sizeof(buf)) != 0) return "";
  return buf;
}

bool Peer::setRemote(const std::string& sdp) {
  if (!agent_) return false;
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
  if (!agent_ || msg.size() > 1150) return;
  char tmp[1200];
  tmp[0] = 1;
  memcpy(tmp + 1, msg.data(), msg.size());
  juice_send(agent_, tmp, msg.size() + 1);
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
    char k = 2;
    juice_send(agent_, &k, 1);  // keeps the path open through routers and tells the other side we are here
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
