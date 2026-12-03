#pragma once
// Meshes and lights one LOD tile: 64^3 coarse voxels as greedy quads (the same 16-byte instances chunks use, in
// 1/8 cell units), split at the octants so each eighth of a tile can be hidden where finer terrain is drawn.
#include <vector>
#include <cstdint>
#include "core/math.h"
#include "gen/coarse.h"
#include "mesh/mesher.h"

class Registry;

// one light texel of a tile: which face of which cell (tile-local), packed
//   bits 0-5 x, 6-11 y, 12-17 z, 18-20 face (DIRS order), 21-24 height of a water surface in its cell (1/8),
//   25 seam face (it faces ground: lit from the top of the ground it belongs to), 26-27 cells of ground above it
struct LodFace {
  static uint32_t pack(int x, int y, int z, int f, int frac, bool seam, int depth) {
    return (uint32_t)x | ((uint32_t)y << 6) | ((uint32_t)z << 12) | ((uint32_t)f << 18) | ((uint32_t)frac << 21) |
           ((uint32_t)seam << 25) | ((uint32_t)std::min(depth, 3) << 26);
  }
};

// Each pass's quads are kept in groups, so a draw can take just the ones that may show: by face direction (in the
// order +y +x -x +z -z -y), then seam faces apart from the rest, then by the eighth of the tile they lie in.
constexpr int LOD_GROUPS = 6 * 2 * 8;
inline int lodFaceOrder(int f) { static const int o[6] = {1, 2, 0, 5, 3, 4}; return o[f]; }  // DIRS face -> order
inline int lodGroup(int f, bool seam, int oct) { return (lodFaceOrder(f) * 2 + (seam ? 1 : 0)) * 8 + oct; }

struct LodMesh {
  int level = 0;
  ivec3 tile;
  std::vector<QuadInst> quads[3];  // opaque, cutout, translucent
  std::vector<uint32_t> faces;     // per light texel (LodFace), in the order the quads index them
  std::vector<uint16_t> light;     // per light texel: sun visibility (low byte) and sky visibility (high byte)
  ivec3 bmin{0, 0, 0}, bmax{0, 0, 0};  // cells with faces (tile-local, bmax exclusive)
  uint32_t groupStart[3][LOD_GROUPS + 1] = {};  // per pass: where each group's quads start (and the end)
  bool empty() const { return quads[0].empty() && quads[1].empty() && quads[2].empty(); }
};

// Which coarse cells stop light, for a whole tile column (shared by its tiles and kept to re-light them when the
// sun moves)
struct LodOcc {
  int nx = 0, ny = 0, nz = 0, y0 = 0;
  std::vector<uint64_t> bits;
  void build(const Registry& reg, const CoarseGrid& g);
  bool at(int x, int y, int z) const {
    size_t i = ((size_t)y * nz + z) * nx + x;
    return (bits[i >> 6] >> (i & 63)) & 1;
  }
  size_t bytes() const { return bits.size() * 8; }
};

// tile ty of a grid (coarse y from ty * 64): quads, light texels and bounds
void meshLodTile(const Registry& reg, const CoarseGrid& g, int ty, LodMesh& out);
// sun and sky visibility of every light texel (coarse rays: the sun reaches 220 voxels like in chunks, the sky 28)
void lightLodTile(const LodOcc& occ, int level, int ty, vec3 sunDir, bool sunUp, LodMesh& m, bool sunOnly = false);
