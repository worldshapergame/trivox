#pragma once
#include <functional>
#include <vector>
#include <cstdint>
#include "core/math.h"
#include "world/chunk.h"

constexpr int PAD = CS + 2;  // padded snapshot edge
inline int pidx(int x, int y, int z) { return ((y + 1) * PAD + (z + 1)) * PAD + (x + 1); }

// GPU quad instance (16 bytes). See gfx/shaders.cpp for decoding.
struct QuadInst { uint32_t a, b, c, d; };
constexpr int TRI_UNIT = 64;  // triangle corners: 1/64 voxel (turned and resized models need finer than 1/16)
struct TriVert {
  int16_t x, y, z;   // 1/TRI_UNIT voxel units, chunk-relative
  int8_t nx, ny, nz; // normal * 127
  uint8_t rot;
  uint32_t mat;      // material id | alpha<<24
  uint32_t light;    // local light index
  int8_t sx, sy, sz; // the surface's own direction here * 127 (a curved surface: blended across the triangle)
  uint8_t pad;
};
static_assert(sizeof(TriVert) == 24, "TriVert size");

// One light texel: the centre of a face (or face cell of a greedy quad) that the lighting system samples.
struct LightFace {
  int16_t x, y, z;   // centre, 1/16 units relative to chunk origin
  int8_t nx, ny, nz; // normal * 127
  uint8_t kind;      // 0 cube face, 1 model face, 2 polygon quad, 3 polygon triangle
  int8_t u[3], v[3]; // half extents of the face along its two tangents (1/16 units): light is sampled over the area
};

// Which faces of a chunk see each other through open space: bit connBit(a, b) is set when an open path (cells that
// are not full opaque cubes) joins chunk face a to chunk face b (faces in DIRS order). Used for cave culling.
inline int connBit(int a, int b) {
  if (a > b) { int t = a; a = b; b = t; }
  static constexpr int base[6] = {0, 5, 9, 12, 14, 15};
  return base[a] + (b - a - 1);
}
inline bool connected(uint16_t conn, int a, int b) { return a == b || (conn >> connBit(a, b) & 1); }
constexpr uint16_t CONN_ALL = 0x7fff;

struct MeshData {
  ivec3 cpos;
  uint32_t version = 0;
  uint16_t conn = CONN_ALL;      // face-to-face visibility through the chunk
  std::vector<QuadInst> opaque, cutout, translucent;
  std::vector<TriVert> tris;
  std::vector<LightFace> faces;
  std::vector<uint64_t> lookup;  // sorted (cellIndex*8+face)<<32 | lightIndex, for bounce-ray hits
  int32_t lookupFace(int cell, int face) const;
  bool empty() const { return opaque.empty() && cutout.empty() && translucent.empty() && tris.empty(); }
};

class Registry;
// how a material is drawn: 0 opaque, 1 cutout, 2 translucent
int materialAlpha(const Registry& reg, uint32_t matId);
// is face f of a cell (seen from inside the cell) hidden by the neighbouring state nb? (liquid: a liquid's face)
bool hiddenBy(const Registry& reg, uint32_t nb, int f, int texA, int alpha, bool liquid = false);
// Cells beyond the snapshot (chunk-relative voxel coordinates), for connected textures that reach further than the
// one cell around it (a trunk of logs across a chunk's edge): the world's blocks there, or none.
using CellFetch = std::function<uint32_t(int x, int y, int z)>;
// cells: PAD^3 padded snapshot of block state ids. A greedy quad's light index (QuadInst::d) carries in its top 12 bits
// how its faces join those beside them (connected textures; see faceConn in mesher.cpp and gConn in the shader).
void meshChunk(const Registry& reg, const uint32_t* cells, MeshData& out, const CellFetch& beyond = nullptr);
constexpr int CONN_SHIFT = 20;  // the light index of a greedy quad is below 1 << CONN_SHIFT (at most 6 * CS^3 faces)
// face-to-face connectivity of the chunk's own cells (see connBit)
uint16_t chunkConnectivity(const Registry& reg, const uint32_t* cells);
