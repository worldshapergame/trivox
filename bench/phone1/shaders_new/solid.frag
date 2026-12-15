#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

in vec3 vN; in vec4 vC; in float vDist;
uniform vec3 uSunDir; uniform vec3 uSun; uniform vec3 uAmbient; uniform vec3 uFog; uniform float uFogEnd; uniform float uExposure;
out vec4 oColor;
void main(){
  vec3 n = normalize(vN);
  vec3 alb = vC.rgb * vC.rgb;
  vec3 light = uAmbient * (0.75 + 0.25 * n.y) + uSun * max(dot(n, uSunDir), 0.0);
  vec3 col = max(alb * light * uExposure, vec3(0.0));
  col = sqrt(col / max(1.0, max(col.r, max(col.g, col.b))));
  float f = clamp(vDist / max(uFogEnd, 1.0), 0.0, 1.0);
  oColor = vec4(mix(col, uFog, f * f), 1.0);
}
