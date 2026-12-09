#pragma once
// Meshes and lights one LOD tile: 64^3 coarse voxels as greedy quads (the same 16-byte instances chunks use, in
// 1/8 cell units), split at the octants so each eighth of a tile can be hidden where finer terrain is drawn.
// Every face cell has a light texel and a colour.
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "core/math.h"
#include "gen/coarse.h"
#include "mesh/mesher.h"

class Registry;

// one light texel of a tile: which face of which cell (tile-local), packed
//   bits 0-5 x, 6-11 y, 12-17 z, 18-20 face (DIRS order), 21-24 height of a water surface in its cell (1/8),
//   25 seam face (it faces ground: lit from the top of the ground it belongs to), 26-27 cells of ground above it,
//   28-31 shade: how much less of the sky's light than of the sun's the face shows, in steps of 2% (a flat face of
//   a material with crevices: they darken it more out of the sun than in it, see Material::shaded)
struct LodFace {
  // frac of a card's face cell (a box's or the sea's faces have 0 to 8): lit from the card's own cell, which hides
  // nothing of it (see lightLodTile)
  static constexpr int kCard = 15;
  static uint32_t pack(int x, int y, int z, int f, int frac, bool seam, int depth, int shade = 0) {
    return (uint32_t)x | ((uint32_t)y << 6) | ((uint32_t)z << 12) | ((uint32_t)f << 18) | ((uint32_t)frac << 21) |
           ((uint32_t)seam << 25) | ((uint32_t)std::min(depth, 3) << 26) | ((uint32_t)shade << 28);
  }
  static float skyShare(uint32_t face) { return 1.0f - 0.02f * (float)(face >> 28); }
};

// The colour of a face cell: 16 bits, 5 of red, 6 of green and 5 of blue (red highest), each the square root of
// the linear value, as the world's shaders have their colours before light. Colours between two steps are rounded
// up or down from cell to cell (a fixed pattern), so that a field of cells has the colour meant on average.
inline uint16_t lodPackColor(vec3 lin) {
  auto ch = [](float v, float top) { return (uint32_t)std::lround(std::sqrt(std::min(std::max(v, 0.0f), 1.0f)) * top); };
  return (uint16_t)((ch(lin.x, 31.0f) << 11) | (ch(lin.y, 63.0f) << 5) | ch(lin.z, 31.0f));
}
inline vec3 lodUnpackColor(uint16_t c) {
  const float r = (float)(c >> 11) / 31.0f, g = (float)((c >> 5) & 63) / 63.0f, b = (float)(c & 31) / 31.0f;
  return vec3(r * r, g * g, b * b);
}

// Each pass's quads are kept in groups, so a draw can take just the ones that may show: by face direction (in the
// order +y +x -x +z -z -y), then seam faces apart from the rest, then by the eighth of the tile they lie in.
constexpr int LOD_GROUPS = 6 * 2 * 8;
inline int lodFaceOrder(int f) { static const int o[6] = {1, 2, 0, 5, 3, 4}; return o[f]; }  // DIRS face -> order
inline int lodGroup(int f, bool seam, int oct) { return (lodFaceOrder(f) * 2 + (seam ? 1 : 0)) * 8 + oct; }
// The faces up and down of a group lie in the order of their layers, and of them a draw takes only the layers that
// can face the camera: tops under it, undersides over it. (Most of the land in view lies in eighths the camera is
// level with, where neither direction can be left out as a whole.) LodLayers tells where each layer ends: per such
// group (index: 16 for faces down, + 8 for seam faces, + the eighth) at[] gives its row in ends (0xff: it has no
// quads), and the row's 32 numbers how many of its quads lie in its first layer, its first two, ...
struct LodLayers {
  uint8_t at[32];
  std::vector<uint16_t> ends;
  LodLayers() { std::fill(at, at + 32, (uint8_t)0xff); }
  // group: as lodGroup gives it. Returns false for the groups of faces to the sides.
  static bool index(int group, int& t) {
    const int order = group >> 4;
    if (order != 0 && order != 5) return false;
    t = (order ? 16 : 0) + (group & 15);
    return true;
  }
  // how many quads of the group lie in its layers 0..layer (layer: in the group's eighth, 0..31; below 0: none)
  uint32_t upTo(int t, int layer, uint32_t all) const {
    if (layer < 0) return 0;
    if (at[t] == 0xff) return all;
    return ends[(size_t)at[t] * 32 + (size_t)std::min(layer, 31)];
  }
};

// The passes of a tile. Nearly all of it is drawn flat: every face cell in one colour, the average of what the
// block shows on that side (leaves as a closed surface, darker by what shows through them), whatever it is made of,
// so its faces merge across materials that reflect alike. Blocks that glow are drawn by the world's shader with their
// material, as chunks are; water, ice and glass too, after everything else. Crossed cards (leaves and the wood
// of trees near the player: see meshLodTile) are drawn flat too, cut out, after all that is opaque.
enum { LOD_FLAT = 0, LOD_MATERIAL = 1, LOD_CLEAR = 2, LOD_CARD = 3, LOD_PASSES = 4 };

// How a flat face reflects the sun and the sky, in the few steps its quad can tell the flat program (QuadInst::c):
// bits 0-1 how wide its highlight is (the world shader's a2 from far away; kLodGlossA2 has each step's value), bits
// 2-3 how much of it is metal (in halves). Faces merge within a step only, so the steps are few and wide: soil,
// grass, sand and gravel share one, rock and snow the next, leaves and planks the third.
// Bits 4-7: how much of the sun's light the face takes, bits 8-11 how much of the sky's: 1 - kLodShareStep for each
// step (lodShareCode). The sun's is what it scatters and its highlight, the sky's what it scatters and reflects. A
// face of leaves stands for a crown's rough skin of leaves and the holes between them, much of which lies in the
// crown's own shade, out of the sun and with little of the sky to see (see farState in lodmesh.cpp).
constexpr float kLodGlossA2[4] = {0.2f, 0.37f, 0.57f, 0.87f};
constexpr float kLodShareStep = 0.05f;
inline int lodGloss(float a2, float metal) {
  return (a2 < 0.28f ? 0 : a2 < 0.45f ? 1 : a2 < 0.7f ? 2 : 3) | ((metal < 0.25f ? 0 : metal < 0.75f ? 1 : 2) << 2);
}
inline int lodShareCode(float share) { return std::clamp((int)std::lround((1.0f - share) / kLodShareStep), 0, 15); }

struct LodMesh {
  int level = 0;
  ivec3 tile;
  std::vector<QuadInst> quads[LOD_PASSES];  // per pass (LOD_...)
  std::vector<uint32_t> faces;     // per light texel (LodFace), in the order the quads index them
  std::vector<uint16_t> light;     // per light texel: sun visibility (low byte) and sky visibility (high byte)
  std::vector<uint16_t> color;     // per light texel: the face cell's colour (lodPackColor; flat quads only)
  uint32_t cardTexels = 0;         // light texels of crossed cards (LOD_CARD)
  ivec3 bmin{0, 0, 0}, bmax{0, 0, 0};  // cells with faces (tile-local, bmax exclusive)
  uint32_t groupStart[LOD_PASSES][LOD_GROUPS + 1] = {};  // per pass: where each group's quads start (and the end)
  LodLayers layers[2];                                   // flat and material: the layers of the faces up and down
  bool empty() const {
    for (const auto& q : quads)
      if (!q.empty()) return false;
    return true;
  }
};

// Which coarse cells stop light, for a whole tile column (shared by its tiles and kept to re-light them when the
// sun moves)
struct LodOcc {
  int nx = 0, ny = 0, nz = 0, y0 = 0;
  std::vector<uint64_t> bits;
  void build(const Registry& reg, const CoarseGrid& g);
  bool at(int x, int y, int z) const {
    size_t i = ((size_t)y * nz + z) * nx + x;
    return (bits[i >> 6] >> (i & 63)) & 1;
  }
  size_t bytes() const { return bits.size() * 8; }
};

// tile ty of a grid (coarse y from ty * 64): quads, light texels, colours and bounds. shaded: the colours are those
// the world shader shows with surface depth on (darker by the crevices of each material), else the plain ones.
// cards: the grid's cards are drawn (CoarseGrid::cards): each such cell as three cards through its middle, one
// across each axis, cut out as its outline seen along that axis (LOD_CARD), in place of the block kept there. Such a
// block hides nothing then: the faces beside it show through the cards' holes. The cards of a slice merge where
// they lie side by side and reflect alike; a card's face cell has two light texels: the light of its side across
// the axis (+) with the cell's colour, then that of the other side (-) with the cut-out (its 16 bits for a colour).
void meshLodTile(const Registry& reg, const CoarseGrid& g, int ty, LodMesh& out, bool shaded = true, bool cards = false);
// sun and sky visibility of every light texel (coarse rays: the sun reaches 220 voxels like in chunks, the sky 28)
void lightLodTile(const LodOcc& occ, int level, int ty, vec3 sunDir, bool sunUp, LodMesh& m, bool sunOnly = false);
