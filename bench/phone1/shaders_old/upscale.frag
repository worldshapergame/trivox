#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
precision mediump sampler2DArray;

in vec2 vUV;
uniform mediump sampler2D uTex;
uniform vec2 uScale;  // the rendered corner of the texture
uniform vec2 uMax;    // last texel centre of that corner: no bleeding from outside it
out vec4 oColor;
void main(){ oColor = vec4(texture(uTex, min(vUV * uScale, uMax)).rgb, 1.0); }
