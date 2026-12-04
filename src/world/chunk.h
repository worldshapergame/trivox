#pragma once
// Cubic 32^3 chunks with palette compression (local palette + bit-packed indices).
#include <vector>
#include <mutex>
#include <atomic>
#include <memory>
#include <cstdint>
#include "core/math.h"

constexpr int CS = 32;
constexpr int CS_BITS = 5;
constexpr int CS2 = CS * CS;
constexpr int CS3 = CS * CS * CS;
inline int cidx(int x, int y, int z) { return (y << (2 * CS_BITS)) | (z << CS_BITS) | x; }

class PalettedStorage {
 public:
  PalettedStorage() { palette_.push_back(0); }
  uint32_t get(int i) const {
    if (bits_ == 0) return palette_[0];
    uint32_t pi = readIdx(i);
    return palette_[pi];
  }
  void set(int i, uint32_t v);
  void fill(uint32_t v) { palette_.assign(1, v); bits_ = 0; data_.clear(); }
  bool uniform() const { return bits_ == 0; }
  uint32_t uniformValue() const { return palette_[0]; }
  // bulk decode into dst[CS3]
  void decode(uint32_t* dst) const;
  void encode(const uint32_t* src);  // rebuild from full array (compacts palette)
  const std::vector<uint32_t>& palette() const { return palette_; }
  size_t memoryBytes() const { return palette_.size() * 4 + data_.size() * 8; }

 private:
  uint32_t readIdx(int i) const {
    size_t bit = (size_t)i * bits_;
    size_t w = bit >> 6, o = bit & 63;
    uint64_t v = data_[w] >> o;
    if (o + bits_ > 64) v |= data_[w + 1] << (64 - o);
    return (uint32_t)(v & ((1ull << bits_) - 1));
  }
  void writeIdx(int i, uint32_t pi) {
    size_t bit = (size_t)i * bits_;
    size_t w = bit >> 6, o = bit & 63;
    uint64_t mask = ((1ull << bits_) - 1);
    data_[w] = (data_[w] & ~(mask << o)) | ((uint64_t)pi << o);
    if (o + bits_ > 64) {
      int spill = (int)(o + bits_ - 64);
      uint64_t m2 = (1ull << spill) - 1;
      data_[w + 1] = (data_[w + 1] & ~m2) | ((uint64_t)pi >> (bits_ - spill));
    }
  }
  void grow(int newBits);
  std::vector<uint32_t> palette_;
  std::vector<uint64_t> data_;
  int bits_ = 0;
};

enum class ChunkStage : uint8_t { Empty = 0, Generating, Ready };

struct Chunk {
  ivec3 pos;  // chunk coordinates
  PalettedStorage blocks;
  mutable std::mutex mu;
  std::atomic<ChunkStage> stage{ChunkStage::Empty};
  std::atomic<uint32_t> version{0};    // bumped on every edit (used by mesher / lighting / network)
  bool modified = false;               // differs from generator output (must be saved)
  bool dirtySave = false;
  std::atomic<bool> meshQueued{false};
  std::atomic<bool> needsMesh{false};
  uint32_t meshedVersion = 0;
  // light occlusion bitsets, read lock-free by lighting threads: occ = the cell has light-blocking geometry,
  // occFull = that geometry is a full opaque cube (no exact shape test needed), tint = light passing through takes
  // a colour (glass, water; SF_TINT)
  std::unique_ptr<std::atomic<uint64_t>[]> occ, occFull, tint;
  std::atomic<int> occCount{0};
  std::vector<uint16_t> emitters;     // local indices of emissive cells (guarded by mu)
  double lastTouched = 0;

  uint32_t get(int x, int y, int z) const { return blocks.get(cidx(x, y, z)); }
  bool occluded(int i) const {
    const auto* o = occ.get();
    return o && ((o[i >> 6].load(std::memory_order_relaxed) >> (i & 63)) & 1);
  }
  bool occludedFull(int i) const {
    const auto* o = occFull.get();
    return o && ((o[i >> 6].load(std::memory_order_relaxed) >> (i & 63)) & 1);
  }
  bool tinted(int i) const {
    const auto* o = tint.get();
    return o && ((o[i >> 6].load(std::memory_order_relaxed) >> (i & 63)) & 1);
  }
  static void setBit(std::unique_ptr<std::atomic<uint64_t>[]>& bits, int i, bool v) {
    if (!bits) {
      if (!v) return;
      auto* arr = new std::atomic<uint64_t>[CS3 / 64];
      for (int k = 0; k < CS3 / 64; k++) arr[k].store(0, std::memory_order_relaxed);
      bits.reset(arr);
    }
    uint64_t bit = 1ull << (i & 63);
    if (v) bits[i >> 6].fetch_or(bit, std::memory_order_relaxed);
    else bits[i >> 6].fetch_and(~bit, std::memory_order_relaxed);
  }
  // flags: BlockState flags of the new state (SF_SOLID_LIGHT 1 / SF_FULL_OPAQUE 2 / SF_TINT 256)
  void setOcc(int i, uint32_t flags) {
    setBit(occ, i, (flags & 1u) != 0);
    setBit(occFull, i, (flags & 3u) == 3u);
    setBit(tint, i, (flags & 256u) != 0);
  }
};
