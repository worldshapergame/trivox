#include "arch/ladderfit.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>

namespace {

constexpr int MAX_N = 48;    // the tallest ladder: 48 voxels (16 m); a taller stack is two ladders
constexpr int MAX_OUT = 14;  // how far out from its wall a row of a ladder is looked for (a quarter of 48, and more)

struct CellLess {
  bool operator()(const ivec3& a, const ivec3& b) const {
    return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
  }
};

// one ladder as it stands: the ladder block (one voxel high) or a built one; its layer (with its block turn), its
// own cell, its column, its rows (y0 to y0 + n - 1) and the way out of its wall
struct Unit {
  Layer l;
  ivec3 own{0, 0, 0};
  int y0 = 0, n = 1;
  ivec3 out{0, 0, 0};
};

bool unitOf(Registry& reg, ivec3 c, const Layer& l, Unit& u) {
  if (!l.xf || !ladderLayer(reg, l)) return false;
  const Xform& x = reg.xform(l.xf);
  if (x.q[0] || x.q[1] || x.q[2] || x.mir() || x.sz() != reg.model(l.model).natural)
    return false;  // (turned some other way or sized with the pad: left as it is)
  const Orientation& o = orientation(l.rot % 24);
  if (o.m[0][2] != 0 || o.m[1][2] != 1 || o.m[2][2] != 0) return false;  // (its z up the wall: on a wall only)
  u.l = l;
  u.out = ivec3(o.m[0][1], o.m[1][1], o.m[2][1]);
  u.own = c - ivec3(x.piece[0], x.piece[1], x.piece[2]);
  ivec3 lo, hi;
  reg.blockCells(l, lo, hi);
  u.y0 = u.own.y + lo.y;
  u.n = hi.y - lo.y + 1;
  if (reg.model(l.model).name == "ladder" && (u.n != 1 || x.off[2])) return false;  // (a block between two rows)
  return true;
}

// whether two ladders can be one: in one column, the same material and way, the same offsets across and out
bool alike(Registry& reg, const Unit& a, const Unit& b) {
  if (a.own.x != b.own.x || a.own.z != b.own.z || a.l.rot != b.l.rot || !a.l.sameMaterial(b.l)) return false;
  const Xform& xa = reg.xform(a.l.xf);
  const Xform& xb = reg.xform(b.l.xf);
  return xa.off[0] == xb.off[0] && xa.off[1] == xb.off[1];
}

}  // namespace

bool ladderLayer(const Registry& reg, const Layer& l) {
  if (l.model >= reg.modelCount()) return false;
  const std::string& n = reg.model(l.model).name;
  return n == "ladder" || n.rfind("ladder_lean_", 0) == 0;
}

int ladderLean(int n, int i) {
  static const int div[] = {4, 5, 6, 8, 12};
  if (i < 0 || n < 2) return i == 0 ? 0 : -1;
  if (i < 5) return (int)std::lround(16.0 * n / div[i]);
  return i == 5 ? 0 : -1;
}

std::vector<BuildPiece> ladderPieces(Registry& reg, Layer mat, ivec3 col, int y0, int n, int r, int across, int out) {
  std::vector<BuildPiece> pieces;
  const int model = n <= 1 ? reg.modelId("ladder")
                           : reg.modelOrMake("ladder_lean_" + std::to_string(n) + "_" + std::to_string(std::max(0, r)));
  if (model < 0) return pieces;
  Layer l = mat;
  l.model = (uint16_t)model;
  l.xf = 0;
  Xform x;
  x.setSz(reg.model(model).natural);
  x.off[0] = (int8_t)std::clamp(across, -127, 127);
  x.off[1] = (int8_t)std::clamp(out, -127, 127);
  // (standing on whole cells: a ladder an even number of voxels high goes half a voxel up or down from its middle)
  for (int up : {0, 8, -8}) {
    x.off[2] = (int8_t)up;
    Layer p = l;
    p.xf = reg.internXform(x);
    vec3 mn, mx;
    if (!reg.blockBounds(p, mn, mx)) return pieces;
    const float f = mn.y / 16;
    const int fi = (int)std::lround(f);
    if (std::fabs(f - (float)fi) > 1e-3f) continue;
    for (const BuildPiece& b : blockPieces(reg, &l, 1, x, ivec3(col.x, y0 - fi, col.z)))
      if (b.n) pieces.push_back(b);
    return pieces;
  }
  return pieces;
}

std::vector<std::pair<ivec3, uint32_t>> ladderBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                    LadderChange how) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  const uint32_t s0 = get(cell);
  if (!s0) return out;
  Unit seed;
  bool found = false;
  {
    const BlockState& b = reg.state(s0);
    for (int i = 0; i < b.n && !found; i++) found = unitOf(reg, cell, b.l[i], seed);
  }
  if (!found) return out;

  // the ladders in the seed's column joined to it, above and below (a row's ladder may be out from the wall)
  auto unitAt = [&](int y, Unit& u) {
    for (int k = 0; k <= MAX_OUT; k++) {
      const ivec3 c = ivec3(seed.own.x, y, seed.own.z) + seed.out * k;
      const uint32_t s = get(c);
      if (!s) continue;
      const BlockState& b = reg.state(s);
      for (int i = 0; i < b.n; i++)
        if (unitOf(reg, c, b.l[i], u) && alike(reg, u, seed) && u.y0 <= y && y < u.y0 + u.n) return true;
    }
    return false;
  };
  std::vector<Unit> units{seed};
  int lo = seed.y0, hi = seed.y0 + seed.n - 1;
  for (Unit u; hi - lo < 4 * MAX_N && unitAt(hi + 1, u) && u.y0 == hi + 1;) {
    units.push_back(u);
    hi = u.y0 + u.n - 1;
  }
  for (Unit u; hi - lo < 4 * MAX_N && unitAt(lo - 1, u) && u.y0 + u.n - 1 == lo - 1;) {
    units.push_back(u);
    lo = u.y0;
  }
  if (how == LadderChange::Placed && units.size() == 1) return out;  // (a block alone: as it was placed)

  // the rows left: all of them, less the broken one (or the broken ladder's)
  std::vector<char> row((size_t)(hi - lo + 1), 1);
  if (how == LadderChange::Broke) row[(size_t)(cell.y - lo)] = 0;
  if (how == LadderChange::BrokeWhole)
    for (int y = seed.y0; y < seed.y0 + seed.n; y++) row[(size_t)(y - lo)] = 0;

  // the cells as they become: first without the ladders that were there
  std::map<ivec3, uint32_t, CellLess> st;
  auto at = [&](ivec3 c) {
    auto it = st.find(c);
    return it != st.end() ? it->second : get(c);
  };
  for (const Unit& u : units) {
    const Xform ux = reg.xform(u.l.xf);
    ivec3 blo, bhi;
    reg.blockCells(u.l, blo, bhi);
    for (int pz = blo.z; pz <= bhi.z; pz++)
      for (int py = blo.y; py <= bhi.y; py++)
        for (int px = blo.x; px <= bhi.x; px++) {
          const ivec3 c = u.own + ivec3(px, py, pz);
          const uint32_t s = at(c);
          if (!s) continue;
          const BlockState& b = reg.state(s);
          for (int i = 0; i < b.n; i++) {
            const Layer& M = b.l[i];
            if (!M.xf || M.model != u.l.model || M.rot != u.l.rot || !M.sameMaterial(u.l)) continue;
            const Xform& mx = reg.xform(M.xf);
            if (!mx.sameBlock(ux) || mx.piece[0] != px || mx.piece[1] != py || mx.piece[2] != pz) continue;
            st[c] = b.n > 1 ? reg.withoutLayer(s, i) : 0u;
            break;
          }
        }
  }

  // then each run of rows left (at most MAX_N high) built into one ladder, leaning as far as the room lets it
  const Xform sx = reg.xform(seed.l.xf);
  Layer mat = seed.l;
  mat.xf = 0;
  auto put = [&](const std::vector<BuildPiece>& ps, bool test) {
    for (const BuildPiece& p : ps) {
      uint32_t s = at(p.cell);
      for (int i = 0; i < p.n; i++) {
        if (test && s && !reg.fits(s, p.l[i])) return false;
        if (!test) s = s ? reg.withLayer(s, p.l[i]) : reg.internLayers(&p.l[i], 1);
      }
      if (!test) st[p.cell] = s;
    }
    return true;
  };
  for (int y = lo; y <= hi;) {
    if (!row[(size_t)(y - lo)]) {
      y++;
      continue;
    }
    int n = 0;
    while (y + n <= hi && row[(size_t)(y + n - lo)] && n < MAX_N) n++;
    bool built = false;
    for (int i = 0; !built; i++) {
      const int r = ladderLean(n, i);
      if (r < 0) break;
      const std::vector<BuildPiece> ps = ladderPieces(reg, mat, seed.own, y, n, r, sx.off[0], sx.off[1]);
      if (!ps.empty() && put(ps, true)) built = put(ps, false);
    }
    for (int k = 0; k < n && !built; k++)  // (no room even upright: the blocks as they were)
      put(ladderPieces(reg, mat, seed.own, y + k, 1, 0, sx.off[0], sx.off[1]), false);
    y += n;
  }

  for (const auto& e : st)
    if (e.second != get(e.first)) out.push_back({e.first, e.second});
  return out;
}
