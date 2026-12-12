#include "arch/archfit.h"
#include <algorithm>
#include <climits>
#include <map>
#include <set>
#include <unordered_map>
#include "build/place.h"

namespace {

// the orientation that keeps a model upright with its +x along xdir
int rotAlong(ivec3 xdir) {
  for (int r = 0; r < 24; r++)
    if (rotateDir(r, ivec3(1, 0, 0)) == xdir && rotateDir(r, ivec3(0, 1, 0)) == ivec3(0, 1, 0)) return r;
  return 0;
}
// the world axis a layer's model x runs along (-1: up or down)
int runAxis(const Layer& l) {
  ivec3 xd = rotateDir(l.rot % 24, ivec3(1, 0, 0));
  return xd.x ? 0 : xd.z ? 2 : -1;
}
bool isBuilt(uint8_t part) { return part == (uint8_t)ArchPart::Built || part == (uint8_t)ArchPart::End; }
const ModelDef* archModel(const Registry& reg, const Layer& l) {
  if (l.model >= reg.modelCount()) return nullptr;
  const ModelDef& m = reg.model(l.model);
  return m.archPart ? &m : nullptr;
}
// where a piece of a built arch sits in it: in its top row, in a pier column (its first or last along the run)
void builtWhere(Registry& reg, const Layer& l, bool& top, bool& pier) {
  const Xform& x = reg.xform(l.xf);
  ivec3 lo, hi;
  reg.blockCells(l, lo, hi);
  const int ua = std::max(0, runAxis(l));
  top = x.piece[1] == hi.y;
  pier = x.piece[ua] == lo[ua] || x.piece[ua] == hi[ua];
}
int64_t key(int u, int y) { return (int64_t)u * 4294967296LL + (int64_t)(uint32_t)y; }

struct Fit {
  Registry& reg;
  const std::function<uint32_t(ivec3)>& get;
  std::string kind;
  Layer base;  // the builder (its material)
  int ua = 0;  // the run's axis (0: x, 2: z)
  ivec3 origin;
  ivec3 at(int u, int y) const {
    ivec3 c = origin;
    c.y = y;
    c[ua] = u;
    return c;
  }
  ivec3 dir(int s) const {
    ivec3 d(0, 0, 0);
    d[ua] = s;
    return d;
  }
  bool ours(const Layer& l) const {
    const ModelDef* m = archModel(reg, l);
    if (!m || m->archKind != kind || !l.sameMaterial(base)) return false;
    // (a builder whichever way it was placed: against a block's side it faces out of it, so the group's line
    // decides; the pieces of a built arch lie along its run)
    return m->archPart == (uint8_t)ArchPart::Builder ? runAxis(l) >= 0 : runAxis(l) == ua;
  }
  Layer layer(int model, int rot) const {
    Layer l = base;
    l.model = (uint16_t)model;
    l.rot = (uint8_t)rot;
    l.xf = 0;
    return l;
  }
};

}  // namespace

bool archMayReplace(const Registry& creg, uint32_t cur, uint32_t item) {
  Registry& reg = const_cast<Registry&>(creg);  // (shapes are built when first asked)
  const BlockState& it = reg.state(item);
  const BlockState& st = reg.state(cur);
  if (!it.n || !st.n) return false;
  const ModelDef* b = archModel(reg, it.l[0]);
  if (!b || b->archPart != (uint8_t)ArchPart::Builder) return false;
  for (int i = 0; i < st.n; i++) {
    const ModelDef* m = archModel(reg, st.l[i]);
    if (!m || m->archPart != (uint8_t)ArchPart::Built || m->archKind != b->archKind || !st.l[i].sameMaterial(it.l[0]))
      return false;
    bool top, pier;
    builtWhere(reg, st.l[i], top, pier);
    if (top || pier) return false;
  }
  return true;
}

namespace {
// the group the builder (placed) in that cell is in, laid along the axis ua (0: x, 2: z), built
std::vector<std::pair<ivec3, uint32_t>> buildAlong(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                   const Layer& placed, int ua, std::string* why) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  Fit F{reg, get, reg.model(placed.model).archKind, placed, ua, cell};
  const int builder = placed.model;
  if (reg.state(reg.internLayers(&F.base, 1)).physics != Physics::None) return out;  // (sand would fall)

  // the cells of the group: which hold a part of it, and which of those are the ones laid (builders, jambs, the top
  // row and piers of a built arch) rather than the room an arch took under its top row
  struct Info { bool member = false, user = false; };
  std::unordered_map<int64_t, Info> seen;
  auto info = [&](int u, int y) {
    auto it = seen.find(key(u, y));
    if (it != seen.end()) return it->second;
    Info r;
    const BlockState& s = reg.state(get(F.at(u, y)));
    for (int i = 0; i < s.n; i++) {
      const Layer& l = s.l[i];
      if (!F.ours(l)) continue;
      r.member = true;
      if (!isBuilt(reg.model(l.model).archPart)) r.user = true;
      else {
        bool top, pier;
        builtWhere(reg, l, top, pier);
        if (top || pier) r.user = true;
      }
    }
    seen[key(u, y)] = r;
    return r;
  };
  const int u = cell[F.ua];
  int top = cell.y;
  while (top < cell.y + 64 && info(u, top + 1).user) top++;
  int u0 = u, u1 = u;
  while (u0 > u - 64 && info(u0 - 1, top).user) u0--;
  while (u1 < u + 64 && info(u1 + 1, top).user) u1++;
  auto isLeg = [&](int c) { return info(c, top - 1).user; };

  // the openings between the legs, each an arch of its span
  struct Span { int a, b, model, y0; };
  std::vector<Span> spans;
  for (int c = u0; c <= u1;) {
    if (isLeg(c)) { c++; continue; }
    const int a = c;
    while (c <= u1 && !isLeg(c)) c++;
    const int b = c - 1;
    if (a - 1 < u0 || b + 1 > u1) continue;  // (no leg at this end of the row yet)
    const int n = b - a + 1;
    const int id = reg.modelId(F.kind + "_arch_" + std::to_string(n));
    if (id < 0) {
      int widest = 0;
      while (reg.modelId(F.kind + "_arch_" + std::to_string(widest + 1)) >= 0) widest++;
      if (why) *why = "An opening " + std::to_string(n) + " wide is wider than the widest arch (" + std::to_string(widest) + ")";
      continue;
    }
    const int hn = std::max(1, (int)std::lround(reg.model(id).cells[1]));
    spans.push_back({a, b, id, top - hn + 1});
  }
  if (spans.empty()) return out;

  // the arches this group built before (their top row on its top row): taken down where the new ones go, their laid
  // cells left as builders. Other groups' arches (another top row) stay as they are: where one shares a leg with
  // this group the new arches' pieces join its pieces there, nothing else changes in those cells
  struct Old { ivec3 own; Layer l; };
  std::vector<Old> olds;
  for (int c = u0; c <= u1; c++) {
    const BlockState& s = reg.state(get(F.at(c, top)));
    for (int i = 0; i < s.n; i++) {
      const Layer& l = s.l[i];
      if (!F.ours(l) || !isBuilt(reg.model(l.model).archPart)) continue;
      const Xform& x = reg.xform(l.xf);
      const ivec3 own = F.at(c, top) - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      ivec3 lo, hi;
      reg.blockCells(l, lo, hi);
      if (own.y + hi.y != top || own[F.ua] + lo[F.ua] < u0 || own[F.ua] + hi[F.ua] > u1) continue;
      bool dup = false;
      for (const Old& o : olds) dup = dup || (o.own == own && o.l.model == l.model && reg.xform(o.l.xf).sameBlock(x));
      if (!dup) olds.push_back({own, l});
    }
  }
  auto oldPiece = [&](ivec3 c, const Layer& l) {
    if (!isBuilt(reg.model(l.model).archPart)) return false;
    const Xform& x = reg.xform(l.xf);
    for (const Old& o : olds) {
      const Xform& ox = reg.xform(o.l.xf);
      if (o.l.model == l.model && o.l.rot == l.rot && ox.sameBlock(x) &&
          o.own == c - ivec3(x.piece[0], x.piece[1], x.piece[2]))
        return true;
    }
    return false;
  };
  auto foreign = [&](ivec3 c, const Layer& l) {  // a piece of another group's arch
    return F.ours(l) && isBuilt(reg.model(l.model).archPart) && !oldPiece(c, l);
  };

  // what each cell gets: the arches' pieces; over an end leg the arch's end (its outer half); then the legs' jambs
  // (facing each opening beside them, this group's or another's) with an impost under each springing, and the halves
  // of piers no arch fills
  struct New { std::vector<Layer> arch, leg; };
  std::map<int64_t, New> fresh;
  const int rotRun = rotAlong(F.dir(1)), rotBack = rotAlong(F.dir(-1));
  auto lay = [&](int model, int rot, int tu, int y0, int off0, bool leg) {
    Xform x = reg.withNatural(model, Xform());
    x.off[0] = (int8_t)off0;
    x.off[1] = 0;
    Layer L = F.layer(model, rot);
    for (const BuildPiece& pc : blockPieces(reg, &L, 1, x, F.at(tu, y0)))
      if (pc.n) {
        New& v = fresh[key(pc.cell[F.ua], pc.cell.y)];
        (leg ? v.leg : v.arch).push_back(pc.l[0]);
      }
  };
  for (const Span& s : spans) {
    const int W = (int)std::lround(reg.model(s.model).cells[0]);  // (the span and half a leg each side)
    const int tu = s.a + W / 2 - 1;
    lay(s.model, rotRun, tu, s.y0, 16 * s.a - 16 + 8 * W - 16 * tu, false);  // (its left end half into the left leg)
  }
  std::set<int> legs;
  for (const Span& s : spans) {
    legs.insert(s.a - 1);
    legs.insert(s.b + 1);
  }
  const int half = reg.modelId(F.kind + "_arch_half");
  for (int c : legs) {
    const Span *left = nullptr, *right = nullptr;
    for (const Span& s : spans) {
      if (s.b + 1 == c) left = &s;
      if (s.a - 1 == c) right = &s;
    }
    // an end leg: the arch's end over its outer half (drawn for the left end: turned round at the right one)
    const Span* one = left && !right ? left : right && !left ? right : nullptr;
    if (one) {
      const int e = reg.modelId(reg.model(one->model).name + "_end");
      if (e >= 0) lay(e, one == right ? rotRun : rotBack, c, one->y0, 0, true);
    }
    // the springing each side: this group's arch there, or another group's whose pier is this leg
    int springL = left ? left->y0 : INT_MAX, springR = right ? right->y0 : INT_MAX;
    auto otherArches = [&](int y) {
      const BlockState& s = reg.state(get(F.at(c, y)));
      for (int i = 0; i < s.n; i++) {
        const Layer& l = s.l[i];
        if (!foreign(F.at(c, y), l) || reg.model(l.model).archPart != (uint8_t)ArchPart::Built) continue;
        const Xform& x = reg.xform(l.xf);
        ivec3 lo, hi;
        reg.blockCells(l, lo, hi);
        const int y0 = y - x.piece[1] + lo.y;
        if (x.piece[F.ua] == hi[F.ua]) springL = std::min(springL, y0);  // (its pier at its +u end: the arch to -u)
        else if (x.piece[F.ua] == lo[F.ua]) springR = std::min(springR, y0);
      }
    };
    for (int y = top; y > top - 64 && info(c, y).user; y--) otherArches(y);
    for (int y = top + 1; y < top + 64 && info(c, y).user; y++) otherArches(y);
    const int sides = (springL < INT_MAX ? 1 : 0) + (springR < INT_MAX ? 1 : 0);
    for (int y = top; y > top - 64 && info(c, y).user; y--) {
      auto& v = fresh[key(c, y)].leg;
      const bool inL = left && y >= left->y0, inR = right && y >= right->y0;
      if (inL || inR) {  // a pier between arches of two heights: the half the lower one leaves
        if (half >= 0 && left && !inL) v.push_back(F.layer(half, rotRun));   // (its -u half)
        if (half >= 0 && right && !inR) v.push_back(F.layer(half, rotBack));  // (its +u half)
        continue;
      }
      if (y >= springL || y >= springR) continue;  // (another group's arch holds this cell)
      const std::string s2 = sides == 2 ? "2" : "";
      int id = y == springL - 1 || y == springR - 1 ? reg.modelId(F.kind + "_arch_impost" + s2) : -1;
      if (id < 0) id = reg.modelId(F.kind + "_arch_jamb" + s2);
      if (id >= 0) v.push_back(F.layer(id, sides == 2 || springR < INT_MAX ? rotRun : rotBack));
    }
  }

  std::set<int64_t> cells;
  for (auto& e : fresh) cells.insert(e.first);
  for (const Old& o : olds) {
    ivec3 lo, hi;
    reg.blockCells(o.l, lo, hi);
    for (int pz = lo.z; pz <= hi.z; pz++)
      for (int py = lo.y; py <= hi.y; py++)
        for (int px = lo.x; px <= hi.x; px++) {
          const ivec3 c = o.own + ivec3(px, py, pz);
          if (c[2 - F.ua] == cell[2 - F.ua]) cells.insert(key(c[F.ua], c.y));
        }
  }

  for (int64_t k : cells) {
    const ivec3 c = F.at((int)(k >> 32), (int)(int32_t)(uint32_t)k);
    const uint32_t cur = get(c);
    const BlockState& s = reg.state(cur);
    auto f = fresh.find(k);
    bool other = false;
    for (int i = 0; i < s.n; i++) other = other || foreign(c, s.l[i]);
    if (f != fresh.end() && other && !legs.count(c[F.ua])) continue;  // (another arch there: left as it is)
    if (f != fresh.end() && !other && !info(c[F.ua], c.y).member && cur) f = fresh.end();  // (never into other blocks)
    const bool arch = f != fresh.end() && !f->second.arch.empty();
    std::vector<Layer> ls;
    for (int i = 0; i < s.n; i++) {
      const Layer& l = s.l[i];
      if (!F.ours(l)) { ls.push_back(l); continue; }
      if (foreign(c, l)) {  // (its end gives way where a new arch now takes that half of the leg)
        if (!arch || reg.model(l.model).archPart != (uint8_t)ArchPart::End) ls.push_back(l);
        continue;
      }
      if (oldPiece(c, l)) {
        bool topRow, pier;
        builtWhere(reg, l, topRow, pier);
        if (f == fresh.end() && (topRow || pier)) ls.push_back(F.layer(builder, rotRun));  // (laid there: a builder again)
        continue;
      }
      if (f == fresh.end() || (other && !arch)) ls.push_back(l);  // (else our parts give way to the new ones)
    }
    if (f != fresh.end()) {
      for (const Layer& l : f->second.arch) ls.push_back(l);
      if (!other)
        for (const Layer& l : f->second.leg) ls.push_back(l);
    }
    if ((int)ls.size() > MAX_LAYERS) continue;
    const uint32_t ns = ls.empty() ? 0 : reg.internLayers(ls.data(), (int)ls.size());
    if (ns != cur) out.push_back({c, ns});
  }
  return out;
}
}  // namespace

std::vector<std::pair<ivec3, uint32_t>> archBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                  std::string* why) {
  const BlockState& st = reg.state(get(cell));
  int bi = -1;
  for (int i = 0; i < st.n && bi < 0; i++) {
    const ModelDef* m = archModel(reg, st.l[i]);
    if (m && m->archPart == (uint8_t)ArchPart::Builder && !st.l[i].xf && runAxis(st.l[i]) >= 0) bi = i;
  }
  if (bi < 0) return {};
  // along the way it faces first, then across (a builder placed against a block's side faces out of it)
  const Layer placed = st.l[bi];
  const int ua = runAxis(placed);
  std::string w1, w2;
  auto out = buildAlong(reg, get, cell, placed, ua, &w1);
  if (out.empty()) out = buildAlong(reg, get, cell, placed, 2 - ua, &w2);
  if (why) *why = out.empty() ? (w1.empty() ? w2 : w1) : "";
  return out;
}
