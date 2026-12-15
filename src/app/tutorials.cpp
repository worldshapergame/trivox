// The pause menu's Tutorials tab (see tutorials.h).
#include "app/tutorials.h"
#include <algorithm>
#include <cmath>
#include "cmd/docs.h"
#include "cmd/highlight.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "cmd/schema.h"
#include "core/util.h"
#include "game/scenes.h"
#include "gfx/renderer.h"
#include "world/registry.h"

const std::vector<std::string>& tutorialDiagrams() {
  static const std::vector<std::string> v = {"directions", "relative", "units", "colours", "keys", "phone", "chain", "buildkeys"};
  return v;
}

namespace {
const Color kText(226, 228, 236), kDim(160, 166, 182), kHead(255, 214, 120), kCodeBack(255, 255, 255, 16),
    kCodePlain(232, 204, 160), kLua(186, 214, 255);
constexpr float kPicYaw = -0.62f, kPicPitch = 0.52f;

// the box the cells fill and the points of the lines (a view's frame)
std::vector<vec3> framePoints(const std::vector<std::pair<ivec3, uint32_t>>& a, const std::vector<std::pair<ivec3, uint32_t>>& b,
                              const std::vector<ScenePicture::Line>& lines) {
  vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
  auto grow = [&](vec3 p) {
    lo = vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
    hi = vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
  };
  for (auto* v : {&a, &b})
    for (auto& c : *v) {
      grow(vec3((float)c.first.x, (float)c.first.y, (float)c.first.z));
      grow(vec3((float)c.first.x + 1, (float)c.first.y + 1, (float)c.first.z + 1));
    }
  for (auto& l : lines)
    for (auto& p : l.pts) grow(p);
  std::vector<vec3> pts;
  if (lo.x > hi.x) return pts;
  for (int i = 0; i < 8; i++) pts.push_back(vec3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
  return pts;
}

Color lineColor(int area) {
  return area >= 0 ? cmd::areaColor(area) : area == -2 ? Color(255, 255, 255) : area == -3 ? Color(120, 235, 255) : Color(206, 120, 255);
}

// where a point of a view lands in the rect it is drawn in
vec2 project(const Renderer::IconView& v, Rect r, vec3 p) {
  vec3 q = v.view(p);
  return vec2(r.x + (q.x - (v.cx - v.ew)) / (2 * v.ew) * r.w, r.y + (1 - (q.y - (v.cy - v.eh)) / (2 * v.eh)) * r.h);
}

// a key of a keyboard
float keycap(Draw2D& d, float x, float y, float h, const std::string& label, float px) {
  float w = std::max(h, d.textWidth(label, px) + px * 6);
  d.rect({x, y, w, h}, Color(24, 24, 30));
  d.rect({x + px * 0.5f, y + px * 0.5f, w - px, h - px * 2}, Color(82, 84, 96));
  d.rect({x + px * 0.5f, y + h - px * 1.5f, w - px, px}, Color(50, 52, 60));
  d.textCentered({x, y - px * 0.5f, w, h}, label, px, Color(240, 240, 245), false);
  return w;
}

void arrow(Draw2D& d, vec2 a, vec2 b, float t, Color c) {
  d.line(a, b, t, c);
  vec2 dir = b - a;
  float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
  if (len < 1) return;
  dir = dir * (1.0f / len);
  vec2 n(-dir.y, dir.x);
  float s = t * 4;
  d.triangle(b, b - dir * s + n * (s * 0.6f), b - dir * s - n * (s * 0.6f), c);
}

}  // namespace

Tutorials::Tutorials() = default;
Tutorials::~Tutorials() = default;

void Tutorials::release() { scenes_.reset(); }

void Tutorials::load() {
  if (!blocks_.empty()) return;
  std::string doc = cmd::docsText();
  blocks_ = md::parse(doc);
  bool ref = false;
  for (size_t i = 0; i < blocks_.size(); i++) {
    const md::Block& b = blocks_[i];
    if (b.kind == md::H1 && b.text == "Reference") ref = true;
    if (b.kind == md::H2) {
      if (!pages_.empty()) pages_.back().to = i;
      pages_.push_back({b.text, i, blocks_.size(), ref});
    }
    // what the docs define (their lines colour those names as commands)
    if (b.kind == md::CODE && b.lang == "cmd")
      for (auto& l : b.lines)
        for (const char* kw : {"define ", "alias "})
          if (l.rfind(kw, 0) == 0) {
            std::string rest = l.substr(std::strlen(kw));
            defined_.push_back(cmd::normName(rest.substr(0, rest.find_first_of(" ($="))));
          }
  }
  if (!pages_.empty()) pages_.back().to = blocks_.size();
  modsFrom_ = blocks_.size();
}

// the commands mods added: a page of their own at the end
void Tutorials::syncMods() {
  if (modsVersion_ == cmd::commandsVersion()) return;
  modsVersion_ = cmd::commandsVersion();
  blocks_.resize(modsFrom_);
  while (!pages_.empty() && pages_.back().from >= modsFrom_) pages_.pop_back();
  std::string m = cmd::modCommandsMarkdown();
  if (!m.empty()) {
    for (auto& b : md::parse(m)) blocks_.push_back(b);
    for (size_t i = modsFrom_; i < blocks_.size(); i++)
      if (blocks_[i].kind == md::H2) pages_.push_back({blocks_[i].text, i, blocks_.size(), true});
  }
  page_ = std::min(page_, std::max(0, (int)pages_.size() - 1));
  layoutPage_ = -1;
}

bool Tutorials::show(const std::string& words) {
  load();
  std::vector<cmd::Lesson> ls;
  for (auto& p : pages_) {
    cmd::Lesson l;
    l.title = p.title;
    for (auto& w : strSplit(cmd::normName(p.title), ' '))
      if (w.size() > 2 && w != "and" && w != "the" && w != "your") l.keys.push_back(w);
    ls.push_back(l);
  }
  int i = words.empty() ? 0 : cmd::findLesson(ls, words);
  if (i < 0) {
    // a command's name: its entry in the reference
    std::string w = cmd::normName(words);
    if (const cmd::CmdDef* c = cmd::command(w))
      for (size_t k = 0; k < blocks_.size(); k++)
        if (blocks_[k].kind == md::H3 && blocks_[k].text == c->name())
          for (size_t p = 0; p < pages_.size(); p++)
            if (k >= pages_[p].from && k < pages_[p].to) {
              page_ = (int)p;
              scrollTo_ = (long)k;
              layoutPage_ = -1;
              return true;
            }
    return false;
  }
  page_ = i;
  scroll_ = UI::Scroll();
  layoutPage_ = -1;
  return true;
}

void Tutorials::update(Registry& reg, const std::string& dataDir, double budgetMs) {
  (void)reg;
  if (scenesDir_.empty()) scenesDir_ = pathJoin(dataDir, "tutorial-scenes");
  if (scenes_) scenes_->update(budgetMs);
}

// ---------------------------------------------------------------- text
const std::vector<TextRun>& Tutorials::runsFor(Registry& reg, const std::string& text, bool prose, const Hooks& hooks) {
  std::string key = (prose ? "p:" : "c:") + text;
  auto it = runCache_.find(key);
  if (it != runCache_.end()) return it->second;
  if (runCache_.size() > 4000) runCache_.clear();
  cmd::ParseOpts po;
  po.isDefinition = [&](const std::string& n) {
    return std::find(defined_.begin(), defined_.end(), n) != defined_.end() || (hooks.isDefinition && hooks.isDefinition(n));
  };
  std::vector<TextRun> runs;
  cmd::ScriptP sc = cmd::parse(reg, text, po);
  bool verb = !sc->stmts.empty() && sc->stmts[0]->cmd;
  if (prose && !verb) {
    // a few words from a sentence (`ice`, `there`, `stone and moss veins`): coloured as they would be in a command
    std::string pre = "place ";
    cmd::ScriptP s2 = cmd::parse(reg, pre + text, po);
    std::vector<TextRun> r2;
    cmd::highlight(*s2, reg, r2);
    for (auto& r : r2) {
      int a = std::max(r.start, (int)pre.size()), e = r.start + r.len;
      if (e > a) runs.push_back({a - (int)pre.size(), e - a, r.style});
    }
  } else {
    cmd::highlight(*sc, reg, runs);
  }
  if (prose) cmd::quietErrors(runs, 0, (int)text.size());
  return runCache_[key] = runs;
}

// a paragraph: words wrapped at the width; `code` coloured as commands are, **bold** brighter, *italic* dimmer
float Tutorials::rich(UI& ui, Registry& reg, float x, float y, float w, const std::string& text, float px, Color base, bool draw) {
  Draw2D& d = ui.d;
  const float lineH = 13 * px, spaceW = d.textWidth(" ", px);
  float cx = 0, cy = 0;
  bool first = true;
  Hooks none;
  auto put = [&](const std::string& word, float ww, bool space, const std::function<void(float, float)>& paint) {
    float need = (space && !first ? spaceW : 0) + ww;
    if (!first && cx + need > w) {
      cx = 0;
      cy += lineH;
      need = ww;
    }
    float at = cx + (need - ww);
    if (draw) paint(x + at, y + cy + 2 * px);
    cx += need;
    first = false;
  };
  for (const md::Span& sp : md::inlineSpans(text)) {
    if (sp.style & md::CODE_SPAN) {
      const std::vector<TextRun>& runs = runsFor(reg, sp.text, true, none);
      // split at its spaces (each part keeps its colours)
      size_t a = 0;
      bool firstPart = true;
      while (a <= sp.text.size()) {
        size_t e = sp.text.find(' ', a);
        if (e == std::string::npos) e = sp.text.size();
        std::string part = sp.text.substr(a, e - a);
        if (!part.empty()) {
          float pw = d.textWidth(part, px);
          std::vector<TextRun> sub;
          for (const TextRun& r : runs) {
            int s0 = std::max(r.start, (int)a), s1 = std::min(r.start + r.len, (int)e);
            if (s0 < s1) sub.push_back({s0 - (int)a, s1 - s0, r.style});
          }
          bool lead = firstPart ? (cx > 0 && !first) : true;
          put(part, pw, lead, [&](float px0, float py0) {
            d.rect({px0 - px, py0 - 2 * px, pw + 2 * px, 12 * px}, kCodeBack);
            TextStyle bs = cmd::textBase();
            bs.fill = kCodePlain;
            d.styledText(px0, py0, part, px, bs, sub);
          });
          firstPart = false;
        }
        a = e + 1;
      }
      continue;
    }
    Color c = sp.style & md::BOLD ? Color(255, 255, 255) : sp.style & md::ITALIC ? Color(190, 205, 235) : base;
    size_t a = 0;
    // (a span that starts right after a word, as "**bold**," does: no space before its first word)
    bool lead = !sp.text.empty() && sp.text[0] == ' ';
    while (a <= sp.text.size()) {
      size_t e = sp.text.find(' ', a);
      if (e == std::string::npos) e = sp.text.size();
      std::string word = sp.text.substr(a, e - a);
      if (!word.empty()) {
        float ww = d.textWidth(word, px);
        put(word, ww, lead || a > 0, [&](float px0, float py0) {
          d.text(px0, py0, word, px, c, false);
          if (sp.style & md::BOLD) d.text(px0 + std::max(1.0f, px * 0.5f), py0, word, px, c, false);
        });
      }
      a = e + 1;
      lead = true;
    }
  }
  return cy + lineH;
}

// a line of commands, coloured, wrapped at its spaces, with Try at its end
float Tutorials::cmdLine(UI& ui, Registry& reg, float x, float y, float w, const std::string& line, float px, bool draw, const Hooks& hooks) {
  Draw2D& d = ui.d;
  const float lineH = 14 * px, tryW = d.textWidth("Try", px) + px * 8;
  const float tw = w - tryW - px * 4;
  // the parts that fit
  std::vector<std::pair<size_t, size_t>> parts;
  size_t a = 0;
  while (a < line.size()) {
    size_t e = line.size(), lastSp = std::string::npos;
    for (size_t k = a; k <= line.size(); k++) {
      if (k == line.size() || line[k] == ' ') {
        if (d.textWidth(line.substr(a, k - a), px) > tw && lastSp != std::string::npos) { e = lastSp; break; }
        lastSp = k;
      }
    }
    parts.push_back({a, e});
    a = e + 1;
  }
  if (parts.empty()) parts.push_back({0, 0});
  float h = parts.size() * lineH + px * 2;
  if (!draw) return h + px * 2;
  const std::vector<TextRun>& runs = runsFor(reg, line, false, hooks);
  d.rect({x, y, w, h}, Color(10, 12, 18, 200));
  for (size_t i = 0; i < parts.size(); i++) {
    std::string seg = line.substr(parts[i].first, parts[i].second - parts[i].first);
    std::vector<TextRun> sub;
    for (const TextRun& r : runs) {
      int s0 = std::max(r.start, (int)parts[i].first), s1 = std::min(r.start + r.len, (int)parts[i].second);
      if (s0 < s1) sub.push_back({s0 - (int)parts[i].first, s1 - s0, r.style});
    }
    d.styledText(x + px * 3 + (i ? px * 8 : 0), y + px * 4 + i * lineH, seg, px, cmd::textBase(), sub);
  }
  Rect tr{x + w - tryW - px, y + px, tryW, std::min(h - px * 2, lineH)};
  if (hooks.tryLine &&
      ui.iconButton(ui.id("tut_try", (int)(std::hash<std::string>()(line) & 0x7fffffff)), tr,
                    [&](Rect r) { d.textCentered(r, "Try", px, Color(200, 255, 190), false); }))
    hooks.tryLine(line);
  return h + px * 2;
}

// ---------------------------------------------------------------- pictures
float Tutorials::picture(UI& ui, Renderer& ren, Registry& reg, const md::Block& b, size_t index, float x, float y, float w, bool draw,
                         const Hooks& hooks) {
  Draw2D& d = ui.d;
  const float px = layoutPx_;
  if (b.imageKind == "diagram") return diagram(ui, ren, reg, b.text, x, y, w, draw, hooks);
  if (b.imageKind == "blocks") {
    std::vector<std::string> specs;
    for (auto& s : strSplit(b.text, ';')) {
      std::string t = strTrim(s);
      if (!t.empty()) specs.push_back(t);
    }
    const float cell = std::max(ui.u(70), px * 12 * 6), icon = cell * 0.62f;
    int perRow = std::max(1, (int)(w / cell));
    int rows = ((int)specs.size() + perRow - 1) / perRow;
    float labelH = 3 * 10 * px;
    float h = rows * (icon + labelH + px * 4) + px * 4;
    if (!draw) return h;
    if (!scenes_) return h;
    int id = scenes_->request("blocks", b.text);
    const ScenePicture* pic = scenes_->get(id);
    d.rect({x, y, w, h}, Color(0, 0, 0, 60));
    float t = (float)nowSeconds();
    for (size_t i = 0; i < specs.size(); i++) {
      int r = (int)i / perRow, c = (int)i % perRow;
      float rowN = (float)std::min(perRow, (int)specs.size() - r * perRow);
      float ox = x + (w - rowN * cell) * 0.5f + c * cell, oy = y + px * 4 + r * (icon + labelH + px * 4);
      Rect ir{ox + (cell - icon) * 0.5f, oy, icon, icon};
      if (pic && pic->state == ScenePicture::DONE && i < pic->states.size() && pic->states[i])
        ren.drawStateIcon(d, ir, pic->states[i], 0.6f + 0.25f * std::sin(t * 0.6f + (float)i), 0.5f);
      else if (pic && pic->state == ScenePicture::FAILED)
        d.textCentered(ir, "?", px * 2, Color(255, 120, 110), false);
      else
        d.ring(ir.cx(), ir.cy(), icon * 0.2f, px, Color(255, 255, 255, 60));
      // its name under it, coloured as in a command
      const std::vector<TextRun>& runs = runsFor(reg, specs[i], true, hooks);
      auto lines = ui.wrap(specs[i], cell - px * 2, px);
      size_t at = 0;
      for (size_t k = 0; k < lines.size() && k < 3; k++) {
        size_t pos = specs[i].find(lines[k], at);
        if (pos == std::string::npos) pos = at;
        std::vector<TextRun> sub;
        for (const TextRun& tr : runs) {
          int s0 = std::max(tr.start, (int)pos), s1 = std::min(tr.start + tr.len, (int)(pos + lines[k].size()));
          if (s0 < s1) sub.push_back({s0 - (int)pos, s1 - s0, tr.style});
        }
        float lw = d.textWidth(lines[k], px);
        d.styledText(ox + (cell - lw) * 0.5f, oy + icon + px * 2 + k * 10 * px, lines[k], px, cmd::textBase(), sub);
        at = pos + lines[k].size();
      }
    }
    return h;
  }
  // a scene: one picture, or before -> after; the line under it
  std::string setup, line = b.text;
  size_t arrowAt = b.text.find("=>");
  if (arrowAt != std::string::npos) {
    setup = strTrim(b.text.substr(0, arrowAt));
    line = strTrim(b.text.substr(arrowAt + 2));
  }
  const bool two = !setup.empty();
  const float gap = two ? px * 16 : 0;
  float pw = two ? std::min((w - gap) * 0.5f, ui.u(200)) : std::min(w, ui.u(220));
  float ph = std::min(pw * 0.62f, ui.u(125));
  float capH = cmdLine(ui, reg, x, y, w, line, px, false, hooks);
  float setupH = two ? cmdLine(ui, reg, x, y, w, setup, px, false, hooks) + 10 * px : 0;
  float h = setupH + ph + px * 4 + capH;
  if (!draw) return h;
  float yy = y;
  if (two) {
    d.text(x, yy, "First:", px, kDim, false);
    yy += 10 * px;
    cmdLine(ui, reg, x, yy, w, setup, px, true, hooks);
    yy += setupH - 10 * px;
  }
  const float ox = x + (w - (two ? pw * 2 + gap : pw)) * 0.5f;
  Rect r1{ox, yy, pw, ph}, r2{ox + pw + gap, yy, pw, ph};
  for (Rect r : {r1, r2}) {
    if (!two && r.x == r2.x) break;
    d.rect(r, Color(18, 22, 30, 220));
    d.gradientRect(r, Color(70, 96, 130, 120), Color(20, 24, 32, 0));
  }
  if (!scenes_) return h;
  const ScenePicture* pic = scenes_->get(scenes_->request("scene", b.text));
  if (!pic || pic->state != ScenePicture::DONE) {
    Rect r = two ? Rect{x, yy, w, ph} : r1;
    if (pic && pic->state == ScenePicture::FAILED) {
      ui.paragraph(r.x + px * 6, r.y + px * 6, r.w - px * 12, "This picture could not be made: " + pic->error, Color(255, 150, 140), 0.5f);
    } else {
      float t = (float)nowSeconds() * 4;
      for (int k = 0; k < 8; k++) {
        float a = t + k * 0.785f;
        d.circle(r.cx() + std::cos(a) * px * 8, r.cy() + std::sin(a) * px * 8, px * (1 + k * 0.2f), Color(255, 255, 255, (uint8_t)(40 + k * 20)));
      }
    }
  } else {
    std::vector<vec3> pts = framePoints(pic->after, pic->before, pic->lines);
    float yaw = kPicYaw + 0.18f * std::sin((float)nowSeconds() * 0.35f + (float)index);
    Renderer::IconView view = Renderer::fitIconView(pts, yaw, kPicPitch, pw / ph, 1.08f);
    std::vector<Renderer::IconLines> lines;
    for (auto& l : pic->lines) lines.push_back({l.pts, lineColor(l.area)});
    if (two) {
      ren.drawCellsIcon(d, r1, pic->before, view, lines);
      ren.drawCellsIcon(d, r2, pic->after, view, {});
      arrow(d, vec2(r1.r() + px * 3, r1.cy()), vec2(r2.x - px * 3, r1.cy()), px * 1.5f, Color(255, 214, 120));
    } else {
      ren.drawCellsIcon(d, r1, pic->after, view, lines);
    }
    // `there`: the block in the middle, where the line's places start from
    d.restoreState();
  }
  yy += ph + px * 4;
  cmdLine(ui, reg, x, yy, w, line, px, true, hooks);
  return h;
}

// ---------------------------------------------------------------- diagrams
float Tutorials::diagram(UI& ui, Renderer& ren, Registry& reg, const std::string& name, float x, float y, float w, bool draw,
                         const Hooks& hooks) {
  Draw2D& d = ui.d;
  const float px = layoutPx_;
  const Color frame(18, 22, 30, 220);
  auto block = [&](const char* tex, const char* model = "full") {
    int t = reg.textureId(tex), m = reg.modelId(model);
    return t < 0 || m < 0 ? 0u : reg.simple(m, t);
  };
  if (name == "directions") {
    // a patch of ground seen from above and the south-east, the six directions on it
    const float foot = 14 * px;  // (the line under the drawing)
    float h = std::min(w * 0.5f, ui.u(165)) + foot;
    if (!draw) return h;
    Rect r{x, y, w, h - foot};
    d.rect({x, y, w, h}, frame);
    std::vector<std::pair<ivec3, uint32_t>> cells;
    uint32_t grass = block("grass"), stone = block("stone_bricks");
    for (int z = -3; z <= 3; z++)
      for (int xx = -3; xx <= 3; xx++) cells.push_back({ivec3(xx, -1, z), grass});
    cells.push_back({ivec3(0, 0, 0), stone});
    vec3 c(0.5f, 0.5f, 0.5f);
    struct Ax { vec3 d; Color col; const char* label; };
    const Ax axes[] = {{vec3(0, 0, -1), Color(120, 190, 255), "north (-z)"}, {vec3(0, 0, 1), Color(120, 190, 255), "south (+z)"},
                       {vec3(1, 0, 0), Color(255, 120, 110), "east (+x)"},   {vec3(-1, 0, 0), Color(255, 120, 110), "west (-x)"},
                       {vec3(0, 1, 0), Color(130, 230, 120), "up (+y)"},     {vec3(0, -1, 0), Color(130, 230, 120), "down (-y)"}};
    std::vector<vec3> pts;
    for (int i = 0; i < 8; i++) pts.push_back(vec3(i & 1 ? 4.5f : -3.5f, i & 2 ? 4.0f : -2.0f, i & 4 ? 4.5f : -3.5f));
    Renderer::IconView view = Renderer::fitIconView(pts, kPicYaw, kPicPitch, r.w / r.h, 1.0f);
    std::vector<Renderer::IconLines> lines;
    for (auto& a : axes) {
      float len = a.d.y < 0 ? 1.2f : 3.4f;
      vec3 from = c + a.d * 0.5f, to = c + a.d * len;
      lines.push_back({{from, to}, a.col});
    }
    ren.drawCellsIcon(d, r, cells, view, lines);
    d.restoreState();
    for (auto& a : axes) {
      if (a.d.y < 0) continue;
      vec2 p = project(view, r, c + a.d * 3.7f);
      float tw = d.textWidth(a.label, px);
      d.text(p.x - tw * 0.5f, p.y - 4 * px, a.label, px, a.col, true);
    }
    d.text(r.x + px * 4, r.b() + 2 * px, "The middle block is at 0 0 0 here; numbers count from it.", px, kDim, false);
    return h;
  }
  if (name == "relative") {
    // seen from above: you, looking forward; ~ counts along the world's axes, ^ along your view
    float h = std::min(w * 0.45f, ui.u(150));
    if (!draw) return h;
    Rect r{x, y, w, h};
    d.rect(r, frame);
    float cs = std::min(h / 9, w / 18);
    auto grid = [&](float ox, float oy, float turn, const char* title, bool view) {
      for (int i = -3; i <= 3; i++)
        for (int k = -3; k <= 3; k++) d.rectOutline({ox + i * cs - cs * 0.5f, oy + k * cs - cs * 0.5f, cs, cs}, px * 0.5f, Color(255, 255, 255, 30));
      d.circle(ox, oy, cs * 0.35f, Color(255, 170, 210));
      vec2 f(std::sin(turn), -std::cos(turn)), rt(std::cos(turn), std::sin(turn));
      arrow(d, vec2(ox, oy), vec2(ox, oy) + f * (cs * 2.6f), px * 1.2f, Color(255, 214, 120));
      d.text(ox + f.x * cs * 3.2f - px * 12, oy + f.y * cs * 3.2f - px * 4, view ? "^ ^ ^3" : "~ ~ ~-3", px, Color(255, 214, 120), true);
      arrow(d, vec2(ox, oy), vec2(ox, oy) + rt * (cs * 2.6f), px * 1.2f, Color(255, 120, 110));
      d.text(ox + rt.x * cs * 3.0f, oy + rt.y * cs * 3.0f - px * 4, view ? "^-2 ^ ^" : "~2 ~ ~", px, Color(255, 120, 110), true);
      float tw = d.textWidth(title, px);
      d.text(ox - tw * 0.5f, oy + cs * 3.6f, title, px, kText, false);
    };
    grid(r.x + r.w * 0.27f, r.y + r.h * 0.45f, 0, "~ x y z: east, up, south", false);
    grid(r.x + r.w * 0.73f, r.y + r.h * 0.45f, 0.6f, "^ left up forward: as you look", true);
    d.text(r.x + r.w * 0.27f - px * 8, r.y + px * 4, "north", px, kDim, false);
    return h;
  }
  if (name == "units") {
    const float foot = 14 * px;
    float h = std::min(w * 0.42f, ui.u(140)) + foot;
    if (!draw) return h;
    Rect r{x, y, w, h - foot};
    d.rect({x, y, w, h}, frame);
    std::vector<std::pair<ivec3, uint32_t>> cells;
    uint32_t grass = block("grass"), stone = block("stone"), glass = block("glass"), planks = block("planks_oak");
    for (int z = -1; z <= 1; z++)
      for (int xx = -2; xx <= 6; xx++) cells.push_back({ivec3(xx, -1, z), grass});
    cells.push_back({ivec3(-1, 0, 0), stone});
    for (int k = 0; k < 3; k++) cells.push_back({ivec3(1, k, 0), planks});
    for (int k = 0; k < 6; k++) cells.push_back({ivec3(4, k, 0), glass});
    std::vector<vec3> pts;
    for (int i = 0; i < 8; i++) pts.push_back(vec3(i & 1 ? 7.0f : -2.0f, i & 2 ? 6.5f : -1.0f, i & 4 ? 2.0f : -1.0f));
    Renderer::IconView view = Renderer::fitIconView(pts, -0.25f, 0.3f, r.w / r.h, 1.05f);
    ren.drawCellsIcon(d, r, cells, view, {});
    d.restoreState();
    auto label = [&](vec3 p, const char* t, Color c) {
      vec2 q = project(view, r, p);
      d.text(q.x - d.textWidth(t, px) * 0.5f, q.y, t, px, c, true);
    };
    label(vec3(-0.5f, 1.6f, 0.5f), "1 block", kText);
    label(vec3(1.5f, 3.6f, 0.5f), "3 blocks = 1 m", Color(255, 214, 120));
    label(vec3(4.5f, 6.6f, 0.5f), "you: 6 blocks (2 m)", Color(255, 170, 210));
    d.text(r.x + px * 4, r.b() + 2 * px, "A chunk is 32 blocks (2c = 64 blocks); 5m = 15 blocks.", px, kDim, false);
    return h;
  }
  if (name == "colours") {
    struct Row { const char* line; const char* what; };
    static const Row rows[] = {
        {"fill from 0 40 0 to 4 44 4 with stone", "a command is gold, outlined green when it makes blocks; numbers outlined red, green, blue for x, y, z; a texture in its own colour"},
        {"delete ice in selection", "outlined red: it removes or replaces; ice outlined amber: what it matches; an area has a line over it in its colour"},
        {"count glass within 10 of me", "outlined blue: it only looks; players are pink"},
        {"place stone and moss veins 30% stairs facing north there", "a mix fades between its textures; shapes are cyan; places violet"},
        {"repeat 3 times { let $h = $h + 1 }", "logic is orange, $variables lavender, braces coloured by how deep they are"},
        {"fil from here to there", "a red wavy line: a mistake (the line under the input says what)"},
        {"place ice under me", "a yellow dotted line: something assumed (no shape: a cube)"},
    };
    float h = 0;
    std::vector<float> hs;
    for (auto& rw : rows) {
      float lh = cmdLine(ui, reg, x, y, w, rw.line, px, false, Hooks()) + rich(ui, reg, x, y, w - px * 16, rw.what, px, kDim, false) + px * 4;
      hs.push_back(lh);
      h += lh;
    }
    if (!draw) return h;
    float yy = y;
    size_t i = 0;
    for (auto& rw : rows) {
      Hooks noTry;
      noTry.isDefinition = hooks.isDefinition;
      float ch = cmdLine(ui, reg, x, yy, w, rw.line, px, true, noTry);
      rich(ui, reg, x + px * 16, yy + ch, w - px * 16, rw.what, px, kDim, true);
      yy += hs[i++];
    }
    return h;
  }
  if (name == "keys" || name == "buildkeys") {  // (the chat's keys; the build tools' keys)
    struct K { std::vector<const char*> keys; const char* what; };
    static const std::vector<K> buildRows = {
        {{"hold Left Alt"}, "the Build wheel: shapes, Carve, repeats, powers"},
        {{"right button"}, "a shape's next point (the last one builds; in Break: the left)"},
        {{"wheel"}, "moves the point being placed nearer or further"},
        {{"X"}, "an extra point at the crosshair"},
        {{"C"}, "clears the extra points"},
        {{"Esc"}, "drops the shape (Select: the floating copy, then the box)"},
        {{"B"}, "Select and back"},
        {{"Ctrl+C", "Ctrl+X"}, "copy, cut what is selected"},
        {{"Ctrl+V", "Ctrl+D"}, "paste, duplicate it (a floating copy)"},
        {{"Delete"}, "erases what is selected"},
        {{"Enter"}, "stamps the floating copy"},
        {{"Ctrl+Z", "Ctrl+Y"}, "undo, redo (by hand too)"},
    };
    static const std::vector<K> chatRows = {
        {{"/"}, "opens the chat with / typed"},
        {{"T"}, "opens the chat empty"},
        {{"\xE2\x86\x91", "\xE2\x86\x93"}, "pick a suggestion (on an empty line: lines sent before)"},
        {{"Tab"}, "completes the word (again: the next suggestion; Shift+Tab back)"},
        {{"Enter"}, "takes the suggestion picked, or sends the line"},
        {{"Esc"}, "closes the suggestions, then the chat"},
        {{"I"}, "inspects the block you look at (the command that makes it)"},
        {{"hold right button"}, "on a command block: opens its commands"},
    };
    const std::vector<K>& rows = name == "keys" ? chatRows : buildRows;
    const float kh = px * 14, rowH = kh + px * 4;
    float h = rows.size() * rowH + px * 6;
    if (!draw) return h;
    Rect r{x, y, w, h};
    d.rect(r, frame);
    float yy = y + px * 4, keyCol = px * 4;
    float colW = 0;
    for (auto& rw : rows) {
      float kw = 0;
      for (auto* k : rw.keys) kw += std::max(kh, d.textWidth(k, px) + px * 6) + px * 2;
      colW = std::max(colW, kw);
    }
    for (auto& rw : rows) {
      float kx = x + keyCol;
      for (auto* k : rw.keys) kx += keycap(d, kx, yy, kh, k, px) + px * 2;
      d.text(x + keyCol + colW + px * 6, yy + (kh - 8 * px) * 0.5f, rw.what, px, kText, false);
      yy += rowH;
    }
    return h;
  }
  if (name == "phone") {
    float h = std::min(w * 0.55f, ui.u(180));
    if (!draw) return h;
    Rect r{x, y, w, h};
    d.rect(r, frame);
    // a phone held sideways: the chat open at the top, suggestions under it, the mode list
    float pw = std::min(w * 0.62f, h * 1.9f), ph2 = pw * 0.5f;
    Rect ph{x + px * 8, y + (h - ph2) * 0.5f, pw, ph2};
    d.rect({ph.x - px * 3, ph.y - px * 3, ph.w + px * 6, ph.h + px * 6}, Color(8, 8, 10));
    d.gradientRect(ph, Color(120, 170, 225), Color(150, 190, 120));
    float bar = ph.h * 0.16f;
    Rect in{ph.x + px * 3, ph.y + px * 3, ph.w - bar * 2 - px * 9, bar};
    d.rect(in, Color(12, 12, 16, 235));
    std::string typed = "/fill selection with st";
    const std::vector<TextRun>& runs = runsFor(reg, typed, false, hooks);
    d.pushClip(in);
    d.styledText(in.x + px * 2, in.cy() - 4 * px, typed, px, cmd::textBase(), runs);
    d.popClip();
    Rect cb{in.r() + px * 3, in.y, bar, bar}, sb{cb.r() + px * 3, in.y, bar, bar};
    d.rect(cb, Color(92, 92, 104));
    d.textCentered(cb, "\xE2\x87\xA5", px * 1.5f, kText, false);
    d.rect(sb, Color(98, 168, 84));
    d.textCentered(sb, "\xE2\x9E\xA4", px * 1.5f, kText, false);
    float cx = in.x, cy = in.b() + px * 3;
    for (const char* chip : {"stone", "stone bricks", "stairs"}) {
      float cw = d.textWidth(chip, px) + px * 8;
      d.rect({cx, cy, cw, bar * 0.9f}, Color(40, 44, 56, 235));
      d.text(cx + px * 4, cy + bar * 0.45f - 4 * px, chip, px, cmd::texColor(reg, std::max(0, reg.textureId(std::string(chip) == "stairs" ? "stone" : chip == std::string("stone") ? "stone" : "stone_bricks"))), false);
      cx += cw + px * 3;
    }
    cx = in.x;
    cy += bar + px * 2;
    for (const char* chip : {"here", "there", "me", "selection"}) {
      float cw = d.textWidth(chip, px) + px * 8;
      d.rect({cx, cy, cw, bar * 0.8f}, Color(60, 50, 80, 220));
      d.text(cx + px * 4, cy + bar * 0.4f - 4 * px, chip, px, Color(206, 160, 255), false);
      cx += cw + px * 3;
    }
    Rect mode{ph.x + px * 3, ph.b() - bar - px * 3, bar * 3.2f, bar};
    d.rect(mode, Color(30, 30, 36, 230));
    d.text(mode.x + px * 4, mode.cy() - 4 * px, "Tweak \xE2\x96\xBC", px, kText, false);
    // what each part is
    float lx = ph.r() + px * 12, ly = y + px * 8;
    const char* notes[] = {"1  \xE2\x87\xA5 completes the word you type", "2  \xE2\x9E\xA4 sends the line", "3  tap a suggestion to take it",
                           "4  here, there, me, selection: tap to add", "5  Tweak mode: tap a command block to open it"};
    vec2 to[] = {vec2(cb.cx(), cb.b()), vec2(sb.cx(), sb.b()), vec2(in.x + px * 20, in.b() + bar * 0.5f), vec2(in.x + px * 30, cy + bar * 0.4f),
                 vec2(mode.r(), mode.cy())};
    for (int i = 0; i < 5; i++) {
      d.text(lx, ly, notes[i], px, kText, false);
      d.line(vec2(lx - px * 2, ly + 4 * px), to[i], px * 0.6f, Color(255, 214, 120, 150));
      ly += (h - px * 16) / 5;
    }
    return h;
  }
  if (name == "chain") {
    float h = std::min(w * 0.36f, ui.u(150));
    if (!draw) return h;
    Rect r{x, y, w, h};
    d.rect(r, frame);
    uint32_t cmdBlock = block("command");
    float icon = std::min(h * 0.5f, w * 0.16f);
    const char* names[] = {"A: every 2 s", "B", "C: on signal door"};
    const char* says[] = {"run block at B", "signal door", "place lamp above self"};
    float step = w / 3;
    for (int i = 0; i < 3; i++) {
      Rect ir{x + step * i + (step - icon) * 0.5f, y + px * 6, icon, icon};
      if (cmdBlock) ren.drawStateIcon(d, ir, cmdBlock, 0.7f, 0.5f);
      float tw = d.textWidth(names[i], px);
      d.text(ir.cx() - tw * 0.5f, ir.b() + px * 2, names[i], px, kHead, false);
      const std::vector<TextRun>& runs = runsFor(reg, says[i], false, hooks);
      float sw = d.textWidth(says[i], px);
      d.styledText(ir.cx() - sw * 0.5f, ir.b() + px * 14, says[i], px, cmd::textBase(), runs);
      if (i < 2) arrow(d, vec2(ir.r() + px * 4, ir.cy()), vec2(ir.r() + step - icon - px * 4, ir.cy()), px * 1.5f, Color(255, 214, 120));
    }
    d.restoreState();
    return h;
  }
  if (!draw) return 12 * px;
  d.text(x, y, "(no drawing called " + name + ")", px, Color(255, 120, 110), false);
  return 12 * px;
}

// ---------------------------------------------------------------- blocks of the page
float Tutorials::drawBlock(UI& ui, Renderer& ren, Registry& reg, const md::Block& b, size_t index, float x, float y, float w, bool draw,
                           const Hooks& hooks) {
  Draw2D& d = ui.d;
  const float px = layoutPx_;
  switch (b.kind) {
    case md::H1: return 0;
    case md::H2: {
      float big = px * 2;
      if (draw) {
        d.text(x, y + px * 2, b.text, big, kHead, true);
        d.rect({x, y + 13 * big, w, std::max(1.0f, px * 0.5f)}, Color(255, 214, 120, 90));
      }
      return 14 * big + px * 4;
    }
    case md::H3: {
      float m = std::floor(px * 1.5f);
      if (draw) d.text(x, y + px * 6, b.text, m, Color(255, 236, 190), true);
      return 10 * m + px * 8;
    }
    case md::PARA: return rich(ui, reg, x, y, w, b.text, px, kText, draw) + px * 5;
    case md::BULLET: {
      float in = px * 10 * (b.indent + 1);
      if (draw) d.circle(x + in - px * 6, y + px * 6, px * 1.4f, b.indent ? kDim : kHead);
      return rich(ui, reg, x + in, y, w - in, b.text, px, kText, draw) + px * 3;
    }
    case md::USAGE: {
      auto lines = ui.wrap(b.text, w - px * 8, px);
      float h = lines.size() * 11 * px + px * 6;
      if (draw) {
        d.rect({x, y, w, h - px * 2}, Color(255, 255, 255, 12));
        for (size_t i = 0; i < lines.size(); i++) d.text(x + px * 4, y + px * 3 + i * 11 * px, lines[i], px, Color(200, 210, 230), false);
      }
      return h + px * 2;
    }
    case md::CODE: {
      float h = 0;
      if (b.lang == "cmd") {
        for (auto& l : b.lines) h += cmdLine(ui, reg, x, y + h, w, l, px, draw, hooks);
        return h + px * 4;
      }
      // other code (Lua, the grammar): as written, a little smaller
      float sp = std::max(1.0f, std::floor(px * 0.85f));
      float lh = 10 * sp;
      size_t n = 0;
      std::vector<std::vector<std::string>> wrapped;
      for (auto& l : b.lines) {
        wrapped.push_back(l.empty() ? std::vector<std::string>{""} : ui.wrap(l, w - sp * 10, sp));
        n += wrapped.back().size();
      }
      h = n * lh + sp * 8;
      if (draw) {
        d.rect({x, y, w, h}, Color(10, 12, 18, 200));
        float yy = y + sp * 4;
        for (auto& wl : wrapped)
          for (size_t i = 0; i < wl.size(); i++) {
            d.text(x + sp * 4 + (i ? sp * 16 : 0), yy, wl[i], sp, b.lang == "lua" ? kLua : Color(210, 210, 220), false);
            yy += lh;
          }
      }
      return h + px * 6;
    }
    case md::IMAGE: return picture(ui, ren, reg, b, index, x, y, w, draw, hooks) + px * 8;
    case md::RULE:
      if (draw) d.rect({x, y + px * 4, w, std::max(1.0f, px * 0.5f)}, Color(255, 255, 255, 40));
      return px * 10;
  }
  return 0;
}

// ---------------------------------------------------------------- search and the list of pages
std::vector<Tutorials::Hit> Tutorials::search(const std::string& q) const {
  std::vector<Hit> out;
  std::string w = cmd::normName(q);
  if (w.empty()) return out;
  for (size_t p = 0; p < pages_.size(); p++) {
    if (cmd::normName(pages_[p].title).find(w) != std::string::npos) out.push_back({(int)p, pages_[p].from, pages_[p].title});
    for (size_t k = pages_[p].from + 1; k < pages_[p].to && out.size() < 60; k++) {
      const md::Block& b = blocks_[k];
      if (b.kind == md::H3 && cmd::normName(b.text).find(w) != std::string::npos) out.push_back({(int)p, k, b.text + "  (" + pages_[p].title + ")"});
    }
  }
  // then pages that mention it
  for (size_t p = 0; p < pages_.size() && out.size() < 60; p++)
    for (size_t k = pages_[p].from + 1; k < pages_[p].to; k++) {
      const md::Block& b = blocks_[k];
      if ((b.kind == md::PARA || b.kind == md::BULLET) && cmd::normName(md::plain(b.text)).find(w) != std::string::npos) {
        bool have = false;
        for (auto& h : out) have |= h.page == (int)p;
        if (!have) out.push_back({(int)p, k, "\xE2\x80\xA6 " + pages_[p].title});
        break;
      }
    }
  return out;
}

void Tutorials::drawList(UI& ui, Rect r) {
  Draw2D& d = ui.d;
  float px = ui.textPx(0.75f);
  d.rect(r, Color(17, 19, 25));
  Rect sf{r.x + ui.u(4), r.y + ui.u(4), r.w - ui.u(8), ui.u(22)};
  ui.textField(ui.id("tut_search"), sf, search_, "Search", 40);
  Rect lr{r.x, sf.b() + ui.u(4), r.w, r.b() - sf.b() - ui.u(4)};
  float off = ui.scrollBegin(ui.id("tut_list"), lr, listScroll_);
  float rowH = ui.u(20), y = lr.y - off;
  int i = 0;
  auto row = [&](const std::string& text, bool on, bool header, Color c) {
    Rect rr{lr.x + ui.u(2), y, lr.w - ui.u(4), header ? rowH * 0.9f : rowH};
    bool hit = false;
    if (!header && rr.b() > lr.y && rr.y < lr.b()) {
      hit = ui.iconButton(ui.id("tut_row", i), rr, nullptr, on);
      // a title too long for the row ends in ...
      std::string shown = text;
      const float room = rr.w - ui.u(8);
      if (d.textWidth(shown, px) > room) {
        while (!shown.empty() && d.textWidth(shown + "\xE2\x80\xA6", px) > room) {
          while (!shown.empty() && ((unsigned char)shown.back() & 0xC0) == 0x80) shown.pop_back();  // (whole letters)
          if (!shown.empty()) shown.pop_back();
        }
        while (!shown.empty() && shown.back() == ' ') shown.pop_back();
        shown += "\xE2\x80\xA6";
      }
      d.pushClip(rr);
      d.text(rr.x + ui.u(5), rr.cy() - 4 * px, shown, px, c, false);
      d.popClip();
    } else if (header) {
      d.text(rr.x + ui.u(3), rr.cy() - 4 * px, text, px, kDim, false);
    }
    y += rr.h + ui.u(2);
    i++;
    return hit;
  };
  if (!search_.empty()) {
    auto hits = search(search_);
    if (hits.empty()) row("Nothing found", false, true, kDim);
    for (auto& h : hits)
      if (row(h.text, false, false, kText)) {
        page_ = h.page;
        scrollTo_ = (long)h.block;
        layoutPage_ = -1;
        listOpen_ = false;
      }
  } else {
    bool refShown = false;
    row("Lessons", false, true, kDim);
    for (size_t p = 0; p < pages_.size(); p++) {
      if (pages_[p].reference && !refShown) {
        refShown = true;
        row("Reference", false, true, kDim);
      }
      if (row(pages_[p].title, (int)p == page_, false, pages_[p].reference ? Color(200, 214, 240) : kText)) {
        page_ = (int)p;
        scroll_ = UI::Scroll();
        layoutPage_ = -1;
        listOpen_ = false;
      }
    }
  }
  ui.scrollEnd(lr, listScroll_, y + off - lr.y);
}

// ---------------------------------------------------------------- the tab
void Tutorials::draw(UI& ui, Renderer& ren, Registry& reg, Rect area, const Hooks& hooks) {
  load();
  syncMods();
  if (pages_.empty()) {
    ui.labelCentered(area, "The tutorials are missing from this build", kDim);
    return;
  }
  if (!scenes_) scenes_ = std::make_unique<SceneMaker>(reg, scenesDir_.empty() ? std::string("tutorial-scenes") : scenesDir_);
  Draw2D& d = ui.d;
  const bool narrow = area.w < ui.u(470);
  const float pad = ui.u(6);
  Rect list{area.x + pad, area.y, std::min(ui.u(170), area.w * 0.3f), area.h - pad};
  Rect content{list.r() + pad, area.y, area.r() - list.r() - pad * 2, area.h - pad};
  if (narrow) {
    Rect top{area.x + pad, area.y, area.w - pad * 2, ui.u(24)};
    if (ui.button(ui.id("tut_lessons"), {top.x, top.y, ui.u(110), top.h}, listOpen_ ? "Close list" : "Lessons \xE2\x96\xBC", true, listOpen_))
      listOpen_ = !listOpen_;
    float tpx = ui.textPx(0.75f);
    d.pushClip(top);
    d.text(top.x + ui.u(118), top.cy() - 4 * tpx, pages_[(size_t)page_].title, tpx, kHead, false);
    d.popClip();
    content = {area.x + pad, top.b() + pad, area.w - pad * 2, area.b() - top.b() - pad * 2};
    list = content;
  }
  // the page
  const float px = std::max(1.0f, ui.textPx(0.7f));
  const Page& pg = pages_[(size_t)page_];
  const float innerW = content.w - ui.u(10);
  if (layoutPage_ != page_ || std::fabs(layoutW_ - innerW) > 0.5f || layoutPx_ != px) {
    layoutPage_ = page_;
    layoutW_ = innerW;
    layoutPx_ = px;
    ys_.clear();
    float y = 0;
    for (size_t k = pg.from; k < pg.to; k++) {
      ys_.push_back(y);
      y += drawBlock(ui, ren, reg, blocks_[k], k, 0, 0, innerW, false, hooks);
    }
    ys_.push_back(y);
    contentH_ = y + ui.u(30);
  }
  if (scrollTo_ >= (long)pg.from && scrollTo_ < (long)pg.to) {
    scroll_.offset = ys_[(size_t)(scrollTo_ - (long)pg.from)];
    scroll_.velocity = 0;
    scrollTo_ = -1;
  }
  d.rect(content, Color(13, 15, 21));  // (opaque: the game under the menu would show through the text)
  float off = ui.scrollBegin(ui.id("tut_page"), content, scroll_);
  float x0 = content.x + ui.u(5), y0 = content.y + ui.u(5) - off;
  for (size_t k = pg.from; k < pg.to; k++) {
    float top = y0 + ys_[k - pg.from], bot = y0 + ys_[k - pg.from + 1];
    if (bot < content.y || top > content.b()) continue;
    drawBlock(ui, ren, reg, blocks_[k], k, x0, top, innerW, true, hooks);
  }
  // the next page, at the end of this one
  if (page_ + 1 < (int)pages_.size()) {
    float by = y0 + contentH_ - ui.u(28);
    if (by < content.b() && ui.button(ui.id("tut_next"), {x0, by, std::min(innerW, ui.u(220)), ui.u(22)}, "Next: " + pages_[(size_t)page_ + 1].title)) {
      page_++;
      scroll_ = UI::Scroll();
    }
  }
  ui.scrollEnd(content, scroll_, contentH_);
  if (!narrow || listOpen_) drawList(ui, list);
}
