#pragma once
// Coarse voxels for distant terrain (level of detail). A level-k voxel is a cube of 2^k x 2^k x 2^k voxels with
// the material most of it has, sampled from the same generator functions chunks use: the surface height (averaged
// over the cell), overhangs, sea, the surface materials, and trees counted voxel by voxel.
#include <cstdint>
#include <vector>
#include <unordered_map>
#include "core/math.h"

class Registry;

constexpr int LOD_N = 64;    // coarse voxels per LOD tile edge
constexpr int LOD_PAD = 8;   // extra coarse columns around a tile column: faces see their neighbours, light rays
                             // and shadows reach this far into the next tiles
constexpr int LOD_MAX_FEATURE_LEVEL = 3;  // trees are counted voxel by voxel up to this level (8-voxel cells)

// A column of LOD tiles (64 x 64 coarse columns, plus LOD_PAD around), all heights that have terrain.
struct CoarseGrid {
  int level = 1, s = 2;
  int tx = 0, tz = 0;              // tile column
  int x0 = 0, z0 = 0;              // coarse cell coordinates of grid column 0 (tx * 64 - LOD_PAD)
  int y0 = 0;                      // coarse cell y of grid row 0
  int nx = 0, ny = 0, nz = 0;
  std::vector<uint32_t> cells;     // block states (full cubes), index (y * nz + z) * nx + x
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
  // the voxel box of the grid
  ivec3 voxelMin() const { return ivec3(x0 * s, y0 * s, z0 * s); }
};

// Counts the voxels of trees, boulders and logs per coarse cell while the generator's feature code writes them
// (the same placement and shapes as chunks get). A coarse cell becomes a feature when most of its volume is one.
struct CoarseVotes {
  Registry* reg = nullptr;
  int bx = 0, by = 0, bz = 0, sx = 0, sy = 0, sz = 0;  // voxel box written (whole coarse cells)
  int shift = 1, s = 2;
  int nx = 0, ny = 0, nz = 0;      // coarse cells in the box
  // per cell: summed volume (quarter voxels) and the weighted majority (Boyer-Moore) of what wrote it
  std::vector<uint32_t> weight, cnt, cand;
  // per column, cells of up to 8 voxels: which voxel columns hold a feature, and the majority of what they hold:
  // what the column looks like from above
  std::vector<uint64_t> cover;
  std::vector<uint32_t> coverCand, coverCnt;
  void init(Registry* r, int level, ivec3 voxelMin, ivec3 cellsN);
  bool in(int x, int y, int z) const {
    return (unsigned)(x - bx) < (unsigned)sx && (unsigned)(y - by) < (unsigned)sy && (unsigned)(z - bz) < (unsigned)sz;
  }
  uint32_t get(int, int, int) const { return 0; }  // the terrain is not known per voxel: roots are not counted
  bool replaceable(uint32_t) const { return false; }
  void set(int x, int y, int z, uint32_t st, bool force = false);
  void soft(int x, int y, int z, uint32_t st) { set(x, y, z, st); }
  size_t cell(int cx, int cy, int cz) const { return ((size_t)cy * nz + cz) * nx + cx; }

 private:
  // state -> (full cube with its material, volume in quarter voxels)
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> map_;
  uint32_t lastS_ = 0xffffffffu, lastC_ = 0, lastW_ = 0;
};

// The full cube with the material of a state's first layer (what a coarse voxel of it shows)
uint32_t coarseCube(Registry& reg, uint32_t state);
// An opaque surface in the colour of a cutout texture (a forest canopy seen from far away: leaves over ground)
uint32_t canopyCube(Registry& reg, uint32_t state, int patternTex);
