#pragma once
// Coarse voxels for distant terrain (level of detail). A level-k voxel is a cube of 2^k x 2^k x 2^k voxels, drawn
// as one block. The ground is sampled from the same generator functions chunks use: the surface height (averaged
// over the cell), overhangs, sea and the surface materials. Trees and structures are written by the generator's
// own code for them, voxel by voxel, and shrunk by the outline rule (lod/lodreduce.h).
#include <cstdint>
#include <vector>
#include "core/math.h"

class Registry;

constexpr int LOD_N = 64;    // coarse voxels per LOD tile edge
constexpr int LOD_PAD = 8;   // extra coarse columns around a tile column: faces see their neighbours, light rays
                             // and shadows reach this far into the next tiles
constexpr int LOD_MAX_FEATURE_LEVEL = 3;  // trees are written voxel by voxel up to this level (8-voxel cells),
constexpr int LOD_MAX_CROWN_LEVEL = 4;    // then, to this one, each as boxes the size of its trunk and crown
constexpr int LOD_MAX_STRUCTURE_LEVEL = 3;  // houses, towers, ruins and wells are built into cells up to this level,
constexpr int LOD_MAX_BOX_LEVEL = 6;        // then, to this one, each as a box (CoarseGrid::boxes)
constexpr int LOD_MAX_OUTLINE_LEVEL = 4;    // edited chunks are shrunk by the outline rule up to this level
constexpr uint32_t LOD_DITHER_SALT = 4711;  // added to the world's seed for the numbers that round shares (lodDither)

// What a cell of a CoarseGrid was made as (CoarseGrid::kind). From LC_GROUND on it is matter for the most part and
// blocks the view along an axis: the outline rule adds no skin to such cells (lod/lodreduce.h).
enum : uint8_t {
  LC_OPEN = 0,    // air or water
  LC_THIN = 1,    // kept by the outline rule: a wall, a trunk, a crown, in a cell that is air for the most part
  LC_GROUND = 2,  // ground
  LC_BUILT = 3,   // a structure's cell
  LC_GROWN = 4,   // a tree's or a rock's
  LC_CANOPY = 5,  // ground painted as the canopy over it (grids made before forests were a blend: see canopy)
};

// A box that is not a whole cell: a structure too small for cells of its level (WorldGen::structureBoxes). Bounds in
// eighths of a cell, in the grid's cells (x and z from the grid's corner, y from its row 0), hi exclusive; what its
// top shows and what its sides show. Edited chunks leave it standing: what is built in them is laid over the cells
// (lodOverlayEdits), and a house one lives in, whose chunk is edited, stays in the distance.
struct CoarseBox {
  int32_t lo[3], hi[3];
  uint32_t top, side;
};

// A cell that may be drawn as crossed cards (see meshLodTile): three cards through its middle, one across each axis,
// each cut out as the cell's outline seen along that axis, in 4 x 4 parts. The masks are laid out as OutlineCells
// keeps outlines: x at bit 0 (rows by y, columns by z), y at bit 16 (rows by z, columns by x), z at bit 32 (rows by
// y, columns by x).
struct CoarseCard {
  uint32_t gi;     // the cell's index in the grid
  uint32_t st;     // the block it shows
  uint64_t masks;
};

// A column of LOD tiles (64 x 64 coarse columns, plus LOD_PAD around), all heights that have terrain.
struct CoarseGrid {
  int level = 1, s = 2;
  int tx = 0, tz = 0;              // tile column
  int x0 = 0, z0 = 0;              // coarse cell coordinates of grid column 0 (tx * 64 - LOD_PAD)
  int y0 = 0;                      // coarse cell y of grid row 0
  int nx = 0, ny = 0, nz = 0;
  std::vector<uint32_t> cells;     // block states (full cubes), index (y * nz + z) * nx + x
  std::vector<uint8_t> kind;       // what each cell was made as (LC_...), same index
  // Ground whose top lies half a cell up: the cell's lower half is ground, its upper half air (1, same index; empty
  // in a grid made with whole cells only). Only where the cell is still ground and nothing stands on it: see isHalf
  // and coarseHalfTops.
  std::vector<uint8_t> half;
  std::vector<CoarseBox> boxes;    // smaller than its cells (structures)
  // Forests where trees are much smaller than a cell (past LOD_MAX_CROWN_LEVEL): per column (z * nx + x) the share
  // of the ground their crowns cover (0..255) and the block they are, laid over the colour of the ground's top cell
  std::vector<uint8_t> canopy;
  std::vector<uint32_t> canopySt;
  // Up to LOD_MAX_FEATURE_LEVEL: the cells of the tile (not its pad) that hold leaves or the wood of trees, whether
  // the outline rule kept them or not, with their outlines (by index, each once: coarseSortCards). Drawn as crossed
  // cards where cards are on (in place of the block where it was kept); cells, kind and light go by the outline rule
  // as ever. Made only when withCards is set (WorldGen::generateCoarse's `cards`: a level drawn without needs none).
  std::vector<CoarseCard> cards;
  bool withCards = true;
  std::vector<int32_t> waterY;     // per column (z * nx + x): grid y of the top water / ice cell, -1 none
  std::vector<uint8_t> waterFrac;  // its surface height inside that cell, 1/8 cell units (1..8)
  uint32_t below = 0;              // what lies under the grid (solid ground)
  size_t idx(int x, int y, int z) const { return ((size_t)y * nz + z) * nx + x; }
  // grid coordinates; above the grid is air, below it solid ground, beside it nothing (0)
  uint32_t at(int x, int y, int z) const {
    if (y < 0) return below;
    if (y >= ny || x < 0 || z < 0 || x >= nx || z >= nz) return 0;
    return cells[idx(x, y, z)];
  }
  bool isHalf(size_t i) const { return !half.empty() && half[i] && kind[i] == LC_GROUND; }
  // the voxel box of the grid
  ivec3 voxelMin() const { return ivec3(x0 * s, y0 * s, z0 * s); }
};

// After anything was put into a grid: half tops stay only where the cell is still ground and has air above it
void coarseHalfTops(CoarseGrid& G);
// ...and its cards in the order of their cells (meshLodTile looks them up so), without those of cells that became
// ground or a structure's after the cards were made (the half-cell tops of the ground, laid last): what is there now
// is drawn
void coarseSortCards(CoarseGrid& G);
// The full cube with the material of the layer of a state that fills most of its voxel (what a coarse voxel of it
// shows)
uint32_t coarseCube(Registry& reg, uint32_t state);
// An opaque surface in the colour of a cutout texture (a forest canopy seen from far away: leaves over ground)
uint32_t canopyCube(Registry& reg, uint32_t state, int patternTex);
