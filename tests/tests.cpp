// Unit tests: storage, rotations, content (base mod), contact/bond rules, worldgen determinism,
// falling-sand rules and rigid voxel bodies. Runs headless (no window, no GL).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <random>
#include <unordered_set>
#include "core/jobs.h"
#include "core/util.h"
#include "core/json.h"
#include "world/chunk.h"
#include "world/registry.h"
#include "build/place.h"
#include "arch/slope.h"
#include "arch/sweep.h"
#include "arch/archfit.h"
#include "arch/columnfit.h"
#include "arch/framed.h"
#include "arch/ladderfit.h"
#include "arch/profilefit.h"
#include <map>
#include <tuple>
#include "world/world.h"
#include "world/mixshare.h"
#include "gen/worldgen.h"
#include "mods/mods.h"
#include "sim/sim.h"
#include "game/player.h"
#include "game/placepad.h"
#include "phys/bodies.h"
#include "cmd/cmdblocks.h"
#include "cmd/cmdutil.h"
#include "cmd/docs.h"
#include "cmd/vocab.h"
#include "app/tutorials.h"
#include "app/settings.h"
#include <set>
#include "game/scenes.h"
#include "ui/markdown.h"
#include "game/blast.h"
#include <miniz.h>
#include "audio/audio.h"
#include "phys/support.h"
#include "mesh/mesher.h"
#include "gfx/renderer.h"
#include "gfx/occlusion.h"
#include "gfx/scenetarget.h"
#include "gen/coarse.h"
#include "lod/lodreduce.h"
#include "lod/lodmesh.h"
#include "lod/lod.h"
#include "lodcompare.h"
#include "stb_image.h"
#include "cmd/host.h"
#include "cmd/parser.h"
#include "cmd/lexer.h"
#include "cmd/complete.h"
#include "cmd/highlight.h"
#include "core/utf8.h"
#include "net/crypto.h"
#include "net/netgame.h"
#include "net/nostr.h"
#include "net/portmap.h"
#include "net/signal.h"
#include "net/stun.h"
#include "net/tls.h"
#include "net/transport.h"
#include "net/ws.h"
#include <array>
#include <map>

static int g_pass = 0, g_fail = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) g_pass++;                                                     \
    else { g_fail++; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void testPalette() {
  PalettedStorage ps;
  std::vector<uint32_t> ref(CS3, 0);
  std::mt19937 rng(7);
  for (int n = 0; n < 60000; n++) {
    int i = (int)(rng() % CS3);
    uint32_t v = rng() % (n < 30000 ? 5 : 3000);
    ps.set(i, v);
    ref[(size_t)i] = v;
  }
  bool ok = true;
  for (int i = 0; i < CS3; i++) ok &= ps.get(i) == ref[(size_t)i];
  CHECK(ok);
  std::vector<uint32_t> dec(CS3);
  ps.decode(dec.data());
  CHECK(dec == ref);
  PalettedStorage p2;
  p2.encode(ref.data());
  ok = true;
  for (int i = 0; i < CS3; i++) ok &= p2.get(i) == ref[(size_t)i];
  CHECK(ok);
  p2.fill(9);
  CHECK(p2.uniform() && p2.get(1234) == 9);
}

static void testRotations() {
  // every orientation is a proper rotation: unit axes map to distinct unit axes
  for (int r = 0; r < 24; r++) {
    bool seen[6] = {};
    for (int f = 0; f < 6; f++) {
      int g = rotateFace(r, f);
      CHECK(g >= 0 && g < 6);
      if (g >= 0 && g < 6) seen[g] = true;
      CHECK(rotateDir(r, DIRS[f]) == DIRS[g]);
    }
    int cnt = 0;
    for (bool s : seen) cnt += s;
    CHECK(cnt == 6);
  }
  // orientationFrom puts the model's +Y on the requested face for every up/front pair
  for (int up = 0; up < 6; up++)
    for (int fr = 0; fr < 6; fr++) {
      if ((up >> 1) == (fr >> 1)) continue;
      int r = orientationFrom(up, fr);
      CHECK(r >= 0 && r < 24);
      CHECK(rotateFace(r, 2) == up);
    }
}

static void testJson() {
  Json j = Json::parse("{\"a\": [1, 2.5, \"x\"], \"b\": {\"c\": true}, \"s\": \"q\\\"uote\"}");
  CHECK(j["a"].a.size() == 3);
  CHECK(j["a"].a[1].num(0) == 2.5);
  CHECK(j["a"].a[2].str() == "x");
  CHECK(j["s"].str() == "q\"uote");
}

// The graphics defaults are the best looking ones (11 December 2026). Graphics settings saved before them (defaults
// version 2 or older) give way to them once; everything else in the file is kept, and settings saved since are kept.
static void testSettings(const std::string& tmp) {
  const std::string path = pathJoin(tmp, "settings_test.json");
  const Settings def;
#ifdef __ANDROID__
  CHECK(def.renderDistance == 6);
#else
  CHECK(def.renderDistance == 24);
#endif
  CHECK(def.resAuto && def.lightMode == 1 && def.lightQuality == 3 && def.lightDetailAuto && def.surface == 2);
  CHECK(def.reflections == 2 && def.lod && def.lodKm == 256 && def.lodDetail == 3 && def.lodCards == 2);
  CHECK(def.fov == 50 && !def.showStats);
  auto after = [&](const char* text) {  // (null: the file as it is)
    if (text) CHECK(writeTextFile(path, text));
    Settings s;
    s.load(path);
    return s;
  };
  // saved before these defaults: the graphics are the defaults, the rest is kept
  Settings s = after("{\"defaults\": 2, \"renderDistance2\": 8, \"lightQuality\": 1, \"lodKm\": 4, \"lodDetail2\": 1, "
                     "\"lodCards\": 0, \"reflections\": 1, \"sensitivity\": 1.5}");
  CHECK(s.renderDistance == def.renderDistance && s.lightQuality == 3 && s.lodKm == 256 && s.lodDetail == 3);
  CHECK(s.lodCards == 2 && s.reflections == 2);
  CHECK(s.sensitivity == 1.5f);
  CHECK(after("{\"defaults\": 1, \"renderDistance\": 8}").renderDistance == def.renderDistance);
  // saved since: kept as they are (the distance within 2..32)
  s = after("{\"defaults\": 3, \"renderDistance2\": 8, \"lightQuality\": 1, \"lodKm\": 4, \"lodDetail2\": 1, "
            "\"lodCards\": 0, \"reflections\": 1}");
  CHECK(s.renderDistance == 8 && s.lightQuality == 1 && s.lodKm == 4 && s.lodDetail == 1 && s.lodCards == 0 && s.reflections == 1);
  CHECK(after("{\"defaults\": 3, \"renderDistance2\": 99}").renderDistance == 32);
  Settings w;
  w.renderDistance = 7;
  w.lodKm = 16;
  w.save(path);
  s = after(nullptr);
  CHECK(s.renderDistance == 7 && s.lodKm == 16 && s.lightQuality == 3);
}

struct Content {
  Registry reg;
  ModManager mods;
  bool ok = false;
};

static void testContent(Content& c, const std::string& tmp) {
  g_reg = &c.reg;
  g_mods = &c.mods;
  c.mods.init(pathJoin(tmp, "mods"));
  c.mods.scan();
  std::string errors;
  const double t0 = now();
  c.ok = c.mods.loadAll(c.reg, errors);
  std::printf("  content loaded in %.0f ms (%d models)\n", (now() - t0) * 1000, c.reg.modelCount());
  c.reg.resolveWellKnown();
  if (!errors.empty()) std::printf("mod errors: %s\n", errors.c_str());
  CHECK(c.ok);
  CHECK(c.reg.textureCount() >= 60);
  CHECK(c.reg.modelCount() >= 50);
  Registry& reg = c.reg;
  int stone = reg.textureId("stone"), full = reg.modelFull, slab = reg.modelId("slab"), wedge = reg.modelId("wedge"),
      outer = reg.modelId("wedge_outer"), tuft = reg.modelId("tuft");
  CHECK(stone >= 0 && full >= 0 && slab >= 0 && wedge >= 0 && outer >= 0 && tuft >= 0);
  if (stone < 0 || slab < 0 || wedge < 0 || outer < 0 || tuft < 0) return;
  auto bonded = [&](uint32_t below, uint32_t above) {
    const BlockState& a = reg.state(below);
    const BlockState& b = reg.state(above);
    return a.bonds && b.bonds && (a.contact[2] & b.contact[3]) != 0;
  };
  uint32_t sFull = reg.simple(full, stone), sSlab = reg.simple(slab, stone);
  uint32_t sSlabTop = reg.simple(slab, stone, orientationFrom(3, 4));  // upside down: fills the upper half
  CHECK(bonded(sFull, sFull));
  CHECK(!bonded(sSlab, sFull));     // a bottom slab does not touch the cell above
  CHECK(bonded(sSlabTop, sFull));   // an upper slab does
  CHECK(bonded(sFull, sSlab));      // anything sits on a full block
  CHECK(bonded(reg.simple(wedge, stone), sFull));  // the ridge of a slope carries a block
  CHECK(bonded(reg.simple(outer, stone), sFull));  // so does the apex of an outer corner
  // slopes collide with their real surface (a block resting on the ridge sits on top of the cell)
  CHECK(reg.state(reg.simple(wedge, stone)).colTop == 16);
  CHECK(!(reg.state(reg.simple(tuft, reg.textureId("plant_grass"))).flags & SF_COLLIDE));
  // interning is stable
  CHECK(reg.simple(full, stone) == sFull);

  // collision follows the real model surface: a slope's 1/16 columns reach exactly up to its face
  auto topAt = [&](int model, int rot, float x, float z) {
    float t = -1;
    for (auto& b : reg.model(model).rotCollision[rot])
      if (x > b.a[0] && x < b.b[0] && z > b.a[2] && z < b.b[2]) t = std::max(t, b.b[1]);
    return t;
  };
  bool okW = true, okO = true;
  for (int z = 0; z < 16; z++)
    for (int x = 0; x < 16; x++) {
      okW &= std::fabs(topAt(wedge, 0, x + 0.5f, z + 0.5f) - (16.0f - z)) < 0.02f;                // high at -Z
      okO &= std::fabs(topAt(outer, 0, x + 0.5f, z + 0.5f) - (16.0f - std::max(x, z))) < 0.02f;  // apex at -X-Z
    }
  CHECK(okW);
  CHECK(okO);
  // rotated: the same wedge turned to face +X is high at +X
  int rx = -1;
  for (int r = 0; r < 4; r++)
    if (rotateDir(r, ivec3(0, 0, -1)) == ivec3(1, 0, 0)) rx = r;
  CHECK(rx >= 0);
  if (rx >= 0) CHECK(std::fabs(topAt(wedge, rx, 15.5f, 8) - 16) < 0.02f && std::fabs(topAt(wedge, rx, 0.5f, 8) - 1) < 0.02f);
  CHECK(reg.model(reg.modelId("tuft")).rotCollision[0].empty());

  // light rays hit the exact shape of a cell
  float t;
  int f;
  CHECK(rayCellLight(reg, sSlab, vec3(0, 0, 0), vec3(0.5f, 2, 0.5f), vec3(0, -1, 0), 0, t, f) && std::fabs(t - 1.5f) < 1e-3f && f == 2);
  CHECK(!rayCellLight(reg, sSlab, vec3(0, 0, 0), vec3(-1, 0.75f, 0.5f), vec3(1, 0, 0), 0, t, f));  // over a bottom slab
  uint32_t sWedge = reg.simple(wedge, stone);
  CHECK(rayCellLight(reg, sWedge, vec3(0, 0, 0), vec3(0.5f, 2, 0.9f), vec3(0, -1, 0), 0, t, f) && std::fabs(t - (2 - 0.1f)) < 1e-3f);
  CHECK(!rayCellLight(reg, sWedge, vec3(0, 0, 0), vec3(-1, 0.8f, 0.9f), vec3(1, 0, 0), 0, t, f));  // above the low end
  CHECK(rayCellLight(reg, sWedge, vec3(0, 0, 0), vec3(-1, 0.8f, 0.1f), vec3(1, 0, 0), 0, t, f));   // through the high end
  uint32_t sTuft = reg.simple(tuft, reg.textureId("plant_grass"));
  CHECK(!rayCellLight(reg, sTuft, vec3(0, 0, 0), vec3(0.5f, 2, 0.5f), vec3(0, -1, 0), 0, t, f));  // thin plants let light by
  uint32_t sStair = reg.simple(reg.modelId("stairs"), stone);
  // a ray starting on the lower step going toward the riser is blocked inside its own cell (concave shape)
  CHECK(rayCellLight(reg, sStair, vec3(0, 0, 0), vec3(0.5f, 0.6f, 0.9f), normalize(vec3(0, 0.2f, -1)), 1e-3f, t, f));
}

// Layers turned by any angle, mirrored, sized and moved (the rotation pad); blocks bigger than a voxel come in
// pieces, one per cell they reach; thicker family members; what files and the network carry.
static void testTransforms(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  int stone = reg.textureId("stone"), full = reg.modelFull, slab = reg.modelId("slab"), outer = reg.modelId("wedge_outer");
  CHECK(stone >= 0 && slab >= 0 && outer >= 0);
  if (stone < 0 || slab < 0 || outer < 0) return;
  auto layerOf = [&](int model, const PlacePad& pad) {
    Layer L;
    L.model = (uint16_t)model;
    L.texA = L.texB = (uint16_t)stone;
    if (!pad.identity()) L.xf = reg.internXform(pad.xform());
    return reg.canonical(L);
  };
  // the volume of a whole block: its pieces added up
  auto blockVolume = [&](Layer L, int& cells) {
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    Xform x = reg.xform(L.xf);
    float v = 0;
    cells = 0;
    for (int z = lo.z; z <= hi.z; z++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int xx = lo.x; xx <= hi.x; xx++) {
          Xform p = x;
          p.piece[0] = (int8_t)xx; p.piece[1] = (int8_t)y; p.piece[2] = (int8_t)z;
          Layer P = L;
          P.xf = reg.internXform(p);
          const LayerShape& S = reg.shapeOf(P);
          if (S.empty) continue;
          cells++;
          v += S.volume;
        }
    return v;
  };
  PlacePad pad;
  const ivec3 U(0, 1, 0);
  // untouched: the model's own shape
  {
    Layer L = layerOf(slab, pad);
    const LayerShape& S = reg.shapeOf(L);
    CHECK(L.xf == 0 && !S.empty && S.boxes.size() == 1 && std::fabs(S.volume - 0.5f) < 1e-3f);
  }
  // a quarter turn is just another of the 24 orientations
  {
    pad.turn(U, 90);
    Layer L = layerOf(reg.modelId("stairs"), pad);
    CHECK(L.xf == 0);
    CHECK(rotateDir(L.rot, ivec3(0, 0, 1)) == ivec3(1, 0, 0));
    pad.turn(U, 90); pad.turn(U, 90); pad.turn(U, 90);
    CHECK(pad.turnIsIdentity());
    pad.flip(ivec3(1, 0, 0)); pad.flip(ivec3(1, 0, 0));
    CHECK(pad.turnIsIdentity());
  }
  // 45 degrees: a cube turned about the vertical reaches into the cells beside its own; its volume stays
  {
    pad.resetAll();
    pad.turn(U, 45);
    Layer L = layerOf(full, pad);
    CHECK(L.xf != 0);
    const LayerShape& S = reg.shapeOf(L);
    CHECK(!S.polys.empty() && !S.collision.empty() && !S.cube);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    CHECK(lo == ivec3(-1, 0, -1) && hi == ivec3(1, 0, 1));
    int cells = 0;
    float v = blockVolume(L, cells);
    CHECK(std::fabs(v - 1.0f) < 0.04f);
    CHECK(cells == 5);  // its own cell and the four it pokes into
    // light: just outside each face is open, just inside is solid, and a ray leaving a face is not blocked by it
    {
      uint32_t st = reg.internLayers(&L, 1);
      int bad = 0;
      for (auto& p : S.polys) {
        vec3 cen(0, 0, 0);
        for (int i = 0; i < p.n; i++) cen += p.v[i];
        cen = cen / (16.0f * p.n);
        float t;
        int fc;
        vec3 out = cen + p.normal * 0.05f, in = cen - p.normal * 0.05f;
        if (pointInCellLight(reg, st, vec3(0, 0, 0), out)) bad |= 1;
        if (cen.x > 0.1f && cen.x < 0.9f && cen.z > 0.1f && cen.z < 0.9f && cen.y > 0.1f && cen.y < 0.9f &&
            !pointInCellLight(reg, st, vec3(0, 0, 0), in)) bad |= 2;
        if (rayCellLight(reg, st, vec3(0, 0, 0), out, p.normal, 0, t, fc)) bad |= 4;
        if (bad) { std::printf("poly n=%d normal %.2f %.2f %.2f centre %.2f %.2f %.2f bad %d\n", p.n, p.normal.x, p.normal.y, p.normal.z, cen.x, cen.y, cen.z, bad); break; }
      }
      CHECK(bad == 0);
    }
    // a turn made of many small steps lands on the same transform as one big one
    PlacePad b;
    b.step = 15;
    for (int i = 0; i < 3; i++) b.turn(U, 15);
    CHECK(reg.internXform(b.xform()) == reg.internXform(pad.xform()));
  }
  // twice the size: 8 voxels of stone, standing on the same floor, centred on the cell
  {
    pad.resetAll();
    pad.size = 32;
    Layer L = layerOf(full, pad);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    CHECK(lo == ivec3(-1, 0, -1) && hi == ivec3(1, 1, 1));
    int cells = 0;
    float v = blockVolume(L, cells);
    CHECK(std::fabs(v - 8.0f) < 0.02f);
    CHECK(cells == 18);
    CHECK(reg.shapeOf(L).cover & (1 << 3));  // the bottom of its own cell is covered (it stands on the floor)
  }
  // moved half a voxel up: the upper half pokes into the cell above
  {
    pad.resetAll();
    pad.off[1] = 8;
    Layer L = layerOf(full, pad);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    CHECK(lo == ivec3(0, 0, 0) && hi == ivec3(0, 1, 0));
    CHECK(std::fabs(reg.shapeOf(L).volume - 0.5f) < 1e-3f);
  }
  // mirrored left-right: the outer corner's apex moves from -X to +X
  {
    pad.resetAll();
    pad.flip(ivec3(1, 0, 0));
    Layer L = layerOf(outer, pad);
    CHECK(L.xf != 0);
    const LayerShape& S = reg.shapeOf(L);
    CHECK(!S.occ.empty());
    if (!S.occ.empty()) {
      CHECK(S.solidAt(15, 14, 0));
      CHECK(!S.solidAt(0, 14, 0));
      CHECK(S.solidAt(0, 0, 0));
    }
  }
  // files and the network carry the transform itself (ids are per session)
  {
    GenParams p;
    p.applyPreset(4);
    World w(reg);
    w.init(p, pathJoin(tmp, "xfworld"));
    pad.resetAll();
    pad.turn(U, 30);
    pad.turn(ivec3(1, 0, 0), 15);
    pad.flip(ivec3(0, 1, 0));
    pad.size = 24;
    pad.off[0] = -3;
    Layer L = layerOf(reg.modelId("stairs"), pad);
    uint32_t s = reg.internLayers(&L, 1);
    ByteWriter bw;
    w.writeState(bw, s);
    ByteReader br(bw.buf);
    uint32_t back = w.readState(br);
    CHECK(!br.err && back == s);
    const Xform& x = reg.xform(reg.state(back).l[0].xf);
    CHECK(x.mirror == 1 && x.size == 24 && x.off[0] == -3);
    // the pad itself (saved with the player)
    ByteWriter pw;
    pad.write(pw);
    ByteReader pr(pw.buf);
    PlacePad q;
    q.read(pr);
    CHECK(!pr.err && q.xform() == pad.xform() && q.step == pad.step);
  }
  // the pad is yours: for a block of any base orientation, placed while you face any side, the world sees the base
  // orientation, then the pad's turn, mirror and offset as you made them (block L' = you L you^T block)
  {
    PlacePad p2;
    p2.turn(ivec3(1, 0, 0), 30);
    p2.turn(ivec3(0, 1, 0), 20);
    p2.flip(ivec3(1, 0, 0));
    p2.size = 20;
    p2.off[0] = 3; p2.off[1] = -2; p2.off[2] = 5;
    CHECK(p2.xformIn(orientation(0), orientation(0)) == p2.xform());
    float L[3][3];
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) L[i][j] = p2.R[i][j] * (j == 0 ? -1.0f : 1.0f) * (p2.size / 16.0f);
    auto apply = [](const int M[3][3], vec3 v) {
      return vec3(M[0][0] * v.x + M[0][1] * v.y + M[0][2] * v.z, M[1][0] * v.x + M[1][1] * v.y + M[1][2] * v.z,
                  M[2][0] * v.x + M[2][1] * v.y + M[2][2] * v.z);
    };
    auto applyT = [](const int M[3][3], vec3 v) {
      return vec3(M[0][0] * v.x + M[1][0] * v.y + M[2][0] * v.z, M[0][1] * v.x + M[1][1] * v.y + M[2][1] * v.z,
                  M[0][2] * v.x + M[1][2] * v.y + M[2][2] * v.z);
    };
    auto applyF = [](const float M[3][3], vec3 v) {
      return vec3(M[0][0] * v.x + M[0][1] * v.y + M[0][2] * v.z, M[1][0] * v.x + M[1][1] * v.y + M[1][2] * v.z,
                  M[2][0] * v.x + M[2][1] * v.y + M[2][2] * v.z);
    };
    float worst = 0;
    for (int face : {0, 1, 4, 5}) {
      const Orientation& you = orientation(orientationFrom(2, face));
      for (int rb : {orientationFrom(2, face), orientationFrom(3, face), orientationFrom(face, 2), 0}) {
        const Orientation& blk = orientation(rb);
        Affine A = layerAffine(rb, p2.xformIn(blk, you));
        // the linear part: block L' = you L you^T block
        for (vec3 v : {vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1)}) {
          vec3 want = apply(you.m, applyF(L, applyT(you.m, apply(blk.m, v))));
          vec3 got(A.m[0][0] * v.x + A.m[0][1] * v.y + A.m[0][2] * v.z, A.m[1][0] * v.x + A.m[1][1] * v.y + A.m[1][2] * v.z,
                   A.m[2][0] * v.x + A.m[2][1] * v.y + A.m[2][2] * v.z);
          worst = std::max(worst, length(got - want));
        }
        // the offset moves the block your way: right, up, toward you
        PlacePad only;
        only.size = p2.size;
        Affine As = layerAffine(rb, only.xformIn(blk, you));
        only.off[0] = 3; only.off[1] = -2; only.off[2] = 5;
        Affine Ao = layerAffine(rb, only.xformIn(blk, you));
        vec3 moved = Ao.t - As.t, wantMove = apply(you.m, vec3(3, -2, 5));
        worst = std::max(worst, length(moved - wantMove));
      }
    }
    CHECK(worst < 2e-3f);
  }
  // a turned block bigger than a voxel: each piece's surfaces and its caps (its cut through the sides of its cell)
  // close it, facing out, and its pieces add up to the whole block's volume
  {
    struct Case { const char* model; float vol; };
    const Case cases[] = {{"full", 1.0f}, {"wedge", 0.5f}, {"wedge_outer", 1.0f / 3}, {"spike", 1.0f / 3}, {"stairs", 0.75f}};
    for (const Case& cs : cases) {
      int model = reg.modelId(cs.model);
      CHECK(model >= 0);
      if (model < 0) continue;
      pad.resetAll();
      pad.size = 32;
      pad.turn(U, 45);
      pad.turn(ivec3(1, 0, 0), 30);
      Layer L = layerOf(model, pad);
      ivec3 lo, hi;
      reg.blockCells(L, lo, hi);
      Xform x = reg.xform(L.xf);
      double vol = 0, worstOpen = 0;
      int capped = 0;
      for (int z = lo.z; z <= hi.z; z++)
        for (int y = lo.y; y <= hi.y; y++)
          for (int xx = lo.x; xx <= hi.x; xx++) {
            Xform p = x;
            p.piece[0] = (int8_t)xx; p.piece[1] = (int8_t)y; p.piece[2] = (int8_t)z;
            Layer P = L;
            P.xf = reg.internXform(p);
            const LayerShape& S = reg.shapeOf(P);
            vec3 area(0, 0, 0);
            double v6 = 0;
            auto add = [&](const ModelPoly& q) {
              for (int i = 1; i + 1 < q.n; i++) {  // (oriented by the polygon's normal: corners may run either way)
                vec3 c = cross(q.v[i] - q.v[0], q.v[i + 1] - q.v[0]);
                float sg = dot(c, q.normal) < 0 ? -1.0f : 1.0f;
                area += c * (0.5f * sg);
                v6 += sg * dot(q.v[0], cross(q.v[i], q.v[i + 1]));
              }
            };
            for (const ModelPoly& q : S.polys) add(q);
            for (int f = 0; f < 6; f++) {
              for (const ModelPoly& q : S.caps[f]) add(q);
              capped += !S.caps[f].empty();
            }
            CHECK(S.boxes.empty());  // (turned: no box stays axis aligned)
            worstOpen = std::max(worstOpen, (double)length(area));
            vol += v6 / 6.0 / 4096.0;
          }
      if (worstOpen > 0.05 || std::fabs(vol - 8.0 * cs.vol) > 2e-3)
        std::printf("%s: open %.4f, volume %.4f (want %.4f)\n", cs.model, worstOpen, vol, 8.0 * cs.vol);
      CHECK(worstOpen < 0.05);
      CHECK(std::fabs(vol - 8.0 * cs.vol) < 2e-3);
      CHECK(capped > 0);
    }
    // a plant's sheets enclose nothing: no caps
    pad.resetAll();
    pad.size = 32;
    pad.turn(U, 45);
    Layer L = layerOf(reg.modelId("cross"), pad);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    Xform x = reg.xform(L.xf);
    int caps = 0;
    for (int z = lo.z; z <= hi.z; z++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int xx = lo.x; xx <= hi.x; xx++) {
          Xform p = x;
          p.piece[0] = (int8_t)xx; p.piece[1] = (int8_t)y; p.piece[2] = (int8_t)z;
          Layer P = L;
          P.xf = reg.internXform(p);
          for (int f = 0; f < 6; f++) caps += (int)reg.shapeOf(P).caps[f].size();
        }
    CHECK(caps == 0);
  }
  // the mesher draws a cap only where the next piece of the block is gone
  {
    pad.resetAll();
    pad.size = 32;
    pad.turn(U, 45);
    Layer L = layerOf(full, pad);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    Xform x = reg.xform(L.xf);
    std::vector<uint32_t> cells((size_t)PAD * PAD * PAD, 0);
    const ivec3 at(8, 8, 8);
    for (int z = lo.z; z <= hi.z; z++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int xx = lo.x; xx <= hi.x; xx++) {
          Xform p = x;
          p.piece[0] = (int8_t)xx; p.piece[1] = (int8_t)y; p.piece[2] = (int8_t)z;
          Layer P = L;
          P.xf = reg.internXform(p);
          if (reg.shapeOf(P).empty) continue;
          cells[pidx(at.x + xx, at.y + y, at.z + z)] = reg.internLayers(&P, 1);
        }
    // turned 45 degrees about +Y, the block's own faces point up, down or diagonally: a face pointing along X or Z
    // can only be a cap
    auto capTris = [&]() {
      MeshData md;
      meshChunk(reg, cells.data(), md);
      int n = 0;
      for (size_t i = 0; i + 2 < md.tris.size(); i += 3)
        n += std::abs(md.tris[i].nx) == 127 || std::abs(md.tris[i].nz) == 127;
      return n;
    };
    CHECK(capTris() == 0);  // whole: no caps inside it
    cells[pidx(at.x, at.y, at.z)] = 0;  // one piece broken off
    CHECK(capTris() > 0);
  }
  // where water meets ice or glass only their face is drawn (two see-through faces in one plane make a dark wall);
  // water under ice fills its cell (no lowered top); between two liquids one face is left
  {
    int iceT = reg.textureId("ice"), waterT = reg.textureId("water");
    CHECK(iceT >= 0 && waterT >= 0);
    uint32_t ice = reg.simple(full, iceT), water = reg.simple(full, waterT);
    CHECK(reg.state(water).flags & SF_LIQUID);
    CHECK((reg.state(ice).flags & SF_TRANSLUCENT) && !(reg.state(ice).flags & SF_LIQUID));
    auto faces = [&](uint32_t a, uint32_t b, ivec3 d, int& fa, int& fb, int& topLowered) {
      std::vector<uint32_t> cells((size_t)PAD * PAD * PAD, 0);
      const ivec3 at(8, 8, 8);
      cells[pidx(at.x, at.y, at.z)] = a;
      cells[pidx(at.x + d.x, at.y + d.y, at.z + d.z)] = b;
      MeshData md;
      meshChunk(reg, cells.data(), md);
      int f = d.x > 0 ? 0 : d.x < 0 ? 1 : d.y > 0 ? 2 : d.y < 0 ? 3 : d.z > 0 ? 4 : 5;
      int plane = (at[f >> 1] + ((f & 1) ? 0 : 1)) * 16;
      fa = fb = topLowered = 0;
      for (const QuadInst& q : md.translucent) {
        int face = (int)((q.b >> 20) & 7u);
        int pos[3] = {(int)(q.a & 1023u), (int)((q.a >> 10) & 1023u), (int)((q.a >> 20) & 1023u)};
        topLowered += (q.b >> 29) & 1u;
        if ((face >> 1) != (f >> 1) || pos[f >> 1] != plane) continue;
        if (face == f) fa++;
        else fb++;
      }
    };
    int fa, fb, low;
    faces(water, ice, ivec3(1, 0, 0), fa, fb, low);
    CHECK(fa == 0 && fb == 1);  // the ice's face alone
    faces(water, ice, ivec3(0, 1, 0), fa, fb, low);
    CHECK(fa == 0 && fb == 1 && low == 0);  // under ice: no water surface
    faces(water, 0, ivec3(0, 1, 0), fa, fb, low);
    CHECK(fa == 1 && low == 1);  // open water: its lowered surface
    int glassT = reg.textureId("glass");
    if (glassT >= 0) {
      faces(water, reg.simple(full, glassT), ivec3(0, 0, -1), fa, fb, low);
      CHECK(fa == 0 && fb == 1);
    }
    int lavaT = reg.textureId("lava");
    for (int t = 0; t < (int)reg.textureCount(); t++) {  // any other see-through liquid against water: one face
      if (t == waterT || reg.tex(t).physics != Physics::Liquid || reg.tex(t).alpha != AlphaMode::Translucent || t == lavaT) continue;
      faces(water, reg.simple(full, t), ivec3(0, 0, 1), fa, fb, low);
      CHECK(fa + fb == 1);
      break;
    }
  }
  // thicker family members: two slabs make a full block, a slab on a 4/16 layer makes a 12/16 one
  {
    CHECK(reg.thickerModel(slab, slab) == full);
    int l4 = reg.modelId("layer_4"), l12 = reg.modelId("layer_12");
    CHECK(l4 >= 0 && l12 >= 0 && reg.thickerModel(l4, slab) == l12);
    CHECK(reg.thickerModel(slab, reg.modelId("stairs")) < 0);  // not one family
    int pane = reg.modelId("pane"), wall = reg.modelId("wall");
    CHECK(pane >= 0 && wall >= 0 && reg.thickerModel(wall, wall) == full);
    CHECK(reg.thickerModel(pane, pane) >= 0 && reg.model(reg.thickerModel(pane, pane)).thickness >= 4);
  }
  // connected textures: what the mesher packs into the top bits of a greedy quad's light index (faceConn in
  // mesh/mesher.cpp, gConn in the world shader)
  {
    int barkT = reg.textureId("bark_oak"), stoneT = reg.textureId("stone"), lavaT = reg.textureId("lava"),
        glassT = reg.textureId("glass"), cactusT = reg.textureId("cactus");
    CHECK(barkT >= 0 && stoneT >= 0 && lavaT >= 0 && glassT >= 0 && cactusT >= 0);
    if (barkT < 0 || stoneT < 0 || lavaT < 0 || glassT < 0 || cactusT < 0) return;
    CHECK(reg.tex(barkT).connect == CONNECT_TRUNK && reg.tex(glassT).connect == CONNECT_FRAME &&
          reg.tex(lavaT).connect == CONNECT_SHORE && reg.tex(cactusT).connect == CONNECT_NONE);
    uint32_t bark = reg.simple(full, barkT), stone = reg.simple(full, stoneT), lava = reg.simple(full, lavaT),
             glass = reg.simple(full, glassT);
    std::vector<uint32_t> cells((size_t)PAD * PAD * PAD, 0);
    auto box = [&](ivec3 a, ivec3 b, uint32_t s) {
      for (int z = a.z; z <= b.z; z++)
        for (int y = a.y; y <= b.y; y++)
          for (int x = a.x; x <= b.x; x++) cells[pidx(x, y, z)] = s;
    };
    auto quadsOf = [&](const MeshData& md, int face, std::vector<QuadInst>& out) {
      out.clear();
      for (const auto* l : {&md.opaque, &md.cutout, &md.translucent})
        for (const QuadInst& q : *l)
          if ((int)((q.b >> 20) & 7u) == face) out.push_back(q);
    };
    // the tops of a 3 x 3 square of upright logs: one trunk 3 thick, each quad knowing its place in the square
    box(ivec3(4, 4, 4), ivec3(6, 6, 6), bark);
    MeshData md;
    meshChunk(reg, cells.data(), md);
    std::vector<QuadInst> qs;
    quadsOf(md, 2, qs);
    CHECK(!qs.empty());
    bool ok = !qs.empty();
    for (const QuadInst& q : qs) {
      uint32_t c = q.d >> CONN_SHIFT;
      int qx = (int)(q.a & 1023u) / 16, qz = (int)((q.a >> 20) & 1023u) / 16;
      ok = ok && ((c >> 9) & 3u) == CONNECT_TRUNK && ((c >> 6) & 7u) == 2u && (int)(c & 7u) == qx - 4 && (int)((c >> 3) & 7u) == qz - 4;
      ok = ok && (q.d & ((1u << CONN_SHIFT) - 1)) < md.faces.size();
    }
    CHECK(ok);
    quadsOf(md, 0, qs);  // their sides: bark, on its own
    for (const QuadInst& q : qs) CHECK((q.d >> CONN_SHIFT) == 0);
    // 2 x 3 is no square: separate logs; nor is a square with one more log beside it
    std::fill(cells.begin(), cells.end(), 0u);
    box(ivec3(4, 4, 4), ivec3(5, 4, 6), bark);
    meshChunk(reg, cells.data(), md);
    quadsOf(md, 2, qs);
    for (const QuadInst& q : qs) CHECK((q.d >> CONN_SHIFT) == 0);
    std::fill(cells.begin(), cells.end(), 0u);
    box(ivec3(4, 4, 4), ivec3(5, 4, 5), bark);
    cells[pidx(6, 4, 4)] = bark;
    meshChunk(reg, cells.data(), md);
    quadsOf(md, 2, qs);
    for (const QuadInst& q : qs) CHECK((q.d >> CONN_SHIFT) == 0);
    // a 4 x 4 square across the chunk's edge: the cells past the snapshot's border come from `beyond`, and both
    // halves agree where the square's corner is
    std::fill(cells.begin(), cells.end(), 0u);
    box(ivec3(CS - 2, 4, 4), ivec3(CS, 4, 7), bark);  // (x = CS is the border's)
    auto beyond = [&](int x, int y, int z) { return (x == CS + 1 && y == 4 && z >= 4 && z <= 7) ? bark : 0u; };
    meshChunk(reg, cells.data(), md, beyond);
    quadsOf(md, 2, qs);
    ok = !qs.empty();
    for (const QuadInst& q : qs) {
      uint32_t c = q.d >> CONN_SHIFT;
      int qx = (int)(q.a & 1023u) / 16;
      ok = ok && ((c >> 6) & 7u) == 3u && (int)(c & 7u) == qx - (CS - 2);
    }
    CHECK(ok);
    meshChunk(reg, cells.data(), md);  // without: the square seems to go on, so none
    quadsOf(md, 2, qs);
    for (const QuadInst& q : qs) CHECK((q.d >> CONN_SHIFT) == 0);
    // a lava pool in stone: its surface knows the shore; a pane of glass knows the glass beside it
    std::fill(cells.begin(), cells.end(), 0u);
    box(ivec3(3, 4, 3), ivec3(7, 4, 7), stone);
    box(ivec3(4, 4, 4), ivec3(6, 4, 6), lava);
    meshChunk(reg, cells.data(), md);
    quadsOf(md, 2, qs);
    int shore = 0;
    for (const QuadInst& q : qs)
      if ((reg.material(q.c & 0xffffffu).texA == lavaT) && ((q.d >> CONN_SHIFT) >> 9 & 3u) == CONNECT_SHORE) shore++;
    CHECK(shore > 0);
    std::fill(cells.begin(), cells.end(), 0u);
    box(ivec3(4, 4, 4), ivec3(6, 4, 4), glass);
    meshChunk(reg, cells.data(), md);
    quadsOf(md, 4, qs);
    uint32_t sides = 0;
    for (const QuadInst& q : qs) {
      uint32_t c = q.d >> CONN_SHIFT;
      CHECK(((c >> 9) & 3u) == CONNECT_FRAME);
      sides |= c & 3u;
    }
    CHECK(qs.size() >= 2 && sides == 3u);  // joined to the left and to the right
  }
}

// Stage 1: blocks bigger than a voxel. Real-size models (cells = {w, h, d}) keep their size as a block turn; the
// layer budget says what fits in a cell.
static void testBigBlocks(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  const int chair = reg.modelId("dining_chair"), bed = reg.modelId("single_bed"), table = reg.modelId("dining_table");
  const int oak = reg.textureId("planks_oak"), stone = reg.textureId("stone");
  CHECK(chair >= 0 && bed >= 0 && table >= 0 && oak >= 0 && stone >= 0);
  if (chair < 0 || bed < 0 || table < 0 || oak < 0 || stone < 0) return;
  CHECK(reg.model(chair).natural == 48 && reg.model(bed).natural == 96 && reg.model(table).natural == 64);
  CHECK(reg.model(reg.modelFull).natural == 16 && reg.withNatural(reg.modelFull, Xform()).identity());
  auto pieces = [&](int model, const Xform& x) {
    Layer l;
    l.model = (uint16_t)model;
    l.texA = l.texB = (uint16_t)oak;
    return blockPieces(reg, &l, 1, reg.withNatural(model, x), ivec3(0, 0, 0));
  };
  auto bounds = [&](const std::vector<BuildPiece>& ps, ivec3& lo, ivec3& hi) {
    lo = ivec3(99, 99, 99), hi = ivec3(-99, -99, -99);
    for (auto& p : ps)
      if (p.n)
        for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], p.cell[a]); hi[a] = std::max(hi[a], p.cell[a]); }
  };
  // the chair: 1.5 x 3 x 1.5, two cells across from the one it is placed in, three high; its pieces hold exactly the
  // model's real volume (3,428 of 4,096 sixteenths cubed: no box of it overlaps another)
  {
    auto ps = pieces(chair, Xform());
    ivec3 lo, hi;
    bounds(ps, lo, hi);
    CHECK(lo == ivec3(0, 0, 0) && hi == ivec3(1, 2, 1));
    CHECK(!ps.empty() && ps[0].cell == ivec3(0, 0, 0) && ps[0].n == 1);
    float v = 0;
    int collide = 0;
    for (auto& p : ps)
      for (int i = 0; i < p.n; i++) {
        const LayerShape& S = reg.shapeOf(p.l[i]);
        v += S.volume;
        collide += !S.collision.empty();
      }
    CHECK(std::fabs(v * 4096 - 3428) < 0.5f);
    CHECK(collide == (int)ps.size());  // (every piece holds some of it, and collides)
    // the seat's top: 24/16 up, solid across the two cells
    std::vector<AABB> boxes;
    float top = 0;
    for (auto& p : ps) {
      boxes.clear();
      cellCollision(reg, reg.internLayers(p.l, p.n), p.cell.f(), boxes);
      for (auto& b : boxes)
        if (b.mn.y < 1.4f && b.mx.x - b.mn.x > 0.5f) top = std::max(top, b.mx.y);
    }
    CHECK(std::fabs(top - 1.5f) < 1e-3f);
  }
  // the bed: 3 x 1.5 x 6, three cells across about its own, two high, six long (even: from 2 behind to 3 ahead)
  {
    auto ps = pieces(bed, Xform());
    ivec3 lo, hi;
    bounds(ps, lo, hi);
    CHECK(lo == ivec3(-1, 0, -2) && hi == ivec3(1, 1, 3));
  }
  // the pad still sizes it: twice the chair is 3 across, an odd number of cells, so it stays centred
  {
    Xform x;
    x.size = 32;
    Xform n = reg.withNatural(chair, x);
    CHECK(n.size == 96 && n.off[0] == 0 && n.off[2] == 0);
    auto ps = pieces(chair, x);
    ivec3 lo, hi;
    bounds(ps, lo, hi);
    CHECK(lo == ivec3(-1, 0, -1) && hi == ivec3(1, 5, 1));
    Xform big;
    big.setSz(64);  // (four times the bed: past 16 voxels, the size's high bits go beside the mirror)
    const int want4 = reg.model(bed).natural * 4;
    CHECK(want4 > 255 && reg.withNatural(bed, big).sz() == want4 && !reg.withNatural(bed, big).mir());
    big.setSz(1024);  // (64 times the bed is beyond the largest block: it stops at MAX_XFORM_SIZE)
    CHECK(reg.withNatural(bed, big).sz() == MAX_XFORM_SIZE);
    Xform mx;
    mx.setMir(true);
    mx.setSz(1000);
    CHECK(mx.mir() && mx.sz() == 1000);
    mx.setMir(false);
    mx.setSz(17);
    CHECK(!mx.mir() && mx.sz() == 17 && mx.mirror == 0);
  }
  // a turned table: a quarter turn about y makes 2.5 x 2.5 x 4 (the turn stays a turn, the size stays)
  {
    Layer l;
    l.model = (uint16_t)table;
    l.texA = l.texB = (uint16_t)oak;
    l.rot = (uint8_t)orientationFrom(2, 5);  // (standing on the ground, facing the other way round)
    ivec3 lo, hi;
    Layer p = l;
    p.xf = reg.internXform(reg.withNatural(table, Xform()));
    reg.blockCells(p, lo, hi);
    ivec3 d = hi - lo + ivec3(1, 1, 1);
    CHECK(d.y == 3 && ((d.x == 4 && d.z == 3) || (d.x == 3 && d.z == 4)));
  }
  // files carry it (the transform itself, as every turned block's)
  {
    GenParams gp;
    gp.applyPreset(4);
    World w(reg);
    w.init(gp, pathJoin(tmp, "bigworld"));
    auto ps = pieces(bed, Xform());
    bool same = !ps.empty();
    for (auto& p : ps) {
      uint32_t s = reg.internLayers(p.l, p.n);
      ByteWriter bw;
      w.writeState(bw, s);
      ByteReader br(bw.buf);
      same = same && w.readState(br) == s && !br.err;
    }
    CHECK(same);
    // a model made after the world's name table (an arch of a span not made before) goes by its name, and a block
    // over 255/16 voxels (its size's high bits beside the mirror) keeps its size: both read back the same
    const bool fresh = reg.modelId("segmental_arch_23") < 0;
    const int arch = reg.modelOrMake("segmental_arch_23");
    CHECK(arch >= 0 && (!fresh || w.fileModel(arch) == 0xFFFF));
    if (arch >= 0) {
      auto as = pieces(arch, Xform());
      bool sameA = as.size() > 20, big = false;
      for (auto& p : as) {
        if (!p.n) continue;  // (a cell the block's box reaches that holds none of it)
        uint32_t s = reg.internLayers(p.l, p.n);
        big = big || (p.l[0].xf && reg.xform(p.l[0].xf).sz() > 255);
        ByteWriter bw;
        w.writeState(bw, s);
        ByteReader br(bw.buf);
        sameA = sameA && w.readState(br) == s && !br.err;
      }
      CHECK(sameA && big);
    }
  }
  // the layer budget: what fits in a cell
  {
    const int slab = reg.modelId("slab"), tuft = reg.modelId("tuft");
    CHECK(slab >= 0 && tuft >= 0);
    if (slab < 0 || tuft < 0) return;
    Layer full, low, high, sheet;
    full.model = (uint16_t)reg.modelFull;
    full.texA = full.texB = (uint16_t)stone;
    low = full;
    low.model = (uint16_t)slab;
    high = low;
    high.rot = (uint8_t)orientationFrom(3, 4);  // (upside down: the cell's top half)
    uint32_t air = 0, cube = reg.internLayers(&full, 1), half = reg.internLayers(&low, 1);
    CHECK(reg.fits(air, full) && reg.fits(air, low));
    CHECK(!reg.fits(cube, low) && !reg.fits(half, low) && reg.overlaps(full, low));
    CHECK(reg.fits(half, high) && !reg.overlaps(low, high));
    sheet = full;
    sheet.model = (uint16_t)tuft;
    CHECK(reg.fits(cube, sheet));  // (a plant has no inside: it shares with anything)
    // four layers and no more, overlapping or not
    uint32_t s = cube;
    for (int i = 1; i < 4 && s; i++) s = reg.fits(s, sheet) ? reg.withLayer(s, sheet) : 0;
    CHECK(s && reg.state(s).n == 4 && !reg.fits(s, sheet));
    // a big block's pieces against what is in the cells they reach: an upper slab is in the way of the bed's lower
    // pieces (its mattress), not of its upper ones (1.5 high: the lower half of their cells)
    auto ps = pieces(bed, Xform());
    const uint32_t upper = reg.internLayers(&high, 1);
    int clash = 0;
    for (auto& p : ps)
      if (p.n && !reg.fits(upper, p.l[0])) clash += p.cell.y == 0 ? 1 : 100;
    CHECK(clash == 18);  // (the 18 of the lower row, none of the upper)
  }
}

// Sweeps: a cornice chained along a way, each copy turned along it in 1/256 turns, overlapping so no gap shows (a
// 30-voxel raking cornice at 12.5 degrees, and a quarter circle)
static void testSweeps(Content& c) {
  constexpr float kPi = 3.14159265f;
  Registry& reg = c.reg;
  const int cornice = reg.modelId("cornice"), stone = reg.textureId("stone");
  CHECK(cornice >= 0 && stone >= 0);
  if (cornice < 0 || stone < 0) return;
  CHECK(reg.model(cornice).profile && !reg.model(reg.modelFull).profile);
  Layer l;
  l.model = (uint16_t)cornice;
  l.texA = l.texB = (uint16_t)stone;
  // inside the cornice's cross-section (model y, z in 1/16), at least 1.5 from its outline (none in the bed mould
  // and the dentil band behind the dentils: 2 deep)
  const float cross[][2] = {{6.5f, 1.5f}, {6, 2.5f}, {6, 3.5f}, {10, 3}, {11, 7}, {11, 9}, {14, 2}, {14, 9}, {8, 2}};
  // the way's points with no piece's solid there, sampled every 1/32 voxel along it (up: as near up as the way lets)
  auto gaps = [&](const std::vector<vec3>& way, int& nPieces, int& dropped) {
    std::vector<SweepCopy> copies = sweepCopies(way, 16);
    std::vector<BuildPiece> ps = sweepPieces(reg, l, copies);
    int want = 0;
    for (const SweepCopy& cp : copies) {
      Layer b = l;
      for (const BuildPiece& pc : blockPieces(reg, &b, 1, cp.x, cp.cell)) want += pc.n;
    }
    std::map<std::tuple<int, int, int>, const BuildPiece*> at;
    int got = 0;
    for (const BuildPiece& p : ps) {
      at[std::make_tuple(p.cell.x, p.cell.y, p.cell.z)] = &p;
      got += p.n;
    }
    nPieces = got;
    dropped = want - got;
    auto covered = [&](vec3 p) {
      ivec3 cell((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
      auto it = at.find(std::make_tuple(cell.x, cell.y, cell.z));
      if (it == at.end()) return false;
      int b[3];
      for (int a = 0; a < 3; a++) b[a] = std::clamp((int)std::floor((p[a] - cell[a]) * 16), 0, 15);
      const int i = (b[1] * 16 + b[2]) * 16 + b[0];
      for (int k = 0; k < it->second->n; k++) {
        uint64_t occ[64];
        reg.occupancy(it->second->l[k], occ);
        if ((occ[i >> 6] >> (i & 63)) & 1) return true;
      }
      return false;
    };
    int missing = 0;
    for (size_t k = 0; k + 1 < way.size(); k++) {
      const vec3 d = way[k + 1] - way[k];
      const float len = length(d);
      const vec3 f = d * (1.0f / len);
      const vec3 right = normalize(::cross(f, vec3(0, 1, 0))), up = ::cross(right, f);
      for (float t = 0; t < len; t += 1.0f / 32)
        for (auto& q : cross)
          if (!covered(way[k] + f * t + up * ((q[0] - 8) / 16) + right * ((q[1] - 8) / 16))) missing++;
    }
    return missing;
  };
  int n = 0, dropped = 0;
  // the raking cornice: 30 voxels along x, rising at 12.5 degrees
  {
    const float a = 12.5f * kPi / 180;
    std::vector<vec3> way = {vec3(0.5f, 40.5f, 0.5f), vec3(0.5f, 40.5f, 0.5f) + vec3(std::cos(a), std::sin(a), 0) * 30.0f};
    CHECK(gaps(way, n, dropped) == 0);
    CHECK(dropped == 0 && n > 60);
    // its turns: all one, a whole number of 1/256 turns about z (12.5 degrees is 8.89 of them: 9, 12.66 degrees)
    std::vector<SweepCopy> copies = sweepCopies(way, 16);
    CHECK(copies.size() >= 31 && copies.size() <= 40);
    bool same = true, steps = true;
    for (const SweepCopy& cp : copies) {
      same = same && !memcmp(cp.x.q, copies[0].x.q, sizeof cp.x.q);
      const float turn = 2 * std::atan2((float)cp.x.q[2], (float)cp.x.q[3]) / (2 * kPi) * 256;
      steps = steps && std::fabs(turn - 9) < 0.01f && cp.x.q[0] == 0 && cp.x.q[1] == 0;
    }
    CHECK(same && steps);
  }
  // the other way round and level along z: the same, turned; straight and level, its copies end to end (one in each
  // of its 31 cells, so a cornice's dentils repeat evenly)
  {
    std::vector<vec3> way = {vec3(5.5f, 40.5f, 30.5f), vec3(5.5f, 40.5f, 0.5f)};
    CHECK(gaps(way, n, dropped) == 0 && dropped == 0);
    CHECK(n == 31 && sweepCopies(way, 16).size() == 31);
  }
  // a quarter circle of radius 6 (a polyline of 24 sides), level: copies come closer together on the bend
  {
    std::vector<vec3> way;
    for (int k = 0; k <= 24; k++) {
      const float t = k * (kPi / 2) / 24;
      way.push_back(vec3(0.5f + 6 * std::cos(t), 40.5f, 0.5f + 6 * std::sin(t)));
    }
    CHECK(gaps(way, n, dropped) == 0 && dropped == 0);
  }
  // two of them sized up and down
  for (int size : {8, 40}) {
    std::vector<SweepCopy> copies = sweepCopies({vec3(0.5f, 40.5f, 0.5f), vec3(12.5f, 43.5f, 0.5f)}, size);
    bool ok = !copies.empty();
    for (const SweepCopy& cp : copies) ok = ok && cp.x.size == size;
    CHECK(ok);
  }
}

// The self-building arches (data/base/arches.lua, arch/archfit.h). Each kind's arch, at every span, has its real
// shape: the intrados where the kind's geometry puts it (a Roman arch rises half its span, an equilateral Gothic arch
// 0.866 of it, a segmental arch a quarter, the Cordoba horseshoe 0.707 with its opening 1.06 of the span at the
// centre's height, the multifoil its crown lobe), and the parts a real one has are where they belong (the keystone
// over the extrados, the archivolt's two fasciae, the Gothic orders, hood mould and label stops, the alternating
// voussoirs and the alfiz, the frame, the impost over a jamb), standing out of the wall or set back as they should.
// Then builders laid as a ∩ build the arch over the opening, the legs becoming jambs with an impost under the
// springing; a builder in the middle makes it two arches sharing a pier.
static int archOdd(float x, int lo) {
  int n = std::max(lo, (int)std::floor(x + 0.5f));
  return n % 2 ? n : n + 1;
}
static void testArches(Content& c) {
  constexpr float kPi = 3.14159265f;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  const char* kinds[] = {"roman", "gothic", "segmental", "arabian", "indian"};
  size_t most = 0, total = 0;
  std::string mostName;
  auto polar = [](float cx, float cy, float r, float deg, float& x, float& y) {
    x = cx + r * std::cos(deg * kPi / 180);
    y = cy + r * std::sin(deg * kPi / 180);
  };
  for (const char* kc : kinds) {
    const std::string kind = kc;
    const int b = reg.modelId(kind + "_arch");
    CHECK(b >= 0 && reg.model(b).archPart == (uint8_t)ArchPart::Builder && reg.model(b).archKind == kind && !reg.model(b).hidden);
    CHECK(reg.modelId(kind + "_arch_jamb") >= 0 && reg.modelId(kind + "_arch_jamb2") >= 0 && reg.modelId(kind + "_arch_half") >= 0);
    CHECK((reg.modelId(kind + "_arch_impost") >= 0) == (kind == "roman" || kind == "arabian"));
    // spans are made when first needed, any that stays within the largest block
    CHECK(reg.modelOrMake(kind + "_arch_70") < 0 && reg.modelOrMake(kind + "_arch_x") < 0);
    {
      const int w = reg.modelOrMake(kind + "_arch_30");
      CHECK(w >= 0 && reg.model(w).generated && reg.model(w).hidden && std::lround(reg.model(w).cells[0]) == 31 &&
            reg.model(w).natural > 255 && reg.modelId(kind + "_arch_30_end") >= 0 && reg.modelOrMake(kind + "_arch_30") == w);
    }
    for (int n = 1; n <= 12; n++) {
      const int id = reg.modelOrMake(kind + "_arch_" + std::to_string(n));
      CHECK(id >= 0);
      if (id < 0) continue;
      const ModelDef& m = reg.model(id);
      CHECK(m.archPart == (uint8_t)ArchPart::Built && m.archKind == kind && m.archSpan == n && m.hidden &&
            std::lround(m.cells[0]) == n + 1 && m.cells[2] == 1);
      const int eid = reg.modelId(m.name + "_end");
      CHECK(eid >= 0);
      if (eid < 0) continue;
      const ModelDef& me = reg.model(eid);
      CHECK(me.archPart == (uint8_t)ArchPart::End && me.archSpan == n && me.cells[0] == 1 && me.cells[1] == m.cells[1]);
      total += m.polys.size() + me.polys.size();
      if (m.polys.size() > most) most = m.polys.size(), mostName = m.name;
      // the drawing's own frame: 1/16 voxel, the opening from x = 0 to S on the springing line y = 0, z through the
      // wall (its faces at 0 and 16); the arch half a leg (8) past the opening each side, H high, its end the next
      // half of the leg (to -16)
      const float S = 16.0f * n, W = m.cells[0], s = 16.0f / m.natural, d = std::max(5.0f, S / 12), H = 16 * m.cells[1];
      const float se = 16.0f / me.natural;
      auto in = [&](float x, float y, float z) {
        if (x < -8) return pointInModel(me, vec3(8 + (x + 8) * se, y * se, 8 + (z - 8) * se));
        return pointInModel(m, vec3(8 + (x + 8 - 8 * W) * s, y * s, 8 + (z - 8) * s));
      };
      std::vector<std::string> bad;
      auto note = [&](bool ok, const char* what, float x, float y) {
        if (!ok) bad.push_back(std::string(what) + " at " + std::to_string(x) + "," + std::to_string(y));
      };
      // the intrados: open just under it, solid just over it (at the wall's middle, where every part is)
      auto edge = [&](float x, float y) { note(!in(x, y - 0.5f, 8) && in(x, y + 0.5f, 8), "intrados", x, y); };
      // a part standing out to the wall's face (k = 0), or set back from it (solid at the middle only)
      auto face = [&](float x, float y, bool out, const char* what) {
        note(in(x, y, 0.25f) == out && in(x, y, 15.75f) == out && in(x, y, 8), what, x, y);
      };
      // the springing: open beside it, solid over the leg's half
      note(!in(1, 0.25f, 8) && !in(S - 1, 0.25f, 8) && in(-1, 0.25f, 8) && in(S + 1, 0.25f, 8), "springing", 0, 0);
      if (kind == "roman") {
        const float r = S / 2;
        for (float t : {0.1f, 0.25f, 0.5f, 0.75f, 0.9f}) edge(t * S, std::sqrt(r * r - (t * S - r) * (t * S - r)));
        const int N = archOdd(kPi * (r + d / 2) / (0.75f * d), 5);
        float x, y;
        face(r, r + 1.1f * d, true, "keystone");  // (it rises a quarter of the ring's depth over the extrados)
        polar(r, 0, r + 0.2f * d, 180 - 90.0f / (N + 0.5f), x, y);
        face(x, y, false, "inner fascia");
        polar(r, 0, r + 0.75f * d, 180 - 90.0f / (N + 0.5f), x, y);
        face(x, y, true, "outer fascia");
        face(-4, H - 1, false, "wall");
      } else if (kind == "gothic") {
        for (float t : {0.1f, 0.25f, 0.4f}) {
          const float y = std::sqrt(S * S - (t * S - S) * (t * S - S));
          edge(t * S, y);
          edge(S - t * S, y);
        }
        edge(S / 2, std::sqrt(0.75f) * S);  // (the apex: 0.866 of the span)
        const int M = std::max(3, (int)std::floor((S + d / 2) * kPi / 3 / (0.75f * d) + 0.5f));
        float x, y;
        polar(S, 0, S + 0.25f * d, 180 - 30.0f / M, x, y);  // the inner order, set back furthest
        note(!in(x, y, 2.0f) && in(x, y, 2.5f), "inner order", x, y);
        polar(S, 0, S + 0.75f * d, 180 - 30.0f / M, x, y);  // the outer order
        note(!in(x, y, 1.2f) && in(x, y, 1.7f), "outer order", x, y);
        const float w = std::max(2.0f, 0.3f * d + 0.5f), ye = std::sqrt((S + d) * (S + d) - S * S / 4);
        face(S / 2, ye + w / 2, true, "hood mould");
        if (d + 0.5f < 16) face(-d - 0.5f, 0.5f, true, "label stop");
        face(-4, H - 1, false, "wall");
      } else if (kind == "segmental") {
        const float h = S / 4, R = (S * S / 4 + h * h) / (2 * h), cy = h - R;
        for (float t : {0.1f, 0.25f, 0.5f, 0.75f, 0.9f})
          edge(t * S, cy + std::sqrt(R * R - (t * S - S / 2) * (t * S - S / 2)));
        CHECK(std::fabs(h - S / 4) < 1e-4f);
        face(S / 2, h + 1.1f * d, true, "keystone");
        const float phi = std::asin(S / 2 / R) * 180 / kPi;
        const int N = archOdd((R + d / 2) * (2 * phi * kPi / 180) / (0.75f * d), 5);
        float x, y;
        polar(S / 2, cy, R + 0.5f * d, 90 + phi - phi / (N + 0.5f), x, y);
        face(x, y, true, "voussoir");
        face(-4, H - 1, false, "wall");
      } else if (kind == "arabian") {
        const float r = S / (4 * std::sqrt(2.0f) / 3), cy = r / 3;
        CHECK(std::fabs(cy + r - 0.70711f * S) < 1e-3f * S && std::fabs(2 * r - 1.06066f * S) < 1e-3f * S);
        for (float t : {0.2f, 0.35f, 0.5f, 0.65f, 0.8f})
          edge(t * S, cy + std::sqrt(r * r - (t * S - S / 2) * (t * S - S / 2)));
        // the horseshoe: wider at the centre's height than at the springing
        note(!in(S / 2 - r + 0.5f, cy, 8) && !in(S / 2 + r - 0.5f, cy, 8), "horseshoe open", S / 2 - r, cy);
        note(in(S / 2 - r - 0.5f, cy, 8), "horseshoe ring", S / 2 - r, cy);
        // the voussoirs by turns flush and set back, their joints from the middle of the impost line
        const float a0 = 180 + std::asin(1.0f / 3) * 180 / kPi;
        const int N = archOdd((r + d / 2) * ((2 * a0 - 180) * kPi / 180) / (0.75f * d), 7);
        for (int i = 1; i <= 2; i++) {
          float px, py;
          polar(S / 2, cy, r, a0 - (2 * a0 - 180) * (i - 0.5f) / N, px, py);
          const float l = std::sqrt((px - S / 2) * (px - S / 2) + py * py);
          const float x = px + (px - S / 2) / l * 0.35f * d, y = py + py / l * 0.35f * d;
          if (x > -16) face(x, y, i == 1, i == 1 ? "voussoir 1" : "voussoir 2");
        }
        const float re = r + d, yt = cy + d / 2 + re, w = std::max(1.5f, 0.3f * d), xl = S / 2 - re;
        face(S / 2, yt + w / 2, true, "alfiz top");
        if (xl - w > -16) face(xl - w / 2, yt / 2, true, "alfiz side");
        face(std::max(xl, -16.0f) + 0.6f, yt - 0.6f, false, "spandrel");
      } else {  // indian
        const float rho = 2 * S / 3, ay = std::sqrt(rho * rho - (rho - S / 2) * (rho - S / 2));
        const float aL = std::atan2(ay, S / 2 - rho), side = rho * (kPi - aL), foil = 2 * side / 9;
        const float crown = rho * std::sin(4 * foil / rho) + 0.35f * foil;  // (the crown lobe over its chord)
        edge(S / 2, crown);
        const float de = d + 0.35f * foil, w = std::max(1.5f, 0.25f * d);
        const float ye = std::sqrt((rho + de) * (rho + de) - (rho - S / 2) * (rho - S / 2));
        note(!in(S / 2, crown + 0.3f * d, 0.25f) && in(S / 2, crown + 0.3f * d, 8), "ring set back", S / 2, crown);
        face(S / 2, ye + w / 2, true, "frame top");
        if (-de - w > -16) face(-de - w / 2, ye / 2, true, "frame side");
        face(std::max(-de, -16.0f) + 0.6f, ye - 0.6f, false, "spandrel");
        // the cusps: where two lobes meet, the soffit comes down to the pointed curve under them
        for (int f = 1; f <= 3; f++) {
          const float a = kPi - f * foil / rho;
          const float x = rho + rho * std::cos(a), y = rho * std::sin(a);
          note(in(x + 0.4f * std::cos(a), y + 0.4f * std::sin(a), 8) && !in(x - 0.6f * std::cos(a), y - 0.6f * std::sin(a), 8),
               "cusp", x, y);
        }
      }
      if (!bad.empty()) {
        std::printf("  %s:", m.name.c_str());
        for (auto& e : bad) std::printf(" [%s]", e.c_str());
        std::printf("\n");
      }
      CHECK(bad.empty());
    }
  }
  size_t bytes = 0, boxBytes = 0;  // (what the arches' models keep in memory)
  for (int i = 0; i < reg.modelCount(); i++) {
    const ModelDef& m = reg.model(i);
    if (!m.archPart) continue;
    bytes += m.polys.capacity() * sizeof(ModelPoly);
    boxBytes += (m.solid.capacity() + m.collision.capacity() + m.boxes.capacity()) * sizeof(ModelBox);
    for (auto& rc : m.rotCollision) boxBytes += rc.capacity() * sizeof(ModelBox);
  }
  std::printf("  arches: %zu polygons in all, the most %zu (%s); %.1f MB of polygons, %.1f MB of boxes\n", total, most,
              mostName.c_str(), bytes / 1048576.0, boxBytes / 1048576.0);
  CHECK(most < (size_t)MAX_MODEL_POLYS);
  // the impost: the jamb's face toward the opening set back, the impost over it standing out to it
  {
    const int im = reg.modelId("roman_arch_impost");
    CHECK(im >= 0);
    if (im >= 0) {
      const ModelDef& m = reg.model(im);
      CHECK(!pointInModel(m, vec3(15.5f, 6, 8)) && pointInModel(m, vec3(14.5f, 6, 8)) && pointInModel(m, vec3(15.5f, 14, 8)));
      CHECK(!pointInModel(m, vec3(8, 6, 0.25f)) && pointInModel(m, vec3(8, 14, 0.25f)));
    }
  }

  // building them: builders laid in a wall along x (then along z), each placed as the game does it
  for (int axis : {0, 2}) {
    std::map<std::tuple<int, int, int>, uint32_t> world;
    auto get = [&](ivec3 p) {
      auto it = world.find({p.x, p.y, p.z});
      return it == world.end() ? 0u : it->second;
    };
    auto at = [&](int u, int y) { return axis == 0 ? ivec3(u, y, 0) : ivec3(0, y, u); };
    auto pt = [&](float u, float y) { return axis == 0 ? vec3(u, y, 0.5f) : vec3(0.5f, y, u); };
    auto solid = [&](float u, float y) {
      vec3 p = pt(u, y);
      ivec3 cl((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
      return pointInCellLight(reg, get(cl), cl.f(), p);
    };
    const ivec3 dir = axis == 0 ? ivec3(1, 0, 0) : ivec3(0, 0, 1);
    int rot = -1;
    for (int r = 0; r < 24 && rot < 0; r++)
      if (rotateDir(r, ivec3(1, 0, 0)) == dir && rotateDir(r, ivec3(0, 1, 0)) == ivec3(0, 1, 0)) rot = r;
    Layer bl;
    bl.model = (uint16_t)std::max(0, reg.modelId("roman_arch"));
    bl.texA = bl.texB = (uint16_t)stone;
    bl.rot = (uint8_t)rot;
    const uint32_t builder = reg.internLayers(&bl, 1);
    std::string why;
    int built = 0;
    auto place = [&](int u, int y) {
      world[{at(u, y).x, at(u, y).y, at(u, y).z}] = builder;
      auto ch = archBuild(reg, get, at(u, y), &why);
      for (auto& e : ch) world[{e.first.x, e.first.y, e.first.z}] = e.second;
      built += !ch.empty();
    };
    auto part = [&](int u, int y, ArchPart p, int sides) {  // the cell holds that part
      const BlockState& st = reg.state(get(at(u, y)));
      for (int i = 0; i < st.n; i++) {
        const ModelDef& m = reg.model(st.l[i].model);
        if (m.archPart == (uint8_t)p && (!sides || m.archSides == sides)) return true;
      }
      return false;
    };
    auto builtOf = [&](int u, int y, const std::string& name) {  // the cell holds a piece of that arch
      const BlockState& st = reg.state(get(at(u, y)));
      for (int i = 0; i < st.n; i++)
        if (reg.model(st.l[i].model).name == name && st.l[i].xf) return true;
      return false;
    };
    // a lone builder stays one; so do the legs and a top row not yet reaching the second leg
    place(0, 0);
    CHECK(built == 0 && get(at(0, 0)) == builder);
    for (int y = 1; y <= 4; y++) place(0, y);
    for (int y = 0; y <= 4; y++) place(6, y);
    for (int u = 0; u <= 5; u++) place(u, 5);
    CHECK(built == 0);
    // ... the last one builds the arch over the five between (S = 80: rise 40, four rows: 2 to 5)
    place(6, 5);
    CHECK(built == 1 && why.empty());
    bool tops = true, noBuilders = true;
    for (int u = 0; u <= 6; u++) tops = tops && builtOf(u, 5, "roman_arch_5");
    for (auto& e : world) {
      const BlockState& st = reg.state(e.second);
      for (int i = 0; i < st.n; i++) noBuilders = noBuilders && reg.model(st.l[i].model).archPart != (uint8_t)ArchPart::Builder;
    }
    CHECK(tops && noBuilders);
    CHECK(builtOf(0, 2, "roman_arch_5") && builtOf(6, 2, "roman_arch_5") && !builtOf(0, 1, "roman_arch_5"));
    CHECK(part(0, 1, ArchPart::Impost, 1) && part(6, 1, ArchPart::Impost, 1) && part(0, 0, ArchPart::Jamb, 1) &&
          part(6, 0, ArchPart::Jamb, 1));
    CHECK(builtOf(0, 3, "roman_arch_5_end") && builtOf(6, 3, "roman_arch_5_end") && !part(0, 3, ArchPart::Half, 0));
    bool open = true;
    for (int u = 1; u <= 5; u++)
      for (int y = 0; y <= 1; y++) open = open && get(at(u, y)) == 0;
    CHECK(open);
    // its shape where it was built: the opening from u = 1 to 6, the springing at y = 2, the crown at 4.5
    CHECK(!solid(3.5f, 4.4f) && solid(3.5f, 4.6f));
    CHECK(!solid(1.06f, 2.1f) && solid(0.94f, 2.1f) && solid(0.25f, 2.1f) && !solid(5.94f, 2.1f) && solid(6.06f, 2.1f) &&
          solid(6.75f, 2.1f));
    const float r = 2.5f, y1 = 2 + std::sqrt(r * r - 1.0f);  // (1 from the opening's middle)
    CHECK(!solid(2.5f, y1 - 0.08f) && solid(2.5f, y1 + 0.08f) && !solid(4.5f, y1 - 0.08f) && solid(4.5f, y1 + 0.08f));
    // the impost stands out over the jamb into the opening's side
    CHECK(solid(0.98f, 1.9f) && !solid(0.98f, 1.3f) && solid(6.02f, 1.9f) && !solid(6.02f, 1.3f));
    // where a builder may go: into the room the arch took (to add a leg), not its top row or piers
    CHECK(archMayReplace(reg, get(at(3, 4)), builder) && !archMayReplace(reg, get(at(3, 5)), builder) &&
          !archMayReplace(reg, get(at(0, 3)), builder) && !archMayReplace(reg, get(at(0, 1)), builder));
    // a leg in the middle: two arches of 2 (rise 1: one row up from 4), the middle pier theirs both
    place(3, 4);
    CHECK(built == 2);
    CHECK(builtOf(1, 5, "roman_arch_2") && builtOf(2, 5, "roman_arch_2") && builtOf(4, 5, "roman_arch_2") &&
          builtOf(5, 5, "roman_arch_2") && !builtOf(3, 5, "roman_arch_5"));
    CHECK(get(at(3, 3)) == 0 && get(at(2, 3)) == 0 && get(at(1, 2)) == 0);
    CHECK(!solid(2.0f, 4.9f) && solid(2.0f, 5.1f) && !solid(5.0f, 4.9f) && solid(5.0f, 5.1f) && solid(3.5f, 4.5f));
    CHECK(part(0, 3, ArchPart::Impost, 1) && part(0, 2, ArchPart::Jamb, 1) && builtOf(0, 4, "roman_arch_2_end") &&
          !builtOf(0, 2, "roman_arch_5_end"));
    // ... carried down to the ground: two-sided jambs, a two-sided impost under the springing
    for (int y = 3; y >= 0; y--) place(3, y);
    CHECK(built == 6);
    CHECK(part(3, 3, ArchPart::Impost, 2) && part(3, 2, ArchPart::Jamb, 2) && part(3, 0, ArchPart::Jamb, 2));
    CHECK(!part(3, 4, ArchPart::Half, 0) && builtOf(3, 4, "roman_arch_2"));
    // something else in the way stays: a stone in the room of a new arch
    Layer st;
    st.model = (uint16_t)reg.modelFull;
    st.texA = st.texB = (uint16_t)stone;
    const uint32_t stoneBlock = reg.internLayers(&st, 1);
    for (int y = 0; y <= 6; y++) place(10, y);
    world[{at(8, 5).x, at(8, 5).y, at(8, 5).z}] = stoneBlock;
    for (int u = 6; u <= 9; u++) place(u, 6);
    CHECK(built == 7);
    CHECK(get(at(8, 5)) == stoneBlock && builtOf(8, 6, "roman_arch_3") && builtOf(7, 5, "roman_arch_3"));
    // ... and the arch of the lower group sharing that leg (u = 6) stays whole, the new one's piece beside its own
    CHECK(builtOf(4, 5, "roman_arch_2") && builtOf(6, 5, "roman_arch_2") && builtOf(6, 4, "roman_arch_2") &&
          builtOf(6, 5, "roman_arch_3") && builtOf(6, 6, "roman_arch_3") && builtOf(6, 6, "roman_arch_3_end") &&
          !builtOf(6, 5, "roman_arch_3_end") && !builtOf(6, 5, "roman_arch_2_end") && builtOf(6, 4, "roman_arch_2_end"));
    // ... the leg now has an opening each side: two-sided jambs, the impost under the lower springing kept
    CHECK(part(6, 3, ArchPart::Impost, 2) && part(6, 2, ArchPart::Jamb, 2) && part(6, 0, ArchPart::Jamb, 2));
    int most4 = 0;  // (no cell over the layer budget, none holding two parts in one half)
    for (auto& e : world) most4 = std::max(most4, (int)reg.state(e.second).n);
    CHECK(most4 <= 3);
    // an opening of any span: 13 wide (past the twelve made before) builds its arch, made for it then
    why.clear();
    const int before = built;
    for (int u = 20; u <= 34; u++) place(u, 20);
    place(20, 19);
    place(34, 19);
    CHECK(built > before && why.empty() && builtOf(27, 20, "roman_arch_13") && builtOf(34, 19, "roman_arch_13_end"));
    // a top row placed against the side of the block before it: those builders face out of that side (across the
    // wall), and the group's line still decides
    int across = -1;
    const ivec3 cdir = axis == 0 ? ivec3(0, 0, 1) : ivec3(1, 0, 0);
    for (int r = 0; r < 24 && across < 0; r++)
      if (rotateDir(r, ivec3(1, 0, 0)) == cdir && rotateDir(r, ivec3(0, 1, 0)) == ivec3(0, 1, 0)) across = r;
    Layer al = bl;
    al.rot = (uint8_t)across;
    const uint32_t turned = reg.internLayers(&al, 1);
    const int b0 = built;
    for (int y = 40; y <= 42; y++) place(40, y), place(44, y);
    for (int u = 40; u <= 44; u++) {
      world[{at(u, 43).x, at(u, 43).y, at(u, 43).z}] = turned;
      auto ch = archBuild(reg, get, at(u, 43), &why);
      for (auto& e : ch) world[{e.first.x, e.first.y, e.first.z}] = e.second;
      built += !ch.empty();
    }
    CHECK(built == b0 + 1 && builtOf(42, 43, "roman_arch_3") && part(40, 40, ArchPart::Jamb, 1));
  }
}

// The slope fitter: each pitch fitted its own way (layers, wedges, half wedges, turned layers), the roof's top where
// the plane is (measured on its solid, 1/16 voxel at a time), no holes through it, nothing left out, every turned
// layer of a plane turned the same; a gable's two planes meet at the ridge, nothing sticking up there
// Models of any number of polygons: the tree of boxes over them (world/polybvh.h) finds exactly what testing every
// polygon finds, for points (inside or not) and for rays, in the model and in a cell of the world
static void testPolyTrees(Content& c) {
  constexpr float kPi = 3.14159265f;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  // a ball of radius 6 (1/16 voxel) in the cube's middle: 128 round, 64 from pole to pole (triangles at the poles)
  const int SEG = 128, RINGS = 64;
  const vec3 mid(8, 8, 8);
  const float R = 6;
  auto at = [&](int i, int j) {
    const float th = kPi * j / RINGS, ph = 2 * kPi * i / SEG;
    return mid + vec3(R * std::sin(th) * std::cos(ph), R * std::cos(th), R * std::sin(th) * std::sin(ph));
  };
  ModelDef ball;
  ball.name = "test_ball_8192";
  ball.generated = true;
  for (int j = 0; j < RINGS; j++)
    for (int i = 0; i < SEG; i++) {
      const vec3 q[4] = {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)};
      ModelPoly p;
      p.n = 0;
      for (int k = 0; k < 4; k++)
        if (!(j == 0 && k == 1) && !(j == RINGS - 1 && k == 3)) p.v[p.n++] = q[k];
      vec3 n = normalize(cross(p.v[1] - p.v[0], p.v[2] - p.v[0]));
      vec3 cen(0, 0, 0);
      for (int k = 0; k < p.n; k++) cen += p.v[k];
      if (dot(n, cen / (float)p.n - mid) < 0) {
        std::reverse(p.v, p.v + p.n);
        n = -n;
      }
      p.normal = n;
      ball.polys.push_back(p);
    }
  const int id = reg.addModel(ball);
  CHECK(id >= 0);
  if (id < 0) return;
  const ModelDef& m = reg.model(id);
  CHECK(m.polys.size() == (size_t)(SEG * RINGS) && !m.bvh.empty());
  // (the volume counts every 1/16 cell the solid reaches into: a little more than the ball's)
  const float vBall = 4 * kPi / 3 * std::pow(R / 16, 3.0f);
  CHECK(m.volume > vBall && m.volume < 1.4f * vBall);
  uint32_t rng = 12345;
  auto rnd = [&] {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return (float)(rng & 0xffffff) / 16777216.0f;
  };
  // points: the tree and every polygon agree; away from the surface, so does the ball itself
  {
    ModelDef flat = m;
    flat.bvh.clear();
    int same = 0, far = 0, right = 0;
    for (int i = 0; i < 2000; i++) {
      const vec3 p(16 * rnd(), 16 * rnd(), 16 * rnd());
      const bool a = pointInModel(m, p), b = pointInModel(flat, p);
      same += a == b;
      const float r = length(p - mid);
      if (r < 0.98f * R || r > 1.01f * R) far++, right += a == (r < R);
    }
    CHECK(same == 2000 && right == far && far > 1500);
    CHECK(pointInModel(m, mid) && pointInModel(m, mid + vec3(5.5f, 0, 0)) && !pointInModel(m, mid + vec3(6.2f, 0, 0)) &&
          !pointInModel(m, vec3(1, 1, 1)));
  }
  // in a cell: the same with the tree and without it (taken off the cell's shape for the comparison)
  Layer l;
  l.model = (uint16_t)id;
  l.texA = l.texB = (uint16_t)stone;
  const uint32_t s = reg.internLayers(&l, 1);
  const BlockState& st = reg.state(s);
  CHECK(st.n == 1 && st.shp[0] && !st.shp[0]->bvh.empty() && st.shp[0]->polys.size() == (size_t)(SEG * RINGS));
  if (st.n != 1 || !st.shp[0] || st.shp[0]->bvh.empty()) return;
  LayerShape& S = const_cast<LayerShape&>(*st.shp[0]);
  const vec3 base(3, -2, 5);
  struct Hit {
    bool hit = false;
    float t = 0;
    int face = 0;
  };
  std::vector<vec3> os, ds, ps;
  for (int i = 0; i < 2000; i++) {
    os.push_back(base + vec3(3 * rnd() - 1, 3 * rnd() - 1, 3 * rnd() - 1));
    ds.push_back(normalize(base + vec3(0.2f + 0.6f * rnd(), 0.2f + 0.6f * rnd(), 0.2f + 0.6f * rnd()) - os.back()));
    ps.push_back(base + vec3(rnd(), rnd(), rnd()));
  }
  auto cast = [&](std::vector<Hit>& hits, std::vector<char>& ins) {
    hits.assign(os.size(), Hit());
    ins.assign(ps.size(), 0);
    for (size_t i = 0; i < os.size(); i++) hits[i].hit = rayCellLight(reg, s, base, os[i], ds[i], 0, hits[i].t, hits[i].face);
    for (size_t i = 0; i < ps.size(); i++) ins[i] = pointInCellLight(reg, s, base, ps[i]);
  };
  std::vector<Hit> withTree, without;
  std::vector<char> inTree, inAll;
  cast(withTree, inTree);
  PolyBvh kept;
  std::swap(kept, S.bvh);
  cast(without, inAll);
  std::swap(kept, S.bvh);
  int agree = 0, hits = 0, onBall = 0, outside = 0;
  for (size_t i = 0; i < os.size(); i++) {
    const Hit &a = withTree[i], &b = without[i];
    agree += a.hit == b.hit && (!a.hit || (std::fabs(a.t - b.t) < 1e-4f && a.face == b.face));
    hits += a.hit;
    // from outside the ball: where the ray meets the ball (a little further: the polygons lie inside it)
    const vec3 oc = (os[i] - base) * 16.0f - mid;
    const float bq = dot(oc, ds[i]), cq = dot(oc, oc) - R * R, disc = bq * bq - cq;
    if (cq > 0 && disc > 0.5f && a.hit) {
      outside++;
      const float tb = (-bq - std::sqrt(disc)) / 16;
      onBall += a.t >= tb - 1e-3f && a.t < tb + 0.02f;
    }
  }
  CHECK(agree == (int)os.size() && hits > 500 && outside > 300 && onBall == outside);
  int inSame = 0, inAny = 0;
  for (size_t i = 0; i < ps.size(); i++) inSame += inTree[i] == inAll[i], inAny += inTree[i];
  CHECK(inSame == (int)ps.size() && inAny > 50);
  if (agree != (int)os.size() || onBall != outside || inSame != (int)ps.size())
    std::printf("  poly trees: %d of %zu rays agree (%d hits), %d of %d on the ball, %d of %zu points\n", agree, os.size(),
                hits, onBall, outside, inSame, ps.size());
}

// The self-building columns (arch/columnfit.h, data/base/columns.lua): each order's blocks; shafts made for any size
// that fits; columns built as blocks are placed (one, stacked, side by side in a square), each with its order's own
// shaft (its radius, flutes and taper), base and capital; broken in the middle, or whole; the Ionic's capital facing
// the way it was placed after a break
static void testColumns(Content& c) {
  constexpr float kPi = 3.14159265f;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  const char* orders[] = {"tuscan", "doric", "ionic", "corinthian", "composite"};
  for (const char* oc : orders) {
    const std::string o = oc;
    const int b = reg.modelId(o + "_column"), cap = reg.modelId(o + "_capital"), cc = reg.modelId(o + "_column_capital");
    CHECK(b >= 0 && cap >= 0 && cc >= 0);
    if (b < 0 || cap < 0 || cc < 0) continue;
    CHECK(reg.model(b).colPart == (uint8_t)ColPart::Builder && reg.model(b).colOrder == o && !reg.model(b).hidden);
    CHECK(reg.model(cap).colPart == (uint8_t)ColPart::None && !reg.model(cap).hidden);
    CHECK(reg.model(cc).colPart == (uint8_t)ColPart::Capital && reg.model(cc).colOrder == o && reg.model(cc).hidden);
    const int sh = reg.modelOrMake(o + "_column_shaft_1_6");
    CHECK(sh >= 0 && reg.model(sh).generated && reg.model(sh).colPart == (uint8_t)ColPart::Shaft &&
          reg.model(sh).colOrder == o && reg.model(sh).colK == 1 && reg.model(sh).colN == 6);
    CHECK(reg.modelOrMake(o + "_column_shaft_0_6") < 0 && reg.modelOrMake(o + "_column_shaft_1_65") < 0 &&
          reg.modelOrMake(o + "_column_shaft_1_1") < 0);
  }
  // the abacus: the Tuscan's as wide as the column's foot (IV.7.3), the Doric's two modules and a sixth (IV.3.4: 13/24
  // of the thickness from the axis), the cymatium crowning it 0.7 of a 24th further
  auto halfWidth = [&](const std::string& name) {
    float w = 0;
    const int id = reg.modelId(name);
    if (id < 0) return w;
    for (const ModelPoly& p : reg.model(id).polys)
      for (int i = 0; i < p.n; i++) w = std::max(w, std::fabs(p.v[i].x - 8));
    return w;
  };
  const float D = 16 / 1.5f;
  CHECK(std::fabs(halfWidth("tuscan_capital") - D / 2) < 0.05f);
  CHECK(std::fabs(halfWidth("doric_capital") - 13.7f * D / 24) < 0.05f);

  std::map<std::tuple<int, int, int>, uint32_t> world;
  auto get = [&](ivec3 p) {
    auto it = world.find({p.x, p.y, p.z});
    return it == world.end() ? 0u : it->second;
  };
  auto apply = [&](const std::vector<std::pair<ivec3, uint32_t>>& ch) {
    for (auto& e : ch) world[{e.first.x, e.first.y, e.first.z}] = e.second;
  };
  auto builderOf = [&](const std::string& o, int rot) {
    Layer bl;
    bl.model = (uint16_t)std::max(0, reg.modelId(o + "_column"));
    bl.texA = bl.texB = (uint16_t)stone;
    bl.rot = (uint8_t)rot;
    return reg.internLayers(&bl, 1);
  };
  auto place = [&](ivec3 p, uint32_t s) {
    world[{p.x, p.y, p.z}] = s;
    apply(columnBuild(reg, get, p, ColumnChange::Placed));
  };
  auto layerOf = [&](ivec3 p, ColPart part) -> const Layer* {
    const uint32_t s = get(p);
    if (!s) return nullptr;
    const BlockState& st = reg.state(s);
    for (int i = 0; i < st.n; i++)
      if (reg.model(st.l[i].model).colPart == (uint8_t)part) return &st.l[i];
    return nullptr;
  };
  // the shaft alone (its layer of a cell, without the base or the capital beside it)
  std::map<uint32_t, uint32_t> shaftOnly;
  auto inShaft = [&](vec3 p) {
    const ivec3 cl((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
    const uint32_t s = get(cl);
    if (!s) return false;
    auto it = shaftOnly.find(s);
    if (it == shaftOnly.end()) {
      const BlockState& st = reg.state(s);
      Layer keep[MAX_LAYERS];
      int n = 0;
      for (int i = 0; i < st.n; i++)
        if (reg.model(st.l[i].model).colPart == (uint8_t)ColPart::Shaft) keep[n++] = st.l[i];
      it = shaftOnly.emplace(s, n ? reg.internLayers(keep, n) : 0u).first;
    }
    return it->second && pointInCellLight(reg, it->second, cl.f(), p);
  };
  // the shaft's outline at height y round the axis (ax, az): its furthest reach over many directions (its arrises or
  // fillets: the circle the flutes are cut into)
  auto reach = [&](float ax, float az, float y, float most) {
    float best = 0;
    for (int i = 0; i < 240; i++) {
      const float a = 2 * kPi * (i + 0.5f) / 240, cx = std::cos(a), cz = std::sin(a);
      float lo = 0, hi = most;
      for (int k = 0; k < 16; k++) {
        const float r = (lo + hi) / 2;
        (inShaft(vec3(ax + r * cx, y, az + r * cz)) ? lo : hi) = r;
      }
      best = std::max(best, lo);
    }
    return best;
  };

  // one column of each order, six blocks high (2 m: 6.76 Roman feet), built as its blocks are stacked
  for (int oi = 0; oi < 5; oi++) {
    const std::string o = orders[oi];
    const int x = 10 * oi;
    const uint32_t builder = builderOf(o, 0);
    for (int y = 0; y < 6; y++) place(ivec3(x, y, 0), builder);
    const int sh = reg.modelId(o + "_column_shaft_1_6");
    const Layer* ls = layerOf(ivec3(x, 3, 0), ColPart::Shaft);
    CHECK(ls && ls->model == sh && ls->xf);
    CHECK(layerOf(ivec3(x, 0, 0), ColPart::Builder) && layerOf(ivec3(x, 5, 0), ColPart::Capital) &&
          !layerOf(ivec3(x, 4, 0), ColPart::Capital) && !layerOf(ivec3(x, 3, 0), ColPart::Builder));
    const float R = (o == "ionic" ? 16 / 1.375f : 16 / 1.5f) / 32;  // (the foot's radius, in blocks)
    const float ax = x + 0.5f, az = 0.5f;
    // a straight shaft for its lower third: as thick as the column, its flutes (none on the Tuscan)
    const float r0 = reach(ax, az, 1.5f, 1.5f * R);
    CHECK(std::fabs(r0 / R - 1) < 0.02f);
    const float at = o == "doric" ? 0.985f : 0.95f;
    std::vector<char> ring(1440);
    for (size_t i = 0; i < ring.size(); i++) {
      const float a = 2 * kPi * (i + 0.5f) / ring.size();
      ring[i] = inShaft(vec3(ax + at * R * std::cos(a), 1.5f, az + at * R * std::sin(a)));
    }
    int runs = 0, inside = 0;
    for (size_t i = 0; i < ring.size(); i++) {
      runs += ring[i] && !ring[(i + ring.size() - 1) % ring.size()];
      inside += ring[i];
    }
    const int flutes = o == "tuscan" ? 0 : o == "doric" ? 20 : 24;
    CHECK(runs == flutes && (flutes || inside == (int)ring.size()));
    // tapered to its top (5/6 of its foot up to 15 feet, III.3.12; the Tuscan's 3/4, IV.7.2): the narrowest under its
    // capital, where the apophyge turns out to the fillet
    float rt = 1e9f;
    for (float y = 3; y < 6; y += 1.0f / 16) {
      const float r = reach(ax, az, y, 1.2f * R);
      if (r > 0.1f * R) rt = std::min(rt, r);  // (above the shaft's top: the capital, left out here)
    }
    const float taper = o == "tuscan" ? 0.75f : 5.0f / 6;
    CHECK(std::fabs(rt / r0 - taper) < 0.025f);
    // the base: the Tuscan's plinth round (IV.7.3), the others square
    const bool corner = pointInCellLight(reg, get(ivec3(x, 0, 0)), vec3((float)x, 0, 0), vec3(x + 0.03f, 0.03f, 0.03f));
    CHECK(corner == (o != "tuscan"));
    if (std::fabs(r0 / R - 1) >= 0.02f || runs != flutes || std::fabs(rt / r0 - taper) >= 0.025f || corner == (o == "tuscan"))
      std::printf("  %s column: foot %.4f of %.4f, %d flutes, top %.4f of the foot, plinth corner %d\n", o.c_str(), r0, R,
                  runs, rt / r0, (int)corner);
  }

  // the Doric (x 10) broken at its fourth block: what is left below and above becomes two columns, each with its
  // base, a shaft made for its height and its capital
  {
    const int x = 10;
    apply(columnBuild(reg, get, ivec3(x, 3, 0), ColumnChange::Broke));
    const Layer* lo = layerOf(ivec3(x, 1, 0), ColPart::Shaft);
    const Layer* hi = layerOf(ivec3(x, 4, 0), ColPart::Shaft);
    CHECK(get(ivec3(x, 3, 0)) == 0);
    CHECK(lo && reg.model(lo->model).name == "doric_column_shaft_1_3" && hi && reg.model(hi->model).name == "doric_column_shaft_1_2");
    CHECK(layerOf(ivec3(x, 0, 0), ColPart::Builder) && layerOf(ivec3(x, 2, 0), ColPart::Capital) &&
          layerOf(ivec3(x, 4, 0), ColPart::Builder) && layerOf(ivec3(x, 5, 0), ColPart::Capital));
  }
  // a square of 3 x 3 Doric columns nine high: one column three times as thick, a shaft made for it
  {
    const uint32_t builder = builderOf("doric", 0);
    const int x0 = 60;
    for (int y = 0; y < 9; y++)
      for (int z = 0; z < 3; z++)
        for (int x = 0; x < 3; x++) place(ivec3(x0 + x, y, z), builder);
    const Layer* ls = layerOf(ivec3(x0 + 1, 4, 1), ColPart::Shaft);
    CHECK(ls && reg.model(ls->model).name == "doric_column_shaft_3_9" && reg.model(ls->model).colK == 3);
    const float r = reach(x0 + 1.5f, 1.5f, 2, 1.3f);  // (three times a third of a block)
    CHECK(std::fabs(r - 1) < 0.02f);
    CHECK(layerOf(ivec3(x0 + 1, 8, 1), ColPart::Capital) && !layerOf(ivec3(x0 + 1, 5, 1), ColPart::Capital) &&
          layerOf(ivec3(x0 + 1, 0, 1), ColPart::Builder));
    if (std::fabs(r - 1) >= 0.02f) std::printf("  3 x 3 Doric: radius %.4f\n", r);
    // taken out whole: every cell of it empties
    apply(columnBuild(reg, get, ivec3(x0 + 1, 4, 1), ColumnChange::BrokeWhole));
    int left = 0;
    for (int y = 0; y < 9; y++)
      for (int z = 0; z < 3; z++)
        for (int x = 0; x < 3; x++) left += get(ivec3(x0 + x, y, z)) != 0;
    CHECK(left == 0);
  }
  // a square of four, one a block shorter: four columns; the block it lacks makes them one twice as thick
  {
    const uint32_t builder = builderOf("doric", 0);
    for (int z = 0; z < 2; z++)
      for (int x = 0; x < 2; x++)
        for (int y = 0; y < (x == 1 && z == 1 ? 5 : 6); y++) place(ivec3(100 + x, y, z), builder);
    bool thin = true;
    for (int z = 0; z < 2; z++)
      for (int x = 0; x < 2; x++) {
        const Layer* l = layerOf(ivec3(100 + x, 2, z), ColPart::Shaft);
        thin = thin && l && reg.model(l->model).colK == 1;
      }
    CHECK(thin);
    place(ivec3(101, 5, 1), builder);
    const Layer* l = layerOf(ivec3(100, 2, 0), ColPart::Shaft);
    CHECK(l && reg.model(l->model).name == "doric_column_shaft_2_6");
  }
  // a column twice as thick whose first block was placed facing any way: its capital sits on the shaft, its middle
  // on the column's axis (the cells' corner), and all of it in the column's cells
  for (int i = 0; i < 24; i++) {
    if (rotateDir(i, ivec3(0, 1, 0)) != ivec3(0, 1, 0)) continue;  // (a column's blocks stand upright)
    const uint32_t builder = builderOf("corinthian", i);
    const int x0 = 130 + 4 * i;
    for (int y = 0; y < 6; y++)
      for (int z = 0; z < 2; z++)
        for (int x = 0; x < 2; x++) place(ivec3(x0 + x, y, z), builder);
    int caps = 0;
    bool centred = true, sameTurn = true;
    for (int y = 0; y < 6; y++)
      for (int z = 0; z < 2; z++)
        for (int x = 0; x < 2; x++) {
          const Layer* cl = layerOf(ivec3(x0 + x, y, z), ColPart::Capital);
          if (!cl) continue;
          caps++;
          sameTurn = sameTurn && cl->rot == i;
          const Xform xf = cl->xf ? reg.xform(cl->xf) : Xform();
          const Affine A = layerAffine(cl->rot % 24, xf);
          const ivec3 own = ivec3(x0 + x, y, z) - ivec3(xf.piece[0], xf.piece[1], xf.piece[2]);
          const vec3 mid = (own.f() * 16.0f + vec3(A.m[0][0] * 8 + A.m[0][1] * 8 + A.m[0][2] * 8, 0,
                                                    A.m[2][0] * 8 + A.m[2][1] * 8 + A.m[2][2] * 8) + A.t) / 16.0f;
          centred = centred && std::fabs(mid.x - (x0 + 1)) < 1e-3f && std::fabs(mid.z - 1) < 1e-3f;
        }
    const Layer* ls = layerOf(ivec3(x0, 2, 0), ColPart::Shaft);
    CHECK(ls && reg.model(ls->model).name == "corinthian_column_shaft_2_6");
    CHECK(caps == 8 && centred && sameTurn);  // (2 x 2 x 2 cells: the capital as tall as the column is thick)
    if (caps != 8 || !centred || !sameTurn)
      std::printf("  2 x 2 Corinthian placed with turn %d: capital in %d cells, centred %d\n", i, caps, (int)centred);
  }
  // the Ionic's capital faces the way its blocks were placed, and still does when the column is built again after
  // a break
  {
    int rot = -1;
    for (int r = 0; r < 24 && rot < 0; r++)
      if (rotateDir(r, ivec3(1, 0, 0)) == ivec3(0, 0, 1) && rotateDir(r, ivec3(0, 1, 0)) == ivec3(0, 1, 0)) rot = r;
    CHECK(rot > 0);
    const uint32_t builder = builderOf("ionic", std::max(rot, 0));
    for (int y = 0; y < 5; y++) place(ivec3(80, y, 0), builder);
    const Layer* cap = layerOf(ivec3(80, 4, 0), ColPart::Capital);
    CHECK(cap && cap->rot == rot);
    apply(columnBuild(reg, get, ivec3(80, 0, 0), ColumnChange::Broke));
    cap = layerOf(ivec3(80, 4, 0), ColPart::Capital);
    CHECK(get(ivec3(80, 0, 0)) == 0 && layerOf(ivec3(80, 1, 0), ColPart::Builder) && cap && cap->rot == rot);
  }
}

// The self-building mouldings (arch/profilefit.h, data/base/profiles.lua): each kind's blocks; runs made for any size
// that fits; the corners' shapes (the cross-section carried to the mitre: d = max(x, z) outside a corner, min(x, z)
// inside); runs built as blocks are placed (a line stays blocks; a k x k cross-section becomes one moulding k times
// as big, its pieces at most 64 long), broken in the middle or whole; corners outer and inner, of one block and of
// 2 x 2 x 2, the same whichever way the corner's block was placed; building again changes nothing
// Self-building blocks turned and sized (arch/framed.h): builders laid against one another at a tilt, upside down or
// bigger make what the same group upright makes, turned and sized, where they stand
struct FramedWorld {
  Registry& reg;
  std::map<std::tuple<int, int, int>, uint32_t> cells;
  uint32_t get(ivec3 p) const {
    auto it = cells.find({p.x, p.y, p.z});
    return it == cells.end() ? 0u : it->second;
  }
  std::function<uint32_t(ivec3)> getter() const {
    return [this](ivec3 p) { return get(p); };
  }
  void set(ivec3 p, uint32_t s) {
    if (s) cells[{p.x, p.y, p.z}] = s;
    else cells.erase({p.x, p.y, p.z});
  }
  void apply(const std::vector<std::pair<ivec3, uint32_t>>& ch) {
    for (auto& e : ch) set(e.first, e.second);
  }
  bool solid(vec3 p) const {
    const ivec3 cl((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
    const uint32_t s = get(cl);
    return s && pointInCellLight(reg, s, cl.f(), p);
  }
  // each cell's layers in order of their bytes (cells that hold the same layers placed in another order alike)
  std::map<std::tuple<int, int, int>, std::vector<std::string>> sorted() const {
    std::map<std::tuple<int, int, int>, std::vector<std::string>> out;
    for (auto& e : cells) {
      const BlockState& st = reg.state(e.second);
      std::vector<std::string> v;
      for (int i = 0; i < st.n; i++) v.push_back(std::string((const char*)&st.l[i], sizeof(Layer)));
      std::sort(v.begin(), v.end());
      out[e.first] = v;
    }
    return out;
  }
  int count(Twin k) const {  // (layers of that kind; own pieces only for framed builders)
    int n = 0;
    for (auto& e : cells) {
      const BlockState& st = reg.state(e.second);
      for (int i = 0; i < st.n; i++) {
        if (framedKind(reg, st.l[i]) != k) continue;
        if (k == Twin::Framed && st.l[i].xf) {
          const Xform& x = reg.xform(st.l[i].xf);
          if (x.piece[0] || x.piece[1] || x.piece[2]) continue;
        }
        n++;
      }
    }
    return n;
  }
  // a block placed as the game places it: its own piece alone into an empty cell, else as one more layer; the rest
  // where there is room
  bool put(const std::vector<BuildPiece>& ps) {
    const auto sets = framedPut(reg, getter(), ps);
    apply(sets);
    return !sets.empty();
  }
};

static void testFramed(Content& c) {
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  const int arch = reg.modelId("roman_arch"), col = reg.modelId("doric_column"), cor = reg.modelId("cornice");
  const int goth = reg.modelId("gothic_arch");
  CHECK(stone >= 0 && arch >= 0 && col >= 0 && cor >= 0 && goth >= 0);
  if (stone < 0 || arch < 0 || col < 0 || cor < 0 || goth < 0) return;

  // the twins: made by name (files and messages carry names), the same model but no part of the upright builds
  {
    const int f = reg.modelOrMake("roman_arch~f"), m = reg.modelOrMake("roman_arch~m"), b5 = reg.modelOrMake("roman_arch_5~b");
    const int a5 = reg.modelOrMake("roman_arch_5");
    CHECK(f >= 0 && m >= 0 && b5 >= 0 && a5 >= 0);
    if (f >= 0 && m >= 0 && b5 >= 0 && a5 >= 0) {
      const ModelDef &F = reg.model(f), &M = reg.model(m), &B = reg.model(b5), &A = reg.model(arch), &A5 = reg.model(a5);
      CHECK(F.twinOf == arch && F.twinKind == (uint8_t)Twin::Framed && F.archPart == 0 && F.hidden && F.generated);
      CHECK(F.polys.size() == A.polys.size() && F.boxes.size() == A.boxes.size() && F.natural == A.natural && F.collide);
      CHECK(M.twinOf == arch && M.boxes.empty() && M.polys.empty() && M.collision.empty() && !M.collide);
      CHECK(B.twinOf == a5 && B.archPart == 0 && B.natural == A5.natural && B.cells[0] == A5.cells[0] &&
            B.polys.size() == A5.polys.size());
      // (kept in the cube as it was: the same points inside)
      bool same = true;
      for (float x = 0.5f; x < 16; x += 1.5f)
        for (float y = 0.5f; y < 16; y += 1.5f) same = same && pointInModel(B, vec3(x, y, 8)) == pointInModel(A5, vec3(x, y, 8));
      CHECK(same);
      CHECK(reg.twin(arch, Twin::Framed) == f && reg.twin(f, Twin::Marker) == m && reg.twin(m, Twin::Framed) == f);
      CHECK(reg.modelOrMake("roman_arch~x") < 0 && reg.modelOrMake("no_such_model~f") < 0);
      Layer l;
      l.model = (uint16_t)f;
      CHECK(framedBase(reg, l) == arch && framedKind(reg, l) == Twin::Framed);
      l.model = (uint16_t)b5;
      CHECK(framedBase(reg, l) < 0 && framedKind(reg, l) == Twin::Built);
      l.model = (uint16_t)arch;
      CHECK(framedBase(reg, l) == arch && framedKind(reg, l) == Twin::None && !archPiece(F) && !archPiece(B));
    }
  }

  // which builders are framed: anything but upright, one voxel, on its cell
  auto layerOf = [&](int model, int rot, const float q[4], int size, int offY = 0, bool mir = false) {
    Layer l;
    l.model = (uint16_t)model;
    l.texA = l.texB = (uint16_t)stone;
    l.rot = (uint8_t)rot;
    float R[3][3];
    {
      const float x = q[0], y = q[1], z = q[2], w = q[3];
      R[0][0] = 1 - 2 * (y * y + z * z); R[0][1] = 2 * (x * y - z * w); R[0][2] = 2 * (x * z + y * w);
      R[1][0] = 2 * (x * y + z * w); R[1][1] = 1 - 2 * (x * x + z * z); R[1][2] = 2 * (y * z - x * w);
      R[2][0] = 2 * (x * z - y * w); R[2][1] = 2 * (y * z + x * w); R[2][2] = 1 - 2 * (x * x + y * y);
    }
    const int off[3] = {0, offY, 0};
    const Xform x = PlacePad::build(R, mir, size, off, MAX_XFORM_SIZE, 127);
    l.xf = x.identity() ? 0 : reg.internXform(x);
    return reg.canonical(l);
  };
  const float qI[4] = {0, 0, 0, 1};
  const float s15 = std::sin(15 * 3.14159265f / 180), c15 = std::cos(15 * 3.14159265f / 180);
  const float qZ30[4] = {0, 0, s15, c15}, qX30[4] = {s15, 0, 0, c15}, qX180[4] = {1, 0, 0, 0};
  const float qXm25[4] = {-std::sin(12.5f * 3.14159265f / 180), 0, 0, std::cos(12.5f * 3.14159265f / 180)};
  const float qY90[4] = {0, std::sqrt(0.5f), 0, std::sqrt(0.5f)};
  CHECK(!framedPlaced(reg, layerOf(arch, 0, qI, 16)) && !framedPlaced(reg, layerOf(arch, 2, qI, 16)) &&
        !framedPlaced(reg, layerOf(arch, 0, qY90, 16)));
  CHECK(framedPlaced(reg, layerOf(arch, 0, qX180, 16)) && framedPlaced(reg, layerOf(arch, 0, qZ30, 16)) &&
        framedPlaced(reg, layerOf(arch, 0, qI, 32)) && framedPlaced(reg, layerOf(arch, 0, qI, 16, 4)) &&
        framedPlaced(reg, layerOf(arch, 0, qI, 16, 0, true)) && framedPlaced(reg, layerOf(col, 0, qX30, 16)));
  {
    Layer stoneCube;
    stoneCube.model = (uint16_t)reg.modelFull;
    stoneCube.texA = stoneCube.texB = (uint16_t)stone;
    CHECK(!framedPlaced(reg, stoneCube));
  }

  // laying a group: its first at the origin, each next one tapped onto the face of one laid before (its cell in the
  // group's frame, one step from that one's)
  using Pt = std::tuple<int, int, int>;
  struct Laid {
    std::map<Pt, ivec3> own;  // (each builder's own cell, and its layer there: two may share a cell when tilted)
    std::map<Pt, Layer> layer;
    bool ok = true;
  };
  // the same builder (as a framed builder or a marker; any piece of it)
  auto sameBuilder = [&](const Layer& a, const Layer& b) {
    if (a.rot != b.rot || !a.sameMaterial(b) || framedBase(reg, a) != framedBase(reg, b)) return false;
    Xform x = a.xf ? reg.xform(a.xf) : Xform(), y = b.xf ? reg.xform(b.xf) : Xform();
    memset(x.piece, 0, sizeof x.piece);
    memset(y.piece, 0, sizeof y.piece);
    return memcmp(&x, &y, sizeof x) == 0;
  };
  auto tapPoint = [&](const FramedWorld& w, ivec3 own, const Layer& who, ivec3 e, ivec3& cell, int& layer, vec3& pt,
                      int* face = nullptr, vec3* way = nullptr) {
    // the builder's own layer there, and where its face e is
    const BlockState& st = reg.state(w.get(own));
    const Layer* L = nullptr;
    for (int i = 0; i < st.n; i++) {
      const Twin k = framedKind(reg, st.l[i]);
      const Xform* px = st.l[i].xf ? &reg.xform(st.l[i].xf) : nullptr;
      if ((k == Twin::Framed || k == Twin::Marker) && (!px || !(px->piece[0] | px->piece[1] | px->piece[2])) &&
          sameBuilder(st.l[i], who))
        L = &st.l[i];
    }
    if (!L) return false;
    const Xform x = L->xf ? reg.xform(L->xf) : Xform();
    const Affine A = layerAffine(L->rot % 24, x);
    const vec3 X = own.f() * 16.0f + vec3(A.m[0][0] * 8 + A.m[0][1] * 8 + A.m[0][2] * 8, A.m[1][0] * 8 + A.m[1][1] * 8 + A.m[1][2] * 8,
                                          A.m[2][0] * 8 + A.m[2][1] * 8 + A.m[2][2] * 8) + A.t;
    const vec3 d = vec3(A.m[0][0] * e.x + A.m[0][1] * e.y + A.m[0][2] * e.z, A.m[1][0] * e.x + A.m[1][1] * e.y + A.m[1][2] * e.z,
                        A.m[2][0] * e.x + A.m[2][1] * e.y + A.m[2][2] * e.z) * 16.0f;  // (16 s along the face's way)
    if (way) *way = normalize(d) * -1.0f;  // (the tap came that way, onto the face)
    if (face) {  // (the world face most along it, as a ray would report)
      float best = -1e30f;
      for (int f = 0; f < 6; f++)
        if (dot(DIRS[f].f(), d) > best) { best = dot(DIRS[f].f(), d); *face = f; }
    }
    for (float depth : {0.49f, 0.45f, 0.35f, 0.2f}) {
      pt = (X + d * depth) / 16.0f;
      cell = ivec3((int)std::floor(pt.x), (int)std::floor(pt.y), (int)std::floor(pt.z));
      const BlockState& cs = reg.state(w.get(cell));
      for (int i = 0; i < cs.n; i++) {  // (a piece of it; built into something, a piece of that)
        const Layer& l = cs.l[i];
        if (framedKind(reg, l) == Twin::Built && framedKind(reg, *L) == Twin::Marker) {
          layer = i;
          return true;
        }
        if (framedKind(reg, l) != Twin::Framed || !sameBuilder(l, *L)) continue;
        const ivec3 pc = l.xf ? ivec3(reg.xform(l.xf).piece[0], reg.xform(l.xf).piece[1], reg.xform(l.xf).piece[2]) : ivec3(0, 0, 0);
        if (cell - pc == own) {
          layer = i;
          return true;
        }
      }
    }
    return false;
  };
  auto lay = [&](FramedWorld& w, const Layer& first, const std::vector<Pt>& pts, std::string* why = nullptr,
                 ivec3 origin = ivec3(0, 0, 0), int uprightRot = 0) {
    const Orientation& O = orientation(uprightRot);  // (the points as the upright group stands: its builders turned so)
    Laid L;
    for (size_t k = 0; k < pts.size(); k++) {
      const Pt q = pts[k];
      ivec3 at, hc(0, 0, 0);
      int hl = -1, hf = 2;
      vec3 hp(0, 0, 0), hw(0, 0, 0);
      if (k > 0) {
        bool tapped = false;
        for (auto& e : L.own) {
          const ivec3 dw(std::get<0>(q) - std::get<0>(e.first), std::get<1>(q) - std::get<1>(e.first),
                         std::get<2>(q) - std::get<2>(e.first));
          if (std::abs(dw.x) + std::abs(dw.y) + std::abs(dw.z) != 1) continue;
          const ivec3 d(O.m[0][0] * dw.x + O.m[1][0] * dw.y + O.m[2][0] * dw.z, O.m[0][1] * dw.x + O.m[1][1] * dw.y + O.m[2][1] * dw.z,
                        O.m[0][2] * dw.x + O.m[1][2] * dw.y + O.m[2][2] * dw.z);  // (that way in the builder's own)
          tapped = tapPoint(w, e.second, L.layer.at(e.first), d, hc, hl, hp, &hf, &hw);
          if (tapped) break;
        }
        if (!tapped) {
          std::printf("  framed: nothing to tap for point %zu\n", k);
          L.ok = false;
          return L;
        }
      }
      std::vector<BuildPiece> ps = framedPlace(reg, w.getter(), first, origin, hc, hl, hp, hf, at, why, hw);
      if (ps.empty() || !w.put(ps)) {
        std::printf("  framed: point %zu could not go in (%s)\n", k, why ? why->c_str() : "");
        L.ok = false;
        return L;
      }
      L.own[q] = at;
      L.layer[q] = ps[0].l[0];
      const auto ch = framedBuild(reg, w.getter(), at, ps[0].l[0], FramedChange::Placed, why);
      if (ch.empty() && framedKind(reg, ps[0].l[0]) == Twin::Marker) {  // (into a build that would not take it)
        std::printf("  framed: point %zu not taken into the build (%s)\n", k, why ? why->c_str() : "");
        L.ok = false;
        return L;
      }
      w.apply(ch);
    }
    return L;
  };
  // the same group upright, one voxel each: its builder in the cell of each point (turned by rot)
  auto upright = [&](FramedWorld& w, int model, int rot, const std::vector<Pt>& pts) {
    Layer b;
    b.model = (uint16_t)model;
    b.texA = b.texB = (uint16_t)stone;
    b.rot = (uint8_t)rot;
    const uint32_t s = reg.internLayers(&b, 1);
    const ModelDef& m = reg.model(model);
    for (const Pt& q : pts) {
      const ivec3 p(std::get<0>(q), std::get<1>(q), std::get<2>(q));
      w.set(p, s);
      if (m.archPart) w.apply(archBuild(reg, w.getter(), p));
      else if (m.colPart) w.apply(columnBuild(reg, w.getter(), p, ColumnChange::Placed));
      else w.apply(profileBuild(reg, w.getter(), p, ProfileChange::Placed));
    }
  };
  // whether the framed build is the upright one turned and sized: a point Q of the upright world (voxels) is where
  // the first builder's centre is plus s W (Q - its cell's centre), W the first builder's turn over its rot's. Points
  // near the upright build's faces are left out; the share of those that agree
  auto agree = [&](const FramedWorld& up, const FramedWorld& fr, ivec3 firstOwn, const Layer& who, int uprightRot, vec3 lo,
                   vec3 hi, int& tried) {
    const BlockState& st = reg.state(fr.get(firstOwn));
    const Layer* L = nullptr;
    for (int i = 0; i < st.n; i++)
      if (framedKind(reg, st.l[i]) != Twin::None && framedKind(reg, st.l[i]) != Twin::Built && sameBuilder(st.l[i], who) &&
          (!st.l[i].xf || !(reg.xform(st.l[i].xf).piece[0] | reg.xform(st.l[i].xf).piece[1] | reg.xform(st.l[i].xf).piece[2])))
        L = &st.l[i];
    tried = 0;
    if (!L) return 0.0f;
    Xform x = L->xf ? reg.xform(L->xf) : Xform();
    const Affine A = layerAffine(L->rot % 24, x);
    const float s = x.sz() / 16.0f;
    const vec3 X = (firstOwn.f() * 16.0f + vec3(A.m[0][0] * 8 + A.m[0][1] * 8 + A.m[0][2] * 8,
                                                A.m[1][0] * 8 + A.m[1][1] * 8 + A.m[1][2] * 8,
                                                A.m[2][0] * 8 + A.m[2][1] * 8 + A.m[2][2] * 8) + A.t) / 16.0f;
    const Orientation& O = orientation(uprightRot);
    float M[3][3];  // (A.m O^T: the first builder's map over its upright turn; s W)
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) M[i][j] = A.m[i][0] * O.m[j][0] + A.m[i][1] * O.m[j][1] + A.m[i][2] * O.m[j][2];
    (void)s;
    int ok = 0;
    const float h = 0.06f;
    for (float qx = lo.x + 0.0371f; qx < hi.x; qx += 0.1f)
      for (float qy = lo.y + 0.0413f; qy < hi.y; qy += 0.1f)
        for (float qz = lo.z + 0.0457f; qz < hi.z; qz += 0.25f) {
          const vec3 Q(qx, qy, qz);
          const bool u = up.solid(Q);
          bool edge = false;
          for (int f = 0; f < 6 && !edge; f++) edge = up.solid(Q + DIRS[f].f() * h) != u;
          if (edge) continue;
          const vec3 d = Q - vec3(0.5f, 0.5f, 0.5f);
          const vec3 P = X + vec3(M[0][0] * d.x + M[0][1] * d.y + M[0][2] * d.z, M[1][0] * d.x + M[1][1] * d.y + M[1][2] * d.z,
                                  M[2][0] * d.x + M[2][1] * d.y + M[2][2] * d.z);
          tried++;
          ok += fr.solid(P) == u;
        }
    return tried ? (float)ok / tried : 0.0f;
  };
  auto uShape = [](int legs, int span) {  // (an arch's builders: two legs, then the top row from both ends in)
    std::vector<Pt> v;
    for (int y = 0; y < legs; y++) v.push_back({0, y, 0});
    for (int u = 0; u <= span + 1; u++) v.push_back({u, legs, 0});
    for (int y = legs - 1; y >= 0; y--) v.push_back({span + 1, y, 0});
    return v;
  };
  struct Case { const char* name; int model; const float* q; int size; float need; };
  const Case cases[] = {
      {"upside down", arch, qX180, 16, 1.0f}, {"tilted 30", arch, qZ30, 16, 0.995f}, {"twice the size", arch, qI, 32, 1.0f},
      {"tilted and bigger", arch, qX30, 24, 0.99f}, {"gothic leaning back", goth, qXm25, 24, 0.99f},
  };
  const std::vector<Pt> U = uShape(5, 5);
  for (const Case& k : cases) {
    FramedWorld up{reg, {}}, fr{reg, {}};
    upright(up, k.model, 0, U);
    std::string why;
    const Layer first = layerOf(k.model, 0, k.q, k.size);
    const Laid L = lay(fr, first, U, &why);
    CHECK(L.ok);
    if (!L.ok) {
      std::printf("  framed arch %s: could not lay it (%s)\n", k.name, why.c_str());
      continue;
    }
    const int markers = fr.count(Twin::Marker), framed = fr.count(Twin::Framed), built = fr.count(Twin::Built);
    CHECK(markers == (int)U.size() && framed == 0 && built > 0);
    int tried = 0;
    const float a = agree(up, fr, L.own.at(U[0]), L.layer.at(U[0]), 0, vec3(-1, -1, -0.5f), vec3(8, 8, 1.5f), tried);
    CHECK(tried > 2000 && a >= k.need);
    if (tried <= 2000 || a < k.need || markers != (int)U.size() || framed)
      std::printf("  framed arch %s: %d markers, %d framed, %d built pieces; %.4f of %d points agree (%s)\n", k.name, markers,
                  framed, built, a, tried, why.c_str());
    // laid in another order (the top row from its first, then both legs down a block at a time), the same: alike
    // layer for layer when nothing is tilted, else in what is solid (a sixteenth's rounding may differ)
    {
      std::vector<Pt> V;
      for (int u = 0; u <= 6; u++) V.push_back({u, 5, 0});
      for (int y = 4; y >= 0; y--) { V.push_back({0, y, 0}); V.push_back({6, y, 0}); }
      FramedWorld f2{reg, {}};
      const Laid L2 = lay(f2, L.layer.at(V[0]), V, nullptr, L.own.at(V[0]));
      CHECK(L2.ok && f2.count(Twin::Marker) == markers && f2.count(Twin::Framed) == 0);
      if (L2.ok && !(fr.sorted() == f2.sorted())) {
        ivec3 lo(1 << 20, 1 << 20, 1 << 20), hi(-(1 << 20), -(1 << 20), -(1 << 20));
        for (auto& e : fr.cells) {
          const ivec3 c(std::get<0>(e.first), std::get<1>(e.first), std::get<2>(e.first));
          lo = ivec3(std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z));
          hi = ivec3(std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z));
        }
        int n = 0, same = 0;
        for (float x = lo.x + 0.031f; x < hi.x + 1; x += 0.125f)
          for (float y = lo.y + 0.047f; y < hi.y + 1; y += 0.125f)
            for (float z = lo.z + 0.063f; z < hi.z + 1; z += 0.25f) {
              const vec3 P(x, y, z);
              const bool s = fr.solid(P);
              bool edge = false;  // (a sixteenth from a face: rounding)
              for (int f = 0; f < 6 && !edge; f++) edge = fr.solid(P + DIRS[f].f() * 0.07f) != s;
              if (edge) continue;
              n++;
              same += f2.solid(P) == s;
            }
        CHECK(n > 1000 && same >= 0.997f * n && k.q != qX180 && k.q != qI);
        if (!(n > 1000 && same >= 0.997f * n) || k.q == qX180 || k.q == qI)
          std::printf("  framed arch %s laid in another order: %d of %d points alike\n", k.name, same, n);
      }
    }
    // the second leg laid after the top row: the arch builds once that leg's first builder is in, hanging down past
    // it; a tap on a side of what hangs there (where a player can reach it) puts the next builder into it, and the
    // arch builds again with that leg longer, row by row down to the ground
    {
      const std::vector<Pt> U13(U.begin(), U.begin() + 13);  // (to (6,4))
      FramedWorld f3{reg, {}};
      const Laid L3 = lay(f3, first, U13);
      CHECK(L3.ok && f3.count(Twin::Built) > 0 && f3.count(Twin::Marker) == 13);
      // where an upright point is in f3: the first builder's centre plus s W (Q - its cell's centre)
      const Layer& w0 = L3.layer.at(U[0]);
      const Xform x0 = w0.xf ? reg.xform(w0.xf) : Xform();
      const Affine A0 = layerAffine(w0.rot % 24, x0);
      const ivec3 o0 = L3.own.at(U[0]);
      const vec3 X0 = (o0.f() * 16.0f + vec3(A0.m[0][0] * 8 + A0.m[0][1] * 8 + A0.m[0][2] * 8, A0.m[1][0] * 8 + A0.m[1][1] * 8 + A0.m[1][2] * 8,
                                             A0.m[2][0] * 8 + A0.m[2][1] * 8 + A0.m[2][2] * 8) + A0.t) / 16.0f;
      auto map = [&](vec3 v) {
        return vec3(A0.m[0][0] * v.x + A0.m[0][1] * v.y + A0.m[0][2] * v.z, A0.m[1][0] * v.x + A0.m[1][1] * v.y + A0.m[1][2] * v.z,
                    A0.m[2][0] * v.x + A0.m[2][1] * v.y + A0.m[2][2] * v.z);
      };
      for (int row = 3; row >= 0; row--) {
      const int n = 13 + (3 - row);  // (builders in before this tap)
      FramedWorld un{reg, {}}, un1{reg, {}};
      upright(un, k.model, 0, std::vector<Pt>(U.begin(), U.begin() + n));
      upright(un1, k.model, 0, std::vector<Pt>(U.begin(), U.begin() + n + 1));
      bool tapped = false;
      // (a side of what hangs in the row, else the underside of the row above when nothing hangs there)
      for (int t = 0; t < 5; t++) {
        static const int faces[5] = {0, 1, 4, 5, 3};
        const int f = faces[t];
        const vec3 Q = vec3(6.5f, row + (t < 4 ? 0.5f : 1.5f), 0.5f) + DIRS[f].f() * 0.45f;
        if (!un.solid(Q) || un.solid(Q + DIRS[f].f() * 0.1f)) continue;  // (solid, and open beyond)
        const vec3 P = X0 + map(Q - vec3(0.5f, 0.5f, 0.5f));
        const ivec3 hc((int)std::floor(P.x), (int)std::floor(P.y), (int)std::floor(P.z));
        const BlockState& hs = reg.state(f3.get(hc));
        int hl = -1;
        for (int i = 0; i < hs.n; i++)
          if (framedKind(reg, hs.l[i]) == Twin::Built) hl = i;
        if (hl < 0) continue;
        const vec3 nW = map(DIRS[f].f());
        int hf = 0;
        for (int g = 1; g < 6; g++)
          if (dot(DIRS[g].f(), nW) > dot(DIRS[hf].f(), nW)) hf = g;
        ivec3 at;
        std::string w;
        const auto ps = framedPlace(reg, f3.getter(), first, ivec3(0, 0, 0), hc, hl, P, hf, at, &w, normalize(nW) * -1.0f);
        // (a marker where the cell holds only what was built, else a builder of its own)
        const Twin pk = ps.empty() || !ps[0].n ? Twin::None : framedKind(reg, ps[0].l[0]);
        CHECK((pk == Twin::Marker || pk == Twin::Framed) && f3.put(ps));
        if (ps.empty()) {
          std::printf("  framed arch %s: the leg's builder at row %d could not go in (%s)\n", k.name, row, w.c_str());
          break;
        }
        const auto ch = framedBuild(reg, f3.getter(), at, ps[0].l[0], FramedChange::Placed, &w);
        CHECK(!ch.empty());
        f3.apply(ch);
        tapped = true;
        break;
      }
      CHECK(tapped && f3.count(Twin::Marker) == n + 1 && f3.count(Twin::Framed) == 0);
      int tried = 0;
      const float a = agree(un1, f3, o0, w0, 0, vec3(-1, -1, -0.5f), vec3(8, 8, 1.5f), tried);
      CHECK(tried > 2000 && a >= k.need);
      if (!tapped || tried <= 2000 || a < k.need || f3.count(Twin::Marker) != n + 1 || f3.count(Twin::Framed)) {
        std::printf("  framed arch %s, leg row %d laid on after it built: tapped %d, %d markers, %d framed; %.4f of %d points agree\n",
                    k.name, row, (int)tapped, f3.count(Twin::Marker), f3.count(Twin::Framed), a, tried);
        break;
      }
      }
    }
    // breaking: a piece of the top row takes out the builder nearest it; the rest stays builders, and laid again it
    // builds the same; the whole build goes with every builder in it
    {
      const auto before = fr.sorted();
      const ivec3 topOwn = L.own.at(Pt{3, 5, 0});
      const BlockState& st = reg.state(fr.get(topOwn));
      int bi = -1;
      for (int i = 0; i < st.n; i++)
        if (framedKind(reg, st.l[i]) == Twin::Built) bi = i;
      CHECK(bi >= 0);
      if (bi >= 0) {
        const Layer piece = st.l[bi];
        fr.apply(framedBuild(reg, fr.getter(), topOwn, piece, FramedChange::Broke));
        CHECK(fr.count(Twin::Built) == 0 && fr.count(Twin::Marker) == 0 && fr.count(Twin::Framed) == (int)U.size() - 1);
        // laid again, onto its neighbour
        ivec3 hc, at;
        int hl = -1;
        vec3 hp;
        const bool t = tapPoint(fr, L.own.at(Pt{2, 5, 0}), L.layer.at(Pt{2, 5, 0}), ivec3(1, 0, 0), hc, hl, hp);
        CHECK(t);
        if (t) {
          auto ps = framedPlace(reg, fr.getter(), first, ivec3(0, 0, 0), hc, hl, hp, 0, at);
          CHECK(!ps.empty() && at == topOwn && fr.put(ps));
          if (!ps.empty()) fr.apply(framedBuild(reg, fr.getter(), at, ps[0].l[0], FramedChange::Placed));
          CHECK(fr.sorted() == before);
        }
        const BlockState& s2 = reg.state(fr.get(topOwn));
        int b2 = -1;
        for (int i = 0; i < s2.n; i++)
          if (framedKind(reg, s2.l[i]) == Twin::Built) b2 = i;
        if (b2 >= 0) fr.apply(framedBuild(reg, fr.getter(), topOwn, s2.l[b2], FramedChange::BrokeWhole));
        CHECK(b2 >= 0 && fr.cells.empty());
      }
    }
  }

  // a column tilted 30 degrees, stacked a block at a time: built at two, and a block tapped onto its top makes it longer
  {
    const std::vector<Pt> S = {{0, 0, 0}, {0, 1, 0}, {0, 2, 0}, {0, 3, 0}};
    FramedWorld up{reg, {}}, fr{reg, {}};
    upright(up, col, 0, S);
    const Layer first = layerOf(col, 0, qX30, 16);
    const Laid L = lay(fr, first, {S[0], S[1]});
    CHECK(L.ok && fr.count(Twin::Marker) == 2 && fr.count(Twin::Built) > 0);
    // onto the top of what was built
    const ivec3 o1 = L.own.at(S[1]);
    const BlockState& st = reg.state(fr.get(o1));
    const Layer* M = nullptr;
    for (int i = 0; i < st.n; i++)
      if (framedKind(reg, st.l[i]) == Twin::Marker) M = &st.l[i];
    CHECK(M != nullptr);
    if (M && L.ok) {
      const Xform x = M->xf ? reg.xform(M->xf) : Xform();
      const Affine A = layerAffine(M->rot % 24, x);
      const vec3 X = o1.f() * 16.0f + vec3(A.m[0][0] * 8 + A.m[0][1] * 8 + A.m[0][2] * 8, A.m[1][0] * 8 + A.m[1][1] * 8 + A.m[1][2] * 8,
                                           A.m[2][0] * 8 + A.m[2][1] * 8 + A.m[2][2] * 8) + A.t;
      const vec3 up8(A.m[0][1] * 7.9f, A.m[1][1] * 7.9f, A.m[2][1] * 7.9f);  // (just under its top)
      const vec3 hp = (X + up8) / 16.0f;
      const ivec3 hc((int)std::floor(hp.x), (int)std::floor(hp.y), (int)std::floor(hp.z));
      const BlockState& hs = reg.state(fr.get(hc));
      int hl = -1;
      for (int i = 0; i < hs.n; i++)
        if (framedKind(reg, hs.l[i]) == Twin::Built) hl = i;
      CHECK(hl >= 0);
      ivec3 at;
      std::vector<BuildPiece> ps;
      if (hl >= 0) ps = framedPlace(reg, fr.getter(), first, ivec3(0, 0, 0), hc, hl, hp, 2, at);
      CHECK(!ps.empty() && fr.put(ps));
      if (!ps.empty()) fr.apply(framedBuild(reg, fr.getter(), at, ps[0].l[0], FramedChange::Placed));
      CHECK(fr.count(Twin::Marker) == 3 && fr.count(Twin::Framed) == 0);
      // a column of three, tilted
      FramedWorld up3{reg, {}};
      upright(up3, col, 0, {S[0], S[1], S[2]});
      int tried = 0;
      const float a = agree(up3, fr, L.own.at(S[0]), L.layer.at(S[0]), 0, vec3(-1, -1, -1), vec3(2, 4, 2), tried);
      CHECK(tried > 1000 && a >= 0.99f);
      if (tried <= 1000 || a < 0.99f) std::printf("  framed column: %.4f of %d points agree\n", a, tried);
    }
  }

  // mouldings: a run one block thick stays the blocks it is (each a piece of moulding, turned as placed); blocks two
  // high and two deep along a run become one moulding twice as big, here upside down, tilted and half as big again
  {
    const std::vector<Pt> R = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    const int faceZ = orientationFrom(2, 4);
    FramedWorld fr{reg, {}};
    const Laid L = lay(fr, layerOf(cor, faceZ, qX180, 32), R, nullptr, ivec3(0, 0, 0), faceZ);
    CHECK(L.ok && fr.count(Twin::Framed) == 4 && fr.count(Twin::Marker) == 0 && fr.count(Twin::Built) == 0);
  }
  {
    std::vector<Pt> R;
    for (int x = 0; x < 3; x++)
      for (int y = 0; y < 2; y++)
        for (int z = 0; z < 2; z++) R.push_back({x, y, z});
    const int faceZ = orientationFrom(2, 4);
    float qT[4];  // (upside down, then 20 degrees about the run)
    {
      const float s10 = std::sin(10 * 3.14159265f / 180), c10 = std::cos(10 * 3.14159265f / 180);
      const float a[4] = {s10, 0, 0, c10}, u[4] = {1, 0, 0, 0};  // (a u: x y z w)
      qT[0] = a[3] * u[0] + a[0] * u[3] + a[1] * u[2] - a[2] * u[1];
      qT[1] = a[3] * u[1] - a[0] * u[2] + a[1] * u[3] + a[2] * u[0];
      qT[2] = a[3] * u[2] + a[0] * u[1] - a[1] * u[0] + a[2] * u[3];
      qT[3] = a[3] * u[3] - a[0] * u[0] - a[1] * u[1] - a[2] * u[2];
    }
    FramedWorld up{reg, {}}, fr{reg, {}};
    upright(up, cor, faceZ, R);
    CHECK(up.cells.size() > 0);
    std::string why;
    const Laid L = lay(fr, layerOf(cor, faceZ, qT, 24), R, &why, ivec3(0, 0, 0), faceZ);
    const int markers = fr.count(Twin::Marker), framed = fr.count(Twin::Framed), built = fr.count(Twin::Built);
    CHECK(L.ok && markers == (int)R.size() && framed == 0 && built > 0);
    int tried = 0;
    const float a =
        L.ok ? agree(up, fr, L.own.at(R[0]), L.layer.at(R[0]), faceZ, vec3(-0.5f, -0.5f, -0.5f), vec3(3.5f, 2.5f, 2.5f), tried) : 0;
    CHECK(tried > 1000 && a >= 0.99f);
    if (!L.ok || markers != (int)R.size() || tried <= 1000 || a < 0.99f)
      std::printf("  framed moulding 2 x 2: %d markers, %d framed, %d built; %.4f of %d points agree (%s)\n", markers, framed,
                  built, a, tried, why.c_str());
  }
}

static void testProfiles(Content& c) {
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  const char* kinds[] = {"cornice", "moulding", "skirting"};
  for (const char* kc : kinds) {
    const std::string k = kc;
    const int b = reg.modelId(k), oc = reg.modelId(k + "_corner"), ic = reg.modelId(k + "_inner_corner"),
              ob = reg.modelId(k + "_corner_built"), ib = reg.modelId(k + "_inner_corner_built");
    CHECK(b >= 0 && oc >= 0 && ic >= 0 && ob >= 0 && ib >= 0);
    if (b < 0 || oc < 0 || ic < 0 || ob < 0 || ib < 0) continue;
    CHECK(reg.model(b).profPart == (uint8_t)ProfPart::Builder && reg.model(b).profKind == k && reg.model(b).profile &&
          !reg.model(b).hidden);
    CHECK(reg.model(oc).profPart == (uint8_t)ProfPart::None && !reg.model(oc).hidden);
    CHECK(reg.model(ic).profPart == (uint8_t)ProfPart::None && !reg.model(ic).hidden);
    CHECK(reg.model(ob).profPart == (uint8_t)ProfPart::Outer && reg.model(ob).hidden && archPiece(reg.model(ob)));
    CHECK(reg.model(ib).profPart == (uint8_t)ProfPart::Inner && reg.model(ib).hidden && archPiece(reg.model(ib)));
    const int r = reg.modelOrMake(k + "_run_2_5");
    CHECK(r >= 0 && reg.model(r).generated && reg.model(r).profPart == (uint8_t)ProfPart::Run && reg.model(r).profK == 2 &&
          reg.model(r).profN == 5 && reg.model(r).natural == 80);
    CHECK(reg.modelOrMake(k + "_run_0_5") < 0 && reg.modelOrMake(k + "_run_2_65") < 0 &&
          reg.modelOrMake(k + "_run_17_3") < 0 && reg.modelOrMake(k + "_run_2_0") < 0);
    // the corners: away from their surfaces (and the cornice's dentils), a point is in one where the block's
    // cross-section holds (max(x, z), y) outside a corner, (min(x, z), y) inside (but for the skirting's outer
    // corner, too thin to count as having an inside: a fiftieth of a block)
    const ModelDef &B = reg.model(b), &O = reg.model(ob), &I = reg.model(ib);
    CHECK(modelHasInside(I) && (modelHasInside(O) || k == "skirting"));
    auto inB = [&](float d, float y) { return pointInModel(B, vec3(8.37f, y, d)); };
    uint32_t rng = 777;
    auto rnd = [&] {
      rng ^= rng << 13;
      rng ^= rng >> 17;
      rng ^= rng << 5;
      return (float)(rng & 0xffffff) / 16777216.0f;
    };
    int tried = 0, agree = 0;
    for (int i = 0; i < 3000; i++) {
      const vec3 p(16 * rnd(), 16 * rnd(), 16 * rnd());
      if (std::fabs(p.x - p.z) < 0.1f) continue;
      if (k == "cornice" && p.y > 1.8f && p.y < 5.2f && std::min(p.x, p.z) < 4) continue;  // (the dentils)
      for (int inner = 0; inner < 2; inner++) {
        const float d = inner ? std::min(p.x, p.z) : std::max(p.x, p.z);
        const bool e = inB(d, p.y);
        if (inB(d - 0.08f, p.y) != e || inB(d + 0.08f, p.y) != e || inB(d, p.y - 0.08f) != e || inB(d, p.y + 0.08f) != e)
          continue;
        if (!modelHasInside(inner ? I : O)) continue;
        tried++;
        agree += pointInModel(inner ? I : O, p) == e;
      }
    }
    CHECK(tried > 2000 && agree == tried);
    if (agree != tried) std::printf("  %s corners: %d of %d points agree\n", k.c_str(), agree, tried);
  }

  std::map<std::tuple<int, int, int>, uint32_t> world;
  auto get = [&](ivec3 p) {
    auto it = world.find({p.x, p.y, p.z});
    return it == world.end() ? 0u : it->second;
  };
  auto apply = [&](const std::vector<std::pair<ivec3, uint32_t>>& ch) {
    for (auto& e : ch) world[{e.first.x, e.first.y, e.first.z}] = e.second;
  };
  const int faceZ = orientationFrom(2, 4), faceX = orientationFrom(2, 0), faceNZ = orientationFrom(2, 5);
  CHECK(rotateDir(faceZ, ivec3(0, 0, 1)) == ivec3(0, 0, 1) && rotateDir(faceX, ivec3(0, 0, 1)) == ivec3(1, 0, 0));
  auto blockOf = [&](const std::string& kind, int rot) {
    Layer bl;
    bl.model = (uint16_t)std::max(0, reg.modelId(kind));
    bl.texA = bl.texB = (uint16_t)stone;
    bl.rot = (uint8_t)rot;
    return reg.internLayers(&bl, 1);
  };
  auto place = [&](ivec3 p, uint32_t s) {
    world[{p.x, p.y, p.z}] = s;
    apply(profileBuild(reg, get, p, ProfileChange::Placed));
  };
  auto layerOf = [&](ivec3 p) -> const Layer* {
    const uint32_t s = get(p);
    return s ? &reg.state(s).l[0] : nullptr;
  };
  auto nameAt = [&](ivec3 p) {
    const Layer* l = layerOf(p);
    return l ? reg.model(l->model).name : std::string();
  };
  auto solidAt = [&](vec3 p) {
    const ivec3 cl((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
    const uint32_t s = get(cl);
    return s && pointInCellLight(reg, s, cl.f(), p);
  };
  auto stable = [&](ivec3 p) { return profileBuild(reg, get, p, ProfileChange::Placed).empty(); };
  const uint32_t cz = blockOf("cornice", faceZ), cx = blockOf("cornice", faceX), cnz = blockOf("cornice", faceNZ);

  // a line stays blocks
  for (int x = 0; x < 5; x++) place(ivec3(x, 0, 0), cz);
  bool same = true;
  for (int x = 0; x < 5; x++) same = same && get(ivec3(x, 0, 0)) == cz;
  CHECK(same && stable(ivec3(2, 0, 0)));
  // 2 x 2 in cross-section, 5 long: one cornice twice as big (its back on z 10, facing +z): the corona (the cross-
  // section's 11.5 out from 7.5 to 11.5 up) at twice that
  for (int x = 0; x < 5; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 10; z < 12; z++) place(ivec3(x, y, z), cz);
  CHECK(nameAt(ivec3(0, 1, 11)) == "cornice_run_2_5" && nameAt(ivec3(4, 0, 10)) == "cornice_run_2_5");
  CHECK(solidAt(vec3(2.5f, 9.5f / 8, 10 + 11.0f / 8)) && !solidAt(vec3(2.5f, 9.5f / 8, 10 + 12.0f / 8)) &&
        solidAt(vec3(0.05f, 1.9f, 10.1f)) && solidAt(vec3(4.95f, 1.9f, 10.1f)) && !solidAt(vec3(2.5f, 0.2f, 11.5f)));
  CHECK(stable(ivec3(3, 1, 10)));
  // a piece broken: the rest are blocks again (the empty cells too: their blocks were there)
  apply(profileBuild(reg, get, ivec3(4, 1, 11), ProfileChange::Broke));
  CHECK(get(ivec3(4, 1, 11)) == 0 && get(ivec3(0, 0, 11)) == cz && get(ivec3(3, 1, 11)) == cz && get(ivec3(0, 0, 10)) == cz);
  place(ivec3(4, 1, 11), cz);
  CHECK(nameAt(ivec3(2, 0, 10)) == "cornice_run_2_5");
  // broken whole: all of it goes
  apply(profileBuild(reg, get, ivec3(2, 0, 10), ProfileChange::BrokeWhole));
  bool gone = true;
  for (int x = 0; x < 5; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 10; z < 12; z++) gone = gone && get(ivec3(x, y, z)) == 0;
  CHECK(gone);
  // 70 long: a piece of 64 and one of 6
  for (int x = 0; x < 70; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 20; z < 22; z++) place(ivec3(x, y, z), cz);
  CHECK(nameAt(ivec3(0, 0, 20)) == "cornice_run_2_64" && nameAt(ivec3(69, 1, 21)).rfind("cornice_run_2_6", 0) == 0 &&
        nameAt(ivec3(69, 0, 20)) == "cornice_run_2_6");

  // corners of one block: a run along x facing +z (its back on z 40) and one along z facing +x (its back on x 104),
  // the block in the corner placed either way: an outer corner, the same both ways
  uint32_t corner[2] = {0, 0};
  for (int way = 0; way < 2; way++) {
    world.clear();
    for (int x = 100; x < 104; x++) place(ivec3(x, 0, 40), cz);
    for (int z = 36; z < 40; z++) place(ivec3(104, 0, z), cx);
    place(ivec3(104, 0, 40), way ? cx : cz);
    corner[way] = get(ivec3(104, 0, 40));
    CHECK(nameAt(ivec3(104, 0, 40)) == "cornice_corner_built" && get(ivec3(103, 0, 40)) == cz &&
          get(ivec3(104, 0, 39)) == cx && stable(ivec3(104, 0, 40)));
    // (round the building's corner at x 104, z 40: the sima out 9.6 there, not 15.2)
    CHECK(solidAt(vec3(104 + 0.6f, 0.9f, 40 + 0.2f)) && solidAt(vec3(104 + 0.2f, 0.9f, 40 + 0.6f)) &&
          !solidAt(vec3(104 + 0.95f, 0.9f, 40 + 0.95f)));
  }
  CHECK(corner[0] && corner[0] == corner[1]);
  // inner: a room's corner (walls at z 39 and x 99): the run along x facing +z, the run along z facing +x
  for (int way = 0; way < 2; way++) {
    world.clear();
    for (int x = 101; x < 105; x++) place(ivec3(x, 0, 40), cz);
    for (int z = 41; z < 45; z++) place(ivec3(100, 0, z), cx);
    place(ivec3(100, 0, 40), way ? cx : cz);
    corner[way] = get(ivec3(100, 0, 40));
    CHECK(nameAt(ivec3(100, 0, 40)) == "cornice_inner_corner_built" && get(ivec3(101, 0, 40)) == cz &&
          get(ivec3(100, 0, 41)) == cx && stable(ivec3(100, 0, 40)));
    // (both runs' sima in the corner: out 9.6 from either wall)
    CHECK(solidAt(vec3(100 + 0.6f, 0.9f, 40 + 0.95f)) && solidAt(vec3(100 + 0.95f, 0.9f, 40 + 0.6f)) &&
          !solidAt(vec3(100 + 0.95f, 0.9f, 40 + 0.95f)));
  }
  CHECK(corner[0] && corner[0] == corner[1]);
  // the other hand: a run facing -z meeting one facing +x round the corner
  world.clear();
  for (int x = 100; x < 104; x++) place(ivec3(x, 0, 40), cnz);
  for (int z = 41; z < 45; z++) place(ivec3(104, 0, z), cx);
  place(ivec3(104, 0, 40), cnz);
  CHECK(nameAt(ivec3(104, 0, 40)) == "cornice_corner_built" && solidAt(vec3(104 + 0.6f, 0.9f, 40 + 0.8f)) &&
        !solidAt(vec3(104 + 0.95f, 0.9f, 40 + 0.05f)));
  // 2 x 2 runs round an outer corner: the corner's 2 x 2 x 2 blocks are one corner twice as big
  world.clear();
  for (int x = 100; x < 104; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 40; z < 42; z++) place(ivec3(x, y, z), cz);
  for (int x = 104; x < 106; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 36; z < 40; z++) place(ivec3(x, y, z), cx);
  for (int x = 104; x < 106; x++)
    for (int y = 0; y < 2; y++)
      for (int z = 40; z < 42; z++) place(ivec3(x, y, z), cz);
  CHECK(nameAt(ivec3(104, 1, 40)) == "cornice_corner_built" && nameAt(ivec3(100, 0, 40)) == "cornice_run_2_4" &&
        nameAt(ivec3(104, 0, 36)) == "cornice_run_2_4" && stable(ivec3(105, 1, 41)));
  const Layer* big = layerOf(ivec3(104, 1, 40));
  CHECK(big && big->xf && reg.xform(big->xf).sz() == 32);
  CHECK(solidAt(vec3(104 + 1.2f, 1.8f, 40 + 0.4f)) && solidAt(vec3(104 + 0.4f, 1.8f, 40 + 1.2f)) &&
        !solidAt(vec3(104 + 1.9f, 1.8f, 40 + 1.9f)));
  // 2 x 2 runs of the moulding into a room's corner (walls at z 69 and x 34): the corner's blocks one inner corner
  // twice as big (the moulding fills the lower one of them, out a little over a third of a block)
  world.clear();
  const uint32_t mz = blockOf("moulding", faceZ), mx = blockOf("moulding", faceX);
  for (int y = 16; y < 18; y++)
    for (int z = 70; z < 72; z++)
      for (int x = 35; x < 45; x++) place(ivec3(x, y, z), mz);
  for (int y = 16; y < 18; y++)
    for (int x = 35; x < 37; x++)
      for (int z = 72; z < 82; z++) place(ivec3(x, y, z), mx);
  CHECK(nameAt(ivec3(35, 16, 70)) == "moulding_inner_corner_built" && nameAt(ivec3(37, 16, 70)) == "moulding_run_2_8" &&
        nameAt(ivec3(35, 16, 72)) == "moulding_run_2_10" && stable(ivec3(36, 16, 71)));
  CHECK(solidAt(vec3(35.1f, 16.5f, 71.9f)) && solidAt(vec3(36.9f, 16.5f, 70.1f)) && !solidAt(vec3(35.9f, 16.5f, 71.9f)));
  // a block swept along a line (a piece turned its own way) is not one of these
  Layer sw;
  sw.model = (uint16_t)std::max(0, reg.modelId("cornice"));
  sw.texA = sw.texB = (uint16_t)stone;
  Xform sx;
  sx.q[1] = 5000;
  sw.xf = reg.internXform(sx);
  CHECK(!profileLayer(reg, sw));
}

static void testSlopes(Content& c) {
  constexpr float kPi = 3.14159265f;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0 && reg.modelId("wedge") >= 0 && reg.modelId("wedge_half") >= 0 && reg.modelId("wedge_half_top") >= 0);
  if (stone < 0) return;
  CHECK(slopeFitFor(10) == SlopeFit::Layers && slopeFitFor(12.5f) == SlopeFit::Layers && slopeFitFor(14) == SlopeFit::Layers);
  CHECK(slopeFitFor(45) == SlopeFit::Wedges && slopeFitFor(26.57f) == SlopeFit::HalfWedges);
  CHECK(slopeFitFor(30) == SlopeFit::Panels && slopeFitFor(60) == SlopeFit::Panels && slopeFitFor(20) == SlopeFit::Panels);
  Layer mat;
  mat.model = (uint16_t)reg.modelFull;
  mat.texA = mat.texB = (uint16_t)stone;
  using Occ = std::array<uint64_t, 64>;
  using Key = std::tuple<int, int, int>;
  auto solidOf = [&](const std::vector<BuildPiece>& ps) {
    std::map<Key, Occ> m;
    for (const BuildPiece& p : ps) {
      Occ& o = m[std::make_tuple(p.cell.x, p.cell.y, p.cell.z)];
      for (int k = 0; k < p.n; k++) {
        uint64_t a[64];
        reg.occupancy(p.l[k], a);
        for (int w = 0; w < 64; w++) o[(size_t)w] |= a[w];
      }
    }
    return m;
  };
  // whether the 1/16 voxel at height k/16 over (x, z) is solid
  auto solid = [&](const std::map<Key, Occ>& m, float x, float z, int k) {
    const int cx = (int)std::floor(x), cz = (int)std::floor(z), cy = floordiv(k, 16);
    auto it = m.find(std::make_tuple(cx, cy, cz));
    if (it == m.end()) return false;
    const int bx = std::clamp((int)std::floor((x - (float)cx) * 16), 0, 15), bz = std::clamp((int)std::floor((z - (float)cz) * 16), 0, 15);
    const int i = (floormod(k, 16) * 16 + bz) * 16 + bx;
    return ((it->second[(size_t)(i >> 6)] >> (i & 63)) & 1) != 0;
  };
  struct Result {
    float up = 0, down = 0, thinnest = 1e9f;  // the top's worst error above and below the plane, at right angles to it
    float thinAt[3] = {0, 0, 0};              // (where it is thinnest: x, z, the top)
    int holes = 0;
  };
  // the roof's top over each sample (every 1/8 voxel, between the 1/16 grid's lines) against the plane there, and
  // how deep it is solid straight down
  auto measure = [&](const std::vector<BuildPiece>& ps, const SlopeSpec& s, float cosine, const auto& want) {
    Result r;
    const auto m = solidOf(ps);
    for (float x = (float)s.x0 + 1.0f / 32; x < (float)s.x1 + 1; x += 1.0f / 8)
      for (float z = (float)s.z0 + 1.0f / 32; z < (float)s.z1 + 1; z += 1.0f / 8) {
        int k = (s.eaveY + 48) * 16;
        while (k > (s.eaveY - 24) * 16 && !solid(m, x, z, k)) k--;
        if (k <= (s.eaveY - 24) * 16) {
          r.holes++;
          continue;
        }
        const float top = (float)(k + 1) / 16.0f, w = want(x, z);
        r.up = std::max(r.up, (top - w) * cosine);
        r.down = std::max(r.down, (w - top) * cosine);
        // (from just under the plane: turned copies meet in small steps, which a steep roof's vertical crosses
        // slowly)
        const int k0 = std::min(k, (int)std::floor(16.0f * (w - 0.125f / cosine)));
        int d = 0;
        while (solid(m, x, z, k0 - d)) d++;
        const float depth = d ? top - (float)(k0 - d + 1) / 16.0f : 0.0f;
        if (depth < r.thinnest) {
          r.thinnest = depth;
          r.thinAt[0] = x;
          r.thinAt[1] = z;
          r.thinAt[2] = top;
        }
      }
    return r;
  };
  // one plane falling each way, at each pitch: 10 voxels down it, 4 along its ridge. Turned layers sit within 1/64
  // of the plane (each copy placed where its offset's rounding leaves it nearest), so neighbours meet without steps
  float worstOff = 0;
  const ivec3 falls[4] = {ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 0, 1), ivec3(0, 0, -1)};
  for (float pitch : {10.0f, 12.5f, 20.0f, 26.57f, 30.0f, 45.0f, 60.0f, 75.0f})
    for (int thick = 1; thick <= 2; thick++)
      for (const ivec3 f : falls) {
        SlopeSpec s;
        s.x1 = f.x ? 9 : 3;
        s.z1 = f.x ? 3 : 9;
        s.eaveY = 40;
        s.fall = f;
        s.pitch = pitch;
        s.thick = thick;
        s.mat = mat;
        SlopeStats st;
        const std::vector<BuildPiece> ps = fitSlope(reg, s, &st);
        const float a = st.pitch * kPi / 180, tn = std::tan(a), cs = std::cos(a);
        auto want = [&](float x, float z) {  // (in from the eave edge)
          const float d = f.x > 0 ? (float)(s.x1 + 1) - x : f.x < 0 ? x - (float)s.x0 : f.z > 0 ? (float)(s.z1 + 1) - z : z - (float)s.z0;
          return (float)(s.eaveY + 1) + d * tn;
        };
        const Result r = measure(ps, s, cs, want);
        // layers: flat over each column, at the plane over its middle (to 1/32); the others: on the plane, to the
        // 1/16 grid the solid is measured on (turned layers: and their offsets' rounding)
        const float tol = st.fit == SlopeFit::Layers ? (tn * 0.5f + 1.0f / 32) * cs + 0.01f
                          : st.fit == SlopeFit::Panels ? 3.0f / 32 : 1.0f / 16 + 0.01f;
        bool turns = true;
        int turned = 0;
        const int16_t* q0 = nullptr;
        for (const BuildPiece& p : ps)
          for (int k = 0; k < p.n; k++)
            if (p.l[k].xf) {
              turned++;
              const Xform& x = reg.xform(p.l[k].xf);
              if (!q0) q0 = x.q;
              turns = turns && !memcmp(x.q, q0, sizeof x.q);
            }
        worstOff = std::max(worstOff, st.offPlane);
        const bool ok = r.holes == 0 && r.up <= tol && r.down <= tol && st.dropped == 0 && st.offPlane <= 1.0f / 64 &&
                        r.thinnest >= (float)thick - 1.0f / 16 - (st.fit == SlopeFit::Layers || st.fit == SlopeFit::Panels ? tn * 0.5f : 0) &&
                        turns && (st.fit == SlopeFit::Panels) == (turned > 0);
        if (!ok)
          std::printf("  slope %.2f thick %d fall %d %d: fit %d built %.2f layer %d, holes %d up %.3f down %.3f (tol %.3f) thinnest %.3f (at %.3f %.3f top %.3f) dropped %d turns %d off %.4f\n",
                      pitch, thick, f.x, f.z, (int)st.fit, st.pitch, st.layer, r.holes, r.up, r.down, tol, r.thinnest, r.thinAt[0],
                      r.thinAt[1], r.thinAt[2], st.dropped, (int)turns, st.offPlane);
        CHECK(ok);
      }
  std::printf("slopes: turned layers at most %.4f off the plane\n", worstOff);
  // the pitch as built: turned layers in 1/256 turns (30 degrees: 21 of them, 29.53), thicker than the rise across a
  // voxel (straight down) by 2/16
  {
    SlopeSpec s;
    s.x1 = 5;
    s.z1 = 5;
    s.fall = ivec3(1, 0, 0);
    s.pitch = 30;
    s.mat = mat;
    SlopeStats st;
    fitSlope(reg, s, &st);
    CHECK(st.fit == SlopeFit::Panels && std::fabs(st.pitch - 21 * 360.0f / 256) < 1e-3f && st.layer == 10);
  }
  // gables: the ridge along the longer side; both planes meet there with nothing sticking up and nothing missing, an
  // odd width's ridge over its middle column's middle too (two turned wedges, a corner of each at the ridge: past
  // 76.7 degrees one, under it, short of the point). Under the ridge it is no deeper than the planes
  for (float pitch : {10.0f, 20.0f, 26.57f, 30.0f, 45.0f, 50.0f, 60.0f, 70.0f, 75.0f, 80.0f})
    for (int width : {9, 10}) {
      SlopeSpec s;
      s.x1 = 11;
      s.z1 = width - 1;
      s.eaveY = 40;
      s.pitch = pitch;
      s.mat = mat;
      SlopeStats st;
      const std::vector<BuildPiece> ps = fitSlope(reg, s, &st);
      const float a = st.pitch * kPi / 180, tn = std::tan(a), cs = std::cos(a);
      auto want = [&](float, float z) {
        const float d = std::min(z - (float)s.z0, (float)(s.z1 + 1) - z);
        return (float)(s.eaveY + 1) + d * tn;
      };
      const Result r = measure(ps, s, cs, want);
      const float tol = st.fit == SlopeFit::Layers ? (tn * 0.5f + 1.0f / 32) * cs + 0.01f
                        : st.fit == SlopeFit::Panels ? 3.0f / 32 : 1.0f / 16 + 0.01f;
      // (past 76.7 degrees an odd width's ridge falls short of its point: 0.73 voxel at 80)
      const float tolDown = pitch > 76.7f && width % 2 ? 0.75f * cs : tol;
      // nothing hangs under the ridge column's underside (the planes' feet, as deep as the roof)
      int under = 0;
      if (width % 2 && st.fit != SlopeFit::Layers) {
        const auto m = solidOf(ps);
        const int bottom = (int)std::floor(16.0f * ((float)(s.eaveY + 1) + (float)(width / 2) * tn) + 1e-3f) - 16;
        for (float x = (float)s.x0 + 1.0f / 32; x < (float)s.x1 + 1; x += 1.0f / 8)
          for (float z = (float)(width / 2) + 1.0f / 32; z < (float)(width / 2 + 1); z += 1.0f / 8)
            for (int k = bottom - 48; k < bottom; k++) under += solid(m, x, z, k);
      }
      const bool ok = r.holes == 0 && r.up <= tol && r.down <= tolDown && st.dropped == 0 && under == 0;
      if (!ok)
        std::printf("  gable %.2f width %d: fit %d holes %d up %.3f down %.3f (tol %.3f) under the ridge %d dropped %d\n", pitch,
                    width, (int)st.fit, r.holes, r.up, r.down, tol, under, st.dropped);
      CHECK(ok);
    }
  // from Lua, a turned piece says what its transform is (its xf number is this game's own; a host and a visitor
  // compare the transform)
  {
    SlopeSpec s;
    s.x1 = 3;
    s.z1 = 3;
    s.fall = ivec3(1, 0, 0);
    s.pitch = 30;
    s.mat = mat;
    const Layer* turned = nullptr;
    const std::vector<BuildPiece> ps = fitSlope(reg, s, nullptr);
    for (const BuildPiece& p : ps)
      for (int k = 0; k < p.n && !turned; k++)
        if (p.l[k].xf) turned = &p.l[k];
    CHECK(turned != nullptr);
    if (turned) {
      const Xform& x = reg.xform(turned->xf);
      const uint32_t st = reg.internLayers(turned, 1);
      char code[640];
      std::snprintf(code, sizeof code,
                    "local L = game.layers(%u)[1]\n"
                    "local t = assert(L.transform, 'a transform')\n"
                    "assert(L.xf == %u and t.size == %d and t.mirror == false, 'xf, size, mirror')\n"
                    "assert(t.q[1] == %d and t.q[2] == %d and t.q[3] == %d and t.q[4] == %d, 'turn')\n"
                    "assert(t.off[1] == %d and t.off[2] == %d and t.off[3] == %d, 'offset')\n"
                    "assert(t.piece[1] == %d and t.piece[2] == %d and t.piece[3] == %d, 'piece')\n"
                    "assert(game.layers(game.state{tex = 'stone'})[1].transform == nil, 'none')\n",
                    st, turned->xf, x.size, x.q[0], x.q[1], x.q[2], x.q[3], x.off[0], x.off[1], x.off[2], x.piece[0], x.piece[1],
                    x.piece[2]);
      std::string e;
      const bool fine = c.mods.lua.run(code, "test_transform", e);
      if (!fine) std::printf("lua: %s\n", e.c_str());
      CHECK(fine);
    }
  }
}

// Blocks behave like the texture they are made of; a mix like the texture covering most of it, half and half
// like the simpler, more static one. Glowing faces give light of their own average colour.
static void testMaterials(Content& c) {
  Registry& reg = c.reg;
  int stone = reg.textureId("stone"), sand = reg.textureId("sand"), water = reg.textureId("water"), lamp = reg.textureId("lamp_warm"),
      gravel = reg.textureId("gravel"), full = reg.modelFull, stairs = reg.modelId("stairs"), slab = reg.modelId("slab");
  CHECK(stone >= 0 && sand >= 0 && water >= 0 && lamp >= 0 && gravel >= 0 && stairs >= 0 && slab >= 0);
  if (stone < 0 || sand < 0 || water < 0 || lamp < 0 || gravel < 0 || stairs < 0 || slab < 0) return;
  auto phys = [&](uint32_t s) { return reg.state(s).physics; };
  auto mixP = [&](int a, int b, int mode, int p0, int p1, int p2) {
    uint8_t p[4] = {(uint8_t)p0, (uint8_t)p1, (uint8_t)p2, 3};
    return reg.mixed(full, a, b, mode, p);
  };
  // any model made of sand is sand, of water is water
  CHECK(phys(reg.simple(stairs, sand)) == Physics::Powder);
  CHECK(phys(reg.simple(slab, water)) == Physics::Liquid);
  CHECK(reg.state(reg.simple(slab, water)).flags & SF_LIQUID);
  CHECK(!(reg.state(reg.simple(stairs, water)).flags & SF_COLLIDE));
  // the majority decides
  CHECK(phys(mixP(stone, sand, MIX_NOISE, 100, 180, 100)) == Physics::Powder);  // 71% sand
  CHECK(phys(mixP(stone, sand, MIX_NOISE, 100, 70, 100)) == Physics::None);     // 27% sand
  CHECK(phys(mixP(sand, stone, MIX_NOISE, 100, 70, 100)) == Physics::Powder);   // 73% sand (A)
  CHECK(phys(mixP(stone, water, MIX_STRIPES, 100, 200, 0)) == Physics::Liquid);
  // half and half (0.50 on the slider): the simpler, more static texture, whichever is A
  CHECK(phys(mixP(stone, sand, MIX_NOISE, 100, 128, 100)) == Physics::None);
  CHECK(phys(mixP(sand, stone, MIX_NOISE, 100, 127, 100)) == Physics::None);
  CHECK(phys(mixP(water, sand, MIX_NOISE, 100, 128, 100)) == Physics::Powder);  // powder before liquid
  CHECK(phys(mixP(sand, water, MIX_CHECKER, 50, 0, 0)) == Physics::Powder);
  CHECK(phys(mixP(water, stone, MIX_GRADIENT_V, 100, 30, 100)) == Physics::None);
  CHECK(phys(mixP(water, stone, MIX_DITHER, 0, 128, 0)) == Physics::None);
  // luma and tint only recolour A
  CHECK(phys(mixP(stone, water, MIX_LUMA, 0, 255, 0)) == Physics::None);
  // shaped patterns are measured: thin veins stay a minority, a deep top cover is a majority
  {
    Material m;
    m.texA = (uint16_t)stone; m.texB = (uint16_t)sand; m.mix = MIX_VEINS;
    m.p[0] = 100; m.p[1] = 20; m.p[2] = 40;
    float thin = mixShareB(m);
    m.p[1] = 255; m.p[2] = 255;
    float wide = mixShareB(m);
    CHECK(thin > 0.0f && thin < 0.5f && wide > thin);
    m.mix = MIX_TOP; m.p[0] = 255; m.p[1] = 0; m.p[2] = 255;
    CHECK(mixShareB(m) > 0.7f);  // top fully, sides almost fully
    m.p[0] = 30;
    CHECK(mixShareB(m) < 0.35f);
    m.mix = MIX_EDGE; m.p[0] = 0; m.p[1] = 0;
    CHECK(std::fabs(mixShareB(m) - 60.0f / 256.0f) < 0.01f);  // a one texel border
  }
  // the generator's terrain keeps the behaviour of its base material
  WorldGen g;
  GenParams gp;
  g.init(gp, reg);
  CHECK(phys(g.S.snowGrass) == Physics::None);  // snow cover on dirt is dirt
  CHECK(phys(g.S.grass) == Physics::None && phys(g.S.mossStone) == Physics::None && phys(g.S.swampTop) == Physics::None);
  CHECK(phys(g.S.gravelBed) == Physics::Powder && phys(g.S.sandBed) == Physics::Powder);
  for (int i = 0; i < 6; i++) CHECK(phys(g.S.ores[i]) == Physics::None && phys(g.S.stoneVar[i]) == Physics::None);
  // light: a glowing face gives its own average colour times its glow
  const TextureDef& lt = reg.tex(lamp);
  CHECK(lt.glow > 1.0f);
  CHECK(length(lt.emission - lt.albedo * lt.glow) < 1e-4f);
  const BlockState& ls = reg.state(reg.simple(full, lamp));
  CHECK((ls.flags & SF_EMISSIVE) && length(ls.emission - lt.emission) < 1e-4f);
  CHECK(!(reg.state(reg.simple(full, stone)).flags & SF_EMISSIVE));
  // a lamp mixed into stone glows by its share, in the lamp's colour
  uint32_t part = mixP(stone, lamp, MIX_NOISE, 100, 77, 100);  // 30% lamp
  vec3 pe = reg.state(part).emission;
  float sh = reg.material(reg.state(part).mat[0]).shareB;
  CHECK(sh > 0.05f && sh < 0.3f);  // noise at 0.30 covers less than 30% (its values gather near the middle)
  CHECK(length(pe - lt.emission * sh) < 1e-3f);
  // each block of the mix gives the light of its own faces: on average the mix's, but blocks that show little
  // of the lamp give little light
  CHECK(reg.state(part).flags & SF_EMIT_VARIES);
  {
    vec3 sum(0, 0, 0);
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < 400; i++) {
      vec3 e = reg.emissionAt(part, ivec3(i * 7 - 1400, (i % 13) * 5 - 30, i * 3 - 600));
      sum += e;
      lo = std::min(lo, e.x + e.y + e.z);
      hi = std::max(hi, e.x + e.y + e.z);
    }
    vec3 avg = sum / 400.0f, want = reg.state(part).emission;
    float tot = want.x + want.y + want.z;
    CHECK(std::fabs((avg.x + avg.y + avg.z) - tot) < tot * 0.25f);
    CHECK(lo < tot * 0.3f && hi > tot * 2.0f);
  }
  // the light's colour follows the texture: red lamps give red light, blue lamps blue light
  vec3 red = reg.tex(reg.textureId("lamp_red")).emission, blue = reg.tex(reg.textureId("lamp_blue")).emission;
  CHECK(red.x > red.z * 2 && blue.z > blue.x * 2);
}

static void testWorldgen(Content& c) {
  GenParams p;
  p.seed = 4242;
  WorldGen a, b;
  a.init(p, c.reg);
  b.init(p, c.reg);
  std::vector<uint32_t> ca(CS3), cb(CS3);
  bool same = true;
  uint64_t h = 1469598103934665603ull;
  const ivec3 cps[4] = {ivec3(0, 0, 0), ivec3(3, -1, -2), ivec3(-5, 0, 7), ivec3(0, 1, 0)};
  for (const ivec3& cp : cps) {
    a.generate(cp, ca.data());
    b.generate(cp, cb.data());
    same &= ca == cb;
    for (uint32_t s : ca) h = (h ^ s) * 1099511628211ull;
  }
  CHECK(same);
  // regenerating in another order gives the same data (chunk-local generation)
  b.generate(cps[3], cb.data());
  a.generate(cps[0], ca.data());
  b.generate(cps[0], cb.data());
  CHECK(ca == cb);
  std::printf("worldgen hash (seed 4242): %016llx\n", (unsigned long long)h);
}

// ---- fixed check values for the generator's output
// A number for a block state that depends neither on the order states were made in (state ids do: the generator
// makes states as it goes) nor on what other content there is: its layers, by the names of their model and textures.
static uint64_t fnv64(uint64_t h, const void* p, size_t n) {
  const uint8_t* b = (const uint8_t*)p;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
  return h;
}
struct StateSigs {
  const Registry& reg;
  std::unordered_map<uint32_t, uint64_t> sigs;
  uint32_t last = 0;
  uint64_t lastSig = 0;  // air
  explicit StateSigs(const Registry& r) : reg(r) {}
  uint64_t of(uint32_t st) {
    if (st == last) return lastSig;
    last = st;
    if (!st) return lastSig = 0;
    auto it = sigs.find(st);
    if (it != sigs.end()) return lastSig = it->second;
    const BlockState& b = reg.state(st);
    uint64_t h = 1469598103934665603ull;
    const uint8_t head[2] = {b.n, (uint8_t)b.fixed};
    h = fnv64(h, head, sizeof head);
    for (int i = 0; i < b.n; i++) {
      const Layer& L = b.l[i];
      const std::string& m = reg.model(L.model).name;
      const std::string& ta = reg.tex(L.texA).name;
      const std::string& tb = reg.tex(L.texB).name;
      h = fnv64(h, m.c_str(), m.size() + 1);
      h = fnv64(h, ta.c_str(), ta.size() + 1);
      h = fnv64(h, tb.c_str(), tb.size() + 1);
      const uint8_t tail[6] = {L.rot, L.mix, L.p[0], L.p[1], L.p[2], L.p[3]};
      h = fnv64(h, tail, sizeof tail);
      if (L.xf) h = fnv64(h, &reg.xform(L.xf), sizeof(Xform));
    }
    sigs.emplace(st, h);
    return lastSig = h;
  }
  uint64_t chunk(uint64_t h, const uint32_t* cells) {
    for (int i = 0; i < CS3; i++) h = (h ^ of(cells[i])) * 1099511628211ull;
    return h;
  }
};

// The world a seed makes must stay the world it makes: saved worlds keep only their edits, and players in one game
// each make the chunks themselves. These numbers are the generator's output today, for the default world, for each
// biome alone (ground, plants and trees) and for one structure of each kind. A change to the generator that is meant
// changes them here, in the same commit; any other difference is a mistake.
static void testWorldgenGolden(Content& c) {
  static const uint64_t kDefault = 0xf30c6a73272cb938ull;
  static const uint64_t kBiome[kLandBiomeCount] = {
      0x029fd53ef56f532bull, 0xe6978082aabe7847ull, 0x5cf8fce03dca3899ull, 0x7484d699eb03a41bull,
      0x8c24fcb95580501dull, 0x5c122d61d4cf0debull, 0x787105105dc9e83aull, 0x0d0038342ec8a51cull,
      0x997221ac3ba66166ull, 0x3ebdfd2c74c80b32ull, 0x26261b1e4592d67dull, 0x55f479b21d8123b1ull};
  static const uint64_t kStructure[5] = {  // house, tower, ruin, well, stilt hut
      0x5778a8ed62b9386cull, 0xa6bc925cecb505a2ull, 0x5ae3e45f135b71a6ull, 0x1ffa9fa298db7ba1ull, 0x28af9de8df4d85e7ull};
  static const char* kStructNames[5] = {"house", "tower", "ruin", "well", "stilt hut"};
  StateSigs sigs(c.reg);
  std::vector<uint32_t> cells(CS3);
  const uint64_t h0 = 1469598103934665603ull;
  bool ok = true;
  // the default world: the chunks of testWorldgen, and the ground with what stands on it at three places
  auto ground = [&](const WorldGen& g, uint64_t h, int* nonAir = nullptr) {
    static const int kAt[3][2] = {{0, 0}, {5, -3}, {-7, 4}};
    for (const auto& at : kAt) {
      const int cy = floordiv((int)std::floor(g.column(at[0] * CS + CS / 2, at[1] * CS + CS / 2).height), CS);
      for (int dy = -1; dy <= 2; dy++) {
        g.generate(ivec3(at[0], cy + dy, at[1]), cells.data());
        h = sigs.chunk(h, cells.data());
        if (nonAir)
          for (uint32_t s : cells) *nonAir += s != 0;
      }
    }
    return h;
  };
  GenParams p;
  p.seed = 4242;
  uint64_t hDefault = h0;
  {
    WorldGen g;
    g.init(p, c.reg);
    const ivec3 cps[4] = {ivec3(0, 0, 0), ivec3(3, -1, -2), ivec3(-5, 0, 7), ivec3(0, 1, 0)};
    for (const ivec3& cp : cps) {
      g.generate(cp, cells.data());
      hDefault = sigs.chunk(hDefault, cells.data());
    }
    hDefault = ground(g, hDefault);
    CHECK(hDefault == kDefault);
    ok &= hDefault == kDefault;
  }
  // each biome alone
  uint64_t hBiome[kLandBiomeCount];
  for (int i = 0; i < kLandBiomeCount; i++) {
    GenParams pb = p;
    pb.biome = kLandBiomes[i];
    WorldGen g;
    g.init(pb, c.reg);
    int nonAir = 0;
    hBiome[i] = ground(g, h0, &nonAir);
    CHECK(nonAir > 3 * CS3);  // (the places hold ground)
    CHECK(hBiome[i] == kBiome[i]);
    ok &= hBiome[i] == kBiome[i];
  }
  // one structure of each kind: the first of its kind in the regions around the origin, every chunk it reaches
  // (stilt huts stand in swamps and jungles: those from a world that is all swamp)
  uint64_t hStruct[5] = {0, 0, 0, 0, 0};
  bool found[5] = {false, false, false, false, false};
  for (int pass = 0; pass < 2; pass++) {
    GenParams ps = p;
    if (pass == 1) ps.biome = B_SWAMP;
    WorldGen g;
    g.init(ps, c.reg);
    WorldGen::StructPlan P;
    for (int rz = -12; rz < 12; rz++)
      for (int rx = -12; rx < 12; rx++) {
        if (!g.structurePlan(rx, rz, P) || P.kind < 1 || P.kind > 5 || found[P.kind - 1]) continue;
        if ((P.kind == 5) != (pass == 1)) continue;
        found[P.kind - 1] = true;
        const int top = P.floorY + P.stories * P.storyH + std::max(P.w, P.d) / 2 + 12;
        uint64_t h = h0;
        const int head[8] = {P.x0, P.z0, P.w, P.d, P.floorY, P.footY, P.stories, P.style};
        h = fnv64(h, head, sizeof head);
        for (int cy = floordiv(P.footY - 2, CS); cy <= floordiv(top, CS); cy++)
          for (int cz = floordiv(P.z0 - 4, CS); cz <= floordiv(P.z0 + P.d + 3, CS); cz++)
            for (int cx = floordiv(P.x0 - 4, CS); cx <= floordiv(P.x0 + P.w + 3, CS); cx++) {
              g.generate(ivec3(cx, cy, cz), cells.data());
              h = sigs.chunk(h, cells.data());
            }
        hStruct[P.kind - 1] = h;
      }
  }
  for (int k = 0; k < 5; k++) {
    CHECK(found[k]);
    CHECK(hStruct[k] == kStructure[k]);
    ok &= found[k] && hStruct[k] == kStructure[k];
  }
  if (!ok) {
    // the generator's output is not what it was: the values it has now (see the comment above)
    std::printf("generator check values now:\n  static const uint64_t kDefault = 0x%016llxull;\n  static const uint64_t kBiome[kLandBiomeCount] = {",
                (unsigned long long)hDefault);
    for (int i = 0; i < kLandBiomeCount; i++)
      std::printf("%s0x%016llxull%s", i % 4 == 0 ? "\n      " : " ", (unsigned long long)hBiome[i], i == kLandBiomeCount - 1 ? "" : ",");
    std::printf("};\n  static const uint64_t kStructure[5] = {  // house, tower, ruin, well, stilt hut\n      ");
    for (int k = 0; k < 5; k++) std::printf("0x%016llxull%s", (unsigned long long)hStruct[k], k == 4 ? "" : ", ");
    std::printf("};\n");
    for (int i = 0; i < kLandBiomeCount; i++)
      if (hBiome[i] != kBiome[i]) std::printf("  differs: %s\n", kBiomeNames[kLandBiomes[i]]);
    for (int k = 0; k < 5; k++)
      if (hStruct[k] != kStructure[k]) std::printf("  differs: %s\n", kStructNames[k]);
  }
}

// World creator settings: the sea level moves the water and not the land; flatness, land and one biome come from
// sliders (no preset is a rule of its own); worlds saved before keep their land.
static void testGenSettings(Content& c) {
  auto colH = [&](const GenParams& p, int n, std::vector<ColumnInfo>& out) {
    WorldGen g;
    g.init(p, c.reg);
    out.clear();
    for (int i = 0; i < n; i++)
      for (int j = 0; j < n; j++) out.push_back(g.column((i - n / 2) * 97, (j - n / 2) * 89));
    return g.seaLevelVox();
  };
  std::vector<ColumnInfo> a, b;
  GenParams p0;
  p0.seed = 99;
  GenParams p1 = p0;
  p1.seaLevel = 20;
  int sa = colH(p0, 40, a), sb = colH(p1, 40, b);
  CHECK(sb - sa == 60);
  int same = 0, dry = 0, flooded = 0;
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i].river > 0 || b[i].river > 0) continue;
    same += a[i].height == b[i].height;
    dry++;
    flooded += a[i].height > sa + 1 && a[i].height < sb - 1;
  }
  CHECK(dry > 1000 && same == dry);  // the land stays where it is
  CHECK(flooded > 20);               // and the water rises over the low parts of it
  {
    // the water really is there in the chunks: a column that was land at sea level 0 is under water at 20
    WorldGen g;
    g.init(p1, c.reg);
    bool found = false, wet = false;
    std::vector<uint32_t> out(CS3);
    for (size_t i = 0; i < a.size() && !found; i++) {
      if (a[i].river > 0 || !(a[i].height > sa + 6 && a[i].height < sb - 6)) continue;
      int n = 40, x = ((int)(i / n) - n / 2) * 97, z = ((int)(i % n) - n / 2) * 89, y = sb;
      ivec3 cp(floordiv(x, CS), floordiv(y, CS), floordiv(z, CS));
      g.generate(cp, out.data());
      found = true;
      wet = out[cidx(x - cp.x * CS, y - cp.y * CS, z - cp.z * CS)] == g.S.water;
    }
    CHECK(found && wet);
  }
  // a world saved before keeps its land (it sat at its sea level then): the same land, raised with its water
  {
    GenParams old;
    old.fromJson(Json::parse("{\"seed\":\"99\",\"preset\":0,\"seaLevel\":10}"));
    CHECK(old.datum == 10 && old.seaLevel == 10);
    std::vector<ColumnInfo> o;
    colH(old, 40, o);
    int ok = 0;
    for (size_t i = 0; i < a.size(); i++) ok += std::fabs(o[i].height - (a[i].height + 30)) < 0.01f;
    CHECK(ok == (int)a.size());
    GenParams oldFlat, oldIsl;
    oldFlat.fromJson(Json::parse("{\"seed\":\"5\",\"preset\":4,\"trees\":1}"));
    CHECK(oldFlat.flatness == 1 && oldFlat.biome == B_PLAINS && oldFlat.trees == 0 && oldFlat.rivers == 0);
    oldIsl.fromJson(Json::parse("{\"seed\":\"5\",\"preset\":2,\"seaLevel\":10}"));
    CHECK(oldIsl.land == -0.35f && oldIsl.datum == 10);
    GenParams round;
    round.fromJson(oldFlat.toJson());
    CHECK(round.flatness == 1 && round.datum == 0 && round.biome == B_PLAINS);
  }
  // flat: the preset only sets sliders; the ground is flat at its height (the top voxel at 4 m: y = 12)
  {
    GenParams f;
    f.seed = 5;
    f.applyPreset(4);
    std::vector<ColumnInfo> o;
    colH(f, 30, o);
    int flat = 0;
    for (auto& ci : o) flat += ci.height == 12.5f && ci.biome == B_PLAINS;
    CHECK(flat == (int)o.size());
    WorldGen g;
    g.init(f, c.reg);
    std::vector<uint32_t> out(CS3);
    g.generate(ivec3(0, 0, 0), out.data());
    int top = 0;
    for (int z = 0; z < CS; z++)
      for (int x = 0; x < CS; x++) top += out[cidx(x, 12, z)] == g.S.grass && out[cidx(x, 13, z)] == 0;
    CHECK(top == CS2);
    // rivers, trees and plants on it, when asked for
    f.rivers = 2;
    colH(f, 60, o);
    int low = 0, level = 0;
    for (auto& ci : o) { low += ci.height < 0; level += ci.height == 12.5f; }
    CHECK(low > 0 && level > (int)o.size() / 2);
  }
  // one biome for all the land; the sea and the shores stay
  {
    GenParams d = p0;
    d.biome = B_DESERT;
    std::vector<ColumnInfo> o;
    colH(d, 40, o);
    int land = 0, desert = 0;
    for (auto& ci : o) {
      if (ci.biome == B_OCEAN || ci.biome == B_DEEP_OCEAN || ci.biome == B_RIVER || ci.biome == B_BEACH) continue;
      land++;
      desert += ci.biome == B_DESERT;
    }
    CHECK(land > 100 && desert == land);
  }
  // more land, or more sea
  {
    GenParams l = p0;
    l.land = 0.5f;
    std::vector<ColumnInfo> o;
    colH(l, 40, o);
    int above0 = 0, above1 = 0;
    for (size_t i = 0; i < o.size(); i++) { above0 += a[i].height > sa; above1 += o[i].height > sa; }
    CHECK(above1 > above0);
  }
}

// The turned and sized copies of small things: each fits its cell, stands on (or hangs from) its face, and every
// set has copies; big blocks have their foot; the same tables come out every time (every device makes the same)
static void testDecoVariants(Content& c) {
  GenParams p;
  p.seed = 31;
  WorldGen g;
  g.init(p, c.reg);
  double t0 = now();
  const WorldGen::Deco& D = g.deco();
  std::printf("deco tables: %.1f ms\n", (now() - t0) * 1000);
  Registry& reg = c.reg;
  std::vector<const WorldGen::Variants*> all = {&D.tuft, &D.tuftDry, &D.tallGrass, &D.sprout, &D.deadBush, &D.mushRed,
      &D.mushBrown, &D.mushCluster, &D.pebbles, &D.pebblesStone, &D.stones, &D.stonesSand, &D.reed, &D.lily,
      &D.seagrass, &D.bushJungle, &D.bushLeaves, &D.litter, &D.petals, &D.moss, &D.crystal, &D.coneUp,
      &D.coneUpPale, &D.coneDown, &D.coneDownPale};
  for (int i = 0; i < 6; i++) { all.push_back(&D.flower[i]); all.push_back(&D.flowerPair[i]); }
  for (int i = 0; i < 3; i++) all.push_back(&D.twig[i]);
  int empty = 0, bad = 0, turned = 0, sized = 0, total = 0;
  for (const auto* v : all) {
    empty += v->states.empty();
    for (uint32_t st : v->states) {
      total++;
      const BlockState& bs = reg.state(st);
      bool hang = v == &D.coneDown || v == &D.coneDownPale;
      if (!bs.contact[hang ? 2 : 3] && bs.bonds) bad++;  // (loose matter, gravel, holds on to nothing)
      for (int i = 0; i < bs.n; i++) {
        ivec3 lo, hi;
        reg.blockCells(bs.l[i], lo, hi);
        if (lo != ivec3(0, 0, 0) || hi != ivec3(0, 0, 0)) bad++;
        if (bs.l[i].xf) {
          const Xform& x = reg.xform(bs.l[i].xf);
          turned += x.q[3] != 32767;
          sized += x.size != 16;
        }
      }
    }
  }
  std::printf("deco variants: %d in %d sets (%d turned, %d sized)\n", total, (int)all.size(), turned, sized);
  CHECK(empty == 0);
  CHECK(D.mushCluster.states.size() >= 12 && D.flowerPair[0].states.size() >= 6);
  CHECK(bad == 0);
  CHECK(turned > total / 2 && sized > total / 2);
  for (const auto* set : {&D.toadRed, &D.toadBrown, &D.rocks, &D.rocksSand, &D.rocksRed}) {
    CHECK(set->size() == 8);
    const bool tall = set == &D.toadRed || set == &D.toadBrown;
    for (const auto& B : *set) {
      bool foot = false;
      int above = 0;
      for (auto& pc : B.pieces) {
        foot |= pc.first == ivec3(0, 0, 0);
        above += pc.first.y > 0;
      }
      CHECK(foot && B.pieces.size() > 4 && (above > 0 || !tall));
    }
  }
  // the foot of a giant mushroom stands on the ground
  const auto& toad = D.toadRed[0];
  for (auto& pc : toad.pieces)
    if (pc.first == ivec3(0, 0, 0)) CHECK(reg.state(pc.second).contact[3] != 0);
  // the same again (another generator for the same world, after the first)
  WorldGen g2;
  g2.init(p, c.reg);
  const WorldGen::Deco& D2 = g2.deco();
  CHECK(D2.tuft.states == D.tuft.states && D2.mushCluster.states == D.mushCluster.states && D2.toadRed[3].pieces == D.toadRed[3].pieces);
}

// Nothing the generator makes hangs in the air: every tree, root, plant, house and rock is held by the ground
// (or floats on water). Generates a block of chunks around one spot of each biome and around a few structures,
// then looks for pieces that touch nothing.
static void testNoFloating(Content& c) {
  GenParams p;
  p.seed = 777;
  if (const char* fs = std::getenv("TRIVOX_FLOAT_SEED")) p.seed = std::atoll(fs);  // scanning other worlds
  WorldGen g;
  g.init(p, c.reg);
  const Registry& reg = c.reg;
  struct Spot { std::string what; int x, z; };
  std::vector<Spot> spots;
  const Biome want[] = {B_BEACH, B_FOREST, B_JUNGLE, B_SAVANNA, B_DESERT, B_TAIGA, B_SWAMP, B_BIRCH, B_BLOSSOM, B_PLAINS, B_SNOWY};
  for (Biome b : want) {
    bool got = false;
    for (int r = 0; r < 120 && !got; r++)
      for (int k = 0; k < 8 * r + 1 && !got; k++) {
        // spiral-ish search outward
        int x = (int)((r * 160) * std::cos(k * 6.2831853 / (8 * r + 1))), z = (int)((r * 160) * std::sin(k * 6.2831853 / (8 * r + 1)));
        ColumnInfo ci = g.column(x, z);
        if (ci.biome == b && ci.height > g.seaLevelVox() + 3) { spots.push_back({kBiomeNames[b], x, z}); got = true; }
      }
  }
  int structs = 0;
  for (int rz = -6; rz <= 6 && structs < 5; rz++)
    for (int rx = -6; rx <= 6 && structs < 5; rx++) {
      WorldGen::StructPlan sp;
      if (!g.structurePlan(rx, rz, sp) || sp.kind == 0) continue;
      spots.push_back({"structure " + std::to_string(sp.kind), sp.x0 + sp.w / 2, sp.z0 + sp.d / 2});
      if (std::getenv("TRIVOX_FLOAT_DEBUG"))
        std::printf("  plan kind %d x0 %d z0 %d w %d d %d floor %d style %d\n", sp.kind, sp.x0, sp.z0, sp.w, sp.d, sp.floorY, sp.style);
      structs++;
    }
  if (const char* one = std::getenv("TRIVOX_SPOT")) {  // "x,z": only the area around that spot (debugging)
    int x = 0, z = 0;
    if (std::sscanf(one, "%d,%d", &x, &z) == 2) spots.assign(1, Spot{"spot", x, z});
  }
  CHECK(spots.size() >= 1);
  if (std::getenv("TRIVOX_FLOAT_DEBUG"))
    for (const Spot& sp : spots) std::printf("  spot %s at %d %d (surface %d)\n", sp.what.c_str(), sp.x, sp.z, g.surfaceY(sp.x, sp.z));
  int floating = 0, total = 0;
  double t0 = now();
  for (const Spot& sp : spots) {
    int sy = g.surfaceY(sp.x, sp.z);
    ivec3 c0(floordiv(sp.x, CS) - 1, floordiv(sy - 48, CS), floordiv(sp.z, CS) - 1);
    ivec3 nc(3, 6, 3);
    ivec3 dims = nc * CS;
    std::vector<uint32_t> cells((size_t)dims.x * dims.y * dims.z), ch(CS3);
    for (int cy = 0; cy < nc.y; cy++)
      for (int cz = 0; cz < nc.z; cz++)
        for (int cx = 0; cx < nc.x; cx++) {
          g.generate(c0 + ivec3(cx, cy, cz), ch.data());
          for (int y = 0; y < CS; y++)
            for (int z = 0; z < CS; z++)
              for (int x = 0; x < CS; x++)
                cells[((size_t)(cy * CS + y) * dims.z + (cz * CS + z)) * dims.x + (cx * CS + x)] = ch[cidx(x, y, z)];
        }
    if (const char* ft = std::getenv("TRIVOX_FIND")) {
      // the highest cell with this texture in the area (to aim screenshots)
      int best = -1;
      for (size_t i = 0; i < cells.size(); i++) {
        if (!cells[i]) continue;
        const BlockState& t = reg.state(cells[i]);
        bool match = std::string(ft) == "wedge2" ? (t.n == 2 && reg.model(t.l[0].model).name == "wedge" && reg.model(t.l[1].model).name == "wedge")
                                                 : (t.n && reg.tex(t.l[0].texA).name == ft);
        if (match && (best < 0 || (int)(i / ((size_t)dims.x * dims.z)) > best / (dims.x * dims.z))) best = (int)i;
      }
      if (best >= 0) {
        ivec3 q((int)(best % dims.x), (int)(best / (dims.x * dims.z)), (int)((best / dims.x) % dims.z));
        ivec3 wq = c0 * CS + q;
        std::printf("  found %s near %s at %d %d %d\n", ft, sp.what.c_str(), wq.x, wq.y, wq.z);
      }
    }
    std::vector<LoosePiece> pieces;
    findLoosePieces(reg, cells.data(), dims, 20000, pieces);
    if (const char* dc = std::getenv("TRIVOX_CELLS")) {
      // "x,y,z;x,y,z": print those cells (world coordinates) when they are in this area
      std::string list = dc;
      size_t p0 = 0;
      while (p0 < list.size()) {
        size_t p1 = list.find(';', p0);
        if (p1 == std::string::npos) p1 = list.size();
        int wx, wy, wz;
        if (std::sscanf(list.substr(p0, p1 - p0).c_str(), "%d,%d,%d", &wx, &wy, &wz) == 3) {
          ivec3 q = ivec3(wx, wy, wz) - c0 * CS;
          if (q.x >= 0 && q.y >= 0 && q.z >= 0 && q.x < dims.x && q.y < dims.y && q.z < dims.z) {
            const BlockState& t = reg.state(cells[((size_t)q.y * dims.z + q.z) * dims.x + q.x]);
            std::printf("  cell %d %d %d:", wx, wy, wz);
            for (int i = 0; i < t.n; i++) std::printf(" %s/%s@%d", reg.model(t.l[i].model).name.c_str(), reg.tex(t.l[i].texA).name.c_str(), t.l[i].rot);
            std::printf("  contacts %04x %04x %04x %04x %04x %04x\n", t.contact[0], t.contact[1], t.contact[2], t.contact[3], t.contact[4], t.contact[5]);
          }
        }
        p0 = p1 + 1;
      }
    }
    int here = 0;
    for (const LoosePiece& lp : pieces) {
      if (lp.boundary) continue;
      here++;
      if (here <= 4) {
        const BlockState& s = reg.state(cells[((size_t)lp.cell.y * dims.z + lp.cell.z) * dims.x + lp.cell.x]);
        std::string desc;
        for (int i = 0; i < s.n; i++) desc += (i ? "+" : "") + reg.model(s.l[i].model).name + "/" + reg.tex(s.l[i].texA).name;
        ivec3 wpos = c0 * CS + lp.cell;
        std::printf("  floating near %s: %d cells at %d %d %d (%s)\n", sp.what.c_str(), lp.size, wpos.x, wpos.y, wpos.z, desc.c_str());
        if (std::getenv("TRIVOX_FLOAT_DEBUG"))
          for (int i = 0; i < s.n; i++) {
            Layer one = s.l[i];
            const BlockState& ls = reg.state(const_cast<Registry&>(reg).internLayers(&one, 1));
            std::printf("    layer %d rot %d contacts %04x %04x %04x %04x %04x %04x\n", i, s.l[i].rot, ls.contact[0], ls.contact[1], ls.contact[2], ls.contact[3], ls.contact[4], ls.contact[5]);
          }
        if (std::getenv("TRIVOX_FLOAT_DEBUG"))
          for (int f = 0; f < 6; f++) {
            ivec3 q = lp.cell + DIRS[f];
            if (q.x < 0 || q.y < 0 || q.z < 0 || q.x >= dims.x || q.y >= dims.y || q.z >= dims.z) continue;
            uint32_t qs = cells[((size_t)q.y * dims.z + q.z) * dims.x + q.x];
            const BlockState& t = reg.state(qs);
            std::string nd;
            for (int i = 0; i < t.n; i++) nd += (i ? "+" : "") + reg.model(t.l[i].model).name + "/" + reg.tex(t.l[i].texA).name + "@" + std::to_string(t.l[i].rot);
            std::printf("      f%d: %s  bonds %d  my %04x their %04x\n", f, qs ? nd.c_str() : "air", t.bonds, s.contact[f], t.contact[f ^ 1]);
          }
      }
    }
    floating += here;
    total += (int)pieces.size();
  }
  std::printf("floating pieces: %d in %zu areas (%.1f s)\n", floating, spots.size(), now() - t0);
  CHECK(floating == 0);
}

// streams a small flat world around the origin
static bool loadAround(World& w, vec3 c) {
  double t0 = now();
  while (now() - t0 < 20) {
    w.update(c, 2, 2);
    g_jobs.runMainQueue(0.05);
    ivec3 cc((int)std::floor(c.x / CS), (int)std::floor(c.y / CS), (int)std::floor(c.z / CS));
    bool all = true;
    for (int dz = -1; dz <= 1; dz++)
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) all &= w.chunkReady(cc + ivec3(dx, dy, dz));
    if (all) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

// The chunks the world loads around the player come in whole groups of 2 x 2 columns, as chunks are drawn by groups
// of 2 x 2 x 2 (LodManager::chunkVisible), and every one of them can be meshed: one at the edge waits for no neighbour
// that will not come (before, the outermost ring was loaded but never meshed, and a group cut by the edge was
// loaded for nothing). At distance 3 and 5 (the default), from places in chunks of either parity.
static void testStreaming(Content& c, const std::string& tmp) {
  GenParams p;
  p.seed = 4242;
  int n = 0;
  for (int R : {3, 5})
    for (vec3 at : {vec3(16, 40, 16), vec3(48, 40, -16)}) {
      const int vR = std::max(3, R / 2);
      World w(c.reg);
      w.init(p, pathJoin(tmp, "streamworld" + std::to_string(n++)));
      double t0 = now();
      size_t last = 0;
      int still = 0;
      while (now() - t0 < 60) {
        w.update(at, R, vR);
        g_jobs.runMainQueue(0.02);
        const size_t k = w.loadedCount();
        still = w.pendingGeneration() == 0 && k == last ? still + 1 : 0;
        last = k;
        if (still > 5) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      CHECK(still > 5);
      const ivec3 pc(ifloor(at.x) >> CS_BITS, ifloor(at.y) >> CS_BITS, ifloor(at.z) >> CS_BITS);
      std::unordered_set<ivec3, IVec3Hash> loaded;
      std::set<std::pair<int, int>> cols;
      for (auto& ch : w.loadedChunks()) {
        loaded.insert(ch->pos);
        cols.insert({ch->pos.x, ch->pos.z});
      }
      bool whole = true, near = true, settled = true, soon = true;
      for (auto& col : cols) {
        const int gx = col.first >> 1, gz = col.second >> 1;
        for (int k = 0; k < 4; k++) whole &= cols.count({2 * gx + (k & 1), 2 * gz + (k >> 1)}) > 0;
      }
      for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) near &= cols.count({pc.x + dx, pc.z + dz}) > 0;
      // (in every column at least the chunks from vR under the player's to vR over it)
      int edge = 0;
      ivec3 edgeChunk(INT32_MIN, 0, 0);
      for (auto& col : cols)
        for (int cy = pc.y - vR; cy <= pc.y + vR; cy++) {
          const ivec3 cc(col.first, cy, col.second);
          settled &= loaded.count(cc) && w.neighborsSettled(cc);
          soon &= w.meshSoon(cc);
          if (!cols.count({col.first + 1, col.second})) {
            edge++;
            if (cy == pc.y) edgeChunk = cc;
          }
        }
      // not the chunks past the edge
      const ivec3 out(pc.x + R + 3, pc.y, pc.z);
      CHECK(!w.meshSoon(out));
      int disc = 0;
      for (int dz = -R; dz <= R; dz++)
        for (int dx = -R; dx <= R; dx++) disc += dx * dx + dz * dz <= R * R;
      std::printf("streaming: distance %d from (%g %g): %zu columns (a circle of chunks: %d), %zu chunks, %d at the edge\n", R,
                  at.x, at.z, cols.size(), disc, loaded.size(), edge);
      CHECK(whole);
      CHECK(near);
      CHECK(settled);
      CHECK(soon);
      CHECK(std::abs((int)cols.size() - disc) <= disc * 15 / 100);
      // the mesher sees a chunk at the edge go on as its own edge where its neighbour is not loaded
      CHECK(edgeChunk.x != INT32_MIN);
      if (edgeChunk.x != INT32_MIN) {
        std::vector<uint32_t> cells((size_t)PAD * PAD * PAD);
        w.snapshot(edgeChunk, cells.data());
        bool same = true;
        for (int y = 0; y < CS; y++)
          for (int z = 0; z < CS; z++) same &= cells[pidx(CS, y, z)] == cells[pidx(CS - 1, y, z)];
        CHECK(same);
      }
    }
}

static int groundY(World& w, int x, int z) {
  for (int y = 40; y > -40; y--)
    if (w.get(x, y, z) && (w.reg().state(w.get(x, y, z)).flags & SF_COLLIDE)) return y;
  return -100;
}

// a save written before the corner models were retired loads them as two layers of the models that build them
// What trees cost a phone: the leaf and wood faces a forest shows (each is drawn and gets its own light). Generates
// a block of chunks around one spot of each wooded biome and counts the faces of leaves and bark that are not hidden
// by what is next to them; the crowns must stay within a budget per area.
static void testTreeCost(Content& c) {
  GenParams p;
  p.seed = 777;
  WorldGen g;
  g.init(p, c.reg);
  const Registry& reg = c.reg;
  auto texIs = [&](int t, const char* pre) { return t >= 0 && reg.tex(t).name.rfind(pre, 0) == 0; };
  const Biome want[] = {B_FOREST, B_JUNGLE, B_TAIGA, B_BIRCH, B_BLOSSOM, B_SAVANNA, B_SWAMP};
  long totalFaces = 0;
  int areas = 0;
  for (Biome b : want) {
    int sx = 0, sz = 0;
    bool got = false;
    for (int r = 0; r < 120 && !got; r++)
      for (int k = 0; k < 8 * r + 1 && !got; k++) {
        int x = (int)((r * 160) * std::cos(k * 6.2831853 / (8 * r + 1))), z = (int)((r * 160) * std::sin(k * 6.2831853 / (8 * r + 1)));
        ColumnInfo ci = g.column(x, z);
        if (ci.biome == b && ci.height > g.seaLevelVox() + 3) { sx = x; sz = z; got = true; }
      }
    if (!got) continue;
    int sy = g.surfaceY(sx, sz);
    ivec3 c0(floordiv(sx, CS) - 1, floordiv(sy - 16, CS), floordiv(sz, CS) - 1);
    ivec3 nc(3, 4, 3), dims = nc * CS;
    std::vector<uint32_t> cells((size_t)dims.x * dims.y * dims.z), ch(CS3);
    for (int cy = 0; cy < nc.y; cy++)
      for (int cz = 0; cz < nc.z; cz++)
        for (int cx = 0; cx < nc.x; cx++) {
          g.generate(c0 + ivec3(cx, cy, cz), ch.data());
          for (int y = 0; y < CS; y++)
            for (int z = 0; z < CS; z++)
              for (int x = 0; x < CS; x++) cells[((size_t)(cy * CS + y) * dims.z + (cz * CS + z)) * dims.x + (cx * CS + x)] = ch[cidx(x, y, z)];
        }
    long leafCells = 0, leafFaces = 0, woodFaces = 0;
    for (int y = 0; y < dims.y; y++)
      for (int z = 0; z < dims.z; z++)
        for (int x = 0; x < dims.x; x++) {
          uint32_t s = cells[((size_t)y * dims.z + z) * dims.x + x];
          if (!s) continue;
          const BlockState& bs = reg.state(s);
          bool leaf = false, wood = false;
          for (int i = 0; i < bs.n; i++) {
            leaf |= texIs(bs.l[i].texA, "leaves") || texIs(bs.l[i].texA, "blossom") || texIs(bs.l[i].texA, "palm_leaf");
            wood |= texIs(bs.l[i].texA, "bark");
          }
          if (!leaf && !wood) continue;
          leafCells += leaf;
          for (int f = 0; f < 6; f++) {
            ivec3 q = ivec3(x, y, z) + DIRS[f];
            uint32_t nb = (q.x < 0 || q.y < 0 || q.z < 0 || q.x >= dims.x || q.y >= dims.y || q.z >= dims.z) ? 0 : cells[((size_t)q.y * dims.z + q.z) * dims.x + q.x];
            if (nb == s) continue;
            if (hiddenBy(reg, nb, f, bs.l[0].texA, 1)) continue;
            (leaf ? leafFaces : woodFaces)++;
          }
        }
    std::printf("trees in %s: %ld leaf blocks, %ld leaf faces, %ld wood faces (%d x %d blocks)\n", kBiomeNames[b], leafCells, leafFaces, woodFaces, dims.x, dims.z);
    totalFaces += leafFaces + woodFaces;
    areas++;
  }
  CHECK(areas >= 5);
  std::printf("tree faces: %ld in %d areas\n", totalFaces, areas);
  // the solid leaf blobs the leafy branches replaced showed 354k faces here: no more than that
  CHECK(totalFaces < 354000);
}

// Colours on blocks, the forms: every mode's one-line form matches the mode as image editors have it, over a grid of
// texels, colours, amounts and texture averages; Paint gives a texture the picked colour; the words and the halves
static void testPaint() {
  const vec3 means[] = {{0.5f, 0.5f, 0.5f}, {0.62f, 0.41f, 0.22f}, {0.15f, 0.3f, 0.12f}, {0.9f, 0.88f, 0.8f}};
  const uint32_t cols[] = {0xc03020u, 0x2040e0u, 0xffffffu, 0x000000u, 0x80c040u, 0x7f7f7fu, 0xe0b010u};
  const int amounts[] = {255, 191, 128, 1};
  float worst = 0;
  int worstMode = 0;
  for (int mode = PAINT_PAINT; mode < PAINT_COUNT; mode++)
    for (uint32_t c : cols)
      for (int amt : amounts)
        for (vec3 mean : means) {
          Paint p = Paint::of(c, mode, amt);
          PaintForm f = paintForm(p, mean);
          for (int r = 0; r <= 4; r++)
            for (int g = 0; g <= 4; g++)
              for (int b = 0; b <= 4; b++) {
                vec3 t(r * 0.25f, g * 0.25f, b * 0.25f);
                vec3 a = f.apply(t), e = paintReference(p, t, mean);
                float d = std::max(std::fabs(a.x - e.x), std::max(std::fabs(a.y - e.y), std::fabs(a.z - e.z)));
                if (d > worst) { worst = d; worstMode = mode; }
              }
        }
  CHECK(worst < 1e-4f);
  if (worst >= 1e-4f) std::printf("  paint form: %s off by %g\n", kPaintModeNames[worstMode], worst);

  // none, and an amount of 0, leave a texel as it is
  CHECK(paintForm(Paint(), vec3(0.5f, 0.5f, 0.5f)).identity());
  CHECK(paintForm(Paint::of(0xc03020u, PAINT_MULTIPLY, 0), vec3(0.5f, 0.5f, 0.5f)).identity());

  // Paint gives a texture's average light exactly the picked colour's, wherever that colour can be reached: a texture
  // of texels around its mean, each scaled the same way, averages to the colour squared
  {
    const vec3 texels[] = {{0.42f, 0.30f, 0.20f}, {0.55f, 0.38f, 0.26f}, {0.48f, 0.33f, 0.24f}, {0.36f, 0.27f, 0.17f}};
    vec3 lin(0, 0, 0);
    for (vec3 t : texels) lin += vec3(t.x * t.x, t.y * t.y, t.z * t.z) * 0.25f;
    const vec3 mu(std::sqrt(lin.x), std::sqrt(lin.y), std::sqrt(lin.z));
    for (uint32_t c : {0xc03020u, 0x406080u, 0x8a8a8au, 0x60a030u}) {
      Paint p = Paint::of(c, PAINT_PAINT);
      PaintForm f = paintForm(p, mu);
      vec3 out(0, 0, 0);
      for (vec3 t : texels) {
        vec3 q = f.apply(t);
        out += vec3(q.x * q.x, q.y * q.y, q.z * q.z) * 0.25f;
      }
      vec3 want = p.colour();
      CHECK(std::fabs(std::sqrt(out.x) - want.x) < 1.0f / 255 && std::fabs(std::sqrt(out.y) - want.y) < 1.0f / 255 &&
            std::fabs(std::sqrt(out.z) - want.z) < 1.0f / 255);
      // the registry's own sum (applyLinear) agrees
      vec3 l2 = f.applyLinear(lin);
      CHECK(std::fabs(l2.x - out.x) < 1e-4f && std::fabs(l2.y - out.y) < 1e-4f && std::fabs(l2.z - out.z) < 1e-4f);
    }
  }

  // words for colours and modes
  uint32_t rgb = 0;
  CHECK(parseHexColour("#c03020", rgb) && rgb == 0xc03020u);
  CHECK(parseHexColour("#ABC", rgb) && rgb == 0xaabbccu);
  CHECK(parseHexColour("0f0f0f", rgb) && rgb == 0x0f0f0fu);
  CHECK(!parseHexColour("#c0302", rgb) && !parseHexColour("#ggg", rgb) && !parseHexColour("#", rgb));
  CHECK(hexColour(0xc03020u) == "#c03020" && hexColour(0x00000au) == "#00000a");
  CHECK(paintModeNamed("soft light") == PAINT_SOFT_LIGHT && paintModeNamed("Soft-Light") == PAINT_SOFT_LIGHT);
  CHECK(paintModeNamed("color") == PAINT_COLOUR && paintModeNamed("colour") == PAINT_COLOUR);
  CHECK(paintModeNamed("multiply") == PAINT_MULTIPLY && paintModeNamed("paint") == PAINT_PAINT);
  CHECK(paintModeNamed("sideways") == -1 && paintModeNamed("none") == -1);
  for (uint32_t c : cols) {
    float h, s, v;
    vec3 x = Paint::of(c).colour();
    rgbToHsv(x, h, s, v);
    vec3 y = hsvToRgb(h, s, v);
    CHECK(std::fabs(x.x - y.x) < 1e-5f && std::fabs(x.y - y.y) < 1e-5f && std::fabs(x.z - y.z) < 1e-5f);
  }

  // the forms go to the GPU as half floats, packed as GLSL's packHalf2x16 packs them
  CHECK(packHalf2(1.0f, -2.5f) == (0x3c00u | 0xc100u << 16));
  CHECK(floatToHalf(0.0f) == 0 && floatToHalf(65504.0f) == 0x7bffu && floatToHalf(1e6f) == 0x7c00u);
  CHECK(floatToHalf(std::ldexp(1.0f, -24)) == 1 && halfToFloat(1) == std::ldexp(1.0f, -24));  // (the smallest)
  for (float v : {0.3f, -0.7f, 1.0f / 3, 3.999f, 0.0021f, 0.00004f, 1234.5f}) {
    float back = halfToFloat(floatToHalf(v));
    CHECK(std::fabs(back - v) <= std::fabs(v) * (1.0f / 2048) + std::ldexp(1.0f, -25));
  }
}

// Colours on blocks, as data: paints interned (none for those that change nothing, the cap), in blocks and materials
// (their colours and light), and kept by files, messages and bodies
static void testPaintBlocks(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  CHECK(reg.internPaint(Paint()) == 0);
  CHECK(reg.internPaint(Paint::of(0xffffffu, PAINT_MULTIPLY)) == 0);  // (white multiplied, black added: nothing)
  CHECK(reg.internPaint(Paint::of(0x000000u, PAINT_ADD)) == 0);
  CHECK(reg.internPaint(Paint::of(0xc03020u, PAINT_PAINT, 0)) == 0);
  CHECK(reg.internPaint(Paint::of(0x808080u)) != 0);  // (grey paint is a colour: it is not nothing on every texture)
  const uint16_t red = reg.internPaint(Paint::of(0xc03020u)), blue = reg.internPaint(Paint::of(0x2040e0u));
  CHECK(red && blue && red != blue && reg.internPaint(Paint::of(0xc03020u)) == red);
  CHECK(reg.paint(red) == Paint::of(0xc03020u) && !reg.paintsFull());
  const int full = reg.modelFull, stone = reg.textureId("stone"), moss = reg.textureId("moss"), glow = reg.textureId("glowstone");
  CHECK(stone >= 0 && moss >= 0 && glow >= 0);
  if (stone < 0 || moss < 0 || glow < 0) return;

  // without a mix, B's colour is A's (one block, one state)
  const uint32_t sRed = reg.simple(full, stone, 0, red), sPlain = reg.simple(full, stone);
  CHECK(reg.state(sRed).l[0].paintA == red && reg.state(sRed).l[0].paintB == red);
  {
    Layer L = reg.state(sRed).l[0];
    L.paintB = blue;
    CHECK(reg.internLayers(&L, 1) == sRed);
  }
  CHECK(sRed != sPlain && reg.state(sRed).mat[0] != reg.state(sPlain).mat[0]);
  CHECK(reg.simple(full, stone, 0, red) == sRed);
  // Paint makes the texture's average light the colour's (light is a texel squared)
  {
    const Material& M = reg.material(reg.state(sRed).mat[0]);
    const vec3 want = Paint::of(0xc03020u).colour();
    CHECK(std::fabs(std::sqrt(M.albedo.x) - want.x) < 1.5f / 255 && std::fabs(std::sqrt(M.albedo.y) - want.y) < 1.5f / 255 &&
          std::fabs(std::sqrt(M.albedo.z) - want.z) < 1.5f / 255);
    const vec3 sa = reg.state(sRed).albedo;
    CHECK(sa.x > sa.y * 3 && sa.x > sa.z * 3);
  }
  // a mix: each texture has its own colour; one texture in two colours is a mix too
  {
    const uint8_t p[4] = {128, 128, 128, 0};
    const uint32_t plainMix = reg.mixed(full, stone, moss, MIX_NOISE, p), blueMoss = reg.mixed(full, stone, moss, MIX_NOISE, p, 0, 0, blue);
    CHECK(plainMix != blueMoss && reg.state(blueMoss).l[0].paintA == 0 && reg.state(blueMoss).l[0].paintB == blue);
    CHECK(reg.state(blueMoss).albedo.z > reg.state(plainMix).albedo.z);
    const uint32_t two = reg.mixed(full, stone, stone, MIX_NOISE, p, 0, red, blue);
    const Material& M = reg.material(reg.state(two).mat[0]);
    CHECK(M.shareB > 0.2f && M.shareB < 0.8f);
    CHECK(mixShareB(M) > 0.2f && mixShareB(reg.material(reg.state(plainMix).mat[0])) > 0.2f);
    CHECK(mixShareB(reg.material(reg.state(reg.mixed(full, stone, stone, MIX_NOISE, p, 0, red, red)).mat[0])) == 0);
  }
  // a glowing block gives light in its colour
  {
    const uint32_t lamp = reg.simple(full, glow), blueLamp = reg.simple(full, glow, 0, blue);
    const vec3 e0 = reg.state(lamp).emission, e1 = reg.state(blueLamp).emission;
    CHECK(e0.x > e0.z && e1.z > e1.x * 2 && e1.z > 0);
  }

  // files and messages carry the colour itself; a chunk without colours keeps the format the games before them read
  {
    GenParams gp;
    gp.applyPreset(4);
    gp.vegetation = 0;
    gp.trees = 0;
    World w(reg);
    w.init(gp, pathJoin(tmp, "paintworld"));
    CHECK(loadAround(w, vec3(0, 12, 0)));
    const int gy = groundY(w, 3, 3);
    const ivec3 P(3, gy + 2, 3);
    const uint8_t half[4] = {128, 128, 128, 0};
    const uint32_t mixState = reg.mixed(full, stone, stone, MIX_NOISE, half, 0, red, blue);
    auto version = [&](const std::vector<uint8_t>& data) {
      std::vector<uint8_t> raw;
      return decompressBytes(data.data(), data.size(), raw) && !raw.empty() ? (int)raw[0] : -1;
    };
    auto ch = w.chunk(ivec3(P.x >> CS_BITS, P.y >> CS_BITS, P.z >> CS_BITS));
    CHECK(ch != nullptr);
    if (ch) {
      auto save = [&]() {
        std::lock_guard<std::mutex> l(ch->mu);
        return w.serializeChunk(*ch);
      };
      CHECK(version(save()) == 2);
      w.set(P.x, P.y, P.z, sRed);
      w.set(P.x + 1, P.y, P.z, mixState);
      std::vector<uint8_t> data = save();
      CHECK(version(data) == 4);
      std::vector<uint32_t> back(CS3);
      CHECK(w.deserializeChunk(data, back.data()));
      const int lx = P.x & (CS - 1), ly = P.y & (CS - 1), lz = P.z & (CS - 1);
      CHECK(back[(size_t)cidx(lx, ly, lz)] == sRed && back[(size_t)cidx(lx + 1, ly, lz)] == mixState);
      w.set(P.x, P.y, P.z, 0);
      w.set(P.x + 1, P.y, P.z, 0);
      CHECK(version(save()) == 2);
    }
    ByteWriter bw;
    w.writeState(bw, sRed);
    w.writeState(bw, mixState);
    w.writeState(bw, sPlain);
    ByteReader br(bw.buf);
    CHECK(w.readState(br) == sRed && w.readState(br) == mixState && w.readState(br) == sPlain && !br.err);
    // a paint in a mode this build does not know reads as none
    {
      ByteWriter ow;
      w.writeState(ow, sRed);
      std::vector<uint8_t> b = ow.buf;
      // (the layer: count, model, textures, rot, mix | 0x80, p[4], then the paints: r g b mode amount, twice)
      const size_t paintAt = 1 + 6 + 2 + 4;
      CHECK(b.size() == paintAt + 10 && (b[1 + 6 + 1] & 0x80));
      if (b.size() == paintAt + 10) {
        b[paintAt + 3] = b[paintAt + 8] = 200;
        ByteReader rr(b);
        CHECK(w.readState(rr) == sPlain && !rr.err);
      }
    }
  }

  // the cap: a session holds kMaxPaints paints; past that the nearest one there is given, and paintsFull says so
  {
    Registry r;
    for (uint32_t i = 0; i < Registry::kMaxPaints; i++) r.internPaint(Paint::of(i, PAINT_MULTIPLY));
    CHECK(r.paintCount() == Registry::kMaxPaints + 1 && !r.paintsFull());
    const uint16_t near = r.internPaint(Paint::of(0x010005u, PAINT_MULTIPLY));
    CHECK(r.paintsFull() && near == r.internPaint(Paint::of(0x000005u, PAINT_MULTIPLY)) && near == 6);
    CHECK(r.internPaint(Paint::of(0x000005u, PAINT_MULTIPLY)) == 6 && r.paintCount() == Registry::kMaxPaints + 1);
  }
}

static void testRetiredModels(Content& c) {
  Registry& reg = c.reg;
  World w(reg);
  w.setNameTables({"stone"}, {"full", "wedge_inner", "stairs_inner", "stairs_outer"});
  int wedge = reg.modelId("wedge"), stairs = reg.modelId("stairs"), slab = reg.modelId("slab"), eighth = reg.modelId("eighth");
  CHECK(wedge >= 0 && stairs >= 0 && slab >= 0 && eighth >= 0);
  CHECK(reg.modelId("wedge_inner") < 0 && reg.modelId("stairs_inner") < 0 && reg.modelId("stairs_outer") < 0);
  const int turned = 7;
  ByteWriter bw;
  bw.u8(1);
  bw.varu(4);
  auto layer = [&](uint16_t m, uint8_t rot) {
    bw.u8(1);
    bw.u16(m); bw.u16(0); bw.u16(0); bw.u8(rot); bw.u8(0);
    uint8_t p[4] = {0, 0, 0, 0};
    bw.bytes(p, 4);
  };
  layer(1, 0);
  layer(1, turned);
  layer(2, 0);
  layer(3, 0);
  for (int i = 0; i < CS3; i++) bw.u8((uint8_t)(i & 3));
  std::vector<uint8_t> blob = compressBytes(bw.buf.data(), bw.buf.size(), 6);
  std::vector<uint32_t> cells(CS3);
  CHECK(w.deserializeChunk(blob, cells.data()));
  const BlockState& a = reg.state(cells[0]);
  CHECK(a.n == 2 && a.l[0].model == wedge && a.l[1].model == wedge && a.l[0].rot != a.l[1].rot);
  // the high sides along -X and -Z, the low corner at +X +Z: what the inner corner slope was
  CHECK(a.contact[1] == 0xFFFF && a.contact[5] == 0xFFFF && a.contact[3] == 0xFFFF);
  // the top: both high edges (an L), not the one edge a single slope has
  uint16_t t0 = reg.state(reg.simple(wedge, 0, a.l[0].rot)).contact[2], t1 = reg.state(reg.simple(wedge, 0, a.l[1].rot)).contact[2];
  CHECK(t0 != t1 && a.contact[2] == (uint16_t)(t0 | t1));
  const BlockState& b = reg.state(cells[1]);
  CHECK(b.n == 2 && b.l[0].rot == composeRot(turned, a.l[0].rot) && b.l[1].rot == composeRot(turned, a.l[1].rot));
  const BlockState& st = reg.state(cells[2]);
  CHECK(st.n == 2 && st.l[0].model == stairs && st.l[1].model == stairs);
  CHECK(st.contact[1] == 0xFFFF && st.contact[5] == 0xFFFF);
  const BlockState& o = reg.state(cells[3]);
  CHECK(o.n == 2 && o.l[0].model == slab && o.l[1].model == eighth);
  CHECK(o.contact[3] == 0xFFFF && o.contact[1] != 0xFFFF && o.contact[1] != (o.contact[1] & 0x00FF) && o.contact[0] == 0x00FF);
}

static void testSim(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  GenParams p;
  p.applyPreset(4);
  p.vegetation = 0;
  p.trees = 0;
  World w(reg);
  w.init(p, pathJoin(tmp, "simworld"));
  CHECK(loadAround(w, vec3(0, 12, 0)));
  int gy = groundY(w, 0, 0);
  CHECK(gy > -100);
  Sim sim;
  sim.init(&w);
  w.onChange = [&](ivec3 pp, uint32_t, uint32_t, int flags) { if (!(flags & World::SET_FROM_SIM)) sim.wake(pp); };
  sim.onEdits = [&](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>&, const std::vector<ivec3>&) {
    for (auto& e : edits) sim.wake(e.first);
  };
  uint32_t sand = reg.simple(reg.modelFull, reg.textureId("sand"));
  uint32_t water = reg.simple(reg.modelFull, reg.textureId("water"));
  // a 1x6x1 sand column in the air collapses into a pile on the ground; nothing is lost
  for (int y = 0; y < 6; y++) w.set(0, gy + 6 + y, 0, sand);
  // 8 water cells dropped into a 3x3 walled pit spread out to the bottom
  uint32_t stoneS = reg.simple(reg.modelFull, reg.textureId("stone"));
  for (int x = 7; x <= 11; x++)
    for (int z = -2; z <= 2; z++)
      for (int y = gy + 1; y <= gy + 4; y++) {
        bool wall = x == 7 || x == 11 || z == -2 || z == 2;
        if (wall && std::abs(z) <= 2) w.set(x, y, z, stoneS);
      }
  for (int i = 0; i < 8; i++) w.set(9, gy + 6 + i, 0, water);
  // a sand staircase and a block mostly of sand fall like sand; a block mostly of stone stays
  uint32_t sandStairs = reg.simple(reg.modelId("stairs"), reg.textureId("sand"));
  uint8_t mp[4] = {100, 190, 100, 0};
  uint32_t mostlySand = reg.mixed(reg.modelFull, reg.textureId("stone"), reg.textureId("sand"), MIX_NOISE, mp);
  mp[1] = 60;
  uint32_t mostlyStone = reg.mixed(reg.modelFull, reg.textureId("stone"), reg.textureId("sand"), MIX_NOISE, mp);
  w.set(-4, gy + 8, 3, sandStairs);
  w.set(-4, gy + 8, -3, mostlySand);
  w.set(-4, gy + 8, 0, mostlyStone);
  // the pieces of a sand block twice the size of a cell (as an older world or a mod may hold them) do not fall
  // apart: they become the whole cells whose centre the block covers, 2x2x2 of them, and fall as sand
  const ivec3 bigAt(-20, gy + 10, 12);
  int bigPieces = 0;
  {
    Xform x;
    x.size = 32;
    Layer L;
    L.model = (uint16_t)reg.modelFull;
    L.texA = L.texB = (uint16_t)reg.textureId("sand");
    for (int z = -1; z <= 1; z++)
      for (int y = 0; y <= 1; y++)
        for (int xx = -1; xx <= 1; xx++) {
          Xform px = x;
          px.piece[0] = (int8_t)xx; px.piece[1] = (int8_t)y; px.piece[2] = (int8_t)z;
          Layer P = L;
          P.xf = reg.internXform(px);
          if (reg.shapeOf(P).empty) continue;
          uint32_t ps = reg.internLayers(&P, 1);
          CHECK(reg.state(ps).flags & SF_PIECE);
          CHECK(reg.state(ps).physics == Physics::Powder);
          w.set(bigAt + ivec3(xx, y, z), ps);
          bigPieces++;
        }
  }
  CHECK(bigPieces == 18);
  // communicating vessels: two shafts joined at the bottom, one filled with water: the levels come out even
  const int ux0 = 3, ux1 = 9, uz = 12;
  for (int x = ux0 - 1; x <= ux1 + 1; x++)
    for (int z = uz - 1; z <= uz + 1; z++)
      for (int y = gy + 1; y <= gy + 16; y++) {
        bool hole = z == uz && y >= gy + 2 && (x == ux0 || x == ux1 || (y == gy + 2 && x > ux0 && x < ux1));
        w.set(x, y, z, hole ? 0 : stoneS);
      }
  const int uWater = 14;
  for (int i = 0; i < uWater; i++) w.set(ux0, gy + 2 + i, uz, water);
  for (int i = 0; i < 300; i++) {
    sim.update(0.05f);
    g_jobs.runMainQueue(0.05);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  int sandCount = 0, sandHigh = 0, waterCount = 0, waterAbove = 0;
  for (int x = -6; x <= 14; x++)
    for (int z = -6; z <= 6; z++)
      for (int y = gy - 2; y < gy + 16; y++) {
        uint32_t s = w.get(x, y, z);
        if (s == sand) { sandCount++; if (y > gy + 3) sandHigh++; }
        if (s == water) { waterCount++; if (y > gy + 1) waterAbove++; }
      }
  CHECK(w.get(-4, gy + 1, 3) == sandStairs && w.get(-4, gy + 8, 3) == 0);
  CHECK(w.get(-4, gy + 1, -3) == mostlySand && w.get(-4, gy + 8, -3) == 0);
  CHECK(w.get(-4, gy + 8, 0) == mostlyStone);
  CHECK(sandCount == 6);
  CHECK(sandHigh == 0);  // collapsed into a low pile
  CHECK(waterCount == 8);
  CHECK(waterAbove == 0);  // 9 floor cells in the pit: everything ends up in the bottom layer
  {
    int left = 0, right = 0, tunnel = 0;
    for (int y = gy + 2; y <= gy + 16; y++) {
      if (w.get(ux0, y, uz) == water) left = y - gy - 1;
      if (w.get(ux1, y, uz) == water) right = y - gy - 1;
    }
    for (int x = ux0 + 1; x < ux1; x++) tunnel += w.get(x, gy + 2, uz) == water;
    int total = tunnel;
    for (int y = gy + 2; y <= gy + 16; y++) total += (w.get(ux0, y, uz) == water) + (w.get(ux1, y, uz) == water);
    CHECK(total == uWater);
    CHECK(tunnel == ux1 - ux0 - 1);
    CHECK(std::abs(left - right) <= 1);
    CHECK(left + right == uWater - tunnel);  // the columns hold no gaps
    if (std::abs(left - right) > 1) printf("u-tube: left %d right %d tunnel %d\n", left, right, tunnel);
  }
  {
    int whole = 0, pieces = 0;
    for (int x = bigAt.x - 6; x <= bigAt.x + 6; x++)
      for (int z = bigAt.z - 6; z <= bigAt.z + 6; z++)
        for (int y = gy - 2; y <= bigAt.y + 3; y++) {
          uint32_t s = w.get(x, y, z);
          if (s == sand) whole++;
          else if (s && (reg.state(s).flags & SF_PIECE)) pieces++;
        }
    CHECK(whole == 8);
    CHECK(pieces == 0);
    CHECK(w.get(bigAt.x, bigAt.y, bigAt.z) == 0);  // fell
  }
  // rule sand falls off: sand stays in the air, water still flows; on again, the sand falls
  {
    auto steps = [&](int n) {
      for (int i = 0; i < n; i++) {
        sim.update(0.05f);
        g_jobs.runMainQueue(0.05);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    };
    sim.setStill(Physics::Powder, true);
    CHECK(sim.still(Physics::Powder) && !sim.still(Physics::Liquid));
    w.set(-12, gy + 8, -12, sand);
    w.set(-14, gy + 8, -12, water);
    steps(40);
    CHECK(w.get(-12, gy + 8, -12) == sand);
    CHECK(w.get(-14, gy + 8, -12) == 0);  // (the water fell)
    sim.setStill(Physics::Powder, false);
    steps(60);
    CHECK(w.get(-12, gy + 8, -12) == 0 && w.get(-12, gy + 1, -12) == sand);
    // static blocks stay where they are put: sand in the air, water on a ledge, fire that neither spreads nor dies;
    // loose sand falls onto static water (it does not sink into it); made loose again, the sand falls
    uint32_t sSand = reg.withFixed(sand, true), sWater = reg.withFixed(water, true);
    uint32_t fire = reg.simple(reg.modelFull, reg.texFire), sFire = reg.withFixed(fire, true);
    uint32_t planks = reg.simple(reg.modelFull, reg.textureId("planks_oak"));
    CHECK(sSand != sand && reg.state(sSand).fixed && !reg.state(sand).fixed && reg.withFixed(sSand, false) == sand);
    CHECK(reg.state(sSand).physics == Physics::Powder && reg.state(sSand).motion() == Physics::None);
    CHECK(reg.state(sWater).flags & SF_LIQUID);  // (still water: it is drawn and swum in as water)
    CHECK(reg.withFixed(0, true) == 0);
    w.set(-16, gy + 8, -16, sSand);
    w.set(-18, gy + 8, -16, sWater);
    w.set(-18, gy + 12, -16, sand);
    w.set(-20, gy + 4, -16, sFire);
    w.set(-21, gy + 4, -16, planks);
    steps(80);
    CHECK(w.get(-16, gy + 8, -16) == sSand && w.get(-16, gy + 7, -16) == 0);
    CHECK(w.get(-18, gy + 8, -16) == sWater);  // (the sand slid off it, as off a pillar: it did not sink into it)
    CHECK(w.get(-20, gy + 4, -16) == sFire && w.get(-21, gy + 4, -16) == planks);
    w.set(-16, gy + 8, -16, sand);
    steps(60);
    CHECK(w.get(-16, gy + 8, -16) == 0 && w.get(-16, gy + 1, -16) == sand);
    // saved with the chunk, and read back static (a chunk with none keeps the format older games read)
    {
      auto ch = w.chunk(ivec3(-18 >> CS_BITS, (gy + 8) >> CS_BITS, -16 >> CS_BITS));
      CHECK(ch != nullptr);
      if (ch) {
        std::vector<uint8_t> data;
        {
          std::lock_guard<std::mutex> l(ch->mu);
          data = w.serializeChunk(*ch);
        }
        std::vector<uint32_t> back(CS3);
        CHECK(w.deserializeChunk(data, back.data()));
        int lx = -18 & (CS - 1), ly = (gy + 8) & (CS - 1), lz = -16 & (CS - 1);
        CHECK(back[(size_t)cidx(lx, ly, lz)] == sWater);
        std::vector<uint8_t> raw;
        CHECK(decompressBytes(data.data(), data.size(), raw) && !raw.empty() && raw[0] == 3);
      }
      ByteWriter bw;
      w.writeState(bw, sSand);
      w.writeState(bw, sand);
      ByteReader br(bw.buf);
      CHECK(w.readState(br) == sSand && w.readState(br) == sand && !br.err);
    }
  }
  sim.shutdown();
  w.onChange = nullptr;

  // flying passes through everything; walking does not
  for (int y = gy + 1; y <= gy + 12; y++)
    for (int x = -3; x <= 3; x++) w.set(x, y, -20, stoneS);
  Player pl;
  pl.pos = vec3(0.5f, (float)gy + 1, -14.5f);
  pl.yaw = 0;  // facing -z, toward the wall
  PlayerInput in;
  in.move = vec2(0, 1);
  for (int i = 0; i < 120; i++) pl.update(1 / 60.0f, in, w, nullptr);
  CHECK(pl.pos.z > -19.0f);  // stopped by the wall
  pl.flying = true;
  pl.pos.y = (float)gy + 3;
  for (int i = 0; i < 60 && pl.pos.z > -26.0f; i++) pl.update(1 / 60.0f, in, w, nullptr);
  CHECK(pl.pos.z < -25.0f);  // flew through it
  in.move = vec2(0, 0);
  in.down = true;
  for (int i = 0; i < 60 && pl.pos.y > (float)gy - 6; i++) pl.update(1 / 60.0f, in, w, nullptr);
  CHECK(pl.pos.y < (float)gy - 4 && pl.pos.z > -40.0f);  // and down through the ground
  // landing inside the ground: lifted out to free space
  in.down = false;
  pl.flying = false;
  for (int i = 0; i < 120; i++) pl.update(1 / 60.0f, in, w, nullptr);
  CHECK(pl.pos.y >= (float)gy + 1 - 0.01f && pl.fits(w, nullptr, pl.pos, Player::STAND_H));
}

// A ladder as the world generator lays it (structures.cpp ladderUp): n voxels high from row y0, against the wall behind
// the column (x, z) on its side away from `face` (the DIRS face pointing out of the wall), its foot r/16 voxel out
static void putLadder(World& w, int x, int z, int face, int y0, int n, int r) {
  Registry& reg = w.reg();
  const Layer mat = reg.state(reg.simple(reg.modelId("ladder"), reg.textureId("planks_oak"), orientationFrom(face, 2))).l[0];
  for (const BuildPiece& p : ladderPieces(reg, mat, ivec3(x, y0, z), y0, n, r)) {
    uint32_t s = w.get(p.cell);
    for (int i = 0; i < p.n; i++) s = s ? reg.withLayer(s, p.l[i]) : reg.internLayers(&p.l[i], 1);
    w.set(p.cell, s);
  }
}

// The ladders' layers in a box of cells: each model's name, and the box (voxels) of what they fill
struct LadderSeen {
  std::set<std::string> models;
  vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
};
static LadderSeen laddersIn(World& w, ivec3 a, ivec3 b) {
  Registry& reg = w.reg();
  LadderSeen L;
  for (int y = a.y; y <= b.y; y++)
    for (int z = a.z; z <= b.z; z++)
      for (int x = a.x; x <= b.x; x++) {
        const uint32_t s = w.get(x, y, z);
        if (!s) continue;
        const BlockState& st = reg.state(s);
        for (int i = 0; i < st.n; i++) {
          if (!ladderLayer(reg, st.l[i]) || !st.shp[i]) continue;
          L.models.insert(reg.model(st.l[i].model).name);
          const vec3 c((float)x, (float)y, (float)z), mn = c + st.shp[i]->lo / 16.0f, mx = c + st.shp[i]->hi / 16.0f;
          for (int k = 0; k < 3; k++) { L.lo[k] = std::min(L.lo[k], mn[k]); L.hi[k] = std::max(L.hi[k], mx[k]); }
        }
      }
  return L;
}

// Ladders (Stage 2): the ladder block at its real size; stacked up a wall, its blocks build one ladder leaning on the
// wall (a quarter of its height out at its foot, steeper where something stands in the way), and taking one out
// builds what is left again; climbing it with the arrows or by walking into it, the body keeping to its slope,
// stepping off at the top, holding it over a hole and climbing down; then every ladder of a generated house of two
// storeys, towers and a stilt hut climbed to its top and stepped off onto the floor (TRIVOX_TEST_ONLY=climb)
static void testClimb(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  const int lm = reg.modelId("ladder");
  CHECK(lm >= 0 && reg.model(lm).use == Use::Climb && reg.model(lm).natural == 24);
  if (lm < 0) return;
  // the block: 50 cm across, its stiles 8 cm deep (a quarter voxel), one voxel high; the leaning ones made for their
  // size: 10 voxels high, its foot 2.5 voxels out (a quarter of its height: the 1 in 4 rule)
  CHECK(reg.model(lm).cells[0] == 1.5f && reg.model(lm).cells[1] == 0.25f && reg.model(lm).cells[2] == 1.0f);
  const int l10 = reg.modelOrMake("ladder_lean_10_40");
  CHECK(l10 >= 0 && reg.model(l10).natural == 160 && reg.model(l10).use == Use::Climb &&
        std::fabs(reg.model(l10).lean - 0.25f) < 1e-6f && reg.model(l10).hidden);
  CHECK(reg.modelOrMake("ladder_lean_10_200") < 0 && reg.modelOrMake("ladder_lean_0_0") < 0);
  CHECK(ladderLean(10, 0) == 40 && ladderLean(10, 1) == 32 && ladderLean(10, 4) == 13 && ladderLean(10, 5) == 0 &&
        ladderLean(10, 6) == -1 && ladderLean(1, 0) == 0 && ladderLean(1, 1) == -1);
  const float dt = 1 / 60.0f;
  GenParams p;
  p.applyPreset(4);
  p.vegetation = 0;
  p.trees = 0;
  const uint32_t stone = reg.simple(reg.modelId("full"), reg.textureId("stone"));

  // blocks placed one above the other on a wall (as a hand places them: half a voxel across, see withNatural)
  {
    World w(reg);
    w.init(p, pathJoin(tmp, "ladderbuild"));
    CHECK(loadAround(w, vec3(0, 12, 0)));
    const int gy = groundY(w, 0, 0), Z = -6, y0 = gy + 1;
    for (int y = gy + 1; y <= gy + 16; y++)
      for (int x = -6; x <= 6; x++) w.set(x, y, Z, stone);
    const Layer mat = reg.state(reg.simple(lm, reg.textureId("planks_oak"), orientationFrom(4, 2))).l[0];
    const ivec3 boxLo(-3, gy, Z + 1), boxHi(4, gy + 16, Z + 6);
    auto apply = [&](const std::vector<std::pair<ivec3, uint32_t>>& sets) {
      for (auto& e : sets) w.set(e.first, e.second);
    };
    auto get = [&](ivec3 q) { return w.get(q); };
    auto place = [&](int y) {
      const Xform hand = reg.withNatural(lm, Xform());
      CHECK(hand.off[0] == 8 && hand.off[2] == 0);
      for (const BuildPiece& b : ladderPieces(reg, mat, ivec3(0, y, Z + 1), y, 1, 0, hand.off[0], hand.off[1])) {
        uint32_t s = w.get(b.cell);
        for (int i = 0; i < b.n; i++) s = s ? reg.withLayer(s, b.l[i]) : reg.internLayers(&b.l[i], 1);
        w.set(b.cell, s);
      }
      apply(ladderBuild(reg, get, ivec3(0, y, Z + 1), LadderChange::Placed));
    };
    // one block alone stays the block, upright against the wall
    place(y0);
    LadderSeen L = laddersIn(w, boxLo, boxHi);
    CHECK(L.models == std::set<std::string>{"ladder"} && std::fabs(L.lo.z - (Z + 1)) < 1e-3f &&
          std::fabs(L.hi.z - (Z + 1.25f)) < 1e-3f && std::fabs(L.lo.y - y0) < 1e-3f && L.hi.y <= y0 + 1 + 1e-3f);
    const float mid = 0.5f * (L.lo.x + L.hi.x);
    // each block more builds the stack again: one ladder that tall, leaning a quarter of its height
    bool each = true;
    for (int k = 2; k <= 10; k++) {
      place(y0 + k - 1);
      L = laddersIn(w, boxLo, boxHi);
      const std::string want = "ladder_lean_" + std::to_string(k) + "_" + std::to_string(4 * k);
      each &= L.models == std::set<std::string>{want} && std::fabs(L.lo.y - y0) < 1e-3f &&
              std::fabs(L.hi.z - (Z + 1 + 0.25f * k + 0.25f)) < 0.02f && std::fabs(L.lo.z - (Z + 1)) < 0.02f;
    }
    CHECK(each);
    // the foot on the floor 2.5 voxels out, the top against the wall at the stack's top (its middle across where the
    // blocks' was)
    const LadderSeen foot = laddersIn(w, ivec3(-3, y0, Z + 1), ivec3(4, y0, Z + 6));
    const LadderSeen head = laddersIn(w, ivec3(-3, y0 + 9, Z + 1), ivec3(4, y0 + 9, Z + 6));
    CHECK(std::fabs(foot.lo.y - y0) < 1e-3f && std::fabs(foot.lo.z - (Z + 3.25f)) < 0.02f &&
          std::fabs(foot.hi.z - (Z + 3.75f)) < 0.02f);
    CHECK(std::fabs(head.hi.y - (y0 + 10)) < 1e-3f && std::fabs(head.lo.z - (Z + 1)) < 0.02f);
    CHECK(std::fabs(0.5f * (L.lo.x + L.hi.x) - mid) < 0.02f && std::fabs(L.hi.x - L.lo.x - 1.5f) < 0.02f);
    // a stone where its foot would stand: built again (a block added on top), it leans no further than the room lets
    // it (a sixth: 27/16 voxel out)
    w.set(0, y0, Z + 3, stone);
    place(y0 + 10);
    L = laddersIn(w, boxLo, boxHi);
    CHECK(L.models == std::set<std::string>{"ladder_lean_11_29"});
    w.set(0, y0, Z + 3, 0);
    // a rung taken out of the middle: two ladders, each leaning its own quarter; the whole lower one taken out
    apply(ladderBuild(reg, get, ivec3(0, y0 + 9, Z + 1), LadderChange::Broke));
    L = laddersIn(w, boxLo, boxHi);
    CHECK((L.models == std::set<std::string>{"ladder_lean_9_36", "ladder"}));
    apply(ladderBuild(reg, get, ivec3(0, y0 + 4, Z + 2), LadderChange::Broke));
    L = laddersIn(w, boxLo, boxHi);
    CHECK((L.models == std::set<std::string>{"ladder_lean_4_16", "ladder"}));
    const LadderSeen upper = laddersIn(w, ivec3(-3, y0 + 5, Z + 1), ivec3(4, y0 + 8, Z + 6));
    CHECK(std::fabs(upper.lo.y - (y0 + 5)) < 1e-3f && std::fabs(upper.hi.y - (y0 + 9)) < 1e-3f &&
          std::fabs(upper.hi.z - (Z + 2.25f)) < 0.02f);
    apply(ladderBuild(reg, get, ivec3(0, y0 + 1, Z + 1), LadderChange::BrokeWhole));
    L = laddersIn(w, ivec3(-3, y0, Z + 1), ivec3(4, y0 + 4, Z + 6));
    CHECK(L.models.empty());
    // a block between them builds them into one again
    place(y0 + 4);
    L = laddersIn(w, boxLo, boxHi);
    CHECK((L.models == std::set<std::string>{"ladder_lean_5_20", "ladder"}));
  }

  // a wall along x at z = Z, an upper floor whose top is at `top` with a hole against the wall (3 wide, 4 deep), a
  // ladder leaning in it
  {
    World w(reg);
    w.init(p, pathJoin(tmp, "climbworld"));
    CHECK(loadAround(w, vec3(0, 12, 0)));
    const int gy = groundY(w, 0, 0);
    const int Z = -6, top = gy + 11;
    for (int y = gy + 1; y <= gy + 18; y++)
      for (int x = -6; x <= 6; x++) w.set(x, y, Z, stone);
    for (int z = Z + 1; z <= Z + 9; z++)
      for (int x = -6; x <= 6; x++)
        if (!(x >= -1 && x <= 1 && z <= Z + 4)) w.set(x, top - 1, z, stone);
    putLadder(w, 0, Z + 1, 4, gy + 1, top - gy - 1, 4 * (top - gy - 1));
    // its face, at the height of the feet (a quarter voxel out per voxel down from the top)
    auto faceAt = [&](float y) { return (float)Z + 1.25f + 0.25f * std::max(0.0f, (float)top - y); };
    float worst = 0;  // how far the body strays from the slope (a step of the ladder's collision is a quarter voxel)
    auto onSlope = [&](const Player& q) {
      if (q.climbing && q.pos.y < top - 0.3f) worst = std::max(worst, std::fabs(q.pos.z - (faceAt(q.pos.y) + Player::HALF_W)));
    };
    Player pl;
    pl.pos = vec3(0.5f, (float)gy + 1, faceAt((float)gy + 1) + Player::HALF_W + 0.1f);
    pl.yaw = 0;  // facing -z: the ladder
    PlayerInput in;
    for (int i = 0; i < 30; i++) pl.update(dt, in, w, nullptr);
    CHECK(pl.onGround && pl.nearLadder && !pl.climbing);
    // walking into it climbs it, and it stops the player as a wall would, along its slope
    in.move = vec2(0, 1);
    for (int i = 0; i < 60; i++) { pl.update(dt, in, w, nullptr); onSlope(pl); }
    CHECK(pl.climbing && pl.pos.y > (float)gy + 5);
    CHECK(pl.pos.z > faceAt(pl.pos.y) + Player::HALF_W - 0.07f);
    // the up arrow takes the feet to its top and no higher, keeping to the slope
    in.move = vec2(0, 0);
    in.up = true;
    for (int i = 0; i < 180; i++) { pl.update(dt, in, w, nullptr); onSlope(pl); }
    CHECK(pl.climbing && std::fabs(pl.pos.y - (float)top) < 0.001f);
    CHECK(worst < 0.1f);
    // a step back stands on the floor, past the hole
    in.up = false;
    in.move = vec2(0, -1);
    for (int i = 0; i < 90 && !(pl.onGround && pl.pos.z > (float)Z + 4.5f); i++) pl.update(dt, in, w, nullptr);
    for (int i = 0; i < 6; i++) pl.update(dt, in, w, nullptr);
    CHECK(pl.onGround && !pl.climbing && std::fabs(pl.pos.y - (float)top) < 0.01f && pl.pos.z > (float)Z + 4.5f);
    // at 20 frames a second (a slow phone): walking into it from the floor onto its top, and a step back off its top
    // stands on the floor again (not down the hole)
    in.move = vec2(0, 1);
    for (int i = 0; i < 40; i++) pl.update(0.05f, in, w, nullptr);
    CHECK(pl.nearLadder && std::fabs(pl.pos.y - (float)top) < 0.01f && pl.pos.z < faceAt((float)top) + Player::HALF_W);
    in.move = vec2(0, -1);
    for (int i = 0; i < 30 && !(pl.onGround && pl.pos.z > (float)Z + 4.5f); i++) pl.update(0.05f, in, w, nullptr);
    for (int i = 0; i < 2; i++) pl.update(0.05f, in, w, nullptr);
    CHECK(pl.onGround && std::fabs(pl.pos.y - (float)top) < 0.01f && pl.pos.z > (float)Z + 4.5f);
    // walking back over the hole to it: held, not fallen (walking into it climbs it again, onto its top)
    in.move = vec2(0, 1);
    for (int i = 0; i < 90 && !pl.climbing; i++) pl.update(dt, in, w, nullptr);
    CHECK(pl.climbing && pl.pos.y > (float)top - 1);
    for (int i = 0; i < 30; i++) pl.update(dt, in, w, nullptr);
    CHECK(pl.nearLadder && std::fabs(pl.pos.y - (float)top) < 0.01f);
    // the down arrow takes the player down to its foot, from in front of it, along its slope, where it lets go and
    // crouches
    in.move = vec2(0, 0);
    in.down = true;
    pl.update(dt, in, w, nullptr);
    CHECK(pl.climbing && pl.pos.z > faceAt((float)top) + Player::HALF_W - 0.01f);
    worst = 0;
    for (int i = 0; i < 240 && !pl.onGround; i++) { pl.update(dt, in, w, nullptr); onSlope(pl); }
    CHECK(pl.onGround && std::fabs(pl.pos.y - ((float)gy + 1)) < 0.01f && worst < 0.1f);
    CHECK(std::fabs(pl.pos.z - (faceAt((float)gy + 1) + Player::HALF_W)) < 0.1f);
    for (int i = 0; i < 10; i++) pl.update(dt, in, w, nullptr);
    CHECK(!pl.climbing && pl.crouching);
    // grab (F, the Climb button) takes hold of it without moving
    in.down = false;
    for (int i = 0; i < 30; i++) pl.update(dt, in, w, nullptr);
    CHECK(!pl.climbing && !pl.crouching);
    in.grab = true;
    pl.update(dt, in, w, nullptr);
    in.grab = false;
    const float y0 = pl.pos.y;
    for (int i = 0; i < 30; i++) pl.update(dt, in, w, nullptr);
    CHECK(pl.climbing && std::fabs(pl.pos.y - y0) < 0.01f);
    // flying passes a ladder by
    pl.flying = true;
    pl.update(dt, in, w, nullptr);
    CHECK(!pl.climbing && !pl.nearLadder);
  }

  // every ladder of a generated house of two storeys, a tower, the narrowest tower (its ladders steeper) and a
  // stilt hut
  const char* kNames[6] = {"", "house", "tower", "", "", "stilt hut"};
  for (int pick = 0; pick < 4; pick++) {
    const int kind = pick == 0 ? 1 : pick == 3 ? 5 : 2;
    GenParams ps;
    if (kind == 5) ps.biome = B_SWAMP;
    WorldGen g;
    g.init(ps, reg);
    WorldGen::StructPlan P;
    bool got = false;
    for (int rz = -24; rz < 24 && !got; rz++)
      for (int rx = -24; rx < 24 && !got; rx++)
        got = g.structurePlan(rx, rz, P) && P.kind == kind && (kind != 1 || P.stories == 2) && (pick != 2 || P.w == 9);
    CHECK(got);
    if (!got) continue;
    World w(reg);
    w.init(ps, pathJoin(tmp, std::string("climb") + std::to_string(kind)));
    const int tall = kind == 5 ? 0 : P.stories * P.storyH;
    CHECK(loadAround(w, vec3(P.x0 + P.w * 0.5f, (float)P.floorY + tall * 0.5f, P.z0 + P.d * 0.5f)));
    // the cells holding a ladder, in groups that touch
    std::set<std::tuple<int, int, int>> cells;
    for (int y = P.footY - 2; y <= P.floorY + tall + 2; y++)
      for (int z = P.z0 - 3; z <= P.z0 + P.d + 2; z++)
        for (int x = P.x0 - 3; x <= P.x0 + P.w + 2; x++) {
          const uint32_t s = w.get(x, y, z);
          if (!s) continue;
          const BlockState& st = reg.state(s);
          for (int i = 0; i < st.n; i++)
            if (reg.model(st.l[i].model).use == Use::Climb) { cells.insert({x, y, z}); break; }
        }
    int ladders = 0;
    while (!cells.empty()) {
      std::vector<std::tuple<int, int, int>> todo{*cells.begin()}, group;
      cells.erase(cells.begin());
      while (!todo.empty()) {
        auto t = todo.back();
        todo.pop_back();
        group.push_back(t);
        for (const ivec3& d : DIRS) {
          auto n = std::make_tuple(std::get<0>(t) + d.x, std::get<1>(t) + d.y, std::get<2>(t) + d.z);
          if (cells.erase(n)) todo.push_back(n);
        }
      }
      // its box (what its pieces fill) and the way out of the wall it lies on
      vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
      ivec3 out(0, 0, 0);
      for (auto& t : group) {
        const int x = std::get<0>(t), y = std::get<1>(t), z = std::get<2>(t);
        const BlockState& st = reg.state(w.get(x, y, z));
        for (int i = 0; i < st.n; i++) {
          if (reg.model(st.l[i].model).use != Use::Climb || !st.shp[i]) continue;
          const vec3 cc((float)x, (float)y, (float)z), mn = cc + st.shp[i]->lo / 16.0f, mx = cc + st.shp[i]->hi / 16.0f;
          for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], mn[k]); hi[k] = std::max(hi[k], mx[k]); }
          const Orientation& o = orientation(st.l[i].rot % 24);
          out = ivec3(o.m[0][1], o.m[1][1], o.m[2][1]);
        }
      }
      ladders++;
      CHECK(out.y == 0 && std::abs(out.x) + std::abs(out.z) == 1);
      if (out.y != 0) continue;
      // in front of its foot, facing it
      Player pl;
      const float across = 0.5f * (out.x != 0 ? lo.z + hi.z : lo.x + hi.x);
      const float frontAt = out.x > 0 ? hi.x : out.x < 0 ? lo.x : out.z > 0 ? hi.z : lo.z;
      const float along = frontAt + (out.x + out.z) * (Player::HALF_W + 0.1f);
      pl.pos = out.x != 0 ? vec3(along, lo.y + 0.02f, across) : vec3(across, lo.y + 0.02f, along);
      for (int k = 0; k < 12 && !pl.fits(w, nullptr, pl.pos, Player::STAND_H); k++) pl.pos.y += 0.25f;
      pl.yaw = std::atan2(-(float)out.x, (float)out.z);
      PlayerInput in;
      in.up = true;
      const int frames = (int)((hi.y - lo.y) / Player::CLIMB_V * 60) + 240;
      const float high = hi.y;
      for (int i = 0; i < frames && std::fabs(pl.pos.y - high) > 0.001f; i++) pl.update(dt, in, w, nullptr);
      const bool reached = pl.climbing && std::fabs(pl.pos.y - high) < 0.001f;
      if (!reached)
        std::printf("climb: from %.2f %.2f %.2f (its foot's front %.2f) to %.2f %.2f %.2f%s%s\n", out.x != 0 ? along : across,
                    lo.y, out.x != 0 ? across : along, frontAt, pl.pos.x, pl.pos.y, pl.pos.z, pl.climbing ? ", climbing" : "",
                    pl.nearLadder ? ", near" : "");
      // off it onto the floor: a step back, but out of the stilt hut's ladder forward into its door
      in.up = false;
      in.move = vec2(0, kind == 5 ? 1.0f : -1.0f);
      const vec3 atTop = pl.pos;
      // on the floor (or a step on it: the tower's beacon), well inside (the stilt hut's door is not blocked); in a
      // narrow tower, the next storey's ladder stands a few steps behind (walking on climbs it)
      auto offIt = [&]() {
        const float moved = std::fabs(pl.pos.x - atTop.x) + std::fabs(pl.pos.z - atTop.z);
        return pl.onGround && pl.pos.y > hi.y - 0.01f && pl.pos.y < hi.y + 1.01f && moved > 2.0f &&
               pl.fits(w, nullptr, pl.pos, pl.height());
      };
      for (int i = 0; i < 30 && !offIt(); i++) pl.update(dt, in, w, nullptr);
      const bool off = offIt();
      CHECK(off);
      std::printf("climb: %s at %d %d %d, ladder %d: %.2f to %.2f, %s, %s\n", kNames[kind], P.x0, P.floorY, P.z0, ladders,
                  lo.y, hi.y, reached ? "climbed" : "NOT climbed", off ? "stepped off" : "NOT stepped off");
    }
    // a house of two storeys has one ladder, a tower one up each storey, a stilt hut one
    CHECK(ladders == (kind == 2 ? P.stories : 1));
  }
}

static void testBodies(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  GenParams p;
  p.applyPreset(4);
  p.vegetation = 0;
  p.trees = 0;
  World w(reg);
  w.init(p, pathJoin(tmp, "bodyworld"));
  CHECK(loadAround(w, vec3(0, 12, 0)));
  int gy = groundY(w, 0, 0);
  Bodies bodies;
  bodies.init(&w);
  w.onChange = [&](ivec3 pp, uint32_t o, uint32_t n, int flags) { bodies.onWorldChange(pp, o, n, flags); };
  uint32_t brick = reg.simple(reg.modelFull, reg.textureId("stone_bricks"));
  // a 3x8x3 tower with a 3x1x3 roof; cut a full layer -> the top part falls as one body
  for (int y = 1; y <= 8; y++)
    for (int x = 0; x < 3; x++)
      for (int z = 0; z < 3; z++) w.set(x, gy + y, z, brick);
  auto settle = [&](double secs) {
    double t0 = now();
    while (now() - t0 < secs) {
      w.update(vec3(0, 12, 0), 2, 2);  // (the chunks around keep loading, as in the game)
      bodies.update(1.0f / 60);
      g_jobs.runMainQueue(0.05);
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
      if (!bodies.busy() && bodies.fallingCount() == 0 && bodies.looseWaiting() == 0 && now() - t0 > 0.5) break;
    }
  };
  settle(2);
  CHECK(bodies.list().empty());  // attached to the ground: nothing moves
  for (int x = 0; x < 3; x++)
    for (int z = 0; z < 3; z++) w.set(x, gy + 4, z, 0);
  settle(6);
  CHECK(bodies.list().size() == 1);
  if (bodies.list().size() == 1) {
    Body& b = *bodies.list()[0];
    CHECK(b.shape->count == 36);
    CHECK(b.state == Body::Resting);
    CHECK(std::fabs(b.pos.y - (float)(gy + 4)) < 0.01f);  // landed on the stump
    // Carve cuts a body in its own space: a cube at its top middle takes that cell alone (its neighbours, only
    // touched, stay whole); a cutter with nothing of the body to reach changes nothing
    BodyHit bh;
    bh.hit = true;
    bh.body = b.id;
    bh.cell = ivec3(1, 3, 1);
    bh.face = 2;
    CHECK(bodies.carve(bh, brick));
    CHECK(b.look->at(1, 3, 1) == 0 && b.look->at(0, 3, 1) == brick && b.look->at(1, 2, 1) == brick);
    CHECK(b.look->count == 35 && bodies.list().size() == 1);
    CHECK(!bodies.carve(bh, brick));
  }
  // a lone block placed in the air drops too
  w.set(10, gy + 6, 10, brick);
  settle(4);
  CHECK(bodies.list().size() == 2);
  // a block placed against the side of the stump stays put
  w.set(3, gy + 2, 0, brick);
  settle(2);
  CHECK(bodies.list().size() == 2);
  // what a generator left hanging (written without telling anyone, as a new chunk is): the world's check drops
  // it once the chunks around are there; a piece that reaches the next chunk and bonds there stays
  {
    w.set(-12, gy + 5, 6, brick, 0);
    w.set(-12, gy + 6, 6, brick, 0);
    std::vector<LooseCheck> lc(1);
    lc[0].cell = ivec3(-12, gy + 6, 6);
    // a column standing on the ground, cut at a chunk's side: it bonds across that edge
    std::vector<LooseCheck> held(1);
    held[0].cell = ivec3(3, gy + 3, 0);
    held[0].edges.push_back({ivec3(3, gy + 2, 0), (uint8_t)3});
    w.set(3, gy + 3, 0, brick, 0);
    bodies.addLoose(std::move(lc));
    bodies.addLoose(std::move(held));
    settle(20);  // (waits for the chunks around to generate: slow on small CI machines; ends once all is settled)
    CHECK(bodies.looseWaiting() == 0);
    CHECK(bodies.list().size() == 3);
    CHECK(w.get(-12, gy + 6, 6) == 0);
    CHECK(w.get(3, gy + 3, 0) == brick);
  }
  // blocks dropped onto shaped blocks land on their real surface: the ridge of a slope, a bottom slab,
  // and beside a thin post they fall past it to the ground
  int wedgeM = reg.modelId("wedge"), slabM = reg.modelId("slab"), postM = reg.modelId("post");
  uint32_t stoneS = reg.simple(reg.modelFull, reg.textureId("stone"));
  w.set(20, gy + 1, 0, reg.simple(wedgeM, reg.textureId("stone")));
  w.set(23, gy + 1, 0, reg.simple(slabM, reg.textureId("stone")));
  w.set(20, gy + 7, 0, brick);
  w.set(23, gy + 7, 0, brick);
  settle(5);
  auto bodyAt = [&](int x, int z) -> Body* {
    for (auto& b : bodies.list())
      if ((int)std::lround(b->pos.x) == x && (int)std::lround(b->pos.z) == z) return b.get();
    return nullptr;
  };
  Body* onWedge = bodyAt(20, 0);
  Body* onSlab = bodyAt(23, 0);
  CHECK(onWedge && std::fabs(onWedge->pos.y - (gy + 2.0f)) < 0.01f);
  CHECK(onSlab && std::fabs(onSlab->pos.y - (gy + 1.5f)) < 0.01f);
  if (postM >= 0) {
    // a thin post body and a thin post in the world at different spots of the same cell slide past each other
    (void)stoneS;
  }
  // grabbing a block of something attached lifts that block alone; what it held up falls if nothing else holds it
  {
    // a column on the ground with a ledge out to the side at the top: pull the column's middle out
    for (int y = 1; y <= 4; y++) w.set(30, gy + y, 0, brick);
    w.set(31, gy + 4, 0, brick);
    settle(2);
    size_t before = bodies.list().size();
    bodies.grabWorld(ivec3(30, gy + 2, 0), 6.0f);
    bodies.setHoldTarget(vec3(30.5f, gy + 2.5f, 6.5f), vec3(0, 0, -1));
    settle(2);
    Body* held = bodies.find(bodies.heldId());
    CHECK(held && held->shape->count == 1);
    CHECK(w.get(30, gy + 2, 0) == 0);
    CHECK(w.get(30, gy + 1, 0) == brick);  // the rest of the column stays where it was...
    bodies.release();
    settle(5);
    // ...and the part above, now on nothing, came down as one body (plus the dropped block)
    CHECK(w.get(30, gy + 3, 0) == 0 && w.get(31, gy + 4, 0) == 0);
    CHECK(bodies.list().size() == before + 2);
  }
  // a command block that falls keeps its commands: parked while loose, back in the world where it lands (it merges
  // as soon as it rests), and the commands of one that goes are gone
  {
    cmd::CmdBlocks cb(reg);
    cmd::carryWithBodies(bodies, [&]() { return &cb; });
    auto prevChange = w.onChange;
    w.onChange = [&](ivec3 pp, uint32_t o, uint32_t n, int flags) {
      prevChange(pp, o, n, flags);
      cb.cellChanged(pp, n);
    };
    uint32_t cmdS = reg.simple(reg.modelFull, reg.textureId("command"));
    ivec3 P(40, gy + 6, 4);
    w.set(P.x, P.y, P.z, cmdS);
    cmd::CmdBlock data;
    data.text = "say hi";
    data.trigger = cmd::TR_EVERY;
    data.param = 2;
    cb.set(P, data);
    settle(5);
    CHECK(w.get(P.x, P.y, P.z) == 0);
    int landedY = -1;
    for (int y = gy; y < P.y; y++)
      if (w.get(P.x, y, P.z) == cmdS) landedY = y;
    CHECK(landedY == gy + 1);  // (on the ground, a world cell again)
    const cmd::CmdBlock* got = cb.get(ivec3(P.x, landedY, P.z));
    CHECK(got && got->text == "say hi" && got->trigger == cmd::TR_EVERY && got->param == 2);
    CHECK(cb.parkedCount() == 0 && !cb.get(P));
    w.set(P.x, landedY, P.z, 0);
    CHECK(cb.size() == 0);
    bodies.onDetach = nullptr;
    bodies.onMerge = nullptr;
    bodies.mergeWhenResting = nullptr;
    bodies.onDiscard = nullptr;
    w.onChange = prevChange;
  }
  // carried bodies turn: a 3x1x1 bar turned a quarter about the vertical lies along z and collides that way, a
  // 15 degree turn keeps it standing on its own layer, the turn survives saving, and a ray finds it where it is drawn
  {
    // (its middle block coloured: bodies keep colours, and are saved in the newer format only then)
    CHECK(bodies.save()[4] == 2);
    const uint32_t redBrick = reg.simple(reg.modelFull, reg.textureId("stone_bricks"), 0, reg.internPaint(Paint::of(0xc03020u)));
    for (int x = 50; x <= 52; x++) w.set(x, gy + 9, 0, x == 51 ? redBrick : brick);
    settle(5);
    Body* bar = nullptr;
    for (auto& b : bodies.list())
      if (b->look->count == 3 && b->look->size.x == 3) bar = b.get();
    CHECK(bar != nullptr);
    if (bar) {
      uint32_t id = bar->id;
      bodies.grabBody(id, 6.0f);
      bodies.setHoldTarget(vec3(51.5f, gy + 3.5f, 7.5f), vec3(0, 0, -1));
      settle(1);
      bar = bodies.find(id);
      CHECK(bar && bar->state == Body::Held);
      vec3 P0 = bar->pivot();
      bodies.turnHeld(qaxis(vec3(0, 1, 0), PI / 2));
      bar = bodies.find(id);
      CHECK(bar->turned && bar->shape->size == ivec3(1, 1, 3) && bar->look->size == ivec3(3, 1, 1));
      CHECK(length(bar->pivot() - P0) < 1e-3f);  // turned about its centre
      vec3 lp(0.3f, 0.6f, 0.2f);
      CHECK(length(bar->toLocal(bar->toWorld(lp)) - lp) < 1e-4f);
      // the ray down onto the drawn bar's end (now along z) hits its cell 0 or 2
      vec3 endW = bar->toWorld(vec3(0.5f, 1.0f, 0.5f));
      BodyHit h = bodies.raycast(endW + vec3(0, 3, 0), vec3(0, -1, 0), 10);
      CHECK(h.hit && h.body == id && h.cell == ivec3(0, 0, 0) && h.face == 2);
      bodies.turnHeld(qaxis(vec3(0, 1, 0), PI / 12));
      bar = bodies.find(id);
      CHECK(bar->turned && bar->shape->size.y == 1 && bar->shape->count >= 3);
      bodies.turnHeld(vec4(0, 0, 0, 1));
      bar = bodies.find(id);
      CHECK(!bar->turned && bar->shape == bar->look);
      bodies.turnHeld(qaxis(vec3(0, 1, 0), PI / 2));
      bodies.release();
      settle(5);
      bar = bodies.find(id);
      CHECK(bar && bar->turned && bar->state == Body::Resting);
      if (bar) {
        vec3 P1 = bar->pivot();
        std::vector<uint8_t> data = bodies.save();
        Bodies again;
        again.init(&w);
        again.load(data);
        Body* b2 = nullptr;
        for (auto& b : again.list())
          if (b->look->size == ivec3(3, 1, 1) && b->turned) b2 = b.get();
        CHECK(b2 && b2->shape->size == ivec3(1, 1, 3) && length(b2->pivot() - P1) < 1e-3f);
        CHECK(data.size() > 4 && data[4] == 3);
        CHECK(b2 && std::count(b2->look->cells.begin(), b2->look->cells.end(), redBrick) == 1);
        again.clear();
      }
    }
  }
  // a pushed body glides to the cell it was pushed into instead of jumping there
  {
    Body* any = nullptr;
    for (auto& b : bodies.list())
      if (b->state == Body::Resting && !b->turned && b->look->count == 1) any = b.get();
    CHECK(any != nullptr);
    if (any) {
      uint32_t id = any->id;
      vec3 p0 = any->pos;
      AABB player{p0 + vec3(-1.8f, 0.0f, 0.05f), p0 + vec3(0.0f, 2.0f, 0.95f)};  // standing against its -x side
      bodies.pushFrom(player, vec3(0.2f, 0, 0));
      any = bodies.find(id);
      CHECK(any && std::fabs(any->pos.x - (p0.x + 1)) < 1e-4f && std::fabs(any->slide.x + 1) < 1e-4f);
      settle(1);
      any = bodies.find(id);
      CHECK(any && std::fabs(any->slide.x) < 1e-4f);
    }
  }
  w.onChange = nullptr;
  bodies.clear();
}

// Explosives: a lump of TNT on flat ground opens a crater, scorches its walls, throws sand, sets off a charge close
// by and leaves one far away; reach grows with the cube root of the energy; nuclear sets things on fire. The sounds
// are made, audible and bounded.
static void testBlasts(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  CHECK(reg.textureId("tnt") >= 0 && reg.textureId("nuclear") >= 0 && reg.texChar >= 0);
  // reach: the cube root of the energy, capped
  CHECK(std::fabs(Blasts::reachFor(1, false) - 8.0f) < 0.01f);
  CHECK(std::fabs(Blasts::reachFor(27, false) - 24.0f) < 0.01f);
  CHECK(Blasts::reachFor(8, false) < Blasts::reachFor(64, false));
  CHECK(Blasts::reachFor(1e9f, false) <= 56.0f && Blasts::reachFor(1e9f, true) <= 90.0f);
  CHECK(Blasts::reachFor(1e9f, true) > Blasts::reachFor(1e9f, false));
  GenParams p;
  p.applyPreset(4);
  p.vegetation = 0;
  p.trees = 0;
  World w(reg);
  w.init(p, pathJoin(tmp, "blastworld"));
  CHECK(loadAround(w, vec3(0, 12, 0)));
  int gy = groundY(w, 0, 0);
  CHECK(gy > -100);
  uint32_t tnt = reg.simple(reg.modelFull, reg.textureId("tnt"));
  uint32_t sand = reg.simple(reg.modelFull, reg.textureId("sand"));
  CHECK(reg.explosiveOf(tnt) == 1.0f);
  // a 3x3x3 lump on the ground, sand 8 away, a single charge 6 away and one 40 away
  std::vector<ivec3> lump;
  for (int y = 1; y <= 3; y++)
    for (int z = -1; z <= 1; z++)
      for (int x = -1; x <= 1; x++) {
        ivec3 q(x, gy + y, z);
        w.set(q, tnt);
        lump.push_back(q);
      }
  for (int z = -1; z <= 1; z++) w.set(8, gy + 1, z, sand);
  const ivec3 nearCharge(-6, gy + 1, 0), farCharge(-40, gy + 1, 0);
  w.set(nearCharge, tnt);
  w.set(farCharge, tnt);
  BlastResult r;
  Blasts::compute(w, lump, 7, r);
  CHECK(std::fabs(r.energy - 27.0f) < 0.01f);
  CHECK(std::fabs(r.reach - 24.0f) < 0.01f);
  CHECK(!r.nuclear);
  CHECK(r.edits.size() == r.expect.size());
  CHECK(r.destroyed > 50);  // a crater
  CHECK(r.charred > 0);     // scorched walls
  CHECK(r.thrown > 0);      // the sand flew
  // the lump itself is gone, and the ground under it
  auto finalOf = [&](ivec3 q, uint32_t& out) {
    bool found = false;
    for (auto& e : r.edits)
      if (e.first == q) { out = e.second; found = true; }
    return found;
  };
  uint32_t s0 = 1;
  CHECK(finalOf(ivec3(0, gy + 2, 0), s0) && s0 == 0);
  CHECK(finalOf(ivec3(0, gy, 0), s0) && s0 == 0);
  // the crater is scorched: some edits mix char in
  int chars = 0;
  for (auto& e : r.edits) {
    if (!e.second) continue;
    const BlockState& st = reg.state(e.second);
    for (int i = 0; i < st.n; i++)
      if (st.l[i].texB == (uint16_t)reg.texChar || st.l[i].texA == (uint16_t)reg.texChar) { chars++; break; }
  }
  CHECK(chars > 0);
  // nearest first (so the crater opens outward)
  bool ordered = true;
  for (size_t i = 1; i < r.edits.size(); i++) {
    auto at = [&](ivec3 q) { return vec3((float)q.x + 0.5f, (float)q.y + 0.5f, (float)q.z + 0.5f) - r.centre; };
    vec3 a = at(r.edits[i - 1].first), b = at(r.edits[i].first);
    if (length(a) > length(b) + 1.5f) { ordered = false; break; }
  }
  CHECK(ordered);
  // the near charge goes off next; the far one is out of reach
  bool nearChained = false, farChained = false;
  for (ivec3 q : r.chain) {
    nearChained |= q == nearCharge;
    farChained |= q == farCharge;
  }
  CHECK(nearChained);
  CHECK(!farChained);
  // the same blast works out the same way (the host and a replay agree)
  BlastResult r2;
  Blasts::compute(w, lump, 7, r2);
  CHECK(r2.edits == r.edits);
  // twice the lump, a bigger crater
  std::vector<ivec3> lump2 = lump;
  for (int y = 4; y <= 6; y++)
    for (int z = -1; z <= 1; z++)
      for (int x = -1; x <= 1; x++) {
        ivec3 q(x, gy + y, z);
        w.set(q, tnt);
        lump2.push_back(q);
      }
  BlastResult r3;
  Blasts::compute(w, lump2, 7, r3);
  CHECK(r3.reach > r.reach && r3.destroyed > r.destroyed);
  // nuclear: wider, and what it reaches burns
  uint32_t nuke = reg.simple(reg.modelFull, reg.textureId("nuclear"));
  uint32_t planks = reg.simple(reg.modelFull, reg.textureId("planks_oak"));
  for (int z = -3; z <= 3; z++)
    for (int y = 1; y <= 3; y++) w.set(30, gy + y, z, planks);
  w.set(ivec3(20, gy + 1, 20), nuke);
  BlastResult rn;
  Blasts::compute(w, {ivec3(20, gy + 1, 20)}, 9, rn);
  CHECK(rn.nuclear);
  CHECK(rn.reach > r3.reach);
  CHECK(rn.burning > 0);
  CHECK(rn.destroyed > r3.destroyed);

  // sounds: something to hear, never past full scale, nuclear longer and deeper than TNT
  auto check = [&](const std::vector<float>& v, float minPeak) {
    bool finite = true;
    float peak = 0;
    for (float x : v) {
      finite &= std::isfinite(x);
      peak = std::max(peak, std::fabs(x));
    }
    CHECK(finite);
    CHECK(peak > minPeak && peak <= 1.0f);
  };
  auto boom = Audio::synthBoom(1, 27, false), nboom = Audio::synthBoom(1, 216, true);
  CHECK(boom.size() > (size_t)Audio::kRate);  // more than a second, with the rumble
  CHECK(nboom.size() > boom.size());
  check(boom, 0.2f);
  check(nboom, 0.2f);
  auto fuse = Audio::synthFuse(2, 2.5f, false);
  CHECK(std::abs((int)fuse.size() - (int)(2.5f * Audio::kRate)) < Audio::kRate / 2);
  check(fuse, 0.02f);
  check(Audio::synthFuse(2, 4.0f, true), 0.02f);
  // different seeds, different booms (no two blasts sound exactly alike)
  CHECK(Audio::synthBoom(2, 27, false) != boom);
}

static void testModImport(Content& c, const std::string& tmp) {
  std::string src = "-- hello mod\ngame.texture{name = \"test_tex\", base = \"stone\"}\n";
  std::vector<uint8_t> bytes(src.begin(), src.end());
  std::string msg;
  bool ok = c.mods.importBytes("hello.lua", bytes, msg);
  CHECK(ok);
  c.mods.scan();
  CHECK(c.mods.find("hello") >= 0);
  CHECK(c.mods.remove("hello"));
  // a file whose name does not say (Android's picker can give no name): a .lua is text, a zip starts with PK
  msg.clear();
  CHECK(c.mods.importBytes("", bytes, msg) && c.mods.find("mod") >= 0);
  CHECK(c.mods.remove("mod"));
  msg.clear();
  CHECK(c.mods.importBytes("palace.txt", bytes, msg) && c.mods.find("palace") >= 0);
  CHECK(c.mods.remove("palace"));
  {
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    CHECK(mz_zip_writer_init_heap(&z, 0, 0));
    CHECK(mz_zip_writer_add_mem(&z, "zipped/init.lua", src.data(), src.size(), MZ_BEST_SPEED));
    void* p = nullptr;
    size_t n = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&z, &p, &n));
    std::vector<uint8_t> zb((uint8_t*)p, (uint8_t*)p + n);
    mz_zip_writer_end(&z);
    msg.clear();
    CHECK(c.mods.importBytes("msf:31", zb, msg) && c.mods.find("zipped") >= 0);
    CHECK(c.mods.remove("zipped"));
  }
  std::vector<uint8_t> bin = {0x89, 'P', 'N', 'G', 0, 0, 1};
  msg.clear();
  CHECK(!c.mods.importBytes("picture.png", bin, msg) && msg.find("not a .lua or .zip") != std::string::npos);
  // a mistake in how it is written is said on import, with the line
  std::string bad = "local x = 1\nif x then\n  print('hi')\n";
  msg.clear();
  CHECK(c.mods.importBytes("broken.lua", std::vector<uint8_t>(bad.begin(), bad.end()), msg));
  CHECK(msg.find("broken/init.lua:") != std::string::npos);
  CHECK(c.mods.remove("broken"));
  (void)tmp;
}

// Texture surfaces: every texture's roughness, metal, relief and parallax shape in range, the pattern's own where the
// texture says nothing, a mod's values clamped, and the bytes the renderer's texture table gets.
// (Adds textures to the registry: runs after the tests that list every texture.)
static void testSurfaces(Content& c) {
  Registry& reg = c.reg;
  bool inRange = true, metals = true, clear = true;
  for (int i = 0; i < reg.textureCount(); i++) {
    const TextureDef& t = reg.tex(i);
    inRange &= t.roughness >= 0 && t.roughness <= 1 && t.metal >= 0 && t.metal <= 1 && t.relief >= 0 && t.relief <= 4 &&
               t.parallax >= 0 && t.parallax < PAR_COUNT;
    // (aged copper's verdigris is a mineral crust over it, not a metal)
    if (t.pattern == PAT_METAL && t.metal < 0.9f && t.name != "copper_aged") metals = false, std::printf("  %s: metal %.2f\n", t.name.c_str(), t.metal);
    // a metal's colour is its reflectance at normal incidence, and no real metal reflects less than about half
    // the light (the shader squares the colour: linear = c^2)
    if (t.metal >= 0.9f) {
      uint32_t k = t.colors[1];
      float rf = ((k & 255) / 255.0f) * ((k & 255) / 255.0f), gf = (((k >> 8) & 255) / 255.0f) * (((k >> 8) & 255) / 255.0f);
      float bf = (((k >> 16) & 255) / 255.0f) * (((k >> 16) & 255) / 255.0f);
      if (0.2126f * rf + 0.7152f * gf + 0.0722f * bf < 0.45f) metals = false, std::printf("  %s: a metal reflecting %.2f\n", t.name.c_str(), 0.2126f * rf + 0.7152f * gf + 0.0722f * bf);
    }
    if ((t.pattern == PAT_GLASS || t.pattern == PAT_WATER || t.pattern == PAT_ICE) && t.roughness > 0.15f)
      clear = false, std::printf("  %s: roughness %.2f\n", t.name.c_str(), t.roughness);
  }
  CHECK(inRange);
  CHECK(metals);  // metal blocks are metal, reflecting as real metals do
  CHECK(clear);   // glass, water and ice are smooth
  std::string err;
  bool ok = c.mods.lua.run(R"(
    game.pattern{ name = "t_surf", glsl = "c = tdef(t, 2); gHeight = 0.5;", roughness = 0.2, metal = 3, relief = 9 }
    game.texture{ name = "t_surf_a", pattern = "t_surf" }
    game.texture{ name = "t_surf_b", pattern = "t_surf", roughness = 0.9, relief = 0 }
    game.texture{ name = "t_surf_c", pattern = "bricks" }
    game.texture{ name = "t_surf_d", pattern = "stone", parallax = "grid", metal = 0.5, roughness = -2 }
    game.texture{ name = "t_surf_e", pattern = "stone", parallax = 3 }
  )", "test_surfaces", err);
  if (!err.empty()) std::printf("lua: %s\n", err.c_str());
  CHECK(ok);
  auto T = [&](const char* n) -> const TextureDef& { int id = reg.textureId(n); return reg.tex(id < 0 ? 0 : id); };
  // the pattern's own, clamped
  CHECK(std::fabs(T("t_surf_a").roughness - 0.2f) < 1e-6f && T("t_surf_a").metal == 1.0f && T("t_surf_a").relief == 4.0f);
  // the texture's own over the pattern's
  CHECK(std::fabs(T("t_surf_b").roughness - 0.9f) < 1e-6f && T("t_surf_b").metal == 1.0f && T("t_surf_b").relief == 0.0f);
  SurfaceDefaults bricks = patternSurface(PAT_BRICKS), stone = patternSurface(PAT_STONE);
  CHECK(T("t_surf_c").roughness == bricks.roughness && T("t_surf_c").relief == bricks.relief && T("t_surf_c").parallax == bricks.parallax);
  CHECK(T("t_surf_d").parallax == PAR_GRID && T("t_surf_d").metal == 0.5f && T("t_surf_d").roughness == stone.roughness);
  CHECK(T("t_surf_e").parallax == PAR_BOARDS);
  err.clear();
  CHECK(!c.mods.lua.run("game.texture{ name = \"t_surf_f\", parallax = \"wobbly\" }", "test_surfaces2", err));
  CHECK(err.find("parallax") != std::string::npos);
  // the texture table row: texel 7 holds roughness, metal, relief / 4 and the shape
  TextureDef t;
  t.pattern = PAT_TILES;
  t.params[0] = 77;
  t.colors[0] = 0x11223344u;
  t.glow = 8;
  t.roughness = 0.5f;
  t.metal = 1;
  t.relief = 2;
  t.parallax = PAR_GRID;
  uint8_t b[TEXDEF_BYTES];
  packTexDef(t, b);
  CHECK(b[0] == PAT_TILES && b[4] == 77 && b[8] == 0x44 && b[11] == 0x11);
  CHECK(b[24] == 128 && b[25] == 128 && b[26] == 128 && b[27] == 64);  // glow 8 of 16; ior unset: 1.5
  CHECK(b[32] == 0 && b[33] == 51);  // no film (its index 1.4)
  CHECK(b[28] == 128 && b[29] == 255 && b[30] == 128 && b[31] == PAR_GRID);
  // optics: index (n - 1) / 2 in byte 27, a film's thickness / 4 nm and (its index - 1) / 2 in texel 8
  t.ior = 1.33f; t.film = 300; t.filmIor = 2.0f;
  packTexDef(t, b);
  CHECK(b[27] == 42 && b[32] == 75 && b[33] == 128);
  // the textures' optics as the game reads them: defaults by pattern, a mod's own values clamped
  Registry& r2 = c.reg;
  CHECK(std::fabs(r2.tex(r2.textureId("water")).ior - 1.33f) < 1e-3f && std::fabs(r2.tex(r2.textureId("glass")).ior - 1.52f) < 1e-3f);
  CHECK(std::fabs(r2.tex(r2.textureId("stone")).ior - 1.5f) < 1e-3f && r2.tex(r2.textureId("stone")).film == 0);
  CHECK(r2.tex(r2.textureId("titanium")).film == 55 && std::fabs(r2.tex(r2.textureId("titanium")).filmIor - 2.4f) < 1e-3f);
  CHECK(c.mods.lua.run("game.texture{ name = \"t_surf_o\", pattern = \"metal\", ior = 9, film = 5000, film_ior = 0.5 }", "test_surfaces3", err));
  const TextureDef& to = r2.tex(r2.textureId("t_surf_o"));
  CHECK(to.ior == 3.0f && to.film == 1020.0f && to.filmIor == 1.0f);
  // light given follows the glow drawn: weighed by each texel's glow once measured, the plain average before
  {
    Registry& rg = c.reg;
    int lt = rg.textureId("lamp_warm");
    TextureDef keep = rg.tex(lt);
    rg.setAlbedo(lt, vec3(0.5f, 0.4f, 0.3f), 1.0f);
    CHECK(std::fabs(rg.tex(lt).emission.x - 0.5f * keep.glow) < 1e-3f);
    rg.setAlbedo(lt, vec3(0.5f, 0.4f, 0.3f), 1.0f, vec3(0.25f, 0.2f, 0.15f));
    CHECK(std::fabs(rg.tex(lt).emission.x - 0.25f * keep.glow) < 1e-3f && std::fabs(rg.tex(lt).albedo.x - 0.5f) < 1e-6f);
    rg.setAlbedo(lt, keep.albedo, keep.opacity, keep.glowAlbedo);
  }
}

// the blocks reflections trace (WorldGrid::packChunk): what rays stop at, and the light each sends back
static void testWorldGrid(Content& c) {
  Registry& reg = c.reg;
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
  uint32_t water = reg.simple(reg.modelFull, reg.textureId("water"));
  uint32_t glass = reg.simple(reg.modelFull, reg.textureId("glass"));
  uint32_t lamp = reg.simple(reg.modelFull, reg.textureId("lamp_warm"));
  std::vector<uint32_t> cells(CS3, 0);
  cells[(size_t)cidx(1, 0, 0)] = stone;   // lit on its side and top
  cells[(size_t)cidx(2, 0, 0)] = stone;   // light not known
  cells[(size_t)cidx(3, 0, 0)] = water;
  cells[(size_t)cidx(4, 0, 0)] = glass;
  cells[(size_t)cidx(5, 0, 0)] = lamp;
  cells[(size_t)cidx(9, 9, 9)] = stone;   // lit on its top only
  std::vector<WorldGrid::FaceAcc> faces(CS3);
  faces[(size_t)cidx(1, 0, 0)].side = vec3(0.5f, 0.5f, 0.5f);
  faces[(size_t)cidx(1, 0, 0)].ns = 1;
  faces[(size_t)cidx(1, 0, 0)].top = vec3(2.0f, 2.0f, 2.0f);
  faces[(size_t)cidx(1, 0, 0)].nt = 1;
  faces[(size_t)cidx(9, 9, 9)].top = vec3(3.0f, 3.0f, 3.0f);
  faces[(size_t)cidx(9, 9, 9)].nt = 1;
  std::vector<uint8_t> out((size_t)CS3 * 4), occ(512);
  WorldGrid::packChunk(reg, cells.data(), &faces, out.data(), occ.data());
  auto at = [&](int x, int y, int z) { return &out[(size_t)((z * CS + y) * CS + x) * 4]; };
  vec3 al = reg.state(stone).albedo;
  CHECK(at(0, 0, 0)[3] == 0 && at(3, 0, 0)[3] == 0 && at(4, 0, 0)[3] == 0);  // air, water and glass: rays go on
  const uint8_t* a = at(1, 0, 0);
  float side = (a[0] / 255.0f) * (a[0] / 255.0f) * 8.0f, k = (a[3] - 1) / 253.0f;
  CHECK(a[3] > 0 && a[3] < 255 && std::fabs(side - al.x * 0.5f) < 0.02f);
  CHECK(std::fabs(k * k * 8.0f - 4.0f) < 0.1f);  // its top 4 times as bright as its sides
  const uint8_t* b = at(2, 0, 0);
  CHECK(b[3] == 255 && std::fabs((b[0] / 255.0f) * (b[0] / 255.0f) - al.x) < 0.01f);
  const uint8_t* g = at(9, 9, 9);
  float k9 = (g[3] - 1) / 253.0f;
  CHECK(std::fabs((g[0] / 255.0f) * (g[0] / 255.0f) * 8.0f - std::min(al.x * 3.0f, 8.0f)) < 0.05f && std::fabs(k9 * k9 * 8.0f - 1.0f) < 0.05f);
  const uint8_t* l = at(5, 0, 0);
  vec3 em = reg.state(lamp).emission;
  CHECK(l[3] > 0 && l[3] < 255 && std::fabs((l[0] / 255.0f) * (l[0] / 255.0f) * 8.0f - std::min(em.x, 8.0f)) < 0.1f);
  CHECK(occ[0] == 255 && occ[(2 * 8 + 2) * 8 + 2] == 255 && occ[1] == 255 && occ[(7 * 8 + 7) * 8 + 7] == 0);
  // light not known for the whole chunk: every block shows its own colour, to be lit as the reflecting place is
  WorldGrid::packChunk(reg, cells.data(), nullptr, out.data(), occ.data());
  CHECK(at(1, 0, 0)[3] == 255 && at(9, 9, 9)[3] == 255 && at(5, 0, 0)[3] > 0 && at(5, 0, 0)[3] < 255);
}

// cave culling: chunk face connectivity and the visibility search
static void testOcclusion(Content& c) {
  Registry& reg = c.reg;
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
  uint32_t glass = reg.simple(reg.modelFull, reg.textureId("glass"));
  std::vector<uint32_t> cells((size_t)PAD * PAD * PAD, 0);
  CHECK(chunkConnectivity(reg, cells.data()) == CONN_ALL);  // all air
  std::fill(cells.begin(), cells.end(), stone);
  CHECK(chunkConnectivity(reg, cells.data()) == 0);         // solid rock
  std::fill(cells.begin(), cells.end(), glass);
  CHECK(chunkConnectivity(reg, cells.data()) == CONN_ALL);  // glass can be seen through
  // rock with one tunnel along x
  std::fill(cells.begin(), cells.end(), stone);
  for (int x = 0; x < CS; x++) cells[pidx(x, 5, 5)] = 0;
  uint16_t tunnel = chunkConnectivity(reg, cells.data());
  CHECK(connected(tunnel, 0, 1));
  CHECK(!connected(tunnel, 0, 2) && !connected(tunnel, 1, 4) && !connected(tunnel, 2, 3));
  // an L-shaped cave from -x up to +y
  std::fill(cells.begin(), cells.end(), stone);
  for (int x = 0; x <= 7; x++) cells[pidx(x, 7, 9)] = 0;
  for (int y = 7; y < CS; y++) cells[pidx(7, y, 9)] = 0;
  uint16_t ell = chunkConnectivity(reg, cells.data());
  CHECK(connected(ell, 1, 2) && !connected(ell, 0, 1) && !connected(ell, 1, 3));

  // the search: camera near the top of chunk (0,0,0) looking along +x
  Camera cam;
  cam.pos = vec3(16, 30, 16);
  cam.yaw = PI / 2;
  cam.pitch = 0;
  cam.w = cam.h = 100;
  cam.update();
  Occlusion occ;
  for (int x = -2; x <= 5; x++)
    for (int y = -2; y <= 2; y++)
      for (int z = -2; z <= 2; z++) occ.set(ivec3(x, y, z), CONN_ALL);
  occ.update(cam, true);
  CHECK(occ.visible(ivec3(0, 0, 0)) && occ.visible(ivec3(3, 0, 0)));
  CHECK(!occ.visible(ivec3(-2, 0, 0)));  // behind the camera
  occ.set(ivec3(1, 0, 0), 0);            // a wall of rock in front
  occ.update(cam, true);
  CHECK(occ.visible(ivec3(1, 0, 0)));    // the wall itself is seen
  CHECK(!occ.visible(ivec3(2, 0, 0)) && !occ.visible(ivec3(3, 0, 0)));  // what is behind it is not
  CHECK(occ.visible(ivec3(2, 1, 0)));    // over the top of it is
  cam.pos = vec3(16, 4, 16);             // from low down, the wall hides that too
  cam.update();
  occ.update(cam, true);
  CHECK(!occ.visible(ivec3(2, 1, 0)));
  cam.pos = vec3(16, 30, 16);
  cam.update();
  occ.set(ivec3(1, 0, 0), tunnel);       // a tunnel through the wall
  occ.update(cam, true);
  CHECK(occ.visible(ivec3(2, 0, 0)) && occ.visible(ivec3(3, 0, 0)));
  occ.set(ivec3(1, 0, 0), 0);
  occ.update(cam, false);                // culling off: everything counts as visible
  CHECK(occ.visible(ivec3(3, 0, 0)));
}

// The 3D resolution Auto: simulated devices whose GPU time grows with the pixel count (scale^2).
static void testResolutionAuto() {
  const double target = 1000.0 / 60.0;
  // run `secs` of frames; gpuFull: GPU ms at full resolution; timer: GPU timing available; frames wait for the
  // next display refresh (vsync), and take at least minFrame ms (a display or power mode limited to 30 fps);
  // reported: the GPU time the driver reports, if not the real one; returns the scale changes in the last 5 s
  auto run = [&](ResolutionAuto& ra, double gpuFull, double cpu, bool timer, double secs, double minFrame = 0,
                 double reported = -1) {
    int changes = 0;
    float last = ra.scale;
    for (double t = 0; t < secs;) {
      double gpu = gpuFull * ra.scale * ra.scale;
      double frame = std::max(minFrame, std::max(cpu, gpu));
      frame = std::ceil(frame / target - 1e-6) * target;  // vsync
      ra.update(frame / 1000.0, timer ? (reported >= 0 ? reported : gpu) : -1, cpu, target);
      t += frame / 1000.0;
      if (ra.scale != last && t > secs - 5) changes++;
      last = ra.scale;
    }
    return changes;
  };
  {  // a phone at 60 ms per frame at full resolution: about 0.47 fits 13.3 ms of GPU time
    ResolutionAuto ra;
    int ch = run(ra, 60, 4, true, 20);
    CHECK(ra.scale > 0.42f && ra.scale < 0.52f);
    CHECK(60 * ra.scale * ra.scale < target);
    CHECK(ch <= 1);  // settled
  }
  {  // fast device: stays sharp
    ResolutionAuto ra;
    run(ra, 6, 4, true, 10);
    CHECK(ra.scale == 1.0f);
  }
  {  // CPU-bound (40 ms of CPU work, little GPU work): lowering resolution would not help
    ResolutionAuto ra;
    run(ra, 8, 40, true, 10);
    CHECK(ra.scale == 1.0f);
    ResolutionAuto rb;
    run(rb, 8, 40, false, 10);
    CHECK(rb.scale == 1.0f);
  }
  {  // no GPU timing: the frame time alone (with vsync) finds a scale that holds 60 fps
    ResolutionAuto ra;
    run(ra, 60, 4, false, 60);
    CHECK(60 * ra.scale * ra.scale <= target);
    CHECK(ra.scale >= 0.45f);
  }
  {  // too slow even at the lowest scale: stops at the minimum
    ResolutionAuto ra;
    run(ra, 400, 4, true, 20);
    CHECK(ra.scale == ResolutionAuto::MIN);
  }
  {  // a timer that reports a tiny GPU time while frames are slow (a tile-based GPU timed before it draws):
     // not believed; the frame time finds the scale, as without a timer
    ResolutionAuto ra;
    run(ra, 60, 4, true, 60, 0, 0.6);
    CHECK(60 * ra.scale * ra.scale <= target);
    CHECK(ra.scale >= 0.45f);
  }
  {  // frames held at 30 fps by the display, GPU and CPU idle: lowering the resolution cannot help, so a trial
     // is undone and not repeated soon; the view stays sharp
    ResolutionAuto ra;
    int ch = run(ra, 5, 4, false, 50, 1000.0 / 30.0);
    CHECK(ra.scale == 1.0f);
    CHECK(ch == 0);
    CHECK(ra.noGain > 0);
    ResolutionAuto rb;  // the same with a working timer: not even tried (with a pause after a trial)
    run(rb, 5, 4, true, 50, 1000.0 / 30.0);
    CHECK(rb.scale == 1.0f);
  }
  {  // slow frames while the scale is set by hand, then Auto is switched on: it acts at once
    ResolutionAuto ra;
    for (int i = 0; i < 3000; i++) ra.update(0.06, 2.0, 4, target, false);  // 3 minutes, an implausible timer
    CHECK(ra.scale == 1.0f);
    run(ra, 60, 4, true, 10, 0, 2.0);
    CHECK(ra.scale < 0.6f);
  }
  {  // a single long stall (loading) does not lower the resolution of a fast device
    ResolutionAuto ra;
    run(ra, 6, 4, false, 5);
    ra.update(3.0, -1, 4, target);
    run(ra, 6, 4, false, 5);
    CHECK(ra.scale == 1.0f);
  }
}

// Distant terrain: coarse voxels follow the terrain the chunks show, tiles mesh into the groups the draws pick
// from (never across an eighth of a tile), edits show in the coarse voxels, and the levels nest.
static void testLod(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  GenParams p;
  p.seed = 4242;
  WorldGen g;
  g.init(p, reg);
  auto groundTop = [&](const CoarseGrid& G, int x, int z) {  // voxel y just above the highest ground cell, or -1
    for (int y = G.ny - 1; y >= 0; y--) {
      uint32_t s = G.cells[G.idx(x, y, z)];
      // (a half top lies half a cell lower)
      if (s && (reg.state(s).flags & SF_FULL_OPAQUE) && !(reg.state(s).flags & SF_LIQUID))
        return (G.y0 + y + 1) * G.s - (G.isHalf(G.idx(x, y, z)) ? G.s / 2 : 0);
    }
    return -1;
  };
  // 1) the ground of each level against the generator's own surface (the tops of the cell's voxel columns, with
  //    their overhangs): its tops go in steps of half a cell, so they lie a quarter of a cell off at most where
  //    the ground is even, an eighth on average
  for (int level : {1, 3, 5}) {
    CoarseGrid G;
    g.generateCoarse(level, 1, -1, G);
    CHECK(G.s == (1 << level) && G.nx == LOD_N + 2 * LOD_PAD && G.nz == G.nx);
    CHECK(G.half.size() == G.cells.size());
    double err = 0, bias = 0;
    int n = 0, far = 0, halves = 0;
    for (int z = LOD_PAD; z < LOD_PAD + LOD_N; z += 5)
      for (int x = LOD_PAD; x < LOD_PAD + LOD_N; x += 5) {
        int top = groundTop(G, x, z);
        if (top < 0) continue;
        const int ax = (G.x0 + x) * G.s, az = (G.z0 + z) * G.s, m = std::min(G.s, 4);
        double real = 0;
        for (int b = 0; b < m; b++)
          for (int a = 0; a < m; a++) real += g.surfaceY(ax + (a * 2 + 1) * G.s / (2 * m), az + (b * 2 + 1) * G.s / (2 * m)) + 1;
        real /= m * m;
        const double e = std::fabs(top - real);
        err += e;
        bias += top - real;
        n++;
        far += e > 1.0 * G.s;
        for (int y = 0; y < G.ny; y++) halves += G.isHalf(G.idx(x, y, z));
      }
    CHECK(n > 50);
    CHECK(err / std::max(1, n) < 0.25 * G.s);          // (whole cells: a quarter of a cell on even ground, and more)
    CHECK(std::fabs(bias) / std::max(1, n) < 0.1 * G.s);  // neither too high nor too low on the whole
    CHECK(far * 20 <= n);                               // and hardly any column a cell off
    CHECK(halves * 5 > n && halves < n);                // about half the columns end in a half top
    if (level == 1) std::printf("lod: level 1 ground off by %.2f voxels on average over %d columns\n", err / std::max(1, n), n);
    // ...and made with whole cells only: no half tops, and the same cells but for the ground's top ones
    CoarseGrid W;
    g.generateCoarse(level, 1, -1, W, false);
    CHECK(W.half.empty() && W.cells.size() == G.cells.size() && W.y0 == G.y0);
    size_t differ = 0, differOther = 0;
    for (size_t k = 0; k < W.cells.size() && k < G.cells.size(); k++) {
      if (W.kind[k] == G.kind[k] && (W.cells[k] == G.cells[k] || G.kind[k] == LC_GROUND)) continue;
      differ++;
      // (air that gained a lower half, and nothing else)
      differOther += !(W.kind[k] == LC_OPEN && G.kind[k] == LC_GROUND && G.isHalf(k));
    }
    CHECK(differ > 0 && differOther == 0);
  }
  // 1b) the same ground from the real voxels: chunks of bare land laid over the tile as edited chunks are. The
  //     tops stay where the generator put them, but for the columns whose share of ground lies at a border of
  //     the rule (its heights are a mean of five samples; the chunk's are counted)
  {
    GenParams bp = p;
    bp.trees = 0;
    bp.details = 0;
    bp.mushrooms = 0;
    bp.structures = 0;
    WorldGen bare;
    bare.init(bp, reg);
    const ivec3 c0(5, -1, -4), cn(2, 3, 2);
    std::vector<uint32_t> vox((size_t)cn.x * cn.y * cn.z * CS3);
    std::vector<ivec3> chunks;
    for (int y = 0; y < cn.y; y++)
      for (int z = 0; z < cn.z; z++)
        for (int x = 0; x < cn.x; x++) {
          chunks.push_back(c0 + ivec3(x, y, z));
          bare.generate(chunks.back(), vox.data() + (((size_t)y * cn.z + z) * cn.x + x) * CS3);
        }
    auto top2 = [&](const CoarseGrid& G, int x, int z, uint32_t& st) {  // the ground's top in half cells, and its block
      for (int y = G.ny - 1; y >= 0; y--) {
        const size_t i = G.idx(x, y, z);
        if (G.kind[i] != LC_GROUND) continue;
        st = G.cells[i];
        return (G.y0 + y + 1) * 2 - (G.isHalf(i) ? 1 : 0);
      }
      st = 0;
      return -1 << 20;
    };
    for (int level = 1; level <= 4; level++) {
      const int s = 1 << level, T = LOD_N * s;
      CoarseGrid G, E;
      bare.generateCoarse(level, floordiv(c0.x * CS, T), floordiv(c0.z * CS, T), G);
      E = G;
      lodOverlayChunks(reg, (uint32_t)bp.seed, E, chunks, [&](ivec3 cc, uint32_t* out) {
        const ivec3 r = cc - c0;
        if (r.x < 0 || r.y < 0 || r.z < 0 || r.x >= cn.x || r.y >= cn.y || r.z >= cn.z) return false;
        std::memcpy(out, vox.data() + (((size_t)r.y * cn.z + r.z) * cn.x + r.x) * CS3, (size_t)CS3 * sizeof(uint32_t));
        return true;
      });
      CHECK(E.half.size() == E.cells.size());
      int n = 0, same = 0, off1 = 0, halves = 0, blocks = 0;
      for (int z = c0.z * CS / s; z < (c0.z + cn.z) * CS / s; z++)
        for (int x = c0.x * CS / s; x < (c0.x + cn.x) * CS / s; x++) {
          uint32_t sg = 0, se = 0;
          const int a = top2(G, x - G.x0, z - G.z0, sg), b = top2(E, x - E.x0, z - E.z0, se);
          n++;
          same += a == b;
          off1 += std::abs(a - b) <= 1;
          halves += b & 1;
          blocks += a == b && sg == se;
        }
      CHECK(n == (cn.x * CS / s) * (cn.z * CS / s));
      CHECK(same * 10 >= n * 7 && off1 * 100 >= n * 99);  // (measured: 78%, 86%, 94% and 88% the same)
      CHECK(halves * 5 > n && halves < n);
      CHECK(blocks * 10 >= same * 9);
    }
  }
  // 2) meshing: quads in group order, each in its group's face and eighth, never across an eighth, light texels
  //    for every cell of every quad
  {
    CoarseGrid G;
    g.generateCoarse(2, 0, 0, G);
    static const int kFaceOf[6] = {2, 0, 1, 4, 5, 3};
    int ty0 = floordiv(G.y0, LOD_N), ty1 = floordiv(G.y0 + G.ny - 1, LOD_N), meshed = 0;
    bool order = true, inGroup = true, inside = true, texels = true, sea = true, layers = true, halfRows = true;
    size_t facesUpDown = 0, leftOut = 0;
    for (int ty = ty0; ty <= ty1; ty++) {
      LodMesh m;
      meshLodTile(reg, G, ty, m);
      if (m.empty()) continue;
      meshed++;
      size_t cells = 0;
      for (int pass = 0; pass < 3; pass++) {
        const uint32_t* gs = m.groupStart[pass];
        order &= gs[0] == 0 && gs[LOD_GROUPS] == m.quads[pass].size();
        for (int k = 0; k < LOD_GROUPS; k++) {
          order &= gs[k] <= gs[k + 1];
          for (uint32_t i = gs[k]; i < gs[k + 1] && i < m.quads[pass].size(); i++) {
            const QuadInst& q = m.quads[pass][i];
            // (sizes in eighths of a cell: the side of a half top is half a cell high, and has one row of texels)
            int f = (q.b >> 20) & 7, oct = (q.b >> 23) & 7, w = q.b & 1023, h = (q.b >> 10) & 1023;
            inGroup &= f == kFaceOf[k >> 4] && oct == (k & 7);
            int pos[3] = {(int)(q.a & 1023), (int)((q.a >> 10) & 1023), (int)((q.a >> 20) & 1023)};
            const int U[6] = {2, 2, 0, 0, 0, 0}, V[6] = {1, 1, 2, 2, 1, 1};
            int u0 = pos[U[f]], v0 = pos[V[f]];
            inside &= (u0 < 256) == (u0 + w <= 256) && (v0 < 256) == (v0 + h <= 256);
            halfRows &= w % 8 == 0 && (h % 8 == 0 || (h == 4 && pass == LOD_FLAT && f != 2 && f != 3));
            cells += (size_t)(w / 8) * ((h + 7) / 8);
            if ((q.b >> 29) & 1) sea &= f == 2 && pass == 2;
          }
        }
        // the layers of the faces up and down: of them a draw takes the tops up to the camera's layer and the
        // undersides above it (Renderer::drawLodTile). Nothing it leaves out may be able to face a camera anywhere
        // in that layer, wherever the camera is, under and over the tile too
        if (pass == 2) continue;
        for (int k = 0; k < LOD_GROUPS; k++) {
          int t;
          if (!LodLayers::index(k, t)) continue;
          const uint32_t a = gs[k], b = gs[k + 1];
          const bool up = t < 16;
          const int half = ((k & 7) >> 1) & 1;
          for (int camLayer = -2; camLayer <= LOD_N + 1; camLayer++) {
            const uint32_t n = m.layers[pass].upTo(t, camLayer - half * (LOD_N / 2), b - a);
            layers &= n <= b - a;
            for (uint32_t i = a; i < b && i < m.quads[pass].size(); i++) {
              const bool drawn = up ? i < a + n : i >= a + n;
              const int y8 = (int)((m.quads[pass][i].a >> 10) & 1023);  // the face's height, in eighths of a cell
              const bool canShow = up ? y8 < (camLayer + 1) * 8 : y8 > camLayer * 8;
              layers &= drawn || !canShow;
              facesUpDown++;
              leftOut += !drawn;
            }
          }
        }
      }
      texels &= cells == m.faces.size() && m.light.empty() && m.color.size() == m.faces.size();
    }
    CHECK(meshed > 0);
    CHECK(order);
    CHECK(inGroup);
    CHECK(inside);
    CHECK(texels);
    CHECK(halfRows);
    CHECK(sea);
    CHECK(layers);
    CHECK(facesUpDown > 1000 && leftOut * 3 > facesUpDown);  // (over all heights of the camera, half are left out)
  }
  // 2b) flat faces: a colour for every face cell, and faces of different materials in one quad where they reflect
  //     alike; the side of a one-cell step in grass has the colour of the grass on top, the wall of a higher step its
  //     own; leaves are closed and hide the ground under them; what glows keeps its material, water its pass
  {
    const uint8_t pr[4] = {110, 150, 160, 0};
    const uint32_t grass = reg.mixed(reg.modelFull, reg.textureId("dirt"), reg.textureId("grass"), MIX_TOP, pr);
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), leaves = reg.simple(reg.modelFull, reg.textureId("leaves"));
    const uint32_t dirt = reg.simple(reg.modelFull, reg.textureId("dirt"));
    const uint32_t lava = reg.simple(reg.modelFull, reg.textureId("lava")), water = reg.simple(reg.modelFull, reg.textureId("water"));
    CHECK(reg.state(grass).slope && (reg.state(lava).flags & SF_EMISSIVE) && reg.state(leaves).alpha[0] == AlphaMode::Cutout);
    CoarseGrid G;
    G.level = 2; G.s = 4;
    G.x0 = G.z0 = -LOD_PAD;
    G.nx = G.nz = LOD_N + 2 * LOD_PAD;
    G.ny = 16;
    G.cells.assign((size_t)G.nx * G.ny * G.nz, 0);
    G.kind.assign(G.cells.size(), LC_OPEN);
    G.waterY.assign((size_t)G.nx * G.nz, -1);
    G.waterFrac.assign((size_t)G.nx * G.nz, 0);
    G.below = stone;
    const int P = LOD_PAD;
    // ground to y = 4: grass and dirt in a chequerboard west of x = 32 (bare rock in its first 8 x 8 cells), grass
    // east of it; from x = 48 one cell higher (a step), from z = 48 two cells higher (a wall)
    auto top = [&](int x, int z) { return 4 + (z >= 48 ? 2 : x >= 48 ? 1 : 0); };
    auto rock = [&](int x, int z) { return x >= 0 && x < 8 && z >= 0 && z < 8; };
    for (int z = -P; z < LOD_N + P; z++)
      for (int x = -P; x < LOD_N + P; x++)
        for (int y = 0; y <= top(x, z); y++)
          G.cells[G.idx(x + P, y, z + P)] = y < top(x, z) || rock(x, z) ? stone : (x < 32 && ((x + z) & 1)) ? dirt : grass;
    // (grass and dirt reflect alike from far away; the rock is a block with a narrower highlight)
    const Material &Mg = reg.material(reg.state(grass).mat[0]), &Md = reg.material(reg.state(dirt).mat[0]);
    const uint32_t glossG = (uint32_t)lodGloss(Mg.a2[0], Mg.metal[0]);
    uint32_t rockSt = 0, glossS = glossG;
    for (int t = 0; t < reg.textureCount() && !rockSt; t++) {
      const TextureDef& d = reg.tex(t);
      if (d.alpha != AlphaMode::Opaque || d.glow > 0 || d.physics != Physics::None || lodGloss(d.faceA2[0], d.faceMetal[0]) == (int)glossG) continue;
      rockSt = reg.simple(reg.modelFull, t);
      const Material& Ms = reg.material(reg.state(rockSt).mat[0]);
      glossS = (uint32_t)lodGloss(Ms.a2[0], Ms.metal[0]);
      if (glossS == glossG || (reg.state(rockSt).flags & SF_EMISSIVE) || !(reg.state(rockSt).flags & SF_FULL_OPAQUE)) rockSt = 0;
    }
    CHECK(rockSt != 0 && glossG == (uint32_t)lodGloss(Md.a2[0], Md.metal[0]) && glossG != glossS);
    for (int z = 0; z < 8; z++)
      for (int x = 0; x < 8; x++) G.cells[G.idx(x + P, 4, z + P)] = rockSt;
    G.cells[G.idx(40 + P, 5, 10 + P)] = leaves;
    G.cells[G.idx(40 + P, 5, 20 + P)] = lava;
    G.cells[G.idx(40 + P, 5, 30 + P)] = water;
    for (bool shaded : {false, true}) {
      LodMesh m;
      meshLodTile(reg, G, 0, m, shaded);
      CHECK(m.color.size() == m.faces.size() && !m.faces.empty());
      // every face cell of the flat quads: its colour, by cell and face
      std::unordered_map<uint32_t, uint16_t> col;
      size_t tops = 0, rocks = 0;
      bool plain = true;
      for (const QuadInst& q : m.quads[LOD_FLAT]) {
        const int f = (q.b >> 20) & 7, w = (q.b & 1023) / 8, h = ((q.b >> 10) & 1023) / 8;
        const bool isTop = f == 2 && (int)((q.a >> 10) & 1023) == 5 * 8;
        // a flat quad carries its gloss and nothing else: the tops of the rock one, of grass and dirt another
        const bool onRock = isTop && rock((int)(q.a & 1023) / 8, (int)((q.a >> 20) & 1023) / 8);
        plain &= q.c < 4096 && (!isTop || q.c == (onRock ? glossS : glossG));
        tops += isTop;
        rocks += onRock;
        for (int i = 0; i < w * h; i++) col[m.faces[q.d + i] & 0x1fffffu] = m.color[q.d + i];
      }
      CHECK(plain && rocks == 1);
      auto at = [&](int x, int y, int z, int f) {
        auto it = col.find(LodFace::pack(x, y, z, f, 0, false, 0));
        return it == col.end() ? -1 : (int)it->second;
      };
      auto near = [&](int c, vec3 want) {  // (to the steps colours are stored in, and the next one for the rounding)
        if (c < 0) return false;
        const vec3 got = lodUnpackColor((uint16_t)c);
        return std::fabs(std::sqrt(got.x) - std::sqrt(want.x)) < 0.07f && std::fabs(std::sqrt(got.y) - std::sqrt(want.y)) < 0.035f &&
               std::fabs(std::sqrt(got.z) - std::sqrt(want.z)) < 0.07f;
      };
      const Material& M = reg.material(reg.state(grass).mat[0]);
      const vec3 topC = shaded ? M.sunlit[0] : M.face[0], sideC = shaded ? M.sunlit[1] : M.face[1];
      CHECK(!near(lodPackColor(topC), sideC));  // (the two are far enough apart to tell)
      CHECK(near(at(40, 4, 40, 2), topC));      // the top of grass
      CHECK(near(at(48, 5, 40, 1), topC));      // the side of a step one cell high: grass goes on down it
      CHECK(near(at(40, 6, 48, 5), sideC));     // the top cell of a wall two cells high: its side
      CHECK(at(40, 5, 48, 5) >= 0 && !near(at(40, 5, 48, 5), topC));  // ...and stone under it
      // the chequerboard's tops (32 x 48 cells of two materials that reflect alike) are a few quads, not one a cell
      CHECK(tops > 0 && tops < 40);
      // leaves: closed, in the flat pass, the ground under them hidden; lava and water not flat
      CHECK(at(40, 5, 10, 2) >= 0 && at(40, 5, 10, 0) >= 0 && at(40, 4, 10, 2) < 0);
      CHECK(at(40, 5, 20, 2) < 0 && at(40, 5, 30, 2) < 0);
      CHECK(m.quads[LOD_MATERIAL].size() == 5 && m.quads[LOD_CLEAR].size() == 5);
      for (const QuadInst& q : m.quads[LOD_MATERIAL]) CHECK((q.c & 0xffffffu) == reg.state(lava).mat[0]);
      // (the ground under lava is hidden as under any whole block; under water it shows)
      CHECK(at(40, 4, 20, 2) < 0 && at(40, 4, 30, 2) >= 0);
      // out of the sun a face with crevices shows less than in it: its shade, only with surface depth
      bool anyShade = false;
      for (uint32_t fc : m.faces) anyShade |= (fc >> 28) != 0;
      CHECK(shaded || !anyShade);
    }
    // what a flat quad says of its faces: the steps of its highlight's width and of the sun and sky it takes
    CHECK(lodGloss(0.1f, 0) == 0 && lodGloss(0.37f, 0) == 1 && lodGloss(0.6f, 0) == 2 && lodGloss(1.0f, 0) == 3 && lodGloss(1.0f, 1.0f) == 11);
    CHECK(lodShareCode(1.0f) == 0 && lodShareCode(0.9f) == 2 && lodShareCode(0.25f) == 15 && lodShareCode(0.0f) == 15 && lodShareCode(1.5f) == 0);
    // the colours a face is stored in: 5, 6 and 5 bits of the square root
    CHECK(lodPackColor(vec3(1, 1, 1)) == 0xffff && lodPackColor(vec3(0, 0, 0)) == 0);
    const vec3 back = lodUnpackColor(lodPackColor(vec3(0.25f, 0.5f, 0.04f)));
    CHECK(std::fabs(back.x - 0.25f) < 0.02f && std::fabs(back.y - 0.5f) < 0.012f && std::fabs(back.z - 0.04f) < 0.01f);
  }
  // 2c) what is smaller than the cells. A structure as a box (CoarseGrid::boxes): its top and four sides, a quad for
  //     each eighth of the tile a face lies in, with a face cell for each cell of a quad's size, in the colours of
  //     its top and its sides; the tops in their groups in the order of their layers, with the ground's. A forest of
  //     trees much smaller than the cells (CoarseGrid::canopy): its share of the colour of the ground's top cell, on
  //     the top and the sides of that cell only, and not under water.
  {
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), planks = reg.simple(reg.modelFull, reg.textureId("planks_oak"));
    const uint32_t bricks = reg.simple(reg.modelFull, reg.textureId("stone_bricks")), water = reg.simple(reg.modelFull, reg.textureId("water"));
    const uint32_t canopy = canopyCube(reg, reg.simple(reg.modelFull, reg.textureId("leaves")), reg.textureId("moss"));
    const int P = LOD_PAD;
    CoarseGrid G;
    G.level = 5; G.s = 32;
    G.x0 = G.z0 = -P;
    G.nx = G.nz = LOD_N + 2 * P;
    G.ny = 10;
    G.cells.assign((size_t)G.nx * G.ny * G.nz, 0);
    G.kind.assign(G.cells.size(), LC_OPEN);
    G.waterY.assign((size_t)G.nx * G.nz, -1);
    G.waterFrac.assign((size_t)G.nx * G.nz, 0);
    G.below = stone;
    // ground to y = 2, a hill to y = 6 in the tile's first 4 x 4 columns, a pond over x, z = 50..53
    for (int z = 0; z < G.nz; z++)
      for (int x = 0; x < G.nx; x++) {
        const bool hill = x >= P && x < P + 4 && z >= P && z < P + 4, pond = x >= P + 50 && x < P + 54 && z >= P + 50 && z < P + 54;
        for (int y = 0; y <= (hill ? 6 : 2); y++) {
          G.cells[G.idx(x, y, z)] = stone;
          G.kind[G.idx(x, y, z)] = LC_GROUND;
        }
        if (pond) {
          G.cells[G.idx(x, 3, z)] = water;
          G.waterY[(size_t)z * G.nx + x] = 3;
          G.waterFrac[(size_t)z * G.nx + x] = 8;
        }
      }
    LodMesh plain, with;
    meshLodTile(reg, G, 0, plain);
    // a house of 12 x 9 x 10 eighths on the ground, in the tile's first eighth; a hall across x = 32 (two eighths)
    G.boxes.push_back(CoarseBox{{(10 + P) * 8 + 3, 24, (12 + P) * 8 + 5}, {(10 + P) * 8 + 15, 33, (12 + P) * 8 + 15}, planks, bricks});
    G.boxes.push_back(CoarseBox{{(30 + P) * 8, 24, (20 + P) * 8}, {(34 + P) * 8 + 4, 40, (21 + P) * 8}, planks, bricks});
    // the forest: all of the ground covered west of x = 8, half of it from there to x = 16, and over the pond
    G.canopy.assign((size_t)G.nx * G.nz, 0);
    G.canopySt.assign((size_t)G.nx * G.nz, canopy);
    for (int z = 0; z < G.nz; z++)
      for (int x = 0; x < G.nx; x++) {
        const int tx = x - P, tz = z - P;
        G.canopy[(size_t)z * G.nx + x] = tx < 8 ? 255 : tx < 16 ? 128 : (tx >= 50 && tx < 54 && tz >= 50 && tz < 54) ? 255 : 0;
      }
    meshLodTile(reg, G, 0, with);
    // 5 quads of the house (one face cell each); of the hall a top, two sides to x and two to z in each of the two
    // eighths and a side to x in each: 4 + 8 + 8 + 2 + 2 face cells
    CHECK(with.quads[LOD_FLAT].size() == plain.quads[LOD_FLAT].size() + 13);
    CHECK(with.faces.size() == plain.faces.size() + 5 + 24 && with.color.size() == with.faces.size());
    const Material &Mp = reg.material(reg.state(planks).mat[0]), &Mb = reg.material(reg.state(bricks).mat[0]);
    const uint32_t glossP = (uint32_t)lodGloss(Mp.a2[0], Mp.metal[0]), glossB = (uint32_t)lodGloss(Mb.a2[1], Mb.metal[1]);
    int houseTops = 0, hallTops = 0, sides = 0;
    bool colours = true;
    for (const QuadInst& q : with.quads[LOD_FLAT]) {
      const int f = (q.b >> 20) & 7, w = q.b & 1023, h = (q.b >> 10) & 1023, y = (q.a >> 10) & 1023;
      if (f == 2 && (y == 33 || y == 40)) {
        (y == 33 ? houseTops : hallTops)++;
        colours &= q.c == glossP && (y == 33 ? w == 12 && h == 10 : h == 8 && (w == 16 || w == 20));
        for (int i = 0; i < std::max(1, w / 8) * std::max(1, h / 8); i++)
          colours &= ((with.faces[q.d + i] >> 18) & 7) == 2 && ((with.faces[q.d + i] >> 21) & 15) == (y == 33 ? 1 : 8);
      } else if (f != 2 && f != 3 && h != 8 && (h == 9 || h == 16)) {
        sides++;
        colours &= q.c == glossB;
      }
    }
    CHECK(houseTops == 1 && hallTops == 2 && sides == 4 + 6 && colours);
    // the tops of each eighth of the tile in the order of their layers: the ground (layer 2), the house (4), the hill
    // (6); and where the layers end, as LodLayers tells it
    bool ordered = true, ends = true;
    for (int oct = 0; oct < 8; oct++) {
      const int grp = lodGroup(2, false, oct);
      int t = 0;
      CHECK(LodLayers::index(grp, t));
      int last = -1;
      std::vector<uint32_t> upTo(32, 0);
      for (uint32_t i = with.groupStart[LOD_FLAT][grp]; i < with.groupStart[LOD_FLAT][grp + 1]; i++) {
        const int layer = ((((int)(with.quads[LOD_FLAT][i].a >> 10) & 1023) - 1) >> 3) & 31;
        ordered &= layer >= last;
        last = layer;
        for (int l = layer; l < 32; l++) upTo[(size_t)l]++;
      }
      const uint32_t all = with.groupStart[LOD_FLAT][grp + 1] - with.groupStart[LOD_FLAT][grp];
      for (int l = 0; l < 32; l++) ends &= with.layers[LOD_FLAT].upTo(t, l, all) == upTo[(size_t)l];
    }
    CHECK(ordered && ends);
    // the forest's colour: the canopy's, darker (leaves miss some of the light), on the tops and the top cells' sides;
    // half of it where half the ground is covered; none on the ground under the pond, nor on the hill's lower sides
    std::unordered_map<uint32_t, uint16_t> col[2];
    for (int k = 0; k < 2; k++) {
      const LodMesh& m = k ? with : plain;
      for (const QuadInst& q : m.quads[LOD_FLAT]) {
        const int w = std::max(1, (int)(q.b & 1023) / 8), h = std::max(1, (int)((q.b >> 10) & 1023) / 8);
        for (int i = 0; i < w * h; i++) col[k][m.faces[q.d + i] & 0x1fffffu] = m.color[q.d + i];
      }
    }
    // (the mean colour of a face of the cells x0..x1, y, z0..z1: their colours are rounded up or down cell by cell)
    auto mean = [&](int k, int x0, int x1, int y, int z0, int z1, int f) {
      vec3 sum(0, 0, 0);
      int n = 0;
      for (int z = z0; z <= z1; z++)
        for (int x = x0; x <= x1; x++) {
          auto it = col[k].find(LodFace::pack(x, y, z, f, 0, false, 0));
          if (it == col[k].end()) return vec3(-1, -1, -1);
          sum += lodUnpackColor(it->second);
          n++;
        }
      return sum * (1.0f / (float)n);
    };
    const Material& Ml = reg.material(reg.state(canopy).mat[0]);
    const vec3 leaf = Ml.sunlit[0], rock = mean(0, 4, 7, 2, 10, 40, 2), full = mean(1, 4, 7, 2, 10, 40, 2), halfC = mean(1, 9, 15, 2, 10, 40, 2);
    auto green = [](vec3 v) { return v.y / std::max(1e-4f, v.x + v.y + v.z); };
    CHECK(rock.x >= 0 && full.x >= 0 && halfC.x >= 0);
    CHECK(green(leaf) > green(rock) + 0.05f && std::fabs(green(full) - green(leaf)) < 0.02f && full.y < leaf.y * 0.7f && full.y > leaf.y * 0.35f);
    const vec3 mid = rock * 0.5f + full * 0.5f;  // (half the ground covered)
    CHECK(std::fabs(halfC.x - mid.x) < 0.01f + 0.05f * mid.x && std::fabs(halfC.y - mid.y) < 0.01f + 0.05f * mid.y && std::fabs(halfC.z - mid.z) < 0.01f + 0.05f * mid.z);
    // the hill: its top and the side of its top cell take the forest's colour, the cells under that keep their own
    const vec3 hillTop = mean(1, 0, 3, 6, 0, 3, 2), hillSide = mean(1, 3, 3, 6, 0, 3, 0), hillLow = mean(1, 3, 3, 4, 0, 3, 0);
    const vec3 rockSide = mean(0, 3, 3, 4, 0, 3, 0), pondBed = mean(1, 50, 53, 2, 50, 53, 2), pondRock = mean(0, 50, 53, 2, 50, 53, 2);
    CHECK(hillTop.x >= 0 && hillSide.x >= 0 && hillLow.x >= 0 && pondBed.x >= 0);
    CHECK(std::fabs(green(hillTop) - green(leaf)) < 0.02f && std::fabs(green(hillSide) - green(leaf)) < 0.03f);
    CHECK(std::fabs(hillLow.y - rockSide.y) < 0.005f && std::fabs(pondBed.y - pondRock.y) < 0.005f);
  }
  // 2d) crossed cards (CoarseGrid::cards): none unless asked for. Asked for, a crown kept as a block is drawn as its
  //     cards instead: one across each axis its outline shows on, through the cell's middle, merged with the card
  //     beside it in their slice (they reflect alike), never with one in the next slice; each face cell of a card has
  //     two texels, the second with the outline seen across that axis. What glows stays a block, and so does water a
  //     card stands in.
  {
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), leaves = reg.simple(reg.modelFull, reg.textureId("leaves"));
    const uint32_t lava = reg.simple(reg.modelFull, reg.textureId("lava")), water = reg.simple(reg.modelFull, reg.textureId("water"));
    const int P = LOD_PAD;
    CoarseGrid G;
    G.level = 1; G.s = 2;
    G.x0 = G.z0 = -P;
    G.nx = G.nz = LOD_N + 2 * P;
    G.ny = 12;
    G.cells.assign((size_t)G.nx * G.ny * G.nz, 0);
    G.kind.assign(G.cells.size(), LC_OPEN);
    G.waterY.assign((size_t)G.nx * G.nz, -1);
    G.waterFrac.assign((size_t)G.nx * G.nz, 0);
    G.below = stone;
    for (int z = 0; z < G.nz; z++)
      for (int x = 0; x < G.nx; x++)
        for (int y = 0; y <= 4; y++) {
          G.cells[G.idx(x, y, z)] = stone;
          G.kind[G.idx(x, y, z)] = LC_GROUND;
        }
    // a crown kept at (20, 6, 20), leaves not kept beside it at (21, 6, 20), lava kept at (30, 6, 30), and in water at
    // (40, 5, 40) leaves seen from above only. Outlines: across x 0x0ff0, across y 0x6666, across z 0x9999
    const uint64_t mk = 0x0ff0ull | (0x6666ull << 16) | (0x9999ull << 32);
    auto gidx = [&](int x, int y, int z) { return G.idx(x + P, y, z + P); };
    G.cells[gidx(20, 6, 20)] = leaves;
    G.kind[gidx(20, 6, 20)] = LC_THIN;
    G.cells[gidx(30, 6, 30)] = lava;
    G.kind[gidx(30, 6, 30)] = LC_GROWN;
    G.cells[gidx(40, 5, 40)] = water;
    G.cards = {{(uint32_t)gidx(20, 6, 20), leaves, mk}, {(uint32_t)gidx(21, 6, 20), leaves, mk}, {(uint32_t)gidx(30, 6, 30), lava, mk},
               {(uint32_t)gidx(40, 5, 40), leaves, 0xffffull << 16}};
    std::sort(G.cards.begin(), G.cards.end(), [](const CoarseCard& a, const CoarseCard& b) { return a.gi < b.gi; });
    LodMesh off, on;
    meshLodTile(reg, G, 0, off);
    meshLodTile(reg, G, 0, on, true, true);
    CHECK(off.quads[LOD_CARD].empty() && off.cardTexels == 0 && off.groupStart[LOD_CARD][LOD_GROUPS] == 0);
    // (by face cell and face: whether a flat or material quad has it)
    auto faceCells = [&](const LodMesh& m) {
      std::unordered_set<uint32_t> s;
      for (int pass : {LOD_FLAT, LOD_MATERIAL, LOD_CLEAR})
        for (const QuadInst& q : m.quads[pass]) {
          const int w = std::max(1, (int)(q.b & 1023) / 8), h = std::max(1, (int)((q.b >> 10) & 1023) / 8);
          for (int i = 0; i < w * h; i++) s.insert(m.faces[q.d + i] & 0x1fffffu);
        }
      return s;
    };
    const std::unordered_set<uint32_t> fOff = faceCells(off), fOn = faceCells(on);
    auto has = [](const std::unordered_set<uint32_t>& s, int x, int y, int z, int f) { return s.count(LodFace::pack(x, y, z, f, 0, false, 0)) != 0; };
    CHECK(has(fOff, 20, 6, 20, 2) && has(fOff, 20, 6, 20, 0) && !has(fOn, 20, 6, 20, 2) && !has(fOn, 20, 6, 20, 0));
    CHECK(off.quads[LOD_MATERIAL].size() == 6 && on.quads[LOD_MATERIAL].size() == 6);  // (the lava)
    CHECK(!off.quads[LOD_CLEAR].empty() && on.quads[LOD_CLEAR].size() == off.quads[LOD_CLEAR].size());  // (the water)
    // the cards: across x two (x = 20 and 21), across y and z one each of two cells, in the water one across y
    const uint32_t* gs = on.groupStart[LOD_CARD];
    CHECK(on.quads[LOD_CARD].size() == 5 && gs[0] == 0 && gs[LOD_GROUPS] == 5);
    int across[3] = {0, 0, 0};
    size_t texels = 0;
    bool placed = true, outlines = true, faces = true, sorted = true;
    for (int k = 0; k < LOD_GROUPS; k++) sorted &= gs[k] <= gs[k + 1];
    for (const QuadInst& q : on.quads[LOD_CARD]) {
      const int f = (q.b >> 20) & 7, w = (q.b & 1023) / 8, h = ((q.b >> 10) & 1023) / 8, n = f / 2;
      const int pos[3] = {(int)(q.a & 1023), (int)((q.a >> 10) & 1023), (int)((q.a >> 20) & 1023)};
      if (f & 1) { faces = false; continue; }
      across[n]++;
      placed &= pos[n] % 8 == 4 && ((q.b >> 28) & 1) && q.c < 4096;
      const bool inWater = pos[1] == 5 * 8 + 4 && n == 1;
      if (inWater) placed &= pos[0] == 40 * 8 && pos[2] == 40 * 8 && w == 1 && h == 1;
      else if (n == 0) placed &= (pos[0] == 20 * 8 + 4 || pos[0] == 21 * 8 + 4) && pos[1] == 48 && pos[2] == 160 && w == 1 && h == 1;
      else placed &= pos[0] == 160 && pos[n] == (n == 1 ? 6 : 20) * 8 + 4 && (n == 1 ? pos[2] : pos[1]) == (n == 1 ? 160 : 48) && w == 2 && h == 1;
      const uint16_t want = inWater ? 0xffff : (uint16_t)((mk >> (16 * n)) & 0xffff);
      for (int i = 0; i < w * h; i++) {
        const uint32_t a = on.faces[q.d + 2 * i], b = on.faces[q.d + 2 * i + 1];
        faces &= ((a >> 18) & 7) == (uint32_t)f && ((b >> 18) & 7) == (uint32_t)f + 1 && (a & 0x3ffffu) == (b & 0x3ffffu);
        outlines &= on.color[q.d + 2 * i + 1] == want && on.color[q.d + 2 * i] != 0;
      }
      texels += (size_t)(2 * w * h);
    }
    CHECK(across[0] == 2 && across[1] == 2 && across[2] == 1);
    CHECK(placed && outlines && faces && sorted);
    CHECK(on.cardTexels == texels && texels == 14 && on.color.size() == on.faces.size());
    CHECK(on.faces.size() == off.faces.size() - 6 + texels);  // (less the crown's six faces)
  }
  // 3) levels nest: each reaches past the one inside it and level 1 past the chunks, for every detail a picture can
  //    ask for and under every pressure of the memory budget
  {
    bool nest = true, order = true;
    for (int step = 0; step <= 40; step++) {
      LodRings r;
      r.q = LodRings::step(step);
      float qPrev = r.q;
      for (r.pressure = 0; r.pressure <= r.maxPressure(); r.pressure++) {
        float prev = 0;
        for (int k = 1; k <= LOD_MAX_LEVELS; k++) {
          const float rad = r.radius(k, 8 * CS);
          nest &= rad > prev && rad >= (k == 1 ? 8 * CS + 96 : prev + (float)(LOD_N << k) * 0.4999f);
          prev = rad;
        }
        // (more pressure: coarser, by an eighth of a doubling a step, and never under the least q)
        order &= r.qNow() >= LodRings::kMinQ && r.qNow() <= qPrev && (r.pressure == 0 || r.qNow() >= qPrev * 0.9f);
        qPrev = r.qNow();
      }
      r.pressure = r.maxPressure();
      order &= r.qNow() < LodRings::kMinQ * 1.001f;  // (under the most pressure nothing can get coarser)
    }
    CHECK(nest);
    CHECK(order);
    // the steps of detail: a picture whose size wavers between two of them does not move the levels
    CHECK(LodRings::stepOf(64) == 0 && LodRings::stepOf(128) == 8 && LodRings::stepOf(1e9f) == 40 && LodRings::stepOf(1) == 0);
    const int st = LodRings::nextStep(-1, 150);
    CHECK(st == 10 && LodRings::nextStep(st, 143) == 10 && LodRings::nextStep(st, 160) == 10);
    CHECK(LodRings::nextStep(st, 165) == 11 && LodRings::nextStep(st, 200) == 13 && LodRings::nextStep(st, 138) == 9);
    // the farthest view at the least detail still ends within the levels there are
    LodRings low;
    low.q = LodRings::kMinQ;
    CHECK(low.levels(256000.0f * 3, 6 * CS) < LOD_MAX_LEVELS && low.radius(low.levels(256000.0f * 3, 6 * CS), 6 * CS) >= 256000.0f * 3);
    // the memory budget: with less room far levels get coarser, never finer; what the tiles take then fits, down
    // to where nothing can get coarser
    LodCosts per;
    for (int k = 0; k <= LOD_MAX_LEVELS; k++) {
      per.gpu[1][k] = per.cpu[1][k] = 100e3;  // (with half tops, and without)
      per.gpu[0][k] = per.cpu[0][k] = 85e3;
    }
    const float reach = 12000, nearV = 6 * CS;
    double g0 = 0, c0 = 0;
    CHECK(LodManager::fitPressure(192, reach, nearV, per, 1e12, 1e12, &g0, &c0) == 0);
    CHECK(g0 == c0 && g0 > 150 * 100e3 && g0 < 400 * 100e3);  // (about 250 columns, as the game has them there)
    LodRings r192;
    r192.q = 192;
    int prevP = 0;
    bool mono = true, fits = true;
    for (double b = g0; b > g0 / 64; b *= 0.8) {
      double g = 0, c = 0;
      const int pr = LodManager::fitPressure(192, reach, nearV, per, b, b, &g, &c);
      mono &= pr >= prevP;
      fits &= g <= b || pr == r192.maxPressure();
      prevP = pr;
    }
    CHECK(mono);
    CHECK(fits);
    CHECK(prevP == r192.maxPressure() && prevP > 8);
    // (one of the two budgets alone is enough to ask for it)
    CHECK(LodManager::fitPressure(192, reach, nearV, per, 1e12, g0 * 0.5) > 0);
    // the first step: the far levels' ground goes back to whole cells and no level gets coarser. It is enough
    // where a tenth is missing
    {
      double g = 0, c = 0;
      CHECK(LodManager::fitPressure(192, reach, nearV, per, g0 * 0.92, 1e12, &g, &c) == LodRings::kHalfSteps);
      CHECK(g < g0 * 0.92 && g > g0 * 0.85);
      LodRings r;
      r.q = 192;
      CHECK(r.halfTops(1) && r.halfTops(9) && r.coarserSteps() == 0);
      r.pressure = LodRings::kHalfSteps;
      CHECK(r.qNow() == r.q && r.halfTops(LodRings::kHalfNear) && !r.halfTops(LodRings::kHalfNear + 1) && r.coarserSteps() == 0);
      r.pressure++;
      CHECK(r.qNow() < r.q && r.coarserSteps() == 1 && !r.halfTops(5));
    }
    // with crossed cards on the nearest levels, they are what the budget gives up first: that step leaves the tiles
    // as they are without cards; the half tops go next
    {
      LodCosts pc = per;
      for (int k = 0; k <= LOD_MAX_LEVELS; k++) pc.cardGpu[k] = pc.cardCpu[k] = 30e3;
      double g = 0, c = 0, gc = 0, cc = 0;
      CHECK(LodManager::fitPressure(192, reach, nearV, pc, 1e12, 1e12, &gc, &cc, 3) == 0);
      CHECK(gc > g0 * 1.05 && cc > c0 * 1.05);
      CHECK(LodManager::fitPressure(192, reach, nearV, pc, g0 * 1.001, 1e12, &g, &c, 3) == 1 && g == g0);
      CHECK(LodManager::fitPressure(192, reach, nearV, pc, g0 * 0.92, 1e12, &g, &c, 3) == 1 + LodRings::kHalfSteps);
      LodRings r;
      r.q = 192;
      r.cardLevels = 3;
      CHECK(r.cards(1) && r.cards(3) && !r.cards(4) && r.maxPressure() == r192.maxPressure() + 1);
      r.pressure = 1;
      CHECK(!r.cards(1) && r.halfTops(9) && r.coarserSteps() == 0 && r.qNow() == r.q);
      r.pressure = r.maxPressure();
      CHECK(r.qNow() < LodRings::kMinQ * 1.001f);
    }
    // automatic resolution: the scale the levels go by starts at the picture's; a dip of two seconds moves it
    // less than what moves the levels a step (14%); a lasting fall is followed within 15 seconds; a rise takes
    // most of a minute for a step and minutes for twice the scale, whatever the frame rate
    float f = LodManager::followScale(0, 0.8f, 0.016f);
    CHECK(f == 0.8f);
    for (int i = 0; i < 120; i++) f = LodManager::followScale(f, 0.6f, 1.0f / 60);
    CHECK(f > 0.8f / 1.139f && f < 0.8f);
    for (int i = 0; i < 780; i++) f = LodManager::followScale(f, 0.6f, 1.0f / 60);
    CHECK(f >= 0.6f && f < 0.6f * 1.05f);
    int secs = 0;
    for (f = 0.5f; f < 1.0f && secs < 3600; secs++) f = LodManager::followScale(f, 1.0f, 1.0f);
    CHECK(secs > 120 && secs < 600 && f == 1.0f);
    float fa = 0.5f, fb = 0.5f;
    for (int i = 0; i < 30; i++) fa = LodManager::followScale(fa, 1.0f, 1.0f);
    for (int i = 0; i < 1800; i++) fb = LodManager::followScale(fb, 1.0f, 1.0f / 60);
    CHECK(fa > 0.5f && fa < 0.5f * 1.139f && std::fabs(fa - fb) < 0.002f);
  }
  // 4) an edited chunk shows in the coarse voxels: a pit dug through the ground is open in the level-1 tile
  {
    GenParams fp;
    fp.applyPreset(4);  // flat
    fp.trees = 0;
    fp.vegetation = 0;
    World w(reg);
    w.init(fp, pathJoin(tmp, "lodworld"));
    CHECK(loadAround(w, vec3(16, 12, 16)));
    int gy = groundY(w, 16, 16);
    CHECK(gy > -100);
    CoarseGrid before;
    w.gen().generateCoarse(1, 0, 0, before);
    // dig out the chunk 4 voxels under the surface: 32 x 32 x 32 voxels of air
    const int yv = gy - 4;
    ivec3 c0(0, floordiv(yv, CS), 0);
    bool dug = true;
    for (int y = 0; y < CS; y++)
      for (int z = 0; z < CS; z++)
        for (int x = 0; x < CS; x++) {
          ivec3 v = c0 * CS + ivec3(x, y, z);
          if (w.get(v)) dug &= w.set(v, 0, 0);
        }
    CHECK(dug);
    CoarseGrid G;
    w.gen().generateCoarse(1, 0, 0, G);
    lodOverlayEdits(w, reg, G);
    int gx = LOD_PAD + 8, gz = LOD_PAD + 8, cy = floordiv(yv, 2) - G.y0;  // the coarse cell of that voxel
    CHECK(before.cells[before.idx(gx, cy, gz)] != 0);
    CHECK(G.cells[G.idx(gx, cy, gz)] == 0);
    CHECK(G.cells[G.idx(LOD_PAD + 40, cy, LOD_PAD + 40)] == before.cells[before.idx(LOD_PAD + 40, cy, LOD_PAD + 40)]);  // elsewhere untouched
    // 5) an edited chunk whose ground was not touched shows the same ground from afar: grass, not the dirt under
    //    its one-voxel layer (a blast nearby once turned whole chunks of distant grass brown)
    {
      ivec3 at(48, gy - 6, 48);  // one voxel deep down in the chunk under (32..63, 32..63)
      uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
      CHECK(w.set(at, w.get(at) == stone ? reg.simple(reg.modelFull, reg.textureId("dirt")) : stone, 0));
      CoarseGrid G2;
      w.gen().generateCoarse(1, 0, 0, G2);
      lodOverlayEdits(w, reg, G2);
      auto topCell = [&](const CoarseGrid& GG, int x, int z, int& y) -> uint32_t {
        for (y = GG.ny - 1; y >= 0; y--) {
          uint32_t st = GG.cells[GG.idx(x, y, z)];
          if (st && (reg.state(st).flags & SF_FULL_OPAQUE) && !(reg.state(st).flags & SF_LIQUID)) return st;
        }
        return 0;
      };
      int same = 0, cols = 0;
      for (int z = LOD_PAD + 16; z < LOD_PAD + 32; z++)
        for (int x = LOD_PAD + 16; x < LOD_PAD + 32; x++) {
          int ya = 0, yb = 0;
          uint32_t a = topCell(before, x, z, ya), b = topCell(G2, x, z, yb);
          cols++;
          same += a && a == b && ya == yb;
        }
      CHECK(same * 10 >= cols * 9);
      if (same * 10 < cols * 9) std::printf("lod overlay: %d of %d columns show the generator's ground\n", same, cols);
    }
  }
  // 6) what is built by hand shows from afar, thin as it is: a wall one voxel thick and a small house of planks
  //    (walls and a flat roof one voxel thick, a door), in 2-, 4- and 8-voxel cells
  {
    GenParams fp;
    fp.applyPreset(4);  // flat
    fp.trees = 0;
    fp.vegetation = 0;
    fp.structures = 0;
    World w(reg);
    w.init(fp, pathJoin(tmp, "lodbuilt"));
    CHECK(loadAround(w, vec3(16, 12, 16)));
    const int gy = groundY(w, 16, 16);
    CHECK(gy > -100);
    const uint32_t bricks = reg.simple(reg.modelFull, reg.textureId("stone_bricks")), planks = reg.simple(reg.modelFull, reg.textureId("planks_oak"));
    bool built = true;
    for (int y = gy + 1; y <= gy + 16; y++)  // the wall: at x = 20, z -24..39, 16 high
      for (int z = -24; z < 40; z++) built &= w.set(ivec3(20, y, z), bricks, 0);
    const int hx = 36, hz = 0, hw = 12, hh = 9;  // the house: 12 x 12, walls 9 high, the roof on them
    for (int z = hz; z < hz + hw; z++)
      for (int x = hx; x < hx + hw; x++) {
        const bool wall = x == hx || z == hz || x == hx + hw - 1 || z == hz + hw - 1;
        for (int y = gy + 1; y <= gy + hh && wall; y++) {
          if (z == hz && (x == hx + 5 || x == hx + 6) && y <= gy + 4) continue;  // the door
          built &= w.set(ivec3(x, y, z), planks, 0);
        }
        built &= w.set(ivec3(x, gy + hh + 1, z), planks, 0);
      }
    CHECK(built);
    for (int level = 1; level <= 3; level++) {
      const int s = 1 << level;
      CoarseGrid G;
      w.gen().generateCoarse(level, 0, 0, G);
      lodOverlayEdits(w, reg, G);
      auto cellAt = [&](int cx, int cy, int cz) { return G.at(cx - G.x0, cy - G.y0, cz - G.z0); };
      // the wall: every cell it crosses whole is a block of its bricks, and no cell beside it is anything
      int want = 0, have = 0, fat = 0;
      for (int cy = floordiv(gy + 1 + s - 1, s); (cy + 1) * s <= gy + 17; cy++)
        for (int cz = 0; (cz + 1) * s <= 40; cz++) {
          want++;
          have += cellAt(floordiv(20, s), cy, cz) == coarseCube(reg, bricks);
          fat += cellAt(floordiv(20, s) - 1, cy, cz) != 0;
          fat += cellAt(floordiv(20, s) + 1, cy, cz) != 0;
        }
      CHECK(want > 0 && have == want);
      CHECK(fat == 0);
      // the house: in 2- and 4-voxel cells its roof is closed and its walls stand (but for the door's side); in
      // 8-voxel cells, of which it covers one and a half, some of it stands
      int roofWant = 0, roofHave = 0, wallWant = 0, wallHave = 0, any = 0;
      for (int cz = floordiv(hz, s); cz <= floordiv(hz + hw - 1, s); cz++)
        for (int cx = floordiv(hx, s); cx <= floordiv(hx + hw - 1, s); cx++) {
          for (int cy = floordiv(gy + 1, s) + 1; cy <= floordiv(gy + hh + 1, s); cy++) any += cellAt(cx, cy, cz) != 0;
          if (cx * s < hx || (cx + 1) * s > hx + hw || cz * s < hz || (cz + 1) * s > hz + hw) continue;
          // (not over the corner posts: those fill their 2-voxel cells for the most part, and the roof's one
          // layer on such a cell is rounded away like any ground's top)
          const bool corner = (cx * s == hx || (cx + 1) * s == hx + hw) && (cz * s == hz || (cz + 1) * s == hz + hw);
          if (!corner) {
            roofWant++;
            roofHave += cellAt(cx, floordiv(gy + hh + 1, s), cz) == coarseCube(reg, planks);
          }
          const bool side = cx * s == hx || (cx + 1) * s == hx + hw || (cz + 1) * s == hz + hw;
          for (int cy = floordiv(gy + 1 + s - 1, s); side && (cy + 1) * s <= gy + hh + 1; cy++) {
            wallWant++;
            wallHave += cellAt(cx, cy, cz) == coarseCube(reg, planks);
          }
        }
      if (level <= 2) {
        CHECK(roofWant > 0 && roofHave == roofWant);
        CHECK(wallWant > 0 && wallHave == wallWant);
      }
      CHECK(any >= 2);
    }
  }
  // 7) trees in a chunk that was edited stay as they are, from the chunk's own voxels; cut down, they are gone.
  //    In 16-voxel cells what the generator drew of them stays while their leaves are there, and in 32-voxel cells
  //    the canopy painted on the ground does
  {
    GenParams fp;
    fp.seed = 4242;
    fp.biome = B_FOREST;
    fp.structures = 0;
    World w(reg);
    w.init(fp, pathJoin(tmp, "lodforest"));
    const WorldGen& wg = w.gen();
    // an oak in the middle of a chunk column, in a chunk of which 16-voxel cells show a tree
    WorldGen::FeatureSite site;
    ivec3 c0(0, 0, 0);
    bool found = false;
    for (int gz = -24; gz < 0 && !found; gz++)  // (land lies north-west of the origin in this world)
      for (int gx = -24; gx < 0 && !found; gx++) {
        if (!wg.featureSite(gx, gz, -4096, 4096, site) || site.kind != 1) continue;
        const int lx = site.x & (CS - 1), lz = site.z & (CS - 1);
        if (lx < 10 || lx >= 22 || lz < 10 || lz >= 22) continue;
        c0 = ivec3(floordiv(site.x, CS), floordiv(site.y + 8, CS), floordiv(site.z, CS));
        CoarseGrid G;
        wg.generateCoarse(4, floordiv(c0.x * CS, LOD_N << 4), floordiv(c0.z * CS, LOD_N << 4), G);
        for (int b = 0; b < 2 && !found; b++)
          for (int d = 0; d < 2 && !found; d++)
            for (int a = 0; a < 2 && !found; a++) {
              const int x = c0.x * 2 + a - G.x0, y = c0.y * 2 + b - G.y0, z = c0.z * 2 + d - G.z0;
              found = y >= 0 && y < G.ny && G.kind[G.idx(x, y, z)] == LC_THIN;
            }
      }
    CHECK(found);
    CHECK(loadAround(w, vec3((float)site.x, (float)site.y + 8, (float)site.z)));
    // the generator's bare ground there, to tell the trees from it
    GenParams bp = fp;
    bp.trees = 0;
    bp.details = 0;
    bp.mushrooms = 0;
    WorldGen bare;
    bare.init(bp, reg);
    std::vector<uint32_t> ground(CS3);
    bare.generate(c0, ground.data());
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), dirt = reg.simple(reg.modelFull, reg.textureId("dirt"));
    auto treeCells = [&](const CoarseGrid& G, std::vector<uint8_t>& out) {  // the chunk's cells of trees
      const int s = G.s, per = CS / s;
      out.assign((size_t)per * per * per, 0);
      int n = 0;
      for (int b = 0; b < per; b++)
        for (int d = 0; d < per; d++)
          for (int a = 0; a < per; a++) {
            const int gx = c0.x * per + a - G.x0, gy = c0.y * per + b - G.y0, gz = c0.z * per + d - G.z0;
            if (gx < 0 || gy < 0 || gz < 0 || gx >= G.nx || gy >= G.ny || gz >= G.nz) continue;
            const uint8_t k = G.kind[G.idx(gx, gy, gz)];
            if (k != LC_THIN && k != LC_GROWN) continue;
            out[((size_t)b * per + d) * per + a] = 1;
            n++;
          }
      return n;
    };
    // touch the chunk: one voxel in its lowest corner
    {
      const ivec3 v = c0 * CS;
      const uint32_t st = w.get(v);
      CHECK(w.set(v, st == stone ? dirt : stone, 0));
    }
    int before[6] = {}, after[6] = {}, both[6] = {};
    for (int level = 1; level <= 4; level++) {
      const int T = LOD_N << level;
      CoarseGrid G0, G1;
      wg.generateCoarse(level, floordiv(c0.x * CS, T), floordiv(c0.z * CS, T), G0);
      wg.generateCoarse(level, floordiv(c0.x * CS, T), floordiv(c0.z * CS, T), G1);
      lodOverlayEdits(w, reg, G1);
      std::vector<uint8_t> a, b;
      before[level] = treeCells(G0, a);
      after[level] = treeCells(G1, b);
      for (size_t k = 0; k < a.size(); k++) both[level] += a[k] && b[k];
      // touched in one corner only: the trees are drawn as before
      CHECK(both[level] * 20 >= before[level] * 19 && after[level] * 10 <= before[level] * 11 + 10);
    }
    // cut everything down that stands on the ground of the chunk
    bool cut = true;
    int felled = 0;
    for (int y = 0; y < CS; y++)
      for (int z = 0; z < CS; z++)
        for (int x = 0; x < CS; x++) {
          if (x + y + z == 0) continue;  // (the voxel touched above)
          const ivec3 v = c0 * CS + ivec3(x, y, z);
          const uint32_t st = w.get(v);
          if (!st || st == ground[(size_t)cidx(x, y, z)]) continue;
          cut &= w.set(v, ground[(size_t)cidx(x, y, z)], 0);
          felled++;
        }
    CHECK(cut && felled > 50);
    for (int level = 1; level <= 4; level++) {
      const int T = LOD_N << level;
      CoarseGrid G1;
      wg.generateCoarse(level, floordiv(c0.x * CS, T), floordiv(c0.z * CS, T), G1);
      lodOverlayEdits(w, reg, G1);
      std::vector<uint8_t> b;
      const int left = treeCells(G1, b);
      CHECK(before[level] > 0);
      CHECK(left == 0);
    }
  }
}

// ---- distant terrain against the real voxels (tests/lodcompare.h)
struct LodSceneResult {
  bool ok = false;
  lodcmp::Score score[5];  // levels 1..4 at [1..4]
  double ms = 0;
};
// The cells of levels 1..4 against the generator's chunks of a box of land, from `views` directions. Level 1 is
// compared on the middle quarter of the box (its picture is four times as big per voxel).
static LodSceneResult lodScene(Content& c, const GenParams& p, const char* name, int maxRelief, int views, const std::string& outDir = "",
                               bool halfTops = true, bool exact = false, bool cards = false) {
  LodSceneResult R;
  const double t0 = now();
  // (colours: what states derive from their textures, some made before the textures were there; no renderer has
  // measured them here, they are the estimates from each texture's palette)
  c.reg.refreshDerived();
  WorldGen g;
  g.init(p, c.reg);
  ivec3 vmin, vmax;
  if (!lodcmp::findLandBox(g, 256, maxRelief, vmin, vmax)) return R;
  lodcmp::Volume real, realMid;
  lodcmp::realVoxels(g, c.reg, vmin, vmax, real);
  const ivec3 mmin(vmin.x + 64, vmin.y, vmin.z + 64), mmax(vmax.x - 64, vmax.y, vmax.z - 64);
  lodcmp::crop(real, mmin, mmax, realMid);
  const double tReal = now();
  for (int level = 1; level <= 4; level++) {
    lodcmp::Volume far;
    if (level == 1) lodcmp::coarseCells(g, c.reg, level, mmin, mmax, far, halfTops, exact, cards);
    else lodcmp::coarseCells(g, c.reg, level, vmin, vmax, far, halfTops, exact && level <= 3, cards && level <= LOD_MAX_FEATURE_LEVEL);
    R.score[level] = lodcmp::scoreLevel(level == 1 ? realMid : real, far, views, outDir, name);
  }
  R.ok = real.filled() > 0;
  R.ms = (now() - t0) * 1000;
  std::printf("lod %-9s at %d %d %d (%d voxels high, real voxels %.0f ms, all %.0f ms)\n", name, vmin.x, vmin.y, vmin.z, vmax.y - vmin.y,
              (tReal - t0) * 1000, R.ms);
  for (int level = 1; level <= 4; level++) {
    const lodcmp::Score& s = R.score[level];
    std::printf("  level %d (%2d-voxel cells): cover %.4f  overlap %.3f  colour %5.2f  area %.3f  leak %.4f  early %.4f\n", level, 1 << level,
                s.cover, s.overlap, s.colour, s.area, s.leak, s.early);
  }
  return R;
}

// Exact tiles (lodMakeExact).
//   1) They take all of the real voxels that can be seen: laid over the same grid with two more chunks under and one
//      over each column of the chunks they were made from, they look the same from four sides, as lodcompare.h
//      compares distant terrain (their pads too, which hide the cut sides of the ground). In hills, amplified
//      mountains and caves, at levels 1 to 3. What can differ: a cave seen through its mouth goes deeper with more
//      chunks. (TRIVOX_EXACT_TILES=12: twelve tiles at levels 1 and 2 and three at level 3, in each world)
//   2) In a world they are made from the chunks as the world has them: edited, loaded or neither (World::realCells).
//      A pillar built and a pit dug show in them.
static void testLodExact(Content& c, const std::string& tmp) {
  Registry& reg = c.reg;
  // the cells of a grid, pad and all, as lodcompare.h draws them
  auto toVolume = [&](const CoarseGrid& G, int ny, lodcmp::Volume& V) {
    V.init(G.voxelMin(), ivec3(G.nx, ny, G.nz), G.s);
    for (int y = 0; y < std::min(ny, G.ny); y++)
      for (int z = 0; z < G.nz; z++)
        for (int x = 0; x < G.nx; x++) {
          const size_t i = G.idx(x, y, z);
          uint16_t look = V.lookOf(reg, G.cells[i]);
          if (look && G.isHalf(i)) look = V.halfOf(look);
          V.v[V.idx(x, y, z)] = look;
        }
    V.finish();
  };
  // A against B (B as the truth), from the four sides (the first four views of lodcompare.h), a cell 3 pixels wide
  // (and so 36 rays: a cell missing anywhere it shows is missed by some of them)
  auto pictures = [&](const CoarseGrid& A, const CoarseGrid& B) {
    const int ny = std::max(A.ny, B.ny);
    lodcmp::Volume VA, VB;
    toVolume(A, ny, VA);
    toVolume(B, ny, VB);
    return lodcmp::scoreLevel(VB, VA, 4, "", "", 3.0f);
  };
  // 1) the chunks that hold the surface, against more of them
  const double t0 = now();
  int tested = 0, brought = 0;
  for (int preset : {0, 1, 3}) {  // hills; amplified mountains; caves (overhangs half again and twice as deep)
    GenParams p;
    p.seed = 5150;
    p.applyPreset(preset);
    WorldGen g;
    g.init(p, reg);
    // (the columns a chunk takes, worked out once for a column of chunks, give the same chunks: three columns of
    // chunks, from under the ground to over it)
    for (int k = 0; k < 3; k++) {
      const int cx = k * 5 - 4, cz = 3 - k * 4, h = g.surfaceY(cx * CS + 16, cz * CS + 16);
      std::vector<ColumnInfo> cols((size_t)WorldGen::kChunkCols * WorldGen::kChunkCols);
      g.chunkColumns(cx, cz, cols.data());
      std::vector<uint32_t> a(CS3), b(CS3);
      for (int cy = floordiv(h, CS) - 2; cy <= floordiv(h, CS) + 2; cy++) {
        g.generate(ivec3(cx, cy, cz), a.data());
        g.generate(ivec3(cx, cy, cz), b.data(), nullptr, cols.data());
        CHECK(a == b);
      }
    }
    // (two tiles at level 1, one at level 2, and one at level 3, where a tile takes 700 chunks or more, in the first
    // world only)
    const int many = std::getenv("TRIVOX_EXACT_TILES") ? std::atoi(std::getenv("TRIVOX_EXACT_TILES")) : 0;
    for (int level = 1; level <= 3; level++) {
      const int n = many ? (level == 3 ? std::max(1, many / 4) : many) : level == 1 ? 2 : level == 2 ? 1 : preset == 0;
      for (int t = level == 3; t < (level == 3) + n; t++) {  // (level 3 from the second)
        const int tx = (t % 4) * 3 - 1 - (t / 4) * 7, tz = 1 - (t % 3) * 2 + (t / 3) * 5;
        CoarseGrid E;
        g.generateCoarse(level, tx, tz, E);
        CoarseGrid R = E;
        std::vector<ivec3> first, list;
        {
          LodExactList L;
          L.start(E, g, {});
          first = L.chunks;
        }
        CHECK(!first.empty());
        // (each chunk made once, kept as the world keeps chunks; those that will be asked for, made beforehand on four
        // threads: the first ones, and two under and one over each column of them)
        std::unordered_map<ivec3, PalettedStorage, IVec3Hash> chunks;
        {
          std::map<std::pair<int, int>, std::pair<int, int>> ys;
          for (const ivec3& cc : first) {
            auto it = ys.find({cc.x, cc.z});
            if (it == ys.end()) ys[{cc.x, cc.z}] = {cc.y, cc.y};
            else it->second = {std::min(it->second.first, cc.y), std::max(it->second.second, cc.y)};
          }
          std::vector<ivec3> all;
          for (auto& kv : ys)
            for (int cy = kv.second.first - 2; cy <= kv.second.second + 1; cy++) all.push_back(ivec3(kv.first.first, cy, kv.first.second));
          std::vector<PalettedStorage> made(all.size());
          std::atomic<size_t> next{0};
          auto work = [&]() {
            std::vector<uint32_t> out(CS3);
            for (size_t k; (k = next.fetch_add(1)) < all.size();) {
              g.generate(all[k], out.data());
              made[k].encode(out.data());
            }
          };
          std::vector<std::thread> th;
          for (int k = 1; k < 4; k++) th.emplace_back(work);
          work();
          for (auto& t : th) t.join();
          for (size_t k = 0; k < all.size(); k++) chunks.emplace(all[k], std::move(made[k]));
        }
        auto chunkAt = [&](ivec3 cc, uint32_t* out) {
          auto it = chunks.find(cc);
          if (it != chunks.end()) {
            it->second.decode(out);
            return;
          }
          g.generate(cc, out);
          chunks[cc].encode(out);
        };
        lodMakeExact(reg, (uint32_t)p.seed, E, g, {}, [&](ivec3 cc, uint32_t* out, const ColumnInfo*) { chunkAt(cc, out); }, &list);
        CHECK(list.size() >= first.size());
        // (more: two chunks under each column of chunks it was made from, and one over)
        std::map<std::pair<int, int>, std::pair<int, int>> span;
        for (const ivec3& cc : list) {
          auto it = span.find({cc.x, cc.z});
          if (it == span.end()) span[{cc.x, cc.z}] = {cc.y, cc.y};
          else it->second = {std::min(it->second.first, cc.y), std::max(it->second.second, cc.y)};
        }
        std::vector<ivec3> more;
        for (auto& kv : span)
          for (int cy = kv.second.first - 2; cy <= kv.second.second + 1; cy++) more.push_back(ivec3(kv.first.first, cy, kv.first.second));
        std::sort(more.begin(), more.end(), [](const ivec3& a, const ivec3& b) { return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x; });
        lodOverlayChunks(reg, (uint32_t)p.seed, R, more, [&](ivec3 cc, uint32_t* out) {
          chunkAt(cc, out);
          return true;
        });
        const lodcmp::Score d = pictures(E, R);
        // (of 81 tiles, 78 were the same to the pixel and three differed in 1 to 3 rays of 100,000. A cave whose mouth
        // opens at the surface goes deeper with more chunks: seen into, it would end sooner, early)
        const bool same = d.cover <= 0.0001 && d.leak <= 0.0001 && d.early <= 0.0005 && d.colour <= 0.1;
        CHECK(same);
        tested++;
        brought += (int)(list.size() - first.size());
        if (!same || std::getenv("TRIVOX_LOD_EXACT_PRINT"))
          std::printf("exact tiles, preset %d, level %d, tile %d %d: %d chunks (%d brought in over the first, %d more to compare): cover %.5f leak "
                      "%.5f early %.5f colour %.2f\n",
                      preset, level, tx, tz, (int)list.size(), (int)(list.size() - first.size()), (int)(more.size() - list.size()), d.cover,
                      d.leak, d.early, d.colour);
      }
    }
  }
  std::printf("exact tiles: %d tiles of 3 worlds look as they do with more chunks under and over (%d chunks brought in over "
              "the first), %.1f s\n", tested, brought, now() - t0);
  // 2) in a world, with edits
  {
    GenParams p;
    p.seed = 5150;
    p.structures = 0;
    p.trees = 0;  // (nothing stands where the pillar goes)
    World w(reg);
    w.init(p, pathJoin(tmp, "lodexact"));
    const WorldGen& g = w.gen();
    // a place on land in tile column (0, 0) of level 1 (voxels 0 to 127), whose chunk leaves room in the next ones
    // for the pillar and the pit (the chunks around it are loaded)
    int ax = 40, az = 40, ay = -1000;
    for (int k = 0; k < 81 && ay < -999; k++) {
      const int x = 32 * (k % 3) + 4 + 4 * ((k / 3) % 3), z = 32 * ((k / 9) % 3) + 4 + 8 * (k / 27);
      const int h = g.surfaceY(x, z);
      if (h > g.seaLevelVox() + 1) ax = x, az = z, ay = h;
    }
    CHECK(ay > -1000);
    if (ay < -999) std::printf("exact tile in a world: no land in tile column (0, 0) of seed %d\n", (int)p.seed);
    CHECK(loadAround(w, vec3((float)ax, (float)ay, (float)az)));
    auto topAt = [&](int x, int z) {
      int y = ay + 40;
      while (y > ay - 40 && !(w.get(x, y, z) && (reg.state(w.get(x, y, z)).flags & SF_COLLIDE))) y--;
      return y;
    };
    const int top = topAt(ax, az), px = ax + 10, topP = topAt(px + 4, az + 4);
    CHECK(top > ay - 40 && topP > ay - 40);
    // a pillar of stone 6 x 6 voxels, 24 high, on the ground; beside it a pit 8 x 8, 12 deep
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
    bool built = true;
    for (int y = top + 1; y <= top + 24; y++)
      for (int z = az; z < az + 6; z++)
        for (int x = ax; x < ax + 6; x++) built &= w.set(ivec3(x, y, z), stone, 0);
    for (int y = topP - 11; y <= topP + 8; y++)
      for (int z = az; z < az + 8; z++)
        for (int x = px; x < px + 8; x++)
          if (w.get(ivec3(x, y, z))) built &= w.set(ivec3(x, y, z), 0, 0);
    CHECK(built);
    CoarseGrid Q, E;
    g.generateCoarse(1, 0, 0, Q);
    E = Q;
    CoarseGrid R = Q;
    std::vector<ivec3> mods, list;
    lodModifiedIn(w, E, mods);
    CHECK(!mods.empty());
    lodMakeExact(reg, (uint32_t)p.seed, E, g, mods, [&](ivec3 cc, uint32_t* out, const ColumnInfo* cols) { w.realCells(cc, out, cols); },
                 &list);
    // the same, voxel by voxel: what the world has where chunks are loaded, else what the generator makes
    int loaded = 0;
    lodOverlayChunks(reg, (uint32_t)p.seed, R, list, [&](ivec3 cc, uint32_t* out) {
      if (w.chunkReady(cc)) {
        loaded++;
        for (int y = 0; y < CS; y++)
          for (int z = 0; z < CS; z++)
            for (int x = 0; x < CS; x++) out[cidx(x, y, z)] = w.get(cc * CS + ivec3(x, y, z));
      } else g.generate(cc, out);
      return true;
    });
    CHECK(loaded > 0 && loaded < (int)list.size());
    CHECK(E.ny == R.ny && E.cells == R.cells && E.kind == R.kind && E.half == R.half);
    // the pillar stands, the pit is open (the cells wholly in them)
    auto cell = [&](const CoarseGrid& G, int x, int y, int z) -> uint32_t {
      const int gx = floordiv(x, 2) - G.x0, gy = floordiv(y, 2) - G.y0, gz = floordiv(z, 2) - G.z0;
      return gy < 0 ? G.below : gy >= G.ny ? 0 : G.cells[G.idx(gx, gy, gz)];
    };
    int pillar = 0, pit = 0, pillarQ = 0, pitQ = 0;
    for (int y = top + 3; y <= top + 22; y += 2)
      for (int z = az + 2; z < az + 4; z += 2)
        for (int x = ax + 2; x < ax + 4; x += 2) pillar += cell(E, x, y, z) != 0, pillarQ += cell(Q, x, y, z) != 0;
    for (int y = topP - 9; y <= topP - 2; y += 2)
      for (int z = az + 2; z < az + 6; z += 2)
        for (int x = px + 2; x < px + 6; x += 2) pit += cell(E, x, y, z) == 0, pitQ += cell(Q, x, y, z) == 0;
    CHECK(pillar == 10 && pillarQ == 0);
    CHECK(pit == 16 && pitQ == 0);
    if (pillar != 10 || pit != 16) std::printf("exact tile in a world: pillar %d of 10 cells, pit %d of 16\n", pillar, pit);
  }
}

// A taiga forest: dense trees, where coarse cells lose the most. The numbers are the errors measured with every
// tree grown by the generator's own code and shrunk by the outline rule; a change that makes distant terrain worse
// than them fails here. Smaller is better: they are lowered as the terrain gets better. (With majority cells, where
// thin trunks vanished and crowns snapped to the grid: cover 0.0364 0.0293 0.0373 0.0478, leak 0.2286 0.2955 0.3265
// 0.2396.)
static void testLodFidelity(Content& c) {
  static const double kCover[5] = {0, 0.0068, 0.0094, 0.0152, 0.0233}, kLeak[5] = {0, 0.0092, 0.0228, 0.0321, 0.0335};
  GenParams p;
  p.seed = 4242;
  p.biome = B_TAIGA;
  LodSceneResult R = lodScene(c, p, "taiga", 90, 2);
  CHECK(R.ok);
  for (int level = 1; level <= 4 && R.ok; level++) {
    CHECK(R.score[level].cover <= kCover[level] * 1.03);
    CHECK(R.score[level].leak <= kLeak[level] * 1.03);
  }
  // The same with crossed cards (levels 1 to 3): at levels 1 and 2 at most a quarter of the error of majority cells
  static const double kCards[4] = {0, 0.0020, 0.0061, 0.0122};
  LodSceneResult K = lodScene(c, p, "taiga, cards", 90, 2, "", true, false, true);
  CHECK(K.ok);
  for (int level = 1; level <= 3 && K.ok; level++) {
    CHECK(K.score[level].cover <= kCards[level] * 1.03);
    CHECK(K.score[level].cover < R.score[level].cover);
  }
  CHECK(K.score[1].cover <= 0.0364 / 4 && K.score[2].cover <= 0.0293 / 4);
  // Which cells have cards, in the generator's grids of the taiga and made from the real voxels (lodMakeExact): only
  // leaves and the wood of trees (sand left on a slope was drawn as cards in a beach's exact tiles, black: lit from
  // inside the ground), only in cells open, kept or grown (none where the ground's half tops were laid after them),
  // each once, in the order of their cells. And none in a grid made for a level drawn without cards.
  {
    WorldGen g;
    g.init(p, c.reg);
    auto check = [&](const CoarseGrid& G, size_t least) {
      bool kinds = true, order = true, mats = true;
      for (size_t i = 0; i < G.cards.size(); i++) {
        const CoarseCard& k = G.cards[i];
        const uint8_t kd = G.kind[k.gi];
        kinds &= kd == LC_OPEN || kd == LC_THIN || kd == LC_GROWN;
        order &= i == 0 || G.cards[i - 1].gi < k.gi;
        const int pat = c.reg.propTex(c.reg.state(k.st), 0).pattern;
        mats &= pat == PAT_LEAVES || pat == PAT_BARK || pat == PAT_RINGS;
      }
      if (!(G.cards.size() >= least && kinds && order && mats))
        std::printf("cards of a level-%d grid: %zu (at least %zu), kinds %d, order %d, materials %d\n", G.level, G.cards.size(), least,
                    (int)kinds, (int)order, (int)mats);
      CHECK(G.cards.size() >= least && kinds && order && mats);
    };
    auto exact = [&](CoarseGrid& G) {
      lodMakeExact(c.reg, (uint32_t)p.seed, G, g, {}, [&](ivec3 cc, uint32_t* out, const ColumnInfo* cols) { g.generate(cc, out, nullptr, cols); });
    };
    // (the tile columns of the forest the scene above looks at, around (-200, -200))
    for (int level = 1; level <= 3; level++) {
      CoarseGrid G, N;
      const int t = floordiv(-200, LOD_N << level);
      g.generateCoarse(level, t, t, G);
      g.generateCoarse(level, t, t, N, true, false);
      check(G, 5000);  // (10,750 to 11,950)
      CHECK(N.cards.empty() && !N.withCards && N.cells == G.cells && N.kind == G.kind);
    }
    CoarseGrid E, EN;
    const int t = floordiv(-200, LOD_N << 1);
    g.generateCoarse(1, t, t, E);
    g.generateCoarse(1, t, t, EN, true, false);
    exact(E);
    exact(EN);
    check(E, 5000);
    CHECK(EN.cards.empty() && EN.cells == E.cells && EN.kind == E.kind);
  }
  // Bare ground, with its tops in steps of half a cell and of whole cells: the half tops take four tenths off the
  // outline's error where a cell is up to 8 voxels (what is left of it is the cell's width: a slope of single
  // voxels drawn as one step), and from 4-voxel cells on rays pass the ground half as often.
  static const double kBare[5] = {0, 0.0011, 0.0019, 0.0033, 0.0058};
  GenParams b;
  b.seed = 4242;
  b.biome = B_PLAINS;
  b.trees = 0;
  b.details = 0;
  b.mushrooms = 0;
  b.structures = 0;
  LodSceneResult H = lodScene(c, b, "bare", 90, 2), W = lodScene(c, b, "bare, whole cells", 90, 2, "", false);
  CHECK(H.ok && W.ok);
  for (int level = 1; level <= 4 && H.ok && W.ok; level++) {
    CHECK(H.score[level].cover <= kBare[level] * 1.03 + 0.00005);
    CHECK(H.score[level].cover <= W.score[level].cover * (level <= 3 ? 0.7 : 0.8));
    CHECK(H.score[level].leak <= W.score[level].leak * (level == 1 ? 1.0 : 0.7));
  }
}

// Every scene from six directions, with pictures when TRIVOX_LOD_OUT names a folder (TRIVOX_TEST_ONLY=lodscenes).
static void lodScenes(Content& c) {
  const char* out = std::getenv("TRIVOX_LOD_OUT");
  const std::string outDir = out ? out : "";
  if (!outDir.empty()) makeDirs(outDir);
  struct Scene { const char* name; int biome; int relief; };
  const Scene scenes[] = {{"taiga", B_TAIGA, 90}, {"forest", B_FOREST, 90}, {"jungle", B_JUNGLE, 90}, {"birch", B_BIRCH, 90},
                          {"swamp", B_SWAMP, 90}, {"plains", B_PLAINS, 90}, {"savanna", B_SAVANNA, 90}, {"mountains", B_MOUNTAINS, 220},
                          {"mixed", -1, 120}};
  // (TRIVOX_LOD_EXACT=1: levels 1 to 3 made from the real voxels, as exact tiles are; TRIVOX_LOD_CARDS=1: with crossed
  // cards)
  const bool exact = std::getenv("TRIVOX_LOD_EXACT") && std::atoi(std::getenv("TRIVOX_LOD_EXACT")) > 0;
  const bool cards = std::getenv("TRIVOX_LOD_CARDS") && std::atoi(std::getenv("TRIVOX_LOD_CARDS")) > 0;
  for (const Scene& sc : scenes) {
    GenParams p;
    p.seed = 4242;
    p.biome = sc.biome;
    LodSceneResult R = lodScene(c, p, sc.name, sc.relief, 6, outDir, true, exact, cards);
    if (!R.ok) std::printf("lod %s: no land found\n", sc.name);
  }
  // where the structures nearest the origin stand in that world (for scripts that look at them: tests/lodcompare.sh)
  GenParams p;
  p.seed = 4242;
  WorldGen g;
  g.init(p, c.reg);
  static const char* kKinds[6] = {"", "house", "tower", "ruin", "well", "stilt hut"};
  WorldGen::StructPlan P;
  for (int rz = -4; rz < 4; rz++)
    for (int rx = -4; rx < 4; rx++)
      if (g.structurePlan(rx, rz, P))
        std::printf("structure: %-9s at voxel %5d %4d %5d (%.0f %.0f %.0f m), %d x %d, %d storeys, %s\n", kKinds[P.kind], P.x0 + P.w / 2, P.floorY,
                    P.z0 + P.d / 2, (P.x0 + P.w / 2) / 3.0, P.floorY / 3.0, (P.z0 + P.d / 2) / 3.0, P.w, P.d, P.stories,
                    kBiomeNames[g.column(P.x0, P.z0).biome]);
}

// How the boxes that stand for a tree in 16-voxel cells (WorldGen::crownBoxes) fit the trees the generator grows:
// per kind, the outline of the boxes against the outline of the real voxels, seen from above and from two sides,
// summed over many trees. area: the boxes' outline over the real one; overlap: what the two share over what either
// covers.
struct CrownFit { double real[3] = {0, 0, 0}, box[3] = {0, 0, 0}, both[3] = {0, 0, 0}, either[3] = {0, 0, 0}; };
static CrownFit crownFit(Content& c, WorldGen& g, int kind, Biome biome, int trees, bool print) {
  const int SX = 64, SY = 144, SZ = 64, OX = 32, OY = 8, OZ = 32;  // the box grown into, and the tree's foot in it
  std::vector<uint32_t> vox((size_t)SX * SY * SZ);
  std::vector<uint8_t> A((size_t)SX * SY * SZ), B(A.size());
  CrownFit F;
  // (printing: the real outline's mean width per height, in eighths of the trunk's height, and its bounds)
  double width[16] = {}, widthBox[16] = {};
  int rows[16] = {};
  ivec3 lo(1 << 20, 1 << 20, 1 << 20), hi(-(1 << 20), -(1 << 20), -(1 << 20));
  double topArea = 0, high = 0;
  struct One { int th; bool big; double top, side, yc, ylo, yhi; };
  std::vector<One> ones;
  for (int t = 0; t < trees; t++) {
    WorldGen::ForcedFeature ff;
    ff.kind = kind;
    ff.seed = 1000 + (uint32_t)t * 7919u;
    ff.biome = biome;
    ff.x = OX; ff.y = OY; ff.z = OZ;
    std::fill(vox.begin(), vox.end(), 0u);
    g.featureInBox(ff, ivec3(0, 0, 0), ivec3(SX, SY, SZ), vox.data());
    // the same sizes as the feature code drew (see WorldGen::featuresT: two numbers for the place, two rolls)
    Rng r(ff.seed);
    r.nextu(); r.nextu(); r.nextf(); r.nextf();
    const WorldGen::FeatureSize fs = WorldGen::featureSize(kind, r);
    WorldGen::FeatureSite site;
    site.x = OX; site.y = OY; site.z = OZ;
    site.kind = kind;
    site.c.biome = biome;
    site.r = r;  // (as the feature code holds it after the sizes: some boxes draw on)
    WorldGen::CrownBox boxes[4];
    const int nb = g.crownBoxes(site, fs, boxes);
    std::fill(A.begin(), A.end(), 0);
    std::fill(B.begin(), B.end(), 0);
    auto at = [&](int x, int y, int z) { return ((size_t)y * SZ + z) * SX + x; };
    for (int y = 0; y < SY; y++)
      for (int z = 0; z < SZ; z++)
        for (int x = 0; x < SX; x++) {
          const uint32_t st = vox[at(x, y, z)];
          if (!st) continue;
          const BlockState& b = c.reg.state(st);
          if (!(b.flags & SF_COLLIDE) || (b.flags & SF_LIQUID)) continue;
          A[at(x, y, z)] = 1;
          lo = ivec3(std::min(lo.x, x - OX), std::min(lo.y, y - OY), std::min(lo.z, z - OZ));
          hi = ivec3(std::max(hi.x, x - OX), std::max(hi.y, y - OY), std::max(hi.z, z - OZ));
        }
    for (int i = 0; i < nb; i++)
      for (int y = std::max(0, OY + boxes[i].lo.y); y < std::min(SY, OY + boxes[i].hi.y); y++)
        for (int z = std::max(0, OZ + boxes[i].lo.z); z < std::min(SZ, OZ + boxes[i].hi.z); z++)
          for (int x = std::max(0, OX + boxes[i].lo.x); x < std::min(SX, OX + boxes[i].hi.x); x++) B[at(x, y, z)] = 1;
    One one{fs.th, fs.big, 0, 0, 0, 1e9, -1e9};
    double sideW = 0;
    // outlines along x, y and z
    for (int a = 0; a < 3; a++) {
      const int nu = a == 0 ? SZ : SX, nv = a == 1 ? SZ : SY, nw = a == 0 ? SX : a == 1 ? SY : SZ;
      for (int v = 0; v < nv; v++) {
        int wa = 0, wb = 0;
        for (int u = 0; u < nu; u++) {
          bool ra = false, rb = false;
          for (int w = 0; w < nw && !(ra && rb); w++) {
            const size_t k = a == 0 ? at(w, v, u) : a == 1 ? at(u, w, v) : at(u, v, w);
            ra = ra || A[k];
            rb = rb || B[k];
          }
          F.real[a] += ra;
          F.box[a] += rb;
          F.both[a] += ra && rb;
          F.either[a] += ra || rb;
          wa += ra;
          wb += rb;
          if (a == 1) { topArea += ra; one.top += ra; }
        }
        if (a != 1 && wa >= 3) {  // (a row of the crown: wider than a trunk)
          one.side += wa * 0.5;
          one.yc += (v - OY + 0.5) * wa;
          sideW += wa;
          one.ylo = std::min(one.ylo, (double)(v - OY));
          one.yhi = std::max(one.yhi, (double)(v - OY + 1));
        }
        if (a != 1 && fs.th > 0) {
          const int bin = std::clamp((v - OY) * 8 / fs.th, 0, 15);
          if (v >= OY) { width[bin] += wa; widthBox[bin] += wb; rows[bin]++; }
        }
      }
    }
    high += fs.th;
    if (sideW > 0) one.yc /= sideW;
    ones.push_back(one);
  }
  if (print) {
    static const char* kNames[11] = {"", "oak", "birch", "pine", "jungle giant", "acacia", "blossom", "palm", "cactus", "boulder", "log"};
    std::printf("crowns %-12s (%d trees, trunk %.1f high on average): real bounds x %d..%d  y %d..%d  z %d..%d, %.0f voxels from above\n",
                kNames[kind], trees, high / trees, lo.x, hi.x, lo.y, hi.y, lo.z, hi.z, topArea / trees);
    // by the trunk's height, in thirds (and big ones apart): the crown from above and from the side (rows wider
    // than a trunk), where its middle lies and from where to where it reaches
    std::sort(ones.begin(), ones.end(), [](const One& a, const One& b) { return a.big != b.big ? a.big < b.big : a.th < b.th; });
    const size_t nb = std::count_if(ones.begin(), ones.end(), [](const One& o) { return o.big; });
    const size_t groups[5] = {0, (ones.size() - nb) / 3, (ones.size() - nb) * 2 / 3, ones.size() - nb, ones.size()};
    for (int gI = 0; gI < 4; gI++) {
      double th = 0, top = 0, side = 0, yc = 0, ylo = 0, yhi = 0;
      const size_t a = groups[gI], b = groups[gI + 1];
      if (b <= a) continue;
      for (size_t i = a; i < b; i++) { th += ones[i].th; top += ones[i].top; side += ones[i].side; yc += ones[i].yc; ylo += ones[i].ylo; yhi += ones[i].yhi; }
      const double n = (double)(b - a);
      std::printf("  %s trunk %5.1f: from above %6.1f  from the side %6.1f (rows %5.1f..%5.1f, middle %5.1f)\n", gI == 3 ? "big  " : "third", th / n, top / n,
                  side / n, ylo / n, yhi / n, yc / n);
    }
    static const char* kView[3] = {"along x", "from above", "along z"};
    for (int a = 0; a < 3; a++)
      std::printf("  %-10s  area %.3f  overlap %.3f\n", kView[a], F.box[a] / std::max(1.0, F.real[a]), F.both[a] / std::max(1.0, F.either[a]));
    std::printf("  width by height (eighths of the trunk), real / boxes:");
    for (int b = 0; b < 16; b++)
      if (rows[b]) std::printf("  %.1f/%.1f", width[b] / rows[b], widthBox[b] / rows[b]);
    std::printf("\n");
  }
  return F;
}
// (TRIVOX_TEST_ONLY=crowns prints the fit of every kind)
static void lodCrowns(Content& c, bool print) {
  GenParams p;
  p.seed = 4242;
  WorldGen g;
  g.init(p, c.reg);
  struct K { int kind; Biome biome; };
  const K kinds[] = {{1, B_FOREST}, {1, B_JUNGLE}, {2, B_BIRCH}, {3, B_TAIGA}, {4, B_JUNGLE}, {5, B_SAVANNA}, {6, B_BLOSSOM}, {7, B_BEACH}, {9, B_PLAINS}};
  for (const K& k : kinds) {
    const CrownFit F = crownFit(c, g, k.kind, k.biome, print ? 200 : 40, print);
    for (int a = 0; a < 3; a++) {
      const double area = F.box[a] / std::max(1.0, F.real[a]), overlap = F.both[a] / std::max(1.0, F.either[a]);
      CHECK(area > 0.8 && area < 1.25);
      CHECK(overlap > 0.5);
    }
  }
}

// ---- distant terrain shows what stands there, and nothing that does not (levels 1 to 4)
// The voxels of a box of chunks against the generator's bare terrain: trees, rocks and structures, as the
// generator's chunks have them. Per voxel (index (y * nz + z) * nx + x): 1 matter where the bare terrain has none,
// 2 other matter than the bare terrain has there (a foundation), 3 the bare terrain's own matter, 0 none.
// voxels: when given, the chunks' voxels as well (chunk (x, y, z) of the box at ((y * cn.z + z) * cn.x + x) * CS3).
static void standingMatter(Content& c, const GenParams& p, ivec3 vmin, ivec3 vmax, std::vector<uint8_t>& out, std::vector<uint32_t>* voxels = nullptr) {
  GenParams bare = p;
  bare.trees = 0;
  bare.details = 0;
  bare.mushrooms = 0;
  bare.structures = 0;
  WorldGen g, gb;
  g.init(p, c.reg);
  gb.init(bare, c.reg);
  const ivec3 n = vmax - vmin;
  out.assign((size_t)n.x * n.y * n.z, 0);
  const ivec3 c0(floordiv(vmin.x, CS), floordiv(vmin.y, CS), floordiv(vmin.z, CS)), cn(n.x / CS, n.y / CS, n.z / CS);
  const int total = cn.x * cn.y * cn.z;
  if (voxels) voxels->assign((size_t)total * CS3, 0);
  std::atomic<int> next{0};
  auto work = [&]() {
    std::vector<uint32_t> a(CS3), b(CS3);
    OutlineCells O;  // (what counts as matter: as the outline rule takes it)
    O.init(&c.reg, 1, ivec3(0, 0, 0), ivec3(1, 1, 1));
    for (;;) {
      const int i = next.fetch_add(1);
      if (i >= total) break;
      const ivec3 cc(i % cn.x, i / (cn.x * cn.z), (i / cn.x) % cn.z);
      g.generate(c0 + cc, a.data());
      gb.generate(c0 + cc, b.data());
      if (voxels) std::memcpy(voxels->data() + (size_t)i * CS3, a.data(), (size_t)CS3 * sizeof(uint32_t));
      for (int y = 0; y < CS; y++)
        for (int z = 0; z < CS; z++)
          for (int x = 0; x < CS; x++) {
            const uint32_t st = a[(size_t)cidx(x, y, z)], bs = b[(size_t)cidx(x, y, z)];
            if (!st || !O.counts(st) || O.flat(st)) continue;
            out[((size_t)(cc.y * CS + y) * n.z + cc.z * CS + z) * n.x + cc.x * CS + x] = st == bs ? 3 : O.counts(bs) ? 2 : 1;
          }
    }
  };
  const int nt = std::clamp((int)std::thread::hardware_concurrency(), 1, 4);
  std::vector<std::thread> th;
  for (int t = 1; t < nt; t++) th.emplace_back(work);
  work();
  for (auto& t : th) t.join();
}

struct LodTruth {
  bool ok = false;
  int of[12] = {}, shown[5][12] = {};  // by kind (1 oak, 2 birch, 3 pine, 4 jungle giant, 5 acacia, 6 blossom, 7 palm,
                                       // 9 boulder): those standing in the box, and those with a cell at their place
                                       // per level
  int cells[5] = {}, bare[5] = {};     // cells of trees and structures per level, and those that hold none of
                                       // their matter (and are not ground for the most part either)
  double cover = 0;                    // the share of the box's ground that something stands over, seen from above
  int columns4 = 0, kept4 = 0;         // 16-voxel cells: columns of the box, and those with a cell kept
  int made[5] = {}, same[5] = {};      // (edited) such cells as the generator makes them, and those of them still there
  int fresh[5] = {};                   // (edited) such cells where the generator has none
  int leafGround[5] = {};              // (edited) cells of ground that show leaves
  int ground[5] = {}, groundOff[5] = {};  // (edited) cells of ground as the generator makes them, and cells that are
                                          // ground in only one of the two
};
// A box of land of 256 voxels: the cells that levels 1 to 4 draw of trees and structures in it, against the voxels
// of the generator's chunks. A tree counts as shown where a cell is kept among those its trunk and crown reach
// into (WorldGen::crownBoxes: boxes of its size).
// edited: with every chunk of the box laid over the tiles as edited chunks are (lodOverlayChunks), though nothing in
// them is changed: the cells made from a chunk's voxels must show the same as the generator's own.
static LodTruth lodTruth(Content& c, const GenParams& p, const char* name, bool print, bool edited = false) {
  LodTruth T;
  WorldGen g;
  g.init(p, c.reg);
  ivec3 vmin, vmax;
  if (!lodcmp::findLandBox(g, 256, 120, vmin, vmax)) return T;
  const ivec3 n = vmax - vmin;
  std::vector<uint8_t> real;
  std::vector<uint32_t> vox;
  standingMatter(c, p, vmin, vmax, real, edited ? &vox : nullptr);
  const ivec3 ch0(floordiv(vmin.x, CS), floordiv(vmin.y, CS), floordiv(vmin.z, CS)), chn(n.x / CS, n.y / CS, n.z / CS);
  auto realAt = [&](int x, int y, int z) { return real[((size_t)(y - vmin.y) * n.z + (z - vmin.z)) * n.x + (x - vmin.x)] == 1; };
  // what stands over the ground, seen from above
  size_t over = 0;
  for (int z = 0; z < n.z; z++)
    for (int x = 0; x < n.x; x++) {
      bool any = false;
      for (int y = 0; y < n.y && !any; y++) any = real[((size_t)y * n.z + z) * n.x + x] == 1;
      over += any;
    }
  T.cover = (double)over / ((double)n.x * n.z);
  // the trees and rocks whose boxes lie in the box, a cell of the coarsest level away from its sides, and of which
  // the chunks hold something
  struct Tree { ivec3 lo, hi; int kind; };
  std::vector<Tree> trees;
  {
    const int CELL = WorldGen::FEATURE_CELL;
    WorldGen::FeatureSite site;
    WorldGen::CrownBox boxes[4];
    for (int gz = floordiv(vmin.z, CELL); gz <= floordiv(vmax.z - 1, CELL); gz++)
      for (int gx = floordiv(vmin.x, CELL); gx <= floordiv(vmax.x - 1, CELL); gx++) {
        if (!g.featureSite(gx, gz, vmin.y, vmax.y, site)) continue;
        const WorldGen::FeatureSize f = WorldGen::featureSize(site.kind, site.r);
        const int nb = g.crownBoxes(site, f, boxes);
        if (!nb) continue;
        Tree t{ivec3(1 << 30, 1 << 30, 1 << 30), ivec3(-(1 << 30), -(1 << 30), -(1 << 30)), site.kind};
        for (int i = 0; i < nb; i++) {
          const ivec3 lo = ivec3(site.x, site.y, site.z) + boxes[i].lo, hi = ivec3(site.x, site.y, site.z) + boxes[i].hi;
          t.lo = ivec3(std::min(t.lo.x, lo.x), std::min(t.lo.y, lo.y), std::min(t.lo.z, lo.z));
          t.hi = ivec3(std::max(t.hi.x, hi.x), std::max(t.hi.y, hi.y), std::max(t.hi.z, hi.z));
        }
        if (t.lo.x < vmin.x + 16 || t.lo.z < vmin.z + 16 || t.hi.x > vmax.x - 16 || t.hi.z > vmax.z - 16 || t.lo.y < vmin.y || t.hi.y > vmax.y) continue;
        int matter = 0;
        for (int y = t.lo.y; y < t.hi.y; y++)
          for (int z = t.lo.z; z < t.hi.z; z++)
            for (int x = t.lo.x; x < t.hi.x; x++) matter += realAt(x, y, z);
        if (matter >= 8) trees.push_back(t);
      }
  }
  for (const Tree& t : trees) T.of[std::clamp(t.kind, 0, 11)]++;
  for (int level = 1; level <= 4; level++) {
    const int s = 1 << level, TS = LOD_N * s;
    const ivec3 cn(n.x / s, n.y / s, n.z / s);
    std::vector<uint8_t> kind((size_t)cn.x * cn.y * cn.z, 0), kind0;
    if (edited) kind0.assign(kind.size(), 0);
    auto copy = [&](const CoarseGrid& G, std::vector<uint8_t>& to) {
      for (int j = 0; j < G.ny; j++)
        for (int l = LOD_PAD; l < LOD_PAD + LOD_N; l++)
          for (int i = LOD_PAD; i < LOD_PAD + LOD_N; i++) {
            const int cx = G.x0 + i - vmin.x / s, cy = G.y0 + j - vmin.y / s, cz = G.z0 + l - vmin.z / s;
            if (cx < 0 || cy < 0 || cz < 0 || cx >= cn.x || cy >= cn.y || cz >= cn.z) continue;
            const size_t gi = G.idx(i, j, l);
            to[((size_t)cy * cn.z + cz) * cn.x + cx] = G.kind[gi];
            if (&to == &kind && edited && G.kind[gi] == LC_GROUND && G.cells[gi] != 0xffffffffu)
              T.leafGround[level] += c.reg.state(G.cells[gi]).alpha[0] == AlphaMode::Cutout;
          }
    };
    std::vector<uint8_t> boxed((size_t)cn.x * cn.z, 0);  // columns whose middle lies under a box (structures)
    for (int tz = floordiv(vmin.z, TS); tz <= floordiv(vmax.z - 1, TS); tz++)
      for (int tx = floordiv(vmin.x, TS); tx <= floordiv(vmax.x - 1, TS); tx++) {
        CoarseGrid G;
        g.generateCoarse(level, tx, tz, G);
        for (const CoarseBox& b : G.boxes)
          for (int l = b.lo[2] >> 3; l <= (b.hi[2] - 1) >> 3; l++)
            for (int i = b.lo[0] >> 3; i <= (b.hi[0] - 1) >> 3; i++) {
              const int cx = G.x0 + i - vmin.x / s, cz = G.z0 + l - vmin.z / s;
              if (cx >= 0 && cz >= 0 && cx < cn.x && cz < cn.z && b.lo[0] <= i * 8 + 4 && b.hi[0] > i * 8 + 4 && b.lo[2] <= l * 8 + 4 && b.hi[2] > l * 8 + 4)
                boxed[(size_t)cz * cn.x + cx] = 1;
            }
        if (edited) {
          copy(G, kind0);
          // the chunks of the box that reach into this tile's grid
          const ivec3 gmin = G.voxelMin();
          std::vector<ivec3> list;
          for (int y = 0; y < chn.y; y++)
            for (int z = 0; z < chn.z; z++)
              for (int x = 0; x < chn.x; x++) {
                const ivec3 cc = ch0 + ivec3(x, y, z);
                if ((cc.x + 1) * CS <= gmin.x || cc.x * CS >= gmin.x + G.nx * s || (cc.z + 1) * CS <= gmin.z || cc.z * CS >= gmin.z + G.nz * s) continue;
                list.push_back(cc);
              }
          lodOverlayChunks(c.reg, (uint32_t)p.seed, G, list, [&](ivec3 cc, uint32_t* out) {
            const ivec3 r = cc - ch0;
            std::memcpy(out, vox.data() + (((size_t)r.y * chn.z + r.z) * chn.x + r.x) * CS3, (size_t)CS3 * sizeof(uint32_t));
            return true;
          });
        }
        copy(G, kind);
      }
    auto standing = [](uint8_t k) { return k == LC_THIN || k == LC_GROWN || k == LC_BUILT; };
    auto stands = [&](int cx, int cy, int cz) { return standing(kind[((size_t)cy * cn.z + cz) * cn.x + cx]); };
    for (size_t k = 0; k < kind0.size(); k++) {
      T.made[level] += standing(kind0[k]);
      T.same[level] += standing(kind0[k]) && kind[k] != LC_OPEN;
      T.fresh[level] += standing(kind[k]) && !standing(kind0[k]);
      T.ground[level] += kind0[k] == LC_GROUND || kind0[k] == LC_CANOPY;
      T.groundOff[level] += (kind0[k] == LC_GROUND || kind0[k] == LC_CANOPY) != (kind[k] == LC_GROUND || kind[k] == LC_CANOPY);
    }
    // cells of trees and structures: is any such matter in them?
    for (int cy = 0; cy < cn.y; cy++)
      for (int cz = 0; cz < cn.z; cz++)
        for (int cx = 0; cx < cn.x; cx++) {
          if (!stands(cx, cy, cz)) continue;
          T.cells[level]++;
          bool any = false;
          int ground = 0;
          for (int y = 0; y < s && !any; y++)
            for (int z = 0; z < s && !any; z++)
              for (int x = 0; x < s && !any; x++) {
                const uint8_t r = real[((size_t)(cy * s + y) * n.z + cz * s + z) * n.x + cx * s + x];
                any = r == 1 || r == 2;
                ground += r == 3;
              }
          // (cells made from a chunk's voxels also keep thin ground: a rib of rock at a cave's mouth)
          T.bare[level] += !any && (edited ? ground == 0 : ground * 2 < s * s * s);
        }
    for (const Tree& t : trees) {
      bool any = false;
      for (int cy = (t.lo.y - vmin.y) / s; cy <= (t.hi.y - 1 - vmin.y) / s && !any; cy++)
        for (int cz = (t.lo.z - vmin.z) / s; cz <= (t.hi.z - 1 - vmin.z) / s && !any; cz++)
          for (int cx = (t.lo.x - vmin.x) / s; cx <= (t.hi.x - 1 - vmin.x) / s && !any; cx++) any = stands(cx, cy, cz);
      T.shown[level][std::clamp(t.kind, 0, 11)] += any;
    }
    if (level == 4) {
      T.columns4 = cn.x * cn.z;
      for (int cz = 0; cz < cn.z; cz++)
        for (int cx = 0; cx < cn.x; cx++) {
          bool any = boxed[(size_t)cz * cn.x + cx] != 0;
          for (int cy = 0; cy < cn.y && !any; cy++) any = stands(cx, cy, cz);
          T.kept4 += any;
        }
    }
  }
  T.ok = true;
  if (print) {
    std::printf("lod truth %-9s%s at %d %d %d: %zu trees and rocks, %.1f%% of the ground under them\n", name, edited ? " (as edited chunks)" : "", vmin.x, vmin.y,
                vmin.z, trees.size(), T.cover * 100);
    for (int level = 1; level <= 4; level++) {
      std::printf("  level %d: %6d cells of trees and structures, %4d with nothing in them;  shown by kind", level, T.cells[level], T.bare[level]);
      for (int k = 0; k < 12; k++)
        if (T.of[k]) std::printf("  %d: %d/%d", k, T.shown[level][k], T.of[k]);
      if (edited)
        std::printf(";  of the generator's %d cells %d are there, %d more;  of its %d cells of ground %d differ", T.made[level], T.same[level],
                    T.fresh[level], T.ground[level], T.groundOff[level]);
      std::printf("\n");
    }
    std::printf("  16-voxel cells: %d of %d columns hold a cell (%.1f%%)\n", T.kept4, T.columns4, 100.0 * T.kept4 / std::max(1, T.columns4));
  }
  return T;
}

// Every structure near the origin: in the cells of levels 1 to 3, cells of it (built for the most part, or kept by
// the outline rule) inside the box of its walls and roof; at levels 4 to 6 one box (CoarseGrid::boxes) over its
// ground plan, on the ground as the level draws it. With the chunks it stands in laid over the tiles as edited
// chunks are, it stays as drawn (the box too).
static void lodStructures(Content& c, bool print) {
  GenParams p;
  p.seed = 4242;
  WorldGen g;
  g.init(p, c.reg);
  static const char* kKinds[6] = {"", "house", "tower", "ruin", "well", "stilt hut"};
  WorldGen::StructPlan P;
  int found = 0;
  for (int rz = -3; rz < 3; rz++)
    for (int rx = -3; rx < 3; rx++) {
      if (!g.structurePlan(rx, rz, P)) continue;
      found++;
      const int high = P.kind == 4 ? 9 : P.kind == 3 ? 8 : P.stories * P.storyH + (P.kind == 2 ? 1 : std::min(P.w, P.d) / 2);
      const int outline = std::max(P.w * P.d, std::max(P.w, P.d) * high);  // its largest outline, in voxels
      const ivec3 lo(P.x0, P.floorY, P.z0), hi(P.x0 + P.w, P.floorY + high, P.z0 + P.d);
      // ...and the same with the chunks it stands in laid over the tile as edited chunks are: it stays as drawn
      const ivec3 ch0(floordiv(lo.x, CS) - 1, floordiv(lo.y, CS) - 1, floordiv(lo.z, CS) - 1);
      const ivec3 chn(floordiv(hi.x - 1, CS) + 2 - ch0.x, floordiv(hi.y - 1, CS) + 2 - ch0.y, floordiv(hi.z - 1, CS) + 2 - ch0.z);
      std::vector<uint32_t> vox((size_t)chn.x * chn.y * chn.z * CS3);
      std::vector<ivec3> chunks;
      for (int y = 0; y < chn.y; y++)
        for (int z = 0; z < chn.z; z++)
          for (int x = 0; x < chn.x; x++) {
            chunks.push_back(ch0 + ivec3(x, y, z));
            g.generate(chunks.back(), vox.data() + (((size_t)y * chn.z + z) * chn.x + x) * CS3);
          }
      int cells[7] = {}, edited[7] = {}, same[7] = {}, boxes[7] = {}, eboxes[7] = {};
      bool placed = true;
      for (int level = 1; level <= 6; level++) {
        const int s = 1 << level, TS = LOD_N * s;
        for (int tz = floordiv(lo.z, TS); tz <= floordiv(hi.z - 1, TS); tz++)
          for (int tx = floordiv(lo.x, TS); tx <= floordiv(hi.x - 1, TS); tx++) {
            CoarseGrid G, E;
            g.generateCoarse(level, tx, tz, G);
            E = G;
            lodOverlayChunks(c.reg, (uint32_t)p.seed, E, chunks, [&](ivec3 cc, uint32_t* out) {
              const ivec3 r = cc - ch0;
              std::memcpy(out, vox.data() + (((size_t)r.y * chn.z + r.z) * chn.x + r.x) * CS3, (size_t)CS3 * sizeof(uint32_t));
              return true;
            });
            // its box: in voxels, over its ground plan (a round tower's: the square inside it; a well's: with its
            // rim) to the rounding of an eighth of a cell, from the ground to its roof (lifted by up to a cell where
            // the cells bury it), in the tile whose columns hold its middle
            auto ours = [&](const CoarseBox& b, bool check) {
              const double v[2][3] = {{(G.x0 * 8.0 + b.lo[0]) * s / 8, (G.y0 * 8.0 + b.lo[1]) * s / 8, (G.z0 * 8.0 + b.lo[2]) * s / 8},
                                      {(G.x0 * 8.0 + b.hi[0]) * s / 8, (G.y0 * 8.0 + b.hi[1]) * s / 8, (G.z0 * 8.0 + b.hi[2]) * s / 8}};
              const double mx = (v[0][0] + v[1][0]) / 2, mz = (v[0][2] + v[1][2]) / 2, r = s / 8.0 + 1.5;
              if (mx < lo.x - r || mx >= hi.x + r || mz < lo.z - r || mz >= hi.z + r) return false;
              const double tx0 = (double)tx * TS, tz0 = (double)tz * TS;
              if (mx < tx0 || mx >= tx0 + TS || mz < tz0 || mz >= tz0 + TS) return false;
              if (check) {
                const bool was = placed;
                placed &= v[0][0] >= lo.x - r && v[1][0] <= hi.x + r && v[0][2] >= lo.z - r && v[1][2] <= hi.z + r;
                placed &= (v[1][0] - v[0][0] + 2 * r) * (v[1][2] - v[0][2] + 2 * r) >= 0.6 * P.w * P.d;  // (to the rounding)
                placed &= v[1][1] > v[0][1] && v[1][1] <= hi.y + s + r && std::fabs(v[0][1] - P.floorY) <= s + r;
                placed &= b.top != 0 && b.side != 0;
                if (was && !placed && print)
                  std::printf("  level %d: box %.0f %.0f %.0f to %.0f %.0f %.0f, plan %d %d %d to %d %d %d (ground under it from %d)\n", level, v[0][0], v[0][1],
                              v[0][2], v[1][0], v[1][1], v[1][2], lo.x, lo.y, lo.z, hi.x, hi.y, hi.z, P.groundMin);
              }
              return true;
            };
            for (const CoarseBox& b : G.boxes) boxes[level] += ours(b, true);
            for (const CoarseBox& b : E.boxes) eboxes[level] += ours(b, false);
            for (int j = std::max(0, floordiv(lo.y, s) - G.y0); j <= std::min(G.ny - 1, floordiv(hi.y - 1, s) - G.y0); j++)
              for (int l = std::max(LOD_PAD, floordiv(lo.z, s) - G.z0); l <= std::min(LOD_PAD + LOD_N - 1, floordiv(hi.z - 1, s) - G.z0); l++)
                for (int i = std::max(LOD_PAD, floordiv(lo.x, s) - G.x0); i <= std::min(LOD_PAD + LOD_N - 1, floordiv(hi.x - 1, s) - G.x0); i++) {
                  const uint8_t k = G.kind[G.idx(i, j, l)], e = E.kind[E.idx(i, j, l)];
                  const bool was = k == LC_BUILT || k == LC_THIN;
                  cells[level] += was;
                  edited[level] += e == LC_BUILT || e == LC_THIN;
                  same[level] += was && e != LC_OPEN;
                }
          }
      }
      if (print)
        std::printf("lod structure %-9s at %5d %4d %5d, %2d x %2d x %2d: cells %4d %3d %3d; as edited chunks %4d %3d %3d, of the generator's %4d %3d %3d;"
                    " boxes %d %d %d (edited %d %d %d)%s\n",
                    kKinds[P.kind], P.x0, P.floorY, P.z0, P.w, high, P.d, cells[1], cells[2], cells[3], edited[1], edited[2], edited[3], same[1], same[2],
                    same[3], boxes[4], boxes[5], boxes[6], eboxes[4], eboxes[5], eboxes[6], placed ? "" : ", misplaced");
      for (int level = 1; level <= 3; level++) {
        CHECK(cells[level] > 0 || outline * 2 < (1 << level) * (1 << level));
        CHECK(same[level] * 100 >= cells[level] * 95 && edited[level] * 4 <= cells[level] * 5 + 8);
      }
      for (int level = 4; level <= 6; level++) CHECK(boxes[level] == 1 && eboxes[level] == 1);
      CHECK(placed);
    }
  CHECK(found >= 4);
}
static void lodTruths(Content& c, bool print) {
  struct Scene { const char* name; int biome; };
  const Scene scenes[] = {{"forest", B_FOREST}, {"taiga", B_TAIGA}, {"birch", B_BIRCH}, {"plains", B_PLAINS}, {"jungle", B_JUNGLE}, {"savanna", B_SAVANNA}};
  for (const Scene& sc : scenes) {
    GenParams p;
    p.seed = 4242;
    p.biome = sc.biome;
    for (int edited = 0; edited < 2; edited++) {
    const LodTruth T = lodTruth(c, p, sc.name, print, edited != 0);
    CHECK(T.ok);
    if (!T.ok) continue;
    int trees = 0;
    for (int k = 1; k <= 7; k++) trees += T.of[k];
    CHECK(trees >= 10);
    for (int level = 1; level <= 4; level++) {
      // no cell of tree or house without one: all but a few in a thousand hold some of it (in 16-voxel cells, where
      // trees are boxes of their size, a few in a hundred)
      CHECK(T.bare[level] * (level == 4 ? 50 : 500) <= T.cells[level]);
      // as edited chunks: what the generator draws is there (nearly all of it: a leaf it expects where the ground
      // is in the way is not in the chunk), and little is added to it (what its trees pass leaves out: bushes,
      // roots, thin ground)
      if (edited) {
        CHECK(T.same[level] * 100 >= T.made[level] * (level == 4 ? 97 : 99));
        CHECK(T.fresh[level] * 10 <= T.made[level] + 500);
        CHECK(T.leafGround[level] == 0);  // the ground under a crown shows the ground
      }
      for (int k = 1; k <= 7; k++) {
        if (!T.of[k]) continue;
        // every tree up to 4-voxel cells; with 8-voxel cells all whose crown is a cell wide (oak, pine, jungle
        // giant, blossom), and of the thin ones (birch, acacia, palm) at least half: they are kept in the share
        // they hide of their cells
        if (level <= 2) CHECK(T.shown[level][k] == T.of[k]);
        else if (level == 3 && (k == 1 || k == 3 || k == 4 || k == 6)) CHECK(T.shown[level][k] * 100 >= T.of[k] * 98);
        else if (level == 3) CHECK(T.shown[level][k] * 2 >= T.of[k]);
      }
    }
    // 16-voxel cells: as many columns hold a block (or lie under a structure's box) as the ground is covered, seen
    // from above
    const double share = (double)T.kept4 / std::max(1, T.columns4);
    CHECK(share > T.cover * 0.6 && share < T.cover * 1.5);
    }
  }
  lodStructures(c, print);
}

// What making distant terrain costs (TRIVOX_TEST_ONLY=lodtime): per level, the time to generate, mesh and light a
// tile column, on one thread, and the quads and light texels it comes to. Four columns around the origin each.
static void lodTimes(Content& c) {
  struct Scene { const char* name; int biome; };
  const Scene scenes[] = {{"mixed", -1}, {"taiga", B_TAIGA}, {"forest", B_FOREST}, {"jungle", B_JUNGLE}, {"plains", B_PLAINS}};
  const vec3 sun = normalize(vec3(0.4f, 0.8f, 0.3f));
  for (const Scene& sc : scenes) {
    GenParams p;
    p.seed = 4242;
    p.biome = sc.biome;
    WorldGen g;
    g.init(p, c.reg);
    { CoarseGrid warm; g.generateCoarse(1, 5, 5, warm); }  // (states and shapes made on first use)
    std::printf("lodtime %s: ms per tile column (generate + mesh + light), quads, light texels\n", sc.name);
    double all = 0;
    uint64_t meshHash = 0;  // (of every quad, face and light value: a change that should leave the tiles as they are shows here)
    for (int level = 1; level <= 6; level++) {
      double tg = 0, tm = 0, tl = 0, tc = 0;
      size_t quads = 0, texels = 0, cardQuads = 0, cardTexels = 0, withQuads = 0, withTexels = 0;
      int n = 0;
      for (int tz = -1; tz <= 0; tz++)
        for (int tx = -1; tx <= 0; tx++) {
          const double t0 = now();
          CoarseGrid G;
          g.generateCoarse(level, tx, tz, G);
          const double t1 = now();
          LodOcc occ;
          occ.build(c.reg, G);
          std::vector<LodMesh> ms;
          int ty0 = floordiv(G.y0, LOD_N), ty1 = floordiv(G.y0 + G.ny - 1, LOD_N);
          for (int ty = ty0; ty <= ty1; ty++) {
            LodMesh m;
            meshLodTile(c.reg, G, ty, m);
            if (!m.empty()) ms.push_back(std::move(m));
          }
          // (with crossed cards: what they take, and the tiles with them in all, meshed and lit)
          if (level <= LOD_MAX_FEATURE_LEVEL) {
            const double c0 = now();
            for (int ty = ty0; ty <= ty1; ty++) {
              LodMesh m;
              meshLodTile(c.reg, G, ty, m, true, true);
              if (m.empty()) continue;
              lightLodTile(occ, level, ty, sun, true, m);
              cardQuads += m.quads[LOD_CARD].size();
              cardTexels += m.cardTexels;
              for (int pass = 0; pass < LOD_PASSES; pass++) withQuads += m.quads[pass].size();
              withTexels += m.faces.size();
            }
            tc += now() - c0;
          }
          const double t2 = now();
          for (LodMesh& m : ms) {
            lightLodTile(occ, level, m.tile.y, sun, true, m);
            for (int pass = 0; pass < 3; pass++) {
              quads += m.quads[pass].size();
              for (const QuadInst& q : m.quads[pass]) meshHash = mix64(meshHash ^ q.a ^ ((uint64_t)q.b << 32)) + q.c + ((uint64_t)q.d << 32);
            }
            for (uint32_t f : m.faces) meshHash = mix64(meshHash ^ f);
            for (uint32_t l : m.light) meshHash = mix64(meshHash + l);
            texels += m.faces.size();
          }
          const double t3 = now();
          tg += t1 - t0;
          tm += t2 - t1;
          tl += t3 - t2;
          n++;
        }
      tm -= tc;  // (the cards' meshing and light apart)
      std::printf("  level %d: %6.1f = %6.1f + %5.1f + %6.1f   %7zu quads  %8zu texels\n", level, (tg + tm + tl) * 1000 / n, tg * 1000 / n,
                  tm * 1000 / n, tl * 1000 / n, quads / n, texels / n);
      if (level <= LOD_MAX_FEATURE_LEVEL)
        std::printf("    with cards: %6.1f ms meshed and lit, %7zu quads (%zu of cards), %8zu texels (%zu of cards): GPU %+.0f%%, CPU %+.0f%%; "
                    "cards' own %.0f%% and %.0f%% of the column without\n",
                    tc * 1000 / n, withQuads / n, cardQuads / n, withTexels / n, cardTexels / n,
                    100.0 * ((double)withQuads * 16 + (double)withTexels * Renderer::kLodTexelBytes) / std::max(1.0, (double)quads * 16 + (double)texels * Renderer::kLodTexelBytes) - 100.0,
                    100.0 * (double)withTexels / std::max<size_t>(1, texels) - 100.0,
                    100.0 * ((double)cardQuads * 16 + (double)cardTexels * Renderer::kLodTexelBytes) / std::max(1.0, (double)quads * 16 + (double)texels * Renderer::kLodTexelBytes),
                    100.0 * (double)cardTexels / std::max<size_t>(1, texels));
      all += (tg + tm + tl) * 1000 / n;
    }
    std::printf("  all six levels: %.1f ms  (meshes %016llx)\n", all, (unsigned long long)meshHash);
    // what the crossed cards add to generating a column: the same columns made with them and without, twice, taking
    // turns (the first of a pair warms what the second uses)
    for (int level = 1; level <= LOD_MAX_FEATURE_LEVEL; level++) {
      double with = 0, without = 0;
      int n = 0;
      size_t cards = 0;
      for (int rep = 0; rep < 2; rep++)
        for (int tz = -1; tz <= 0; tz++)
          for (int tx = -1; tx <= 0; tx++) {
            for (int k = 0; k < 2; k++) {
              const bool on = ((k + rep + tx + tz) & 1) != 0;
              CoarseGrid G;
              const double a = now();
              g.generateCoarse(level, tx, tz, G, true, on);
              (on ? with : without) += now() - a;
              if (on) cards += G.cards.size();
            }
            n++;
          }
      std::printf("  level %d generated: %6.1f ms with cards, %6.1f without (%+.0f%%), %zu cards\n", level, with * 1000 / n,
                  without * 1000 / n, 100.0 * with / std::max(1e-9, without) - 100.0, cards / n);
    }
    // the far levels (a view of hundreds of kilometres): what a column costs there, and the heights it spans
    if (sc.biome != -1) continue;
    for (int level = 8; level <= LOD_MAX_LEVELS; level += 2) {
      double tg = 0, tm = 0;
      size_t quads = 0;
      int n = 0, lo = INT32_MAX, hi = INT32_MIN;
      for (int tz = -1; tz <= 0; tz++)
        for (int tx = -1; tx <= 0; tx++) {
          const double t0 = now();
          CoarseGrid G;
          g.generateCoarse(level, tx, tz, G);
          const double t1 = now();
          int ty0 = floordiv(G.y0, LOD_N), ty1 = floordiv(G.y0 + G.ny - 1, LOD_N);
          for (int ty = ty0; ty <= ty1; ty++) {
            LodMesh m;
            meshLodTile(c.reg, G, ty, m);
            for (int pass = 0; pass < 3; pass++) quads += m.quads[pass].size();
          }
          tg += t1 - t0;
          tm += now() - t1;
          lo = std::min(lo, G.y0);
          hi = std::max(hi, G.y0 + G.ny);
          n++;
        }
      std::printf("  level %2d: %6.1f = %6.1f + %5.1f (generate + mesh)   %7zu quads   cells %d to %d high (%lld to %lld voxels)\n", level,
                  (tg + tm) * 1000 / n, tg * 1000 / n, tm * 1000 / n, quads / n, lo, hi, (long long)lo << level, (long long)hi << level);
    }
  }
}

// What an exact tile costs (TRIVOX_TEST_ONLY=lodexact): per level 1 to 3, a tile column made from the generator's
// coarse cells and then from the real voxels of the chunks that hold its surface (lodMakeExact), on one thread. Four
// columns around the origin each: ms to generate the chunks and to lay them over, chunks per column, quads before
// and after, and how many of the tile's cells changed.
static void lodExactTimes(Content& c) {
  struct Scene { const char* name; int biome, preset; };
  const Scene scenes[] = {{"mixed", -1, 0}, {"taiga", B_TAIGA, 0}, {"mountains", B_MOUNTAINS, 0}, {"amplified", -1, 1}};
  const vec3 sun = normalize(vec3(0.4f, 0.8f, 0.3f));
  for (const Scene& sc : scenes) {
    GenParams p;
    p.seed = 4242;
    p.biome = sc.biome;
    if (sc.preset) p.applyPreset(sc.preset);
    WorldGen g;
    g.init(p, c.reg);
    { CoarseGrid warm; g.generateCoarse(1, 5, 5, warm); }
    { std::vector<uint32_t> warm(CS3); g.generate(ivec3(0, 0, 0), warm.data()); }
    GenParams pb = p;
    pb.trees = pb.vegetation = pb.structures = 0;
    WorldGen bare;
    bare.init(pb, c.reg);
    std::printf("lodexact %s (overhangs reach %d voxels): ms per tile column\n", sc.name, g.overhangReach());
    {
      // (what a chunk's columns cost: generateCells works them out for every chunk, 34 x 34 of them)
      const double a = now();
      float sum = 0;
      for (int k = 0; k < 16; k++)
        for (int z = -1; z <= CS; z++)
          for (int x = -1; x <= CS; x++) sum += g.column(k * CS + x, z).height;
      std::printf("  a chunk's columns: %.2f ms (%g)\n", (now() - a) * 1000 / 16, sum > 0 ? 1.0 : 0.0);
    }
    for (int level = 1; level <= 3; level++) {
      double tq = 0, tc = 0, to = 0, tmq = 0, tme = 0, tb = 0;
      size_t quadsQ = 0, quadsE = 0, cellsAll = 0, cellsChanged = 0, cellsRecoloured = 0;
      int chunks = 0, n = 0;
      const std::vector<ivec3> none;
      for (int tz = -1; tz <= 0; tz++)
        for (int tx = -1; tx <= 0; tx++) {
          double t0 = now();
          CoarseGrid Q;
          g.generateCoarse(level, tx, tz, Q);
          tq += now() - t0;
          CoarseGrid E = Q;
          double inGen = 0;
          std::vector<ivec3> list;
          t0 = now();
          chunks += lodMakeExact(c.reg, (uint32_t)p.seed, E, g, none, [&](ivec3 cc, uint32_t* out, const ColumnInfo* cols) {
            const double a = now();
            g.generate(cc, out, nullptr, cols);
            inGen += now() - a;
          }, &list);
          const double all = now() - t0;
          tc += inGen;
          to += all - inGen;
          // (what the same chunks cost a world without trees, plants and houses: how much of it is theirs)
          {
            std::vector<uint32_t> out(CS3);
            const double a = now();
            for (const ivec3& cc : list) bare.generate(cc, out.data());
            tb += now() - a;
          }
          // the tile's own cells (not its pad) that show: matter with air beside it in either grid. Changed: matter
          // in one and not the other, or another block
          auto at = [&](const CoarseGrid& G, int x, int y, int z) -> uint32_t {
            const int j = y - G.y0;
            if (j < 0) return G.below;
            if (j >= G.ny || x < 0 || z < 0 || x >= G.nx || z >= G.nz) return 0u;
            return G.cells[G.idx(x, j, z)];
          };
          auto opaque = [&](uint32_t st) { return st && !(c.reg.state(st).flags & SF_LIQUID); };
          auto shows = [&](const CoarseGrid& G, int x, int y, int z) {
            if (!opaque(at(G, x, y, z))) return false;
            for (const ivec3& d : DIRS)
              if (!opaque(at(G, x + d.x, y + d.y, z + d.z))) return true;
            return false;
          };
          for (int y = std::min(Q.y0, E.y0) - 1; y < std::max(Q.y0 + Q.ny, E.y0 + E.ny); y++)
            for (int z = LOD_PAD; z < LOD_PAD + LOD_N; z++)
              for (int x = LOD_PAD; x < LOD_PAD + LOD_N; x++) {
                const bool sq = shows(Q, x, y, z), se = shows(E, x, y, z);
                if (!sq && !se) continue;
                cellsAll++;
                const uint32_t a = at(Q, x, y, z), b = at(E, x, y, z);
                cellsChanged += opaque(a) != opaque(b);
                cellsRecoloured += opaque(a) && opaque(b) && a != b;
              }
          for (int pass = 0; pass < 2; pass++) {
            const CoarseGrid& G = pass ? E : Q;
            t0 = now();
            LodOcc occ;
            occ.build(c.reg, G);
            for (int ty = floordiv(G.y0, LOD_N); ty <= floordiv(G.y0 + G.ny - 1, LOD_N); ty++) {
              LodMesh m;
              meshLodTile(c.reg, G, ty, m);
              if (m.empty()) continue;
              lightLodTile(occ, level, m.tile.y, sun, true, m);
              for (int q = 0; q < 3; q++) (pass ? quadsE : quadsQ) += m.quads[q].size();
            }
            (pass ? tme : tmq) += now() - t0;
          }
          n++;
        }
      std::printf("  level %d: quick %5.1f + mesh %5.1f | exact: chunks %6.1f + laid over %5.1f + mesh %5.1f   %5.1f chunks"
                  " (%6.1f bare)   quads %6zu -> %6zu   of the cells that show: %4.1f%% matter or not, %4.1f%% another block\n",
                  level, tq * 1000 / n, tmq * 1000 / n, tc * 1000 / n, to * 1000 / n, tme * 1000 / n, (double)chunks / n, tb * 1000 / n,
                  quadsQ / n, quadsE / n, 100.0 * (double)cellsChanged / (double)std::max<size_t>(1, cellsAll),
                  100.0 * (double)cellsRecoloured / (double)std::max<size_t>(1, cellsAll));
    }
  }
}

// ---------------------------------------------------------------- commands
struct TestCmdEnv : cmd::CmdEnv {
  World& w;
  std::vector<cmd::PlayerInfo> ps;
  std::vector<std::pair<int, std::string>> out;  // (kind, text)
  std::map<int, uint32_t> given;
  uint32_t heldState = 0;
  double clock = 1000;
  int64_t editedCells = 0;
  explicit TestCmdEnv(World& w_) : w(w_) {}
  World& world() override { return w; }
  std::vector<cmd::PlayerInfo> players() override { return ps; }
  void output(int, const std::string& text, int kind) override { out.push_back({kind, text}); }
  void teleport(int id, vec3 feet) override {
    for (auto& p : ps)
      if (p.id == id) { p.feet = feet; p.eye = feet + vec3(0, 5.4f, 0); }
  }
  void setFlying(int id, bool on) override {
    for (auto& p : ps)
      if (p.id == id) p.flying = on;
  }
  void look(int id, float yaw, float pitch) override {
    for (auto& p : ps)
      if (p.id == id) {
        p.yaw = yaw;
        p.pitch = pitch;
        p.look = vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
      }
  }
  bool give(int id, uint32_t s, int) override { given[id] = s; return true; }
  uint32_t held(int) override { return heldState; }
  void edited(const std::vector<std::pair<ivec3, uint32_t>>& e, const std::vector<uint32_t>&) override { editedCells += (int64_t)e.size(); }
  double now() override { return clock; }
  std::string last() const { return out.empty() ? std::string() : out.back().second; }
  bool said(const std::string& s) const {
    for (auto& o : out)
      if (o.second.find(s) != std::string::npos) return true;
    return false;
  }
  bool failed() const {
    for (auto& o : out)
      if (o.first == 2) return true;
    return false;
  }
  // builds turned by any angle (the game makes them bodies): what was asked
  std::map<uint32_t, std::vector<std::pair<ivec3, uint32_t>>> bodies;
  uint32_t nextBody = 1;
  vec4 lastQ{0, 0, 0, 1};
  int canTurn(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4, vec3, float& lift, std::string&) override {
    lift = 0;
    return cells.empty() ? -1 : 1;
  }
  uint32_t turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3, float) override {
    for (auto& c : cells)  // (they are gone from the world first)
      if (w.get(c.first.x, c.first.y, c.first.z)) return 0;
    lastQ = q;
    bodies[nextBody] = cells;
    return nextBody++;
  }
  bool removeBody(uint32_t id) override { return bodies.erase(id) > 0; }
  std::map<std::string, bool> rulesSet;
  void ruleChanged(const std::string& name, bool on) override { rulesSet[name] = on; }
  std::vector<ivec3> ignited;
  void ignite(const std::vector<ivec3>& cells, float) override { ignited.insert(ignited.end(), cells.begin(), cells.end()); }
  std::vector<std::pair<ivec3, uint32_t>> thrown;
  bool throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3) override {
    thrown.insert(thrown.end(), cells.begin(), cells.end());
    return true;
  }
  vec3 spawnSet{0, 0, 0};
  void setSpawn(vec3 p) override { spawnSet = p; }
  std::string dir;  // (the world's folder: pictures)
  std::string dataDir() override { return dir; }
};

// command blocks: what they hold and when they run, chains, clocks, signals, players setting them off, carrying their
// commands when copied or moved, undo, saving (on the command test world)
template <class RunFn, class PumpFn>
static void testCommandBlocks(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, PumpFn& pump, int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  auto S = [](int v) { return std::to_string(v); };
  auto at = [&](ivec3 p) { return S(p.x) + " " + S(p.y) + " " + S(p.z); };
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
  uint32_t lamp = reg.simple(reg.modelFull, reg.textureId("lamp_warm"));
  uint32_t cube = reg.simple(reg.modelFull, reg.textureId("command"));
  CHECK(cube && isCommandBlock(reg, cube) && !isCommandBlock(reg, stone));
  auto ticks = [&](int n) {
    for (int k = 0; k < n; k++) {
      host.update(50);
      pump();
    }
  };
  auto logSays = [&](ivec3 p, const std::string& t) {
    const CmdBlock* b = host.blocks.get(p);
    if (!b) return false;
    for (auto& l : b->log)
      if (l.text.find(t) != std::string::npos) return true;
    return false;
  };
  // ---- the words
  {
    ScriptP a = parse(reg, "place command block at 1 2 3 running { say hi; place stone above self } every 2 s");
    CHECK(a->ok() && a->stmts.size() == 1);
    if (a->ok() && a->stmts.size() == 1) {
      auto& b = *a->stmts[0]->object->blk;
      CHECK(b.hasCommands && b.commands == " say hi; place stone above self " && b.trigger == "every" && b.triggerArg);
      int verbs = 0;  // (the commands inside are coloured as commands)
      for (auto& sp : a->spans) verbs += sp.cat == Cat::Verb;
      CHECK(verbs == 3);
    }
    ScriptP n = parse(reg, "place command at 1 2 3 running { place command at 2 2 3 running { say \"}\" } } on signal door");
    CHECK(n->ok() && n->stmts.size() == 1 && n->stmts[0]->object->blk->trigger == "signal" &&
          n->stmts[0]->object->blk->signal == "door");
    const char* trig[][2] = {{"when a player is near 5", "near"}, {"while a player is near 3 every 0.5 s", "while near"},
                             {"when stepped on", "step"}, {"when touched", "touch"}, {"on load", "load"},
                             {"when a neighbour changes", "change"}, {"on signal bell", "signal"}, {"manually", "manual"},
                             {"every 1 min", "every"}};
    for (auto& t : trig) {
      ScriptP p = parse(reg, std::string("place command block at 0 0 0 running { say hi } ") + t[0]);
      bool ok = p->ok() && p->stmts.size() == 1 && p->stmts[0]->object->blk->trigger == t[1];
      if (!ok) std::printf("  trigger `%s` did not parse\n", t[0]);
      CHECK(ok);
    }
    ScriptP f = parse(reg, "fill from 0 0 0 to 1 0 0 with command stairs running { say hi } when touched");
    CHECK(f->ok() && f->stmts.size() == 1);
    ScriptP st = parse(reg, "set trigger of there to when a player is near 4");
    CHECK(st->ok() && st->stmts.size() == 1 && st->stmts[0]->cmd->name() == "set trigger");
    ScriptP sc = parse(reg, "set commands of 1 2 3 to { say a; say b }");
    CHECK(sc->ok() && sc->stmts.size() == 1 && sc->stmts[0]->cmd->name() == "set commands");
    ScriptP rb = parse(reg, "run command blocks within 10");
    CHECK(rb->ok() && rb->stmts.size() == 1 && rb->stmts[0]->cmd->name() == "run block");
  }
  // ---- placed with commands, run by a command; what it says goes to its log
  ivec3 A(-30, y1, -30);
  run("place command block at " + at(A) + " running { place stone above self }");
  CHECK(w.get(A.x, A.y, A.z) == cube);
  const CmdBlock* ab = host.blocks.get(A);
  CHECK(ab && ab->text == " place stone above self " && ab->trigger == TR_MANUAL);
  CHECK(w.get(A.x, A.y + 1, A.z) == 0);  // (manual: not run yet)
  run("run block at " + at(A));
  CHECK(w.get(A.x, A.y + 1, A.z) == stone);
  CHECK(logSays(A, "Placed stone"));
  CHECK(env.said("Placed stone"));  // (run by hand: who ran it hears it too)
  run("place stone at " + at(A));  // no longer a command block: its commands are gone
  CHECK(!host.blocks.get(A));
  run("undo");  // ...and come back with it
  CHECK(w.get(A.x, A.y, A.z) == cube && host.blocks.get(A) && host.blocks.get(A)->text == " place stone above self ");
  run("place stone running { say hi } at " + at(A + ivec3(0, 3, 0)));
  CHECK(env.failed() && env.said("only a command block"));
  // ---- a chain: B runs C, C runs D, D places a lamp
  ivec3 B(-30, y1, -27), C(-28, y1, -27), D(-26, y1, -27);
  run("place command at " + at(D) + " running { place lamp above self }");
  run("place command at " + at(C) + " running { run block at " + at(D) + " }");
  run("place command at " + at(B) + " running { run block at " + at(C) + " }");
  run("run block at " + at(B));
  CHECK(w.get(D.x, D.y + 1, D.z) == lamp);
  // ---- a block placing a command block with commands, which then runs
  ivec3 E(-30, y1, -24), E2(-28, y1, -24);
  run("place command at " + at(E) + " running { place command at " + at(E2) + " running { place stone above self } }");
  run("run block at " + at(E));
  CHECK(w.get(E2.x, E2.y, E2.z) == cube && host.blocks.get(E2) && host.blocks.get(E2)->text == " place stone above self ");
  run("trigger " + at(E2));
  CHECK(w.get(E2.x, E2.y + 1, E2.z) == stone);
  // ---- a block that runs itself is a clock: once a tick, never a freeze; disable stops it
  ivec3 F(-30, y1, -21);
  run("place command at " + at(F) + " running { run self }");
  uint32_t r0 = host.blocks.get(F) ? host.blocks.get(F)->runs : 0;
  host.runBlock(F, -1);
  ticks(10);
  uint32_t r1 = host.blocks.get(F) ? host.blocks.get(F)->runs : 0;
  CHECK(r1 - r0 >= 9 && r1 - r0 <= 11);
  run("disable " + at(F));
  CHECK(host.blocks.get(F) && !host.blocks.get(F)->enabled);
  ticks(3);
  uint32_t r2 = host.blocks.get(F)->runs;
  ticks(3);
  CHECK(host.blocks.get(F)->runs == r2);
  run("enable " + at(F));
  CHECK(host.blocks.get(F)->enabled);
  run("set commands of " + at(F) + " to { say tick }");
  ticks(2);
  // ---- a long chain: deeper than 64 goes on in the next tick (every block still runs, once)
  {
    const int N = 80;
    for (int k = N - 1; k >= 0; k--) {
      ivec3 p(-60 + k % 20, y1 + 6 + k / 20, -10);
      ivec3 q(-60 + (k + 1) % 20, y1 + 6 + (k + 1) / 20, -10);
      std::string body = k == N - 1 ? "place lamp above self" : "run block at " + at(q);
      run("place command at " + at(p) + " running { " + body + " }");
    }
    int before = host.blockRuns;
    run("run block at " + at(ivec3(-60, y1 + 6, -10)));
    ticks(4);
    ivec3 last(-60 + (N - 1) % 20, y1 + 6 + (N - 1) / 20, -10);
    CHECK(w.get(last.x, last.y + 1, last.z) == lamp);
    CHECK(host.blockRuns - before == N);
  }
  // ---- every 1 s (the clock: env.clock goes up 0.25 s a tick)
  ivec3 G(-30, y1, -18);
  run("place command at " + at(G) + " running { say beep } every 1 s");
  CHECK(host.blocks.get(G) && host.blocks.get(G)->trigger == TR_EVERY && host.blocks.get(G)->param == 1);
  uint32_t g0 = host.blocks.get(G)->runs;
  ticks(17);
  uint32_t g1 = host.blocks.get(G)->runs - g0;
  CHECK(g1 >= 3 && g1 <= 5);
  CHECK(logSays(G, "beep"));
  // ---- a clock that lights a lamp over itself for a while (wait inside a block: self stays its cell)
  {
    ivec3 K(-34, y1, -18);
    run("place command at " + at(K) + " running { place lamp above self; wait 0.5 s; delete above self } every 1 s");
    int lit = 0, dark = 0;
    for (int k = 0; k < 24; k++) {
      ticks(1);
      CHECK(w.get(K.x, K.y, K.z) == cube);  // (never itself)
      if (w.get(K.x, K.y + 1, K.z) == lamp) lit++;
      else if (w.get(K.x, K.y + 1, K.z) == 0) dark++;
    }
    CHECK(lit >= 4 && dark >= 4);
    CHECK(host.blocks.get(K) && host.blocks.get(K)->runs >= 4);
    run("delete " + at(K));
    run("delete " + at(K + ivec3(0, 1, 0)));
  }
  // ---- a signal
  ivec3 H(-30, y1, -15);
  run("place command at " + at(H) + " running { place lamp above self } on signal door");
  run("signal door");
  ticks(1);
  CHECK(w.get(H.x, H.y + 1, H.z) == lamp);
  // ---- a player coming near (once, until they leave and come back), stepping on, touching
  ivec3 I(-40, y1, -40);
  run("place command at " + at(I) + " running { say hello } when a player is near 4");
  uint32_t i0 = host.blocks.get(I)->runs;
  env.ps[0].feet = vec3(-40.5f, (float)y1, -41.5f);
  ticks(3);
  CHECK(host.blocks.get(I)->runs == i0 + 1);
  env.ps[0].feet = vec3(0.5f, (float)y1, 0.5f);
  ticks(2);
  env.ps[0].feet = vec3(-39.5f, (float)y1, -38.5f);
  ticks(2);
  CHECK(host.blocks.get(I)->runs == i0 + 2);
  ivec3 J(-44, y1, -40);
  run("place command at " + at(J) + " running { say ouch } when stepped on");
  env.ps[0].feet = vec3(-43.5f, (float)y1 + 1, -39.5f);
  ticks(2);
  CHECK(host.blocks.get(J)->runs == 1 && logSays(J, "ouch"));
  env.ps[0].feet = vec3(0.5f, (float)y1, 0.5f);
  ticks(1);
  // ---- a block next to it changing
  ivec3 K(-48, y1, -40);
  run("place command at " + at(K) + " running { say changed } when a neighbour changes");
  run("place stone at " + at(K + ivec3(1, 0, 0)));
  ticks(2);
  CHECK(host.blocks.get(K)->runs == 1 && logSays(K, "changed"));
  // ---- set commands and trigger, undo puts the old commands back; output
  run("set commands of " + at(A) + " to { say one }");
  CHECK(host.blocks.get(A)->text == " say one ");
  run("set trigger of " + at(A) + " to every 3 s");
  CHECK(host.blocks.get(A)->trigger == TR_EVERY && host.blocks.get(A)->param == 3);
  run("undo");
  CHECK(host.blocks.get(A)->trigger == TR_MANUAL);
  run("undo");
  CHECK(host.blocks.get(A)->text == " place stone above self ");
  run("output of " + at(A));
  CHECK(env.said("place stone above self") && env.said("runs when something runs it"));
  run("inspect " + at(A));
  CHECK(env.said("running {") && env.said("a command block"));
  run("set commands of " + at(ivec3(-30, y1 - 1, -30)) + " to { say x }");  // (the ground is not a command block)
  CHECK(env.failed());
  // ---- copying and moving take commands along; undo of a move puts them back
  run("select from " + at(B) + " to " + at(D));
  run("copy selection");
  run("paste at " + at(C + ivec3(0, 0, -6)));  // (the middle of what was copied goes there: C)
  CHECK(host.blocks.get(B + ivec3(0, 0, -6)) && host.blocks.get(B + ivec3(0, 0, -6))->text == host.blocks.get(B)->text);
  run("move selection 4 up");
  CHECK(!host.blocks.get(B) && host.blocks.get(B + ivec3(0, 4, 0)) && host.blocks.get(D + ivec3(0, 4, 0)));
  run("undo");
  CHECK(host.blocks.get(B) && host.blocks.get(D) && !host.blocks.get(B + ivec3(0, 4, 0)));
  run("rotate selection 180");
  CHECK(host.blocks.get(B) && host.blocks.get(D));  // (B and D swap places: both still hold commands)
  CHECK(host.blocks.get(B)->text.find("place lamp") != std::string::npos);
  run("undo");
  CHECK(host.blocks.get(D)->text.find("place lamp") != std::string::npos);
  // ---- saved and loaded
  {
    Json j = host.blocks.toJson();
    CmdBlocks other(reg);
    bool ok = false;
    other.fromJson(Json::parse(j.dump(), &ok));
    CHECK(ok && other.size() >= 10);
    const CmdBlock* g = other.get(G);
    CHECK(g && g->trigger == TR_EVERY && g->param == 1 && g->text == " say beep ");
    const CmdBlock* h = other.get(H);
    CHECK(h && h->trigger == TR_SIGNAL && h->signal == "door");
    CHECK(other.get(F) && other.get(F)->text == " say tick ");
  }
  // ---- deleting the blocks takes their commands; the clocks stop
  // (the box they are all in: a sphere round them would reach chunks the test world has not loaded)
  run("select from " + at(ivec3(-64, y1 - 2, -64)) + " to " + at(ivec3(-1, y1 + 16, -1)) + "; delete command blocks in selection force");
  ticks(2);
  CHECK(host.blocks.size() == 0);
  run("fill from " + at(ivec3(-64, y1, -64)) + " to " + at(ivec3(-1, y1 + 12, -1)) + " with air");
  env.out.clear();
}

// copy, paste, move, clone, stack, rotate, mirror, resize and shapes (on the command test world)
template <class RunFn>
static void testTransformCommands(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  auto S = [](int v) { return std::to_string(v); };
  auto at = [&](int x, int y, int z) { return S(x) + " " + S(y) + " " + S(z); };
  auto box = [&](ivec3 a, ivec3 b) { return "from " + at(a.x, a.y, a.z) + " to " + at(b.x, b.y, b.z); };
  auto countIn = [&](ivec3 a, ivec3 b, std::function<bool(uint32_t)> f) {
    int n = 0;
    for (int y = a.y; y <= b.y; y++)
      for (int z = a.z; z <= b.z; z++)
        for (int x = a.x; x <= b.x; x++) n += f(w.get(x, y, z));
    return n;
  };
  auto isAir = [](uint32_t s) { return s == 0; };
  auto notAir = [](uint32_t s) { return s != 0; };
  auto snap = [&](ivec3 a, ivec3 b) {
    std::vector<uint32_t> v;
    for (int y = a.y; y <= b.y; y++)
      for (int z = a.z; z <= b.z; z++)
        for (int x = a.x; x <= b.x; x++) v.push_back(w.get(x, y, z));
    return v;
  };
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone"));
  uint32_t ice = reg.simple(reg.modelFull, reg.textureId("ice"));
  const int stairsModel = reg.modelId("stairs");
  // ---- the words
  {
    ScriptP a = parse(reg, "rotate selection 90 around x");
    CHECK(a->ok() && a->stmts.size() == 1 && a->stmts[0]->cmd && a->stmts[0]->cmd->name() == "rotate");
    if (a->ok()) {
      NodeP ax = a->stmts[0]->phrase(a->stmts[0]->cmd->phraseIndex("around"));
      CHECK(ax && ax->k == N::Word && ax->s == "axis" && ax->v == ivec3(1, 0, 0));
    }
    ScriptP b = parse(reg, "box of stone 5 by 3 by 7");
    CHECK(b->ok());
    if (b->ok()) {
      NodeP sz = b->stmts[0]->phrase(b->stmts[0]->cmd->phraseIndex("size"));
      CHECK(sz && sz->s == "size" && sz->kids.size() == 3);
    }
    ScriptP b2 = parse(reg, "box of stone 5x3x7");
    CHECK(b2->ok() && b2->stmts[0]->phrase(b2->stmts[0]->cmd->phraseIndex("size")) &&
          b2->stmts[0]->phrase(b2->stmts[0]->cmd->phraseIndex("size"))->kids.size() == 3);
    ScriptP d = parse(reg, "sphere of glass 5 at 1 2 3");  // a number for the radius, three for the place
    CHECK(d->ok());
    if (d->ok()) {
      NodeP r = d->stmts[0]->phrase(d->stmts[0]->cmd->phraseIndex("radius"));
      NodeP p = d->stmts[0]->phrase(d->stmts[0]->cmd->phraseIndex("at"));
      CHECK(r && r->k == N::Num && r->num == 5 && p);
    }
    ScriptP e = parse(reg, "helix of gold radius 4 height 20 turns 3");  // "turns" here is not an angle's unit
    CHECK(e->ok());
    ScriptP f = parse(reg, "box of glass 3 by 3 by 3 turned 45");  // the box turns, not each block
    CHECK(f->ok());
    if (f->ok()) {
      CHECK(f->stmts[0]->phrase(f->stmts[0]->cmd->phraseIndex("turned")) != nullptr);
      NodeP blk = f->stmts[0]->phrase(f->stmts[0]->cmd->phraseIndex("of"));
      CHECK(blk && blk->blk && blk->blk->layers.size() == 1 && blk->blk->layers[0].ops.empty());
    }
  }
  // ---- a little build: stone, ice and stairs, not the same any way round
  const ivec3 A(50, y1, 50), B(52, y1 + 1, 52);
  auto build = [&]() {
    run("delete " + box(ivec3(40, y1, 40), ivec3(70, y1 + 12, 70)) + " force");
    run("place stone at " + at(50, y1, 50) + "; place stone at " + at(51, y1, 50) + "; place ice at " + at(52, y1, 52) +
        "; place oak stairs facing north at " + at(50, y1 + 1, 51) + "; place stone at " + at(50, y1, 52));
  };
  build();
  const int blocks0 = countIn(A, B, notAir);
  CHECK(blocks0 == 5);
  std::vector<uint32_t> orig = snap(A, B);
  run("select " + box(A, B));
  // ---- four quarter turns: as it was (a square footprint keeps its place)
  run("rotate selection 90");
  CHECK(!env.failed() && env.said("Turned"));
  CHECK(snap(A, B) != orig && countIn(A, B, notAir) == blocks0);
  // the stairs turned with it: facing east now (clockwise from above), at the cell the turn took them to
  int stairsEast = 0;
  for (int z = A.z; z <= B.z; z++)
    for (int x = A.x; x <= B.x; x++) {
      uint32_t s = w.get(x, y1 + 1, z);
      if (s && reg.state(s).l[0].model == stairsModel) stairsEast++;
    }
  CHECK(stairsEast == 1);
  run("rotate selection 90; rotate selection 90; rotate selection 90");
  CHECK(snap(A, B) == orig);
  {
    Session& se = host.session(0);
    CHECK(se.hasSel() && se.a == A && se.b == B);
  }
  run("rotate selection 180 around x");
  CHECK(countIn(A, B, notAir) == blocks0 && snap(A, B) != orig);
  run("undo");
  CHECK(snap(A, B) == orig);
  // stairs turned four times by quarter turns about the other axes too
  run("tilt selection 90; tilt selection 90; tilt selection 90; tilt selection 90");
  CHECK(snap(A, B) == orig);
  // ---- mirrors: twice is as it was; mirrored stairs face the other way
  run("mirror selection along z");
  CHECK(countIn(A, B, notAir) == blocks0 && snap(A, B) != orig);
  {
    run("place oak stairs facing south at " + at(60, y1, 60));
    uint32_t south = w.get(60, y1, 60);
    int found = 0;
    for (int z = A.z; z <= B.z; z++)
      for (int x = A.x; x <= B.x; x++) {
        uint32_t s = w.get(x, y1 + 1, z);
        if (s && reg.state(s).l[0].model == stairsModel) found += s == south ? 1 : 100;
      }
    CHECK(found == 1);  // (the same block as stairs placed facing south: folded into its orientations, no mirror kept)
  }
  run("mirror selection along z");
  CHECK(snap(A, B) == orig);
  run("mirror selection along x; mirror selection along x; flip selection up-down; flip selection up-down");
  CHECK(snap(A, B) == orig);
  // a mirrored copy on one side: the original stays
  run("mirror selection to the east");
  CHECK(snap(A, B) == orig && countIn(ivec3(53, y1, 50), ivec3(55, y1 + 1, 52), notAir) == blocks0);
  CHECK(w.get(55, y1, 50) == stone && w.get(53, y1, 52) == ice);
  run("undo");
  CHECK(countIn(ivec3(53, y1, 50), ivec3(55, y1 + 1, 52), notAir) == 0);
  // ---- copy and paste
  run("copy selection");
  CHECK(env.said("Copied 5 blocks"));
  run("paste at " + at(61, y1, 61));  // (the bottom middle of what was copied goes there)
  CHECK(snap(ivec3(60, y1, 60), ivec3(62, y1 + 1, 62)) == orig);
  run("undo");
  run("paste at " + at(61, y1, 61) + " rotated 90");
  CHECK(countIn(ivec3(60, y1, 60), ivec3(62, y1 + 1, 62), notAir) == blocks0 && snap(ivec3(60, y1, 60), ivec3(62, y1 + 1, 62)) != orig);
  run("undo");
  // any other angle, a size, copies: landed as the Select tool stamps a floating copy (Exact: blocks turned exactly)
  {
    const ivec3 lo(55, y1, 55), hi(67, y1 + 8, 67);  // (above the ground)
    // (empty first: the oak stairs placed at 60 for the mirror check are still there, and a copy landed off the grid
    // leaves its air behind, so they would stay through each undo)
    run("delete " + box(lo, hi) + " force");
    CHECK(countIn(lo, hi, notAir) == 0);
    run("paste at " + at(61, y1, 61) + " rotated 30");
    CHECK(!env.failed() && env.said("Pasted") && env.said("turned 30"));
    int turned = 0;
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++)
          if (uint32_t s = w.get(x, y, z))
            for (int i = 0; i < reg.state(s).n; i++) turned += reg.state(s).l[i].xf != 0;
    CHECK(countIn(lo, hi, notAir) >= blocks0 && turned >= blocks0);
    run("undo");
    CHECK(countIn(lo, hi, notAir) == 0);
    // a hair off a quarter turn (stamped Exact) fills the very cells the quarter turn does (cell for cell): the same
    // way round, about the same middle, upright and tilted
    auto filled = [&]() {
      std::vector<uint32_t> v = snap(lo, hi);
      for (uint32_t& s : v) s = s != 0;
      return v;
    };
    for (const char* axis : {"", " around x", " around z"}) {
      run("paste at " + at(61, y1 + 3, 61) + " rotated 90" + axis);  // (tilted: clear of the ground)
      const std::vector<uint32_t> quarter = filled();
      run("undo");
      run("paste at " + at(61, y1 + 3, 61) + " rotated 89.9999" + axis);
      CHECK(!env.failed() && env.said("turned") && filled() == quarter);
      run("undo");
    }
    // sized 2: every block twice as big (a block's pieces fill 8 cells)
    run("paste at " + at(61, y1, 61) + " sized 2");
    CHECK(!env.failed() && countIn(lo, hi, notAir) >= 8 * (blocks0 - 1));
    run("undo");
    CHECK(countIn(lo, hi, notAir) == 0);
    run("paste at " + at(61, y1, 61) + " sized 2 1 1");
    CHECK(env.failed());
    // copies +2 from where it was copied (51) to 61: at 56 and 61, as copied
    run("paste at " + at(61, y1, 51) + " copies 2");
    CHECK(!env.failed() && snap(A + ivec3(5, 0, 0), B + ivec3(5, 0, 0)) == orig && snap(A + ivec3(10, 0, 0), B + ivec3(10, 0, 0)) == orig);
    run("undo");
    CHECK(countIn(A + ivec3(5, 0, 0), B + ivec3(10, 0, 0), notAir) == 0);
    // -2: the step from 51 to 56 twice (56, 61)
    run("paste at " + at(56, y1, 51) + " copies -2");
    CHECK(!env.failed() && snap(A + ivec3(5, 0, 0), B + ivec3(5, 0, 0)) == orig && snap(A + ivec3(10, 0, 0), B + ivec3(10, 0, 0)) == orig);
    run("undo");
    // carved: its cubes cut out of a stone block where it lands; the stone around it stays
    run("fill " + box(ivec3(59, y1, 59), ivec3(63, y1 + 2, 63)) + " with stone");
    const int stone0 = countIn(ivec3(59, y1, 59), ivec3(63, y1 + 2, 63), notAir);
    run("paste at " + at(61, y1, 61) + " carved");
    CHECK(!env.failed() && env.said("Carved"));
    CHECK(w.get(60, y1, 60) == 0 && w.get(61, y1, 60) == 0 && w.get(62, y1, 62) == 0 && w.get(60, y1, 62) == 0);
    CHECK(w.get(59, y1, 59) == stone && w.get(63, y1 + 2, 63) == stone && w.get(62, y1 + 2, 60) == stone);
    run("undo");
    CHECK(countIn(ivec3(59, y1, 59), ivec3(63, y1 + 2, 63), notAir) == stone0);
    run("delete " + box(ivec3(59, y1, 59), ivec3(63, y1 + 2, 63)) + " force");
    // extrude: a stone slab's top pushed up 2 layers (its own blocks), its edges with ice, pulled in, each undone
    run("fill " + box(ivec3(59, y1, 59), ivec3(63, y1, 63)) + " with stone");
    auto isStone = [&](uint32_t s) { return s == stone; };
    run("extrude face at " + at(61, y1, 61) + " facing up by 2");
    CHECK(!env.failed() && env.said("Pushed"));
    CHECK(countIn(ivec3(59, y1 + 1, 59), ivec3(63, y1 + 2, 63), isStone) == 50);
    CHECK(countIn(ivec3(58, y1 + 1, 58), ivec3(64, y1 + 3, 64), notAir) == 50);
    run("undo");
    CHECK(countIn(ivec3(58, y1 + 1, 58), ivec3(64, y1 + 3, 64), notAir) == 0);
    run("extrude face at " + at(61, y1, 61) + " facing up by 1 edges with ice");
    CHECK(!env.failed() && countIn(ivec3(59, y1 + 1, 59), ivec3(63, y1 + 1, 63), [&](uint32_t s) { return s == ice; }) == 16);
    CHECK(w.get(61, y1 + 1, 61) == 0);
    run("undo");
    run("pull face at " + at(61, y1, 61) + " facing up by 1");
    CHECK(!env.failed() && countIn(ivec3(59, y1, 59), ivec3(63, y1, 63), notAir) == 0);
    run("undo");
    CHECK(countIn(ivec3(59, y1, 59), ivec3(63, y1, 63), isStone) == 25);
    run("extrude face at " + at(61, y1, 61) + " facing up by 40");
    CHECK(env.failed());
    run("extrude face at " + at(61, y1 + 5, 61) + " facing up by 1");
    CHECK(env.failed());
    run("delete " + box(ivec3(59, y1, 59), ivec3(63, y1, 63)) + " force");
    // smeared: a copy at every block of the way (stamp's flag, and the smear command)
    run("delete " + box(ivec3(64, y1, 28), ivec3(73, y1 + 6, 32)) + " force");
    run("place stone at " + at(66, y1, 30));
    run("stamp from " + at(66, y1, 30) + " to " + at(66, y1, 30) + " at " + at(71, y1, 30) + " smeared");
    CHECK(!env.failed() && countIn(ivec3(66, y1, 30), ivec3(71, y1, 30), isStone) == 6);
    CHECK(countIn(ivec3(64, y1, 28), ivec3(73, y1 + 6, 32), notAir) == 6);
    run("undo");
    CHECK(countIn(ivec3(64, y1, 28), ivec3(73, y1 + 6, 32), notAir) == 1);
    run("smear from " + at(66, y1, 30) + " to " + at(66, y1, 30) + " at " + at(66, y1 + 4, 30));
    CHECK(!env.failed() && countIn(ivec3(66, y1, 30), ivec3(66, y1 + 4, 30), isStone) == 5);
    run("undo");
    CHECK(countIn(ivec3(64, y1, 28), ivec3(73, y1 + 6, 32), notAir) == 1);
    run("delete " + box(ivec3(66, y1, 30), ivec3(66, y1, 30)) + " force");
  }
  run("cut selection");
  CHECK(countIn(A, B, notAir) == 0);
  run("paste at " + at(51, y1, 51));
  CHECK(snap(A, B) == orig);
  // ---- move: the selection goes with it; undo puts it back
  run("move selection 5 up");
  CHECK(countIn(A, B, notAir) == 0 && snap(A + ivec3(0, 5, 0), B + ivec3(0, 5, 0)) == orig);
  {
    Session& se = host.session(0);
    CHECK(se.a == A + ivec3(0, 5, 0) && se.b == B + ivec3(0, 5, 0));
  }
  run("undo");
  CHECK(snap(A, B) == orig && countIn(A + ivec3(0, 5, 0), B + ivec3(0, 5, 0), notAir) == 0);
  run("select " + box(A, B));
  run("move selection 1 east");  // overlapping itself
  CHECK(snap(A + ivec3(1, 0, 0), B + ivec3(1, 0, 0)) == orig && countIn(A, ivec3(A.x, B.y, B.z), notAir) == 0);
  run("undo; select " + box(A, B));
  // ---- clone and stack
  run("clone selection 4 north 3 times");
  for (int k = 1; k <= 3; k++) CHECK(snap(A - ivec3(0, 0, 4 * k), B - ivec3(0, 0, 4 * k)) == orig);
  CHECK(snap(A, B) == orig);
  run("undo");
  run("stack selection 2 up");
  CHECK(snap(A + ivec3(0, 2, 0), B + ivec3(0, 2, 0)) == orig && snap(A + ivec3(0, 4, 0), B + ivec3(0, 4, 0)) == orig);
  run("undo");
  run("stack selection 1 toward east gap 1");
  CHECK(snap(A + ivec3(4, 0, 0), B + ivec3(4, 0, 0)) == orig && countIn(ivec3(53, y1, 50), ivec3(53, y1 + 1, 52), notAir) == 0);
  run("undo");
  // ---- resize: whole numbers exactly
  run("delete " + box(ivec3(40, y1, 40), ivec3(70, y1 + 12, 70)) + " force");
  run("place stone at " + at(50, y1, 50) + "; place ice at " + at(51, y1, 50));
  run("select " + box(ivec3(50, y1, 50), ivec3(51, y1, 50)));
  run("scale selection 2");
  CHECK(!env.failed());
  CHECK(countIn(ivec3(48, y1, 48), ivec3(54, y1 + 3, 52), [&](uint32_t s) { return s == stone; }) == 8);
  CHECK(countIn(ivec3(48, y1, 48), ivec3(54, y1 + 3, 52), [&](uint32_t s) { return s == ice; }) == 8);
  CHECK(countIn(ivec3(48, y1, 48), ivec3(54, y1 + 3, 52), notAir) == 16);
  {
    Session& se = host.session(0);
    ivec3 sz = se.b - se.a + ivec3(1, 1, 1);
    CHECK(sz == ivec3(4, 2, 2));
  }
  run("undo");
  CHECK(w.get(50, y1, 50) == stone && w.get(51, y1, 50) == ice && countIn(ivec3(48, y1, 48), ivec3(54, y1 + 3, 52), notAir) == 2);
  // a slab twice as big is as tall as a block: the cells it fills are plain blocks
  {
    run("place stone slab at " + at(60, y1, 60));
    run("scale from " + at(60, y1, 60) + " to " + at(60, y1, 60) + " by 2");
    int whole = countIn(ivec3(58, y1, 58), ivec3(62, y1 + 2, 62), [&](uint32_t s) { return s == stone; });
    int any = countIn(ivec3(58, y1, 58), ivec3(62, y1 + 2, 62), notAir);
    CHECK(whole == 4 && any == 4);
    run("undo");
    run("delete " + box(ivec3(60, y1, 60), ivec3(60, y1, 60)));
  }
  // shrinking: what most of the blocks were
  run("fill " + box(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53)) + " with stone");
  run("select " + box(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53)));
  run("resize selection by 50%");
  CHECK(countIn(ivec3(46, y1, 46), ivec3(57, y1 + 5, 57), [&](uint32_t s) { return s == stone; }) == 8);
  CHECK(countIn(ivec3(46, y1, 46), ivec3(57, y1 + 5, 57), notAir) == 8);
  run("undo");
  CHECK(countIn(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53), [&](uint32_t s) { return s == stone; }) == 64);
  {
    Session& se = host.session(0);  // (undo put the selection back too)
    CHECK(se.hasSel() && se.a == ivec3(50, y1, 50) && se.b == ivec3(53, y1 + 3, 53));
  }
  run("resize selection to 6 4 4");  // stretched one way: the nearest block
  CHECK(countIn(ivec3(44, y1, 44), ivec3(60, y1 + 6, 60), notAir) == 96);
  run("undo");
  // ---- any angle: the build becomes a body turned the way a grabbed one turns
  run("rotate selection 30");
  CHECK(!env.failed() && env.bodies.size() == 1 && env.said("one body"));
  CHECK(countIn(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53), notAir) == 0);
  if (env.bodies.size() == 1) CHECK(env.bodies.begin()->second.size() == 64);
  CHECK(std::fabs(env.lastQ.y) > 0.2f && std::fabs(env.lastQ.y) < 0.3f);  // (sin 15 degrees)
  run("undo");
  CHECK(env.bodies.empty() && countIn(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53), [&](uint32_t s) { return s == stone; }) == 64);
  run("redo");
  CHECK(env.bodies.size() == 1 && countIn(ivec3(50, y1, 50), ivec3(53, y1 + 3, 53), notAir) == 0);
  run("undo");
  CHECK(env.bodies.empty());
  // one block alone turns in its own cell (a cube turned 45 degrees reaches into the cells round it)
  run("delete " + box(ivec3(40, y1, 40), ivec3(70, y1 + 12, 70)) + " force");
  run("place stone at " + at(55, y1 + 2, 55));
  run("rotate from " + at(55, y1 + 2, 55) + " to " + at(55, y1 + 2, 55) + " 45");
  CHECK(!env.failed() && env.bodies.empty());
  {
    uint32_t s = w.get(55, y1 + 2, 55);
    CHECK(s && reg.state(s).n >= 1 && reg.state(s).l[0].xf != 0);
    CHECK(w.get(56, y1 + 2, 55) != 0 && w.get(54, y1 + 2, 55) != 0);  // (its corners)
  }
  run("undo");
  CHECK(w.get(55, y1 + 2, 55) == stone && w.get(56, y1 + 2, 55) == 0 && w.get(54, y1 + 2, 55) == 0);
  run("delete " + box(ivec3(55, y1 + 2, 55), ivec3(55, y1 + 2, 55)));
  // ---- shapes: a block where its centre is inside (stepped), or trimmed to the shape exactly (smooth, the default)
  {
    auto ballCount = [](double r, int shell) {
      auto in = [&](int x, int y, int z) { return std::sqrt((double)(x * x + y * y + z * z)) < r + 0.5; };
      int n = 0, R = (int)r + 2;
      for (int y = -R; y <= R; y++)
        for (int z = -R; z <= R; z++)
          for (int x = -R; x <= R; x++) {
            if (!in(x, y, z)) continue;
            if (!shell) { n++; continue; }
            bool edge = !in(x + 1, y, z) || !in(x - 1, y, z) || !in(x, y + 1, z) || !in(x, y - 1, z) || !in(x, y, z + 1) || !in(x, y, z - 1);
            n += edge;
          }
      return n;
    };
    ivec3 c(55, y1 + 6, 55), lo = c - ivec3(5, 5, 5), hi = c + ivec3(5, 5, 5);
    const ivec3 flo(lo.x, y1, lo.z);  // (from the ground up)
    run("sphere of stone radius 3 at " + at(c.x, c.y, c.z) + " stepped");
    CHECK(countIn(lo, hi, [&](uint32_t s) { return s == stone; }) == ballCount(3, 0));
    CHECK(w.get(c.x, c.y, c.z) == stone && w.get(c.x + 3, c.y, c.z) == stone && w.get(c.x + 4, c.y, c.z) == 0);
    run("undo");
    CHECK(countIn(lo, hi, notAir) == 0);
    run("sphere of glass radius 4 at " + at(c.x, c.y, c.z) + " hollow stepped");
    CHECK(countIn(lo, hi, notAir) == ballCount(4, 1) && w.get(c.x, c.y, c.z) == 0);
    run("undo");
    run("cylinder of stone radius 2 height 5 at " + at(c.x, y1, c.z) + " stepped");
    CHECK(countIn(flo, hi, notAir) == 105);
    run("undo");
    run("tube of stone radius 2 height 5 at " + at(c.x, y1, c.z) + " stepped");  // hollow and open: a ring of 12 each layer
    CHECK(countIn(flo, hi, notAir) == 5 * 12);
    run("undo");
    run("box of ice 3 by 2 by 4 at " + at(c.x, y1, c.z));
    CHECK(countIn(flo, hi, [&](uint32_t s) { return s == ice; }) == 24);
    run("undo");
    // smooth: what the blocks hold (each layer's model's share of a cube) is the shape's volume, within 1 % (its
    // round surface is facets inside it), and the blocks it crosses are carved
    const double kPi = 3.14159265358979323846;
    auto modelVol = [](const ModelDef& m) {  // (polygons: the volume they enclose; boxes: the 1/16 cells they fill)
      if (m.polys.empty()) return (double)m.volume;
      double v = 0;
      for (const ModelPoly& p : m.polys)
        for (int i = 1; i + 1 < p.n; i++) {
          const vec3 a = p.v[0], q = p.v[i], r = p.v[i + 1];
          v += (double)a.x * ((double)q.y * r.z - (double)q.z * r.y) + (double)a.y * ((double)q.z * r.x - (double)q.x * r.z) +
               (double)a.z * ((double)q.x * r.y - (double)q.y * r.x);
        }
      return v / 6 / 4096;
    };
    auto volIn = [&](ivec3 a, ivec3 b) {
      double v = 0;
      for (int z = a.z; z <= b.z; z++)
        for (int y = a.y; y <= b.y; y++)
          for (int x = a.x; x <= b.x; x++) {
            const uint32_t s = w.get(x, y, z);
            if (!s) continue;
            const BlockState& bs = reg.state(s);
            for (int i = 0; i < bs.n; i++) v += modelVol(reg.model(bs.l[i].model));
          }
      return v;
    };
    auto near1 = [](double v, double want) { return v <= want * 1.0001 + 1e-6 && v >= want * 0.99; };
    run("sphere of stone radius 3 at " + at(c.x, c.y, c.z));
    CHECK(!env.failed() && env.said("smooth sphere"));
    std::printf("smooth commands: sphere r3: %.2f of %.2f\n", volIn(lo, hi), 4.0 / 3 * kPi * 3.5 * 3.5 * 3.5);
    CHECK(near1(volIn(lo, hi), 4.0 / 3 * kPi * 3.5 * 3.5 * 3.5));
    CHECK(w.get(c.x, c.y, c.z) == stone && w.get(c.x + 3, c.y, c.z) != stone && w.get(c.x + 3, c.y, c.z) != 0);
    run("undo");
    CHECK(countIn(lo, hi, notAir) == 0);
    run("cylinder of stone radius 2 height 5 at " + at(c.x, y1, c.z));
    CHECK(near1(volIn(flo, hi), kPi * 2.5 * 2.5 * 5));
    run("undo");
    run("cone of stone radius 3 height 6 at " + at(c.x, y1, c.z));
    CHECK(near1(volIn(flo, hi), kPi * 3.5 * 3.5 * 6 / 3));
    run("undo");
    run("pyramid of stone radius 2 height 4 at " + at(c.x, y1, c.z));  // (exact: flat faces)
    CHECK(std::fabs(volIn(flo, hi) - 25.0 * 4 / 3) < 0.01);
    run("undo");
    run("prism of stone radius 3 height 2 sides 6 at " + at(c.x, y1, c.z));  // (a hexagon 3.5 to its corners)
    CHECK(std::fabs(volIn(flo, hi) - 1.5 * std::sqrt(3.0) * 3.5 * 3.5 * 2) < 0.01);
    run("undo");
    run("dome of stone radius 3 at " + at(c.x, y1, c.z));  // (half a ball, and half a cell below its middle)
    {
      const double r = 3.5, below = kPi * (r * r * 0.5 - 0.5 * 0.5 * 0.5 / 3);
      CHECK(near1(volIn(flo, hi), 2.0 / 3 * kPi * r * r * r + below));
    }
    run("undo");
    run("sphere of stone radius 3 hollow at " + at(c.x, c.y, c.z));
    CHECK(near1(volIn(lo, hi), 4.0 / 3 * kPi * (3.5 * 3.5 * 3.5 - 2.5 * 2.5 * 2.5)) && w.get(c.x, c.y, c.z) == 0);
    run("undo");
    run("box of stone 3 by 3 by 3 at " + at(c.x, y1, c.z) + " turned 30");  // (turned: trimmed to the box)
    CHECK(std::fabs(volIn(flo, hi) - 27) < 0.01);
    run("undo");
    CHECK(countIn(flo, hi, notAir) == 0);
    // carving: a ball out of a block of stone takes the ball's volume; stepped takes whole blocks; undo puts it back
    run("fill from " + at(c.x - 4, c.y - 4, c.z - 4) + " to " + at(c.x + 4, c.y + 4, c.z + 4) + " with stone");
    run("carve sphere radius 2 at " + at(c.x, c.y, c.z));
    CHECK(!env.failed() && env.said("Carved") && w.get(c.x, c.y, c.z) == 0);
    CHECK(near1(729 - volIn(lo, hi), 4.0 / 3 * kPi * 2.5 * 2.5 * 2.5));
    run("undo");
    CHECK(countIn(lo, hi, [&](uint32_t s) { return s == stone; }) == 729);
    run("carve sphere radius 2 at " + at(c.x, c.y, c.z) + " stepped");
    CHECK(countIn(lo, hi, [&](uint32_t s) { return s == stone; }) == 729 - ballCount(2, 0));
    run("undo");
    // a tunnel into the block, sideways, only through stone
    run("carve tunnel radius 1 height 9 at " + at(c.x, c.y, c.z - 4) + " pointing south only stone");
    CHECK(!env.failed() && w.get(c.x, c.y, c.z) == 0 && w.get(c.x, c.y, c.z + 4) == 0 && w.get(c.x, c.y + 3, c.z) == stone);
    CHECK(near1(729 - volIn(lo, hi), kPi * 1.5 * 1.5 * 9));
    run("undo");
    run("delete " + box(lo, hi) + " force");
    // standing on the face you look at, made of what you hold
    env.heldState = ice;
    CHECK(loadAround(w, vec3(0, 12, 0)));
    run("sphere radius 1 stepped");
    CHECK(env.said("Placed 19 blocks"));  // (where the test player looks: the ground)
    run("undo");
    env.heldState = 0;
    // letters: the font's pixels
    run("write \"I\" with stone at " + at(c.x, y1, c.z));
    int px = 0;
    {
      static const uint8_t I[8] = {0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00};
      for (int r = 0; r < 8; r++) px += __builtin_popcount(I[r]);
    }
    CHECK(countIn(flo - ivec3(10, 0, 10), hi + ivec3(10, 10, 10), notAir) == px);
    run("undo");
    // everything with a preview shows where it goes
    ParseOpts po;
    ScriptP pv = parse(reg, "rotate selection 90; sphere of stone radius 3 at 0 50 0; move selection 3 up", po);
    CHECK(pv->ok());
    Ctx cx;
    cx.player = 0;
    std::vector<PreviewShape> shapes;
    host.preview(*pv, cx, shapes);
    int results = 0;
    for (auto& ps : shapes) results += ps.area == PreviewShape::RESULT;
    CHECK(results == 3);
  }
  // a real-size model keeps its size: a bed is 3 x 1.5 x 6 (2 cells high), placed by a command as by hand
  {
    const ivec3 b(60, y1, 60);
    run("place single_bed at " + at(b.x, b.y, b.z));
    // (the 18 cells of its lower row; above them only the headboard and the pillow reach the upper row: 6 more)
    CHECK(countIn(b - ivec3(1, 0, 2), b + ivec3(1, 0, 3), notAir) == 18);
    CHECK(countIn(b + ivec3(-1, 1, -2), b + ivec3(1, 1, -1), notAir) == 6);
    CHECK(countIn(b - ivec3(3, 0, 4), b + ivec3(3, 3, 5), notAir) == 24);
    run("inspect " + at(b.x, b.y, b.z));
    CHECK(env.said("a piece of a bigger block") || env.said("single bed"));
    run("undo");
    CHECK(countIn(b - ivec3(3, 0, 4), b + ivec3(3, 3, 5), notAir) == 0);
    run("place dining_chair sized 2 at " + at(b.x, b.y, b.z));  // (twice its real size: 3 x 6 x 3)
    CHECK(countIn(b - ivec3(1, 0, 1), b + ivec3(1, 5, 1), notAir) > 20 && countIn(b - ivec3(3, 0, 3), b + ivec3(3, 8, 3), notAir) ==
          countIn(b - ivec3(1, 0, 1), b + ivec3(1, 5, 1), notAir));
    run("undo");
  }
  // a line of cornice is swept, not stepped: turned copies along the slope, the back against the wall beside it
  // (here the way runs with the wall on its right, so it is turned round), in the cells in front of it only
  {
    run("fill " + box(ivec3(40, y1, 66), ivec3(69, y1 + 10, 66)) + " with stone");
    run("line from " + at(40, y1 + 2, 65) + " to " + at(69, y1 + 9, 65) + " with cornice");
    CHECK(env.said("Drew a line"));
    const int row = countIn(ivec3(39, y1, 65), ivec3(70, y1 + 11, 65), notAir);
    CHECK(row >= 50 && row <= 90);  // (32 columns along it, two or three cells high each: 71)
    CHECK(countIn(ivec3(39, y1, 60), ivec3(70, y1 + 11, 64), notAir) == 0);  // (nothing sticks out in front)
    const BlockState& bs = reg.state(w.get(ivec3(55, y1 + 6, 65)));
    CHECK(bs.n >= 1 && bs.l[0].xf && reg.model(bs.l[0].model).profile);
    // (copies overlap: where two meet, the cell holds a piece of each, not only the first)
    int two = 0;
    for (int x = 40; x <= 69; x++)
      for (int y = y1; y <= y1 + 11; y++) two += reg.state(w.get(ivec3(x, y, 65))).n >= 2;
    CHECK(two >= 20);
    run("undo");
    CHECK(countIn(ivec3(39, y1, 60), ivec3(70, y1 + 11, 65), notAir) == 0);
    run("undo");
  }
  // a roof: without a way a gable, its ridge along the longer side, its eaves on top of the area's lowest blocks; at
  // 30 degrees of turned layers, at 45 of wedges
  {
    run("delete " + box(ivec3(38, y1, 38), ivec3(53, y1 + 12, 50)) + " force");  // (what the tests before left there)
    CHECK(countIn(ivec3(39, y1, 39), ivec3(52, y1 + 12, 49), notAir) == 0);
    run("roof " + box(ivec3(40, y1 + 3, 40), ivec3(51, y1 + 3, 48)) + " pitch 30 with stone");
    CHECK(env.said("Built a roof") && env.said("turned layers"));
    // (eaves at y1 + 4, the ridge a flat column at z 44, 4 columns in: 4 tan 29.5 = 2.27 higher)
    CHECK(w.get(ivec3(45, y1 + 6, 44)) != 0 && w.get(ivec3(45, y1 + 7, 44)) == 0);
    CHECK(countIn(ivec3(39, y1 + 7, 39), ivec3(52, y1 + 12, 49), notAir) == 0);  // (nothing over it)
    CHECK(countIn(ivec3(39, y1, 39), ivec3(52, y1 + 2, 49), notAir) == 0);       // (nor under its eaves' row)
    CHECK(countIn(ivec3(39, y1, 39), ivec3(52, y1 + 12, 39), notAir) == 0 && countIn(ivec3(39, y1, 49), ivec3(52, y1 + 12, 49), notAir) == 0);
    int turned = 0;
    for (int x = 40; x <= 51; x++)
      for (int y = y1 + 3; y <= y1 + 7; y++)
        for (int z = 40; z <= 48; z++) {
          const BlockState& bs = reg.state(w.get(ivec3(x, y, z)));
          for (int i = 0; i < bs.n; i++) turned += bs.l[i].xf != 0;
        }
    CHECK(turned > 50);
    run("undo");
    CHECK(countIn(ivec3(39, y1, 39), ivec3(52, y1 + 12, 49), notAir) == 0);
    // (falling south, toward +z: the eave at z 45 low, the high edge at z 40 five up)
    run("roof " + box(ivec3(40, y1 + 3, 40), ivec3(45, y1 + 3, 45)) + " pitch 45 facing south with stone thickness 2");
    CHECK(env.said("in wedges"));
    const int wedge = reg.modelId("wedge");
    CHECK(reg.state(w.get(ivec3(42, y1 + 4, 45))).l[0].model == wedge && reg.state(w.get(ivec3(42, y1 + 9, 40))).l[0].model == wedge);
    CHECK(w.get(ivec3(42, y1 + 8, 40)) == reg.simple(reg.modelFull, reg.textureId("stone")) && w.get(ivec3(42, y1 + 10, 40)) == 0);
    run("undo");
    CHECK(countIn(ivec3(39, y1, 39), ivec3(52, y1 + 12, 49), notAir) == 0);
    // on walls, its eaves' row their top one: a roof's piece joins a wall's cell only where it fits (full ones keep what
    // they have)
    run("fill " + box(ivec3(40, y1, 40), ivec3(51, y1 + 3, 48)) + " with plaster walls");
    const uint32_t plaster = w.get(ivec3(45, y1 + 3, 40));
    CHECK(plaster != 0 && w.get(ivec3(45, y1 + 3, 44)) == 0);
    run("roof " + box(ivec3(40, y1 + 3, 40), ivec3(51, y1 + 3, 48)) + " pitch 30 with stone");
    CHECK(w.get(ivec3(45, y1 + 3, 40)) == plaster && w.get(ivec3(45, y1 + 3, 48)) == plaster && w.get(ivec3(51, y1 + 3, 44)) == plaster);
    CHECK(w.get(ivec3(45, y1 + 4, 40)) != 0 && w.get(ivec3(45, y1 + 6, 44)) != 0);
    run("undo");
    CHECK(w.get(ivec3(45, y1 + 4, 40)) == 0 && w.get(ivec3(45, y1 + 3, 40)) == plaster);
    run("undo");
  }
  run("delete " + box(ivec3(40, y1, 40), ivec3(70, y1 + 12, 70)) + " force");
}

// for each, define, alias, undefine, rules, and saving them with the world (commands.json)
template <class RunFn>
static void testScriptCommands(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  auto Y = [&](int d) { return std::to_string(y1 + d); };
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), glass = reg.simple(reg.modelFull, reg.textureId("glass")),
           ice = reg.simple(reg.modelFull, reg.textureId("ice"));
  // for each: numbers (up, down, in steps), the variable as it was afterwards
  run("let $sum = 0; for each $i from 1 to 10 { $sum += $i }; print sum $sum");
  CHECK(env.said("sum 55"));
  run("let $s = 0; for each $i from 10 to 1 step 3 { $s += $i }; print s $s");  // 10 + 7 + 4 + 1
  CHECK(env.said("s 22"));
  run("let $i = 7; for each $i from 1 to 3 { let $z = $i }; print i $i z $z");
  CHECK(env.said("i 7 z 3"));
  // ...the cells of an area that are stone (from and to belong to the area here), and players
  run("fill from -40 " + Y(0) + " -40 to -38 " + Y(0) + " -40 with stone");
  run("for each $c in stone from -41 " + Y(0) + " -40 to -36 " + Y(0) + " -40 { place glass above $c }");
  int gl = 0;
  for (int x = -41; x <= -36; x++) gl += w.get(x, y1 + 1, -40) == glass;
  CHECK(gl == 3 && w.get(-38, y1 + 1, -40) == glass && w.get(-37, y1 + 1, -40) == 0);
  run("for each $p in everyone { print saw $p }");
  CHECK(env.said("saw"));
  // define: a command of your own with values; it runs like any other (and again, and inside another)
  run("define mytower $h $what { fill from -44 " + Y(0) + " -44 to -44 " + Y(0) + " -44 + $h up with $what }");
  CHECK(env.said("Defined mytower"));
  CHECK(host.defs.count("mytower") == 1);
  run("mytower 4 stone");
  int col = 0;
  for (int y = y1; y <= y1 + 6; y++) col += w.get(-44, y, -44) == stone;
  CHECK(col == 5);
  run("mytower 1 ice");
  CHECK(w.get(-44, y1, -44) == ice && w.get(-44, y1 + 1, -44) == ice && w.get(-44, y1 + 2, -44) == stone);
  run("define two($n) { mytower $n glass; print done $n }");
  run("two 2");
  CHECK(w.get(-44, y1 + 2, -44) == glass && env.said("done 2"));
  {
    ParseOpts po;
    po.isDefinition = host.isDefinition;
    ScriptP sc = parse(reg, "mytower 3 stone", po);
    CHECK(sc->ok() && !sc->stmts.empty() && sc->stmts[0]->def == "mytower");
    bool defColour = false;
    for (auto& sp : sc->spans) defColour |= sp.cat == Cat::Definition && sp.pos == 0;
    CHECK(defColour);
  }
  run("define fill { say no }");
  CHECK(env.failed() && env.said("is a command already"));
  // arithmetic in ( ) in a place: worked out in full (the place it gives is the place it says)
  run("global $g = -55 " + Y(0) + " -50");
  run("place glass at $g + ((5) - 1) east");
  CHECK(w.get(-51, y1, -50) == glass);
  run("place glass at $g + ((12) - 1) east + (1) up + (2) south");
  CHECK(w.get(-44, y1 + 1, -48) == glass);
  run("place glass at $g + (3 - 5) east");
  CHECK(w.get(-57, y1, -50) == glass);
  // static: any command that places blocks takes the word; make static / make loose change blocks already there
  {
    uint32_t sand = reg.simple(reg.modelFull, reg.textureId("sand")), sSand = reg.withFixed(sand, true);
    const std::string A = "-60 " + Y(6) + " -60", B = "-58 " + Y(6) + " -58";
    run("fill from " + A + " to " + B + " with sand static");
    CHECK(!env.failed() && w.get(-60, y1 + 6, -60) == sSand && w.get(-58, y1 + 6, -58) == sSand);
    run("count static from " + A + " to " + B);
    CHECK(env.said("9"));
    run("paint from " + A + " to " + B + " with gravel");
    CHECK(reg.state(w.get(-59, y1 + 6, -59)).fixed && reg.state(w.get(-59, y1 + 6, -59)).ptex[0] == reg.textureId("gravel"));
    run("make loose from " + A + " to " + B);
    CHECK(!env.failed() && env.said("Made 9 blocks loose") && !reg.state(w.get(-59, y1 + 6, -59)).fixed);
    run("undo");
    CHECK(reg.state(w.get(-59, y1 + 6, -59)).fixed);
    run("place sand at -61 " + Y(6) + " -61");
    CHECK(w.get(-61, y1 + 6, -61) == sand);
    run("make static sand from -62 " + Y(6) + " -62 to -61 " + Y(6) + " -61");
    CHECK(w.get(-61, y1 + 6, -61) == sSand);
    run("place stone at -62 " + Y(7) + " -62 anchored");
    CHECK(reg.state(w.get(-62, y1 + 7, -62)).fixed);
    run("inspect -61 " + Y(6) + " -61");
    CHECK(env.said("static"));
    run("sphere of glass radius 2 at -70 " + Y(12) + " -70 static");
    CHECK(!env.failed() && reg.state(w.get(-70, y1 + 12, -70)).fixed);
  }
  // a name with _ or - in it (the same in names), and the do the reference shows
  run("define palais_shell do { place glass at -45 " + Y(0) + " -45 }");
  CHECK(!env.failed() && env.said("Defined palais_shell") && env.said("type /palais_shell"));
  run("palais-shell");
  CHECK(!env.failed() && w.get(-45, y1, -45) == glass);
  run("definitions");
  CHECK(env.said("palais_shell {"));
  run("undefine palais_shell");
  CHECK(env.said("Forgot /palais_shell") && host.defs.empty() == false && !host.isDefinition("palais shell"));
  // a definition used in the same line, or further down a pasted build (it is known from where it is made)
  CHECK(parse(reg, "define zq_post $h { place stone at there }; zq_post 3")->ok());
  CHECK(parse(reg, "define zq_post $h {\n  place stone at there\n}\nzq_post 3\nzq_post 4")->ok());
  CHECK(!parse(reg, "zq_post 3; define zq_post $h { place stone at there }")->ok());
  run("define pal_wall $h { fill from -47 " + Y(0) + " -47 to -47 " + Y(0) + " -47 + $h up with glass }\npal_wall 2");
  CHECK(!env.failed() && w.get(-47, y1 + 2, -47) == glass);
  run("undefine pal_wall");
  // what does not fit is named, with where it is in a long line
  run("define broken $h stone { place stone at there }");
  CHECK(env.failed() && env.said("`stone` does not fit here"));
  run("define broken2 { place stone at there; place stone at there; place stone at there; plac stone at there }");
  CHECK(env.failed() && env.said("column 84, at `plac`"));
  run("broken2");
  CHECK(env.failed());
  run("mytower 1 2 3");
  CHECK(env.failed());
  // alias: its words, and what follows the name
  run("alias gl = place glass at");
  run("gl -46 " + Y(0) + " -46");
  CHECK(w.get(-46, y1, -46) == glass);
  run("alias twice { print one; print two }");
  run("twice");
  CHECK(env.said("one") && env.said("two"));
  run("definitions");
  CHECK(env.said("mytower") && env.said("gl = place glass at"));
  // saved with the world, then forgotten
  {
    Json j = host.stateJson();
    bool ok = false;
    Json back = Json::parse(j.dump(2), &ok);
    CHECK(ok);
    CommandHost h2(env);
    h2.loadState(back);
    CHECK(h2.defs.count("mytower") == 1 && h2.defs.count("gl") == 1 && h2.defs["gl"].alias && h2.defs["mytower"].params.size() == 2);
  }
  run("undefine gl");
  CHECK(host.defs.count("gl") == 0 && env.said("Forgot /gl"));
  run("gl 0 0 0");
  CHECK(env.failed());
  // rules: on and off, said and listed, saved; time passes is the world's clock
  run("rule fire burns off");
  CHECK(!host.rule("fire burns") && env.rulesSet.count("fire burns") && !env.rulesSet["fire burns"]);
  run("rules");
  CHECK(env.said("fire burns: off (changed)"));
  run("rule fire");
  CHECK(env.said("Rule fire burns: off"));
  {
    Json j = host.stateJson();
    CHECK(j["rules"]["fire burns"].boolean(true) == false);
  }
  run("rule fire spreads on");
  CHECK(host.rule("fire burns") && host.rules().empty());
  run("rule command blocks off");
  CHECK(host.blocks.paused);
  run("rule command blocks on");
  CHECK(!host.blocks.paused);
  run("rule time passes off");
  CHECK(!w.timeCycle && !host.rule("time passes"));
  run("rule time passes on");
  CHECK(w.timeCycle);
  run("rule flying pigs off");
  CHECK(env.failed());
  run("global $score = 12");
  CHECK(host.stateJson()["globals"]["score"]["num"].num() == 12);
}

// the land and what grows and is built on it: terrain (hill, crater, flatten, raise, lower, smooth), cover, scatter,
// flood and drain, fire and blasts, loose blocks, hollow, line, reshape, selection, spawn; trees, forests and buildings
// grown by the world generator's own code (on a clean patch of the command test world)
template <class RunFn>
static void testNatureCommands(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  auto Y = [&](int d) { return std::to_string(y1 + d); };
  auto S = [&](const char* tex) { return reg.simple(reg.modelFull, reg.textureId(tex)); };
  uint32_t stone = S("stone"), glass = S("glass"), water = S("water"), snow = S("snow");
  auto top = [&](int x, int z) {
    for (int y = y1 + 40; y > y1 - 30; y--)
      if (isGround(reg, w.get(x, y, z))) return y;
    return -1000;
  };
  auto countIn = [&](ivec3 a, ivec3 b, std::function<bool(uint32_t)> f) {
    int n = 0;
    for (int y = a.y; y <= b.y; y++)
      for (int z = a.z; z <= b.z; z++)
        for (int x = a.x; x <= b.x; x++) n += f(w.get(x, y, z));
    return n;
  };
  auto texNamed = [&](uint32_t s, const char* prefix) {
    if (!s) return false;
    const BlockState& b = reg.state(s);
    for (int i = 0; i < b.n; i++)
      if (reg.tex(b.l[i].texA).name.rfind(prefix, 0) == 0) return true;
    return false;
  };
  // a clean patch of land: dirt under grass, air above
  run("fill from 20 " + Y(-8) + " -62 to 62 " + Y(-2) + " -20 with dirt");
  run("fill from 20 " + Y(-1) + " -62 to 62 " + Y(-1) + " -20 with grass");
  run("fill from 20 " + Y(0) + " -62 to 62 " + Y(62) + " -20 with air");
  CHECK(top(40, -40) == y1 - 1);
  // ---- the ground
  run("hill at 32 " + Y(-1) + " -52 radius 5 height 4");
  CHECK(env.said("Made a hill"));
  CHECK(top(32, -52) == y1 + 3 && top(38, -52) == y1 - 1);
  CHECK(texNamed(w.get(32, y1 + 3, -52), "grass"));  // (it keeps grass on top)
  run("crater at 50 " + Y(-1) + " -52 radius 5 depth 3");
  CHECK(top(50, -52) == y1 - 4);
  run("flatten from 26 " + Y(-10) + " -58 to 38 " + Y(10) + " -46");
  CHECK(top(32, -52) == y1 - 1 && top(30, -50) == y1 - 1);
  run("raise from 40 " + Y(-8) + " -40 to 44 " + Y(10) + " -36 by 2");
  CHECK(top(42, -38) == y1 + 1 && top(45, -38) == y1 - 1);
  run("lower from 40 " + Y(-8) + " -40 to 44 " + Y(10) + " -36 by 3");
  CHECK(top(42, -38) == y1 - 2);
  run("raise from 27 " + Y(-8) + " -32 to 29 " + Y(10) + " -28 by 4");
  CHECK(top(28, -30) == y1 + 3);
  int slopesBefore = countIn(ivec3(22, y1 - 4, -36), ivec3(34, y1 + 6, -24), [&](uint32_t s) { return s && !isGround(reg, s) && reg.state(s).n && (reg.state(s).flags & SF_COLLIDE); });
  run("smooth from 22 " + Y(-8) + " -36 to 34 " + Y(10) + " -24");
  CHECK(env.said("Smoothed"));
  CHECK(top(28, -30) < y1 + 3 && top(28, -30) >= y1 - 1);
  int slopes = countIn(ivec3(22, y1 - 4, -36), ivec3(34, y1 + 6, -24), [&](uint32_t s) { return s && !isGround(reg, s) && reg.state(s).n && (reg.state(s).flags & SF_COLLIDE); });
  CHECK(slopes > slopesBefore);
  // ---- what lies on it
  run("cover from 46 " + Y(-4) + " -30 to 50 " + Y(4) + " -26 with snow");
  CHECK(countIn(ivec3(46, y1, -30), ivec3(50, y1, -26), [&](uint32_t s) { return s == snow; }) == 25);
  run("scatter glass on grass in from 52 " + Y(-4) + " -30 to 56 " + Y(4) + " -26 chance 100%");
  CHECK(countIn(ivec3(52, y1, -30), ivec3(56, y1, -26), [&](uint32_t s) { return s == glass; }) == 25);
  // ---- water: a pit filled, then drained
  run("fill from 50 " + Y(-3) + " -40 to 54 " + Y(-1) + " -36 with air");
  run("flood at 52 " + Y(-1) + " -38");
  CHECK(env.said("Flooded"));
  CHECK(countIn(ivec3(50, y1 - 3, -40), ivec3(54, y1 - 1, -36), [&](uint32_t s) { return s == water; }) == 75);
  CHECK(w.get(52, y1, -38) == 0);
  run("flood at 40 " + Y(0) + " -24");  // (open ground: the water would run away)
  CHECK(env.failed());
  run("drain from 48 " + Y(-5) + " -42 to 56 " + Y(2) + " -34");
  CHECK(countIn(ivec3(50, y1 - 3, -40), ivec3(54, y1 - 1, -36), [&](uint32_t s) { return s == water; }) == 0);
  // ---- fire and blasts, loose blocks
  run("ignite at 24 " + Y(-1) + " -24");
  CHECK(texNamed(w.get(24, y1, -24), "fire"));
  run("extinguish from 22 " + Y(-2) + " -26 to 26 " + Y(2) + " -22");
  CHECK(w.get(24, y1, -24) == 0);
  env.ignited.clear();
  run("explode at 36 " + Y(6) + " -24 power 4");
  CHECK(env.ignited.size() == 4 && env.said("Blast at"));
  run("place stone at 36 " + Y(20) + " -60");
  env.thrown.clear();
  run("drop from 36 " + Y(20) + " -60 to 36 " + Y(20) + " -60");
  CHECK(env.thrown.size() == 1 && w.get(36, y1 + 20, -60) == 0);
  // ---- the shape of what is built
  run("fill from 40 " + Y(30) + " -30 to 44 " + Y(34) + " -26 with stone");
  run("hollow from 40 " + Y(30) + " -30 to 44 " + Y(34) + " -26");
  CHECK(countIn(ivec3(40, y1 + 30, -30), ivec3(44, y1 + 34, -26), [&](uint32_t s) { return s == stone; }) == 98);
  CHECK(w.get(42, y1 + 32, -28) == 0);
  run("reshape stone from 40 " + Y(30) + " -30 to 44 " + Y(34) + " -26 into slab");
  CHECK(countIn(ivec3(40, y1 + 30, -30), ivec3(44, y1 + 34, -26), [&](uint32_t s) { return s && reg.state(s).l[0].model == reg.modelId("slab"); }) == 98);
  run("undo");
  run("line from 24 " + Y(40) + " -24 to 34 " + Y(40) + " -24 with glass");
  CHECK(countIn(ivec3(24, y1 + 40, -24), ivec3(34, y1 + 40, -24), [&](uint32_t s) { return s == glass; }) == 11);
  // ---- the selection, the biome, where players start
  run("select from 30 " + Y(0) + " -40 to 32 " + Y(2) + " -38");
  run("expand selection by 2");
  CHECK(host.session(0).a == ivec3(28, y1 - 2, -42) || host.session(0).b == ivec3(28, y1 - 2, -42));
  run("contract selection by 2");
  run("biome at 0 " + Y(0) + " 0");
  CHECK(env.said("Biome at"));
  run("spawnpoint at 40 " + Y(0) + " -40");
  CHECK(std::fabs(env.spawnSet.x - 40.5f) < 0.01f && std::fabs(env.spawnSet.y - (float)y1) < 0.01f);
  // ---- trees: the world generator's own, standing on the ground; the same seed grows the same tree
  auto wood = [&](uint32_t s) { return texNamed(s, "bark"); };
  auto leaves = [&](uint32_t s) { return texNamed(s, "leaves"); };
  ivec3 tlo(24, y1 - 12, -60), thi(56, y1 + 60, -28);
  run("grow oak at 40 " + Y(-1) + " -44 seed 7");
  CHECK(env.said("Grew an oak at 40 " + Y(0) + " -44"));
  int w1 = countIn(tlo, thi, wood), l1 = countIn(tlo, thi, leaves);
  CHECK(w1 > 10 && l1 > 20);
  CHECK(wood(w.get(40, y1, -44)));  // (its trunk rises from the ground)
  std::vector<uint32_t> snap;
  for (int y = tlo.y; y <= thi.y; y++)
    for (int z = tlo.z; z <= thi.z; z++)
      for (int x = tlo.x; x <= thi.x; x++) snap.push_back(w.get(x, y, z));
  run("undo");
  CHECK(countIn(tlo, thi, wood) == 0);
  run("grow oak at 40 " + Y(-1) + " -44 seed 7");
  size_t k = 0, diff = 0;
  for (int y = tlo.y; y <= thi.y; y++)
    for (int z = tlo.z; z <= thi.z; z++)
      for (int x = tlo.x; x <= thi.x; x++) diff += snap[k++] != w.get(x, y, z);
  CHECK(diff == 0);
  run("undo");
  run("grow pine at 40 " + Y(5) + " -44 seed 3");  // (in the air above: it stands on the ground under it)
  CHECK(wood(w.get(40, y1, -44)) && env.said("Grew a pine"));
  run("undo");
  run("grow cactus at 40 " + Y(-1) + " -44");
  CHECK(env.said("Grew a cactus"));
  run("undo");
  // ---- a forest: only on soil, spaced apart
  run("forest from 22 " + Y(-1) + " -62 to 60 " + Y(0) + " -22 pine birch density 100% seed 5");
  CHECK(env.said("Grew a forest of"));
  int trunks = 0;
  for (int z = -62; z <= -22; z++)
    for (int x = 22; x <= 60; x++) trunks += wood(w.get(x, y1, z)) && !wood(w.get(x - 1, y1, z)) && !wood(w.get(x, y1, z - 1));
  CHECK(trunks >= 8);
  CHECK(countIn(ivec3(52, y1, -30), ivec3(56, y1, -26), [&](uint32_t s) { return s == glass; }) == 25);  // (nothing grew on glass)
  run("undo");
  CHECK(countIn(ivec3(22, y1, -62), ivec3(60, y1, -22), wood) == 0);
  // ---- buildings: the world's houses, towers and wells where asked, doors facing the way asked
  int64_t before = env.editedCells;
  std::vector<uint32_t> was;
  ivec3 hlo(26, y1 - 20, -58), hhi(54, y1 + 40, -30);
  for (int y = hlo.y; y <= hhi.y; y++)
    for (int z = hlo.z; z <= hhi.z; z++)
      for (int x = hlo.x; x <= hhi.x; x++) was.push_back(w.get(x, y, z));
  auto same = [&] {
    size_t i = 0, d = 0;
    for (int y = hlo.y; y <= hhi.y; y++)
      for (int z = hlo.z; z <= hhi.z; z++)
        for (int x = hlo.x; x <= hhi.x; x++) d += was[i++] != w.get(x, y, z);
    return d;
  };
  run("build house at 40 " + Y(-1) + " -44 facing north seed 3");
  CHECK(env.said("Built a") && env.said("house") && env.said("its door facing north"));
  CHECK(env.editedCells - before > 300);
  CHECK(same() > 300);
  run("undo");
  CHECK(same() == 0);
  run("build tower at 40 " + Y(-1) + " -44 stories 3 nordic");
  CHECK(env.said("Built a nordic tower of 3 stories"));
  run("undo");
  run("build well at 40 " + Y(-1) + " -44");
  CHECK(env.said("Built a") && env.said("well"));
  CHECK(countIn(ivec3(36, y1 - 20, -48), ivec3(44, y1 - 1, -40), [&](uint32_t s) { return s == water; }) > 0);
  run("undo");
  run("build house at 40 " + Y(-1) + " -44 size 4");
  CHECK(env.failed());
}

// commands mods add (game.command): found, coloured and run like the built-in ones, with their values worked out;
// game.run, game.on("command") stopping a line, and a reload taking them away
template <class RunFn, class PumpFn>
static void testModCommands(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, PumpFn& pump,
                            int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  std::string err;
  bool ok = c.mods.lua.run(R"(
    game.command{ name = "greet|hello", help = "says hello", object = "players",
      phrases = { {"with", "text", "what to say"}, {"at", "pos", "where a lamp goes"}, {"times", "number"} },
      flags = {"loud|shout"}, examples = {"greet me with hi", "greet everyone loud"},
      run = function(ctx, args)
        local who = args.object and table.concat(args.object, ",") or "nobody"
        local s = (args.with or "hello") .. " " .. who .. " from " .. (ctx.player or "?")
        if args.flags.loud then s = string.upper(s) end
        if args.times then s = s .. " x" .. args.times end
        if args.at then game.run("place glass at " .. args.at[1] .. " " .. args.at[2] .. " " .. args.at[3]) end
        return s
      end }
    game.command{ name = "nope", run = function() return false, "not today" end }
    game.on("command", function(who, line) if line:find("forbidden") then return false end end)
  )", "test_commands", err);
  if (!err.empty()) std::printf("lua: %s\n", err.c_str());
  CHECK(ok && command("greet") && command("hello") == command("greet"));
  auto prevRun = g_modHooks.runCommand;
  g_modHooks.runCommand = [&](const std::string& line) { host.run(line, 0); };
  host.allowLine = [&](const Ctx&, const std::string& line) { return c.mods.lua.command("Tester", line); };
  run("greet me with \"hi\" loud times 3");  // (text runs to the end of the line unless it is in quotes)
  CHECK(env.said("HI TESTER FROM TESTER x3"));
  run("hello everyone at 10 " + std::to_string(y1 + 30) + " 10");
  CHECK(env.said("hello Tester from Tester"));
  CHECK(w.get(10, y1 + 30, 10) == reg.simple(reg.modelFull, reg.textureId("glass")));
  run("nope");
  CHECK(env.failed() && env.said("not today"));
  run("say forbidden words");
  CHECK(!env.said("forbidden"));
  {
    ScriptP sc = parse(reg, "/greet me with \"yo\" shout");
    CHECK(sc->ok() && sc->stmts.size() == 1 && sc->stmts[0]->cmd == command("greet"));
    bool verb = false;
    for (auto& sp : sc->spans) verb |= sp.cat == Cat::Verb && sp.pos == 1;
    CHECK(verb);
  }
  // game.run gives back a job: whether the line could be read (the mistake and its column), then once it has finished
  // what it changed (on_done); a mod's lines with the same undo name come off with one undo; game.after; world_ready
  {
    auto prevJob = g_modHooks.runJob;
    g_modHooks.runJob = [&](const std::string& line, const ModHooks::JobOpts& opts, ModHooks::JobDone done) {
      ModHooks::Job j;
      Ctx cx;
      cx.player = 0;
      cx.session = 0;
      cx.said = std::make_shared<std::vector<std::string>>();
      cx.quiet = opts.quiet;
      auto r = host.run(line, cx, true, opts.undoGroup, [done](const Task& t) {
        done(t.error.empty(), t.changed, t.error, t.ctx.said ? *t.ctx.said : std::vector<std::string>());
      });
      j.ok = r.ok;
      j.error = r.error;
      j.task = r.task;
      j.column = r.pos >= 0 ? r.pos + 1 : 0;
      return j;
    };
    auto lua = [&](const std::string& code) {
      std::string e;
      bool fine = c.mods.lua.run(code, "test_jobs", e);
      if (!fine) std::printf("lua: %s\n", e.c_str());
      return fine;
    };
    const std::string Y0 = std::to_string(y1 + 20), Y2 = std::to_string(y1 + 22), Y3 = std::to_string(y1 + 23);
    const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")),
                   glass = reg.simple(reg.modelFull, reg.textureId("glass"));
    CHECK(lua("J = {}\n"
              "J.bad = game.run('fill from 0 0 0 to 1 1 1 with notablockatall')\n"
              "J.good = game.run('fill from 12 " + Y0 + " 12 to 14 " + Y2 + " 14 with stone', {undo = 'tower',\n"
              "  on_done = function(j) J.doneBlocks = j.blocks; J.doneOk = j.ok end})\n"
              "J.top = game.run('place glass at 13 " + Y3 + " 13', {undo = 'tower'})\n"
              "J.broken = game.run('fill from 20 " + Y0 + " 20 to 21 " + Y0 + " 21 with stone', function(j) J.brokenDone = true end)\n"
              "game.after(0.5, function() J.later = true end)\n"
              "game.on('world_ready', function() J.ready = true end)\n"));
    CHECK(lua("assert(J.bad.ok == false and J.bad.done and J.bad.blocks == 0, 'bad')\n"
              "assert(type(J.bad.error) == 'string' and J.bad.column and J.bad.column > 1, 'column')\n"
              "assert(J.good.ok and not J.good.done and J.good.task, 'good')"));
    host.finishAll(120, pump);
    c.mods.lua.tick(0.1f);
    CHECK(w.get(13, y1 + 20, 13) == stone && w.get(13, y1 + 23, 13) == glass);
    CHECK(lua("assert(J.good.done and J.good.blocks == 27 and J.doneBlocks == 27 and J.doneOk, 'done')\n"
              "assert(J.top.done and J.top.blocks == 1 and J.brokenDone, 'top')\n"
              "assert(not J.later, 'too soon')"));
    // what its commands said comes back with the job (quiet: only there, not in the chat)
    const size_t outBefore = env.out.size();
    CHECK(lua("J.q = game.run('count stone in from 12 " + Y0 + " 12 to 14 " + Y2 + " 14; calc 6 * 7', {quiet = true})"));
    host.finishAll(120, pump);
    c.mods.lua.tick(0.01f);
    CHECK(lua("local said = table.concat(J.q.output or {}, '|')\n"
              "assert(J.q.done and said:find('27') and said:find('42'), 'what it said: ' .. said)"));
    CHECK(env.out.size() == outBefore);
    c.mods.lua.tick(0.5f);
    c.mods.lua.worldReady();
    CHECK(lua("assert(J.later and J.ready, 'later')\n"
              "game.after(1, function() J.otherWorld = true end)"));
    c.mods.lua.worldClosed();  // (a timer goes with its world)
    c.mods.lua.tick(2.0f);
    CHECK(lua("assert(not J.otherWorld, 'timer outlived its world')"));
    // one undo takes the tower back (both lines), the other line being an undo of its own
    run("undo");
    CHECK(w.get(20, y1 + 20, 20) == 0 && w.get(13, y1 + 20, 13) == stone && w.get(13, y1 + 23, 13) == glass);
    run("undo");
    CHECK(w.get(13, y1 + 20, 13) == 0 && w.get(13, y1 + 23, 13) == 0 && w.get(12, y1 + 22, 14) == 0);
    // a line of two commands undoes as one
    run("fill from 12 " + Y0 + " 12 to 12 " + Y0 + " 12 with stone; place glass at 14 " + Y0 + " 14");
    CHECK(w.get(12, y1 + 20, 12) == stone && w.get(14, y1 + 20, 14) == glass);
    run("undo");
    CHECK(w.get(12, y1 + 20, 12) == 0 && w.get(14, y1 + 20, 14) == 0);
    // game.shape and game.carve: a table made into the command's line, run as game.run runs it (one undo name)
    {
      const std::string P = "{40, " + std::to_string(y1 + 25) + ", 40}";
      CHECK(lua("J.sh = game.shape{'sphere', block = 'stone', radius = 2, at = " + P + ", undo = 'cave'}\n"
                "assert(J.sh.ok and J.sh.line == 'sphere of stone radius 2 at 40 " + std::to_string(y1 + 25) +
                " 40', 'shape line: ' .. tostring(J.sh.line) .. ' ' .. tostring(J.sh.error))"));
      host.finishAll(120, pump);
      c.mods.lua.tick(0.01f);
      CHECK(w.get(40, y1 + 25, 40) == stone && w.get(42, y1 + 25, 40) != 0 && w.get(43, y1 + 25, 40) == 0);
      CHECK(lua("J.cw = game.carve{with = 'stone', at = " + P + ", undo = 'cave'}\n"
                "assert(J.cw.ok, 'carve with: ' .. tostring(J.cw.error))"));
      host.finishAll(120, pump);
      c.mods.lua.tick(0.01f);
      CHECK(w.get(40, y1 + 25, 40) == 0 && w.get(41, y1 + 25, 40) == stone);
      CHECK(lua("J.cs = game.carve{'sphere', radius = 1, at = " + P + ", stepped = true, undo = 'cave'}\n"
                "assert(J.cs.ok and J.cs.line:find('^carve sphere radius 1 at') and J.cs.line:find('stepped$'), 'carve line')"));
      host.finishAll(120, pump);
      c.mods.lua.tick(0.01f);
      CHECK(lua("assert(J.sh.done and J.sh.blocks > 19, 'shape blocks')\n"
                "assert(J.cw.done and J.cw.blocks == 1, 'carve with blocks ' .. tostring(J.cw.blocks))\n"
                "assert(J.cs.done and J.cs.blocks == 18, 'carve blocks ' .. tostring(J.cs.blocks))"));
      // (the 19 cells within 1.5 gone; the edge cells beyond, trimmed to the ball, stay)
      CHECK(w.get(41, y1 + 25, 40) == 0 && w.get(41, y1 + 26, 40) == 0 && w.get(42, y1 + 25, 40) != 0 &&
            w.get(41, y1 + 26, 41) != 0);
      CHECK(lua("assert(not pcall(game.shape, {block = 'stone'}), 'no shape')"));
      run("undo");  // (all three: one undo name)
      CHECK(w.get(40, y1 + 25, 40) == 0 && w.get(42, y1 + 25, 40) == 0 && w.get(40, y1 + 27, 40) == 0);
      // game.stamp: a box's blocks land elsewhere as the stamp command lands them (here a quarter turn, cell for cell;
      // then sized 2: each block 2 voxels, 8 cells)
      const std::string Y = std::to_string(y1 + 25);
      run("place stone at 40 " + Y + " 40; place glass at 41 " + Y + " 40");
      CHECK(lua("J.st = game.stamp{from = {40, " + Y + ", 40}, to = {41, " + Y + ", 40}, at = {50, " + Y + ", 40}, turned = 90, undo = 'st'}\n"
                "assert(J.st.ok and J.st.line == 'stamp from 40 " + Y + " 40 to 41 " + Y + " 40 at 50 " + Y +
                " 40 turned 90', 'stamp line: ' .. tostring(J.st.line) .. ' ' .. tostring(J.st.error))"));
      host.finishAll(120, pump);
      c.mods.lua.tick(0.01f);
      // (its bottom middle, 40, goes to 50; turned clockwise from above, the glass east of it ends up south of it;
      // each block turned with it, as a grid paste turns them: a stone cube turned a quarter, not the plain one)
      auto cube = [&](uint32_t s, const char* tex) {
        return s && reg.state(s).n == 1 && reg.state(s).l[0].model == reg.modelFull && reg.state(s).l[0].texA == reg.textureId(tex);
      };
      CHECK(cube(w.get(50, y1 + 25, 40), "stone") && cube(w.get(50, y1 + 25, 41), "glass") && w.get(51, y1 + 25, 40) == 0);
      CHECK(w.get(40, y1 + 25, 40) == stone && w.get(41, y1 + 25, 40) == glass);  // (the original stays)
      CHECK(lua("J.s2 = game.stamp{from = {40, " + Y + ", 40}, to = {41, " + Y + ", 40}, at = {60, " + Y + ", 40}, sized = 2, undo = 'st'}\n"
                "assert(J.s2.ok, 'stamp sized: ' .. tostring(J.s2.error))"));
      host.finishAll(120, pump);
      c.mods.lua.tick(0.01f);
      {
        int n = 0;
        for (int y = y1 + 25; y <= y1 + 27; y++)
          for (int z = 38; z <= 42; z++)
            for (int x = 57; x <= 63; x++) n += w.get(x, y, z) != 0;
        CHECK(n == 16);
      }
      CHECK(lua("assert(not pcall(game.stamp, {at = {0, 0, 0}}), 'nothing to stamp')"));
      run("undo");  // (both stamps: one undo name)
      CHECK(w.get(50, y1 + 25, 40) == 0 && w.get(50, y1 + 25, 41) == 0 && w.get(60, y1 + 25, 40) == 0 && w.get(61, y1 + 26, 41) == 0);
      run("delete from 40 " + Y + " 40 to 41 " + Y + " 40 force");
    }
    g_modHooks.runJob = prevJob;
  }
  // a reload of the mods takes them away (lines parsed before keep working until then)
  retireModCommands();
  CHECK(!command("greet") && !command("nope"));
  CHECK(!parse(reg, "greet me")->ok());
  host.allowLine = nullptr;
  g_modHooks.runCommand = prevRun;
}

// Colours in commands, each checked on the block it makes: hex and names, before the texture or after it, modes and
// amounts, each texture of a mix its own; texture names first ("red sand"); filters by colour; paint with a colour
// alone; inspect's words make the same block again; a # where no colour can go is a comment, as it was before
// colours; and the same from Lua (game.state, game.layers, game.colours).
template <class RunFn>
static void testColourCommands(Content& c, World& w, TestCmdEnv& env, RunFn& run, int gy) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  const std::string Y0 = std::to_string(y1);
  auto at = [&](int x, int z) { return std::to_string(x) + " " + Y0 + " " + std::to_string(z); };
  auto L0 = [&](int x, int z) {
    const uint32_t s = w.get(x, y1, z);
    return s ? reg.state(s).l[0] : Layer();
  };
  auto paintOf = [&](uint16_t id) { return id ? reg.paint(id) : Paint(); };
  auto rgbOf = [&](const char* name) {
    const int i = reg.colourNamed(name);
    return i >= 0 ? reg.colourNames()[(size_t)i].rgb : 0xFFFFFFFFu;
  };
  const int marble = reg.textureId("marble"), moss = reg.textureId("moss"), stoneT = reg.textureId("stone");
  CHECK(rgbOf("vermilion") == 0xd6402a && rgbOf("light blue") == 0x9cc4e8 && rgbOf("Egyptian  Blue") == 0x1f4fa0 &&
        rgbOf("gray") == rgbOf("grey") && rgbOf("no such colour") == 0xFFFFFFFFu);
  run("fill from " + at(0, 22) + " to 16 " + std::to_string(y1 + 3) + " 30 with air");
  // after its texture, before it, straight after it in hex, by name
  run("place marble coloured #c03020 at " + at(0, 24));
  {
    const Layer l = L0(0, 24);
    const Paint p = paintOf(l.paintA);
    CHECK(l.texA == marble && l.paintA && l.paintB == l.paintA && p.rgb() == 0xc03020 && p.mode == PAINT_PAINT && p.amount == 255);
  }
  run("place #c03020 marble at " + at(1, 24) + "; place marble #C03020 at " + at(2, 24) + "; place marble colored #c03020 at " + at(3, 24));
  CHECK(w.get(0, y1, 24) && w.get(1, y1, 24) == w.get(0, y1, 24) && w.get(2, y1, 24) == w.get(0, y1, 24) &&
        w.get(3, y1, 24) == w.get(0, y1, 24));
  run("place marble #c32 at " + at(3, 24));  // (#rgb)
  CHECK(paintOf(L0(3, 24).paintA).rgb() == 0xcc3322);
  run("place vermilion oak planks at " + at(4, 24));
  CHECK(L0(4, 24).texA == reg.textureId("planks_oak") && paintOf(L0(4, 24).paintA).rgb() == 0xd6402a);
  // texture names come first: red sand is the red sand texture; "colour sand" is a colour
  run("place red sand at " + at(5, 24));
  CHECK(L0(5, 24).texA == reg.textureId("red_sand") && L0(5, 24).paintA == 0);
  run("place colour sand stone at " + at(6, 24));
  CHECK(L0(6, 24).texA == stoneT && paintOf(L0(6, 24).paintA).rgb() == rgbOf("sand"));
  run("place colour red sand at " + at(12, 24) + "; place red sand coloured red at " + at(13, 24));  // (sand in red; red sand in red)
  CHECK(L0(12, 24).texA == reg.textureId("sand") && paintOf(L0(12, 24).paintA).rgb() == rgbOf("red"));
  CHECK(L0(13, 24).texA == reg.textureId("red_sand") && paintOf(L0(13, 24).paintA).rgb() == rgbOf("red"));
  // a mode and an amount
  run("place marble coloured ochre multiply 60% at " + at(7, 24));
  {
    const Paint p = paintOf(L0(7, 24).paintA);
    CHECK(p.rgb() == rgbOf("ochre") && p.mode == PAINT_MULTIPLY && p.amount == 153);
  }
  run("place marble painted light blue soft light at " + at(8, 24));
  CHECK(paintOf(L0(8, 24).paintA).mode == PAINT_SOFT_LIGHT && paintOf(L0(8, 24).paintA).rgb() == 0x9cc4e8);
  run("place stone and moss veins, moss coloured olive at " + at(9, 24));
  {
    const Layer l = L0(9, 24);
    CHECK(l.texA == stoneT && l.texB == moss && l.mix == MIX_VEINS && l.paintA == 0 && paintOf(l.paintB).rgb() == rgbOf("olive"));
  }
  run("place stone and blue moss at " + at(10, 24));
  {
    const Layer l = L0(10, 24);
    CHECK(l.texB == moss && l.paintA == 0 && paintOf(l.paintB).rgb() == rgbOf("blue"));
  }
  run("place stone coloured red and moss coloured #445566 screen at " + at(11, 24));
  {
    const Layer l = L0(11, 24);
    CHECK(paintOf(l.paintA).rgb() == rgbOf("red") && paintOf(l.paintB).rgb() == 0x445566 && paintOf(l.paintB).mode == PAINT_SCREEN);
  }
  // filters: by colour and texture, by colour alone, coloured and uncoloured
  run("place red marble at " + at(0, 26) + "; place blue marble at " + at(1, 26) + "; place marble at " + at(2, 26) +
      "; place red stone at " + at(3, 26));
  const std::string row = "from " + at(0, 26) + " to " + at(3, 26);
  run("replace red marble with green marble in " + row);
  CHECK(paintOf(L0(0, 26).paintA).rgb() == rgbOf("green") && paintOf(L0(1, 26).paintA).rgb() == rgbOf("blue") &&
        L0(2, 26).paintA == 0 && paintOf(L0(3, 26).paintA).rgb() == rgbOf("red") && L0(3, 26).texA == stoneT);
  auto counted = [&](const std::string& s) {  // (what count says starts with how many)
    for (auto& o : env.out)
      if (o.second.rfind(s, 0) == 0) return true;
    return false;
  };
  run("count coloured marble in " + row);
  CHECK(counted("2 blocks "));
  run("count uncoloured marble in " + row);
  CHECK(counted("1 block "));
  run("count red in " + row);
  CHECK(counted("1 block "));
  run("delete uncoloured marble in " + row);
  CHECK(w.get(2, y1, 26) == 0 && w.get(1, y1, 26) != 0);
  // paint with a colour alone: each block keeps its textures; with no colour; with a texture in a colour
  run("paint " + row + " with ochre");
  CHECK(env.said("Coloured"));
  CHECK(L0(0, 26).texA == marble && L0(3, 26).texA == stoneT && paintOf(L0(0, 26).paintA).rgb() == rgbOf("ochre") &&
        L0(3, 26).paintA == L0(0, 26).paintA && L0(3, 26).paintB == L0(3, 26).paintA && w.get(2, y1, 26) == 0);
  run("paint from " + at(0, 26) + " to " + at(1, 26) + " with no colour");
  CHECK(L0(0, 26).texA == marble && L0(0, 26).paintA == 0 && L0(1, 26).paintA == 0 && L0(3, 26).paintA != 0);
  run("paint from " + at(3, 26) + " to " + at(3, 26) + " with marble coloured #123456");
  CHECK(L0(3, 26).texA == marble && paintOf(L0(3, 26).paintA).rgb() == 0x123456);
  // inspect: the colour by name where one is exactly it, in hex otherwise; its words make the same block again
  run("place marble coloured #123457 overlay 40% at " + at(0, 28) + "; place glass coloured blue at " + at(1, 28) +
      "; place vermilion oak stairs facing north at " + at(2, 28) + "; place stone coloured red 25% and moss coloured olive veins 30% at " + at(3, 28) +
      "; place stone and moss coloured #102030 darken spots at " + at(4, 28));
  for (int x = 0; x <= 4; x++) {
    CHECK(w.get(x, y1, 28) != 0);
    run("inspect " + at(x, 28));
    std::string line;
    for (auto& o : env.out)
      if (o.second.rfind("To make it: /", 0) == 0) line = o.second.substr(13);
    const size_t atp = line.rfind(" at ");
    CHECK(!line.empty() && atp != std::string::npos);
    if (x == 0) CHECK(line.find("coloured #123457 overlay 40%") != std::string::npos);
    if (x == 1) CHECK(line.find("glass coloured blue") != std::string::npos);
    if (atp == std::string::npos) continue;
    run(line.substr(0, atp) + " at " + at(x, 30));
    CHECK(w.get(x, y1, 30) == w.get(x, y1, 28));
    if (w.get(x, y1, 30) != w.get(x, y1, 28)) std::printf("  inspect gave: %s\n", line.c_str());
  }
  // a # where no colour can go starts a comment, as before colours: at the start of a line, after a whole command
  {
    ScriptP a = parse(reg, "place stone at " + at(6, 26) + " # a note");
    ScriptP b = parse(reg, "place stone at " + at(6, 26) + " #add more later; place dirt at " + at(7, 26));
    ScriptP d = parse(reg, "#bad idea\nplace stone at " + at(6, 26));
    ScriptP e = parse(reg, "place marble #c03020 at " + at(6, 26) + " #fed up");
    CHECK(a->ok() && a->stmts.size() == 1 && b->ok() && b->stmts.size() == 1 && d->ok() && d->stmts.size() == 1 && e->ok() &&
          e->stmts.size() == 1);
    int comments = 0;
    for (auto& sp : b->spans) comments += sp.cat == Cat::Comment && b->src.compare((size_t)sp.pos, 4, "#add") == 0;
    CHECK(comments == 1);
    run("place stone at " + at(6, 26) + " #add more later; place dirt at " + at(7, 26));
    CHECK(L0(6, 26).texA == stoneT && L0(6, 26).paintA == 0 && w.get(7, y1, 26) == 0);
    run("place marble #c03020 at " + at(8, 26) + " #fed up");
    CHECK(paintOf(L0(8, 26).paintA).rgb() == 0xc03020);
    // and a colour that cannot be read still says what is wrong
    ScriptP f = parse(reg, "place marble coloured at " + at(6, 26));
    CHECK(!f->ok());
  }
  // the same from Lua
  {
    std::string e;
    const bool fine = c.mods.lua.run(
        "S1 = game.state{tex = 'marble', colour = '#c03020', colour_mode = 'multiply', colour_amount = 0.6}\n"
        "S2 = game.state{tex = 'stone', tex_b = 'moss', mix = 'veins', color = 'olive', color_b = 0x2c55b0}\n"
        "local L1 = game.layers(S1)[1]\n"
        "assert(L1.colour == '#c03020' and L1.colour_mode == 'multiply' and math.abs(L1.colour_amount - 153/255) < 1e-6, 'colour back')\n"
        "assert(game.state(L1) == S1, 'state again')\n"
        "local L2 = game.layers(S2)[1]\n"
        "assert(L2.colour == '#7a7a2e' and L2.colour_b == '#2c55b0' and L2.colour_b_mode == 'paint', 'mix colours')\n"
        "assert(game.state(L2) == S2, 'mix again')\n"
        "assert(game.layers(game.state{tex = 'marble'})[1].colour == nil, 'none')\n"
        "assert(not pcall(game.state, {tex = 'marble', colour = 'not a colour'}), 'a bad colour')\n"
        "assert(not pcall(game.state, {tex = 'marble', colour = 'red', colour_mode = 'sparkle'}), 'a bad mode')\n",
        "test_colours", e);
    if (!fine) std::printf("lua: %s\n", e.c_str());
    CHECK(fine);
  }
}

// A mod's colour names (game.colours): in commands, game.state and the picker's pigments; a later one of a name
// replaces it. (Adds colour names: runs after the docs test, whose reference lists every colour.)
static void testModColours(Content& c) {
  using namespace cmd;
  Registry& reg = c.reg;
  std::string e;
  const bool fine = c.mods.lua.run(
      "game.colours{{'test teal', '#108080'}}\n"
      "game.colours({{'test woad', '#3b5a8a'}}, {pigment = true})\n"
      "assert(game.layers(game.state{tex = 'marble', colour = 'test teal'})[1].colour == '#108080', 'a mod colour')\n"
      "assert(not pcall(game.colours, {{'no hex', 'blue'}}), 'not a colour')\n",
      "test_mod_colours", e);
  if (!fine) std::printf("lua: %s\n", e.c_str());
  CHECK(fine);
  const int teal = reg.colourNamed("test teal"), woad = reg.colourNamed("Test  Woad");
  CHECK(teal >= 0 && woad >= 0 && !reg.colourNames()[(size_t)teal].pigment && reg.colourNames()[(size_t)woad].pigment &&
        reg.colourNameOf(0x3b5a8a) == "test woad");
  ScriptP s = parse(reg, "place test teal marble at 1 2 3; place marble coloured test woad multiply at 1 2 3");
  CHECK(s->ok() && s->stmts.size() == 2);
  if (s->ok() && s->stmts.size() == 2) {
    const LayerAst& a = s->stmts[0]->object->blk->layers[0];
    const LayerAst& b = s->stmts[1]->object->blk->layers[0];
    CHECK(a.texA == reg.textureId("marble") && a.paintSaid[0] && a.paint[0].rgb() == 0x108080);
    CHECK(b.paintSaid[0] && b.paint[0].rgb() == 0x3b5a8a && b.paint[0].mode == PAINT_MULTIPLY);
  }
  CHECK(c.mods.lua.run("game.colours{{'test teal', '#108081'}}", "test_mod_colours", e));
  CHECK(reg.colourNamed("test teal") >= 0 && reg.colourNames()[(size_t)reg.colourNamed("test teal")].rgb == 0x108081);
}

// Zones, marks, behaviours (whenever), measuring (shape of, scan, slice, map), pictures and what reads them, `there`
// at the sky, the game's log, saving all of it with the world, and what mods can use of it.
template <class RunFn, class PumpFn>
static void testWorldCommands(Content& c, World& w, TestCmdEnv& env, cmd::CommandHost& host, RunFn& run, PumpFn& pump,
                              int gy, const std::string& tmp) {
  using namespace cmd;
  Registry& reg = c.reg;
  const int y1 = gy + 1;
  auto Y = [&](int d) { return std::to_string(y1 + d); };
  const uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")),
                 glass = reg.simple(reg.modelFull, reg.textureId("glass")),
                 ice = reg.simple(reg.modelFull, reg.textureId("ice"));
  auto countIn = [&](ivec3 a, ivec3 b, uint32_t s) {
    int n = 0;
    for (int y = a.y; y <= b.y; y++)
      for (int z = a.z; z <= b.z; z++)
        for (int x = a.x; x <= b.x; x++) n += w.get(x, y, z) == s;
    return n;
  };
  const PlayerInfo me0 = env.ps[0];
  auto stand = [&](vec3 f, vec3 look) {
    env.ps[0].feet = f;
    env.ps[0].eye = f + vec3(0, 5.4f, 0);
    env.ps[0].look = normalize(look);
  };
  auto tick = [&](int n) {
    for (int i = 0; i < n; i++) {
      env.clock += 0.25;
      host.update(4.0);
      host.finishAll(30, pump);
    }
  };
  env.dir = pathJoin(tmp, "aiworld");
  makeDirs(env.dir);

  // ---- zones: any area, inside one another; a zone is an area and a place
  run("zone yard is from 30 " + Y(20) + " 30 to 36 " + Y(26) + " 36 about \"a test yard\"");
  CHECK(!env.failed() && env.said("Made zone yard"));
  run("zone shed is from 31 " + Y(20) + " 31 to 32 " + Y(21) + " 32 part of yard");
  CHECK(!env.failed() && host.zones.count("shed") && host.zones["shed"].parent == "yard");
  run("zone lost is from 0 0 0 to 1 1 1 part of nowhere");
  CHECK(env.failed() && !host.zones.count("lost"));
  run("zones");
  CHECK(env.said("yard") && env.said("shed"));
  run("fill zone shed with glass");
  CHECK(countIn(ivec3(31, y1 + 20, 31), ivec3(32, y1 + 21, 32), glass) == 8);
  run("count glass in zone yard");
  CHECK(env.said("8"));
  // ---- marks: a named place
  run("mark post at 34 " + Y(20) + " 34 about \"a post\"");
  CHECK(!env.failed() && host.marks.count("post"));
  run("place stone at mark post");
  CHECK(w.get(34, y1 + 20, 34) == stone);
  run("marks");
  CHECK(env.said("post") && env.said("a post"));
  // ---- measuring
  run("shape of zone yard");
  CHECK(!env.failed() && env.said("Shape: 9 blocks"));
  run("scan zone yard");
  CHECK(!env.failed() && env.said("glass: 8") && env.said("stone: 1"));
  run("slice zone yard at y " + Y(20));
  CHECK(!env.failed() && env.said("Slice at y"));
  run("map of zone yard");
  CHECK(!env.failed() && env.said("Map from above"));

  // ---- behaviours: the world runs them by itself
  stand(vec3(20.5f, (float)(y1 + 20), 20.5f), vec3(0, -1, -1));  // (outside the yard first)
  run("whenever i walk on glass { place ice at $block } named freeze");
  CHECK(!env.failed() && host.hooks.size() == 1 && hookName(host.hooks[0]) == "freeze");
  run("whenever someone enters zone yard { say welcome $player }");
  run("whenever someone says hello { say hi back }");
  run("whenever someone breaks stone in zone yard { say broke it }");
  run("whenever count of ice in zone yard > 0 { say ice now }");
  run("whenever every 1 s { unmark nosuchmark } named broken");
  CHECK(!env.failed() && host.hooks.size() == 6);
  run("whenever someone dances { say no }");  // (not something that happens, nor a condition)
  CHECK(env.failed() && host.hooks.size() == 6);
  run("whenever i walk on water");  // (nothing to do)
  CHECK(env.failed());
  tick(2);
  env.out.clear();
  stand(vec3(31.5f, (float)(y1 + 22), 31.5f), vec3(0, -1, -1));  // on the shed's roof, in the yard
  tick(4);
  CHECK(w.get(31, y1 + 21, 31) == ice);
  CHECK(env.said("welcome Tester"));
  CHECK(env.said("ice now"));
  env.out.clear();
  host.event("chat", 0, ivec3(0, 0, 0), 0, "well hello there");
  host.event("break", 0, ivec3(34, y1 + 20, 34), stone, "");
  host.event("break", 0, ivec3(80, y1 + 20, 80), stone, "");  // (not in the yard)
  tick(1);
  CHECK(env.said("hi back") && env.said("broke it"));
  // one that keeps failing stops after five times, and says why
  tick(30);
  bool stopped = false;
  for (auto& k : host.hooks) stopped |= hookName(k) == "broken" && !hookEnabled(k);
  CHECK(stopped);
  run("behaviours");
  CHECK(env.said("freeze") && env.said("(stopped)"));
  run("unhook broken");
  CHECK(env.said("Stopped behaviour broken") && host.hooks.size() == 5);

  // ---- `there` at the sky: along the look (24 blocks, or as set), never an error
  stand(vec3(40.5f, (float)(y1 + 20), 40.5f), vec3(1, 0, 0));
  run("place glass at there");
  CHECK(!env.failed() && w.get(64, y1 + 25, 40) == glass);
  stand(vec3(40.5f, (float)(y1 + 20), 40.5f), vec3(-1, 0, 0));  // (west: nothing in the way)
  run("there distance 10");
  run("place glass at there");
  CHECK(!env.failed() && w.get(30, y1 + 25, 40) == glass);
  run("place glass at there 5 away");
  CHECK(!env.failed() && w.get(35, y1 + 25, 40) == glass);
  run("there distance 24");

  // ---- pictures: taken, saved, read as letters, pixels found by what they show
  stand(vec3(33.5f, (float)(y1 + 24), 46.5f), vec3(0, -0.4f, -1));
  run("take picture size 64 by 36 named yardpic");
  CHECK(!env.failed() && env.said("Took picture yardpic (64 x 36"));
  CHECK(fileExists(pathJoin(pathJoin(env.dir, "pictures"), "yardpic.png")));
  run("read picture yardpic");
  CHECK(!env.failed() && env.said("as letters"));
  run("highlight glass in picture yardpic as red");
  CHECK(!env.failed() && env.said("Picture yardpic: glass"));
  run("highlight sky in picture yardpic");
  CHECK(!env.failed());
  run("pixel 32 1 of picture yardpic");
  CHECK(!env.failed() && env.said("Pixel 32 1 of yardpic"));
  run("picture of zone shed from above named roof size 32 by 32");
  CHECK(!env.failed() && env.said("from above"));

  // ---- a word that belongs to other commands says which (what players reach for)
  {
    cmd::ScriptP sc = cmd::parse(c.reg, "place glass at there with radius 4");
    const cmd::Diag* dg = sc->firstError();
    if (dg) std::printf("  place glass at there with radius 4 -> %s\n", dg->msg.c_str());
    CHECK(dg && dg->msg.find("`radius` goes with ") != std::string::npos && dg->msg.find("sphere") != std::string::npos);
    // "with radius 4" reads as English does (with is only a word before a keyword); with is still with elsewhere
    for (const char* ok : {"sphere of glass with radius 4 at 0 60 0", "sphere glass with radius 4", "sphere with radius 4 of glass",
                           "cylinder of stone with radius 2 with height 6", "fill from 0 60 0 to 1 61 1 with stone"}) {
      sc = cmd::parse(c.reg, ok);
      if (sc->firstError()) std::printf("  %s -> %s\n", ok, sc->firstError()->msg.c_str());
      CHECK(sc->ok());
    }
    sc = cmd::parse(c.reg, "sphere of glass radius 4 of stone");
    CHECK(sc->firstError() && sc->firstError()->msg.find("given twice") != std::string::npos);
    sc = cmd::parse(c.reg, "place glass at there with; sphere of glass radius 4");  // (not the next command's words)
    dg = sc->firstError();
    CHECK(dg && dg->msg.find("radius") == std::string::npos);
  }
  // ---- the `lua` command: the value of an expression, print, errors, a loop that never ends
  run("lua 6 * 7");
  CHECK(!env.failed() && env.said("42"));
  run("lua print('hey there')");
  CHECK(!env.failed() && env.said("hey there"));
  run("lua error('boom')");
  CHECK(env.failed() && env.said("boom"));
  run("lua while true do end");
  CHECK(env.failed() && env.said("too long"));

  // ---- the game's log and what mods can use
  auto lua = [&](const std::string& code) {
    std::string e;
    bool fine = c.mods.lua.run(code, "test_world_mod", e);
    if (!fine) std::printf("lua: %s\n", e.c_str());
    return fine;
  };
  auto prevDir = g_modHooks.worldDir;
  g_modHooks.worldDir = [&] { return env.dir; };
  {  // where a player stands: metres, and the block as commands count it
    auto prevPos = g_modHooks.playerPos;
    g_modHooks.playerPos = [] { return vec3(1.5f, 20.0f, -0.2f); };
    CHECK(lua("local p = game.player(); assert(p.x == 1.5 and p.block.x == 4 and p.block.y == 60 and p.block.z == -1)"));
    g_modHooks.playerPos = prevPos;
  }
  CHECK(lua(R"LUA(
    game.note('test kind', 'hello log')
    local evs, last = game.events(0, 20000)
    local seen, kinds = false, {}
    for _, e in ipairs(evs) do
      kinds[e.kind] = true
      if e.kind == 'test kind' and e.text == 'hello log' then seen = e.seq == last end
    end
    assert(seen, 'the note is the last line')
    assert(kinds['zone'] and kinds['behaviour'] and kinds['behaviour error'] and kinds['command'] and
      kinds['command said'] and kinds['chat'] and kinds['break'] and kinds['picture'], 'kinds of lines')
    local none, last2 = game.events(last)
    assert(#none == 0 and last2 == last, 'nothing after the last line')
    local ok, out = game.lua('6 * 7')
    assert(ok and out == '42\n', 'game.lua: ' .. out)
    ok, out = game.lua('nosuchfunction()')
    assert(not ok and out:find('nosuchfunction'), 'an error: ' .. out)
    assert(game.docs('fill'):find('### fill', 1, true), 'docs of a command')
    assert(game.docs('places and areas'):find('## Places and areas', 1, true), 'a lesson')
    assert(game.docs():find('Getting started', 1, true), 'the titles')
    assert(game.base64('abc') == 'YWJj' and game.base64('ab') == 'YWI=' and game.base64('') == '', 'base64')
    local png = game.picture('yardpic')
    assert(png and png:sub(2, 4) == 'PNG', 'a picture')
    assert(game.picture('no such picture') == nil, 'no picture')
  )LUA"));

  // ---- saved with the world, and back
  {
    Json st = host.stateJson();
    host.clearState();
    CHECK(host.zones.empty() && host.marks.empty() && host.hooks.empty());
    host.loadState(Json::parse(st.dump()));
    CHECK(host.zones.count("yard") && host.zones.count("shed") && host.zones["shed"].parent == "yard");
    CHECK(host.marks.count("post") && host.marks["post"].cell == ivec3(34, y1 + 20, 34));
    CHECK(host.hooks.size() == 5);
    run("count glass in zone shed");
    CHECK(env.said("7"));  // (one became ice)
  }

  {  // game.chat_live: a faint block under the chat (a title, then the end of a text), replaced by each call
    std::vector<std::pair<std::string, std::string>> lives;
    auto prev = g_modHooks.chatLive;
    g_modHooks.chatLive = [&](const std::string& t, const std::string& x) { lives.push_back({t, x}); };
    CHECK(lua("game.chat_live('Working', 'step one'); game.chat_live()"));
    CHECK(lives.size() == 2 && lives[0].first == "Working" && lives[0].second == "step one" && lives[1].first.empty() &&
          lives[1].second.empty());
    g_modHooks.chatLive = prev;
  }
  g_modHooks.worldDir = prevDir;
  env.ps[0] = me0;
}

static void testCommands(Content& c, const std::string& tmp) {
  using namespace cmd;
  Registry& reg = c.reg;
  auto P = [&](const std::string& s) { return parse(reg, s); };
  // ---- the words and what they mean
  {
    ScriptP a = P("/fill from 0 40 0 to 2 42 2 with stone");
    CHECK(a->ok() && a->stmts.size() == 1);
    if (a->ok() && a->stmts.size() == 1) {
      const Stmt& s = *a->stmts[0];
      CHECK(s.cmd && s.cmd->name() == "fill");
      CHECK(s.object && s.object->k == N::Box);
      NodeP wv = s.phrase(s.cmd->phraseIndex("with"));
      CHECK(wv && wv->blk && wv->blk->layers.size() == 1 && wv->blk->layers[0].texA == reg.textureId("stone") &&
            wv->blk->layers[0].model < 0);
    }
    ScriptP b = P("fill with stone from 0 40 0 to 2 42 2");  // phrases in any order, no /
    CHECK(b->ok() && b->stmts.size() == 1 && b->stmts[0]->object && b->stmts[0]->object->k == N::Box);
  }
  // ---- suggestions while typing
  {
    CompleteCtx cx;
    cx.players = {"bob"};
    auto C = [&](const std::string& line) {
      ScriptP sc = P(line);
      return complete(*sc, reg, (int)line.size(), cx, 30);
    };
    auto has = [](const Completion& c, const std::string& t) {
      for (auto& it : c.items)
        if (it.text == t) return true;
      return false;
    };
    Completion a = C("/fi");
    CHECK(!a.items.empty() && a.items[0].text == "fill" && a.items[0].kind == SK_VERB && a.ghost == "ll");
    CHECK(has(C("/plcae"), "place"));  // a typo
    Completion b = C("/fill from 0 0 0 to 5 5 5 w");
    CHECK(!b.items.empty() && b.items[0].text == "with" && b.ghost == "ith <block>");
    Completion d = C("/fill from 0 0 0 to 5 5 5 with sto");
    CHECK(!d.items.empty() && d.items[0].text == "stone" && d.items[0].kind == SK_TEXTURE && d.items[0].tex == reg.textureId("stone"));
    if (!d.items.empty()) {
      int caret = 0;
      std::string t = applySuggestion("/fill from 0 0 0 to 5 5 5 with sto", d, d.items[0], caret);
      CHECK(t == "/fill from 0 0 0 to 5 5 5 with stone " && caret == (int)t.size());
      CHECK(P(t)->ok());
    }
    Completion e = C("/place stone ");  // a model can follow a texture
    bool model = false;
    for (auto& it : e.items) model |= it.kind == SK_MODEL;
    CHECK(model && has(e, "and"));
    CHECK(has(C("/place stone and moss "), "veins"));  // and how two textures mix
    Completion v = C("/place stone and moss vei");      // (its own name before a shorter other name for it)
    CHECK(!v.items.empty() && v.items[0].text == "veins");
    Completion f = C("/tp @b");
    CHECK(!f.items.empty() && f.items[0].text == "@bob");
    Completion g = C("/give apple to me");  // (no apple in the game)
    CHECK(g.hintError && g.hint.find("apple") != std::string::npos);
    Completion h = C("/fill ");
    CHECK(h.ghost == "<area> with <block>" && has(h, "from") && has(h, "selection") && !h.hintError);
    CHECK(C("/fill selection with ").ghost == "<block>" && !C("/fill selection with ").hintError);
    Completion k = C("/place oak pl");  // the rest of a name of two words
    CHECK(!k.items.empty() && k.items[0].text == "oak planks" && k.items[0].from == 7);
    if (!k.items.empty()) {
      int caret = 0;
      CHECK(applySuggestion("/place oak pl", k, k.items[0], caret) == "/place oak planks " && caret == 18);
    }
    CHECK(!has(C("/place stone and moss "), "mossy cobble"));  // (a space ends a word)
    // in the middle of a line: the word at the caret is replaced whole
    {
      std::string line = "/fill from 0 0 0 to 5 5 5 with stoXne";
      ScriptP sc = P(line);
      Completion m = complete(*sc, reg, 34, cx, 30);
      CHECK(m.from == 31 && m.to == 37 && m.typed == "sto");
    }
  }
  // ---- colours
  {
    ScriptP sc = P("/fill from 0 0 0 to 5 5 5 with stone");
    std::vector<TextRun> runs;
    highlight(*sc, reg, runs);
    auto at = [&](int pos) -> const TextRun* {
      const TextRun* r = nullptr;
      for (auto& x : runs)
        if (x.start <= pos && pos < x.start + x.len) r = &x;  // (the last one wins, as when drawn)
      return r;
    };
    const TextRun* verb = at(1);
    CHECK(verb && verb->style.fill.r == 255 && verb->style.fill.g == 200 && verb->style.outline.a > 0);
    const TextRun* x0 = at(11);  // the first coordinate: x, outlined red
    CHECK(x0 && x0->style.outline.r > 150 && x0->style.outline.g < 80);
    const TextRun* from = at(6);
    CHECK(from && from->style.overKind == LINE_SOLID);
    const TextRun* gap = at(10);  // the space after "from": the area's overline runs on
    CHECK(gap && gap->style.overKind == LINE_SOLID);
    const TextRun* stone = at(33);
    Color sc0 = texColor(reg, reg.textureId("stone"));
    CHECK(stone && stone->style.fill.r == sc0.r && stone->style.fill.g == sc0.g && stone->style.outline.a > 0 &&
          stone->style.overKind == LINE_NONE);
    ScriptP bad = P("/fill from 0 0 0 to 5 5 5 with stnoee");
    highlight(*bad, reg, runs);
    const TextRun* wrong = at(33);
    CHECK(wrong && wrong->style.underKind == LINE_WAVY);
    ScriptP del = P("/delete selection");
    highlight(*del, reg, runs);
    const TextRun* dv = at(2);
    CHECK(dv && dv->style.underKind == LINE_DOUBLE);
  }
  {
    std::string u = "a\xC3\x97" "b";  // a×b
    size_t i = 1;
    CHECK(utf8Next(u, 1) == 3 && utf8Prev(u, 3) == 1 && utf8Prev(u, 4) == 3 && utf8Decode(u, i) == 0xD7 && i == 3);
    std::string v;
    utf8Append(v, 0x2192);
    CHECK(v == "\xE2\x86\x92");
  }
  {
    // there is no apple: an unknown block (no names that only share a few letters with it)
    ScriptP a = P("/give apple to me");
    const Diag* d = a->firstError();
    CHECK(d && d->msg.find("apple") != std::string::npos && d->msg.find("unknown") != std::string::npos);
    if (d) std::printf("/give apple to me: %s (did you mean %s?)\n", d->msg.c_str(), d->fixes.empty() ? "-" : d->fixes[0].c_str());
    // a typo: the name it was meant to be
    ScriptP b = P("/give stne to me");
    const Diag* e = b->firstError();
    CHECK(e && std::find(e->fixes.begin(), e->fixes.end(), "stone") != e->fixes.end());
    // two letters are too few to guess from
    ScriptP c = P("/fill from 0 0 0 to 2 2 2 with stone st");
    const Diag* f = c->firstError();
    CHECK(f && f->fixes.empty());
  }
  {
    // ice under player: ice (a cube: no model was given) in the cell under the player's feet
    ScriptP a = P("place ice under player");
    CHECK(a->ok() && a->stmts.size() == 1);
    if (a->ok() && a->stmts.size() == 1) {
      const Stmt& s = *a->stmts[0];
      CHECK(s.object && s.object->blk && s.object->blk->layers.size() == 1 &&
            s.object->blk->layers[0].texA == reg.textureId("ice") && s.object->blk->layers[0].model < 0);
      bool assumed = false;
      for (auto& d : a->diags) assumed |= !d.error;
      CHECK(assumed);  // "no model given: a cube"
      NodeP at = s.phrase(s.cmd->phraseIndex("at"));
      CHECK(at && at->k == N::Side && at->s == "under" && at->kid(0) && at->kid(0)->k == N::PlayerPos);
    }
  }
  {
    // "3 above here", "2 behind me": a place, then its base without "of"; a shape's "with" leaves the block alone;
    // relative coordinates with units
    ScriptP a = P("place lantern 3 above here");
    CHECK(a->ok() && a->stmts.size() == 1);
    if (a->ok() && a->stmts.size() == 1) {
      NodeP at = a->stmts[0]->phrase(a->stmts[0]->cmd->phraseIndex("at"));
      CHECK(at && at->k == N::Offset && at->b == 1 && at->kid(0) && at->kid(0)->k == N::Named && at->kid(0)->s == "here");
    }
    ScriptP b = P("fill sphere of radius 5 at there with glass");
    CHECK(b->ok() && b->stmts.size() == 1 && b->stmts[0]->object && b->stmts[0]->object->k == N::Sphere &&
          b->stmts[0]->phrase(b->stmts[0]->cmd->phraseIndex("with")));
    CHECK(P("fill cylinder of radius 4 height 6 at here with stone")->ok());
    CHECK(P("fill sphere with radius 4 with glass")->ok());
    ScriptP d = P("fill from ~ ~ ~ to ~5m ~2c ~5 with oak");
    CHECK(d->ok());
    if (d->ok() && d->stmts.size() == 1 && d->stmts[0]->object && d->stmts[0]->object->kid(1)) {
      NodeP x = d->stmts[0]->object->kid(1)->kid(0);
      CHECK(x && x->kid(0) && x->kid(0)->unit == "m" && x->kid(0)->num == 5);
    }
    CHECK(P("repeat 5 times { place lantern 3 above here; wait 1 s }")->ok());
    CHECK(P("place stone 2 under me; place glass 2 behind me")->ok());
    ScriptP e = P("fill the walls of the selection with stone");
    CHECK(e->ok() && e->stmts.size() == 1 && e->stmts[0]->object && e->stmts[0]->object->k == N::Sel &&
          e->stmts[0]->flag(e->stmts[0]->cmd->flagIndex("walls")));
  }
  {
    // ice: anything made of ice; icecube and ice cubes: only cubes of it; slabs: any slab
    ScriptP a = P("delete ice"), b = P("delete icecube"), d = P("delete slabs"), e = P("delete ice cubes");
    auto filt = [](const ScriptP& s) -> NodeP {
      if (!s->ok() || s->stmts.empty() || !s->stmts[0]->object || s->stmts[0]->object->k != N::Matching) return nullptr;
      return s->stmts[0]->object->kid(0);
    };
    NodeP fa = filt(a), fb = filt(b), fd = filt(d), fe = filt(e);
    CHECK(fa && fa->k == N::FTex && fa->a == reg.textureId("ice"));
    CHECK(fb && fb->k == N::FBoth && fb->a == reg.textureId("ice") && fb->b == reg.modelFull);
    CHECK(fd && fd->k == N::FModel && fd->b == reg.modelId("slab"));
    CHECK(fe && fe->k == N::FBoth && fe->b == reg.modelFull);
  }
  {
    ScriptP a = P("tp player to there");  // the person, not the place
    CHECK(a->ok() && a->stmts.size() == 1 && a->stmts[0]->object && a->stmts[0]->object->k == N::PMe);
    ScriptP o = P("place cobblestone stairs at 0 40 0; place oak log at 1 40 0");  // other names
    CHECK(o->ok());
    if (o->ok() && o->stmts.size() == 2) {
      CHECK(o->stmts[0]->object->blk->layers[0].texA == reg.textureId("cobble"));
      CHECK(o->stmts[0]->object->blk->layers[0].model == reg.modelId("stairs"));
      CHECK(o->stmts[1]->object->blk->layers[0].texA == reg.textureId("bark_oak"));
    }
  }
  {
    ScriptP a = P("fil from 0 0 0 to 1 1 1 with stone");
    const Diag* d = a->firstError();
    CHECK(d && std::find(d->fixes.begin(), d->fixes.end(), "fill") != d->fixes.end());
    ScriptP b = P("fill selection with stone hollow");  // hollow: the flag here, not the model
    CHECK(b->ok() && b->stmts.size() == 1 && b->stmts[0]->flags != 0);
  }
  {
    ScriptP a = P("say a; say b then say c\nsay d");
    CHECK(a->ok() && a->stmts.size() == 4);
    ScriptP b = P("if $x > 3 then say big else say small");
    CHECK(b->ok() && b->stmts.size() == 1);
    if (b->ok() && b->stmts.size() == 1) {
      const Stmt& s = *b->stmts[0];
      CHECK(s.phrase(s.cmd->phraseIndex("do")) && s.phrase(s.cmd->phraseIndex("else")));
    }
    ScriptP l = P("let $x = 5; $x += 2; set $y to $x * 2; global $g = 1");
    CHECK(l->ok() && l->stmts.size() == 4);
    for (auto& s : l->stmts) CHECK(s->cmd && (s->cmd->name() == "let" || s->cmd->name() == "global"));
    ScriptP g = P("{ say a; say b }");
    CHECK(g->ok() && g->stmts.size() == 1 && g->stmts[0]->cmd && g->stmts[0]->cmd->name() == "do");
  }
  {
    // every example in the help parses
    int bad = 0, n = 0;
    for (const CmdDef* cd : commands())
      for (auto& ex : cd->examples) {
        n++;
        ScriptP s = P(ex);
        if (!s->ok()) {
          bad++;
          std::printf("example does not parse: %s: %s\n", ex.c_str(), s->firstError()->msg.c_str());
        }
      }
    CHECK(n > 80 && bad == 0);
  }

  // ---- running them in a flat world
  GenParams gp;
  gp.applyPreset(4);
  gp.vegetation = 0;
  gp.trees = 0;
  World w(reg);
  w.init(gp, pathJoin(tmp, "cmdworld"));
  CHECK(loadAround(w, vec3(0, 12, 0)));
  const int gy = groundY(w, 0, 0), y1 = gy + 1;
  CHECK(gy > -100);
  TestCmdEnv env(w);
  PlayerInfo me;
  me.id = 0;
  me.name = "Tester";
  me.feet = vec3(0.5f, (float)y1, 0.5f);
  me.eye = me.feet + vec3(0, 5.4f, 0);
  me.look = normalize(vec3(0, -1, -1));  // down at the ground to the north
  me.pitch = -0.785f;
  env.ps.push_back(me);
  CommandHost host(env);
  vec3 centreAt(0, 12, 0);
  auto pump = [&] {
    w.update(centreAt, 2, 2);
    g_jobs.runMainQueue(0.01);
    env.clock += 0.25;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  auto run = [&](const std::string& line) {
    env.out.clear();
    host.run(line, 0);
    host.finishAll(120, pump);
    for (auto& o : env.out)
      if (o.first == 2) std::printf("  %s -> %s\n", line.c_str(), o.second.c_str());
  };
  auto Y = [&](int d) { return std::to_string(y1 + d); };
  auto countIn = [&](ivec3 a, ivec3 b, uint32_t s) {
    int n = 0;
    for (int y = a.y; y <= b.y; y++)
      for (int z = a.z; z <= b.z; z++)
        for (int x = a.x; x <= b.x; x++) n += w.get(x, y, z) == s;
    return n;
  };
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), ice = reg.simple(reg.modelFull, reg.textureId("ice")),
           dirt = reg.simple(reg.modelFull, reg.textureId("dirt"));
  // fill, undo, redo
  run("/fill from 0 " + Y(0) + " 0 to 2 " + Y(2) + " 2 with stone");
  CHECK(countIn(ivec3(0, y1, 0), ivec3(2, y1 + 2, 2), stone) == 27);
  CHECK(env.said("Filled 27 blocks"));
  run("/undo");
  CHECK(countIn(ivec3(0, y1, 0), ivec3(2, y1 + 2, 2), 0) == 27);
  CHECK(env.said("Undid"));
  run("/redo");
  CHECK(countIn(ivec3(0, y1, 0), ivec3(2, y1 + 2, 2), stone) == 27);
  run("count stone in from 0 " + Y(0) + " 0 to 2 " + Y(2) + " 2");
  CHECK(env.said("27 blocks of stone"));
  run("undo");
  // hollow: the shell, and air inside
  run("fill from 10 " + Y(0) + " 10 to 14 " + Y(4) + " 14 with stone hollow");
  CHECK(countIn(ivec3(10, y1, 10), ivec3(14, y1 + 4, 14), stone) == 98);
  CHECK(countIn(ivec3(11, y1 + 1, 11), ivec3(13, y1 + 3, 13), 0) == 27);
  // replace, delete
  run("replace stone with ice in from 10 " + Y(0) + " 10 to 14 " + Y(4) + " 14");
  CHECK(countIn(ivec3(10, y1, 10), ivec3(14, y1 + 4, 14), ice) == 98);
  run("delete ice in from 10 " + Y(0) + " 10 to 14 " + Y(4) + " 14");
  CHECK(countIn(ivec3(10, y1, 10), ivec3(14, y1 + 4, 14), 0) == 125);
  // ice under the player: the ground under their feet
  run("place ice under player");
  CHECK(w.get(0, gy, 0) == ice);
  // a number of blocks above a place, without "of"
  {
    uint32_t glass = reg.simple(reg.modelFull, reg.textureId("glass"));
    run("place glass 4 above here");
    CHECK(w.get(0, y1 + 4, 0) == glass);
    run("delete glass 4 above here");
    CHECK(w.get(0, y1 + 4, 0) == 0);
    run("place glass 2 above me");  // a person: over their head (6 blocks tall)
    CHECK(w.get(0, y1 + 5 + 2, 0) == glass);
    run("delete glass 2 above me");
    CHECK(w.get(0, y1 + 7, 0) == 0);
  }
  // a block with its orientation and mix, made again from what inspect says
  run("place oak stairs facing north at 5 " + Y(0) + " 5");
  uint32_t st = w.get(5, y1, 5);
  CHECK(st && reg.state(st).l[0].model == reg.modelId("stairs") && reg.state(st).l[0].texA == reg.textureId("planks_oak"));
  run("place stone and moss veins 30% at 6 " + Y(0) + " 5");
  uint32_t mx = w.get(6, y1, 5);
  CHECK(mx && reg.state(mx).l[0].mix == MIX_VEINS && reg.state(mx).l[0].texB == reg.textureId("moss") && reg.state(mx).l[0].p[1] == 77);
  for (int k = 0; k < 2; k++) {
    int x = 5 + k;
    run("inspect " + std::to_string(x) + " " + Y(0) + " 5");
    std::string line;
    for (auto& o : env.out)
      if (o.second.rfind("To make it: /", 0) == 0) line = o.second.substr(13);
    size_t atp = line.rfind(" at ");
    CHECK(!line.empty() && atp != std::string::npos);
    if (atp == std::string::npos) continue;
    run(line.substr(0, atp) + " at " + std::to_string(x) + " " + Y(0) + " 9");
    CHECK(w.get(x, y1, 9) == w.get(x, y1, 5));
  }
  // layers: a lantern inside glass; deleting the lantern leaves the glass
  run("place glass at 7 " + Y(0) + " 5; place lantern inside 7 " + Y(0) + " 5");
  CHECK(reg.state(w.get(7, y1, 5)).n == 2);
  run("delete lantern in from 7 " + Y(0) + " 5 to 7 " + Y(0) + " 5");
  CHECK(w.get(7, y1, 5) && reg.state(w.get(7, y1, 5)).n == 1 && reg.state(w.get(7, y1, 5)).l[0].texA == reg.textureId("glass"));
  // a mix of blocks
  run("fill from 30 " + Y(0) + " 30 to 39 " + Y(0) + " 39 with 50% stone, 50% dirt");
  int ns = countIn(ivec3(30, y1, 30), ivec3(39, y1, 39), stone), nd = countIn(ivec3(30, y1, 30), ivec3(39, y1, 39), dirt);
  CHECK(ns + nd == 100 && ns > 25 && nd > 25);
  // a block bigger than one cell fills the area with its pieces
  run("fill from 40 " + Y(0) + " 40 to 43 " + Y(1) + " 43 with stone sized 2");
  CHECK(countIn(ivec3(40, y1, 40), ivec3(43, y1 + 1, 43), 0) == 0);
  // variables, logic, loops
  run("let $x = 2; let $y = $x * 3 + 1; print y is $y");
  CHECK(env.said("y is 7"));
  run("let $i = 0; repeat 5 times { $i += 1 }; print i is $i");
  CHECK(env.said("i is 5"));
  run("if $i == 5 then print alpha else print beta");
  CHECK(env.said("alpha") && !env.said("beta"));
  run("if $i > 9 { print big } else { print small }");
  CHECK(env.said("small") && !env.said("big"));
  run("unless there is stone under me then print standing on something else");
  run("let $k = 0; repeat while $k < 7 { $k += 1 }; print k is $k");
  CHECK(env.said("k is 7"));
  run("calc 2 + 3 * 4");
  CHECK(env.said("= 14"));
  // no apple
  run("/give apple to me");
  CHECK(env.failed() && env.last().find("apple") != std::string::npos);
  run("/give ice to me");
  CHECK(env.given[0] == ice);
  // tp, time
  run("tp to 20 " + Y(0) + " 20");
  CHECK(std::fabs(env.ps[0].feet.x - 20.5f) < 0.01f && std::fabs(env.ps[0].feet.y - (float)y1) < 0.01f);
  run("tp me to 0 " + Y(0) + " 0");
  run("time noon");
  CHECK(std::fabs(w.time - 0.5) < 1e-9);
  run("set time to 6:30");
  CHECK(std::fabs(w.time - 6.5 / 24) < 1e-9);
  // waiting, and tasks in the background
  run("say one; wait 2 s; say two");
  CHECK(env.said("two"));
  run("let $n = 0; every 1 s for 5 s { $n += 1 }");
  run("print n is $n");
  CHECK(env.said("n is 5") || env.said("n is 4") || env.said("n is 6"));
  env.out.clear();
  host.run("every 1 s { let $tick = 1 }", 0);
  host.update(5);
  CHECK(host.busy());
  host.run("stop all tasks", 0);
  host.update(5);
  CHECK(!host.busy());
  // no limit on how many blocks one command changes: a big one starts, goes a slice at a time, and cancel stops it
  env.out.clear();
  host.run("fill from 0 200 0 to 299 229 299 with air", 0);
  CHECK(!env.failed() && host.busy());
  run("cancel");
  CHECK(!host.busy());
  // nor on how long a line is
  {
    std::string longLine;
    for (int i = 0; i < 4000; i++) longLine += "let $x" + std::to_string(i % 7) + " = " + std::to_string(i) + "; ";
    CHECK(longLine.size() > 60000 && parse(reg, longLine)->ok());
  }
  // far away: the edit waits for its chunks, the world loads them (pinned), and the blocks are kept
  run("fill from 300 " + Y(0) + " 300 to 301 " + Y(0) + " 301 with stone");
  CHECK(env.said("Filled 4 blocks"));
  centreAt = vec3(300, 12, 300);
  CHECK(loadAround(w, centreAt));
  CHECK(countIn(ivec3(300, y1, 300), ivec3(301, y1, 301), stone) == 4);
  centreAt = vec3(0, 12, 0);
  {
    // the preview while typing: each area's outline with its number in the line, a cross on each place, nothing
    // changed in the world
    ParseOpts po;
    ScriptP pv = parse(reg, "fill from 2 " + Y(0) + " 2 to 4 " + Y(2) + " 4 with stone; place ice at 9 " + Y(0) +
                                " 9; delete sphere of radius 3 at 20 " + Y(0) + " 20", po);
    CHECK(pv->ok());
    uint32_t before = w.get(3, y1, 3);
    Ctx c;
    c.player = 0;
    c.session = 0;
    std::vector<PreviewShape> shapes;
    host.preview(*pv, c, shapes);
    int boxes = 0, places = 0, spheres = 0;
    for (auto& ps : shapes) {
      vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
      for (vec3 q : ps.lines)
        for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], q[a]); hi[a] = std::max(hi[a], q[a]); }
      if (ps.area == 0 && lo.x == 2 && hi.x == 5 && lo.y == (float)y1 && hi.y == (float)(y1 + 3) && ps.lines.size() == 24) boxes++;
      if (ps.area == -1 && lo.x < 9 && hi.x > 10 && lo.z < 9 && hi.z > 10) places++;
      if (ps.area == 1 && ps.lines.size() > 72 && std::fabs((lo.x + hi.x) * 0.5f - 20.5f) < 0.01f) spheres++;
    }
    CHECK(boxes == 1 && places == 1 && spheres == 1 && shapes.size() == 3);
    CHECK(w.get(3, y1, 3) == before);
    // what would search the world (the nearest ice, connected stone) is left out, without errors
    ScriptP pv2 = parse(reg, "place stone under ice; delete connected stone at 0 " + Y(-1) + " 0", po);
    host.preview(*pv2, c, shapes);
    CHECK(shapes.empty());
  }
  run("history");
  CHECK(env.said("Undo history"));
  run("help fill");
  CHECK(env.said("fill from"));
  testTransformCommands(c, w, env, host, run, gy);
  testCommandBlocks(c, w, env, host, run, pump, gy);
  testScriptCommands(c, w, env, host, run, gy);
  testNatureCommands(c, w, env, host, run, gy);
  testModCommands(c, w, env, host, run, pump, gy);
  testColourCommands(c, w, env, run, gy);
  testWorldCommands(c, w, env, host, run, pump, gy, tmp);
}

// The docs (data/docs/commands.md, in the game file byte for byte): its reference is what the game makes now, every
// command line in it parses, every lesson has pictures, and every picture's command runs (in the tutorials' own
// little world) and shows something.
static void testDocs(Content& c, const std::string& tmp) {
  using namespace cmd;
  const Registry& reg = c.reg;
  std::string doc = docsText();
  CHECK(!doc.empty() && doc.rfind(kDocsTitle, 0) == 0);
  std::string made = withReference(doc, reg);
  CHECK(!made.empty());
  if (made != doc)
    std::printf("the reference in data/docs/commands.md is out of date: run (in build/) ./trivox_tests --docs ../data/docs/commands.md\n");
  CHECK(made == doc);
  // every command, its phrases' keywords and flags, every texture, model and mix is in it
  int missing = 0;
  auto has = [&](const std::string& w) {
    for (const std::string& form : {"`" + w + "`", "`" + w + " ", "### " + w + "\n", "\n" + w + " ", "\n" + w + "\n"})
      if (doc.find(form) != std::string::npos) return true;
    if (missing++ < 10) std::printf("not in the docs: %s\n", w.c_str());
    return false;
  };
  for (const CmdDef* cd : commands()) {
    if (!cd->mod.empty()) continue;
    for (auto& n : cd->nameList) has(n);
    for (auto& p : cd->phrases)
      for (auto& k : p.keyList) has(k);
    for (auto& f : cd->flagList)
      for (auto& w : f) has(w);
  }
  for (int i = 0; i < reg.textureCount(); i++)
    if (reg.tex(i).name != "air") has(normName(reg.tex(i).name));
  for (int i = 0; i < reg.modelCount(); i++)
    if (!archPiece(reg.model(i)) && !reg.model(i).generated) has(normName(reg.model(i).name));
  for (int m = 1; m < MIX_COUNT; m++) has(Vocab::mixName(m));
  CHECK(missing == 0);
  // every line of commands parses (with the names the docs define on the way)
  std::set<std::string> defined;
  int bad = 0, lines = 0;
  for (auto& dl : docCommandLines(doc)) {
    lines++;
    for (const char* kw : {"define ", "alias "})
      if (dl.text.rfind(kw, 0) == 0) {
        std::string rest = dl.text.substr(std::strlen(kw));
        size_t e = rest.find_first_of(" ($=");
        defined.insert(normName(rest.substr(0, e)));
      }
    ParseOpts po;
    po.isDefinition = [&](const std::string& n) { return defined.count(n) > 0; };
    ScriptP sc = parse(reg, dl.text, po);
    if (const Diag* d = sc->firstError()) {
      bad++;
      std::printf("commands.md:%d does not parse: %s: %s\n", dl.line, dl.text.c_str(), d->msg.c_str());
    }
  }
  CHECK(lines > 20 && bad == 0);
  // every lesson has pictures (scenes, blocks or diagrams); every diagram is one the Tutorials tab draws
  std::vector<md::Block> blocks = md::parse(doc.substr(0, doc.find(kRefBegin)));
  int lessonsSeen = 0;
  std::string lesson;
  int pictures = 0;
  auto endLesson = [&] {
    if (!lesson.empty() && pictures == 0) std::printf("the lesson \"%s\" has no pictures\n", lesson.c_str());
    CHECK(lesson.empty() || pictures > 0);
  };
  SceneMaker sm(c.reg, pathJoin(tmp, "scenes"));
  std::vector<std::pair<int, int>> asked;  // (picture, line)
  for (auto& b : blocks) {
    if (b.kind == md::H2) {
      endLesson();
      lesson = b.text;
      pictures = 0;
      lessonsSeen++;
    }
    if (b.kind != md::IMAGE) continue;
    pictures++;
    if (b.imageKind == "scene" || b.imageKind == "blocks") asked.push_back({sm.request(b.imageKind, b.text), b.line});
    else if (b.imageKind == "diagram") {
      bool known = std::find(tutorialDiagrams().begin(), tutorialDiagrams().end(), b.text) != tutorialDiagrams().end();
      if (!known) std::printf("commands.md:%d: no diagram called %s\n", b.line, b.text.c_str());
      CHECK(known);
    } else {
      std::printf("commands.md:%d: no picture of the kind %s\n", b.line, b.imageKind.c_str());
      CHECK(false);
    }
  }
  endLesson();
  CHECK(lessonsSeen >= 1);
  double t0 = now();
  while (!sm.idle() && now() - t0 < 600) {
    sm.update(20);
    g_jobs.runMainQueue(0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(sm.idle());
  int failed = 0;
  for (auto& a : asked) {
    const ScenePicture* p = sm.get(a.first);
    bool ok = p && p->state == ScenePicture::DONE;
    if (ok && !p->blocks) ok = !p->after.empty() && (p->after != p->before || !p->lines.empty());
    if (ok && p->blocks) ok = std::find(p->states.begin(), p->states.end(), 0u) == p->states.end();
    if (!ok) {
      failed++;
      std::printf("commands.md:%d: the picture failed: %s\n", a.second, p ? p->error.c_str() : "?");
    }
  }
  CHECK(failed == 0);
  std::printf("  docs: %d command lines, %d pictures (%.1f s)\n", lines, (int)asked.size(), now() - t0);
}

// ------------------------------------------------------------------ signalling (net/nostr.h, net/ws.h, net/signal.h)
static std::vector<uint8_t> unhex(const std::string& s) {
  std::vector<uint8_t> o;
  for (size_t i = 0; i + 1 < s.size(); i += 2) o.push_back((uint8_t)std::stoi(s.substr(i, 2), nullptr, 16));
  return o;
}

static void testNostr() {
  // BIP-340's own test vectors (bitcoin/bips, bip-0340/test-vectors.csv): signing gives exactly their signature,
  // and checking accepts and rejects exactly as they say
  struct V {
    const char *sk, *pk, *aux, *msg, *sig;
    bool valid;
  };
  const V vs[] = {
      {"0000000000000000000000000000000000000000000000000000000000000003", "F9308A019258C31049344F85F89D5229B531C845836F99B08601F113BCE036F9", "0000000000000000000000000000000000000000000000000000000000000000", "0000000000000000000000000000000000000000000000000000000000000000", "E907831F80848D1069A5371B402410364BDF1C5F8307B0084C55F1CE2DCA821525F66A4A85EA8B71E482A74F382D2CE5EBEEE8FDB2172F477DF4900D310536C0", true},
      {"B7E151628AED2A6ABF7158809CF4F3C762E7160F38B4DA56A784D9045190CFEF", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "0000000000000000000000000000000000000000000000000000000000000001", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "6896BD60EEAE296DB48A229FF71DFE071BDE413E6D43F917DC8DCF8C78DE33418906D11AC976ABCCB20B091292BFF4EA897EFCB639EA871CFA95F6DE339E4B0A", true},
      {"C90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B14E5C9", "DD308AFEC5777E13121FA72B9CC1B7CC0139715309B086C960E18FD969774EB8", "C87AA53824B4D7AE2EB035A2B5BBBCCC080E76CDC6D1692C4B0B62D798E6D906", "7E2D58D8B3BCDF1ABADEC7829054F90DDA9805AAB56C77333024B9D0A508B75C", "5831AAEED7B44BB74E5EAB94BA9D4294C49BCF2A60728D8B4C200F50DD313C1BAB745879A5AD954A72C45A91C3A51D3C7ADEA98D82F8481E0E1E03674A6F3FB7", true},
      {"0B432B2677937381AEF05BB02A66ECD012773062CF3FA2549E44F58ED2401710", "25D1DFF95105F5253C4022F628A996AD3A0D95FBF21D468A1B33F8C160D8F517", "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF", "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF", "7EB0509757E246F19449885651611CB965ECC1A187DD51B64FDA1EDC9637D5EC97582B9CB13DB3933705B32BA982AF5AF25FD78881EBB32771FC5922EFC66EA3", true},
      {"", "D69C3509BB99E412E68B0FE8544E72837DFA30746D8BE2AA65975F29D22DC7B9", "", "4DF3C3F68FCC83B27E9D42C90431A72499F17875C81A599B566C9889B9696703", "00000000000000000000003B78CE563F89A0ED9414F5AA28AD0D96D6795F9C6376AFB1548AF603B3EB45C9F8207DEE1060CB71C04E80F593060B07D28308D7F4", true},
      {"", "EEFDEA4CDB677750A420FEE807EACF21EB9898AE79B9768766E4FAA04A2D4A34", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "6CFF5C3BA86C69EA4B7376F31A9BCB4F74C1976089B2D9963DA2E5543E17776969E89B4C5564D00349106B8497785DD7D1D713A8AE82B32FA79D5F7FC407D39B", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "FFF97BD5755EEEA420453A14355235D382F6472F8568A18B2F057A14602975563CC27944640AC607CD107AE10923D9EF7A73C643E166BE5EBEAFA34B1AC553E2", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "1FA62E331EDBC21C394792D2AB1100A7B432B013DF3F6FF4F99FCB33E0E1515F28890B3EDB6E7189B630448B515CE4F8622A954CFE545735AAEA5134FCCDB2BD", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "6CFF5C3BA86C69EA4B7376F31A9BCB4F74C1976089B2D9963DA2E5543E177769961764B3AA9B2FFCB6EF947B6887A226E8D7C93E00C5ED0C1834FF0D0C2E6DA6", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "0000000000000000000000000000000000000000000000000000000000000000123DDA8328AF9C23A94C1FEECFD123BA4FB73476F0D594DCB65C6425BD186051", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "00000000000000000000000000000000000000000000000000000000000000017615FBAF5AE28864013C099742DEADB4DBA87F11AC6754F93780D5A1837CF197", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "4A298DACAE57395A15D0795DDBFD1DCB564DA82B0F269BC70A74F8220429BA1D69E89B4C5564D00349106B8497785DD7D1D713A8AE82B32FA79D5F7FC407D39B", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEFFFFFC2F69E89B4C5564D00349106B8497785DD7D1D713A8AE82B32FA79D5F7FC407D39B", false},
      {"", "DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "6CFF5C3BA86C69EA4B7376F31A9BCB4F74C1976089B2D9963DA2E5543E177769FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141", false},
      {"", "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEFFFFFC30", "", "243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89", "6CFF5C3BA86C69EA4B7376F31A9BCB4F74C1976089B2D9963DA2E5543E17776969E89B4C5564D00349106B8497785DD7D1D713A8AE82B32FA79D5F7FC407D39B", false},
      {"0340034003400340034003400340034003400340034003400340034003400340", "778CAA53B4393AC467774D09497A87224BF9FAB6F6E68B23086497324D6FD117", "0000000000000000000000000000000000000000000000000000000000000000", "", "71535DB165ECD9FBBC046E5FFAEA61186BB6AD436732FCCC25291A55895464CF6069CE26BF03466228F19A3A62DB8A649F2D560FAC652827D1AF0574E427AB63", true},
      {"0340034003400340034003400340034003400340034003400340034003400340", "778CAA53B4393AC467774D09497A87224BF9FAB6F6E68B23086497324D6FD117", "0000000000000000000000000000000000000000000000000000000000000000", "11", "08A20A0AFEF64124649232E0693C583AB1B9934AE63B4C3511F3AE1134C6A303EA3173BFEA6683BD101FA5AA5DBC1996FE7CACFC5A577D33EC14564CEC2BACBF", true},
      {"0340034003400340034003400340034003400340034003400340034003400340", "778CAA53B4393AC467774D09497A87224BF9FAB6F6E68B23086497324D6FD117", "0000000000000000000000000000000000000000000000000000000000000000", "0102030405060708090A0B0C0D0E0F1011", "5130F39A4059B43BC7CAC09A19ECE52B5D8699D1A71E3C52DA9AFDB6B50AC370C4A482B77BF960F8681540E25B6771ECE1E5A37FD80E5A51897C5566A97EA5A5", true},
      {"0340034003400340034003400340034003400340034003400340034003400340", "778CAA53B4393AC467774D09497A87224BF9FAB6F6E68B23086497324D6FD117", "0000000000000000000000000000000000000000000000000000000000000000", "99999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999", "403B12B0D8555A344175EA7EC746566303321E5DBFA8BE6F091635163ECA79A8585ED3E3170807E7C03B720FC54C7B23897FCBA0E9D0B4A06894CFD249F22367", true},
  };
  int signedOk = 0, checkedOk = 0, n = 0;
  for (const V& v : vs) {
    n++;
    auto pk = unhex(v.pk), msg = unhex(v.msg), sig = unhex(v.sig);
    if (*v.sk) {
      auto sk = unhex(v.sk), aux = unhex(v.aux);
      uint8_t pub[32], out[64];
      bool ok = schnorrPubkey(sk.data(), pub) && std::vector<uint8_t>(pub, pub + 32) == pk &&
                schnorrSign(sk.data(), msg.data(), msg.size(), aux.data(), out) && std::vector<uint8_t>(out, out + 64) == sig;
      if (ok) signedOk++;
      else std::printf("  BIP-340 vector %d: signing differs\n", n - 1);
    }
    bool verdict = pk.size() == 32 && sig.size() == 64 && schnorrVerify(pk.data(), msg.data(), msg.size(), sig.data());
    if (verdict == v.valid) checkedOk++;
    else std::printf("  BIP-340 vector %d: checking says %d\n", n - 1, verdict);
  }
  CHECK(signedOk == 8);
  CHECK(checkedOk == n);
  CHECK(n == 19);

  // event ids: SHA-256 of [0,pubkey,created_at,kind,tags,content] with NIP-01's escaping (the value is Python's
  // json.dumps of the same list with separators=(',', ':'), ensure_ascii=False)
  CHECK(nostrEscape("he said \"hi\"\n") == "\"he said \\\"hi\\\"\\n\"");
  CHECK(nostrEventId(std::string(64, 'a'), 1700000000, 25463, "[[\"t\",\"0123\"]]", "he said \"hi\"\n") ==
        "c83f54c03af595d4a22a2d4bff2bd33d7123ada77c075b2e4d0e07334cdd01a2");
  // a whole event: its id matches its fields, and its signature checks against its pubkey
  uint8_t secret[32];
  for (int i = 0; i < 32; i++) secret[i] = (uint8_t)(i + 1);
  NostrKey key(secret);
  CHECK(key.ok());
  bool ok = false;
  const Json ev = Json::parse(key.event(kNostrKind, "[[\"t\",\"abc\"]]", "aGVsbG8=", 1765000000), &ok);
  CHECK(ok);
  CHECK(ev["pubkey"].str() == key.pubkeyHex());
  CHECK(ev["kind"].i() == kNostrKind && ev["created_at"].num() == 1765000000.0);
  CHECK(ev["tags"][0][0].str() == "t" && ev["tags"][0][1].str() == "abc" && ev["content"].str() == "aGVsbG8=");
  std::string id = nostrEventId(key.pubkeyHex(), 1765000000, kNostrKind, "[[\"t\",\"abc\"]]", "aGVsbG8=");
  CHECK(ev["id"].str() == id);
  auto idb = unhex(id), pk = unhex(key.pubkeyHex()), sg = unhex(ev["sig"].str());
  CHECK(sg.size() == 64 && schnorrVerify(pk.data(), idb.data(), 32, sg.data()));
  sg[5] ^= 1;
  CHECK(!schnorrVerify(pk.data(), idb.data(), 32, sg.data()));
  // two fresh keys differ; the topic tag is fixed per topic and says nothing of it
  NostrKey a, b;
  CHECK(a.ok() && b.ok() && a.pubkeyHex() != b.pubkeyHex() && a.pubkeyHex().size() == 64);
  CHECK(nostrTopicTag("room1") == nostrTopicTag("room1") && nostrTopicTag("room1") != nostrTopicTag("room1/x"));
  CHECK(nostrTopicTag("room1").size() == 32 && nostrTopicTag("room1").find("room") == std::string::npos);

  // WebSocket addresses
  WsUrl u;
  CHECK(u.parse("wss://relay.example.org") && u.tls && u.host == "relay.example.org" && u.port == 443 && u.path == "/");
  CHECK(u.parse("ws://127.0.0.1:7447/x?y=1") && !u.tls && u.host == "127.0.0.1" && u.port == 7447 && u.path == "/x?y=1");
  CHECK(u.parse("wss://[::1]:8443/") && u.host == "::1" && u.port == 8443);
  CHECK(!u.parse("https://relay.example.org") && !u.parse("wss://") && !u.parse("wss://h:0"));

  // the servers in use: the public ones, or the ones the environment names
  auto has = [](const std::vector<SignalServer>& v, SignalServer::Kind k) {
    for (auto& s : v) if (s.kind == k) return true;
    return false;
  };
  const char* oldN = std::getenv("TRIVOX_NOSTR");
  const char* oldM = std::getenv("TRIVOX_MQTT");
  std::string keepN = oldN ? oldN : "", keepM = oldM ? oldM : "";
#ifdef _WIN32
  auto setenv = [](const char* k, const char* v, int) { return _putenv_s(k, v); };
  auto unsetenv = [](const char* k) { return _putenv_s(k, ""); };
#endif
  unsetenv("TRIVOX_NOSTR");
  unsetenv("TRIVOX_MQTT");
  auto def = Signal::servers();
  CHECK(has(def, SignalServer::Nostr) && has(def, SignalServer::Mqtt));
  bool allSecure = true;
  for (auto& s : def) allSecure = allSecure && s.tls && (s.kind != SignalServer::Nostr || s.address.rfind("wss://", 0) == 0);
  CHECK(allSecure);
  setenv("TRIVOX_NOSTR", "wss://localhost:7447", 1);
  setenv("TRIVOX_MQTT", "none", 1);
  auto t1 = Signal::servers();
  CHECK(t1.size() == 1 && t1[0].kind == SignalServer::Nostr && t1[0].address == "wss://localhost:7447");
  setenv("TRIVOX_NOSTR", "none", 1);
  setenv("TRIVOX_MQTT", "127.0.0.1:1883,mqtts://b.example:8886", 1);
  auto t2 = Signal::servers();
  CHECK(t2.size() == 2 && t2[0].address == "127.0.0.1:1883" && !t2[0].tls && t2[1].address == "b.example:8886" && t2[1].tls);
  if (oldN) setenv("TRIVOX_NOSTR", keepN.c_str(), 1); else unsetenv("TRIVOX_NOSTR");
  if (oldM) setenv("TRIVOX_MQTT", keepM.c_str(), 1); else unsetenv("TRIVOX_MQTT");
}

// Direct connections: STUN packets, the router's forwarded port as an ICE candidate, the advice when two networks
// can't meet, and two peers that find each other through nothing but a forwarded-port candidate.
// the direct link's encryption (net/crypto.h LinkCipher)
static void testLinkCipher() {
  uint8_t room[32], other[32];
  for (int i = 0; i < 32; i++) { room[i] = (uint8_t)i; other[i] = (uint8_t)(i + 1); }
  std::string a = "v=0\r\na=ice-ufrag:abcd\r\na=ice-pwd:0123456789abcdefghijkl\r\n";
  std::string b = "v=0\r\na=ice-ufrag:wxyz\r\na=ice-pwd:zyxwvutsrqponmlkjihgfe\r\n";
  LinkCipher A, B, C;
  CHECK(!A.ready() && A.setKeys(room, a, b) && B.setKeys(room, b, a) && A.ready());
  CHECK(!C.setKeys(room, a, "v=0\r\na=ice-ufrag:x\r\n"));  // no credentials: no link
  uint8_t ka[32], kb[32];
  CHECK(LinkCipher::directionKey(room, a, b, ka) && LinkCipher::directionKey(room, b, a, kb) && memcmp(ka, kb, 32) != 0);
  const char* text = "hello from A";
  size_t n = strlen(text);
  uint8_t box[64];
  size_t m = A.seal(1, (const uint8_t*)text, n, box);
  CHECK(m == n + LinkCipher::kOverhead && memcmp(box + 9, text, n) != 0);  // not readable on the way
  uint8_t type = 9;
  std::vector<uint8_t> plain;
  CHECK(B.open(box, m, type, plain) && type == 1 && std::string(plain.begin(), plain.end()) == text);
  CHECK(!B.open(box, m, type, plain));        // the same datagram again (a replay)
  CHECK(!A.open(box, m, type, plain));        // A's own key for the other direction does not open it
  uint8_t box2[64];
  size_t m2 = A.seal(0, (const uint8_t*)text, n, box2);
  box2[0] = 1;                                // the type is authenticated
  CHECK(!B.open(box2, m2, type, plain));
  box2[0] = 0;
  box2[12] ^= 1;                              // so is every byte of the message
  CHECK(!B.open(box2, m2, type, plain));
  box2[12] ^= 1;
  CHECK(B.open(box2, m2, type, plain) && type == 0);
  // another room's key: nothing gets through
  LinkCipher D;
  D.setKeys(other, b, a);
  uint8_t box3[64];
  size_t m3 = A.seal(1, (const uint8_t*)text, n, box3);
  CHECK(!D.open(box3, m3, type, plain));
  CHECK(B.open(box3, m3, type, plain));
  // late arrivals inside the window are taken once; very old ones are not
  std::vector<std::vector<uint8_t>> sent;
  for (int i = 0; i < 80; i++) {
    std::vector<uint8_t> d(n + LinkCipher::kOverhead);
    d.resize(A.seal(2, nullptr, 0, d.data()));
    sent.push_back(d);
  }
  CHECK(B.open(sent[79].data(), sent[79].size(), type, plain) && type == 2 && plain.empty());
  CHECK(B.open(sent[40].data(), sent[40].size(), type, plain));   // 39 behind: still in the window
  CHECK(!B.open(sent[40].data(), sent[40].size(), type, plain));  // but only once
  CHECK(!B.open(sent[5].data(), sent[5].size(), type, plain));    // 74 behind: refused
  CHECK(!B.open(box, 8, type, plain));                            // too short
  // keys are set once per connection: setting them again would reuse the counters (the nonces) under the same key
  CHECK(!A.setKeys(room, a, b));
  m = A.seal(1, (const uint8_t*)text, n, box);
  CHECK(B.open(box, m, type, plain));
}

static void testDirect() {
  // a binding request, and the answer a server gives (XOR-MAPPED-ADDRESS, RFC 5389 section 15.2)
  uint8_t tx[12];
  for (int i = 0; i < 12; i++) tx[i] = (uint8_t)(0xA0 + i);
  auto req = stunRequest(tx);
  CHECK(req.size() == 20 && req[0] == 0 && req[1] == 1 && req[4] == 0x21 && req[5] == 0x12 && req[6] == 0xA4 &&
        req[7] == 0x42 && std::memcmp(req.data() + 8, tx, 12) == 0);
  auto answer = [&](const uint8_t* t, std::vector<uint8_t> attr) {
    std::vector<uint8_t> a = {0x01, 0x01, 0, (uint8_t)attr.size(), 0x21, 0x12, 0xA4, 0x42};
    a.insert(a.end(), t, t + 12);
    a.insert(a.end(), attr.begin(), attr.end());
    return a;
  };
  // 203.0.113.7:40000 -> port ^ 0x2112, address ^ 0x2112A442
  std::vector<uint8_t> x4 = {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, (uint8_t)((40000 ^ 0x2112) >> 8), (uint8_t)((40000 ^ 0x2112) & 255),
                             203 ^ 0x21, 0 ^ 0x12, 113 ^ 0xA4, 7 ^ 0x42};
  auto a4 = answer(tx, x4);
  CHECK(stunMappedAddress(a4.data(), a4.size(), tx) == "203.0.113.7:40000");
  uint8_t other[12] = {0};
  CHECK(stunMappedAddress(a4.data(), a4.size(), other).empty());  // someone else's answer
  CHECK(stunMappedAddress(a4.data(), 19, tx).empty());              // cut short
  // IPv6 2001:db8::1 port 50000: the address is XORed with the magic cookie and then the transaction id
  uint8_t ip6[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
  const uint8_t key[16] = {0x21, 0x12, 0xA4, 0x42, tx[0], tx[1], tx[2], tx[3], tx[4], tx[5], tx[6], tx[7], tx[8], tx[9], tx[10], tx[11]};
  std::vector<uint8_t> x6 = {0x00, 0x20, 0x00, 0x14, 0x00, 0x02, (uint8_t)((50000 ^ 0x2112) >> 8), (uint8_t)((50000 ^ 0x2112) & 255)};
  for (int i = 0; i < 16; i++) x6.push_back(ip6[i] ^ key[i]);
  auto a6 = answer(tx, x6);
  std::string m6 = stunMappedAddress(a6.data(), a6.size(), tx);
  CHECK(m6 == "[2001:db8::1]:50000");
  if (m6 != "[2001:db8::1]:50000") std::printf("  ipv6 mapped address: %s\n", m6.c_str());
  auto six = [](std::initializer_list<int> gs) {
    uint8_t b[16] = {0};
    int i = 0;
    for (int v : gs) { b[i++] = (uint8_t)(v >> 8); b[i++] = (uint8_t)v; }
    return ipv6Text(b);
  };
  CHECK(six({0, 0, 0, 0, 0, 0, 0, 1}) == "::1");
  CHECK(six({0x2001, 0xdb8, 0, 0, 1, 0, 0, 1}) == "2001:db8::1:0:0:1");  // the first of two equal runs
  CHECK(six({0x2001, 0xdb8, 0, 1, 1, 1, 1, 1}) == "2001:db8:0:1:1:1:1:1");  // one zero group stays
  CHECK(six({0xfe80, 0, 0, 0, 0, 0, 0, 0}) == "fe80::");
  CHECK(six({0, 0, 0, 0, 0, 0, 0, 0}) == "::");

  // the port ICE listens on, and the candidate for the router's forwarded port
  std::string sdp = "a=ice-ufrag:abcd\r\na=ice-pwd:0123456789abcdef012345\r\n"
                    "a=candidate:1 1 UDP 2122317823 2001:db8::5 51234 typ host\r\n"
                    "a=candidate:2 1 UDP 2122317823 192.168.1.20 51234 typ host\r\n"
                    "a=candidate:3 1 UDP 1686052607 198.51.100.4 61000 typ srflx raddr 0.0.0.0 rport 0\r\n";
  CHECK(Peer::hostPort(sdp) == 51234);
  CHECK(Peer::hostPort("a=candidate:3 1 UDP 1 198.51.100.4 61000 typ srflx raddr 0.0.0.0 rport 0\r\n") == 0);
  std::string mc = Peer::mappedCandidate("203.0.113.9", 51234);
  CHECK(mc == "a=candidate:tvxmap 1 UDP 1862270975 203.0.113.9 51234 typ srflx raddr 0.0.0.0 rport 0");

  // what a visitor reads when the connection fails (bytes as natByte() makes them: 0x80 known, low bits the mapping)
  const uint8_t strict = 0x80 | NatReport::Strict, moderate = 0x80 | NatReport::Moderate, forwarded = 0x80 | 0x20 | NatReport::Strict;
  CHECK(connectFailure(strict, strict).find("both strict") != std::string::npos);
  CHECK(connectFailure(strict, moderate).find("Your network is strict") != std::string::npos);
  CHECK(connectFailure(moderate, strict).find("The host's network is strict") != std::string::npos);
  CHECK(connectFailure(strict, forwarded).find("Your network is strict") != std::string::npos);  // the host's router forwards
  CHECK(connectFailure(0, 0).find("try another network") != std::string::npos);  // older versions say nothing

  // two peers on this machine, where the visitor knows the host only by a forwarded-port candidate (no STUN, no
  // router): the candidate's format works with libjuice, and a connection made through it carries messages
#ifdef _WIN32
  auto setenv = [](const char* k, const char* v, int) { return _putenv_s(k, v); };
#endif
  const char* oldS = std::getenv("TRIVOX_STUN");
  const char* oldP = std::getenv("TRIVOX_PORTMAP");
  std::string keepS = oldS ? oldS : "", keepP = oldP ? oldP : "";
  setenv("TRIVOX_STUN", "none", 1);
  setenv("TRIVOX_PORTMAP", "none", 1);
  auto host = std::make_shared<Peer>(), visitor = std::make_shared<Peer>();
  uint8_t room[32];
  randomBytes(room, 32);
  CHECK(host->start(room) && visitor->start(room));
  double t0 = now();
  while ((!host->gathered() || !visitor->gathered()) && now() - t0 < 5) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  auto onlyCandidate = [](const std::string& d, const std::string& cand) {
    std::string out;
    for (auto& line : strSplit(d, '\n')) {
      std::string l = strTrim(line);
      if (l.empty() || l.rfind("a=candidate:", 0) == 0 || l == "a=end-of-candidates") continue;
      out += l + "\r\n";
    }
    if (!cand.empty()) out += cand + "\r\n";
    return out + "a=end-of-candidates\r\n";
  };
  std::string hd = host->localDescription();
  int hp = Peer::hostPort(hd);
  CHECK(hp > 0);
  // the visitor sees the host only at the "forwarded" address; the host learns the visitor from its checks
  CHECK(visitor->setRemote(onlyCandidate(hd, Peer::mappedCandidate("127.0.0.1", hp))));
  CHECK(host->setRemote(onlyCandidate(visitor->localDescription(), "")));
  PeerPump pump;
  pump.add(host);
  pump.add(visitor);
  t0 = now();
  while (!(host->connected() && visitor->connected()) && !host->failed() && !visitor->failed() && now() - t0 < 15)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(host->connected() && visitor->connected());
  std::vector<uint8_t> got;
  if (visitor->connected()) {
    visitor->send({'h', 'i'});
    t0 = now();
    while (!host->takeMessage(got) && now() - t0 < 5) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(got == std::vector<uint8_t>({'h', 'i'}));
  std::printf("  forwarded-port candidate: %s via %s\n", visitor->connected() ? "connected" : "FAILED", visitor->route().c_str());
  pump.stop();
#ifdef _WIN32
  auto unsetenv = [](const char* k) { return _putenv_s(k, ""); };
#endif
  if (oldS) setenv("TRIVOX_STUN", keepS.c_str(), 1); else unsetenv("TRIVOX_STUN");
  if (oldP) setenv("TRIVOX_PORTMAP", keepP.c_str(), 1); else unsetenv("TRIVOX_PORTMAP");
}

// trivox_tests --stop: signalling stops at once, even while its servers leave a connection hanging (a firewall that
// drops packets, or a server that never answers the handshake): leaving a game must not freeze the screen.
static int stopCheck() {
  Signal s;
  uint8_t key[32];
  randomBytes(key, 32);
  s.start(key);
  s.listen("stop-check");
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // (every link is mid-connection by now)
  int links = s.linkCount();
  double t0 = now();
  s.stop();
  double dt = now() - t0;
  std::printf("stopped %d links in %.2f s\n", links, dt);
  return dt < 1.0 ? 0 : 1;
}

// trivox_tests --nat: this machine's network as the game sees it (STUN), and the router's port forwarding: a
// search, then a port mapped and given back. Servers and router come from TRIVOX_STUN, TRIVOX_UPNP and
// TRIVOX_NATPMP when set (tests/nat_check.sh points them at stand-ins).
static int natCheck() {
  NatReport r = probeNat(3000);
  std::printf("nat: %s udp=%d ipv6=%d public=%s answered=%d of %d\n", natName(r.mapping), r.udp, r.ipv6,
              r.publicAddress.c_str(), r.answered, r.asked);
  PortMapper& pm = PortMapper::get();
  std::mutex mu;
  std::condition_variable cv;
  bool done = false;
  PortMap got;
  pm.map(43210, [&](const PortMap& m) {
    std::lock_guard<std::mutex> l(mu);
    got = m;
    done = true;
    cv.notify_all();
  });
  {
    std::unique_lock<std::mutex> l(mu);
    cv.wait_for(l, std::chrono::seconds(15), [&] { return done; });
  }
  PortMapper::Status st = pm.status();
  std::printf("router: %s %s%s\n", st.method.empty() ? "none" : st.method.c_str(), st.externalIp.c_str(),
              st.behindAnotherNat ? " (behind another NAT)" : "");
  if (got.ok) std::printf("mapped: %d -> %s:%d by %s for %s\n", got.localPort, got.externalIp.c_str(), got.externalPort, got.method.c_str(), got.lanIp.c_str());
  else std::printf("mapped: no\n");
  pm.unmap(43210);
  pm.shutdown();  // (waits for the unmapping)
  std::printf("done\n");
  return 0;
}

// trivox_tests --net [--need N]: a note there and back through each signalling server on its own (two sessions,
// as a host and a visitor would be), with the time it took. The servers are the public ones, or the ones that
// TRIVOX_NOSTR / TRIVOX_MQTT name. Fails if fewer than N answer (all of them by default).
static int netCheck(int argc, char** argv) {
  int need = -1;
  for (int i = 2; i + 1 < argc; i++)
    if (std::string(argv[i]) == "--need") need = std::atoi(argv[i + 1]);
  auto servers = Signal::servers();
  if (need < 0) need = (int)servers.size();
  std::printf("trusted root certificates: %d\n", tlsTrustedRoots());
  struct Pair {
    SignalServer s;
    std::unique_ptr<Signal> a, b;
    double sent = 0, rtt = -1, lastSend = 0;
    bool answered = false;
  };
  std::vector<Pair> ps;
  uint8_t key[32];
  randomBytes(key, 32);
  std::string topic = "check-" + randomHex(8);
  for (auto& s : servers) {
    Pair p;
    p.s = s;
    p.a = std::make_unique<Signal>();
    p.b = std::make_unique<Signal>();
    p.a->start(key, {s});
    p.b->start(key, {s});
    p.a->listen(topic + "/a");
    p.b->listen(topic + "/b");
    ps.push_back(std::move(p));
  }
  double t0 = now();
  while (now() - t0 < 25) {
    bool all = true;
    for (auto& p : ps) {
      if (p.rtt >= 0) continue;
      all = false;
      // ask again now and then: the other side may not have been listening yet
      if (p.a->connectedCount() && p.b->connectedCount() && now() - p.lastSend > 2) {
        if (p.sent == 0) p.sent = now();
        p.a->send(topic + "/b", {'p', 'i', 'n', 'g'});
        p.lastSend = now();
      }
      for (auto& m : p.b->poll())
        if (m.second == std::vector<uint8_t>{'p', 'i', 'n', 'g'}) p.b->send(topic + "/a", {'p', 'o', 'n', 'g'});
      for (auto& m : p.a->poll())
        if (m.second == std::vector<uint8_t>{'p', 'o', 'n', 'g'}) p.rtt = now() - p.lastSend;
    }
    if (all) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  int good = 0;
  for (auto& p : ps) {
    if (p.rtt >= 0) {
      good++;
      std::printf("ok    %-40s %5.2f s there and back\n", p.s.label().c_str(), p.rtt);
    } else {
      std::string why = p.a->states()[0].problem;
      if (why.empty()) why = p.b->states()[0].problem;
      if (why.empty()) why = p.a->connectedCount() ? "connected, but the note never came back" : "no connection";
      std::printf("FAIL  %-40s %s\n", p.s.label().c_str(), why.c_str());
    }
  }
  for (auto& p : ps) { p.a->stop(); p.b->stop(); }
  std::printf("%d of %zu servers work (need %d)\n", good, ps.size(), need);
  return good >= need ? 0 : 1;
}

// --imgdiff a.png b.png [sheet.png]: how much two pictures of the same size differ, small detail aside (both are
// averaged over blocks of 8 x 8 pixels first): the mean difference of the blocks (0..255) and the share of blocks
// that differ clearly (by more than 16). The sheet shows the two side by side. (tests/lodcompare.sh: distant terrain
// beside the real voxels of the same view.)
static int imgDiff(const char* pa, const char* pb, const char* sheet) {
  int wa = 0, ha = 0, wb = 0, hb = 0, n = 0;
  unsigned char* a = stbi_load(pa, &wa, &ha, &n, 3);
  unsigned char* b = stbi_load(pb, &wb, &hb, &n, 3);
  if (!a || !b || wa != wb || ha != hb) {
    std::printf("imgdiff: cannot read both pictures, or their sizes differ (%s, %s)\n", pa, pb);
    return 1;
  }
  const int B = 8, bw = wa / B, bh = ha / B;
  double sum = 0;
  int changed = 0;
  for (int by = 0; by < bh; by++)
    for (int bx = 0; bx < bw; bx++) {
      double d = 0;
      for (int k = 0; k < 3; k++) {
        int sa = 0, sb = 0;
        for (int y = 0; y < B; y++)
          for (int x = 0; x < B; x++) {
            const size_t i = ((size_t)(by * B + y) * wa + bx * B + x) * 3 + k;
            sa += a[i];
            sb += b[i];
          }
        d += std::fabs(sa - sb) / (B * B);
      }
      d /= 3;
      sum += d;
      changed += d > 16;
    }
  std::printf("imgdiff: mean difference %.2f, %.1f%% of the picture differs clearly\n", sum / std::max(1, bw * bh),
              100.0 * changed / std::max(1, bw * bh));
  if (sheet) {
    const int gap = 8, W = wa * 2 + gap;
    std::vector<unsigned char> out((size_t)W * ha * 3, 255);
    for (int y = 0; y < ha; y++) {
      memcpy(&out[(size_t)y * W * 3], &a[(size_t)y * wa * 3], (size_t)wa * 3);
      memcpy(&out[((size_t)y * W + wa + gap) * 3], &b[(size_t)y * wa * 3], (size_t)wa * 3);
    }
    if (!stbi_write_png(sheet, W, ha, 3, out.data(), W * 3)) std::printf("imgdiff: cannot write %s\n", sheet);
  }
  stbi_image_free(a);
  stbi_image_free(b);
  return 0;
}

#include "arch_tests.h"
#include "build_tests.h"
#include "stroke_tests.h"
#include "truder_tests.h"
#include "carve_tests.h"

int main(int argc, char** argv) {
  if (argc >= 4 && std::string(argv[1]) == "--imgdiff") return imgDiff(argv[2], argv[3], argc > 4 ? argv[4] : nullptr);
  if (argc >= 2 && std::string(argv[1]) == "--net") return netCheck(argc, argv);
  if (argc >= 2 && std::string(argv[1]) == "--nat") return natCheck();
  if (argc >= 2 && std::string(argv[1]) == "--stop") return stopCheck();
  testResolutionAuto();
  std::string tmp = "trivox_test_data";
  removeTree(tmp);
  makeDirs(tmp);
  g_jobs.start(3);
  testPalette();
  testRotations();
  testPaint();
  testJson();
  testSettings(tmp);
  testNostr();
  testLinkCipher();
  testDirect();
  Content c;
  testContent(c, tmp);
  const char* only = std::getenv("TRIVOX_TEST_ONLY");  // (one group while working on it: commands)
  if (c.ok && argc == 3 && std::string(argv[1]) == "--docs") {  // the docs' reference, made again (see cmd/docs.h)
    std::string doc;
    bool ok = readTextFile(argv[2], doc);
    std::string made = ok ? cmd::withReference(doc, c.reg) : "";
    if (made.empty() || !writeTextFile(argv[2], made)) {
      std::printf("could not make the reference of %s (are the markers there?)\n", argv[2]);
      return 1;
    }
    std::printf("wrote %s\n", argv[2]);
    g_jobs.stop();
    removeTree(tmp);
    return 0;
  }
  if (c.ok && only && std::string(only) == "parse") {  // (debugging: how a line parses)
    const char* line = std::getenv("TRIVOX_PARSE");
    cmd::ScriptP sc = cmd::parse(c.reg, line ? line : "");
    static const char* kNames[] = {"Num", "Var", "Bin", "Neg", "Call", "Prop", "Count", "Dist", "Word", "Str", "Coords", "Coord",
                                   "Named", "PlayerPos", "Offset", "Side", "AreaPoint", "FilterPos", "Box", "Sel", "Sphere", "Cube",
                                   "Cyl", "Chunk", "Column", "Connected", "Structure", "Matching", "Union", "Except", "ExceptFilter",
                                   "Intersect", "PosArea", "FTex", "FModel", "FBoth", "FProp", "FNot", "FOr", "Block", "Air", "PMe",
                                   "PName", "PAll", "POthers", "PNearest", "PWithin", "Group", "Cmp", "Is", "ThereIs", "And", "Or",
                                   "Not", "TimeIs", "PlayerIs", "Bool"};
    std::function<void(const cmd::NodeP&, int)> dump = [&](const cmd::NodeP& n, int depth) {
      if (!n) return;
      std::printf("%*s%s pos=%d len=%d num=%g s='%s' unit='%s' a=%d b=%d v=(%d %d %d)\n", depth * 2 + 4, "",
                  (size_t)n->k < sizeof(kNames) / sizeof(kNames[0]) ? kNames[(size_t)n->k] : "?", n->pos, n->len, n->num, n->s.c_str(),
                  n->unit.c_str(), n->a, n->b, n->v.x, n->v.y, n->v.z);
      for (auto& k : n->kids) dump(k, depth + 1);
    };
    for (auto& st : sc->stmts) {
      std::printf("stmt [%s] verb=%s sep=%s pos=%d len=%d phrases=%zu obj=%d\n", st->cmd ? st->cmd->name().c_str() : "-",
                  st->verb.c_str(), st->sep.c_str(), st->pos, st->len, st->phrases.size(), st->object ? (int)st->object->k : -1);
      if (st->object) { std::printf("  object:\n"); dump(st->object, 1); }
      for (auto& ph : st->phrases) {
        std::printf("  phrase %d (%s):\n", ph.first, st->cmd && ph.first < (int)st->cmd->phrases.size() ? st->cmd->phrases[(size_t)ph.first].name().c_str() : "?");
        dump(ph.second, 1);
      }
    }
    for (auto& d : sc->diags) std::printf("diag %s at %d: %s\n", d.error ? "error" : "note", d.pos, d.msg.c_str());
  } else if (c.ok && only && std::string(only) == "complete") {  // (debugging: suggestions at the end of a line)
    const char* line = std::getenv("TRIVOX_PARSE");
    std::string src = line ? line : "";
    cmd::ScriptP sc = cmd::parse(c.reg, src);
    cmd::CompleteCtx cx;
    cx.players = {"bob"};
    cx.variables = {"h"};
    cmd::Completion co = cmd::complete(*sc, c.reg, (int)src.size(), cx, 12);
    std::printf("word [%d,%d) typed '%s'\nghost '%s'\nhint%s '%s'\n", co.from, co.to, co.typed.c_str(), co.ghost.c_str(),
                co.hintError ? " (error)" : "", co.hint.c_str());
    for (auto& it : co.items) std::printf("  %5d %-24s %s\n", it.score, it.text.c_str(), it.desc.c_str());
    for (auto& e : sc->expects) std::printf("expect at %d kinds %x words %zu\n", e.pos, e.kinds, e.words.size());
  } else if (c.ok && only && std::string(only) == "commands") {
    testCommands(c, tmp);
  } else if (c.ok && only && std::string(only) == "arch") {  // (buildings: the test land, today's builder timed)
    testArchLand(c, tmp);
  } else if (c.ok && only && std::string(only) == "colours") {  // (colours on blocks; the commands' too: commands)
    testPaintBlocks(c, tmp);
    testModColours(c);
  } else if (c.ok && only && std::string(only) == "big") {  // (blocks bigger than a voxel; the layer budget)
    testBigBlocks(c, tmp);
    testSweeps(c);
    testSlopes(c);
  } else if (c.ok && only && std::string(only) == "arches") {  // (the self-building arches: shapes, building)
    testArches(c);
  } else if (c.ok && only && std::string(only) == "columns") {  // (models of many polygons; the self-building columns)
    testPolyTrees(c);
    testColumns(c);
  } else if (c.ok && only && std::string(only) == "mouldings") {  // (the self-building mouldings)
    testProfiles(c);
  } else if (c.ok && only && std::string(only) == "framed") {  // (arches, columns, mouldings turned and sized)
    testFramed(c);
  } else if (c.ok && only && std::string(only) == "shaper") {  // (the build tools' core: moves, stamps, repeats, limits)
    testShaper(c);
  } else if (c.ok && only && std::string(only) == "strokes") {  // (shapes drawn by hand: stepped, smooth, extra points)
    testStrokes(c);
  } else if (only && std::string(only) == "truder") {  // (Face: the face aimed at, its parts, push and pull)
    testTruder();
  } else if (c.ok && only && std::string(only) == "carve") {  // (carved models: any block cut by any solid)
    testCarve(c);
  } else if (only && std::string(only) == "select") {  // (Select: joined blocks, sides, a floating copy's moves)
    testSelect();
  } else if (c.ok && only && std::string(only) == "buildundo") {  // (undo by hand: one step per action, per player)
    testBuildUndo(c, tmp);
  } else if (c.ok && only && std::string(only) == "climb") {  // (ladders: climbing them, the houses' ladders)
    testClimb(c, tmp);
  } else if (c.ok && only && std::string(only) == "docs") {
    testDocs(c, tmp);
  } else if (c.ok && only && std::string(only) == "worldgen") {
    testWorldgen(c);
    testWorldgenGolden(c);
  } else if (c.ok && only && std::string(only) == "streaming") {
    testStreaming(c, tmp);
  } else if (c.ok && only && std::string(only) == "lod") {
    testLod(c, tmp);
    testLodExact(c, tmp);
    testLodFidelity(c);
    lodCrowns(c, false);
    lodTruths(c, false);
  } else if (c.ok && only && std::string(only) == "lodscenes") {  // (working on distant terrain: every scene, six views)
    lodScenes(c);
  } else if (c.ok && only && std::string(only) == "lodtime") {  // (what making it costs, per level)
    lodTimes(c);
  } else if (c.ok && only && std::string(only) == "lodexact") {  // (what tiles made from the real voxels cost)
    lodExactTimes(c);
  } else if (c.ok && only && std::string(only) == "crowns") {  // (far trees as boxes against grown trees)
    lodCrowns(c, true);
  } else if (c.ok && only && std::string(only) == "lodtruth") {  // (trees and houses at their places, per scene)
    lodTruths(c, true);
  } else if (c.ok) {
    testWorldgen(c);
    testWorldgenGolden(c);
  testGenSettings(c);
  testDecoVariants(c);
    testNoFloating(c);
    testTreeCost(c);
    testStreaming(c, tmp);
    testRetiredModels(c);
    testMaterials(c);
    testPaintBlocks(c, tmp);
    testSim(c, tmp);
    testBodies(c, tmp);
    testClimb(c, tmp);
    testBlasts(c, tmp);
    testModImport(c, tmp);
    testOcclusion(c);
    testLod(c, tmp);
    testLodExact(c, tmp);
    testLodFidelity(c);
    lodCrowns(c, false);
    lodTruths(c, false);
    testTransforms(c, tmp);
    testBigBlocks(c, tmp);
    testSweeps(c);
    testArches(c);
    testPolyTrees(c);
    testColumns(c);
    testProfiles(c);
    testFramed(c);
    testShaper(c);
    testStrokes(c);
    testTruder();
    testCarve(c);
    testSelect();
    testBuildUndo(c, tmp);
    testSlopes(c);
    testCommands(c, tmp);
    testArchLand(c, tmp);
    testDocs(c, tmp);
    testModColours(c);
    testSurfaces(c);
    testWorldGrid(c);
  }
  g_jobs.stop();
  removeTree(tmp);
  std::printf("%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
