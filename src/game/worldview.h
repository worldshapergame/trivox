#pragma once
// Connects the world, the rigid bodies, the mesher, the renderer and the lighting system:
// schedules chunk / body meshing on worker threads and uploads the results on the main thread.
#include <atomic>
#include <memory>
#include <unordered_set>
#include <unordered_map>
#include "world/world.h"
#include "gfx/renderer.h"
#include "light/lighting.h"
#include "phys/bodies.h"
#include "gfx/occlusion.h"

class WorldView {
 public:
  void init(World* w, Renderer* r, Lighting* l, Bodies* b, Occlusion* occ);
  void shutdown();  // waits for in-flight jobs, drops GPU data
  void update(vec3 cam, int radiusChunks);
  int pending() const { return inflight_.load(); }
  int meshedCount() const { return (int)ren_->chunks().size(); }
  // all 8 chunks of a 2x2x2 group (group = chunk >> 1) are meshed: the group can replace the distant terrain there
  bool groupComplete(ivec3 g) const {
    auto it = groupCount_.find(g);
    return it != groupCount_.end() && it->second == 8;
  }

 private:
  void meshBody(Body& b);
  World* w_ = nullptr;
  Renderer* ren_ = nullptr;
  Lighting* light_ = nullptr;
  Bodies* bodies_ = nullptr;
  Occlusion* occ_ = nullptr;
  std::atomic<int> inflight_{0};
  void dropChunk(ivec3 c);
  std::unordered_set<ivec3, IVec3Hash> pending_;   // chunks that need meshing (from World::takeMeshDirty)
  std::unordered_set<ivec3, IVec3Hash> meshed_;    // meshed at least once (empty meshes included)
  std::unordered_map<ivec3, int, IVec3Hash> groupCount_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  // moving bodies are lit again at most every kRelightEvery seconds (and once more when they stop)
  static constexpr double kRelightEvery = 0.2;
  struct Relit { double t = 0; vec3 mn, mx; bool pending = false; };
  std::unordered_map<uint32_t, Relit> relit_;
  void relightBody(struct Body& b);
  void placeParts(struct Body& b);
};
