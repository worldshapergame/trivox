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
};

class Player {
 public:
  static constexpr float HALF_W = 0.9f;        // 0.6 m wide
  static constexpr float STAND_H = 6.0f;       // 2 m
  static constexpr float CROUCH_H = 3.0f;      // 1 m
  static constexpr float STAND_EYE = 5.4f;     // 1.8 m
  static constexpr float CROUCH_EYE = 2.5f;
  vec3 pos{0, 0, 0};    // feet centre
  vec3 vel{0, 0, 0};
  float yaw = 0, pitch = 0;
  bool flying = false, crouching = false, onGround = false, inLiquid = false;
  bool crouchToggle = false;  // setting: down arrow toggles crouch instead of hold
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

 private:
  void gather(World& w, Bodies* bodies, const AABB& area);
  float sweep(int axis, float amount, const AABB& b) const;  // returns allowed movement along axis
  std::vector<AABB> boxes_;
  double lastUpTap_ = -10;
  bool holdDownIgnored_ = false;  // crouch held from before flying started (see update)
  bool crouchLatched_ = false;
};
