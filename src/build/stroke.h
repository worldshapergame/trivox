#pragma once
// Shapes drawn by hand: the build tools' Line, Wall, Floor, Box, Ball, Prism and Circle (Effortless's shapes, with
// WorldShaper's extra points). From the points a player set, the spots the held block goes to, each a Move of it
// (stamped with build::stamp, so every block is the held one as a tap would place it).
//
// Stepped: the classic look, a block per cell of a grid as big as the held block (a wall of 2-voxel stones is laid
// stone by stone). Smooth (the default): lines, walls and rings at any slant are laid with blocks turned to follow
// them, each as little as it takes (a diagonal beam is planks laid along it, a wall leaned 20 degrees is flat).
// Lines and walls along the grid come out the same either way. Round solids (Box, Ball, Prism, discs) are stepped
// either way; Smooth trims their edge blocks to the exact solid (strokeSolid, build/carve.h).
//
// Points are cells (whole numbers): the cell a tap there would fill. Fewer points than a shape takes is fine (a
// shape being drawn): the missing ones are where the last one is.
#include <string>
#include <vector>
#include "build/carve.h"
#include "build/shaper.h"

namespace build {

enum class Shape : uint8_t { Single, Line, Wall, Floor, Box, Ball, Prism, Circle, Face };
constexpr int kShapes = 9;
const char* shapeName(Shape s);
enum class Fill : uint8_t { Filled, Hollow, Frame };
const char* fillName(Fill f);

struct ShapeOpts {
  bool smooth = true;
  Fill fill = Fill::Filled;  // Box, Ball, Prism, Circle; Wall and Floor: Filled or Frame (their outline)
  int thick = 1;             // hollow: the shell, 1 to 5 blocks
  bool equal = false;        // equal sides: a cube, a sphere, a regular prism, a circle (two points do it)
  double cut = 0;            // Ball: the share of it cut off below (0.5: a dome), 0 to 0.9
  int sides = 64;            // Prism: 3 to 64 (64: round)
  double top = 1;            // Prism: its top's size, a share of its base (0: a cone or a pyramid)
  bool star = false;         // Prism: every other corner pulled in halfway
};
// the main points a shape takes (start, end, height); Face takes one (the face aimed at)
int shapePoints(Shape s, const ShapeOpts& o);

struct Stroke {
  Shape shape = Shape::Line;
  ShapeOpts o;
  std::vector<D3> pts;    // the main points (cells), in the order they were set
  std::vector<D3> extra;  // extra points (cells). Line: a smooth curve through all of them, start, extras, end;
                          // Wall: its foot follows that curve; Floor: they are its corners (start, extras, end);
                          // Box: it grows to take them in; Ball: it grows (its proportions kept) to reach them;
                          // Prism: the first places its top (it leans); Circle: the first and the two main points:
                          // a circle through three points at any tilt
  double step = 1;        // the held block's size in voxels: spots this far apart
  bool down = false;      // equal sides: the height goes down from the start (Break: into what you aim at); a
                          // ball's middle is at the top of the start's cell (on the ground: a bowl)
};

// The moves that take the held block from cell 0 (where a tap at cell 0 would put it; its middle is at mid) to
// every spot of the stroke. False when there would be more than cap spots, or the shape is too big to work out
// (why says so); out then holds nothing.
bool strokeMoves(const Stroke& s, D3 mid, size_t cap, std::vector<Move>& out, std::string* why = nullptr);
// The grid cells of a stepped stroke at step 1 (what a Break shape takes away), sorted and without repeats
bool strokeCells(const Stroke& s, size_t cap, std::vector<ivec3>& out, std::string* why = nullptr);

// A round shape's exact solid (Ball, its cut part off; Prism; Circle, a disc a voxel thick, at any tilt through three
// points), in world voxels at step 1: what a Smooth Break takes away, and what a Smooth Place trims its edge blocks to.
// hollow: a Hollow one's hole (Circle's Frame too: a ring of thickness 1) is `hole`. False for the other shapes and
// fills (a Box is whole cells either way).
bool strokeSolid(const Stroke& s, Cut& solid, Cut& hole, bool& hollow);

// the turn closest to no turn that takes the grid's axes to the frame u, v, u x v (u, v of unit length and at right
// angles): what a block laid along u, with its face in the plane of u and v, is turned by
void nearestTurn(D3 u, D3 v, double R[3][3]);

// the corners of a prism's base (x, z), fitted to a box of half sides 1 around 0 (equal: the same scale both ways);
// star: a corner pulled in halfway after each (outer corners at even places)
std::vector<std::pair<double, double>> prismCorners(int sides, bool star, bool equal);

}  // namespace build
