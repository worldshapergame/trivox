// Trivox commands: every command, with its words (the table at the end: names, the noun after the verb, phrases,
// flags, help, examples) and what it does. The table drives the parser, the colours, the suggestions, /help and the
// reference in the docs.
#include "cmd/schema.h"
#include "cmd/host.h"
#include "cmd/cmdutil.h"
#include "cmd/docs.h"
#include "cmd/parser.h"
#include "cmd/vocab.h"
#include "cmd/lexer.h"
#include "world/world.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>

namespace cmd {

// ------------------------------------------------------------------ shared with the other command files (cmdutil.h)
std::string plural(int64_t n, const std::string& one, const std::string& many) {
  return fmtCount(n) + " " + (n == 1 ? one : many);
}
// 50, 12.5 (one decimal at most)
std::string num1(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.1f", v);
  std::string s = b;
  if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
  if (s == "-0") s = "0";
  return s;
}

namespace {

vec3 centre(ivec3 c) { return vec3((float)c.x + 0.5f, (float)c.y + 0.5f, (float)c.z + 0.5f); }
ivec3 floorv3(vec3 p) { return ivec3(ifloor(p.x), ifloor(p.y), ifloor(p.z)); }
std::string clockText(double t) {
  int m = (int)std::lround(t * 24 * 60) % (24 * 60);
  char b[16];
  std::snprintf(b, sizeof b, "%02d:%02d", m / 60, m % 60);
  return b;
}
const char* compass(float yaw) {  // yaw 0: north, clockwise
  static const char* n[8] = {"north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"};
  float d = yaw * 180.0f / 3.14159265f;
  int k = (int)std::lround(d / 45.0f);
  return n[((k % 8) + 8) % 8];
}
std::string compassOf(ivec3 d) {
  if (d.x == 0 && d.z == 0) return d.y > 0 ? "straight up" : d.y < 0 ? "straight down" : "right here";
  return compass(std::atan2((float)d.x, (float)-d.z));
}
std::string who(Exec& ex) {
  if (ex.ctx().hasSelf) return "Command block";
  PlayerInfo p;
  if (ex.ctx().player >= 0 && ex.playerInfo(ex.ctx().player, p)) return p.name;
  return "Server";
}
std::string playerName(Exec& ex, int id) {
  PlayerInfo p;
  if (id == ex.ctx().player) return "you";
  return ex.playerInfo(id, p) ? p.name : "player " + std::to_string(id);
}
std::string playersText(Exec& ex, const std::vector<int>& ids) {
  if (ids.size() == 1) return playerName(ex, ids[0]);
  return plural((int64_t)ids.size(), "player", "players");
}

// one layer in words that make it again ("oak planks and moss veins width 30 stairs rot 5", "marble coloured
// vermilion")
std::string layerWords(const Registry& reg, const Layer& l) {
  std::string s = normName(reg.tex(l.texA).name);
  if (l.paintA) s += " coloured " + paintWords(reg, l.paintA);
  if (l.mix != MIX_NONE && l.mix < MIX_COUNT) {
    s += " and " + normName(reg.tex(l.texB).name);
    if (l.paintB) s += " coloured " + paintWords(reg, l.paintB);
    s += " " + Vocab::mixName(l.mix);
    for (int i = 0; i < 4; i++) {
      std::string pn = normName(kMixParamNames[l.mix][i]);
      if (pn.empty() || pn == "-") continue;
      double v = pn == "seed" ? l.p[i] : pn == "angle" ? l.p[i] * 180.0 / 255.0 : l.p[i] * 100.0 / 255.0;
      s += " " + pn + " " + num1(v);
    }
  }
  if (l.model != (uint16_t)reg.modelFull) s += " " + normName(reg.model(l.model).name);
  if (l.rot) s += " rot " + std::to_string(l.rot);
  return s;
}
}  // namespace

std::string paintWords(const Registry& reg, uint16_t paint) {
  if (!paint) return "no colour";
  const Paint& p = reg.paint(paint);
  std::string s = reg.colourNameOf(p.rgb());
  if (s.empty()) s = hexColour(p.rgb());
  if (p.mode != PAINT_PAINT && p.mode < PAINT_COUNT) {
    std::string m = kPaintModeNames[p.mode];
    for (char& c : m) c = (char)std::tolower((unsigned char)c);
    s += " " + m;
  }
  if (p.amount != 255) s += " " + num1(p.amount / 2.55) + "%";  // (to a tenth: read back, the same amount)
  return s;
}

std::string stateWords(const Registry& reg, uint32_t s) {
  if (!s) return "air";
  const BlockState& b = reg.state(s);
  std::string out;
  for (int i = 0; i < b.n; i++) out += (i ? " + " : "") + layerWords(reg, b.l[i]);
  return out;
}

// the area a target names: what blocks in which area ("ice in the selection"), or an area
bool targetArea(Exec& ex, const Stmt& st, RegionP& area, FilterP& f, std::string& where) {
  // (its `in` phrase, when that is an area: cover selection in snow has a block there)
  int ii = st.cmd ? st.cmd->phraseIndex("in") : -1;
  NodeP obj = st.object, in = ii >= 0 && (st.cmd->phrases[(size_t)ii].kind & (K_AREA | K_TARGET)) ? st.phrase(ii) : nullptr;
  if (obj && obj->k == N::Matching) {
    if (!ex.filter(obj->kid(0), f)) return false;
    NodeP an = obj->kid(1) ? obj->kid(1) : in;
    if (an) return ex.area(an, area);
    area = ex.defaultArea(where);
    return true;
  }
  if (!obj) {
    if (!in) return ex.fail(st.cmd->name() + " what? (blocks like ice, or an area like the selection)"), false;
    return ex.area(in, area);
  }
  if (!ex.area(obj, area)) return false;
  if (in) {
    RegionP b;
    if (!ex.area(in, b)) return false;
    area = intersectRegion(area, b);
  }
  return true;
}
// the line a finished edit reports
std::function<void(EditOp&)> reporter(Exec& ex, const std::string& verb, const std::string& what) {
  Teller tell = ex.teller();
  return [tell, verb, what](EditOp& op) {
    if (!tell.any() || op.quiet) return;
    std::string s = op.changed ? verb + " " + plural(op.changed, "block", "blocks") + what : "Nothing to change" + what;
    if (op.undoDropped) s += " (too big to undo)";
    tell(s, 1);
  };
}
std::shared_ptr<const CmdBlock> commandsAt(Exec& ex, ivec3 p) {
  const CmdBlock* b = ex.host.blocks.get(p);
  return b ? std::make_shared<CmdBlock>(*b) : nullptr;
}
int startArea(Exec& ex, RegionP area, std::function<bool(ivec3, uint32_t, uint32_t&)> fn, std::function<void(EditOp&)> done) {
  if (area->empty()) return ex.fail("that area is empty"), RES_ERR;
  auto op = std::make_unique<EditOp>();
  op->area = area;
  op->fn = std::move(fn);
  op->done = std::move(done);
  return ex.edit(std::move(op));
}
int startList(Exec& ex, Edits list, std::function<void(EditOp&)> done, bool record, Carry carry) {
  auto op = std::make_unique<EditOp>();
  op->list = std::move(list);
  op->record = record;
  op->carry = std::move(carry);
  op->done = std::move(done);
  return ex.edit(std::move(op));
}

namespace {

// ------------------------------------------------------------------ building
// where a fill puts blocks: the whole area, or a part of its shape (bits)
enum : uint8_t { S_HOLLOW = 1, S_OUTLINE = 2, S_FRAME = 4, S_WALLS = 8, S_FLOOR = 16, S_CEIL = 32 };

int runFill(Exec& ex, const Stmt& st) {
  RegionP area;
  BlockP blk;
  FilterP only;
  if (!ex.area(st.object, area) || !ex.block(ex.ph("with"), blk)) return RES_ERR;
  if (NodeP r = ex.ph("replacing"))
    if (!ex.filter(r, only)) return RES_ERR;
  uint8_t shape = (ex.flag("hollow") ? S_HOLLOW : 0) | (ex.flag("outline") ? S_OUTLINE : 0) |
                  (ex.flag("frame") ? S_FRAME : 0) | (ex.flag("walls") ? S_WALLS : 0) | (ex.flag("floor") ? S_FLOOR : 0) |
                  (ex.flag("ceiling") ? S_CEIL : 0);
  bool keep = ex.flag("keep");
  Registry* reg = &ex.reg;
  std::shared_ptr<Reader> rd = area->readsWorld ? std::make_shared<Reader>(ex.world) : nullptr;
  ivec3 lo = area->lo, hi = area->hi;
  auto fn = [=](ivec3 p, uint32_t cur, uint32_t& out) {
    if (keep && cur) return false;
    if (only && !only->matches(*reg, cur)) return false;
    if (shape) {
      bool o[3], below = false, above = false;
      for (int a = 0; a < 3; a++) {
        ivec3 e(a == 0, a == 1, a == 2);
        bool m = !area->contains(p - e, rd.get()), q = !area->contains(p + e, rd.get());
        o[a] = m || q;
        if (a == 1) { below = m; above = q; }
      }
      int edges = (int)o[0] + (int)o[1] + (int)o[2];
      bool on = ((shape & (S_HOLLOW | S_OUTLINE)) && edges > 0) || ((shape & S_FRAME) && edges >= 2) ||
                ((shape & S_WALLS) && (o[0] || o[2])) || ((shape & S_FLOOR) && below) || ((shape & S_CEIL) && above);
      if (!on) {
        if (!(shape & S_HOLLOW)) return false;
        out = 0;  // hollow: what is inside goes
        return true;
      }
    }
    out = blk->stateAt(*reg, p, lo, hi);
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Filled", " with " + blk->describe(ex.reg)));
}

int runReplace(Exec& ex, const Stmt& st) {
  FilterP f;
  BlockP blk;
  RegionP area;
  std::string where;
  if (!ex.filter(st.object, f) || !ex.block(ex.ph("with"), blk)) return RES_ERR;
  if (NodeP in = ex.ph("in")) {
    if (!ex.area(in, area)) return RES_ERR;
  } else {
    area = ex.defaultArea(where);
  }
  Registry* reg = &ex.reg;
  ivec3 lo = area->lo, hi = area->hi;
  auto fn = [=](ivec3 p, uint32_t cur, uint32_t& out) {
    if (!f->matches(*reg, cur)) return false;
    out = blk->stateAt(*reg, p, lo, hi);
    return true;
  };
  return startArea(ex, area, fn,
                   reporter(ex, "Replaced", " of " + f->describe(ex.reg) + " with " + blk->describe(ex.reg) + (where.empty() ? "" : " " + where)));
}

int runDelete(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  Registry* reg = &ex.reg;
  auto fn = [=](ivec3, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    if (!f) {
      out = 0;
      return true;
    }
    // what matches goes; the other layers of its cell stay ("delete lantern": the glass round it stays)
    if (!f->matches(*reg, cur)) return false;
    const BlockState& b = reg->state(cur);
    Layer keep[MAX_LAYERS];
    int n = 0;
    for (int i = 0; i < b.n; i++)
      if (!f->layerMatches(*reg, b.l[i])) keep[n++] = b.l[i];
    if (f->t == FilterVal::PROP || f->t == FilterVal::NOT) n = 0;  // (what a whole cell is: all of it)
    out = n ? reg->withFixed(reg->internLayers(keep, n), b.fixed) : 0;  // (what stays stays static)
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Deleted", f ? " of " + f->describe(ex.reg) + (where.empty() ? "" : " " + where) : ""));
}

int runPaint(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  BlockP blk;
  std::string where;
  if (!targetArea(ex, st, area, f, where) || !ex.block(ex.ph("with"), blk)) return RES_ERR;
  if (blk->air) return ex.fail("paint with what? (a texture, like oak or stone and moss veins, or a colour)"), RES_ERR;
  Registry* reg = &ex.reg;
  ivec3 lo = area->lo, hi = area->hi;
  if (blk->colourOnly) {  // a colour alone: each block keeps its textures and takes the colour
    const uint16_t pa = blk->paintA, pb = blk->paintB;
    auto fc = [=](ivec3, uint32_t cur, uint32_t& out) {
      if (!cur) return false;
      const BlockState& b = reg->state(cur);
      Layer ls[MAX_LAYERS];
      bool any = false;
      for (int i = 0; i < b.n; i++) {
        ls[i] = b.l[i];
        if (f && f->t != FilterVal::PROP && !f->layerMatches(*reg, b.l[i])) continue;
        if (f && f->t == FilterVal::PROP && !f->matches(*reg, cur)) continue;
        ls[i].paintA = pa;
        ls[i].paintB = pb;
        any = true;
      }
      if (!any) return false;
      out = reg->withFixed(reg->internLayers(ls, b.n), b.fixed);
      return out != cur;
    };
    return startArea(ex, area, fc, reporter(ex, "Coloured", " " + (pa ? paintWords(ex.reg, pa) : std::string("with no colour"))));
  }
  auto fn = [=](ivec3 p, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    uint32_t ps = blk->stateAt(*reg, p, lo, hi);
    if (ps == BlockVal::KEEP || !ps) return false;
    const Layer& m = reg->state(ps).l[0];
    const BlockState& b = reg->state(cur);
    Layer ls[MAX_LAYERS];
    bool any = false;
    for (int i = 0; i < b.n; i++) {
      ls[i] = b.l[i];
      if (f && f->t != FilterVal::PROP && !f->layerMatches(*reg, b.l[i])) continue;
      if (f && f->t == FilterVal::PROP && !f->matches(*reg, cur)) continue;
      ls[i].texA = m.texA;
      ls[i].texB = m.texB;
      ls[i].mix = m.mix;
      std::memcpy(ls[i].p, m.p, 4);
      ls[i].paintA = m.paintA;  // (and its colours)
      ls[i].paintB = m.paintB;
      any = true;
    }
    if (!any) return false;
    out = reg->withFixed(reg->internLayers(ls, b.n), b.fixed);  // (a static block painted stays static)
    return true;
  };
  return startArea(ex, area, fn, reporter(ex, "Painted", " with " + blk->describe(ex.reg)));
}

// make static / make loose: blocks stay where they are (sand does not fall, a build does not drop), or move again
int runFix(Exec& ex, const Stmt& st, bool on) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  Registry* reg = &ex.reg;
  auto fn = [reg, f, on](ivec3, uint32_t cur, uint32_t& out) {
    if (!cur || (f && !f->matches(*reg, cur))) return false;
    out = reg->withFixed(cur, on);
    return out != cur;
  };
  return startArea(ex, area, fn, reporter(ex, "Made", std::string(on ? " static" : " loose") + (where.empty() ? "" : " " + where)));
}
int runMakeStatic(Exec& ex, const Stmt& st) { return runFix(ex, st, true); }
int runMakeLoose(Exec& ex, const Stmt& st) { return runFix(ex, st, false); }

int runPlace(Exec& ex, const Stmt& st) {
  BlockP blk;
  if (!ex.block(st.object, blk)) return RES_ERR;
  std::vector<Anchor> at;
  NodeP inside = ex.ph("inside");
  if (inside) {
    if (!ex.pos(inside, at)) return RES_ERR;
  } else if (NodeP a = ex.ph("at")) {
    if (!ex.pos(a, at)) return RES_ERR;
  } else {
    Anchor t;
    if (!ex.there(t, true))
      return ex.fail("look at a block, or say where: place " + blk->describe(ex.reg) + " at ~ ~ ~ (or under me, at there...)"), RES_ERR;
    t.cell = t.cell + DIRS[t.face >= 0 ? t.face : 2];  // in front of the face looked at
    at.push_back(Anchor::at(t.cell));
  }
  Edits list;
  Reader& rd = ex.reader();
  for (auto& a : at) {
    if (blk->air) {
      list.push_back({a.cell, 0});
      continue;
    }
    if (blk->variety != BlockAst::SINGLE || blk->pieces.size() <= 1) {
      uint32_t s = blk->stateAt(ex.reg, a.cell, a.cell, a.cell);
      if (s == BlockVal::KEEP) continue;
      if (inside && s) {  // in what is there: its layers and these
        uint32_t cur = rd.get(a.cell);
        if (cur) {
          const BlockState& c = ex.reg.state(cur);
          const BlockState& n = ex.reg.state(s);
          if (c.n + n.n > MAX_LAYERS) return ex.fail("that cell already has " + std::to_string(c.n) + " layers (4 at most)"), RES_ERR;
          for (int i = 0; i < n.n; i++)  // (the layer budget: no solid overlaps another)
            if (!ex.reg.fits(cur, n.l[i])) return ex.fail("that would overlap what is in " + fmtPos(a.cell)), RES_ERR;
          Layer ls[MAX_LAYERS];
          for (int i = 0; i < c.n; i++) ls[i] = c.l[i];
          for (int i = 0; i < n.n; i++) ls[c.n + i] = n.l[i];
          s = ex.reg.withFixed(ex.reg.internLayers(ls, c.n + n.n), c.fixed || n.fixed);
        }
      }
      list.push_back({a.cell, s});
      continue;
    }
    for (auto& p : blk->pieces) {  // a bigger block: each cell it reaches gets its piece
      if (!p.n) continue;
      ivec3 c = a.cell + p.cell;
      uint32_t s = ex.reg.internLayers(p.l, p.n);
      if (inside) {
        uint32_t cur = rd.get(c);
        if (cur) {
          const BlockState& cs = ex.reg.state(cur);
          if (cs.n + p.n > MAX_LAYERS) continue;
          bool fit = true;
          for (int i = 0; i < p.n && fit; i++) fit = ex.reg.fits(cur, p.l[i]);
          if (!fit) continue;  // (a piece that would overlap what is there is left out)
          Layer ls[MAX_LAYERS];
          for (int i = 0; i < cs.n; i++) ls[i] = cs.l[i];
          for (int i = 0; i < p.n; i++) ls[cs.n + i] = p.l[i];
          s = ex.reg.withFixed(ex.reg.internLayers(ls, cs.n + p.n), cs.fixed);
        }
      }
      list.push_back({c, s});
    }
  }
  std::string where = at.size() == 1 ? " at " + fmtPos(at[0].cell) : "";
  std::string what = blk->describe(ex.reg);
  Teller tell = ex.teller();
  size_t n = at.size();
  return startList(ex, std::move(list), [tell, what, where, n](EditOp& op) {
    if (!tell.any() || op.quiet) return;
    if (!op.changed) {
      tell("Nothing to change: " + what + " is already there", 1);
      return;
    }
    tell("Placed " + (n == 1 ? what : plural((int64_t)n, what, what)) + where, 1);
  });
}

// ------------------------------------------------------------------ selection
std::string sizeText(ivec3 a, ivec3 b) {
  ivec3 d(std::abs(a.x - b.x) + 1, std::abs(a.y - b.y) + 1, std::abs(a.z - b.z) + 1);
  return std::to_string(d.x) + " × " + std::to_string(d.y) + " × " + std::to_string(d.z) + " = " +
         plural((int64_t)d.x * d.y * d.z, "block", "blocks");
}
int runSelect(Exec& ex, const Stmt& st) {
  RegionP r;
  if (!ex.area(st.object, r)) return RES_ERR;
  if (r->empty()) return ex.fail("that area is empty"), RES_ERR;
  Session& s = ex.session();
  s.a = r->lo;
  s.b = r->hi;
  s.hasA = s.hasB = true;
  ex.out("Selected " + sizeText(s.a, s.b) + " (from " + fmtPos(s.a) + " to " + fmtPos(s.b) + ")", 1);
  return RES_OK;
}
int runCorner(Exec& ex, const Stmt& st, bool second) {
  Anchor a;
  if (st.object) {
    if (!ex.pos1(st.object, a)) return RES_ERR;
  } else if (!ex.there(a, true)) {
    a = ex.here();
  }
  Session& s = ex.session();
  (second ? s.b : s.a) = a.cell;
  (second ? s.hasB : s.hasA) = true;
  std::string msg = std::string(second ? "Corner 2" : "Corner 1") + " at " + fmtPos(a.cell);
  if (s.hasSel()) msg += ": " + sizeText(s.a, s.b);
  ex.out(msg, 1);
  return RES_OK;
}
int runPos1(Exec& ex, const Stmt& st) { return runCorner(ex, st, false); }
int runPos2(Exec& ex, const Stmt& st) { return runCorner(ex, st, true); }
int runDeselect(Exec& ex, const Stmt&) {
  Session& s = ex.session();
  s.hasA = s.hasB = false;
  ex.out("Nothing is selected", 1);
  return RES_OK;
}

// ------------------------------------------------------------------ information
int runInspect(Exec& ex, const Stmt& st) {
  Anchor a;
  if (st.object) {
    if (!ex.pos1(st.object, a)) return RES_ERR;
  } else if (!ex.there(a)) {
    return RES_ERR;
  }
  Reader& rd = ex.reader();
  uint32_t s = rd.get(a.cell);
  if (!rd.ready(a.cell)) return ex.fail(fmtPos(a.cell) + " is not loaded"), RES_ERR;
  if (!s) {
    ex.out(fmtPos(a.cell) + ": air", 0);
    return RES_OK;
  }
  const Registry& reg = ex.reg;
  const BlockState& b = reg.state(s);
  std::string props;
  auto add = [&](const std::string& p) { props += (props.empty() ? " (" : ", ") + p; };
  if (b.glowLayers) add("glows");
  if (b.fixed) add("static");
  if (b.physics == Physics::Powder && !b.fixed) add("falls");
  if (b.physics == Physics::Liquid) add("liquid");
  if (b.physics == Physics::Gas) add("gas");
  if (b.physics == Physics::Fire) add("fire");
  if (reg.explosiveOf(s) > 0) add("explosive");
  if (!props.empty()) props += ")";
  ex.out(fmtPos(a.cell) + ": " + stateWords(reg, s) + props, 0);
  bool turned = false;
  for (int i = 0; i < b.n; i++) turned = turned || b.l[i].xf != 0;
  if (b.n > 1 || turned)
    for (int i = 0; i < b.n; i++) {
      std::string l = "  layer " + std::to_string(i + 1) + ": " + layerWords(reg, b.l[i]);
      if (b.l[i].xf) {
        const Xform& x = reg.xform(b.l[i].xf);
        const int nat = reg.model(b.l[i].model).natural;  // (a real-size model's size is 1 at its real size)
        std::string w;
        auto say = [&](const std::string& s) { w += (w.empty() ? "" : ", ") + s; };
        if (x.q[0] || x.q[1] || x.q[2]) say("turned");
        if (x.size != nat) say("sized " + num1(x.size / (double)nat));
        if (x.mirror) say("mirrored");
        if (x.piece[0] || x.piece[1] || x.piece[2]) say("a piece of a bigger block");
        if (!w.empty()) l += " (" + w + ")";
      }
      ex.out(l, 0);
    }
  std::string extra;
  if (const CmdBlock* cb = ex.host.blocks.get(a.cell)) {
    std::string first = cb->text.substr(0, cb->text.find('\n'));
    if (first.size() > 60) first = first.substr(0, 57) + "...";
    std::string when = cb->trigger == TR_MANUAL ? "when something runs it" : cb->triggerWords();
    ex.out("  a command block: runs " + when + (cb->enabled ? "" : " (disabled)") +
           (cb->text.empty() ? ", no commands yet" : ": " + first + (first.size() < cb->text.size() ? " ..." : "")), 0);
    extra = " " + cb->words();
    if (extra == " ") extra.clear();
  } else if (ex.host.blocks.isBlock(s)) {
    ex.out("  a command block with no commands yet (set commands of " + fmtPos(a.cell) + " to { ... })", 0);
  }
  ex.out("To make it: /place " + stateWords(reg, s) + " at " + fmtPos(a.cell) + extra, 0);
  return RES_OK;
}

int runCount(Exec& ex, const Stmt& st) {
  RegionP area;
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return RES_ERR;
  if (area->volume() > 64ll * 1024 * 1024) return ex.fail("that area is too big to count at once"), RES_ERR;
  Reader& rd = ex.reader();
  int64_t n = 0;
  double vol = 0;
  for (int y = area->lo.y; y <= area->hi.y; y++)
    for (int z = area->lo.z; z <= area->hi.z; z++)
      for (int x = area->lo.x; x <= area->hi.x; x++) {
        ivec3 p(x, y, z);
        if (!area->contains(p, &rd)) continue;
        uint32_t s = rd.get(p);
        if (f ? !f->matches(ex.reg, s) : !s) continue;
        n++;
        if (s) {
          const BlockState& b = ex.reg.state(s);
          float v = 0;
          for (int i = 0; i < b.n; i++)
            if (!f || f->layerMatches(ex.reg, b.l[i])) v += ex.reg.model(b.l[i].model).volume;
          vol += std::min(1.0f, v);
        }
      }
  std::string what = f ? " of " + f->describe(ex.reg) : "";
  std::string msg = plural(n, "block", "blocks") + what + (where.empty() ? "" : " " + where);
  if (n) msg += " (" + num1(vol / 27.0) + " m³)";
  if (rd.missing) msg += "; part of the area is not loaded and was not counted";
  ex.out(msg, 0);
  Val v;
  v.t = Val::NUM;
  v.num = (double)n;
  ex.setVar("count", v);
  return RES_OK;
}

int runFind(Exec& ex, const Stmt& st) {
  FilterP f;
  if (!ex.filter(st.object, f)) return RES_ERR;
  Anchor h = ex.here();
  RegionP area;
  if (NodeP in = ex.ph("in")) {
    if (!ex.area(in, area)) return RES_ERR;
  } else {
    area = sphereRegion(centre(h.cell), 64.0f);
  }
  if (area->volume() > 16ll * 1024 * 1024) return ex.fail("that area is too big to search"), RES_ERR;
  Reader& rd = ex.reader();
  int64_t best = INT64_MAX, count = 0;
  ivec3 bp(0, 0, 0);
  for (int y = area->lo.y; y <= area->hi.y; y++)
    for (int z = area->lo.z; z <= area->hi.z; z++)
      for (int x = area->lo.x; x <= area->hi.x; x++) {
        ivec3 p(x, y, z);
        if (!area->contains(p, &rd) || !f->matches(ex.reg, rd.get(p))) continue;
        count++;
        ivec3 d = p - h.cell;
        int64_t d2 = (int64_t)d.x * d.x + (int64_t)d.y * d.y + (int64_t)d.z * d.z;
        if (d2 < best) { best = d2; bp = p; }
      }
  if (!count) {
    ex.out("No " + f->describe(ex.reg) + (ex.ph("in") ? " there" : " within 64 blocks"), 0);
    return RES_OK;
  }
  double d = std::sqrt((double)best);
  ex.out("Nearest " + f->describe(ex.reg) + ": " + fmtPos(bp) + ", " + num1(d) + " blocks (" + num1(d / 3) + " m) " +
             compassOf(bp - h.cell) + (count > 1 ? "; " + plural(count, "match", "matches") + " in all" : ""), 0);
  Val v;
  v.t = Val::POS;
  v.pos.push_back(Anchor::at(bp));
  ex.setVar("found", v);
  return RES_OK;
}

int runMeasure(Exec& ex, const Stmt& st) {
  Anchor a = ex.here(), b;
  NodeP from = ex.ph("from"), to = ex.ph("to");
  if (!to) to = st.object;
  if (from && !ex.pos1(from, a)) return RES_ERR;
  if (!to) {
    if (!ex.there(b)) return RES_ERR;
  } else if (!ex.pos1(to, b)) {
    return RES_ERR;
  }
  ivec3 d = b.cell - a.cell;
  double len = std::sqrt((double)d.x * d.x + (double)d.y * d.y + (double)d.z * d.z);
  ex.out("From " + fmtPos(a.cell) + " to " + fmtPos(b.cell) + ": " + num1(len) + " blocks (" + num1(len / 3) + " m), " +
             "x " + std::to_string(d.x) + ", y " + std::to_string(d.y) + ", z " + std::to_string(d.z) + ", " + compassOf(d), 0);
  Val v;
  v.t = Val::NUM;
  v.num = len;
  ex.setVar("distance", v);
  return RES_OK;
}

int runWhere(Exec& ex, const Stmt& st) {
  std::vector<int> ids;
  if (st.object) {
    if (!ex.players(st.object, ids)) return RES_ERR;
  } else {
    PlayerInfo p;
    if (!ex.runner(p)) {
      Anchor h = ex.here();
      ex.out("Here: " + fmtPos(h.cell), 0);
      return RES_OK;
    }
    ids.push_back(p.id);
  }
  for (int id : ids) {
    PlayerInfo p;
    if (!ex.playerInfo(id, p)) continue;
    ivec3 c(ifloor(p.feet.x), ifloor(p.feet.y + 0.01f), ifloor(p.feet.z));
    std::string name = id == ex.ctx().player ? "You are" : p.name + " is";
    ex.out(name + " at " + fmtPos(c) + " (" + num1(p.feet.y / 3) + " m up), facing " + compass(p.yaw) + ", in chunk " +
               fmtPos(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS)) + (p.flying ? ", flying" : ""), 0);
  }
  return RES_OK;
}

void outList(Exec& ex, const std::string& title, const std::vector<std::string>& items) {
  ex.out(title + " (" + fmtCount((int64_t)items.size()) + "):", 0);
  std::string line;
  for (auto& it : items) {
    if (!line.empty() && line.size() + it.size() + 2 > 90) {
      ex.out("  " + line, 0);
      line.clear();
    }
    line += (line.empty() ? "" : ", ") + it;
  }
  if (!line.empty()) ex.out("  " + line, 0);
}

int runTasks(Exec& ex, const Stmt&);
int runList(Exec& ex, const Stmt& st) {
  std::string what = st.object ? normName(st.object->s) : "";
  const Registry& reg = ex.reg;
  std::vector<std::string> items;
  if (what == "textures" || what == "texture" || what == "materials" || what == "blocks") {
    for (int id : reg.creativeTextures()) items.push_back(normName(reg.tex(id).name));
    outList(ex, "Textures", items);
  } else if (what == "models" || what == "model" || what == "shapes") {
    for (int m = 0; m < reg.modelCount(); m++)
      if (!reg.model(m).hidden) items.push_back(normName(reg.model(m).name));
    outList(ex, "Models", items);
  } else if (what == "mixes" || what == "mix" || what == "mixing" || what == "mix modes") {
    for (int m = 1; m < MIX_COUNT; m++) {
      std::string s = Vocab::mixName(m) + " (";
      bool first = true;
      for (int i = 0; i < 4; i++) {
        std::string pn = normName(kMixParamNames[m][i]);
        if (pn.empty() || pn == "-") continue;
        s += (first ? "" : ", ") + pn;
        first = false;
      }
      items.push_back(s + ")");
    }
    outList(ex, "Mixes (stone and moss veins 30%; parameters by name: scale 50, seed 7)", items);
  } else if (what == "players" || what == "player" || what == "who") {
    for (auto& p : ex.env.players()) items.push_back(p.name);
    outList(ex, "Players", items);
  } else if (what == "commands" || what == "command" || what == "verbs") {
    for (const CmdDef* c : commands()) items.push_back(c->name());
    outList(ex, "Commands (help <command> tells more)", items);
  } else if (what == "variables" || what == "vars" || what == "variable") {
    for (auto& v : ex.task.locals) items.push_back("$" + v.first + " = " + v.second.show(reg));
    for (auto& v : ex.session().vars) items.push_back("$" + v.first + " = " + v.second.show(reg));
    for (auto& v : ex.host.globals()) items.push_back("$" + v.first + " = " + v.second.show(reg) + " (global)");
    outList(ex, "Variables", items);
  } else if (what == "aliases" || what == "alias" || what == "names") {
    for (int t = 0; t < reg.textureCount(); t++)
      for (auto& a : reg.tex(t).aliases) items.push_back(a + " = " + normName(reg.tex(t).name));
    for (int m = 0; m < reg.modelCount(); m++)
      for (auto& a : reg.model(m).aliases) items.push_back(a + " = " + normName(reg.model(m).name));
    outList(ex, "Other names", items);
  } else if (what == "tasks") {
    return runTasks(ex, st);
  } else {
    return ex.fail("list textures, models, mixes, players, commands, variables, aliases or tasks"), RES_ERR;
  }
  return RES_OK;
}

std::string toLowerAscii(std::string s) {
  for (char& ch : s)
    if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
  return s;
}

int runHelp(Exec& ex, const Stmt& st) {
  std::string what = st.object ? (st.object->k == N::Num ? fmtNum(st.object->num) : normName(st.object->s)) : "";
  if (what.empty()) {
    ex.out("Commands read like English: /fill from ~ ~ ~ to ~5 ~3 ~5 with stone; /place ice under me; /delete ice", 0);
    std::vector<std::string> groups;
    for (const CmdDef* c : commands())
      if (std::find(groups.begin(), groups.end(), c->group) == groups.end()) groups.push_back(c->group);
    for (auto& g : groups) {
      std::string line = g + ":";
      for (const CmdDef* c : commands())
        if (c->group == g) line += " " + c->name();
      ex.out(line, 0);
    }
    ex.out("help <command> shows how one works. Separate commands with ; or then. Tutorials are in the pause menu.", 0);
    return RES_OK;
  }
  const CmdDef* c = command(what);
  if (!c) {
    // a topic: the lesson about it
    std::vector<Lesson> ls = lessons(docsText());
    int li = findLesson(ls, what);
    if (li >= 0) {
      ex.out("The lesson \"" + ls[(size_t)li].title + "\" explains it: /tutorial " + toLowerAscii(ls[(size_t)li].title) +
                 " (or the pause menu's Tutorials)", 0);
      return RES_OK;
    }
    std::vector<std::pair<int, std::string>> near;
    for (const CmdDef* d : commands())
      for (auto& n : d->nameList) {
        int e = editDistance(what, n, 2);
        if (e <= 2) near.push_back({e, d->name()});
      }
    std::sort(near.begin(), near.end());
    std::string msg = "there is no command `" + what + "`";
    if (!near.empty()) msg += " (did you mean " + near[0].second + "?)";
    return ex.fail(msg), RES_ERR;
  }
  ex.out(c->name() + ": " + c->help, 0);
  ex.out("  " + c->usage(), 0);
  if (c->nameList.size() > 1) {
    std::string also = "  also:";
    for (size_t i = 1; i < c->nameList.size(); i++) also += " " + c->nameList[i];
    ex.out(also, 0);
  }
  for (auto& e : c->examples) ex.out("  /" + e, 0);
  if (!c->more.empty()) ex.out("  " + c->more, 0);
  return RES_OK;
}

// the Tutorials tab, at a lesson (or a command's entry in the reference)
int runTutorial(Exec& ex, const Stmt& st) {
  std::string words = st.object ? (st.object->k == N::Num ? fmtNum(st.object->num) : st.object->s) : "";
  PlayerInfo me;
  int who = ex.runner(me) ? me.id : -1;
  if (!words.empty()) {
    std::vector<Lesson> ls = lessons(docsText());
    if (findLesson(ls, words) < 0 && !command(normName(words))) {
      std::string all;
      for (auto& l : ls) all += (all.empty() ? "" : ", ") + toLowerAscii(l.title);
      return ex.fail("there is no lesson about `" + words + "` (lessons: " + all + ")"), RES_ERR;
    }
  }
  if (who < 0 || !ex.env.openTutorial(who, words))
    ex.out("The tutorials are in the pause menu: its Tutorials tab" + std::string(words.empty() ? "" : " (search for " + words + ")"), 0);
  return RES_OK;
}

int runCalc(Exec& ex, const Stmt& st) {
  double v;
  if (!ex.num(st.object, v)) return RES_ERR;
  ex.out("= " + fmtNum(v), 0);
  Val r;
  r.t = Val::NUM;
  r.num = v;
  ex.setVar("result", r);
  return RES_OK;
}

int runSeed(Exec& ex, const Stmt&) {
  ex.out("Seed: " + std::to_string(ex.world.gen().params().seed), 0);
  return RES_OK;
}

// ------------------------------------------------------------------ players and the world
bool passable(const Registry& reg, uint32_t s) {
  if (!s) return true;
  const BlockState& b = reg.state(s);
  return b.colTop == 0 || b.physics == Physics::Liquid || b.physics == Physics::Gas || b.physics == Physics::Fire;
}
int runTp(Exec& ex, const Stmt& st) {
  std::vector<int> ids;
  NodeP to = ex.ph("to");
  if (st.object && !to) {  // "tp @bob": you to them
    std::vector<int> them;
    if (!ex.players(st.object, them)) return RES_ERR;
    PlayerInfo me, t;
    if (!ex.runner(me)) return ex.fail("tp to where?"), RES_ERR;
    if (them.empty() || !ex.playerInfo(them[0], t)) return ex.fail("no such player"), RES_ERR;
    ex.env.teleport(me.id, t.feet);
    ex.out("Teleported to " + t.name, 1);
    return RES_OK;
  }
  if (st.object) {
    if (!ex.players(st.object, ids)) return RES_ERR;
  } else {
    PlayerInfo me;
    if (!ex.runner(me)) return ex.fail("tp who? (no player runs this)"), RES_ERR;
    ids.push_back(me.id);
  }
  if (!to) return ex.fail("tp to where? (tp to there, tp to 0 40 0, tp to @bob)"), RES_ERR;
  Anchor a;
  if (!ex.pos1(to, a)) return RES_ERR;
  vec3 dest;
  if (a.hasExact) {
    dest = a.exact;
  } else {
    // feet in the first spot from there up with room to stand (tp there: on top of the block looked at)
    Reader& rd = ex.reader();
    ivec3 c = a.cell;
    for (int k = 0; k < 256; k++, c.y++) {
      bool free = true;
      for (int h = 0; h < 6 && free; h++) free = passable(ex.reg, rd.get(c + ivec3(0, h, 0)));
      if (free) break;
    }
    dest = vec3((float)c.x + 0.5f, (float)c.y, (float)c.z + 0.5f);
  }
  for (int id : ids) ex.env.teleport(id, dest);
  ex.out("Teleported " + playersText(ex, ids) + " to " + fmtPos(floorv3(dest)), 1);
  return RES_OK;
}

int runGive(Exec& ex, const Stmt& st) {
  BlockP blk;
  if (!ex.block(st.object, blk)) return RES_ERR;
  if (blk->air || !blk->state) {
    if (blk->variety != BlockAst::SINGLE && !blk->choices.empty() && blk->choices[0].second->state) blk = blk->choices[0].second;
    else return ex.fail("air cannot be held"), RES_ERR;
  }
  std::vector<int> ids;
  if (NodeP to = ex.ph("to")) {
    if (!ex.players(to, ids)) return RES_ERR;
  } else {
    PlayerInfo me;
    if (!ex.runner(me)) return ex.fail("give to whom?"), RES_ERR;
    ids.push_back(me.id);
  }
  int slot = -1;
  if (NodeP sn = ex.ph("slot")) {
    double v;
    if (!ex.num(sn, v)) return RES_ERR;
    if (v < 1 || v > 9) return ex.fail("the hotbar has slots 1 to 9"), RES_ERR;
    slot = (int)v - 1;
  }
  int given = 0;
  for (int id : ids) given += ex.env.give(id, blk->state, slot) ? 1 : 0;
  if (!given) return ex.fail("could not give it"), RES_ERR;
  std::string note = blk->pieces.size() > 1 ? " (a piece of it: bigger blocks are placed with /place)" : "";
  ex.out("Gave " + blk->describe(ex.reg) + " to " + playersText(ex, ids) + note, 1);
  return RES_OK;
}

bool boolWord(const NodeP& n, bool& v) {
  if (!n) return false;
  std::string w = n->k == N::Num ? (n->num != 0 ? "on" : "off") : normName(n->s);
  if (w == "on" || w == "yes" || w == "true" || w == "start" || w == "1") { v = true; return true; }
  if (w == "off" || w == "no" || w == "false" || w == "stop" || w == "0") { v = false; return true; }
  return false;
}
int runFly(Exec& ex, const Stmt& st) {
  std::vector<int> ids;
  if (NodeP f = ex.ph("for")) {
    if (!ex.players(f, ids)) return RES_ERR;
  } else {
    PlayerInfo me;
    if (!ex.runner(me)) return ex.fail("fly for whom?"), RES_ERR;
    ids.push_back(me.id);
  }
  bool set = false, on = false;
  if (st.object && st.object->k != N::Word) return ex.fail("fly on, fly off, or fly (on or off)"), RES_ERR;
  if (st.object) {
    if (normName(st.object->s) != "toggle" && !boolWord(st.object, on)) return ex.fail("fly on or fly off"), RES_ERR;
    set = normName(st.object->s) != "toggle";
  }
  for (int id : ids) {
    PlayerInfo p;
    if (!ex.playerInfo(id, p)) continue;
    bool v = set ? on : !p.flying;
    ex.env.setFlying(id, v);
    ex.out((id == ex.ctx().player ? std::string("You are ") : p.name + " is ") + (v ? "flying" : "not flying"), 1);
  }
  return RES_OK;
}

int runLook(Exec& ex, const Stmt& st) {
  PlayerInfo me;
  if (!ex.runner(me)) return ex.fail("no one to turn"), RES_ERR;
  NodeP at = ex.ph("at");
  if (!at) at = st.object;
  if (!at) return ex.fail("look where? (look north, look at there, look at 0 40 0)"), RES_ERR;
  float yaw, pitch;
  if (at->k == N::Offset && !at->kid(0) && !at->kid(1)) {  // a direction: that way, level
    vec3 d((float)at->v.x, (float)at->v.y, (float)at->v.z);
    if (at->a == 1) {  // yours: turned from where you look
      float y = me.yaw;
      vec3 f(std::sin(y), 0, -std::cos(y)), r(std::cos(y), 0, std::sin(y));
      d = r * d.x + vec3(0, d.y, 0) + f * d.z;
    }
    yaw = (d.x == 0 && d.z == 0) ? me.yaw : std::atan2(d.x, -d.z);
    pitch = d.y > 0.5f ? 1.55f : d.y < -0.5f ? -1.55f : 0.0f;
  } else {
    Anchor a;
    if (!ex.pos1(at, a)) return RES_ERR;
    vec3 d = (a.hasExact ? a.exact + vec3(0, 5, 0) : centre(a.cell)) - me.eye;
    if (length(d) < 1e-3f) return ex.fail("you are there already"), RES_ERR;
    yaw = std::atan2(d.x, -d.z);
    pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
  }
  ex.env.look(me.id, yaw, pitch);
  ex.out(std::string("Looking ") + compass(yaw) + (pitch > 0.3f ? ", up" : pitch < -0.3f ? ", down" : ""), 1);
  return RES_OK;
}

// time: noon, 6:30, 18, add 2 hours, stop, start
int runTime(Exec& ex, const Stmt& st) {
  World& w = ex.world;
  std::string text;
  if (st.object && !ex.text(st.object, text)) return RES_ERR;
  auto toks = lex(text);
  bool add = false, changed = false;
  for (size_t i = 0; i < toks.size(); i++) {
    const Token& t = toks[i];
    std::string wd = t.t == T::Word ? t.text : "";
    if (wd == "set" || wd == "to" || wd == "is" || wd == "at" || wd == "of" || wd == "the" || (t.t == T::Sym && t.text == "=")) continue;
    if (wd == "add" || wd == "skip" || wd == "forward" || wd == "plus" || wd == "by" || (t.t == T::Sym && t.text == "+")) {
      add = true;
      continue;
    }
    if (wd == "stop" || wd == "pause" || wd == "freeze" || wd == "stopped") {
      w.timeCycle = false;
      changed = true;
      continue;
    }
    if (wd == "start" || wd == "resume" || wd == "run" || wd == "go" || wd == "unfreeze" || wd == "running") {
      w.timeCycle = true;
      changed = true;
      continue;
    }
    static const struct { const char* w; double t; } named[] = {
        {"midnight", 0.0}, {"dawn", 0.25}, {"sunrise", 0.25}, {"morning", 1.0 / 3}, {"day", 0.3}, {"daytime", 0.3},
        {"noon", 0.5}, {"midday", 0.5}, {"afternoon", 0.625}, {"sunset", 0.75}, {"dusk", 0.75}, {"evening", 0.8},
        {"night", 0.875}, {"nighttime", 0.875}};
    bool hit = false;
    for (auto& n : named)
      if (wd == n.w) {
        if (wd == "day" && add) {  // add 1 day
          w.day += 1;
        } else {
          w.time = n.t;
        }
        hit = changed = true;
      }
    if (hit) continue;
    if (t.t == T::Number) {
      double v = t.num;
      double minutes = 0;
      std::string unit = t.unit;
      // 6:30 (pm)
      if (i + 2 < toks.size() && toks[i + 1].t == T::Sym && toks[i + 1].text == ":" && toks[i + 2].t == T::Number) {
        minutes = toks[i + 2].num;
        i += 2;
        unit = "";
      }
      if (unit.empty() && i + 1 < toks.size() && toks[i + 1].t == T::Word) {
        std::string u = toks[i + 1].text;
        if (u == "am" || u == "pm") {
          if (u == "pm" && v < 12) v += 12;
          if (u == "am" && v == 12) v = 0;
          i++;
        } else if (u == "days" || u == "day") {
          if (add) w.day += (int64_t)v;
          else w.day = (int64_t)v;
          changed = true;
          i++;
          continue;
        } else {
          std::string cu = canonicalUnit(u);
          if (!cu.empty()) {
            unit = cu;
            i++;
          }
        }
      }
      double hours = unit == "min" ? v / 60 : unit == "s" ? v / 3600 : v + minutes / 60;
      if (add) {
        w.addTime(hours / 24.0);
      } else {
        if (hours < 0 || hours > 24) return ex.fail("the time of day is 0 to 24 (time 18, time 6:30, time noon)"), RES_ERR;
        w.time = std::fmod(hours / 24.0, 1.0);
      }
      changed = true;
      continue;
    }
    return ex.fail("time noon, time 6:30, time 18, time add 2 hours, time stop or time start"), RES_ERR;
  }
  if (changed) ex.env.clockChanged();
  ex.out(std::string(changed ? "Time is now " : "It is ") + clockText(w.time) + " on day " + std::to_string(w.day + 1) +
             (w.timeCycle ? "" : " (stopped)"), changed ? 1 : 0);
  Val v;
  v.t = Val::NUM;
  v.num = w.time * 24;
  ex.setVar("time", v);
  return RES_OK;
}

int runSay(Exec& ex, const Stmt& st) {
  std::string t;
  if (!ex.text(st.object, t)) return RES_ERR;
  ex.env.say(who(ex), t);
  if (ex.ctx().hasSelf) ex.host.blockLog(ex.ctx().self, "said: " + t, 0);  // (its log keeps what it said)
  return RES_OK;
}
int runPrint(Exec& ex, const Stmt& st) {
  std::string t;
  if (!ex.text(st.object, t)) return RES_ERR;
  ex.out(t, 0);
  return RES_OK;
}
int runTell(Exec& ex, const Stmt& st) {
  std::vector<int> ids;
  std::string t;
  if (!ex.players(st.object, ids) || !ex.text(st.phrase(0), t)) return RES_ERR;
  for (int id : ids) ex.env.output(id, "[" + who(ex) + " to you] " + t, 0);
  return RES_OK;
}
int runToast(Exec& ex, const Stmt& st) {
  std::string t;
  if (!ex.text(st.object, t)) return RES_ERR;
  PlayerInfo me;
  if (ex.runner(me)) ex.env.toast(me.id, t);
  return RES_OK;
}

// ------------------------------------------------------------------ undo
int runUndo(Exec& ex, const Stmt& st, bool redo) {
  int count = 1;
  if (st.object) {
    double v;
    if (!ex.num(st.object, v)) return RES_ERR;
    if (v < 1) return ex.fail("undo 1 or more"), RES_ERR;
    count = (int)std::min(1000.0, v);
  }
  Session& s = ex.session();
  auto& from = redo ? s.redo : s.undo;
  if (from.empty()) return ex.fail(redo ? "nothing to redo" : "nothing to undo"), RES_ERR;
  std::vector<std::shared_ptr<UndoRec>> recs;
  Edits list;
  for (int k = 0; k < count && !from.empty(); k++) {
    auto r = from.back();
    from.pop_back();
    if (!redo) s.undoBytes -= std::min(s.undoBytes, r->bytes());
    recs.push_back(r);
    if (redo) {
      for (size_t i = 0; i < r->cells.size(); i++) list.push_back({r->cells[i], r->now[i]});
    } else {
      // a build turned into a body: the body goes (wherever it is now), its blocks come back
      if (r->body && r->body->id) {
        ex.env.removeBody(r->body->id);
        r->body->id = 0;
      }
      for (size_t i = r->cells.size(); i-- > 0;) list.push_back({r->cells[i], r->was[i]});
    }
  }
  CommandHost* host = &ex.host;
  CmdEnv* env = &ex.env;
  int session = ex.ctx().session;
  Teller tell = ex.teller();
  auto op = std::make_unique<EditOp>();
  op->list = std::move(list);
  op->record = false;
  op->verb = redo ? "redo" : "undo";
  // command blocks get back the commands they had (the oldest record's, when several are undone at once)
  for (auto& r : recs)
    for (auto& c : redo ? r->cbNow : r->cbWas) op->carry[c.first] = c.second;
  if (redo)  // (a turned build becomes its body again once its blocks are gone)
    op->applied = [env, recs, host](EditOp&) {
      for (auto it = recs.rbegin(); it != recs.rend(); ++it)
        if (auto& b = (*it)->body) {
          b->id = env->turnCells(b->cells, b->q, b->pivot, b->lift);
          for (auto& c : (*it)->cbWas)  // (its command blocks keep their commands in the body)
            if (c.second && b->id) host->blocks.parkEntry(c.first, *c.second);
        }
    };
  op->done = [host, tell, session, recs, redo](EditOp& o) {
    Session& ss = host->session(session);
    for (auto& r : recs) {
      if (r->selMoved) {  // (the selection goes back where it was, or with it again)
        ss.a = redo ? r->selA1 : r->selA0;
        ss.b = redo ? r->selB1 : r->selB0;
        ss.hasA = ss.hasB = true;
      }
      if (redo) {
        ss.undo.push_back(r);
        ss.undoBytes += r->bytes();
      } else {
        ss.redo.push_back(r);
      }
    }
    if (!tell.any() || o.quiet) return;
    std::string label = recs.size() == 1 ? recs[0]->label : plural((int64_t)recs.size(), "command", "commands");
    tell(std::string(redo ? "Redid " : "Undid ") + label + " (" + plural(o.changed, "block", "blocks") + ")", 1);
  };
  return ex.edit(std::move(op));
}
int runUndo1(Exec& ex, const Stmt& st) { return runUndo(ex, st, false); }
int runRedo(Exec& ex, const Stmt& st) { return runUndo(ex, st, true); }

int runHistory(Exec& ex, const Stmt&) {
  Session& s = ex.session();
  if (s.undo.empty() && s.redo.empty()) {
    ex.out("Nothing to undo yet", 0);
    return RES_OK;
  }
  ex.out("Undo history (newest first; " + fmtCount((int64_t)(s.undoBytes >> 10)) + " KB):", 0);
  int k = 0;
  for (auto it = s.undo.rbegin(); it != s.undo.rend() && k < 10; ++it, ++k)
    ex.out("  " + std::to_string(k + 1) + ". " + (*it)->label + " (" + plural((int64_t)(*it)->cells.size(), "block", "blocks") + ")", 0);
  if (!s.redo.empty()) ex.out("  redo has " + plural((int64_t)s.redo.size(), "command", "commands"), 0);
  return RES_OK;
}

int runCancel(Exec& ex, const Stmt&) {
  int n = 0;
  for (auto& t : ex.host.tasks())
    if (t->ctx.session == ex.ctx().session && t.get() != &ex.task && !t->dead) n++;
  ex.out(n ? "Cancelled " + plural(n, "running command", "running commands") : "Nothing is running", 1);
  for (auto& t : ex.host.tasks())
    if (t->ctx.session == ex.ctx().session && t.get() != &ex.task) ex.host.kill(t->id);
  return RES_OK;
}

int runSave(Exec& ex, const Stmt&) {
  ex.env.save();
  ex.out("Saved", 1);
  return RES_OK;
}

// ------------------------------------------------------------------ variables and logic
int setVariable(Exec& ex, const Stmt& st, bool global) {
  if (!st.object || st.object->k != N::Var) return ex.fail("let $name = value"), RES_ERR;
  NodeP vn = st.phrase(0);
  if (!vn) return ex.fail("let $" + st.object->s + " = what?"), RES_ERR;
  Val v;
  if (!ex.any(vn, v)) return RES_ERR;
  ex.setVar(st.object->s, v, global);
  ex.out("$" + st.object->s + " = " + v.show(ex.reg), 1);
  return RES_OK;
}
int runLet(Exec& ex, const Stmt& st) { return setVariable(ex, st, false); }
int runGlobal(Exec& ex, const Stmt& st) { return setVariable(ex, st, true); }

int runIf(Exec& ex, const Stmt& st, bool negate) {
  bool c;
  if (!ex.cond(st.object, c)) return RES_ERR;
  if (negate) c = !c;
  NodeP g = c ? ex.ph("do") : ex.ph("else");
  if (!g) return RES_OK;
  ex.host.push(ex.task, g, Task::Frame::SEQ, 0, nullptr, false);
  return RES_PUSH;
}
int runIf1(Exec& ex, const Stmt& st) { return runIf(ex, st, false); }
int runUnless(Exec& ex, const Stmt& st) { return runIf(ex, st, true); }

int runRepeat(Exec& ex, const Stmt& st) {
  NodeP g = ex.ph("do");
  if (!g) return ex.fail("repeat what? (repeat 5 times { ... })"), RES_ERR;
  if (NodeP w = ex.ph("while")) {
    bool c;
    if (!ex.cond(w, c)) return RES_ERR;
    if (!c) return RES_OK;
    ex.host.push(ex.task, g, Task::Frame::WHILE, 0, w, false);
    return RES_PUSH;
  }
  if (NodeP u = ex.ph("until")) {
    bool c;
    if (!ex.cond(u, c)) return RES_ERR;
    if (c) return RES_OK;
    ex.host.push(ex.task, g, Task::Frame::WHILE, 0, u, true);
    return RES_PUSH;
  }
  if (ex.flag("forever")) {
    ex.host.push(ex.task, g, Task::Frame::FOREVER, 0, nullptr, false);
    return RES_PUSH;
  }
  double n = 1;
  if (st.object && !ex.num(st.object, n)) return RES_ERR;
  if (!st.object) return ex.fail("repeat how many times? (repeat 5 times, repeat while ..., repeat forever)"), RES_ERR;
  int64_t k = (int64_t)std::floor(n + 1e-9);
  if (k <= 0) return RES_OK;
  ex.host.push(ex.task, g, Task::Frame::REPEAT, k, nullptr, false);
  return RES_PUSH;
}

int runDo(Exec& ex, const Stmt& st) {
  if (!st.object || st.object->k != N::Group) return ex.fail("do { ... }"), RES_ERR;
  ex.host.push(ex.task, st.object, Task::Frame::SEQ, 0, nullptr, false);
  return RES_PUSH;
}

int runRun(Exec& ex, const Stmt& st) {
  NodeP g = st.object;
  if (!g) return ex.fail("run what? (run { ... } or run \"text of commands\")"), RES_ERR;
  if (g->k != N::Group) {  // commands in a text ($variables filled in)
    std::string text;
    if (!ex.text(g, text)) return RES_ERR;
    ParseOpts o;
    o.chat = false;
    o.isDefinition = ex.host.isDefinition;
    ScriptP sc = parse(ex.reg, text, o);
    if (const Diag* d = sc->firstError()) return ex.fail("in `" + text + "`: " + d->msg), RES_ERR;
    auto n = std::make_shared<Node>();
    n->k = N::Group;
    n->script = sc;
    g = n;
  }
  if (ex.ctx().depth > 64) return ex.fail("commands ran commands more than 64 deep"), RES_ERR;
  ex.host.push(ex.task, g, Task::Frame::SEQ, 0, nullptr, false);
  return RES_PUSH;
}

int runWait(Exec& ex, const Stmt& st) {
  double s;
  if (!ex.seconds(st.object, s)) return RES_ERR;
  if (s < 0 || s > 86400) return ex.fail("wait 0 seconds to a day"), RES_ERR;
  ex.task.wakeAt = ex.env.now() + s;
  return RES_WAIT;
}

int runAfter(Exec& ex, const Stmt& st) {
  double s;
  if (!ex.seconds(st.object, s)) return RES_ERR;
  if (s < 0 || s > 86400) return ex.fail("after 0 seconds to a day"), RES_ERR;
  NodeP g = ex.ph("do");
  if (!g || !g->script) return ex.fail("after 5 s { ... }"), RES_ERR;
  Task& t = ex.host.spawn(ex.ctx(), g->script, &g->script->stmts, ex.env.now() + s, false);
  t.label = ex.src;
  t.locals = ex.task.locals;
  return RES_OK;
}

int runEvery(Exec& ex, const Stmt& st) {
  double s;
  if (!ex.seconds(st.object, s)) return RES_ERR;
  if (s < 0.05 || s > 86400) return ex.fail("every 0.05 seconds to a day"), RES_ERR;
  NodeP g = ex.ph("do");
  if (!g || !g->script) return ex.fail("every 2 s { ... }"), RES_ERR;
  double forS = 0;
  if (NodeP f = ex.ph("for"))
    if (!ex.seconds(f, forS)) return RES_ERR;
  Task& t = ex.host.spawn(ex.ctx(), g->script, &g->script->stmts, 0, true);
  t.label = ex.src;
  t.locals = ex.task.locals;
  Task::Frame& f = t.stack.back();
  f.kind = Task::Frame::FOREVER;
  f.every = s;
  if (forS > 0) f.endAt = ex.env.now() + forS;
  if (NodeP u = ex.ph("until")) {
    f.kind = Task::Frame::WHILE;
    f.cond = u;
    f.until = true;
  } else if (NodeP w = ex.ph("while")) {
    f.kind = Task::Frame::WHILE;
    f.cond = w;
  }
  ex.out("Started task " + std::to_string(t.id) + ": every " + num1(s) + " s (stop task " + std::to_string(t.id) + ")", 1);
  return RES_OK;
}

int runTasks(Exec& ex, const Stmt&) {
  int n = 0;
  for (auto& t : ex.host.tasks()) {
    if (t->dead || t.get() == &ex.task || t->ctx.session != ex.ctx().session) continue;
    if (!n++) ex.out("Running:", 0);
    double age = ex.env.now() - t->startedAt;
    ex.out("  task " + std::to_string(t->id) + ": " + (t->label.empty() ? std::string("(a command)") : t->label) + " (for " +
               num1(age) + " s)", 0);
  }
  if (!n) ex.out("No tasks are running", 0);
  return RES_OK;
}

int runStop(Exec& ex, const Stmt& st) {
  if (!st.object) return RES_STOP;  // the commands this is part of stop here
  std::string what;
  if (!ex.text(st.object, what)) return RES_ERR;
  auto toks = lex(what);
  std::vector<double> ids;
  bool all = false;
  for (auto& t : toks) {
    if (t.t == T::Number) ids.push_back(t.num);
    else if (t.t == T::Word && (t.text == "all" || t.text == "tasks" || t.text == "everything" || t.text == "every")) all = true;
  }
  int n = 0;
  if (!ids.empty()) {
    for (double id : ids) n += ex.host.kill((int)id) ? 1 : 0;
  } else if (all) {
    for (auto& t : ex.host.tasks())
      if (t->ctx.session == ex.ctx().session && t.get() != &ex.task) n += ex.host.kill(t->id) ? 1 : 0;
  } else {
    return ex.fail("stop (these commands), stop task 3, or stop all tasks"), RES_ERR;
  }
  ex.out(n ? "Stopped " + plural(n, "task", "tasks") : "No such task is running", n ? 1 : 3);
  return RES_OK;
}

}  // namespace

// ------------------------------------------------------------------ the table
PhraseDef P(const char* keys, uint32_t kind, bool required, bool implicit, const char* help) {
  PhraseDef p;
  p.keys = keys;
  p.kind = kind;
  p.required = required;
  p.implicit = implicit;
  p.help = help;
  return p;
}

void addCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef c) { out.push_back(std::move(c)); };
  // ---------------------------------------------------------------- Build
  {
    CmdDef c;
    c.names = "place|put|set|add|setblock";
    c.group = "Build";
    c.effect = O_CREATES;
    c.help = "places a block (or a bigger turned block) at a place; the block you look at if none is given";
    c.object = K_BLOCK;
    c.objectRequired = true;
    c.objectHelp = "block";
    c.phrases = {P("at", K_POS, false, true, "place"), P("inside|into", K_POS, false, false, "place (in what is there)")};
    c.flags = {"force"};
    c.examples = {"place ice under me", "place oak stairs facing north at 10 40 -3", "place lantern inside there",
                  "place stone and moss veins 30% slab upside down at there + 1 up", "place glass sized 2 turned 30 at ~ ~2 ~",
                  "place marble coloured #c03020 at there + 1 up", "place vermilion oak stairs facing north at there + 1 up"};
    c.run = runPlace;
    add(c);
  }
  {
    CmdDef c;
    c.names = "fill";
    c.group = "Build";
    c.effect = O_CREATES;
    c.help = "fills an area with a block (cube when no model is given)";
    c.object = K_AREA;
    c.objectRequired = true;
    c.objectHelp = "area";
    c.phrases = {P("with|using", K_BLOCK, true, false, "block"), P("replacing|only|where", K_FILTER, false, false, "what blocks")};
    c.flags = {"hollow", "outline|shell", "frame|edges", "walls", "floor", "ceiling|roof", "keep|keeping|only air|only empty", "force"};
    c.examples = {"fill from 0 40 0 to 10 45 10 with stone", "fill selection with oak planks hollow",
                  "fill around me radius 6 with glass replacing air", "fill selection with 70% stone, 30% andesite",
                  "fill from ~-5 ~ ~-5 to ~5 ~4 ~5 with stone bricks walls"};
    c.more = "hollow: the inside becomes air; outline: only the outer layer; frame: only the edges; walls, floor, "
             "ceiling: those sides; keep: only where there is air";
    c.run = runFill;
    add(c);
  }
  {
    CmdDef c;
    c.names = "replace|swap|change";
    c.group = "Build";
    c.effect = O_DESTROYS;
    c.help = "replaces blocks of a kind with another block (in the selection, or within 16 of you)";
    c.object = K_FILTER;
    c.objectRequired = true;
    c.objectHelp = "what blocks";
    c.phrases = {P("with|by|for|into", K_BLOCK, true, false, "block"), P("in|inside", K_AREA, false, true, "area")};
    c.flags = {"force"};
    c.examples = {"replace ice with water", "replace stone with stone bricks in selection", "replace grass or dirt with sand within 20"};
    c.run = runReplace;
    add(c);
  }
  {
    CmdDef c;
    c.names = "delete|remove|clear|erase|break|destroy|del";
    c.group = "Build";
    c.effect = O_DESTROYS;
    c.help = "removes blocks: a kind of block (in the selection, or within 16 of you), or everything in an area";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in|inside", K_AREA, false, true, "area")};
    c.flags = {"force"};
    c.examples = {"delete ice", "delete there", "delete selection", "delete all glass within 30", "delete lanterns in selection"};
    c.more = "a kind of block takes only its layers: delete lantern leaves the glass a lantern was inside";
    c.run = runDelete;
    add(c);
  }
  {
    CmdDef c;
    c.names = "paint|retexture|color|colour|recolor|recolour";
    c.group = "Build";
    c.effect = O_CREATES;
    c.help = "gives blocks another texture (or only a colour: they keep their textures) and keeps their shapes";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("with|using|to|as", K_BLOCK, true, false, "texture"), P("in|inside", K_AREA, false, true, "area")};
    c.flags = {"force"};
    c.examples = {"paint stairs with oak", "paint selection with stone and moss veins 30%", "paint there with gold",
                  "paint selection with ochre multiply 60%", "paint red marble with no colour"};
    c.run = runPaint;
    add(c);
  }
  {
    CmdDef c;
    c.names = "make static|static|anchor|pin|freeze in place";
    c.group = "Build";
    c.effect = O_CREATES;
    c.help = "makes blocks stay where they are: sand does not fall, water does not flow, a build does not drop";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in|inside", K_AREA, false, true, "area")};
    c.flags = {"force"};
    c.examples = {"make static selection", "make static gravel in selection", "anchor there"};
    c.more = "Blocks placed with the word static are static from the start (fill selection with gravel static), and so "
             "are those placed while Static is on in the placing settings (R, or hold the middle of the rotation pad). "
             "A static block is still broken, painted and blown up as any other; fire does not catch on it, and what "
             "is built on it is held up as if it stood on the ground. count static in selection finds them, and make "
             "loose lets them move again.";
    c.run = runMakeStatic;
    add(c);
  }
  {
    CmdDef c;
    c.names = "make loose|unstatic|unanchor|unpin";
    c.group = "Build";
    c.effect = O_CREATES;
    c.help = "lets static blocks move again: sand falls, water flows, what nothing holds up drops";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in|inside", K_AREA, false, true, "area")};
    c.flags = {"force"};
    c.examples = {"make loose selection", "make loose static within 10"};
    c.run = runMakeLoose;
    add(c);
  }
  addShapeCommands(out);
  addTransformCommands(out);
  addBlockCommands(out);
  addScriptCommands(out);
  addNatureCommands(out);
  addWorldCommands(out);
  // ---------------------------------------------------------------- Selection
  {
    CmdDef c;
    c.names = "select|sel|mark";
    c.group = "Selection";
    c.help = "selects an area (other commands use it: fill selection, delete ice in selection)";
    c.object = K_AREA;
    c.objectRequired = true;
    c.objectHelp = "area";
    c.examples = {"select from 0 40 0 to 10 50 10", "select there", "select around me radius 8"};
    c.run = runSelect;
    add(c);
  }
  {
    CmdDef c;
    c.names = "pos1|corner1|first corner|point1";
    c.group = "Selection";
    c.help = "sets the selection's first corner (the block you look at, or a place)";
    c.object = K_POS;
    c.objectHelp = "place";
    c.examples = {"pos1", "pos1 here", "pos1 0 40 0"};
    c.run = runPos1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "pos2|corner2|second corner|point2";
    c.group = "Selection";
    c.help = "sets the selection's second corner";
    c.object = K_POS;
    c.objectHelp = "place";
    c.examples = {"pos2", "pos2 there + 5 up"};
    c.run = runPos2;
    add(c);
  }
  {
    CmdDef c;
    c.names = "deselect|unselect|select none|forget selection";
    c.group = "Selection";
    c.help = "forgets the selection";
    c.examples = {"deselect"};
    c.run = runDeselect;
    add(c);
  }
  // ---------------------------------------------------------------- Info
  {
    CmdDef c;
    c.names = "inspect|what|info|what is|whats|identify";
    c.group = "Info";
    c.help = "tells what a block is and the command that makes it";
    c.object = K_POS;
    c.objectHelp = "place";
    c.examples = {"inspect", "what is there", "inspect under me"};
    c.run = runInspect;
    add(c);
  }
  {
    CmdDef c;
    c.names = "count|how many";
    c.group = "Info";
    c.help = "counts blocks of a kind (or all blocks in an area); $count keeps the number";
    c.object = K_TARGET;
    c.objectRequired = true;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("in|inside", K_AREA, false, true, "area")};
    c.examples = {"count ice", "count glowing in selection", "count selection"};
    c.run = runCount;
    add(c);
  }
  {
    CmdDef c;
    c.names = "find|locate|where is|search";
    c.group = "Info";
    c.help = "finds the nearest block of a kind (within 64 blocks); $found keeps where";
    c.object = K_FILTER;
    c.objectRequired = true;
    c.objectHelp = "what blocks";
    c.phrases = {P("in|inside", K_AREA, false, true, "area")};
    c.examples = {"find tnt", "where is the nearest lamp", "find ice within 200"};
    c.run = runFind;
    add(c);
  }
  {
    CmdDef c;
    c.names = "measure|distance|how far";
    c.group = "Info";
    c.help = "measures the distance between two places (from you when only one is given)";
    c.object = K_POS;
    c.objectHelp = "place";
    c.phrases = {P("from", K_POS, false, false, "place"), P("to|is", K_POS, false, false, "place")};
    c.examples = {"measure there", "measure from spawn to me", "how far is @bob"};
    c.run = runMeasure;
    add(c);
  }
  {
    CmdDef c;
    c.names = "where|where am i|pos|position|coords|coordinates|whereami";
    c.group = "Info";
    c.help = "tells where you (or a player) are, and which way you face";
    c.object = K_PLAYERS;
    c.objectHelp = "player";
    c.examples = {"where am i", "where @bob"};
    c.run = runWhere;
    add(c);
  }
  {
    CmdDef c;
    c.names = "list|show list";
    c.group = "Info";
    c.help = "lists textures, models, mixes, players, commands, variables, aliases or tasks";
    c.object = K_WORD;
    c.objectRequired = true;
    c.objectHelp = "textures, models, mixes, players, commands, variables, aliases or tasks";
    c.examples = {"list textures", "list models", "list mixes", "list variables"};
    c.run = runList;
    add(c);
  }
  {
    CmdDef c;
    c.names = "help|commands|how";
    c.group = "Info";
    c.help = "how commands work, or how one command works";
    c.object = K_WORD;
    c.objectHelp = "command";
    c.examples = {"help", "help fill", "help areas"};
    c.more = "help <command> explains a command; help <topic> names the lesson about it.";
    c.run = runHelp;
    add(c);
  }
  {
    CmdDef c;
    c.names = "tutorial|tutorials|lesson|lessons|learn";
    c.group = "Info";
    c.help = "opens the tutorials (the pause menu's Tutorials tab), at a lesson";
    c.object = K_TEXT;
    c.objectHelp = "lesson or command";
    c.examples = {"tutorial", "tutorial places and areas", "tutorial command blocks", "tutorial fill"};
    c.more = "The lessons have pictures of what commands make, and every example has a Try button that puts it in the chat.";
    c.run = runTutorial;
    add(c);
  }
  {
    CmdDef c;
    c.names = "calc|calculate|math|compute";
    c.group = "Info";
    c.help = "works out a number ($result keeps it)";
    c.object = K_NUM;
    c.objectRequired = true;
    c.objectHelp = "number";
    c.examples = {"calc 2 + 3 * 4", "calc sqrt(2) * 10", "calc distance from me to spawn", "calc there.y - here.y"};
    c.run = runCalc;
    add(c);
  }
  {
    CmdDef c;
    c.names = "seed";
    c.group = "Info";
    c.help = "the world's seed";
    c.examples = {"seed"};
    c.run = runSeed;
    add(c);
  }
  // ---------------------------------------------------------------- Player & world
  {
    CmdDef c;
    c.names = "tp|teleport|go|goto|go to|warp";
    c.group = "Player & world";
    c.help = "moves you (or players) to a place, on top of what is there";
    c.object = K_PLAYERS;
    c.objectHelp = "who";
    c.phrases = {P("to|onto", K_POS, false, true, "place")};
    c.examples = {"tp there", "tp to 0 40 0", "tp @bob to me", "tp everyone to spawn", "go to there + 10 up"};
    c.run = runTp;
    add(c);
  }
  {
    CmdDef c;
    c.names = "give|get";
    c.group = "Player & world";
    c.effect = O_CREATES;
    c.help = "puts a block in a hotbar slot (the selected one, or slot 1 to 9)";
    c.object = K_BLOCK;
    c.objectRequired = true;
    c.objectHelp = "block";
    c.phrases = {P("to|for", K_PLAYERS, false, true, "who"), P("slot|in slot|into slot", K_NUM, false, false, "1 to 9")};
    c.examples = {"give ice to me", "give oak stairs slot 3", "give stone and moss veins 30% slab to @bob"};
    c.run = runGive;
    add(c);
  }
  {
    CmdDef c;
    c.names = "fly|flying";
    c.group = "Player & world";
    c.help = "turns flying on or off";
    c.object = K_BOOL;
    c.objectHelp = "on or off";
    c.phrases = {P("for", K_PLAYERS, false, true, "who")};
    c.examples = {"fly", "fly on", "fly off for everyone"};
    c.run = runFly;
    add(c);
  }
  {
    CmdDef c;
    c.names = "look|face|look at|look toward|look towards|turn to";
    c.group = "Player & world";
    c.help = "turns you to look a way or at a place";
    c.object = K_POS;
    c.objectHelp = "direction or place";
    c.phrases = {P("at|toward|towards", K_POS, false, false, "place")};
    c.examples = {"look north", "look at spawn", "look at @bob", "look up"};
    c.run = runLook;
    add(c);
  }
  {
    CmdDef c;
    c.names = "time|clock|set time";
    c.group = "Player & world";
    c.help = "tells or sets the time of day (or stops and starts it)";
    c.object = K_TEXT;
    c.objectHelp = "noon, 6:30, 18, add 2 hours, stop, start";
    c.examples = {"time", "time noon", "set time to 6:30", "time add 2 hours", "time stop"};
    c.run = runTime;
    add(c);
  }
  {
    CmdDef c;
    c.names = "say|broadcast|shout|announce";
    c.group = "Player & world";
    c.help = "says something to everyone ($variables in it are filled in)";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "text";
    c.examples = {"say hello", "say \"the score is $score\""};
    c.run = runSay;
    add(c);
  }
  {
    CmdDef c;
    c.names = "print|echo|log";
    c.group = "Player & world";
    c.help = "shows a line to whoever ran it";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "text";
    c.examples = {"print $x", "echo done"};
    c.run = runPrint;
    add(c);
  }
  {
    CmdDef c;
    c.names = "tell|msg|whisper|message";
    c.group = "Player & world";
    c.help = "says something to some players only";
    c.object = K_PLAYERS;
    c.objectRequired = true;
    c.objectHelp = "who";
    c.phrases = {P("", K_TEXT, true, true, "text")};
    c.examples = {"tell @bob meet me at spawn", "tell everyone the build is done"};
    c.run = runTell;
    add(c);
  }
  {
    CmdDef c;
    c.names = "toast|title|notify|popup";
    c.group = "Player & world";
    c.help = "shows a message on your screen for a moment";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "text";
    c.examples = {"toast Ready!"};
    c.run = runToast;
    add(c);
  }
  {
    CmdDef c;
    c.names = "undo";
    c.group = "Player & world";
    c.help = "takes back what your last command (or the last few) changed";
    c.object = K_NUM;
    c.objectHelp = "how many";
    c.examples = {"undo", "undo 3"};
    c.run = runUndo1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "redo";
    c.group = "Player & world";
    c.help = "does again what undo took back";
    c.object = K_NUM;
    c.objectHelp = "how many";
    c.examples = {"redo"};
    c.run = runRedo;
    add(c);
  }
  {
    CmdDef c;
    c.names = "history";
    c.group = "Player & world";
    c.help = "what undo can take back";
    c.examples = {"history"};
    c.run = runHistory;
    add(c);
  }
  {
    CmdDef c;
    c.names = "cancel|abort";
    c.group = "Player & world";
    c.help = "stops your commands that are still running (a big fill, a wait, a repeating task)";
    c.examples = {"cancel"};
    c.run = runCancel;
    add(c);
  }
  {
    CmdDef c;
    c.names = "save";
    c.group = "Player & world";
    c.help = "saves the world now";
    c.examples = {"save"};
    c.run = runSave;
    add(c);
  }
  // ---------------------------------------------------------------- Scripting
  {
    CmdDef c;
    c.names = "let|set var|var|variable";
    c.group = "Scripting";
    c.help = "keeps a value in a $variable: a number, place, area, block, kind of block, players or text";
    c.object = K_VAR;
    c.objectRequired = true;
    c.objectHelp = "$name";
    c.phrases = {P("to|be|as|equal to|equals|is", K_ANY, true, false, "value")};
    c.examples = {"let $x = 5", "set $x to $x + 1", "$h += 2", "let $spot = there", "let $wall = from ~ ~ ~ to ~10 ~5 ~",
                  "let $glass = green glass pane"};
    c.run = runLet;
    add(c);
  }
  {
    CmdDef c;
    c.names = "global";
    c.group = "Scripting";
    c.help = "a $variable every player and command block shares";
    c.object = K_VAR;
    c.objectRequired = true;
    c.objectHelp = "$name";
    c.phrases = {P("to|be|as|equal to|equals|is", K_ANY, true, false, "value")};
    c.examples = {"global $score = 0"};
    c.run = runGlobal;
    add(c);
  }
  {
    CmdDef c;
    c.names = "if|when";
    c.group = "Scripting";
    c.help = "runs commands only when something is true";
    c.object = K_COND;
    c.objectRequired = true;
    c.objectHelp = "condition";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }"), P("else|otherwise", K_GROUP, false, false, "{ commands }")};
    c.examples = {"if there is ice under me then say cold", "if $x > 3 { say big } else { say small }",
                  "if time is night then time noon", "if @bob is flying then tell @bob land please"};
    c.run = runIf1;
    add(c);
  }
  {
    CmdDef c;
    c.names = "unless";
    c.group = "Scripting";
    c.help = "runs commands only when something is not true";
    c.object = K_COND;
    c.objectRequired = true;
    c.objectHelp = "condition";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }"), P("else|otherwise", K_GROUP, false, false, "{ commands }")};
    c.examples = {"unless there is air under me then say standing"};
    c.run = runUnless;
    add(c);
  }
  {
    CmdDef c;
    c.names = "repeat|loop";
    c.group = "Scripting";
    c.help = "runs commands a number of times, while something is true, or forever";
    c.object = K_NUM;
    c.objectHelp = "how many times";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }"), P("while", K_COND, false, false, "condition"),
                 P("until", K_COND, false, false, "condition")};
    c.flags = {"times|time|x", "forever"};
    c.examples = {"repeat 5 times { place stone at there + $i up; $i += 1 }", "repeat while $x < 10 { $x += 1 }",
                  "repeat 10 times then place glass above there"};
    c.run = runRepeat;
    add(c);
  }
  {
    CmdDef c;
    c.names = "do|begin";
    c.group = "Scripting";
    c.help = "runs a group of commands (a { ... } alone does the same)";
    c.object = K_GROUP;
    c.objectRequired = true;
    c.objectHelp = "{ commands }";
    c.examples = {"do { say one; say two }"};
    c.run = runDo;
    add(c);
  }
  {
    CmdDef c;
    c.names = "run|execute|exec";
    c.group = "Scripting";
    c.help = "runs commands from a { group } or a text (with $variables filled in)";
    c.object = K_GROUP | K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "{ commands } or text";
    c.examples = {"run { say hi; fly on }", "run \"place $block at there\""};
    c.run = runRun;
    add(c);
  }
  {
    CmdDef c;
    c.names = "wait|sleep|pause";
    c.group = "Scripting";
    c.help = "waits before the next command";
    c.object = K_DURATION;
    c.objectRequired = true;
    c.objectHelp = "time";
    c.examples = {"wait 2 s", "say 3; wait 1s; say 2; wait 1s; say 1"};
    c.run = runWait;
    add(c);
  }
  {
    CmdDef c;
    c.names = "after|later";
    c.group = "Scripting";
    c.help = "runs commands later, while the next ones go on now";
    c.object = K_DURATION;
    c.objectRequired = true;
    c.objectHelp = "time";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }")};
    c.examples = {"after 5 s { say boom }", "after 1 min then time night"};
    c.run = runAfter;
    add(c);
  }
  {
    CmdDef c;
    c.names = "every";
    c.group = "Scripting";
    c.help = "runs commands again and again in the background (tasks lists them, stop task N stops one)";
    c.object = K_DURATION;
    c.objectRequired = true;
    c.objectHelp = "time";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }"), P("for", K_DURATION, false, false, "time"),
                 P("until", K_COND, false, false, "condition"), P("while", K_COND, false, false, "condition")};
    c.examples = {"every 1 s { place glass at there }", "every 2 s for 1 min { time add 1 hour }",
                  "every 0.5 s until there is no tnt within 10 { say tick }"};
    c.run = runEvery;
    add(c);
  }
  {
    CmdDef c;
    c.names = "tasks";
    c.group = "Scripting";
    c.help = "lists commands running in the background";
    c.examples = {"tasks"};
    c.run = runTasks;
    add(c);
  }
  {
    CmdDef c;
    c.names = "stop|end|exit|return|halt";
    c.group = "Scripting";
    c.help = "stops here (the rest of these commands do not run), or stops background tasks";
    c.object = K_TEXT;
    c.objectHelp = "task 3, all tasks";
    c.examples = {"if $x > 9 then stop", "stop task 3", "stop all tasks"};
    c.run = runStop;
    add(c);
  }
}

}  // namespace cmd
