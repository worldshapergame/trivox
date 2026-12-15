#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aColor;
uniform mat4 uViewProj;
out vec3 vN; out vec4 vC; out float vDist;
void main(){ gl_Position = uViewProj * vec4(aPos, 1.0); vN = aNormal; vC = aColor; vDist = length(aPos); }
