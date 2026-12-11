#include "world/paint.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

const char* kPaintModeNames[PAINT_COUNT] = {"None",     "Paint",  "Multiply", "Screen",  "Add",        "Subtract",
                                            "Overlay",  "Soft light", "Hard light", "Darken", "Lighten", "Colour",
                                            "Hue",      "Saturation", "Luminosity", "Replace"};

namespace {
float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
vec3 clamp01(vec3 v) { return vec3(clamp01(v.x), clamp01(v.y), clamp01(v.z)); }
float maxc(vec3 v) { return std::max(v.x, std::max(v.y, v.z)); }
float minc(vec3 v) { return std::min(v.x, std::min(v.y, v.z)); }
float chroma(vec3 v) { return maxc(v) - minc(v); }
vec3 lerp3(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
float overlay1(float t, float c) { return t < 0.5f ? 2 * t * c : 1 - 2 * (1 - t) * (1 - c); }
float softLight1(float t, float c) { return (1 - 2 * c) * t * t + 2 * c * t; }  // ("pegtop": no seam at 0.5)
// the colour with the hue of c at the saturation and value of mean (Hue)
vec3 hueOf(vec3 c, vec3 mean) {
  float h, s, v, hm, sm, vm;
  rgbToHsv(c, h, s, v);
  rgbToHsv(mean, hm, sm, vm);
  return hsvToRgb(h, sm, vm);
}
}  // namespace

vec3 PaintForm::apply(vec3 t) const {
  vec3 o;
  if (op == 0) {
    o = vec3(m.x * t.x, m.y * t.y, m.z * t.z) + a + vec3(1, 1, 1) * (l * paintLuma(t));
  } else {
    vec3 r;
    for (int i = 0; i < 3; i++) {
      float ti = t[i], ci = a[i];
      r[i] = op == 1 ? std::min(ti, ci) : op == 2 ? std::max(ti, ci) : op == 3 ? overlay1(ti, ci) : softLight1(ti, ci);
    }
    o = lerp3(t, r, m.x);
  }
  return clamp01(o);
}

vec3 PaintForm::applyLinear(vec3 lin) const {
  if (op == 0 && l == 0 && a.x == 0 && a.y == 0 && a.z == 0) {
    // only scaled: the average light scales by the square, exactly (as long as no texel is pushed past white)
    return vec3(std::min(1.0f, m.x * m.x * lin.x), std::min(1.0f, m.y * m.y * lin.y), std::min(1.0f, m.z * m.z * lin.z));
  }
  vec3 g(std::sqrt(std::max(0.0f, lin.x)), std::sqrt(std::max(0.0f, lin.y)), std::sqrt(std::max(0.0f, lin.z)));
  vec3 p = apply(g);
  return vec3(p.x * p.x, p.y * p.y, p.z * p.z);
}

PaintForm paintForm(const Paint& p, vec3 mean) {
  PaintForm f;
  if (p.none()) return f;
  const vec3 c = p.colour();
  const float amt = p.amount / 255.0f;
  switch (p.mode) {
    case PAINT_PAINT:
      // the texture's average light becomes the colour's: each channel scaled by c / mean (its light by the square).
      // At most four times: a dark texture painted a light colour gets the rest added; a black one only gets the colour.
      for (int i = 0; i < 3; i++) {
        float mu = mean[i];
        if (mu < 1.0f / 255.0f) {
          f.m[i] = 1;
          f.a[i] = c[i];
        } else {
          f.m[i] = std::min(c[i] / mu, 4.0f);
          f.a[i] = std::max(0.0f, c[i] - f.m[i] * mu);
        }
      }
      break;
    case PAINT_MULTIPLY: f.m = c; break;
    case PAINT_SCREEN: f.m = vec3(1, 1, 1) - c; f.a = c; break;
    case PAINT_ADD: f.a = c; break;
    case PAINT_SUBTRACT: f.a = c * -1.0f; break;
    case PAINT_HARD_LIGHT:
      // piecewise in the colour, not the texel: one line per channel
      for (int i = 0; i < 3; i++) {
        if (c[i] < 0.5f) { f.m[i] = 2 * c[i]; f.a[i] = 0; }
        else { f.m[i] = 2 * (1 - c[i]); f.a[i] = 2 * c[i] - 1; }
      }
      break;
    case PAINT_REPLACE: f.m = vec3(0, 0, 0); f.a = c; break;
    case PAINT_COLOUR: f.m = vec3(0, 0, 0); f.a = c - vec3(1, 1, 1) * paintLuma(c); f.l = 1; break;
    case PAINT_HUE: {
      vec3 h = hueOf(c, mean);
      f.m = vec3(0, 0, 0); f.a = h - vec3(1, 1, 1) * paintLuma(h); f.l = 1;
      break;
    }
    case PAINT_SATURATION: {
      // each texel's colour away from its own grey scaled so that the average's is the colour's
      float cm = chroma(mean), cc = chroma(c);
      float ratio = cm < 1.0f / 255.0f ? (cc > 0 ? 4.0f : 0.0f) : std::min(cc / cm, 4.0f);
      f.m = vec3(ratio, ratio, ratio); f.l = 1 - ratio;
      break;
    }
    case PAINT_LUMINOSITY: f.m = vec3(1, 1, 1); f.a = vec3(1, 1, 1) * paintLuma(c); f.l = -1; break;
    case PAINT_DARKEN: f.op = 1; f.a = c; f.m = vec3(amt, amt, amt); return f;
    case PAINT_LIGHTEN: f.op = 2; f.a = c; f.m = vec3(amt, amt, amt); return f;
    case PAINT_OVERLAY: f.op = 3; f.a = c; f.m = vec3(amt, amt, amt); return f;
    case PAINT_SOFT_LIGHT: f.op = 4; f.a = c; f.m = vec3(amt, amt, amt); return f;
    default: return f;
  }
  // amount: a share of the way from the texel to the result (the form stays one line)
  f.m = vec3(1, 1, 1) + (f.m - vec3(1, 1, 1)) * amt;
  f.a = f.a * amt;
  f.l *= amt;
  return f;
}

vec3 paintReference(const Paint& p, vec3 t, vec3 mean) {
  if (p.none()) return t;
  const vec3 c = p.colour();
  const float amt = p.amount / 255.0f;
  vec3 r = t;
  auto setLum = [](vec3 col, float lum) { return col + vec3(1, 1, 1) * (lum - paintLuma(col)); };
  switch (p.mode) {
    case PAINT_PAINT: {
      for (int i = 0; i < 3; i++) {
        float mu = mean[i];
        if (mu < 1.0f / 255.0f) r[i] = t[i] + c[i];
        else {
          float k = std::min(c[i] / mu, 4.0f);
          r[i] = k * t[i] + std::max(0.0f, c[i] - k * mu);
        }
      }
      break;
    }
    case PAINT_MULTIPLY: r = vec3(t.x * c.x, t.y * c.y, t.z * c.z); break;
    case PAINT_SCREEN: r = vec3(1, 1, 1) - vec3((1 - t.x) * (1 - c.x), (1 - t.y) * (1 - c.y), (1 - t.z) * (1 - c.z)); break;
    case PAINT_ADD: r = t + c; break;
    case PAINT_SUBTRACT: r = t - c; break;
    case PAINT_OVERLAY: for (int i = 0; i < 3; i++) r[i] = overlay1(t[i], c[i]); break;
    case PAINT_SOFT_LIGHT: for (int i = 0; i < 3; i++) r[i] = softLight1(t[i], c[i]); break;
    case PAINT_HARD_LIGHT: for (int i = 0; i < 3; i++) r[i] = overlay1(c[i], t[i]); break;  // overlay, the two swapped
    case PAINT_DARKEN: r = vec3(std::min(t.x, c.x), std::min(t.y, c.y), std::min(t.z, c.z)); break;
    case PAINT_LIGHTEN: r = vec3(std::max(t.x, c.x), std::max(t.y, c.y), std::max(t.z, c.z)); break;
    case PAINT_COLOUR: r = setLum(c, paintLuma(t)); break;
    case PAINT_HUE: r = setLum(hueOf(c, mean), paintLuma(t)); break;
    case PAINT_SATURATION: {
      float cm = chroma(mean), cc = chroma(c);
      float ratio = cm < 1.0f / 255.0f ? (cc > 0 ? 4.0f : 0.0f) : std::min(cc / cm, 4.0f);
      float lt = paintLuma(t);
      r = vec3(1, 1, 1) * lt + (t - vec3(1, 1, 1) * lt) * ratio;
      break;
    }
    case PAINT_LUMINOSITY: r = setLum(t, paintLuma(c)); break;
    case PAINT_REPLACE: r = c; break;
    default: break;
  }
  return clamp01(lerp3(t, r, amt));
}

std::string hexColour(uint32_t rgb) {
  static const char* d = "0123456789abcdef";
  std::string s = "#";
  for (int i = 5; i >= 0; i--) s += d[(rgb >> (i * 4)) & 15];
  return s;
}

bool parseHexColour(const std::string& in, uint32_t& rgb) {
  std::string s = in;
  if (!s.empty() && s[0] == '#') s = s.substr(1);
  if (s.size() != 3 && s.size() != 6) return false;
  uint32_t v = 0;
  for (char ch : s) {
    int d;
    if (ch >= '0' && ch <= '9') d = ch - '0';
    else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
    else return false;
    v = v << 4 | (uint32_t)d;
  }
  if (s.size() == 3) v = ((v >> 8) & 15) * 0x110000u | ((v >> 4) & 15) * 0x1100u | (v & 15) * 0x11u;
  rgb = v;
  return true;
}

int paintModeNamed(const std::string& in) {
  std::string s;
  for (char ch : in) {
    if (ch == ' ' || ch == '-' || ch == '_') continue;
    s += (char)std::tolower((unsigned char)ch);
  }
  if (s == "color") s = "colour";
  if (s == "lighter") s = "lighten";
  if (s == "darker") s = "darken";
  if (s == "luminance" || s == "lightness") s = "luminosity";
  for (int i = 1; i < PAINT_COUNT; i++) {
    std::string n;
    for (const char* q = kPaintModeNames[i]; *q; q++) if (*q != ' ') n += (char)std::tolower((unsigned char)*q);
    if (n == s) return i;
  }
  return -1;
}

void rgbToHsv(vec3 c, float& h, float& s, float& v) {
  float mx = maxc(c), mn = minc(c), d = mx - mn;
  v = mx;
  s = mx > 0 ? d / mx : 0;
  if (d <= 0) { h = 0; return; }
  if (mx == c.x) h = (c.y - c.z) / d;
  else if (mx == c.y) h = 2 + (c.z - c.x) / d;
  else h = 4 + (c.x - c.y) / d;
  h /= 6;
  if (h < 0) h += 1;
}

vec3 hsvToRgb(float h, float s, float v) {
  h = h - std::floor(h);
  float k = h * 6;
  int i = (int)k;
  float f = k - (float)i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  switch (i % 6) {
    case 0: return vec3(v, t, p);
    case 1: return vec3(q, v, p);
    case 2: return vec3(p, v, t);
    case 3: return vec3(p, q, v);
    case 4: return vec3(t, p, v);
    default: return vec3(v, p, q);
  }
}

uint16_t floatToHalf(float f) {
  uint32_t x;
  memcpy(&x, &f, 4);
  const uint32_t sign = (x >> 16) & 0x8000u, mant = x & 0x7fffffu;
  const int exp = (int)((x >> 23) & 0xffu) - 127 + 15;
  if (exp >= 31) return (uint16_t)(sign | 0x7c00u);  // (too large: infinity; the forms stay far below)
  if (exp <= 0) {                                     // below the smallest normal half: a subnormal, or zero
    if (exp < -10) return (uint16_t)sign;
    const uint32_t m = mant | 0x800000u, shift = (uint32_t)(14 - exp);
    uint32_t h = m >> shift;
    if ((m >> (shift - 1)) & 1u) h++;  // (rounded to nearest)
    return (uint16_t)(sign | h);
  }
  uint32_t h = sign | (uint32_t)exp << 10 | mant >> 13;
  if (mant & 0x1000u) h++;  // (rounded to nearest; a carry moves into the exponent, as it should)
  return (uint16_t)h;
}

float halfToFloat(uint16_t h) {  // (exact: subnormals, infinities and NaNs too)
  uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
  uint32_t f;
  if (e == 0) {
    if (m == 0) f = s;
    else {  // subnormal
      e = 127 - 15 + 1;
      while (!(m & 1024)) { m <<= 1; e--; }
      m &= 1023;
      f = s | (e << 23) | (m << 13);
    }
  } else if (e == 31) {
    f = s | 0x7f800000u | (m << 13);
  } else {
    f = s | ((e + 127 - 15) << 23) | (m << 13);
  }
  float r;
  std::memcpy(&r, &f, 4);
  return r;
}

uint32_t packHalf2(float lo, float hi) { return (uint32_t)floatToHalf(lo) | (uint32_t)floatToHalf(hi) << 16; }
