// Repeats and Random (see buildtool.h): what each action does, done again by every repeat in turn; blocks from the
// hotbar slots ticked
#include <algorithm>
#include <climits>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include "arch/framed.h"
#include "arch/ladderfit.h"
#include "game/buildtool.h"
#include "game/game.h"
#include "mods/mods.h"

using build::D3;
using build::Move;
using build::Repeat;
using placing::replaceable;
using Cells = std::vector<std::pair<ivec3, uint32_t>>;

namespace {
constexpr size_t kTapCopies = 4096;  // copies of one tap the repeats make at most
ivec3 floorv(D3 p) { return ivec3((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z)); }
D3 mid(ivec3 c) { return D3(c) + D3(0.5, 0.5, 0.5); }
// two unit ways across n (and n's own), for drawing a plane or the spokes round an axis
void across(D3 n, D3& u, D3& v) {
  n = build::normalize(n);
  D3 a = std::fabs(n.y) < 0.9 ? D3(0, 1, 0) : D3(1, 0, 0);
  u = build::normalize(build::cross(n, a));
  v = build::cross(n, u);
}
uint64_t mix(uint64_t x) {  // (splitmix64)
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}
}  // namespace

// ------------------------------------------------------------------ guides
void repeatGuides(const std::vector<Repeat>& reps, double t, bool motion, std::vector<vec3>& seg) {
  auto L = [&](D3 a, D3 b) {
    seg.push_back(a.f());
    seg.push_back(b.f());
  };
  const double drift = motion ? t * 0.15 - std::floor(t * 0.15) : 0.0;
  for (const Repeat& r : reps) {
    switch (r.kind) {
      case Repeat::Mirror: {  // a fine grid sheet on each plane, its inner lines drifting
        const double H = 6;
        for (int p = 0; p < std::clamp(r.planes, 0, 3); p++) {
          D3 u, v;
          across(r.normal[p], u, v);
          const D3 o = r.point;
          L(o + u * -H + v * -H, o + u * H + v * -H);
          L(o + u * H + v * -H, o + u * H + v * H);
          L(o + u * H + v * H, o + u * -H + v * H);
          L(o + u * -H + v * H, o + u * -H + v * -H);
          for (int k = 0; k < (int)(2 * H); k++) {
            const double s = -H + k + drift;
            if (s <= -H + 1e-6) continue;
            L(o + u * s + v * -H, o + u * s + v * H);
            L(o + u * -H + v * s, o + u * H + v * s);
          }
        }
        break;
      }
      case Repeat::Radial: {  // the axis, a spoke for each slice, a ring spreading out from the axis
        const D3 a = build::normalize(r.normal[0]);
        D3 u, v;
        across(a, u, v);
        L(r.point - a * 8, r.point + a * 8);
        const int n = build::instances(r);
        for (int i = 0; i < n; i++) {
          const double ang = 2 * 3.14159265358979 * i / n;
          L(r.point, r.point + (u * std::cos(ang) + v * std::sin(ang)) * 6);
        }
        const double rr = motion ? 1 + 5 * drift : 6;
        for (int i = 0; i < 32; i++) {
          const double a0 = 2 * 3.14159265358979 * i / 32, a1 = 2 * 3.14159265358979 * (i + 1) / 32;
          L(r.point + (u * std::cos(a0) + v * std::sin(a0)) * rr, r.point + (u * std::cos(a1) + v * std::sin(a1)) * rr);
        }
        break;
      }
      case Repeat::Array: {  // the way the copies go (the curve through the points), a small cross at each copy
        const D3 from = r.path.size() >= 2 ? r.path[0] : r.point;
        std::vector<Move> inst = build::expand({r}, {Move()});
        std::vector<D3> at;
        for (const Move& m : inst) at.push_back(m.apply(from));
        if (r.path.size() >= 2) {
          std::vector<D3> c = r.path.size() > 2 ? build::curveThrough(r.path, 0.5) : r.path;
          for (size_t i = 0; i + 1 < c.size(); i++) L(c[i], c[i + 1]);
        } else {
          for (size_t i = 0; i + 1 < at.size(); i++) L(at[i], at[i + 1]);
        }
        const double k = 0.35;
        for (const D3& p : at) {
          L(p - D3(k, 0, 0), p + D3(k, 0, 0));
          L(p - D3(0, k, 0), p + D3(0, k, 0));
          L(p - D3(0, 0, k), p + D3(0, 0, k));
        }
        break;
      }
    }
  }
}

// ------------------------------------------------------------------ repeats
std::vector<Move> BuildTool::repeatMoves() const {
  if (!repeating()) return {Move()};
  return build::expand(repeats, {Move()});
}

size_t BuildTool::repeatCount() const {
  if (!repeating()) return 1;
  size_t n = 1;
  for (const Repeat& r : repeats) n = std::min<size_t>(n * (size_t)build::instances(r), (size_t)1 << 40);
  return n;
}

bool BuildTool::aimCell(ivec3& c) const {
  if (!g_.world) return false;
  RayHit h = g_.world->raycast(g_.player.eye(), g_.cam.forward(), g_.reach());
  if (h.hit) c = h.cell;
  else c = ivec3((int)std::floor(g_.player.pos.x), (int)std::floor(g_.player.pos.y), (int)std::floor(g_.player.pos.z));
  return h.hit;
}

Move BuildTool::arrayStep(D3 point, D3 gap, double turnDeg) {
  return Move::turnAbout(point, D3(0, 1, 0), turnDeg).then(Move::by(gap));
}
void BuildTool::arrayParts(const Repeat& r, D3& gap, double& turnDeg) {
  gap = r.step.apply(r.point) - r.point;
  // (the turn about the upright: read back the way arrayStep made it)
  const Move q = Move::turnAbout(D3(), D3(0, 1, 0), 90);
  const double sgn = q.R[0][2] > 0 ? 1 : -1;
  turnDeg = std::atan2(sgn * r.step.R[0][2], r.step.R[0][0]) * 180.0 / 3.14159265358979;
  if (std::fabs(turnDeg) < 1e-6) turnDeg = 0;
}

bool BuildTool::addRepeat(Repeat::Kind k) {
  if ((int)repeats.size() >= kMaxRepeats) {
    report("4 repeats at most");
    return false;
  }
  ivec3 c;
  aimCell(c);
  Repeat r;
  r.kind = k;
  r.point = mid(c);
  const vec3 f = g_.cam.forward();
  const bool alongZ = std::fabs(f.z) >= std::fabs(f.x);
  switch (k) {
    case Repeat::Mirror:  // (across the way you look: left and right of what you aim at mirror each other)
      r.planes = 1;
      r.normal[0] = alongZ ? D3(1, 0, 0) : D3(0, 0, 1);
      r.normal[1] = alongZ ? D3(0, 0, 1) : D3(1, 0, 0);
      r.normal[2] = D3(0, 1, 0);
      break;
    case Repeat::Array: {
      r.count = 3;
      D3 way = alongZ ? D3(0, 0, f.z > 0 ? 1 : -1) : D3(f.x > 0 ? 1 : -1, 0, 0);
      r.step = arrayStep(r.point, way * 3, 0);
      break;
    }
    case Repeat::Radial:
      r.count = 4;
      r.normal[0] = D3(0, 1, 0);
      break;
  }
  repeats.push_back(r);
  repSel_ = (int)repeats.size() - 1;
  repeatsOn = true;
  ghostKey_ = 0;
  return true;
}

void BuildTool::removeRepeat(int i) {
  if (i < 0 || i >= (int)repeats.size()) return;
  if (pickRep_ == i) cancelPick();
  repeats.erase(repeats.begin() + i);
  if (pickRep_ > i) pickRep_--;
  repSel_ = repeats.empty() ? -1 : std::min(repSel_, (int)repeats.size() - 1);
  ghostKey_ = 0;
}

void BuildTool::repeatCells(const std::vector<ivec3>& in, std::vector<ivec3>& out) const {
  out.clear();
  const std::vector<Move> mv = repeatMoves();
  if (mv.size() == 1) {
    out = in;
    return;
  }
  std::unordered_set<ivec3, IVec3Hash> seen;
  out.reserve(in.size() * mv.size());
  for (const Move& m : mv)
    for (ivec3 c : in) {
      const ivec3 q = m.identity() ? c : floorv(m.apply(mid(c)));
      if (seen.insert(q).second) out.push_back(q);
    }
}

// ------------------------------------------------------------------ Random
std::vector<uint32_t> BuildTool::randomItems() const {
  std::vector<uint32_t> v;
  for (int i = 0; i < 9; i++)
    if ((randomSlots >> i & 1) && g_.hotbar[i]) v.push_back(g_.hotbar[i]);
  return v;
}

uint32_t BuildTool::spotItem(size_t i) const {
  if (!randomOn) return held();
  const std::vector<uint32_t> v = randomItems();
  if (v.empty()) return held();
  if (randomInTurn) return v[i % v.size()];
  return v[mix(randomSeed_ ^ mix(i)) % v.size()];
}

uint32_t BuildTool::nextTapItem() const { return randomOn ? spotItem(tapTurn_) : held(); }
void BuildTool::tapDone() {
  if (!randomOn) return;
  tapTurn_++;
  if (!randomInTurn) randomSeed_ = mix(randomSeed_);
}

// ------------------------------------------------------------------ stamping a shape's spots
void BuildTool::sourceOf(uint32_t item, Cells& src, D3& m) const {
  src.clear();
  m = D3(0.5, 0.5, 0.5);
  if (!item || pts_.empty()) return;
  const ivec3 a = pts_[0];
  auto ps = g_.placement(item, hitA_, a);
  ivec3 lo(INT_MAX, INT_MAX, INT_MAX), hi(INT_MIN, INT_MIN, INT_MIN);
  for (auto& pc : ps)
    if (pc.n) {
      ivec3 c = pc.cell - a;
      src.push_back({c, g_.reg.internLayers(pc.l, pc.n)});
      lo = ivec3(std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z));
      hi = ivec3(std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z));
    }
  if (!src.empty()) m = D3((lo.x + hi.x + 1) * 0.5, (lo.y + hi.y + 1) * 0.5, (lo.z + hi.z + 1) * 0.5);
}

void BuildTool::stampSpots(const std::vector<Move>& mv, size_t spots, Cells& out) const {
  Registry& reg = g_.reg;
  out.clear();
  std::vector<uint32_t> items = randomOn ? randomItems() : std::vector<uint32_t>();
  if (items.size() <= 1) {  // one block everywhere
    Cells src;
    D3 m;
    sourceOf(items.empty() ? held() : items[0], src, m);
    build::stamp(reg, src, mv, build::How::Exact, out);
    return;
  }
  std::unordered_map<uint32_t, std::vector<Move>> groups;
  std::vector<uint32_t> order;
  for (size_t i = 0; i < mv.size(); i++) {
    const uint32_t it = spotItem(spots ? i % spots : i);
    auto ins = groups.try_emplace(it);
    if (ins.second) order.push_back(it);
    ins.first->second.push_back(mv[i]);
  }
  std::vector<build::Placed> placed;
  for (uint32_t it : order) {
    Cells src, o;
    D3 m;
    sourceOf(it, src, m);
    build::stamp(reg, src, groups[it], build::How::Exact, o);
    for (auto& e : o) {
      const BlockState& st = reg.state(e.second);
      for (int k = 0; k < st.n; k++) placed.push_back({e.first, st.l[k], st.fixed});
    }
  }
  build::merge(reg, placed, out);
}

// ------------------------------------------------------------------ a tap's change, again
// (survival building: a tap's copies are as many as the limit lets an action have, and each within reach)
size_t BuildTool::tapCopiesMax() const {
  const build::Limits L = g_.limits();
  return L.maxCopies > 0 ? std::min(kTapCopies, (size_t)L.maxCopies) : kTapCopies;
}

void BuildTool::repeatPlace(const std::vector<BuildPiece>& ps, uint32_t item, ivec3 target) {
  if (!repeating()) return;
  Game& g = g_;
  Registry& reg = g.reg;
  const std::vector<Move> mv = repeatMoves();
  if (mv.size() > tapCopiesMax()) {
    report((g.buildSurvival ? "Survival: " : "Too many copies: ") + std::to_string(tapCopiesMax()) + " copies at most");
    return;
  }
  Cells src;
  for (auto& pc : ps)
    if (pc.n) src.push_back({pc.cell, reg.internLayers(pc.l, pc.n)});
  if (src.empty()) return;
  const BlockState& is = reg.state(item);
  bool arch = false, col = false, prof = false, ladder = false;
  if (is.n) {
    const ModelDef& m = reg.model(is.l[0].model);
    arch = m.archPart == (uint8_t)ArchPart::Builder;
    col = m.colPart == (uint8_t)ColPart::Builder;
    prof = m.profPart == (uint8_t)ProfPart::Builder;
    ladder = ladderLayer(reg, is.l[0]);
  }
  for (size_t i = 1; i < mv.size(); i++) {  // (each copy as a tap there would place it: all of it, or none)
    Cells out;
    build::stamp(reg, src, mv[i], build::How::Exact, out);
    bool ok = !out.empty() && (!g.buildSurvival || g.checkAction(out, g.player.eye()).empty());
    for (auto& e : out) ok = ok && replaceable(reg, g.world->get(e.first));
    if (!ok || !g.commitPlace(out, g.pad.fixed)) continue;
    const ivec3 t = floorv(mv[i].apply(mid(target)));
    if (arch) g.buildArches(t);
    if (col) g.buildColumns(t);
    if (prof) g.buildProfiles(t);
    if (ladder) g.buildLadders(t);
  }
}

void BuildTool::repeatFramed(uint32_t item, ivec3 target, const RayHit& wh, vec3 dir) {
  if (!repeating()) return;
  Game& g = g_;
  const std::vector<Move> mv = repeatMoves();
  if (mv.size() > tapCopiesMax()) return;
  for (size_t i = 1; i < mv.size(); i++) {
    const Move& m = mv[i];
    const ivec3 t = floorv(m.apply(mid(target)));
    if (!replaceable(g.reg, g.world->get(t))) continue;
    if (g.buildSurvival && Game::cellReach(g.player.eye(), t) > g.reach()) continue;
    RayHit h = wh;
    h.cell = floorv(m.apply(mid(wh.cell)));
    h.point = m.apply(D3(wh.point)).f();
    const D3 n = m.turn(D3(DIRS[wh.face]));
    int best = 0;
    for (int f = 1; f < 6; f++)
      if (build::dot(n, D3(DIRS[f])) > build::dot(n, D3(DIRS[best]))) best = f;
    h.face = best;
    const vec3 d = m.turn(D3(dir)).f();
    for (auto& pc : g.placement(item, h, t))
      if (pc.n) {
        g.placeFramed(pc.l[0], t, h, d);
        break;
      }
  }
}

void BuildTool::repeatBreak(ivec3 cell, uint32_t was, int layer, bool whole) {
  if (!repeating()) return;
  Game& g = g_;
  const Registry& reg = g.reg;
  const std::vector<Move> mv = repeatMoves();
  if (mv.size() > tapCopiesMax()) return;
  // (copied: breaking interns new states, and a reference into the registry would not last)
  const BlockState& ws = reg.state(was);
  const bool hasL = layer >= 0 && layer < ws.n;
  const Layer wl = hasL ? ws.l[layer] : Layer();
  std::unordered_set<ivec3, IVec3Hash> done{cell};
  for (size_t i = 1; i < mv.size(); i++) {
    const ivec3 c = floorv(mv[i].apply(mid(cell)));
    if (!done.insert(c).second) continue;
    if (g.buildSurvival && Game::cellReach(g.player.eye(), c) > g.reach()) continue;
    const BlockState& cs = reg.state(g.world->get(c));
    if (!cs.n) continue;
    // the layer that is the copy of the one broken: the same model, else the same stuff, else a cell's only one
    int k = -1;
    for (int j = 0; j < cs.n && k < 0 && hasL; j++)
      if (cs.l[j].model == wl.model) k = j;
    for (int j = 0; j < cs.n && k < 0 && hasL; j++)
      if (cs.l[j].sameMaterial(wl)) k = j;
    if (k < 0 && cs.n == 1) k = 0;
    if (k < 0) continue;
    g.breakLayer(c, k, whole);
  }
}

void BuildTool::repeatGhost(ivec3 at, Cells& cells) const {
  if (!repeating() || cells.empty()) return;
  const std::vector<Move> mv = repeatMoves();
  if (mv.size() > tapCopiesMax()) return;
  Cells src, out;
  for (auto& e : cells) src.push_back({e.first + at, e.second});
  build::stamp(g_.reg, src, std::vector<Move>(mv.begin() + 1, mv.end()), build::How::Exact, out);
  const size_t room = cells.size() + 4096;
  for (auto& e : out) {
    if (cells.size() >= room) break;
    cells.push_back({e.first - at, e.second});
  }
}

// ------------------------------------------------------------------ setting a repeat's points
int BuildTool::pickNeed() const {
  if (pickRep_ < 0 || pickRep_ >= (int)repeats.size()) return 0;
  switch (repeats[pickRep_].kind) {
    case Repeat::Mirror: return 3;
    case Repeat::Radial: return 2;
    case Repeat::Array: return 2;  // (or more: Done ends it)
  }
  return 0;
}

void BuildTool::startPick(int rep) {
  if (rep < 0 || rep >= (int)repeats.size()) return;
  pickRep_ = rep;
  pickPts_.clear();
  openWheel(false);
}

void BuildTool::cancelPick() {
  pickRep_ = -1;
  pickPts_.clear();
}

bool BuildTool::pickAt(vec3 o, vec3 dir) {
  if (!picking()) return false;
  RayHit h = g_.world->raycast(o, normalize(dir), g_.reach());
  if (!h.hit) {
    report("Aim at a block", false);
    return false;
  }
  pickPts_.push_back(mid(h.cell));
  const Repeat::Kind k = repeats[pickRep_].kind;
  if ((k == Repeat::Mirror && pickPts_.size() >= 3) || (k == Repeat::Radial && pickPts_.size() >= 2) ||
      (k == Repeat::Array && pickPts_.size() >= 32))
    endPick();
  return true;
}

bool BuildTool::endPick() {
  if (!picking()) return false;
  Repeat& r = repeats[pickRep_];
  const std::vector<D3>& p = pickPts_;
  switch (r.kind) {
    case Repeat::Mirror: {
      if (p.size() < 3) return false;
      D3 n = build::cross(p[1] - p[0], p[2] - p[0]);
      if (build::length(n) < 1e-9) {
        report("Those points are in a line: aim at three that make a plane");
        pickPts_.pop_back();
        return false;
      }
      r.point = p[0];
      r.planes = 1;
      r.normal[0] = build::normalize(n);
      break;
    }
    case Repeat::Radial: {
      if (p.size() < 2 || build::length(p[1] - p[0]) < 1e-9) return false;
      r.point = p[0];
      r.normal[0] = build::normalize(p[1] - p[0]);
      break;
    }
    case Repeat::Array: {
      if (p.size() < 2) return false;
      r.path = p;
      r.point = p[0];
      break;
    }
  }
  report(r.kind == Repeat::Mirror ? "Mirror set" : r.kind == Repeat::Radial ? "Radial axis set" : "Array curve set");
  cancelPick();
  ghostKey_ = 0;
  return true;
}
