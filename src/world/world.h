#pragma once
#include <unordered_map>
#include <unordered_set>
#include <climits>
#include <shared_mutex>
#include <memory>
#include <functional>
#include <vector>
#include <string>
#include <map>
#include "core/math.h"
#include "core/util.h"
#include "world/chunk.h"
#include "phys/support.h"
#include "world/registry.h"
#include "gen/worldgen.h"

struct AABB {
  vec3 mn, mx;
  bool overlaps(const AABB& o) const {
    return mn.x < o.mx.x && mx.x > o.mn.x && mn.y < o.mx.y && mx.y > o.mn.y && mn.z < o.mx.z && mx.z > o.mn.z;
  }
};

struct RayHit {
  bool hit = false;
  ivec3 cell;
  int face = 2;      // face of the hit geometry (DIRS index)
  int layer = 0;
  vec3 point;
  float t = 0;
  bool boundaryFace = true;  // true if hit face lies on the cell boundary
};

// shared ray / collision helpers (world cells and rigid-body cells)
bool rayBox(vec3 o, vec3 d, vec3 mn, vec3 mx, float& tEnter, int& face);
bool rayTri(vec3 o, vec3 d, vec3 a, vec3 b, vec3 c, float& t);
bool rayCell(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, bool hitLiquids, float& t, int& face, int& layer, bool& boundary);
// skipLayers: bit i leaves layer i out (a lamp's own glowing part when testing the light it gives)
bool rayCellLight(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, float tMin, float& t, int& face, unsigned skipLayers = 0);
bool pointInCellLight(const Registry& reg, uint32_t s, vec3 base, vec3 p);  // p inside what rayCellLight tests
bool rayCellTint(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, float t0, float t1);
void cellCollision(const Registry& reg, uint32_t s, vec3 base, std::vector<AABB>& out);

// Region-file storage of modified chunks (8x8x8 chunks per file). Untouched chunks are regenerated.
class ChunkStore {
 public:
  void open(const std::string& dir);
  bool load(ivec3 cpos, std::vector<uint8_t>& out);
  void put(ivec3 cpos, std::vector<uint8_t> data);
  void flush();  // write dirty regions
  bool enabled() const { return !dir_.empty(); }
  std::vector<ivec3> allChunks();

 private:
  struct Region { std::map<uint32_t, std::vector<uint8_t>> chunks; bool loaded = false, dirty = false; };
  Region& region(ivec3 r);
  std::string dir_;
  std::unordered_map<ivec3, Region, IVec3Hash> regions_;
  std::mutex mu_;
};

class World {
 public:
  using ChunkPtr = std::shared_ptr<Chunk>;
  World(Registry& reg) : reg_(reg) {}
  ~World();
  void init(const GenParams& params, const std::string& saveDir);
  Registry& reg() { return reg_; }
  WorldGen& gen() { return gen_; }

  ChunkPtr chunk(ivec3 c) const;
  uint32_t get(int x, int y, int z) const;
  uint32_t get(ivec3 p) const { return get(p.x, p.y, p.z); }
  enum SetFlags { SET_NOTIFY = 1, SET_FROM_NET = 2, SET_FROM_SIM = 4 };
  bool set(int x, int y, int z, uint32_t state, int flags = SET_NOTIFY);
  bool set(ivec3 p, uint32_t s, int flags = SET_NOTIFY) { return set(p.x, p.y, p.z, s, flags); }
  std::function<void(ivec3 pos, uint32_t oldS, uint32_t newS, int flags)> onChange;
  // many edits at once (rigid bodies detaching/landing): one lock per chunk, no per-cell onChange.
  // `expect` (optional, same length) skips cells whose current state differs. Returns touched chunks.
  // oldOut (optional): what each cell held before (a cell in a chunk that is not loaded: its new state, unchanged)
  std::vector<ivec3> setBulk(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>* expect = nullptr,
                             std::vector<uint8_t>* applied = nullptr, std::vector<uint32_t>* oldOut = nullptr);
  // state <-> bytes using the world's saved id tables (bodies, network)
  void writeState(ByteWriter& w, uint32_t s) const;
  void writeLayer(ByteWriter& w, const Layer& l) const;
  // lenient: ids beyond the name tables are taken as they are (states made before any file was read)
  void readLayer(ByteReader& r, Layer& l, uint16_t& fileModelId, bool lenient) const;
  uint32_t readState(ByteReader& r) const;

  // streaming
  // The chunks within radiusChunks across and vRadiusChunks up and down (and the terrain's surface) of the centre's
  // chunk, by whole groups of 2 x 2 columns: those whose middle lies within the radius of the middle of that chunk.
  // (Chunks are drawn by groups of 2 x 2 x 2, see LodManager::chunkVisible: one the edge cut through would be
  // loaded, meshed and lit for nothing.)
  // extra: more places to keep loaded (the host of a multiplayer game loads the chunks around every player, so
  // their edits, falling sand and bodies work there), within extraRadius chunks of each
  void update(vec3 center, int radiusChunks, int vRadiusChunks, const std::vector<vec3>& extra = {}, int extraRadius = 0);
  // chunks something needs whatever the distance (commands editing far away): loaded first, and kept while pinned
  void setPinned(const std::vector<ivec3>& chunks);
  bool chunkReady(ivec3 c) const;
  bool neighborsReady(ivec3 c) const;
  // Whether chunk c can be meshed as far as its six neighbours go: each is generated, or will not be loaded as long as
  // update() wants what it wants now. That is one in a column it loads none of (past the render distance), or one
  // above or below the chunks it loads in c's own column. A neighbour beside c in a column loaded to another height
  // (a valley beside a mountain) is waited for, as before: distant terrain draws that part. (snapshot() continues
  // c's own edge into a neighbour that is not there.)
  bool neighborsSettled(ivec3 c) const;
  // whether chunk c will be meshed (WorldView) once it and the neighbours on their way are generated: it is loaded
  // or wanted, within a chunk of the render distance, and its neighbours are settled as above. Any thread.
  bool meshSoon(ivec3 c) const;
  // PAD^3 cells: chunk c and a layer of its 26 neighbours. Where a neighbour is not there, c's own edge goes on into
  // it, as if the ground went on: no faces against it, and textures that join their neighbours join as across any
  // other chunk's edge.
  void snapshot(ivec3 c, uint32_t* padded) const;
  std::vector<ChunkPtr> loadedChunks() const;
  // chunks dropped by update() since the last call (their meshes and light go too)
  std::vector<ivec3> takeUnloaded();
  // chunks that need (re)meshing, collected as they are flagged instead of found by scanning every chunk
  void markMesh(Chunk& c);
  std::vector<ivec3> takeMeshDirty();
  size_t loadedCount() const;
  int pendingGeneration() const { return genPending_.load(); }
  // a modified chunk as saved bytes (serializeChunk), loaded or not; false if it was never modified
  bool chunkBlob(ivec3 c, std::vector<uint8_t>& out);
  std::vector<ivec3> modifiedList() const;
  void storeChunk(ivec3 c, std::vector<uint8_t> data);  // saved bytes for a chunk that is not loaded (network)
  ChunkStage chunkStage(ivec3 c) const;  // (Empty when not loaded)
  // for clients: a function that supplies authoritative chunk data instead of the generator
  std::function<bool(ivec3, std::vector<uint8_t>&)> chunkOverride;
  void replaceChunkData(ivec3 c, const std::vector<uint8_t>& data);  // network: authoritative data arrived
  // what newly generated chunks left that may hang on nothing (WorldGen::settle), for the rigid bodies to check
  // once the chunks around are there and to drop if it floats
  std::vector<LooseCheck> takeLoose();
  // Chunks that were loaded, edited or unloaded since the last call (only collected while turned on): the GPU light
  // tracer keeps its copy of the world's light-blocking cells up to date with it.
  void setChangeFeed(bool on);
  std::vector<ivec3> takeChanged();

  // queries
  RayHit raycast(vec3 origin, vec3 dir, float maxDist, bool hitLiquids = false) const;
  void collisionBoxes(const AABB& area, std::vector<AABB>& out) const;
  bool isLiquidAt(vec3 p) const;
  int columnTop(int cx, int cz) const;  // highest light-blocking voxel y in a chunk column (or INT_MIN)

  // persistence
  std::vector<uint8_t> serializeChunk(const Chunk& c) const;
  bool deserializeChunk(const std::vector<uint8_t>& data, uint32_t* cells) const;
  void saveAll();
  // edited or saved chunks (distant terrain shows them, see lod/lod.h)
  void modifiedChunksIn(ivec3 cmin, ivec3 cmax, std::vector<ivec3>& out) const;  // inclusive chunk box
  bool modifiedCells(ivec3 c, uint32_t* out);  // CS3 cells of a modified chunk, loaded or saved
  // CS3 cells of any chunk as it is: modified (loaded or saved), else loaded, else as the generator makes it (cols:
  // its columns, when the caller has them: WorldGen::chunkColumns). Any thread. (Distant terrain made from the real
  // voxels.)
  void realCells(ivec3 c, uint32_t* out, const ColumnInfo* cols = nullptr);
  std::vector<ivec3> takeModifiedQueue();       // chunks edited since the last call
  ChunkStore& store() { return store_; }
  std::vector<std::string> texNameTable, modelNameTable;  // saved id -> name tables (file ids)
  std::vector<int> texRemap, modelRemap;                  // file id -> current id
  std::vector<int> texToFile, modelToFile;                // current id -> file id (models: -1, none)
  std::vector<std::vector<std::pair<int, int>>> modelExpand;  // file id of a retired model -> its layers
  // one saved layer as layers of this game (more than one for a model that layers now build)
  int fileLayers(uint16_t fileModel, const Layer& in, Layer* out, int room) const;
  uint16_t fileTex(int id) const;
  uint16_t fileModel(int id) const;
  void setNameTables(const std::vector<std::string>& tex, const std::vector<std::string>& models);

  // The world's clock, the same for everyone in it: saved with the world, and the host's in a shared game.
  double time = 0.3;      // time of day 0..1 (0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset)
  int64_t day = 0;        // days gone by: the moon's phase follows them (see moonPhaseAt)
  bool timeCycle = true;  // time passes (a day lasts 20 minutes)
  double days() const { return (double)day + time; }
  void addTime(double d) {
    double t = time + d, f = std::floor(t);
    day += (int64_t)f;
    time = t - f;
  }

 private:
  void generateJob(ChunkPtr c);
  void finishChunk(Chunk& c, const uint32_t* cells);
  void updateColumnTop(ivec3 cpos, int localTop);
  void markModified(ivec3 c);
  void noteChanged(ivec3 c) {
    if (!feedOn_.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> l(feedMu_);
    feed_.push_back(c);
  }
  std::atomic<bool> feedOn_{false};
  std::mutex feedMu_;
  std::vector<ivec3> feed_;
  Registry& reg_;
  WorldGen gen_;
  ChunkStore store_;
  mutable std::shared_mutex mapMu_;
  std::unordered_map<ivec3, ChunkPtr, IVec3Hash> chunks_;
  std::atomic<int> genPending_{0};
  std::atomic<bool> shutting_{false};
  mutable std::mutex colMu_;
  std::unordered_map<uint64_t, int> columnTop_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  mutable std::mutex modMu_;
  std::unordered_set<ivec3, IVec3Hash> modified_;
  std::vector<ivec3> modQueue_;
  std::mutex queueMu_;
  std::vector<ivec3> unloaded_;
  std::unordered_set<ivec3, IVec3Hash> meshDirty_;
  // streaming bookkeeping: the wanted chunks, nearest first, rebuilt only when the centre or radius changes
  struct Want { ivec3 c; int d; };
  std::vector<Want> want_;
  size_t wantCursor_ = 0;  // every wanted chunk before this one is loaded or being generated
  ivec3 wantCenter_{INT32_MIN, 0, 0};
  int wantR_ = -1, wantVR_ = -1, wantExtraR_ = 0;
  std::vector<ivec3> wantExtra_;
  std::vector<ivec3> pinned_;
  std::unordered_set<ivec3, IVec3Hash> pinnedSet_;
  uint32_t pinVersion_ = 0, wantPinVersion_ = ~0u;
  std::unordered_map<uint64_t, int> surfaceChunk_;  // column -> chunk y of its terrain surface
  // what update() wants now, for neighborsSettled() and meshSoon() on any thread (under mapMu_): the chunks, their
  // columns, and the centre chunk and radius chunks are meshed within (WorldView::update)
  std::unordered_set<ivec3, IVec3Hash> wantSet_;
  std::unordered_set<uint64_t> wantCols_;
  ivec3 meshCenter_{INT32_MIN, 0, 0};
  int meshR_ = -1;
  bool settledLocked(ivec3 c) const;
  static uint64_t colKey(int cx, int cz) { return ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cz; }
  std::mutex looseMu_;
  std::vector<LooseCheck> loose_;
};
