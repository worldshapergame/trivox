#pragma once
// Trivox commands: command blocks. Any block with the `command` texture (as texture A or B of any of its layers, in
// any model) runs commands: its text (up to 64 KB of commands, the same language as the chat) and when it runs (its
// trigger) are kept here by cell. A cell keeps its commands while it is a command block; when it becomes anything
// else they are gone (undo brings them back with the block). Copying, moving, turning and pasting take them along.
// The side that simulates the world runs them (see CommandHost::runBlock), at most once each per tick: a block that
// runs itself becomes a clock, never a freeze.
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/json.h"
#include "core/math.h"
#include "world/registry.h"

class Bodies;

namespace cmd {

// when a command block runs
enum Trigger : uint8_t {
  TR_MANUAL = 0,  // only when something runs it (a command, another block, its Run button)
  TR_EVERY,       // every `param` seconds
  TR_NEAR,        // when a player comes within `param` blocks
  TR_WHILE_NEAR,  // every `period` seconds while a player is within `param` blocks
  TR_STEP,        // when a player steps on it
  TR_TOUCH,       // when a player touches it (any side)
  TR_LOAD,        // when the world is opened
  TR_CHANGE,      // when a block next to it changes
  TR_SIGNAL,      // on `signal <name>`
  TR_COUNT
};
const char* triggerName(int t);           // "every", "near"... (saved files)
int triggerFromName(const std::string& s);  // (-1: unknown)

// (as long as anyone would write: a command block's commands and a visitor's line stop here only so one message
// still fits through the network, see net/transport.cpp)
constexpr size_t CMD_TEXT_MAX = 16u << 20;
constexpr int CMD_LOG_LINES = 8;

struct CmdBlock {
  std::string text;          // the commands
  uint8_t trigger = TR_MANUAL;
  double param = 0;          // every: seconds; near, while near: blocks
  double period = 0.5;       // while near: seconds between runs
  std::string signal;        // on signal: its name
  bool enabled = true;
  struct Line {
    std::string text;
    int kind = 0;            // as CmdEnv::output: 0 info, 1 done, 2 error, 3 warning
  };
  std::deque<Line> log;      // what it said last
  // running (not saved)
  double nextAt = -1;        // every, while near: when next
  bool inside = false;       // near, step, touch: someone was there last tick
  uint64_t ranTick = 0;      // the tick it last ran in
  uint32_t runs = 0;
  // the words that make this trigger ("every 2 s", "when a player is near 5"); empty for manual
  std::string triggerWords() const;
  // the words that give a block all of this: running { ... } every 2 s (disabled)
  std::string words() const;
  // what other players need (not the log or the running state)
  bool sameData(const CmdBlock& o) const {
    return text == o.text && trigger == o.trigger && param == o.param && period == o.period && signal == o.signal &&
           enabled == o.enabled;
  }
  Json toJson() const;
  static CmdBlock fromJson(const Json& j);
};

// what a command gives the command blocks it makes (running {...}, every 2 s, disabled): only what it names changes
// a command block that already has commands
struct CmdSpec {
  CmdBlock b;
  bool text = false, trigger = false, enabled = false;
  void apply(CmdBlock& to) const {
    if (text) to.text = b.text;
    if (trigger) {
      to.trigger = b.trigger;
      to.param = b.param;
      to.period = b.period;
      to.signal = b.signal;
    }
    if (enabled) to.enabled = b.enabled;
  }
  // the words that make it (after a block: "running { ... } every 2 s")
  std::string words() const;
};

// whether a block state is a command block
bool isCommandBlock(const Registry& reg, uint32_t s);

class CmdBlocks {
 public:
  bool paused = false;  // (rule command blocks off: they run only when something runs them)
  explicit CmdBlocks(const Registry& reg) : reg_(reg) {}
  const CmdBlock* get(ivec3 p) const;
  CmdBlock* get(ivec3 p);
  // set a block's data (text, trigger...; its log and running state stay when it had them)
  void set(ivec3 p, const CmdBlock& b, bool fromNet = false);
  bool erase(ivec3 p, bool fromNet = false);
  void clear();
  size_t size() const { return map_.size(); }
  const std::unordered_map<ivec3, CmdBlock, IVec3Hash>& all() const { return map_; }
  // a line one printed (its log keeps the last CMD_LOG_LINES)
  void log(ivec3 p, const std::string& text, int kind);
  // whether a command block may be within one cell of p (a cheap test before looking closer)
  bool near(ivec3 p) const;
  std::vector<ivec3> inBox(ivec3 lo, ivec3 hi) const;
  bool isBlock(uint32_t s) const;  // (cached per state)
  // Cells changed by anything (hand, sand, explosions, bodies, other players): commands of cells that are no longer
  // command blocks go, and blocks next to a change that run on it are noted (takeChanged).
  void cellsChanged(const std::vector<std::pair<ivec3, uint32_t>>& edits);
  void cellChanged(ivec3 p, uint32_t now);
  std::vector<ivec3> takeChanged();
  uint32_t version() const { return version_; }  // any change of what blocks hold
  // saved with the world (commandblocks.json)
  Json toJson() const;
  void fromJson(const Json& j);
  // Command blocks that came loose (bodies: falling, carried, thrown, turned) keep their commands here, by the cell
  // each came from: a body cell's "home" (Body::texel + its cell) stays the same however the body moves, turns or
  // breaks up. When it lands back in the world its commands go to the cell it lands in.
  void park(ivec3 p, ivec3 home);                     // p's commands (if any) go loose
  void parkEntry(ivec3 home, const CmdBlock& b);
  bool unpark(ivec3 home, ivec3 p);                   // ...and come back at p
  void dropParked(ivec3 home);
  size_t parkedCount() const { return parked_.size(); }
  const std::unordered_map<ivec3, CmdBlock, IVec3Hash>& parked() const { return parked_; }
  // other players get every change (host: send it; null: it was erased)
  std::function<void(ivec3, const CmdBlock*)> onChanged;
  // the log of one block changed (an editor showing it draws it again)
  uint32_t logVersion = 0;

 private:
  void index(ivec3 p, int d);
  const Registry& reg_;
  std::unordered_map<ivec3, CmdBlock, IVec3Hash> map_;
  std::unordered_map<ivec3, CmdBlock, IVec3Hash> parked_;  // (loose: by home cell)
  std::unordered_map<ivec3, int, IVec3Hash> chunks_;  // command blocks within one cell of each chunk
  std::vector<int8_t> isCmd_;                         // per state: -1 not known yet, 0, 1
  std::vector<ivec3> changed_;
  std::unordered_set<ivec3, IVec3Hash> changedSet_;
  uint32_t version_ = 1;
};

// Bodies carry command blocks' commands: what comes loose keeps them (parked by home cell), what lands and merges
// back gets them again, a body holding one merges back as soon as it rests (so it runs where it landed), and a body
// that goes takes them along. blocks: the store (null: not here, a visitor's game)
void carryWithBodies(Bodies& bodies, std::function<CmdBlocks*()> blocks);

}  // namespace cmd
