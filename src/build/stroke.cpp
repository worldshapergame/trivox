#include "build/stroke.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace build {

const char* shapeName(Shape s) {
  switch (s) {
    case Shape::Single: return "Single";
    case Shape::Line: return "Line";
    case Shape::Wall: return "Wall";
    case Shape::Floor: return "Floor";
    case Shape::Box: return "Box";
    case Shape::Ball: return "Ball";
    case Shape::Prism: return "Prism";
    case Shape::Circle: return "Circle";
    case Shape::Face: return "Face";
  }
  return "?";
}
const char* fillName(Fill f) {
  switch (f) {
    case Fill::Filled: return "Filled";
    case Fill::Hollow: return "Hollow";
    case Fill::Frame: return "Frame";
  }
  return "?";
}
int shapePoints(Shape s, const ShapeOpts& o) {
  switch (s) {
    case Shape::Single:
    case Shape::Face: return 1;
    case Shape::Line:
    case Shape::Floor:
    case Shape::Circle: return 2;
    case Shape::Wall: return 3;
    case Shape::Box:
    case Shape::Ball:
    case Shape::Prism: return o.equal ? 2 : 3;
  }
  return 1;
}

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int64_t kTestMax = 24'000'000;  // grid cells a shape's bounds may hold (each is tested)

ivec3 rnd(D3 p) { return ivec3((int)std::lround(p.x), (int)std::lround(p.y), (int)std::lround(p.z)); }
D3 dv(ivec3 c) { return D3(c.x, c.y, c.z); }

void identity3(double R[3][3]) {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) R[i][j] = i == j ? 1.0 : 0.0;
}
// the smallest turn taking unit a to unit b
void turnFromTo(D3 a, D3 b, double R[3][3]) {
  D3 k = cross(a, b);
  double s2 = dot(k, k), c = dot(a, b);
  identity3(R);
  if (s2 < 1e-24) return;  // (the same way: no turn; laid along an axis, a line never needs a half turn)
  double K[3][3] = {{0, -k.z, k.y}, {k.z, 0, -k.x}, {-k.y, k.x, 0}};
  double f = (1 - c) / s2;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double kk = 0;
      for (int m = 0; m < 3; m++) kk += K[i][m] * K[m][j];
      R[i][j] += K[i][j] + kk * f;
    }
}
void snapTurn(double R[3][3]) {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if (std::fabs(R[i][j] - std::round(R[i][j])) < 1e-9) R[i][j] = std::round(R[i][j]);
}

// a point inside a polygon (crossing number; corners in order)
bool inPoly(const std::vector<std::pair<double, double>>& v, double x, double z) {
  bool in = false;
  for (size_t i = 0, j = v.size() - 1; i < v.size(); j = i++) {
    const auto& a = v[i];
    const auto& b = v[j];
    if ((a.second > z) != (b.second > z) && x < (b.first - a.first) * (z - a.second) / (b.second - a.second) + a.first)
      in = !in;
  }
  return in;
}
// the distance from a point to a segment in the plane
double segDist(double px, double pz, double ax, double az, double bx, double bz) {
  double dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz;
  double t = l2 > 0 ? std::clamp(((px - ax) * dx + (pz - az) * dz) / l2, 0.0, 1.0) : 0.0;
  double ex = ax + dx * t - px, ez = az + dz * t - pz;
  return std::sqrt(ex * ex + ez * ez);
}

// Catmull-Rom through the points (uniform; the ends continue straight), sampled at most `spacing` apart
std::vector<D3> curveThrough(const std::vector<D3>& p, double spacing) {
  std::vector<D3> out;
  if (p.empty()) return out;
  out.push_back(p[0]);
  for (size_t i = 0; i + 1 < p.size(); i++) {
    D3 p1 = p[i], p2 = p[i + 1];
    D3 p0 = i ? p[i - 1] : p1 * 2 - p2;
    D3 p3 = i + 2 < p.size() ? p[i + 2] : p2 * 2 - p1;
    // (a curve bows out: sample by a generous guess at its length)
    double len = length(p2 - p1) + 0.5 * (length(p1 - p0) + length(p3 - p2)) * 0.25;
    int m = std::max(1, (int)std::ceil(len / spacing));
    for (int k = 1; k <= m; k++) {
      double t = (double)k / m, t2 = t * t, t3 = t2 * t;
      D3 c = (p1 * 2 + (p2 - p0) * t + (p0 * 2 - p1 * 5 + p2 * 4 - p3) * t2 + (p1 * 3 - p0 - p2 * 3 + p3) * t3) * 0.5;
      out.push_back(c);
    }
  }
  return out;
}
// points along a polyline every `gap` or less of its length (both ends in), with the way it goes there
void alongPolyline(const std::vector<D3>& line, double gap, std::vector<D3>& at, std::vector<D3>& way) {
  at.clear();
  way.clear();
  if (line.empty()) return;
  std::vector<double> acc(line.size(), 0.0);
  for (size_t i = 1; i < line.size(); i++) acc[i] = acc[i - 1] + length(line[i] - line[i - 1]);
  double L = acc.back();
  auto dirAt = [&](size_t seg) {
    // the segment's way (a zero-length one: its neighbours')
    for (size_t k = seg; k + 1 < line.size(); k++)
      if (length(line[k + 1] - line[k]) > 1e-9) return normalize(line[k + 1] - line[k]);
    for (size_t k = seg; k > 0; k--)
      if (length(line[k] - line[k - 1]) > 1e-9) return normalize(line[k] - line[k - 1]);
    return D3(1, 0, 0);
  };
  if (L < 1e-9) {
    at.push_back(line[0]);
    way.push_back(dirAt(0));
    return;
  }
  int n = (int)std::ceil(L / gap - 1e-9) + 1;
  size_t seg = 0;
  for (int i = 0; i < n; i++) {
    double s = L * i / (n - 1);
    while (seg + 2 < line.size() && acc[seg + 1] < s) seg++;
    double sl = acc[seg + 1] - acc[seg];
    double f = sl > 1e-12 ? std::clamp((s - acc[seg]) / sl, 0.0, 1.0) : 0.0;
    at.push_back(line[seg] + (line[seg + 1] - line[seg]) * f);
    // the way: the chord across a little of the curve around it (a sampled curve's corners smoothed)
    D3 w = dirAt(seg);
    if (seg > 0 && f < 0.5) w = normalize(w + dirAt(seg - 1) * (0.5 - f));
    if (seg + 2 < line.size() && f > 0.5) w = normalize(w + dirAt(seg + 1) * (f - 0.5));
    way.push_back(w);
  }
}

// One spot of a stroke: where the held block's cell goes (grid units of the stroke's lattice: whole numbers when
// stepped) and, smooth, how it turns
struct Spot {
  D3 q;
  bool turned = false;
  double R[3][3];
};

struct Gen {
  const Stroke& s;
  size_t cap;
  std::string* why;
  std::vector<Spot> spots;
  std::unordered_set<ivec3, IVec3Hash> seen;  // (stepped: a cell once)
  bool over = false;
  Gen(const Stroke& st, size_t c, std::string* w) : s(st), cap(c), why(w) {}
  bool fail(const std::string& w) {
    if (why) *why = w;
    spots.clear();
    return false;
  }
  bool cell(ivec3 c) {  // a stepped spot
    if (!seen.insert(c).second) return true;
    if (spots.size() >= cap) {
      over = true;
      return false;
    }
    Spot sp;
    sp.q = dv(c);
    spots.push_back(sp);
    return true;
  }
  bool turned(D3 q, const double R[3][3]) {
    if (spots.size() >= cap) {
      over = true;
      return false;
    }
    Spot sp;
    sp.q = q;
    std::memcpy(sp.R, R, sizeof sp.R);
    snapTurn(sp.R);
    bool same = true;
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) same &= sp.R[i][j] == (i == j ? 1.0 : 0.0);
    // unturned at a whole cell: a stepped spot (once)
    if (same && std::fabs(q.x - std::round(q.x)) < 1e-9 && std::fabs(q.y - std::round(q.y)) < 1e-9 &&
        std::fabs(q.z - std::round(q.z)) < 1e-9)
      return cell(rnd(q));
    sp.turned = true;
    spots.push_back(sp);
    return true;
  }
};

// From cell a (already given) to b, a cell touching it, through cells that each share a face with the last:
// across first, up or down last. Blocks hold each other only across faces, so a stepped slant is a staircase that
// stays up as one piece (cells meeting only at an edge would each come loose and fall).
template <class F>
bool faceStep(ivec3 a, ivec3 b, F&& f) {
  ivec3 c = a;
  if (c.x != b.x && (c.x = b.x, !f(c))) return false;
  if (c.z != b.z && (c.z = b.z, !f(c))) return false;
  if (c.y != b.y && (c.y = b.y, !f(c))) return false;
  return true;
}
// a line of cells from a to b, each sharing a face with the last
template <class F>
bool cellLine(ivec3 a, ivec3 b, F&& f) {
  ivec3 d = b - a;
  int n = std::max(std::abs(d.x), std::max(std::abs(d.y), std::abs(d.z)));
  if (!f(a)) return false;
  ivec3 last = a;
  for (int k = 1; k <= n; k++) {
    ivec3 c = rnd(dv(a) + dv(d) * ((double)k / n));
    if (!faceStep(last, c, f)) return false;
    last = c;
  }
  return true;
}
// the cells along a polyline (each sharing a face with the last)
template <class F>
bool cellsAlong(const std::vector<D3>& line, F&& f) {
  ivec3 last = rnd(line[0]);
  if (!f(last)) return false;
  for (size_t i = 1; i < line.size(); i++) {
    ivec3 c = rnd(line[i]);
    if (c == last) continue;
    ivec3 d = c - last;
    if (std::max(std::abs(d.x), std::max(std::abs(d.y), std::abs(d.z))) > 1) {
      if (!cellLine(last, c, f)) return false;
    } else if (!faceStep(last, c, f)) {
      return false;
    }
    last = c;
  }
  return true;
}

// The stroke's points on its lattice (the first at 0; stepped: whole numbers)
struct Pts {
  std::vector<D3> m, e;  // main, extra
  D3 at(size_t i) const { return m.empty() ? D3() : m[std::min(i, m.size() - 1)]; }
};

// the box a shape fills (inclusive whole cells of the lattice) from its points
void shapeBox(const Stroke& s, const Pts& p, ivec3& lo, ivec3& hi) {
  ivec3 a = rnd(p.at(0)), b = rnd(p.at(1)), c = rnd(p.at(2));
  if (s.o.equal && (s.shape == Shape::Box || s.shape == Shape::Ball || s.shape == Shape::Prism || s.shape == Shape::Circle)) {
    int dx = b.x - a.x, dz = b.z - a.z;
    int side = std::max(std::abs(dx), std::abs(dz)) + 1;
    int sx = dx < 0 ? -1 : 1, sz = dz < 0 ? -1 : 1;
    // (as high as it is wide; a cut ball only as high as what is left of it, so it stays round: a dome is half)
    int h = s.shape == Shape::Circle ? 1 : s.shape == Shape::Ball ? std::max(1, (int)std::lround(side * (1 - s.o.cut))) : side;
    ivec3 far(a.x + sx * (side - 1), a.y + (s.down ? -1 : 1) * (h - 1), a.z + sz * (side - 1));
    lo = ivec3(std::min(a.x, far.x), std::min(a.y, far.y), std::min(a.z, far.z));
    hi = ivec3(std::max(a.x, far.x), std::max(a.y, far.y), std::max(a.z, far.z));
    return;
  }
  lo = hi = a;
  auto grow = [&](ivec3 q) {
    for (int i = 0; i < 3; i++) {
      lo[i] = std::min(lo[i], q[i]);
      hi[i] = std::max(hi[i], q[i]);
    }
  };
  grow(b);
  if (s.shape == Shape::Circle) {
    hi.y = lo.y = a.y;  // (flat at the first point)
    return;
  }
  grow(c);
  if (s.shape == Shape::Box)
    for (const D3& e : p.e) grow(rnd(e));
}

bool tooBig(ivec3 lo, ivec3 hi) {
  double v = (double)(hi.x - lo.x + 1) * (hi.y - lo.y + 1) * (hi.z - lo.z + 1);
  return v > (double)kTestMax;
}

// every cell of lo..hi for which in(cell middle) holds, hollow: those within `thick` of the outside along the grid,
// and those meeting the outside at an edge, so the shell's cells share faces all round and it holds together (cells
// that only meet at edges would each come loose and fall)
template <class In>
bool solidCells(Gen& g, ivec3 lo, ivec3 hi, In&& in, Fill fill, int thick, bool flat = false) {
  if (tooBig(lo, hi)) return g.fail("too big to work out");
  auto inside = [&](int x, int y, int z) { return in(D3(x + 0.5, y + 0.5, z + 0.5)); };
  for (int y = lo.y; y <= hi.y; y++)
    for (int z = lo.z; z <= hi.z; z++)
      for (int x = lo.x; x <= hi.x; x++) {
        if (!inside(x, y, z)) continue;
        if (fill != Fill::Filled) {
          bool edge = false;
          int t = fill == Fill::Frame ? 1 : std::clamp(thick, 1, 5);
          for (int k = 1; k <= t && !edge; k++)
            for (int a = 0; a < 3 && !edge; a++) {
              if (flat && a == 1) continue;
              for (int sgn = -1; sgn <= 1 && !edge; sgn += 2) {
                ivec3 n(x, y, z);
                n[a] += sgn * k;
                edge = !inside(n.x, n.y, n.z);
              }
            }
          for (int dy = flat ? 0 : -1; dy <= (flat ? 0 : 1) && !edge; dy++)
            for (int dz = -1; dz <= 1 && !edge; dz++)
              for (int dx = -1; dx <= 1 && !edge; dx++)
                if ((dx != 0) + (dy != 0) + (dz != 0) == 2) edge = !inside(x + dx, y + dy, z + dz);
          if (!edge) continue;
        }
        if (!g.cell(ivec3(x, y, z))) return false;
      }
  return true;
}

}  // namespace

std::vector<std::pair<double, double>> prismCorners(int sides, bool star, bool equal) {
  std::vector<std::pair<double, double>> v;
  double mnx = 1e9, mxx = -1e9, mnz = 1e9, mxz = -1e9;
  for (int i = 0; i < sides; i++) {
    double a = kPi / 2 + kPi / sides + 2 * kPi * i / sides;
    double x = std::cos(a), z = std::sin(a);
    if (std::fabs(x) < 1e-12) x = 0;
    if (std::fabs(z) < 1e-12) z = 0;
    mnx = std::min(mnx, x), mxx = std::max(mxx, x), mnz = std::min(mnz, z), mxz = std::max(mxz, z);
    v.push_back({x, z});
    if (star) {
      double b = a + kPi / sides;
      v.push_back({0.5 * std::cos(b), 0.5 * std::sin(b)});
    }
  }
  double cx = (mnx + mxx) * 0.5, cz = (mnz + mxz) * 0.5, hx = (mxx - mnx) * 0.5, hz = (mxz - mnz) * 0.5;
  if (equal) hx = hz = std::max(hx, hz);
  for (auto& c : v) c = {(c.first - cx) / hx, (c.second - cz) / hz};
  return v;
}

namespace {

bool genLine(Gen& g, const Stroke& s, const Pts& p) {
  std::vector<D3> through{p.at(0)};
  for (const D3& e : p.e) through.push_back(e);
  if (p.m.size() > 1) through.push_back(p.at(1));
  std::vector<D3> line = through.size() > 2 ? curveThrough(through, 0.2) : through;
  if (!s.o.smooth) {
    if (line.size() == 1) return g.cell(rnd(line[0]));
    return cellsAlong(line, [&](ivec3 c) { return g.cell(c); });
  }
  std::vector<D3> at, way;
  alongPolyline(line, 1.0, at, way);
  for (size_t i = 0; i < at.size(); i++) {
    D3 u = way[i];
    int k = std::fabs(u.x) >= std::fabs(u.y) && std::fabs(u.x) >= std::fabs(u.z) ? 0 : std::fabs(u.y) >= std::fabs(u.z) ? 1 : 2;
    D3 e;
    e[k] = u[k] < 0 ? -1 : 1;
    double R[3][3];
    turnFromTo(e, u, R);
    if (!g.turned(at[i], R)) return false;
  }
  return true;
}

bool genWall(Gen& g, const Stroke& s, const Pts& p) {
  std::vector<D3> through{p.at(0)};
  for (const D3& e : p.e) through.push_back(e);
  if (p.m.size() > 1) through.push_back(p.at(1));
  std::vector<D3> foot = through.size() > 2 ? curveThrough(through, 0.2) : through;
  D3 V = p.at(2) - p.at(1);  // up the wall (leaning with it)
  bool frame = s.o.fill == Fill::Frame;
  if (!s.o.smooth) {
    std::vector<ivec3> base;
    if (foot.size() == 1) base.push_back(rnd(foot[0]));
    else cellsAlong(foot, [&](ivec3 c) {
        if (base.empty() || base.back() != c) base.push_back(c);
        return true;
      });
    // the rows go up the wall's lean by face steps too, so a leaning stepped wall holds together
    std::vector<ivec3> ups;
    cellLine(ivec3(0, 0, 0), rnd(V), [&](ivec3 c) {
      ups.push_back(c);
      return true;
    });
    size_t n = ups.size() - 1;
    for (size_t j = 0; j <= n; j++) {
      for (size_t i = 0; i < base.size(); i++) {
        if (frame && j != 0 && j != n && i != 0 && i + 1 != base.size()) continue;
        if (!g.cell(base[i] + ups[j])) return false;
      }
    }
    return true;
  }
  std::vector<D3> at, way;
  alongPolyline(foot, 1.0, at, way);
  double hv = length(V);
  int m = hv < 1e-9 ? 1 : (int)std::ceil(hv - 1e-9) + 1;
  for (size_t i = 0; i < at.size(); i++) {
    D3 u = way[i];
    D3 v = V - u * dot(u, V);
    if (length(v) < 1e-6) v = D3(0, 1, 0) - u * u.y;  // (no height yet: standing up)
    if (length(v) < 1e-6) v = D3(1, 0, 0) - u * u.x;
    v = normalize(v);
    double R[3][3];
    nearestTurn(u, v, R);
    for (int j = 0; j < m; j++) {
      if (frame && j != 0 && j != m - 1 && i != 0 && i + 1 != at.size()) continue;
      D3 q = at[i] + (m > 1 ? V * ((double)j / (m - 1)) : D3());
      if (!g.turned(q, R)) return false;
    }
  }
  return true;
}

bool genFloor(Gen& g, const Stroke& s, const Pts& p) {
  ivec3 a = rnd(p.at(0)), b = rnd(p.at(1));
  bool frame = s.o.fill == Fill::Frame;
  if (p.e.empty()) {
    ivec3 lo(std::min(a.x, b.x), a.y, std::min(a.z, b.z)), hi(std::max(a.x, b.x), a.y, std::max(a.z, b.z));
    if (tooBig(lo, hi)) return g.fail("too big to work out");
    for (int z = lo.z; z <= hi.z; z++)
      for (int x = lo.x; x <= hi.x; x++) {
        if (frame && x != lo.x && x != hi.x && z != lo.z && z != hi.z) continue;
        if (!g.cell(ivec3(x, a.y, z))) return false;
      }
    return true;
  }
  // corners: start, extras, end (flat, at the start's height)
  std::vector<std::pair<double, double>> v;
  v.push_back({a.x + 0.5, a.z + 0.5});
  for (const D3& e : p.e) v.push_back({std::round(e.x) + 0.5, std::round(e.z) + 0.5});
  if (p.m.size() > 1) v.push_back({b.x + 0.5, b.z + 0.5});
  double mnx = 1e18, mxx = -1e18, mnz = 1e18, mxz = -1e18;
  for (auto& c : v) mnx = std::min(mnx, c.first), mxx = std::max(mxx, c.first), mnz = std::min(mnz, c.second), mxz = std::max(mxz, c.second);
  ivec3 lo((int)std::floor(mnx), a.y, (int)std::floor(mnz)), hi((int)std::floor(mxx), a.y, (int)std::floor(mxz));
  if (tooBig(lo, hi)) return g.fail("too big to work out");
  auto onEdge = [&](double x, double z) {
    for (size_t i = 0; i < v.size(); i++) {
      const auto& c0 = v[i];
      const auto& c1 = v[(i + 1) % v.size()];
      if (segDist(x, z, c0.first, c0.second, c1.first, c1.second) <= 0.5) return true;
    }
    return false;
  };
  for (int z = lo.z; z <= hi.z; z++)
    for (int x = lo.x; x <= hi.x; x++) {
      double cx = x + 0.5, cz = z + 0.5;
      bool edge = onEdge(cx, cz);
      if (frame ? !edge : !(edge || (v.size() > 2 && inPoly(v, cx, cz)))) continue;
      if (!g.cell(ivec3(x, a.y, z))) return false;
    }
  return true;
}

bool genBox(Gen& g, const Stroke& s, const Pts& p) {
  ivec3 lo, hi;
  shapeBox(s, p, lo, hi);
  if (tooBig(lo, hi)) return g.fail("too big to work out");
  int t = std::clamp(s.o.thick, 1, 5);
  for (int y = lo.y; y <= hi.y; y++)
    for (int z = lo.z; z <= hi.z; z++)
      for (int x = lo.x; x <= hi.x; x++) {
        if (s.o.fill == Fill::Hollow) {
          int d = std::min({x - lo.x, hi.x - x, y - lo.y, hi.y - y, z - lo.z, hi.z - z});
          if (d >= t) continue;
        } else if (s.o.fill == Fill::Frame) {
          int on = (x == lo.x || x == hi.x) + (y == lo.y || y == hi.y) + (z == lo.z || z == hi.z);
          if (on < 2) continue;
        }
        if (!g.cell(ivec3(x, y, z))) return false;
      }
  return true;
}

// A ball's middle, radii and cut, and the box it fills. The box holds what is left of it (its top part: the whole
// ball is taller); with equal sides it is a true sphere as wide as the box, what is left of it standing on the box's
// floor (a dome is half of it). Extra points: it grows about its middle (its proportions kept) until they are in.
void ballNumbers(const Stroke& s, const Pts& p, ivec3& lo, ivec3& hi, D3& c, D3& r, double& cut) {
  shapeBox(s, p, lo, hi);
  r = D3((hi.x - lo.x + 1) * 0.5, (hi.y - lo.y + 1) * 0.5, (hi.z - lo.z + 1) * 0.5);
  c = D3(lo.x + r.x, lo.y + r.y, lo.z + r.z);
  cut = std::clamp(s.o.cut, 0.0, 0.9);
  if (s.o.equal) {
    r.y = r.x;
    c.y = lo.y + r.y * (1 - 2 * cut);
  } else {
    r.y = r.y / (1 - cut);
    c.y = hi.y + 1.0 - r.y;
  }
  double k = 1;
  for (const D3& e : p.e) {
    D3 q = D3(std::round(e.x) + 0.5, std::round(e.y) + 0.5, std::round(e.z) + 0.5) - c;
    double f = std::sqrt((q.x / r.x) * (q.x / r.x) + (q.y / r.y) * (q.y / r.y) + (q.z / r.z) * (q.z / r.z));
    k = std::max(k, f * 1.0001);
  }
  if (k > 1) {
    r = r * k;
    const double yCut = c.y - r.y + 2 * r.y * cut;
    lo = ivec3((int)std::floor(c.x - r.x), (int)std::floor(yCut), (int)std::floor(c.z - r.z));
    hi = ivec3((int)std::ceil(c.x + r.x), (int)std::ceil(c.y + r.y), (int)std::ceil(c.z + r.z));
  }
}

bool genBall(Gen& g, const Stroke& s, const Pts& p) {
  ivec3 lo, hi;
  D3 r, c;
  double cut;
  ballNumbers(s, p, lo, hi, c, r, cut);
  const double yCut = c.y - r.y + 2 * r.y * cut;
  auto in = [&](D3 q) {
    if (q.y < yCut) return false;
    D3 d = q - c;
    return (d.x / r.x) * (d.x / r.x) + (d.y / r.y) * (d.y / r.y) + (d.z / r.z) * (d.z / r.z) < 1.0;
  };
  if (s.o.fill == Fill::Frame) {  // three rings about its middle
    auto ring = [&](D3 q) {
      if (!in(q)) return false;
      D3 d = q - c;
      return std::fabs(d.x) <= 0.5 || std::fabs(d.y) <= 0.5 || std::fabs(d.z) <= 0.5;
    };
    Gen tmp(s, g.cap, nullptr);
    if (!solidCells(tmp, lo, hi, in, Fill::Hollow, 1)) return g.fail(tmp.over ? "too many blocks" : "too big to work out");
    for (const Spot& sp : tmp.spots)
      if (ring(D3(sp.q.x + 0.5, sp.q.y + 0.5, sp.q.z + 0.5)) && !g.cell(rnd(sp.q))) return false;
    return true;
  }
  return solidCells(g, lo, hi, in, s.o.fill, s.o.thick);
}

bool genPrism(Gen& g, const Stroke& s, const Pts& p) {
  ivec3 lo, hi;
  shapeBox(s, p, lo, hi);
  int sides = std::clamp(s.o.sides, 3, 64);
  bool round = sides >= 64 && !s.o.star;
  auto corners = prismCorners(std::min(sides, 64), s.o.star, s.o.equal);
  double ex = (hi.x - lo.x + 1) * 0.5, ez = (hi.z - lo.z + 1) * 0.5;
  double bx = lo.x + ex, bz = lo.z + ez, y0 = lo.y;
  double H = hi.y + 1.0 - y0;
  double top = std::clamp(s.o.top, 0.0, 4.0);
  // the first extra point places the top's middle (it leans), and may raise it
  double sx = 0, sz = 0;
  if (!p.e.empty()) {
    const D3& e = p.e[0];
    sx = std::round(e.x) + 0.5 - bx;
    sz = std::round(e.z) + 0.5 - bz;
    H = std::max(H, std::round(e.y) + 1.0 - y0);
  }
  ivec3 blo = lo, bhi = hi;
  bhi.y = (int)std::ceil(y0 + H) - 1;
  double grow = std::max(1.0, top);
  blo.x = (int)std::floor(std::min(bx - ex * grow, bx + sx - ex * grow));
  bhi.x = (int)std::ceil(std::max(bx + ex * grow, bx + sx + ex * grow));
  blo.z = (int)std::floor(std::min(bz - ez * grow, bz + sz - ez * grow));
  bhi.z = (int)std::ceil(std::max(bz + ez * grow, bz + sz + ez * grow));
  auto in = [&](D3 q) {
    double f = (q.y - y0) / H;
    if (f < 0 || f > 1) return false;
    double k = 1 + (top - 1) * f;
    if (k <= 1e-6) return false;
    double u = (q.x - (bx + sx * f)) / (ex * k), w = (q.z - (bz + sz * f)) / (ez * k);
    if (round) return u * u + w * w < 1.0;
    return inPoly(corners, u, w);
  };
  if (s.o.fill == Fill::Frame) {  // its rims, and (not round) its edges up from each corner
    Gen tmp(s, g.cap, nullptr);
    if (!solidCells(tmp, blo, bhi, in, Fill::Hollow, 1, true)) return g.fail(tmp.over ? "too many blocks" : "too big to work out");
    int yTop = bhi.y;
    for (const Spot& sp : tmp.spots) {
      int y = (int)std::lround(sp.q.y);
      bool rim = y == lo.y || y == yTop;
      bool edge = false;
      if (!round && !rim) {
        double f = (sp.q.y + 0.5 - y0) / H, k = 1 + (top - 1) * f;
        double cxx = bx + sx * f, czz = bz + sz * f;
        for (size_t i = 0; i < corners.size() && !edge; i += s.o.star ? 2 : 1) {
          double vx = cxx + corners[i].first * ex * k, vz = czz + corners[i].second * ez * k;
          double dx = sp.q.x + 0.5 - vx, dz = sp.q.z + 0.5 - vz;
          edge = dx * dx + dz * dz <= 0.75 * 0.75;
        }
      }
      if ((rim || edge) && !g.cell(rnd(sp.q))) return false;
    }
    return true;
  }
  return solidCells(g, blo, bhi, in, s.o.fill, s.o.thick);
}

bool genCircle(Gen& g, const Stroke& s, const Pts& p) {
  bool ringOnly = s.o.fill != Fill::Filled;
  int t = s.o.fill == Fill::Frame ? 1 : std::clamp(s.o.thick, 1, 5);
  if (!p.e.empty() && p.m.size() > 1) {
    // through three points, at any tilt: the circle about the middle they are all equally far from
    D3 A = p.at(0), B = p.at(1), C = p.e[0];
    D3 ab = B - A, ac = C - A, n = cross(ab, ac);
    double nn = dot(n, n);
    if (nn > 1e-9) {
      D3 ctr = A + (cross(n, ab) * dot(ac, ac) + cross(ac, n) * dot(ab, ab)) * (1.0 / (2 * nn));
      double R = length(A - ctr);
      n = normalize(n);
      D3 e1 = normalize(A - ctr), e2 = cross(n, e1);
      if (!ringOnly && !s.o.smooth) {  // a disc: the cells it passes through
        D3 lo(ctr.x - R - 1, ctr.y - R - 1, ctr.z - R - 1), hi(ctr.x + R + 1, ctr.y + R + 1, ctr.z + R + 1);
        ivec3 l((int)std::floor(lo.x), (int)std::floor(lo.y), (int)std::floor(lo.z)), h((int)std::ceil(hi.x), (int)std::ceil(hi.y), (int)std::ceil(hi.z));
        if (tooBig(l, h)) return g.fail("too big to work out");
        double slab = 0.5 * (std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z));
        for (int y = l.y; y <= h.y; y++)
          for (int z = l.z; z <= h.z; z++)
            for (int x = l.x; x <= h.x; x++) {
              D3 d = D3(x, y, z) - ctr;
              double off = dot(d, n);
              if (std::fabs(off) > slab) continue;
              D3 inPlane = d - n * off;
              if (length(inPlane) > R + 0.5) continue;
              if (!g.cell(ivec3(x, y, z))) return false;
            }
        return true;
      }
      for (int k = 0; k < (ringOnly ? t : (int)std::ceil(R) + 1); k++) {
        double rr = R - k;
        if (rr < 0) break;
        std::vector<D3> loop;
        int m = std::max(8, (int)std::ceil(2 * kPi * rr / 0.2));
        for (int i = 0; i <= m; i++) {
          double a = 2 * kPi * i / m;
          loop.push_back(ctr + e1 * (rr * std::cos(a)) + e2 * (rr * std::sin(a)));
        }
        if (!s.o.smooth) {
          if (!cellsAlong(loop, [&](ivec3 c) { return g.cell(c); })) return false;
          continue;
        }
        std::vector<D3> at, way;
        alongPolyline(loop, 1.0, at, way);
        if (at.size() > 1) at.pop_back(), way.pop_back();  // (the loop's end is its start)
        for (size_t i = 0; i < at.size(); i++) {
          double R3[3][3];
          nearestTurn(way[i], n, R3);
          if (!g.turned(at[i], R3)) return false;
        }
      }
      return true;
    }
  }
  ivec3 lo, hi;
  shapeBox(s, p, lo, hi);
  double ex = (hi.x - lo.x + 1) * 0.5, ez = (hi.z - lo.z + 1) * 0.5;
  double cx = lo.x + ex, cz = lo.z + ez;
  if (ringOnly && s.o.smooth && (ex > 1 || ez > 1)) {
    // a ring of blocks turned to follow it (block middles on an ellipse half a block in from the box's sides)
    for (int k = 0; k < t; k++) {
      double rx = ex - 0.5 - k, rz = ez - 0.5 - k;
      if (rx < 0 || rz < 0) break;
      std::vector<D3> loop;
      int m = std::max(16, (int)std::ceil(2 * kPi * std::max(rx, rz) / 0.1));
      for (int i = 0; i <= m; i++) {
        double a = 2 * kPi * i / m;
        loop.push_back(D3(cx - 0.5 + rx * std::cos(a), lo.y, cz - 0.5 + rz * std::sin(a)));
      }
      std::vector<D3> at, way;
      alongPolyline(loop, 1.0, at, way);
      if (at.size() > 1) at.pop_back(), way.pop_back();
      for (size_t i = 0; i < at.size(); i++) {
        double R[3][3];
        nearestTurn(way[i], D3(0, 1, 0), R);
        if (!g.turned(at[i], R)) return false;
      }
    }
    return true;
  }
  auto in = [&](D3 q) {
    double u = (q.x - cx) / ex, w = (q.z - cz) / ez;
    return u * u + w * w < 1.0;
  };
  return solidCells(g, lo, hi, in, ringOnly ? Fill::Hollow : Fill::Filled, t, true);
}

bool generate(Gen& g, const Stroke& s, const Pts& p) {
  if (p.m.empty()) return g.fail("no points");
  switch (s.shape) {
    case Shape::Single: return g.cell(rnd(p.at(0)));
    case Shape::Line: return genLine(g, s, p);
    case Shape::Wall: return genWall(g, s, p);
    case Shape::Floor: return genFloor(g, s, p);
    case Shape::Box: return genBox(g, s, p);
    case Shape::Ball: return genBall(g, s, p);
    case Shape::Prism: return genPrism(g, s, p);
    case Shape::Circle: return genCircle(g, s, p);
    case Shape::Face: return g.fail("a face is pushed by the truder");
  }
  return g.fail("no such shape");
}

Pts onLattice(const Stroke& s, bool stepped) {
  Pts p;
  if (s.pts.empty()) return p;
  const D3 o = s.pts[0];
  const double k = 1.0 / std::max(1.0 / 16, s.step);
  auto f = [&](D3 q) {
    D3 r = (q - o) * k;
    return stepped ? dv(rnd(r)) : r;
  };
  for (const D3& q : s.pts) p.m.push_back(f(q));
  for (const D3& q : s.extra) p.e.push_back(f(q));
  return p;
}
}  // namespace

void nearestTurn(D3 u, D3 v, double R[3][3]) {
  D3 w = cross(u, v);
  const D3 F[3] = {u, v, w};  // the frame's columns
  // the grid frame (a proper signed permutation) nearest it: the largest sum of F's entries it picks
  static const int perm[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  double best = -1e9;
  int G[3][3] = {};
  for (auto& pm : perm)
    for (int sg = 0; sg < 8; sg++) {
      int M[3][3] = {};
      for (int c = 0; c < 3; c++) M[pm[c]][c] = (sg >> c) & 1 ? -1 : 1;  // column c of G is +-axis pm[c]
      int det = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
      if (det != 1) continue;
      double sc = 0;
      for (int c = 0; c < 3; c++) sc += F[c][pm[c]] * M[pm[c]][c];
      if (sc > best + 1e-12) {
        best = sc;
        std::memcpy(G, M, sizeof G);
      }
    }
  // R = F G^T: it takes G's columns (grid axes) to F's
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double v2 = 0;
      for (int c = 0; c < 3; c++) v2 += F[c][i] * G[j][c];
      R[i][j] = v2;
    }
  snapTurn(R);
}

bool strokeMoves(const Stroke& s, D3 mid, size_t cap, std::vector<Move>& out, std::string* why) {
  out.clear();
  Stroke st = s;
  if (st.shape == Shape::Single) st.o.smooth = false;
  Pts p = onLattice(st, !st.o.smooth);
  Gen g(st, cap, why);
  bool ok = generate(g, st, p);
  if (!ok || g.over) {
    if (g.over && why) *why = "more than " + std::to_string(cap) + " blocks";
    return false;
  }
  const D3 o = st.pts[0];
  const double k = std::max(1.0 / 16, st.step);
  out.reserve(g.spots.size());
  for (const Spot& sp : g.spots) {
    Move m;
    m.shift = o + sp.q * k;
    if (sp.turned) {
      std::memcpy(m.R, sp.R, sizeof m.R);
      m.pivot = mid;
    }
    out.push_back(m);
  }
  return true;
}

bool strokeSolid(const Stroke& s0, Cut& solid, Cut& hole, bool& hollow) {
  hollow = false;
  solid = hole = Cut();
  Stroke s = s0;
  s.step = 1;
  if (s.pts.empty()) return false;
  if (s.shape != Shape::Ball && s.shape != Shape::Prism && s.shape != Shape::Circle) return false;
  if (s.o.fill == Fill::Frame && s.shape != Shape::Circle) return false;
  const Pts p = onLattice(s, true);
  const D3 o = s.pts[0];  // (lattice to world)
  const double t = s.o.fill == Fill::Frame ? 1 : std::clamp(s.o.thick, 1, 5);
  const bool wantHole = s.o.fill != Fill::Filled;
  auto setM = [](Cut& c, D3 c0, D3 c1, D3 c2) {
    for (int i = 0; i < 3; i++) c.m[i][0] = c0[i], c.m[i][1] = c1[i], c.m[i][2] = c2[i];
  };
  if (s.shape == Shape::Ball) {  // (genBall's numbers)
    ivec3 lo, hi;
    D3 r, c;
    double cut;
    ballNumbers(s, p, lo, hi, c, r, cut);
    solid.kind = CutKind::Ball;
    setM(solid, D3(r.x, 0, 0), D3(0, r.y, 0), D3(0, 0, r.z));
    solid.t = o + c;
    solid.low = cut > 0 ? -1 + 2 * cut : -1;
    if (wantHole) {
      const D3 ri(r.x - t, r.y - t, r.z - t);
      const double yCut = c.y - r.y + 2 * r.y * cut;
      const double low = cut > 0 ? (yCut + t - c.y) / ri.y : -1;
      if (ri.x > 0.25 && ri.y > 0.25 && ri.z > 0.25 && low < 0.95) {
        hole = solid;
        setM(hole, D3(ri.x, 0, 0), D3(0, ri.y, 0), D3(0, 0, ri.z));
        hole.low = std::max(-1.0, low);
        hollow = true;
      }
    }
    return true;
  }
  if (s.shape == Shape::Prism) {  // (genPrism's numbers)
    ivec3 lo, hi;
    shapeBox(s, p, lo, hi);
    const double ex = (hi.x - lo.x + 1) * 0.5, ez = (hi.z - lo.z + 1) * 0.5;
    const double bx = lo.x + ex, bz = lo.z + ez, y0 = lo.y;
    double H = hi.y + 1.0 - y0;
    const double top = std::clamp(s.o.top, 0.0, 4.0);
    double sx = 0, sz = 0;
    if (!p.e.empty()) {
      const D3& e = p.e[0];
      sx = std::round(e.x) + 0.5 - bx;
      sz = std::round(e.z) + 0.5 - bz;
      H = std::max(H, std::round(e.y) + 1.0 - y0);
    }
    solid.kind = CutKind::Prism;
    solid.sides = std::clamp(s.o.sides, 3, 64);
    solid.star = s.o.star;
    solid.equal = s.o.equal;
    solid.top = top;
    setM(solid, D3(ex, 0, 0), D3(sx, H, sz), D3(0, 0, ez));
    solid.t = o + D3(bx, y0, bz);
    if (wantHole && H > 2 * t + 0.25) {
      // the hole: as far in from each side, its floor and its roof (its taper kept as near as it goes)
      const double f0 = t / H, f1 = 1 - t / H, k0 = 1 + (top - 1) * f0, k1 = 1 + (top - 1) * f1;
      const double hx = ex * k0 - t, hz = ez * k0 - t, Hi = H - 2 * t;
      if (hx > 0.25 && hz > 0.25) {
        hole = solid;
        hole.top = std::clamp(std::max(0.0, ex * k1 - t) / hx, 0.0, 4.0);
        setM(hole, D3(hx, 0, 0), D3(sx * Hi / H, Hi, sz * Hi / H), D3(0, 0, hz));
        hole.t = o + D3(bx + sx * f0, y0 + t, bz + sz * f0);
        hollow = true;
      }
    }
    return true;
  }
  // Circle: a disc a voxel thick (a round prism)
  solid.kind = CutKind::Prism;
  solid.sides = 64;
  if (!p.e.empty() && p.m.size() > 1) {  // (through three points, at any tilt: genCircle's)
    const D3 A = p.at(0), B = p.at(1), C = p.e[0];
    D3 ab = B - A, ac = C - A, n = cross(ab, ac);
    const double nn = dot(n, n);
    if (nn > 1e-9) {
      const D3 ctr = A + (cross(n, ab) * dot(ac, ac) + cross(ac, n) * dot(ab, ab)) * (1.0 / (2 * nn));
      const double R = length(A - ctr);
      n = normalize(n);
      const D3 e1 = normalize(A - ctr), e2 = cross(n, e1);
      const D3 mid = o + ctr + D3(0.5, 0.5, 0.5);
      setM(solid, e2 * (R + 0.5), n, e1 * (R + 0.5));
      solid.t = mid - n * 0.5;
      if (wantHole && R + 0.5 - t > 0.25) {
        hole = solid;
        setM(hole, e2 * (R + 0.5 - t), n * 2, e1 * (R + 0.5 - t));
        hole.t = mid - n;
        hollow = true;
      }
      return true;
    }
  }
  ivec3 lo, hi;
  shapeBox(s, p, lo, hi);
  const double ex = (hi.x - lo.x + 1) * 0.5, ez = (hi.z - lo.z + 1) * 0.5;
  setM(solid, D3(ex, 0, 0), D3(0, 1, 0), D3(0, 0, ez));
  solid.t = o + D3(lo.x + ex, lo.y, lo.z + ez);
  if (wantHole && ex - t > 0.25 && ez - t > 0.25) {
    hole = solid;
    setM(hole, D3(ex - t, 0, 0), D3(0, 2, 0), D3(0, 0, ez - t));
    hole.t = solid.t - D3(0, 0.5, 0);
    hollow = true;
  }
  return true;
}

bool strokeCells(const Stroke& s, size_t cap, std::vector<ivec3>& out, std::string* why) {
  out.clear();
  Stroke st = s;
  st.o.smooth = false;
  st.step = 1;
  Pts p = onLattice(st, true);
  Gen g(st, cap, why);
  bool ok = generate(g, st, p);
  if (!ok || g.over) {
    if (g.over && why) *why = "more than " + std::to_string(cap) + " blocks";
    return false;
  }
  const ivec3 o = rnd(st.pts[0]);
  for (const Spot& sp : g.spots) out.push_back(o + rnd(sp.q));
  std::sort(out.begin(), out.end(), [](ivec3 a, ivec3 b) {
    if (a.y != b.y) return a.y < b.y;
    if (a.z != b.z) return a.z < b.z;
    return a.x < b.x;
  });
  return true;
}

}  // namespace build
