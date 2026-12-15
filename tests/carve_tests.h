// ---------------------------------------------------------------- carving (src/build/carve.h)
// Carved models: names, exact volumes, closed surfaces, one model per recipe, turned and big blocks, sheets, liquids,
// what a block does kept. Included by tests.cpp after build_tests.h (it uses Content and CHECK).
#include <random>
#include "build/carve.h"

namespace carvetest {
using namespace build;

// the volume a model's polygons enclose (1/16 units cubed), measured from a point: a closed surface gives the same
// from anywhere
static double polyVolume(const std::vector<ModelPoly>& ps, D3 o = D3()) {
  double v = 0;
  for (const ModelPoly& p : ps)
    for (int i = 1; i + 1 < p.n; i++) {
      D3 a = D3(p.v[0]) - o, b = D3(p.v[i]) - o, c = D3(p.v[i + 1]) - o;
      v += dot(a, cross(b, c));
    }
  return v / 6.0;
}
static bool closed(const std::vector<ModelPoly>& ps) {
  double a = polyVolume(ps), b = polyVolume(ps, D3(97, -53, 31)), c = polyVolume(ps, D3(-40, 70, 120));
  return std::fabs(a - b) < 0.02 && std::fabs(a - c) < 0.02;
}
static double polyArea(const std::vector<ModelPoly>& ps) {
  double s = 0;
  for (const ModelPoly& p : ps)
    for (int i = 1; i + 1 < p.n; i++) s += 0.5 * length(cross(D3(p.v[i]) - D3(p.v[0]), D3(p.v[i + 1]) - D3(p.v[0])));
  return s;
}
static Cut ball(D3 c, double r, bool keep = false) {
  Cut k;
  k.kind = CutKind::Ball;
  k.keep = keep;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) k.m[i][j] = i == j ? r : 0;
  k.t = c;
  return k;
}
static Cut half(double y, bool keep = false) {  // (removes, or keeps, what lies below y)
  Cut k;
  k.kind = CutKind::Half;
  k.keep = keep;
  k.t = D3(0, y, 0);
  return k;
}
// where a point of a layer's model (1/16 units) lies in the world, for the layer in cell `cell`
static D3 worldOf(Registry& reg, const Layer& l, ivec3 cell, D3 p) {
  const Xform x = l.xf ? reg.xform(l.xf) : Xform();
  Affine A = layerAffine(l.rot, x);
  D3 b(A.m[0][0] * p.x + A.m[0][1] * p.y + A.m[0][2] * p.z + A.t.x, A.m[1][0] * p.x + A.m[1][1] * p.y + A.m[1][2] * p.z + A.t.y,
       A.m[2][0] * p.x + A.m[2][1] * p.y + A.m[2][2] * p.z + A.t.z);
  return D3(cell.x - x.piece[0], cell.y - x.piece[1], cell.z - x.piece[2]) + b * (1.0 / 16);
}
// a carved layer matches its cut: model points inside the carved model are those inside the old one and not in the
// cut (taken away) or in it (kept); points within `skip` voxels of the cut's surface (where its facets lie) are not
// asked. Gives the share that matched.
static double matches(Registry& reg, const Layer& before, int carved, ivec3 cell, const Cut& wc, double skip,
                      std::function<double(D3)> surfDist) {
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(0.05, 15.95);
  int n = 0, ok = 0;
  const ModelDef &m0 = reg.model(before.model), &m1 = reg.model(carved);
  for (int k = 0; k < 4000 && n < 600; k++) {
    D3 p(u(rng), u(rng), u(rng));
    D3 w = worldOf(reg, before, cell, p);
    if (surfDist(w) < skip) continue;
    bool want = pointInModel(m0, p.f()) && (insideCut(reg, wc, w) == wc.keep);
    bool got = pointInModel(m1, p.f());
    n++;
    ok += want == got;
  }
  return n ? (double)ok / n : 0;
}
}  // namespace carvetest

static void testCarve(Content& c) {
  using namespace carvetest;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  const uint32_t sStone = reg.simple(reg.modelFull, stone);
  const std::string fullName = reg.model(reg.modelFull).name;
  constexpr double kPi = 3.14159265358979323846;

  // ---- names: the same cut is the same name, read back as it was written
  {
    Cut a = ball(D3(3.25, -7.5, 100.015625), 6.5);
    a.steps = 40;
    Cut b;
    b.kind = CutKind::Prism;
    b.keep = true;
    b.sides = 6;
    b.top = 0.25;
    b.star = true;
    b.m[0][1] = 0.5;
    b.m[2][0] = -3;
    b.t = D3(1, 2, 3);
    Cut m;
    m.kind = CutKind::Model;
    m.model = "slab";
    m.t = D3(0, 8, 0);
    std::string n1 = carvedName(fullName, {a, b, m});
    std::string base;
    std::vector<Cut> cuts;
    CHECK(parseCarved(n1, base, cuts));
    CHECK(base == fullName && cuts.size() == 3);
    if (cuts.size() == 3) {
      CHECK(cuts[0].kind == CutKind::Ball && !cuts[0].keep && cuts[0].steps == 40);
      CHECK(cuts[1].kind == CutKind::Prism && cuts[1].keep && cuts[1].sides == 6 && cuts[1].star && cuts[1].top == 0.25);
      CHECK(cuts[2].kind == CutKind::Model && cuts[2].model == "slab");
      CHECK(carvedName(base, cuts) == n1);
    }
    CHECK(n1.find('~', n1.find("~c") + 1) == std::string::npos);  // (no twin mark in a recipe)
    CHECK(!parseCarved("stone", base, cuts) && !parseCarved(fullName + "~c-q@d1,1,1,0,0,0", base, cuts));
  }

  // ---- a model by its recipe: made once, closed, its volume exact
  {
    Cut s;  // the slab model as a cutter, where it stands: the lower half goes
    s.kind = CutKind::Model;
    s.model = "slab";
    const std::string n = carvedName(fullName, {s});
    const int id = reg.modelOrMake(n);
    CHECK(id >= 0);
    if (id >= 0) {
      const ModelDef& m = reg.model(id);
      CHECK(m.carvedOf == reg.modelFull && m.generated && m.hidden);
      CHECK(closed(m.polys));
      CHECK(std::fabs(polyVolume(m.polys) - 2048) < 0.5);
      CHECK(std::fabs(m.volume - 0.5f) < 0.01f);
      CHECK(!m.collision.empty());
      float lo = 16;
      for (const ModelBox& b : m.collision) lo = std::min(lo, b.a[1]);
      CHECK(std::fabs(lo - 8) < 0.01f);  // (nothing to stand on below its cut)
      CHECK(reg.modelOrMake(n) == id);
      for (int r = 0; r < 24; r++) CHECK(m.rotCollision[r].empty());
    }
    // a ball of radius 6 taken from the middle: the inscribed facets take a little less than the ball
    const std::string nb = carvedName(fullName, {ball(D3(8, 8, 8), 6)});
    const int ib = reg.modelOrMake(nb);
    CHECK(ib >= 0);
    if (ib >= 0) {
      const ModelDef& m = reg.model(ib);
      double want = 4096 - 4.0 / 3 * kPi * 216;
      double v = polyVolume(m.polys);
      CHECK(closed(m.polys));
      CHECK(v >= want - 0.5 && v < want * 1.03);
      bool smooth = false;
      for (const ModelPoly& p : m.polys) smooth = smooth || p.smooth;
      CHECK(smooth);  // (the round inside drawn smooth)
    }
    // kept: only the ball is left
    const int ik = reg.modelOrMake(carvedName(fullName, {ball(D3(8, 8, 8), 6, true)}));
    CHECK(ik >= 0);
    if (ik >= 0) {
      double v = polyVolume(reg.model(ik).polys), want = 4.0 / 3 * kPi * 216;
      CHECK(closed(reg.model(ik).polys) && v <= want && v > want * 0.97);
    }
  }

  // ---- several cuts in one block, all at once (the fast way for convex cutters): two balls overlapping, either
  // order; the same ball twice is the ball once; two boxes meeting face to face make one tunnel with no sheet left
  // between them; a ball kept with a smaller one taken from it is a shell
  {
    auto vol = [&](const std::vector<Cut>& cuts, double* area = nullptr) {
      const int id = reg.modelOrMake(carvedName(fullName, cuts));
      CHECK(id >= 0);
      if (id < 0) return -1.0;
      const ModelDef& m = reg.model(id);
      CHECK(closed(m.polys));
      if (area) *area = polyArea(m.polys);
      return polyVolume(m.polys);
    };
    const double r = 4.5, lens = kPi * (4 * r + 6) * (2 * r - 6) * (2 * r - 6) / 12;
    const double both = 2 * 4.0 / 3 * kPi * r * r * r - lens, want = 4096 - both;
    const double v1 = vol({ball(D3(5, 8, 8), r), ball(D3(11, 8, 8), r)}), v2 = vol({ball(D3(11, 8, 8), r), ball(D3(5, 8, 8), r)});
    CHECK(v1 >= want - 0.5 && v1 < want + both * 0.06);
    CHECK(std::fabs(v1 - v2) < 0.5);
    double a1 = 0, a2 = 0;
    const double once = vol({ball(D3(8, 8, 8), 6)}, &a1), twice = vol({ball(D3(8, 8, 8), 6), ball(D3(8, 8, 8), 6)}, &a2);
    CHECK(std::fabs(once - twice) < 0.5 && std::fabs(a1 - a2) < 0.5);  // (no face kept twice, none lost)
    auto box = [](D3 c, double h) {
      Cut k;
      k.kind = CutKind::Box;
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) k.m[i][j] = i == j ? h : 0;
      k.t = c;
      return k;
    };
    double at = 0;
    const double vt = vol({box(D3(4, 8, 8), 4), box(D3(12, 8, 8), 4)}, &at);
    CHECK(std::fabs(vt - 3072) < 0.5);
    CHECK(std::fabs(at - 1920) < 0.5);  // (the outside less the tunnel's ends, and its four walls: no sheet across it)
    const double shell = 4.0 / 3 * kPi * (343 - 27), vs = vol({ball(D3(8, 8, 8), 7, true), ball(D3(8, 8, 8), 3)});
    CHECK(vs > shell * 0.96 && vs < shell * 1.04);
  }

  // ---- a ball cut out of a block of stone, cell by cell: the cells together lose the ball's volume, every carved
  // cell is closed, cells it misses stay and cells wholly inside go
  {
    const D3 ctr(4.5, 4.5, 4.5);
    const double r = 3;
    Cut wc = ball(ctr, r);
    ivec3 lo, hi;
    cutCells(reg, wc, lo, hi);
    CHECK(lo == ivec3(1, 1, 1) && hi == ivec3(7, 7, 7));
    double left = 0;
    int carved = 0, gone = 0, kept = 0, open = 0;
    std::unordered_set<int> models;
    for (int z = 0; z < 9; z++)
      for (int y = 0; y < 9; y++)
        for (int x = 0; x < 9; x++) {
          uint32_t out = 0;
          std::string why;
          ivec3 cell(x, y, z);
          if (!carveState(reg, sStone, cell, wc, out, &why)) {
            kept++;
            left += 4096;
            continue;
          }
          if (!out) {
            gone++;
            continue;
          }
          carved++;
          const BlockState& s = reg.state(out);
          CHECK(s.n == 1);
          const ModelDef& m = reg.model(s.l[0].model);
          models.insert(s.l[0].model);
          if (!closed(m.polys)) open++;
          left += polyVolume(m.polys);
        }
    CHECK(open == 0);
    CHECK(gone > 0 && kept > 0 && carved > 0);
    double removed = 729 - left / 4096, want = 4.0 / 3 * kPi * r * r * r;
    std::printf("  carve: ball r3 out of 9^3: %d carved (%zu models), %d gone, %d kept; removed %.3f of %.3f\n", carved,
                models.size(), gone, kept, removed, want);
    CHECK(removed <= want + 0.01 && removed > want * 0.99);
    // the same again: the same models (nothing new made)
    const int before = reg.modelCount();
    uint32_t out = 0;
    CHECK(carveState(reg, sStone, ivec3(4, 1, 4), wc, out) && out && reg.modelCount() == before);
    // and the carved cell matches the ball inside it
    if (out) {
      Layer l0 = reg.state(sStone).l[0];
      auto dist = [&](D3 w) { return std::fabs(length(w - ctr) - r); };
      CHECK(matches(reg, l0, reg.state(out).l[0].model, ivec3(4, 1, 4), wc, 0.02, dist) > 0.999);
    }
  }

  // ---- two blocks that meet, turned 30 degrees (a build carved with): where they meet nothing is left between them,
  // no paper-thin wall (their numbers rounded to a 64th of a unit left one), and together they take two blocks
  {
    Cut a, b;
    const Layer l0 = reg.state(sStone).l[0];
    CHECK(layerCut(reg, l0, ivec3(0, 0, 0), a) && layerCut(reg, l0, ivec3(1, 0, 0), b));
    const Move mv = Move::turnAbout(D3(1, 0.5, 0.5), D3(0, 1, 0), 30).then(Move::by(D3(29.3, 20.25, 30.2)));
    a = movedCut(a, mv), b = movedCut(b, mv);
    cutSteps(a), cutSteps(b);
    const D3 mid = mv.apply(D3(1, 0.5, 0.5)), n = mv.turn(D3(1, 0, 0)), e = mv.turn(D3(0, 0, 1));
    ivec3 lo, hi, lo2, hi2;
    cutCells(reg, a, lo, hi);
    cutCells(reg, b, lo2, hi2);
    lo = ivec3(std::min(lo.x, lo2.x), std::min(lo.y, lo2.y), std::min(lo.z, lo2.z));
    hi = ivec3(std::max(hi.x, hi2.x), std::max(hi.y, hi2.y), std::max(hi.z, hi2.z));
    double removed = 0;
    int between = 0, open = 0;
    for (int z = lo.z; z <= hi.z; z++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int x = lo.x; x <= hi.x; x++) {
          const ivec3 cell(x, y, z);
          uint32_t s = sStone, out = 0;
          if (carveState(reg, s, cell, a, out)) s = out;
          if (s && carveState(reg, s, cell, b, out)) s = out;
          if (s == sStone) continue;
          if (!s) {
            removed += 1;
            continue;
          }
          const Layer& l = reg.state(s).l[0];
          const ModelDef& m = reg.model(l.model);
          if (!closed(m.polys)) open++;
          removed += 1 - polyVolume(m.polys) / 4096;
          for (const ModelPoly& p : m.polys) {  // (a polygon lying where the two meet, inside their shared face)
            bool on = true;
            for (int i = 0; i < p.n && on; i++) {
              const D3 w = worldOf(reg, l, cell, D3(p.v[i]));
              on = std::fabs(dot(n, w - mid)) < 0.02 && std::fabs(w.y - mid.y) < 0.48 && std::fabs(dot(e, w - mid)) < 0.48;
            }
            between += on;
          }
        }
    std::printf("  carve: two blocks turned 30 degrees: removed %.4f blocks, %d polygons between them\n", removed, between);
    CHECK(open == 0 && between == 0);
    CHECK(std::fabs(removed - 2) < 0.002);
  }

  // ---- one recipe, one model: a level cut through a row of cells
  {
    std::unordered_set<int> ids;
    for (int x = 0; x < 5; x++)
      for (int z = 0; z < 5; z++) {
        uint32_t out = 0;
        CHECK(carveState(reg, sStone, ivec3(x - 2, 10, z + 7), half(10.25), out) && out);
        if (out) ids.insert(reg.state(out).l[0].model);
      }
    CHECK(ids.size() == 1);
    if (ids.size() == 1) CHECK(std::fabs(polyVolume(reg.model(*ids.begin()).polys) - 0.75 * 4096) < 0.5);
    // a cut that misses changes nothing, a kept cut that misses leaves nothing
    uint32_t out = 0;
    CHECK(!carveState(reg, sStone, ivec3(0, 12, 0), half(10.25), out) && out == sStone);
    CHECK(carveState(reg, sStone, ivec3(0, 12, 0), half(10.25, true), out) && out == 0);
  }

  // ---- turned blocks: an orientation, and a free turn with a size and an offset
  {
    Layer l = reg.state(sStone).l[0];
    l.rot = 7;
    uint32_t sTurned = reg.internLayers(&l, 1);
    const ivec3 cell(3, 20, -4);
    Cut wc = ball(D3(3.9, 20.8, -3.7), 0.7);
    uint32_t out = 0;
    CHECK(carveState(reg, sTurned, cell, wc, out) && out);
    if (out) {
      auto dist = [&](D3 w) { return std::fabs(length(w - wc.t) - 0.7); };
      CHECK(matches(reg, l, reg.state(out).l[0].model, cell, wc, 0.01, dist) > 0.999);
      const LayerShape& sh = reg.shapeOf(reg.state(out).l[0]);
      CHECK(!sh.collision.empty());
    }
    Xform x;
    const double a = 30 * kPi / 180;
    D3 ax = normalize(D3(1, 1, 0));
    x.q[0] = (int16_t)std::lround(std::sin(a / 2) * ax.x * 32767);
    x.q[1] = (int16_t)std::lround(std::sin(a / 2) * ax.y * 32767);
    x.q[2] = 0;
    x.q[3] = (int16_t)std::lround(std::cos(a / 2) * 32767);
    x.setSz(24);
    x.off[0] = 3;
    Layer lx = reg.state(sStone).l[0];
    lx.xf = reg.internXform(x);
    uint32_t sx = reg.internLayers(&lx, 1);
    Cut h = half(cell.y + 0.6);
    CHECK(carveState(reg, sx, cell, h, out) && out);
    if (out) {
      auto dist = [&](D3 w) { return std::fabs(w.y - (cell.y + 0.6)); };
      CHECK(matches(reg, lx, reg.state(out).l[0].model, cell, h, 0.005, dist) > 0.999);
    }
  }

  // ---- a big block's pieces all become the same carved model
  {
    std::unordered_set<int> ids;
    const ivec3 O(10, 30, 10);
    Cut wc = ball(D3(O.x + 1, O.y + 1, O.z + 1), 0.8);
    for (int k = 0; k < 8; k++) {
      Xform x;
      x.setSz(32);
      x.off[0] = 8, x.off[2] = 8;
      x.piece[0] = (int8_t)(k & 1), x.piece[1] = (int8_t)((k >> 1) & 1), x.piece[2] = (int8_t)((k >> 2) & 1);
      Layer l = reg.state(sStone).l[0];
      l.xf = reg.internXform(x);
      uint32_t s = reg.internLayers(&l, 1), out = 0;
      CHECK(carveState(reg, s, O + ivec3(x.piece[0], x.piece[1], x.piece[2]), wc, out) && out);
      if (out) ids.insert(reg.state(out).l[0].model);
    }
    CHECK(ids.size() == 1);
    if (ids.size() == 1) {
      double v = polyVolume(reg.model(*ids.begin()).polys), want = 4096 - 4.0 / 3 * kPi * 6.4 * 6.4 * 6.4;
      CHECK(v >= want - 0.5 && v < want + 0.01 * 4096);
    }
  }

  // ---- the world: a big block's pieces change together, cells wholly inside go quickly
  {
    std::unordered_map<ivec3, uint32_t, IVec3Hash> w;
    auto get = [&](ivec3 p) {
      auto it = w.find(p);
      return it == w.end() ? 0u : it->second;
    };
    const ivec3 O(50, 30, 50);
    for (int k = 0; k < 8; k++) {
      Xform x;
      x.setSz(32);
      x.off[0] = 8, x.off[2] = 8;
      x.piece[0] = (int8_t)(k & 1), x.piece[1] = (int8_t)((k >> 1) & 1), x.piece[2] = (int8_t)((k >> 2) & 1);
      Layer l = reg.state(sStone).l[0];
      l.xf = reg.internXform(x);
      w[O + ivec3(x.piece[0], x.piece[1], x.piece[2])] = reg.internLayers(&l, 1);
    }
    std::vector<std::pair<ivec3, uint32_t>> out;
    std::string why;
    // a small ball at the block's lowest corner: in one cell's reach, but every piece is the same block
    CHECK(carveWorld(reg, get, ball(D3(O.x + 0.1, O.y + 0.1, O.z + 0.1), 0.3), ivec3(-1000, -1000, -1000),
                     ivec3(1000, 1000, 1000), 1000, out, &why));
    CHECK(out.size() == 8);
    std::unordered_set<int> ids;
    for (auto& e : out)
      if (e.second) ids.insert(reg.state(e.second).l[0].model);
    CHECK(ids.size() == 1);
    // a ball of radius 10 out of solid stone (how long it takes is the cloud's to time, never here)
    w.clear();
    for (int z = -11; z <= 11; z++)
      for (int y = -11; y <= 11; y++)
        for (int x = -11; x <= 11; x++) w[ivec3(x, y + 100, z)] = sStone;
    const int models0 = reg.modelCount();
    CHECK(carveWorld(reg, get, ball(D3(0.5, 100.5, 0.5), 10), ivec3(-1000, -1000, -1000), ivec3(1000, 1000, 1000), 100000,
                     out, &why));
    size_t gone = 0;
    for (auto& e : out) gone += e.second == 0;
    std::printf("  carve: ball r10 out of stone: %zu cells changed (%zu gone), %d new models\n", out.size(), gone,
                reg.modelCount() - models0);
    CHECK(out.size() > 4000 && gone > 3000);
    CHECK(!carveWorld(reg, get, ball(D3(0.5, 100.5, 0.5), 10), ivec3(-1000, -1000, -1000), ivec3(1000, 1000, 1000), 100,
                      out, &why) && out.empty() && !why.empty());
  }

  // ---- sheets (a plant): cut as surfaces, not as nothing
  {
    const int cross = reg.modelId("cross");
    const int grass = reg.textureId("grass");
    CHECK(cross >= 0);
    if (cross >= 0) {
      uint32_t s = reg.simple(cross, grass >= 0 ? grass : stone), out = 0;
      CHECK(carveState(reg, s, ivec3(0, 5, 0), half(5.5, true), out) && out);
      if (out) {
        double a0 = polyArea(reg.model(cross).polys), a1 = polyArea(reg.model(reg.state(out).l[0].model).polys);
        CHECK(std::fabs(a1 - a0 / 2) < 0.5);
      }
    }
  }

  // ---- liquids go by whole cells; what a block does stays with it
  {
    if (reg.texWater >= 0) {
      uint32_t w = reg.simple(reg.modelFull, reg.texWater), out = 0;
      CHECK(carveState(reg, w, ivec3(0, 0, 0), ball(D3(0.6, 0.5, 0.5), 0.3), out) && out == 0);
      CHECK(!carveState(reg, w, ivec3(0, 0, 0), ball(D3(0.9, 0.5, 0.5), 0.3), out) && out == w);
    }
    const int ladder = reg.modelId("ladder");
    CHECK(ladder >= 0);
    if (ladder >= 0) {
      Layer l = reg.state(sStone).l[0];
      l.model = (uint16_t)ladder;
      Xform x = reg.withNatural(ladder, Xform());
      l.xf = x.identity() ? 0 : reg.internXform(x);
      float ylo = 16, yhi = 0;
      for (const ModelBox& x : reg.model(ladder).boxes) ylo = std::min(ylo, x.a[1]), yhi = std::max(yhi, x.b[1]);
      const int nm = carveLayer(reg, l, ivec3(0, 0, 0), half((ylo + yhi) / 32.0, true));
      CHECK(nm >= 0 && nm != ladder);
      if (nm >= 0) {
        const ModelDef& m = reg.model(nm);
        CHECK(m.use == Use::Climb && m.natural == reg.model(ladder).natural && m.rule == reg.model(ladder).rule);
      }
    }
  }

  // ---- a block carved more often than kMaxCuts is left as it is, and says why
  {
    Layer l = reg.state(sStone).l[0];
    std::string why;
    for (int k = 0; k < kMaxCuts; k++) {
      int nm = carveLayer(reg, l, ivec3(0, 40, 0), ball(D3(0.1 + 0.1 * k, 40.1, 0.1), 0.05), &why);
      CHECK(nm >= 0 && nm != l.model);
      if (nm >= 0) l.model = (uint16_t)nm;
    }
    CHECK(why.empty());
    CHECK(carveLayer(reg, l, ivec3(0, 40, 0), ball(D3(0.5, 40.9, 0.9), 0.05), &why) == l.model && !why.empty());
    std::string base;
    std::vector<Cut> cuts;
    CHECK(parseCarved(reg.model(l.model).name, base, cuts) && cuts.size() == (size_t)kMaxCuts && base == fullName);
  }
  // ---- a dome's ball: its floor kept in its name, and it cuts only above it
  {
    Cut d = ball(D3(0.5, 60.5, 0.5), 3);
    d.low = 0.25;
    std::string base;
    std::vector<Cut> cuts;
    CHECK(parseCarved(carvedName(fullName, {d}), base, cuts) && cuts.size() == 1 && std::fabs(cuts[0].low - 0.25) < 1e-9);
    CHECK(insideCut(reg, d, D3(0.5, 62, 0.5)) && !insideCut(reg, d, D3(0.5, 61, 0.5)) && !insideCut(reg, d, D3(0.5, 59, 0.5)));
    Cut w = ball(D3(0.5, 60.5, 0.5), 3);
    CHECK(parseCarved(carvedName(fullName, {w}), base, cuts) && cuts[0].low == -1);
  }

  // ---- round shapes made exact (strokeSolid): whole stone cells trimmed to each keep the solid's volume (within 1 %,
  // the facets inside it), and every trimmed cell is closed
  {
    int open = 0;
    auto kept = [&](const Cut& solid0, const Cut* hole0) {
      Cut solid = solid0, hole;
      solid.keep = true;
      cutSteps(solid);
      if (hole0) {
        hole = *hole0;
        hole.keep = false;
        cutSteps(hole);
      }
      ivec3 lo, hi;
      cutCells(reg, solid, lo, hi);
      double v = 0;
      for (int z = lo.z; z <= hi.z; z++)
        for (int y = lo.y; y <= hi.y; y++)
          for (int x = lo.x; x <= hi.x; x++) {
            const ivec3 cell(x, y, z);
            uint32_t s = sStone, ns = 0;
            if (carveState(reg, s, cell, solid, ns)) s = ns;
            if (s && hole0 && carveState(reg, s, cell, hole, ns)) s = ns;
            if (!s) continue;
            const ModelDef& m = reg.model(reg.state(s).l[0].model);
            if (m.name == fullName) {
              v += 1;
              continue;
            }
            if (!closed(m.polys)) open++;
            v += polyVolume(m.polys) / 4096;
          }
      return v;
    };
    auto shapeOf = [&](Shape sh, std::vector<D3> pts, std::vector<D3> extra, ShapeOpts o) {
      Stroke s;
      s.shape = sh;
      s.o = o;
      s.pts = pts;
      s.extra = extra;
      return s;
    };
    auto near = [](double v, double want) { return v <= want * 1.0001 + 1e-6 && v >= want * 0.99; };
    Cut solid, hole;
    bool hollow = false;
    ShapeOpts o;
    o.equal = true;
    // a ball 9 across: r 4.5
    CHECK(strokeSolid(shapeOf(Shape::Ball, {D3(0, 200, 0), D3(8, 200, 0)}, {}, o), solid, hole, hollow) && !hollow);
    double v = kept(solid, nullptr), want = 4.0 / 3 * kPi * 4.5 * 4.5 * 4.5;
    std::printf("  carve: smooth ball r4.5: %.2f of %.2f\n", v, want);
    CHECK(near(v, want));
    // the same ball, hollow (a shell 1 thick)
    o.fill = Fill::Hollow;
    CHECK(strokeSolid(shapeOf(Shape::Ball, {D3(0, 200, 0), D3(8, 200, 0)}, {}, o), solid, hole, hollow) && hollow);
    v = kept(solid, &hole), want = 4.0 / 3 * kPi * (4.5 * 4.5 * 4.5 - 3.5 * 3.5 * 3.5);
    std::printf("  carve: hollow ball: %.2f of %.2f\n", v, want);
    CHECK(near(v, want));
    {  // a stretched ball (9 x 18 x 9), and a round dome (half a ball 10 across)
      ShapeOpts q;
      CHECK(strokeSolid(shapeOf(Shape::Ball, {D3(0, 300, 0), D3(8, 300, 8), D3(8, 317, 8)}, {}, q), solid, hole, hollow));
      CHECK(near(kept(solid, nullptr), 4.0 / 3 * kPi * 4.5 * 9 * 4.5));
      q.cut = 0.5;
      CHECK(strokeSolid(shapeOf(Shape::Ball, {D3(0, 330, 0), D3(9, 330, 9), D3(9, 334, 9)}, {}, q), solid, hole, hollow));
      CHECK(near(kept(solid, nullptr), 2.0 / 3 * kPi * 125));
    }
    // a dome (cut half) from two points: half a ball as wide as the box (9 across, 4.5 tall)
    o.fill = Fill::Filled;
    o.cut = 0.5;
    CHECK(strokeSolid(shapeOf(Shape::Ball, {D3(0, 200, 0), D3(8, 200, 0)}, {}, o), solid, hole, hollow));
    v = kept(solid, nullptr), want = 2.0 / 3 * kPi * 4.5 * 4.5 * 4.5;
    std::printf("  carve: dome: %.2f of %.2f\n", v, want);
    CHECK(near(v, want));
    // a round prism (an upright elliptic cylinder 6 x 6 x 8), a cone, a square pyramid
    o = ShapeOpts();
    const std::vector<D3> box3 = {D3(0, 220, 0), D3(5, 220, 7), D3(5, 225, 7)};
    CHECK(strokeSolid(shapeOf(Shape::Prism, box3, {}, o), solid, hole, hollow));
    v = kept(solid, nullptr), want = kPi * 3 * 4 * 6;
    std::printf("  carve: cylinder: %.2f of %.2f\n", v, want);
    CHECK(near(v, want));
    o.top = 0;
    CHECK(strokeSolid(shapeOf(Shape::Prism, box3, {}, o), solid, hole, hollow));
    v = kept(solid, nullptr), want = kPi * 3 * 4 * 6 / 3;
    std::printf("  carve: cone: %.2f of %.2f\n", v, want);
    CHECK(near(v, want));
    o.sides = 4;
    CHECK(strokeSolid(shapeOf(Shape::Prism, box3, {}, o), solid, hole, hollow));
    v = kept(solid, nullptr), want = 6.0 * 8 * 6 / 3;
    CHECK(std::fabs(v - want) < 1e-3);
    // a disc 7 across, a voxel thick; and one through three points at a tilt
    o = ShapeOpts();
    CHECK(strokeSolid(shapeOf(Shape::Circle, {D3(0, 240, 0), D3(6, 240, 6)}, {}, o), solid, hole, hollow));
    v = kept(solid, nullptr), want = kPi * 3.5 * 3.5;
    CHECK(near(v, want));
    {
      const D3 A(0, 0, 0), B(6, 3, 0), C(3, 0, 5);
      D3 ab = B - A, ac = C - A, n = cross(ab, ac);
      const D3 ctr = A + (cross(n, ab) * dot(ac, ac) + cross(ac, n) * dot(ab, ab)) * (1.0 / (2 * dot(n, n)));
      const double R = length(A - ctr) + 0.5;
      const D3 o0(0, 250, 0);
      CHECK(strokeSolid(shapeOf(Shape::Circle, {o0 + A, o0 + B}, {o0 + C}, o), solid, hole, hollow));
      v = kept(solid, nullptr), want = kPi * R * R;
      std::printf("  carve: tilted disc: %.2f of %.2f\n", v, want);
      CHECK(near(v, want));
      CHECK(insideCut(reg, solid, o0 + A + D3(0.5, 0.5, 0.5)) && insideCut(reg, solid, o0 + C + D3(0.5, 0.5, 0.5)));
    }
    // lines, walls, boxes and frames have none
    CHECK(!strokeSolid(shapeOf(Shape::Box, box3, {}, o), solid, hole, hollow));
    o.fill = Fill::Frame;
    CHECK(!strokeSolid(shapeOf(Shape::Ball, box3, {}, o), solid, hole, hollow));
    CHECK(open == 0);
  }

  // ---- a block as a cutter: a full cube is a box where it lies, a slab its model; moved with a move
  {
    Cut k;
    CHECK(layerCut(reg, reg.state(sStone).l[0], ivec3(3, 4, 5), k) && k.kind == CutKind::Box);
    CHECK(insideCut(reg, k, D3(3.5, 4.5, 5.5)) && insideCut(reg, k, D3(3.95, 4.05, 5.95)) && !insideCut(reg, k, D3(4.2, 4.5, 5.5)));
    Move mv;
    mv.shift = D3(10, 0, 0);
    Cut k2 = movedCut(k, mv);
    CHECK(insideCut(reg, k2, D3(13.5, 4.5, 5.5)) && !insideCut(reg, k2, D3(3.5, 4.5, 5.5)));
    const int slab = reg.modelId("slab");
    CHECK(slab >= 0);
    if (slab >= 0) {
      Layer l = reg.state(sStone).l[0];
      l.model = (uint16_t)slab;
      CHECK(layerCut(reg, l, ivec3(0, 0, 0), k) && k.kind == CutKind::Model && k.model == "slab");
      CHECK(insideCut(reg, k, D3(0.5, 0.25, 0.5)) && !insideCut(reg, k, D3(0.5, 0.75, 0.5)));
      // carving stone with it where it lies takes the lower half
      uint32_t out = 0;
      CHECK(carveState(reg, sStone, ivec3(0, 0, 0), k, out) && out);
      if (out) CHECK(std::fabs(polyVolume(reg.model(reg.state(out).l[0].model).polys) - 2048) < 1);
      // a cube cutter that only touches a carved block (beside it, at its corner) leaves it as it is
      if (out) {
        Cut side, corner;
        CHECK(layerCut(reg, reg.state(sStone).l[0], ivec3(1, 0, 0), side) &&
              layerCut(reg, reg.state(sStone).l[0], ivec3(1, 1, 1), corner));
        uint32_t o2 = 0, o3 = 0;
        CHECK(!carveState(reg, out, ivec3(0, 0, 0), side, o2) && o2 == out);
        CHECK(!carveState(reg, out, ivec3(0, 0, 0), corner, o3) && o3 == out);
      }
    }
    // the base round blocks cut as the exact solids their facets stand for: a ball block a ball, a dome a half ball,
    // a cylinder and a cone round prisms (so a line of them carves a smooth groove)
    struct Round { const char* name; CutKind kind; double low, top; D3 in, out; };
    const Round rounds[] = {
        {"sphere", CutKind::Ball, -1, 1, D3(0.5, 0.95, 0.5), D3(0.95, 0.95, 0.5)},
        {"dome", CutKind::Ball, 0, 1, D3(0.5, 0.45, 0.5), D3(0.5, 0.55, 0.5)},
        {"cylinder", CutKind::Prism, -1, 1, D3(0.95, 0.5, 0.5), D3(0.95, 0.5, 0.95)},
        {"cone", CutKind::Prism, -1, 0, D3(0.5, 0.9, 0.5), D3(0.8, 0.5, 0.5)},
    };
    for (const Round& r : rounds) {
      const int id = reg.modelId(r.name);
      CHECK(id >= 0);
      if (id < 0) continue;
      Layer l = reg.state(sStone).l[0];
      l.model = (uint16_t)id;
      Cut rc;
      CHECK(layerCut(reg, l, ivec3(0, 0, 0), rc) && rc.kind == r.kind && rc.model.empty());
      if (r.kind == CutKind::Ball) CHECK(rc.low == r.low);
      if (r.kind == CutKind::Prism) CHECK(rc.top == r.top && rc.sides >= 64 && !rc.star);
      CHECK(insideCut(reg, rc, r.in) && !insideCut(reg, rc, r.out));
    }
    {  // carving stone with a ball block where it lies leaves the cube less the ball (its facets fit inside the ball)
      const int sphere = reg.modelId("sphere");
      if (sphere >= 0) {
        Layer l = reg.state(sStone).l[0];
        l.model = (uint16_t)sphere;
        Cut rc;
        uint32_t out = 0;
        CHECK(layerCut(reg, l, ivec3(0, 0, 0), rc) && carveState(reg, sStone, ivec3(0, 0, 0), rc, out) && out);
        if (out) {
          const double rest = polyVolume(reg.model(reg.state(out).l[0].model).polys), ball = 4.0 / 3 * kPi * 512;
          std::printf("  carve: stone less a ball block: %.1f (exact %.1f)\n", rest, 4096 - ball);
          CHECK(rest > 4096 - ball - 1 && rest < 4096 - ball * 0.93);
        }
      }
    }
  }
}
