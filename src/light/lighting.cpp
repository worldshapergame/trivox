#include "light/lighting.h"
#include "gfx/occlusion.h"
#include "world/world.h"
#include "phys/bodies.h"
#include "core/jobs.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <array>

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

struct Emitter { vec3 pos; vec3 em; };
namespace {

vec3 cosineSample(vec3 n, Rng& rng) {
  float u1 = rng.nextf(), u2 = rng.nextf();
  float r = std::sqrt(u1), phi = 2 * PI * u2;
  vec3 t = std::fabs(n.y) < 0.9f ? normalize(cross(n, vec3(0, 1, 0))) : normalize(cross(n, vec3(1, 0, 0)));
  vec3 b = cross(n, t);
  return normalize(t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + n * std::sqrt(std::max(0.0f, 1 - u1)));
}
}  // namespace

// ---------------------------------------------------------------------------------------- Lighting
namespace {
// directions a face can be seen from (bits +x -x +y -y +z -z); polygons are drawn two sided
uint8_t faceDirs(const LightFace& f) {
  if (f.kind >= 2) return 0x3f;
  uint8_t b = 0;
  if (f.nx > 1) b |= 1;
  if (f.nx < -1) b |= 2;
  if (f.ny > 1) b |= 4;
  if (f.ny < -1) b |= 8;
  if (f.nz > 1) b |= 16;
  if (f.nz < -1) b |= 32;
  return b ? b : 0x3f;
}
constexpr long kUploadBudget = 98304;  // light texels uploaded per frame at most (~384 KB)
constexpr long long kRaiseBudget = 262144;  // detail texels newly given out per balance tick
}  // namespace

void Lighting::init(World* w, Renderer* r) {
  world_ = w;
  ren_ = r;
  clear();
}
void Lighting::clear() {
  std::unique_lock<std::shared_mutex> lk(mu_);
  for (auto& kv : chunks_) releaseDetail(*kv.second);
  for (auto& kv : parts_) releaseDetail(*kv.second);
  chunks_.clear();
  parts_.clear();
  std::lock_guard<std::mutex> l(emMu_);
  emCache_.clear();
}

void Lighting::releaseDetail(LightChunk& lc) {
  if (lc.detailBase >= 0 && ren_) ren_->light.free(lc.detailBase, (int)(lc.faces.size() * (size_t)(lc.sub * lc.sub)));
  lc.detailBase = -1;
}

void Lighting::pushDetail(const LightChunk& lc) {
  if (!ren_) return;
  int base = lc.sub > 1 ? lc.detailBase : -1, sub = base >= 0 ? lc.sub : 1;
  if (lc.body) ren_->setPartLightDetail(lc.partKey, base, sub);
  else ren_->setLightDetail(lc.cpos, base, sub);
}

// Change a chunk's light detail (main thread, chunk not busy). Coarser: the old texels are merged (their
// samples add up, nothing is traced again). Finer: each new texel starts from the old one under it and is
// refined by the next sweeps. The picture never flashes.
void Lighting::applySub(LightChunk& lc, int ns) {
  size_t n = lc.faces.size();
  int os = lc.sub;
  if (ns == os || n == 0) return;
  size_t nss = (size_t)(ns * ns), oss = (size_t)(os * os);
  int newBase = -1;
  if (ns > 1) {
    newBase = ren_->light.alloc((int)(n * nss));
    if (newBase < 0) return;  // atlas full: keep what it has
  }
  const bool pt = mode_ == 1;
  std::vector<vec3> acc(n * nss);
  std::vector<uint16_t> smp(n * nss);
  for (size_t i = 0; i < n; i++)
    for (size_t k = 0; k < nss; k++) {
      int sx = (int)(k % (size_t)ns), sy = (int)(k / (size_t)ns);
      size_t d = i * nss + k;
      if (ns < os) {
        vec3 sum(0, 0, 0);
        int cnt = 0, ssum = 0;
        bool all = true;
        for (size_t ok = 0; ok < oss; ok++) {
          int ox = (int)(ok % (size_t)os), oy = (int)(ok / (size_t)os);
          if (((2 * ox + 1) * ns) / (2 * os) != sx || ((2 * oy + 1) * ns) / (2 * os) != sy) continue;
          sum += lc.acc[i * oss + ok];
          cnt++;
          ssum += lc.samples[i * oss + ok];
          all = all && lc.samples[i * oss + ok] > 0;
        }
        acc[d] = cnt ? sum / (float)cnt : decodeLight(lc.enc[i].load(std::memory_order_relaxed));
        smp[d] = (uint16_t)(pt ? std::min(ssum, 4000) : (cnt && all ? 1 : 0));
      } else {
        size_t ok = (size_t)(((2 * sy + 1) * os) / (2 * ns)) * (size_t)os + (size_t)(((2 * sx + 1) * os) / (2 * ns));
        acc[d] = lc.acc[i * oss + ok];
        smp[d] = (uint16_t)std::min<int>(lc.samples[i * oss + ok], keep(2));
      }
    }
  releaseDetail(lc);
  lc.acc = std::move(acc);
  lc.samples = std::move(smp);
  lc.sub = ns;
  lc.detailBase = newBase;
  if (ns > 1) {
    lc.encD.reset(new std::atomic<uint32_t>[n * nss]);
    std::vector<uint32_t> d(n * nss);
    for (size_t k = 0; k < n * nss; k++) {
      d[k] = encodeLight(lc.acc[k]);
      lc.encD[k].store(d[k], std::memory_order_relaxed);
    }
    ren_->light.upload(newBase, d.data(), (int)d.size());
    uploaded_ += d.size();
  } else {
    lc.encD.reset();
  }
  lc.cursor = 0;
  lc.converged = false;
  pushDetail(lc);
}

// Hand out light detail: what is in view first, nearest first, within the atlas budget, and never finer than
// about 4 pixels per light texel on screen. Out of view chunks keep what they have while there is room.
void Lighting::balanceDetail(const std::vector<std::shared_ptr<LightChunk>>& list, const Camera& cam) {
  struct E { float d; LightChunk* lc; bool vis; int cap; long long seen, hidden; };
  std::vector<E> es;
  es.reserve(list.size());
  long long held = 0, heldNow = 0;
  float focal = (float)cam.h * 0.5f / std::tan(cam.fovDeg * PI / 360.0f);
  for (auto& lc : list) {
    if (lc->faces.empty()) continue;
    if (lc->detailBase >= 0) held += (long long)lc->faces.size() * lc->sub * lc->sub;
    E e{lc->dist, lc.get(), true, 8, 0, 0};
    uint8_t v = 0x3f;
    if (cull_) {
      e.vis = lc->inView;
      e.cap = std::clamp((int)(focal / std::max(lc->dist, 1.0f) / 4.0f), 1, 8);
      v = lc->view.load(std::memory_order_relaxed);
    } else {
      e.cap = lc->dist <= 96.0f ? 8 : 1;
    }
    for (int b = 1; b < 64; b++) {
      if (!lc->dirCount[b]) continue;
      if (b & v) e.seen += lc->dirCount[b];
      else e.hidden += lc->dirCount[b];
    }
    es.push_back(e);
  }
  std::sort(es.begin(), es.end(), [](const E& a, const E& b) { return a.vis != b.vis ? a.vis : a.d < b.d; });
  // Auto: the largest N whose extra work for what is in view (the faces that can be seen get N x N texels;
  // hidden ones and the plain light cost the same at any N) the device gets through in about 3 s at its
  // measured rate. Fewer faces in view -> more detail for each.
  if (auto_) {
    const double rate = evalRate_ > 0 ? evalRate_ : 30000.0, goal = 3.0;  // seconds to light the view in detail
    auto secs = [&](int N) {
      double texels = 0;
      for (const E& e : es) {
        if (!e.vis) break;
        int m = std::min(N, e.cap);
        texels += (double)e.seen * (m * m - 1);
      }
      return texels * target() / rate;
    };
    int best = 1;
    for (int N = 8; N > 1; N--)
      if (secs(N) <= goal * 0.8) { best = N; break; }
    if (best > autoN_) {
      if (++autoUp_ >= 3) { autoN_ = best; autoUp_ = 0; }  // raise after ~0.75 s with room to spare
    } else {
      autoUp_ = 0;
      if (best < autoN_ && secs(autoN_) > goal * 1.25) autoN_ = best;  // lower once clearly over
    }
    stats.autoDetail = autoN_;
  } else {
    autoN_ = detail_;
    autoUp_ = 0;
    stats.autoDetail = detail_;
  }
  const int N = auto_ ? autoN_ : detail_;
  long long reserve = std::max<long long>((long long)ren_->light.totalTexels() / 5, 512LL * LightAtlas::W);
  long long budget = (long long)ren_->light.freeTexels() + held - reserve;
  int count = 0, visFaces = 0;
  for (E& e : es) {
    int want = e.vis ? std::min(N, e.cap) : e.lc->sub;  // out of view: never raised
    if (want > e.lc->sub && e.lc->passes.load() == 0) want = e.lc->sub;  // first the plain light, then detail
    long long nf = (long long)e.lc->faces.size();
    while (want > 1 && nf * want * want > budget) want--;
    if (want > 1) budget -= nf * want * want;
    e.lc->want = want;
    if (want > 1) count++;
    if (e.vis) visFaces += (int)e.seen;
  }
  // lower first (frees room, cheap), then raise nearest first within the per-tick budget
  for (E& e : es)
    if (e.lc->want < e.lc->sub && !e.lc->busy.load()) applySub(*e.lc, e.lc->want);
  long long raise = kRaiseBudget;
  for (E& e : es) {
    if (e.lc->want <= e.lc->sub || e.lc->busy.load()) continue;
    long long cost = (long long)e.lc->faces.size() * e.lc->want * e.lc->want;
    if (cost > raise && raise < kRaiseBudget) break;
    applySub(*e.lc, e.lc->want);
    raise -= cost;
  }
  for (auto& lc : list)
    if (lc->detailBase >= 0) heldNow += (long long)lc->faces.size() * lc->sub * lc->sub;
  stats.detailChunks = count;
  stats.detailTexels = heldNow;
  stats.visibleFaces = visFaces;
}

void Lighting::setMode(int m) {
  if (m == mode_) return;
  mode_ = m;
  stamp_++;
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (auto& kv : chunks_) kv.second->requestReset(0);
  for (auto& kv : parts_) kv.second->requestReset(0);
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
  lc->fdirs.resize(n);
  for (size_t i = 0; i < n; i++) {
    lc->fdirs[i] = faceDirs(lc->faces[i]);
    lc->dirCount[lc->fdirs[i]]++;
  }
  lc->enc.reset(new std::atomic<uint32_t>[n ? n : 1]);
  lc->acc.assign(n, vec3(0, 0, 0));
  lc->samples.assign(n, 0);
  bool lit = old && old->passes.load() > 0;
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
      if (nb && !nb->faces.empty() && nb->passes.load() > 0) {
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
  if (lit) {
    lc->passes = 1;
    for (auto& s : lc->samples) s = (uint16_t)keep(1);
  }
  if (lightBase >= 0 && n) ren_->light.upload(lightBase, init.data(), (int)n);
  // keep the light detail the chunk had (edits re-mesh it; its sub-texels carry over by cell and face)
  if (old && old->sub > 1 && old->encD && n) {
    int s2 = old->sub;
    size_t ss2 = (size_t)(s2 * s2);
    int base = ren_->light.alloc((int)(n * ss2));
    if (base >= 0) {
      lc->sub = s2;
      lc->want = s2;
      lc->detailBase = base;
      lc->acc.assign(n * ss2, vec3(0, 0, 0));
      lc->samples.assign(n * ss2, (uint16_t)(lit ? keep(1) : 0));
      for (size_t i = 0; i < n; i++)
        for (size_t k = 0; k < ss2; k++) lc->acc[i * ss2 + k] = decodeLight(init[i]);
      for (auto key : lc->lookup) {
        int cell = (int)(key >> 35), face = (int)((key >> 32) & 7);
        uint32_t ni = (uint32_t)(key & 0xffffffffu);
        int32_t oi = old->find(cell, face);
        if (oi < 0 || ni >= n) continue;
        for (size_t k = 0; k < ss2; k++) lc->acc[ni * ss2 + k] = decodeLight(old->encD[(size_t)oi * ss2 + k].load(std::memory_order_relaxed));
      }
      lc->encD.reset(new std::atomic<uint32_t>[n * ss2]);
      std::vector<uint32_t> d(n * ss2);
      for (size_t k = 0; k < n * ss2; k++) {
        d[k] = encodeLight(lc->acc[k]);
        lc->encD[k].store(d[k], std::memory_order_relaxed);
      }
      ren_->light.upload(base, d.data(), (int)d.size());
    }
  }
  return lc;
}

void Lighting::onChunkMeshed(const MeshData& md, int lightBase) {
  auto old = get(md.cpos);
  auto lc = makeLC(md, lightBase, old);
  pushDetail(*lc);
  {
    std::unique_lock<std::shared_mutex> lk(mu_);
    chunks_[md.cpos] = lc;
  }
  if (old) releaseDetail(*old);  // a job still running on it only touches its own arrays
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
  lc->partKey = key;
  lc->cpos = ivec3(INT_MIN, INT_MIN, INT_MIN);
  pushDetail(*lc);
  {
    std::unique_lock<std::shared_mutex> lk(mu_);
    parts_[key] = lc;
  }
  if (old) releaseDetail(*old);
}
void Lighting::onPartRemoved(uint64_t key) {
  std::unique_lock<std::shared_mutex> lk(mu_);
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  releaseDetail(*it->second);
  parts_.erase(it);
}
void Lighting::onPartMoved(uint64_t key, vec3 origin) {
  std::shared_lock<std::shared_mutex> lk(mu_);
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  it->second->origin = origin;  // read by the next job (a running job uses the old origin)
  it->second->requestReset(keep(1));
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
        if (it != chunks_.end()) it->second->requestReset(keep(1));
      }
}

void Lighting::onChunkRemoved(ivec3 c) {
  std::unique_lock<std::shared_mutex> lk(mu_);
  auto it = chunks_.find(c);
  if (it == chunks_.end()) return;
  releaseDetail(*it->second);
  chunks_.erase(it);
}

void Lighting::onBlockChanged(ivec3 p) {
  ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (int dz = -1; dz <= 1; dz++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        auto it = chunks_.find(c + ivec3(dx, dy, dz));
        if (it != chunks_.end()) it->second->requestReset(keep(1));  // the job applies it (it owns samples)
      }
}

// One slice of a sweep over a chunk's faces: every texel that still needs samples gets one more. Faces that
// can be seen refine all their N x N texels; hidden ones refine one texel at a time and stop once the face
// as a whole has the samples a plain texel would get, which is all bounce rays need of them.
// A light job: works through a batch of chunks (nearest first) for about a frame and a half, so workers stay
// busy between frames even when the game runs slowly, then hands the rest back to the scheduler.
void Lighting::runJob(std::vector<std::shared_ptr<LightChunk>> batch, SkyState sky, int mode, int tgt, double budgetSec) {
  double tStart = nowSeconds();
  std::shared_ptr<const std::vector<LightBody>> allBodies;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    allBodies = bodies_;
  }
  const Registry& reg = world_->reg();
  Tracer tr(world_, this);
  std::vector<LightBody> near;
  std::vector<Emitter> ems;
  for (auto& lc : batch) {
    if (nowSeconds() - tStart < budgetSec) {
      near.clear();
      if (allBodies) {
        vec3 c0 = lc->origin - vec3(64, 64, 64), c1 = lc->origin + vec3(CS + 64, CS + 64, CS + 64);
        for (const LightBody& b : *allBodies) {
          vec3 bmx = b.pos + b.shape->size.f();
          if (bmx.x < c0.x || b.pos.x > c1.x || bmx.y < c0.y || b.pos.y > c1.y || bmx.z < c0.z || b.pos.z > c1.z) continue;
          near.push_back(b);
        }
      }
      tr.bodies = &near;
      vec3 origin = lc->origin;
      ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
      // gather emitters around this chunk
      ems.clear();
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
              vec3 em = (st.flags & SF_EMIT_VARIES) ? emitterLight(s, cp * CS + ivec3(x, y, z)) : st.emission;
              if (em.x + em.y + em.z < 1e-4f) continue;  // this block of the mix shows none of what glows
              ems.push_back({(cp * CS).f() + vec3(x + 0.5f, y + 0.5f, z + 0.5f), em});
            }
          }
      for (;;) {
        bool more = runSlice(*lc, tr, ems, sky, mode, tgt);
        if (!more || lc->converged.load() || nowSeconds() - tStart > budgetSec) break;
      }
    }
    lc->busy.store(false, std::memory_order_release);
  }
  jobMicros_ += (uint64_t)((nowSeconds() - tStart) * 1e6);
  running_--;
}

vec3 Lighting::emitterLight(uint32_t state, ivec3 cell) {
  uint64_t key = mix64(((uint64_t)(uint32_t)cell.x * 73856093u) ^ ((uint64_t)(uint32_t)cell.y << 21) ^
                       ((uint64_t)(uint32_t)cell.z << 42) ^ ((uint64_t)state * 0x9E3779B97F4A7C15ull));
  {
    std::lock_guard<std::mutex> l(emMu_);
    auto it = emCache_.find(key);
    if (it != emCache_.end()) return it->second;
  }
  vec3 e = world_->reg().emissionAt(state, cell);
  std::lock_guard<std::mutex> l(emMu_);
  if (emCache_.size() > 65536) emCache_.clear();
  emCache_[key] = e;
  return e;
}

bool Lighting::runSlice(LightChunk& lc, Tracer& tr, const std::vector<Emitter>& ems, const SkyState& sky, int mode, int tgt) {
  const Registry& reg = world_->reg();
  const float R = 28.0f;  // emitter reach
  vec3 origin = lc.origin;
  ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
  const bool pt = mode == 1;
  size_t n = lc.faces.size();
  if (lc.cursor >= n) lc.cursor = 0;
  int keepN = lc.resetKeep.exchange(-1);
  if (keepN >= 0)
    for (auto& s : lc.samples) s = std::min<uint16_t>(s, (uint16_t)keepN);
  if (lc.cursor == 0) {
    lc.sweepMask = 0x3f;
    lc.sweepNeed = false;
  } else if (keepN >= 0) {
    lc.sweepNeed = true;  // faces before the cursor were reset too: sweep again
  }
  const uint8_t view = lc.view.load();
  if (lc.sub > 1) lc.sweepMask &= view;  // one texel per face: every face is refined in full anyway
  Rng rng(mix64(((uint64_t)(uint32_t)ccen.x * 73856093u) ^ ((uint64_t)(uint32_t)ccen.y * 19349663u) ^
                ((uint64_t)(uint32_t)ccen.z * 83492791u) ^ ((uint64_t)lc.passes.load() << 40) ^ ((uint64_t)lc.cursor << 20) ^
                (uint64_t)(uintptr_t)&lc));
  vec3 sunDir = sky.sunDir;
  bool sunUp = (sky.sunColor.x + sky.sunColor.y + sky.sunColor.z) > 0.01f;
  // fixed sky directions over the upper hemisphere and the horizon (zenith + 3 rings), for the shadows-mode
  // ambient estimate; each face uses those in front of it, cosine weighted
  static const std::array<vec3, 13> kSkyDirs = [] {
    std::array<vec3, 13> d;
    d[0] = vec3(0, 1, 0);
    const float elev[3] = {1.2f, 0.7f, 0.2f};
    for (int r = 0; r < 3; r++)
      for (int a = 0; a < 4; a++) {
        float az = (a + (r & 1) * 0.5f) * 1.5707963f;
        d[(size_t)(1 + r * 4 + a)] = vec3(std::cos(elev[r]) * std::cos(az), std::sin(elev[r]), std::cos(elev[r]) * std::sin(az));
      }
    return d;
  }();
  const int sub = lc.sub, ss = sub * sub;
  const long budget = pt ? 6000 : 1500;  // texel evaluations per job: ~10-60 ms of work even on a phone
  long done = 0;
  uint32_t lo = UINT32_MAX, hi = 0;
  size_t i = lc.cursor;
  for (; i < n && done < budget; i++) {
    const size_t b0 = i * (size_t)ss;
    const bool seen = ss == 1 || (lc.fdirs[i] & view);
    int ks[64], nk = 0;
    if (seen) {
      for (int k = 0; k < ss; k++)
        if (lc.samples[b0 + (size_t)k] < tgt) ks[nk++] = k;
    } else {
      int tot = 0, best = 0, bs = INT_MAX, c0 = (sub / 2) * sub + sub / 2;
      for (int j = 0; j < ss; j++) {
        int k = (c0 + j) % ss, sk = lc.samples[b0 + (size_t)k];
        tot += sk;
        if (sk < bs) { bs = sk; best = k; }
      }
      if (tot < tgt) ks[nk++] = best;
    }
    if (!nk) continue;
    const LightFace& f = lc.faces[i];
    vec3 nrm = normalize(vec3(f.nx, f.ny, f.nz));
    vec3 offs = nrm * (f.kind != 0 ? 0.05f : 0.02f);
    vec3 lc0 = vec3(f.x, f.y, f.z) / 16.0f;  // face centre, chunk-local voxels
    vec3 centre = origin + lc0 + offs;
    vec3 tu = vec3(f.u[0], f.u[1], f.u[2]) / 16.0f, tv = vec3(f.v[0], f.v[1], f.v[2]) / 16.0f;
    // light detail: the face's N x N sub-texels lie on the voxel face grid across the dominant axis
    // (x faces: z,y; y faces: x,z; z faces: x,y), exactly as the shader picks them
    float anx = std::fabs(nrm.x), any = std::fabs(nrm.y), anz = std::fabs(nrm.z);
    int ax = (any >= anx && any >= anz) ? 1 : (anx >= anz ? 0 : 2);
    int ua = ax == 0 ? 2 : 0, va = ax == 1 ? 2 : 1;
    float cellU = std::floor(lc0[ua] + 1e-4f), cellV = std::floor(lc0[va] + 1e-4f);
    float eU = std::fabs(tu[ua]) + std::fabs(tv[ua]), eV = std::fabs(tu[va]) + std::fabs(tv[va]);
    for (int q = 0; q < nk; q++) {
    const int k = ks[q];
    const size_t si = b0 + (size_t)k;
    const uint16_t s0 = lc.samples[si];
    // the texel stands for its whole area: path tracing samples a random point of it each pass, shadows mode
    // averages four fixed points (one per quadrant), so a thin post standing on a face only darkens its share
    vec3 pts[4];
    int np = 1;
    if (ss == 1) {
      np = pt ? 1 : 4;
      if (pt) pts[0] = centre + tu * (rng.nextf() * 2 - 1) + tv * (rng.nextf() * 2 - 1);
      else
        for (int c = 0; c < 4; c++) pts[c] = centre + tu * ((c & 1) ? 0.5f : -0.5f) + tv * ((c & 2) ? 0.5f : -0.5f);
    } else {
      int sx = k % sub, sy = k / sub;
      float u0 = std::ceil(sx * 16.0f / sub) / 16.0f, u1 = std::ceil((sx + 1) * 16.0f / sub) / 16.0f;
      float v0 = std::ceil(sy * 16.0f / sub) / 16.0f, v1 = std::ceil((sy + 1) * 16.0f / sub) / 16.0f;
      float fu = pt ? u0 + (u1 - u0) * rng.nextf() : (u0 + u1) * 0.5f;
      float fv = pt ? v0 + (v1 - v0) * rng.nextf() : (v0 + v1) * 0.5f;
      float U = std::clamp(cellU + fu, lc0[ua] - eU, lc0[ua] + eU), V = std::clamp(cellV + fv, lc0[va] - eV, lc0[va] + eV);
      vec3 qp = lc0;
      qp[ua] = U;
      qp[va] = V;
      qp[ax] = lc0[ax] - (nrm[ua] * (U - lc0[ua]) + nrm[va] * (V - lc0[va])) / nrm[ax];  // on the face plane
      if (f.kind >= 2) {
        // polygons: keep the point inside the polygon (centre + a*tu + b*tv, |a|,|b| <= 1, a + b <= 1.2 for
        // triangles), or it would be traced from inside the solid next to a slope
        vec3 d = qp - lc0;
        float g11 = dot(tu, tu), g12 = dot(tu, tv), g22 = dot(tv, tv), det = g11 * g22 - g12 * g12;
        if (det > 1e-8f) {
          float r1 = dot(d, tu), r2 = dot(d, tv);
          float a = std::clamp((r1 * g22 - r2 * g12) / det, -1.0f, 1.0f), b = std::clamp((r2 * g11 - r1 * g12) / det, -1.0f, 1.0f);
          if (f.kind == 3 && a + b > 1.2f) {
            float ex = (a + b - 1.2f) * 0.5f;
            a = std::max(-1.0f, a - ex);
            b = std::max(-1.0f, b - ex);
          }
          qp = lc0 + tu * a + tv * b;
        } else {
          qp = lc0;
        }
      }
      pts[0] = origin + qp + offs;
    }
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
    if (!pt || s0 == 0) {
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
        std::shared_ptr<LightChunk> otherSp;
        const LightChunk* other = &lc;
        if (lc.body || hcp != lc.cpos) {
          otherSp = get(hcp);
          other = otherSp.get();
        }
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
    // --- accumulate (the first path-traced sample is the fixed sky estimate, worth two)
    vec3 out;
    if (!pt) {
      out = Lsum;
      lc.samples[si] = 1;
    } else {
      float wNew = s0 == 0 ? 2.0f : 1.0f;
      out = (lc.acc[si] * (float)s0 + Lsum * wNew) / ((float)s0 + wNew);
      lc.samples[si] = (uint16_t)std::min<int>(s0 + (int)wNew, 4000);
    }
    lc.acc[si] = out;
    if (ss > 1) lc.encD[si].store(encodeLight(out), std::memory_order_relaxed);
    }  // sub-texels
    // the face texel (drawn without detail, read by bounce rays) is the average of the sub-texels with light
    vec3 sum(0, 0, 0);
    int cnt = 0, tot = 0;
    bool need = false;
    for (int k = 0; k < ss; k++) {
      int sk = lc.samples[b0 + (size_t)k];
      tot += sk;
      need = need || sk < tgt;
      if (sk > 0 || ss == 1) { sum += lc.acc[b0 + (size_t)k]; cnt++; }
    }
    if (cnt) lc.enc[i].store(encodeLight(sum / (float)cnt), std::memory_order_relaxed);
    if (seen ? need : tot < tgt) lc.sweepNeed = true;
    done += nk;
    lo = std::min(lo, (uint32_t)i);
    hi = (uint32_t)i + 1;
  }
  evals_ += (uint64_t)done;
  jobEvals_ += (uint64_t)done;
  rays_ += tr.steps / 8 + 1;
  tr.steps = 0;
  if (done) {
    uint32_t cur = lc.dirtyLo.load();
    while (lo < cur && !lc.dirtyLo.compare_exchange_weak(cur, lo)) {}
    cur = lc.dirtyHi.load();
    while (hi > cur && !lc.dirtyHi.compare_exchange_weak(cur, hi)) {}
    lc.uploadPending.store(true, std::memory_order_release);
  }
  bool more = true;
  if (i >= n) {
    lc.cursor = 0;
    lc.passes++;
    if (!lc.sweepNeed) {
      lc.viewDone = lc.sweepMask;
      lc.converged = true;
      if (lc.resetKeep.load() >= 0) lc.converged = false;  // reset requested meanwhile
      more = !lc.converged;
    }
  } else {
    lc.cursor = (uint32_t)i;
  }
  return more;
}


void Lighting::update(const Camera& cam, const SkyState& sky, float frameDt) {
  if (!world_) return;
  // environment change (sun moved / day-night) -> everything needs another look
  if (lastDaylight_ < 0 || length(sky.sunDir - lastSun_) > 0.05f || std::fabs(sky.daylight - lastDaylight_) > 0.05f) {
    lastSun_ = sky.sunDir;
    lastDaylight_ = sky.daylight;
    stamp_++;
  }
  std::vector<std::shared_ptr<LightChunk>> list;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    list.reserve(chunks_.size() + parts_.size());
    for (auto& kv : chunks_) list.push_back(kv.second);
    for (auto& kv : parts_) list.push_back(kv.second);
  }
  double now = nowSeconds();
  // what the camera can see of each chunk: frustum, and which face directions can face it
  int inView = 0;
  for (auto& lc : list) {
    vec3 mn = lc->origin - cam.pos, mx = mn + vec3(CS, CS, CS);
    vec3 dv(std::max(std::max(mn.x, -mx.x), 0.0f), std::max(std::max(mn.y, -mx.y), 0.0f), std::max(std::max(mn.z, -mx.z), 0.0f));
    lc->dist = length(dv);
    bool fr = cam.frustum.boxVisible(mn - vec3(1, 1, 1), mx + vec3(1, 1, 1));
    if (fr && occ_ && !lc->body && !occ_->visible(lc->cpos)) fr = false;  // behind solid ground
    lc->inView = fr;
    inView += fr;
    uint8_t v = 0x3f;
    if (cull_) {
      v = 0;
      if (fr) {
        if (mn.x < 0.5f) v |= 1;  // +x faces face the camera only when it is on their +x side
        if (mx.x > -0.5f) v |= 2;
        if (mn.y < 0.5f) v |= 4;
        if (mx.y > -0.5f) v |= 8;
        if (mn.z < 0.5f) v |= 16;
        if (mx.z > -0.5f) v |= 32;
      }
    }
    lc->view.store(v, std::memory_order_relaxed);
    // faces that were refined only to one texel came into view: refine them in detail
    if (lc->sub > 1 && (v & ~lc->viewDone.load()) && lc->converged.load() && !lc->busy.load()) lc->converged = false;
  }
  // uploads, within a per-frame budget (big detail blocks would otherwise stall a phone's frame)
  std::vector<uint32_t> buf;
  long ub = kUploadBudget;
  size_t L = list.size();
  for (size_t j = 0; j < L; j++) {
    auto& lc = list[(uploadRot_ + j) % L];
    if (!lc->uploadPending.load(std::memory_order_acquire)) continue;
    size_t n = lc->faces.size();
    uint32_t lo = lc->dirtyLo.load(), hi = std::min<uint32_t>(lc->dirtyHi.load(), (uint32_t)n);
    size_t ss = (size_t)(lc->sub * lc->sub);
    bool det = lc->sub > 1 && lc->detailBase >= 0 && lc->encD;
    long cost = lo < hi ? (long)(hi - lo) * (long)(1 + (det ? ss : 0)) : 0;
    if (cost > ub && ub < kUploadBudget) continue;  // next frame
    if (lo < hi) {
      buf.resize(hi - lo);
      for (uint32_t k = lo; k < hi; k++) buf[k - lo] = lc->enc[k].load(std::memory_order_relaxed);
      if (lc->lightBase >= 0) ren_->light.upload(lc->lightBase + (int)lo, buf.data(), (int)(hi - lo));
      if (det) {
        buf.resize((size_t)(hi - lo) * ss);
        for (size_t k = 0; k < buf.size(); k++) buf[k] = lc->encD[(size_t)lo * ss + k].load(std::memory_order_relaxed);
        ren_->light.upload(lc->detailBase + (int)((size_t)lo * ss), buf.data(), (int)buf.size());
      }
      ub -= cost;
      uploaded_ += (uint64_t)cost;
    }
    // a running job may mark more meanwhile: it sets uploadPending again after widening the range
    lc->uploadPending = false;
    lc->dirtyLo = UINT32_MAX;
    lc->dirtyHi = 0;
  }
  uploadRot_ = L ? (uploadRot_ + 1) % L : 0;
  // light detail and Auto
  if (now - detailClock_ > 0.25) {
    detailClock_ = now;
    balanceDetail(list, cam);
  }
  // frame-time guard: as many light jobs as keep the frame within ~10% of what it takes without them
  bool working = running_ > 0;
  float dt = std::min(frameDt, 0.25f);
  if (dt > 0.001f) (working ? busyFrame_ : idleFrame_) = (working ? busyFrame_ : idleFrame_) * 0.9f + dt * 0.1f;
  int maxJobs = std::max(1, g_jobs.threadCount() - 1);
  if (jobLimit_ < 0 || !guard_) jobLimit_ = maxJobs;
  else if (now - guardClock_ > 0.5) {
    guardClock_ = now;
    float goal = std::max(1 / 60.0f, idleFrame_ * 1.05f);
    if (working && busyFrame_ > goal * 1.1f && jobLimit_ > 1) jobLimit_--;
    else if (busyFrame_ < goal * 1.04f && jobLimit_ < maxJobs) jobLimit_++;
  }
  jobLimit_ = std::min(jobLimit_, maxJobs);
  // measured work rate (texel evaluations per second of one worker, times the workers allowed)
  {
    uint64_t us = jobMicros_.exchange(0), ev = jobEvals_.exchange(0);
    rateUs_ += us;
    rateEv_ += ev;
    if (rateUs_ > 400000) {
      double perWorker = (double)rateEv_ / ((double)rateUs_ * 1e-6);
      double r = perWorker * jobLimit_;
      evalRate_ = evalRate_ > 0 ? evalRate_ * 0.6 + r * 0.4 : r;
      rateUs_ = rateEv_ = 0;
    }
  }
  evalsTotal_ += evals_.exchange(0);
  // schedule: in view and nearest first
  if (running_ < jobLimit_) {
    struct Cand { float d; std::shared_ptr<LightChunk> lc; };
    std::vector<Cand> cands;
    for (auto& lc : list) {
      if (lc->busy.load() || lc->faces.empty()) continue;
      bool stale = lc->sceneStamp != stamp_;
      if (lc->converged && !stale) continue;
      float d = lc->dist;
      if (cull_ && !lc->inView) d += 64;     // out of view: after what you look at
      if (stale && lc->converged) d += 40;   // re-lighting for sun movement is less urgent than new chunks
      cands.push_back({d, lc});
    }
    const int slots = jobLimit_ - running_, kBatch = 8;
    size_t take = std::min(cands.size(), (size_t)(slots * kBatch));
    std::partial_sort(cands.begin(), cands.begin() + (long)take, cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    // each job gets every slots-th candidate, so all of them start with the nearest work
    double budgetSec = std::clamp((double)busyFrame_ * 1.5, 0.02, 0.15);
    for (int j = 0; j < slots && (size_t)j < take; j++) {
      std::vector<std::shared_ptr<LightChunk>> batch;
      for (size_t i = (size_t)j; i < take; i += (size_t)slots) {
        auto& lc = cands[i].lc;
        if (lc->sceneStamp != stamp_) {
          // environment changed: restart accumulation but keep the current estimate as a starting point
          lc->sceneStamp = stamp_;
          lc->requestReset(keep(2));
        }
        lc->busy = true;
        batch.push_back(lc);
      }
      running_++;
      int mode = mode_, tgt = target();
      SkyState sk = sky;
      g_jobs.submit([this, batch = std::move(batch), sk, mode, tgt, budgetSec]() mutable { runJob(std::move(batch), sk, mode, tgt, budgetSec); },
                    30 + (int)(cands[(size_t)j].d / 16));
    }
  }
  // stats
  int conv = 0;
  bool viewDone = true, allDone = true;
  for (auto& lc : list) {
    bool ok = lc->converged && lc->sceneStamp == stamp_ && !lc->busy.load() && !lc->uploadPending.load() && lc->sub == lc->want;
    conv += ok;
    if (!ok && !lc->faces.empty()) {
      allDone = false;
      if (lc->inView) viewDone = false;
    }
  }
  if (now - rayClock_ > 1.0) {
    uint64_t r = rays_.exchange(0);
    raysTotal_ += r;
    stats.raysPerSec = (double)r / (now - rayClock_);
    rayClock_ = now;
  }
  stats.chunks = (int)list.size();
  stats.converged = conv;
  stats.inView = inView;
  stats.viewDone = viewDone;
  stats.allDone = allDone;
  stats.jobs = running_;
  stats.jobLimit = jobLimit_;
  stats.evalRate = evalRate_;
  stats.evals = evalsTotal_;
  stats.rays = raysTotal_ + rays_.load();
  stats.uploaded = uploaded_;
}
