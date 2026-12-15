#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

in vec2 vNdc;
uniform mat4 uInvViewProj;
uniform vec3 uZenith; uniform vec3 uHorizon; uniform vec3 uSunDir; uniform vec3 uMoonDir; uniform float uMoonBright; uniform float uDaylight;
uniform float uTime; uniform float uExposure;
out vec4 oColor;
uint hsh(uint x){ x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
void main(){
  vec4 a = uInvViewProj * vec4(vNdc, -1.0, 1.0), b = uInvViewProj * vec4(vNdc, 1.0, 1.0);
  vec3 d = normalize(b.xyz / b.w - a.xyz / a.w);
  float h = clamp(d.y, 0.0, 1.0);
  vec3 col = mix(uHorizon, uZenith, sqrt(h));
  if (d.y < 0.0) col = mix(uHorizon, uHorizon * 0.6, clamp(-d.y * 3.0, 0.0, 1.0));
  vec3 sd = normalize(uSunDir);
  float sunAmt = dot(d, sd);
  // the sun's disc and glow
  if (sunAmt > 0.9985 && sd.y > -0.05) col = vec3(1.0, 0.95, 0.8) * 1.6;
  col += vec3(1.0, 0.7, 0.4) * pow(max(0.0, sunAmt), 64.0) * 0.4 * uDaylight;
  // the moon: a pixelated sphere lit from the sun's side, which makes its phase (a pale disc by day)
  vec3 mf = normalize(uMoonDir);
  bool onMoon = false;
  if (dot(d, mf) > 0.995) {
    vec3 mr = normalize(cross(mf, abs(mf.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 mu = cross(mr, mf);
    vec2 g = floor(vec2(dot(d, mr), dot(d, mu)) / 0.046 * 7.0);
    vec2 q = (g + 0.5) / 7.0;
    float r2 = dot(q, q);
    if (r2 < 1.0) {
      onMoon = true;
      vec3 n = mr * q.x + mu * q.y - mf * sqrt(1.0 - r2);
      uint mh = hsh(uint(g.x + 16.0) * 31u + uint(g.y + 16.0) * 977u);
      vec3 mc = vec3(0.86, 0.87, 0.9) * (0.72 + 0.28 * float(mh & 3u) / 3.0);
      if (dot(n, sd) > 0.0) col = mix(mc * 0.32, mix(col, vec3(1.0), 0.45 * mc.x), uDaylight);
      else col = mix(col, col * 0.85, uDaylight);  // (the dark side hides the stars behind it)
    }
  }
  // stars, fewer where a bright moon lights the air
  if (uDaylight < 0.6 && d.y > 0.0 && !onMoon) {
    vec3 q = floor(d * 300.0);
    uint hh = hsh(uint(q.x + 512.0) * 73856093u ^ uint(q.y + 512.0) * 19349663u ^ uint(q.z + 512.0) * 83492791u);
    if ((hh & 1023u) < 2u) col += vec3(0.8) * (1.0 - uDaylight / 0.6) * (1.0 - 0.6 * uMoonBright) * (0.3 + 0.7 * float((hh >> 10) & 7u) / 7.0);
  }
  col = max(col * uExposure, vec3(0.0));
  oColor = vec4(sqrt(col / max(1.0, max(col.r, max(col.g, col.b)))), 1.0);
}
