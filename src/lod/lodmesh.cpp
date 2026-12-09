#include "lod/lodmesh.h"
#include "world/registry.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace {
const int kU[6] = {2, 2, 0, 0, 0, 0};
const int kV[6] = {1, 1, 2, 2, 1, 1};
constexpr int N = LOD_N, H = LOD_N / 2;

// A cell of leaves is drawn as a closed block, lit as its cell sees the sun and the sky. The crown it stands for is a
// rough skin of leaf blocks, cut out, with holes and gaps that show leaves deeper in: much of what shows of it lies
// in the crown's own shade, and sees less of the sky than the block's face. So a face of leaves takes a share of the
// sun's light and of the sky's (lodShareCode): its leaves' share (kLeaf...) where they cover the face, what shows
// through their holes (kThrough...) elsewhere. Set by far pictures of a forest and of a village, path traced with
// real trees and drawn as distant terrain: with these, the crowns' far colour is within 1-5% of the real one in both
// (and every kind of leaves takes about half of the sun and 55% of the sky).
constexpr float kLeafSun = 0.567f, kLeafSky = 0.59f, kThroughSun = 0.05f, kThroughSky = 0.3f;
// Crossed cards of leaves (meshLodTile) take the light in full: their holes are cut out, and each card is lit from
// inside its own cell (lightLodTile), so the crown's shade shows as it is: in the cards deeper in, and in what shows
// through. With the shares of a block's face, a forest of cards was 28% darker than the real one; in full it is within
// 0-8% (a taiga from near, against the same view in real voxels).

// How distant terrain draws a block state: looked up once per tile and state
struct FarState {
  uint32_t st = 0xffffffffu;
  uint8_t pass = LOD_FLAT;
  uint8_t alpha = 0;       // (AlphaMode of its layer 0)
  bool full = false;       // a whole opaque block
  bool slope = false;      // a top cover that goes on down the side of a step (grass on a slope)
  uint16_t texA = 0, coverTex = 0;
  uint32_t mat = 0;
  // per kind of face (top, side, underside): its colour rounded down (see lodPackColor), and how far each channel
  // is from the next step, in sixteenths (red << 8 | green << 4 | blue); its shade (see LodFace)
  uint16_t lo[3] = {0, 0, 0}, up[3] = {0, 0, 0};
  uint8_t shade[3] = {0, 0, 0};
  uint16_t gloss[3] = {3, 3, 3};  // how it reflects and what it takes of the sun and the sky (see lodGloss)
  vec3 lin[3] = {vec3(0, 0, 0), vec3(0, 0, 0), vec3(0, 0, 0)};  // its colour (linear), as stored
  float leafLight[3] = {1, 1, 1};  // leaves: about what they take of the light (the mean of the two shares)
  uint16_t cardGloss[3] = {3, 3, 3};  // ...as a crossed card (see kLeafSun)
};
void farState(const Registry& reg, uint32_t st, bool shaded, FarState& S) {
  const BlockState& bs = reg.state(st);
  S = FarState();
  S.st = st;
  S.alpha = (uint8_t)bs.alpha[0];
  S.pass = S.alpha == 2 ? LOD_CLEAR : (bs.flags & SF_EMISSIVE) ? LOD_MATERIAL : LOD_FLAT;
  S.full = (bs.flags & SF_FULL_OPAQUE) != 0;
  S.slope = bs.slope;
  S.texA = bs.l[0].texA;
  S.coverTex = bs.l[0].texB;
  S.mat = bs.mat[0];
  if (S.pass != LOD_FLAT || bs.n == 0) return;
  const Material& M = reg.material(bs.mat[0]);
  for (int k = 0; k < 3; k++) {
    // the colour in the sun; out of it the face is darker by its shade (with surface depth on)
    vec3 c = shaded ? M.sunlit[k] : M.face[k];
    if (shaded) {
      const float ls = c.x * 0.3f + c.y * 0.59f + c.z * 0.11f, la = M.shaded[k].x * 0.3f + M.shaded[k].y * 0.59f + M.shaded[k].z * 0.11f;
      if (ls > 1e-5f) S.shade[k] = (uint8_t)std::clamp((int)std::lround((1.0f - la / ls) * 50.0f), 0, 15);
    }
    S.gloss[k] = (uint16_t)lodGloss(M.a2[k], M.metal[k]);
    // leaves: cut out, or a canopy of them seen from far (an opaque block of their texture: canopyCube)
    float cv = -1;
    if (S.alpha == 1) cv = M.cover[k];
    else if ((int)S.texA < reg.textureCount() && reg.tex(S.texA).alpha == AlphaMode::Cutout) cv = reg.tex(S.texA).faceCover[k];
    S.cardGloss[k] = S.gloss[k];  // (in full: see kLeafSun)
    if (cv >= 0) {
      const float sun = cv * kLeafSun + (1.0f - cv) * kThroughSun, sky = cv * kLeafSky + (1.0f - cv) * kThroughSky;
      S.gloss[k] |= (uint16_t)((lodShareCode(sun) << 4) | (lodShareCode(sky) << 8));
      S.leafLight[k] = 0.5f * (sun + sky);
    }
    S.lin[k] = c;
    const float g[3] = {std::sqrt(std::clamp(c.x, 0.0f, 1.0f)) * 31.0f, std::sqrt(std::clamp(c.y, 0.0f, 1.0f)) * 63.0f,
                        std::sqrt(std::clamp(c.z, 0.0f, 1.0f)) * 31.0f};
    const int top[3] = {31, 63, 31};
    uint32_t lo = 0, up = 0;
    for (int ch = 0; ch < 3; ch++) {
      const int q = std::min((int)g[ch], top[ch]);
      const int fr = q >= top[ch] ? 0 : std::min(15, (int)((g[ch] - (float)q) * 16.0f));
      lo = (lo << (ch == 1 ? 6 : 5)) | (uint32_t)q;
      up = (up << 4) | (uint32_t)fr;
    }
    S.lo[k] = (uint16_t)lo;
    S.up[k] = (uint16_t)up;
  }
}
// the numbers a cell's colour is rounded by: 12 bits, 4 for each channel (the same for a cell wherever it is meshed)
inline uint32_t cellDither(int x, int y, int z) {
  uint32_t h = (uint32_t)x * 0x9e3779b1u ^ (uint32_t)y * 0x85ebca77u ^ (uint32_t)z * 0xc2b2ae3du;
  h ^= h >> 15;
  h *= 0x2c1b3c6du;
  return h >> 16;
}
inline uint16_t farColor(const FarState& S, int kind, uint32_t h) {
  const uint32_t up = S.up[kind];
  return (uint16_t)(S.lo[kind] + ((uint32_t)(((up >> 8) & 15u) > (h & 15u)) << 11) + ((uint32_t)(((up >> 4) & 15u) > ((h >> 4) & 15u)) << 5) +
                    (uint32_t)((up & 15u) > ((h >> 8) & 15u)));
}
// ...and of any colour (linear), rounded in the same way
inline uint16_t ditherColor(vec3 c, uint32_t h) {
  const float g[3] = {std::sqrt(std::clamp(c.x, 0.0f, 1.0f)) * 31.0f, std::sqrt(std::clamp(c.y, 0.0f, 1.0f)) * 63.0f,
                      std::sqrt(std::clamp(c.z, 0.0f, 1.0f)) * 31.0f};
  const int top[3] = {31, 63, 31};
  uint32_t out = 0;
  for (int ch = 0; ch < 3; ch++) {
    const int q = std::min((int)g[ch], top[ch]);
    const int fr = q >= top[ch] ? 0 : std::min(15, (int)((g[ch] - (float)q) * 16.0f));
    out = (out << (ch == 1 ? 6 : 5)) | (uint32_t)(q + (fr > (int)((h >> (4 * ch)) & 15u) ? 1 : 0));
  }
  return (uint16_t)out;
}
// in the mask of faces: a flat face of any state, by how it reflects (kFlat - its gloss); else the face's state
constexpr uint32_t kFlat = 0xffffffffu, kFlatMin = kFlat - 4095u;
}  // namespace

void LodOcc::build(const Registry& reg, const CoarseGrid& g) {
  nx = g.nx; ny = g.ny; nz = g.nz; y0 = g.y0;
  size_t n = (size_t)nx * ny * nz;
  bits.assign((n + 63) / 64, 0);
  uint32_t lastS = 0xffffffffu;
  bool lastB = false;
  for (size_t i = 0; i < n; i++) {
    uint32_t s = g.cells[i];
    if (!s) continue;
    if (s != lastS) {
      const BlockState& b = reg.state(s);
      lastS = s;
      lastB = (b.flags & SF_SOLID_LIGHT) && !(b.flags & SF_LIQUID);
    }
    // (ground to half a cell's height counts as open: its top is lit from inside the cell, and the shadow of half a
    // cell is less than the cells can tell)
    if (lastB && !g.isHalf(i)) bits[i >> 6] |= 1ull << (i & 63);
  }
}

void meshLodTile(const Registry& reg, const CoarseGrid& g, int ty, LodMesh& out, bool shaded, bool cards) {
  for (auto& q : out.quads) q.clear();
  out.faces.clear();
  out.light.clear();
  out.color.clear();
  out.cardTexels = 0;
  out.level = g.level;
  out.tile = ivec3(g.tx, ty, g.tz);
  const int P = LOD_PAD, yoff = ty * N - g.y0;  // grid y of tile cell 0
  // tile cells with one around them
  static thread_local std::vector<uint32_t> cells;
  static thread_local std::vector<uint8_t> frac, depth, full, solid, half;
  // (the states of a tile are few: a table by their low bits finds nearly all of them at once)
  static thread_local std::vector<FarState> farTab;
  farTab.assign(1024, FarState());
  FarState* farLast = &farTab[0];
  auto far = [&](uint32_t st) -> const FarState& {
    if (farLast->st == st) return *farLast;
    farLast = &farTab[st & 1023u];
    if (farLast->st != st) farState(reg, st, shaded, *farLast);
    return *farLast;
  };
  const int E = N + 2;
  auto ci = [&](int x, int y, int z) { return ((size_t)(y + 1) * E + (z + 1)) * E + (x + 1); };
  // Crossed cards (CoarseGrid::cards): those of the tile's cells, and which cells of the tile and the cells around it
  // have them (a block kept there is not drawn, and hides nothing)
  static thread_local std::vector<const CoarseCard*> tileCards;
  static thread_local std::vector<uint8_t> cardAt;
  tileCards.clear();
  bool cardsAround = false;
  if (cards && !g.cards.empty()) {
    cardAt.assign((size_t)E * E * E, 0);
    const size_t layer = (size_t)g.nx * g.nz;
    const int ylo = std::max(0, yoff - 1), yhi = std::min(g.ny, yoff + N + 1);
    auto it = std::lower_bound(g.cards.begin(), g.cards.end(), (uint32_t)((size_t)ylo * layer),
                               [](const CoarseCard& c, uint32_t v) { return c.gi < v; });
    for (; it != g.cards.end() && (size_t)it->gi < (size_t)yhi * layer; ++it) {
      const int gy = (int)(it->gi / layer), gz = (int)((it->gi % layer) / (size_t)g.nx), gx = (int)(it->gi % (size_t)g.nx);
      const int x = gx - P, y = gy - yoff, z = gz - P;
      if (x < -1 || z < -1 || x > N || z > N) continue;
      if (far(it->st).pass != LOD_FLAT) continue;  // (what glows stays a block)
      cardAt[ci(x, y, z)] = 1;
      cardsAround = true;
      if (x >= 0 && z >= 0 && y >= 0 && x < N && z < N && y < N) tileCards.push_back(&*it);
    }
  }
  cells.assign((size_t)E * E * E, 0);
  frac.assign((size_t)E * E * E, 0);
  half.assign((size_t)E * E * E, 0);  // ground whose top lies half a cell up (CoarseGrid::isHalf)
  const bool halves = !g.half.empty();
  bool any = false;
  // Per layer of cells (index y + 1): whether all of it is air, and whether all of it is whole opaque blocks. The
  // land is a thin sheet in a tile: most layers are one or the other and show nothing, and the sweeps below pass
  // over them.
  bool layerEmpty[E], layerFull[E];
  for (int y = -1; y <= N; y++) {
    bool empty = true;
    for (int z = -1; z <= N; z++)
      for (int x = -1; x <= N; x++) {
        uint32_t s = g.at(x + P, y + yoff, z + P);
        if (s && cardsAround && cardAt[ci(x, y, z)]) {
          const uint8_t k = g.kind[g.idx(x + P, y + yoff, z + P)];
          if (k == LC_THIN || k == LC_GROWN) s = 0;  // (water a card stands in stays)
        }
        cells[ci(x, y, z)] = s;
        if (!s) continue;
        empty = false;
        if (halves && y + yoff >= 0 && y + yoff < g.ny && g.isHalf(g.idx(x + P, y + yoff, z + P))) half[ci(x, y, z)] = 1;
        if (x >= 0 && y >= 0 && z >= 0 && x < N && y < N && z < N) any = true;
      }
    layerEmpty[y + 1] = empty;
  }
  if (!any && tileCards.empty()) return;
  for (int z = -1; z <= N; z++)
    for (int x = -1; x <= N; x++) {
      int wy = g.waterY[(size_t)(z + P) * g.nx + (x + P)];
      if (wy >= 0 && wy - yoff >= -1 && wy - yoff <= N) frac[ci(x, wy - yoff, z)] = g.waterFrac[(size_t)(z + P) * g.nx + (x + P)];
    }
  // full opaque cells (not ground that fills only the lower half of its cell) and those drawn flat (closed blocks of
  // one colour a side: they hide what is behind them), and for ground cells how many cells of ground lie above them
  // (0 = the surface)
  full.assign(cells.size(), 0);
  solid.assign(cells.size(), 0);
  uint32_t lastS = 0xffffffffu;
  bool lastF = false, lastFlat = false;
  for (int y = 0; y < E; y++) {
    bool allFull = !layerEmpty[y];
    const size_t i0 = (size_t)y * E * E;
    for (size_t i = i0; i < i0 + (size_t)E * E; i++) {
      uint32_t s = cells[i];
      if (!s) { allFull = false; continue; }
      if (s != lastS) {
        lastS = s;
        const FarState& S = far(s);
        lastF = S.full;
        lastFlat = S.pass == LOD_FLAT;
      }
      full[i] = lastF && !half[i];
      solid[i] = lastFlat;
      allFull = allFull && full[i];
    }
    layerFull[y] = allFull;
  }
  depth.assign((size_t)N * N * N, 255);
  uint8_t minDepth[N];  // per layer: the least depth of its ground (255: none inside the grid)
  std::fill(minDepth, minDepth + N, (uint8_t)255);
  static thread_local std::vector<int> topOf;  // per column (z * N + x): grid y of its highest whole block (-1: none)
  topOf.assign((size_t)N * N, -1);
  lastS = 0xffffffffu;
  for (int z = 0; z < N; z++)
    for (int x = 0; x < N; x++) {
      int d = -1;  // -1: the cell above is open (above the grid is air)
      for (int gy = g.ny - 1; gy >= std::max(0, yoff); gy--) {
        uint32_t s = g.cells[g.idx(x + P, gy, z + P)];
        if (s != lastS) { lastS = s; lastF = s && (reg.state(s).flags & SF_FULL_OPAQUE); }
        const bool solid = lastF;
        if (solid && topOf[(size_t)z * N + x] < 0) topOf[(size_t)z * N + x] = gy;
        d = solid ? (d < 0 ? 0 : std::min(d + 1, 254)) : -1;
        int y = gy - yoff;
        if (y < N && solid) {
          depth[((size_t)y * N + z) * N + x] = (uint8_t)d;
          minDepth[y] = std::min(minDepth[y], (uint8_t)d);
        }
      }
    }
  // A layer shows nothing when it is all air, or when it and the layers above and below it are all whole blocks
  // deeper than a seam to finer terrain shows (see the seam planes below): no face of such a layer is drawn
  bool live[N];
  for (int y = 0; y < N; y++)
    live[y] = !(layerEmpty[y + 1] || (layerFull[y] && layerFull[y + 1] && layerFull[y + 2] && minDepth[y] > 2));
  // Forests of trees much smaller than a cell (CoarseGrid::canopy): the top and the sides of a column's highest cell
  // take the colour of the crowns in the share they cover, darkened as leaves are by the light they miss (farState).
  // Not where the highest cell is under water or ice.
  static thread_local std::vector<uint8_t> canA;
  static thread_local std::vector<vec3> canLin;  // per column: the crowns' colour from above and from the side
  const bool canopies = !g.canopy.empty();
  if (canopies) {
    canA.assign((size_t)N * N, 0);
    canLin.resize((size_t)N * N * 2);
    for (int z = 0; z < N; z++)
      for (int x = 0; x < N; x++) {
        const size_t col = (size_t)(z + P) * g.nx + (x + P), k = (size_t)z * N + x;
        const int top = topOf[k] - yoff;
        if (!g.canopy[col] || topOf[k] < 0 || top >= N || cells[ci(x, top + 1, z)] != 0) continue;
        const FarState& C = far(g.canopySt[col]);
        if (C.pass != LOD_FLAT) continue;
        canA[k] = g.canopy[col];
        canLin[2 * k] = C.lin[0] * C.leafLight[0];
        canLin[2 * k + 1] = C.lin[1] * C.leafLight[1];
      }
  }

  // The faces of a slice, by cell: what merges with what (0: no face), with the part of the cell's side that shows
  // (mfrac) and whether it is a seam's (mseam). A second set holds the upper half of a side whose lower half is a
  // seam's (see below): the two do not merge.
  static thread_local std::vector<uint32_t> mask, mask2;
  static thread_local std::vector<uint8_t> mfrac, mseam, mfrac2, mseam2;
  static thread_local std::vector<uint16_t> mcol, mcol2;  // flat faces: their colour
  static thread_local std::vector<uint8_t> mshade, mshade2;  // ...and their shade
  mask.assign((size_t)N * N, 0);
  mfrac.assign((size_t)N * N, 0);
  mseam.assign((size_t)N * N, 0);
  mcol.assign((size_t)N * N, 0);
  mshade.assign((size_t)N * N, 0);
  mask2.assign((size_t)N * N, 0);
  mfrac2.assign((size_t)N * N, 0);
  mseam2.assign((size_t)N * N, 0);
  mcol2.assign((size_t)N * N, 0);
  mshade2.assign((size_t)N * N, 0);
  const ivec3 cell0(g.tx * N, ty * N, g.tz * N);  // the tile's first cell, in cells of its level
  ivec3 bmin(N, N, N), bmax(0, 0, 0);
  uint32_t lightCount = 0;
  static thread_local std::vector<uint8_t> keys[LOD_PASSES];    // the group of each quad (see lodGroup)
  static thread_local std::vector<uint8_t> layerOf[LOD_PASSES];  // ...and the layer it lies in along its normal
  for (auto& k : keys) k.clear();
  for (auto& k : layerOf) k.clear();
  for (int f = 0; f < 6; f++) {
    const int n = f >> 1;
    const bool pos = (f & 1) == 0;
    const int U = kU[f], V = kV[f];
    const ivec3 d = DIRS[f];
    // (for the faces to the sides v runs along y: the layers that show nothing are left out, and their part of the
    // mask stays empty as it was made)
    const bool vIsY = V == 1;
    for (int sl = 0; sl < N; sl++) {
      if (n == 1 && !live[sl]) continue;
      const int plane = sl + (pos ? 1 : 0);
      const bool seamPlane = (plane % H) == 0;  // octant or tile boundary: finer terrain may be drawn across it
      bool anyFace = false, anyFace2 = false;
      for (int v = 0; v < N; v++) {
        if (vIsY && !live[v]) continue;
        for (int u = 0; u < N; u++) {
          int c[3];
          c[n] = sl; c[U] = u; c[V] = v;
          size_t i = ci(c[0], c[1], c[2]);
          uint32_t st = cells[i];
          uint32_t val = 0;
          uint8_t fr = 0, seam = 0;
          const size_t mi = (size_t)v * N + u;
          if (st) {
            size_t ni = ci(c[0] + d.x, c[1] + d.y, c[2] + d.z);
            if (full[i] && full[ni] && !seamPlane) { mask[mi] = 0; mfrac[mi] = 0; mseam[mi] = 0; continue; }  // inside ground
            const FarState& S = far(st);
            uint32_t nb = cells[ni];
            const int alpha = (int)S.alpha;
            const bool flat = S.pass == LOD_FLAT, clear = S.pass == LOD_CLEAR;
            // ground to half its height: this cell (hA: only the lower half of its sides is there, and its top lies
            // half a cell down) or the one the face looks at (hN: it covers the lower half of this side only)
            const bool hA = half[i] != 0, hN = half[ni] != 0;
            // A flat face is hidden by any block drawn flat: leaves too, which are closed there. (Not across a seam:
            // what is drawn on its other side may be another level's, with other leaves.)
            bool hidden = flat && !seamPlane ? solid[ni] || hiddenBy(reg, nb, f, S.texA, alpha)
                                             : (nb == st && alpha != 0) || hiddenBy(reg, nb, f, S.texA, alpha);
            if (clear && f == 2 && frac[i]) { hidden = nb != 0 && full[ni]; fr = frac[i]; }  // a water / ice surface
            // water against ice and the like: in cells this big such a wall would stand for no more than a
            // voxel or two of real ice, and through the water it would show as a dark line
            else if (!hidden && alpha == 2 && nb && (int)reg.state(nb).alpha[0] == 2) hidden = true;
            // a seam to finer terrain: the finer ground across it may be lower, so what is hidden of this side of
            // the ground shows near the surface (inside solid ground otherwise, where nothing sees it)
            uint8_t seamV = 0;
            if (hidden && seamPlane && (full[i] || hA) && (full[ni] || hN)) {
              uint8_t dp = depth[((size_t)c[1] * N + c[2]) * N + c[0]];
              if (dp <= 2) seamV = (uint8_t)(1 + dp);
            }
            // the sides of the sea's top cells: the water fills only the bottom of such a cell (its sides are cut at
            // the sea's surface when drawn, else they stand as walls up to the top of a cell much taller than that)
            if (!hidden && clear && frac[i] && f != 2 && f != 3) fr = frac[i];
            // What shows of the face, in its lower and its upper half: 0 nothing, 1 the face, 2 a seam's. The two
            // differ only on the sides of flat cells where ground stands to half a cell's height.
            int partL = hidden ? (seamV ? 2 : 0) : 1, partU = partL;
            if (flat && n != 1 && (hA || hN)) partU = hA ? 0 : hidden && !hN ? partL : 1;
            if (flat && f == 2 && hA) fr = 4;  // its top
            // The colour of the block's top, side or underside. The side of a step in a slope has the colour of the
            // top where the block is a top cover (grass) and the same cover lies in front of it at the foot of the
            // step: in the world the cover goes on down such a step, and a slope is green all over.
            auto faceKind = [&](uint8_t sm, bool towardHalf) -> int {
              const int kind = f == 2 ? 0 : f == 3 ? 2 : 1;
              if (kind != 1 || !S.slope) return kind;
              if (sm) return sm == 1 ? 0 : 1;  // (the step to finer ground across a seam: less than a cell)
              const size_t above = ci(c[0], c[1] + 1, c[2]);
              if (solid[above] || full[above]) return 1;
              // (the foot of the step: beside the cell where the ground there is half a cell high, else one lower)
              const uint32_t low = towardHalf ? nb : cells[ci(c[0] + d.x, c[1] - 1, c[2] + d.z)];
              if (low == st) return 0;
              if (low) {
                const BlockState& lb = reg.state(low);
                if (lb.slope && lb.l[0].texB == S.coverTex) return 0;
              }
              return 1;
            };
            const uint32_t h3 = flat ? cellDither(cell0.x + c[0], cell0.y + c[1], cell0.z + c[2]) : 0u;
            auto color = [&](int kind) -> uint16_t {
              if (canopies && f != 3) {
                const size_t k = (size_t)c[2] * N + c[0];
                if (canA[k] && c[1] == topOf[k] - yoff) {
                  const float a = (float)canA[k] * (1.0f / 255.0f);
                  return ditherColor(S.lin[kind] * (1.0f - a) + canLin[2 * k + (f == 2 ? 0 : 1)] * a, h3);
                }
              }
              return farColor(S, kind, h3);
            };
            if (partL == partU) {
              if (partL) {
                val = st;
                seam = partL == 2 ? seamV : 0;
                anyFace = true;
                if (flat) {
                  const int kind = faceKind(seam, false);
                  mcol[mi] = color(kind);
                  mshade[mi] = S.shade[kind];
                  val = kFlat - S.gloss[kind];
                }
              }
            } else {
              // halves that differ: the lower one (2 in mfrac) or the upper one (6) alone; or, on a seam plane, the
              // seam's lower half and over it the half that shows (in the second set)
              if (partL) {
                const uint8_t sm = partL == 2 ? seamV : 0;
                const int kind = faceKind(sm, false);
                mcol[mi] = color(kind);
                mshade[mi] = S.shade[kind];
                val = kFlat - S.gloss[kind];
                fr = 2;
                seam = sm;
                anyFace = true;
              }
              if (partU) {
                const uint8_t sm = partU == 2 ? seamV : 0;
                const int kind = faceKind(sm, hN);
                if (!partL) {
                  mcol[mi] = color(kind);
                  mshade[mi] = S.shade[kind];
                  val = kFlat - S.gloss[kind];
                  fr = 6;
                  seam = sm;
                  anyFace = true;
                } else {
                  mcol2[mi] = color(kind);
                  mshade2[mi] = S.shade[kind];
                  mask2[mi] = kFlat - S.gloss[kind];
                  mfrac2[mi] = 6;
                  mseam2[mi] = sm;
                  anyFace2 = true;
                }
              }
            }
          }
          mask[mi] = val;
          mfrac[mi] = fr;
          mseam[mi] = seam;
        }
      }
      // the faces of the slice as quads: greedy, never across an octant boundary (u, v = 32)
      auto emit = [&](std::vector<uint32_t>& em, std::vector<uint8_t>& ef, std::vector<uint8_t>& es, std::vector<uint16_t>& ec,
                      std::vector<uint8_t>& eh) {
        for (int v = 0; v < N; v++) {
          if (vIsY && !live[v]) continue;
          for (int u = 0; u < N;) {
            size_t mi = (size_t)v * N + u;
            uint32_t val = em[mi];
            if (!val) { u++; continue; }
            uint8_t fr = ef[mi], sm = es[mi];
            const bool flat = val >= kFlatMin;
            // (half a side: such faces lie side by side, not one over the other)
            const bool halfSide = flat && n != 1 && fr != 0;
            const int uEnd = u < H ? H : N, vEnd = v < H ? H : N;
            int w = 1;
            while (u + w < uEnd && em[mi + w] == val && ef[mi + w] == fr && (es[mi + w] != 0) == (sm != 0)) w++;
            int h = 1;
            for (bool ok = !halfSide; v + h < vEnd && ok;) {
              size_t row = (size_t)(v + h) * N + u;
              for (int k = 0; k < w; k++)
                if (em[row + k] != val || ef[row + k] != fr || (es[row + k] != 0) != (sm != 0)) { ok = false; break; }
              if (ok) h++;
            }
            int alpha = 0, pass = LOD_FLAT;
            uint32_t mat = 0;
            if (!flat) {
              const FarState& S = far(val);
              alpha = (int)S.alpha;
              pass = S.pass;
              mat = S.mat;
            }
            int o[3];
            o[n] = (sl + (pos ? 1 : 0)) * 8;
            if (fr && f == 2) o[n] = sl * 8 + fr;
            o[U] = u * 8;
            o[V] = v * 8 + (halfSide && fr == 6 ? 4 : 0);
            int cc[3];
            cc[n] = sl; cc[U] = u; cc[V] = v;
            uint32_t oct = (uint32_t)(cc[0] >= H) | ((uint32_t)(cc[1] >= H) << 1) | ((uint32_t)(cc[2] >= H) << 2);
            QuadInst q;
            q.a = (uint32_t)o[0] | ((uint32_t)o[1] << 10) | ((uint32_t)o[2] << 20);
            q.b = (uint32_t)(w * 8) | ((uint32_t)(halfSide ? 4 : h * 8) << 10) | ((uint32_t)f << 20) | (oct << 23) | (1u << 28);
            if (!flat)
              q.b |= ((fr && f == 2) ? 1u << 29 : 0u) |  // the sea's surface: drawn at its exact height (see kLodVS)
                     ((fr && f != 2 && f != 3) ? 1u << 31 : 0u);  // a side of the sea's top cell: cut at the surface
            q.c = flat ? kFlat - val : (mat & 0xffffffu) | ((uint32_t)alpha << 24);
            q.d = lightCount;
            out.quads[pass].push_back(q);
            keys[pass].push_back((uint8_t)lodGroup(f, sm != 0, (int)oct));
            layerOf[pass].push_back((uint8_t)sl);
            for (int hh = 0; hh < h; hh++)
              for (int k = 0; k < w; k++) {
                int c[3];
                c[n] = sl; c[U] = u + k; c[V] = v + hh;
                uint8_t s2 = es[(size_t)(v + hh) * N + u + k];
                const size_t at = (size_t)(v + hh) * N + u + k;
                out.faces.push_back(LodFace::pack(c[0], c[1], c[2], f, fr, s2 != 0, s2 ? s2 - 1 : 0, flat ? eh[at] : 0));
                out.color.push_back(flat ? ec[at] : (uint16_t)0);
                lightCount++;
              }
            for (int hh = 0; hh < h; hh++)
              for (int k = 0; k < w; k++) em[(size_t)(v + hh) * N + u + k] = 0;
            int lo[3], hi[3];
            lo[n] = sl; hi[n] = sl + 1;
            lo[U] = u; hi[U] = u + w;
            lo[V] = v; hi[V] = v + h;
            for (int a = 0; a < 3; a++) { bmin[a] = std::min(bmin[a], lo[a]); bmax[a] = std::max(bmax[a], hi[a]); }
            u += w;
          }
        }
      };
      if (anyFace) emit(mask, mfrac, mseam, mcol, mshade);
      if (anyFace2) emit(mask2, mfrac2, mseam2, mcol2, mshade2);
    }
  }
  // Boxes smaller than the cells (structures past the levels that build them into cells: CoarseGrid::boxes): their
  // tops and sides, flat, a quad for each eighth of the tile a face lies in. (Their bottoms stand on the ground.) A
  // quad has a face cell for each cell of its size from its corner, the last one in a row or column taking what is
  // left (see kLodFlatFS), lit at the middle of the part of the face it stands for.
  if (!g.boxes.empty()) {
    const int t0[3] = {P * 8, yoff * 8, P * 8}, E8 = N * 8, H8 = H * 8;  // (the tile's first eighth in the grid's)
    for (const CoarseBox& b : g.boxes) {
      int lo[3], hi[3];
      for (int a = 0; a < 3; a++) { lo[a] = b.lo[a] - t0[a]; hi[a] = b.hi[a] - t0[a]; }
      if (hi[0] <= 0 || lo[0] >= E8 || hi[1] <= 0 || lo[1] >= E8 || hi[2] <= 0 || lo[2] >= E8) continue;
      for (int f = 0; f < 6; f++) {
        if (f == 3) continue;
        const int n = f >> 1, U = kU[f], V = kV[f];
        const bool pos = (f & 1) == 0;
        const int plane = pos ? hi[n] : lo[n];
        if (pos ? (plane <= 0 || plane > E8) : (plane < 0 || plane >= E8)) continue;  // another tile's
        const int cn = pos ? (plane - 1) >> 3 : plane >> 3;  // the cells it lies on
        const FarState& S = far(f == 2 ? b.top : b.side);
        if (S.pass != LOD_FLAT) continue;
        const int kind = f == 2 ? 0 : 1;
        const int u0 = std::max(lo[U], 0), u1 = std::min(hi[U], E8), v0 = std::max(lo[V], 0), v1 = std::min(hi[V], E8);
        for (int ua = u0; ua < u1;) {
          const int ue = std::min(u1, ua < H8 ? H8 : E8);
          for (int va = v0; va < v1;) {
            const int ve = std::min(v1, va < H8 ? H8 : E8);
            const int w = ue - ua, h = ve - va;
            int o[3], cc[3];
            o[n] = plane; o[U] = ua; o[V] = va;
            cc[n] = cn; cc[U] = ua >> 3; cc[V] = va >> 3;
            const uint32_t oct = (uint32_t)(cc[0] >= H) | ((uint32_t)(cc[1] >= H) << 1) | ((uint32_t)(cc[2] >= H) << 2);
            QuadInst q;
            q.a = (uint32_t)o[0] | ((uint32_t)o[1] << 10) | ((uint32_t)o[2] << 20);
            q.b = (uint32_t)w | ((uint32_t)h << 10) | ((uint32_t)f << 20) | (oct << 23) | (1u << 28);
            q.c = S.gloss[kind];
            q.d = lightCount;
            out.quads[LOD_FLAT].push_back(q);
            keys[LOD_FLAT].push_back((uint8_t)lodGroup(f, false, (int)oct));
            layerOf[LOD_FLAT].push_back((uint8_t)cn);
            const int wc = std::max(1, w >> 3), hc = std::max(1, h >> 3);
            for (int j = 0; j < hc; j++)
              for (int i = 0; i < wc; i++) {
                const int mu = ua + (i * 8 + (i == wc - 1 ? w : i * 8 + 8)) / 2, mv = va + (j * 8 + (j == hc - 1 ? h : j * 8 + 8)) / 2;
                int p[3];
                p[n] = cn; p[U] = mu >> 3; p[V] = mv >> 3;
                // where it is lit: over the top; on a side, at the height of the middle of its part
                const int fr = f == 2 ? plane - cn * 8 : std::clamp(mv & 7, 1, 7);
                out.faces.push_back(LodFace::pack(p[0], p[1], p[2], f, fr, false, 0, S.shade[kind]));
                out.color.push_back(farColor(S, kind, cellDither(cell0.x + p[0], cell0.y + p[1], cell0.z + p[2])));
                lightCount++;
              }
            int bl[3], bh[3];
            bl[n] = cn; bh[n] = cn + 1;
            bl[U] = ua >> 3; bh[U] = (ue + 7) >> 3;
            bl[V] = va >> 3; bh[V] = (ve + 7) >> 3;
            for (int a = 0; a < 3; a++) { bmin[a] = std::min(bmin[a], bl[a]); bmax[a] = std::max(bmax[a], bh[a]); }
            va = ve;
          }
          ua = ue;
        }
      }
    }
  }
  // Crossed cards: per axis, slice by slice, the cards of the slice's card cells as greedy quads (cards that reflect
  // alike merge, never across an octant), lying through the cells' middle. Two light texels for each cell of a quad:
  // the side across the axis (+), with the cell's colour; the other side (-), with the card's cut-out.
  if (!tileCards.empty()) {
    static thread_local std::vector<uint16_t> ckey;    // per (v, u) of a slice: 1 + how the card reflects (0: none)
    static thread_local std::vector<uint32_t> cwhich;  // ...and which card it is (tileCards)
    static thread_local std::vector<uint32_t> bySlice;  // the cards in order of their slice along the axis
    static thread_local std::vector<uint32_t> sliceStart;
    ckey.assign((size_t)N * N, 0);
    cwhich.assign((size_t)N * N, 0);
    const size_t layer = (size_t)g.nx * g.nz;
    auto cellOf = [&](const CoarseCard& k, int c[3]) {
      c[1] = (int)(k.gi / layer) - yoff;
      c[2] = (int)((k.gi % layer) / (size_t)g.nx) - P;
      c[0] = (int)(k.gi % (size_t)g.nx) - P;
    };
    for (int n = 0; n < 3; n++) {
      const int f = n * 2, U = kU[f], V = kV[f];
      const int kind = n == 1 ? 0 : 1, kindBack = n == 1 ? 2 : 1;  // the + side's colour: the top or a side
      sliceStart.assign((size_t)N + 1, 0);
      for (const CoarseCard* k : tileCards) {
        int c[3];
        cellOf(*k, c);
        if ((k->masks >> (16 * n)) & 0xffffu) sliceStart[(size_t)c[n] + 1]++;
      }
      for (int sl = 0; sl < N; sl++) sliceStart[(size_t)sl + 1] += sliceStart[(size_t)sl];
      bySlice.resize(sliceStart[N]);
      {
        std::vector<uint32_t> fill(sliceStart.begin(), sliceStart.end() - 1);
        for (uint32_t i = 0; i < (uint32_t)tileCards.size(); i++) {
          int c[3];
          cellOf(*tileCards[i], c);
          if ((tileCards[i]->masks >> (16 * n)) & 0xffffu) bySlice[fill[(size_t)c[n]]++] = i;
        }
      }
      for (int sl = 0; sl < N; sl++) {
        const uint32_t a = sliceStart[(size_t)sl], b = sliceStart[(size_t)sl + 1];
        if (a == b) continue;
        for (uint32_t j = a; j < b; j++) {
          const CoarseCard& k = *tileCards[bySlice[j]];
          int c[3];
          cellOf(k, c);
          const size_t mi = (size_t)c[V] * N + c[U];
          ckey[mi] = (uint16_t)(1 + far(k.st).cardGloss[kind]);
          cwhich[mi] = bySlice[j];
        }
        for (uint32_t j = a; j < b; j++) {
          int c0[3];
          cellOf(*tileCards[bySlice[j]], c0);
          const int u = c0[U], v = c0[V];
          const size_t mi = (size_t)v * N + u;
          const uint16_t key = ckey[mi];
          if (!key) continue;  // (taken by a quad already)
          // (the cards of a slice come row by row, as the grid's index orders them: a quad's first card is its corner)
          const int uEnd = u < H ? H : N, vEnd = v < H ? H : N;
          int w = 1;
          while (u + w < uEnd && ckey[mi + w] == key) w++;
          int h = 1;
          for (bool ok = true; v + h < vEnd && ok;) {
            const size_t row = (size_t)(v + h) * N + u;
            for (int q = 0; q < w; q++)
              if (ckey[row + q] != key) { ok = false; break; }
            if (ok) h++;
          }
          int o[3], cc[3];
          o[n] = sl * 8 + 4;
          o[U] = u * 8;
          o[V] = v * 8;
          cc[n] = sl; cc[U] = u; cc[V] = v;
          const uint32_t oct = (uint32_t)(cc[0] >= H) | ((uint32_t)(cc[1] >= H) << 1) | ((uint32_t)(cc[2] >= H) << 2);
          QuadInst q;
          q.a = (uint32_t)o[0] | ((uint32_t)o[1] << 10) | ((uint32_t)o[2] << 20);
          q.b = (uint32_t)(w * 8) | ((uint32_t)(h * 8) << 10) | ((uint32_t)f << 20) | (oct << 23) | (1u << 28);
          q.c = (uint32_t)(key - 1);
          q.d = lightCount;
          out.quads[LOD_CARD].push_back(q);
          keys[LOD_CARD].push_back((uint8_t)lodGroup(f, false, (int)oct));
          layerOf[LOD_CARD].push_back((uint8_t)sl);
          for (int hh = 0; hh < h; hh++)
            for (int q2 = 0; q2 < w; q2++) {
              const size_t at = (size_t)(v + hh) * N + u + q2;
              const CoarseCard& k = *tileCards[cwhich[at]];
              const FarState& S = far(k.st);
              int p3[3];
              p3[n] = sl; p3[U] = u + q2; p3[V] = v + hh;
              out.faces.push_back(LodFace::pack(p3[0], p3[1], p3[2], f, LodFace::kCard, false, 0, S.shade[kind]));
              out.color.push_back(farColor(S, kind, cellDither(cell0.x + p3[0], cell0.y + p3[1], cell0.z + p3[2])));
              out.faces.push_back(LodFace::pack(p3[0], p3[1], p3[2], f + 1, LodFace::kCard, false, 0, S.shade[kindBack]));
              out.color.push_back((uint16_t)((k.masks >> (16 * n)) & 0xffffu));
              lightCount += 2;
              out.cardTexels += 2;
              ckey[at] = 0;
            }
          int bl[3], bh[3];
          bl[n] = sl; bh[n] = sl + 1;
          bl[U] = u; bh[U] = u + w;
          bl[V] = v; bh[V] = v + h;
          for (int ax = 0; ax < 3; ax++) { bmin[ax] = std::min(bmin[ax], bl[ax]); bmax[ax] = std::max(bmax[ax], bh[ax]); }
        }
      }
    }
  }
  out.bmin = bmin;
  out.bmax = bmax;
  // each pass's quads in group order, and in a group by layer along their normal (stable: the light texels stay
  // where the quads point)
  static thread_local std::vector<QuadInst> sorted;
  static thread_local std::vector<uint32_t> bucket;
  constexpr size_t kBuckets = (size_t)LOD_GROUPS * 32;
  for (int p = 0; p < LOD_PASSES; p++) {
    const size_t nq = out.quads[p].size();
    bucket.assign(kBuckets + 1, 0u);
    for (size_t i = 0; i < nq; i++) bucket[(size_t)keys[p][i] * 32 + (layerOf[p][i] & 31u) + 1]++;
    for (size_t k = 0; k < kBuckets; k++) bucket[k + 1] += bucket[k];
    uint32_t* gs = out.groupStart[p];
    for (int g = 0; g <= LOD_GROUPS; g++) gs[g] = bucket[(size_t)g * 32];
    sorted.resize(nq);
    for (size_t i = 0; i < nq; i++) sorted[bucket[(size_t)keys[p][i] * 32 + (layerOf[p][i] & 31u)]++] = out.quads[p][i];
    out.quads[p].assign(sorted.begin(), sorted.end());
  }
  // where the layers of the faces up and down end in their groups (in the order the sort above gave them)
  for (int p = 0; p < 2; p++) {
    LodLayers& L = out.layers[p];
    L = LodLayers();
    uint16_t count[32][32] = {};
    bool any[32] = {};
    for (size_t i = 0; i < keys[p].size(); i++) {
      int t;
      if (!LodLayers::index(keys[p][i], t)) continue;
      count[t][layerOf[p][i] & (H - 1)]++;
      any[t] = true;
    }
    for (int t = 0; t < 32; t++) {
      if (!any[t]) continue;
      L.at[t] = (uint8_t)(L.ends.size() / 32);
      uint32_t sum = 0;
      for (int l = 0; l < 32; l++) {
        sum += count[t][l];
        L.ends.push_back((uint16_t)sum);
      }
    }
  }
}

// ------------------------------------------------------------------ light
namespace {
// the 13 fixed sky directions of the shadows mode (zenith + 3 rings)
const std::array<vec3, 13>& skyDirs() {
  static const std::array<vec3, 13> d = [] {
    std::array<vec3, 13> r;
    r[0] = vec3(0, 1, 0);
    const float elev[3] = {1.2f, 0.7f, 0.2f};
    for (int k = 0; k < 3; k++)
      for (int a = 0; a < 4; a++) {
        float az = (a + (k & 1) * 0.5f) * 1.5707963f;
        r[(size_t)(1 + k * 4 + a)] = vec3(std::cos(elev[k]) * std::cos(az), std::sin(elev[k]), std::cos(elev[k]) * std::sin(az));
      }
    return r;
  }();
  return d;
}

// true if the ray from p (grid cells) along d hits a light-stopping cell within len cells; leaving the grid sideways
// or upward escapes, downward hits the ground under it. fromInside: the cell p lies in stops nothing
bool traceOcc(const LodOcc& o, vec3 p, vec3 d, float len, bool fromInside = false) {
  int x = (int)std::floor(p.x), y = (int)std::floor(p.y), z = (int)std::floor(p.z);
  int sx = d.x > 0 ? 1 : -1, sy = d.y > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
  float tdx = d.x != 0 ? std::fabs(1.0f / d.x) : 1e30f, tdy = d.y != 0 ? std::fabs(1.0f / d.y) : 1e30f,
        tdz = d.z != 0 ? std::fabs(1.0f / d.z) : 1e30f;
  float tx = d.x != 0 ? ((d.x > 0 ? (x + 1 - p.x) : (p.x - x)) * tdx) : 1e30f;
  float ty = d.y != 0 ? ((d.y > 0 ? (y + 1 - p.y) : (p.y - y)) * tdy) : 1e30f;
  float tz = d.z != 0 ? ((d.z > 0 ? (z + 1 - p.z) : (p.z - z)) * tdz) : 1e30f;
  float t = 0;
  for (bool first = true; t <= len; first = false) {
    if (y < 0) return true;
    if (y >= o.ny || x < 0 || z < 0 || x >= o.nx || z >= o.nz) return false;
    if (o.at(x, y, z) && !(first && fromInside)) return true;
    if (tx < ty && tx < tz) { t = tx; tx += tdx; x += sx; }
    else if (ty < tz) { t = ty; ty += tdy; y += sy; }
    else { t = tz; tz += tdz; z += sz; }
  }
  return false;
}
}  // namespace

void lightLodTile(const LodOcc& occ, int level, int ty, vec3 sunDir, bool sunUp, LodMesh& m, bool sunOnly) {
  const float s = (float)(1 << level);
  const float sunLen = std::max(2.0f, 220.0f / s), skyLen = std::max(1.5f, 28.0f / s);
  const int P = LOD_PAD;
  const float yoff = (float)(ty * N - occ.y0);
  m.light.resize(m.faces.size());
  const auto& sky = skyDirs();
  for (size_t i = 0; i < m.faces.size(); i++) {
    uint32_t fc = m.faces[i];
    int x = fc & 63, y = (fc >> 6) & 63, z = (fc >> 12) & 63, f = (fc >> 18) & 7, fr = (fc >> 21) & 15;
    bool seam = (fc >> 25) & 1;
    int dp = (fc >> 26) & 3;
    vec3 nrm = DIRS[f].f();
    // the face centre in grid cells, just in front of the face
    vec3 c((float)(x + P) + 0.5f, (float)y + yoff + 0.5f, (float)(z + P) + 0.5f);
    vec3 p = c + nrm * 0.501f;
    // a card: from the middle of the half of its cell on that side, through the rest of the cell (its own leaves,
    // which a cell kept as a block would count as stopping the light). What lies next to it may hide it on that side
    // and leave it the light that comes in past its edges
    const bool card = fr == LodFace::kCard;
    if (card) p = c + nrm * 0.25f;
    else if (fr && f == 2) p.y = (float)y + yoff + fr / 8.0f + 0.001f;
    else if (fr && f != 3) p.y = (float)y + yoff + std::min(fr, 7) / 8.0f;  // half a side: the middle of what shows
    if (seam) p = vec3(c.x, c.y + dp + 0.501f, c.z);  // lit like the ground surface it belongs to
    const int ua = f < 2 ? 2 : 0, va = f < 2 ? 1 : (f < 4 ? 2 : 1);
    vec3 tu(0, 0, 0), tv(0, 0, 0);
    tu[ua] = 0.25f;
    tv[va] = 0.25f;
    uint16_t out = m.light[i];
    float cs = dot(nrm, sunDir);
    int sun = 0;
    if (sunUp && cs > 0) {
      int lit = 0;
      for (int k = 0; k < 4; k++) {
        vec3 q = p + tu * ((k & 1) ? 1.0f : -1.0f) + tv * ((k & 2) ? 1.0f : -1.0f);
        lit += !traceOcc(occ, q, sunDir, sunLen, card);
      }
      sun = lit * 255 / 4;
    }
    out = (uint16_t)((out & 0xff00) | sun);
    if (!sunOnly) {
      float vis = 0, wsum = 0;
      int k = 0;
      for (const vec3& sd : sky) {
        float cw = dot(sd, nrm);
        if (cw <= 0.05f) continue;
        float wgt = cw * (0.6f + 0.4f * sd.y);
        wsum += wgt;
        vec3 q = p + tu * ((k & 1) ? 1.0f : -1.0f) + tv * ((k & 2) ? 1.0f : -1.0f);
        k++;
        if (!traceOcc(occ, q, sd, skyLen, card)) vis += wgt;
      }
      vis = wsum > 0 ? vis / wsum : 0;
      if (nrm.y < -0.5f) vis *= 0.5f;  // undersides only see light bounced off the ground
      vis *= LodFace::skyShare(fc);    // (a flat face's crevices: darker out of the sun)
      out = (uint16_t)((out & 0xff) | ((uint32_t)std::lround(vis * 255) << 8));
    }
    m.light[i] = out;
  }
}
