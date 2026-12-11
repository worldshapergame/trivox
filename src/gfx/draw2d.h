#pragma once
// Batched 2D renderer for UI: colored rects, 8x8 bitmap text (UTF-8, with symbols such as × ³ ° → ✓ and accented
// letters), styled text (per-letter gradients, outlines, backgrounds, under- and overlines), block-texture quads,
// custom images.
#include <vector>
#include <string>
#include "gfx/gl.h"
#include "core/math.h"

struct Color {
  uint8_t r = 255, g = 255, b = 255, a = 255;
  constexpr Color() = default;
  constexpr Color(uint8_t r_, uint8_t g_, uint8_t b_, uint8_t a_ = 255) : r(r_), g(g_), b(b_), a(a_) {}
  static constexpr Color hex(uint32_t rgb, uint8_t a = 255) { return Color((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a); }
  Color alpha(uint8_t na) const { return Color(r, g, b, na); }
  uint32_t packed() const { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24); }
  bool operator==(const Color& o) const { return packed() == o.packed(); }
  bool operator!=(const Color& o) const { return packed() != o.packed(); }
};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect shrink(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  float r() const { return x + w; }
  float b() const { return y + h; }
};

// how a run of styled text looks
enum LineKind : uint8_t { LINE_NONE = 0, LINE_SOLID, LINE_DOTTED, LINE_DASHED, LINE_DOUBLE, LINE_WAVY };
struct TextStyle {
  Color fill{255, 255, 255};
  Color fill2{0, 0, 0, 0};    // a > 0: the letters fade from `fill` to this across the run
  Color outline{0, 0, 0, 0};  // a > 0: a ring one font pixel wide round every letter
  Color back{0, 0, 0, 0};     // a > 0: a box behind the run
  Color under{0, 0, 0, 0}, over{0, 0, 0, 0};  // line colours (the kinds say which lines there are)
  uint8_t underKind = LINE_NONE, overKind = LINE_NONE;
  bool shadow = false;
};
struct TextRun {  // bytes [start, start + len) of the string; where runs overlap the later one wins
  int start = 0, len = 0;
  TextStyle style;
};

class Draw2D {
 public:
  bool init();
  // screenW/H: the framebuffer; (ox, oy): where 2D coordinate (0, 0) lands on it (the safe area's corner)
  void begin(int screenW, int screenH, float ox = 0, float oy = 0);
  void end();  // flush
  void flush();

  void rect(Rect r, Color c);
  void rectOutline(Rect r, float t, Color c);
  void gradientRect(Rect r, Color top, Color bottom);
  void circle(float cx, float cy, float radius, Color c, int seg = 32);
  void ring(float cx, float cy, float radius, float thick, Color c, int seg = 40);
  void triangle(vec2 a, vec2 b, vec2 c, Color col);
  // a colour on each corner, blended straight across (the colour picker's ring and triangle)
  void triangle(vec2 a, vec2 b, vec2 c, Color ca, Color cb, Color cc);
  // text with 8x8 font; scale = pixel size of one font pixel
  float text(float x, float y, const std::string& s, float scale, Color c, bool shadow = true);
  float textWidth(const std::string& s, float scale) const;
  void textCentered(Rect r, const std::string& s, float scale, Color c, bool shadow = true);
  // Styled text: `base` everywhere the runs leave alone. y is the top of the letters (8 font pixels tall); outlines
  // reach one font pixel round them, overlines up to 3 above and underlines up to 3 below, so a line of styled text
  // needs 14 font pixels (3 + 8 + 3). Returns the width.
  float styledText(float x, float y, const std::string& s, float scale, const TextStyle& base, const std::vector<TextRun>& runs);
  // where a caret goes before each byte (out gets s.size() + 1 entries; the bytes of one letter share its place)
  void textOffsets(const std::string& s, float scale, std::vector<float>& out) const;
  // the letter boundary nearest to x (measured from the text's left edge), as a byte index
  size_t textHit(const std::string& s, float scale, float x) const;
  // a straight stroke from a to b
  void line(vec2 a, vec2 b, float thick, Color c);
  // arbitrary RGBA texture
  void image(Rect r, GLuint tex, Color tint = Color(), float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);
  void pushClip(Rect r);
  void popClip();
  bool clip(Rect& out) const { if (clips_.empty()) return false; out = clips_.back(); return true; }
  // re-applies the 2D pipeline state after someone else (3D icons) changed GL state
  void restoreState();
  int width() const { return sw_; }
  int height() const { return sh_; }
  vec2 origin() const { return vec2(ox_, oy_); }

 private:
  struct V { float x, y, u, v; uint32_t col; float layer; };
  enum Mode { M_FONT, M_IMAGE };
  void setMode(Mode m, GLuint tex);
  void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color c, float layer);
  // a quad whose left and right edges have their own colours (gradients along a line of text)
  void quad2(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color cl, Color cr);
  void decoLine(float x0, float x1, float y, float scale, uint8_t kind, Color c, float phase);
  std::vector<V> verts_;
  GLuint vao_ = 0, vbo_ = 0, progFont_ = 0, fontTex_ = 0, curTex_ = 0;
  GLint uScreenF_ = -1, uOriginF_ = -1;
  Mode mode_ = M_FONT;
  int sw_ = 1, sh_ = 1;
  float ox_ = 0, oy_ = 0;
  std::vector<Rect> clips_;
  void scissor(const Rect& r) const;
};
