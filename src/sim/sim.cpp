#include "sim/sim.h"
#include <algorithm>
#include <unordered_map>
#include <thread>
#include <chrono>
#include <climits>
#include "core/jobs.h"
#include "core/util.h"
#include "phys/bodies.h"
#include "world/world.h"

namespace {
// One tick's view of the world: reads go through an overlay of this tick's own edits.
struct TickWorld {
  const World* w;
  const Registry* reg;
  const std::vector<Sim::BodyRef>* bodies;
  std::unordered_map<ivec3, World::ChunkPtr, IVec3Hash> chunks;
  std::unordered_map<ivec3, uint32_t, IVec3Hash> overlay, original;
  std::unordered_set<ivec3, IVec3Hash> moved;  // destination cells written this tick (do not move twice)

  bool read(ivec3 p, uint32_t& s) {
    auto o = overlay.find(p);
    if (o != overlay.end()) { s = o->second; return true; }
    ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
    auto it = chunks.find(c);
    if (it == chunks.end()) {
      auto ch = w->chunk(c);
      if (ch && ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) ch = nullptr;
      it = chunks.emplace(c, ch).first;
    }
    if (!it->second) return false;
    std::lock_guard<std::mutex> l(it->second->mu);
    s = it->second->get(p.x & (CS - 1), p.y & (CS - 1), p.z & (CS - 1));
    return true;
  }
  void write(ivec3 p, uint32_t s) {
    if (!original.count(p)) {
      uint32_t old = 0;
      read(p, old);
      original[p] = old;
    }
    overlay[p] = s;
  }
  bool bodyAt(ivec3 p) const {
    for (auto& b : *bodies) {
      const BodyShape& S = *b.shape;
      int lx = p.x - (int)std::lround(b.pos.x), lz = p.z - (int)std::lround(b.pos.z);
      if (lx < 0 || lz < 0 || lx >= S.size.x || lz >= S.size.z) continue;
      float ly = (float)p.y - b.pos.y;
      if (ly <= -1 || ly >= S.size.y) continue;
      int y0 = ifloor(ly), y1 = ifloor(ly + 0.999f);
      if (S.at(lx, y0, lz) || S.at(lx, y1, lz)) return true;
    }
    return false;
  }
  Physics phys(uint32_t s) const { return s ? reg->state(s).motion() : Physics::None; }  // (static: as stone)
  int tex(uint32_t s) const { return s ? reg->state(s).ptex[0] : -1; }  // the texture it behaves as
  float density(uint32_t s) const { return s ? reg->propTex(reg->state(s), 0).density : 0; }
  // can a particle of state `s` move into cell q (swapping with its content)?
  bool canEnter(uint32_t s, ivec3 q, uint32_t& qs) {
    if (!read(q, qs)) return false;
    if (moved.count(q)) return false;
    if (qs == 0) return !bodyAt(q);
    Physics qp = phys(qs);
    Physics sp = phys(s);
    if (qp == Physics::Gas) return sp != Physics::Gas || density(s) > density(qs);
    if (qp == Physics::Liquid && (sp == Physics::Powder || sp == Physics::Liquid)) return density(s) > density(qs) + 0.01f;
    return false;
  }
  void swap(ivec3 a, uint32_t sa, ivec3 b, uint32_t sb) {
    write(a, sb);
    write(b, sa);
    moved.insert(b);
  }
};
}  // namespace

void Sim::init(World* w) {
  shutdown();
  w_ = w;
  reg_ = &w->reg();
  still_.store(0);
  held_.clear();
}

void Sim::shutdown() {
  while (running_.load()) {
    g_jobs.runInline(0.005);  // (no worker threads: the step is still queued)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  alive_ = std::make_shared<int>(1);
  active_.clear();
  pending_ = false;
  activeCount_ = 0;
}

void Sim::wake(ivec3 p) {
  active_.insert(p);
  for (auto& d : DIRS) active_.insert(p + d);
}

void Sim::update(float dt, std::vector<BodyRef> bodies) {
  activeCount_ = (int)active_.size();
  if (!w_ || !enabled) return;
  acc_ = std::min(acc_ + dt, 0.5f);
  if (pending_ || active_.empty() || acc_ < 1.0f / tickRate) return;
  acc_ -= 1.0f / tickRate;
  // take up to `budget` cells (lowest first, so piles and columns move together)
  std::vector<ivec3> cells;
  cells.reserve(std::min<size_t>(active_.size(), (size_t)budget));
  if ((int)active_.size() <= budget) {
    for (const ivec3& c : active_) cells.push_back(c);
    active_.clear();
  } else {
    auto it = active_.begin();
    while ((int)cells.size() < budget && it != active_.end()) {
      cells.push_back(*it);
      it = active_.erase(it);
    }
  }
  uint32_t tick = ++tickNo_;
  pending_ = true;
  running_ = true;
  World* w = w_;
  const Registry* reg = reg_;
  std::weak_ptr<int> alive = alive_;
  auto bodyList = std::make_shared<std::vector<BodyRef>>(std::move(bodies));
  uint8_t still = still_.load();
  g_jobs.submit(
      [this, w, reg, cells = std::move(cells), tick, alive, bodyList, still]() mutable {
        auto res = std::make_shared<Result>();
        TickWorld tw{w, reg, bodyList.get(), {}, {}, {}, {}};
        std::sort(cells.begin(), cells.end(), [](const ivec3& a, const ivec3& b) { return a.y < b.y; });
        bool flip = tick & 1;
        Rng rng(tick * 0x9E3779B9ull);
        const ivec3 sides[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        uint32_t airState = 0;
        // communicating vessels (see the liquid case): what this tick's searches found closed, and their budget
        std::unordered_map<ivec3, int, IVec3Hash> settled;  // water from which no way down was found, at this level
        std::vector<ivec3> bfs;
        std::unordered_set<ivec3, IVec3Hash> seen;
        int searchLeft = 8192;
        auto stateOf = [&](int texId, uint32_t like) -> uint32_t {
          if (texId < 0) return airState;
          const BlockState& L = reg->state(like);
          int model = L.n ? L.l[0].model : reg->modelFull;
          return const_cast<Registry*>(reg)->simple(model, texId);
        };
        for (size_t ci = 0; ci < cells.size(); ci++) {
          ivec3 p = cells[flip ? cells.size() - 1 - ci : ci];
          if (tw.moved.count(p)) continue;
          uint32_t s;
          if (!tw.read(p, s) || !s) continue;
          const BlockState& st = reg->state(s);
          if (st.n != 1) continue;
          Physics ph = st.motion();  // (a static block: nothing happens to it)
          if (ph == Physics::None) continue;
          if ((still >> (int)ph) & 1u) {  // (its kind of motion is stopped: it waits)
            res->held.push_back(p);
            continue;
          }
          if (st.flags & SF_PIECE) {
            // a piece of a turned or resized block of sand, water... bigger than a cell (from an older world, or a
            // mod): the simulation moves whole cells, so it becomes one if the block covers the cell's centre (as
            // placing such a block does) and goes otherwise
            Layer whole = st.l[0];
            whole.model = (uint16_t)reg->modelFull;
            whole.rot = 0;
            whole.xf = 0;
            bool centre = st.shp[0] && st.shp[0]->transformed && st.shp[0]->solidAt(8, 8, 8);
            tw.write(p, centre ? const_cast<Registry*>(reg)->internLayers(&whole, 1) : airState);
            res->keep.push_back(p);
            continue;
          }
          int tA = st.ptex[0];
          const TextureDef& td = reg->tex(tA);
          // reactions with neighbours (lava + water -> basalt + steam, fire + water -> steam ...)
          bool reacted = false;
          for (auto& d : DIRS) {
            ivec3 q = p + d;
            uint32_t qs;
            if (!tw.read(q, qs) || !qs || reg->state(qs).fixed) continue;
            int tB = tw.tex(qs);
            for (auto& r : reg->reactions) {
              if (r.a != tA || r.b != tB) continue;
              if (r.resultA >= 0) tw.write(p, stateOf(r.resultA, s));  // negative: unchanged
              if (r.resultB >= 0) tw.write(q, stateOf(r.resultB, qs));
              reacted = true;
              break;
            }
            if (reacted) break;
          }
          if (reacted) {
            res->keep.push_back(p);
            continue;
          }
          // fire and glowing liquids (lava) set off explosives they touch
          if (ph == Physics::Fire || (ph == Physics::Liquid && td.glow > 0))
            for (auto& d : DIRS) {
              uint32_t qs;
              if (tw.read(p + d, qs) && qs && reg->explosiveOf(qs) > 0) res->ignite.push_back(p + d);
            }
          switch (ph) {
            case Physics::Powder: {
              uint32_t qs;
              ivec3 b = p + ivec3(0, -1, 0);
              if (tw.canEnter(s, b, qs)) { tw.swap(p, s, b, qs); break; }
              int start = (int)(rng.nextu() & 3);
              for (int k = 0; k < 4; k++) {
                ivec3 sd = sides[(start + k) & 3];
                uint32_t a, bb;
                if (tw.canEnter(s, p + sd, a) && tw.canEnter(s, p + sd + ivec3(0, -1, 0), bb)) {
                  tw.swap(p, s, p + sd + ivec3(0, -1, 0), bb);
                  break;
                }
              }
              break;
            }
            case Physics::Liquid: {
              if (td.speed > 1 && (tick % (uint32_t)td.speed) != 0) { res->keep.push_back(p); break; }
              uint32_t qs;
              ivec3 b = p + ivec3(0, -1, 0);
              if (tw.canEnter(s, b, qs)) { tw.swap(p, s, b, qs); break; }
              int start = (int)(rng.nextu() & 3);
              bool done = false;
              for (int k = 0; k < 4 && !done; k++) {  // diagonal down
                ivec3 sd = sides[(start + k) & 3];
                uint32_t a, bb;
                if (tw.canEnter(s, p + sd, a) && tw.canEnter(s, p + sd + ivec3(0, -1, 0), bb)) {
                  tw.swap(p, s, p + sd + ivec3(0, -1, 0), bb);
                  done = true;
                }
              }
              if (done) break;
              // sideways: under pressure (liquid above) or toward a nearby drop; puddles come to rest
              uint32_t above = 0;
              tw.read(p + ivec3(0, 1, 0), above);
              bool pressure = above && tw.phys(above) == Physics::Liquid;
              for (int k = 0; k < 4 && !done; k++) {
                ivec3 sd = sides[(start + k) & 3];
                uint32_t a;
                if (!tw.canEnter(s, p + sd, a)) continue;
                bool go = pressure;
                for (int dist = 1; dist <= 6 && !go; dist++) {
                  ivec3 q = p + sd * dist;
                  uint32_t qa, qb;
                  if (!tw.read(q, qa) || (qa && tw.phys(qa) != Physics::Gas)) break;
                  if (tw.read(q + ivec3(0, -1, 0), qb) && (!qb || tw.phys(qb) == Physics::Gas) && !tw.bodyAt(q + ivec3(0, -1, 0))) go = true;
                }
                if (go) { tw.swap(p, s, p + sd, a); done = true; }
              }
              if (done) break;
              // Communicating vessels: water open to the air above passes itself, through the water it touches, to
              // a free cell below its own level, so a U-tube levels out and a pit dug beside a pond fills up to the
              // pond's level (and the pond goes down by as much). The search keeps to the level and below, stops at
              // the first free cell, and is bounded; what it finds closed is remembered for the rest of the tick,
              // so a still lake costs a few searches, once, when something near it changes.
              {
                ivec3 u = p + ivec3(0, 1, 0);
                uint32_t us = 0;
                if (!tw.read(u, us) || (us && tw.phys(us) != Physics::Gas) || tw.bodyAt(u)) break;
                auto sf = settled.find(p);
                if (sf != settled.end() && sf->second >= p.y) break;
                if (searchLeft <= 0) { res->keep.push_back(p); break; }
                bfs.clear();
                seen.clear();
                bfs.push_back(p);
                seen.insert(p);
                const size_t kReach = 1024;
                bool found = false, cut = false;
                ivec3 to;
                uint32_t toS = 0;
                for (size_t qi = 0; qi < bfs.size() && !found; qi++) {
                  if (qi >= kReach || searchLeft <= 0) { cut = true; break; }
                  searchLeft--;
                  ivec3 c = bfs[qi];
                  for (int k = 0; k < 6; k++) {
                    ivec3 n = c + DIRS[(k + (int)(tick & 3)) % 6];
                    if (n.y > p.y || seen.count(n)) continue;
                    seen.insert(n);
                    uint32_t ns;
                    if (!tw.read(n, ns)) continue;
                    if (!ns || tw.phys(ns) == Physics::Gas) {
                      if (n.y < p.y && !tw.moved.count(n) && !tw.bodyAt(n)) { found = true; to = n; toS = ns; break; }
                      continue;
                    }
                    const BlockState& nb = reg->state(ns);
                    if (nb.n == 1 && nb.motion() == Physics::Liquid && nb.ptex[0] == tA && !(nb.flags & SF_PIECE)) bfs.push_back(n);
                  }
                }
                if (found) {
                  tw.swap(p, s, to, toS);
                  break;
                }
                if (cut && searchLeft <= 0) {
                  res->keep.push_back(p);  // out of budget this tick: again next tick
                  break;
                }
                for (const ivec3& c : bfs) {
                  auto ins = settled.emplace(c, p.y);
                  if (!ins.second) ins.first->second = std::max(ins.first->second, p.y);
                }
              }
              break;
            }
            case Physics::Gas: {
              if (rng.nextf() < td.decay) { tw.write(p, airState); break; }
              uint32_t qs;
              ivec3 u = p + ivec3(0, 1, 0);
              bool movedUp = false;
              if (tw.read(u, qs) && !tw.moved.count(u) && (qs == 0 || (tw.phys(qs) == Physics::Gas && tw.density(qs) > td.density)) && !tw.bodyAt(u)) {
                tw.swap(p, s, u, qs);
                movedUp = true;
              }
              if (!movedUp) {
                ivec3 sd = sides[rng.nextu() & 3];
                if (tw.read(p + sd, qs) && qs == 0 && !tw.moved.count(p + sd) && !tw.bodyAt(p + sd)) tw.swap(p, s, p + sd, qs);
              }
              res->keep.push_back(p);
              break;
            }
            case Physics::Fire: {
              bool fuel = false;
              for (auto& d : DIRS) {
                ivec3 q = p + d;
                uint32_t qs;
                if (!tw.read(q, qs) || !qs) continue;
                const BlockState& qb = reg->state(qs);
                if (qb.n == 0 || qb.fixed) continue;  // (static blocks do not catch fire)
                const TextureDef& qt = reg->propTex(qb, 0);
                if (qt.flammability <= 0) continue;
                fuel = true;
                if (rng.nextf() < qt.flammability * 0.25f) tw.write(q, s);  // spreads
              }
              if (rng.nextf() < (fuel ? 0.04f : 0.35f) + td.decay * 0.2f) {
                // burns out: leaves smoke above and what the fuel turns into
                int burnt = td.burnsInto.empty() ? -1 : reg->textureId(td.burnsInto);
                tw.write(p, burnt >= 0 ? stateOf(burnt, s) : airState);
                uint32_t up;
                if (reg->texSmoke >= 0 && tw.read(p + ivec3(0, 1, 0), up) && up == 0) tw.write(p + ivec3(0, 1, 0), stateOf(reg->texSmoke, s));
              }
              res->keep.push_back(p);
              break;
            }
            default:
              break;
          }
        }
        for (auto& kv : tw.overlay) {
          auto o = tw.original.find(kv.first);
          uint32_t old = o == tw.original.end() ? 0 : o->second;
          if (old == kv.second) continue;
          res->edits.push_back(kv);
          res->expect.push_back(old);
        }
        g_jobs.postMain([this, res, alive]() {
          if (alive.expired()) return;
          apply(*res);
        });
        running_ = false;
      },
      kPhysicsJobPriority + 1);
}

void Sim::setStill(Physics p, bool on) {
  uint8_t bit = (uint8_t)(1u << (int)p), was = still_.load();
  still_.store(on ? (uint8_t)(was | bit) : (uint8_t)(was & ~bit));
  if (on || !(was & bit) || !w_) return;
  // started again: what waited moves on (cells of the kinds still stopped wait again at once)
  active_.insert(held_.begin(), held_.end());
  held_.clear();
}

void Sim::apply(Result& r) {
  pending_ = false;
  for (ivec3 p : r.keep) active_.insert(p);
  if (still_.load()) held_.insert(r.held.begin(), r.held.end());
  else active_.insert(r.held.begin(), r.held.end());  // (started again while that tick ran)
  if (!r.ignite.empty() && onIgnite) onIgnite(r.ignite);
  if (r.edits.empty()) return;
  std::vector<uint8_t> applied;
  auto chunks = w_->setBulk(r.edits, &r.expect, &applied);
  std::vector<std::pair<ivec3, uint32_t>> done;
  std::vector<uint32_t> old;
  for (size_t i = 0; i < r.edits.size(); i++) {
    if (!applied[i]) continue;
    done.push_back(r.edits[i]);
    old.push_back(r.expect[i]);
    wake(r.edits[i].first);
  }
  if (onEdits && !done.empty()) onEdits(done, old, chunks);
}
