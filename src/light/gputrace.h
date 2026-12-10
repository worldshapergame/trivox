#pragma once
// GPU light tracing (PCs with OpenGL 4.3: compute shaders).
//
// Path-traced lighting spends nearly all of its time following rays through the voxels. Here the GPU does that:
// for each light sample the CPU sends a point on a face, and the GPU traces every ray of that sample (the sun, the
// sky or one bounce, each lamp nearby) and sends back the light that arrived and where the bounce went. The CPU
// keeps everything else (which faces need samples, the light of the face a bounce hit, accumulation, smoothing,
// edits), so the result is the same light found much faster, and the CPU's cores are free for generating and
// meshing chunks.
//
// The GPU sees a copy of the world's light-blocking cells around the camera: for each chunk, which cells block
// light and which are full cubes, and for the others (slabs, stairs, slopes, plants, lanterns...) the exact shape
// the CPU tracer tests; rigid bodies too. The copy follows every edit before the next rays are traced. Only light
// is computed here: world generation, physics and everything multiplayer depends on stay on the CPU.
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "core/math.h"
#include "gfx/gl.h"

class World;
class Registry;
struct LightBody;

// a light sample: a point just off a face and the face's normal (x | y << 8 | z << 16, int8 * 127 each) | flags
struct GpuSample { float p[3]; uint32_t n; };
constexpr uint32_t kGpuFresh = 1u << 24;  // the first sample of a texel: fixed sky rays instead of a bounce
// a glowing cell near the samples (see Emitter in lighting.cpp); shape: the cell without its glowing layers
struct GpuEmitter { vec3 pos; uint32_t shape; vec3 half; vec3 em; vec3 cell; };
// What arrived: lamps (rgb) and where their light came from (the middles of the lamps it saw, weighted by their
// light, relative to the sample's point), the sun (0..1 per colour: cos x what got through glass and water) and, for
// a fresh sample, how much of the sky it sees (0..1 per colour); otherwise where its bounce ray went (dir): kind 1
// escaped, 2 hit a rigid body, 3 hit face `face` of the cell `cell` offset from the sample's own cell, and what of
// each colour came back through glass and water on the way (tint).
struct GpuResult {
  vec3 lamps{0, 0, 0}, lampAt{0, 0, 0};
  vec3 sun{0, 0, 0}, sky{0, 0, 0}, tint{1, 1, 1};
  int kind = 0, face = 0;
  ivec3 cell{0, 0, 0};
  vec3 dir{0, 1, 0};
};

// One slice of one chunk's light work.
struct GpuBatch {
  std::vector<GpuSample> samples;
  std::vector<GpuEmitter> emitters;
  std::vector<GpuResult> results;  // filled before done() is called
  vec3 sunDir{0, 1, 0};
  bool sunUp = false;
  uint32_t seed = 1;
  ivec3 chunk{0, 0, 0};  // where the samples are (it must stay inside the copy until they are traced)
  bool ok = false;       // results are in (false: cancelled)
  std::function<void(const std::shared_ptr<GpuBatch>&)> done;  // called on the main thread
};

class GpuTracer {
 public:
  ~GpuTracer();
  bool init(const Registry& reg);  // main thread; false when compute shaders are missing or fail to build
  void submit(std::shared_ptr<GpuBatch> b);                     // any thread
  uint32_t emitterShape(uint32_t state, unsigned skipLayers);   // any thread
  // main thread, once a frame: bring the copy of the world up to date, trace what was submitted, hand back results
  void frame(World& w, vec3 camPos, const std::shared_ptr<const std::vector<LightBody>>& bodies);
  void cancelAll();                 // main thread: everything submitted is handed back cancelled
  void detach();                    // main thread, while the world still exists: stop following it
  bool covers(ivec3 chunk) const;   // any thread: rays from this chunk stay within the complete part of the copy
  long long waiting() const { return queued_.load(); }  // samples submitted, not traced yet
  struct Stats {
    double gpuMs = 0;       // GPU time per dispatch (smoothed)
    double rate = 0;        // samples per GPU second (smoothed)
    int cap = 0;            // samples per frame allowed (keeps the GPU's share of a frame small)
    int lastCount = 0;      // samples in the last dispatch
    int mirrored = 0;       // chunks with light-blocking cells in the copy
    int pending = 0;        // chunks waiting to be copied
    int coverR = 0;         // chunks out from the camera that the copy covers
    double syncMs = 0;      // CPU time of the last world sync
    uint64_t samples = 0;   // total traced
    size_t gpuBytes = 0;    // GPU memory of the copy
  } stats;
  float budgetMs = 4.0f;  // GPU time per frame to aim for

 private:
  static constexpr int GN = 64;  // the copy: 64^3 chunks around the camera, wrapping around
  static constexpr int kWin = 31;     // chunks copied out from the centre
  static constexpr int kReach = 8;    // chunks a ray can travel (220 voxels) plus a margin for camera movement
  // per chunk: occ bits, full bits, tint bits (1024 words each), shape list offset and length, the tint word of its
  // usual water (cells tinted otherwise have a tint shape in the list), 1 unused
  static constexpr uint32_t kOccWords = 3076;
  static constexpr uint32_t kColBase = 2u * GN * GN * GN;
  struct Cell { uint32_t tag = 0; int slot = -1; uint32_t listOff = 0, listLen = 0; ivec3 pos{0, 0, 0}; };
  struct Flight { GLuint in = 0, out = 0; size_t inCap = 0, outCap = 0; GLsync fence = nullptr; GLuint query = 0;
                  bool timed = false; int count = 0; double t0 = 0; std::vector<std::shared_ptr<GpuBatch>> batches; };

  static uint32_t tagOf(ivec3 cp);
  static size_t gridIndex(ivec3 cp);
  bool inWindow(ivec3 cp) const;
  uint32_t shapeFor(uint32_t state, unsigned skip);  // shapeMu_ held
  uint32_t internShape(const std::vector<float>& boxes, const std::vector<float>& tris, uint32_t tint);  // shapeMu_ held
  uint32_t tintWord(uint32_t state);                 // shapeMu_ held: 0, or how light through it is tinted
  uint32_t tintShapeFor(uint32_t state);             // shapeMu_ held: a shape whose header carries the tint word
  bool rebuild(World& w, ivec3 cp);                 // false: no room (the GPU's buffer limit)
  void release(Cell& c);
  void setColumn(World& w, int cx, int cz);
  uint32_t listAlloc(uint32_t n);
  void listFree(uint32_t off, uint32_t n);
  void syncWorld(World& w, vec3 camPos);
  void syncBodies(const std::shared_ptr<const std::vector<LightBody>>& bodies);
  bool upload();
  void poll(bool wait);
  void dispatch();
  bool ensure(GLuint& buf, size_t& cap, size_t bytes, bool keep, const void* data);
  void finish(Flight& f, bool ok);

  const Registry* reg_ = nullptr;
  GLuint prog_ = 0;
  GLint uCount_ = -1, uBodies_ = -1, uSunDir_ = -1, uSunUp_ = -1, uSkyDirs_ = -1;
  GLuint fixedBuf_ = 0, occBuf_ = 0, listBuf_ = 0, shapeBuf_ = 0, bodyBuf_ = 0;
  size_t occCap_ = 0, listCap_ = 0, shapeCap_ = 0, bodyCap_ = 0, fixedCap_ = 0;
  size_t maxBlock_ = 0;
  bool timer_ = false;
  // the copy of the world (main thread)
  World* world_ = nullptr;
  bool scanned_ = false;
  ivec3 centre_{0, 0, 0};
  std::atomic<int> coverR_{-1};
  std::vector<Cell> cells_;
  std::vector<uint32_t> fixed_;  // grid (2 per chunk: entry, tag) then column tops (2 per column: top, tag)
  size_t fixedLo_ = SIZE_MAX, fixedHi_ = 0;
  std::vector<uint32_t> occ_;
  std::vector<int> occFree_;
  int occSlots_ = 0;
  std::vector<int> occDirty_;
  std::vector<uint32_t> list_;
  std::map<uint32_t, uint32_t> listFree_;  // free runs: offset -> length
  uint32_t listEnd_ = 0;
  size_t listLo_ = SIZE_MAX, listHi_ = 0;
  std::vector<ivec3> pending_;  // chunks to copy (again), nearest first within the per-frame budget
  bool full_ = false;           // a buffer hit the GPU's limit
  // shapes: what blocks light in a cell (0..1), per state and per lamp without its glowing layers
  std::mutex shapeMu_;
  std::vector<uint32_t> stateShape_;                  // state -> shape id + 1 (0: not made yet)
  std::unordered_map<uint64_t, uint32_t> skipShape_;  // state << 4 | layers left out -> shape id
  std::unordered_map<uint64_t, uint32_t> byGeo_;      // geometry hash (and tint word) -> shape id
  std::unordered_map<uint32_t, uint32_t> tintShape_;  // state -> tint shape id
  std::vector<uint32_t> stateTint_;                   // state -> tint word + 1 (0: not worked out yet)
  std::vector<uint32_t> hdr_;                         // 4 per shape: geometry offset (vec4s), boxes, triangles, 0
  std::vector<float> geo_;                            // vec4s: boxes (min, max), triangles (a, b, c, normal)
  bool shapesDirty_ = true;
  // rigid bodies
  const void* bodiesSeen_ = nullptr;
  uint32_t bodyCount_ = 0;
  std::vector<uint32_t> bodyData_;
  bool bodiesDirty_ = false;
  // work
  std::mutex qMu_;
  std::deque<std::shared_ptr<GpuBatch>> queue_;
  std::atomic<long long> queued_{0};
  Flight flights_[3];
  std::vector<uint32_t> inData_;
  float skyDirs_[13 * 3];
};
