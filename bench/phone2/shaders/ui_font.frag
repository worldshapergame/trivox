#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

in vec2 vUV; in vec4 vCol; in float vLayer;
uniform sampler2D uTex;
out vec4 oColor;
void main(){ vec4 t = texture(uTex, vUV); oColor = t * vCol; if (oColor.a < 0.004) discard; }
