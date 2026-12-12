#pragma once
// Trivox commands: turning, mirroring and resizing blocks along with the builds they are part of.
//  * A quarter turn or a mirror of a build is exact on the grid: the cells move, and every layer's own orientation,
//    free transform (turn, mirror, size, offset) and piece go with them. A mirrored block is the mirror image of its
//    model; when the model is mirror-symmetric that is simply another of its 24 orientations.
//  * One block turns by any angle about its own centre (the turn the rotation pad gives a block); a corner that
//    leaves its cell is a piece in the next cell, as when it is placed turned.
//  * Scaling a build by a whole number makes every block that many times bigger (exact: a bigger block is kept as
//    pieces, and a piece that fills its whole cell is a plain block again); other scales take the nearest cell.
// Nothing here touches the world: the commands read cells, work out what they become, and edit.
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/math.h"
#include "world/registry.h"

namespace cmd {

// a symmetry of the grid: a signed permutation matrix (det +1: a quarter turn, -1: a mirror)
struct GridMap {
  int m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  int det() const;
  bool identity() const;
  ivec3 apply(ivec3 v) const {
    return ivec3(m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
                 m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z);
  }
  GridMap operator*(const GridMap& o) const;
  // a right-handed turn about one of the six directions by a number of quarter turns
  static GridMap turn(ivec3 axis, int quarters);
  static GridMap mirror(int axis);  // x -> -x (0), y (1), z (2)
};

// The cells of a box mapped by M about a centre: cell c goes to M (c - lo) + base, where base puts the mapped box
// where `centre2` (twice the centre: lo + hi + 1 per axis, so halves stay whole numbers) says. A turn of a box whose
// sides differ in evenness cannot keep its centre exactly; it moves half a block toward +x/+y/+z.
struct CellMap {
  GridMap M;
  ivec3 lo{0, 0, 0}, base{0, 0, 0};
  ivec3 operator()(ivec3 c) const { return M.apply(c - lo) + base; }
  ivec3 inverse(ivec3 c) const {  // (M is orthogonal: its inverse is its transpose)
    ivec3 d = c - base;
    return ivec3(M.m[0][0] * d.x + M.m[1][0] * d.y + M.m[2][0] * d.z, M.m[0][1] * d.x + M.m[1][1] * d.y + M.m[2][1] * d.z,
                 M.m[0][2] * d.x + M.m[1][2] * d.y + M.m[2][2] * d.z) + lo;
  }
  static CellMap shift(ivec3 d) {  // a plain move
    CellMap c;
    c.base = d;
    return c;
  }
  // the box lo..hi mapped about its own centre (or about centre2 / 2)
  static CellMap about(const GridMap& M, ivec3 lo, ivec3 hi, ivec3 centre2);
  void bounds(ivec3 lo0, ivec3 hi0, ivec3& lo1, ivec3& hi1) const;  // where a box goes
};

// Blocks as they become under a grid map (each state worked out once).
class StateMap {
 public:
  StateMap(Registry& reg, const GridMap& M) : reg_(reg), M_(M) {}
  uint32_t operator()(uint32_t s);
  Layer layer(Layer l);
 private:
  Registry& reg_;
  GridMap M_;
  std::unordered_map<uint32_t, uint32_t> done_;
};

// whether a model looks the same mirrored across its own centre plane x = 8 (its x mirror changes nothing)
bool mirrorSymmetricX(const Registry& reg, int model);

// The blocks of one cell turned by a world rotation R (any angle, a proper rotation) about each block's own centre:
// the layers it leaves in each cell it reaches (its own cell first). False when it holds a piece of a bigger block
// whose other cells are elsewhere (turn the whole build instead).
bool turnBlock(Registry& reg, uint32_t s, const float R[3][3], ivec3 cell, std::vector<std::pair<ivec3, Layer>>& out);

// Scaling a build by n (a whole number >= 2) about the corner o of a cell: the cell c's blocks become the layers
// they leave in the cells n (c - o) + o ... + n - 1 (and a bigger block's pieces where it reaches). A block that
// cannot grow that much (it would be over MAX_XFORM_SIZE / 16 blocks) fills those cells with copies of itself. `seen` keeps a
// bigger block that several source cells hold a piece of from being made more than once.
struct ScaleSeen {
  std::unordered_set<std::string> keys;
};
void scaleCell(Registry& reg, ivec3 c, uint32_t s, int n, ivec3 o, std::vector<std::pair<ivec3, Layer>>& out, ScaleSeen& seen);

// (cell, layer) pairs as edits: the layers of each cell together (4 at most, in order), sorted by cell
void layersToStates(Registry& reg, std::vector<std::pair<ivec3, Layer>>& in, std::vector<std::pair<ivec3, uint32_t>>& out);

}  // namespace cmd
