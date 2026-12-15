#include "build/truder.h"
#include <algorithm>
#include <unordered_set>

namespace build {

const char* facePartName(FacePart p) {
  switch (p) {
    case FacePart::Whole: return "Whole";
    case FacePart::Edges: return "Edges";
    case FacePart::Inside: return "Inside";
    case FacePart::Border: return "Border";
  }
  return "?";
}

namespace {
// the two ways across a face (in its plane), and the diagonals
void across(int axis, ivec3 out[8], bool diagonal, int& n) {
  ivec3 u(0, 0, 0), v(0, 0, 0);
  u[(axis + 1) % 3] = 1;
  v[(axis + 2) % 3] = 1;
  n = 0;
  out[n++] = u;
  out[n++] = u * -1;
  out[n++] = v;
  out[n++] = v * -1;
  if (diagonal) {
    out[n++] = u + v;
    out[n++] = u - v;
    out[n++] = v - u;
    out[n++] = (u + v) * -1;
  }
}
int axisOf(int face) {
  ivec3 d = DIRS[face];
  return d.x ? 0 : d.y ? 1 : 2;
}
void sortCells(std::vector<ivec3>& v) {
  std::sort(v.begin(), v.end(), [](ivec3 a, ivec3 b) {
    if (a.y != b.y) return a.y < b.y;
    if (a.z != b.z) return a.z < b.z;
    return a.x < b.x;
  });
}
}  // namespace

bool findFace(const std::function<bool(ivec3)>& solid, ivec3 cell, int face, bool diagonal, size_t cap, FaceRegion& out,
              std::string* why) {
  out = FaceRegion();
  if (face < 0 || face > 5) return false;
  out.face = face;
  out.n = DIRS[face];
  auto belongs = [&](ivec3 c) { return solid(c) && !solid(c + out.n); };
  if (!belongs(cell)) {
    if (why) *why = "no open face there";
    return false;
  }
  ivec3 ways[8];
  int nw = 0;
  across(axisOf(face), ways, diagonal, nw);
  std::unordered_set<ivec3, IVec3Hash> seen{cell};
  std::vector<ivec3> todo{cell};
  while (!todo.empty()) {
    ivec3 c = todo.back();
    todo.pop_back();
    out.cells.push_back(c);
    if (out.cells.size() > cap) {
      if (why) *why = "the face has more than " + std::to_string(cap) + " blocks";
      out.cells.clear();
      return false;
    }
    for (int k = 0; k < nw; k++) {
      ivec3 m = c + ways[k];
      if (!seen.count(m) && belongs(m)) {
        seen.insert(m);
        todo.push_back(m);
      }
    }
  }
  sortCells(out.cells);
  return true;
}

std::vector<ivec3> facePart(const FaceRegion& r, FacePart part, bool diagonal) {
  if (part == FacePart::Whole) return r.cells;
  std::unordered_set<ivec3, IVec3Hash> in(r.cells.begin(), r.cells.end());
  ivec3 side[8];
  int ns = 0;
  across(axisOf(r.face), side, false, ns);  // (an edge: a missing neighbour beside it, whatever joins)
  std::vector<ivec3> out;
  if (part == FacePart::Border) {
    out = r.cells;
    ivec3 ring[8];
    int nr = 0;
    across(axisOf(r.face), ring, true, nr);  // (a border a cell wide all round, corners too)
    std::unordered_set<ivec3, IVec3Hash> added;
    for (ivec3 c : r.cells)
      for (int k = 0; k < nr; k++) {
        ivec3 m = c + ring[k];
        if (!in.count(m) && added.insert(m).second) out.push_back(m);
      }
    sortCells(out);
    return out;
  }
  (void)diagonal;
  for (ivec3 c : r.cells) {
    bool edge = false;
    for (int k = 0; k < ns && !edge; k++) edge = !in.count(c + side[k]);
    if (edge == (part == FacePart::Edges)) out.push_back(c);
  }
  return out;
}

Push pushOut(const FaceRegion& r, const std::vector<ivec3>& part, int depth) {
  Push p;
  depth = std::max(1, depth);
  for (int k = 1; k <= depth; k++)
    for (ivec3 c : part) {
      p.cells.push_back(c + r.n * k);
      p.from.push_back(c);
    }
  return p;
}

std::vector<ivec3> pullIn(const FaceRegion& r, const std::vector<ivec3>& part, int depth) {
  std::vector<ivec3> out;
  depth = std::max(1, depth);
  for (int k = 0; k < depth; k++)
    for (ivec3 c : part) out.push_back(c - r.n * k);
  return out;
}

}  // namespace build
