// Trivox commands: turning, mirroring and resizing blocks with their builds (see transform.h).
//
// The math. A layer's model point p (1/16 units, its own frame) lands at A.m p + A.t in the cell of its block's
// piece 0, with A.m = O R s Mx^mirror and A.t = c - A.m c + O lift (layerAffine: O its orientation, R its free turn,
// s its size, c the cell's centre, lift its offset plus how far a bigger block grows up from the face it stands on).
//  * A quarter turn M of the world: O' = M O and nothing else changes (R, the offset and the size are in O's frame);
//    the block's pieces turn with it (piece' = M piece) and its piece 0 goes where its old one's centre goes.
//  * A mirror M (det -1): M O R Mx^m = O' R' Mx^(1-m) with O' = M O Mx and R' = Mx R Mx (the quaternion with y and
//    z negated); the offset's x changes sign. When the model is the same mirrored (across one of its own planes),
//    the mirror is just another orientation: M O S, S that mirror.
#include "cmd/transform.h"
#include "build/place.h"
#include "game/placepad.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace cmd {

int GridMap::det() const {
  return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
         m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}
bool GridMap::identity() const {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if (m[i][j] != (i == j ? 1 : 0)) return false;
  return true;
}
GridMap GridMap::operator*(const GridMap& o) const {
  GridMap r;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
  return r;
}
GridMap GridMap::turn(ivec3 a, int quarters) {
  // one right-handed quarter turn about a: v -> a (a.v) + a x v
  GridMap q;
  for (int j = 0; j < 3; j++) {
    ivec3 v(j == 0, j == 1, j == 2);
    int d = a.x * v.x + a.y * v.y + a.z * v.z;
    ivec3 c(a.y * v.z - a.z * v.y, a.z * v.x - a.x * v.z, a.x * v.y - a.y * v.x);
    ivec3 r = a * d + c;
    for (int i = 0; i < 3; i++) q.m[i][j] = r[i];
  }
  GridMap out;
  for (int k = ((quarters % 4) + 4) % 4; k > 0; k--) out = q * out;
  return out;
}
GridMap GridMap::mirror(int axis) {
  GridMap g;
  g.m[axis][axis] = -1;
  return g;
}

CellMap CellMap::about(const GridMap& M, ivec3 lo, ivec3 hi, ivec3 centre2) {
  CellMap cm;
  cm.M = M;
  cm.lo = lo;
  ivec3 size = hi - lo + ivec3(1, 1, 1);
  // the mapped box's corner offsets and size
  ivec3 mn(INT32_MAX, INT32_MAX, INT32_MAX), mx(INT32_MIN, INT32_MIN, INT32_MIN);
  for (int k = 0; k < 8; k++) {
    ivec3 c((k & 1) ? size.x - 1 : 0, (k & 2) ? size.y - 1 : 0, (k & 4) ? size.z - 1 : 0);
    ivec3 p = M.apply(c);
    for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], p[a]); mx[a] = std::max(mx[a], p[a]); }
  }
  ivec3 nsize = mx - mn + ivec3(1, 1, 1);
  ivec3 nlo;
  for (int a = 0; a < 3; a++) nlo[a] = floordiv(centre2[a] - nsize[a] + 1, 2);
  cm.base = nlo - mn;
  return cm;
}
void CellMap::bounds(ivec3 lo0, ivec3 hi0, ivec3& lo1, ivec3& hi1) const {
  lo1 = ivec3(INT32_MAX, INT32_MAX, INT32_MAX);
  hi1 = ivec3(INT32_MIN, INT32_MIN, INT32_MIN);
  for (int k = 0; k < 8; k++) {
    ivec3 c((k & 1) ? hi0.x : lo0.x, (k & 2) ? hi0.y : lo0.y, (k & 4) ? hi0.z : lo0.z);
    ivec3 p = (*this)(c);
    for (int a = 0; a < 3; a++) { lo1[a] = std::min(lo1[a], p[a]); hi1[a] = std::max(hi1[a], p[a]); }
  }
}

namespace {

int rotIndex(const int m[3][3]) {
  for (int r = 0; r < 24; r++) {
    const Orientation& o = orientation(r);
    bool same = true;
    for (int i = 0; i < 3 && same; i++)
      for (int j = 0; j < 3 && same; j++) same = o.m[i][j] == m[i][j];
    if (same) return r;
  }
  return 0;
}
void mul3(const int a[3][3], const int b[3][3], int o[3][3]) {
  int t[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
  std::memcpy(o, t, sizeof t);
}
// q and -q are the same turn: one sign for each (as PlacePad::build), so equal turns intern as one
void canonQ(int16_t q[4]) {
  int lead = 3;
  if (q[3] == 0) lead = q[0] ? 0 : q[1] ? 1 : 2;
  if (q[lead] < 0)
    for (int i = 0; i < 4; i++) q[i] = (int16_t)-q[i];
}

// ---- model symmetries: which of the 24 mirrors of the cube leave a model looking the same
// (mirror k: orientation k after the model's own x mirror; tested on what the model fills, sampled on its 1/16
// grid, and the corners of its sloped faces)
struct Shape16 {
  std::vector<uint8_t> occ;                           // 16^3
  std::vector<std::vector<std::array<int, 3>>> polys;  // each polygon's corners (x8, sorted), all sorted
};
Shape16 sampled(const ModelDef& md, const int G[3][3]) {
  Shape16 s;
  s.occ.assign(4096, 0);
  auto mapP = [&](vec3 p) {  // about the centre (8, 8, 8)
    vec3 d = p - vec3(8, 8, 8);
    return vec3(G[0][0] * d.x + G[0][1] * d.y + G[0][2] * d.z, G[1][0] * d.x + G[1][1] * d.y + G[1][2] * d.z,
                G[2][0] * d.x + G[2][1] * d.y + G[2][2] * d.z) + vec3(8, 8, 8);
  };
  for (const ModelBox& b : md.boxes) {
    vec3 a = mapP(vec3(b.a[0], b.a[1], b.a[2])), c = mapP(vec3(b.b[0], b.b[1], b.b[2]));
    vec3 lo(std::min(a.x, c.x), std::min(a.y, c.y), std::min(a.z, c.z)), hi(std::max(a.x, c.x), std::max(a.y, c.y), std::max(a.z, c.z));
    for (int y = 0; y < 16; y++)
      for (int z = 0; z < 16; z++)
        for (int x = 0; x < 16; x++) {
          float px = x + 0.5f, py = y + 0.5f, pz = z + 0.5f;
          if (px > lo.x && px < hi.x && py > lo.y && py < hi.y && pz > lo.z && pz < hi.z) s.occ[(size_t)((y * 16 + z) * 16 + x)] = 1;
        }
  }
  for (const ModelPoly& p : md.polys) {
    std::vector<std::array<int, 3>> v;
    for (int i = 0; i < p.n; i++) {
      vec3 q = mapP(p.v[i]);
      v.push_back({(int)std::lround(q.x * 8), (int)std::lround(q.y * 8), (int)std::lround(q.z * 8)});
    }
    std::sort(v.begin(), v.end());
    s.polys.push_back(v);
  }
  std::sort(s.polys.begin(), s.polys.end());
  return s;
}
struct SymCache {
  std::mutex mu;
  const Registry* reg = nullptr;
  int models = -1;
  std::vector<int32_t> mask;  // per model: bit k, mirror k is a symmetry (-1: not worked out)
};
SymCache& symCache() {
  static SymCache c;
  return c;
}
// the mirror k of the cube: orientation k after the x mirror
void mirrorMatrix(int k, int G[3][3]) {
  const Orientation& o = orientation(k);
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) G[i][j] = o.m[i][j] * (j == 0 ? -1 : 1);
}
int32_t symmetries(const Registry& reg, int model) {
  SymCache& c = symCache();
  std::lock_guard<std::mutex> l(c.mu);
  if (c.reg != &reg || c.models != reg.modelCount()) {
    c.reg = &reg;
    c.models = reg.modelCount();
    c.mask.assign((size_t)std::max(0, c.models), -1);
  }
  if (model < 0 || model >= c.models) return 0;
  if (c.mask[(size_t)model] >= 0) return c.mask[(size_t)model];
  const ModelDef& md = reg.model(model);
  int I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  Shape16 self = sampled(md, I);
  int32_t m = 0;
  for (int k = 0; k < 24; k++) {
    int G[3][3];
    mirrorMatrix(k, G);
    Shape16 t = sampled(md, G);
    if (t.occ == self.occ && t.polys == self.polys) m |= 1 << k;
  }
  c.mask[(size_t)model] = m;
  return m;
}
// the mirrors to try, the plain ones first (x, z, y: a mirror that keeps each axis keeps a texture's grain)
const int* mirrorOrder() {
  static int order[24];
  static std::once_flag once;
  std::call_once(once, [] {
    int n = 0;
    auto isDiag = [](int k, int axis) {
      int G[3][3];
      mirrorMatrix(k, G);
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
          if (G[i][j] != (i == j ? (i == axis ? -1 : 1) : 0)) return false;
      return true;
    };
    for (int axis : {0, 2, 1})
      for (int k = 0; k < 24; k++)
        if (isDiag(k, axis)) order[n++] = k;
    for (int k = 0; k < 24; k++) {
      bool have = false;
      for (int i = 0; i < n; i++) have |= order[i] == k;
      if (!have) order[n++] = k;
    }
  });
  return order;
}

}  // namespace

bool mirrorSymmetricX(const Registry& reg, int model) {
  // mirror k = orientation k after Mx: the x mirror alone is the identity orientation's
  static const int idk = [] {
    int I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    return rotIndex(I);
  }();
  return (symmetries(reg, model) & (1 << idk)) != 0;
}

Layer StateMap::layer(Layer l) {
  const Orientation& O = orientation(l.rot % 24);
  Xform x = l.xf ? reg_.xform(l.xf) : Xform();
  int MO[3][3];
  mul3(M_.m, O.m, MO);
  ivec3 piece = M_.apply(ivec3(x.piece[0], x.piece[1], x.piece[2]));
  if (M_.det() > 0) {
    l.rot = (uint8_t)rotIndex(MO);
  } else {
    if (!l.xf) {  // a model that looks the same mirrored: just another orientation
      int32_t sym = symmetries(reg_, l.model);
      const int* order = mirrorOrder();
      for (int i = 0; i < 24; i++) {
        int k = order[i];
        if (!(sym & (1 << k))) continue;
        int S[3][3], R[3][3];
        mirrorMatrix(k, S);
        mul3(MO, S, R);
        l.rot = (uint8_t)rotIndex(R);
        return l;
      }
    }
    int R[3][3];
    std::memcpy(R, MO, sizeof R);
    for (int i = 0; i < 3; i++) R[i][0] = -R[i][0];  // M O Mx
    l.rot = (uint8_t)rotIndex(R);
    x.q[1] = (int16_t)-x.q[1];
    x.q[2] = (int16_t)-x.q[2];
    canonQ(x.q);
    x.mirror ^= 1;
    if (mirrorSymmetricX(reg_, l.model)) x.mirror ^= 1;  // (the same shape either way)
    x.off[0] = (int8_t)-x.off[0];
  }
  for (int a = 0; a < 3; a++) x.piece[a] = (int8_t)piece[a];
  l.xf = x.identity() ? 0 : reg_.internXform(x);
  return reg_.canonical(l);
}

uint32_t StateMap::operator()(uint32_t s) {
  if (!s || M_.identity()) return s;
  auto it = done_.find(s);
  if (it != done_.end()) return it->second;
  const BlockState& b = reg_.state(s);
  Layer ls[MAX_LAYERS];
  for (int i = 0; i < b.n; i++) ls[i] = layer(b.l[i]);
  uint32_t out = reg_.withFixed(reg_.internLayers(ls, b.n), b.fixed);  // (turned, a static block stays static)
  done_[s] = out;
  return out;
}

bool turnBlock(Registry& reg, uint32_t s, const float R[3][3], ivec3 cell, std::vector<std::pair<ivec3, Layer>>& out) {
  if (!s) return true;
  const BlockState& b = reg.state(s);
  for (int i = 0; i < b.n; i++) {
    Layer l = b.l[i];
    Xform x = l.xf ? reg.xform(l.xf) : Xform();
    if (x.piece[0] || x.piece[1] || x.piece[2]) return false;
    // the turn in the frame of its orientation: O^T R O Rq (about its own centre: the offset stays)
    const Orientation& O = orientation(l.rot % 24);
    float Of[3][3], Rq[3][3], T[3][3], N[3][3];
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 3; c++) Of[r][c] = (float)O.m[r][c];
    quatToMatrix(x.q, Rq);
    for (int r = 0; r < 3; r++)  // T = O^T R
      for (int c = 0; c < 3; c++) T[r][c] = Of[0][r] * R[0][c] + Of[1][r] * R[1][c] + Of[2][r] * R[2][c];
    float TO[3][3];
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 3; c++) TO[r][c] = T[r][0] * Of[0][c] + T[r][1] * Of[1][c] + T[r][2] * Of[2][c];
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 3; c++) N[r][c] = TO[r][0] * Rq[0][c] + TO[r][1] * Rq[1][c] + TO[r][2] * Rq[2][c];
    int off[3] = {x.off[0], x.off[1], x.off[2]};
    Xform nx = PlacePad::build(N, x.mir(), x.sz(), off, MAX_XFORM_SIZE, 127);
    Layer base = l;
    base.xf = 0;
    for (const BuildPiece& pc : blockPieces(reg, &base, 1, nx, cell))
      for (int k = 0; k < pc.n; k++) out.push_back({pc.cell, pc.l[k]});
  }
  return true;
}

namespace {
// a piece that fills its whole cell, unturned: a plain cube of its material (fewer states; it looks the same, as
// textures follow the world)
Layer plainIfWhole(Registry& reg, Layer l) {
  if (!l.xf) return l;
  const Xform& x = reg.xform(l.xf);
  if (x.mir() || x.q[0] || x.q[1] || x.q[2]) return l;
  if (!reg.shapeOf(l).cube) return l;
  l.model = (uint16_t)reg.modelFull;
  l.xf = 0;
  return l;
}
}  // namespace

void scaleCell(Registry& reg, ivec3 c, uint32_t s, int n, ivec3 o, std::vector<std::pair<ivec3, Layer>>& out, ScaleSeen& seen) {
  if (!s) return;
  const BlockState& b = reg.state(s);
  ivec3 d0 = (c - o) * n + o;
  auto copies = [&](const Layer& l) {
    for (int y = 0; y < n; y++)
      for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++) out.push_back({d0 + ivec3(x, y, z), l});
  };
  for (int i = 0; i < b.n; i++) {
    const Layer l = b.l[i];
    if (!l.xf && reg.model(l.model).full) {
      copies(l);
      continue;
    }
    Xform x = l.xf ? reg.xform(l.xf) : Xform();
    int size2 = x.sz() * n;
    if (size2 > MAX_XFORM_SIZE) {  // too big to grow: copies of it
      copies(l);
      continue;
    }
    ivec3 piece(x.piece[0], x.piece[1], x.piece[2]);
    ivec3 c0 = c - piece;
    Xform xb = x;
    std::memset(xb.piece, 0, sizeof xb.piece);
    {  // one block, however many of its pieces the area holds
      char key[64];
      Layer kl = l;
      kl.xf = xb.identity() ? 0 : reg.internXform(xb);
      std::memcpy(key, &c0, sizeof c0);
      std::memcpy(key + sizeof c0, &kl, sizeof kl);
      if (!seen.keys.insert(std::string(key, sizeof c0 + sizeof kl)).second) continue;
    }
    // where its piece 0 goes and its new offset (see transform.h: the block n times bigger about o)
    const Orientation& O = orientation(l.rot % 24);
    ivec3 lift(n * x.off[0], n * x.off[1] - 8 * (n - 1), n * x.off[2]);
    ivec3 Ol(O.m[0][0] * lift.x + O.m[0][1] * lift.y + O.m[0][2] * lift.z, O.m[1][0] * lift.x + O.m[1][1] * lift.y + O.m[1][2] * lift.z,
             O.m[2][0] * lift.x + O.m[2][1] * lift.y + O.m[2][2] * lift.z);
    ivec3 u = (c0 - o) * (16 * n) + o * 16 + ivec3(8, 8, 8) * (n - 1) + Ol;
    ivec3 c0n(floordiv(u.x + 8, 16), floordiv(u.y + 8, 16), floordiv(u.z + 8, 16));
    ivec3 r = u - c0n * 16;
    Xform nx = xb;
    nx.setSz(size2);
    for (int a = 0; a < 3; a++) nx.off[a] = (int8_t)(O.m[0][a] * r.x + O.m[1][a] * r.y + O.m[2][a] * r.z);  // O^T r
    Layer base = l;
    base.xf = 0;
    for (const BuildPiece& pc : blockPieces(reg, &base, 1, nx, c0n))
      for (int k = 0; k < pc.n; k++) out.push_back({pc.cell, plainIfWhole(reg, pc.l[k])});
  }
}

void layersToStates(Registry& reg, std::vector<std::pair<ivec3, Layer>>& in, std::vector<std::pair<ivec3, uint32_t>>& out) {
  std::stable_sort(in.begin(), in.end(), [](const std::pair<ivec3, Layer>& a, const std::pair<ivec3, Layer>& b) {
    if (a.first.y != b.first.y) return a.first.y < b.first.y;
    if (a.first.z != b.first.z) return a.first.z < b.first.z;
    return a.first.x < b.first.x;
  });
  for (size_t i = 0; i < in.size();) {
    size_t j = i;
    Layer ls[MAX_LAYERS];
    int n = 0;
    for (; j < in.size() && in[j].first == in[i].first; j++) {
      bool dup = false;
      for (int k = 0; k < n; k++) dup |= ls[k] == in[j].second;
      if (!dup && n < MAX_LAYERS) ls[n++] = in[j].second;
    }
    out.push_back({in[i].first, reg.internLayers(ls, n)});
    i = j;
  }
}

}  // namespace cmd
