#pragma once
// Player body and movement. Units are voxels (1/3 m): 0.6 m x 2 m box, crouch to 1 m, eye at 1.8 m.
#include "core/math.h"
#include "world/world.h"

class Bodies;

struct PlayerInput {
  vec2 move;            // joystick, x = right, y = forward, length <= 1
  bool up = false;      // up arrow held
  bool down = false;    // down arrow held
  bool upTapped = false;
  bool downTapped = false;
  bool grab = false;    // take hold of the ladder the player touches (F, the Climb button)
};

class Player {
 public:
  static constexpr float HALF_W = 0.9f;        // 0.6 m wide
  static constexpr float STAND_H = 6.0f;       // 2 m
  static constexpr float CROUCH_H = 3.0f;      // 1 m
  static constexpr float STAND_EYE = 5.4f;     // 1.8 m
  static constexpr float CROUCH_EYE = 2.5f;
  static constexpr float CLIMB_V = 6.0f;       // up or down a ladder: 2 m/s
  vec3 pos{0, 0, 0};    // feet centre
  vec3 vel{0, 0, 0};
  float yaw = 0, pitch = 0;
  bool flying = false, crouching = false, onGround = false, inLiquid = false;
  bool crouchToggle = false;  // setting: down arrow toggles crouch instead of hold
  bool noClip = true;  // flying passes through everything (the power No clip; off in survival building)
  // a ladder (a block whose model's use is "climb"): nearLadder, the player touches one; climbing, holds it. Holding,
  // there is no gravity: the up and down arrows, or walking into it, move along it, and the feet go no higher than
  // its top, where a step to the floor beside it gets off. Off the ground beside a ladder, the player holds it;
  // standing on its top, the down arrow climbs down it (the player first moved out in front of it).
  bool nearLadder = false, climbing = false;
  float eyeSmooth = 0;  // visual offset smoothing step-ups
  float eyeH = STAND_EYE;  // eye height, easing between standing and crouching
  double time = 0;

  float height() const { return crouching ? CROUCH_H : STAND_H; }
  vec3 eye() const { return pos + vec3(0, eyeH - eyeSmooth, 0); }
  AABB box() const { return box(pos, height()); }
  static AABB box(vec3 p, float h) { return {p - vec3(HALF_W, 0, HALF_W), p + vec3(HALF_W, h, HALF_W)}; }
  vec3 forward() const { return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)}; }

  void update(float dt, const PlayerInput& in, World& w, Bodies* bodies);
  bool fits(World& w, Bodies* bodies, vec3 p, float h) const;
  // The ladder the player's box touches (within `reach` across): false if none. What of it the box touches: its box
  // (voxels; top = hi.y), the way out of the wall it lies on (its model's +y) and how far it leans (its foot out per
  // voxel up: see ModelDef::lean). LADDER_REACH takes hold of one; at its top the hands keep hold within LADDER_HOLD,
  // while a step goes to the floor beside it (a hole's far side is 4 voxels from its wall). Pieces whose top is above
  // maxTop are left out.
  struct Ladder { vec3 lo{0, 0, 0}, hi{0, 0, 0}; ivec3 out{0, 0, 0}; float lean = 0; };
  bool ladderNear(World& w, float reach, Ladder& l, float maxTop = 1e9f) const;
  // whether something under the feet holds the player up now (onGround is as it was before the last move across)
  bool standing(World& w, Bodies* bodies) const;
  static constexpr float LADDER_REACH = 0.3f, LADDER_HOLD = 2.2f;

 private:
  void gather(World& w, Bodies* bodies, const AABB& area);
  float sweep(int axis, float amount, const AABB& b) const;  // returns allowed movement along axis
  std::vector<AABB> boxes_;
  double lastUpTap_ = -10;
  bool holdDownIgnored_ = false;  // crouch held from before flying started (see update)
  bool crouchLatched_ = false;
  bool holding_ = false;  // took hold of a ladder (grab): held standing at its foot too, until stepping away
  bool atTop_ = false;    // at a ladder's top (on it, or holding it there): a step off it keeps hold within LADDER_HOLD
};
