#pragma once
// Carving: any block cut by any solid, exactly. A carved block is a model of its own (a carved model), made from a
// recipe: the model it was, and the cuts, each a solid (a ball, a box, a prism, a half space or any model) put by a
// map into the model's own frame, and taken away or kept. The recipe is the carved model's name (the model's name,
// "~c", the cuts), so world files and the network carry it as they carry any model made while the game runs
// (Registry::modelOrMake makes it again from the name). The same recipe is one model, whatever cell or block uses it.
//
// The cut is exact: the model's surface (its boxes and polygons) is clipped against the cutter's, and the cutter's
// faces inside the model are added (solid set operations on polygons, through BSP trees). A round cutter (a ball, a
// round prism) is a fine polyhedron fixed in its own frame, so every cell a ball crosses cuts along the same facets
// and the cells meet without seams. Textures follow the world on polygons, so the new faces match the block's.
//
// Units: a cut's map takes its solid's own frame into the model's frame, in 1/16 voxel (the model's 0..16 cube).
// The world level (what a world cut does to a cell's state) maps world voxels to each layer's model frame.
#include <functional>
#include <string>
#include <vector>
#include "build/shaper.h"

namespace build {

// The cutters' own frames: Ball the ball of radius 1 about 0; Box the cube [-1, 1]^3; Prism its base polygon
// (prismCorners, or a circle when round) across x and z at y 0 and its top (sized by `top`) at y 1; Half the half
// space y <= 0; Model the model's own 0..16 cube.
enum class CutKind : uint8_t { Ball, Box, Prism, Half, Model };
struct Cut {
  CutKind kind = CutKind::Box;
  bool keep = false;  // keep what is inside it (trim to it) instead of taking it away
  int sides = 64;     // Prism: 3 to 64 (64 and no star: round)
  double top = 1;     // Prism: the top's size, a share of the base
  bool star = false;  // Prism: every other corner pulled in halfway
  bool equal = false; // Prism: corners fitted to equal sides (prismCorners)
  double low = -1;    // Ball: only its part at y >= low (its own frame; -1: all of it; 0: the top half, a dome)
  std::string model;  // Model: its name
  // Ball, round Prism: how fine its facets are (a ball: each of a cube's 6 faces split steps x steps; a round prism:
  // its sides). 0: from its size. A world cut fixes it before it is mapped into each block (cutSteps), so every
  // block it crosses cuts along the same facets, whatever the block's size or turn
  int steps = 0;
  double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  D3 t;
  D3 map(D3 p) const;  // own frame to the target frame
};
// most cuts one carved model keeps (a block carved more often than that is not carved further)
constexpr int kMaxCuts = 8;

// A carved model's name from the model it was carved from and its cuts (numbers rounded, so the same cut is the same
// name); and back. parseCarved is false for a name that is not a carved model's.
std::string carvedName(const std::string& base, const std::vector<Cut>& cuts);
bool parseCarved(const std::string& name, std::string& base, std::vector<Cut>& cuts);

// The geometry of the model carved by the cuts, as polygons (3 or 4 corners, facing out) in its 0..16 frame. Model
// cutters are looked up by name (made if they need making). Empty: nothing is left.
void carveGeometry(Registry& reg, const ModelDef& base, const std::vector<Cut>& cuts, std::vector<ModelPoly>& out);
// Registry::modelOrMake's maker for carved names: adds the model (true) or says it cannot be one
bool makeCarvedModel(Registry& reg, const std::string& name);

// ---- the world level
// A cut in the world: its map takes the solid's own frame to world voxels.
// A block as a cutter: the whole block a layer in `cell` belongs to (all its pieces), where it lies (a full cube: a
// Box). False when it has no solid to cut with (a marker, or a carved model: those are not cutters)
bool layerCut(Registry& reg, const Layer& l, ivec3 cell, Cut& out);
// a world cut taken along by a move
Cut movedCut(const Cut& c, const Move& m);
// Its facets fixed for its size (Cut::steps; facets about an eighth of a voxel across)
void cutSteps(Cut& worldCut);
// The cells it can reach (inclusive)
void cutCells(Registry& reg, const Cut& worldCut, ivec3& lo, ivec3& hi);
// Where a cell lies against a world cut (its facets fixed by cutSteps first): -1 surely clear of it, 1 surely inside
// it, 0 across its surface or not sure (a model cutter is never sure). Cheap: no carving.
int cutCellSide(const Cut& worldCut, ivec3 cell);
// How the cut changes a layer (of the cell `cell`): its new model (the carved one, or the same), or -1 when nothing
// of it is left. Pieces of one block (a bigger or turned block, see Xform) all get the same model. why: the world's
// shapes ran out, or the block was carved too often (then the layer stays as it was).
int carveLayer(Registry& reg, const Layer& l, ivec3 cell, const Cut& worldCut, std::string* why = nullptr);
// The same for a cell's state: false when the cut leaves it as it is; out is 0 when nothing is left.
bool carveState(Registry& reg, uint32_t state, ivec3 cell, const Cut& worldCut, uint32_t& out, std::string* why = nullptr);
// Whether a point (world voxels) lies inside the cut's solid (the polyhedron it is cut with)
bool insideCut(Registry& reg, const Cut& worldCut, D3 p);
// What a cut does to the world: each cell it changes and its new state (0: nothing left), the cells it reaches within
// lo..hi (inclusive). A big block's pieces change together (those beyond lo..hi too), and a piece left with nothing
// of its block in its cell goes. False when more than cap cells would change (why says so; out is then empty).
bool carveWorld(Registry& reg, const std::function<uint32_t(ivec3)>& get, const Cut& worldCut, ivec3 lo, ivec3 hi,
                size_t cap, std::vector<std::pair<ivec3, uint32_t>>& out, std::string* why = nullptr);

}  // namespace build
