// World shaders. Textures are procedural functions of the integer 3D texel coordinate in world
// space (16 texels per voxel), so no texture ever repeats or tiles. Each texture definition is a
// pattern + 4 colours + 4 params stored in a small GPU table; mixing blends two of them.
#include "gfx/shaders.h"
#include "world/registry.h"
#include "core/util.h"
#include <string>

static std::string rotTable() {
  // The 24 orientations, inverted (world to model space), as signed axis permutations: for each model axis k,
  // bits 3k..3k+1 name the world axis it reads and bit 3k+2 says it is negated.
  std::string s = "const uint ROTC[24] = uint[24](";
  for (int r = 0; r < 24; r++) {
    const Orientation& o = orientation(r);
    unsigned code = 0;
    for (int k = 0; k < 3; k++)      // row k of the inverse = column k of o.m
      for (int j = 0; j < 3; j++)
        if (o.m[j][k] != 0) code |= (unsigned)(j | (o.m[j][k] < 0 ? 4 : 0)) << (3 * k);
    s += std::to_string(code) + "u";
    if (r < 23) s += ",";
  }
  s += ");\n";
  return s;
}

static const char* kCommon = R"(
uniform highp sampler2D uTexDef;  // 8 x N RGBA8 texture definitions (highp: ids are rebuilt from bytes)
uniform highp usampler2D uMat; // 1024 x M material table
uniform highp sampler2D uLight;   // face light atlas (1024 wide)
uniform highp sampler2D uDetail;  // light detail blocks (1024 wide)
uniform mediump sampler2DArray uImages;
uniform mediump sampler3D uNoise;  // 64^3 random lattice values, linear filtering, wraps
uniform float uTime;

uint hsh(uint x){ x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
// Position hash. One multiply per axis, summed, then one finaliser: phones multiply 32-bit integers slowly
// (three instructions each on Adreno, a slow special-function unit on Mali), so hashes are kept few and cheap.
// Hashes of the same position share the products, and neighbouring cells differ only by adding a constant.
const uint HX = 0x8da6b343u, HY = 0xd8163841u, HZ = 0xcb1ab31fu;
uint hb(uvec3 p){ return p.x * HX + p.y * HY + p.z * HZ; }
float hu(uint x){ return float(hsh(x) >> 8) * (1.0/16777216.0); }
uint hsh3(uvec3 p, uint s){ return hsh(hb(p) + s); }
float hf(uvec3 p, uint s){ return hu(hb(p) + s); }
// Smooth value noise on the integer texel lattice with cell size S (texels); p is offset-positive.
// Random values at the lattice points, interpolated with smoothstep weights. The values come from uNoise,
// whose linear filter blends the 8 corners in one fetch at the smoothstep-warped position, instead of 8
// hashes. The lattice wraps every 64 cells (64 * S texels); each seed shifts it.
float vn(uvec3 p, uint S, uint s){
  uvec3 c = p / S; vec3 f = (vec3(p - c * S) + 0.5) / float(S);
  f = f * f * (3.0 - 2.0 * f);
  uint o = s * 0x9e3779b9u;
  vec3 q = vec3((c + uvec3(o >> 26u, o >> 20u, o >> 14u)) & 63u) + f + 0.5;
  return texture(uNoise, q * (1.0 / 64.0)).r;
}
vec4 tdef(int t, int k){ return texelFetch(uTexDef, ivec2(k, t), 0); }
vec4 ramp(int t, float v){
  v = clamp(v, 0.0, 1.0) * 3.0;
  vec4 c0 = tdef(t,2), c1 = tdef(t,3), c2 = tdef(t,4), c3 = tdef(t,5);
  if (v < 1.0) return mix(c0, c1, v);
  if (v < 2.0) return mix(c1, c2, v - 1.0);
  return mix(c2, c3, v - 2.0);
}
// face-plane coordinates (u along, v up) from model-space texel coords and axis normal
void faceUV(uvec3 p, ivec3 n, out uint u, out uint v, out uint d){
  if (n.y != 0) { u = p.x; v = p.z; d = p.y; }
  else if (n.x != 0) { u = p.z; v = p.y; d = p.x; }
  else { u = p.x; v = p.y; d = p.z; }
}
const uint OFS = 67108864u; // keeps texel coordinates positive
// how much of its texture's glow a texel shows (1: all; a pattern may lower it, e.g. to light only part of a face)
float gGlow;
// Surface depth (Settings > Graphics): 0 flat, 1 relief shading, 2 relief shading and parallax. TEX_DEBUG n > 0 draws
// one channel of the textures instead of the lit world (1 colour, 2 roughness, 3 metal, 4 height, 5 normal).
#ifndef RELIEF
#define RELIEF 0
#endif
#ifndef TEX_DEBUG
#define TEX_DEBUG 0
#endif
// What a texel is besides its colour. texColor starts them at the texture's own values (texel 7 of its row) and a
// pattern may set them per texel:
float gRough;   // roughness 0 (mirror) .. 1 (matte)
float gMetal;   // metalness 0..1
float gHeight;  // 1 at the face .. 0 at the bottom of its deepest crevice
vec2 gSlope;    // how fast the height rises along the face's u and v, per texel (height units: 1 = the full depth)
float gDepth;   // the texture's relief: how deep its crevices are (texels, 0..4)
// The world shader shades by them (RELIEF >= 1): its tangent normal is normalize(vec3(-gSlope * gDepth, 1)), and
// crevices (low gHeight) are darker. A pattern that sets none of them is flat, as patterns were before.

// Height of a texel in one of the parallax shapes (PAR_* in world/registry.h): cells with a sunken joint (0) and a
// bevelled rim around a flat top (1). l: the texel's place in its cell along one axis (0 is the joint), S the size.
float jointH(uint l, uint S){ uint e = min(l, S - l); return e == 0u ? 0.0 : (e == 1u ? 0.65 : 1.0); }
// 1 brick bond (rows of 4 texels, bricks of 8, every other row half a brick along), 2 tile grid (square cells of
// gridSize(params.x) texels), 3 boards (4 texels wide along model X; on the x faces their 4 x 4 ends), 4 panels (16
// texels, joints at the voxel's edges). Patterns of these shapes take their height from here, so what parallax shifts
// is what is drawn. (Sizes are powers of two: a remainder is then a mask, where dividing costs phones dearly.)
uint gridSize(float x){ return 4u << uint(x * 2.99); }  // 4, 8 or 16 texels
float proxyHeight(int rk, uvec3 p, ivec3 n, vec4 prm){
  uint fu, fv, fd; faceUV(p, n, fu, fv, fd);
  uint m = rk == 2 ? gridSize(prm.x) - 1u : (rk == 4 ? 15u : 3u);
  float hv = jointH(fv & m, m + 1u);  // across the rows
  if (rk == 1) return min(hv, jointH((fu + (fv & 4u)) & 7u, 8u));
  if (rk == 3 && n.x == 0) return hv;
  return min(hv, jointH(fu & m, m + 1u));
}

@MODPATTERNS@
// Evaluate texture t at model-space texel p (offset positive), axis normal n.
vec4 texColor(int t, uvec3 p, ivec3 n, vec3 lp){
  gGlow = 1.0;
  vec4 sf = tdef(t, 7);
  gRough = sf.r; gMetal = sf.g; gDepth = sf.b * 4.0; gHeight = 1.0; gSlope = vec2(0.0);
  vec4 h0 = tdef(t, 0); vec4 prm = tdef(t, 1);
  int pat = int(h0.r * 255.0 + 0.5);
  uint s = uint(t) * 7919u + 13u;
  float r = hf(p, s);
  uint fu, fv, fd; faceUV(p, n, fu, fv, fd);
  vec4 c;
  if (pat == 0) { c = mix(tdef(t,2), tdef(t,3), r * prm.x); }
  else if (pat == 1) { c = ramp(t, vn(p, 4u + uint(prm.x * 8.0), s) * 0.65 + r * 0.35 * (0.3 + prm.y)); }
  else if (pat == 2) { // stone
    float v = vn(p, 7u, s) * 0.5 + vn(p, 3u, s + 1u) * 0.3 + r * 0.2;
    c = ramp(t, v);
    float cr = abs(vn(p, 11u, s + 2u) - 0.5);
    if (cr < 0.025 * (0.5 + prm.x)) c = mix(c, tdef(t,5), 0.7);
  }
  else if (pat == 3) { // speckle (granite)
    c = mix(tdef(t,2), tdef(t,3), vn(p, 5u, s) * 0.8 + r * 0.2);
    float q = hf(p, s + 9u);
    if (q > 1.0 - prm.x * 0.35) c = (q > 1.0 - prm.x * 0.12) ? tdef(t,5) : tdef(t,4);
  }
  else if (pat == 4) { // strata: horizontal bands in model Y
    float wob = vn(p, 12u, s) * 6.0;
    uint bh = 3u + uint(prm.x * 10.0);
    uint band = (p.y + uint(wob)) / bh;
    float bc = hf(uvec3(band, 7u, 3u), s);
    c = ramp(t, bc * 0.85 + r * 0.15 * prm.y);
  }
  else if (pat == 5) { // dirt
    c = ramp(t, vn(p, 3u, s) * 0.55 + r * 0.45);
    if (hf(p, s + 4u) > 0.985) c = tdef(t,5);
  }
  else if (pat == 6) { // grass
    float patchN = vn(p, 9u, s);
    c = ramp(t, patchN * 0.5 + r * 0.5 * (0.5 + prm.y));
    if (hf(p, s + 5u) > 0.97) c = tdef(t,5);
  }
  else if (pat == 7) { // sand
    c = mix(tdef(t,2), tdef(t,3), vn(p, 6u, s) * 0.5 + r * 0.5);
    if (r > 0.94) c = tdef(t,4);
    if (hf(p, s+3u) > 0.992) c = tdef(t,5);
  }
  else if (pat == 8) { // gravel: pebble cells
    uvec3 q = (p + uvec3(uint(vn(p, 5u, s) * 3.0))) / 3u;
    float pc = hf(q, s + 1u);
    c = ramp(t, pc * 0.8 + r * 0.2);
    uvec3 m = (p + uvec3(uint(vn(p, 5u, s) * 3.0))) % 3u;
    if (m.x == 0u && m.y == 0u) c *= 0.75;
  }
  else if (pat == 9) { // planks: boards along model X, 4 texels wide
    uint by = p.y / 4u, bz = p.z / 4u;
    uint boff = hsh3(uvec3(by, bz, 1u), s) % 32u;
    uint seg = (p.x + boff) / 24u;
    float bcol = hf(uvec3(by, bz, seg), s);
    float grain = vn(uvec3(p.x / 6u, p.y, p.z), 2u, s + 3u);
    c = ramp(t, bcol * 0.45 + grain * 0.4 + r * 0.15);
    bool seam = (n.x == 0) && ((n.y == 0 && p.y % 4u == 0u) || (n.y != 0 && p.z % 4u == 0u));
    if (seam || ((p.x + boff) % 24u == 0u && n.x == 0)) c = tdef(t,5);
  }
  else if (pat == 10) { // bark: vertical furrows along model Y
    float f = vn(uvec3(p.x, p.y / 5u, p.z), 2u, s);
    c = ramp(t, f * 0.7 + r * 0.3);
    if (f < 0.3) c = mix(c, tdef(t,5), 0.6);
    if (n.y != 0) { // cut end: rings
      vec2 cc = fract(lp.xz) - 0.5; float rr = length(cc) * 16.0;
      c = ramp(t, fract(rr * 0.33) * 0.6 + r * 0.2);
    }
  }
  else if (pat == 11) { // rings
    vec2 cc = (n.y != 0) ? fract(lp.xz) - 0.5 : fract(lp.xy) - 0.5;
    float rr = length(cc) * 16.0 + vn(p, 4u, s) * 1.5;
    c = ramp(t, fract(rr * 0.3) * 0.7 + r * 0.3);
  }
  else if (pat == 12) { // leaves (cutout)
    float v = vn(p, 3u, s) * 0.6 + r * 0.4;
    c = ramp(t, v);
    c.a = (hf(p, s + 7u) > 0.62 + prm.x * 0.3) ? 0.0 : 1.0;
  }
  else if (pat == 13) { // bricks
    uint row = fv / 4u;
    uint off = (row % 2u) * 4u;
    uint col = (fu + off) / 8u;
    bool mortar = (fv % 4u == 0u) || ((fu + off) % 8u == 0u);
    float bc = hf(uvec3(row, col, fd / 16u), s);
    c = mortar ? tdef(t,5) : ramp(t, bc * 0.6 + r * 0.25);
  }
  else if (pat == 14) { // cobble: worley on face plane
    vec2 fp = vec2(float(fu & 65535u), float(fv & 65535u)) / 5.0;  // (texel coordinates carry OFS: too big for a float)
    vec2 ip = floor(fp);
    float d1 = 9.0, d2 = 9.0; vec2 bestc = vec2(0);
    for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
      vec2 cell = ip + vec2(i, j);
      uvec3 hc = uvec3(uvec2(cell + 1048576.0), fd / 16u);
      vec2 pt = cell + vec2(hf(hc, s), hf(hc, s + 1u));
      float d = length(fp - pt);
      if (d < d1) { d2 = d1; d1 = d; bestc = cell; } else if (d < d2) d2 = d;
    }
    float cc = hf(uvec3(uvec2(bestc + 1048576.0), 5u), s);
    c = ramp(t, cc * 0.75 + r * 0.25);
    if (d2 - d1 < 0.14) c = tdef(t,5);
  }
  else if (pat == 15) { // tiles
    uint sz = 4u + uint(prm.x * 12.0);
    bool gap = (fu % sz == 0u) || (fv % sz == 0u);
    float tc = hf(uvec3(fu / sz, fv / sz, fd / 16u), s);
    c = gap ? tdef(t,5) : ramp(t, tc * 0.5 + r * 0.15 + 0.2);
  }
  else if (pat == 16) { // metal
    float br = vn(uvec3(fu, fv / 8u, fd), 2u, s);
    c = mix(tdef(t,2), tdef(t,3), br * 0.6 + r * 0.15);
    uint lu = fu % 16u, lv = fv % 16u;
    if ((lu == 2u || lu == 13u) && (lv == 2u || lv == 13u)) c = tdef(t,4);
    if (lu == 0u || lv == 0u) c = mix(c, tdef(t,5), 0.5);
  }
  else if (pat == 17) { // glass
    uint lu = fu % 16u, lv = fv % 16u;
    bool frame = lu == 0u || lv == 0u || lu == 15u || lv == 15u;
    c = frame ? tdef(t,3) : tdef(t,2);
    if (!frame) {
      c.a = prm.x;
      if ((lu + lv) % 11u == 0u && lu > 3u && lu < 9u) c = mix(c, vec4(1.0), 0.5);
    }
  }
  else if (pat == 18) { // ore blobs
    c = ramp(t, vn(p, 5u, s) * 0.5 + r * 0.2);
    float o = vn(p, 2u, s + 11u);
    if (o > 0.72 - prm.x * 0.2) c = (r > 0.5) ? tdef(t,4) : tdef(t,5);
  }
  else if (pat == 19) { // lamp
    uint lu = fu % 16u, lv = fv % 16u;
    bool frame = lu < 2u || lv < 2u || lu > 13u || lv > 13u;
    float g = vn(p, 3u, s) * 0.5 + 0.5;
    c = frame ? tdef(t,4) : mix(tdef(t,2), tdef(t,3), g * (0.8 + 0.2 * r));
    if (!frame && (lu == 8u || lv == 8u)) c = mix(c, tdef(t,5), 0.35);
  }
  else if (pat == 20) { // crystal facets
    uint dg = (fu + fv * 2u + fd) / 3u;
    c = ramp(t, hf(uvec3(dg, fd / 4u, 1u), s) * 0.8 + r * 0.2);
    c.a = 0.85;
  }
  else if (pat == 21) { // water (animated)
    uint tt = uint(uTime * 6.0);
    float w1 = vn(p + uvec3(tt, 0u, tt / 2u), 6u, s);
    float w2 = vn(p + uvec3(0u, tt / 3u, tt), 4u, s + 1u);
    c = mix(tdef(t,2), tdef(t,3), w1 * 0.6 + w2 * 0.4);
    if (w1 * w2 > 0.55) c = mix(c, tdef(t,4), 0.6);
    c.a = prm.x;
  }
  else if (pat == 22) { // lava
    uint tt = uint(uTime * 2.0);
    float v = vn(p + uvec3(tt, 0u, tt), 5u, s) * 0.7 + vn(p, 2u, s + 3u) * 0.3;
    c = ramp(t, v);
  }
  else if (pat == 23) { // fire (cutout, flickers upward)
    uint tt = uint(uTime * 24.0);
    uint ly = p.y % 16u;
    float v = vn(uvec3(p.x, p.y + tt, p.z), 3u, s);
    float hgt = 1.0 - float(ly) / 16.0;
    float val = v * 0.6 + hgt * 0.7 - 0.25;
    c = ramp(t, clamp(val, 0.0, 1.0));
    c.a = val > 0.32 ? 1.0 : 0.0;
  }
  else if (pat == 24) { // smoke / steam (translucent)
    uint tt = uint(uTime * 8.0);
    float v = vn(uvec3(p.x, p.y + tt, p.z), 5u, s);
    c = mix(tdef(t,2), tdef(t,3), v);
    c.a = prm.x * (0.5 + v * 0.5);
  }
  else if (pat == 25) { // fabric
    bool weave = ((fu / 2u) + (fv / 2u)) % 2u == 0u;
    c = mix(tdef(t,2), tdef(t,3), (weave ? 0.25 : 0.0) + vn(p, 6u, s) * 0.3 + r * 0.25);
  }
  else if (pat == 26) { // ice
    c = mix(tdef(t,2), tdef(t,3), vn(p, 8u, s) * 0.7 + r * 0.3);
    float cr = abs(vn(p, 10u, s + 4u) - 0.5);
    if (cr < 0.02) c = tdef(t,4);
    c.a = prm.x;
  }
  else if (pat == 27) { // marble veins
    float v = abs(vn(p, 13u, s) - vn(p, 5u, s + 1u) * 0.5 - 0.25);
    c = mix(tdef(t,2), tdef(t,3), r * 0.2);
    if (v < 0.04 + prm.x * 0.05) c = tdef(t,4);
  }
  else if (pat == 28) { // moss
    float v = vn(p, 4u, s) * 0.6 + vn(p, 2u, s + 1u) * 0.2 + r * 0.2;
    c = ramp(t, v);
  }
  else if (pat == 29) { // plant blades (cutout)
    uint bx = p.x, bz = p.z;
    float bh = hf(uvec3(bx, 0u, bz), s) * 12.0 + 3.0;
    uint ly = p.y % 16u;
    float tip = float(ly) / bh;
    c = ramp(t, tip * 0.7 + r * 0.3);
    c.a = float(ly) < bh && hf(uvec3(bx, 1u, bz), s) < 0.7 ? 1.0 : 0.0;
  }
  else if (pat == 30) { // flower: stem + petals
    uint ly = p.y % 16u;
    vec2 cc = fract(lp.xz) - 0.5;
    float rad = length(cc) * 16.0;
    c = vec4(0.0);
    if (ly >= 9u && ly <= 13u && rad < 4.5) {
      c = (rad < 1.5) ? tdef(t,4) : mix(tdef(t,2), tdef(t,3), r);
      c.a = 1.0;
    } else if (ly < 10u && rad < 1.2) { c = tdef(t,5); c.a = 1.0; }
    else if (ly < 5u && hf(uvec3(p.x, 0u, p.z), s) > 0.75) { c = tdef(t,5) * 0.9; c.a = 1.0; }
  }
  else if (pat == 31) { // image from mod PNG
    int layer = int(h0.a * 255.0 + 0.5);
    c = texture(uImages, vec3((float(fu % 16u) + 0.5) / 16.0, 1.0 - (float(fv % 16u) + 0.5) / 16.0, float(layer)));
  }
  else c = modPattern(pat, t, p, n, lp, r, prm, s, fu, fv, fd);
  if (pat < 32 && pat != 17 && pat != 21 && pat != 24 && pat != 26 && pat != 20 && pat != 12 && pat != 23 && pat != 29 && pat != 30 && pat != 31) c.a = 1.0;
  return c;
}

float bayer4(uint x, uint y){
  const float b[16] = float[16](0.,8.,2.,10.,12.,4.,14.,6.,3.,11.,1.,9.,15.,7.,13.,5.);
  return (b[(y % 4u) * 4u + (x % 4u)] + 0.5) / 16.0;
}

// mixing weight of texture B, computed in world space so patterns flow across voxels
float mixWeight(uint mode, vec4 pr, uint seed, uvec3 p, ivec3 n, vec3 wp){
  float r = hf(p, seed * 31u + 3u);
  if (mode == 1u) { // noise
    uint S = 2u + uint(pr.x * 40.0);
    float v = vn(p, S, seed) * 0.8 + vn(p, max(1u, S / 3u), seed + 1u) * 0.2;
    float thr = 1.0 - pr.y; float soft = pr.z * 0.3 + 0.01;
    return smoothstep(thr - soft, thr + soft, v);
  }
  if (mode == 2u) { // veins
    uint S = 3u + uint(pr.x * 40.0);
    float v = abs(vn(p, S, seed) - 0.5) * 2.0;
    float w = pr.y * 0.35 + 0.02; float soft = pr.z * 0.2 + 0.01;
    return 1.0 - smoothstep(w, w + soft, v);
  }
  if (mode == 3u) { // spots
    uint S = 2u + uint(pr.x * 14.0);
    uvec3 c = p / S;
    float has = hf(c, seed + 5u);
    if (has > pr.y) return 0.0;
    vec3 ctr = vec3(hf(c, seed + 6u), hf(c, seed + 7u), hf(c, seed + 8u)) * 0.5 + 0.25;
    vec3 f = (vec3(p % S) + 0.5) / float(S);
    float d = length(f - ctr) * 2.0;
    float soft = pr.z * 0.5 + 0.05;
    return 1.0 - smoothstep(0.55 - soft, 0.55 + soft, d + (r - 0.5) * 0.3);
  }
  if (mode == 4u) { // stripes
    float ang = pr.z * 3.14159;
    float period = 2.0 + pr.x * 40.0;
    vec3 fp = vec3(p & uvec3(65535u));  // (texel coordinates carry OFS: too big for a float)
    float d = (n.y != 0) ? fp.x * cos(ang) + fp.z * sin(ang) : (fp.x + fp.z) * cos(ang) + fp.y * sin(ang);
    return fract(d / period) < pr.y ? 1.0 : 0.0;
  }
  if (mode == 5u) { // checker
    uint S = 1u + uint(pr.x * 32.0);
    return float(((p.x / S) + (p.y / S) + (p.z / S)) % 2u);
  }
  if (mode == 6u || mode == 14u) { // gradient vertical / horizontal
    float span = 1.0 + floor(pr.x * 31.0);
    float coord = mode == 6u ? wp.y : (wp.x + wp.z) * 0.7071;
    float v = fract(coord / span + pr.y);
    float soft = pr.z * 0.5 + 0.02;
    return smoothstep(0.5 - soft, 0.5 + soft, v + (r - 0.5) * 0.2);
  }
  if (mode == 7u) { // edge
    uint fu, fv, fd; faceUV(p, n, fu, fv, fd);
    uint lu = fu % 16u, lv = fv % 16u;
    float e = float(min(min(lu, 15u - lu), min(lv, 15u - lv)));
    float w = pr.x * 7.0 + 0.5 + (r - 0.5) * pr.y * 4.0;
    return e < w ? 1.0 : 0.0;
  }
  if (mode == 8u) { // top cover (grass over dirt, snow)
    if (n.y > 0) return (r < pr.y * 0.12) ? 0.0 : 1.0;
    if (n.y < 0) return 0.0;
    float dy = float(15u - (p.y % 16u));
    float depth = pr.x * 15.0 * (0.4 + pr.z);
    float edge = vn(uvec3(p.x, 0u, p.z), 2u, seed) * pr.y * 7.0;
    return dy < depth + edge - 1.0 ? 1.0 : 0.0;
  }
  if (mode == 9u) { uint fu, fv, fd; faceUV(p, n, fu, fv, fd); return bayer4(fu, fv) < pr.y ? 1.0 : 0.0; }
  if (mode == 10u) { // cracks
    vec3 fp = vec3(p & uvec3(65535u)) / (3.0 + pr.x * 14.0);
    vec3 ip = floor(fp);
    float d1 = 9.0, d2 = 9.0;
    for (int k = -1; k <= 1; k++) for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
      vec3 cell = ip + vec3(i, j, k);
      uvec3 hc = uvec3(cell + 1048576.0);
      vec3 pt = cell + vec3(hf(hc, seed), hf(hc, seed + 1u), hf(hc, seed + 2u));
      float d = length(fp - pt);
      if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
    }
    return (d2 - d1) < pr.y * 0.2 + 0.02 ? 1.0 : 0.0;
  }
  if (mode == 11u) { return hf(p / 16u, seed + 9u) < pr.y ? 1.0 : 0.0; }
  if (mode == 15u) { // grid
    uint S = 2u + uint(pr.x * 30.0);
    uint fu, fv, fd; faceUV(p, n, fu, fv, fd);
    uint o = uint(pr.z * float(S));
    uint w = 1u + uint(pr.y * 3.0);
    return (((fu + o) % S) < w || ((fv + o) % S) < w) ? 1.0 : 0.0;
  }
  return 0.0;
}

// a material's row of the material table: r texture A | B << 16, g mixing mode and params, b param and seed
uvec4 materialRow(uint matId){ return texelFetch(uMat, ivec2(int(matId & 1023u), int(matId >> 10u)), 0); }
// Evaluate a material (row m: texA/texB/mix) at world texel wt (offset-positive); pm, mn: the texel and normal in
// model space (the block's orientation undone), see modelTexel().
vec4 materialColor(uvec4 m, uvec3 pm, ivec3 mn, uvec3 wt, ivec3 wn, vec3 lp, vec3 wp, out vec3 emis){
  int ta = int(m.r & 65535u), tb = int(m.r >> 16u);
  uint mode = m.g & 255u;
  vec4 pr = vec4(float((m.g >> 8u) & 255u), float((m.g >> 16u) & 255u), float(m.g >> 24u), float(m.b & 255u)) / 255.0;
  uint seed = (m.b & 255u) * 977u + 101u;
  float w = 0.0;
  if (mode != 0u && mode != 12u && mode != 13u) w = mixWeight(mode, pr, seed, wt, wn, wp);
  // One texture per pixel. texColor is by far the largest function and GPUs inline every call: a second
  // evaluation (a second call, or a loop of two) doubles the code and makes Mali's compiler spill registers to
  // memory across the whole shader, slowing every pixel. Where a mix is soft (0 < w < 1), each texel shows the
  // pattern of A or B at random, B with probability w, mixed with the other texture's mean colour by that
  // texture's weight. Every texel then has the mean colour of the true blend; only the fine pattern in it comes
  // from one texture instead of both.
  bool soft = w > 0.0 && w < 1.0;
  bool useB = mode == 12u || (soft ? hf(wt, seed * 31u + 0x2c1b3c6du) < w : w >= 0.5);
  int t = useB ? tb : ta, o = useB ? ta : tb;
  vec4 c = texColor(t, pm, mn, lp);
  emis = tdef(mode == 12u ? ta : t, 6).rgb * (16.0 * (mode == 12u ? 1.0 : gGlow));  // glow: the texel's own colour, brighter
  if (soft) {
    float k = useB ? 1.0 - w : w;  // the other texture's weight
    c.rgb = mix(c.rgb, (tdef(o, 3).rgb + tdef(o, 4).rgb) * 0.5, k);
    emis = mix(emis, tdef(o, 6).rgb * 16.0, k);
    // the other texture's surface as its mean: flat, with its own roughness and metal
    vec4 so = tdef(o, 7);
    gRough = mix(gRough, so.r, k); gMetal = mix(gMetal, so.g, k);
    gSlope *= 1.0 - k; gHeight = mix(gHeight, 1.0, k);
  }
  // luma: the light and dark of B's pattern in A's colour (and A's roughness and metal, B's shape)
  if (mode == 12u) {
    vec3 a = (tdef(ta, 3).rgb + tdef(ta, 4).rgb) * 0.5; float l = dot(c.rgb, vec3(0.3, 0.59, 0.11)); c.rgb = mix(c.rgb, a * l * 2.0, pr.y);
    vec4 sa = tdef(ta, 7); gRough = sa.r; gMetal = sa.g;
  }
  if (mode == 13u) { vec4 tc = tdef(tb, 2); c.rgb = mix(c.rgb, c.rgb * tc.rgb * 2.0, pr.y); }
  return c;
}

// Model-space texel from the world texel w (without the offset). The orientation is a signed axis permutation
// (rc, from ROTC: per model axis 2 bits world axis + 1 bit sign), so a pixel only selects and negates.
// Rotation is about the world origin: patterns stay continuous across blocks.
uvec3 modelTexel(ivec3 w, uint rc){
  int x = w[int(rc & 3u)], y = w[int((rc >> 3u) & 3u)], z = w[int((rc >> 6u) & 3u)];
  return uvec3(ivec3((rc & 4u) != 0u ? -x : x, (rc & 32u) != 0u ? -y : y, (rc & 256u) != 0u ? -z : z) + ivec3(int(OFS)));
}
// the model-space normal of world axis ax with sign sg
ivec3 modelNormal(int ax, int sg, uint rc){
  uvec3 a = uvec3(rc, rc >> 3u, rc >> 6u);
  ivec3 s = ivec3(((a & 4u) != uvec3(0u)) ? ivec3(-sg) : ivec3(sg));
  return ivec3(equal(a & 3u, uvec3(uint(ax)))) * s;
}

vec3 decodeLight(uint idx){
  vec4 l = texelFetch(uLight, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
  return l.rgb * l.rgb * 4.0;
}
vec3 decodeDetail(uint idx){
  vec4 l = texelFetch(uDetail, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
  return l.rgb * l.rgb * 4.0;
}
vec3 lightTexel(uint idx, bool det){ return det ? decodeDetail(idx) : decodeLight(idx); }
// past full brightness every channel scales with the brightest one, so bright coloured light keeps its colour
// (a lamp behind red glass lights red, not white)
vec3 toneMap(vec3 c){
  c = max(c, vec3(0.0));
  return sqrt(c / max(1.0, max(c.r, max(c.g, c.b))));
}
)";

// What both world vertex shaders pass on per face, packed into one value: phone GPUs (Mali above all) write
// every vertex's outputs to memory, so fewer outputs is less memory traffic.
//   bits 0-5 width, 6-11 height (voxels, greedy quads), 12-14 face (axis * 2 + negative), 15 greedy,
//   16-24 orientation (ROTC code)
//   31    one-sided: a translucent face that is not a liquid's (chunk quads)
static const char* kPackVS = R"(
// a turned body's vertices and directions (uBodyQ: a quaternion; all zero is no turn)
#define bodyTurn(v) ((v) + 2.0 * cross(uBodyQ.xyz, cross(uBodyQ.xyz, (v)) + uBodyQ.w * (v)))
uint packFace(uint w, uint h, uint face, uint greedy, uint rot){
  return min(w, 63u) | (min(h, 63u) << 6u) | (face << 12u) | (greedy << 15u) | (ROTC[rot] << 16u);
}
)";

static const char* kQuadVS = R"(
layout(location=0) in highp uvec4 aQuad;
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;   // mesh origin relative to the anchor, a point near the camera (voxels, exact)
uniform vec4 uBodyQ;         // a turned body: its turn (a quaternion; all zero: none) about uPivot (mesh space)
uniform vec3 uPivot;
out vec3 vLocal; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vPack;
const int CORN[12] = int[12](0,1,2,0,2,3, 0,2,1,0,3,2);
void main(){
  uint a = aQuad.x, b = aQuad.y;
  vec3 p = vec3(float(a & 1023u), float((a >> 10u) & 1023u), float((a >> 20u) & 1023u)) / 16.0;
  float w = float(b & 1023u) / 16.0, h = float((b >> 10u) & 1023u) / 16.0;
  uint face = (b >> 20u) & 7u;
  bool flipW = face == 0u || face == 2u || face == 5u;
  int corner = CORN[gl_VertexID + (flipW ? 6 : 0)];
  float cu = (corner == 1 || corner == 2) ? 1.0 : 0.0;
  float cv = (corner >= 2) ? 1.0 : 0.0;
  vec3 U = face < 2u ? vec3(0,0,1) : vec3(1,0,0);
  vec3 V = face < 2u ? vec3(0,1,0) : (face < 4u ? vec3(0,0,1) : vec3(0,1,0));
  vec3 pos = p + U * (w * cu) + V * (h * cv);
  if (((b >> 29u) & 1u) == 1u) pos.y -= 0.125;
  vLocal = pos;
  vec3 vp = bodyTurn(pos - uPivot) + uChunkOffset;
  vCells = vec2(w * cu, h * cv);
  vMat = aQuad.z; vLight = aQuad.w;
  // face: axis = face / 2, positive when even
  vPack = packFace(uint(max(1.0, w)), uint(max(1.0, h)), face, (b >> 28u) & 1u, (b >> 23u) & 31u);
  if (((b >> 30u) & 1u) == 0u) vPack |= 1u << 31u;
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

// LOD tiles: the quads are read from a texture instead of a vertex buffer, so one draw takes exactly the quads
// that can show: those of the eighths of the tile no finer terrain covers, facing the camera, and the seam faces
// only where a different level is drawn across them. uRuns lists them: x = first quad (texel index),
// y = instances before the run, z = instances up to its end (unused entries: z = 0xffffffff).
static const char* kLodVS = R"(
uniform usampler2D uQuads;
uniform uvec4 uRuns[16];
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;   // tile origin relative to the anchor (voxels, exact)
uniform vec2 uScale;         // x: quad units to cells (2: positions in 1/8 cell); y: cells to voxels
uniform float uSeaRel;       // the height of the sea's surface relative to the anchor (voxels)
out vec3 vLocal; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vPack;
const int CORN[12] = int[12](0,1,2,0,2,3, 0,2,1,0,3,2);
void main(){
  uint inst = uint(gl_InstanceID);
  int r = 0;
  while (r < 15 && inst >= uRuns[r].z) r++;
  uint qi = uRuns[r].x + (inst - uRuns[r].y);
  uvec4 q = texelFetch(uQuads, ivec2(int(qi & 1023u), int(qi >> 10u)), 0);
  uint a = q.x, b = q.y;
  vec3 p = vec3(float(a & 1023u), float((a >> 10u) & 1023u), float((a >> 20u) & 1023u)) / 16.0;
  float w = float(b & 1023u) / 16.0, h = float((b >> 10u) & 1023u) / 16.0;
  uint face = (b >> 20u) & 7u;
  bool flipW = face == 0u || face == 2u || face == 5u;
  int corner = CORN[gl_VertexID + (flipW ? 6 : 0)];
  float cu = (corner == 1 || corner == 2) ? 1.0 : 0.0;
  float cv = (corner >= 2) ? 1.0 : 0.0;
  vec3 U = face < 2u ? vec3(0,0,1) : vec3(1,0,0);
  vec3 V = face < 2u ? vec3(0,1,0) : (face < 4u ? vec3(0,0,1) : vec3(0,1,0));
  vec3 pos = (p + U * (w * cu) + V * (h * cv)) * uScale.x;
  vec3 vp = pos * uScale.y + uChunkOffset;
  vCells = vec2(w * cu, h * cv) * uScale.x;
  if (((b >> 29u) & 1u) == 1u) {
    // the sea's surface: at exactly the same height in every level (and as in chunks), whatever the size of the
    // voxels, so no step opens where two levels meet
    vp.y = uSeaRel;
    pos.y = (uSeaRel - uChunkOffset.y) / uScale.y;
  } else if (((b >> 31u) & 1u) == 1u && vp.y > uSeaRel) {
    // a side of the sea's top cell: the water stands only up to the sea's surface, not to the top of the cell
    float drop = (vp.y - uSeaRel) / uScale.y;
    vp.y = uSeaRel;
    pos.y -= drop;
    vCells.y = max(0.0, vCells.y - drop);
  }
  vLocal = pos;
  vMat = q.z; vLight = q.w;
  vPack = packFace(uint(max(1.0, w * uScale.x)), uint(max(1.0, h * uScale.x)), face, (b >> 28u) & 1u, 0u);
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

static const char* kTriVS = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNorm;
layout(location=2) in highp uint aRot;
layout(location=3) in highp uint aMat;
layout(location=4) in highp uint aLight;
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;
uniform vec4 uBodyQ;
uniform vec3 uPivot;
out vec3 vLocal; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vPack;
void main(){
  vec3 pos = aPos / 64.0;  // (TRI_UNIT)
  vLocal = pos; vec3 vp = bodyTurn(pos - uPivot) + uChunkOffset; vCells = vec2(0.0);
  vMat = aMat; vLight = aLight;
  // the axis the normal is closest to
  vec3 an = abs(aNorm);
  uint face;
  if (an.y >= an.x && an.y >= an.z) face = aNorm.y > 0.0 ? 2u : 3u;
  else if (an.x >= an.z) face = aNorm.x > 0.0 ? 0u : 1u;
  else face = aNorm.z > 0.0 ? 4u : 5u;
  vPack = packFace(1u, 1u, face, 0u, aRot);
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

static const char* kWorldFS = R"(
in vec3 vLocal; in vec2 vCells;
flat in uint vMat; flat in uint vLight; flat in uint vPack;
uniform ivec3 uChunkTexel;   // chunk origin in texels (offset-positive)
uniform vec3 uChunkOffset;   // mesh origin relative to the anchor (voxels)
uniform vec3 uCamRel;        // the camera relative to the anchor (uViewProj moves by it)
uniform uint uLightBase;
uniform uint uLightSub;      // >1: N x N light texels per voxel face, read from uDetailBase
uniform uint uDetailBase;
uniform uint uGreedy;        // faces below this index are block faces, then model faces: (N+1)^2 light corners each
uniform float uExposure;     // auto exposure
uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;
uniform int uPass;           // 0 opaque, 1 cutout, 2 translucent
uniform float uFlatLight;    // >0: ignore light atlas (icons)
uniform vec3 uFlatDir;
uniform vec3 uCamWorld;      // camera world position (for mixing world coords)
uniform vec2 uScale;         // y: local units to voxels (LOD tiles: the coarse voxel size)
uniform int uLodLight;       // LOD tiles: light texels hold sun and sky visibility, lit with the sky below
uniform vec3 uSunDir; uniform vec3 uSunCol; uniform vec3 uAmb;
uniform vec3 uCamFwd; uniform float uZMin;  // translucent: nothing nearer than uZMin along the view (depth split)
uniform vec4 uClip;          // coarse LOD tiles: nothing inside x = radius^2 (xz) and y..z (height) around the camera
uniform float uGhost;        // > 0: a see-through preview of a block about to be placed (this much opacity)
uniform vec4 uBodyQ;         // a turned body (see the vertex shader)
uniform vec3 uPivot;
#define bodyTurn(v) ((v) + 2.0 * cross(uBodyQ.xyz, cross(uBodyQ.xyz, (v)) + uBodyQ.w * (v)))
// lights that move (glowing things carried or falling, explosions): xyz relative to the camera, w their reach; their
// light falls off as the path tracer's lamps do, without shadows
uniform int uDynN;
uniform vec4 uDynPos[8];
uniform vec3 uDynCol[8];
out vec4 oColor;
void main(){
  // unpack the face (see packFace)
  uint vW = vPack & 63u, vH = (vPack >> 6u) & 63u, face = (vPack >> 12u) & 7u, vGreedy = (vPack >> 15u) & 1u, rc = (vPack >> 16u) & 511u;
  int ax = int(face >> 1u), sg = (face & 1u) == 0u ? 1 : -1;
  ivec3 vN = ivec3(ax == 0 ? sg : 0, ax == 1 ? sg : 0, ax == 2 ? sg : 0);
  vec3 vView = bodyTurn(vLocal * uScale.y - uPivot) + uChunkOffset - uCamRel;
#ifndef WORLD_OPAQUE
  if (uPass == 2 && dot(vView, uCamFwd) < uZMin) discard;  // drawn by the near half of the depth split
  // the back of a translucent face (ice, glass) seen through the block: its light is that of the other side (the
  // underside of ice over water is dark), so only liquids show both sides (the surface seen from under water)
  if (uPass == 2 && (vPack >> 31u) != 0u && dot(vView, bodyTurn(vec3(vN))) > 0.0) discard;
  if (uClip.x > 0.0 && dot(vView.xz, vView.xz) < uClip.x && vView.y > uClip.y && vView.y < uClip.z) discard;  // the chunks are there
#endif
  vec3 nf = vec3(vN);
  vec3 q = vLocal * 16.0 - nf * 0.5;  // texels
  ivec3 lt = ivec3(floor(q));
  ivec3 mn = modelNormal(ax, sg, rc);
  uvec4 mrow = materialRow(vMat & 16777215u);
#if RELIEF >= 2
  // Parallax, one step: a texel down in a joint shows what lies further along the view, as far as its depth below
  // the face (at most 1.5 texels; less with distance, none past 40 voxels). Only textures with an exact height
  // shape (bricks, tiles, boards, panels) shift, so texels never swim; icons and turned bodies do not.
  float ph = 1.0;
  // (the texture whose shape a material's texels shift with: its own when it is not a mix, or only tinted)
  uint pmode = mrow.g & 255u;
  float d2 = dot(vView, vView);
  if (uFlatLight <= 0.0 && dot(uBodyQ, uBodyQ) == 0.0 && d2 < 1600.0 && (pmode == 0u || pmode == 13u)) {
    int pt = int(mrow.r & 65535u);
    vec4 sf = tdef(pt, 7);
    int rk = int(sf.a * 255.0 + 0.5);
    if (rk != 0) {
      float fade = min(1.0, (1600.0 - d2) * (1.0 / 896.0));  // full to 22 voxels away, none past 40
      ph = proxyHeight(rk, modelTexel(lt + uChunkTexel - ivec3(int(OFS)), rc), mn, tdef(pt, 1));
      vec3 v = vView * inversesqrt(max(d2, 1e-6));
      float vn = -dot(v, nf);
      vec3 off = (v + nf * vn) * ((1.0 - ph) * sf.b * 4.0 * fade / max(vn, 0.3));
      off *= min(1.0, 1.5 * inversesqrt(max(dot(off, off), 1e-6)));
      lt = ivec3(floor(q + off));
    }
  }
#endif
  uvec3 wt = uvec3(lt + uChunkTexel);
  vec3 wp = vec3(wt - uvec3(OFS)) / 16.0;
  vec3 emis;
  vec4 c = materialColor(mrow, modelTexel(lt + uChunkTexel - ivec3(int(OFS)), rc), mn, wt, vN, vLocal, wp, emis);
#if RELIEF >= 2
  gHeight = min(gHeight, ph);  // a joint's far side, seen through the shift: down in the joint
#endif
#ifndef WORLD_OPAQUE
  if (uPass == 1 && c.a < 0.5) discard;
#endif
  if (uPass == 0) c.a = 1.0;
  vec3 L;
  if (uFlatLight > 0.0) {
    L = vec3(0.55 + 0.45 * max(0.0, dot(normalize(nf), normalize(uFlatDir)))) * uFlatLight;
  } else {
    uint idx = vLight;
    vec2 fr = vec2(0.5);
    if (vGreedy == 1u) {
      uint cu = min(uint(floor(vCells.x)), vW - 1u), cv = min(uint(floor(vCells.y)), vH - 1u);
      idx += cv * vW + cu;
      fr = clamp(vCells - vec2(float(cu), float(cv)), 0.0, 1.0);  // where in the voxel face
    }
    uint N = uLightSub, base = N > 1u ? uDetailBase : uLightBase;
    if (uLodLight != 0) {
      uint i = idx + uLightBase;
      vec2 sv = texelFetch(uLight, ivec2(int(i & 1023u), int(i >> 10u)), 0).rg;
      L = uSunCol * (max(0.0, dot(nf, uSunDir)) * sv.x) + uAmb * (0.08 + 0.92 * sv.y);
    } else {
      if (idx >= uGreedy) {
        // model face: where in its cell on the voxel face grid across its main axis (x faces z,y; y faces x,z;
        // z faces x,y), as its light corners lie
        vec2 p = (vN.x != 0 ? vLocal.zy : (vN.y != 0 ? vLocal.xz : vLocal.xy)) * 16.0;
        ivec2 t = vN.x != 0 ? lt.zy : (vN.y != 0 ? lt.xz : lt.xy);
        fr = clamp((p - vec2(t - (t & 15))) / 16.0, 0.0, 1.0);
      }
      // blend the four light corners around this point (smooth across faces; see lighting.h)
      vec2 g = fr * float(N);
      uvec2 g0 = min(uvec2(g), uvec2(N - 1u));
      vec2 w = g - vec2(g0);
      uint M = N + 1u, c = base + idx * M * M + g0.y * M + g0.x;
      bool det = N > 1u;
      L = mix(mix(lightTexel(c, det), lightTexel(c + 1u, det), w.x), mix(lightTexel(c + M, det), lightTexel(c + M + 1u, det), w.x), w.y);
    }
  }
  if (uDynN > 0 && uFlatLight <= 0.0) {
    vec3 n = bodyTurn(nf);
    for (int i = 0; i < 8; i++) {
      if (i >= uDynN) break;
      vec3 v = uDynPos[i].xyz - vView;
      float d2 = dot(v, v), r2 = uDynPos[i].w * uDynPos[i].w;
      if (d2 >= r2) continue;
      float cs = dot(n, v) * inversesqrt(max(d2, 1e-4));
      if (cs <= 0.0) continue;
      float fall = 1.0 - d2 / r2;
      L += uDynCol[i] * (cs * 9.0 / (1.0 + d2) * fall * fall);
    }
  }
#if TEX_DEBUG > 0
  vec3 dv = TEX_DEBUG == 1 ? c.rgb : TEX_DEBUG == 2 ? vec3(gRough) : TEX_DEBUG == 3 ? vec3(gMetal) : TEX_DEBUG == 4 ? vec3(gHeight)
          : normalize(vec3(-gSlope * gDepth, 1.0)) * 0.5 + 0.5;
  oColor = vec4(dv, uGhost > 0.0 ? c.a * uGhost : c.a);
  return;
#endif
  vec3 lin = c.rgb * c.rgb;
#if RELIEF >= 1
  // Relief shading: the texel's slope turns it toward or away from a light from above and to one side, and the
  // bottom of a crevice gets less light (deeper relief: darker). Flat texels get exactly the face's light. The light
  // it shades by is fixed, not the sun's: the light atlas has no direction yet.
  {
    const vec3 SKY = vec3(0.3487, 0.7970, 0.4981);
    // the light along the face's u and v (faceUV's model axes; model axis k is world axis (rc >> 3k) & 3, negated
    // when bit 3k + 2 is set) and along its normal
    uint ku = mn.x != 0 ? 6u : 0u, kv = mn.y != 0 ? 6u : 3u;
    float su = SKY[int((rc >> ku) & 3u)], sv = SKY[int((rc >> kv) & 3u)];
    if (((rc >> ku) & 4u) != 0u) su = -su;
    if (((rc >> kv) & 4u) != 0u) sv = -sv;
    float sn = dot(nf, SKY);
    vec2 tl = gSlope * gDepth;  // the normal is (-tl, 1) in the face's frame
    float ndl = (sn - tl.x * su - tl.y * sv) * inversesqrt(1.0 + dot(tl, tl));
    float rs = (1.0 + 0.7 * (ndl - sn)) * (1.0 - (1.0 - gHeight) * min(0.6, gDepth * 0.18));
    L *= clamp(rs, 0.25, 1.6);
  }
#endif
  vec3 col = lin * L + lin * emis;
  col = toneMap(col * uExposure);
  float dist = length(vView);
  float fog = clamp((dist - uFogStart) / max(1.0, uFogEnd - uFogStart), 0.0, 1.0);
  col = mix(col, uFogColor, fog * fog);
  oColor = vec4(col, uGhost > 0.0 ? c.a * uGhost : c.a);
}
)";

std::string worldQuadVS() { return rotTable() + kPackVS + kQuadVS; }
std::string lodVS() { return rotTable() + kPackVS + kLodVS; }
std::string worldTriVS() { return rotTable() + kPackVS + kTriVS; }
static std::string g_modGlsl;
void setModPatterns(const Registry& reg) {
  // custom patterns from mods: each body sees t, p, n, lp, r, prm, s, fu, fv, fd and assigns c
  std::string f = "vec4 modPattern(int pat, int t, uvec3 p, ivec3 n, vec3 lp, float r, vec4 prm, uint s, uint fu, uint fv, uint fd){\n  vec4 c = vec4(1.0, 0.0, 1.0, 1.0);\n";
  for (size_t i = 0; i < reg.customPatterns.size(); i++)
    f += "  if (pat == " + std::to_string(32 + i) + ") {\n" + reg.customPatterns[i].glsl + "\n  }\n";
  f += "  return c;\n}\n";
  g_modGlsl = f;
}
static std::string common() {
  std::string c = kCommon;
  size_t at = c.find("@MODPATTERNS@");
  std::string mp = g_modGlsl.empty() ? std::string("vec4 modPattern(int pat, int t, uvec3 p, ivec3 n, vec3 lp, float r, vec4 prm, uint s, uint fu, uint fv, uint fd){ return vec4(1.0,0.0,1.0,1.0); }\n") : g_modGlsl;
  c.replace(at, 13, mp);
  return c;
}
std::string worldFS(bool opaque, int relief, int debug) {
  std::string d = opaque ? "#define WORLD_OPAQUE 1\n" : "";
  if (relief > 0) d += "#define RELIEF " + std::to_string(relief) + "\n";
  if (debug > 0) d += "#define TEX_DEBUG " + std::to_string(debug) + "\n";
  return d + common() + kWorldFS;
}
std::string worldCommon() { return common(); }

// Average colour of every texture as the world draws it: one pixel per texel, texture uTex0 + y / 64, four
// faces side by side (top, +x side, +z side, bottom), each 64 x 64 texels taken every third texel over 12 x 12
// blocks, so every position inside a block is seen equally often and noise patterns are seen at many places.
static const char* kMeasureFS = R"(
uniform int uTex0;
out vec4 oColor;
void main(){
  ivec2 px = ivec2(gl_FragCoord.xy);
  int face = px.x / 64, t = uTex0 + px.y / 64;
  uint u = uint(px.x % 64) * 3u, v = uint(px.y % 64) * 3u;
  ivec3 n = face == 0 ? ivec3(0, 1, 0) : face == 1 ? ivec3(1, 0, 0) : face == 2 ? ivec3(0, 0, 1) : ivec3(0, -1, 0);
  uvec3 b = uvec3(OFS) + uvec3(65536u, 8192u, 65536u);
  uvec3 p = face == 0 ? b + uvec3(u, 15u, v) : face == 1 ? b + uvec3(15u, v, u) : face == 2 ? b + uvec3(u, v, 15u) : b + uvec3(u, 0u, v);
  vec3 lp = (vec3(p - uvec3(OFS)) + 0.5 + vec3(n) * 0.5) / 16.0;
  oColor = texColor(t, p, n, lp);
}
)";
std::string measureFS() { return common() + kMeasureFS; }
