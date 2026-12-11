#include "arch/slope.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>
#include "game/placepad.h"

namespace {
constexpr float kDeg = 3.14159265f / 180.0f;
constexpr float kTurnDeg = 360.0f / 256.0f;  // (turns go in 1/256 steps)

int faceIndex(ivec3 d) {
  for (int f = 0; f < 6; f++)
    if (DIRS[f] == d) return f;
  return 4;
}

// one plane's columns: i counts from its eave (0) up to its high edge (D - 1), r along the ridge
struct Plane {
  int x0, z0, x1, z1;
  ivec3 fall;
  int depth() const { return fall.x ? x1 - x0 + 1 : z1 - z0 + 1; }
  int across() const { return fall.x ? z1 - z0 + 1 : x1 - x0 + 1; }
  ivec3 column(int i, int r) const {
    if (fall.x) return ivec3(fall.x > 0 ? x1 - i : x0 + i, 0, z0 + r);
    return ivec3(x0 + r, 0, fall.z > 0 ? z1 - i : z0 + i);
  }
  bool holds(ivec3 c) const { return c.x >= x0 && c.x <= x1 && c.z >= z0 && c.z <= z1; }
};

struct Fitter {
  Registry& reg;
  Layer mat;
  int byThickness[17];  // the layer family's member k thick (16: the full block); -1: none
  int upRot, downRot;
  float offPlane = 0;  // the turned layers' worst distance off the plane (their offsets' rounding)
  std::map<std::tuple<int, int, int>, std::vector<Layer>> cells;
  std::vector<std::tuple<int, int, int>> order;

  Fitter(Registry& r, const Layer& m) : reg(r), mat(m) {
    mat.xf = 0;
    mat.rot = 0;
    for (int& k : byThickness) k = -1;
    for (int i = 0; i < reg.modelCount(); i++) {
      const ModelDef& md = reg.model(i);
      const int k = (int)std::lround(md.thickness);
      if (md.family == "layer" && k >= 1 && k <= 15 && byThickness[k] < 0) byThickness[k] = i;
    }
    byThickness[16] = reg.modelFull;
    upRot = orientationFrom(2, 4);
    downRot = orientationFrom(3, 4);
  }
  std::vector<Layer>& at(ivec3 c) {
    const auto key = std::make_tuple(c.x, c.y, c.z);
    auto it = cells.find(key);
    if (it != cells.end()) return it->second;
    order.push_back(key);
    return cells[key];
  }
  void put(ivec3 c, int model, int rot) {
    if (model < 0) return;
    Layer l = mat;
    l.model = (uint16_t)model;
    l.rot = (uint8_t)rot;
    at(c).push_back(l);
  }
  // a layer k/16 thick standing on the cell's floor, or hanging from its top
  void layer(ivec3 c, int k, bool hanging) {
    k = std::clamp(k, 1, 16);
    if (k == 16) put(c, reg.modelFull, 0);
    else put(c, byThickness[k], hanging ? downRot : upRot);
  }
  // the column at x z filled from height lo to hi (1/16 voxel)
  void fill(int x, int z, int lo, int hi) {
    if (hi <= lo) return;
    for (int y = floordiv(lo, 16); y <= floordiv(hi - 1, 16); y++) {
      const int a = std::max(lo, 16 * y) - 16 * y, b = std::min(hi, 16 * y + 16) - 16 * y;
      if (b <= a) continue;
      if (a == 0 || b < 16) layer(ivec3(x, y, z), b, false);  // (both ends in one cell: down to its floor)
      else layer(ivec3(x, y, z), 16 - a, true);
    }
  }
  // a wedge-like top in its cell, full blocks under it, the same shape upside down at the bottom
  void wedgeColumn(ivec3 top, int topModel, int topRot, int botModel, int botRot, int thick) {
    put(top, topModel, topRot);
    for (int k = 1; k < thick; k++) put(top - ivec3(0, k, 0), reg.modelFull, 0);
    put(top - ivec3(0, thick, 0), botModel, botRot);
  }

  std::vector<BuildPiece> finish(int& dropped) {
    std::vector<BuildPiece> out;
    out.reserve(order.size());
    for (const auto& key : order) {
      std::vector<Layer> ls = cells[key];
      BuildPiece pc;
      pc.cell = ivec3(std::get<0>(key), std::get<1>(key), std::get<2>(key));
      // a full block hides whatever else is in its cell
      bool full = false;
      for (const Layer& l : ls) full |= l.model == reg.modelFull && !l.xf;
      if (full) {
        pc.l[0] = mat;
        pc.l[0].model = (uint16_t)reg.modelFull;
        pc.n = 1;
        out.push_back(pc);
        continue;
      }
      std::vector<Layer> uniq;
      for (const Layer& l : ls)
        if (std::find(uniq.begin(), uniq.end(), l) == uniq.end()) uniq.push_back(l);
      if ((int)uniq.size() > MAX_LAYERS) {
        // over the budget: leave out what the others hide (its solid inside theirs, on the 1/16 grid), else what
        // shows least
        std::vector<std::array<uint64_t, 64>> occ(uniq.size());
        for (size_t i = 0; i < uniq.size(); i++) reg.occupancy(uniq[i], occ[i].data());
        while ((int)uniq.size() > MAX_LAYERS) {
          size_t best = 0;
          int bestShown = INT32_MAX;
          for (size_t i = 0; i < uniq.size(); i++) {
            int shown = 0;
            for (int w = 0; w < 64; w++) {
              uint64_t others = 0;
              for (size_t j = 0; j < uniq.size(); j++)
                if (j != i) others |= occ[j][w];
              shown += __builtin_popcountll(occ[i][w] & ~others);
            }
            if (shown < bestShown) bestShown = shown, best = i;
          }
          if (bestShown > 0) dropped++;
          uniq.erase(uniq.begin() + (long)best);
          occ.erase(occ.begin() + (long)best);
        }
      }
      for (const Layer& l : uniq) pc.l[pc.n++] = l;
      if (pc.n) out.push_back(pc);
    }
    return out;
  }
};

// the plane's height over its eave edge at d voxels in from it
struct Rise {
  float base, tn;
  float at(float d) const { return base + d * tn; }
};

void layersPlane(Fitter& F, const Plane& p, const Rise& h, int thick) {
  for (int i = 0; i < p.depth(); i++)
    for (int r = 0; r < p.across(); r++) {
      const ivec3 c = p.column(i, r);
      const int top = (int)std::lround(16.0f * h.at(i + 0.5f));
      F.fill(c.x, c.z, top - 16 * thick, top);
    }
}

void wedgesPlane(Fitter& F, const Plane& p, int baseY, int thick, bool half) {
  const int wedge = F.reg.modelId("wedge"), low = F.reg.modelId("wedge_half"), high = F.reg.modelId("wedge_half_top");
  // the low side (the model's +z) toward the fall; upside down under the roof, the low side uphill
  const int topRot = orientationFrom(2, faceIndex(p.fall)), botRot = orientationFrom(3, faceIndex(ivec3(-p.fall.x, 0, -p.fall.z)));
  for (int i = 0; i < p.depth(); i++)
    for (int r = 0; r < p.across(); r++) {
      const ivec3 c = p.column(i, r);
      if (!half) {
        F.wedgeColumn(ivec3(c.x, baseY + i, c.z), wedge, topRot, wedge, botRot, thick);
      } else if (i % 2 == 0) {  // from a whole voxel up half of one: the low half wedge, under it the high one turned over
        F.wedgeColumn(ivec3(c.x, baseY + i / 2, c.z), low, topRot, high, botRot, thick);
      } else {
        F.wedgeColumn(ivec3(c.x, baseY + i / 2, c.z), high, topRot, low, botRot, thick);
      }
    }
}

// turned layers t/16 thick, their tops on the plane, chained down it; full blocks and layers under them
void panelsPlane(Fitter& F, const Plane& p, const Rise& h, float theta, int t, int thick) {
  const float c = std::cos(theta), sn = std::sin(theta);
  const vec3 u((float)-p.fall.x, 0, (float)-p.fall.z), up(0, 1, 0);
  const vec3 S = u * c + up * sn, N = up * c - u * sn, X = cross(S, N);  // up the plane, out of it, along the ridge
  float R[3][3];
  for (int i = 0; i < 3; i++) {
    R[i][0] = X[i];
    R[i][1] = N[i];
    R[i][2] = -S[i];
  }
  const int D = p.depth();
  // under them: up to their underside at the column's high edge (the 1/16 above it), and at least 1/16 under the
  // plane's lowest point over the column (the layers are thick enough for both: see fitSlope)
  const float under = t / 16.0f / c;
  for (int i = 0; i < D; i++)
    for (int r = 0; r < p.across(); r++) {
      const ivec3 col = p.column(i, r);
      const int top = std::min((int)std::ceil(16.0f * (h.at(i + 1.0f) - under) - 1e-3f), (int)std::floor(16.0f * h.at((float)i) - 1e-3f) - 1);
      F.fill(col.x, col.z, (int)std::lround(16.0f * (h.at(i + 0.5f) - (float)thick)), top);
    }
  // the copies: one voxel square, side by side along the ridge, overlapping down the plane. Offsets go in 1/16 voxel,
  // so a copy sits a little off the plane: each goes where it sits nearest to it (within 1/128 if it can, as far up
  // as it can go, searching 1/4 voxel back), so neighbours meet without steps; they overlap by 1/32 at least. They
  // start below the eave, so it is cut straight down there (their square ends would leave a notch under it)
  struct Spot {
    ivec3 cell;
    int off[3];
    double s, err;  // its middle along the plane, and how far off the plane it sits
  };
  const ivec3 e = p.column(0, 0);
  const vec3 along = p.fall.x ? vec3(0, 0, 1) : vec3(1, 0, 0);
  // (from the corner of the first column's eave cell: the eave edge at its side, half a voxel along the ridge)
  const double o[3] = {(p.fall.x > 0 ? 1.0 : p.fall.x < 0 ? 0.0 : 0.5), 0.0, (p.fall.z > 0 ? 1.0 : p.fall.z < 0 ? 0.0 : 0.5)};
  const double mid = (8 - t) / 16.0;  // (the model's middle, under its top)
  auto spot = [&](double s) {
    Spot q;
    double P[3], d[3];
    for (int a = 0; a < 3; a++) {
      P[a] = o[a] + (double)S[a] * s + (double)N[a] * mid;
      const int cl = (int)std::floor(P[a]);
      q.off[a] = (int)std::lround((P[a] - cl) * 16 - 8);
      d[a] = cl + (8 + q.off[a]) / 16.0 - P[a];
      q.cell[a] = cl;
    }
    q.err = N.x * d[0] + N.y * d[1] + N.z * d[2];
    q.s = s + S.x * d[0] + S.y * d[1] + S.z * d[2];
    return q;
  };
  const double from = -t / 16.0 * std::tan((double)theta), top = (double)D / c;
  std::vector<Spot> spots;
  double reach = from;
  for (int guard = 0; guard < 4096 && reach < top; guard++) {
    const double hi = spots.empty() ? from + 0.5 : reach + 0.5 - 1.0 / 32;
    Spot best = spot(hi - 0.25), close = best;
    bool near = false;
    for (double s = hi; s >= hi - 0.25; s -= 1.0 / 128) {
      const Spot q = spot(s);
      if (q.s > hi + 1e-9) continue;
      if (std::fabs(q.err) < std::fabs(close.err)) close = q;
      if (!near && std::fabs(q.err) <= 1.0 / 128) best = q, near = true;
    }
    spots.push_back(near ? best : close);
    reach = spots.back().s + 0.5;
    F.offPlane = std::max(F.offPlane, (float)std::fabs(spots.back().err));
  }
  Layer L = F.mat;
  L.model = (uint16_t)F.byThickness[t];
  for (int r = 0; r < p.across(); r++)
    for (const Spot& q : spots) {
      const ivec3 cell = ivec3(e.x, (int)h.base, e.z) + q.cell + ivec3((int)along.x, 0, (int)along.z) * r;
      const Xform xf = PlacePad::build(R, false, 16, q.off, 255, 127);
      for (const BuildPiece& pc : blockPieces(F.reg, &L, 1, xf, cell))
        if (pc.n && p.holds(pc.cell))
          for (int k = 0; k < pc.n; k++) F.at(pc.cell).push_back(pc.l[k]);
    }
}

// An odd width's ridge runs over the middle of its middle column, where no cell side can cut the two planes off. Two
// turned wedges make it: a corner of each at the ridge, one side of each along its plane, the corner the widest one
// that fits between the planes (the wedge's 90 and 45 degree corners, the half wedge's 63.4 and 26.6 degree ones), so
// the two together fill the angle. Past 76.7 degrees not even the 26.6 degree corner fits: one wedge stands under the
// ridge, as high as it can without crossing either plane (the ridge falls short of its point, up to 0.7 voxel at 80)
struct Corner {
  const char* model;
  float y, z;            // the corner, in the model's 1/16 (its x is the edge along the ridge)
  float e[2][2];         // its two sides (y z), from the corner to their other ends
  float deg;             // the angle between them
};
constexpr Corner kCorners[4] = {
    {"wedge", 0, 0, {{16, 0}, {0, 16}}, 90.0f},
    {"wedge_half", 8, 0, {{-8, 0}, {-8, 16}}, 63.4349f},
    {"wedge", 16, 0, {{-16, 0}, {-16, 16}}, 45.0f},
    {"wedge_half", 0, 16, {{0, -16}, {8, -16}}, 26.5651f},
};

// ridgeX: the ridge along x (else z), at column `at` across it, from lo to hi along it; apex: its height (voxels)
void ridgePeak(Fitter& F, bool ridgeX, int at, int lo, int hi, float apex, float theta) {
  const float c = std::cos(theta), sn = std::sin(theta), tn = std::tan(theta), H = 0.5f * tn;
  const float alpha = 180.0f - 2.0f * theta / kDeg;  // the angle between the planes, under the ridge
  int pick = 3;
  for (int i = 0; i < 4; i++)
    if (kCorners[i].deg <= alpha + 1e-3f) { pick = i; break; }
  const Corner& K = kCorners[pick];
  const int model = F.reg.modelId(K.model);
  if (model < 0) return;
  const bool single = K.deg > alpha + 1e-3f;
  const vec3 X = ridgeX ? vec3(1, 0, 0) : vec3(0, 0, 1), acr = ridgeX ? vec3(0, 0, 1) : vec3(1, 0, 0), up(0, 1, 0);
  // the cross-section: a across the ridge (planes[0]'s side negative), y up, both from the ridge's point
  auto rot = [](float a, float y, float deg) {
    const float r = deg * kDeg, cr = std::cos(r), sr = std::sin(r);
    return std::array<float, 2>{a * cr - y * sr, a * sr + y * cr};
  };
  auto above = [&](float a, float y, int side) { return (side ? sn : -sn) * a + c * y; };  // over plane 0 or 1
  struct Piece {
    std::array<float, 2> w1, w2;  // where the corner's sides go
    float drop;                   // the corner under the ridge's point
  };
  std::vector<Piece> pieces;
  if (!single) {
    const std::array<float, 2> d0{-c, -sn}, d1{c, -sn};  // down each plane from the ridge
    pieces.push_back({d0, rot(d0[0], d0[1], K.deg), 0});
    if (K.deg < alpha - 1e-3f) pieces.push_back({d1, rot(d1[0], d1[1], -K.deg), 0});  // (one fills it exactly: 45)
  } else {
    const float h = 0.5f * K.deg * kDeg, ha = 0.5f * alpha * kDeg;
    pieces.push_back({{-std::sin(h), -std::cos(h)}, {std::sin(h), -std::cos(h)}, 0.5f * (1 / std::tan(ha) - 1 / std::tan(h)) + 1.0f / 64});
  }
  Layer L = F.mat;
  L.model = (uint16_t)model;
  for (const Piece& pc : pieces) {
    // how far each side has to reach: the column's side at the planes' feet, or the feet's level
    auto reach = [&](const std::array<float, 2>& w) {
      float t = 1e9f;
      if (w[1] < -1e-6f) t = std::min(t, (H - pc.drop) / -w[1]);
      if (std::fabs(w[0]) > 1e-6f) t = std::min(t, 0.5f / std::fabs(w[0]));
      return t + 1.0f / 16;
    };
    const float need[2] = {reach(pc.w1), reach(pc.w2)};
    // which of the corner's sides goes along w1: whichever needs the smaller wedge
    int best = 16, swap = 0;
    for (int sw = 0; sw < 2; sw++) {
      const float l0 = std::hypot(K.e[sw][0], K.e[sw][1]), l1 = std::hypot(K.e[1 - sw][0], K.e[1 - sw][1]);
      const int size = std::max(17, (int)std::ceil(256.0f * std::max(need[0] / l0, need[1] / l1)));
      if (sw == 0 || size < best) best = size, swap = sw;
    }
    if (best > 255) continue;
    // the turn: the model's x along the ridge, its sides onto w1 and w2
    const vec3 a1 = normalize(vec3(0, K.e[swap][0], K.e[swap][1])), a2 = normalize(vec3(0, K.e[1 - swap][0], K.e[1 - swap][1]));
    const vec3 a1p = normalize(a2 - a1 * dot(a2, a1));
    const vec3 w1 = acr * pc.w1[0] + up * pc.w1[1], w2 = acr * pc.w2[0] + up * pc.w2[1];
    const vec3 w1p = normalize(w2 - w1 * dot(w2, w1));
    float R[3][3];
    for (int sign : {1, -1}) {
      const vec3 Wc[3] = {X * (float)sign, w1, w1p}, Ac[3] = {vec3(1, 0, 0), a1, a1p};
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) R[i][j] = Wc[0][i] * Ac[0][j] + Wc[1][i] * Ac[1][j] + Wc[2][i] * Ac[2][j];
      const float det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) +
                        R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
      if (det > 0) break;
    }
    // where the corner lands (1/16, from its cell's corner) before the offset, and where it should be
    const float s = best / 16.0f;
    const vec3 m0(8 - 8, K.y - 8, K.z - 8);
    vec3 Q(R[0][0] * m0.x + R[0][1] * m0.y + R[0][2] * m0.z, R[1][0] * m0.x + R[1][1] * m0.y + R[1][2] * m0.z,
           R[2][0] * m0.x + R[2][1] * m0.y + R[2][2] * m0.z);
    Q = Q * s + vec3(8, 8 * s, 8);
    const vec3 want = X * (16.0f * lo + 8) + acr * (16.0f * at + 8) + up * (16.0f * (apex - pc.drop));
    const vec3 base = want - Q;
    // the offset's rounding across the ridge and up: whichever leaves the corner nearest its plane and under the other
    ivec3 cell;
    int off[3];
    float bestErr = 1e9f;
    for (int fy = 0; fy < 2; fy++)
      for (int fa = 0; fa < 2; fa++) {
        ivec3 cl;
        int o[3];
        for (int i = 0; i < 3; i++) {
          cl[i] = (int)std::floor(base[i] / 16 + 0.5f);
          const float rest = base[i] - 16.0f * cl[i];
          const bool isUp = i == 1, isAcr = acr[i] != 0;
          o[i] = isUp ? (fy ? (int)std::ceil(rest) : (int)std::floor(rest))
                 : isAcr ? (fa ? (int)std::ceil(rest) : (int)std::floor(rest)) : (int)std::lround(rest);
        }
        const vec3 got = vec3(16.0f * cl.x + o[0], 16.0f * cl.y + o[1], 16.0f * cl.z + o[2]) + Q;
        const float da = dot(got - want, acr) / 16, dy = dot(got - want, up) / 16 - pc.drop;
        float err;
        if (single) err = std::max({above(da, dy, 0), above(da, dy, 1), 0.0f});
        else {
          const int side = pc.w1[0] < 0 ? 0 : 1;
          err = std::max(std::fabs(above(da, dy, side)), std::max(above(da, dy, 1 - side), 0.0f));
        }
        if (err < bestErr) {
          bestErr = err;
          cell = cl;
          for (int i = 0; i < 3; i++) off[i] = o[i];
        }
      }
    F.offPlane = std::max(F.offPlane, bestErr);
    const Xform xf = PlacePad::build(R, false, best, off, 255, 127);
    // one copy a voxel along the ridge (each longer than that): each keeps the piece in its own cell
    for (int r = lo; r <= hi; r++) {
      const ivec3 tgt = cell + ivec3((int)X.x, 0, (int)X.z) * (r - lo);
      for (const BuildPiece& bp : blockPieces(F.reg, &L, 1, xf, tgt)) {
        const int along = ridgeX ? bp.cell.x : bp.cell.z, across = ridgeX ? bp.cell.z : bp.cell.x;
        if (bp.n && along == r && across == at)
          for (int k = 0; k < bp.n; k++) F.at(bp.cell).push_back(bp.l[k]);
      }
    }
  }
}
}  // namespace

SlopeFit slopeFitFor(float pitch) {
  const float t = std::tan(pitch * kDeg);
  if (t <= 0.25f + 1e-4f) return SlopeFit::Layers;
  if (std::fabs(t - 1.0f) <= 1.0f / 32) return SlopeFit::Wedges;
  if (std::fabs(t - 0.5f) <= 1.0f / 64) return SlopeFit::HalfWedges;
  return SlopeFit::Panels;
}

std::vector<BuildPiece> fitSlope(Registry& reg, const SlopeSpec& s, SlopeStats* stats) {
  SlopeStats st;
  st.fit = slopeFitFor(s.pitch);
  if (!(s.pitch > 0 && s.pitch <= 80) || s.x1 < s.x0 || s.z1 < s.z0) return {};
  const int thick = std::max(1, s.thick);
  float pitch = s.pitch;
  if (st.fit == SlopeFit::Wedges) pitch = 45;
  if (st.fit == SlopeFit::HalfWedges) pitch = std::atan(0.5f) / kDeg;
  if (st.fit == SlopeFit::Panels) pitch = std::round(pitch / kTurnDeg) * kTurnDeg;
  st.pitch = pitch;
  const float theta = pitch * kDeg;
  // turned layers thicker than the rise across a column and 2/16 more (straight down): what fills under them reaches
  // their underside at each column's high edge and still stays 1/16 under the plane at its low edge
  if (st.fit == SlopeFit::Panels) st.layer = std::clamp((int)std::ceil(16.0f * std::sin(theta) + 2 * std::cos(theta) - 1e-4f), 3, 16);
  const Rise h{(float)s.eaveY + 1, std::tan(theta)};

  // the planes: the one asked for, or a gable's two (and its flat ridge, an odd width)
  std::vector<Plane> planes;
  int ridgeLo = 0, ridgeHi = -1, ridgeAt = 0;
  bool ridgeX = false;
  if (s.fall.x || s.fall.z) {
    planes.push_back({s.x0, s.z0, s.x1, s.z1, ivec3(s.fall.x > 0 ? 1 : s.fall.x < 0 ? -1 : 0, 0, s.fall.x ? 0 : s.fall.z > 0 ? 1 : -1)});
  } else {
    ridgeX = s.x1 - s.x0 >= s.z1 - s.z0;  // (the ridge along the longer side)
    const int lo = ridgeX ? s.z0 : s.x0, hi = ridgeX ? s.z1 : s.x1, half = (hi - lo + 1) / 2;
    if (half > 0) {
      if (ridgeX) {
        planes.push_back({s.x0, s.z0, s.x1, s.z0 + half - 1, ivec3(0, 0, -1)});
        planes.push_back({s.x0, s.z1 - half + 1, s.x1, s.z1, ivec3(0, 0, 1)});
      } else {
        planes.push_back({s.x0, s.z0, s.x0 + half - 1, s.z1, ivec3(-1, 0, 0)});
        planes.push_back({s.x1 - half + 1, s.z0, s.x1, s.z1, ivec3(1, 0, 0)});
      }
    }
    if ((hi - lo + 1) % 2) {
      ridgeAt = lo + half;
      ridgeLo = ridgeX ? s.x0 : s.z0;
      ridgeHi = ridgeX ? s.x1 : s.z1;
    }
  }

  Fitter F(reg, s.mat);
  for (const Plane& p : planes) switch (st.fit) {
      case SlopeFit::Layers: layersPlane(F, p, h, thick); break;
      case SlopeFit::Wedges: wedgesPlane(F, p, s.eaveY + 1, thick, false); break;
      case SlopeFit::HalfWedges: wedgesPlane(F, p, s.eaveY + 1, thick, true); break;
      case SlopeFit::Panels: panelsPlane(F, p, h, theta, st.layer, thick); break;
    }
  if (ridgeHi >= ridgeLo) {
    // layers: flat at the plane over the column's middle (the ridge), as every column; the rest: flat at the planes'
    // feet, the ridge's point on it
    const int half = ridgeX ? ridgeAt - s.z0 : ridgeAt - s.x0;
    const bool flat = st.fit == SlopeFit::Layers;
    const int top = flat ? (int)std::lround(16.0f * h.at(half + 0.5f)) : (int)std::floor(16.0f * h.at((float)half) + 1e-3f);
    for (int k = ridgeLo; k <= ridgeHi; k++) F.fill(ridgeX ? k : ridgeAt, ridgeX ? ridgeAt : k, top - 16 * thick, top);
    if (!flat) ridgePeak(F, ridgeX, ridgeAt, ridgeLo, ridgeHi, h.at(half + 0.5f), theta);
  }
  std::vector<BuildPiece> out = F.finish(st.dropped);
  st.offPlane = F.offPlane;
  if (stats) *stats = st;
  return out;
}
