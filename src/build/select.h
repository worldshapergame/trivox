#pragma once
// Select (the build tools' Select mode, Axiom's builder tool): what an area is and what a floating copy does, without
// the world or drawing. The game reads cells, calls these, and edits (game/buildselect.cpp).
#include <functional>
#include <vector>
#include "build/shaper.h"

namespace build {

// cells joined to start through their faces (6 neighbours) for which same(c) is true, start first (none when it is
// not); false when there are more than cap (out holds cap of them)
bool connectedCells(const std::function<bool(ivec3)>& same, ivec3 start, size_t cap, std::vector<ivec3>& out);

// the box lo..hi (cells, both in) grown to hold c
void growBox(ivec3& lo, ivec3& hi, ivec3 c);

// the side of the box lo..hi (cells) a ray from o along d meets first from outside, within maxT: 0..5 (DIRS order),
// and how far along the ray (at); -1 when it misses, or starts inside the box
int boxSideHit(ivec3 lo, ivec3 hi, D3 o, D3 d, double maxT, double* at = nullptr);

// Dragging along a line (a side of a box along its way out, a floating copy along an axis): the point of the line
// through p along unit n nearest the ray o + t d (t > 0), as its distance from p along n. False when the ray runs
// along the line or the nearest point is behind the eye
bool alongLine(D3 p, D3 n, D3 o, D3 d, double& s);

// A floating copy's moves. `from` takes what was copied (its cells as kept: relative to its anchor) back to where it
// came from, `to` to where the ghost is. copies as WorldShaper counts them (shaper.h's copies: +n spreads n copies
// from where it was up to the ghost, sharing out its turn and size; -n repeats the ghost's move n times), each then
// taken from where it came from; 1, 0 and -1 are the ghost alone. smear: a copy at every voxel of the way from where it
// was to the ghost (as many as the longest side of the way; at most kSmearMax)
constexpr int kSmearMax = 256;
std::vector<Move> floatMoves(const Move& from, const Move& to, int copies, bool smear);

// the move that puts a copy's cells (relative to its anchor cell, kept from its bottom middle) with its anchor at
// cell `at`, turned by R (a turn or mirror in world axes) about the anchor cell's middle (so quarter turns and
// mirrors stay on the grid) and sized by size about its low corner (so whole-number sizes stay on the grid)
Move anchorMove(ivec3 at, const double R[3][3], double size);

}  // namespace build
