#pragma once
// Cave culling: which chunks the camera can see through open space.
//
// The mesher records, per chunk, which pairs of its six faces are joined by open cells (anything but full opaque
// cubes). Each frame a breadth-first search starts at the camera's chunk and steps to a neighbour only
//  * through a face the current chunk connects to the face it was entered by,
//  * never back against a direction it already moved in (so a path cannot wind around behind rock),
//  * into chunks inside the view frustum.
// Chunks the search never reaches are hidden behind solid ground: they are neither drawn nor lit in detail.
// Chunks with no record yet (not meshed, or all air) count as open, so nothing is ever culled by mistake.
#include <unordered_map>
#include <vector>
#include <cstdint>
#include "core/math.h"

struct Camera;

class Occlusion {
 public:
  void set(ivec3 c, uint16_t conn);
  void erase(ivec3 c);
  void clear() { conn_.clear(); boundsDirty_ = true; }
  // forget chunks that are no longer loaded
  template <class F> void retain(F keep) {
    for (auto it = conn_.begin(); it != conn_.end();)
      if (keep(it->first)) ++it;
      else { it = conn_.erase(it); boundsDirty_ = true; }
  }
  // run the search; when off, every chunk counts as visible
  void update(const Camera& cam, bool on);
  bool visible(ivec3 c) const {
    if (!on_) return true;
    ivec3 r = c - lo_;
    if (r.x < 0 || r.y < 0 || r.z < 0 || r.x >= dim_.x || r.y >= dim_.y || r.z >= dim_.z) return false;
    return vis_[((size_t)r.y * dim_.z + r.z) * dim_.x + r.x] != 0;
  }
  bool on() const { return on_; }
  int reached() const { return reached_; }   // chunks the last search reached (meshed or not)
  double searchMs() const { return ms_; }   // time the last search took

 private:
  std::unordered_map<ivec3, uint16_t, IVec3Hash> conn_;
  ivec3 lo_{0, 0, 0}, dim_{0, 0, 0};
  ivec3 boundLo_{0, 0, 0}, boundHi_{0, 0, 0};
  bool boundsDirty_ = true;
  std::vector<uint8_t> vis_;         // 1 when reached
  std::vector<uint16_t> grid_;       // conn per chunk in the search box
  std::vector<uint32_t> queue_;
  std::vector<uint8_t> dirs_;        // directions moved to reach a chunk
  std::vector<uint8_t> from_;        // the face it was entered by (7: the camera's chunk)
  bool on_ = true;
  int reached_ = 0;
  double ms_ = 0;
};
