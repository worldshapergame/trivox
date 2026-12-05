#pragma once
// The cells a block fills: one turned, mirrored, sized or moved past its own cell reaches more cells, and each of them
// holds its own piece of it (see Xform). Placing by hand and commands both use this.
#include <vector>
#include "world/registry.h"

struct BuildPiece {
  ivec3 cell{0, 0, 0};
  Layer l[MAX_LAYERS];
  int n = 0;
};

// A block's layers (one orientation each, in ls[i].rot) with the transform x, its piece 0 at target: the pieces, the
// target's first (even when the block left it). A quarter turn is just another orientation (one piece). Sand, water
// and what else the simulation moves go in whole cells (see fallingCells).
std::vector<BuildPiece> blockPieces(Registry& reg, const Layer* ls, int n, const Xform& x, ivec3 target);
// Sand, water and everything else the simulation moves: a turned or resized block of them bigger than a cell fills the
// cells whose centre it covers, each with a whole block of the material; one too thin to cover any is one cell of it,
// its model turned the nearest of the 24 ways.
std::vector<BuildPiece> fallingCells(Registry& reg, const Layer& base, const Xform& x, const Layer& probe, ivec3 target,
                                     ivec3 lo, ivec3 hi);
