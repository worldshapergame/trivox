// Trivox commands: copying and transforming builds. copy, cut and paste (a clipboard per player), move, clone and
// stack, rotate (tilt, roll), mirror and resize. Each reads what it moves first (as its chunks load), then works out
// where every cell goes and puts it there in one edit (undo takes it all back).
//  * Quarter turns and mirrors stay on the grid and are exact: blocks turn and mirror with the build (see
//    transform.h). Any other angle turns the build the way a grabbed body turns: it becomes one rigid body, drawn and
//    lit turned, landing on what is under it. One block alone turns in its own cell instead, as the rotation pad
//    turns it.
//  * Resizing by a whole number makes every block that many times bigger (exact); other sizes take the nearest
//    block (shrinking: what most of the blocks it covers are).
//  * paste turned by any angle, sized or in copies lands as the Select tool stamps a floating copy (build/select.h):
//    Exact (every block keeps its exact turn, size and offset) unless stepped, or carved out of what is there.
// Turning conventions: an angle is clockwise seen from the axis's end (rotate: from above, like a compass; tilt: from
// your right, so the top goes away from you; roll: as you see it).
#include "cmd/cmdutil.h"
#include "cmd/transform.h"
#include "world/world.h"
#include "build/carve.h"
#include "build/place.h"
#include "build/select.h"
#include "build/shaper.h"
#include "build/truder.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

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
    clip->hasFrom = true;
    clip->from = anchor;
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

// How a paste lands. On the grid (quarter turns and mirrors, its own size, one copy): cell for cell, exactly as
// copied, its air and command blocks too. Any other turn, a size, copies or carving: as the Select tool stamps a
// floating copy (the same moves: build::anchorMove, floatMoves), each block Exact (its exact turn, size and offset)
// unless stepped; carving cuts the copy's shape out of what is there. Air and command blocks stay behind then.
constexpr int kPasteCopiesMost = 64;
constexpr size_t kPasteCutsMost = 16384;      // block shapes a carving paste cuts with (as the Select tool's Carve)
constexpr int64_t kPasteBlocksMost = 1000000;  // blocks all its copies hold
constexpr size_t kPasteCarveCells = 4000000;   // cells a carving paste looks at
struct PastePlan {
  bool grid = true;
  GridMap M;                       // (on the grid)
  std::vector<build::Move> moves;  // (off it: each copy's, from the copy's cells, relative to its anchor)
  bool carve = false, stepped = false, smear = false;
  int copies = 1;
  std::string words;               // what it was told, for the report ("turned 30, sized 2, 3 copies")
};
void mul3(const double A[3][3], const double B[3][3], double O[3][3]) {
  double T[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) T[i][j] = A[i][0] * B[0][j] + A[i][1] * B[1][j] + A[i][2] * B[2][j];
  std::memcpy(O, T, sizeof T);
}
bool pastePlan(Exec& ex, const Clipboard& clip, ivec3 at, PastePlan& p) {
  p = PastePlan();
  auto say = [&](const std::string& w) { p.words += (p.words.empty() ? "" : ", ") + w; };
  double R[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  if (NodeP r = ex.ph("rotated")) {
    double deg;
    if (!ex.degrees(r, deg)) return false;
    ivec3 axis(0, 1, 0);
    if (NodeP a = ex.ph("around"))
      if (!ex.axis(a, axis)) return false;
    const double q = deg / 90.0;
    if (std::fabs(q - std::round(q)) <= 1e-6) p.M = clockwise(axis, (int)std::lround(q));
    else p.grid = false;
    // clockwise seen from the axis's end: a right-handed turn about the other way (as clockwise() turns)
    const build::Move t = build::Move::turnAbout(build::D3(), build::D3(0 - axis.x, 0 - axis.y, 0 - axis.z), deg);
    std::memcpy(R, t.R, sizeof R);
    say("turned " + num1(deg));
  }
  if (NodeP m = ex.ph("mirrored")) {
    ivec3 axis;
    if (!ex.axis(m, axis)) return false;
    p.M = GridMap::mirror(axisIndex(axis)) * p.M;
    const build::Move f = build::Move::mirrorAcross(build::D3(), build::D3(axis.x, axis.y, axis.z));
    mul3(f.R, R, R);
    say("mirrored");
  }
  double size = 1;
  if (NodeP n = ex.ph("sized")) {
    double v[3];
    int cnt;
    if (!ex.size(n, v, cnt)) return false;
    for (int k = 1; k < cnt; k++)
      if (std::fabs(v[k] - v[0]) > 1e-9) return ex.fail("paste sizes it the same every way: one number (paste sized 2)"), false;
    size = v[0];
    if (!(size >= 1.0 / 16 - 1e-9 && size <= 8 + 1e-9)) return ex.fail("paste sized from 1/16 to 8 times"), false;
    if (std::fabs(size - 1) > 1e-9) {
      p.grid = false;
      say("sized " + num1(size));
    }
  }
  if (NodeP n = ex.ph("copies")) {
    double c;
    if (!ex.num(n, c)) return false;
    if (std::fabs(c - std::round(c)) > 1e-9 || std::fabs(c) > kPasteCopiesMost)
      return ex.fail("copies: a whole number from -" + std::to_string(kPasteCopiesMost) + " to " + std::to_string(kPasteCopiesMost) +
                     " (+5: five copies from where it was copied to here, -5: five steps on from here)"), false;
    p.copies = (int)std::lround(c);
    if (p.copies == 0 || p.copies == -1) p.copies = 1;
    if (p.copies != 1) {
      if (!clip.hasFrom) return ex.fail("copies spread from where it was copied: copy it again"), false;
      p.grid = false;
      say(std::to_string(std::abs(p.copies)) + (p.copies > 0 ? " copies" : " steps"));
    }
  }
  // smeared: a copy at every block of the way from where it was copied to here (the smear command, or the flag)
  p.smear = ex.flag("smeared") || (ex.st.cmd && ex.st.cmd->name() == "smear");
  if (p.smear) {
    if (!clip.hasFrom) return ex.fail("a smear runs from where it was copied: copy it again"), false;
    p.grid = false;
    say("smeared");
  }
  p.carve = ex.flag("carving");
  p.stepped = ex.flag("stepped");
  if (p.carve) p.grid = false;
  if (p.grid) return true;
  const double I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  const build::Move to = build::anchorMove(at, R, size);
  p.moves = build::floatMoves(build::anchorMove(clip.from, I, 1), to, p.copies, p.smear);
  return true;
}
// the cells a move takes the box lo..hi (cells, both in) to
void movedBox(const build::Move& m, ivec3 lo, ivec3 hi, ivec3& a, ivec3& b) {
  double mn[3] = {1e300, 1e300, 1e300}, mx[3] = {-1e300, -1e300, -1e300};
  for (int k = 0; k < 8; k++) {
    const build::D3 q = m.apply(build::D3((k & 1) ? hi.x + 1 : lo.x, (k & 2) ? hi.y + 1 : lo.y, (k & 4) ? hi.z + 1 : lo.z));
    for (int i = 0; i < 3; i++) mn[i] = std::min(mn[i], q[i]), mx[i] = std::max(mx[i], q[i]);
  }
  a = ivec3((int)std::floor(mn[0] + 1e-6), (int)std::floor(mn[1] + 1e-6), (int)std::floor(mn[2] + 1e-6));
  b = ivec3((int)std::ceil(mx[0] - 1e-6) - 1, (int)std::ceil(mx[1] - 1e-6) - 1, (int)std::ceil(mx[2] - 1e-6) - 1);
}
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

bool pasteAt(Exec& ex, Anchor& at) {
  if (NodeP a = ex.ph("at")) return ex.pos1(a, at);
  Anchor t;
  if (!ex.there(t, true)) return ex.fail("look at where it goes, or say where: paste at there, paste on there, paste at ~ ~ ~"), false;
  at = Anchor::at(t.cell + DIRS[t.face >= 0 ? t.face : 2]);  // on the face looked at, as a block is placed
  return true;
}
// carving with the copy: each of its blocks' shapes, under each move, cut out of what is there (smooth: the blocks
// they cross are carved to them exactly; stepped: whole blocks whose middle is inside)
int pasteCarve(Exec& ex, const Clipboard& clip, const PastePlan& p, const std::string& where) {
  Registry* reg = &ex.reg;
  std::vector<build::Cut> base;
  std::unordered_set<uint64_t> seen;
  for (auto& e : clip.cells) {
    if (!e.second) continue;
    const BlockState& bs = reg->state(e.second);
    for (int i = 0; i < bs.n; i++) {
      build::Cut c;
      if (build::layerCut(*reg, bs.l[i], e.first, c) && seen.insert(cutKey(c)).second) base.push_back(c);
    }
  }
  if (base.empty()) return ex.fail("nothing in the copy can carve (markers and carved blocks do not)"), RES_ERR;
  if (base.size() * p.moves.size() > kPasteCutsMost)
    return ex.fail("too big to carve with: " + std::to_string(kPasteCutsMost) + " block shapes at most (a smaller copy, or fewer copies)"), RES_ERR;
  auto cuts = std::make_shared<std::vector<build::Cut>>();
  cuts->reserve(base.size() * p.moves.size());
  for (const build::Move& m : p.moves)
    for (const build::Cut& b0 : base) {
      build::Cut c = build::movedCut(b0, m);
      c.keep = false;
      build::cutSteps(c);
      cuts->push_back(c);
    }
  // which cuts reach each cell (in the order they were made)
  auto reach = std::make_shared<std::unordered_map<ivec3, std::vector<uint32_t>, IVec3Hash>>();
  std::vector<ivec3> cells;
  for (size_t i = 0; i < cuts->size(); i++) {
    ivec3 lo, hi;
    build::cutCells(*reg, (*cuts)[i], lo, hi);
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++) {
          const ivec3 q(x, y, z);
          if (build::cutCellSide((*cuts)[i], q) < 0) continue;
          auto& v = (*reach)[q];
          if (v.empty()) cells.push_back(q);
          v.push_back((uint32_t)i);
        }
    if (cells.size() > kPasteCarveCells) return ex.fail("too big to carve with (" + std::to_string(kPasteCarveCells) + " cells at most)"), RES_ERR;
  }
  if (cells.empty()) return ex.fail("nothing to carve there"), RES_ERR;
  const bool stepped = p.stepped;
  auto fn = [cuts, reach, reg, stepped](ivec3 q, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    auto it = reach->find(q);
    if (it == reach->end()) return false;
    uint32_t s = cur;
    for (uint32_t i : it->second) {
      const build::Cut& c = (*cuts)[i];
      if (stepped) {
        if (build::insideCut(*reg, c, build::D3(q.x + 0.5, q.y + 0.5, q.z + 0.5))) s = 0;
      } else {
        uint32_t o = s;
        if (build::carveState(*reg, s, q, c, o)) s = o;
      }
      if (!s) break;
    }
    if (s == cur) return false;
    out = s;
    return true;
  };
  return startArea(ex, cellsRegion(cells), fn, reporter(ex, "Carved", " out with the copy" + where));
}
int runPaste(Exec& ex, const Stmt& st) {
  (void)st;
  auto clip = ex.session().clip;
  if (!clip) return ex.fail("nothing is copied yet (copy selection, cut there...)"), RES_ERR;
  Anchor at;
  PastePlan p;
  if (!pasteAt(ex, at) || !pastePlan(ex, *clip, at.cell, p)) return RES_ERR;
  std::string where = " at " + fmtPos(at.cell);
  if (!p.words.empty()) where += " (" + p.words + ")";
  if (p.grid) {
    bool skipAir = ex.flag("skip air");
    StateMap sm(ex.reg, p.M);
    Edits list;
    list.reserve(clip->cells.size());
    for (auto& c : clip->cells) {
      if (!c.second && skipAir) continue;
      list.push_back({at.cell + p.M.apply(c.first), sm(c.second)});
    }
    Carry carry;
    for (auto& c : clip->cmds) carry[at.cell + p.M.apply(c.first)] = c.second;
    int64_t n = clip->blocks;
    return startList(ex, std::move(list), movedReport(ex, "Pasted", plural(n, "block", "blocks") + where), true, std::move(carry));
  }
  if (p.moves.empty()) return ex.fail("too many copies"), RES_ERR;
  if (clip->blocks * (int64_t)p.moves.size() > kPasteBlocksMost)
    return ex.fail("that is more than " + std::to_string(kPasteBlocksMost) + " blocks: fewer copies, or a smaller copy"), RES_ERR;
  if (p.carve) return pasteCarve(ex, *clip, p, where);
  build::Cells src;
  src.reserve((size_t)clip->blocks);
  for (auto& c : clip->cells)
    if (c.second) src.push_back(c);
  if (src.empty()) return ex.fail("the copy holds only air"), RES_ERR;
  build::Cells cells;
  build::Report rep;
  build::stamp(ex.reg, src, p.moves, p.stepped ? build::How::Stepped : build::How::Exact, cells, &rep);
  Edits list(cells.begin(), cells.end());
  std::string note;
  if (rep.merged) note += ", " + plural(rep.merged, "piece", "pieces") + " merged (more than 4 blocks in a cell)";
  if (rep.tooBig) note += ", " + plural(rep.tooBig, "block", "blocks") + " at their biggest";
  return startList(ex, std::move(list), movedReport(ex, "Pasted", plural(clip->blocks * (int64_t)p.moves.size(), "block", "blocks") + where + note));
}
void previewPaste(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  (void)st;
  auto clip = ex.session().clip;
  Anchor at;
  PastePlan p;
  if (!clip || !pasteAt(ex, at) || !pastePlan(ex, *clip, at.cell, p)) return;
  if (p.grid) {
    ivec3 a = p.M.apply(clip->lo), b = p.M.apply(clip->hi);
    boxLines(at.cell + ivec3(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)),
             at.cell + ivec3(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)), out);
    return;
  }
  for (size_t k = 0; k < p.moves.size() && k < 32; k++) {
    ivec3 a, b;
    movedBox(p.moves[k], clip->lo, clip->hi, a, b);
    boxLines(a, b, out);
  }
}

// ------------------------------------------------------------------ stamp: copy and paste in one
// stamp <area> at <place> [turned, around, mirrored, sized, copies] [stepped|carved|skip air]: what the area holds
// lands at the place as paste lands a copy (its bottom middle there), without touching anyone's clipboard (command
// blocks and mods: game.stamp). One edit: it reads the area (carved: and each copy's box where it lands), then
// works out every cell.
int runStamp(Exec& ex, const Stmt& st) {
  RegionP area;
  bool isSel;
  if (!subject(ex, st, area, isSel)) return RES_ERR;
  Anchor at;
  if (!pasteAt(ex, at)) return RES_ERR;
  const ivec3 anchor = bottomMiddle(area->lo, area->hi);
  Clipboard shape;  // (where it was and its box: all pastePlan reads)
  shape.hasFrom = true;
  shape.from = anchor;
  shape.lo = area->lo - anchor;
  shape.hi = area->hi - anchor;
  auto p = std::make_shared<PastePlan>();
  if (!pastePlan(ex, shape, at.cell, *p)) return RES_ERR;
  if (!p->grid && p->moves.empty()) return ex.fail("too many copies"), RES_ERR;
  const bool skipAir = ex.flag("skip air") || !p->grid;
  RegionP reads = area;
  if (p->carve)
    for (const build::Move& m : p->moves) {
      ivec3 a, c;
      movedBox(m, shape.lo, shape.hi, a, c);
      reads = unionRegion(reads, boxRegion(a - ivec3(1, 1, 1), c + ivec3(1, 1, 1)));
    }
  auto op = std::make_unique<EditOp>();
  op->area = reads;
  op->readAir = !skipAir;
  Registry* reg = &ex.reg;
  World* w = &ex.world;
  CmdBlocks* cb = &ex.host.blocks;
  const ivec3 to = at.cell;
  op->plan = [reg, w, cb, area, anchor, to, p](EditOp& o) {
    Reader rd(*w);
    std::vector<std::pair<ivec3, uint32_t>> src;  // (relative to the anchor)
    int64_t blocks = 0;
    for (auto& c : o.read)
      if (area->contains(c.first, &rd)) {
        src.push_back({c.first - anchor, c.second});
        blocks += c.second != 0;
      }
    if (!blocks) {
      o.error = "there is nothing there to stamp";
      return;
    }
    if (p->grid) {
      StateMap sm(*reg, p->M);
      for (auto& c : src) o.list.push_back({to + p->M.apply(c.first), sm(c.second)});
      if (cb->size())
        for (auto& c : src)
          if (const CmdBlock* k = cb->get(c.first + anchor)) o.carry[to + p->M.apply(c.first)] = std::make_shared<CmdBlock>(*k);
      return;
    }
    if (blocks * (int64_t)p->moves.size() > kPasteBlocksMost) {
      o.error = "that is more than " + std::to_string(kPasteBlocksMost) + " blocks: fewer copies, or a smaller area";
      return;
    }
    build::Cells solid;
    solid.reserve((size_t)blocks);
    for (auto& c : src)
      if (c.second) solid.push_back(c);
    if (!p->carve) {
      build::Cells cells;
      build::stamp(*reg, solid, p->moves, p->stepped ? build::How::Stepped : build::How::Exact, cells);
      o.list.assign(cells.begin(), cells.end());
      return;
    }
    // carved: each block shape under each move, cut out of what is where it lands (as it was read)
    std::vector<build::Cut> base;
    std::unordered_set<uint64_t> seen;
    for (auto& e : solid) {
      const BlockState& bs = reg->state(e.second);
      for (int i = 0; i < bs.n; i++) {
        build::Cut c;
        if (build::layerCut(*reg, bs.l[i], e.first, c) && seen.insert(cutKey(c)).second) base.push_back(c);
      }
    }
    if (base.size() * p->moves.size() > kPasteCutsMost) {
      o.error = "too big to carve with: " + std::to_string(kPasteCutsMost) + " block shapes at most";
      return;
    }
    std::unordered_map<ivec3, uint32_t, IVec3Hash> now;
    for (auto& c : o.read) now[c.first] = c.second;
    std::unordered_map<ivec3, uint32_t, IVec3Hash> out;
    std::vector<ivec3> order;
    for (const build::Move& m : p->moves)
      for (const build::Cut& b0 : base) {
        build::Cut c = build::movedCut(b0, m);
        c.keep = false;
        build::cutSteps(c);
        ivec3 lo, hi;
        build::cutCells(*reg, c, lo, hi);
        for (int y = lo.y; y <= hi.y; y++)
          for (int z = lo.z; z <= hi.z; z++)
            for (int x = lo.x; x <= hi.x; x++) {
              const ivec3 q(x, y, z);
              auto o1 = out.find(q);
              uint32_t s = 0;
              if (o1 != out.end()) s = o1->second;
              else {
                auto n = now.find(q);
                s = n == now.end() ? 0 : n->second;
              }
              if (!s || build::cutCellSide(c, q) < 0) continue;
              uint32_t r = s;
              if (p->stepped) {
                if (build::insideCut(*reg, c, build::D3(x + 0.5, y + 0.5, z + 0.5))) r = 0;
              } else if (!build::carveState(*reg, s, q, c, r)) {
                continue;
              }
              if (r == s) continue;
              if (o1 == out.end()) order.push_back(q);
              out[q] = r;
            }
        if (order.size() > kPasteCarveCells) {
          o.error = "too big to carve with (" + std::to_string(kPasteCarveCells) + " cells at most)";
          return;
        }
      }
    for (ivec3 q : order) o.list.push_back({q, out[q]});
  };
  std::string what = " at " + fmtPos(to);
  if (!p->words.empty()) what += " (" + p->words + ")";
  op->done = movedReport(ex, p->carve ? "Carved with" : "Stamped", "it" + what);
  return ex.edit(std::move(op));
}
void previewStamp(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  RegionP area;
  bool isSel;
  Anchor at;
  if (!subject(ex, st, area, isSel) || !pasteAt(ex, at)) return;
  const ivec3 anchor = bottomMiddle(area->lo, area->hi);
  Clipboard shape;
  shape.hasFrom = true;
  shape.from = anchor;
  shape.lo = area->lo - anchor;
  shape.hi = area->hi - anchor;
  PastePlan p;
  if (!pastePlan(ex, shape, at.cell, p)) return;
  if (p.grid) {
    ivec3 a = p.M.apply(shape.lo), c = p.M.apply(shape.hi);
    boxLines(at.cell + ivec3(std::min(a.x, c.x), std::min(a.y, c.y), std::min(a.z, c.z)),
             at.cell + ivec3(std::max(a.x, c.x), std::max(a.y, c.y), std::max(a.z, c.z)), out);
    return;
  }
  for (size_t k = 0; k < p.moves.size() && k < 32; k++) {
    ivec3 a, c;
    movedBox(p.moves[k], shape.lo, shape.hi, a, c);
    boxLines(a, c, out);
  }
}

// ------------------------------------------------------------------ extrude (WorldShaper's truder, as Face does it)
constexpr int kExtrudeReach = 48;     // the face is looked for this far round the place, in its plane
constexpr int kExtrudeDepthMost = 32;  // layers at most
// what a pushed face may fill without overwrite, and what is no part of a face: air, liquids, gas, fire
bool extrudeSoft(const Registry& reg, uint32_t s) {
  if (!s) return true;
  const BlockState& b = reg.state(s);
  return b.physics == Physics::Liquid || b.physics == Physics::Gas || b.physics == Physics::Fire;
}
int runExtrude(Exec& ex, const Stmt& st) {
  std::string typed = st.verb;
  for (auto& ch : typed) ch = (char)std::tolower((unsigned char)ch);
  bool pull = typed.rfind("pull", 0) == 0 || ex.flag("inward");
  // where, and which side of it
  Anchor at;
  if (NodeP a = ex.ph("at")) {
    if (!ex.pos1(a, at)) return RES_ERR;
  } else if (!ex.there(at, true)) {
    return ex.fail("look at a face, or say where: extrude face at there by 2, extrude face at 0 40 0 facing up");
  }
  int face = at.face;
  if (NodeP f = ex.ph("facing")) {
    ivec3 d;
    if (!ex.dir(f, d)) return RES_ERR;
    face = -1;
    for (int i = 0; i < 6; i++)
      if (DIRS[i].x == d.x && DIRS[i].y == d.y && DIRS[i].z == d.z) face = i;
    if (face < 0) return ex.fail("facing one way: up, down, north, south, east or west");
  }
  if (face < 0) return ex.fail("which side of it: extrude face at 0 40 0 facing up");
  double depthD = 1;
  if (NodeP b = ex.ph("by")) {
    if (!ex.num(b, depthD)) return RES_ERR;
    if (depthD < 0) {
      pull = !pull;
      depthD = -depthD;
    }
  }
  const int depth = (int)std::lround(depthD);
  if (depth < 1 || depth > kExtrudeDepthMost) return ex.fail("from 1 to " + std::to_string(kExtrudeDepthMost) + " layers");
  build::FacePart part = build::FacePart::Whole;
  if (ex.flag("edges")) part = build::FacePart::Edges;
  else if (ex.flag("inside")) part = build::FacePart::Inside;
  else if (ex.flag("border")) part = build::FacePart::Border;
  const bool diagonal = ex.flag("diagonal"), overwrite = ex.flag("overwrite");
  BlockP blk;
  if (NodeP w = ex.ph("with")) {
    if (!ex.block(w, blk)) return RES_ERR;
    if (blk->air) return ex.fail("push it out with a block (pull face takes blocks away)");
  }
  const bool copying = !blk || ex.flag("copying");  // (no block named: each cell's own block)
  // the box it reads: the face's plane round the place, a cell more for a border, and depth layers either way
  const ivec3 c0 = at.cell;
  const int ax = face / 2;
  ivec3 lo = c0 - ivec3(kExtrudeReach + 1, kExtrudeReach + 1, kExtrudeReach + 1);
  ivec3 hi = c0 + ivec3(kExtrudeReach + 1, kExtrudeReach + 1, kExtrudeReach + 1);
  (ax == 0 ? lo.x : ax == 1 ? lo.y : lo.z) = (ax == 0 ? c0.x : ax == 1 ? c0.y : c0.z) - depth;
  (ax == 0 ? hi.x : ax == 1 ? hi.y : hi.z) = (ax == 0 ? c0.x : ax == 1 ? c0.y : c0.z) + depth;
  auto op = std::make_unique<EditOp>();
  op->area = boxRegion(lo, hi);
  op->readAir = false;
  Registry* reg = &ex.reg;
  op->plan = [reg, lo, hi, c0, face, ax, depth, part, diagonal, overwrite, copying, pull, blk](EditOp& o) {
    std::unordered_map<ivec3, uint32_t, IVec3Hash> now;
    for (auto& c : o.read) now[c.first] = c.second;
    auto get = [&](ivec3 c) {
      auto it = now.find(c);
      return it == now.end() ? 0u : it->second;
    };
    auto inPlane = [&](ivec3 c) {  // (within reach of the place, in its plane)
      const ivec3 d = c - c0;
      return (ax == 0 || std::abs(d.x) <= kExtrudeReach) && (ax == 1 || std::abs(d.y) <= kExtrudeReach) &&
             (ax == 2 || std::abs(d.z) <= kExtrudeReach) && c.x >= lo.x && c.y >= lo.y && c.z >= lo.z && c.x <= hi.x &&
             c.y <= hi.y && c.z <= hi.z;
    };
    auto solid = [&](ivec3 c) { return inPlane(c) && !extrudeSoft(*reg, get(c)); };
    build::FaceRegion r;
    std::string why;
    const size_t cap = (size_t)(2 * kExtrudeReach + 1) * (size_t)(2 * kExtrudeReach + 1);
    if (!solid(c0) || !build::findFace(solid, c0, face, diagonal, cap, r, &why)) {
      o.error = !solid(c0) ? "there is no block there to push or pull" : why.empty() ? "that side is not open" : why;
      return;
    }
    const std::vector<ivec3> cells = build::facePart(r, part, diagonal);
    if (cells.empty()) {
      o.error = "that part of the face has no cells";
      return;
    }
    if (pull) {
      for (ivec3 c : build::pullIn(r, cells, depth)) {
        const uint32_t s = get(c);
        if (s && !extrudeSoft(*reg, s)) o.list.push_back({c, 0});
      }
      return;
    }
    const build::Push p = build::pushOut(r, cells, depth);
    for (size_t i = 0; i < p.cells.size(); i++) {
      const ivec3 c = p.cells[i];
      if (!overwrite && !extrudeSoft(*reg, get(c))) continue;
      uint32_t s = copying ? get(p.from[i]) : blk->stateAt(*reg, c, lo, hi);
      if (!s || s == BlockVal::KEEP) continue;
      o.list.push_back({c, s});
    }
  };
  std::string what = std::string(pull ? "in " : "out ") + plural(depth, "layer", "layers") + " at " + fmtPos(c0);
  op->done = movedReport(ex, pull ? "Pulled the face" : "Pushed the face", what);
  return ex.edit(std::move(op));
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
    c.help = "puts what was copied where you look (or at a place): turned any way, sized, in copies, or carved out";
    c.phrases = {P("at|on|onto", K_POS, false, true, "place"), P("rotated|turned", K_ANGLE, false, false, "angle"),
                 P("around|about", K_AXIS, false, false, "axis"), P("mirrored|flipped", K_AXIS, false, false, "axis"),
                 P("sized|scaled", K_SIZE, false, false, "how many times as big (1/16 to 8)"),
                 P("copies", K_NUM, false, false, "+N from where it was copied to here, -N steps on")};
    c.flags = {skip, "stepped|blocky|whole blocks", "carved|carving", "smeared|trailing", "exact", "force"};
    c.examples = {"paste", "paste on there", "paste at ~ ~ ~5", "paste rotated 90", "paste mirrored left-right skip air",
                  "paste turned 30", "paste sized 2", "paste turned 15 copies 6",
                  "paste carved"};
    c.more = "quarter turns and mirrors land cell for cell, air and command blocks too. Any other angle, a size or "
             "copies land as the Select tool stamps: every block keeps its exact turn, size and offset (stepped: one "
             "block per cell), and the copy's air stays behind. copies +N puts N copies from where it was copied up to "
             "here, sharing out the turn and size (a twisting tower); -N repeats the step from there to here N times "
             "(a spiral). carved cuts the copy's shape out of what is there";
    c.run = runPaste;
    c.preview = previewPaste;
    add(c);
  }
  {
    CmdDef c;
    c.names = "stamp|stamp copy";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "copies blocks to a place in one go, as paste lands them (turned, sized, copies, carved), the clipboard untouched";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("at|on|onto|into", K_POS, false, true, "place"), P("rotated|turned", K_ANGLE, false, false, "angle"),
                 P("around|about", K_AXIS, false, false, "axis"), P("mirrored|flipped", K_AXIS, false, false, "axis"),
                 P("sized|scaled", K_SIZE, false, false, "how many times as big (1/16 to 8)"),
                 P("copies", K_NUM, false, false, "+N from where it is to the place, -N steps on")};
    c.flags = {skip, "stepped|blocky|whole blocks", "carved|carving", "smeared|trailing", "exact", "force"};
    c.examples = {"stamp selection at there", "stamp selection at there turned 30",
                  "stamp from 0 40 0 to 4 44 4 at 20 40 0 sized 2", "stamp selection at there + 8 up turned 90 copies 8",
                  "stamp selection at there carved"};
    c.more = "its bottom middle goes to the place. Command blocks and mods use it to build a copy without touching "
             "anyone's clipboard (game.stamp{...})";
    c.run = runStamp;
    c.preview = previewStamp;
    add(c);
  }
  {
    CmdDef c;
    c.names = "extrude|extrude face|push face|pull face";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "pushes the flat face of blocks at a place out (or pulls it in) by layers, as the Face tool does";
    c.phrases = {P("at|on", K_POS, false, true, "place"), P("facing|side", K_DIR, false, false, "which side of it (at there: the side you look at)"),
                 P("by|depth", K_NUM, false, false, "how many layers, 1 to 32 (below 0: pulled in)"),
                 P("with|using", K_BLOCK, false, false, "block (not given: each cell's own)")};
    c.flags = {"edges|edge|rim", "inside|middle", "border|bordered", "copying|same blocks", "diagonal|diagonally",
               "overwrite|over everything", "inward|inwards"};
    c.examples = {"extrude face at there by 2", "extrude face at there by 3 edges with stone", "pull face at there by 1",
                  "extrude face at 0 40 0 facing up by 2", "push face at there by 4 border with stone overwrite"};
    c.more = "the face is every block joined to that one in its plane with the same side open (within 48 blocks of "
             "it), never round a corner. edges: only the cells beside an open side or a hole; inside: the rest; "
             "border: all of it and a ring a block wide round it. Pushed out, it fills only air, water and the like "
             "unless overwrite is said";
    c.run = runExtrude;
    add(c);
  }
  {
    CmdDef c;
    c.names = "smear|smear copy";
    c.group = "Copy & transform";
    c.effect = O_CREATES;
    c.help = "copies blocks to a place and at every block of the way there, turning and sizing along it (a smear)";
    c.object = K_TARGET;
    c.objectHelp = "what blocks or area";
    c.phrases = {P("at|on|onto|into", K_POS, false, true, "place"), P("rotated|turned", K_ANGLE, false, false, "angle"),
                 P("around|about", K_AXIS, false, false, "axis"), P("mirrored|flipped", K_AXIS, false, false, "axis"),
                 P("sized|scaled", K_SIZE, false, false, "how many times as big at the end (1/16 to 8)")};
    c.flags = {skip, "stepped|blocky|whole blocks", "carved|carving", "exact", "force"};
    c.examples = {"smear selection at there + 10 north", "smear selection at there + 12 up turned 90",
                  "smear from 0 40 0 to 2 42 2 at 20 40 0 sized 2", "smear selection at there + 8 east carved"};
    c.more = "as many copies as the longest side of the way (256 at most), each a step further, turned and sized a "
             "step more: a twisting column, a tapering horn, or a smooth tunnel when carved. paste and stamp do the "
             "same with the flag smeared";
    c.run = runStamp;
    c.preview = previewStamp;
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
