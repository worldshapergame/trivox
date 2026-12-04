#include "game/effects.h"
#include <algorithm>
#include <cmath>
#include "core/util.h"
#include "world/world.h"
#include "gfx/renderer.h"

namespace {
vec3 randDir(Rng& r) {
  for (int i = 0; i < 16; i++) {
    vec3 v(r.nextf() * 2 - 1, r.nextf() * 2 - 1, r.nextf() * 2 - 1);
    float l = dot(v, v);
    if (l > 0.01f && l <= 1) return v / std::sqrt(l);
  }
  return vec3(0, 1, 0);
}
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
}  // namespace

Effects::P* Effects::add(Kind k) {
  if ((int)p_.size() >= kMax) return nullptr;
  p_.emplace_back();
  P& p = p_.back();
  p.kind = k;
  return &p;
}

void Effects::blast(const BlastFx& fx) {
  if (fx.kind == BlastFx::Fuse) { fuse(fx); return; }
  // its fuse is done
  for (size_t i = 0; i < fuses_.size();)
    if (length(fuses_[i].pos - fx.pos) < fx.reach * 0.5f + 2) fuses_.erase(fuses_.begin() + (long)i);
    else i++;
  Rng r(fx.seed * 7919u + 13u);
  const float R = std::max(4.0f, fx.reach);
  const bool nuc = fx.nuclear;
  // the light where the smoke will be: above the middle (which is still inside what is about to be blown away)
  vec3 L(0, 0, 0);
  if (lightAt) {
    for (float h : {0.25f, 0.5f, 0.8f}) {
      vec3 l = lightAt(fx.pos + vec3(0, R * h, 0));
      if (l.x + l.y + l.z > L.x + L.y + L.z) L = l;
    }
  } else {
    L = vec3(0.5f, 0.5f, 0.5f);
  }
  // fewer of everything when a lot is going on already (a chain of a hundred charges)
  float budget = std::clamp(room() / (nuc ? 1600.0f : 260.0f), 0.0f, 1.0f);
  if (budget <= 0.02f) return;
  float big = std::clamp(std::cbrt(std::max(fx.energy, 1.0f)) / 2.0f, 1.0f, 3.0f);  // bigger charges: a bit more
  auto n = [&](float base) { return (int)std::lround(base * budget * (nuc ? 1.0f : big)); };
  vec3 dust = fx.dust;
  vec3 charred = dust * 0.35f;

  // the fireball: hot puffs thrown out from the middle, rising as they cool from yellow-white to deep red
  int nf = n(nuc ? 90 : 16);
  for (int i = 0; i < nf; i++) {
    P* p = add(Fire);
    if (!p) break;
    vec3 d = randDir(r);
    d.y = std::fabs(d.y) * 0.8f + 0.1f;
    p->pos = fx.pos + d * (R * 0.12f * r.nextf());
    p->vel = d * (R * (nuc ? 0.5f : 1.1f) * (0.4f + 0.6f * r.nextf()));
    p->size = R * (nuc ? 0.18f : 0.28f) * (0.6f + 0.6f * r.nextf());
    p->grow = R * (nuc ? 0.12f : 0.6f);
    p->life = nuc ? 2.5f + 2.5f * r.nextf() : 0.35f + 0.45f * r.nextf();
    p->heat = 1;
    p->cool = 1.0f / p->life;
    p->glow = vec3(3.2f, 1.45f, 0.42f) * (nuc ? 1.6f : 1.0f);
    p->drag = nuc ? 1.2f : 4.0f;
    p->buoy = nuc ? 10.0f : 7.0f;
    p->q.x = r.nextf() * 6.283f;
    p->spin.x = (r.nextf() - 0.5f) * 2.0f;
  }
  // sparks: glowing bits flying far and falling
  int ns = n(nuc ? 160 : 40);
  for (int i = 0; i < ns; i++) {
    P* p = add(Spark);
    if (!p) break;
    vec3 d = randDir(r);
    d.y = d.y * 0.6f + 0.45f;
    p->pos = fx.pos + d * (R * 0.1f);
    p->vel = normalize(d) * (R * (1.2f + 2.4f * r.nextf())) * (nuc ? 0.6f : 1.0f);
    p->size = 0.12f + 0.16f * r.nextf();
    p->life = 0.4f + (nuc ? 2.0f : 0.9f) * r.nextf();
    p->heat = 1;
    p->cool = 1.0f / p->life;
    p->glow = vec3(14.0f, 6.5f, 1.6f);
    p->grav = 22;
    p->drag = 1.3f;
  }
  // debris: little cubes of what was there (some charred), tumbling, bouncing and settling
  int nd = n(nuc ? 220 : 36);
  for (int i = 0; i < nd; i++) {
    P* p = add(Debris);
    if (!p) break;
    vec3 d = randDir(r);
    d.y = std::fabs(d.y) * 0.9f + 0.25f;
    d = normalize(d);
    p->pos = fx.pos + d * (R * 0.25f * r.nextf());
    p->vel = d * (R * (0.7f + 1.8f * r.nextf())) * (nuc ? 0.7f : 1.0f);
    p->size = 0.18f + 0.45f * r.nextf() * r.nextf();
    p->life = 2.5f + 3.5f * r.nextf();
    float v = 0.8f + 0.4f * r.nextf();
    p->alb = (r.nextf() < 0.35f ? charred : dust) * v;
    p->light = L;
    p->grav = 30;
    p->drag = 0.25f;
    p->q = qaxis(randDir(r), r.nextf() * 6.283f);
    p->spin = randDir(r) * (4.0f + 10.0f * r.nextf());
  }
  // smoke: dark, lit from inside at first, rising and spreading
  int nk = n(nuc ? 260 : 26);
  for (int i = 0; i < nk; i++) {
    P* p = add(Smoke);
    if (!p) break;
    vec3 d = randDir(r);
    d.y = std::fabs(d.y) * 0.7f + 0.2f;
    p->pos = fx.pos + d * (R * 0.35f * r.nextf());
    p->vel = d * (R * (0.2f + 0.6f * r.nextf())) + vec3(0, 2, 0);
    p->size = R * 0.18f * (0.6f + 0.8f * r.nextf()) + 1.5f;
    p->grow = 1.2f + R * 0.05f * r.nextf();
    p->life = (nuc ? 16.0f : 6.0f) + (nuc ? 14.0f : 6.0f) * r.nextf();
    // (TNT burns short of oxygen: its smoke is sooty, dark grey; a nuclear blast's is the ground it lifted)
    float g = 0.07f + 0.1f * r.nextf();
    p->alb = nuc ? dust * (0.5f + 0.3f * r.nextf()) : vec3(g, g * 0.97f, g * 0.94f) + dust * 0.15f;
    p->light = L;
    p->heat = 0.9f;
    p->cool = 0.8f;
    p->glow = vec3(4.0f, 1.6f, 0.4f);
    p->alpha = 0.3f + 0.3f * r.nextf();
    p->drag = 1.4f;
    p->buoy = 3.0f + 2.0f * r.nextf();
    p->q.x = r.nextf() * 6.283f;
    p->spin.x = (r.nextf() - 0.5f) * 0.6f;
  }
  // dust thrown out along the ground in a ring
  int nr = n(nuc ? 200 : 22);
  for (int i = 0; i < nr; i++) {
    P* p = add(Dust);
    if (!p) break;
    float a = r.nextf() * 6.283f;
    vec3 d(std::cos(a), 0.0f, std::sin(a));
    p->pos = fx.pos + d * (R * 0.3f * r.nextf()) - vec3(0, R * 0.15f, 0);
    p->vel = d * (R * (1.2f + 1.6f * r.nextf())) * (nuc ? 0.9f : 1.0f) + vec3(0, 1.5f + 3.0f * r.nextf(), 0);
    p->size = 1.2f + R * 0.08f * (0.5f + r.nextf());
    p->grow = 1.5f + R * 0.04f;
    p->life = (nuc ? 10.0f : 3.5f) + 4.0f * r.nextf();
    p->alb = dust * (0.75f + 0.3f * r.nextf());
    p->light = L;
    p->alpha = 0.35f + 0.25f * r.nextf();
    p->drag = 2.2f;
    p->buoy = 0.6f;
    p->q.x = r.nextf() * 6.283f;
    p->spin.x = (r.nextf() - 0.5f) * 0.4f;
  }
  if (nuc) {
    CloudFx c;
    c.base = fx.pos;
    c.reach = R;
    c.life = 14.0f;
    c.top = std::min(R * 2.6f, 230.0f);
    c.dust = dust;
    c.seed = fx.seed;
    c.light = lightAt ? lightAt(fx.pos + vec3(0, c.top * 0.6f, 0)) : L;
    clouds_.push_back(c);
  }
}

void Effects::fuse(const BlastFx& fx) {
  FuseFx f;
  f.pos = fx.pos;
  f.left = fx.fuse;
  f.nuclear = fx.nuclear;
  f.light = lightAt ? lightAt(fx.pos) : vec3(0.5f, 0.5f, 0.5f);
  f.seq = fx.seed;
  fuses_.push_back(f);
}

void Effects::update(float dt) {
  if (dt <= 0) return;
  Rng r(seq_++ * 2654435761u);
  // burning fuses: sparks and a thread of smoke
  for (size_t i = 0; i < fuses_.size();) {
    FuseFx& f = fuses_[i];
    f.left -= dt;
    if (f.left < -1.0f) { fuses_.erase(fuses_.begin() + (long)i); continue; }  // (the blast never came)
    f.acc += dt * 45.0f;
    f.sacc += dt * 7.0f;
    for (; f.acc >= 1; f.acc -= 1) {
      P* p = add(Spark);
      if (!p) break;
      vec3 d = randDir(r);
      d.y = std::fabs(d.y) + 0.6f;
      p->pos = f.pos + vec3(0, 0.55f, 0);
      p->vel = normalize(d) * (3.0f + 6.0f * r.nextf());
      p->size = 0.07f + 0.08f * r.nextf();
      p->life = 0.25f + 0.4f * r.nextf();
      p->heat = 1;
      p->cool = 1.0f / p->life;
      p->glow = f.nuclear ? vec3(5.0f, 9.0f, 3.0f) : vec3(14.0f, 7.0f, 2.0f);
      p->grav = 14;
      p->drag = 1.5f;
    }
    for (; f.sacc >= 1; f.sacc -= 1) {
      P* p = add(Smoke);
      if (!p) break;
      p->pos = f.pos + vec3(r.nextf() - 0.5f, 0.6f, r.nextf() - 0.5f) * 0.6f;
      p->vel = vec3(r.nextf() - 0.5f, 2.0f + r.nextf(), r.nextf() - 0.5f);
      p->size = 0.5f + 0.4f * r.nextf();
      p->grow = 0.8f;
      p->life = 2.0f + 1.5f * r.nextf();
      float g = 0.25f + 0.1f * r.nextf();
      p->alb = vec3(g, g, g);
      p->light = f.light;
      p->alpha = 0.35f;
      p->drag = 1.0f;
      p->buoy = 1.5f;
      p->q.x = r.nextf() * 6.283f;
    }
    i++;
  }
  // mushroom clouds: the column keeps feeding the cap for a while
  for (size_t i = 0; i < clouds_.size();) {
    CloudFx& c = clouds_[i];
    c.age += dt;
    if (c.age > 40.0f) { clouds_.erase(clouds_.begin() + (long)i); continue; }
    if (c.age < c.life) {
      // (fewer as it goes on, but the stem stays fed: a column under the cap)
      c.acc += dt * 50.0f * std::max(0.4f, 1.0f - c.age / c.life);
      for (; c.acc >= 1; c.acc -= 1) {
        P* p = add(Cloud);
        if (!p) { c.acc = 0; break; }
        float a = r.nextf() * 6.283f, rr = c.reach * 0.22f * std::sqrt(r.nextf());
        p->pos = c.base + vec3(std::cos(a) * rr, r.nextf() * 3.0f, std::sin(a) * rr);
        p->vel = vec3(0, c.top * 0.25f, 0);
        p->size = c.reach * 0.1f + 3.0f + 4.0f * r.nextf();
        p->grow = 0.9f + 0.8f * r.nextf();
        p->life = 22.0f + 16.0f * r.nextf();
        float g = 0.08f + 0.08f * r.nextf();
        p->alb = vec3(g * 1.1f, g, g * 0.9f) + c.dust * 0.35f;
        p->light = c.light;
        p->heat = std::max(0.0f, 1.0f - c.age / (c.life * 0.8f));
        p->cool = 0.09f;
        p->glow = vec3(7.0f, 2.6f, 0.6f);
        p->alpha = 0.7f + 0.25f * r.nextf();
        p->cloud = (int)c.seed;
        p->q.x = r.nextf() * 6.283f;
        p->spin.x = (r.nextf() - 0.5f) * 0.3f;
      }
    }
    i++;
  }
  // move them
  // (each world lookup takes two locks the meshers and blast workers also want, and smoke and debris crowd the same
  // few cells: ask the world once a frame per cell)
  const Registry* reg = w_ ? &w_->reg() : nullptr;
  static constexpr int kCache = 2048;
  if (cache_.size() != kCache) cache_.assign(kCache, Slot0{});
  for (auto& e : cache_) e.v = -1;
  auto solid = [&](vec3 q) {
    if (!w_) return false;
    ivec3 c(ifloor(q.x), ifloor(q.y), ifloor(q.z));
    uint32_t h = ((uint32_t)c.x * 73856093u) ^ ((uint32_t)c.y * 19349663u) ^ ((uint32_t)c.z * 83492791u);
    Slot0& e = cache_[h & (kCache - 1)];
    if (e.v >= 0 && e.c == c) return e.v != 0;
    uint32_t s = w_->get(c.x, c.y, c.z);
    bool v = s && (reg->state(s).flags & SF_COLLIDE);
    e.c = c;
    e.v = v ? 1 : 0;
    return v;
  };
  uint32_t tick = seq_;
  size_t k = 0;
  for (size_t i = 0; i < p_.size(); i++) {
    P& p = p_[i];
    p.age += dt;
    if (p.age >= p.life) continue;
    p.heat = std::max(0.0f, p.heat - p.cool * dt);
    p.size += p.grow * dt;
    if (p.kind == Cloud) {
      const CloudFx* c = nullptr;
      for (auto& cc : clouds_)
        if ((int)cc.seed == p.cloud) c = &cc;
      if (c) {
        // up the column, then round and out in the cap (a ring that rolls: up inside, out over the top, down
        // outside), which spreads as it rises
        float capH = c->top * (1.0f - std::exp(-c->age / 3.5f));
        float capR = c->reach * (0.5f + 0.06f * c->age);
        vec3 rel = p.pos - c->base;
        vec3 h(rel.x, 0, rel.z);
        float rh = length(h);
        vec3 out = rh > 1e-3f ? h / rh : vec3(1, 0, 0);
        vec3 want;
        if (rel.y < capH - capR * 0.6f) {
          want = vec3(0, std::max(4.0f, c->top * 0.25f * std::exp(-c->age / 6.0f)), 0) - h * 0.8f;
        } else {
          vec3 ringPt = c->base + out * capR + vec3(0, capH, 0);
          vec3 u = p.pos - ringPt;
          vec3 axis(-out.z, 0, out.x);  // along the ring
          vec3 roll = cross(axis, u);   // round the ring's tube
          float lu = length(u), tube = capR * 0.55f;
          want = (lu > 1e-3f ? roll / lu : vec3(0, 1, 0)) * (6.0f + capR * 0.15f) - (lu > 1e-3f ? u / lu : vec3(0, 0, 0)) * (lu - tube) * 0.4f;
          want = want + out * 2.0f;
        }
        float kk = 1.0f - std::exp(-dt * 1.2f);
        p.vel = p.vel + (want - p.vel) * kk;
      }
      p.pos += p.vel * dt;
    } else {
      p.vel.y += (p.buoy - p.grav) * dt;
      p.vel = p.vel * std::exp(-p.drag * dt);
      if (p.kind == Debris) {
        if (!p.rest) {
          vec3 np = p.pos + p.vel * dt;
          if (solid(np)) {
            // which way it hit: try each axis on its own
            vec3 q = p.pos;
            for (int a = 0; a < 3; a++) {
              vec3 t = q;
              t[a] = np[a];
              if (solid(t)) {
                p.vel[a] *= -0.3f;
                for (int b = 0; b < 3; b++)
                  if (b != a) p.vel[b] *= 0.55f;
                p.spin = p.spin * 0.5f;
              } else {
                q = t;
              }
            }
            np = q;
            if (length(p.vel) < 1.5f) { p.rest = true; p.vel = vec3(0, 0, 0); }
          }
          p.pos = np;
          float sl = length(p.spin);
          if (sl > 1e-3f) p.q = qnorm(qmul(qaxis(p.spin / sl, sl * dt), p.q));
        } else if (((i + tick) & 7) == 0 && !solid(p.pos - vec3(0, 0.3f, 0))) {
          p.rest = false;  // (what it lay on is gone; looked at now and then)
        }
      } else {
        p.pos += p.vel * dt;
        p.q.x += p.spin.x * dt;
        if (p.kind == Spark && solid(p.pos)) continue;  // (out against the ground)
        if ((p.kind == Smoke || p.kind == Dust) && (p.vel.y < 1.0f || ((i + tick) & 3) == 0) &&
            solid(p.pos - vec3(0, p.size * (p.kind == Dust ? 0.25f : 0.35f), 0))) {
          // smoke and dust roll over the ground instead of sinking into it
          p.pos.y += std::max(0.0f, -p.vel.y) * dt + 0.6f * dt * p.size;
          p.vel.y = std::max(p.vel.y, 0.5f);
        }
      }
    }
    if (k != i) p_[k] = p;
    k++;
  }
  p_.resize(k);
}

void Effects::lights(std::vector<Light>& out) const {
  for (const FuseFx& f : fuses_) {
    float fl = 0.75f + 0.25f * std::sin(f.left * 37.0f) * std::sin(f.left * 23.0f + 1.0f);
    out.push_back({f.pos + vec3(0, 0.7f, 0), (f.nuclear ? vec3(0.8f, 1.6f, 0.5f) : vec3(2.2f, 1.1f, 0.3f)) * fl, 10.0f});
  }
  for (const CloudFx& c : clouds_) {
    float k = std::exp(-c.age / 3.0f);
    if (k < 0.02f) continue;
    float capH = c.top * (1.0f - std::exp(-c.age / 3.5f));
    out.push_back({c.base + vec3(0, capH * 0.8f, 0), vec3(60.0f, 24.0f, 6.0f) * (k * c.reach / 20.0f), c.reach * 3.0f});
  }
}

void Effects::draw(Renderer& ren, const Camera& cam, const SkyState& sky) {
  if (p_.empty()) return;
  std::vector<Renderer::ParticleInst> cubes, blend, add;
  std::vector<std::pair<float, uint32_t>> order;
  for (size_t i = 0; i < p_.size(); i++) {
    const P& p = p_[i];
    Renderer::ParticleInst q;
    q.pos = p.pos - cam.pos;
    float t = p.age / p.life;
    switch (p.kind) {
      case Debris: {
        float s = t > 0.85f ? (1.0f - t) / 0.15f : 1.0f;
        q.size = p.size * s;
        q.col = vec4(p.alb.x * p.light.x, p.alb.y * p.light.y, p.alb.z * p.light.z, 1.0f);
        q.q = p.q;
        cubes.push_back(q);
        continue;
      }
      case Spark: {
        q.size = p.size;
        float h = p.heat;
        vec3 c = vec3(p.glow.x * h, p.glow.y * h * h, p.glow.z * h * h * h);
        q.col = vec4(c.x, c.y, c.z, 1.0f);
        q.q = vec4(0, 0.6f, 0, 1.0f);  // (a small hard dot)
        add.push_back(q);
        continue;
      }
      case Fire: {
        q.size = p.size * 0.5f;
        // yellow-white while hot, then orange, then a dull red as it cools into smoke
        float h = p.heat;
        vec3 c(p.glow.x * (0.35f + 0.65f * h), p.glow.y * h * (0.4f + 0.6f * h), p.glow.z * h * h * h);
        float a = std::min(1.0f, p.age * 20.0f) * std::min(1.0f, (1.0f - t) * 3.0f);
        a *= std::clamp((length(q.pos) - q.size * 0.6f) / (q.size * 1.2f + 1.0f), 0.0f, 1.0f);
        q.col = vec4(c.x, c.y, c.z, a * 0.8f);
        q.q = vec4(p.q.x, 0.15f, (float)(i & 255), 1.0f);
        add.push_back(q);
        continue;
      }
      default: {
        q.size = p.size * 0.5f;
        float h = p.heat * p.heat;
        vec3 c(p.alb.x * p.light.x + p.glow.x * h, p.alb.y * p.light.y + p.glow.y * h, p.alb.z * p.light.z + p.glow.z * h);
        float a = p.alpha * std::min(1.0f, p.age * 4.0f) * std::min(1.0f, (1.0f - t) * 2.0f);
        // up close a puff thins out (no flat wall of smoke across the view)
        float dc = length(q.pos);
        a *= std::clamp((dc - q.size * 0.6f) / (q.size * 1.2f + 1.0f), 0.0f, 1.0f);
        if (a < 0.003f) continue;
        q.col = vec4(c.x, c.y, c.z, a);
        q.q = vec4(p.q.x, 0.0f, (float)(i & 255), p.kind == Dust ? 0.55f : 1.0f);
        order.push_back({dot(q.pos, q.pos), (uint32_t)blend.size()});
        blend.push_back(q);
      }
    }
  }
  // smoke and dust far to near
  std::sort(order.begin(), order.end(), [](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) { return a.first > b.first; });
  std::vector<Renderer::ParticleInst> sorted;
  sorted.reserve(blend.size());
  for (auto& o : order) sorted.push_back(blend[o.second]);
  ren.drawParticles(cam, sky, cubes, sorted, add);
}
