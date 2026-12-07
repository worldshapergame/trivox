#include "net/crypto.h"
#include <chrono>
#include <mutex>
#include <random>
#include <thread>
#include <cstring>
#include <mbedtls/chachapoly.h>
#include "core/util.h"

namespace {
const char kAlphabet[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";  // 31 symbols
constexpr int kCodeLen = 8;
}  // namespace

void randomBytes(uint8_t* out, size_t n) {
  // an entropy pool stirred with SHA-256: the OS source, the clocks, the thread and a counter
  static std::mutex mu;
  static uint8_t pool[32];
  static uint64_t counter = 0;
  std::lock_guard<std::mutex> l(mu);
  std::random_device rd;
  size_t done = 0;
  while (done < n) {
    uint8_t buf[32 + 64];
    memcpy(buf, pool, 32);
    for (int i = 0; i < 8; i++) {
      uint32_t v = rd();
      memcpy(buf + 32 + i * 4, &v, 4);
    }
    uint64_t t1 = (uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count();
    uint64_t t2 = (uint64_t)std::chrono::system_clock::now().time_since_epoch().count();
    uint64_t th = (uint64_t)std::hash<std::thread::id>()(std::this_thread::get_id());
    uint64_t c = ++counter;
    memcpy(buf + 64, &t1, 8);
    memcpy(buf + 72, &t2, 8);
    memcpy(buf + 80, &th, 8);
    memcpy(buf + 88, &c, 8);
    uint8_t h[32];
    sha256(buf, sizeof(buf), h);
    sha256(h, 32, pool);  // the pool moves on; what is handed out cannot be traced back to it
    size_t k = std::min<size_t>(16, n - done);
    memcpy(out + done, h, k);
    done += k;
  }
}

std::string randomHex(size_t bytes) {
  std::vector<uint8_t> b(bytes);
  randomBytes(b.data(), bytes);
  return toHex(b.data(), bytes);
}

void hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t n, uint8_t out[32]) {
  uint8_t k[64] = {0};
  if (keyLen > 64) sha256(key, keyLen, k);
  else memcpy(k, key, keyLen);
  std::vector<uint8_t> inner(64 + n);
  for (int i = 0; i < 64; i++) inner[(size_t)i] = k[i] ^ 0x36;
  if (n) memcpy(inner.data() + 64, msg, n);
  uint8_t ih[32];
  sha256(inner.data(), inner.size(), ih);
  uint8_t outer[64 + 32];
  for (int i = 0; i < 64; i++) outer[i] = k[i] ^ 0x5c;
  memcpy(outer + 64, ih, 32);
  sha256(outer, sizeof(outer), out);
}

std::string newRoomCode() {
  std::string s;
  while ((int)s.size() < kCodeLen) {
    uint8_t b;
    randomBytes(&b, 1);
    if (b >= 31 * 8) continue;  // no bias
    s += kAlphabet[b % 31];
  }
  return s;
}

std::string normalizeRoomCode(const std::string& typed) {
  std::string s;
  for (char c : typed) {
    if (c == '-' || c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
    char u = (char)toupper((unsigned char)c);
    if (!strchr(kAlphabet, u) || u == 0) return "";
    s += u;
  }
  return (int)s.size() == kCodeLen ? s : "";
}

std::string formatRoomCode(const std::string& code) {
  if (code.size() != (size_t)kCodeLen) return code;
  return code.substr(0, 4) + "-" + code.substr(4);
}

RoomKeys roomKeys(const std::string& code) {
  RoomKeys k;
  // the key is stretched a little (every guess at a code costs some work)
  std::string seed = "trivox-room-key:" + code;
  uint8_t h[32];
  sha256(seed.data(), seed.size(), h);
  for (int i = 0; i < 4096; i++) {
    uint8_t buf[32 + 16];
    memcpy(buf, h, 32);
    memcpy(buf + 32, "trivox-stretch!!", 16);
    sha256(buf, sizeof(buf), h);
  }
  memcpy(k.key, h, 32);
  std::string ts = "trivox-room-topic:" + code;
  uint8_t th[32];
  sha256(ts.data(), ts.size(), th);
  k.topic = "trivox1/" + toHex(th, 10);
  return k;
}

static void keystreamXor(const uint8_t key[32], const uint8_t nonce[12], uint8_t* d, size_t n) {
  uint8_t blk[32 + 12 + 4];
  memcpy(blk, key, 32);
  memcpy(blk + 32, nonce, 12);
  uint8_t ks[32];
  for (size_t off = 0, ctr = 0; off < n; off += 32, ctr++) {
    uint32_t c = (uint32_t)ctr;
    memcpy(blk + 44, &c, 4);
    sha256(blk, sizeof(blk), ks);
    for (size_t i = 0; i < 32 && off + i < n; i++) d[off + i] ^= ks[i];
  }
}

std::vector<uint8_t> sealBox(const uint8_t key[32], const std::vector<uint8_t>& plain) {
  std::vector<uint8_t> out(12 + plain.size() + 16);
  randomBytes(out.data(), 12);
  memcpy(out.data() + 12, plain.data(), plain.size());
  keystreamXor(key, out.data(), out.data() + 12, plain.size());
  uint8_t mac[32];
  hmacSha256(key, 32, out.data(), 12 + plain.size(), mac);
  memcpy(out.data() + 12 + plain.size(), mac, 16);
  return out;
}

bool openBox(const uint8_t key[32], const std::vector<uint8_t>& box, std::vector<uint8_t>& plain) {
  if (box.size() < 28) return false;
  size_t n = box.size() - 28;
  uint8_t mac[32];
  hmacSha256(key, 32, box.data(), 12 + n, mac);
  uint8_t diff = 0;
  for (int i = 0; i < 16; i++) diff |= (uint8_t)(mac[i] ^ box[12 + n + (size_t)i]);
  if (diff) return false;
  plain.assign(box.begin() + 12, box.begin() + 12 + (long)n);
  keystreamXor(key, box.data(), plain.data(), n);
  return true;
}

// ------------------------------------------------------------------ LinkCipher
static bool iceCredentials(const std::string& sdp, std::string& out) {
  std::string ufrag, pwd;
  for (auto& line : strSplit(sdp, '\n')) {
    std::string l = strTrim(line);
    if (l.rfind("a=ice-ufrag:", 0) == 0) ufrag = l.substr(12);
    else if (l.rfind("a=ice-pwd:", 0) == 0) pwd = l.substr(10);
  }
  if (ufrag.empty() || pwd.size() < 16) return false;
  out = ufrag + ":" + pwd;
  return true;
}

bool LinkCipher::directionKey(const uint8_t roomKey[32], const std::string& fromSdp, const std::string& toSdp, uint8_t out[32]) {
  std::string from, to;
  if (!iceCredentials(fromSdp, from) || !iceCredentials(toSdp, to)) return false;
  std::string label = "trivox-link-1|" + from + "|" + to;
  hmacSha256(roomKey, 32, (const uint8_t*)label.data(), label.size(), out);
  return true;
}

bool LinkCipher::setKeys(const uint8_t roomKey[32], const std::string& localSdp, const std::string& remoteSdp) {
  uint8_t s[32], r[32];
  if (!directionKey(roomKey, localSdp, remoteSdp, s) || !directionKey(roomKey, remoteSdp, localSdp, r)) return false;
  std::lock_guard<std::mutex> l(mu_);
  if (ready_) return false;  // once per connection: the same keys again would start the counters (nonces) over
  memcpy(send_, s, 32);
  memcpy(recv_, r, 32);
  sent_ = top_ = seen_ = 0;
  ready_ = true;
  return true;
}

bool LinkCipher::ready() const {
  std::lock_guard<std::mutex> l(mu_);
  return ready_;
}

static void linkNonce(uint64_t ctr, uint8_t nonce[12]) {
  memset(nonce, 0, 12);
  for (int i = 0; i < 8; i++) nonce[4 + i] = (uint8_t)(ctr >> (8 * i));
}

size_t LinkCipher::seal(uint8_t type, const uint8_t* p, size_t n, uint8_t* out) {
  std::lock_guard<std::mutex> l(mu_);
  if (!ready_ || sent_ == UINT64_MAX) return 0;
  uint64_t ctr = sent_++;
  out[0] = type;
  for (int i = 0; i < 8; i++) out[1 + i] = (uint8_t)(ctr >> (8 * i));
  uint8_t nonce[12];
  linkNonce(ctr, nonce);
  mbedtls_chachapoly_context c;
  mbedtls_chachapoly_init(&c);
  int rc = mbedtls_chachapoly_setkey(&c, send_);
  if (rc == 0) rc = mbedtls_chachapoly_encrypt_and_tag(&c, n, nonce, out, 9, p, out + 9, out + 9 + n);
  mbedtls_chachapoly_free(&c);
  return rc == 0 ? n + kOverhead : 0;
}

bool LinkCipher::open(const uint8_t* d, size_t n, uint8_t& type, std::vector<uint8_t>& plain) {
  if (n < kOverhead) return false;
  uint64_t ctr = 0;
  for (int i = 0; i < 8; i++) ctr |= (uint64_t)d[1 + i] << (8 * i);
  std::lock_guard<std::mutex> l(mu_);
  if (!ready_ || ctr == UINT64_MAX) return false;
  // already seen, or too old to tell
  if (ctr < top_ && (top_ - 1 - ctr >= 64 || (seen_ >> (top_ - 1 - ctr) & 1))) return false;
  size_t m = n - kOverhead;
  plain.resize(m);
  uint8_t nonce[12];
  linkNonce(ctr, nonce);
  mbedtls_chachapoly_context c;
  mbedtls_chachapoly_init(&c);
  int rc = mbedtls_chachapoly_setkey(&c, recv_);
  if (rc == 0) rc = mbedtls_chachapoly_auth_decrypt(&c, m, nonce, d, 9, d + n - 16, d + 9, plain.data());
  mbedtls_chachapoly_free(&c);
  if (rc != 0) { plain.clear(); return false; }
  if (ctr >= top_) {
    uint64_t shift = ctr + 1 - top_;
    seen_ = shift >= 64 ? 0 : seen_ << shift;
    seen_ |= 1;
    top_ = ctr + 1;
  } else {
    seen_ |= (uint64_t)1 << (top_ - 1 - ctr);
  }
  type = d[0];
  return true;
}

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64Encode(const std::vector<uint8_t>& d) {
  std::string s;
  size_t i = 0;
  for (; i + 2 < d.size(); i += 3) {
    uint32_t v = (uint32_t)d[i] << 16 | (uint32_t)d[i + 1] << 8 | d[i + 2];
    s += kB64[v >> 18]; s += kB64[(v >> 12) & 63]; s += kB64[(v >> 6) & 63]; s += kB64[v & 63];
  }
  if (i + 1 == d.size()) {
    uint32_t v = (uint32_t)d[i] << 16;
    s += kB64[v >> 18]; s += kB64[(v >> 12) & 63]; s += "==";
  } else if (i + 2 == d.size()) {
    uint32_t v = (uint32_t)d[i] << 16 | (uint32_t)d[i + 1] << 8;
    s += kB64[v >> 18]; s += kB64[(v >> 12) & 63]; s += kB64[(v >> 6) & 63]; s += '=';
  }
  return s;
}
bool base64Decode(const std::string& s, std::vector<uint8_t>& out) {
  out.clear();
  uint32_t v = 0;
  int bits = 0;
  for (char c : s) {
    if (c == '=' || c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
    const char* p = strchr(kB64, c);
    if (!p || !c) return false;
    v = (v << 6) | (uint32_t)(p - kB64);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((uint8_t)(v >> bits));
    }
  }
  return true;
}
