#include "net/nostr.h"
#include <chrono>
#include <cstring>
#include <ctime>
#include <secp256k1.h>
#include <secp256k1_extrakeys.h>
#include <secp256k1_schnorrsig.h>
#include "core/json.h"
#include "core/util.h"
#include "net/crypto.h"
#include "net/ws.h"

namespace {
secp256k1_context* ctx() {
  // one context for every thread: after this set-up it is only read
  static secp256k1_context* c = [] {
    secp256k1_context* k = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    uint8_t seed[32];
    randomBytes(seed, 32);
    if (!secp256k1_context_randomize(k, seed)) logError("[nostr] context set-up failed");
    return k;
  }();
  return c;
}
}  // namespace

bool schnorrPubkey(const uint8_t secret[32], uint8_t pub[32]) {
  secp256k1_keypair kp;
  secp256k1_xonly_pubkey xp;
  if (!secp256k1_keypair_create(ctx(), &kp, secret)) return false;
  if (!secp256k1_keypair_xonly_pub(ctx(), &xp, nullptr, &kp)) return false;
  return secp256k1_xonly_pubkey_serialize(ctx(), pub, &xp) == 1;
}

bool schnorrSign(const uint8_t secret[32], const uint8_t* msg, size_t n, const uint8_t aux[32], uint8_t sig[64]) {
  secp256k1_keypair kp;
  if (!secp256k1_keypair_create(ctx(), &kp, secret)) return false;
  secp256k1_schnorrsig_extraparams ep = SECP256K1_SCHNORRSIG_EXTRAPARAMS_INIT;
  ep.ndata = (unsigned char*)aux;
  return secp256k1_schnorrsig_sign_custom(ctx(), sig, msg, n, &kp, &ep) == 1;
}

bool schnorrVerify(const uint8_t pub[32], const uint8_t* msg, size_t n, const uint8_t sig[64]) {
  secp256k1_xonly_pubkey xp;
  if (!secp256k1_xonly_pubkey_parse(ctx(), &xp, pub)) return false;
  return secp256k1_schnorrsig_verify(ctx(), sig, msg, n, &xp) == 1;
}

// ------------------------------------------------------------------ events
std::string nostrEscape(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      case '\b': o += "\\b"; break;
      case '\f': o += "\\f"; break;
      default:
        if ((unsigned char)c < 0x20) o += strFormat("\\u%04x", (unsigned char)c);
        else o += c;
    }
  }
  return o + "\"";
}

std::string nostrEventId(const std::string& pubkeyHex, int64_t createdAt, int kind, const std::string& tagsJson,
                         const std::string& content) {
  std::string ser = "[0," + nostrEscape(pubkeyHex) + "," + std::to_string(createdAt) + "," + std::to_string(kind) +
                    "," + tagsJson + "," + nostrEscape(content) + "]";
  uint8_t h[32];
  sha256(ser.data(), ser.size(), h);
  return toHex(h, 32);
}

std::string nostrTopicTag(const std::string& topic) {
  std::string s = "trivox:" + topic;
  uint8_t h[32];
  sha256(s.data(), s.size(), h);
  return toHex(h, 16);
}

static bool fromHex(const std::string& s, uint8_t* out, size_t n) {
  if (s.size() != n * 2) return false;
  for (size_t i = 0; i < n; i++) {
    auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    int a = v(s[i * 2]), b = v(s[i * 2 + 1]);
    if (a < 0 || b < 0) return false;
    out[i] = (uint8_t)(a * 16 + b);
  }
  return true;
}

NostrKey::NostrKey() {
  for (int tries = 0; tries < 8 && !ok_; tries++) {  // (a random 32 bytes is a valid key but for a 2^-128 chance)
    randomBytes(secret_, 32);
    uint8_t pub[32];
    if (schnorrPubkey(secret_, pub)) {
      pubHex_ = toHex(pub, 32);
      ok_ = true;
    }
  }
}

NostrKey::NostrKey(const uint8_t secret[32]) {
  memcpy(secret_, secret, 32);
  uint8_t pub[32];
  if (schnorrPubkey(secret_, pub)) {
    pubHex_ = toHex(pub, 32);
    ok_ = true;
  }
}

std::string NostrKey::event(int kind, const std::string& tagsJson, const std::string& content, int64_t createdAt) const {
  std::string id = nostrEventId(pubHex_, createdAt, kind, tagsJson, content);
  uint8_t idb[32], aux[32], sig[64];
  fromHex(id, idb, 32);
  randomBytes(aux, 32);
  if (!schnorrSign(secret_, idb, 32, aux, sig)) return "";
  return "{\"id\":\"" + id + "\",\"pubkey\":\"" + pubHex_ + "\",\"created_at\":" + std::to_string(createdAt) +
         ",\"kind\":" + std::to_string(kind) + ",\"tags\":" + tagsJson + ",\"content\":" + nostrEscape(content) +
         ",\"sig\":\"" + toHex(sig, 64) + "\"}";
}

// ------------------------------------------------------------------ the link
NostrLink::NostrLink(const std::string& url, std::shared_ptr<const NostrKey> key, Handler h)
    : url_(url), key_(std::move(key)), onMessage(std::move(h)) {
  thread_ = std::thread([this] { run(); });
}

NostrLink::~NostrLink() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}

std::string NostrLink::problem() const {
  std::lock_guard<std::mutex> l(mu_);
  return problem_;
}

void NostrLink::setProblem(const std::string& p) {
  std::lock_guard<std::mutex> l(mu_);
  if (!p.empty() && p != problem_) logInfo("[nostr] %s: %s", url_.c_str(), p.c_str());
  problem_ = p;
}

void NostrLink::subscribe(const std::string& topic) {
  std::lock_guard<std::mutex> l(mu_);
  tags_[nostrTopicTag(topic)] = topic;
  subsDirty_ = true;
}

void NostrLink::publish(const std::string& topic, const std::vector<uint8_t>& payload) {
  if (!key_ || !key_->ok()) return;
  std::string tags = "[[\"t\",\"" + nostrTopicTag(topic) + "\"]]";
  std::string ev = key_->event(kNostrKind, tags, base64Encode(payload), (int64_t)time(nullptr));
  std::lock_guard<std::mutex> l(mu_);
  out_.push_back("[\"EVENT\"," + ev + "]");
  while (out_.size() > 64) out_.pop_front();
}

void NostrLink::handle(const std::string& msg, WebSocket& ws) {
  bool ok = false;
  const Json j = Json::parse(msg, &ok);
  if (!ok || j.type != Json::Arr || j.size() < 2) return;
  std::string t = j[0].str();
  if (t == "EVENT" && j.size() >= 3) {
    const Json& ev = j[2];
    if (ev["kind"].i() != kNostrKind) return;
    std::string topic;
    {
      std::lock_guard<std::mutex> l(mu_);
      for (auto& tag : ev["tags"].a) {
        if (tag[0].str() != "t") continue;
        auto it = tags_.find(tag[1].str());
        if (it != tags_.end()) topic = it->second;
      }
    }
    std::vector<uint8_t> payload;
    if (topic.empty() || !base64Decode(ev["content"].str(), payload)) return;
    if (onMessage) onMessage(topic, std::move(payload));
  } else if (t == "OK" && j.size() >= 3) {
    if (!j[2].boolean()) {
      std::string why = j[3].str();
      if (why.rfind("auth-required", 0) == 0) return;  // sent again once identified (AUTH below)
      setProblem("refused a note: " + why);
      if (notices_++ < 5) logInfo("[net] %s refused a note: %s", url_.c_str(), why.c_str());
    }
  } else if (t == "NOTICE") {
    if (notices_++ < 5) logInfo("[net] %s says: %s", url_.c_str(), j[1].str().c_str());
  } else if (t == "CLOSED") {
    std::string why = j[2].str();
    if (why.rfind("auth-required", 0) != 0) {
      setProblem("stopped listening: " + why);
      if (notices_++ < 5) logInfo("[net] %s stopped listening: %s", url_.c_str(), why.c_str());
    }
  } else if (t == "AUTH") {
    // NIP-42: identify with the session's throwaway key, then listen and send again
    std::string tags = "[[\"relay\"," + nostrEscape(url_) + "],[\"challenge\"," + nostrEscape(j[1].str()) + "]]";
    std::string ev = key_->event(22242, tags, "", (int64_t)time(nullptr));
    ws.sendText("[\"AUTH\"," + ev + "]");
    std::lock_guard<std::mutex> l(mu_);
    subsDirty_ = true;
    for (auto& r : recent_) out_.push_back(r.second);
    recent_.clear();
  }
}

void NostrLink::run() {
  int backoff = 1000;
  auto nap = [this](int ms) {
    for (int t = 0; t < ms && !stop_; t += 50) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  while (!stop_) {
    WebSocket ws;
    ws.setCancel(&stop_);  // (a stop doesn't wait out a connection attempt)
    if (!key_ || !key_->ok()) { setProblem("no key"); return; }
    if (!ws.open(url_, 10000)) {
      if (stop_) break;
      setProblem(ws.error());
      nap(backoff);
      backoff = std::min(backoff * 2, 30000);
      continue;
    }
    connected_ = true;
    setProblem("");
    double opened = nowSeconds(), lastPing = nowSeconds();
    {
      std::lock_guard<std::mutex> l(mu_);
      subsDirty_ = true;  // listen again on this connection
      subId_ = "tvx" + randomHex(6);
      notices_ = 0;
    }
    while (!stop_) {
      std::vector<std::string> send;
      {
        std::lock_guard<std::mutex> l(mu_);
        if (subsDirty_ && !tags_.empty()) {
          std::string list;
          for (auto& t : tags_) list += (list.empty() ? "\"" : ",\"") + t.first + "\"";
          send.push_back("[\"REQ\",\"" + subId_ + "\",{\"kinds\":[" + std::to_string(kNostrKind) + "],\"#t\":[" + list +
                         "],\"since\":" + std::to_string((int64_t)time(nullptr) - 60) + "}]");
          subsDirty_ = false;
        }
        double now = nowSeconds();
        while (!recent_.empty() && now - recent_.front().first > 10) recent_.pop_front();
        for (auto& e : out_) {
          send.push_back(e);
          recent_.push_back({now, e});
        }
        out_.clear();
      }
      bool ok = true;
      for (auto& m : send) ok = ok && ws.sendText(m);
      if (ok && nowSeconds() - lastPing > 30) {  // keeps the connection (and home routers) awake
        ok = ws.ping();
        lastPing = nowSeconds();
      }
      std::string m;
      int r = ok ? ws.recv(m, 50) : -1;
      if (r < 0) {
        setProblem(ws.error().empty() ? "connection lost" : ws.error());
        break;
      }
      if (r == 1) handle(m, ws);
    }
    connected_ = false;
    ws.close();
    if (nowSeconds() - opened > 60) backoff = 1000;  // it worked for a while: try again soon
    nap(backoff);
    backoff = std::min(backoff * 2, 30000);
  }
}
