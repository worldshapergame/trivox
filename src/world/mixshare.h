#pragma once
// How much of a mixed material each texture covers, and which texture's behaviour the material has.
// A block made with a texture behaves like that texture (sand falls, water flows, wood burns). A mix behaves
// like the texture that covers most of its surface; at exactly half each (as the sliders show it, to 1%)
// the simpler, more static texture wins (solid before powder, liquid, gas and fire).
#include "world/registry.h"

// Fraction of the surface that shows texture B, measured on the same pattern the world shader draws
// (a CPU port of its mix weights, sampled over the faces of many blocks). LUMA and TINT only recolour A: 0.
float mixShareB(const Material& m);
// The same, and with it what each side of a block shows of B: face[0] its top, [1] its four sides, [2] its
// underside (a top cover: nearly all of the top, a fringe of the sides, none of the underside). Returns mixShareB.
float mixShares(const Material& m, float face[3]);
// What the six faces of one block at `cell` show of B: patterns are laid out in world space, so one block
// of a 30% mix may show none of B and its neighbour most of it (texels every `step` along each face).
float blockShare(const Material& m, ivec3 cell, int step = 2);
// The share as the majority rule reads it, rounded the way the sliders display it (0..100): 50 is a tie.
// `share`: mixShareB(m) if already known.
int mixSharePercent(const Material& m, float share = -1);
// true if texture a is simpler and more static than texture b (ids break the remaining ties)
bool simplerTexture(const TextureDef& a, int ida, const TextureDef& b, int idb);
