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

bool Player::ladderNear(World& w, float reach, Ladder& l, float maxTop) const {
  const AABB b = box();
  const AABB a{b.mn - vec3(reach, 0.05f, reach), b.mx + vec3(reach, 0, reach)};
  Registry& reg = w.reg();
  bool any = false;
  vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
  for (int y = (int)std::floor(a.mn.y); y <= (int)std::floor(a.mx.y); y++)
    for (int z = (int)std::floor(a.mn.z); z <= (int)std::floor(a.mx.z); z++)
      for (int x = (int)std::floor(a.mn.x); x <= (int)std::floor(a.mx.x); x++) {
        const uint32_t s = w.get(x, y, z);
        if (!s) continue;
        const BlockState& st = reg.state(s);
        for (int i = 0; i < st.n; i++) {
          const ModelDef& m = reg.model(st.l[i].model);
          if (m.use != Use::Climb) continue;
          const LayerShape* sh = st.shp[i];
          if (!sh || sh->empty) continue;
          const vec3 c((float)x, (float)y, (float)z), mn = c + sh->lo / 16.0f, mx = c + sh->hi / 16.0f;
          if (mx.x < a.mn.x || mn.x > a.mx.x || mx.y < a.mn.y || mn.y > a.mx.y || mx.z < a.mn.z || mn.z > a.mx.z) continue;
          if (mx.y > maxTop) continue;
          any = true;
          for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], mn[k]); hi[k] = std::max(hi[k], mx[k]); }
          const Orientation& o = orientation(st.l[i].rot % 24);
          l.out = ivec3(o.m[0][1], o.m[1][1], o.m[2][1]);
          l.lean = std::max(l.lean, m.lean);
        }
      }
  if (!any) return false;
  l.lo = lo;
  l.hi = hi;
  return true;
}

bool Player::standing(World& w, Bodies* bodies) const {
  const AABB b = box();
  const AABB under{b.mn - vec3(0, 0.05f, 0), vec3(b.mx.x, b.mn.y, b.mx.z)};
  std::vector<AABB> tmp;
  w.collisionBoxes(under, tmp);
  if (bodies) bodies->collisionBoxes(under, tmp, true);
  for (const AABB& o : tmp)
    if (o.mx.x > b.mn.x + 1e-4f && o.mn.x < b.mx.x - 1e-4f && o.mx.z > b.mn.z + 1e-4f && o.mn.z < b.mx.z - 1e-4f &&
        o.mx.y <= b.mn.y + 1e-3f && o.mx.y > b.mn.y - 0.05f)
      return true;
  return false;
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
  vec3 fwd(std::sin(yaw), 0, -std::cos(yaw)), right(std::cos(yaw), 0, std::sin(yaw));
  // a ladder: taken hold of with the up arrow, by walking into it or with grab, and held whenever off the ground
  // beside it; on the ground, the down arrow or a step away from it lets go (the down arrow then crouches)
  Ladder lad;
  nearLadder = !flying && ladderNear(w, LADDER_REACH, lad);
  if (!flying && (nearLadder || atTop_)) onGround = standing(w, bodies);
  if (!nearLadder && atTop_ && !onGround && !flying && ladderNear(w, LADDER_HOLD, lad, pos.y + 0.05f) &&
      pos.y >= lad.hi.y - 0.05f)
    nearLadder = true;  // (at its top, stepping off it across to the floor: not onto the foot of another one there)
  const float ladTop = lad.hi.y;
  atTop_ = nearLadder && std::fabs(pos.y - ladTop) < 0.05f;
  const vec3 ladMid = (lad.lo + lad.hi) * 0.5f;
  // standing on its top: the down arrow climbs down it, from in front of it (along the way out of its wall)
  if (nearLadder && onGround && down && lad.out.y == 0 && pos.y >= ladTop - 0.01f && pos.x + HALF_W > lad.lo.x &&
      pos.x - HALF_W < lad.hi.x && pos.z + HALF_W > lad.lo.z && pos.z - HALF_W < lad.hi.z) {
    vec3 p = pos;
    if (lad.out.x) p.x = (lad.out.x > 0 ? lad.hi.x : lad.lo.x) + lad.out.x * (HALF_W + 0.002f);
    else p.z = (lad.out.z > 0 ? lad.hi.z : lad.lo.z) + lad.out.z * (HALF_W + 0.002f);
    if (fits(w, bodies, p, height())) {
      pos = p;
      onGround = false;
      holding_ = true;
    }
  }
  bool into = false, away = false;
  if (nearLadder) {
    const vec3 wishDir = right * in.move.x + fwd * in.move.y;
    const float tx = ladMid.x - pos.x, tz = ladMid.z - pos.z, tl = std::sqrt(tx * tx + tz * tz);
    const float wl = std::sqrt(wishDir.x * wishDir.x + wishDir.z * wishDir.z), d = wishDir.x * tx + wishDir.z * tz;
    into = tl > 1e-3f && wl > 0.2f && d > 0.5f * tl * wl;  // (within 60 degrees of it)
    away = wl > 0.2f && d < 0;
  }
  if (!nearLadder) holding_ = false;
  else if (in.grab) holding_ = true;
  if (onGround && (down || away)) holding_ = false;
  climbing = nearLadder && (holding_ || in.up || into || !onGround);
  // crouch (hold, or toggle in settings); cannot stand up under a low ceiling
  bool wantCrouch = false;
  if (climbing) {
  } else if (!flying) {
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
  float speed = flying ? FLY : (crouching || climbing) ? CROUCH : (inLiquid ? SWIM : WALK);
  vec3 wish = (right * in.move.x + fwd * in.move.y) * speed;
  float accel = (onGround || flying || climbing) ? 16.0f : 5.0f;
  float k = std::min(1.0f, accel * dt);
  vel.x += (wish.x - vel.x) * k;
  vel.z += (wish.z - vel.z) * k;
  if (flying) {
    float vy = (in.up ? FLY_V : 0) - (down ? FLY_V : 0);
    vel.y += (vy - vel.y) * std::min(1.0f, 12 * dt);
  } else if (climbing) {
    vel.y = (in.up || into) ? CLIMB_V : down ? -CLIMB_V : 0.0f;
    if (vel.y > 0 && pos.y + vel.y * dt > ladTop) vel.y = std::max(0.0f, (ladTop - pos.y) / dt);
  } else if (inLiquid) {
    vel.y -= 20 * dt;
    vel.y *= 1 - std::min(1.0f, 2 * dt);
    if (in.up) vel.y = std::max(vel.y, 9.0f);
  } else {
    vel.y = std::max(vel.y - GRAVITY * dt, -160.0f);
    if (in.up && onGround) { vel.y = JUMP_V; onGround = false; }
  }

  vec3 d = vel * dt;
  // flying passes through everything: terrain, blocks, liquids and rigid bodies (nothing is pushed); without No
  // clip it bumps into them as walking does
  if (flying && noClip) {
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

  // a leaning ladder: the body keeps to its slope, out from it before going down (each quarter voxel of it lower
  // stands further out), against it again after the move when in front of it (going up, it leans back toward the
  // wall; its steps there stop the body)
  const int la = lad.out.x ? 0 : 2, ca = 2 - la;
  const float ls = (float)(lad.out.x + lad.out.z);
  const bool leaning = climbing && lad.lean > 0;
  const float follow = leaning && std::fabs(d.y) > 1e-6f ? lad.lean * (std::fabs(d.y) + 0.35f) + 0.01f : 0.0f;
  const bool inFront = b.mx[ca] > lad.lo[ca] + 0.05f && b.mn[ca] < lad.hi[ca] - 0.05f;
  if (follow > 0 && d.y < 0) {
    pos[la] += sweep(la, ls * follow, b);
    b = box();
  }

  // vertical
  float dy = sweep(1, d.y, b);
  pos.y += dy;
  if (std::fabs(dy - d.y) > 1e-6f) vel.y = 0;
  b = box();
  onGround = sweep(1, -0.05f, b) > -0.05f + 1e-5f;
  if (leaning && inFront && pos.y < ladTop - 0.01f) {
    AABB low = b;  // (a little below the feet, more than standing() looks: up to the step there, not the one above
    low.mn.y -= 0.06f;  // it, which would leave them standing on the step below and letting go)
    pos[la] += sweep(la, -ls * (follow + 0.5f), low);
    b = box();
  }

  // horizontal, axis by axis, with 1-voxel step-up and body pushing
  for (int axis : {0, 2}) {
    float amt = d[axis];
    if (std::fabs(amt) < 1e-7f) continue;
    float a = sweep(axis, amt, b);
    if (std::fabs(a) < std::fabs(amt) - 1e-5f) {
      bool stepped = false;
      if ((onGround || climbing) && !leaning) {  // (a leaning ladder's steps are no stair: it is climbed)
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
