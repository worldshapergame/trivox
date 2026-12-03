#include "gfx/draw2d.h"
#include "core/util.h"
#include <cmath>

namespace {
#include "font8x8_basic.h"
int g_glyphW[128];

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

  // font atlas 128x64, 16 glyphs per row. glyph 127 is solid white (used for rectangles).
  std::vector<uint8_t> px(128 * 64 * 4, 0);
  for (int g = 0; g < 128; g++) {
    int gx = (g % 16) * 8, gy = (g / 16) * 8;
    int maxCol = -1;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++) {
        bool on = g == 127 ? true : ((font8x8_basic[g][y] >> x) & 1);
        if (on && g != 127) maxCol = x > maxCol ? x : maxCol;
        uint8_t* p = &px[((gy + y) * 128 + gx + x) * 4];
        p[0] = p[1] = p[2] = 255;
        p[3] = on ? 255 : 0;
      }
    g_glyphW[g] = maxCol < 0 ? 4 : maxCol + 2;
  }
  glGenTextures(1, &fontTex_);
  glBindTexture(GL_TEXTURE_2D, fontTex_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 128, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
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

static const float kWhiteU = (15 * 8 + 4) / 128.0f, kWhiteV = (7 * 8 + 4) / 64.0f;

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
  for (unsigned char ch : s) w += (ch < 128 ? g_glyphW[ch] : 6) * scale;
  return w > 0 ? w - scale : 0;
}
float Draw2D::text(float x, float y, const std::string& s, float scale, Color c, bool shadow) {
  setMode(M_FONT, fontTex_);
  if (shadow) {
    Color sc(c.r / 4, c.g / 4, c.b / 4, c.a);
    text(x + scale, y + scale, s, scale, sc, false);
  }
  float cx = x;
  for (unsigned char ch : s) {
    if (ch >= 128) ch = '?';
    float u0 = (ch % 16) * 8 / 128.0f, v0 = (ch / 16) * 8 / 64.0f;
    quad(cx, y, cx + 8 * scale, y + 8 * scale, u0, v0, u0 + 8 / 128.0f, v0 + 8 / 64.0f, c, 0);
    cx += g_glyphW[ch] * scale;
  }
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
