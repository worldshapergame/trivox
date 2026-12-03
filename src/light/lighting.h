#pragma once
// Per-voxel-face lighting. Every exposed face has one light texel in the renderer's light atlas.
//  * Shadows mode (path tracing off): sun shadow ray + short-range sky occlusion + shadowed direct light
//    from nearby emitters (lamps, lava, crystals). One pass per face, then idle.
//  * Path traced mode: progressive Monte Carlo per face: soft sun shadow (next event estimation), all
//    nearby emitters, and a cosine-weighted bounce ray that reuses the cached radiance of whatever face it
//    hits (multi-bounce for free). Faces accumulate samples until converged, then the tracer sleeps.
// All tracing happens on worker threads; rays test the exact shapes of the cells they cross (boxes and
// polygons of every model) and of nearby rigid bodies.
#include <memory>
#include <unordered_map>
#include <shared_mutex>
#include <atomic>
#include <vector>
#include "core/math.h"
#include "mesh/mesher.h"
#include "gfx/renderer.h"

class World;
struct BodyShape;

// a rigid body as seen by light rays (a snapshot; shapes are immutable)
struct LightBody { uint32_t id; std::shared_ptr<const BodyShape> shape; vec3 pos; };

struct LightChunk {
  ivec3 cpos;
  vec3 origin;          // world position of the mesh origin
  bool body = false;    // part of a moving rigid body (not used for bounce lookups)
  std::vector<LightFace> faces;
  std::vector<uint64_t> lookup;
  int lightBase = -1;
  std::unique_ptr<std::atomic<uint32_t>[]> enc;  // encoded light (same format as the atlas)
  std::vector<vec3> acc;                         // accumulated radiance (owned by the running job)
  std::vector<uint16_t> samples;
  std::atomic<bool> busy{false};
  std::atomic<bool> uploadPending{false};
  int passes = 0;
  bool converged = false;
  uint64_t sceneStamp = 0;   // lighting environment version this chunk converged for
  int32_t find(int cell, int face) const;
};

struct LightingStats { int jobs = 0, chunks = 0, converged = 0; double raysPerSec = 0; };

class Lighting {
 public:
  void init(World* w, Renderer* r);
  void clear();
  // mode: 0 = shadows only, 1 = path traced
  void setMode(int mode);
  int mode() const { return mode_; }
  void setQuality(int q) { quality_ = q; }  // 0 low .. 2 high (samples per face / rays per frame)
  // called on the main thread after the renderer uploaded a chunk mesh
  void onChunkMeshed(const MeshData& md, int lightBase);
  void onChunkRemoved(ivec3 cpos);
  // rigid-body parts: lit like chunks at their current position, re-lit when they come to rest
  void onPartMeshed(uint64_t key, const MeshData& md, int lightBase, vec3 origin);
  void onPartRemoved(uint64_t key);
  void onPartMoved(uint64_t key, vec3 origin);
  void onBlockChanged(ivec3 p);
  void onRegionChanged(vec3 mn, vec3 mx);       // something big moved/appeared there (re-light around it)
  void setBodies(std::vector<LightBody> bodies);  // rigid bodies that cast shadows
  void update(vec3 cam, const SkyState& sky);
  LightingStats stats;
  float exposureAmbient = 1.0f;

 private:
  void runJob(std::shared_ptr<LightChunk> lc, int pass, SkyState sky, int mode);
  World* world_ = nullptr;
  Renderer* ren_ = nullptr;
  int mode_ = 0, quality_ = 1;
  mutable std::shared_mutex mu_;
  std::unordered_map<ivec3, std::shared_ptr<LightChunk>, IVec3Hash> chunks_;
  std::unordered_map<uint64_t, std::shared_ptr<LightChunk>> parts_;
  std::shared_ptr<const std::vector<LightBody>> bodies_;
  std::shared_ptr<LightChunk> makeLC(const MeshData& md, int lightBase, std::shared_ptr<LightChunk> old);
  std::atomic<int> running_{0};
  std::atomic<uint64_t> rays_{0};
  double rayClock_ = 0;
  uint64_t stamp_ = 1;       // bumps when sun/mode changes significantly
  vec3 lastSun_{0, 0, 0};
  float lastDaylight_ = -1;
  friend struct Tracer;
 public:
  std::shared_ptr<LightChunk> get(ivec3 c) const;
};
