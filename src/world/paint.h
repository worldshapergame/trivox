#pragma once
// Colours on blocks. A Paint is a colour laid over a texture, the way it combines with the texture's own colours
// (its mode, as image editors have them) and how much of the result is taken (amount). Each texture of a layer has
// its own (Layer::paintA, paintB: a mix's two textures can differ). Paints are interned per session with 16-bit ids
// (0: none, see Registry::internPaint); files and the network carry the paint itself.
//
// The world shader draws a coloured texture as a copy of it whose four colours (and, for a mod image, pixels) the CPU
// has coloured with paintReference, the mode as an image editor works it (see Renderer::paintedTex): a texel costs
// nothing more. For a texture's average colours (its light, distant terrain) the CPU works every mode out into one
// form per texture (PaintForm): m * t + a + l * luma(t) for most modes, exact, or one of four operations per channel
// with a colour. t is a texel's own value, gamma as the textures' colours and the picker have them; its light is that
// squared, as for every texel.
#include <cstdint>
#include <string>
#include "core/math.h"

enum PaintMode : uint8_t {
  PAINT_NONE = 0,
  PAINT_PAINT,       // the texture's average becomes the colour; its light and dark are kept
  PAINT_MULTIPLY,
  PAINT_SCREEN,
  PAINT_ADD,
  PAINT_SUBTRACT,
  PAINT_OVERLAY,
  PAINT_SOFT_LIGHT,
  PAINT_HARD_LIGHT,
  PAINT_DARKEN,
  PAINT_LIGHTEN,
  PAINT_COLOUR,      // the colour's hue and saturation at the texel's lightness
  PAINT_HUE,         // the colour's hue at the texture's saturation and the texel's lightness
  PAINT_SATURATION,  // the texel as saturated as the colour (measured against the texture's average)
  PAINT_LUMINOSITY,  // the texel's hue and saturation at the colour's lightness
  PAINT_REPLACE,     // the colour itself (the texture's relief still shows in its light)
  PAINT_COUNT
};
extern const char* kPaintModeNames[PAINT_COUNT];  // "None", "Paint", "Multiply", ...

struct Paint {
  uint8_t r = 255, g = 255, b = 255;
  uint8_t mode = PAINT_NONE;
  uint8_t amount = 255;  // how much of the mode's result is taken, 0..255
  bool none() const { return mode == PAINT_NONE || mode >= PAINT_COUNT || amount == 0; }
  uint32_t rgb() const { return (uint32_t)r << 16 | (uint32_t)g << 8 | b; }  // 0xRRGGBB
  vec3 colour() const { return vec3(r, g, b) * (1.0f / 255.0f); }
  bool operator==(const Paint& o) const { return r == o.r && g == o.g && b == o.b && mode == o.mode && amount == o.amount; }
  bool operator!=(const Paint& o) const { return !(*this == o); }
  static Paint of(uint32_t rgb, int mode = PAINT_PAINT, int amount = 255) {
    Paint p;
    p.r = (uint8_t)(rgb >> 16); p.g = (uint8_t)(rgb >> 8); p.b = (uint8_t)rgb;
    p.mode = (uint8_t)mode; p.amount = (uint8_t)amount;
    return p;
  }
};

inline float paintLuma(vec3 c) { return c.x * 0.3f + c.y * 0.59f + c.z * 0.11f; }  // as the world shader has it

// What a texel becomes (see above): op 0 the affine form m * t + a + l * luma(t); 1 darken, 2 lighten, 3 overlay,
// 4 soft light with the colour a, by the amount m.x. Kept within 0..1, as an albedo must be.
struct PaintForm {
  vec3 m{1, 1, 1}, a{0, 0, 0};
  float l = 0;
  int op = 0;
  bool identity() const { return op == 0 && l == 0 && m.x == 1 && m.y == 1 && m.z == 1 && a.x == 0 && a.y == 0 && a.z == 0; }
  vec3 apply(vec3 t) const;
  // a texture's average linear colour (light is a texel squared) painted: exact for the forms that only scale, from
  // the average's gamma value otherwise
  vec3 applyLinear(vec3 lin) const;
};
// the form of a paint on a texture whose average colour (its own gamma values) is mean: Paint, Hue and Saturation
// are worked out against it
PaintForm paintForm(const Paint& p, vec3 mean);
// the mode as an image editor works it on one texel (amount included): what the forms are checked against
vec3 paintReference(const Paint& p, vec3 t, vec3 mean);

// two floats as half floats, as GLSL's packHalf2x16 packs them (lo in the low 16 bits): the forms on the GPU
uint32_t packHalf2(float lo, float hi);
float halfToFloat(uint16_t h);
uint16_t floatToHalf(float f);

// "#c03020"
std::string hexColour(uint32_t rgb);
// #rgb or #rrggbb (the # may be left out): false if s is not one
bool parseHexColour(const std::string& s, uint32_t& rgb);
// the mode a word names ("multiply", "soft light", "color"); -1 if none
int paintModeNamed(const std::string& s);
// the colour's hue (0..1), saturation and value, as the picker shows them
void rgbToHsv(vec3 c, float& h, float& s, float& v);
vec3 hsvToRgb(float h, float s, float v);
