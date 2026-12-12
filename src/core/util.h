#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <cstdarg>

#define TRIVOX_NAME "Trivox"
#define TRIVOX_VERSION "0.1.0"
#define TRIVOX_PROTOCOL 12

void logInfo(const char* fmt, ...);
void logError(const char* fmt, ...);
// The game's log as it happens: what logInfo and logError print, chat, the commands run and what they said, what
// players do (blocks broken and placed, who came and went, who went into which zone) and the behaviours that ran.
// The last 20,000 lines stay in memory for mods (game.log) and the AI, which can wake on any of them. Any thread.
struct LogEntry {
  uint64_t seq = 0;  // 1, 2, 3... in order
  double t = 0;      // nowSeconds()
  std::string kind, text;
};
void eventLog(const std::string& kind, const std::string& text);
// the lines after number `since` (at most max of them, the oldest first); the number of the last line there is
uint64_t eventLogSince(uint64_t since, std::vector<LogEntry>& out, size_t max = 1000);
double nowSeconds();
// The processor time the calling thread has had (seconds): what a piece of work took of a core, without the time other
// threads had it meanwhile. Where the system does not tell, the time passed (nowSeconds).
double threadCpuSeconds();

std::string strFormat(const char* fmt, ...);
std::vector<std::string> strSplit(const std::string& s, char sep);
std::string strLower(std::string s);
bool strEndsWith(const std::string& s, const std::string& suffix);
std::string strTrim(const std::string& s);

// file helpers (UTF-8 paths)
bool readFile(const std::string& path, std::vector<uint8_t>& out);
bool readTextFile(const std::string& path, std::string& out);
bool writeFile(const std::string& path, const void* data, size_t size);
bool writeTextFile(const std::string& path, const std::string& s);
bool makeDirs(const std::string& path);
bool fileExists(const std::string& path);
bool removeTree(const std::string& path);
std::vector<std::string> listDir(const std::string& path, bool dirsOnly = false);
std::string pathJoin(const std::string& a, const std::string& b);
std::string pathFilename(const std::string& p);
// the name of a file the player picked (on Android a content:// address, whose name the system is asked for: "" when
// it does not say)
std::string pickedFileName(const std::string& path);

// Compression via miniz (zlib format)
std::vector<uint8_t> compressBytes(const uint8_t* data, size_t n, int level = 6);
bool decompressBytes(const uint8_t* data, size_t n, std::vector<uint8_t>& out, size_t expected = 0);

// Hashing
uint64_t hash64(const void* data, size_t n, uint64_t seed = 0);
inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ull; x ^= x >> 27; x *= 0x94d049bb133111ebull; x ^= x >> 31;
  return x;
}
inline uint32_t hash3i(int x, int y, int z, uint32_t seed) {
  uint64_t h = mix64(((uint64_t)(uint32_t)x * 0x8da6b343ull) ^ ((uint64_t)(uint32_t)y * 0xd8163841ull) ^
                     ((uint64_t)(uint32_t)z * 0xcb1ab31full) ^ ((uint64_t)seed << 32));
  return (uint32_t)(h ^ (h >> 32));
}
void sha256(const void* data, size_t n, uint8_t out[32]);
std::string toHex(const uint8_t* d, size_t n);

// Fast deterministic RNG (xorshift-based)
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed = 1) : s(mix64(seed + 0x9E3779B97F4A7C15ull)) { if (!s) s = 1; }
  uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
  uint32_t nextu() { return (uint32_t)(next() >> 32); }
  float nextf() { return (float)(nextu() >> 8) * (1.0f / 16777216.0f); }
  double nextd() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
  int range(int lo, int hiExclusive) { return lo + (int)(nextu() % (uint32_t)(hiExclusive - lo)); }
};

// Byte buffer serialization (little-endian everywhere)
struct ByteWriter {
  std::vector<uint8_t> buf;
  void u8(uint8_t v) { buf.push_back(v); }
  void u16(uint16_t v) { u8(v & 255); u8(v >> 8); }
  void u32(uint32_t v) { u16(v & 0xffff); u16(v >> 16); }
  void u64(uint64_t v) { u32((uint32_t)v); u32((uint32_t)(v >> 32)); }
  void i32(int32_t v) { u32((uint32_t)v); }
  void f32(float v) { uint32_t u; memcpy(&u, &v, 4); u32(u); }
  void varu(uint64_t v) { while (v >= 0x80) { u8((uint8_t)(v | 0x80)); v >>= 7; } u8((uint8_t)v); }
  void str(const std::string& s) { varu(s.size()); bytes(s.data(), s.size()); }
  void bytes(const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; buf.insert(buf.end(), b, b + n); }
  void blob(const std::vector<uint8_t>& v) { varu(v.size()); bytes(v.data(), v.size()); }
};
struct ByteReader {
  const uint8_t* p; size_t n; size_t pos = 0; bool err = false;
  ByteReader(const uint8_t* d, size_t sz) : p(d), n(sz) {}
  explicit ByteReader(const std::vector<uint8_t>& v) : p(v.data()), n(v.size()) {}
  bool has(size_t k) { if (pos + k > n) { err = true; return false; } return true; }
  uint8_t u8() { return has(1) ? p[pos++] : 0; }
  uint16_t u16() { uint16_t a = u8(); return a | (uint16_t)(u8() << 8); }
  uint32_t u32() { uint32_t a = u16(); return a | ((uint32_t)u16() << 16); }
  uint64_t u64() { uint64_t a = u32(); return a | ((uint64_t)u32() << 32); }
  int32_t i32() { return (int32_t)u32(); }
  float f32() { uint32_t u = u32(); float f; memcpy(&f, &u, 4); return f; }
  uint64_t varu() { uint64_t v = 0; int sh = 0; while (true) { uint8_t b = u8(); v |= (uint64_t)(b & 0x7f) << sh; if (!(b & 0x80) || err || sh > 63) break; sh += 7; } return v; }
  std::string str() { size_t l = (size_t)varu(); if (!has(l)) return {}; std::string s((const char*)p + pos, l); pos += l; return s; }
  std::vector<uint8_t> blob() { size_t l = (size_t)varu(); if (!has(l)) return {}; std::vector<uint8_t> v(p + pos, p + pos + l); pos += l; return v; }
  void bytes(void* out, size_t k) { if (!has(k)) return; memcpy(out, p + pos, k); pos += k; }
};

// Embedded data (base mod) access
const uint8_t* embeddedFile(const std::string& path, size_t* size);
std::vector<std::string> embeddedList(const std::string& prefix);
