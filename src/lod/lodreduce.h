#pragma once
// The outline rule: how voxels become the coarse cells of distant terrain (a cell is a cube of s x s x s voxels,
// drawn as one block), for the things the majority rule loses. A trunk one voxel thick fills a quarter of a
// 2-voxel cell and a crown is mostly air, yet both hide what is behind them. So for each cell three outlines are
// kept, one per axis: which of its voxel columns along that axis hold any matter. The cell becomes a block when
//   - at least half of its volume is matter (the majority rule: massive things), or
//   - one of its outlines covers at least half of the cell seen along that axis, and no solid cell lies next to
//     it along that axis (there the view is blocked already: the cell would only add a skin to what is massive).
// Seen from the sides, the half is taken of the part of the cell above the ground, so a trunk's lowest cell and
// a wall's stay. The block shows what most of the cell's matter is.
// Used for trees, for houses and for edited chunks (gen/lodgen.cpp, lod/lod.cpp); measured against the real
// voxels in tests/lodcompare.h.
#include <cstdint>
#include <vector>
#include <algorithm>
#include <unordered_map>
#include "core/math.h"
#include "gen/coarse.h"

class Registry;

struct OutlineCells {
  Registry* reg = nullptr;
  int bx = 0, by = 0, bz = 0, sx = 0, sy = 0, sz = 0;  // the voxel box written (whole cells)
  int shift = 1, s = 2;        // voxels per cell edge (2^shift)
  int m = 2, ushift = 0;       // outline bits per cell edge (at most 8), and voxels per bit (2^ushift)
  int nx = 0, ny = 0, nz = 0;  // cells
  // per cell: the three outlines (m <= 4: 16 bits each in one word, x at bit 0, y at 16, z at 32; m = 8: a word
  // each), its matter in quarter voxels, and the weighted majority (Boyer-Moore) of the materials written
  std::vector<uint64_t> bits;
  std::vector<uint32_t> cand;
  std::vector<uint16_t> cnt, weight;

  void init(Registry* r, int level, ivec3 voxelMin, ivec3 cellsN);
  size_t cell(int cx, int cy, int cz) const { return ((size_t)cy * nz + cz) * nx + cx; }
  bool inCells(int cx, int cy, int cz) const { return (unsigned)cx < (unsigned)nx && (unsigned)cy < (unsigned)ny && (unsigned)cz < (unsigned)nz; }

  // ---- writing. The first five are what the generator's feature code writes through (see WorldGen::featuresT):
  // the terrain is not known per voxel here, so every cell reads as air and roots, which need ground, stay out.
  bool in(int x, int y, int z) const {
    return (unsigned)(x - bx) < (unsigned)sx && (unsigned)(y - by) < (unsigned)sy && (unsigned)(z - bz) < (unsigned)sz;
  }
  uint32_t get(int, int, int) const { return 0; }
  bool replaceable(uint32_t) const { return false; }
  void set(int x, int y, int z, uint32_t st, bool force = false);
  void soft(int x, int y, int z, uint32_t st) { set(x, y, z, st); }
  // a voxel whose state is known to stand free (set() leaves out thin layers lying flat: snow on a twig, moss on
  // a log, which rest on what is under them and add nothing to an outline)
  void setFlat(int x, int y, int z, uint32_t st);
  // a box of one material, voxels [lo, hi): quarterVoxels of matter in each of its voxels (0..4)
  void box(ivec3 lo, ivec3 hi, uint32_t cube, int quarterVoxels);

  // ---- reading
  // how many of the m * m outline bits of a cell are set along axis a (0 x, 1 y, 2 z). Seen from a side (a = 0, 2)
  // the bits are in rows by height: fromRow counts only rows at and above it
  int covered(size_t ci, int a, int fromRow = 0) const;
  // the same for the outlines of all cells of a column from cy0 up laid over each other, seen from above
  int coveredAbove(int cx, int cy0, int cz) const;
  int lowestRow(size_t ci) const;  // the lowest row that holds matter (m: none)
  int rowsHeld(size_t ci, int fromRow) const;  // how many rows from fromRow up hold matter
  // whether every row from fromRow up holds matter, seen along axis a (0 or 2): something stands the whole height
  bool rowsFull(size_t ci, int a, int fromRow) const;
  // a cell's three outlines in 4 x 4 parts, as CoarseCard keeps them (2-voxel cells: each bit made four; 8-voxel
  // cells: a part is matter where any of its four bits is)
  uint64_t masks4(size_t ci) const;
  bool any(size_t ci) const { return weight[ci] != 0; }
  bool most(size_t ci) const { return (uint32_t)weight[ci] * 2 >= full_; }  // at least half its volume is matter
  uint32_t fullWeight() const { return full_; }  // a cell's whole volume, as `weight` counts it
  uint32_t material(size_t ci) const { return cand[ci]; }
  bool opaque(uint32_t cube) const;  // a material without holes (wood, stone: what can be a pole)
  bool cardable(uint32_t cube) const;  // what may be drawn as crossed cards: leaves, and the wood of trees
  // a state as the rule sees it: whether a voxel of it counts at all, and whether it is a thin layer lying flat
  bool counts(uint32_t st);
  bool flat(uint32_t st);

 private:
  struct Info {
    uint32_t cube = 0;  // the full cube of its material
    uint8_t axes = 0;   // bit a: seen along axis a it covers at least half of its voxel
    uint8_t w = 0;      // its matter in quarter voxels (at least 1 when it covers any axis)
    uint8_t votes = 0;  // what it counts for when the cell's material is chosen (leaves twice: they are what shows
                        // of a crown, the wood is inside)
    bool flat = false;  // a thin layer lying flat (covers its voxel only from above, and next to nothing of its height)
  };
  const Info& info(uint32_t st);
  void add(size_t ci, int ux, int uy, int uz, const Info& f);
  void vote(size_t ci, uint32_t cube, uint32_t w, uint32_t votes);
  std::unordered_map<uint32_t, Info> map_;
  uint32_t lastS_ = 0xffffffffu;
  Info last_;
  uint32_t full_ = 32;  // a cell's whole volume in quarter voxels
};

// A number for a column of cells of a level, to round shares with: what should be drawn in a share c of all cases
// (a crown that hides a third of its cell, a forest that covers half the ground) is drawn where c * 2^32 is above
// it. The numbers are spread evenly: of the four columns that make up one column of the next level, each takes its
// own quarter of the range, in an order of their own. And they are handed down: where in its quarter a column's
// number lies is given by the number of the column it is part of. So what is drawn at one level stays, as far as
// it can, where the next level draws it. (cx, cz: the column in cells of that level, anywhere in the world.)
uint32_t lodDither(int level, int cx, int cz, uint32_t seed);

// ---- crossed cards (CoarseGrid::cards), levels 1 to 3. The cells of V that hold matter, inside the tile (not its
// pad), and are kept by the outline rule, grown, or not drawn at all: those whose index `cand` lists (the caller's
// choice of cells that are not ground or a structure's, made before the outline rule ran). Grown cells whose
// outlines are whole from every side stay blocks: a block shows them as they are. at: where in the grid V's cell
// (0, 0, 0) lies.
void outlineCards(const OutlineCells& V, CoarseGrid& G, ivec3 at, const std::vector<uint32_t>& cand);
// the grid cells of V's cells that hold matter, inside the tile, that are open or of the kinds given (bits by kind)
void outlineCardCells(const OutlineCells& V, const CoarseGrid& G, ivec3 at, uint32_t kinds, std::vector<uint32_t>& out);

// ---- the rule for the cells of one column, where a voxel is at least an eighth of a cell (levels 1 to 3)
// V: the outlines of what stands there, the ground left out. G: the tile's grid with the cells that are matter for
// the most part already in it (its `kind`); at: where in the grid V's cell (0, 0, 0) lies. groundRows(cy): how many
// outline rows of V's cell cy of this column the ground takes, from the cell's bottom (it may be below 0 or above
// the cell's height). The cells to become blocks are added to `keep`: the caller writes them when all columns are
// decided, so no column's cells depend on what another column kept. Returns whether any was kept.
// A cell of the column is kept when
//   - seen from above half of it is hidden, by something at least half as high as the cell (leaves that only reach
//     into it, or lie thin in it, would stand a whole cell high), and neither the cell above nor below is a block
//     already, or
//   - seen from a side half of its part above the ground is hidden, and no block is beside it on that axis, or
//   - it holds a pole: wood or stone that stands the whole height of its part above the ground and is a quarter of
//     the cell wide. Half of what anything else needs, as it carries what is above it: a crown whose trunk is left
//     out floats.
// Then, from 4-voxel cells on: where all that is above the kept cells of the column hides half of it from above,
// though no cell of that is kept (leaves spread thin over several cells' height, or over the border of two), the
// cell that holds most of it stands for it, where it is.
// And with 8-voxel cells, in a column of which nothing is kept at all: the same again, with a share of the cells
// kept that are hidden less than half, the more the more they hide (2 c^2 of those hidden to the share c; which:
// this column's lodDither number). Thin trees that never fill half a cell stay in the picture in their numbers.
// Cells of the column that are thin things or built already (G's kind) count as kept here.
struct OutlineKeep {
  size_t gi;    // the cell's index in the grid
  uint32_t st;  // the block it becomes
};

template <class GroundRows>
bool outlineColumn(const OutlineCells& V, const CoarseGrid& G, ivec3 at, int i, int l, uint32_t seed, GroundRows&& groundRows,
                   std::vector<OutlineKeep>& keep) {
  const int m = V.m, mm = m * m, level = V.shift, gi = at.x + i, gl = at.z + l;
  // (cells beside the grid do not block: nothing is known of them. Under it is ground, over it air)
  auto blocked = [&](int x, int y, int z) {
    if (y < 0) return true;
    if (y >= G.ny || x < 0 || z < 0 || x >= G.nx || z >= G.nz) return false;
    return G.kind[G.idx(x, y, z)] >= LC_GROUND;
  };
  // ...and a block of any kind: solid, or a thin thing kept before (the house a tree stands beside; in an edited
  // chunk what the generator drew). Beside one, a cell would only add a skin to it, as beside what is solid.
  auto drawn = [&](int x, int y, int z) {
    if (y < 0) return true;
    if (y >= G.ny || x < 0 || z < 0 || x >= G.nx || z >= G.nz) return false;
    return G.kind[G.idx(x, y, z)] != LC_OPEN;
  };
  const int cy0 = std::max(0, -at.y), cy1 = std::min(V.ny, G.ny - at.y);  // V's cells of the column inside the grid
  uint64_t need = 0;
  bool soft = false, grown = false, had = false;
  auto enough = [&](int covered, int total) {
    if (covered * 2 >= total) return true;
    if (!soft || covered <= 0) return false;
    if (!need) need = (uint64_t)lodDither(level, G.x0 + gi, G.z0 + gl, seed) + 1;
    return (((uint64_t)covered * (uint64_t)covered) << 33) >= need * (uint64_t)total * (uint64_t)total;  // 2 c^2 of them
  };
  auto pass = [&]() {
    bool any = false;
    int topKept = cy0 - 1;
    for (int cy = cy0; cy < cy1; cy++) {
      const size_t vi = V.cell(i, cy, l);
      const int gj = at.y + cy;
      const size_t g = G.idx(gi, gj, gl);
      if (G.cells[g]) {
        // (a block already: what was kept of this column before counts as kept: a house the trees stand over, or
        // in an edited chunk what the generator drew)
        const uint8_t k = G.kind[g];
        grown = grown || k == LC_GROWN;
        if (k == LC_THIN || k == LC_BUILT) {
          had = true;
          topKept = cy;
        }
        continue;
      }
      if (!V.any(vi) || !V.material(vi)) continue;
      // Where the ground's rows come from an averaged height, the ground right under a trunk may lie a voxel higher
      // than that: in a cell standing on the ground the rows under its lowest matter count as ground too (up to
      // half the cell)
      const bool onSolid = blocked(gi, gj - 1, gl);
      int rowsInGround = std::clamp((int)groundRows(cy), 0, m);
      if (onSolid) rowsInGround = std::max(rowsInGround, std::min(V.lowestRow(vi), m / 2));
      const int rows = m - rowsInGround;
      bool k = !drawn(gi, gj - 1, gl) && !drawn(gi, gj + 1, gl) && enough(V.covered(vi, 1), mm) && V.rowsHeld(vi, rowsInGround) * 2 >= rows;
      if (!k && rows > 0) {
        const bool freeX = !drawn(gi - 1, gj, gl) && !drawn(gi + 1, gj, gl), freeZ = !drawn(gi, gj, gl - 1) && !drawn(gi, gj, gl + 1);
        const int cx = V.covered(vi, 0, rowsInGround), cz = V.covered(vi, 2, rowsInGround);
        k = (freeX && enough(cx, rows * m)) || (freeZ && enough(cz, rows * m));
        // (where an outline bit is wider than a voxel, two voxels side by side may look a quarter of the cell wide:
        // there a pole must hold the matter of one as well)
        if (!k && freeX && freeZ && cx * 4 >= rows * m && cz * 4 >= rows * m && V.rowsFull(vi, 0, rowsInGround) &&
            V.rowsFull(vi, 2, rowsInGround) && V.opaque(V.material(vi)) &&
            (!V.ushift || (uint64_t)V.weight[vi] * 16 * (uint64_t)m >= (uint64_t)V.fullWeight() * (uint64_t)rows))
          k = true;
      }
      if (k) {
        keep.push_back({g, V.material(vi)});
        any = true;
        topKept = cy;
      }
    }
    if (level >= 2) {
      int top = cy1 - 1;
      while (top >= cy0 && !blocked(gi, at.y + top, gl)) top--;
      top = std::max(top, topKept);
      while (enough(V.coveredAbove(i, top + 1, l), mm)) {
        int best = -1, bestW = 0;
        for (int cy = top + 1; cy < cy1; cy++) {
          const size_t vi = V.cell(i, cy, l);
          if (!V.material(vi) || G.cells[G.idx(gi, at.y + cy, gl)]) continue;
          if ((int)V.weight[vi] >= bestW) {
            bestW = (int)V.weight[vi];
            best = cy;
          }
        }
        if (best < 0) break;
        keep.push_back({G.idx(gi, at.y + best, gl), V.material(V.cell(i, best, l))});
        any = true;
        top = best;
      }
    }
    return any;
  };
  if (pass()) return true;
  if (grown || had || level != 3) return false;
  soft = true;
  return pass();
}
