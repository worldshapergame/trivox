#include "game/buildtool.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include "arch/framed.h"
#include "arch/ladderfit.h"
#include "cmd/host.h"
#include "core/util.h"
#include "game/creative.h"
#include "game/game.h"
#include "mods/mods.h"

using placing::replaceable;
using placing::softPlant;
using build::D3;
using build::Fill;
using build::Shape;
using Cells = std::vector<std::pair<ivec3, uint32_t>>;

namespace {
constexpr size_t kActionCap = 262144;  // blocks one action of the hand tools changes at most (commands build bigger)
constexpr size_t kGhostCap = 32768;    // spots worked out for the ghost while drawing (bigger: its outline alone)
constexpr size_t kGhostShow = 4096;    // cells the ghost shows (the nearest; its outline shows the rest)
constexpr size_t kFaceCap = 16384;     // cells of a face Face works on
constexpr size_t kFramedCap = 256;     // framed builders (arches at an angle...) one shape places, each as a tap would
constexpr double kHold = 0.3;          // phone: holding still this long, then dragging, draws a shape
constexpr double kAltTap = 0.25;       // PC: Alt let go sooner flips Single and the last shape
constexpr double kFaceFirst = 0.3, kFaceRepeat = 0.125;  // Face held: 8 a second at most
constexpr double kRemoveHold = 0.5;    // phone: holding an extra point's handle still removes it
constexpr double kCarveRepeat = 0.2;   // PC: the left button held carves again this often
constexpr int64_t kSpotsMax = 4'000'000;  // spots of the held block a Smooth round shape tries

ivec3 floorv(D3 p) { return ivec3((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z)); }
uint64_t bitsOf(double v) {
  uint64_t b;
  std::memcpy(&b, &v, sizeof b);
  return b;
}
// the level way most along d (one of +-x, +-z)
ivec3 levelAxis(vec3 d) {
  if (std::fabs(d.x) > std::fabs(d.z)) return ivec3(d.x > 0 ? 1 : -1, 0, 0);
  return ivec3(0, 0, d.z > 0 ? 1 : -1);
}
std::string blockName(const Registry& reg, uint32_t s) {
  const BlockState& st = reg.state(s);
  std::string n = st.n ? reg.tex(st.l[0].texA).name : std::string("block");
  std::replace(n.begin(), n.end(), '_', ' ');
  return n;
}
std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}
const Color kWhite(255, 255, 255), kDim(255, 255, 255, 120), kBack(0, 0, 0, 140);

// a label centred in r, in smaller type when it would not fit (a phone's narrow buttons)
void fitLabel(UI& ui, Rect r, const std::string& t, Color c, float scale) {
  float px = ui.textPx(scale);
  const float room = r.w - ui.u(6);  // (a little room each side: a word that fills its box edge to edge looks cut off)
  while (px > 1 && ui.d.textWidth(t, px) > room) px -= 1;
  ui.d.textCentered(r, t, px, c);
}
// a button in the tools' own look: neutral, a white outline (brighter when on or held), a word or two
bool toolButton(UI& ui, WidgetId id, Rect r, const std::string& text, bool on = false, float scale = 0.5f) {
  ui.hit(id, r);
  Pointer* p = ui.owned(id);
  auto& d = ui.d;
  d.rect(r, on ? Color(255, 255, 255, 64) : kBack);
  d.rectOutline(r, std::max(1.0f, ui.s * (on ? 1.0f : 0.6f)), Color(255, 255, 255, on || p ? 235 : 110));
  if (!text.empty()) fitLabel(ui, r, text, kWhite, scale);
  return p && p->released && r.contains(p->x, p->y);
}
// a short text on a dark backing, centred on x, its top at y
void tag(UI& ui, float x, float y, const std::string& t, float scale = 0.6f) {
  float px = ui.textPx(scale), tw = ui.d.textWidth(t, px);
  Rect r{x - tw * 0.5f - ui.u(3), y, tw + ui.u(6), 8 * px + ui.u(4)};
  ui.d.rect(r, Color(0, 0, 0, 140));
  ui.d.text(std::round(r.x + ui.u(3)), std::round(r.y + ui.u(2)), t, px, kWhite);
}
}  // namespace

BuildTool::BuildTool(Game& g) : g_(g) {}

uint32_t BuildTool::held() const { return g_.hotbar[g_.selected]; }
int BuildTool::need() const { return build::shapePoints(shape, opts); }

bool BuildTool::active() const {
  if (!g_.ready || !g_.world) return false;
  if (g_.mode == ToolMode::Select) return selectMode();  // (Select: its own; no shapes)
  if (shaping()) return g_.pcControls || g_.mode == ToolMode::Place || g_.mode == ToolMode::Break;
  return carve && (g_.pcControls || g_.mode == ToolMode::Break);  // (Single: carving taps; Place as ever)
}

void BuildTool::setShape(Shape s) {
  if (s != shape) cancel();
  shape = s;
  if (s != Shape::Single) lastShape = s;
  ghostKey_ = 0;
}

void BuildTool::cancel() {
  pts_.clear();
  extra_.clear();
  pending_ = false;
  hasLive_ = false;
  nearer_ = 0;
  holdPtr_ = -1;
  armExtra_ = false;
  sel_ = -1;
  ghost_.clear();
  ghostKey_ = 0;
  ghostCut_ = false;
  ghostOver_ = false;
  ghostBlocks_ = 0;
}

bool BuildTool::escape() {
  if (wheelOpen_) { openWheel(false); return true; }
  if (picking()) { cancelPick(); report("Points dropped", false); return true; }
  if (selectMode()) {  // the floating copy, a side being dragged, then the selection
    if (fl_.on) { dropFloat(); report("Done", false); return true; }
    if (drag_ >= 0) { drag_ = -1; return true; }
    ivec3 lo, hi;
    if (selLive_ || selection(lo, hi)) { selectNone(); report("Selection dropped", false); return true; }
    return false;
  }
  if (stripOpen_) { stripOpen_ = false; return true; }
  if (armExtra_) { armExtra_ = false; return true; }
  if (drawing()) { cancel(); report("Dropped", false); return true; }
  return false;
}

void BuildTool::openWheel(bool on) {
  wheelOpen_ = on;
  wheelHeldAlt_ = false;
  wheelHover_ = -1;
  stripOpen_ = false;
}

std::string BuildTool::limitWhy(const Cells& cells, size_t copies) const {
  if (!g_.buildSurvival) return "";
  return g_.checkAction(cells, g_.player.eye(), (int)std::min<size_t>(copies, 1u << 30));
}

bool BuildTool::allowed(const Cells& cells, size_t copies) {
  const std::string why = limitWhy(cells, copies);
  if (why.empty()) return true;
  report("Survival: " + why);
  return false;
}

void BuildTool::report(const std::string& s, bool toast) {
  lastReport = s;
  if (toast) g_.toast(s, 1.8);
}

std::string BuildTool::label() const {
  std::string s = lower(build::shapeName(shape));
  if (breaking_ && carving()) return shape == Shape::Single ? "carve with " + blockName(g_.reg, held()) : "carve " + s + " with " + blockName(g_.reg, held());
  if (breaking_) return "break " + s;
  return s + " of " + blockName(g_.reg, held());
}

// ------------------------------------------------------------------ points
build::Stroke BuildTool::stroke(bool withLive) const {
  build::Stroke s;
  s.shape = shape;
  s.o = opts;
  for (ivec3 p : pts_) s.pts.push_back(D3(p));
  if (withLive && hasLive_ && !pending_ && (int)pts_.size() < need()) s.pts.push_back(D3(live_));
  for (ivec3 p : extra_) s.extra.push_back(D3(p));
  // carving: the cutters overlap (a third of their size apart along a Line, half elsewhere) so a groove or a hollow is
  // one smooth cut, not a row of dents with ridges between
  const double size = std::max(1, g_.pad.size) / 16.0;
  s.step = !breaking_ ? size : !carving() ? 1.0 : size / (shape == Shape::Line ? 3 : 2);
  s.down = breaking_;
  return s;
}

// The point `which` (0 start, 1 end, 2 height) for a ray: the start is where a tap would place (Break: the block
// hit); the end lies on the level through the start (a Line's: on what the ray hits first); the height is on the
// upright line over the end (a Wall's leans: on the plane across its foot through the end)
bool BuildTool::pick(vec3 o, vec3 dir, int which, ivec3& out, bool forPlace) const {
  const World& w = *g_.world;
  const Registry& reg = g_.reg;
  dir = normalize(dir);
  const float reach = g_.reach();
  RayHit h = g_.world->raycast(o, dir, reach);
  RayHit air;  // (Air place: a point in the air)
  if (forPlace && g_.airHit(o, dir, h.hit ? h.t : 1e9f, air)) h = air;
  auto target = [&](const RayHit& hh) {
    if (!forPlace) return hh.cell;
    bool intoPlant = softPlant(reg, w.get(hh.cell)) && !softPlant(reg, held());
    return intoPlant ? hh.cell : hh.cell + DIRS[hh.face];
  };
  if (which == 0 || pts_.empty()) {
    if (!h.hit) return false;
    out = target(h);
    return true;
  }
  const ivec3 a = pts_[0];
  ivec3 p;
  if (which == 1 || pts_.size() < 2) {
    bool got = false;
    if (shape == Shape::Line && h.hit) {
      p = target(h);
      got = true;
    }
    if (!got && std::fabs(dir.y) > 1e-4f) {  // on the level through the start's middle
      float t = (a.y + 0.5f - o.y) / dir.y;
      if (t > 0 && t <= reach * 1.5f) {
        vec3 q = o + dir * t;
        p = ivec3((int)std::floor(q.x), a.y, (int)std::floor(q.z));
        got = true;
      }
    }
    if (!got) {  // (the ray never meets that level near enough: as far off as the start, the way you look)
      float far = std::max(4.0f, length(a.f() + vec3(0.5f, 0.5f, 0.5f) - o));
      vec3 q = o + dir * far;
      p = ivec3((int)std::floor(q.x), shape == Shape::Line ? (int)std::floor(q.y) : a.y, (int)std::floor(q.z));
    }
    if (nearer_) p = p + levelAxis(dir) * nearer_;
  } else {
    const ivec3 b = pts_[1];
    vec3 bc = b.f() + vec3(0.5f, 0.5f, 0.5f);
    vec3 foot(bc.x - (a.x + 0.5f), 0, bc.z - (a.z + 0.5f));
    bool leaning = shape == Shape::Wall && length(foot) > 0.5f;
    bool got = false;
    if (leaning) {  // the plane across the foot through the end: off the upright line, the wall leans
      vec3 n = normalize(foot);
      float dn = dot(dir, n);
      if (std::fabs(dn) > 1e-3f) {
        float t = dot(bc - o, n) / dn;
        if (t > 0 && t <= reach * 1.5f) {
          vec3 q = o + dir * t;
          p = ivec3((int)std::floor(q.x), (int)std::floor(q.y), (int)std::floor(q.z));
          // (a little off upright is upright: a lean starts at a voxel, or a tenth of the height)
          vec3 side(p.x - b.x, 0, p.z - b.z);
          if (length(side) <= std::max(1.0f, 0.1f * std::fabs((float)(p.y - b.y)))) p = ivec3(b.x, p.y, b.z);
          got = true;
        }
      }
    }
    if (!got) {  // the nearest point on the upright line through the end's middle
      vec3 w0 = o - vec3(bc.x, 0, bc.z);
      float bb = dir.y, dd = dot(dir, w0), e = w0.y, den = 1 - bb * bb;
      if (den < 1e-5f) return false;  // (looking straight up or down the line)
      float s = (bb * e - dd) / den, t = (e - bb * dd) / den;
      if (s < 0) return false;
      p = ivec3(b.x, (int)std::floor(t), b.z);
    }
    p.y += nearer_;
  }
  if (length(p.f() + vec3(0.5f, 0.5f, 0.5f) - o) > reach * 2) return false;
  out = p;
  return true;
}

void BuildTool::startAt(vec3 o, vec3 dir, bool place) {
  cancel();
  dir = normalize(dir);
  breaking_ = !place;
  if (place && !held()) {
    report("Hold a block to build with");
    return;
  }
  ivec3 a;
  if (!pick(o, dir, 0, a, place)) {
    report("Aim at a block to start", false);
    return;
  }
  hitA_ = g_.world->raycast(o, dir, g_.reach());
  RayHit air;
  if (place && g_.airHit(o, dir, hitA_.hit ? hitA_.t : 1e9f, air)) hitA_ = air;
  dirA_ = dir;
  pts_.push_back(a);
}

// (phone) the points not set yet: the height over the end as far up as the foot is long (a square wall, a cube)
void BuildTool::fillPending() {
  const int n = need();
  if (n == 3 && pts_.size() == 2) {
    ivec3 a = pts_[0], b = pts_[1];
    int h = std::min(32, std::max(std::abs(b.x - a.x), std::abs(b.z - a.z)));
    pts_.push_back(b + ivec3(0, h, 0));
  }
  while (!pts_.empty() && (int)pts_.size() < n) pts_.push_back(pts_.back());
  pending_ = true;
  hasLive_ = false;
  nearer_ = 0;
}

bool BuildTool::pointAlong(vec3 o, vec3 dir, bool place) {
  if (!shaping()) return false;
  if (shape == Shape::Face) return faceAction(o, dir, place);
  if (!drawing()) {
    startAt(o, dir, place);
    return drawing();
  }
  if (armExtra_ || pending_) {  // (phone: + Point armed; or all set: a tap drops an extra point only when armed)
    if (!armExtra_) return false;
    ivec3 c;
    if (pick(o, dir, 0, c, !breaking_)) extra_.push_back(c);
    armExtra_ = false;
    return true;
  }
  ivec3 c;
  if (!pick(o, dir, (int)pts_.size(), c, !breaking_)) {
    report("Aim where the next point goes", false);
    return false;
  }
  pts_.push_back(c);
  nearer_ = 0;
  if (g_.pcControls) {
    if ((int)pts_.size() >= need()) commit();
  } else if (pts_.size() >= 2 || (int)pts_.size() >= need()) {
    fillPending();
  }
  return true;
}

bool BuildTool::finish() {
  if (!drawing()) return false;
  if (hasLive_ && !pending_ && (int)pts_.size() < need()) pts_.push_back(live_);
  while ((int)pts_.size() < need()) pts_.push_back(pts_.back());
  return commit();
}

// ------------------------------------------------------------------ what it makes
// the held block as a tap at the start would place it, moved to cell (0, 0, 0) (what build::strokeMoves moves), and
// its middle
void BuildTool::heldSource(Cells& src, D3& mid) const { sourceOf(held(), src, mid); }

// the stroke's moves done again by the repeats (spot i of the stroke at moves i, i + spots, i + 2 spots...)
bool BuildTool::repeated(std::vector<build::Move>& mv, size_t cap, std::string& why) const {
  if (!repeating() || mv.empty()) return true;
  const size_t n = repeatCount();
  if (n > cap || mv.size() * n > cap) {
    why = "too many copies (" + std::to_string(cap) + " blocks at most)";
    return false;
  }
  mv = build::expand(repeats, std::move(mv));
  return true;
}

bool BuildTool::workOut(bool withLive, size_t cap, Cells& out, std::string& why, size_t& blocks) const {
  out.clear();
  blocks = 0;
  build::Stroke st = stroke(withLive);
  if (st.pts.empty()) return false;
  if (breaking_ && !carving()) {
    std::vector<ivec3> cells0, cells;
    if (!build::strokeCells(st, cap, cells0, &why)) return false;
    if (repeating() && cells0.size() * repeatCount() > cap) {
      why = "too many copies (" + std::to_string(cap) + " blocks at most)";
      return false;
    }
    repeatCells(cells0, cells);
    for (ivec3 c : cells) {
      uint32_t s = g_.world->get(c);
      if (s && (!replaceable(g_.reg, s) || softPlant(g_.reg, s))) out.push_back({c, s});
    }
    blocks = out.size();
    return true;
  }
  Cells src;
  D3 mid;
  heldSource(src, mid);
  if (src.empty()) {
    why = breaking_ ? "Hold a block to carve with" : "Hold a block to build with";
    return false;
  }
  std::vector<build::Move> mv;
  if (!build::strokeMoves(st, mid, cap, mv, &why)) return false;
  const size_t spots = mv.size();
  if (!repeated(mv, cap, why)) return false;
  if (breaking_) build::stamp(g_.reg, src, mv, build::How::Exact, out);  // (Carve: the cutters, where they cut)
  else stampSpots(mv, spots, out);  // (Random: each spot's own block)
  blocks = mv.size();
  return true;
}

// ------------------------------------------------------------------ carving
void BuildTool::cutters(const Cells& src, const std::vector<build::Move>& mv, std::vector<build::Cut>& out) const {
  std::vector<build::Cut> base;
  for (auto& e : src) {
    const BlockState& st = g_.reg.state(e.second);
    for (int i = 0; i < st.n; i++) {
      build::Cut c;
      if (!build::layerCut(g_.reg, st.l[i], e.first, c)) continue;
      bool dup = false;
      for (const build::Cut& b : base) {
        bool same = b.kind == c.kind && b.model == c.model && length(b.t - c.t) < 1e-9;
        for (int r = 0; r < 3 && same; r++)
          for (int k = 0; k < 3 && same; k++) same = std::fabs(b.m[r][k] - c.m[r][k]) < 1e-9;
        dup = dup || same;
      }
      if (!dup) base.push_back(c);
    }
  }
  for (const build::Move& m : mv)
    for (const build::Cut& b : base) out.push_back(build::movedCut(b, m));
}

bool BuildTool::carveCells(const std::vector<build::Cut>& cuts, size_t cap, Cells& out, std::string& why) const {
  const Registry& creg = g_.reg;
  Registry& reg = g_.reg;
  std::unordered_map<ivec3, uint32_t, IVec3Hash> now;
  std::vector<ivec3> order;
  auto get = [&](ivec3 c) -> uint32_t {
    auto it = now.find(c);
    if (it != now.end()) return it->second;
    const uint32_t s = g_.world->get(c);
    return s && replaceable(creg, s) && !softPlant(creg, s) ? 0u : s;  // (water and the like stay)
  };
  const ivec3 lo(INT_MIN / 2, INT_MIN / 2, INT_MIN / 2), hi(INT_MAX / 2, INT_MAX / 2, INT_MAX / 2);
  Cells res;
  std::string say;
  for (const build::Cut& c : cuts) {
    std::string w;
    if (!build::carveWorld(reg, get, c, lo, hi, cap, res, &w)) {
      why = w;
      return false;
    }
    if (res.empty() && !w.empty()) say = w;
    for (auto& e : res) {
      auto ins = now.emplace(e.first, e.second);
      if (ins.second) order.push_back(e.first);
      else ins.first->second = e.second;
    }
    if (order.size() > cap) {
      why = "That would change more than " + std::to_string(cap) + " blocks";
      return false;
    }
  }
  out.clear();
  for (ivec3 c : order) out.push_back({c, now[c]});
  if (out.empty()) why = say;
  return true;
}

bool BuildTool::exactSolid(build::Cut& solid, build::Cut& hole, bool& hollow) const {
  if (!opts.smooth || carving() || pts_.empty()) return false;
  if (!build::strokeSolid(stroke(false), solid, hole, hollow)) return false;
  return !(breaking_ && hollow);
}

// the held block at every spot of its lattice (from the start) that can reach the solid, each trimmed to it (and the
// hole taken out)
bool BuildTool::smoothPlace(const build::Cut& solid0, const build::Cut& hole0, bool hollow, Cells& out, std::string& why) const {
  Registry& reg = g_.reg;
  out.clear();
  Cells src;
  D3 mid;
  heldSource(src, mid);
  if (src.empty()) {
    why = "Hold a block to build with";
    return false;
  }
  build::Cut solid = solid0, hole = hole0;
  solid.keep = true;
  hole.keep = false;
  build::cutSteps(solid);
  build::cutSteps(hole);
  ivec3 lo, hi;
  build::cutCells(reg, solid, lo, hi);
  ivec3 slo(INT_MAX, INT_MAX, INT_MAX), shi(INT_MIN, INT_MIN, INT_MIN);
  for (auto& e : src)
    for (int k = 0; k < 3; k++) slo[k] = std::min(slo[k], e.first[k]), shi[k] = std::max(shi[k], e.first[k]);
  const double k = std::max(1, g_.pad.size) / 16.0;
  const D3 o(pts_[0]);
  int a[3], b[3];
  int64_t n = 1;
  for (int i = 0; i < 3; i++) {
    a[i] = (int)std::ceil((lo[i] - shi[i] - 1 - o[i]) / k - 1e-9);
    b[i] = (int)std::floor((hi[i] - slo[i] + 1 - o[i]) / k + 1e-9);
    n *= std::max(0, b[i] - a[i] + 1);
  }
  if (n > kSpotsMax) {
    why = "too big to work out";
    return false;
  }
  std::vector<build::Move> mv;
  mv.reserve((size_t)n);
  for (int z = a[2]; z <= b[2]; z++)
    for (int y = a[1]; y <= b[1]; y++)
      for (int x = a[0]; x <= b[0]; x++) {
        build::Move m;
        m.shift = o + D3(x, y, z) * k;
        mv.push_back(m);
      }
  Cells all;
  build::stamp(reg, src, mv, build::How::Exact, all);
  std::string say;
  for (auto& e : all) {
    uint32_t s = e.second, ns = s;
    if (build::carveState(reg, s, e.first, solid, ns, &say)) s = ns;
    if (s && hollow && build::carveState(reg, s, e.first, hole, ns, &say)) s = ns;
    if (!s) continue;
    if (out.size() >= kActionCap) {
      why = "more than " + std::to_string(kActionCap) + " blocks";
      out.clear();
      return false;
    }
    out.push_back({e.first, s});
  }
  if (out.empty()) why = say;
  return true;
}

// Carve with a shape: the held block's cutter at every spot of the stroke
bool BuildTool::carveStroke(Cells& out, std::string& why, size_t& blocks) const {
  out.clear();
  blocks = 0;
  build::Stroke st = stroke(false);
  if (st.pts.empty()) return false;
  Cells src;
  D3 mid;
  heldSource(src, mid);
  if (src.empty()) {
    why = "Hold a block to carve with";
    return false;
  }
  std::vector<build::Move> mv;
  if (!build::strokeMoves(st, mid, kActionCap, mv, &why)) return false;
  if (!repeated(mv, kActionCap, why)) return false;
  std::vector<build::Cut> cuts;
  cutters(src, mv, cuts);
  if (cuts.empty()) {
    why = "That block has no shape to carve with";
    return false;
  }
  blocks = mv.size();
  return carveCells(cuts, kActionCap, out, why);
}

bool BuildTool::carveAt(vec3 o, vec3 dir) {
  Game& g = g_;
  if (!g.ready || !g.world) return false;
  dir = normalize(dir);
  const uint32_t item = held();
  if (!item) {
    report("Hold a block to carve with");
    return false;
  }
  RayHit h = g.world->raycast(o, dir, g_.reach());
  // a loose or carried body nearer than the world: carved in its own space (the host carves it: it is everyone's)
  BodyHit bh = g.bodies.raycast(o, dir, h.hit ? h.t : g_.reach());
  if (bh.hit && (!h.hit || bh.t < h.t)) {
    RayHit as;
    as.hit = true;
    as.face = bh.face;
    as.point = bh.point;
    as.cell = bh.cell;
    as.boundaryFace = true;
    BodyHit at = bh;
    uint32_t cutter = 0;
    for (auto& pc : g.placement(item, as, bh.cell))
      if (pc.n) {
        cutter = g.reg.internLayers(pc.l, pc.n);
        at.cell = pc.cell;
        break;
      }
    const bool done = cutter && g.bodies.carve(at, cutter);
    report(done ? "Carved it" : "Nothing to carve there", !done);
    return done;
  }
  if (!h.hit) {
    report("Aim at a block to carve", false);
    return false;
  }
  Cells src;
  for (auto& pc : g.placement(item, h, h.cell))
    if (pc.n) src.push_back({pc.cell, g.reg.internLayers(pc.l, pc.n)});
  std::vector<build::Cut> cuts;
  if (repeatCount() > kActionCap) {
    report("Too many copies");
    return false;
  }
  cutters(src, repeatMoves(), cuts);
  if (cuts.empty()) {
    report("That block has no shape to carve with");
    return false;
  }
  Cells cells;
  std::string why;
  if (!carveCells(cuts, kActionCap, cells, why)) {
    report(why);
    return false;
  }
  Cells sets;
  for (auto& e : cells) {
    if (!e.second && g_mods && !g_mods->lua.breakBlock(e.first, g.world->get(e.first))) continue;
    sets.push_back(e);
  }
  if (!allowed(sets, repeatCount())) return false;
  size_t n = 0;
  {
    Game::HandScope hand(g);
    const uint32_t old = sets.empty() ? 0 : g.world->get(sets[0].first);
    breaking_ = true;
    n = g.buildEdit(sets, label());
    breaking_ = false;
    if (n && g.simulate && g.cmds) g.cmds->event("break", 0, sets[0].first, old, "");
  }
  lastCount = n;
  report(n ? "Carved " + std::to_string(n) + (n == 1 ? " block" : " blocks") : (why.empty() ? "Nothing to carve there" : why), n == 0);
  return n > 0;
}

bool BuildTool::commit() {
  Game& g = g_;
  if (!breaking_) {  // a framed builder (an arch, column or moulding builder at an angle): spot by spot, as taps
    auto ps = g.placement(held(), hitA_, pts_[0]);
    for (auto& pc : ps)
      if (pc.n) {
        if (framedKind(g.reg, pc.l[0]) == Twin::Framed) return commitFramed();
        break;
      }
  }
  Cells cells;
  std::string why;
  size_t blocks = 0;
  // carving (Carve, or a Smooth round shape): the cells it changes and their new states
  build::Cut solid, hole;
  bool hollow = false;
  const bool carved = (breaking_ && carving()) || exactSolid(solid, hole, hollow);
  bool ok;
  if (carved && !(breaking_ && carving()) && repeatCount() > 1024) {
    report("Too many copies of a round shape (1024 at most)");
    cancel();
    return false;
  }
  if (breaking_ && carving()) ok = carveStroke(cells, why, blocks);
  else if (carved && breaking_) {  // (the round solid cut out, and at every repeat)
    std::vector<build::Cut> cuts;
    for (const build::Move& m : repeatMoves()) cuts.push_back(m.identity() ? solid : build::movedCut(solid, m));
    ok = carveCells(cuts, kActionCap, cells, why);
  } else if (carved) {
    ok = smoothPlace(solid, hole, hollow, cells, why);
    if (ok && repeating() && !cells.empty()) {  // (its trimmed blocks, at every repeat)
      Cells all;
      build::stamp(g.reg, cells, repeatMoves(), build::How::Exact, all);
      if (all.size() > kActionCap) {
        ok = false;
        why = "more than " + std::to_string(kActionCap) + " blocks";
      }
      cells = std::move(all);
    }
  } else ok = workOut(false, kActionCap, cells, why, blocks);
  if (carved && !(breaking_ && carving())) blocks = cells.size();
  if (!ok || (carved && cells.empty())) {
    report(why.empty() ? (breaking_ ? "Nothing to break there" : "Nothing to build there") : why);
    cancel();
    return false;
  }
  Cells sets;
  sets.reserve(cells.size());
  AABB pb = g.player.box();
  std::vector<AABB> boxes;
  size_t inYou = 0;
  const uint32_t old0 = breaking_ && carved ? g.world->get(cells[0].first) : 0;
  for (auto& e : cells) {
    if (breaking_ && carved) {
      if (!e.second && g_mods && !g_mods->lua.breakBlock(e.first, g.world->get(e.first))) continue;
      sets.push_back(e);
      continue;
    }
    if (breaking_) {
      if (g_mods && !g_mods->lua.breakBlock(e.first, e.second)) continue;
      sets.push_back({e.first, 0});
      continue;
    }
    if (!replaceable(g.reg, g.world->get(e.first))) continue;  // (what is there stays)
    uint32_t s = g.pad.fixed ? g.reg.withFixed(e.second, true) : e.second;
    boxes.clear();
    cellCollision(g.reg, s, e.first.f(), boxes);
    bool inside = false;
    for (auto& b : boxes) inside = inside || b.overlaps(pb);
    if (inside) {
      inYou++;
      continue;
    }
    if (g_mods && !g_mods->lua.place(e.first, s)) continue;
    sets.push_back({e.first, s});
  }
  if (!allowed(sets, repeatCount())) {
    cancel();
    return false;
  }
  size_t n = 0;
  {
    Game::HandScope hand(g);
    n = g.buildEdit(sets, label());
    // blocks that build themselves (arch, column and moulding builders, ladders) build at every spot
    const BlockState& is = g.reg.state(held());
    if (!breaking_ && is.n && n) {
      const ModelDef& m = g.reg.model(is.l[0].model);
      const bool arch = m.archPart == (uint8_t)ArchPart::Builder, col = m.colPart == (uint8_t)ColPart::Builder,
                 prof = m.profPart == (uint8_t)ProfPart::Builder, ladder = ladderLayer(g.reg, is.l[0]);
      if (arch || col || prof || ladder) {
        size_t k = 0;
        for (auto& e : sets) {
          if (++k > 1024) break;
          if (arch) g.buildArches(e.first);
          if (col) g.buildColumns(e.first);
          if (prof) g.buildProfiles(e.first);
          if (ladder) g.buildLadders(e.first);
        }
      }
    }
    if (n && g.simulate && g.cmds)
      g.cmds->event(breaking_ ? "break" : "place", 0, sets[0].first, breaking_ ? (carved ? old0 : cells[0].second) : sets[0].second, "");
  }
  lastCount = n;
  if (!breaking_ && randomOn && n) randomSeed_ = (randomSeed_ ^ 0x2545F4914F6CDD1Dull) * 0x9E3779B97F4A7C15ull + 1;  // (the next differs)
  // blocks, not cells: a turned block's pieces cross several cells (when some cells were left out, the blocks in
  // the same share)
  size_t nb = breaking_ || cells.empty() ? n : n == cells.size() ? blocks : std::max<size_t>(1, (blocks * n + cells.size() / 2) / cells.size());
  if (!n) nb = 0;
  std::string s = build::shapeName(shape);
  if (!n) s += breaking_ ? ": nothing to break there" : ": no room there";
  else s += (breaking_ ? (carving() ? ": carved " : ": broke ") : ": ") + std::to_string(nb) + (nb == 1 ? " block" : " blocks");
  if (inYou) s += " (" + std::to_string(inYou) + " left out where you stand)";
  report(s);
  cancel();
  return n > 0;
}

bool BuildTool::commitFramed() {
  Game& g = g_;
  build::Stroke st = stroke(false);
  st.o.smooth = false;
  std::vector<build::Move> mv;
  std::string why;
  const D3 mid(0.5, 0.5, 0.5);
  if (!build::strokeMoves(st, mid, kFramedCap, mv, &why) || !repeated(mv, kFramedCap, why)) {
    report(why.empty() ? "Nothing to build there" : why);
    cancel();
    return false;
  }
  const ivec3 a = pts_[0];
  if (g.buildSurvival) {  // (its spots, a cell each: the group each builds stays near it)
    Cells spots;
    for (const build::Move& m : mv) spots.push_back({floorv(m.apply(mid)), held()});
    if (!allowed(spots, repeatCount())) {
      cancel();
      return false;
    }
  }
  size_t placed = 0;
  {
    Game::HandScope hand(g);
    g.hand_.label = label();
    for (const build::Move& m : mv) {
      const ivec3 t = floorv(m.apply(mid));
      if (!replaceable(g.reg, g.world->get(t))) continue;
      RayHit wh = hitA_;
      const ivec3 off = t - a;
      wh.cell = wh.cell + off;
      wh.point = wh.point + off.f();
      Layer l;
      bool got = false;
      for (auto& pc : g.placement(held(), wh, t))
        if (pc.n) {
          l = pc.l[0];
          got = true;
          break;
        }
      if (got && g.placeFramed(l, t, wh, dirA_)) placed++;
    }
  }
  lastCount = placed;
  report(std::string(build::shapeName(shape)) + ": " + std::to_string(placed) + " built");
  cancel();
  return placed > 0;
}

// ------------------------------------------------------------------ Face
bool BuildTool::faceRegion(vec3 o, vec3 dir, build::FaceRegion& r, std::vector<ivec3>& part, RayHit& h) const {
  h = g_.world->raycast(o, normalize(dir), g_.reach());
  if (!h.hit) return false;
  const Registry& reg = g_.reg;
  const World& w = *g_.world;
  auto solid = [&](ivec3 c) {
    uint32_t s = w.get(c);
    return s != 0 && !replaceable(reg, s);
  };
  if (!build::findFace(solid, h.cell, h.face, face.diagonal, kFaceCap, r)) return false;
  part = build::facePart(r, face.part, face.diagonal);
  return !part.empty();
}

bool BuildTool::faceAction(vec3 o, vec3 dir, bool place) {
  Game& g = g_;
  dir = normalize(dir);
  build::FaceRegion r;
  std::vector<ivec3> part;
  RayHit h;
  if (!faceRegion(o, dir, r, part, h)) {
    report("Aim at a face", false);
    return false;
  }
  const uint32_t item = held();
  if (place && !face.copy && !item) {
    report("Hold a block, or switch on Copy surface");
    return false;
  }
  Cells sets;
  size_t inYou = 0;
  if (place) {
    build::Push p = build::pushOut(r, part, face.depth);
    AABB pb = g.player.box();
    std::vector<AABB> boxes;
    for (size_t i = 0; i < p.cells.size(); i++) {
      const ivec3 c = p.cells[i];
      if (!face.overwrite && !replaceable(g.reg, g.world->get(c))) continue;
      uint32_t s;
      if (face.copy) s = g.world->get(p.from[i]);
      else {
        RayHit hh = h;  // (as a tap on the face's own cell below it would place it)
        hh.cell = c - r.n;
        hh.face = r.face;
        hh.point = hh.point + (hh.cell - h.cell).f();
        s = g.orientedState(item, hh, dir, c);
      }
      if (!s) continue;
      if (g.pad.fixed) s = g.reg.withFixed(s, true);
      boxes.clear();
      cellCollision(g.reg, s, c.f(), boxes);
      bool inside = false;
      for (auto& b : boxes) inside = inside || b.overlaps(pb);
      if (inside) {
        inYou++;
        continue;
      }
      if (g_mods && !g_mods->lua.place(c, s)) continue;
      sets.push_back({c, s});
    }
    if (repeating() && !sets.empty()) {  // (pushed again at every repeat, as far as there is room)
      if (sets.size() * repeatCount() > kActionCap) {
        report("Too many copies");
        return false;
      }
      std::vector<build::Move> mv = repeatMoves();
      mv.erase(mv.begin());
      Cells more;
      build::stamp(g.reg, sets, mv, build::How::Exact, more);
      std::unordered_set<ivec3, IVec3Hash> mine;
      for (auto& e : sets) mine.insert(e.first);
      for (auto& e : more) {
        if (mine.count(e.first) || (!face.overwrite && !replaceable(g.reg, g.world->get(e.first)))) continue;
        boxes.clear();
        cellCollision(g.reg, e.second, e.first.f(), boxes);
        bool inside = false;
        for (auto& bx : boxes) inside = inside || bx.overlaps(pb);
        if (inside) {
          inYou++;
          continue;
        }
        if (g_mods && !g_mods->lua.place(e.first, e.second)) continue;
        sets.push_back(e);
      }
    }
  } else {
    std::vector<ivec3> pulled;
    repeatCells(build::pullIn(r, part, face.depth), pulled);
    for (ivec3 c : pulled) {
      uint32_t cur = g.world->get(c);
      if (!cur || (replaceable(g.reg, cur) && !softPlant(g.reg, cur))) continue;
      if (g_mods && !g_mods->lua.breakBlock(c, cur)) continue;
      sets.push_back({c, 0});
    }
  }
  if (!allowed(sets, repeatCount())) return false;
  const size_t n = g.buildEdit(sets, place ? "push face" : "pull face");
  lastCount = n;
  std::string s = std::string(place ? "Pushed " : "Pulled ") + std::to_string(n) + (n == 1 ? " block" : " blocks");
  if (!n) s = place ? "No room to push out" : "Nothing to pull in";
  if (inYou) s += " (" + std::to_string(inYou) + " left out where you stand)";
  report(s, false);
  ghostKey_ = 0;
  return n > 0;
}

// ------------------------------------------------------------------ PC
bool BuildTool::mouse(bool lc, bool rc, bool l, bool r) {
  if (picking()) {  // (a repeat's points: a click sets one where the crosshair aims)
    if ((lc || rc) && g_.ready && g_.world) pickAt(g_.player.eye(), g_.cam.forward());
    return true;
  }
  if (selectMode()) return selMouse(lc, rc, l, r);
  if (!active()) return false;
  const vec3 o = g_.player.eye(), d = g_.cam.forward();
  const double now = g_.sessionTime;
  if (shape == Shape::Single) {  // (Carve: the left button carves, held again and again; the right places as ever)
    if (!lc && !l) return false;
    if (lc) {
      carveAt(o, d);
      faceNext_ = now + kFaceFirst;
    } else if (now >= faceNext_) {
      carveAt(o, d);
      faceNext_ = now + kCarveRepeat;
    }
    return true;
  }
  if (shape == Shape::Face) {
    if (lc || rc) {
      faceAction(o, d, rc);
      faceNext_ = now + kFaceFirst;
    } else if ((l || r) && now >= faceNext_) {
      faceAction(o, d, r && !l);
      faceNext_ = now + kFaceRepeat;
    }
    return true;
  }
  if (!drawing()) {
    if (rc || lc) startAt(o, d, rc);
    return true;
  }
  // the button that started it sets the next point (the last builds); the other drops the shape
  const bool mine = breaking_ ? lc : rc, other = breaking_ ? rc : lc;
  if (other) {
    cancel();
    report("Dropped", false);
    return true;
  }
  if (mine) {
    ivec3 c;
    if (hasLive_) c = live_;
    else if (!pick(o, d, (int)pts_.size(), c, !breaking_)) {
      report("Aim where the next point goes", false);
      return true;
    }
    pts_.push_back(c);
    nearer_ = 0;
    if ((int)pts_.size() >= need()) commit();
  }
  return true;
}

bool BuildTool::wheel(float dy, bool ctrl) {
  if (selectMode()) return g_.pcControls && selWheel(dy, ctrl);
  if (!active() || !g_.pcControls) return false;
  const int s = dy > 0 ? 1 : dy < 0 ? -1 : 0;
  if (!s) return false;
  if (ctrl) {  // Ctrl+wheel: Face's depth, a hollow shape's thickness
    if (shape == Shape::Face) {
      face.depth = std::clamp(face.depth + s, 1, 16);
      report("Depth " + std::to_string(face.depth));
      return true;
    }
    if (opts.fill == Fill::Hollow) {
      opts.thick = std::clamp(opts.thick + s, 1, 5);
      report("Thickness " + std::to_string(opts.thick));
      return true;
    }
    return false;
  }
  if (!drawing()) return false;
  nearer_ += s;
  return true;
}

bool BuildTool::keyDown(int key, bool repeat) {
  Game& g = g_;
  if (!g.ready || !g.pcControls || g.creative->open || g.padMenu) return false;
  if (key == SDLK_LALT) {
    if (!repeat && !wheelOpen_) {
      openWheel(true);
      wheelHeldAlt_ = true;
      altDownAt_ = g.sessionTime;
    }
    return true;
  }
  if (picking() && (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
    if (!repeat && !endPick()) report("Aim at " + std::to_string(std::max(1, pickNeed() - (int)pickPoints().size())) + " more", false);
    return true;
  }
  if (selectMode()) return selKey(key, repeat);
  if (!active() || !drawing()) return false;
  if (key == SDLK_X) {
    if (!repeat) {
      extra_.push_back(hasLive_ ? live_ : pts_.back());
      report("Extra point " + std::to_string(extra_.size()), false);
    }
    return true;
  }
  if (key == SDLK_C) {
    if (!repeat) extra_.clear();
    return true;
  }
  return false;
}

void BuildTool::keyUp(int key) {
  if (key != SDLK_LALT || !wheelHeldAlt_) return;
  wheelHeldAlt_ = false;
  if (g_.sessionTime - altDownAt_ < kAltTap) {  // a tap: Single and the last shape
    openWheel(false);
    if (selectMode()) return;
    setShape(shape == Shape::Single ? lastShape : Shape::Single);
    report(build::shapeName(shape));
    return;
  }
  const int pickIt = wheelHover_;
  openWheel(false);
  if (pickIt >= 0 && !selectMode()) setShape((Shape)pickIt);  // (Select's wheel has no shapes)
}

// ------------------------------------------------------------------ phone
bool BuildTool::pointer(Pointer& p, vec3 dir) {
  if (g_.pcControls) return false;
  if (picking()) {  // (a repeat's points: a tap sets one; drags look around)
    if (p.released && !p.moved) pickAt(g_.player.eye(), dir);
    return !p.moved;
  }
  if (selectMode()) return selPointer(p, dir);
  if (!active()) return false;
  const vec3 eye = g_.player.eye();
  const bool place = g_.mode == ToolMode::Place;
  if (shape == Shape::Single) {  // (Carve, in Break: a tap carves; drags look around)
    if (p.released && !p.moved) {
      carveAt(eye, dir);
      return true;
    }
    return false;
  }
  if (shape == Shape::Face) {  // a tap pushes (Place) or pulls (Break) the face tapped; drags look around
    if (p.released && !p.moved) {
      faceAction(eye, dir, place);
      return true;
    }
    return false;
  }
  if (holdPtr_ == p.id) {  // the finger drawing (held, then dragged): its end follows it, letting go sets it
    hasLive_ = pick(eye, dir, (int)pts_.size(), live_, !breaking_);
    if (p.released) {
      holdPtr_ = -1;
      if (hasLive_ && (int)pts_.size() < need()) pts_.push_back(live_);
      fillPending();
    }
    return true;
  }
  if (p.released) {
    if (p.moved) return false;
    if (!drawing()) {
      startAt(eye, dir, place);
      return true;
    }
    pointAlong(eye, dir, !breaking_);
    return true;
  }
  if (!p.moved && !drawing() && holdPtr_ < 0 && nowSeconds() - p.startTime >= kHold) {  // held still: a shape starts
    startAt(eye, dir, place);
    if (drawing()) {
      holdPtr_ = p.id;
      hasLive_ = false;
    }
    return true;
  }
  return holdPtr_ >= 0;  // (another finger while one draws: not a look around)
}

ivec3* BuildTool::handlePoint(int k) {
  if (k >= 100) return k - 100 < (int)extra_.size() ? &extra_[k - 100] : nullptr;
  return k >= 0 && k < (int)pts_.size() ? &pts_[k] : nullptr;
}

// a handle dragged along a ray: points and extra points slide on their level; the height point (a 3-point shape's
// third) moves up and down over the end (a Wall's leans), and moving the end takes the height point with it
bool BuildTool::moveHandle(int k, vec3 dir) {
  ivec3* p = handlePoint(k);
  if (!p) return false;
  const vec3 o = g_.player.eye();
  dir = normalize(dir);
  ivec3 c;
  if (k == 2 && need() == 3) {
    if (!pick(o, dir, 2, c, !breaking_)) return false;
  } else {
    if (std::fabs(dir.y) < 1e-4f) return false;
    float t = (p->y + 0.5f - o.y) / dir.y;
    if (t <= 0 || t > g_.reach() * 2) return false;
    vec3 q = o + dir * t;
    c = ivec3((int)std::floor(q.x), p->y, (int)std::floor(q.z));
  }
  if (c == *p) return false;
  if (k == 1 && need() == 3 && pts_.size() == 3) pts_[2] = pts_[2] + (c - *p);
  *p = c;
  return true;
}

// ------------------------------------------------------------------ each frame
void BuildTool::update() {
  Game& g = g_;
  if (selectMode()) {  // (a shape being drawn when Select came: dropped)
    if (drawing()) cancel();
    ghostKey_ = 0;
    updateSelect();
    return;
  }
  if (fl_.on) dropFloat();  // (left Select: its floating copy and live corner go)
  selLive_ = false;
  drag_ = -1;
  if (drawing() && (!active() || (!g.pcControls && breaking_ != (g.mode == ToolMode::Break)))) cancel();
  if (!active()) {
    ghost_.clear();
    ghostOver_ = false;
    return;
  }
  const vec3 eye = g.player.eye(), fwd = g.cam.forward();
  if (g.pcControls) {
    hasLive_ = false;
    if (drawing() && !pending_ && g.wantsMouseCapture()) hasLive_ = pick(eye, fwd, (int)pts_.size(), live_, !breaking_);
  }
  // the ghost's key: everything it is worked out from
  uint64_t key = 1469598103934665603ull;
  auto add = [&](uint64_t v) { key = (key ^ v) * 1099511628211ull; };
  auto addv = [&](ivec3 v) { add((uint32_t)v.x); add((uint32_t)v.y); add((uint32_t)v.z); };
  add((uint64_t)shape + 1);
  add(g.buildSurvival);  // (survival: how far it is from the eye counts)
  if (g.buildSurvival) addv(ivec3((int)std::floor(eye.x * 2), (int)std::floor(eye.y * 2), (int)std::floor(eye.z * 2)));
  add(carve); add(opts.smooth); add((uint64_t)opts.fill); add(opts.thick); add(opts.equal); add(bitsOf(opts.cut)); add(opts.sides);
  add(bitsOf(opts.top)); add(opts.star);
  add(repeating());
  if (repeating()) {
    auto addd = [&](D3 v) { add(bitsOf(v.x)); add(bitsOf(v.y)); add(bitsOf(v.z)); };
    for (const build::Repeat& rp : repeats) {
      add((uint64_t)rp.kind + 1); add((uint64_t)rp.planes); add((uint64_t)rp.count); add(rp.follow);
      addd(rp.point);
      for (const D3& n : rp.normal) addd(n);
      for (auto& row : rp.step.R)
        for (double v : row) add(bitsOf(v));
      add(bitsOf(rp.step.size)); addd(rp.step.pivot); addd(rp.step.shift);
      add(rp.path.size());
      for (const D3& q : rp.path) addd(q);
    }
  }
  add(randomOn);
  if (randomOn) {
    add(randomInTurn); add(randomSlots); add(randomSeed_);
    for (uint32_t h : g.hotbar) add(h);
  }
  add(breaking_); add(pending_); add(pts_.size()); add(extra_.size());
  for (ivec3 p : pts_) addv(p);
  for (ivec3 p : extra_) addv(p);
  add(hasLive_);
  if (hasLive_) addv(live_);
  add(held());
  for (auto& row : g.pad.R)
    for (float v : row) add(bitsOf(v));
  add(g.pad.mirror); add(g.pad.size); add(g.pad.off[0]); add(g.pad.off[1]); add(g.pad.off[2]); add(g.pad.fixed);
  add((uint64_t)g.facingFace()); add(hitA_.face); add(bitsOf(g.handAt));
  RayHit fh;
  const bool faceAim = shape == Shape::Face && g.pcControls && g.wantsMouseCapture();
  if (faceAim) {
    fh = g.world->raycast(eye, fwd, g_.reach());
    add(fh.hit);
    addv(fh.cell);
    add(fh.face);
    add(face.depth); add((uint64_t)face.part); add(face.overwrite); add(face.copy); add(face.diagonal);
  }
  RayHit ch;
  const bool carveAim = shape == Shape::Single && carving() && g.pcControls && g.wantsMouseCapture();
  if (carveAim) {
    ch = g.world->raycast(eye, fwd, g_.reach());
    add(ch.hit);
    addv(ch.cell);
    add(ch.face);
  }
  if (key == ghostKey_) return;
  ghostKey_ = key;
  ghost_.clear();
  ghostOk_ = false;
  ghostCut_ = false;
  ghostOver_ = false;
  ghostWhy_.clear();
  ghostBlocks_ = 0;
  Cells all;
  D3 near(eye);
  if (faceAim) {  // what a push would fill
    build::FaceRegion r;
    std::vector<ivec3> part;
    RayHit h;
    if (fh.hit && faceRegion(eye, fwd, r, part, h)) {
      build::Push p = build::pushOut(r, part, face.depth);
      const uint32_t item = held();
      for (size_t i = 0; i < p.cells.size(); i++) {
        if (!face.overwrite && !replaceable(g.reg, g.world->get(p.cells[i]))) continue;
        uint32_t s = face.copy ? g.world->get(p.from[i]) : item;
        if (s) all.push_back({p.cells[i], s});
      }
      ghostOk_ = true;
      ghostBlocks_ = all.size();
    }
  } else if (carveAim) {  // (Carve: the held block sunk into what is aimed at)
    if (ch.hit && held())
      for (auto& pc : g.placement(held(), ch, ch.cell))
        if (pc.n) all.push_back({pc.cell, g.reg.internLayers(pc.l, pc.n)});
    ghostOk_ = !all.empty();
    ghostBlocks_ = ghostOk_ ? 1 : 0;
  } else if (drawing()) {
    ghostOk_ = workOut(true, kGhostCap, all, ghostWhy_, ghostBlocks_);
    near = D3(hasLive_ ? live_ : pts_.back());
  }
  if (g.buildSurvival && drawing() && (ghostOk_ || all.empty())) {  // (past a limit: why, and the crossed look)
    Cells pts = all;
    if (pts.empty()) {  // (too big to work out: its points say how big)
      for (ivec3 p : pts_) pts.push_back({p, 1});
      for (ivec3 p : extra_) pts.push_back({p, 1});
      if (hasLive_) pts.push_back({live_, 1});
    }
    const std::string why = limitWhy(pts, repeatCount());
    if (!why.empty()) {
      ghostOver_ = true;
      ghostOk_ = false;
      ghostWhy_ = why;
    }
  } else if (g.buildSurvival && !all.empty() && (faceAim || carveAim)) {
    const std::string why = limitWhy(all, repeatCount());
    if (!why.empty()) {
      ghostOver_ = true;
      ghostOk_ = false;
      ghostWhy_ = why;
    }
  }
  if (all.empty() && !(drawing() && !ghostOk_)) return;
  // its bounds (when it is too big to work out while drawing: the points')
  ivec3 lo(INT_MAX, INT_MAX, INT_MAX), hi(INT_MIN, INT_MIN, INT_MIN);
  auto grow = [&](ivec3 c) {
    lo = ivec3(std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z));
    hi = ivec3(std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z));
  };
  for (auto& e : all) grow(e.first);
  if (all.empty()) {
    for (ivec3 p : pts_) grow(p);
    for (ivec3 p : extra_) grow(p);
    if (hasLive_) grow(live_);
    ghostCut_ = true;
  }
  ghostLo_ = lo;
  ghostHi_ = hi;
  if (all.size() > kGhostShow) {  // the nearest show; the outline shows the rest
    auto d2 = [&](ivec3 c) {
      D3 q = D3(c) - near;
      return q.x * q.x + q.y * q.y + q.z * q.z;
    };
    std::nth_element(all.begin(), all.begin() + kGhostShow, all.end(),
                     [&](const std::pair<ivec3, uint32_t>& a, const std::pair<ivec3, uint32_t>& b) { return d2(a.first) < d2(b.first); });
    all.resize(kGhostShow);
    ghostCut_ = true;
  }
  ghost_ = std::move(all);
}

bool BuildTool::ghostCells(uint8_t& look, ivec3& at, Cells& cells, bool& hasBox, ivec3& lo, ivec3& hi) const {
  if (selectMode()) return selGhost(look, at, cells, hasBox, lo, hi);
  if (!active() || (ghost_.empty() && !ghostCut_)) return false;
  const bool carveAim = shape == Shape::Single && carving();
  if (shape != Shape::Face && !drawing() && !carveAim) return false;
  look = (breaking_ && shape != Shape::Face) || carveAim ? 2 : 1;  // (Renderer::GhostLook: place, break)
  at = drawing() ? (hasLive_ ? live_ : pts_.back()) : ghost_.front().first;
  cells.clear();
  cells.reserve(ghost_.size());
  for (auto& e : ghost_) cells.push_back({e.first - at, e.second});
  hasBox = ghostCut_ || ghostOver_;
  lo = ghostLo_;
  hi = ghostHi_;
  return true;
}

bool BuildTool::toScreen(UI& ui, vec3 p, vec2& out) const {
  vec3 rel = p - g_.cam.pos;
  vec4 c = g_.cam.viewProj * vec4(rel.x, rel.y, rel.z, 1);
  if (c.w <= 0.1f) return false;
  out = vec2((c.x / c.w * 0.5f + 0.5f) * (float)ui.fw - ui.ox, (0.5f - c.y / c.w * 0.5f) * (float)ui.fh - ui.oy);
  return true;
}

// ------------------------------------------------------------------ drawing
void BuildTool::drawShapeIcon(UI& ui, Rect r, Shape s, Color c) const {
  auto& d = ui.d;
  const float cx = r.cx(), cy = r.cy(), k = std::min(r.w, r.h) * 0.42f, t = std::max(1.5f, ui.s * 0.9f);
  auto L = [&](float x0, float y0, float x1, float y1) { d.line(vec2(cx + x0 * k, cy + y0 * k), vec2(cx + x1 * k, cy + y1 * k), t, c); };
  switch (s) {
    case Shape::Single:
      L(-0.4f, -0.4f, 0.4f, -0.4f); L(0.4f, -0.4f, 0.4f, 0.4f); L(0.4f, 0.4f, -0.4f, 0.4f); L(-0.4f, 0.4f, -0.4f, -0.4f);
      break;
    case Shape::Line:
      L(-0.85f, 0.7f, 0.85f, -0.7f);
      d.circle(cx - 0.85f * k, cy + 0.7f * k, t * 1.6f, c, 12);
      d.circle(cx + 0.85f * k, cy - 0.7f * k, t * 1.6f, c, 12);
      break;
    case Shape::Wall:
      L(-0.9f, -0.7f, 0.9f, -0.7f); L(0.9f, -0.7f, 0.9f, 0.7f); L(0.9f, 0.7f, -0.9f, 0.7f); L(-0.9f, 0.7f, -0.9f, -0.7f);
      L(-0.9f, 0.0f, 0.9f, 0.0f); L(0.0f, -0.7f, 0.0f, 0.0f); L(-0.45f, 0.0f, -0.45f, 0.7f); L(0.45f, 0.0f, 0.45f, 0.7f);
      break;
    case Shape::Floor:
      L(-0.5f, -0.35f, 0.95f, -0.35f); L(0.95f, -0.35f, 0.5f, 0.35f); L(0.5f, 0.35f, -0.95f, 0.35f); L(-0.95f, 0.35f, -0.5f, -0.35f);
      break;
    case Shape::Box:
      L(-0.8f, -0.4f, 0.4f, -0.4f); L(0.4f, -0.4f, 0.4f, 0.8f); L(0.4f, 0.8f, -0.8f, 0.8f); L(-0.8f, 0.8f, -0.8f, -0.4f);
      L(-0.8f, -0.4f, -0.4f, -0.8f); L(0.4f, -0.4f, 0.8f, -0.8f); L(0.4f, 0.8f, 0.8f, 0.4f);
      L(-0.4f, -0.8f, 0.8f, -0.8f); L(0.8f, -0.8f, 0.8f, 0.4f);
      break;
    case Shape::Ball:
      d.ring(cx, cy, 0.85f * k, t, c, 32);
      for (int i = 0; i < 12; i++) {  // (its equator, seen a little from above)
        float a0 = 2 * PI * i / 12, a1 = 2 * PI * (i + 1) / 12;
        L(0.85f * std::cos(a0), 0.28f * std::sin(a0), 0.85f * std::cos(a1), 0.28f * std::sin(a1));
      }
      break;
    case Shape::Prism:
      for (int i = 0; i < 6; i++) {  // a hexagonal prism: its top, and its sides down
        float a0 = 2 * PI * i / 6, a1 = 2 * PI * (i + 1) / 6;
        L(0.8f * std::cos(a0), -0.5f + 0.3f * std::sin(a0), 0.8f * std::cos(a1), -0.5f + 0.3f * std::sin(a1));
      }
      L(-0.8f, -0.5f, -0.8f, 0.6f); L(0.8f, -0.5f, 0.8f, 0.6f); L(-0.8f, 0.6f, 0.0f, 0.85f); L(0.0f, 0.85f, 0.8f, 0.6f);
      break;
    case Shape::Circle:
      d.ring(cx, cy, 0.8f * k, t, c, 32);
      break;
    case Shape::Face:
      L(-0.8f, 0.2f, 0.8f, 0.2f); L(0.8f, 0.2f, 0.8f, 0.8f); L(0.8f, 0.8f, -0.8f, 0.8f); L(-0.8f, 0.8f, -0.8f, 0.2f);
      L(0.0f, 0.1f, 0.0f, -0.85f);
      d.triangle(vec2(cx, cy - 0.95f * k), vec2(cx - 0.35f * k, cy - 0.5f * k), vec2(cx + 0.35f * k, cy - 0.5f * k), c);
      break;
  }
}

void BuildTool::drawOptions(UI& ui, Rect r) {
  auto& d = ui.d;
  const float rh = ui.u(18), gap = ui.u(3), pad = ui.u(5);
  // its rows
  int rows = 1;
  const bool round = shape == Shape::Box || shape == Shape::Ball || shape == Shape::Prism || shape == Shape::Circle;
  if (shape == Shape::Face) rows += 5;
  else if (shape != Shape::Single) {
    rows += 3;  // smooth or stepped; fill; cells or carve
    if (opts.fill == Fill::Hollow) rows++;
    if (round) rows++;  // equal sides
    if (shape == Shape::Ball) rows++;
    if (shape == Shape::Prism) rows += 4;
  } else rows += 3;
  Rect panel{r.x, r.y, r.w, pad * 2 + rows * (rh + gap)};
  panel.y = std::max(r.y, r.cy() - panel.h * 0.5f);
  d.rect(panel, Color(0, 0, 0, 160));
  d.rectOutline(panel, std::max(1.0f, ui.s * 0.5f), kDim);
  float y = panel.y + pad;
  auto row = [&]() {
    Rect rr{panel.x + pad, y, panel.w - 2 * pad, rh};
    y += rh + gap;
    return rr;
  };
  auto seg = [&](Rect rr, const std::vector<std::string>& names, int cur, const char* idn) {
    int got = -1;
    float w = rr.w / names.size();
    for (size_t i = 0; i < names.size(); i++) {
      Rect b{rr.x + i * w, rr.y, w - ui.u(1), rr.h};
      if (toolButton(ui, ui.id(idn, (int)i), b, names[i], (int)i == cur, 0.45f)) got = (int)i;
    }
    return got;
  };
  auto stepper = [&](Rect rr, const std::string& text, const char* idn) {
    float bw = rr.h * 1.3f;
    int got = 0;
    if (toolButton(ui, ui.id(idn, 0), {rr.x, rr.y, bw, rr.h}, "-")) got = -1;
    if (toolButton(ui, ui.id(idn, 1), {rr.r() - bw, rr.y, bw, rr.h}, "+")) got = 1;
    ui.labelCentered({rr.x + bw, rr.y, rr.w - 2 * bw, rr.h}, text, kWhite, 0.45f);
    return got;
  };
  auto onOff = [&](Rect rr, const std::string& text, bool& v, const char* idn) {
    if (toolButton(ui, ui.id(idn), rr, text + (v ? ": on" : ": off"), v, 0.45f)) v = !v;
  };
  {
    Rect t = row();
    ui.labelCentered(t, build::shapeName(shape), kWhite, 0.6f);
  }
  auto cellsOrCarve = [&]() {  // (Break: whole cells, or carved with the held block's shape)
    int cv = seg(row(), {"Break: Cells", "Carve"}, carve ? 1 : 0, "bt_o_carve");
    if (cv >= 0) carve = cv == 1;
  };
  if (shape == Shape::Single) {
    cellsOrCarve();
    ui.paragraph(panel.x + pad, y, panel.w - 2 * pad,
                 carve ? "Break carves the held block's shape out of what you aim at, turned and sized by the pad."
                       : "One block, as a tap places it. Pick a shape to build many at once.",
                 kDim, 0.45f);
    return;
  }
  if (shape == Shape::Face) {
    if (int s = stepper(row(), "Depth " + std::to_string(face.depth), "bt_o_depth")) face.depth = std::clamp(face.depth + s, 1, 16);
    int part = seg(row(), {"All", "Edges", "Inside", "Border"}, (int)face.part, "bt_o_part");
    if (part >= 0) face.part = (build::FacePart)part;
    onOff(row(), "Overwrite", face.overwrite, "bt_o_over");
    onOff(row(), "Copy surface", face.copy, "bt_o_copy");
    onOff(row(), "Diagonal", face.diagonal, "bt_o_diag");
    return;
  }
  int sm = seg(row(), {"Smooth", "Stepped"}, opts.smooth ? 0 : 1, "bt_o_smooth");
  if (sm >= 0) opts.smooth = sm == 0;
  cellsOrCarve();
  if (round) {
    int f = seg(row(), {"Filled", "Hollow", "Frame"}, (int)opts.fill, "bt_o_fill");
    if (f >= 0) opts.fill = (Fill)f;
  } else {
    int f = seg(row(), {"Filled", "Frame"}, opts.fill == Fill::Frame ? 1 : 0, "bt_o_fill2");
    if (f >= 0) opts.fill = f ? Fill::Frame : Fill::Filled;
  }
  if (opts.fill == Fill::Hollow)
    if (int s = stepper(row(), "Thickness " + std::to_string(opts.thick), "bt_o_thick")) opts.thick = std::clamp(opts.thick + s, 1, 5);
  if (round) onOff(row(), "Equal sides", opts.equal, "bt_o_equal");
  if (shape == Shape::Ball) {
    int pc = (int)std::lround(opts.cut * 100);
    if (int s = stepper(row(), "Cut " + std::to_string(pc) + "%", "bt_o_cut")) opts.cut = std::clamp(pc + s * 10, 0, 90) / 100.0;
  }
  if (shape == Shape::Prism) {
    if (int s = stepper(row(), "Sides " + std::to_string(opts.sides), "bt_o_sides")) {
      const int steps[] = {3, 4, 5, 6, 8, 10, 12, 16, 24, 32, 64};
      int i = 0;
      while (i < 10 && steps[i] < opts.sides) i++;
      opts.sides = steps[std::clamp(i + (steps[i] == opts.sides ? s : (s > 0 ? 0 : -1)), 0, 10)];
    }
    int tp = (int)std::lround(opts.top * 100);
    if (int s = stepper(row(), "Top " + std::to_string(tp) + "%", "bt_o_top")) opts.top = std::clamp(tp + s * 10, 0, 100) / 100.0;
    onOff(row(), "Star", opts.star, "bt_o_star");
    int pre = seg(row(), {"Cylinder", "Cone", "Pyramid"}, -1, "bt_o_pre");
    if (pre == 0) { opts.sides = 64; opts.top = 1; opts.star = false; }
    if (pre == 1) { opts.sides = 64; opts.top = 0; opts.star = false; }
    if (pre == 2) { opts.sides = 4; opts.top = 0; opts.star = false; }
  }
}

void BuildTool::drawWheel(UI& ui, Rect padArea, bool touch) {
  auto& d = ui.d;
  const float W = (float)ui.sw, H = (float)ui.sh;
  // (on a phone the panels stay left of the pad, which stays where it is under the wheel)
  const float right = touch && padArea.w > 0 && padArea.x > W * 0.5f ? padArea.x - ui.u(6) : W - ui.u(8);
  d.rect(ui.full(), Color(0, 0, 0, 110));
  WidgetId bg = ui.id("bt_wheel_bg");
  ui.hit(bg, ui.full());
  if (Pointer* p = ui.owned(bg); p && p->released && !p->moved) {  // (a tap beside everything closes it)
    openWheel(false);
    return;
  }
  if (selectMode()) {  // Select's wheel: its actions and how a stamp lands in the middle, the repeats on the right
    wheelHover_ = -1;
    tag(ui, W * 0.5f, ui.u(8), "Select", 0.75f);
    const float rw = std::min(ui.u(150), W * 0.3f), rx = right - rw;
    if (rw > ui.u(60)) drawRepeats(ui, Rect{rx, ui.u(8), rw, H - ui.u(16)}, touch);
    const float x0 = ui.u(8), x1 = rw > ui.u(60) ? rx - ui.u(8) : W - ui.u(8);
    const float bw = std::min(ui.u(420), x1 - x0), bh = 3 * ui.u(26) + 2 * ui.u(2);
    const Rect bar{x0 + (x1 - x0 - bw) * 0.5f, H * 0.5f - bh * 0.5f, bw, bh};
    // (a dark backing as the right panel has: the selection's lines do not show through its buttons)
    const Rect back{bar.x - ui.u(4), bar.y - ui.u(4), bar.w + ui.u(8), bar.h + ui.u(8)};
    ui.d.rect(back, Color(0, 0, 0, 170));
    ui.d.rectOutline(back, std::max(1.0f, ui.s * 0.5f), kDim);
    drawSelectBar(ui, bar, false);
    return;
  }
  const float cx = W * 0.5f, cy = H * 0.5f;
  const float R = std::min(H * 0.32f, W * 0.2f);
  const float r = std::clamp(R * 0.3f, ui.u(14), ui.u(24));
  // (PC) the shape under the mouse: letting go of Alt over it picks it
  int hover = -1;
  if (!touch && ui.hasHover) {
    float best = r * 1.4f;
    for (int i = 0; i < build::kShapes; i++) {
      float a = -PI / 2 + 2 * PI * i / build::kShapes;
      float dx = ui.hoverX - (cx + R * std::cos(a)), dy = ui.hoverY - (cy + R * std::sin(a));
      float dd = std::sqrt(dx * dx + dy * dy);
      if (dd < best) {
        best = dd;
        hover = i;
      }
    }
  }
  wheelHover_ = hover;
  for (int i = 0; i < build::kShapes; i++) {
    float a = -PI / 2 + 2 * PI * i / build::kShapes;
    vec2 c(cx + R * std::cos(a), cy + R * std::sin(a));
    Rect hr{c.x - r, c.y - r, 2 * r, 2 * r};
    WidgetId id = ui.id("bt_wheel_item", i);
    ui.hit(id, hr);
    Pointer* p = ui.owned(id);
    const bool cur = (int)shape == i, hot = hover == i || p;
    d.circle(c.x, c.y, r, hot ? Color(255, 255, 255, 70) : Color(16, 16, 20, 210), 32);
    d.ring(c.x, c.y, r, cur ? std::max(2.0f, ui.s * 1.4f) : std::max(1.0f, ui.s * 0.6f), Color(255, 255, 255, cur || hot ? 240 : 110), 40);
    drawShapeIcon(ui, Rect{c.x - r * 0.6f, c.y - r * 0.6f, r * 1.2f, r * 1.2f}, (Shape)i, kWhite);
    tag(ui, c.x, c.y + r + ui.u(1), build::shapeName((Shape)i), 0.5f);
    if (p && p->released && hr.contains(p->x, p->y)) {
      setShape((Shape)i);
      if (touch) {
        openWheel(false);
        return;
      }
    }
  }
  // the middle: what is chosen
  d.circle(cx, cy, R * 0.42f, Color(0, 0, 0, 150), 40);
  ui.labelCentered({cx - R, cy - ui.u(12), 2 * R, ui.u(10)}, build::shapeName(shape), kWhite, 0.75f);
  std::string sub = shape == Shape::Single ? "one block" : shape == Shape::Face ? "push and pull" : opts.smooth ? "Smooth" : "Stepped";
  ui.labelCentered({cx - R, cy + ui.u(2), 2 * R, ui.u(10)}, sub, kDim, 0.5f);
  // left: its options
  const float lw = std::min(ui.u(150), cx - R - r - ui.u(18));
  if (lw > ui.u(60)) drawOptions(ui, Rect{cx - R - r - ui.u(10) - lw, ui.u(8), lw, H - ui.u(16)});
  // right: undo, redo, (phone) close; the repeats and Random
  const float rx = cx + R + r + ui.u(10), rw = std::min(ui.u(150), right - rx);
  if (rw > ui.u(60)) drawRepeats(ui, Rect{rx, ui.u(8), rw, H - ui.u(16)}, touch);
}

// The wheel's right panel: Undo and Redo, the repeats (one row each, the one chosen opened up: its settings), new
// ones, and Random from the hotbar
void BuildTool::drawRepeats(UI& ui, Rect r, bool touch) {
  using build::Repeat;
  auto& d = ui.d;
  const float rh = ui.u(16), gap = ui.u(2), pad = ui.u(4);
  auto rowsOf = [&](const Repeat& rp) {
    switch (rp.kind) {
      case Repeat::Mirror: return 3;
      case Repeat::Array: return rp.path.size() >= 2 ? 3 : 6;
      case Repeat::Radial: return 4;
    }
    return 0;
  };
  int rows = 1 + (int)repeats.size() + (repeats.empty() ? 0 : 1) + ((int)repeats.size() < kMaxRepeats ? 1 : 0) + 1;
  if (repSel_ >= 0 && repSel_ < (int)repeats.size()) rows += rowsOf(repeats[repSel_]);
  if (randomOn) rows += 2;
  rows += 1 + (powersOpen_ ? (touch ? 3 : 2) + (g_.powers.air ? 1 : 0) + (g_.buildSurvival ? 2 : 0) : 0);  // (Powers)
  if (!touch) rows++;
  Rect panel{r.x, r.y, r.w, pad * 2 + rows * (rh + gap)};
  panel.y = std::max(r.y, r.cy() - panel.h * 0.5f);
  d.rect(panel, Color(0, 0, 0, 160));
  d.rectOutline(panel, std::max(1.0f, ui.s * 0.5f), kDim);
  float y = panel.y + pad;
  auto row = [&]() {
    Rect rr{panel.x + pad, y, panel.w - 2 * pad, rh};
    y += rh + gap;
    return rr;
  };
  auto seg = [&](Rect rr, const std::vector<std::string>& names, int cur, const char* idn, int salt = 0) {
    int got = -1;
    float w = rr.w / names.size();
    for (size_t i = 0; i < names.size(); i++) {
      Rect bb{rr.x + i * w, rr.y, w - ui.u(1), rr.h};
      if (toolButton(ui, ui.id(idn, salt * 16 + (int)i), bb, names[i], (int)i == cur, 0.42f)) got = (int)i;
    }
    return got;
  };
  auto stepper = [&](Rect rr, const std::string& text, const char* idn, int salt) {
    float bw = rr.h * 1.3f;
    int got = 0;
    if (toolButton(ui, ui.id(idn, salt * 2), {rr.x, rr.y, bw, rr.h}, "-")) got = -1;
    if (toolButton(ui, ui.id(idn, salt * 2 + 1), {rr.r() - bw, rr.y, bw, rr.h}, "+")) got = 1;
    fitLabel(ui, {rr.x + bw, rr.y, rr.w - 2 * bw, rr.h}, text, kWhite, 0.42f);  // (smaller type when it would not fit)
    return got;
  };
  auto num = [](double v) {
    char t[32];
    std::snprintf(t, sizeof t, std::fabs(v - std::round(v)) < 1e-6 ? "%.0f" : "%.1f", v);
    return std::string(t);
  };
  bool changed = false;
  // Undo, Redo, (phone) Close
  {
    Rect rr = row();
    std::vector<std::string> names = {"Undo", "Redo"};
    if (touch) names.push_back("Close");
    int k = seg(rr, names, -1, "bt_r_undo");
    if (k == 0) g_.undoHand(false);
    if (k == 1) g_.undoHand(true);
    if (k == 2) {
      openWheel(false);
      return;
    }
  }
  if (!repeats.empty()) {
    Rect rr = row();
    if (toolButton(ui, ui.id("bt_r_on"), rr, std::string("Repeats: ") + (repeatsOn ? "on" : "off") + "  (" + std::to_string(repeatCount()) + ")", repeatsOn, 0.42f)) {
      repeatsOn = !repeatsOn;
      changed = true;
    }
  }
  for (int i = 0; i < (int)repeats.size(); i++) {
    Repeat& rp = repeats[i];
    Rect rr = row();
    // its summary (tap: open it up), and a cross to drop it
    std::string s;
    if (rp.kind == Repeat::Mirror) {
      bool tilted = false;
      std::string ax;
      for (int k = 0; k < rp.planes; k++) {
        const build::D3 n = rp.normal[k];
        if (std::fabs(std::fabs(n.x) - 1) < 1e-9) ax += "X";
        else if (std::fabs(std::fabs(n.y) - 1) < 1e-9) ax += "Y";
        else if (std::fabs(std::fabs(n.z) - 1) < 1e-9) ax += "Z";
        else tilted = true;
      }
      s = "Mirror " + (tilted ? std::string("tilted") : ax);
    } else if (rp.kind == Repeat::Array) {
      s = "Array " + std::to_string(build::instances(rp));
      if (rp.path.size() >= 2) s += " on a curve";
      else {
        build::D3 gp;
        double tn;
        arrayParts(rp, gp, tn);
        s += "  " + num(gp.x) + "," + num(gp.y) + "," + num(gp.z);
        if (tn != 0) s += " " + num(tn) + "\xC2\xB0";
      }
    } else {
      const build::D3 a = rp.normal[0];
      std::string ax = std::fabs(std::fabs(a.y) - 1) < 1e-9 ? "Y" : std::fabs(std::fabs(a.x) - 1) < 1e-9 ? "X" : std::fabs(std::fabs(a.z) - 1) < 1e-9 ? "Z" : "tilted";
      s = "Radial " + std::to_string(build::instances(rp)) + " about " + ax;
    }
    const float xw = rr.h * 1.3f;
    if (toolButton(ui, ui.id("bt_r_row", i), {rr.x, rr.y, rr.w - xw - ui.u(1), rr.h}, s, repSel_ == i, 0.42f)) {
      repSel_ = repSel_ == i ? -1 : i;
      if (repSel_ >= 0) powersOpen_ = false;  // (one thing opened up at a time: the panel stays short)
    }
    Rect xb{rr.r() - xw, rr.y, xw, rr.h};
    if (toolButton(ui, ui.id("bt_r_x", i), xb, "")) {
      removeRepeat(i);
      return;
    }
    {
      float k = rr.h * 0.2f, t = std::max(1.2f, ui.s * 0.9f);
      d.line(vec2(xb.cx() - k, xb.cy() - k), vec2(xb.cx() + k, xb.cy() + k), t, kWhite);
      d.line(vec2(xb.cx() - k, xb.cy() + k), vec2(xb.cx() + k, xb.cy() - k), t, kWhite);
    }
    if (repSel_ != i) continue;
    // ---- its settings
    const bool edge = std::fabs(rp.point.x - std::floor(rp.point.x)) < 1e-6;
    auto here = [&]() {  // (the point to what is aimed at, as it was: a middle or an edge)
      ivec3 c;
      aimCell(c);
      rp.point = build::D3(c) + (edge ? build::D3(1, 1, 1) : build::D3(0.5, 0.5, 0.5));
      changed = true;
    };
    auto middleEdge = [&]() {
      int k = seg(row(), {"Middle", "Edge"}, edge ? 1 : 0, "bt_r_edge", i);
      if (k == 1 && !edge) rp.point = build::D3(std::floor(rp.point.x) + 1, std::floor(rp.point.y) + 1, std::floor(rp.point.z) + 1);
      if (k == 0 && edge) rp.point = rp.point - build::D3(0.5, 0.5, 0.5);
      changed = changed || k >= 0;
    };
    if (rp.kind == Repeat::Mirror) {
      bool on[3] = {false, false, false};
      for (int k = 0; k < rp.planes; k++)
        for (int a = 0; a < 3; a++)
          if (std::fabs(std::fabs(rp.normal[k][a]) - 1) < 1e-9) on[a] = true;
      Rect ar = row();
      const float w3 = ar.w / 3;
      for (int a = 0; a < 3; a++) {
        const char* nm[3] = {"X", "Y", "Z"};
        if (toolButton(ui, ui.id("bt_r_max", i * 4 + a), {ar.x + a * w3, ar.y, w3 - ui.u(1), ar.h}, nm[a], on[a], 0.42f)) {
          bool next[3] = {on[0], on[1], on[2]};
          next[a] = !next[a];
          if (next[0] || next[1] || next[2]) {  // (one plane at least)
            rp.planes = 0;
            for (int q = 0; q < 3; q++)
              if (next[q]) rp.normal[rp.planes++] = build::D3(q == 0, q == 1, q == 2);
            changed = true;
          }
        }
      }
      middleEdge();
      int k = seg(row(), {"Here", "3 points"}, -1, "bt_r_mpick", i);
      if (k == 0) here();
      if (k == 1) {
        startPick(i);
        return;
      }
    } else if (rp.kind == Repeat::Array) {
      if (int s2 = stepper(row(), "Copies " + std::to_string(build::instances(rp)), "bt_r_count", i)) {
        rp.count = std::clamp(rp.count + s2, 2, build::kMaxRepeatCount);
        changed = true;
      }
      if (rp.path.size() >= 2) {
        int k = seg(row(), {"Follow", "Straight"}, rp.follow ? 0 : 1, "bt_r_follow", i);
        if (k >= 0) {
          rp.follow = k == 0;
          changed = true;
        }
        k = seg(row(), {"New curve", "No curve"}, -1, "bt_r_curve", i);
        if (k == 0) {
          startPick(i);
          return;
        }
        if (k == 1) {
          rp.path.clear();
          changed = true;
        }
      } else {
        build::D3 gp;
        double tn;
        arrayParts(rp, gp, tn);
        const char* nm[3] = {"X", "Y", "Z"};
        for (int a = 0; a < 3; a++)
          if (int s2 = stepper(row(), std::string("Gap ") + nm[a] + " " + num(gp[a]), "bt_r_gap", i * 4 + a)) {
            gp[a] = std::clamp(gp[a] + s2, -64.0, 64.0);
            rp.step = arrayStep(rp.point, gp, tn);
            changed = true;
          }
        if (int s2 = stepper(row(), "Turn " + num(tn) + "\xC2\xB0", "bt_r_turn", i)) {
          tn = std::clamp(std::round(tn / 15) * 15 + s2 * 15, -180.0, 180.0);
          rp.step = arrayStep(rp.point, gp, tn);
          changed = true;
        }
        int k = seg(row(), {"Here", "Curve"}, -1, "bt_r_apick", i);
        if (k == 0) {
          here();
          rp.step = arrayStep(rp.point, gp, tn);
        }
        if (k == 1) {
          startPick(i);
          return;
        }
      }
    } else {  // Radial
      if (int s2 = stepper(row(), "Slices " + std::to_string(build::instances(rp)), "bt_r_slices", i)) {
        rp.count = std::clamp(rp.count + s2, 2, build::kMaxRepeatCount);
        changed = true;
      }
      const build::D3 a = rp.normal[0];
      int cur = std::fabs(std::fabs(a.y) - 1) < 1e-9 ? 0 : std::fabs(std::fabs(a.x) - 1) < 1e-9 ? 1 : std::fabs(std::fabs(a.z) - 1) < 1e-9 ? 2 : -1;
      int k = seg(row(), {"Y", "X", "Z"}, cur, "bt_r_axis", i);
      if (k >= 0) {
        rp.normal[0] = k == 0 ? build::D3(0, 1, 0) : k == 1 ? build::D3(1, 0, 0) : build::D3(0, 0, 1);
        changed = true;
      }
      middleEdge();
      k = seg(row(), {"Here", "2 points"}, -1, "bt_r_rpick", i);
      if (k == 0) here();
      if (k == 1) {
        startPick(i);
        return;
      }
    }
  }
  if ((int)repeats.size() < kMaxRepeats) {
    int k = seg(row(), {"+ Mirror", "+ Array", "+ Radial"}, -1, "bt_r_add");
    if (k >= 0) {
      addRepeat((Repeat::Kind)k);
      return;
    }
  }
  // Random from the hotbar
  {
    Rect rr = row();
    if (toolButton(ui, ui.id("bt_r_rand"), rr, std::string("Random blocks: ") + (randomOn ? "on" : "off"), randomOn, 0.42f)) {
      randomOn = !randomOn;
      if (randomOn && !randomSlots)  // (first time: every slot with a block in it)
        for (int i = 0; i < 9; i++)
          if (g_.hotbar[i]) randomSlots |= (uint16_t)(1u << i);
      changed = true;
    }
  }
  if (randomOn) {
    int k = seg(row(), {"Mixed", "In turn"}, randomInTurn ? 1 : 0, "bt_r_rmode");
    if (k >= 0) {
      randomInTurn = k == 1;
      changed = true;
    }
    Rect rr = row();
    const float w9 = rr.w / 9;
    for (int i = 0; i < 9; i++) {
      Rect bb{rr.x + i * w9, rr.y, w9 - ui.u(1), rr.h};
      const bool on = randomSlots >> i & 1;
      if (toolButton(ui, ui.id("bt_r_slot", i), bb, "", on)) {
        randomSlots ^= (uint16_t)(1u << i);
        changed = true;
      }
      if (g_.hotbar[i]) g_.ren.drawStateIcon(d, bb.shrink(ui.u(1.5f)), g_.hotbar[i], 0.6f, 0.5f);
      if (!on) d.rect(bb, Color(0, 0, 0, 120));  // (not ticked: dimmed)
    }
  }
  // Powers (Axiom's switches): a row that opens up. Survival building has all but Far reach and No clip.
  {
    Game::Powers& pw = g_.powers;
    const bool surv = g_.buildSurvival;
    std::string on;
    auto name = [&](bool v, const char* n) {
      if (v) on += (on.empty() ? "" : ", ") + std::string(n);
    };
    name(pw.air, "Air");
    name(pw.replace, "Replace");
    name(pw.fast, "Fast");
    name(g_.pad.fixed, "Static");
    name(pw.farReach && !surv, "Far reach");
    if (toolButton(ui, ui.id("bt_p_row"), row(), "Powers: " + (on.empty() ? std::string("none") : on), powersOpen_, 0.42f)) {
      powersOpen_ = !powersOpen_;
      if (powersOpen_) repSel_ = -1;
    }
    if (powersOpen_) {
      auto sw = [&](Rect bb, const char* idn, const char* label, bool& v, bool may, float px) {
        const bool hit = toolButton(ui, ui.id(idn), bb, "", v && may);
        d.textCentered(bb, label, px, kWhite);
        if (hit) {
          if (!may) report(std::string(label) + " is not in survival building");
          else {
            v = !v;
            changed = true;
          }
        }
        if (!may) d.rect(bb, Color(0, 0, 0, 130));  // (dimmed)
      };
      // (three to a row; two on a phone, where the panel is narrow, so the words stay readable)
      struct Sw {
        const char* id;
        const char* label;
        bool* v;
        bool may;
      };
      const Sw sws[6] = {{"bt_p_air", "Air", &pw.air, true},          {"bt_p_rep", "Replace", &pw.replace, true},
                         {"bt_p_fast", "Fast", &pw.fast, true},       {"bt_p_static", "Static", &g_.pad.fixed, true},
                         {"bt_p_far", "Far reach", &pw.farReach, !surv}, {"bt_p_clip", "No clip", &pw.noClip, !surv}};
      const int per = touch ? 2 : 3;
      // (one size of type for all six: the size the longest fits at, as fitLabel would pick it)
      float px = ui.textPx(0.42f);
      const float room = (panel.w - 2 * pad) / per - ui.u(1) - ui.u(6);
      for (const Sw& s : sws)
        while (px > 1 && d.textWidth(s.label, px) > room) px -= 1;
      Rect a;
      for (int i = 0; i < 6; i++) {
        if (i % per == 0) a = row();
        const float wc = a.w / per;
        sw({a.x + (i % per) * wc, a.y, wc - ui.u(1), a.h}, sws[i].id, sws[i].label, *sws[i].v, sws[i].may, px);
      }
      if (pw.air)
        if (int s2 = stepper(row(), "Air distance " + num(std::round(g_.airDistance())), "bt_p_dist", 0)) {
          pw.airDist = std::clamp(pw.airDist + s2 * 3, 3, 48);
          changed = true;
        }
      if (surv) {  // (two lines, close together as one note, in two rows' room: one line would not fit the panel)
        const Rect r1 = row(), r2 = row();
        const char* const ln[2] = {"Survival: 15 away, 32 a side,", "1024 blocks, 8 copies at most"};
        float lpx = ui.textPx(0.42f);
        for (const char* t : ln)
          while (lpx > 1 && d.textWidth(t, lpx) > r1.w - ui.u(6)) lpx -= 1;
        const float th = 8 * lpx, pitch = th * 1.6f, mid = (r1.y + r2.y + r2.h) * 0.5f;
        for (int k = 0; k < 2; k++) d.textCentered({r1.x, mid + (k - 0.5f) * pitch - th * 0.5f, r1.w, th}, ln[k], lpx, kDim);
      }
    }
  }
  if (!touch)
    ui.paragraph(panel.x + pad, y, panel.w - 2 * pad, selectMode() ? "Let go of Alt to close" : "Let go of Alt over a shape to pick it",
                 kDim, 0.42f);
  if (changed) ghostKey_ = 0;
}

void BuildTool::drawHUD(UI& ui, Rect padArea, Rect modeBtn, bool touch) {
  (void)modeBtn;
  if (wheelOpen_) {
    drawWheel(ui, padArea, touch);
    return;
  }
  Game& g = g_;
  auto& d = ui.d;
  const float W = (float)ui.sw, H = (float)ui.sh;
  const bool toolMode = g.mode == ToolMode::Place || g.mode == ToolMode::Break;
  // ---- phone: the shape chip left of the pad, and the strip of shapes above it
  if (touch && toolMode && g.ready) {
    Rect chip{padArea.x - ui.u(46), padArea.b() - ui.u(34), ui.u(40), ui.u(34)};
    if (toolButton(ui, ui.id("bt_chip"), chip, "", stripOpen_)) stripOpen_ = !stripOpen_;
    drawShapeIcon(ui, Rect{chip.x + ui.u(8), chip.y + ui.u(3), chip.w - ui.u(16), chip.h * 0.55f}, shape, kWhite);
    ui.labelCentered({chip.x, chip.b() - ui.u(12), chip.w, ui.u(10)},
                     carving() && g.mode == ToolMode::Break && shape == Shape::Single ? "Carve" : build::shapeName(shape), kWhite, 0.4f);
    if (carving() && g.mode == ToolMode::Break && shape != Shape::Single) tag(ui, chip.cx(), chip.y - ui.u(14), "Carve", 0.4f);
    if (stripOpen_) {
      const float cw = ui.u(48), ch = ui.u(34);  // (wide enough for the longest word)
      Rect grid{chip.r() - 3 * cw, chip.y - 3 * ch - ui.u(4), 3 * cw, 3 * ch};
      d.rect(grid, Color(0, 0, 0, 120));
      for (int i = 0; i < build::kShapes; i++) {
        Rect b{grid.x + (i % 3) * cw, grid.y + (i / 3) * ch, cw - ui.u(1), ch - ui.u(1)};
        if (toolButton(ui, ui.id("bt_strip", i), b, "", (int)shape == i)) {
          setShape((Shape)i);
          stripOpen_ = false;
        }
        drawShapeIcon(ui, Rect{b.x + ui.u(8), b.y + ui.u(3), b.w - ui.u(16), b.h * 0.55f}, (Shape)i, kWhite);
        ui.labelCentered({b.x, b.b() - ui.u(12), b.w, ui.u(10)}, build::shapeName((Shape)i), kWhite, 0.4f);
      }
      for (auto& p : ui.pointers())  // (a touch anywhere else closes it)
        if (p.justPressed && !grid.contains(p.sx, p.sy) && !chip.contains(p.sx, p.sy)) stripOpen_ = false;
    }
  }
  // ---- a repeat's points being set: those set, what to do, (phone) Done and a cross above the pad
  if (picking()) {
    for (const D3& q : pickPts_) {
      vec2 sp;
      if (!toScreen(ui, q.f(), sp)) continue;
      d.circle(sp.x, sp.y, ui.u(5), Color(0, 0, 0, 170), 20);
      d.circle(sp.x, sp.y, ui.u(4), kWhite, 20);
    }
    const build::Repeat& rp = repeats[pickRep_];
    const int have = (int)pickPts_.size(), left = pickNeed() - have;
    std::string what = rp.kind == build::Repeat::Mirror   ? "Mirror: aim at 3 points of its plane"
                       : rp.kind == build::Repeat::Radial ? "Radial: aim at 2 points of its axis"
                                                          : "Array: aim along the way the copies go";
    what += left > 0 ? "  (" + std::to_string(left) + " left)" : "  (" + std::to_string(have) + " set)";
    tag(ui, W * 0.5f, touch ? ui.u(40) : H * 0.5f + ui.u(26), what, 0.5f);
    if (!touch) {
      tag(ui, W * 0.5f, H * 0.5f + ui.u(40), rp.kind == build::Repeat::Array ? "Click: a point   Enter: done   Esc: cancel" : "Click: a point   Esc: cancel", 0.45f);
      return;
    }
    const float bh = ui.u(26), gap = ui.u(4), rw = std::max(padArea.w, ui.u(132));
    Rect row{padArea.r() - rw, padArea.y - bh - ui.u(6), rw, bh};
    const float bw = (row.w - gap) / 2;
    Rect xb{row.x, row.y, bw, bh}, ok{xb.r() + gap, row.y, bw, bh};
    if (toolButton(ui, ui.id("bt_pick_x"), xb, "")) cancelPick();
    {
      float k = bh * 0.22f, t = std::max(1.5f, ui.s * 1.1f);
      d.line(vec2(xb.cx() - k, xb.cy() - k), vec2(xb.cx() + k, xb.cy() + k), t, kWhite);
      d.line(vec2(xb.cx() - k, xb.cy() + k), vec2(xb.cx() + k, xb.cy() - k), t, kWhite);
    }
    if (rp.kind == build::Repeat::Array && toolButton(ui, ui.id("bt_pick_ok"), ok, "Done", have >= 2)) endPick();
    return;
  }
  if (selectMode()) {
    drawSelect(ui, padArea, touch);
    return;
  }
  if (!active()) return;
  // ---- the points: handles on a phone (drag them; the arrows step the one touched last), dots on a PC
  struct Handle { int k; ivec3 c; };
  std::vector<Handle> hs;
  for (size_t i = 0; i < pts_.size(); i++) hs.push_back({(int)i, pts_[i]});
  for (size_t i = 0; i < extra_.size(); i++) hs.push_back({100 + (int)i, extra_[i]});
  const bool handles = touch && holdPtr_ < 0;
  vec2 dragAt(-1, -1);
  for (const Handle& h : hs) {
    vec2 sp;
    if (!toScreen(ui, h.c.f() + vec3(0.5f, 0.5f, 0.5f), sp)) continue;
    const bool extra = h.k >= 100, heightPt = h.k == 2 && need() == 3;
    if (!handles) {
      float rr = ui.u(extra ? 2.5f : 3.5f);
      d.circle(sp.x, sp.y, rr + ui.u(1), Color(0, 0, 0, 160), 16);
      d.circle(sp.x, sp.y, rr, kWhite, 16);
      continue;
    }
    const float hr = ui.u(22);  // (44 points across: a fingertip)
    WidgetId id = ui.id("bt_handle", h.k);
    ui.hit(id, Rect{sp.x - hr, sp.y - hr, 2 * hr, 2 * hr});
    Pointer* hp = ui.owned(id);
    if (hp) {
      sel_ = h.k;
      if (hp->moved) {
        moveHandle(h.k, g.cam.rayDir(hp->x + ui.ox, hp->y + ui.oy));
        dragAt = vec2(hp->x, hp->y);
      } else if (extra && !hp->released && nowSeconds() - hp->startTime >= kRemoveHold) {
        extra_.erase(extra_.begin() + (h.k - 100));
        sel_ = -1;
        ghostKey_ = 0;
        break;
      }
    }
    const float rr = ui.u(hp ? 11 : 8) * (extra ? 0.8f : 1.0f);
    d.circle(sp.x, sp.y, rr + ui.u(1.5f), Color(0, 0, 0, 170), 24);
    d.circle(sp.x, sp.y, rr, Color(255, 255, 255, 235), 24);
    if (heightPt) {  // (the height: an up-and-down arrow)
      Color k(0, 0, 0, 220);
      d.triangle(vec2(sp.x, sp.y - rr * 0.8f), vec2(sp.x - rr * 0.45f, sp.y - rr * 0.15f), vec2(sp.x + rr * 0.45f, sp.y - rr * 0.15f), k);
      d.triangle(vec2(sp.x, sp.y + rr * 0.8f), vec2(sp.x + rr * 0.45f, sp.y + rr * 0.15f), vec2(sp.x - rr * 0.45f, sp.y + rr * 0.15f), k);
    } else if (sel_ == h.k) {
      d.circle(sp.x, sp.y, rr * 0.35f, Color(0, 0, 0, 220), 16);
    }
    // the one touched last: arrows step it up and down
    if (sel_ == h.k && !hp) {
      const float bs = ui.u(20);
      Rect up{sp.x + hr, sp.y - bs - ui.u(1), bs, bs}, dn{sp.x + hr, sp.y + ui.u(1), bs, bs};
      if (toolButton(ui, ui.id("bt_hup", h.k), up, "")) {
        if (ivec3* p = handlePoint(h.k)) p->y++;
      }
      if (toolButton(ui, ui.id("bt_hdn", h.k), dn, "")) {
        if (ivec3* p = handlePoint(h.k)) p->y--;
      }
      d.triangle(vec2(up.cx(), up.y + bs * 0.25f), vec2(up.x + bs * 0.25f, up.y + bs * 0.72f), vec2(up.r() - bs * 0.25f, up.y + bs * 0.72f), kWhite);
      d.triangle(vec2(dn.cx(), dn.b() - bs * 0.25f), vec2(dn.r() - bs * 0.25f, dn.y + bs * 0.28f), vec2(dn.x + bs * 0.25f, dn.y + bs * 0.28f), kWhite);
    }
  }
  // ---- its size and blocks: by the finger dragging a handle, under the crosshair (PC), or over it (phone)
  if (drawing()) {
    std::string t = build::shapeName(shape);
    if (ghostOk_ || ghostCut_) {
      ivec3 s = ghostHi_ - ghostLo_ + ivec3(1, 1, 1);
      t += "  " + std::to_string(s.x) + " x " + std::to_string(s.y) + " x " + std::to_string(s.z);
    }
    if (ghostOk_) t += "  " + std::to_string(ghostBlocks_) + (ghostBlocks_ == 1 ? " block" : " blocks");
    else if (!ghostWhy_.empty()) t += "  " + ghostWhy_;
    if (!extra_.empty()) t += "  +" + std::to_string(extra_.size());
    vec2 at(W * 0.5f, H * 0.5f + ui.u(26));
    if (dragAt.x >= 0) at = dragAt - vec2(0, ui.u(52));
    else if (touch) {
      vec2 sp;
      vec3 top((ghostLo_.x + ghostHi_.x + 1) * 0.5f, (float)ghostHi_.y + 1.6f, (ghostLo_.z + ghostHi_.z + 1) * 0.5f);
      at = toScreen(ui, top, sp) ? sp - vec2(0, ui.u(12)) : vec2(W * 0.5f, ui.u(40));
      at.y = std::clamp(at.y, ui.u(30), H - ui.u(200));
    }
    tag(ui, at.x, at.y, t);
  }
  if (!touch) {
    // ---- PC: what the keys do now, under the crosshair; the shape chosen, over the hotbar
    std::string hint;
    if (shape == Shape::Face) hint = "Right: push out   Left: pull in   Ctrl+wheel: depth   Alt: wheel";
    else if (shape == Shape::Single && carving()) hint = "Left: carve with the held block   Right: place   Alt: wheel";
    else if (drawing())
      hint = std::string(breaking_ ? "Left" : "Right") + ": next point   X: extra point   C: clear points   Wheel: nearer, further   Esc: drop";
    if (!hint.empty()) tag(ui, W * 0.5f, H * 0.5f + ui.u(40), hint, 0.45f);
    std::string chosen = build::shapeName(shape);
    if (shape != Shape::Face && shape != Shape::Single) chosen += opts.smooth ? "  Smooth" : "  Stepped";
    if (carving()) chosen += "  Carve";
    tag(ui, W * 0.5f, H - ui.u(46), chosen, 0.5f);
    return;
  }
  // ---- phone: drop, + Point and build, above the pad
  if (drawing() && holdPtr_ < 0) {
    const float bh = ui.u(26), gap = ui.u(4), rw = std::max(padArea.w, ui.u(132));
    Rect row{padArea.r() - rw, padArea.y - bh - ui.u(6), rw, bh};
    const float bw = (row.w - 2 * gap) / 3;
    Rect xb{row.x, row.y, bw, bh}, pb{xb.r() + gap, row.y, bw, bh}, ok{pb.r() + gap, row.y, bw, bh};
    if (toolButton(ui, ui.id("bt_drop"), xb, "")) cancel();
    {
      float k = bh * 0.22f, t = std::max(1.5f, ui.s * 1.1f);
      d.line(vec2(xb.cx() - k, xb.cy() - k), vec2(xb.cx() + k, xb.cy() + k), t, kWhite);
      d.line(vec2(xb.cx() - k, xb.cy() + k), vec2(xb.cx() + k, xb.cy() - k), t, kWhite);
    }
    if (toolButton(ui, ui.id("bt_point"), pb, "+ Point", armExtra_)) armExtra_ = !armExtra_;
    if (toolButton(ui, ui.id("bt_ok"), ok, "")) finish();
    {
      float k = bh * 0.22f, t = std::max(1.5f, ui.s * 1.1f);
      d.line(vec2(ok.cx() - k, ok.cy()), vec2(ok.cx() - k * 0.3f, ok.cy() + k * 0.7f), t, kWhite);
      d.line(vec2(ok.cx() - k * 0.3f, ok.cy() + k * 0.7f), vec2(ok.cx() + k * 1.1f, ok.cy() - k * 0.8f), t, kWhite);
    }
    if (armExtra_) tag(ui, W * 0.5f, ui.u(40), "Tap where the extra point goes", 0.5f);
  }
}
