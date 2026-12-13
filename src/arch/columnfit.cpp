#include "arch/columnfit.h"
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include "build/place.h"

namespace {

constexpr int MAX_K = 16;      // the widest column: 16 x 16 blocks
constexpr int MAX_N = 64;      // the tallest: 64 blocks (the largest block); a taller stack is two columns
constexpr int MAX_CELLS = 8192;  // the most cells of a group looked at

struct CellLess {
  bool operator()(const ivec3& a, const ivec3& b) const {
    return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
  }
};
using CellSet = std::set<ivec3, CellLess>;

// an order's blocks and sizes (1/16 voxel, at one block across): the base's top (where the shaft starts), the
// capital's height (from its foot to the column's top), the shaft's least length (a thickness of the column)
struct Order {
  std::string name;
  int builder = -1, capital = -1;
  float baseTop = 0, capH = 0, minShaft = 16.0f / 1.5f;
};
float topOf(const ModelDef& m) {
  float y = 0;
  for (const ModelPoly& p : m.polys)
    for (int i = 0; i < p.n; i++) y = std::max(y, p.v[i].y);
  for (const ModelBox& b : m.boxes) y = std::max(y, b.b[1]);
  return y;
}
float footOf(const ModelDef& m) {
  float y = 16;
  for (const ModelPoly& p : m.polys)
    for (int i = 0; i < p.n; i++) y = std::min(y, p.v[i].y);
  for (const ModelBox& b : m.boxes) y = std::min(y, b.a[1]);
  return y;
}
bool orderOf(Registry& reg, const std::string& name, Order& o) {
  o.name = name;
  o.builder = reg.modelId(name + "_column");
  o.capital = reg.modelId(name + "_column_capital");
  if (o.builder < 0 || o.capital < 0) return false;
  o.baseTop = topOf(reg.model(o.builder));
  o.capH = 16 - footOf(reg.model(o.capital)) - reg.model(o.capital).colFoot;
  return true;
}
// whether a column k blocks across and n high has room for its parts: one block high, the base alone (it fits in
// the block's height); taller, the base, the capital and a shaft at least as long as the column is thick
bool fits(const Order& o, int k, int n) {
  if (n == 1) return o.baseTop * k <= 16.0f + 1e-3f;
  return (o.baseTop + o.capH + o.minShaft) * k <= 16.0f * n + 1e-3f;
}

struct Group {
  Registry& reg;
  const std::function<uint32_t(ivec3)>& get;
  Order order;
  Layer mat;  // the material (and turn) of the blocks
  bool ours(const Layer& l) const {
    if (l.model >= reg.modelCount()) return false;
    const ModelDef& m = reg.model(l.model);
    return m.colPart && m.colOrder == order.name && l.sameMaterial(mat);
  }
  // a cell holding nothing but this order's column in this material
  bool member(uint32_t s) const {
    if (!s) return false;
    const BlockState& b = reg.state(s);
    for (int i = 0; i < b.n; i++)
      if (!ours(b.l[i])) return false;
    return b.n > 0;
  }
  // the column a member cell is part of: its first cell (lowest corner), footprint and height
  void boxOf(ivec3 c, uint32_t s, ivec3& c0, int& k, int& n) const {
    c0 = c, k = 1, n = 1;
    const BlockState& b = reg.state(s);
    const Layer* base = nullptr;
    for (int i = 0; i < b.n; i++) {
      const ModelDef& m = reg.model(b.l[i].model);
      if (m.colPart == (uint8_t)ColPart::Shaft && b.l[i].xf) {
        const Xform& x = reg.xform(b.l[i].xf);
        const ivec3 own = c - ivec3(x.piece[0], x.piece[1], x.piece[2]);
        k = m.colK, n = m.colN;
        c0 = own - ivec3((k - 1) / 2, 0, (k - 1) / 2);
        return;
      }
      if (m.colPart == (uint8_t)ColPart::Builder && b.l[i].xf) base = &b.l[i];
    }
    if (base) {  // (a base alone, wider than a block: a column one block high)
      const Xform& x = reg.xform(base->xf);
      const ivec3 own = c - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      k = std::max(1, (x.sz() + 8) / 16);
      c0 = own - ivec3((k - 1) / 2, 0, (k - 1) / 2);
    }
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

}  // namespace

bool columnLayer(const Registry& reg, const Layer& l) {
  return l.model < reg.modelCount() && reg.model(l.model).colPart != (uint8_t)ColPart::None;
}

std::vector<std::pair<ivec3, uint32_t>> columnBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                    ColumnChange how) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  const uint32_t s0 = get(cell);
  if (!s0) return out;
  const BlockState& b0 = reg.state(s0);
  const Layer* seed = nullptr;
  for (int i = 0; i < b0.n && !seed; i++)
    if (columnLayer(reg, b0.l[i])) seed = &b0.l[i];
  if (!seed) return out;
  Group G{reg, get, {}, *seed};
  if (!orderOf(reg, reg.model(seed->model).colOrder, G.order)) return out;
  // the blocks' turn: the first builder's (a capital that faces a way, the Ionic's, faces as it was placed)
  G.mat.xf = 0;
  if (reg.model(seed->model).colPart != (uint8_t)ColPart::Builder) G.mat.rot = 0;

  // the cells taken out (a broken piece; the whole column it was part of)
  CellSet removed;
  if (how != ColumnChange::Placed) {
    if (how == ColumnChange::BrokeWhole && G.member(s0)) {
      ivec3 c0;
      int k, n;
      G.boxOf(cell, s0, c0, k, n);
      for (int y = 0; y < n; y++)
        for (int z = 0; z < k; z++)
          for (int x = 0; x < k; x++) removed.insert(c0 + ivec3(x, y, z));
    }
    removed.insert(cell);
    for (const ivec3& c : removed) {  // (the cell keeps what is not the column)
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

  // the group: the member cells joined to the cell, and every cell of the columns they are part of (with the
  // cells a wide column's round shaft leaves empty: the blocks it was made of)
  CellSet M, seen;
  std::vector<ivec3> todo;
  auto visit = [&](ivec3 c) {
    if (seen.size() >= (size_t)MAX_CELLS || !seen.insert(c).second || removed.count(c)) return;
    const uint32_t s = get(c);
    if (!G.member(s)) return;
    M.insert(c);
    todo.push_back(c);
  };
  if (how == ColumnChange::Placed) visit(cell);
  else
    for (int f = 0; f < 6; f++)
      for (const ivec3& c : removed) visit(c + DIRS[f]);
  for (size_t i = 0; i < todo.size(); i++) {
    const ivec3 c = todo[i];
    for (int f = 0; f < 6; f++) visit(c + DIRS[f]);
    ivec3 c0;
    int k, n;
    G.boxOf(c, get(c), c0, k, n);
    if (k == 1 && n == 1) continue;
    for (int y = 0; y < n; y++)
      for (int z = 0; z < k; z++)
        for (int x = 0; x < k; x++) {
          const ivec3 q = c0 + ivec3(x, y, z);
          if (removed.count(q) || M.count(q)) continue;
          if (!get(q)) M.insert(q);  // (empty: a cell the column's shape left out; its block is there)
          else visit(q);
        }
  }
  if (M.empty()) return out;
  // (built again after a break, or from a piece: the capital faces the way it did)
  if (how != ColumnChange::Placed || reg.model(seed->model).colPart != (uint8_t)ColPart::Builder) {
    bool faced = false;
    for (const CellSet* cs : {&M, &removed})
      for (const ivec3& c : *cs) {
        const uint32_t s = faced ? 0u : get(c);
        if (!s) continue;
        const BlockState& b = reg.state(s);
        for (int i = 0; i < b.n && !faced; i++)
          if (G.ours(b.l[i]) && reg.model(b.l[i].model).colPart == (uint8_t)ColPart::Capital) {
            G.mat.rot = b.l[i].rot;
            faced = true;
          }
      }
  }

  // the columns: each stack of cells (a run up one x, z), cut into pieces of at most MAX_N; runs alike side by side
  // (same foot, same height) in a square become one column that thick, the widest square first
  struct Run { int y0, n; bool used; };
  std::map<std::pair<int, int>, std::vector<Run>> runs;
  {
    std::map<std::pair<int, int>, std::vector<int>> ys;
    for (const ivec3& c : M) ys[{c.x, c.z}].push_back(c.y);
    for (auto& e : ys) {
      std::vector<int>& v = e.second;
      std::sort(v.begin(), v.end());
      for (size_t i = 0; i < v.size();) {
        size_t j = i;
        while (j + 1 < v.size() && v[j + 1] == v[j] + 1 && (int)(j + 1 - i) < MAX_N) j++;
        runs[e.first].push_back({v[i], (int)(j - i + 1), false});
        i = j + 1;
      }
    }
  }
  auto runAt = [&](int x, int z, int y0, int n) -> Run* {
    auto it = runs.find({x, z});
    if (it == runs.end()) return nullptr;
    for (Run& r : it->second)
      if (r.y0 == y0 && r.n == n && !r.used) return &r;
    return nullptr;
  };
  struct Col { ivec3 c0; int k, n; };
  std::vector<Col> cols;
  for (auto& e : runs)
    for (Run& r : e.second) {
      if (r.used) continue;
      const int x0 = e.first.first, z0 = e.first.second;
      int k = MAX_K;
      for (; k > 1; k--) {
        if (!fits(G.order, k, r.n)) continue;
        bool all = true;
        for (int i = 0; i < k && all; i++)
          for (int j = 0; j < k && all; j++) all = runAt(x0 + i, z0 + j, r.y0, r.n) != nullptr;
        if (all) break;
      }
      for (int i = 0; i < k; i++)
        for (int j = 0; j < k; j++) runAt(x0 + i, z0 + j, r.y0, r.n)->used = true;
      if (r.n > 1 && !fits(G.order, 1, r.n)) {  // (too short for a column of its parts: bases one on another)
        for (int y = 0; y < r.n; y++) cols.push_back({ivec3(x0, r.y0 + y, z0), 1, 1});
        continue;
      }
      cols.push_back({ivec3(x0, r.y0, z0), k, r.n});
    }

  // each column's layers: its base, its shaft (made for its size), its capital at its top
  std::map<ivec3, std::vector<Layer>, CellLess> layers;
  for (const Col& c : cols) {
    const ivec3 own = c.c0 + ivec3((c.k - 1) / 2, 0, (c.k - 1) / 2);  // (the block's cell: the middle one)
    Xform big;
    if (c.k > 1) {
      big.setSz(16 * c.k);
      if (!(c.k & 1)) big.off[0] = big.off[2] = 8;  // (an even width: its middle on the cells' corner)
    }
    Layer l = G.mat;
    l.model = (uint16_t)G.order.builder;
    if (c.n > 1) {
      const int shaft = reg.modelOrMake(G.order.name + "_column_shaft_" + std::to_string(c.k) + "_" + std::to_string(c.n));
      if (shaft < 0) {
        for (int y = 0; y < c.n; y++)
          for (int z = 0; z < c.k; z++)
            for (int x = 0; x < c.k; x++) layers[c.c0 + ivec3(x, y, z)].push_back(l);
        continue;
      }
      Layer ls = G.mat;
      ls.model = (uint16_t)shaft;
      ls.rot = 0;
      const Xform xs = reg.withNatural(shaft, Xform());
      addLayer(layers, reg, ls, &xs, own);
      Layer lc = G.mat;
      lc.model = (uint16_t)G.order.capital;
      // (a capital keeps the turn its blocks were placed with, and a transform's offset is in that turn's frame:
      // turned back, the offset puts its middle on the shaft's axis whichever way it faces)
      Xform bigC = big;
      if (c.k > 1) {
        const Orientation& O = orientation(lc.rot % 24);
        for (int i = 0; i < 3; i += 2)
          bigC.off[i] = (int8_t)(O.m[0][i] * big.off[0] + O.m[2][i] * big.off[2]);
      }
      addLayer(layers, reg, lc, c.k > 1 ? &bigC : nullptr, own + ivec3(0, c.n - c.k, 0));
    }
    l.rot = 0;
    addLayer(layers, reg, l, c.k > 1 ? &big : nullptr, own);
  }

  // the new states (in the group's cells only: anything else the columns' boxes reach is left as it is)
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
