#pragma once
// Self-building mouldings. Each kind (data/base/profiles.lua: the cornice, the moulding, the skirting) has a block.
// Laid along a wall, the blocks stay a run of the moulding, end to end. Blocks of one kind standing in a square
// cross-section (k high and k deep: 2 x 2, 3 x 3, ... up to 16 x 16) along a run, as long as each other and facing
// the same way, become one moulding k times as big, as long as the run (up to 64 blocks a piece; longer runs go on
// in another piece). Where two runs of one size meet at a right angle, the block in the corner (k x k x k of them for
// a big one) turns the moulding round it, mitred: outside a building's corner (the runs' backs against the two
// walls' outer faces) or inside a room's corner. Placing more blocks builds the group again; taking one out builds
// again what is left (the blocks it was made of stay, as blocks of their own). Each kind's two corners are also
// blocks of their own, which stay as they are placed.
#include <functional>
#include <utility>
#include <vector>
#include "world/registry.h"

enum class ProfileChange { Placed, Broke, BrokeWhole };
// What a change in `cell` makes of the mouldings around it: Placed (a moulding's block was just placed there), Broke
// (the moulding's piece there was broken: the cell loses it all) or BrokeWhole (the whole piece of moulding it was part
// of goes). The cells and their new states (empty: nothing changes).
std::vector<std::pair<ivec3, uint32_t>> profileBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                     ProfileChange how);
// Whether a layer is part of a self-building moulding (its block upright as placed, or a piece of a built one; not a
// block swept along a line or a curve)
bool profileLayer(const Registry& reg, const Layer& l);
