#include "game/blast.h"
#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <climits>
#include <thread>
#include <chrono>
#include "core/jobs.h"
#include "core/util.h"
#include "world/world.h"

namespace {
uint64_t key(ivec3 p) {
  return ((uint64_t)(uint32_t)(p.x & 0x1FFFFF) << 43) | ((uint64_t)(uint32_t)(p.z & 0x1FFFFF) << 22) |
         (uint64_t)(uint32_t)(p.y & 0x3FFFFF);
}
vec3 mid(ivec3 p) { return p.f() + vec3(0.5f, 0.5f, 0.5f); }

// The chunks a blast reaches, each copied once on first use (a uniform chunk as its one value), so the rays read
// plain memory instead of locking a chunk at every step.
struct Grid {
  const World& w;
  struct C {
    bool ok = false;
    uint32_t uni = 0;
    std::vector<uint32_t> cells;
  };
  std::unordered_map<ivec3, C, IVec3Hash> m;
  ivec3 lastC{INT_MIN, INT_MIN, INT_MIN};
  const C* last = nullptr;
  explicit Grid(const World& world) : w(world) {}
  bool get(ivec3 p, uint32_t& s) {
    ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
    if (c != lastC) {
      auto it = m.find(c);
      if (it == m.end()) {
        C e;
        auto ch = w.chunk(c);
        if (ch && ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready) {
          std::lock_guard<std::mutex> l(ch->mu);
          e.ok = true;
          if (ch->blocks.uniform()) e.uni = ch->blocks.uniformValue();
          else {
            e.cells.resize(CS3);
            ch->blocks.decode(e.cells.data());
          }
        }
        it = m.emplace(c, std::move(e)).first;
      }
      lastC = c;
      last = &it->second;
    }
    if (!last->ok) return false;
    s = last->cells.empty() ? last->uni : last->cells[(size_t)cidx(p.x & (CS - 1), p.y & (CS - 1), p.z & (CS - 1))];
    return true;
  }
};

// a solid cell scorched by a blast: char mixed into its first layer, `a` (0..1) of it
uint32_t charred(const Registry& reg, uint32_t s, float a) {
  if (reg.texChar < 0 || !s) return s;
  const BlockState& b = reg.state(s);
  if (!b.n || b.physics != Physics::None || (b.flags & (SF_LIQUID | SF_EMISSIVE | SF_TRANSLUCENT))) return s;
  Layer L[MAX_LAYERS];
  for (int i = 0; i < b.n; i++) L[i] = b.l[i];
  Layer& l = L[0];
  if (l.texA == (uint16_t)reg.texChar) return s;
  uint8_t ratio = (uint8_t)std::clamp((int)(40 + a * 190), 0, 235);
  if (l.texB == (uint16_t)reg.texChar && l.mix == MIX_NOISE) {
    if (l.p[1] >= ratio) return s;
    l.p[1] = ratio;
  } else {
    // (what was mixed in before, a grass top say, burns away; the char is its own colour)
    l.texB = (uint16_t)reg.texChar;
    l.paintB = 0;
    l.mix = MIX_NOISE;
    l.p[0] = 32;  // blotches about half a voxel across
    l.p[1] = ratio;
    l.p[2] = 110;
    l.p[3] = 0;
  }
  return const_cast<Registry&>(reg).withFixed(const_cast<Registry&>(reg).internLayers(L, b.n), b.fixed);
}
}  // namespace

float Blasts::reachFor(float energy, bool nuclear) {
  // a crater's size grows with the cube root of the energy: one voxel of TNT (about 60 kg) reaches 8 voxels through
  // the air (2.7 m) and digs about half that into dirt
  float r = 8.0f * std::cbrt(std::max(energy, 0.0f));
  return std::min(r, nuclear ? 90.0f : 56.0f);
}

Blasts::~Blasts() { clear(); }

void Blasts::init(World* w) {
  clear();
  w_ = w;
}

void Blasts::clear() {
  while (jobs_.load() > 0 || fills_.load() > 0) {
    g_jobs.runInline(0.005);
    g_jobs.runMainQueue(0.001);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  alive_ = std::make_shared<int>(1);
  lit_.clear();
  filling_.clear();
  fuses_.clear();
  due_.clear();
  ready_.clear();
}

void Blasts::ignite(ivec3 cell, float fuse) {
  if (!w_ || !enabled || lit_.count(cell) || filling_.count(cell)) return;
  uint32_t s0 = w_->get(cell);
  if (!s0 || w_->reg().explosiveOf(s0) <= 0) return;
  filling_.insert(cell);
  fills_++;
  World* w = w_;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, w, cell, fuse, alive]() {
        // the lump: every explosive voxel joined to this one, face to face
        const Registry& reg = w->reg();
        Grid g(*w);
        auto cells = std::make_shared<std::vector<ivec3>>();
        std::unordered_set<uint64_t> seen;
        double E = 0;
        vec3 C(0, 0, 0);
        bool nuclear = false;
        cells->push_back(cell);
        seen.insert(key(cell));
        for (size_t i = 0; i < cells->size(); i++) {
          ivec3 p = (*cells)[i];
          uint32_t s;
          if (!g.get(p, s)) continue;
          float e = reg.explosiveOf(s);
          E += e;
          C = C + mid(p) * e;
          nuclear |= reg.propTex(reg.state(s), 0).blastFire;
          if (cells->size() >= 250000) continue;
          for (auto& d : DIRS) {
            ivec3 q = p + d;
            uint32_t qs;
            if (seen.count(key(q)) || !g.get(q, qs) || !qs || reg.explosiveOf(qs) <= 0) continue;
            seen.insert(key(q));
            cells->push_back(q);
          }
        }
        if (E > 0) C = C * (float)(1.0 / E);
        float energy = (float)E;
        g_jobs.postMain([this, cell, fuse, cells, energy, C, nuclear, alive]() {
          fills_--;
          if (alive.expired()) return;
          filling_.erase(cell);
          if (energy <= 0) return;
          for (ivec3 c : *cells)
            if (lit_.count(c)) return;  // lit another way meanwhile
          for (ivec3 c : *cells) lit_.insert(c);
          Fuse f;
          f.cells = std::move(*cells);
          f.centre = C;
          f.energy = energy;
          f.nuclear = nuclear;
          float fz = fuse >= 0 ? fuse : (nuclear ? 4.0f : 2.5f);
          f.t = now_ + fz;
          BlastFx fx;
          fx.kind = BlastFx::Fuse;
          fx.pos = mid(cell);
          fx.fuse = fz;
          fx.energy = energy;
          fx.nuclear = nuclear;
          fx.reach = reachFor(energy, nuclear);
          fx.seed = seq_;
          if (onFx) onFx(fx);
          logInfo("[blast] fuse lit: %d voxels, energy %.1f%s, %.1f s", (int)f.cells.size(), energy, nuclear ? " (nuclear)" : "", fz);
          fuses_.push_back(std::move(f));
        });
      },
      25);
}

void Blasts::detonate(Fuse& f) {
  {
    // (broken or carried off while its fuse burned: nothing goes off)
    bool any = false;
    for (ivec3 c : f.cells) {
      uint32_t s = w_->get(c);
      if (s && w_->reg().explosiveOf(s) > 0) { any = true; break; }
    }
    if (!any) {
      for (ivec3 c : f.cells) lit_.erase(c);
      return;
    }
  }
  uint32_t seed = (seq_++ * 2654435761u) ^ (uint32_t)(ifloor(f.centre.x) * 73856093) ^ (uint32_t)(ifloor(f.centre.z) * 19349663);
  BlastFx fx;
  fx.kind = BlastFx::Blast;
  fx.pos = f.centre;
  fx.energy = f.energy;
  fx.nuclear = f.nuclear;
  fx.reach = reachFor(f.energy, f.nuclear);
  fx.seed = seed;
  {
    // the colour of what is around it, for its dust and debris (worked out properly later, on the worker)
    const Registry& reg = w_->reg();
    vec3 sum(0, 0, 0);
    int n = 0;
    ivec3 c(ifloor(f.centre.x), ifloor(f.centre.y), ifloor(f.centre.z));
    for (int dy = -3; dy <= 1; dy++)
      for (int dz = -2; dz <= 2; dz += 2)
        for (int dx = -2; dx <= 2; dx += 2) {
          uint32_t s = w_->get(c + ivec3(dx, dy, dz));
          if (!s || reg.explosiveOf(s) > 0) continue;
          sum = sum + reg.state(s).albedo;
          n++;
        }
    if (n) fx.dust = sum * (1.0f / (float)n);
  }
  if (onFx) onFx(fx);
  auto res = std::make_shared<BlastResult>();
  res->lump = f.cells;
  jobs_++;
  World* w = w_;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, w, res, seed, alive]() {
        double t0 = nowSeconds();
        compute(*w, res->lump, seed, *res);
        logInfo("[blast] energy %.1f%s reach %.1f: %d destroyed, %d thrown, %d charred, %d burning, %d fragments, %d chained, "
                "%d edits (%.1f ms)", res->energy, res->nuclear ? " nuclear" : "", res->reach, res->destroyed, res->thrown, res->charred,
                res->burning, (int)res->fragments.size(), (int)res->chain.size(), (int)res->edits.size(), (nowSeconds() - t0) * 1000.0);
        g_jobs.postMain([this, res, alive]() {
          jobs_--;
          if (alive.expired()) return;
          ready_.push_back(res);
        });
      },
      30);
}

void Blasts::update(double now) {
  now_ = now;
  for (size_t i = 0; i < fuses_.size();) {
    if (fuses_[i].t <= now) {
      due_.push_back(std::move(fuses_[i]));
      fuses_.erase(fuses_.begin() + (long)i);
    } else {
      i++;
    }
  }
  // charges going off together close by are one bigger blast
  if (due_.size() > 1) {
    for (size_t i = 0; i < due_.size(); i++)
      for (size_t j = i + 1; j < due_.size();) {
        Fuse& a = due_[i];
        Fuse& b = due_[j];
        float near = (reachFor(a.energy, a.nuclear) + reachFor(b.energy, b.nuclear)) * 0.5f;
        if (length(a.centre - b.centre) > near) { j++; continue; }
        float e = a.energy + b.energy;
        a.centre = (a.centre * a.energy + b.centre * b.energy) * (1.0f / e);
        a.energy = e;
        a.nuclear = a.nuclear || b.nuclear;
        a.cells.insert(a.cells.end(), b.cells.begin(), b.cells.end());
        due_.erase(due_.begin() + (long)j);
      }
  }
  while (!due_.empty() && jobs_.load() < maxJobs) {
    Fuse f = std::move(due_.front());
    due_.erase(due_.begin());
    detonate(f);
  }
  // finished blasts go into the world a slice at a time
  // (slices of editsPerFrame, as many as fit in msPerFrame: at least one a frame, so it always gets there)
  const double t0 = nowSeconds();
  int slices = 0;
  while (!ready_.empty() && (slices == 0 || (nowSeconds() - t0) * 1000.0 < msPerFrame)) {
    slices++;
    BlastResult& r = *ready_.front();
    size_t n = std::min(r.edits.size() - r.next, (size_t)std::max(1, editsPerFrame));
    if (n > 0) {
      std::vector<std::pair<ivec3, uint32_t>> e(r.edits.begin() + (long)r.next, r.edits.begin() + (long)(r.next + n));
      std::vector<uint32_t> x(r.expect.begin() + (long)r.next, r.expect.begin() + (long)(r.next + n));
      std::vector<uint8_t> applied;
      w_->setBulk(e, &x, &applied);
      std::vector<std::pair<ivec3, uint32_t>> done;
      std::vector<uint32_t> old;
      done.reserve(n);
      old.reserve(n);
      for (size_t i = 0; i < n; i++)
        if (applied[i]) {
          done.push_back(e[i]);
          old.push_back(x[i]);
        }
      r.next += n;
      if (onEdits && !done.empty()) onEdits(done, old);
    }
    if (r.next >= r.edits.size()) {
      std::shared_ptr<BlastResult> res = ready_.front();
      ready_.erase(ready_.begin());
      for (ivec3 c : res->lump) lit_.erase(c);
      // what it reached goes off next, each a moment later
      Rng rng(res->seed + 99u);
      for (ivec3 c : res->chain) ignite(c, 0.1f + 0.25f * rng.nextf());
      if (onDone && res->energy > 0) onDone(*res);
    }
  }
}

void Blasts::compute(const World& w, const std::vector<ivec3>& lump, uint32_t seed, BlastResult& out) {
  const Registry& reg = const_cast<World&>(w).reg();
  Grid g(w);
  Rng rng((uint64_t)seed * 0x9E3779B9ull + 1);
  std::unordered_map<uint64_t, std::pair<ivec3, uint32_t>> fin;  // what each changed cell becomes
  auto setCell = [&](ivec3 p, uint32_t s) { fin[key(p)] = {p, s}; };
  auto finalAt = [&](ivec3 p, uint32_t& s) -> bool {
    auto it = fin.find(key(p));
    if (it != fin.end()) { s = it->second.second; return true; }
    return g.get(p, s);
  };
  // the lump as it is now (some of it may have been broken or blown away meanwhile)
  std::unordered_set<uint64_t> own;
  double E = 0;
  vec3 C(0, 0, 0);
  bool nuclear = false;
  for (ivec3 c : lump) {
    uint32_t s;
    if (!g.get(c, s) || !s) continue;
    float e = reg.explosiveOf(s);
    if (e <= 0 || !own.insert(key(c)).second) continue;
    E += e;
    C = C + mid(c) * e;
    nuclear |= reg.propTex(reg.state(s), 0).blastFire;
    setCell(c, 0);
  }
  if (E <= 0) return;
  C = C * (float)(1.0 / E);
  const float R = reachFor((float)E, nuclear);
  out.centre = C;
  out.reach = R;
  out.energy = (float)E;
  out.nuclear = nuclear;
  out.seed = seed;

  // ---- rays: what each solid cell felt (the most any ray brought into it)
  struct Hit {
    ivec3 p{0, 0, 0};
    uint32_t s = 0;
    float e = 0;
  };
  std::unordered_map<uint64_t, Hit> hits;
  hits.reserve(1 << 14);
  std::unordered_map<uint32_t, float> resistOf;
  auto resist = [&](uint32_t s) -> float {
    auto it = resistOf.find(s);
    if (it != resistOf.end()) return it->second;
    float r = reg.blastResist(s);
    resistOf.emplace(s, r);
    return r;
  };
  auto ray = [&](vec3 d) {
    ivec3 cell(ifloor(C.x), ifloor(C.y), ifloor(C.z));
    ivec3 step(d.x > 0 ? 1 : -1, d.y > 0 ? 1 : -1, d.z > 0 ? 1 : -1);
    float tMax[3], tDelta[3];
    for (int a = 0; a < 3; a++) {
      float da = d[a];
      if (std::fabs(da) < 1e-9f) { tMax[a] = tDelta[a] = 1e30f; continue; }
      float nb = da > 0 ? (float)(cell[a] + 1) : (float)cell[a];
      tMax[a] = (nb - C[a]) / da;
      tDelta[a] = std::fabs(1.0f / da);
    }
    float t = 0, lost = 0, lastR = 0;
    uint32_t lastS = UINT32_MAX;
    for (int it = 0; it < 1024; it++) {
      float e = R - t - lost;
      if (e <= 0) break;
      uint32_t s;
      if (!g.get(cell, s)) break;  // (the edge of the loaded world)
      if (s && !(reg.explosiveOf(s) > 0 && own.count(key(cell)))) {
        float r = s == lastS ? lastR : resist(s);
        lastS = s;
        lastR = r;
        Hit& h = hits[key(cell)];
        if (h.e < e) h = Hit{cell, s, e};
        if (e <= r) break;  // it stops in this cell
        lost += r;
      }
      int a = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
      t = tMax[a];
      tMax[a] += tDelta[a];
      cell[a] += step[a];
    }
  };
  // one ray through every point on the surface of a cube about as big as the reach: the rays are about a voxel
  // apart where they end
  const int N = std::clamp((int)std::ceil(R), 4, 64);
  for (int x = -N; x <= N; x++)
    for (int y = -N; y <= N; y++) {
      bool edge = x == -N || x == N || y == -N || y == N;
      for (int z = -N; z <= N; z += edge ? 1 : 2 * N) ray(normalize(vec3((float)x, (float)y, (float)z)));
    }

  // ---- what happens to each
  std::vector<Hit> skin, loose;  // skin: solid cells where rays stopped (scorched, maybe broken off)
  std::unordered_set<ivec3, IVec3Hash> chain;
  vec3 dust(0, 0, 0);
  int dustN = 0;
  for (auto& kv : hits) {
    const Hit& h = kv.second;
    const BlockState& b = reg.state(h.s);
    if (reg.explosiveOf(h.s) > 0) { chain.insert(h.p); continue; }  // it goes off too
    Physics ph = b.motion();  // (static sand and water stay put: broken, if anything)
    if (ph == Physics::Powder || ph == Physics::Liquid || ph == Physics::Gas || ph == Physics::Fire) {
      loose.push_back(h);
      continue;
    }
    if (h.e > resist(h.s)) {
      setCell(h.p, 0);
      out.destroyed++;
      if (dustN < 4096) { dust = dust + b.albedo; dustN++; }
    } else {
      skin.push_back(h);
    }
  }
  out.chain.assign(chain.begin(), chain.end());
  if (dustN) out.dust = dust * (1.0f / (float)dustN);

  // ---- fragments: pieces of the crater's skin, grown from random seeds into irregular lumps, thrown outward
  std::unordered_set<uint64_t> taken;
  for (size_t i = skin.size(); i > 1; i--) std::swap(skin[i - 1], skin[rng.nextu() % i]);
  const int maxFrags = nuclear ? 48 : 28;
  const int want = std::min<int>(maxFrags, (int)skin.size() / 8);
  const int maxSize = std::clamp((int)(R / 3.0f), 3, 40);
  for (size_t si = 0; si < skin.size() && (int)out.fragments.size() < want; si++) {
    const Hit& sd = skin[si];
    float d = length(mid(sd.p) - C);
    if (d > R * 0.85f || taken.count(key(sd.p)) || !reg.state(sd.s).bonds) continue;
    BlastFragment fr;
    int size = 1 + (int)(rng.nextf() * rng.nextf() * (float)maxSize);  // mostly small, a few big
    std::vector<ivec3> q{sd.p};
    taken.insert(key(sd.p));
    for (size_t qi = 0; qi < q.size() && (int)fr.cells.size() < size; qi++) {
      uint32_t s;
      if (!finalAt(q[qi], s) || !s) continue;
      fr.cells.push_back({q[qi], s});
      int start = (int)(rng.nextu() % 6u);
      for (int k = 0; k < 6; k++) {
        ivec3 n = q[qi] + DIRS[(start + k) % 6];
        uint32_t ns;
        if (taken.count(key(n)) || !finalAt(n, ns) || !ns) continue;
        const BlockState& nb = reg.state(ns);
        if (!nb.bonds || nb.motion() != Physics::None || reg.explosiveOf(ns) > 0) continue;
        if (length(mid(n) - C) > d + 2.5f || rng.nextf() < 0.3f) continue;  // only the skin, raggedly
        taken.insert(key(n));
        q.push_back(n);
      }
    }
    if (fr.cells.empty()) continue;
    vec3 fc(0, 0, 0);
    for (auto& c : fr.cells) {
      fc = fc + mid(c.first);
      setCell(c.first, 0);
    }
    fc = fc * (1.0f / (float)fr.cells.size());
    vec3 dir = fc - C;
    dir = length(dir) > 1e-3f ? normalize(dir) : vec3(0, 1, 0);
    dir.y = dir.y * 0.7f + 0.45f;
    dir = normalize(dir + vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) * 0.35f);
    float k = std::clamp(1.0f - d / R, 0.0f, 1.0f);
    float speed = (10.0f + 34.0f * k) * (nuclear ? 1.6f : 1.0f) * (1.25f - 0.25f * std::min(1.0f, (float)fr.cells.size() / 12.0f));
    fr.vel = dir * speed;
    vec3 ax = normalize(vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) + vec3(1e-3f, 0, 0));
    fr.spin = ax * (2.0f + 6.0f * rng.nextf());
    out.fragments.push_back(std::move(fr));
  }

  // ---- scorch the skin (and set it on fire: a nuclear blast whatever burns, and the ground here and there)
  uint32_t fire = reg.texFire >= 0 ? const_cast<Registry&>(reg).simple(reg.modelFull, reg.texFire) : 0;
  for (const Hit& h : skin) {
    if (taken.count(key(h.p))) continue;
    float k = std::clamp(1.0f - length(mid(h.p) - C) / R, 0.0f, 1.0f);
    const BlockState& b = reg.state(h.s);
    if (fire && reg.propTex(b, 0).flammability > 0 && rng.nextf() < (nuclear ? 0.75f : (k > 0.45f ? 0.3f : 0.0f))) {
      setCell(h.p, fire);
      out.burning++;
      continue;
    }
    float a = std::min(1.0f, k * (nuclear ? 1.8f : 1.4f) + 0.1f);
    if (a >= 0.15f) {
      uint32_t ns = charred(reg, h.s, a);
      if (ns != h.s) {
        setCell(h.p, ns);
        out.charred++;
      }
    }
    if (nuclear && fire && k > 0.15f && rng.nextf() < 0.2f) {
      ivec3 up = h.p + ivec3(0, 1, 0);
      uint32_t us;
      if (finalAt(up, us) && !us) {
        setCell(up, fire);
        out.burning++;
      }
    }
  }

  // ---- sand, water and gas are thrown, not broken: outward and up, as far as their weight allows, to the last free
  // cell along the way (the simulation lets them fall and flow from there). The outer ones go first, clearing the way.
  std::sort(loose.begin(), loose.end(), [](const Hit& a, const Hit& b) { return a.e < b.e; });
  for (const Hit& h : loose) {
    const BlockState& b = reg.state(h.s);
    if (b.physics == Physics::Gas || b.physics == Physics::Fire) {  // blown away, blown out
      setCell(h.p, 0);
      continue;
    }
    if (out.thrown >= 40000 || h.e <= resist(h.s) * 0.3f) continue;
    uint32_t cur;
    if (!finalAt(h.p, cur) || cur != h.s) continue;
    float D = std::clamp(h.e * 1.6f / std::max(0.4f, reg.propTex(b, 0).density), 1.5f, 28.0f);
    vec3 from = mid(h.p), dir = from - C;
    dir = length(dir) > 1e-3f ? normalize(dir) : vec3(0, 1, 0);
    dir.y = dir.y * 0.5f + 0.5f;
    dir = normalize(dir);
    ivec3 to = h.p;
    for (float t = 1.0f; t <= D; t += 0.7f) {
      vec3 q = from + dir * t;
      ivec3 c(ifloor(q.x), ifloor(q.y), ifloor(q.z));
      if (c == to) continue;
      uint32_t cs;
      if (!finalAt(c, cs) || (cs && reg.state(cs).physics != Physics::Gas) || taken.count(key(c))) break;
      to = c;
    }
    if (to == h.p) continue;
    setCell(h.p, 0);
    setCell(to, h.s);
    out.thrown++;
  }

  // ---- what is left next to what went (it may hang on nothing now; sand may fall, water flow in), and what moved
  std::unordered_set<uint64_t> near;
  for (auto& kv : fin) {
    ivec3 p = kv.second.first;
    uint32_t ns = kv.second.second;
    if (ns) {
      if (reg.state(ns).motion() != Physics::None && near.insert(kv.first).second) out.wake.push_back(p);
      continue;
    }
    for (auto& d : DIRS) {
      ivec3 n = p + d;
      uint64_t k = key(n);
      if (fin.count(k)) continue;
      uint32_t s;
      if (!g.get(n, s) || !s || !near.insert(k).second) continue;
      const BlockState& b = reg.state(s);
      if (b.motion() != Physics::None) out.wake.push_back(n);
      else if (b.bonds || b.colTop > 0) out.around.push_back(n);
    }
    if (out.around.size() + out.wake.size() > 300000) break;
  }

  // ---- the edits, nearest first (the crater opens outward as they go in)
  std::vector<std::pair<float, size_t>> order;
  std::vector<std::pair<ivec3, uint32_t>> edits;
  std::vector<uint32_t> expect;
  edits.reserve(fin.size());
  expect.reserve(fin.size());
  for (auto& kv : fin) {
    uint32_t os;
    if (!g.get(kv.second.first, os) || os == kv.second.second) continue;
    edits.push_back(kv.second);
    expect.push_back(os);
  }
  order.reserve(edits.size());
  for (size_t i = 0; i < edits.size(); i++) {
    vec3 d = mid(edits[i].first) - C;
    order.push_back({d.x * d.x + d.y * d.y + d.z * d.z, i});
  }
  std::sort(order.begin(), order.end());
  out.edits.reserve(edits.size());
  out.expect.reserve(edits.size());
  ivec3 lo(INT_MAX, INT_MAX, INT_MAX), hi(INT_MIN, INT_MIN, INT_MIN);
  for (auto& o : order) {
    out.edits.push_back(edits[o.second]);
    out.expect.push_back(expect[o.second]);
    for (int a = 0; a < 3; a++) {
      lo[a] = std::min(lo[a], edits[o.second].first[a]);
      hi[a] = std::max(hi[a], edits[o.second].first[a]);
    }
  }
  if (!out.edits.empty()) {
    out.lo = lo;
    out.hi = hi;
  }
}
