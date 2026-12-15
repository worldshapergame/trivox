#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;
#define LOD_CARD 1
#define LOD_SPEC 1
#define LOD_SHARE_STEP 0.0500
const vec4 LOD_A2 = vec4(0.2000, 0.3700, 0.5700, 0.8700);

vec2 stripCorner(bool flipW){
  float b0 = float(uint(gl_VertexID) & 1u), b1 = float(uint(gl_VertexID) >> 1u);
  return flipW ? vec2(b1, b0) : vec2(b0, b1);
}

uniform uvec4 uRuns[16];
uint lodQuad(uint inst){
  int r = inst >= uRuns[7].z ? 8 : 0;
  if (inst >= uRuns[r + 3].z) r += 4;
  if (inst >= uRuns[r + 1].z) r += 2;
  if (inst >= uRuns[r].z) r += 1;
  return uRuns[r].x + (inst - uRuns[r].y);
}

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
