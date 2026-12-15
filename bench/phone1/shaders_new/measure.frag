#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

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

vec4 modPattern(int pat, int t, uvec3 p, ivec3 n, vec3 lp, float r, vec4 prm, uint s, uint fu, uint fv, uint fd){
  vec4 c = vec4(1.0, 0.0, 1.0, 1.0);
  if (pat == 32) {
    uint lx = fu & 15u, ly = fv & 15u;
    // read the same way from every side: faces whose u runs right-to-left as seen from outside are flipped
    if (n.z < 0 || n.x > 0) lx = 15u - lx;
    if (n.y > 0) ly = 15u - ly;
    uvec3 face = uvec3(fu >> 4, fv >> 4, fd * 6u + uint(n.x + 2 * n.y + 3 * n.z + 3));
    float ph = float(hsh3(face, s + 11u) & 1023u) / 1024.0;  // this face's own pace
    // dark anodized metal (its colour is the oxide's, not a bare metal's), brushed: fine streaks along the face
    float streak = hf(uvec3(fv, fd, fu >> 3), s) * 0.5 + hf(uvec3(fv, fd, 7u), s + 3u) * 0.3 + r * 0.2;
    c = mix(tdef(t, 2), tdef(t, 3), streak * 0.7);
    gGlow = 0.0;
    // the panel's rim bevelled (the slope in the face's own u and v; lx and ly may run the other way)
    uint eu = fu & 15u, ev = fv & 15u;
    float su = (n.z < 0 || n.x > 0) ? -1.0 : 1.0, sv = n.y > 0 ? -1.0 : 1.0;
    if (eu == 0u || eu == 15u || ev == 0u || ev == 15u) {
      gHeight = 0.65;
      gSlope = vec2(eu == 0u ? 0.5 : (eu == 15u ? -0.5 : 0.0), ev == 0u ? 0.5 : (ev == 15u ? -0.5 : 0.0));
    }
    else if ((lx == 1u || lx == 14u) && (ly == 1u || ly == 14u)) { c = vec4(0.75, 0.76, 0.77, 1.0); gMetal = 1.0; gRough = 0.3; }  // steel rivets
    else if (lx >= 2u && lx <= 13u && ly >= 2u && ly <= 8u) {
      // the screen, set into the panel: a dark glass down inside a frame whose walls slope into it
      if (lx == 2u || lx == 13u || ly == 2u || ly == 8u) {
        c = mix(tdef(t, 3), tdef(t, 4), 0.3);
        gHeight = 0.8;
        gSlope = vec2((lx == 2u ? -0.5 : (lx == 13u ? 0.5 : 0.0)) * su, (ly == 2u ? -0.5 : (ly == 8u ? 0.5 : 0.0)) * sv);
      } else {
        gHeight = 0.55; gMetal = 0.0; gRough = 0.1;
        c = mix(tdef(t, 4) * 0.55, tdef(t, 5), 0.06 + r * 0.03);
        gGlow = 0.06;
        // a scanline rolls down the screen every 4 s
        float scan = 7.0 - fract(uTime * 0.25 + ph) * 6.0;
        float sd = abs(float(ly) - scan);
        if (sd < 1.0) { c = mix(c, tdef(t, 5), 0.1 * (1.0 - sd)); gGlow = 0.06 + 0.2 * (1.0 - sd); }
        int x = int(lx) - 4, y = int(ly) - 5;  // the chevron's tip at (6, 5)
        bool chevron = x >= 0 && x <= 2 && abs(y) == 2 - x;
        bool cursor = ly == 3u && lx >= 8u && lx <= 11u && fract(uTime * 0.9 + ph) < 0.6;
        if (chevron || cursor) {
          float pulse = chevron ? 0.8 + 0.2 * (0.5 + 0.5 * sin((uTime + ph * 2.0) * 3.14159265)) : 1.0;
          c = tdef(t, 5) * (0.92 + r * 0.08) * pulse;
          gGlow = pulse;
        }
      }
    } else if (lx >= 2u && lx <= 13u && ly >= 10u && ly <= 13u) {
      // circuit traces between nodes two texels apart, different on every face; a trace's lone end is a pad
      uint i = (lx - 2u) / 2u, j = (ly - 10u) / 2u;
      bool nx = ((lx - 2u) & 1u) == 0u, ny = ((ly - 10u) & 1u) == 0u;
      #define EDGE_R(a, b) (a < 5u && hsh3(uvec3(a, b, 1u) + face * 16u, s) % 3u != 0u)
      #define EDGE_U(a, b) (b < 1u && hsh3(uvec3(a, b, 2u) + face * 16u, s) % 4u == 0u)
      bool on = false, pad = false;
      if (nx && ny) {
        int k = int(EDGE_R(i, j)) + int(EDGE_U(i, j)) + int(i > 0u && EDGE_R(i - 1u, j)) + int(j > 0u && EDGE_U(i, j - 1u));
        on = k > 0; pad = k == 1;
      } else if (ny) on = EDGE_R(i, j);
      else if (nx) on = EDGE_U(i, j);
      #undef EDGE_R
      #undef EDGE_U
      if (pad) {  // an LED: dim, lit now and then (each at its own pace)
        c = mix(tdef(t, 3), tdef(t, 5), 0.3) * 1.2;
        if (fract(uTime * 0.25 + hf(uvec3(lx, ly, 9u) + face, s)) < 0.15) { c = tdef(t, 5) * 1.1; gGlow = 1.0; }
      } else if (on) {  // engraved
        c = mix(tdef(t, 4), c, 0.25); gHeight = 0.6;
      }
      if (on) {  // signal running along the traces, left to right
        float q = fract(uTime * 0.5 - (float(lx) + float(ly - 10u) * 3.0) / 16.0 + ph);
        if (q < 0.12) { float k = 1.0 - q / 0.12; c = mix(c, tdef(t, 5), 0.8 * k); gGlow = max(gGlow, 0.7 * k); }
      }
    }
    c.a = 1.0;

  }
  if (pat == 33) {
    // a bundle of paper-wrapped sticks along model Y, 4 texels thick (round: each curves away to its sides), tied
    // with a band (c3) in the middle of each voxel; on the ends, the sticks' cut faces
    if (n.y == 0) {
      uint x = fu & 3u, st = fu >> 2u;
      gHeight = x == 0u || x == 3u ? 0.6 : 1.0;
      gSlope = vec2(x == 0u ? 0.7 : (x == 1u ? 0.25 : (x == 2u ? -0.25 : -0.7)), 0.0);
      float paper = vn(p, 3u, s) * 0.18 + r * 0.08;
      c = ramp(t, clamp(0.3 + paper, 0.0, 0.66));
      uint ly = p.y & 15u;
      if (ly >= 6u && ly <= 9u) c = tdef(t, 5) * (0.88 + 0.12 * float((fu + p.y) & 1u));
      uint off = hsh3(uvec3(st, fd, 3u), s) & 31u;
      if (((p.y + off) & 31u) == 0u) { c *= 0.6; gHeight = 0.0; }  // where one stick ends and the next begins
    } else {
      uint cx = fu & 3u, cz = fv & 3u;
      vec2 d = vec2(float(cx) - 1.5, float(cz) - 1.5);
      float r2 = dot(d, d);
      gSlope = -d * 0.3;
      if (r2 > 4.0) { c = tdef(t, 2) * 0.5; gHeight = 0.0; gSlope = vec2(0.0); }
      else if (r2 > 1.0) { c = ramp(t, 0.42 + r * 0.2); gHeight = 0.8; }
      else {
        c = mix(tdef(t, 5), vec4(0.92, 0.9, 0.85, 1.0), 0.45) * (0.85 + r * 0.15);
        if (hf(uvec3(fu / 4u, fv / 4u, fd), s) > 0.82) c = vec4(0.08, 0.07, 0.06, 1.0);  // a cap with its fuse
      }
    }
    c.a = 1.0;

  }
  if (pat == 34) {
    // warning paint: the radiation trefoil stamped once per voxel face in a staggered grid. Along each row a logo,
    // then a gap; the rows above and below are shifted by one, so their logos sit over this row's gaps. Black on
    // yellow (upright on the sides), the paint a little uneven.
    c = mix(tdef(t, 2), tdef(t, 3), vn(p, 4u, s) * 0.55 + r * 0.25);
    if ((((fu >> 4) + (fv >> 4)) & 1u) == 0u) {
      // from the logo's centre, in texels (half a texel above the face's: the two upper blades reach less far up
      // than the lower one reaches down)
      vec2 q = vec2(float(fu & 15u), float(fv & 15u)) + vec2(0.5 - 8.0, 0.5 - 8.5);
      float d = length(q);
      // a dot in the middle and, past a ring of yellow, three blades 60 degrees wide: one pointing down and two up
      // at either side (the angle from |x|, so both sides come out the same texel for texel)
      bool blade = d > 3.0 && d < 7.5 && mod(atan(q.y, abs(q.x)), 2.0943951) < 1.0471976;
      if (d < 1.8 || blade) c = mix(tdef(t, 4), tdef(t, 5), r * 0.6);
    }
    gSlope = grain2(uint(r * 16777216.0), 0.1);  // the paint's brushed surface
    c.a = 1.0;

  }
  if (pat == 35) {
    // charred blocks about 3.5 texels across (cells4) split by deep cracks (c3), bevelled, each its own shade
    // between c0 and c1; the bevels, glassy where the wood burned through, give charcoal its silvery sheen by
    // reflection (the texture's index of refraction is graphite-like)
    vec4 w = cells4(fu, fv, fd >> 4u, 0.2857, s);
    c = mix(tdef(t, 2), tdef(t, 3), w.w * 0.6 + r * 0.3);
    if (w.z < 0.13) { c = tdef(t, 5); gHeight = 0.0; gRough = 0.95; }
    else if (w.z < 0.32) { gHeight = 0.65; gSlope = normalize(w.xy + 1e-4) * -0.5; gRough = 0.35; }
    c.a = 1.0;

  }
  if (pat == 36) {
    uint lu = fu & 15u, lv = fv & 15u;
    vec2 ctr = vec2(7.5) + (vec2(cellRand(p >> 4u, s), cellRand(p >> 4u, s + 1u)) - 0.5) * 4.0;  // off centre a little
    vec2 d = vec2(float(lu), float(lv)) - ctr;
    float m = max(abs(d.x), abs(d.y));
    float k = floor(m * 0.5 + 0.25);  // the terrace, 0 in the hollow
    c = mix(tdef(t, 2), tdef(t, 3), r * 0.6 + k * 0.08);
    gHeight = clamp(0.25 + k * 0.17, 0.0, 1.0);
    if (fract(m * 0.5 + 0.25) < 0.5 && k > 0.0) {
      // the riser up to the next terrace out, facing into the hollow
      c = tdef(t, 5);
      gSlope = abs(d.x) > abs(d.y) ? vec2(sign(d.x) * 0.6, 0.0) : vec2(0.0, sign(d.y) * 0.6);
    }
    gFilm *= 0.4 + k * 0.22 + vn(p, 9u, s + 2u) * 0.35;
    c.a = 1.0;

  }
  return c;
}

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
