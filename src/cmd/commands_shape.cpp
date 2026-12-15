// Trivox commands: shapes. sphere, ellipsoid, dome, cylinder (tube, pipe), cone, pyramid, box, torus, disc, arch,
// helix, ramp, staircase, prism and text (letters of the game's font as blocks). A cell gets a block when its centre
// is inside the shape, so every shape is made of whole blocks (any size, any direction, turned by any angle). Hollow
// shapes keep a shell of a given thickness (open ones: no ends); keep only fills air; replacing only changes some.
//
// Where a shape goes: at a place, a round shape's centre or the middle of a standing shape's base is there. Without a
// place it stands on the face you look at, as a block is placed.
//
// Smooth (the default for balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes): the blocks the
// shape's surface crosses are trimmed to it exactly (carved, see build/carve.h), so a ball is round, not stepped.
// stepped keeps whole blocks. A shape too big for the world's room for carved shapes is stepped (and says so).
#include "build/carve.h"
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

Kind kindOf(std::string name) {
  if (name.rfind("carve ", 0) == 0) name = name.substr(6);  // (the carve commands: carve sphere ...)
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
  // the frame: up its axis (up, or the way it points), facing away from you. Carving into what you look at: into
  // its face (a well in the ground, a tunnel in a wall), from the block you look at
  const bool carving = name.rfind("carve ", 0) == 0;
  D3 up(0, 1, 0);
  if (NodeP a = ex.ph("pointing")) {
    ivec3 ax;
    if (!ex.axis(a, ax)) return false;
    up = d3(ax);
  } else if (carving && !ex.ph("at")) {
    Anchor t;
    if (ex.there(t, true) && t.face >= 0) up = d3(DIRS[t.face]) * -1;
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
    base = carving ? t.cell : t.cell + DIRS[t.face >= 0 ? t.face : 2];
    s.o = D3(base.x + 0.5, base.y + 0.5, base.z + 0.5);
    if (s.centred && !carving) s.o = s.o + s.ey * std::round(halfUp);  // (stands on it)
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

// ---- smooth: the shape as exact solids
build::D3 bd(D3 v) { return build::D3(v.x, v.y, v.z); }
// a cut's map: where its own frame's x, y and z go (columns) and its origin
void setMap(build::Cut& c, D3 x, D3 y, D3 z, D3 t) {
  const D3 col[3] = {x, y, z};
  for (int j = 0; j < 3; j++) {
    c.m[0][j] = col[j].x;
    c.m[1][j] = col[j].y;
    c.m[2][j] = col[j].z;
  }
  c.t = bd(t);
}

// The shape as exact solids: the one kept, then (hollow) the one taken out of it. False for those kept to whole
// blocks: a torus, helix, arch, ramp, staircase or letters, a hollow cone or pyramid, and a box square to the grid
// (whole blocks already).
bool smoothCuts(const Shape& s, std::vector<build::Cut>& out) {
  using build::Cut;
  using build::CutKind;
  out.clear();
  // (the frame made right-handed: every shape here is the same mirrored front to back, and a cut must not mirror)
  const D3 ex = s.ex, ey = s.ey, ez = s.ex.cross(s.ey);
  const int sh = s.shell;
  switch (s.kind) {
    case SPHERE:
    case ELLIPSOID:
    case DOME: {
      const D3 r = s.kind == ELLIPSOID ? D3(s.radii.x + 0.5, s.radii.y + 0.5, s.radii.z + 0.5) : D3(s.r + 0.5, s.r + 0.5, s.r + 0.5);
      Cut c;
      c.kind = CutKind::Ball;
      c.keep = true;
      setMap(c, ex * r.x, ey * r.y, ez * r.z, s.o);
      if (s.kind == DOME) c.low = std::max(-1.0, -0.5 / r.y);  // (its floor: the bottom of the cell it stands in)
      out.push_back(c);
      const D3 q(r.x - sh, r.y - sh, r.z - sh);
      if (sh && q.x > 0.05 && q.y > 0.05 && q.z > 0.05) {
        Cut h;
        h.kind = CutKind::Ball;
        setMap(h, ex * q.x, ey * q.y, ez * q.z, s.o);
        if (s.kind == DOME) h.low = std::max(-1.0, -0.75 / q.y);  // (open below: past its floor)
        out.push_back(h);
      }
      return true;
    }
    case CYLINDER:
    case DISC:
    case CONE:
    case PYRAMID:
    case PRISM: {
      if (sh && (s.kind == CONE || s.kind == PYRAMID)) return false;
      const double R = s.r + 0.5;
      Cut c;
      c.kind = CutKind::Prism;
      c.keep = true;
      c.top = s.kind == CONE || s.kind == PYRAMID ? 0 : 1;
      // its base across the frame's x and z: the cut's own x and z columns, and the base polygon's middle
      D3 cx = ex * R, cz = ez * R, mid;
      double inset = 1;  // (a side's distance from the middle, a share of the corners')
      if (s.kind == PYRAMID) {
        c.sides = 4;  // (prismCorners: the square of corners (+-1, +-1))
        c.equal = true;
      } else if (s.kind == PRISM) {
        // the shape's corners lie at angles 2 pi k / n (x: cos, z: sin) on the circle of radius R; prismCorners'
        // at pi/2 + pi/n + 2 pi k / n, moved and stretched to fill [-1, 1]: undo both
        const int n = s.sides;
        c.sides = n;
        const double a0 = kPi / 2 + kPi / n;
        double mnx = 1e9, mxx = -1e9, mnz = 1e9, mxz = -1e9;
        for (int i = 0; i < n; i++) {
          double a = a0 + 2 * kPi * i / n;
          mnx = std::min(mnx, std::cos(a)), mxx = std::max(mxx, std::cos(a));
          mnz = std::min(mnz, std::sin(a)), mxz = std::max(mxz, std::sin(a));
        }
        const double hx = (mxx - mnx) / 2, hz = (mxz - mnz) / 2, ox = (mnx + mxx) / 2, oz = (mnz + mxz) / 2;
        const double co = std::cos(a0), si = std::sin(a0);
        // (x, z) of the shape = R * turn(-a0) * (diag(hx, hz) * own + (ox, oz))
        cx = (ex * (co * hx) + ez * (-si * hx)) * R;
        cz = (ex * (si * hz) + ez * (co * hz)) * R;
        mid = (ex * (co * ox + si * oz) + ez * (-si * ox + co * oz)) * R;
        inset = std::cos(kPi / n);
      }
      const D3 base = s.o - ey * 0.5;  // (the bottom of the cell it stands in)
      setMap(c, cx, ey * s.h, cz, base + mid);
      out.push_back(c);
      if (sh) {
        const double k = (R * inset - sh) / (R * inset);  // (each side moved in by the wall)
        const double y0 = s.open ? -1 : sh, y1 = s.open ? s.h + 1 : s.h - sh;
        if (k > 0.02 && y1 - y0 > 0.01) {
          Cut h = c;
          h.keep = false;
          setMap(h, cx * k, ey * (y1 - y0), cz * k, base + ey * y0 + mid * k);
          out.push_back(h);
        }
      }
      return true;
    }
    case BOX: {
      auto square = [](D3 v) {
        auto whole = [](double a) { return std::fabs(a) < 1e-9 || std::fabs(std::fabs(a) - 1) < 1e-9; };
        return whole(v.x) && whole(v.y) && whole(v.z);
      };
      if (square(s.ex) && square(s.ey)) return false;
      Cut c;
      c.kind = CutKind::Box;
      c.keep = true;
      const D3 middle = s.o + ey * (s.h / 2 - 0.5);
      setMap(c, ex * (s.w / 2), ey * (s.h / 2), ez * (s.d / 2), middle);
      out.push_back(c);
      if (sh) {
        const double w = s.w - 2 * sh, d = s.d - 2 * sh, h = s.open ? s.h + 2 : s.h - 2 * sh;
        if (w > 0.01 && d > 0.01 && h > 0.01) {
          Cut in = c;
          in.keep = false;
          setMap(in, ex * (w / 2), ey * (h / 2), ez * (d / 2), middle);
          out.push_back(in);
        }
      }
      return true;
    }
    default: return false;
  }
}

// about how many blocks a smooth shape trims (its surface, and the cells it crosses)
double smoothCells(const Shape& s) {
  const double R = s.r + 0.5, h = s.h;
  double a = 0;
  switch (s.kind) {
    case SPHERE: a = 4 * kPi * R * R; break;
    case DOME: a = 3 * kPi * R * R; break;
    case ELLIPSOID: {
      const double x = s.radii.x + 0.5, y = s.radii.y + 0.5, z = s.radii.z + 0.5, p = 1.6;  // (Thomsen's formula)
      a = 4 * kPi * std::pow((std::pow(x * y, p) + std::pow(x * z, p) + std::pow(y * z, p)) / 3, 1 / p);
      break;
    }
    case CYLINDER: case DISC: case PRISM: a = 2 * kPi * R * h + 2 * kPi * R * R; break;
    case CONE: a = kPi * R * (R + std::sqrt(R * R + h * h)); break;
    case PYRAMID: a = 4 * R * R + 4 * R * std::sqrt(R * R + h * h); break;
    case BOX: a = 2 * (s.w * s.h + s.w * s.d + s.h * s.d); break;
    default: break;
  }
  return a * (s.shell ? 2 : 1) * 1.5;
}
// most blocks one smooth shape trims (each is a shape of its own, and a world has room for about 64000)
constexpr double kSmoothMost = 16000;

// a cell of a smooth shape: the block v trimmed to it (false: nothing of the shape there). why: when the world has
// no room for more carved shapes, whole blocks by the cell's middle, as stepped
bool smoothCell(Registry& reg, const std::vector<build::Cut>& cuts, const Shape& s, ivec3 p, uint32_t& v) {
  const int side = build::cutCellSide(cuts[0], p);
  if (side < 0) return false;
  const int hole = cuts.size() > 1 ? build::cutCellSide(cuts[1], p) : -1;
  if (hole > 0) return false;
  std::string why;
  uint32_t o = v;
  if (side == 0 && build::carveState(reg, v, p, cuts[0], o, &why)) v = o;
  if (!why.empty()) return s.has(p);
  if (!v) return false;
  if (hole == 0 && build::carveState(reg, v, p, cuts[1], o, &why)) v = o;
  if (!why.empty()) return s.has(p);
  return v != 0;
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
  Registry* reg = &ex.reg;
  // smooth unless told stepped (and not too big for the room left for carved shapes)
  std::shared_ptr<std::vector<build::Cut>> cuts;
  std::string note;
  {
    std::vector<build::Cut> c;
    if (!ex.flag("stepped") && smoothCuts(s, c)) {
      const double room = (double)ModelStore::MAX - 1024 - ex.reg.modelCount();
      if (smoothCells(s) > std::min(kSmoothMost, room / 2)) {
        note = " (stepped: too big to round)";
      } else {
        for (build::Cut& k : c) build::cutSteps(k);
        cuts = std::make_shared<std::vector<build::Cut>>(std::move(c));
      }
    }
  }
  auto shape = std::make_shared<Shape>(std::move(s));
  auto fn = [shape, blk, only, keep, reg, lo, hi, cuts](ivec3 p, uint32_t cur, uint32_t& out) {
    if (keep && cur) return false;
    if (!cuts && !shape->has(p)) return false;
    if (cuts && build::cutCellSide((*cuts)[0], p) < 0) return false;  // (cheap: most of its box)
    if (only && !only->matches(*reg, cur)) return false;
    uint32_t v = blk->stateAt(*reg, p, lo, hi);
    if (v == BlockVal::KEEP) return false;
    if (cuts && !smoothCell(*reg, *cuts, *shape, p, v)) return false;
    out = v;
    return true;
  };
  std::string what = std::string(" in a ") + (cuts ? "smooth " : "") + (shape->shell ? "hollow " : "") + st.cmd->name() +
                     " of " + blk->describe(ex.reg) + note;
  if (shape->kind == TEXT) what = " of letters (" + blk->describe(ex.reg) + ")";
  return startArea(ex, area, fn, reporter(ex, "Placed", what));
}

// carve <shape>: the shape taken out of what is there, smooth (the blocks its surface crosses carved to it, see
// build/carve.h) unless stepped (whole blocks whose middle is inside)
int runCarveShape(Exec& ex, const Stmt& st) {
  Shape s;
  if (!shapeParams(ex, st, s)) return RES_ERR;
  FilterP only;
  if (NodeP r = ex.ph("only"))
    if (!ex.filter(r, only)) return RES_ERR;
  s.shell = 0;  // (all of it goes)
  ivec3 lo, hi;
  s.bounds(lo, hi);
  RegionP area = boxRegion(lo, hi);
  Registry* reg = &ex.reg;
  std::shared_ptr<build::Cut> cut;
  std::string note;
  {
    std::vector<build::Cut> c;
    if (!ex.flag("stepped") && smoothCuts(s, c)) {
      const double room = (double)ModelStore::MAX - 1024 - ex.reg.modelCount();
      if (smoothCells(s) > std::min(kSmoothMost, room / 2)) {
        note = " (stepped: too big to round)";
      } else {
        build::Cut k = c[0];
        k.keep = false;
        build::cutSteps(k);
        cut = std::make_shared<build::Cut>(k);
      }
    }
  }
  auto shape = std::make_shared<Shape>(std::move(s));
  auto fn = [shape, only, reg, cut](ivec3 p, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    if (!cut && !shape->has(p)) return false;
    const int side = cut ? build::cutCellSide(*cut, p) : 1;
    if (side < 0) return false;
    if (only && !only->matches(*reg, cur)) return false;
    uint32_t o = 0;
    std::string why;
    if (side == 0 && !build::carveState(*reg, cur, p, *cut, o, &why)) {
      if (why.empty() || !shape->has(p)) return false;
      o = 0;  // (a block that cannot be carved further: all of it, by its middle)
    }
    out = o;
    return true;
  };
  const std::string kind = st.cmd->name().substr(6);
  return startArea(ex, area, fn, reporter(ex, "Carved", std::string(" out with a ") + (cut ? "smooth " : "") + kind + note));
}

// carve with <block>: the block's own shape (any model, the way it is turned) as the cutter, its middle at the place
// (or the block you look at), turned about the up axis, tilted (its top away from you), rolled (about the way you
// look) and sized (1 to 3 numbers: how many times as big, across, up and along)
int runCarveWith(Exec& ex, const Stmt& st) {
  BlockP blk;
  if (!ex.block(st.object, blk)) return RES_ERR;
  if (blk->air || !blk->state) return ex.fail("carve with what block? (carve with sphere stone at there)"), RES_ERR;
  FilterP only;
  if (NodeP r = ex.ph("only"))
    if (!ex.filter(r, only)) return RES_ERR;
  // where: its middle in the cell at the place, or in the block you look at
  ivec3 at;
  if (NodeP a = ex.ph("at")) {
    Anchor an;
    if (!ex.pos1(a, an)) return RES_ERR;
    at = an.cell;
  } else {
    Anchor t;
    if (!ex.there(t, true)) return ex.fail("look at what to carve, or say where: carve with sphere stone at there"), RES_ERR;
    at = t.cell;
  }
  double turn = 0, tilt = 0, roll = 0, sz[3] = {1, 1, 1};
  if (NodeP n = ex.ph("turned"))
    if (!ex.degrees(n, turn)) return RES_ERR;
  if (NodeP n = ex.ph("tilted"))
    if (!ex.degrees(n, tilt)) return RES_ERR;
  if (NodeP n = ex.ph("rolled"))
    if (!ex.degrees(n, roll)) return RES_ERR;
  if (NodeP n = ex.ph("sized")) {
    double v[3];
    int cnt;
    if (!ex.size(n, v, cnt)) return RES_ERR;
    for (int a = 0; a < 3; a++) sz[a] = v[std::min(a, cnt - 1)];
    for (double s : sz)
      if (!(s >= 1.0 / 16 && s <= 64)) return ex.fail("sized from 1/16 to 64 times"), RES_ERR;
  }
  // the turn: rolled about the way you look, turned about up (clockwise seen from above), tilted about your right
  const D3 up(0, 1, 0), fwd0 = d3(ex.lookAxis());
  const D3 fwd = std::fabs(fwd0.y) > 0.5 ? D3(0, 0, -1) : fwd0, right = fwd.cross(up);
  auto R = [&](D3 v) {
    v = turnAbout(v, fwd, roll * kPi / 180);
    v = turnAbout(v, up, -turn * kPi / 180);
    return turnAbout(v, right, -tilt * kPi / 180);
  };
  double M[3][3];  // R times the sizes (in the world's axes)
  {
    const D3 col[3] = {R(D3(sz[0], 0, 0)), R(D3(0, sz[1], 0)), R(D3(0, 0, sz[2]))};
    for (int j = 0; j < 3; j++) M[0][j] = col[j].x, M[1][j] = col[j].y, M[2][j] = col[j].z;
  }
  // the block's cuts where it would lie in cell 0 (each of its layers), then moved: about its middle to the place
  Registry* reg = &ex.reg;
  const BlockState& bs = reg->state(blk->state);
  const D3 mid((blk->pmin.x + blk->pmax.x + 1) * 0.5, (blk->pmin.y + blk->pmax.y + 1) * 0.5, (blk->pmin.z + blk->pmax.z + 1) * 0.5);
  const D3 to(at.x + 0.5, at.y + 0.5, at.z + 0.5);
  auto cuts = std::make_shared<std::vector<build::Cut>>();
  for (int i = 0; i < bs.n; i++) {
    build::Cut c;
    if (!build::layerCut(*reg, bs.l[i], ivec3(0, 0, 0), c)) continue;
    build::Cut o = c;
    for (int r = 0; r < 3; r++)
      for (int j = 0; j < 3; j++) o.m[r][j] = M[r][0] * c.m[0][j] + M[r][1] * c.m[1][j] + M[r][2] * c.m[2][j];
    const D3 d(c.t.x - mid.x, c.t.y - mid.y, c.t.z - mid.z);
    o.t = build::D3(to.x + M[0][0] * d.x + M[0][1] * d.y + M[0][2] * d.z, to.y + M[1][0] * d.x + M[1][1] * d.y + M[1][2] * d.z,
                    to.z + M[2][0] * d.x + M[2][1] * d.y + M[2][2] * d.z);
    o.keep = false;
    build::cutSteps(o);
    cuts->push_back(o);
  }
  if (cuts->empty()) return ex.fail(blk->describe(ex.reg) + " has no shape to carve with"), RES_ERR;
  ivec3 lo(INT32_MAX, INT32_MAX, INT32_MAX), hi(INT32_MIN, INT32_MIN, INT32_MIN);
  for (const build::Cut& c : *cuts) {
    ivec3 a, b;
    build::cutCells(*reg, c, a, b);
    lo = ivec3(std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z));
    hi = ivec3(std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z));
  }
  const bool stepped = ex.flag("stepped");
  auto fn = [cuts, only, reg, stepped](ivec3 p, uint32_t cur, uint32_t& out) {
    if (!cur) return false;
    bool any = false;
    for (const build::Cut& c : *cuts) any = any || build::cutCellSide(c, p) >= 0;
    if (!any) return false;
    if (only && !only->matches(*reg, cur)) return false;
    uint32_t s = cur;
    for (const build::Cut& c : *cuts) {
      if (stepped) {
        if (build::insideCut(*reg, c, build::D3(p.x + 0.5, p.y + 0.5, p.z + 0.5))) s = 0;
      } else {
        uint32_t o = s;
        if (build::carveState(*reg, s, p, c, o)) s = o;
      }
      if (!s) break;
    }
    if (s == cur) return false;
    out = s;
    return true;
  };
  return startArea(ex, boxRegion(lo, hi), fn, reporter(ex, "Carved", " out with " + blk->describe(ex.reg)));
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
    c.flags = {"hollow|empty", "open|no ends|open ends", "keep|keep blocks|only air", "force",
               "stepped|blocky|whole blocks"};  // (no "smooth": it is the default, and starts a block's name)
    c.run = runShape;
    c.preview = previewShape;
  };
  auto R = [] { return P("radius|r", K_NUM, false, true, "radius (blocks)"); };
  auto H = [] { return P("height|high|tall", K_NUM, false, false, "height"); };
  auto SZ = [](const char* help, bool implicit = false) { return P("size|sized", K_SIZE, false, implicit, help); };
  auto DIA = [] { return P("diameter|across|wide", K_NUM, false, false, "diameter"); };
  std::vector<Def> defs = {
      {"sphere|ball|orb", "a ball of blocks (radius 5: 11 blocks across)", {R(), DIA(), SZ("diameter")},
       {"sphere of glass radius 5", "sphere of stone 8 at there", "ball of ice radius 4 hollow", "sphere of water radius 10 hollow thickness 2",
        "sphere of stone radius 6 stepped"}},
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
    c.more = "balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their "
             "surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a "
             "block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without "
             "`at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open "
             "leaves its ends off. keep only fills air, replacing only changes what matches";
    out.push_back(std::move(c));
  }
  // carve <shape>: the round shapes (and boxes) taken out of what is there
  struct Carve {
    const char* shape;
    const char* help;
    std::vector<std::string> examples;
  };
  const std::vector<Carve> carves = {
      {"sphere", "carves a ball out of what is there (into what you look at, or at a place)",
       {"carve sphere radius 3", "carve sphere radius 5 at there", "carve ball radius 2 at ~ ~-3 ~ stepped"}},
      {"ellipsoid", "carves a stretched ball out of what is there", {"carve ellipsoid size 6 3 6", "carve egg size 2 4 2 at there"}},
      {"dome", "carves a dome into what you look at (a niche in a wall, a hollow under a hill)",
       {"carve dome radius 3", "carve dome radius 6 at there pointing up"}},
      {"cylinder", "carves a round hole into what you look at (a well, a tunnel)",
       {"carve cylinder radius 1 height 12", "carve tunnel radius 2 height 20 at there pointing north", "carve well radius 2 height 10"}},
      {"cone", "carves a cone-shaped hole into what you look at", {"carve cone radius 3 height 6", "carve cone radius 4 height 8 at there pointing down"}},
      {"pyramid", "carves a pyramid-shaped hole into what you look at", {"carve pyramid radius 3"}},
      {"box", "carves a box out (turned or tilted: trimmed exactly)", {"carve box 3 by 4 by 6", "carve box 5 by 3 by 5 at there turned 30"}},
      {"disc", "carves a round slot, one block deep", {"carve disc radius 3"}},
      {"prism", "carves a hole with flat sides (6 when not given)", {"carve prism radius 2 height 6 sides 8"}},
  };
  for (const Carve& cv : carves) {
    const Def* d = nullptr;
    for (auto& e : defs)
      if (std::string(e.names).rfind(cv.shape, 0) == 0) d = &e;
    if (!d) continue;
    CmdDef c;
    // every name of the shape, carve first ("carve sphere|carve ball|carve orb"); a cylinder is also a tunnel or well
    std::string names, all = d->names;
    if (std::string(cv.shape) == "cylinder") all += "|tunnel|well|shaft";
    size_t a = 0;
    while (a <= all.size()) {
      size_t b = all.find('|', a);
      if (b == std::string::npos) b = all.size();
      if (b > a) names += (names.empty() ? "" : "|") + std::string("carve ") + all.substr(a, b - a);
      a = b + 1;
    }
    c.names = names;
    c.group = "Shapes";
    c.effect = O_DESTROYS;
    c.help = cv.help;
    c.phrases = d->extra;
    c.phrases.push_back(P("at|on|centered on|centred on|around|into", K_POS, false, true, "place"));
    c.phrases.push_back(P("pointing|along|lying|axis", K_AXIS, false, false, "which way it goes in"));
    c.phrases.push_back(P("turned|rotated", K_ANGLE, false, false, "angle about its axis"));
    c.phrases.push_back(P("tilted|tipped", K_ANGLE, false, false, "angle its top leans away"));
    c.phrases.push_back(P("only|only carving|replacing", K_FILTER, false, false, "what it may carve"));
    c.flags = {"stepped|blocky|whole blocks", "force"};
    c.examples = cv.examples;
    c.more = "smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is "
             "round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, "
             "through the face you look at. only takes out only blocks that match";
    c.run = runCarveShape;
    c.preview = previewShape;
    out.push_back(std::move(c));
  }
  {
    CmdDef c;
    c.names = "carve with|carve using|carve out with";
    c.group = "Shapes";
    c.effect = O_DESTROYS;
    c.help = "carves the shape of a block (any model, turned and sized as you say) out of what is there";
    c.object = K_BLOCK;
    c.objectRequired = true;
    c.objectHelp = "the block whose shape cuts";
    c.phrases = {P("at|on|centered on|centred on|around|into", K_POS, false, true, "place (its middle)"),
                 P("turned|rotated", K_ANGLE, false, false, "angle about the up axis"),
                 P("tilted|tipped", K_ANGLE, false, false, "angle its top leans away from you"),
                 P("rolled|rolling", K_ANGLE, false, false, "angle about the way you look"),
                 P("sized|scaled|times", K_SIZE, false, false, "how many times as big (across, up, along)"),
                 P("only|only carving|replacing", K_FILTER, false, false, "what it may carve")};
    c.flags = {"stepped|blocky|whole blocks", "force"};
    c.examples = {"carve with sphere stone at there", "carve with sphere stone at there sized 3",
                  "carve with slab stone at there tilted 30", "carve with cylinder stone at there sized 2 6 2 tilted 90"};
    c.more = "the block's exact shape is cut out of every block it reaches, whatever their shape (stepped: whole blocks "
             "whose centre is inside). Without `at` its middle is in the block you look at";
    c.run = runCarveWith;
    out.push_back(std::move(c));
  }
}

}  // namespace cmd
