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
