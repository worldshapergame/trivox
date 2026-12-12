#include "light/gputrace.h"
#include "light/lighting.h"
#include "phys/bodies.h"
#include "world/world.h"
#include "core/util.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

// ------------------------------------------------------------------------------------------------ the shader
// The same tracer as the CPU's (lighting.cpp: Tracer, runSlice; world.cpp: rayBox, rayTri, rayCellLight), step for
// step, so the light comes out the same.
static const char* kTraceSrc = R"GLSL(
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer Fixed { uint fx[]; };     // chunk grid (entry, tag), column tops (top, tag)
layout(std430, binding = 1) readonly buffer Occ { uint occw[]; };     // per chunk: see kOccWords
layout(std430, binding = 2) readonly buffer Lists { uint lists[]; };  // sorted cell << 16 | shape
layout(std430, binding = 3) readonly buffer Shapes { uvec4 shp[]; };  // headers (w: tint word), then boxes and triangles
layout(std430, binding = 4) readonly buffer Bodies { uint bod[]; };   // 12 per body, then cell shapes
layout(std430, binding = 5) readonly buffer In { uvec4 inp[]; };      // 2 per sample, then 4 per emitter
layout(std430, binding = 6) writeonly buffer Out { uvec4 outp[]; };
uniform uint uCount;
uniform uint uBodies;
uniform vec3 uSunDir;
uniform int uSunUp;
uniform vec3 uSkyDirs[13];

const uint kColBase = 2u * 64u * 64u * 64u;
const uint kRec = 3076u;  // words per chunk record (GpuTracer::kOccWords)
const int kIntMin = int(0x80000000u);

uint pcg(inout uint s) {
  s = s * 747796405u + 2891336453u;
  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
  return (w >> 22u) ^ w;
}
float rnd(inout uint s) { return float(pcg(s) >> 8u) * (1.0 / 16777216.0); }

bool rayBox(vec3 o, vec3 d, vec3 mn, vec3 mx, out float tEnter, out int face) {
  float t0 = -1e30, t1 = 1e30;
  int f = -1;
  tEnter = 0.0;
  face = 2;
  for (int a = 0; a < 3; a++) {
    if (abs(d[a]) < 1e-9) {
      if (o[a] < mn[a] || o[a] > mx[a]) return false;
      continue;
    }
    float inv = 1.0 / d[a];
    float ta = (mn[a] - o[a]) * inv, tb = (mx[a] - o[a]) * inv;
    int fa = a * 2 + 1, fb = a * 2;
    if (ta > tb) { float t = ta; ta = tb; tb = t; int ff = fa; fa = fb; fb = ff; }
    if (ta > t0) { t0 = ta; f = fa; }
    if (tb < t1) t1 = tb;
    if (t0 > t1) return false;
  }
  if (t1 < 0.0) return false;
  tEnter = t0;
  face = f < 0 ? 2 : f;
  return true;
}
bool rayTri(vec3 o, vec3 d, vec3 a, vec3 b, vec3 c, out float t) {
  t = 0.0;
  vec3 e1 = b - a, e2 = c - a;
  vec3 p = cross(d, e2);
  float det = dot(e1, p);
  if (abs(det) < 1e-9) return false;
  float inv = 1.0 / det;
  vec3 s = o - a;
  float u = dot(s, p) * inv;
  if (u < 0.0 || u > 1.0) return false;
  vec3 q = cross(s, e1);
  float v = dot(d, q) * inv;
  if (v < 0.0 || u + v > 1.0) return false;
  t = dot(e2, q) * inv;
  return t >= 0.0;
}
int faceOf(vec3 n) {
  vec3 a = abs(n);
  if (a.y >= a.x && a.y >= a.z) return n.y > 0.0 ? 2 : 3;
  if (a.x >= a.z) return n.x > 0.0 ? 0 : 1;
  return n.z > 0.0 ? 4 : 5;
}
// a ray against the exact shape of a cell (base: its corner)
bool rayShape(uint id, vec3 base, vec3 o, vec3 d, float tMin, out float outT, out int outFace) {
  uvec4 h = shp[id];
  uint g = h.x;
  float best = 1e30;
  int bf = 2;
  outT = 0.0;
  outFace = 2;
  for (uint i = 0u; i < h.y; i++, g += 2u) {
    float te;
    int fc;
    if (!rayBox(o, d, base + uintBitsToFloat(shp[g].xyz), base + uintBitsToFloat(shp[g + 1u].xyz), te, fc)) continue;
    if (te < tMin) te = tMin;
    if (te < best) { best = te; bf = fc; }
  }
  uint nt = h.z & 0x7fffffffu;
  if ((h.z & 0x80000000u) == 0u) {
    for (uint i = 0u; i < nt; i++, g += 4u) {
      float tt;
      if (rayTri(o, d, base + uintBitsToFloat(shp[g].xyz), base + uintBitsToFloat(shp[g + 1u].xyz), base + uintBitsToFloat(shp[g + 2u].xyz), tt) &&
          tt >= tMin && tt < best) {
        best = tt;
        vec3 n = uintBitsToFloat(shp[g + 3u].xyz);
        if (dot(n, d) > 0.0) n = -n;
        bf = faceOf(n);
      }
    }
  } else {
    // many triangles: a tree of boxes after them (min, right child or first triangle; max, triangles or 0 inside)
    uint nb = g + nt * 4u;
    vec3 lo = o - base;
    vec3 inv = vec3(abs(d.x) < 1e-12 ? 1e30 : 1.0 / d.x, abs(d.y) < 1e-12 ? 1e30 : 1.0 / d.y, abs(d.z) < 1e-12 ? 1e30 : 1.0 / d.z);
    uint stk[25];
    int sp = 0;
    uint ni = 0u;
    for (int guard = 0; guard < 65536; guard++) {
      uvec4 na = shp[nb + ni * 2u], nz = shp[nb + ni * 2u + 1u];
      vec3 ta = (uintBitsToFloat(na.xyz) - lo) * inv, tb = (uintBitsToFloat(nz.xyz) - lo) * inv;
      vec3 t0 = min(ta, tb), t1 = max(ta, tb);
      float tn = max(max(t0.x, t0.y), max(t0.z, tMin)), tf = min(min(t1.x, t1.y), min(t1.z, best));
      if (tn <= tf) {
        if (nz.w == 0u) {
          if (sp < 25) stk[sp++] = na.w;
          ni++;
          continue;
        }
        uint tg = g + na.w * 4u;
        for (uint k = 0u; k < nz.w; k++, tg += 4u) {
          float tt;
          if (rayTri(o, d, base + uintBitsToFloat(shp[tg].xyz), base + uintBitsToFloat(shp[tg + 1u].xyz), base + uintBitsToFloat(shp[tg + 2u].xyz), tt) &&
              tt >= tMin && tt < best) {
            best = tt;
            vec3 n = uintBitsToFloat(shp[tg + 3u].xyz);
            if (dot(n, d) > 0.0) n = -n;
            bf = faceOf(n);
          }
        }
      }
      if (sp == 0) break;
      ni = stk[--sp];
    }
  }
  if (best > 1e29) return false;
  outT = best;
  outFace = bf;
  return true;
}

// ---- the world
ivec3 gCP = ivec3(0x40000000);
uint gE = 0u;
uint chunkEntry(ivec3 cp) {
  if (cp == gCP) return gE;
  gCP = cp;
  ivec3 m = cp & 63;
  uint gi = uint((m.y * 64 + m.z) * 64 + m.x) * 2u;
  uint tag = (uint(cp.x) & 1023u) | ((uint(cp.y) & 1023u) << 10) | ((uint(cp.z) & 1023u) << 20) | (1u << 30);
  gE = fx[gi + 1u] == tag ? fx[gi] : 0u;
  return gE;
}
int colTop(int cx, int cz) {
  uint ci = kColBase + uint((cz & 63) * 64 + (cx & 63)) * 2u;
  uint tag = (uint(cx) & 1023u) | ((uint(cz) & 1023u) << 10) | (1u << 30);
  return fx[ci + 1u] == tag ? int(fx[ci]) : kIntMin;
}
// 0: nothing blocks light, 1: a full cube, 2: a shape (gBase, gCell: where to find it). gTW: light through the
// cell takes a colour (0 none, 1 look it up, else a tint word: see tintCell)
uint gBase = 0u, gCell = 0u, gTW = 0u;
uint cellKind(ivec3 c) {
  uint e = chunkEntry(c >> 5);
  gTW = 0u;
  if (e >= 0x80000000u) { gTW = e; return 0u; }  // a chunk all of water (one tint, nothing else)
  if (e < 2u) return e;
  uint base = (e - 2u) * kRec;
  uint ci = uint(((c.y & 31) << 10) | ((c.z & 31) << 5) | (c.x & 31));
  gBase = base;
  gCell = ci;
  if (((occw[base + 2048u + (ci >> 5u)] >> (ci & 31u)) & 1u) != 0u) gTW = 1u;
  if (((occw[base + (ci >> 5u)] >> (ci & 31u)) & 1u) == 0u) return 0u;
  if (((occw[base + 1024u + (ci >> 5u)] >> (ci & 31u)) & 1u) != 0u) return 1u;
  return 2u;
}
// the cell's entries in its chunk's list: lists[gOff + i] for i from the result while their cell is gCell
uint gOff = 0u, gLen = 0u;
uint listFind() {
  gOff = occw[gBase + 3072u];
  gLen = occw[gBase + 3073u];
  uint key = gCell << 16, lo = 0u, hi = gLen;
  while (lo < hi) {
    uint mid = (lo + hi) >> 1;
    if (lists[gOff + mid] < key) lo = mid + 1u;
    else hi = mid;
  }
  return lo;
}
// what blocks light in the cell (its tint shape, if it has one, is another entry)
uint shapeAt() {
  for (uint i = listFind(); i < gLen; i++) {
    uint e = lists[gOff + i];
    if ((e >> 16) != gCell) break;
    if (shp[e & 0xffffu].w == 0u) return e & 0xffffu;
  }
  return 0u;
}
// Light crossing a cell that tints it between t0 and t1 along the ray: gT, what passes of each colour so far, takes
// the cell's tint (a word: 1 << 31 | volume << 30 | r | g << 10 | b << 20, 0..1023 each), once where the ray
// crosses glass, for every voxel travelled through water (glass several blocks thick tints like one pane: a cell
// right after one of the same glass adds nothing). False: next to nothing passes any more.
vec3 gT = vec3(1.0);
uint gPrevW = 0u;
bool tintCell(ivec3 c, vec3 o, vec3 d, float t0, float t1) {
  uint w = gTW, s = 0u;
  if (w == 1u) {
    w = occw[gBase + 3074u];  // the chunk's usual water
    for (uint i = listFind(); i < gLen; i++) {
      uint e = lists[gOff + i];
      if ((e >> 16) != gCell) break;
      uint id = e & 0xffffu;
      if (shp[id].w != 0u) { s = id; w = shp[id].w; break; }
    }
    if (w == 0u) return true;
  }
  bool again = w == gPrevW;
  gPrevW = w;
  if (again && (w & (1u << 30)) == 0u) return true;
  vec3 T = max(vec3(float(w & 1023u), float((w >> 10) & 1023u), float((w >> 20) & 1023u)) * (1.0 / 1023.0), vec3(1e-4));
  if ((w & (1u << 30)) != 0u) {
    gT *= pow(T, vec3(clamp(t1 - t0, 0.0, 1.8)));
  } else {
    float t;
    int f;
    if (s == 0u || (rayShape(s, vec3(c), o, d, max(0.0, t0 - 1e-3), t, f) && t <= t1)) gT *= T;
  }
  return gT.x + gT.y + gT.z > 0.01;
}
bool cellHit(ivec3 c, vec3 o, vec3 d, float tMin, float maxT, inout int face) {
  uint s = shapeAt();
  float t;
  int f;
  if (s == 0u || !rayShape(s, vec3(c), o, d, tMin, t, f)) return false;
  if (t > maxT) return false;
  face = f;
  return true;
}

bool traceBodies(vec3 oIn, vec3 dIn, float maxT, out float tOut) {
  float best = maxT;
  bool hit = false;
  tOut = maxT;
  vec3 o0 = oIn, d0 = dIn;
  for (uint b = 0u; b < uBodies; b++) {
    // pos, size, cells, turned; then the turn (a quaternion) about the centre, which lies at pos when turned, and
    // the world box it takes
    uint hb = b * 16u;
    vec3 pos = uintBitsToFloat(uvec3(bod[hb], bod[hb + 1u], bod[hb + 2u]));
    ivec3 size = ivec3(int(bod[hb + 3u]), int(bod[hb + 4u]), int(bod[hb + 5u]));
    uint off = bod[hb + 6u];
    float te;
    int fc;
    vec3 bmn = uintBitsToFloat(uvec3(bod[hb + 12u], bod[hb + 13u], bod[hb + 14u]));
    vec3 bmx = bmn + vec3(float(bod[hb + 15u] & 1023u), float((bod[hb + 15u] >> 10u) & 1023u), float(bod[hb + 15u] >> 20u));
    if (!rayBox(o0, d0, bmn, bmx, te, fc) || te > best) continue;
    vec3 o = o0, d = d0;
    if (bod[hb + 7u] != 0u) {
      vec4 q = uintBitsToFloat(uvec4(bod[hb + 8u], bod[hb + 9u], bod[hb + 10u], bod[hb + 11u]));
      vec3 u = -q.xyz;  // the inverse turn
      vec3 v = o - pos;
      o = v + 2.0 * cross(u, cross(u, v) + q.w * v) + vec3(size) * 0.5;
      d = d + 2.0 * cross(u, cross(u, d) + q.w * d);
      pos = vec3(0.0);
      if (!rayBox(o, d, pos, vec3(size), te, fc) || te > best) continue;
    }
    vec3 lo = o - pos;
    float t0 = max(te, 0.0);
    vec3 q = lo + d * (t0 + 1e-4);
    ivec3 cell = clamp(ivec3(floor(q)), ivec3(0), size - 1);
    ivec3 stp = ivec3(d.x > 0.0 ? 1 : -1, d.y > 0.0 ? 1 : -1, d.z > 0.0 ? 1 : -1);
    vec3 tMax;
    for (int a = 0; a < 3; a++) {
      if (abs(d[a]) < 1e-9) { tMax[a] = 1e30; continue; }
      float edge = float(cell[a] + (stp[a] > 0 ? 1 : 0));
      tMax[a] = (edge - lo[a]) / d[a];
    }
    vec3 tDelta = abs(vec3(1.0) / vec3(d.x == 0.0 ? 1e-9 : d.x, d.y == 0.0 ? 1e-9 : d.y, d.z == 0.0 ? 1e-9 : d.z));
    for (int i = 0; i < 4096; i++) {
      uint s = bod[off + uint((cell.y * size.z + cell.z) * size.x + cell.x)];
      float th;
      int hf;
      if (s != 0u && rayShape(s, vec3(cell), lo, d, 1e-3, th, hf)) {
        if (th < best) { best = th; hit = true; }
        break;
      }
      int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
      if (tMax[a] > best) break;
      cell[a] += stp[a];
      tMax[a] += tDelta[a];
      if (cell[a] < 0 || cell[a] >= size[a]) break;
    }
  }
  if (hit) tOut = best;
  return hit;
}

// voxel DDA; escape: an upward ray stops (unblocked) once above everything in the column
bool traceWorld(vec3 o, vec3 d, float maxT, bool escape, out ivec3 hitCell, out int hitFace) {
  ivec3 cell = ivec3(floor(o));
  hitCell = cell;
  hitFace = 2;
  gT = vec3(1.0);
  gPrevW = 0u;
  uint k = cellKind(cell);
  if (k != 0u) {
    int hf = 2;
    if (k == 1u || cellHit(cell, o, d, 1e-3, maxT, hf)) { hitFace = hf; return true; }
  }
  ivec3 stp = ivec3(d.x > 0.0 ? 1 : -1, d.y > 0.0 ? 1 : -1, d.z > 0.0 ? 1 : -1);
  vec3 tDelta = abs(vec3(1.0) / vec3(d.x == 0.0 ? 1e-9 : d.x, d.y == 0.0 ? 1e-9 : d.y, d.z == 0.0 ? 1e-9 : d.z));
  vec3 tMax;
  for (int a = 0; a < 3; a++) {
    float fr = o[a] - floor(o[a]);
    tMax[a] = (stp[a] > 0 ? (1.0 - fr) : fr) * tDelta[a];
  }
  if (gTW != 0u && !tintCell(cell, o, d, 0.0, min(min(tMax.x, tMax.y), min(tMax.z, maxT)))) {
    gT = vec3(0.0);  // (absorbed: nothing arrives, nothing to hit)
    return false;
  }
  int colX = kIntMin, colZ = kIntMin, top = kIntMin;
  for (int i = 0; i < 512; i++) {
    int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
    float t = tMax[a];
    if (t > maxT) return false;
    cell[a] += stp[a];
    tMax[a] += tDelta[a];
    if (escape && d.y > 0.0) {
      int cx = cell.x >> 5, cz = cell.z >> 5;
      if (cx != colX || cz != colZ) { colX = cx; colZ = cz; top = colTop(cx, cz); }
      if (cell.y > top && (d.y > 0.2 || cell.y > top + 8)) return false;
    }
    k = cellKind(cell);
    if (gTW == 0u) gPrevW = 0u;
    if (gTW != 0u && !tintCell(cell, o, d, t, min(min(tMax.x, tMax.y), min(tMax.z, maxT)))) {
      gT = vec3(0.0);
      return false;
    }
    if (k == 0u) continue;
    int hf = a * 2 + (stp[a] > 0 ? 1 : 0);
    if (k == 1u || cellHit(cell, o, d, 0.0, maxT, hf)) {
      hitCell = cell;
      hitFace = hf;
      return true;
    }
  }
  return false;
}
// blocked before maxT? (bodyHit: the blocker is a rigid body)
bool trace(vec3 o, vec3 d, float maxT, bool escape, out ivec3 hc, out int hf, out bool bodyHit) {
  float tb = maxT;
  bool onBody = false;
  bodyHit = false;
  if (uBodies > 0u) {
    float t;
    if (traceBodies(o, d, maxT, t)) { tb = t; onBody = true; }
  }
  if (traceWorld(o, d, tb, escape, hc, hf)) return true;
  bodyHit = onBody;
  return onBody;
}
bool blocked(vec3 o, vec3 d, float maxT, bool escape) {
  ivec3 hc;
  int hf;
  bool b;
  return trace(o, d, maxT, escape, hc, hf, b);
}

vec3 cosineSample(vec3 n, inout uint s) {
  float u1 = rnd(s), u2 = rnd(s);
  float r = sqrt(u1), phi = 6.2831853 * u2;
  vec3 t = abs(n.y) < 0.9 ? normalize(cross(n, vec3(0.0, 1.0, 0.0))) : normalize(cross(n, vec3(1.0, 0.0, 0.0)));
  vec3 b = cross(n, t);
  return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - u1)));
}
uint octPack(vec3 v) {
  vec2 p = v.xy / (abs(v.x) + abs(v.y) + abs(v.z));
  if (v.z < 0.0) p = (vec2(1.0) - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
  return packSnorm2x16(p);
}

void main() {
  uint id = gl_GlobalInvocationID.x;
  if (id >= uCount) return;
  uvec4 A = inp[id * 2u], B = inp[id * 2u + 1u];
  vec3 p = uintBitsToFloat(A.xyz);
  vec3 nrm = normalize(vec3(float(int(A.w << 24) >> 24), float(int(A.w << 16) >> 24), float(int(A.w << 8) >> 24)));
  bool fresh = (A.w & (1u << 24)) != 0u;
  uint seed = B.z;
  pcg(seed);
  // --- sun / moon (soft: a slightly jittered direction), coloured by the glass and water on the way
  vec3 sunT = vec3(0.0);
  float cs = dot(nrm, uSunDir);
  if (uSunUp != 0 && cs > 0.0) {
    vec3 d = normalize(uSunDir + vec3(rnd(seed) - 0.5, rnd(seed) - 0.5, rnd(seed) - 0.5) * 0.06);
    cs = max(0.0, dot(nrm, d));
    if (!blocked(p, d, 220.0, true)) sunT = gT * cs;
  }
  // --- sky (fresh: how much of it is seen, per colour) or one bounce (T: what of each colour comes back)
  uint code = 0u, w3 = 0u;
  vec3 T = vec3(1.0);
  if (fresh) {
    vec3 vis = vec3(0.0);
    float wsum = 0.0;
    for (int k = 0; k < 13; k++) {
      vec3 sd = uSkyDirs[k];
      float c = dot(sd, nrm);
      if (c <= 0.05) continue;
      float wgt = c * (0.6 + 0.4 * sd.y);
      wsum += wgt;
      if (!blocked(p, sd, 28.0, true)) vis += gT * wgt;
    }
    vis = wsum > 0.0 ? vis / wsum : vec3(0.0);
    if (nrm.y < -0.5) vis *= 0.5;
    T = vis;
  } else {
    vec3 d = cosineSample(nrm, seed);
    ivec3 hc;
    int hf;
    bool onBody;
    w3 = octPack(d);  // (where the bounce went: the world shader lights relief by it)
    if (!trace(p, d, 56.0, true, hc, hf, onBody)) {
      code = 1u;
      T = gT;
    } else if (onBody) {
      code = 2u;
    } else {
      ivec3 dc = hc - ivec3(floor(p));
      code = 3u | (uint(hf) << 2) | ((uint(dc.x) & 255u) << 8) | ((uint(dc.y) & 255u) << 16) | ((uint(dc.z) & 255u) << 24);
      T = gT;
    }
  }
  // --- lamps (direct, shadowed), and where their light comes from: their middles, weighted by their light
  vec3 lamps = vec3(0.0), lampAt = vec3(0.0);
  float lampW = 0.0;
  const float R = 28.0;
  for (uint e = 0u; e < B.y; e++) {
    uint eb = B.x + e * 4u;
    uvec4 E0 = inp[eb], E1 = inp[eb + 1u], E2 = inp[eb + 2u], E3 = inp[eb + 3u];
    vec3 hlf = uintBitsToFloat(E1.xyz), ecell = uintBitsToFloat(E3.xyz);
    vec3 tp = uintBitsToFloat(E0.xyz) + vec3((rnd(seed) * 2.0 - 1.0) * hlf.x, (rnd(seed) * 2.0 - 1.0) * hlf.y, (rnd(seed) * 2.0 - 1.0) * hlf.z) * 0.9;
    vec3 v = tp - p;
    float d2 = dot(v, v);
    if (d2 > R * R || d2 < 1e-4) continue;
    float dist = sqrt(d2);
    vec3 l = v / dist;
    float c = dot(nrm, l);
    if (c <= 0.0) continue;
    float fall = 1.0 - d2 / (R * R);
    float att = 9.0 / (1.0 + d2) * fall * fall;
    vec3 contrib = uintBitsToFloat(E2.xyz) * (c * att);
    if (contrib.x + contrib.y + contrib.z < 0.01) continue;
    vec3 rel = p - ecell;
    bool inside = rel.x > -1e-3 && rel.y > -1e-3 && rel.z > -1e-3 && rel.x < 1.001 && rel.y < 1.001 && rel.z < 1.001;
    if (!inside) {
      float tEnter;
      int fc;
      bool enters = rayBox(p, l, ecell, ecell + vec3(1.0), tEnter, fc);
      float maxT = enters ? tEnter - 1e-3 : dist;
      if (maxT > 1e-3) {
        if (blocked(p, l, maxT, false)) continue;
        contrib *= gT;  // a lamp behind coloured glass
      }
      float th;
      int hf;
      if (enters && E0.w != 0u && rayShape(E0.w, ecell, p, l, max(0.0, tEnter), th, hf) && th < dist) continue;
    }
    lamps += contrib;
    float lw = dot(contrib, vec3(0.3, 0.59, 0.11));  // (lum in lighting.cpp)
    lampAt += (uintBitsToFloat(E0.xyz) - p) * lw;
    lampW += lw;
  }
  if (lampW > 0.0) lampAt /= lampW;
  outp[id * 2u] = uvec4(packHalf2x16(lamps.xy), packHalf2x16(vec2(lamps.z, sunT.r)), packHalf2x16(sunT.gb), code);
  outp[id * 2u + 1u] = uvec4(w3, packHalf2x16(T.rg), packHalf2x16(vec2(T.b, lampAt.x)), packHalf2x16(lampAt.yz));
}
)GLSL";

// ------------------------------------------------------------------------------------------------ helpers
namespace {
// (halfToFloat is world/paint.h's)
vec3 octUnpack(uint32_t v) {
  float x = std::clamp((float)(int16_t)(v & 0xffffu) / 32767.0f, -1.0f, 1.0f);
  float y = std::clamp((float)(int16_t)(v >> 16) / 32767.0f, -1.0f, 1.0f);
  vec3 n(x, y, 1.0f - std::fabs(x) - std::fabs(y));
  if (n.z < 0) {
    float ox = n.x;
    n.x = (1.0f - std::fabs(n.y)) * (ox >= 0 ? 1.0f : -1.0f);
    n.y = (1.0f - std::fabs(ox)) * (n.y >= 0 ? 1.0f : -1.0f);
  }
  return normalize(n);
}
inline uint32_t fbits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
inline int cheb(ivec3 a) { return std::max(std::abs(a.x), std::max(std::abs(a.y), std::abs(a.z))); }
uint64_t geoHash(const std::vector<float>& boxes, const std::vector<float>& tris) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < boxes.size(); i++)
    if ((i & 3) != 3) h = (h ^ fbits(boxes[i])) * 1099511628211ull;
  h = (h ^ 0xabcdefull) * 1099511628211ull;
  for (size_t i = 0; i < tris.size(); i++)
    if ((i & 3) != 3) h = (h ^ fbits(tris[i])) * 1099511628211ull;
  return h;
}
}  // namespace

uint32_t GpuTracer::tagOf(ivec3 cp) {
  return ((uint32_t)cp.x & 1023u) | (((uint32_t)cp.y & 1023u) << 10) | (((uint32_t)cp.z & 1023u) << 20) | (1u << 30);
}
size_t GpuTracer::gridIndex(ivec3 cp) { return (size_t)(((cp.y & 63) * 64 + (cp.z & 63)) * 64 + (cp.x & 63)); }
bool GpuTracer::inWindow(ivec3 cp) const { return cheb(cp - centre_) <= kWin; }

// ------------------------------------------------------------------------------------------------ setup
GpuTracer::~GpuTracer() {
  cancelAll();
  for (Flight& f : flights_) {
    if (f.in) glDeleteBuffers(1, &f.in);
    if (f.out) glDeleteBuffers(1, &f.out);
    if (f.query && g_glx.deleteQueries) g_glx.deleteQueries(1, &f.query);
  }
  GLuint bufs[5] = {fixedBuf_, occBuf_, listBuf_, shapeBuf_, bodyBuf_};
  for (GLuint b : bufs)
    if (b) glDeleteBuffers(1, &b);
  if (prog_) glDeleteProgram(prog_);
}

void GpuTracer::detach() {
  if (world_) world_->setChangeFeed(false);
  world_ = nullptr;
}

bool GpuTracer::init(const Registry& reg) {
  reg_ = &reg;
  if (!g_glx.compute()) return false;
  GLint blocks = 0, maxSize = 0;
  glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &blocks);
  glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxSize);
  while (glGetError() != GL_NO_ERROR) {}
  if (blocks < 7) {
    logInfo("GPU light tracing: only %d storage buffers per compute shader", blocks);
    return false;
  }
  maxBlock_ = maxSize > 0 ? (size_t)(uint32_t)maxSize : ((size_t)1 << 27);
  prog_ = glCompileCompute("lighttrace", kTraceSrc);
  if (!prog_) return false;
  uCount_ = glGetUniformLocation(prog_, "uCount");
  uBodies_ = glGetUniformLocation(prog_, "uBodies");
  uSunDir_ = glGetUniformLocation(prog_, "uSunDir");
  uSunUp_ = glGetUniformLocation(prog_, "uSunUp");
  uSkyDirs_ = glGetUniformLocation(prog_, "uSkyDirs");
  // the fixed sky directions of a fresh sample (the same as runSlice's)
  skyDirs_[0] = 0;
  skyDirs_[1] = 1;
  skyDirs_[2] = 0;
  const float elev[3] = {1.2f, 0.7f, 0.2f};
  for (int r = 0; r < 3; r++)
    for (int a = 0; a < 4; a++) {
      float az = (a + (r & 1) * 0.5f) * 1.5707963f;
      float* d = skyDirs_ + 3 * (1 + r * 4 + a);
      d[0] = std::cos(elev[r]) * std::cos(az);
      d[1] = std::sin(elev[r]);
      d[2] = std::cos(elev[r]) * std::sin(az);
    }
  cells_.assign((size_t)GN * GN * GN, Cell());
  fixed_.assign(kColBase + 2u * GN * GN, 0u);
  fixedLo_ = 0;
  fixedHi_ = fixed_.size();
  // shapes 0 (nothing) and 1 (a full cube)
  hdr_ = {0, 0, 0, 0, 0, 1, 0, 0};
  geo_ = {0, 0, 0, 0, 1, 1, 1, 0};
  byGeo_[geoHash(std::vector<float>(geo_.begin(), geo_.end()), {})] = 1;
  timer_ = g_glx.timer();
  for (Flight& f : flights_) {
    glGenBuffers(1, &f.in);
    glGenBuffers(1, &f.out);
    if (timer_) g_glx.genQueries(1, &f.query);
  }
  GLuint* bufs[5] = {&fixedBuf_, &occBuf_, &listBuf_, &shapeBuf_, &bodyBuf_};
  for (GLuint* b : bufs) glGenBuffers(1, b);
  stats.cap = 16384;
  logInfo("GPU light tracing on (%s, storage buffers up to %zu MB)", (const char*)glGetString(GL_RENDERER), maxBlock_ >> 20);
  return true;
}

// ------------------------------------------------------------------------------------------------ shapes
// What blocks light in a cell: the layers rayCellLight tests (not translucent ones, not thin cutouts such as
// plants, not liquids, gases or fire), as boxes and triangles in 0..1. Shapes are shared by every state with the
// same geometry; one that is exactly a full cube is shape 1.
// a layer's boxes (min, max) and triangles (a, b, c, normal) as vec4s in 0..1
static void layerGeo(const LayerShape& S, std::vector<float>& boxes, std::vector<float>& tris) {
  for (auto& b : S.boxes) {
    float v[8] = {b.a[0] / 16.0f, b.a[1] / 16.0f, b.a[2] / 16.0f, 0, b.b[0] / 16.0f, b.b[1] / 16.0f, b.b[2] / 16.0f, 0};
    boxes.insert(boxes.end(), v, v + 8);
  }
  for (auto& p : S.polys) {
    vec3 v[4];
    for (int i = 0; i < p.n; i++) v[i] = p.v[i] / 16.0f;
    vec3 n = normalize(cross(v[1] - v[0], v[2] - v[0]));
    auto tri = [&](vec3 a, vec3 b, vec3 c) {
      float f[16] = {a.x, a.y, a.z, 0, b.x, b.y, b.z, 0, c.x, c.y, c.z, 0, n.x, n.y, n.z, 0};
      tris.insert(tris.end(), f, f + 16);
    };
    tri(v[0], v[1], v[2]);
    if (p.n == 4) tri(v[0], v[2], v[3]);
  }
}

// the shape id of this geometry (and tint word), made if new; 1 (the whole cell) when out of ids
uint32_t GpuTracer::internShape(const std::vector<float>& boxes, const std::vector<float>& tris, uint32_t tint) {
  uint64_t h = geoHash(boxes, tris) ^ ((uint64_t)tint * 0x9E3779B97F4A7C15ull);
  auto it = byGeo_.find(h);
  if (it != byGeo_.end()) return it->second;
  if (hdr_.size() / 4 >= 65535) return tint ? 0 : 1;
  // many triangles: in the order of a tree of boxes over them, which follows them (2 vec4s a node: min and the right
  // child or first triangle, max and the number of triangles or 0 for a node with children; see PolyBvh)
  const size_t nt = tris.size() / 16;
  std::vector<float> sorted, nodes;
  if (nt > PolyBvh::kMinItems) {
    std::vector<vec3> lo(nt), hi(nt);
    for (size_t i = 0; i < nt; i++) {
      const float* f = &tris[i * 16];
      for (int a = 0; a < 3; a++) {
        lo[i][a] = std::min(f[a], std::min(f[4 + a], f[8 + a]));
        hi[i][a] = std::max(f[a], std::max(f[4 + a], f[8 + a]));
      }
    }
    PolyBvh t;
    t.build(lo, hi);
    sorted.reserve(tris.size());
    for (uint32_t i : t.order) sorted.insert(sorted.end(), tris.begin() + (ptrdiff_t)i * 16, tris.begin() + (ptrdiff_t)i * 16 + 16);
    nodes.reserve(t.nodes.size() * 8);
    for (const PolyBvh::Node& n : t.nodes) {
      float v[8] = {n.lo.x, n.lo.y, n.lo.z, 0, n.hi.x, n.hi.y, n.hi.z, 0};
      std::memcpy(&v[3], &n.first, 4);
      std::memcpy(&v[7], &n.count, 4);
      nodes.insert(nodes.end(), v, v + 8);
    }
  }
  // (too big for the buffer: what blocks light is the whole cell)
  if ((hdr_.size() + 4 + geo_.size() + boxes.size() + tris.size() + nodes.size()) * 4 > maxBlock_) return tint ? 0 : 1;
  uint32_t id = (uint32_t)(hdr_.size() / 4);
  uint32_t off = (uint32_t)(geo_.size() / 4);
  hdr_.insert(hdr_.end(), {off, (uint32_t)(boxes.size() / 8), (uint32_t)nt | (nodes.empty() ? 0u : 0x80000000u), tint});
  geo_.insert(geo_.end(), boxes.begin(), boxes.end());
  if (nodes.empty()) geo_.insert(geo_.end(), tris.begin(), tris.end());
  else {
    geo_.insert(geo_.end(), sorted.begin(), sorted.end());
    geo_.insert(geo_.end(), nodes.begin(), nodes.end());
  }
  byGeo_[h] = id;
  shapesDirty_ = true;
  return id;
}

uint32_t GpuTracer::shapeFor(uint32_t state, unsigned skip) {
  if (!skip && state < stateShape_.size() && stateShape_[state]) return stateShape_[state] - 1;
  uint64_t skey = ((uint64_t)state << 4) | skip;
  if (skip) {
    auto it = skipShape_.find(skey);
    if (it != skipShape_.end()) return it->second;
  }
  uint32_t id = 0;
  if (state) {
    const BlockState& st = reg_->state(state);
    std::vector<float> boxes, tris;
    for (int li = 0; li < st.n; li++) {
      if ((skip >> li) & 1u) continue;
      const ModelDef& m = reg_->model(st.l[li].model);
      const TextureDef& t = reg_->propTex(st, li);
      if (st.alpha[li] == AlphaMode::Translucent) continue;
      if (st.alpha[li] == AlphaMode::Cutout && !(m.collide && m.volume > 0.02f)) continue;
      if (t.physics == Physics::Liquid || t.physics == Physics::Gas || t.physics == Physics::Fire) continue;
      layerGeo(*st.shp[li], boxes, tris);
    }
    if (!boxes.empty() || !tris.empty()) id = internShape(boxes, tris, 0);
  }
  if (skip) skipShape_[skey] = id;
  else {
    if (state >= stateShape_.size()) stateShape_.resize((size_t)state + 1024, 0);
    stateShape_[state] = id + 1;
  }
  return id;
}

// How light through a state is tinted, as the shader reads it: 1 << 31 | volume << 30 | r | g << 10 | b << 20 (the
// share of each colour that passes, 0..1023); 0 when it isn't
uint32_t GpuTracer::tintWord(uint32_t state) {
  if (!state) return 0;
  if (state < stateTint_.size() && stateTint_[state]) return stateTint_[state] - 1;
  const BlockState& st = reg_->state(state);
  uint32_t w = 0;
  if (st.flags & SF_TINT) {
    auto q = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 1023.0f); };
    uint32_t r = q(st.tint.x), g = q(st.tint.y), b = q(st.tint.z);
    if (r < 1023 || g < 1023 || b < 1023) w = (1u << 31) | (st.tintVolume ? 1u << 30 : 0u) | r | (g << 10) | (b << 20);
  }
  if (state >= stateTint_.size()) stateTint_.resize((size_t)state + 1024, 0);
  stateTint_[state] = w + 1;
  return w;
}
// the shape a cell's tint is read from: its glass (water and smoke need none: they tint every voxel crossed)
uint32_t GpuTracer::tintShapeFor(uint32_t state) {
  auto it = tintShape_.find(state);
  if (it != tintShape_.end()) return it->second;
  const uint32_t w = tintWord(state);
  uint32_t id = 0;
  if (w) {
    std::vector<float> boxes, tris;
    if (!(w & (1u << 30))) {
      const BlockState& st = reg_->state(state);
      for (int li = 0; li < st.n; li++) {
        if (st.alpha[li] != AlphaMode::Translucent || reg_->propTex(st, li).physics == Physics::Fire) continue;
        if (st.shp[li]->cube) {
          boxes = {0, 0, 0, 0, 1, 1, 1, 0};
          tris.clear();
          break;
        }
        layerGeo(*st.shp[li], boxes, tris);
      }
    }
    id = internShape(boxes, tris, w);
  }
  tintShape_[state] = id;
  return id;
}

uint32_t GpuTracer::emitterShape(uint32_t state, unsigned skipLayers) {
  std::lock_guard<std::mutex> l(shapeMu_);
  return shapeFor(state, skipLayers);
}

// ------------------------------------------------------------------------------------------------ the world copy
uint32_t GpuTracer::listAlloc(uint32_t n) {
  if (n == 0) return 0;
  for (auto it = listFree_.begin(); it != listFree_.end(); ++it) {
    if (it->second < n) continue;
    uint32_t off = it->first, len = it->second;
    listFree_.erase(it);
    if (len > n) listFree_[off + n] = len - n;
    return off;
  }
  if ((size_t)(listEnd_ + n) * 4 > maxBlock_) return UINT32_MAX;
  uint32_t off = listEnd_;
  listEnd_ += n;
  if (list_.size() < listEnd_) list_.resize(std::max<size_t>(listEnd_, list_.size() * 3 / 2 + 4096));
  return off;
}
void GpuTracer::listFree(uint32_t off, uint32_t n) {
  if (n == 0) return;
  auto it = listFree_.emplace(off, n).first;
  auto nx = std::next(it);
  if (nx != listFree_.end() && it->first + it->second == nx->first) {
    it->second += nx->second;
    listFree_.erase(nx);
  }
  if (it != listFree_.begin()) {
    auto pv = std::prev(it);
    if (pv->first + pv->second == it->first) {
      pv->second += it->second;
      listFree_.erase(it);
      it = pv;
    }
  }
  if (it->first + it->second == listEnd_) {
    listEnd_ = it->first;
    listFree_.erase(it);
  }
}

void GpuTracer::release(Cell& c) {
  if (c.slot >= 0) {
    occFree_.push_back(c.slot);
    c.slot = -1;
  }
  listFree(c.listOff, c.listLen);
  c.listOff = c.listLen = 0;
}

void GpuTracer::setColumn(World& w, int cx, int cz) {
  size_t i = kColBase + (size_t)(((cz & 63) * 64 + (cx & 63)) * 2);
  int top = w.columnTop(cx, cz);
  fixed_[i] = (uint32_t)top;
  fixed_[i + 1] = ((uint32_t)cx & 1023u) | (((uint32_t)cz & 1023u) << 10) | (1u << 30);
  fixedLo_ = std::min(fixedLo_, i);
  fixedHi_ = std::max(fixedHi_, i + 2);
}

// Copy one chunk's light-blocking cells: none, all full cubes, or a record (occupancy, full cubes, shapes).
bool GpuTracer::rebuild(World& w, ivec3 cp) {
  const size_t gi = gridIndex(cp);
  Cell& c = cells_[gi];
  auto setEntry = [&](uint32_t entry, uint32_t tag) {
    fixed_[gi * 2] = entry;
    fixed_[gi * 2 + 1] = tag;
    fixedLo_ = std::min(fixedLo_, gi * 2);
    fixedHi_ = std::max(fixedHi_, gi * 2 + 2);
  };
  auto ch = w.chunk(cp);
  if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) {
    release(c);
    c.tag = 0;
    setEntry(0, 0);
    return true;
  }
  static thread_local std::vector<uint32_t> bits, entries;
  static thread_local std::vector<std::pair<uint32_t, uint32_t>> tinted;  // cell, state
  bits.assign(3072, 0);
  entries.clear();
  tinted.clear();
  bool any = false;
  uint32_t water = 0;  // the tint word of the chunk's usual water (its other tinted cells get a tint shape each)
  bool allWater = false;
  {
    std::lock_guard<std::mutex> l(ch->mu);
    const auto* o = ch->occ.get();
    const auto* f = ch->occFull.get();
    const auto* tn = ch->tint.get();
    if (o || tn) {
      std::lock_guard<std::mutex> sl(shapeMu_);
      for (int wd = 0; wd < CS3 / 64; wd++) {
        uint64_t ob = o ? o[wd].load(std::memory_order_relaxed) : 0, fb = f ? f[wd].load(std::memory_order_relaxed) : 0;
        uint64_t tb = tn ? tn[wd].load(std::memory_order_relaxed) : 0;
        uint64_t shaped = ob & ~fb;
        while (shaped) {
          int b = __builtin_ctzll(shaped);
          shaped &= shaped - 1;
          int ci = wd * 64 + b;
          uint32_t id = shapeFor(ch->blocks.get(ci), 0);
          if (id == 1) fb |= 1ull << b;                 // a cube after all (leaves): no shape needed
          else if (id == 0) ob &= ~(1ull << b);         // nothing there blocks light
          else entries.push_back(((uint32_t)ci << 16) | id);
        }
        tb &= ~fb;  // (light never gets into a full cube)
        for (uint64_t t = tb; t;) {
          int b = __builtin_ctzll(t);
          t &= t - 1;
          tinted.push_back({(uint32_t)(wd * 64 + b), ch->blocks.get(wd * 64 + b)});
        }
        bits[(size_t)wd * 2] = (uint32_t)ob;
        bits[(size_t)wd * 2 + 1] = (uint32_t)(ob >> 32);
        bits[1024 + (size_t)wd * 2] = (uint32_t)fb;
        bits[1024 + (size_t)wd * 2 + 1] = (uint32_t)(fb >> 32);
        any = any || ob;
      }
      if (!tinted.empty()) {
        // the most common water: a run of equal states is common, so count by state first
        std::unordered_map<uint32_t, uint32_t> counts;
        for (auto& [ci, s] : tinted) {
          uint32_t w = tintWord(s);
          if (w & (1u << 30)) counts[w]++;
        }
        uint32_t best = 0;
        for (auto& [w, n] : counts)
          if (n > best || (n == best && w < water)) { best = n; water = w; }
        allWater = !any && tinted.size() == (size_t)CS3 && best == (uint32_t)CS3;
        for (auto& [ci, s] : tinted) {
          uint32_t w = tintWord(s);
          if (!w) continue;  // (it no longer tints)
          bits[2048 + (ci >> 5)] |= 1u << (ci & 31);
          any = true;
          if (w == water) continue;
          uint32_t id = tintShapeFor(s);
          if (id) entries.push_back((ci << 16) | id);
        }
      }
    }
  }
  uint32_t tag = tagOf(cp);
  if (!any || allWater) {
    release(c);
    c.tag = tag;
    c.pos = cp;
    setEntry(allWater ? water : 0, tag);  // (a tint word: >= 1 << 31, never a record)
    return true;
  }
  bool allFull = entries.empty();
  for (size_t k = 0; k < 2048 && allFull; k++) allFull = bits[k] == 0xffffffffu;
  if (allFull) {
    release(c);
    c.tag = tag;
    c.pos = cp;
    setEntry(1, tag);
    return true;
  }
  if (c.slot < 0) {
    if (!occFree_.empty()) {
      c.slot = occFree_.back();
      occFree_.pop_back();
    } else {
      if ((size_t)(occSlots_ + 1) * kOccWords * 4 > maxBlock_) return false;
      c.slot = occSlots_++;
      if (occ_.size() < (size_t)occSlots_ * kOccWords) occ_.resize(std::max<size_t>((size_t)occSlots_ * kOccWords, occ_.size() * 3 / 2));
    }
  }
  uint32_t n = (uint32_t)entries.size();
  if (n != c.listLen) {
    listFree(c.listOff, c.listLen);
    c.listLen = 0;
    c.listOff = listAlloc(n);
    if (c.listOff == UINT32_MAX) {
      c.listOff = 0;
      occFree_.push_back(c.slot);
      c.slot = -1;
      return false;
    }
    c.listLen = n;
  }
  std::sort(entries.begin(), entries.end());
  if (n) {
    std::copy(entries.begin(), entries.end(), list_.begin() + c.listOff);
    listLo_ = std::min(listLo_, (size_t)c.listOff);
    listHi_ = std::max(listHi_, (size_t)c.listOff + n);
  }
  uint32_t* rec = occ_.data() + (size_t)c.slot * kOccWords;
  std::copy(bits.begin(), bits.end(), rec);
  rec[3072] = c.listOff;
  rec[3073] = n;
  rec[3074] = water;
  rec[3075] = 0;
  occDirty_.push_back(c.slot);
  c.tag = tag;
  c.pos = cp;
  setEntry((uint32_t)c.slot + 2, tag);
  return true;
}

void GpuTracer::syncWorld(World& w, vec3 camPos) {
  double t0 = nowSeconds();
  ivec3 cc(ifloor(camPos.x) >> CS_BITS, ifloor(camPos.y) >> CS_BITS, ifloor(camPos.z) >> CS_BITS);
  std::vector<ivec3> fresh;
  if (world_ != &w) {
    // a new world: start over
    if (world_) world_->setChangeFeed(false);
    for (Cell& c : cells_) {
      release(c);
      c = Cell();
    }
    std::fill(fixed_.begin(), fixed_.end(), 0u);
    fixedLo_ = 0;
    fixedHi_ = fixed_.size();
    pending_.clear();
    world_ = &w;
    w.setChangeFeed(true);
    scanned_ = false;
  }
  for (ivec3 p : w.takeChanged()) fresh.push_back(p);
  if (!scanned_ || cc != centre_) {
    centre_ = cc;
    full_ = false;  // (room may have been freed)
    // what left the window goes; what is loaded inside it and not copied yet comes
    for (Cell& c : cells_)
      if (c.tag && !inWindow(c.pos)) {
        size_t gi = gridIndex(c.pos);
        release(c);
        c.tag = 0;
        if (fixed_[gi * 2 + 1] == tagOf(c.pos)) {
          fixed_[gi * 2] = fixed_[gi * 2 + 1] = 0;
          fixedLo_ = std::min(fixedLo_, gi * 2);
          fixedHi_ = std::max(fixedHi_, gi * 2 + 2);
        }
      }
    for (auto& ch : w.loadedChunks()) {
      if (!inWindow(ch->pos) || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) continue;
      const Cell& c = cells_[gridIndex(ch->pos)];
      if (c.tag != tagOf(ch->pos)) fresh.push_back(ch->pos);
    }
    for (int dz = -kWin; dz <= kWin; dz++)
      for (int dx = -kWin; dx <= kWin; dx++) setColumn(w, cc.x + dx, cc.z + dz);
    scanned_ = true;
  }
  for (ivec3 p : fresh)
    if (inWindow(p)) pending_.push_back(p);
  // nearest first, within a time budget; what is left limits how far out the copy is complete
  if (!pending_.empty()) {
    std::sort(pending_.begin(), pending_.end(), [&](const ivec3& a, const ivec3& b) {
      int da = cheb(a - cc), db = cheb(b - cc);
      if (da != db) return da > db;  // (nearest at the back)
      return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
    });
    pending_.erase(std::unique(pending_.begin(), pending_.end()), pending_.end());
    std::vector<std::pair<int, int>> cols;
    while (!pending_.empty() && !full_) {
      ivec3 p = pending_.back();
      if (!inWindow(p)) { pending_.pop_back(); continue; }
      if (nowSeconds() - t0 > 0.004) break;
      if (!rebuild(w, p)) {
        if (!full_) logInfo("GPU light tracing: GPU buffer limit reached, the copy of the world is not complete");
        full_ = true;
        break;
      }
      pending_.pop_back();
      cols.push_back({p.x, p.z});
    }
    std::sort(cols.begin(), cols.end());
    cols.erase(std::unique(cols.begin(), cols.end()), cols.end());
    for (auto& c : cols) setColumn(w, c.first, c.second);
  }
  int cover = kWin - kReach;
  for (ivec3 p : pending_) cover = std::min(cover, cheb(p - cc) - kReach);
  if (full_) {
    // the copy cannot grow: what fits stays, rays only from chunks whose surroundings are complete
    cover = std::min(cover, kWin - kReach);
  }
  coverR_ = cover;
  stats.pending = (int)pending_.size();
  stats.coverR = cover;
  stats.mirrored = occSlots_ - (int)occFree_.size();
  stats.syncMs = (nowSeconds() - t0) * 1000.0;
}

bool GpuTracer::covers(ivec3 cp) const {
  int r = coverR_.load();
  if (r < 0 || !world_) return false;
  return cheb(cp - centre_) <= r;
}

void GpuTracer::syncBodies(const std::shared_ptr<const std::vector<LightBody>>& bodies) {
  const void* key = bodies.get();
  if (key == bodiesSeen_) return;
  bodiesSeen_ = key;
  bodyCount_ = 0;
  bodiesDirty_ = true;
  bodyData_.clear();
  if (!bodies || bodies->empty()) return;
  std::vector<uint32_t> d((size_t)bodies->size() * 16, 0);
  std::unordered_map<const BodyShape*, uint32_t> cellsOf;
  std::lock_guard<std::mutex> sl(shapeMu_);
  for (const LightBody& b : *bodies) {
    const BodyShape& S = *b.shape;
    if (S.size.x <= 0 || S.size.y <= 0 || S.size.z <= 0) continue;
    auto it = cellsOf.find(&S);
    uint32_t off;
    if (it != cellsOf.end()) off = it->second;
    else {
      off = (uint32_t)d.size();
      for (uint32_t s : S.cells) d.push_back(s ? shapeFor(s, 0) : 0u);
      cellsOf[&S] = off;
    }
    uint32_t* h = d.data() + (size_t)bodyCount_ * 16;
    vec3 p = b.turned ? b.pivot : b.pos;
    h[0] = fbits(p.x);
    h[1] = fbits(p.y);
    h[2] = fbits(p.z);
    h[3] = (uint32_t)S.size.x;
    h[4] = (uint32_t)S.size.y;
    h[5] = (uint32_t)S.size.z;
    h[6] = off;
    h[7] = b.turned ? 1u : 0u;
    h[8] = fbits(b.q.x);
    h[9] = fbits(b.q.y);
    h[10] = fbits(b.q.z);
    h[11] = fbits(b.q.w);
    // the world box: its corner and size (whole voxels, rounded up; at most 1023 each)
    vec3 ext = b.mx - b.mn;
    h[12] = fbits(b.mn.x);
    h[13] = fbits(b.mn.y);
    h[14] = fbits(b.mn.z);
    h[15] = (uint32_t)std::min(1023, (int)std::ceil(ext.x)) | ((uint32_t)std::min(1023, (int)std::ceil(ext.y)) << 10) |
            ((uint32_t)std::min(1023, (int)std::ceil(ext.z)) << 20);
    bodyCount_++;
  }
  bodyData_.swap(d);
}

// ------------------------------------------------------------------------------------------------ GPU side
bool GpuTracer::ensure(GLuint& buf, size_t& cap, size_t bytes, bool keep, const void* data) {
  bytes = std::max<size_t>(bytes, 64);
  if (bytes <= cap && cap) return false;
  size_t nc = std::max(bytes, cap * 2);
  if (nc > maxBlock_) nc = std::max(bytes, maxBlock_);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
  glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)nc, nullptr, GL_DYNAMIC_DRAW);
  if (keep && data) glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)std::min(bytes, nc), data);
  cap = nc;
  return true;
}

bool GpuTracer::upload() {
  // the chunk grid and column tops
  if (ensure(fixedBuf_, fixedCap_, fixed_.size() * 4, true, fixed_.data())) {
    fixedLo_ = SIZE_MAX;
    fixedHi_ = 0;
  } else if (fixedLo_ < fixedHi_) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, fixedBuf_);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr)(fixedLo_ * 4), (GLsizeiptr)((fixedHi_ - fixedLo_) * 4), fixed_.data() + fixedLo_);
    fixedLo_ = SIZE_MAX;
    fixedHi_ = 0;
  }
  // chunk records
  size_t occBytes = (size_t)occSlots_ * kOccWords * 4;
  if (ensure(occBuf_, occCap_, occBytes, true, occ_.data())) {
    occDirty_.clear();
  } else if (!occDirty_.empty()) {
    std::sort(occDirty_.begin(), occDirty_.end());
    occDirty_.erase(std::unique(occDirty_.begin(), occDirty_.end()), occDirty_.end());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, occBuf_);
    size_t a = 0;
    while (a < occDirty_.size()) {
      size_t b = a + 1;
      while (b < occDirty_.size() && occDirty_[b] == occDirty_[b - 1] + 1) b++;
      size_t w0 = (size_t)occDirty_[a] * kOccWords, w1 = (size_t)(occDirty_[b - 1] + 1) * kOccWords;
      glBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr)(w0 * 4), (GLsizeiptr)((w1 - w0) * 4), occ_.data() + w0);
      a = b;
    }
    occDirty_.clear();
  }
  // shape lists
  if (ensure(listBuf_, listCap_, (size_t)listEnd_ * 4, true, list_.data())) {
    listLo_ = SIZE_MAX;
    listHi_ = 0;
  } else if (listLo_ < listHi_) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, listBuf_);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr)(listLo_ * 4), (GLsizeiptr)((listHi_ - listLo_) * 4), list_.data() + listLo_);
    listLo_ = SIZE_MAX;
    listHi_ = 0;
  }
  // shapes (small, rarely change: all of them again)
  {
    std::lock_guard<std::mutex> sl(shapeMu_);
    if (shapesDirty_) {
      size_t ns = hdr_.size() / 4;
      std::vector<uint32_t> d(hdr_.size() + geo_.size());
      for (size_t s = 0; s < ns; s++) {
        d[s * 4] = hdr_[s * 4] + (uint32_t)ns;
        d[s * 4 + 1] = hdr_[s * 4 + 1];
        d[s * 4 + 2] = hdr_[s * 4 + 2];
        d[s * 4 + 3] = hdr_[s * 4 + 3];  // the tint word (0: what blocks light)
      }
      std::memcpy(d.data() + hdr_.size(), geo_.data(), geo_.size() * 4);
      if (!ensure(shapeBuf_, shapeCap_, d.size() * 4, true, d.data())) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, shapeBuf_);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)(d.size() * 4), d.data());
      }
      shapesDirty_ = false;
    }
  }
  // rigid bodies
  if (bodiesDirty_) {
    if (!ensure(bodyBuf_, bodyCap_, bodyData_.size() * 4, true, bodyData_.data()) && !bodyData_.empty()) {
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, bodyBuf_);
      glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)(bodyData_.size() * 4), bodyData_.data());
    }
    bodiesDirty_ = false;
  } else {
    ensure(bodyBuf_, bodyCap_, 64, false, nullptr);
  }
  stats.gpuBytes = fixedCap_ + occCap_ + listCap_ + shapeCap_ + bodyCap_;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  return true;
}

void GpuTracer::submit(std::shared_ptr<GpuBatch> b) {
  queued_ += (long long)b->samples.size();
  std::lock_guard<std::mutex> l(qMu_);
  queue_.push_back(std::move(b));
}

void GpuTracer::finish(Flight& f, bool ok) {
  if (f.fence) {
    g_glx.deleteSync(f.fence);
    f.fence = nullptr;
  }
  std::vector<std::shared_ptr<GpuBatch>> bs;
  bs.swap(f.batches);
  if (ok) {
    // the results, and how long the GPU took (the per-frame sample cap follows it)
    std::vector<uint32_t> out((size_t)f.count * 8);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, f.out);
    g_glx.getBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)(out.size() * 4), out.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    if (f.timed) {
      uint64_t ns = 0;
      g_glx.getQueryObjectui64v(f.query, GL_QUERY_RESULT, &ns);
      double ms = (double)ns * 1e-6;
      if (ms > 0.01 && f.count >= 256) {
        double rate = f.count / (ms * 1e-3);
        stats.rate = stats.rate > 0 ? stats.rate * 0.7 + rate * 0.3 : rate;
        stats.gpuMs = stats.gpuMs > 0 ? stats.gpuMs * 0.7 + ms * 0.3 : ms;
      }
    }
    if (stats.rate > 0) stats.cap = (int)std::clamp(stats.rate * budgetMs * 1e-3, 2048.0, 1048576.0);
    size_t at = 0;
    for (auto& b : bs) {
      b->results.resize(b->samples.size());
      for (size_t i = 0; i < b->samples.size(); i++, at++) {
        const uint32_t* r = out.data() + at * 8;
        GpuResult& R = b->results[i];
        auto lo = [](uint32_t v) { return halfToFloat((uint16_t)(v & 0xffff)); };
        auto hi = [](uint32_t v) { return halfToFloat((uint16_t)(v >> 16)); };
        R.lamps = vec3(lo(r[0]), hi(r[0]), lo(r[1]));
        R.lampAt = vec3(hi(r[6]), lo(r[7]), hi(r[7]));
        R.sun = vec3(hi(r[1]), lo(r[2]), hi(r[2]));
        uint32_t code = r[3];
        R.kind = (int)(code & 3);
        const vec3 T(lo(r[5]), hi(r[5]), lo(r[6]));
        R.sky = vec3(0, 0, 0);
        R.tint = T;
        if (b->samples[i].n & kGpuFresh) {
          R.sky = T;
          R.tint = vec3(1, 1, 1);
          R.kind = 0;
        } else {
          R.dir = octUnpack(r[4]);
          if (R.kind == 3) {
            R.face = (int)((code >> 2) & 7);
            R.cell = ivec3((int8_t)(code >> 8), (int8_t)(code >> 16), (int8_t)(code >> 24));
          }
        }
      }
      b->ok = true;
    }
    stats.samples += (uint64_t)f.count;
  }
  f.count = 0;
  f.timed = false;
  for (auto& b : bs) {
    if (!ok) b->ok = false;
    auto done = std::move(b->done);
    b->done = nullptr;
    if (done) done(b);
  }
}

void GpuTracer::poll(bool wait) {
  for (Flight& f : flights_) {
    if (!f.fence) continue;
    GLenum r = g_glx.clientWaitSync(f.fence, GL_SYNC_FLUSH_COMMANDS_BIT, wait ? 1000000000ull : 0);
    if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED) finish(f, true);
    else if (r == GL_WAIT_FAILED) finish(f, false);
  }
}

void GpuTracer::dispatch() {
  Flight* fl = nullptr;
  for (Flight& f : flights_)
    if (!f.fence) { fl = &f; break; }
  if (!fl) return;
  // whole batches up to the cap (at least one)
  std::vector<std::shared_ptr<GpuBatch>> take, drop;
  size_t count = 0, ems = 0;
  {
    std::lock_guard<std::mutex> l(qMu_);
    while (!queue_.empty() && (take.empty() || count + queue_.front()->samples.size() <= (size_t)stats.cap)) {
      auto b = std::move(queue_.front());
      queue_.pop_front();
      queued_ -= (long long)b->samples.size();
      if (!covers(b->chunk) || b->samples.empty()) { drop.push_back(std::move(b)); continue; }  // moved away meanwhile
      count += b->samples.size();
      ems += b->emitters.size();
      take.push_back(std::move(b));
    }
  }
  for (auto& b : drop) {
    b->ok = false;
    auto done = std::move(b->done);
    if (done) done(b);
  }
  if (take.empty()) return;
  // samples (2 uvec4 each), then each batch's lamps (4 uvec4 each)
  std::vector<uint32_t> d((count * 2 + ems * 4) * 4, 0);
  size_t si = 0, ei = count * 2;
  for (auto& b : take) {
    uint32_t emOff = (uint32_t)ei, emN = (uint32_t)b->emitters.size();
    for (const GpuEmitter& e : b->emitters) {
      uint32_t* q = d.data() + ei * 4;
      q[0] = fbits(e.pos.x); q[1] = fbits(e.pos.y); q[2] = fbits(e.pos.z); q[3] = e.shape;
      q[4] = fbits(e.half.x); q[5] = fbits(e.half.y); q[6] = fbits(e.half.z);
      q[8] = fbits(e.em.x); q[9] = fbits(e.em.y); q[10] = fbits(e.em.z);
      q[12] = fbits(e.cell.x); q[13] = fbits(e.cell.y); q[14] = fbits(e.cell.z);
      ei += 4;
    }
    for (size_t i = 0; i < b->samples.size(); i++, si++) {
      const GpuSample& s = b->samples[i];
      uint32_t* q = d.data() + si * 8;
      q[0] = fbits(s.p[0]); q[1] = fbits(s.p[1]); q[2] = fbits(s.p[2]); q[3] = s.n;
      q[4] = emOff; q[5] = emN; q[6] = (uint32_t)mix64(((uint64_t)b->seed << 32) ^ i); q[7] = 0;
    }
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, fl->in);
  glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)(d.size() * 4), d.data(), GL_STREAM_DRAW);
  fl->inCap = d.size() * 4;
  size_t outBytes = std::max<size_t>(count * 32, 64);
  if (outBytes > fl->outCap) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, fl->out);
    glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)outBytes, nullptr, GL_STREAM_READ);
    fl->outCap = outBytes;
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  GLuint bufs[7] = {fixedBuf_, occBuf_, listBuf_, shapeBuf_, bodyBuf_, fl->in, fl->out};
  for (GLuint k = 0; k < 7; k++) g_glx.bindBufferBase(GL_SHADER_STORAGE_BUFFER, k, bufs[k]);
  glUseProgram(prog_);
  glUniform1ui(uCount_, (GLuint)count);
  glUniform1ui(uBodies_, bodyCount_);
  const GpuBatch& nb = *take.back();
  glUniform3f(uSunDir_, nb.sunDir.x, nb.sunDir.y, nb.sunDir.z);
  glUniform1i(uSunUp_, nb.sunUp ? 1 : 0);
  glUniform3fv(uSkyDirs_, 13, skyDirs_);
  fl->timed = timer_ && fl->query;
  if (fl->timed) g_glx.beginQuery(GL_TIME_ELAPSED, fl->query);
  g_glx.dispatchCompute((GLuint)((count + 63) / 64), 1, 1);
  if (fl->timed) g_glx.endQuery(GL_TIME_ELAPSED);
  g_glx.memoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
  fl->fence = g_glx.fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  for (GLuint k = 0; k < 7; k++) g_glx.bindBufferBase(GL_SHADER_STORAGE_BUFFER, k, 0);
  glUseProgram(0);
  fl->batches = std::move(take);
  fl->count = (int)count;
  stats.lastCount = (int)count;
}

void GpuTracer::frame(World& w, vec3 camPos, const std::shared_ptr<const std::vector<LightBody>>& bodies) {
  if (!prog_) return;
  poll(false);
  syncWorld(w, camPos);
  syncBodies(bodies);
  upload();
  dispatch();
}

void GpuTracer::cancelAll() {
  for (Flight& f : flights_)
    if (f.fence || !f.batches.empty()) finish(f, false);
  std::deque<std::shared_ptr<GpuBatch>> q;
  {
    std::lock_guard<std::mutex> l(qMu_);
    q.swap(queue_);
    queued_ = 0;
  }
  for (auto& b : q) {
    b->ok = false;
    auto done = std::move(b->done);
    if (done) done(b);
  }
}
