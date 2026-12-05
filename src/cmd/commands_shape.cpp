// Trivox commands: shapes. sphere, ellipsoid, dome, cylinder (tube, pipe), cone, pyramid, box, torus, disc, arch,
// helix, ramp, staircase, prism and text (letters of the game's font as blocks). A cell gets a block when its centre
// is inside the shape, so every shape is made of whole blocks (any size, any direction, turned by any angle). Hollow
// shapes keep a shell of a given thickness (open ones: no ends); keep only fills air; replacing only changes some.
//
// Where a shape goes: at a place, a round shape's centre or the middle of a standing shape's base is there. Without a
// place it stands on the face you look at, as a block is placed.
#include "cmd/cmdutil.h"
#include "world/world.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstring>

namespace cmd {
namespace {
#include "font8x8_basic.h"

constexpr double kPi = 3.14159265358979323846;

struct D3 {
  double x = 0, y = 0, z = 0;
  D3() = default;
  D3(double a, double b, double c) : x(a), y(b), z(c) {}
  D3 operator+(D3 o) const { return {x + o.x, y + o.y, z + o.z}; }
  D3 operator-(D3 o) const { return {x - o.x, y - o.y, z - o.z}; }
  D3 operator*(double s) const { return {x * s, y * s, z * s}; }
  double dot(D3 o) const { return x * o.x + y * o.y + z * o.z; }
  D3 cross(D3 o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
  double len() const { return std::sqrt(dot(*this)); }
};
D3 d3(ivec3 v) { return {(double)v.x, (double)v.y, (double)v.z}; }
// v turned about a unit axis by a (right-handed)
D3 turnAbout(D3 v, D3 k, double a) {
  double c = std::cos(a), s = std::sin(a);
  return v * c + k.cross(v) * s + k * (k.dot(v) * (1 - c));
}

enum Kind : uint8_t {
  SPHERE, ELLIPSOID, DOME, CYLINDER, CONE, PYRAMID, BOX, TORUS, DISC, ARCH, HELIX, RAMP, STAIRS, PRISM, TEXT
};

// a shape in its own frame: x to its right, y up its axis, z away from you; the origin is a cell's centre (the
// middle of its base, or its centre for round ones). Lengths in blocks.
struct Shape {
  Kind kind = SPHERE;
  double r = 5, h = 0, w = 0, d = 0;  // radius, height, width, depth (by shape)
  D3 radii{5, 5, 5};
  double tube = 1.5;                  // torus: the ring's own radius; helix: its thickness
  double turns = 2;                   // helix
  int sides = 6;                      // prism
  bool centred = false;               // its origin is its centre (else the middle of its base)
  // text
  std::vector<std::array<uint8_t, 8>> glyphs;
  int scale = 1;
  // the frame in the world
  D3 o, ex{1, 0, 0}, ey{0, 1, 0}, ez{0, 0, 1};
  // hollow
  int shell = 0;                      // 0: solid
  bool open = false;                  // hollow without ends (a tube)
  double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};  // its extent in its frame (for the bounds)

  // whether a point of its frame is inside (ends: whether its ends count, for open shells)
  bool inside(D3 p, bool ends = true) const {
    const double e = 1e-6;
    auto inY = [&](double hh) { return !ends || (p.y >= -0.5 - e && p.y < hh - 0.5 - e); };
    auto inBox = [&](double ww, double dd) { return p.x >= -ww / 2 - e && p.x < ww / 2 - e && p.z >= -dd / 2 - e && p.z < dd / 2 - e; };
    switch (kind) {
      case SPHERE: return p.len() < r + 0.5;
      case ELLIPSOID: {
        double a = p.x / (radii.x + 0.5), b = p.y / (radii.y + 0.5), c = p.z / (radii.z + 0.5);
        return a * a + b * b + c * c < 1;
      }
      case DOME: return (!ends || p.y >= -e) && p.len() < r + 0.5;
      case CYLINDER:
      case DISC: return inY(h) && p.x * p.x + p.z * p.z < (r + 0.5) * (r + 0.5);
      case CONE: {
        if (!inY(h)) return false;
        double rr = (r + 0.5) * (1 - std::max(0.0, p.y) / h);
        return p.x * p.x + p.z * p.z < rr * rr;
      }
      case PYRAMID: {
        if (!inY(h)) return false;
        double s = (r + 0.5) * (1 - std::max(0.0, p.y) / h);
        return std::fabs(p.x) < s && std::fabs(p.z) < s;
      }
      case BOX: return inY(h) && inBox(w, d);
      case TORUS: {
        double q = std::sqrt(p.x * p.x + p.z * p.z) - r;
        return q * q + p.y * p.y < (tube + 0.5) * (tube + 0.5);
      }
      case ARCH: {
        if (!inY(h) || p.z < -d / 2 - e || p.z >= d / 2 - e) return false;
        double ro = w / 2, ri = std::max(0.0, ro - tube), yc = h - 0.5 - ro;
        auto in = [&](double rad) {
          if (p.y <= yc) return std::fabs(p.x) < rad;
          double dy = p.y - yc;
          return p.x * p.x + dy * dy < rad * rad;
        };
        return in(ro) && !in(ri);
      }
      case HELIX: {
        if (!inY(h)) return false;
        double rho = std::sqrt(p.x * p.x + p.z * p.z);
        if (std::fabs(rho - r) >= tube) return false;
        double pitch = h / std::max(0.05, turns);
        double slope = pitch / (2 * kPi * std::max(0.5, r));
        double a = std::atan2(p.z, p.x);  // the curve's height at this angle, every pitch
        if (a < 0) a += 2 * kPi;
        double y0 = a / (2 * kPi) * pitch;
        double dy = std::fmod(p.y - y0, pitch);
        if (dy < 0) dy += pitch;
        dy = std::min(dy, pitch - dy);
        return dy < tube * std::sqrt(1 + slope * slope) + 0.5 * slope;
      }
      case RAMP: {  // rises away from you: d long, h high
        if (!inY(h) || p.x < -w / 2 - e || p.x >= w / 2 - e || p.z < -0.5 - e || p.z >= d - 0.5 - e) return false;
        return p.y + 0.5 <= (p.z + 1) * h / d + 1e-6;
      }
      case STAIRS: {  // steps of one block up and `tube` blocks deep, away from you
        if (!inY(h) || p.x < -w / 2 - e || p.x >= w / 2 - e || p.z < -0.5 - e) return false;
        double run = std::max(1.0, tube);
        int step = (int)std::floor((p.z + 0.5) / run + e);
        if (step >= (int)std::lround(h)) return false;
        return p.y < step + 0.5 - e;
      }
      case PRISM: {
        if (!inY(h)) return false;
        double ap = (r + 0.5) * std::cos(kPi / sides);
        for (int k = 0; k < sides; k++) {
          double a = 2 * kPi * (k + 0.5) / sides;
          if (p.x * std::cos(a) + p.z * std::sin(a) >= ap) return false;
        }
        return true;
      }
      case TEXT: {  // letters standing up, read from in front: x along the line, y up, z depth (away from you)
        if (p.z < -0.5 - e || p.z >= d - 0.5 - e) return false;
        int gx = (int)std::floor((p.x + 0.5) / scale + e), gy = (int)std::floor((p.y + 0.5) / scale + e);
        if (gx < 0 || gy < 0 || gy >= 8) return false;
        int g = gx / 9, col = gx % 9;  // (8 columns and a space)
        if (g >= (int)glyphs.size() || col >= 8) return false;
        return (glyphs[g][7 - gy] >> col) & 1;
      }
    }
    return false;
  }
  D3 local(ivec3 c) const {  // a cell's centre in the shape's frame
    D3 p = D3(c.x + 0.5, c.y + 0.5, c.z + 0.5) - o;
    return {p.dot(ex), p.dot(ey), p.dot(ez)};
  }
  bool has(ivec3 c) const {
    D3 p = local(c);
    if (!inside(p)) return false;
    if (!shell) return true;
    // hollow: a cell this close to the outside along the grid
    for (int k = 1; k <= shell; k++)
      for (int a = 0; a < 3; a++)
        for (int s = -1; s <= 1; s += 2) {
          ivec3 n = c;
          n[a] += s * k;
          if (!inside(local(n), !open)) return true;
        }
    return false;
  }
  void bounds(ivec3& blo, ivec3& bhi) const {
    D3 a(lo[0], lo[1], lo[2]), b(hi[0], hi[1], hi[2]);
    double mn[3] = {1e30, 1e30, 1e30}, mx[3] = {-1e30, -1e30, -1e30};
    for (int i = 0; i < 8; i++) {
      D3 q((i & 1) ? b.x : a.x, (i & 2) ? b.y : a.y, (i & 4) ? b.z : a.z);
      D3 w = o + ex * q.x + ey * q.y + ez * q.z;
      double v[3] = {w.x, w.y, w.z};
      for (int k = 0; k < 3; k++) {
        mn[k] = std::min(mn[k], v[k]);
        mx[k] = std::max(mx[k], v[k]);
      }
    }
    blo = ivec3((int)std::floor(mn[0]) - 1, (int)std::floor(mn[1]) - 1, (int)std::floor(mn[2]) - 1);
    bhi = ivec3((int)std::floor(mx[0]) + 1, (int)std::floor(mx[1]) + 1, (int)std::floor(mx[2]) + 1);
  }
};

Kind kindOf(const std::string& name) {
  static const std::pair<const char*, Kind> k[] = {
      {"sphere", SPHERE}, {"ellipsoid", ELLIPSOID}, {"dome", DOME},     {"cylinder", CYLINDER}, {"cone", CONE},
      {"pyramid", PYRAMID}, {"box", BOX},         {"torus", TORUS},     {"disc", DISC},         {"arch", ARCH},
      {"helix", HELIX},   {"ramp", RAMP},         {"staircase", STAIRS}, {"prism", PRISM},      {"write", TEXT}};
  for (auto& e : k)
    if (name == e.first) return e.second;
  return SPHERE;
}

// what a shape is made of: the block named (the noun or with), else what you hold
bool shapeBlock(Exec& ex, const Stmt& st, BlockP& blk) {
  NodeP n = st.object ? st.object : ex.ph("of");
  if (n) return ex.block(n, blk);
  if (ex.preview) return true;
  uint32_t h = ex.env.held(ex.ctx().player >= 0 ? ex.ctx().player : 0);
  if (!h) return ex.fail(st.cmd->name() + " of what? (" + st.cmd->name() + " of stone ...)"), false;
  auto v = std::make_shared<BlockVal>();
  v->state = h;
  blk = v;
  return true;
}

bool num(Exec& ex, const char* key, double& v, double lo, double hi, const char* what) {
  NodeP n = ex.ph(key);
  if (!n) return true;
  if (!ex.blocks(n, v)) return false;
  if (!(v >= lo && v <= hi)) return ex.fail(std::string(what) + " from " + num1(lo) + " to " + num1(hi)), false;
  return true;
}

bool shapeParams(Exec& ex, const Stmt& st, Shape& s) {
  s.kind = kindOf(st.cmd->name());
  const Kind k = s.kind;
  const std::string name = st.cmd->name();
  // sizes
  s.r = k == TORUS ? 6 : k == HELIX ? 4 : k == PYRAMID ? 5 : 4;
  if (!num(ex, "radius", s.r, 0, 512, "a radius")) return false;
  if (NodeP dia = ex.ph("diameter")) {
    double dd;
    if (!ex.blocks(dia, dd)) return false;
    if (!(dd >= 1 && dd <= 1025)) return ex.fail("a diameter from 1 to 1025"), false;
    s.r = (dd - 1) / 2;
  }
  double defH = k == CONE ? 2 * s.r + 1 : k == PYRAMID ? s.r + 1 : k == DISC ? 1 : k == HELIX ? 4 * s.r : k == STAIRS ? 8
               : k == RAMP ? 4 : 2 * s.r + 1;
  s.h = defH;
  s.w = k == ARCH ? 7 : k == STAIRS || k == RAMP ? 3 : 2 * s.r + 1;
  s.d = k == ARCH || k == TEXT ? 1 : k == RAMP ? 8 : 2 * s.r + 1;
  if (k == BOX) s.w = s.h = s.d = 5;
  if (k == ELLIPSOID) s.radii = D3(6, 4, 6);
  // size: width height depth (box), radii (ellipsoid)
  if (NodeP sz = ex.ph("size")) {
    double v[3];
    int cnt;
    if (!ex.size(sz, v, cnt)) return false;
    for (int a = 0; a < 3; a++)
      if (!(v[a] > 0 && v[a] <= 1024)) return ex.fail("a size from 1 to 1024"), false;
    if (k == ELLIPSOID) {
      s.radii = D3(v[0], v[1], v[2]);
    } else if (k == SPHERE || k == DOME || k == TORUS || k == HELIX || k == CYLINDER || k == CONE || k == DISC || k == PRISM) {
      s.r = (v[0] - 1) / 2;  // a diameter
      if (cnt >= 2 && k != SPHERE && k != DOME) s.h = v[1];
      else s.h = k == CONE ? 2 * s.r + 1 : k == DISC ? 1 : k == HELIX ? 4 * s.r : 2 * s.r + 1;
    } else if (k == PYRAMID) {
      s.r = (v[0] - 1) / 2;
      s.h = cnt >= 2 ? v[1] : s.r + 1;
    } else {
      s.w = v[0];
      s.h = cnt >= 2 ? v[1] : v[0];
      s.d = cnt >= 3 ? v[2] : cnt >= 2 && k == BOX ? v[0] : s.d;
      if (cnt == 1 && k == BOX) s.d = v[0];
    }
  } else if (k == SPHERE || k == DOME || k == CYLINDER || k == CONE || k == PRISM) {
    if (!ex.ph("height")) s.h = k == CONE ? 2 * s.r + 1 : k == CYLINDER || k == PRISM ? 2 * s.r + 1 : s.h;
  }
  if (k == PYRAMID && !ex.ph("height") && !ex.ph("size")) s.h = s.r + 1;
  if (!num(ex, "height", s.h, 1, 1024, "a height") || !num(ex, "width", s.w, 1, 1024, "a width") ||
      !num(ex, "depth", s.d, 1, 1024, "a depth"))
    return false;
  if (k == TORUS) s.tube = std::max(1.0, s.r / 3);
  if (k == ARCH) s.tube = std::max(1.0, std::floor(s.w / 4));
  if (k == HELIX) s.tube = 0.75;
  if (k == STAIRS) s.tube = 1;
  for (const char* key : {"tube", "tread", "band"})
    if (ex.ph(key)) {
      if (!num(ex, key, s.tube, 0.5, 256, "a thickness")) return false;
      break;
    }
  if (NodeP t = ex.ph("turns")) {
    if (!ex.num(t, s.turns)) return false;
    if (!(s.turns > 0 && s.turns <= 1000)) return ex.fail("from 0.1 to 1000 turns"), false;
  }
  if (NodeP n = ex.ph("sides")) {
    double v;
    if (!ex.num(n, v)) return false;
    if (v < 3 || v > 64) return ex.fail("3 to 64 sides"), false;
    s.sides = (int)std::lround(v);
  }
  if (k == TEXT) {
    std::string text;
    NodeP tn = ex.ph("text");
    if (!tn) return ex.fail("write what? (write \"Hello\" at there)"), false;
    if (!ex.text(tn, text)) return false;
    if (text.empty()) return ex.fail("write what? (write \"Hello\")"), false;
    if (text.size() > 256) return ex.fail("256 letters at most"), false;
    for (unsigned char c : text) {
      std::array<uint8_t, 8> g{};
      unsigned char cc = c < 128 ? c : '?';
      for (int y = 0; y < 8; y++) g[y] = font8x8_basic[cc][y];
      s.glyphs.push_back(g);
    }
    double sc = 1;
    if (NodeP z = ex.ph("scale")) {
      if (!ex.num(z, sc)) return false;
      if (sc < 1 || sc > 16) return ex.fail("letters 1 to 16 times as big"), false;
    }
    s.scale = (int)std::lround(sc);
  }
  // hollow
  double shell = 0;
  std::string typed = st.verb;
  for (auto& ch : typed) ch = (char)std::tolower((unsigned char)ch);
  bool hollow = ex.flag("hollow") || typed.rfind("tube", 0) == 0 || typed.rfind("pipe", 0) == 0;
  if (NodeP t = ex.ph("thickness")) {
    if (!ex.blocks(t, shell)) return false;
    if (shell < 1 || shell > 256) return ex.fail("a wall from 1 to 256 blocks thick"), false;
    hollow = true;
  }
  if (hollow) s.shell = std::max(1, (int)std::lround(shell));
  s.open = hollow && (ex.flag("open") || k == DOME || typed.rfind("tube", 0) == 0 || typed.rfind("pipe", 0) == 0);
  // the frame: up its axis (up, or the way it points), facing away from you
  D3 up(0, 1, 0);
  if (NodeP a = ex.ph("pointing")) {
    ivec3 ax;
    if (!ex.axis(a, ax)) return false;
    up = d3(ax);
  }
  ivec3 f = ex.lookAxis();
  D3 fwd = d3(f);
  if (std::fabs(fwd.dot(up)) > 0.5) fwd = std::fabs(up.y) > 0.5 ? D3(0, 0, -1) : D3(0, 1, 0);
  D3 right = fwd.cross(up);  // (x right, y up, z away)
  if (NodeP t = ex.ph("turned")) {
    double deg;
    if (!ex.degrees(t, deg)) return false;
    double a = -deg * kPi / 180;  // clockwise seen from its top
    right = turnAbout(right, up, a);
    fwd = turnAbout(fwd, up, a);
  }
  if (NodeP t = ex.ph("tilted")) {
    double deg;
    if (!ex.degrees(t, deg)) return false;
    double a = deg * kPi / 180;  // its top away from you
    up = turnAbout(up, right, -a);
    fwd = turnAbout(fwd, right, -a);
  }
  s.ex = right;
  s.ey = up;
  s.ez = fwd;
  if (k == TEXT) {  // read from in front: the line goes to your right, the depth away from you
    double len = s.glyphs.size() * 9.0 * s.scale - s.scale;
    s.w = len;
  }
  // where it goes
  s.centred = k == SPHERE || k == ELLIPSOID || k == TORUS;
  double halfUp = k == SPHERE ? s.r : k == ELLIPSOID ? s.radii.y : k == TORUS ? s.tube : 0;
  ivec3 base;
  if (NodeP at = ex.ph("at")) {
    Anchor a;
    if (!ex.pos1(at, a)) return false;
    base = a.cell;
    s.o = D3(base.x + 0.5, base.y + 0.5, base.z + 0.5);
  } else {
    Anchor t;
    if (!ex.there(t, true))
      return ex.fail("look at where it goes, or say where: " + name + " at there, " + name + " at ~ ~ ~5"), false;
    base = t.cell + DIRS[t.face >= 0 ? t.face : 2];
    s.o = D3(base.x + 0.5, base.y + 0.5, base.z + 0.5);
    if (s.centred) s.o = s.o + s.ey * std::round(halfUp);  // (stands on it)
  }
  if (k == TEXT) s.o = s.o - s.ex * std::floor(s.w / 2);  // (its middle where it goes)
  // its extent in its frame
  auto setB = [&](double x0, double y0, double z0, double x1, double y1, double z1) {
    s.lo[0] = x0; s.lo[1] = y0; s.lo[2] = z0;
    s.hi[0] = x1; s.hi[1] = y1; s.hi[2] = z1;
  };
  double R = s.r + 1;
  switch (k) {
    case SPHERE: setB(-R, -R, -R, R, R, R); break;
    case ELLIPSOID: setB(-s.radii.x - 1, -s.radii.y - 1, -s.radii.z - 1, s.radii.x + 1, s.radii.y + 1, s.radii.z + 1); break;
    case DOME: setB(-R, -0.5, -R, R, R, R); break;
    case TORUS: setB(-R - s.tube, -s.tube - 1, -R - s.tube, R + s.tube, s.tube + 1, R + s.tube); break;
    case HELIX: setB(-R - s.tube, -0.5, -R - s.tube, R + s.tube, s.h, R + s.tube); break;
    case BOX: case ARCH: setB(-s.w / 2 - 1, -0.5, -s.d / 2 - 1, s.w / 2 + 1, s.h, s.d / 2 + 1); break;
    case RAMP: setB(-s.w / 2 - 1, -0.5, -1, s.w / 2 + 1, s.h, s.d + 1); break;
    case STAIRS: setB(-s.w / 2 - 1, -0.5, -1, s.w / 2 + 1, s.h, s.h * std::max(1.0, s.tube) + 1); break;
    case TEXT: setB(-1, -0.5, -1, s.w + 1, 8.0 * s.scale, s.d + 1); break;
    default: setB(-R, -0.5, -R, R, s.h, R); break;
  }
  return true;
}

int runShape(Exec& ex, const Stmt& st) {
  Shape s;
  BlockP blk;
  if (!shapeBlock(ex, st, blk) || !shapeParams(ex, st, s)) return RES_ERR;
  FilterP only;
  if (NodeP r = ex.ph("replacing"))
    if (!ex.filter(r, only)) return RES_ERR;
  bool keep = ex.flag("keep");
  ivec3 lo, hi;
  s.bounds(lo, hi);
  RegionP area = boxRegion(lo, hi);
  if (!withinLimit(ex, area->volume())) return RES_ERR;
  Registry* reg = &ex.reg;
  auto shape = std::make_shared<Shape>(std::move(s));
  auto fn = [shape, blk, only, keep, reg, lo, hi](ivec3 p, uint32_t cur, uint32_t& out) {
    if (keep && cur) return false;
    if (!shape->has(p)) return false;
    if (only && !only->matches(*reg, cur)) return false;
    uint32_t v = blk->stateAt(*reg, p, lo, hi);
    if (v == BlockVal::KEEP) return false;
    out = v;
    return true;
  };
  std::string what = std::string(" in a ") + (shape->shell ? "hollow " : "") + st.cmd->name() + " of " + blk->describe(ex.reg);
  if (shape->kind == TEXT) what = " of letters (" + blk->describe(ex.reg) + ")";
  return startArea(ex, area, fn, reporter(ex, "Placed", what));
}

void previewShape(Exec& ex, const Stmt& st, std::vector<PreviewShape>& out) {
  Shape s;
  if (!shapeParams(ex, st, s)) return;
  // its frame's box, turned with it
  D3 k[8];
  for (int i = 0; i < 8; i++) {
    D3 q((i & 1) ? s.hi[0] : s.lo[0], (i & 2) ? s.hi[1] : s.lo[1], (i & 4) ? s.hi[2] : s.lo[2]);
    k[i] = s.o + s.ex * q.x + s.ey * q.y + s.ez * q.z;
  }
  PreviewShape p;
  p.area = PreviewShape::RESULT;
  for (int i = 0; i < 8; i++)
    for (int bit = 1; bit < 8; bit <<= 1)
      if (!(i & bit)) {
        p.lines.push_back(vec3((float)k[i].x, (float)k[i].y, (float)k[i].z));
        p.lines.push_back(vec3((float)k[i | bit].x, (float)k[i | bit].y, (float)k[i | bit].z));
      }
  out.push_back(std::move(p));
}

}  // namespace

void addShapeCommands(std::vector<CmdDef>& out) {
  struct Def {
    const char* names;
    const char* help;
    std::vector<PhraseDef> extra;
    std::vector<std::string> examples;
  };
  // every shape: what it is made of, where, which way, hollow
  auto common = [](CmdDef& c) {
    c.group = "Shapes";
    c.effect = O_CREATES;
    c.object = K_BLOCK;
    c.objectHelp = "what it is made of (what you hold when not given)";
    c.phrases.push_back(P("of|with|using|made of|out of", K_BLOCK, false, false, "block"));
    c.phrases.push_back(P("at|on|centered on|centred on|around", K_POS, false, true, "place"));
    c.phrases.push_back(P("pointing|along|lying|axis", K_AXIS, false, false, "which way its top points"));
    c.phrases.push_back(P("turned|rotated", K_ANGLE, false, false, "angle about its axis"));
    c.phrases.push_back(P("tilted|tipped", K_ANGLE, false, false, "angle its top leans away"));
    c.phrases.push_back(P("thickness|thick|wall|walls|shell", K_NUM, false, false, "hollow: how thick its wall is"));
    c.phrases.push_back(P("replacing|only replacing", K_FILTER, false, false, "what it may replace"));
    c.flags = {"hollow|empty", "open|no ends|open ends", "keep|keep blocks|only air", "force"};
    c.run = runShape;
    c.preview = previewShape;
  };
  auto R = [] { return P("radius|r", K_NUM, false, true, "radius (blocks)"); };
  auto H = [] { return P("height|high|tall", K_NUM, false, false, "height"); };
  auto SZ = [](const char* help, bool implicit = false) { return P("size|sized", K_SIZE, false, implicit, help); };
  auto DIA = [] { return P("diameter|across|wide", K_NUM, false, false, "diameter"); };
  std::vector<Def> defs = {
      {"sphere|ball|orb", "a ball of blocks (radius 5: 11 blocks across)", {R(), DIA(), SZ("diameter")},
       {"sphere of glass radius 5", "sphere of stone 8 at there", "ball of ice radius 4 hollow", "sphere of water radius 10 hollow thickness 2"}},
      {"ellipsoid|egg|oval", "a stretched ball: its three radii", {SZ("radii (6 4 6)", true), R()},
       {"ellipsoid of stone size 8 4 8", "ellipsoid of leaves size 5 7 5 at there"}},
      {"dome|hemisphere|half sphere", "half a ball standing on its flat side", {R(), DIA(), SZ("diameter")},
       {"dome of glass radius 8", "dome of stone bricks radius 12 hollow", "dome of glass radius 6 pointing down"}},
      {"cylinder|tube|pipe|column|pillar|cyl", "a round column (tube and pipe: hollow and open)", {R(), H(), DIA(), SZ("diameter and height")},
       {"cylinder of stone radius 3 height 10", "tube of glass radius 4 height 20", "pipe of iron radius 2 height 30 pointing east",
        "pillar of marble radius 1 height 12"}},
      {"cone|spike", "a round cone, its point at the top", {R(), H(), DIA(), SZ("diameter and height")},
       {"cone of sand radius 5", "cone of stone radius 4 height 20", "cone of ice radius 2 height 8 pointing down"}},
      {"pyramid|ziggurat", "a square pyramid (steps of one block when no height is given)", {R(), H(), SZ("base and height")},
       {"pyramid of sandstone radius 10", "pyramid of stone size 21 by 15", "pyramid of gold radius 4 hollow"}},
      {"box|cuboid|block box|rectangle|room", "a box of blocks, width by height by depth", {SZ("width height depth", true), H(),
        P("width|wide", K_NUM, false, false, "width"), P("depth|deep", K_NUM, false, false, "depth")},
       {"box of stone 5 by 3 by 7", "box of planks 9 by 5 by 9 hollow", "room of stone bricks 12x6x10 hollow", "box of glass 3 turned 45"}},
      {"torus|ring|donut|doughnut", "a ring: its radius, and how thick the ring is", {R(), P("tube|ring thickness|minor radius", K_NUM, false, false, "the ring's own radius")},
       {"torus of stone radius 10 tube 2", "ring of gold radius 6 pointing north", "donut of ice radius 8 tube 3 hollow"}},
      {"disc|disk|circle|round floor", "a flat round floor, one block thick (or as high as you say)", {R(), H(), DIA()},
       {"disc of stone radius 8", "circle of grass radius 12", "circle of stone radius 10 hollow", "disc of glass radius 5 pointing north"}},
      {"arch|archway|gate", "a round arch you can walk through", {SZ("width height depth", true), H(),
        P("width|wide|span", K_NUM, false, false, "width"), P("depth|deep", K_NUM, false, false, "depth"),
        P("band|arch thickness", K_NUM, false, false, "how thick the arch is")},
       {"arch of stone bricks width 9 height 8", "arch of stone 7 by 6 by 2", "archway of planks width 5 height 6 turned 90"}},
      {"helix|spiral|coil|corkscrew", "a spiral going up round an axis", {R(), H(), P("turns|times round", K_NUM, false, false, "how many times round"),
        P("tube|helix thickness", K_NUM, false, false, "how thick")},
       {"helix of gold radius 4 height 20 turns 3", "spiral of glowstone radius 6 height 30", "coil of copper radius 2 height 10 turns 5"}},
      {"ramp|slope|wedge", "a solid slope rising away from you", {H(), SZ("width height length", true), P("width|wide", K_NUM, false, false, "width"),
        P("depth|length|deep", K_NUM, false, false, "length")},
       {"ramp of stone width 3 height 4 length 8", "slope of grass 5 by 3 by 12", "ramp of planks height 5 turned 90"}},
      {"staircase|stairway|steps|stair steps", "solid steps going up away from you", {H(), P("width|wide", K_NUM, false, false, "width"),
        P("tread|step depth", K_NUM, false, false, "how deep each step is")},
       {"staircase of stone height 8 width 3", "steps of planks height 5 tread 2", "staircase of stone bricks height 10 turned 90"}},
      {"prism|hexagon|octagon|polygon", "a column with flat sides (6 when not given)", {R(), H(), P("sides|sided", K_NUM, false, false, "how many sides")},
       {"prism of stone radius 5 height 6", "prism of glass radius 4 height 10 sides 8", "hexagon of basalt radius 3 height 2"}},
      {"write|text|letters|sign text", "letters of the game's font made of blocks, standing up, read from where you are",
       {P("text|saying|the words", K_TEXT, true, true, "\"what it says\""), P("scale|letter size", K_NUM, false, false, "how big (1: 8 blocks tall)"),
        P("depth|deep", K_NUM, false, false, "how thick")},
       {"write \"Hello\" with stone", "write \"TRIVOX\" with gold at there scale 2", "write \"Welcome\" with glowstone depth 2 turned 90"}},
  };
  for (auto& d : defs) {
    CmdDef c;
    c.names = d.names;
    c.help = d.help;
    common(c);
    // (the shape's own phrases first: they are what it is about)
    std::vector<PhraseDef> ph = d.extra;
    for (auto& p : c.phrases) ph.push_back(p);
    c.phrases = std::move(ph);
    c.examples = d.examples;
    c.more = "a block goes where its centre is inside the shape, so shapes are made of whole blocks. Without `at` it "
             "stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves "
             "its ends off. keep only fills air, replacing only changes what matches";
    out.push_back(std::move(c));
  }
}

}  // namespace cmd
