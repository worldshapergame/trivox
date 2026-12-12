#pragma once
// Sweeps: a profile block (a cornice, a moulding: a model drawn along its x, its cross-section in y and z, and made
// with `profile = true`) chained along a line or a path. Each copy is the block turned and sized as a block turn (see
// Xform), its middle line (the model's y 8, z 8) on the way, its x along it; copies overlap a little, more on a
// bend, so the chain shows no gaps (a straight level run along x or z: end to end, nothing to hide). Its front (+z) faces right of the way (walking from its start), its top (+y)
// stays as near up as the way lets it. Turns go in 1/256 steps of a full turn (yaw and pitch), so the turned copies
// stay a bounded set.
#include <vector>
#include "build/place.h"

struct SweepCopy {
  ivec3 cell{0, 0, 0};  // the copy's own cell (its piece 0)
  Xform x;
};

// The copies along the polyline pts (voxel coordinates: a cell's middle is its corner + 0.5), each size/16 voxels long
// and across. The chain runs from the first point to the last.
std::vector<SweepCopy> sweepCopies(const std::vector<vec3>& pts, int size);
// All the pieces of the copies of the profile layer l, merged per cell (several copies' pieces in one cell become
// layers of it, at most MAX_LAYERS; a piece past that is left out). Piece cells are world cells.
std::vector<BuildPiece> sweepPieces(Registry& reg, const Layer& l, const std::vector<SweepCopy>& copies);
