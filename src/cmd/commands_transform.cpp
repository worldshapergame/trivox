// Trivox commands: copying and transforming builds. copy, cut and paste (a clipboard per player), move, clone and
// stack, rotate (tilt, roll), mirror and resize. Each reads what it moves first (as its chunks load), then works out
// where every cell goes and puts it there in one edit (undo takes it all back).
//  * Quarter turns and mirrors stay on the grid and are exact: blocks turn and mirror with the build (see
//    transform.h). Any other angle turns the build the way a grabbed body turns: it becomes one rigid body, drawn and
//    lit turned, landing on what is under it. One block alone turns in its own cell instead, as the rotation pad
//    turns it.
//  * Resizing by a whole number makes every block that many times bigger (exact); other sizes take the nearest
//    block (shrinking: what most of the blocks it covers are).
// Turning conventions: an angle is clockwise seen from the axis's end (rotate: from above, like a compass; tilt: from
// your right, so the top goes away from you; roll: as you see it).
#include "cmd/cmdutil.h"
#include "cmd/transform.h"
#include "world/world.h"
#include "build/place.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace cmd {
namespace {

constexpr double kPi = 3.14159265358979323846;

vec3 centreOf(ivec3 c) { return vec3((float)c.x + 0.5f, (float)c.y + 0.5f, (float)c.z + 0.5f); }
ivec3 bottomMiddle(ivec3 lo, ivec3 hi) { return ivec3(floordiv(lo.x + hi.x, 2), lo.y, floordiv(lo.z + hi.z, 2)); }
std::string sizeWords(ivec3 lo, ivec3 hi) {
  ivec3 d = hi - lo + ivec3(1, 1, 1);
  return std::to_string(d.x) + " × " + std::to_string(d.y) + " × " + std::to_string(d.z);
}
int axisIndex(ivec3 a) { return a.x ? 0 : a.y ? 1 : 2; }

// what a command takes: what it names (blocks of a kind: only those), else the selection
bool subject(Exec& ex, const Stmt& st, RegionP& area, bool& isSel) {
  isSel = false;
  if (!st.object) {
    Session& s = ex.session();
    if (!s.hasSel())
      return ex.fail(st.cmd->name() + " what? Select it first (select from A to B), or say what: " + st.cmd->name() + " there ..."), false;
    area = boxRegion(s.a, s.b);
    isSel = true;
    return true;
  }
  FilterP f;
  std::string where;
  if (!targetArea(ex, st, area, f, where)) return false;
  if (f) area = filterRegion(area, f, true);
  isSel = st.object->k == N::Sel;
  if (area->empty()) return ex.fail("that area is empty"), false;
  return true;
}
// the selection goes where what it held went
// (turned: the middle it turns about next time, twice over)
std::function<void(EditOp&)> selectionFollows(Exec& ex, bool isSel, ivec3 lo, ivec3 hi, std::function<void(EditOp&)> then,
                                              const ivec3* centre2 = nullptr) {
  if (!isSel) return then;
  CommandHost* host = &ex.host;
  int session = ex.ctx().session;
  bool turned = centre2 != nullptr;
  ivec3 c2 = centre2 ? *centre2 : ivec3(0, 0, 0);
  return [host, session, lo, hi, then, turned, c2](EditOp& o) {
    Session& s = host->session(session);
    if (o.undo && s.hasSel()) {
      o.undo->selMoved = true;
      o.undo->selA0 = s.a;
      o.undo->selB0 = s.b;
      o.undo->selA1 = lo;
      o.undo->selB1 = hi;
    }
    s.a = lo;
    s.b = hi;
    s.hasA = s.hasB = true;
    s.hasTurn = turned;
    s.turnLo = lo;
    s.turnHi = hi;
    s.turnCentre2 = c2;
    if (then) then(o);
  };
}

// lines of a box of cells (preview)
void boxLines(ivec3 lo, ivec3 hi, std::vector<PreviewShape>& out) {
  PreviewShape p;
  p.area = PreviewShape::RESULT;
  boxRegion(lo, hi)->outline(p.lines);
  out.push_back(std::move(p));
}

// ------------------------------------------------------------------ one edit that reads first
// Reads the area, then puts each cell where each map says (a copy each; the original stays with keep), its blocks
// turned and mirrored with it. Where the original was and no copy lands is air.
int startMapped(Exec& ex, RegionP area, std::vector<CellMap> maps, bool keep, bool skipAir, std::function<void(EditOp&)> done) {
  int64_t vol = area->volume() * (int64_t)(maps.size() + (keep ? 0 : 1));
  if (!withinLimit(ex, vol)) return RES_ERR;
  auto op = std::make_unique<EditOp>();
  op->area = area;
  op->readAir = !skipAir;
  Registry* reg = &ex.reg;
  World* w = &ex.world;
  CmdBlocks* cb = &ex.host.blocks;
  op->plan = [reg, w, cb, area, maps, keep, skipAir](EditOp& o) {
    o.list.reserve(o.read.size() * (maps.size() + 1));
    for (const CellMap& m : maps) {
      StateMap sm(*reg, m.M);
      for (auto& c : o.read) o.list.push_back({m(c.first), sm(c.second)});
    }
    // command blocks take their commands with them (each copy its own)
    if (cb->size())
      for (auto& c : o.read)
        if (const CmdBlock* b = cb->get(c.first)) {
          auto keepIt = std::make_shared<CmdBlock>(*b);
          for (const CellMap& m : maps) o.carry[m(c.first)] = keepIt;
        }
    if (keep) return;
    Reader rd(*w);  // (the world as it still is)
    std::vector<std::pair<ivec3, uint32_t>> left;
    for (auto& c : o.read) {
      if (!c.second) continue;
      bool covered = false;
      for (const CellMap& m : maps) {
        ivec3 src = m.inverse(c.first);
        if (area->contains(src, &rd) && (!skipAir || rd.get(src))) {
          covered = true;
          break;
        }
      }
      if (!covered) left.push_back({c.first, 0});
    }
    // (what it left goes first: a copy landing on it comes after)
    o.list.insert(o.list.begin(), left.begin(), left.end());
  };
  op->done = std::move(done);
  return ex.edit(std::move(op));
}

std::function<void(EditOp&)> movedReport(Exec& ex, const std::string& verb, const std::string& what) {
  Teller tell = ex.teller();
  return [tell, verb, what](EditOp& op) {
    if (!tell.any() || op.quiet) return;
    std::string s = op.changed ? verb + " " + what + " (" + plural(op.changed, "block", "blocks") + " changed)" : "Nothing to change";
    if (op.undoDropped) s += " (too big to undo)";
    tell(s, 1);
  };
}

// ------------------------------------------------------------------ copy, cut, paste
int copyOrCut(Exec& ex, const Stmt& st, bool cut) {
  RegionP area;
  bool isSel;
  if (!subject(ex, st, area, isSel)) return RES_ERR;
  if (!withinLimit(ex, area->volume())) return RES_ERR;
  bool skipAir = ex.flag("skip air") || area->readsWorld;
  ivec3 anchor = bottomMiddle(area->lo, area->hi);
  CommandHost* host = &ex.host;
  int session = ex.ctx().session;
  Teller tell = ex.teller();
  auto op = std::make_unique<EditOp>();
  op->area = area;
  op->readAir = !skipAir;
  op->record = cut;
  op->plan = [host, session, anchor, cut](EditOp& o) {
    auto clip = std::make_shared<Clipboard>();
    clip->lo = ivec3(INT32_MAX, INT32_MAX, INT32_MAX);
    clip->hi = ivec3(INT32_MIN, INT32_MIN, INT32_MIN);
    clip->cells.reserve(o.read.size());
    for (auto& c : o.read) {
      ivec3 r = c.first - anchor;
      clip->cells.push_back({r, c.second});
      for (int a = 0; a < 3; a++) {
        clip->lo[a] = std::min(clip->lo[a], r[a]);
        clip->hi[a] = std::max(clip->hi[a], r[a]);
      }
      if (c.second) {
        clip->blocks++;
        if (cut) o.list.push_back({c.first, 0});
        if (const CmdBlock* b = host->blocks.get(c.first)) clip->cmds.push_back({r, std::make_shared<CmdBlock>(*b)});
      }
    }
    if (clip->cells.empty()) {
      o.error = "there is nothing there to copy";
      return;
    }
    host->session(session).clip = clip;
  };
  op->done = [host, tell, session, cut](EditOp& o) {
    if (!tell.any() || o.quiet) return;
    auto clip = host->session(session).clip;
    if (!clip) return;
    std::string s = std::string(cut ? "Cut " : "Copied ") + plural(clip->blocks, "block", "blocks") + " (" +
                    sizeWords(clip->lo, clip->hi) + "): paste puts them where you look";
    if (o.undoDropped) s += " (too big to undo)";
    tell(s, 1);
  };
  return ex.edit(std::move(op));
}
int runCopy(Exec& ex, const Stmt& st) { return copyOrCut(ex, st, false); }
int runCut(Exec& ex, const Stmt& st) { return copyOrCut(ex, st, true); }

// clockwise seen from the axis's end: a right-handed turn about the other way
GridMap clockwise(ivec3 axis, int quarters) { return GridMap::turn(ivec3(0, 0, 0) - axis, quarters); }

// the turn and mirror a paste is given (quarter turns only)
bool pasteMap(Exec& ex, GridMap& M) {
  M = GridMap();
  if (NodeP r = ex.ph("rotated")) {
    double deg;
    if (!ex.degrees(r, deg)) return false;
    double q = deg / 90.0;
    if (std::fabs(q - std::round(q)) > 1e-6)
      return ex.fail("paste turns by quarter turns (90, 180, 270): paste it, then rotate it " + num1(deg)), false;
    ivec3 axis(0, 1, 0);
    if (NodeP a = ex.ph("around"))
      if (!ex.axis(a, axis)) return false;
    M = clockwise(axis, (int)std::lround(q));
  }
  if (NodeP m = ex.ph("mirrored")) {
    ivec3 axis;
    if (!ex.axis(m, axis)) return false;
    M = GridMap::mirror(axisIndex(axis)) * M;
  }
  return true;
}
bool pasteAt(Exec& ex, Anchor& at) {
  if (NodeP a = ex.ph("at")) return ex.pos1(a, at);
  Anchor t;
  if (!ex.there(t, true)) return ex.fail("look at where it goes, or say where: paste at there, paste on there, paste at ~ ~ ~"), false;
  at = Anchor::at(t.cell + DIRS[t.face >= 0 ? t.face : 2]);  // on the face looked at, as a block is placed
  return true;
}
int runPaste(Exec& ex, const Stmt& st) {
  (void)st;
  auto clip = ex.session().clip;
  if (!clip) return ex.fail("nothing is copied yet (copy selection, cut there...)"), RES_ERR;
  Anchor at;
  GridMap M;
  if (!pasteAt(ex, at) || !pasteMap(ex, M)) return RES_ERR;
  bool skipAir = ex.flag("skip air");
  StateMap sm(ex.reg, M);
  Edits list;
  list.reserve(clip->cells.size());
  for (auto& c : clip->cells) {
    if (!c.second && skipAir) continue;
    list.push_back({at.cell + M.apply(c.first), sm(c.second)});
  }
  Carry carry;
  for (auto& c : clip->cmds) carry[at.cell + M.apply(c.first)] = c.second;
  std::string where = " at " + fmtPos(at.cell);
  int64_t n = clip->blocks;
  return startList(ex, std::move(list), movedReport(ex, "Pasted", plural(n, "block", "blocks") + where), true, std::move(carry));
}
void previewPaste(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  (void)st;
  auto clip = ex.session().clip;
  Anchor at;
  GridMap M;
  if (!clip || !pasteAt(ex, at) || !pasteMap(ex, M)) return;
  ivec3 a = M.apply(clip->lo), b = M.apply(clip->hi);
  boxLines(at.cell + ivec3(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)),
           at.cell + ivec3(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)), out);
}

// ------------------------------------------------------------------ move, clone, stack
// how far: by a distance (5 up, 3 north + 2 east), or to a place (its bottom middle goes there)
bool distance(Exec& ex, const RegionP& area, ivec3& d, bool required) {
  d = ivec3(0, 0, 0);
  if (NodeP to = ex.ph("to")) {
    Anchor a;
    if (!ex.pos1(to, a)) return false;
    d = a.cell - bottomMiddle(area->lo, area->hi);
    return true;
  }
  if (NodeP by = ex.ph("by")) return ex.offset(by, d);
  if (required) return ex.fail("how far, which way? (5 up, by 3 north, to there)"), false;
  return true;
}
bool moveParams(Exec& ex, const Stmt& st, RegionP& area, bool& isSel, ivec3& d) {
  if (!subject(ex, st, area, isSel) || !distance(ex, area, d, true)) return false;
  if (d == ivec3(0, 0, 0)) return ex.fail("it is already there"), false;
  return true;
}
int runMove(Exec& ex, const Stmt& st) {
  RegionP area;
  bool isSel;
  ivec3 d;
  if (!moveParams(ex, st, area, isSel, d)) return RES_ERR;
  std::string what = isSel ? "the selection" : "it";
  return startMapped(ex, area, {CellMap::shift(d)}, false, ex.flag("skip air"),
                     selectionFollows(ex, isSel, area->lo + d, area->hi + d, movedReport(ex, "Moved", what + " " + fmtPos(d) + "")));
}
void previewMove(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  RegionP area;
  bool isSel;
  ivec3 d;
  if (moveParams(ex, st, area, isSel, d)) boxLines(area->lo + d, area->hi + d, out);
}

// clone: copies a distance apart (or at a place), times over
bool cloneParams(Exec& ex, const Stmt& st, RegionP& area, std::vector<ivec3>& at) {
  bool isSel;
  ivec3 d;
  if (!subject(ex, st, area, isSel) || !distance(ex, area, d, true)) return false;
  if (d == ivec3(0, 0, 0)) return ex.fail("a copy right on top of it changes nothing: say how far (10 east) or where (to there)"), false;
  double n = 1;
  if (NodeP k = ex.ph("times"))
    if (!ex.num(k, n)) return false;
  if (n < 1 || n > 1000) return ex.fail("clone 1 to 1000 times"), false;
  for (int k = 1; k <= (int)n; k++) at.push_back(d * k);
  return true;
}
int runClone(Exec& ex, const Stmt& st) {
  RegionP area;
  std::vector<ivec3> at;
  if (!cloneParams(ex, st, area, at)) return RES_ERR;
  std::vector<CellMap> maps;
  for (ivec3 d : at) maps.push_back(CellMap::shift(d));
  return startMapped(ex, area, maps, true, ex.flag("skip air"), movedReport(ex, "Cloned", at.size() == 1 ? "it" : plural((int64_t)at.size(), "copy", "copies")));
}
void previewClone(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  RegionP area;
  std::vector<ivec3> at;
  if (!cloneParams(ex, st, area, at)) return;
  for (size_t k = 0; k < at.size() && k < 32; k++) boxLines(area->lo + at[k], area->hi + at[k], out);
}

// stack: copies right next to each other, toward a direction (where you look)
bool stackParams(Exec& ex, const Stmt& st, RegionP& area, std::vector<ivec3>& at) {
  bool isSel;
  if (!subject(ex, st, area, isSel)) return false;
  double n = 1, gap = 0;
  if (NodeP k = ex.ph("times"))
    if (!ex.num(k, n)) return false;
  if (n < 1 || n > 1000) return ex.fail("stack 1 to 1000 times"), false;
  if (NodeP g = ex.ph("gap"))
    if (!ex.blocks(g, gap)) return false;
  ivec3 dir = ex.lookAxis(false);
  if (NodeP t = ex.ph("toward"))
    if (!ex.dir(t, dir)) return false;
  int a = axisIndex(dir);
  int step = area->hi[a] - area->lo[a] + 1 + (int)std::lround(gap);
  if (step <= 0) return ex.fail("the gap is too small: the copies would overlap"), false;
  for (int k = 1; k <= (int)n; k++) at.push_back(dir * (step * k));
  return true;
}
int runStack(Exec& ex, const Stmt& st) {
  RegionP area;
  std::vector<ivec3> at;
  if (!stackParams(ex, st, area, at)) return RES_ERR;
  std::vector<CellMap> maps;
  for (ivec3 d : at) maps.push_back(CellMap::shift(d));
  return startMapped(ex, area, maps, true, ex.flag("skip air"), movedReport(ex, "Stacked", plural((int64_t)at.size(), "copy", "copies")));
}
void previewStack(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  RegionP area;
  std::vector<ivec3> at;
  if (!stackParams(ex, st, area, at)) return;
  for (size_t k = 0; k < at.size() && k < 32; k++) boxLines(area->lo + at[k], area->hi + at[k], out);
}

// ------------------------------------------------------------------ rotate, tilt, roll
struct TurnParams {
  RegionP area;
  bool isSel = false;
  double deg = 90;
  ivec3 axis{0, 1, 0};
  bool hasPivot = false;
  ivec3 pivot{0, 0, 0};
  bool quarter = true;
  ivec3 centre2{0, 0, 0};  // twice the middle it turns about (no pivot)
};
bool turnParams(Exec& ex, const Stmt& st, TurnParams& p) {
  if (!subject(ex, st, p.area, p.isSel)) return false;
  p.centre2 = p.area->lo + p.area->hi + ivec3(1, 1, 1);
  if (p.isSel) {  // turned before: about the middle it had
    Session& s = ex.session();
    if (s.hasTurn && s.turnLo == p.area->lo && s.turnHi == p.area->hi) p.centre2 = s.turnCentre2;
  }
  const std::string name = st.cmd->name();
  if (NodeP b = ex.ph("by"))
    if (!ex.degrees(b, p.deg)) return false;
  if (ex.flag("counterclockwise")) p.deg = -p.deg;
  if (ex.flag("half turn")) p.deg = 180;
  // the default axis: up (rotate), your right (tilt: its top goes away from you), toward you (roll: as you see it)
  ivec3 f = ex.lookAxis(), right(-f.z, 0, f.x);
  p.axis = name == "tilt" ? right : name == "roll" ? ivec3(0, 0, 0) - f : ivec3(0, 1, 0);
  if (NodeP a = ex.ph("around")) {
    if (a->k == N::Word && (a->s == "axis" || a->s == "dir")) {
      if (!ex.axis(a, p.axis)) return false;
    } else {
      Anchor c;
      if (!ex.pos1(a, c)) return false;
      p.hasPivot = true;
      p.pivot = c.cell;
    }
  }
  if (NodeP c = ex.ph("pivot")) {
    Anchor a;
    if (!ex.pos1(c, a)) return false;
    p.hasPivot = true;
    p.pivot = a.cell;
  }
  p.deg = std::fmod(p.deg, 360.0);
  if (p.deg <= -180) p.deg += 360;
  if (p.deg > 180) p.deg -= 360;
  if (std::fabs(p.deg) < 1e-6) return ex.fail("that is no turn at all"), false;
  double q = p.deg / 90.0;
  p.quarter = std::fabs(q - std::round(q)) < 1e-6;
  return true;
}
CellMap turnMap(const TurnParams& p) {
  GridMap M = clockwise(p.axis, (int)std::lround(p.deg / 90.0));
  if (p.hasPivot) {
    CellMap c;
    c.M = M;
    c.lo = c.base = p.pivot;
    return c;
  }
  return CellMap::about(M, p.area->lo, p.area->hi, p.centre2);
}
vec4 turnQuat(const TurnParams& p) {
  vec3 a = vec3(0, 0, 0) - p.axis.f();
  return qaxis(a, (float)(p.deg * kPi / 180.0));
}
vec3 turnPivot(const TurnParams& p) {
  if (p.hasPivot) return centreOf(p.pivot);
  return p.centre2.f() * 0.5f;
}
std::string degWords(double d) { return num1(std::fabs(d)) + "°" + (d < 0 ? " counterclockwise" : ""); }

// one block turned by any angle in its own cell: what it leaves in its cell and the cells it reaches
int turnOneBlock(Exec& ex, const TurnParams& p, bool& handled) {
  handled = false;
  ivec3 cell = p.area->lo;
  Reader& rd = ex.reader();
  uint32_t s = rd.get(cell);
  if (!s) return ex.fail("there is nothing there to turn"), RES_ERR;
  float R[3][3];
  {
    vec4 q = turnQuat(p);
    vec3 c0 = qrot(q, vec3(1, 0, 0)), c1 = qrot(q, vec3(0, 1, 0)), c2 = qrot(q, vec3(0, 0, 1));
    for (int i = 0; i < 3; i++) {
      R[i][0] = c0[i];
      R[i][1] = c1[i];
      R[i][2] = c2[i];
    }
  }
  std::vector<std::pair<ivec3, Layer>> nw;
  if (!turnBlock(ex.reg, s, R, cell, nw)) return RES_OK;  // (a piece of a bigger block: the whole build turns)
  handled = true;
  // the pieces it had in the cells around come out; the new ones go in with what is there
  std::vector<std::pair<ivec3, Layer>> old;
  const BlockState& b = ex.reg.state(s);
  for (int i = 0; i < b.n; i++) {
    if (!b.l[i].xf) continue;
    Xform x = ex.reg.xform(b.l[i].xf);
    Layer base = b.l[i];
    base.xf = 0;
    for (const BuildPiece& pc : blockPieces(ex.reg, &base, 1, x, cell))
      if (pc.cell != cell)
        for (int k = 0; k < pc.n; k++) old.push_back({pc.cell, pc.l[k]});
  }
  std::vector<ivec3> cells = {cell};
  for (auto& o : old)
    if (std::find(cells.begin(), cells.end(), o.first) == cells.end()) cells.push_back(o.first);
  for (auto& n : nw)
    if (std::find(cells.begin(), cells.end(), n.first) == cells.end()) cells.push_back(n.first);
  Edits list;
  for (ivec3 c : cells) {
    Layer ls[MAX_LAYERS * 2];
    int n = 0;
    if (c != cell) {
      uint32_t cur = rd.get(c);
      const BlockState& cs = ex.reg.state(cur);
      for (int i = 0; i < cs.n; i++) {
        bool gone = false;
        for (auto& o : old) gone |= o.first == c && o.second == cs.l[i];
        if (!gone) ls[n++] = cs.l[i];
      }
    }
    for (auto& nn : nw)
      if (nn.first == c && n < MAX_LAYERS) ls[n++] = nn.second;
    list.push_back({c, n ? ex.reg.internLayers(ls, std::min(n, MAX_LAYERS)) : 0u});
  }
  return startList(ex, std::move(list), movedReport(ex, "Turned", "it " + degWords(p.deg)));
}

int runRotate(Exec& ex, const Stmt& st) {
  TurnParams p;
  if (!turnParams(ex, st, p)) return RES_ERR;
  bool skipAir = ex.flag("skip air");
  std::string what = (p.isSel ? "the selection " : "it ") + degWords(p.deg);
  if (p.quarter) {
    CellMap m = turnMap(p);
    ivec3 lo, hi;
    m.bounds(p.area->lo, p.area->hi, lo, hi);
    ivec3 c2 = p.hasPivot ? lo + hi + ivec3(1, 1, 1) : p.centre2;
    return startMapped(ex, p.area, {m}, false, skipAir, selectionFollows(ex, p.isSel, lo, hi, movedReport(ex, "Turned", what), &c2));
  }
  if (p.area->lo == p.area->hi) {  // one block: in its own cell
    bool handled;
    int r = turnOneBlock(ex, p, handled);
    if (handled || r == RES_ERR) return r;
  }
  // any other angle: the build becomes one body, turned the way a grabbed one turns
  if (!withinLimit(ex, p.area->volume())) return RES_ERR;
  auto bt = std::make_shared<BodyTurn>();
  bt->q = turnQuat(p);
  bt->pivot = turnPivot(p);
  CmdEnv* env = &ex.env;
  World* w = &ex.world;
  bool force = ex.force();
  double deg = p.deg;
  Teller tell = ex.teller();
  auto op = std::make_unique<EditOp>();
  op->area = p.area;
  op->readAir = false;
  op->plan = [env, bt, force, deg](EditOp& o) {
    if (o.read.empty()) {
      o.error = "there is nothing there to turn";
      return;
    }
    float lift = 0;
    std::string why;
    int r = env->canTurn(o.read, bt->q, bt->pivot, lift, why);
    if (r < 0) {
      o.error = "it cannot turn " + degWords(deg) + ": " + why;
      return;
    }
    if (r == 0 && !force) {
      o.error = "turned " + degWords(deg) + ", it would not fit there: something is in the way (add force to turn it anyway)";
      return;
    }
    bt->cells = o.read;
    bt->lift = lift;
    for (auto& c : o.read) o.list.push_back({c.first, 0});
  };
  CommandHost* host = &ex.host;
  int session = ex.ctx().session;
  op->applied = [env, w, bt, tell, host, session](EditOp& o) {
    bt->id = env->turnCells(bt->cells, bt->q, bt->pivot, bt->lift);
    if (!bt->id) {  // (it could not be made: the blocks go back, and there is nothing to undo)
      std::vector<uint32_t> old;
      std::vector<uint8_t> ok;
      w->setBulk(bt->cells, nullptr, &ok, &old);
      env->edited(bt->cells, old);
      Session& s = host->session(session);
      for (auto it = s.undo.begin(); it != s.undo.end(); ++it)
        if (*it == o.undo) {
          s.undoBytes -= std::min(s.undoBytes, o.undo->bytes());
          s.undo.erase(it);
          break;
        }
      o.quiet = true;
      tell("it could not be turned", 2);
      return;
    }
    if (o.undo) {
      Session& s = host->session(session);
      s.undoBytes += bt->cells.size() * 16;  // (the record holds the body's cells now)
      o.undo->body = bt;
      // its command blocks keep their commands in the body (a body's cells start at home: where they were)
      for (auto& c : o.undo->cbWas)
        if (c.second) host->blocks.parkEntry(c.first, *c.second);
    }
  };
  op->done = [tell, deg, bt](EditOp& o) {
    if (!tell.any() || o.quiet || !bt->id) return;
    std::string s = "Turned " + plural((int64_t)bt->cells.size(), "block", "blocks") + " " + degWords(deg) +
                    ": they are one body now (grab it to turn it more)";
    if (bt->lift > 0) s += ", lifted " + num1(bt->lift) + " to fit";
    if (o.undoDropped) s += " (too big to undo)";
    tell(s, 1);
  };
  return ex.edit(std::move(op));
}
void previewRotate(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  TurnParams p;
  if (!turnParams(ex, st, p)) return;
  if (p.quarter) {
    ivec3 lo, hi;
    turnMap(p).bounds(p.area->lo, p.area->hi, lo, hi);
    boxLines(lo, hi, out);
    return;
  }
  // the box turned
  vec4 q = turnQuat(p);
  vec3 c = turnPivot(p);
  vec3 a = p.area->lo.f(), b = (p.area->hi + ivec3(1, 1, 1)).f();
  vec3 k[8];
  for (int i = 0; i < 8; i++) k[i] = c + qrot(q, vec3((i & 1) ? b.x : a.x, (i & 2) ? b.y : a.y, (i & 4) ? b.z : a.z) - c);
  PreviewShape s;
  s.area = PreviewShape::RESULT;
  for (int i = 0; i < 8; i++)
    for (int bit = 1; bit < 8; bit <<= 1)
      if (!(i & bit)) {
        s.lines.push_back(k[i]);
        s.lines.push_back(k[i | bit]);
      }
  out.push_back(std::move(s));
}

// ------------------------------------------------------------------ mirror
bool mirrorParams(Exec& ex, const Stmt& st, RegionP& area, bool& isSel, CellMap& m, bool& keep) {
  if (!subject(ex, st, area, isSel)) return false;
  ivec3 f = ex.lookAxis();
  ivec3 axis(std::abs(f.z), 0, std::abs(f.x));  // your left-right
  keep = ex.flag("copy");
  int side = 0;  // a copy on that side (-1 / +1)
  if (NodeP a = ex.ph("along"))
    if (!ex.axis(a, axis)) return false;
  if (NodeP t = ex.ph("to")) {
    ivec3 d;
    if (!ex.dir(t, d)) return false;
    axis = ivec3(std::abs(d.x), std::abs(d.y), std::abs(d.z));
    side = d.x + d.y + d.z;
    keep = true;
  }
  int ai = axisIndex(axis);
  m = CellMap();
  m.M = GridMap::mirror(ai);
  // c' = 2 plane - c on the axis (in halves: plane2 is twice the plane; cells' centres c + 1/2)
  int plane2 = area->lo[ai] + area->hi[ai] + 1;
  if (side > 0) plane2 = 2 * (area->hi[ai] + 1);
  if (side < 0) plane2 = 2 * area->lo[ai];
  if (NodeP a = ex.ph("about")) {
    Anchor c;
    if (!ex.pos1(a, c)) return false;
    plane2 = 2 * c.cell[ai] + 1;
  }
  // c'[ai] = plane2 - 1 - c[ai]: as a CellMap with lo = 0, base[ai] = plane2 - 1
  m.lo = ivec3(0, 0, 0);
  m.base = ivec3(0, 0, 0);
  m.base[ai] = plane2 - 1;
  return true;
}
int runMirror(Exec& ex, const Stmt& st) {
  RegionP area;
  bool isSel, keep;
  CellMap m;
  if (!mirrorParams(ex, st, area, isSel, m, keep)) return RES_ERR;
  ivec3 lo, hi;
  m.bounds(area->lo, area->hi, lo, hi);
  std::string what = keep ? "a copy" : isSel ? "the selection" : "it";
  return startMapped(ex, area, {m}, keep, ex.flag("skip air"),
                     selectionFollows(ex, isSel && !keep, lo, hi, movedReport(ex, "Mirrored", what)));
}
void previewMirror(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  RegionP area;
  bool isSel, keep;
  CellMap m;
  if (!mirrorParams(ex, st, area, isSel, m, keep)) return;
  ivec3 lo, hi;
  m.bounds(area->lo, area->hi, lo, hi);
  boxLines(lo, hi, out);
}

// ------------------------------------------------------------------ resize
struct ResizeParams {
  RegionP area;
  bool isSel = false;
  double f[3] = {1, 1, 1};
  ivec3 o{0, 0, 0};       // what stays where it is (a cell's corner)
  ivec3 dlo, dhi;         // where it ends up
  int whole = 0;          // a whole-number scale (>= 2) on every axis: exact
};
bool resizeParams(Exec& ex, const Stmt& st, ResizeParams& p) {
  if (!subject(ex, st, p.area, p.isSel)) return false;
  ivec3 lo = p.area->lo, hi = p.area->hi, sz = hi - lo + ivec3(1, 1, 1);
  int cnt = 0;
  if (NodeP to = ex.ph("to")) {
    double d[3];
    if (!ex.size(to, d, cnt)) return false;
    if (cnt == 1) {  // the longest side becomes that
      double s = d[0] / (double)std::max(sz.x, std::max(sz.y, sz.z));
      p.f[0] = p.f[1] = p.f[2] = s;
    } else {
      for (int a = 0; a < 3; a++) p.f[a] = d[a] / (double)sz[a];
    }
  } else if (NodeP by = ex.ph("by")) {
    if (!ex.size(by, p.f, cnt)) return false;
  } else {
    return ex.fail("resize by how much? (scale selection 2, resize selection by 50%, resize selection to 20 10 20)"), false;
  }
  for (int a = 0; a < 3; a++)
    if (!(p.f[a] > 0.01 && p.f[a] <= 64)) return ex.fail("a size from 1% to 64 times"), false;
  if (std::fabs(p.f[0] - 1) < 1e-9 && std::fabs(p.f[1] - 1) < 1e-9 && std::fabs(p.f[2] - 1) < 1e-9)
    return ex.fail("that is the size it is"), false;
  p.o = ivec3(floordiv(lo.x + hi.x + 1, 2), lo.y, floordiv(lo.z + hi.z + 1, 2));  // its bottom middle stays
  if (NodeP a = ex.ph("about")) {
    Anchor c;
    if (!ex.pos1(a, c)) return false;
    p.o = c.cell;
  }
  double n = std::round(p.f[0]);
  if (n >= 2 && std::fabs(p.f[0] - n) < 1e-9 && p.f[1] == p.f[0] && p.f[2] == p.f[0]) p.whole = (int)n;
  for (int a = 0; a < 3; a++) {
    p.dlo[a] = p.o[a] + (int)std::floor((lo[a] - p.o[a]) * p.f[a] + 1e-9);
    p.dhi[a] = p.o[a] + (int)std::ceil((hi[a] + 1 - p.o[a]) * p.f[a] - 1e-9) - 1;
    if (p.dhi[a] < p.dlo[a]) p.dhi[a] = p.dlo[a];
  }
  return true;
}
int runResize(Exec& ex, const Stmt& st) {
  ResizeParams p;
  if (!resizeParams(ex, st, p)) return RES_ERR;
  int64_t dvol = (int64_t)(p.dhi.x - p.dlo.x + 1) * (p.dhi.y - p.dlo.y + 1) * (p.dhi.z - p.dlo.z + 1);
  if (!withinLimit(ex, dvol + p.area->volume())) return RES_ERR;
  bool skipAir = ex.flag("skip air");
  Registry* reg = &ex.reg;
  auto op = std::make_unique<EditOp>();
  op->area = p.area;
  op->readAir = true;
  RegionP area = p.area;
  op->plan = [reg, p, area, skipAir](EditOp& o) {
    ivec3 lo = area->lo, hi = area->hi, sz = hi - lo + ivec3(1, 1, 1);
    auto inDest = [&](ivec3 c) {
      return c.x >= p.dlo.x && c.y >= p.dlo.y && c.z >= p.dlo.z && c.x <= p.dhi.x && c.y <= p.dhi.y && c.z <= p.dhi.z;
    };
    if (p.whole) {
      int n = p.whole;
      if (!skipAir)  // each cell's n^3: air, unless a block fills it (below)
        for (auto& c : o.read) {
          ivec3 d0 = (c.first - p.o) * n + p.o;
          for (int y = 0; y < n; y++)
            for (int z = 0; z < n; z++)
              for (int x = 0; x < n; x++) o.list.push_back({d0 + ivec3(x, y, z), 0});
        }
      std::vector<std::pair<ivec3, Layer>> layers;
      ScaleSeen seen;
      for (auto& c : o.read) scaleCell(*reg, c.first, c.second, n, p.o, layers, seen);
      Edits res;
      layersToStates(*reg, layers, res);
      o.list.insert(o.list.end(), res.begin(), res.end());
    } else {
      // the nearest cell (shrinking: what most of the cells it covers hold, when they are mostly blocks)
      std::vector<uint32_t> src((size_t)sz.x * sz.y * sz.z, 0);
      auto at = [&](ivec3 c) -> uint32_t& { return src[((size_t)(c.y - lo.y) * sz.z + (size_t)(c.z - lo.z)) * sz.x + (size_t)(c.x - lo.x)]; };
      for (auto& c : o.read) at(c.first) = c.second;
      std::vector<std::pair<uint32_t, int>> votes;
      for (int y = p.dlo.y; y <= p.dhi.y; y++)
        for (int z = p.dlo.z; z <= p.dhi.z; z++)
          for (int x = p.dlo.x; x <= p.dhi.x; x++) {
            ivec3 d(x, y, z), a, b;
            for (int k = 0; k < 3; k++) {
              if (p.f[k] >= 1) {
                a[k] = b[k] = p.o[k] + (int)std::floor((d[k] + 0.5 - p.o[k]) / p.f[k]);
              } else {
                a[k] = p.o[k] + (int)std::floor((d[k] - p.o[k]) / p.f[k] + 1e-9);
                b[k] = p.o[k] + (int)std::ceil((d[k] + 1 - p.o[k]) / p.f[k] - 1e-9) - 1;
              }
              a[k] = std::max(a[k], lo[k]);
              b[k] = std::min(b[k], hi[k]);
            }
            uint32_t s = 0;
            if (a.x <= b.x && a.y <= b.y && a.z <= b.z) {
              if (a == b) {
                s = at(a);
              } else {
                votes.clear();
                int total = 0, blocks = 0;
                for (int sy = a.y; sy <= b.y; sy++)
                  for (int sz2 = a.z; sz2 <= b.z; sz2++)
                    for (int sx = a.x; sx <= b.x; sx++) {
                      uint32_t v = at(ivec3(sx, sy, sz2));
                      total++;
                      if (!v) continue;
                      blocks++;
                      bool found = false;
                      for (auto& vt : votes)
                        if (vt.first == v) { vt.second++; found = true; break; }
                      if (!found) votes.push_back({v, 1});
                    }
                if (blocks * 2 >= total && !votes.empty())
                  s = std::max_element(votes.begin(), votes.end(), [](auto& l, auto& r) { return l.second < r.second; })->first;
              }
            }
            if (s || !skipAir) o.list.push_back({d, s});
          }
    }
    // what it was outside where it ends up: air
    for (auto& c : o.read)
      if (c.second && !inDest(c.first)) o.list.insert(o.list.begin(), {c.first, 0});
  };
  std::string what = (p.isSel ? "the selection" : std::string("it")) + " to " + sizeWords(p.dlo, p.dhi);
  op->done = selectionFollows(ex, p.isSel, p.dlo, p.dhi, movedReport(ex, "Resized", what));
  return ex.edit(std::move(op));
}
void previewResize(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  ResizeParams p;
  if (resizeParams(ex, st, p)) boxLines(p.dlo, p.dhi, out);
}

}  // namespace

// ------------------------------------------------------------------ the table
void addTransformCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef c) { out.push_back(std::move(c)); };
  const std::string skip = "skip air|ignore air|no air|without air|keep what is there";
  {
    CmdDef c;
    c.names = "copy|cp";
    c.group = "Copy & transform";
    c.help = "copies blocks (the selection when nothing is named): paste puts them somewhere else";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.flags = {skip, "force"};
    c.examples = {"copy selection", "copy", "copy all glass in selection", "copy from 0 40 0 to 10 50 10"};
    c.more = "the copy keeps where its bottom middle was: paste at a place puts that there. Air comes along (paste "
             "clears what is in the way) unless you copy with skip air, or copy blocks of a kind";
    c.run = runCopy;
    add(c);
  }
  {
    CmdDef c;
    c.names = "cut";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "copies blocks and takes them away (paste puts them back somewhere)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.flags = {skip, "force"};
    c.examples = {"cut selection", "cut there", "cut all lanterns in selection"};
    c.run = runCut;
    add(c);
  }
  {
    CmdDef c;
    c.names = "paste";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "puts what was copied where you look (or at a place), turned or mirrored if you like";
    c.phrases = {P("at|on|onto", K_POS, false, true, "place"), P("rotated|turned", K_ANGLE, false, false, "a quarter turn"),
                 P("around|about", K_AXIS, false, false, "axis"), P("mirrored|flipped", K_AXIS, false, false, "axis")};
    c.flags = {skip, "force"};
    c.examples = {"paste", "paste on there", "paste at ~ ~ ~5", "paste rotated 90", "paste mirrored left-right skip air"};
    c.run = runPaste;
    c.preview = previewPaste;
    add(c);
  }
  {
    CmdDef c;
    c.names = "move|shift|slide|push blocks";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "moves blocks (the selection when nothing is named) by a distance or to a place";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_POS, false, true, "how far (5 up, 3 north)"), P("to|onto", K_POS, false, false, "place")};
    c.flags = {skip, "force"};
    c.examples = {"move selection 5 up", "move selection by 3 north + 2 east", "move there 1 west", "move selection to there",
                  "move all ice in selection 2 down"};
    c.more = "the selection moves with what it held. to a place: its bottom middle goes there";
    c.run = runMove;
    c.preview = previewMove;
    add(c);
  }
  {
    CmdDef c;
    c.names = "clone|duplicate|repeat copy";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "copies blocks a distance away, as many times as you like (the original stays)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_POS, false, true, "how far (10 east)"), P("to|at|onto", K_POS, false, false, "place"),
                 P("times", K_NUM, false, true, "how many copies")};
    c.flags = {"times|time|x|copies", skip, "force"};
    c.examples = {"clone selection 10 east", "clone selection to there", "clone selection 8 north 5 times", "clone there 2 up 10 times"};
    c.run = runClone;
    c.preview = previewClone;
    add(c);
  }
  {
    CmdDef c;
    c.names = "stack|tile|array";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "repeats blocks right next to themselves, toward where you look (or a direction)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("times", K_NUM, false, true, "how many copies"), P("toward|towards|going", K_DIR, false, true, "direction"),
                 P("gap|spacing|apart", K_NUM, false, false, "blocks between")};
    c.flags = {"times|time|x|copies", skip, "force"};
    c.examples = {"stack selection 5", "stack selection 3 up", "stack selection 10 times north gap 2"};
    c.run = runStack;
    c.preview = previewStack;
    add(c);
  }
  const char* turnMore =
      "quarter turns (90, 180, 270) stay on the grid and are exact: every block turns with the build. Any other angle "
      "turns it the way a grabbed thing turns: it becomes one body, drawn turned, landing on what is under it (lifted "
      "if it has to be). One block alone turns in its own cell, as the rotation pad turns it. Angles are clockwise "
      "seen from the axis's end";
  {
    CmdDef c;
    c.names = "rotate|turn|spin|rot";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "turns blocks (the selection when nothing is named) about their middle, clockwise seen from above";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_ANGLE, false, true, "angle (90 when not given)"), P("around|about|on", K_AXIS | K_POS, false, false, "axis or place"),
                 P("pivot|centered on|centred on", K_POS, false, false, "place")};
    c.flags = {"clockwise|cw|right", "counterclockwise|anticlockwise|counter clockwise|ccw|left", "half turn|half", skip, "force"};
    c.examples = {"rotate selection 90", "rotate selection", "turn selection left", "rotate selection 180 around x",
                  "rotate selection 30", "rotate there 45", "rotate selection 90 around there"};
    c.more = turnMore;
    c.run = runRotate;
    c.preview = previewRotate;
    add(c);
  }
  {
    CmdDef c;
    c.names = "tilt|pitch|tip";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "tips blocks over: their top goes away from you (a negative angle: toward you)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_ANGLE, false, true, "angle (90 when not given)"), P("around|about|on", K_AXIS | K_POS, false, false, "axis or place"),
                 P("pivot|centered on|centred on", K_POS, false, false, "place")};
    c.flags = {"clockwise|cw|away", "counterclockwise|anticlockwise|ccw|toward me|back", skip, "force"};
    c.examples = {"tilt selection 90", "tilt selection 15", "tilt there 30 back"};
    c.more = turnMore;
    c.run = runRotate;
    c.preview = previewRotate;
    add(c);
  }
  {
    CmdDef c;
    c.names = "roll|bank";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "rolls blocks clockwise as you see them (a negative angle or left: the other way)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_ANGLE, false, true, "angle (90 when not given)"), P("around|about|on", K_AXIS | K_POS, false, false, "axis or place"),
                 P("pivot|centered on|centred on", K_POS, false, false, "place")};
    c.flags = {"clockwise|cw|right", "counterclockwise|anticlockwise|ccw|left", skip, "force"};
    c.examples = {"roll selection 90", "roll there 20 left"};
    c.more = turnMore;
    c.run = runRotate;
    c.preview = previewRotate;
    add(c);
  }
  {
    CmdDef c;
    c.names = "mirror|flip|reflect";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "mirrors blocks (the selection when nothing is named): left-right as you see them, along an axis, or a "
             "copy onto one side";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("along|across", K_AXIS, false, true, "axis"), P("to|toward|towards|onto", K_DIR, false, false, "side (a mirrored copy there)"),
                 P("about|around|through", K_POS, false, false, "place the mirror goes through")};
    c.flags = {"copy|keep|keep original|both|double", skip, "force"};
    c.examples = {"mirror selection", "mirror selection vertically", "mirror selection along x", "mirror selection to the east",
                  "flip there up-down", "mirror selection north-south about here copy"};
    c.more = "every block is mirrored too: stairs face the other way, a mirrored block is the mirror image of its shape. "
             "to a side: a mirrored copy on that side, the original stays (build one half, mirror it to the other)";
    c.run = runMirror;
    c.preview = previewMirror;
    add(c);
  }
  {
    CmdDef c;
    c.names = "resize|scale|stretch|enlarge|magnify";
    c.group = "Copy & transform";
    c.effect = O_DESTROYS;
    c.help = "makes blocks (the selection when nothing is named) bigger or smaller, from their bottom middle";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("by", K_SIZE, false, true, "how many times (2, 50%, 2 1 1)"), P("to", K_SIZE, false, false, "size (20, 20 10 20)"),
                 P("about|from|around|anchored at", K_POS, false, false, "place that stays")};
    c.flags = {"times|x", skip, "force"};
    c.examples = {"scale selection 2", "resize selection by 50%", "resize selection to 20 10 20", "stretch selection by 1 2 1",
                  "scale there 3"};
    c.more = "a whole number makes every block that many times bigger, exactly (a slab twice as big is a slab two blocks "
             "wide); other sizes take the nearest block, and shrinking keeps what most of the blocks were";
    c.run = runResize;
    c.preview = previewResize;
    add(c);
  }
}

}  // namespace cmd
