#pragma once
// Self-building ladders. The ladder block (data/base/ladders.lua) placed on a wall stands upright against it, one
// voxel high. Blocks of it stacked up the same wall (the same material, the same way, in one column) become one
// ladder as tall as the stack that leans on the wall: its top against the wall at the stack's top, its foot out from
// the wall a quarter of its height (the 1 in 4 rule: about 76 degrees), or steeper where something stands in the way (a
// fifth, a sixth, an eighth, a twelfth, upright at last). Placing a block above or below builds it again, longer;
// taking one out builds again what is left (two ladders, if it was a rung in the middle).
#include <functional>
#include <utility>
#include <vector>
#include "build/place.h"
#include "world/registry.h"

enum class LadderChange { Placed, Broke, BrokeWhole };
// What a change in `cell` makes of the ladders there: Placed (a ladder block was just placed there), Broke (the
// ladder's piece there was broken: its row goes) or BrokeWhole (the whole ladder it was part of goes). The cells and
// their new states (empty: nothing changes).
std::vector<std::pair<ivec3, uint32_t>> ladderBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                    LadderChange how);
// Whether a layer is a ladder that builds itself (the block, or a built leaning ladder)
bool ladderLayer(const Registry& reg, const Layer& l);
// The pieces of a ladder n voxels high in the material and turn of `mat` (its rot: the model's y out of the wall, its
// z up), against the wall behind the column (col.x, col.z), its foot in row y0 and `r`/16 voxel out from the wall
// (0: upright; one voxel high: the ladder block), `across` and `out` its offsets (1/16 voxel; the block turn's off[0]
// and off[1]). Empty if the model cannot be made.
std::vector<BuildPiece> ladderPieces(Registry& reg, Layer mat, ivec3 col, int y0, int n, int r, int across = 0, int out = 0);
// How far out a ladder n voxels high leans at its foot (1/16 voxel): a quarter of its height first, then steeper
// (a fifth, a sixth, an eighth, a twelfth, upright); `i` counts from 0, -1 past the last
int ladderLean(int n, int i);
