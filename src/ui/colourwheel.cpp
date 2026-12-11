#include "ui/colourwheel.h"
#include <algorithm>
#include <cmath>
#include "world/paint.h"

namespace {
constexpr float kTau = 6.2831853f, kQuarter = 1.5707963f;
uint8_t byteOf(float x) { return (uint8_t)std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f); }
Color colourOf(vec3 c, uint8_t a = 255) { return Color(byteOf(c.x), byteOf(c.y), byteOf(c.z), a); }
vec2 polar(vec2 c, float ang, float r) { return vec2(c.x + std::cos(ang) * r, c.y + std::sin(ang) * r); }
}  // namespace

void ColourWheel::set(uint32_t rgb) {
  vec3 c(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f);
  float h2, s2, v2;
  rgbToHsv(c, h2, s2, v2);
  // a grey keeps the hue, and black the strength too
  if (s2 > 1e-4f && v2 > 1e-4f) h = h2;
  if (v2 > 1e-4f) s = s2;
  v = v2;
}

uint32_t ColourWheel::rgb() const {
  vec3 c = hsvToRgb(h, s, v);
  return (uint32_t)byteOf(c.x) << 16 | (uint32_t)byteOf(c.y) << 8 | byteOf(c.z);
}

bool ColourWheel::wheel(UI& ui, WidgetId wid, Rect r) {
  auto& d = ui.d;
  const float side = std::min(r.w, r.h);
  const Rect sq{r.cx() - side * 0.5f, r.cy() - side * 0.5f, side, side};
  const vec2 c(sq.cx(), sq.cy());
  const float outerR = side * 0.5f - 1.0f, innerR = outerR * 0.78f;
  const float feather = std::max(1.0f, ui.s * 0.75f);  // the edges fade out over this many pixels, so they look round

  // the ring: 96 segments, each a band whose inner and outer edges fade out
  const int kSeg = 96;
  const float rr[4] = {innerR, innerR + feather, outerR - feather, outerR};
  for (int i = 0; i < kSeg; i++) {
    float a0 = (float)i / kSeg * kTau - kQuarter, a1 = (float)(i + 1) / kSeg * kTau - kQuarter;
    Color c0 = colourOf(hsvToRgb((float)i / kSeg, 1, 1)), c1 = colourOf(hsvToRgb((float)(i + 1) / kSeg, 1, 1));
    for (int k = 0; k < 3; k++) {
      Color i0 = k == 0 ? c0.alpha(0) : c0, i1 = k == 0 ? c1.alpha(0) : c1;  // the band's inner edge
      Color o0 = k == 2 ? c0.alpha(0) : c0, o1 = k == 2 ? c1.alpha(0) : c1;  // and its outer edge
      vec2 p0 = polar(c, a0, rr[k]), p1 = polar(c, a1, rr[k]), p2 = polar(c, a1, rr[k + 1]), p3 = polar(c, a0, rr[k + 1]);
      d.triangle(p0, p1, p2, i0, i1, o1);
      d.triangle(p0, p2, p3, i0, o1, o0);
    }
  }

  // the triangle turns with the hue: the hue's own colour at the corner that points at it on the ring, black a
  // third of a turn on (clockwise on the screen), white on the last corner. Its colours blend straight across, which
  // is exactly the hue at the strength and lightness of each point.
  const float triR = innerR - std::max(2.0f, ui.s * 1.5f);
  const float th = h * kTau - kQuarter;
  const vec2 T = polar(c, th, triR), B = polar(c, th + kTau * 2 / 3, triR), W = polar(c, th + kTau / 3, triR);
  {
    const Color cv[3] = {colourOf(hsvToRgb(h, 1, 1)), Color(0, 0, 0), Color(255, 255, 255)};
    const vec2 vs[3] = {T, B, W};
    // the solid part, shrunk by the feather, and the three edges fading out to the true corners
    const float k = std::max(0.0f, 1.0f - 2.0f * feather / triR);
    vec2 in[3];
    for (int j = 0; j < 3; j++) in[j] = c + (vs[j] - c) * k;
    d.triangle(in[0], in[1], in[2], cv[0], cv[1], cv[2]);
    for (int j = 0; j < 3; j++) {
      int j1 = (j + 1) % 3;
      d.triangle(in[j], in[j1], vs[j1], cv[j], cv[j1], cv[j1].alpha(0));
      d.triangle(in[j], vs[j1], vs[j], cv[j], cv[j1].alpha(0), cv[j].alpha(0));
    }
  }

  // the markers: a notch across the ring at the hue, a ring round the colour in the triangle
  {
    vec2 m0 = polar(c, th, innerR + 1), m1 = polar(c, th, outerR - 1);
    d.line(m0, m1, ui.u(2.5f), Color(0, 0, 0));
    d.line(m0, m1, ui.u(1), Color(255, 255, 255));
    const float wt = s * v, wb = 1 - v, ww = v * (1 - s);
    vec2 mp = T * wt + B * wb + W * ww;
    d.ring(mp.x, mp.y, ui.u(4), ui.u(2), Color(0, 0, 0), 20);
    d.ring(mp.x, mp.y, ui.u(3.5f), ui.u(1), Color(255, 255, 255), 20);
  }

  // dragging: where the press was decides what the drag sets, until it lets go (a press on the ring or outside it
  // turns the hue: fingers miss a thin ring)
  ui.hit(wid, sq);
  Pointer* p = ui.owned(wid);
  if (!p) return false;
  bool changed = false;
  const float sx = p->sx - c.x, sy = p->sy - c.y, dx = p->x - c.x, dy = p->y - c.y;
  if (std::sqrt(sx * sx + sy * sy) >= innerR - 2) {
    float h2 = (std::atan2(dy, dx) + kQuarter) / kTau;
    h2 -= std::floor(h2);
    if (h2 != h) { h = h2; changed = true; }
  } else {
    // where the pointer is in the triangle (its weights for the three corners), held to the triangle: past an edge,
    // the drag slides along it
    const float det = (B.y - W.y) * (T.x - W.x) + (W.x - B.x) * (T.y - W.y);
    if (std::fabs(det) < 1e-6f) return false;
    float wt = ((B.y - W.y) * (p->x - W.x) + (W.x - B.x) * (p->y - W.y)) / det;
    float wb = ((W.y - T.y) * (p->x - W.x) + (T.x - W.x) * (p->y - W.y)) / det;
    float ww = 1 - wt - wb;
    wt = std::max(wt, 0.0f);
    wb = std::max(wb, 0.0f);
    ww = std::max(ww, 0.0f);
    const float sum = std::max(wt + wb + ww, 1e-6f);
    wt /= sum;
    ww /= sum;
    const float v2 = wt + ww, s2 = v2 > 1e-6f ? wt / v2 : s;  // (at black, the strength stays)
    if (v2 != v || s2 != s) { v = v2; s = s2; changed = true; }
  }
  return changed;
}

bool ColourWheel::fields(UI& ui, const char* idName, Rect r, float rowH, float gap) {
  bool changed = false;
  float y = r.y;
  auto row = [&]() { Rect rr{r.x, y, r.w, rowH}; y += rowH + gap; return rr; };
  // R G B (0-255)
  uint32_t c = rgb();
  int ch[3] = {(int)(c >> 16) & 255, (int)(c >> 8) & 255, (int)c & 255};
  static const char* kNames[3] = {"R", "G", "B"};
  for (int i = 0; i < 3; i++) {
    int before = ch[i];
    if (ui.sliderInt(ui.id(idName, i), row(), kNames[i], ch[i], 0, 255) && ch[i] != before) {
      set((uint32_t)ch[0] << 16 | (uint32_t)ch[1] << 8 | (uint32_t)ch[2]);
      changed = true;
    }
  }
  // H (degrees), S and V (percent)
  float hd = h * 360, sp = s * 100, vp = v * 100;
  if (ui.slider(ui.id(idName, 3), row(), "H", hd, 0, 360, "%.0f°")) { h = std::clamp(hd / 360, 0.0f, 1.0f); changed = true; }
  if (ui.slider(ui.id(idName, 4), row(), "S", sp, 0, 100, "%.0f%%")) { s = std::clamp(sp / 100, 0.0f, 1.0f); changed = true; }
  if (ui.slider(ui.id(idName, 5), row(), "V", vp, 0, 100, "%.0f%%")) { v = std::clamp(vp / 100, 0.0f, 1.0f); changed = true; }
  // #rrggbb: shows the colour, except while it is being typed in; a whole colour typed takes effect at once
  WidgetId hid = ui.id(idName, 6);
  if (ui.focused() != hid) hex = hexColour(rgb());
  std::string before = hex;
  ui.textField(hid, row(), hex, "#rrggbb", 7);
  uint32_t typed = 0;
  if (hex != before && parseHexColour(hex, typed)) {
    set(typed);
    changed = true;
  }
  return changed;
}
