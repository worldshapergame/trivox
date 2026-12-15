#pragma once
// The build tools' core: moves, stamps, repeats and limits. Placing by hand, shapes, copies, carving and commands all
// come here for what blocks become; nothing here touches the world or draws (the callers read cells, call these,
// and edit). Units are voxels in world coordinates: cell c fills [c, c + 1) and its middle is c + 0.5.
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include "core/math.h"
#include "world/registry.h"

namespace build {

struct D3 {
  double x = 0, y = 0, z = 0;
  D3() = default;
  D3(double a, double b, double c) : x(a), y(b), z(c) {}
  explicit D3(vec3 v) : x(v.x), y(v.y), z(v.z) {}
  explicit D3(ivec3 v) : x(v.x), y(v.y), z(v.z) {}
  double operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
  double& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
  D3 operator+(D3 o) const { return {x + o.x, y + o.y, z + o.z}; }
  D3 operator-(D3 o) const { return {x - o.x, y - o.y, z - o.z}; }
  D3 operator*(double k) const { return {x * k, y * k, z * k}; }
  D3 operator-() const { return {-x, -y, -z}; }
  vec3 f() const { return vec3((float)x, (float)y, (float)z); }
};
inline double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double length(D3 a) { return std::sqrt(dot(a, a)); }
inline D3 normalize(D3 a) { double l = length(a); return l > 1e-12 ? a * (1.0 / l) : D3(); }

// A move of a build: a point p goes to pivot + shift + size * R (p - pivot). R is orthonormal; with det -1 it
// mirrors. One block, a shape's spot, a copy and every repeat of one are each a Move.
struct Move {
  double R[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  double size = 1;
  D3 pivot, shift;
  D3 apply(D3 p) const;
  D3 turn(D3 v) const;    // R v
  Move then(const Move& b) const;  // this, then b
  Move inverse() const;
  bool mirrors() const;
  bool identity(double eps = 1e-9) const;
  // a quarter turn or mirror of the grid at size 1 that takes every cell to a whole cell: cell c goes to M c + origin
  bool onGrid(int M[3][3], ivec3& origin) const;
  // a share f of this move (0: none of it, 1: all of it): the turn about the same axis by f of its angle, the size
  // by size^f, the shift by f, about the same pivot. A mirroring move mirrors at any share above 0
  Move part(double f) const;
  static Move by(D3 d);
  static Move turnAbout(D3 pivot, D3 axis, double deg);
  static Move mirrorAcross(D3 point, D3 normal);
  static Move sizeAbout(D3 pivot, double s);
};

// ---------------------------------------------------------------- stamps
// Exact: every block keeps its exact turn, size and offset (a turned build looks exactly turned, without steps):
// each block's middle is moved, it goes to the cell nearest it and what is left over is its offset, its turn joins
// the move's and its size is multiplied; a block reaching other cells leaves its pieces there. Stepped: the classic
// look, a block per cell (each cell takes what the move brings to its middle, turned the nearest quarter turn).
// Moves on the grid (quarter turns, mirrors, whole-cell shifts) come out the same either way, exact.
enum class How : uint8_t { Exact, Stepped };
struct Report {
  int64_t blocks = 0;  // blocks moved
  int64_t cells = 0;   // cells written
  int64_t merged = 0;  // pieces left out: more than 4 blocks reached one cell (the biggest stay)
  int64_t tooBig = 0;  // blocks that could not grow that much (they stay at the largest size a block can have)
};
using Cells = std::vector<std::pair<ivec3, uint32_t>>;
// The blocks of `src` (cells and states; air is skipped) under each of `moves`: the cells they fill and what each
// holds, sorted by cell (y, then z, then x). Blocks of several copies reaching one cell share it, 4 at most.
void stamp(Registry& reg, const Cells& src, const std::vector<Move>& moves, How how, Cells& out, Report* rep = nullptr);
inline void stamp(Registry& reg, const Cells& src, const Move& m, How how, Cells& out, Report* rep = nullptr) {
  stamp(reg, src, std::vector<Move>{m}, how, out, rep);
}

// One cell's layer moved exactly (the whole block when it is a piece of a bigger one: call once per block, see
// stamp): the layers it leaves in each cell it reaches.
struct Placed {
  ivec3 cell;
  Layer l;
  bool fixed = false;
};
void moveLayer(Registry& reg, ivec3 cell, const Layer& l, bool fixed, const Move& m, std::vector<Placed>& out,
               Report* rep = nullptr);
// layers placed in cells as states: 4 at most to a cell (the biggest), a plain cube alone (what else is in its cell
// is inside it), sorted by cell
void merge(Registry& reg, std::vector<Placed>& in, Cells& out, Report* rep = nullptr);

// ---------------------------------------------------------------- curves
// the smallest turn taking unit a to unit b (opposite ways: none)
void turnFromTo(D3 a, D3 b, double R[3][3]);
// Catmull-Rom through the points (uniform; parabolic ends: three points on a circle make a round arc), sampled at most
// `spacing` apart
std::vector<D3> curveThrough(const std::vector<D3>& p, double spacing);
// points along a polyline every `gap` or less of its length (both ends in), with the way it goes there
void alongPolyline(const std::vector<D3>& line, double gap, std::vector<D3>& at, std::vector<D3>& way);

// ---------------------------------------------------------------- repeats
// Patterns on top of every action (Effortless's patterns, Axiom's symmetry): each move of what is done is repeated
// by each repeat of the chain in turn.
struct Repeat {
  enum Kind : uint8_t { Mirror, Array, Radial } kind = Mirror;
  D3 point;          // the mirror planes' and the radial axis' point
  D3 normal[3];      // mirror: the planes' normals (`planes` of them); radial: normal[0] is the axis
  int planes = 1;
  int count = 2;     // array: copies, the first included; radial: slices
  Move step;         // array: from one copy to the next
  // array along a curve: with 2 points or more, the copies are spread evenly along the smooth curve through them
  // (the first stays where it is: the curve starts at path[0]), each turned with the curve when follow (else only
  // moved)
  std::vector<D3> path;
  bool follow = true;
};
constexpr int kMaxRepeatCount = 64;  // an array's copies, a radial's slices
// how many of what is done one repeat makes (the first is it, as it is)
int instances(const Repeat& r);
std::vector<Move> expand(const std::vector<Repeat>& chain, std::vector<Move> moves);
// The moves of `count` copies spread along the smooth curve through `path` (the first: none)
std::vector<Move> pathMoves(const std::vector<D3>& path, int count, bool follow);
// Copies of a ghost (WorldShaper's signed count, never 0): +n spreads n copies up to the ghost, each with its share
// of the ghost's turn and size, so a row twists and tapers (the last is the ghost); -n repeats the ghost's whole
// move n times, each from where the last ended (spirals, coiling stairs; the first is the ghost)
std::vector<Move> copies(const Move& ghost, int n);

// ---------------------------------------------------------------- limits
// Survival players have every tool; what one action may reach is limited (literally and otherwise). One table,
// checked where the world is simulated (the host), so a visitor cannot get around it.
struct Limits {
  bool survival = false;
  double reach = 96;      // voxels from the eye to anything an action touches or aims at
  int maxSide = 0;        // the longest side of what one action changes (0: no limit)
  int64_t maxCells = 0;   // cells one action changes (0: no limit)
  int maxCopies = 0;      // copies and repeats, multiplied together (0: no limit)
  int maxSel = 0;         // a side of the selection (0: no limit)
  bool farReach = true;   // Far reach (256 voxels) may be switched on
  bool noClip = true;     // No clip may be switched on
  bool airAnywhere = true;  // Air place at any distance (else within reach)
  static Limits creative();
  static Limits survivalReach();
};
constexpr double kFarReach = 256;
struct ActionSize {
  double farthest = 0;    // from the eye, the farthest point it touches or aims at
  bool any = false;       // cells changed (lo, hi their bounds)
  ivec3 lo{0, 0, 0}, hi{0, 0, 0};
  int64_t cells = 0;
  int copies = 1;
  bool selecting = false;  // the selection's bounds (selLo, selHi)
  ivec3 selLo{0, 0, 0}, selHi{0, 0, 0};
  void add(ivec3 c);       // a changed cell
};
// "" when allowed; else why not, in a few words ("32 voxels at most")
std::string check(const Limits& L, const ActionSize& a);
// how far a cell is for the hand: from the eye to its nearest point (a ray's hit lies on the cell it hits, so what a
// tap reaches is within reach)
double cellReach(vec3 eye, ivec3 c);
// the size of an action changing these cells, seen from the eye, with that many copies
ActionSize measure(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 eye, int copies);

}  // namespace build
