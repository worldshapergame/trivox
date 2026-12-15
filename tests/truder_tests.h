// ---------------------------------------------------------------- Face (src/build/truder.h)
// WorldShaper's truder in Place and Break: the flat face aimed at (across blocks, never round a corner), its parts,
// pushing it out and pulling it in. Included by tests.cpp after stroke_tests.h (it uses CHECK).
#include <unordered_set>
#include "build/truder.h"

static void testTruder() {
  using namespace build;
  std::unordered_set<ivec3, IVec3Hash> solidSet;
  auto solid = [&](ivec3 c) { return solidSet.count(c) > 0; };
  auto fill = [&](ivec3 lo, ivec3 hi) {
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++) solidSet.insert(ivec3(x, y, z));
  };
  // ---- a cube 3 on a side: each of the 6 faces is 9 cells, in its own plane, with its own way out
  fill(ivec3(0, 0, 0), ivec3(2, 2, 2));
  for (int f = 0; f < 6; f++) {
    ivec3 d = DIRS[f];
    ivec3 start(d.x > 0 ? 2 : 0, d.y > 0 ? 2 : 0, d.z > 0 ? 2 : 0);
    FaceRegion r;
    CHECK(findFace(solid, start, f, false, 1000, r) && r.cells.size() == 9 && r.n == d && r.face == f);
    bool plane = true;
    for (ivec3 c : r.cells) plane = plane && (d.x ? c.x == start.x : d.y ? c.y == start.y : c.z == start.z);
    CHECK(plane);  // (never round a corner: the sides' cells are not in it)
    CHECK(findFace(solid, start, f, true, 1000, r) && r.cells.size() == 9);
  }
  {
    FaceRegion r;
    CHECK(!findFace(solid, ivec3(1, 1, 1), 2, false, 1000, r));  // (inside: no open face)
    CHECK(!findFace(solid, ivec3(5, 5, 5), 2, false, 1000, r));  // (air)
  }
  // ---- a slab 5 by 5 with a hole in the middle
  solidSet.clear();
  fill(ivec3(0, 0, 0), ivec3(4, 0, 4));
  solidSet.erase(ivec3(2, 0, 2));
  FaceRegion top;
  CHECK(findFace(solid, ivec3(0, 0, 0), 2, false, 1000, top) && top.cells.size() == 24);
  FaceRegion bottom;
  CHECK(findFace(solid, ivec3(4, 0, 4), 3, false, 1000, bottom) && bottom.cells.size() == 24 && bottom.n == ivec3(0, -1, 0));
  FaceRegion side;
  CHECK(findFace(solid, ivec3(4, 0, 0), 0, false, 1000, side) && side.cells.size() == 5);
  {
    FaceRegion r;
    std::string why;
    CHECK(!findFace(solid, ivec3(0, 0, 0), 2, false, 10, r, &why) && r.cells.empty() && !why.empty());  // (too big)
  }
  // its parts: the edges (beside an open side or the hole), the inside, the border a cell wide all round
  std::vector<ivec3> edges = facePart(top, FacePart::Edges, false), inside = facePart(top, FacePart::Inside, false),
                     border = facePart(top, FacePart::Border, false), whole = facePart(top, FacePart::Whole, false);
  CHECK(whole.size() == 24 && edges.size() == 20 && inside.size() == 4 && border.size() == 24 + 24 + 1);
  {
    std::unordered_set<ivec3, IVec3Hash> in(inside.begin(), inside.end());
    CHECK(in.count(ivec3(1, 0, 1)) && in.count(ivec3(3, 0, 3)) && !in.count(ivec3(2, 0, 1)));
    std::unordered_set<ivec3, IVec3Hash> bd(border.begin(), border.end());
    CHECK(bd.count(ivec3(-1, 0, -1)) && bd.count(ivec3(5, 0, 5)) && bd.count(ivec3(2, 0, 2)) && !bd.count(ivec3(-2, 0, 0)));
  }
  // pushing out 2 layers: each cell of the part, a layer and two layers up, copying the cell under it
  {
    Push p = pushOut(top, whole, 2);
    CHECK(p.cells.size() == 48 && p.from.size() == 48);
    bool ok = true;
    for (size_t i = 0; i < p.cells.size(); i++)
      ok = ok && (p.cells[i].y == 1 || p.cells[i].y == 2) && p.from[i].y == 0 && p.cells[i].x == p.from[i].x &&
           p.cells[i].z == p.from[i].z;
    CHECK(ok);
    Push q = pushOut(side, facePart(side, FacePart::Whole, false), 1);
    bool sideOk = q.cells.size() == 5;
    for (ivec3 c : q.cells) sideOk = sideOk && c.x == 5;
    CHECK(sideOk);
  }
  // pulling in 2 layers: the face's own cells, then those below them
  {
    std::vector<ivec3> c = pullIn(top, edges, 2);
    bool ok = c.size() == 40;
    for (size_t i = 0; i < c.size(); i++) ok = ok && (i < 20 ? c[i].y == 0 : c[i].y == -1);
    CHECK(ok);
  }
  // ---- a block on it: its cell is no longer open on top (the face goes round it); a step up is another face
  solidSet.insert(ivec3(0, 1, 0));
  {
    FaceRegion r;
    CHECK(findFace(solid, ivec3(4, 0, 4), 2, false, 1000, r) && r.cells.size() == 23);
    CHECK(findFace(solid, ivec3(0, 1, 0), 2, false, 1000, r) && r.cells.size() == 1);
  }
  // ---- two squares touching at a corner: one face only with diagonal joins
  solidSet.clear();
  fill(ivec3(0, 0, 0), ivec3(1, 0, 1));
  fill(ivec3(2, 0, 2), ivec3(3, 0, 3));
  {
    FaceRegion r;
    CHECK(findFace(solid, ivec3(0, 0, 0), 2, false, 1000, r) && r.cells.size() == 4);
    CHECK(findFace(solid, ivec3(0, 0, 0), 2, true, 1000, r) && r.cells.size() == 8);
  }
}
