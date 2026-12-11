#include "gfx/draw2d.h"
#include "core/util.h"
#include "core/utf8.h"
#include <cmath>
#include <unordered_map>

namespace {
#include "font8x8_basic.h"

// The font atlas: 256 letters in 10x10 cells, 16 to a row. The top half holds each letter's 8x8 pixels one pixel in
// from its cell's corner; the bottom half the same letter grown by a pixel all round (its outline). Cell 127 is solid
// white (rectangles). Letters 128 and up are the symbols and accented letters below.
constexpr int kCell = 10, kAtlasW = 16 * kCell, kAtlasH = 2 * 16 * kCell;
uint8_t g_bits[256][8];
int g_glyphW[256];
int g_glyphL[256];  // the empty columns left of a letter (its drawing moves left by them: ". A" not " .A")
std::unordered_map<uint32_t, uint8_t> g_slot;  // code point (above ASCII) -> letter

struct ExtGlyph {
  uint32_t cp;
  uint8_t rows[8];  // a byte a row, lowest bit leftmost (as in font8x8)
};
const ExtGlyph kExt[] = {
    {0x00D7, {0x00, 0x33, 0x1E, 0x0C, 0x1E, 0x33, 0x00, 0x00}},  // multiplication sign
    {0x00B3, {0x07, 0x04, 0x06, 0x04, 0x07, 0x00, 0x00, 0x00}},  // superscript 3
    {0x00B2, {0x03, 0x04, 0x02, 0x01, 0x07, 0x00, 0x00, 0x00}},  // superscript 2
    {0x00B9, {0x02, 0x03, 0x02, 0x02, 0x07, 0x00, 0x00, 0x00}},  // superscript 1
    {0x00B0, {0x06, 0x09, 0x09, 0x06, 0x00, 0x00, 0x00, 0x00}},  // degree
    {0x00B7, {0x00, 0x00, 0x00, 0x03, 0x03, 0x00, 0x00, 0x00}},  // middle dot
    {0x2022, {0x00, 0x00, 0x06, 0x0F, 0x0F, 0x06, 0x00, 0x00}},  // bullet
    {0x2192, {0x00, 0x10, 0x30, 0x7F, 0x30, 0x10, 0x00, 0x00}},  // arrow right
    {0x2190, {0x00, 0x04, 0x06, 0x7F, 0x06, 0x04, 0x00, 0x00}},  // arrow left
    {0x2191, {0x0C, 0x1E, 0x3F, 0x0C, 0x0C, 0x0C, 0x0C, 0x00}},  // arrow up
    {0x2193, {0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x1E, 0x0C, 0x00}},  // arrow down
    {0x2026, {0x00, 0x00, 0x00, 0x00, 0x00, 0xDB, 0xDB, 0x00}},  // ellipsis
    {0x25B6, {0x01, 0x03, 0x07, 0x0F, 0x07, 0x03, 0x01, 0x00}},  // play (triangle right)
    {0x25C0, {0x08, 0x0C, 0x0E, 0x0F, 0x0E, 0x0C, 0x08, 0x00}},  // triangle left
    {0x25BC, {0x00, 0x00, 0x7F, 0x3E, 0x1C, 0x08, 0x00, 0x00}},  // triangle down
    {0x25B2, {0x00, 0x00, 0x08, 0x1C, 0x3E, 0x7F, 0x00, 0x00}},  // triangle up
    {0x2713, {0x00, 0x60, 0x30, 0x1B, 0x0E, 0x04, 0x00, 0x00}},  // check mark
    {0x2717, {0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00, 0x00}},  // ballot x
    {0x00B1, {0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x3F, 0x00}},  // plus-minus
    {0x27A4, {0x01, 0x07, 0x1E, 0x7E, 0x1E, 0x07, 0x01, 0x00}},  // send arrowhead
    {0x21E5, {0x80, 0x88, 0x90, 0xBF, 0x90, 0x88, 0x80, 0x00}},  // tab (arrow to a bar)
    {0x23CE, {0x40, 0x40, 0x44, 0x46, 0x7F, 0x06, 0x04, 0x00}},  // return
    {0x2014, {0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00}},  // em dash
    {0x2013, {0x00, 0x00, 0x00, 0x7F, 0x00, 0x00, 0x00, 0x00}},  // en dash
    {0x2264, {0x30, 0x0C, 0x03, 0x0C, 0x30, 0x00, 0x3F, 0x00}},  // less or equal
    {0x2265, {0x03, 0x0C, 0x30, 0x0C, 0x03, 0x00, 0x3F, 0x00}},  // greater or equal
    {0x2260, {0x00, 0x20, 0x3F, 0x08, 0x04, 0x3F, 0x01, 0x00}},  // not equal
    {0x221E, {0x00, 0x00, 0x36, 0x49, 0x49, 0x36, 0x00, 0x00}},  // infinity
    {0x2248, {0x00, 0x26, 0x19, 0x00, 0x26, 0x19, 0x00, 0x00}},  // almost equal
    {0x00BF, {0x0C, 0x00, 0x0C, 0x06, 0x03, 0x33, 0x1E, 0x00}},  // inverted question mark
    {0x00A1, {0x18, 0x00, 0x18, 0x18, 0x3C, 0x3C, 0x18, 0x00}},  // inverted exclamation mark
    {0x26A0, {0x08, 0x14, 0x2A, 0x2A, 0x41, 0x49, 0x7F, 0x00}},  // warning sign
};
// accented small letters: a letter's body (rows 2-7) under an accent (rows 0-1)
struct Accented {
  uint32_t cp;
  char base;
  uint8_t top[2];
};
const uint8_t kAcute[2] = {0x18, 0x0C}, kGrave[2] = {0x06, 0x0C}, kCirc[2] = {0x0C, 0x33}, kDiaer[2] = {0x33, 0x00},
              kTilde[2] = {0x26, 0x19};
#define ACC(cp, b, a) {cp, b, {a[0], a[1]}}
const Accented kAcc[] = {
    ACC(0xE1, 'a', kAcute), ACC(0xE0, 'a', kGrave), ACC(0xE2, 'a', kCirc), ACC(0xE4, 'a', kDiaer), ACC(0xE3, 'a', kTilde),
    ACC(0xE9, 'e', kAcute), ACC(0xE8, 'e', kGrave), ACC(0xEA, 'e', kCirc), ACC(0xEB, 'e', kDiaer),
    ACC(0xED, 'i', kAcute), ACC(0xEC, 'i', kGrave), ACC(0xEE, 'i', kCirc), ACC(0xEF, 'i', kDiaer),
    ACC(0xF3, 'o', kAcute), ACC(0xF2, 'o', kGrave), ACC(0xF4, 'o', kCirc), ACC(0xF6, 'o', kDiaer), ACC(0xF5, 'o', kTilde),
    ACC(0xFA, 'u', kAcute), ACC(0xF9, 'u', kGrave), ACC(0xFB, 'u', kCirc), ACC(0xFC, 'u', kDiaer),
    ACC(0xF1, 'n', kTilde),
};
#undef ACC
// code points drawn as a plain ASCII letter
const std::pair<uint32_t, char> kFold[] = {
    {0x00A0, ' '}, {0x2018, '\''}, {0x2019, '\''}, {0x201A, '\''}, {0x2032, '\''}, {0x201C, '"'}, {0x201D, '"'},
    {0x201E, '"'}, {0x2033, '"'}, {0x2010, '-'}, {0x2011, '-'}, {0x2212, '-'}, {0x00C0, 'A'}, {0x00C1, 'A'},
    {0x00C2, 'A'}, {0x00C3, 'A'}, {0x00C4, 'A'}, {0x00C5, 'A'}, {0x00C7, 'C'}, {0x00C8, 'E'}, {0x00C9, 'E'},
    {0x00CA, 'E'}, {0x00CB, 'E'}, {0x00CC, 'I'}, {0x00CD, 'I'}, {0x00CE, 'I'}, {0x00CF, 'I'}, {0x00D1, 'N'},
    {0x00D2, 'O'}, {0x00D3, 'O'}, {0x00D4, 'O'}, {0x00D5, 'O'}, {0x00D6, 'O'}, {0x00D8, 'O'}, {0x00D9, 'U'},
    {0x00DA, 'U'}, {0x00DB, 'U'}, {0x00DC, 'U'}, {0x00DD, 'Y'}, {0x00E5, 'a'}, {0x00F8, 'o'}, {0x00FD, 'y'},
    {0x00FF, 'y'}, {0x2009, ' '}, {0x202F, ' '}, {0x2003, ' '}, {0x2002, ' '},
};

void buildGlyphs() {
  for (int g = 0; g < 128; g++)
    for (int y = 0; y < 8; y++) g_bits[g][y] = (uint8_t)font8x8_basic[g][y];
  for (int g = 128; g < 256; g++)
    for (int y = 0; y < 8; y++) g_bits[g][y] = 0;
  int next = 128;
  for (const ExtGlyph& e : kExt) {
    for (int y = 0; y < 8; y++) g_bits[next][y] = e.rows[y];
    g_slot[e.cp] = (uint8_t)next++;
  }
  for (const Accented& a : kAcc) {
    for (int y = 0; y < 8; y++) g_bits[next][y] = y < 2 ? a.top[y] : (uint8_t)font8x8_basic[(int)a.base][y];
    g_slot[a.cp] = (uint8_t)next++;
  }
  // c with a cedilla hanging under it
  for (int y = 0; y < 8; y++) g_bits[next][y] = (uint8_t)font8x8_basic['c'][y];
  g_bits[next][7] = 0x0C;
  g_slot[0xE7] = (uint8_t)next++;
  for (auto& f : kFold) g_slot[f.first] = (uint8_t)f.second;
  for (int g = 0; g < 256; g++) {
    int maxCol = -1, minCol = 8;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++)
        if ((g_bits[g][y] >> x) & 1) {
          maxCol = x > maxCol ? x : maxCol;
          minCol = x < minCol ? x : minCol;
        }
    g_glyphL[g] = maxCol < 0 ? 0 : minCol;
    g_glyphW[g] = maxCol < 0 ? 4 : maxCol - minCol + 2;
  }
}

// the letter that draws code point cp
inline int glyphOf(uint32_t cp) {
  if (cp < 128) return cp == 127 ? '?' : (int)cp;
  auto it = g_slot.find(cp);
  return it == g_slot.end() ? '?' : it->second;
}
inline float glyphU(int g) { return (float)((g % 16) * kCell) / kAtlasW; }
inline float glyphV(int g, bool outline) { return (float)((g / 16) * kCell + (outline ? 16 * kCell : 0)) / kAtlasH; }

const char* kVS = R"(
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
)";
const char* kFSFont = R"(
in vec2 vUV; in vec4 vCol; in float vLayer;
uniform sampler2D uTex;
out vec4 oColor;
void main(){ vec4 t = texture(uTex, vUV); oColor = t * vCol; if (oColor.a < 0.004) discard; }
)";
}  // namespace

bool Draw2D::init() {
  progFont_ = glCompileProgram("ui_font", kVS, kFSFont);
  if (!progFont_) return false;
  uScreenF_ = glGetUniformLocation(progFont_, "uScreen");
  uOriginF_ = glGetUniformLocation(progFont_, "uOrigin");
  glUseProgram(progFont_);
  glUniform1i(glGetUniformLocation(progFont_, "uTex"), 0);

  // the font atlas (see the top of this file)
  buildGlyphs();
  std::vector<uint8_t> px((size_t)kAtlasW * kAtlasH * 4, 0);
  auto put = [&](int x, int y) {
    uint8_t* p = &px[((size_t)y * kAtlasW + (size_t)x) * 4];
    p[0] = p[1] = p[2] = p[3] = 255;
  };
  for (int g = 0; g < 256; g++) {
    int cx = (g % 16) * kCell, cy = (g / 16) * kCell;
    if (g == 127) {
      for (int y = 0; y < kCell; y++)
        for (int x = 0; x < kCell; x++) {
          put(cx + x, cy + y);
          put(cx + x, cy + y + 16 * kCell);
        }
      continue;
    }
    auto on = [&](int x, int y) { return x >= 0 && y >= 0 && x < 8 && y < 8 && ((g_bits[g][y] >> x) & 1); };
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++)
        if (on(x, y)) put(cx + 1 + x, cy + 1 + y);
    for (int y = 0; y < kCell; y++)
      for (int x = 0; x < kCell; x++) {
        bool any = false;
        for (int dy = -1; dy <= 1 && !any; dy++)
          for (int dx = -1; dx <= 1 && !any; dx++) any = on(x - 1 + dx, y - 1 + dy);
        if (any) put(cx + x, cy + y + 16 * kCell);
      }
  }
  glGenTextures(1, &fontTex_);
  glBindTexture(GL_TEXTURE_2D, fontTex_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kAtlasW, kAtlasH, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)8);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(V), (void*)16);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(V), (void*)20);
  glBindVertexArray(0);
  return true;
}

void Draw2D::begin(int w, int h, float ox, float oy) {
  sw_ = w; sh_ = h;
  ox_ = ox; oy_ = oy;
  verts_.clear();
  clips_.clear();
  mode_ = M_FONT;
  curTex_ = fontTex_;
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glViewport(0, 0, w, h);
}

void Draw2D::flush() {
  if (verts_.empty()) return;
  glUseProgram(progFont_);
  glUniform2f(uScreenF_, (float)sw_, (float)sh_);
  glUniform2f(uOriginF_, ox_, oy_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, curTex_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(verts_.size() * sizeof(V)), verts_.data(), GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, (GLsizei)verts_.size());
  glBindVertexArray(0);
  verts_.clear();
}
void Draw2D::restoreState() {
  glViewport(0, 0, sw_, sh_);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  if (clips_.empty()) glDisable(GL_SCISSOR_TEST);
  else {
    glEnable(GL_SCISSOR_TEST);
    scissor(clips_.back());
  }
}
void Draw2D::scissor(const Rect& r) const {
  glScissor((int)(r.x + ox_), (int)(sh_ - (r.y + oy_) - r.h), (int)r.w, (int)r.h);
}
void Draw2D::end() {
  flush();
  glDisable(GL_SCISSOR_TEST);
}

void Draw2D::setMode(Mode m, GLuint tex) {
  if (m != mode_ || tex != curTex_) {
    flush();
    mode_ = m;
    curTex_ = tex;
  }
}

void Draw2D::quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color c, float layer) {
  uint32_t col = c.packed();
  V a{x0, y0, u0, v0, col, layer}, b{x1, y0, u1, v0, col, layer}, cc{x1, y1, u1, v1, col, layer}, d{x0, y1, u0, v1, col, layer};
  verts_.push_back(a); verts_.push_back(b); verts_.push_back(cc);
  verts_.push_back(a); verts_.push_back(cc); verts_.push_back(d);
}

static const float kWhiteU = (15 * kCell + kCell / 2) / (float)kAtlasW, kWhiteV = (7 * kCell + kCell / 2) / (float)kAtlasH;

void Draw2D::quad2(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color cl, Color cr) {
  uint32_t l = cl.packed(), r = cr.packed();
  V a{x0, y0, u0, v0, l, 0}, b{x1, y0, u1, v0, r, 0}, cc{x1, y1, u1, v1, r, 0}, d{x0, y1, u0, v1, l, 0};
  verts_.push_back(a); verts_.push_back(b); verts_.push_back(cc);
  verts_.push_back(a); verts_.push_back(cc); verts_.push_back(d);
}

void Draw2D::rect(Rect r, Color c) {
  if (c.a == 0) return;
  setMode(M_FONT, fontTex_);
  quad(r.x, r.y, r.x + r.w, r.y + r.h, kWhiteU, kWhiteV, kWhiteU, kWhiteV, c, 0);
}
void Draw2D::rectOutline(Rect r, float t, Color c) {
  rect({r.x, r.y, r.w, t}, c);
  rect({r.x, r.y + r.h - t, r.w, t}, c);
  rect({r.x, r.y + t, t, r.h - 2 * t}, c);
  rect({r.x + r.w - t, r.y + t, t, r.h - 2 * t}, c);
}
void Draw2D::gradientRect(Rect r, Color top, Color bot) {
  setMode(M_FONT, fontTex_);
  uint32_t ct = top.packed(), cb = bot.packed();
  V a{r.x, r.y, kWhiteU, kWhiteV, ct, 0}, b{r.x + r.w, r.y, kWhiteU, kWhiteV, ct, 0};
  V c{r.x + r.w, r.y + r.h, kWhiteU, kWhiteV, cb, 0}, d{r.x, r.y + r.h, kWhiteU, kWhiteV, cb, 0};
  verts_.push_back(a); verts_.push_back(b); verts_.push_back(c);
  verts_.push_back(a); verts_.push_back(c); verts_.push_back(d);
}
void Draw2D::triangle(vec2 a, vec2 b, vec2 c, Color col) {
  setMode(M_FONT, fontTex_);
  uint32_t cc = col.packed();
  verts_.push_back({a.x, a.y, kWhiteU, kWhiteV, cc, 0});
  verts_.push_back({b.x, b.y, kWhiteU, kWhiteV, cc, 0});
  verts_.push_back({c.x, c.y, kWhiteU, kWhiteV, cc, 0});
}
void Draw2D::triangle(vec2 a, vec2 b, vec2 c, Color ca, Color cb, Color cc) {
  setMode(M_FONT, fontTex_);
  verts_.push_back({a.x, a.y, kWhiteU, kWhiteV, ca.packed(), 0});
  verts_.push_back({b.x, b.y, kWhiteU, kWhiteV, cb.packed(), 0});
  verts_.push_back({c.x, c.y, kWhiteU, kWhiteV, cc.packed(), 0});
}
void Draw2D::circle(float cx, float cy, float rad, Color c, int seg) {
  for (int i = 0; i < seg; i++) {
    float a0 = i * 2 * PI / seg, a1 = (i + 1) * 2 * PI / seg;
    triangle({cx, cy}, {cx + std::cos(a0) * rad, cy + std::sin(a0) * rad}, {cx + std::cos(a1) * rad, cy + std::sin(a1) * rad}, c);
  }
}
void Draw2D::ring(float cx, float cy, float rad, float th, Color c, int seg) {
  float r0 = rad - th;
  for (int i = 0; i < seg; i++) {
    float a0 = i * 2 * PI / seg, a1 = (i + 1) * 2 * PI / seg;
    vec2 p0(cx + std::cos(a0) * r0, cy + std::sin(a0) * r0), p1(cx + std::cos(a0) * rad, cy + std::sin(a0) * rad);
    vec2 p2(cx + std::cos(a1) * rad, cy + std::sin(a1) * rad), p3(cx + std::cos(a1) * r0, cy + std::sin(a1) * r0);
    triangle(p0, p1, p2, c);
    triangle(p0, p2, p3, c);
  }
}

float Draw2D::textWidth(const std::string& s, float scale) const {
  float w = 0;
  for (size_t i = 0; i < s.size();) w += g_glyphW[glyphOf(utf8Decode(s, i))] * scale;
  return w > 0 ? w - scale : 0;
}
float Draw2D::text(float x, float y, const std::string& s, float scale, Color c, bool shadow) {
  setMode(M_FONT, fontTex_);
  if (shadow) {
    Color sc(c.r / 4, c.g / 4, c.b / 4, c.a);
    text(x + scale, y + scale, s, scale, sc, false);
  }
  const float du = 8.0f / kAtlasW, dv = 8.0f / kAtlasH, pu = 1.0f / kAtlasW, pv = 1.0f / kAtlasH;
  float cx = x;
  for (size_t i = 0; i < s.size();) {
    int g = glyphOf(utf8Decode(s, i));
    float u0 = glyphU(g) + pu, v0 = glyphV(g, false) + pv;
    float gx = cx - g_glyphL[g] * scale;
    quad(gx, y, gx + 8 * scale, y + 8 * scale, u0, v0, u0 + du, v0 + dv, c, 0);
    cx += g_glyphW[g] * scale;
  }
  return cx - x;
}

void Draw2D::textOffsets(const std::string& s, float scale, std::vector<float>& out) const {
  out.assign(s.size() + 1, 0.0f);
  float cx = 0;
  for (size_t i = 0; i < s.size();) {
    size_t b = i;
    int g = glyphOf(utf8Decode(s, i));
    for (size_t k = b; k < i; k++) out[k] = cx;
    cx += g_glyphW[g] * scale;
  }
  out[s.size()] = cx;
}

size_t Draw2D::textHit(const std::string& s, float scale, float x) const {
  float cx = 0;
  for (size_t i = 0; i < s.size();) {
    size_t b = i;
    float w = g_glyphW[glyphOf(utf8Decode(s, i))] * scale;
    if (x < cx + w * 0.5f) return b;
    cx += w;
  }
  return s.size();
}

void Draw2D::line(vec2 a, vec2 b, float thick, Color c) {
  vec2 d = b - a;
  float len = std::sqrt(d.x * d.x + d.y * d.y);
  if (len < 1e-4f || c.a == 0) return;
  vec2 n(-d.y / len * thick * 0.5f, d.x / len * thick * 0.5f);
  setMode(M_FONT, fontTex_);
  uint32_t cc = c.packed();
  V p0{a.x + n.x, a.y + n.y, kWhiteU, kWhiteV, cc, 0}, p1{b.x + n.x, b.y + n.y, kWhiteU, kWhiteV, cc, 0};
  V p2{b.x - n.x, b.y - n.y, kWhiteU, kWhiteV, cc, 0}, p3{a.x - n.x, a.y - n.y, kWhiteU, kWhiteV, cc, 0};
  verts_.push_back(p0); verts_.push_back(p1); verts_.push_back(p2);
  verts_.push_back(p0); verts_.push_back(p2); verts_.push_back(p3);
}

// one under- or overline from x0 to x1, its top at y; dotted, dashed and wavy ones keep their rhythm from `phase`
// (the text's left edge) so that neighbouring runs line up
void Draw2D::decoLine(float x0, float x1, float y, float scale, uint8_t kind, Color c, float phase) {
  if (kind == LINE_NONE || c.a == 0 || x1 <= x0) return;
  const float t = std::max(1.0f, std::floor(scale + 0.25f));
  switch (kind) {
    case LINE_SOLID: rect({x0, y, x1 - x0, t}, c); break;
    case LINE_DOUBLE: {
      float h = std::max(1.0f, std::floor(scale * 0.5f + 0.25f));
      rect({x0, y, x1 - x0, h}, c);
      rect({x0, y + 2 * h, x1 - x0, h}, c);
      break;
    }
    case LINE_DOTTED:
    case LINE_DASHED: {
      float on = kind == LINE_DOTTED ? t : 3 * scale, period = kind == LINE_DOTTED ? 2 * t : 5 * scale;
      float start = phase + std::floor((x0 - phase) / period) * period;
      for (float px = start; px < x1; px += period) {
        float a = std::max(px, x0), b = std::min(px + on, x1);
        if (b > a) rect({a, y, b - a, t}, c);
      }
      break;
    }
    case LINE_WAVY: {
      // a zigzag one font pixel high, a wave every 4 font pixels
      float half = 2 * scale, amp = scale, th = std::max(1.0f, scale * 0.75f);
      float k0 = std::floor((x0 - phase) / half);
      for (float k = k0;; k += 1) {
        float ax = phase + k * half, bx = ax + half;
        if (ax >= x1) break;
        bool up = ((long long)k & 1) == 0;
        float ay = y + (up ? amp : 0) + th * 0.5f, by = y + (up ? 0 : amp) + th * 0.5f;
        // clip the stroke to [x0, x1]
        float ca = std::max(ax, x0), cb = std::min(bx, x1);
        if (cb <= ca) continue;
        float ya = ay + (by - ay) * (ca - ax) / half, yb = ay + (by - ay) * (cb - ax) / half;
        line({ca, ya}, {cb, yb}, th, c);
      }
      break;
    }
    default: break;
  }
}

float Draw2D::styledText(float x, float y, const std::string& s, float scale, const TextStyle& base, const std::vector<TextRun>& runs) {
  setMode(M_FONT, fontTex_);
  struct G { size_t byte; int g; float x, w; int st; };
  std::vector<G> gl;
  gl.reserve(s.size());
  // which run each byte belongs to (-1: the base style)
  std::vector<int> who(s.size(), -1);
  for (size_t r = 0; r < runs.size(); r++) {
    int a = std::max(0, runs[r].start), b = std::min((int)s.size(), runs[r].start + runs[r].len);
    for (int i = a; i < b; i++) who[(size_t)i] = (int)r;
  }
  float cx = x;
  for (size_t i = 0; i < s.size();) {
    size_t b = i;
    int g = glyphOf(utf8Decode(s, i));
    float w = g_glyphW[g] * scale;
    gl.push_back({b, g, cx, w, who[b]});
    cx += w;
  }
  auto style = [&](int st) -> const TextStyle& { return st < 0 ? base : runs[(size_t)st].style; };
  // gradients run across each run's whole width
  std::vector<float> rx0(runs.size() + 1, 1e30f), rx1(runs.size() + 1, -1e30f);
  for (const G& q : gl) {
    size_t k = (size_t)(q.st + 1);
    rx0[k] = std::min(rx0[k], q.x);
    rx1[k] = std::max(rx1[k], q.x + q.w - scale);
  }
  auto fillAt = [&](const TextStyle& ts, int st, float px) {
    if (ts.fill2.a == 0) return ts.fill;
    size_t k = (size_t)(st + 1);
    float t = rx1[k] > rx0[k] ? std::clamp((px - rx0[k]) / (rx1[k] - rx0[k]), 0.0f, 1.0f) : 0.0f;
    auto mix = [t](uint8_t a, uint8_t b) { return (uint8_t)std::lround(a + (b - a) * t); };
    return Color(mix(ts.fill.r, ts.fill2.r), mix(ts.fill.g, ts.fill2.g), mix(ts.fill.b, ts.fill2.b), mix(ts.fill.a, ts.fill2.a));
  };
  // spans: neighbouring letters of one run (for boxes and lines)
  auto spans = [&](auto&& fn) {
    for (size_t i = 0; i < gl.size();) {
      size_t j = i;
      while (j + 1 < gl.size() && gl[j + 1].st == gl[i].st) j++;
      fn(gl[i].st, gl[i].x, gl[j].x + gl[j].w - scale);
      i = j + 1;
    }
  };
  spans([&](int st, float a, float b) {
    const TextStyle& ts = style(st);
    if (ts.back.a) rect({a - scale, y - 3 * scale, b - a + 2 * scale, 14 * scale}, ts.back);
  });
  const float du = 8.0f / kAtlasW, dv = 8.0f / kAtlasH, pu = 1.0f / kAtlasW, pv = 1.0f / kAtlasH;
  const float ou = (float)kCell / kAtlasW, ov = (float)kCell / kAtlasH;
  for (const G& q : gl) {
    const TextStyle& ts = style(q.st);
    if (!ts.shadow || q.g == ' ') continue;
    Color l = fillAt(ts, q.st, q.x), r = fillAt(ts, q.st, q.x + 8 * scale);
    l = Color(l.r / 4, l.g / 4, l.b / 4, l.a);
    r = Color(r.r / 4, r.g / 4, r.b / 4, r.a);
    float u0 = glyphU(q.g) + pu, v0 = glyphV(q.g, false) + pv, gx = q.x - g_glyphL[q.g] * scale;
    quad2(gx + scale, y + scale, gx + 9 * scale, y + 9 * scale, u0, v0, u0 + du, v0 + dv, l, r);
  }
  for (const G& q : gl) {
    const TextStyle& ts = style(q.st);
    if (!ts.outline.a || q.g == ' ') continue;
    float u0 = glyphU(q.g), v0 = glyphV(q.g, true), gx = q.x - g_glyphL[q.g] * scale;
    quad(gx - scale, y - scale, gx + 9 * scale, y + 9 * scale, u0, v0, u0 + ou, v0 + ov, ts.outline, 0);
  }
  for (const G& q : gl) {
    if (q.g == ' ') continue;
    const TextStyle& ts = style(q.st);
    float u0 = glyphU(q.g) + pu, v0 = glyphV(q.g, false) + pv, gx = q.x - g_glyphL[q.g] * scale;
    quad2(gx, y, gx + 8 * scale, y + 8 * scale, u0, v0, u0 + du, v0 + dv, fillAt(ts, q.st, gx), fillAt(ts, q.st, gx + 8 * scale));
  }
  spans([&](int st, float a, float b) {
    const TextStyle& ts = style(st);
    decoLine(a, b, y + 9 * scale, scale, ts.underKind, ts.under, x);
    decoLine(a, b, y - 3 * scale, scale, ts.overKind, ts.over, x);
  });
  return cx - x;
}

void Draw2D::textCentered(Rect r, const std::string& s, float scale, Color c, bool shadow) {
  float w = textWidth(s, scale);
  text(std::floor(r.cx() - w / 2), std::floor(r.cy() - 4 * scale), s, scale, c, shadow);
}
void Draw2D::image(Rect r, GLuint tex, Color tint, float u0, float v0, float u1, float v1) {
  setMode(M_IMAGE, tex);
  quad(r.x, r.y, r.x + r.w, r.y + r.h, u0, v0, u1, v1, tint, 0);
}
void Draw2D::pushClip(Rect r) {
  flush();
  if (!clips_.empty()) {
    Rect p = clips_.back();
    float x0 = std::max(p.x, r.x), y0 = std::max(p.y, r.y), x1 = std::min(p.r(), r.r()), y1 = std::min(p.b(), r.b());
    r = {x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0)};
  }
  clips_.push_back(r);
  glEnable(GL_SCISSOR_TEST);
  scissor(r);
}
void Draw2D::popClip() {
  flush();
  clips_.pop_back();
  if (clips_.empty()) glDisable(GL_SCISSOR_TEST);
  else scissor(clips_.back());
}
