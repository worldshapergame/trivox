// Procedural structures: houses (timber, log cabin, stone, desert, stilt huts), towers, ruins and wells.
// Every structure is a deterministic plan per region cell; each chunk builds the part that overlaps it.
// Realism rules: foundations reach below the lowest ground under the footprint (footings, basements,
// stilts driven into the ground), floors/ceilings per storey, gable roofs made of slope models, windows,
// doors, chimneys, ladders between storeys (real size, leaning on a wall, through holes 3 wide and 4 deep the player
// passes), furniture and lights inside.
#include "gen/worldgen.h"
#include "arch/ladderfit.h"
#include "world/chunk.h"
#include "core/util.h"
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <list>

namespace {
inline float hf(int x, int y, int z, uint32_t s) { return (hash3i(x, y, z, s) >> 8) * (1.0f / 16777216.0f); }

struct PlanCache {
  uint64_t key = 0;
  std::unordered_map<uint64_t, std::pair<bool, WorldGen::StructPlan>> map;
};
thread_local PlanCache t_cache;
}  // namespace

bool WorldGen::structurePlan(int rx, int rz, StructPlan& P) const {
  // per-thread cache (plans are pure functions of seed/params/region)
  uint64_t gk = paramKey_;
  if (t_cache.key != gk || t_cache.map.size() > 4096) { t_cache.map.clear(); t_cache.key = gk; }
  uint64_t rk = ((uint64_t)(uint32_t)rx << 32) | (uint32_t)rz;
  auto it = t_cache.map.find(rk);
  if (it != t_cache.map.end()) { P = it->second.second; return it->second.first; }
  auto done = [&](bool ok) { t_cache.map[rk] = {ok, P}; return ok; };

  P = StructPlan();
  const int CELL = STRUCT_CELL;
  uint32_t seed32 = (uint32_t)p_.seed;
  Rng r(hash3i(rx, 77, rz, seed32 + 5000));
  float chance = 0.42f * std::min(2.5f, p_.structures);
  if (r.nextf() > chance) return done(false);
  float k = r.nextf();
  int cxm = rx * CELL + CELL / 2, czm = rz * CELL + CELL / 2;
  ColumnInfo cc = column(cxm, czm);
  Biome b = cc.biome;
  if (b == B_OCEAN || b == B_DEEP_OCEAN || b == B_RIVER || b == B_PEAKS) return done(false);
  P.seed = r.nextu();
  if (k < 0.52f) P.kind = (b == B_SWAMP || b == B_JUNGLE) ? 5 : 1;
  else if (k < 0.72f) P.kind = 3;
  else if (k < 0.86f) P.kind = 2;
  else P.kind = 4;
  if (b == B_BEACH && P.kind != 3) return done(false);
  switch (b) {
    case B_TAIGA: case B_SNOWY: P.style = 1; break;
    case B_DESERT: case B_BADLANDS: case B_SAVANNA: P.style = 2; break;
    case B_MOUNTAINS: P.style = 3; break;
    case B_SWAMP: case B_JUNGLE: P.style = 4; break;
    default: P.style = 0; break;
  }
  if (P.kind == 1 || P.kind == 3 || P.kind == 5) {
    P.w = 13 + r.range(0, 11);
    P.d = 11 + r.range(0, 7);
    if (P.d > P.w) std::swap(P.w, P.d);
    P.ridgeX = true;
    if (r.nextf() < 0.5f) { std::swap(P.w, P.d); P.ridgeX = false; }
    P.stories = (P.kind == 1 && r.nextf() < 0.35f) ? 2 : 1;
  } else if (P.kind == 2) {
    int R = 4 + r.range(0, 3);
    P.w = P.d = 2 * R + 1;
    P.stories = 3 + r.range(0, 3);
  } else {
    P.w = P.d = 5;
  }
  P.storyH = 10;
  P.x0 = rx * CELL + 14 + r.range(0, CELL - P.w - 28);
  P.z0 = rz * CELL + 14 + r.range(0, CELL - P.d - 28);
  P.doorSide = r.range(0, 4);
  // ground under the footprint
  float hmin = 1e9f, hmax = -1e9f;
  for (int iz = 0; iz <= 2; iz++)
    for (int ix = 0; ix <= 2; ix++) {
      float h = column(P.x0 + ix * (P.w - 1) / 2, P.z0 + iz * (P.d - 1) / 2).height;
      hmin = std::min(hmin, h);
      hmax = std::max(hmax, h);
    }
  P.groundMin = (int)std::floor(hmin);
  P.groundMax = (int)std::floor(hmax);
  float maxSlope = P.kind == 2 ? 20.0f : P.kind == 4 ? 6.0f : 14.0f;
  if (hmax - hmin > maxSlope) return done(false);
  if (P.kind == 5) {
    if (hmax < seaY_ - 6) return done(false);
    P.floorY = std::max(P.groundMax, seaY_) + 6;
    P.footY = P.groundMin - 5;
  } else {
    if (hmin <= seaY_ + 1) return done(false);
    P.floorY = (int)std::lround((hmin + hmax) * 0.5f) + 1;
    P.footY = P.groundMin - 4;  // footing about 1.3 m below the lowest ground
    if (P.kind == 1 && r.nextf() < 0.3f) { P.basement = true; P.footY = std::min(P.footY, P.floorY - 13); }
    if (P.kind == 2) P.footY = P.groundMin - 7;
    if (P.kind == 4) P.footY = P.floorY - 18;
  }
  return done(true);
}

void WorldGen::structureInto(const StructPlan& p, ivec3 cpos, uint32_t* out) const {
  buildStructure(p, cpos.x * CS, cpos.y * CS, cpos.z * CS, out);
}

bool WorldGen::nearStructure(int x, int z, int margin) const {
  const int CELL = STRUCT_CELL;
  int rx0 = floordiv(x - margin, CELL), rx1 = floordiv(x + margin, CELL);
  int rz0 = floordiv(z - margin, CELL), rz1 = floordiv(z + margin, CELL);
  StructPlan P;
  for (int rz = rz0; rz <= rz1; rz++)
    for (int rx = rx0; rx <= rx1; rx++)
      if (structurePlan(rx, rz, P)) {
        if (x >= P.x0 - margin && x < P.x0 + P.w + margin && z >= P.z0 - margin && z < P.z0 + P.d + margin) return true;
      }
  return false;
}

void WorldGen::structureBox(const StructPlan& P, ivec3& lo, ivec3& hi) {
  lo = ivec3(P.x0 - 4, P.footY - 2, P.z0 - 4);
  hi = ivec3(P.x0 + P.w + 3, P.floorY + P.stories * P.storyH + std::max(P.w, P.d) / 2 + 12, P.z0 + P.d + 3);
}

void WorldGen::placeStructures(ivec3 cpos, uint32_t* out) const {
  const int CELL = STRUCT_CELL;
  int bx = cpos.x * CS, by = cpos.y * CS, bz = cpos.z * CS;
  int rx0 = floordiv(bx - 8, CELL), rx1 = floordiv(bx + CS + 8, CELL);
  int rz0 = floordiv(bz - 8, CELL), rz1 = floordiv(bz + CS + 8, CELL);
  StructPlan P;
  for (int rz = rz0; rz <= rz1; rz++)
    for (int rx = rx0; rx <= rx1; rx++) {
      if (!structurePlan(rx, rz, P)) continue;
      ivec3 lo, hi;
      structureBox(P, lo, hi);
      if (lo.x >= bx + CS || hi.x < bx || lo.z >= bz + CS || hi.z < bz) continue;
      if (lo.y >= by + CS || hi.y < by) continue;
      buildStructure(P, bx, by, bz, out);
    }
}

void WorldGen::structureTextures(const StructPlan& P, Rng& r, int& wallT, int& postT, int& roofT, int& floorT, int& foundT) const {
  wallT = S.tPlaster, postT = S.tBarkOak, roofT = S.tRoofTiles, floorT = S.tPlanksOak, foundT = S.tCobble;
  switch (P.style) {
    case 1: wallT = S.tPlanksPine; postT = S.tBarkPine; roofT = S.tPlanksDark; floorT = S.tPlanksPine; foundT = S.tStoneBricks; break;
    case 2: wallT = S.tSandBricks; postT = S.tSandstone; roofT = S.tSandstone; floorT = S.tTiles; foundT = S.tSandstone; break;
    case 3: wallT = S.tStoneBricks; postT = S.tCobble; roofT = S.tSlate; floorT = S.tPlanksDark; foundT = S.tStoneBricks; break;
    case 4: wallT = S.tPlanksOak; postT = S.tBarkJungle >= 0 ? S.tBarkJungle : S.tBarkOak; roofT = S.tThatch; floorT = S.tPlanksOak; foundT = S.tCobble; break;
    default: if (r.nextf() < 0.4f) roofT = S.tThatch; if (r.nextf() < 0.3f) wallT = S.tBricks; break;
  }
}

// What a structure is from afar: its body as a box of its walls' material with its roof's on top, as high as its
// walls and half its roof (a gable roof fills half the box over the walls). A tower: a square of its disc's area,
// as high as its storeys. A ruin: its walls, broken to about half a storey. A well: its shaft and its roof on posts.
void WorldGen::structureBoxes(const StructPlan& P, std::vector<StructBox>& out) const {
  Registry& reg = *reg_;
  Rng r(P.seed);
  int wallT, postT, roofT, floorT, foundT;
  structureTextures(P, r, wallT, postT, roofT, floorT, foundT);
  auto cube = [&](int tex) { return tex >= 0 ? reg.simple(S.mFull, tex) : 0u; };
  const int X0 = P.x0, Z0 = P.z0, X1 = P.x0 + P.w, Z1 = P.z0 + P.d, F = P.floorY, H = P.storyH;
  StructBox b;
  switch (P.kind) {
    case 2: {  // tower
      const int R = P.w / 2, half = std::max(1, (int)std::lround(R * 0.886f + 0.443f));  // (pi r^2 = (2 half)^2)
      const int cx = (X0 + X1 - 1) / 2, cz = (Z0 + Z1 - 1) / 2;
      b.lo = ivec3(cx - half + 1, P.groundMin, cz - half + 1);
      b.hi = ivec3(cx + half, F + P.stories * H + 1, cz + half);
      b.top = b.side = cube(S.tStoneBricks);
      break;
    }
    case 3:  // ruin
      b.lo = ivec3(X0, F, Z0);
      b.hi = ivec3(X1, F + 5, Z1);
      b.top = b.side = cube(S.tCobble);
      break;
    case 4:  // well
      b.lo = ivec3(X0 - 1, F, Z0 - 1);
      b.hi = ivec3(X1 + 1, F + 9, Z1 + 1);
      b.side = cube(S.tStoneBricks);
      b.top = cube(S.tPlanksOak);
      break;
    default: {  // house, stilt hut
      const int walls = P.stories * H, roof = std::min(P.w, P.d) / 2;
      b.lo = ivec3(X0, F, Z0);
      b.hi = ivec3(X1, F + walls + roof / 2, Z1);
      b.top = cube(roofT);
      b.side = cube(wallT);
      break;
    }
  }
  if (b.top && b.side) out.push_back(b);
}

void WorldGen::buildStructure(const StructPlan& P, int bx, int by, int bz, uint32_t* out) const {
  Registry& reg = *reg_;
  const int full = S.mFull;
  auto inChunk = [&](int x, int y, int z) { return x >= bx && y >= by && z >= bz && x < bx + CS && y < by + CS && z < bz + CS; };
  auto put = [&](int x, int y, int z, uint32_t s) {
    if (inChunk(x, y, z)) out[cidx(x - bx, y - by, z - bz)] = s;
  };
  auto getc = [&](int x, int y, int z) -> uint32_t { return inChunk(x, y, z) ? out[cidx(x - bx, y - by, z - bz)] : 0; };
  // filled box clamped to the chunk
  auto box = [&](int x0, int y0, int z0, int x1, int y1, int z1, uint32_t s) {
    int ax = std::max(x0, bx), ay = std::max(y0, by), az = std::max(z0, bz);
    int cx = std::min(x1, bx + CS - 1), cy = std::min(y1, by + CS - 1), cz = std::min(z1, bz + CS - 1);
    for (int y = ay; y <= cy; y++)
      for (int z = az; z <= cz; z++)
        for (int x = ax; x <= cx; x++) out[cidx(x - bx, y - by, z - bz)] = s;
  };
  // empties a box (digging into a hillside); plants that stood on its top layer go too (nothing under them)
  auto clear = [&](int x0, int y0, int z0, int x1, int y1, int z1) {
    box(x0, y0, z0, x1, y1, z1, 0);
    int y = y1 + 1;
    if (y < by || y >= by + CS) return;
    for (int z = std::max(z0, bz); z <= std::min(z1, bz + CS - 1); z++)
      for (int x = std::max(x0, bx); x <= std::min(x1, bx + CS - 1); x++) {
        uint32_t& c = out[cidx(x - bx, y - by, z - bz)];
        if (c && !(reg.state(c).flags & (SF_COLLIDE | SF_LIQUID))) c = 0;
      }
  };
  auto ring = [&](int x0, int y0, int z0, int x1, int y1, int z1, uint32_t s) {
    box(x0, y0, z0, x1, y1, z0, s); box(x0, y0, z1, x1, y1, z1, s);
    box(x0, y0, z0, x0, y1, z1, s); box(x1, y0, z0, x1, y1, z1, s);
  };
  auto st = [&](int model, int tex, int rot = 0) { return reg.simple(model, tex, rot); };
  // A ladder at its real size (1.5 voxels wide: see ladders.lua) from row y0 to row y1 (inclusive, so its top is at
  // y1 + 1), against the wall behind the column (x, z) on its side away from `face` (the DIRS face pointing from the
  // wall into the room), its middle across over the column's: leaning on the wall with its foot r/16 voxel out (0:
  // upright), as a stack of ladder blocks builds itself (arch/ladderfit.h). Its pieces go into the cells they reach:
  // into air, or as a layer of what is there where it fits (a plant, water).
  auto ladderUp = [&](int x, int z, int face, int y0, int y1, int r) {
    if (S.mLadder < 0 || y1 < y0) return;
    const Layer mat = reg.state(st(S.mLadder, S.tPlanksOak, orientationFrom(face, 2))).l[0];
    for (const BuildPiece& p : ladderPieces(reg, mat, ivec3(x, y0, z), y0, y1 - y0 + 1, r)) {
      if (!inChunk(p.cell.x, p.cell.y, p.cell.z)) continue;
      uint32_t& cell = out[cidx(p.cell.x - bx, p.cell.y - by, p.cell.z - bz)];
      for (int i = 0; i < p.n; i++) {
        if (!cell) cell = reg.internLayers(&p.l[i], 1);
        else if (!(reg.state(cell).flags & SF_COLLIDE) && reg.fits(cell, p.l[i])) cell = reg.withLayer(cell, p.l[i]);
      }
    }
  };
  auto mixed = [&](int ta, int tb, int mode, uint8_t a, uint8_t b2, uint8_t c, uint8_t d) {
    uint8_t p[4] = {a, b2, c, d};
    return reg.mixed(full, ta, tb, mode, p);
  };
  Rng r(P.seed);
  const int X0 = P.x0, Z0 = P.z0, X1 = P.x0 + P.w - 1, Z1 = P.z0 + P.d - 1, F = P.floorY;
  const int H = P.storyH;
  const int cxm = (X0 + X1) / 2, czm = (Z0 + Z1) / 2;

  // ---------------------------------------------------------------- materials per style
  int wallT, postT, roofT, floorT, foundT;
  structureTextures(P, r, wallT, postT, roofT, floorT, foundT);
  uint32_t wall = st(full, wallT), post = st(full, postT), floorS = st(full, floorT), found = st(full, foundT);
  uint32_t roofFull = st(full, roofT);
  uint32_t fill = S.dirt;
  uint32_t glassX = st(S.mPane, S.tGlass, 0), glassZ = st(S.mPane, S.tGlass, 1);
  uint32_t lamp = st(S.mLantern, S.tLampWarm, 0);
  uint32_t lampHang = st(S.mLantern, S.tLampWarm, orientationFrom(3, 4));

  // ================================================================ well
  if (P.kind == 4) {
    int bottom = F - 17;
    uint32_t sb = st(full, S.tStoneBricks), water = st(full, S.tWater);
    clear(X0 - 1, F, Z0 - 1, X1 + 1, F + 9, Z1 + 1);                          // dug into the slope
    box(X0 - 1, F - 1, Z0 - 1, X1 + 1, F - 1, Z1 + 1, st(full, S.tCobble));  // paving
    box(X0, bottom - 1, Z0, X1, bottom - 1, Z1, sb);                          // floor slab of the shaft
    ring(X0, bottom, Z0, X1, F + 1, Z1, sb);
    box(X0 + 1, bottom, Z0 + 1, X1 - 1, F + 1, Z1 - 1, 0);
    box(X0 + 1, bottom, Z0 + 1, X1 - 1, bottom + 3, Z1 - 1, water);
    // two posts and a cross beam: where they meet, post and beam are layered in one block (the roof rests on the
    // post tops); the chain hangs from a stub under the beam's middle
    uint32_t pst = st(S.mPillar4, S.tBarkOak);
    uint32_t beam = st(S.mPillar4, S.tBarkOak, orientationFrom(0, 2));
    Layer pb[2] = {reg.state(pst).l[0], reg.state(beam).l[0]};
    uint32_t postBeam = reg.internLayers(pb, 2);
    int stubM = reg.modelId("stub_4");
    uint32_t hook = beam;
    if (stubM >= 0) {
      Layer bh[2] = {reg.state(beam).l[0], reg.state(st(stubM, S.tBarkOak, orientationFrom(2, 4))).l[0]};
      hook = reg.internLayers(bh, 2);
    }
    for (int y = F + 2; y <= F + 6; y++) { put(X0, y, czm, pst); put(X1, y, czm, pst); }
    for (int x = X0; x <= X1; x++) put(x, F + 7, czm, x == X0 || x == X1 ? postBeam : x == cxm ? hook : beam);
    box(X0 - 1, F + 8, Z0 - 1, X1 + 1, F + 8, Z1 + 1, st(S.mSlab, S.tPlanksOak));
    for (int y = F + 3; y <= F + 6; y++) put(cxm, y, czm, st(S.mChain, S.tIron));
    return;
  }

  // ================================================================ tower
  if (P.kind == 2) {
    int R = P.w / 2;
    int height = P.stories * H;
    uint32_t brick = mixed(S.tStoneBricks, S.tMossyCobble, MIX_NOISE, 60, 70, 60, (uint8_t)(P.seed & 255));
    uint32_t tile = st(full, S.tStoneBricks);
    auto inDisc = [&](int x, int z, float rr) { float dx = x - cxm, dz = z - czm; return dx * dx + dz * dz <= rr * rr; };
    // the first ladder's side: opposite the door; the next storey's on the other side, and so on (no slit behind them)
    const float ladAng = std::atan2(P.doorSide == 2 ? -1.0f : P.doorSide == 3 ? 1.0f : 0.0f,
                                    P.doorSide == 0 ? -1.0f : P.doorSide == 1 ? 1.0f : 0.0f);
    for (int z = Z0 - 1; z <= Z1 + 1; z++)
      for (int x = X0 - 1; x <= X1 + 1; x++) {
        float dx = (float)(x - cxm), dz = (float)(z - czm);
        float d = std::sqrt(dx * dx + dz * dz);
        if (d > R + 1.0f) continue;
        // foundation: solid disc, wider footing at the bottom
        int fy1 = d > R + 0.4f ? P.footY + 2 : F - 1;
        if (d <= R + 0.4f || true) box(x, P.footY, z, x, std::min(fy1, F - 1), z, found);
        if (d > R + 0.4f) continue;
        bool wallCell = d > R - 1.0f;
        // walls with slits
        for (int y = F; y < F + height; y++) {
          int lvl = (y - F) % H;
          if (wallCell) {
            float ang = std::atan2(dz, dx);
            const float la = ladAng + (((y - F) / H) & 1 ? PI : 0.0f);
            bool slit = (lvl >= 3 && lvl <= 5) && (std::fabs(std::fmod(ang + 2 * PI + 0.25f, PI / 2)) < 0.5f) &&
                        std::fabs(std::remainder(ang - la, 2 * PI)) > 0.5f;
            put(x, y, z, slit ? 0 : brick);
          } else {
            put(x, y, z, lvl == H - 1 ? floorS : 0);
          }
        }
        // top platform + battlements
        int ty = F + height;
        put(x, ty - 1, z, tile);
        if (wallCell) {
          float ang = std::atan2(dz, dx);
          if (((int)std::floor((ang + PI) * R / 1.5f)) % 2 == 0) put(x, ty, z, brick);
        }
      }
    // door
    int dside = P.doorSide;
    int ddx = dside == 0 ? 1 : dside == 1 ? -1 : 0, ddz = dside == 2 ? 1 : dside == 3 ? -1 : 0;
    for (int i = R - 1; i <= R; i++)
      for (int w = -1; w <= 1; w++)
        for (int y = F; y < F + 7; y++) put(cxm + ddx * i + (ddz != 0 ? w : 0), y, czm + ddz * i + (ddx != 0 ? w : 0), 0);
    // a ladder up each storey, leaning on the wall (its foot out a quarter of its height; an eighth in the narrowest
    // towers, where the next storey's ladder stands across the room): the first against the wall opposite the door,
    // each next one against the other wall, up through a hole in the floor above (3 wide, 4 deep from the wall, 3 in
    // the narrowest: room for the player climbing it), the last through the platform. The wall's inner face behind each is cut back to a flat niche as wide as the hole, up through the
    // storey above too (the climber's head and shoulders go up there before the feet), and no merlon stands over the
    // last.
    auto cellAt = [&](int a, int across, int& x, int& z) {  // a: out from the middle toward the first ladder's wall
      x = cxm - ddx * a + (ddz != 0 ? across : 0);
      z = czm - ddz * a + (ddx != 0 ? across : 0);
    };
    {
      const int face0 = ddx > 0 ? 0 : ddx < 0 ? 1 : ddz > 0 ? 4 : 5;
      const int lean = ladderLean(H, R >= 5 ? 0 : 3), deep = R >= 5 ? 4 : 3;
      for (int s = 0; s < P.stories; s++) {
        const int sg = (s & 1) ? -1 : 1, yb = F + s * H;
        for (int a = R - deep; a <= R - 1; a++)
          for (int across = -1; across <= 1; across++) {
            int x, z;
            cellAt(sg * a, across, x, z);
            for (int y = yb; y <= std::min(yb + 2 * H - 2, F + height); y++)
              if (a == R - 1 || y == yb + H - 1) put(x, y, z, 0);
          }
        int lx, lz;
        cellAt(sg * (R - 1), 0, lx, lz);
        ladderUp(lx, lz, (s & 1) ? (face0 ^ 1) : face0, yb, yb + H - 1, lean);
      }
    }
    // lights: one lantern per floor and a beacon on top, beside the ladders' holes
    {
      int lx, lz;
      cellAt(0, 2, lx, lz);
      for (int s = 0; s < P.stories; s++) put(lx, F + s * H + H - 2, lz, lampHang);
      put(lx, F + height, lz, st(full, S.tLampWarm));
    }
    (void)inDisc;
    return;
  }

  // ================================================================ houses / ruins / stilt huts
  const bool ruin = P.kind == 3, stilt = P.kind == 5;
  const int floors = ruin ? 1 : P.stories;
  const int roofBase = F + floors * H - 1;
  // foundation
  if (stilt) {
    uint32_t pile = st(S.mPillar8, postT);
    for (int z = Z0; z <= Z1; z += std::max(1, (Z1 - Z0) / 3))
      for (int x = X0; x <= X1; x += std::max(1, (X1 - X0) / 3))
        for (int y = P.footY; y < F - 1; y++) put(x, y, z, pile);
    for (int y = P.footY; y < F - 1; y++) { put(X1, y, Z1, pile); put(X0, y, Z1, pile); put(X1, y, Z0, pile); }
    box(X0, F - 1, Z0, X1, F - 1, Z1, floorS);
  } else {
    // footing (two layers, one voxel wider), perimeter foundation walls, fill / basement, floor
    box(X0 - 1, P.footY, Z0 - 1, X1 + 1, P.footY + 1, Z1 + 1, found);
    ring(X0, P.footY + 2, Z0, X1, F - 1, Z1, found);
    if (P.basement) {
      int bf = F - 12;
      box(X0 + 1, P.footY + 2, Z0 + 1, X1 - 1, bf, Z1 - 1, found);
      box(X0 + 1, bf + 1, Z0 + 1, X1 - 1, F - 2, Z1 - 1, 0);
      put(X0 + 2, bf + 1, Z0 + 2, lamp);
      // barrels/crates along a wall
      for (int x = X0 + 3; x < X1 - 1; x += 3) put(x, bf + 1, Z1 - 1, st(full, S.tPlanksDark));
    } else box(X0 + 1, P.footY + 2, Z0 + 1, X1 - 1, F - 2, Z1 - 1, fill);
    if (!ruin) box(X0 + 1, F - 1, Z0 + 1, X1 - 1, F - 1, Z1 - 1, floorS);
    else {
      for (int z = Z0 + 1; z < Z1; z++)
        for (int x = X0 + 1; x < X1; x++)
          if (hf(x, F, z, P.seed) < 0.55f) put(x, F - 1, z, st(full, S.tCobble));
    }
    // clear the space above the floor (houses dug into hillsides), with a one voxel margin
    int clearTop = ruin ? F + 12 : roofBase + std::max(P.w, P.d) / 2 + 3;
    clear(X0 - 1, F, Z0 - 1, X1 + 1, clearTop, Z1 + 1);
  }

  // walls per storey
  auto isPost = [&](int along, int len) { return along == 0 || along == len - 1 || (len > 9 && along % 6 == 0); };
  for (int s = 0; s < floors; s++) {
    int yb = F + s * H;
    for (int y = yb; y < yb + H - 1; y++) {
      int lvl = y - yb;
      for (int z = Z0; z <= Z1; z++)
        for (int x = X0; x <= X1; x++) {
          bool edgeX = x == X0 || x == X1, edgeZ = z == Z0 || z == Z1;
          if (!edgeX && !edgeZ) continue;
          int along = edgeZ ? x - X0 : z - Z0, len = edgeZ ? P.w : P.d;
          bool corner = edgeX && edgeZ;
          uint32_t sState = (corner || isPost(along, len)) && P.style != 2 ? post : wall;
          if (ruin) {
            float decay = 4 + hf(x, 0, z, P.seed + 3) * 9 - (hf(x / 3, 1, z / 3, P.seed) * 6);
            if (lvl > decay) continue;
            // a fallen-in window: the wall over it is gone too (it would hang on nothing)
            int sg = along % 6;
            if (!corner && !isPost(along, len) && sg >= 2 && sg <= 4 && len > 6 && lvl >= 3) continue;
            sState = hf(x, y, z, P.seed + 5) < 0.45f ? st(full, S.tMossyCobble) : st(full, S.tCobble);
          }
          // windows between posts
          int seg = along % 6;
          bool window = !corner && !isPost(along, len) && seg >= 2 && seg <= 4 && lvl >= 3 && lvl <= 5 && len > 6;
          // none behind the ladder up to the next storey (the -X wall's far end: the cells along d-4 to d-2)
          if (window && x == X0 && !edgeZ && s + 1 < floors && along - seg + 4 >= P.d - 4 && along - seg + 2 <= P.d - 2)
            window = false;
          if (window && !ruin) sState = edgeZ ? glassX : glassZ;
          if (window && ruin) sState = 0;
          put(x, y, z, sState);
        }
    }
    // ceiling / next floor with beams on the perimeter
    if (!ruin) {
      box(X0 + 1, yb + H - 1, Z0 + 1, X1 - 1, yb + H - 1, Z1 - 1, floorS);
      ring(X0, yb + H - 1, Z0, X1, yb + H - 1, Z1, P.style == 2 ? wall : post);
    }
  }
  // door (ground floor) + steps down to the ground
  {
    int side = P.doorSide;
    int dx = side == 0 ? X1 : side == 1 ? X0 : cxm, dz = side == 2 ? Z1 : side == 3 ? Z0 : czm;
    int ox = side == 0 ? 1 : side == 1 ? -1 : 0, oz = side == 2 ? 1 : side == 3 ? -1 : 0;
    for (int w = -1; w <= 1; w++)
      for (int y = F; y < (ruin ? F + H : F + 7); y++) put(dx + (oz != 0 ? w : 0), y, dz + (ox != 0 ? w : 0), 0);
    if (!stilt) {
      int front = side == 0 ? 0 : side == 1 ? 1 : side == 2 ? 4 : 5;
      int stepsRot = orientationFrom(2, front);
      // stairs descend away from the door until the generated ground (bounded)
      for (int i = 1; i <= 8; i++) {
        int sy = F - i;
        int sx = dx + ox * i, sz = dz + oz * i;
        if (sy < P.groundMin - 1) break;
        for (int w = -1; w <= 1; w++) {
          int px = sx + (oz != 0 ? w : 0), pz = sz + (ox != 0 ? w : 0);
          put(px, sy, pz, st(S.mStairs, foundT, stepsRot));
          box(px, P.footY + 2, pz, px, sy - 1, pz, found);
          box(px, sy + 1, pz, px, sy + 8, pz, 0);
        }
        if (sy <= P.groundMin) break;
      }
    } else {
      // a ladder from the ground (or the water) up to the door's sill, against the floor's edge under the door. On
      // land a landing of planks lies at its foot, level with the highest ground there, 3 wide and out past its foot
      // by room to stand in front of it (the ground filled up to it): the ground in a swamp is uneven
      const int face = side == 0 ? 0 : side == 1 ? 1 : side == 2 ? 4 : 5;
      const int lx = dx + ox, lz = dz + oz;
      auto at = [&](int k, int w, int& x, int& z) { x = lx + ox * k + (oz != 0 ? w : 0); z = lz + oz * k + (ox != 0 ? w : 0); };
      int y0 = seaY_;
      for (int k = 0; k <= 2; k++) y0 = std::max(y0, surfaceY(lx + ox * k, lz + oz * k) + 1);
      const int pad = (F - y0 + 3) / 4 + 2;  // (its foot out a quarter of its height, then 2 voxels to stand on)
      for (int k = 0; k <= pad; k++)
        for (int w = -1; w <= 1; w++) {
          int x, z;
          at(k, w, x, z);
          y0 = std::max(y0, surfaceY(x, z) + 1);
        }
      y0 = std::min(y0, F - 1);
      if (y0 > seaY_)
        for (int k = 0; k <= pad; k++)
          for (int w = -1; w <= 1; w++) {
            int x, z;
            at(k, w, x, z);
            box(x, surfaceY(x, z) + 1, z, x, y0 - 2, z, fill);
            put(x, y0 - 1, z, floorS);
            clear(x, y0, z, x, y0 + 1, z);
          }
      ladderUp(lx, lz, face, y0, F - 1, ladderLean(F - y0, 0));
    }
  }
  if (ruin) {
    // rubble and moss around the ruin
    uint32_t pebble = st(S.mPebbles >= 0 ? S.mPebbles : full, S.tStone);
    uint32_t moss = st(S.mCarpet >= 0 ? S.mCarpet : full, S.tMoss);
    for (int i = 0; i < 26; i++) {
      int x = X0 - 3 + r.range(0, P.w + 6), z = Z0 - 3 + r.range(0, P.d + 6);
      int y = F;
      if (getc(x, y - 1, z) == 0 && getc(x, y - 2, z) != 0) y--;
      float pick = r.nextf(), pick2 = r.nextf();
      if (getc(x, y, z) != 0 || !inChunk(x, y - 1, z)) continue;
      // only on a whole top face (not on plants, slopes or the air)
      const BlockState& under = reg.state(getc(x, y - 1, z));
      if (!under.bonds || under.contact[2] != 0xFFFF) continue;
      put(x, y, z, pick < 0.3f ? st(full, S.tMossyCobble) : (pick2 < 0.5f ? pebble : moss));
    }
    return;
  }

  // roof
  bool chimney = false;
  if (P.style == 2) {
    box(X0, roofBase, Z0, X1, roofBase, Z1, wall);
    for (int x = X0; x <= X1; x++) for (int z = Z0; z <= Z1; z++) {
      bool edge = x == X0 || x == X1 || z == Z0 || z == Z1;
      if (edge && ((x + z) % 3 != 0)) put(x, roofBase + 1, z, wall);
    }
  } else {
    int span = P.ridgeX ? P.d : P.w;
    int lo = P.ridgeX ? Z0 - 1 : X0 - 1, hi = P.ridgeX ? Z1 + 1 : X1 + 1;
    int aLo = P.ridgeX ? X0 - 1 : Z0 - 1, aHi = P.ridgeX ? X1 + 1 : Z1 + 1;
    int rotLo = P.ridgeX ? orientationFrom(2, 5) : orientationFrom(2, 1);  // slope descending toward -Z / -X
    int rotHi = P.ridgeX ? orientationFrom(2, 4) : orientationFrom(2, 0);
    uint32_t wLo = st(S.mWedge, roofT, rotLo), wHi = st(S.mWedge, roofT, rotHi);
    auto at = [&](int along, int y, int across, uint32_t s) {
      if (P.ridgeX) put(along, y, across, s); else put(across, y, along, s);
    };
    for (int k = 0; k <= span / 2 + 1; k++) {
      int y = roofBase + k;
      int l = lo + k, h = hi - k;
      if (l > h) break;
      for (int a = aLo; a <= aHi; a++) {
        if (l == h) { at(a, y, l, st(S.mSlab, roofT)); continue; }
        at(a, y, l, wLo);
        at(a, y, h, wHi);
        if (k >= 2) { at(a, y - 1, l, roofFull); at(a, y - 1, h, roofFull); }
      }
      // gable triangles
      for (int c = l + 1; c <= h - 1; c++) {
        if (k == 0) continue;
        int g0 = P.ridgeX ? X0 : Z0, g1 = P.ridgeX ? X1 : Z1;
        at(g0, y, c, wall);
        at(g1, y, c, wall);
      }
    }
    // chimney on the +X or +Z gable end, by the ridge (not on the door's wall: it would stand in front of the door
    // and its fireplace inside it)
    if (r.nextf() < 0.65f && P.doorSide != (P.ridgeX ? 0 : 2)) {
      const int top = roofBase + span / 2 + 3;
      const int cx = P.ridgeX ? X1 + 1 : cxm + 1, cz = P.ridgeX ? czm + 1 : Z1 + 1;
      box(cx, P.footY, cz, cx, top, cz, st(full, S.tStoneBricks));
      chimney = true;
    }
  }

  // interior, built at real-world scale (1 voxel = 1/3 m): a 4x3 table on legs with a lantern,
  // chairs, a 6x3 bed, a tall shelf, a fireplace by the chimney, ladders between storeys.
  int fx0 = X0 + 1, fx1 = X1 - 1, fz0 = Z0 + 1, fz1 = Z1 - 1;
  // the top fills the upper part of the legs' second block (legs and top layered in the corners), so the lantern
  // stands on it in a block of its own
  uint32_t leg = st(S.mPillar2, S.tPlanksOak), top = st(S.mPanel, S.tPlanksOak, orientationFrom(3, 4));
  Layer legTopL[2] = {reg.state(leg).l[0], reg.state(top).l[0]};
  uint32_t legTop = reg.internLayers(legTopL, 2);
  for (int x = cxm - 2; x <= cxm + 1; x++)
    for (int z = czm - 1; z <= czm + 1; z++) put(x, F + 1, z, top);
  for (int x : {cxm - 2, cxm + 1})
    for (int z : {czm - 1, czm + 1}) { put(x, F, z, leg); put(x, F + 1, z, legTop); }
  put(cxm, F + 2, czm, st(S.mLantern, S.tLampWarm));
  uint32_t stool = st(S.mTable, S.tPlanksOak);
  for (int x = cxm - 1; x <= cxm; x++) {
    put(x, F, czm - 2, stool); put(x, F + 1, czm - 2, st(S.mBackPanel, S.tPlanksOak, orientationFrom(2, 4)));
    put(x, F, czm + 2, stool); put(x, F + 1, czm + 2, st(S.mBackPanel, S.tPlanksOak, orientationFrom(2, 5)));
  }
  // bed in the -X -Z corner, upstairs if there is one: along the -X wall, or along the -Z wall when the door is in
  // the -X wall (it would stand in the doorway)
  int bedY = F + (floors > 1 ? H : 0);
  const bool bedAlongX = bedY == F && P.doorSide == 1;
  for (int a = 0; a <= 2; a++)
    for (int l = 0; l <= std::min(5, (bedAlongX ? fx1 : fz1) - 1 - (bedAlongX ? fx0 : fz0)); l++) {
      const int x = bedAlongX ? fx0 + l : fx0 + a, z = bedAlongX ? fz0 + a : fz0 + l;
      put(x, bedY, z, st(full, S.tPlanksDark));
      put(x, bedY + 1, z, l <= 1 ? st(S.mLayer12, S.tWoolWhite) : st(S.mSlab, S.tWoolRed));
    }
  // shelf against the +X wall
  for (int z = fz0; z <= fz0 + 2; z++)
    for (int y = F; y < F + 6; y++) put(fx1, y, z, st(S.mShelf, S.tPlanksOak, orientationFrom(2, 0)));
  // ceiling lights
  for (int s = 0; s < floors; s++) put(cxm, F + s * H + H - 2, czm, lampHang);
  // a fireplace inside the chimney's wall, under it (only with a chimney)
  if (chimney) {
    uint32_t br = st(full, S.tBricks), ember = st(full, S.tEmber);
    int hx = P.ridgeX ? fx1 : cxm + 1, hz = P.ridgeX ? czm + 1 : fz1;
    if (P.ridgeX ? (hz > fz0 + 3 && hz < fz1) : (hx > fx0 + 3 && hx < fx1)) {
      int ax = P.ridgeX ? 0 : 1, az = P.ridgeX ? 1 : 0;
      put(hx, F, hz, ember);
      put(hx - ax, F, hz - az, br); put(hx + ax, F, hz + az, br);
      for (int k = -1; k <= 1; k++) put(hx + ax * k, F + 1, hz + az * k, br);
      for (int y = F + 2; y < F + H - 1; y++) put(hx, y, hz, br);
    }
  }
  // ladders between storeys, leaning on the -X wall at the far end (the foot a quarter of its height out), through a
  // hole in the floor above 3 wide and 4 deep from the wall (room for the player climbing it): up to the upper
  // floor's top, where a step back off it stands on the floor
  for (int s = 0; s + 1 < floors; s++) {
    int yb = F + s * H;
    box(fx0, yb + H - 1, fz1 - 2, fx0 + 3, yb + H - 1, fz1, 0);
    ladderUp(fx0, fz1 - 1, 0, yb, yb + H - 1, ladderLean(H, 0));
  }
}
