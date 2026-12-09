#pragma once
// How close distant terrain comes to the real voxels, as numbers (docs/distant-terrain.md, "How it is checked").
//
// The real voxels of a place (the generator's chunks) and the coarse cells distant terrain draws there are both
// drawn with parallel rays from the same views, one coarse cell kTau pixels wide, and the two pictures compared:
//   cover    how much of a pixel's coverage differs, on average (0: the same outline)
//   overlap  pixels covered in both, over pixels covered in either (1: the same outline)
//   colour   the colour difference where either shows something (0..255, display values)
//   leak     rays that hit real voxels but pass the coarse cells, or hit them more than 2.5 cells farther on
//   early    rays the coarse cells stop more than 2.5 cells before the real voxels
// Liquids and things one walks through (grass, flowers) are left out on both sides. Cells drawn as crossed cards
// (CoarseGrid::cards) are drawn so here too: three cards through the cell's middle, cut out as its outlines.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "core/math.h"
#include "gen/coarse.h"
#include "gen/worldgen.h"
#include "lod/lod.h"
#include "world/chunk.h"
#include "world/registry.h"
#include "stb_image_write.h"

namespace lodcmp {

constexpr float kTau = 6.0f;  // a coarse cell is this many pixels wide in the pictures compared
constexpr int kSS = 2;        // rays per pixel, each way

// what a ray meets in a cell: the whole cell, a box inside it, or crossed cards, in one colour
struct Look {
  bool full = true;
  float lo[3] = {0, 0, 0}, hi[3] = {1, 1, 1};  // (cell units)
  float col[3] = {0, 0, 0};                    // linear
  bool cards = false;                          // crossed cards: per axis the card across it (CoarseCard's masks)
  uint16_t card[3] = {0, 0, 0};
};

// cells of `cs` voxels, each empty or with a look
struct Volume {
  ivec3 org{0, 0, 0};  // voxel position of cell (0, 0, 0)
  int cs = 1;
  int nx = 0, ny = 0, nz = 0;
  std::vector<uint16_t> v;          // (y * nz + z) * nx + x; 0: nothing
  std::vector<Look> looks{Look()};  // (looks[0] is not used)
  // blocks of 8 x 8 x 8 cells: is anything in them? (rays skip the empty ones)
  int bx = 0, by = 0, bz = 0;
  std::vector<uint8_t> blocks;

  void init(ivec3 voxelMin, ivec3 cells, int cellSize) {
    org = voxelMin;
    cs = cellSize;
    nx = cells.x; ny = cells.y; nz = cells.z;
    v.assign((size_t)nx * ny * nz, 0);
    looks.assign(1, Look());
    byState_.clear();
    halves_.clear();
    cards_.clear();
    last_ = 0; lastLook_ = 0;
  }
  size_t idx(int x, int y, int z) const { return ((size_t)y * nz + z) * nx + x; }
  // the look of a block state: 0 for air, liquids and what has no collision
  uint16_t lookOf(const Registry& reg, uint32_t st) {
    if (st == last_) return lastLook_;
    last_ = st;
    auto it = byState_.find(st);
    if (it != byState_.end()) return lastLook_ = it->second;
    uint16_t id = 0;
    if (st) {
      const BlockState& b = reg.state(st);
      vec3 lo(16, 16, 16), hi(0, 0, 0);
      bool cube = false;
      for (int i = 0; i < b.n; i++) {
        const LayerShape* sh = b.shp[i];
        if (!sh || sh->empty) continue;
        lo = vec3(std::min(lo.x, sh->lo.x), std::min(lo.y, sh->lo.y), std::min(lo.z, sh->lo.z));
        hi = vec3(std::max(hi.x, sh->hi.x), std::max(hi.y, sh->hi.y), std::max(hi.z, sh->hi.z));
        cube |= sh->cube;
      }
      if ((b.flags & SF_COLLIDE) && !(b.flags & SF_LIQUID) && hi.x > lo.x && hi.y > lo.y && hi.z > lo.z) {
        Look L;
        L.full = cube;
        const float l3[3] = {lo.x, lo.y, lo.z}, h3[3] = {hi.x, hi.y, hi.z};
        for (int a = 0; a < 3; a++) {
          L.lo[a] = cube ? 0.0f : std::clamp(l3[a] / 16.0f, 0.0f, 1.0f);
          L.hi[a] = cube ? 1.0f : std::clamp(h3[a] / 16.0f, 0.0f, 1.0f);
        }
        L.col[0] = b.albedo.x; L.col[1] = b.albedo.y; L.col[2] = b.albedo.z;
        looks.push_back(L);
        id = (uint16_t)(looks.size() - 1);
      }
    }
    byState_.emplace(st, id);
    return lastLook_ = id;
  }
  // the look of ground that fills the lower half of its cell (CoarseGrid::isHalf): the same, half as high
  uint16_t halfOf(uint16_t id) {
    if (!id) return 0;
    auto it = halves_.find(id);
    if (it != halves_.end()) return it->second;
    Look L = looks[id];
    L.full = false;
    L.hi[1] = L.lo[1] + 0.5f * (L.hi[1] - L.lo[1]);
    looks.push_back(L);
    const uint16_t h = (uint16_t)(looks.size() - 1);
    halves_.emplace(id, h);
    return h;
  }
  // the look of a cell drawn as crossed cards (CoarseCard)
  uint16_t cardOf(const Registry& reg, uint32_t st, uint64_t masks) {
    const auto key = std::make_pair(st, masks);
    auto it = cards_.find(key);
    if (it != cards_.end()) return it->second;
    Look L;
    L.full = false;
    L.cards = true;
    for (int a = 0; a < 3; a++) L.card[a] = (uint16_t)(masks >> (16 * a));
    const vec3 c = reg.state(st).albedo;
    L.col[0] = c.x; L.col[1] = c.y; L.col[2] = c.z;
    if (looks.size() >= 65535) return lookOf(reg, st);  // (out of looks: the block)
    looks.push_back(L);
    const uint16_t id = (uint16_t)(looks.size() - 1);
    cards_.emplace(key, id);
    return id;
  }
  // after the cells are set
  void finish() {
    bx = (nx + 7) / 8; by = (ny + 7) / 8; bz = (nz + 7) / 8;
    blocks.assign((size_t)bx * by * bz, 0);
    for (int y = 0; y < ny; y++)
      for (int z = 0; z < nz; z++) {
        const uint16_t* row = &v[idx(0, y, z)];
        uint8_t* brow = &blocks[((size_t)(y >> 3) * bz + (z >> 3)) * bx];
        for (int x = 0; x < nx; x++)
          if (row[x]) brow[x >> 3] = 1;
      }
  }
  size_t filled() const {
    size_t n = 0;
    for (uint16_t c : v) n += c != 0;
    return n;
  }

 private:
  std::unordered_map<uint32_t, uint16_t> byState_;
  std::unordered_map<uint16_t, uint16_t> halves_;
  std::map<std::pair<uint32_t, uint64_t>, uint16_t> cards_;
  uint32_t last_ = 0;
  uint16_t lastLook_ = 0;
};

// ---------------------------------------------------------------- what is compared
// The real voxels of a box of chunks (vmin and vmax on chunk borders), from the generator.
inline void realVoxels(const WorldGen& g, const Registry& reg, ivec3 vmin, ivec3 vmax, Volume& V) {
  V.init(vmin, vmax - vmin, 1);
  const ivec3 c0(floordiv(vmin.x, CS), floordiv(vmin.y, CS), floordiv(vmin.z, CS));
  const ivec3 cn((vmax.x - vmin.x) / CS, (vmax.y - vmin.y) / CS, (vmax.z - vmin.z) / CS);
  const int total = cn.x * cn.y * cn.z;
  std::atomic<int> next{0};
  std::mutex mu;
  auto work = [&]() {
    std::vector<uint32_t> cells(CS3);
    for (;;) {
      int i = next.fetch_add(1);
      if (i >= total) break;
      const ivec3 c(i % cn.x, i / (cn.x * cn.z), (i / cn.x) % cn.z);
      g.generate(c0 + c, cells.data());
      std::lock_guard<std::mutex> lk(mu);
      for (int y = 0; y < CS; y++)
        for (int z = 0; z < CS; z++) {
          uint16_t* row = &V.v[V.idx(c.x * CS, c.y * CS + y, c.z * CS + z)];
          const uint32_t* src = &cells[(size_t)cidx(0, y, z)];
          for (int x = 0; x < CS; x++) row[x] = V.lookOf(reg, src[x]);
        }
    }
  };
  const int nt = std::clamp((int)std::thread::hardware_concurrency(), 1, 4);
  std::vector<std::thread> th;
  for (int t = 1; t < nt; t++) th.emplace_back(work);
  work();
  for (auto& t : th) t.join();
  V.finish();
}

// The cells of a column of distant-terrain tiles that lie in a voxel box (on cell borders), as whole cubes: what
// LodManager draws for them. Under the grid lies solid ground, as there. cards: its cards are drawn (in place of the
// block where there is one: CoarseGrid::cards)
inline void addCoarseCells(const Registry& reg, const CoarseGrid& G, Volume& V, bool cards = false) {
  const int s = G.s;
  const uint16_t below = V.lookOf(reg, G.below);
  for (int l = LOD_PAD; l < LOD_PAD + LOD_N; l++)
    for (int i = LOD_PAD; i < LOD_PAD + LOD_N; i++) {
      const int cx = (G.x0 + i) - floordiv(V.org.x, s), cz = (G.z0 + l) - floordiv(V.org.z, s);
      if (cx < 0 || cz < 0 || cx >= V.nx || cz >= V.nz) continue;
      for (int cy = 0; cy < V.ny; cy++) {
        const int j = cy + floordiv(V.org.y, s) - G.y0;
        uint16_t look = j < 0 ? below : j >= G.ny ? 0 : V.lookOf(reg, G.cells[G.idx(i, j, l)]);
        if (look && j >= 0 && j < G.ny && G.isHalf(G.idx(i, j, l))) look = V.halfOf(look);
        V.v[V.idx(cx, cy, cz)] = look;
      }
    }
  if (!cards) return;
  const size_t layer = (size_t)G.nx * G.nz;
  for (const CoarseCard& k : G.cards) {
    const int j = (int)(k.gi / layer), l = (int)((k.gi % layer) / (size_t)G.nx), i = (int)(k.gi % (size_t)G.nx);
    const int cx = (G.x0 + i) - floordiv(V.org.x, s), cy = (G.y0 + j) - floordiv(V.org.y, s), cz = (G.z0 + l) - floordiv(V.org.z, s);
    if (cx < 0 || cy < 0 || cz < 0 || cx >= V.nx || cy >= V.ny || cz >= V.nz) continue;
    V.v[V.idx(cx, cy, cz)] = V.cardOf(reg, k.st, k.masks);
  }
}
// ...and its boxes (structures smaller than its cells: CoarseGrid::boxes), in its own columns: in each cell a box
// reaches into that holds nothing else, the part of the box in it, in the colour of its top or of its sides
inline void addCoarseBoxes(const Registry& reg, const CoarseGrid& G, Volume& V) {
  const int s = G.s;
  for (const CoarseBox& b : G.boxes)
    for (int j = b.lo[1] >> 3; j <= (b.hi[1] - 1) >> 3; j++)
      for (int l = std::max(LOD_PAD, b.lo[2] >> 3); l <= std::min(LOD_PAD + LOD_N - 1, (b.hi[2] - 1) >> 3); l++)
        for (int i = std::max(LOD_PAD, b.lo[0] >> 3); i <= std::min(LOD_PAD + LOD_N - 1, (b.hi[0] - 1) >> 3); i++) {
          const int cx = (G.x0 + i) - floordiv(V.org.x, s), cy = (G.y0 + j) - floordiv(V.org.y, s), cz = (G.z0 + l) - floordiv(V.org.z, s);
          if (cx < 0 || cy < 0 || cz < 0 || cx >= V.nx || cy >= V.ny || cz >= V.nz || V.v[V.idx(cx, cy, cz)]) continue;
          Look L;
          L.full = false;
          const int at[3] = {i, j, l};
          for (int a = 0; a < 3; a++) {
            L.lo[a] = std::clamp((float)(b.lo[a] - at[a] * 8) / 8.0f, 0.0f, 1.0f);
            L.hi[a] = std::clamp((float)(b.hi[a] - at[a] * 8) / 8.0f, 0.0f, 1.0f);
          }
          const vec3 c = reg.state(j == (b.hi[1] - 1) >> 3 ? b.top : b.side).albedo;
          L.col[0] = c.x; L.col[1] = c.y; L.col[2] = c.z;
          V.looks.push_back(L);
          V.v[V.idx(cx, cy, cz)] = (uint16_t)(V.looks.size() - 1);
        }
}
// ...for every tile column of a level that touches the box. exact: made from the real voxels (lodMakeExact); cards:
// with crossed cards
inline void coarseCells(const WorldGen& g, Registry& reg, int level, ivec3 vmin, ivec3 vmax, Volume& V, bool halfTops = true,
                        bool exact = false, bool cards = false) {
  const int s = 1 << level, T = LOD_N * s;
  V.init(vmin, ivec3((vmax.x - vmin.x) / s, (vmax.y - vmin.y) / s, (vmax.z - vmin.z) / s), s);
  std::vector<CoarseGrid> grids;
  for (int tz = floordiv(vmin.z, T); tz <= floordiv(vmax.z - 1, T); tz++)
    for (int tx = floordiv(vmin.x, T); tx <= floordiv(vmax.x - 1, T); tx++) {
      grids.emplace_back();
      g.generateCoarse(level, tx, tz, grids.back(), halfTops);
      if (exact)
        lodMakeExact(reg, (uint32_t)g.params().seed, grids.back(), g, {},
                     [&](ivec3 c, uint32_t* out, const ColumnInfo* cols) { g.generate(c, out, nullptr, cols); });
      addCoarseCells(reg, grids.back(), V, cards);
    }
  for (const CoarseGrid& G : grids) addCoarseBoxes(reg, G, V);  // (after every tile's cells: a box may reach into the next)
  V.finish();
}

// a part of a volume (on its cell borders)
inline void crop(const Volume& V, ivec3 vmin, ivec3 vmax, Volume& out) {
  const int s = V.cs;
  out.init(vmin, ivec3((vmax.x - vmin.x) / s, (vmax.y - vmin.y) / s, (vmax.z - vmin.z) / s), s);
  out.looks = V.looks;
  const int ox = (vmin.x - V.org.x) / s, oy = (vmin.y - V.org.y) / s, oz = (vmin.z - V.org.z) / s;
  for (int y = 0; y < out.ny; y++)
    for (int z = 0; z < out.nz; z++)
      for (int x = 0; x < out.nx; x++) {
        const int sx = x + ox, sy = y + oy, sz = z + oz;
        if (sx < 0 || sy < 0 || sz < 0 || sx >= V.nx || sy >= V.ny || sz >= V.nz) continue;
        out.v[out.idx(x, y, z)] = V.v[V.idx(sx, sy, sz)];
      }
  out.finish();
}

// A box of land to compare: `size` voxels wide (a multiple of 256: on the tile borders of levels 1 and 2), from
// under its lowest ground to above its trees, on chunk borders. The first one around the origin that is all land
// and no steeper than `maxRelief` voxels from its lowest to its highest ground.
inline bool findLandBox(const WorldGen& g, int size, int maxRelief, ivec3& vmin, ivec3& vmax) {
  for (int r = 0; r <= 24; r++)
    for (int bz = -r; bz <= r; bz++)
      for (int bx = -r; bx <= r; bx++) {
        if (std::max(std::abs(bx), std::abs(bz)) != r) continue;
        float lo = 1e30f, hi = -1e30f;
        for (int z = 0; z <= size; z += 16)
          for (int x = 0; x <= size; x += 16) {
            const float h = g.column(bx * size + x, bz * size + z).height;
            lo = std::min(lo, h);
            hi = std::max(hi, h);
          }
        if (lo < g.seaLevelVox() + 4 || hi - lo > (float)maxRelief) continue;
        vmin = ivec3(bx * size, floordiv((int)std::floor(lo) - 12, CS) * CS, bz * size);
        vmax = ivec3(bx * size + size, (floordiv((int)std::ceil(hi) + 76, CS) + 1) * CS, bz * size + size);
        return true;
      }
  return false;
}

// ---------------------------------------------------------------- rays
struct Hit {
  float t = -1;
  int face = 0;  // axis * 2 + (1: the ray travels along +axis)
  float col[3] = {0, 0, 0};
};

// The cells of a grid (n cells of size cs, corner at g0) a ray crosses, nearest first, until visit(cell, tEnter,
// enterAxis) returns true.
template <class F>
inline bool walk(const float o[3], const float d[3], const float g0[3], float cs, const int n[3], F&& visit) {
  float t0 = 0, t1 = 1e30f;
  int enter = 0;
  for (int a = 0; a < 3; a++) {
    if (std::fabs(d[a]) < 1e-9f) {
      if (o[a] < g0[a] || o[a] >= g0[a] + n[a] * cs) return false;
      continue;
    }
    float ta = (g0[a] - o[a]) / d[a], tb = (g0[a] + n[a] * cs - o[a]) / d[a];
    if (ta > tb) std::swap(ta, tb);
    if (ta > t0) { t0 = ta; enter = a; }
    t1 = std::min(t1, tb);
  }
  if (t0 >= t1) return false;
  float t = t0;
  int c[3], step[3];
  float tNext[3], tDelta[3];
  for (int a = 0; a < 3; a++) {
    c[a] = std::clamp((int)std::floor((o[a] + d[a] * (t + 1e-4f) - g0[a]) / cs), 0, n[a] - 1);
    step[a] = d[a] > 0 ? 1 : -1;
    const bool flat = std::fabs(d[a]) < 1e-9f;
    tNext[a] = flat ? 1e30f : (g0[a] + (c[a] + (d[a] > 0 ? 1 : 0)) * cs - o[a]) / d[a];
    tDelta[a] = flat ? 1e30f : std::fabs(cs / d[a]);
  }
  for (;;) {
    if (visit(c, t, enter)) return true;
    const int a = tNext[0] <= tNext[1] && tNext[0] <= tNext[2] ? 0 : (tNext[1] <= tNext[2] ? 1 : 2);
    c[a] += step[a];
    if (c[a] < 0 || c[a] >= n[a]) return false;
    t = tNext[a];
    tNext[a] += tDelta[a];
    enter = a;
  }
}
// a ray against a box: where it enters, and through which face
inline bool slab(const float o[3], const float d[3], const float lo[3], const float hi[3], float& tHit, int& face) {
  float t0 = -1e30f, t1 = 1e30f;
  int ax = 0;
  for (int a = 0; a < 3; a++) {
    if (std::fabs(d[a]) < 1e-9f) {
      if (o[a] < lo[a] || o[a] > hi[a]) return false;
      continue;
    }
    float ta = (lo[a] - o[a]) / d[a], tb = (hi[a] - o[a]) / d[a];
    if (ta > tb) std::swap(ta, tb);
    if (ta > t0) { t0 = ta; ax = a; }
    t1 = std::min(t1, tb);
  }
  if (t0 > t1 || t1 < 0) return false;
  tHit = t0;
  face = ax * 2 + (d[ax] > 0 ? 1 : 0);
  return true;
}
// light: a fixed sun and sky, the same for both pictures
inline float shade(int face) {
  static const float kSun[3] = {0.4423f, 0.7863f, 0.4314f};
  const float n = (face & 1) ? -kSun[face >> 1] : kSun[face >> 1];
  return 0.38f + 0.62f * std::max(0.0f, n);
}
// the first thing a ray meets in a volume (o, d in voxels, relative to nothing: world voxel coordinates)
inline Hit trace(const Volume& V, const float o[3], const float d[3]) {
  Hit h;
  const float cs = (float)V.cs;
  const float g0[3] = {(float)V.org.x, (float)V.org.y, (float)V.org.z};
  const int nb[3] = {V.bx, V.by, V.bz};
  walk(o, d, g0, cs * 8, nb, [&](const int b[3], float, int) {
    if (!V.blocks[((size_t)b[1] * V.bz + b[2]) * V.bx + b[0]]) return false;
    const float b0[3] = {g0[0] + b[0] * 8 * cs, g0[1] + b[1] * 8 * cs, g0[2] + b[2] * 8 * cs};
    const int n[3] = {std::min(8, V.nx - b[0] * 8), std::min(8, V.ny - b[1] * 8), std::min(8, V.nz - b[2] * 8)};
    return walk(o, d, b0, cs, n, [&](const int c[3], float t, int enter) {
      const int x = b[0] * 8 + c[0], y = b[1] * 8 + c[1], z = b[2] * 8 + c[2];
      const uint16_t id = V.v[V.idx(x, y, z)];
      if (!id) return false;
      const Look& L = V.looks[id];
      float th = t;
      int f = enter * 2 + (d[enter] > 0 ? 1 : 0);
      if (L.cards) {
        // the nearest of the three cards through the cell's middle, where its cut-out holds (rows and columns of the
        // card across x: y and z; across y: z and x; across z: y and x)
        static const int kRow[3] = {1, 2, 1}, kCol[3] = {2, 0, 0};
        const float c0[3] = {g0[0] + x * cs, g0[1] + y * cs, g0[2] + z * cs};
        float best = 1e30f;
        int bf = -1;
        for (int a = 0; a < 3; a++) {
          if (!L.card[a] || std::fabs(d[a]) < 1e-9f) continue;
          const float ta = (c0[a] + 0.5f * cs - o[a]) / d[a];
          if (ta >= best) continue;
          const float pr = (o[kRow[a]] + d[kRow[a]] * ta - c0[kRow[a]]) / cs, pc = (o[kCol[a]] + d[kCol[a]] * ta - c0[kCol[a]]) / cs;
          if (pr < 0 || pr >= 1 || pc < 0 || pc >= 1) continue;
          if (!((L.card[a] >> (std::min(3, (int)(pr * 4)) * 4 + std::min(3, (int)(pc * 4)))) & 1)) continue;
          best = ta;
          bf = a * 2 + (d[a] > 0 ? 1 : 0);
        }
        if (bf < 0) return false;
        th = best;
        f = bf;
      } else if (!L.full) {
        const float c0[3] = {g0[0] + x * cs, g0[1] + y * cs, g0[2] + z * cs};
        float lo[3], hi[3];
        for (int a = 0; a < 3; a++) { lo[a] = c0[a] + L.lo[a] * cs; hi[a] = c0[a] + L.hi[a] * cs; }
        if (!slab(o, d, lo, hi, th, f)) return false;
      }
      h.t = th;
      h.face = f;
      const float sh = shade(f);
      for (int k = 0; k < 3; k++) h.col[k] = L.col[k] * sh;
      return true;
    });
  });
  return h;
}

// ---------------------------------------------------------------- pictures
// A view of a voxel box from a direction (azimuth and elevation of where the eye is, in degrees), parallel rays.
struct View {
  float d[3], r[3], u[3], c[3];  // the rays' direction, right and up in the picture, the box's centre
  float halfW = 0, halfH = 0, back = 0;
};
inline View makeView(ivec3 vmin, ivec3 vmax, float azDeg, float elDeg) {
  View w;
  const float az = azDeg * 3.14159265f / 180, el = elDeg * 3.14159265f / 180;
  w.d[0] = -std::cos(el) * std::cos(az); w.d[1] = -std::sin(el); w.d[2] = -std::cos(el) * std::sin(az);
  const float rl = std::sqrt(w.d[0] * w.d[0] + w.d[2] * w.d[2]);
  w.r[0] = -w.d[2] / rl; w.r[1] = 0; w.r[2] = w.d[0] / rl;
  w.u[0] = w.r[1] * w.d[2] - w.r[2] * w.d[1];
  w.u[1] = w.r[2] * w.d[0] - w.r[0] * w.d[2];
  w.u[2] = w.r[0] * w.d[1] - w.r[1] * w.d[0];
  if (w.u[1] < 0)
    for (int k = 0; k < 3; k++) w.u[k] = -w.u[k];
  const float lo[3] = {(float)vmin.x, (float)vmin.y, (float)vmin.z}, hi[3] = {(float)vmax.x, (float)vmax.y, (float)vmax.z};
  for (int a = 0; a < 3; a++) w.c[a] = (lo[a] + hi[a]) * 0.5f;
  for (int k = 0; k < 8; k++) {
    float x = 0, y = 0, z = 0;
    for (int a = 0; a < 3; a++) {
      const float p = ((k >> a) & 1 ? hi[a] : lo[a]) - w.c[a];
      x += p * w.r[a]; y += p * w.u[a]; z += p * w.d[a];
    }
    w.halfW = std::max(w.halfW, std::fabs(x));
    w.halfH = std::max(w.halfH, std::fabs(y));
    w.back = std::max(w.back, std::fabs(z));
  }
  w.back += 4;
  return w;
}

struct Image {
  int w = 0, h = 0;
  std::vector<float> rgb, a, t;  // per pixel: colour (premultiplied) and coverage; per ray: distance (-1: nothing)
};
// ppv: pixels per voxel
inline void render(const View& w, float ppv, const Volume& V, Image& o) {
  o.w = std::max(1, (int)std::ceil(w.halfW * 2 * ppv));
  o.h = std::max(1, (int)std::ceil(w.halfH * 2 * ppv));
  o.rgb.assign((size_t)o.w * o.h * 3, 0);
  o.a.assign((size_t)o.w * o.h, 0);
  o.t.assign((size_t)o.w * o.h * kSS * kSS, -1);
  std::atomic<int> next{0};
  auto work = [&]() {
    for (;;) {
      const int j = next.fetch_add(1);
      if (j >= o.h) break;
      for (int i = 0; i < o.w; i++) {
        const size_t q = (size_t)j * o.w + i;
        for (int sj = 0; sj < kSS; sj++)
          for (int si = 0; si < kSS; si++) {
            const float x = (i + (si + 0.5f) / kSS) / ppv - w.halfW, y = w.halfH - (j + (sj + 0.5f) / kSS) / ppv;
            float org[3];
            for (int a = 0; a < 3; a++) org[a] = w.c[a] + w.r[a] * x + w.u[a] * y - w.d[a] * w.back;
            const Hit h = trace(V, org, w.d);
            if (h.t < 0) continue;
            for (int k = 0; k < 3; k++) o.rgb[q * 3 + k] += h.col[k] / (kSS * kSS);
            o.a[q] += 1.0f / (kSS * kSS);
            o.t[q * kSS * kSS + sj * kSS + si] = h.t;
          }
      }
    }
  };
  const int nt = std::clamp((int)std::thread::hardware_concurrency(), 1, 4);
  std::vector<std::thread> th;
  for (int t = 1; t < nt; t++) th.emplace_back(work);
  work();
  for (auto& t : th) t.join();
}

static const float kSky[3] = {0.45f, 0.62f, 0.85f};
inline bool writePng(const std::string& path, const Image& m) {
  std::vector<uint8_t> px((size_t)m.w * m.h * 3);
  for (size_t q = 0; q < (size_t)m.w * m.h; q++)
    for (int k = 0; k < 3; k++) {
      const float c = m.rgb[q * 3 + k] + (1 - m.a[q]) * kSky[k];
      px[q * 3 + k] = (uint8_t)std::lround(std::pow(std::clamp(c, 0.0f, 1.0f), 1 / 2.2f) * 255);
    }
  return stbi_write_png(path.c_str(), m.w, m.h, 3, px.data(), m.w * 3) != 0;
}

struct Score {
  double cover = 0, overlap = 0, colour = 0, area = 0, leak = 0, early = 0;
  void add(const Score& o) { cover += o.cover; overlap += o.overlap; colour += o.colour; area += o.area; leak += o.leak; early += o.early; }
  void scale(double f) { cover *= f; overlap *= f; colour *= f; area *= f; leak *= f; early *= f; }
};
// T: the real voxels' picture, L: the coarse cells'; cell: the coarse cell's size in voxels
inline Score compare(const Image& T, const Image& L, float cell) {
  Score r;
  double ce = 0, co = 0, at = 0, al = 0, in = 0, un = 0;
  size_t n = 0, nc = 0, hits = 0, leak = 0, early = 0;
  const int S2 = kSS * kSS;
  for (size_t q = 0; q < (size_t)T.w * T.h; q++) {
    ce += std::fabs(T.a[q] - L.a[q]);
    at += T.a[q];
    al += L.a[q];
    const bool a = T.a[q] >= 0.5f, b = L.a[q] >= 0.5f;
    in += a && b;
    un += a || b;
    n++;
    if (std::max(T.a[q], L.a[q]) > 0.02f) {
      double d = 0;
      for (int k = 0; k < 3; k++) {
        const double x = std::pow(std::clamp(T.rgb[q * 3 + k] + (1 - T.a[q]) * kSky[k], 0.0f, 1.0f), 1 / 2.2);
        const double y = std::pow(std::clamp(L.rgb[q * 3 + k] + (1 - L.a[q]) * kSky[k], 0.0f, 1.0f), 1 / 2.2);
        d += (x - y) * (x - y);
      }
      co += std::sqrt(d / 3);
      nc++;
    }
    for (int k = 0; k < S2; k++) {
      const float tt = T.t[q * S2 + k], tl = L.t[q * S2 + k];
      if (tt < 0) continue;
      hits++;
      if (tl < 0 || tl > tt + 2.5f * cell) leak++;
      else if (tl < tt - 2.5f * cell) early++;
    }
  }
  r.cover = n ? ce / n : 0;
  r.overlap = un > 0 ? in / un : 1;
  r.colour = nc ? co / nc * 255 : 0;
  r.area = at > 0 ? al / at : 0;
  r.leak = hits ? (double)leak / hits : 0;
  r.early = hits ? (double)early / hits : 0;
  return r;
}

// The usual six views: four from the sides at two heights, one steep, one low.
static const float kViews[6][2] = {{35, 22}, {118, 40}, {215, 30}, {300, 18}, {70, 65}, {160, 10}};

// The mean score of the coarse cells of a level against the real voxels of the same box, over `views` of kViews.
// outDir (optional): the pictures, as <outDir>/<name>_l<level>_<view>_{real,far}.png; px: how many pixels wide a
// coarse cell is in them
inline Score scoreLevel(const Volume& real, const Volume& coarse, int views, const std::string& outDir = "",
                        const std::string& name = "", float px = kTau) {
  const ivec3 vmin = real.org, vmax = real.org + ivec3(real.nx, real.ny, real.nz) * real.cs;
  const float ppv = px / coarse.cs;
  Score sum;
  for (int v = 0; v < views; v++) {
    const View w = makeView(vmin, vmax, kViews[v][0], kViews[v][1]);
    Image T, L;
    render(w, ppv, real, T);
    render(w, ppv, coarse, L);
    sum.add(compare(T, L, (float)coarse.cs));
    if (!outDir.empty()) {
      int level = 0;
      while ((1 << level) < coarse.cs) level++;
      char base[256];
      std::snprintf(base, sizeof base, "%s/%s_l%d_%c", outDir.c_str(), name.c_str(), level, 'a' + v);
      writePng(std::string(base) + "_real.png", T);
      writePng(std::string(base) + "_far.png", L);
    }
  }
  sum.scale(1.0 / std::max(1, views));
  return sum;
}

}  // namespace lodcmp
