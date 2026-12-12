#pragma once
// Self-building arches. Each kind of arch (data/base/arches.lua: roman, gothic, segmental, arabian, indian) has a
// builder block. Laid in a wall as an upside-down U (a top row with a leg down at each end, the legs at least one
// block long), the builders become one arch of the kind's real shape over the opening between the legs: its
// height follows from its span (a Roman arch rises half its span), it takes the top rows it needs (the space under
// the top row between the legs, where its haunches go), and the legs become the kind's jambs, with an impost under
// the springing when the kind has one. A top row with more legs builds an arcade: each opening its own arch, the
// legs between them piers they share (each arch takes the half of the pier on its side, a plain half fills the
// other side of an end pier). Placing more builders builds the group again; until it has its legs a builder stays
// as it is. The arch is a block of its real size (pieces, see Xform), turned along the wall's run.
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "world/registry.h"

// What placing the builder now in `cell` changes: the cells and their new states (empty: nothing to build). `why`
// gets a reason when a group was not built (an opening too wide for an arch within the largest block).
std::vector<std::pair<ivec3, uint32_t>> archBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                  std::string* why = nullptr);
// Whether a builder (item) may be placed in a cell holding only the room an arch of its kind and material took
// under its top row (to add a leg where it now stands).
bool archMayReplace(const Registry& reg, uint32_t cur, uint32_t item);
