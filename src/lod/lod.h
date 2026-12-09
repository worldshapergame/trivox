#pragma once
// Distant terrain with no end: rings of LOD tiles around the full-detail chunks, each level made of coarse voxels
// twice as big as the one inside it (2, 4, 8 ... voxels), so the cost grows with the logarithm of the distance.
//
// A level-k tile is 64^3 coarse voxels of 2^k voxels each. Level k covers a sphere of radius q * 2^k voxels around
// the camera, so a coarse voxel looks about as big on screen wherever its level begins: q is worked out from the
// size of the 3D picture so that this is a set number of pixels (LodRings). Each eighth of a tile is drawn only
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
#include <climits>
#include <cmath>
#include "core/math.h"
#include "gfx/renderer.h"
#include "lod/lodmesh.h"

class World;
class WorldView;
class Registry;
class WorldGen;
struct CoarseGrid;
struct ColumnInfo;

// Edited and saved chunks laid over generated coarse voxels (cells up to a chunk's size): their cells are made from
// their voxels (see lod.cpp)
void lodOverlayEdits(World& w, Registry& reg, CoarseGrid& G);
// The same for any chunks whose voxels are known. list: the chunks; voxelsOf(chunk, out): its CS^3 voxels, false
// when it has none after all; seed: the world's.
void lodOverlayChunks(Registry& reg, uint32_t seed, CoarseGrid& G, const std::vector<ivec3>& list,
                      const std::function<bool(ivec3, uint32_t*)>& voxelsOf);

// Exact tiles: a tile column made from the real voxels of the chunks that hold its surface, laid over the column the
// generator made (G, from generateCoarse) as edited chunks are. So it shows what chunks show there, shrunk by the same
// rules: overhangs, the mouths of caves, sand that slid, every edit.
//   The chunks, found as they are made (LodExactList):
//   - first, under each column of chunks of the tile (not its pad), from as deep as anything there can be open to
//     its highest cell: the lowest ground there and a cell around (the grid's, where a house is dug in, and the
//     columns' heights, which show a cliff at the side down to the ground beside it), less as deep as overhangs can
//     open the ground there (WorldGen::overhangDepth: by the least of their noise there and the most mountainous
//     column); and the modified chunks of the whole grid, pad and all (`modified`), as lodOverlayEdits lays them
//     over a tile that is not exact;
//   - then what the real voxels hold over those, in the tile's columns: a chunk with matter in its top layer brings
//     in the one over it (the sparse top of a crown, which the outline rule left out of the grid; a roof), and a
//     chunk so brought in that holds matter at a side, the one beside it.
class LodExactList {
 public:
  std::vector<ivec3> chunks;  // to be made: the first ones, then those brought in, in the order they came
  void start(const CoarseGrid& G, const WorldGen& g, const std::vector<ivec3>& modified);
  // chunks[i] was made (cells: its voxels): the chunks it brings in join the list
  void made(const Registry& reg, size_t i, const uint32_t* cells);
  // the chunks in the order lodOverlayChunks takes them (what the outline rule keeps of one chunk can depend on what
  // it kept of a chunk before)
  std::vector<ivec3> ordered() const;
  // the columns of a chunk in the tile's columns, as WorldGen::chunkColumns gives them (null: not in them, or
  // dropped): start() works them out, and every chunk of the column takes them
  const ColumnInfo* columns(ivec3 c) const;
  void dropColumns();

 private:
  std::unordered_set<ivec3, IVec3Hash> have_;
  std::vector<int> top_;  // per column of chunks of the tile: its highest first chunk (the surface's)
  std::vector<ColumnInfo> cols_;  // ...its columns (WorldGen::kChunkCols^2 each)
  int cx0_ = 0, cz0_ = 0, n_ = 0, ymax_ = 0;  // the tile's columns of chunks; the highest chunk brought in
  size_t first_ = 0;
  int column(ivec3 c) const;  // (-1: not in the tile's columns)
};
//   realCells(chunk, out, columns): its CS^3 voxels as they are (World::realCells; columns: its columns for the
//   generator, or null), asked for once per chunk. Returns how many chunks were laid over; made (optional): which,
//   in the order they were laid.
int lodMakeExact(Registry& reg, uint32_t seed, CoarseGrid& G, const WorldGen& g, const std::vector<ivec3>& modified,
                 const std::function<void(ivec3, uint32_t*, const ColumnInfo*)>& realCells,
                 std::vector<ivec3>* made = nullptr);
// The modified chunks of the world that reach into a grid (and above it, as far as a building may stand)
void lodModifiedIn(World& w, const CoarseGrid& G, std::vector<ivec3>& list);

constexpr int LOD_MAX_LEVELS = 20;  // (cells of a million voxels: a level reaches twice as far as the one before)

// How far each level reaches.
//   q: the radius of a level over the size of its cells. A cell of level k is 2^k voxels and its level begins at
//      q * 2^(k-1) voxels, so there it looks 2 / q of the focal length big: q = 2 * focal length / pixels makes that
//      a set number of pixels. q moves in steps of an eighth of a doubling (step()), so that a window pulled a little
//      wider or a resolution going up and down does not move every level.
//   pressure: 0 as set. When the tiles would take more memory than the budget, the first step gives up the crossed
//      cards (cards(), where the levels have them), the next the half tops of the ground on the levels past
//      kHalfNear (halfTops()); with each further step every level is made coarser, by an eighth of a doubling, down
//      to kMinQ. (All levels alike: each takes about as many tiles as any other, so the far ones alone would have to
//      get several times coarser to save as much.)
struct LodRings {
  static constexpr float kMinQ = 64;
  static constexpr int kHalfSteps = 1;  // steps of pressure on the ground's tops before any level gets coarser
  static constexpr int kHalfNear = 2;   // the levels whose ground keeps its half tops under pressure
  float q = 192;
  int pressure = 0;
  int cardLevels = 0;  // the levels with crossed cards, as set (LodManager::setCardLevels)
  int cardSteps() const { return cardLevels > 0 ? 1 : 0; }  // steps of pressure on the cards (the first)
  bool cards(int level) const { return level <= cardLevels && pressure < cardSteps(); }
  bool halfTops(int level) const { return pressure < cardSteps() + kHalfSteps || level <= kHalfNear; }
  int coarserSteps() const { return pressure > cardSteps() + kHalfSteps ? pressure - cardSteps() - kHalfSteps : 0; }
  static float step(int n) { return kMinQ * std::pow(2.0f, (float)n * 0.125f); }  // the n-th q there is
  static int stepOf(float q);                                // the step nearest to a q
  static int nextStep(int now, float q);                      // the step to use for a q wanted, coming from step `now`
  int maxPressure() const;                                    // beyond it nothing gets coarser
  float qNow() const;                                         // q under the pressure
  // the radius of level k (voxels); level 1 also reaches past the loaded chunks (nearVoxels), and each level at
  // least half a tile past the one inside it
  float radius(int level, float nearVoxels = 0) const;
  int levels(float reachVoxels, float nearVoxels) const;      // how many levels it takes to reach that far
  // Tile columns a level holds: those its radius touches, and a few more behind a moving camera.
  double columns(int level, float nearVoxels) const;
};

struct LodStats {
  int columns = 0, tiles = 0, drawn = 0, jobs = 0, queued = 0, levels = 0;
  int stalled = 0;   // columns made but not shown: no room on the GPU (the coarser level shows there; tried again)
  size_t gpuBytes = 0, cpuBytes = 0;
  double genMs = 0;  // average time to make one tile column (generate, mesh, light)
  int made = 0;      // tile columns made since the world was opened
  float pixels = 0;  // how big a cell looks where its level begins, in pixels of the 3D picture (near levels)
  float coarser = 1; // how much bigger the budget makes coarse voxels look than the setting asks (1: as set)
  int pressure = 0;  // steps taken to stay within the memory budget (LodRings)
  bool cardsOff = false;   // ...the first of them: no crossed cards
  bool wholeTops = false;  // ...then far ground in whole cells, without its half tops
  int coarserSteps = 0;    // ...and those that made every level coarser
  size_t gpuBudget = 0, cpuBudget = 0;
  bool settling = false;  // the levels are about to move: the picture changed its size, or memory has room again
  float relightLoad = 0;  // seconds of work a second that lighting the tiles again takes as the sun moves (lately)
  int exact = 0;          // columns made from the real voxels (exact tiles: LodManager::setExactLevels)
  int exactWaiting = 0;   // ...shown columns of those levels still to be made so, or being made
  int exactWaitingInView = 0;  // ...of those, the ones in view
  double exactMs = 0;     // average work to make one exact column (all its batches)
  int exactMade = 0;      // exact columns made since the world was opened
  double exactWorkMs = 0; // ...the work of all their batches, those still being made too (time passed)
  double exactCpuMs = 0;  // ...the processor time it took (less than the time passed when other threads had the core)
};

struct LodTiles;      // a column's tiles as a job made them (lod.cpp)
struct LodExactWork;  // a column being made exact, in batches (lod.cpp)

// What a tile column of each level takes in bytes (index: level, up to LOD_MAX_LEVELS), made with whole cells [0]
// and with half tops [1].
struct LodCosts {
  double gpu[2][LOD_MAX_LEVELS + 1] = {}, cpu[2][LOD_MAX_LEVELS + 1] = {};
  double cardGpu[LOD_MAX_LEVELS + 1] = {}, cardCpu[LOD_MAX_LEVELS + 1] = {};  // ...and what its crossed cards add
};

class LodManager {
 public:
  ~LodManager();
  void init(World* w, Renderer* r, WorldView* v);
  void shutdown();  // waits for jobs, drops all tiles
  // main thread, every frame: pick the tiles, start jobs, work out what is drawn
  //   pixels: how big a coarse voxel may look (detailPixels); focalPx: the focal length of the 3D picture in its
  //   pixels (half its height over the tangent of half the field of view); reachVoxels: how far tiles go;
  //   nearVoxels: how far full-detail chunks are loaded (level 1 reaches past them)
  void update(const Camera& cam, const SkyState& sky, bool enabled, float pixels, float focalPx, float reachVoxels, float nearVoxels);
  // the Distant detail setting (0 low .. 3 ultra) in pixels a coarse voxel may look
  static float detailPixels(int detail);
  // The resolution scale the levels go by while the 3D resolution is automatic. That scale moves with the view
  // (finer over near ground, coarser towards the horizon); the levels follow it down within seconds and up by a
  // quarter of a percent a second, so that looking around does not make the tiles anew. follow: the value so far
  // (0: none yet); dt: seconds since.
  static float followScale(float follow, float scale, float dt);
  // The memory the tiles may take (bytes in use on the GPU and on the CPU). Over it, every level gets coarser.
  void setBudget(size_t gpuBytes, size_t cpuBytes) { gpuBudget_ = gpuBytes; cpuBudget_ = cpuBytes; }
  // Exact tiles: the columns of levels 1 to n that are drawn are made again from the real voxels (lodMakeExact),
  // those in view first, then the nearest, in batches of a few chunks at the lowest priority, so that nothing else
  // waits for them; and not while many quick columns wait to be made. They show what chunks show, shrunk: overhangs,
  // cave mouths, sand that slid, every edit. 0: none (phones 1, computers 2).
  void setExactLevels(int n) { exactMax_ = std::clamp(n, 0, 5); }
  int exactLevels() const { return exactMax_; }
  // ...and the share of one core their batches may take, in processor time, on average over a few seconds (0: what
  // their job slots give). Phones: half.
  void setExactShare(float share) { exactShare_ = std::max(0.0f, share); }
  // Whether the tiles' colours are those the world shader shows with surface depth on (see meshLodTile). When it
  // changes, every tile column is made again, a few at a time, the earlier ones showing until then.
  void setShaded(bool on);
  // Crossed cards for the leaves and the wood of trees of levels 1 to n (meshLodTile; 0: none). The Distant trees
  // setting: computers 3, phones none.
  // When it changes, the columns of the levels concerned are made again, a few at a time.
  void setCardLevels(int n) { rings_.cardLevels = std::clamp(n, 0, LOD_MAX_FEATURE_LEVEL); }
  int cardLevels() const { return rings_.cardLevels; }
  // The least pressure at which the tiles fit the budgets. gpu and cpu: what they take then. cardLevels: as
  // setCardLevels.
  static int fitPressure(float q, float reachVoxels, float nearVoxels, const LodCosts& perColumn, double gpuBudget, double cpuBudget,
                         double* gpu = nullptr, double* cpu = nullptr, int cardLevels = 0);
  // tests: of points all around the camera out to the reach, those no level draws and those more than one draws
  void coverage(const vec3& p, int& points, int& holes, int& doubles) const;
  // tests: every other tile column of a level is taken away, as if its tiles had found no room on the GPU (it is not
  // made again). The levels around have to go on covering its place.
  void testStall(int level);
  bool active() const { return enabled_; }
  float reach() const { return reach_; }
  // the tiles to draw, nearest first, for a frame drawn in two depth ranges: `far` for farCam (from just before
  // nearCam.zfar out), `near` for nearCam (up to its zfar)
  void drawLists(const Camera& nearCam, const Camera* farCam, float fogEnd, std::vector<LodDraw>& far, std::vector<LodDraw>& near) const;
  bool drawWhole = false;  // tests: every eighth of a tile in view is drawn, with the faces of all directions
  // a world chunk is drawn when its whole group of 2x2x2 chunks is meshed, or no LOD tile is there yet
  bool chunkVisible(ivec3 c) const;
  const LodStats& stats() const { return stats_; }
  const LodRings& rings() const { return rings_; }

 private:
  struct Column {
    int level = 0, tx = 0, tz = 0;
    bool ready = false, inflight = false, relighting = false;
    bool half = true;            // its tiles were made with half tops (LodRings::halfTops when its job began)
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
    bool letGo = false;          // outside a ring that got smaller: not kept for a camera that might come back
    bool exact = false;          // its tiles were made from the real voxels (setExactLevels)
    bool cards = false;          // ...with crossed cards (LodRings::cards when its job began)
    size_t cardGpu = 0, cardCpu = 0;  // ...the bytes those take
    double exactAfter = 0;       // ...not tried again before then (its exact tiles found no room on the GPU)
    bool shown = false;          // some of its tiles were drawn at the last update
    std::shared_ptr<LodExactWork> work;  // being made from the real voxels: what is gathered so far
    mutable bool over = false;   // drawnOver(), worked out once an update
    mutable uint32_t overAt = 0;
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
  struct ExactJob;
  void startExact(Column& c, const SkyState& sky);  // making it exact, on from where it was left
  void exactBatch(const std::shared_ptr<ExactJob>& job);
  void takeTiles(Column& c, const LodTiles& t, bool half, bool cards, bool exact, double ms);  // a job's tiles, made
  void startRelight(Column& c, const SkyState& sky);
  void dropColumn(uint64_t key);
  void clearAll();
  float estimateHeight(int level, int tx, int tz);

  World* w_ = nullptr;
  Renderer* ren_ = nullptr;
  WorldView* view_ = nullptr;
  bool enabled_ = false;
  bool shaded_ = true;
  int kmax_ = 0;
  float reach_ = 0, near_ = 0;
  LodRings rings_;
  int qStep_ = -1;             // the step q is at (LodRings::step); -1: none yet
  double qWantedSince_ = 0;    // since when another step is wanted (it is taken after a moment)
  int qWanted_ = -1;
  size_t gpuBudget_ = (size_t)256 << 20, cpuBudget_ = (size_t)192 << 20;
  double governAt_ = 0, easeAt_ = 0;  // when the budget is looked at next, and when pressure may next be let off
  float pixels_ = 0;                   // the setting at the last update
  bool easing_ = false;                // the budget lets the levels get finer again, a step at a time
  float ringR_[LOD_MAX_LEVELS + 1] = {};  // how far each level reached at the last update
  // bytes the columns of each level take, and how many there are: made with whole cells [0], with half tops [1]
  double lvGpu_[2][LOD_MAX_LEVELS + 1] = {}, lvCpu_[2][LOD_MAX_LEVELS + 1] = {};
  int lvN_[2][LOD_MAX_LEVELS + 1] = {};
  double lvCardGpu_[LOD_MAX_LEVELS + 1] = {}, lvCardCpu_[LOD_MAX_LEVELS + 1] = {};  // ...their crossed cards
  int lvCardN_[LOD_MAX_LEVELS + 1] = {};
  // what crossed cards add to a column of each level, as a share of the column, on the GPU [0] and the CPU [1]: as
  // they took when last there (init: as in the default world)
  double cardShare_[2][LOD_MAX_LEVELS + 1] = {};
  bool covered(int level, int tx, int tz) const;
  bool drawnOver(const Column& c) const;
  bool amongChunks(const vec3& p, const vec3& mn, const vec3& mx) const;
  int top_ = 0;                // the highest level there are columns of
  mutable uint32_t overStamp_ = 1;
  std::unordered_map<uint64_t, Column> cols_;
  std::unordered_map<uint64_t, float> heightEst_;
  std::atomic<int> inflight_{0};
  int relights_ = 0;
  int exactMax_ = 0;   // levels made exact
  int exactJobs_ = 0;  // exact columns being made (not counted against the quick columns' jobs)
  std::atomic<bool> exactPause_{false};  // a quick column waits: exact columns hand their workers back
  double exactMsSum_ = 0;
  int exactCount_ = 0;
  std::atomic<int64_t> exactWorkUs_{0};  // the work of all exact batches (microseconds)
  std::atomic<int64_t> exactCpuUs_{0};   // ...the processor time it took
  float exactShare_ = 0;
  // the processor time exact batches may have had by now (exactShare_: it grows by the share each second; no limit,
  // the most there is). A batch goes on while exactCpuUs_ is less.
  std::atomic<int64_t> exactAllowUs_{INT64_MAX};
  double exactAllowAt_ = 0;
  double relightMs_ = 0, relightSince_ = 0;  // the work of the re-lighting jobs that came back since then
  float relightLoad_ = 0;
  double genMsSum_ = 0;
  int genCount_ = 0;
  // the tiles drawn after the last update: which eighths, and in which directions a different level is drawn next
  // to each eighth (its seam faces show there); what faces the camera is worked out per frame
  struct Vis { const LodGPU* g; uint8_t mask; uint8_t seams[8]; };
  std::vector<Vis> vis_;
  std::unordered_map<uint64_t, uint16_t> maskOf_;  // tile key -> eighths drawn, +256 when its column is exact
  LodStats stats_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  std::vector<std::pair<int, uint64_t>> wanted_;  // missing columns, best first (level-major: coarse first)
};
