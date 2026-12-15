#pragma once
// Trivox commands: running them. The side that simulates the world (alone: you; in a shared game: the host) runs
// every command: a CommandHost keeps each player's selection, undo history and variables, runs statements in order
// (each one sees what the one before did), and puts block edits into the world a slice per frame through the same
// paths explosions use (light, bodies, falling sand, the other players). Nothing a command does can stall the game:
// edits wait for their chunks to load, big ones go in over frames, and loops have a budget.
#include <map>
#include <deque>
#include <memory>
#include <string>
#include <vector>
#include <functional>
#include <unordered_map>
#include "cmd/ast.h"
#include "cmd/cmdblocks.h"
#include "cmd/schema.h"
#include "core/math.h"
#include "world/registry.h"
#include "build/place.h"

class World;

namespace cmd {

// ------------------------------------------------------------------ the game, as commands see it
struct PlayerInfo {
  int id = 0;               // 0: the host (or the only player)
  std::string name;
  vec3 feet{0, 0, 0}, eye{0, 0, 0}, look{0, 0, -1};
  float yaw = 0, pitch = 0;
  float height = 6;         // voxels
  float halfWidth = 0.9f;   // voxels (0.6 m wide)
  bool flying = false, crouching = false;
  bool hasMark = false;     // a phone has no crosshair: `there` is the block tapped last in Tweak mode
  ivec3 mark{0, 0, 0};
};

class CmdEnv {
 public:
  virtual ~CmdEnv() = default;
  virtual World& world() = 0;
  virtual std::vector<PlayerInfo> players() = 0;
  // a line for one player (-1: everyone): kind 0 info, 1 done, 2 error, 3 warning
  virtual void output(int player, const std::string& text, int kind) = 0;
  virtual void say(const std::string& from, const std::string& text) { output(-1, "[" + from + "] " + text, 0); }
  virtual void teleport(int player, vec3 feet) = 0;
  virtual void setFlying(int player, bool on) = 0;
  virtual void look(int player, float yaw, float pitch) = 0;
  virtual bool give(int player, uint32_t state, int slot) = 0;  // slot -1: the selected one
  virtual uint32_t held(int player) = 0;                      // the selected hotbar block (0: none)
  // cells commands changed (after World::setBulk): light, bodies, falling sand, the other players
  virtual void edited(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old) = 0;
  virtual void clockChanged() {}
  virtual void toast(int player, const std::string& text) { output(player, text, 0); }
  virtual vec3 spawn() { return vec3(0, 0, 0); }
  virtual void save() {}
  virtual double now() = 0;  // seconds of game time (waits, repeats, timeouts: it stops while the game is paused)
  virtual double wall();     // seconds of real time (how long a frame's share of work may take)
  // Turning a build by any angle: its cells become one rigid body turned by q about pivot (voxels), the way a
  // grabbed body turns. canTurn asks first, while the cells are still in the world (they do not count as in the
  // way): 1 it fits (lifted by `lift` voxels, 0..), 0 something is in the way, -1 it cannot be (too big; why says).
  // turnCells makes it once the cells are gone from the world: the body's id (0: it could not be made).
  virtual int canTurn(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float& lift, std::string& why) {
    (void)cells; (void)q; (void)pivot; (void)lift;
    why = "turning by any angle needs the game";
    return -1;
  }
  virtual uint32_t turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float lift) {
    (void)cells; (void)q; (void)pivot; (void)lift;
    return 0;
  }
  virtual bool removeBody(uint32_t id) { (void)id; return false; }
  // a rule of the world changed (rule fire burns off): the game makes it so (see CommandHost::rules)
  virtual void ruleChanged(const std::string& name, bool on) { (void)name; (void)on; }
  // explosives at these cells go off after `fuse` seconds (< 0: their own fuse), with every explosive joined to them
  virtual void ignite(const std::vector<ivec3>& cells, float fuse) { (void)cells; (void)fuse; }
  // cells already gone from the world fly off as one loose body at vel (voxels a second; 0: it just falls)
  virtual bool throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 vel) { (void)cells; (void)vel; return false; }
  virtual void setSpawn(vec3 feet) { (void)feet; }
  // /tutorial: the player's Tutorials tab, at the lesson some words name (false: it cannot be shown to them here)
  virtual bool openTutorial(int player, const std::string& words) { (void)player; (void)words; return false; }
  // the open world's folder (pictures are saved in it; "": nowhere)
  virtual std::string dataDir() { return std::string(); }
};

// ------------------------------------------------------------------ values
// a place: a cell, and the cells of what is there (a player is taller than a cell: "above player" is over the head)
struct Anchor {
  ivec3 cell{0, 0, 0}, lo{0, 0, 0}, hi{0, 0, 0};
  int player = -1;          // a player's place: who
  int face = -1;            // "there": the face looked at
  vec3 exact{0, 0, 0};      // a player's feet exactly
  bool hasExact = false;
  static Anchor at(ivec3 c) {
    Anchor a;
    a.cell = a.lo = a.hi = c;
    return a;
  }
};

// cached snapshots of chunks: fast reads of many cells (main thread)
class Reader {
 public:
  explicit Reader(World& w) : w_(w) {}
  uint32_t get(ivec3 p);
  bool ready(ivec3 p);      // its chunk is loaded
  bool missing = false;     // a read found its chunk not loaded
  World& world() { return w_; }
 private:
  World& w_;
  std::unordered_map<ivec3, std::shared_ptr<std::vector<uint32_t>>, IVec3Hash> chunks_;
  ivec3 lastC_{INT32_MIN, 0, 0};
  std::vector<uint32_t>* last_ = nullptr;
};

struct FilterVal;
using FilterP = std::shared_ptr<const FilterVal>;
struct FilterVal {
  enum T : uint8_t { TEX, MODEL, BOTH, PROP, NOT, OR } t = TEX;
  int tex = -1, model = -1;
  // TEX, BOTH: the colour on the texture matched (0xRRGGBB; -1 any, -2 none); PROP "colour": the colour on any
  int colour = -1;
  std::string prop;
  std::vector<FilterP> kids;
  bool matches(const Registry& reg, uint32_t s) const;
  bool layerMatches(const Registry& reg, const Layer& l) const;  // (properties of the whole cell: every layer)
  std::string describe(const Registry& reg) const;
};

struct Region;
using RegionP = std::shared_ptr<const Region>;
struct Region {
  ivec3 lo{0, 0, 0}, hi{-1, -1, -1};  // bounds (inclusive)
  bool readsWorld = false;            // contains() looks at the blocks
  bool chunksOnly = false;            // only the chunks it reaches matter (a generator reads them whole)
  virtual ~Region() = default;
  virtual bool contains(ivec3 p, Reader* rd) const = 0;
  virtual int64_t count(Reader* rd) const;  // (scans the bounds)
  int64_t volume() const;                   // of the bounds
  bool empty() const { return hi.x < lo.x || hi.y < lo.y || hi.z < lo.z; }
  virtual std::string describe() const;
  // lines that show it in the world (pairs of points, in voxels): its own shape where it has one, else its bounds
  virtual void outline(std::vector<vec3>& lines) const;
};
RegionP boxRegion(ivec3 a, ivec3 b);
RegionP sphereRegion(vec3 centre, float r);
RegionP cylinderRegion(vec3 base, float r, int h);
RegionP cellsRegion(const std::vector<ivec3>& cells);
RegionP unionRegion(RegionP a, RegionP b);
RegionP exceptRegion(RegionP a, RegionP b);
RegionP intersectRegion(RegionP a, RegionP b);
RegionP filterRegion(RegionP a, FilterP f, bool keep);  // keep: only cells that match; else all but them
// an area as JSON and back (zones are kept with the world): its exact shape. Areas that depend on which blocks are
// where (all ice within 20) are not kept (null).
Json regionJson(const RegionP& r);
RegionP regionFromJson(const Json& j);
// cells connected to a start (6 neighbours) that pass a test, up to max cells (false: more than max)
bool floodFill(Reader& rd, ivec3 start, const std::function<bool(ivec3, uint32_t)>& pass, int64_t max, std::vector<ivec3>& out);

using BlockPiece = BuildPiece;
struct BlockVal;
using BlockP = std::shared_ptr<const BlockVal>;
struct BlockVal {
  static constexpr uint32_t KEEP = 0xFFFFFFFFu;  // stateAt: leave the cell as it is
  bool air = false;
  uint8_t variety = 0;               // BlockAst::SINGLE...
  // one block: piece 0 (its own cell) first, and the cells a bigger block reaches (relative)
  std::vector<BlockPiece> pieces;
  uint32_t state = 0;                // piece 0 as a state
  uint32_t yawStates[4] = {0, 0, 0, 0};  // plants: a random turn per cell (all 0: none)
  ivec3 pmin{0, 0, 0}, pmax{0, 0, 0};    // the pieces' extent
  std::vector<std::pair<double, BlockP>> choices;
  ivec3 axis{0, 1, 0};
  int size = 1;
  // a command block's commands and trigger (running {...}, every 2 s...): what the blocks it makes hold
  std::shared_ptr<const CmdSpec> cmd;
  // only a colour was said ("paint ... with ochre"): the colour each texture gets (paint keeps the blocks' textures;
  // placed, it is the block held in that colour, which pieces and state hold)
  bool colourOnly = false;
  uint16_t paintA = 0, paintB = 0;
  // what one cell of a fill gets (lo..hi: the area filled)
  uint32_t stateAt(Registry& reg, ivec3 cell, ivec3 lo, ivec3 hi) const;
  std::string describe(const Registry& reg) const;
};

struct Val {
  enum T : uint8_t { NONE, NUM, TEXT, BOOL, POS, AREA, BLOCK, FILTER, PLAYERS } t = NONE;
  double num = 0;
  std::string text;
  std::vector<Anchor> pos;
  RegionP area;
  BlockP block;
  FilterP filter;
  std::vector<int> players;
  std::string show(const Registry& reg) const;
};

// ------------------------------------------------------------------ running
struct Ctx {
  int player = -1;      // who runs it (-1: no one: a command block with nobody about)
  int session = 0;      // whose selection, undo and variables
  bool hasSelf = false; // a command block: its cell
  ivec3 self{0, 0, 0};
  int depth = 0;        // blocks run by blocks: how deep
  int reportTo = -1;    // a command block run by someone's hand (its Run button, run block at...): they hear it too
  // what it says also goes here (a mod's game.run: job.output), and with quiet only here (not to the player's chat)
  std::shared_ptr<std::vector<std::string>> said;
  bool quiet = false;
};

class CommandHost;
// where what a command says goes: the player who ran it, or a command block's log (and whoever set it off by hand)
struct Teller {
  CommandHost* host = nullptr;
  int player = -1;
  bool hasSelf = false;
  ivec3 self{0, 0, 0};
  std::shared_ptr<std::vector<std::string>> said;  // (Ctx::said, Ctx::quiet)
  bool quiet = false;
  bool any() const { return player >= 0 || hasSelf || said; }
  void operator()(const std::string& s, int kind) const;
};

// a build turned by any angle: the body its cells became (undo takes the body away; redo makes it again)
struct BodyTurn {
  std::vector<std::pair<ivec3, uint32_t>> cells;
  vec4 q{0, 0, 0, 1};
  vec3 pivot{0, 0, 0};
  float lift = 0;
  uint32_t id = 0;
};

struct UndoRec {
  std::string label;
  std::string group;  // what it undoes with: one line of commands (all it changed), or a mod's job (game.run)
  std::vector<ivec3> cells;
  std::vector<uint32_t> was, now;
  // command blocks' commands before and after (null: none)
  std::vector<std::pair<ivec3, std::shared_ptr<const CmdBlock>>> cbWas, cbNow;
  std::shared_ptr<BodyTurn> body;
  // the selection went with what it held (move, turn, resize): undo puts it back too
  bool selMoved = false;
  ivec3 selA0{0, 0, 0}, selB0{0, 0, 0}, selA1{0, 0, 0}, selB1{0, 0, 0};
  size_t bytes() const {
    size_t n = cells.size() * (sizeof(ivec3) + 8) + (body ? body->cells.size() * 16 : 0) + 64;
    for (auto& c : cbWas) n += 64 + (c.second ? c.second->text.size() : 0);
    for (auto& c : cbNow) n += 64 + (c.second ? c.second->text.size() : 0);
    return n;
  }
};

// what copy and cut keep: cells relative to an anchor (the bottom middle of what was copied)
struct Clipboard {
  std::vector<std::pair<ivec3, uint32_t>> cells;  // (relative to the anchor; air too unless skipped)
  std::vector<std::pair<ivec3, std::shared_ptr<const CmdBlock>>> cmds;  // command blocks' commands (relative)
  ivec3 lo{0, 0, 0}, hi{0, 0, 0};                 // their bounds (relative)
  int64_t blocks = 0;                             // not air
  std::string what;
  bool hasFrom = false;                           // where it was copied: the anchor's cell then (a floating copy's
  ivec3 from{0, 0, 0};                            // copies spread from there)
};

struct Session {
  int player = 0;
  bool hasA = false, hasB = false;
  ivec3 a{0, 0, 0}, b{0, 0, 0};  // the selection's corners
  std::deque<std::shared_ptr<UndoRec>> undo, redo;
  size_t undoBytes = 0;
  std::vector<std::string> history;
  std::map<std::string, Val> vars;
  std::shared_ptr<const Clipboard> clip;
  // where a selection that was turned turns about: a box with sides of different evenness cannot keep its middle
  // exactly (it moves half a block), so turned again it turns about the middle it had (four quarter turns: as it was)
  bool hasTurn = false;
  ivec3 turnLo{0, 0, 0}, turnHi{0, 0, 0}, turnCentre2{0, 0, 0};
  // `there` while looking at the sky: the cell this far along the look (there distance 30)
  double thereDistance = 24;
  bool hasSel() const { return hasA && hasB; }
};

using Carry = std::unordered_map<ivec3, std::shared_ptr<const CmdBlock>, IVec3Hash>;

struct EditOp {
  int id = 0, session = 0, player = -1;
  int task = 0;          // the task waiting for it
  std::string verb;      // what the undo history calls it
  RegionP area;          // the cells it visits (chunk by chunk)...
  std::function<bool(ivec3 p, uint32_t cur, uint32_t& out)> fn;  // ...and what each becomes (false: as it is)
  std::vector<std::pair<ivec3, uint32_t>> list;                  // or just these cells
  // command blocks: what every command block it makes holds (running {...}), and the commands that go with cells
  // it moves or copies (by cell where they end up; null: none)
  std::shared_ptr<const CmdSpec> cmdSpec;
  Carry carry;
  Teller tell;           // where it reports
  // or read first, then edit: the cells of `area` are read (chunk by chunk, as they load; air only with readAir),
  // then plan makes `list` from them (copy, move, rotate...: what they become depends on all of them)
  std::function<void(EditOp&)> plan;
  std::vector<std::pair<ivec3, uint32_t>> read;
  bool readAir = true;
  bool planned = false;
  bool record = true;                     // keep it for undo
  int8_t fixed = -1;                      // 1: what it places is static (the static flag), 0: loose; -1: as it is
  std::shared_ptr<UndoRec> undo;
  std::function<void(EditOp&)> applied;   // once its edits are in the world (before the report)
  std::function<void(EditOp&)> done;      // the report
  // progress
  std::vector<ivec3> chunks;
  size_t next = 0;
  int layer = 0;  // (the layer of chunks[next] it goes on from: a chunk goes in a few layers at a time)
  std::vector<uint32_t> cells;  // chunks[next] as it was read (kept while it goes in layer by layer)
  size_t cellsOf = (size_t)-1;
  int64_t changed = 0;
  double waitingSince = -1;
  bool finished = false, cancelled = false;
  bool undoDropped = false;  // too big to keep for undo
  bool quiet = false;        // (a background task's: no report)
  std::string error;
};

struct Task;

// one statement being run: its command, the values of its phrases, what it can do
class Exec {
 public:
  Exec(CommandHost& h, Task& t, const Stmt& s);
  CommandHost& host;
  CmdEnv& env;
  Task& task;
  const Stmt& st;
  Registry& reg;
  World& world;
  std::string src;  // the statement as written (undo history, reports)
  const Ctx& ctx() const;
  // errors (return RES_ERR)
  int fail(const std::string& msg);
  int fail(const NodeP& at, const std::string& msg);
  bool failed() const { return !err_.empty(); }
  const std::string& error() const { return err_; }
  void out(const std::string& s, int kind = 0);
  // a phrase's value by any of its keywords (null: not given)
  NodeP ph(const char* key) const;
  bool flag(const char* name) const;
  // values
  bool num(const NodeP& n, double& v);
  bool blocks(const NodeP& n, double& v);    // a length (units: m, c)
  bool seconds(const NodeP& n, double& v);
  bool degrees(const NodeP& n, double& v);
  bool pos(const NodeP& n, std::vector<Anchor>& out);
  bool pos1(const NodeP& n, Anchor& out);    // exactly one place
  bool area(const NodeP& n, RegionP& out);
  bool target(const NodeP& n, RegionP& out, FilterP* filter = nullptr);  // what blocks or an area (default: around you)
  bool filter(const NodeP& n, FilterP& out);
  bool block(const NodeP& n, BlockP& out);
  bool players(const NodeP& n, std::vector<int>& out);
  bool text(const NodeP& n, std::string& out);
  // an axis in the world (x, up, your left-right...): out a unit vector; sense: it names a direction (a turn's
  // sense follows it), else +x/+y/+z
  bool axis(const NodeP& n, ivec3& out, bool* sense = nullptr);
  bool dir(const NodeP& n, ivec3& out);          // a direction in the world (yours: snapped to the nearest)
  bool size(const NodeP& n, double out[3], int& count);  // 1 to 3 numbers (lengths: m, c)
  bool offset(const NodeP& n, ivec3& out);       // a distance and direction: 5 up, 3 north + 2 east, 2 0 5
  ivec3 lookAxis(bool level = true);             // where the runner looks, as one of the six directions
  bool cond(const NodeP& n, bool& out);
  bool any(const NodeP& n, Val& out);
  // who and where
  bool runner(PlayerInfo& out) const;        // the player running it (in a command block: the one who set it off)
  Anchor here();                             // your feet (a command block: itself)
  bool there(Anchor& out, bool quiet = false);  // the block you look at
  bool playerInfo(int id, PlayerInfo& out) const;
  Session& session();
  Teller teller();
  // a variable (task, then session, then world)
  Val* var(const std::string& name);
  void setVar(const std::string& name, const Val& v, bool global = false);
  // edits: run one (now when small); RES_OK when done, RES_WAIT while it goes on, RES_ERR
  int edit(std::unique_ptr<EditOp> op);
  bool force() const { return flag("force"); }
  // the default area for "delete ice": the selection, or around you
  RegionP defaultArea(std::string& what);
  Reader& reader();
  bool preview = false;  // only working out what it would touch, as it is typed: nothing that has to search the world
  std::shared_ptr<const CmdSpec> spec;  // the commands the block it makes holds (running {...}): its edits give them
  bool cmdSpec(const BlockAst& b, std::shared_ptr<const CmdSpec>& out);
 private:
  std::string err_;
  bool paintsFullTold_ = false;  // ("as many colours as it can hold" said once)
  std::unique_ptr<Reader> reader_;
  bool blockAst(const BlockAst& b, BlockVal& out, const NodeP& at);
  bool layerOf(const LayerAst& L, Layer& out, Xform& xf, bool& hasXf, bool& randomYaw, const NodeP& at);
  int faceToward(bool away);
};

struct Task {
  int id = 0;
  Ctx ctx;
  std::string label;
  struct Frame {
    ScriptP keep;                    // (keeps the statements alive)
    const std::vector<StmtP>* list = nullptr;
    size_t pc = 0;
    enum Kind : uint8_t { SEQ, REPEAT, WHILE, FOREVER, EACH } kind = SEQ;
    int64_t left = 0;
    NodeP cond;
    bool until = false;
    double every = 0;   // a repeating task: seconds between rounds
    double endAt = 0;   // ...and when it stops (0: never)
    // for each: the values its $variable takes, one a round
    std::shared_ptr<std::vector<Val>> items;
    size_t item = 0;
    std::string var;
    // $variables it set (a definition's arguments, a for each's variable): what they were before (null: none),
    // put back when it ends
    std::vector<std::pair<std::string, std::shared_ptr<Val>>> saved;
  };
  std::vector<Frame> stack;
  std::map<std::string, Val> locals;
  int waitOp = 0;
  double wakeAt = 0;
  int64_t steps = 0;
  bool dead = false;
  bool quiet = false;   // (background: no "done" lines)
  double startedAt = 0;
  // what it did, for whoever waits for it (a mod's game.run): blocks changed, the first error; told once it ends
  int64_t changed = 0;
  std::string error;
  std::string undoGroup;  // its edits undo together with others of this group ("": with those of this task only)
  std::function<void(const Task&)> onEnd;
};

// what a line being written would touch, to draw in the world while it is typed
struct PreviewShape {
  enum : int { PLACE = -1, SELECTION = -2, RESULT = -3 };
  int area = -1;              // the area's number in the line (-1: a place it names; -3: where a move, copy or turn puts it)
  std::vector<vec3> lines;    // pairs of points, in voxels
};

// a command the world was taught: define tower $h { ... } (its $arguments, then its commands), or an alias (alias
// ss = sphere of stone: the name stands for the words, and what follows it is added)
struct Definition {
  std::string name;
  std::vector<std::string> params;
  std::string body;
  bool alias = false;
  ScriptP parsed;  // (the body, parsed the first time it runs)
};

// Names the world keeps for places (commands_world.cpp): a zone is an area of any shape (zone castle is ...; inside
// another zone: part of castle), a mark one cell (mark gate at there). Nothing draws them: scripts and mods find
// things by them (fill zone tower with glass, tp me to mark gate).
struct Zone {
  std::string name, parent, about;
  RegionP area;
};
struct WorldMark {
  std::string name, about;
  ivec3 cell{0, 0, 0};
};
// a behaviour the world runs by itself (whenever someone steps on water { ... }): see commands_world.cpp
struct Hook;
using HookP = std::shared_ptr<Hook>;
// A picture taken with `picture`: what each pixel shows (which block, its cell, how far), for reading and colouring
// pixels that show something (highlight), and its colours as shown.
struct Picture {
  std::string name;
  int w = 0, h = 0;
  vec3 eye{0, 0, 0}, fwd{0, 0, -1}, right{1, 0, 0}, up{0, 1, 0};
  float fov = 70;          // degrees (up and down); ortho: voxels a pixel
  bool ortho = false;
  std::vector<uint32_t> state;  // per pixel: the block seen (0: sky)
  std::vector<ivec3> cell;
  std::vector<float> depth;     // voxels from the eye (0: sky)
  std::vector<uint8_t> face;
  std::vector<uint8_t> rgb;     // 3 bytes a pixel, as shown (highlights in)
  std::vector<uint8_t> base;    // ...as taken
  std::vector<uint8_t> lit;     // per pixel: 1 when a highlight coloured it
  bool greyed = false;          // (the first highlight greys what it does not colour)
  std::string file;             // its PNG ("": not saved)
};

// a rule of the world (rule fire burns off): its name, the other ways to say it, what it does
struct RuleDef {
  std::string names;  // "fire burns|fire spreads|fire" (the first is its name)
  std::string help;
  bool def = true;
  std::vector<std::string> nameList;
};
const std::vector<RuleDef>& ruleList();
const RuleDef* ruleNamed(const std::string& words);  // by any of its names

class CommandHost {
 public:
  explicit CommandHost(CmdEnv& env);
  ~CommandHost();
  CmdEnv& env;
  // run a line (chat: it may start with /); what it says goes to the player who typed it
  void run(const std::string& line, int player, bool chat = true);
  void run(const std::string& line, const Ctx& ctx, bool chat);
  // ...and what became of it: whether it could be read (the first mistake and where it is), and the task running it
  // (0: nothing to run). undoGroup: its edits undo together with the others of that group (a mod's whole build);
  // onEnd: told once it has finished (what it changed, the first error), unless it could not be read
  struct RunResult {
    bool ok = true;
    std::string error;
    int pos = -1, len = 0;  // the mistake in the line
    int task = 0;
  };
  RunResult run(const std::string& line, const Ctx& ctx, bool chat, const std::string& undoGroup,
                std::function<void(const Task&)> onEnd);
  // carry on with running commands and edits for up to budgetMs (every frame, where the world is simulated)
  void update(double budgetMs);
  bool busy() const { return !tasks_.empty() || !ops_.empty() || !runs_.empty() || !later_.empty(); }
  void cancel(int session);
  // the areas and places a parsed line names, worked out as if it ran now (nothing runs and nothing changes; areas
  // that would have to search the world, such as connected stone, are left out)
  void preview(const Script& sc, const Ctx& ctx, std::vector<PreviewShape>& out);
  // one undo step of a session's: a command's, or a hand edit (a tap, a build tool's action)
  void keepUndo(int session, std::shared_ptr<UndoRec> r);
  Session& session(int player) {
    Session& s = sessions_[player];
    s.player = player;
    return s;
  }
  std::map<std::string, Val>& globals() { return globals_; }
  // chunks running edits wait for (the world loads them whatever the distance)
  std::vector<ivec3> wantedChunks() const;
  uint32_t wantedVersion() const { return wantedVersion_; }
  // a command changes as many blocks as it says (big edits go a slice at a time); only searches that hold every cell
  // they find (connected stone, every block like this) stop this far, so they cannot fill the memory
  static constexpr int64_t kSearchMax = 64'000'000;
  size_t undoBytesMax = 64u << 20;  // per player
  size_t undoMax = 100;
  int64_t maxSteps = 1000000;       // statements one run may take
  double timeoutSec = 30;           // waiting for chunks to load
  bool parseOnlyErrors = false;
  // (tests) everything at once, however long it takes; pump: what keeps the world loading meanwhile
  void finishAll(double maxSeconds = 60, const std::function<void()>& pump = nullptr);
  const std::vector<std::unique_ptr<Task>>& tasks() const { return tasks_; }
  bool kill(int taskId);
  // (exec)
  int startOp(std::unique_ptr<EditOp> op, Task& t, double budgetMs);
  Task& spawn(const Ctx& ctx, ScriptP script, const std::vector<StmtP>* list, double wakeAt, bool quiet);
  void push(Task& t, const NodeP& group, Task::Frame::Kind kind, int64_t count, NodeP cond, bool until);
  std::function<bool(const std::string&)> isDefinition;  // (the parser: a word that is a definition's name)

  // ---- what the world keeps besides its blocks (commands.json): definitions, aliases, rules, shared $variables
  std::map<std::string, Definition> defs;
  std::function<void()> onDefsChanged;  // (the game: the other players learn the names, for colours)
  // a line about to run (typed, sent by a visitor, or from a mod): false stops it (mods: game.on("command"))
  std::function<bool(const Ctx& ctx, const std::string& line)> allowLine;
  bool rule(const std::string& name) const;  // by its name (ruleList)
  void setRule(const std::string& name, bool on);
  const std::map<std::string, bool>& rules() const { return rules_; }
  Json stateJson() const;
  void loadState(const Json& j);
  void clearState();

  // ---- command blocks
  CmdBlocks blocks;
  // run the commands of the command block at p (soon: each block runs at most once a tick, and a chain of blocks
  // running blocks deeper than 64 goes on the next tick). player: who set it off (-1: no one); reportTo: who hears
  // what it says besides its log. False when there is no command block there.
  bool runBlock(ivec3 p, int player, int depth = 0, int reportTo = -1);
  // a line a command block said (into its log, while it is still a command block)
  void blockLog(ivec3 p, const std::string& text, int kind);
  // a signal: every command block listening for it runs; how many do
  int signal(const std::string& name, int player, int depth = 0);
  // the world was opened: blocks that run on load do
  void worldOpened();
  uint64_t tick() const { return tick_; }
  int blockRuns = 0;          // (tests) blocks started so far
  int maxBlockRunsPerTick = 512;

  // ---- zones, marks, behaviours and pictures (commands_world.cpp; the first three are saved with the rest)
  std::map<std::string, Zone> zones;
  std::map<std::string, WorldMark> marks;
  std::vector<HookP> hooks;
  std::map<std::string, std::shared_ptr<Picture>> pictures;  // (while the world is open)
  int nextPicture = 1, nextHook = 1;
  // something a player did (the game tells): "break" (state: what was there), "place", "chat" (text), "join",
  // "quit". Behaviours that wait for it run, and it goes into the game log.
  void event(const std::string& kind, int player, ivec3 cell, uint32_t state, const std::string& text);
  // (update) what behaviours watch for: steps, zones gone into and out of, what players see and look at, timers
  void watch();
  int hookRuns = 0;           // (tests) behaviours run so far

 private:
  friend class Exec;
  bool work(EditOp& op, double deadline);
  void repin(const EditOp& head);
  void finishOp(EditOp& op);
  void applyEdits(EditOp& op, std::vector<std::pair<ivec3, uint32_t>>& edits);
  void stepTask(Task& t, double deadline);
  int runStmt(Task& t, const Stmt& st);
  void report(Task& t, const std::string& msg, int kind);
  void reapTasks();
  struct BlockRun {
    ivec3 cell{0, 0, 0};
    int player = -1, depth = 0, reportTo = -1;
  };
  std::deque<BlockRun> runs_, later_;
  uint64_t tick_ = 0;
  int runsThisTick_ = 0;
  std::unordered_map<ivec3, std::pair<std::string, ScriptP>, IVec3Hash> parsed_;  // each block's text, parsed
  void drainRuns();
  void startBlock(const BlockRun& r);
  void blockTriggers();
  void blockChange(EditOp& op, const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old,
                   const std::vector<uint8_t>& applied, std::vector<char>& entryChanged);
  std::vector<std::unique_ptr<Task>> tasks_;
  std::deque<std::unique_ptr<EditOp>> ops_;
  std::map<int, Session> sessions_;
  std::map<std::string, Val> globals_;
  std::map<std::string, bool> rules_;
  double watchAt_ = 0;
  std::map<std::pair<int, std::string>, bool> inZone_;  // (who is in which zone, for the game log)
  int nextId_ = 1;
  int stepping_ = 0;  // (inside stepTask)
  bool reaping_ = false;  // (inside reapTasks)
  uint32_t wantedVersion_ = 0;
  std::vector<ivec3> wanted_;
};

// a command the world was taught (define, alias), run (commands_script.cpp)
int runDefinition(Exec& ex, const Stmt& st);
// a mod's command (game.command): the values of its phrases worked out and handed to its Lua function
int runModCommand(Exec& ex, const Stmt& st);
// zones, marks and behaviours in the world's saved commands (commands_world.cpp)
void worldNamesJson(const CommandHost& h, Json& j);
void worldNamesLoad(CommandHost& h, const Json& j);
void worldNamesClear(CommandHost& h);
// a behaviour's name, and whether it still runs (it stops after failing five times in a row)
std::string hookName(const HookP& k);
bool hookEnabled(const HookP& k);

// numbers as people read them: 4,096
std::string fmtCount(int64_t n);
std::string fmtNum(double v);
std::string fmtPos(ivec3 p);

}  // namespace cmd
