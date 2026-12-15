#include "light/lighting.h"
#include "light/gputrace.h"
#include "gfx/occlusion.h"
#include "world/world.h"
#include "phys/bodies.h"
#include "core/jobs.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <array>
#include <chrono>
#include <thread>

int32_t LightChunk::find(int cell, int face) const {
  uint64_t key = (uint64_t)(cell * 8 + face) << 32;
  auto it = std::lower_bound(lookup.begin(), lookup.end(), key);
  if (it != lookup.end() && (*it >> 32) == (key >> 32)) return (int32_t)(*it & 0xffffffffu);
  return -1;
}

// The light a texel holds, a byte a channel: the fourth root of L / 64 (the world shader's decodeLight and
// lightCorner undo it). Up to 64, so that a lamp's light beside the sun's (2.6 at most, and the sky's) is not cut off:
// a placed lamp by day lights what is around it as a moving one does. In the dark the steps are as fine as before
// (about 15% at 0.01; 9% at the night sky's 0.06), in daylight about 3%, under the path tracer's own noise.
static inline uint32_t encodeLight(vec3 L) {
  auto e = [](float v) {
    return (uint32_t)std::clamp((int)std::lround(std::sqrt(std::sqrt(std::max(0.0f, v) * (1.0f / 64.0f))) * 255.0f), 0, 255);
  };
  return e(L.x) | (e(L.y) << 8) | (e(L.z) << 16) | 0xff000000u;
}
static inline vec3 decodeLight(uint32_t c) { return decodeLightTexel(c); }
// A display corner's alpha byte: how much of the sun (high 4 bits) and of the sky (low 4) its texels see (see
// LightChunk::vis). The world shader lights materials' reflections with them.
static inline uint32_t packVis(vec2 v) {
  auto q = [](float x) { return (uint32_t)std::clamp((int)std::lround(x * 15.0f), 0, 15); };
  return (q(v.x) << 4) | q(v.y);
}
static inline vec2 unpackVis(uint32_t a) { return vec2((float)((a >> 4) & 15u) / 15.0f, (float)(a & 15u) / 15.0f); }
static inline uint32_t encodeLightVis(vec3 L, vec2 v) { return (encodeLight(L) & 0x00ffffffu) | (packVis(v) << 24); }
// what a face not lit yet is taken to see: no sun (no highlight that may not be there), half the sky
static const vec2 kVisGuess(0.0f, 0.5f);

// What the world shader is told of where a face's light comes from besides the sun (LightChunk::FaceDir), one texel:
//  * alpha 0: nothing known yet (the shader takes the sky's light as coming from above, as it always did);
//  * alpha 128 + s (s 1..127): lamps give s / 127 of the face's light other than the sun's, and rgb is where from:
//    their middle relative to the chunk's origin, in half voxels + 96 (-48 .. 79.5: lamps reach 28 voxels out);
//  * alpha 64: no lamp to speak of, and rgb is the mean direction of the sky's and bounced light (x 127.5 + 127.5),
//    as long as the light comes from one way (shorter the more it comes from all around).
static constexpr float kLampShareMin = 0.04f;  // less of a lamp's light than this: the sky's and bounces' direction
static uint32_t dirTexel(const LightChunk::FaceDir& d) {
  const float tot = d.lampE + d.restE;
  if (d.w <= 0 || tot <= 1e-6f) return 0;
  const float share = d.lampE / tot;
  if (share >= kLampShareMin) {
    auto q = [](int16_t v) { return (uint32_t)std::clamp((int)std::lround(v * (1.0f / 32.0f)) + 96, 0, 255); };
    const uint32_t a = 128u + (uint32_t)std::clamp((int)std::lround(share * 127.0f), 1, 127);
    return q(d.lampP[0]) | (q(d.lampP[1]) << 8) | (q(d.lampP[2]) << 16) | (a << 24);
  }
  auto s = [](int16_t v) { return (uint32_t)std::clamp((int)std::lround(v * (127.5f / 32767.0f) + 127.5f), 0, 255); };
  return s(d.restM[0]) | (s(d.restM[1]) << 8) | (s(d.restM[2]) << 16) | (64u << 24);
}
// a face's direction means with a slice's samples added (see LightChunk::FaceDir)
static void addDirSum(LightChunk::FaceDir& F, const LightDirSum& s) {
  if (s.w <= 0) return;
  const float w0 = F.w, w1 = w0 + s.w;
  auto put = [](int16_t* o, vec3 v, float k) {
    o[0] = (int16_t)std::clamp((int)std::lround(v.x * k), -32767, 32767);
    o[1] = (int16_t)std::clamp((int)std::lround(v.y * k), -32767, 32767);
    o[2] = (int16_t)std::clamp((int)std::lround(v.z * k), -32767, 32767);
  };
  const float la = F.lampE * w0, ra = F.restE * w0;
  if (la + s.lampE > 0) {
    const vec3 p0 = vec3(F.lampP[0], F.lampP[1], F.lampP[2]) * (1.0f / 64.0f);
    put(F.lampP, (p0 * la + s.lampP) / (la + s.lampE), 64.0f);
  }
  if (ra + s.restE > 0) {
    const vec3 m0 = vec3(F.restM[0], F.restM[1], F.restM[2]) * (1.0f / 32767.0f);
    put(F.restM, (m0 * ra + s.restM) / (ra + s.restE), 32767.0f);
  }
  F.lampE = (la + s.lampE) / w1;
  F.restE = (ra + s.restE) / w1;
  F.w = std::min(w1, 1e6f);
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
  // what a cell holds for light: 1 something that blocks it, 2 a full cube, 4 something that tints it
  int cellBits(ivec3 c) {
    Chunk* ch = chunkAt(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
    if (!ch) return 0;
    const int i = cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1));
    return (ch->occluded(i) ? 1 : 0) | (ch->occludedFull(i) ? 2 : 0) | (ch->tinted(i) ? 4 : 0);
  }
  // The colour light takes crossing cell c between t0 and t1 along the ray (glass, ice once, water and smoke per
  // voxel of the way). Glass several blocks thick tints like one pane: a cell right after one of the same glass
  // adds nothing. False: nearly all of it is gone.
  uint32_t prevTint = 0;
  bool tintCell(ivec3 c, vec3 o, vec3 d, float t0, float t1) {
    uint32_t s = stateAt(c);
    if (!s) return true;
    const BlockState& st = reg.state(s);
    const bool again = s == prevTint;
    prevTint = s;
    if (again && !st.tintVolume) return true;
    if (st.tintVolume) {
      float len = std::clamp(t1 - t0, 0.0f, 1.8f);
      tint = tint * vec3(std::pow(st.tint.x, len), std::pow(st.tint.y, len), std::pow(st.tint.z, len));
    } else if (rayCellTint(reg, s, c.f(), o, d, t0, t1)) {
      tint = tint * st.tint;
    }
    return tint.x + tint.y + tint.z > 0.01f;
  }
  // whether a point lies inside something that blocks light (a sample point there would see nothing)
  bool solidAt(vec3 p) {
    ivec3 c(ifloor(p.x), ifloor(p.y), ifloor(p.z));
    if (!occ(c)) return false;
    if (isFull(c)) return true;
    uint32_t s = stateAt(c);
    return s && pointInCellLight(reg, s, c.f(), p);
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
      if (!rayBox(o, d, b.mn, b.mx, te, fc) || te > best) continue;
      // in body space (a turn keeps lengths: the same t)
      vec3 lo = o - b.pos, d0 = d;
      if (b.turned) {
        vec4 qi = qinv(b.q);
        lo = qrot(qi, o - b.pivot) + S.size.f() * 0.5f;
        d0 = qrot(qi, d);
        if (!rayBox(lo, d0, vec3(0, 0, 0), S.size.f(), te, fc) || te > best) continue;
      }
      const vec3 d = d0;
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
  // `tint` is what passes of each colour on the way (through glass, water: see tintCell), up to the hit.
  vec3 tint{1, 1, 1};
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
    tint = vec3(1, 1, 1);
    prevTint = 0;
    ivec3 cell(ifloor(o.x), ifloor(o.y), ifloor(o.z));
    // the start cell's own shape (concave models, other layers sharing the cell)
    int bits = cellBits(cell);
    if (bits & 1) {
      int hf = 2;
      if ((bits & 2) || cellHit(cell, o, d, 1e-3f, maxT, hf)) {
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
    auto exitT = [&]() { return std::min(std::min(std::min(tMax.x, tMax.y), tMax.z), maxT); };
    if ((bits & 4) && !tintCell(cell, o, d, 0.0f, exitT())) {
      tint = vec3(0, 0, 0);  // (absorbed: nothing arrives, nothing to hit)
      return false;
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
      bits = cellBits(cell);
      if (!(bits & 4)) prevTint = 0;
      if (!bits) continue;
      if ((bits & 4) && !tintCell(cell, o, d, t, exitT())) {
        tint = vec3(0, 0, 0);
        return false;
      }
      if (!(bits & 1)) continue;
      int hf = a * 2 + (step[a] > 0 ? 1 : 0);
      if ((bits & 2) || cellHit(cell, o, d, 0.0f, maxT, hf)) {
        if (hitCell) *hitCell = cell;
        if (hitFace) *hitFace = hf;
        return true;
      }
    }
    return false;
  }
};

// a glowing cell: the centre and half size of its glowing part (a lantern, not the table top it is set into),
// its light, the corner of its cell, its state and which of its layers glow
struct Emitter { vec3 pos; vec3 half; vec3 em; vec3 cell; uint32_t state; unsigned glow; };

// bounds (0..1 in the cell) of the layers that glow
static void glowBounds(const Registry& reg, const BlockState& st, vec3& lo, vec3& hi) {
  lo = vec3(1, 1, 1);
  hi = vec3(0, 0, 0);
  auto add = [&](vec3 p) {
    for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); }
  };
  for (int i = 0; i < st.n; i++) {
    if (!((st.glowLayers >> i) & 1u)) continue;
    const LayerShape& S = *st.shp[i];
    if (S.boxes.empty() && S.polys.empty()) continue;
    add(S.lo / 16.0f);
    add(S.hi / 16.0f);
  }
  if (hi.x < lo.x) { lo = vec3(0, 0, 0); hi = vec3(1, 1, 1); }
}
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
constexpr long kUploadBudget = 131072;      // light texels uploaded per frame at most (~512 KB)
constexpr long long kRaiseBudget = 262144;  // detail texels newly given out per balance tick
#if defined(__ANDROID__)
constexpr long long kCpuDetailTexels = 3LL << 20;  // texels of detail held in memory at most (18 bytes each)
constexpr long long kPolyDetailTexels = 1LL << 18;  // detail texels of one chunk's model polygons at most
#else
constexpr long long kCpuDetailTexels = 12LL << 20;
constexpr long long kPolyDetailTexels = 1LL << 20;
#endif
// the axes across each face direction (as the mesher and the shader use them): x faces z,y; y faces x,z; z faces x,y
constexpr int kAxU[6] = {2, 2, 0, 0, 0, 0};
constexpr int kAxV[6] = {1, 1, 2, 2, 1, 1};

// where a block face lies: direction, slice along the normal, cell across it
struct FaceGeo { int f, s, u, v; };
inline int faceDir(const LightFace& lf) {
  return lf.nx > 1 ? 0 : lf.nx < -1 ? 1 : lf.ny > 1 ? 2 : lf.ny < -1 ? 3 : lf.nz > 1 ? 4 : 5;
}
inline FaceGeo blockFaceGeo(const LightFace& lf) {
  FaceGeo g;
  g.f = faceDir(lf);
  int n = g.f >> 1;
  const int c[3] = {lf.x, lf.y, lf.z};
  g.s = c[n] / 16 - ((g.f & 1) == 0 ? 1 : 0);
  g.u = (c[kAxU[g.f]] - 8) / 16;
  g.v = (c[kAxV[g.f]] - 8) / 16;
  return g;
}
inline int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
inline float lum(vec3 c) { return c.x * 0.3f + c.y * 0.59f + c.z * 0.11f; }

// where the sample points of a face's texels lie
struct FaceFrame { vec3 nrm, offs, lc0, centre, tu, tv; int ax, ua, va; float cellU, cellV, eU, eV; };
FaceFrame faceFrame(const LightFace& f, vec3 origin) {
  FaceFrame g;
  g.nrm = normalize(vec3(f.nx, f.ny, f.nz));
  g.offs = g.nrm * (f.kind != 0 ? 0.05f : 0.02f);
  g.lc0 = vec3(f.x, f.y, f.z) / 16.0f;  // face centre, chunk-local voxels
  g.centre = origin + g.lc0 + g.offs;
  g.tu = vec3(f.u[0], f.u[1], f.u[2]) / 16.0f;
  g.tv = vec3(f.v[0], f.v[1], f.v[2]) / 16.0f;
  // light detail: the face's N x N sub-texels lie on the voxel face grid across the dominant axis
  // (x faces: z,y; y faces: x,z; z faces: x,y), exactly as the shader picks them
  float anx = std::fabs(g.nrm.x), any = std::fabs(g.nrm.y), anz = std::fabs(g.nrm.z);
  g.ax = (any >= anx && any >= anz) ? 1 : (anx >= anz ? 0 : 2);
  g.ua = g.ax == 0 ? 2 : 0;
  g.va = g.ax == 1 ? 2 : 1;
  g.cellU = std::floor(g.lc0[g.ua] + 1e-4f);
  g.cellV = std::floor(g.lc0[g.va] + 1e-4f);
  g.eU = std::fabs(g.tu[g.ua]) + std::fabs(g.tv[g.ua]);
  g.eV = std::fabs(g.tu[g.va]) + std::fabs(g.tv[g.va]);
  return g;
}
// The points a sample of texel k uses. The texel stands for its whole area: path tracing samples a random point
// of it each pass, shadows mode averages four fixed points (one per quadrant), so a thin post standing on a face
// only darkens its share. Returns how many.
int texelPoints(const LightFace& f, const FaceFrame& g, vec3 origin, int sub, int k, bool pt, Rng& rng, vec3* pts) {
  const vec3 &centre = g.centre, &tu = g.tu, &tv = g.tv, &lc0 = g.lc0, &nrm = g.nrm;
  const int ax = g.ax, ua = g.ua, va = g.va;
  if (sub == 1) {
    if (pt) {
      pts[0] = centre + tu * (rng.nextf() * 2 - 1) + tv * (rng.nextf() * 2 - 1);
      return 1;
    }
    for (int c = 0; c < 4; c++) pts[c] = centre + tu * ((c & 1) ? 0.5f : -0.5f) + tv * ((c & 2) ? 0.5f : -0.5f);
    return 4;
  }
  int sx = k % sub, sy = k / sub;
  float u0 = (float)sx / sub, u1 = (float)(sx + 1) / sub;
  float v0 = (float)sy / sub, v1 = (float)(sy + 1) / sub;
  float fu = pt ? u0 + (u1 - u0) * rng.nextf() : (u0 + u1) * 0.5f;
  float fv = pt ? v0 + (v1 - v0) * rng.nextf() : (v0 + v1) * 0.5f;
  float U = std::clamp(g.cellU + fu, lc0[ua] - g.eU, lc0[ua] + g.eU), V = std::clamp(g.cellV + fv, lc0[va] - g.eV, lc0[va] + g.eV);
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
  pts[0] = origin + qp + g.offs;
  return 1;
}
// texelPoints without the points that lie inside something solid: part of a face can be covered by the shape
// next to it (the side of a slope against the next slope, the side of a block behind a slab), and a sample from
// there would count as darkness. Path tracing tries other random points. 0: the whole texel is covered.
// a turned body's part as a light job sees it (the main thread may move the part meanwhile)
struct PartPose {
  vec3 origin, pivot;
  vec4 q;
  vec3 toWorld(vec3 l) const { return origin + qrot(q, l - pivot); }
};
// (a turned body's part: the frame and points are worked out in mesh space and turned into the world)
int openTexelPoints(Tracer& tr, const LightFace& f, const FaceFrame& g, vec3 origin, int sub, int k, bool pt, Rng& rng, vec3* pts,
                    const PartPose* turned = nullptr) {
  for (int attempt = 0; attempt < (pt ? 4 : 1); attempt++) {
    const int np = texelPoints(f, g, origin, sub, k, pt, rng, pts);
    if (turned)
      for (int i = 0; i < np; i++) pts[i] = turned->toWorld(pts[i]);
    int m = 0;
    for (int i = 0; i < np; i++)
      if (!tr.solidAt(pts[i])) pts[m++] = pts[i];
    if (m > 0) return m;
  }
  return 0;
}
// fixed sky directions over the upper hemisphere and the horizon (zenith + 3 rings), for the first sample's sky
// estimate (and shadows mode's ambient); each face uses those in front of it, cosine weighted
const std::array<vec3, 13>& skyDirs() {
  static const std::array<vec3, 13> d = [] {
    std::array<vec3, 13> r;
    r[0] = vec3(0, 1, 0);
    const float elev[3] = {1.2f, 0.7f, 0.2f};
    for (int ring = 0; ring < 3; ring++)
      for (int a = 0; a < 4; a++) {
        float az = (a + (ring & 1) * 0.5f) * 1.5707963f;
        r[(size_t)(1 + ring * 4 + a)] = vec3(std::cos(elev[ring]) * std::cos(az), std::sin(elev[ring]), std::cos(elev[ring]) * std::sin(az));
      }
    return r;
  }();
  return d;
}
// The mean direction of the fixed sky rays in front of a face of normal n, weighted as a sample weighs them (see
// runSlice): where the light of a face that sees the whole sky comes from.
vec3 skyMeanDir(vec3 n) {
  vec3 s(0, 0, 0);
  float wsum = 0;
  for (const vec3& sd : skyDirs()) {
    const float c = dot(sd, n);
    if (c <= 0.05f) continue;
    const float wgt = c * (0.6f + 0.4f * sd.y);
    s += sd * wgt;
    wsum += wgt;
  }
  return wsum > 0 ? s / wsum : vec3(0, 0, 0);
}
}  // namespace

Lighting::~Lighting() {
  if (gpu_) gpu_->cancelAll();  // (Game::stop let go of it already, while the world and GL were still there)
}

void Lighting::init(World* w, Renderer* r) {
  dropGpu();  // (it follows the old world)
  world_ = w;
  ren_ = r;
  clear();
}

// Stop GPU tracing: what is on its way is handed back (those faces come again on the CPU or later), the copy of the
// world goes. Waits for the light tasks still running on workers.
void Lighting::dropGpu() {
  if (!gpu_) return;
  gpuEpoch_++;
  for (;;) {
    gpu_->cancelAll();
    if (gpuTasks_.load() == 0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  gpu_->detach();
  gpu_.reset();
}

void Lighting::clear() {
  dropGpu();
  // light jobs trace through the world and write into these chunks: wait for those still queued or running (the
  // world is destroyed next)
  while (running_.load() > 0 || scaling_.load() > 0) {
    g_jobs.runInline(0.005);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::unique_lock<std::shared_mutex> lk(mu_);
  for (auto& kv : chunks_) releaseDetail(*kv.second);
  for (auto& kv : parts_) releaseDetail(*kv.second);
  chunks_.clear();
  parts_.clear();
  std::lock_guard<std::mutex> l(emMu_);
  emCache_.clear();
}

void Lighting::releaseDetail(LightChunk& lc) {
  if (lc.detailBase >= 0 && ren_) ren_->detail.free(lc.detailBase, (int)lc.blockSize(lc.sub));
  lc.detailBase = -1;
}

void Lighting::pushDetail(const LightChunk& lc) {
  if (!ren_) return;
  int base = lc.sub > 1 ? lc.detailBase : -1, sub = base >= 0 ? lc.sub : 1;
  if (lc.body) ren_->setPartLightDetail(lc.partKey, base, sub);
  else ren_->setLightDetail(lc.cpos, base, sub);
}

void Lighting::markDirty(LightChunk& lc, size_t i) {
  lc.dirty[i >> 6].fetch_or(1ull << (i & 63), std::memory_order_relaxed);
}

// The sky's light changed (the sun went down, the time was set): everything the chunk holds and draws is scaled
// to the new level at once, a guess the next samples refine. Chunks far away, whose turn to be traced comes late,
// show about the right light meanwhile; texels no ray reaches (covered by the blocks next to them) follow too
// instead of keeping daylight into the night. True when there was something to scale.
bool Lighting::applyScale(LightChunk& lc) {
  const float sc = lc.resetScale.exchange(1.0f);
  if (sc == 1.0f || !lc.disp) return false;
  for (vec3& a : lc.acc) a = a * sc;
  const size_t n = lc.faces.size(), bs = lc.blockSize(lc.sub);
  for (size_t k = 0; k < bs; k++) {
    const uint32_t e = lc.disp[k].load(std::memory_order_relaxed);
    lc.disp[k].store((encodeLight(decodeLight(e) * sc) & 0x00ffffffu) | (e & 0xff000000u), std::memory_order_relaxed);
  }
  for (size_t w = 0; w < (n + 63) / 64; w++) lc.dirty[w].store(~0ull, std::memory_order_relaxed);
  lc.uploadPending.store(true, std::memory_order_release);
  return true;
}

// Change a chunk's light detail (main thread, chunk not busy). Coarser: the old texels are merged (their samples
// add up, nothing is traced again). Finer: each new texel starts from the old one under it, with its share of the
// old one's samples, and is refined by the next sweeps. What is drawn is resampled from what was drawn (the corners
// at their new places), so the picture never flashes.
void Lighting::applySub(LightChunk& lc, int ns) {
  size_t n = lc.faces.size();
  int os = lc.sub;
  if (ns == os || n == 0 || !lc.disp) return;
  int newBase = -1;
  if (ns > 1) {
    newBase = ren_->detail.alloc((int)lc.blockSize(ns));
    if (newBase < 0) return;  // atlas full: keep what it has
  }
  size_t nss = (size_t)(ns * ns), oss = (size_t)(os * os);
  const bool pt = mode_ == 1;
  {
    // priors out first (texels that have new samples keep only those)
    std::lock_guard<std::mutex> l(lc.priMu);
    for (auto& kv : lc.priors) {
      size_t i = kv.first;
      for (size_t k = 0; k < oss && k < kv.second.k.size(); k++) {
        size_t t = i * oss + k;
        int kk = kv.second.k[k], sN = lc.samples[t];
        if (kk > 0 && sN > kk) {
          vec3 c = (lc.acc[t] * (float)sN - kv.second.val[k] * (float)kk) / (float)(sN - kk);
          lc.acc[t] = vec3(std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f));
          lc.samples[t] = (uint16_t)(sN - kk);
        } else if (kk > 0) {
          lc.samples[t] = 0;  // nothing new yet: worked out from scratch (its old light is only drawn meanwhile)
        }
      }
    }
    lc.priors.clear();
  }
  std::vector<vec3> acc(n * nss);
  std::vector<uint16_t> smp(n * nss);
  std::vector<vec2> vis(n * nss);
  for (size_t i = 0; i < n; i++)
    for (size_t k = 0; k < nss; k++) {
      int sx = (int)(k % (size_t)ns), sy = (int)(k / (size_t)ns);
      size_t d = i * nss + k;
      if (ns < os) {
        vec3 sum(0, 0, 0);
        vec2 vsum(0, 0);
        int cnt = 0, ssum = 0;
        bool all = true;
        for (size_t ok = 0; ok < oss; ok++) {
          int ox = (int)(ok % (size_t)os), oy = (int)(ok / (size_t)os);
          if (((2 * ox + 1) * ns) / (2 * os) != sx || ((2 * oy + 1) * ns) / (2 * os) != sy) continue;
          sum += lc.acc[i * oss + ok];
          vsum = vsum + lc.vis[i * oss + ok];
          cnt++;
          ssum += lc.samples[i * oss + ok];
          all = all && lc.samples[i * oss + ok] > 0;
        }
        acc[d] = cnt ? sum / (float)cnt : decodeLight(lc.enc[i].load(std::memory_order_relaxed));
        vis[d] = cnt ? vsum * (1.0f / (float)cnt) : kVisGuess;
        smp[d] = (uint16_t)(pt ? std::min(ssum, 4000) : (cnt && all ? 1 : 0));
      } else {
        size_t ok = (size_t)(((2 * sy + 1) * os) / (2 * ns)) * (size_t)os + (size_t)(((2 * sx + 1) * os) / (2 * ns));
        acc[d] = lc.acc[i * oss + ok];
        vis[d] = lc.vis[i * oss + ok];
        int ps = lc.samples[i * oss + ok];
        smp[d] = (uint16_t)(pt ? std::max(std::min(ps, keep(2)), (int)((long)ps * (long)oss / (long)nss)) : 0);
      }
    }
  // what is drawn, resampled: the old corners read at the new corners' places
  const size_t bs = lc.blockSize(ns);
  std::vector<uint32_t> d(bs);
  const int om = os + 1, nm = ns + 1;
  for (size_t i = 0; i < n; i++) {
    size_t no = lc.blockOffset(i, ns), oo = lc.blockOffset(i, os);
    for (int gy = 0; gy <= ns; gy++)
      for (int gx = 0; gx <= ns; gx++) {
        float fx = (float)gx * os / ns, fy = (float)gy * os / ns;
        int x0 = std::min((int)fx, os - 1), y0 = std::min((int)fy, os - 1);
        float tx = fx - x0, ty = fy - y0;
        auto c = [&](int x, int y) { return decodeLight(lc.disp[oo + (size_t)(y * om + x)].load(std::memory_order_relaxed)); };
        auto cv = [&](int x, int y) { return unpackVis(lc.disp[oo + (size_t)(y * om + x)].load(std::memory_order_relaxed) >> 24); };
        vec3 v = (c(x0, y0) * (1 - tx) + c(x0 + 1, y0) * tx) * (1 - ty) + (c(x0, y0 + 1) * (1 - tx) + c(x0 + 1, y0 + 1) * tx) * ty;
        vec2 vv = (cv(x0, y0) * (1 - tx) + cv(x0 + 1, y0) * tx) * (1 - ty) + (cv(x0, y0 + 1) * (1 - tx) + cv(x0 + 1, y0 + 1) * tx) * ty;
        d[no + (size_t)(gy * nm + gx)] = encodeLightVis(v, vv);
      }
  }
  releaseDetail(lc);
  lc.acc = std::move(acc);
  lc.samples = std::move(smp);
  lc.vis = std::move(vis);
  lc.sub = ns;
  lc.detailBase = newBase;
  lc.disp.reset(new std::atomic<uint32_t>[bs]);
  for (size_t k = 0; k < bs; k++) lc.disp[k].store(d[k], std::memory_order_relaxed);
  lc.dirty.reset(new std::atomic<uint64_t>[(n + 63) / 64]);
  for (size_t k = 0; k < (n + 63) / 64; k++) lc.dirty[k].store(0, std::memory_order_relaxed);
  int base = ns > 1 ? newBase : lc.lightBase;
  if (base >= 0) {
    (ns > 1 ? ren_->detail : ren_->light).upload(base, d.data(), (int)d.size());
    uploaded_ += d.size();
    lc.shown++;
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
  long long held = 0, heldNow = 0, cpuHeld = 0;
  float focal = (float)cam.h * 0.5f / std::tan(cam.fovDeg * PI / 360.0f);
  for (auto& lc : list) {
    if (lc->faces.empty()) continue;
    if (lc->detailBase >= 0) held += (long long)lc->blockSize(lc->sub);
    E e{lc->dist, lc.get(), true, kMaxDetail, 0, 0};
    uint8_t v = 0x3f;
    if (cull_) {
      e.vis = lc->inView;
      e.cap = std::clamp((int)(focal / std::max(lc->dist, 1.0f) / 4.0f), 1, kMaxDetail);
      v = lc->view.load(std::memory_order_relaxed);
    } else {
      e.cap = lc->dist <= 96.0f ? kMaxDetail : 1;
    }
    // A chunk of many model polygons (carved blocks, round models) gets coarser light: their light faces are
    // small (an eighth of a cell at most), and N x N texels on each of thousands of them would keep that one chunk
    // lighting for minutes while the rest of the view waits.
    if (const long long poly = (long long)lc->faces.size() - (long long)lc->greedy; poly > 0)
      e.cap = std::min(e.cap, std::max(1, (int)std::sqrt((double)kPolyDetailTexels / (double)poly)));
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
  const int tgt0 = mode_ == 1 ? baseTarget() : 1;
  if (auto_) {
    const double rate = evalRate_ > 0 ? evalRate_ : 30000.0, goal = 3.0;  // seconds to light the view in detail
    auto secs = [&](int N) {
      double texels = 0;
      for (const E& e : es) {
        if (!e.vis) break;
        int m = std::min(N, e.cap);
        texels += (double)e.seen * (m * m - 1);
      }
      return texels * tgt0 / rate;
    };
    int best = 1;
    for (int N = kMaxDetail; N > 1; N--)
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
  // (the detail atlas holds only detail: a little slack for blocks that do not fit where others were)
  long long reserve = (long long)ren_->detail.totalTexels() / 20;
  long long budget = (long long)ren_->detail.freeTexels() + held - reserve;
  long long cpuBudget = kCpuDetailTexels;
  int count = 0, visFaces = 0;
  for (E& e : es) {
    int want = e.vis ? std::min(N, e.cap) : e.lc->sub;  // out of view: never raised
    if (want > e.lc->sub && e.lc->passes.load() == 0) want = e.lc->sub;  // first the plain light, then detail
    long long nf = (long long)e.lc->faces.size();
    while (want > 1 && ((long long)e.lc->blockSize(want) > budget || nf * want * want > cpuBudget)) want--;
    if (want > 1) {
      budget -= (long long)e.lc->blockSize(want);
      cpuBudget -= nf * want * want;
    }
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
    long long cost = (long long)e.lc->blockSize(e.lc->want);
    if (cost > raise && raise < kRaiseBudget) break;
    applySub(*e.lc, e.lc->want);
    raise -= cost;
  }
  for (auto& lc : list)
    if (lc->detailBase >= 0) {
      heldNow += (long long)lc->blockSize(lc->sub);
      cpuHeld += (long long)lc->faces.size() * lc->sub * lc->sub;
    }
  (void)cpuHeld;
  stats.detailChunks = count;
  stats.detailTexels = heldNow;
  stats.visibleFaces = visFaces;
}

void Lighting::setMode(int m) {
  if (m == mode_) return;
  mode_ = m;
  stamp_++;
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (auto& kv : chunks_) { kv.second->requestReset(0); kv.second->refine = 0; }
  for (auto& kv : parts_) { kv.second->requestReset(0); kv.second->refine = 0; }
}

std::shared_ptr<LightChunk> Lighting::get(ivec3 c) const {
  std::shared_lock<std::shared_mutex> lk(mu_);
  auto it = chunks_.find(c);
  return it == chunks_.end() ? nullptr : it->second;
}

bool Lighting::lightAt(ivec3 c, int face, vec3& out) const {
  auto lc = get(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
  if (!lc || lc->passes.load() == 0) return false;
  int32_t i = lc->find(cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1)), face);
  if (i < 0) return false;
  out = decodeLight(lc->enc[(size_t)i].load(std::memory_order_relaxed));
  return true;
}

bool Lighting::faceLights(ivec3 cpos, const std::function<void(int, int, vec3)>& f) const {
  auto lc = get(cpos);
  if (!lc || lc->passes.load() == 0 || !lc->enc) return false;
  for (uint64_t key : lc->lookup) {
    uint32_t e = lc->enc[(size_t)(key & 0xffffffffu)].load(std::memory_order_relaxed);
    if ((e >> 24) < 2) continue;  // nothing worked out for it yet
    f((int)(key >> 35), (int)((key >> 32) & 7), decodeLight(e));
  }
  return true;
}

uint32_t Lighting::lightStamp(ivec3 cpos) const {
  auto lc = get(cpos);
  return lc && lc->passes.load() > 0 ? lc->shown.load() + 1 : 0;
}

std::string Lighting::debugFace(ivec3 c, int face) const {
  auto lc = get(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
  if (!lc) return "no chunk";
  int32_t i = lc->find(cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1)), face);
  if (i < 0) return "no face";
  uint32_t e = lc->enc[(size_t)i].load();
  vec3 v = decodeLight(e);
  std::string r = strFormat("face %d/%zu enc %.4f %.4f %.4f a%u sub %d passes %d conv %d", i, lc->greedy, v.x, v.y, v.z, e >> 24, lc->sub,
                            lc->passes.load(), (int)lc->converged.load());
  size_t ss = (size_t)(lc->sub * lc->sub);
  for (size_t k = 0; k < ss && k < 4; k++) {
    vec3 a = lc->acc[(size_t)i * ss + k];
    vec2 vv = lc->vis[(size_t)i * ss + k];
    r += strFormat(" | t%zu %.4f s%d sun %.2f sky %.2f", k, (a.x + a.y + a.z) / 3, lc->samples[(size_t)i * ss + k], vv.x, vv.y);
  }
  {
    std::lock_guard<std::mutex> l(const_cast<std::mutex&>(lc->priMu));
    auto it = lc->priors.find((uint32_t)i);
    if (it != lc->priors.end()) r += strFormat(" prior k0 %d", it->second.k.empty() ? -1 : it->second.k[0]);
  }
  {
    size_t o = lc->blockOffset((size_t)i, lc->sub);
    r += " corners";
    for (size_t k = 0; k < 4; k++) {
      uint32_t e2 = lc->disp[o + k].load();
      vec3 d = decodeLight(e2);
      vec2 vv = unpackVis(e2 >> 24);
      r += strFormat(" %.4f(%.2f/%.2f)", (d.x + d.y + d.z) / 3, vv.x, vv.y);
    }
  }
  return r;
}

bool Lighting::lightDirAt(ivec3 c, int face, float& lampShare, vec3& lampMid, vec3& restDir) const {
  auto lc = get(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS));
  if (!lc || !lc->dirEnc) return false;
  int32_t i = lc->find(cidx(c.x & (CS - 1), c.y & (CS - 1), c.z & (CS - 1)), face);
  if (i < 0 || (size_t)i >= lc->fdir.size()) return false;
  const uint32_t e = lc->dirEnc[(size_t)i].load(), a = e >> 24;
  if (a == 0) return false;
  const vec3 v((float)(e & 255u), (float)((e >> 8) & 255u), (float)((e >> 16) & 255u));
  lampShare = a >= 128u ? (float)(a - 128u) / 127.0f : 0.0f;
  lampMid = a >= 128u ? lc->origin + (v - vec3(96, 96, 96)) * 0.5f : vec3(0, 0, 0);
  restDir = a >= 128u ? vec3(0, 0, 0) : (v - vec3(127.5f, 127.5f, 127.5f)) * (1.0f / 127.5f);
  return true;
}

std::string Lighting::debugCell(ivec3 cell) const {
  ivec3 cp(cell.x >> CS_BITS, cell.y >> CS_BITS, cell.z >> CS_BITS);
  std::shared_ptr<LightChunk> lc;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    auto it = chunks_.find(cp);
    if (it != chunks_.end()) lc = it->second;
  }
  char buf[512];
  if (!lc) return "no light chunk";
  snprintf(buf, sizeof buf, "chunk %d %d %d: %zu faces (%zu block), sub %d, passes %d, conv %d\n", cp.x, cp.y, cp.z, lc->faces.size(),
           lc->greedy, lc->sub, lc->passes.load(), (int)lc->converged.load());
  std::string r = buf;
  vec3 lo = cell.f() - lc->origin;
  const int ss = lc->sub * lc->sub;
  for (size_t i = 0; i < lc->faces.size(); i++) {
    const LightFace& f = lc->faces[i];
    vec3 c = vec3(f.x, f.y, f.z) / 16.0f;
    if (c.x < lo.x - 0.01f || c.y < lo.y - 0.01f || c.z < lo.z - 0.01f || c.x > lo.x + 1.01f || c.y > lo.y + 1.01f || c.z > lo.z + 1.01f) continue;
    vec3 e = decodeLight(lc->enc[i].load());
    snprintf(buf, sizeof buf, "  face %zu%s centre %.2f %.2f %.2f n %d %d %d kind %d enc %.3f %.3f %.3f (a%u) |", i, i < lc->greedy ? " block" : " model",
             c.x + lc->origin.x, c.y + lc->origin.y, c.z + lc->origin.z, f.nx, f.ny, f.nz, f.kind, e.x, e.y, e.z, lc->enc[i].load() >> 24);
    r += buf;
    for (int k = 0; k < ss && k < 9; k++) {
      vec3 a = lc->acc[i * (size_t)ss + (size_t)k];
      snprintf(buf, sizeof buf, " %.3f/%d", (a.x + a.y + a.z) / 3, lc->samples[i * (size_t)ss + (size_t)k]);
      r += buf;
    }
    r += "\n";
  }
  return r;
}

std::string Lighting::debugUnsettled(int max) const {
  std::vector<std::shared_ptr<LightChunk>> list;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    for (auto& kv : chunks_) list.push_back(kv.second);
    for (auto& kv : parts_) list.push_back(kv.second);
  }
  std::string r;
  int n = 0, shown = 0;
  for (auto& lc : list) {
    bool ok = lc->converged && lc->sceneStamp == stamp_ && !lc->busy.load() && !lc->uploadPending.load() && lc->sub == lc->want;
    if (ok || lc->faces.empty() || !lc->inView) continue;
    n++;
    if (shown++ >= max) continue;
    size_t ss = (size_t)(lc->sub * lc->sub);
    int low = 0, tgt = target(*lc);
    for (size_t i = 0; i < lc->faces.size(); i++)
      for (size_t k = 0; k < ss; k++) low += lc->samples[i * ss + k] < tgt;
    r += strFormat("\n  (%d %d %d)%s faces %zu conv %d stamp %d busy %d upload %d sub %d/%d passes %d cursor %u events %zu reset %d low %d priors %zu",
                   lc->cpos.x, lc->cpos.y, lc->cpos.z, lc->body ? " body" : "", lc->faces.size(), (int)lc->converged.load(),
                   (int)(lc->sceneStamp == stamp_), (int)lc->busy.load(), (int)lc->uploadPending.load(), lc->sub, lc->want, lc->passes.load(),
                   lc->cursor, lc->events.size(), lc->resetKeep.load(), low, lc->priors.size());
  }
  return strFormat("%d in view not settled", n) + r;
}

std::shared_ptr<LightChunk> Lighting::makeLC(const MeshData& md, int lightBase, std::shared_ptr<LightChunk> old) {
  auto lc = std::make_shared<LightChunk>();
  lc->cpos = md.cpos;
  lc->origin = (md.cpos * CS).f();
  lc->faces = md.faces;
  lc->lookup = md.lookup;
  lc->lightBase = lightBase;
  size_t n = lc->faces.size();
  while (lc->greedy < n && lc->faces[lc->greedy].kind == 0) lc->greedy++;
  lc->fdirs.resize(n);
  for (size_t i = 0; i < n; i++) {
    lc->fdirs[i] = faceDirs(lc->faces[i]);
    lc->dirCount[lc->fdirs[i]]++;
  }
  // planes of block faces (the mesher emits them direction by direction, slice by slice)
  lc->planeOf.resize(lc->greedy);
  for (size_t i = 0; i < lc->greedy; i++) {
    FaceGeo g = blockFaceGeo(lc->faces[i]);
    if (lc->planes.empty() || lc->planes.back().f != g.f || lc->planes.back().s != g.s)
      lc->planes.push_back({(uint32_t)i, (uint32_t)i, (uint8_t)g.f, (uint8_t)g.s});
    lc->planes.back().end = (uint32_t)i + 1;
    lc->planeOf[i] = (uint16_t)(lc->planes.size() - 1);
  }
  // keep the light detail the chunk had (edits re-mesh it; texels carry over by cell and face)
  int sub = 1;
  if (old && old->sub > 1 && old->detailBase >= 0 && n) {
    int base = ren_->detail.alloc((int)lightBlockSize(n, lc->greedy, old->sub));
    if (base >= 0) {
      sub = old->sub;
      lc->detailBase = base;
    }
  }
  lc->sub = sub;
  lc->want = sub;
  const size_t ss = (size_t)(sub * sub);
  lc->enc.reset(new std::atomic<uint32_t>[n ? n : 1]);
  lc->encVis.reset(new std::atomic<uint8_t>[n ? n : 1]);
  lc->fdir.assign(n, LightChunk::FaceDir());
  lc->dirEnc.reset(new std::atomic<uint32_t>[n ? n : 1]);
  for (size_t i = 0; i < n; i++) lc->dirEnc[i].store(0, std::memory_order_relaxed);
  lc->acc.assign(n * ss, vec3(0, 0, 0));
  lc->samples.assign(n * ss, 0);
  lc->vis.assign(n * ss, kVisGuess);
  const size_t bs = lc->blockSize(sub);
  lc->disp.reset(new std::atomic<uint32_t>[bs ? bs : 1]);
  lc->dirty.reset(new std::atomic<uint64_t>[(n + 63) / 64 + 1]);
  for (size_t k = 0; k < (n + 63) / 64 + 1; k++) lc->dirty[k].store(0, std::memory_order_relaxed);
  // first values: what the face had before (no flashing on edits), else a neighbour's typical level (no dark
  // flashes while streaming)
  // A face starts with a guess until it is lit: what faces facing the same way have in the chunk it replaces, or
  // in the chunks around it (streaming in, it then shows about the light it will get instead of a flat grey).
  // Bounce rays do not use guesses (alpha 0).
  vec3 dsum[7];
  int dcnt[7] = {};
  for (int k = 0; k < 7; k++) dsum[k] = vec3(0, 0, 0);
  auto gather = [&](const LightChunk& src) {
    size_t m = std::min<size_t>(src.faces.size(), src.greedy + 4096), step = std::max<size_t>(1, m / 2048);
    for (size_t j = 0; j < m; j += step) {
      uint32_t e = src.enc[j].load(std::memory_order_relaxed);
      if ((e >> 24) <= 1) continue;
      int dir = src.faces[j].kind >= 2 ? 6 : faceDir(src.faces[j]);
      vec3 v = decodeLight(e);
      dsum[dir] += v;
      dcnt[dir]++;
      dsum[6] += v;
      dcnt[6]++;
    }
  };
  if (old) gather(*old);
  else
    for (int f = 0; f < 6; f++) {
      auto nb = get(md.cpos + DIRS[f]);
      if (nb && !nb->faces.empty() && nb->passes.load() > 0) gather(*nb);
    }
  vec3 fallback = dcnt[6] ? dsum[6] / (float)dcnt[6] : ambientNow_ * (0.8f * exposureAmbient);  // (dark at night)
  uint32_t guess[7];
  for (int k = 0; k < 7; k++) guess[k] = encodeLightVis(dcnt[k] ? dsum[k] / (float)dcnt[k] : fallback, kVisGuess);
  auto guessOf = [&](size_t i) { return guess[lc->faces[i].kind >= 2 ? 6 : faceDir(lc->faces[i])]; };
  const bool oldSame = old && old->sub == sub && old->disp;
  std::vector<uint32_t> d(bs, guess[6]);
  for (size_t i = 0; i < n; i++) {
    uint32_t g = guessOf(i);
    lc->enc[i].store(g & 0x00ffffffu, std::memory_order_relaxed);
    lc->encVis[i].store((uint8_t)packVis(kVisGuess), std::memory_order_relaxed);
    vec3 v = decodeLight(g);
    for (size_t k = 0; k < ss; k++) lc->acc[i * ss + k] = v;
    size_t o = lc->blockOffset(i, sub), cnt = (size_t)((sub + 1) * (sub + 1));
    for (size_t k = 0; k < cnt; k++) d[o + k] = g;
  }
  if (old) {
    for (auto key : lc->lookup) {
      int cell = (int)(key >> 35), face = (int)((key >> 32) & 7);
      uint32_t ni = (uint32_t)(key & 0xffffffffu);
      int32_t oi = old->find(cell, face);
      if (oi < 0 || ni >= n) continue;
      size_t o = (size_t)oi;
      uint32_t e = old->enc[o].load(std::memory_order_relaxed);
      lc->enc[ni].store(e, std::memory_order_relaxed);
      const uint8_t ev = old->encVis[o].load(std::memory_order_relaxed);
      lc->encVis[ni].store(ev, std::memory_order_relaxed);
      // where its light comes from goes on as it was (a job may still be adding to the old means: no matter)
      if (o < old->fdir.size()) {
        lc->fdir[ni] = old->fdir[o];
        lc->dirEnc[ni].store(old->dirEnc[o].load(std::memory_order_relaxed), std::memory_order_relaxed);
      }
      if (oldSame && old->acc.size() >= (o + 1) * ss) {
        // the texels and their samples go on (the edit's own event says which of them to work out again)
        for (size_t k = 0; k < ss; k++) {
          lc->acc[ni * ss + k] = old->acc[o * ss + k];
          lc->samples[ni * ss + k] = old->samples[o * ss + k];
          lc->vis[ni * ss + k] = old->vis[o * ss + k];
        }
        if (!old->priors.empty()) {
          std::lock_guard<std::mutex> l(old->priMu);
          auto it = old->priors.find((uint32_t)o);
          if (it != old->priors.end()) lc->priors[ni] = it->second;
        }
        {
          size_t cnt = (size_t)((sub + 1) * (sub + 1));
          size_t no = lc->blockOffset(ni, sub), oo = old->blockOffset(o, sub);
          for (size_t k = 0; k < cnt; k++) d[no + k] = old->disp[oo + k].load(std::memory_order_relaxed);
          continue;
        }
      } else {
        // other detail: the face's light goes on as a start worth a couple of samples
        vec3 v = decodeLight(e);
        for (size_t k = 0; k < ss; k++) {
          lc->acc[ni * ss + k] = v;
          lc->samples[ni * ss + k] = (uint16_t)((e >> 24) ? keep(2) : 0);
          lc->vis[ni * ss + k] = unpackVis(ev);
        }
      }
      size_t no = lc->blockOffset(ni, sub), cnt = (size_t)((sub + 1) * (sub + 1));
      for (size_t k = 0; k < cnt; k++) d[no + k] = (e & 0x00ffffffu) | ((uint32_t)ev << 24);
    }
    lc->passes = old->passes.load();
    lc->refine = old->refine;
    lc->sceneStamp = old->sceneStamp;
    lc->litLevel = old->litLevel;
    std::lock_guard<std::mutex> l(old->evMu);
    // changes the old mesh had not applied yet, and those it applied lately (its job may still be applying them
    // to the texels copied above)
    for (const LightEvent& e : old->events) lc->addEvent(e);
    double now = nowSeconds();
    for (auto& r : old->recent)
      if (now - r.first < 3.0) lc->addEvent(r.second);
    lc->pendingEv = !lc->events.empty();
  }
  for (size_t k = 0; k < bs; k++) lc->disp[k].store(d[k], std::memory_order_relaxed);
  int base = sub > 1 ? lc->detailBase : lightBase;
  if (base >= 0 && bs) (sub > 1 ? ren_->detail : ren_->light).upload(base, d.data(), (int)bs);
  if (lightBase >= 0 && n) {
    std::vector<uint32_t> dd(n);
    for (size_t i = 0; i < n; i++) dd[i] = lc->dirEnc[i].load(std::memory_order_relaxed);
    ren_->light.upload(lightBase + (int)lightDirOffset(n), dd.data(), (int)n);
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
  // the faces around it changed shape: their corners may now meet these faces
  for (int f = 0; f < 6; f++) {
    auto nb = get(md.cpos + DIRS[f]);
    if (nb) nb->borderDirty.fetch_or((uint8_t)(1u << (f ^ 1)));
  }
}

void Lighting::onPartMeshed(uint64_t key, const MeshData& md, int lightBase, vec3 origin, vec4 q, vec3 pivot) {
  std::shared_ptr<LightChunk> old;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    auto it = parts_.find(key);
    if (it != parts_.end()) old = it->second;
  }
  auto lc = makeLC(md, lightBase, old);
  lc->origin = origin;
  lc->turned = q.x != 0 || q.y != 0 || q.z != 0 || q.w != 0;
  lc->q = lc->turned ? q : vec4(0, 0, 0, 1);
  lc->pivot = pivot;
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
void Lighting::onPartMoved(uint64_t key, vec3 origin, vec4 q, vec3 pivot) {
  std::shared_lock<std::shared_mutex> lk(mu_);
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  LightChunk& lc = *it->second;
  // read by the next job (a running job uses the old pose)
  lc.origin = origin;
  lc.turned = q.x != 0 || q.y != 0 || q.z != 0 || q.w != 0;
  lc.q = lc.turned ? q : vec4(0, 0, 0, 1);
  lc.pivot = pivot;
  it->second->requestReset(keep(2));
}

void Lighting::setBodies(std::vector<LightBody> b) {
  auto p = std::make_shared<const std::vector<LightBody>>(std::move(b));
  std::unique_lock<std::shared_mutex> lk(mu_);
  bodies_ = std::move(p);
}

// An event goes to the chunks it can change: those within reach of the box, and those along the shadow the box
// casts away from the sun.
void Lighting::eventToChunks(const LightEvent& e) {
  const float R = e.reach + 32;
  ivec3 c0(ifloor(e.mn.x - R) >> CS_BITS, ifloor(e.mn.y - R) >> CS_BITS, ifloor(e.mn.z - R) >> CS_BITS);
  ivec3 c1(ifloor(e.mx.x + R) >> CS_BITS, ifloor(e.mx.y + R) >> CS_BITS, ifloor(e.mx.z + R) >> CS_BITS);
  std::vector<ivec3> cs;
  for (int z = c0.z; z <= c1.z; z++)
    for (int y = c0.y; y <= c1.y; y++)
      for (int x = c0.x; x <= c1.x; x++) cs.push_back(ivec3(x, y, z));
  if (e.sunDir.y > 0.02f) {
    vec3 c = (e.mn + e.mx) * 0.5f;
    for (float t = 16; t < 220; t += 16) {
      vec3 p = c - e.sunDir * t;
      ivec3 cp(ifloor(p.x) >> CS_BITS, ifloor(p.y) >> CS_BITS, ifloor(p.z) >> CS_BITS);
      for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) cs.push_back(cp + ivec3(dx, dy, dz));
    }
  }
  std::sort(cs.begin(), cs.end(), [](const ivec3& a, const ivec3& b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z; });
  cs.erase(std::unique(cs.begin(), cs.end()), cs.end());
  std::shared_lock<std::shared_mutex> lk(mu_);
  for (ivec3 c : cs) {
    auto it = chunks_.find(c);
    if (it != chunks_.end()) it->second->addEvent(e);
  }
  vec3 bmn = e.mn - vec3(R, R, R), bmx = e.mx + vec3(R, R, R);
  for (auto& kv : parts_) {
    vec3 o = kv.second->origin;
    if (o.x > bmx.x || o.y > bmx.y || o.z > bmx.z || o.x + CS < bmn.x || o.y + CS < bmn.y || o.z + CS < bmn.z) continue;
    kv.second->addEvent(e);
  }
}

void Lighting::onRegionChanged(vec3 mn, vec3 mx, float reach) { eventToChunks({mn, mx, sunNow_, reach}); }

void Lighting::onChunkRemoved(ivec3 c) {
  std::unique_lock<std::shared_mutex> lk(mu_);
  auto it = chunks_.find(c);
  if (it == chunks_.end()) return;
  releaseDetail(*it->second);
  chunks_.erase(it);
}

void Lighting::onBlockChanged(ivec3 p, bool glow) {
  vec3 a = p.f();
  eventToChunks({a, a + vec3(1, 1, 1), sunNow_, glow ? 28.0f : 0.0f});
}

void Lighting::onBlocksChanged(const std::vector<ivec3>& cells, float reach) {
  // one box per chunk the cells are in
  std::unordered_map<ivec3, std::pair<ivec3, ivec3>, IVec3Hash> boxes;
  for (ivec3 p : cells) {
    ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
    auto it = boxes.find(c);
    if (it == boxes.end()) boxes.emplace(c, std::make_pair(p, p));
    else {
      ivec3& a = it->second.first;
      ivec3& b = it->second.second;
      a = ivec3(std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z));
      b = ivec3(std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z));
    }
  }
  for (auto& kv : boxes) eventToChunks({kv.second.first.f(), (kv.second.second + ivec3(1, 1, 1)).f(), sunNow_, reach});
}

// The changes near a chunk, applied by its job (it owns the samples). Every face within reach of what changed
// (32 voxels past its box, plus what its light reaches) or whose sun ray passes it is worked out again. Path
// tracing keeps what each texel had as a "prior" worth two samples: it is what is drawn while new samples come in,
// so nothing flashes, and it is taken out again exactly once the texel has its new samples (a room that was sealed
// goes all the way to black, not to some of the light it had). Faces further away keep everything.
void Lighting::applyEvents(LightChunk& lc, int tgt) {
  (void)tgt;
  std::vector<LightEvent> evs;
  {
    std::lock_guard<std::mutex> l(lc.evMu);
    lc.pendingEv = false;
    if (lc.events.empty()) return;
    evs.swap(lc.events);
    // kept a while: if the chunk is meshed again while this job works, the new mesh applies them too
    double now = nowSeconds();
    lc.recent.erase(std::remove_if(lc.recent.begin(), lc.recent.end(), [&](const std::pair<double, LightEvent>& r) { return now - r.first > 3.0; }),
                    lc.recent.end());
    for (const LightEvent& e : evs)
      if (lc.recent.size() < 64) lc.recent.push_back({now, e});
  }
  const bool pt = mode_ == 1;
  const size_t n = lc.faces.size(), ss = (size_t)(lc.sub * lc.sub);
  bool any = false;
  for (size_t i = 0; i < n; i++) {
    const LightFace& f = lc.faces[i];
    vec3 p = lc.origin + vec3(f.x, f.y, f.z) / 16.0f;
    bool hit = false, lamp = false;  // lamp: a lamp came or went within its reach
    for (const LightEvent& e : evs) {
      vec3 q(std::max(std::max(e.mn.x - p.x, p.x - e.mx.x), 0.0f), std::max(std::max(e.mn.y - p.y, p.y - e.mx.y), 0.0f),
             std::max(std::max(e.mn.z - p.z, p.z - e.mx.z), 0.0f));
      const float dq = length(q);
      if (dq < 32 + e.reach) {
        hit = true;
        lamp = lamp || (e.reach > 0 && dq < e.reach + 1.0f);
        if (lamp) break;
        continue;
      }
      if (e.sunDir.y > 0.02f) {
        vec3 mid = (e.mn + e.mx) * 0.5f, w = mid - p;
        float t = dot(w, e.sunDir);
        if (t > 0 && t < 220 && length(w - e.sunDir * t) < length(e.mx - e.mn) * 0.5f + 1.5f) hit = true;
      }
    }
    if (!hit) continue;
    any = true;
    // where its light comes from: worked out again too, the old means worth no more than its samples keep (what is
    // drawn stays until the new ones are in); a lamp that came or went is left out of them at once (no highlight of
    // a lamp that is gone)
    if (i < lc.fdir.size()) {
      LightChunk::FaceDir& F = lc.fdir[i];
      F.w = std::min(F.w, pt ? 2.0f * (float)ss : 0.0f);
      if (lamp || !pt) F.lampE = 0;
    }
    uint32_t e0 = lc.enc[i].load(std::memory_order_relaxed);
    if (!pt) {
      for (size_t k = 0; k < ss; k++) lc.samples[i * ss + k] = 0;
      lc.enc[i].store(e0 & 0x00ffffffu, std::memory_order_relaxed);
      continue;
    }
    LightChunk::Prior P;
    bool has = false;
    for (size_t k = 0; k < ss; k++) {
      uint16_t& sk = lc.samples[i * ss + k];
      uint16_t kk = (uint16_t)std::min<int>(sk, 2);
      sk = kk;
      has = has || kk > 0;
    }
    if (has) {
      P.val.assign(lc.acc.begin() + (long)(i * ss), lc.acc.begin() + (long)((i + 1) * ss));
      P.k.assign(lc.samples.begin() + (long)(i * ss), lc.samples.begin() + (long)((i + 1) * ss));
      std::lock_guard<std::mutex> l(lc.priMu);
      lc.priors[(uint32_t)i] = std::move(P);
    } else {
      std::lock_guard<std::mutex> l(lc.priMu);
      lc.priors.erase((uint32_t)i);
    }
    // alpha 1: only the prior so far (bounce rays count it as dark), 0: nothing at all (they wait)
    lc.enc[i].store((e0 & 0x00ffffffu) | (has ? 0x01000000u : 0u), std::memory_order_relaxed);
  }
  if (any) {
    lc.converged = false;
    if (lc.cursor != 0) lc.sweepNeed = true;
  }
}

// One slice of a sweep over a chunk's faces: every texel that still needs samples gets one more. Faces that
// can be seen refine all their N x N texels; hidden ones refine one texel at a time and stop once the face
// as a whole has the samples a plain texel would get, which is all bounce rays need of them.
// A light job: works through a batch of chunks (nearest first) for about a frame and a half, so workers stay
// busy between frames even when the game runs slowly, then hands the rest back to the scheduler. While some
// chunks have not been lit at all, a chunk lit once makes way for the next: light is everywhere first, then
// refined.
void Lighting::runJob(std::vector<std::shared_ptr<LightChunk>> batch, SkyState sky, int mode, int tgt0, double budgetSec) {
  double tStart = nowSeconds();
  std::shared_ptr<const std::vector<LightBody>> allBodies;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    allBodies = bodies_;
  }
  Tracer tr(world_, this);
  std::vector<LightBody> near;
  std::vector<Emitter> ems;
  for (auto& lc : batch) {
    if (nowSeconds() - tStart < budgetSec) {
      const int tgt = mode == 1 ? std::min(4000, tgt0 << lc->refine) : 1;
      uint8_t bd = lc->borderDirty.exchange(0);
      if (bd) refreshBorder(*lc, bd, tgt);
      if (lc->converged.load() && lc->events.empty() && lc->resetKeep.load() < 0) {
        lc->busy.store(false, std::memory_order_release);
        continue;
      }
      near.clear();
      if (allBodies) {
        vec3 c0 = lc->origin - vec3(64, 64, 64), c1 = lc->origin + vec3(CS + 64, CS + 64, CS + 64);
        for (const LightBody& b : *allBodies) {
          if (b.mx.x < c0.x || b.mn.x > c1.x || b.mx.y < c0.y || b.mn.y > c1.y || b.mx.z < c0.z || b.mn.z > c1.z) continue;
          near.push_back(b);
        }
      }
      tr.bodies = &near;
      gatherEmitters(*lc, tr, ems);
      const int p0 = lc->passes.load();
      for (;;) {
        bool more = runSlice(*lc, tr, ems, sky, mode, tgt);
        if (!more || lc->converged.load() || nowSeconds() - tStart > budgetSec) break;
        if (p0 == 0 && lc->passes.load() > 0 && unlit_.load() > 0) break;  // lit once: the others first
      }
    }
    lc->busy.store(false, std::memory_order_release);
  }
  jobMicros_ += (uint64_t)((nowSeconds() - tStart) * 1e6);
  running_--;
}

// the glowing cells in and around a chunk (the 3 x 3 x 3 chunks around its centre)
void Lighting::gatherEmitters(const LightChunk& lc, Tracer& tr, std::vector<Emitter>& ems) {
  const Registry& reg = world_->reg();
  vec3 origin = lc.origin;
  ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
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
          vec3 c0 = (cp * CS).f() + vec3((float)x, (float)y, (float)z);
          vec3 glo, ghi;
          glowBounds(reg, st, glo, ghi);
          ems.push_back({c0 + (glo + ghi) * 0.5f, (ghi - glo) * 0.5f, em, c0, s, st.glowLayers});
        }
      }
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

// The start of a slice: a reset or the changes asked for are applied, and a new sweep starts afresh. Returns the
// view (directions that can be seen) this slice works with.
uint8_t Lighting::slicePrelude(LightChunk& lc, int tgt) {
  size_t n = lc.faces.size();
  if (lc.cursor >= n) lc.cursor = 0;
  int keepN = lc.resetKeep.exchange(-1);
  if (keepN >= 0) {
    for (auto& s : lc.samples) s = std::min<uint16_t>(s, (uint16_t)keepN);
    // (where light comes from: the old means worth as much as the samples kept, half a sample a texel at least, so
    // that what is drawn changes only as the new samples come in)
    const float wk = std::max((float)keepN, 0.5f) * (float)(lc.sub * lc.sub);
    for (auto& F : lc.fdir) F.w = std::min(F.w, wk);
  }
  if (keepN >= 0) {  // starting over (the sun moved, the mode changed): priors no longer apply
    std::lock_guard<std::mutex> l(lc.priMu);
    lc.priors.clear();
  }
  if (keepN == 0)
    for (size_t i = 0; i < lc.faces.size(); i++) lc.enc[i].store(lc.enc[i].load(std::memory_order_relaxed) & 0x00ffffffu, std::memory_order_relaxed);
  applyScale(lc);
  if (lc.cursor == 0) {
    lc.sweepMask = 0x3f;
    lc.sweepNeed = false;
  } else if (keepN >= 0) {
    lc.sweepNeed = true;  // faces before the cursor were reset too: sweep again
  }
  applyEvents(lc, tgt);
  const uint8_t view = lc.view.load();
  if (lc.sub > 1) lc.sweepMask &= view;  // one texel per face: every face is refined in full anyway
  return view;
}

// The texels of face i that get a sample this sweep (false: none). Faces that can be seen refine all their N x N
// texels; hidden ones refine one texel at a time and stop once the face as a whole has the samples a plain texel
// would get, which is all bounce rays need of them.
bool Lighting::pickTexels(LightChunk& lc, size_t i, uint8_t view, bool pt, bool firstPass, int tgt, std::vector<int>& ks,
                          LightChunk::Prior*& pr, bool& seen) {
  const int sub = lc.sub, ss = sub * sub;
  const size_t b0 = i * (size_t)ss;
  seen = ss == 1 || (lc.fdirs[i] & view);
  pr = nullptr;
  ks.clear();
  // the very first path-traced pass lights every other block face (a checkerboard): the corners in between
  // come from the faces around them, so the whole chunk shows light twice as soon; the next pass does the rest
  if (pt && firstPass && i < lc.greedy) {
    FaceGeo g = blockFaceGeo(lc.faces[i]);
    if ((g.u + g.v) & 1) {
      lc.sweepNeed = true;
      return false;
    }
  }
  // the old light this face keeps until its new samples are in (see applyEvents)
  if (pt && !lc.priors.empty()) {
    std::lock_guard<std::mutex> l(lc.priMu);
    auto it = lc.priors.find((uint32_t)i);
    if (it != lc.priors.end()) pr = &it->second;
  }
  if (seen) {
    for (int k = 0; k < ss; k++)
      if (lc.samples[b0 + (size_t)k] < tgt || (pr && pr->k[(size_t)k] > 0)) ks.push_back(k);
  } else {
    int tot = 0, best = 0, bs = INT_MAX, c0 = (sub / 2) * sub + sub / 2;
    for (int j = 0; j < ss; j++) {
      int k = (c0 + j) % ss, sk = lc.samples[b0 + (size_t)k];
      tot += sk;
      if (sk < bs) { bs = sk; best = k; }
    }
    if (tot < tgt) ks.push_back(best);
  }
  return !ks.empty();
}

// One more sample in a texel (the first path-traced one is the fixed sky estimate, worth two). Once it has enough
// new samples, its prior comes out again.
// sv: how much of the sun (x) and of the sky (y) this sample saw, below 0 when it did not look (see LightChunk::vis):
// the sun averaged like the light, the sky taken from the samples that trace it (the fixed sky rays).
void Lighting::addSample(LightChunk& lc, size_t si, int k, uint16_t s0, bool fresh, vec3 Lsum, vec2 sv, bool pt, LightChunk::Prior* pr,
                         bool seen, int tgt) {
  vec3 out;
  vec2& V = lc.vis[si];
  if (!pt) {
    out = Lsum;
    lc.samples[si] = 1;
    if (sv.x >= 0) V.x = sv.x;
  } else {
    float wNew = fresh ? 2.0f : 1.0f;
    out = (lc.acc[si] * (float)s0 + Lsum * wNew) / ((float)s0 + wNew);
    if (sv.x >= 0) V.x = (V.x * (float)s0 + sv.x * wNew) / ((float)s0 + wNew);
    lc.samples[si] = (uint16_t)std::min<int>(s0 + (int)wNew, 4000);
  }
  if (sv.y >= 0) V.y = sv.y;
  lc.acc[si] = out;
  if (pr && seen && pr->k[(size_t)k] > 0 && lc.samples[si] >= tgt) {
    int kk = pr->k[(size_t)k], sN = lc.samples[si];
    vec3 c = (lc.acc[si] * (float)sN - pr->val[(size_t)k] * (float)kk) / (float)(sN - kk);
    lc.acc[si] = vec3(std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f));
    lc.samples[si] = (uint16_t)(sN - kk);
    pr->k[(size_t)k] = 0;
  }
}

// After a face's samples: the face texel (read by bounce rays) is the average of the sub-texels with light, without
// priors; priors that are all out go; the sweep goes on while the face needs more. ds: where the light of these
// samples came from (it goes into the face's direction means, see LightChunk::FaceDir).
void Lighting::finishFace(LightChunk& lc, size_t i, LightChunk::Prior* pr, bool seen, int tgt, const LightDirSum& ds) {
  if (ds.w > 0 && i < lc.fdir.size()) {
    addDirSum(lc.fdir[i], ds);
    lc.dirEnc[i].store(dirTexel(lc.fdir[i]), std::memory_order_relaxed);
  }
  const int ss = lc.sub * lc.sub;
  const size_t b0 = i * (size_t)ss;
  auto cleanOf = [&](int k, vec3& c) -> bool {
    size_t t = b0 + (size_t)k;
    int sk = lc.samples[t], kk = pr ? pr->k[(size_t)k] : 0;
    if (kk == 0) { c = lc.acc[t]; return sk > 0 || ss == 1; }
    if (sk <= kk) return false;
    c = (lc.acc[t] * (float)sk - pr->val[(size_t)k] * (float)kk) / (float)(sk - kk);
    c = vec3(std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f));
    return true;
  };
  if (pr && !seen) {
    // a face out of view (one texel at a time): once it has its samples, every prior comes out together
    int tot = 0;
    for (int k = 0; k < ss; k++) tot += lc.samples[b0 + (size_t)k];
    if (tot >= tgt) {
      vec3 avg(0, 0, 0);
      int na = 0;
      for (int k = 0; k < ss; k++) {
        vec3 c;
        if (cleanOf(k, c)) { avg += c; na++; }
      }
      if (na) avg = avg / (float)na;
      for (int k = 0; k < ss; k++) {
        size_t t = b0 + (size_t)k;
        int kk = pr->k[(size_t)k];
        if (!kk) continue;
        vec3 c;
        if (cleanOf(k, c)) { lc.acc[t] = c; lc.samples[t] = (uint16_t)(lc.samples[t] - kk); }
        else { lc.acc[t] = avg; lc.samples[t] = 0; }
        pr->k[(size_t)k] = 0;
      }
    }
  }
  vec3 sum(0, 0, 0);
  int cnt = 0, tot = 0;
  bool need = false, left = false;
  for (int k = 0; k < ss; k++) {
    int sk = lc.samples[b0 + (size_t)k];
    tot += sk;
    bool kp = pr && pr->k[(size_t)k] > 0;
    left = left || kp;
    need = need || sk < tgt || kp;
    vec3 c;
    if (cleanOf(k, c)) { sum += c; cnt++; }
  }
  if (cnt) lc.enc[i].store(encodeLight(sum / (float)cnt), std::memory_order_relaxed);
  {
    vec2 vs(0, 0);
    for (int k = 0; k < ss; k++) vs = vs + lc.vis[b0 + (size_t)k];
    lc.encVis[i].store((uint8_t)packVis(vs * (1.0f / (float)ss)), std::memory_order_relaxed);
  }
  if (pr && !left) {
    std::lock_guard<std::mutex> l(lc.priMu);
    lc.priors.erase((uint32_t)i);
  }
  if (seen ? need : (tot < tgt || left)) lc.sweepNeed = true;
}

// The end of a slice: what changed is drawn, and a finished sweep either starts another or the chunk has converged.
bool Lighting::endSlice(LightChunk& lc, size_t i, uint32_t lo, uint32_t hi, int tgt) {
  if (lo < hi) updateDisplay(lc, lo, hi, tgt, true);
  bool more = true;
  if (i >= lc.faces.size()) {
    lc.cursor = 0;
    lc.passes++;
    if (!lc.sweepNeed) {
      lc.viewDone = lc.sweepMask;
      lc.converged = true;
      if (lc.resetKeep.load() >= 0) lc.converged = false;  // reset requested meanwhile
      {
        std::lock_guard<std::mutex> l(lc.evMu);
        if (!lc.events.empty()) lc.converged = false;
      }
      more = !lc.converged;
    }
  } else {
    lc.cursor = (uint32_t)i;
  }
  return more;
}

// The light a bounce ray that left lc brings back from face hf of cell hc (state hs). False: that face has no light
// to give yet, and the sample waits for it.
bool Lighting::bounceLight(const LightChunk& lc, ivec3 hc, int hf, uint32_t hs, const SkyState& sky, vec3& L) {
  const Registry& reg = world_->reg();
  vec3 alb = hs ? reg.state(hs).albedo : vec3(0.3f, 0.3f, 0.3f);
  ivec3 hcp(hc.x >> CS_BITS, hc.y >> CS_BITS, hc.z >> CS_BITS);
  std::shared_ptr<LightChunk> otherSp;
  const LightChunk* other = &lc;
  if (lc.body || hcp != lc.cpos) {
    otherSp = get(hcp);
    other = otherSp.get();
  }
  if (!other) {
    // a neighbour whose light isn't there yet (about to be meshed): wait for it, so nothing leaks into a sealed
    // room. Past the loaded edge, guess: that includes a loaded chunk that will not be meshed (World::meshSoon: one
    // high on a mountain beside a column loaded less high), which would never get light
    ivec3 dc = hcp - lc.cpos;
    if (!lc.body && std::abs(dc.x) <= 1 && std::abs(dc.y) <= 1 && std::abs(dc.z) <= 1 && world_->meshSoon(hcp)) return false;
    L += alb * sky.ambient * (0.15f * sky.daylight);
    return true;
  }
  if (other->passes.load() == 0 && other != &lc) return false;
  int32_t li = other->find(cidx(hc.x & (CS - 1), hc.y & (CS - 1), hc.z & (CS - 1)), hf);
  if (li >= 0) {
    uint32_t e = other->enc[(size_t)li].load(std::memory_order_relaxed);
    // nothing known there yet, or only light from before a change (it may be gone: a sealed room goes
    // black): wait for it
    if ((e >> 24) <= 1) return false;
    // a neighbour with changes it has not applied yet: wait for them, for a second at most (something moving all the
    // time, a body carried around, must not hold the light around it back for good)
    if (other != &lc && other->pendingEv.load(std::memory_order_relaxed) &&
        (int64_t)(nowSeconds() * 1000.0) - other->pendingSince.load(std::memory_order_relaxed) < 1000)
      return false;
    L += alb * decodeLight(e);
  }
  return true;
}

// a bounce ray that escaped: sky radiance (dimmer toward the horizon / below)
vec3 Lighting::skyLight(vec3 d, const SkyState& sky) const {
  vec3 sc = sky.skyColor(d);
  vec3 lin(sc.x * sc.x, sc.y * sc.y, sc.z * sc.z);
  float horizon = d.y < 0 ? 0.25f : 1.0f;
  return lin * (1.6f * horizon) * exposureAmbient * (0.15f + 0.85f * sky.daylight) + sky.glow;
}

bool Lighting::runSlice(LightChunk& lc, Tracer& tr, const std::vector<Emitter>& ems, const SkyState& sky, int mode, int tgt) {
  const Registry& reg = world_->reg();
  const float R = 28.0f;  // emitter reach
  vec3 origin = lc.origin;
  // a turned body's part: its pose as it is now (the main thread may move it meanwhile)
  PartPose pose{origin, lc.pivot, lc.q};
  const PartPose* xf = lc.turned ? &pose : nullptr;
  ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
  const bool pt = mode == 1;
  size_t n = lc.faces.size();
  const uint8_t view = slicePrelude(lc, tgt);
  const bool firstPass = lc.passes.load() == 0;
  Rng rng(mix64(((uint64_t)(uint32_t)ccen.x * 73856093u) ^ ((uint64_t)(uint32_t)ccen.y * 19349663u) ^
                ((uint64_t)(uint32_t)ccen.z * 83492791u) ^ ((uint64_t)lc.passes.load() << 40) ^ ((uint64_t)lc.cursor << 20) ^
                (uint64_t)(uintptr_t)&lc));
  vec3 sunDir = sky.sunDir;
  bool sunUp = (sky.sunColor.x + sky.sunColor.y + sky.sunColor.z) > 0.01f;
  const std::array<vec3, 13>& kSkyDirs = skyDirs();
  const int sub = lc.sub, ss = sub * sub;
  const long budget = pt ? 6000 : 1500;  // texel evaluations per job: ~10-60 ms of work even on a phone
  long done = 0;
  uint32_t lo = UINT32_MAX, hi = 0;
  size_t i = lc.cursor;
  std::vector<int> ks;
  ks.reserve((size_t)ss);
  for (; i < n && done < budget; i++) {
    const size_t b0 = i * (size_t)ss;
    LightChunk::Prior* pr = nullptr;
    bool seen = true;
    if (!pickTexels(lc, i, view, pt, firstPass, tgt, ks, pr, seen)) continue;
    const LightFace& f = lc.faces[i];
    const FaceFrame g = faceFrame(f, xf ? vec3(0, 0, 0) : origin);
    const vec3 nrm = xf ? qrot(xf->q, g.nrm) : g.nrm;
    LightDirSum ds;  // where the light of its samples comes from (not for a turned body's faces: the shader has none)
    for (int k : ks) {
    const size_t si = b0 + (size_t)k;
    const uint16_t s0 = lc.samples[si];
    vec3 pts[4];
    const int np = openTexelPoints(tr, f, g, xf ? vec3(0, 0, 0) : origin, sub, k, pt, rng, pts, xf);
    if (np == 0) {
      // covered all over (not seen either): it keeps the light it has. No new sample can take the place of old light
      // kept there (a prior), so that goes at once: else the face would want samples for good and its chunk would be
      // swept again and again (a body at rest: its bottom face, on the floor, after it landed)
      if (pr) pr->k[(size_t)k] = 0;
      addSample(lc, si, k, s0, s0 == 0, lc.acc[si], vec2(-1, -1), pt, nullptr, seen, tgt);
      continue;
    }
    vec3 p = pts[0];
    vec3 Lsum(0, 0, 0);
    vec2 sv(0.0f, -1.0f);  // the sun and sky it sees (see LightChunk::vis)
    LightDirSum one;       // where this sample's light came from
    bool skip = false;  // the bounce hit a face not lit yet: no sample this time (it would only add a guess)
    // --- sun / moon
    float cs = dot(nrm, sunDir);
    if (sunUp && cs > 0) {
      vec3 d = sunDir;
      if (pt) {
        d = normalize(sunDir + vec3(rng.nextf() - 0.5f, rng.nextf() - 0.5f, rng.nextf() - 0.5f) * 0.06f);
        cs = std::max(0.0f, dot(nrm, d));
      }
      vec3 lit(0, 0, 0);  // what of each colour gets through (coloured glass casts coloured shadows)
      for (int k2 = 0; k2 < np; k2++)
        if (!tr.trace(pts[k2], d, 220.0f)) lit += tr.tint;
      Lsum += sky.sunColor * lit * (cs / (float)np);
      sv.x = std::min(1.0f, lum(lit) / (float)np);
    }
    // --- sky + bounce
    // the first sample, and the first after a change (no bounce: it would wait on faces that changed too)
    const bool fresh = s0 == 0 || (pr && s0 <= pr->k[(size_t)k]);
    if (!pt || fresh) {
      // shadows mode / first PT sample: fixed sky rays in front of the face (ambient occlusion + sky light).
      // Shadows mode lets occluded directions return a little light so overhangs are dim, never pitch black;
      // path tracing adds nothing that is not there (its bounces bring the light in).
      vec3 vis(0, 0, 0), visDir(0, 0, 0);
      float wsum = 0;
      int si2 = 0;
      for (const vec3& sd : kSkyDirs) {
        float c = dot(sd, nrm);
        if (c <= 0.05f) continue;
        float wgt = c * (0.6f + 0.4f * sd.y);
        wsum += wgt;
        if (!tr.trace(pts[(si2++) % np], sd, 28.0f)) {
          vis += tr.tint * wgt;
          visDir += sd * (wgt * lum(tr.tint));
        }
      }
      vis = wsum > 0 ? vis / wsum : vec3(0, 0, 0);
      visDir = wsum > 0 ? visDir / wsum : vec3(0, 0, 0);
      if (nrm.y < -0.5f) {  // undersides only see light bounced off the ground
        vis = vis * 0.5f;
        visDir = visDir * 0.5f;
      }
      sv.y = std::min(1.0f, lum(vis));
      const float floor0 = pt ? 0.0f : 0.08f, part = pt ? 1.0f : 0.92f;
      const vec3 S = sky.ambient * vec3(floor0 + part * vis.x, floor0 + part * vis.y, floor0 + part * vis.z) * exposureAmbient;
      Lsum += S;
      // (the floor of shadows mode comes from all around: its mean direction is two thirds of the normal)
      one.restE = lum(S);
      one.restM = (nrm * (floor0 * 0.667f) + visDir * part) * (lum(sky.ambient) * exposureAmbient);
    } else {
      vec3 d = cosineSample(nrm, rng);
      ivec3 hc;
      int hf = 0;
      bool onBody = false;
      vec3 C(0, 0, 0);  // what came back
      if (!tr.trace(p, d, 56.0f, &hc, &hf, true, &onBody)) C = skyLight(d, sky) * tr.tint;
      else if (onBody) C = lc.acc[si] * 0.4f;  // bounce off a rigid body: about as lit as this face is
      else {
        const vec3 T = tr.tint;  // (through water, glass: the bounced light comes back tinted)
        vec3 B(0, 0, 0);
        skip = !bounceLight(lc, hc, hf, tr.stateAt(hc), sky, B);
        C = B * T;
      }
      Lsum += C;
      one.restE = lum(C);
      one.restM = d * one.restE;
    }
    // --- emitters (direct, shadowed)
    int ei = 0;
    for (const Emitter& e : ems) {
      vec3 pe = pts[(ei++) % np];
      vec3 tp = e.pos;
      if (pt) tp += vec3((rng.nextf() * 2 - 1) * e.half.x, (rng.nextf() * 2 - 1) * e.half.y, (rng.nextf() * 2 - 1) * e.half.z) * 0.9f;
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
      // shadow ray: up to where it enters the emitter's own cell (whatever is right next to the light, a table
      // top under a lantern, still casts its shadow), then through that cell against everything but the glowing
      // part (a lantern set into a table top: the top still shades the floor); faces of the glowing cell itself
      // need none
      vec3 rel = pe - e.cell;
      bool inside = rel.x > -1e-3f && rel.y > -1e-3f && rel.z > -1e-3f && rel.x < 1.001f && rel.y < 1.001f && rel.z < 1.001f;
      if (!inside) {
        float tEnter;
        int fc;
        bool enters = rayBox(pe, l, e.cell, e.cell + vec3(1, 1, 1), tEnter, fc);
        float maxT = enters ? tEnter - 1e-3f : d;
        if (maxT > 1e-3f) {
          if (tr.trace(pe, l, maxT, nullptr, nullptr, false)) continue;
          contrib = contrib * tr.tint;  // a lamp behind coloured glass
        }
        float th;
        int hf;
        if (enters && rayCellLight(reg, e.state, e.cell, pe, l, std::max(0.0f, tEnter), th, hf, e.glow) && th < d) continue;
      }
      Lsum += contrib;
      const float cl = lum(contrib);
      one.lampE += cl;
      one.lampP += (e.pos - origin) * cl;  // (the lamp's middle, not the point picked on it: exact for one lamp)
    }
    if (skip) {
      lc.sweepNeed = true;
      continue;
    }
    addSample(lc, si, k, s0, fresh, Lsum, sv, pt, pr, seen, tgt);
    if (!xf) {
      const float dw = pt && fresh ? 2.0f : 1.0f;
      ds.w += dw;
      ds.lampE += one.lampE * dw;
      ds.lampP += one.lampP * dw;
      ds.restE += one.restE * dw;
      ds.restM += one.restM * dw;
    }
    }  // sub-texels
    finishFace(lc, i, pr, seen, tgt, ds);
    done += (long)ks.size();
    lo = std::min(lo, (uint32_t)i);
    hi = (uint32_t)i + 1;
  }
  evals_ += (uint64_t)done;
  jobEvals_ += (uint64_t)done;
  rays_ += tr.steps / 8 + 1;
  tr.steps = 0;
  return endSlice(lc, i, lo, hi, tgt);
}

// ---------------------------------------------------------------------------------------- GPU light tasks
// A GPU light task is one slice of a chunk's sweep: its texels are picked and their sample points made on a
// worker (gpuGen), the rays traced on the GPU, and the results added up on a worker again (gpuFinish), with the
// same bookkeeping as runSlice. The chunk stays busy all along, so nothing else touches its samples meanwhile.
struct GpuSlice {
  std::shared_ptr<LightChunk> lc;
  SkyState sky;
  int tgt = 1, prio = 30;
  uint64_t epoch = 0;
  uint32_t start = 0;  // the cursor it began at (a cancelled slice starts there again)
  size_t end = 0;      // where it stopped
  struct Face { uint32_t i, first, count; bool seen; };
  struct Tex { uint16_t k, s0; bool fresh, covered; ivec3 cell; };  // covered: see openTexelPoints
  std::vector<Face> faces;
  std::vector<Tex> texels;
};

void Lighting::gpuGen(std::shared_ptr<GpuSlice> sl) {
  LightChunk& lc = *sl->lc;
  auto letGo = [&]() {
    lc.busy.store(false, std::memory_order_release);
    gpuGenPending_--;
    gpuTasks_--;
  };
  if (sl->epoch != gpuEpoch_.load() || !gpu_) { letGo(); return; }
  const int tgt = sl->tgt;
  uint8_t bd = lc.borderDirty.exchange(0);
  if (bd) refreshBorder(lc, bd, tgt);
  if (lc.converged.load() && lc.events.empty() && lc.resetKeep.load() < 0) { letGo(); return; }
  Tracer tr(world_, this);
  std::vector<Emitter> ems;
  gatherEmitters(lc, tr, ems);
  const uint8_t view = slicePrelude(lc, tgt);
  const bool firstPass = lc.passes.load() == 0;
  sl->start = lc.cursor;
  vec3 origin = lc.origin;
  ivec3 ccen(ifloor(origin.x + CS / 2) >> CS_BITS, ifloor(origin.y + CS / 2) >> CS_BITS, ifloor(origin.z + CS / 2) >> CS_BITS);
  Rng rng(mix64(((uint64_t)(uint32_t)ccen.x * 73856093u) ^ ((uint64_t)(uint32_t)ccen.y * 19349663u) ^
                ((uint64_t)(uint32_t)ccen.z * 83492791u) ^ ((uint64_t)lc.passes.load() << 40) ^ ((uint64_t)lc.cursor << 20) ^
                (uint64_t)(uintptr_t)&lc));
  auto b = std::make_shared<GpuBatch>();
  b->sunDir = sl->sky.sunDir;
  b->sunUp = (sl->sky.sunColor.x + sl->sky.sunColor.y + sl->sky.sunColor.z) > 0.01f;
  b->seed = rng.nextu();
  b->chunk = ccen;
  b->emitters.reserve(ems.size());
  for (const Emitter& e : ems) b->emitters.push_back({e.pos, gpu_->emitterShape(e.state, e.glow), e.half, e.em, e.cell});
  const int sub = lc.sub, ss = sub * sub;
  const size_t n = lc.faces.size();
  size_t i = lc.cursor;
  long done = 0;
  std::vector<int> ks;
  vec3 pts[4];
  for (; i < n && done < kGpuSlice; i++) {
    LightChunk::Prior* pr = nullptr;
    bool seen = true;
    if (!pickTexels(lc, i, view, true, firstPass, tgt, ks, pr, seen)) continue;
    const LightFace& f = lc.faces[i];
    const FaceFrame g = faceFrame(f, origin);
    const uint32_t nb = (uint32_t)(uint8_t)f.nx | ((uint32_t)(uint8_t)f.ny << 8) | ((uint32_t)(uint8_t)f.nz << 16);
    sl->faces.push_back({(uint32_t)i, (uint32_t)sl->texels.size(), (uint32_t)ks.size(), seen});
    for (int k : ks) {
      const uint16_t s0 = lc.samples[i * (size_t)ss + (size_t)k];
      const bool covered = openTexelPoints(tr, f, g, origin, sub, k, true, rng, pts) == 0;
      const bool fresh = s0 == 0 || (pr && s0 <= pr->k[(size_t)k]);
      b->samples.push_back({{pts[0].x, pts[0].y, pts[0].z}, nb | (fresh ? kGpuFresh : 0u)});
      sl->texels.push_back({(uint16_t)k, s0, fresh, covered, ivec3(ifloor(pts[0].x), ifloor(pts[0].y), ifloor(pts[0].z))});
    }
    done += (long)ks.size();
  }
  sl->end = i;
  gpuSliceAvg_ = (gpuSliceAvg_.load() * 7 + (long long)b->samples.size()) / 8;
  if (b->samples.empty()) {
    gpuGenPending_--;
    gpuFinish(sl, nullptr);
    return;
  }
  b->done = [this, sl](const std::shared_ptr<GpuBatch>& bb) {
    if (!bb->ok) gpuFinish(sl, bb);  // (cheap: the main thread does it right away)
    else g_jobs.submit([this, sl, bb] { gpuFinish(sl, bb); }, sl->prio);
  };
  gpu_->submit(b);
  gpuGenPending_--;
}

void Lighting::gpuFinish(std::shared_ptr<GpuSlice> sl, std::shared_ptr<GpuBatch> b) {
  LightChunk& lc = *sl->lc;
  if (b && !b->ok) {
    // not traced (cancelled, or the camera moved away meanwhile): these faces come again with the next slice
    lc.cursor = sl->start;
    lc.busy.store(false, std::memory_order_release);
    gpuTasks_--;
    return;
  }
  const double t0 = nowSeconds();
  const int tgt = sl->tgt;
  const SkyState& sky = sl->sky;
  const int ss = lc.sub * lc.sub;
  uint32_t lo = UINT32_MAX, hi = 0;
  long done = 0;
  if (b) {
    Tracer tr(world_, this);  // (the states of the cells bounce rays hit)
    const vec3 origin = lc.origin;
    const float skyLum = lum(sky.ambient) * exposureAmbient;
    for (const GpuSlice::Face& F : sl->faces) {
      const size_t i = F.i, b0 = i * (size_t)ss;
      const vec3 fn = faceFrame(lc.faces[i], vec3(0, 0, 0)).nrm;
      const float csun = dot(fn, sky.sunDir);  // (what the GPU's sun term has in it)
      LightChunk::Prior* pr = nullptr;
      if (!lc.priors.empty()) {
        std::lock_guard<std::mutex> l(lc.priMu);
        auto it = lc.priors.find((uint32_t)i);
        if (it != lc.priors.end()) pr = &it->second;
      }
      LightDirSum ds;
      for (uint32_t t = F.first; t < F.first + F.count; t++) {
        const GpuSlice::Tex& T = sl->texels[t];
        const GpuResult& R = b->results[t];
        const size_t si = b0 + T.k;
        if (T.covered) {
          if (pr) pr->k[(size_t)T.k] = 0;  // (old light kept there goes at once: see runSlice)
          addSample(lc, si, T.k, T.s0, T.s0 == 0, lc.acc[si], vec2(-1, -1), true, nullptr, F.seen, tgt);
          continue;
        }
        vec3 Lsum = sky.sunColor * R.sun + R.lamps;
        vec2 sv(csun > 0.02f ? std::min(1.0f, lum(R.sun) / csun) : 0.0f, T.fresh ? std::min(1.0f, lum(R.sky)) : -1.0f);
        bool skip = false;
        vec3 C(0, 0, 0);  // the sky's or the bounce's light
        if (T.fresh) C = sky.ambient * R.sky * exposureAmbient;
        else if (R.kind == 1) C = skyLight(R.dir, sky) * R.tint;
        else if (R.kind == 2) C = lc.acc[si] * 0.4f;
        else if (R.kind == 3) {
          ivec3 hc = T.cell + R.cell;
          vec3 B(0, 0, 0);
          skip = !bounceLight(lc, hc, R.face, tr.stateAt(hc), sky, B);
          C = B * R.tint;
        }
        Lsum += C;
        if (skip) {
          lc.sweepNeed = true;
          continue;
        }
        addSample(lc, si, T.k, T.s0, T.fresh, Lsum, sv, true, pr, F.seen, tgt);
        // where it came from: the lamps' middle (relative to the sample's point), the bounce's way (a fresh sample's
        // sky rays are not told apart: the sky in front of the face)
        const float dw = T.fresh ? 2.0f : 1.0f, cl = lum(R.lamps), cr = lum(C);
        const GpuSample& S = b->samples[t];
        ds.w += dw;
        ds.lampE += cl * dw;
        ds.lampP += (vec3(S.p[0], S.p[1], S.p[2]) + R.lampAt - origin) * (cl * dw);
        ds.restE += cr * dw;
        ds.restM += (T.fresh ? skyMeanDir(fn) * (lum(R.sky) * skyLum) : R.dir * cr) * dw;
      }
      finishFace(lc, i, pr, F.seen, tgt, ds);
      done += (long)F.count;
      lo = std::min(lo, (uint32_t)i);
      hi = (uint32_t)i + 1;
    }
  }
  evals_ += (uint64_t)done;
  endSlice(lc, sl->end, lo, hi, tgt);
  gpuFinishMicros_ += (uint64_t)((nowSeconds() - t0) * 1e6);
  lc.busy.store(false, std::memory_order_release);
  gpuTasks_--;
}

// ------------------------------------------------------------------------------------- what is drawn
// The corners of the block faces of plane P (see the top of lighting.h). A corner averages the texels around it:
// 2 x 2, or 4 x 4 while any of the nearest four still has few samples, tent weighted, each weighted by how sure it
// is (its samples). Texels of the neighbouring chunks count as settled. Faces that have no light of their own yet
// (the first pass skips every other one) take the average of their corners for bounce rays.
// onlySides: recompute only the faces on these chunk sides (a neighbour changed), 0 = all.
// a model face in a block face plane: direction, slice (as the block faces of that plane have it), cell across it
static inline uint32_t modelPlaneKey(int f, int s, int u, int v) {
  return (((uint32_t)f * 64u + (uint32_t)(s + 1)) * 32u + (uint32_t)u) * 32u + (uint32_t)v;
}
static void buildModelNeighbours(LightChunk& lc);

void Lighting::computePlane(LightChunk& lc, const LightChunk::Plane& P, int tgt, uint8_t* sidesTouched, uint8_t onlySides) {
  const int N = lc.sub, M = N + 1;
  const size_t ss = (size_t)(N * N);
  const int f = P.f, n = f >> 1, U = kAxU[f], V = kAxV[f];
  const bool pt = mode_ == 1;
  const int thr = pt ? std::max(3, tgt / 3) : 1;
  const float tgtHalf = pt ? std::max(1.0f, tgt * 0.5f) : 1.0f;
  // the plane: 36 x 36 cells (two beyond the chunk on every side). Entries: -1 nothing, -2 not looked up yet,
  // >= 0 a face of this chunk; a neighbour chunk's face is slot * 2^24 + index + 2^30
  static thread_local std::vector<int32_t> grid;
  grid.assign(36 * 36, -1);
  for (int y = 0; y < 36; y++)
    for (int x = 0; x < 36; x++)
      if (x < 2 || x >= 34 || y < 2 || y >= 34) grid[(size_t)(y * 36 + x)] = lc.body ? -1 : -2;
  for (uint32_t i = P.start; i < P.end; i++) {
    FaceGeo g = blockFaceGeo(lc.faces[i]);
    grid[(size_t)((g.v + 2) * 36 + g.u + 2)] = (int32_t)i;
  }
  // the model faces that lie in this plane (a stair's top step in a floor) count where no block face is
  if (!lc.mnBuilt) buildModelNeighbours(lc);
  auto mLo = std::lower_bound(lc.mPlane.begin(), lc.mPlane.end(), std::make_pair(modelPlaneKey(f, P.s, 0, 0), 0u));
  auto mHi = std::lower_bound(lc.mPlane.begin(), lc.mPlane.end(), std::make_pair(modelPlaneKey(f, P.s + 1, 0, 0), 0u));
  for (auto it = mLo; it != mHi; ++it) {
    const int u = (int)((it->first >> 5) & 31u), v = (int)(it->first & 31u);
    int32_t& e = grid[(size_t)((v + 2) * 36 + u + 2)];
    if (e == -1) e = (int32_t)it->second;
  }
  std::shared_ptr<LightChunk> nbs[9];
  bool fetched[9] = {};
  auto cellAt = [&](int cu, int cv) -> int32_t {
    if (cu < -2 || cu > 33 || cv < -2 || cv > 33) return -1;
    int32_t& e = grid[(size_t)((cv + 2) * 36 + cu + 2)];
    if (e != -2) return e;
    int du = cu < 0 ? -1 : cu >= CS ? 1 : 0, dv = cv < 0 ? -1 : cv >= CS ? 1 : 0;
    int slot = (dv + 1) * 3 + (du + 1);
    if (!fetched[slot]) {
      ivec3 o(0, 0, 0);
      o[U] = du;
      o[V] = dv;
      nbs[slot] = get(lc.cpos + o);
      fetched[slot] = true;
    }
    e = -1;
    if (nbs[slot] && nbs[slot]->passes.load() > 0) {
      int c[3];
      c[n] = P.s;
      c[U] = cu - du * CS;
      c[V] = cv - dv * CS;
      int32_t j = nbs[slot]->find(cidx(c[0], c[1], c[2]), f);
      if (j >= 0 && (size_t)j < nbs[slot]->greedy) e = (1 << 30) + (slot << 24) + j;
    }
    return e;
  };
  // texel (a, b) in sub-texel units across the plane: value and how sure it is
  vec2 tvis(0, 0);  // (what texel() found last: its sun and sky, see LightChunk::vis)
  auto texel = [&](int a, int b, vec3& v, float& conf, int& smp) -> bool {
    int fa = floorDiv(a, N), fb = floorDiv(b, N);
    int32_t e = cellAt(fa, fb);
    if (e == -1) return false;
    if (e < (1 << 30)) {
      size_t k = (size_t)e * ss + (size_t)((b - fb * N) * N + (a - fa * N));
      v = lc.acc[k];
      tvis = lc.vis[k];
      smp = lc.samples[k];
      conf = smp == 0 ? 0.08f : std::min(1.0f, 0.25f + smp / tgtHalf);
    } else {
      const LightChunk& o = *nbs[(e >> 24) & 63];
      uint32_t en = o.enc[(size_t)(e & 0xffffff)].load(std::memory_order_relaxed);
      v = decodeLight(en);
      tvis = unpackVis(o.encVis[(size_t)(e & 0xffffff)].load(std::memory_order_relaxed));
      conf = (en >> 24) ? 1.0f : 0.08f;
      smp = 1 << 14;
    }
    return true;
  };
  for (uint32_t i = P.start; i < P.end; i++) {
    FaceGeo g = blockFaceGeo(lc.faces[i]);
    uint8_t sides = 0;
    if (g.u == 0) sides |= (uint8_t)(1u << (U * 2 + 1));
    if (g.u == CS - 1) sides |= (uint8_t)(1u << (U * 2));
    if (g.v == 0) sides |= (uint8_t)(1u << (V * 2 + 1));
    if (g.v == CS - 1) sides |= (uint8_t)(1u << (V * 2));
    if (onlySides && !(sides & onlySides)) continue;
    if (sidesTouched) *sidesTouched |= sides;
    const size_t o = lc.blockOffset(i, N);
    vec3 cornerSum(0, 0, 0);
    for (int gy = 0; gy <= N; gy++)
      for (int gx = 0; gx <= N; gx++) {
        const int X = g.u * N + gx, Y = g.v * N + gy;
        // the nearest four decide how wide to look
        int r = 1;
        if (pt) {
          for (int b = Y - 1; b <= Y && r == 1; b++)
            for (int a = X - 1; a <= X; a++) {
              vec3 v;
              float c;
              int sm;
              if (texel(a, b, v, c, sm) && sm < thr) { r = 2; break; }
            }
        }
        vec3 sum(0, 0, 0);
        vec2 vsum(0, 0);
        float wsum = 0;
        for (int b = Y - r; b < Y + r; b++) {
          float wb = (b == Y - 1 || b == Y) ? 2.0f : 1.0f;
          for (int a = X - r; a < X + r; a++) {
            float wa = (a == X - 1 || a == X) ? 2.0f : 1.0f;
            vec3 v;
            float c;
            int sm;
            if (!texel(a, b, v, c, sm)) continue;
            const vec2 tv = tvis;
            if (r == 2 && (wa < 2 || wb < 2)) {
              // an outer texel counts only when the face between it and the corner is there (no light through walls)
              vec3 v2;
              float c2;
              int s2;
              if (!texel(std::clamp(a, X - 1, X), std::clamp(b, Y - 1, Y), v2, c2, s2)) continue;
            }
            float w = wa * wb * c;
            sum += v * w;
            vsum = vsum + tv * w;
            wsum += w;
          }
        }
        vec3 val = wsum > 0 ? sum / wsum : lc.acc[(size_t)i * ss];
        vec2 vv = wsum > 0 ? vsum * (1.0f / wsum) : lc.vis[(size_t)i * ss];
        lc.disp[o + (size_t)(gy * M + gx)].store(encodeLightVis(val, vv), std::memory_order_relaxed);
        if ((gx == 0 || gx == N) && (gy == 0 || gy == N)) cornerSum += val;
      }
    if (pt && lc.passes.load() == 0) {
      // skipped by the first pass (every other face): the faces around it say what it gets, for bounce rays
      int tot = 0;
      for (size_t k = 0; k < ss; k++) tot += lc.samples[(size_t)i * ss + k];
      if (tot == 0) lc.enc[i].store((encodeLight(cornerSum * 0.25f) & 0x00ffffffu) | 0x02000000u, std::memory_order_relaxed);
    }
    markDirty(lc, i);
  }
  if (!onlySides)
    for (auto it = mLo; it != mHi; ++it) {  // (they average this plane's block faces: the two meet without a seam)
      displayModelFace(lc, it->second, tgt);
      markDirty(lc, it->second);
    }
}

// The faces in the same plane around each model face, for displayModelFace: model faces of the same main axis and
// side, normals within ~14 degrees, planes within 0.1 voxel; and, for a model face that lies in a block face plane
// (axis-aligned, within 0.1 of it), the block faces of that plane. Cells up to two away across the axis (the
// denoiser looks that far while few samples are in). Also the model faces in block face planes (LightChunk::mPlane).
static void buildModelNeighbours(LightChunk& lc) {
  lc.mnBuilt = true;
  const size_t g0 = lc.greedy, m = lc.faces.size() - g0;
  lc.mnStart.assign(m + 1, 0);
  lc.mnList.clear();
  lc.mPlane.clear();
  if (m == 0) return;
  struct K { uint64_t key; uint32_t t; };
  auto keyOf = [](int axs, int cu, int cv) {
    return ((uint64_t)axs << 32) | ((uint64_t)(uint16_t)(cu + 1024) << 16) | (uint64_t)(uint16_t)(cv + 1024);
  };
  std::vector<K> keys(m);
  std::vector<vec3> nrm(m);
  std::vector<float> plane(m);
  std::vector<int> axs(m), cu(m), cv(m), slice(m);  // slice: the block face plane it lies in (-2: none)
  for (size_t t = 0; t < m; t++) {
    const FaceFrame g = faceFrame(lc.faces[g0 + t], vec3(0, 0, 0));
    nrm[t] = g.nrm;
    plane[t] = dot(g.nrm, g.lc0);
    axs[t] = g.ax * 2 + (g.nrm[g.ax] < 0 ? 1 : 0);
    cu[t] = (int)g.cellU;
    cv[t] = (int)g.cellV;
    keys[t] = {keyOf(axs[t], cu[t], cv[t]), (uint32_t)t};
    slice[t] = -2;
    const float at = g.lc0[g.ax], k = std::round(at);
    if (std::fabs(g.nrm[g.ax]) > 0.999f && std::fabs(at - k) <= 0.1f && k >= 0 && k <= CS && cu[t] >= 0 && cu[t] < CS &&
        cv[t] >= 0 && cv[t] < CS) {
      slice[t] = (axs[t] & 1) == 0 ? (int)k - 1 : (int)k;  // (as a block face's: the cell whose face it is)
      lc.mPlane.push_back({modelPlaneKey(axs[t], slice[t], cu[t], cv[t]), (uint32_t)(g0 + t)});
    }
  }
  std::sort(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.key < b.key || (a.key == b.key && a.t < b.t); });
  std::sort(lc.mPlane.begin(), lc.mPlane.end());
  lc.mnList.reserve(m * 4);
  for (size_t t = 0; t < m; t++) {
    lc.mnStart[t] = (uint32_t)lc.mnList.size();
    const int ax = axs[t] >> 1, U = kAxU[axs[t]], V = kAxV[axs[t]];
    for (int dv = -2; dv <= 2; dv++)
      for (int du = -2; du <= 2; du++) {
        if (!du && !dv) continue;
        const uint32_t tag = ((uint32_t)(du + 2) << 26) | ((uint32_t)(dv + 2) << 29);
        if (slice[t] != -2) {  // a block face there in the same plane
          int c[3];
          c[ax] = slice[t];
          c[U] = cu[t] + du;
          c[V] = cv[t] + dv;
          if (c[0] >= 0 && c[0] < CS && c[1] >= 0 && c[1] < CS && c[2] >= 0 && c[2] < CS) {
            const int32_t j = lc.find(cidx(c[0], c[1], c[2]), axs[t]);
            if (j >= 0 && (size_t)j < g0) {
              lc.mnList.push_back((uint32_t)j | tag);
              continue;
            }
          }
        }
        const uint64_t k = keyOf(axs[t], cu[t] + du, cv[t] + dv);
        auto it = std::lower_bound(keys.begin(), keys.end(), k, [](const K& a, uint64_t v) { return a.key < v; });
        for (; it != keys.end() && it->key == k; ++it) {
          const size_t o = it->t;
          if (dot(nrm[o], nrm[t]) < 0.97f || std::fabs(plane[o] - plane[t]) > 0.1f) continue;
          lc.mnList.push_back((uint32_t)(g0 + o) | tag);
          break;
        }
      }
  }
  lc.mnStart[m] = (uint32_t)lc.mnList.size();
}

// What a model face shows: its (N+1) x (N+1) light corners on the voxel face grid across its main axis, each the
// weighted average of the texels around it, on this face and on the faces next to it in the same plane (see
// buildModelNeighbours), exactly as the corners of block faces are (see computePlane): the 2 x 2 texels around the
// corner, or 4 x 4 while one of those has few samples, each weighted by how sure it is; an outer texel counts only
// when the texel between it and the corner is there (no light around a corner through a wall).
void Lighting::displayModelFace(LightChunk& lc, size_t i, int tgt) {
  const int N = lc.sub, M = N + 1;
  const size_t ss = (size_t)(N * N);
  const bool pt = mode_ == 1;
  const int thr = pt ? std::max(3, tgt / 3) : 1;
  const float tgtHalf = pt ? std::max(1.0f, tgt * 0.5f) : 1.0f;
  int32_t tab[25];
  for (int32_t& x : tab) x = -1;
  tab[12] = (int32_t)i;
  const size_t t = i - lc.greedy;
  for (uint32_t e = lc.mnStart[t]; e < lc.mnStart[t + 1]; e++) {
    const uint32_t v = lc.mnList[e];
    const int slot = (int)(v >> 29) * 5 + (int)((v >> 26) & 7u);
    if (tab[slot] < 0) tab[slot] = (int32_t)(v & 0x03ffffffu);
  }
  vec2 tvis(0, 0);  // (what at() found last: its sun and sky)
  auto at = [&](int U, int V, vec3& val, float& conf, int& smp) -> bool {
    const int cu = floorDiv(U, N), cv = floorDiv(V, N);
    if (cu < -2 || cu > 2 || cv < -2 || cv > 2) return false;
    const int32_t f = tab[(cv + 2) * 5 + cu + 2];
    if (f < 0) return false;
    const size_t k = (size_t)f * ss + (size_t)((V - cv * N) * N + (U - cu * N));
    val = lc.acc[k];
    tvis = lc.vis[k];
    smp = lc.samples[k];
    conf = smp == 0 ? 0.08f : std::min(1.0f, 0.25f + smp / tgtHalf);
    return true;
  };
  const size_t o = lc.blockOffset(i, N);
  for (int Y = 0; Y <= N; Y++)
    for (int X = 0; X <= N; X++) {
      vec3 v, v2;
      float c, c2;
      int sm, s2;
      int r = 1;
      if (pt)
        for (int b = Y - 1; b <= Y && r == 1; b++)
          for (int a = X - 1; a <= X; a++)
            if (at(a, b, v, c, sm) && sm < thr) { r = 2; break; }
      vec3 sum(0, 0, 0);
      vec2 vsum(0, 0);
      float wsum = 0;
      for (int b = Y - r; b < Y + r; b++) {
        const float wb = (b == Y - 1 || b == Y) ? 2.0f : 1.0f;
        for (int a = X - r; a < X + r; a++) {
          const float wa = (a == X - 1 || a == X) ? 2.0f : 1.0f;
          if (!at(a, b, v, c, sm)) continue;
          const vec2 tv = tvis;
          if (r == 2 && (wa < 2 || wb < 2) && !at(std::clamp(a, X - 1, X), std::clamp(b, Y - 1, Y), v2, c2, s2)) continue;
          const float w = wa * wb * c;
          sum += v * w;
          vsum = vsum + tv * w;
          wsum += w;
        }
      }
      const int sx = std::min(X, N - 1), sy = std::min(Y, N - 1);
      const vec3 val = wsum > 0 ? sum / wsum : lc.acc[i * ss + (size_t)(sy * N + sx)];
      const vec2 vv = wsum > 0 ? vsum * (1.0f / wsum) : lc.vis[i * ss + (size_t)(sy * N + sx)];
      lc.disp[o + (size_t)(Y * M + X)].store(encodeLightVis(val, vv), std::memory_order_relaxed);
    }
}

void Lighting::updateDisplay(LightChunk& lc, uint32_t lo, uint32_t hi, int tgt, bool notify) {
  if (lo >= hi || !lc.disp) return;
  if (hi > lc.greedy) {
    // model faces: those that changed and the ones around them (they average each other)
    if (!lc.mnBuilt) buildModelNeighbours(lc);
    static thread_local std::vector<uint32_t> todo;
    todo.clear();
    for (size_t i = std::max<size_t>(lo, lc.greedy); i < hi; i++) {
      todo.push_back((uint32_t)i);
      const size_t t = i - lc.greedy;
      for (uint32_t e = lc.mnStart[t]; e < lc.mnStart[t + 1]; e++) todo.push_back(lc.mnList[e] & 0x03ffffffu);
    }
    std::sort(todo.begin(), todo.end());
    todo.erase(std::unique(todo.begin(), todo.end()), todo.end());
    for (uint32_t i : todo) {
      if (i < lc.greedy) continue;  // (a block face beside it: its plane does it)
      displayModelFace(lc, i, tgt);
      markDirty(lc, i);
    }
  }
  if (lo < lc.greedy) {
    uint8_t sides = 0;
    int p0 = lc.planeOf[lo], p1 = lc.planeOf[std::min<size_t>(hi, lc.greedy) - 1];
    for (int p = p0; p <= p1; p++) computePlane(lc, lc.planes[(size_t)p], tgt, &sides);
    if (notify && sides && !lc.body)
      for (int f = 0; f < 6; f++)
        if (sides & (1u << f)) {
          auto nb = get(lc.cpos + DIRS[f]);
          if (nb) nb->borderDirty.fetch_or((uint8_t)(1u << (f ^ 1)));
        }
  }
  lc.uploadPending.store(true, std::memory_order_release);
}

void Lighting::refreshBorder(LightChunk& lc, uint8_t sides, int tgt) {
  if (!lc.disp || lc.body) return;
  bool any = false;
  for (const auto& P : lc.planes) {
    int U = kAxU[P.f], V = kAxV[P.f];
    uint8_t across = (uint8_t)((3u << (U * 2)) | (3u << (V * 2)));
    if (!(sides & across)) continue;
    computePlane(lc, P, tgt, nullptr, (uint8_t)(sides & across));
    any = true;
  }
  if (any) lc.uploadPending.store(true, std::memory_order_release);
}

void Lighting::update(const Camera& cam, const SkyState& sky, float frameDt) {
  if (!world_) return;
  sunNow_ = sky.sunDir;
  ambientNow_ = sky.ambient;
  // environment change (sun moved / day-night) -> everything needs another look
  // (the moon: its light changes with its phase and as it rises and sets, by small amounts that matter at night)
  const float lightNow = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z + sky.ambient.x + sky.ambient.y + sky.ambient.z;
  bool lightMoved = false;
  if (lastDaylight_ < 0 || length(sky.sunDir - lastSun_) > 0.05f || std::fabs(sky.daylight - lastDaylight_) > 0.05f ||
      std::fabs(lightNow - lastLight_) > 0.15f * std::max(lightNow, lastLight_) + 1e-4f) {
    lastSun_ = sky.sunDir;
    lastDaylight_ = sky.daylight;
    lastLight_ = lightNow;
    stamp_++;
    lightMoved = true;
  }
  std::vector<std::shared_ptr<LightChunk>> list;
  {
    std::shared_lock<std::shared_mutex> lk(mu_);
    list.reserve(chunks_.size() + parts_.size());
    for (auto& kv : chunks_) list.push_back(kv.second);
    for (auto& kv : parts_) list.push_back(kv.second);
  }
  // The sky's light level changed (the sun going down, the time set from noon to midnight): every chunk's light is
  // scaled to the new level at once, near or far, so nothing keeps daylight while it waits for its turn to be traced
  // again, and bounce rays never pick it up from there. Faces' light (what bounce rays read) is scaled here, the
  // texels and what is drawn by a short job (or the chunk's own job, if one is running). A big jump also starts the
  // samples over.
  if (lightMoved)
    for (auto& lc : list) {
      const float lv = lc->litLevel;
      if (!(lv > 0) || lc->faces.empty()) continue;
      const float sc = lightNow / lv;
      if (sc > 0.9f && sc < 1.1f) continue;
      lc->litLevel = lightNow;
      lc->addScale(sc);
      if (lc->enc)
        for (size_t i = 0; i < lc->faces.size(); i++) {
          const uint32_t e = lc->enc[i].load(std::memory_order_relaxed);
          lc->enc[i].store((encodeLight(decodeLight(e) * sc) & 0x00ffffffu) | (e & 0xff000000u), std::memory_order_relaxed);
        }
      if (sc > 2.5f || sc < 0.4f) {
        lc->sceneStamp = stamp_;
        lc->requestReset(0);
      }
      bool idle = false;
      if (lc->busy.compare_exchange_strong(idle, true)) {
        scaling_++;
        g_jobs.submit([this, lc]() {
          applyScale(*lc);
          lc->busy.store(false, std::memory_order_release);
          scaling_--;
        }, 20);
      }
    }
  double now = nowSeconds();
  // what the camera can see of each chunk: frustum, and which face directions can face it
  int inView = 0, unlit = 0;
  for (auto& lc : list) {
    vec3 mn = lc->origin - cam.pos, mx = mn + vec3(CS, CS, CS);
    if (lc->turned) {  // (somewhere around its centre)
      vec3 c = lc->toWorld(vec3(CS / 2, CS / 2, CS / 2)) - cam.pos;
      mn = c - vec3(28, 28, 28);
      mx = c + vec3(28, 28, 28);
    }
    vec3 dv(std::max(std::max(mn.x, -mx.x), 0.0f), std::max(std::max(mn.y, -mx.y), 0.0f), std::max(std::max(mn.z, -mx.z), 0.0f));
    lc->dist = length(dv);
    bool fr = cam.frustum.boxVisible(mn - vec3(1, 1, 1), mx + vec3(1, 1, 1));
    if (fr && occ_ && !lc->body && !occ_->visible(lc->cpos)) fr = false;  // behind solid ground
    lc->inView = fr;
    inView += fr;
    if (lc->passes.load() == 0 && !lc->faces.empty()) unlit++;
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
    if (lc->turned) v = fr ? 0x3f : 0;  // (its faces point every way)
    lc->view.store(v, std::memory_order_relaxed);
    // faces that were refined only to one texel came into view: refine them in detail
    if (lc->sub > 1 && (v & ~lc->viewDone.load()) && lc->converged.load() && !lc->busy.load()) lc->converged = false;
  }
  unlit_ = unlit;
  // uploads of what changed, within a per-frame budget (big detail blocks would otherwise stall a phone's frame)
  std::vector<uint32_t> buf;
  long ub = kUploadBudget;
  size_t L = list.size();
  for (size_t j = 0; j < L && ub > 0; j++) {
    auto& lc = list[(uploadRot_ + j) % L];
    if (!lc->uploadPending.exchange(false, std::memory_order_acquire)) continue;
    const int N = lc->sub;
    const int base = N > 1 ? lc->detailBase : lc->lightBase;
    const size_t n = lc->faces.size(), words = (n + 63) / 64;
    size_t runA = 0, runB = 0;  // faces [runA, runB) waiting to go up as one range
    auto flush = [&]() {
      if (runB <= runA) return;
      size_t ta = lc->blockOffset(runA, N), tb = lc->blockOffset(runB, N);
      buf.resize(tb - ta);
      for (size_t k = ta; k < tb; k++) buf[k - ta] = lc->disp[k].load(std::memory_order_relaxed);
      if (base >= 0) (N > 1 ? ren_->detail : ren_->light).upload(base + (int)ta, buf.data(), (int)buf.size());
      ub -= (long)buf.size();
      uploaded_ += buf.size();
      // and where their light comes from (in the plain block, whatever the detail)
      if (lc->lightBase >= 0) {
        buf.resize(runB - runA);
        for (size_t i = runA; i < runB; i++) buf[i - runA] = lc->dirEnc[i].load(std::memory_order_relaxed);
        ren_->light.upload(lc->lightBase + (int)(lightDirOffset(n) + runA), buf.data(), (int)buf.size());
        ub -= (long)buf.size();
        uploaded_ += buf.size();
      }
      lc->shown++;
      runA = runB = 0;
    };
    for (size_t w = 0; w < words; w++) {
      if (ub <= 0) {  // out of budget: the rest goes next frame
        for (size_t w2 = w; w2 < words; w2++)
          if (lc->dirty[w2].load(std::memory_order_relaxed)) { lc->uploadPending = true; break; }
        break;
      }
      uint64_t bits = lc->dirty[w].exchange(0, std::memory_order_acquire);
      while (bits) {
        int b = __builtin_ctzll(bits);
        bits &= bits - 1;
        size_t i = w * 64 + (size_t)b;
        if (i >= n) break;
        if (runB == i && runB > runA) runB = i + 1;
        else {
          flush();
          runA = i;
          runB = i + 1;
        }
      }
    }
    flush();
  }
  uploadRot_ = L ? (uploadRot_ + 1) % L : 0;
  // light detail and Auto
  if (now - detailClock_ > 0.25) {
    detailClock_ = now;
    balanceDetail(list, cam);
  }
  // GPU light tracing (path traced mode, desktop OpenGL 4.3): made when first wanted, let go when not
  bool gpuOn = false;
  if (mode_ == 1 && gpuWanted_ && !gpuFailed_ && ren_ && g_jobs.threadCount() > 0) {
    if (!gpu_) {
      gpu_ = std::make_unique<GpuTracer>();
      if (!gpu_->init(world_->reg())) {
        gpu_.reset();
        gpuFailed_ = true;
        logInfo("GPU light tracing is not available here: the CPU traces light");
      }
    }
    gpuOn = gpu_ != nullptr;
  } else if (gpu_) {
    dropGpu();
  }
  if (gpuOn) {
    std::shared_ptr<const std::vector<LightBody>> bnow;
    {
      std::shared_lock<std::shared_mutex> lk(mu_);
      bnow = bodies_;
    }
    gpu_->frame(*world_, cam.pos, bnow);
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
  // measured work rate (texel evaluations per second): one worker's rate times the workers allowed, plus what the
  // GPU gets through in its share of each frame
  {
    uint64_t us = jobMicros_.exchange(0), ev = jobEvals_.exchange(0);
    rateUs_ += us;
    rateEv_ += ev;
    if (rateUs_ > 400000) {
      double perWorker = (double)rateEv_ / ((double)rateUs_ * 1e-6);
      cpuRate_ = cpuRate_ > 0 ? cpuRate_ * 0.6 + perWorker * 0.4 : perWorker;
      rateUs_ = rateEv_ = 0;
    }
    double r = cpuRate_ * jobLimit_;
    if (gpuOn && gpu_->stats.rate > 0) r += gpu_->stats.rate * gpu_->budgetMs * 1e-3 / std::max(busyFrame_, 1 / 240.0f);
    if (r > 0) evalRate_ = r;
  }
  evalsTotal_ += evals_.exchange(0);
  // how many new GPU tasks: enough to keep about two frames of samples waiting for the GPU
  int gpuNew = 0;
  if (gpuOn) {
    long long avg = std::max<long long>(256, gpuSliceAvg_.load());
    long long want = 2LL * gpu_->stats.cap - gpu_->waiting() - (long long)gpuGenPending_.load() * avg;
    if (want > 0) gpuNew = (int)std::min<long long>(256, want / avg + 1);
  }
  // schedule: never lit first (everywhere gets light soon), then in view and nearest first
  if (running_ < jobLimit_ || gpuNew > 0) {
    struct Cand { float d; std::shared_ptr<LightChunk> lc; };
    std::vector<Cand> cands;
    for (auto& lc : list) {
      if (lc->busy.load() || lc->faces.empty()) continue;
      bool stale = lc->sceneStamp != stamp_;
      bool border = lc->borderDirty.load() != 0;
      if (lc->converged && !stale && !border) continue;
      float d = lc->dist;
      if (cull_ && !lc->inView) d += 64;     // out of view: after what you look at
      if (lc->passes.load() > 0) d += 2000;  // lit once already: after the chunks that have no light at all
      if (stale && lc->converged) d += 40;   // re-lighting for sun movement is less urgent than new chunks
      if (lc->converged && !stale) d -= 1000;  // only its corners again (cheap)
      if (lc->pendingEv.load(std::memory_order_relaxed)) d -= 500;  // changes to apply: the chunks around wait on them
      cands.push_back({d, lc});
    }
    // Unlimited: with nothing else to do, the nearest settled chunks in view double their samples
    if (cands.empty() && running_ == 0 && gpuTasks_ == 0 && mode_ == 1 && quality_ == 3) {
      std::shared_ptr<LightChunk> best;
      for (auto& lc : list)
        if (lc->inView && lc->converged && !lc->busy.load() && !lc->faces.empty() && baseTarget() << lc->refine < 4000 &&
            (!best || lc->refine < best->refine || (lc->refine == best->refine && lc->dist < best->dist)))
          best = lc;
      if (best) {
        best->refine++;
        best->converged = false;
        cands.push_back({best->dist, best});
      }
    }
    auto byD = [](const Cand& a, const Cand& b) { return a.d < b.d; };
    auto prepare = [&](const std::shared_ptr<LightChunk>& lc) {
      if (lc->sceneStamp != stamp_) {
        // environment changed: restart accumulation but keep the current estimate as a starting point (big jumps
        // in the light were handled above)
        lc->sceneStamp = stamp_;
        if (lc->litLevel < 0) lc->litLevel = lastLight_;  // (a new chunk; later the level follows the sky above)
        lc->requestReset(keep(2));
      }
      lc->busy = true;
    };
    // the GPU takes the chunks whose rays stay inside its copy of the world, nearest first; those never go to the
    // CPU (its workers are left to generating and meshing chunks)
    if (gpuOn) {
      std::sort(cands.begin(), cands.end(), byD);
      std::vector<Cand> rest;
      rest.reserve(cands.size());
      int given = 0;
      for (auto& c : cands) {
        const LightChunk& L = *c.lc;
        vec3 mid = L.origin + vec3(CS / 2, CS / 2, CS / 2);
        ivec3 cp = L.body ? ivec3(ifloor(mid.x) >> CS_BITS, ifloor(mid.y) >> CS_BITS, ifloor(mid.z) >> CS_BITS) : L.cpos;
        if (L.turned || !gpu_->covers(cp)) { rest.push_back(c); continue; }  // (turned faces: the CPU)
        if (given >= gpuNew) continue;
        given++;
        prepare(c.lc);
        auto sl = std::make_shared<GpuSlice>();
        sl->lc = c.lc;
        sl->sky = sky;
        sl->tgt = target(*c.lc);
        sl->epoch = gpuEpoch_.load();
        sl->prio = 30 + (int)(std::max(0.0f, c.d) / 16);
        gpuTasks_++;
        gpuGenPending_++;
        g_jobs.submit([this, sl] { gpuGen(sl); }, sl->prio);
      }
      cands.swap(rest);
    }
    const int slots = std::max(0, jobLimit_ - running_.load()), kBatch = 8;
    size_t take = std::min(cands.size(), (size_t)(slots * kBatch));
    std::partial_sort(cands.begin(), cands.begin() + (long)take, cands.end(), byD);
    // each job gets every slots-th candidate, so all of them start with the nearest work
    double budgetSec = std::clamp((double)busyFrame_ * 1.5, 0.02, 0.15);
    for (int j = 0; j < slots && (size_t)j < take; j++) {
      std::vector<std::shared_ptr<LightChunk>> batch;
      for (size_t i = (size_t)j; i < take; i += (size_t)slots) {
        prepare(cands[i].lc);
        batch.push_back(cands[i].lc);
      }
      running_++;
      int mode = mode_, tgt = mode_ == 1 ? baseTarget() : 1;
      SkyState sk = sky;
      g_jobs.submit([this, batch = std::move(batch), sk, mode, tgt, budgetSec]() mutable { runJob(std::move(batch), sk, mode, tgt, budgetSec); },
                    30 + (int)(std::max(0.0f, cands[(size_t)j].d) / 16));
    }
  }
  // stats
  int conv = 0;
  bool viewDone = true, allDone = true, bodiesDone = true;
  for (auto& lc : list) {
    const bool lit = lc->converged && lc->sceneStamp == stamp_ && !lc->busy.load() && !lc->uploadPending.load();
    const bool ok = lit && lc->sub == lc->want;
    conv += ok;
    if (!ok && !lc->faces.empty()) {
      allDone = false;
      if (lc->inView) viewDone = false;
    }
    if (!lit && !lc->faces.empty() && lc->body) bodiesDone = false;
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
  stats.unlit = unlit;
  stats.viewDone = viewDone;
  stats.allDone = allDone;
  stats.bodiesDone = bodiesDone;
  stats.jobs = running_;
  stats.gpu = gpuOn;
  stats.gpuTasks = gpuTasks_;
  stats.jobLimit = jobLimit_;
  stats.evalRate = evalRate_;
  stats.evals = evalsTotal_;
  stats.rays = raysTotal_ + rays_.load();
  stats.uploaded = uploaded_;
}
