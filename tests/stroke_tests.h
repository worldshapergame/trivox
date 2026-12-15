// ---------------------------------------------------------------- shapes drawn by hand (src/build/stroke.h)
// Line, Wall, Floor, Box, Ball, Prism and Circle, stepped and smooth, with extra points. Included by tests.cpp
// after build_tests.h (it uses Content, CHECK and the helpers there).
#include <unordered_set>
#include "build/stroke.h"

namespace stroketest {
using namespace build;

static Stroke mk(Shape sh, std::vector<D3> pts, bool smooth = false, Fill fill = Fill::Filled) {
  Stroke s;
  s.shape = sh;
  s.pts = std::move(pts);
  s.o.smooth = smooth;
  s.o.fill = fill;
  return s;
}
static size_t cellCount(const Stroke& s, size_t cap = 4'000'000) {
  std::vector<ivec3> c;
  return strokeCells(s, cap, c) ? c.size() : 0;
}
static bool hasCell(const std::vector<ivec3>& cells, ivec3 c) { return std::find(cells.begin(), cells.end(), c) != cells.end(); }
// all the cells touch one another (26 ways; faces: only across faces, as blocks hold each other) as one piece
static bool onePiece(const std::vector<ivec3>& cells, bool faces = false) {
  if (cells.empty()) return false;
  std::unordered_set<ivec3, IVec3Hash> all(cells.begin(), cells.end()), seen;
  std::vector<ivec3> todo{cells[0]};
  seen.insert(cells[0]);
  while (!todo.empty()) {
    ivec3 c = todo.back();
    todo.pop_back();
    for (int z = -1; z <= 1; z++)
      for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
          ivec3 n = c + ivec3(x, y, z);
          if (faces && std::abs(x) + std::abs(y) + std::abs(z) != 1) continue;
          if (all.count(n) && seen.insert(n).second) todo.push_back(n);
        }
  }
  return seen.size() == all.size();
}
static bool near(double a, double b, double rel) { return std::fabs(a - b) <= rel * std::fabs(b); }
}  // namespace stroketest

static void testStrokes(Content& c) {
  using namespace stroketest;
  Registry& reg = c.reg;
  const int stone = reg.textureId("stone");
  CHECK(stone >= 0);
  if (stone < 0) return;
  const uint32_t sStone = reg.simple(reg.modelFull, stone);
  const Cells held{{ivec3(0, 0, 0), sStone}};
  const D3 mid(0.5, 0.5, 0.5);
  constexpr double kPi = 3.14159265358979323846;

  // ---- boxes: worked-out counts
  {
    Stroke b = mk(Shape::Box, {D3(0, 0, 0), D3(4, 0, 4), D3(4, 4, 4)});
    CHECK(cellCount(b) == 125);
    b.o.fill = Fill::Hollow;
    CHECK(cellCount(b) == 98);  // (125 - 27)
    b.o.thick = 2;
    CHECK(cellCount(b) == 124);  // (125 - 1)
    b.o.fill = Fill::Frame;
    CHECK(cellCount(b) == 44);  // (8 corners, 12 edges of 3)
    Stroke e = mk(Shape::Box, {D3(0, 0, 0), D3(3, 0, -2)});
    e.o.equal = true;  // (two points: a cube of the longer side, growing the way the second point lies)
    std::vector<ivec3> cells;
    CHECK(strokeCells(e, 1000, cells) && cells.size() == 64 && hasCell(cells, ivec3(3, 3, -3)) && !hasCell(cells, ivec3(0, 0, 1)));
    Stroke g = mk(Shape::Box, {D3(0, 0, 0), D3(2, 0, 2), D3(2, 2, 2)});
    g.extra = {D3(6, 1, 1)};  // (it grows to take the point in)
    CHECK(strokeCells(g, 1000, cells) && cells.size() == 7 * 3 * 3 && hasCell(cells, ivec3(6, 1, 1)));
    // too many: refused, and says why
    Stroke big = mk(Shape::Box, {D3(0, 0, 0), D3(99, 0, 99), D3(99, 99, 99)});
    std::string why;
    CHECK(!strokeCells(big, 1000, cells, &why) && cells.empty() && why == "more than 1000 blocks");
  }

  // ---- balls: volume against 4/3 pi r^3, a dome, growing to reach a point
  {
    Stroke b = mk(Shape::Ball, {D3(-10, 0, -10), D3(9, 0, 9), D3(9, 19, 9)});
    double v = 4.0 / 3 * kPi * 1000;
    size_t n = cellCount(b);
    CHECK(near((double)n, v, 0.03));
    b.o.fill = Fill::Hollow;
    std::vector<ivec3> sc;
    CHECK(strokeCells(b, 100000, sc) && sc.size() > 0 && sc.size() < n / 2 && onePiece(sc, true));
    Stroke d = mk(Shape::Ball, {D3(-10, 0, -10), D3(9, 0, 9), D3(9, 9, 9)});
    d.o.cut = 0.5;  // (the box holds the top half: a dome on the box's floor)
    size_t dn = cellCount(d);
    CHECK(near((double)dn, v / 2, 0.04));
    std::vector<ivec3> cells;
    CHECK(strokeCells(d, 100000, cells) && hasCell(cells, ivec3(0, 0, 0)) && !hasCell(cells, ivec3(0, -1, 0)) &&
          hasCell(cells, ivec3(0, 9, 0)));
    Stroke g = mk(Shape::Ball, {D3(0, 0, 0), D3(4, 0, 4), D3(4, 4, 4)});
    g.extra = {D3(9, 2, 2)};
    CHECK(strokeCells(g, 100000, cells) && hasCell(cells, ivec3(9, 2, 2)));
    Stroke e = mk(Shape::Ball, {D3(0, 0, 0), D3(6, 0, 2)});
    e.o.equal = true;  // (a sphere 7 across)
    CHECK(near((double)cellCount(e), 4.0 / 3 * kPi * 3.5 * 3.5 * 3.5, 0.08));
  }

  // ---- prisms: 4 sides fill their box, round ones are cylinders, a top of 0 makes a cone
  {
    Stroke p = mk(Shape::Prism, {D3(0, 0, 0), D3(4, 0, 4), D3(4, 4, 4)});
    p.o.sides = 4;
    CHECK(cellCount(p) == 125);
    Stroke cyl = mk(Shape::Prism, {D3(0, 0, 0), D3(20, 0, 20), D3(20, 9, 20)});
    cyl.o.sides = 64;
    size_t nc = cellCount(cyl);
    CHECK(near((double)nc, kPi * 10.5 * 10.5 * 10, 0.03));
    Stroke cone = cyl;
    cone.o.top = 0;
    CHECK(near((double)cellCount(cone), (double)nc / 3, 0.08));
    Stroke pyr = p;
    pyr.o.top = 0;
    size_t np = cellCount(pyr);
    CHECK(np > 125 / 4 && np < 125 / 2);
    Stroke star = cyl;
    star.o.sides = 5;
    star.o.star = true;
    size_t ns = cellCount(star);
    CHECK(ns > 0 && ns < nc * 7 / 10);
    Stroke lean = p;  // (the extra point places the top: it leans)
    lean.o.top = 0.4;
    lean.extra = {D3(10, 4, 2)};
    std::vector<ivec3> cells;
    CHECK(strokeCells(lean, 100000, cells) && hasCell(cells, ivec3(10, 4, 2)) && hasCell(cells, ivec3(1, 0, 0)));
    Stroke fr = cyl;
    fr.o.fill = Fill::Frame;
    size_t nf = cellCount(fr);
    CHECK(nf > 0 && nf < nc / 4);
  }

  // ---- circles: a disc, a closed ring, one through three points at a tilt
  {
    Stroke d = mk(Shape::Circle, {D3(0, 0, 0), D3(10, 5, 10)});  // (flat at the first point's height)
    std::vector<ivec3> cells;
    CHECK(strokeCells(d, 100000, cells) && near((double)cells.size(), kPi * 5.5 * 5.5, 0.05));
    bool flat = true;
    for (ivec3 q : cells) flat &= q.y == 0;
    CHECK(flat);
    Stroke r = d;
    r.o.fill = Fill::Frame;
    CHECK(strokeCells(r, 100000, cells) && onePiece(cells, true));
    // closed: every cell of the ring has two others beside it
    bool closed = true;
    std::unordered_set<ivec3, IVec3Hash> in(cells.begin(), cells.end());
    for (ivec3 q : cells) {
      int nb = 0;
      for (int z = -1; z <= 1; z++)
        for (int x = -1; x <= 1; x++)
          if ((x || z) && in.count(q + ivec3(x, 0, z))) nb++;
      closed &= nb >= 2;
    }
    CHECK(closed);
    Stroke t = mk(Shape::Circle, {D3(0, 0, 0), D3(10, 0, 0)}, false, Fill::Frame);
    t.extra = {D3(5, 5, 5)};
    CHECK(strokeCells(t, 100000, cells) && hasCell(cells, ivec3(0, 0, 0)) && hasCell(cells, ivec3(10, 0, 0)) &&
          hasCell(cells, ivec3(5, 5, 5)) && onePiece(cells, true));
    Stroke ts = t;  // (smooth: a ring of blocks turned to follow it)
    ts.o.smooth = true;
    std::vector<Move> mv;
    CHECK(strokeMoves(ts, mid, 100000, mv) && mv.size() > 20);
    Cells out;
    stamp(reg, held, mv, How::Exact, out);
    std::vector<ivec3> oc;
    for (auto& e : out) oc.push_back(e.first);
    CHECK(onePiece(oc));
  }

  // ---- lines: stepped cells touch end to end; smooth ones along the grid are the same, slanted ones turn
  {
    Stroke l = mk(Shape::Line, {D3(0, 0, 0), D3(10, 3, -7)});
    std::vector<ivec3> cells;
    // (a staircase: every step across or up shares a face with the last, so it holds together)
    CHECK(strokeCells(l, 1000, cells) && cells.size() == 21 && onePiece(cells, true) && hasCell(cells, ivec3(10, 3, -7)));
    Stroke a = mk(Shape::Line, {D3(2, 1, 0), D3(7, 1, 0)}, true);
    std::vector<Move> mv;
    CHECK(strokeMoves(a, mid, 1000, mv) && mv.size() == 6);
    bool plain = true;
    for (const Move& m : mv) {
      int M[3][3];
      ivec3 o;
      plain &= m.onGrid(M, o) && M[0][0] == 1 && M[1][1] == 1 && M[2][2] == 1;
    }
    CHECK(plain);
    Stroke d = mk(Shape::Line, {D3(0, 0, 0), D3(10, 0, 10)}, true);
    CHECK(strokeMoves(d, mid, 1000, mv) && mv.size() == 16);
    bool turned = true;
    double gap = 0;
    for (size_t i = 0; i < mv.size(); i++) {
      turned &= std::fabs(mv[i].R[0][0] - std::cos(kPi / 4)) < 1e-9 && std::fabs(mv[i].R[1][1] - 1) < 1e-9;
      if (i) gap = std::max(gap, length(mv[i].shift - mv[i - 1].shift));
    }
    CHECK(turned && gap <= 1.0 + 1e-9);
    CHECK(length(mv.front().apply(mid) - mid) < 1e-9 && length(mv.back().apply(mid) - (mid + D3(10, 0, 10))) < 1e-9);
    Cells out;
    stamp(reg, held, mv, How::Exact, out);
    std::vector<ivec3> oc;
    for (auto& e : out) oc.push_back(e.first);
    CHECK(onePiece(oc) && hasCell(oc, ivec3(0, 0, 0)) && hasCell(oc, ivec3(10, 0, 10)));
    // through extra points: a smooth curve that passes through each of them
    Stroke cv = mk(Shape::Line, {D3(0, 0, 0), D3(20, 0, 0)});
    cv.extra = {D3(7, 4, 3), D3(14, -2, 5)};
    CHECK(strokeCells(cv, 1000, cells) && onePiece(cells, true) && hasCell(cells, ivec3(7, 4, 3)) && hasCell(cells, ivec3(14, -2, 5)) &&
          hasCell(cells, ivec3(20, 0, 0)));
    cv.o.smooth = true;
    CHECK(strokeMoves(cv, mid, 1000, mv));
    stamp(reg, held, mv, How::Exact, out);
    oc.clear();
    for (auto& e : out) oc.push_back(e.first);
    CHECK(onePiece(oc) && hasCell(oc, ivec3(7, 4, 3)));
  }

  // ---- walls: counts, the outline, a leaned smooth wall is one flat turn, curved through points
  {
    Stroke w = mk(Shape::Wall, {D3(0, 0, 0), D3(4, 0, 0), D3(4, 3, 0)});
    CHECK(cellCount(w) == 20);
    w.o.fill = Fill::Frame;
    CHECK(cellCount(w) == 14);
    Stroke ln = mk(Shape::Wall, {D3(0, 0, 0), D3(6, 0, 0), D3(6, 10, 4)}, true);  // (leaned about x)
    std::vector<Move> mv;
    CHECK(strokeMoves(ln, mid, 10000, mv) && !mv.empty());
    bool same = true;
    for (const Move& m : mv)
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) same &= std::fabs(m.R[i][j] - mv[0].R[i][j]) < 1e-12;
    D3 up = mv[0].turn(D3(0, 1, 0)), V = normalize(D3(0, 10, 4));
    CHECK(same && length(up - V) < 1e-9 && length(mv[0].turn(D3(1, 0, 0)) - D3(1, 0, 0)) < 1e-9);
    Cells out;
    stamp(reg, held, mv, How::Exact, out);
    std::vector<ivec3> oc;
    for (auto& e : out) oc.push_back(e.first);
    CHECK(onePiece(oc) && hasCell(oc, ivec3(6, 10, 4)) && hasCell(oc, ivec3(0, 0, 0)));
    Stroke g = mk(Shape::Wall, {D3(0, 0, 0), D3(8, 0, 0), D3(8, 3, 0)}, true);  // (along the grid: the same as stepped)
    CHECK(strokeMoves(g, mid, 10000, mv) && mv.size() == 36);
    Stroke cw = mk(Shape::Wall, {D3(0, 0, 0), D3(12, 0, 0), D3(12, 2, 0)});
    cw.extra = {D3(6, 0, 5)};
    std::vector<ivec3> cells;
    CHECK(strokeCells(cw, 10000, cells) && onePiece(cells, true) && hasCell(cells, ivec3(6, 0, 5)) && hasCell(cells, ivec3(6, 2, 5)));
    // a stepped wall leaned over: its rows step back by faces, so it stays up as one piece
    Stroke lw = mk(Shape::Wall, {D3(0, 0, 0), D3(5, 0, 3), D3(5, 9, 6)});
    CHECK(strokeCells(lw, 10000, cells) && onePiece(cells, true) && hasCell(cells, ivec3(5, 9, 6)) && hasCell(cells, ivec3(0, 9, 3)));
    // stone by stone: blocks 2 voxels big go every 2 voxels
    Stroke two = mk(Shape::Wall, {D3(0, 0, 0), D3(6, 0, 0), D3(6, 4, 0)});
    two.step = 2;
    CHECK(strokeMoves(two, D3(1, 1, 1), 10000, mv) && mv.size() == 12);
    bool even = true;
    for (const Move& m : mv) even &= std::fmod(m.shift.x, 2.0) == 0 && std::fmod(m.shift.y, 2.0) == 0 && m.shift.z == 0;
    CHECK(even);
  }

  // ---- floors: a rectangle, its outline, any shape through its corners
  {
    Stroke f = mk(Shape::Floor, {D3(0, 0, 0), D3(3, 0, 2)});
    CHECK(cellCount(f) == 12);
    f.o.fill = Fill::Frame;
    CHECK(cellCount(f) == 10);
    Stroke t = mk(Shape::Floor, {D3(0, 0, 0), D3(0, 0, 10)});
    t.extra = {D3(10, 0, 0)};
    std::vector<ivec3> cells;
    CHECK(strokeCells(t, 10000, cells) && hasCell(cells, ivec3(10, 0, 0)) && hasCell(cells, ivec3(0, 0, 10)) &&
          hasCell(cells, ivec3(2, 0, 2)) && !hasCell(cells, ivec3(9, 0, 9)));
    CHECK(near((double)cells.size(), 66, 0.25));  // (the triangle's 55 and its edges)
  }

  // ---- the nearest turn: none for the grid's own frames, the least for others
  {
    double R[3][3];
    nearestTurn(D3(0, 0, 1), D3(0, 1, 0), R);
    bool id = true;
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) id &= R[i][j] == (i == j ? 1.0 : 0.0);
    CHECK(id);
    D3 u(std::cos(kPi / 6), 0, std::sin(kPi / 6));
    nearestTurn(u, D3(0, 1, 0), R);
    Move m;
    std::memcpy(m.R, R, sizeof R);
    CHECK(length(m.turn(D3(1, 0, 0)) - u) < 1e-9 && length(m.turn(D3(0, 1, 0)) - D3(0, 1, 0)) < 1e-9);
  }
}
