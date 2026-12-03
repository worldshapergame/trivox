#include "game/creative.h"
#include "game/game.h"
#include "gfx/renderer.h"

uint32_t CreativeMenu::previewState(Registry& reg) const {
  int m = model >= 0 ? model : reg.modelFull;
  int a = texA >= 0 ? texA : std::max(0, reg.texStone);
  if (!mixing) return reg.simple(m, a);
  int b = texB >= 0 ? texB : a;
  return reg.mixed(m, a, b, mix, p);
}

void CreativeMenu::grid(UI& ui, Renderer& ren, Registry& reg, Rect r, UI::Scroll& sc, const char* idName, const std::vector<int>& items,
                        int& sel, bool models) {
  auto& d = ui.d;
  d.rect(r, Color(0, 0, 0, 70));
  float cell = ui.u(28);
  int cols = std::max(1, (int)(r.w / cell));
  cell = r.w / cols;
  int rows = ((int)items.size() + cols - 1) / cols;
  WidgetId wid = ui.id(idName);
  float off = ui.scrollBegin(wid, r, sc);
  float tx, ty;
  if (ui.scrollTapped(wid, tx, ty) && r.contains(tx, ty)) {
    int cx = (int)((tx - r.x) / cell), cy = (int)((ty - r.y + off) / cell);
    int i = cy * cols + cx;
    if (cx >= 0 && cx < cols && i >= 0 && i < (int)items.size()) sel = items[(size_t)i];
  }
  int firstRow = std::max(0, (int)(off / cell)), lastRow = std::min(rows - 1, (int)((off + r.h) / cell));
  int iconTex = texA >= 0 ? texA : std::max(0, reg.texStone);
  for (int row = firstRow; row <= lastRow; row++)
    for (int c = 0; c < cols; c++) {
      int i = row * cols + c;
      if (i >= (int)items.size()) break;
      Rect cr{r.x + c * cell, r.y + row * cell - off, cell, cell};
      int id = items[(size_t)i];
      if (id == sel) d.rect(cr.shrink(ui.u(1)), Color(98, 168, 84, 150));
      uint32_t st = models ? reg.simple(id, iconTex) : reg.simple(reg.modelFull, id);
      float ang = models ? (float)ui.time * 1.3f + i * 0.35f : 0.65f;
      ren.drawStateIcon(d, cr.shrink(ui.u(3)), st, ang, 0.5f);
    }
  ui.scrollEnd(r, sc, rows * cell);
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
  }
  if (mixing && ui.button(ui.id("cr_mixset"), {hdr.x + ui.u(84), hdr.y, ui.u(110), hh}, "Mix settings", true, settings)) settings = !settings;
  if (ui.button(ui.id("cr_close"), {hdr.r() - hh, hdr.y, hh, hh}, "X")) open = false;

  // right column: big spinning preview of the exact block that goes into the hotbar
  float pw = std::min(ui.u(96), panel.w * 0.28f);
  Rect prev{panel.r() - pw - ui.u(4), hdr.b() + ui.u(4), pw, pw};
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
  float gap = ui.u(4);
  if (!mixing) {
    float lw = (lists.w - gap) * 0.5f;
    grid(ui, ren, reg, {lists.x, lists.y, lw, lists.h}, scrollA_, "cr_tex", texList, texA, false);
    grid(ui, ren, reg, {lists.x + lw + gap, lists.y, lw, lists.h}, scrollM_, "cr_models", modelList, model, true);
  } else {
    float lw = (lists.w - 2 * gap) / 3.0f;
    grid(ui, ren, reg, {lists.x, lists.y, lw, lists.h}, scrollA_, "cr_texA", texList, texA, false);
    grid(ui, ren, reg, {lists.x + lw + gap, lists.y, lw, lists.h}, scrollB_, "cr_texB", texList, texB, false);
    grid(ui, ren, reg, {lists.x + 2 * (lw + gap), lists.y, lw, lists.h}, scrollM_, "cr_models", modelList, model, true);
  }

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
