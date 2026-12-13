#pragma once
// Self-building blocks turned and sized: arches, columns and mouldings (arch/archfit.h, columnfit.h, profilefit.h)
// at any angle and any size. A builder placed other than upright (tilted by any angle with the rotation pad, upside
// down, on its side, mirrored), sized or moved off its cell is a framed builder: the builder's twin (Twin::Framed),
// drawn as it was placed. A builder of the same kind and material placed against a framed builder, or against a
// piece of what its group built, takes its turn and its size and stands against the face tapped, its size away along
// the turned axes, the way upright builders stand side by side; so a group laid of them is the group of upright
// builders it stands for, turned and sized. What it builds is what that upright group builds, turned and sized the
// same way and standing where the builders are: twins of the pieces built (Twin::Built). Each builder that went into
// the build stays in its cell as a marker (Twin::Marker: nothing drawn, never in the way) that remembers where it was
// and how it was turned: placing more builds the group again, and breaking a piece takes out the builder nearest to it
// (or the whole build and its builders) and builds again what is left.
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "build/place.h"
#include "world/registry.h"

// the builder a layer is (an arch's, a column's or a moulding's, or a twin of one): its model, -1 if none
int framedBase(const Registry& reg, const Layer& l);
// what a layer is to the framed builds (Twin::None: nothing of them)
Twin framedKind(const Registry& reg, const Layer& l);
// Whether a builder placed as l (its orientation and its block turn as placed) is framed: anything but upright (a
// quarter turn about the vertical), one voxel, on its cell
bool framedPlaced(Registry& reg, const Layer& l);
// whether a cell can take a framed builder's piece as one more layer: all it holds is framed builders, markers and
// built pieces, and l is clear of the built pieces (framed builders of one lattice may share the faces between them)
bool framedRoom(Registry& reg, uint32_t s, const Layer& l);
// A framed builder's pieces (framedPlace) put into the world: the cells and their new states, each piece where it
// has room as framedRoom has it (into loose cells alone); empty when its own piece has none
std::vector<std::pair<ivec3, uint32_t>> framedPut(Registry& reg, const std::function<uint32_t(ivec3)>& get,
                                                  const std::vector<BuildPiece>& ps);
// Where a framed builder goes when placed (l: a piece of it as placed with its piece 0 at target) on what
// was tapped (the cell, its layer, the point in voxels and the face): against the face of the framed builder or the
// built piece tapped, in its group's turn and size; on anything else at target, as placed. Its pieces, the one in its
// own cell (`at`) first; empty when it cannot go there (`why` says why). Inside a build of the same material (an
// arch's ring below its top row) it is its marker alone: framedBuild then builds with it or refuses it. rayDir: the
// way the tap went (the face tapped is the one it came in by, even when it hit inside an opening of the shape).
std::vector<BuildPiece> framedPlace(Registry& reg, const std::function<uint32_t(ivec3)>& get, Layer l, ivec3 target,
                                    ivec3 hitCell, int hitLayer, vec3 hitPoint, int hitFace, ivec3& at,
                                    std::string* why = nullptr, vec3 rayDir = vec3(0, 0, 0));
enum class FramedChange { Placed, Broke, BrokeWhole };
// What a change makes of the framed group it is in: Placed (the framed builder l was just placed, its own piece in
// cell; or its marker, placed inside a build: empty unless the group builds with it), Broke (the layer l of cell, a framed builder or a built piece, was broken: the builder nearest to it goes and
// the rest builds again) or BrokeWhole (a built piece: its whole build goes with every builder in it). The cells and
// their new states (empty: nothing changes, or l is not part of a framed group; `why` says when a build could not be
// made).
std::vector<std::pair<ivec3, uint32_t>> framedBuild(Registry& reg, const std::function<uint32_t(ivec3)>& get, ivec3 cell,
                                                    const Layer& l, FramedChange how, std::string* why = nullptr);
