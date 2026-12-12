#include "core/util.h"
#include <SDL3/SDL.h>
#include <miniz.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <deque>
#include <mutex>
#if defined(__ANDROID__)
#include <jni.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

namespace fs = std::filesystem;

void logInfo(const char* fmt, ...) {
  char buf[2048];
  va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  SDL_Log("%s", buf);
  eventLog("info", buf);
}
void logError(const char* fmt, ...) {
  char buf[2048];
  va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", buf);
  eventLog("error", buf);
}
namespace {
std::mutex g_logMu;
std::deque<LogEntry> g_log;
uint64_t g_logSeq = 0;
}  // namespace
void eventLog(const std::string& kind, const std::string& text) {
  LogEntry e;
  e.t = nowSeconds();
  e.kind = kind;
  e.text = text.size() > 4000 ? text.substr(0, 4000) + "..." : text;
  std::lock_guard<std::mutex> lk(g_logMu);
  e.seq = ++g_logSeq;
  g_log.push_back(std::move(e));
  while (g_log.size() > 20000) g_log.pop_front();
}
uint64_t eventLogSince(uint64_t since, std::vector<LogEntry>& out, size_t max) {
  std::lock_guard<std::mutex> lk(g_logMu);
  if (g_log.empty()) return g_logSeq;
  uint64_t first = g_log.front().seq;
  size_t k = since + 1 > first ? (size_t)(since + 1 - first) : 0;
  for (; k < g_log.size() && out.size() < max; k++) out.push_back(g_log[k]);
  return g_logSeq;
}
double nowSeconds() { return (double)SDL_GetTicksNS() * 1e-9; }
double threadCpuSeconds() {
#if defined(_WIN32)
  FILETIME made, ended, kernel, user;  // (in steps of 100 ns, counted in the system's ticks)
  if (GetThreadTimes(GetCurrentThread(), &made, &ended, &kernel, &user))
    return (double)((((uint64_t)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) +
                    (((uint64_t)user.dwHighDateTime << 32) | user.dwLowDateTime)) * 1e-7;
#elif defined(CLOCK_THREAD_CPUTIME_ID)
  timespec ts;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
  return nowSeconds();
}

std::string strFormat(const char* fmt, ...) {
  char buf[4096];
  va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  return buf;
}
std::vector<std::string> strSplit(const std::string& s, char sep) {
  std::vector<std::string> r; std::string cur;
  for (char c : s) { if (c == sep) { r.push_back(cur); cur.clear(); } else cur += c; }
  r.push_back(cur);
  return r;
}
std::string strLower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
bool strEndsWith(const std::string& s, const std::string& suf) {
  return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}
std::string strTrim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}

static fs::path u8path(const std::string& p) { return fs::path((const char8_t*)p.c_str()); }

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  // SDL_IOStream handles Android assets/content URIs as well as normal files
  SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
  if (!io) return false;
  Sint64 sz = SDL_GetIOSize(io);
  if (sz < 0) {
    // (a size nobody knows: a file a phone's picker gives from a cloud drive or another app) read to the end
    out.clear();
    uint8_t buf[65536];
    for (;;) {
      size_t n = SDL_ReadIO(io, buf, sizeof(buf));
      out.insert(out.end(), buf, buf + n);
      if (n < sizeof(buf)) break;
    }
    bool ok = SDL_GetIOStatus(io) == SDL_IO_STATUS_EOF || SDL_GetIOStatus(io) == SDL_IO_STATUS_READY;
    SDL_CloseIO(io);
    return ok;
  }
  out.resize((size_t)sz);
  size_t got = sz ? SDL_ReadIO(io, out.data(), (size_t)sz) : 0;
  SDL_CloseIO(io);
  return got == (size_t)sz;
}
bool readTextFile(const std::string& path, std::string& out) {
  std::vector<uint8_t> b;
  if (!readFile(path, b)) return false;
  out.assign((const char*)b.data(), b.size());
  return true;
}
bool writeFile(const std::string& path, const void* data, size_t size) {
  std::string tmp = path + ".tmp";
  SDL_IOStream* io = SDL_IOFromFile(tmp.c_str(), "wb");
  if (!io) return false;
  bool ok = SDL_WriteIO(io, data, size) == size;
  ok = SDL_CloseIO(io) && ok;
  if (!ok) return false;
  std::error_code ec;
  fs::rename(u8path(tmp), u8path(path), ec);
  if (ec) { fs::remove(u8path(path), ec); fs::rename(u8path(tmp), u8path(path), ec); }
  return !ec;
}
bool writeTextFile(const std::string& path, const std::string& s) { return writeFile(path, s.data(), s.size()); }
bool makeDirs(const std::string& path) { std::error_code ec; fs::create_directories(u8path(path), ec); return !ec; }
bool fileExists(const std::string& path) { std::error_code ec; return fs::exists(u8path(path), ec); }
bool removeTree(const std::string& path) { std::error_code ec; fs::remove_all(u8path(path), ec); return !ec; }
std::vector<std::string> listDir(const std::string& path, bool dirsOnly) {
  std::vector<std::string> r;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(u8path(path), ec)) {
    if (dirsOnly && !e.is_directory()) continue;
    auto u = e.path().filename().u8string();
    r.emplace_back((const char*)u.c_str());
  }
  std::sort(r.begin(), r.end());
  return r;
}
std::string pathJoin(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  char last = a.back();
  if (last == '/' || last == '\\') return a + b;
  return a + "/" + b;
}
std::string pathFilename(const std::string& p) {
  size_t i = p.find_last_of("/\\");
  return i == std::string::npos ? p : p.substr(i + 1);
}

std::string pickedFileName(const std::string& path) {
#if defined(__ANDROID__)
  if (path.compare(0, 10, "content://") == 0) {
    // TrivoxActivity.displayName asks the content resolver (SDL's picker only gives the address)
    std::string name;
    JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
    jobject activity = env ? (jobject)SDL_GetAndroidActivity() : nullptr;
    if (env && activity && env->PushLocalFrame(16) == 0) {
      jclass cls = env->GetObjectClass(activity);
      jmethodID m = env->GetStaticMethodID(cls, "displayName", "(Landroid/app/Activity;Ljava/lang/String;)Ljava/lang/String;");
      if (env->ExceptionCheck() || !m) {
        env->ExceptionClear();
      } else {
        jstring r = (jstring)env->CallStaticObjectMethod(cls, m, activity, env->NewStringUTF(path.c_str()));
        if (env->ExceptionCheck()) env->ExceptionClear();
        else if (r) {
          const char* c = env->GetStringUTFChars(r, nullptr);
          if (c) name = c;
          if (c) env->ReleaseStringUTFChars(r, c);
        }
      }
      env->PopLocalFrame(nullptr);
    }
    if (activity) env->DeleteLocalRef(activity);
    return pathFilename(name);
  }
#endif
  return pathFilename(path);
}

std::vector<uint8_t> compressBytes(const uint8_t* data, size_t n, int level) {
  mz_ulong bound = mz_compressBound((mz_ulong)n);
  std::vector<uint8_t> out(bound + 4);
  out[0] = n & 255; out[1] = (n >> 8) & 255; out[2] = (n >> 16) & 255; out[3] = (n >> 24) & 255;
  mz_ulong dl = bound;
  if (mz_compress2(out.data() + 4, &dl, data, (mz_ulong)n, level) != MZ_OK) return {};
  out.resize(dl + 4);
  return out;
}
bool decompressBytes(const uint8_t* data, size_t n, std::vector<uint8_t>& out, size_t) {
  if (n < 4) return false;
  size_t sz = data[0] | (data[1] << 8) | (data[2] << 16) | ((size_t)data[3] << 24);
  if (sz > (256u << 20)) return false;
  out.resize(sz);
  mz_ulong dl = (mz_ulong)sz;
  if (mz_uncompress(out.data(), &dl, data + 4, (mz_ulong)(n - 4)) != MZ_OK) return false;
  return dl == sz;
}

uint64_t hash64(const void* data, size_t n, uint64_t seed) {
  // FNV-1a 64 then avalanche
  const uint8_t* p = (const uint8_t*)data;
  uint64_t h = 0xcbf29ce484222325ull ^ seed;
  for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ull; }
  return mix64(h);
}

// ---- SHA-256 (public domain style implementation)
namespace {
const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
void sha256Block(uint32_t h[8], const uint8_t* b) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
    uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
    uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
    uint32_t t2 = S0 + mj;
    hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
  }
  h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}
}  // namespace

void sha256(const void* data, size_t n, uint8_t out[32]) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const uint8_t* p = (const uint8_t*)data;
  size_t i = 0;
  for (; i + 64 <= n; i += 64) sha256Block(h, p + i);
  uint8_t tail[128] = {0};
  size_t rem = n - i;
  memcpy(tail, p + i, rem);
  tail[rem] = 0x80;
  size_t tl = (rem + 9 <= 64) ? 64 : 128;
  uint64_t bits = (uint64_t)n * 8;
  for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
  sha256Block(h, tail);
  if (tl == 128) sha256Block(h, tail + 64);
  for (int k = 0; k < 8; k++) {
    out[k * 4] = h[k] >> 24; out[k * 4 + 1] = h[k] >> 16; out[k * 4 + 2] = h[k] >> 8; out[k * 4 + 3] = h[k];
  }
}
std::string toHex(const uint8_t* d, size_t n) {
  static const char* hx = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) { s += hx[d[i] >> 4]; s += hx[d[i] & 15]; }
  return s;
}

struct EmbeddedFile { const char* path; const unsigned char* data; size_t size; };
extern const EmbeddedFile g_embeddedFiles[];

const uint8_t* embeddedFile(const std::string& path, size_t* size) {
  for (const EmbeddedFile* f = g_embeddedFiles; f->path; f++)
    if (path == f->path) { if (size) *size = f->size; return f->data; }
  return nullptr;
}
std::vector<std::string> embeddedList(const std::string& prefix) {
  std::vector<std::string> r;
  for (const EmbeddedFile* f = g_embeddedFiles; f->path; f++)
    if (std::string(f->path).rfind(prefix, 0) == 0) r.push_back(f->path);
  return r;
}
