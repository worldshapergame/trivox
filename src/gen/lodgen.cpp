// Coarse voxels for distant terrain: the generator sampled at 2^level voxels per cell (see gen/coarse.h).
#include "gen/worldgen.h"
#include "gen/coarse.h"
#include "world/registry.h"
#include "core/util.h"
#include <cmath>
#include <algorithm>

// ------------------------------------------------------------------ feature votes
void CoarseVotes::init(Registry* r, int level, ivec3 vmin, ivec3 n) {
  reg = r;
  shift = level;
  s = 1 << level;
  bx = vmin.x; by = vmin.y; bz = vmin.z;
  nx = n.x; ny = n.y; nz = n.z;
  sx = nx << shift; sy = ny << shift; sz = nz << shift;
  size_t nc = (size_t)nx * ny * nz;
  weight.assign(nc, 0);
  cnt.assign(nc, 0);
  cand.assign(nc, 0);
  if (s <= 8) {
    cover.assign((size_t)nx * nz, 0);
    coverCand.assign((size_t)nx * nz, 0);
    coverCnt.assign((size_t)nx * nz, 0);
  } else {
    cover.clear();
    coverCand.clear();
    coverCnt.clear();
  }
}

void CoarseVotes::set(int x, int y, int z, uint32_t st, bool) {
  if (!st || !in(x, y, z)) return;
  if (st != lastS_) {
    auto it = map_.find(st);
    if (it == map_.end()) {
      const BlockState& b = reg->state(st);
      float vol = 0;
      for (int i = 0; i < b.n; i++) vol = std::max(vol, reg->model(b.l[i].model).volume);
      uint32_t w = (uint32_t)std::clamp((int)std::lround(vol * 4), 0, 4);
      it = map_.emplace(st, std::make_pair(coarseCube(*reg, st), w)).first;
    }
    lastS_ = st;
    lastC_ = it->second.first;
    lastW_ = it->second.second;
  }
  if (!lastW_) return;
  int lx = x - bx, ly = y - by, lz = z - bz;
  int cx = lx >> shift, cy = ly >> shift, cz = lz >> shift;
  size_t ci = cell(cx, cy, cz);
  weight[ci] += lastW_;
  // weighted majority vote: the candidate left standing is what most of the volume is, if anything is
  if (cand[ci] == lastC_) cnt[ci] += lastW_;
  else if (cnt[ci] < lastW_) { cand[ci] = lastC_; cnt[ci] = lastW_ - cnt[ci]; }
  else cnt[ci] -= lastW_;
  if (!cover.empty() && lastW_ >= 2) {
    size_t col = (size_t)cz * nx + cx;
    cover[col] |= 1ull << (((lz & (s - 1)) << shift) | (lx & (s - 1)));
    if (coverCand[col] == lastC_) coverCnt[col]++;
    else if (coverCnt[col] == 0) { coverCand[col] = lastC_; coverCnt[col] = 1; }
    else coverCnt[col]--;
  }
}

uint32_t coarseCube(Registry& reg, uint32_t st) {
  if (!st) return 0;
  const BlockState& b = reg.state(st);
  const Layer& L = b.l[0];
  if (b.n == 1 && L.model == (uint16_t)reg.modelFull && L.rot == 0 && L.xf == 0) return st;
  return reg.mixed(reg.modelFull, L.texA, L.texB, L.mix, L.p, 0);
}

uint32_t canopyCube(Registry& reg, uint32_t st, int patternTex) {
  st = coarseCube(reg, st);
  const BlockState& b = reg.state(st);
  if (b.alpha[0] == AlphaMode::Opaque || patternTex < 0) return st;
  // the leaves' colour with an opaque pattern's light and dark: a canopy seen from far, no holes through the ground
  const uint8_t p[4] = {128, 255, 128, 0};
  return reg.mixed(reg.modelFull, b.l[0].texA, patternTex, MIX_LUMA, p, 0);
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

void WorldGen::generateCoarse(int level, int tx, int tz, CoarseGrid& G) const {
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
  const uint32_t seed32 = (uint32_t)p_.seed;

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

  // ---- heights that hold anything: from below the lowest ground to above the highest trees
  const float ohAmp = p_.overhangs > 0 ? p_.overhangs * 11 * VPM * 1.75f : 0;
  const bool useOver = ohAmp > 0 && level <= 3;
  const bool features = level <= LOD_MAX_FEATURE_LEVEL && anyFeatures();
  float lo = std::min(minH, (float)seaY_) - ohAmp - 2.0f * s;
  float hi = std::max(maxH + ohAmp, (float)seaY_ + 1) + (features ? 70.0f : 0.0f) + 2.0f * s;
  G.y0 = floordiv((int)std::floor(lo), s);
  G.ny = floordiv((int)std::ceil(hi), s) - G.y0 + 1;
  const int ny = G.ny;
  G.below = S.stone;
  G.cells.assign((size_t)nx * ny * nz, 0);
  G.waterY.assign((size_t)nx * nz, -1);
  G.waterFrac.assign((size_t)nx * nz, 0);

  // ---- solid where most of the cell is ground (density at its centre), sea where any of it is below sea level and
  // the ground there is under the sea (land a little above the sea stays land in cells much taller than that)
  constexpr uint32_t SOLID = 0xffffffffu, WATER = 0xfffffffeu;
  for (int l = 0; l < nz; l++)
    for (int i = 0; i < nx; i++) {
      const Col& C = cols[(size_t)l * nx + i];
      const double x = X0 + i * s + s * 0.5, z = Z0 + l * s + s * 0.5;
      const double amp = p_.overhangs * 11.0 * VPM * (0.25 + C.c.mountain * 1.5);
      for (int j = 0; j < ny; j++) {
        const int yb = (G.y0 + j) * s;
        const float yc = yb + s * 0.5f;
        float d = C.h - yc;
        if (useOver && d > -ohAmp - s && d < ohAmp + s) d += (float)(nOver.n3(x / (VPM * 26.0), yc / (VPM * 16.0), z / (VPM * 26.0)) * amp);
        uint32_t v = 0;
        if (d > 0) v = SOLID;
        else if (yb <= seaY_ && C.h < seaY_ + 1) v = WATER;
        G.cells[G.idx(i, j, l)] = v;
      }
    }

  // ---- materials: surface, the layer under it, and deeper ground where it can be seen (a face toward air or
  // water, or near enough to the surface to show at the seam to finer terrain)
  std::vector<uint8_t> solid(G.cells.size());
  for (size_t k = 0; k < solid.size(); k++) solid[k] = G.cells[k] == SOLID;
  auto solidAt = [&](int i, int j, int l) {
    if (j < 0) return true;
    if (j >= ny || i < 0 || l < 0 || i >= nx || l >= nz) return true;  // beside the grid: no face to show
    return solid[G.idx(i, j, l)] != 0;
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

  // ---- trees, boulders and logs: the generator's own feature code, counted per cell
  std::vector<uint8_t> hasFeature((size_t)nx * nz, 0);
  if (features) {
    static thread_local CoarseVotes V;
    // the tile and one column around it (the rest of the padding only shades)
    const int i0 = P - 1, n = N + 2;
    V.init(&reg, level, ivec3(X0 + i0 * s, G.y0 * s, Z0 + i0 * s), ivec3(n, ny, n));
    coarseFeatures(V);
    const uint32_t half = 2u * (uint32_t)(s * s * s);  // half the cell's volume in quarter voxels
    for (int l = 0; l < n; l++)
      for (int i = 0; i < n; i++) {
        bool any = false;
        for (int j = 0; j < ny; j++) {
          size_t vi = V.cell(i, j, l);
          if (V.weight[vi] <= half || !V.cand[vi]) continue;
          uint32_t& c = G.cells[G.idx(i0 + i, j, l)];
          if (c != 0) continue;  // trees stand in air, not in the ground or the sea
          c = V.cand[vi];
          any = true;
        }
        hasFeature[(size_t)(l + i0) * nx + i + i0] = any;
        // too small to keep their shape: what most of the column shows from above is the crowns
        if (!any && !V.cover.empty() && V.coverCand[(size_t)l * n + i]) {
          int covered = __builtin_popcountll(V.cover[(size_t)l * n + i]);
          if (covered * 2 > s * s)
            for (int j = ny - 1; j >= 0; j--) {
              uint32_t& c = G.cells[G.idx(i0 + i, j, l)];
              if (!c) continue;
              if (c != S.water && c != S.ice) c = canopyCube(reg, V.coverCand[(size_t)l * n + i], S.tMoss);
              break;
            }
        }
      }
  } else if (p_.trees > 0) {
    // cells larger than a tree: the share of the ground the crowns cover, cell by cell
    for (int l = 0; l < nz; l++)
      for (int i = 0; i < nx; i++) {
        const Col& C = cols[(size_t)l * nx + i];
        float cov = canopyCover(C.c.biome);
        if (cov <= 0) continue;
        cov = 1.0f - std::pow(1.0f - cov, p_.trees);
        if ((hash3i(G.x0 + i, level, G.z0 + l, seed32 + 4711) >> 8) * (1.0f / 16777216.0f) >= cov) continue;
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
        for (int j = ny - 1; j >= 0; j--) {
          uint32_t& c = G.cells[G.idx(i, j, l)];
          if (!c) continue;
          if (c != S.water && c != S.ice) c = canopyCube(reg, reg.simple(S.mFull, tex), S.tMoss);
          break;
        }
      }
  }
}
