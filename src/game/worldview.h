#pragma once
// Connects the world, the rigid bodies, the mesher, the renderer and the lighting system:
// schedules chunk / body meshing on worker threads and uploads the results on the main thread.
#include <atomic>
#include <memory>
#include <unordered_set>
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

 private:
  void meshBody(Body& b);
  World* w_ = nullptr;
  Renderer* ren_ = nullptr;
  Lighting* light_ = nullptr;
  Bodies* bodies_ = nullptr;
  Occlusion* occ_ = nullptr;
  std::atomic<int> inflight_{0};
  double lastSweep_ = 0;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
};
