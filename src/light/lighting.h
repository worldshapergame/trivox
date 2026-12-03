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
#include <mutex>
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
  uint64_t partKey = 0;
  std::vector<LightFace> faces;
  std::vector<uint8_t> fdirs;  // per face: the directions (bits +x -x +y -y +z -z) it can be seen from
  std::vector<uint64_t> lookup;
  int lightBase = -1;
  std::unique_ptr<std::atomic<uint32_t>[]> enc;  // face light (the average of its sub-texels), atlas format
  // Light detail: each face has sub x sub texels on the voxel face grid. acc/samples hold n*sub*sub entries
  // (owned by the running job); encD is their encoded light, uploaded to the chunk's own atlas block.
  int sub = 1;
  int detailBase = -1;
  int want = 1;                                  // detail the budget gives it (main thread)
  std::unique_ptr<std::atomic<uint32_t>[]> encD;
  std::vector<vec3> acc;
  std::vector<uint16_t> samples;
  // What the camera can see of it: direction bits whose faces may face the camera, 0 when out of view.
  // Faces that cannot be seen are refined only as much as one texel; their detail waits until they can be.
  std::atomic<uint8_t> view{0x3f};
  std::atomic<uint8_t> viewDone{0};              // directions refined in full when it converged
  bool inView = true;                            // in the view frustum (main thread)
  float dist = 0;                                // camera distance to its box (main thread)
  uint32_t dirCount[64] = {};                    // faces per direction set (work estimate for Auto)
  // jobs are slices of a sweep over the faces (bounded latency on slow phones)
  uint32_t cursor = 0;
  uint8_t sweepMask = 0x3f;
  bool sweepNeed = false;
  std::atomic<uint32_t> dirtyLo{UINT32_MAX}, dirtyHi{0};  // faces whose light changed since the last upload
  std::atomic<int> resetKeep{-1};                // pending: keep at most this many samples per texel
  std::atomic<bool> busy{false};
  std::atomic<bool> uploadPending{false};
  std::atomic<bool> converged{false};
  std::atomic<int> passes{0};                    // completed sweeps
  uint64_t sceneStamp = 0;   // lighting environment version this chunk converged for
  int32_t find(int cell, int face) const;
  void requestReset(int keep) {
    int cur = resetKeep.load();
    while ((cur < 0 || keep < cur) && !resetKeep.compare_exchange_weak(cur, keep)) {}
    converged = false;
  }
};

struct LightingStats {
  int jobs = 0, chunks = 0, converged = 0;
  int detailChunks = 0;         // chunks lit with more than one texel per face
  int inView = 0;               // chunks in the view frustum
  int visibleFaces = 0;         // faces that may face the camera
  long long detailTexels = 0;   // atlas texels held by detail blocks
  int autoDetail = 1;           // N chosen by the Auto setting
  int jobLimit = 0;             // lighting jobs the frame-time guard allows
  bool viewDone = false;        // everything in view is lit at its detail
  bool allDone = false;         // everything loaded is
  double raysPerSec = 0;
  double evalRate = 0;          // texel evaluations per second while working
  uint64_t evals = 0, rays = 0, uploaded = 0;  // totals: texel evaluations, rays (steps/8), texels uploaded
};

class Lighting {
 public:
  void init(World* w, Renderer* r);
  void clear();
  // mode: 0 = shadows only, 1 = path traced
  void setMode(int mode);
  int mode() const { return mode_; }
  void setQuality(int q) { quality_ = q; }  // 0 low .. 2 high (samples per face / rays per frame)
  // Light detail N: N x N light texels per voxel face for what is in view, nearest first within the atlas
  // budget, never finer than a few pixels per texel on screen. Auto picks the largest N the device can
  // light within a few seconds for what is on screen (so fewer faces in view means more detail).
  void setDetail(int n, bool autoMode) { detail_ = std::max(1, std::min(8, n)); auto_ = autoMode; }
  // view-dependent work (culling hidden faces, pixel-size limit); off only to measure what it saves
  void setCulling(bool on) { cull_ = on; }
  // frame-time guard: limits concurrent light jobs so tracing never drags the frame rate down
  void setGuard(bool on) { guard_ = on; }
  // cave culling: chunks hidden behind solid ground count as out of view (null: frustum only)
  void setOcclusion(const class Occlusion* o) { occ_ = o; }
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
  void update(const Camera& cam, const SkyState& sky, float frameDt);
  LightingStats stats;
  float exposureAmbient = 1.0f;

 private:
  void runJob(std::vector<std::shared_ptr<LightChunk>> batch, SkyState sky, int mode, int target, double budgetSec);
  bool runSlice(LightChunk& lc, struct Tracer& tr, const std::vector<struct Emitter>& ems, const SkyState& sky, int mode, int tgt);
  int keep(int k) const { return mode_ == 1 ? k : 0; }  // shadows mode recomputes, path tracing keeps a little
  int target() const { return mode_ == 1 ? (quality_ == 0 ? 10 : quality_ == 1 ? 28 : 72) : 1; }
  World* world_ = nullptr;
  Renderer* ren_ = nullptr;
  int mode_ = 0, quality_ = 1;
  mutable std::shared_mutex mu_;
  std::unordered_map<ivec3, std::shared_ptr<LightChunk>, IVec3Hash> chunks_;
  std::unordered_map<uint64_t, std::shared_ptr<LightChunk>> parts_;
  std::shared_ptr<const std::vector<LightBody>> bodies_;
  std::shared_ptr<LightChunk> makeLC(const MeshData& md, int lightBase, std::shared_ptr<LightChunk> old);
  void applySub(LightChunk& lc, int sub);
  void releaseDetail(LightChunk& lc);
  void pushDetail(const LightChunk& lc);
  void balanceDetail(const std::vector<std::shared_ptr<LightChunk>>& list, const Camera& cam);
  int detail_ = 1, autoN_ = 1, autoUp_ = 0;
  bool auto_ = false, cull_ = true, guard_ = true;
  const class Occlusion* occ_ = nullptr;
  double detailClock_ = 0;
  // light of glowing mixed blocks, which depends on where each is (see Registry::emissionAt)
  vec3 emitterLight(uint32_t state, ivec3 cell);
  std::mutex emMu_;
  std::unordered_map<uint64_t, vec3> emCache_;
  // frame-time guard
  int jobLimit_ = -1;
  float busyFrame_ = 1 / 60.0f, idleFrame_ = 1 / 60.0f;
  double guardClock_ = 0;
  // throughput (texel evaluations per second of light work)
  std::atomic<uint64_t> evals_{0};
  uint64_t evalsTotal_ = 0, raysTotal_ = 0, uploaded_ = 0;
  double evalRate_ = 0;
  std::atomic<uint64_t> jobMicros_{0}, jobEvals_{0};
  uint64_t rateUs_ = 0, rateEv_ = 0;
  size_t uploadRot_ = 0;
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
