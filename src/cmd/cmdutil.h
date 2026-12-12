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
// a colour in words that make it again: its name where one is exactly it, else #rrggbb; its mode unless Paint, its
// amount unless all of it ("vermilion", "#c03020 multiply 60%"; "no colour" for none)
std::string paintWords(const Registry& reg, uint16_t paint);
// the area a target names: what blocks in which area ("ice in the selection"), or an area
bool targetArea(Exec& ex, const Stmt& st, RegionP& area, FilterP& f, std::string& where);
// the line a finished edit reports: "Filled 4,096 blocks with stone"
std::function<void(EditOp&)> reporter(Exec& ex, const std::string& verb, const std::string& what);
// edits: every cell of an area (what each becomes), or a list of cells
int startArea(Exec& ex, RegionP area, std::function<bool(ivec3, uint32_t, uint32_t&)> fn, std::function<void(EditOp&)> done);
int startList(Exec& ex, Edits list, std::function<void(EditOp&)> done, bool record = true, Carry carry = {});
// the commands of the command blocks among cells (by cell; none: not there)
std::shared_ptr<const CmdBlock> commandsAt(Exec& ex, ivec3 p);
PhraseDef P(const char* keys, uint32_t kind, bool required, bool implicit, const char* help = "");

// a box of cells read first, edited, then diffed (cells x fastest, then z, then y: as WorldGen::featureInBox)
struct Grid {
  ivec3 lo{0, 0, 0}, hi{-1, -1, -1};
  int nx = 0, ny = 0, nz = 0;
  std::vector<uint32_t> c;
  void init(ivec3 a, ivec3 b) {
    lo = a;
    hi = b;
    nx = b.x - a.x + 1;
    ny = b.y - a.y + 1;
    nz = b.z - a.z + 1;
    c.assign((size_t)nx * ny * nz, 0);
  }
  bool in(ivec3 p) const { return p.x >= lo.x && p.y >= lo.y && p.z >= lo.z && p.x <= hi.x && p.y <= hi.y && p.z <= hi.z; }
  size_t ix(ivec3 p) const { return ((size_t)(p.y - lo.y) * nz + (size_t)(p.z - lo.z)) * nx + (size_t)(p.x - lo.x); }
  uint32_t get(ivec3 p) const { return in(p) ? c[ix(p)] : 0; }
  uint32_t& at(ivec3 p) { return c[ix(p)]; }
  void fill(const std::vector<std::pair<ivec3, uint32_t>>& read) {
    for (auto& r : read)
      if (in(r.first)) c[ix(r.first)] = r.second;
  }
  // what changed from `was` (only cells the region holds, when one is given)
  void diff(const Grid& was, std::vector<std::pair<ivec3, uint32_t>>& out, const Region* only = nullptr) const {
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++) {
          ivec3 p(x, y, z);
          size_t k = ix(p);
          if (c[k] != was.c[k] && (!only || only->contains(p, nullptr))) out.push_back({p, c[k]});
        }
  }
};

// Reads a box (air as 0), lets `edit` change a copy, and makes the edits from what changed (only within `keep`, when
// given). The box is limited like any edit.
int startGrid(Exec& ex, ivec3 lo, ivec3 hi, std::function<void(Grid& g, const Grid& was)> edit, std::function<void(EditOp&)> done,
              RegionP keep = nullptr);
// solid ground: something you stand on that fills its cell (not a slope, plant, liquid or piece)
bool isGround(const Registry& reg, uint32_t s);

void addTransformCommands(std::vector<CmdDef>& out);  // commands_transform.cpp
void addShapeCommands(std::vector<CmdDef>& out);      // commands_shape.cpp
void addBlockCommands(std::vector<CmdDef>& out);      // commands_blocks.cpp
void addScriptCommands(std::vector<CmdDef>& out);     // commands_script.cpp
void addNatureCommands(std::vector<CmdDef>& out);     // commands_nature.cpp
void addWorldCommands(std::vector<CmdDef>& out);      // commands_world.cpp

}  // namespace cmd
