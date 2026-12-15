#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

uniform vec4 uColor; out vec4 oColor;
void main(){ oColor = uColor; }
