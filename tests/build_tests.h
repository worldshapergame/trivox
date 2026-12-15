// ---------------------------------------------------------------- the build tools' core (src/build/shaper.h)
// Moves, stamps (exact and stepped), repeats, copies and the survival limits. Included by tests.cpp (it uses
// Content, CHECK and the helpers there).
#include <algorithm>
#include "build/select.h"
#include "build/shaper.h"
#include "cmd/transform.h"

namespace buildtest {
using namespace build;

// two moves are the same when they take points to the same places
static bool sameMove(const Move& a, const Move& b, double eps = 1e-6) {
  const D3 pts[4] = {D3(0.3, 1.7, -0.9), D3(3, 1, 0), D3(0, -2, 5), D3(-4, 2.5, 1)};
  for (const D3& p : pts)
    if (length(a.apply(p) - b.apply(p)) > eps) return false;
  return true;
}
static float volumeOf(Registry& reg, const Cells& cells) {
  float v = 0;
  for (auto& c : cells) {
    const BlockState& b = reg.state(c.second);
    for (int k = 0; k < b.n; k++) v += (!b.l[k].xf && reg.model(b.l[k].model).full) ? 1.0f : reg.shapeOf(b.l[k]).volume;
  }
  return v;
}
}  // namespace buildtest

static void testShaper(Content& c) {
  using namespace buildtest;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone"), dirt = reg.textureId("dirt");
  const int stairsM = reg.modelId("stairs"), slab = reg.modelId("slab");
  CHECK(stone >= 0 && dirt >= 0 && stairsM >= 0 && slab >= 0);
  if (stone < 0 || dirt < 0 || stairsM < 0 || slab < 0) return;
  const uint32_t sStone = reg.simple(reg.modelFull, stone), sStairs = reg.simple(stairsM, stone);

  // ---- moves
  {
    Move t = Move::turnAbout(D3(2.5, 0, 1.5), D3(0, 1, 0), 30);
    CHECK(sameMove(t.then(t.inverse()), Move()) && sameMove(t.inverse().then(t), Move()));
    Move s = Move::sizeAbout(D3(1, 1, 1), 2).then(Move::by(D3(3, 0, 0)));
    CHECK(sameMove(s.then(s.inverse()), Move()));
    CHECK(sameMove(t.part(1), t) && sameMove(t.part(0), Move()) && sameMove(t.part(0.5).then(t.part(0.5)), t));
    CHECK(length(t.apply(D3(2.5, 7, 1.5)) - D3(2.5, 7, 1.5)) < 1e-9);  // (the axis stays)
    Move h = Move::turnAbout(D3(0, 0, 0), D3(0, 0, 1), 180);
    CHECK(sameMove(h.part(0.5).then(h.part(0.5)), h));  // (a half turn's axis found again)
    Move mx = Move::mirrorAcross(D3(3, 0, 0), D3(1, 0, 0));
    CHECK(mx.mirrors() && sameMove(mx.then(mx), Move()) && length(mx.apply(D3(4, 1, 2)) - D3(2, 1, 2)) < 1e-12);
    int M[3][3];
    ivec3 o;
    CHECK(Move::turnAbout(D3(0.5, 0.5, 0.5), D3(0, 1, 0), 90).onGrid(M, o) && o == ivec3(0, 0, 0));
    CHECK(Move::by(D3(3, -2, 1)).onGrid(M, o) && o == ivec3(3, -2, 1));
    CHECK(!Move::by(D3(0.5, 0, 0)).onGrid(M, o) && !t.onGrid(M, o) && !Move::sizeAbout(D3(), 2).onGrid(M, o));
    CHECK(Move::turnAbout(D3(0, 0, 0), D3(0, 1, 0), 90).onGrid(M, o));  // (about a corner: cells to cells too)
    CHECK(!Move::turnAbout(D3(0.5, 0, 0), D3(0, 1, 0), 90).onGrid(M, o));  // (a half cell off)
  }

  // ---- copies (WorldShaper's signed count) and repeats
  {
    Move g = Move::turnAbout(D3(2, 0, 2), D3(0, 1, 0), 20).then(Move::sizeAbout(D3(2, 0, 2), 1.1)).then(Move::by(D3(0, 4, 0)));
    auto up = copies(g, 4);
    CHECK(up.size() == 4 && sameMove(up.back(), g) && sameMove(up[1], g.part(0.5)));
    CHECK(length(up[0].apply(D3(2, 0, 2)) - D3(2, 1, 2)) < 1e-9);  // (a quarter of the way up)
    auto step = copies(g, -3);
    CHECK(step.size() == 3 && sameMove(step[0], g) && sameMove(step[1], g.then(g)) && sameMove(step[2], g.then(g).then(g)));
    CHECK(copies(g, 0).empty());

    Repeat rad;
    rad.kind = Repeat::Radial;
    rad.point = D3(5, 0, 5);
    rad.normal[0] = D3(0, 1, 0);
    rad.count = 4;
    auto rm = expand({rad}, {Move()});
    CHECK(rm.size() == 4);
    for (int i = 0; i < (int)rm.size(); i++) CHECK(sameMove(rm[(size_t)i], Move::turnAbout(D3(5, 0, 5), D3(0, 1, 0), 90.0 * i)));
    rad.count = 7;  // (true sevenths: seven of them make a whole turn)
    auto r7 = expand({rad}, {Move()});
    CHECK(r7.size() == 7 && sameMove(r7[1].then(r7[6]), Move(), 1e-9));
    Repeat mir;
    mir.kind = Repeat::Mirror;
    mir.point = D3(3, 0, 3);
    mir.normal[0] = D3(1, 0, 0);
    mir.normal[1] = D3(0, 0, 1);
    mir.planes = 2;
    auto mm = expand({mir}, {Move()});
    CHECK(mm.size() == 4 && !mm[0].mirrors() && mm[1].mirrors() && mm[2].mirrors() && !mm[3].mirrors());
    CHECK(length(mm[3].apply(D3(4, 0, 5)) - D3(2, 0, 1)) < 1e-12);
    rad.count = 4;
    CHECK(expand({mir, rad}, {Move()}).size() == 16);
    Repeat arr;
    arr.kind = Repeat::Array;
    arr.count = 5;
    arr.step = Move::by(D3(0, 2, 0));
    auto am = expand({arr}, {Move::by(D3(1, 0, 0))});
    CHECK(am.size() == 5 && length(am[4].apply(D3()) - D3(1, 8, 0)) < 1e-9);
    CHECK(instances(mir) == 4 && instances(rad) == 4 && instances(arr) == 5);
    arr.count = 1000;  // (an array's copies and a radial's slices: 64 at most)
    CHECK(instances(arr) == kMaxRepeatCount && expand({arr}, {Move()}).size() == (size_t)kMaxRepeatCount);
    // an array along a curve: spread evenly from its start to its end, the first where it is; straight along two
    // points (no turn), turning with a bend (a quarter circle's end turned a quarter)
    Repeat pa;
    pa.kind = Repeat::Array;
    pa.count = 5;
    pa.path = {D3(0, 0, 0), D3(8, 0, 0)};
    auto pm = expand({pa}, {Move()});
    CHECK(pm.size() == 5 && sameMove(pm[0], Move()));
    for (int i = 0; i < 5; i++) CHECK(length(pm[(size_t)i].apply(D3(0, 0, 0)) - D3(2.0 * i, 0, 0)) < 1e-9);
    CHECK(length(pm[4].apply(D3(0, 3, 0)) - D3(8, 3, 0)) < 1e-9);  // (only moved)
    pa.path.clear();
    for (int i = 0; i <= 8; i++) {
      const double a = 3.14159265358979323846 / 2 * i / 8;
      pa.path.push_back(D3(10 * std::sin(a), 0, 10 - 10 * std::cos(a)));
    }
    pa.count = 3;
    auto qm = expand({pa}, {Move()});
    CHECK(qm.size() == 3 && length(qm[2].apply(D3(0, 0, 0)) - D3(10, 0, 10)) < 1e-6);
    CHECK(length(qm[1].apply(D3(0, 0, 0)) - D3(10 * std::sin(3.14159265358979323846 / 4), 0, 10 - 10 * std::cos(3.14159265358979323846 / 4))) < 0.05);
    const D3 way = normalize(qm[2].turn(D3(1, 0, 0)));  // (the start's way, +x, turned to the end's, +z)
    CHECK(length(way - D3(0, 0, 1)) < 0.08 && !qm[2].mirrors());
    pa.follow = false;
    CHECK(length(expand({pa}, {Move()})[2].turn(D3(1, 0, 0)) - D3(1, 0, 0)) < 1e-9);
  }

  // ---- stamps on the grid: the same as the commands' quarter turns and mirrors (exact either way)
  {
    Cells src = {{ivec3(0, 0, 0), sStairs}}, out;
    cmd::StateMap turned(reg, cmd::GridMap::turn(ivec3(0, 1, 0), 1));
    Report rep;
    stamp(reg, src, Move::turnAbout(D3(0.5, 0.5, 0.5), D3(0, 1, 0), 90), How::Exact, out, &rep);
    CHECK(out.size() == 1 && out[0].first == ivec3(0, 0, 0) && out[0].second == turned(sStairs) && rep.blocks == 1);
    stamp(reg, src, Move::turnAbout(D3(0.5, 0.5, 0.5), D3(0, 1, 0), 90), How::Stepped, out);
    CHECK(out.size() == 1 && out[0].second == turned(sStairs));
    Move mx = Move::mirrorAcross(D3(5, 0, 0), D3(1, 0, 0));
    Cells once, twice;
    stamp(reg, src, mx, How::Exact, once);
    CHECK(once.size() == 1 && once[0].first == ivec3(9, 0, 0));
    stamp(reg, once, mx, How::Exact, twice);
    CHECK(twice.size() == 1 && twice[0].first == ivec3(0, 0, 0) && twice[0].second == sStairs);
    stamp(reg, {{ivec3(1, 2, 3), sStone}}, Move::by(D3(10, 0, -4)), How::Exact, out);
    CHECK(out.size() == 1 && out[0].first == ivec3(11, 2, -1) && out[0].second == sStone);
  }

  // ---- exact stamps at any angle
  {
    // one block turned about its own middle: its pieces hold one block's worth; turned back it is plain again
    Cells src = {{ivec3(4, 10, 4), sStone}}, out, back;
    Move t = Move::turnAbout(D3(4.5, 10.5, 4.5), D3(0, 1, 0), 30);
    Report rep;
    stamp(reg, src, t, How::Exact, out, &rep);
    CHECK(out.size() > 1 && rep.blocks == 1 && rep.merged == 0);
    CHECK(std::fabs(volumeOf(reg, out) - 1.0f) < 0.06f);
    bool own = false;
    for (auto& o : out) own |= o.first == ivec3(4, 10, 4);
    CHECK(own);
    stamp(reg, out, t.inverse(), How::Exact, back);
    CHECK(back.size() == 1 && back[0].first == ivec3(4, 10, 4) && back[0].second == sStone);

    // a 3 x 3 floor turned 30 degrees and back: every block where it was, within 1/16 of a voxel
    Cells floor;
    for (int z = 0; z < 3; z++)
      for (int x = 0; x < 3; x++) floor.push_back({ivec3(4 + x, 10, 4 + z), sStone});
    Move f = Move::turnAbout(D3(5.5, 10.5, 5.5), D3(0, 1, 0), 30);
    Report fr;
    stamp(reg, floor, f, How::Exact, out, &fr);
    CHECK(fr.blocks == 9 && std::fabs(volumeOf(reg, out) - 9.0f) < 0.5f);
    stamp(reg, out, f.inverse(), How::Exact, back);
    std::set<std::tuple<int, int, int>> cellsBack;
    bool near = true;
    for (auto& o : back) {
      const BlockState& b = reg.state(o.second);
      for (int k = 0; k < b.n; k++) {
        const Layer& l = b.l[k];
        near = near && l.texA == stone;
        if (!l.xf) continue;
        const Xform& x = reg.xform(l.xf);
        if (x.piece[0] || x.piece[1] || x.piece[2]) continue;  // (a sliver past its cell)
        near = near && std::abs(x.off[0]) <= 1 && std::abs(x.off[1]) <= 1 && std::abs(x.off[2]) <= 1;
        near = near && std::abs(x.q[0]) < 16 && std::abs(x.q[1]) < 16 && std::abs(x.q[2]) < 16;
      }
      cellsBack.insert({o.first.x, o.first.y, o.first.z});
    }
    CHECK(near);
    for (auto& s : floor) CHECK(cellsBack.count({s.first.x, s.first.y, s.first.z}) == 1);

    // twice the size about its corner: 8 plain cubes
    stamp(reg, src, Move::sizeAbout(D3(4, 10, 4), 2), How::Exact, out);
    CHECK(out.size() == 8);
    for (auto& o : out) CHECK(o.second == sStone && o.first.x >= 4 && o.first.x <= 5 && o.first.y >= 10 && o.first.y <= 11);

    // a block bigger than a voxel moves once, whichever of its cells were copied
    Layer big;
    big.model = (uint16_t)reg.modelFull;
    big.texA = big.texB = (uint16_t)stone;
    Xform bx;
    bx.setSz(32);
    Cells bigSrc;
    for (const BuildPiece& pc : blockPieces(reg, &big, 1, bx, ivec3(0, 20, 0))) bigSrc.push_back({pc.cell, reg.internLayers(pc.l, pc.n)});
    // (it grows from the face it stands on, and to both sides: 3 x 2 x 3 cells hold a piece of it)
    CHECK(bigSrc.size() == 18 && std::fabs(volumeOf(reg, bigSrc) - 8.0f) < 0.2f);
    Report br;
    stamp(reg, bigSrc, Move::by(D3(0.5, 0, 0.5)), How::Exact, out, &br);
    CHECK(br.blocks == 1 && out.size() == 8 && std::fabs(volumeOf(reg, out) - 8.0f) < 0.2f);
    if (br.blocks != 1 || out.size() != 8) std::printf("  big block: %zu cells from %zu, %lld blocks\n", out.size(), bigSrc.size(), (long long)br.blocks);
  }

  // ---- stepped stamps: a block per cell, nothing left out and nothing twice
  {
    Cells floor, out;
    for (int z = 0; z < 5; z++)
      for (int x = 0; x < 5; x++) floor.push_back({ivec3(x, 0, z), sStone});
    Report rep;
    stamp(reg, floor, Move::turnAbout(D3(2.5, 0.5, 2.5), D3(0, 1, 0), 45), How::Stepped, out, &rep);
    CHECK(out.size() >= 21 && out.size() <= 29);
    std::set<std::tuple<int, int, int>> seen;
    bool plain = true;
    for (auto& o : out) {
      plain = plain && o.second == sStone && o.first.y == 0;
      seen.insert({o.first.x, o.first.y, o.first.z});
    }
    CHECK(plain && seen.size() == out.size());
    stamp(reg, {{ivec3(0, 0, 0), sStone}}, Move::sizeAbout(D3(0, 0, 0), 3), How::Stepped, out);
    CHECK(out.size() == 27);
  }

  // ---- merging: 4 blocks to a cell at most (the biggest stay), a plain cube alone
  {
    std::vector<Placed> in;
    for (int i = 0; i < 5; i++) {
      Layer l;
      l.model = (uint16_t)slab;
      l.texA = l.texB = (uint16_t)(i == 4 ? dirt : stone);
      l.rot = (uint8_t)(i * 2);
      in.push_back({ivec3(1, 1, 1), l, false});
    }
    Cells out;
    Report rep;
    merge(reg, in, out, &rep);
    CHECK(out.size() == 1 && reg.state(out[0].second).n == 4 && rep.merged == 1);
    in.push_back({ivec3(1, 1, 1), reg.state(sStone).l[0], true});
    out.clear();
    merge(reg, in, out);
    CHECK(out.size() == 1 && out[0].second == reg.withFixed(sStone, true));
  }

  // ---- limits: survival is limited in reach, not in kind
  {
    Limits S = Limits::survivalReach(), C = Limits::creative();
    ActionSize a;
    a.farthest = 15;
    for (int x = 0; x < 32; x++) a.add(ivec3(x, 0, 0));
    a.copies = 8;
    CHECK(check(S, a).empty() && check(C, a).empty());
    ActionSize b = a;
    b.farthest = 15.5;
    CHECK(!check(S, b).empty() && check(C, b).empty());
    b = a;
    b.add(ivec3(32, 0, 0));
    CHECK(check(S, b) == "32 voxels at most" && check(C, b).empty());
    b = a;
    b.copies = 9;
    CHECK(!check(S, b).empty());
    b = ActionSize();
    for (int z = 0; z < 32; z++)
      for (int x = 0; x < 32; x++) b.add(ivec3(x, 0, z));
    CHECK(check(S, b).empty());
    b.add(ivec3(0, 1, 0));
    CHECK(!check(S, b).empty() && check(C, b).empty());
    b = ActionSize();
    b.selecting = true;
    b.selHi = ivec3(31, 31, 31);
    CHECK(check(S, b).empty());
    b.selHi = ivec3(32, 0, 0);
    CHECK(!check(S, b).empty());
    CHECK(C.farReach && C.noClip && !S.farReach && !S.noClip && !S.airAnywhere);
    // reach is to a cell's nearest point (a ray's hit lies on the cell it hits: what a tap reaches is in reach)
    const vec3 eye(0.5f, 0.5f, 0.5f);
    CHECK(std::fabs(cellReach(eye, ivec3(15, 0, 0)) - 14.5) < 1e-6 && cellReach(eye, ivec3(0, 0, 0)) == 0);
    CHECK(std::fabs(cellReach(eye, ivec3(-3, 4, 0)) - std::sqrt(2.5 * 2.5 + 3.5 * 3.5)) < 1e-6);
    std::vector<std::pair<ivec3, uint32_t>> cs = {{ivec3(15, 0, 0), 1}, {ivec3(-15, 0, 0), 1}};
    ActionSize m = measure(cs, eye, 3);
    CHECK(m.cells == 2 && m.copies == 3 && std::fabs(m.farthest - 14.5) < 1e-6 && m.lo == ivec3(-15, 0, 0) &&
          m.hi == ivec3(15, 0, 0));
    CHECK(check(S, m).empty());  // (31 a side, 14.5 away)
    cs.push_back({ivec3(16, 0, 0), 1});
    m = measure(cs, eye, 3);
    CHECK(check(S, m) == "out of reach: 15 voxels at most" && check(C, m).empty());
    m = measure(cs, eye, 9);
    m.farthest = 0;
    CHECK(check(S, m) == "8 copies at most");
  }
}

// Undo by hand: each hand action is one step of the same list as commands' (Game::keepHand makes the records this
// way: its own group, so a step never joins the last). Steps are per session: a visitor's undo takes back only theirs.
static void testBuildUndo(Content& c, const std::string& tmp) {
  using namespace cmd;
  Registry& reg = c.reg;
  GenParams gp;
  gp.applyPreset(4);
  gp.vegetation = 0;
  gp.trees = 0;
  World w(reg);
  w.init(gp, pathJoin(tmp, "buildundo"));
  CHECK(loadAround(w, vec3(0, 12, 0)));
  const int gy = groundY(w, 0, 0), y1 = gy + 1;
  CHECK(gy > -100);
  TestCmdEnv env(w);
  PlayerInfo me;
  me.id = 0;
  me.name = "Tester";
  me.feet = vec3(0.5f, (float)y1, 0.5f);
  me.eye = me.feet + vec3(0, 5.4f, 0);
  me.look = normalize(vec3(0, -1, -1));
  env.ps.push_back(me);
  PlayerInfo friendP = me;
  friendP.id = 3;
  friendP.name = "Friend";
  env.ps.push_back(friendP);
  CommandHost host(env);
  vec3 centreAt(0, 12, 0);
  auto pump = [&] {
    w.update(centreAt, 2, 2);
    g_jobs.runMainQueue(0.01);
    env.clock += 0.25;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  auto run = [&](const std::string& line, int who) {
    env.out.clear();
    host.run(line, who);
    host.finishAll(120, pump);
  };
  uint32_t stone = reg.simple(reg.modelFull, reg.textureId("stone")), ice = reg.simple(reg.modelFull, reg.textureId("ice"));
  int seq = 0;
  // a hand action: the cells set now, kept as one step (what a tap does through Game::keepHand)
  auto hand = [&](int session, std::vector<std::pair<ivec3, uint32_t>> sets) {
    auto r = std::make_shared<UndoRec>();
    for (auto& e : sets) {
      uint32_t was = w.get(e.first);
      w.set(e.first, e.second);
      if (was == e.second) continue;
      r->cells.push_back(e.first);
      r->was.push_back(was);
      r->now.push_back(e.second);
    }
    r->label = "place stone";
    r->group = "\x01hand " + std::to_string(++seq);
    host.keepUndo(session, r);
  };
  ivec3 a(2, y1, 2), b(3, y1, 2), f(6, y1, 2);
  hand(0, {{a, stone}});
  hand(0, {{b, stone}, {b + ivec3(0, 1, 0), stone}});  // (an action of two cells: one step)
  CHECK(host.session(0).undo.size() == 2);
  hand(3, {{f, ice}});  // the friend's
  run("undo", 0);
  CHECK(w.get(b) == 0 && w.get(b + ivec3(0, 1, 0)) == 0 && w.get(a) == stone && w.get(f) == ice);
  CHECK(env.said("Undid place stone (2 blocks)"));
  run("undo", 0);
  CHECK(w.get(a) == 0 && w.get(f) == ice);
  run("undo", 0);
  CHECK(env.said("nothing to undo"));
  run("redo", 0);
  CHECK(w.get(a) == stone && w.get(b) == 0);
  // a new action clears what redo had
  hand(0, {{ivec3(4, y1, 2), stone}});
  run("redo", 0);
  CHECK(env.said("nothing to redo") && w.get(b) == 0);
  // the friend's undo takes back only theirs
  run("undo", 3);
  CHECK(w.get(f) == 0 && w.get(a) == stone && w.get(ivec3(4, y1, 2)) == stone);
  // a break by hand and a command between: each its own step, in order
  hand(0, {{a, 0}});
  run("fill from 8 " + std::to_string(y1) + " 8 to 9 " + std::to_string(y1) + " 9 with ice", 0);
  CHECK(w.get(ivec3(8, y1, 8)) == ice && w.get(a) == 0);
  run("undo", 0);
  CHECK(w.get(ivec3(8, y1, 8)) == 0 && w.get(a) == 0);
  run("undo", 0);
  CHECK(w.get(a) == stone);
  // the list keeps 100 steps at most (the oldest go)
  for (int i = 0; i < 120; i++) hand(0, {{ivec3(20 + i % 10, y1, 20 + i / 10), stone}});
  CHECK(host.session(0).undo.size() == host.undoMax);
  std::printf("buildundo: steps kept %zu\n", host.session(0).undo.size());
}

// Select's core (src/build/select.h): joined blocks, a box's sides under a ray, dragging along a line, and a floating
// copy's moves (+N ends exactly on the ghost, -N is the same step again and again, smear's count)
static void testSelect() {
  using namespace build;
  using buildtest::sameMove;
  // ---- the blocks joined to one: an L of 5 and one apart
  {
    const std::vector<ivec3> L = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {2, 1, 0}, {2, 2, 0}, {5, 5, 5}};
    auto same = [&](ivec3 c) { return std::find(L.begin(), L.end(), c) != L.end(); };
    std::vector<ivec3> out;
    CHECK(connectedCells(same, ivec3(0, 0, 0), 100, out));
    CHECK(out.size() == 5 && out[0] == ivec3(0, 0, 0));
    CHECK(std::find(out.begin(), out.end(), ivec3(5, 5, 5)) == out.end());
    CHECK(!connectedCells(same, ivec3(0, 0, 0), 3, out) && out.size() == 3);
    CHECK(connectedCells(same, ivec3(9, 9, 9), 100, out) && out.empty());
    ivec3 lo(0, 0, 0), hi(1, 1, 1);
    growBox(lo, hi, ivec3(-2, 4, 1));
    CHECK(lo == ivec3(-2, 0, 0) && hi == ivec3(1, 4, 1));
  }
  // ---- a box's sides (cells 0..1: space 0..2)
  {
    const ivec3 lo(0, 0, 0), hi(1, 1, 1);
    double at = -1;
    CHECK(boxSideHit(lo, hi, D3(-5, 1, 1), D3(1, 0, 0), 100, &at) == 1 && std::fabs(at - 5) < 1e-9);  // (its -x side)
    CHECK(boxSideHit(lo, hi, D3(1, 10, 1), D3(0, -1, 0), 100, &at) == 2 && std::fabs(at - 8) < 1e-9);  // (its top)
    CHECK(boxSideHit(lo, hi, D3(1, 1, 9), D3(0, 0, -1), 100) == 4);
    CHECK(boxSideHit(lo, hi, D3(-5, 1, 1), D3(1, 0, 0), 4) == -1);   // (too far)
    CHECK(boxSideHit(lo, hi, D3(1, 1, 1), D3(1, 0, 0), 100) == -1);  // (from inside)
    CHECK(boxSideHit(lo, hi, D3(-5, 7, 1), D3(1, 0, 0), 100) == -1); // (past it)
  }
  // ---- along a line: the upright through 0, seen along -x from 3 up
  {
    double s = 0;
    CHECK(alongLine(D3(0, 0, 0), D3(0, 1, 0), D3(5, 3, 0), D3(-1, 0, 0), s) && std::fabs(s - 3) < 1e-9);
    CHECK(!alongLine(D3(0, 0, 0), D3(0, 1, 0), D3(5, 3, 0), D3(0, 1, 0), s));  // (along it)
    CHECK(!alongLine(D3(0, 0, 0), D3(0, 1, 0), D3(5, 3, 0), D3(1, 0, 0), s));  // (behind the eye)
  }
  // ---- a floating copy's moves
  {
    const double I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const Move tw = Move::turnAbout(D3(), D3(0, 1, 0), 30);
    const Move from = anchorMove(ivec3(0, 0, 0), I, 1);
    const Move to = anchorMove(ivec3(10, 2, -3), tw.R, 1.5);
    // turned about up: its bottom stays at the anchor's height whatever the size (the anchor cell's low corner sized
    // about: at + 1.5 (0.5, 0.5, 0.5) + 1.5 R (0, -0.5, 0))
    CHECK(length(to.apply(D3(0.5, 0, 0.5)) - D3(10.75, 2, -2.25)) < 1e-9);
    CHECK(length(from.apply(D3(0.5, 0, 0.5)) - D3(0.5, 0, 0.5)) < 1e-9);
    // a quarter tilt (or a mirror) keeps every cell on the grid: cell middles land on cell middles
    for (const Move& q : {Move::turnAbout(D3(), D3(1, 0, 0), 90), Move::turnAbout(D3(), D3(0, 0, -1), 270),
                          Move::mirrorAcross(D3(), D3(0, 1, 0))}) {
      int M[3][3];
      ivec3 o;
      CHECK(anchorMove(ivec3(4, -2, 7), q.R, 1).onGrid(M, o));
    }
    // sized 2: the anchor cell's low corner stays put, and every cell's middle lands on the middle of a 2-voxel block
    // on the grid (an odd number: whole cells from the corner)
    {
      const Move s2 = anchorMove(ivec3(4, -2, 7), I, 2);
      CHECK(length(s2.apply(D3(0, 0, 0)) - D3(4, -2, 7)) < 1e-9);
      CHECK(length(s2.apply(D3(3.5, 0.5, -1.5)) - D3(11, -1, 4)) < 1e-9);
      const Move s3 = anchorMove(ivec3(0, 0, 0), Move::turnAbout(D3(), D3(0, 1, 0), 90).R, 3);
      const D3 q = s3.apply(D3(1.5, 0.5, 0.5));  // (a 3-voxel block's middle: 1.5 past a multiple of 3)
      for (int i = 0; i < 3; i++) CHECK(std::fabs(std::fmod(q[i] + 300, 3.0) - 1.5) < 1e-9);
    }
    for (int n : {-1, 0, 1}) {
      std::vector<Move> m = floatMoves(from, to, n, false);
      CHECK(m.size() == 1 && sameMove(m[0], to));
    }
    std::vector<Move> plus = floatMoves(from, to, 4, false);
    CHECK(plus.size() == 4 && sameMove(plus.back(), to));  // (+N: the last is the ghost)
    const Move way = from.inverse().then(to);
    std::vector<Move> minus = floatMoves(from, to, -3, false);
    CHECK(minus.size() == 3 && sameMove(minus[0], to));    // (-N: the first is the ghost...)
    for (size_t k = 0; k + 1 < minus.size(); k++) CHECK(sameMove(minus[k + 1], minus[k].then(way), 1e-6));  // (...then the same step)
    // smear: a copy at every voxel of the way (no turn: 7 cells along x, 7 copies, the last on the ghost)
    const Move to7 = anchorMove(ivec3(7, 0, 0), I, 1);
    std::vector<Move> sm = floatMoves(from, to7, 1, true);
    CHECK(sm.size() == 7 && sameMove(sm.back(), to7));
    CHECK(floatMoves(from, anchorMove(ivec3(1000, 0, 0), I, 1), 1, true).size() == (size_t)kSmearMax);
  }
  std::printf("select: ok\n");
}
