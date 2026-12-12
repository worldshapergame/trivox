#include "game/creative.h"
#include "game/game.h"
#include "gfx/renderer.h"
#include "app/settings.h"
#include <algorithm>
#include <cctype>

namespace {
// lower case, underscores as spaces: "Stone br" finds stone_bricks
std::string searchKey(const std::string& s) {
  std::string r(s);
  for (char& c : r) c = c == '_' ? ' ' : (char)std::tolower((unsigned char)c);
  return r;
}
}  // namespace

uint32_t CreativeMenu::previewState(Registry& reg) const {
  int m = model >= 0 ? model : reg.modelFull;
  int a = texA >= 0 ? texA : std::max(0, reg.texStone);
  const uint16_t pa = reg.internPaint(shown_[0]);
  if (!mixing) return reg.simple(m, a, 0, pa);
  int b = texB >= 0 ? texB : a;
  return reg.mixed(m, a, b, mix, p, 0, pa, reg.internPaint(shown_[1]));
}

void CreativeMenu::openPicker(int slot) {
  picking_ = std::clamp(slot, 0, 1);
  settings = false;  // (the mixing settings and the picker take the same place)
  const Paint& pt = paint[picking_];
  if (!pt.none()) {
    wheel_.set(pt.rgb());
    mode_ = pt.mode;
    amount_ = pt.amount;
  }
  swatchName_.clear();
}

void CreativeMenu::closePicker() {
  // its colour goes first among the recent ones (once)
  if (picking_ >= 0 && !paint[picking_].none()) {
    std::vector<uint32_t>& rc = g_settings.recentColours;
    const uint32_t c = paint[picking_].rgb();
    rc.erase(std::remove(rc.begin(), rc.end(), c), rc.end());
    rc.insert(rc.begin(), c);
    if (rc.size() > Settings::kRecentColours) rc.resize(Settings::kRecentColours);
  }
  picking_ = -1;
  held_ = false;
}

// The button over a texture list: the colour on that texture (a swatch, its name or #rrggbb, and how it lies on the
// texture unless it is Paint), or "No colour". It opens the picker for that texture, and closes it again.
void CreativeMenu::colourButton(UI& ui, Registry& reg, Rect r, int slot) {
  auto& d = ui.d;
  const Paint& pt = paint[slot];
  const bool on = picking_ == slot;
  if (ui.button(ui.id("cr_colour", slot), r, "", true, on)) {
    if (on) closePicker();
    else {
      closePicker();
      openPicker(slot);
    }
  }
  const float line = std::max(1.0f, ui.s * 0.5f), side = r.h - ui.u(6);
  const Rect sw{r.x + ui.u(4), r.y + ui.u(3), side, side};
  std::string label;
  if (pt.none()) {
    d.rectOutline(sw, line, Color(210, 210, 210, 170));
    d.line(vec2(sw.x, sw.b()), vec2(sw.r(), sw.y), line, Color(220, 80, 70, 230));  // (crossed out)
    label = "No colour";
  } else {
    d.rect(sw, Color(pt.r, pt.g, pt.b));
    d.rectOutline(sw, line, Color(0, 0, 0, 210));
    const std::string name = reg.colourNameOf(pt.rgb());
    label = name.empty() ? hexColour(pt.rgb()) : name;
    if (pt.mode != PAINT_PAINT) {
      std::string m = kPaintModeNames[pt.mode < PAINT_COUNT ? pt.mode : 0];
      for (char& ch : m) ch = (char)std::tolower((unsigned char)ch);
      label += " " + m;
    }
    if (pt.amount != 255) label += " " + std::to_string((pt.amount * 100 + 127) / 255) + "%";
  }
  const float px = ui.textPx(0.75f);
  d.pushClip(r);
  d.text(sw.r() + ui.u(4), r.cy() - px * 4, label, px, ui.theme.text);
  d.popClip();
}

// The picker, over the lists (the preview stays in sight): which texture, the swatch's name, No colour and Done on
// top; the ring and triangle with the sliders, the #RRGGBB field, the mode and the amount beside it; the recent
// colours and the pigments under them. What it shows is the texture's colour at once.
void CreativeMenu::picker(UI& ui, Registry& reg, Rect sp) {
  auto& d = ui.d;
  ui.blocker(sp);
  d.rect(sp, Color(30, 30, 38, 245));
  d.rectOutline(sp, std::max(1.0f, ui.s * 0.5f), Color(0, 0, 0, 255));
  const float pad = ui.u(6), gap = ui.u(3);
  const Rect in = sp.shrink(pad);
  bool changed = false;

  // the swatches: recent colours, then the pigments (as many rows as fit, up to three)
  const auto& names = reg.colourNames();
  std::vector<int> pigments;
  for (int i = 0; i < (int)names.size(); i++)
    if (names[(size_t)i].pigment) pigments.push_back(i);
  const std::vector<uint32_t>& recent = g_settings.recentColours;
  const float sw = ui.u(16), sg = ui.u(3);
  const int perRow = std::max(1, (int)((in.w + sg) / (sw + sg)));
  const int pigRows = std::min(3, ((int)pigments.size() + perRow - 1) / perRow);
  const int swRows = (recent.empty() ? 0 : 1) + pigRows;
  const float bottomH = swRows * (sw + sg);
  const uint32_t cur = wheel_.rgb();
  auto swatch = [&](WidgetId wid, Rect r, uint32_t rgb, const std::string& name) {
    const float line = std::max(1.0f, ui.s * 0.5f);
    d.rect(r, Color::hex(rgb));
    d.rectOutline(r, line, rgb == cur ? Color(255, 255, 255) : Color(0, 0, 0, 200));
    ui.hit(wid, r);
    Pointer* pp = ui.owned(wid);
    if (pp && pp->released && r.contains(pp->x, pp->y)) {
      wheel_.set(rgb);
      swatchName_ = name;
      changed = true;
    }
  };
  {
    float y = in.b() - bottomH + sg;
    if (!recent.empty()) {
      for (size_t k = 0; k < recent.size() && (int)k < perRow; k++)
        swatch(ui.id("cr_recent", (int)k), {in.x + k * (sw + sg), y, sw, sw}, recent[k], reg.colourNameOf(recent[k]));
      y += sw + sg;
    }
    for (int k = 0; k < (int)pigments.size() && k < pigRows * perRow; k++) {
      const auto& cn = names[(size_t)pigments[(size_t)k]];
      swatch(ui.id("cr_pigment", k), {in.x + (k % perRow) * (sw + sg), y + (k / perRow) * (sw + sg), sw, sw}, cn.rgb, cn.name);
    }
  }

  // the top row
  const float rowH = ui.u(20);
  const Rect top{in.x, in.y, in.w, rowH};
  {
    const float bw = ui.u(76), dw = ui.u(52);
    if (ui.button(ui.id("cr_colnone"), {top.r() - dw - gap - bw, top.y, bw, rowH}, "No colour")) {
      paint[picking_] = Paint();
      closePicker();
      return;
    }
    if (ui.button(ui.id("cr_coldone"), {top.r() - dw, top.y, dw, rowH}, "Done")) {
      closePicker();
      return;
    }
    std::string t = mixing ? (picking_ == 0 ? "Colour of texture A" : "Colour of texture B") : "Colour";
    if (!swatchName_.empty()) t += ": " + swatchName_;
    const float px = ui.textPx(0.75f);
    d.pushClip({top.x, top.y, std::max(0.0f, top.w - dw - bw - 2 * gap), rowH});
    d.text(top.x, top.cy() - px * 4, t, px, ui.theme.text);
    d.popClip();
  }

  // the ring and triangle, and beside it the fields
  const Rect mid{in.x, top.b() + gap, in.w, std::max(ui.u(40), in.b() - bottomH - top.b() - 2 * gap)};
  const float side = std::min(mid.h, mid.w * 0.45f);
  const Rect wr{mid.x, mid.y + (mid.h - side) * 0.5f, side, side};
  const Rect fr{wr.r() + pad, mid.y, mid.r() - wr.r() - pad, mid.h};
  const int rows = ColourWheel::fieldRows() + 2;
  const float fRow = std::min(ui.u(20), (fr.h - gap * (rows - 1)) / rows);
  const WidgetId wid = ui.id("cr_wheel");
  if (wheel_.wheel(ui, wid, wr)) {
    changed = true;
    swatchName_.clear();
  }
  if (wheel_.fields(ui, "cr_colf", {fr.x, fr.y, fr.w, fr.h}, fRow, gap)) {
    changed = true;
    swatchName_.clear();
  }
  float y = fr.y + ColourWheel::fieldRows() * (fRow + gap);
  std::vector<std::string> modes;
  for (int i = PAINT_PAINT; i < PAINT_COUNT; i++) modes.push_back(kPaintModeNames[i]);
  int mi = std::clamp(mode_ - (int)PAINT_PAINT, 0, (int)modes.size() - 1);
  if (ui.cycle(ui.id("cr_colmode"), {fr.x, y, fr.w, fRow}, "Mode", mi, modes)) changed = true;
  mode_ = mi + (int)PAINT_PAINT;
  y += fRow + gap;
  float am = amount_ * (100.0f / 255.0f);
  if (ui.slider(ui.id("cr_colamt"), {fr.x, y, fr.w, fRow}, "Amount", am, 0, 100, "%.0f%%")) {
    amount_ = std::clamp((int)std::lround(am * 2.55f), 0, 255);
    changed = true;
  }
  if (changed) paint[picking_] = Paint::of(wheel_.rgb(), mode_, amount_);
  // held: a drag on the ring or a slider (the preview takes its colour four times a second meanwhile)
  held_ = ui.owned(wid) != nullptr || ui.owned(ui.id("cr_colamt")) != nullptr;
  for (int i = 0; i < 6; i++) held_ = held_ || ui.owned(ui.id("cr_colf", i)) != nullptr;
}

void CreativeMenu::grid(UI& ui, Renderer& ren, Registry& reg, Rect r, UI::Scroll& sc, const char* idName, const std::vector<int>& items,
                        int& sel, bool models) {
  auto& d = ui.d;
  d.rect(r, Color(0, 0, 0, 70));
  // each icon with its name under it, in the smallest text that stays readable on this screen (UI::textPx): the
  // cells at least about ten letters wide ("corinthian", "terracotta"), the name on up to two lines
  const float px = ui.textPx(0.5f), lh = 9 * px;
  float cell = ui.u(28);
  for (const char* w : {"corinthian", "terracotta", "composite"}) cell = std::max(cell, d.textWidth(w, px) + ui.u(3));
  int cols = std::max(1, (int)(r.w / cell));
  cell = r.w / cols;
  const float cellH = cell + 2 * lh + ui.u(1);
  int rows = ((int)items.size() + cols - 1) / cols;
  WidgetId wid = ui.id(idName);
  float off = ui.scrollBegin(wid, r, sc);
  float tx, ty;
  if (ui.scrollTapped(wid, tx, ty) && r.contains(tx, ty)) {
    int cx = (int)((tx - r.x) / cell), cy = (int)((ty - r.y + off) / cellH);
    int i = cy * cols + cx;
    if (cx >= 0 && cx < cols && i >= 0 && i < (int)items.size()) sel = items[(size_t)i];
  }
  // the name as two lines at most, each cut to the cell with ".." where it does not fit
  auto nameLines = [&](std::string name, float w) {
    for (char& ch : name)
      if (ch == '_') ch = ' ';
    std::vector<std::string> lines = ui.wrap(name, w, px);
    const bool more = lines.size() > 2;
    if (more) lines.resize(2);
    for (size_t k = 0; k < lines.size(); k++) {
      std::string& s = lines[k];
      if (d.textWidth(s, px) <= w && !(more && k == 1)) continue;
      while (!s.empty() && d.textWidth(s + "..", px) > w) s.pop_back();
      s += "..";
    }
    return lines;
  };
  int firstRow = std::max(0, (int)(off / cellH)), lastRow = std::min(rows - 1, (int)((off + r.h) / cellH));
  int iconTex = texA >= 0 ? texA : std::max(0, reg.texStone);
  for (int row = firstRow; row <= lastRow; row++)
    for (int c = 0; c < cols; c++) {
      int i = row * cols + c;
      if (i >= (int)items.size()) break;
      Rect cr{r.x + c * cell, r.y + row * cellH - off, cell, cell};
      int id = items[(size_t)i];
      if (id == sel) d.rect(Rect{cr.x, cr.y, cell, cellH}.shrink(ui.u(1)), Color(98, 168, 84, 150));
      uint32_t st = models ? reg.simple(id, iconTex) : reg.simple(reg.modelFull, id);
      float ang = models ? (float)ui.time * 1.3f + i * 0.35f : 0.65f;
      ren.drawStateIcon(d, cr.shrink(ui.u(3)), st, ang, 0.5f);
      const std::vector<std::string> lines = nameLines(models ? reg.model(id).name : reg.tex(id).name, cell - ui.u(2));
      for (size_t k = 0; k < lines.size(); k++)
        d.textCentered({cr.x, cr.b() + k * lh, cell, lh}, lines[k], px, id == sel ? Color(255, 255, 255, 255) : ui.theme.textDim);
    }
  ui.scrollEnd(r, sc, rows * cellH);
  if (items.empty()) ui.labelCentered({r.x, r.y + ui.u(4), r.w, ui.u(12)}, "no match", ui.theme.textDim, 0.5f);
}

void CreativeMenu::draw(UI& ui, Game& g, Renderer& ren) {
  Registry& reg = g.reg;
  auto& d = ui.d;
  float W = (float)ui.sw, H = (float)ui.sh;
  if (texA < 0) texA = std::max(0, reg.textureId("stone_bricks"));
  if (texB < 0) texB = std::max(0, reg.textureId("moss"));
  if (model < 0) model = reg.modelFull;
  Rect panel{ui.u(6), ui.u(6), W - ui.u(12), H - ui.u(6) - ui.u(36)};
  ui.blocker(panel);
  d.rect(panel, Color(22, 22, 28, 225));
  d.rectOutline(panel, std::max(1.0f, ui.s * 0.5f), Color(0, 0, 0, 255));

  // header: mixing toggle, mixing settings, close
  float hh = ui.u(24);
  Rect hdr{panel.x + ui.u(4), panel.y + ui.u(4), panel.w - ui.u(8), hh};
  if (ui.button(ui.id("cr_mix"), {hdr.x, hdr.y, ui.u(80), hh}, "Mixing", true, mixing)) {
    mixing = !mixing;
    if (!mixing) settings = false;
    if (!mixing && picking_ == 1) closePicker();
  }
  if (mixing && ui.button(ui.id("cr_mixset"), {hdr.x + ui.u(84), hdr.y, ui.u(110), hh}, "Mix settings", true, settings)) {
    settings = !settings;
    if (settings) closePicker();
  }
  if (ui.button(ui.id("cr_close"), {hdr.r() - hh, hdr.y, hh, hh}, "X")) open = false;
  // search: narrows the texture and model lists to the names containing what is typed
  {
    float sx = hdr.x + (mixing ? ui.u(198) : ui.u(84)), sr = hdr.r() - hh - ui.u(4);
    if (sr - sx > ui.u(40)) ui.textField(ui.id("cr_search"), {sx, hdr.y, sr - sx, hh}, search_, "Search", 32);
  }

  // right column: big spinning preview of the exact block that goes into the hotbar
  float pw = std::min(ui.u(96), panel.w * 0.28f);
  Rect prev{panel.r() - pw - ui.u(4), hdr.b() + ui.u(4), pw, pw};
  for (int k = 0; k < 2; k++)
    if (shown_[k] != paint[k] && (!held_ || ui.time - shownAt_ >= 0.25)) {
      shown_[k] = paint[k];
      shownAt_ = ui.time;
    }
  uint32_t st = previewState(reg);
  WidgetId pid = ui.id("cr_preview");
  ui.hit(pid, prev);
  Pointer* pp = ui.owned(pid);
  d.rect(prev, Color(255, 255, 255, 20));
  d.rectOutline(prev, std::max(1.0f, ui.s * 0.5f), Color(255, 255, 255, 60));
  ren.drawStateIcon(d, prev.shrink(ui.u(6)), st, (float)ui.time * 0.9f, 0.5f);
  ui.labelCentered({prev.x, prev.b() + ui.u(2), prev.w, ui.u(10)}, "drag to hotbar", ui.theme.textDim, 0.5f);
  if (pp) {
    if (pp->moved && !pp->released) {
      ui.drag.active = true;
      ui.drag.pointerId = pp->id;
      ui.drag.kind = 1;
      ui.drag.payload = (int)st;
    }
    if (ui.drag.active && ui.drag.pointerId == pp->id) {
      ui.drag.x = pp->x;
      ui.drag.y = pp->y;
      if (pp->released) ui.drag.dropped = true;
    } else if (pp->released && prev.contains(pp->x, pp->y)) {
      g.hotbar[g.selected] = st;  // tap: put it into the selected slot
    }
  }

  // lists (icons only, no names)
  Rect lists{panel.x + ui.u(4), hdr.b() + ui.u(4), prev.x - panel.x - ui.u(10), panel.b() - hdr.b() - ui.u(8)};
  static std::vector<int> texList, modelList;
  static int cachedT = -1, cachedM = -1;
  if (cachedT != reg.textureCount() || cachedM != reg.modelCount()) {
    texList = reg.creativeTextures();
    modelList = reg.creativeModels();
    cachedT = reg.textureCount();
    cachedM = reg.modelCount();
  }
  // the lists, narrowed by the search
  static std::vector<int> texShown, modelShown;
  static std::string shownFor = "\x01";
  static int shownT = -1, shownM = -1;
  if (shownFor != search_ || shownT != cachedT || shownM != cachedM) {
    shownFor = search_;
    shownT = cachedT;
    shownM = cachedM;
    std::string q = searchKey(search_);
    while (!q.empty() && q.back() == ' ') q.pop_back();
    while (!q.empty() && q.front() == ' ') q.erase(q.begin());
    texShown.clear();
    modelShown.clear();
    for (int t : texList)
      if (q.empty() || searchKey(reg.tex(t).name).find(q) != std::string::npos) texShown.push_back(t);
    for (int m : modelList)
      if (q.empty() || searchKey(reg.model(m).name).find(q) != std::string::npos) modelShown.push_back(m);
    scrollA_.offset = scrollB_.offset = scrollM_.offset = 0;
  }
  float gap = ui.u(4);
  const float cbH = ui.u(20);  // the colour buttons over the texture lists
  const float ty = lists.y + cbH + gap, th = lists.h - cbH - gap;
  // (the model list starts as high as the buttons, but under them while the picker is open: the picker covers it)
  const float my = picking_ >= 0 ? ty : lists.y, mh = picking_ >= 0 ? th : lists.h;
  if (!mixing) {
    float lw = (lists.w - gap) * 0.5f;
    colourButton(ui, reg, {lists.x, lists.y, lw, cbH}, 0);
    grid(ui, ren, reg, {lists.x, ty, lw, th}, scrollA_, "cr_tex", texShown, texA, false);
    grid(ui, ren, reg, {lists.x + lw + gap, my, lw, mh}, scrollM_, "cr_models", modelShown, model, true);
  } else {
    float lw = (lists.w - 2 * gap) / 3.0f;
    colourButton(ui, reg, {lists.x, lists.y, lw, cbH}, 0);
    colourButton(ui, reg, {lists.x + lw + gap, lists.y, lw, cbH}, 1);
    grid(ui, ren, reg, {lists.x, ty, lw, th}, scrollA_, "cr_texA", texShown, texA, false);
    grid(ui, ren, reg, {lists.x + lw + gap, ty, lw, th}, scrollB_, "cr_texB", texShown, texB, false);
    grid(ui, ren, reg, {lists.x + 2 * (lw + gap), my, lw, mh}, scrollM_, "cr_models", modelShown, model, true);
  }
  // the picker, under the colour buttons (the one open shows as pressed; they switch between A and B)
  if (picking_ >= 0) picker(ui, reg, {lists.x, ty, lists.w, th});
  else held_ = false;

  // mixing settings: mode + 4 sliders over the lists, preview stays visible on the right
  if (mixing && settings) {
    Rect sp{lists.x, lists.y, lists.w, std::min(lists.h, ui.u(172))};
    ui.blocker(sp);
    d.rect(sp, Color(30, 30, 38, 245));
    d.rectOutline(sp, std::max(1.0f, ui.s * 0.5f), Color(0, 0, 0, 255));
    float y = sp.y + ui.u(6), rowH = ui.u(24), x = sp.x + ui.u(6), w = sp.w - ui.u(12);
    std::vector<std::string> modes;
    for (int i = 1; i < MIX_COUNT; i++) modes.push_back(kMixNames[i]);
    int mi = std::max(0, mix - 1);
    if (ui.cycle(ui.id("cr_mixmode"), {x, y, w, rowH}, "Mode", mi, modes)) mix = mi + 1;
    mix = mi + 1;
    y += rowH + ui.u(6);
    for (int k = 0; k < 4; k++) {
      const char* pn = kMixParamNames[mix][k];
      if (!pn || !pn[0]) continue;
      float v = p[k] / 255.0f;
      if (ui.slider(ui.id("cr_mixp", k), {x, y, w, rowH}, pn, v, 0, 1)) p[k] = (uint8_t)std::lround(v * 255);
      y += rowH + ui.u(5);
    }
  }

  // dragged icon follows the finger
  if (ui.drag.active && ui.drag.kind == 1) {
    float sz = ui.u(30);
    ren.drawStateIcon(d, {ui.drag.x - sz / 2, ui.drag.y - sz / 2, sz, sz}, (uint32_t)ui.drag.payload, (float)ui.time, 0.5f);
  }
}
