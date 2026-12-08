#pragma once
// The rotation pad: how the next blocks are turned, mirrored, sized and moved before they are placed.
// Everything is kept in your frame: x to your right, y up, -z away from you (the frame of a block standing on the
// ground facing you, the way blocks are placed), so "tilt away" tilts the block away from you whichever way you
// look. Placing turns it into the frame of the block as placed (see xformIn).
#include "world/registry.h"
#include "core/util.h"

struct PlacePad {
  float R[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // the turn (a proper rotation)
  bool mirror = false;                                // the model's x mirrored before the turn
  int step = 15;                                      // degrees per press
  int size = 16;                                      // 1/16 voxel (16: one voxel)
  int off[3] = {0, 0, 0};                             // 1/16 voxel: right, up, toward you
  bool fixed = false;                                 // static: what is placed stays where it is (sand does not fall)
  double shownAt = -1e9;                              // when a turn or mirror last asked for the ghost preview

  static constexpr int kMinSize = 4, kMaxSize = 128, kMaxOff = 32;

  void resetTurn();  // the turn and mirrors (what tapping the pad's centre does)
  void resetAll();
  bool turnIsIdentity() const;
  bool identity() const;
  // turn about an axis of your frame (one of the six directions) by deg, right-handed
  void turn(ivec3 axis, float deg);
  // mirror across the plane through the block's centre perpendicular to an axis of your frame
  void flip(ivec3 axis);
  // as stored (a block whose frame is yours)
  Xform xform() const;
  // for a block placed with orientation `block` while your frame is `you` (both turning the world's axes): the same
  // turn, mirror and offset as you see them, in the block's own frame
  Xform xformIn(const Orientation& block, const Orientation& you) const;
  // a turn matrix (a proper rotation), a mirror of the model's x, a size and an offset as an Xform (commands allow
  // bigger sizes and offsets than the pad: up to 255/16 voxels and +-127/16)
  static Xform build(const float R[3][3], bool mirror, int size, const int off[3], int maxSize = kMaxSize, int maxOff = kMaxOff);
  // the camera's forward and right, snapped to the nearest horizontal world axis
  static ivec3 forwardAxis(vec3 camForward);
  static ivec3 rightAxis(vec3 camForward);

  void write(ByteWriter& w) const;
  void read(ByteReader& r);
};
