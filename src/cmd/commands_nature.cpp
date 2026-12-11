// Trivox commands: the land and what happens to it. The ground of an area column by column (smooth, raise, lower,
// flatten, roughen, hill, crater: each column keeps what it is made of, what stood on it moves with it, and smooth
// leans slopes against the steps it leaves), what lies on it (cover, scatter, naturalize), water (flood, drain), fire
// and blasts (ignite, extinguish, explode, nuke), things coming loose (drop, launch), the shape of what is built
// (erode, dilate, hollow, line, curve, reshape, unmix), the selection (expand, contract), and where things are
// (biome, spawnpoint). Trees, forests and structures are in commands_gen.cpp.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include "arch/slope.h"
#include "arch/sweep.h"
#include "cmd/cmdutil.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "core/util.h"
#include "gen/worldgen.h"
#include "world/chunk.h"
#include "world/world.h"

namespace cmd {

void addGenCommands(std::vector<CmdDef>& out);  // commands_gen.cpp

// solid ground: something you stand on that fills its cell (not a slope, plant, liquid or piece)
bool isGround(const Registry& reg, uint32_t s) {
  if (!s) return false;
  const BlockState& b = reg.state(s);
  if (!b.n || !(b.flags & SF_COLLIDE) || (b.flags & (SF_LIQUID | SF_PIECE))) return false;
  return reg.model(b.l[0].model).volume >= 0.75f;
}

namespace {

ivec3 vmin3(ivec3 a, ivec3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
ivec3 vmax3(ivec3 a, ivec3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
vec3 mid(ivec3 c) { return vec3((float)c.x + 0.5f, (float)c.y + 0.5f, (float)c.z + 0.5f); }
int faceOf(ivec3 d) {
  for (int f = 0; f < 6; f++)
    if (DIRS[f] == d) return f;
  return -1;
}
bool isSolid(const Registry& reg, uint32_t s) {
  if (!s) return false;
  const BlockState& b = reg.state(s);
  return (b.flags & SF_COLLIDE) && !(b.flags & SF_LIQUID);
}
// the same material as a whole cube
uint32_t fullOf(Registry& reg, uint32_t s) {
  const BlockState& b = reg.state(s);
  if (!b.n) return 0;
  Layer l = b.l[0];
  l.model = (uint16_t)reg.modelFull;
  l.rot = 0;
  l.xf = 0;
  return reg.internLayers(&l, 1);
}


}  // namespace

// Reads a box (air too, as 0), lets `edit` change a copy, and makes the edits from what changed (only within `keep`,
// when given). The box is limited like any edit.
int startGrid(Exec& ex, ivec3 lo, ivec3 hi, std::function<void(Grid& g, const Grid& was)> edit, std::function<void(EditOp&)> done,
              RegionP keep) {
  RegionP box = boxRegion(lo, hi);
  if (box->empty()) return ex.fail("that area is empty"), RES_ERR;
  auto op = std::make_unique<EditOp>();
  op->area = box;
  op->readAir = false;
  op->plan = [lo, hi, edit, keep](EditOp& o) {
    Grid was;
    was.init(lo, hi);
    was.fill(o.read);
    Grid g = was;
    edit(g, was);
    g.diff(was, o.list, keep && !keep->readsWorld ? keep.get() : nullptr);
  };
  op->done = std::move(done);
  return ex.edit(std::move(op));
}

namespace {

// the area a command works on: the one it names, else the selection, else around you
bool areaOrDefault(Exec& ex, const NodeP& n, RegionP& out, std::string& where) {
  if (n) return ex.area(n, out);
  out = ex.defaultArea(where);
  return true;
}

// ------------------------------------------------------------------ the ground, column by column
struct Ground {
  Grid* g = nullptr;
  std::vector<int> h;  // top ground cell of each column (lo.y - 1: none)
  int& top(int x, int z) { return h[(size_t)(z - g->lo.z) * g->nx + (size_t)(x - g->lo.x)]; }
  void find(Registry& reg) {
    h.assign((size_t)g->nx * g->nz, g->lo.y - 1);
    for (int z = g->lo.z; z <= g->hi.z; z++)
      for (int x = g->lo.x; x <= g->hi.x; x++)
        for (int y = g->hi.y; y >= g->lo.y; y--)
          if (isGround(reg, g->get(ivec3(x, y, z)))) {
            top(x, z) = y;
            break;
          }
  }
};

// Moves the ground of each column of the grid to the height `target` gives it (lo.y - 1: no ground): each keeps its
// top block on top and what was under it beneath; what stood on it (a plant, a stone) moves with it. With slopes,
// a slope leans against each step of one block that is left (made of the higher side's top).
struct Reshape {
  bool slopes = false;
  uint32_t topWith = 0, subWith = 0;  // (a hill of sand: what new ground is made of)
  RegionP only;                       // columns of this area only (its shape)
};
void reshapeGround(Registry& reg, const WorldGen& gen, Grid& g, const std::function<int(int, int, int)>& target, const Reshape& o) {
  Ground gr{&g, {}};
  gr.find(reg);
  const auto& S = gen.S;
  const Grid was = g;
  std::vector<int> nt(gr.h.size());
  for (int z = g.lo.z; z <= g.hi.z; z++)
    for (int x = g.lo.x; x <= g.hi.x; x++) {
      int h0 = gr.top(x, z);
      size_t k = (size_t)(z - g.lo.z) * g.nx + (size_t)(x - g.lo.x);
      nt[k] = h0;
      if (o.only && !o.only->contains(ivec3(x, std::max(g.lo.y, std::min(g.hi.y, h0)), z), nullptr)) continue;
      int H = std::max(g.lo.y - 1, std::min(g.hi.y, target(x, z, h0)));
      // its materials (a column with no ground: dirt under grass)
      uint32_t topS = o.topWith, subS = o.subWith;
      if (h0 >= g.lo.y) {
        if (!topS) topS = fullOf(reg, was.get(ivec3(x, h0, z)));
        uint32_t under = was.get(ivec3(x, h0 - 1, z));
        if (!subS) subS = (h0 - 1 >= g.lo.y && isGround(reg, under)) ? fullOf(reg, under) : topS;
      }
      if (!topS) topS = S.grass;
      if (!subS) subS = S.dirt;
      // what stands on it
      uint32_t deco = h0 + 1 <= g.hi.y ? was.get(ivec3(x, h0 + 1, z)) : 0;
      if (deco) {
        const BlockState& b = reg.state(deco);
        bool slope = b.n == 1 && (b.l[0].model == S.mWedge || b.l[0].model == S.mOuter);
        if (isGround(reg, deco) || (b.flags & SF_LIQUID)) deco = 0;
        else if (slope && o.slopes) {
          g.at(ivec3(x, h0 + 1, z)) = 0;  // (old slopes go: new ones are worked out)
          deco = 0;
        }
      }
      nt[k] = H;
      if (H == h0) continue;
      if (H > h0) {
        for (int y = std::max(h0, g.lo.y); y < H; y++) g.at(ivec3(x, y, z)) = subS;
        g.at(ivec3(x, H, z)) = topS;
      } else {
        for (int y = std::max(H + 1, g.lo.y); y <= h0; y++) g.at(ivec3(x, y, z)) = 0;
        if (H >= g.lo.y) g.at(ivec3(x, H, z)) = topS;
      }
      if (deco) {
        if (h0 + 1 > H && h0 + 1 <= g.hi.y) g.at(ivec3(x, h0 + 1, z)) = 0;
        if (H + 1 <= g.hi.y && H + 1 >= g.lo.y && g.get(ivec3(x, H + 1, z)) == 0) g.at(ivec3(x, H + 1, z)) = deco;
      }
    }
  if (!o.slopes || S.mWedge < 0) return;
  const ivec3 side[4] = {ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 0, 1), ivec3(0, 0, -1)};
  for (int z = g.lo.z; z <= g.hi.z; z++)
    for (int x = g.lo.x; x <= g.hi.x; x++) {
      int H = nt[(size_t)(z - g.lo.z) * g.nx + (size_t)(x - g.lo.x)];
      if (H < g.lo.y) continue;
      const BlockState& tb = reg.state(g.get(ivec3(x, H, z)));
      if (!tb.n) continue;
      for (const ivec3& d : side) {
        int nx = x + d.x, nz = z + d.z;
        if (nx < g.lo.x || nx > g.hi.x || nz < g.lo.z || nz > g.hi.z) continue;
        int Hn = nt[(size_t)(nz - g.lo.z) * g.nx + (size_t)(nx - g.lo.x)];
        if (Hn != H - 1) continue;
        ivec3 q(nx, H, nz);
        if (!g.in(q) || g.get(q) != 0) continue;
        if (o.only && !o.only->contains(ivec3(nx, std::max(g.lo.y, std::min(g.hi.y, Hn)), nz), nullptr)) continue;
        Layer l = tb.l[0];
        l.model = (uint16_t)S.mWedge;
        l.rot = (uint8_t)orientationFrom(2, faceOf(d));
        l.xf = 0;
        g.at(q) = reg.internLayers(&l, 1);
      }
    }
}

// a terrain command: reads the box, moves each column's ground to target's height
int startTerrain(Exec& ex, ivec3 lo, ivec3 hi, std::function<int(int, int, int)> target, Reshape o, const std::string& verb,
                 const std::string& what) {
  Registry* reg = &ex.reg;
  const WorldGen* gen = &ex.world.gen();
  if (o.only && o.only->readsWorld) o.only = nullptr;
  return startGrid(ex, lo, hi, [reg, gen, target, o](Grid& g, const Grid&) { reshapeGround(*reg, *gen, g, target, o); },
                   reporter(ex, verb, what));
}

// value noise in 0..1, smooth, about `scale` cells across
float noise2(int x, int z, float scale, uint32_t seed) {
  float fx = (float)x / scale, fz = (float)z / scale;
  int ix = (int)std::floor(fx), iz = (int)std::floor(fz);
  float tx = fx - (float)ix, tz = fz - (float)iz;
  auto h = [&](int a, int b) { return (float)(hash3i(a, 0, b, seed) & 0xffff) / 65535.0f; };
  auto s = [](float t) { return t * t * (3 - 2 * t); };
  float a = h(ix, iz) + (h(ix + 1, iz) - h(ix, iz)) * s(tx);
  float b = h(ix, iz + 1) + (h(ix + 1, iz + 1) - h(ix, iz + 1)) * s(tx);
  return a + (b - a) * s(tz);
}

// the columns of an area and the heights around them: the box a terrain command reads
void terrainBox(const Region& r, int below, int above, ivec3& lo, ivec3& hi) {
  lo = ivec3(r.lo.x, r.lo.y - below, r.lo.z);
  hi = ivec3(r.hi.x, r.hi.y + above, r.hi.z);
}

int runSmooth(Exec& ex, const Stmt& st) {
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, st.object, area, where)) return RES_ERR;
  double times = 1;
  if (NodeP t = ex.ph("times"))
    if (!ex.num(t, times)) return RES_ERR;
  int passes = std::max(1, std::min(20, (int)std::lround(times)));
  ivec3 lo, hi;
  terrainBox(*area, 2, 2, lo, hi);
  Reshape o;
  o.slopes = !ex.flag("blocky");
  o.only = area;
  // the heights, averaged over the columns round each (5 by 5), as often as asked
  auto heights = std::make_shared<std::vector<int>>();
  Registry* reg = &ex.reg;
  const WorldGen* gen = &ex.world.gen();
  auto edit = [reg, gen, o, passes, lo, hi](Grid& g, const Grid&) {
    Ground gr{&g, {}};
    gr.find(*reg);
    int nx = g.nx, nz = g.nz;
    std::vector<float> a(gr.h.size()), b(gr.h.size());
    for (size_t k = 0; k < a.size(); k++) a[k] = (float)gr.h[k];
    for (int p = 0; p < passes; p++) {
      for (int z = 0; z < nz; z++)
        for (int x = 0; x < nx; x++) {
          size_t k = (size_t)z * nx + (size_t)x;
          if (gr.h[k] < g.lo.y) { b[k] = a[k]; continue; }
          float sum = 0, n = 0;
          for (int dz = -2; dz <= 2; dz++)
            for (int dx = -2; dx <= 2; dx++) {
              int qx = x + dx, qz = z + dz;
              if (qx < 0 || qz < 0 || qx >= nx || qz >= nz) continue;
              size_t q = (size_t)qz * nx + (size_t)qx;
              if (gr.h[q] < g.lo.y) continue;
              float wgt = (dx == 0 && dz == 0) ? 2.0f : 1.0f;
              sum += a[q] * wgt;
              n += wgt;
            }
          b[k] = n > 0 ? sum / n : a[k];
        }
      std::swap(a, b);
    }
    auto target = [&](int x, int z, int h0) {
      if (h0 < g.lo.y) return h0;
      return (int)std::lround(a[(size_t)(z - g.lo.z) * nx + (size_t)(x - g.lo.x)]);
    };
    reshapeGround(*reg, *gen, g, target, o);
    (void)lo;
    (void)hi;
  };
  return startGrid(ex, lo, hi, edit, reporter(ex, "Smoothed", where.empty() ? "" : " " + where));
}

int runRaise(Exec& ex, const Stmt& st, bool down) {
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, st.object, area, where)) return RES_ERR;
  double by = 1;
  if (NodeP b = ex.ph("by"))
    if (!ex.blocks(b, by)) return RES_ERR;
  int n = (int)std::lround(std::fabs(by));
  if (n <= 0) return ex.fail("by how much? (raise selection by 3)"), RES_ERR;
  ivec3 lo, hi;
  terrainBox(*area, down ? n + 1 : 1, down ? 1 : n + 1, lo, hi);
  Reshape o;
  o.only = area;
  int s = down ? -n : n;
  return startTerrain(ex, lo, hi, [s](int, int, int h) { return h + s; }, o, down ? "Lowered the ground by" : "Raised the ground by",
                      ": " + plural(n, "block", "blocks") + (where.empty() ? "" : " " + where));
}
int runRaise1(Exec& ex, const Stmt& st) { return runRaise(ex, st, false); }
int runLower(Exec& ex, const Stmt& st) { return runRaise(ex, st, true); }

int runFlatten(Exec& ex, const Stmt& st) {
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, st.object, area, where)) return RES_ERR;
  bool given = false;
  int level = 0;
  if (NodeP t = ex.ph("at")) {
    Anchor a;
    if (!ex.pos1(t, a)) return RES_ERR;
    level = a.cell.y;
    given = true;
  }
  ivec3 lo, hi;
  terrainBox(*area, 8, 8, lo, hi);
  if (given) {
    lo.y = std::min(lo.y, level - 1);
    hi.y = std::max(hi.y, level + 1);
  }
  Reshape o;
  o.only = area;
  Registry* reg = &ex.reg;
  const WorldGen* gen = &ex.world.gen();
  auto edit = [reg, gen, o, given, level](Grid& g, const Grid&) {
    int y = level;
    if (!given) {  // the height most of it has (the median)
      Ground gr{&g, {}};
      gr.find(*reg);
      std::vector<int> hs;
      for (int h : gr.h)
        if (h >= g.lo.y) hs.push_back(h);
      if (hs.empty()) return;
      std::nth_element(hs.begin(), hs.begin() + (std::ptrdiff_t)(hs.size() / 2), hs.end());
      y = hs[hs.size() / 2];
    }
    reshapeGround(*reg, *gen, g, [y](int, int, int h) { return h < -1000000 ? h : y; }, o);
  };
  return startGrid(ex, lo, hi, edit, reporter(ex, "Flattened", where.empty() ? "" : " " + where));
}

int runRoughen(Exec& ex, const Stmt& st) {
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, st.object, area, where)) return RES_ERR;
  double by = 3, scale = 8, seed = 0;
  if (NodeP b = ex.ph("by"))
    if (!ex.blocks(b, by)) return RES_ERR;
  if (NodeP b = ex.ph("scale"))
    if (!ex.blocks(b, scale)) return RES_ERR;
  if (NodeP b = ex.ph("seed"))
    if (!ex.num(b, seed)) return RES_ERR;
  int n = std::max(1, (int)std::lround(std::fabs(by)));
  float sc = std::max(1.0f, (float)scale);
  uint32_t sd = (uint32_t)seed + 977;
  ivec3 lo, hi;
  terrainBox(*area, n + 1, n + 1, lo, hi);
  Reshape o;
  o.only = area;
  o.slopes = ex.flag("slopes");
  return startTerrain(ex, lo, hi,
                      [n, sc, sd](int x, int z, int h) {
                        float v = noise2(x, z, sc, sd) * 0.7f + noise2(x, z, sc * 0.4f, sd + 1) * 0.3f;
                        return h + (int)std::lround((v - 0.5f) * 2.0f * (float)n);
                      },
                      o, "Roughened", where.empty() ? "" : " " + where);
}

// a hill or a crater round a place (radius, height or depth); of: what new ground is made of
int runMound(Exec& ex, const Stmt& st, bool crater) {
  Anchor a;
  NodeP at = st.object ? st.object : ex.ph("at");
  if (at) {
    if (!ex.pos1(at, a)) return RES_ERR;
  } else if (!ex.there(a)) {
    return RES_ERR;
  }
  double r = crater ? 8 : 12, hgt = crater ? 6 : 8;
  if (NodeP n = ex.ph("radius"))
    if (!ex.blocks(n, r)) return RES_ERR;
  if (NodeP n = ex.ph(crater ? "depth" : "height"))
    if (!ex.blocks(n, hgt)) return RES_ERR;
  if (r < 1 || r > 200) return ex.fail("a radius of 1 to 200 blocks"), RES_ERR;
  if (hgt < 1 || hgt > 120) return ex.fail(std::string(crater ? "a depth" : "a height") + " of 1 to 120 blocks"), RES_ERR;
  Reshape o;
  if (NodeP w = ex.ph("of")) {
    BlockP b;
    if (!ex.block(w, b)) return RES_ERR;
    if (!b->air) o.topWith = o.subWith = b->state;
  }
  o.slopes = !ex.flag("blocky");
  float R = (float)r, H = (float)hgt;
  float reach = crater ? R * 1.5f : R;
  int ir = (int)std::ceil(reach);
  ivec3 c = a.cell;
  ivec3 lo(c.x - ir, c.y - (crater ? (int)H + 8 : 24), c.z - ir), hi(c.x + ir, c.y + (crater ? 12 : (int)H + 24), c.z + ir);
  auto target = [c, R, H, crater](int x, int z, int h) {
    float dx = (float)(x - c.x), dz = (float)(z - c.z);
    float t = std::sqrt(dx * dx + dz * dz) / R;
    if (!crater) {
      if (t >= 1) return h;
      float f = 0.5f + 0.5f * std::cos(t * PI);  // a smooth rounded hill
      return h + (int)std::lround(H * f);
    }
    float d = 0;
    if (t < 1) d -= H * (1 - t * t);                       // the bowl
    if (t > 0.6f) d += H * 0.25f * std::exp(-((t - 1.0f) * (t - 1.0f)) / 0.05f);  // its rim
    return h + (int)std::lround(d);
  };
  return startTerrain(ex, lo, hi, target, o, crater ? "Made a crater:" : "Made a hill:", " at " + fmtPos(c));
}
int runHill(Exec& ex, const Stmt& st) { return runMound(ex, st, false); }
int runCrater(Exec& ex, const Stmt& st) { return runMound(ex, st, true); }

// ------------------------------------------------------------------ on the ground
// cover: a layer on everything solid that faces the sky in the area (or only on what matches)
int runCover(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (st.object) {
    if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  BlockP blk;
  if (!ex.block(ex.ph("with"), blk)) return RES_ERR;
  if (blk->air) return ex.fail("cover with what? (cover selection with snow)"), RES_ERR;
  double depth = 1;
  if (NodeP d = ex.ph("depth"))
    if (!ex.blocks(d, depth)) return RES_ERR;
  int n = std::max(1, std::min(64, (int)std::lround(depth)));
  Registry* reg = &ex.reg;
  RegionP keep = area->readsWorld ? nullptr : area;
  ivec3 lo = area->lo, hi = area->hi + ivec3(0, n, 0);
  auto edit = [reg, f, blk, n, keep, lo, hi](Grid& g, const Grid& was) {
    for (int z = g.lo.z; z <= g.hi.z; z++)
      for (int x = g.lo.x; x <= g.hi.x; x++)
        for (int y = g.hi.y; y >= g.lo.y; y--) {
          ivec3 p(x, y, z);
          uint32_t s = was.get(p);
          if (!s) continue;
          if (!isSolid(*reg, s)) break;  // (under water or a plant: not open to the sky)
          if (keep && !keep->contains(p, nullptr)) break;
          if (f && !f->matches(*reg, s)) break;
          for (int k = 1; k <= n; k++) {
            ivec3 q(x, y + k, z);
            if (!g.in(q) || was.get(q)) break;
            g.at(q) = blk->stateAt(*reg, q, lo, hi);
          }
          break;
        }
  };
  return startGrid(ex, lo, hi, edit, reporter(ex, "Covered with", " of " + blk->describe(ex.reg)));
}

// scatter: things here and there on top of what matches (flowers on grass), at a chance per cell
int runScatter(Exec& ex, const Stmt& st) {
  BlockP blk;
  if (!ex.block(st.object, blk)) return RES_ERR;
  if (blk->air) return ex.fail("scatter what? (scatter tuft of plant grass on grass)"), RES_ERR;
  FilterP on;
  if (NodeP o = ex.ph("on"))
    if (!ex.filter(o, on)) return RES_ERR;
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, ex.ph("in"), area, where)) return RES_ERR;
  double chance = 10, seed = 0;
  if (NodeP c = ex.ph("chance"))
    if (!ex.num(c, chance)) return RES_ERR;
  if (NodeP s = ex.ph("seed"))
    if (!ex.num(s, seed)) return RES_ERR;
  if (NodeP c = ex.ph("chance"))
    if (c->unit == "%" || chance < 1) chance *= 100;  // (20% and 0.2 are both 20 in a hundred)
  float pc = (float)std::max(0.0, std::min(100.0, chance)) / 100.0f;
  uint32_t sd = (uint32_t)seed * 7919u + 31u;
  Registry* reg = &ex.reg;
  RegionP keep = area->readsWorld ? nullptr : area;
  ivec3 lo = area->lo, hi = area->hi + ivec3(0, 1, 0);
  auto edit = [reg, on, blk, pc, sd, keep, lo, hi](Grid& g, const Grid& was) {
    for (int z = g.lo.z; z <= g.hi.z; z++)
      for (int x = g.lo.x; x <= g.hi.x; x++)
        for (int y = g.hi.y - 1; y >= g.lo.y; y--) {
          ivec3 p(x, y, z);
          uint32_t s = was.get(p);
          if (!s) continue;
          if (!isSolid(*reg, s) || (on && !on->matches(*reg, s))) break;
          ivec3 q(x, y + 1, z);
          if (keep && !keep->contains(q, nullptr) && !keep->contains(p, nullptr)) break;
          if (was.get(q)) break;
          if ((float)(hash3i(x, y, z, sd) & 0xffff) / 65536.0f >= pc) break;
          uint32_t v = blk->stateAt(*reg, q, lo, hi);
          if (v != BlockVal::KEEP) g.at(q) = v;
          break;
        }
  };
  return startGrid(ex, lo, hi, edit, reporter(ex, "Scattered", " of " + blk->describe(ex.reg)));
}

// naturalize: the solid ground of an area as nature has it (grass on top, dirt under it, stone deeper)
int runNaturalize(Exec& ex, const Stmt& st) {
  RegionP area;
  std::string where;
  if (!areaOrDefault(ex, st.object, area, where)) return RES_ERR;
  double depth = 3;
  if (NodeP d = ex.ph("depth"))
    if (!ex.blocks(d, depth)) return RES_ERR;
  int dd = std::max(0, std::min(32, (int)std::lround(depth)));
  Registry* reg = &ex.reg;
  const auto& S = ex.world.gen().S;
  uint32_t grass = S.grass, dirt = S.dirt, stone = S.stone;
  RegionP keep = area->readsWorld ? nullptr : area;
  auto edit = [reg, grass, dirt, stone, dd](Grid& g, const Grid& was) {
    for (int z = g.lo.z; z <= g.hi.z; z++)
      for (int x = g.lo.x; x <= g.hi.x; x++) {
        int below = -1;  // cells of ground since the last open one
        for (int y = g.hi.y; y >= g.lo.y; y--) {
          ivec3 p(x, y, z);
          uint32_t s = was.get(p);
          if (!isGround(*reg, s)) {
            below = -1;
            continue;
          }
          below++;
          uint32_t open = was.get(p + ivec3(0, 1, 0));
          bool sky = below == 0 && !(open && (reg->state(open).flags & SF_LIQUID));
          g.at(p) = below == 0 ? (sky ? grass : dirt) : below <= dd ? dirt : stone;
        }
      }
  };
  return startGrid(ex, area->lo, area->hi, edit, reporter(ex, "Naturalized", where.empty() ? "" : " " + where), keep);
}

// ------------------------------------------------------------------ water
// flood: water (or what is given) fills the open space joined to a place, never above it: a basin fills up to that
// level; if it would run away (no edge within the reach), nothing happens
int runFlood(Exec& ex, const Stmt& st) {
  Anchor a;
  NodeP at = st.object ? st.object : ex.ph("at");
  if (at) {
    if (!ex.pos1(at, a)) return RES_ERR;
  } else {
    if (!ex.there(a)) return RES_ERR;
    a.cell = a.cell + DIRS[a.face >= 0 ? a.face : 2];
  }
  BlockP blk;
  if (NodeP w = ex.ph("with")) {
    if (!ex.block(w, blk)) return RES_ERR;
  } else {
    BlockVal wv;
    int t = ex.reg.textureId("water");
    if (t < 0) return ex.fail("flood with what? (flood at there with water)"), RES_ERR;
    wv.state = ex.reg.simple(ex.reg.modelFull, t);
    blk = std::make_shared<BlockVal>(wv);
  }
  double reach = 48;
  if (NodeP r = ex.ph("within"))
    if (!ex.blocks(r, reach)) return RES_ERR;
  int R = std::max(1, std::min(256, (int)std::lround(reach)));
  Reader& rd = ex.reader();
  Registry& reg = ex.reg;
  ivec3 s = a.cell;
  uint32_t s0 = rd.get(s);
  if (s0 && isSolid(reg, s0)) return ex.fail("that place is solid: flood at the open space (flood at there)"), RES_ERR;
  std::vector<ivec3> cells;
  bool edge = false;
  auto pass = [&](ivec3 p, uint32_t cur) {
    if (p.y > s.y) return false;
    if (std::abs(p.x - s.x) > R || std::abs(p.z - s.z) > R || s.y - p.y > R) {
      edge = true;
      return false;
    }
    if (!rd.ready(p)) {
      edge = true;
      return false;
    }
    return cur == 0 || !(reg.state(cur).flags & (SF_COLLIDE | SF_LIQUID));
  };
  bool fits = floodFill(rd, s, pass, CommandHost::kSearchMax, cells);  // (within keeps it in reach)
  if (!fits) return ex.fail("over " + fmtCount(CommandHost::kSearchMax) + " blocks of water: it would run away (flood somewhere closed in)"), RES_ERR;
  if (edge) return ex.fail("the water would run away within " + plural(R, "block", "blocks") + " (flood a basin, or give within more)"), RES_ERR;
  Edits list;
  for (ivec3 p : cells) list.push_back({p, blk->stateAt(reg, p, s, s)});
  std::string what = blk->describe(reg);
  return startList(ex, std::move(list), reporter(ex, "Flooded", " with " + what));
}

// drain: liquids in the area go (only those that match, when given)
int runDrain(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (st.object) {
    if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  Registry* reg = &ex.reg;
  auto fn = [reg, f](ivec3, uint32_t cur, uint32_t& out) {
    if (!cur || !(reg->state(cur).flags & SF_LIQUID)) return false;
    if (f && !f->matches(*reg, cur)) return false;
    out = 0;
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Drained", where.empty() ? "" : " " + where));
}

// ------------------------------------------------------------------ fire and blasts
bool isFire(const Registry& reg, uint32_t s) { return s && reg.state(s).physics == Physics::Fire; }

// ignite: explosives in it are set off (their own fuse); anything else gets fire on top
int runIgnite(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (NodeP at = ex.ph("at")) {  // (ignite at there: what is there)
    Anchor a;
    if (!ex.pos1(at, a)) return RES_ERR;
    area = boxRegion(a.lo, a.hi);
  } else if (!st.object && !ex.ph("in")) {
    Anchor a;
    if (!ex.there(a)) return RES_ERR;
    area = boxRegion(a.cell, a.cell);
  } else if (!targetArea(ex, st, area, f, where)) {
    return RES_ERR;
  }
  int fire = ex.reg.textureId("fire");
  if (fire < 0) return ex.fail("this game has no fire"), RES_ERR;
  uint32_t fs = ex.reg.simple(ex.reg.modelFull, fire);
  bool blasts = ex.host.rule("explosives");
  Registry* reg = &ex.reg;
  CmdEnv* env = &ex.env;
  Teller tell = ex.teller();
  auto op = std::make_unique<EditOp>();
  op->area = area;
  op->readAir = false;
  op->record = true;
  op->plan = [reg, f, fs, blasts, env](EditOp& o) {
    std::unordered_set<ivec3, IVec3Hash> solid;
    for (auto& c : o.read) solid.insert(c.first);
    std::vector<ivec3> lit;
    for (auto& c : o.read) {
      if (f && !f->matches(*reg, c.second)) continue;
      if (reg->explosiveOf(c.second) > 0) {
        if (blasts) lit.push_back(c.first);
        continue;
      }
      if (!isSolid(*reg, c.second)) continue;
      ivec3 up = c.first + ivec3(0, 1, 0);
      if (!solid.count(up)) o.list.push_back({up, fs});
    }
    if (!lit.empty()) env->ignite(lit, -1);
  };
  op->done = [tell](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    tell(o.changed ? "Set " + plural(o.changed, "fire", "fires") : "Lit what was there", 1);
  };
  // (the fire goes on top of what is there: a cell above the area may be needed)
  return ex.edit(std::move(op));
}

int runExtinguish(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (st.object) {
    if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  Registry* reg = &ex.reg;
  auto fn = [reg](ivec3, uint32_t cur, uint32_t& out) {
    if (!isFire(*reg, cur)) return false;
    out = 0;
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Put out", " of fire" + (where.empty() ? std::string() : " " + where)));
}

// explode: a blast at a place, as big as `power` blocks of TNT (nuke: nuclear); or explosives that match go off now
int runExplode(Exec& ex, const Stmt& st, bool nuclear) {
  if (!ex.host.rule("explosives")) return ex.fail("explosives are off in this world (rule explosives on)"), RES_ERR;
  NodeP obj = st.object;
  if (obj && obj->k == N::Matching) {  // explode tnt within 20: they go off now
    RegionP area;
    FilterP f;
    std::string where;
    if (!targetArea(ex, st, area, f, where)) return RES_ERR;
    Reader& rd = ex.reader();
    std::vector<ivec3> lit;
    for (int y = area->lo.y; y <= area->hi.y; y++)
      for (int z = area->lo.z; z <= area->hi.z; z++)
        for (int x = area->lo.x; x <= area->hi.x; x++) {
          ivec3 p(x, y, z);
          if (!area->contains(p, &rd)) continue;
          if (ex.reg.explosiveOf(rd.get(p)) > 0) lit.push_back(p);
        }
    if (lit.empty()) return ex.fail("nothing there can explode"), RES_ERR;
    ex.env.ignite(lit, 0.05f);
    ex.out("Set off " + plural((int64_t)lit.size(), "explosive block", "explosive blocks"), 1);
    return RES_OK;
  }
  Anchor a;
  NodeP at = obj ? obj : ex.ph("at");
  if (at) {
    if (!ex.pos1(at, a)) return RES_ERR;
  } else if (!ex.there(a)) {
    return RES_ERR;
  }
  double power = nuclear ? 8 : 27;
  if (NodeP p = ex.ph("power"))
    if (!ex.num(p, power)) return RES_ERR;
  if (power < 1 || power > 4000) return ex.fail("a power of 1 to 4,000 (blocks of TNT)"), RES_ERR;
  int tex = ex.reg.textureId(nuclear ? "nuclear" : "tnt");
  if (tex < 0) return ex.fail(std::string("this game has no ") + (nuclear ? "nuclear" : "tnt")), RES_ERR;
  uint32_t s = ex.reg.simple(ex.reg.modelFull, tex);
  // a ball of that many explosive blocks (nearest the middle first), which goes off at once
  int n = (int)std::lround(power);
  int r = (int)std::ceil(std::cbrt(3.0 * n / (4.0 * PI))) + 1;
  std::vector<std::pair<float, ivec3>> ball;
  for (int dy = -r; dy <= r; dy++)
    for (int dz = -r; dz <= r; dz++)
      for (int dx = -r; dx <= r; dx++) ball.push_back({(float)(dx * dx + dy * dy + dz * dz) + 0.001f * (float)(dx + 3 * dz + 7 * dy), ivec3(dx, dy, dz)});
  std::sort(ball.begin(), ball.end(), [](const std::pair<float, ivec3>& x, const std::pair<float, ivec3>& y) { return x.first < y.first; });
  Edits list;
  std::vector<ivec3> cells;
  for (int k = 0; k < n && k < (int)ball.size(); k++) {
    ivec3 p = a.cell + ball[(size_t)k].second;
    list.push_back({p, s});
    cells.push_back(p);
  }
  CmdEnv* env = &ex.env;
  Teller tell = ex.teller();
  ivec3 c = a.cell;
  auto op = std::make_unique<EditOp>();
  op->list = std::move(list);
  op->record = false;  // (a blast cannot be undone)
  op->applied = [env, cells](EditOp&) { env->ignite(cells, 0.05f); };
  op->done = [tell, c, n, nuclear](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    tell(std::string(nuclear ? "Nuclear blast" : "Blast") + " at " + fmtPos(c) + " (power " + std::to_string(n) + ")", 1);
  };
  return ex.edit(std::move(op));
}
int runExplode1(Exec& ex, const Stmt& st) { return runExplode(ex, st, false); }
int runNuke(Exec& ex, const Stmt& st) { return runExplode(ex, st, true); }

// ------------------------------------------------------------------ things coming loose
// drop: blocks come loose and fall as one body (launch: thrown, at a speed, a way)
int runLoose(Exec& ex, const Stmt& st, bool launch) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!st.object && !ex.ph("in")) {
    Anchor a;
    if (!ex.there(a)) return RES_ERR;
    area = boxRegion(a.cell, a.cell);
  } else if (!targetArea(ex, st, area, f, where)) {
    return RES_ERR;
  }
  vec3 vel(0, 0, 0);
  if (launch) {
    ivec3 d(0, 1, 0);
    if (NodeP dn = ex.ph("toward"))
      if (!ex.dir(dn, d)) return RES_ERR;
    double speed = 15;
    if (NodeP sp = ex.ph("speed"))
      if (!ex.blocks(sp, speed)) return RES_ERR;
    speed = std::max(0.0, std::min(200.0, speed));
    vel = vec3((float)d.x, (float)d.y, (float)d.z) * (float)speed;
    if (d.y == 0) vel.y += (float)speed * 0.35f;  // (a throw sideways goes up a little too)
  }
  Registry* reg = &ex.reg;
  CmdEnv* env = &ex.env;
  Teller tell = ex.teller();
  auto loose = std::make_shared<std::vector<std::pair<ivec3, uint32_t>>>();
  auto op = std::make_unique<EditOp>();
  op->area = area;
  op->readAir = false;
  op->record = false;  // (what comes loose is a body: grab it to put it back)
  op->plan = [reg, f, loose](EditOp& o) {
    for (auto& c : o.read) {
      if (!isSolid(*reg, c.second) || (f && !f->matches(*reg, c.second))) continue;
      loose->push_back(c);
      o.list.push_back({c.first, 0});
    }
    if (loose->size() > 200000) {
      o.error = "over 200,000 blocks: too many to come loose at once";
      o.list.clear();
    }
  };
  op->applied = [env, loose, vel](EditOp&) {
    if (!loose->empty()) env->throwCells(*loose, vel);
  };
  op->done = [tell, launch, loose](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    tell(loose->empty() ? "Nothing there to come loose"
                        : std::string(launch ? "Launched " : "Dropped ") + plural((int64_t)loose->size(), "block", "blocks") + " (as one loose piece)",
         1);
  };
  return ex.edit(std::move(op));
}
int runDrop(Exec& ex, const Stmt& st) { return runLoose(ex, st, false); }
int runLaunch(Exec& ex, const Stmt& st) { return runLoose(ex, st, true); }

// ------------------------------------------------------------------ the shape of what is built
// erode: what matches wears away where it is open to the air on `sides` sides or more (dilate: it grows into the
// air next to it); hollow: the inside of what is solid goes, leaving a shell `thickness` thick
enum class Morph { Erode, Dilate, Hollow };
int runMorph(Exec& ex, const Stmt& st, Morph m) {
  RegionP area;
  FilterP f;
  std::string where;
  if (st.object) {
    if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  double times = 1, sides = 3, thick = 1;
  if (NodeP t = ex.ph("times"))
    if (!ex.num(t, times)) return RES_ERR;
  if (NodeP s = ex.ph("sides"))
    if (!ex.num(s, sides)) return RES_ERR;
  if (NodeP t = ex.ph("thickness"))
    if (!ex.blocks(t, thick)) return RES_ERR;
  int passes = std::max(1, std::min(16, (int)std::lround(times)));
  int need = std::max(1, std::min(6, (int)std::lround(sides)));
  int shell = std::max(1, std::min(32, (int)std::lround(thick)));
  Registry* reg = &ex.reg;
  RegionP keep = area->readsWorld ? nullptr : area;
  int grow = m == Morph::Dilate ? passes : 0;
  ivec3 lo = area->lo - ivec3(grow, grow, grow), hi = area->hi + ivec3(grow, grow, grow);
  auto edit = [reg, f, keep, m, passes, need, shell](Grid& g, const Grid& was) {
    auto matches = [&](uint32_t s) { return s && (f ? f->matches(*reg, s) : isSolid(*reg, s)); };
    auto inside = [&](ivec3 p) { return !keep || keep->contains(p, nullptr); };
    if (m == Morph::Hollow) {
      // how far each solid cell is from anything that is not (6 neighbours), up to the shell's thickness
      std::vector<int> dist(g.c.size(), 0);
      std::vector<ivec3> q;
      for (int y = g.lo.y; y <= g.hi.y; y++)
        for (int z = g.lo.z; z <= g.hi.z; z++)
          for (int x = g.lo.x; x <= g.hi.x; x++) {
            ivec3 p(x, y, z);
            if (!matches(was.get(p)) || !inside(p)) continue;
            bool edge = false;
            for (auto& d : DIRS) {
              ivec3 n = p + d;
              if (!g.in(n) || !matches(was.get(n)) || !inside(n)) edge = true;
            }
            dist[g.ix(p)] = edge ? 1 : 0;
            if (edge) q.push_back(p);
          }
      for (int k = 1; k < shell && !q.empty(); k++) {
        std::vector<ivec3> nq;
        for (ivec3 p : q)
          for (auto& d : DIRS) {
            ivec3 n = p + d;
            if (!g.in(n) || !matches(was.get(n)) || !inside(n) || dist[g.ix(n)]) continue;
            dist[g.ix(n)] = k + 1;
            nq.push_back(n);
          }
        q.swap(nq);
      }
      for (int y = g.lo.y; y <= g.hi.y; y++)
        for (int z = g.lo.z; z <= g.hi.z; z++)
          for (int x = g.lo.x; x <= g.hi.x; x++) {
            ivec3 p(x, y, z);
            if (matches(was.get(p)) && inside(p) && dist[g.ix(p)] == 0) g.at(p) = 0;
          }
      return;
    }
    for (int pass = 0; pass < passes; pass++) {
      Grid cur = g;
      for (int y = g.lo.y; y <= g.hi.y; y++)
        for (int z = g.lo.z; z <= g.hi.z; z++)
          for (int x = g.lo.x; x <= g.hi.x; x++) {
            ivec3 p(x, y, z);
            uint32_t s = cur.get(p);
            if (m == Morph::Erode) {
              if (!matches(s) || !inside(p)) continue;
              int open = 0;
              for (auto& d : DIRS)
                if (!cur.get(p + d)) open++;
              if (open >= need) g.at(p) = 0;
            } else {
              if (s) continue;
              // grows from the neighbour that matches (the one below first: it spreads like a layer)
              const ivec3 order[6] = {ivec3(0, -1, 0), ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 0, 1), ivec3(0, 0, -1), ivec3(0, 1, 0)};
              for (auto& d : order) {
                uint32_t n = cur.get(p + d);
                if (matches(n) && inside(p + d)) {
                  g.at(p) = n;
                  break;
                }
              }
            }
          }
    }
  };
  const char* verb = m == Morph::Erode ? "Eroded" : m == Morph::Dilate ? "Grew" : "Hollowed";
  return startGrid(ex, lo, hi, edit, reporter(ex, verb, where.empty() ? "" : " " + where));
}
int runErode(Exec& ex, const Stmt& st) { return runMorph(ex, st, Morph::Erode); }
int runDilate(Exec& ex, const Stmt& st) { return runMorph(ex, st, Morph::Dilate); }
int runHollow(Exec& ex, const Stmt& st) { return runMorph(ex, st, Morph::Hollow); }

// cells within r of a path of points (r 0.5: a line one block thick, without gaps)
void cellsAlong(const std::vector<vec3>& pts, float r, std::vector<ivec3>& out) {
  std::unordered_set<ivec3, IVec3Hash> seen;
  auto add = [&](ivec3 c) {
    if (seen.insert(c).second) out.push_back(c);
  };
  if (pts.size() == 1) {
    add(ivec3((int)std::floor(pts[0].x), (int)std::floor(pts[0].y), (int)std::floor(pts[0].z)));
    return;
  }
  for (size_t k = 0; k + 1 < pts.size(); k++) {
    vec3 a = pts[k], b = pts[k + 1], d = b - a;
    float len2 = dot(d, d);
    if (r <= 0.75f) {  // a thin line: the cells it passes through, one after another
      float len = std::sqrt(len2);
      int steps = std::max(1, (int)std::ceil(len * 4));
      ivec3 last(INT32_MIN, 0, 0);
      for (int s = 0; s <= steps; s++) {
        vec3 p = a + d * ((float)s / (float)steps);
        ivec3 c((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
        if (c == last) continue;
        if (last.x != INT32_MIN) {  // (a step on more than one axis: through the cells between, no gaps)
          ivec3 m = last;
          for (int ax = 0; ax < 3; ax++)
            if (c[ax] != m[ax]) {
              m[ax] = c[ax];
              if (m != c) add(m);
            }
        }
        add(c);
        last = c;
      }
      continue;
    }
    ivec3 lo((int)std::floor(std::min(a.x, b.x) - r), (int)std::floor(std::min(a.y, b.y) - r), (int)std::floor(std::min(a.z, b.z) - r));
    ivec3 hi((int)std::floor(std::max(a.x, b.x) + r), (int)std::floor(std::max(a.y, b.y) + r), (int)std::floor(std::max(a.z, b.z) + r));
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++) {
          vec3 p((float)x + 0.5f, (float)y + 0.5f, (float)z + 0.5f);
          float t = len2 > 0 ? std::max(0.0f, std::min(1.0f, dot(p - a, d) / len2)) : 0.0f;
          vec3 q = a + d * t - p;
          if (dot(q, q) <= r * r) add(ivec3(x, y, z));
        }
  }
}

// the one layer of a profile block (a cornice), with its size in 1/16 voxel; false: any other block
static bool profileLayer(Registry& reg, const BlockVal& b, Layer& l, int& size) {
  if (b.air || b.variety != BlockAst::SINGLE || !b.choices.empty() || b.cmd || b.pieces.empty() || b.pieces[0].n != 1)
    return false;
  l = b.pieces[0].l[0];
  if ((int)l.model >= reg.modelCount() || !reg.model(l.model).profile) return false;
  size = l.xf ? reg.xform(l.xf).size : 16;
  l.xf = 0;
  l.rot = 0;
  return true;
}

// a profile swept along the way: its back against whatever is solid beside it (the way turned round when there is
// more on its right), its pieces in the cells as layers where they fit (a cell already full keeps what it has)
static int startSweep(Exec& ex, std::vector<vec3> pts, const Layer& l, int size, const BlockVal& blk, const std::string& verb) {
  Reader& rd = ex.reader();
  int left = 0, right = 0;
  for (size_t k = 0; k + 1 < pts.size(); k++) {
    vec3 d = pts[k + 1] - pts[k];
    vec3 r = cross(d, vec3(0, 1, 0));
    if (length(r) < 1e-4f) continue;
    r = normalize(r) * 0.75f;
    const int n = std::max(1, (int)std::ceil(length(d)));
    for (int s = 0; s < n; s++) {
      vec3 p = pts[k] + d * ((s + 0.5f) / n);
      auto solid = [&](vec3 q) { return rd.get(ivec3((int)std::floor(q.x), (int)std::floor(q.y), (int)std::floor(q.z))) != 0; };
      right += solid(p + r);
      left += solid(p - r);
    }
  }
  if (right > left) std::reverse(pts.begin(), pts.end());
  std::vector<BuildPiece> pieces = sweepPieces(ex.reg, l, sweepCopies(pts, size));
  // (the copies overlap on purpose: a piece is tested against what was in its cell, not against the other copies)
  Edits list;
  for (const BuildPiece& pc : pieces) {
    const uint32_t cur = rd.get(pc.cell);
    Layer ls[MAX_LAYERS];
    int n = 0;
    if (cur) {
      const BlockState& cs = ex.reg.state(cur);
      for (int i = 0; i < cs.n; i++) ls[n++] = cs.l[i];
    }
    const int had = n;
    for (int i = 0; i < pc.n && n < MAX_LAYERS; i++)
      if (!cur || ex.reg.fits(cur, pc.l[i])) ls[n++] = pc.l[i];
    if (n > had) list.push_back({pc.cell, ex.reg.internLayers(ls, n)});
  }
  if (list.empty()) return ex.fail("there is no room along that way"), RES_ERR;
  return startList(ex, std::move(list), reporter(ex, verb, " of " + blk.describe(ex.reg)));
}

int startPath(Exec& ex, const std::vector<vec3>& pts, const std::string& verb) {
  BlockP blk;
  if (!ex.block(ex.ph("with"), blk)) return RES_ERR;
  double thick = 1;
  if (NodeP t = ex.ph("thickness"))
    if (!ex.blocks(t, thick)) return RES_ERR;
  if (thick <= 0 || thick > 64) return ex.fail("a thickness of 1 to 64 blocks"), RES_ERR;
  Layer prof;
  int size = 16;
  if (profileLayer(ex.reg, *blk, prof, size)) {  // (a thickness sizes the profile: thickness 2 is twice as big)
    size = (int)std::lround(size * thick);
    if (size < 1 || size > 255) return ex.fail("a profile from 1/16 to 255/16 of a block across"), RES_ERR;
    return startSweep(ex, pts, prof, size, *blk, verb);
  }
  std::vector<ivec3> cells;
  cellsAlong(pts, (float)thick * 0.5f, cells);
  ivec3 lo = cells.empty() ? ivec3(0, 0, 0) : cells[0], hi = lo;
  for (ivec3 c : cells) {
    lo = vmin3(lo, c);
    hi = vmax3(hi, c);
  }
  Edits list;
  for (ivec3 c : cells) {
    uint32_t s = blk->stateAt(ex.reg, c, lo, hi);
    if (s != BlockVal::KEEP) list.push_back({c, s});
  }
  return startList(ex, std::move(list), reporter(ex, verb, " of " + blk->describe(ex.reg)));
}

int runLine(Exec& ex, const Stmt& st) {
  std::vector<Anchor> a, b;
  NodeP from = ex.ph("from"), to = ex.ph("to");
  if (st.object && st.object->k == N::Box) {
    from = st.object->kid(0);
    to = st.object->kid(1);
  }
  if (!from || !to) return ex.fail("line from <place> to <place> with <block>"), RES_ERR;
  if (!ex.pos(from, a) || !ex.pos(to, b)) return RES_ERR;
  if (a.empty() || b.empty()) return ex.fail("line from where to where?"), RES_ERR;
  std::vector<vec3> pts = {mid(a[0].cell), mid(b[0].cell)};
  return startPath(ex, pts, "Drew a line:");
}

// a smooth curve through the places in order (Catmull-Rom: it passes through each one)
int runCurve(Exec& ex, const Stmt& st) {
  std::vector<Anchor> all, one;
  if (NodeP f = ex.ph("from")) {
    if (!ex.pos(f, one)) return RES_ERR;
    all.insert(all.end(), one.begin(), one.end());
  }
  NodeP th = ex.ph("through") ? ex.ph("through") : st.object;
  if (th) {
    if (!ex.pos(th, one)) return RES_ERR;
    all.insert(all.end(), one.begin(), one.end());
  }
  if (NodeP t = ex.ph("to")) {
    if (!ex.pos(t, one)) return RES_ERR;
    all.insert(all.end(), one.begin(), one.end());
  }
  if (all.size() < 2) return ex.fail("curve through <place>, <place>, <place>... with <block> (two places at least)"), RES_ERR;
  if (all.size() > 256) return ex.fail("256 places at most"), RES_ERR;
  std::vector<vec3> p;
  for (auto& a : all) p.push_back(mid(a.cell));
  std::vector<vec3> pts;
  for (size_t k = 0; k + 1 < p.size(); k++) {
    vec3 p0 = k > 0 ? p[k - 1] : p[k], p1 = p[k], p2 = p[k + 1], p3 = k + 2 < p.size() ? p[k + 2] : p[k + 1];
    float len = length(p2 - p1);
    int steps = std::max(2, (int)std::ceil(len * 3));
    for (int s = 0; s < steps; s++) {
      float t = (float)s / (float)steps, t2 = t * t, t3 = t2 * t;
      vec3 q = (p1 * 2.0f + (p2 - p0) * t + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2 + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3) * 0.5f;
      pts.push_back(q);
    }
  }
  pts.push_back(p.back());
  return startPath(ex, pts, "Drew a curve:");
}

// roof: one plane of any pitch over an area, falling the way asked, or a gable (see arch/slope.h). Its eaves rest on
// the area's lowest row of blocks; its pieces go in as layers where they fit (a cell already full keeps what it has)
int runRoof(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  if (area->empty()) return ex.fail("a roof over what? (roof selection with slate)"), RES_ERR;
  BlockP blk;
  if (!ex.block(ex.ph("with"), blk)) return RES_ERR;
  if (blk->air || blk->pieces.empty() || !blk->pieces[0].n) return ex.fail("a roof of what? (roof selection with slate)"), RES_ERR;
  double pitch = 30, thick = 1;
  if (NodeP n = ex.ph("pitch"))
    if (!ex.degrees(n, pitch)) return RES_ERR;
  if (!(pitch >= 1 && pitch <= 80)) return ex.fail("a pitch of 1 to 80 degrees"), RES_ERR;
  if (NodeP t = ex.ph("thickness"))
    if (!ex.blocks(t, thick)) return RES_ERR;
  if (!(thick >= 1 && thick <= 16)) return ex.fail("a thickness of 1 to 16 blocks"), RES_ERR;
  SlopeSpec s;
  s.x0 = area->lo.x;
  s.z0 = area->lo.z;
  s.x1 = area->hi.x;
  s.z1 = area->hi.z;
  s.eaveY = area->lo.y;
  if ((int64_t)(s.x1 - s.x0 + 1) * (s.z1 - s.z0 + 1) > 512 * 512) return ex.fail("a roof up to 512 by 512 blocks"), RES_ERR;
  if (NodeP n = ex.ph("facing")) {
    ivec3 d;
    if (!ex.dir(n, d)) return RES_ERR;
    if (d.y) return ex.fail(n, "a roof falls toward north, south, east or west"), RES_ERR;
    s.fall = d;
  }
  s.pitch = (float)pitch;
  s.thick = (int)std::lround(thick);
  s.mat = blk->pieces[0].l[0];
  SlopeStats ss;
  const std::vector<BuildPiece> pieces = fitSlope(ex.reg, s, &ss);
  // (layers of the roof may overlap each other: a piece is tested against what was in its cell, not the roof's own)
  Reader& rd = ex.reader();
  Edits list;
  for (const BuildPiece& pc : pieces) {
    const uint32_t cur = rd.get(pc.cell);
    Layer ls[MAX_LAYERS];
    int n = 0;
    if (cur) {
      const BlockState& cs = ex.reg.state(cur);
      for (int i = 0; i < cs.n; i++) ls[n++] = cs.l[i];
    }
    const int had = n;
    for (int i = 0; i < pc.n && n < MAX_LAYERS; i++)
      if (!cur || ex.reg.fits(cur, pc.l[i])) ls[n++] = pc.l[i];
    if (n > had) list.push_back({pc.cell, ex.reg.internLayers(ls, n)});
  }
  if (list.empty()) return ex.fail("there is no room for a roof there"), RES_ERR;
  char how[64];
  switch (ss.fit) {
    case SlopeFit::Layers: snprintf(how, sizeof how, "in layers, %.1f degrees", ss.pitch); break;
    case SlopeFit::Wedges: snprintf(how, sizeof how, "in wedges, 45 degrees"); break;
    case SlopeFit::HalfWedges: snprintf(how, sizeof how, "in half wedges, 26.6 degrees"); break;
    case SlopeFit::Panels: snprintf(how, sizeof how, "in turned layers, %.1f degrees", ss.pitch); break;
  }
  return startList(ex, std::move(list), reporter(ex, "Built a roof:", " of " + blk->describe(ex.reg) + ", " + how));
}

// reshape: blocks take another shape (model, and its turn when one is given) and keep what they are made of
int runReshape(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  BlockP blk;
  if (!ex.block(ex.ph("into"), blk)) return RES_ERR;
  if (blk->air || blk->pieces.empty()) return ex.fail("reshape into what shape? (reshape selection into stairs)"), RES_ERR;
  const BlockState& ns = ex.reg.state(blk->state);
  if (!ns.n) return ex.fail("reshape into what shape?"), RES_ERR;
  Layer shape = ns.l[0];
  Registry* reg = &ex.reg;
  auto fn = [reg, f, shape](ivec3, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    const BlockState& b = reg->state(cur);
    if (b.flags & SF_PIECE) return false;  // (a piece of a bigger block: it keeps its shape)
    Layer ls[MAX_LAYERS];
    bool any = false;
    for (int i = 0; i < b.n; i++) {
      ls[i] = b.l[i];
      if (f && f->t != FilterVal::PROP && !f->layerMatches(*reg, b.l[i])) continue;
      ls[i].model = shape.model;
      ls[i].rot = shape.rot;
      ls[i].xf = shape.xf;
      any = true;
    }
    if (!any) return false;
    out = reg->withFixed(reg->internLayers(ls, b.n), b.fixed);
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Reshaped", " into " + ex.reg.model(shape.model).name));
}

// unmix: mixed blocks become their main texture alone
int runUnmix(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  Registry* reg = &ex.reg;
  auto fn = [reg, f](ivec3, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    const BlockState& b = reg->state(cur);
    Layer ls[MAX_LAYERS];
    bool any = false;
    for (int i = 0; i < b.n; i++) {
      ls[i] = b.l[i];
      if (!b.l[i].mix && b.l[i].texB == b.l[i].texA) continue;
      if (f && f->t != FilterVal::PROP && !f->layerMatches(*reg, b.l[i])) continue;
      ls[i].texB = ls[i].texA;
      ls[i].mix = 0;
      ls[i].p[0] = ls[i].p[1] = ls[i].p[2] = 128;
      ls[i].p[3] = 0;
      any = true;
    }
    if (!any) return false;
    out = reg->withFixed(reg->internLayers(ls, b.n), b.fixed);
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Unmixed", where.empty() ? "" : " " + where));
}

// ------------------------------------------------------------------ the selection
int runExpand(Exec& ex, const Stmt& st, bool contract) {
  Session& s = ex.session();
  if (!s.hasSel()) return ex.fail("there is no selection (select from A to B, or pos1 and pos2)"), RES_ERR;
  double by = 1;
  NodeP n = st.object ? st.object : ex.ph("by");
  if (n && !ex.blocks(n, by)) return RES_ERR;
  int k = (int)std::lround(by) * (contract ? -1 : 1);
  ivec3 lo = vmin3(s.a, s.b), hi = vmax3(s.a, s.b);
  if (NodeP d = ex.ph("toward")) {
    ivec3 dv;
    if (!ex.dir(d, dv)) return RES_ERR;
    for (int ax = 0; ax < 3; ax++) {
      if (dv[ax] > 0) hi[ax] += k;
      if (dv[ax] < 0) lo[ax] -= k;
    }
  } else {
    lo = lo - ivec3(k, k, k);
    hi = hi + ivec3(k, k, k);
  }
  for (int ax = 0; ax < 3; ax++)
    if (lo[ax] > hi[ax]) return ex.fail("that leaves nothing selected"), RES_ERR;
  s.a = lo;
  s.b = hi;
  ivec3 d = hi - lo + ivec3(1, 1, 1);
  ex.out(std::string(contract ? "Contracted" : "Expanded") + " the selection: " + std::to_string(d.x) + "x" + std::to_string(d.y) + "x" +
             std::to_string(d.z) + " = " + plural((int64_t)d.x * d.y * d.z, "block", "blocks"),
         1);
  return RES_OK;
}
int runExpand1(Exec& ex, const Stmt& st) { return runExpand(ex, st, false); }
int runContract(Exec& ex, const Stmt& st) { return runExpand(ex, st, true); }

// ------------------------------------------------------------------ where
int runBiome(Exec& ex, const Stmt& st) {
  Anchor a = ex.here();
  if (NodeP at = st.object ? st.object : ex.ph("at"))
    if (!ex.pos1(at, a)) return RES_ERR;
  ColumnInfo c = ex.world.gen().column(a.cell.x, a.cell.z);
  std::string b = c.biome < B_COUNT ? kBiomeNames[c.biome] : "unknown";
  ex.out("Biome at " + fmtPos(a.cell) + ": " + b + " (temperature " + num1(std::round(c.temp * 100) / 100) + ", humidity " +
             num1(std::round(c.humid * 100) / 100) + ")",
         0);
  return RES_OK;
}

int runSpawnpoint(Exec& ex, const Stmt& st) {
  Anchor a = ex.here();
  if (NodeP at = st.object ? st.object : ex.ph("at"))
    if (!ex.pos1(at, a)) return RES_ERR;
  vec3 feet = a.hasExact ? a.exact : vec3((float)a.cell.x + 0.5f, (float)a.cell.y, (float)a.cell.z + 0.5f);
  ex.env.setSpawn(feet);
  ex.out("New players start at " + fmtPos(a.cell) + " now", 1);
  return RES_OK;
}

}  // namespace

void addNatureCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef c) { out.push_back(std::move(c)); };
  const std::string G = "Nature";
  // ---- the ground
  {
    CmdDef c;
    c.names = "smooth|soften|smoothen";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "smooths the ground of an area, with slopes against the steps that are left";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("times|passes|strength", K_NUM, false, false, "how many times")};
    c.flags = {"blocky|no slopes", "force"};
    c.examples = {"smooth selection", "smooth around me radius 12 times 3", "smooth selection blocky"};
    c.more = "Each column keeps what it is made of (grass stays on top), and what stood on the ground moves with it.";
    c.run = runSmooth;
    add(c);
  }
  {
    CmdDef c;
    c.names = "raise|raise ground|lift ground";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "raises the ground of an area";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("by", K_NUM, false, true, "how many blocks")};
    c.flags = {"force"};
    c.examples = {"raise selection by 3", "raise around me radius 6 by 2"};
    c.run = runRaise1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "lower|lower ground|sink";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "lowers the ground of an area";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("by", K_NUM, false, true, "how many blocks")};
    c.flags = {"force"};
    c.examples = {"lower selection by 2", "lower around there radius 5 by 1"};
    c.run = runLower;
    add(c);
  }
  {
    CmdDef c;
    c.names = "flatten|level|even out";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "makes the ground of an area flat (at the height most of it has, or at a place's height)";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("at|to", K_POS, false, false, "at the height of")};
    c.flags = {"force"};
    c.examples = {"flatten selection", "flatten around me radius 10 at here", "flatten selection to 0 40 0"};
    c.run = runFlatten;
    add(c);
  }
  {
    CmdDef c;
    c.names = "roughen|bumpy|add noise";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "makes the ground of an area uneven, as nature does";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("by", K_NUM, false, true, "how many blocks up and down"), P("scale|size", K_NUM, false, false, "how wide its bumps are"),
                 P("seed", K_NUM, false, false, "seed")};
    c.flags = {"slopes", "force"};
    c.examples = {"roughen selection by 3", "roughen around me radius 20 by 4 scale 12 slopes"};
    c.run = runRoughen;
    add(c);
  }
  {
    CmdDef c;
    c.names = "hill|mound|raise hill";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "a rounded hill rising from the ground (radius, height, and what it is made of)";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at|on", K_POS, false, false, "where"), P("radius|wide", K_NUM, false, false, "radius"),
                 P("height|high|tall", K_NUM, false, false, "height"), P("of|with|made of", K_BLOCK, false, false, "block")};
    c.flags = {"blocky", "force"};
    c.examples = {"hill at there radius 15 height 10", "hill at there radius 8 height 5 of sand"};
    c.run = runHill;
    add(c);
  }
  {
    CmdDef c;
    c.names = "crater|dig crater|pit";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "a bowl dug into the ground, with a low rim round it";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at|on", K_POS, false, false, "where"), P("radius|wide", K_NUM, false, false, "radius"),
                 P("depth|deep", K_NUM, false, false, "depth")};
    c.flags = {"blocky", "force"};
    c.examples = {"crater at there radius 10 depth 6"};
    c.run = runCrater;
    add(c);
  }
  // ---- on the ground
  {
    CmdDef c;
    c.names = "cover|overlay|coat|blanket";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "lays a block on everything open to the sky (snow on the selection, moss on stone)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("with|in", K_BLOCK, true, false, "block"), P("depth|thick", K_NUM, false, false, "how deep")};
    c.flags = {"force"};
    c.examples = {"cover selection with snow", "cover stone within 10 with moss carpet", "cover selection with sand depth 2"};
    c.run = runCover;
    add(c);
  }
  {
    CmdDef c;
    c.names = "scatter|sprinkle|strew|dot";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "puts a block here and there on top of what matches (a chance per cell)";
    c.object = K_BLOCK;
    c.objectRequired = true;
    c.objectHelp = "block";
    c.phrases = {P("on|onto|over", K_FILTER, false, false, "on what"), P("in|within|across", K_AREA, false, false, "area"),
                 P("chance|at|density", K_NUM, false, true, "chance (%)"), P("seed", K_NUM, false, false, "seed")};
    c.flags = {"force"};
    c.examples = {"scatter tuft of plant grass on grass in selection 20%", "scatter red flower tuft on grass in selection chance 5%",
                  "scatter 50% pebbles of stone, 50% pebbles of gravel on dirt in selection 10%"};
    c.run = runScatter;
    add(c);
  }
  {
    CmdDef c;
    c.names = "naturalize|naturalise|make natural";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "makes the solid ground of an area as nature has it: grass on top, dirt under it, stone deeper";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("depth", K_NUM, false, false, "how deep the dirt goes")};
    c.flags = {"force"};
    c.examples = {"naturalize selection", "naturalize around me radius 10 depth 4"};
    c.run = runNaturalize;
    add(c);
  }
  // ---- water
  {
    CmdDef c;
    c.names = "flood|fill water";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "fills the open space joined to a place with water, up to that place's height (a basin, a pit)";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at", K_POS, false, false, "where"), P("with", K_BLOCK, false, false, "liquid"),
                 P("within|reach", K_NUM, false, false, "how far it may spread")};
    c.flags = {"force"};
    c.examples = {"flood at there", "flood at there with lava within 20"};
    c.more = "It never goes above the place, and if the water would run away (no edge within its reach) it says so "
             "and does nothing.";
    c.run = runFlood;
    add(c);
  }
  {
    CmdDef c;
    c.names = "drain|dry|dry up";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "takes away water, lava and other liquids in an area";
    c.object = K_TARGET;
    c.objectHelp = "what liquids or area";
    c.phrases = {P("in", K_AREA, false, false, "area")};
    c.flags = {"force"};
    c.examples = {"drain selection", "drain water within 20", "drain lava in selection"};
    c.run = runDrain;
    add(c);
  }
  // ---- fire and blasts
  {
    CmdDef c;
    c.names = "ignite|light|set fire|set on fire|burn";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "sets things on fire: explosives go off, anything else gets fire on top";
    c.object = K_TARGET;
    c.objectHelp = "what or where";
    c.phrases = {P("in", K_AREA, false, false, "area"), P("at", K_POS, false, false, "what is at a place")};
    c.flags = {"force"};
    c.examples = {"ignite there", "ignite at 0 40 0", "ignite tnt within 20", "ignite leaves in selection"};
    c.run = runIgnite;
    add(c);
  }
  {
    CmdDef c;
    c.names = "extinguish|put out|douse";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "puts fires out";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.examples = {"extinguish around me radius 20", "extinguish selection"};
    c.run = runExtinguish;
    add(c);
  }
  {
    CmdDef c;
    c.names = "explode|blow up|detonate|boom";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "a blast at a place, as strong as that many blocks of TNT (or explosives that match go off now)";
    c.object = K_TARGET | K_POS;
    c.objectHelp = "where, or what explosives";
    c.phrases = {P("at", K_POS, false, false, "where"), P("power|strength|size", K_NUM, false, false, "blocks of TNT")};
    c.examples = {"explode at there", "explode at there power 100", "explode tnt within 30"};
    c.more = "It cannot be undone. rule explosives off stops every blast.";
    c.run = runExplode1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "nuke|nuclear blast";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "a nuclear blast at a place: far stronger, and it sets what it reaches on fire";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at", K_POS, false, false, "where"), P("power|strength|size", K_NUM, false, false, "blocks of nuclear")};
    c.examples = {"nuke at there", "nuke at 0 40 300 power 20"};
    c.run = runNuke;
    add(c);
  }
  // ---- coming loose
  {
    CmdDef c;
    c.names = "drop|let fall|loosen|detach";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "blocks come loose and fall, as one piece (grab it to carry it)";
    c.object = K_TARGET;
    c.objectHelp = "what or where";
    c.phrases = {P("in", K_AREA, false, false, "area")};
    c.flags = {"force"};
    c.examples = {"drop selection", "drop there", "drop glass within 6"};
    c.run = runDrop;
    add(c);
  }
  {
    CmdDef c;
    c.names = "launch|throw|fling|hurl";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "blocks come loose and fly off as one piece (up, or a way you name, at a speed)";
    c.object = K_TARGET;
    c.objectHelp = "what or where";
    c.phrases = {P("in", K_AREA, false, false, "area"), P("toward|towards|to the|going", K_DIR, false, true, "which way"),
                 P("speed|at|fast", K_NUM, false, false, "blocks a second")};
    c.flags = {"force"};
    c.examples = {"launch selection up speed 30", "launch there north", "throw glass within 5 up"};
    c.run = runLaunch;
    add(c);
  }
  // ---- shape of what is built
  {
    CmdDef c;
    c.names = "erode|wear away|weather";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "wears away blocks that are open to the air on many sides (a ruin, a weathered rock)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in", K_AREA, false, false, "area"), P("times|passes", K_NUM, false, false, "how many times"),
                 P("sides", K_NUM, false, false, "open sides it takes (1 to 6, 3)")};
    c.flags = {"force"};
    c.examples = {"erode selection", "erode stone in selection times 2 sides 4"};
    c.run = runErode;
    add(c);
  }
  {
    CmdDef c;
    c.names = "dilate|swell|thicken all|grow blocks";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "blocks grow into the air next to them (each pass one block)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in", K_AREA, false, false, "area"), P("times|by", K_NUM, false, false, "how many blocks")};
    c.flags = {"force"};
    c.examples = {"dilate stone in selection", "dilate glass within 5 by 2"};
    c.run = runDilate;
    add(c);
  }
  {
    CmdDef c;
    c.names = "hollow|hollow out|empty out";
    c.group = G;
    c.effect = O_DESTROYS;
    c.help = "takes out the inside of what is solid, leaving a shell";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in", K_AREA, false, false, "area"), P("thickness|thick|walls", K_NUM, false, false, "shell thickness")};
    c.flags = {"force"};
    c.examples = {"hollow selection", "hollow stone in selection thickness 2"};
    c.run = runHollow;
    add(c);
  }
  {
    CmdDef c;
    c.names = "line|draw line|connect";
    c.group = "Shapes";
    c.effect = O_CREATES;
    c.help = "a straight line of blocks from one place to another, without gaps";
    c.object = K_AREA;
    c.objectHelp = "from A to B";
    c.phrases = {P("with|of", K_BLOCK, true, false, "block"), P("thickness|thick|width", K_NUM, false, false, "thickness")};
    c.flags = {"force"};
    c.examples = {"line from here to there with stone", "line from 0 40 0 to 20 60 10 with oak thickness 3"};
    c.run = runLine;
    add(c);
  }
  {
    CmdDef c;
    c.names = "curve|spline|draw curve|arc through";
    c.group = "Shapes";
    c.effect = O_CREATES;
    c.help = "a smooth curve of blocks through places, one after another";
    c.object = K_POS;
    c.objectHelp = "places";
    c.phrases = {P("through|via|along", K_POS, false, false, "places (A, B, C)"), P("from", K_POS, false, false, "start"),
                 P("to", K_POS, false, false, "end"), P("with|of", K_BLOCK, true, false, "block"),
                 P("thickness|thick|width", K_NUM, false, false, "thickness")};
    c.flags = {"force"};
    c.examples = {"curve through 0 40 0, 10 48 5, 20 40 0 with stone", "curve from here through there to 0 50 0 with gold thickness 2"};
    c.run = runCurve;
    add(c);
  }
  {
    CmdDef c;
    c.names = "roof|pitched roof";
    c.group = "Shapes";
    c.effect = O_CREATES;
    c.help = "a roof over an area: one slope of any pitch, or a gable (two slopes meeting at a ridge)";
    c.object = K_AREA;
    c.objectRequired = true;
    c.objectHelp = "area";
    c.phrases = {P("with|of", K_BLOCK, true, false, "block"), P("pitch|slope|steepness", K_ANGLE, false, false, "how steep (degrees, 30 when not given)"),
                 P("facing|falling|falling toward|sloping toward", K_DIR, false, false, "which way it falls (none: a gable)"),
                 P("thickness|thick", K_NUM, false, false, "blocks under its surface")};
    c.flags = {"force"};
    c.examples = {"roof selection with slate", "roof selection pitch 35 with roof tiles",
                  "roof from 0 40 0 to 12 40 8 pitch 12 facing south with oak planks thickness 2"};
    c.more = "Its eaves rest on top of the area's lowest blocks (pick its corners on top of the walls). Without a way it is "
             "a gable, the ridge along the longer side. Any pitch from 1 to 80 degrees: 45 is built of wedges, 26.6 (one "
             "up for two across) of half wedges, 14 or less of stacked layers, any other of turned layers (in steps of "
             "1/256 of a turn) with blocks under them.";
    c.run = runRoof;
    add(c);
  }
  {
    CmdDef c;
    c.names = "reshape|remodel|shape|make into";
    c.group = "Build";
    c.effect = O_DESTROYS;
    c.help = "gives blocks another shape and keeps what they are made of";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("into|to|as|like", K_BLOCK, true, false, "shape"), P("in", K_AREA, false, false, "area")};
    c.flags = {"force"};
    c.examples = {"reshape selection into slab", "reshape stone within 5 into stairs facing north", "reshape glass in selection into pane"};
    c.run = runReshape;
    add(c);
  }
  {
    CmdDef c;
    c.names = "unmix|unblend|plain";
    c.group = "Build";
    c.effect = O_DESTROYS;
    c.help = "mixed blocks become their main texture alone";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in", K_AREA, false, false, "area")};
    c.flags = {"force"};
    c.examples = {"unmix selection", "unmix stone within 10"};
    c.run = runUnmix;
    add(c);
  }
  // ---- selection, where
  {
    CmdDef c;
    c.names = "expand|expand selection|grow selection|outset";
    c.group = "Selection";
    c.help = "makes the selection bigger on every side, or one way";
    c.object = K_NUM;
    c.objectHelp = "by how many blocks";
    c.phrases = {P("by", K_NUM, false, false, "blocks"), P("toward|towards|to the|going", K_DIR, false, true, "which way")};
    c.flags = {"selection"};
    c.examples = {"expand selection by 2", "expand 5 up", "expand selection 3 north"};
    c.run = runExpand1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "contract|contract selection|shrink selection|inset";
    c.group = "Selection";
    c.help = "makes the selection smaller on every side, or one way";
    c.object = K_NUM;
    c.objectHelp = "by how many blocks";
    c.phrases = {P("by", K_NUM, false, false, "blocks"), P("toward|towards|from the|going", K_DIR, false, true, "which way")};
    c.flags = {"selection"};
    c.examples = {"contract selection by 1", "contract 2 down"};
    c.run = runContract;
    add(c);
  }
  {
    CmdDef c;
    c.names = "biome|what biome";
    c.group = "Info";
    c.help = "says which biome a place is in";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at", K_POS, false, false, "where")};
    c.examples = {"biome", "biome at there"};
    c.run = runBiome;
    add(c);
  }
  {
    CmdDef c;
    c.names = "spawnpoint|set spawn|setspawn|spawn here";
    c.group = "Player & world";
    c.help = "sets where new players start (and where tp me to spawn goes)";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at", K_POS, false, false, "where")};
    c.examples = {"spawnpoint", "spawnpoint at there"};
    c.run = runSpawnpoint;
    add(c);
  }
  addGenCommands(out);
}

}  // namespace cmd
