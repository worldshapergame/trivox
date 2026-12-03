// World shaders. Textures are procedural functions of the integer 3D texel coordinate in world
// space (16 texels per voxel), so no texture ever repeats or tiles. Each texture definition is a
// pattern + 4 colours + 4 params stored in a small GPU table; mixing blends two of them.
#include "gfx/shaders.h"
#include "world/registry.h"
#include "core/util.h"
#include <string>

static std::string rotTable() {
  // inverse (= transpose) rotation matrices as int rows for the 24 orientations
  std::string s = "const int ROTI[216] = int[216](";
  for (int r = 0; r < 24; r++) {
    const Orientation& o = orientation(r);
    for (int row = 0; row < 3; row++)
      for (int col = 0; col < 3; col++) {
        s += std::to_string(o.m[col][row]);  // transpose
        if (!(r == 23 && row == 2 && col == 2)) s += ",";
      }
  }
  s += ");\n";
  return s;
}

static const char* kCommon = R"(
uniform highp sampler2D uTexDef;  // 8 x N RGBA8 texture definitions (highp: ids are rebuilt from bytes)
uniform highp usampler2D uMat; // 1024 x M material table
uniform highp sampler2D uLight;   // face light atlas (1024 wide)
uniform mediump sampler2DArray uImages;
uniform float uTime;

uint hsh(uint x){ x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
uint hsh3(uvec3 p, uint s){ return hsh(p.x * 0x8da6b343u ^ hsh(p.y * 0xd8163841u ^ hsh(p.z * 0xcb1ab31fu ^ s))); }
float hf(uvec3 p, uint s){ return float(hsh3(p, s) >> 8) * (1.0/16777216.0); }
// smooth value noise on the integer texel lattice with cell size S (texels). p is offset-positive.
float vn(uvec3 p, uint S, uint s){
  uvec3 c = p / S; vec3 f = (vec3(p % S) + 0.5) / float(S);
  f = f * f * (3.0 - 2.0 * f);
  float a = hf(c, s), b = hf(c + uvec3(1u,0u,0u), s), cc = hf(c + uvec3(0u,1u,0u), s), d = hf(c + uvec3(1u,1u,0u), s);
  float e = hf(c + uvec3(0u,0u,1u), s), g = hf(c + uvec3(1u,0u,1u), s), h = hf(c + uvec3(0u,1u,1u), s), k = hf(c + uvec3(1u,1u,1u), s);
  return mix(mix(mix(a,b,f.x), mix(cc,d,f.x), f.y), mix(mix(e,g,f.x), mix(h,k,f.x), f.y), f.z);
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

@MODPATTERNS@
// Evaluate texture t at model-space texel p (offset positive), axis normal n.
vec4 texColor(int t, uvec3 p, ivec3 n, vec3 lp){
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
    vec2 fp = vec2(float(fu), float(fv)) / 5.0;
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
    vec3 fp = vec3(p);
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
    vec3 fp = vec3(p) / (3.0 + pr.x * 14.0);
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

// Evaluate a material (texA/texB/mix) at world texel wt (offset-positive) with orientation rot.
vec4 materialColor(uint matId, uint rot, uvec3 wt, ivec3 wn, vec3 lp, vec3 wp, out vec3 emis){
  uvec4 m = texelFetch(uMat, ivec2(int(matId & 1023u), int(matId >> 10u)), 0);
  int ta = int(m.r & 65535u), tb = int(m.r >> 16u);
  uint mode = m.g & 255u;
  vec4 pr = vec4(float((m.g >> 8u) & 255u), float((m.g >> 16u) & 255u), float(m.g >> 24u), float(m.b & 255u)) / 255.0;
  uint seed = (m.b & 255u) * 977u + 101u;
  // model-space coordinates (rotation about the world origin keeps patterns continuous)
  int ri = int(rot) * 9;
  ivec3 iw = ivec3(wt - uvec3(OFS));
  ivec3 im = ivec3(ROTI[ri]*iw.x + ROTI[ri+1]*iw.y + ROTI[ri+2]*iw.z,
                   ROTI[ri+3]*iw.x + ROTI[ri+4]*iw.y + ROTI[ri+5]*iw.z,
                   ROTI[ri+6]*iw.x + ROTI[ri+7]*iw.y + ROTI[ri+8]*iw.z);
  ivec3 mn = ivec3(ROTI[ri]*wn.x + ROTI[ri+1]*wn.y + ROTI[ri+2]*wn.z,
                   ROTI[ri+3]*wn.x + ROTI[ri+4]*wn.y + ROTI[ri+5]*wn.z,
                   ROTI[ri+6]*wn.x + ROTI[ri+7]*wn.y + ROTI[ri+8]*wn.z);
  uvec3 pm = uvec3(im + ivec3(int(OFS)));
  float w = 0.0;
  if (mode != 0u && mode != 12u && mode != 13u) w = mixWeight(mode, pr, seed, wt, wn, wp);
  vec4 c;
  if (w <= 0.001) { c = texColor(ta, pm, mn, lp); emis = tdef(ta, 6).rgb * 8.0; }
  else if (w >= 0.999) { c = texColor(tb, pm, mn, lp); emis = tdef(tb, 6).rgb * 8.0; }
  else { c = mix(texColor(ta, pm, mn, lp), texColor(tb, pm, mn, lp), w); emis = mix(tdef(ta,6).rgb, tdef(tb,6).rgb, w) * 8.0; }
  if (mode == 12u) { vec4 b = texColor(tb, pm, mn, lp); float l = dot(b.rgb, vec3(0.3, 0.59, 0.11)); c.rgb *= mix(1.0, l * 2.0, pr.y); emis = tdef(ta,6).rgb * 8.0; }
  if (mode == 13u) { vec4 b = tdef(tb, 2); c.rgb = mix(c.rgb, c.rgb * b.rgb * 2.0, pr.y); emis = tdef(ta,6).rgb * 8.0; }
  return c;
}

vec3 decodeLight(uint idx){
  vec4 l = texelFetch(uLight, ivec2(int(idx & 1023u), int(idx >> 10u)), 0);
  return l.rgb * l.rgb * 4.0;
}
vec3 toneMap(vec3 c){
  c = c / (1.0 + 0.25 * max(vec3(0.0), c - 1.0));
  return sqrt(clamp(c, 0.0, 1.0));
}
)";

static const char* kQuadVS = R"(
layout(location=0) in highp uvec4 aQuad;
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;   // chunk origin relative to camera (voxels)
out vec3 vLocal; out vec3 vView; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vW; flat out uint vH; flat out uint vRot; flat out ivec3 vN; flat out uint vGreedy;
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
  vec3 vp = pos + uChunkOffset;
  vView = vp;
  vCells = vec2(w * cu, h * cv);
  vMat = aQuad.z; vLight = aQuad.w; vW = uint(max(1.0, w)); vH = uint(max(1.0, h));
  vRot = (b >> 23u) & 31u; vGreedy = (b >> 28u) & 1u;
  ivec3 n = ivec3(0); int ax = int(face) / 2; n[ax] = (face % 2u == 0u) ? 1 : -1; vN = n;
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
out vec3 vLocal; out vec3 vView; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vW; flat out uint vH; flat out uint vRot; flat out ivec3 vN; flat out uint vGreedy;
void main(){
  vec3 pos = aPos / 16.0;
  vLocal = pos; vec3 vp = pos + uChunkOffset; vView = vp; vCells = vec2(0.0);
  vMat = aMat; vLight = aLight; vW = 1u; vH = 1u; vRot = aRot; vGreedy = 0u;
  vec3 an = abs(aNorm);
  ivec3 n = ivec3(0);
  if (an.y >= an.x && an.y >= an.z) n.y = aNorm.y > 0.0 ? 1 : -1;
  else if (an.x >= an.z) n.x = aNorm.x > 0.0 ? 1 : -1;
  else n.z = aNorm.z > 0.0 ? 1 : -1;
  vN = n;
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

static const char* kWorldFS = R"(
in vec3 vLocal; in vec3 vView; in vec2 vCells;
flat in uint vMat; flat in uint vLight; flat in uint vW; flat in uint vH; flat in uint vRot; flat in ivec3 vN; flat in uint vGreedy;
uniform ivec3 uChunkTexel;   // chunk origin in texels (offset-positive)
uniform uint uLightBase;
uniform uint uLightSub;      // >1: N x N light texels per voxel face, read from uDetailBase
uniform uint uDetailBase;
uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;
uniform int uPass;           // 0 opaque, 1 cutout, 2 translucent
uniform float uFlatLight;    // >0: ignore light atlas (icons)
uniform vec3 uFlatDir;
uniform vec3 uCamWorld;      // camera world position (for mixing world coords)
out vec4 oColor;
void main(){
  vec3 nf = vec3(vN);
  ivec3 lt = ivec3(floor(vLocal * 16.0 - nf * 0.5));
  uvec3 wt = uvec3(lt + uChunkTexel);
  vec3 wp = vec3(wt - uvec3(OFS)) / 16.0;
  vec3 emis;
  vec4 c = materialColor(vMat & 16777215u, vRot, wt, vN, vLocal, wp, emis);
  if (uPass == 1 && c.a < 0.5) discard;
  if (uPass == 0) c.a = 1.0;
  vec3 L;
  if (uFlatLight > 0.0) {
    L = vec3(0.55 + 0.45 * max(0.0, dot(normalize(nf), normalize(uFlatDir)))) * uFlatLight;
  } else {
    uint idx = vLight;
    if (vGreedy == 1u) {
      uint cu = min(uint(floor(vCells.x)), vW - 1u), cv = min(uint(floor(vCells.y)), vH - 1u);
      idx += cv * vW + cu;
    }
    if (uLightSub > 1u) {
      // which of the N x N light texels of this voxel face: from the texture texel across the face
      // (axes: x faces use z,y; y faces x,z; z faces x,y)
      ivec2 t = vN.x != 0 ? lt.zy : (vN.y != 0 ? lt.xz : lt.xy);
      uvec2 sc = (uvec2(t & 15) * uLightSub) >> 4u;
      L = decodeLight(uDetailBase + idx * uLightSub * uLightSub + sc.y * uLightSub + sc.x);
    } else {
      L = decodeLight(idx + uLightBase);
    }
  }
  vec3 lin = c.rgb * c.rgb;
  vec3 col = lin * L + lin * emis;
  col = toneMap(col);
  float dist = length(vView);
  float fog = clamp((dist - uFogStart) / max(1.0, uFogEnd - uFogStart), 0.0, 1.0);
  col = mix(col, uFogColor, fog * fog);
  oColor = vec4(col, c.a);
}
)";

std::string worldQuadVS() { return kQuadVS; }
std::string worldTriVS() { return kTriVS; }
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
  return rotTable() + c;
}
std::string worldFS() { return common() + kWorldFS; }
std::string worldCommon() { return common(); }
