#include "lod/lod.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <thread>
#include <unordered_set>
#include <chrono>
#include "core/jobs.h"
#include "core/util.h"
#include "world/world.h"
#include "world/chunk.h"
#include "game/worldview.h"
#include "gen/coarse.h"
#include "lod/lodreduce.h"

namespace {
const float kDetailPixels[4] = {12, 8, 6, 4};  // how big a coarse voxel may look where its level begins, per detail setting
const int kMaxStep = 40;                       // q up to 64 * 2^5 = 2048

}  // namespace

// a column's tiles as a job made them, to be put on the GPU
struct LodTiles {
  std::shared_ptr<LodOcc> occ;  // light-stopping cells
  std::vector<std::shared_ptr<LodMesh>> meshes;
  float hmin = 0, hmax = 0;  // voxel heights the column spans
  vec3 sunDir{0, 1, 0};      // the sun it was lit by
  bool sunUp = true;
};

// A column being made from the real voxels (LodManager::startExact), a batch at a time: the generator's grid, the
// chunks to lay over it and those gathered so far, kept as the world keeps chunks (a palette and indices, a few
// kilobytes where their voxels take 128)
struct LodExactWork {
  bool half = true;   // with half tops (as when it began)
  bool cards = false; // ...and crossed cards
  bool begun = false; // the grid and the list are made
  CoarseGrid G;
  LodExactList list;
  size_t next = 0;    // the chunks gathered: list.chunks[0, next)
  std::unordered_map<ivec3, PalettedStorage, IVec3Hash> kept;
  double ms = 0;      // the work of its batches so far
  std::atomic<bool> cancel{false};  // the column is gone, or made again: its batches stop
};

// what a batch of an exact column needs to know (LodManager::exactBatch)
struct LodManager::ExactJob {
  std::shared_ptr<LodExactWork> work;
  World* w = nullptr;
  int level = 1, tx = 0, tz = 0;
  vec3 sunDir{0, 1, 0};
  bool sunUp = true, shaded = true;
  std::weak_ptr<int> alive;
};

namespace {
// a batch of an exact column gathers chunks for this long (seconds), then hands the worker back
constexpr double kExactBatch = 0.05;
// ...and waits behind every other job (the quick columns' are 40 + 64 * levels at most)
constexpr int kExactPriority = 40 + 64 * (LOD_MAX_LEVELS + 2);
// ...and while more quick columns than this wait for a job, none is begun or gone on with
constexpr int kExactPauseQuick = 8;

// The tiles of a column from its grid: faces, light, and what stops the light (kept for re-lighting). cards: with
// crossed cards (meshLodTile)
void makeTiles(Registry& reg, const CoarseGrid& G, int level, vec3 sunDir, bool sunUp, bool shaded, bool cards, LodTiles& out) {
  out.occ = std::make_shared<LodOcc>();
  out.occ->build(reg, G);
  const int ty0 = floordiv(G.y0, LOD_N), ty1 = floordiv(G.y0 + G.ny - 1, LOD_N);
  for (int ty = ty0; ty <= ty1; ty++) {
    auto m = std::make_shared<LodMesh>();
    meshLodTile(reg, G, ty, *m, shaded, cards);
    if (m->empty()) continue;
    lightLodTile(*out.occ, level, ty, sunDir, sunUp, *m);
    out.meshes.push_back(m);
  }
  const float s = (float)G.s;
  out.hmin = G.y0 * s;
  out.hmax = (G.y0 + G.ny) * s;
  out.sunDir = sunDir;
  out.sunUp = sunUp;
}
}  // namespace

// Edited and saved chunks laid over the generated coarse voxels. All voxels of such a chunk are known, so its cells
// are made from them, in two rounds (so that no chunk's cells depend on which chunk came first):
//   1. What each cell is for the most part: ground (most of it is matter other than leaves; it shows what the
//      ground's top is made of), leaves, water or air. Ground has a half top where its lower half is half full
//      at least and its upper half less than that, as the generator's has.
//      What the generator drew there of a tree, a rock or a house stays as it drew it, while its material is still
//      in the cell. A chunk that is saved because water ran or sand fell in it, or that is edited elsewhere, so
//      shows them exactly as before; a felled tree goes.
//   2. Of the rest, walls, trunks, crowns and other thin things are kept by the outline rule (lod/lodreduce.h). The
//      ground takes no part in it. What is ground: per voxel column, the matter that stands without a gap on the
//      highest cell that is ground, less what is thinner than a cell and stands more than half a cell high on the
//      rest (walls, trunks and posts. The heights are opened with a window of a cell and a voxel, which leaves
//      slopes, steps and hills as they are; what the opening takes off the ground's small bumps is given back).
// With 16-voxel cells, trees are drawn in the share their crowns cover (WorldGen::coarseTrees), which one chunk
// cannot repeat: there, what the generator kept stays as long as leaves, or as much of anything else as a quarter
// of a layer, are left in the cell, and only cells without leaves go by the outline rule. With 32-voxel cells (a
// chunk each) the first round decides alone, and ground painted as canopy stays painted.
void lodModifiedIn(World& w, const CoarseGrid& G, std::vector<ivec3>& list) {
  const int s = G.s;
  // The grid ends a little above what the generator puts there; what is built may stand higher (kOverGrid voxels
  // at most: a tower of 340 m). The grid grows to hold it (see lodOverlayChunks).
  constexpr int kOverGrid = 1024;
  ivec3 vmin = G.voxelMin();
  ivec3 vmax = vmin + ivec3(G.nx * s, G.ny * s + kOverGrid, G.nz * s) - ivec3(1, 1, 1);
  w.modifiedChunksIn(ivec3(vmin.x >> CS_BITS, vmin.y >> CS_BITS, vmin.z >> CS_BITS), ivec3(vmax.x >> CS_BITS, vmax.y >> CS_BITS, vmax.z >> CS_BITS), list);
}

void lodOverlayEdits(World& w, Registry& reg, CoarseGrid& G) {
  if (G.s > CS) return;  // a chunk is less than one coarse voxel
  std::vector<ivec3> list;
  lodModifiedIn(w, G, list);
  if (list.empty()) return;
  lodOverlayChunks(reg, (uint32_t)w.gen().params().seed, G, list, [&](ivec3 c, uint32_t* out) { return w.modifiedCells(c, out); });
}

namespace {
constexpr int kChunkCols2 = WorldGen::kChunkCols * WorldGen::kChunkCols;
}

void LodExactList::start(const CoarseGrid& G, const WorldGen& g, const std::vector<ivec3>& modified) {
  chunks = modified;
  have_.clear();
  have_.insert(chunks.begin(), chunks.end());
  const int s = G.s;
  n_ = s <= CS ? LOD_N * s / CS : 0;
  cx0_ = floordiv((G.x0 + LOD_PAD) * s, CS);
  cz0_ = floordiv((G.z0 + LOD_PAD) * s, CS);
  top_.assign((size_t)n_ * n_, INT_MIN);
  cols_.assign((size_t)n_ * n_ * kChunkCols2, ColumnInfo());
  const int per = n_ ? CS / s : 1, reach = g.overhangReach();  // (cells along a chunk)
  for (int dz = 0; dz < n_; dz++)
    for (int dx = 0; dx < n_; dx++) {
      // the grid's rows: the lowest top of the ground there and a cell around (-1: under the grid), the highest cell
      // there
      int lo = G.ny, hi = -1;
      for (int l = -1; l <= per; l++)
        for (int i = -1; i <= per; i++) {
          const int gx = LOD_PAD + dx * per + i, gz = LOD_PAD + dz * per + l;
          const bool in = i >= 0 && l >= 0 && i < per && l < per;
          int ground = -1;
          for (int j = G.ny - 1; j >= 0; j--) {
            const size_t gi = G.idx(gx, j, gz);
            if (in && j > hi && G.cells[gi]) hi = j;
            const uint8_t k = G.kind[gi];
            if (k == LC_GROUND || k == LC_CANOPY) {
              ground = j;
              break;
            }
          }
          lo = std::min(lo, ground);
        }
      // the columns' heights there and one around (the generator's own: its chunks get them too), the lowest, the
      // highest and the most mountainous
      ColumnInfo* C = &cols_[(size_t)(dz * n_ + dx) * kChunkCols2];
      g.chunkColumns(cx0_ + dx, cz0_ + dz, C);
      float minH = 1e30f, maxH = -1e30f, mountain = 0;
      for (int k = 0; k < kChunkCols2; k++) {
        minH = std::min(minH, C[k].height);
        maxH = std::max(maxH, C[k].height);
        mountain = std::max(mountain, C[k].mountain);
      }
      // From the lowest ground (the grid's: a house dug in; the columns': a cliff at the side), less as deep as
      // overhangs can open it there (by the least of their noise there and the most mountainous column), to the
      // highest cell (voxels, v1 exclusive)
      const int ground = std::min((G.y0 + lo) * s, (int)std::floor(minH)), x0 = (cx0_ + dx) * CS - 1, z0 = (cz0_ + dz) * CS - 1;
      const float least = g.overhangLeast(ivec3(x0, ground - reach, z0), ivec3(x0 + CS + 1, (int)std::ceil(maxH), z0 + CS + 1));
      const int v0 = ground - g.overhangDepth(mountain, least), v1 = (G.y0 + std::max(lo, hi) + 1) * s;
      int& top = top_[(size_t)(dz * n_ + dx)];
      for (int cy = floordiv(v0, CS); cy <= floordiv(v1 - 1, CS); cy++) {
        const ivec3 c(cx0_ + dx, cy, cz0_ + dz);
        top = std::max(top, cy);  // (the surface's chunks only: a modified chunk high over it, a tower, does not count)
        if (have_.insert(c).second) chunks.push_back(c);
      }
    }
  // (in a fixed order, though any will do: see ordered())
  std::sort(chunks.begin(), chunks.end(), [](const ivec3& a, const ivec3& b) {
    return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
  });
  first_ = chunks.size();
  // (as high as a building may stand over the grid: see lodModifiedIn)
  ymax_ = floordiv((G.y0 + G.ny) * s + 1024, CS);
}

const ColumnInfo* LodExactList::columns(ivec3 c) const {
  const int k = column(c);
  return k < 0 || cols_.empty() ? nullptr : &cols_[(size_t)k * kChunkCols2];
}

void LodExactList::dropColumns() { std::vector<ColumnInfo>().swap(cols_); }

int LodExactList::column(ivec3 c) const {
  const int i = c.x - cx0_, k = c.z - cz0_;
  return i >= 0 && k >= 0 && i < n_ && k < n_ ? k * n_ + i : -1;
}

void LodExactList::made(const Registry& reg, size_t i, const uint32_t* cells) {
  const ivec3 c = chunks[i];
  if (column(c) < 0) return;
  // (matter: anything but air and water; and what is known not to be stays so, per state)
  uint32_t lastSt = 0;
  bool lastHolds = false;
  auto holds = [&](uint32_t st) {
    if (!st) return false;
    if (st != lastSt) lastSt = st, lastHolds = !(reg.state(st).flags & SF_LIQUID);
    return lastHolds;
  };
  auto bring = [&](ivec3 b) {
    if (b.y > ymax_ || !have_.insert(b).second) return;
    chunks.push_back(b);
  };
  // over it
  const ivec3 up = c + ivec3(0, 1, 0);
  if (!have_.count(up)) {
    bool any = false;
    for (int k = cidx(0, CS - 1, 0); k < CS3 && !any; k++) any = holds(cells[k]);
    if (any) bring(up);
  }
  // beside it, when it was brought in (lower down, what lies at a side is the ground of a hill beside a lower column)
  if (i < first_) return;
  static const int kDx[4] = {-1, 1, 0, 0}, kDz[4] = {0, 0, -1, 1};
  for (int d = 0; d < 4; d++) {
    const ivec3 b = c + ivec3(kDx[d], 0, kDz[d]);
    const int k = column(b);
    if (k < 0 || b.y <= top_[(size_t)k] || have_.count(b)) continue;
    bool any = false;
    for (int y = 0; y < CS && !any; y++)
      for (int u = 0; u < CS && !any; u++) {
        const int x = kDx[d] < 0 ? 0 : kDx[d] > 0 ? CS - 1 : u, z = kDz[d] < 0 ? 0 : kDz[d] > 0 ? CS - 1 : u;
        any = holds(cells[cidx(x, y, z)]);
      }
    if (any) bring(b);
  }
}

std::vector<ivec3> LodExactList::ordered() const {
  std::vector<ivec3> list = chunks;
  std::sort(list.begin(), list.end(), [](const ivec3& a, const ivec3& b) {
    return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x;
  });
  return list;
}

int lodMakeExact(Registry& reg, uint32_t seed, CoarseGrid& G, const WorldGen& g, const std::vector<ivec3>& modified,
                 const std::function<void(ivec3, uint32_t*, const ColumnInfo*)>& realCells, std::vector<ivec3>* made) {
  LodExactList L;
  L.start(G, g, modified);
  // (each chunk is kept as the world keeps chunks, a palette and indices, a few kilobytes where its voxels take
  // 128, until all are there: lodOverlayChunks goes over them twice)
  std::unordered_map<ivec3, PalettedStorage, IVec3Hash> kept;
  kept.reserve(L.chunks.size());
  std::vector<uint32_t> cells(CS3);
  for (size_t i = 0; i < L.chunks.size(); i++) {
    realCells(L.chunks[i], cells.data(), L.columns(L.chunks[i]));
    L.made(reg, i, cells.data());
    kept[L.chunks[i]].encode(cells.data());
  }
  L.dropColumns();
  const std::vector<ivec3> list = L.ordered();
  lodOverlayChunks(reg, seed, G, list, [&](ivec3 c, uint32_t* out) {
    kept.at(c).decode(out);
    return true;
  });
  if (made) *made = list;
  return (int)list.size();
}

void lodOverlayChunks(Registry& reg, uint32_t worldSeed, CoarseGrid& G, const std::vector<ivec3>& list,
                      const std::function<bool(ivec3, uint32_t*)>& voxelsOf) {
  const int s = G.s, level = G.level;
  if (s > CS || list.empty()) return;
  const int ny0 = G.ny;  // (it grows to hold what stands higher, and is cut back to what is used at the end)
  if (G.kind.size() != G.cells.size()) {  // (a grid that generateCoarse did not make)
    G.kind.resize(G.cells.size());
    for (size_t k = 0; k < G.kind.size(); k++)
      G.kind[k] = G.cells[k] && !(reg.state(G.cells[k]).flags & SF_LIQUID) ? LC_GROUND : LC_OPEN;
  }
  auto setHeight = [&](int ny) {
    G.ny = ny;
    G.cells.resize((size_t)G.nx * G.nz * ny, 0);  // (layers lie one after the other: see CoarseGrid::idx)
    G.kind.resize(G.cells.size(), LC_OPEN);
    if (!G.half.empty()) G.half.resize(G.cells.size(), 0);
  };
  // (when the function is left: the layers added that nothing was put in go again)
  struct Trim {
    CoarseGrid& G;
    int ny0;
    decltype(setHeight)& set;
    ~Trim() {
      coarseHalfTops(G);  // (what was put on a half cell of ground makes it a whole one)
      int ny = G.ny;
      const size_t layer = (size_t)G.nx * G.nz;
      // (and the layers that hold cards: see CoarseGrid::cards)
      coarseSortCards(G);
      const int low = std::max(ny0, G.cards.empty() ? 0 : (int)(G.cards.back().gi / layer) + 1);
      while (ny > low && std::all_of(G.cells.begin() + (ptrdiff_t)(layer * (size_t)(ny - 1)), G.cells.begin() + (ptrdiff_t)(layer * (size_t)ny),
                                     [](uint32_t c) { return c == 0; }))
        ny--;
      if (ny != G.ny) set(ny);
    }
  } trim{G, ny0, setHeight};
  {
    int top = G.ny;
    for (const ivec3& c : list) top = std::max(top, ((c.y + 1) * CS) / s - G.y0);
    if (top > G.ny) setHeight(top);
  }
  // The generator's ground, per column of the grid: its highest cell (-1: none). What is massive above that is
  // not ground: a beam, a bough, a roof.
  std::vector<int16_t> natTop((size_t)G.nx * G.nz, -1);
  for (int l = 0; l < G.nz; l++)
    for (int i = 0; i < G.nx; i++)
      for (int j = ny0 - 1; j >= 0; j--) {
        const uint8_t k = G.kind[G.idx(i, j, l)];
        if (k == LC_GROUND || k == LC_CANOPY) {
          natTop[(size_t)l * G.nx + i] = (int16_t)j;
          break;
        }
      }
  std::vector<uint32_t> cells(CS3);
  // the block a state shows as (coarseCube), looked up once per state
  std::unordered_map<uint32_t, uint32_t> cubes;
  uint32_t lastCubeSt = 0, lastCube = 0;
  auto cubeOf = [&](uint32_t st) -> uint32_t {
    if (st == lastCubeSt) return lastCube;
    auto it = cubes.find(st);
    if (it == cubes.end()) it = cubes.emplace(st, coarseCube(reg, st)).first;
    lastCubeSt = st;
    return lastCube = it->second;
  };
  // per state: 0 air, 1 liquid, 2 matter (most of its voxel filled), 3 small things (count as air); +4: leaves
  // (matter with holes); +8: a small thing that lies on the ground as its top
  std::unordered_map<uint32_t, uint8_t> kind;
  uint32_t lastSt = 0;
  uint8_t lastKind = 0;
  auto kindOf = [&](uint32_t st) -> uint8_t {
    if (st == lastSt) return lastKind;
    uint8_t k = 0;
    if (st) {
      auto it = kind.find(st);
      if (it != kind.end()) k = it->second;
      else {
        const bool holes = reg.state(cubeOf(st)).alpha[0] == AlphaMode::Cutout;  // (what it shows as: see coarseCube)
        const BlockState& b = reg.state(st);
        float vol = 0;
        for (int i = 0; i < b.n; i++) vol = std::max(vol, reg.model(b.l[i].model).volume);
        k = (b.flags & SF_LIQUID) ? 1 : vol >= 0.5f ? 2 : 3;
        if (k == 2 && holes) k |= 4;
        // (a slope's wedge, a slab, a step: it rests on its whole footprint and is a quarter voxel high or more.
        // Not what grows on the ground: a low bush of leaves)
        if (k == 3 && !holes && (b.flags & SF_COLLIDE) && b.contact[3] == 0xffff && b.colTop >= 4) k |= 8;
        kind.emplace(st, k);
      }
    }
    lastSt = st;
    lastKind = k;
    return k;
  };
  const int per = CS / s, vol = s * s * s;
  const bool outlines = level <= LOD_MAX_OUTLINE_LEVEL;  // (the outlines' counters hold cells up to 16 voxels)
  const bool shares = level > LOD_MAX_FEATURE_LEVEL;       // trees are drawn in shares, not from their voxels
  // the cells of leaves and of the wood of trees have cards (CoarseGrid::cards), made here anew
  const bool cards = !shares && G.withCards;
  std::unordered_set<ivec3, IVec3Hash> overlaid;  // (the chunks whose cells are made here)
  // The ground of the chunk in `cells`, whose first cell lies at `at` in the grid: its height over the chunk's floor
  // per voxel column (see above). Counted from the top of the highest cell of the column that is ground for the
  // most part (what is under that, caves and all, does not matter) and lies no more than a cell above the
  // generator's ground; with no such cell in the chunk, from its floor. Leaves are not ground.
  std::vector<uint8_t> ground((size_t)CS * CS), scratch((size_t)CS * CS), stands((size_t)CS * CS);
  auto findGround = [&](ivec3 at) {
    for (int d = 0; d < per; d++)
      for (int a = 0; a < per; a++) {
        int base = 0;
        const int gx = at.x + a, gz = at.z + d;
        if (gx >= 0 && gz >= 0 && gx < G.nx && gz < G.nz)
          for (int b = std::min(per - 1, natTop[(size_t)gz * G.nx + gx] + 1 - at.y); b >= 0; b--) {
            const int gy = at.y + b;
            if (gy < 0 || (gy < G.ny && G.kind[G.idx(gx, gy, gz)] == LC_GROUND)) {  // (under the grid lies ground)
              base = (b + 1) * s;
              break;
            }
          }
        for (int z = d * s; z < d * s + s; z++)
          for (int x = a * s; x < a * s + s; x++) {
            int h = base;
            for (; h < CS; h++) {
              const uint8_t k = kindOf(cells[(size_t)cidx(x, h, z)]);
              if ((k & 7) == 2) continue;
              if (k & 8) h++;  // what lies on the ground as its top
              break;
            }
            ground[(size_t)z * CS + x] = stands[(size_t)z * CS + x] = (uint8_t)h;
          }
      }
    // opened: the lowest of each window, then the highest of those (beside the chunk: as at its edge)
    const int r = s / 2;
    auto filter = [&](const std::vector<uint8_t>& in, std::vector<uint8_t>& out, bool alongX, bool lowest) {
      for (int v = 0; v < CS; v++)
        for (int u = 0; u < CS; u++) {
          int m = lowest ? 255 : 0;
          for (int k = std::max(0, u - r); k <= std::min(CS - 1, u + r); k++) {
            const int h = alongX ? in[(size_t)v * CS + k] : in[(size_t)k * CS + v];
            m = lowest ? std::min(m, h) : std::max(m, h);
          }
          (alongX ? out[(size_t)v * CS + u] : out[(size_t)u * CS + v]) = (uint8_t)m;
        }
    };
    filter(ground, scratch, true, true);
    filter(scratch, ground, false, true);
    filter(ground, scratch, true, false);
    filter(scratch, ground, false, false);
    for (size_t k = 0; k < ground.size(); k++)
      if ((int)stands[k] - (int)ground[k] <= r) ground[k] = stands[k];
  };
  // how many layers of a cell the ground takes, over the cell's footprint on average
  auto groundLayers = [&](int a, int b, int d) {
    int sum = 0;
    for (int z = 0; z < s; z++)
      for (int x = 0; x < s; x++) sum += std::clamp((int)ground[(size_t)(d * s + z) * CS + a * s + x] - b * s, 0, s);
    return (sum + s * s / 2) / (s * s);
  };

  // ---- what each cell is for the most part
  struct Cell {
    int a, b, d;
    uint32_t out;  // what it becomes (ground: what most of it is, until its top is known)
    uint8_t made;
  };
  std::vector<Cell> grounds;  // cells of ground: what they show comes from the ground's top
  std::vector<Cell> later;    // 16-voxel cells the generator drew that hold no leaves: stay if something stands
  std::vector<Cell> raises;   // air to become ground in its lower half at the end (half tops)
  std::vector<OutlineKeep> raised;  // ...of all chunks: the cell and what it shows
  std::vector<OutlineKeep> tops;    // cells of ground and what their top is made of, of all chunks (see topOf)
  // (16-voxel cells: bit per cell of each chunk that holds leaves, for the second round)
  std::vector<uint8_t> leafy(shares && outlines ? list.size() : 0, 0);
  // a vote for what most of some voxels are (Boyer-Moore)
  auto vote = [](uint32_t& cand, int& cnt, uint32_t v) {
    if (cand == v) cnt++;
    else if (cnt == 0) { cand = v; cnt = 1; }
    else cnt--;
  };
  for (size_t li = 0; li < list.size(); li++) {
    const ivec3 c = list[li];
    if (!voxelsOf(c, cells.data())) continue;
    const ivec3 at((c.x * CS) / s - G.x0, (c.y * CS) / s - G.y0, (c.z * CS) / s - G.z0);  // its first cell in the grid
    if (cards) overlaid.insert(c);
    grounds.clear();
    later.clear();
    raises.clear();
    auto put = [&](const Cell& k) {
      const int gx = at.x + k.a, gy = at.y + k.b, gz = at.z + k.d;
      const size_t gi = G.idx(gx, gy, gz);
      const uint8_t was = G.kind[gi];
      if (k.made == LC_GROUND) {
        if (was == LC_CANOPY) return;  // still ground under the same forest
        grounds.push_back(k);
      }
      if (G.cells[gi] == k.out && was == k.made) return;
      G.cells[gi] = k.out;
      G.kind[gi] = k.made;
      const size_t col = (size_t)gz * G.nx + gx;
      if (G.waterY[col] == gy && was != k.made) G.waterY[col] = -1;  // no longer the sea's surface
    };
    for (int b = 0; b < per; b++)
      for (int d = 0; d < per; d++)
        for (int a = 0; a < per; a++) {
          const int gx = at.x + a, gy = at.y + b, gz = at.z + d;
          if (gx < 0 || gy < 0 || gz < 0 || gx >= G.nx || gy >= G.ny || gz >= G.nz) continue;
          int n[4] = {0, 0, 0, 0}, leaves = 0, cnt = 0, leafCnt = 0, upper = 0;
          uint32_t cand = 0, leafCand = 0, liq = 0;  // (cand: of what is not leaves)
          for (int y = 0; y < s; y++)
            for (int z = 0; z < s; z++)
              for (int x = 0; x < s; x++) {
                const uint32_t st = cells[(size_t)cidx(a * s + x, b * s + y, d * s + z)];
                const uint8_t k = kindOf(st);
                n[k & 3]++;
                if (k == 1) liq = st;
                if ((k & 3) != 2) continue;
                if (k & 4) {
                  leaves++;
                  vote(leafCand, leafCnt, st);
                } else {
                  vote(cand, cnt, cubeOf(st));
                  upper += y * 2 >= s;
                }
              }
          if (!leafy.empty() && leaves >= 4) leafy[li] |= (uint8_t)(1u << ((b * per + d) * per + a));
          const size_t gi = G.idx(gx, gy, gz);
          const uint8_t was = G.kind[gi];
          // Ground: where most of the cell is matter other than leaves (a crown that reaches down to the ground
          // does not raise it). Leaves: where they alone are most of it.
          const int other = n[2] - leaves;
          Cell k{a, b, d, 0, LC_OPEN};
          if (other * 2 > vol) {
            k.made = LC_GROUND;
            k.out = cand;
          } else if (leaves * 2 > vol) {
            k.made = LC_GROWN;
            k.out = cubeOf(leafCand);
          } else if (n[1] * 2 > vol) {
            k.out = cubeOf(liq);
          }
          // Half tops, as the generator makes them (WorldGen::generateCoarse): ground whose lower half is at
          // least half full and whose upper half is less than half full is ground in its lower half. Where that
          // is most of the cell, it is ground here with a half top; where it is less, the cell is air for now and
          // becomes ground at the end, if nothing was put there and it has ground under it and air over it.
          if (!G.half.empty()) {
            const bool lowerHalf = (other - upper) * 4 >= vol && upper * 4 < vol;
            G.half[gi] = k.made == LC_GROUND && lowerHalf;
            if (lowerHalf && k.made == LC_OPEN && !k.out && (was == LC_OPEN || was == LC_GROUND)) {
              Cell r = k;
              r.out = cand;
              raises.push_back(r);
            }
          }
          // (a thin thing the generator drew in a cell that is ground for the most part, a trunk's foot: the
          // ground decides)
          if ((was == LC_THIN && k.made != LC_GROUND) || was == LC_GROWN || was == LC_BUILT) {
            // what the generator drew here of a tree, a rock or a house: it stays as drawn while its material is
            // still in the cell
            const uint32_t cube = G.cells[gi];
            bool mine = false;
            for (int y = 0; y < s && !mine; y++)
              for (int z = 0; z < s && !mine; z++)
                for (int x = 0; x < s && !mine; x++) {
                  const uint32_t st = cells[(size_t)cidx(a * s + x, b * s + y, d * s + z)];
                  mine = st && cubeOf(st) == cube;
                }
            if (mine) continue;
            // (16-voxel cells: a tree drawn in the share that crowns cover is a block of no voxel's material. It
            // stays while leaves are in the cell, or enough of anything else stands there)
            if (shares && was == LC_THIN && k.made == LC_OPEN && !k.out) {
              if (leaves >= 4) continue;
              if (other > 0) {
                later.push_back(k);
                continue;
              }
            }
          }
          put(k);
        }
    if (grounds.empty() && later.empty() && raises.empty()) continue;
    findGround(at);
    // What a cell of ground shows: what the ground's top is made of, where that lies in the cell or in the one
    // above (a layer of grass one voxel thick over dirt leaves the cell above mostly air: this one is the top
    // cell then, and shows the grass, not the dirt under it). Else what most of it is (0: nothing found).
    auto topOf = [&](const Cell& k) -> uint32_t {
      // (counted per material: a few lie there, and no one of them need be most of it. Where there are more than
      // the counters, the rarest give way)
      constexpr int kTops = 6;
      uint32_t tops[kTops] = {};
      int topCnt[kTops] = {};
      auto count = [&](uint32_t v) {
        int free = -1;
        for (int i = 0; i < kTops; i++) {
          if (topCnt[i] && tops[i] == v) {
            topCnt[i]++;
            return;
          }
          if (!topCnt[i] && free < 0) free = i;
        }
        if (free >= 0) {
          tops[free] = v;
          topCnt[free] = 1;
        } else {
          for (int i = 0; i < kTops; i++) topCnt[i]--;
        }
      };
      const int y0 = k.b * s, y1 = std::min(CS, y0 + 2 * s);
      for (int z = 0; z < s; z++)
        for (int x = 0; x < s; x++) {
          const int lx = k.a * s + x, lz = k.d * s + z;
          int h = stands[(size_t)lz * CS + lx];  // (as it stands: a rock on it is its top, a crown over it is not)
          if (h > y1) continue;
          // (counted from the top of the highest cell of ground, it may end lower in this column)
          auto holds = [&](int y) {
            const uint8_t q = kindOf(cells[(size_t)cidx(lx, y, lz)]);
            return (q & 7) == 2 || (q & 8);
          };
          while (h > y0 && !holds(h - 1)) h--;
          if (h > y0) count(cubeOf(cells[(size_t)cidx(lx, h - 1, lz)]));
        }
      int best = 0;
      for (int i = 1; i < kTops; i++)
        if (topCnt[i] > topCnt[best]) best = i;
      return topCnt[best] > 0 ? tops[best] : 0;
    };
    for (const Cell& k : grounds)
      if (const uint32_t top = topOf(k)) tops.push_back({G.idx(at.x + k.a, at.y + k.b, at.z + k.d), top});
    for (const Cell& k : raises) {
      const uint32_t top = topOf(k);
      if (top || k.out) raised.push_back({G.idx(at.x + k.a, at.y + k.b, at.z + k.d), top ? top : k.out});
    }
    // (16-voxel cells: as much as a quarter of a layer that is not leaves)
    for (const Cell& k : later) {
      int other = 0;
      for (int z = 0; z < s; z++)
        for (int x = 0; x < s; x++)
          for (int y = std::max(0, (int)ground[(size_t)(k.d * s + z) * CS + k.a * s + x] - k.b * s); y < s; y++)
            other += kindOf(cells[(size_t)cidx(k.a * s + x, k.b * s + y, k.d * s + z)]) == 2;
      if (other * 4 < s * s) put(k);
    }
  }
  // (when all is put: the air that is ground in its lower half; then a cell of ground shows its top where it is the
  // top of the ground, under no other cell of ground. Under that it shows what it is made of for the most part, as
  // the generator's cells under the top do)
  auto finish = [&]() {
    const size_t layer = (size_t)G.nx * G.nz;
    for (const OutlineKeep& r : raised) {
      if (G.cells[r.gi] || r.gi < layer || G.kind[r.gi - layer] != LC_GROUND) continue;
      if (r.gi + layer < G.cells.size() && G.cells[r.gi + layer]) continue;
      G.cells[r.gi] = r.st;
      G.kind[r.gi] = LC_GROUND;
      G.half[r.gi] = 1;
    }
    for (const OutlineKeep& t : tops)
      if (t.gi + layer >= G.cells.size() || G.kind[t.gi + layer] != LC_GROUND) G.cells[t.gi] = t.st;
  };
  // (the cards the generator made in those chunks go: the voxels known now make them anew)
  if (!overlaid.empty() && !G.cards.empty()) {
    const size_t layer = (size_t)G.nx * G.nz;
    G.cards.erase(std::remove_if(G.cards.begin(), G.cards.end(),
                                 [&](const CoarseCard& k) {
                                   const int gy = (int)(k.gi / layer), gz = (int)((k.gi % layer) / (size_t)G.nx), gx = (int)(k.gi % (size_t)G.nx);
                                   return overlaid.count(ivec3(floordiv((G.x0 + gx) * s, CS), floordiv((G.y0 + gy) * s, CS),
                                                               floordiv((G.z0 + gz) * s, CS))) != 0;
                                 }),
                  G.cards.end());
  }
  if (!outlines) {
    finish();
    return;
  }

  // ---- the outlines of what is left
  static thread_local OutlineCells V;
  static thread_local std::vector<OutlineKeep> keep;
  static thread_local std::vector<uint32_t> cardCells;
  static thread_local std::vector<ivec3> decided;  // (cells decided before whose outlines the cards want)
  std::vector<uint8_t> rows((size_t)per * per * per);
  const uint32_t seed = worldSeed + LOD_DITHER_SALT;
  for (size_t li = 0; li < list.size(); li++) {
    const ivec3 c = list[li];
    if (!voxelsOf(c, cells.data())) continue;
    const ivec3 at((c.x * CS) / s - G.x0, (c.y * CS) / s - G.y0, (c.z * CS) / s - G.z0);
    V.init(&reg, level, c * CS, ivec3(per, per, per));
    findGround(at);
    // the voxels of V's cell (a, b, d) that are not ground (whether any is set)
    auto fill = [&](int a, int b, int d) {
      bool set = false;
      for (int z = 0; z < s; z++)
        for (int x = 0; x < s; x++) {
          const int lx = a * s + x, lz = d * s + z;
          for (int y = std::max(0, (int)ground[(size_t)lz * CS + lx] - b * s); y < s; y++) {
            const int ly = b * s + y;
            const uint32_t st = cells[(size_t)cidx(lx, ly, lz)];
            if (!st) continue;
            const uint8_t k = kindOf(st);
            if (k == 1 || (shares && (k & 4)) || !V.counts(st)) continue;
            const ivec3 v = c * CS + ivec3(lx, ly, lz);
            if (!V.flat(st)) V.set(v.x, v.y, v.z, st);
            // (a thin layer lying flat counts where it lies on nothing: a floor over air. In the chunk's
            // lowest row, what is under it is not known: there it counts as lying on something)
            else if (ly > 0 && (kindOf(cells[(size_t)cidx(lx, ly - 1, lz)]) & 3) != 2) V.setFlat(v.x, v.y, v.z, st);
            else continue;
            set = true;
          }
        }
      return set;
    };
    bool any = false;
    decided.clear();
    for (int b = 0; b < per; b++)
      for (int d = 0; d < per; d++)
        for (int a = 0; a < per; a++) {
          const int gx = at.x + a, gy = at.y + b, gz = at.z + d;
          if (gx < 0 || gy < 0 || gz < 0 || gx >= G.nx || gy >= G.ny || gz >= G.nz) continue;
          const size_t gi = G.idx(gx, gy, gz);
          if (G.cells[gi]) {
            // decided. What is kept there of trees and thin things, and what stands in water, may have cards (of
            // leaves and the wood of trees: outlineCards): their outlines are wanted, once the outline rule has run
            // without them (it passes over such cells)
            const uint8_t gk = G.kind[gi];
            if (cards && (gk == LC_THIN || gk == LC_GROWN || gk == LC_OPEN)) decided.push_back(ivec3(a, b, d));
            continue;
          }
          // (16-voxel cells: what stands among leaves is a tree, and whether a tree shows there is decided)
          if (!leafy.empty() && ((leafy[li] >> ((b * per + d) * per + a)) & 1)) continue;
          rows[V.cell(a, b, d)] = (uint8_t)(groundLayers(a, b, d) >> V.ushift);
          any |= fill(a, b, d);
        }
    if (any) {
      keep.clear();
      for (int d = 0; d < per; d++)
        for (int a = 0; a < per; a++) {
          if (at.x + a < 0 || at.z + d < 0 || at.x + a >= G.nx || at.z + d >= G.nz) continue;
          outlineColumn(V, G, at, a, d, seed, [&](int cy) { return (int)rows[V.cell(a, cy, d)]; }, keep);
        }
      for (const OutlineKeep& k : keep) {
        G.cells[k.gi] = k.st;
        G.kind[k.gi] = LC_THIN;
      }
    }
    if (cards) {
      for (const ivec3& e : decided) any |= fill(e.x, e.y, e.z);
      if (!any) continue;
      cardCells.clear();
      outlineCardCells(V, G, at, (1u << LC_THIN) | (1u << LC_GROWN), cardCells);
      outlineCards(V, G, at, cardCells);
    }
  }
  finish();
}

float LodManager::detailPixels(int detail) { return kDetailPixels[std::clamp(detail, 0, 3)]; }

float LodManager::followScale(float follow, float scale, float dt) {
  if (follow <= 0) return scale;
  if (dt <= 0) return follow;
  // (down: most of the way in 5 s, so a dip of a second moves nothing; up: the 7% that move the levels a step
  // take half a minute)
  if (scale < follow) return follow + (scale - follow) * (1.0f - std::exp(-dt / 5.0f));
  return std::min(scale, follow * (1.0f + 0.0025f * dt));
}

int LodRings::stepOf(float q) { return std::clamp((int)std::lround(8.0f * std::log2(std::max(q, 1.0f) / kMinQ)), 0, kMaxStep); }
int LodRings::nextStep(int now, float q) {
  // (three quarters of a step away before it moves: a q that wavers between two steps stays where it is)
  const float t = 8.0f * std::log2(std::max(q, 1.0f) / kMinQ);
  if (now < 0 || std::fabs(t - (float)now) > 0.75f) return stepOf(q);
  return now;
}
int LodRings::maxPressure() const { return cardSteps() + kHalfSteps + std::max(0, (int)std::ceil(8.0f * std::log2(q / kMinQ) - 0.01f)); }
float LodRings::qNow() const { return std::max(kMinQ, q * std::pow(2.0f, -0.125f * (float)coarserSteps())); }
float LodRings::radius(int level, float nearVoxels) const {
  // level k reaches q * 2^k voxels, so its voxels look about as big wherever it starts; level 1 also reaches past
  // the loaded chunks (so a coarser level never draws over them), and each level at least half a tile past the
  // one inside it
  const float qn = qNow();
  float r = std::max(qn * 2.0f, nearVoxels + 96.0f);
  for (int k = 2; k <= level; k++) r = std::max(qn * (float)(1 << k), r + (float)(LOD_N << k) * 0.5f);
  return r;
}
int LodRings::levels(float reachVoxels, float nearVoxels) const {
  int k = 1;
  while (k < LOD_MAX_LEVELS && radius(k, nearVoxels) < reachVoxels) k++;
  return k;
}
double LodRings::columns(int level, float nearVoxels) const {
  const double T = (double)(LOD_N << level), r = 1.1 * radius(level, nearVoxels) + 0.5 * T;
  return 3.14159265358979 * r * r / (T * T);
}

int LodManager::fitPressure(float q, float reachVoxels, float nearVoxels, const LodCosts& per, double gpuBudget, double cpuBudget,
                            double* gpu, double* cpu, int cardLevels) {
  LodRings r;
  r.q = q;
  r.cardLevels = cardLevels;
  const int most = r.maxPressure();
  for (r.pressure = 0;; r.pressure++) {
    const int L = r.levels(reachVoxels, nearVoxels);
    double g = 0, c = 0;
    for (int k = 1; k <= L; k++) {
      double n = r.columns(k, nearVoxels);
      if (k == L) {  // (the last level ends where the view does)
        const double T = (double)(LOD_N << k), rr = 1.1 * std::min(r.radius(k, nearVoxels), reachVoxels) + 0.5 * T;
        n = 3.14159265358979 * rr * rr / (T * T);
      }
      const int half = r.halfTops(k) ? 1 : 0;
      g += n * (per.gpu[half][k] + (r.cards(k) ? per.cardGpu[k] : 0.0));
      c += n * (per.cpu[half][k] + (r.cards(k) ? per.cardCpu[k] : 0.0));
    }
    if (gpu) *gpu = g;
    if (cpu) *cpu = c;
    if ((g <= gpuBudget && c <= cpuBudget) || r.pressure >= most) return r.pressure;
  }
}

LodManager::~LodManager() { shutdown(); }

void LodManager::init(World* w, Renderer* r, WorldView* v) {
  shutdown();
  w_ = w;
  ren_ = r;
  view_ = v;
  alive_ = std::make_shared<int>(1);
  genMsSum_ = 0;
  genCount_ = 0;
  exactMsSum_ = 0;
  exactCount_ = 0;
  exactWorkUs_ = 0;
  exactCpuUs_ = 0;
  exactAllowUs_ = INT64_MAX;
  exactAllowAt_ = 0;
  // (what cards add before any is made: what they add in the default world at levels 1 and 2, TRIVOX_TEST_ONLY=lodtime.
  // In forests a tenth more on the GPU and a fifth more on the CPU, in plains a quarter of it)
  for (int k = 0; k <= LOD_MAX_LEVELS; k++) cardShare_[0][k] = 0.9, cardShare_[1][k] = 1.4;
}

void LodManager::shutdown() {
  alive_ = std::make_shared<int>(1);  // results of running jobs are dropped
  // every job counts itself off on the main thread: wait for all of them (see WorldView::shutdown)
  while (inflight_.load() > 0) {
    g_jobs.runInline(0.005);
    g_jobs.runMainQueue(0.001);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  clearAll();
  heightEst_.clear();
  enabled_ = false;
  relights_ = 0;
  exactJobs_ = 0;
  relightMs_ = relightSince_ = 0;
  relightLoad_ = 0;
}

void LodManager::clearAll() {
  for (auto& kv : cols_)
    if (kv.second.work) kv.second.work->cancel = true;
  if (ren_)
    for (auto& kv : cols_)
      for (int ty : kv.second.tys) ren_->removeLod(tileKey(kv.second.level, kv.second.tx, ty, kv.second.tz));
  cols_.clear();
  vis_.clear();
  wanted_.clear();
}

void LodManager::dropColumn(uint64_t key) {
  auto it = cols_.find(key);
  if (it == cols_.end()) return;
  if (it->second.work) it->second.work->cancel = true;
  for (int ty : it->second.tys) ren_->removeLod(tileKey(it->second.level, it->second.tx, ty, it->second.tz));
  cols_.erase(it);
}

float LodManager::estimateHeight(int level, int tx, int tz) {
  uint64_t k = colKey(level, tx, tz);
  auto it = heightEst_.find(k);
  if (it != heightEst_.end()) return it->second;
  if (heightEst_.size() > 100000) heightEst_.clear();
  int T = LOD_N << level;
  float h = w_->gen().column(tx * T + T / 2, tz * T + T / 2).height;
  heightEst_[k] = h;
  return h;
}

void LodManager::setShaded(bool on) {
  if (on == shaded_) return;
  shaded_ = on;
  const double now = nowSeconds();
  // (as after an edit, without the wait for the editing to pause)
  for (auto& kv : cols_) kv.second.dirtySince = now - 3.0;
}

void LodManager::startJob(Column& c, const SkyState& sky, int prio) {
  c.inflight = true;
  if (c.work) c.work->cancel = true, c.work.reset();  // (made anew from the generator: what was gathered goes)
  inflight_++;
  static uint32_t counter = 0;
  const uint32_t gen = ++counter;
  c.gen = gen;
  const int level = c.level, tx = c.tx, tz = c.tz;
  const vec3 sunDir = sky.sunDir;
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  World* w = w_;
  std::weak_ptr<int> alive = alive_;
  const uint64_t key = colKey(level, tx, tz);
  const bool shaded = shaded_, half = rings_.halfTops(level), cards = rings_.cards(level);
  g_jobs.submit(
      [this, w, level, tx, tz, sunDir, sunUp, gen, key, alive, shaded, half, cards]() {
        if (alive.expired()) { g_jobs.postMain([this]() { inflight_--; }); return; }
        double t0 = nowSeconds();
        Registry& reg = w->reg();
        CoarseGrid G;
        w->gen().generateCoarse(level, tx, tz, G, half, cards);
        lodOverlayEdits(*w, reg, G);
        auto tiles = std::make_shared<LodTiles>();
        makeTiles(reg, G, level, sunDir, sunUp, shaded, cards, *tiles);
        double ms = (nowSeconds() - t0) * 1000.0;
        g_jobs.postMain([this, gen, key, alive, tiles, ms, half, cards]() {
          inflight_--;
          if (alive.expired()) return;
          auto it = cols_.find(key);
          if (it == cols_.end() || it->second.gen != gen) return;
          takeTiles(it->second, *tiles, half, cards, false, ms);
        });
      },
      prio);
}

void LodManager::startExact(Column& c, const SkyState& sky) {
  if (!c.work) {
    c.work = std::make_shared<LodExactWork>();
    c.work->half = rings_.halfTops(c.level);
    c.work->cards = rings_.cards(c.level);
  }
  c.inflight = true;
  inflight_++;
  exactJobs_++;
  auto job = std::make_shared<ExactJob>();
  job->work = c.work;
  job->w = w_;
  job->level = c.level;
  job->tx = c.tx;
  job->tz = c.tz;
  job->sunDir = sky.sunDir;
  job->sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  job->shaded = shaded_;
  job->alive = alive_;
  g_jobs.submit([this, job]() { exactBatch(job); }, kExactPriority);
}

// A batch of an exact column (a worker): gathers chunks for kExactBatch seconds, then hands the worker on to the next
// batch, unless a quick column waits (exactPause_) or the column is gone: then it comes back to the main thread, and
// the update goes on with it later. The last batch lays the chunks over the grid and makes the tiles.
void LodManager::exactBatch(const std::shared_ptr<ExactJob>& job) {
  LodExactWork& work = *job->work;
  World* w = job->w;
  auto tiles = std::make_shared<LodTiles>();
  bool done = false;
  const bool stop = job->alive.expired() || work.cancel.load();
  if (!stop) {
    const double t0 = nowSeconds(), c0 = threadCpuSeconds();
    Registry& reg = w->reg();
    if (!work.begun) {
      // the first batch: the generator's grid, and the chunks that hold its surface, edited ones too
      w->gen().generateCoarse(job->level, job->tx, job->tz, work.G, work.half, work.cards);
      std::vector<ivec3> mods;
      if (work.G.s <= CS) lodModifiedIn(*w, work.G, mods);
      work.list.start(work.G, w->gen(), mods);
      work.kept.reserve(work.list.chunks.size());
      work.begun = true;
    } else {
      // then the chunks, at least one a batch (each may bring in more: see LodExactList)
      static thread_local std::vector<uint32_t> cells;
      cells.resize(CS3);
      do {
        const size_t i = work.next++;
        const ivec3 cc = work.list.chunks[i];
        w->realCells(cc, cells.data(), work.list.columns(cc));
        work.list.made(reg, i, cells.data());
        work.kept[cc].encode(cells.data());
      } while (work.next < work.list.chunks.size() && nowSeconds() - t0 < kExactBatch);
    }
    if (work.next >= work.list.chunks.size()) {
      // all there: laid over the grid, as edited chunks are, and made into tiles
      work.list.dropColumns();
      lodOverlayChunks(reg, (uint32_t)w->gen().params().seed, work.G, work.list.ordered(), [&](ivec3 cc, uint32_t* out) {
        auto it = work.kept.find(cc);
        if (it == work.kept.end()) return false;
        it->second.decode(out);
        return true;
      });
      decltype(work.kept)().swap(work.kept);
      makeTiles(reg, work.G, job->level, job->sunDir, job->sunUp, job->shaded, work.cards, *tiles);
      work.G = CoarseGrid();
      done = true;
    }
    const double ms = (nowSeconds() - t0) * 1000.0;
    work.ms += ms;
    exactWorkUs_ += (int64_t)(ms * 1000.0);
    exactCpuUs_ += (int64_t)((threadCpuSeconds() - c0) * 1e6);
    // (on to the next batch, unless a quick column waits, the column is gone, or the share of a core exact columns may
    // take is used up: setExactShare)
    if (!done && !exactPause_.load() && !work.cancel.load() && !job->alive.expired() && exactCpuUs_.load() < exactAllowUs_.load()) {
      g_jobs.submit([this, job]() { exactBatch(job); }, kExactPriority);
      return;
    }
  }
  const uint64_t key = colKey(job->level, job->tx, job->tz);
  std::shared_ptr<LodExactWork> wp = job->work;
  std::weak_ptr<int> alive = job->alive;
  g_jobs.postMain([this, wp, tiles, done, key, alive]() {
    inflight_--;
    exactJobs_--;
    if (alive.expired()) return;
    auto it = cols_.find(key);
    if (it == cols_.end() || it->second.work != wp) return;  // dropped, or begun again (an edit)
    Column& c = it->second;
    c.inflight = false;
    if (!done) return;  // (paused: the update goes on with it when no quick column waits)
    c.work.reset();
    exactMsSum_ += wp->ms;
    exactCount_++;
    takeTiles(c, *tiles, wp->half, wp->cards, true, -1);
  });
}

void LodManager::takeTiles(Column& c, const LodTiles& t, bool half, bool cards, bool exact, double ms) {
  const int level = c.level, tx = c.tx, tz = c.tz;
  c.inflight = false;
  for (int ty : c.tys) ren_->removeLod(tileKey(level, tx, ty, tz));
  c.tys.clear();
  c.light.clear();
  const float s = (float)(1 << level);
  bool room = true;
  for (auto& m : t.meshes) {
    vec3 origin((float)((double)tx * LOD_N * s), (float)((double)m->tile.y * LOD_N * s), (float)((double)tz * LOD_N * s));
    if (!ren_->uploadLod(tileKey(level, tx, m->tile.y, tz), *m, origin, s)) { room = false; break; }
    c.tys.push_back(m->tile.y);
    c.light.push_back(m);
  }
  if (!room) {
    // No room on the GPU for all of its tiles. A column that showed only some of them would count as made and hide
    // the coarser level behind it: a hole where the missing tile is. So none of them is shown, the coarser level
    // goes on covering the place, and the column is made again later (room comes back as the camera moves on),
    // waiting longer each time
    for (int ty : c.tys) ren_->removeLod(tileKey(level, tx, ty, tz));
    c.tys.clear();
    c.light.clear();
    c.occ.reset();
    c.ready = false;
    c.exact = false;
    if (exact) {
      // (exact tiles that found no room: the column is made again at once as it was, by the generator, and is not
      // made exact again for a minute)
      c.retryAt = 0;
      c.needTexels = 0;
      c.exactAfter = nowSeconds() + 60.0;
      return;
    }
    c.fails = std::min(c.fails + 1, 5);
    c.retryAt = nowSeconds() + 4.0 * (1 << c.fails);  // 8 s, 16 s ... 2 minutes
    c.needTexels = 0;
    for (auto& m : t.meshes) c.needTexels += ((int)m->faces.size() + LightAtlas::W - 1) / LightAtlas::W * LightAtlas::W;
    return;
  }
  // (what the cards take: their quads and their light texels, which are kept to re-light them)
  c.cardGpu = c.cardCpu = 0;
  for (auto& m : c.light) {
    c.cardGpu += m->quads[LOD_CARD].size() * sizeof(QuadInst) + (size_t)m->cardTexels * Renderer::kLodTexelBytes;
    c.cardCpu += (size_t)m->cardTexels * 6;
  }
  for (auto& m : c.light) {
    for (auto& q : m->quads) std::vector<QuadInst>().swap(q);  // on the GPU now
    std::vector<uint16_t>().swap(m->color);                    // (the light stays: the sun moves on)
  }
  c.fails = 0;
  c.retryAt = 0;
  c.needTexels = 0;
  c.occ = t.occ;
  c.sunDir = t.sunDir;
  c.sunUp = t.sunUp;
  c.hmin = t.hmin;
  c.hmax = t.hmax;
  c.half = half;
  c.cards = cards;
  c.exact = exact;
  c.ready = true;
  if (ms >= 0) {
    genMsSum_ += ms;
    genCount_++;
  }
}

void LodManager::startRelight(Column& c, const SkyState& sky) {
  if (!c.occ || c.light.empty()) {
    c.sunDir = sky.sunDir;
    return;
  }
  c.relighting = true;
  relights_++;
  inflight_++;
  const vec3 sunDir = sky.sunDir;
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  const int level = c.level, tx = c.tx, tz = c.tz;
  const uint32_t gen = c.gen;
  const uint64_t key = colKey(level, tx, tz);
  auto occ = c.occ;
  auto lights = c.light;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, occ, lights, level, tx, tz, sunDir, sunUp, gen, key, alive]() {
        auto res = std::make_shared<std::vector<std::vector<uint16_t>>>();
        const double t0 = nowSeconds();
        if (!alive.expired())
          for (auto& m : lights) {
            LodMesh tmp;
            tmp.faces = m->faces;
            tmp.light = m->light;
            lightLodTile(*occ, level, m->tile.y, sunDir, sunUp, tmp, true);
            res->push_back(std::move(tmp.light));
          }
        const double ms = (nowSeconds() - t0) * 1000.0;
        g_jobs.postMain([this, res, level, tx, tz, sunDir, sunUp, gen, key, alive, ms]() {
          inflight_--;
          if (alive.expired()) return;
          relights_--;
          relightMs_ += ms;
          auto it = cols_.find(key);
          if (it == cols_.end() || it->second.gen != gen) return;
          Column& c = it->second;
          c.relighting = false;
          if (res->size() != c.light.size()) return;
          for (size_t i = 0; i < res->size(); i++) {
            c.light[i]->light = (*res)[i];
            ren_->updateLodLight(tileKey(level, tx, c.tys[i], tz), (*res)[i]);
          }
          c.sunDir = sunDir;
          c.sunUp = sunUp;
        });
      },
      150);
}

void LodManager::update(const Camera& cam, const SkyState& sky, bool enabled, float pixels, float focalPx, float reachVoxels,
                        float nearVoxels) {
  if (!enabled || !w_) {
    if (enabled_) clearAll();
    enabled_ = false;
    qStep_ = -1;
    rings_.pressure = 0;
    vis_.clear();
    return;
  }
  const double now = nowSeconds();
  // How far the levels reach: a coarse voxel looks `pixels` big where its level begins. A new setting counts at
  // once; a picture that changed its size (the window, the resolution, the field of view) only once that has
  // lasted a moment. The tiles stay: the levels' rings move, and columns are made and dropped at their edges.
  {
    const float qWant = 2.0f * std::max(focalPx, 1.0f) / std::max(pixels, 1.0f);
    const int next = LodRings::nextStep(qStep_, qWant), was = qStep_;
    if (qStep_ < 0 || pixels != pixels_) qStep_ = LodRings::stepOf(qWant), qWanted_ = -1;
    else if (next == qStep_) qWanted_ = -1;
    else if (next != qWanted_) qWanted_ = next, qWantedSince_ = now;
    else if (now - qWantedSince_ > 1.0) qStep_ = next, qWanted_ = -1;
    pixels_ = pixels;
    rings_.q = LodRings::step(qStep_);
    // (what the tiles will take has changed: the budget is looked at before any tile is made for it)
    if (qStep_ != was || reachVoxels != reach_ || nearVoxels != near_) governAt_ = 0;
  }
  // The memory budget: what a tile column of each level takes is known from those there are, and with it what all
  // the tiles will take. Over the budget, every level gets coarser at once; pressure is let off a step at a time,
  // and only when the tiles then take well less than the budget (so that it does not go up and down).
  if (now >= governAt_ || !enabled_) {
    governAt_ = now + 1.0;
    // What a column takes, with half tops and without: from the columns there are of its level; with none of its
    // kind there, from those of the other kind (half tops add about a sixth on the GPU and a tenth on the CPU);
    // with none of its level, from the other levels; before any is made, what the default world's take.
    constexpr double kHalfGpu = 1.16, kHalfCpu = 1.10;
    LodCosts per;
    double all[2] = {0, 0}, allC[2] = {0, 0};
    int allN[2] = {0, 0};
    for (int h = 0; h < 2; h++)
      for (int k = 1; k <= LOD_MAX_LEVELS; k++) all[h] += lvGpu_[h][k], allC[h] += lvCpu_[h][k], allN[h] += lvN_[h][k];
    for (int h = 0; h < 2; h++) {
      const int o = 1 - h;
      const double fg = h ? kHalfGpu : 1.0 / kHalfGpu, fc = h ? kHalfCpu : 1.0 / kHalfCpu;
      const double gAll = allN[h] ? all[h] / allN[h] : allN[o] ? all[o] / allN[o] * fg : 120e3 * (h ? kHalfGpu : 1.0);
      const double cAll = allN[h] ? allC[h] / allN[h] : allN[o] ? allC[o] / allN[o] * fc : 110e3 * (h ? kHalfCpu : 1.0);
      for (int k = 0; k <= LOD_MAX_LEVELS; k++) {
        per.gpu[h][k] = lvN_[h][k] ? lvGpu_[h][k] / lvN_[h][k] : lvN_[o][k] ? lvGpu_[o][k] / lvN_[o][k] * fg : gAll;
        per.cpu[h][k] = lvN_[h][k] ? lvCpu_[h][k] / lvN_[h][k] : lvN_[o][k] ? lvCpu_[o][k] / lvN_[o][k] * fc : cAll;
      }
    }
    // ...and what its crossed cards add: from the columns of its level that have them, as a share of the column
    // without them. Where there are none (the cards given up), the share they took when last there: were it worked
    // out afresh, cards given up in a forest would be thought cheap, come back, and be given up again
    for (int k = 0; k <= LOD_MAX_LEVELS; k++) {
      if (lvCardN_[k] && per.gpu[1][k] > 0 && per.cpu[1][k] > 0) {
        cardShare_[0][k] = lvCardGpu_[k] / lvCardN_[k] / per.gpu[1][k];
        cardShare_[1][k] = lvCardCpu_[k] / lvCardN_[k] / per.cpu[1][k];
      }
      per.cardGpu[k] = cardShare_[0][k] * per.gpu[1][k];
      per.cardCpu[k] = cardShare_[1][k] * per.cpu[1][k];
    }
    const double gB = (double)gpuBudget_, cB = (double)cpuBudget_;
    int fit = fitPressure(rings_.q, reachVoxels, nearVoxels, per, 0.85 * gB, 0.85 * cB, nullptr, nullptr, rings_.cardLevels);
    // (that is worked out for a camera at rest. Behind one that moves, more columns are kept: if the tiles there are
    // take more than the budget after all, a step more, and time for the columns outside to go before the next)
    if (enabled_ && now >= easeAt_ && ((double)stats_.gpuBytes > gB || (double)stats_.cpuBytes > cB)) fit = std::max(fit, rings_.pressure + 1);
    fit = std::min(fit, rings_.maxPressure());
    if (fit > rings_.pressure) {
      rings_.pressure = fit;
      easeAt_ = now + 5.0;
      easing_ = false;
    } else {
      // a step less (a fifth more tiles) when they would then take three quarters of the budget at most: by what is
      // worked out, and by what the tiles there are take
      easing_ = rings_.pressure > 0 &&
                fitPressure(rings_.q, reachVoxels, nearVoxels, per, 0.75 * gB, 0.75 * cB, nullptr, nullptr, rings_.cardLevels) < rings_.pressure &&
                (double)stats_.gpuBytes * 1.19 <= 0.75 * gB && (double)stats_.cpuBytes * 1.19 <= 0.75 * cB;
      if (easing_ && now >= easeAt_) {
        rings_.pressure--;
        easeAt_ = now + 3.0;
      }
    }
    rings_.pressure = std::min(rings_.pressure, rings_.maxPressure());
  }
  enabled_ = true;
  reach_ = reachVoxels;
  near_ = nearVoxels;
  kmax_ = rings_.levels(reachVoxels, nearVoxels);
  const vec3 p = cam.pos;

  // edited chunks: the tiles over them are made again once the editing has paused
  for (ivec3 c : w_->takeModifiedQueue())
    for (int k = 1; k <= std::min(kmax_, 5); k++) {
      int T = LOD_N << k;
      auto it = cols_.find(colKey(k, floordiv(c.x * CS, T), floordiv(c.z * CS, T)));
      if (it != cols_.end()) it->second.dirtySince = now;
    }

  // the columns each level wants: within its radius (in 3D, to the heights the column spans)
  wanted_.clear();
  bool lastThere = true;  // the last level has every column it wants
  for (int k = 1; k <= kmax_; k++) {
    // (nothing is drawn past the reach: the last level ends there, not where its own radius would)
    const float R = std::min(rings_.radius(k, nearVoxels), reachVoxels), keep = R * 1.3f;
    // (a ring that got smaller, by the detail, the budget or the view distance, lets go of what lies outside it at
    // once; a camera that moves on keeps some columns behind it)
    const bool shrunk = R < ringR_[k] - 0.5f;
    ringR_[k] = R;
    const int T = LOD_N << k;
    int x0 = (int)std::floor((p.x - keep) / T), x1 = (int)std::floor((p.x + keep) / T);
    int z0 = (int)std::floor((p.z - keep) / T), z1 = (int)std::floor((p.z + keep) / T);
    for (int tz = z0; tz <= z1; tz++)
      for (int tx = x0; tx <= x1; tx++) {
        float dx = std::max({0.0f, tx * (float)T - p.x, p.x - (tx + 1) * (float)T});
        float dz = std::max({0.0f, tz * (float)T - p.z, p.z - (tz + 1) * (float)T});
        float dxz = std::sqrt(dx * dx + dz * dz);
        if (dxz > keep) continue;
        uint64_t key = colKey(k, tx, tz);
        auto it = cols_.find(key);
        float hmin, hmax;
        if (it != cols_.end() && it->second.ready) { hmin = it->second.hmin; hmax = it->second.hmax; }
        else { float h = estimateHeight(k, tx, tz); hmin = h - T * 0.5f; hmax = h + T * 0.5f; }
        float dy = std::max({0.0f, hmin - p.y, p.y - hmax});
        float d = std::sqrt(dxz * dxz + dy * dy);
        if (d > keep) continue;
        if (it == cols_.end()) {
          if (d > R) continue;
          Column c;
          c.level = k; c.tx = tx; c.tz = tz;
          c.hmin = hmin; c.hmax = hmax;
          it = cols_.emplace(key, c).first;
        }
        Column& c = it->second;
        if (d <= R) c.letGo = false;
        else if (shrunk && d > R * 1.05f) c.letGo = true;
        if (c.letGo) continue;
        c.lastWanted = now;
        if (k == kmax_ && d <= R && !c.ready) lastThere = false;
        // (a column that found no room for its tiles waits, and for the room it needs: making it costs a job)
        if (!c.ready && !c.inflight && d <= R && now >= c.retryAt && (c.needTexels == 0 || ren_->lodLightFree() >= (size_t)c.needTexels))
          wanted_.push_back({(kmax_ - k) * 64 + std::min(63, (int)(d / R * 63.0f)), key});
      }
  }
  for (int k = kmax_ + 1; k <= LOD_MAX_LEVELS; k++) ringR_[k] = 0;
  // start jobs: coarse levels first (they cover everything), then finer, nearest first
  std::sort(wanted_.begin(), wanted_.end());
  // (the batches of exact columns have slots of their own: they take the workers' spare time, at the lowest
  // priority, and never keep a quick column waiting)
  const int maxJobs = std::max(1, g_jobs.threadCount() / 2), exactSlots = std::max(1, maxJobs - 1);
  auto quickJobs = [&]() { return inflight_.load() - relights_ - exactJobs_; };
  for (auto& wk : wanted_) {
    if (quickJobs() >= maxJobs) break;
    auto it = cols_.find(wk.second);
    if (it != cols_.end()) startJob(it->second, sky, 40 + wk.first);
  }
  // made again after edits; re-lit when the sun has moved; dropped when no longer wanted and covered from above
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  static float relightCos[16];
  if (relightCos[0] == 0)
    for (int k = 0; k < 16; k++) relightCos[k] = std::cos(std::min(6.0f, 1.5f * (1.0f + 0.5f * std::max(0, k - 2))) * 3.14159265f / 180.0f);
  std::vector<uint64_t> drop;
  std::pair<float, Column*> stale[2] = {{0.0f, nullptr}, {0.0f, nullptr}};  // the two whose light is furthest behind
  for (auto& kv : cols_) {
    Column& c = kv.second;
    if (c.inflight || c.relighting) continue;
    if (now - c.lastWanted > 0.5) {
      // (a level the view needs no longer, because the levels now reach farther, stays until the last level there
      // is has all its columns: until then it is what shows in the distance)
      if (c.level > kmax_ ? lastThere : c.level == kmax_ || columnReady(c.level + 1, floordiv(c.tx, 2), floordiv(c.tz, 2)))
        drop.push_back(kv.first);
      continue;
    }
    if (!c.ready) continue;
    // (made with half tops where the budget now wants whole cells, or the other way round: made again, as after
    // an edit, the tiles there are showing until then)
    if ((c.half != rings_.halfTops(c.level) || c.cards != rings_.cards(c.level)) && c.dirtySince <= 0) c.dirtySince = now - 3.0;
    if (c.dirtySince > 0 && now - c.dirtySince > 3.0) {
      // (an exact column is made exact again, and shows as it was until then: made by the generator first, it would
      // go back to the generator's look for a while)
      if (c.level <= exactMax_ && (c.exact || c.work)) {
        if (exactJobs_ < exactSlots) {
          c.dirtySince = 0;
          if (c.work) c.work->cancel = true, c.work.reset();
          startExact(c, sky);
          continue;
        }
      } else if (quickJobs() < maxJobs) {
        c.dirtySince = 0;
        startJob(c, sky, 30);
        continue;
      }
    }
    // re-lit when the sun has moved 1.5 degrees (near levels) to 6 (far levels, where shadows are a cell or two):
    // those furthest behind first, so that none is left out when there are more to do than get done
    const float lim = relightCos[std::min(c.level, 15)], d = dot(c.sunDir, sky.sunDir);
    if (d < lim || c.sunUp != sunUp) {
      const float behind = c.sunUp != sunUp ? 1e9f : (1.0f - d) / (1.0f - lim);
      if (behind > stale[0].first) stale[1] = stale[0], stale[0] = {behind, &c};
      else if (behind > stale[1].first) stale[1] = {behind, &c};
    }
  }
  for (auto& st : stale)
    if (st.second && relights_ < 2) startRelight(*st.second, sky);
  // Exact columns: the columns of the exact levels that were drawn at the last update are made again from the real
  // voxels, a batch at a time: those begun first, then those in view, then the rest, each the nearest first
  {
    // (the processor time they may have had by now: a share of a core, kept for a second's worth of it when there is
    // nothing to do, so that one column can be begun at once)
    if (exactShare_ <= 0) exactAllowUs_ = INT64_MAX;
    else {
      const int64_t done = exactCpuUs_.load(), keep = (int64_t)(exactShare_ * 1e6);
      const double dt = exactAllowAt_ > 0 ? std::clamp(now - exactAllowAt_, 0.0, 1.0) : 1.0;
      int64_t allow = exactAllowUs_.load();
      if (allow == INT64_MAX) allow = done;
      exactAllowUs_ = std::min(allow + (int64_t)(dt * exactShare_ * 1e6), done + keep);
    }
    exactAllowAt_ = now;
    const bool room = exactCpuUs_.load() < exactAllowUs_.load();
    // (in view: inside the picture's four sides, whatever the distance)
    auto inView = [&](vec3 mn, vec3 mx) {
      for (int k = 0; k < 4; k++) {
        const vec4& pl = cam.frustum.p[k];
        const vec3 v(pl.x >= 0 ? mx.x : mn.x, pl.y >= 0 ? mx.y : mn.y, pl.z >= 0 ? mx.z : mn.z);
        if (pl.x * v.x + pl.y * v.y + pl.z * v.z + pl.w < 0) return false;
      }
      return true;
    };
    int exact = 0, waiting = 0, waitingInView = 0;
    static std::vector<std::pair<float, Column*>> cand;
    cand.clear();
    for (auto& kv : cols_) {
      Column& c = kv.second;
      if (c.ready && c.exact) exact++;
      if (c.level > exactMax_ || !c.ready || c.letGo || now - c.lastWanted > 0.5 || now < c.exactAfter) continue;
      const bool again = c.dirtySince > 0 && (c.exact || c.work);  // (made exact again after an edit: above)
      if (!c.work && !again && (c.exact || !c.shown)) continue;
      const float T = (float)(LOD_N << c.level);
      const vec3 mn(c.tx * T, c.hmin, c.tz * T), mx(mn.x + T, c.hmax, mn.z + T);
      const bool seen = inView(mn - cam.pos, mx - cam.pos);
      waiting++;
      waitingInView += seen;
      if (c.inflight || c.relighting || c.dirtySince > 0) continue;
      const float dx = std::max({0.0f, c.tx * T - p.x, p.x - (c.tx + 1) * T}), dz = std::max({0.0f, c.tz * T - p.z, p.z - (c.tz + 1) * T});
      const float dy = std::max({0.0f, c.hmin - p.y, p.y - c.hmax});
      cand.push_back({std::sqrt(dx * dx + dy * dy + dz * dz) + (c.work ? 0.0f : 1e9f) + (seen ? 0.0f : 1e6f), &c});
    }
    // (they wait while many quick columns do: at the start, after a jump, when the levels have moved. The few that
    // come and go as the camera moves on have job slots of their own)
    int quickWaiting = 0;
    for (auto& wk : wanted_) {
      auto it = cols_.find(wk.second);
      quickWaiting += it != cols_.end() && !it->second.inflight;
    }
    const bool quickWaits = quickWaiting > kExactPauseQuick;
    exactPause_ = quickWaits;  // (batches running hand their workers back)
    if (!quickWaits && room && exactJobs_ < exactSlots && !cand.empty()) {
      std::sort(cand.begin(), cand.end(), [](const std::pair<float, Column*>& a, const std::pair<float, Column*>& b) { return a.first < b.first; });
      for (auto& e : cand) {
        if (exactJobs_ >= exactSlots) break;
        startExact(*e.second, sky);
      }
    }
    stats_.exact = exact;
    stats_.exactWaiting = waiting;
    stats_.exactWaitingInView = waitingInView;
    stats_.exactMs = exactCount_ ? exactMsSum_ / exactCount_ : 0;
    stats_.exactMade = exactCount_;
    stats_.exactWorkMs = (double)exactWorkUs_.load() / 1000.0;
    stats_.exactCpuMs = (double)exactCpuUs_.load() / 1000.0;
  }
  for (uint64_t k : drop) dropColumn(k);

  // what is drawn: each eighth of a tile unless something finer covers it
  vis_.clear();
  maskOf_.clear();
  size_t gpu = 0, cpu = 0;
  int tiles = 0, stalled = 0;
  struct Drawn { const LodGPU* g; int level, tx, ty, tz; uint8_t mask; bool exact; };
  static std::vector<Drawn> drawn;
  drawn.clear();
  for (int h = 0; h < 2; h++)
    for (int k = 0; k <= LOD_MAX_LEVELS; k++) lvGpu_[h][k] = lvCpu_[h][k] = 0, lvN_[h][k] = 0;
  for (int k = 0; k <= LOD_MAX_LEVELS; k++) lvCardGpu_[k] = lvCardCpu_[k] = 0, lvCardN_[k] = 0;
  top_ = kmax_;
  for (auto& kv : cols_) top_ = std::max(top_, kv.second.level);
  overStamp_++;
  for (auto& kv : cols_) {
    Column& c = kv.second;
    c.shown = false;
    if (!c.ready) {
      stalled += c.fails > 0 && !c.inflight;
      continue;
    }
    size_t cg = 0, cc = c.occ ? c.occ->bytes() : 0;
    // (which quarters of the column finer terrain covers is the same for all its tiles)
    uint8_t open = 0;
    const bool over = drawnOver(c);  // (a level above still draws its place: it waits)
    if (c.level > 1 && !over)
      for (int q = 0; q < 4; q++)
        if (!covered(c.level - 1, 2 * c.tx + (q & 1), 2 * c.tz + (q >> 1))) open |= (uint8_t)(1u << q);
    for (size_t i = 0; i < c.tys.size(); i++) {
      int ty = c.tys[i];
      uint64_t key = tileKey(c.level, c.tx, ty, c.tz);
      const LodGPU* g = ren_->lod(key);
      if (!g) continue;
      tiles++;
      cg += (size_t)g->quadCount * sizeof(QuadInst) + (size_t)g->lightCount * Renderer::kLodTexelBytes;
      cc += c.light[i]->faces.size() * 6;
      uint8_t mask = 0;
      for (int o = 0; o < 8; o++) {
        int ox = o & 1, oy = (o >> 1) & 1, oz = (o >> 2) & 1;
        bool cov;
        if (c.level == 1) {
          // (where the chunks are, no level above is drawn: there level 1 does not wait for one, or nothing would
          // be drawn in the groups of chunks that are not whole)
          const ivec3 grp(2 * c.tx + ox, 2 * ty + oy, 2 * c.tz + oz);
          const float G = (float)LOD_N;  // (an eighth of a level-1 tile: half of its 64 cells of 2 voxels)
          const vec3 lo((float)grp.x * G, (float)grp.y * G, (float)grp.z * G);
          cov = view_->groupComplete(grp) || (over && !amongChunks(p, lo, lo + vec3(G, G, G)));
        } else cov = over || !((open >> (ox | (oz << 1))) & 1);
        if (!cov) mask |= (uint8_t)(1u << o);
      }
      maskOf_[key] = (uint16_t)(mask | (c.exact ? 256 : 0));
      if (mask) drawn.push_back({g, c.level, c.tx, ty, c.tz, mask, c.exact});
      c.shown |= mask != 0;
    }
    gpu += cg;
    cpu += cc;
    const int lv = std::clamp(c.level, 0, LOD_MAX_LEVELS);
    // (without its cards, which are counted apart: the budget gives them up first)
    lvGpu_[c.half][lv] += (double)cg - (double)std::min(cg, c.cardGpu);
    lvCpu_[c.half][lv] += (double)cc - (double)std::min(cc, c.cardCpu);
    lvN_[c.half][lv]++;
    if (c.cards) {
      lvCardGpu_[lv] += (double)c.cardGpu;
      lvCardCpu_[lv] += (double)c.cardCpu;
      lvCardN_[lv]++;
    }
  }
  // seam faces show only where the terrain across them is drawn at another level (finer ground may be lower,
  // coarser ground too): across an eighth's side lies another eighth of this tile or one of the next tile
  for (const Drawn& d : drawn) {
    Vis v;
    v.g = d.g;
    v.mask = d.mask;
    for (int o = 0; o < 8; o++) {
      v.seams[o] = 0;
      if (!((d.mask >> o) & 1)) continue;
      for (int f = 0; f < 6; f++) {
        const int axis = f >> 1, bit = 1 << axis;
        const bool positive = (f & 1) == 0, upper = (o & bit) != 0;
        uint8_t across;
        if (positive != upper) across = (uint8_t)((d.mask >> (o ^ bit)) & 1);  // inside this tile
        else {
          ivec3 t(d.tx, d.ty, d.tz);
          (&t.x)[axis] += positive ? 1 : -1;
          auto it = maskOf_.find(tileKey(d.level, t.x, t.y, t.z));
          // (beside a column, what an exact tile shows may differ from what the next tile thought was there: its
          // pad comes from the generator. The seams show there too, as toward another level. Above and below lie
          // the column's own tiles.)
          const bool exactSide = axis != 1 && (d.exact || (it != maskOf_.end() && (it->second & 256)));
          across = it == maskOf_.end() || exactSide ? 0 : (uint8_t)((it->second >> (o ^ bit)) & 1);
        }
        if (!across) v.seams[o] |= (uint8_t)(1u << f);
      }
    }
    vis_.push_back(v);
  }
  stats_.columns = (int)cols_.size();
  stats_.tiles = tiles;
  stats_.jobs = inflight_.load();
  stats_.queued = (int)wanted_.size();
  stats_.stalled = stalled;
  stats_.levels = kmax_;
  stats_.gpuBytes = gpu;
  stats_.cpuBytes = cpu;
  stats_.genMs = genCount_ ? genMsSum_ / genCount_ : 0;
  stats_.made = genCount_;
  stats_.pixels = 2.0f * focalPx / rings_.qNow();
  stats_.coarser = rings_.q / rings_.qNow();
  stats_.pressure = rings_.pressure;
  stats_.cardsOff = rings_.cardLevels > 0 && rings_.pressure >= rings_.cardSteps();
  stats_.wholeTops = rings_.pressure >= rings_.cardSteps() + LodRings::kHalfSteps;
  stats_.coarserSteps = rings_.coarserSteps();
  stats_.gpuBudget = gpuBudget_;
  stats_.cpuBudget = cpuBudget_;
  stats_.settling = qWanted_ >= 0 || easing_;
  // (how much work the re-lighting is: it comes in bursts as the sun moves on, so it is evened out over half a minute)
  if (relightSince_ <= 0 || now < relightSince_) relightSince_ = now;
  if (now - relightSince_ >= 1.0) {
    const double rate = relightMs_ * 0.001 / (now - relightSince_);
    relightLoad_ += (float)((rate - (double)relightLoad_) * (1.0 - std::exp(-(now - relightSince_) / 30.0)));
    relightMs_ = 0;
    relightSince_ = now;
  }
  stats_.relightLoad = relightLoad_;
}

// Whether the place of a tile column is drawn all over by its level or finer ones: the column is there, or all four
// columns of the level below are covered so. (An eighth of a coarser tile over it is then left out. With the column
// itself alone, as it was, a coarser tile drew over finer ones wherever one column between them was missing.)
bool LodManager::covered(int level, int tx, int tz) const {
  if (columnReady(level, tx, tz)) return true;
  if (level <= 1) return false;
  for (int q = 0; q < 4; q++)
    if (!covered(level - 1, 2 * tx + (q & 1), 2 * tz + (q >> 1))) return false;
  return true;
}

// Whether a level above draws over the place of a column that is there. The nearest level above that is there
// draws this quarter of its own unless finer columns cover all of it (a level leaves out whole quarters only): so it
// does while the column's parent is missing and one of the parent's other three quarters is not covered. And what is
// drawn over that level is drawn over this column too. The column then waits (it is not shown), or the two would be
// drawn over each other. It happens for a moment when the levels come to reach farther and the last of them is being
// filled in, and for longer where a column found no room for its tiles.
bool LodManager::drawnOver(const Column& c) const {
  if (c.overAt == overStamp_) return c.over;
  bool over = false;
  int tx = c.tx, tz = c.tz;
  for (int L = c.level + 1; L <= top_; L++) {
    const int px = floordiv(tx, 2), pz = floordiv(tz, 2);
    auto it = cols_.find(colKey(L, px, pz));
    if (it != cols_.end() && it->second.ready) {
      over = !covered(L - 1, tx, tz) || drawnOver(it->second);
      break;
    }
    tx = px;
    tz = pz;
  }
  c.over = over;
  c.overAt = overStamp_;
  return over;
}

// Whether a box reaches in among the chunks: into the cylinder around the camera where levels 2 and up are not
// drawn (Renderer::lodClipR). p: the camera.
bool LodManager::amongChunks(const vec3& p, const vec3& mn, const vec3& mx) const {
  if (!ren_ || ren_->lodClipR <= 0 || mx.y <= ren_->lodClipY0 || mn.y >= ren_->lodClipY1) return false;
  const float dx = std::max({0.0f, mn.x - p.x, p.x - mx.x}), dz = std::max({0.0f, mn.z - p.z, p.z - mx.z});
  return dx * dx + dz * dz < ren_->lodClipR * ren_->lodClipR;
}

void LodManager::coverage(const vec3& p, int& points, int& holes, int& doubles) const {
  points = holes = doubles = 0;
  if (!enabled_ || kmax_ < 1 || !w_) return;
  overStamp_++;  // (columns may have been made since the last update)
  const int A = 96, N = 64;
  for (int a = 0; a < A; a++)
    for (int i = 0; i < N; i++) {
      // (radii spaced evenly in their logarithm, so that every level gets its share of the points)
      const float r = 64.0f * std::pow(reach_ / 64.0f, ((float)i + 0.5f) / (float)N);
      const float ang = ((float)a + (float)(i & 1) * 0.5f) * (6.2831853f / (float)A);
      const float x = p.x + r * std::cos(ang), z = p.z + r * std::sin(ang);
      // the point on the ground there; past the reach (the camera may be high above the ground) nothing is drawn
      const float h = w_->gen().column((int)std::floor(x), (int)std::floor(z)).height;
      if (std::sqrt(r * r + (p.y - h) * (p.y - h)) > reach_ * 0.9f) continue;
      points++;
      // (among the chunks no level above the first is drawn: there it is the chunks or level 1, by the chunks'
      // groups. That goes for the whole of a group that reaches in among them: see update)
      const float G = (float)LOD_N;  // (an eighth of a level-1 tile: half of its 64 cells of 2 voxels)
      const vec3 lo(std::floor(x / G) * G, std::floor(h / G) * G, std::floor(z / G) * G);
      if (amongChunks(p, lo, lo + vec3(G, G, G))) continue;
      int n = 0;
      for (int k = 1; k <= LOD_MAX_LEVELS; k++) {  // (a level beyond the last may still be shown: see update)
        const int T = LOD_N << k;
        const int tx = (int)std::floor(x / (float)T), tz = (int)std::floor(z / (float)T);
        auto it = cols_.find(colKey(k, tx, tz));
        if (it == cols_.end() || !it->second.ready) continue;
        const bool over = drawnOver(it->second);
        if (over) continue;
        if (k == 1) { n++; continue; }  // (it is drawn, or the chunks are in its place)
        const int ox = (int)std::floor(x / (float)(T / 2)) & 1, oz = (int)std::floor(z / (float)(T / 2)) & 1;
        if (!covered(k - 1, 2 * tx + ox, 2 * tz + oz)) n++;
      }
      holes += n == 0;
      doubles += n > 1;
    }
}

void LodManager::testStall(int level) {
  for (auto& kv : cols_) {
    Column& c = kv.second;
    if (c.level != level || !c.ready || c.inflight || c.relighting || ((c.tx + c.tz) & 1)) continue;
    for (int ty : c.tys) ren_->removeLod(tileKey(c.level, c.tx, ty, c.tz));
    c.tys.clear();
    c.light.clear();
    c.occ.reset();
    c.ready = false;
    c.fails = 5;
    c.retryAt = nowSeconds() + 1e6;
    c.needTexels = 0;
  }
}

bool LodManager::chunkVisible(ivec3 c) const {
  if (!enabled_) return true;
  if (view_->groupComplete(ivec3(c.x >> 1, c.y >> 1, c.z >> 1))) return true;
  // no level-1 tile there yet: better the chunk than a hole
  return !columnReady(1, floordiv(c.x, 4), floordiv(c.z, 4));
}

void LodManager::drawLists(const Camera& nearCam, const Camera* farCam, float fogEnd, std::vector<LodDraw>& far,
                           std::vector<LodDraw>& near) const {
  far.clear();
  near.clear();
  const vec3 f = nearCam.forward();
  const float split = nearCam.zfar;
  int drawn = 0;
  for (const Vis& v : vis_) {
    vec3 mn = v.g->bmin - nearCam.pos, mx = v.g->bmax - nearCam.pos;
    // distance to the box (fog) and its extent along the view (which half of the depth split draws it)
    vec3 q(std::max({mn.x, -mx.x, 0.0f}), std::max({mn.y, -mx.y, 0.0f}), std::max({mn.z, -mx.z, 0.0f}));
    float dmin = length(q);
    if (dmin > fogEnd) continue;
    float zmin = 1e30f, zmax = -1e30f;
    for (int k = 0; k < 8; k++) {
      vec3 c((k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z);
      float z = dot(c, f);
      zmin = std::min(zmin, z);
      zmax = std::max(zmax, z);
    }
    bool inFar = farCam && zmax > farCam->znear && farCam->frustum.boxVisible(mn, mx);
    bool inNear = zmin < split && nearCam.frustum.boxVisible(mn, mx);
    if (!inFar && !inNear) continue;
    // Per eighth: nothing of it where it lies outside the view (most tiles in view are so only in part); else the
    // face directions that can face the camera (a +x face at x = X shows when the camera's x > X)
    auto make = [&](const Camera& cam) {
      LodDraw d;
      d.g = v.g;
      d.octMask = v.mask;
      d.dist = dmin;
      const float half = LOD_N / 2 * v.g->scale;
      for (int o = 0; o < 8; o++) {
        d.seams[o] = v.seams[o];
        d.faces[o] = 0;
        if (!((v.mask >> o) & 1)) continue;
        if (drawWhole) { d.faces[o] = 63; continue; }
        vec3 lo = v.g->origin + vec3((o & 1) * half, ((o >> 1) & 1) * half, ((o >> 2) & 1) * half);
        vec3 hi = lo + vec3(half, half, half);
        lo = vec3(std::max(lo.x, v.g->bmin.x), std::max(lo.y, v.g->bmin.y), std::max(lo.z, v.g->bmin.z));
        hi = vec3(std::min(hi.x, v.g->bmax.x), std::min(hi.y, v.g->bmax.y), std::min(hi.z, v.g->bmax.z));
        const vec3 c = nearCam.pos;
        if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z || !cam.frustum.boxVisible(lo - c, hi - c)) continue;
        d.faces[o] = (uint8_t)((c.x > lo.x ? 1 : 0) | (c.x < hi.x ? 2 : 0) | (c.y > lo.y ? 4 : 0) | (c.y < hi.y ? 8 : 0) |
                               (c.z > lo.z ? 16 : 0) | (c.z < hi.z ? 32 : 0));
      }
      return d;
    };
    if (inFar) far.push_back(make(*farCam));
    if (inNear) near.push_back(make(nearCam));
    drawn++;
  }
  auto byDist = [](const LodDraw& a, const LodDraw& b) { return a.dist < b.dist; };
  std::sort(far.begin(), far.end(), byDist);
  std::sort(near.begin(), near.end(), byDist);
  const_cast<LodStats&>(stats_).drawn = drawn;
}
