#include "game/player.h"
#include "phys/bodies.h"

namespace {
constexpr float GRAVITY = 80.0f;    // voxels/s^2: jump apex ~1.3 m like the classic feel
constexpr float JUMP_V = 25.5f;
constexpr float WALK = 13.0f;       // 4.3 m/s
constexpr float CROUCH = 4.5f;
constexpr float SWIM = 7.0f;
constexpr float FLY = 33.0f;
constexpr float FLY_V = 30.0f;
}  // namespace

void Player::gather(World& w, Bodies* bodies, const AABB& area) {
  boxes_.clear();
  w.collisionBoxes(area, boxes_);
  if (bodies) bodies->collisionBoxes(area, boxes_, true);
}

float Player::sweep(int axis, float amount, const AABB& b) const {
  for (const AABB& o : boxes_) {
    bool ov = true;
    for (int k = 0; k < 3 && ov; k++)
      if (k != axis && !(b.mx[k] > o.mn[k] + 1e-4f && b.mn[k] < o.mx[k] - 1e-4f)) ov = false;
    if (!ov) continue;
    if (amount > 0 && o.mn[axis] >= b.mx[axis] - 1e-3f) amount = std::min(amount, std::max(0.0f, o.mn[axis] - b.mx[axis]));
    else if (amount < 0 && o.mx[axis] <= b.mn[axis] + 1e-3f) amount = std::max(amount, std::min(0.0f, o.mx[axis] - b.mn[axis]));
  }
  return amount;
}

bool Player::fits(World& w, Bodies* bodies, vec3 p, float h) const {
  AABB b = box(p, h);
  std::vector<AABB> tmp;
  w.collisionBoxes(b, tmp);
  if (bodies) bodies->collisionBoxes(b, tmp, true);
  AABB in{b.mn + vec3(1e-3f, 1e-3f, 1e-3f), b.mx - vec3(1e-3f, 1e-3f, 1e-3f)};
  for (auto& o : tmp)
    if (o.overlaps(in)) return false;
  return true;
}

void Player::update(float dt, const PlayerInput& in, World& w, Bodies* bodies) {
  dt = std::min(dt, 0.05f);
  time += dt;
  // double-tap up toggles flying
  if (in.upTapped) {
    if (time - lastUpTap_ < 0.3) {
      flying = !flying;
      vel.y = 0;
      lastUpTap_ = -10;
      // a crouch still held when flying starts is not "fly down" (that would sink you into the ground): it only
      // counts once it has been let go and pressed again
      holdDownIgnored_ = flying && in.down;
    } else lastUpTap_ = time;
  }
  if (!in.down) holdDownIgnored_ = false;
  bool down = in.down && !holdDownIgnored_;
  // crouch (hold, or toggle in settings); cannot stand up under a low ceiling
  bool wantCrouch = false;
  if (!flying) {
    if (crouchToggle) {
      if (in.downTapped) crouchLatched_ = !crouchLatched_;
      wantCrouch = crouchLatched_;
    } else {
      wantCrouch = in.down;
    }
  } else {
    crouchLatched_ = false;
  }
  if (wantCrouch) crouching = true;
  else if (crouching && fits(w, bodies, pos, STAND_H)) crouching = false;
  // the eye glides down and up (about a sixth of a second)
  {
    float target = crouching ? CROUCH_EYE : STAND_EYE;
    float k = 1.0f - std::exp(-dt * 16.0f);
    float step = std::max(std::fabs(target - eyeH) * k, 6.0f * dt);
    eyeH = eyeH < target ? std::min(target, eyeH + step) : std::max(target, eyeH - step);
  }

  inLiquid = w.isLiquidAt(pos + vec3(0, 1.5f, 0));
  vec3 fwd(std::sin(yaw), 0, -std::cos(yaw)), right(std::cos(yaw), 0, std::sin(yaw));
  float speed = flying ? FLY : crouching ? CROUCH : (inLiquid ? SWIM : WALK);
  vec3 wish = (right * in.move.x + fwd * in.move.y) * speed;
  float accel = (onGround || flying) ? 16.0f : 5.0f;
  float k = std::min(1.0f, accel * dt);
  vel.x += (wish.x - vel.x) * k;
  vel.z += (wish.z - vel.z) * k;
  if (flying) {
    float vy = (in.up ? FLY_V : 0) - (down ? FLY_V : 0);
    vel.y += (vy - vel.y) * std::min(1.0f, 12 * dt);
  } else if (inLiquid) {
    vel.y -= 20 * dt;
    vel.y *= 1 - std::min(1.0f, 2 * dt);
    if (in.up) vel.y = std::max(vel.y, 9.0f);
  } else {
    vel.y = std::max(vel.y - GRAVITY * dt, -160.0f);
    if (in.up && onGround) { vel.y = JUMP_V; onGround = false; }
  }

  vec3 d = vel * dt;
  // flying passes through everything: terrain, blocks, liquids and rigid bodies (nothing is pushed)
  if (flying) {
    pos += d;
    onGround = false;
    eyeSmooth = std::max(0.0f, eyeSmooth - std::max(eyeSmooth * 12.0f, 3.0f) * dt);
    return;
  }
  AABB b = box();
  float reach = std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) + 1.5f;
  gather(w, bodies, {b.mn - vec3(reach, reach, reach), b.mx + vec3(reach, reach, reach)});

  // pushed out of anything that ended up inside us (a body landing on the player)
  {
    AABB in{b.mn + vec3(0.01f, 0.01f, 0.01f), b.mx - vec3(0.01f, 0.01f, 0.01f)};
    float lift = 0;
    for (auto& o : boxes_)
      if (o.overlaps(in)) lift = std::max(lift, o.mx.y - b.mn.y);
    if (lift > 0) {
      pos.y += std::min(lift, 1.0f) + 0.001f;
      vel.y = std::max(vel.y, 0.0f);
      return;
    }
  }

  // vertical
  float dy = sweep(1, d.y, b);
  pos.y += dy;
  if (std::fabs(dy - d.y) > 1e-6f) vel.y = 0;
  b = box();
  onGround = sweep(1, -0.05f, b) > -0.05f + 1e-5f;

  // horizontal, axis by axis, with 1-voxel step-up and body pushing
  for (int axis : {0, 2}) {
    float amt = d[axis];
    if (std::fabs(amt) < 1e-7f) continue;
    float a = sweep(axis, amt, b);
    if (std::fabs(a) < std::fabs(amt) - 1e-5f) {
      bool stepped = false;
      if (onGround) {
        float rise = sweep(1, 1.01f, b);
        if (rise > 1.0f) {
          AABB up{b.mn + vec3(0, rise, 0), b.mx + vec3(0, rise, 0)};
          float a2 = sweep(axis, amt, up);
          if (std::fabs(a2) > std::fabs(a) + 1e-3f) {
            // settle onto the step
            AABB moved = up;
            moved.mn[axis] += a2;
            moved.mx[axis] += a2;
            float fall = sweep(1, -rise, moved);
            pos.y += rise + fall;
            eyeSmooth += rise + fall;
            a = a2;
            b = box();
            stepped = true;
          }
        }
      }
      if (!stepped) {
        vec3 mv(0, 0, 0);
        mv[axis] = amt;
        if (bodies) bodies->pushFrom(b, mv);
        vel[axis] = 0;
      }
    }
    pos[axis] += a;
    b = box();
  }
  eyeSmooth = std::max(0.0f, eyeSmooth - std::max(eyeSmooth * 12.0f, 3.0f) * dt);
}
