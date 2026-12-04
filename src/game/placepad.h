#pragma once
// The rotation pad: how the next blocks are turned, mirrored, sized and moved before they are placed.
// The turn is kept in the frame a block is placed in (on the ground: the world's own axes). The pad's buttons turn
// about the axes the camera looks along, snapped to the world's (left-right, front-back, vertical), so "tilt away"
// tilts the block away from you whichever way you look; what is stored never depends on the camera.
#include "world/registry.h"
#include "core/util.h"

struct PlacePad {
  float R[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // the turn (a proper rotation)
  bool mirror = false;                                // the model's x mirrored before the turn
  int step = 15;                                      // degrees per press
  int size = 16;                                      // 1/16 voxel (16: one voxel)
  int off[3] = {0, 0, 0};                             // 1/16 voxel, in the placed frame (y: away from the face)
  double shownAt = -1e9;                              // when a turn or mirror last asked for the ghost preview

  static constexpr int kMinSize = 4, kMaxSize = 128, kMaxOff = 32;

  void resetTurn();  // the turn and mirrors (what tapping the pad's centre does)
  void resetAll();
  bool turnIsIdentity() const;
  bool identity() const;
  // turn about a world axis (one of the six directions) by deg, right-handed
  void turn(ivec3 axis, float deg);
  // mirror across the plane through the block's centre perpendicular to a world axis
  void flip(ivec3 axis);
  Xform xform() const;
  // the camera's forward and right, snapped to the nearest horizontal world axis
  static ivec3 forwardAxis(vec3 camForward);
  static ivec3 rightAxis(vec3 camForward);

  void write(ByteWriter& w) const;
  void read(ByteReader& r);
};
