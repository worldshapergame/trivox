#include "ui/ui.h"
#include "core/util.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <algorithm>

UI* g_ui = nullptr;

void UI::pointerDown(int64_t pid, float x, float y) {
  x -= ox; y -= oy;
  if (pid == 1) { hasHover = true; hoverX = x; hoverY = y; }
  for (auto& p : ptrs_)
    if (p.id == pid && !p.released) { p.x = x; p.y = y; return; }
  Pointer p;
  p.id = pid; p.x = p.sx = x; p.y = p.sy = y; p.startTime = nowSeconds();
  ptrs_.push_back(p);
}
void UI::pointerMove(int64_t pid, float x, float y) {
  x -= ox; y -= oy;
  if (pid == 1) { hasHover = true; hoverX = x; hoverY = y; }
  for (auto& p : ptrs_)
    if (p.id == pid && !p.released) {
      p.dx += x - p.x; p.dy += y - p.y;
      p.x = x; p.y = y;
      if (p.totalDist() > u(5)) p.moved = true;
    }
}
void UI::pointerUp(int64_t pid, float x, float y) {
  x -= ox; y -= oy;
  for (auto& p : ptrs_)
    if (p.id == pid && !p.released) {
      p.dx += x - p.x; p.dy += y - p.y;
      p.x = x; p.y = y;
      p.released = true;
    }
}
void UI::textInput(const char* t) { if (focus_) textBuf_ += t; }
void UI::keyPressed(int key, int mods, bool repeat) {
  if (!focus_) return;
  keys_.push_back({key, mods, repeat});
  if (keys_.size() > 64) keys_.erase(keys_.begin());
  if (key == SDLK_BACKSPACE) pendingBackspace_++;
  if (key == SDLK_RETURN || key == SDLK_KP_ENTER) pendingEnter_ = true;
}

void UI::beginFrame(int w, int h, Rect safe, double t) {
  fw = w; fh = h;
  ox = std::floor(safe.x); oy = std::floor(safe.y);
  sw = std::max(1, (int)safe.w); sh = std::max(1, (int)safe.h);
  time = t;
  frame++;
  s = std::max(1.0f, std::min(sw, sh) / 360.0f * guiScale);
  fontScale = std::max(1.0f, std::floor(s + 0.25f));
  // small text: at least one screen pixel per font pixel per unit of display density (about 1.5 mm tall glyphs on
  // a phone), and on phones at least three quarters of the normal size
  textMin = std::max(1.0f, std::round(density));
#if defined(__ANDROID__)
  textMin = std::max(textMin, std::ceil(fontScale * 0.75f));
#endif
  textMin = std::min(textMin, fontScale);
  d.begin(w, h, ox, oy);
}

void UI::endFrame() {
  d.end();
  for (auto& p : ptrs_) {
    if (p.justPressed) {
      p.owner = p.candidate;
      p.capturedFrame = frame;
      p.justPressed = false;
    }
    p.dx = p.dy = 0;
  }
  ptrs_.erase(std::remove_if(ptrs_.begin(), ptrs_.end(), [&](const Pointer& p) { return p.released && p.capturedFrame < frame; }),
              ptrs_.end());
  tapped_.clear();
  keys_.clear();  // (keys nobody took this frame)
  if (drag.dropped) drag = Drag();
  wheelDelta_ = 0;
}

WidgetId UI::id(const char* name, int idx) const {
  uint64_t h = hash64(name, strlen(name), (uint64_t)idx * 0x9E3779B97F4A7C15ull);
  return h ? h : 1;
}
void UI::hit(WidgetId wid, Rect r) {
  for (auto& p : ptrs_)
    if (p.justPressed && r.contains(p.sx, p.sy)) p.candidate = wid;
}
Pointer* UI::owned(WidgetId wid) {
  for (auto& p : ptrs_)
    if (!p.justPressed && p.owner == wid) return &p;
  return nullptr;
}
bool UI::anyPress(Rect r) const {
  for (auto& p : ptrs_)
    if (p.justPressed && r.contains(p.sx, p.sy)) return true;
  return false;
}
void UI::unfocus() { focus_ = kNoWidget; textBuf_.clear(); keys_.clear(); pendingBackspace_ = 0; pendingEnter_ = false; }

void UI::panel(Rect r, Color c) {
  d.rect(r, c);
  d.rectOutline(r, std::max(1.0f, std::floor(s * 0.5f)), theme.border);
}
float UI::textPx(float mul) const {
  float p = std::max(1.0f, std::floor(fontScale * mul));
  return mul < 1 ? std::max(p, textMin) : p;
}
void UI::label(float x, float y, const std::string& t, Color c, float mul) { d.text(x, y, t, textPx(mul), c); }
void UI::labelCentered(Rect r, const std::string& t, Color c, float mul) { d.textCentered(r, t, textPx(mul), c); }
std::vector<std::string> UI::wrap(const std::string& t, float w, float px) const {
  std::vector<std::string> out;
  std::string line;
  size_t i = 0;
  while (i <= t.size()) {
    size_t sp = t.find(' ', i);
    if (sp == std::string::npos) sp = t.size();
    std::string word = t.substr(i, sp - i);
    std::string cand = line.empty() ? word : line + " " + word;
    if (!line.empty() && d.textWidth(cand, px) > w) {
      out.push_back(line);
      line = word;
    } else {
      line = cand;
    }
    i = sp + 1;
  }
  if (!line.empty() || out.empty()) out.push_back(line);
  return out;
}
float UI::paragraph(float x, float y, float w, const std::string& t, Color c, float mul, Color back) {
  float px = textPx(mul), lineH = std::max(10 * px, u(8));
  auto lines = wrap(t, w, px);
  for (size_t k = 0; k < lines.size(); k++) {
    if (back.a) d.rect({x - px * 2, y + k * lineH - px, d.textWidth(lines[k], px) + px * 4, lineH}, back);
    d.text(x, y + k * lineH, lines[k], px, c);
  }
  return lines.size() * lineH;
}

bool UI::button(WidgetId wid, Rect r, const std::string& lbl, bool enabled, bool highlighted) {
  if (enabled) hit(wid, r);
  Pointer* p = owned(wid);
  bool pressed = p && r.contains(p->x, p->y);
  Color bg = !enabled ? Color(60, 60, 64) : pressed ? theme.buttonDown : highlighted ? theme.accent : theme.button;
  float b = std::max(1.0f, std::floor(s * 0.5f));
  d.rect(r, theme.border);
  d.rect(r.shrink(b), bg);
  d.rect({r.x + b, r.y + b, r.w - 2 * b, b}, Color(255, 255, 255, pressed ? 20 : 60));
  d.rect({r.x + b, r.b() - 2 * b, r.w - 2 * b, b}, Color(0, 0, 0, 70));
  d.textCentered(r, lbl, fontScale, enabled ? theme.text : theme.textDim);
  return p && p->released && r.contains(p->x, p->y) && enabled;
}

bool UI::iconButton(WidgetId wid, Rect r, std::function<void(Rect)> drawIcon, bool active) {
  hit(wid, r);
  Pointer* p = owned(wid);
  bool pressed = p && r.contains(p->x, p->y);
  float b = std::max(1.0f, std::floor(s * 0.5f));
  d.rect(r, Color(0, 0, 0, 120));
  d.rect(r.shrink(b), pressed ? Color(255, 255, 255, 90) : active ? Color(98, 168, 84, 170) : Color(255, 255, 255, 35));
  if (drawIcon) drawIcon(r);
  return p && p->released && r.contains(p->x, p->y);
}

bool UI::toggle(WidgetId wid, Rect r, const std::string& lbl, bool& value) {
  bool clicked = button(wid, r, lbl + (value ? ": ON" : ": OFF"), true, value);
  if (clicked) value = !value;
  return clicked;
}

bool UI::slider(WidgetId wid, Rect r, const std::string& lbl, float& value, float mn, float mx, const char* fmt) {
  hit(wid, r);
  Pointer* p = owned(wid);
  bool changed = false;
  float b = std::max(1.0f, std::floor(s * 0.5f));
  if (p) {
    float t = clampf((p->x - r.x - u(3)) / (r.w - u(6)), 0, 1);
    float nv = mn + (mx - mn) * t;
    if (nv != value) { value = nv; changed = true; }
  }
  d.rect(r, theme.border);
  d.rect(r.shrink(b), Color(50, 50, 58));
  float t = (value - mn) / (mx - mn);
  float kx = r.x + u(3) + t * (r.w - u(6));
  d.rect({r.x + b, r.y + b, kx - r.x - b, r.h - 2 * b}, Color(70, 110, 64));
  d.rect({kx - u(3), r.y, u(6), r.h}, theme.border);
  d.rect({kx - u(3) + b, r.y + b, u(6) - 2 * b, r.h - 2 * b}, p ? theme.buttonHi : Color(170, 170, 180));
  char val[64];
  snprintf(val, sizeof val, fmt, value);
  d.textCentered(r, *fmt ? lbl + ": " + val : lbl, fontScale, theme.text);  // empty fmt: the label says it all
  return changed;
}

bool UI::sliderInt(WidgetId wid, Rect r, const std::string& lbl, int& value, int mn, int mx, const char* fmt) {
  float f = (float)value;
  slider(wid, r, lbl, f, (float)mn, (float)mx, fmt);
  int nv = (int)std::lround(f);
  bool ch = nv != value;
  value = nv;
  return ch;
}

bool UI::cycle(WidgetId wid, Rect r, const std::string& lbl, int& value, const std::vector<std::string>& opts) {
  if (opts.empty()) return false;
  value = std::clamp(value, 0, (int)opts.size() - 1);
  if (button(wid, r, lbl + ": " + opts[(size_t)value])) { value = (value + 1) % (int)opts.size(); return true; }
  return false;
}

bool UI::textField(WidgetId wid, Rect r, std::string& value, const std::string& placeholder, size_t maxLen) {
  hit(wid, r);
  Pointer* p = owned(wid);
  if (p && p->released && r.contains(p->x, p->y)) { focus_ = wid; textBuf_.clear(); }
  bool changed = false, enter = false;
  if (focus_ == wid) {
    if (!textBuf_.empty()) {
      for (char c : textBuf_) if ((unsigned char)c >= 32 && value.size() < maxLen) value += c;
      textBuf_.clear();
      changed = true;
    }
    while (pendingBackspace_ > 0 && !value.empty()) {
      // remove one UTF-8 codepoint
      size_t n = value.size() - 1;
      while (n > 0 && ((unsigned char)value[n] & 0xC0) == 0x80) n--;
      value.erase(n);
      pendingBackspace_--;
      changed = true;
    }
    pendingBackspace_ = 0;
    if (pendingEnter_) { enter = true; pendingEnter_ = false; unfocus(); }
  }
  float b = std::max(1.0f, std::floor(s * 0.5f));
  d.rect(r, focus_ == wid ? theme.accent : theme.border);
  d.rect(r.shrink(b), Color(12, 12, 16));
  d.pushClip(r.shrink(b));
  std::string shown = value;
  bool caret = focus_ == wid && std::fmod(time, 1.0) < 0.5;
  if (shown.empty() && focus_ != wid) d.text(r.x + u(3), r.cy() - 4 * fontScale, placeholder, fontScale, theme.textDim, false);
  else {
    float tw = d.textWidth(shown, fontScale);
    float tx = r.x + u(3);
    if (tw > r.w - u(8)) tx = r.r() - u(5) - tw;
    d.text(tx, r.cy() - 4 * fontScale, shown + (caret ? "_" : ""), fontScale, theme.text, false);
  }
  d.popClip();
  return changed || enter;
}

float UI::scrollBegin(WidgetId wid, Rect r, Scroll& sc) {
  hit(wid, r);
  Pointer* p = owned(wid);
  if (p) {
    if (p->moved) {
      sc.offset -= p->dy;
      sc.velocity = -p->dy;
      sc.dragging = wid;
    }
    if (p->released) {
      if (!p->moved) tapped_.push_back({wid, Rect{p->x, p->y, 0, 0}});
      sc.dragging = 0;
    }
  } else {
    sc.offset += sc.velocity;
    sc.velocity *= 0.9f;
    if (std::fabs(sc.velocity) < 0.1f) sc.velocity = 0;
  }
  if (wheelDelta_ != 0 && r.contains(wheelX_, wheelY_)) sc.offset -= wheelDelta_ * u(20);
  sc.offset = clampf(sc.offset, 0, std::max(0.0f, sc.contentH - r.h));
  d.pushClip(r);
  return sc.offset;
}
void UI::scrollEnd(Rect r, Scroll& sc, float contentH) {
  d.popClip();
  sc.contentH = contentH;
  if (contentH > r.h) {
    float barH = std::max(u(8), r.h * r.h / contentH);
    float t = sc.offset / (contentH - r.h);
    d.rect({r.r() - u(2), r.y + t * (r.h - barH), u(2), barH}, Color(255, 255, 255, 90));
  }
}
bool UI::scrollTapped(WidgetId wid, float& tx, float& ty) {
  for (auto& t : tapped_)
    if (t.first == wid) { tx = t.second.x; ty = t.second.y; return true; }
  return false;
}
