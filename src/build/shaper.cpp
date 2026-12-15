#include "build/shaper.h"
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include "build/place.h"
#include "cmd/transform.h"
#include "game/placepad.h"

namespace build {

// ---------------------------------------------------------------- moves
namespace {
constexpr double kPi = 3.14159265358979323846;
void mul3(const double a[3][3], const double b[3][3], double o[3][3]) {
  double t[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
  std::memcpy(o, t, sizeof t);
}
D3 mulv(const double a[3][3], D3 v) {
  return {a[0][0] * v.x + a[0][1] * v.y + a[0][2] * v.z, a[1][0] * v.x + a[1][1] * v.y + a[1][2] * v.z,
          a[2][0] * v.x + a[2][1] * v.y + a[2][2] * v.z};
}
double det3(const double a[3][3]) {
  return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
         a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
}
// a right-handed turn about a unit axis
void axisTurn(D3 a, double rad, double o[3][3]) {
  double c = std::cos(rad), s = std::sin(rad);
  // whole quarter turns come out exact
  double q = std::fmod(std::fabs(rad), kPi * 0.5);
  if (q < 1e-9 || kPi * 0.5 - q < 1e-9) { c = std::round(c); s = std::round(s); }
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o[i][j] = (i == j ? c : 0.0) + (1 - c) * a[i] * a[j];
  o[0][1] -= s * a.z; o[0][2] += s * a.y;
  o[1][0] += s * a.z; o[1][2] -= s * a.x;
  o[2][0] -= s * a.y; o[2][1] += s * a.x;
}
// a proper rotation as an axis and an angle (0..pi)
void toAxisAngle(const double R[3][3], D3& axis, double& angle) {
  double tr = R[0][0] + R[1][1] + R[2][2];
  angle = std::acos(std::clamp((tr - 1) * 0.5, -1.0, 1.0));
  D3 a(R[2][1] - R[1][2], R[0][2] - R[2][0], R[1][0] - R[0][1]);
  if (length(a) > 1e-9) {
    axis = normalize(a);
    return;
  }
  if (angle < 1e-6) {
    axis = D3(0, 1, 0);
    angle = 0;
    return;
  }
  // a half turn: R = 2 a a^T - I
  int k = R[0][0] >= R[1][1] && R[0][0] >= R[2][2] ? 0 : R[1][1] >= R[2][2] ? 1 : 2;
  D3 v;
  v[k] = std::sqrt(std::max(0.0, (R[k][k] + 1) * 0.5));
  for (int i = 0; i < 3; i++)
    if (i != k) v[i] = R[i][k] / (2 * v[k]);
  axis = normalize(v);
  angle = kPi;
}
}  // namespace

D3 Move::turn(D3 v) const { return mulv(R, v); }
D3 Move::apply(D3 p) const { return pivot + shift + turn(p - pivot) * size; }

Move Move::then(const Move& b) const {
  // b(this(p)) = sb Rb (s R p + c) + cb, with c = pivot + shift - s R pivot
  Move o;
  mul3(b.R, R, o.R);
  o.size = b.size * size;
  o.pivot = pivot;
  D3 c = b.apply(apply(D3()));  // where 0 goes
  o.shift = c - o.pivot + mulv(o.R, o.pivot) * o.size;
  return o;
}
Move Move::inverse() const {
  Move o;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o.R[i][j] = R[j][i];
  o.size = 1.0 / size;
  // p = pivot + R^T (p' - pivot - shift) / s: about pivot + shift, moved back by -shift
  o.pivot = pivot + shift;
  o.shift = -shift;
  return o;
}
bool Move::mirrors() const { return det3(R) < 0; }
bool Move::identity(double eps) const {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if (std::fabs(R[i][j] - (i == j ? 1.0 : 0.0)) > eps) return false;
  return std::fabs(size - 1) <= eps && length(shift) <= eps;
}
bool Move::onGrid(int M[3][3], ivec3& origin) const {
  if (std::fabs(size - 1) > 1e-9) return false;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double v = R[i][j], r = std::round(v);
      if (std::fabs(v - r) > 1e-9 || std::fabs(r) > 1) return false;
      M[i][j] = (int)r;
    }
  D3 o = apply(D3(0.5, 0.5, 0.5)) - D3(0.5, 0.5, 0.5);
  for (int i = 0; i < 3; i++) {
    double r = std::round(o[i]);
    if (std::fabs(o[i] - r) > 1e-6) return false;
    origin[i] = (int)r;
  }
  return true;
}
Move Move::part(double f) const {
  if (f <= 0) {
    Move I;
    I.pivot = pivot;
    return I;
  }
  if (f >= 1 && !mirrors()) return *this;
  Move o;
  o.pivot = pivot;
  o.shift = shift * f;
  o.size = std::pow(size, f);
  double P[3][3];
  std::memcpy(P, R, sizeof P);
  const double Mx[3][3] = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  if (mirrors()) mul3(P, Mx, P);  // the turn part, the mirror after it (below)
  D3 axis;
  double angle;
  toAxisAngle(P, axis, angle);
  axisTurn(axis, angle * f, o.R);
  if (mirrors()) mul3(o.R, Mx, o.R);
  return o;
}
Move Move::by(D3 d) {
  Move m;
  m.shift = d;
  return m;
}
Move Move::turnAbout(D3 p, D3 axis, double deg) {
  Move m;
  m.pivot = p;
  axisTurn(normalize(axis), deg * kPi / 180.0, m.R);
  return m;
}
Move Move::mirrorAcross(D3 p, D3 n) {
  Move m;
  m.pivot = p;
  n = normalize(n);
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) m.R[i][j] = (i == j ? 1.0 : 0.0) - 2.0 * n[i] * n[j];
  for (auto& r : m.R)
    for (double& v : r)
      if (std::fabs(v - std::round(v)) < 1e-12) v = std::round(v);
  return m;
}
Move Move::sizeAbout(D3 p, double s) {
  Move m;
  m.pivot = p;
  m.size = s;
  return m;
}

// ---------------------------------------------------------------- stamps
namespace {
struct LayerKey {  // a whole block: its piece 0's cell and the layer with no piece
  ivec3 c;
  Layer l;
  bool operator==(const LayerKey& o) const { return c == o.c && l == o.l; }
};
struct LayerKeyHash {
  size_t operator()(const LayerKey& k) const {
    size_t h = IVec3Hash()(k.c);
    const uint16_t* w = reinterpret_cast<const uint16_t*>(&k.l);
    for (size_t i = 0; i < sizeof(Layer) / 2; i++) h = h * 1000003u ^ w[i];
    return h;
  }
};
static_assert(sizeof(Layer) % 2 == 0, "Layer hashing reads it as 16-bit words");

// a piece that fills its whole cell, unturned: a plain cube of its material (it looks the same: textures follow the
// world)
Layer plainIfWhole(Registry& reg, Layer l) {
  if (!l.xf) return l;
  const Xform& x = reg.xform(l.xf);
  if (x.mir() || x.q[0] || x.q[1] || x.q[2]) return l;
  if (!reg.shapeOf(l).cube) return l;
  l.model = (uint16_t)reg.modelFull;
  l.rot = 0;
  l.xf = 0;
  return l;
}
}  // namespace

void moveLayer(Registry& reg, ivec3 cell, const Layer& l0, bool fixed, const Move& m, std::vector<Placed>& out, Report* rep) {
  Layer l = l0;
  Xform x = l.xf ? reg.xform(l.xf) : Xform();
  const ivec3 c0 = cell - ivec3(x.piece[0], x.piece[1], x.piece[2]);
  std::memset(x.piece, 0, sizeof x.piece);
  const Orientation& O = orientation(l.rot % 24);
  double Od[3][3], Ot[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      Od[i][j] = O.m[i][j];
      Ot[j][i] = O.m[i][j];
    }
  // its middle, in voxels
  Affine A = layerAffine(l.rot % 24, x);
  vec3 c(8, 8, 8);
  D3 mid16(A.m[0][0] * c.x + A.m[0][1] * c.y + A.m[0][2] * c.z + A.t.x, A.m[1][0] * c.x + A.m[1][1] * c.y + A.m[1][2] * c.z + A.t.y,
           A.m[2][0] * c.x + A.m[2][1] * c.y + A.m[2][2] * c.z + A.t.z);
  D3 to = m.apply(D3(c0) + mid16 * (1.0 / 16));
  // the turn in the frame of its orientation: T = O^T R O Q (a mirroring move flips its mirror: T Mx is a turn again)
  float qf[3][3];
  quatToMatrix(x.q, qf);
  double Q[3][3], T[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) Q[i][j] = qf[i][j];
  mul3(Ot, m.R, T);
  mul3(T, Od, T);
  mul3(T, Q, T);
  bool mir = x.mir();
  if (m.mirrors()) {
    for (int i = 0; i < 3; i++) T[i][0] = -T[i][0];
    mir = !mir;
  }
  int sz = (int)std::lround(x.sz() * m.size);
  if (sz > MAX_XFORM_SIZE) {
    sz = MAX_XFORM_SIZE;
    if (rep) rep->tooBig++;
  }
  sz = std::max(sz, 1);
  const double s = sz / 16.0;
  // the cell nearest its middle, and what is left over as its offset (in the frame of its orientation)
  D3 lift0 = mulv(Od, D3(0, 8 * s - 8, 0));
  D3 base = to * 16 - D3(8, 8, 8) - lift0;
  ivec3 c1((int)std::floor(base.x / 16 + 0.5), (int)std::floor(base.y / 16 + 0.5), (int)std::floor(base.z / 16 + 0.5));
  D3 r = mulv(Ot, base - D3(c1) * 16);
  int off[3];
  for (int i = 0; i < 3; i++) off[i] = std::clamp((int)std::lround(r[i]), -127, 127);
  float Tf[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) Tf[i][j] = (float)T[i][j];
  Xform nx = PlacePad::build(Tf, mir, sz, off, MAX_XFORM_SIZE, 127);
  if (nx.sz() != sz) nx.setSz(sz);  // (build keeps a pad's smallest size; a block may be smaller)
  Layer b = l;
  b.xf = 0;
  for (const BuildPiece& pc : blockPieces(reg, &b, 1, nx, c1))
    for (int k = 0; k < pc.n; k++) out.push_back({pc.cell, plainIfWhole(reg, pc.l[k]), fixed});
  if (rep) rep->blocks++;
}

void merge(Registry& reg, std::vector<Placed>& in, Cells& out, Report* rep) {
  std::stable_sort(in.begin(), in.end(), [](const Placed& a, const Placed& b) {
    if (a.cell.y != b.cell.y) return a.cell.y < b.cell.y;
    if (a.cell.z != b.cell.z) return a.cell.z < b.cell.z;
    return a.cell.x < b.cell.x;
  });
  std::vector<std::pair<float, size_t>> order;
  for (size_t i = 0; i < in.size();) {
    size_t j = i;
    while (j < in.size() && in[j].cell == in[i].cell) j++;
    // the biggest first; the same layer twice once
    order.clear();
    for (size_t k = i; k < j; k++) {
      bool dup = false;
      for (auto& o : order) dup |= in[o.second].l == in[k].l;
      if (dup) continue;
      const Layer& l = in[k].l;
      float v = (!l.xf && reg.model(l.model).full) ? 2.0f : reg.shapeOf(l).volume;  // (a plain cube first)
      order.push_back({v, k});
    }
    std::stable_sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first > b.first; });
    Layer ls[MAX_LAYERS];
    int n = 0;
    bool fixed = false;
    if (!order.empty() && order[0].first >= 2.0f) {  // a plain cube: what else is here is inside it
      ls[n++] = in[order[0].second].l;
      fixed = in[order[0].second].fixed;
    } else {
      for (auto& o : order) {
        if (n == MAX_LAYERS) {
          if (rep) rep->merged++;
          continue;
        }
        ls[n++] = in[o.second].l;
        fixed |= in[o.second].fixed;
      }
    }
    if (n) {
      out.push_back({in[i].cell, reg.withFixed(reg.internLayers(ls, n), fixed)});
      if (rep) rep->cells++;
    }
    i = j;
  }
}

void stamp(Registry& reg, const Cells& src, const std::vector<Move>& moves, How how, Cells& out, Report* rep) {
  out.clear();
  if (src.empty() || moves.empty()) return;
  std::vector<Placed> placed;
  std::unordered_map<ivec3, uint32_t, IVec3Hash> at;  // (stepped: the source by cell)
  ivec3 lo = src[0].first, hi = src[0].first;
  for (auto& c : src) {
    for (int i = 0; i < 3; i++) {
      lo[i] = std::min(lo[i], c.first[i]);
      hi[i] = std::max(hi[i], c.first[i]);
    }
  }
  for (const Move& m : moves) {
    int M[3][3];
    ivec3 origin;
    if (m.onGrid(M, origin)) {  // exact on the grid: the cells move, the blocks turn with them
      cmd::GridMap G;
      std::memcpy(G.m, M, sizeof M);
      cmd::StateMap sm(reg, G);
      for (auto& c : src) {
        if (!c.second) continue;
        uint32_t s = sm(c.second);
        const BlockState& b = reg.state(s);
        ivec3 to = G.apply(c.first) + origin;
        for (int k = 0; k < b.n; k++) placed.push_back({to, b.l[k], b.fixed});
        if (rep) rep->blocks++;
      }
      continue;
    }
    if (how == How::Exact) {
      std::unordered_set<LayerKey, LayerKeyHash> seen;  // a bigger block several cells hold pieces of: once
      for (auto& c : src) {
        if (!c.second) continue;
        const BlockState& b = reg.state(c.second);
        for (int k = 0; k < b.n; k++) {
          Layer l = b.l[k];
          if (l.xf) {  // (piece 0 too: the block is moved once, from whichever piece comes first)
            Xform x = reg.xform(l.xf);
            LayerKey key;
            key.c = c.first - ivec3(x.piece[0], x.piece[1], x.piece[2]);
            std::memset(x.piece, 0, sizeof x.piece);
            key.l = l;
            key.l.xf = x.identity() ? 0 : reg.internXform(x);
            if (!seen.insert(key).second) continue;
          }
          moveLayer(reg, c.first, l, b.fixed, m, placed, rep);
        }
      }
      continue;
    }
    // stepped: every cell the moved box reaches takes what lands on its middle (nothing left out, nothing twice)
    if (at.empty())
      for (auto& c : src)
        if (c.second) at[c.first] = c.second;
    // the nearest quarter turn (or mirror) to R, for the blocks' own turns
    cmd::GridMap G;
    {
      bool used[3] = {false, false, false};
      for (int j = 0; j < 3; j++) {
        int best = -1;
        for (int i = 0; i < 3; i++)
          if (!used[i] && (best < 0 || std::fabs(m.R[i][j]) > std::fabs(m.R[best][j]))) best = i;
        used[best] = true;
        for (int i = 0; i < 3; i++) G.m[i][j] = i == best ? (m.R[i][j] < 0 ? -1 : 1) : 0;
      }
    }
    cmd::StateMap sm(reg, G);
    D3 a(1e300, 1e300, 1e300), b(-1e300, -1e300, -1e300);
    for (int k = 0; k < 8; k++) {
      D3 p((k & 1) ? hi.x + 1 : lo.x, (k & 2) ? hi.y + 1 : lo.y, (k & 4) ? hi.z + 1 : lo.z);
      D3 q = m.apply(p);
      for (int i = 0; i < 3; i++) {
        a[i] = std::min(a[i], q[i]);
        b[i] = std::max(b[i], q[i]);
      }
    }
    Move inv = m.inverse();
    ivec3 dlo((int)std::floor(a.x), (int)std::floor(a.y), (int)std::floor(a.z));
    ivec3 dhi((int)std::ceil(b.x) - 1, (int)std::ceil(b.y) - 1, (int)std::ceil(b.z) - 1);
    for (int z = dlo.z; z <= dhi.z; z++)
      for (int y = dlo.y; y <= dhi.y; y++)
        for (int x = dlo.x; x <= dhi.x; x++) {
          D3 p = inv.apply(D3(x + 0.5, y + 0.5, z + 0.5));
          ivec3 sc((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
          auto it = at.find(sc);
          if (it == at.end()) continue;
          uint32_t s = sm(it->second);
          const BlockState& bs = reg.state(s);
          for (int k = 0; k < bs.n; k++) placed.push_back({ivec3(x, y, z), bs.l[k], bs.fixed});
          if (rep) rep->blocks++;
        }
  }
  merge(reg, placed, out, rep);
}

// ---------------------------------------------------------------- curves
// the smallest turn taking unit a to unit b
void turnFromTo(D3 a, D3 b, double R[3][3]) {
  D3 k = cross(a, b);
  double s2 = dot(k, k), c = dot(a, b);
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) R[i][j] = i == j ? 1.0 : 0.0;
  if (s2 < 1e-24) return;  // (the same way: no turn; laid along an axis, a line never needs a half turn)
  double K[3][3] = {{0, -k.z, k.y}, {k.z, 0, -k.x}, {-k.y, k.x, 0}};
  double f = (1 - c) / s2;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double kk = 0;
      for (int m = 0; m < 3; m++) kk += K[i][m] * K[m][j];
      R[i][j] += K[i][j] + kk * f;
    }
}
// Catmull-Rom through the points (uniform; at the ends it goes on as the parabola through the last three points
// would, so three points on a circle make a round arc, not straight ends with a bend between; two: a straight
// line), sampled at most `spacing` apart
std::vector<D3> curveThrough(const std::vector<D3>& p, double spacing) {
  std::vector<D3> out;
  if (p.empty()) return out;
  out.push_back(p[0]);
  for (size_t i = 0; i + 1 < p.size(); i++) {
    D3 p1 = p[i], p2 = p[i + 1];
    D3 p0 = i ? p[i - 1] : i + 2 < p.size() ? p1 * 3 - p2 * 3 + p[i + 2] : p1 * 2 - p2;
    D3 p3 = i + 2 < p.size() ? p[i + 2] : i ? p2 * 3 - p1 * 3 + p[i - 1] : p2 * 2 - p1;
    // (a curve bows out: sample by a generous guess at its length)
    double len = length(p2 - p1) + 0.5 * (length(p1 - p0) + length(p3 - p2)) * 0.25;
    int m = std::max(1, (int)std::ceil(len / spacing));
    for (int k = 1; k <= m; k++) {
      double t = (double)k / m, t2 = t * t, t3 = t2 * t;
      D3 c = (p1 * 2 + (p2 - p0) * t + (p0 * 2 - p1 * 5 + p2 * 4 - p3) * t2 + (p1 * 3 - p0 - p2 * 3 + p3) * t3) * 0.5;
      out.push_back(c);
    }
  }
  return out;
}
// points along a polyline every `gap` or less of its length (both ends in), with the way it goes there
void alongPolyline(const std::vector<D3>& line, double gap, std::vector<D3>& at, std::vector<D3>& way) {
  at.clear();
  way.clear();
  if (line.empty()) return;
  std::vector<double> acc(line.size(), 0.0);
  for (size_t i = 1; i < line.size(); i++) acc[i] = acc[i - 1] + length(line[i] - line[i - 1]);
  double L = acc.back();
  auto dirAt = [&](size_t seg) {
    // the segment's way (a zero-length one: its neighbours')
    for (size_t k = seg; k + 1 < line.size(); k++)
      if (length(line[k + 1] - line[k]) > 1e-9) return normalize(line[k + 1] - line[k]);
    for (size_t k = seg; k > 0; k--)
      if (length(line[k] - line[k - 1]) > 1e-9) return normalize(line[k] - line[k - 1]);
    return D3(1, 0, 0);
  };
  if (L < 1e-9) {
    at.push_back(line[0]);
    way.push_back(dirAt(0));
    return;
  }
  int n = (int)std::ceil(L / gap - 1e-9) + 1;
  size_t seg = 0;
  for (int i = 0; i < n; i++) {
    double s = L * i / (n - 1);
    while (seg + 2 < line.size() && acc[seg + 1] < s) seg++;
    double sl = acc[seg + 1] - acc[seg];
    double f = sl > 1e-12 ? std::clamp((s - acc[seg]) / sl, 0.0, 1.0) : 0.0;
    at.push_back(line[seg] + (line[seg + 1] - line[seg]) * f);
    // the way: the chord across a little of the curve around it (a sampled curve's corners smoothed)
    D3 w = dirAt(seg);
    if (seg > 0 && f < 0.5) w = normalize(w + dirAt(seg - 1) * (0.5 - f));
    if (seg + 2 < line.size() && f > 0.5) w = normalize(w + dirAt(seg + 1) * (f - 0.5));
    way.push_back(w);
  }
}

// ---------------------------------------------------------------- repeats
int instances(const Repeat& r) {
  switch (r.kind) {
    case Repeat::Mirror: return 1 << std::clamp(r.planes, 0, 3);
    case Repeat::Array:
    case Repeat::Radial: return std::clamp(r.count, 1, kMaxRepeatCount);
  }
  return 1;
}

std::vector<Move> pathMoves(const std::vector<D3>& path, int count, bool follow) {
  std::vector<Move> out;
  count = std::max(1, count);
  out.push_back(Move());
  if (path.size() < 2 || count == 1) return out;
  const std::vector<D3> line = path.size() > 2 ? curveThrough(path, 0.1) : path;
  std::vector<double> acc(line.size(), 0.0);
  for (size_t i = 1; i < line.size(); i++) acc[i] = acc[i - 1] + length(line[i] - line[i - 1]);
  const double L = acc.back();
  // the way at a point of the line: its segment's, blended with the next one's past its middle
  auto wayAt = [&](size_t seg, double f) {
    auto dir = [&](size_t k) {
      for (size_t j = k; j + 1 < line.size(); j++)
        if (length(line[j + 1] - line[j]) > 1e-9) return normalize(line[j + 1] - line[j]);
      for (size_t j = std::min(k, line.size() - 1); j > 0; j--)
        if (length(line[j] - line[j - 1]) > 1e-9) return normalize(line[j] - line[j - 1]);
      return D3(1, 0, 0);
    };
    D3 w = dir(seg);
    if (seg > 0 && f < 0.5) w = normalize(w + dir(seg - 1) * (0.5 - f));
    if (seg + 2 < line.size() && f > 0.5) w = normalize(w + dir(seg + 1) * (f - 0.5));
    return w;
  };
  const D3 w0 = wayAt(0, 0);
  size_t seg = 0;
  for (int i = 1; i < count; i++) {
    const double s = L * i / (count - 1);
    while (seg + 2 < line.size() && acc[seg + 1] < s) seg++;
    const double sl = acc[seg + 1] - acc[seg];
    const double f = sl > 1e-12 ? std::clamp((s - acc[seg]) / sl, 0.0, 1.0) : 0.0;
    const D3 at = line[seg] + (line[seg + 1] - line[seg]) * f;
    Move m;
    m.pivot = line[0];
    m.shift = at - line[0];
    if (follow) turnFromTo(w0, wayAt(seg, f), m.R);
    out.push_back(m);
  }
  return out;
}

std::vector<Move> expand(const std::vector<Repeat>& chain, std::vector<Move> moves) {
  for (const Repeat& r : chain) {
    std::vector<Move> inst;  // each repeat's instances (the first is "as it is")
    switch (r.kind) {
      case Repeat::Mirror: {
        inst.push_back(Move());
        for (int p = 0; p < std::clamp(r.planes, 0, 3); p++) {
          Move mm = Move::mirrorAcross(r.point, r.normal[p]);
          size_t n = inst.size();
          for (size_t i = 0; i < n; i++) inst.push_back(inst[i].then(mm));
        }
        break;
      }
      case Repeat::Array: {
        if (r.path.size() >= 2) {
          inst = pathMoves(r.path, std::clamp(r.count, 1, kMaxRepeatCount), r.follow);
          break;
        }
        Move cur;
        for (int i = 0; i < std::clamp(r.count, 1, kMaxRepeatCount); i++) {
          inst.push_back(cur);
          cur = cur.then(r.step);
        }
        break;
      }
      case Repeat::Radial: {
        int n = std::clamp(r.count, 1, kMaxRepeatCount);
        for (int i = 0; i < n; i++) inst.push_back(Move::turnAbout(r.point, r.normal[0], 360.0 * i / n));
        break;
      }
    }
    std::vector<Move> next;
    next.reserve(moves.size() * inst.size());
    for (const Move& i : inst)
      for (const Move& m : moves) next.push_back(m.then(i));
    moves = std::move(next);
  }
  return moves;
}

std::vector<Move> copies(const Move& ghost, int n) {
  std::vector<Move> out;
  if (n > 0) {
    for (int i = 1; i <= n; i++) out.push_back(ghost.part((double)i / n));
  } else if (n < 0) {
    Move cur = ghost;
    for (int i = 0; i < -n; i++) {
      out.push_back(cur);
      cur = cur.then(ghost);
    }
  }
  return out;
}

// ---------------------------------------------------------------- limits
Limits Limits::creative() { return Limits(); }
Limits Limits::survivalReach() {
  Limits L;
  L.survival = true;
  L.reach = 15;  // 5 m
  L.maxSide = 32;
  L.maxCells = 1024;
  L.maxCopies = 8;
  L.maxSel = 32;
  L.farReach = L.noClip = L.airAnywhere = false;
  return L;
}
void ActionSize::add(ivec3 c) {
  if (!any) {
    lo = hi = c;
    any = true;
  } else
    for (int i = 0; i < 3; i++) {
      lo[i] = std::min(lo[i], c[i]);
      hi[i] = std::max(hi[i], c[i]);
    }
  cells++;
}
double cellReach(vec3 eye, ivec3 c) {
  double s = 0;
  for (int i = 0; i < 3; i++) {
    const double q = std::clamp((double)eye[i], (double)c[i], (double)c[i] + 1.0) - (double)eye[i];
    s += q * q;
  }
  return std::sqrt(s);
}

ActionSize measure(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 eye, int copies) {
  ActionSize a;
  a.copies = copies;
  for (auto& e : cells) {
    a.add(e.first);
    a.farthest = std::max(a.farthest, cellReach(eye, e.first));
  }
  return a;
}

std::string check(const Limits& L, const ActionSize& a) {
  auto num = [](double v) { return std::to_string((long long)std::llround(v)); };
  if (a.farthest > L.reach + 1e-6) return "out of reach: " + num(L.reach) + " voxels at most";
  if (L.maxCopies > 0 && a.copies > L.maxCopies) return num(L.maxCopies) + " copies at most";
  if (L.maxCells > 0 && a.cells > L.maxCells) return num((double)L.maxCells) + " blocks at most at once";
  if (L.maxSide > 0 && a.any)
    for (int i = 0; i < 3; i++)
      if (a.hi[i] - a.lo[i] + 1 > L.maxSide) return num(L.maxSide) + " voxels at most";
  if (L.maxSel > 0 && a.selecting)
    for (int i = 0; i < 3; i++)
      if (a.selHi[i] - a.selLo[i] + 1 > L.maxSel) return "a selection of " + num(L.maxSel) + " voxels a side at most";
  return "";
}

}  // namespace build
