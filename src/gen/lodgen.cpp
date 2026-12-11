// Coarse voxels for distant terrain: the generator sampled at 2^level voxels per cell (see gen/coarse.h).
#include "gen/worldgen.h"
#include "gen/coarse.h"
#include "lod/lodreduce.h"
#include "world/registry.h"
#include "world/chunk.h"
#include "core/util.h"
#include <cmath>
#include <algorithm>

uint32_t coarseCube(Registry& reg, uint32_t st) {
  if (!st) return 0;
  const BlockState& b = reg.state(st);
  // (of several layers the one that fills most of the voxel, the first of equals: leaves grown around a twig are
  // one voxel of both, and show as leaves)
  int most = 0;
  for (int i = 1; i < b.n; i++)
    if (reg.model(b.l[i].model).volume > reg.model(b.l[most].model).volume) most = i;
  const Layer L = b.l[most];
  if (b.n == 1 && L.model == (uint16_t)reg.modelFull && L.rot == 0 && L.xf == 0) return st;
  return reg.mixed(reg.modelFull, L.texA, L.texB, L.mix, L.p, 0, L.paintA, L.paintB);
}

uint32_t canopyCube(Registry& reg, uint32_t st, int patternTex) {
  st = coarseCube(reg, st);
  const BlockState& b = reg.state(st);
  if (b.alpha[0] == AlphaMode::Opaque || patternTex < 0) return st;
  // the leaves' colour with an opaque pattern's light and dark: a canopy seen from far, no holes through the ground
  const uint8_t p[4] = {128, 255, 128, 0};
  return reg.mixed(reg.modelFull, b.l[0].texA, patternTex, MIX_LUMA, p, 0, b.l[0].paintA, 0);  // (in the leaves' colour)
}

// ------------------------------------------------------------------ coarse terrain
namespace {
// how much of the ground the tree crowns of a biome cover seen from above (measured on generated forests at
// 2-8 voxel cells, see tests): used where cells are too big for single trees
float canopyCover(Biome b) {
  switch (b) {
    case B_FOREST: return 0.62f;
    case B_TAIGA: return 0.5f;
    case B_JUNGLE: return 0.78f;
    case B_BIRCH: return 0.3f;
    case B_BLOSSOM: return 0.4f;
    case B_SWAMP: return 0.28f;
    case B_MOUNTAINS: return 0.12f;
    case B_PLAINS: return 0.05f;
    case B_SAVANNA: return 0.08f;
    case B_SNOWY: return 0.06f;
    default: return 0;
  }
}
}  // namespace

void WorldGen::generateCoarse(int level, int tx, int tz, CoarseGrid& G, bool halfTops, bool cards) const {
  Registry& reg = *reg_;
  const int s = 1 << level, P = LOD_PAD, N = LOD_N;
  G.level = level;
  G.s = s;
  G.tx = tx;
  G.tz = tz;
  G.nx = G.nz = N + 2 * P;
  G.x0 = tx * N - P;
  G.z0 = tz * N - P;
  const int nx = G.nx, nz = G.nz;
  const int X0 = G.x0 * s, Z0 = G.z0 * s;  // voxel position of the grid corner

  // ---- columns: the surface height averaged over the cell (a tent over its centre and corners), the climate of
  // its centre, and the slope
  struct Col { ColumnInfo c; float h = 0, steep = 0; };
  std::vector<float> corner((size_t)(nx + 1) * (nz + 1));
  for (int l = 0; l <= nz; l++)
    for (int i = 0; i <= nx; i++) corner[(size_t)l * (nx + 1) + i] = column(X0 + i * s, Z0 + l * s).height;
  std::vector<Col> cols((size_t)nx * nz);
  float minH = 1e30f, maxH = -1e30f;
  for (int l = 0; l < nz; l++)
    for (int i = 0; i < nx; i++) {
      Col& C = cols[(size_t)l * nx + i];
      C.c = column(X0 + i * s + s / 2, Z0 + l * s + s / 2);
      const float* cr = &corner[(size_t)l * (nx + 1) + i];
      C.h = 0.5f * C.c.height + 0.125f * (cr[0] + cr[1] + cr[nx + 1] + cr[nx + 2]);
      // (a column's height is that of the voxel column at its coordinates, whose middle lies half a voxel past
      // them: the samples lie half a voxel off the cell's middle, both ways. Taken back along the slope)
      C.h -= 0.25f * ((cr[1] + cr[nx + 2] - cr[0] - cr[nx + 1]) + (cr[nx + 1] + cr[nx + 2] - cr[0] - cr[1])) / (float)s;
      minH = std::min(minH, C.h);
      maxH = std::max(maxH, C.h);
    }
  for (int l = 0; l < nz; l++)
    for (int i = 0; i < nx; i++) {
      auto H = [&](int a, int b) { return cols[(size_t)std::clamp(b, 0, nz - 1) * nx + std::clamp(a, 0, nx - 1)].h; };
      float gx = (H(i + 1, l) - H(i - 1, l)) / (float)((std::min(i + 1, nx - 1) - std::max(i - 1, 0)) * s);
      float gz = (H(i, l + 1) - H(i, l - 1)) / (float)((std::min(l + 1, nz - 1) - std::max(l - 1, 0)) * s);
      cols[(size_t)l * nx + i].steep = std::sqrt(gx * gx + gz * gz);
    }

  // ---- heights that hold anything: from below the lowest ground to above the highest trees and towers
  const float ohAmp = p_.overhangs > 0 ? p_.overhangs * 11 * VPM * 1.75f : 0;
  const bool useOver = ohAmp > 0 && level <= 3;
  const bool trees = level <= LOD_MAX_CROWN_LEVEL && anyFeatures();
  const bool built = level <= LOD_MAX_STRUCTURE_LEVEL && p_.structures > 0;
  const bool boxed = !built && level <= LOD_MAX_BOX_LEVEL && p_.structures > 0;
  float lo = std::min(minH, (float)seaY_) - ohAmp - 2.0f * s;
  float hi = std::max(maxH + ohAmp, (float)seaY_ + 1) + (trees || built || boxed ? 70.0f : 0.0f) + 2.0f * s;
  G.y0 = floordiv((int)std::floor(lo), s);
  G.ny = floordiv((int)std::ceil(hi), s) - G.y0 + 1;
  const int ny = G.ny;
  G.below = S.stone;
  G.cells.assign((size_t)nx * ny * nz, 0);
  G.waterY.assign((size_t)nx * nz, -1);
  G.waterFrac.assign((size_t)nx * nz, 0);
  G.half.clear();
  if (halfTops) G.half.assign(G.cells.size(), 0);
  G.boxes.clear();
  G.canopy.clear();
  G.canopySt.clear();
  G.cards.clear();
  G.withCards = cards && level <= LOD_MAX_FEATURE_LEVEL;

  // ---- solid where most of the cell is ground (density at its centre), sea where any of it is below sea level and
  // the ground there is under the sea (land a little above the sea stays land in cells much taller than that).
  // With half tops the land's height goes in steps of half a cell: a cell the ground fills to between a quarter
  // and three quarters is to be ground in its lower half. Here such cells are only marked (1: ground, to lose its
  // upper half; 2: air, to gain a lower half): what stands on the ground is placed first, in whole cells as ever,
  // and the half tops are made of what is still bare (see the end). The sea's floor keeps whole cells.
  constexpr uint32_t SOLID = 0xffffffffu, WATER = 0xfffffffeu;
  const float quarter = 0.25f * s;
  for (int l = 0; l < nz; l++)
    for (int i = 0; i < nx; i++) {
      const Col& C = cols[(size_t)l * nx + i];
      const double x = X0 + i * s + s * 0.5, z = Z0 + l * s + s * 0.5;
      const double amp = p_.overhangs * 11.0 * VPM * (0.25 + C.c.mountain * 1.5);
      for (int j = 0; j < ny; j++) {
        const int yb = (G.y0 + j) * s;
        const float yc = yb + s * 0.5f;
        // (the top of the ground's highest voxel lies half a voxel above its height, on average)
        float d = C.h + 0.5f - yc;
        if (useOver && d > -ohAmp - s && d < ohAmp + s) d += (float)(nOver.n3(x / (VPM * 26.0), yc / (VPM * 16.0), z / (VPM * 26.0)) * amp);
        uint32_t v = 0;
        const bool sea = yb <= seaY_ && C.h < seaY_ + 1;
        if (d > 0) v = SOLID;
        else if (sea) v = WATER;
        if (halfTops && !sea && d < quarter && d >= -quarter) G.half[G.idx(i, j, l)] = d > 0 ? 1 : 2;
        G.cells[G.idx(i, j, l)] = v;
      }
    }

  // ---- materials: surface, the layer under it, and deeper ground where it can be seen (a face toward air or
  // water, or near enough to the surface to show at the seam to finer terrain)
  G.kind.resize(G.cells.size());
  for (size_t k = 0; k < G.kind.size(); k++) G.kind[k] = G.cells[k] == SOLID ? LC_GROUND : LC_OPEN;
  auto solidAt = [&](int i, int j, int l) {
    if (j < 0) return true;
    if (j >= ny || i < 0 || l < 0 || i >= nx || l >= nz) return true;  // beside the grid: no face to show
    return G.kind[G.idx(i, j, l)] != LC_OPEN;
  };
  for (int l = 0; l < nz; l++)
    for (int i = 0; i < nx; i++) {
      const Col& C = cols[(size_t)l * nx + i];
      const int x = X0 + i * s + s / 2, z = Z0 + l * s + s / 2;
      int runTop = -1;  // the surface cell of the current run of ground
      bool waterSeen = false;
      for (int j = ny - 1; j >= 0; j--) {
        uint32_t& c = G.cells[G.idx(i, j, l)];
        const int yb = (G.y0 + j) * s;
        if (c == WATER) {
          runTop = -1;
          if (!waterSeen) {
            waterSeen = true;
            G.waterY[(size_t)l * nx + i] = j;
            G.waterFrac[(size_t)l * nx + i] = (uint8_t)std::clamp((int)std::lround((seaY_ + 1 - yb) * 8.0 / s), 1, 8);
            c = C.c.temp < -0.5f ? S.ice : S.water;
          } else {
            c = S.water;
          }
          continue;
        }
        if (c != SOLID) { runTop = -1; continue; }
        if (runTop < 0) {
          runTop = j;
          // the voxel height of this surface: the column's height when it lies in this cell, else the cell's top
          int ys = yb + s - 1;
          if (C.h >= yb - s && C.h < yb + 2 * s) ys = std::clamp((int)std::floor(C.h), yb, yb + s - 1);
          c = topMaterial(C.c, x, ys, z, C.steep);
          continue;
        }
        int depth = (runTop - j) * s;
        bool seen = runTop - j <= 2 || !solidAt(i + 1, j, l) || !solidAt(i - 1, j, l) || !solidAt(i, j - 1, l) ||
                    !solidAt(i, j, l + 1) || !solidAt(i, j, l - 1);
        if (!seen) c = G.below;
        else if (depth <= 4) c = subMaterial(C.c, yb + s / 2);
        else c = deepMaterial(C.c, x, yb + s / 2, z, depth, false);
      }
    }

  // ---- what stands on the ground. Up to 16-voxel cells: the structures and the trees themselves, by the outline
  // rule (structures first, as in chunks: they dig into the ground and no tree grows beside them)
  if (built) coarseStructures(G);
  if (trees) {
    std::vector<float> ground((size_t)nx * nz);
    for (size_t k = 0; k < ground.size(); k++) ground[k] = cols[k].h;
    coarseTrees(G, ground);
  } else if (p_.trees > 0) {
    // cells larger than a tree: the share of the ground the crowns of its biome cover, laid over the colour of the
    // ground's top (the mesher mixes the two: no pattern, the same at every level)
    G.canopy.assign((size_t)nx * nz, 0);
    G.canopySt.assign((size_t)nx * nz, 0);
    for (int l = 0; l < nz; l++)
      for (int i = 0; i < nx; i++) {
        const Col& C = cols[(size_t)l * nx + i];
        float cov = canopyCover(C.c.biome);
        if (cov <= 0) continue;
        cov = 1.0f - std::pow(1.0f - cov, p_.trees);
        int tex = S.tLeaves;
        switch (C.c.biome) {
          case B_TAIGA: case B_SNOWY: case B_MOUNTAINS: tex = S.tLeavesPine; break;
          case B_JUNGLE: tex = S.tLeavesJungle; break;
          case B_BIRCH: tex = S.tLeavesBirch; break;
          case B_BLOSSOM: tex = S.tBlossom; break;
          case B_SAVANNA: tex = S.tLeavesAcacia; break;
          default: break;
        }
        if (tex < 0) continue;
        const size_t col = (size_t)l * nx + i;
        G.canopy[col] = (uint8_t)std::clamp((int)std::lround(cov * 255.0f), 0, 255);
        G.canopySt[col] = canopyCube(reg, reg.simple(S.mFull, tex), S.tMoss);
      }
  }

  // ---- half tops. Air marked to gain a lower half becomes ground where it is still air, stands on ground and has
  // air above it; then every half top that something stands on, or that is no longer ground, is given up.
  if (halfTops) {
    const size_t layer = (size_t)nx * nz;
    for (int l = 0; l < nz; l++)
      for (int i = 0; i < nx; i++) {
        const Col& C = cols[(size_t)l * nx + i];
        for (int j = 1; j < ny; j++) {
          const size_t g = G.idx(i, j, l);
          if (G.half[g] != 2) continue;
          G.half[g] = 0;
          if (G.cells[g] || G.kind[g - layer] != LC_GROUND || (j + 1 < ny && G.cells[g + layer])) continue;
          const int yb = (G.y0 + j) * s;
          G.cells[g] = topMaterial(C.c, X0 + i * s + s / 2, std::clamp((int)std::floor(C.h), yb, yb + s - 1), Z0 + l * s + s / 2, C.steep);
          G.kind[g] = LC_GROUND;
          G.half[g] = 1;
        }
      }
  }
  coarseHalfTops(G);
  if (boxed) coarseStructureBoxes(G);  // (on the ground as it is drawn, half tops and all)
  coarseSortCards(G);
}

// A cell of ground filled to half keeps its half top only while it is the ground it was made as and has air above
// it: under a trunk, a wall or an overhang it is a whole cell (what stands on it would hang half a cell up).
void coarseHalfTops(CoarseGrid& G) {
  if (G.half.empty()) return;
  if (G.half.size() != G.cells.size()) { G.half.clear(); return; }
  const size_t layer = (size_t)G.nx * G.nz;
  for (size_t i = 0; i < G.half.size(); i++)
    if (G.half[i] && (G.kind[i] != LC_GROUND || (i + layer < G.cells.size() && G.cells[i + layer] != 0))) G.half[i] = 0;
}

void coarseSortCards(CoarseGrid& G) {
  G.cards.erase(std::remove_if(G.cards.begin(), G.cards.end(),
                               [&](const CoarseCard& k) {
                                 const uint8_t kd = k.gi < G.kind.size() ? G.kind[k.gi] : LC_GROUND;
                                 return kd != LC_OPEN && kd != LC_THIN && kd != LC_GROWN;
                               }),
                G.cards.end());
  std::sort(G.cards.begin(), G.cards.end(), [](const CoarseCard& a, const CoarseCard& b) { return a.gi < b.gi; });
}

// ------------------------------------------------------------------ structures
// Houses, towers, ruins and wells in coarse cells: each structure that reaches the tile is built by the code that
// builds it in chunks, into scratch chunks, and its voxels are shrunk by the outline rule. A cell becomes
//   - open, where the structure dug most of it out of the ground (a house set into a hillside),
//   - the structure's block, where most of the cell is its matter (foundations, thick walls), whatever was there,
//   - the structure's block where its outline covers half the cell from a side that nothing solid stands beside
//     (walls one voxel thick, roofs), if the cell was open.
// A structure too small for any of its cells to pass still shows as one cell, the one it covers most, as long as
// it is at least half a cell's side in outline: a house seen from a kilometre away is a block, not nothing.
void WorldGen::coarseStructures(CoarseGrid& G) const {
  Registry& reg = *reg_;
  const int level = G.level, s = G.s, nx = G.nx, ny = G.ny, nz = G.nz;
  // the tile and two columns around it (see coarseTrees)
  const int i0 = LOD_PAD - 2, n = LOD_N + 4;
  const int vx0 = (G.x0 + i0) * s, vx1 = vx0 + n * s, vz0 = (G.z0 + i0) * s, vz1 = vz0 + n * s;
  const int CELL = STRUCT_CELL;
  static thread_local OutlineCells A;
  static thread_local std::vector<uint32_t> scratch;
  static thread_local std::vector<uint16_t> cleared;
  static thread_local std::vector<OutlineKeep> keep;
  scratch.resize(CS3);
  const uint32_t untouched = S.bedrockish;
  StructPlan P;
  // (a structure and the margin it may write into lie inside its region cell)
  for (int rz = floordiv(vz0, CELL); rz <= floordiv(vz1 - 1, CELL); rz++)
    for (int rx = floordiv(vx0, CELL); rx <= floordiv(vx1 - 1, CELL); rx++) {
      if (!structurePlan(rx, rz, P)) continue;
      ivec3 lo, hi;
      structureBox(P, lo, hi);
      if (hi.x < vx0 || lo.x >= vx1 || hi.z < vz0 || lo.z >= vz1) continue;
      if (hi.y < G.y0 * s || lo.y >= (G.y0 + ny) * s) continue;
      // its own cells
      const ivec3 cmin(floordiv(lo.x, s), floordiv(lo.y, s), floordiv(lo.z, s));
      const ivec3 cn(floordiv(hi.x, s) - cmin.x + 1, floordiv(hi.y, s) - cmin.y + 1, floordiv(hi.z, s) - cmin.z + 1);
      A.init(&reg, level, cmin * s, cn);
      cleared.assign((size_t)cn.x * cn.y * cn.z, 0);
      for (int cz = floordiv(lo.z, CS); cz <= floordiv(hi.z, CS); cz++)
        for (int cy = floordiv(lo.y, CS); cy <= floordiv(hi.y, CS); cy++)
          for (int cx = floordiv(lo.x, CS); cx <= floordiv(hi.x, CS); cx++) {
            // The chunk starts as a block no structure is made of, so what the structure wrote can be told from
            // what it left alone, air included. (A ruin reads the chunk back for where its rubble may lie, and
            // finds ground wherever it has not built.)
            std::fill(scratch.begin(), scratch.end(), untouched);
            structureInto(P, ivec3(cx, cy, cz), scratch.data());
            const int bx = cx * CS, by = cy * CS, bz = cz * CS;
            for (int y = std::max(lo.y, by); y <= std::min(hi.y, by + CS - 1); y++)
              for (int z = std::max(lo.z, bz); z <= std::min(hi.z, bz + CS - 1); z++)
                for (int x = std::max(lo.x, bx); x <= std::min(hi.x, bx + CS - 1); x++) {
                  const uint32_t v = scratch[(size_t)cidx(x - bx, y - by, z - bz)];
                  if (v == untouched) continue;
                  if (v) A.set(x, y, z, v);
                  else {
                    uint16_t& c = cleared[A.cell(floordiv(x, s) - cmin.x, floordiv(y, s) - cmin.y, floordiv(z, s) - cmin.z)];
                    if (c < 65535) c++;
                  }
                }
          }
      const int m = A.m, mm = m * m, vol = s * s * s;
      auto gridOf = [&](int cx, int cy, int cz, int& gi, int& gj, int& gl) {
        gi = cmin.x + cx - G.x0;
        gj = cmin.y + cy - G.y0;
        gl = cmin.z + cz - G.z0;
        return gi >= 0 && gj >= 0 && gl >= 0 && gi < nx && gj < ny && gl < nz;
      };
      // dug out, and built for the most part
      for (int cy = 0; cy < cn.y; cy++)
        for (int cz = 0; cz < cn.z; cz++)
          for (int cx = 0; cx < cn.x; cx++) {
            int gi, gj, gl;
            if (!gridOf(cx, cy, cz, gi, gj, gl)) continue;
            const size_t ci = A.cell(cx, cy, cz), g = G.idx(gi, gj, gl);
            // (the ground a structure stands on was levelled for it: whole cells there, as the structure's are)
            if (!G.half.empty()) G.half[g] = 0;
            if (A.most(ci)) {
              G.cells[g] = A.material(ci);
              G.kind[g] = LC_BUILT;
              if (G.waterY[(size_t)gl * nx + gi] == gj) G.waterY[(size_t)gl * nx + gi] = -1;  // no longer the sea's surface
            } else if ((int)cleared[ci] * 2 > vol && G.kind[g] == LC_GROUND) {
              G.cells[g] = 0;
              G.kind[g] = LC_OPEN;
            }
          }
      // outlines
      auto blocked = [&](int gi, int gj, int gl) {
        if (gj < 0) return true;
        if (gj >= ny || gi < 0 || gl < 0 || gi >= nx || gl >= nz) return false;
        return G.kind[G.idx(gi, gj, gl)] >= LC_GROUND;
      };
      keep.clear();
      int bestCover = 0;
      size_t bestCell = 0;
      for (int cy = 0; cy < cn.y; cy++)
        for (int cz = 0; cz < cn.z; cz++)
          for (int cx = 0; cx < cn.x; cx++) {
            const size_t ci = A.cell(cx, cy, cz);
            if (!A.any(ci) || !A.material(ci)) continue;
            const int c0 = A.covered(ci, 0), c1 = A.covered(ci, 1), c2 = A.covered(ci, 2);
            // (the cell it covers most, of those above its floor: the first of them when several do alike)
            const int cover = std::max(c0, std::max(c1, c2));
            if ((cmin.y + cy + 1) * s > P.floorY && cover > bestCover) {
              bestCover = cover;
              bestCell = ci;
            }
            int gi, gj, gl;
            if (!gridOf(cx, cy, cz, gi, gj, gl)) continue;
            const size_t g = G.idx(gi, gj, gl);
            if (G.cells[g]) continue;
            if ((c1 * 2 >= mm && !blocked(gi, gj - 1, gl) && !blocked(gi, gj + 1, gl)) ||
                (c0 * 2 >= mm && !blocked(gi - 1, gj, gl) && !blocked(gi + 1, gj, gl)) ||
                (c2 * 2 >= mm && !blocked(gi, gj, gl - 1) && !blocked(gi, gj, gl + 1)))
              keep.push_back({g, A.material(ci)});
          }
      for (const OutlineKeep& k : keep) {
        G.cells[k.gi] = k.st;
        G.kind[k.gi] = LC_THIN;
      }
      // One block where it stands, whatever its cells came to: the cell it covers most (chosen from the structure
      // alone, so every tile that holds the cell agrees). Not for what is smaller than half a cell's side.
      const int high = P.kind == 4 ? 9 : P.kind == 3 ? 8 : P.stories * P.storyH + (P.kind == 2 ? 1 : std::min(P.w, P.d) / 2);
      const int outline = std::max(P.w * P.d, std::max(P.w, P.d) * high);
      if (bestCover > 0 && outline * 2 >= s * s) {
        const int cx = (int)(bestCell % (size_t)cn.x), cz = (int)((bestCell / (size_t)cn.x) % (size_t)cn.z), cy = (int)(bestCell / ((size_t)cn.x * cn.z));
        int gi, gj, gl;
        if (gridOf(cx, cy, cz, gi, gj, gl) && !G.cells[G.idx(gi, gj, gl)]) {
          G.cells[G.idx(gi, gj, gl)] = A.material(bestCell);
          G.kind[G.idx(gi, gj, gl)] = LC_THIN;
        }
      }
    }
}

// Structures too small for the cells of a level, as boxes (WorldGen::structureBoxes), where they are an eighth of a
// cell or more. A box stands on the ground as the level draws it: where the cells bury its floor it is lifted onto
// them, and it reaches down to them (a stilt hut stays on its stilts, which are too thin to draw, unless buried).
void WorldGen::coarseStructureBoxes(CoarseGrid& G) const {
  const int s = G.s, CELL = STRUCT_CELL;
  const int vx0 = (G.x0 + LOD_PAD) * s, vx1 = vx0 + LOD_N * s, vz0 = (G.z0 + LOD_PAD) * s, vz1 = vz0 + LOD_N * s;
  StructPlan P;
  std::vector<StructBox> boxes;
  auto e8 = [&](int v, int c0) { return (int)std::lround((double)v * 8.0 / s) - c0 * 8; };  // voxels to eighths
  for (int rz = floordiv(vz0, CELL); rz <= floordiv(vz1 - 1, CELL); rz++)
    for (int rx = floordiv(vx0, CELL); rx <= floordiv(vx1 - 1, CELL); rx++) {
      if (!structurePlan(rx, rz, P)) continue;
      boxes.clear();
      structureBoxes(P, boxes);
      for (const StructBox& b : boxes) {
        if (b.hi.x <= vx0 || b.lo.x >= vx1 || b.hi.z <= vz0 || b.lo.z >= vz1) continue;
        const ivec3 size = b.hi - b.lo;
        if (std::max(size.x, std::max(size.y, size.z)) * 8 < s) continue;  // less than an eighth of a cell
        CoarseBox c;
        c.lo[0] = e8(b.lo.x, G.x0); c.hi[0] = e8(b.hi.x, G.x0);
        c.lo[1] = e8(b.lo.y, G.y0); c.hi[1] = e8(b.hi.y, G.y0);
        c.lo[2] = e8(b.lo.z, G.z0); c.hi[2] = e8(b.hi.z, G.z0);
        for (int a = 0; a < 3; a++) c.hi[a] = std::max(c.hi[a], c.lo[a] + 1);
        // the ground the level draws under its middle
        const int gi = ((c.lo[0] + c.hi[0]) / 2) >> 3, gl = ((c.lo[2] + c.hi[2]) / 2) >> 3;
        if (gi < 0 || gl < 0 || gi >= G.nx || gl >= G.nz) continue;
        int ground = -1;
        for (int j = G.ny - 1; j >= 0 && ground < 0; j--) {
          const size_t k = G.idx(gi, j, gl);
          if (G.kind[k] == LC_GROUND || G.kind[k] == LC_CANOPY) ground = (j + 1) * 8 - (G.isHalf(k) ? 4 : 0);
        }
        if (ground < 0) ground = 0;
        const int lift = std::max(0, ground - e8(P.floorY, G.y0));
        c.hi[1] += lift;
        if (P.kind != 5 || lift) c.lo[1] = ground;
        c.hi[1] = std::min(c.hi[1], G.ny * 8);
        if (c.hi[1] <= c.lo[1]) continue;
        c.top = b.top;
        c.side = b.side;
        G.boxes.push_back(c);
      }
    }
}

// ------------------------------------------------------------------ trees, boulders and logs
// The generator's own feature code writes them into the outlines of the tile's cells (up to 8-voxel cells voxel
// by voxel; in 16-voxel cells each tree as boxes), and the outline rule makes the cells: see lod/lodreduce.h.
void WorldGen::coarseTrees(CoarseGrid& G, const std::vector<float>& ground) const {
  Registry& reg = *reg_;
  const int level = G.level, s = G.s, nx = G.nx, ny = G.ny;
  // The tile and two columns around it. The tile's faces see the column beside it, and whether a cell of that
  // column is kept depends on the cells beside it in turn (the rest of the padding only shades).
  const int i0 = LOD_PAD - 2, n = LOD_N + 4;
  static thread_local OutlineCells V;
  V.init(&reg, level, ivec3((G.x0 + i0) * s, G.y0 * s, (G.z0 + i0) * s), ivec3(n, ny, n));
  const bool boxes = level > LOD_MAX_FEATURE_LEVEL;
  if (boxes) coarseCrowns(V);
  else coarseFeatures(V);
  const int m = V.m, mm = m * m;
  const uint32_t seed32 = (uint32_t)p_.seed;
  static thread_local std::vector<OutlineKeep> keep;
  keep.clear();
  auto apply = [&]() {
    for (const OutlineKeep& k : keep) {
      G.cells[k.gi] = k.st;
      G.kind[k.gi] = LC_THIN;
    }
  };

  if (boxes) {
    // ---- Cells larger than a tree. A cell of forest is neither full nor empty from any side, and a block in its
    // place hides all of it: were every cell kept that is half hidden from some side, a forest that lets half
    // the ground show from above would close into a slab, and every lone tree would stand as a block twice its
    // size. So here cells are kept in a share: as many as the crowns hide of the column seen from above, and no
    // more than they hide of the cell seen from the side (which columns: lodDither). Forests stay as open as they
    // are, and of trees much smaller than a cell there stand as many blocks as they hide together.
    // (leaves this far away: an opaque block in their colour, as the canopy farther on. Their texture's holes are
    // far smaller than a pixel there)
    const int unit = 1 << V.ushift;
    for (int l = 1; l < n - 1; l++)
      for (int i = 1; i < n - 1; i++) {
        const int gi = i0 + i, gl = i0 + l;
        int top = ny - 1;
        while (top >= 0 && G.kind[G.idx(gi, top, gl)] < LC_GROUND) top--;
        const int cu = V.coveredAbove(i, top + 1, l);
        if (!cu) continue;
        const uint64_t u = lodDither(level, G.x0 + gi, G.z0 + gl, seed32 + LOD_DITHER_SALT);
        if (((uint64_t)cu << 32) <= u * (uint64_t)mm) continue;
        // what a cell hides seen from the side, of its part above the ground
        const int h = (int)std::floor(ground[(size_t)gl * nx + gi]);
        auto side = [&](int j, size_t vi) {
          const int inGround = std::clamp((h + 1 - (G.y0 + j) * s + unit - 1) >> V.ushift, 0, m - 1);
          return ((uint64_t)std::max(V.covered(vi, 0, inGround), V.covered(vi, 2, inGround)) << 32) > u * (uint64_t)((m - inGround) * m);
        };
        // the cell that holds most of what stands there. The one on the ground counts double: a crown that a
        // cell border cuts in two sits on its trunk rather than float a cell above the ground
        int bestJ = -1;
        uint32_t bestW = 0;
        for (int j = top + 1; j < ny; j++) {
          const size_t vi = V.cell(i, j, l);
          if (!V.material(vi) || G.cells[G.idx(gi, j, gl)]) continue;
          const uint32_t w = (uint32_t)V.weight[vi] * (j == top + 1 ? 2u : 1u);
          if (w > bestW) { bestW = w; bestJ = j; }
        }
        if (bestJ < 0) continue;
        if (side(bestJ, V.cell(i, bestJ, l))) keep.push_back({G.idx(gi, bestJ, gl), canopyCube(reg, V.material(V.cell(i, bestJ, l)), S.tMoss)});
        // and crowns of their own above or below it (a giant over the canopy): cells that hide as much by
        // themselves and are at least half as high as a cell
        for (int j = top + 1; j < ny; j++) {
          const size_t vi = V.cell(i, j, l);
          if (j == bestJ || !V.material(vi) || G.cells[G.idx(gi, j, gl)]) continue;
          if (((uint64_t)V.covered(vi, 1) << 32) > u * (uint64_t)mm && V.rowsHeld(vi, 0) * 2 >= m && side(j, vi))
            keep.push_back({G.idx(gi, j, gl), canopyCube(reg, V.material(vi), S.tMoss)});
        }
      }
    apply();
    return;
  }

  // (the cells that may be drawn as crossed cards: those of the trees that hold no ground or structure, before the
  // trees are put in)
  static thread_local std::vector<uint32_t> cardCells;
  cardCells.clear();
  if (G.withCards) outlineCardCells(V, G, ivec3(i0, 0, i0), 0, cardCells);

  // ---- cells that are tree or rock for the most part (they stand in air, not in the ground or the sea)
  for (int l = 0; l < n; l++)
    for (int i = 0; i < n; i++)
      for (int j = 0; j < ny; j++) {
        const size_t vi = V.cell(i, j, l);
        if (!V.most(vi) || !V.material(vi)) continue;
        const size_t g = G.idx(i0 + i, j, i0 + l);
        if (G.cells[g]) continue;
        G.cells[g] = V.material(vi);
        G.kind[g] = LC_GROWN;
      }

  // ---- outlines: thin and sparse things, column by column (the ground's rows in a cell: from the column's
  // averaged height)
  for (int l = 1; l < n - 1; l++)
    for (int i = 1; i < n - 1; i++) {
      const int h = (int)std::floor(ground[(size_t)(i0 + l) * nx + i0 + i]);
      outlineColumn(V, G, ivec3(i0, 0, i0), i, l, seed32 + LOD_DITHER_SALT, [&](int cy) { return h + 1 - (G.y0 + cy) * s; }, keep);
    }
  apply();
  if (G.withCards) outlineCards(V, G, ivec3(i0, 0, i0), cardCells);
}
