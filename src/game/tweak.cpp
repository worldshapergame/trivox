// Tweak: a block's panel (see Game::TweakPanel). A command block's panel edits its commands (several coloured lines
// with suggestions), when it runs and whether it may, runs it and shows what it said; any other block's panel says
// what it is and holds the command that makes it, to change and apply, copy, or use as a corner of the selection.
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include "cmd/cmdutil.h"
#include "cmd/highlight.h"
#include "cmd/host.h"
#include "game/game.h"
#include "mods/mods.h"

namespace {
const char* kTriggerLabels[cmd::TR_COUNT] = {"Manual",  "Every",   "Near",       "While near",       "Stepped on",
                                             "Touched", "On load", "Neighbour changes", "Signal"};
const char* kTriggerHelp[cmd::TR_COUNT] = {
    "runs when something runs it: Run, a command (run block at ...), another command block",
    "runs again and again, every so many seconds",
    "runs when a player comes this near",
    "runs again and again while a player is this near",
    "runs when a player steps on it",
    "runs when a player touches it (any side)",
    "runs when the world is opened",
    "runs when a block next to it changes",
    "runs on its signal (signal NAME, from a command or another block)"};

std::string num(double v) {
  char b[32];
  if (std::fabs(v - std::round(v)) < 1e-6) snprintf(b, sizeof b, "%.0f", v);
  else snprintf(b, sizeof b, "%.3g", v);
  return b;
}

double stepTo(double v, const std::vector<double>& steps, int dir) {
  if (dir > 0) {
    for (double s : steps)
      if (s > v + 1e-9) return s;
    return steps.back();
  }
  for (size_t i = steps.size(); i-- > 0;)
    if (steps[i] < v - 1e-9) return steps[i];
  return steps.front();
}

Color logColor(int kind) {
  switch (kind) {
    case 1: return Color(140, 222, 140);
    case 2: return Color(255, 118, 104);
    case 3: return Color(255, 204, 96);
    default: return Color(190, 196, 210);
  }
}
}  // namespace

static std::string recreateLine(const Registry& reg, uint32_t s, ivec3 cell, const cmd::CmdBlock* cb) {
  std::string l = "place " + (s ? cmd::stateWords(reg, s) : std::string("air")) + " at " + cmd::fmtPos(cell);
  if (s && reg.state(s).fixed) l += " static";
  if (cb) {
    std::string w = cb->words();
    if (!w.empty()) l += " " + w;
  }
  return l;
}

void Game::fillCompleteCtx(cmd::CompleteCtx& cx) {
  cx = cmd::CompleteCtx();
  for (auto& a : avatars) cx.players.push_back(a.name);
  if (cmds && simulate) {
    auto addVar = [&](const std::string& n) { cx.variables.push_back(!n.empty() && n[0] == '$' ? n.substr(1) : n); };
    for (auto& v : cmds->session(0).vars) addVar(v.first);
    for (auto& v : cmds->globals()) addVar(v.first);
  }
  cx.recent = cmdRecent;
  cx.definitions = defNames;
  if (uint32_t h = hotbar[selected]) {
    const BlockState& bs = reg.state(h);
    if (bs.n) {
      cx.heldTex = bs.l[0].texA;
      cx.heldModel = bs.l[0].model;
    }
  }
  ivec3 look = aimCell_;
  bool has = aimHit_ && aimWorld_;
  if (tweak.open) {
    look = tweak.cell;
    has = true;
  }
  if (has && world) {
    const BlockState& bs = reg.state(world->get(look));
    if (bs.n) {
      cx.lookTex = bs.l[0].texA;
      cx.lookModel = bs.l[0].model;
    }
  }
}

void Game::openTweak(ivec3 cell) {
  if (!world || !cmds) return;
  uint32_t s = world->get(cell);
  if (tweak.open) closeTweak();
  tweak.open = true;
  tweak.cell = cell;
  tweak.state = s;
  tweak.isCmd = cmds->blocks.isBlock(s);
  tweak.edFocus = pcControls;  // (a phone's keyboard comes up when the text is tapped)
  tweak.logScroll = 0;
  tweak.lastH = 0;
  tweak.ed = CmdEditor();
  tweak.ed.commands = true;
  tweak.ed.isDefinition = [this](const std::string& n) { return isDefName(n); };
  if (!pcControls) {  // (a phone has no crosshair: `there` is the block tapped last)
    tweakThere = true;
    tweakCell = cell;
  }
  fillCompleteCtx(tweak.ed.ctx);
  const cmd::CmdBlock* b = cmds->blocks.get(cell);
  if (tweak.isCmd) {
    tweak.saved = b ? *b : cmd::CmdBlock();
    tweak.saved.log.clear();
    tweak.data = tweak.saved;
    tweak.ed.multiline = true;
    tweak.ed.maxLen = cmd::CMD_TEXT_MAX;
    tweak.ed.setText(tweak.saved.text, reg);
    tweak.ed.caret = tweak.ed.anchor = 0;
  } else {
    tweak.ed.maxLen = SIZE_MAX;
    tweak.ed.setText(recreateLine(reg, s, cell, nullptr), reg);
    tweak.saved = cmd::CmdBlock();
    tweak.saved.text = tweak.ed.text;  // (the line as made: it follows the block until it is edited)
  }
  if (bodies.heldId()) bodies.release();
}

bool Game::tweakDirty() const {
  if (!tweak.open || !tweak.isCmd) return false;
  const cmd::CmdBlock& a = tweak.saved;
  cmd::CmdBlock b = tweak.data;
  b.text = tweak.ed.text;
  return !a.sameData(b);
}

void Game::closeTweak() {
  if (!tweak.open) return;
  // what was written is kept (closing never loses it), while it is still a command block
  if (tweakDirty() && world && cmds && cmds->blocks.isBlock(world->get(tweak.cell))) {
    cmd::CmdBlock nb = tweak.data;
    nb.text = tweak.ed.text;
    setCmdBlock(tweak.cell, nb);
    toast("Saved the command block's commands");
  }
  tweak.open = false;
  tweakUnfocus_ = true;
}

int Game::tweakEscape() {
  if (!tweak.open) return 0;
  if (tweak.ed.escape()) return 1;
  closeTweak();
  return 2;
}

void Game::setCmdBlock(ivec3 p, const cmd::CmdBlock& b) {
  if (!world || !cmds) return;
  if (simulate) {
    if (cmds->blocks.isBlock(world->get(p))) cmds->blocks.set(p, b);
    else toast("That is not a command block any more");
  } else if (onCmdBlockSend) {
    onCmdBlockSend(p, b);
  }
}

void Game::drawTweak(UI& ui) {
  if (!tweak.open) return;
  if (!world || !cmds) {
    tweak.open = false;
    return;
  }
  Draw2D& d = ui.d;
  const float W = (float)ui.sw, H = (float)ui.sh;
  const bool touch = !pcControls;
  const float px = ui.textPx(touch ? 1.0f : 0.75f), epx = ui.textPx(1);
  const float rowH = touch ? ui.u(26) : ui.u(20), gap = ui.u(4);
  Rect P = touch ? Rect{ui.u(6), ui.u(6), W - ui.u(12), H - ui.u(12)}
                 : Rect{std::floor(W * 0.5f - std::min(W - ui.u(16), ui.u(460)) * 0.5f), ui.u(12), std::min(W - ui.u(16), ui.u(460)),
                        H - ui.u(24)};
  if (!tweak.isCmd && tweak.lastH > 0) P.h = std::min(P.h, tweak.lastH);  // (any other block: as tall as what it shows)
  ui.blocker(P);
  d.rect(P, Color(22, 23, 30, 240));
  d.rectOutline(P, std::max(1.0f, std::floor(ui.s * 0.6f)), Color(90, 96, 120));
  const Rect in = P.shrink(ui.u(6));
  const ivec3 cell = tweak.cell;
  const uint32_t now = world->get(cell);
  const bool stillCmd = cmds->blocks.isBlock(now);
  const WidgetId edId = ui.id("tweak_editor");

  // what the block holds changed elsewhere (another player, a command): shown when nothing is being edited here
  if (tweak.isCmd) {
    const cmd::CmdBlock* b = cmds->blocks.get(cell);
    cmd::CmdBlock cur = b ? *b : cmd::CmdBlock();
    cur.log.clear();
    if (!cur.sameData(tweak.saved)) {
      bool dirty = tweakDirty();
      tweak.saved = cur;
      if (!dirty) {
        tweak.data = cur;
        if (tweak.ed.text != cur.text) tweak.ed.setText(cur.text, reg);
      }
    }
  } else if (now != tweak.state) {
    if (tweak.ed.text == tweak.saved.text) {  // (not edited: the line follows the block)
      tweak.ed.setText(recreateLine(reg, now, cell, nullptr), reg);
      tweak.saved.text = tweak.ed.text;
    }
    tweak.state = now;
  }

  // ---- the title: the block, where it is, and the buttons
  float y = in.y;
  Rect icon{in.x, y, rowH, rowH};
  if (now) ren.drawStateIcon(d, icon.shrink(ui.u(1)), now, (float)ui.time * 0.6f, 0.5f);
  std::string title = (tweak.isCmd ? std::string("Command block") : now ? std::string("Block") : std::string("Air")) +
                      " at " + cmd::fmtPos(cell);
  const float bw = touch ? ui.u(44) : ui.u(40);
  bool focusedNow = ui.focused() == edId || tweak.edFocus;
  bool completeBtn = touch && focusedNow;  // (a phone: Tab's work)
  int nb = (tweak.isCmd ? 4 : 1) + (completeBtn ? 1 : 0);
  float tx = icon.r() + ui.u(4), tmax = in.r() - nb * (bw + gap) - tx;
  d.pushClip({tx, y, std::max(0.0f, tmax), rowH});
  d.text(tx, std::floor(y + rowH * 0.5f - 4 * epx), title, epx, ui.theme.text, true);
  d.popClip();
  Rect btn{in.r() - bw, y, bw, rowH};
  bool close = ui.button(ui.id("tweak_close"), btn, "\xC3\x97");
  bool run = false, save = false, copy = false, complete = false;
  if (tweak.isCmd) {
    btn.x -= bw + gap;
    copy = ui.button(ui.id("tweak_copy"), btn, "Copy");
    btn.x -= bw + gap;
    save = ui.button(ui.id("tweak_save"), btn, "Save", stillCmd && tweakDirty(), tweakDirty());
    btn.x -= bw + gap;
    run = ui.button(ui.id("tweak_run"), btn, "Run", stillCmd, true);
  }
  if (completeBtn) {
    btn.x -= bw + gap;
    complete = ui.button(ui.id("tweak_complete"), btn, "\xE2\x87\xA5");  // (tab arrow)
  }
  y += rowH + gap;

  auto icons = [&](Rect r, const cmd::Suggestion& sg) {
    int tex = sg.tex >= 0 ? sg.tex : tweak.ed.ctx.heldTex >= 0 ? tweak.ed.ctx.heldTex : std::max(0, reg.textureId("stone"));
    int model = sg.model >= 0 ? sg.model : reg.modelFull;
    uint16_t paint = sg.rgb >= 0 ? reg.internPaint(Paint::of((uint32_t)sg.rgb)) : 0;  // (a colour: the block in it)
    ren.drawStateIcon(d, r, reg.simple(model, tex, 0, paint), (float)ui.time * 0.6f, 0.5f);
  };
  // (the editor has the keyboard while it is focused; tapping it gives it the keyboard)
  bool focused = ui.focused() == edId;
  if (tweak.edFocus) {
    ui.setFocus(edId);
    tweak.edFocus = false;
    focused = true;
  }
  int sent = focused ? tweak.ed.input(ui, reg) : 0;
  if (complete) tweak.ed.completeWord(reg);

  if (tweak.isCmd) {
    if (!stillCmd) {
      d.text(in.x, y, "This is not a command block any more: its commands are gone.", px, Color(255, 160, 120), false);
      y += 10 * px + gap;
    }
    // ---- the commands
    float edH = std::clamp((in.b() - y) * (touch ? 0.42f : 0.5f), rowH * 2.5f, ui.u(touch ? 200 : 260));
    Rect er{in.x, y, in.w, edH};
    Rect caretLine = tweak.ed.drawMulti(ui, edId, er, epx, focused);
    if (Pointer* p = ui.owned(edId))
      if (p->released && !p->moved && er.contains(p->x, p->y) && !focused) ui.setFocus(edId);
    y = er.b() + ui.u(2);
    if (focused) {
      y += tweak.ed.drawHint(ui, in.x, y, in.w, px);
      if (touch) {
        float used = 0;
        tweak.ed.drawChips(ui, ui.id("tweak_chips"), {in.x, y + ui.u(2), in.w, std::max(0.0f, in.b() - y)}, epx, reg, icons, used);
        if (used > 0) y += used + ui.u(4);
      }
    }
    if (sent) save = true;  // (Ctrl+Enter)
    y += gap;
    // ---- when it runs
    d.text(in.x, y, "Runs", px, ui.theme.textDim, false);
    y += 10 * px;
    {
      float x = in.x, chipH = touch ? ui.u(24) : ui.u(16);
      for (int t = 0; t < cmd::TR_COUNT; t++) {
        float w = d.textWidth(kTriggerLabels[t], px) + ui.u(10);
        if (x + w > in.r() && x > in.x) {
          x = in.x;
          y += chipH + ui.u(3);
        }
        Rect c{x, y, w, chipH};
        WidgetId cid = ui.id("tweak_trigger", t);
        ui.hit(cid, c);
        Pointer* p = ui.owned(cid);
        bool on = tweak.data.trigger == t;
        if (p && p->released && !p->moved && c.contains(p->x, p->y) && !on) {
          tweak.data.trigger = (uint8_t)t;
          // a sensible start for what it needs
          if (t == cmd::TR_EVERY) tweak.data.param = 1;
          if (t == cmd::TR_NEAR || t == cmd::TR_WHILE_NEAR) tweak.data.param = 5;
          if (t == cmd::TR_WHILE_NEAR) tweak.data.period = 0.5;
          if (t == cmd::TR_SIGNAL && tweak.data.signal.empty()) tweak.data.signal = "go";
          on = true;
        }
        d.rect(c, on ? Color(98, 168, 84, 220) : p ? Color(255, 255, 255, 60) : Color(255, 255, 255, 20));
        d.rectOutline(c, std::max(1.0f, std::floor(ui.s * 0.5f)), on ? Color(150, 220, 130) : Color(80, 84, 100));
        d.text(c.x + ui.u(5), std::floor(c.cy() - 4 * px), kTriggerLabels[t], px, ui.theme.text, false);
        x += w + ui.u(3);
      }
      y += chipH + ui.u(4);
    }
    d.text(in.x, y, kTriggerHelp[std::min<int>(tweak.data.trigger, cmd::TR_COUNT - 1)], px, Color(150, 156, 172), false);
    y += 10 * px + ui.u(2);
    // its numbers (a step at a time) or its signal's name, and whether it may run
    {
      float x = in.x;
      const float sb = rowH;
      auto stepper = [&](const char* id, const std::string& before, double& v, const std::vector<double>& steps, const std::string& unit) {
        float w0 = d.text(x, std::floor(y + rowH * 0.5f - 4 * px), before, px, ui.theme.text, false);
        x += w0 + ui.u(3);
        if (ui.button(ui.id(id, 0), {x, y, sb, rowH}, "-")) v = stepTo(v, steps, -1);
        x += sb + ui.u(2);
        std::string vt = num(v) + " " + unit;
        float vw = std::max(d.textWidth(vt, px), ui.u(28));
        d.text(x + (vw - d.textWidth(vt, px)) * 0.5f, std::floor(y + rowH * 0.5f - 4 * px), vt, px, Color(150, 232, 150), false);
        x += vw + ui.u(2);
        if (ui.button(ui.id(id, 1), {x, y, sb, rowH}, "+")) v = stepTo(v, steps, 1);
        x += sb + ui.u(8);
      };
      static const std::vector<double> secs = {0.05, 0.1, 0.25, 0.5, 1, 2, 3, 5, 10, 15, 20, 30, 60, 120, 300, 600, 1800, 3600};
      static const std::vector<double> dist = {1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 48, 64, 96, 128};
      bool any = true;
      switch (tweak.data.trigger) {
        case cmd::TR_EVERY: stepper("tweak_every", "every", tweak.data.param, secs, "s"); break;
        case cmd::TR_NEAR: stepper("tweak_near", "within", tweak.data.param, dist, "blocks"); break;
        case cmd::TR_WHILE_NEAR:
          stepper("tweak_near", "within", tweak.data.param, dist, "blocks");
          if (x + ui.u(140) > in.r()) {
            x = in.x;
            y += rowH + ui.u(3);
          }
          stepper("tweak_period", "every", tweak.data.period, secs, "s");
          break;
        case cmd::TR_SIGNAL: {
          float w0 = d.text(x, std::floor(y + rowH * 0.5f - 4 * px), "signal", px, ui.theme.text, false);
          x += w0 + ui.u(4);
          float fw = std::min(ui.u(140), in.r() - x - ui.u(90));
          std::string& sg = tweak.data.signal;
          ui.textField(ui.id("tweak_signal"), {x, y, fw, rowH}, sg, "name", 40);
          // (one word: spaces become underscores)
          std::replace(sg.begin(), sg.end(), ' ', '_');
          x += fw + ui.u(8);
          break;
        }
        default: any = false; break;
      }
      if (any && x + ui.u(90) > in.r()) {
        x = in.x;
        y += rowH + ui.u(3);
      }
      ui.toggle(ui.id("tweak_enabled"), {x, y, std::min(ui.u(120), in.r() - x), rowH}, "Enabled", tweak.data.enabled);
      y += rowH + gap;
    }
    // ---- what it said last (here, where it runs; a visitor sees what their Run says in the chat)
    const cmd::CmdBlock* lb = cmds->blocks.get(cell);
    float lineH = 10 * px;
    d.text(in.x, y, simulate ? "What it said" : "What it says when you run it shows in the chat", px, ui.theme.textDim, false);
    if (simulate && lb && !lb->log.empty()) {
      Rect cb{in.r() - ui.u(44), y - ui.u(2), ui.u(44), std::max(ui.u(14), 10 * px)};
      if (ui.button(ui.id("tweak_clearlog"), cb, "Clear")) {
        cmds->blocks.get(cell)->log.clear();
        cmds->blocks.logVersion++;
      }
    }
    y += lineH + ui.u(3);
    if (simulate && lb) {
      Rect lr{in.x, y, in.w, std::max(0.0f, in.b() - y)};
      d.rect(lr, Color(0, 0, 0, 90));
      d.pushClip(lr);
      float ly = lr.y + px;
      std::vector<std::string> lines;
      std::vector<int> kinds;
      for (const auto& l : lb->log)
        for (auto& w : ui.wrap(l.text, lr.w - px * 4, px)) {
          lines.push_back(w);
          kinds.push_back(l.kind);
        }
      // the newest at the bottom, the oldest scrolled off when there is no room
      size_t fit = (size_t)std::max(0.0f, std::floor((lr.h - px) / lineH));
      size_t from = lines.size() > fit ? lines.size() - fit : 0;
      for (size_t i = from; i < lines.size(); i++, ly += lineH) d.text(lr.x + px * 2, ly, lines[i], px, logColor(kinds[i]), false);
      if (lines.empty()) d.text(lr.x + px * 2, ly, "(nothing yet: Run it)", px, Color(110, 116, 132), false);
      d.popClip();
    }
    // the suggestions as a list under the line being written (over what is below it)
    if (focused && !touch) tweak.ed.drawList(ui, ui.id("tweak_list"), {er.x, caretLine.y, er.w, caretLine.h}, epx, false, reg, icons, 7);
    // ---- the buttons
    if (save || run) {
      if (tweakDirty() && stillCmd) {
        cmd::CmdBlock nb2 = tweak.data;
        nb2.text = tweak.ed.text;
        setCmdBlock(cell, nb2);
        tweak.saved = nb2;
        tweak.saved.log.clear();
        if (!run) toast("Saved");
      }
      if (run) runCommand("/run block at " + cmd::fmtPos(cell));
    }
    if (copy) {
      cmd::CmdBlock cb = tweak.data;
      cb.text = tweak.ed.text;
      std::string line = "/" + recreateLine(reg, now, cell, &cb);
      SDL_SetClipboardText(line.c_str());
      toast("Copied: the command that makes this command block with its commands");
    }
  } else {
    // ---- any other block: what it is
    if (now) {
      const BlockState& bs = reg.state(now);
      std::string what = cmd::stateWords(reg, now);
      y += ui.paragraph(in.x, y, in.w, what, Color(220, 224, 232), 0.75f) + ui.u(2);
      std::vector<std::string> facts;
      if (bs.flags & SF_EMISSIVE) facts.push_back("glows");
      if (bs.fixed) facts.push_back("static (stays where it is)");
      else if (bs.physics != Physics::None) facts.push_back("loose (falls or flows)");
      if (bs.n > 1) facts.push_back(std::to_string(bs.n) + " layers");
      bool turned = false;
      for (int i = 0; i < bs.n; i++) turned = turned || bs.l[i].xf != 0;
      if (turned) facts.push_back("turned, sized or moved");
      if (!facts.empty()) {
        std::string f;
        for (auto& s : facts) f += (f.empty() ? "" : ", ") + s;
        y += ui.paragraph(in.x, y, in.w, f, Color(160, 166, 182), 0.75f) + ui.u(2);
      }
    } else {
      y += ui.paragraph(in.x, y, in.w, "Nothing here: the command below fills it", Color(160, 166, 182), 0.75f) + ui.u(2);
    }
    y += gap;
    d.text(in.x, y, "The command that makes it (change it and Apply):", px, ui.theme.textDim, false);
    y += 10 * px + ui.u(2);
    const float ab = touch ? ui.u(56) : ui.u(50);
    Rect fr{in.x, y, in.w - ab - gap, rowH + ui.u(2)};
    tweak.ed.draw(ui, edId, fr, epx, focused);
    if (Pointer* p = ui.owned(edId))
      if (p->released && !p->moved && fr.contains(p->x, p->y) && !focused) ui.setFocus(edId);
    bool apply = ui.button(ui.id("tweak_apply"), {fr.r() + gap, y, ab, fr.h}, "Apply", true, true) || sent;
    y = fr.b() + ui.u(2);
    Rect listAt{fr.x, fr.y, fr.w, fr.h};
    if (focused) {
      float hh = tweak.ed.drawHint(ui, in.x, y, in.w, px);
      listAt.h += hh + ui.u(2);
      y += hh;
      if (touch) {
        float used = 0;
        tweak.ed.drawChips(ui, ui.id("tweak_chips"), {in.x, y + ui.u(2), in.w, std::max(0.0f, in.b() - y)}, epx, reg, icons, used);
        if (used > 0) y += used + ui.u(4);
      }
    }
    y += gap;
    // corners of the selection, the line to the clipboard
    {
      const float w3 = std::floor((in.w - 2 * gap) / 3);
      Rect b1{in.x, y, w3, rowH}, b2{b1.r() + gap, y, w3, rowH}, b3{b2.r() + gap, y, in.r() - b2.r() - gap, rowH};
      if (ui.button(ui.id("tweak_pos1"), b1, "Corner 1")) runCommand("/pos1 " + cmd::fmtPos(cell));
      if (ui.button(ui.id("tweak_pos2"), b2, "Corner 2")) runCommand("/pos2 " + cmd::fmtPos(cell));
      if (ui.button(ui.id("tweak_copyline"), b3, "Copy")) {
        std::string line = "/" + tweak.ed.text;
        SDL_SetClipboardText(line.c_str());
        toast("Copied");
      }
      y += rowH + gap;
    }
    d.text(in.x, y, touch ? "\"there\" in commands is this block now" : "I: the panel of the block you look at", px,
           Color(140, 146, 162), false);
    tweak.lastH = y + 10 * px + ui.u(8) - P.y;
    if (focused && !touch) tweak.ed.drawList(ui, ui.id("tweak_list"), listAt, epx, false, reg, icons, 7);
    if (apply && !tweak.ed.text.empty()) {
      std::string line = tweak.ed.text;
      runCommand(line[0] == '/' ? line : "/" + line);
      tweak.saved.text = tweak.ed.text = recreateLine(reg, world->get(cell), cell, nullptr);  // (refreshed as it changes)
      tweak.ed.setText(tweak.ed.text, reg);
      tweak.saved.text = tweak.ed.text;
    }
  }
  if (close) closeTweak();
}
