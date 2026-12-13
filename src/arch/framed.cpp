#include "arch/framed.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include "arch/archfit.h"
#include "arch/columnfit.h"
#include "arch/profilefit.h"
#include "game/placepad.h"

// The frame. A framed builder's block turn maps its model's point p (1/16, its own frame) to s W p + (where it stands),
// W its turn (det -1 when mirrored) and s its size. A group takes the turn of one of its builders (the first by cell)
// as its frame W, the size sigma of its builders over the builder's own size, and that builder's centre X0 as the
// centre of the local cell 0: the local point x (1/16 voxel, the upright group's world) is the world point
// X0 + sigma W (x - 8). Each builder is in the local cell p with X = X0 + 16 sigma W p, turned by W^T V (a quarter
// turn about the vertical, V its own turn). What the upright group builds there, each block's local map A (A.m p +
// A.t from its cell's corner 16 c), goes to the world as sigma W A.m and X0 + sigma W (16 c + A.t - 8): written again
// as a block turn (its orientation the nearest of the 24, the rest its turn; its size; its cell the one nearest its
// centre, the rest its offset).

namespace {

using Get = std::function<uint32_t(ivec3)>;
constexpr int MAX_MEMBERS = 2048;  // the most builders in a group
constexpr float TOL = 3.0f;        // 1/16 voxel: how far a builder's centre may be from where its group has it
constexpr int REACH = 48;          // cells: how far round a built piece its builders are looked for, at most

enum class Kind { None, Arch, Column, Profile };
Kind kindOf(const ModelDef& m) {
  if (m.archPart == (uint8_t)ArchPart::Builder) return Kind::Arch;
  if (m.colPart == (uint8_t)ColPart::Builder) return Kind::Column;
  if (m.profPart == (uint8_t)ProfPart::Builder) return Kind::Profile;
  return Kind::None;
}

struct M3 {
  float a[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};
M3 mul(const M3& x, const M3& y) {
  M3 o;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o.a[i][j] = x.a[i][0] * y.a[0][j] + x.a[i][1] * y.a[1][j] + x.a[i][2] * y.a[2][j];
  return o;
}
M3 tr(const M3& x) {
  M3 o;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o.a[i][j] = x.a[j][i];
  return o;
}
vec3 mulv(const M3& x, vec3 v) {
  return vec3(x.a[0][0] * v.x + x.a[0][1] * v.y + x.a[0][2] * v.z, x.a[1][0] * v.x + x.a[1][1] * v.y + x.a[1][2] * v.z,
              x.a[2][0] * v.x + x.a[2][1] * v.y + x.a[2][2] * v.z);
}
float det(const M3& x) {
  const float(&m)[3][3] = x.a;
  return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
         m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}
M3 ofRot(int rot) {
  const Orientation& o = orientation(rot);
  M3 r;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.a[i][j] = (float)o.m[i][j];
  return r;
}
// the axis a vector is nearest to (its largest component, with its sign)
ivec3 axisOf(vec3 v) {
  int k = 0;
  for (int i = 1; i < 3; i++)
    if (std::fabs(v[i]) > std::fabs(v[k])) k = i;
  ivec3 e(0, 0, 0);
  e[k] = v[k] < 0 ? -1 : 1;
  return e;
}
// The face of a cube (centre c, half size h, in its own axes) the line through p along d comes in by, going back
// along d from p: the face the one who tapped saw (a point inside its shape, through an opening in it, may be nearer
// another face). Without a way (d zero) the face p is nearest.
ivec3 entryFace(vec3 p, vec3 d, vec3 c, float h) {
  const vec3 o = (p - c) / h;
  if (!(length(d) > 1e-6f)) return axisOf(o);
  float best = -1e30f;
  ivec3 e = axisOf(o);
  for (int a = 0; a < 3; a++) {
    if (std::fabs(d[a]) < 1e-6f) continue;
    const float t = ((d[a] > 0 ? -1.0f : 1.0f) - o[a]) / d[a];  // (where it crosses that face's plane)
    if (t > best) {
      best = t;
      e = ivec3(0, 0, 0);
      e[a] = d[a] > 0 ? -1 : 1;
    }
  }
  return e;
}
ivec3 cellOf(vec3 p) {  // (1/16 voxel: the cell the point is in)
  return ivec3((int)std::floor(p.x / 16.0f), (int)std::floor(p.y / 16.0f), (int)std::floor(p.z / 16.0f));
}

ivec3 pieceOf(const Registry& reg, const Layer& l) {
  if (!l.xf) return ivec3(0, 0, 0);
  const Xform& x = reg.xform(l.xf);
  return ivec3(x.piece[0], x.piece[1], x.piece[2]);
}
Xform xfOf(const Registry& reg, const Layer& l) {
  Xform x = l.xf ? reg.xform(l.xf) : Xform();
  memset(x.piece, 0, sizeof x.piece);
  return x;
}
Layer whole(Registry& reg, const Layer& l) {  // (the layer of its block's piece 0)
  if (!l.xf) return l;
  const Xform x = xfOf(reg, l);
  Layer o = l;
  o.xf = x.identity() ? 0 : reg.internXform(x);
  return o;
}
// what is loose in a cell (air, water, fire, a grass tuft): a block placed there takes its place
bool loose(const Registry& reg, uint32_t s) {
  if (!s) return true;
  const BlockState& b = reg.state(s);
  if (b.physics == Physics::Liquid || b.physics == Physics::Gas || b.physics == Physics::Fire) return true;
  return b.n == 1 && !(b.flags & SF_COLLIDE) && reg.model(b.l[0].model).rule == PlaceRule::Random4;
}
// the same layer within what working it out again on another machine may change (a unit of its turn, its offset)
bool similar(const Registry& reg, const Layer& a, const Layer& b) {
  if (a == b) return true;
  if (a.model != b.model || a.rot != b.rot || !a.sameMaterial(b) || !a.xf || !b.xf) return false;
  const Xform &x = reg.xform(a.xf), &y = reg.xform(b.xf);
  if (x.mir() != y.mir() || std::abs(x.sz() - y.sz()) > 1 || memcmp(x.piece, y.piece, sizeof x.piece)) return false;
  for (int i = 0; i < 4; i++)
    if (std::abs(x.q[i] - y.q[i]) > 8) return false;
  for (int i = 0; i < 3; i++)
    if (std::abs(x.off[i] - y.off[i]) > 1) return false;
  return true;
}

// where a block turn is: its turn (without its size), its size, its centre (1/16 voxel from the world's origin)
struct Place {
  M3 W;
  float s = 1;
  vec3 X;
};
Place placeOf(const Registry& reg, const Layer& l, ivec3 own) {
  const Xform x = xfOf(reg, l);
  const Affine A = layerAffine(l.rot % 24, x);
  Place P;
  P.s = x.sz() / 16.0f;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) P.W.a[i][j] = A.m[i][j] / P.s;
  M3 Am;
  memcpy(Am.a, A.m, sizeof Am.a);
  P.X = own.f() * 16.0f + mulv(Am, vec3(8, 8, 8)) + A.t;
  return P;
}
// the quarter turn about the vertical that takes the frame W to the turn V (V = W Y), -1 if there is none
int yawIn(const M3& W, const M3& V) {
  const M3 Q = mul(tr(W), V);
  const int r = nearestRot(Q.a);
  const Orientation& o = orientation(r);
  if (o.m[1][1] != 1) return -1;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if (std::fabs((float)o.m[i][j] - Q.a[i][j]) > 0.02f) return -1;
  return r;
}
// a builder's layer with its centre at Y (1/16 voxel): its own cell the one Y is in, its offset the rest
bool centreAt(Registry& reg, Layer& l, vec3 Y, ivec3& own) {
  Xform x = xfOf(reg, l);
  const M3 O = ofRot(l.rot % 24);
  const float s = x.sz() / 16.0f;
  own = cellOf(Y);
  // X = 16 own + 8 + O (off + (0, 8s - 8, 0))
  const vec3 d = mulv(tr(O), Y - own.f() * 16.0f - vec3(8, 8, 8)) - vec3(0, 8 * s - 8, 0);
  for (int i = 0; i < 3; i++) {
    const long v = std::lround(d[i]);
    if (v < -127 || v > 127) return false;
    x.off[i] = (int8_t)v;
  }
  l.xf = x.identity() ? 0 : reg.internXform(x);
  return true;
}
// a framed builder's pieces (its own first; kept there even where nothing of it is drawn, so it can be found)
std::vector<BuildPiece> framedPieces(Registry& reg, const Layer& l, ivec3 own) {
  Layer b = l;
  b.xf = 0;
  std::vector<BuildPiece> ps = blockPieces(reg, &b, 1, xfOf(reg, l), own);
  if (!ps.empty() && ps[0].n == 0) {
    Xform x = xfOf(reg, l);
    Layer k = l;
    k.xf = x.identity() ? 0 : reg.internXform(x);
    ps[0].l[ps[0].n++] = reg.canonical(k);
  }
  return ps;
}
// the framed builders and markers in the cells round a point (their own pieces)
template <class F>
void anchorsNear(Registry& reg, const Get& get, vec3 Y, F&& fn) {
  const ivec3 c = cellOf(Y);
  for (int dz = -1; dz <= 1; dz++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        const ivec3 q = c + ivec3(dx, dy, dz);
        const uint32_t s = get(q);
        if (!s) continue;
        const BlockState& b = reg.state(s);
        for (int i = 0; i < b.n; i++) {
          const Twin k = framedKind(reg, b.l[i]);
          if ((k == Twin::Framed || k == Twin::Marker) && pieceOf(reg, b.l[i]) == ivec3(0, 0, 0)) fn(q, b.l[i]);
        }
      }
}

struct Member {
  ivec3 own;          // its own cell
  Layer l;            // its layer there: a framed builder's own piece, or a marker
  Place P;
  ivec3 p{0, 0, 0};   // its cell in the group's frame
  int rot = 0;        // its turn there (about the vertical)
};
struct Group {
  int base = -1;
  Kind kind = Kind::None;
  Layer mat;
  float sigma = 1, s = 1;  // (s: the builders' block size)
  M3 W;
  vec3 X0;
  std::vector<Member> ms;
  std::vector<int> idx;  // (each member's index in the group it was split from)
};
float naturalOf(const Registry& reg, int model) { return reg.model(model).natural; }

// The frame from the member first by cell, the members in order
void canon(Group& g) {
  if (g.ms.empty()) return;
  auto before = [](const Member& a, const Member& b) {
    if (a.own != b.own) return a.own.x != b.own.x ? a.own.x < b.own.x : a.own.y != b.own.y ? a.own.y < b.own.y : a.own.z < b.own.z;
    return a.P.X.x != b.P.X.x ? a.P.X.x < b.P.X.x : a.P.X.y != b.P.X.y ? a.P.X.y < b.P.X.y : a.P.X.z < b.P.X.z;
  };
  size_t r = 0;
  for (size_t i = 1; i < g.ms.size(); i++)
    if (before(g.ms[i], g.ms[r])) r = i;
  g.W = g.ms[r].P.W;
  g.X0 = g.ms[r].P.X;
  const M3 Wt = tr(g.W);
  for (Member& m : g.ms) {
    const vec3 d = mulv(Wt, m.P.X - g.X0) / (16.0f * g.sigma);
    m.p = ivec3((int)std::lround(d.x), (int)std::lround(d.y), (int)std::lround(d.z));
    m.rot = std::max(0, yawIn(g.W, m.P.W));
  }
  std::vector<int> order(g.ms.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
  std::sort(order.begin(), order.end(), [&](int a, int b) {
    const ivec3 &p = g.ms[a].p, &q = g.ms[b].p;
    return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z < q.z;
  });
  std::vector<Member> ms;
  std::vector<int> idx;
  for (int i : order) {
    ms.push_back(g.ms[i]);
    idx.push_back(g.idx.empty() ? i : g.idx[i]);
  }
  g.ms = std::move(ms);
  g.idx = std::move(idx);
}

// The group of framed builders joined to the one whose own piece l is in `own`: each against the next along the
// turned axes, its size apart, turned alike (but for quarter turns about their up) and of one size
bool gather(Registry& reg, const Get& get, ivec3 own, const Layer& l, Group& g) {
  g = Group();
  g.base = framedBase(reg, l);
  if (g.base < 0) return false;
  g.kind = kindOf(reg.model(g.base));
  g.mat = l;
  Member m0;
  m0.own = own;
  m0.l = l;
  m0.P = placeOf(reg, l, own);
  g.s = m0.P.s;
  g.sigma = m0.P.s * 16.0f / naturalOf(reg, g.base);
  const M3 W = m0.P.W;
  g.ms.push_back(m0);
  std::unordered_map<ivec3, int, IVec3Hash> at;
  at[ivec3(0, 0, 0)] = 0;
  for (size_t i = 0; i < g.ms.size() && g.ms.size() < (size_t)MAX_MEMBERS; i++)
    for (int f = 0; f < 6; f++) {
      const ivec3 p = g.ms[i].p + DIRS[f];
      if (at.count(p)) continue;
      const vec3 Y = g.ms[i].P.X + mulv(W, DIRS[f].f()) * (16.0f * g.sigma);
      bool ok = false;
      Member found;
      anchorsNear(reg, get, Y, [&](ivec3 c, const Layer& L) {
        if (ok || framedBase(reg, L) != g.base || !L.sameMaterial(g.mat)) return;
        const Place P = placeOf(reg, L, c);
        if (std::fabs(P.s - g.s) > 1e-3f || length(P.X - Y) > TOL || yawIn(W, P.W) < 0) return;
        found.own = c;
        found.l = L;
        found.P = P;
        found.p = p;
        ok = true;
      });
      if (!ok) continue;
      at[p] = (int)g.ms.size();
      g.ms.push_back(found);
    }
  canon(g);
  return true;
}

// The groups the members of g but one (skip) make: each joined set of them, its own frame
std::vector<Group> parts(const Group& g, int skip) {
  std::unordered_map<ivec3, int, IVec3Hash> at;
  for (size_t i = 0; i < g.ms.size(); i++)
    if ((int)i != skip) at[g.ms[i].p] = (int)i;
  std::vector<char> done(g.ms.size(), 0);
  std::vector<Group> out;
  for (size_t i = 0; i < g.ms.size(); i++) {
    if ((int)i == skip || done[i]) continue;
    Group h = g;
    h.ms.clear();
    h.idx.clear();
    std::vector<int> todo{(int)i};
    done[i] = 1;
    for (size_t k = 0; k < todo.size(); k++) {
      const int j = todo[k];
      h.ms.push_back(g.ms[j]);
      h.idx.push_back(g.idx.empty() ? j : g.idx[j]);
      for (int f = 0; f < 6; f++) {
        auto it = at.find(g.ms[j].p + DIRS[f]);
        if (it != at.end() && !done[it->second]) {
          done[it->second] = 1;
          todo.push_back(it->second);
        }
      }
    }
    canon(h);
    out.push_back(std::move(h));
  }
  return out;
}

// One block of the upright build (its layer of piece 0, its cell there) as it stands in the world: its pieces
bool toWorld(Registry& reg, const Group& g, ivec3 c, const Layer& l, std::vector<std::pair<ivec3, Layer>>& out) {
  const Affine A = layerAffine(l.rot % 24, xfOf(reg, l));
  M3 Am;
  memcpy(Am.a, A.m, sizeof Am.a);
  M3 M = mul(g.W, Am);
  for (auto& row : M.a)
    for (float& v : row) v *= g.sigma;
  const vec3 T = g.X0 + mulv(g.W, c.f() * 16.0f + A.t - vec3(8, 8, 8)) * g.sigma;
  const vec3 Xc = mulv(M, vec3(8, 8, 8)) + T;
  const float d = det(M);
  const bool mir = d < 0;
  const float s = std::cbrt(std::fabs(d));
  if (!(s > 1e-3f)) return false;
  M3 N;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) N.a[i][j] = M.a[i][j] / s * (mir && j == 0 ? -1.0f : 1.0f);
  const int rot = nearestRot(N.a);
  const M3 O = ofRot(rot);
  const M3 R = mul(tr(O), N);
  const int sz = (int)std::lround(16.0f * s);
  if (sz < 1 || sz > MAX_XFORM_SIZE) return false;
  const vec3 Y = Xc - vec3(8, 8, 8) - mulv(O, vec3(0, 8.0f * sz / 16.0f - 8, 0));
  const ivec3 a = cellOf(Y + vec3(8, 8, 8));
  const vec3 dl = mulv(tr(O), Y - a.f() * 16.0f);
  int off[3];
  for (int i = 0; i < 3; i++) {
    const long v = std::lround(dl[i]);
    if (v < -127 || v > 127) return false;
    off[i] = (int)v;
  }
  const Xform xw = PlacePad::build(R.a, mir, sz, off, MAX_XFORM_SIZE, 127);
  Layer lw = l;
  const int tm = reg.twin(l.model, Twin::Built);
  if (tm < 0) return false;
  lw.model = (uint16_t)tm;
  lw.rot = (uint8_t)rot;
  lw.xf = 0;
  for (const BuildPiece& pc : blockPieces(reg, &lw, 1, xw, a))
    for (int k = 0; k < pc.n; k++) out.push_back({pc.cell, pc.l[k]});
  return true;
}

struct Built {
  bool ok = true;
  std::string why;
  std::vector<char> built;                           // (each member: whether it went into the build)
  std::vector<std::pair<ivec3, Layer>> pieces;       // (the build's pieces in the world)
};
// What a group builds: the upright group of its builders built in its own frame, turned and sized into the world
Built buildGroup(Registry& reg, const Group& g) {
  Built r;
  r.built.assign(g.ms.size(), 0);
  if (g.kind == Kind::None) return r;
  std::unordered_map<ivec3, uint32_t, IVec3Hash> V, init;
  const Xform nat = reg.withNatural(g.base, Xform());
  for (const Member& m : g.ms) {
    Layer b = g.mat;
    b.model = (uint16_t)g.base;
    b.rot = (uint8_t)m.rot;
    b.xf = nat.identity() ? 0 : reg.internXform(nat);
    V[m.p] = init[m.p] = reg.internLayers(&b, 1);
  }
  const Get vget = [&](ivec3 c) {
    auto it = V.find(c);
    return it == V.end() ? 0u : it->second;
  };
  for (const Member& m : g.ms) {
    if (vget(m.p) != init[m.p]) continue;  // (built already, with another)
    std::vector<std::pair<ivec3, uint32_t>> sets;
    std::string w;
    switch (g.kind) {
      case Kind::Arch: sets = archBuild(reg, vget, m.p, &w); break;
      case Kind::Column: sets = columnBuild(reg, vget, m.p, ColumnChange::Placed); break;
      case Kind::Profile: sets = profileBuild(reg, vget, m.p, ProfileChange::Placed); break;
      default: break;
    }
    if (!w.empty()) r.why = w;
    for (auto& e : sets) {
      if (e.second) V[e.first] = e.second;
      else V.erase(e.first);
    }
  }
  std::unordered_map<ivec3, int, IVec3Hash> memberAt;
  bool any = false;
  for (size_t i = 0; i < g.ms.size(); i++) {
    memberAt[g.ms[i].p] = (int)i;
    r.built[i] = vget(g.ms[i].p) != init[g.ms[i].p];
    any = any || r.built[i];
  }
  if (!any) return r;
  // the blocks built (each once: its piece 0's layer and cell), in order
  struct Block { ivec3 c; Layer l; };
  std::vector<Block> blocks;
  for (auto& e : V) {
    auto mi = memberAt.find(e.first);
    if (!e.second || (mi != memberAt.end() && !r.built[mi->second])) continue;
    const BlockState& b = reg.state(e.second);
    for (int k = 0; k < b.n; k++) blocks.push_back({e.first - pieceOf(reg, b.l[k]), whole(reg, b.l[k])});
  }
  std::sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) {
    if (a.c != b.c) return a.c.x != b.c.x ? a.c.x < b.c.x : a.c.y != b.c.y ? a.c.y < b.c.y : a.c.z < b.c.z;
    return memcmp(&a.l, &b.l, sizeof(Layer)) < 0;
  });
  blocks.erase(std::unique(blocks.begin(), blocks.end(),
                           [](const Block& a, const Block& b) { return a.c == b.c && a.l == b.l; }),
               blocks.end());
  for (const Block& b : blocks)
    if (!toWorld(reg, g, b.c, b.l, r.pieces)) {
      r = Built();
      r.ok = false;
      r.built.assign(g.ms.size(), 0);
      r.why = "Too big to build at this size: a piece would be over " + std::to_string(MAX_XFORM_SIZE / 16) + " blocks";
      return r;
    }
  return r;
}

// The group whose build holds the built piece l of cell: its builders are found round the piece's block
bool groupOfBuilt(Registry& reg, const Get& get, ivec3 cell, const Layer& l, Group& out) {
  const ivec3 own = cell - pieceOf(reg, l);
  ivec3 lo, hi;
  reg.blockCells(l, lo, hi);
  lo = own + lo - ivec3(2, 2, 2);
  hi = own + hi + ivec3(2, 2, 2);
  for (int a = 0; a < 3; a++) {
    lo[a] = std::max(lo[a], cell[a] - REACH);
    hi[a] = std::min(hi[a], cell[a] + REACH);
  }
  struct Seen { ivec3 own; Layer l; };
  std::vector<Seen> tried;
  auto triedHas = [&](ivec3 c, const Layer& L) {
    for (const Seen& s : tried)
      if (s.own == c && s.l == L) return true;
    return false;
  };
  for (int z = lo.z; z <= hi.z; z++)
    for (int y = lo.y; y <= hi.y; y++)
      for (int x = lo.x; x <= hi.x; x++) {
        const ivec3 c(x, y, z);
        const uint32_t s = get(c);
        if (!s) continue;
        const BlockState& b = reg.state(s);
        for (int i = 0; i < b.n; i++) {
          const Layer L = b.l[i];
          const Twin k = framedKind(reg, L);
          if ((k != Twin::Framed && k != Twin::Marker) || pieceOf(reg, L) != ivec3(0, 0, 0) || !L.sameMaterial(l) ||
              triedHas(c, L))
            continue;
          Group g;
          if (!gather(reg, get, c, L, g)) continue;
          for (const Member& m : g.ms) tried.push_back({m.own, m.l});
          const Built r = buildGroup(reg, g);
          for (const auto& e : r.pieces)
            if (e.first == cell && similar(reg, e.second, l)) {
              out = std::move(g);
              return true;
            }
        }
      }
  return false;
}

// Whether l goes in among the layers v as one more: within the layer budget, and clear of everything but framed
// builders and markers (one lattice: the faces they share round a sixteenth either way) and, unless strict, built
// pieces
bool room(Registry& reg, const std::vector<Layer>& v, const Layer& l, bool strict) {
  if ((int)v.size() >= MAX_LAYERS) return false;
  for (const Layer& o : v) {
    const Twin k = framedKind(reg, o);
    if (k == Twin::Framed || k == Twin::Marker || (k == Twin::Built && !strict)) continue;
    if (!reg.fits(reg.internLayers(&o, 1), l)) return false;
  }
  return true;
}

// The cells as they become: layers taken out and put in
struct Edit {
  Registry& reg;
  const Get& get;
  std::unordered_map<ivec3, std::vector<Layer>, IVec3Hash> cells;
  std::vector<ivec3> order;
  std::vector<Layer>& at(ivec3 c) {
    auto it = cells.find(c);
    if (it != cells.end()) return it->second;
    std::vector<Layer> v;
    const BlockState& b = reg.state(get(c));
    for (int i = 0; i < b.n; i++) v.push_back(b.l[i]);
    order.push_back(c);
    return cells.emplace(c, std::move(v)).first->second;
  }
  void remove(ivec3 c, const Layer& l) {
    std::vector<Layer>& v = at(c);
    for (size_t i = 0; i < v.size(); i++)
      if (v[i] == l) { v.erase(v.begin() + (long)i); return; }
    for (size_t i = 0; i < v.size(); i++)
      if (similar(reg, v[i], l)) { v.erase(v.begin() + (long)i); return; }
  }
  // into an empty or loose cell alone; elsewhere one more layer where it fits among what is not the framed builds'
  bool add(ivec3 c, const Layer& l) {
    std::vector<Layer>& v = at(c);
    if (v.empty()) { v.push_back(l); return true; }
    if (loose(reg, reg.internLayers(v.data(), (int)v.size()))) { v.assign(1, l); return true; }
    if (!room(reg, v, l, false)) return false;
    v.push_back(l);
    return true;
  }
  std::vector<std::pair<ivec3, uint32_t>> out() {
    std::vector<std::pair<ivec3, uint32_t>> r;
    for (const ivec3& c : order) {
      std::vector<Layer>& v = cells[c];
      const uint32_t s = v.empty() ? 0u : reg.internLayers(v.data(), (int)v.size());
      if (s != get(c)) r.push_back({c, s});
    }
    return r;
  }
};

// a member as a framed builder (its pieces) or as a marker (its own cell)
std::vector<std::pair<ivec3, Layer>> formOf(Registry& reg, const Group& g, const Member& m, Twin as) {
  std::vector<std::pair<ivec3, Layer>> out;
  Layer l = m.l;
  l.model = (uint16_t)reg.twin(g.base, as);
  if (as == Twin::Marker) {
    out.push_back({m.own, l});
    return out;
  }
  for (const BuildPiece& pc : framedPieces(reg, l, m.own))
    for (int k = 0; k < pc.n; k++) out.push_back({pc.cell, pc.l[k]});
  return out;
}

}  // namespace

int framedBase(const Registry& reg, const Layer& l) {
  if (l.model >= reg.modelCount()) return -1;
  const ModelDef* m = &reg.model(l.model);
  int id = l.model;
  if (m->twinKind) {
    if (m->twinKind == (uint8_t)Twin::Built || m->twinOf < 0) return -1;
    id = m->twinOf;
    m = &reg.model(id);
  }
  return kindOf(*m) == Kind::None ? -1 : id;
}

Twin framedKind(const Registry& reg, const Layer& l) {
  if (l.model >= reg.modelCount()) return Twin::None;
  return (Twin)reg.model(l.model).twinKind;
}

bool framedPlaced(Registry& reg, const Layer& l) {
  const int base = framedBase(reg, l);
  if (base < 0) return false;
  const Layer c = reg.canonical(l);
  if (c.xf && !(xfOf(reg, c) == reg.withNatural(base, Xform()))) return true;  // (turned, sized, mirrored or moved)
  return rotateDir(c.rot % 24, ivec3(0, 1, 0)) != ivec3(0, 1, 0);
}

bool framedRoom(Registry& reg, uint32_t s, const Layer& l) {
  if (!s) return true;
  const BlockState& b = reg.state(s);
  std::vector<Layer> v;
  for (int i = 0; i < b.n; i++) {
    if (framedKind(reg, b.l[i]) == Twin::None) return false;
    v.push_back(b.l[i]);
  }
  return room(reg, v, l, true);
}

std::vector<std::pair<ivec3, uint32_t>> framedPut(Registry& reg, const Get& get, const std::vector<BuildPiece>& ps) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  for (size_t k = 0; k < ps.size(); k++) {
    const BuildPiece& pc = ps[k];
    if (!pc.n) continue;
    const uint32_t cur = get(pc.cell);
    std::vector<Layer> v;
    if (!loose(reg, cur)) {
      const BlockState& b = reg.state(cur);
      for (int i = 0; i < b.n; i++) v.push_back(b.l[i]);
    }
    bool ok = true;
    for (int i = 0; i < pc.n && ok; i++) {
      ok = room(reg, v, pc.l[i], true);
      if (ok) v.push_back(pc.l[i]);
    }
    if (!ok) {
      if (k == 0) return {};
      continue;
    }
    out.push_back({pc.cell, reg.internLayers(v.data(), (int)v.size())});
  }
  return out;
}

std::vector<BuildPiece> framedPlace(Registry& reg, const Get& get, Layer l, ivec3 target, ivec3 hitCell, int hitLayer,
                                    vec3 hitPoint, int hitFace, ivec3& at, std::string* why, vec3 rayDir) {
  std::vector<BuildPiece> none;
  const int base = framedBase(reg, l);
  const int fm = base < 0 ? -1 : reg.twin(base, Twin::Framed);
  if (fm < 0) return none;
  l = whole(reg, l);
  l.model = (uint16_t)fm;
  Layer use = l;
  vec3 Y = placeOf(reg, l, target).X;
  // tapped: a framed builder of this kind, or a piece its group built (it stands against the face tapped)
  const BlockState& hs = reg.state(get(hitCell));
  if (hitLayer >= 0 && hitLayer < hs.n) {
    const Layer H = hs.l[hitLayer];
    const Twin hk = framedKind(reg, H);
    if (hk == Twin::Framed && framedBase(reg, H) == base && H.sameMaterial(l)) {
      const ivec3 own = hitCell - pieceOf(reg, H);
      const Layer H0 = whole(reg, H);
      const Place P = placeOf(reg, H0, own);
      const ivec3 e = entryFace(mulv(tr(P.W), hitPoint * 16.0f - P.X), mulv(tr(P.W), rayDir), vec3(0, 0, 0), 8.0f * P.s);
      Y = P.X + mulv(P.W, e.f()) * (16.0f * P.s * 16.0f / naturalOf(reg, base));
      use = H0;
      // on its group's lattice, from the group's first builder (each step from the last one, rounded to whole
      // sixteenths, would drift along a long tilted run)
      Group g;
      if (gather(reg, get, own, H0, g))
        for (const Member& m : g.ms)
          if (m.own == own && m.l == H0) {
            const ivec3 step = axisOf(mulv(tr(g.W), mulv(P.W, e.f())));
            Y = g.X0 + mulv(g.W, (m.p + step).f()) * (16.0f * g.sigma);
            break;
          }
    } else if (hk == Twin::Built && H.sameMaterial(l)) {
      Group g;
      if (groupOfBuilt(reg, get, hitCell, H, g) && g.base == base) {
        const M3 Wt = tr(g.W);
        const vec3 x = mulv(Wt, hitPoint * 16.0f - g.X0) / g.sigma + vec3(8, 8, 8);
        const vec3 n = mulv(Wt, DIRS[hitFace].f()), dl = mulv(Wt, rayDir);
        // the cell of the upright build the tap was on (a little on into what it hit), and the face it came in by
        const ivec3 pin = cellOf(length(dl) > 1e-6f ? x + normalize(dl) : x - n * 2.0f);
        ivec3 p = pin + entryFace(x, dl, pin.f() * 16.0f + vec3(8, 8, 8), 8.0f);
        // an arch hangs down past a leg laid after its top row (the leg's builders stop where the arch began): what
        // it built right under a leg's builders is where that leg goes on, so a builder goes into it
        auto member = [&](ivec3 q) {
          for (const Member& m : g.ms)
            if (m.p == q) return true;
          return false;
        };
        if (g.kind == Kind::Arch && !member(pin) && member(pin + ivec3(0, 1, 0)) && member(pin + ivec3(0, 2, 0))) p = pin;
        Y = g.X0 + mulv(g.W, p.f()) * (16.0f * g.sigma);
        use = g.ms[0].l;  // (the frame's own builder, at p = 0: turned as the group)
        for (const Member& m : g.ms)
          if (m.p == ivec3(0, 0, 0)) use = m.l;
        use.model = (uint16_t)fm;
      }
    }
  }
  bool taken = false;
  anchorsNear(reg, get, Y, [&](ivec3 c, const Layer& L) {
    if (framedBase(reg, L) == base && L.sameMaterial(l) && length(placeOf(reg, L, c).X - Y) < TOL) taken = true;
  });
  if (taken) {
    if (why) *why = "A builder is there already";
    return none;
  }
  ivec3 own;
  if (!centreAt(reg, use, Y, own)) return none;
  const uint32_t cur = get(own);
  if (!loose(reg, cur) && !framedRoom(reg, cur, reg.canonical(use))) {
    // inside what a group of the same material built (an arch's ring below its top row, where an upright builder may
    // go too: archMayReplace): it goes in as a marker, and framedBuild takes it only if the group builds with it
    const BlockState& cs = reg.state(cur);
    bool built = cs.n < MAX_LAYERS;
    for (int i = 0; i < cs.n && built; i++) {
      const Twin ck = framedKind(reg, cs.l[i]);
      built = (ck == Twin::Built || ck == Twin::Marker) && cs.l[i].sameMaterial(l);
    }
    if (!built) {
      if (why) *why = "No room there";
      return none;
    }
    Layer m = reg.canonical(use);
    m.model = (uint16_t)reg.twin(base, Twin::Marker);
    BuildPiece pc;
    pc.cell = own;
    pc.n = 1;
    pc.l[0] = m;
    at = own;
    return {pc};
  }
  at = own;
  return framedPieces(reg, use, own);
}

std::vector<std::pair<ivec3, uint32_t>> framedBuild(Registry& reg, const Get& get, ivec3 cell, const Layer& l,
                                                    FramedChange how, std::string* why) {
  const Twin k = framedKind(reg, l);
  Group all;
  int changed = -1;
  if (k == Twin::Framed || (k == Twin::Marker && how == FramedChange::Placed)) {
    const ivec3 own = cell - pieceOf(reg, l);
    const Layer l0 = whole(reg, l);
    if (!gather(reg, get, own, l0, all)) return {};
    for (size_t i = 0; i < all.ms.size(); i++)
      if (all.ms[i].own == own && all.ms[i].l == l0) changed = (int)i;
    if (changed < 0) return {};
    if (how == FramedChange::BrokeWhole) how = FramedChange::Broke;  // (a builder not built into anything: itself)
  } else if (k == Twin::Built && how != FramedChange::Placed) {
    if (!groupOfBuilt(reg, get, cell, l, all)) return {};
    const vec3 cc = cell.f() * 16.0f + vec3(8, 8, 8);
    float best = 1e30f;
    for (size_t i = 0; i < all.ms.size(); i++) {
      const float d = length(all.ms[i].P.X - cc);
      if (d < best) { best = d; changed = (int)i; }
    }
  } else {
    return {};
  }
  all.idx.clear();
  for (size_t i = 0; i < all.ms.size(); i++) all.idx.push_back((int)i);

  // what was built before the change, and what is built now
  std::vector<Group> before, after;
  if (how == FramedChange::Placed) {
    before = parts(all, changed);
    after.push_back(all);
  } else {
    before.push_back(all);
    if (how == FramedChange::Broke) after = parts(all, changed);
  }
  Edit E{reg, get, {}, {}};
  for (const Group& g : before)
    for (const auto& e : buildGroup(reg, g).pieces) E.remove(e.first, e.second);
  std::vector<char> built(all.ms.size(), 0);
  std::vector<Built> made;
  for (const Group& g : after) {
    Built b = buildGroup(reg, g);
    bool any = false;
    for (size_t i = 0; i < g.ms.size(); i++) {
      built[(size_t)g.idx[i]] = b.built[i];
      any = any || b.built[i];
    }
    if (why && !b.why.empty() && (!b.ok || !any)) *why = b.why;
    made.push_back(std::move(b));
  }
  if (k == Twin::Marker && !built[(size_t)changed]) {  // (placed as a marker inside a build that does not take it)
    if (why) *why = "No room there";
    return {};
  }
  // the builders: one taken out goes; one built into something is a marker, the rest framed builders
  std::vector<std::pair<ivec3, Layer>> adds;
  for (size_t i = 0; i < all.ms.size(); i++) {
    const Member& m = all.ms[i];
    const Twin now = framedKind(reg, m.l);
    const bool gone = how == FramedChange::BrokeWhole || (how == FramedChange::Broke && (int)i == changed);
    const Twin want = built[i] ? Twin::Marker : Twin::Framed;
    if (!gone && now == want) continue;
    for (const auto& e : formOf(reg, all, m, now)) E.remove(e.first, e.second);
    if (gone) continue;
    for (const auto& e : formOf(reg, all, m, want)) adds.push_back(e);
  }
  for (const auto& e : adds) E.add(e.first, e.second);
  for (const Built& b : made)
    for (const auto& e : b.pieces) E.add(e.first, e.second);
  return E.out();
}
