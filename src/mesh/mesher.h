#pragma once
#include <vector>
#include <cstdint>
#include "core/math.h"
#include "world/chunk.h"

constexpr int PAD = CS + 2;  // padded snapshot edge
inline int pidx(int x, int y, int z) { return ((y + 1) * PAD + (z + 1)) * PAD + (x + 1); }

// GPU quad instance (16 bytes). See gfx/shaders.cpp for decoding.
struct QuadInst { uint32_t a, b, c, d; };
struct TriVert {
  int16_t x, y, z;   // 1/16 voxel units, chunk-relative
  int8_t nx, ny, nz; // normal * 127
  uint8_t rot;
  uint32_t mat;      // material id | alpha<<24
  uint32_t light;    // local light index
  uint16_t pad;
  uint16_t pad2;
};
static_assert(sizeof(TriVert) == 24, "TriVert size");

// One light texel: the centre of a face (or face cell of a greedy quad) that the lighting system samples.
struct LightFace {
  int16_t x, y, z;   // centre, 1/16 units relative to chunk origin
  int8_t nx, ny, nz; // normal * 127
  uint8_t kind;      // 0 cube face, 1 model face, 2 polygon quad, 3 polygon triangle
  int8_t u[3], v[3]; // half extents of the face along its two tangents (1/16 units): light is sampled over the area
};

struct MeshData {
  ivec3 cpos;
  uint32_t version = 0;
  std::vector<QuadInst> opaque, cutout, translucent;
  std::vector<TriVert> tris;
  std::vector<LightFace> faces;
  std::vector<uint64_t> lookup;  // sorted (cellIndex*8+face)<<32 | lightIndex, for bounce-ray hits
  int32_t lookupFace(int cell, int face) const;
  bool empty() const { return opaque.empty() && cutout.empty() && translucent.empty() && tris.empty(); }
};

class Registry;
// cells: PAD^3 padded snapshot of block state ids
void meshChunk(const Registry& reg, const uint32_t* cells, MeshData& out);
