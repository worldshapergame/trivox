#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

layout(location=0) in vec2 aPos;
layout(location=1) in vec2 aUV;
layout(location=2) in vec4 aCol;
layout(location=3) in float aLayer;
uniform vec2 uScreen;
uniform vec2 uOrigin;
out vec2 vUV; out vec4 vCol; out float vLayer;
void main(){
  vUV = aUV; vCol = aCol; vLayer = aLayer;
  vec2 p = aPos + uOrigin;
  gl_Position = vec4(p.x / uScreen.x * 2.0 - 1.0, 1.0 - p.y / uScreen.y * 2.0, 0.0, 1.0);
}
