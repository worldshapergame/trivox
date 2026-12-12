#pragma once
// Self-building columns. Each order (data/base/columns.lua: tuscan, doric, ionic, corinthian, composite) has a
// column block. One alone is the order's base. Stacked, the blocks become one column of the order as tall as the
// stack: its base at the foot, its shaft (tapered by its height, with the entasis and the flutes of the order) and
// its capital at the top. Columns standing side by side in a square of any size (2 x 2, 3 x 3, ...), as tall as each
// other from the same height, become one column that much thicker. Placing more blocks builds the group again;
// taking one out builds again what is left (the blocks it was made of stay, as columns of their own).
#include <functional>
#include <utility>
#include <vector>
#include "world/registry.h"

enum class ColumnChange { Placed, Broke, BrokeWhole };
// What a change in `cell` makes of the columns around it: Placed (a column block was just placed there), Broke (the
// column's piece there was broken: the cell loses it all) or BrokeWhole (the whole column it was part of goes). The
// cells and their new states (empty: nothing changes).
std::vector<std::pair<ivec3, uint32_t>> columnBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                    ColumnChange how);
// Whether a layer is part of a self-building column (its block, or a piece of a built column)
bool columnLayer(const Registry& reg, const Layer& l);
