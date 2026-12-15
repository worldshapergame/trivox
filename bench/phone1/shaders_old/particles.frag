#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

in vec4 vC; in vec2 vUV; in float vDist; in float vShade; in vec2 vShape;
uniform float uExposure; uniform vec3 uFog; uniform float uFogEnd; uniform int uCube; uniform int uAdd;
out vec4 oColor;
float h2(vec2 p){ return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vn2(vec2 p){ vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h2(i), h2(i + vec2(1.0, 0.0)), f.x), mix(h2(i + vec2(0.0, 1.0)), h2(i + vec2(1.0, 1.0)), f.x), f.y); }
void main(){
  float a = vC.a;
  float shade = vShade;
  if (uCube == 0) {
    float d = length(vUV);
    if (d >= 1.0) discard;
    float hard = vShape.x;
    // a ragged, billowing edge (two octaves of noise, a different puff for every seed)
    vec2 o = vec2(vShape.y * 7.31, vShape.y * 3.17);
    float n = vn2(vUV * 2.2 + o) * 0.65 + vn2(vUV * 4.7 + o.yx) * 0.35;
    float edge = mix(1.0 - d * d - (n - 0.5) * 0.9, 1.0 - pow(d, 6.0), hard);
    a *= clamp(edge * mix(1.6, 4.0, hard), 0.0, 1.0);
    if (a < 0.004) discard;
    shade = mix(0.78 + 0.44 * n - 0.25 * vUV.y * (1.0 - hard), 1.0, hard);  // lighter on top, darker below
  }
  vec3 col = max(vC.rgb * shade * uExposure, vec3(0.0));
  col = sqrt(col / max(1.0, max(col.r, max(col.g, col.b))));
  float f = clamp(vDist / max(uFogEnd, 1.0), 0.0, 1.0);
  if (uAdd == 1) oColor = vec4(col * a * (1.0 - f * f), 1.0);
  else oColor = vec4(mix(col, uFog, f * f), uCube == 1 ? 1.0 : a);
}
