#include "world/mixshare.h"
#include "core/util.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// The world shader (gfx/shaders.cpp, mixWeight) decides per texel how much of texture B shows. These are the
// same functions on the CPU, bit for bit where it matters: the integer hashes, and the noise lattice the
// renderer uploads as its 3D noise texture (sampled here with the same linear filter).
namespace {
struct U3 { uint32_t x, y, z; };
inline uint32_t hsh(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
  return x;
}
inline uint32_t hb(U3 p) { return p.x * 0x8da6b343u + p.y * 0xd8163841u + p.z * 0xcb1ab31fu; }
inline float hu(uint32_t x) { return (float)(hsh(x) >> 8) * (1.0f / 16777216.0f); }
inline float hf(U3 p, uint32_t s) { return hu(hb(p) + s); }
inline float sstep(float a, float b, float x) {
  float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
const uint8_t* lattice() {
  static const std::vector<uint8_t> v = [] {
    std::vector<uint8_t> l((size_t)64 * 64 * 64);
    for (size_t i = 0; i < l.size(); i++) l[i] = (uint8_t)(mix64(i + 0x2545f4914f6cdd1dull) >> 56);  // = Renderer::init
    return l;
  }();
  return v.data();
}
float vn(U3 p, uint32_t S, uint32_t s) {
  const uint8_t* L = lattice();
  uint32_t c[3] = {p.x / S, p.y / S, p.z / S}, pp[3] = {p.x, p.y, p.z};
  uint32_t o = s * 0x9e3779b9u, off[3] = {o >> 26, o >> 20, o >> 14};
  float f[3];
  int i0[3], i1[3];
  for (int a = 0; a < 3; a++) {
    float t = ((float)(pp[a] - c[a] * S) + 0.5f) / (float)S;
    f[a] = t * t * (3.0f - 2.0f * t);
    i0[a] = (int)((c[a] + off[a]) & 63u);
    i1[a] = (i0[a] + 1) & 63;
  }
  auto at = [&](int x, int y, int z) { return (float)L[((size_t)z * 64 + (size_t)y) * 64 + (size_t)x] / 255.0f; };
  float v = 0;
  for (int k = 0; k < 8; k++) {
    float w = ((k & 1) ? f[0] : 1 - f[0]) * ((k & 2) ? f[1] : 1 - f[1]) * ((k & 4) ? f[2] : 1 - f[2]);
    v += w * at((k & 1) ? i1[0] : i0[0], (k & 2) ? i1[1] : i0[1], (k & 4) ? i1[2] : i0[2]);
  }
  return v;
}
void faceUV(U3 p, int nx, int ny, uint32_t& u, uint32_t& v) {
  (void)nx;
  if (ny != 0) { u = p.x; v = p.z; }
  else if (nx != 0) { u = p.z; v = p.y; }
  else { u = p.x; v = p.y; }
}

inline float fract(float x) { return x - std::floor(x); }
inline float bayer4(uint32_t x, uint32_t y) {
  static const float b[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  return (b[(y % 4u) * 4u + (x % 4u)] + 0.5f) / 16.0f;
}
constexpr uint32_t OFS = 67108864u;  // offset that keeps texel coordinates positive (as in the shader)

// mixWeight of the world shader: how much of B shows at world texel p of a face with normal (nx, ny, nz)
float weight(int mode, const float pr[3], uint32_t seed, U3 p, int nx, int ny) {
  float r = hf(p, seed * 31u + 3u);
  switch (mode) {
    case MIX_NOISE: {
      uint32_t S = 2u + (uint32_t)(pr[0] * 40.0f);
      float v = vn(p, S, seed) * 0.8f + vn(p, std::max(1u, S / 3u), seed + 1u) * 0.2f;
      float thr = 1.0f - pr[1], soft = pr[2] * 0.3f + 0.01f;
      return sstep(thr - soft, thr + soft, v);
    }
    case MIX_STRIPES: {
      float ang = pr[2] * 3.14159f, period = 2.0f + pr[0] * 40.0f;
      float fx = (float)p.x, fy = (float)p.y, fz = (float)p.z;
      float d = ny != 0 ? fx * std::cos(ang) + fz * std::sin(ang) : (fx + fz) * std::cos(ang) + fy * std::sin(ang);
      return fract(d / period) < pr[1] ? 1.0f : 0.0f;
    }
    case MIX_CHECKER: {
      uint32_t S = 1u + (uint32_t)(pr[0] * 32.0f);
      return (float)(((p.x / S) + (p.y / S) + (p.z / S)) % 2u);
    }
    case MIX_GRADIENT_V: case MIX_GRADIENT_H: {
      float span = 1.0f + std::floor(pr[0] * 31.0f);
      float wx = (float)(int32_t)(p.x - OFS) / 16.0f, wy = (float)(int32_t)(p.y - OFS) / 16.0f, wz = (float)(int32_t)(p.z - OFS) / 16.0f;
      float coord = mode == MIX_GRADIENT_V ? wy : (wx + wz) * 0.7071f;
      float v = fract(coord / span + pr[1]), soft = pr[2] * 0.5f + 0.02f;
      return sstep(0.5f - soft, 0.5f + soft, v + (r - 0.5f) * 0.2f);
    }
    case MIX_DITHER: {
      uint32_t fu, fv;
      faceUV(p, nx, ny, fu, fv);
      return bayer4(fu, fv) < pr[1] ? 1.0f : 0.0f;
    }
    case MIX_RANDOM: return hf(U3{p.x / 16u, p.y / 16u, p.z / 16u}, seed + 9u) < pr[1] ? 1.0f : 0.0f;
    case MIX_VEINS: {
      uint32_t S = 3u + (uint32_t)(pr[0] * 40.0f);
      float v = std::fabs(vn(p, S, seed) - 0.5f) * 2.0f;
      float w = pr[1] * 0.35f + 0.02f, soft = pr[2] * 0.2f + 0.01f;
      return 1.0f - sstep(w, w + soft, v);
    }
    case MIX_SPOTS: {
      uint32_t S = 2u + (uint32_t)(pr[0] * 14.0f);
      U3 c{p.x / S, p.y / S, p.z / S};
      if (hf(c, seed + 5u) > pr[1]) return 0.0f;
      float ctr[3] = {hf(c, seed + 6u) * 0.5f + 0.25f, hf(c, seed + 7u) * 0.5f + 0.25f, hf(c, seed + 8u) * 0.5f + 0.25f};
      float f[3] = {((float)(p.x % S) + 0.5f) / (float)S, ((float)(p.y % S) + 0.5f) / (float)S, ((float)(p.z % S) + 0.5f) / (float)S};
      float d = std::sqrt((f[0] - ctr[0]) * (f[0] - ctr[0]) + (f[1] - ctr[1]) * (f[1] - ctr[1]) + (f[2] - ctr[2]) * (f[2] - ctr[2])) * 2.0f;
      float soft = pr[2] * 0.5f + 0.05f;
      return 1.0f - sstep(0.55f - soft, 0.55f + soft, d + (r - 0.5f) * 0.3f);
    }
    case MIX_EDGE: {
      uint32_t fu, fv;
      faceUV(p, nx, ny, fu, fv);
      uint32_t lu = fu % 16u, lv = fv % 16u;
      float e = (float)std::min(std::min(lu, 15u - lu), std::min(lv, 15u - lv));
      float w = pr[0] * 7.0f + 0.5f + (r - 0.5f) * pr[1] * 4.0f;
      return e < w ? 1.0f : 0.0f;
    }
    case MIX_TOP: {
      if (ny > 0) return r < pr[1] * 0.12f ? 0.0f : 1.0f;
      if (ny < 0) return 0.0f;
      float dy = (float)(15u - p.y % 16u);
      float depth = pr[0] * 15.0f * (0.4f + pr[2]);
      float edge = vn(U3{p.x, 0u, p.z}, 2u, seed) * pr[1] * 7.0f;
      return dy < depth + edge - 1.0f ? 1.0f : 0.0f;
    }
    case MIX_CRACKS: {
      float sc = 3.0f + pr[0] * 14.0f;
      float fp[3] = {(float)p.x / sc, (float)p.y / sc, (float)p.z / sc};
      float ip[3] = {std::floor(fp[0]), std::floor(fp[1]), std::floor(fp[2])};
      float d1 = 9.0f, d2 = 9.0f;
      for (int k = -1; k <= 1; k++)
        for (int j = -1; j <= 1; j++)
          for (int i = -1; i <= 1; i++) {
            float cell[3] = {ip[0] + (float)i, ip[1] + (float)j, ip[2] + (float)k};
            U3 hc{(uint32_t)(cell[0] + 1048576.0f), (uint32_t)(cell[1] + 1048576.0f), (uint32_t)(cell[2] + 1048576.0f)};
            float pt[3] = {cell[0] + hf(hc, seed), cell[1] + hf(hc, seed + 1u), cell[2] + hf(hc, seed + 2u)};
            float d = std::sqrt((fp[0] - pt[0]) * (fp[0] - pt[0]) + (fp[1] - pt[1]) * (fp[1] - pt[1]) + (fp[2] - pt[2]) * (fp[2] - pt[2]));
            if (d < d1) { d2 = d1; d1 = d; }
            else if (d < d2) d2 = d;
          }
      return (d2 - d1) < pr[1] * 0.2f + 0.02f ? 1.0f : 0.0f;
    }
    case MIX_GRID: {
      uint32_t S = 2u + (uint32_t)(pr[0] * 30.0f);
      uint32_t fu, fv;
      faceUV(p, nx, ny, fu, fv);
      uint32_t o = (uint32_t)(pr[2] * (float)S), w = 1u + (uint32_t)(pr[1] * 3.0f);
      return ((fu + o) % S < w || (fv + o) % S < w) ? 1.0f : 0.0f;
    }
    default:
      return 0.0f;
  }
}
}  // namespace

namespace {
float blockShareSum(const Material& m, ivec3 cell, int step, double* faces);
}

float mixShareB(const Material& m) { return mixShares(m, nullptr); }

float mixShares(const Material& m, float face[3]) {
  // (patterns that show the same share on every side of a block)
  auto all = [&](float v) {
    if (face) face[0] = face[1] = face[2] = v;
    return v;
  };
  if (m.texA == m.texB && m.paintA == m.paintB) return all(0.0f);  // (one texture in two colours is still a mix)
  const float pr[3] = {m.p[0] / 255.0f, m.p[1] / 255.0f, m.p[2] / 255.0f};
  switch (m.mix) {
    case MIX_NONE: case MIX_LUMA: case MIX_TINT: return all(0.0f);
    // a threshold on a uniform hash or on the phase of stripes: the share is the amount
    case MIX_STRIPES: case MIX_RANDOM: return all(pr[1]);
    case MIX_CHECKER: case MIX_GRADIENT_V: case MIX_GRADIENT_H: return all(0.5f);  // half and half by construction
    case MIX_DITHER: {
      int n = 0;
      for (int k = 0; k < 16; k++) n += ((float)k + 0.5f) / 16.0f < pr[1];
      return all((float)n / 16.0f);
    }
    default: break;
  }
  // shaped patterns: measured over the six faces of many blocks spread through the world
  const bool perFace = m.mix == MIX_EDGE || m.mix == MIX_TOP || m.mix == MIX_GRID;
  const int blocks = perFace ? 12 : m.mix == MIX_CRACKS ? 24 : 48, step = perFace ? 1 : 2;
  double sum = 0, fs[3] = {0, 0, 0};
  long n = 0;
  for (int b = 0; b < blocks; b++) {
    uint32_t h = hsh((uint32_t)b * 0x9e3779b9u + 0x51ed27u);
    ivec3 cell((int)(h & 4095u) - 2048, (int)((h >> 12) & 255u) - 128, (int)(hsh(h) & 4095u) - 2048);
    sum += blockShareSum(m, cell, step, face ? fs : nullptr);
    n++;
  }
  if (face) {
    const double per = (double)n * (double)((16 / step) * (16 / step));  // texels of one face, over all the blocks
    face[0] = (float)(fs[0] / per);
    face[1] = (float)(fs[1] / (per * 4));
    face[2] = (float)(fs[2] / per);
  }
  return n ? (float)(sum / (double)n) : 0.0f;
}

// what the six faces of the block at `cell` show of B (texels every `step` along each face)
float blockShare(const Material& m, ivec3 cell, int step) { return blockShareSum(m, cell, step, nullptr); }

namespace {
// ...and, added to faces[0..2], the sums over the texels of its top, its four sides and its underside
float blockShareSum(const Material& m, ivec3 cell, int step, double* faces) {
  const float pr[3] = {m.p[0] / 255.0f, m.p[1] / 255.0f, m.p[2] / 255.0f};
  const uint32_t seed = (uint32_t)m.p[3] * 977u + 101u;
  const int NX[6] = {1, -1, 0, 0, 0, 0}, NY[6] = {0, 0, 1, -1, 0, 0}, NZ[6] = {0, 0, 0, 0, 1, -1};
  U3 v{OFS + ((uint32_t)cell.x << 4), OFS + ((uint32_t)cell.y << 4), OFS + ((uint32_t)cell.z << 4)};
  double sum = 0;
  long n = 0;
  for (int f = 0; f < 6; f++)
    for (uint32_t a = 0; a < 16; a += (uint32_t)step)
      for (uint32_t c = 0; c < 16; c += (uint32_t)step) {
        // the texel just inside face f (what the shader evaluates for that face)
        U3 p = v;
        if (NX[f]) { p.x += NX[f] > 0 ? 15u : 0u; p.z += a; p.y += c; }
        else if (NY[f]) { p.y += NY[f] > 0 ? 15u : 0u; p.x += a; p.z += c; }
        else { p.z += NZ[f] > 0 ? 15u : 0u; p.x += a; p.y += c; }
        const float w = weight(m.mix, pr, seed, p, NX[f], NY[f]);
        sum += w;
        if (faces) faces[f == 2 ? 0 : f == 3 ? 2 : 1] += w;
        n++;
      }
  return (float)(sum / (double)n);
}
}  // namespace

int mixSharePercent(const Material& m, float share) {
  // Noise: B shows where noise that is symmetric about one half (value noise of uniform lattice values) passes
  // 1 - amount, so B covers more than half exactly when the amount is more than half. The slider decides
  // (0.50 is a tie), although the share itself is further from one half than the amount (most noise values
  // lie near the middle).
  if (m.mix == MIX_NOISE && (m.texA != m.texB || m.paintA != m.paintB)) return (int)std::lround(m.p[1] / 255.0f * 100.0f);
  return (int)std::lround((share >= 0 ? share : mixShareB(m)) * 100.0f);
}

bool simplerTexture(const TextureDef& a, int ida, const TextureDef& b, int idb) {
  auto rank = [](const TextureDef& t) {
    float glow = t.glow > 0 ? 1.0f : 0.0f;
    // static before moving matter (powder, liquid, gas, fire), still before animated, plain before glowing,
    // burning or vanishing
    return std::array<float, 5>{(float)t.physics, t.anim != Anim::None ? 1.0f : 0.0f, glow, t.flammability, t.decay};
  };
  auto ra = rank(a), rb = rank(b);
  if (ra != rb) return ra < rb;
  return ida < idb;
}
