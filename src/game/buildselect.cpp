// The build tools' Select mode (see buildtool.h): the selection (the commands' own), what is done with it, and the
// floating copy (Paste, Duplicate, Move, Stack, Smear) with its stamp.
#include <SDL3/SDL.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include "build/select.h"
#include "cmd/host.h"
#include "core/util.h"
#include "game/buildtool.h"
#include "game/game.h"
#include "mods/mods.h"
#include "world/chunk.h"

using placing::replaceable;
using build::D3;
using build::Move;
using Cells = std::vector<std::pair<ivec3, uint32_t>>;
using SelAct = BuildTool::SelAct;

namespace {
constexpr size_t kSelCap = 262144;       // cells a copy holds, and blocks a stamp or an edit changes, by hand
constexpr size_t kJoinedCap = 65536;     // blocks a joined selection takes at most
constexpr int kJoinedReach = 128;        // ...within this many cells of the one aimed at
constexpr size_t kFloatShow = 4096;      // blocks of a floating copy its ghost shows (a sample of a bigger one)
constexpr size_t kMovesMax = 65536;      // copies of a floating copy, the repeats' included
constexpr double kDoubleTap = 0.4;       // (phone) a second tap on the same block this soon: the joined blocks
constexpr int64_t kAirWork = 8'000'000;  // cells looked at for what a stamp's air clears
constexpr size_t kCarveCuts = 16384;     // shapes one Carve stamp cuts with
constexpr double kClick = 0.35;          // (PC) a press on a side let go this soon without moving: a click

ivec3 bottomMiddle(ivec3 lo, ivec3 hi) { return ivec3(floordiv(lo.x + hi.x, 2), lo.y, floordiv(lo.z + hi.z, 2)); }
ivec3 floorv(D3 p) { return ivec3((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z)); }
int64_t volume(ivec3 lo, ivec3 hi) { return (int64_t)(hi.x - lo.x + 1) * (hi.y - lo.y + 1) * (hi.z - lo.z + 1); }
uint64_t bitsOf(double v) {
  uint64_t b;
  std::memcpy(&b, &v, sizeof b);
  return b;
}
bool cellLess(ivec3 a, ivec3 b) {
  if (a.y != b.y) return a.y < b.y;
  if (a.z != b.z) return a.z < b.z;
  return a.x < b.x;
}
std::string blockName(const Registry& reg, uint32_t s) {
  const BlockState& st = reg.state(s);
  std::string n = st.n ? reg.tex(st.l[0].texA).name : std::string("block");
  std::replace(n.begin(), n.end(), '_', ' ');
  return n;
}
std::string count(int64_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
std::string sizeText(ivec3 s) {
  return std::to_string(s.x) + " \xC3\x97 " + std::to_string(s.y) + " \xC3\x97 " + std::to_string(s.z);
}
// every chunk of the box loaded (a box of more than 4096 chunks: no)
bool loadedBox(const World& w, ivec3 lo, ivec3 hi) {
  const ivec3 a(lo.x >> CS_BITS, lo.y >> CS_BITS, lo.z >> CS_BITS), b(hi.x >> CS_BITS, hi.y >> CS_BITS, hi.z >> CS_BITS);
  if (volume(a, b) > 4096) return false;
  for (int y = a.y; y <= b.y; y++)
    for (int z = a.z; z <= b.z; z++)
      for (int x = a.x; x <= b.x; x++)
        if (!w.chunkReady(ivec3(x, y, z))) return false;
  return true;
}
// the cells the box lo..hi (cells) covers under a move, grown into lo2..hi2 (grow: else they are set)
void boxUnder(const Move& m, ivec3 lo, ivec3 hi, ivec3& lo2, ivec3& hi2, bool grow) {
  D3 mn(1e300, 1e300, 1e300), mx(-1e300, -1e300, -1e300);
  for (int k = 0; k < 8; k++) {
    const D3 p(k & 1 ? hi.x + 1 : lo.x, k & 2 ? hi.y + 1 : lo.y, k & 4 ? hi.z + 1 : lo.z);
    const D3 q = m.apply(p);
    for (int a = 0; a < 3; a++) mn[a] = std::min(mn[a], q[a]), mx[a] = std::max(mx[a], q[a]);
  }
  ivec3 a((int)std::floor(mn.x + 1e-6), (int)std::floor(mn.y + 1e-6), (int)std::floor(mn.z + 1e-6));
  ivec3 b((int)std::ceil(mx.x - 1e-6) - 1, (int)std::ceil(mx.y - 1e-6) - 1, (int)std::ceil(mx.z - 1e-6) - 1);
  for (int i = 0; i < 3; i++) b[i] = std::max(a[i], b[i]);
  if (!grow) {
    lo2 = a;
    hi2 = b;
    return;
  }
  build::growBox(lo2, hi2, a);
  build::growBox(lo2, hi2, b);
}
// a copy's blocks the ghost shows: those with an open side first (what is seen), then the rest, every so many of
// them when there are more than kFloatShow
void sampleOf(const cmd::Clipboard& c, Cells& out) {
  out.clear();
  Cells open, shut;
  const ivec3 D = c.hi - c.lo + ivec3(1, 1, 1);
  const int64_t vol = volume(c.lo, c.hi);
  if (vol > 0 && vol <= 16'000'000) {
    std::vector<uint8_t> solid((size_t)vol, 0);
    auto at = [&](ivec3 p) { return ((int64_t)(p.y - c.lo.y) * D.z + (p.z - c.lo.z)) * D.x + (p.x - c.lo.x); };
    auto in = [&](ivec3 p) { return p.x >= c.lo.x && p.y >= c.lo.y && p.z >= c.lo.z && p.x <= c.hi.x && p.y <= c.hi.y && p.z <= c.hi.z; };
    for (auto& e : c.cells)
      if (e.second && in(e.first)) solid[(size_t)at(e.first)] = 1;
    for (auto& e : c.cells) {
      if (!e.second) continue;
      bool seen = !in(e.first);
      for (int f = 0; f < 6 && !seen; f++) {
        const ivec3 q = e.first + DIRS[f];
        seen = !in(q) || !solid[(size_t)at(q)];
      }
      (seen ? open : shut).push_back(e);
    }
  } else {
    for (auto& e : c.cells)
      if (e.second) open.push_back(e);
  }
  auto take = [&](const Cells& from, size_t room) {
    if (from.size() <= room) {
      out.insert(out.end(), from.begin(), from.end());
      return;
    }
    for (size_t i = 0; i < room; i++) out.push_back(from[i * from.size() / room]);
  };
  take(open, kFloatShow);
  if (out.size() < kFloatShow) take(shut, kFloatShow - out.size());
}

const Color kWhite(255, 255, 255), kDim(255, 255, 255, 120), kBack(0, 0, 0, 140);
// a button in the tools' look (see buildtool.cpp); off: shown faintly, and does nothing
bool button(UI& ui, WidgetId id, Rect r, const std::string& text, bool on = false, float scale = 0.5f, bool off = false) {
  ui.hit(id, r);
  Pointer* p = ui.owned(id);
  auto& d = ui.d;
  d.rect(r, on ? Color(255, 255, 255, 64) : kBack);
  d.rectOutline(r, std::max(1.0f, ui.s * (on ? 1.0f : 0.6f)), Color(255, 255, 255, off ? 50 : on || p ? 235 : 110));
  if (!text.empty()) {  // (in smaller type when it would not fit; "Name: value" on two lines when that is bigger)
    const Color c = off ? Color(255, 255, 255, 90) : kWhite;
    const float room = r.w - ui.u(3), px0 = ui.textPx(scale);
    float px = px0;
    while (px > 1 && ui.d.textWidth(text, px) > room) px -= 1;
    const size_t colon = text.find(": ");
    if (px < px0 && colon != std::string::npos) {
      const std::string a = text.substr(0, colon), b = text.substr(colon + 2);
      float p2 = std::min(px0, std::floor((r.h - ui.u(2)) / 17));  // (a line is 8 px of the font, and one between)
      while (p2 > 1 && std::max(ui.d.textWidth(a, p2), ui.d.textWidth(b, p2)) > room) p2 -= 1;
      if (p2 > px) {
        const float mid = r.y + r.h * 0.5f;
        ui.d.textCentered({r.x, mid - 8.5f * p2, r.w, 8 * p2}, a, p2, c);
        ui.d.textCentered({r.x, mid + 0.5f * p2, r.w, 8 * p2}, b, p2, c);
        return !off && p && p->released && r.contains(p->x, p->y);
      }
    }
    ui.d.textCentered(r, text, px, c);
  }
  return !off && p && p->released && r.contains(p->x, p->y);
}
void tag(UI& ui, float x, float y, const std::string& t, float scale = 0.6f) {
  float px = ui.textPx(scale), tw = ui.d.textWidth(t, px);
  Rect r{x - tw * 0.5f - ui.u(3), y, tw + ui.u(6), 8 * px + ui.u(4)};
  ui.d.rect(r, Color(0, 0, 0, 140));
  ui.d.text(std::round(r.x + ui.u(3)), std::round(r.y + ui.u(2)), t, px, kWhite);
}
void tick(UI& ui, Rect r) {
  float k = r.h * 0.22f, t = std::max(1.5f, ui.s * 1.1f);
  ui.d.line(vec2(r.cx() - k, r.cy()), vec2(r.cx() - k * 0.3f, r.cy() + k * 0.7f), t, kWhite);
  ui.d.line(vec2(r.cx() - k * 0.3f, r.cy() + k * 0.7f), vec2(r.cx() + k * 1.1f, r.cy() - k * 0.8f), t, kWhite);
}
void cross(UI& ui, Rect r) {
  float k = r.h * 0.22f, t = std::max(1.5f, ui.s * 1.1f);
  ui.d.line(vec2(r.cx() - k, r.cy() - k), vec2(r.cx() + k, r.cy() + k), t, kWhite);
  ui.d.line(vec2(r.cx() - k, r.cy() + k), vec2(r.cx() + k, r.cy() - k), t, kWhite);
}
// a cut's identity (a big block's pieces each give the whole block's cut: one is enough)
uint64_t cutKey(const build::Cut& c) {
  uint64_t h = 1469598103934665603ull;
  auto add = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  auto addd = [&](double v) { add((uint64_t)(int64_t)std::llround(v * 1e6)); };
  add((uint64_t)c.kind + 1);
  for (char ch : c.model) add((uint8_t)ch);
  for (int i = 0; i < 3; i++) addd(c.t[i]);
  for (auto& row : c.m)
    for (double v : row) addd(v);
  return h;
}
}  // namespace

// ------------------------------------------------------------------ names
const char* BuildTool::selActName(SelAct a) {
  static const char* n[kSelActs] = {"Copy", "Cut",  "Paste",   "Duplicate", "Move",   "Stack",  "Smear",
                                    "Erase", "Fill", "Replace", "Mirror",    "Extrude", "Clear"};
  return n[std::clamp((int)a, 0, kSelActs - 1)];
}
const char* BuildTool::stampHowName(StampHow h) {
  switch (h) {
    case StampHow::Exact: return "Exact";
    case StampHow::Stepped: return "Stepped";
    case StampHow::Loose: return "Loose";
    case StampHow::Carve: return "Carve";
  }
  return "Exact";
}
const char* BuildTool::overwriteName(Overwrite o) {
  switch (o) {
    case Overwrite::All: return "All";
    case Overwrite::Solid: return "Solid";
    case Overwrite::Air: return "Air";
  }
  return "All";
}

// ------------------------------------------------------------------ the selection
bool BuildTool::selectMode() const { return g_.mode == ToolMode::Select && g_.ready && g_.world && g_.cmds; }

bool BuildTool::selection(ivec3& lo, ivec3& hi) const {
  if (!g_.cmds) return false;
  const cmd::Session& s = g_.cmds->session(0);
  if (!s.hasSel()) return false;
  lo = ivec3(std::min(s.a.x, s.b.x), std::min(s.a.y, s.b.y), std::min(s.a.z, s.b.z));
  hi = ivec3(std::max(s.a.x, s.b.x), std::max(s.a.y, s.b.y), std::max(s.a.z, s.b.z));
  return true;
}

void BuildTool::select(ivec3 a, ivec3 b) {
  if (!g_.cmds) return;
  cmd::Session& s = g_.cmds->session(0);
  s.a = a;
  s.b = b;
  s.hasA = s.hasB = true;
  s.hasTurn = false;
  mask_.clear();
}

void BuildTool::selectNone() {
  if (g_.cmds) {
    cmd::Session& s = g_.cmds->session(0);
    s.hasA = s.hasB = false;
    s.hasTurn = false;
  }
  mask_.clear();
  selLive_ = false;
  tapStage_ = 0;
  if (drag_ >= 0 && drag_ < 6) drag_ = -1;
}

bool BuildTool::selCorner(vec3 o, vec3 dir, bool second) {
  if (!g_.world || !g_.cmds) return false;
  RayHit h = g_.world->raycast(o, normalize(dir), g_.reach());
  if (!h.hit) {
    report("Aim at a block", false);
    return false;
  }
  cmd::Session& s = g_.cmds->session(0);
  if (second && s.hasA) {
    s.b = h.cell;
    s.hasB = true;
    s.hasTurn = false;
    mask_.clear();
  } else {
    select(h.cell, h.cell);
  }
  selLive_ = false;
  return true;
}

bool BuildTool::selectConnected(vec3 o, vec3 dir) {
  if (!g_.world || !g_.cmds) return false;
  const World& w = *g_.world;
  const Registry& reg = g_.reg;
  RayHit h = w.raycast(o, normalize(dir), g_.reach());
  const uint32_t s0 = h.hit ? w.get(h.cell) : 0;
  if (!s0 || replaceable(reg, s0) || !reg.state(s0).n) {
    report("Aim at a block", false);
    return false;
  }
  const auto tex = reg.state(s0).l[0].texA;
  const ivec3 start = h.cell;
  auto same = [&](ivec3 c) {
    if (std::abs(c.x - start.x) > kJoinedReach || std::abs(c.y - start.y) > kJoinedReach || std::abs(c.z - start.z) > kJoinedReach)
      return false;
    if (!w.chunkReady(ivec3(c.x >> CS_BITS, c.y >> CS_BITS, c.z >> CS_BITS))) return false;
    const uint32_t s = w.get(c);
    if (!s || replaceable(reg, s)) return false;
    const BlockState& st = reg.state(s);
    return st.n && st.l[0].texA == tex;
  };
  std::vector<ivec3> cells;
  const bool all = build::connectedCells(same, start, kJoinedCap, cells);
  ivec3 lo = start, hi = start;
  for (ivec3 c : cells) build::growBox(lo, hi, c);
  select(lo, hi);
  std::sort(cells.begin(), cells.end(), cellLess);
  const size_t n = cells.size();
  if ((int64_t)n < volume(lo, hi)) {  // (one that fills its box is the box)
    mask_ = std::move(cells);
    maskLo_ = lo;
    maskHi_ = hi;
  }
  tapStage_ = 0;
  report("Selected " + count((int64_t)n, "joined block", "joined blocks") + " of " + blockName(reg, s0) +
         (all ? "" : " (the nearest " + std::to_string(kJoinedCap) + ")"));
  return true;
}

void BuildTool::selCells(std::vector<ivec3>& out) const {
  out.clear();
  ivec3 lo, hi;
  if (!selection(lo, hi)) return;
  if (!mask_.empty() && lo == maskLo_ && hi == maskHi_) {
    out = mask_;
    return;
  }
  if (volume(lo, hi) > (int64_t)kSelCap) return;
  out.reserve((size_t)volume(lo, hi));
  for (int y = lo.y; y <= hi.y; y++)
    for (int z = lo.z; z <= hi.z; z++)
      for (int x = lo.x; x <= hi.x; x++) out.push_back(ivec3(x, y, z));
}

ivec3 BuildTool::lookAxis() const {
  const vec3 f = g_.cam.forward();
  const float ax = std::fabs(f.x), ay = std::fabs(f.y), az = std::fabs(f.z);
  if (ay >= ax && ay >= az) return ivec3(0, f.y > 0 ? 1 : -1, 0);
  if (ax >= az) return ivec3(f.x > 0 ? 1 : -1, 0, 0);
  return ivec3(0, 0, f.z > 0 ? 1 : -1);
}

// ------------------------------------------------------------------ actions
bool BuildTool::copySel(bool cut, bool quiet) {
  Game& g = g_;
  ivec3 lo, hi;
  if (!selection(lo, hi)) {
    report("Select something first");
    return false;
  }
  const bool masked = !mask_.empty() && lo == maskLo_ && hi == maskHi_;
  if (!masked && volume(lo, hi) > (int64_t)kSelCap) {
    report("Too big to copy by hand (" + std::to_string(kSelCap) + " blocks at most): the copy command takes more");
    return false;
  }
  if (!loadedBox(*g.world, lo, hi)) {
    report("Go nearer: part of it is not loaded");
    return false;
  }
  std::vector<ivec3> cells;
  selCells(cells);
  const ivec3 anchor = bottomMiddle(lo, hi);
  auto clip = std::make_shared<cmd::Clipboard>();
  clip->cells.reserve(cells.size());
  Cells sets;
  for (ivec3 c : cells) {
    const uint32_t s = g.world->get(c);
    clip->cells.push_back({c - anchor, s});
    if (!s) continue;
    clip->blocks++;
    if (const cmd::CmdBlock* k = g.cmds->blocks.get(c)) clip->cmds.push_back({c - anchor, std::make_shared<cmd::CmdBlock>(*k)});
    if (cut && (!g_mods || g_mods->lua.breakBlock(c, s))) sets.push_back({c, 0});
  }
  clip->lo = lo - anchor;
  clip->hi = hi - anchor;
  clip->what = sizeText(hi - lo + ivec3(1, 1, 1));
  clip->hasFrom = true;
  clip->from = anchor;
  g.cmds->session(0).clip = clip;
  size_t n = 0;
  if (cut && !allowed(sets, 1)) return false;
  if (cut) {
    Game::HandScope hand(g);
    n = g.buildEdit(sets, "cut");
  }
  lastCount = cut ? n : (size_t)clip->blocks;
  if (!quiet) report((cut ? "Cut " : "Copied ") + count(clip->blocks, "block", "blocks"));
  return true;
}

void BuildTool::floatTurn(double R[3][3], double& size) const {
  const PlacePad& pad = g_.pad;
  double P[3][3], Y[3][3], T[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      P[i][j] = pad.R[i][j] * (j == 0 && pad.mirror ? -1.0 : 1.0);  // (the pad: R after mirroring the model's x)
      Y[i][j] = fl_.you[i][j];
    }
  // the pad's turn is in your frame (as it was when the copy started floating): Y P Y^T in the world's
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      T[i][j] = 0;
      for (int k = 0; k < 3; k++) T[i][j] += P[i][k] * Y[j][k];
    }
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      R[i][j] = 0;
      for (int k = 0; k < 3; k++) R[i][j] += Y[i][k] * T[k][j];
    }
  size = std::max(1, pad.size) / 16.0;
}

void BuildTool::floatBox(ivec3& lo, ivec3& hi) const {
  lo = hi = ivec3(0, 0, 0);
  if (!fl_.clip) return;
  double R[3][3], size;
  floatTurn(R, size);
  boxUnder(build::anchorMove(ivec3(0, 0, 0), R, size), fl_.clip->lo, fl_.clip->hi, lo, hi, false);
}

ivec3 BuildTool::floatAnchor(const RayHit& h) const {
  ivec3 lo, hi;
  floatBox(lo, hi);
  const ivec3 n = DIRS[std::clamp(h.face, 0, 5)];
  ivec3 at = h.cell;
  for (int a = 0; a < 3; a++) {  // (against the face hit: its side nearest touches it)
    if (n[a] > 0) at[a] = h.cell[a] + 1 - lo[a];
    else if (n[a] < 0) at[a] = h.cell[a] - 1 - hi[a];
  }
  return at;
}

std::vector<Move> BuildTool::floatMovesNow() const {
  if (!fl_.on || !fl_.clip) return {};
  double R[3][3], size;
  floatTurn(R, size);
  Move to = build::anchorMove(fl_.at, R, size);
  const PlacePad& pad = g_.pad;  // (its nudge: 1/16 voxel right, up, toward you)
  for (int k = 0; k < 3; k++) to.shift[k] += (fl_.you[k][0] * pad.off[0] + fl_.you[k][1] * pad.off[1] + fl_.you[k][2] * pad.off[2]) / 16.0;
  const double I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const Move from = build::anchorMove(fl_.clip->hasFrom ? fl_.clip->from : fl_.at, I, 1);
  std::vector<Move> mv = build::floatMoves(from, to, fl_.copies, fl_.smear);
  if (repeating()) {
    if (mv.size() * repeatCount() > kMovesMax) return {};
    mv = build::expand(repeats, std::move(mv));
  }
  return mv.size() > kMovesMax ? std::vector<Move>{} : mv;
}

bool BuildTool::startFloat(bool atSelection, ivec3 shiftBy, int copies, bool smear, bool moving) {
  Game& g = g_;
  if (!g.world || !g.cmds) return false;
  auto clip = g.cmds->session(0).clip;
  if (!clip || clip->blocks <= 0) {
    report("Copy something first");
    return false;
  }
  std::vector<ivec3> from;
  if (moving) {
    std::vector<ivec3> cells;
    selCells(cells);
    for (ivec3 c : cells)
      if (g.world->get(c)) from.push_back(c);
  }
  if (fl_.on) dropFloat();  // (the pad given back first)
  fl_ = Floating();
  fl_.on = true;
  fl_.clip = clip;
  fl_.copies = copies;
  fl_.smear = smear;
  fl_.moving = moving;
  fl_.fromCells = std::move(from);
  // the pad starts straight (it turns, mirrors and sizes the copy now); what it was comes back when it is done
  fl_.padWas = g.pad;
  g.pad.resetTurn();
  g.pad.size = 16;
  g.pad.off[0] = g.pad.off[1] = g.pad.off[2] = 0;
  const vec3 f = g.cam.forward();
  const ivec3 right = PlacePad::rightAxis(f), ahead = PlacePad::forwardAxis(f);
  for (int i = 0; i < 3; i++) {
    fl_.you[i][0] = right[i];
    fl_.you[i][1] = i == 1 ? 1 : 0;
    fl_.you[i][2] = -ahead[i];
  }
  if (atSelection) {
    fl_.at = (clip->hasFrom ? clip->from : ivec3(0, 0, 0)) + shiftBy;
    fl_.pinned = true;
  } else {
    RayHit h = g.world->raycast(g.player.eye(), f, g_.reach());
    if (h.hit) fl_.at = floatAnchor(h);
    else fl_.at = floorv(D3(g.player.eye() + f * 6.0f));
    fl_.pinned = !g.pcControls;  // (PC: it follows the crosshair until a click pins it)
  }
  floatKey_ = 0;
  sampleOf_ = nullptr;
  std::string what = moving ? "Move" : smear ? "Smear" : copies < 0 ? "Stack" : atSelection ? "Duplicate" : "Paste";
  report(what + ": " + count(clip->blocks, "block", "blocks") + (g.pcControls ? " (right click or Enter stamps)" : ""), false);
  return true;
}

void BuildTool::dropFloat() {
  if (fl_.on) {  // (the pad as it was before; its static switch and step as they are now)
    PlacePad& pad = g_.pad;
    std::memcpy(pad.R, fl_.padWas.R, sizeof pad.R);
    pad.mirror = fl_.padWas.mirror;
    pad.size = fl_.padWas.size;
    for (int i = 0; i < 3; i++) pad.off[i] = fl_.padWas.off[i];
  }
  fl_ = Floating();
  ghost_.clear();
  ghostCut_ = false;
  ghostOk_ = false;
  ghostBlocks_ = 0;
  floatKey_ = 0;
  floatRectOk_ = false;
  dragPtr_ = -1;
  pinching_ = false;
  fingers_.clear();
  if (drag_ >= 6) drag_ = -1;
}

bool BuildTool::floatAt(ivec3 at) {
  if (!fl_.on) return false;
  fl_.at = at;
  fl_.pinned = true;
  return true;
}

void BuildTool::setFloatCopies(int n) {
  n = std::clamp(n, -64, 64);
  if (n == 0 || n == -1) n = 1;
  fl_.copies = n;
}

bool BuildTool::slideFloat(ivec3 way, int steps) {
  if (!fl_.on) return false;
  fl_.at = fl_.at + way * steps;
  fl_.pinned = true;
  return true;
}

bool BuildTool::stampFloat() {
  Game& g = g_;
  if (!fl_.on || !fl_.clip || !g.world) return false;
  const cmd::Clipboard& clip = *fl_.clip;
  const std::vector<Move> mv = floatMovesNow();
  if (mv.empty()) {
    report("Too many copies (" + std::to_string(kMovesMax) + " at most)");
    return false;
  }
  if (clip.blocks * (int64_t)mv.size() > (int64_t)kSelCap) {
    report("That would place more than " + std::to_string(kSelCap) + " blocks: fewer copies, or the paste command");
    return false;
  }
  Cells src;
  src.reserve((size_t)clip.blocks);
  for (auto& e : clip.cells)
    if (e.second) src.push_back(e);
  ivec3 lo(INT_MAX, INT_MAX, INT_MAX), hi(INT_MIN, INT_MIN, INT_MIN);
  for (const Move& m : mv) boxUnder(m, clip.lo, clip.hi, lo, hi, true);
  if (!loadedBox(*g.world, lo, hi)) {
    report("Go nearer: where it lands is not loaded");
    return false;
  }
  StampHow how = stampHow;
  std::string note;
  if (how == StampHow::Loose && !g.simulate) {  // (a body is the host's to make)
    how = StampHow::Exact;
    note = " (Loose works for the host: placed Exact)";
  }
  // what each cell becomes (a Move's own cells go first: what lands there takes their place)
  std::unordered_map<ivec3, uint32_t, IVec3Hash> put;
  std::vector<ivec3> order;
  auto setCell = [&](ivec3 c, uint32_t s) {
    auto r = put.emplace(c, s);
    if (r.second) order.push_back(c);
    else r.first->second = s;
  };
  if (fl_.moving)
    for (ivec3 c : fl_.fromCells) setCell(c, 0);
  std::string why;
  build::Report rep;
  if (how == StampHow::Carve) {
    std::vector<build::Cut> base, cuts;
    std::unordered_set<uint64_t> seen;
    for (auto& e : src) {
      const BlockState& st = g.reg.state(e.second);
      for (int i = 0; i < st.n; i++) {
        build::Cut c;
        if (build::layerCut(g.reg, st.l[i], e.first, c) && seen.insert(cutKey(c)).second) base.push_back(c);
      }
    }
    if (base.size() * mv.size() > kCarveCuts) {
      report("Too big to carve with (" + std::to_string(kCarveCuts) + " block shapes at most)");
      return false;
    }
    for (const Move& m : mv)
      for (const build::Cut& b : base) cuts.push_back(build::movedCut(b, m));
    if (cuts.empty()) {
      report("Nothing in it to carve with");
      return false;
    }
    Cells cut;
    if (!carveCells(cuts, kSelCap, cut, why)) {
      report(why);
      return false;
    }
    for (auto& e : cut) setCell(e.first, e.second);
  } else {
    Cells cells;
    build::stamp(g.reg, src, mv, how == StampHow::Stepped ? build::How::Stepped : build::How::Exact, cells, &rep);
    std::unordered_set<ivec3, IVec3Hash> filled;
    for (auto& e : cells) {
      const uint32_t now = g.world->get(e.first);
      const bool freed = fl_.moving && put.count(e.first);  // (a Move's own cells are free)
      const bool solidNow = now && !replaceable(g.reg, now) && !freed;
      if (overwrite == Overwrite::Solid && !solidNow) continue;
      if ((overwrite == Overwrite::Air || how == StampHow::Loose) && solidNow) continue;
      setCell(e.first, e.second);
      filled.insert(e.first);
    }
    // Overwrite All: its air clears what is there (each cell whose middle, taken back by a copy's move, lands on air
    // it copied)
    const int64_t air = (int64_t)clip.cells.size() - clip.blocks;
    const int64_t vol = volume(clip.lo, clip.hi);
    if (overwrite == Overwrite::All && how != StampHow::Loose && air > 0 && vol <= 16'000'000) {
      const ivec3 D = clip.hi - clip.lo + ivec3(1, 1, 1);
      auto at = [&](ivec3 p) { return ((int64_t)(p.y - clip.lo.y) * D.z + (p.z - clip.lo.z)) * D.x + (p.x - clip.lo.x); };
      std::vector<uint8_t> isAir((size_t)vol, 0);
      for (auto& e : clip.cells)
        if (!e.second) isAir[(size_t)at(e.first)] = 1;
      int64_t work = 0;
      for (const Move& m : mv) {
        ivec3 a, b;
        boxUnder(m, clip.lo, clip.hi, a, b, false);
        work += volume(a, b);
        if (work > kAirWork) {
          note += " (too big to clear its air)";
          break;
        }
        const Move back = m.inverse();
        for (int y = a.y; y <= b.y; y++)
          for (int z = a.z; z <= b.z; z++)
            for (int x = a.x; x <= b.x; x++) {
              const ivec3 p(x, y, z);
              if (filled.count(p)) continue;
              const ivec3 q = floorv(back.apply(D3(p) + D3(0.5, 0.5, 0.5)));
              if (q.x < clip.lo.x || q.y < clip.lo.y || q.z < clip.lo.z || q.x > clip.hi.x || q.y > clip.hi.y || q.z > clip.hi.z) continue;
              if (!isAir[(size_t)at(q)]) continue;
              if (put.count(p) || g.world->get(p)) setCell(p, 0);
            }
      }
    }
  }
  // into the world: as one undo step (Loose: a body the host makes, after what a Move leaves)
  Cells sets, body;
  sets.reserve(order.size());
  const AABB pb = g.player.box();
  std::vector<AABB> boxes;
  size_t inYou = 0;
  for (ivec3 c : order) {
    uint32_t s = put[c];
    const uint32_t now = g.world->get(c);
    if (s == now) continue;
    if (!s) {
      if (now && g_mods && !g_mods->lua.breakBlock(c, now)) continue;
      sets.push_back({c, 0});
      continue;
    }
    if (how != StampHow::Carve) {
      if (g.pad.fixed) s = g.reg.withFixed(s, true);
      boxes.clear();
      cellCollision(g.reg, s, c.f(), boxes);
      bool inside = false;
      for (auto& b : boxes) inside = inside || b.overlaps(pb);
      if (inside) {
        inYou++;
        continue;
      }
      if (how == StampHow::Loose) {
        body.push_back({c, s});
        continue;
      }
      if (g_mods && !g_mods->lua.place(c, s)) continue;
    }
    sets.push_back({c, s});
  }
  if (sets.size() + body.size() > kSelCap) {
    report("That would change more than " + std::to_string(kSelCap) + " blocks");
    return false;
  }
  if (g.buildSurvival) {
    Cells all = sets;
    all.insert(all.end(), body.begin(), body.end());
    if (!allowed(all, mv.size())) return false;
  }
  const std::string label = fl_.moving ? "move" : how == StampHow::Carve ? "carve with a copy" : "stamp";
  size_t n = 0;
  {
    Game::HandScope hand(g);
    n = g.buildEdit(sets, label);
    if (n && g.simulate && g.cmds) g.cmds->event(how == StampHow::Carve ? "break" : "place", 0, sets[0].first, sets[0].second, "");
  }
  // command blocks keep their commands: each copy's, in the cell its middle lands in, when a command block is there
  // now (the host's to set: it shares them)
  if (n && g.simulate && g.cmds && !clip.cmds.empty() && how != StampHow::Carve && how != StampHow::Loose)
    for (const Move& m : mv)
      for (auto& k : clip.cmds) {
        if (!k.second) continue;
        const ivec3 to = floorv(m.apply(D3(k.first) + D3(0.5, 0.5, 0.5)));
        if (g.cmds->blocks.isBlock(g.world->get(to))) g.cmds->blocks.set(to, *k.second);
      }
  size_t bodyBlocks = 0;
  if (!body.empty() && g.bodies.throwCells(body, vec3(0, 0, 0), vec3(0, 0, 0))) bodyBlocks = body.size();
  lastCount = n + bodyBlocks;
  std::string s;
  if (how == StampHow::Carve) s = n ? "Carved " + count((int64_t)n, "block", "blocks") : why.empty() ? "Nothing to carve there" : why;
  else if (how == StampHow::Loose) s = bodyBlocks ? "Loose: " + count((int64_t)bodyBlocks, "block", "blocks") + " as one body" : "No room there";
  else s = n ? (fl_.moving ? "Moved: " : "Stamped: ") + count((int64_t)n, "cell", "cells") : "No change there";
  if (mv.size() > 1) s += " (" + count((int64_t)mv.size(), "copy", "copies") + ")";
  if (rep.merged) s += ", " + std::to_string(rep.merged) + " pieces merged";
  if (inYou) s += ", " + std::to_string(inYou) + " left out where you stand";
  report(s + note);
  if (fl_.moving && (n || bodyBlocks)) {  // (a Move ends, and the selection goes with it)
    dropFloat();
    select(lo, hi);
  }
  return n + bodyBlocks > 0;
}

bool BuildTool::editSel(SelAct a) {
  Game& g = g_;
  ivec3 lo, hi;
  if (!selection(lo, hi)) {
    report("Select something first");
    return false;
  }
  const bool masked = !mask_.empty() && lo == maskLo_ && hi == maskHi_;
  if (!masked && volume(lo, hi) > (int64_t)kSelCap) {
    report("Too big by hand (" + std::to_string(kSelCap) + " blocks at most): the fill command takes more");
    return false;
  }
  if (!loadedBox(*g.world, lo, hi)) {
    report("Go nearer: part of it is not loaded");
    return false;
  }
  uint32_t item = a == SelAct::Erase ? 0 : held();
  if (a != SelAct::Erase && !item) {
    report("Hold a block to fill with");
    return false;
  }
  if (item && g.pad.fixed) item = g.reg.withFixed(item, true);
  std::vector<ivec3> cells;
  selCells(cells);
  Cells sets;
  const AABB pb = g.player.box();
  std::vector<AABB> boxes;
  size_t inYou = 0;
  for (ivec3 c : cells) {
    const uint32_t now = g.world->get(c);
    if (a == SelAct::Erase) {
      if (!now || (g_mods && !g_mods->lua.breakBlock(c, now))) continue;
      sets.push_back({c, 0});
      continue;
    }
    if (a == SelAct::Replace && (!now || replaceable(g.reg, now))) continue;
    if (now == item) continue;
    boxes.clear();
    cellCollision(g.reg, item, c.f(), boxes);
    bool inside = false;
    for (auto& b : boxes) inside = inside || b.overlaps(pb);
    if (inside) {
      inYou++;
      continue;
    }
    if (g_mods && !g_mods->lua.place(c, item)) continue;
    sets.push_back({c, item});
  }
  const std::string what = a == SelAct::Erase ? "erase" : (a == SelAct::Fill ? "fill with " : "replace with ") + blockName(g.reg, item);
  if (!allowed(sets, 1)) return false;
  size_t n = 0;
  {
    Game::HandScope hand(g);
    n = g.buildEdit(sets, what);
  }
  lastCount = n;
  std::string s = a == SelAct::Erase ? "Erased " : a == SelAct::Fill ? "Filled " : "Replaced ";
  s += count((int64_t)n, "block", "blocks");
  if (inYou) s += " (" + std::to_string(inYou) + " left out where you stand)";
  report(s);
  return n > 0;
}

bool BuildTool::mirrorSel() {
  Game& g = g_;
  ivec3 lo, hi;
  if (!selection(lo, hi)) {
    report("Select something first");
    return false;
  }
  const bool masked = !mask_.empty() && lo == maskLo_ && hi == maskHi_;
  if (!masked && volume(lo, hi) > (int64_t)kSelCap) {
    report("Too big by hand (" + std::to_string(kSelCap) + " blocks at most): the mirror command takes more");
    return false;
  }
  if (!loadedBox(*g.world, lo, hi)) {
    report("Go nearer: part of it is not loaded");
    return false;
  }
  std::vector<ivec3> cells;
  selCells(cells);
  Cells src;
  std::unordered_map<ivec3, uint32_t, IVec3Hash> put;
  std::vector<ivec3> order;
  for (ivec3 c : cells)
    if (uint32_t s = g.world->get(c)) {
      src.push_back({c, s});
      put[c] = 0;
      order.push_back(c);
    }
  // left and right as you see it, across the selection's middle (on the grid: every block exactly)
  const ivec3 r = PlacePad::rightAxis(g.cam.forward());
  const Move m = Move::mirrorAcross(D3(lo + hi + ivec3(1, 1, 1)) * 0.5, D3(r));
  Cells out;
  build::stamp(g.reg, src, m, build::How::Exact, out);
  std::vector<ivec3> now;
  for (auto& e : out) {
    auto it = put.find(e.first);
    if (it == put.end()) {
      if (!replaceable(g.reg, g.world->get(e.first))) continue;  // (what is beside a joined selection stays)
      order.push_back(e.first);
      put[e.first] = e.second;
    } else {
      it->second = e.second;
    }
    now.push_back(e.first);
  }
  Cells sets;
  for (ivec3 c : order) {
    const uint32_t s = put[c], was = g.world->get(c);
    if (s == was) continue;
    if (!s && was && g_mods && !g_mods->lua.breakBlock(c, was)) continue;
    if (s && g_mods && !g_mods->lua.place(c, s)) continue;
    sets.push_back({c, s});
  }
  if (!allowed(sets, 1)) return false;
  size_t n = 0;
  {
    Game::HandScope hand(g);
    n = g.buildEdit(sets, "mirror");
  }
  if (masked) {
    std::sort(now.begin(), now.end(), cellLess);
    mask_ = now;
    maskLo_ = lo;
    maskHi_ = hi;
  }
  lastCount = n;
  report(n ? "Mirrored (" + count((int64_t)n, "cell", "cells") + ")" : "Mirrored: the same both ways");
  return true;
}

bool BuildTool::extrudeSel() {
  Game& g = g_;
  ivec3 lo, hi;
  if (!selection(lo, hi)) {
    report("Select something first");
    return false;
  }
  const bool masked = !mask_.empty() && lo == maskLo_ && hi == maskHi_;
  // the side that faces you, a layer out toward you
  const ivec3 L = lookAxis(), n(-L.x, -L.y, -L.z);
  const int a = n.x ? 0 : n.y ? 1 : 2;
  const int at = n[a] > 0 ? hi[a] : lo[a];
  ivec3 flo = lo, fhi = hi;
  flo[a] = fhi[a] = at;
  if (!masked && volume(flo, fhi) > (int64_t)kSelCap) {
    report("Too big by hand");
    return false;
  }
  ivec3 tlo = flo + n, thi = fhi + n;
  if (!loadedBox(*g.world, ivec3(std::min(lo.x, tlo.x), std::min(lo.y, tlo.y), std::min(lo.z, tlo.z)),
                 ivec3(std::max(hi.x, thi.x), std::max(hi.y, thi.y), std::max(hi.z, thi.z)))) {
    report("Go nearer: part of it is not loaded");
    return false;
  }
  std::vector<ivec3> layer;
  if (masked) {
    for (ivec3 c : mask_)
      if (c[a] == at) layer.push_back(c);
  } else {
    for (int y = flo.y; y <= fhi.y; y++)
      for (int z = flo.z; z <= fhi.z; z++)
        for (int x = flo.x; x <= fhi.x; x++) layer.push_back(ivec3(x, y, z));
  }
  Cells sets;
  const AABB pb = g.player.box();
  std::vector<AABB> boxes;
  size_t inYou = 0;
  for (ivec3 c : layer) {
    const uint32_t s = g.world->get(c);
    if (!s || replaceable(g.reg, s)) continue;
    const ivec3 t = c + n;
    if (!replaceable(g.reg, g.world->get(t))) continue;
    boxes.clear();
    cellCollision(g.reg, s, t.f(), boxes);
    bool inside = false;
    for (auto& b : boxes) inside = inside || b.overlaps(pb);
    if (inside) {
      inYou++;
      continue;
    }
    if (g_mods && !g_mods->lua.place(t, s)) continue;
    sets.push_back({t, s});
  }
  if (!allowed(sets, 1)) return false;
  size_t done = 0;
  {
    Game::HandScope hand(g);
    done = g.buildEdit(sets, "extrude");
  }
  std::vector<ivec3> grown;
  if (masked) {
    grown = mask_;
    for (auto& e : sets) grown.push_back(e.first);
  }
  if (n[a] > 0) hi[a]++;
  else lo[a]--;
  select(lo, hi);
  if (masked) {
    std::sort(grown.begin(), grown.end(), cellLess);
    mask_ = std::move(grown);
    maskLo_ = lo;
    maskHi_ = hi;
  }
  lastCount = done;
  report("Extruded " + count((int64_t)done, "block", "blocks") + (inYou ? " (" + std::to_string(inYou) + " left out where you stand)" : ""));
  return done > 0;
}

bool BuildTool::selAction(SelAct a) {
  if (!g_.ready || !g_.world || !g_.cmds) return false;
  ivec3 lo, hi;
  const bool has = selection(lo, hi);
  auto need = [&] {
    if (!has) {
      report("Select something first");
      return false;
    }
    if (g_.buildSurvival) {  // (survival building: a selection of 32 voxels a side at most)
      build::ActionSize as;
      as.selecting = true;
      as.selLo = lo;
      as.selHi = hi;
      const std::string why = build::check(g_.limits(), as);
      if (!why.empty()) {
        report("Survival: " + why);
        return false;
      }
    }
    return true;
  };
  switch (a) {
    case SelAct::Copy: return need() && copySel(false);
    case SelAct::Cut: return need() && copySel(true);
    case SelAct::Paste: return startFloat(false, ivec3(0, 0, 0), 1, false, false);
    case SelAct::Duplicate:
    case SelAct::Stack:
    case SelAct::Smear: {  // (a copy its own length along the way you look)
      if (!need() || !copySel(false, true)) return false;
      const ivec3 L = lookAxis(), size = hi - lo + ivec3(1, 1, 1);
      const int len = L.x ? size.x : L.y ? size.y : size.z;
      return startFloat(true, L * len, a == SelAct::Stack ? -3 : 1, a == SelAct::Smear, false);
    }
    case SelAct::Move:
      if (!need() || !copySel(false, true)) return false;
      return startFloat(true, ivec3(0, 0, 0), 1, false, true);
    case SelAct::Erase:
    case SelAct::Fill:
    case SelAct::Replace: return need() && editSel(a);
    case SelAct::Mirror: return need() && mirrorSel();
    case SelAct::Extrude: return need() && extrudeSel();
    case SelAct::Clear:
      selectNone();
      report("Selection cleared", false);
      return true;
  }
  return false;
}

// ------------------------------------------------------------------ dragging a side
void BuildTool::startDrag(int side, bool floatCopy, vec3 o, vec3 dir) {
  ivec3 lo, hi;
  if (floatCopy) {
    if (!fl_.on) return;
    lo = fl_.at + ghostLo_;
    hi = fl_.at + ghostHi_;
  } else if (!selection(lo, hi)) {
    return;
  }
  const D3 O(o), Dd(normalize(dir));
  const int a = side / 2;
  double t = 0;
  if (build::boxSideHit(lo, hi, O, Dd, 1e9, &t) == side) {
    dragP_ = O + Dd * t;
  } else {  // (the side's middle: a phone's handle)
    dragP_ = D3(lo + hi + ivec3(1, 1, 1)) * 0.5;
    dragP_[a] = side % 2 == 0 ? hi[a] + 1 : lo[a];
  }
  dragN_ = D3(DIRS[side]);
  if (!build::alongLine(dragP_, dragN_, O, Dd, dragS0_)) dragS0_ = 0;
  dragLo0_ = lo;
  dragHi0_ = hi;
  dragAt0_ = fl_.at;
  drag_ = floatCopy ? 6 + side : side;
  dragMoved_ = false;
  dragStart_ = g_.sessionTime;
}

void BuildTool::dragTo(vec3 o, vec3 dir) {
  if (drag_ < 0) return;
  double s;
  if (!build::alongLine(dragP_, dragN_, D3(o), D3(normalize(dir)), s)) return;
  const int k = (int)std::clamp<double>(std::round(s - dragS0_), -512, 512);
  const int side = drag_ % 6, a = side / 2;
  if (k) dragMoved_ = true;
  if (drag_ >= 6) {  // the floating copy along the side's way
    if (!fl_.on) {
      drag_ = -1;
      return;
    }
    fl_.at = dragAt0_ + DIRS[side] * k;
    fl_.pinned = true;
    return;
  }
  ivec3 lo = dragLo0_, hi = dragHi0_;
  if (side % 2 == 0) hi[a] = std::max(lo[a], dragHi0_[a] + k);  // (DIRS: an even side faces up its axis)
  else lo[a] = std::min(hi[a], dragLo0_[a] - k);
  ivec3 clo, chi;
  if (selection(clo, chi) && clo == lo && chi == hi) return;
  select(lo, hi);
}

void BuildTool::endDrag() {
  const int was = drag_;
  drag_ = -1;
  if (was < 0 || dragMoved_ || !g_.pcControls || g_.sessionTime - dragStart_ > kClick) return;
  // (PC: pressed and let go without moving: a click)
  if (was >= 6) {
    fl_.pinned = !fl_.pinned;
    report(fl_.pinned ? "Pinned" : "Following the crosshair", false);
  } else if (selCorner(g_.player.eye(), g_.cam.forward(), false)) {
    selLive_ = true;
  }
}

// ------------------------------------------------------------------ PC
bool BuildTool::selMouse(bool lc, bool rc, bool l, bool r) {
  (void)r;
  Game& g = g_;
  const vec3 o = g.player.eye(), d = g.cam.forward();
  if (drag_ >= 0) {
    if (l) dragTo(o, d);
    else endDrag();
    return true;
  }
  RayHit h;
  if (lc) h = g.world->raycast(o, d, g_.reach());
  const double reach = h.hit ? h.t + 0.01 : g_.reach();
  if (fl_.on) {
    if (lc) {  // on the copy (pinned): drag it by a side; else pin it, or let it follow again
      const int side = fl_.pinned ? build::boxSideHit(fl_.at + ghostLo_, fl_.at + ghostHi_, D3(o), D3(d), reach) : -1;
      if (side >= 0) {
        startDrag(side, true, o, d);
      } else {
        fl_.pinned = !fl_.pinned;
        report(fl_.pinned ? "Pinned" : "Following the crosshair", false);
      }
    }
    if (rc) stampFloat();
    return true;
  }
  if (lc) {
    if (g.keyCtrl_) {
      selLive_ = false;
      selectConnected(o, d);
      return true;
    }
    ivec3 lo, hi;
    const int side = selection(lo, hi) && !selLive_ ? build::boxSideHit(lo, hi, D3(o), D3(d), reach) : -1;
    if (side >= 0) startDrag(side, false, o, d);  // (let go without moving: a first corner after all)
    else if (selCorner(o, d, false)) selLive_ = true;
    return true;
  }
  if (rc) {
    const bool second = g.cmds->session(0).hasA;
    selCorner(o, d, second);
    selLive_ = false;
  }
  return true;
}

bool BuildTool::selWheel(float dy, bool ctrl) {
  if (!fl_.on) return false;
  const int s = dy > 0 ? 1 : dy < 0 ? -1 : 0;
  if (!s) return true;
  if (ctrl) {  // copies: ... -3, -2, 1, 2, 3 ...
    int n = fl_.copies + s;
    if (n == 0 || n == -1) n = s > 0 ? 1 : -2;
    setFloatCopies(n);
    report(fl_.copies == 1 ? "One copy" : count(fl_.copies, "copy", "copies"), false);
    return true;
  }
  const ivec3 L = lookAxis();
  int step = 1;
  if (g_.keyDown_) {  // (Shift: by its own length)
    ivec3 lo, hi;
    floatBox(lo, hi);
    const int a = L.x ? 0 : L.y ? 1 : 2;
    step = hi[a] - lo[a] + 1;
  }
  slideFloat(L, s * step);
  return true;
}

bool BuildTool::selKey(int key, bool repeat) {
  Game& g = g_;
  if (g.keyCtrl_) {
    SelAct a;
    switch (key) {
      case SDLK_C: a = SelAct::Copy; break;
      case SDLK_X: a = SelAct::Cut; break;
      case SDLK_V: a = SelAct::Paste; break;
      case SDLK_D: a = SelAct::Duplicate; break;
      default: return false;  // (Ctrl+Z, Ctrl+Y: undo, redo)
    }
    if (!repeat) selAction(a);
    return true;
  }
  switch (key) {
    case SDLK_DELETE:
      if (!repeat) selAction(SelAct::Erase);
      return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: {
      const bool was = fl_.on;
      if (was && !repeat) stampFloat();
      return was;
    }
    case SDLK_X: {  // the block aimed at, taken into the box
      if (repeat) return true;
      RayHit h = g.world->raycast(g.player.eye(), g.cam.forward(), g_.reach());
      if (!h.hit) return true;
      ivec3 lo, hi;
      if (selection(lo, hi)) {
        build::growBox(lo, hi, h.cell);
        select(lo, hi);
      } else {
        select(h.cell, h.cell);
      }
      selLive_ = false;
      return true;
    }
    default: return false;
  }
}

// ------------------------------------------------------------------ phone
bool BuildTool::selPointer(Pointer& p, vec3 dir) {
  Game& g = g_;
  const vec3 eye = g.player.eye();
  // the fingers on the view (two on a floating copy: a pinch sizes it, a twist turns it)
  {
    auto it = std::find_if(fingers_.begin(), fingers_.end(), [&](const std::pair<int64_t, vec2>& f) { return f.first == p.id; });
    if (p.released) {
      if (it != fingers_.end()) fingers_.erase(it);
    } else if (it != fingers_.end()) {
      it->second = vec2(p.x, p.y);
    } else {
      fingers_.push_back({p.id, vec2(p.x, p.y)});
    }
  }
  if (fl_.on && fingers_.size() >= 2) {
    const vec2 a = fingers_[0].second, b = fingers_[1].second, v = b - a;
    const float dist = std::max(1.0f, v.len()), ang = std::atan2(v.y, v.x);
    if (!pinching_) {
      pinching_ = true;
      dragPtr_ = -1;
      pinDist0_ = dist;
      pinAng0_ = ang;
      pinSize0_ = g.pad.size;
      pinTurns_ = 0;
      pinDeg_ = 0;
      return true;
    }
    const int size = (int)std::lround(pinSize0_ * dist / pinDist0_ / 4.0f) * 4;
    g.pad.size = std::clamp(size, PlacePad::kMinSize, PlacePad::kMaxSize);
    float da = ang - pinAng0_;
    while (da > PI) da -= 2 * PI;
    while (da < -PI) da += 2 * PI;
    // (clockwise on the screen, looking down on it, is clockwise seen from above: a negative turn about up)
    if (freeTurn) {  // the fingers' own angle, to the whole degree (the ghost is made again only when it changes)
      const int deg = (int)std::lround(da * 180.0f / PI);
      if (deg != pinDeg_) g.pad.turn(ivec3(0, 1, 0), -(float)(deg - pinDeg_));
      pinDeg_ = deg;
    } else {
      const float step = std::max(1, g.pad.step) * PI / 180.0f;
      const int turns = (int)std::lround(da / step);
      for (; pinTurns_ < turns; pinTurns_++) g.pad.turn(ivec3(0, 1, 0), -(float)g.pad.step);
      for (; pinTurns_ > turns; pinTurns_--) g.pad.turn(ivec3(0, 1, 0), (float)g.pad.step);
    }
    g.pad.shownAt = g.sessionTime;
    return true;
  }
  if (pinching_) {  // (the rest of a pinch: no tap and no look around)
    if (fingers_.empty()) pinching_ = false;
    return true;
  }
  if (fl_.on) {
    auto putAt = [&](vec3 d) {
      RayHit h = g.world->raycast(eye, normalize(d), g_.reach());
      if (h.hit) floatAt(floatAnchor(h));
    };
    if (dragPtr_ == p.id) {  // dragged over what it rests on
      if (p.moved || p.released) putAt(dir);
      if (p.released) dragPtr_ = -1;
      return true;
    }
    if (dragPtr_ < 0 && !p.released && floatRectOk_ && floatRect_.contains(p.sx, p.sy)) {
      dragPtr_ = p.id;
      return true;
    }
    if (p.released && !p.moved) {  // a tap puts it there
      putAt(dir);
      return true;
    }
    return false;  // (drags beside it look around)
  }
  if (!p.released || p.moved) return false;
  RayHit h = g.world->raycast(eye, normalize(dir), g_.reach());
  if (!h.hit) return true;
  const double now = nowSeconds();
  if (now - lastTapAt_ < kDoubleTap && h.cell == lastTapCell_) {  // a double tap: the joined blocks
    lastTapAt_ = -1;
    selectConnected(eye, dir);
    return true;
  }
  lastTapAt_ = now;
  lastTapCell_ = h.cell;
  selCorner(eye, dir, tapStage_ == 1);
  tapStage_ = tapStage_ == 1 ? 0 : 1;
  return true;
}

// ------------------------------------------------------------------ each frame
void BuildTool::updateSelect() {
  Game& g = g_;
  ivec3 lo, hi;
  const bool has = selection(lo, hi);
  if (!mask_.empty() && (!has || lo != maskLo_ || hi != maskHi_)) mask_.clear();  // (a command changed it)
  if (!has) tapStage_ = 0;
  const vec3 eye = g.player.eye(), fwd = g.cam.forward();
  const bool aiming = g.pcControls && g.wantsMouseCapture();
  if (selLive_) {  // (PC) the second corner follows the crosshair
    cmd::Session& s = g.cmds->session(0);
    if (!g.pcControls || !s.hasA) {
      selLive_ = false;
    } else if (aiming) {
      RayHit h = g.world->raycast(eye, fwd, g_.reach());
      if (h.hit && (!s.hasB || h.cell != s.b)) {
        s.b = h.cell;
        s.hasB = true;
        mask_.clear();
      }
    }
  }
  if (!fl_.on) {
    if (!ghost_.empty() || ghostOk_) {
      ghost_.clear();
      ghostOk_ = ghostCut_ = false;
      ghostBlocks_ = 0;
    }
    ghostOver_ = false;
    floatKey_ = 0;
    return;
  }
  if (!fl_.pinned && aiming && drag_ < 0) {  // (PC) it follows the crosshair
    RayHit h = g.world->raycast(eye, fwd, g_.reach());
    if (h.hit) fl_.at = floatAnchor(h);
  }
  // the ghost: a sample of its blocks at every copy, relative to its anchor (worked out again when what it is made
  // from changes; moving a lone copy only moves it)
  const std::vector<Move> mv = floatMovesNow();
  std::vector<Move> rel;
  rel.reserve(mv.size());
  for (const Move& m : mv) rel.push_back(m.then(Move::by(-D3(fl_.at))));
  // (survival building) past a limit: why, and the crossed look; checked every frame, as it moves
  auto overCheck = [&](size_t copies) {
    ghostOver_ = false;
    if (!g.buildSurvival || !fl_.clip) return;
    if (!copies) {  // (too many copies to work out: past the limit too)
      ghostOver_ = true;
      ghostWhy_ = std::to_string(g.limits().maxCopies) + " copies at most";
      return;
    }
    build::ActionSize as;
    as.copies = (int)std::min<size_t>(copies, 1u << 30);
    as.cells = fl_.clip->blocks * (int64_t)copies;
    as.any = true;
    as.lo = fl_.at + ghostLo_;
    as.hi = fl_.at + ghostHi_;
    for (auto& e : ghost_) as.farthest = std::max(as.farthest, (double)Game::cellReach(eye, fl_.at + e.first));
    const std::string why = build::check(g.limits(), as);
    if (!why.empty()) {
      ghostOver_ = true;
      ghostWhy_ = why;
    }
  };
  uint64_t key = 1469598103934665603ull;
  auto add = [&](uint64_t v) { key = (key ^ v) * 1099511628211ull; };
  add((uint64_t)(uintptr_t)fl_.clip.get());
  add((uint64_t)stampHow + 1);
  add(rel.size());
  for (const Move& m : rel) {
    for (auto& row : m.R)
      for (double v : row) add(bitsOf(v));
    add(bitsOf(m.size));
    for (int i = 0; i < 3; i++) add(bitsOf(m.pivot[i])), add(bitsOf(m.shift[i]));
  }
  if (key == floatKey_) {
    overCheck(rel.size());
    return;
  }
  floatKey_ = key;
  ghost_.clear();
  ghostWhy_.clear();
  if (rel.empty()) {
    ghostOk_ = false;
    ghostCut_ = true;
    ghostWhy_ = "too many copies";
    floatBox(ghostLo_, ghostHi_);
    ghostBlocks_ = 0;
    overCheck(0);
    return;
  }
  if (sampleOf_ != fl_.clip.get()) {
    sampleOf_ = fl_.clip.get();
    sampleOf(*fl_.clip, sample_);
  }
  const size_t per = std::max<size_t>(1, kFloatShow * 2 / rel.size());
  Cells src;
  if (sample_.size() <= per) {
    src = sample_;
  } else {
    for (size_t i = 0; i < per; i++) src.push_back(sample_[i * sample_.size() / per]);
  }
  sampleBudget_ = src.size();
  Cells out;
  build::stamp(g.reg, src, rel, stampHow == StampHow::Stepped ? build::How::Stepped : build::How::Exact, out);
  if (out.size() > kFloatShow * 2) out.resize(kFloatShow * 2);
  ghost_ = std::move(out);
  ghostCut_ = src.size() < (size_t)fl_.clip->blocks;
  ivec3 glo(INT_MAX, INT_MAX, INT_MAX), ghi(INT_MIN, INT_MIN, INT_MIN);
  for (const Move& m : rel) boxUnder(m, fl_.clip->lo, fl_.clip->hi, glo, ghi, true);
  ghostLo_ = glo;
  ghostHi_ = ghi;
  ghostBlocks_ = (size_t)fl_.clip->blocks * rel.size();
  ghostOk_ = true;
  floatGhostAt_ = fl_.at;
  overCheck(rel.size());
}

bool BuildTool::selGhost(uint8_t& look, ivec3& at, Cells& cells, bool& hasBox, ivec3& lo, ivec3& hi) const {
  if (!fl_.on) return false;
  look = stampHow == StampHow::Carve ? 2 : 3;  // (Renderer::GhostLook: break, stamp)
  at = fl_.at;
  cells = ghost_;
  hasBox = true;
  lo = fl_.at + ghostLo_;
  hi = fl_.at + ghostHi_;
  return true;
}

std::string BuildTool::selSizeText() const {
  if (fl_.on) {
    ivec3 lo, hi;
    floatBox(lo, hi);
    std::string t = sizeText(hi - lo + ivec3(1, 1, 1));
    if (fl_.smear) t += "  smear";
    else if (fl_.copies != 1) t += "  " + count(fl_.copies, "copy", "copies");
    if (ghostOver_) t += "  " + ghostWhy_;
    else if (ghostOk_) t += "  " + count((int64_t)ghostBlocks_, "block", "blocks");
    else if (!ghostWhy_.empty()) t += "  " + ghostWhy_;
    return t;
  }
  if (!mask_.empty()) return count((int64_t)mask_.size(), "joined block", "joined blocks");
  return "";
}

// ------------------------------------------------------------------ drawing
// The Select bar: compact (a phone's, over the hotbar: the actions, or a floating copy's settings) or whole (the
// Build wheel's: the actions, then how a stamp lands)
void BuildTool::drawSelectBar(UI& ui, Rect r, bool compact) {
  ivec3 lo, hi;
  const bool has = selection(lo, hi);
  const bool clip = g_.cmds && g_.cmds->session(0).clip && g_.cmds->session(0).clip->blocks > 0;
  const float gap = ui.u(2);
  const bool settings = fl_.on || !compact, actions = !fl_.on || !compact;
  const int rows = (actions ? 2 : 0) + (settings ? 1 : 0);
  const float rh = (r.h - gap * (rows - 1)) / rows;
  float y = r.y;
  bool closeWheel = false;
  if (actions) {
    const int cols = (kSelActs + 1) / 2;
    const float bw = (r.w - gap * (cols - 1)) / cols;
    for (int i = 0; i < kSelActs; i++) {
      const SelAct a = (SelAct)i;
      const bool ok = a == SelAct::Paste ? clip : has;
      Rect b{r.x + (i % cols) * (bw + gap), y + (i / cols) * (rh + gap), bw, rh};
      if (button(ui, ui.id("sel_act", i), b, selActName(a), false, 0.45f, !ok)) {
        selAction(a);
        closeWheel = true;
      }
    }
    y += 2 * (rh + gap);
  }
  if (settings) {  // how it lands, what it overwrites, its copies (and on a phone: stamp, done)
    const int cols = fl_.on && compact ? 8 : 5;
    const float bw = (r.w - gap * (cols - 1)) / cols;
    // (a phone's row of eight: "Overwrite" and the copies take room from the "-" and "+" beside the copies and a
    // little from Stamp and Done, so their words are as big as their neighbours'; the widths add up to eight)
    static const float kWide8[8] = {1, 1.5f, 0.7f, 1.2f, 0.7f, 1, 0.95f, 0.95f};
    auto at = [&](int i) {
      if (cols != 8) return Rect{r.x + i * (bw + gap), y, bw, rh};
      float x = r.x;
      for (int k = 0; k < i; k++) x += kWide8[k] * bw + gap;
      return Rect{x, y, kWide8[i] * bw, rh};
    };
    if (button(ui, ui.id("sel_how"), at(0), std::string("How: ") + stampHowName(stampHow), false, 0.42f)) {
      stampHow = (StampHow)(((int)stampHow + 1) % 4);
      floatKey_ = 0;
    }
    if (button(ui, ui.id("sel_over"), at(1), std::string("Overwrite: ") + overwriteName(overwrite), false, 0.42f, stampHow == StampHow::Carve))
      overwrite = (Overwrite)(((int)overwrite + 1) % 3);
    const bool canCopies = fl_.on;
    if (button(ui, ui.id("sel_cminus"), at(2), "-", false, 0.6f, !canCopies)) setFloatCopies(fl_.copies == 1 ? -2 : fl_.copies - 1);
    {
      Rect c = at(3);
      ui.d.rect(c, kBack);
      const std::string t = fl_.smear ? "smear" : fl_.copies == 1 ? "1 copy" : count(fl_.copies, "copy", "copies");
      float px = ui.textPx(0.42f);
      while (px > 1 && ui.d.textWidth(t, px) > c.w - ui.u(3)) px -= 1;  // (smaller type when it would not fit)
      ui.d.textCentered(c, t, px, canCopies ? kWhite : kDim);
    }
    if (button(ui, ui.id("sel_cplus"), at(4), "+", false, 0.6f, !canCopies)) setFloatCopies(fl_.copies == -2 ? 1 : fl_.copies + 1);
    if (fl_.on && compact) {
      // (a twist of two fingers on it turns it by the pad's step, or by any angle)
      if (button(ui, ui.id("sel_free"), at(5), freeTurn ? "Turn: free" : "Turn: " + std::to_string(std::max(1, g_.pad.step)) + "\xC2\xB0", freeTurn, 0.42f))
        freeTurn = !freeTurn;
      if (button(ui, ui.id("sel_stamp"), at(6), "Stamp")) stampFloat();
      if (button(ui, ui.id("sel_done"), at(7), "Done")) dropFloat();
    }
  }
  if (closeWheel && wheelOpen_ && !g_.pcControls) openWheel(false);
}

void BuildTool::drawSelect(UI& ui, Rect padArea, bool touch) {
  Game& g = g_;
  auto& d = ui.d;
  const float W = (float)ui.sw, H = (float)ui.sh;
  ivec3 lo, hi;
  const bool has = selection(lo, hi);
  // ---- the floating copy: where it is on the screen (a phone drags it there), its size over it
  floatRectOk_ = false;
  if (fl_.on) {
    const ivec3 flo = fl_.at + ghostLo_, fhi = fl_.at + ghostHi_ + ivec3(1, 1, 1);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int seen = 0;
    for (int k = 0; k < 8; k++) {
      vec2 sp;
      const vec3 p((float)(k & 1 ? fhi.x : flo.x), (float)(k & 2 ? fhi.y : flo.y), (float)(k & 4 ? fhi.z : flo.z));
      if (!toScreen(ui, p, sp)) continue;
      x0 = std::min(x0, sp.x), y0 = std::min(y0, sp.y), x1 = std::max(x1, sp.x), y1 = std::max(y1, sp.y);
      seen++;
    }
    if (seen == 8) {
      const float m = ui.u(22);  // (at least a fingertip across)
      const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
      x0 = std::min(x0, cx - m), x1 = std::max(x1, cx + m), y0 = std::min(y0, cy - m), y1 = std::max(y1, cy + m);
      floatRect_ = Rect{x0, y0, x1 - x0, y1 - y0};
      floatRectOk_ = true;
    }
    vec2 sp;
    const vec3 top((flo.x + fhi.x) * 0.5f, (float)fhi.y + 0.6f, (flo.z + fhi.z) * 0.5f);
    vec2 at = toScreen(ui, top, sp) ? sp - vec2(0, ui.u(12)) : vec2(W * 0.5f, ui.u(40));
    at.y = std::clamp(at.y, ui.u(30), H - ui.u(120));
    at.x = std::clamp(at.x, ui.u(80), W - ui.u(80));
    tag(ui, at.x, at.y, selSizeText(), 0.55f);
  }
  // ---- phone: handles on the selection's sides that face you (drag them)
  if (touch && has && !fl_.on) {
    const vec3 eye = g.player.eye();
    for (int s = 0; s < 6; s++) {
      const int a = s / 2;
      vec3 c((lo.x + hi.x + 1) * 0.5f, (lo.y + hi.y + 1) * 0.5f, (lo.z + hi.z + 1) * 0.5f);
      c[a] = s % 2 == 0 ? (float)hi[a] + 1 : (float)lo[a];
      const vec3 n = DIRS[s].f();
      if (dot(n, eye - c) <= 0 && drag_ != s) continue;  // (a side facing away)
      vec2 sp;
      if (!toScreen(ui, c, sp)) continue;
      const float hr = ui.u(22);
      WidgetId id = ui.id("sel_side", s);
      ui.hit(id, Rect{sp.x - hr, sp.y - hr, 2 * hr, 2 * hr});
      Pointer* hp = ui.owned(id);
      if (hp) {
        if (drag_ != s) startDrag(s, false, eye, g.cam.rayDir(hp->sx + ui.ox, hp->sy + ui.oy));
        if (hp->moved) dragTo(eye, g.cam.rayDir(hp->x + ui.ox, hp->y + ui.oy));
        if (hp->released) endDrag();
      }
      const float rr = ui.u(hp ? 11 : 8);
      d.circle(sp.x, sp.y, rr + ui.u(1.5f), Color(0, 0, 0, 170), 24);
      d.circle(sp.x, sp.y, rr, Color(255, 255, 255, 235), 24);
      // (an arrow out along the side's way)
      vec2 tip;
      if (toScreen(ui, c + n * 1.5f, tip)) {
        vec2 w = tip - sp;
        const float l = w.len();
        if (l > 1) {
          w = w * (1.0f / l);
          const vec2 q(-w.y, w.x);
          const float k = rr * 0.55f;
          d.triangle(sp + w * k, sp - w * (k * 0.6f) + q * (k * 0.7f), sp - w * (k * 0.6f) - q * (k * 0.7f), Color(0, 0, 0, 220));
        }
      }
    }
  }
  if (!touch) {
    // ---- PC: what the keys do now, under the crosshair; Select and how it stamps, over the hotbar
    std::string hint;
    if (fl_.on)
      hint = std::string(fl_.pinned ? "Left: follow again   Left held on it: drag" : "Left: pin it") +
             "   Right or Enter: stamp   Wheel: slide (Shift: its length)   Ctrl+wheel: copies   Esc: done";
    else if (selLive_) hint = "Right: second corner   Left: first corner again   Esc: drop";
    else if (has) hint = "Ctrl+C copy   Ctrl+X cut   Ctrl+V paste   Ctrl+D duplicate   Del: erase   Alt: more   Esc: drop";
    else hint = "Left: first corner   Ctrl+left: joined blocks   Alt: actions";
    tag(ui, W * 0.5f, H * 0.5f + ui.u(40), hint, 0.45f);
    std::string chosen = "Select";
    if (fl_.on) chosen += std::string("  ") + stampHowName(stampHow) + (stampHow == StampHow::Carve ? "" : std::string("  overwrite ") + overwriteName(overwrite));
    else if (!mask_.empty()) chosen += "  " + selSizeText();
    tag(ui, W * 0.5f, H - ui.u(46), chosen, 0.5f);
    return;
  }
  // ---- phone: what to do, at the top when nothing is chosen; the bar over the hotbar; tick and cross over the pad
  if (!has && !fl_.on) tag(ui, W * 0.5f, ui.u(40), "Tap two corners, or double-tap a block for the joined ones", 0.5f);
  else if (tapStage_ == 1 && !fl_.on) tag(ui, W * 0.5f, ui.u(40), "Tap the second corner", 0.5f);
  const int rows = fl_.on ? 1 : 2;
  const float rh = ui.u(26), bw = std::min(W - ui.u(300), ui.u(fl_.on ? 8 * 50 : 7 * 56));
  if (bw > ui.u(150)) {
    Rect bar{W * 0.5f - bw * 0.5f, H - ui.u(32) - rows * rh - (rows - 1) * ui.u(2), bw, rows * rh + (rows - 1) * ui.u(2)};
    drawSelectBar(ui, bar, true);
  }
  if (fl_.on) {
    const float bh = ui.u(26), gap = ui.u(4), rw = std::max(padArea.w, ui.u(132));
    Rect row{padArea.r() - rw, padArea.y - bh - ui.u(6), rw, bh};
    const float hw = (row.w - gap) / 2;
    Rect xb{row.x, row.y, hw, bh}, ok{xb.r() + gap, row.y, hw, bh};
    if (button(ui, ui.id("sel_x"), xb, "")) dropFloat();
    cross(ui, xb);
    if (button(ui, ui.id("sel_ok"), ok, "")) stampFloat();
    tick(ui, ok);
  }
}
