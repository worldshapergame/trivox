#pragma once
// The slope fitter: a roof plane of any pitch as cells. A plane falls toward one side of a rectangle of columns, from
// its high edge down to its eave, the edge it falls toward. Each pitch is fitted the way that shows it best:
// - gentle (rising a quarter of a voxel or less per voxel, 14° or less): a stack of layers in each column, its top as
//   high as the plane over the column's middle, in 1/16 steps;
// - 45° (one up for one across): wedges, exact;
// - 26.6° (one up for two across): half wedges and half wedges on a half block, in turn, exact;
// - any other: turned layers, as thick as the pitch needs (more than the rise across a column), chained down the plane
//   as a sweep's copies are (see arch/sweep.h), the pitch in 1/256 steps of a full turn, each copy where its offset's
//   rounding leaves it nearest the plane (so neighbours meet without steps), with full blocks and layers under them up
//   to their underside at each column's high edge (so no gap is left under them).
// Under the surface the roof is `thick` voxels deep, straight down (a turned roof at least its turned layer).
// Without a direction it is a gable: two planes falling to the long sides, meeting at a ridge along the middle (an
// odd width: a flat ridge one column wide). Every plane keeps to its own columns: a turned layer reaching past them
// is cut there.
#include <vector>
#include "build/place.h"

enum class SlopeFit : uint8_t { Layers, Wedges, HalfWedges, Panels };

struct SlopeSpec {
  int x0 = 0, z0 = 0, x1 = 0, z1 = 0;  // the columns it covers (inclusive)
  int eaveY = 0;                       // the plane leaves the eave edge at the top of this row of cells
  ivec3 fall{0, 0, 0};                 // the way it falls (where rain runs off): +-x or +-z; 0: a gable
  float pitch = 30;                    // degrees, more than 0 and at most 80
  int thick = 1;                       // voxels of roof under the surface, straight down (at least 1)
  Layer mat;                           // its material (the models are the fitter's)
};

struct SlopeStats {
  SlopeFit fit = SlopeFit::Layers;
  float pitch = 0;   // as built (turned layers: in 1/256 turns)
  int layer = 0;     // turned layers: how thick (1/16 voxel)
  int dropped = 0;   // layers left out of a cell already holding MAX_LAYERS (none hidden by the others)
  float offPlane = 0;  // turned layers: the worst a copy's top sits off the plane, at right angles (its offset's rounding)
};

SlopeFit slopeFitFor(float pitch);
// the cells of the roof, each with its layers (at most MAX_LAYERS); cells are world cells. Layers in one cell may
// overlap (turned copies, the fill under them): each is the roof's, none sticks out of it
std::vector<BuildPiece> fitSlope(Registry& reg, const SlopeSpec& s, SlopeStats* stats = nullptr);
