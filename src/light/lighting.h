#pragma once
// Per-voxel-face lighting. Every exposed face is lit on worker threads; the GPU draws it smoothly.
//  * Shadows mode (path tracing off): sun shadow ray + short-range sky occlusion + shadowed direct light
//    from nearby emitters (lamps, lava, crystals). One pass per face, then idle.
//  * Path traced mode: progressive Monte Carlo per face: soft sun shadow (next event estimation), all
//    nearby emitters, and a cosine-weighted bounce ray that reuses the cached radiance of whatever face it
//    hits (multi-bounce for free). Nothing adds light that is not there: a sealed room is black.
//    Faces accumulate samples until they reach the quality's target; "Unlimited" keeps refining while the
//    workers have nothing else to do.
// Light detail N gives each face N x N light texels (no upper limit but the screen: a texel never gets smaller
// than about 4 pixels).
//
// What the GPU draws is not the texels themselves but a grid of corner values for every block face, (N+1) x
// (N+1), each the weighted average of the texels around that corner, on this face and on the faces next to it in
// the same plane (in this chunk and the chunks beside it). The shader blends the four corners around each pixel,
// so light changes smoothly from face to face and no face shows as a flat square. Averaging is also the
// denoiser: while a texel has few samples, its corners average a wider area (4 x 4 texels instead of 2 x 2), and
// texels weigh by how many samples they hold. Model faces (slopes, slabs, stairs, plants) have corners too, on the
// voxel face grid across their main axis: the same kind of average of the texels around each corner, on this face,
// on the model faces near it in the same plane (a row of slopes is smoothed like a flat floor) and on the block
// faces in that plane (the top step of a stair blends into the floor beside it), out to two cells while few samples
// are in. Block faces count the model faces in their plane the same way, so the two meet without a seam.
//
// All tracing happens on worker threads; rays test the exact shapes of the cells they cross (boxes and
// polygons of every model) and of nearby rigid bodies.
#include <functional>
#include <memory>
#include "core/util.h"
#include <unordered_map>
#include <shared_mutex>
#include <mutex>
#include <atomic>
#include <vector>
#include <string>
#include "core/math.h"
#include "mesh/mesher.h"
#include "gfx/renderer.h"

class World;
class GpuTracer;
struct GpuBatch;
struct BodyShape;

// The light an atlas texel holds (LightChunk::enc and the display corners), a byte a channel: the fourth root of
// L / 64 (see encodeLight in lighting.cpp; the world shader's decodeLight and lightCorner undo it the same way).
inline vec3 decodeLightTexel(uint32_t c) {
  auto d = [](uint32_t v) { float x = (float)(v & 255) * (1.0f / 255.0f); x = x * x * 8.0f; return x * x; };
  return vec3(d(c), d(c >> 8), d(c >> 16));
}

// a rigid body as seen by light rays (a snapshot; shapes are immutable)
// (shape: its own cells; a turned body has them turned by q about their centre, which lies at `pivot`; mn, mx: the
// world box it takes)
struct LightBody {
  uint32_t id;
  std::shared_ptr<const BodyShape> shape;
  vec3 pos;
  bool turned = false;
  vec4 q{0, 0, 0, 1};
  vec3 pivot{0, 0, 0};
  vec3 mn{0, 0, 0}, mx{0, 0, 0};
};

// Something changed in the world: the light of the faces near it (and in the shadow it may cast) is worked out
// again, the rest keeps what it has. A light job applies these to the faces it owns.
struct LightEvent {
  vec3 mn, mx;      // the box that changed (world voxels)
  vec3 sunDir;      // the sun at that time: faces whose shadow ray passes the box are lit again too
  float reach = 0;  // light reaches this far from the box (emitters: their whole range)
};

// the light block layout: every face (block faces first, then model faces) has (N+1)^2 corners
inline size_t lightBlockSize(size_t faces, size_t /*greedy*/, int n) { return faces * (size_t)((n + 1) * (n + 1)); }
inline size_t lightBlockOffset(size_t i, size_t /*greedy*/, int n) { return i * (size_t)((n + 1) * (n + 1)); }
// The plain block (N = 1, Renderer::buildGPU) has one more texel a face after its corners: where the face's light
// comes from (LightChunk::dirEnc), drawn whatever the detail.
inline size_t lightDirOffset(size_t faces) { return faces * 4; }

// where the light of a face's samples came from (see LightChunk::FaceDir), summed over the samples of a slice, each
// sample by its weight (a fresh one counts two)
struct LightDirSum {
  float w = 0, lampE = 0, restE = 0;    // samples, the lamps' light, the sky's and bounces' light (luminance)
  vec3 lampP{0, 0, 0}, restM{0, 0, 0};  // the lamps' middles (relative to the chunk's origin) and the rest's directions,
                                        // each weighted by its light
};

struct LightChunk {
  ivec3 cpos;
  vec3 origin;          // world position of the mesh origin
  bool body = false;    // part of a moving rigid body (not used for bounce lookups)
  // a turned body's part: its faces lie turned by q about `pivot` (mesh space), which is at `origin` in the world
  bool turned = false;
  vec4 q{0, 0, 0, 1};
  vec3 pivot{0, 0, 0};
  vec3 toWorld(vec3 l) const { return turned ? origin + qrot(q, l - pivot) : origin + l; }
  uint64_t partKey = 0;
  std::vector<LightFace> faces;
  size_t greedy = 0;    // faces[0, greedy) are block faces (drawn with corners), the rest model faces
  std::vector<uint8_t> fdirs;  // per face: the directions (bits +x -x +y -y +z -z) it can be seen from
  std::vector<uint64_t> lookup;
  // block faces by plane (direction + slice): runs of faces, so a changed face recomputes the corners of its plane
  struct Plane { uint32_t start, end; uint8_t f; uint8_t s; };
  std::vector<Plane> planes;
  std::vector<uint16_t> planeOf;  // per block face
  // model faces: the faces in the same plane in the 24 cells around each one across it, model faces and block faces
  // (the denoiser averages them, see Lighting::displayModelFace). Per model face (index - greedy) a run of mnList,
  // entries face | (dU + 2) << 26 | (dV + 2) << 29. Made by the chunk's first job.
  std::vector<uint32_t> mnStart, mnList;
  // the model faces that lie in a block face plane (axis-aligned, within 0.1 of it), for computePlane:
  // key (direction, slice + 1, u, v) (see modelPlaneKey), sorted
  std::vector<std::pair<uint32_t, uint32_t>> mPlane;
  bool mnBuilt = false;
  int lightBase = -1;   // the renderer's block for N = 1
  // face light (the average of its texels, without priors), atlas format, read by bounce rays. Alpha 0: nothing
  // is known (a new face); 1: it changed and has only its old light so far; bounce rays wait for both. 2: worked
  // out from the faces around it; 255: lit.
  std::unique_ptr<std::atomic<uint32_t>[]> enc;
  std::unique_ptr<std::atomic<uint8_t>[]> encVis;  // per face: its texels' vis averaged, packed (packVis), for neighbours
  // Light detail: each face has sub x sub texels on the voxel face grid. acc/samples hold n*sub*sub entries
  // (owned by the running job).
  int sub = 1;
  int detailBase = -1;  // the block for N > 1 (owned here)
  int want = 1;                                  // detail the budget gives it (main thread)
  std::vector<vec3> acc;
  std::vector<uint16_t> samples;
  // per texel, beside its light: how much of the sun reaches it (x, 0..1, averaged like its light) and how much of
  // the sky it sees (y, from its sky rays). Materials need them to reflect: a sun highlight only where the sun
  // shines, the sky only where it is seen. The display corners carry them in their alpha byte (see packVis).
  std::vector<vec2> vis;
  // Where a face's light comes from besides the sun, for the world shader's highlights and relief (the sun's way is
  // known): running means over the face's samples, weighted by how much light each brought. Lamps: their middles
  // (the lamps a sample saw, weighted by their light) and their share of the light; the rest (sky and bounced light):
  // its mean direction, shorter the more it comes from all around. A change near the face starts them over (a lamp
  // taken away leaves no highlight behind).
  struct FaceDir {
    float w = 0;                    // samples in the means (a fresh one counts two, as in addSample)
    float lampE = 0, restE = 0;     // light per sample (luminance): from lamps, and from the sky and bounces
    int16_t lampP[3] = {0, 0, 0};   // the lamps' middle relative to the chunk's origin, 1/64 voxels
    int16_t restM[3] = {0, 0, 0};   // the rest's mean direction (x 32767)
  };
  std::vector<FaceDir> fdir;
  // what is drawn of them: a texel a face (see dirTexel in lighting.cpp), after the corners of the plain light block
  std::unique_ptr<std::atomic<uint32_t>[]> dirEnc;
  // what the GPU draws (see the top of this file): lightBlockSize(n, greedy, sub) values, and which faces changed
  std::unique_ptr<std::atomic<uint32_t>[]> disp;
  std::unique_ptr<std::atomic<uint64_t>[]> dirty;
  std::atomic<uint8_t> borderDirty{0};           // sides (DIRS bits) where a neighbour's faces changed: corners again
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
  int refine = 0;                                // Unlimited quality: the target doubled this many times
  std::mutex evMu;
  std::vector<LightEvent> events;                // pending: changes near it (applied by its next job)
  std::vector<std::pair<double, LightEvent>> recent;  // applied in the last few seconds (a new mesh applies them again)
  // Path tracing after a change: the light each texel had before ("prior", worth k samples) is drawn while
  // new samples come in and taken out again once they have (see Lighting::applyEvents). Only faces near recent
  // changes have one. Written by the chunk's job; priMu guards the map against readers on the main thread.
  struct Prior { std::vector<vec3> val; std::vector<uint16_t> k; };
  std::mutex priMu;
  std::unordered_map<uint32_t, Prior> priors;
  std::atomic<bool> pendingEv{false};            // events not applied yet: its light may be out of date (bounce rays wait)
  std::atomic<int> resetKeep{-1};                // pending: keep at most this many samples per texel
  float litLevel = -1;                           // the sky's light when its light was last restarted
  // the sky's light changed since this light was worked out: what it holds is to be scaled by this (see
  // Lighting::applyScale), several changes multiplied together
  std::atomic<float> resetScale{1.0f};
  void addScale(float f) {
    float cur = resetScale.load();
    while (!resetScale.compare_exchange_weak(cur, cur * f)) {}
  }
  std::atomic<int64_t> pendingSince{0};          // when its oldest change not applied yet came (ms)
  std::atomic<bool> busy{false};
  std::atomic<bool> uploadPending{false};
  std::atomic<uint32_t> shown{0};                // bumped whenever its light went up to the GPU
  std::atomic<bool> converged{false};
  std::atomic<int> passes{0};                    // completed sweeps
  uint64_t sceneStamp = 0;   // lighting environment version this chunk converged for
  int32_t find(int cell, int face) const;
  void requestReset(int keep) {
    int cur = resetKeep.load();
    while ((cur < 0 || keep < cur) && !resetKeep.compare_exchange_weak(cur, keep)) {}
    converged = false;
  }
  void addEvent(const LightEvent& e) {
    {
      std::lock_guard<std::mutex> l(evMu);
      if (events.size() >= 16) {  // many small changes: one box around them all
        LightEvent& a = events.back();
        a.mn = vec3(std::min(a.mn.x, e.mn.x), std::min(a.mn.y, e.mn.y), std::min(a.mn.z, e.mn.z));
        a.mx = vec3(std::max(a.mx.x, e.mx.x), std::max(a.mx.y, e.mx.y), std::max(a.mx.z, e.mx.z));
        a.reach = std::max(a.reach, e.reach);
      } else {
        events.push_back(e);
      }
    }
    if (!pendingEv.exchange(true)) pendingSince = (int64_t)(nowSeconds() * 1000.0);
    converged = false;
  }
  size_t blockSize(int n) const { return lightBlockSize(faces.size(), greedy, n); }
  size_t blockOffset(size_t i, int n) const { return lightBlockOffset(i, greedy, n); }
};

struct LightingStats {
  int jobs = 0, chunks = 0, converged = 0;
  int detailChunks = 0;         // chunks lit with more than one texel per face
  int inView = 0;               // chunks in the view frustum
  int visibleFaces = 0;         // faces that may face the camera
  int unlit = 0;                // chunks not lit once yet
  long long detailTexels = 0;   // atlas texels held by detail blocks
  int autoDetail = 1;           // N chosen by the Auto setting
  int jobLimit = 0;             // lighting jobs the frame-time guard allows
  bool gpu = false;             // light rays are traced on the GPU (see light/gputrace.h)
  int gpuTasks = 0;             // chunk slices on their way through the GPU
  bool viewDone = false;        // everything in view is lit at its detail
  bool allDone = false;         // everything loaded is
  bool bodiesDone = false;      // every rigid body's light is, at the detail it has so far (one that keeps moving never is)
  double raysPerSec = 0;
  double evalRate = 0;          // texel evaluations per second while working
  uint64_t evals = 0, rays = 0, uploaded = 0;  // totals: texel evaluations, rays (steps/8), texels uploaded
};

class Lighting {
 public:
  static constexpr int kMaxDetail = 32;
  ~Lighting();
  void init(World* w, Renderer* r);
  void clear();
  // mode: 0 = shadows only, 1 = path traced
  void setMode(int mode);
  int mode() const { return mode_; }
  void setQuality(int q) { quality_ = std::max(0, std::min(3, q)); }  // 0 low .. 2 high, 3 unlimited (keeps refining)
  // Light detail N: N x N light texels per voxel face for what is in view, nearest first within the atlas
  // budget, never finer than a few pixels per texel on screen. Auto picks the largest N the device can
  // light within a few seconds for what is on screen (so fewer faces in view means more detail).
  void setDetail(int n, bool autoMode) { detail_ = std::max(1, std::min(kMaxDetail, n)); auto_ = autoMode; }
  // view-dependent work (culling hidden faces, pixel-size limit); off only to measure what it saves
  void setCulling(bool on) { cull_ = on; }
  // frame-time guard: limits concurrent light jobs so tracing never drags the frame rate down
  void setGuard(bool on) { guard_ = on; }
  // Path tracing on the GPU where it can (desktop OpenGL 4.3): the rays of the chunks around the camera are traced
  // by the graphics card, the CPU keeps the rest of the work. Off, or where it cannot, the CPU traces everything.
  void setGpu(bool on) { gpuWanted_ = on; }
  const GpuTracer* gpu() const { return gpu_.get(); }
  bool gpuFailed() const { return gpuFailed_; }
  // cave culling: chunks hidden behind solid ground count as out of view (null: frustum only)
  void setOcclusion(const class Occlusion* o) { occ_ = o; }
  // called on the main thread after the renderer uploaded a chunk mesh
  void onChunkMeshed(const MeshData& md, int lightBase);
  void onChunkRemoved(ivec3 cpos);
  // rigid-body parts: lit like chunks at their current position, lit again as they move
  void onPartMeshed(uint64_t key, const MeshData& md, int lightBase, vec3 origin, vec4 q, vec3 pivot);
  void onPartRemoved(uint64_t key);
  void onPartMoved(uint64_t key, vec3 origin, vec4 q, vec3 pivot);
  // the world changed: blocks at p (glowing ones change light much further), or a box (something big moved)
  void onBlockChanged(ivec3 p, bool glow = false);
  void onBlocksChanged(const std::vector<ivec3>& cells, float reach = 0);
  void onRegionChanged(vec3 mn, vec3 mx, float reach = 0);
  void setBodies(std::vector<LightBody> bodies);  // rigid bodies that cast shadows
  void update(const Camera& cam, const SkyState& sky, float frameDt);
  // the light falling on face `face` of cell c (0 when nothing is known there): auto exposure measures with it
  bool lightAt(ivec3 c, int face, vec3& out) const;
  // The light on the faces of a chunk's cells as last shown, for reflections (see WorldGrid): f(cell index, face,
  // light) for each face of a cell that is lit; false while the chunk has no light yet. stamp: changes when it does.
  bool faceLights(ivec3 cpos, const std::function<void(int, int, vec3)>& f) const;
  uint32_t lightStamp(ivec3 cpos) const;  // (0 while it has none)
  std::string debugFace(ivec3 c, int face) const;  // what is known about one face (tests)
  std::string debugUnsettled(int max) const;
  // Where the light of face `face` of cell c comes from besides the sun, as drawn (see dirTexel in lighting.cpp):
  // lamps' share of it and their middle (world position), or the mean direction of the sky's and bounced light.
  // False while nothing is known.
  bool lightDirAt(ivec3 c, int face, float& lampShare, vec3& lampMid, vec3& restDir) const;
  std::string debugCell(ivec3 cell) const;  // the light faces of one cell and what they hold (tests)       // chunks in view that are not lit yet, and why (tests)
  LightingStats stats;
  float exposureAmbient = 1.0f;

 private:
  void runJob(std::vector<std::shared_ptr<LightChunk>> batch, SkyState sky, int mode, int target, double budgetSec);
  bool runSlice(LightChunk& lc, struct Tracer& tr, const std::vector<struct Emitter>& ems, const SkyState& sky, int mode, int tgt);
  // runSlice in steps (the GPU path takes the same ones)
  uint8_t slicePrelude(LightChunk& lc, int tgt);
  bool pickTexels(LightChunk& lc, size_t i, uint8_t view, bool pt, bool firstPass, int tgt, std::vector<int>& ks, LightChunk::Prior*& pr,
                  bool& seen);
  void addSample(LightChunk& lc, size_t si, int k, uint16_t s0, bool fresh, vec3 Lsum, vec2 sv, bool pt, LightChunk::Prior* pr, bool seen,
                 int tgt);
  void finishFace(LightChunk& lc, size_t i, LightChunk::Prior* pr, bool seen, int tgt, const LightDirSum& ds);
  bool endSlice(LightChunk& lc, size_t i, uint32_t lo, uint32_t hi, int tgt);
  bool bounceLight(const LightChunk& lc, ivec3 hc, int hf, uint32_t hs, const SkyState& sky, vec3& L);
  vec3 skyLight(vec3 d, const SkyState& sky) const;
  void gatherEmitters(const LightChunk& lc, struct Tracer& tr, std::vector<struct Emitter>& ems);
  // GPU light tasks (see GpuSlice in lighting.cpp)
  static constexpr long kGpuSlice = 16384;  // texel samples per task at most
  void gpuGen(std::shared_ptr<struct GpuSlice> sl);
  void gpuFinish(std::shared_ptr<struct GpuSlice> sl, std::shared_ptr<GpuBatch> b);
  void dropGpu();
  std::unique_ptr<GpuTracer> gpu_;
  bool gpuWanted_ = true, gpuFailed_ = false;
  std::atomic<int> gpuTasks_{0}, gpuGenPending_{0};
  std::atomic<uint64_t> gpuEpoch_{0};
  std::atomic<long long> gpuSliceAvg_{4096};
  std::atomic<uint64_t> gpuFinishMicros_{0};
  double cpuRate_ = 0;
  void applyEvents(LightChunk& lc, int tgt);
  // corners of the block faces of planes [p0, p1] and the texels of model faces [m0, m1) (see the top of the file)
  void updateDisplay(LightChunk& lc, uint32_t lo, uint32_t hi, int tgt, bool notify);
  void computePlane(LightChunk& lc, const LightChunk::Plane& P, int tgt, uint8_t* sidesTouched, uint8_t onlySides = 0);
  void displayModelFace(LightChunk& lc, size_t i, int tgt);
  void refreshBorder(LightChunk& lc, uint8_t sides, int tgt);
  void markDirty(LightChunk& lc, size_t i);
  bool applyScale(LightChunk& lc);  // (the chunk's job, or a short job of its own)
  int keep(int k) const { return mode_ == 1 ? k : 0; }  // shadows mode recomputes, path tracing keeps a little
  int baseTarget() const { return mode_ == 1 ? (quality_ == 0 ? 6 : quality_ == 1 ? 14 : 32) : 1; }
  int target(const LightChunk& lc) const { return mode_ == 1 ? std::min(4000, baseTarget() << lc.refine) : 1; }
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
  void eventToChunks(const LightEvent& e);
  int detail_ = 1, autoN_ = 1, autoUp_ = 0;
  bool auto_ = false, cull_ = true, guard_ = true;
  const class Occlusion* occ_ = nullptr;
  double detailClock_ = 0;
  vec3 sunNow_{0, 1, 0};
  vec3 ambientNow_{0.42f, 0.5f, 0.65f};  // the sky's ambient light now (new faces' first guess follows it)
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
  std::atomic<int> unlit_{0};  // chunks not lit once yet: a job lights each of its chunks once, then moves on
  std::atomic<uint64_t> rays_{0};
  double rayClock_ = 0;
  uint64_t stamp_ = 1;       // bumps when sun/mode changes significantly
  vec3 lastSun_{0, 0, 0};
  float lastLight_ = 0;
  std::atomic<int> scaling_{0};  // jobs scaling chunks' light to a new sky level, still running
  float lastDaylight_ = -1;
  friend struct Tracer;
 public:
  std::shared_ptr<LightChunk> get(ivec3 c) const;
};
