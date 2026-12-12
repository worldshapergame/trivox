#pragma once
// Trivox commands: what the parser makes of a line. A line is statements (split by ; then and new lines); a statement
// is a verb, the noun after it (its object) and phrases, each led by a keyword (from, to, with, in...) in any order.
// Every value is a small tree of Nodes, worked out when the statement runs (so variables and "there" are current).
// The parser also notes what each word means (Spans: its colour while typing), the errors, and what could be typed at
// each place (Expects: the suggestions).
#include "world/paint.h"
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <cstdint>
#include "core/math.h"

namespace cmd {

// what a word is (the colour of its letters)
enum class Cat : uint8_t {
  None, Verb, Keyword, Flag, Texture, Model, Mix, Number, Unit, Place, Direction, Player, Variable, Definition,
  Logic, Brace, String, Comment, Operator, Filler, Property, Function, Error,
  Colour  // a colour (id: 0xRRGGBB, shown in it)
};
// marks under or over a word
enum : uint8_t { D_ERROR = 1, D_ASSUMED = 2, D_GLOW = 4, D_DESTROYS = 8, D_AREA = 16 };
// what its outline says (a second meaning)
enum : uint8_t { O_NONE = 0, O_READS, O_CREATES, O_DESTROYS, O_MADE, O_MATCHED, O_PERSON, O_POSITION };

struct Span {
  int pos = 0, len = 0;
  Cat cat = Cat::None;
  uint8_t outline = O_NONE, deco = 0;
  uint8_t axis = 0;   // coordinates: 1 x, 2 y, 3 z
  int id = -1;        // texture id (its colour); mixes: texture A
  int id2 = -1;       // mixes: texture B (the word fades from A's colour to B's)
  int area = -1;      // part of the n-th area of the line (its overline, the same colour as its outline in the world)
  int depth = 0;      // braces: how deep
};
struct Diag {
  int pos = 0, len = 0;
  std::string msg;
  bool error = true;                // else an assumption ("no model given: a cube")
  std::vector<std::string> fixes;   // did you mean
};

// value kinds (what a phrase takes)
enum Kind : uint32_t {
  K_NONE = 0, K_NUM = 1u << 0, K_POS = 1u << 1, K_AREA = 1u << 2, K_FILTER = 1u << 3, K_BLOCK = 1u << 4,
  K_PLAYERS = 1u << 5, K_DURATION = 1u << 6, K_ANGLE = 1u << 7, K_AXIS = 1u << 8, K_DIR = 1u << 9, K_TEXT = 1u << 10,
  K_BOOL = 1u << 11, K_GROUP = 1u << 12, K_COND = 1u << 13, K_VAR = 1u << 14, K_NAME = 1u << 15, K_WORD = 1u << 16,
  K_TARGET = 1u << 17, K_ANY = 1u << 18, K_VERB = 1u << 19,
  K_MODEL = 1u << 20, K_MIX = 1u << 21,  // (suggestions only: a model after a texture, a mix after two textures)
  K_SIZE = 1u << 22,                     // one to three numbers: 10, 10 by 6 by 8, 10x6x8 (width, height, depth)
  K_TRIGGER = 1u << 23,                  // when a command block runs: every 2 s, when a player is near 5, on signal door
};
const char* kindName(uint32_t k);  // "a block", "a place"...

// what could be typed at a place in the line (suggestions)
struct Expect {
  int pos = 0;                      // where the word would start
  uint32_t kinds = 0;               // value kinds
  std::vector<std::string> words;   // keywords and fixed words
};

enum class N : uint8_t {
  // numbers
  Num, Var, Bin, Neg, Call, Prop, Count, Dist, Word, Str,
  // places
  Coords, Coord, Named, PlayerPos, Offset, Side, AreaPoint, FilterPos,
  // areas
  Box, Sel, Sphere, Cube, Cyl, Chunk, Column, Connected, Structure, Matching, Union, Except, ExceptFilter, Intersect,
  PosArea,
  // what blocks
  FTex, FModel, FBoth, FProp, FNot, FOr,
  // blocks
  Block, Air,
  // players
  PMe, PName, PAll, POthers, PNearest, PWithin,
  // a group of statements
  Group,
  // conditions
  Cmp, Is, ThereIs, And, Or, Not, TimeIs, PlayerIs, Bool,
  // places written one after another (curve through A, B, C)
  PosList,
  // a zone the world keeps (zone castle: an area; as a place, its middle) and a mark (mark gate: a cell)
  Zone, MarkPos,
};

struct Script;
struct BlockAst;
struct Node;
using NodeP = std::shared_ptr<Node>;
struct Node {
  N k = N::Num;
  int pos = 0, len = 0;
  double num = 0;
  std::string s;        // names, operators, words
  std::string unit;     // a number's unit (canonical: see canonicalUnit)
  int a = 0, b = 0;
  ivec3 v{0, 0, 0};
  std::vector<NodeP> kids;
  std::shared_ptr<BlockAst> blk;
  std::shared_ptr<Script> script;
  int area = -1;        // an area phrase: its number in the line (its overline's colour, its outline's in the world)
  int colour = -1;      // filters: the colour on the texture (0xRRGGBB); -1 any, -2 none ("uncoloured marble"), -3 some
                        // ("coloured marble")
  NodeP kid(size_t i) const { return i < kids.size() ? kids[i] : nullptr; }
};

// a block as written: up to 4 layers (joined by +), or a variety of blocks (random, checker, stripes, gradient)
struct LayerAst {
  int texA = -1, texB = -1, model = -1, mix = -1;  // -1: not given
  NodeP mixP[4];                                   // mix parameters as given (0..100 %, seed 0..255)
  int texPos = -1, modelPos = -1;                  // where they were written
  // orientation: facing (0 me, 1 away, 2.. a direction face + 2), up (a face), or rot as a number
  int facing = -1, up = -1;
  NodeP rot;
  struct Op { uint8_t kind; ivec3 axis; bool world; NodeP amount; };  // turn/tilt/roll/mirror/size/offset
  enum : uint8_t { TURN = 0, TILT, ROLL, MIRROR, SIZE, OFFSET };
  std::vector<Op> ops;
  // the colour on texture A and on B, where one was said ("red marble", "marble coloured #c03020 multiply 60%"; a
  // Paint of mode none: "no colour"), and where. A layer can be a colour alone ("paint ... with ochre")
  Paint paint[2];
  bool paintSaid[2] = {false, false};
  int paintPos[2] = {-1, -1};
  bool colourOnly() const { return texA < 0 && model < 0 && (paintSaid[0] || paintSaid[1]); }
};
struct BlockAst {
  bool air = false;
  std::vector<LayerAst> layers;
  enum : uint8_t { SINGLE = 0, WEIGHTED, CHECKER, STRIPES, GRADIENT, RANDOM };
  uint8_t variety = SINGLE;
  std::vector<std::pair<NodeP, std::shared_ptr<BlockAst>>> choices;  // weights (NodeP, may be null) and blocks
  ivec3 axis{0, 1, 0};
  NodeP size;
  NodeP var;  // a block kept in a variable
  // a command block's commands (running {...}) and when they run (every 2 s, when a player is near 5, on signal
  // door...; see cmdblocks.h), or disabled / enabled
  bool hasCommands = false;
  std::string commands;
  int commandsPos = -1;
  std::string trigger;       // a trigger's name (triggerName), empty: not given
  NodeP triggerArg;          // every: seconds; near: blocks
  NodeP triggerPeriod;       // while near ... every: seconds
  std::string signal;        // on signal: its name
  int8_t enabled = -1;       // -1 not given, 0 disabled, 1 enabled
};

struct CmdDef;
struct Stmt {
  const CmdDef* cmd = nullptr;
  int pos = 0, len = 0;      // the statement in the line
  int verbPos = 0, verbLen = 0;
  std::string verb;          // as typed
  NodeP object;
  std::vector<std::pair<int, NodeP>> phrases;  // (phrase index in the command, value)
  uint64_t flags = 0;        // bit i: the command's flag i
  std::string sep;           // what ended it: ";" "then" "\n" or ""
  std::string def;           // a user definition this runs (define), and its arguments
  std::vector<NodeP> args;
  bool bad = false;
  NodeP phrase(int i) const {
    for (auto& p : phrases)
      if (p.first == i) return p.second;
    return nullptr;
  }
  bool flag(int i) const { return (flags >> i) & 1u; }
};
using StmtP = std::shared_ptr<Stmt>;

struct Script {
  std::string src;
  std::vector<StmtP> stmts;
  std::vector<Span> spans;
  std::vector<Diag> diags;
  std::vector<Expect> expects;
  int areas = 0;  // how many area phrases it has (numbered in order)
  std::set<std::string> taught;  // names it defines (define, alias): the statements after them may use them
  bool ok() const {
    for (auto& d : diags)
      if (d.error) return false;
    return true;
  }
  const Diag* firstError() const {
    for (auto& d : diags)
      if (d.error) return &d;
    return nullptr;
  }
};
using ScriptP = std::shared_ptr<Script>;

}  // namespace cmd
