#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

layout(location=0) in vec3 aCorner;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 iPosSize;
layout(location=3) in vec4 iColor;
layout(location=4) in vec4 iQ;
uniform mat4 uViewProj; uniform vec3 uRight; uniform vec3 uUp; uniform int uCube;
out vec4 vC; out vec2 vUV; out float vDist; out float vShade; out vec2 vShape;
vec3 qrot(vec4 q, vec3 v){ return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main(){
  vec3 p;
  if (uCube == 1) {
    p = iPosSize.xyz + qrot(iQ, aCorner * iPosSize.w);
    vec3 n = qrot(iQ, aNormal);
    vShade = 0.72 + 0.28 * n.y + 0.08 * n.x;
    vUV = vec2(0.0); vShape = vec2(0.0);
  } else {
    float a = iQ.x, c = cos(a), s = sin(a);
    vec2 k = aCorner.xy;
    vec2 r = vec2(c * k.x - s * k.y, s * k.x + c * k.y);
    // (iQ.w squashes it upright: dust lying low)
    p = iPosSize.xyz + (uRight * r.x + uUp * (r.y * iQ.w)) * iPosSize.w;
    vUV = k; vShade = 1.0; vShape = iQ.yz;
  }
  gl_Position = uViewProj * vec4(p, 1.0);
  vC = iColor; vDist = length(p);
}
