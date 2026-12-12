// Trivox commands: areas, what-block tests, and the cells a block fills.
#include "cmd/cmdutil.h"
#include "cmd/host.h"
#include "cmd/lexer.h"
#include "cmd/vocab.h"
#include "world/world.h"
#include "world/chunk.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace cmd {

// ------------------------------------------------------------------ reading the world
uint32_t Reader::get(ivec3 p) {
  ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
  if (c != lastC_ || !last_) {
    auto it = chunks_.find(c);
    if (it == chunks_.end()) {
      std::shared_ptr<std::vector<uint32_t>> cells;
      auto ch = w_.chunk(c);
      if (ch && ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready) {
        cells = std::make_shared<std::vector<uint32_t>>(CS3);
        std::lock_guard<std::mutex> l(ch->mu);
        ch->blocks.decode(cells->data());
      }
      if (chunks_.size() > 4096) chunks_.clear();  // (a long flood: keep memory in check)
      it = chunks_.emplace(c, cells).first;
    }
    lastC_ = c;
    last_ = it->second.get();
    if (!last_) {
      missing = true;
      lastC_ = ivec3(INT32_MIN, 0, 0);
      return 0;
    }
  }
  return (*last_)[(size_t)cidx(p.x & (CS - 1), p.y & (CS - 1), p.z & (CS - 1))];
}
bool Reader::ready(ivec3 p) { return w_.chunkReady(ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS)); }

// ------------------------------------------------------------------ what blocks
// the colour a filter asks of a texture (0xRRGGBB; -1 any, -2 none, -3 some): on a layer's texture A or B
static bool colourIs(const Registry& reg, uint16_t paint, int colour) {
  if (colour == -1) return true;
  if (colour == -2) return paint == 0;
  if (colour == -3) return paint != 0;
  return paint != 0 && (int)reg.paint(paint).rgb() == colour;
}
bool FilterVal::layerMatches(const Registry& reg, const Layer& l) const {
  // (the texture matched, in the colour asked for)
  auto texIs = [&](int tx) {
    return (l.texA == tx && colourIs(reg, l.paintA, colour)) || (l.mix != MIX_NONE && l.texB == tx && colourIs(reg, l.paintB, colour));
  };
  switch (t) {
    case TEX: return texIs(tex) || (colour == -1 && model >= 0 && l.model == model);
    case MODEL: return l.model == model;
    case BOTH: return l.model == model && texIs(tex);
    case NOT: return !kids[0]->layerMatches(reg, l);
    case OR:
      for (auto& k : kids)
        if (k->layerMatches(reg, l)) return true;
      return false;
    case PROP: {
      const TextureDef& a = reg.tex(l.texA);
      if (prop == "anything") return true;
      if (prop == "turned") return l.xf != 0 || l.rot != 0;
      if (prop == "mixed") return l.mix != MIX_NONE;
      if (prop == "coloured") return l.painted();
      if (prop == "uncoloured") return !l.painted();
      if (prop == "colour") return colourIs(reg, l.paintA, colour) || (l.mix != MIX_NONE && colourIs(reg, l.paintB, colour));
      if (prop == "glowing") return a.glow > 0 || (l.mix != MIX_NONE && reg.tex(l.texB).glow > 0);
      if (prop == "explosive") return a.explosive > 0 || (l.mix != MIX_NONE && reg.tex(l.texB).explosive > 0);
      if (prop == "command") return a.name == "command" || (l.mix != MIX_NONE && reg.tex(l.texB).name == "command");
      if (prop == "liquid") return a.physics == Physics::Liquid;
      if (prop == "gas") return a.physics == Physics::Gas;
      if (prop == "powder") return a.physics == Physics::Powder;
      if (prop == "transparent") return a.alpha != AlphaMode::Opaque;
      if (prop == "opaque") return a.alpha == AlphaMode::Opaque;
      if (prop == "solid") return a.physics == Physics::None || a.physics == Physics::Powder;
      return false;
    }
  }
  return false;
}
bool FilterVal::matches(const Registry& reg, uint32_t s) const {
  if (t == NOT) return !kids[0]->matches(reg, s);
  if (t == OR) {
    for (auto& k : kids)
      if (k->matches(reg, s)) return true;
    return false;
  }
  if (t == PROP) {
    if (prop == "air") return s == 0;
    if (!s) return false;
    const BlockState& st = reg.state(s);
    if (prop == "anything") return true;
    if (prop == "layered") return st.n > 1;
    if (prop == "static") return st.fixed;
    if (prop == "glowing" && (st.flags & SF_EMISSIVE)) return true;
    if (prop == "solid") return (st.flags & SF_COLLIDE) != 0;
    if (prop == "liquid") return st.physics == Physics::Liquid;
    if (prop == "gas") return st.physics == Physics::Gas;
    if (prop == "powder") return st.physics == Physics::Powder;
  }
  if (!s) return false;
  const BlockState& st = reg.state(s);
  for (int i = 0; i < st.n; i++)
    if (layerMatches(reg, st.l[i])) return true;
  return false;
}
std::string FilterVal::describe(const Registry& reg) const {
  auto texName = [&](int id) { return normName(reg.tex(id).name); };
  auto colourName = [&]() -> std::string {
    if (colour == -1) return "";
    if (colour == -2) return "uncoloured ";
    if (colour == -3) return "coloured ";
    const std::string n = reg.colourNameOf((uint32_t)colour);
    return (n.empty() ? hexColour((uint32_t)colour) : n) + " ";
  };
  auto modelName = [&](int id) { return normName(reg.model(id).name); };
  switch (t) {
    case TEX: return colourName() + texName(tex);
    case MODEL: return modelName(model);
    case BOTH: return colourName() + texName(tex) + " " + modelName(model);
    case PROP:
      if (prop == "colour") return colourName() + "blocks";
      return prop == "command" ? "command blocks" : prop;
    case NOT: return "not " + kids[0]->describe(reg);
    case OR: {
      std::string s;
      for (size_t i = 0; i < kids.size(); i++) s += (i ? (i + 1 == kids.size() ? " or " : ", ") : "") + kids[i]->describe(reg);
      return s;
    }
  }
  return "?";
}

// ------------------------------------------------------------------ areas
int64_t Region::volume() const {
  if (empty()) return 0;
  return (int64_t)(hi.x - lo.x + 1) * (hi.y - lo.y + 1) * (hi.z - lo.z + 1);
}
int64_t Region::count(Reader* rd) const {
  int64_t n = 0;
  for (int y = lo.y; y <= hi.y; y++)
    for (int z = lo.z; z <= hi.z; z++)
      for (int x = lo.x; x <= hi.x; x++) n += contains(ivec3(x, y, z), rd) ? 1 : 0;
  return n;
}
std::string Region::describe() const {
  if (empty()) return "nothing";
  return std::to_string(hi.x - lo.x + 1) + "\xC3\x97" + std::to_string(hi.y - lo.y + 1) + "\xC3\x97" + std::to_string(hi.z - lo.z + 1);
}

namespace {
// the 12 edges of the box from a to b (corners, in voxels)
void boxLines(vec3 a, vec3 b, std::vector<vec3>& L) {
  const vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z},
                     {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
  static const int e[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
  for (int i : e) L.push_back(c[i]);
}
// a circle of radius r around c, in the plane of axes u and v (0 x, 1 y, 2 z)
void circleLines(vec3 c, float r, int u, int v, std::vector<vec3>& L) {
  const int n = std::clamp((int)(r * 6.0f), 24, 96);
  vec3 prev = c;
  prev[u] += r;
  for (int k = 1; k <= n; k++) {
    float t = 6.2831853f * (float)k / (float)n;
    vec3 p = c;
    p[u] += r * std::cos(t);
    p[v] += r * std::sin(t);
    L.push_back(prev);
    L.push_back(p);
    prev = p;
  }
}
}  // namespace

void Region::outline(std::vector<vec3>& L) const {
  if (empty()) return;
  boxLines(lo.f(), (hi + ivec3(1, 1, 1)).f(), L);
}

namespace {
ivec3 vmin(ivec3 a, ivec3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
ivec3 vmax(ivec3 a, ivec3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
bool inBox(ivec3 p, ivec3 lo, ivec3 hi) {
  return p.x >= lo.x && p.y >= lo.y && p.z >= lo.z && p.x <= hi.x && p.y <= hi.y && p.z <= hi.z;
}

struct BoxR : Region {
  bool contains(ivec3 p, Reader*) const override { return inBox(p, lo, hi); }
  int64_t count(Reader*) const override { return volume(); }
};
struct SphereR : Region {
  vec3 c;
  float r2;
  bool contains(ivec3 p, Reader*) const override {
    if (!inBox(p, lo, hi)) return false;
    vec3 d = vec3((float)p.x + 0.5f, (float)p.y + 0.5f, (float)p.z + 0.5f) - c;
    return dot(d, d) <= r2;
  }
  void outline(std::vector<vec3>& L) const override {  // three rings through its centre
    float r = std::sqrt(r2);
    circleLines(c, r, 0, 2, L);
    circleLines(c, r, 0, 1, L);
    circleLines(c, r, 2, 1, L);
  }
};
struct CylR : Region {
  vec3 c;
  float r2;
  bool contains(ivec3 p, Reader*) const override {
    if (!inBox(p, lo, hi)) return false;
    float dx = (float)p.x + 0.5f - c.x, dz = (float)p.z + 0.5f - c.z;
    return dx * dx + dz * dz <= r2;
  }
  void outline(std::vector<vec3>& L) const override {  // its bottom and top rings, and four sides
    float r = std::sqrt(r2), y0 = (float)lo.y, y1 = (float)hi.y + 1;
    circleLines(vec3(c.x, y0, c.z), r, 0, 2, L);
    circleLines(vec3(c.x, y1, c.z), r, 0, 2, L);
    const float dx[4] = {r, -r, 0, 0}, dz[4] = {0, 0, r, -r};
    for (int k = 0; k < 4; k++) {
      L.push_back(vec3(c.x + dx[k], y0, c.z + dz[k]));
      L.push_back(vec3(c.x + dx[k], y1, c.z + dz[k]));
    }
  }
};
struct CellsR : Region {
  std::unordered_set<ivec3, IVec3Hash> cells;
  bool contains(ivec3 p, Reader*) const override { return cells.count(p) > 0; }
  int64_t count(Reader*) const override { return (int64_t)cells.size(); }
  void outline(std::vector<vec3>& L) const override {  // each cell while they are few, else their bounds
    if (cells.size() > 64) return Region::outline(L);
    for (ivec3 p : cells) boxLines(p.f(), (p + ivec3(1, 1, 1)).f(), L);
  }
};
struct UnionR : Region {
  RegionP a, b;
  bool contains(ivec3 p, Reader* rd) const override { return a->contains(p, rd) || b->contains(p, rd); }
  void outline(std::vector<vec3>& L) const override {
    a->outline(L);
    b->outline(L);
  }
};
struct ExceptR : Region {
  RegionP a, b;
  bool contains(ivec3 p, Reader* rd) const override { return a->contains(p, rd) && !b->contains(p, rd); }
  void outline(std::vector<vec3>& L) const override {  // (the part taken out shows too)
    a->outline(L);
    b->outline(L);
  }
};
struct InterR : Region {
  RegionP a, b;
  bool contains(ivec3 p, Reader* rd) const override { return a->contains(p, rd) && b->contains(p, rd); }
};
struct FilterR : Region {
  RegionP a;
  FilterP f;
  bool keep = true;
  const Registry* reg = nullptr;
  bool contains(ivec3 p, Reader* rd) const override {
    if (!a->contains(p, rd)) return false;
    if (!rd) return keep;
    return f->matches(*reg, rd->get(p)) == keep;
  }
  void outline(std::vector<vec3>& L) const override { a->outline(L); }  // (where it looks)
};
}  // namespace

RegionP boxRegion(ivec3 a, ivec3 b) {
  auto r = std::make_shared<BoxR>();
  r->lo = vmin(a, b);
  r->hi = vmax(a, b);
  return r;
}
RegionP sphereRegion(vec3 c, float rad) {
  auto r = std::make_shared<SphereR>();
  r->c = c;
  float rr = std::max(0.0f, rad) + 0.5f;
  r->r2 = rr * rr;
  r->lo = ivec3(ifloor(c.x - rr), ifloor(c.y - rr), ifloor(c.z - rr));
  r->hi = ivec3(ifloor(c.x + rr), ifloor(c.y + rr), ifloor(c.z + rr));
  return r;
}
RegionP cylinderRegion(vec3 base, float rad, int h) {
  auto r = std::make_shared<CylR>();
  r->c = base;
  float rr = std::max(0.0f, rad) + 0.5f;
  r->r2 = rr * rr;
  int y0 = ifloor(base.y);
  int y1 = y0 + std::max(1, std::abs(h)) - 1;
  if (h < 0) { y1 = y0; y0 = y0 + h + 1; }
  r->lo = ivec3(ifloor(base.x - rr), y0, ifloor(base.z - rr));
  r->hi = ivec3(ifloor(base.x + rr), y1, ifloor(base.z + rr));
  return r;
}
RegionP cellsRegion(const std::vector<ivec3>& cells) {
  auto r = std::make_shared<CellsR>();
  if (cells.empty()) return r;
  r->lo = r->hi = cells[0];
  for (ivec3 c : cells) {
    r->cells.insert(c);
    r->lo = vmin(r->lo, c);
    r->hi = vmax(r->hi, c);
  }
  return r;
}
RegionP unionRegion(RegionP a, RegionP b) {
  auto r = std::make_shared<UnionR>();
  r->a = a;
  r->b = b;
  r->readsWorld = a->readsWorld || b->readsWorld;
  if (a->empty()) { r->lo = b->lo; r->hi = b->hi; }
  else if (b->empty()) { r->lo = a->lo; r->hi = a->hi; }
  else { r->lo = vmin(a->lo, b->lo); r->hi = vmax(a->hi, b->hi); }
  return r;
}
RegionP exceptRegion(RegionP a, RegionP b) {
  auto r = std::make_shared<ExceptR>();
  r->a = a;
  r->b = b;
  r->readsWorld = a->readsWorld || b->readsWorld;
  r->lo = a->lo;
  r->hi = a->hi;
  return r;
}
RegionP intersectRegion(RegionP a, RegionP b) {
  auto r = std::make_shared<InterR>();
  r->a = a;
  r->b = b;
  r->readsWorld = a->readsWorld || b->readsWorld;
  r->lo = vmax(a->lo, b->lo);
  r->hi = vmin(a->hi, b->hi);
  return r;
}
RegionP filterRegion(RegionP a, FilterP f, bool keep) {
  auto r = std::make_shared<FilterR>();
  r->a = a;
  r->f = f;
  r->keep = keep;
  r->reg = g_reg;
  r->readsWorld = true;
  r->lo = a->lo;
  r->hi = a->hi;
  return r;
}

// ------------------------------------------------------------------ areas kept with the world (zones)
namespace {
Json ivJson(ivec3 v) {
  Json a = Json::array();
  a.push(v.x);
  a.push(v.y);
  a.push(v.z);
  return a;
}
Json fvJson(vec3 v) {
  Json a = Json::array();
  a.push((double)v.x);
  a.push((double)v.y);
  a.push((double)v.z);
  return a;
}
ivec3 jsonIv(const Json& j) { return ivec3(j[(size_t)0].i(), j[(size_t)1].i(), j[(size_t)2].i()); }
vec3 jsonFv(const Json& j) { return vec3((float)j[(size_t)0].num(), (float)j[(size_t)1].num(), (float)j[(size_t)2].num()); }
}  // namespace

Json regionJson(const RegionP& r) {
  if (!r) return Json();
  Json j = Json::object();
  j["lo"] = ivJson(r->lo);
  j["hi"] = ivJson(r->hi);
  if (dynamic_cast<const BoxR*>(r.get())) {
    j["box"] = true;
  } else if (auto s = dynamic_cast<const SphereR*>(r.get())) {
    j["sphere"] = fvJson(s->c);
    j["r2"] = (double)s->r2;
  } else if (auto c = dynamic_cast<const CylR*>(r.get())) {
    j["cylinder"] = fvJson(c->c);
    j["r2"] = (double)c->r2;
  } else if (auto cs = dynamic_cast<const CellsR*>(r.get())) {
    if (cs->cells.size() > 200000) return Json();
    std::vector<ivec3> v(cs->cells.begin(), cs->cells.end());
    std::sort(v.begin(), v.end(), [](ivec3 a, ivec3 b) { return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x; });
    Json a = Json::array();
    for (ivec3 p : v) a.push(ivJson(p));
    j["cells"] = a;
  } else {
    const char* op = nullptr;
    RegionP a, b;
    if (auto u = dynamic_cast<const UnionR*>(r.get())) op = "and", a = u->a, b = u->b;
    else if (auto e = dynamic_cast<const ExceptR*>(r.get())) op = "except", a = e->a, b = e->b;
    else if (auto x = dynamic_cast<const InterR*>(r.get())) op = "inside", a = x->a, b = x->b;
    if (!op) return Json();  // (what blocks are where: it changes, so it is not kept)
    Json ja = regionJson(a), jb = regionJson(b);
    if (ja.isNull() || jb.isNull()) return Json();
    Json k = Json::array();
    k.push(ja);
    k.push(jb);
    j[op] = k;
  }
  return j;
}

RegionP regionFromJson(const Json& j) {
  if (j.type != Json::Obj) return nullptr;
  ivec3 lo = jsonIv(j["lo"]), hi = jsonIv(j["hi"]);
  RegionP out;
  if (j.has("box")) {
    out = boxRegion(lo, hi);
  } else if (j.has("sphere") || j.has("cylinder")) {
    const bool sph = j.has("sphere");
    vec3 c = jsonFv(j[sph ? "sphere" : "cylinder"]);
    float r2 = (float)j["r2"].num();
    if (sph) {
      auto s = std::make_shared<SphereR>();
      s->c = c;
      s->r2 = r2;
      s->lo = lo;
      s->hi = hi;
      out = s;
    } else {
      auto s = std::make_shared<CylR>();
      s->c = c;
      s->r2 = r2;
      s->lo = lo;
      s->hi = hi;
      out = s;
    }
  } else if (j.has("cells")) {
    std::vector<ivec3> v;
    for (auto& c : j["cells"].a) v.push_back(jsonIv(c));
    out = cellsRegion(v);
  } else {
    for (const char* op : {"and", "except", "inside"}) {
      if (!j.has(op) || j[op].size() != 2) continue;
      RegionP a = regionFromJson(j[op][(size_t)0]), b = regionFromJson(j[op][(size_t)1]);
      if (!a || !b) return nullptr;
      std::string o = op;
      out = o == "and" ? unionRegion(a, b) : o == "except" ? exceptRegion(a, b) : intersectRegion(a, b);
    }
  }
  return out;
}

bool floodFill(Reader& rd, ivec3 start, const std::function<bool(ivec3, uint32_t)>& pass, int64_t max,
               std::vector<ivec3>& out) {
  out.clear();
  if (!rd.ready(start) || !pass(start, rd.get(start))) return true;
  std::unordered_set<ivec3, IVec3Hash> seen;
  std::vector<ivec3> stack{start};
  seen.insert(start);
  while (!stack.empty()) {
    ivec3 p = stack.back();
    stack.pop_back();
    out.push_back(p);
    if ((int64_t)out.size() > max) return false;
    for (int f = 0; f < 6; f++) {
      ivec3 q = p + DIRS[f];
      if (seen.count(q)) continue;
      seen.insert(q);
      if (!rd.ready(q)) continue;
      if (pass(q, rd.get(q))) stack.push_back(q);
    }
  }
  return true;
}

// ------------------------------------------------------------------ blocks
uint32_t BlockVal::stateAt(Registry& reg, ivec3 c, ivec3 lo, ivec3 hi) const {
  if (air) return 0;
  switch (variety) {
    case BlockAst::SINGLE: {
      if (pieces.size() <= 1) {
        if (yawStates[0]) return yawStates[hash3i(c.x, c.y, c.z, 77) & 3];
        return state;
      }
      // a bigger block: one every few cells, each cell its piece of it
      ivec3 period = pmax - pmin + ivec3(1, 1, 1);
      ivec3 off(floormod(c.x - lo.x, period.x), floormod(c.y - lo.y, period.y), floormod(c.z - lo.z, period.z));
      off = off + pmin;
      for (auto& p : pieces)
        if (p.cell == off) return p.n ? reg.internLayers(p.l, p.n) : KEEP;
      return KEEP;
    }
    case BlockAst::WEIGHTED:
    case BlockAst::RANDOM: {
      double total = 0;
      for (auto& ch : choices) total += std::max(0.0, ch.first);
      if (total <= 0 || choices.empty()) return KEEP;
      double r = (double)(hash3i(c.x, c.y, c.z, 4242) & 0xFFFFFF) / (double)0x1000000 * total;
      for (auto& ch : choices) {
        r -= std::max(0.0, ch.first);
        if (r < 0) return ch.second->stateAt(reg, c, lo, hi);
      }
      return choices.back().second->stateAt(reg, c, lo, hi);
    }
    case BlockAst::CHECKER: {
      if (choices.empty()) return KEEP;
      int s = std::max(1, size);
      int k = floordiv(c.x - lo.x, s) + floordiv(c.y - lo.y, s) + floordiv(c.z - lo.z, s);
      return choices[(size_t)floormod(k, (int)choices.size())].second->stateAt(reg, c, lo, hi);
    }
    case BlockAst::STRIPES: {
      if (choices.empty()) return KEEP;
      int s = std::max(1, size);
      int d = (c.x - lo.x) * axis.x + (c.y - lo.y) * axis.y + (c.z - lo.z) * axis.z;
      return choices[(size_t)floormod(floordiv(d, s), (int)choices.size())].second->stateAt(reg, c, lo, hi);
    }
    case BlockAst::GRADIENT: {
      if (choices.size() < 2) return KEEP;
      ivec3 a = axis;
      int span = std::abs((hi.x - lo.x) * a.x + (hi.y - lo.y) * a.y + (hi.z - lo.z) * a.z);
      int d = (c.x - lo.x) * a.x + (c.y - lo.y) * a.y + (c.z - lo.z) * a.z;
      if (a.x + a.y + a.z < 0) d += span;  // (going down, west or north: from the other end)
      double t = span > 0 ? (double)d / (double)span : 0.5;
      double r = (double)(hash3i(c.x, c.y, c.z, 9191) & 0xFFFF) / 65536.0;
      return choices[r < t ? 1 : 0].second->stateAt(reg, c, lo, hi);
    }
  }
  return KEEP;
}

namespace {
std::string layerText(const Registry& reg, const Layer& l) {
  std::string s = normName(reg.tex(l.texA).name);
  if (l.paintA) s += " coloured " + paintWords(reg, l.paintA);
  if (l.mix != MIX_NONE) {
    s += " and " + normName(reg.tex(l.texB).name);
    if (l.paintB) s += " coloured " + paintWords(reg, l.paintB);
    s += " " + Vocab::mixName(l.mix);
    int ap = Vocab::mixAmountParam(l.mix);
    if (ap >= 0) s += " " + std::to_string((int)std::lround(l.p[ap] * 100.0 / 255.0)) + "%";
  }
  if (l.model != (uint16_t)reg.modelFull) s += " " + normName(reg.model(l.model).name);
  return s;
}
}  // namespace

std::string BlockVal::describe(const Registry& reg) const {
  if (air) return "air";
  switch (variety) {
    case BlockAst::SINGLE: {
      if (pieces.empty() || !pieces[0].n) return "air";
      std::string s;
      for (int i = 0; i < pieces[0].n; i++) s += (i ? " + " : "") + layerText(reg, pieces[0].l[i]);
      return s;
    }
    case BlockAst::CHECKER: return "a checker of " + std::to_string(choices.size()) + " blocks";
    case BlockAst::STRIPES: return "stripes of " + std::to_string(choices.size()) + " blocks";
    case BlockAst::GRADIENT: return "a gradient";
    default: return "a mix of " + std::to_string(choices.size()) + " blocks";
  }
}

std::string Val::show(const Registry& reg) const {
  switch (t) {
    case NONE: return "nothing";
    case NUM: return fmtNum(num);
    case TEXT: return text;
    case BOOL: return num != 0 ? "yes" : "no";
    case POS: {
      if (pos.empty()) return "nowhere";
      std::string s = fmtPos(pos[0].cell);
      if (pos.size() > 1) s += " and " + std::to_string(pos.size() - 1) + " more";
      return s;
    }
    case AREA: return area ? area->describe() + " from " + fmtPos(area->lo) + " to " + fmtPos(area->hi) : "nothing";
    case BLOCK: return block ? block->describe(reg) : "air";
    case FILTER: return filter ? filter->describe(reg) : "?";
    case PLAYERS: return std::to_string(players.size()) + " player" + (players.size() == 1 ? "" : "s");
  }
  return "?";
}

std::string fmtCount(int64_t n) {
  std::string d = std::to_string(n < 0 ? -n : n), out;
  int k = 0;
  for (size_t i = d.size(); i-- > 0;) {
    out.insert(out.begin(), d[i]);
    if (++k % 3 == 0 && i > 0) out.insert(out.begin(), ',');
  }
  return n < 0 ? "-" + out : out;
}
std::string fmtNum(double v) {
  if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15) return fmtCount((int64_t)std::llround(v));
  char b[64];
  std::snprintf(b, sizeof b, "%.4g", v);
  return b;
}
std::string fmtPos(ivec3 p) { return std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z); }

}  // namespace cmd
