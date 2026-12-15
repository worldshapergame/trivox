#include <cstring>
#include "phys/bodies.h"
#include "phys/support.h"
#include <queue>
#include <unordered_map>
#include <thread>
#include <chrono>
#include <climits>
#include "core/jobs.h"
#include "core/util.h"
#include "build/carve.h"

namespace {
constexpr float GRAVITY = 30.0f;    // voxels / s^2 (about 10 m/s^2)
constexpr float TERMINAL = 150.0f;  // voxels / s
constexpr float EPS = 1e-3f;

uint64_t packKey(ivec3 p) {
  return ((uint64_t)(uint32_t)(p.x & 0x1FFFFF) << 43) | ((uint64_t)(uint32_t)(p.z & 0x1FFFFF) << 22) |
         (uint64_t)(uint32_t)(p.y & 0x3FFFFF);
}

// Cached chunk access for worker jobs. get() returns false when the chunk is not loaded / generated.
struct CellReader {
  const World* w;
  std::unordered_map<ivec3, World::ChunkPtr, IVec3Hash> m;
  ivec3 lastC{INT_MIN, INT_MIN, INT_MIN};
  Chunk* last = nullptr;
  explicit CellReader(const World* world) : w(world) {}
  bool get(ivec3 p, uint32_t& s) {
    ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
    if (c != lastC) {
      auto it = m.find(c);
      if (it == m.end()) {
        auto ch = w->chunk(c);
        if (ch && ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) ch = nullptr;
        it = m.emplace(c, ch).first;
      }
      lastC = c;
      last = it->second.get();
    }
    if (!last) return false;
    std::lock_guard<std::mutex> l(last->mu);
    s = last->get(p.x & (CS - 1), p.y & (CS - 1), p.z & (CS - 1));
    return true;
  }
};


// The exact collision boxes of a cell (1/16 units, already rotated): the model's own geometry for every
// colliding layer. Inside a body, cells without any collision (plants, chains) rest on a thin base so a
// loose flower still falls and lands.
const std::vector<ModelBox>& boxesOf(const Registry& reg, uint32_t s, bool inBody, std::vector<ModelBox>& tmp) {
  static const std::vector<ModelBox> kNone;
  const BlockState& st = reg.state(s);
  auto usable = [&](int i) {
    Physics ph = reg.propTex(st, i).physics;
    return reg.model(st.l[i].model).collide && ph != Physics::Liquid && ph != Physics::Gas && ph != Physics::Fire;
  };
  if (st.n == 1 && (st.flags & SF_COLLIDE) && usable(0)) return st.shp[0]->collision;
  tmp.clear();
  if (st.flags & SF_COLLIDE)
    for (int i = 0; i < st.n; i++)
      if (usable(i)) {
        const auto& v = st.shp[i]->collision;
        tmp.insert(tmp.end(), v.begin(), v.end());
      }
  if (tmp.empty()) {
    if (!inBody) return kNone;
    tmp.push_back({{0, 0, 0}, {16, 2, 16}});
  }
  return tmp;
}
// how fast a pushed body glides (voxels / s): heavier ones slower
float pushSpeed(const Body& b) { return 9.0f / (1.0f + (float)b.look->count / 300.0f); }
inline bool overlapXZ(const ModelBox& a, const ModelBox& b) {
  return a.a[0] < b.b[0] - 0.01f && a.b[0] > b.a[0] + 0.01f && a.a[2] < b.b[2] - 0.01f && a.b[2] > b.a[2] + 0.01f;
}
}  // namespace

// ------------------------------------------------------------------ shape
void BodyShape::extent(const Registry& reg, uint32_t s, int& lo, int& hi) {
  const BlockState& st = reg.state(s);
  if (st.colTop > 0) { lo = st.colBot; hi = st.colTop; }
  else { lo = 0; hi = 2; }  // non-colliding parts (plants, lanterns) still rest on their base
}

void BodyShape::build(const Registry& reg) {
  count = 0;
  for (auto& f : faces) f.clear();
  minBottom = 1e9f;
  for (int y = 0; y < size.y; y++)
    for (int z = 0; z < size.z; z++)
      for (int x = 0; x < size.x; x++) {
        uint32_t s = cells[idx(x, y, z)];
        if (!s) continue;
        count++;
        int lo, hi;
        extent(reg, s, lo, hi);
        BodyCell bc{(int16_t)x, (int16_t)y, (int16_t)z, (uint8_t)lo, (uint8_t)hi};
        for (int f = 0; f < 6; f++) {
          ivec3 n = ivec3(x, y, z) + DIRS[f];
          uint32_t ns = at(n.x, n.y, n.z);
          bool out = !ns;
          if (ns && (f == 2 || f == 3)) {
            // vertically the body moves by fractions of a cell: a face only counts as inside when both
            // cells fully cover the shared face (otherwise world geometry can sit beside the neighbour)
            const BlockState& a = reg.state(s);
            const BlockState& b = reg.state(ns);
            out = !(((a.coverAny >> f) & 1) && ((b.coverAny >> (f ^ 1)) & 1));
          }
          if (out) faces[f].push_back(bc);
        }
      }
  for (auto& c : faces[3]) minBottom = std::min(minBottom, c.y + c.lo / 16.0f);
  if (minBottom > 1e8f) minBottom = 0;
}

// ------------------------------------------------------------------ lifecycle
void Bodies::init(World* w) {
  clear();
  w_ = w;
  reg_ = &w->reg();
  solid_ = 0;
}

void Bodies::clear() {
  while (searching_.load() || stepping_.load()) {
    g_jobs.runInline(0.005);  // (no worker threads: the job is still queued)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  alive_ = std::make_shared<int>(1);  // results posted by old jobs are ignored
  for (auto& b : bodies_)
    if (onRemoved) onRemoved(*b);
  bodies_.clear();
  seeds_.clear();
  loose_.clear();
  holds_.clear();
  restMerge_.clear();
  grabReqs_.clear();
  searchGrabHolder_ = -1;
  netHeld_ = 0;
  netGrabPending_ = false;
  searchPending_ = stepPending_ = false;
  simAcc_ = 0;
}

Body* Bodies::find(uint32_t id) {
  for (auto& b : bodies_)
    if (b->id == id) return b.get();
  return nullptr;
}

int Bodies::fallingCount() const {
  int n = 0;
  for (auto& b : bodies_) n += b->state == Body::Falling;
  return n;
}

uint32_t Bodies::addBody(std::shared_ptr<BodyShape> shape, vec3 pos, ivec3 texel) { return addBodyWithId(nextId_++, std::move(shape), pos, texel); }

uint32_t Bodies::addBodyWithId(uint32_t id, std::shared_ptr<BodyShape> shape, vec3 pos, ivec3 texel) {
  auto b = std::make_unique<Body>();
  b->id = id;
  nextId_ = std::max(nextId_, id + 1);
  b->shape = std::move(shape);
  b->look = b->shape;
  b->pos = pos;
  b->texel = texel;
  b->state = Body::Falling;
  b->created = clock;
  Body& ref = *b;
  bodies_.push_back(std::move(b));
  if (onShapeChanged) onShapeChanged(ref);
  return ref.id;
}

void Bodies::removeBody(uint32_t id) {
  for (size_t i = 0; i < bodies_.size(); i++)
    if (bodies_[i]->id == id) {
      Body& b = *bodies_[i];
      wakeNear(b.mn() - vec3(0.1f, 0.1f, 0.1f), b.mx() + vec3(0.1f, 1.1f, 0.1f), id);
      if (onDiscard) onDiscard(b);
      if (onRemoved) onRemoved(b);
      holds_.erase(std::remove_if(holds_.begin(), holds_.end(), [&](const Hold& h) { return h.body == id; }), holds_.end());
      if (netHeld_ == id) netHeld_ = 0;
      bodies_.erase(bodies_.begin() + (long)i);
      return;
    }
}

void Bodies::wake(Body& b) {
  if (b.state == Body::Resting) {
    b.state = Body::Falling;
    b.vel = vec3(0, 0, 0);
  }
}

void Bodies::wakeNear(vec3 mn, vec3 mx, uint32_t except) {
  AABB a{mn, mx};
  for (auto& b : bodies_) {
    if (b->id == except || b->state != Body::Resting) continue;
    AABB o{b->mn() - vec3(0.01f, 0.01f, 0.01f), b->mx() + vec3(0.01f, 0.01f, 0.01f)};
    if (a.overlaps(o)) wake(*b);
  }
}

// ------------------------------------------------------------------ world edits -> detachment search
void Bodies::onWorldChange(ivec3 p, uint32_t oldS, uint32_t newS, int flags) {
  if (!reg_ || remote) return;
  const BlockState& os = reg_->state(oldS);
  const BlockState& ns = reg_->state(newS);
  bool oldMatters = oldS && (os.bonds || os.colTop > 0);
  bool newMatters = newS && ns.bonds;
  if (flags & World::SET_FROM_SIM) {
    // sand / water / fire moving: only material that held something up matters
    if (oldMatters) for (int f = 0; f < 6; f++) seeds_.push_back(p + DIRS[f]);
  } else {
    if (newMatters) seeds_.push_back(p);
    if (oldMatters) for (int f = 0; f < 6; f++) seeds_.push_back(p + DIRS[f]);
  }
  wakeNear(p.f() - vec3(0.5f, 0.5f, 0.5f), p.f() + vec3(1.5f, 1.5f, 1.5f), 0);
}

void Bodies::onSimEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old, bool seed) {
  if (!reg_ || remote) return;
  std::unordered_map<ivec3, AABB, IVec3Hash> areas;  // per chunk bounds of the edits
  for (size_t i = 0; i < edits.size(); i++) {
    ivec3 p = edits[i].first;
    const BlockState& os = reg_->state(old[i]);
    if (seed && old[i] && (os.bonds || os.colTop > 0))
      for (int f = 0; f < 6; f++) seeds_.push_back(p + DIRS[f]);
    if (bodies_.empty()) continue;
    ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
    vec3 a = p.f() - vec3(0.5f, 0.5f, 0.5f), b = p.f() + vec3(1.5f, 1.5f, 1.5f);
    auto it = areas.find(c);
    if (it == areas.end()) areas.emplace(c, AABB{a, b});
    else {
      for (int k = 0; k < 3; k++) { it->second.mn[k] = std::min(it->second.mn[k], a[k]); it->second.mx[k] = std::max(it->second.mx[k], b[k]); }
    }
  }
  for (auto& kv : areas) wakeNear(kv.second.mn, kv.second.mx, 0);
}

void Bodies::grabWorld(ivec3 cell, float dist, int holder) {
  if (remote) {
    NetRequest r;
    r.kind = NetRequest::GrabWorld;
    r.cell = cell;
    r.dist = dist;
    netGrabPending_ = true;
    if (onNetRequest) onNetRequest(r);
    return;
  }
  for (auto& g : grabReqs_)
    if (g.holder == holder) { g.cell = cell; g.dist = dist; return; }
  grabReqs_.push_back({holder, cell, dist});
}

void Bodies::startSearch() {
  if (searchPending_ || (seeds_.empty() && grabReqs_.empty())) return;
  searchPending_ = true;
  searching_ = true;
  std::vector<ivec3> seeds;
  seeds.swap(seeds_);
  bool grab = !grabReqs_.empty();  // one grab per search
  ivec3 gcell = grab ? grabReqs_.front().cell : ivec3(0, 0, 0);
  float gdist = grab ? grabReqs_.front().dist : 8.0f;
  int gholder = grab ? grabReqs_.front().holder : -1;
  if (grab) grabReqs_.erase(grabReqs_.begin());
  searchGrabHolder_ = gholder;
  World* w = w_;
  const Registry* reg = reg_;
  int limit = searchLimit, depth = searchDepth, glimit = grabLimit;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, w, reg, seeds = std::move(seeds), grab, gcell, gdist, gholder, limit, depth, glimit, alive]() mutable {
        CellReader rd(w);
        std::unordered_map<uint64_t, int> seen;
        std::vector<char> compAnchored;
        std::vector<Found> found;
        bool grabAnchored = false;
        size_t budget = 400000;  // total cells visited per job

        // best-first (lowest first) flood over bonded neighbours; returns true if the component is anchored
        auto search = [&](ivec3 seed, int lim, bool supportAnchors, std::vector<ivec3>& cells, std::vector<uint32_t>& states,
                          bool& exists) -> bool {
          exists = false;
          uint32_t s0;
          if (!rd.get(seed, s0)) return true;
          if (!s0 || !reg->state(s0).bonds || reg->state(s0).fixed) return true;
          auto it0 = seen.find(packKey(seed));
          if (it0 != seen.end()) return true;  // already part of a known component
          exists = true;
          int comp = (int)compAnchored.size();
          compAnchored.push_back(0);
          using QE = std::pair<int, uint32_t>;  // y, index into cells
          std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
          seen[packKey(seed)] = comp;
          cells.push_back(seed);
          states.push_back(s0);
          pq.push({seed.y, 0});
          auto anchor = [&]() { compAnchored[(size_t)comp] = 1; return true; };
          while (!pq.empty()) {
            uint32_t i = pq.top().second;
            pq.pop();
            ivec3 p = cells[i];
            const BlockState& a = reg->state(states[i]);
            if ((int)cells.size() > lim || p.y < seed.y - depth || seen.size() > budget) return anchor();
            if (a.fixed) return anchor();  // a static block holds up what it is part of
            for (int f = 0; f < 6; f++) {
              ivec3 q = p + DIRS[f];
              uint32_t sq;
              if (!rd.get(q, sq)) return anchor();  // reaches unloaded terrain: assume attached
              if (!sq) continue;
              const BlockState& b = reg->state(sq);
              if (!bonded(a, b, f)) {
                // resting on loose ground (sand, gravel, snow) counts as supported
                if (supportAnchors && f == 3 && !b.bonds && b.colTop >= 16 && (a.contact[3] || a.colBot == 0) && (b.flags & SF_COLLIDE))
                  return anchor();
                continue;
              }
              uint64_t k = packKey(q);
              auto it = seen.find(k);
              if (it != seen.end()) {
                if (it->second != comp && compAnchored[(size_t)it->second]) return anchor();
                continue;
              }
              seen.emplace(k, comp);
              cells.push_back(q);
              states.push_back(sq);
              pq.push({q.y, (uint32_t)cells.size() - 1});
            }
          }
          return false;
        };

        auto detach = [&](std::vector<ivec3>& cells, std::vector<uint32_t>& states, bool grabbed) {
          std::vector<std::pair<ivec3, uint32_t>> edits;
          edits.reserve(cells.size());
          for (auto& c : cells) edits.push_back({c, 0u});
          std::vector<uint8_t> applied;
          Found fd;
          fd.chunks = w->setBulk(edits, &states, &applied);
          ivec3 mn(INT_MAX, INT_MAX, INT_MAX), mx(INT_MIN, INT_MIN, INT_MIN);
          for (size_t i = 0; i < cells.size(); i++) {
            if (!applied[i]) continue;
            for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], cells[i][a]); mx[a] = std::max(mx[a], cells[i][a]); }
            fd.removed.push_back({cells[i], states[i]});
          }
          if (fd.removed.empty()) return;
          auto sh = std::make_shared<BodyShape>();
          sh->size = mx - mn + ivec3(1, 1, 1);
          sh->cells.assign((size_t)sh->size.x * sh->size.y * sh->size.z, 0u);
          for (auto& e : fd.removed) {
            ivec3 l = e.first - mn;
            sh->cells[sh->idx(l.x, l.y, l.z)] = e.second;
          }
          sh->build(*reg);
          fd.shape = sh;
          fd.origin = mn;
          fd.grabbed = grabbed;
          found.push_back(std::move(fd));
        };

        if (grab) {
          std::vector<ivec3> cells;
          std::vector<uint32_t> states;
          bool exists;
          bool anchored = search(gcell, glimit, false, cells, states, exists);
          if (exists && !anchored) detach(cells, states, true);
          else {
            // attached (or too big to lift): only the block itself comes away, as when it is broken; what it held
            // up is looked at again below and falls if nothing else holds it
            uint32_t s0 = 0;
            const BlockState* st = rd.get(gcell, s0) && s0 ? &reg->state(s0) : nullptr;
            bool movable = st && !(st->flags & SF_LIQUID) && st->physics != Physics::Gas && st->physics != Physics::Fire;
            if (movable) {
              std::vector<ivec3> one{gcell};
              std::vector<uint32_t> oneS{s0};
              size_t before = found.size();
              detach(one, oneS, true);
              if (found.size() > before)
                for (int f = 0; f < 6; f++) seeds.push_back(gcell + DIRS[f]);
              else grabAnchored = true;
            } else {
              grabAnchored = true;
            }
          }
          // the grab search ignores loose-ground support, so do not let it mark components as anchored
          seen.clear();
          compAnchored.clear();
        }
        for (ivec3 seed : seeds) {
          std::vector<ivec3> cells;
          std::vector<uint32_t> states;
          bool exists;
          bool anchored = search(seed, limit, true, cells, states, exists);
          if (exists && !anchored) detach(cells, states, false);
          if (seen.size() > budget) break;
        }
        g_jobs.postMain([this, alive, found = std::move(found), grab, gholder, gdist, grabAnchored]() mutable {
          if (alive.expired()) return;
          finishSearch(found, grab, gholder, gdist, grabAnchored);
        });
        searching_ = false;
      },
      kPhysicsJobPriority);
}

void Bodies::finishSearch(std::vector<Found>& found, bool grab, int grabHolder, float grabDist, bool grabAnchored) {
  searchPending_ = false;
  searchGrabHolder_ = -1;
  for (auto& fd : found) {
    uint32_t id = addBody(fd.shape, fd.origin.f(), fd.origin);
    if (fd.grabbed) {
      if (heldId(grabHolder)) release(grabHolder);
      Body* b = find(id);
      b->state = Body::Held;
      b->holdDist = grabDist;
      holds_.push_back({grabHolder, id});
    }
    if (onDetach) onDetach(fd.removed);
    if (onBulkEdit) {  // (the new states: the cells are empty now)
      std::vector<std::pair<ivec3, uint32_t>> cleared(fd.removed);
      for (auto& e : cleared) e.second = 0;
      onBulkEdit(cleared, fd.chunks);
    }
  }
  if (grab && grabAnchored && toast) toast(grabHolder, "Can't pick that up");
}

// ------------------------------------------------------------------ physics step (worker)
void Bodies::startStep(float dt) {
  if (stepPending_) return;
  struct SimBody {
    uint32_t id, ver;
    vec3 pos, vel;
    uint8_t state;
    std::shared_ptr<const BodyShape> shape;
    bool moved = false, removed = false;
  };
  std::vector<SimBody> sim;
  sim.reserve(bodies_.size());
  bool any = false;
  for (auto& b : bodies_) {
    if (b->state == Body::Held || b->state == Body::Flying) continue;
    sim.push_back({b->id, b->simVersion, b->pos, b->vel, b->state, b->shape});
    any |= b->state == Body::Falling;
  }
  if (!any) return;
  stepPending_ = true;
  stepping_ = true;
  World* w = w_;
  const Registry* reg = reg_;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, w, reg, sim = std::move(sim), dt, alive]() mutable {
        CellReader rd(w);
        std::vector<size_t> order;
        for (size_t i = 0; i < sim.size(); i++)
          if (sim[i].state == Body::Falling) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
          return sim[a].pos.y + sim[a].shape->minBottom < sim[b].pos.y + sim[b].shape->minBottom;
        });
        for (size_t oi : order) {
          SimBody& A = sim[oi];
          const BodyShape& S = *A.shape;
          float vy = std::max(A.vel.y - GRAVITY * dt, -TERMINAL);
          float dy = std::min(vy * dt, -1e-4f);
          float allowed = dy;
          int support = -2;  // -2 none, -1 world, >= 0 index of supporting body
          bool blocked = false;
          int ax = (int)std::lround(A.pos.x), az = (int)std::lround(A.pos.z);
          // world below every downward-facing box (exact model geometry on both sides)
          std::vector<ModelBox> tmpA, tmpB;
          for (const BodyCell& c : S.faces[3]) {
            const auto& abox = boxesOf(*reg, S.cells[S.idx(c.x, c.y, c.z)], true, tmpA);
            int wx = ax + c.x, wz = az + c.z;
            for (const ModelBox& ab : abox) {
              float bot = A.pos.y + c.y + ab.a[1] / 16.0f;
              int cyTop = ifloor(bot - 1e-4f), cyBot = ifloor(bot + allowed - 1e-4f);
              bool found = false;
              for (int cy = cyTop; cy >= cyBot && !found; cy--) {
                uint32_t s;
                if (!rd.get(ivec3(wx, cy, wz), s)) { blocked = true; break; }
                if (!s) continue;
                for (const ModelBox& wb : boxesOf(*reg, s, false, tmpB)) {
                  if (!overlapXZ(ab, wb)) continue;
                  float surf = cy + wb.b[1] / 16.0f;
                  if (surf > bot + EPS) continue;  // already overlapping this box (ignore)
                  found = true;
                  if (surf - bot > allowed) { allowed = surf - bot; support = -1; }
                }
              }
              if (blocked) break;
            }
            if (blocked) break;
          }
          if (!blocked) {
            // other bodies below, cell by cell in the columns under each downward-facing box
            float aBot = A.pos.y + S.minBottom;
            for (size_t j = 0; j < sim.size(); j++) {
              if (j == oi || sim[j].removed) continue;
              const SimBody& B = sim[j];
              const BodyShape& T = *B.shape;
              int bx = (int)std::lround(B.pos.x), bz = (int)std::lround(B.pos.z);
              if (bx >= ax + S.size.x || bx + T.size.x <= ax || bz >= az + S.size.z || bz + T.size.z <= az) continue;
              if (B.pos.y + T.size.y < aBot + allowed - 1 || B.pos.y > A.pos.y + S.size.y) continue;
              for (const BodyCell& c : S.faces[3]) {
                int lx = ax + c.x - bx, lz = az + c.z - bz;
                if (lx < 0 || lz < 0 || lx >= T.size.x || lz >= T.size.z) continue;
                const auto& abox = boxesOf(*reg, S.cells[S.idx(c.x, c.y, c.z)], true, tmpA);
                for (const ModelBox& ab : abox) {
                  float bot = A.pos.y + c.y + ab.a[1] / 16.0f;
                  int l0 = std::min(T.size.y - 1, ifloor(bot - B.pos.y - 1e-4f)), l1 = std::max(0, ifloor(bot + allowed - B.pos.y - 1e-4f));
                  for (int ly = l0; ly >= l1; ly--) {
                    uint32_t s = T.cells[T.idx(lx, ly, lz)];
                    if (!s) continue;
                    for (const ModelBox& tb : boxesOf(*reg, s, true, tmpB)) {
                      if (!overlapXZ(ab, tb)) continue;
                      float t = B.pos.y + ly + tb.b[1] / 16.0f;
                      if (t <= bot + EPS && t - bot > allowed) { allowed = t - bot; support = (int)j; }
                    }
                  }
                }
              }
            }
          }
          if (blocked) {
            A.vel = vec3(0, 0, 0);
            continue;
          }
          A.pos.y += allowed;
          A.moved = A.moved || std::fabs(allowed) > 1e-6f;
          if (support == -2) {
            A.vel.y = vy;
          } else if (support == -1 || sim[(size_t)support].state == Body::Resting) {
            A.vel = vec3(0, 0, 0);
            A.state = Body::Resting;
          } else {
            A.vel.y = sim[(size_t)support].vel.y;
          }
          if (A.pos.y < -6000) A.removed = true;
        }
        struct Out { uint32_t id, ver; vec3 pos, vel; uint8_t state; bool moved, removed; };
        std::vector<Out> out;
        for (size_t oi : order) {
          auto& A = sim[oi];
          out.push_back({A.id, A.ver, A.pos, A.vel, A.state, A.moved, A.removed});
        }
        g_jobs.postMain([this, alive, out = std::move(out)]() {
          if (alive.expired()) return;
          stepPending_ = false;
          for (auto& o : out) {
            Body* b = find(o.id);
            if (!b || b->simVersion != o.ver || b->state != Body::Falling) continue;
            if (o.removed) { removeBody(o.id); continue; }
            vec3 oldMn = b->mn(), oldMx = b->mx();
            b->pos = o.pos;
            b->vel = o.vel;
            b->state = o.state;
            if (o.moved) {
              b->movedSinceRest = true;
              if (onMoved) onMoved(*b);
              wakeNear(oldMn, oldMx + vec3(0, 1.05f, 0), b->id);  // whatever rested on it follows
            }
            if (b->state == Body::Resting && b->movedSinceRest) {
              b->movedSinceRest = false;
              if (onRest) onRest(*b);
              if (mergeWhenResting && mergeWhenResting(*b)) restMerge_.push_back(b->id);
            }
          }
        });
        stepping_ = false;
      },
      kPhysicsJobPriority);
}

// ------------------------------------------------------------------ main thread update
void Bodies::addLoose(std::vector<LooseCheck>&& v) {
  if (remote) return;  // (the host checks)
  for (auto& l : v) loose_.push_back(std::move(l));
}

// floats unless its matter bonds across one of its edges into the next chunk (or rests on sand or water there)
bool Bodies::looseFloats(const LooseCheck& lc) const {
  if (!w_->get(lc.cell)) return false;
  for (auto& e : lc.edges) {
    uint32_t a = w_->get(e.first), b = w_->get(e.first + DIRS[e.second]);
    if (!a || !b) continue;
    const BlockState& A = reg_->state(a);
    const BlockState& B = reg_->state(b);
    if (bonded(A, B, e.second)) return false;
    if (e.second == 3 && ((B.flags & SF_LIQUID) || (!B.bonds && B.colTop >= 16 && (B.flags & SF_COLLIDE)))) return false;
  }
  return true;
}

void Bodies::checkLoose() {
  if (loose_.empty()) return;
  size_t k = 0;
  int budget = 256;
  for (size_t i = 0; i < loose_.size(); i++) {
    LooseCheck& lc = loose_[i];
    int r = -1;  // -1 wait, 0 holds (or gone), 1 floats
    if (budget > 0) {
      ivec3 cp(lc.cell.x >> CS_BITS, lc.cell.y >> CS_BITS, lc.cell.z >> CS_BITS);
      if (!w_->chunk(cp)) r = 0;  // unloaded meanwhile (generated again, and checked again, if it comes back)
      else if (w_->chunkReady(cp) && w_->neighborsReady(cp)) {
        budget--;
        r = looseFloats(lc) ? 1 : 0;
      }
    }
    if (r == 1) seeds_.push_back(lc.cell);
    if (r < 0) {
      if (k != i) loose_[k] = std::move(lc);
      k++;
    }
  }
  loose_.resize(k);
}

void Bodies::update(float dt) {
  if (!w_) return;
  clock += dt;
  if (remote) {
    // copies of the host's bodies glide to the positions it sends (20 times a second)
    float k = 1.0f - std::exp(-dt * 18.0f);
    for (auto& bp : bodies_) {
      Body& b = *bp;
      if (b.state == Body::Flying) {
        // turning: on to the turn the host sent (the shorter way)
        vec4 t = b.netQ;
        if (t.x * b.q.x + t.y * b.q.y + t.z * b.q.z + t.w * b.q.w < 0) t = vec4(-t.x, -t.y, -t.z, -t.w);
        b.q = qnorm(vec4(b.q.x + (t.x - b.q.x) * k, b.q.y + (t.y - b.q.y) * k, b.q.z + (t.z - b.q.z) * k, b.q.w + (t.w - b.q.w) * k));
      }
      vec3 d = b.vel - b.pos;  // (vel holds the target on clients)
      if (d.x == 0 && d.y == 0 && d.z == 0) {
        if (b.state == Body::Flying && onDrawn) onDrawn(b);
        continue;
      }
      if (std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > 24 || std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) < 0.01f) b.pos = b.vel;
      else b.pos += d * k;
      if (onMoved) onMoved(b);
    }
    return;
  }
  // pushed and carried bodies glide to their cells
  for (auto& bp : bodies_) {
    Body& b = *bp;
    if (b.slide.x == 0 && b.slide.y == 0 && b.slide.z == 0) continue;
    float lin = (b.state == Body::Held ? 4.0f : pushSpeed(b)) * dt;
    float ex = 1.0f - std::exp(-dt * (b.state == Body::Held ? 18.0f : 3.0f));
    for (int a = 0; a < 3; a++) {
      float v = b.slide[a], m = std::max(lin, std::fabs(v) * ex);
      b.slide[a] = v > 0 ? std::max(0.0f, v - m) : std::min(0.0f, v + m);
    }
    if (onDrawn) onDrawn(b);
  }
  fly(dt);
  checkLoose();
  startSearch();
  if (fallingCount() > 0) {
    simAcc_ += dt;
    if (!stepPending_) {
      float st = std::min(simAcc_, 0.05f);
      simAcc_ = 0;
      startStep(st);
    }
  } else {
    simAcc_ = 0;
  }
  moveHeld();
  // bodies that want to be world cells again as soon as they rest (see mergeWhenResting)
  if (!restMerge_.empty()) {
    std::vector<uint32_t> ids;
    ids.swap(restMerge_);
    for (uint32_t id : ids) {
      Body* b = find(id);
      if (b && b->state == Body::Resting && !b->turned && std::fabs(b->pos.y - std::round(b->pos.y)) < 1e-3f) {
        b->pos.y = std::round(b->pos.y);
        mergeIntoWorld(*b);
      }
    }
  }
  // keep the body count bounded: oldest resting, grid-aligned bodies become world cells again (then turned ones,
  // laid straight first); a few a frame when far over (after a big blast)
  for (int k = 0; k < 8 && (int)bodies_.size() > maxBodies; k++) {
    Body* pick = nullptr;
    Body* turnedPick = nullptr;
    for (auto& b : bodies_) {
      if (b->state != Body::Resting) continue;
      if (!b->turned && std::fabs(b->pos.y - std::round(b->pos.y)) < 1e-3f) {
        if (!pick || b->created < pick->created) pick = b.get();
      } else if (!turnedPick || b->created < turnedPick->created) {
        turnedPick = b.get();
      }
    }
    if (!pick && turnedPick) {
      turnBody(*turnedPick, vec4(0, 0, 0, 1), true);
      turnedPick->pos.y = std::round(turnedPick->pos.y);
      pick = turnedPick;
    }
    if (!pick || !mergeIntoWorld(*pick)) break;
    if ((int)bodies_.size() <= maxBodies + 8 * 16) break;  // (only a few a frame unless far over)
  }
}

// ------------------------------------------------------------------ blasts: thrown bodies
int Bodies::flyingCount() const {
  int n = 0;
  for (auto& b : bodies_) n += b->state == Body::Flying;
  return n;
}

std::shared_ptr<BodyShape> Bodies::shapeOfCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, ivec3& lo) const {
  if (cells.empty() || !reg_) return nullptr;
  lo = cells[0].first;
  ivec3 hi = lo;
  for (auto& c : cells)
    for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], c.first[a]); hi[a] = std::max(hi[a], c.first[a]); }
  auto sh = std::make_shared<BodyShape>();
  sh->size = hi - lo + ivec3(1, 1, 1);
  sh->cells.assign((size_t)sh->size.x * sh->size.y * sh->size.z, 0u);
  for (auto& c : cells) {
    ivec3 l = c.first - lo;
    sh->cells[sh->idx(l.x, l.y, l.z)] = c.second;
  }
  sh->build(*reg_);
  if (sh->count == 0) return nullptr;
  return sh;
}

uint32_t Bodies::throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 vel, vec3 spin) {
  ivec3 lo;
  auto sh = shapeOfCells(cells, lo);
  if (!sh) return 0;
  uint32_t id = addBody(sh, lo.f(), lo);
  if (Body* b = find(id)) startFlying(*b, vel, spin);
  return id;
}

int Bodies::canTurnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float& lift, int maxLift) {
  lift = 0;
  ivec3 lo;
  auto sh = shapeOfCells(cells, lo);
  if (!sh) return -1;
  q = qnorm(q);
  vec3 c0 = lo.f() + sh->size.f() * 0.5f;           // its centre now
  vec3 P = pivot + qrot(q, c0 - pivot);             // ...and turned
  std::shared_ptr<BodyShape> t;
  vec3 pos, pcen;
  if (!turnedShape(*sh, q, P, t, pos, pcen)) return -1;
  turnPrep_ = {turnKey(cells, q, pivot), sh, t, lo, pos, pcen};  // (turnCells, next, needs the same)
  std::unordered_set<ivec3, IVec3Hash> own;
  own.reserve(cells.size() * 2);
  for (auto& c : cells) own.insert(c.first);
  Body probe;  // (id 0: no body has it)
  probe.shape = t;
  probe.look = sh;
  ignore_ = &own;
  int found = -1;
  for (int k = 0; k <= maxLift && found < 0; k++)
    if (fitsAll(probe, *t, pos + vec3(0, (float)k, 0))) found = k;
  ignore_ = nullptr;
  if (found < 0) return 0;
  lift = (float)found;
  return 1;
}

// what tells the same turn of the same cells apart from any other
uint64_t Bodies::turnKey(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot) {
  uint64_t h = 1469598103934665603ull ^ cells.size();
  auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  for (auto& c : cells) {
    mix((uint64_t)(uint32_t)c.first.x | ((uint64_t)(uint32_t)c.first.y << 32));
    mix((uint64_t)(uint32_t)c.first.z | ((uint64_t)c.second << 32));
  }
  float f[7] = {q.x, q.y, q.z, q.w, pivot.x, pivot.y, pivot.z};
  for (float v : f) {
    uint32_t u;
    std::memcpy(&u, &v, 4);
    mix(u);
  }
  return h | 1;  // (never 0: 0 is "nothing kept")
}

uint32_t Bodies::turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float lift) {
  q = qnorm(q);
  // the shapes canTurnCells made for this very turn (they take long to make: not twice)
  TurnPrep prep;
  std::swap(prep, turnPrep_);
  const bool kept = prep.key && prep.key == turnKey(cells, q, pivot);
  ivec3 lo = prep.lo;
  auto sh = kept ? prep.look : shapeOfCells(cells, lo);
  if (!sh) return 0;
  uint32_t id = addBody(sh, lo.f(), lo);
  Body* b = find(id);
  if (!b) return 0;
  vec3 c0 = lo.f() + sh->size.f() * 0.5f;
  vec3 P = pivot + qrot(q, c0 - pivot);
  std::shared_ptr<BodyShape> t = prep.turned;
  vec3 pos = prep.pos, pcen = prep.pcen;
  if (qidentity(q, 2e-3f)) return id;  // (as it was)
  if (!kept && !turnedShape(*sh, q, P, t, pos, pcen)) return id;
  setTurn(*b, q, t, pos + vec3(0, lift, 0), pcen);
  b->state = Body::Falling;  // (it lands on what is under it, or falls)
  return id;
}

void Bodies::startFlying(Body& b, vec3 vel, vec3 spin) {
  if (b.state == Body::Held)
    holds_.erase(std::remove_if(holds_.begin(), holds_.end(), [&](const Hold& h) { return h.body == b.id; }), holds_.end());
  vec3 mn = b.mn(), mx = b.mx();
  vec3 P = b.pivot();
  // in the air it is its own cells, turned about their centre (no grid cells: nothing collides with it)
  b.shape = b.look;
  b.turned = true;
  if (!b.turned) b.q = vec4(0, 0, 0, 1);
  b.pcen = b.centre();
  b.pos = P - b.pcen;
  b.vel = vel;
  b.spin = spin;
  b.flyT = 0;
  b.slide = vec3(0, 0, 0);
  b.state = Body::Flying;
  b.simVersion++;
  b.movedSinceRest = true;
  if (onDrawn) onDrawn(b);
  wakeNear(mn - vec3(0.1f, 0.1f, 0.1f), mx + vec3(0.1f, 1.1f, 0.1f), b.id);  // what stood on it falls
}

void Bodies::blastPush(vec3 centre, float reach, float strength, uint32_t seed) {
  if (remote || reach <= 0) return;
  Rng rng(seed * 7919u + 17u);
  for (size_t i = 0; i < bodies_.size(); i++) {
    Body& b = *bodies_[i];
    vec3 c = b.pivot();
    vec3 d = c - centre;
    float dist = length(d);
    if (dist >= reach) continue;
    float k = 1.0f - dist / reach;
    // lighter bodies fly faster (the push grows with their face to the blast, their weight with their volume)
    float mass = (float)std::max(1, b.look->count);
    float speed = strength * k * k / std::cbrt(mass);
    if (speed < 2.0f) continue;
    vec3 dir = dist > 1e-3f ? d * (1.0f / dist) : vec3(0, 1, 0);
    dir.y = dir.y * 0.6f + 0.45f;
    dir = normalize(dir);
    vec3 axis = normalize(vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) + vec3(1e-3f, 0, 0));
    vec3 v = b.state == Body::Flying ? b.vel + dir * speed : dir * speed;
    startFlying(b, v, axis * ((0.6f + 2.4f * rng.nextf()) * std::min(1.0f, speed / 20.0f)));
  }
}

bool Bodies::flyHits(const Body& b, vec3 pivot, vec4 q) const {
  // the corners and middles of its box, pulled in a little (it starts where it was, touching what was around it)
  vec3 c = b.centre(), h = c - vec3(0.15f, 0.15f, 0.15f);
  for (int i = 0; i < 27; i++) {
    vec3 l((float)(i % 3 - 1), (float)((i / 3) % 3 - 1), (float)(i / 9 - 1));
    vec3 p = pivot + qrot(q, vec3(l.x * h.x, l.y * h.y, l.z * h.z));
    ivec3 cell(ifloor(p.x), ifloor(p.y), ifloor(p.z));
    auto ch = w_->chunk(ivec3(cell.x >> CS_BITS, cell.y >> CS_BITS, cell.z >> CS_BITS));
    if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) return true;  // (lands at the edge of the loaded world)
    uint32_t s;
    {
      std::lock_guard<std::mutex> lk(ch->mu);
      s = ch->get(cell.x & (CS - 1), cell.y & (CS - 1), cell.z & (CS - 1));
    }
    if (s && (reg_->state(s).flags & SF_COLLIDE)) return true;
  }
  return false;
}

void Bodies::fly(float dt) {
  if (remote) return;
  for (size_t i = 0; i < bodies_.size(); i++) {
    Body& b = *bodies_[i];
    if (b.state != Body::Flying) continue;
    vec3 P0 = b.pivot();
    b.flyT += dt;
    b.vel.y = std::max(b.vel.y - GRAVITY * dt, -TERMINAL);
    b.vel = b.vel * std::max(0.0f, 1.0f - 0.2f * dt);  // air
    // a fast one takes small steps, so it does not pass through a wall
    float travel = length(b.vel) * dt;
    int steps = std::clamp((int)std::ceil(travel / 0.6f), 1, 16);
    float sdt = dt / (float)steps, w = length(b.spin);
    vec3 P = P0;
    vec4 q = b.q;
    bool hit = false;
    for (int k = 0; k < steps && !hit; k++) {
      vec3 P1 = P + b.vel * sdt;
      vec4 q1 = w > 1e-4f ? qnorm(qmul(qaxis(b.spin * (1.0f / w), w * sdt), q)) : q;
      if (flyHits(b, P1, q1)) hit = true;
      else { P = P1; q = q1; }
    }
    if (P.y < -6000) { removeBody(b.id); i--; continue; }
    if (hit || b.flyT > 12.0f) {
      b.q = q;
      b.pos = P - b.centre();
      size_t before = bodies_.size();
      land(b, P);
      if (bodies_.size() < before) i--;
      continue;
    }
    b.pos = P - b.centre();
    b.q = q;
    if (onDrawn) onDrawn(b);
  }
}

void Bodies::land(Body& b, vec3 P) {
  b.vel = vec3(0, 0, 0);
  b.spin = vec3(0, 0, 0);
  b.state = Body::Falling;
  // keep its turn if its grid cells fit there (a little higher if need be), else lie straight; else it broke up
  if (!qidentity(b.q, 2e-3f)) {
    std::shared_ptr<BodyShape> sh;
    vec3 pos, pcen;
    if (turnedShape(*b.look, b.q, P, sh, pos, pcen))
      for (int lift = 0; lift <= 3; lift++)
        if (fitsAll(b, *sh, pos + vec3(0, (float)lift, 0))) {
          setTurn(b, b.q, sh, pos + vec3(0, (float)lift, 0), pcen);
          return;
        }
  }
  vec3 p = P - b.centre();
  p.x = std::round(p.x);
  p.z = std::round(p.z);
  for (int lift = 0; lift <= 3; lift++)
    if (fitsAll(b, *b.look, p + vec3(0, (float)lift, 0))) {
      setTurn(b, vec4(0, 0, 0, 1), b.look, p + vec3(0, (float)lift, 0), vec3(0, 0, 0));
      return;
    }
  removeBody(b.id);
}

bool Bodies::mergeIntoWorld(Body& b) {
  if (b.turned) return false;  // (its cells are not on the world's grid)
  std::vector<std::pair<ivec3, uint32_t>> edits;
  std::vector<uint32_t> expect;
  ivec3 o((int)std::lround(b.pos.x), (int)std::lround(b.pos.y), (int)std::lround(b.pos.z));
  const BodyShape& s = *b.shape;
  for (int y = 0; y < s.size.y; y++)
    for (int z = 0; z < s.size.z; z++)
      for (int x = 0; x < s.size.x; x++) {
        uint32_t c = s.cells[s.idx(x, y, z)];
        if (!c) continue;
        edits.push_back({o + ivec3(x, y, z), c});
        expect.push_back(0);
      }
  std::vector<uint8_t> applied;
  auto chunks = w_->setBulk(edits, &expect, &applied);
  std::vector<std::pair<ivec3, uint32_t>> done;
  for (size_t i = 0; i < edits.size(); i++)
    if (applied[i]) done.push_back(edits[i]);
  if (onMerge) onMerge(b, o, done);
  if (onBulkEdit) onBulkEdit(done, chunks);
  removeBody(b.id);
  return true;
}

// ------------------------------------------------------------------ movement helpers (main thread)
bool Bodies::fits(const Body& b, ivec3 delta) const {
  int f = delta.x > 0 ? 0 : delta.x < 0 ? 1 : delta.y > 0 ? 2 : delta.y < 0 ? 3 : delta.z > 0 ? 4 : 5;
  return fitsCells(b, *b.shape, b.pos + delta.f(), b.shape->faces[f]);
}

bool Bodies::fitsAll(const Body& self, const BodyShape& S, vec3 pos) const {
  for (int f = 0; f < 6; f++)
    if (!fitsCells(self, S, pos, S.faces[f])) return false;
  return true;
}

bool Bodies::fitsCells(const Body& self, const BodyShape& S, vec3 pos, const std::vector<BodyCell>& cells) const {
  int bx = (int)std::lround(pos.x), bz = (int)std::lround(pos.z);
  float by = pos.y;
  CellReader rd(w_);
  std::vector<ModelBox> tmpA, tmpB;
  auto overlap3 = [](const ModelBox& a, float ay, const ModelBox& o, float oy) {
    return overlapXZ(a, o) && ay + a.a[1] / 16.0f < oy + o.b[1] / 16.0f - EPS && ay + a.b[1] / 16.0f > oy + o.a[1] / 16.0f + EPS;
  };
  for (const BodyCell& c : cells) {
    int wx = bx + c.x, wz = bz + c.z;
    float cy0 = by + c.y;
    for (const ModelBox& ab : boxesOf(*reg_, S.cells[S.idx(c.x, c.y, c.z)], true, tmpA)) {
      float lo = cy0 + ab.a[1] / 16.0f, hi = cy0 + ab.b[1] / 16.0f;
      for (int cy = ifloor(lo + EPS); cy <= ifloor(hi - EPS); cy++) {
        uint32_t s;
        if (!rd.get(ivec3(wx, cy, wz), s)) return false;
        if (!s) continue;
        if (ignore_ && ignore_->count(ivec3(wx, cy, wz))) continue;
        for (const ModelBox& wb : boxesOf(*reg_, s, false, tmpB))
          if (overlap3(ab, cy0, wb, (float)cy)) return false;
      }
    }
  }
  AABB moved{pos, pos + S.size.f()};
  for (auto& ob : bodies_) {
    if (ob->id == self.id || ob->state == Body::Flying) continue;
    if (!moved.overlaps(AABB{ob->mn(), ob->mx()})) continue;
    const BodyShape& T = *ob->shape;
    int ox = (int)std::lround(ob->pos.x), oz = (int)std::lround(ob->pos.z);
    for (const BodyCell& c : cells) {
      int lx = bx + c.x - ox, lz = bz + c.z - oz;
      if (lx < 0 || lz < 0 || lx >= T.size.x || lz >= T.size.z) continue;
      float cy0 = by + c.y;
      for (const ModelBox& ab : boxesOf(*reg_, S.cells[S.idx(c.x, c.y, c.z)], true, tmpA)) {
        float lo = cy0 + ab.a[1] / 16.0f - ob->pos.y, hi = cy0 + ab.b[1] / 16.0f - ob->pos.y;
        for (int ly = std::max(0, ifloor(lo + EPS)); ly <= std::min(T.size.y - 1, ifloor(hi - EPS)); ly++) {
          uint32_t s = T.cells[T.idx(lx, ly, lz)];
          if (!s) continue;
          for (const ModelBox& tb : boxesOf(*reg_, s, true, tmpB))
            if (overlap3(ab, cy0, tb, ob->pos.y + ly)) return false;
        }
      }
    }
  }
  return true;
}

bool Bodies::tryMove(Body& b, ivec3 delta, bool glide) {
  if (!fits(b, delta)) return false;
  vec3 oldMn = b.mn(), oldMx = b.mx();
  b.pos += delta.f();
  if (glide) {
    // drawn where it was, gliding to its new cell (at most a cell or two behind)
    b.slide -= delta.f();
    for (int a = 0; a < 3; a++) b.slide[a] = std::clamp(b.slide[a], -2.0f, 2.0f);
  }
  b.simVersion++;
  b.movedSinceRest = true;
  if (onMoved) onMoved(b);
  wakeNear(oldMn, oldMx + vec3(0, 1.05f, 0), b.id);
  return true;
}

void Bodies::moveHeld() {
  for (size_t i = 0; i < holds_.size(); i++) {
    Body* b = find(holds_[i].body);
    if (!b) continue;
    const Target& tg = targets_[holds_[i].holder];
    vec3 half = b->shape->size.f() * 0.5f;
    vec3 target = tg.eye + tg.dir * (b->holdDist + std::max(half.x, half.z) * 0.5f) - half;
    for (int a = 0; a < 3; a++) {
      for (int step = 0; step < 4; step++) {
        float diff = target[a] - b->pos[a];
        if (std::fabs(diff) < 0.75f) break;
        ivec3 d(0, 0, 0);
        d[a] = diff > 0 ? 1 : -1;
        if (!tryMove(*b, d)) break;
      }
    }
  }
}

uint32_t Bodies::heldId(int holder) const {
  if (remote) return holder == 0 ? netHeld_ : 0;
  for (auto& h : holds_)
    if (h.holder == holder) return h.body;
  return 0;
}
bool Bodies::grabPending(int holder) const {
  if (remote) return holder == 0 && netGrabPending_;
  if (searchPending_ && searchGrabHolder_ == holder) return true;
  for (auto& g : grabReqs_)
    if (g.holder == holder) return true;
  return false;
}
void Bodies::setHoldTarget(vec3 eye, vec3 dir, int holder) { targets_[holder] = {eye, dir}; }
void Bodies::dropHolder(int holder) {
  release(holder);
  grabReqs_.erase(std::remove_if(grabReqs_.begin(), grabReqs_.end(), [&](const GrabReq& g) { return g.holder == holder; }), grabReqs_.end());
  targets_.erase(holder);
}

void Bodies::grabBody(uint32_t id, float dist, int holder) {
  if (remote) {
    NetRequest r;
    r.kind = NetRequest::GrabBody;
    r.body = id;
    r.dist = dist;
    netGrabPending_ = true;
    if (onNetRequest) onNetRequest(r);
    return;
  }
  Body* b = find(id);
  if (!b || b->state == Body::Flying) return;
  for (auto& h : holds_)
    if (h.body == id && h.holder != holder) { if (toast) toast(holder, "Someone is carrying that"); return; }
  if (heldId(holder) && heldId(holder) != id) release(holder);
  if (b->look->count > grabLimit) { if (toast) toast(holder, "Too heavy"); return; }
  // carried bodies live on the integer grid so they slot into gaps
  float ry = std::round(b->pos.y);
  if (std::fabs(ry - b->pos.y) > 1e-4f) {
    Body tmp = *b;
    tmp.pos.y = ry;
    b->pos.y = fits(tmp, ivec3(0, 0, 0)) ? ry : std::ceil(b->pos.y);
    if (onMoved) onMoved(*b);
  }
  b->state = Body::Held;
  b->vel = vec3(0, 0, 0);
  b->simVersion++;
  b->holdDist = dist;
  if (heldId(holder) != id) holds_.push_back({holder, id});
}

void Bodies::release(int holder) {
  if (remote) {
    if (holder != 0) return;
    NetRequest r;
    r.kind = NetRequest::Release;
    netHeld_ = 0;
    if (onNetRequest) onNetRequest(r);
    return;
  }
  uint32_t id = heldId(holder);
  holds_.erase(std::remove_if(holds_.begin(), holds_.end(), [&](const Hold& h) { return h.holder == holder; }), holds_.end());
  Body* b = find(id);
  if (!b) return;
  b->state = Body::Falling;
  b->vel = vec3(0, 0, 0);
  b->simVersion++;
}

void Bodies::pushFrom(const AABB& player, vec3 move) {
  int a = std::fabs(move.x) >= std::fabs(move.z) ? 0 : 2;
  if (std::fabs(move[a]) < 1e-5f) return;
  AABB ex = player;
  ex.mn.y += 0.05f;  // ignore whatever the player stands on
  if (move[a] > 0) ex.mx[a] += move[a] + 0.02f;
  else ex.mn[a] += move[a] - 0.02f;
  if (remote) {
    // the host pushes (only asked when a body is actually in the way)
    for (auto& bp : bodies_)
      if (bp->state != Body::Held && bp->state != Body::Flying && ex.overlaps(AABB{bp->mn(), bp->mx()})) {
        NetRequest r;
        r.kind = NetRequest::Push;
        r.box = player;
        r.move = move;
        if (onNetRequest) onNetRequest(r);
        break;
      }
    return;
  }
  // The player leans on the body where it is drawn: a body that is still gliding to the cell it was pushed into
  // holds the player back; one that has arrived moves on by a cell at once, so pushing is one smooth motion at the
  // body's own pace (heavier is slower).
  std::vector<AABB> boxes;
  for (size_t i = 0; i < bodies_.size(); i++) {
    Body& b = *bodies_[i];
    if (b.state == Body::Held || b.state == Body::Flying) continue;
    vec3 at = b.pos + b.slide;
    if (!ex.overlaps(AABB{at, at + b.shape->size.f()})) continue;
    boxes.clear();
    collisionBoxesOf(b, ex, boxes, at);
    bool touch = false;
    for (auto& bx : boxes) touch |= bx.overlaps(ex);
    if (!touch) continue;
    if (std::fabs(b.slide[a]) > 0.35f) continue;  // still on its way
    ivec3 d(0, 0, 0);
    d[a] = move[a] > 0 ? 1 : -1;
    if (tryMove(b, d)) wake(b);
  }
}

// ------------------------------------------------------------------ turning
uint32_t Bodies::solidState() {
  if (!solid_) {
    Registry& reg = *const_cast<Registry*>(reg_);
    Layer L;
    L.model = (uint16_t)std::max(0, reg.modelId("full"));
    L.texA = L.texB = (uint16_t)std::max(0, reg.textureId("stone"));
    solid_ = reg.internLayers(&L, 1);
  }
  return solid_;
}

// A turned body collides with its cells sampled onto the world's grid: 27 points in each of its cells are turned
// into the world, and a world cell that two of them land in is solid (cells that collide with nothing, plants, keep
// their state there). The grid's height is where the body's own layers lie, so a body turned about the vertical
// stands on the ground exactly.
bool Bodies::turnedShape(const BodyShape& look, vec4 q, vec3 P, std::shared_ptr<BodyShape>& out, vec3& pos, vec3& pcen) {
  const vec3 c = look.size.f() * 0.5f;
  const float fy = (P.y - c.y) - std::floor(P.y - c.y);
  vec3 ax[3] = {qrot(q, vec3(1, 0, 0)), qrot(q, vec3(0, 1, 0)), qrot(q, vec3(0, 0, 1))};
  vec3 e(0, 0, 0);
  for (int a = 0; a < 3; a++)
    for (int k = 0; k < 3; k++) e[k] += std::fabs(ax[a][k]) * c[a];
  ivec3 lo(ifloor(P.x - e.x) - 1, ifloor(P.y - e.y - fy) - 1, ifloor(P.z - e.z) - 1);
  ivec3 hi(ifloor(P.x + e.x) + 1, ifloor(P.y + e.y - fy) + 1, ifloor(P.z + e.z) + 1);
  ivec3 sz = hi - lo + ivec3(1, 1, 1);
  size_t vol = (size_t)sz.x * (size_t)sz.y * (size_t)sz.z;
  if (vol > (size_t)4 << 20) return false;
  std::vector<uint8_t> cnt(vol, 0);
  std::vector<uint32_t> soft(vol, 0);
  vec3 offs[27];
  for (int i = 0; i < 27; i++) {
    vec3 o((float)(i % 3) / 3.0f + 1.0f / 6.0f, (float)((i / 3) % 3) / 3.0f + 1.0f / 6.0f, (float)(i / 9) / 3.0f + 1.0f / 6.0f);
    offs[i] = ax[0] * o.x + ax[1] * o.y + ax[2] * o.z;
  }
  const vec3 base0 = P - (ax[0] * c.x + ax[1] * c.y + ax[2] * c.z) - vec3((float)lo.x, (float)lo.y + fy, (float)lo.z);
  for (int y = 0; y < look.size.y; y++)
    for (int z = 0; z < look.size.z; z++)
      for (int x = 0; x < look.size.x; x++) {
        uint32_t s = look.cells[look.idx(x, y, z)];
        if (!s) continue;
        const bool solid = reg_->state(s).colTop > 0;
        vec3 b = base0 + ax[0] * (float)x + ax[1] * (float)y + ax[2] * (float)z;
        for (const vec3& o : offs) {
          vec3 w = b + o;
          int ix = std::clamp(ifloor(w.x), 0, sz.x - 1), iy = std::clamp(ifloor(w.y), 0, sz.y - 1), iz = std::clamp(ifloor(w.z), 0, sz.z - 1);
          size_t i = ((size_t)iy * (size_t)sz.z + (size_t)iz) * (size_t)sz.x + (size_t)ix;
          if (solid) cnt[i] = (uint8_t)std::min(255, cnt[i] + 1);
          else soft[i] = s;
        }
      }
  ivec3 mn(INT_MAX, INT_MAX, INT_MAX), mx(INT_MIN, INT_MIN, INT_MIN);
  const uint32_t full = solidState();
  for (int y = 0; y < sz.y; y++)
    for (int z = 0; z < sz.z; z++)
      for (int x = 0; x < sz.x; x++) {
        size_t i = ((size_t)y * (size_t)sz.z + (size_t)z) * (size_t)sz.x + (size_t)x;
        soft[i] = cnt[i] >= 2 ? full : soft[i];
        if (!soft[i]) continue;
        mn = ivec3(std::min(mn.x, x), std::min(mn.y, y), std::min(mn.z, z));
        mx = ivec3(std::max(mx.x, x), std::max(mx.y, y), std::max(mx.z, z));
      }
  if (mn.x == INT_MAX) return false;
  auto sh = std::make_shared<BodyShape>();
  sh->size = mx - mn + ivec3(1, 1, 1);
  sh->cells.assign((size_t)sh->size.x * sh->size.y * sh->size.z, 0u);
  for (int y = mn.y; y <= mx.y; y++)
    for (int z = mn.z; z <= mx.z; z++)
      for (int x = mn.x; x <= mx.x; x++)
        sh->cells[sh->idx(x - mn.x, y - mn.y, z - mn.z)] = soft[((size_t)y * (size_t)sz.z + (size_t)z) * (size_t)sz.x + (size_t)x];
  sh->build(*reg_);
  out = sh;
  pos = vec3((float)(lo.x + mn.x), (float)(lo.y + mn.y) + fy, (float)(lo.z + mn.z));
  pcen = P - pos;
  return true;
}

void Bodies::setTurn(Body& b, vec4 q, std::shared_ptr<const BodyShape> shape, vec3 pos, vec3 pcen) {
  vec3 oldMn = b.mn(), oldMx = b.mx();
  b.turned = shape != b.look;
  b.q = b.turned ? q : vec4(0, 0, 0, 1);
  b.shape = std::move(shape);
  b.pos = pos;
  b.pcen = b.turned ? pcen : vec3(0, 0, 0);
  b.simVersion++;
  b.movedSinceRest = true;
  if (onMoved) onMoved(b);
  wakeNear(oldMn - vec3(0.1f, 0.1f, 0.1f), oldMx + vec3(0.1f, 1.1f, 0.1f), b.id);
}

bool Bodies::turnBody(Body& b, vec4 q, bool force) {
  q = qnorm(q);
  const vec3 P = b.pivot();
  std::shared_ptr<const BodyShape> sh;
  vec3 pos, pcen;
  if (qidentity(q, 2e-3f)) {
    // back the way it came loose: its own cells again, on the world's grid
    sh = b.look;
    pcen = b.centre();
    pos = P - pcen;
    pos.x = std::round(pos.x);
    pos.z = std::round(pos.z);
    if (b.state == Body::Held) pos.y = std::round(pos.y);
  } else {
    std::shared_ptr<BodyShape> t;
    if (!turnedShape(*b.look, q, P, t, pos, pcen)) return false;
    sh = t;
  }
  if (!force) {
    bool ok = false;
    for (int lift = 0; lift <= 2 && !ok; lift++)
      if (fitsAll(b, *sh, pos + vec3(0, (float)lift, 0))) {
        pos.y += (float)lift;
        ok = true;
      }
    if (!ok) return false;
  }
  setTurn(b, q, sh, pos, pcen);
  return true;
}

void Bodies::turnHeld(vec4 q, int holder) {
  if (remote) {
    if (holder != 0 || !netHeld_) return;
    NetRequest r;
    r.kind = NetRequest::Turn;
    r.body = netHeld_;
    r.q = q;
    if (onNetRequest) onNetRequest(r);
    return;
  }
  Body* b = find(heldId(holder));
  if (b) turnBody(*b, q);
}

// ------------------------------------------------------------------ queries
void Bodies::collisionBoxesOf(const Body& b, const AABB& area, std::vector<AABB>& out, vec3 at) const {
  const BodyShape& S = *b.shape;
  int x0 = std::max(0, ifloor(area.mn.x - at.x)), x1 = std::min(S.size.x - 1, ifloor(area.mx.x - at.x));
  int y0 = std::max(0, ifloor(area.mn.y - at.y)), y1 = std::min(S.size.y - 1, ifloor(area.mx.y - at.y));
  int z0 = std::max(0, ifloor(area.mn.z - at.z)), z1 = std::min(S.size.z - 1, ifloor(area.mx.z - at.z));
  for (int y = y0; y <= y1; y++)
    for (int z = z0; z <= z1; z++)
      for (int x = x0; x <= x1; x++) {
        uint32_t s = S.cells[S.idx(x, y, z)];
        if (s) cellCollision(*reg_, s, at + vec3((float)x, (float)y, (float)z), out);
      }
}

void Bodies::collisionBoxes(const AABB& area, std::vector<AABB>& out, bool drawn) const {
  for (auto& b : bodies_) {
    if (b->state == Body::Held || b->state == Body::Flying) continue;
    vec3 at = drawn ? b->pos + b->slide : b->pos;
    if (!area.overlaps(AABB{at, at + b->shape->size.f()})) continue;
    collisionBoxesOf(*b, area, out, at);
  }
}

BodyHit Bodies::raycast(vec3 o, vec3 d, float maxDist) const {
  BodyHit best;
  best.t = maxDist;
  d = normalize(d);
  for (auto& bp : bodies_) {
    const Body& b = *bp;
    const BodyShape& S = *b.look;
    float tEnter;
    int fc;
    if (!rayBox(o, d, b.mn() - vec3(0.1f, 0.1f, 0.1f), b.mx() + vec3(0.1f, 0.1f, 0.1f), tEnter, fc)) continue;
    // the ray in body space (the same t: a turn keeps lengths)
    vec3 lo = b.toLocal(o), ld = b.dirToLocal(d);
    if (b.turned && !rayBox(lo, ld, vec3(-0.1f, -0.1f, -0.1f), S.size.f() + vec3(0.1f, 0.1f, 0.1f), tEnter, fc)) continue;
    tEnter = std::max(tEnter, 0.0f);
    if (tEnter > best.t) continue;
    vec3 p = lo + ld * tEnter;
    ivec3 cell(std::clamp(ifloor(p.x), 0, S.size.x - 1), std::clamp(ifloor(p.y), 0, S.size.y - 1), std::clamp(ifloor(p.z), 0, S.size.z - 1));
    ivec3 step(ld.x > 0 ? 1 : -1, ld.y > 0 ? 1 : -1, ld.z > 0 ? 1 : -1);
    vec3 tDelta(std::fabs(1.0f / (ld.x == 0 ? 1e-9f : ld.x)), std::fabs(1.0f / (ld.y == 0 ? 1e-9f : ld.y)), std::fabs(1.0f / (ld.z == 0 ? 1e-9f : ld.z)));
    vec3 tMax;
    for (int a = 0; a < 3; a++) {
      float edge = ld[a] > 0 ? (float)(cell[a] + 1) : (float)cell[a];
      tMax[a] = std::fabs(ld[a]) < 1e-9f ? 1e30f : (edge - lo[a]) / ld[a];
    }
    int guard = 0;
    while (S.inside(cell.x, cell.y, cell.z) && guard++ < 4096) {
      uint32_t s = S.cells[S.idx(cell.x, cell.y, cell.z)];
      float ht;
      int hf, hl;
      bool hb;
      if (s && rayCell(*reg_, s, cell.f(), lo, ld, false, ht, hf, hl, hb) && ht <= best.t) {
        best.hit = true;
        best.body = b.id;
        best.cell = cell;
        best.face = hf;
        best.layer = hl;
        best.t = std::max(0.0f, ht);
        best.point = o + d * best.t;
        break;
      }
      int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
      if (tMax[a] > best.t) break;
      tMax[a] += tDelta[a];
      cell[a] += step[a];
    }
  }
  if (!best.hit) best.t = 0;
  return best;
}

// ------------------------------------------------------------------ editing bodies
void Bodies::replaceShape(Body& b, std::shared_ptr<BodyShape> s, ivec3 shift) {
  vec3 oldMn = b.mn(), oldMx = b.mx();
  s->build(*reg_);
  if (b.turned) {
    // the cells it keeps stay where they are: the turn's centre moves with the new bounds
    vec3 P = b.pivot() + qrot(b.q, s->size.f() * 0.5f - shift.f() - b.centre());
    std::shared_ptr<BodyShape> sh;
    vec3 pos, pcen;
    b.look = s;
    if (turnedShape(*s, b.q, P, sh, pos, pcen)) setTurn(b, b.q, sh, pos, pcen);
    else setTurn(b, vec4(0, 0, 0, 1), s, vec3(std::round(P.x - s->size.x * 0.5f), P.y - s->size.y * 0.5f, std::round(P.z - s->size.z * 0.5f)), s->size.f() * 0.5f);
  } else {
    b.shape = s;
    b.look = s;
    b.pos -= shift.f();
  }
  b.texel = b.texel - shift;
  b.meshVersion++;
  b.simVersion++;
  if (onShapeChanged) onShapeChanged(b);
  wakeNear(oldMn - vec3(0.1f, 0.1f, 0.1f), oldMx + vec3(0.1f, 1.1f, 0.1f), b.id);
}

static void netEdit(Bodies& B, uint8_t kind, const BodyHit& h, uint32_t state) {
  Bodies::NetRequest r;
  r.kind = kind;
  r.body = h.body;
  r.cell = h.cell;
  r.face = (uint8_t)h.face;
  r.layer = (uint8_t)h.layer;
  r.state = state;
  if (B.onNetRequest) B.onNetRequest(r);
}

bool Bodies::place(const BodyHit& h, uint32_t state) {
  if (remote) { netEdit(*this, NetRequest::Place, h, state); return state != 0; }
  Body* b = find(h.body);
  if (!b || !state) return false;
  const BodyShape& S = *b->look;
  ivec3 t = h.cell + DIRS[h.face];
  if (S.inside(t.x, t.y, t.z) && S.cells[S.idx(t.x, t.y, t.z)]) return false;
  // the new cell must not overlap the world or other bodies
  {
    std::vector<AABB> tmp;
    vec3 base = b->toWorld(t.f() + vec3(0.5f, 0.5f, 0.5f)) - vec3(0.5f, 0.5f, 0.5f);  // (turned: about where it lands)
    if (b->turned) tmp.push_back({base + vec3(0.1f, 0.1f, 0.1f), base + vec3(0.9f, 0.9f, 0.9f)});
    else cellCollision(*reg_, state, base, tmp);
    AABB cellBox{base + vec3(0.02f, 0.02f, 0.02f), base + vec3(0.98f, 0.98f, 0.98f)};
    std::vector<AABB> around;
    w_->collisionBoxes(cellBox, around);
    for (auto& ob : bodies_)
      if (ob->id != b->id && cellBox.overlaps(AABB{ob->mn(), ob->mx()})) collisionBoxesOf(*ob, cellBox, around, ob->pos);
    for (auto& x : tmp)
      for (auto& y : around)
        if (x.overlaps(y)) return false;
  }
  ivec3 shift(std::max(0, -t.x), std::max(0, -t.y), std::max(0, -t.z));
  ivec3 ns(std::max(S.size.x, t.x + 1) + shift.x, std::max(S.size.y, t.y + 1) + shift.y, std::max(S.size.z, t.z + 1) + shift.z);
  auto n = std::make_shared<BodyShape>();
  n->size = ns;
  n->cells.assign((size_t)ns.x * ns.y * ns.z, 0u);
  for (int y = 0; y < S.size.y; y++)
    for (int z = 0; z < S.size.z; z++)
      for (int x = 0; x < S.size.x; x++) n->cells[n->idx(x + shift.x, y + shift.y, z + shift.z)] = S.cells[S.idx(x, y, z)];
  ivec3 tl = t + shift;
  n->cells[n->idx(tl.x, tl.y, tl.z)] = state;
  replaceShape(*b, n, shift);
  splitAndWake(*b);
  return true;
}

bool Bodies::addLayer(const BodyHit& h, const Layer& l) {
  if (remote) { netEdit(*this, NetRequest::AddLayer, h, const_cast<Registry*>(reg_)->internLayers(&l, 1)); return true; }
  Body* b = find(h.body);
  if (!b) return false;
  const BodyShape& S = *b->look;
  uint32_t cur = S.at(h.cell.x, h.cell.y, h.cell.z);
  if (!cur) return false;
  Registry& reg = *const_cast<Registry*>(reg_);
  uint32_t ns = reg.fits(cur, l) ? reg.withLayer(cur, l) : 0;  // (the layer budget)
  if (!ns) return false;
  auto n = std::make_shared<BodyShape>(S);
  n->cells[n->idx(h.cell.x, h.cell.y, h.cell.z)] = ns;
  replaceShape(*b, n, ivec3(0, 0, 0));
  splitAndWake(*b);
  return true;
}

bool Bodies::breakCell(const BodyHit& h) {
  if (remote) { netEdit(*this, NetRequest::Break, h, 0); return true; }
  Body* b = find(h.body);
  if (!b) return false;
  const BodyShape& S = *b->look;
  if (!S.at(h.cell.x, h.cell.y, h.cell.z)) return false;
  if (S.count <= 1) { removeBody(b->id); return true; }
  auto n = std::make_shared<BodyShape>(S);
  n->cells[n->idx(h.cell.x, h.cell.y, h.cell.z)] = 0;
  replaceShape(*b, n, ivec3(0, 0, 0));
  splitAndWake(*b);
  return true;
}

bool Bodies::breakBlock(const BodyHit& h) {
  if (remote) { netEdit(*this, NetRequest::BreakBlock, h, 0); return true; }
  Body* b = find(h.body);
  if (!b) return false;
  const BodyShape& S = *b->look;
  uint32_t cur = S.at(h.cell.x, h.cell.y, h.cell.z);
  if (!cur) return false;
  Registry& reg = *const_cast<Registry*>(reg_);
  const BlockState& st = reg.state(cur);
  if (h.layer < 0 || h.layer >= st.n || !st.l[h.layer].xf) return breakCell(h);  // (one cell: all of it)
  Layer L = st.l[h.layer];
  Xform x = reg.xform(L.xf);
  auto n = std::make_shared<BodyShape>(S);
  n->cells[n->idx(h.cell.x, h.cell.y, h.cell.z)] = st.n > 1 ? reg.withoutLayer(cur, h.layer) : 0u;  // (other layers stay)
  ivec3 own = h.cell - ivec3(x.piece[0], x.piece[1], x.piece[2]);
  ivec3 lo, hi;
  reg.blockCells(L, lo, hi);
  for (int pz = lo.z; pz <= hi.z; pz++)
    for (int py = lo.y; py <= hi.y; py++)
      for (int px = lo.x; px <= hi.x; px++) {
        ivec3 c = own + ivec3(px, py, pz);
        if (c == h.cell || !n->inside(c.x, c.y, c.z)) continue;
        uint32_t s = n->cells[n->idx(c.x, c.y, c.z)];
        const BlockState& cs = reg.state(s);
        for (int i = 0; i < cs.n; i++) {
          const Layer& M = cs.l[i];
          if (!M.xf || M.model != L.model || M.rot != L.rot || !M.sameMaterial(L)) continue;
          const Xform& mx = reg.xform(M.xf);
          if (!mx.sameBlock(x) || mx.piece[0] != px || mx.piece[1] != py || mx.piece[2] != pz) continue;
          n->cells[n->idx(c.x, c.y, c.z)] = cs.n > 1 ? reg.withoutLayer(s, i) : 0u;
          break;
        }
      }
  bool any = false;
  for (uint32_t c : n->cells) any = any || c;
  if (!any) { removeBody(b->id); return true; }
  replaceShape(*b, n, ivec3(0, 0, 0));
  splitAndWake(*b);
  return true;
}

bool Bodies::carve(const BodyHit& h, uint32_t cutter) {
  if (remote) { netEdit(*this, NetRequest::Carve, h, cutter); return cutter != 0; }
  Body* b = find(h.body);
  if (!b || !cutter) return false;
  Registry& reg = *const_cast<Registry*>(reg_);
  const BlockState cs = reg.state(cutter);  // (a copy: carving makes states)
  auto n = std::make_shared<BodyShape>(*b->look);
  const ivec3 hi = n->size - ivec3(1, 1, 1);
  auto get = [&](ivec3 p) { return n->at(p.x, p.y, p.z); };
  bool any = false;
  for (int i = 0; i < cs.n; i++) {
    build::Cut c;
    if (!build::layerCut(reg, cs.l[i], h.cell, c)) continue;
    std::vector<std::pair<ivec3, uint32_t>> out;
    if (!build::carveWorld(reg, get, c, ivec3(0, 0, 0), hi, n->cells.size(), out)) continue;
    for (auto& e : out)
      if (n->inside(e.first.x, e.first.y, e.first.z)) {
        n->cells[n->idx(e.first.x, e.first.y, e.first.z)] = e.second;
        any = true;
      }
  }
  if (!any) return false;
  bool left = false;
  for (uint32_t c : n->cells) left = left || c;
  if (!left) { removeBody(b->id); return true; }
  replaceShape(*b, n, ivec3(0, 0, 0));
  splitAndWake(*b);
  return true;
}

// Split a body into its bonded components (after an edit). The biggest keeps the body; the rest become new
// bodies. Every piece is trimmed to its bounding box and woken so it can fall.
void Bodies::splitAndWake(Body& b) {
  const BodyShape& S = *b.look;
  std::vector<int> label(S.cells.size(), -1);
  std::vector<std::vector<ivec3>> comps;
  std::vector<ivec3> stack;
  for (int y = 0; y < S.size.y; y++)
    for (int z = 0; z < S.size.z; z++)
      for (int x = 0; x < S.size.x; x++) {
        size_t i0 = S.idx(x, y, z);
        if (!S.cells[i0] || label[i0] >= 0) continue;
        int c = (int)comps.size();
        comps.emplace_back();
        label[i0] = c;
        stack.push_back({x, y, z});
        while (!stack.empty()) {
          ivec3 p = stack.back();
          stack.pop_back();
          comps[(size_t)c].push_back(p);
          const BlockState& a = reg_->state(S.cells[S.idx(p.x, p.y, p.z)]);
          for (int f = 0; f < 6; f++) {
            ivec3 q = p + DIRS[f];
            if (!S.inside(q.x, q.y, q.z)) continue;
            size_t qi = S.idx(q.x, q.y, q.z);
            if (!S.cells[qi] || label[qi] >= 0) continue;
            if (!bonded(a, reg_->state(S.cells[qi]), f)) continue;
            label[qi] = c;
            stack.push_back(q);
          }
        }
      }
  if (comps.empty()) { removeBody(b.id); return; }
  size_t big = 0;
  for (size_t i = 1; i < comps.size(); i++)
    if (comps[i].size() > comps[big].size()) big = i;
  auto makeShape = [&](const std::vector<ivec3>& cs, ivec3& mn) {
    mn = ivec3(INT_MAX, INT_MAX, INT_MAX);
    ivec3 mx(INT_MIN, INT_MIN, INT_MIN);
    for (auto& p : cs)
      for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], p[a]); mx[a] = std::max(mx[a], p[a]); }
    auto n = std::make_shared<BodyShape>();
    n->size = mx - mn + ivec3(1, 1, 1);
    n->cells.assign((size_t)n->size.x * n->size.y * n->size.z, 0u);
    for (auto& p : cs) {
      ivec3 l = p - mn;
      n->cells[n->idx(l.x, l.y, l.z)] = S.cells[S.idx(p.x, p.y, p.z)];
    }
    return n;
  };
  std::shared_ptr<const BodyShape> keep = b.look;  // S stays valid while we build the pieces
  std::vector<std::pair<std::shared_ptr<BodyShape>, ivec3>> pieces;
  for (size_t i = 0; i < comps.size(); i++) {
    if (i == big) continue;
    ivec3 mn;
    auto n = makeShape(comps[i], mn);
    n->build(*reg_);
    pieces.push_back({n, mn});
  }
  ivec3 mn;
  auto main = makeShape(comps[big], mn);
  vec3 basePos = b.pos;
  ivec3 baseTexel = b.texel;
  uint32_t id = b.id;
  const bool turned = b.turned;
  const vec4 q = b.q;
  const vec3 P = b.pivot(), c = b.centre();
  if (mn != ivec3(0, 0, 0) || main->size != S.size) replaceShape(b, main, ivec3(0, 0, 0) - mn);
  Body* bb = find(id);
  if (bb) wake(*bb);
  for (auto& pc : pieces) {
    uint32_t nid = addBody(pc.first, basePos + pc.second.f(), baseTexel + pc.second);
    Body* nb = find(nid);
    if (turned && nb) {
      // the piece keeps the turn, its cells where they were
      vec3 Pn = P + qrot(q, pc.first->size.f() * 0.5f + pc.second.f() - c);
      std::shared_ptr<BodyShape> sh;
      vec3 pos, pcen;
      if (turnedShape(*pc.first, q, Pn, sh, pos, pcen)) setTurn(*nb, q, sh, pos, pcen);
    }
  }
}

// ------------------------------------------------------------------ meshing
void Bodies::meshPart(const Registry& reg, const BodyShape& s, ivec3 part, MeshData& out) {
  std::vector<uint32_t> cells((size_t)PAD * PAD * PAD, 0u);
  ivec3 o = part * CS;
  for (int y = -1; y <= CS; y++)
    for (int z = -1; z <= CS; z++)
      for (int x = -1; x <= CS; x++) cells[(size_t)pidx(x, y, z)] = s.at(o.x + x, o.y + y, o.z + z);
  meshChunk(reg, cells.data(), out);
  out.cpos = part;
}

// ------------------------------------------------------------------ persistence
void Bodies::writeBody(ByteWriter& w, const Body& b) const {
  const BodyShape& S = *b.look;
  w.f32(b.pos.x); w.f32(b.pos.y); w.f32(b.pos.z);
  w.f32(b.vel.y);
  w.u8(b.state);
  w.i32(b.texel.x); w.i32(b.texel.y); w.i32(b.texel.z);
  w.u8(b.turned ? 1 : 0);
  if (b.turned) {
    w.f32(b.q.x); w.f32(b.q.y); w.f32(b.q.z); w.f32(b.q.w);
    vec3 P = b.pivot();
    w.f32(P.x); w.f32(P.y); w.f32(P.z);
  }
  w.varu((uint64_t)S.size.x); w.varu((uint64_t)S.size.y); w.varu((uint64_t)S.size.z);
  std::unordered_map<uint32_t, uint32_t> pal;
  std::vector<uint32_t> palList;
  for (uint32_t s : S.cells)
    if (pal.emplace(s, (uint32_t)palList.size()).second) palList.push_back(s);
  w.varu(palList.size());
  for (uint32_t s : palList) w_->writeState(w, s);
  // run-length encoded palette indices
  size_t i = 0;
  while (i < S.cells.size()) {
    uint32_t v = pal[S.cells[i]];
    size_t j = i;
    while (j < S.cells.size() && pal[S.cells[j]] == v) j++;
    w.varu(v);
    w.varu(j - i);
    i = j;
  }
}

std::shared_ptr<BodyShape> Bodies::readBody(ByteReader& r, vec3& pos, float& vy, uint8_t& state, ivec3& texel, Turn& turn,
                                            bool withTurn) const {
  pos.x = r.f32(); pos.y = r.f32(); pos.z = r.f32();
  vy = r.f32();
  state = r.u8();
  texel.x = r.i32(); texel.y = r.i32(); texel.z = r.i32();
  turn = Turn();
  if (withTurn && r.u8()) {
    turn.on = true;
    turn.q.x = r.f32(); turn.q.y = r.f32(); turn.q.z = r.f32(); turn.q.w = r.f32();
    turn.pivot.x = r.f32(); turn.pivot.y = r.f32(); turn.pivot.z = r.f32();
    bool ok = std::isfinite(turn.q.x) && std::isfinite(turn.q.y) && std::isfinite(turn.q.z) && std::isfinite(turn.q.w) &&
              std::isfinite(turn.pivot.x) && std::isfinite(turn.pivot.y) && std::isfinite(turn.pivot.z);
    if (!ok) turn = Turn();
    else turn.q = qnorm(turn.q);
  }
  auto sh = std::make_shared<BodyShape>();
  sh->size.x = (int)r.varu(); sh->size.y = (int)r.varu(); sh->size.z = (int)r.varu();
  size_t total = (size_t)sh->size.x * sh->size.y * sh->size.z;
  if (r.err || total == 0 || total > 64u * 1024 * 1024 || sh->size.x <= 0 || sh->size.y <= 0 || sh->size.z <= 0) return nullptr;
  size_t np = (size_t)r.varu();
  if (np > total) return nullptr;
  std::vector<uint32_t> palList;
  for (size_t i = 0; i < np && !r.err; i++) palList.push_back(w_->readState(r));
  sh->cells.assign(total, 0u);
  size_t i = 0;
  while (i < total && !r.err) {
    uint32_t v = (uint32_t)r.varu();
    size_t len = (size_t)r.varu();
    uint32_t s = v < palList.size() ? palList[v] : 0;
    for (size_t j = 0; j < len && i < total; j++) sh->cells[i++] = s;
  }
  if (r.err) return nullptr;
  sh->build(*reg_);
  return sh;
}

std::vector<uint8_t> Bodies::save() const {
  ByteWriter w;
  w.u32(0x44425654);  // "TVBD"
  // 2: bodies can be turned; 3: their blocks can be coloured (only then, so the games before colours read the rest)
  bool painted = false;
  for (auto& bp : bodies_)
    for (uint32_t s : bp->look->cells) {
      const BlockState& st = reg_->state(s);
      for (int i = 0; i < st.n && !painted; i++) painted = st.l[i].painted();
      if (painted) break;
    }
  w.u8(painted ? 3 : 2);
  w.varu(bodies_.size());
  for (auto& bp : bodies_) writeBody(w, *bp);
  return w.buf;
}

void Bodies::load(const std::vector<uint8_t>& data) {
  clear();
  if (data.size() < 5) return;
  ByteReader r(data);
  if (r.u32() != 0x44425654) return;
  int ver = r.u8();
  if (ver < 1 || ver > 3) return;
  size_t n = (size_t)r.varu();
  for (size_t k = 0; k < n && !r.err; k++) {
    vec3 pos;
    float vy;
    uint8_t st;
    ivec3 texel;
    Turn turn;
    auto sh = readBody(r, pos, vy, st, texel, turn, ver >= 2);
    if (!sh) break;
    if (sh->count == 0) continue;
    pos.x = std::round(pos.x);
    pos.z = std::round(pos.z);
    uint32_t id = addBody(sh, pos, texel);
    Body* b = find(id);
    if (turn.on) {
      std::shared_ptr<BodyShape> t;
      vec3 tp, pcen;
      if (turnedShape(*sh, turn.q, turn.pivot, t, tp, pcen)) setTurn(*b, turn.q, t, tp, pcen);
    }
    b->vel = vec3(0, vy, 0);
    b->state = st == Body::Resting ? Body::Resting : Body::Falling;  // (a carried body drops)
  }
}

// ------------------------------------------------------------------ multiplayer
void Bodies::execute(const NetRequest& r, int holder) {
  BodyHit h;
  h.hit = true;
  h.body = r.body;
  h.cell = r.cell;
  h.face = std::min<int>(r.face, 5);
  h.layer = r.layer;
  switch (r.kind) {
    case NetRequest::GrabBody: grabBody(r.body, r.dist, holder); break;
    case NetRequest::GrabWorld: grabWorld(r.cell, r.dist, holder); break;
    case NetRequest::Release: release(holder); break;
    case NetRequest::Place: place(h, r.state); break;
    case NetRequest::AddLayer: if (r.state && reg_->state(r.state).n) addLayer(h, reg_->state(r.state).l[0]); break;
    case NetRequest::Break: breakCell(h); break;
    case NetRequest::BreakBlock: breakBlock(h); break;
    case NetRequest::Carve: carve(h, r.state); break;
    case NetRequest::Push: pushFrom(r.box, r.move); break;
    case NetRequest::Turn: if (heldId(holder) == r.body) turnHeld(r.q, holder); break;
    default: break;
  }
}

void Bodies::netUpsert(uint32_t id, std::shared_ptr<BodyShape> look, vec3 pos, ivec3 texel, uint8_t state, const Turn& t) {
  Body* b = find(id);
  if (!b) {
    addBodyWithId(id, look, pos, texel);
    b = find(id);
  } else {
    b->look = look;
    b->shape = look;
    b->turned = false;
    b->texel = texel;
    b->pos = pos;
    b->meshVersion++;
    if (onShapeChanged) onShapeChanged(*b);
  }
  if (t.on && state == Body::Flying) {
    b->shape = b->look;
    b->turned = true;
    b->q = b->netQ = t.q;
    b->pos = pos;
    b->pcen = t.pivot - pos;
  } else if (t.on) {
    std::shared_ptr<BodyShape> sh;
    vec3 tp, pcen;
    if (turnedShape(*look, t.q, t.pivot, sh, tp, pcen)) setTurn(*b, t.q, sh, pos, t.pivot - pos);
  } else {
    b->q = vec4(0, 0, 0, 1);
    b->pcen = vec3(0, 0, 0);
  }
  if (onMoved) onMoved(*b);
  b->vel = pos;  // the target position (see update)
  b->state = state;
}
void Bodies::netMove(uint32_t id, vec3 pos, uint8_t state, const Turn& t) {
  Body* b = find(id);
  if (!b) return;
  if (state == Body::Flying && t.on) {
    // in the air: its own cells, turned smoothly to what the host sends (see update)
    if (b->state != Body::Flying) {
      b->shape = b->look;
      b->turned = true;
      b->q = t.q;
    }
    b->netQ = t.q;
    b->pcen = t.pivot - pos;
    b->vel = pos;
    b->state = state;
    return;
  }
  bool landed = b->state == Body::Flying;  // (its grid cells are worked out again)
  bool same = !landed && t.on == b->turned && (!t.on || (std::fabs(t.q.x - b->q.x) + std::fabs(t.q.y - b->q.y) + std::fabs(t.q.z - b->q.z) +
                                                  std::fabs(t.q.w - b->q.w) < 1e-5f));
  if (!same) {
    if (t.on) {
      std::shared_ptr<BodyShape> sh;
      vec3 tp, pcen;
      if (turnedShape(*b->look, t.q, t.pivot, sh, tp, pcen)) setTurn(*b, t.q, sh, pos, t.pivot - pos);
    } else {
      setTurn(*b, vec4(0, 0, 0, 1), b->look, pos, vec3(0, 0, 0));
    }
  } else if (t.on) {
    b->pcen = t.pivot - pos;
  }
  b->vel = pos;
  b->state = state;
}
void Bodies::netRemove(uint32_t id) { removeBody(id); }

Bodies::~Bodies() {
  onRemoved = nullptr;
  clear();
}
