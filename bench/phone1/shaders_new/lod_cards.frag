#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;
#define LOD_CLIP 1
#define LOD_CARD 1
#define TEX_DEBUG 0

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
