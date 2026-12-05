#pragma once
// Trivox commands: what the files of commands share (commands.cpp: building, selection, info, players and scripting;
// commands_transform.cpp: copy, paste, move, clone, stack, rotate, mirror, resize; commands_shape.cpp: shapes).
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "cmd/host.h"
#include "cmd/schema.h"

namespace cmd {

using Edits = std::vector<std::pair<ivec3, uint32_t>>;

std::string plural(int64_t n, const std::string& one, const std::string& many);  // "1 block", "4,096 blocks"
std::string num1(double v);                                                       // 50, 12.5
std::string stateWords(const Registry& reg, uint32_t s);                          // "oak stairs facing north"
// the area a target names: what blocks in which area ("ice in the selection"), or an area
bool targetArea(Exec& ex, const Stmt& st, RegionP& area, FilterP& f, std::string& where);
// not over the limit of blocks one command may change (force goes past it; else it says so)
bool withinLimit(Exec& ex, int64_t n);
// the line a finished edit reports: "Filled 4,096 blocks with stone"
std::function<void(EditOp&)> reporter(Exec& ex, const std::string& verb, const std::string& what);
// edits: every cell of an area (what each becomes), or a list of cells
int startArea(Exec& ex, RegionP area, std::function<bool(ivec3, uint32_t, uint32_t&)> fn, std::function<void(EditOp&)> done);
int startList(Exec& ex, Edits list, std::function<void(EditOp&)> done, bool record = true, Carry carry = {});
// the commands of the command blocks among cells (by cell; none: not there)
std::shared_ptr<const CmdBlock> commandsAt(Exec& ex, ivec3 p);
PhraseDef P(const char* keys, uint32_t kind, bool required, bool implicit, const char* help = "");

void addTransformCommands(std::vector<CmdDef>& out);  // commands_transform.cpp
void addShapeCommands(std::vector<CmdDef>& out);      // commands_shape.cpp
void addBlockCommands(std::vector<CmdDef>& out);      // commands_blocks.cpp

}  // namespace cmd
