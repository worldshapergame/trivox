// Trivox commands: growing and building what the world grows and builds, where you ask. One tree of any species
// (or what the land there grows), a forest over an area (spaced as nature spaces them, on soil only), and structures
// (house, tower, ruin, well, stilt hut) in the style of the biome or the one named. The world generator's own code
// makes every one of them, so a tree grown by a command is the same as one the world grew.
#include <algorithm>
#include <cmath>
#include <memory>
#include "cmd/cmdutil.h"
#include "core/util.h"
#include "gen/worldgen.h"
#include "world/chunk.h"
#include "world/world.h"

namespace cmd {

namespace {

// ------------------------------------------------------------------ what grows
struct Species {
  const char* words;  // its flag
  int kind;           // WorldGen::ForcedFeature::kind
  const char* name;
  int reach, up;      // how far it can spread from its foot, and how tall it can grow (blocks)
  int spacing;        // how far apart they grow in a forest
};
const Species kSpecies[] = {
    {"oak|oaks", 1, "oak", 16, 60, 8},
    {"birch|birches", 2, "birch", 16, 60, 6},
    {"pine|pines|spruce|fir|conifer", 3, "pine", 16, 60, 6},
    {"jungle|jungle giant|giant tree|kapok", 4, "jungle giant", 22, 112, 12},
    {"acacia|acacias", 5, "acacia", 16, 60, 13},
    {"blossom|cherry|sakura|cherry blossom", 6, "blossom", 16, 60, 8},
    {"palm|palms", 7, "palm", 16, 60, 9},
    {"cactus|cacti", 8, "cactus", 8, 24, 8},
    {"boulder|boulders", 9, "boulder", 12, 24, 12},
    {"fallen log|log|logs", 10, "fallen log", 16, 24, 10},
    {"giant mushroom|mushroom|mushrooms", 11, "giant mushroom", 14, 40, 9},
    {"rock|rocks", 12, "rock", 10, 16, 8},
};
constexpr int kSpeciesCount = (int)(sizeof(kSpecies) / sizeof(kSpecies[0]));
const Species& species(int kind) {
  for (auto& s : kSpecies)
    if (s.kind == kind) return s;
  return kSpecies[0];
}
// a tree's flags come first in its command (bit i: kSpecies[i]); then the land it grows as
constexpr int FLAG_SWAMP = kSpeciesCount, FLAG_SNOWY = kSpeciesCount + 1;

// what the land grows (as the world generator picks)
int speciesFor(Biome b, Rng& r) {
  switch (b) {
    case B_BIRCH: return 2;
    case B_BLOSSOM: return 6;
    case B_TAIGA: case B_SNOWY: case B_MOUNTAINS: case B_PEAKS: return 3;
    case B_JUNGLE: return r.nextf() < 0.35f ? 4 : 1;
    case B_SAVANNA: return 5;
    case B_DESERT: case B_BADLANDS: return 8;
    case B_BEACH: return 7;
    case B_FOREST: return r.nextf() < 0.2f ? 2 : 1;
    default: return 1;
  }
}
// the species named (flags), none: what the land grows
std::vector<int> namedSpecies(const Exec& ex) {
  std::vector<int> out;
  for (int i = 0; i < kSpeciesCount; i++)
    if (ex.st.flags & (1ull << i)) out.push_back(kSpecies[i].kind);
  return out;
}
Biome landOf(const Exec& ex, Biome real) {
  if (ex.st.flags & (1ull << FLAG_SWAMP)) return B_SWAMP;
  if (ex.st.flags & (1ull << FLAG_SNOWY)) return B_SNOWY;
  if (real == B_OCEAN || real == B_DEEP_OCEAN || real == B_RIVER) return B_FOREST;
  return real;
}
std::string nameList(const std::vector<std::string>& v) {
  std::string s;
  for (size_t i = 0; i < v.size(); i++) s += (i ? (i + 1 == v.size() ? " and " : ", ") : "") + v[i];
  return s;
}
const char* article(const std::string& w) { return w.empty() || std::string("aeiou").find(w[0]) == std::string::npos ? "a " : "an "; }

// a seed: the one given, else a new one each time
bool seedOf(Exec& ex, uint32_t& out, ivec3 at) {
  if (NodeP n = ex.ph("seed")) {
    double v;
    if (!ex.num(n, v)) return false;
    out = (uint32_t)(int64_t)std::llround(v);
    return true;
  }
  out = hash3i(at.x, at.y, at.z, (uint32_t)(int64_t)(ex.env.wall() * 1000.0) ^ 0x7EE5u);
  return true;
}

// soil things grow from (not leaves, wood, stone or anything built)
bool isSoil(const Registry& reg, uint32_t s) {
  if (!isGround(reg, s)) return false;
  const BlockState& b = reg.state(s);
  const TextureDef& t = reg.tex(b.l[0].texA);
  return t.category == 2 && t.opacity > 0.99f;
}
bool stopsLook(const Registry& reg, uint32_t s) {  // where looking down for the ground stops
  return isGround(reg, s) || (reg.state(s).flags & (SF_COLLIDE | SF_LIQUID));
}
bool roomAbove(const Registry& reg, uint32_t s) {  // air, or a plant that gives way
  if (!s) return true;
  const BlockState& b = reg.state(s);
  return !(b.flags & (SF_COLLIDE | SF_LIQUID));
}

// where something stands on the ground at a place: on the ground under it (or on the top of the ground it is in)
ivec3 footAt(Exec& ex, ivec3 p) {
  Reader& rd = ex.reader();
  ivec3 c = p;
  if (isGround(ex.reg, rd.get(c))) {
    for (int k = 0; k < 48 && isGround(ex.reg, rd.get(c + ivec3(0, 1, 0))); k++) c.y++;
    return c + ivec3(0, 1, 0);
  }
  for (int k = 0; k < 48; k++) {
    c.y--;
    if (isGround(ex.reg, rd.get(c))) return c + ivec3(0, 1, 0);
  }
  return p;  // (nothing under it near: it grows where it was asked to)
}

// ------------------------------------------------------------------ one tree
int runTree(Exec& ex, const Stmt& st) {
  Anchor a;
  NodeP at = st.object ? st.object : ex.ph("at");
  if (at) {
    if (!ex.pos1(at, a)) return RES_ERR;
  } else if (!ex.there(a)) {
    return RES_ERR;
  }
  ivec3 foot = footAt(ex, a.cell);
  uint32_t seed;
  if (!seedOf(ex, seed, foot)) return RES_ERR;
  Rng r(seed);
  const WorldGen& gen = ex.world.gen();
  Biome real = gen.column(foot.x, foot.z).biome;
  std::vector<int> kinds = namedSpecies(ex);
  int kind = kinds.empty() ? speciesFor(landOf(ex, real), r) : kinds[r.nextu() % kinds.size()];
  const Species& sp = species(kind);
  WorldGen::ForcedFeature F;
  F.kind = kind;
  F.x = foot.x;
  F.y = foot.y;
  F.z = foot.z;
  F.seed = r.nextu();
  F.biome = landOf(ex, real);
  ivec3 lo(foot.x - sp.reach, foot.y - 12, foot.z - sp.reach), hi(foot.x + sp.reach, foot.y + sp.up, foot.z + sp.reach);
  const WorldGen* g = &gen;
  Teller tell = ex.teller();
  std::string name = sp.name;
  auto edit = [g, F](Grid& grid, const Grid&) { g->featureInBox(F, grid.lo, ivec3(grid.nx, grid.ny, grid.nz), grid.c.data()); };
  auto done = [tell, name, foot](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    if (!o.changed) return tell("No room for " + std::string(article(name)) + name + " at " + fmtPos(foot), 3);
    tell("Grew " + std::string(article(name)) + name + " at " + fmtPos(foot) + " (" + plural(o.changed, "block", "blocks") + ")", 1);
  };
  return startGrid(ex, lo, hi, edit, done);
}

// ------------------------------------------------------------------ a forest
int runForest(Exec& ex, const Stmt& st) {
  RegionP area;
  std::string where;
  if (st.object) {
    if (!ex.area(st.object, area)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  if (!area || area->empty()) return ex.fail("that area is empty"), RES_ERR;
  double density = 0.6;
  if (NodeP n = ex.ph("density")) {
    if (!ex.num(n, density)) return RES_ERR;
    if (density > 1) density /= 100.0;  // (density 60: 60%)
  }
  if (density <= 0 || density > 1.0001) return ex.fail("a density of 1% to 100%"), RES_ERR;
  std::vector<int> kinds = namedSpecies(ex);
  const WorldGen* g = &ex.world.gen();
  ivec3 alo = area->lo, ahi = area->hi;
  int reach = 0, up = 0, spacing = 0;
  if (kinds.empty()) {  // (what the land grows: jungle giants are the biggest)
    bool jungle = false;
    for (int z = alo.z; z <= ahi.z + 15 && !jungle; z += 16)
      for (int x = alo.x; x <= ahi.x + 15 && !jungle; x += 16)
        jungle = g->column(std::min(x, ahi.x), std::min(z, ahi.z)).biome == B_JUNGLE;
    reach = jungle ? 22 : 16, up = jungle ? 112 : 60, spacing = 8;
  } else {
    for (int k : kinds) {
      const Species& sp = species(k);
      reach = std::max(reach, sp.reach);
      up = std::max(up, sp.up);
      spacing += sp.spacing;
    }
    spacing = (int)std::lround((double)spacing / (double)kinds.size());
  }
  if (NodeP n = ex.ph("spacing")) {
    double v;
    if (!ex.blocks(n, v)) return RES_ERR;
    if (v < 2 || v > 200) return ex.fail("a spacing of 2 to 200 blocks"), RES_ERR;
    spacing = (int)std::lround(v);
  }
  uint32_t seed;
  if (!seedOf(ex, seed, area->lo)) return RES_ERR;
  // how high the ground of the area lies (a look every 4 blocks): what is read reaches from under it to the tops of
  // the tallest trees on it, not the whole height of the area
  Reader& rd = ex.reader();
  int gmin = INT32_MAX, gmax = INT32_MIN;
  for (int z = alo.z; z <= ahi.z + 3; z += 4)
    for (int x = alo.x; x <= ahi.x + 3; x += 4) {
      ivec3 p(std::min(x, ahi.x), 0, std::min(z, ahi.z));
      for (p.y = ahi.y + 1; p.y >= alo.y - 8; p.y--) {
        uint32_t s = rd.get(p);
        if (s && (stopsLook(ex.reg, s))) {
          gmin = std::min(gmin, p.y);
          gmax = std::max(gmax, p.y);
          break;
        }
      }
    }
  if (gmin == INT32_MAX) return ex.fail("there is no ground there for a forest (or it has not loaded yet)"), RES_ERR;
  // the land under the area, as the world made it (each spot grows what its own land grows)
  Biome land = landOf(ex, B_FOREST);
  bool forced = (ex.st.flags & ((1ull << FLAG_SWAMP) | (1ull << FLAG_SNOWY))) != 0;
  ivec3 lo(alo.x - reach, std::max(alo.y - 8, gmin - 12), alo.z - reach), hi(ahi.x + reach, std::min(ahi.y + 1, gmax + 1) + up, ahi.z + reach);
  RegionP keepIn = area->readsWorld ? nullptr : area;
  auto count = std::make_shared<std::vector<int>>(kSpeciesCount + 1, 0);
  Registry* reg = &ex.reg;
  auto edit = [=](Grid& grid, const Grid& was) {
    Rng r(seed);
    // candidate spots: one in each square of `spacing` (somewhere in it), kept as often as the density says
    std::vector<ivec3> spots;
    for (int z0 = alo.z; z0 <= ahi.z; z0 += spacing)
      for (int x0 = alo.x; x0 <= ahi.x; x0 += spacing) {
        int x = x0 + (int)(r.nextu() % (uint32_t)spacing), z = z0 + (int)(r.nextu() % (uint32_t)spacing);
        if (r.nextf() >= density || x > ahi.x || z > ahi.z) continue;
        // the ground there: soil with room above (no trees on roofs, on leaves or under water)
        int y = std::min(ahi.y + 1, grid.hi.y - 1);
        for (; y >= std::max(alo.y - 8, grid.lo.y); y--) {
          uint32_t s = was.get(ivec3(x, y, z));
          if (s && stopsLook(*reg, s)) break;
        }
        if (y < grid.lo.y || !isSoil(*reg, was.get(ivec3(x, y, z))) || !roomAbove(*reg, was.get(ivec3(x, y + 1, z)))) continue;
        ivec3 foot(x, y + 1, z);
        if (keepIn && !keepIn->contains(foot, nullptr) && !keepIn->contains(ivec3(x, y, z), nullptr)) continue;
        bool near = false;
        for (auto& o : spots) {
          int dx = o.x - x, dz = o.z - z;
          if (dx * dx + dz * dz < (spacing * spacing) / 3) near = true;
        }
        if (!near) spots.push_back(foot);
      }
    std::vector<uint32_t> box;
    for (auto& foot : spots) {
      Biome b = forced ? land : g->column(foot.x, foot.z).biome;
      if (b == B_OCEAN || b == B_DEEP_OCEAN || b == B_RIVER) b = B_FOREST;
      int kind = kinds.empty() ? speciesFor(b, r) : kinds[r.nextu() % kinds.size()];
      const Species& sp = species(kind);
      WorldGen::ForcedFeature F;
      F.kind = kind;
      F.x = foot.x;
      F.y = foot.y;
      F.z = foot.z;
      F.seed = r.nextu();
      F.biome = b;
      // its own box (as much of it as the grid holds): grown there, then put back
      ivec3 blo(std::max(grid.lo.x, foot.x - sp.reach), std::max(grid.lo.y, foot.y - 12), std::max(grid.lo.z, foot.z - sp.reach));
      ivec3 bhi(std::min(grid.hi.x, foot.x + sp.reach), std::min(grid.hi.y, foot.y + sp.up), std::min(grid.hi.z, foot.z + sp.reach));
      ivec3 n = bhi - blo + ivec3(1, 1, 1);
      if (n.x <= 0 || n.y <= 0 || n.z <= 0) continue;
      box.resize((size_t)n.x * n.y * n.z);
      size_t k = 0;
      for (int y = blo.y; y <= bhi.y; y++)
        for (int z = blo.z; z <= bhi.z; z++) {
          const uint32_t* row = &grid.c[grid.ix(ivec3(blo.x, y, z))];
          std::copy(row, row + n.x, &box[k]);
          k += (size_t)n.x;
        }
      g->featureInBox(F, blo, n, box.data());
      k = 0;
      for (int y = blo.y; y <= bhi.y; y++)
        for (int z = blo.z; z <= bhi.z; z++) {
          std::copy(&box[k], &box[k] + n.x, &grid.c[grid.ix(ivec3(blo.x, y, z))]);
          k += (size_t)n.x;
        }
      for (int i = 0; i < kSpeciesCount; i++)
        if (kSpecies[i].kind == kind) (*count)[(size_t)i]++;
      (*count)[(size_t)kSpeciesCount]++;
    }
  };
  Teller tell = ex.teller();
  auto done = [tell, count, where](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    int n = (*count)[(size_t)kSpeciesCount];
    if (!n) return tell("No room for a forest" + (where.empty() ? std::string() : " " + where) + " (trees grow on soil with room above)", 3);
    std::vector<std::string> what;
    for (int i = 0; i < kSpeciesCount; i++)
      if ((*count)[(size_t)i]) what.push_back(std::to_string((*count)[(size_t)i]) + " " + kSpecies[i].name);
    tell("Grew a forest of " + plural(n, "tree", "trees") + " (" + nameList(what) + ", " + plural(o.changed, "block", "blocks") + ")", 1);
  };
  return startGrid(ex, lo, hi, edit, done);
}

// ------------------------------------------------------------------ structures
struct StructKind {
  const char* words;
  int kind;
  const char* name;
};
const StructKind kStructs[] = {
    {"house|houses|cottage|home", 1, "house"},
    {"tower|towers|watchtower", 2, "tower"},
    {"ruin|ruins|ruined house", 3, "ruin"},
    {"well|wells", 4, "well"},
    {"hut|huts|stilt hut|stilt house", 5, "stilt hut"},
};
constexpr int kStructCount = (int)(sizeof(kStructs) / sizeof(kStructs[0]));
const StructKind kStyles[] = {
    {"village|plaster|timbered", 0, "village"},
    {"nordic|cabin|log cabin|wooden|alpine", 1, "nordic"},
    {"desert|adobe", 2, "desert"},
    {"mountain|castle|fortified", 3, "mountain"},
    {"jungle|tropical|thatched", 4, "tropical"},
};
constexpr int kStyleCount = (int)(sizeof(kStyles) / sizeof(kStyles[0]));
const char* kSides[4] = {"east", "west", "south", "north"};  // doorSide 0 +x, 1 -x, 2 +z, 3 -z

int styleFor(Biome b) {
  switch (b) {
    case B_TAIGA: case B_SNOWY: return 1;
    case B_DESERT: case B_BADLANDS: case B_SAVANNA: return 2;
    case B_MOUNTAINS: case B_PEAKS: return 3;
    case B_SWAMP: case B_JUNGLE: return 4;
    default: return 0;
  }
}

int runBuild(Exec& ex, const Stmt& st) {
  int kind = 0, style = -1;
  for (int i = 0; i < kStructCount; i++)
    if (st.flags & (1ull << i)) kind = kStructs[i].kind;
  for (int i = 0; i < kStyleCount; i++)
    if (st.flags & (1ull << (kStructCount + i))) style = kStyles[i].kind;
  Anchor a;
  NodeP at = st.object ? st.object : ex.ph("at");
  if (at) {
    if (!ex.pos1(at, a)) return RES_ERR;
  } else if (!ex.there(a)) {
    return RES_ERR;
  }
  ivec3 c = footAt(ex, a.cell);
  uint32_t seed;
  if (!seedOf(ex, seed, c)) return RES_ERR;
  Rng r(seed);
  const WorldGen& gen = ex.world.gen();
  Biome b = gen.column(c.x, c.z).biome;
  if (!kind) kind = (b == B_SWAMP || b == B_JUNGLE) ? 5 : 1;
  WorldGen::StructPlan P;
  P.kind = kind;
  P.seed = r.nextu();
  P.style = style >= 0 ? style : styleFor(b);
  P.storyH = 10;
  // its size, as the world makes them (or as asked)
  if (kind == 1 || kind == 3 || kind == 5) {
    P.w = 13 + r.range(0, 11);
    P.d = 11 + r.range(0, 7);
    if (r.nextf() < 0.5f) std::swap(P.w, P.d);
    P.stories = (kind == 1 && r.nextf() < 0.35f) ? 2 : 1;
  } else if (kind == 2) {
    int R = 4 + r.range(0, 3);
    P.w = P.d = 2 * R + 1;
    P.stories = 3 + r.range(0, 3);
  } else {
    P.w = P.d = 5;
  }
  if (NodeP n = ex.ph("size")) {
    if (kind == 4) return ex.fail(n, "a well is always 5 by 5"), RES_ERR;
    double v[3];
    int cnt = 0;
    if (!ex.size(n, v, cnt)) return RES_ERR;
    int w = (int)std::lround(v[0]), d = (int)std::lround(cnt >= 3 ? v[2] : cnt == 2 ? v[1] : v[0]);
    if (kind == 2) {
      w = d = std::max(w, d) | 1;  // (a tower is round: odd, as wide as deep)
      if (w < 7 || w > 21) return ex.fail(n, "a tower 7 to 21 blocks wide"), RES_ERR;
    } else if (w < 9 || d < 9 || w > 48 || d > 48) {
      return ex.fail(n, "9 to 48 blocks wide and deep"), RES_ERR;
    }
    P.w = w;
    P.d = d;
  }
  P.ridgeX = P.w >= P.d;
  if (NodeP n = ex.ph("stories")) {
    double v;
    if (!ex.num(n, v)) return RES_ERR;
    int s = (int)std::lround(v);
    int most = kind == 2 ? 8 : (kind == 1 ? 4 : 1);
    if (kind == 4) return ex.fail(n, "a well has no stories"), RES_ERR;
    if (s < 1 || s > most) return ex.fail(n, std::string("a ") + (kind == 2 ? "tower" : kind == 1 ? "house" : "building like that") + " of 1 to " + std::to_string(most) + (most == 1 ? " story" : " stories")), RES_ERR;
    P.stories = s;
  }
  P.x0 = c.x - P.w / 2;
  P.z0 = c.z - P.d / 2;
  // its door: the way asked, else toward whoever builds it
  P.doorSide = r.range(0, 4);
  PlayerInfo me;
  if (NodeP n = ex.ph("facing")) {
    ivec3 d;
    if (!ex.dir(n, d)) return RES_ERR;
    if (d.y) return ex.fail(n, "a door faces north, south, east or west"), RES_ERR;
    P.doorSide = d.x > 0 ? 0 : d.x < 0 ? 1 : d.z > 0 ? 2 : 3;
  } else if (ex.runner(me)) {
    float dx = me.feet.x - ((float)P.x0 + (float)P.w * 0.5f), dz = me.feet.z - ((float)P.z0 + (float)P.d * 0.5f);
    if (std::fabs(dx) > 0.5f || std::fabs(dz) > 0.5f)
      P.doorSide = std::fabs(dx) >= std::fabs(dz) ? (dx > 0 ? 0 : 1) : (dz > 0 ? 2 : 3);
  }
  // the ground under its footprint (and water, for a hut on stilts)
  Reader& rd = ex.reader();
  int gmin = INT32_MAX, gmax = INT32_MIN, wet = INT32_MIN;
  for (int iz = 0; iz <= 2; iz++)
    for (int ix = 0; ix <= 2; ix++) {
      int x = P.x0 + ix * (P.w - 1) / 2, z = P.z0 + iz * (P.d - 1) / 2;
      int y = c.y + 24, ground = INT32_MIN;
      for (; y > c.y - 40; y--) {
        uint32_t s = rd.get(ivec3(x, y, z));
        if (!s) continue;
        if (ex.reg.state(s).flags & SF_LIQUID) {
          wet = std::max(wet, y);
          continue;
        }
        if (isGround(ex.reg, s)) {
          ground = y;
          break;
        }
      }
      if (ground == INT32_MIN) ground = c.y - 1;
      gmin = std::min(gmin, ground);
      gmax = std::max(gmax, ground);
    }
  P.groundMin = gmin;
  P.groundMax = gmax;
  if (kind == 5) {
    P.floorY = std::max(gmax, wet) + 6;
    P.footY = gmin - 5;
  } else {
    P.floorY = (gmin + gmax + 1) / 2 + 1;
    P.footY = gmin - 4;
    if (kind == 1 && r.nextf() < 0.3f) {
      P.basement = true;
      P.footY = std::min(P.footY, P.floorY - 13);
    }
    if (kind == 2) P.footY = gmin - 7;
    if (kind == 4) P.footY = P.floorY - 18;
  }
  ivec3 lo(P.x0 - 4, P.footY - 2, P.z0 - 4);
  ivec3 hi(P.x0 + P.w + 3, P.floorY + P.stories * P.storyH + std::max(P.w, P.d) / 2 + 12, P.z0 + P.d + 3);
  auto box = std::const_pointer_cast<Region>(boxRegion(lo, hi));  // (a new one: ours to change)
  box->chunksOnly = true;
  if (!withinLimit(ex, box->volume())) return RES_ERR;
  World* w = &ex.world;
  auto op = std::make_unique<EditOp>();
  op->area = box;
  op->plan = [w, P, lo, hi](EditOp& o) {
    std::vector<uint32_t> was((size_t)CS3), now;
    for (ivec3 cp : o.chunks) {
      auto ch = w->chunk(cp);
      if (!ch) continue;
      {
        std::lock_guard<std::mutex> l(ch->mu);
        ch->blocks.decode(was.data());
      }
      now = was;
      w->gen().structureInto(P, cp, now.data());
      ivec3 base = cp * CS;
      for (int i = 0; i < CS3; i++) {
        if (now[(size_t)i] == was[(size_t)i]) continue;
        ivec3 p = base + ivec3(i & (CS - 1), i >> 10, (i >> 5) & (CS - 1));
        if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z) continue;
        o.list.push_back({p, now[(size_t)i]});
      }
    }
  };
  Teller tell = ex.teller();
  std::string what = std::string(kStructs[0].name);
  for (auto& k : kStructs)
    if (k.kind == kind) what = k.name;
  std::string styleName = kStyles[0].name;
  for (auto& s : kStyles)
    if (s.kind == P.style) styleName = s.name;
  std::string desc = std::string(article(styleName)) + styleName + " " + what;
  if (kind == 1 || kind == 2) desc += " of " + plural(P.stories, "story", "stories");
  ivec3 where(P.x0 + P.w / 2, P.floorY, P.z0 + P.d / 2);
  std::string door = kind == 4 ? "" : std::string(", its door facing ") + kSides[P.doorSide];
  op->done = [tell, desc, where, door](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    std::string s = "Built " + desc + " at " + fmtPos(where) + door + " (" + plural(o.changed, "block", "blocks") + ")";
    if (o.undoDropped) s += " (too big to undo)";
    tell(s, 1);
  };
  return ex.edit(std::move(op));
}

}  // namespace

void addGenCommands(std::vector<CmdDef>& out) {
  const std::string G = "Generate";
  std::vector<std::string> species;
  for (auto& s : kSpecies) species.push_back(s.words);
  {
    CmdDef c;
    c.names = "tree|grow|grow tree|plant tree|plant";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "grows a tree (or a boulder, log, giant mushroom...) as the world grows them: what the land there grows, or the species named";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at|on", K_POS, false, false, "where"), P("seed", K_NUM, false, false, "the same seed grows the same tree")};
    c.flags = species;
    c.flags.push_back("swamp|swampy");
    c.flags.push_back("snowy|frozen");
    c.flags.push_back("tree|trees");
    c.examples = {"tree", "grow oak at there", "grow jungle giant at 10 40 -20", "plant birch here seed 7", "grow pine there snowy",
                  "grow giant mushroom at there"};
    c.more = "It stands on the ground under the place named (or on top of the ground there). Species: oak, birch, pine, jungle giant, "
             "acacia, blossom, palm, cactus, and boulder, fallen log, giant mushroom, rock. Without one it grows what the biome "
             "there grows. swamp or snowy grow it as it grows in that land.";
    c.run = runTree;
    out.push_back(c);
  }
  {
    CmdDef c;
    c.names = "forest|grow forest|plant forest|woods|grove";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "grows a forest over an area: trees spaced as nature spaces them, on soil with room above";
    c.object = K_AREA;
    c.objectHelp = "area";
    c.phrases = {P("density", K_NUM, false, false, "how many of the spots grow a tree (default 60%)"),
                 P("spacing|apart", K_NUM, false, false, "how far apart trees grow (blocks)"),
                 P("seed", K_NUM, false, false, "the same seed grows the same forest")};
    c.flags = species;
    c.flags.push_back("swamp|swampy");
    c.flags.push_back("snowy|frozen");
    c.flags.push_back("tree|trees");
    c.flags.push_back("force");
    c.examples = {"forest selection", "forest around me radius 40", "forest selection birch pine density 80%",
                  "forest around me radius 30 palm spacing 12", "forest selection boulders density 30%"};
    c.more = "Every spot grows what its own land grows (a forest that crosses from plains into taiga changes with it) unless "
             "species are named; with several, each tree is one of them. Trees grow only on soil (grass, dirt, sand, snow...) "
             "with room above: not on roofs, leaves or under water.";
    c.run = runForest;
    out.push_back(c);
  }
  {
    CmdDef c;
    c.names = "build|construct|erect";
    c.group = G;
    c.effect = O_CREATES;
    c.help = "builds a house, tower, ruin, well or stilt hut as the world builds them, in the style of the land or the one named";
    c.object = K_POS;
    c.objectHelp = "where";
    c.phrases = {P("at|on", K_POS, false, false, "where (its middle)"),
                 P("facing|door facing|door toward", K_DIR, false, false, "which way its door faces (default: toward you)"),
                 P("stories|floors|levels", K_NUM, false, false, "how many stories"),
                 P("size", K_SIZE, false, false, "width by depth"),
                 P("seed", K_NUM, false, false, "the same seed builds the same building")};
    for (auto& k : kStructs) c.flags.push_back(k.words);
    for (auto& s : kStyles) c.flags.push_back(s.words);
    c.flags.push_back("force");
    c.examples = {"build house at there", "build tower there stories 5", "build nordic house here facing south",
                  "build ruin at there", "build well at there", "build desert house there size 20 by 14 seed 3"};
    c.more = "Kinds: house, tower, ruin, well, stilt hut. Styles: village, nordic, desert, mountain, tropical (without one, "
             "the style the biome builds in). It sits on the ground there: foundations go down to the lowest ground under it, "
             "a hillside is dug into, and a stilt hut stands above the water.";
    c.run = runBuild;
    out.push_back(c);
  }
}

}  // namespace cmd
