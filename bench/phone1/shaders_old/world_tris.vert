#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;
const uint ROTC[24] = uint[24](136u,14u,396u,266u,172u,302u,424u,42u,133u,326u,385u,66u,161u,102u,421u,354u,84u,277u,336u,17u,112u,53u,372u,305u);

// a turned body's vertices and directions (uBodyQ: a quaternion; all zero is no turn)
#define bodyTurn(v) ((v) + 2.0 * cross(uBodyQ.xyz, cross(uBodyQ.xyz, (v)) + uBodyQ.w * (v)))
uint packFace(uint w, uint h, uint face, uint greedy, uint rot){
  return min(w, 63u) | (min(h, 63u) << 6u) | (face << 12u) | (greedy << 15u) | (ROTC[rot] << 16u);
}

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
