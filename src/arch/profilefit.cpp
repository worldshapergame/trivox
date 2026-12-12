#include "arch/profilefit.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include "build/place.h"

namespace {

constexpr int MAX_K = 16;        // the biggest moulding: 16 blocks high and deep
constexpr int MAX_N = 64;        // the longest piece: 64 blocks (the largest block); a longer run goes on in another
constexpr int MAX_CELLS = 8192;  // the most cells of a group looked at

struct CellLess {
  bool operator()(const ivec3& a, const ivec3& b) const {
    return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
  }
};
using CellSet = std::set<ivec3, CellLess>;

ivec3 icross(ivec3 a, ivec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
int idot(ivec3 a, ivec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
ivec3 neg(ivec3 a) { return {-a.x, -a.y, -a.z}; }
ivec3 times(ivec3 a, int k) { return {a.x * k, a.y * k, a.z * k}; }
int faceIndex(ivec3 d) {
  for (int i = 0; i < 6; i++)
    if (DIRS[i] == d) return i;
  return 4;
}

// the cells a block of the model covers, from its own cell (piece 0): the model's box (a real-size model's cells,
// else the one cell), sized and turned as x and rot say
void boxCells(const Registry& reg, int model, int rot, Xform x, ivec3& lo, ivec3& hi) {
  lo = hi = ivec3(0, 0, 0);
  if (model < 0 || model >= reg.modelCount()) return;
  std::memset(x.piece, 0, sizeof x.piece);
  const Affine A = layerAffine(rot % 24, x);
  const ModelDef& m = reg.model(model);
  vec3 a(0, 0, 0), b(16, 16, 16);
  if (m.natural != 16) {
    const float s = 16.0f / m.natural;
    a = vec3(8 - 8 * m.cells[0] * s, 0, 8 - 8 * m.cells[2] * s);
    b = vec3(8 + 8 * m.cells[0] * s, 16 * m.cells[1] * s, 8 + 8 * m.cells[2] * s);
  }
  vec3 mn(1e9f, 1e9f, 1e9f), mx(-1e9f, -1e9f, -1e9f);
  for (int k = 0; k < 8; k++) {
    const vec3 p((k & 1) ? b.x : a.x, (k & 2) ? b.y : a.y, (k & 4) ? b.z : a.z);
    for (int r = 0; r < 3; r++) {
      const float q = A.m[r][0] * p.x + A.m[r][1] * p.y + A.m[r][2] * p.z + A.t[r];
      mn[r] = std::min(mn[r], q);
      mx[r] = std::max(mx[r], q);
    }
  }
  for (int r = 0; r < 3; r++) {  // (whole cells: the box's sides lie on the cells' sides)
    lo[r] = (int)std::floor((mn[r] + 0.5f) / 16);
    hi[r] = std::max(lo[r], (int)std::floor((mx[r] - 0.5f) / 16));
  }
}

// a kind's blocks: the one you place, and the corners a build turns its runs with
struct Kind {
  std::string name;
  int builder = -1, outer = -1, inner = -1;
};
bool kindOf(Registry& reg, const std::string& name, Kind& k) {
  k.name = name;
  k.builder = reg.modelId(name);
  k.outer = reg.modelId(name + "_corner_built");
  k.inner = reg.modelId(name + "_inner_corner_built");
  return k.builder >= 0 && k.outer >= 0 && k.inner >= 0 &&
         reg.model(k.builder).profPart == (uint8_t)ProfPart::Builder;
}

struct Group {
  Registry& reg;
  Kind kind;
  Layer mat;  // the material of the blocks
  bool ours(const Layer& l) const { return profileLayer(reg, l) && reg.model(l.model).profKind == kind.name && l.sameMaterial(mat); }
  // a cell holding nothing but this kind's moulding in this material
  bool member(uint32_t s) const {
    if (!s) return false;
    const BlockState& b = reg.state(s);
    for (int i = 0; i < b.n; i++)
      if (!ours(b.l[i])) return false;
    return b.n > 0;
  }
};

void addLayer(std::map<ivec3, std::vector<Layer>, CellLess>& out, Registry& reg, Layer l, const Xform* x, ivec3 at) {
  if (!x) {
    out[at].push_back(l);
    return;
  }
  l.xf = 0;
  for (const BuildPiece& p : blockPieces(reg, &l, 1, *x, at))
    for (int i = 0; i < p.n; i++) out[p.cell].push_back(p.l[i]);
}

// a run of cells along a line, and a run of the moulding k x k blocks in cross-section: its facing (rot 0..3: its
// front F, its way along A), its lowest cells' height, depth (along F) and start (along A), its length n and size k;
// each end (0: at a0, 1: at a0 + n - 1) maybe a corner (1 outer, 2 inner) turned cutRot
struct Run {
  int a0, n;
  bool used;
};
struct Bundle {
  int rot;
  ivec3 F, A;
  int y0, d0, a0, n, k;
  int cut[2] = {0, 0}, cutRot[2] = {0, 0};
  ivec3 cell(int a, int d, int y) const { return {A.x * a + F.x * d, y, A.z * a + F.z * d}; }
  // the lowest corner cell of the part along a .. a + len - 1
  ivec3 lowest(int a, int len) const {
    ivec3 mn(INT_MAX, INT_MAX, INT_MAX);
    for (int aa : {a, a + len - 1})
      for (int dd : {d0, d0 + k - 1}) {
        const ivec3 c = cell(aa, dd, y0);
        mn = ivec3(std::min(mn.x, c.x), y0, std::min(mn.z, c.z));
      }
    return mn;
  }
};

}  // namespace

bool profileLayer(const Registry& reg, const Layer& l) {
  if (l.model >= reg.modelCount() || l.rot >= 4) return false;
  const ModelDef& m = reg.model(l.model);
  return m.profPart != (uint8_t)ProfPart::None && (m.profPart != (uint8_t)ProfPart::Builder || !l.xf);
}

std::vector<std::pair<ivec3, uint32_t>> profileBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                     ProfileChange how) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  const uint32_t s0 = get(cell);
  if (!s0) return out;
  const BlockState& b0 = reg.state(s0);
  const Layer* seed = nullptr;
  for (int i = 0; i < b0.n && !seed; i++)
    if (profileLayer(reg, b0.l[i])) seed = &b0.l[i];
  if (!seed) return out;
  Group G{reg, {}, *seed};
  if (!kindOf(reg, reg.model(seed->model).profKind, G.kind)) return out;
  G.mat.model = (uint16_t)G.kind.builder;
  G.mat.xf = 0;
  G.mat.rot = 0;

  // the cells taken out (a broken piece; the whole block of moulding it was part of)
  CellSet removed;
  if (how != ProfileChange::Placed) {
    if (how == ProfileChange::BrokeWhole && seed->xf) {
      const Xform& x = reg.xform(seed->xf);
      const ivec3 own = cell - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      ivec3 lo, hi;
      boxCells(reg, seed->model, seed->rot, x, lo, hi);
      for (int y = lo.y; y <= hi.y; y++)
        for (int z = lo.z; z <= hi.z; z++)
          for (int xx = lo.x; xx <= hi.x; xx++) removed.insert(own + ivec3(xx, y, z));
    }
    removed.insert(cell);
    for (const ivec3& c : removed) {  // (the cell keeps what is not the moulding)
      const uint32_t s = get(c);
      if (!s) continue;
      const BlockState& b = reg.state(s);
      Layer keep[MAX_LAYERS];
      int nk = 0;
      for (int i = 0; i < b.n; i++)
        if (!G.ours(b.l[i])) keep[nk++] = b.l[i];
      if (nk < b.n) out.push_back({c, nk ? reg.internLayers(keep, nk) : 0u});
    }
  }

  // the group: the member cells joined to the cell, and every cell of the blocks of moulding they hold (with the
  // cells a big moulding's shape leaves empty: the blocks it was made of), each with the way it faces
  CellSet M, seen;
  std::map<ivec3, int, CellLess> facing;
  std::vector<ivec3> todo;
  auto visit = [&](ivec3 c) {
    if (seen.size() >= (size_t)MAX_CELLS || !seen.insert(c).second || removed.count(c)) return;
    const uint32_t s = get(c);
    if (!G.member(s)) return;
    M.insert(c);
    facing[c] = reg.state(s).l[0].rot;
    todo.push_back(c);
  };
  if (how == ProfileChange::Placed) visit(cell);
  else
    for (const ivec3& c : removed)
      for (int f = 0; f < 6; f++) visit(c + DIRS[f]);
  // (a big moulding leaves cells of its box empty; a block beside one of them touches the moulding only there: from
  // a block of its own, each empty cell beside it is looked through, each way, for a piece whose box holds it)
  auto pieceBoxHas = [&](ivec3 m, uint32_t s, ivec3 q) {
    const BlockState& b = reg.state(s);
    for (int li = 0; li < b.n; li++) {
      const Layer& l = b.l[li];
      if (!l.xf) continue;
      const Xform& x = reg.xform(l.xf);
      const ivec3 own = m - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      ivec3 lo, hi;
      boxCells(reg, l.model, l.rot, x, lo, hi);
      const ivec3 r = q - own;
      if (r.x >= lo.x && r.x <= hi.x && r.y >= lo.y && r.y <= hi.y && r.z >= lo.z && r.z <= hi.z) return true;
    }
    return false;
  };
  auto lookThrough = [&](ivec3 n) {
    for (int g = 0; g < 6; g++)
      for (int st = 1; st <= MAX_K; st++) {
        const ivec3 m = n + times(DIRS[g], st);
        const uint32_t s = get(m);
        if (!s) continue;
        if (G.member(s) && pieceBoxHas(m, s, n)) visit(m);
        break;
      }
  };
  for (size_t i = 0; i < todo.size(); i++) {
    const ivec3 c = todo[i];
    for (int f = 0; f < 6; f++) visit(c + DIRS[f]);
    const uint32_t s = get(c);
    if (!s) continue;
    const BlockState& b = reg.state(s);
    if (!b.l[0].xf)
      for (int f = 0; f < 6; f++)
        if (const ivec3 n = c + DIRS[f]; !M.count(n) && !removed.count(n) && !get(n)) lookThrough(n);
    for (int li = 0; li < b.n; li++) {
      const Layer& l = b.l[li];
      if (!l.xf) continue;
      const Xform& x = reg.xform(l.xf);
      const ivec3 own = c - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      ivec3 lo, hi;
      boxCells(reg, l.model, l.rot, x, lo, hi);
      for (int y = lo.y; y <= hi.y; y++)
        for (int z = lo.z; z <= hi.z; z++)
          for (int xx = lo.x; xx <= hi.x; xx++) {
            const ivec3 q = own + ivec3(xx, y, z);
            if (removed.count(q) || M.count(q)) continue;
            if (!get(q)) {  // (empty: a cell the moulding's shape left out; its block is there)
              if (M.size() >= (size_t)MAX_CELLS) continue;
              M.insert(q);
              facing[q] = l.rot;
              todo.push_back(q);
            } else {
              visit(q);
            }
          }
    }
  }
  if (M.empty()) return out;

  // the lines: the cells facing one way at one height and depth, in runs along the way (at most MAX_N long)
  auto axes = [](int rot, ivec3& F, ivec3& A) {
    F = rotateDir(rot, ivec3(0, 0, 1));
    A = rotateDir(rot, ivec3(1, 0, 0));
  };
  std::map<std::tuple<int, int, int>, std::vector<Run>> lines;
  {
    std::map<std::tuple<int, int, int>, std::vector<int>> at;
    for (const ivec3& c : M) {
      const int rot = facing[c];
      ivec3 F, A;
      axes(rot, F, A);
      at[{rot, c.y, idot(c, F)}].push_back(idot(c, A));
    }
    for (auto& e : at) {
      std::vector<int>& v = e.second;
      std::sort(v.begin(), v.end());
      for (size_t i = 0; i < v.size();) {
        size_t j = i;
        while (j + 1 < v.size() && v[j + 1] == v[j] + 1 && (int)(j + 1 - i) < MAX_N) j++;
        lines[e.first].push_back({v[i], (int)(j - i + 1), false});
        i = j + 1;
      }
    }
  }
  auto runAt = [&](int rot, int y, int d, int a0, int n) -> Run* {
    auto it = lines.find({rot, y, d});
    if (it == lines.end()) return nullptr;
    for (Run& r : it->second)
      if (r.a0 == a0 && r.n == n && !r.used) return &r;
    return nullptr;
  };
  // the runs of the moulding: from the lowest line at the back, as many lines up and out as are alike (same start,
  // same length) in a square, the biggest square first
  std::vector<Bundle> bundles;
  for (auto& e : lines)
    for (Run& r : e.second) {
      if (r.used) continue;
      const int rot = std::get<0>(e.first), y = std::get<1>(e.first), d = std::get<2>(e.first);
      int k = MAX_K;
      for (; k > 1; k--) {
        bool all = true;
        for (int i = 0; i < k && all; i++)
          for (int j = 0; j < k && all; j++) all = runAt(rot, y + i, d + j, r.a0, r.n) != nullptr;
        if (all) break;
      }
      for (int i = 0; i < k; i++)
        for (int j = 0; j < k; j++) runAt(rot, y + i, d + j, r.a0, r.n)->used = true;
      Bundle B;
      B.rot = rot;
      axes(rot, B.F, B.A);
      B.y0 = y, B.d0 = d, B.a0 = r.a0, B.n = r.n, B.k = k;
      bundles.push_back(B);
    }
  std::map<ivec3, int, CellLess> owner;
  for (size_t i = 0; i < bundles.size(); i++) {
    const Bundle& B = bundles[i];
    for (int a = 0; a < B.n; a++)
      for (int d = 0; d < B.k; d++)
        for (int y = 0; y < B.k; y++) owner[B.cell(B.a0 + a, B.d0 + d, B.y0 + y)] = (int)i;
  }

  // the corners: a run's end (k x k x k blocks) with a run of the same size at a right angle beside it, the two meeting
  // there. Outer: that run behind the end, facing the way the end does (round a building's corner); inner: in front of
  // it, facing back along this one (into a room's corner)
  const ivec3 UP(0, 1, 0);
  for (Bundle& B : bundles) {
    if (B.n < B.k) continue;
    for (int end = 0; end < 2; end++) {
      if (B.n == B.k && B.cut[1 - end]) continue;
      const ivec3 e = end ? B.A : neg(B.A);
      const ivec3 Q = B.lowest(end ? B.a0 + B.n - B.k : B.a0, B.k);
      for (int inner = 0; inner < 2 && !B.cut[end]; inner++) {
        const ivec3 P = inner ? Q + times(B.F, B.k) : Q - times(B.F, B.k);
        auto it = owner.find(P);
        if (it == owner.end()) continue;
        const Bundle& C = bundles[(size_t)it->second];
        if (&C == &B || C.k != B.k || C.y0 != B.y0 || C.n < C.k || C.F != (inner ? neg(e) : e)) continue;
        const ivec3 ce = inner ? neg(B.F) : B.F;  // (the way C's end at the corner lies)
        int cs;
        if (C.A == ce) cs = C.a0 + C.n - C.k;
        else if (C.A == neg(ce)) cs = C.a0;
        else continue;
        if (C.lowest(cs, C.k) != P) continue;
        B.cut[end] = inner ? 2 : 1;
        // (the corner model's two runs: along its x facing +z, along its z facing +x; turned so one is this run, as
        // a turn can: its x is always up x its z)
        const ivec3 other = inner ? neg(e) : e;
        const ivec3 front = icross(UP, B.F) == (inner ? neg(e) : e) ? B.F : other;
        B.cutRot[end] = orientationFrom(2, faceIndex(front));
      }
    }
  }

  // each run's layers: one block of the moulding per cell (k 1), else the moulding made for its size; the corners
  std::map<ivec3, std::vector<Layer>, CellLess> layers;
  for (const Bundle& B : bundles) {
    const int a0 = B.a0 + (B.cut[0] ? B.k : 0), a1 = B.a0 + B.n - 1 - (B.cut[1] ? B.k : 0), n = a1 - a0 + 1;
    if (n > 0) {
      const int run = B.k > 1 ? reg.modelOrMake(G.kind.name + "_run_" + std::to_string(B.k) + "_" + std::to_string(n)) : -1;
      Layer l = G.mat;
      l.rot = (uint8_t)B.rot;
      if (run < 0) {
        for (int a = a0; a <= a1; a++)
          for (int d = 0; d < B.k; d++)
            for (int y = 0; y < B.k; y++) layers[B.cell(a, B.d0 + d, B.y0 + y)].push_back(l);
      } else {
        l.model = (uint16_t)run;
        const Xform x = reg.withNatural(run, Xform());
        ivec3 lo, hi;
        boxCells(reg, run, B.rot, x, lo, hi);
        addLayer(layers, reg, l, &x, B.lowest(a0, n) - lo);
      }
    }
    for (int end = 0; end < 2; end++) {
      if (!B.cut[end]) continue;
      const ivec3 Q = B.lowest(end ? B.a0 + B.n - B.k : B.a0, B.k);
      Layer l = G.mat;
      l.model = (uint16_t)(B.cut[end] == 1 ? G.kind.outer : G.kind.inner);
      l.rot = (uint8_t)B.cutRot[end];
      if (B.k == 1) {
        layers[Q].push_back(l);
        continue;
      }
      Xform x;
      x.setSz(16 * B.k);
      if (!(B.k & 1)) x.off[0] = x.off[2] = 8;  // (an even size: its middle on the cells' corner)
      ivec3 lo, hi;
      boxCells(reg, l.model, l.rot, x, lo, hi);
      addLayer(layers, reg, l, &x, Q - lo);
    }
  }

  // the new states (in the group's cells only: anything else the mouldings' boxes reach is left as it is)
  for (const ivec3& c : M) {
    auto it = layers.find(c);
    uint32_t s = 0;
    if (it != layers.end() && !it->second.empty()) {
      std::vector<Layer>& v = it->second;
      if ((int)v.size() > MAX_LAYERS) v.resize(MAX_LAYERS);
      s = reg.internLayers(v.data(), (int)v.size());
    }
    if (s != get(c)) out.push_back({c, s});
  }
  return out;
}
