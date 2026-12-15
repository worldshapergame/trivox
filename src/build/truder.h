#pragma once
// Face: WorldShaper's truder in Place and Break. Aim at a face: the flat surface it belongs to is found, across
// different blocks, never around a corner (the cells beside one another, in the same plane, with the same side
// open). Place pushes it out a layer at a time (the held block, or each cell's own block: copy surface), Break pulls
// it in. Which part of it: all of it, its edges (cells beside an open side or a hole), its inside, or all of it with a
// border a cell wide around it.
#include <functional>
#include <string>
#include <vector>
#include "core/math.h"

namespace build {

enum class FacePart : uint8_t { Whole, Edges, Inside, Border };
const char* facePartName(FacePart p);

struct FaceRegion {
  int face = 0;               // the open side (0..5, DIRS order)
  ivec3 n{0, 0, 0};           // its way out
  std::vector<ivec3> cells;   // the solid cells whose `face` side is open (sorted, each once)
};
// solid(c): a cell a face can belong to (not air, nothing a tap replaces). diagonal: cells touching at a corner join
// too. False when nothing is there, or the face has more than cap cells (why says so).
bool findFace(const std::function<bool(ivec3)>& solid, ivec3 cell, int face, bool diagonal, size_t cap, FaceRegion& out,
              std::string* why = nullptr);
// the part of a face's cells (in their plane)
std::vector<ivec3> facePart(const FaceRegion& r, FacePart part, bool diagonal);
// Pushing out `depth` layers: the cells each layer fills, and the cell of the face each copies (copy surface)
struct Push {
  std::vector<ivec3> cells, from;
};
Push pushOut(const FaceRegion& r, const std::vector<ivec3>& part, int depth);
// Pulling in `depth` layers: the cells taken away, the face's own first
std::vector<ivec3> pullIn(const FaceRegion& r, const std::vector<ivec3>& part, int depth);

}  // namespace build
