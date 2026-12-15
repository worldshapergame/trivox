// World shaders. Textures are procedural functions of the integer 3D texel coordinate in world
// space (16 texels per voxel), so no texture ever repeats or tiles. Each texture definition is a
// pattern + 4 colours + 4 params stored in a small GPU table; mixing blends two of them.
#include "gfx/shaders.h"
#include "world/registry.h"
#include "core/util.h"
#include <cstdio>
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
uniform highp sampler2D uTexDef;  // 9 x N RGBA8 texture definitions (highp: ids are rebuilt from bytes); a coloured
                                  // texture is a copy of its texture in its colours, under an id of its own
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
// hashes. The lattice wraps every 64 cells (64 * S texels); each seed shifts it. In floats: an integer division
// costs phones about a hundred instructions. (The low 20 bits of p, exact in a float: where they wrap, every 65536
// voxels, the noise has a seam.)
float vn(uvec3 p, uint S, uint s){
  vec3 q = (vec3(p & uvec3(1048575u)) + 0.5) * (1.0 / float(S));
  vec3 c = floor(q), f = q - c;
  f = f * f * (3.0 - 2.0 * f);
  uint o = s * 0x9e3779b9u;
  c += vec3(uvec3(o >> 26u, o >> 20u, o >> 14u) & 63u);
  c -= floor(c * (1.0 / 64.0)) * 64.0;  // (small coordinates: phones' samplers are not exact far from 0)
  return texture(uNoise, (c + f + 0.5) * (1.0 / 64.0)).r;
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
#ifndef REFLECT
#define REFLECT 0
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
// Optics (RELIEF >= 1): how the surface reflects. A pattern may scale gFilm (1 at the start: the texture's own
// thickness) to vary a thin film's thickness from texel to texel, and set gIor for a texel of another material (0 at
// the start: the texture's own); materialColor fills in the texture's values.
float gIor;     // index of refraction of the surface (a dielectric's reflectance at normal incidence comes from it)
float gFilm;    // a thin transparent film on the surface (an oxide, nacre): thickness in nm, 0 none
float gFilmIor; // the film's index of refraction
// The world shader shades by them (RELIEF >= 1): its tangent normal is normalize(vec3(-gSlope * gDepth, 1)), and
// crevices (low gHeight) are darker. A pattern that sets none of them is flat, as patterns were before.

// Connected textures (ConnectKind in world/registry.h; meshChunk works them out): how this face joins the faces beside it
// of the same block, 0 for not at all. Bits 9-10 the kind (1 trunk, 2 frame, 3 shore) and by kind bits 0-8: trunk:
// the face lies in a square of logs, (bits 6-8) + 1 voxels a side; frame: which cells beside it in the face's plane are
// the same block (bit 0 -u, 1 +u, 2 -v, 3 +v, 4..7 the corners -u-v, +u-v, -u+v, +u+v); shore: the same for land beside
// a liquid's surface (and on land's top, water beside it). Bit 11: a top cover runs all the way down this side (a
// grassy slope). Only the world's block faces
// have them: elsewhere (icons in menus, far terrain, models) they stay 0 and each block is on its own.
uint gConn = 0u;
uvec2 gConnUV = uvec2(0u);   // the texel's place in its voxel along the face's u and v (world axes, as gConn's)
vec2 gConnPos = vec2(0.0);   // trunk: the texel's middle in the square (voxels from its corner along u and v)
uvec3 gConnCell = uvec3(0u); // trunk: the square's corner voxel (the same all across it)
uint connKind(){ return (gConn >> 9u) & 3u; }
// The texel's nearer sides of its voxel (a frame or a shore is never as wide as half a voxel): along u and v, the bits
// of gConn for them (x along u, y along v, z the corner between them) and how far in from them the texel lies
uvec3 connNear(out uvec2 e){
  bvec2 lo = lessThan(gConnUV, uvec2(8u));
  e = uvec2(lo.x ? gConnUV.x : 15u - gConnUV.x, lo.y ? gConnUV.y : 15u - gConnUV.y);
  return gConn & uvec3(lo.x ? 1u : 2u, lo.y ? 4u : 8u, 16u << ((lo.x ? 0u : 1u) + (lo.y ? 0u : 2u)));
}
// frame: is the texel in a frame w texels wide around the outside of the blocks that join? (none on a side that joins
// the same block, but in a corner where both sides do and the cell between them does not)
bool connFrame(uint w){
  uvec2 e; uvec3 j = connNear(e);
  bool nu = e.x < w, nv = e.y < w;
  return (nu && j.x == 0u) || (nv && j.y == 0u) || (nu && nv && j.z == 0u);
}
// frame: the texel's place in its voxel for a joint grid 16 texels wide (jointH, jointHS), moved to the middle on the
// sides that join, so that no joint shows between the blocks
uvec2 connL(){
  uvec2 e; uvec3 j = connNear(e);
  return uvec2(j.x != 0u ? 8u : gConnUV.x, j.y != 0u ? 8u : gConnUV.y);
}
// shore: how far the texel's middle is from the land beside it (texels; 99 when none is beside its nearer sides)
float connShore(){
  uvec2 e; uvec3 j = connNear(e);
  vec2 d = vec2(e) + 0.5;
  float r = 99.0;
  if (j.x != 0u) r = d.x;
  if (j.y != 0u) r = min(r, d.y);
  if (j.z != 0u) r = min(r, length(d));
  return r;
}

// Cell size of the tile grid parallax shape (PAR_GRID): 4, 8 or 16 texels by params.x (sizes are powers of two: a
// remainder is then a mask, where dividing costs phones dearly)
uint gridSize(float x){ return 4u << uint(x * 2.99); }

// ---- for patterns (mods' too)
// a texel's place as floats: the low 16 bits (texel coordinates carry OFS, too big for a float), so a pattern
// using it repeats every 4096 voxels
vec3 texelF(uvec3 p){ return vec3(p & uvec3(65535u)); }
// a random value 0..1 per integer cell: a lookup in the noise lattice (repeats every 64 cells), cheaper on phones
// than a hash (whose integer multiplies are slow there)
float cellRand(uvec3 c, uint s){
  uint o = s * 0x9e3779b9u;
  return texelFetch(uNoise, ivec3((c + uvec3(o >> 26u, o >> 20u, o >> 14u)) & 63u), 0).r;
}
// the texture's shade ramp: c0 shadow, c1 base, c2 light (v 0..1; 0.5 is c1). c3 is a second material.
vec4 tone3(int t, float v){
  v = clamp(v, 0.0, 1.0) * 2.0;
  return v < 1.0 ? mix(tdef(t, 2), tdef(t, 3), v) : mix(tdef(t, 3), tdef(t, 4), v - 1.0);
}
// height and slope across a cell of a joint grid along one axis (see jointH): l the texel's place, S the cell size
vec2 jointHS(uint l, uint S){
  uint e = min(l, S - l);
  float sl = e == 1u ? 0.5 : (e == 2u && S > 4u ? 0.175 : 0.0);  // (the central difference of jointH)
  return vec2(e == 0u ? 0.0 : (e == 1u ? 0.65 : 1.0), l + l > S ? -sl : sl);
}
// a texel of a cell with joints along u (a) and v (b): the lower of the two is its height, and its slope
void setCell(vec2 a, vec2 b){ gHeight = min(a.x, b.x); gSlope = vec2(a.x <= b.x ? a.y : 0.0, b.x <= a.x ? b.y : 0.0); }
// a small random tilt per texel (the grain of a rough surface) from a hash's low bits, up to +-k
vec2 grain2(uint h, float k){ return (vec2(float(h & 15u), float((h >> 4u) & 15u)) * (1.0 / 15.0) - 0.5) * (2.0 * k); }
// leaves (see leafCell): a leaf's direction across the face from its random byte (45 or 22 degrees, up or down)
vec2 leafDir(uint b){ vec2 d = (b & 4u) != 0u ? vec2(0.7071, 0.7071) : vec2(0.9285, 0.3714); return (b & 16u) != 0u ? vec2(d.x, -d.y) : d; }
// an oval leaf in a 4-texel cell of a face (u, v the texel, d a layer, ir 1 / its half length and half width): x, y the
// texel's place along and across it (-1..1 inside), z the leaf's random byte, w how far out (below 1 inside)
vec4 leafCell(uint u, uint v, uint d, uint s, vec2 ir){
  uint b = uint(cellRand(uvec3(u >> 2u, v >> 2u, d), s) * 255.0 + 0.5);
  vec2 q = vec2(uvec2(u, v) & 3u) - 1.5 - (vec2(uvec2(b, b >> 2u) & 3u) - 1.5) * 0.3;
  vec2 dir = leafDir(b);
  vec2 a = vec2(dot(q, dir), q.x * dir.y - q.y * dir.x) * ir;
  return vec4(a, float(b), dot(a, a));
}
// Worley cells across a face, for stones and the like: cells of 1 / k texels, each with a point at random in its middle
// part, and of those the nearest two among the 2 x 2 cells nearest the texel (where the nearest point almost always
// is). xy: from the nearest point to the texel (in cells); z: how far in from the edge with the next cell (d2 - d1);
// w: the nearest cell's random value.
vec4 cells4(uint u, uint v, uint d, float k, uint s){
  vec2 fp = (vec2(float(u & 65535u), float(v & 65535u)) + 0.5) * k;
  vec2 ip = floor(fp);
  ip += vec2(fp.x - ip.x < 0.5 ? -1.0 : 0.0, fp.y - ip.y < 0.5 ? -1.0 : 0.0);
  float d1 = 9.0, d2 = 9.0, w1 = 0.0; vec2 q1 = vec2(0.0);
  for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
    uvec2 cu = uvec2(ip + vec2(float(i), float(j)));
    float b = cellRand(uvec3(cu, d + (cu.x >> 6u) * 5u + (cu.y >> 6u) * 11u), s);  // (cellRand repeats every 64)
    uint bb = uint(b * 255.0 + 0.5);
    vec2 q = fp - vec2(cu) - 0.2 - vec2(float(bb & 15u), float(bb >> 4u)) * (0.6 / 15.0);
    float dd = dot(q, q);
    if (dd < d1) { d2 = d1; d1 = dd; q1 = q; w1 = b; } else if (dd < d2) d2 = dd;
  }
  return vec4(q1, sqrt(d2) - sqrt(d1), w1);
}
// smooth relief from value noise of cell size S: height 0..1 and its rise along the face's u and v per texel
vec3 noiseRelief(uvec3 p, ivec3 n, uint S, uint s){
  uvec3 du = n.x != 0 ? uvec3(0u, 0u, 1u) : uvec3(1u, 0u, 0u), dv = n.y != 0 ? uvec3(0u, 0u, 1u) : uvec3(0u, 1u, 0u);
  float h = vn(p, S, s);
  return vec3(h, vn(p + du, S, s) - h, vn(p + dv, S, s) - h);
}

@MODPATTERNS@
// Evaluate texture t at model-space texel p (offset positive), axis normal n.
vec4 texColor(int t, uvec3 p, ivec3 n, vec3 lp){
  gGlow = 1.0; gFilm = 1.0; gIor = 0.0;
  vec4 sf = tdef(t, 7);
  gRough = sf.r; gMetal = sf.g; gDepth = sf.b * 4.0; gHeight = 1.0; gSlope = vec2(0.0);
  vec4 h0 = tdef(t, 0); vec4 prm = tdef(t, 1);
  int pat = int(h0.r * 255.0 + 0.5);
  // the pattern's seed: its texture's id (a coloured copy's row says how far its own is from it, so it draws the same
  // pattern in its colours; from bytes already fetched, nothing more is kept through the patterns)
  uint s = (uint(t) - (uint(h0.g * 255.0 + 0.5) | uint(h0.b * 255.0 + 0.5) << 8u)) * 7919u + 13u;
  uint rh = hsh3(p, s);  // this texel's random bits: r is the top 24, grain2 takes the low 8
  float r = float(rh >> 8) * (1.0 / 16777216.0);
  uint fu, fv, fd; faceUV(p, n, fu, fv, fd);
  vec4 c;
  if (pat == 0) {
    // solid: a flat colour (c0 to c1, prm.x how uneven), like paint: the faint orange peel of a sprayed coat
    c = mix(tdef(t, 2), tdef(t, 3), r * prm.x);
    gSlope = grain2(rh, 0.08);
  }
  else if (pat <= 4 || pat == 18 || pat == 27) {
    // Rock and its kin share one core: lumps and hollows from noise (the relief), tone from broad and fine noise and
    // the grain of single texels. Then each its own: noise (plain; prm.x its scale, prm.y its contrast, prm.z above
    // 0.5 pitted like concrete), stone (fractures of c3), speckle (crystals of c2 and c3 in a c0..c1 ground), strata
    // (layers along model Y, grooved between), ore (lodes of c2..c3 in c0..c1 rock; prm.y how metallic, prm.z the
    // lode's index of refraction (1 + 2 prm.z; 0: the rock's), prm.w its roughness (0: 0.4)) and marble (polished,
    // veined with c3; a thin film on it, nacre's, thicker and thinner in broad waves).
    float q = float((rh >> 8u) & 255u) * (1.0 / 255.0);  // a second random value per texel
    vec3 nr = pat == 27 ? vec3(0.5, 0.0, 0.0) : noiseRelief(p, n, pat == 1 ? 3u + uint(prm.x * 6.0) : 5u, s);
    float mac = vn(p, 13u, s + 7u);
    float h = clamp(nr.x * 1.5 - 0.25 + (r - 0.5) * 0.15, 0.0, 1.0);
    vec2 sl = nr.yz * 2.5 + grain2(rh, 0.12);
    float v = mac * 0.5 + nr.x * 0.38 + r * 0.12;
    if (pat == 1) {
      v = 0.5 + (v - 0.5) * (0.6 + prm.y * 1.6);
      if (prm.z > 0.55 && q > 1.0 - (prm.z - 0.5) * 0.12) { h = 0.1; v -= 0.3; }  // a pore
      c = tone3(t, v);
    } else if (pat == 2) {
      c = tone3(t, v);
      if (abs(vn(p, 11u, s + 2u) - 0.5) < 0.02 * (0.5 + prm.x)) { c = mix(c, tdef(t, 5), 0.75); h *= 0.2; sl *= 0.3; }
    } else if (pat == 3) {
      c = mix(tdef(t, 2), tdef(t, 3), v);
      if (q > 1.0 - prm.x * 0.35) {
        c = q > 1.0 - prm.x * 0.12 ? tdef(t, 5) : tdef(t, 4);
        h = max(h, 0.8); gRough *= 0.6;
      }
    } else if (pat == 4) {
      float y = float(p.y & 1048575u) + vn(p, 12u, s) * 6.0;
      float bh = 3.0 + floor(prm.x * 10.0);
      float bi = floor(y / bh), by = y - bi * bh;  // which layer, and where in it
      float bc = cellRand(uvec3(uint(bi), 7u, 3u), s);
      c = tone3(t, bc * 0.75 + (v - 0.5) * (0.3 + prm.y * 0.5) + 0.1);
      h = mix(h, 0.4 + bc * 0.6, 0.6);  // harder layers stand out
      if (by < 1.0) { h *= 0.3; c *= 0.85; }
      else if (n.y == 0 && by < 2.0) sl.y += 0.4;
      else if (n.y == 0 && by > bh - 1.0) sl.y -= 0.4;
    } else if (pat == 18) {
      c = mix(tdef(t, 2), tdef(t, 3), v);
      float o = vn(p, 2u, s + 11u) + q * 0.12, th = 0.76 - prm.x * 0.2;
      gGlow = 0.0;
      if (o > th) {
        c = mix(tdef(t, 4), tdef(t, 5), r);
        h = min(1.0, 0.75 + (o - th) * 3.0); sl = grain2(rh, 0.45);
        gMetal = prm.y; gRough = prm.w > 0.0 ? prm.w : 0.4; gGlow = 1.0;
        if (prm.z > 0.0) gIor = 1.0 + prm.z * 2.0;
      } else if (o > th - 0.05) c *= 0.8;  // its dark rim
    } else {
      float d = abs(vn(p, 13u, s) - vn(p, 5u, s + 1u) * 0.5 - 0.25), w = 0.035 + prm.x * 0.05;
      float vein = 1.0 - smoothstep(w * 0.4, w, d);
      float faint = 1.0 - smoothstep(0.0, w * 0.5, abs(vn(p, 7u, s + 2u) - 0.5));
      c = mix(tone3(t, 0.5 + (mac - 0.5) * 0.6 + (r - 0.5) * 0.1), tdef(t, 5), max(vein * 0.85, faint * 0.25));
      h = 1.0 - vein * 0.25; sl = grain2(rh, 0.04);
      gFilm *= 0.55 + mac * 0.9;
    }
    gHeight = h; gSlope = sl;
  }
  else if (pat == 5) {
    // soil: crumbly clods, drier and lighter on top, darker down between them; pebbles (c3, prm.x how many); wet
    // (prm.y above 0.5): the low places dark and glistening
    vec3 nr = noiseRelief(p, n, 3u, s);
    float h = clamp(nr.x * 1.7 - 0.35 + r * 0.3, 0.0, 1.0);
    gHeight = h;
    gSlope = nr.yz * 2.5 + grain2(rh, 0.2);
    float wet = max(0.0, prm.y - 0.5) * 2.0 * (1.0 - h);
    c = tone3(t, h * 0.55 + vn(p, 11u, s + 2u) * 0.35 + r * 0.12 - 0.04 - wet * 0.3);
    gRough = mix(gRough, 0.25, wet);
    if (cellRand(p >> 1u, s + 9u) > 1.0 - prm.x * 0.05) {  // a pebble, 2 texels across
      c = tdef(t, 5) * (0.85 + r * 0.3);
      gHeight = 1.0; gRough = 0.6;
      gSlope = vec2(fu & 1u, fv & 1u) * 0.8 - 0.4;
    }
  }
  else if (pat == 6) {
    // grass: a mat of blades in clumps and patches, their tips lighter, the ground between dark; dry tips (c3)
    float clump = vn(p, 3u, s + 1u);
    float h = clamp(clump * 0.85 + r * 0.4 - 0.12, 0.0, 1.0);
    gHeight = h;
    gSlope = grain2(rh, 0.35);
    c = tone3(t, h * 0.6 + vn(p, 9u, s) * 0.4 - 0.05 + (r - 0.5) * prm.y * 0.2);
    if (r > 0.975 && h > 0.6) c = mix(c, tdef(t, 5), 0.75);
  }
  else if (pat == 7) {
    // sand: fine grains, dark specks of other minerals (c3); on top, wind ripples (a gentle side to the wind, a steep
    // one away from it) about 11 texels apart, wavering
    float w = vn(p, 6u, s);
    float h = w;
    gSlope = grain2(rh, 0.2);
    if (n.y > 0) {
      float d = (float(fu & 65535u) * 0.9 + float(fv & 65535u) * 0.35) * 0.09 + w * 0.8;
      float ft = fract(d);
      bool up = ft < 0.7;
      h = up ? ft / 0.7 : (1.0 - ft) / 0.3;
      gSlope += vec2(0.9, 0.35) * ((up ? 1.0 / 0.7 : -1.0 / 0.3) * 0.09 * 2.5);
    }
    gHeight = 0.35 + 0.65 * h;
    c = tone3(t, h * 0.3 + w * 0.42 + r * 0.24);
    if (r > 0.985) c = tdef(t, 5);
    if (connKind() == 3u) {
      // beside water (connected, gConn): wet, darker and glossy, in a band a few texels wide, wavering
      float wet = clamp(1.0 - (connShore() - 1.0 - w * 3.0) * 0.4, 0.0, 1.0);
      c.rgb *= 1.0 - wet * 0.38; gRough = mix(gRough, 0.3, wet); gSlope *= 1.0 - wet * 0.6;
    }
  }
  else if (pat == 8 || pat == 14) {
    // stones in cells (cells4): gravel (8) heaped pebbles about 3 texels across, deep and dark between, a few pale
    // ones (c3); cobble (14) rounded stones about 5 across set in mortar (c3), and with prm.x above 0.7 mossy: moss
    // (c0) filling the joints and creeping over the stones. Each stone its own tone, lighter on its crown.
    bool gr = pat == 8;
    float k = gr ? 0.3333 : 0.2;
    vec4 w = cells4(fu, fv, fd >> 4u, k, s);
    float dome = clamp(1.0 - dot(w.xy, w.xy) * 1.6, 0.0, 1.0);
    bool joint = w.z < (gr ? 0.08 : 0.12);
    gHeight = joint ? 0.0 : (w.z < 0.22 ? 0.55 : 0.7 + 0.3 * dome);
    gSlope = joint ? vec2(0.0) : -w.xy * (3.2 * k) + grain2(rh, 0.1);
    c = tone3(t, joint ? 0.0 : w.w * 0.6 + dome * 0.3 - 0.05 + (r - 0.5) * 0.15);
    if (gr) {
      if (joint) c *= 0.75;
      else if (w.w > 0.85) c = mix(c, tdef(t, 5), 0.7);
    } else if (prm.x > 0.7) {
      float m = vn(p, 6u, s + 3u);
      if (joint || m > 0.66 + dome * 0.15) {
        c = mix(tdef(t, 2) * 0.85, tdef(t, 2) * 1.15, m * 0.7 + r * 0.3);
        gHeight = max(gHeight, 0.5 + r * 0.3); gSlope = grain2(rh, 0.4); gRough = 0.95;
      }
    } else if (joint) c = mix(tdef(t, 5), tdef(t, 5) * 0.85, r);
  }
  else if (pat == 9) {
    // planks: boards along model X, 4 texels wide (in rows up the sides, side by side on top), in lengths of 32 with
    // their butt joints staggered; each board its own tone, a wavy grain along it (darker latewood lines), now and
    // then a knot; on the x faces the boards' ends, darker end grain. prm.x above 0.7: thatch instead, courses of
    // straw 4 texels tall, each one's thick lower edge standing out over the one below.
    uint row = n.y != 0 ? p.z : p.y;  // across the boards
    uvec2 bid = uvec2(p.y >> 2u, p.z >> 2u);
    uint ax = p.x + ((bid.x * 11u + bid.y * 19u) & 31u);  // butt joints staggered from board to board
    bool th = prm.x > 0.7;
    float bt = cellRand(th ? uvec3(p.x, row >> 2u, n.y != 0 ? p.y >> 4u : p.z >> 4u) : uvec3(bid, ax >> 5u), s + 1u);
    float v;
    if (th) {
      uint lr = row & 3u;
      float h = 1.0 - float(lr) * 0.2;
      gHeight = lr == 3u ? 0.35 : h;
      gSlope = vec2(0.0, n.y != 0 || lr == 3u ? 0.0 : -0.35) + grain2(rh, 0.15);
      v = bt * 0.75 + h * 0.3 - 0.15 + (r - 0.5) * 0.15;
      if (lr == 0u && r > 0.5) v += 0.25;  // the cut ends of the straw
    } else {
      float g = vn(uvec3(p.x >> 3u, p.y, p.z), 2u, s + 3u);  // grain, drawn out along X
      v = 0.5 + (bt - 0.5) * 0.55 + (g - 0.5) * 0.35 + (r - 0.5) * 0.08;
      if (fract(g * 6.0 + bt * 3.0) < 0.22) v -= 0.16;
      if (n.x != 0) {  // the ends
        setCell(jointHS(fu & 3u, 4u), jointHS(fv & 3u, 4u));
        v = v * 0.75 - 0.08 - (((fu ^ fv) & 1u) == 0u ? 0.04 : 0.0);
      } else {
        setCell(jointHS(ax & 31u, 32u), jointHS(row & 3u, 4u));
        vec2 kd = vec2((float(ax & 31u) - 15.5) * 0.45, float(row & 3u) - 1.5);
        if (fract(bt * 17.0) > 0.85 && dot(kd, kd) < 1.6) { v = 0.05 + dot(kd, kd) * 0.12; gSlope = kd * 0.3; }
      }
      gSlope += grain2(rh, 0.08);
    }
    c = tone3(t, v);
    if (gHeight < 0.4) c = mix(c, tdef(t, 5), th ? 0.5 : 0.8);  // the gaps
  }
  else if (pat == 10 || pat == 11) {
    // wood seen across the grain: growth rings around the voxel's vertical axis (circles on top and bottom, stripes
    // on the sides), each light earlywood turning to dark latewood, the heart darker, a radial drying crack (c3).
    // Bark (10) shows that only where cut (top and bottom), in a rim of bark; on the sides, prm.x picks the bark:
    // 0.5 (or 0) ridges and furrows along model Y, broken into plates; 0.25 cactus (ribs, spines); 0.8 palm (rings
    // of leaf scars); 1 birch (smooth, with dark lenticels across and dark patches).
    // Log ends in a square of 2 x 2 up to 8 x 8 (connected, gConn) are the cut of one trunk that thick: its rings
    // around the square's middle, a darker heartwood, one crack, bark only around the outside.
    int kind = (pat == 11 || n.y != 0) ? 0 : (prm.x > 0.9 ? 1 : (prm.x > 0.7 ? 2 : (prm.x > 0.15 && prm.x < 0.35 ? 3 : 4)));
    bool sq = kind == 0 && connKind() == 1u;
    uvec3 q = kind == 4 ? uvec3(p.x, p.y >> 2u, p.z) : p;  // furrows: drawn out along model Y
    float f = vn(q, kind == 4 ? 3u : 5u, s);
    float k = cellRand(kind == 0 ? (sq ? gConnCell : p >> 4u) : uvec3(p.x >> 2u, p.y, p.z >> 2u), s + 4u);
    float v;
    if (kind == 0) {
      // from the middle of the voxel (texel middles in model space: around the log's own axis), or of the square
      float N = sq ? float((gConn >> 6u) & 7u) + 1.0 : 1.0, R = N * 8.0 - 1.5;
      vec2 cc = sq ? gConnPos - N * 0.5 : (vec2(uvec2(p.x, p.z) & 15u) + 0.5) * (1.0 / 16.0) - 0.5;
      float rr = length(cc) * 16.0;
      float ring = fract(rr * 0.3 + f * 0.45);
      float late = clamp((ring - 0.6) * 4.0, 0.0, 1.0);
      v = 0.8 - ring * 0.3 - late * 0.3 - max(0.0, 3.0 - rr) * 0.07 + (r - 0.5) * 0.08;
      if (sq) v -= 0.12 * (1.0 - smoothstep(R * 0.45, R * 0.6, rr));  // heartwood
      gHeight = 0.85 + 0.15 * late;
      vec2 cd = vec2(k > 0.5 ? 0.7071 : -0.7071, fract(k * 2.0) > 0.5 ? 0.7071 : -0.7071);  // the crack: one of 4 ways
      if (n.y != 0 && abs(cc.x * cd.y - cc.y * cd.x) * 16.0 < 0.55 && dot(cc, cd) * 16.0 > 1.0 && rr < R) {
        gHeight = 0.0; v = -1.0;
      }
      if (pat == 10 && rr > R) { v = -1.0 + r * 0.6; gHeight = 0.6 + r * 0.4; gSlope = grain2(rh, 0.4); }  // bark
    } else if (kind == 1) {
      v = 0.35 + f * 0.35 + r * 0.2;
      gSlope = grain2(rh, 0.1);
      if (k > 0.93) { v = -1.0; gHeight = 0.5; }  // a lenticel
      else if (f > 0.74) { v = -0.25; gHeight = 0.8; }
    } else if (kind <= 3) {
      // grooved: palm's rings of leaf scars across, cactus' ribs along
      vec2 g = jointHS((kind == 2 ? p.y : fu) & 3u, 4u);
      gHeight = g.x; gSlope = (kind == 2 ? vec2(0.0, g.y) : vec2(g.y, 0.0)) + grain2(rh, 0.15);
      v = g.x == 0.0 ? -0.5 : g.x * 0.5 + f * 0.3 + r * 0.12;
    } else {
      uvec3 du = n.x != 0 ? uvec3(0u, 0u, 1u) : uvec3(1u, 0u, 0u);
      float h = clamp(f * 2.0 - 0.45, 0.0, 1.0);
      if (((p.y + uint(f * 9.0)) & 7u) == 0u && h > 0.4) h = 0.3;  // the cracks between plates
      gHeight = h;
      gSlope = vec2((vn(q + du, 3u, s) - f) * 4.0, 0.0) + grain2(rh, 0.2);
      v = h < 0.35 ? -0.7 + h : h * 0.6 + k * 0.25 + r * 0.15;
    }
    // below 0: toward c3 (the dark of cracks, furrows and bark)
    c = tone3(t, v < 0.0 ? 0.2 + r * 0.2 : v);
    if (v < 0.0) c = mix(c, tdef(t, 5), min(-v, 1.0));
    if (kind == 3 && (fu & 3u) == 2u && ((fv + (fu & 4u)) & 7u) == 1u) c = mix(tdef(t, 4), vec4(0.72, 0.7, 0.6, 1.0), 0.3);  // a spine
  }
  else if (pat == 12) {
    // leaves: two layers of small oval leaves across a face, each turned and tilted its own way (so lit its own way)
    // and curved, the inner layer in shade, holes where neither covers; prm.x the density (bigger leaves, fewer
    // holes). A few young leaves of c3.
    uint d = fd >> 3u;  // (the two opposite faces of a voxel differ)
    vec2 ir = 1.0 / vec2(1.6 + prm.x * 0.5, 0.8 + prm.x * 0.5);
    vec4 lf = leafCell(fu, fv, d, s, ir);
    bool inner = lf.w >= 1.0;
    if (inner) lf = leafCell(fu + 2u, fv + 2u, d + 1u, s, ir);
    uint b = uint(lf.z);
    bool gap = lf.w >= 1.0;
    // curved across, tilted along
    vec2 dir = leafDir(b);
    gSlope = gap ? vec2(0.0) : -lf.y * 0.6 * vec2(dir.y, -dir.x) + (float(b >> 5u) * (1.2 / 7.0) - 0.6) * dir;
    gHeight = gap ? 0.0 : (inner ? 0.45 : 0.85) + 0.15 * (1.0 - lf.w);
    c = tone3(t, gap ? r * 0.15 : (inner ? 0.2 : 0.5) + float(b >> 5u) * (0.35 / 7.0) - lf.w * 0.15 + (r - 0.5) * 0.1);
    if (!inner && b >= 224u) c = mix(c, tdef(t, 5), 0.6);
    c.a = gap && r > 0.15 + prm.x * 0.8 ? 0.0 : 1.0;
  }
  else if (pat == 13) {
    uint lv = fv & 3u, uu = fu + (fv & 4u);
    float wear = vn(uvec3(p.x, p.y >> 2u, p.z), 3u, s + 5u);  // weathering, streaked down the wall
    if (prm.x > 0.7) {
      // roof tiles: clay barrels 8 texels wide (half a tile along each row), rows of 4 overlapping downward: each row's
      // lip stands over the top of the row below, which lies in its shadow
      float x = (float(uu & 7u) + 0.5) * 0.3926991;  // across the barrel, 0..pi
      float hu = 0.2 + 0.8 * sin(x), hv = 1.0 - float(lv) * 0.17;
      gHeight = hu * hv;
      gSlope = vec2(0.3 * cos(x) * hv, -0.17 * hu);
      float tt = cellRand(uvec3(uu >> 3u, fv >> 2u, fd >> 4u), s);
      c = tone3(t, 0.05 + hu * 0.5 + tt * 0.3 + (wear - 0.5) * 0.4 + r * 0.1 - float(lv) * 0.06);
      if (lv == 3u) c = mix(c, tdef(t, 5), 0.5);  // grime under the lip
    } else {
      // bricks: a running bond, rows of 4 texels (3 of brick, 1 of mortar), bricks 8 long, every other row half a
      // brick along. Each brick its own firing (some darker, some lighter, a few burnt dark, a few dusty with lime from
      // the mortar), its ends a little darker, weathered, now and then a corner chipped off.
      uint lu = uu & 7u;
      setCell(jointHS(lu, 8u), jointHS(lv, 4u));
      gSlope += grain2(rh, 0.12);
      if (gHeight == 0.0) {
        c = mix(tdef(t, 5), tdef(t, 5) * 0.8, r * 0.7 + (1.0 - wear) * 0.3);  // mortar, set back
        gRough = 0.95; gSlope = vec2(0.0);
      } else {
        float bt = cellRand(uvec3(uu >> 3u, fv >> 2u, fd >> 4u), s);
        float ends = float(min(lu, 8u - lu)) * 0.25;  // 0.25 at the ends .. 1 in the middle
        float fire = fract(bt * 7.31);  // a second random per brick
        c = tone3(t, 0.12 + bt * 0.55 + ends * 0.12 + (wear - 0.5) * 0.45 + r * 0.16);
        c = mix(c, tdef(t, 5), max(0.0, fire - 0.7) * 0.8) * (1.0 - max(0.0, 0.15 - fire) * 2.0);
        // a chipped corner: each corner of a brick one time in four, down to the mortar's colour
        uint bb = uint(bt * 255.0 + 0.5);
        if ((lu == 1u || lu == 7u) && (lv == 1u || lv == 3u) && ((bb >> (((lu >> 2u) + (lv & 2u)) * 2u)) & 3u) == 0u) {
          c = mix(tdef(t, 5), c, 0.45); gHeight = 0.25;
        }
      }
    }
  }
  else if (pat == 15) {
    // tiles: a square grid (gridSize(prm.x) texels) set in grout (c3). Each tile its own shade (prm.y how much), the
    // glaze pooled a little lighter toward one corner; prm.z clouds it like stone (polished stone).
    uint sh = 2u + uint(prm.x * 2.99), m = (1u << sh) - 1u;
    uint lu = fu & m, lv = fv & m;
    setCell(jointHS(lu, m + 1u), jointHS(lv, m + 1u));
    if (gHeight == 0.0) {
      c = mix(tdef(t, 5), tdef(t, 5) * 0.85, r);
      gRough = 0.95;
    } else {
      float tt = cellRand(uvec3(fu >> sh, fv >> sh, fd >> 4u), s);
      float pool = float(lu + lv) / float(2u * m) - 0.5;
      float cloud = prm.z > 0.55 ? (vn(p, 5u, s + 3u) * 0.7 + vn(p, 13u, s + 4u) * 0.3 - 0.5) * (prm.z - 0.5) * 2.4 : 0.0;
      c = tone3(t, 0.5 + (tt - 0.5) * prm.y * 1.2 + pool * 0.16 + cloud + (r - 0.5) * 0.08);
    }
  }
  else if (pat == 16) {
    // metal: a panel a voxel wide, bevelled down into a seam (c3) at the voxel's edges, brushed (c0 to c1) along the
    // face's v (up the sides), with a domed rivet (c2) near each corner and a tarnish in patches, rougher where it
    // gathers: an oxide (c3, not a metal) over it. The colours of the metal are its reflectance (F0, as measured for
    // real metals); a thin film on it (an oxide grown by heat or anodizing) is thicker where the tarnish is.
    uint lu = fu & 15u, lv = fv & 15u;
    setCell(jointHS(lu, 16u), jointHS(lv, 16u));
    float tn = vn(p, 11u, s + 5u);
    c = mix(tdef(t, 2), tdef(t, 3), vn(uvec3(fu, fv >> 3u, fd), 2u, s) * 0.6 + r * 0.12 + (tn - 0.5) * 0.4);
    float tarn = max(0.0, 0.4 - tn) * 1.2;
    c = mix(c, tdef(t, 5), tarn);
    gMetal *= 1.0 - tarn; gFilm *= 1.45 - tn * 0.9;
    gRough = clamp(gRough + (tn - 0.5) * 0.3, 0.0, 1.0);
    uint au = lu < 8u ? lu : 15u - lu, av = lv < 8u ? lv : 15u - lv;  // (from the nearer edge)
    if (au - 2u < 2u && av - 2u < 2u) {  // a rivet, 2 x 2 texels
      c = tdef(t, 4); gSlope = vec2((lu & 1u) == 0u ? 0.5 : -0.5, (lv & 1u) == 0u ? 0.5 : -0.5); gRough = 0.3;
    }
    if (gHeight == 0.0) { c = mix(c, tdef(t, 5), 0.6); gMetal *= 0.4; }  // grime in the seam
  }
  else if (pat == 17) {
    // glass: a pane (c0; prm.x its opacity where it is of average thickness) set a little below a thin frame (c1) at
    // the voxel's edges. Glass is never even. Each pane is its own melt (a little thicker or thinner, more or less
    // tinted); within it the thickness swells and thins in broad waves and in faint streaks (cords) drawn along it
    // as it was pulled, and where it is thicker it is deeper in colour and less clear (light goes through more of
    // it: Beer's law); its surface waves with it (its reflections waver). A weathered haze lies on it in patches.
    // Panes side by side (connected, gConn) are one window, framed only around the outside.
    uint lu = fu & 15u, lv = fv & 15u;
    if (connKind() == 2u ? connFrame(1u) : (lu == 0u || lv == 0u || lu == 15u || lv == 15u)) { c = tdef(t, 3); gRough = 0.5; }
    else {
      float f = vn(p, 8u, s), cord = vn(uvec3(p.x, p.y >> 3u, p.z), 2u, s + 5u), pane = cellRand(p >> 4u, s);
      float th = clamp(0.15 + f * 0.7 + (cord - 0.5) * 0.45 + (pane - 0.5) * 0.5, 0.0, 1.0);  // thickness, 0..1
      vec4 g = tdef(t, 2);
      c = vec4(pow(g.rgb, vec3(0.75 + th * 0.6)), prm.x * (0.55 + th * 0.9));
      gHeight = 0.85; gSlope = (f - 0.5) * vec2(0.3, -0.2) + (cord - 0.5) * vec2(0.25, 0.0);
      float haze = smoothstep(0.72, 0.95, vn(p, 5u, s + 9u));
      c = mix(c, vec4(0.72, 0.72, 0.7, min(1.0, c.a + 0.2)), haze * 0.3);
      gRough += haze * 0.2;
      gFilm *= 0.75 + f * 0.5;  // (a coat on it as uneven as the glass)
    }
  }
  else if (pat == 19) {
    // lamp: a frosted diffuser (c0 to c1) behind a cross of bars (c3), in a bevelled, painted metal frame (c2) two
    // texels wide. The light behind it is brightest in the middle and falls off toward the frame, the frosting
    // spreads it unevenly (its own grain glows brighter and dimmer), the bars shade it, and the frame gives none.
    // Lamps side by side (connected, gConn) are one panel, framed around the outside, lit by tubes along it: bright
    // bands a voxel apart.
    uint lu = fu & 15u, lv = fv & 15u;
    bool jn = connKind() == 2u;
    uvec2 l = jn ? connL() : uvec2(lu, lv);
    setCell(jointHS(l.x, 16u), jointHS(l.y, 16u));
    if (jn ? connFrame(2u) : (lu < 2u || lv < 2u || lu > 13u || lv > 13u)) { c = tdef(t, 4); gRough = 0.4; gGlow = 0.0; }
    else {
      vec2 cc = vec2(float(lu), float(lv)) - 7.5;
      float g = vn(p, 3u, s) * 0.5 + 0.5, fr = vn(p, 2u, s + 4u);
      float hot = jn ? 1.0 - abs(cc.y) * (1.0 / 7.5) : max(0.0, 1.0 - dot(cc, cc) * (1.0 / 60.0));
      c = mix(tdef(t, 2), tdef(t, 3), clamp(g * (0.8 + 0.2 * r) + 0.2 - (jn ? 0.14 : dot(cc, cc) * 0.006), 0.0, 1.0));
      gGlow = 0.3 + hot * hot * 1.6 + (fr - 0.5) * 0.3;  // (about six times brighter in the middle than at the rim)
      gHeight = 0.8; gRough = 0.3;
      if (lu == 8u || lv == 8u) { c = mix(c, tdef(t, 5), 0.35); gHeight = 1.0; gGlow *= 0.35; }
    }
  }
  else if (pat == 20) {
    // crystal: facets (cells4, about 6 texels across), each flat and tilted its own way and its own shade (c0 to c2),
    // the edges between them bright (c3); see-through (alpha 0.85) where the texture is translucent. A thin film on
    // it (bismuth's oxide) is its own thickness on each facet.
    vec4 w = cells4(fu, fv, fd >> 4u, 0.1667, s);
    uint b = uint(w.w * 255.0 + 0.5);
    gSlope = (vec2(float(b & 15u), float(b >> 4u)) * (1.0 / 15.0) - 0.5) * 1.2;
    c = tone3(t, w.w * 0.8 + 0.1 + (r - 0.5) * 0.1);
    // glowing crystal: each facet its own brightness, and light caught inside them escapes most at their edges
    // (light guided by total internal reflection, as in a glowing block of acrylic); see-through ones vary in
    // clarity with it
    gGlow = 0.45 + w.w * 0.9 + (r - 0.5) * 0.2;
    float cl = 0.85 + (w.w - 0.5) * 0.2;
    if (w.z < 0.08) { c = mix(c, tdef(t, 5), 0.7); gSlope = vec2(0.0); gGlow = 1.7; cl = 0.95; }
    gFilm *= 0.35 + w.w * 1.3;
    c.a = cl;
  }
  else if (pat == 21) {
    // water: two swells drifting different ways, whose slopes catch the light; foam (c2) where both crest. prm.x is
    // its opacity. (It moves a texel at a time, as the world's texels are.)
    uint tt = uint(uTime * 6.0);
    uvec3 a = p + uvec3(tt, 0u, tt / 2u), b = p + uvec3(0u, tt / 3u, tt);
    uvec3 du = n.x != 0 ? uvec3(0u, 0u, 1u) : uvec3(1u, 0u, 0u), dv = n.y != 0 ? uvec3(0u, 0u, 1u) : uvec3(0u, 1u, 0u);
    float w1 = vn(a, 6u, s), w2 = vn(b, 4u, s + 1u);
    gSlope = vec2(vn(a + du, 6u, s) - w1, vn(b + dv, 4u, s + 1u) - w2) * 3.0;
    c = mix(tdef(t, 2), tdef(t, 3), w1 * 0.6 + w2 * 0.4);
    if (w1 * w2 > 0.55) { c = mix(c, tdef(t, 4), 0.3); gRough = 0.5; }
    c.a = prm.x;
    if (connKind() == 3u) {
      // at the shore (connected, gConn): foam (c3) lapping at the land, a bubbly band 1 to 4 texels wide that comes
      // and goes
      float d = connShore(), band = 0.4 + w1 * 2.6 + w2 * 1.6;  // (the swells wash it in and out)
      if (d < band && r > d / band * 0.6) {
        c = mix(c, tdef(t, 5), d < band - 1.2 ? 0.9 : 0.55);
        c.a = max(c.a, 0.92); gRough = 0.7; gSlope *= 0.3;
      }
    }
  }
  else if (pat == 22) {
    // lava: molten rock (c1..c3, glowing) under plates of cooling crust (c0..c1, raised, barely glowing) that drift
    // slowly and break apart
    uint tt = uint(uTime * 2.0);
    float v = vn(p + uvec3(tt, 0u, tt), 5u, s) * 0.7 + vn(p, 2u, s + 3u) * 0.3;
    // along the shore (connected, gConn) it has cooled: crust, darkening to black rock where it meets the land
    float cool = connKind() == 3u ? max(0.0, 1.0 - connShore() * 0.2) : 0.0;
    v -= cool * 0.7;
    if (v < 0.4) {
      c = mix(tdef(t, 2), tdef(t, 3), v * 1.25 + r * 0.2);
      gSlope = grain2(rh, 0.35); gGlow = 0.15; gRough = 0.9;
      c.rgb *= 1.0 - cool * 0.75; gGlow *= 1.0 - cool;
    } else {
      c = ramp(t, 0.33 + (v - 0.4) * 1.3);
      gHeight = 0.3;
      gGlow = 0.55 + (v - 0.4) * 1.9;  // hotter (brighter) the further from the crust
    }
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
  else if (pat == 25) {
    // fabric: knitted wool, columns of V-shaped stitches 4 texels wide and tall, each leg a strand of yarn leaning in
    // (so the two halves of a V catch the light differently), dark between the strands; the dye a little uneven
    uint lu = fu & 3u, lv = fv & 3u;
    bool right = lu >= 2u;
    bool yarn = lu == (right ? (lv >= 2u ? 3u : 2u) : (lv >= 2u ? 0u : 1u)) || (lv == 0u && (lu == 1u || lu == 2u));
    gHeight = yarn ? 1.0 : 0.45;
    gSlope = (yarn ? vec2(right ? 0.45 : -0.45, 0.25) : vec2(0.0)) + grain2(rh, 0.1);
    c = mix(tdef(t, 4), tdef(t, 3), (yarn ? 0.8 : 0.0) + vn(p, 6u, s) * 0.2 + r * 0.08 - 0.05);
  }
  else if (pat == 26) {
    // ice: clear depths clouding paler, fracture planes inside (c2), trapped bubbles; smooth. prm.x its opacity
    c = mix(tdef(t, 2), tdef(t, 3), vn(p, 8u, s) * 0.7 + vn(p, 3u, s + 2u) * 0.2 + r * 0.1);
    if (abs(vn(p, 10u, s + 4u) - 0.5) < 0.02) { c = mix(c, tdef(t, 4), 0.85); gHeight = 0.6; }
    else if (((rh >> 8u) & 255u) > 251u) c = mix(c, vec4(1.0), 0.45);
    gSlope = grain2(rh, 0.06);
    c.a = prm.x;
  }
  else if (pat == 28) {
    // moss: soft cushions, lighter and yellower (c3) where they rise into the light
    vec3 nr = noiseRelief(p, n, 4u, s);
    float h = clamp(nr.x * 1.6 - 0.3 + r * 0.25, 0.0, 1.0);
    gHeight = h;
    gSlope = nr.yz * 3.0 + grain2(rh, 0.3);
    c = tone3(t, h * 0.45 + vn(p, 12u, s + 1u) * 0.35 + r * 0.15);
    if (r > 0.88 && h > 0.55) c = mix(c, tdef(t, 5), 0.5);
  }
  else if (pat == 29) {
    // plant: blades of grass (or reed, or twigs), leaning together with the wind and bending more toward the tip, in
    // the shade of the tuft at the base and lighter up to the tip; a few in seed (c3)
    uint ly = p.y & 15u;
    int off = int((cellRand(p >> 4u, s + 3u) - 0.5) * 1.2 * float(ly * ly) * (1.0 / 16.0));
    uvec3 lq = p & 15u;
    int oz = (lq.x >= 8u) == (lq.z >= 8u) ? off : -off;  // along whichever of the two crossed planes this is
    uint bh = hsh3(uvec3(uint(int(p.x) - off), 0u, uint(int(p.z) - oz)), s);
    float tip = (float(ly) + 0.5) / (float(bh & 255u) * (12.0 / 255.0) + 3.5);
    c = tone3(t, tip * 0.8 + float((bh >> 16u) & 255u) * (0.3 / 255.0) - 0.15 + (r - 0.5) * 0.1);
    if (tip > 0.75 && (bh >> 24u) > 210u) c = mix(c, tdef(t, 5), 0.75);
    c.a = (((bh >> 8u) & 255u) < 180u && tip < 1.0) ? 1.0 : 0.0;
    gHeight = 0.3 + 0.7 * min(tip, 1.0);
    gSlope = vec2(float((bh >> 24u) & 15u) * (1.0 / 15.0) - 0.5, 0.0);
  }
  else if (pat == 30) {
    // flower, seen from the side: a head of petals (c0 their shaded undersides, c1 their tops, paler at the rims) with
    // creases between, its centre (c2) rising from the middle; a stem and a leaf (c3), darker toward the ground
    uint ly = p.y & 15u;
    float y = float(ly) + 0.5, rad = length(fract(lp.xz) - 0.5) * 16.0;
    float hb = cellRand(p >> 4u, s + 1u);
    float sx = (fract(lp.x) - 0.5) * 22.6 * (hb > 0.5 ? 1.0 : -1.0);  // across the plane (texels), signed
    float dy = y - 10.5, pr = 5.0 - dy * dy * 0.35;
    c = vec4(0.0);
    if (rad < 1.6 && dy > 0.0 && dy < 2.0) {
      c = tdef(t, 4) * (r > 0.6 ? 0.85 : 1.0);
      gSlope = vec2(0.0, -dy * 0.4); c.a = 1.0;
    } else if (rad < pr && dy > -2.5 && dy < 2.0) {
      c = mix(tdef(t, 2), tdef(t, 3), clamp(0.45 + dy * 0.3, 0.0, 1.0));
      if (rad > pr - 1.0) c = mix(c, vec4(1.0), 0.15);
      gHeight = fract(rad * 0.55 + hb * 3.0) < 0.18 ? 0.4 : 1.0;
      gSlope = vec2(0.0, 0.4 - dy * 0.3); c.a = 1.0;
    } else if (rad < 0.9 && dy < 0.0) {
      c = tdef(t, 5) * (0.8 + y * 0.02); c.a = 1.0;
    } else {
      float w = 1.4 * (1.0 - (sx - 2.5) * (sx - 2.5) * (1.0 / 4.4));
      float e = y - 2.5 - sx * 0.8;
      if (abs(e) < w) {
        c = tdef(t, 5) * (1.08 + sx * 0.03 + (e > 0.0 ? 0.1 : 0.0)); c.a = 1.0;
        gSlope = vec2(0.0, -e * 0.5);
      }
    }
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
    if ((gConn & 2048u) != 0u) return 1.0;  // a step in a slope of the same (connected, gConn): covered all the way down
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

// a material's row of the material table: r texture A | B << 16 (a coloured texture's copy), g mixing mode and
// params, b param and seed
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
  // the other texture's weight (worked out before texColor, so that only it and o are kept through it: Mali's
  // compiler spilled registers on grass sides when w, useB and soft were)
  float k = soft ? (useB ? 1.0 - w : w) : 0.0;
  vec4 c = texColor(t, pm, mn, lp);
  int ts = mode == 12u ? ta : t;  // the texture whose glow and optics the texel has
  vec4 t6 = tdef(ts, 6), t8 = tdef(ts, 8);
  emis = t6.rgb * (16.0 * (mode == 12u ? 1.0 : gGlow));  // glow: the texel's own colour, brighter
  if (gIor == 0.0) gIor = 1.0 + t6.a * 2.0;
  gFilm *= t8.r * 1020.0; gFilmIor = 1.0 + t8.g * 2.0;
  if (k > 0.0) {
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

// a light texel: the fourth power of what it holds; times 64 is its light (see encodeLight in lighting.cpp), done
// once the corners are blended
vec3 decodeLight(uint idx){
  vec3 q = texelFetch(uLight, ivec2(int(idx & 1023u), int(idx >> 10u)), 0).rgb;
  q *= q;
  return q * q;
}
vec3 decodeDetail(uint idx){
  vec3 q = texelFetch(uDetail, ivec2(int(idx & 1023u), int(idx >> 10u)), 0).rgb;
  q *= q;
  return q * q;
}
vec3 lightTexel(uint idx, bool det){ return det ? decodeDetail(idx) : decodeLight(idx); }
)";

// (apart from the rest: the flat shader of distant terrain has the same)
static const char* kToneMap = R"(
// Past full brightness every channel scales with the brightest one, so bright coloured light keeps its colour (a lamp
// behind red glass lights red, not white). Far past it (twice full brightness and more: what glows, the sun's glint)
// colour washes out toward white, as it does in an eye or a camera, more the brighter it is: that is how a lamp's hot
// middle shows brighter than its edge, and molten lava's hottest streaks, when both are past what a screen shows.
vec3 toneMap(vec3 c){
  c = max(c, vec3(0.0));
  float m = max(c.r, max(c.g, c.b));
  c /= max(1.0, m);
  return sqrt(mix(c, vec3(1.0), max(0.0, (m - 2.0) / (m + 6.0))));
}
)";

// What both world vertex shaders pass on per face, packed into one value: phone GPUs (Mali above all) write
// every vertex's outputs to memory, so fewer outputs is less memory traffic.
//   bits 0-5 width, 6-11 height (voxels, greedy quads), 12-14 face (axis * 2 + negative), 15 greedy,
//   16-24 orientation (ROTC code)
//   25-28 connections, bits 8-11 (chunk quads; bits 0-7 are vMat's top byte: see gConn)
//   31    one-sided: a translucent face that is not a liquid's (chunk quads)
static const char* kPackVS = R"(
// a turned body's vertices and directions (uBodyQ: a quaternion; all zero is no turn)
#define bodyTurn(v) ((v) + 2.0 * cross(uBodyQ.xyz, cross(uBodyQ.xyz, (v)) + uBodyQ.w * (v)))
uint packFace(uint w, uint h, uint face, uint greedy, uint rot){
  return min(w, 63u) | (min(h, 63u) << 6u) | (face << 12u) | (greedy << 15u) | (ROTC[rot] << 16u);
}
)";

// A quad is drawn as a strip of two triangles, 4 vertices. The corner a vertex is at, 0 or 1 along the quad's width
// and its height, in an order that turns the first triangle the same way round on every face (flipW). Worked out
// from the vertex's number: a table indexed by it is a read from memory per vertex on Mali.
static const char* kStripVS = R"(
vec2 stripCorner(bool flipW){
  float b0 = float(uint(gl_VertexID) & 1u), b1 = float(uint(gl_VertexID) >> 1u);
  return flipW ? vec2(b1, b0) : vec2(b0, b1);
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
void main(){
  uint a = aQuad.x, b = aQuad.y;
  vec3 p = vec3(float(a & 1023u), float((a >> 10u) & 1023u), float((a >> 20u) & 1023u)) / 16.0;
  float w = float(b & 1023u) / 16.0, h = float((b >> 10u) & 1023u) / 16.0;
  uint face = (b >> 20u) & 7u;
  bool flipW = face == 0u || face == 2u || face == 5u;
  vec2 cc = stripCorner(flipW);
  float cu = cc.x, cv = cc.y;
  vec3 U = face < 2u ? vec3(0,0,1) : vec3(1,0,0);
  vec3 V = face < 2u ? vec3(0,1,0) : (face < 4u ? vec3(0,0,1) : vec3(0,1,0));
  vec3 pos = p + U * (w * cu) + V * (h * cv);
  if (((b >> 29u) & 1u) == 1u) pos.y -= 0.125;
  vLocal = pos;
  vec3 vp = bodyTurn(pos - uPivot) + uChunkOffset;
  vCells = vec2(w * cu, h * cv);
  // a greedy quad's light index carries its connections in its top 12 bits (meshChunk): on to the pixels in vMat's
  // top byte (material ids are 24 bits) and vPack's bits 25-28
  uint greedy = (b >> 28u) & 1u, conn = greedy == 1u ? aQuad.w >> 20u : 0u;
  vMat = (aQuad.z & 16777215u) | (conn << 24u); vLight = greedy == 1u ? aQuad.w & 1048575u : aQuad.w;
  // face: axis = face / 2, positive when even
  vPack = packFace(uint(max(1.0, w)), uint(max(1.0, h)), face, greedy, (b >> 23u) & 31u) | ((conn >> 8u) << 25u);
  if (((b >> 30u) & 1u) == 0u) vPack |= 1u << 31u;
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

// LOD tiles: the quads are read from a texture instead of a vertex buffer, so one draw takes exactly the quads
// that can show: those of the eighths of the tile no finer terrain covers, facing the camera, and the seam faces
// only where a different level is drawn across them. uRuns lists them: x = first quad (texel index),
// y = instances before the run, z = instances up to its end (unused entries: z = 0xffffffff).
// The run an instance is in is found in halves: the ends rise from run to run, so it takes 4 reads. A loop over the
// runs took up to 15, and was most of what a vertex cost on Mali (each read of the array is one from memory there).
static const char* kLodRunsVS = R"(
uniform uvec4 uRuns[16];
uint lodQuad(uint inst){
  int r = inst >= uRuns[7].z ? 8 : 0;
  if (inst >= uRuns[r + 3].z) r += 4;
  if (inst >= uRuns[r + 1].z) r += 2;
  if (inst >= uRuns[r].z) r += 1;
  return uRuns[r].x + (inst - uRuns[r].y);
}
)";

static const char* kLodVS = R"(
uniform usampler2D uQuads;
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;   // tile origin relative to the anchor (voxels, exact)
uniform vec2 uScale;         // x: quad units to cells (2: positions in 1/8 cell); y: cells to voxels
uniform float uSeaRel;       // the height of the sea's surface relative to the anchor (voxels)
out vec3 vLocal; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vPack;
void main(){
  uint qi = lodQuad(uint(gl_InstanceID));
  uvec4 q = texelFetch(uQuads, ivec2(int(qi & 1023u), int(qi >> 10u)), 0);
  uint a = q.x, b = q.y;
  vec3 p = vec3(float(a & 1023u), float((a >> 10u) & 1023u), float((a >> 20u) & 1023u)) / 16.0;
  float w = float(b & 1023u) / 16.0, h = float((b >> 10u) & 1023u) / 16.0;
  uint face = (b >> 20u) & 7u;
  bool flipW = face == 0u || face == 2u || face == 5u;
  vec2 cc = stripCorner(flipW);
  float cu = cc.x, cv = cc.y;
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
  vMat = q.z & 16777215u; vLight = q.w;
  vPack = packFace(uint(max(1.0, w * uScale.x)), uint(max(1.0, h * uScale.x)), face, (b >> 28u) & 1u, 0u);
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

// Distant terrain drawn flat: nearly all of it (see LOD_FLAT in lod/lodmesh.h). A face cell has one colour and one
// light value, each a texel of its tile's block in two textures side by side: two reads a pixel, no material and no
// pattern, a small part of what the world's shader costs. A cell is a few pixels wide: what a texture would add there
// is below what a screen shows, and the colour is the average of what the texture would show.
// With surface depth on (LOD_SPEC) a face also reflects the sun and the sky as the world's shader has surfaces do
// where a pixel covers many texels: there the texels' slopes have averaged out, so the normal is the face's own, and
// all of it but the light's two visibilities depends on the direction of view alone. It is worked out at a quad's
// corners (the highlight of a rough surface is wide) and costs a pixel two multiply-adds. Without it leaves and
// grass, which scatter little, come out a tenth too green and too dark toward the sun.
static const char* kLodFlatVS = R"(
uniform usampler2D uQuads;
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;   // tile origin relative to the anchor (voxels, exact)
uniform vec3 uCamRel;        // the camera relative to the anchor
uniform vec2 uScale;         // x: quad units to cells (2: positions in 1/8 cell); y: cells to voxels
uniform uint uLightBase;     // where the tile's block of face cells starts
uniform vec3 uSunDir;
#if LOD_SPEC
uniform vec3 uZenith; uniform vec3 uHorizon; uniform vec3 uAmb;
#endif
out vec3 vView; out vec2 vCells;
flat out uint vLight; flat out uint vSize;
#ifdef LOD_CARD
flat out uint vBack;  // the camera sees the card's side away from the axis (-): its face cells' second texels
#endif
// the light of the sun (x) and of the sky (y) that the cell scatters in its own colour, per unit of each; the sun's
// that it reflects as it is (z); and the sky it reflects, where it sees the sky
out vec3 vK; out vec3 vSky;
void main(){
  uint qi = lodQuad(uint(gl_InstanceID));
  uvec4 q = texelFetch(uQuads, ivec2(int(qi & 1023u), int(qi >> 10u)), 0);
  uint a = q.x, b = q.y;
  vec3 p = vec3(float(a & 1023u), float((a >> 10u) & 1023u), float((a >> 20u) & 1023u)) / 16.0;
  float w = float(b & 1023u) / 16.0, h = float((b >> 10u) & 1023u) / 16.0;
  uint face = (b >> 20u) & 7u;
  bool flipW = face == 0u || face == 2u || face == 5u;
  vec2 cc = stripCorner(flipW);
  float cu = cc.x, cv = cc.y;
  vec3 U = face < 2u ? vec3(0,0,1) : vec3(1,0,0);
  vec3 V = face < 2u ? vec3(0,1,0) : (face < 4u ? vec3(0,0,1) : vec3(0,1,0));
  // (exactly as kLodVS places its quads: the two meet edge to edge)
  vec3 pos = (p + U * (w * cu) + V * (h * cv)) * uScale.x;
  vec3 vp = pos * uScale.y + uChunkOffset;
  vCells = vec2(w * cu, h * cv) * uScale.x;
  vView = vp - uCamRel;
  vLight = q.w + uLightBase;
  vSize = uint(max(1.0, w * uScale.x)) | (uint(max(1.0, h * uScale.x)) << 6u);
  vec3 N = vec3(0.0);
  N[int(face >> 1u)] = (face & 1u) == 0u ? 1.0 : -1.0;
#ifdef LOD_CARD
  // a card (see meshLodTile) is seen from either side, lit as the side the camera sees
  vBack = dot(N, vView) > 0.0 ? 1u : 0u;
  if (vBack == 1u) N = -N;
#endif
  float cF = max(0.0, dot(N, uSunDir));
  // what the face takes of the sun and of the sky (leaves: see lodShareCode)
  float ss = 1.0 - LOD_SHARE_STEP * float((q.z >> 4u) & 15u), ks = 1.0 - LOD_SHARE_STEP * float((q.z >> 8u) & 15u);
#if LOD_SPEC
  // The world shader's light on a texel (see "Physically based light" there) with the face's normal, for the quad's
  // gloss (lodGloss: q.z): a2 and how much of it is metal. A non-metal reflects by an index of refraction of 1.5
  // and scatters the rest in its colour; a metal reflects in its colour and scatters nothing.
  float a2 = LOD_A2[int(q.z & 3u)], m = float((q.z >> 2u) & 3u) * 0.5, dm = 1.0 - m;
  vec3 E = -normalize(vView);
  float NoV = max(dot(N, E), 1e-4);
  // the sun's highlight (GGX, as specular() there), per unit of the sun's light that reaches the cell
  vec3 Hh = normalize(E + uSunDir);
  float NoH = max(dot(N, Hh), 0.0), VoH = max(dot(E, Hh), 0.0);
  float as = a2 + 7.5e-4, d = NoH * NoH * (as - 1.0) + 1.0;
  float hl = as / (d * d) * (0.5 / (mix(2.0 * cF * NoV, cF + NoV, sqrt(as)) + 1e-5)) * cF;
  float p1 = 1.0 - VoH, p5 = p1 * p1;
  p5 = p5 * p5 * p1;
  // what it reflects of all around (the split sum's scale and bias), toward where a rough lobe looks
  float ro = sqrt(sqrt(a2));
  vec4 rr = ro * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
  vec2 AB = vec2(-1.04, 1.04) * (min(rr.x * rr.x, exp2(-9.28 * NoV)) * rr.x + rr.y) + rr.zw;
  float Fd = 0.04 * AB.x + AB.y;
  vec3 Rd = normalize(mix(N, reflect(-E, N), (1.0 - ro) * (sqrt(1.0 - ro) + ro)));
  float up = clamp(1.0 + 4.0 * Rd.y, 0.0, 1.0);
  vec3 sky = mix(uHorizon, uZenith, sqrt(max(Rd.y, 0.0)));
  float lum = dot(sky, vec3(0.3, 0.59, 0.11)) / max(dot(uAmb, vec3(0.3, 0.59, 0.11)), 1e-5);
  // (where a cell sees no sky it reflects what is around it, lit about as it is, a fifth of it: taken here for a
  // cell that sees most of the sky, as most of what shows does)
  float Fe = dm * Fd + m * AB.y, near = 0.2 * Fe * (1.0 - 0.7 * up);
  vK = vec3((dm * (1.0 - Fd) * cF + m * (1.0 - p5) * hl) * ss,
            (dm * (1.0 - Fd) + m * AB.x * up * lum) * ks,
            ((dm * (0.04 + 0.96 * p5) + m * p5) * hl + near * cF) * ss);
  vSky = (sky * (Fe * up) + uAmb * near) * ks;
#else
  vK = vec3(cF * ss, ks, 0.0);
  vSky = vec3(0.0);
#endif
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

static const char* kLodFlatFS = R"(
in vec3 vView; in vec2 vCells;
flat in uint vLight; flat in uint vSize;
#ifdef LOD_CARD
flat in uint vBack;
#endif
in vec3 vK; in vec3 vSky;
uniform sampler2D uLight;          // per face cell: how much of the sun and of the sky it sees
uniform highp usampler2D uLodCol;  // per face cell: its colour (lodPackColor)
uniform vec3 uSunCol; uniform vec3 uAmb;
uniform float uExposure;
uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;
uniform vec4 uClip;          // coarse tiles: nothing inside x = radius^2 (xz) and y..z (height) around the camera
out vec4 oColor;
void main(){
#ifdef LOD_CLIP
  if (dot(vView.xz, vView.xz) < uClip.x && vView.y > uClip.y && vView.y < uClip.z) discard;  // the chunks are there
#endif
  uint w = vSize & 63u, h = vSize >> 6u;
  uvec2 cell = uvec2(min(uint(max(vCells.x, 0.0)), w - 1u), min(uint(max(vCells.y, 0.0)), h - 1u));
#ifdef LOD_CARD
  // a card's face cell has two texels: the light of the side across its axis and the cell's colour, then the light
  // of the other side and the card's cut-out (4 x 4 parts of the cell, by rows along v)
  uint i = vLight + 2u * (cell.y * w + cell.x);
  ivec2 at = ivec2(int(i & 1023u), int(i >> 10u)), at2 = ivec2(int((i + 1u) & 1023u), int((i + 1u) >> 10u));
  uvec2 part = uvec2(clamp((vCells - vec2(cell)) * 4.0, 0.0, 3.0));
  if (((texelFetch(uLodCol, at2, 0).r >> (part.y * 4u + part.x)) & 1u) == 0u) discard;
  ivec2 atL = vBack == 1u ? at2 : at;
#else
  uint i = vLight + cell.y * w + cell.x;
  ivec2 at = ivec2(int(i & 1023u), int(i >> 10u)), atL = at;
#endif
  uint ci = texelFetch(uLodCol, at, 0).r;
  vec3 c = vec3(float(ci >> 11u), float((ci >> 5u) & 63u), float(ci & 31u)) * vec3(1.0 / 31.0, 1.0 / 63.0, 1.0 / 31.0);
#if TEX_DEBUG > 0
  oColor = vec4(TEX_DEBUG == 1 ? c : vec3(0.5), 1.0);
#else
  // lit as the world's shader lights distant terrain: the sun where the cell sees it, the sky by how much it sees;
  // scattered in the cell's colour, and reflected (see the vertex shader)
  vec2 sv = texelFetch(uLight, atL, 0).rg;
  c *= c;
  vec3 col = uSunCol * (sv.x * (c * vK.x + vK.z)) + c * uAmb * (vK.y * (0.08 + 0.92 * sv.y)) + vSky * sv.y;
  col = toneMap(col * uExposure);
  float fog = clamp((length(vView) - uFogStart) / max(1.0, uFogEnd - uFogStart), 0.0, 1.0);
  oColor = vec4(mix(col, uFogColor, fog * fog), 1.0);
#endif
}
)";

static const char* kTriVS = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNorm;
layout(location=2) in highp uint aRot;
layout(location=3) in highp uint aMat;
layout(location=4) in highp uint aLight;
layout(location=5) in vec3 aSmooth;
layout(location=6) in float aShade;  // how much darker (0..1: a model polygon's shade, as mortar in a joint)
uniform mat4 uViewProj;
uniform vec3 uChunkOffset;
uniform vec4 uBodyQ;
uniform vec3 uPivot;
out vec3 vLocal; out vec2 vCells;
flat out uint vMat; flat out uint vLight; flat out uint vPack;
// the triangle's own normal, and the surface's at this corner (a curved surface: blended across the triangle)
flat out vec3 vFN; out vec3 vSN;
// The light at this corner, and where it sees the sun and the sky (0..1), blended across the triangle. A curved or
// detailed model's corners each take the light of those facing about their way in their part of the cell (see the
// mesher), so its light changes smoothly over the surface rather than from one small triangle to the next.
out vec3 vTL; out vec2 vTV;
out float vShade;
uniform highp sampler2D uLight;   // (as the fragment shader's: see kWorldFS)
uniform highp sampler2D uDetail;
uniform uint uLightBase; uniform uint uLightSub; uniform uint uDetailBase; uniform uint uGreedy;
uniform float uFlatLight;
uniform int uLodLight;
vec3 triCorner(uint idx, bool det, out vec2 sv){
  ivec2 at = ivec2(int(idx & 1023u), int(idx >> 10u));
  vec4 l = det ? texelFetch(uDetail, at, 0) : texelFetch(uLight, at, 0);
  float hi = floor(l.a * 15.9375 + 0.03);  // (alpha: the sun in the high four bits, the sky the low; see lightCorner)
  sv = vec2(hi, l.a * 255.0 - hi * 16.0);
  vec3 q = l.rgb * l.rgb;
  return q * q;
}
void main(){
  vec3 pos = aPos / 64.0;  // (TRI_UNIT)
  vLocal = pos; vec3 vp = bodyTurn(pos - uPivot) + uChunkOffset; vCells = vec2(0.0);
  vMat = aMat & 16777215u; vLight = aLight; vShade = 1.0 - aShade;
  vFN = aNorm; vSN = dot(aSmooth, aSmooth) > 0.25 ? aSmooth : aNorm;
  // the axis the normal is closest to
  vec3 an = abs(aNorm);
  uint face;
  if (an.y >= an.x && an.y >= an.z) face = aNorm.y > 0.0 ? 2u : 3u;
  else if (an.x >= an.z) face = aNorm.x > 0.0 ? 0u : 1u;
  else face = aNorm.z > 0.0 ? 4u : 5u;
  vPack = packFace(1u, 1u, face, 0u, aRot & 31u);
  vTL = vec3(0.0); vTV = vec2(1.0);
  if (uFlatLight <= 0.0 && uLodLight == 0) {
    // where the corner lies in its cell, on the cell's face grid across the axis its texel's light corners lie on
    // (as the fragment shader finds it for a face: x faces z,y; y faces x,z; z faces x,y); a corner on the cell's
    // far side (aRot bits 5 to 7) at its end rather than at the next cell's start
    vec3 sn = abs(vSN);
    vec3 cell = floor(pos) - vec3(uvec3(aRot >> 5u, aRot >> 6u, aRot >> 7u) & 1u);
    vec3 loc = clamp(pos - cell, 0.0, 1.0);
    vec2 fr = aLight >= uGreedy ? (sn.y >= sn.x && sn.y >= sn.z ? loc.xz : (sn.x >= sn.z ? loc.zy : loc.xy)) : vec2(0.5);
    uint N = uLightSub, base = N > 1u ? uDetailBase : uLightBase;
    vec2 g = fr * float(N);
    uvec2 g0 = min(uvec2(g), uvec2(N - 1u));
    vec2 w = g - vec2(g0);
    uint M = N + 1u, c = base + aLight * M * M + g0.y * M + g0.x;
    bool det = N > 1u;
    vec2 v0, v1, v2, v3;
    vec3 l0 = triCorner(c, det, v0), l1 = triCorner(c + 1u, det, v1), l2 = triCorner(c + M, det, v2), l3 = triCorner(c + M + 1u, det, v3);
    vTL = mix(mix(l0, l1, w.x), mix(l2, l3, w.x), w.y) * 64.0;
    vTV = mix(mix(v0, v1, w.x), mix(v2, v3, w.x), w.y) * (1.0 / 15.0);
  }
  gl_Position = uViewProj * vec4(vp, 1.0);
}
)";

static const char* kWorldFS = R"(
in vec3 vLocal; in vec2 vCells;
flat in uint vMat; flat in uint vLight; flat in uint vPack;
#ifdef TRI_SHADE
flat in vec3 vFN; in vec3 vSN;  // model triangles: their own normal, and the smooth surface's here (see kTriVS)
in vec3 vTL; in vec2 vTV;       // ... and their light here, blended from their corners' (see kTriVS)
in float vShade;                // ... and how dark their colour is drawn (1: as it is)
#endif
uniform ivec3 uChunkTexel;   // chunk origin in texels (offset-positive)
uniform vec3 uChunkOffset;   // mesh origin relative to the anchor (voxels)
uniform vec3 uCamRel;        // the camera relative to the anchor (uViewProj moves by it)
uniform uint uLightBase;
uniform uint uLightSub;      // >1: N x N light texels per voxel face, read from uDetailBase
uniform uint uDetailBase;
uniform uint uDirBase;       // where each face's light comes from (a texel a face, see dirTexel in lighting.cpp), 0 none
uniform uint uGreedy;        // faces below this index are block faces, then model faces: (N+1)^2 light corners each
uniform float uExposure;     // auto exposure
uniform vec3 uFogColor; uniform float uFogStart; uniform float uFogEnd;
uniform int uPass;           // 0 opaque, 1 cutout, 2 translucent
#ifdef GHOST
// (the ghost is lit flat, always, as drawGhost sets it: what lights the world is then left out of its programs)
const float uFlatLight = 1.1;
#else
uniform float uFlatLight;    // >0: ignore light atlas (icons)
#endif
uniform vec3 uFlatDir;
uniform vec3 uCamWorld;      // camera world position (for mixing world coords)
uniform vec2 uScale;         // y: local units to voxels (LOD tiles: the coarse voxel size)
uniform int uLodLight;       // LOD tiles: light texels hold sun and sky visibility, lit with the sky below
uniform vec3 uSunDir; uniform vec3 uSunCol; uniform vec3 uAmb;
uniform vec3 uCamFwd; uniform float uZMin;  // translucent: nothing nearer than uZMin along the view (depth split)
uniform vec4 uClip;          // coarse LOD tiles: nothing inside x = radius^2 (xz) and y..z (height) around the camera
uniform float uGhost;        // > 0: a see-through preview of a block about to be placed (this much opacity)
#ifdef GHOST
uniform int uGhostKind;      // the ghost's pattern: 1 place (light rising), 2 break (stripes sliding), 3 stamp (breathing)
#endif
uniform vec4 uBodyQ;         // a turned body (see the vertex shader)
uniform vec3 uPivot;
#define bodyTurn(v) ((v) + 2.0 * cross(uBodyQ.xyz, cross(uBodyQ.xyz, (v)) + uBodyQ.w * (v)))
// lights that move (glowing things carried or falling, explosions): xyz relative to the camera, w their reach; their
// light falls off as the path tracer's lamps do, without shadows
uniform int uDynN;
uniform vec4 uDynPos[8];
uniform vec3 uDynCol[8];
uniform vec3 uZenith; uniform vec3 uHorizon;  // the sky's colours, as the sky is drawn (reflections see it)
out vec4 oColor;
#if RELIEF >= 1
// a light corner: its light, and where it sees the sun and the sky (alpha: sun in the high four bits, sky the low;
// 0..15 here, scaled once the corners are blended)
vec3 lightCorner(uint idx, bool det, out vec2 sv){
  ivec2 at = ivec2(int(idx & 1023u), int(idx >> 10u));
  vec4 l = det ? texelFetch(uDetail, at, 0) : texelFetch(uLight, at, 0);
  float hi = floor(l.a * 15.9375 + 0.03);  // (alpha x 255 / 16)
  sv = vec2(hi, l.a * 255.0 - hi * 16.0);
  vec3 q = l.rgb * l.rgb;  // (decodeLight: times 64 once blended)
  return q * q;
}
float pow5(float x){ float x2 = x * x; return x2 * x2 * x; }
// Reflectance through a thin transparent film (gFilm nm thick, index gFilmIor) at an angle of cosine c: light
// reflected off the film's top and off the surface under it interferes (Airy's sum, each polarisation), at red,
// green and blue wavelengths. Each colour is a band of wavelengths, not one: over a band the fringes of a thick
// film wash out (a gaussian band's average of the phase), so thick films turn white as real ones do.
vec3 filmF(float c, vec3 F0){
  float n2 = gFilmIor, sn2 = 1.0 - c * c;
  float c2 = sqrt(max(1.0 - sn2 / (n2 * n2), 0.0));
  float r12s = (c - n2 * c2) / (c + n2 * c2), r12p = (n2 * c - c2) / (n2 * c + c2);
  vec3 r23s, r23p;
  if (gMetal > 0.5) {
    // a metal under the film: its amplitude from its reflectance (Schlick's, at the angle in the film), phase flipped
    r23s = r23p = -sqrt(F0 + (1.0 - F0) * pow5(1.0 - c2));
  } else {
    float n3 = gIor, c3 = sqrt(max(1.0 - sn2 / (n3 * n3), 0.0));
    r23s = vec3((n2 * c2 - n3 * c3) / (n2 * c2 + n3 * c3)); r23p = vec3((n3 * c2 - n2 * c3) / (n3 * c2 + n2 * c3));
  }
  float opd = 2.0 * n2 * gFilm * c2;  // the path difference (nm)
  vec3 k = cos(opd * vec3(6.2832 / 650.0, 6.2832 / 532.0, 6.2832 / 450.0)) * exp(-opd * opd * vec3(1.36e-7, 3.04e-7, 5.9e-7));
  vec3 ks = 2.0 * r12s * r23s * k, kp = 2.0 * r12p * r23p * k;
  vec3 Rs = (r12s * r12s + r23s * r23s + ks) / (1.0 + r12s * r12s * r23s * r23s + ks);
  vec3 Rp = (r12p * r12p + r23p * r23p + kp) / (1.0 + r12p * r12p * r23p * r23p + kp);
  return clamp(0.5 * (Rs + Rp), 0.0, 1.0);
}
// Light reflected toward the eye off rough microfacets (GGX distribution, Smith's height-correlated visibility,
// Fresnel's reflectance), per unit of light on a surface square to it: what multiplies that light, in the units
// diffuse light has (albedo x light). (pi x the BRDF x the cosine; the pi of GGX cancels it.) Fn: the reflectance
// at normal incidence, sch 1 to raise it toward grazing angles (Schlick's); a film's (sch 0) is its reflectance at
// the view's angle, which is exact at a highlight's peak (there H = N, so V.H = N.V).
vec3 specular(vec3 N, vec3 V, vec3 l, float NoV, float a2, vec3 Fn, float sch){
  vec3 H = normalize(V + l);
  float NoL = max(dot(N, l), 0.0), NoH = max(dot(N, H), 0.0), VoH = max(dot(V, H), 0.0);
  float d = NoH * NoH * (a2 - 1.0) + 1.0;
  float vis = 0.5 / (mix(2.0 * NoL * NoV, NoL + NoV, sqrt(a2)) + 1e-5);
  return (Fn + (1.0 - Fn) * (sch * pow5(1.0 - VoH))) * (a2 / (d * d) * vis * NoL);
}
#if REFLECT > 0
// The blocks around the camera (see worldgrid.h): smooth surfaces follow their reflected ray through them.
uniform highp sampler3D uVox;     // a voxel a texel, wrapped: a = 0 open, else rgb what it sends back (see below)
uniform mediump sampler3D uVoxC;  // a texel per 4 x 4 x 4 voxels: anything there
uniform ivec3 uVoxCam;            // the camera's cell, wrapped into the grid (and two grids on: never negative)
uniform vec3 uVoxFrac;            // where the camera is in its cell
uniform ivec3 uVoxLo, uVoxHi;     // the cells rays may use, relative to the camera's cell: [lo, hi)
uniform int uVoxSteps;            // steps a ray takes at most
// Follow a ray from p (relative to the camera's cell) along d, a voxel a step (four across open air). Returns the
// light coming back from the block it meets (a = 1), or a = -1 when it left the copy, 0 when it ran out of steps.
// Lh: the light here, for a block whose own light is not known yet. (The cell it starts in is its own surface's.)
vec4 traceWorld(vec3 p, vec3 d, vec3 Lh){
  vec3 st = step(0.0, d);
  vec3 inv = (st * 2.0 - 1.0) / max(abs(d), vec3(1e-5));
  const ivec3 msk = ivec3(127, 63, 127);
  // where it leaves the copy (a place outside it starts out of it)
  vec3 lo0 = vec3(uVoxLo), hi0 = vec3(uVoxHi);
  if (any(lessThan(p, lo0)) || any(greaterThanEqual(p, hi0))) return vec4(0.0, 0.0, 0.0, -1.0);
  vec3 tx = (mix(lo0, hi0, st) - p) * inv;
  float tEnd = min(min(tx.x, tx.y), tx.z) - 1e-3, t = 0.0;
  for (int i = 0; i < uVoxSteps; i++) {
    if (t >= tEnd) return vec4(0.0, 0.0, 0.0, -1.0);
    ivec3 c = ivec3(floor(p + d * t));
    ivec3 w = c + uVoxCam;
    vec3 lo = vec3(c);
    float sz = 1.0;
    if (texelFetch(uVoxC, (w >> 2) & (msk >> 2), 0).r == 0.0) {
      lo = vec3(c - (w & 3)); sz = 4.0;  // nothing in these 4 x 4 x 4: across at once
    } else if (i > 0) {
      vec4 v = texelFetch(uVox, w & msk, 0);
      if (v.a > 0.0) {
        vec3 rad = v.rgb * v.rgb;
        if (v.a > 0.999) return vec4(rad * Lh, 1.0);
        // rgb: its sides' light (/ 8); a top (a ray going down came in through it) is brighter by q = 8 k^2
        vec3 te = (lo + 1.0 - st - p) * inv;
        float k = (v.a * 255.0 - 1.0) * (1.0 / 253.0);
        return vec4(rad * (d.y < 0.0 && te.y >= max(te.x, te.z) ? k * k * 64.0 : 8.0), 1.0);
      }
    }
    vec3 tb = (lo + sz * st - p) * inv;
    t = min(min(tb.x, tb.y), tb.z) + 1e-3;
  }
  return vec4(0.0);
}
#endif
// What the rest of the world gives a reflection (split sum: see Fv in main): the reflected direction (a rough lobe's
// main one leans toward the normal) sees the sky as it is drawn, as far as the texel sees the sky (sky: Lagarde's
// specular occlusion; none below the horizon), else what is around: lit about as this place is (L), reflecting a
// fifth of it (as soil, stone and leaves do). hz: none behind the face.
vec3 envLight(vec3 N, vec3 V, vec3 nW, float NoV, float r, float sky, vec3 L, out float hz){
  vec3 R = reflect(-V, N), Rd = normalize(mix(N, R, (1.0 - r) * (sqrt(1.0 - r) + r)));
  float so = clamp(pow(NoV + sky, exp2(-16.0 * r - 1.0)) - 1.0 + sky, 0.0, 1.0) * clamp(1.0 + 4.0 * Rd.y, 0.0, 1.0);
  hz = min(1.0 + dot(R, nW), 1.0);
  return mix(L * 0.2, mix(uHorizon, uZenith, sqrt(max(Rd.y, 0.0))), so);
}
// the world directions in which a face's model axes u and v (faceUV) grow: model axis k is world axis (rc >> 3k) & 3,
// negated when bit 3k + 2 is set
void faceAxes(ivec3 mn, uint rc, out vec3 tu, out vec3 tv){
  uint ku = mn.x != 0 ? 6u : 0u, kv = mn.y != 0 ? 6u : 3u;
  tu = vec3(equal(uvec3(0u, 1u, 2u), uvec3((rc >> ku) & 3u)));
  tv = vec3(equal(uvec3(0u, 1u, 2u), uvec3((rc >> kv) & 3u)));
  if (((rc >> ku) & 4u) != 0u) tu = -tu;
  if (((rc >> kv) & 4u) != 0u) tv = -tv;
}
#endif
#if RELIEF >= 2
// Parallax: a texture with an exact height shape (PAR_* in world/registry.h) stands out of its joints as boxes, by its
// depth: a brick, a tile, a board or a panel is a box (its bevelled rim only shading, see jointHS), a joint a groove
// a texel wide. Rays are followed through it texel by texel in the face's model axes (faceUV), from the corner of the
// voxel the face's pixel is in (g: texels from it along u and v, which the shapes repeat every 16 of), where these
// hold: rk the shape, m its cell size - 1 (powers of two), rows: joints between rows only (boards seen along), join:
// sides of a connected panel that join the panel beside it (bits -u, +u, -v, +v: no joint there). (On phones a ray
// takes fewer steps, and the relief is shallower where it would need more.)
#ifdef GL_ES
#define PAR_STEPS 6
#else
#define PAR_STEPS 10
#endif
int gParRk; uint gParM, gParJoin; bool gParRows;
bool parJoint(ivec2 g){
  uvec2 l = uvec2(g) & uvec2(gParM);
  if (gParRk == 1) return l.y == 0u || ((g.x + (g.y & 4)) & 7) == 0;
  bool ju = !gParRows && l.x == 0u, jv = l.y == 0u;
  // a joint is a voxel's first texel: of the pixel's voxel (its low side), or of the next one up (its high side)
  if (gParJoin != 0u) {
    ju = ju && (gParJoin & (g.x > 15 ? 2u : 1u)) == 0u;
    jv = jv && (gParJoin & (g.y > 15 ? 8u : 4u)) == 0u;
  }
  return ju || jv;
}
// The view's ray into the relief from where it meets the face (texel g, at fr in it; dd its way along the face's
// axes, vn into it, a unit vector): over the joints it passes until it meets a box's side, or a joint's floor D below
// the face. mv: the texels it moved along u and v to the texel drawn there (the box's, or the joint's). Returns 0 on a
// box's top, else what the light below needs (pk, see main) but the face's axes. (What is kept through the loop is
// kept small: Mali spills registers past its limit.)
uint parMarch(ivec2 g, vec2 fr, vec2 dd, float vn, float D, out ivec2 mv){
  mv = ivec2(0);
  if (!parJoint(g)) return 0u;  // a box's top
  vec2 td = 1.0 / max(abs(dd), vec2(1e-5));
  vec2 tm = mix(fr, 1.0 - fr, step(0.0, dd)) * td;  // where it leaves the texel it is in, along u and v
  ivec2 sg = ivec2(dd.x >= 0.0 ? 1 : -1, dd.y >= 0.0 ? 1 : -1), gm = g;  // (gm: the joint's texel it is in)
  float tf = max(D, 1e-3) / vn, t = tf;  // (where it reaches a floor)
  int side = 0;
  for (int i = 0; i < PAR_STEPS; i++) {
    float tn = min(tm.x, tm.y);
    if (!(tn < tf)) break;  // this joint's floor
    bool u = tm.x <= tm.y;
    ivec2 nx = gm + (u ? ivec2(sg.x, 0) : ivec2(0, sg.y));
    if (!parJoint(nx)) {  // a box: its side
      side = u ? (3 - sg.x) >> 1 : (7 - sg.y) >> 1;
      t = tn;
      break;
    }
    gm = nx;
    if (u) tm.x += td.x; else tm.y += td.y;
  }
  mv = gm - g + (side == 0 ? ivec2(0) : (side < 3 ? ivec2(sg.x, 0) : ivec2(0, sg.y)));
  // where in the joint's texel (from its far sides along u and v), how deep, and which of its sides are boxes'
  vec2 r = (tm - t) / td;
  uvec2 pq = uvec2(clamp(mix(r, 1.0 - r, greaterThan(sg, ivec2(0))), 0.0, 1.0) * 15.0 + 0.5);
  uint walls = (parJoint(gm - ivec2(1, 0)) ? 0u : 8u) | (parJoint(gm + ivec2(1, 0)) ? 0u : 16u) |
               (parJoint(gm - ivec2(0, 1)) ? 0u : 32u) | (parJoint(gm + ivec2(0, 1)) ? 0u : 64u);
  return 0x80000000u | uint(side) | walls | (pq.x << 7u) | (pq.y << 11u) | (min(uint(t * vn * 16.0 + 0.5), 63u) << 15u) |
         (uint((1.0 - t / tf) * 15.0 + 0.5) << 21u);
}
// gConn's bits (see connNear) for the sides of the face that a model axis (c: its world axis in bits 0-1, negated:
// bit 2) leaves by going down and going up, on a face whose world u axis is wu
uvec2 connSides(uint c, uint wu){
  uvec2 b = (c & 3u) == wu ? uvec2(1u, 2u) : uvec2(4u, 8u);
  return (c & 4u) != 0u ? b.yx : b;
}
// a move of m texels along the face's axes u and v as a move in the world (c: their world axes and signs, bit 2, as
// faceAxes has them)
ivec3 faceMove(ivec2 m, uvec2 c){
  if ((c.x & 4u) != 0u) m.x = -m.x;
  if ((c.y & 4u) != 0u) m.y = -m.y;
  return ivec3(equal(uvec3(0u, 1u, 2u), uvec3(c.x & 3u))) * m.x + ivec3(equal(uvec3(0u, 1u, 2u), uvec3(c.y & 3u))) * m.y;
}
// How much of a light that way (l, a unit vector; n the face's normal) reaches the place below the face where the
// view's ray stopped (pk, see main): none where a box beside its joint stands in the way, that is where the light's
// ray, going out of the joint's texel on a side that is a box's, has not yet risen out of the joint. (Exact in a
// straight joint; where joints cross, a box a texel farther is not seen.) Soft over a quarter of a texel.
float parShade(uint pk, vec3 l, vec3 n){
  if (pk < 0x80000000u) return 1.0;
  // along the face's axes u and v (their world axes and signs, as faceAxes has them)
  uvec2 c = (uvec2(pk) >> uvec2(25u, 28u)) & 7u;
  vec2 ld = vec2(l[c.x & 3u], l[c.y & 3u]) * mix(vec2(1.0), vec2(-1.0), greaterThan(c, uvec2(3u)));
  vec2 p = vec2((uvec2(pk) >> uvec2(7u, 11u)) & 15u) * (1.0 / 15.0);
  bvec2 hi = greaterThanEqual(ld, vec2(0.0));
  bvec2 wall = notEqual((uvec2(pk) >> uvec2(hi.x ? 4u : 3u, hi.y ? 6u : 5u)) & 1u, uvec2(0u));
  vec2 s = mix(vec2(1e4), mix(p, 1.0 - p, vec2(hi)) / max(abs(ld), vec2(1e-4)), vec2(wall));
  return clamp((min(s.x, s.y) * dot(l, n) - float((pk >> 15u) & 63u) * (1.0 / 16.0)) * 4.0 + 1.0, 0.0, 1.0);
}
#endif
void main(){
#if RELIEF >= 1
  // texels per pixel (before anything is discarded: derivatives need the whole quad of pixels; and here, not where it
  // is used, even with nothing to discard: Mali spills registers for every material when it is taken late)
  vec3 fq = fwidth(vLocal) * 16.0;
  float tpp = max(fq.x, max(fq.y, fq.z));
#endif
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
  // connected textures (see gConn): the face's, and where the texel lies in its voxel along the face's u and v
  gConn = (vMat >> 24u) | (((vPack >> 25u) & 15u) << 8u);
  ivec2 tuv = ax == 0 ? lt.zy : (ax == 1 ? lt.xz : lt.xy);
  gConnUV = uvec2(tuv & 15);
#if RELIEF >= 2
  // Parallax: the face as it stands out (see parJoint). The view's ray is followed down into it from where it meets
  // the face, and the texel it stops on is drawn: a box's top, a box's side (lit as a side) or a joint's floor. Only
  // textures with an exact height shape (bricks, tiles, boards, panels) stand out, so texels never swim; icons and
  // turned bodies do not, and the relief fades out from 26 to 40 voxels away. Where the ray stops below the face,
  // pk keeps what the light below needs to tell whether the boxes beside shade it, for each light (see parShade): bit
  // 31 set; bits 0-2 what it stopped on (0 a joint's floor, 1..4 a box's side facing -u, +u, -v, +v of faceAxes);
  // 3-6 which sides of the joint's texel there are boxes' (-u, +u, -v, +v); 7-10 and 11-14 where in that texel (along
  // u and v, in 15ths); 15-20 how deep below the face (16ths of a texel); 21-24 the height there (1 the face, 0 the
  // floor: 15ths); 25-27 and 28-30 the world axes of u and v (bits 0-1) and their signs (bit 2). (One value kept
  // through the texture and the light: Mali spills registers to memory past its limit.)
  uint pk = 0u;
  // (the texture whose shape a material's texels stand out with: its own when it is not a mix, or only tinted)
  uint pmode = mrow.g & 255u;
  float d2 = dot(vView, vView);
  if (uFlatLight <= 0.0 && dot(uBodyQ, uBodyQ) == 0.0 && d2 < 1600.0 && (pmode == 0u || pmode == 13u)) {
    int pt = int(mrow.r & 65535u);
    vec4 sf = tdef(pt, 7);
    gParRk = int(sf.a * 255.0 + 0.5);
    if (gParRk != 0) {
      vec3 tu, tv;
      faceAxes(mn, rc, tu, tv);
      vec3 v = vView * inversesqrt(max(d2, 1e-6));
      float vn = max(-dot(v, nf), 1e-3);
      vec2 dd = vec2(dot(v, tu), dot(v, tv));
      // its depth (texels): none past 40 voxels; shallower where the ray would cross more texels than it may
      float D = min(sf.b * 4.0 * min(1.0, (1600.0 - d2) * (1.0 / 896.0)), float(PAR_STEPS - 2) * vn / max(abs(dd.x) + abs(dd.y), 1e-3));
      // the face's axes u and v: their world axes (bits 0-1) and signs (bit 2), as faceAxes has them
      uint ku = mn.x != 0 ? 6u : 0u, kv = mn.y != 0 ? 6u : 3u;
      uvec2 c = (uvec2(rc) >> uvec2(ku, kv)) & 7u;
      // the texel along them in its voxel, as modelTexel and faceUV have it (along a negated axis it counts down)
      ivec3 w = lt + uChunkTexel;
      uvec2 gw = uvec2(w[int(c.x & 3u)], w[int(c.y & 3u)]), neg = c >> 2u;
      ivec2 g = ivec2(((gw ^ (0u - neg)) + neg) & 15u);
      gParM = gParRk == 2 ? gridSize(tdef(pt, 1).x) - 1u : (gParRk == 4 ? 15u : 3u);
      gParRows = gParRk == 3 && mn.x == 0;
      gParJoin = 0u;
      if (gParRk == 4 && connKind() == 2u) {
        // connected panels: the sides that join, from gConn's (along the world's u and v of the face, as connNear: z
        // and y on x faces, x and z on y faces, x and y on z faces)
        uint wu = ax == 0 ? 2u : 0u;
        uvec4 s = uvec4(connSides(c.x, wu), connSides(c.y, wu));
        gParJoin = ((gConn & s.x) != 0u ? 1u : 0u) | ((gConn & s.y) != 0u ? 2u : 0u) | ((gConn & s.z) != 0u ? 4u : 0u) |
                   ((gConn & s.w) != 0u ? 8u : 0u);
      }
      // (the axes kept through the march as one value, as pk has them: kept as they were, as faceAxes worked them
      // out, they held several registers all through it)
      uint pc = (c.x << 25u) | (c.y << 28u);
      ivec2 mv;
      pk = parMarch(g, fract(vec2(dot(q, tu), dot(q, tv))), dd, vn, D, mv);
      if (pk != 0u) {
        pk |= pc;
        lt += faceMove(mv, (uvec2(pk) >> uvec2(25u, 28u)) & 7u);
      }
    }
  }
#endif
  if (connKind() == 1u) {
    // in a square of logs: the quad's place in it and the texel's in the quad
    ivec2 ct = clamp(ivec2(floor(vCells * 16.0)), ivec2(0), ivec2(int(vW), int(vH)) * 16 - 1) + ivec2(uvec2(gConn, gConn >> 3u) & 7u) * 16;
    gConnPos = (vec2(ct) + 0.5) * (1.0 / 16.0);
    ivec2 o = ct >> 4;
    gConnCell = uvec3(((lt + uChunkTexel) >> 4) - (ax == 0 ? ivec3(0, o.y, o.x) : (ax == 1 ? ivec3(o.x, 0, o.y) : ivec3(o.x, o.y, 0))));
  }
  uvec3 wt = uvec3(lt + uChunkTexel);
  vec3 wp = vec3(wt - uvec3(OFS)) / 16.0;
  vec3 emis;
  vec4 c = materialColor(mrow, modelTexel(lt + uChunkTexel - ivec3(int(OFS)), rc), mn, wt, vN, vLocal, wp, emis);
#ifdef TRI_SHADE
  c.rgb *= vShade;
#endif
#if RELIEF >= 2
  if (pk != 0u) gHeight = min(gHeight, float((pk >> 21u) & 15u) * (1.0 / 15.0));  // down in a joint, on a box's side or on its floor
#endif
#ifndef WORLD_OPAQUE
  if (uPass == 1 && c.a < 0.5) discard;
#endif
  if (uPass == 0) c.a = 1.0;
  // what the light falls on: the face's axis for block faces; a model triangle's own normal (nG, as its light texel
  // was traced with) and the smooth surface's (nS: a curved surface made of many flat triangles shades as one)
#ifdef TRI_SHADE
  vec3 nG = normalize(vFN), nS = normalize(vSN);
#else
  vec3 nG = nf, nS = nf;
#endif
  vec3 L;
  vec2 vis = vec2(1.0);  // where the texel sees the sun and the sky (0..1)
#if RELIEF >= 1
  uint dirIdx = 0u;  // the face's texel of where its light comes from besides the sun (see dirTexel in lighting.cpp)
#endif
  if (uFlatLight > 0.0) {
    L = vec3(0.55 + 0.45 * max(0.0, dot(nS, normalize(uFlatDir)))) * uFlatLight;
  }
#ifdef TRI_SHADE
  else if (uLodLight == 0) {
    L = vTL;
    vis = vTV;
#if RELIEF >= 1
    if (uDirBase != 0u) dirIdx = uDirBase + vLight;
#endif
  }
#endif
  else {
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
      vis = sv;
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
#if RELIEF >= 1
      vec2 v0, v1, v2, v3;
      vec3 l0 = lightCorner(c, det, v0), l1 = lightCorner(c + 1u, det, v1), l2 = lightCorner(c + M, det, v2), l3 = lightCorner(c + M + 1u, det, v3);
      L = mix(mix(l0, l1, w.x), mix(l2, l3, w.x), w.y) * 64.0;
      vis = mix(mix(v0, v1, w.x), mix(v2, v3, w.x), w.y) * (1.0 / 15.0);
      if (uDirBase != 0u) dirIdx = uDirBase + idx;
#else
      L = mix(mix(lightTexel(c, det), lightTexel(c + 1u, det), w.x), mix(lightTexel(c + M, det), lightTexel(c + M + 1u, det), w.x), w.y) * 64.0;
#endif
    }
  }
#if RELIEF == 0
  if (uDynN > 0 && uFlatLight <= 0.0) {
    vec3 n = bodyTurn(nS);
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
#endif
#if TEX_DEBUG > 0
  vec3 dv = TEX_DEBUG == 1 ? c.rgb : TEX_DEBUG == 2 ? vec3(gRough) : TEX_DEBUG == 3 ? vec3(gMetal) : TEX_DEBUG == 4 ? vec3(gHeight)
          : normalize(vec3(-gSlope * gDepth, 1.0)) * 0.5 + 0.5;
  oColor = vec4(dv, uGhost > 0.0 ? c.a * uGhost : c.a);
  return;
#endif
  vec3 lin = c.rgb * c.rgb, col;
  float alpha = uGhost > 0.0 ? c.a * uGhost : c.a;
  float dist = length(vView);  // (for the fog: here, so that vView need not be kept through the light below)
#if RELIEF >= 1
  // Physically based light (Shaded and Parallax). The light atlas holds the light reaching each place and how much
  // of the sun and of the sky it sees. The sun's share is taken out and falls again on the texel's own normal, and
  // the surface reflects the sun, the moving lights and the sky by its roughness, metalness and index of refraction
  // (or a thin film's interference) with energy conserved. Nothing is made up: a highlight shows only where the sun
  // or a light reaches, the sky only where it is in view, and shadowed or covered places reflect their surroundings.
  {
    // the texel's normal: its slope tilts the face's (along faceUV's model axes, see faceAxes)
    vec3 tu, tv;
    faceAxes(mn, rc, tu, tv);
    // where a pixel covers several texels their slopes average out: the surface looks flatter, and rougher by
    // what was lost (the texture's own slope spread)
    float far = smoothstep(0.4, 1.6, tpp);
    vec2 tl = gSlope * (gDepth * (1.0 - far));
    vec3 N0 = normalize(nS - tl.x * tu - tl.y * tv);
#if RELIEF >= 2
    // a box's side that the view's ray met (see parMarch): square to the face
    uint pside = pk & 7u;
    if (pside != 0u) N0 = normalize(mix(pside == 1u ? -tu : (pside == 2u ? tu : (pside == 3u ? -tv : tv)), nf, far));
#endif
    // the bottom of a crevice sees less of what lights it
    float ao = 1.0 - (1.0 - gHeight) * min(0.5, gDepth * 0.14);
    if (uFlatLight > 0.0) {
      col = lin * (uFlatLight * ao * (0.55 + 0.45 * max(0.0, dot(N0, normalize(uFlatDir)))) + emis);  // icons: lit from one side
    } else {
      // (where the pixel is, from the eye, is -V x dist below: so that vView, vLocal are not kept through the light
      // as well; Mali spills registers to memory past its limit)
      vec3 nW = bodyTurn(nG), N = bodyTurn(N0), V = -normalize(vView);
#ifdef WORLD_OPAQUE
      const float front = 1.0;  // (back faces are culled)
#else
      float front = dot(nW, V) > 0.0 ? 1.0 : 0.0;  // (a liquid's surface seen from below: its light only)
#endif
      float NoV = max(dot(N, V), 1e-4);
      // reflectance at normal incidence: a dielectric's from its index of refraction; a metal's is its colour
      float f0 = (gIor - 1.0) / (gIor + 1.0);
      vec3 F0 = mix(vec3(f0 * f0), lin, gMetal);
      float r = max(gRough, 0.03), a2 = min(1.0, r * r * r * r + far * min(0.5, 0.06 * gDepth * gDepth));
      r = sqrt(sqrt(a2));
      bool film = gFilm > 0.0;
      vec3 Fn = F0;
      if (film) Fn = filmF(NoV, F0);
      float sch = film ? 0.0 : 1.0;
      // what the rest of the world gives the reflection (split sum: Karis's fit of its scale and bias by roughness
      // and angle; a film's reflectance at the view's angle)
      vec4 rr = r * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
      vec2 AB = vec2(-1.04, 1.04) * (min(rr.x * rr.x, exp2(-9.28 * NoV)) * rr.x + rr.y) + rr.zw;
      vec3 Fv = (Fn * AB.x + (film ? Fn : vec3(1.0)) * AB.y) * front;
      // see-through surfaces (glass, water, ice) let through only what they neither scatter nor reflect: they cover a1
      // of what is behind, and what they scatter (alpha of it) and reflect shows by 1 / a1
#ifdef WORLD_OPAQUE
      const float a1 = 1.0, kt = 1.0;  // (drawn in the opaque pass only: nothing shows through. Constants here leave
                                       // registers free for the light below: Mali spills past its limit)
#else
      float a1 = 1.0, kt = 1.0;
      if (uPass == 2 && alpha < 1.0) {
        a1 = max(1.0 - (1.0 - alpha) * (1.0 - dot(Fv, vec3(0.3, 0.59, 0.11))), 1e-3);
        kt = alpha;
        alpha = a1;
      }
#endif
      // Each light in turn adds what falls on the texel times kd (what the surface does not reflect goes in: a
      // dielectric scatters it back in its colour, a metal absorbs it), and its highlight times ks. (Added to the
      // colour as they come, so that little is held at once: Mali spills registers to memory past its limit.)
      vec3 kd = lin * ((1.0 - gMetal) * kt / a1) * (1.0 - Fv);
      float ks = front / a1;
#if REFLECT > 0
      col = lin * emis;  // (the glow; what the rest of the world gives the reflection is added with the march below)
#else
      float hz;
      vec3 env = envLight(N, V, nW, NoV, r, vis.y, L, hz);
      col = Fv * (hz * hz / a1) * env + lin * emis;  // (and the glow)
#endif
      float aoS = 0.5 + 0.5 * ao;
      // The sun's light as the atlas has it here (shadowed, tinted by glass on the way) on a surface square to it.
      // The rest is the sky's, light bounced off things and lamps'.
      float cF = max(0.0, dot(nW, uSunDir)), cN = max(0.0, dot(N, uSunDir));
      vec3 sun = min(uSunCol * (vis.x * cF), L) / max(cF, 1e-3);
      vec3 rest = L - sun * cF;
      sun *= aoS;
      // Where the rest comes from, as the path tracer found (see dirTexel in lighting.cpp); fr: what it gives per unit.
      // Not known (yet), and with lamps: the sky's light, which comes from above more than from the sides. The sky's
      // and bounced light: by its mean direction, a texel tilted toward where most of it comes from gets more. Lamps:
      // their share of it falls on the texel's own normal from their middle, as the sun's does (lf per unit).
      float fr = mix(1.0, (0.65 + 0.35 * N.y) / (0.65 + 0.35 * nW.y), vis.y) * ao, share = 0.0, lf = 0.0;
      // Placed lamps: hk of the rest is their light on a surface square to them, from ld, and hw how much their size
      // widens the highlight (a lamp is about a voxel across, so the nearer it is the more). They give a highlight of
      // their own beside the sun's, as moving lights do. Down in the relief, the boxes around shade the brighter of
      // the sun and the lamps as they light the face (lp: the lamps).
      float hk = 0.0, hw = 0.0, lp = 0.0;
      vec3 ld = uSunDir;
      if (dirIdx != 0u) {
        vec4 ldir = texelFetch(uLight, ivec2(int(dirIdx & 1023u), int(dirIdx >> 10u)), 0);
        float da = floor(ldir.a * 255.0 + 0.5);
        if (da >= 128.0) {
          share = (da - 128.0) * (1.0 / 127.0);
          // (to the lamps' middle, given in the chunk's frame: a chunk that has it is not turned; see V for why not
          // from vLocal or vView)
          vec3 lampV = (floor(ldir.rgb * 255.0 + 0.5) - 96.0) * 0.5 + (uChunkOffset - uCamRel) + V * dist;
          float lampD2 = max(dot(lampV, lampV), 1e-3);
          ld = lampV * inversesqrt(lampD2);
          float lampC = max(dot(nW, ld), 0.0);
          lf = min((max(dot(N, ld), 0.0) + 0.1) / (lampC + 0.1), 3.0) * aoS;
          hk = share * aoS / max(lampC, 0.2);
          hw = 0.25 / (0.25 + lampD2);
          if (share * dot(rest, vec3(0.3, 0.59, 0.11)) * aoS > dot(sun, vec3(0.3, 0.59, 0.11)) * cF) lp = 1.0;
        } else if (da > 0.0) {
          vec3 gm = ldir.rgb * 2.0 - 1.0;
          fr = (1.0 + dot(N, gm)) / max(1.0 + dot(nW, gm), 0.1) * ao;
        }
      }
#if RELIEF >= 2
      float sh = parShade(pk, lp > 0.0 ? ld : uSunDir, nW);  // (down in the relief: the boxes around may shade it)
#else
      float sh = 1.0;
#endif
      float shS = mix(sh, 1.0, lp), shL = mix(1.0, sh, lp);
      cN *= shS;
      lf *= shL;
      col += kd * (sun * cN + rest * mix(fr, lf, share));
      // the sun's highlight (its disc, as the sky draws it, widens it)
      vec3 hl = sun * shS;
      if (dot(hl, hl) > 0.0) col += hl * (specular(N, V, uSunDir, NoV, min(1.0, a2 + 7.5e-4), Fn, sch) * ks);
      // moving lights: their light on the texel's normal (the index is masked so that compilers do not unroll the
      // loop eight times over)
      float bw = 0.0; int bi = 0;
      for (int i = 0; i < uDynN; i++) {
        int k = i & 7;
        vec3 v = uDynPos[k].xyz + V * dist;
        float d2 = dot(v, v), r2 = uDynPos[k].w * uDynPos[k].w;
        float cs = dot(N, v) * inversesqrt(max(d2, 1e-4));
        if (d2 >= r2 || cs <= 0.0) continue;
        float fall = 1.0 - d2 / r2;
        vec3 E = uDynCol[k] * (cs * 9.0 / (1.0 + d2) * fall * fall);
        col += kd * E;
        float w = dot(E, vec3(0.3, 0.59, 0.11));
        if (w > bw) { bw = w; bi = k; }
      }
      // the second highlight: the placed lamps', or the brightest moving light's where that lights the texel more
      // (exact for one light, the usual case; its size widens it). The lamps' colour is the rest's where they give
      // most of it; where they give less, the rest is mostly the sky's (blue by day), so theirs is taken as white.
      float rl = dot(rest, vec3(0.3, 0.59, 0.11));
      hl = mix(vec3(rl), rest, share) * (hk * shL);
      if (bw > rl * share * lf) {
        vec3 v = uDynPos[bi].xyz + V * dist;
        float d2 = dot(v, v), r2 = uDynPos[bi].w * uDynPos[bi].w, fall = 1.0 - d2 / r2;
        hl = uDynCol[bi] * (9.0 / (1.0 + d2) * fall * fall);
        ld = v * inversesqrt(d2);
        hw = 0.01 / (0.01 + d2);
      }
      if (dot(hl, hl) > 0.0) col += hl * (specular(N, V, ld, NoV, min(1.0, a2 + hw), Fn, sch) * ks);
#if REFLECT > 0
      float hz;
      // (r again, from a2 another way than above, so that the compiler does not keep r through the light)
      vec3 env = envLight(N, V, nW, NoV, pow(a2, 0.25), vis.y, L, hz), ke = Fv * (hz * hz / a1);
      col += ke * env;
      // A smooth surface sees the world itself: its reflected ray followed through the blocks around the camera,
      // to the block it meets (as that block is lit) or out to the open sky, in place of the average above. A
      // rougher material blurs it back toward that average (its lobe is wider than a block), and past a roughness
      // of 0.5 only the average is left. (By the material's own roughness: far away, where its normals average
      // out, the lobe widens but still looks the same way, and a block there is narrower than it anyway.)
      // The ray leaves by a quarter of the texel's tilt: texels are facets of a surface that is smooth on the whole
      // (waves, polish), and a facet's full tilt would scatter rays all over. It stays above the surface.
      // (Last, so that little else is held while it runs: what it adds to or takes from the light is worked out
      // before it, and the sky it may see after.)
      float wr = 1.0 - smoothstep(0.25, 0.5, gRough);
      if (wr > 0.0 && front > 0.0 && uLodLight == 0 && uVoxSteps > 0) {
        float rg = max(gRough, 0.03);
        vec3 Nt = normalize(nW * 3.0 + N), Rt = reflect(-V, Nt);
        Rt = normalize(mix(Nt, Rt, (1.0 - rg) * (sqrt(1.0 - rg) + rg)));
        Rt += nW * max(0.0, 0.03 - dot(Rt, nW));  // (the march needs no unit length)
        vec4 h = traceWorld(uVoxFrac - V * dist + nW * 0.01, Rt, L);
        // out of the copy, going up: the open sky
        if (h.a < 0.0 && Rt.y > 0.0) h = vec4(mix(uHorizon, uZenith, sqrt(Rt.y / length(Rt))), 1.0);
        if (h.a > 0.0) col += ke * (wr * (h.rgb - env));
      }
#endif
    }
  }
#else
  col = lin * (L + emis);
#endif
  col = toneMap(col * uExposure);
  float fog = clamp((dist - uFogStart) / max(1.0, uFogEnd - uFogStart), 0.0, 1.0);
  col = mix(col, uFogColor, fog * fog);
  // a ghost says what will happen by its pattern, never by a colour (the commands own the colours); uTime stands
  // still with Reduce motion. In the ghost's own voxels, so the pattern goes with it. Only in the ghost's programs
  // (GHOST): in the world's, its code alone made Mali spill registers that every world pixel paid for.
#ifdef GHOST
  if (uGhost > 0.0 && uGhostKind > 0) {
    vec3 gq = vLocal;
    if (uGhostKind == 1) {  // place: a soft band of light rising through it
      float b = fract(gq.y * 0.25 - uTime * 0.35) - 0.5;
      float g = exp(-b * b * 40.0);
      col = mix(col, vec3(1.0), 0.3 * g);
      alpha = min(1.0, alpha * (0.8 + 0.4 * g));
    } else if (uGhostKind == 2) {  // break: slow diagonal stripes sliding across
      float s = fract((gq.x + gq.y + gq.z) * 0.3 - uTime * 0.2);
      float on = smoothstep(0.46, 0.5, s) - smoothstep(0.96, 1.0, s);
      col = mix(col, col * 0.2, 0.65 * on);
      alpha *= mix(0.4, 1.0, on);
    } else {  // stamp: breathing gently
      float br = 0.5 + 0.5 * sin(uTime * 2.0);
      col = mix(col, vec3(1.0), 0.14 * br);
      alpha *= 0.7 + 0.3 * br;
    }
  }
#endif
  oColor = vec4(col, alpha);
}
)";

std::string worldQuadVS() { return rotTable() + kPackVS + kStripVS + kQuadVS; }
std::string lodVS() { return rotTable() + kPackVS + kStripVS + kLodRunsVS + kLodVS; }
std::string lodFlatVS(bool reflect, const float a2[4], float shareStep, bool card) {
  // (the roughness of each gloss class in a vec4, not an array: an array indexed by a variable is a read from memory
  // on Mali)
  char b[200];
  snprintf(b, sizeof b, "#define LOD_SPEC %d\n#define LOD_SHARE_STEP %.4f\nconst vec4 LOD_A2 = vec4(%.4f, %.4f, %.4f, %.4f);\n", reflect ? 1 : 0,
           shareStep, a2[0], a2[1], a2[2], a2[3]);
  return std::string(card ? "#define LOD_CARD 1\n" : "") + b + kStripVS + kLodRunsVS + kLodFlatVS;
}
std::string lodFlatFS(bool clip, int debug, bool card) {
  std::string d = clip ? "#define LOD_CLIP 1\n" : "";
  if (card) d += "#define LOD_CARD 1\n";
  d += "#define TEX_DEBUG " + std::to_string(debug) + "\n";
  return d + kToneMap + kLodFlatFS;
}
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
  return c + kToneMap;
}
std::string worldFS(bool opaque, int relief, int debug, bool reflect) {
  std::string d = opaque ? "#define WORLD_OPAQUE 1\n" : "";
  if (relief > 0) d += "#define RELIEF " + std::to_string(relief) + "\n";
  if (relief > 0 && reflect) d += "#define REFLECT 1\n";
  if (debug > 0) d += "#define TEX_DEBUG " + std::to_string(debug) + "\n";
  return d + common() + kWorldFS;
}
std::string worldCommon() { return common(); }

// Average colour of every texture as the world draws it: one pixel per texel, texture uTex0 + y / 64, four
// faces side by side (top, +x side, +z side, bottom), each 64 x 64 texels taken every third texel over 12 x 12
// blocks, so every position inside a block is seen equally often and noise patterns are seen at many places.
static const char* kMeasureFS = R"(
uniform int uTex0;
uniform int uGlowPass;  // 1: the colour times the pattern's glow at each texel (gGlow), / 4; 2: the colour as shaded;
                        // 3: no colour, but how the texel reflects from far away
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
  if (uGlowPass == 1) oColor.rgb = sqrt(min(oColor.rgb * oColor.rgb * (gGlow * 0.25), vec3(1.0)));
  // as the world shader shades the texel where no sun reaches (with surface depth: see ao there): darker down in its
  // crevices
  if (uGlowPass == 2) oColor.rgb *= sqrt(1.0 - (1.0 - gHeight) * min(0.5, gDepth * 0.14));
  // how the world shader has the texel reflect where a pixel covers many texels (its far end): the width of its
  // highlight (a2: by the roughness, and by the slopes of the relief that average out there), and whether it is metal
  // (as roots: what reads this squares it, as it does colours)
  if (uGlowPass == 3) {
    float r = max(gRough, 0.03);
    oColor.rgb = sqrt(vec3(min(1.0, r * r * r * r + min(0.5, 0.06 * gDepth * gDepth)), clamp(gMetal, 0.0, 1.0), 0.0));
  }
}
)";
std::string measureFS() { return common() + kMeasureFS; }
