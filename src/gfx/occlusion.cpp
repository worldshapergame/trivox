#include "gfx/occlusion.h"
#include <algorithm>
#include "gfx/renderer.h"
#include "mesh/mesher.h"
#include "world/chunk.h"
#include "core/util.h"

void Occlusion::set(ivec3 c, uint16_t conn) {
  bool fresh = conn_.find(c) == conn_.end();
  conn_[c] = conn;
  if (fresh && !boundsDirty_) {
    if (conn_.size() == 1) {
      boundLo_ = boundHi_ = c;
    } else {
      boundLo_ = ivec3(std::min(boundLo_.x, c.x), std::min(boundLo_.y, c.y), std::min(boundLo_.z, c.z));
      boundHi_ = ivec3(std::max(boundHi_.x, c.x), std::max(boundHi_.y, c.y), std::max(boundHi_.z, c.z));
    }
  }
}

void Occlusion::erase(ivec3 c) {
  if (conn_.erase(c)) boundsDirty_ = true;
}

void Occlusion::update(const Camera& cam, bool on) {
  on_ = on;
  reached_ = 0;
  ms_ = 0;
  if (!on) return;
  double t0 = nowSeconds();
  ivec3 cc(ifloor(cam.pos.x) >> CS_BITS, ifloor(cam.pos.y) >> CS_BITS, ifloor(cam.pos.z) >> CS_BITS);
  if (boundsDirty_) {
    boundsDirty_ = false;
    bool first = true;
    for (auto& kv : conn_) {
      ivec3 c = kv.first;
      if (first) { boundLo_ = boundHi_ = c; first = false; continue; }
      boundLo_ = ivec3(std::min(boundLo_.x, c.x), std::min(boundLo_.y, c.y), std::min(boundLo_.z, c.z));
      boundHi_ = ivec3(std::max(boundHi_.x, c.x), std::max(boundHi_.y, c.y), std::max(boundHi_.z, c.z));
    }
    if (first) boundLo_ = boundHi_ = cc;
  }
  // the search box: every meshed chunk plus a margin, and the camera
  lo_ = ivec3(std::min(boundLo_.x - 1, cc.x), std::min(boundLo_.y - 1, cc.y), std::min(boundLo_.z - 1, cc.z));
  ivec3 hi(std::max(boundHi_.x + 1, cc.x), std::max(boundHi_.y + 1, cc.y), std::max(boundHi_.z + 1, cc.z));
  dim_ = hi - lo_ + ivec3(1, 1, 1);
  size_t n = (size_t)dim_.x * dim_.y * dim_.z;
  if (dim_.x > 512 || dim_.y > 512 || dim_.z > 512 || n > (1u << 21)) {  // camera far outside the world: draw everything
    on_ = false;
    return;
  }
  vis_.assign(n, 0);
  dirs_.assign(n, 0);
  grid_.assign(n, CONN_ALL);
  for (auto& kv : conn_) {
    ivec3 r = kv.first - lo_;
    grid_[((size_t)r.y * dim_.z + r.z) * dim_.x + r.x] = kv.second;
  }
  from_.assign(n, 7);
  queue_.clear();
  ivec3 rs = cc - lo_;
  uint32_t s0 = (uint32_t)(((size_t)rs.y * dim_.z + rs.z) * dim_.x + rs.x);
  vis_[s0] = 1;
  queue_.push_back(s0);
  const int sy = dim_.x * dim_.z;
  const int step[6] = {1, -1, sy, -sy, dim_.x, -dim_.x};
  for (size_t qi = 0; qi < queue_.size(); qi++) {
    uint32_t i = queue_[qi];
    ivec3 r((int)(i % (uint32_t)dim_.x), (int)(i / (uint32_t)sy), (int)((i / (uint32_t)dim_.x) % (uint32_t)dim_.z));
    uint16_t cn = grid_[i];
    int from = from_[i];
    uint8_t moved = dirs_[i];
    for (int d = 0; d < 6; d++) {
      if (moved & (1 << (d ^ 1))) continue;                  // never back against a direction already taken
      if (from < 6 && !connected(cn, from, d)) continue;   // the way out must connect to the way in
      ivec3 q = r + DIRS[d];
      if (q.x < 0 || q.y < 0 || q.z < 0 || q.x >= dim_.x || q.y >= dim_.y || q.z >= dim_.z) continue;
      uint32_t j = (uint32_t)((int)i + step[d]);
      if (vis_[j]) continue;
      vec3 mn = ((q + lo_) * CS).f() - cam.pos, mx = mn + vec3(CS, CS, CS);
      if (!cam.frustum.boxVisible(mn - vec3(1, 1, 1), mx + vec3(1, 1, 1))) continue;
      vis_[j] = 1;
      from_[j] = (uint8_t)(d ^ 1);
      dirs_[j] = (uint8_t)(moved | (1 << d));
      queue_.push_back(j);
    }
  }
  reached_ = (int)queue_.size();
  ms_ = (nowSeconds() - t0) * 1000.0;
}
