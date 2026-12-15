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
