#include "world/chunk.h"
#include <unordered_map>
#include <algorithm>

void PalettedStorage::grow(int newBits) {
  std::vector<uint64_t> nd(((size_t)CS3 * newBits + 63) / 64 + 1, 0);
  if (bits_ == 0) {
    bits_ = newBits;
    data_.swap(nd);
    return;  // all indices 0
  }
  std::vector<uint32_t> idx(CS3);
  for (int i = 0; i < CS3; i++) idx[i] = readIdx(i);
  bits_ = newBits;
  data_.swap(nd);
  for (int i = 0; i < CS3; i++) writeIdx(i, idx[i]);
}

void PalettedStorage::set(int i, uint32_t v) {
  if (bits_ == 0 && palette_[0] == v) return;
  uint32_t pi = 0;
  auto it = std::find(palette_.begin(), palette_.end(), v);
  if (it != palette_.end()) pi = (uint32_t)(it - palette_.begin());
  else {
    pi = (uint32_t)palette_.size();
    palette_.push_back(v);
    int need = 1;
    while ((1u << need) < palette_.size()) need++;
    if (need > bits_) grow(need);
  }
  if (bits_ == 0) return;
  writeIdx(i, pi);
}

void PalettedStorage::decode(uint32_t* dst) const {
  if (bits_ == 0) { std::fill(dst, dst + CS3, palette_[0]); return; }
  for (int i = 0; i < CS3; i++) dst[i] = palette_[readIdx(i)];
}

void PalettedStorage::encode(const uint32_t* src) {
  std::vector<uint32_t> pal;
  std::unordered_map<uint32_t, uint32_t> map;
  std::vector<uint32_t> idx(CS3);
  for (int i = 0; i < CS3; i++) {
    auto it = map.find(src[i]);
    if (it == map.end()) { it = map.emplace(src[i], (uint32_t)pal.size()).first; pal.push_back(src[i]); }
    idx[i] = it->second;
  }
  palette_ = pal;
  if (pal.size() == 1) { bits_ = 0; data_.clear(); return; }
  int need = 1;
  while ((1u << need) < pal.size()) need++;
  bits_ = need;
  data_.assign(((size_t)CS3 * bits_ + 63) / 64 + 1, 0);
  for (int i = 0; i < CS3; i++) writeIdx(i, idx[i]);
}
