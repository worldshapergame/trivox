// Finding pieces of solid matter that nothing holds up, inside a box of cells (one chunk, or a test region).
// Uses the same bond rules as the rigid bodies (per-face contact masks), so whatever this calls loose would
// also come loose in the game.
#pragma once
#include <cstdint>
#include <vector>
#include "core/math.h"

#include "world/registry.h"

// two neighbouring cells hold each other across face f of a when their models touch there
inline bool bonded(const BlockState& a, const BlockState& b, int f) { return a.bonds && b.bonds && (a.contact[f] & b.contact[f ^ 1]) != 0; }

struct LoosePiece {
  ivec3 cell;        // one cell of the piece (box coordinates)
  int size = 0;      // cells
  bool boundary = false;  // touches the box's sides: may be held by something outside the box
  // where it touches the sides: cells whose matter reaches across face f (box coordinates), at most
  // kMaxLooseEdges of them (manyEdges: there were more)
  std::vector<std::pair<ivec3, uint8_t>> edges;
  bool manyEdges = false;
  uint32_t first = 0;  // its cells in the members list (when asked for): members[first .. first + size)
};
constexpr int kMaxLooseEdges = 16;

// cells: dims.x * dims.y * dims.z states, index (y * dims.z + z) * dims.x + x. Reports every bonded piece of at
// most maxSize cells that does not rest on loose ground (sand, gravel, snow) and does not float on a liquid
// (lily pads). Bigger pieces count as ground. members (optional): the cell indices of each reported piece that
// does not touch the sides.
void findLoosePieces(const Registry& reg, const uint32_t* cells, ivec3 dims, int maxSize, std::vector<LoosePiece>& out,
                     std::vector<uint32_t>* members = nullptr);

// Something the generator left that may hang on nothing (world coordinates): it floats for sure when edges is
// empty; otherwise it floats unless its matter bonds across one of these (cell, face) edges into the next chunk.
// The world checks these once the chunks around are there and lets what floats fall.
struct LooseCheck {
  ivec3 cell;
  std::vector<std::pair<ivec3, uint8_t>> edges;
};
