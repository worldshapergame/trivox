#include "light/lighting.h"
#include "world/world.h"
#include "phys/bodies.h"
#include "core/jobs.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <climits>

int32_t LightChunk::find(int cell, int face) const {
  uint64_t key = (uint64_t)(cell * 8 + face) << 32;
  auto it = std::lower_bound(lookup.begin(), lookup.end(), key);
  if (it != lookup.end() && (*it >> 32) == (key >> 32)) return (int32_t)(*it & 0xffffffffu);
  return -1;
}

static inline uint32_t encodeLight(vec3 L) {
  auto e = [](float v) { return (uint32_t)std::clamp((int)std::lround(std::sqrt(std::max(0.0f, v) * 0.25f) * 255.0f), 0, 255); };
  return e(L.x) | (e(L.y) << 8) | (e(L.z) << 16) | 0xff000000u;
}
static inline vec3 decodeLight(uint32_t c) {
  auto d = [](uint32_t v) { float x = (v & 255) / 255.0f; return x * x * 4.0f; };
  return vec3(d(c), d(c >> 8), d(c >> 16));
}

// ---------------------------------------------------------------------------------------- tracer
struct Tracer {
  World* w;
  const Registry& reg;
  Lighting* L;
  std::unordered_map<ivec3, World::ChunkPtr, IVec3Hash> cache;
  std::unordered_map<uint64_t, int> tops;
  ivec3 lastCP{INT_MIN, 0, 0};
  Chunk* lastC = nullptr;
  uint64_t steps = 0;

  Tracer(World* w_, Lighting* l) : w(w_), reg(w_->reg()), L(l) {}

  Chunk* chunkAt(ivec3 cp) {
    if (cp == lastCP) return lastC;
    auto it = cache.find(cp);
    Chunk* c = nullptr;
    if (it != cache.end()) c = it->second.get();
    else {
      auto p = w->chunk(cp);
      if (p && p->stage.load(std::memory_order_acquire) != ChunkStage::Ready) p.reset();
      c = p.get();
      cache.emplace(cp, std::move(p));
    }
    lastCP = cp;
    lastC = c;
    return c;
  }
  int top(int cx, int cz) {
    uint64_t k = ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cz;
    auto it = tops.find(k);
    if (it != tops.end()) return it->second;
    int t = w->columnTop(cx, cz);
    tops[k] = t;
    return t;
  }
  bool occ(ivec3 c) {
    Chunk* ch = chunkAt(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
    if (!ch) return false;
    return ch->occluded(cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1)));
  }
  uint32_t stateAt(ivec3 c) {
    Chunk* ch = chunkAt(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
    if (!ch) return 0;
    std::lock_guard<std::mutex> l(ch->mu);
    return ch->get(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1));
  }
  // exact test of a cell that has light-blocking geometry (full cubes need none)
  bool cellHit(ivec3 c, vec3 o, vec3 d, float tMin, float maxT, int& face) {
    Chunk* ch = chunkAt(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
    if (!ch) return false;
    uint32_t s;
    {
      std::lock_guard<std::mutex> l(ch->mu);
      s = ch->get(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1));
    }
    float t;
    if (!s || !rayCellLight(reg, s, c.f(), o, d, tMin, t, face)) return false;
    return t <= maxT;
  }
  bool isFull(ivec3 c) {
    Chunk* ch = chunkAt(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
    return ch && ch->occludedFull(cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1)));
  }

  // rigid bodies near the job (their cells are not in the world): exact cell shapes in body space
  const std::vector<LightBody>* bodies = nullptr;
  bool traceBodies(vec3 o, vec3 d, float maxT, float& tOut) {
    float best = maxT;
    bool hit = false;
    for (const LightBody& b : *bodies) {
      const BodyShape& S = *b.shape;
      float te;
      int fc;
      if (!rayBox(o, d, b.pos, b.pos + S.size.f(), te, fc) || te > best) continue;
      vec3 lo = o - b.pos;
      float t0 = std::max(te, 0.0f);
      vec3 q = lo + d * (t0 + 1e-4f);
      ivec3 cell(std::min(S.size.x - 1, std::max(0, ifloor(q.x))), std::min(S.size.y - 1, std::max(0, ifloor(q.y))),
                 std::min(S.size.z - 1, std::max(0, ifloor(q.z))));
      ivec3 step(d.x > 0 ? 1 : -1, d.y > 0 ? 1 : -1, d.z > 0 ? 1 : -1);
      vec3 tMax;
      for (int a = 0; a < 3; a++) {
        if (std::fabs(d[a]) < 1e-9f) { tMax[a] = 1e30f; continue; }
        float edge = (float)(cell[a] + (step[a] > 0 ? 1 : 0));
        tMax[a] = (edge - lo[a]) / d[a];
      }
      vec3 tDelta(std::fabs(1.0f / (d.x == 0 ? 1e-9f : d.x)), std::fabs(1.0f / (d.y == 0 ? 1e-9f : d.y)), std::fabs(1.0f / (d.z == 0 ? 1e-9f : d.z)));
      for (int i = 0; i < 4096; i++) {
        uint32_t s = S.cells[S.idx(cell.x, cell.y, cell.z)];
        float th;
        int hf;
        if (s && rayCellLight(reg, s, cell.f(), lo, d, 1e-3f, th, hf)) {
          if (th < best) { best = th; hit = true; }
          break;
        }
        int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
        if (tMax[a] > best) break;
        cell[a] += step[a];
        tMax[a] += tDelta[a];
        if (cell[a] < 0 || cell[a] >= S.size[a]) break;
        steps++;
      }
    }
    if (hit) tOut = best;
    return hit;
  }

  // Voxel DDA against the exact shapes of the cells it passes (full cubes directly, shaped cells by their
  // boxes and polygons, the start cell included) and against nearby rigid bodies. Returns true if light is
  // blocked before maxT. With escape=true, a ray going upward stops (no hit) once above the column's highest
  // occluder. hitBody is set when the blocker is a rigid body (hitCell/hitFace are then not filled).
  bool trace(vec3 o, vec3 d, float maxT, ivec3* hitCell = nullptr, int* hitFace = nullptr, bool escape = true, bool* hitBody = nullptr) {
    float tb = maxT;
    bool bodyHit = false;
    if (bodies && !bodies->empty()) {
      float t;
      if (traceBodies(o, d, maxT, t)) { tb = t; bodyHit = true; }
    }
    if (hitBody) *hitBody = false;
    if (traceWorld(o, d, tb, hitCell, hitFace, escape)) return true;
    if (bodyHit && hitBody) *hitBody = true;
    return bodyHit;
  }

  bool traceWorld(vec3 o, vec3 d, float maxT, ivec3* hitCell, int* hitFace, bool escape) {
    ivec3 cell(ifloor(o.x), ifloor(o.y), ifloor(o.z));
    // the start cell's own shape (concave models, other layers sharing the cell)
    if (occ(cell)) {
      int hf = 2;
      if (isFull(cell) || cellHit(cell, o, d, 1e-3f, maxT, hf)) {
        if (hitCell) *hitCell = cell;
        if (hitFace) *hitFace = hf;
        return true;
      }
    }
    ivec3 step(d.x > 0 ? 1 : -1, d.y > 0 ? 1 : -1, d.z > 0 ? 1 : -1);
    vec3 tDelta(std::fabs(1.0f / (d.x == 0 ? 1e-9f : d.x)), std::fabs(1.0f / (d.y == 0 ? 1e-9f : d.y)), std::fabs(1.0f / (d.z == 0 ? 1e-9f : d.z)));
    vec3 tMax;
    for (int a = 0; a < 3; a++) {
      float fr = o[a] - std::floor(o[a]);
      tMax[a] = (step[a] > 0 ? (1 - fr) : fr) * tDelta[a];
    }
    int colX = INT_MIN, colZ = INT_MIN, colTop = INT_MIN;
    for (int i = 0; i < 512; i++) {
      int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
      float t = tMax[a];
      if (t > maxT) return false;
      cell[a] += step[a];
      tMax[a] += tDelta[a];
      steps++;
      if (escape && d.y > 0) {
        int cx = cell.x >> CS_BITS, cz = cell.z >> CS_BITS;
        if (cx != colX || cz != colZ) { colX = cx; colZ = cz; colTop = top(cx, cz); }
        if (cell.y > colTop) {
          // also need the neighbouring columns the ray might still cross: cheap check of remaining height
          if (d.y > 0.2f || cell.y > colTop + 8) return false;
        }
      }
      if (!occ(cell)) continue;
      int hf = a * 2 + (step[a] > 0 ? 1 : 0);
      if (isFull(cell) || cellHit(cell, o, d, 0.0f, maxT, hf)) {
        if (hitCell) *hitCell = cell;
        if (hitFace) *hitFace = hf;
        return true;
      }
    }
    return false;
  }
};

namespace {
struct Emitter { vec3 pos; vec3 em; };

vec3 cosineSample(vec3 n, Rng& rng) {
  float u1 = rng.nextf(), u2 = rng.nextf();
  float r = std::sqrt(u1), phi = 2 * PI * u2;
  vec3 t = std::fabs(n.y) < 0.9f ? normalize(cross(n, vec3(0, 1, 0))) : normalize(cross(n, vec3(1, 0, 0)));
  vec3 b = cross(n, t);
  return normalize(t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + n * std::sqrt(std::max(0.0f, 1 - u1)));
}
}  // namespace

// ---------------------------------------------------------------------------------------- Lighting
void Lighting::init(World* w, Renderer* r) {
  world_ = w;
  ren_ = r;
  clear();
}
void Lighting::clear() {
  std::unique_lock<std::shared_mutex> lk(mu_);
  chunks_.clear();
  parts_.clear();
}
void Lighting::setMode(int m) {
  if (m == mode_) return;
  mode_ = m;
  stamp_++;
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (auto& kv : chunks_) { kv.second->converged = false; kv.second->passes = 0; }
}

std::shared_ptr<LightChunk> Lighting::get(ivec3 c) const {
  std::shared_lock<std::shared_mutex> lk(mu_);
  auto it = chunks_.find(c);
  return it == chunks_.end() ? nullptr : it->second;
}

std::shared_ptr<LightChunk> Lighting::makeLC(const MeshData& md, int lightBase, std::shared_ptr<LightChunk> old) {
  auto lc = std::make_shared<LightChunk>();
  lc->cpos = md.cpos;
  lc->origin = (md.cpos * CS).f();
  lc->faces = md.faces;
  lc->lookup = md.lookup;
  lc->lightBase = lightBase;
  size_t n = lc->faces.size();
  lc->enc.reset(new std::atomic<uint32_t>[n ? n : 1]);
  lc->acc.assign(n, vec3(0, 0, 0));
  lc->samples.assign(n, 0);
  // initial values: carry over light from the previous mesh (no flashing on edits)
  std::vector<uint32_t> init(n, encodeLight(vec3(0.35f, 0.38f, 0.45f) * exposureAmbient));
  if (old) {
    for (auto key : lc->lookup) {
      int cell = (int)(key >> 35), face = (int)((key >> 32) & 7);
      uint32_t ni = (uint32_t)(key & 0xffffffffu);
      int32_t oi = old->find(cell, face);
      if (oi >= 0 && ni < n) init[ni] = old->enc[(size_t)oi].load(std::memory_order_relaxed);
    }
  } else {
    // new chunk: borrow a neighbour's typical level if available (avoids dark flashes when streaming)
    for (int f = 0; f < 6; f++) {
      auto nb = get(md.cpos + DIRS[f]);
      if (nb && !nb->faces.empty() && nb->passes > 0) {
        uint32_t v = nb->enc[nb->faces.size() / 2].load(std::memory_order_relaxed);
        std::fill(init.begin(), init.end(), v);
        break;
      }
    }
  }
  for (size_t i = 0; i < n; i++) {
    lc->enc[i].store(init[i], std::memory_order_relaxed);
    lc->acc[i] = decodeLight(init[i]);
  }
  if (old && old->passes > 0) {
    lc->passes = 1;
    for (auto& s : lc->samples) s = 1;
  }
  if (lightBase >= 0 && n) ren_->light.upload(lightBase, init.data(), (int)n);
  return lc;
}

void Lighting::onChunkMeshed(const MeshData& md, int lightBase) {
  auto lc = makeLC(md, lightBase, get(md.cpos));
  std::unique_lock<std::shared_mutex> lk(mu_);
  chunks_[md.cpos] = lc;
}

void Lighting::onPartMeshed(uint64_t key, const MeshData& md, int lightBase, vec3 origin) {
  std::shared_ptr<LightChunk> old;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    auto it = parts_.find(key);
    if (it != parts_.end()) old = it->second;
  }
  auto lc = makeLC(md, lightBase, old);
  lc->origin = origin;
  lc->body = true;
  lc->cpos = ivec3(INT_MIN, INT_MIN, INT_MIN);
  std::unique_lock<std::shared_mutex> lk(mu_);
  parts_[key] = lc;
}
void Lighting::onPartRemoved(uint64_t key) {
  std::unique_lock<std::shared_mutex> lk(mu_);
  parts_.erase(key);
}
void Lighting::onPartMoved(uint64_t key, vec3 origin) {
  std::shared_lock<std::shared_mutex> lk(mu_);
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  it->second->origin = origin;  // read by the next job (a running job uses the old origin)
  it->second->converged = false;
  it->second->passes = std::min(it->second->passes, 1);
}

void Lighting::setBodies(std::vector<LightBody> b) {
  auto p = std::make_shared<const std::vector<LightBody>>(std::move(b));
  std::unique_lock<std::shared_mutex> lk(mu_);
  bodies_ = std::move(p);
}

void Lighting::onRegionChanged(vec3 mn, vec3 mx) {
  ivec3 c0(ifloor(mn.x - 2) >> CS_BITS, ifloor(mn.y - 2) >> CS_BITS, ifloor(mn.z - 2) >> CS_BITS);
  ivec3 c1(ifloor(mx.x + 2) >> CS_BITS, ifloor(mx.y + 2) >> CS_BITS, ifloor(mx.z + 2) >> CS_BITS);
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (int z = c0.z; z <= c1.z; z++)
    for (int y = c0.y - 1; y <= c1.y; y++)  // shadows fall below
      for (int x = c0.x; x <= c1.x; x++) {
        auto it = chunks_.find(ivec3(x, y, z));
        if (it == chunks_.end()) continue;
        LightChunk& lc = *it->second;
        lc.converged = false;
        lc.passes = std::min(lc.passes, 1);
        if (!lc.busy.load()) for (auto& s : lc.samples) s = std::min<uint16_t>(s, 1);
      }
}

void Lighting::onChunkRemoved(ivec3 c) {
  std::unique_lock<std::shared_mutex> lk(mu_);
  chunks_.erase(c);
}

void Lighting::onBlockChanged(ivec3 p) {
  ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (int dz = -1; dz <= 1; dz++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        auto it = chunks_.find(c + ivec3(dx, dy, dz));
        if (it == chunks_.end()) continue;
        LightChunk& lc = *it->second;
        lc.converged = false;
        lc.passes = std::min(lc.passes, 1);
        // the job owns samples while busy; it re-checks converged afterwards
        if (!lc.busy.load()) for (auto& s : lc.samples) s = std::min<uint16_t>(s, 1);
      }
}

void Lighting::runJob(std::shared_ptr<LightChunk> lc, int pass, SkyState sky, int mode) {
  Tracer tr(world_, this);
  std::shared_ptr<const std::vector<LightBody>> allBodies;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    allBodies = bodies_;
  }
  std::vector<LightBody> near;
  if (allBodies) {
    vec3 c0 = lc->origin - vec3(64, 64, 64), c1 = lc->origin + vec3(CS + 64, CS + 64, CS + 64);
    for (const LightBody& b : *allBodies) {
      vec3 bmx = b.pos + b.shape->size.f();
      if (bmx.x < c0.x || b.pos.x > c1.x || bmx.y < c0.y || b.pos.y > c1.y || bmx.z < c0.z || b.pos.z > c1.z) continue;
      near.push_back(b);
    }
  }
  tr.bodies = &near;
  const Registry& reg = world_->reg();
  vec3 origin = lc->origin;
  ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
  // gather emitters around this chunk
  std::vector<Emitter> ems;
  const float R = 28.0f;
  for (int dz = -1; dz <= 1; dz++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        ivec3 cp = ccen + ivec3(dx, dy, dz);
        Chunk* ch = tr.chunkAt(cp);
        if (!ch) continue;
        std::lock_guard<std::mutex> l(ch->mu);
        for (uint16_t i : ch->emitters) {
          int x = i & (CS - 1), z = (i >> CS_BITS) & (CS - 1), y = i >> (2 * CS_BITS);
          uint32_t s = ch->blocks.get(i);
          const BlockState& st = reg.state(s);
          if (!(st.flags & SF_EMISSIVE)) continue;
          ems.push_back({(cp * CS).f() + vec3(x + 0.5f, y + 0.5f, z + 0.5f), st.emission});
        }
      }
  const bool pt = mode == 1;
  int target = pt ? (quality_ == 0 ? 10 : quality_ == 1 ? 28 : 72) : 1;
  size_t n = lc->faces.size();
  Rng rng(mix64(((uint64_t)(uint32_t)ccen.x * 73856093u) ^ ((uint64_t)(uint32_t)ccen.y * 19349663u) ^
                ((uint64_t)(uint32_t)ccen.z * 83492791u) ^ ((uint64_t)pass << 40) ^ (uint64_t)(uintptr_t)lc.get()));
  vec3 sunDir = sky.sunDir;
  bool sunUp = (sky.sunColor.x + sky.sunColor.y + sky.sunColor.z) > 0.01f;
  // fixed sky directions over the upper hemisphere and the horizon (zenith + 3 rings), for the shadows-mode
  // ambient estimate; each face uses those in front of it, cosine weighted
  static vec3 kSkyDirs[13];
  static bool kSkyInit = false;
  if (!kSkyInit) {
    kSkyDirs[0] = vec3(0, 1, 0);
    const float elev[3] = {1.2f, 0.7f, 0.2f};
    for (int r = 0; r < 3; r++)
      for (int a = 0; a < 4; a++) {
        float az = (a + (r & 1) * 0.5f) * 1.5707963f;
        kSkyDirs[1 + r * 4 + a] = vec3(std::cos(elev[r]) * std::cos(az), std::sin(elev[r]), std::cos(elev[r]) * std::sin(az));
      }
    kSkyInit = true;
  }
  for (size_t i = 0; i < n; i++) {
    const LightFace& f = lc->faces[i];
    vec3 nrm = normalize(vec3(f.nx, f.ny, f.nz));
    vec3 centre = origin + vec3(f.x, f.y, f.z) / 16.0f + nrm * (f.kind != 0 ? 0.05f : 0.02f);
    vec3 tu = vec3(f.u[0], f.u[1], f.u[2]) / 16.0f, tv = vec3(f.v[0], f.v[1], f.v[2]) / 16.0f;
    // the texel stands for the whole face: path tracing samples a random point of it each pass, shadows mode
    // averages four fixed points (one per quadrant), so a thin post standing on a face only darkens its share
    vec3 pts[4];
    int np = pt ? 1 : 4;
    if (pt) pts[0] = centre + tu * (rng.nextf() * 2 - 1) + tv * (rng.nextf() * 2 - 1);
    else
      for (int k = 0; k < 4; k++) pts[k] = centre + tu * ((k & 1) ? 0.5f : -0.5f) + tv * ((k & 2) ? 0.5f : -0.5f);
    vec3 p = pts[0];
    vec3 Lsum(0, 0, 0);
    // --- sun / moon
    float cs = dot(nrm, sunDir);
    if (sunUp && cs > 0) {
      vec3 d = sunDir;
      if (pt) {
        d = normalize(sunDir + vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) * 0.06f);
        cs = std::max(0.0f, dot(nrm, d));
      }
      int lit = 0;
      for (int k = 0; k < np; k++) lit += !tr.trace(pts[k], d, 220.0f);
      Lsum += sky.sunColor * (cs * lit / (float)np);
    }
    // --- sky + bounce
    if (!pt || pass == 0) {
      // shadows mode / first PT pass: fixed sky rays in front of the face (ambient occlusion + sky light);
      // occluded directions still return a little bounced light so overhangs are dim, never pitch black
      float vis = 0, wsum = 0;
      int si = 0;
      for (const vec3& sd : kSkyDirs) {
        float c = dot(sd, nrm);
        if (c <= 0.05f) continue;
        float wgt = c * (0.6f + 0.4f * sd.y);
        wsum += wgt;
        if (!tr.trace(pts[(si++) % np], sd, 28.0f)) vis += wgt;
      }
      if (wsum > 0) vis /= wsum;
      else vis = 0;
      if (nrm.y < -0.5f) vis *= 0.5f;  // undersides only see light bounced off the ground
      Lsum += sky.ambient * (0.08f + 0.92f * vis) * exposureAmbient;
    } else {
      vec3 d = cosineSample(nrm, rng);
      ivec3 hc;
      int hf = 0;
      bool onBody = false;
      if (!tr.trace(p, d, 56.0f, &hc, &hf, true, &onBody)) {
        // escaped: sky radiance (dimmer toward the horizon / below)
        vec3 sc = sky.skyColor(d);
        vec3 lin(sc.x * sc.x, sc.y * sc.y, sc.z * sc.z);
        float horizon = d.y < 0 ? 0.25f : 1.0f;
        Lsum += lin * (1.6f * horizon) * exposureAmbient * (0.15f + 0.85f * sky.daylight) + vec3(0.004f, 0.005f, 0.008f);
      } else if (onBody) {
        Lsum += sky.ambient * 0.12f;  // bounce off a rigid body: rough estimate
      } else {
        uint32_t hs = tr.stateAt(hc);
        vec3 alb = hs ? reg.state(hs).albedo : vec3(0.3f, 0.3f, 0.3f);
        ivec3 hcp(hc.x >> CS_BITS, hc.y >> CS_BITS, hc.z >> CS_BITS);
        vec3 Lh;
        std::shared_ptr<LightChunk> other = (!lc->body && hcp == lc->cpos) ? lc : get(hcp);
        int32_t li = other ? other->find(cidx(hc.x & (CS - 1), hc.y & (CS - 1), hc.z & (CS - 1)), hf) : -1;
        if (li >= 0) Lh = decodeLight(other->enc[(size_t)li].load(std::memory_order_relaxed));
        else Lh = sky.ambient * 0.15f;
        Lsum += alb * Lh;
      }
    }
    // --- emitters (direct, shadowed)
    int ei = 0;
    for (const Emitter& e : ems) {
      vec3 pe = pts[(ei++) % np];
      vec3 tp = e.pos;
      if (pt) tp += vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) * 0.8f;
      vec3 v = tp - pe;
      float d2 = dot(v, v);
      if (d2 > R * R || d2 < 1e-4f) continue;
      float d = std::sqrt(d2);
      vec3 l = v / d;
      float c = dot(nrm, l);
      if (c <= 0) continue;
      float fall = 1.0f - d2 / (R * R);
      float att = 9.0f / (1.0f + d2) * fall * fall;
      vec3 contrib = e.em * (c * att);
      if (contrib.x + contrib.y + contrib.z < 0.01f) continue;
      // shadow ray: stop half a voxel before the emitter cell
      if (d > 0.9f && tr.trace(pe, l, d - 0.7f, nullptr, nullptr, false)) continue;
      Lsum += contrib;
    }
    // --- accumulate
    vec3 out;
    if (!pt) out = Lsum;
    else {
      uint16_t s = lc->samples[i];
      float wNew = pass == 0 ? 2.0f : 1.0f;
      out = (lc->acc[i] * (float)s + Lsum * wNew) / ((float)s + wNew);
      lc->samples[i] = (uint16_t)std::min<int>(s + (int)wNew, 4000);
    }
    lc->acc[i] = out;
    lc->enc[i].store(encodeLight(out), std::memory_order_relaxed);
  }
  rays_ += tr.steps / 8 + 1;
  lc->passes = pass + 1;
  if (!pt || lc->passes >= target) lc->converged = true;
  lc->uploadPending.store(true, std::memory_order_release);
  lc->busy.store(false, std::memory_order_release);
  running_--;
}

void Lighting::update(vec3 cam, const SkyState& sky) {
  if (!world_) return;
  // environment change (sun moved / day-night) -> everything needs another look
  if (lastDaylight_ < 0 || length(sky.sunDir - lastSun_) > 0.05f || std::fabs(sky.daylight - lastDaylight_) > 0.05f) {
    lastSun_ = sky.sunDir;
    lastDaylight_ = sky.daylight;
    stamp_++;
  }
  // uploads
  std::vector<std::shared_ptr<LightChunk>> list;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    list.reserve(chunks_.size() + parts_.size());
    for (auto& kv : chunks_) list.push_back(kv.second);
    for (auto& kv : parts_) list.push_back(kv.second);
  }
  std::vector<uint32_t> buf;
  int conv = 0;
  for (auto& lc : list) {
    if (lc->uploadPending.load(std::memory_order_acquire)) {
      lc->uploadPending = false;
      size_t n = lc->faces.size();
      buf.resize(n);
      for (size_t i = 0; i < n; i++) buf[i] = lc->enc[i].load(std::memory_order_relaxed);
      if (lc->lightBase >= 0 && n) ren_->light.upload(lc->lightBase, buf.data(), (int)n);
    }
    if (lc->converged && lc->sceneStamp == stamp_) conv++;
  }
  stats.chunks = (int)list.size();
  stats.converged = conv;
  // schedule nearest work
  int maxJobs = std::max(1, g_jobs.threadCount() - 1);
  if (running_ >= maxJobs) return;
  struct Cand { float d; std::shared_ptr<LightChunk> lc; };
  std::vector<Cand> cands;
  for (auto& lc : list) {
    if (lc->busy.load() || lc->faces.empty()) continue;
    bool stale = lc->sceneStamp != stamp_;
    if (lc->converged && !stale) continue;
    vec3 c = lc->origin + vec3(CS / 2, CS / 2, CS / 2);
    float d = length(c - cam);
    if (stale && lc->converged) d += 40;  // re-lighting for sun movement is less urgent than new chunks
    cands.push_back({d, lc});
  }
  int slots = maxJobs - running_;
  if ((int)cands.size() > slots)
    std::partial_sort(cands.begin(), cands.begin() + slots, cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
  else std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
  for (int i = 0; i < slots && i < (int)cands.size(); i++) {
    auto lc = cands[(size_t)i].lc;
    if (lc->sceneStamp != stamp_) {
      // environment changed: restart accumulation but keep the current estimate as a starting point
      lc->sceneStamp = stamp_;
      lc->converged = false;
      lc->passes = std::min(lc->passes, 1);
      for (auto& s : lc->samples) s = std::min<uint16_t>(s, 2);
    }
    lc->busy = true;
    running_++;
    int pass = lc->passes;
    int mode = mode_;
    SkyState sk = sky;
    g_jobs.submit([this, lc, pass, sk, mode] { runJob(lc, pass, sk, mode); }, 30 + (int)(cands[(size_t)i].d / 16));
  }
  double now = nowSeconds();
  if (now - rayClock_ > 1.0) {
    stats.raysPerSec = (double)rays_.exchange(0) / (now - rayClock_);
    rayClock_ = now;
  }
  stats.jobs = running_;
}
