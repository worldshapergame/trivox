#include "lod/lodmesh.h"
#include "world/registry.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace {
const int kU[6] = {2, 2, 0, 0, 0, 0};
const int kV[6] = {1, 1, 2, 2, 1, 1};
constexpr int N = LOD_N, H = LOD_N / 2;

// What shows through the holes of a cut out block (leaves): the inside of the crown and the ground under it, about
// the block's own colour, but in the crown's shadow. As a share of what the leaves themselves show, in the sky's
// light and in the sun's (next to none of which gets there). A leaf block drawn closed has its leaves' colour mixed
// with that by the share of the face the leaves leave open: its colour by the first, and what it takes of the sun
// (lodSunCode) by the second.
constexpr float kThroughSky = 0.5f, kThroughSun = 0.06f;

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
  uint8_t gloss[3] = {3, 3, 3};  // how it reflects and what it takes of the sun (see lodGloss)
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
    S.gloss[k] = (uint8_t)lodGloss(M.a2[k], M.metal[k]);
    if (S.alpha == 1) {
      const float sky = M.cover[k] + (1.0f - M.cover[k]) * kThroughSky, sun = M.cover[k] + (1.0f - M.cover[k]) * kThroughSun;
      c = c * sky;
      S.gloss[k] |= (uint8_t)(lodSunCode(sun / sky) << 4);
    }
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
// in the mask of faces: a flat face of any state, by how it reflects (kFlat - its gloss); else the face's state
constexpr uint32_t kFlat = 0xffffffffu, kFlatMin = kFlat - 127u;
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

void meshLodTile(const Registry& reg, const CoarseGrid& g, int ty, LodMesh& out, bool shaded) {
  for (auto& q : out.quads) q.clear();
  out.faces.clear();
  out.light.clear();
  out.color.clear();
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
        cells[ci(x, y, z)] = s;
        if (!s) continue;
        empty = false;
        if (halves && y + yoff >= 0 && y + yoff < g.ny && g.isHalf(g.idx(x + P, y + yoff, z + P))) half[ci(x, y, z)] = 1;
        if (x >= 0 && y >= 0 && z >= 0 && x < N && y < N && z < N) any = true;
      }
    layerEmpty[y + 1] = empty;
  }
  if (!any) return;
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
  lastS = 0xffffffffu;
  for (int z = 0; z < N; z++)
    for (int x = 0; x < N; x++) {
      int d = -1;  // -1: the cell above is open (above the grid is air)
      for (int gy = g.ny - 1; gy >= std::max(0, yoff); gy--) {
        uint32_t s = g.cells[g.idx(x + P, gy, z + P)];
        if (s != lastS) { lastS = s; lastF = s && (reg.state(s).flags & SF_FULL_OPAQUE); }
        const bool solid = lastF;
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
  static thread_local std::vector<uint8_t> keys[3];    // the group of each quad (see lodGroup)
  static thread_local std::vector<uint8_t> layerOf[3];  // ...and the layer it lies in along its normal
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
            if (partL == partU) {
              if (partL) {
                val = st;
                seam = partL == 2 ? seamV : 0;
                anyFace = true;
                if (flat) {
                  const int kind = faceKind(seam, false);
                  mcol[mi] = farColor(S, kind, h3);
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
                mcol[mi] = farColor(S, kind, h3);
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
                  mcol[mi] = farColor(S, kind, h3);
                  mshade[mi] = S.shade[kind];
                  val = kFlat - S.gloss[kind];
                  fr = 6;
                  seam = sm;
                  anyFace = true;
                } else {
                  mcol2[mi] = farColor(S, kind, h3);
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
  out.bmin = bmin;
  out.bmax = bmax;
  // each pass's quads in group order (stable: the light texels stay where the quads point)
  static thread_local std::vector<QuadInst> sorted;
  for (int p = 0; p < 3; p++) {
    uint32_t* gs = out.groupStart[p];
    std::fill(gs, gs + LOD_GROUPS + 1, 0u);
    for (uint8_t k : keys[p]) gs[k + 1]++;
    for (int g = 0; g < LOD_GROUPS; g++) gs[g + 1] += gs[g];
    sorted.resize(out.quads[p].size());
    uint32_t at[LOD_GROUPS];
    std::copy(gs, gs + LOD_GROUPS, at);
    for (size_t i = 0; i < out.quads[p].size(); i++) sorted[at[keys[p][i]]++] = out.quads[p][i];
    out.quads[p].assign(sorted.begin(), sorted.end());
  }
  // where the layers of the faces up and down end in their groups (the slices were meshed from the lowest up, and
  // the sort above keeps that order)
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
// or upward escapes, downward hits the ground under it
bool traceOcc(const LodOcc& o, vec3 p, vec3 d, float len) {
  int x = (int)std::floor(p.x), y = (int)std::floor(p.y), z = (int)std::floor(p.z);
  int sx = d.x > 0 ? 1 : -1, sy = d.y > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
  float tdx = d.x != 0 ? std::fabs(1.0f / d.x) : 1e30f, tdy = d.y != 0 ? std::fabs(1.0f / d.y) : 1e30f,
        tdz = d.z != 0 ? std::fabs(1.0f / d.z) : 1e30f;
  float tx = d.x != 0 ? ((d.x > 0 ? (x + 1 - p.x) : (p.x - x)) * tdx) : 1e30f;
  float ty = d.y != 0 ? ((d.y > 0 ? (y + 1 - p.y) : (p.y - y)) * tdy) : 1e30f;
  float tz = d.z != 0 ? ((d.z > 0 ? (z + 1 - p.z) : (p.z - z)) * tdz) : 1e30f;
  float t = 0;
  while (t <= len) {
    if (y < 0) return true;
    if (y >= o.ny || x < 0 || z < 0 || x >= o.nx || z >= o.nz) return false;
    if (o.at(x, y, z)) return true;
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
    if (fr && f == 2) p.y = (float)y + yoff + fr / 8.0f + 0.001f;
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
        lit += !traceOcc(occ, q, sunDir, sunLen);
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
        if (!traceOcc(occ, q, sd, skyLen)) vis += wgt;
      }
      vis = wsum > 0 ? vis / wsum : 0;
      if (nrm.y < -0.5f) vis *= 0.5f;  // undersides only see light bounced off the ground
      vis *= LodFace::skyShare(fc);    // (a flat face's crevices: darker out of the sun)
      out = (uint16_t)((out & 0xff) | ((uint32_t)std::lround(vis * 255) << 8));
    }
    m.light[i] = out;
  }
}
