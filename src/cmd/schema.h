#pragma once
// Trivox commands: every command declares its words once here (its names, the noun after it, its phrases with the
// keyword each starts with and the kind of value it takes, its flags, help and examples). The parser, the colours,
// the suggestions, /help and the reference in the docs all come from this.
#include <string>
#include <vector>
#include "cmd/ast.h"

namespace cmd {

class Exec;
struct PreviewShape;
// what running a statement did
enum Res : int { RES_OK = 0, RES_ERR, RES_WAIT, RES_PUSH, RES_STOP };
using RunFn = int (*)(Exec& ex, const Stmt& st);
// what a statement would make, shown while it is typed (where a move, copy or turn puts things): nothing that has to
// read the world
using PreviewFn = void (*)(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out);

struct PhraseDef {
  std::string keys;          // "with|using|made of" (empty: no keyword, the value alone)
  uint32_t kind = 0;
  bool required = false;
  bool implicit = false;     // may be written without its keyword ("place ice under me": at)
  std::string help;
  std::vector<std::string> keyList;  // (filled in)
  std::string name() const { return keyList.empty() ? std::string() : keyList[0]; }
};

struct CmdDef {
  std::string names;         // "delete|remove|clear" (the first is its name)
  std::string group;         // Build, Selection, Info, Player & world, Scripting
  uint8_t effect = O_READS;  // O_READS, O_CREATES or O_DESTROYS (its colour)
  std::string help;          // one line
  uint32_t object = 0;       // the noun right after the verb
  bool objectRequired = false;
  std::string objectHelp;
  std::vector<PhraseDef> phrases;
  std::vector<std::string> flags;     // single words or short phrases: "hollow", "skip air|ignore air"
  std::vector<std::string> examples;
  std::string more;                   // longer help (the docs)
  RunFn run = nullptr;
  PreviewFn preview = nullptr;
  // (filled in)
  std::vector<std::string> nameList;
  std::vector<std::vector<std::string>> flagList;
  const std::string& name() const { return nameList[0]; }
  int phraseIndex(const std::string& key) const;  // by any of its keys
  int flagIndex(const std::string& word) const;   // by any of its words (-1: none)
  std::string usage() const;  // "fill <area> with <block> [replacing <what>] [hollow|walls|floor]"
};

const std::vector<CmdDef>& commands();
const CmdDef* command(const std::string& name);  // by any of its names
// split "a|b|c" (normalized)
std::vector<std::string> splitKeys(const std::string& s);

// a number's unit as blocks, seconds, degrees or a fraction
double inBlocks(double v, const std::string& unit);   // m: 3 blocks, c: a chunk (32)
double inSeconds(double v, const std::string& unit);  // (no unit: seconds)
double inDegrees(double v, const std::string& unit);
bool isLengthUnit(const std::string& u);

}  // namespace cmd
