#pragma once
// Distant terrain with no end: rings of LOD tiles around the full-detail chunks, each level made of coarse voxels
// twice as big as the one inside it (2, 4, 8 ... voxels), so the cost grows with the logarithm of the distance.
//
// A level-k tile is 64^3 coarse voxels of 2^k voxels each. Level k covers a sphere of radius detail * 2^k voxels
// around the camera, so a coarse voxel always looks about as big on screen. Each eighth of a tile is drawn only
// where nothing finer is: the eighth of a level-1 tile is a 2x2x2 group of chunks, the eighth of a level-k tile is
// a level-(k-1) tile column. Faces on those seams are kept near the surface so no cracks open between levels.
//
// Tiles are made on worker threads from the world generator (no chunks needed), with edited chunks laid over
// them, and lit with the shadows-mode light (sun shadow rays and sky visibility through the coarse voxels).
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <atomic>
#include <vector>
#include "core/math.h"
#include "gfx/renderer.h"
#include "lod/lodmesh.h"

class World;
class WorldView;
class Registry;
struct CoarseGrid;

// Edited and saved chunks laid over generated coarse voxels (cells up to a chunk's size): their cells are made from
// their voxels (see lod.cpp)
void lodOverlayEdits(World& w, Registry& reg, CoarseGrid& G);
// The same for any chunks whose voxels are known. list: the chunks; voxelsOf(chunk, out): its CS^3 voxels, false
// when it has none after all; seed: the world's.
void lodOverlayChunks(Registry& reg, uint32_t seed, CoarseGrid& G, const std::vector<ivec3>& list,
                      const std::function<bool(ivec3, uint32_t*)>& voxelsOf);

struct LodStats {
  int columns = 0, tiles = 0, drawn = 0, jobs = 0, queued = 0, levels = 0;
  int stalled = 0;   // columns made but not shown: no room on the GPU (the coarser level shows there; tried again)
  size_t gpuBytes = 0, cpuBytes = 0;
  double genMs = 0;  // average time to make one tile column (generate, mesh, light)
};

class LodManager {
 public:
  ~LodManager();
  void init(World* w, Renderer* r, WorldView* v);
  void shutdown();  // waits for jobs, drops all tiles
  // main thread, every frame: pick the tiles, start jobs, work out what is drawn
  //   detail: 0 low .. 3 ultra (how big a coarse voxel may look); reachVoxels: how far tiles go;
  //   nearVoxels: how far full-detail chunks are loaded (level 1 reaches past them)
  void update(const Camera& cam, const SkyState& sky, bool enabled, int detail, float reachVoxels, float nearVoxels);
  bool active() const { return enabled_; }
  float reach() const { return reach_; }
  // the tiles to draw, nearest first, for a frame drawn in two depth ranges: `far` for farCam (from just before
  // nearCam.zfar out), `near` for nearCam (up to its zfar)
  void drawLists(const Camera& nearCam, const Camera* farCam, float fogEnd, std::vector<LodDraw>& far, std::vector<LodDraw>& near) const;
  bool drawWhole = false;  // tests: every eighth of a tile in view is drawn, with the faces of all directions
  // a world chunk is drawn when its whole group of 2x2x2 chunks is meshed, or no LOD tile is there yet
  bool chunkVisible(ivec3 c) const;
  const LodStats& stats() const { return stats_; }
  // the radius of level k (voxels) for a detail setting (0 low .. 3 ultra), at least `nearVoxels` for level 1
  static float levelRadius(int detail, int level, float nearVoxels = 0);

 private:
  struct Column {
    int level = 0, tx = 0, tz = 0;
    bool ready = false, inflight = false, relighting = false;
    uint32_t gen = 0;            // bumped when regenerated: stale results are dropped
    std::vector<int> tys;        // its tiles on the GPU
    std::shared_ptr<LodOcc> occ; // light-stopping cells (re-lighting when the sun moves)
    std::vector<std::shared_ptr<LodMesh>> light;  // per tile (same order as tys): faces and light, no quads
    vec3 sunDir{0, 1, 0};
    bool sunUp = true;
    float hmin = 0, hmax = 0;    // voxel heights it spans (estimated until made)
    double dirtySince = 0;       // an edited chunk inside: made again a little later
    double lastWanted = 0;
    int fails = 0;               // times in a row its tiles found no room on the GPU
    double retryAt = 0;          // ...when it is made again at the earliest
    int needTexels = 0;          // ...and the light texels it needs to be free by then
  };
  static uint64_t colKey(int level, int tx, int tz) {
    return ((uint64_t)level << 58) | ((uint64_t)((uint32_t)tx & 0x1fffffffu) << 29) | ((uint32_t)tz & 0x1fffffffu);
  }
  static uint64_t tileKey(int level, int tx, int ty, int tz) {
    return ((uint64_t)level << 58) | ((uint64_t)((uint32_t)tx & 0xfffffu) << 38) | ((uint64_t)((uint32_t)ty & 0x3ffffu) << 20) |
           ((uint32_t)tz & 0xfffffu);
  }
  bool columnReady(int level, int tx, int tz) const {
    auto it = cols_.find(colKey(level, tx, tz));
    return it != cols_.end() && it->second.ready;
  }
  void startJob(Column& c, const SkyState& sky, int prio);
  void startRelight(Column& c, const SkyState& sky);
  void dropColumn(uint64_t key);
  void clearAll();
  float estimateHeight(int level, int tx, int tz);

  World* w_ = nullptr;
  Renderer* ren_ = nullptr;
  WorldView* view_ = nullptr;
  bool enabled_ = false;
  int detail_ = -1, kmax_ = 0;
  float reach_ = 0, near_ = 0;
  std::unordered_map<uint64_t, Column> cols_;
  std::unordered_map<uint64_t, float> heightEst_;
  std::atomic<int> inflight_{0};
  int relights_ = 0;
  double genMsSum_ = 0;
  int genCount_ = 0;
  // the tiles drawn after the last update: which eighths, and in which directions a different level is drawn next
  // to each eighth (its seam faces show there); what faces the camera is worked out per frame
  struct Vis { const LodGPU* g; uint8_t mask; uint8_t seams[8]; };
  std::vector<Vis> vis_;
  std::unordered_map<uint64_t, uint8_t> maskOf_;  // tile key -> eighths drawn
  LodStats stats_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  std::vector<std::pair<int, uint64_t>> wanted_;  // missing columns, best first (level-major: coarse first)
};
