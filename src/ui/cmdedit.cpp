// The command editor: see cmdedit.h.
#include "ui/cmdedit.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include "cmd/highlight.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "core/utf8.h"

namespace {
bool wordChar(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

Color kindColor(const cmd::Suggestion& s, const Registry& reg) {
  using namespace cmd;
  switch (s.kind) {
    case SK_VERB: return Color(255, 200, 64);
    case SK_TEXTURE: return texColor(reg, s.tex);
    case SK_MODEL: return Color(96, 224, 240);
    case SK_MIX: return Color(226, 164, 226);
    case SK_COLOUR: return colourWordColor((uint32_t)std::max(0, s.rgb));
    case SK_PLACE: return Color(186, 148, 255);
    case SK_PLAYER: return Color(255, 146, 202);
    case SK_VARIABLE:
    case SK_DEFINITION: return Color(218, 200, 255);
    case SK_FLAG: return Color(236, 218, 150);
    case SK_KEYWORD: return Color(190, 196, 208);
    default: return Color(226, 229, 234);
  }
}
}  // namespace

void CmdEditor::setText(const std::string& t, const Registry& reg) {
  text = t.size() > maxLen ? t.substr(0, maxLen) : t;
  caret = anchor = text.size();
  histPos_ = -1;
  changed(reg);
}

void CmdEditor::refresh(const Registry& reg) {
  if (isCommand()) {
    cmd::ParseOpts o;
    o.chat = !commands;
    o.isDefinition = isDefinition;
    script = cmd::parse(reg, text, o);
    cmd::highlight(*script, reg, runs);
    comp = cmd::complete(*script, reg, (int)caret, ctx, 40);
    // the word at the caret is still being written: it is not shown as wrong yet
    if (comp.to > comp.from && (int)caret >= comp.from && (int)caret <= comp.to) cmd::quietErrors(runs, comp.from, comp.to);
    // a list holding only the word already written says nothing
    if (comp.items.size() == 1 && comp.items[0].from < 0 &&
        cmd::normName(comp.items[0].text) == cmd::normName(text.substr((size_t)comp.from, (size_t)(comp.to - comp.from))))
      comp.items.clear();
  } else {
    script.reset();
    runs.clear();
    comp = cmd::Completion();
  }
  if (sel >= (int)comp.items.size()) sel = -1;
}

void CmdEditor::changed(const Registry& reg) {
  if (!tabbing_) tabIdx_ = -1;
  listHidden_ = false;
  sel = -1;
  listTop_ = 0;
  refresh(reg);
}

void CmdEditor::erase(size_t a, size_t b) {
  if (a > b) std::swap(a, b);
  b = std::min(b, text.size());
  if (a >= b) return;
  text.erase(a, b - a);
  caret = anchor = a;
}

void CmdEditor::moveCaret(size_t to, bool extend) {
  caret = std::min(to, text.size());
  if (!extend) anchor = caret;
}

void CmdEditor::insertText(const std::string& s, const Registry& reg) {
  std::string clean;
  for (size_t i = 0; i < s.size(); i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '\r') continue;
    if (c == '\n') {
      if (multiline) clean += '\n';
      else if (!clean.empty() && clean.back() != ' ') clean += "; ";  // (one line: a new line ends a statement)
      continue;
    }
    if (c == '\t') c = ' ';
    if (c >= 32) clean += (char)c;
  }
  if (anchor != caret) erase(anchor, caret);
  if (text.size() + clean.size() > maxLen) clean.resize(maxLen > text.size() ? maxLen - text.size() : 0);
  while (!clean.empty() && ((unsigned char)clean.back() & 0xC0) == 0x80) clean.pop_back();  // (no half letters)
  text.insert(caret, clean);
  caret = anchor = caret + clean.size();
  changed(reg);
}

void CmdEditor::accept(size_t i, const Registry& reg) {
  if (i >= comp.items.size()) return;
  int c = 0;
  text = cmd::applySuggestion(text, comp, comp.items[i], c);
  if (text.size() > maxLen) text.resize(maxLen);
  caret = anchor = std::min((size_t)c, text.size());
  changed(reg);
}

void CmdEditor::completeWord(const Registry& reg, int dir) {
  if (!isCommand()) return;
  if (tabIdx_ >= 0 && !tabComp_.items.empty()) {
    // again: the text as it was before the first Tab, with the next suggestion
    int n = (int)tabComp_.items.size();
    tabIdx_ = ((tabIdx_ + dir) % n + n) % n;
  } else {
    if (comp.items.empty()) return;
    tabBase_ = text;
    tabCaret_ = caret;
    tabComp_ = comp;
    tabIdx_ = sel >= 0 ? sel : 0;
  }
  int c = 0;
  text = cmd::applySuggestion(tabBase_, tabComp_, tabComp_.items[(size_t)tabIdx_], c);
  caret = anchor = std::min((size_t)c, text.size());
  tabbing_ = true;
  changed(reg);
  tabbing_ = false;
}

bool CmdEditor::escape() {
  if (!listOpen()) return false;
  listHidden_ = true;
  sel = -1;
  return true;
}

void CmdEditor::showHistory(int pos, const Registry& reg) {
  if (!history || history->empty()) return;
  int n = (int)history->size();
  pos = std::clamp(pos, -1, n - 1);
  if (pos == histPos_) return;
  if (histPos_ < 0) histDraft_ = text;
  histPos_ = pos;
  text = pos < 0 ? histDraft_ : (*history)[(size_t)(n - 1 - pos)];
  caret = anchor = text.size();
  int keep = histPos_;
  changed(reg);
  histPos_ = keep;
  listHidden_ = true;  // (an old line: no list over it until it is edited)
}

int CmdEditor::input(UI& ui, const Registry& reg) {
  std::string typed = ui.takeText();
  if (!typed.empty()) {
    histPos_ = -1;
    insertText(typed, reg);
  }
  int sent = 0;
  for (const KeyEv& k : ui.takeKeys()) {
    if (k.key != SDLK_UP && k.key != SDLK_DOWN && k.key != SDLK_PAGEUP && k.key != SDLK_PAGEDOWN) wantX_ = -1;
    const bool ctrl = k.mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI), shift = k.mods & SDL_KMOD_SHIFT;
    switch (k.key) {
      case SDLK_LEFT:
        if (!shift && anchor != caret) moveCaret(std::min(anchor, caret), false);
        else if (ctrl) {
          size_t p = caret;
          while (p > 0 && !wordChar((unsigned char)text[p - 1])) p--;
          while (p > 0 && wordChar((unsigned char)text[p - 1])) p--;
          moveCaret(p, shift);
        } else moveCaret(utf8Prev(text, caret), shift);
        refresh(reg);
        break;
      case SDLK_RIGHT:
        if (!shift && anchor != caret) moveCaret(std::max(anchor, caret), false);
        else if (ctrl) {
          size_t p = caret;
          while (p < text.size() && !wordChar((unsigned char)text[p])) p++;
          while (p < text.size() && wordChar((unsigned char)text[p])) p++;
          moveCaret(p, shift);
        } else moveCaret(utf8Next(text, caret), shift);
        refresh(reg);
        break;
      case SDLK_HOME:
        if (multiline && !ctrl) {
          size_t p = caret;
          while (p > 0 && text[p - 1] != '\n') p--;
          moveCaret(p, shift);
        } else moveCaret(0, shift);
        refresh(reg);
        break;
      case SDLK_END:
        if (multiline && !ctrl) {
          size_t p = text.find('\n', caret);
          moveCaret(p == std::string::npos ? text.size() : p, shift);
        } else moveCaret(text.size(), shift);
        refresh(reg);
        break;
      case SDLK_BACKSPACE:
        if (anchor != caret) erase(anchor, caret);
        else if (ctrl) {
          size_t p = caret;
          while (p > 0 && text[p - 1] == ' ') p--;
          while (p > 0 && wordChar((unsigned char)text[p - 1])) p--;
          if (p == caret && p > 0) p = utf8Prev(text, p);
          erase(p, caret);
        } else if (caret > 0) erase(utf8Prev(text, caret), caret);
        histPos_ = -1;
        changed(reg);
        break;
      case SDLK_DELETE:
        if (anchor != caret) erase(anchor, caret);
        else if (ctrl) {
          size_t p = caret;
          while (p < text.size() && text[p] == ' ') p++;
          while (p < text.size() && wordChar((unsigned char)text[p])) p++;
          if (p == caret && p < text.size()) p = utf8Next(text, p);
          erase(caret, p);
        } else if (caret < text.size()) erase(caret, utf8Next(text, caret));
        histPos_ = -1;
        changed(reg);
        break;
      case SDLK_A:
        if (ctrl) { anchor = 0; caret = text.size(); }
        break;
      case SDLK_C:
      case SDLK_X:
        if (ctrl) {
          size_t a = std::min(anchor, caret), b = std::max(anchor, caret);
          std::string part = a == b ? text : text.substr(a, b - a);  // (nothing selected: the whole line)
          SDL_SetClipboardText(part.c_str());
          if (k.key == SDLK_X) {
            if (a == b) { text.clear(); caret = anchor = 0; }
            else erase(a, b);
            changed(reg);
          }
        }
        break;
      case SDLK_V:
        if (ctrl) {
          char* clip = SDL_GetClipboardText();
          if (clip) {
            insertText(clip, reg);
            SDL_free(clip);
          }
        }
        break;
      case SDLK_TAB: completeWord(reg, shift ? -1 : 1); break;
      case SDLK_UP:
      case SDLK_DOWN: {
        bool down = k.key == SDLK_DOWN;
        if (multiline) {
          // through the suggestions while a word is being typed (or one is picked), else from line to line
          bool typing = comp.to > comp.from && caret == (size_t)comp.to;
          if (listOpen() && (sel >= 0 || typing)) {
            int n = (int)comp.items.size();
            sel = down ? (sel + 1) % n : (sel <= 0 ? n - 1 : sel - 1);
          } else {
            moveLine(down ? 1 : -1, shift, nullptr, lastPx_);
            refresh(reg);
          }
          break;
        }
        // lines sent before: Up on an empty line (or one with only /, as the chat opens for a command), and both
        // keys while one is shown; otherwise through the suggestions
        const bool old = histPos_ >= 0 || (!down && blank() && sel < 0 && history && !history->empty());
        if (!old && listOpen()) {
          int n = (int)comp.items.size();
          sel = down ? (sel + 1) % n : (sel <= 0 ? n - 1 : sel - 1);
        } else {
          showHistory(down ? histPos_ - 1 : histPos_ + 1, reg);
        }
        break;
      }
      case SDLK_PAGEUP:
      case SDLK_PAGEDOWN:
        if (multiline) {
          for (int i = 0; i < 10; i++) moveLine(k.key == SDLK_PAGEDOWN ? 1 : -1, shift, nullptr, lastPx_);
          refresh(reg);
        } else showHistory(k.key == SDLK_PAGEUP ? histPos_ + 1 : histPos_ - 1, reg);
        break;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
        if (listOpen() && sel >= 0) accept((size_t)sel, reg);
        else if (multiline && !ctrl) insertText("\n", reg);
        else sent = 1;
        break;
      default: break;
    }
    if (sent) break;
  }
  return sent;
}

void CmdEditor::draw(UI& ui, WidgetId wid, Rect r, float px, bool focused) {
  Draw2D& d = ui.d;
  ui.hit(wid, r);
  float b = std::max(1.0f, std::floor(ui.s * 0.5f));
  d.rect(r, focused ? ui.theme.accent : ui.theme.border);
  d.rect(r.shrink(b), Color(12, 12, 16, 235));
  Rect in{r.x + ui.u(3), r.y, r.w - ui.u(6), r.h};
  std::vector<float> xs;
  d.textOffsets(text, px, xs);
  float caretX = xs.empty() ? 0 : xs[std::min(caret, xs.size() - 1)];
  float margin = std::min(in.w * 0.25f, 24 * px);
  if (caretX - scroll_ > in.w - margin) scroll_ = caretX - in.w + margin;
  if (caretX - scroll_ < margin) scroll_ = std::max(0.0f, caretX - margin);
  float x0 = in.x - scroll_, y = std::floor(r.cy() - 4 * px);
  // a tap moves the caret
  if (Pointer* p = ui.owned(wid))
    if (p->released && !p->moved && r.contains(p->x, p->y)) {
      caret = anchor = d.textHit(text, px, p->x - x0);
      sel = -1;
    }
  d.pushClip(r.shrink(b));
  if (anchor != caret && !xs.empty()) {
    float a = xs[std::min(std::min(anchor, caret), xs.size() - 1)], e = xs[std::min(std::max(anchor, caret), xs.size() - 1)];
    d.rect({x0 + a, y - 3 * px, e - a, 14 * px}, Color(70, 110, 200, 150));
  }
  if (text.empty() && !focused)
    d.text(in.x, y, commands ? "Commands" : "Say something, or /help", px, ui.theme.textDim, false);
  else if (isCommand())
    d.styledText(x0, y, text, px, cmd::textBase(), runs);
  else
    d.text(x0, y, text, px, ui.theme.text, true);
  // the grey rest of the line: the rest of the best word, then what the command still needs
  if (focused && caret == text.size() && !comp.ghost.empty() && isCommand() && !listHidden_) {
    float gx = x0 + (xs.empty() ? 0 : xs.back());
    d.text(gx, y, comp.ghost, px, Color(150, 156, 170, 150), false);
  }
  if (focused && std::fmod(ui.time, 1.0) < 0.6) {
    float cw = std::max(1.0f, std::floor(px * 0.5f + 0.5f));
    d.rect({x0 + caretX - cw * 0.5f, y - 2 * px, cw, 12 * px}, Color(255, 255, 255, 230));
  }
  d.popClip();
}

int CmdEditor::lineCount() const { return 1 + (int)std::count(text.begin(), text.end(), '\n'); }

// the text's lines wrapped to the width (at the last space that fits, else anywhere)
void CmdEditor::layout(Draw2D& d, float w, float px) {
  if (layoutText_ == text && layoutW_ == w && layoutPx_ == px && !vlines_.empty()) return;
  layoutText_ = text;
  layoutW_ = w;
  layoutPx_ = px;
  vlines_.clear();
  std::vector<float> xs;
  size_t a = 0;
  for (;;) {
    size_t e = text.find('\n', a);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(a, e - a);
    d.textOffsets(line, px, xs);
    size_t s0 = 0;
    for (;;) {
      size_t k = s0;
      while (k < line.size() && xs[k + 1] - xs[s0] <= w) k++;
      if (k >= line.size()) {
        vlines_.push_back({a + s0, a + line.size()});
        break;
      }
      size_t br = k;
      for (size_t q = k; q > s0 + 1; q--)
        if (line[q - 1] == ' ') { br = q; break; }
      if (br <= s0) br = s0 + 1;
      while (br < line.size() && ((unsigned char)line[br] & 0xC0) == 0x80) br++;  // (no half letters)
      vlines_.push_back({a + s0, a + br});
      s0 = br;
    }
    if (e >= text.size()) break;
    a = e + 1;
  }
}

int CmdEditor::vlineOf(size_t pos) const {
  // the last line starting at or before pos (a caret at a wrapped line's end shows at the next one's start)
  int lo = 0, hi = (int)vlines_.size() - 1;
  while (lo < hi) {
    int mid = (lo + hi + 1) / 2;
    if (vlines_[(size_t)mid].a <= pos) lo = mid;
    else hi = mid - 1;
  }
  return std::max(0, lo);
}

void CmdEditor::moveLine(int dir, bool extend, Draw2D* d, float px) {
  (void)d;
  if (vlines_.empty() || layoutText_ != text) {  // (not laid out yet: by whole lines)
    size_t ls = caret;
    while (ls > 0 && text[ls - 1] != '\n') ls--;
    size_t col = caret - ls;
    if (dir < 0) {
      if (ls == 0) { moveCaret(0, extend); return; }
      size_t ps = ls - 1;
      while (ps > 0 && text[ps - 1] != '\n') ps--;
      moveCaret(std::min(ps + col, ls - 1), extend);
    } else {
      size_t e = text.find('\n', caret);
      if (e == std::string::npos) { moveCaret(text.size(), extend); return; }
      size_t ne = text.find('\n', e + 1);
      if (ne == std::string::npos) ne = text.size();
      moveCaret(std::min(e + 1 + col, ne), extend);
    }
    return;
  }
  if (!lastD_) return;
  const Draw2D& dd = *lastD_;
  int li = vlineOf(caret);
  const VLine& cur = vlines_[(size_t)li];
  if (wantX_ < 0) wantX_ = dd.textWidth(text.substr(cur.a, caret - cur.a), px);
  int to = li + dir;
  if (to < 0) { moveCaret(0, extend); return; }
  if (to >= (int)vlines_.size()) { moveCaret(text.size(), extend); return; }
  const VLine& nl = vlines_[(size_t)to];
  size_t hit = nl.a + dd.textHit(text.substr(nl.a, nl.b - nl.a), px, wantX_);
  moveCaret(hit, extend);
}

Rect CmdEditor::drawMulti(UI& ui, WidgetId wid, Rect r, float px, bool focused) {
  Draw2D& d = ui.d;
  lastPx_ = px;
  lastD_ = &d;
  ui.hit(wid, r);
  float b = std::max(1.0f, std::floor(ui.s * 0.5f));
  d.rect(r, focused ? ui.theme.accent : ui.theme.border);
  d.rect(r.shrink(b), Color(12, 12, 16, 235));
  const float lineH = std::floor(13 * px), gutter = d.textWidth("000", px * 0.75f) + px * 3;
  Rect in{r.x + gutter + ui.u(2), r.y + ui.u(2), r.w - gutter - ui.u(6), r.h - ui.u(4)};
  layout(d, std::max(px * 20, in.w - px * 2), px);
  const int n = (int)vlines_.size();
  const float contentH = n * lineH;
  // dragging scrolls; the caret stays in view when it moves
  Pointer* p = ui.owned(wid);
  if (p && p->moved && !p->released) scrollY_ -= p->dy;
  int cl = vlineOf(caret);
  if (caret != lastCaret_) {
    lastCaret_ = caret;
    float cy = cl * lineH;
    if (cy < scrollY_) scrollY_ = cy;
    if (cy + lineH > scrollY_ + in.h) scrollY_ = cy + lineH - in.h;
  }
  scrollY_ = std::clamp(scrollY_, 0.0f, std::max(0.0f, contentH - in.h));
  const float top = in.y - scrollY_;
  // a tap moves the caret
  if (p && p->released && !p->moved && r.contains(p->x, p->y) && n > 0) {
    int li = std::clamp((int)std::floor((p->y - top) / lineH), 0, n - 1);
    const VLine& v = vlines_[(size_t)li];
    caret = anchor = v.a + d.textHit(text.substr(v.a, v.b - v.a), px, p->x - in.x);
    lastCaret_ = caret;
    wantX_ = -1;
    sel = -1;
  }
  d.pushClip(r.shrink(b));
  if (text.empty() && !focused) d.text(in.x, in.y + 3 * px, "Commands, one or more a line", px, ui.theme.textDim, false);
  size_t sa = std::min(anchor, caret), sb = std::max(anchor, caret);
  int first = std::max(0, (int)std::floor(scrollY_ / lineH)), last = std::min(n - 1, (int)std::ceil((scrollY_ + in.h) / lineH));
  std::vector<TextRun> sub;
  // (numbers for the lines of text, not the wrapped ones)
  int hardLine = n > 0 ? 1 + (int)std::count(text.begin(), text.begin() + (long)vlines_[(size_t)first].a, '\n') : 1;
  for (int i = first; i <= last; i++) {
    const VLine& v = vlines_[(size_t)i];
    float y = top + i * lineH + 3 * px;
    bool startsLine = i == 0 || (v.a > 0 && text[v.a - 1] == '\n');
    if (startsLine && i > first) hardLine++;
    if (startsLine) {
      std::string ln = std::to_string(hardLine);
      float lpx = std::max(1.0f, std::floor(px * 0.75f));
      d.text(r.x + gutter - d.textWidth(ln, lpx) - px, y + 2 * lpx * 0.5f, ln, lpx, Color(110, 116, 132), false);
    }
    std::string seg = text.substr(v.a, v.b - v.a);
    if (sb > sa && sb > v.a && sa < v.b + 1) {  // the selection on this line
      size_t s0 = std::max(sa, v.a), s1 = std::min(sb, v.b);
      float x0 = d.textWidth(text.substr(v.a, s0 - v.a), px), x1 = d.textWidth(text.substr(v.a, s1 - v.a), px);
      if (sb > v.b) x1 += px * 3;  // (the line's end is selected too)
      d.rect({in.x + x0, y - 3 * px, x1 - x0, lineH}, Color(70, 110, 200, 150));
    }
    if (isCommand()) {
      sub.clear();
      for (const TextRun& tr : runs) {
        int s0 = std::max(tr.start, (int)v.a), s1 = std::min(tr.start + tr.len, (int)v.b);
        if (s0 < s1) sub.push_back({s0 - (int)v.a, s1 - s0, tr.style});
      }
      d.styledText(in.x, y, seg, px, cmd::textBase(), sub);
    } else {
      d.text(in.x, y, seg, px, ui.theme.text, false);
    }
    if (focused && i == cl) {
      float cx = in.x + d.textWidth(text.substr(v.a, caret - v.a), px);
      // the grey rest: what the word or the command still needs (at a line's end)
      bool lineEnd = caret == text.size() || text[caret] == '\n';
      if (lineEnd && caret == v.b && !comp.ghost.empty() && isCommand() && !listHidden_)
        d.text(cx, y, comp.ghost, px, Color(150, 156, 170, 150), false);
      if (std::fmod(ui.time, 1.0) < 0.6) {
        float cw = std::max(1.0f, std::floor(px * 0.5f + 0.5f));
        d.rect({cx - cw * 0.5f, y - 2 * px, cw, 12 * px}, Color(255, 255, 255, 230));
      }
    }
  }
  if (contentH > in.h) {  // where the view is in the text
    float barH = std::max(px * 4, in.h * in.h / contentH), t = scrollY_ / (contentH - in.h);
    d.rect({r.r() - b - px * 1.5f, in.y + t * (in.h - barH), px * 1.5f, barH}, Color(255, 255, 255, 90));
  }
  d.popClip();
  float cy = std::clamp(top + cl * lineH, r.y, r.b() - lineH);
  return Rect{in.x, cy, in.w, lineH};
}

int CmdEditor::drawList(UI& ui, WidgetId wid, Rect field, float px, bool above, const Registry& reg,
                        const std::function<void(Rect, const cmd::Suggestion&)>& icon, int rows) {
  if (!listOpen()) return -1;
  Draw2D& d = ui.d;
  const int n = (int)comp.items.size();
  rows = std::min(rows, n);
  if (sel >= 0) {
    if (sel < listTop_) listTop_ = sel;
    if (sel >= listTop_ + rows) listTop_ = sel - rows + 1;
  }
  listTop_ = std::clamp(listTop_, 0, std::max(0, n - rows));
  const float rowH = std::floor(12 * px), iconS = std::floor(10 * px);
  Rect box{field.x, above ? field.y - rowH * rows - ui.u(2) : field.b() + ui.u(2), field.w, rowH * rows};
  d.rect(box, Color(16, 16, 22, 235));
  d.rectOutline(box, std::max(1.0f, std::floor(ui.s * 0.5f)), Color(70, 74, 90));
  int tapped = -1;
  for (int k = 0; k < rows; k++) {
    int i = listTop_ + k;
    const cmd::Suggestion& s = comp.items[(size_t)i];
    Rect row{box.x, box.y + rowH * k, box.w, rowH};
    WidgetId rid = wid + 1000003ull * (uint64_t)(i + 1);
    ui.hit(rid, row);
    if (Pointer* p = ui.owned(rid))
      if (p->released && !p->moved && row.contains(p->x, p->y)) tapped = i;
    if (i == sel) d.rect(row, Color(60, 100, 170, 200));
    Rect ic{row.x + px, row.y + (rowH - iconS) * 0.5f, iconS, iconS};
    if (s.tex >= 0 || s.model >= 0 || s.rgb >= 0) icon(ic, s);
    else {
      Color kc = kindColor(s, reg);
      d.rect({ic.cx() - px * 1.5f, ic.cy() - px * 1.5f, px * 3, px * 3}, kc);
    }
    float tx = ic.r() + px * 3, ty = std::floor(row.cy() - 4 * px);
    float tw = d.text(tx, ty, s.text, px, kindColor(s, reg), true);
    float dpx = std::max(1.0f, std::floor(px * 0.75f));
    float dx = std::max(tx + tw + px * 6, box.x + box.w * 0.42f);
    d.pushClip({dx, row.y, box.r() - dx - px * 2, row.h});
    d.text(dx, std::floor(row.cy() - 4 * dpx), s.desc, dpx, Color(150, 156, 172), false);
    d.popClip();
  }
  if (n > rows) {  // where the rows are in the list
    float barH = std::max(px * 4, box.h * rows / n), t = (float)listTop_ / (float)(n - rows);
    d.rect({box.r() - px, box.y + t * (box.h - barH), px, barH}, Color(255, 255, 255, 90));
  }
  if (tapped >= 0) accept((size_t)tapped, reg);
  return tapped;
}

int CmdEditor::drawChips(UI& ui, WidgetId wid, Rect area, float px, const Registry& reg,
                         const std::function<void(Rect, const cmd::Suggestion&)>& icon, float& usedH) {
  usedH = 0;
  if (!listOpen()) return -1;
  Draw2D& d = ui.d;
  const float h = std::max(ui.u(22), 14 * px), gap = ui.u(4), pad = ui.u(6), iconS = std::floor(h * 0.6f);
  area.h = std::min(area.h, 3 * h + 2 * gap + 1);  // three rows at most: the world stays in view
  float x = area.x, y = area.y;
  int tapped = -1;
  for (size_t i = 0; i < comp.items.size(); i++) {
    const cmd::Suggestion& s = comp.items[i];
    bool hasIcon = s.tex >= 0 || s.model >= 0 || s.rgb >= 0;
    float w = d.textWidth(s.text, px) + pad * 2 + (hasIcon ? iconS + pad * 0.5f : 0);
    if (x + w > area.r() && x > area.x) {
      x = area.x;
      y += h + gap;
    }
    if (y + h > area.b()) break;
    Rect c{x, y, std::min(w, area.w), h};
    WidgetId cid = wid + 2000003ull * (uint64_t)(i + 1);
    ui.hit(cid, c);
    Pointer* p = ui.owned(cid);
    bool down = p && !p->released;
    if (p && p->released && !p->moved && c.contains(p->x, p->y)) tapped = (int)i;
    d.rect(c, down ? Color(60, 100, 170, 230) : Color(20, 22, 30, 225));
    d.rectOutline(c, std::max(1.0f, std::floor(ui.s * 0.5f)), Color(90, 96, 116));
    float tx = c.x + pad;
    if (hasIcon) {
      icon({tx, c.y + (h - iconS) * 0.5f, iconS, iconS}, s);
      tx += iconS + pad * 0.5f;
    }
    d.text(tx, std::floor(c.cy() - 4 * px), s.text, px, kindColor(s, reg), true);
    x += c.w + gap;
    usedH = y + h - area.y;
  }
  if (tapped >= 0) accept((size_t)tapped, reg);
  return tapped;
}

float CmdEditor::drawHint(UI& ui, float x, float y, float w, float px) {
  if (!isCommand() || comp.hint.empty()) return 0;
  Draw2D& d = ui.d;
  // wrapped at spaces to the width (three lines at most; the last one ends in ... when there is more)
  const float lineH = 10 * px, pad = px * 2;
  std::vector<std::string> lines = ui.wrap(comp.hint, std::max(px * 40, w - pad * 2), px);
  if (lines.size() > 3) {
    lines.resize(3);
    std::string& l = lines.back();
    while (!l.empty() && d.textWidth(l + "...", px) > w - pad * 2) l.erase(utf8Prev(l, l.size()));
    l += "...";
  }
  float tw = 0;
  for (auto& l : lines) tw = std::max(tw, d.textWidth(l, px));
  float h = lines.size() * lineH + px;
  tw = std::min(w, tw + pad * 2);
  d.rect({x, y, tw, h}, Color(0, 0, 0, 170));
  d.pushClip({x, y, tw, h});
  const Color c = comp.hintError ? Color(255, 118, 104) : Color(186, 192, 206);
  for (size_t k = 0; k < lines.size(); k++) d.text(x + pad, y + px * 1.5f + k * lineH, lines[k], px, c, false);
  d.popClip();
  return h;
}
