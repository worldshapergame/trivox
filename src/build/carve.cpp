#include "build/carve.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "build/stroke.h"
#include <unordered_map>
#include <unordered_set>

namespace build {

D3 Cut::map(D3 p) const {
  return D3(m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + t.x, m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + t.y,
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + t.z);
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEps = 1e-5;  // (1/16 voxel units: a hundred-thousandth of a voxel's sixteenth)
// numbers in names: in 2^-24 of the model frame's units. Fine, so that cutters that meet (the blocks of a build carved
// with, turned 30 degrees) meet within kEps once rounded: their faces then go where they touch. Rounded coarser (a
// 64th), each turned cutter's faces moved by up to a 30th of a unit, leaving a paper-thin wall between them.
constexpr double kQ = 16777216;

// ---------------------------------------------------------------- 3x3 helpers
void inv3(const double a[3][3], double o[3][3]) {
  double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  double k = std::fabs(det) > 1e-300 ? 1.0 / det : 0.0;
  o[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * k;
  o[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * k;
  o[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * k;
  o[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * k;
  o[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * k;
  o[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * k;
  o[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * k;
  o[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * k;
  o[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * k;
}
D3 mulm(const double a[3][3], D3 p) {
  return D3(a[0][0] * p.x + a[0][1] * p.y + a[0][2] * p.z, a[1][0] * p.x + a[1][1] * p.y + a[1][2] * p.z,
            a[2][0] * p.x + a[2][1] * p.y + a[2][2] * p.z);
}
D3 mulmT(const double a[3][3], D3 p) {  // the transpose times p
  return D3(a[0][0] * p.x + a[1][0] * p.y + a[2][0] * p.z, a[0][1] * p.x + a[1][1] * p.y + a[2][1] * p.z,
            a[0][2] * p.x + a[1][2] * p.y + a[2][2] * p.z);
}
// the cut's own frame from the target frame
D3 unmap(const Cut& c, D3 p) {
  double iv[3][3];
  inv3(c.m, iv);
  return mulm(iv, p - c.t);
}
double maxScale(const Cut& c) {  // the longest a unit of the own frame can become
  double s = 0;
  for (int j = 0; j < 3; j++) s = std::max(s, std::sqrt(c.m[0][j] * c.m[0][j] + c.m[1][j] * c.m[1][j] + c.m[2][j] * c.m[2][j]));
  return s;
}

// ---------------------------------------------------------------- polygons and BSP trees (csg.js's way)
struct CV {
  D3 p, n;  // n: the surface's own direction there (smooth surfaces), or zero
};
struct CP {
  std::vector<CV> v;
  D3 pn;  // plane: dot(pn, p) = pw, pn facing out
  double pw = 0;
  uint8_t shade = 0;
  void flip() {
    std::reverse(v.begin(), v.end());
    for (CV& c : v) c.n = -c.n;
    pn = -pn;
    pw = -pw;
  }
};
bool setPlane(CP& p) {  // Newell's normal; false for a polygon with no area
  D3 n;
  const size_t k = p.v.size();
  if (k < 3) return false;
  D3 c;
  for (size_t i = 0; i < k; i++) {
    const D3 &a = p.v[i].p, &b = p.v[(i + 1) % k].p;
    n.x += (a.y - b.y) * (a.z + b.z);
    n.y += (a.z - b.z) * (a.x + b.x);
    n.z += (a.x - b.x) * (a.y + b.y);
    c = c + a;
  }
  double l = length(n);
  if (l < 1e-10) return false;
  p.pn = n * (1.0 / l);
  p.pw = dot(p.pn, c * (1.0 / (double)k));
  return true;
}
CP makePoly(std::initializer_list<D3> pts, uint8_t shade = 0) {
  CP p;
  for (const D3& q : pts) p.v.push_back({q, D3()});
  p.shade = shade;
  setPlane(p);
  return p;
}

enum { COPLANAR = 0, FRONT = 1, BACK = 2, SPANNING = 3 };
// polygon p split by the plane (n, w): its parts go to the lists (coplanar ones by which way they face)
// (a polygon wholly on one side is moved there, not copied, when given as an rvalue)
template <class P>
void split(D3 n, double w, P&& p, std::vector<CP>& cf, std::vector<CP>& cb, std::vector<CP>& f, std::vector<CP>& b) {
  int type = 0;
  static thread_local std::vector<int> types;
  types.resize(p.v.size());
  for (size_t i = 0; i < p.v.size(); i++) {
    double t = dot(n, p.v[i].p) - w;
    int ty = t < -kEps ? BACK : t > kEps ? FRONT : COPLANAR;
    type |= ty;
    types[i] = ty;
  }
  switch (type) {
    case COPLANAR: (dot(n, p.pn) > 0 ? cf : cb).push_back(std::forward<P>(p)); break;
    case FRONT: f.push_back(std::forward<P>(p)); break;
    case BACK: b.push_back(std::forward<P>(p)); break;
    default: {
      CP fp, bp;
      fp.shade = bp.shade = p.shade;
      fp.pn = bp.pn = p.pn;
      fp.pw = bp.pw = p.pw;
      const size_t k = p.v.size();
      for (size_t i = 0; i < k; i++) {
        size_t j = (i + 1) % k;
        int ti = types[i], tj = types[j];
        const CV &vi = p.v[i], &vj = p.v[j];
        if (ti != BACK) fp.v.push_back(vi);
        if (ti != FRONT) bp.v.push_back(vi);
        if ((ti | tj) == SPANNING) {
          double t = (w - dot(n, vi.p)) / dot(n, vj.p - vi.p);
          CV m;
          m.p = vi.p + (vj.p - vi.p) * t;
          m.n = vi.n + (vj.n - vi.n) * t;
          if (length(m.n) > 1e-9) m.n = normalize(m.n);
          fp.v.push_back(m);
          bp.v.push_back(m);
        }
      }
      if (fp.v.size() >= 3) f.push_back(std::move(fp));
      if (bp.v.size() >= 3) b.push_back(std::move(bp));
    }
  }
}

struct Bsp {
  struct Node {
    D3 n;
    double w = 0;
    bool has = false;
    int front = -1, back = -1;
    std::vector<CP> polys;
  };
  std::vector<Node> nodes;
  bool empty() const { return nodes.empty() || !nodes[0].has; }
  void build(std::vector<CP> list) {
    if (list.empty()) return;
    if (nodes.empty()) nodes.emplace_back();
    std::vector<std::pair<int, std::vector<CP>>> st;
    st.push_back({0, std::move(list)});
    while (!st.empty()) {
      int ni = st.back().first;
      std::vector<CP> l = std::move(st.back().second);
      st.pop_back();
      if (l.empty()) continue;
      size_t first = 0;
      if (!nodes[(size_t)ni].has) {  // (the polygon it takes its plane from stays here whole: a polygon a little off
                                     // its own plane would otherwise go down to a child of the same plane forever)
        nodes[(size_t)ni].n = l[0].pn;
        nodes[(size_t)ni].w = l[0].pw;
        nodes[(size_t)ni].has = true;
        nodes[(size_t)ni].polys.push_back(std::move(l[0]));
        first = 1;
      }
      std::vector<CP> f, b;
      {
        Node& N = nodes[(size_t)ni];
        for (size_t i = first; i < l.size(); i++) split(N.n, N.w, std::move(l[i]), N.polys, N.polys, f, b);
      }
      if (!f.empty()) {
        if (nodes[(size_t)ni].front < 0) {
          nodes[(size_t)ni].front = (int)nodes.size();
          nodes.emplace_back();
        }
        st.push_back({nodes[(size_t)ni].front, std::move(f)});
      }
      if (!b.empty()) {
        if (nodes[(size_t)ni].back < 0) {
          nodes[(size_t)ni].back = (int)nodes.size();
          nodes.emplace_back();
        }
        st.push_back({nodes[(size_t)ni].back, std::move(b)});
      }
    }
  }
  // the polygons' parts outside this solid (inside: behind every plane it ends at)
  std::vector<CP> clip(std::vector<CP> list) const {
    if (empty()) return list;
    std::vector<CP> out;
    std::vector<std::pair<int, std::vector<CP>>> st;
    st.push_back({0, std::move(list)});
    while (!st.empty()) {
      int ni = st.back().first;
      std::vector<CP> l = std::move(st.back().second);
      st.pop_back();
      const Node& N = nodes[(size_t)ni];
      std::vector<CP> f, b;
      for (CP& p : l) split(N.n, N.w, std::move(p), f, b, f, b);
      if (N.front >= 0) st.push_back({N.front, std::move(f)});
      else for (CP& p : f) out.push_back(std::move(p));
      if (N.back >= 0) st.push_back({N.back, std::move(b)});
    }
    return out;
  }
  void clipTo(const Bsp& o) {
    for (Node& N : nodes) N.polys = o.clip(std::move(N.polys));
  }
  void invert() {
    for (Node& N : nodes) {
      for (CP& p : N.polys) p.flip();
      N.n = -N.n;
      N.w = -N.w;
      std::swap(N.front, N.back);
    }
  }
  std::vector<CP> all() const {
    std::vector<CP> out;
    for (const Node& N : nodes) out.insert(out.end(), N.polys.begin(), N.polys.end());
    return out;
  }
};

std::vector<CP> csgSubtract(std::vector<CP> A, std::vector<CP> B) {
  if (A.empty() || B.empty()) return A;
  Bsp a, b;
  a.build(std::move(A));
  b.build(std::move(B));
  a.invert();
  a.clipTo(b);
  b.clipTo(a);
  b.invert();
  b.clipTo(a);
  b.invert();
  a.build(b.all());
  a.invert();
  return a.all();
}
std::vector<CP> csgIntersect(std::vector<CP> A, std::vector<CP> B) {
  if (A.empty() || B.empty()) return {};
  Bsp a, b;
  a.build(std::move(A));
  b.build(std::move(B));
  a.invert();
  b.clipTo(a);
  b.invert();
  a.clipTo(b);
  b.clipTo(a);
  a.build(b.all());
  a.invert();
  return a.all();
}
std::vector<CP> csgUnion(std::vector<CP> A, std::vector<CP> B) {
  if (A.empty()) return B;
  if (B.empty()) return A;
  Bsp a, b;
  a.build(std::move(A));
  b.build(std::move(B));
  a.clipTo(b);
  b.clipTo(a);
  b.invert();
  b.clipTo(a);
  b.invert();
  a.build(b.all());
  return a.all();
}

// ---------------------------------------------------------------- convex solids, cut down by planes
struct Box3 {
  D3 lo, hi;
  bool overlaps(const Box3& o) const {
    return lo.x <= o.hi.x && hi.x >= o.lo.x && lo.y <= o.hi.y && hi.y >= o.lo.y && lo.z <= o.hi.z && hi.z >= o.lo.z;
  }
  // overlaps by more than a touch along every axis (e: how much less counts as a touch)
  bool meets(const Box3& o, double e) const {
    return lo.x < o.hi.x - e && hi.x > o.lo.x + e && lo.y < o.hi.y - e && hi.y > o.lo.y + e && lo.z < o.hi.z - e &&
           hi.z > o.lo.z + e;
  }
  void grow(D3 p) {
    lo = D3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
    hi = D3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
  }
  static Box3 none() { return {D3(1e300, 1e300, 1e300), D3(-1e300, -1e300, -1e300)}; }
};
std::vector<CP> boxPolys(D3 a, D3 b, uint8_t shade = 0) {
  std::vector<CP> o;
  D3 c[8];
  for (int k = 0; k < 8; k++) c[k] = D3((k & 1) ? b.x : a.x, (k & 2) ? b.y : a.y, (k & 4) ? b.z : a.z);
  // (counter-clockwise seen from outside)
  o.push_back(makePoly({c[0], c[4], c[6], c[2]}, shade));  // -x
  o.push_back(makePoly({c[1], c[3], c[7], c[5]}, shade));  // +x
  o.push_back(makePoly({c[0], c[1], c[5], c[4]}, shade));  // -y
  o.push_back(makePoly({c[2], c[6], c[7], c[3]}, shade));  // +y
  o.push_back(makePoly({c[0], c[2], c[3], c[1]}, shade));  // -z
  o.push_back(makePoly({c[4], c[5], c[7], c[6]}, shade));  // +z
  return o;
}
struct Plane {
  D3 n;
  double w;
};
// a convex polyhedron (its faces) cut down to the side of each plane behind it (dot(n, p) <= w). The faces each
// plane leaves are marked as the cutter's surface (`surf`).
struct Convex {
  std::vector<CP> faces;
  std::vector<char> surf;
  void cut(const Plane& pl) {
    std::vector<CP> nf;
    std::vector<char> ns;
    std::vector<D3> capPts;
    std::vector<std::pair<D3, D3>> edges;  // the cap's edges (each face's edge on the plane, the other way round)
    bool any = false;
    auto on = [&](D3 p) { return std::fabs(dot(pl.n, p) - pl.w) <= kEps * 1.01; };
    auto backEdges = [&](const CP& q) {
      const size_t k = q.v.size();
      for (size_t j = 0; j < k; j++) {
        const D3 &a = q.v[j].p, &c = q.v[(j + 1) % k].p;
        if (!on(a)) continue;
        capPts.push_back(a);
        if (on(c) && length(c - a) > 1e-9 && !(edges.size() == 1 && edges[0].first.x == 1e300)) edges.push_back({c, a});
      }
    };
    nf.reserve(faces.size() + 1);
    ns.reserve(faces.size() + 1);
    for (size_t i = 0; i < faces.size(); i++) {
      CP& p = faces[i];
      double lo = 1e300, hi = -1e300;
      for (const CV& v : p.v) {
        double d = dot(pl.n, v.p) - pl.w;
        lo = std::min(lo, d), hi = std::max(hi, d);
      }
      if (hi <= kEps && lo >= -kEps && dot(pl.n, p.pn) > 0) {  // (lying in the plane, facing out: the cap itself)
        any = true;
        for (const CV& v : p.v) capPts.push_back(v.p);
        edges.clear();
        edges.push_back({D3(1e300, 0, 0), D3()});  // (no chain: the cap from its points)
        continue;
      }
      if (hi <= kEps) {  // (behind it: kept as it is)
        backEdges(p);
        nf.push_back(std::move(p));
        ns.push_back(surf[i]);
        continue;
      }
      any = true;
      if (lo >= -kEps) continue;  // (in front of it: gone)
      std::vector<CP> cf, cb, f, b;
      split(pl.n, pl.w, p, cf, cb, f, b);
      for (CP& q : b) {
        backEdges(q);
        nf.push_back(std::move(q));
        ns.push_back(surf[i]);
      }
    }
    faces = std::move(nf);
    surf = std::move(ns);
    if (!any) return;  // (all of it is behind the plane)
    std::vector<D3> u;
    // the cap: its edges chained into a loop (each corner exactly where the faces beside it have theirs)
    bool chained = !edges.empty() && edges[0].first.x != 1e300;
    if (chained) {
      std::vector<char> used(edges.size(), 0);
      u.push_back(edges[0].first);
      D3 cur = edges[0].second;
      used[0] = 1;
      for (size_t step = 0; step < edges.size(); step++) {
        if (length(cur - u[0]) < kEps * 8) break;
        u.push_back(cur);
        size_t best = edges.size();
        double bd = kEps * 8;
        for (size_t e = 0; e < edges.size(); e++) {
          if (used[e]) continue;
          double d = length(edges[e].first - cur);
          if (d < bd) bd = d, best = e;
        }
        if (best == edges.size()) {
          chained = false;
          break;
        }
        used[best] = 1;
        cur = edges[best].second;
      }
      if (chained && length(cur - u[0]) >= kEps * 8) chained = false;
      if (!chained) u.clear();
    }
    if (!chained) {  // the cap: the points on the plane, in order round their middle
      for (const D3& q : capPts) {
        bool dup = false;
        for (const D3& e : u) dup = dup || length(e - q) < kEps * 8;
        if (!dup) u.push_back(q);
      }
      if (u.size() < 3) return;
      D3 mid;
      for (const D3& q : u) mid = mid + q;
      mid = mid * (1.0 / (double)u.size());
      D3 ax = std::fabs(pl.n.x) < 0.9 ? D3(1, 0, 0) : D3(0, 1, 0);
      D3 e1 = normalize(cross(pl.n, ax)), e2 = cross(pl.n, e1);
      std::sort(u.begin(), u.end(), [&](const D3& a, const D3& b) {
        return std::atan2(dot(a - mid, e2), dot(a - mid, e1)) < std::atan2(dot(b - mid, e2), dot(b - mid, e1));
      });
    }
    if (u.size() < 3) return;
    CP cap;
    for (const D3& q : u) cap.v.push_back({q, D3()});
    if (!setPlane(cap)) return;
    if (dot(cap.pn, pl.n) < 0) cap.flip();
    cap.pn = pl.n;  // (exactly the plane it was cut by: its corners lie on it)
    cap.pw = pl.w;
    faces.push_back(std::move(cap));
    surf.push_back(1);
  }
  bool emptySolid() const { return faces.size() < 4; }
  // whether the plane cuts anything off (some corner in front of it)
  bool cuts(const Plane& pl) const {
    for (const CP& p : faces)
      for (const CV& v : p.v)
        if (dot(pl.n, v.p) > pl.w + kEps) return true;
    return false;
  }
  void corners(std::vector<D3>& out) const {
    out.clear();
    for (const CP& p : faces)
      for (const CV& v : p.v) out.push_back(v.p);
  }
};
Convex convexBox(const Box3& b) {
  Convex c;
  c.faces = boxPolys(b.lo, b.hi);
  c.surf.assign(c.faces.size(), 0);
  return c;
}
// a plane through three points, facing away from `inside`
bool planeOf(D3 a, D3 b, D3 c, D3 inside, Plane& out) {
  D3 n = cross(b - a, c - a);
  double l = length(n);
  if (l < 1e-12) return false;
  n = n * (1.0 / l);
  double w = dot(n, a);
  if (dot(n, inside) > w) n = -n, w = -w;
  out = {n, w};
  return true;
}
bool planeTouches(const Plane& pl, const Box3& b) {  // some of the box is in front of the plane
  for (int k = 0; k < 8; k++) {
    D3 c((k & 1) ? b.hi.x : b.lo.x, (k & 2) ? b.hi.y : b.lo.y, (k & 4) ? b.hi.z : b.lo.z);
    if (dot(pl.n, c) > pl.w + kEps) return true;
  }
  return false;
}

// the surface's own direction at a point of a round cutter's surface (target frame), or zero (flat faces)
D3 roundNormal(const Cut& c, D3 p) {
  D3 u = unmap(c, p);
  D3 g;
  if (c.kind == CutKind::Ball) {
    if (c.low > -1 && u.y < c.low + 1e-6) return D3();  // (a dome's floor: flat)
    g = u;
  } else if (c.kind == CutKind::Prism && c.sides >= 64 && !c.star) {
    double r = std::sqrt(u.x * u.x + u.z * u.z);
    if (r < 1e-9 || u.y < 1e-6 || u.y > 1 - 1e-6) return D3();
    g = D3(u.x / r, -(c.top - 1), u.z / r);
  } else {
    return D3();
  }
  double iv[3][3];
  inv3(c.m, iv);
  return normalize(mulmT(iv, g));  // (normals go by the inverse transpose)
}

// A ball's square of facets (its corners on the unit ball, in order) as two triangles: split along the diagonal that
// folds outward (the other corner behind the first triangle), so the facets make a convex solid and their planes
// bound exactly what they enclose
const int kTriA[2][3] = {{0, 1, 2}, {0, 2, 3}}, kTriB[2][3] = {{0, 1, 3}, {1, 2, 3}};
const int (*ballSplit(const D3 u[4]))[3] {
  D3 n = cross(u[1] - u[0], u[2] - u[0]);
  if (dot(n, u[0]) < 0) n = -n;
  return dot(n, u[3] - u[0]) <= 0 ? kTriA : kTriB;
}
// the facets of a round solid: about 1.5 units (a tenth of a voxel) across where the cutter is biggest, at least lo
int roundSteps(double scale, double turn, int lo) { return std::clamp((int)std::ceil(scale * turn / 1.5), lo, 4096); }
double colLen(const double m[3][3], int j) { return std::sqrt(m[0][j] * m[0][j] + m[1][j] * m[1][j] + m[2][j] * m[2][j]); }
int ballSteps(const Cut& c) { return c.steps > 0 ? std::min(c.steps, 4096) : roundSteps(maxScale(c), kPi / 2, 8); }
int circleSteps(const Cut& c) {
  return c.steps > 0 ? std::clamp(c.steps, 3, 4096) : roundSteps(std::max(colLen(c.m, 0), colLen(c.m, 2)), 2 * kPi, 32);
}

// a convex cutter's solid inside the box (the box's faces where it reaches past it)
std::vector<CP> convexSolid(const Cut& c, const std::vector<Plane>& planes, const Box3& box) {
  Convex cv = convexBox(box);
  for (const Plane& pl : planes) {
    if (!cv.cuts(pl)) continue;
    cv.cut(pl);
    if (cv.emptySolid()) return {};
  }
  // the round surface's own directions at its corners (shading it smooth across the facets)
  for (size_t i = 0; i < cv.faces.size(); i++) {
    if (!cv.surf[i]) continue;
    for (CV& v : cv.faces[i].v) v.n = roundNormal(c, v.p);
  }
  return std::move(cv.faces);
}

// a prism's base corners (own frame): its corners, or a circle's fine enough for its size
std::vector<std::pair<double, double>> prismBase(const Cut& c) {
  if (c.sides >= 64 && !c.star) {
    const int n = circleSteps(c);
    std::vector<std::pair<double, double>> v;
    for (int i = 0; i < n; i++) {
      double a = 2 * kPi * i / n;
      v.push_back({std::cos(a), std::sin(a)});
    }
    return v;
  }
  return prismCorners(std::clamp(c.sides, 3, 64), c.star, c.equal);
}
// a convex prism's planes (each side facing away from its middle)
void prismPlanes(const Cut& c, const std::vector<std::pair<double, double>>& base, std::vector<Plane>& out) {
  double mx = 0, mz = 0;
  for (auto& q : base) mx += q.first, mz += q.second;
  mx /= (double)base.size();
  mz /= (double)base.size();
  const double k = std::max(0.0, c.top);
  const D3 inside = c.map(D3(mx * (1 + k) * 0.5, 0.5, mz * (1 + k) * 0.5));
  Plane pl;
  if (planeOf(c.map(D3(0, 0, 0)), c.map(D3(1, 0, 0)), c.map(D3(0, 0, 1)), inside, pl)) out.push_back(pl);  // base
  if (k > 1e-9 && planeOf(c.map(D3(0, 1, 0)), c.map(D3(1, 1, 0)), c.map(D3(0, 1, 1)), inside, pl)) out.push_back(pl);
  const size_t n = base.size();
  for (size_t i = 0; i < n; i++) {
    auto a = base[i], b = base[(i + 1) % n];
    D3 p0 = c.map(D3(a.first, 0, a.second)), p1 = c.map(D3(b.first, 0, b.second));
    D3 q1 = k > 1e-9 ? c.map(D3(b.first * k, 1, b.second * k)) : c.map(D3(0, 1, 0));
    if (planeOf(p0, p1, q1, inside, pl)) out.push_back(pl);
  }
}

// ---- the fast way: a convex solid cut by a convex cutter (most cuts: a whole block by a ball, a box, a prism)
// whether a solid's faces make a convex solid (every corner behind every face)
bool isConvex(const std::vector<CP>& s) {
  if (s.size() < 4) return false;
  for (const CP& f : s)
    for (const CP& g : s)
      for (const CV& v : g.v)
        if (dot(f.pn, v.p) - f.pw > kEps * 10) return false;
  return true;
}
// A polygon against a convex solid's planes: the parts outside it (keepInside false) or the part inside (true). A
// polygon lying in one of the planes is outside when it faces the other way (sameIn) or always (!sameIn).
void clipConvex(CP p, const std::vector<Plane>& planes, bool keepInside, bool sameIn, std::vector<CP>& out) {
  for (const Plane& pl : planes) {
    double lo = 1e300, hi = -1e300;
    for (const CV& v : p.v) {
      double d = dot(pl.n, v.p) - pl.w;
      lo = std::min(lo, d), hi = std::max(hi, d);
    }
    if (hi <= kEps && lo >= -kEps) {  // (in the plane)
      if (sameIn && dot(p.pn, pl.n) > 0) continue;
      if (!keepInside) out.push_back(std::move(p));
      return;
    }
    if (hi <= kEps) continue;
    if (lo >= -kEps) {
      if (!keepInside) out.push_back(std::move(p));
      return;
    }
    std::vector<CP> cf, cb, f, b;
    split(pl.n, pl.w, p, cf, cb, f, b);
    if (!keepInside)
      for (CP& q : f) out.push_back(std::move(q));
    if (b.empty()) return;
    p = std::move(b[0]);
  }
  if (keepInside) out.push_back(std::move(p));
}
// A convex solid inside a box from its faces (polygons facing out, each on one of its planes): its faces within the
// box, and the box's faces within it. (A solid cut down plane by plane goes wrong where many planes meet at nearly the
// same angle, as a fine ball's facets do; faces known exactly do not.)
std::vector<CP> solidInBox(std::vector<CP>& faces, const std::vector<Plane>& planes, const Box3& box) {
  std::vector<CP> bf = boxPolys(box.lo, box.hi), out;
  std::vector<Plane> bp;
  for (const CP& f : bf) bp.push_back({f.pn, f.pw});
  for (CP& f : faces) clipConvex(std::move(f), bp, true, true, out);
  for (CP& f : bf) clipConvex(std::move(f), planes, true, false, out);
  return out;
}

// A polygon's corners facing away from `inside`, its plane set (false: no area)
// (a polygon just made, its corners' own directions already facing out: those stay as they are when it turns round)
bool facingOut(CP& p, D3 inside) {
  if (!setPlane(p)) return false;
  if (dot(p.pn, inside) - p.pw > 0) {
    p.flip();
    for (CV& c : p.v) c.n = -c.n;
    if (!setPlane(p)) return false;
  }
  return true;
}

// A ball's facets in the directions the box lies in: a cube's 6 faces each split steps x steps (equal angles) and
// pressed onto the ball, each square two triangles (split so they fold outward: the facets make a convex solid). A
// point of the box outside that solid lies in front of the facet its direction from the middle passes through, so
// only the facets in the directions the box lies in are needed (all of them when the box holds the middle). Their
// planes, and themselves (smooth: each corner has the ball's own direction there). A dome: the facets cut off below
// its floor, and the floor.
void ballFaces(const Cut& c, const Box3& box, std::vector<Plane>& planes, std::vector<CP>& faces) {
  planes.clear();
  faces.clear();
  const int n = ballSteps(c);
  auto onBall = [&](int face, int i, int j) {
    double a = std::tan(kPi / 4 * (-1 + 2.0 * i / n)), b = std::tan(kPi / 4 * (-1 + 2.0 * j / n));
    int ax = face >> 1;
    double s = (face & 1) ? -1 : 1;
    D3 p;
    p[ax] = s;
    p[(ax + 1) % 3] = s * a;
    p[(ax + 2) % 3] = b;
    return normalize(p);
  };
  double iv[3][3];
  inv3(c.m, iv);
  // the box's directions from the ball's middle (own frame): a cone round its middle's, out to its farthest corner
  D3 own[8], mid;
  for (int k = 0; k < 8; k++) {
    own[k] = mulm(iv, D3((k & 1) ? box.hi.x : box.lo.x, (k & 2) ? box.hi.y : box.lo.y, (k & 4) ? box.hi.z : box.lo.z) - c.t);
    mid = mid + own[k] * 0.125;
  }
  double cosCone = -2;  // (below -1: every direction)
  {
    // (the middle inside the parallelepiped, or near it: every direction)
    D3 e0 = own[1] - own[0], e1 = own[2] - own[0], e2 = own[4] - own[0];
    double E[3][3] = {{e0.x, e1.x, e2.x}, {e0.y, e1.y, e2.y}, {e0.z, e1.z, e2.z}}, Ei[3][3];
    inv3(E, Ei);
    D3 q = mulm(Ei, -own[0]);
    bool holds = q.x > -0.05 && q.x < 1.05 && q.y > -0.05 && q.y < 1.05 && q.z > -0.05 && q.z < 1.05;
    if (!holds && length(mid) > 1e-12) {
      D3 d = normalize(mid);
      double lo = 1;
      for (const D3& p : own) lo = std::min(lo, dot(d, normalize(p)));
      if (lo > 0.05) cosCone = lo, mid = d;  // (wider than a half: all of them)
    }
  }
  const double coneAng = cosCone > -2 ? std::acos(std::clamp(cosCone, -1.0, 1.0)) : 0;
  const D3 ctr = c.map(D3());
  std::vector<int> st;  // (face, i0, i1, j0, j1)
  for (int f = 0; f < 6; f++) {
    st.insert(st.end(), {f, 0, n, 0, n});
    while (!st.empty()) {
      const int j1 = st.back(); st.pop_back();
      const int j0 = st.back(); st.pop_back();
      const int i1 = st.back(); st.pop_back();
      const int i0 = st.back(); st.pop_back();
      const int ff = st.back(); st.pop_back();
      if (cosCone > -2) {  // (a patch: its directions within its middle's spread; skipped when outside the cone)
        D3 c4[4] = {onBall(ff, i0, j0), onBall(ff, i1, j0), onBall(ff, i1, j1), onBall(ff, i0, j1)};
        D3 pm = normalize(c4[0] + c4[1] + c4[2] + c4[3]);
        double lo = 1;
        for (const D3& q : c4) lo = std::min(lo, dot(pm, q));
        double spread = std::acos(std::clamp(lo, -1.0, 1.0)) + 1e-6;
        if (std::acos(std::clamp(dot(pm, mid), -1.0, 1.0)) > coneAng + spread) continue;
      }
      if (i1 - i0 == 1 && j1 - j0 == 1) {
        D3 u[4] = {onBall(ff, i0, j0), onBall(ff, i1, j0), onBall(ff, i1, j1), onBall(ff, i0, j1)};
        D3 q[4];
        for (int k = 0; k < 4; k++) q[k] = c.map(u[k]);
        const int(*tri)[3] = ballSplit(u);
        for (int k2 = 0; k2 < 2; k2++) {
          const int* t = tri[k2];
          Plane pl;
          if (!planeOf(q[t[0]], q[t[1]], q[t[2]], ctr, pl)) continue;
          planes.push_back(pl);
          CP poly;
          for (int k = 0; k < 3; k++) poly.v.push_back({q[t[k]], normalize(mulmT(iv, u[t[k]]))});
          if (!setPlane(poly)) continue;
          if (dot(poly.pn, pl.n) < 0) std::reverse(poly.v.begin(), poly.v.end());
          poly.pn = pl.n;
          poly.pw = pl.w;
          faces.push_back(std::move(poly));
        }
        continue;
      }
      int im = i1 - i0 > 1 ? (i0 + i1) / 2 : i1, jm = j1 - j0 > 1 ? (j0 + j1) / 2 : j1;
      st.insert(st.end(), {ff, i0, im, j0, jm});
      if (im < i1) st.insert(st.end(), {ff, im, i1, j0, jm});
      if (jm < j1) st.insert(st.end(), {ff, i0, im, jm, j1});
      if (im < i1 && jm < j1) st.insert(st.end(), {ff, im, i1, jm, j1});
    }
  }
  if (c.low > -1) {  // a dome: the facets above its floor, and the floor (a square across the ball, within them)
    Plane fl;
    if (!planeOf(c.map(D3(0, c.low, 0)), c.map(D3(1, c.low, 0)), c.map(D3(0, c.low, 1)), c.map(D3(0, (c.low + 1) * 0.5, 0)), fl))
      return;
    std::vector<CP> kept;
    const std::vector<Plane> floorOnly{fl};
    for (CP& f : faces) clipConvex(std::move(f), floorOnly, true, true, kept);
    const double e = 1.01;
    CP cap;
    for (D3 q : {D3(-e, c.low, -e), D3(e, c.low, -e), D3(e, c.low, e), D3(-e, c.low, e)}) cap.v.push_back({c.map(q), D3()});
    if (setPlane(cap)) {
      if (dot(cap.pn, fl.n) < 0) cap.flip();
      cap.pn = fl.n;
      cap.pw = fl.w;
      clipConvex(std::move(cap), planes, true, false, kept);
    }
    faces = std::move(kept);
    planes.push_back(fl);
  }
}
std::vector<CP> ballSolid(const Cut& c, const Box3& box) {
  std::vector<Plane> planes;
  std::vector<CP> faces;
  ballFaces(c, box, planes, faces);
  return solidInBox(faces, planes, box);
}

// A convex prism's faces (its base, its top unless it comes to a point, its sides; a round one's sides smooth) and
// planes
void prismFaces(const Cut& c, const std::vector<std::pair<double, double>>& base, std::vector<Plane>& planes,
                std::vector<CP>& faces) {
  planes.clear();
  faces.clear();
  prismPlanes(c, base, planes);
  const size_t n = base.size();
  if (n < 3) return;
  double mx = 0, mz = 0;
  for (auto& q : base) mx += q.first, mz += q.second;
  mx /= (double)n;
  mz /= (double)n;
  const double k = std::max(0.0, c.top);
  const D3 inside = c.map(D3(mx * (1 + k) * 0.5, 0.5, mz * (1 + k) * 0.5));
  const bool round = c.sides >= 64 && !c.star;
  double iv[3][3];
  inv3(c.m, iv);
  // (a round one's own direction along a side line: the same all the way up it)
  auto sideNormal = [&](double a) { return normalize(mulmT(iv, D3(std::cos(a), -(c.top - 1), std::sin(a)))); };
  CP bot, top;
  for (size_t i = 0; i < n; i++) {
    bot.v.push_back({c.map(D3(base[i].first, 0, base[i].second)), D3()});
    if (k > 1e-9) top.v.push_back({c.map(D3(base[i].first * k, 1, base[i].second * k)), D3()});
  }
  if (facingOut(bot, inside)) faces.push_back(std::move(bot));
  if (k > 1e-9 && facingOut(top, inside)) faces.push_back(std::move(top));
  for (size_t i = 0; i < n; i++) {
    const auto a = base[i], b = base[(i + 1) % n];
    const double aa = std::atan2(a.second, a.first), ab = std::atan2(b.second, b.first);
    const D3 na = round ? sideNormal(aa) : D3(), nb = round ? sideNormal(ab) : D3();
    CP sd;
    sd.v.push_back({c.map(D3(a.first, 0, a.second)), na});
    sd.v.push_back({c.map(D3(b.first, 0, b.second)), nb});
    if (k > 1e-9) {
      sd.v.push_back({c.map(D3(b.first * k, 1, b.second * k)), nb});
      sd.v.push_back({c.map(D3(a.first * k, 1, a.second * k)), na});
    } else {
      const double am = std::atan2(a.second + b.second, a.first + b.first);
      sd.v.push_back({c.map(D3(0, 1, 0)), round ? sideNormal(am) : D3()});
    }
    if (facingOut(sd, inside)) faces.push_back(std::move(sd));
  }
}
std::vector<CP> prismSolid(const Cut& c, const std::vector<std::pair<double, double>>& base, const Box3& box) {
  std::vector<Plane> planes;
  std::vector<CP> faces;
  prismFaces(c, base, planes, faces);
  return solidInBox(faces, planes, box);
}

// A convex cutter near the box: its planes, and its surface there (polygons facing out, smooth where it is round).
// False for cutters that are not convex (stars, models).
bool convexCutter(const Cut& c, const Box3& box, std::vector<Plane>& planes, std::vector<CP>& surface) {
  planes.clear();
  surface.clear();
  if (c.kind == CutKind::Ball) {
    ballFaces(c, box, planes, surface);
    return true;
  }
  if (c.kind == CutKind::Model || (c.kind == CutKind::Prism && c.star)) return false;
  if (c.kind == CutKind::Prism) {
    prismFaces(c, prismBase(c), planes, surface);
    return true;
  }
  // a box, a half space: its few planes, its solid near the box as its surface (the box's own faces there lie outside
  // what is cut, and go)
  std::vector<Plane> pls;
  if (c.kind == CutKind::Box) {
    const D3 ctr = c.map(D3());
    for (int a = 0; a < 3; a++)
      for (int s = -1; s <= 1; s += 2) {
        D3 u, v, w;
        u[a] = s;
        v[a] = s, v[(a + 1) % 3] = 1;
        w[a] = s, w[(a + 2) % 3] = 1;
        Plane pl;
        if (planeOf(c.map(u), c.map(v), c.map(w), ctr, pl)) pls.push_back(pl);
      }
  } else {
    Plane pl;
    if (planeOf(c.map(D3(0, 0, 0)), c.map(D3(1, 0, 0)), c.map(D3(0, 0, 1)), c.map(D3(0, -1, 0)), pl)) pls.push_back(pl);
  }
  surface = convexSolid(c, pls, box);
  planes = std::move(pls);
  return true;
}

// a model's surface as polygons in a frame (`map`), the closed part (boxes, and polygons that enclose a solid) apart
// from lone sheets; the closed parts made one solid
template <class Map>
void modelPolys(const ModelDef& m, Map&& map, bool mirrors, std::vector<CP>& solid, std::vector<CP>& sheets) {
  std::vector<std::vector<CP>> parts;
  for (const ModelBox& b : m.boxes) {
    std::vector<CP> bp = boxPolys(D3(b.a[0], b.a[1], b.a[2]), D3(b.b[0], b.b[1], b.b[2]));
    parts.push_back(std::move(bp));
  }
  const bool closed = modelHasInside(m);
  std::vector<CP> polys;
  for (const ModelPoly& p : m.polys) {
    CP q;
    for (int i = 0; i < p.n; i++) q.v.push_back({D3(p.v[i]), p.smooth ? D3(p.cornerNormal(i)) : D3()});
    q.shade = p.shade;
    if (!setPlane(q)) continue;
    if (dot(q.pn, D3(p.normal)) < 0) {  // (the model's own normal says which way it faces)
      std::reverse(q.v.begin(), q.v.end());
      setPlane(q);
    }
    polys.push_back(std::move(q));
  }
  // into the frame
  auto place = [&](std::vector<CP>& l) {
    for (CP& p : l) {
      for (CV& v : p.v) {
        D3 n0 = v.n;
        D3 a = map(v.p);
        if (length(n0) > 1e-9) v.n = normalize(map(v.p + n0 * 0.01) - a);  // (good enough for a turn and a size)
        v.p = a;
      }
      if (mirrors) std::reverse(p.v.begin(), p.v.end());
      setPlane(p);
    }
  };
  for (auto& bp : parts) place(bp);
  place(polys);
  if (closed) parts.push_back(std::move(polys));
  else sheets.insert(sheets.end(), polys.begin(), polys.end());
  for (auto& bp : parts) solid = csgUnion(std::move(solid), std::move(bp));
}

double signedVolume(const std::vector<CP>& s) {  // (divergence theorem; a closed surface facing out)
  double v = 0;
  for (const CP& p : s)
    for (size_t i = 1; i + 1 < p.v.size(); i++) v += dot(p.v[0].p, cross(p.v[i].p, p.v[i + 1].p));
  return v / 6.0;
}

// a cutter's solid near the box (a model cutter: all of it)
std::vector<CP> cutterSolid(Registry& reg, const Cut& c, const Box3& box) {
  std::vector<Plane> planes;
  switch (c.kind) {
    case CutKind::Ball: return ballSolid(c, box);
    case CutKind::Box: {
      const D3 ctr = c.map(D3());
      for (int a = 0; a < 3; a++)
        for (int s = -1; s <= 1; s += 2) {
          D3 u, v, w;
          u[a] = s;
          v[a] = s, v[(a + 1) % 3] = 1;
          w[a] = s, w[(a + 2) % 3] = 1;
          Plane pl;
          if (planeOf(c.map(u), c.map(v), c.map(w), ctr, pl)) planes.push_back(pl);
        }
      return convexSolid(c, planes, box);
    }
    case CutKind::Half: {
      Plane pl;
      if (!planeOf(c.map(D3(0, 0, 0)), c.map(D3(1, 0, 0)), c.map(D3(0, 0, 1)), c.map(D3(0, -1, 0)), pl)) return {};
      planes.push_back(pl);
      return convexSolid(c, planes, box);
    }
    case CutKind::Prism: {
      auto base = prismBase(c);
      if (!c.star) return prismSolid(c, base, box);
      // a star: its middle and each point, each convex, made one
      std::vector<std::pair<double, double>> mid;
      for (size_t i = 1; i < base.size(); i += 2) mid.push_back(base[i]);
      std::vector<CP> all = prismSolid(c, mid, box);
      for (size_t i = 0; i < base.size(); i += 2) {
        std::vector<std::pair<double, double>> tri{base[(i + base.size() - 1) % base.size()], base[i], base[i + 1]};
        all = csgUnion(std::move(all), prismSolid(c, tri, box));
      }
      return all;
    }
    case CutKind::Model: {
      const int id = reg.modelOrMake(c.model);
      if (id < 0) return {};
      double det = c.m[0][0] * (c.m[1][1] * c.m[2][2] - c.m[1][2] * c.m[2][1]) -
                   c.m[0][1] * (c.m[1][0] * c.m[2][2] - c.m[1][2] * c.m[2][0]) +
                   c.m[0][2] * (c.m[1][0] * c.m[2][1] - c.m[1][1] * c.m[2][0]);
      std::vector<CP> solid, sheets;
      modelPolys(reg.model(id), [&](D3 p) { return c.map(p); }, det < 0, solid, sheets);
      return solid;  // (a lone sheet cuts nothing)
    }
  }
  return {};
}

// Cracks: where clipping split one polygon's side and not its neighbour's (a T-junction: a flat face round a hole
// is cut into wedges whose sides meet the hole's facets part way), the corner is not a corner of the side, and the
// drawing (its corners rounded to its own grid) leaves a hairline there that the inside shows through. Every corner
// lying on another polygon's side is put into that side.
// (Fast for the many small facets of a groove: corners kept in buckets 1 unit across, a side looks only in the
// buckets its line passes near, and a side two polygons share is worked out once.)
void closeCracks(std::vector<CP>& ps) {
  constexpr double kOn = 2e-4, kOn2 = kOn * kOn;  // (1/16 units: how near a side a corner counts as on it)
  constexpr double kB = 1;                        // (the buckets corners are kept in: 1 unit across)
  constexpr double kNear = 0.8661 * kB + kOn;     // (a bucket whose middle is further from the line holds none)
  std::vector<D3> pts;
  std::unordered_map<long long, std::vector<int>> grid;
  auto bucket = [](double v) { return (int)std::floor(v / kB); };
  auto key = [](int x, int y, int z) {
    return ((long long)(x + 4096) << 26) | ((long long)(y + 4096) << 13) | (long long)(z + 4096);
  };
  auto d2 = [](const D3& a, const D3& b) { const D3 e = a - b; return dot(e, e); };
  std::vector<std::vector<int>> idx(ps.size());  // (each corner's place in pts)
  for (size_t pi = 0; pi < ps.size(); pi++)
    for (const CV& c : ps[pi].v) {
      std::vector<int>& l = grid[key(bucket(c.p.x), bucket(c.p.y), bucket(c.p.z))];
      int at = -1;
      for (int i : l)
        if (d2(pts[(size_t)i], c.p) < kOn2) {
          at = i;
          break;
        }
      if (at < 0) {
        at = (int)pts.size();
        l.push_back(at);
        pts.push_back(c.p);
      }
      idx[pi].push_back(at);
    }
  // the corners on each side, by its two ends (low index first), as t from the low end
  std::unordered_map<unsigned long long, std::vector<std::pair<double, int>>> sides;
  std::vector<std::pair<double, int>> on;
  for (size_t pi = 0; pi < ps.size(); pi++) {
    CP& p = ps[pi];
    const size_t k = p.v.size();
    std::vector<CV> out;
    bool added = false;
    for (size_t i = 0; i < k; i++) {
      const CV a = p.v[i], b = p.v[(i + 1) % k];
      out.push_back(a);
      const int ia = idx[pi][i], ib = idx[pi][(i + 1) % k];
      if (ia == ib) continue;
      const bool fwd = ia < ib;
      const unsigned long long sk = ((unsigned long long)(unsigned)std::min(ia, ib) << 32) | (unsigned)std::max(ia, ib);
      auto found = sides.find(sk);
      if (found == sides.end()) {
        // worked out from the low end to the high one
        const D3 lo = fwd ? a.p : b.p, hi = fwd ? b.p : a.p, d = hi - lo;
        const double L2 = dot(d, d);
        on.clear();
        if (L2 >= 1e-12) {
          const int x0 = bucket(std::min(lo.x, hi.x) - kOn), x1 = bucket(std::max(lo.x, hi.x) + kOn);
          const int y0 = bucket(std::min(lo.y, hi.y) - kOn), y1 = bucket(std::max(lo.y, hi.y) + kOn);
          const int z0 = bucket(std::min(lo.z, hi.z) - kOn), z1 = bucket(std::max(lo.z, hi.z) + kOn);
          for (int bx = x0; bx <= x1; bx++)
            for (int by = y0; by <= y1; by++)
              for (int bz = z0; bz <= z1; bz++) {
                const D3 mid((bx + 0.5) * kB, (by + 0.5) * kB, (bz + 0.5) * kB);
                const double tm = std::clamp(dot(mid - lo, d) / L2, 0.0, 1.0);
                if (d2(mid, lo + d * tm) > kNear * kNear) continue;
                auto it = grid.find(key(bx, by, bz));
                if (it == grid.end()) continue;
                for (int j : it->second) {
                  const D3& q = pts[(size_t)j];
                  const double t = dot(q - lo, d) / L2;
                  if (t <= 0 || t >= 1) continue;
                  if (d2(q, lo + d * t) > kOn2 || d2(q, lo) < kOn2 || d2(q, hi) < kOn2) continue;
                  on.push_back({t, j});
                }
              }
          std::sort(on.begin(), on.end());
        }
        found = sides.emplace(sk, on).first;
      }
      const auto& got = found->second;
      if (got.empty()) continue;
      const bool smooth = length(a.n) > 1e-9 && length(b.n) > 1e-9;
      for (size_t m = 0; m < got.size(); m++) {
        const auto& e = got[fwd ? m : got.size() - 1 - m];
        const double t = fwd ? e.first : 1 - e.first;  // (from a)
        CV c;
        c.p = pts[(size_t)e.second];
        if (smooth) c.n = normalize(a.n * (1 - t) + b.n * t);
        out.push_back(c);
      }
      added = true;
    }
    if (added) p.v = std::move(out);
  }
}

// a model's polygons for the drawing: convex polygons into ones of 3 or 4 corners (one with a corner on a straight
// side, as closeCracks leaves them, as triangles round its middle: a fan from a corner would leave the side whole)
void toModelPolys(const std::vector<CP>& in, std::vector<ModelPoly>& out) {
  for (const CP& p : in) {
    const size_t k = p.v.size();
    if (k < 3) continue;
    // (no area: left out)
    double area = 0;
    for (size_t i = 1; i + 1 < k; i++) area += length(cross(p.v[i].p - p.v[0].p, p.v[i + 1].p - p.v[0].p));
    if (area < 1e-7) continue;
    auto emit = [&](std::initializer_list<const CV*> cs) {
      ModelPoly q;
      q.n = (int)cs.size();
      int i = 0;
      bool smooth = false;
      for (const CV* c : cs) {
        q.v[i] = c->p.f();
        q.vn[i] = length(c->n) > 1e-9 ? c->n.f() : p.pn.f();
        smooth = smooth || length(c->n) > 1e-9;
        i++;
      }
      q.normal = p.pn.f();
      q.smooth = smooth;
      q.shade = p.shade;
      // (a sliver of no size: left out)
      vec3 e = cross(q.v[1] - q.v[0], q.v[2] - q.v[0]);
      if (length(e) < 1e-6f && (q.n == 3 || length(cross(q.v[2] - q.v[0], q.v[3] - q.v[0])) < 1e-6f)) return;
      out.push_back(q);
    };
    bool straight = false;
    for (size_t i = 0; i < k && !straight; i++) {
      const D3 a = p.v[(i + k - 1) % k].p, b = p.v[i].p, c = p.v[(i + 1) % k].p;
      straight = length(cross(b - a, c - b)) <= 1e-3 * length(b - a) * length(c - b);
    }
    if (straight) {
      CV mid;
      D3 n;
      bool smooth = true;
      for (const CV& c : p.v) {
        mid.p = mid.p + c.p * (1.0 / (double)k);
        n = n + c.n;
        smooth = smooth && length(c.n) > 1e-9;
      }
      if (smooth) mid.n = normalize(n);
      for (size_t i = 0; i < k; i++) emit({&mid, &p.v[i], &p.v[(i + 1) % k]});
      continue;
    }
    size_t i = 1;
    while (i + 1 < k) {
      if (i + 2 < k) {
        emit({&p.v[0], &p.v[i], &p.v[i + 1], &p.v[i + 2]});
        i += 2;
      } else {
        emit({&p.v[0], &p.v[i], &p.v[i + 1]});
        i += 1;
      }
    }
  }
}

// ---------------------------------------------------------------- names
long long qn(double v) { return std::llround(v * kQ); }
void putNum(std::string& s, double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%lld", qn(v));
  s += b;
}
bool getNum(const char*& p, double& v) {
  char* e = nullptr;
  long long k = std::strtoll(p, &e, 10);
  if (e == p) return false;
  p = e;
  v = (double)k / kQ;
  return true;
}

}  // namespace

// a cut with its numbers rounded as names keep them (so a cut and the model made from its name agree)
static void roundCut(Cut& c) {
  for (auto& r : c.m)
    for (double& v : r) v = (double)qn(v) / kQ;
  for (int i = 0; i < 3; i++) c.t[i] = (double)qn(c.t[i]) / kQ;
  c.top = std::round(std::clamp(c.top, 0.0, 4.0) * 1000) / 1000;
  c.sides = std::clamp(c.sides, 3, 64);
  c.steps = c.steps > 0 ? std::clamp(c.steps, 3, 4096) : 0;
  c.low = c.kind == CutKind::Ball ? std::round(std::clamp(c.low, -1.0, 1.0) * 1000) / 1000 : -1;
}

std::string carvedName(const std::string& base, const std::vector<Cut>& cuts) {
  std::string s = base + "~c";
  for (size_t k = 0; k < cuts.size(); k++) {
    Cut c = cuts[k];
    roundCut(c);
    if (k) s += ';';
    s += c.keep ? '+' : '-';
    switch (c.kind) {
      case CutKind::Ball:
        s += 'b';
        if (c.low > -1) s += std::to_string((int)std::lround(c.low * 1000));
        break;
      case CutKind::Box: s += 'x'; break;
      case CutKind::Half: s += 'h'; break;
      case CutKind::Prism: {
        char b[48];
        std::snprintf(b, sizeof b, "p%d,%d,%d", c.sides, (int)std::lround(c.top * 1000), (c.star ? 1 : 0) | (c.equal ? 2 : 0));
        s += b;
        break;
      }
      case CutKind::Model: s += 'm' + c.model + '!'; break;
    }
    if (c.steps > 0 && (c.kind == CutKind::Ball || c.kind == CutKind::Prism)) s += '/' + std::to_string(c.steps);
    s += '@';
    bool diag = c.m[0][1] == 0 && c.m[0][2] == 0 && c.m[1][0] == 0 && c.m[1][2] == 0 && c.m[2][0] == 0 && c.m[2][1] == 0;
    if (diag) {
      s += 'd';
      for (int i = 0; i < 3; i++) putNum(s, c.m[i][i]), s += ',';
    } else {
      s += 'f';
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) putNum(s, c.m[i][j]), s += ',';
    }
    putNum(s, c.t.x), s += ',', putNum(s, c.t.y), s += ',', putNum(s, c.t.z);
  }
  return s;
}

bool parseCarved(const std::string& name, std::string& base, std::vector<Cut>& cuts) {
  const size_t at = name.find("~c");
  if (at == std::string::npos || at == 0) return false;
  base = name.substr(0, at);
  cuts.clear();
  const char* p = name.c_str() + at + 2;
  while (*p) {
    Cut c;
    if (*p != '-' && *p != '+') return false;
    c.keep = *p++ == '+';
    char k = *p++;
    if (k == 'b') {
      c.kind = CutKind::Ball;
      if (*p == '-' || (*p >= '0' && *p <= '9')) {
        char* e = nullptr;
        long lw = std::strtol(p, &e, 10);
        if (e == p || lw <= -1000 || lw > 1000) return false;
        p = e;
        c.low = lw / 1000.0;
      }
    } else if (k == 'x') c.kind = CutKind::Box;
    else if (k == 'h') c.kind = CutKind::Half;
    else if (k == 'p') {
      c.kind = CutKind::Prism;
      char* e = nullptr;
      c.sides = (int)std::strtol(p, &e, 10);
      if (e == p || *e != ',') return false;
      p = e + 1;
      int top = (int)std::strtol(p, &e, 10);
      if (e == p || *e != ',') return false;
      p = e + 1;
      int fl = (int)std::strtol(p, &e, 10);
      if (e == p) return false;
      p = e;
      c.top = top / 1000.0;
      c.star = fl & 1;
      c.equal = (fl & 2) != 0;
      if (c.sides < 3 || c.sides > 64) return false;
    } else if (k == 'm') {
      c.kind = CutKind::Model;
      const char* e = std::strchr(p, '!');
      if (!e || e == p) return false;
      c.model.assign(p, (size_t)(e - p));
      if (c.model.find("~c") != std::string::npos) return false;
      p = e + 1;
    } else {
      return false;
    }
    if (*p == '/') {
      char* e = nullptr;
      c.steps = (int)std::strtol(p + 1, &e, 10);
      if (e == p + 1 || c.steps < 3 || c.steps > 4096) return false;
      p = e;
    }
    if (*p++ != '@') return false;
    char f = *p++;
    if (f == 'd') {
      for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) c.m[i][j] = 0;
        if (!getNum(p, c.m[i][i]) || *p++ != ',') return false;
      }
    } else if (f == 'f') {
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
          if (!getNum(p, c.m[i][j]) || *p++ != ',') return false;
    } else {
      return false;
    }
    if (!getNum(p, c.t.x) || *p++ != ',' || !getNum(p, c.t.y) || *p++ != ',' || !getNum(p, c.t.z)) return false;
    cuts.push_back(c);
    if ((int)cuts.size() > kMaxCuts) return false;
    if (*p == ';') p++;
    else if (*p) return false;
  }
  return !cuts.empty();
}

// ---------------------------------------------------------------- the geometry
namespace {
// the model's bounds (its geometry, else its cube)
Box3 modelBounds(const ModelDef& m) {
  Box3 b = Box3::none();
  for (const ModelBox& x : m.boxes) b.grow(D3(x.a[0], x.a[1], x.a[2])), b.grow(D3(x.b[0], x.b[1], x.b[2]));
  for (const ModelPoly& p : m.polys)
    for (int i = 0; i < p.n; i++) b.grow(D3(p.v[i]));
  if (b.lo.x > b.hi.x) b = {D3(0, 0, 0), D3(16, 16, 16)};
  return b;
}
// a cutter's bounds in its own frame (false for a half space, which has none, and a model, whose bounds are its
// model's)
bool ownBounds(const Cut& c, Box3& own) {
  switch (c.kind) {
    case CutKind::Half:
    case CutKind::Model: return false;
    case CutKind::Ball: own = {D3(-1, std::max(-1.0, c.low), -1), D3(1, 1, 1)}; return true;
    case CutKind::Box: own = {D3(-1, -1, -1), D3(1, 1, 1)}; return true;
    case CutKind::Prism: {
      double k = std::max(1.0, c.top);
      own = {D3(-k, 0, -k), D3(k, 1, k)};
      return true;
    }
  }
  return false;
}
// the cut's bounds in its target frame (a half space: none)
bool cutBounds(Registry& reg, const Cut& c, Box3& out) {
  out = Box3::none();
  Box3 own;
  if (c.kind == CutKind::Half) return false;
  if (c.kind == CutKind::Model) {
    const int id = reg.modelOrMake(c.model);
    own = id < 0 ? Box3{D3(0, 0, 0), D3(16, 16, 16)} : modelBounds(reg.model(id));
  } else {
    ownBounds(c, own);
  }
  for (int k = 0; k < 8; k++)
    out.grow(c.map(D3((k & 1) ? own.hi.x : own.lo.x, (k & 2) ? own.hi.y : own.lo.y, (k & 4) ? own.hi.z : own.lo.z)));
  return true;
}
}  // namespace

namespace {
double sheetArea(const std::vector<CP>& s) {
  double a = 0;
  for (const CP& p : s)
    for (size_t i = 1; i + 1 < p.v.size(); i++) a += length(cross(p.v[i].p - p.v[0].p, p.v[i + 1].p - p.v[0].p)) * 0.5;
  return a;
}
// ---- the fast way for any number of cuts
bool surelyInside(const Cut& c, D3 u);
bool surelyOutside(const Cut& c, D3 mid, double rho);
// A polygon (facing the way the carved solid's surface faces there) against one more convex solid, given by its
// planes (facing out of it), that the carved solid lies inside (in) or outside (!in): the parts of it on the carved
// solid's surface. A part lying in one of the planes is that solid's own surface too when it faces the way that
// surface faces for the carved solid (out of it for in, into it for !in): kept once, by the one that wins. Facing
// the other way, the carved solid is not there (it has no thickness there, or that is cut away).
void clipAgainst(CP p, const std::vector<Plane>& planes, bool in, bool wins, std::vector<CP>& out) {
  for (const Plane& pl : planes) {
    double lo = 1e300, hi = -1e300;
    for (const CV& v : p.v) {
      const double d = dot(pl.n, v.p) - pl.w;
      lo = std::min(lo, d), hi = std::max(hi, d);
    }
    if (hi <= kEps && lo >= -kEps) {  // (in the plane)
      const bool same = dot(p.pn, pl.n) > 0;
      if (in) {
        if (wins && same) continue;
        return;
      }
      if (wins && !same) {
        out.push_back(std::move(p));
        return;
      }
      continue;
    }
    if (hi <= kEps) continue;
    if (lo >= -kEps) {
      if (!in) out.push_back(std::move(p));
      return;
    }
    std::vector<CP> cf, cb, f, b;
    split(pl.n, pl.w, p, cf, cb, f, b);
    if (!in)
      for (CP& q : f) out.push_back(std::move(q));
    if (b.empty()) return;
    p = std::move(b[0]);
  }
  if (in) out.push_back(std::move(p));
}
// one of the solids a carved one is made from: the block (in), or a convex cutter (kept: in; taken away: out), its
// planes and its surface near the block (facing the way the carved solid's would)
struct Bounding {
  Cut c;
  bool cutter = false, in = true;
  double iv[3][3] = {};
  std::vector<Plane> planes;
  std::vector<CP> faces;
};
// A convex block cut by convex cutters only (taken away or kept), all at once: what is left lies inside the block,
// inside every kept cutter and outside every one taken away, so its surface is each one's surface where it lies so
// against all the others. Exact, and without BSP trees: a fine ball's thousands of facets cut again and again (a
// groove of balls, a bowl broken into a groove) stay fast. False (the solid as it was) when a cutter is not convex.
bool convexCuts(Registry& reg, std::vector<CP>& solid, const std::vector<Cut>& cuts, const Box3& near) {
  std::vector<Bounding> xs(1);
  for (const CP& f : solid) xs[0].planes.push_back({f.pn, f.pw});
  xs[0].faces = solid;
  for (const Cut& c0 : cuts) {
    Bounding x;
    x.c = c0;
    roundCut(x.c);
    Box3 cb;
    if (cutBounds(reg, x.c, cb) && !cb.overlaps(near)) {  // (out of reach: nothing cut, or nothing kept)
      if (x.c.keep) {
        solid.clear();
        return true;
      }
      continue;
    }
    if (!convexCutter(x.c, near, x.planes, x.faces)) return false;
    x.cutter = true;
    x.in = x.c.keep;
    inv3(x.c.m, x.iv);
    if (!x.in)
      for (CP& f : x.faces) f.flip();
    xs.push_back(std::move(x));
  }
  std::vector<CP> out, cur, next;
  std::vector<D3> us;
  for (size_t k = 0; k < xs.size(); k++)
    for (const CP& f0 : xs[k].faces) {
      cur.assign(1, f0);
      for (size_t l = 0; l < xs.size() && !cur.empty(); l++) {
        if (l == k) continue;
        const Bounding& x = xs[l];
        next.clear();
        for (CP& f : cur) {
          if (x.cutter) {  // (most polygons lie well inside a cutter or well clear of it: no clipping)
            us.clear();
            D3 mid;
            for (const CV& v : f.v) {
              us.push_back(mulm(x.iv, v.p - x.c.t));
              mid = mid + us.back();
            }
            mid = mid * (1.0 / (double)us.size());
            double rho = 0;
            bool inside = true;
            for (const D3& u : us) {
              rho = std::max(rho, length(u - mid));
              inside = inside && surelyInside(x.c, u);
            }
            if (inside || surelyOutside(x.c, mid, rho)) {
              if (inside == x.in) next.push_back(std::move(f));
              continue;
            }
          }
          clipAgainst(std::move(f), x.planes, x.in, l > k, next);
        }
        std::swap(cur, next);
      }
      for (CP& f : cur) out.push_back(std::move(f));
    }
  solid = std::move(out);
  return true;
}

// A model carved: its closed solid and its lone sheets (plants, panes of no thickness), and how much of each there
// was before (volume, area)
struct Carved {
  std::vector<CP> solid, sheets;
  double vol0 = 0, area0 = 0;
  bool same() const { return std::fabs(signedVolume(solid) - vol0) < 1e-3 && std::fabs(sheetArea(sheets) - area0) < 1e-3; }
  // (a sliver where two cutters meet, as thin as their numbers' rounding, is nothing)
  bool none() const { return signedVolume(solid) < 0.01 && sheetArea(sheets) < 0.01; }
};
Carved carveCPs(Registry& reg, const ModelDef& base, const std::vector<Cut>& cuts) {
  Carved r;
  modelPolys(base, [](D3 p) { return p; }, false, r.solid, r.sheets);
  r.vol0 = signedVolume(r.solid);
  r.area0 = sheetArea(r.sheets);
  Box3 near = modelBounds(base);
  near.lo = near.lo - D3(0.5, 0.5, 0.5);
  near.hi = near.hi + D3(0.5, 0.5, 0.5);
  if (r.sheets.empty() && isConvex(r.solid) && convexCuts(reg, r.solid, cuts, near)) return r;  // (the fast way)
  for (const Cut& c0 : cuts) {
    Cut c = c0;
    roundCut(c);
    Box3 cb;
    if (cutBounds(reg, c, cb) && !cb.overlaps(near)) {
      if (c.keep) r.solid.clear(), r.sheets.clear();
      continue;
    }
    if (r.sheets.empty() && isConvex(r.solid)) {  // (the fast way)
      std::vector<Plane> cpl;
      std::vector<CP> surf;
      if (convexCutter(c, near, cpl, surf)) {
        std::vector<Plane> apl;
        for (const CP& f : r.solid) apl.push_back({f.pn, f.pw});
        std::vector<CP> res, inC;
        for (CP& f : r.solid) clipConvex(std::move(f), cpl, c.keep, true, res);
        for (CP& f : surf) clipConvex(std::move(f), apl, true, false, inC);
        for (CP& f : inC) {
          if (!c.keep) f.flip();
          res.push_back(std::move(f));
        }
        r.solid = std::move(res);
        continue;
      }
    }
    std::vector<CP> cs = cutterSolid(reg, c, near);
    if (c.keep) r.solid = csgIntersect(std::move(r.solid), cs);
    else r.solid = csgSubtract(std::move(r.solid), cs);
    if (!r.sheets.empty()) {
      if (cs.empty()) {
        if (c.keep) r.sheets.clear();
        continue;
      }
      Bsp b;
      b.build(std::move(cs));
      if (c.keep) b.invert();
      r.sheets = b.clip(std::move(r.sheets));
    }
  }
  return r;
}
}  // namespace

void carveGeometry(Registry& reg, const ModelDef& base, const std::vector<Cut>& cuts, std::vector<ModelPoly>& out) {
  out.clear();
  Carved r = carveCPs(reg, base, cuts);
  closeCracks(r.solid);
  toModelPolys(r.solid, out);
  toModelPolys(r.sheets, out);
}

// the carved model of a name: a copy of the model it was carved from (what it is, what it does), its geometry carved
static bool buildCarved(Registry& reg, const std::string& name, const std::string& baseName, const std::vector<Cut>& cuts,
                        ModelDef& m, bool& same, bool& none) {
  const int bid = reg.modelOrMake(baseName);
  if (bid < 0) return false;
  const ModelDef& b = reg.model(bid);
  if (b.twinKind == (uint8_t)Twin::Marker) return false;  // (nothing there to carve)
  Carved r = carveCPs(reg, b, cuts);
  none = r.none();
  same = !none && r.same();
  if (none) r.solid.clear(), r.sheets.clear();  // (made from its name: empty, as carveLayer takes it)
  m = b;
  m.name = name;
  m.aliases.clear();
  m.family.clear();
  m.thickness = 0;
  m.growFaces = 0;
  m.fills = false;
  m.boxes.clear();
  m.polys.clear();
  closeCracks(r.solid);
  toModelPolys(r.solid, m.polys);
  toModelPolys(r.sheets, m.polys);
  m.collision.clear();
  m.solid.clear();
  m.exactSolid = false;
  m.generated = m.hidden = true;
  m.carvedOf = bid;
  return true;
}

bool makeCarvedModel(Registry& reg, const std::string& name) {
  std::string baseName;
  std::vector<Cut> cuts;
  if (!parseCarved(name, baseName, cuts)) return false;
  ModelDef m;
  bool same = false, none = false;
  if (!buildCarved(reg, name, baseName, cuts, m, same, none)) return false;
  return reg.addMadeModel(std::move(m)) >= 0;
}

// ---------------------------------------------------------------- the world level
namespace {
// a point of a cut's own frame surely inside the solid it cuts with (its facets: inside the ball they are fitted
// in); false for those not convex (stars, models)
bool surelyInside(const Cut& c, D3 u) {
  switch (c.kind) {
    case CutKind::Ball: {
      const double w = std::cos(1.5 * kPi / 2 / ballSteps(c));
      return dot(u, u) < w * w - 1e-9 && (c.low <= -1 || u.y > c.low + 1e-9);
    }
    case CutKind::Box: return std::fabs(u.x) < 1 - 1e-9 && std::fabs(u.y) < 1 - 1e-9 && std::fabs(u.z) < 1 - 1e-9;
    case CutKind::Half: return u.y < -1e-9;
    case CutKind::Prism: {
      if (c.star || u.y <= 1e-9 || u.y >= 1 - 1e-9) return false;
      double k = 1 + (c.top - 1) * u.y;
      if (k <= 1e-9) return false;
      double x = u.x / k, z = u.z / k;
      if (c.sides >= 64) {
        const double w = std::cos(kPi / circleSteps(c));
        return x * x + z * z < w * w - 1e-9;
      }
      auto v = prismCorners(std::clamp(c.sides, 3, 64), false, c.equal);
      // (convex: on the inner side of every edge, the corners going round counter-clockwise)
      for (size_t i = 0; i < v.size(); i++) {
        auto a = v[i], b = v[(i + 1) % v.size()];
        if ((b.first - a.first) * (z - a.second) - (b.second - a.second) * (x - a.first) <= 1e-9) return false;
      }
      return true;
    }
    case CutKind::Model: return false;
  }
  return false;
}
// a ball (its middle and radius, in a cut's own frame) surely clear of the solid it cuts with: none of it inside
// (the facets lie inside the round solid they are fitted in, so clear of that is clear of them); false for models
bool surelyOutside(const Cut& c, D3 mid, double rho) {
  switch (c.kind) {
    case CutKind::Ball: return length(mid) - rho >= 1 || (c.low > -1 && mid.y + rho <= c.low);
    case CutKind::Box: return std::fabs(mid.x) - rho >= 1 || std::fabs(mid.y) - rho >= 1 || std::fabs(mid.z) - rho >= 1;
    case CutKind::Half: return mid.y - rho >= 0;
    case CutKind::Prism: {
      if (mid.y + rho <= 0 || mid.y - rho >= 1) return true;
      const double y0 = std::max(0.0, mid.y - rho), y1 = std::min(1.0, mid.y + rho);
      const double k = std::max(1 + (c.top - 1) * y0, 1 + (c.top - 1) * y1);  // (the widest it gets there)
      double far = 1;
      if (c.sides < 64 || c.star) {
        far = 0;
        for (const auto& v : prismCorners(std::clamp(c.sides, 3, 64), c.star, c.equal))
          far = std::max(far, std::sqrt(v.first * v.first + v.second * v.second));
      }
      return std::sqrt(mid.x * mid.x + mid.z * mid.z) - rho >= k * far;
    }
    case CutKind::Model: return false;
  }
  return false;
}
// where a box (corners lo, hi of the target frame) lies against a cut: -1 surely clear of it, 1 surely inside it,
// 0 either or across its surface
int boxSide(const Cut& c, D3 lo, D3 hi) {
  double iv[3][3];
  inv3(c.m, iv);
  D3 u[8], mid;
  for (int k = 0; k < 8; k++) {
    u[k] = mulm(iv, D3((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z) - c.t);
    mid = mid + u[k];
  }
  mid = mid * 0.125;
  // (clear of the cutter's own bounds along one of its axes, a touch included: clear of it)
  Box3 ub = Box3::none(), own;
  for (const D3& q : u) ub.grow(q);
  if (ownBounds(c, own))
    for (int i = 0; i < 3; i++)
      if (ub.hi[i] <= own.lo[i] + 1e-9 || ub.lo[i] >= own.hi[i] - 1e-9) return -1;
  double rho = 0;  // (the box in the own frame lies inside the ball about mid through its farthest corner)
  for (const D3& q : u) rho = std::max(rho, length(q - mid));
  if (surelyOutside(c, mid, rho)) return -1;
  for (const D3& q : u)
    if (!surelyInside(c, q)) return 0;
  return 1;
}
}  // namespace

int cutCellSide(const Cut& c, ivec3 cell) {
  return boxSide(c, D3(cell), D3(cell + ivec3(1, 1, 1)));
}

void cutSteps(Cut& c) {
  if (c.steps > 0) return;
  // (world voxels: 16 of the model frame's units each)
  if (c.kind == CutKind::Ball) c.steps = roundSteps(16 * maxScale(c), kPi / 2, 8);
  else if (c.kind == CutKind::Prism && c.sides >= 64 && !c.star)
    c.steps = roundSteps(16 * std::max(colLen(c.m, 0), colLen(c.m, 2)), 2 * kPi, 32);
}

void cutCells(Registry& reg, const Cut& c, ivec3& lo, ivec3& hi) {
  Box3 b;
  if (!cutBounds(reg, c, b)) b = {D3(-1e6, -1e6, -1e6), D3(1e6, 1e6, 1e6)};
  lo = ivec3((int)std::floor(b.lo.x - 1e-6), (int)std::floor(b.lo.y - 1e-6), (int)std::floor(b.lo.z - 1e-6));
  hi = ivec3((int)std::floor(b.hi.x + 1e-6), (int)std::floor(b.hi.y + 1e-6), (int)std::floor(b.hi.z + 1e-6));
}

bool insideCut(Registry& reg, const Cut& c, D3 p) {
  D3 u = unmap(c, p);
  switch (c.kind) {
    case CutKind::Ball: return dot(u, u) < 1 && u.y >= c.low;
    case CutKind::Box: return std::fabs(u.x) < 1 && std::fabs(u.y) < 1 && std::fabs(u.z) < 1;
    case CutKind::Half: return u.y < 0;
    case CutKind::Prism: {
      if (u.y <= 0 || u.y >= 1) return false;
      double k = 1 + (c.top - 1) * u.y;
      if (k <= 1e-9) return false;
      double x = u.x / k, z = u.z / k;
      if (c.sides >= 64 && !c.star) return x * x + z * z < 1;
      auto v = prismCorners(std::clamp(c.sides, 3, 64), c.star, c.equal);
      bool in = false;
      for (size_t i = 0, j = v.size() - 1; i < v.size(); j = i++)
        if ((v[i].second > z) != (v[j].second > z) &&
            x < (v[j].first - v[i].first) * (z - v[i].second) / (v[j].second - v[i].second) + v[i].first)
          in = !in;
      return in;
    }
    case CutKind::Model: {
      const int id = reg.modelOrMake(c.model);
      return id >= 0 && pointInModel(reg.model(id), u.f());
    }
  }
  return false;
}

namespace {
// two models' polygons enclose the same volume and have the same area (the same solid, however it is split up)
bool sameSolid(const std::vector<ModelPoly>& a, const std::vector<ModelPoly>& b) {
  auto measure = [](const std::vector<ModelPoly>& ps, double& vol, double& area) {
    vol = area = 0;
    for (const ModelPoly& p : ps)
      for (int i = 1; i + 1 < p.n; i++) {
        const D3 a0(p.v[0]), a1(p.v[i]), a2(p.v[i + 1]);
        vol += dot(a0, cross(a1, a2)) / 6;
        area += length(cross(a1 - a0, a2 - a0)) / 2;
      }
  };
  double va, aa, vb, ab;
  measure(a, va, aa);
  measure(b, vb, ab);
  return std::fabs(va - vb) < 1e-2 && std::fabs(aa - ab) < 1e-2;
}
}  // namespace

int carveLayer(Registry& reg, const Layer& l, ivec3 cell, const Cut& wc, std::string* why) {
  const ModelDef& md = reg.model(l.model);
  std::string baseName;
  std::vector<Cut> cuts;
  if (md.name.find("~c") != std::string::npos) {
    if (!parseCarved(md.name, baseName, cuts)) {  // (a twin of a carved model: drawn as it is, not carved further)
      if (why) *why = "this block cannot be carved";
      return l.model;
    }
  } else {
    baseName = md.name;
  }
  if (md.twinKind == (uint8_t)Twin::Marker) return l.model;  // (nothing there)
  // world voxels to the model's frame: the block's own cell (the cell less the piece), 1/16 units, then back
  // through the layer's orientation and transform
  const Xform x = l.xf ? reg.xform(l.xf) : Xform();
  Affine A = layerAffine(l.rot, x);
  double am[3][3], ai[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) am[i][j] = A.m[i][j];
  inv3(am, ai);
  const D3 O(cell.x - x.piece[0], cell.y - x.piece[1], cell.z - x.piece[2]);
  Cut w = wc;
  cutSteps(w);
  Cut c = w;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double s = 0;
      for (int k = 0; k < 3; k++) s += ai[i][k] * 16 * w.m[k][j];
      c.m[i][j] = s;
    }
  c.t = mulm(ai, (w.t - O) * 16 - D3(A.t));
  if (c.kind == CutKind::Half) {  // (a half space is its plane: kept the same way whatever point of it was given, so
                                  // a level cut through a row of blocks is one model)
    double iv[3][3];
    inv3(c.m, iv);
    D3 n = normalize(mulmT(iv, D3(0, 1, 0)));
    const D3 o(8, 8, 8);
    c.t = o - n * dot(n, o - c.t);
    int least = 0;
    for (int k = 1; k < 3; k++)
      if (std::fabs(n[k]) < std::fabs(n[least]) - 1e-12) least = k;
    D3 ax;
    ax[least] = 1;
    D3 e1 = normalize(cross(n, ax)), e2 = cross(e1, n);
    for (int k = 0; k < 3; k++) c.m[k][0] = 16 * e1[k], c.m[k][1] = 16 * n[k], c.m[k][2] = 16 * e2[k];
  }
  roundCut(c);
  // what it cannot reach stays (a kept cut leaves nothing of it), what lies wholly inside it goes (or stays). A
  // cutter that only touches the block (a cube cutter beside it, at its corner) does not reach it either: the block
  // stays as it is, not remade as a carved copy of itself
  Box3 cb, mb = modelBounds(md);
  if (cutBounds(reg, c, cb) && !cb.meets(mb, 1e-3)) return c.keep ? -1 : l.model;
  switch (boxSide(c, mb.lo, mb.hi)) {
    case -1: return c.keep ? -1 : l.model;
    case 1: return c.keep ? l.model : -1;
    default: break;
  }
  if ((int)cuts.size() >= kMaxCuts) {
    if (why) *why = "carved as often as a block can be";
    return l.model;
  }
  cuts.push_back(c);
  const std::string name = carvedName(baseName, cuts);
  int id = reg.modelId(name);
  if (id >= 0) return reg.model(id).polys.empty() ? -1 : id;
  ModelDef m;
  bool same = false, none = false;
  if (!buildCarved(reg, name, baseName, cuts, m, same, none)) return l.model;
  if (none) return -1;
  if (same) return l.model;
  // (a carved block's `same` is against the block it was first carved from: a further cut that changes nothing of
  // what is left of it keeps it as it is, not a new shape with one more cut)
  if (cuts.size() > 1 && sameSolid(m.polys, md.polys)) return l.model;
  id = reg.addMadeModel(std::move(m));
  if (id < 0) {
    if (why) *why = "this world has no room for more carved shapes";
    return l.model;
  }
  return id;
}

namespace {
// The base game's round blocks (data/base/models.lua) as the exact solids their facets stand for, in their 0..16
// frame: own frame point u lands at mid + size * u. Matched by name and by their shape (a mod that swaps one for
// something else of the same name keeps cutting with its own polygons).
struct RoundCutter {
  const char* name;
  CutKind kind;
  D3 mid, size;
  double low, top;  // Ball: its lowest y (own frame); Prism: its top's share of the base
  float lo[3], hi[3];  // the model's bounds, to know it is still that shape
};
const RoundCutter kRoundCutters[] = {
    {"sphere", CutKind::Ball, D3(8, 8, 8), D3(8, 8, 8), -1, 1, {0, 0, 0}, {16, 16, 16}},
    {"dome", CutKind::Ball, D3(8, 0, 8), D3(8, 8, 8), 0, 1, {0, 0, 0}, {16, 8, 16}},
    {"cylinder", CutKind::Prism, D3(8, 0, 8), D3(8, 16, 8), -1, 1, {0, 0, 0}, {16, 16, 16}},
    {"cone", CutKind::Prism, D3(8, 0, 8), D3(6, 16, 6), -1, 0, {2, 0, 2}, {14, 16, 14}},
};
const RoundCutter* roundCutter(const ModelDef& md) {
  if (md.polys.empty() || !md.boxes.empty()) return nullptr;
  for (const RoundCutter& r : kRoundCutters) {
    if (md.name != r.name) continue;
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const ModelPoly& p : md.polys)
      for (int k = 0; k < p.n; k++)
        for (int i = 0; i < 3; i++) {
          lo[i] = std::min(lo[i], p.v[k][i]);
          hi[i] = std::max(hi[i], p.v[k][i]);
        }
    for (int i = 0; i < 3; i++)
      if (std::fabs(lo[i] - r.lo[i]) > 0.5f || std::fabs(hi[i] - r.hi[i]) > 0.5f) return nullptr;
    return &r;
  }
  return nullptr;
}
}  // namespace

bool layerCut(Registry& reg, const Layer& l, ivec3 cell, Cut& out) {
  const ModelDef& md = reg.model(l.model);
  if (md.twinKind == (uint8_t)Twin::Marker || md.name.find("~c") != std::string::npos) return false;
  const Xform x = l.xf ? reg.xform(l.xf) : Xform();
  const Affine A = layerAffine(l.rot, x);
  const D3 O(cell.x - x.piece[0], cell.y - x.piece[1], cell.z - x.piece[2]);
  out = Cut();
  const bool cube = md.polys.empty() && md.boxes.size() == 1 && md.boxes[0].a[0] == 0 && md.boxes[0].a[1] == 0 &&
                    md.boxes[0].a[2] == 0 && md.boxes[0].b[0] == 16 && md.boxes[0].b[1] == 16 && md.boxes[0].b[2] == 16;
  if (!cube && md.polys.empty() && md.boxes.empty()) return false;
  // own frame to the model's 0..16: a cube is a Box ([-1, 1] about its middle); the base round blocks are the exact
  // round solids their facets stand for (so a ball block carves a round hole and a line of it a smooth groove); any
  // other model cuts with its own polygons
  D3 sc(1, 1, 1), oc(0, 0, 0);
  out.kind = CutKind::Model;
  if (cube) {
    out.kind = CutKind::Box;
    sc = D3(8, 8, 8), oc = D3(8, 8, 8);
  } else if (const RoundCutter* r = roundCutter(md)) {
    out.kind = r->kind;
    out.low = r->low;
    out.top = r->top;
    sc = r->size, oc = r->mid;
  } else {
    out.model = md.name;
  }
  for (int i = 0; i < 3; i++) {
    double v = A.t[i];
    for (int j = 0; j < 3; j++) {
      out.m[i][j] = A.m[i][j] * sc[j] / 16;
      v += A.m[i][j] * oc[j];
    }
    out.t[i] = O[i] + v / 16;
  }
  return true;
}

Cut movedCut(const Cut& c, const Move& mv) {
  Cut o = c;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      double v = 0;
      for (int k = 0; k < 3; k++) v += mv.R[i][k] * c.m[k][j];
      o.m[i][j] = v * mv.size;
    }
  o.t = mv.apply(c.t);
  return o;
}

bool carveState(Registry& reg, uint32_t state, ivec3 cell, const Cut& wc, uint32_t& out, std::string* why) {
  out = state;
  if (!state) return false;
  const BlockState& s = reg.state(state);
  Layer ls[MAX_LAYERS];
  int n = 0;
  bool changed = false;
  for (int i = 0; i < s.n; i++) {
    const Layer& l = s.l[i];
    int nm;
    if (reg.propTex(s, i).physics != Physics::None) {  // (sand, water and the like go by whole cells: by the cell's middle)
      bool in = insideCut(reg, wc, D3(cell.x + 0.5, cell.y + 0.5, cell.z + 0.5));
      nm = in != wc.keep ? -1 : l.model;
    } else {
      nm = carveLayer(reg, l, cell, wc, why);
    }
    if (nm < 0) {
      changed = true;
      continue;
    }
    ls[n] = l;
    if (nm != l.model) {
      ls[n].model = (uint16_t)nm;
      changed = true;
      if (l.xf && reg.shapeOf(ls[n]).empty) continue;  // (a piece with nothing of its block left in its cell)
    }
    n++;
  }
  if (!changed) return false;
  out = n ? reg.internLayers(ls, n) : 0;
  if (n) {  // (static stays static)
    const BlockState& ns = reg.state(out);
    if (ns.fixed != s.fixed) out = reg.withFixed(out, s.fixed);
  }
  return out != state;
}

bool carveWorld(Registry& reg, const std::function<uint32_t(ivec3)>& get, const Cut& wc0, ivec3 lo, ivec3 hi, size_t cap,
                std::vector<std::pair<ivec3, uint32_t>>& out, std::string* why) {
  out.clear();
  Cut wc = wc0;
  cutSteps(wc);
  ivec3 a, b;
  cutCells(reg, wc, a, b);
  for (int k = 0; k < 3; k++) a[k] = std::max(a[k], lo[k]), b[k] = std::min(b[k], hi[k]);
  std::unordered_set<ivec3, IVec3Hash> seen;
  std::vector<ivec3> todo;
  for (int z = a.z; z <= b.z; z++)
    for (int y = a.y; y <= b.y; y++)
      for (int x = a.x; x <= b.x; x++) todo.push_back(ivec3(x, y, z));
  std::string say;
  for (size_t i = 0; i < todo.size(); i++) {
    const ivec3 cell = todo[i];
    const uint32_t s = get(cell);
    if (!s) continue;
    uint32_t ns = s;
    if (!carveState(reg, s, cell, wc, ns, &say)) continue;
    if (out.size() >= cap) {
      if (why) *why = "That would change more than " + std::to_string(cap) + " blocks";
      out.clear();
      return false;
    }
    out.push_back({cell, ns});
    // a big block's other pieces: the same carved model (the cells beyond the cut's reach come after)
    const BlockState& st = reg.state(s);
    if (!(st.flags & SF_PIECE)) continue;
    for (int k = 0; k < st.n; k++) {
      const Layer& l = st.l[k];
      if (!l.xf) continue;
      ivec3 pl, ph;
      reg.blockCells(l, pl, ph);
      const Xform& x = reg.xform(l.xf);
      const ivec3 O = cell - ivec3(x.piece[0], x.piece[1], x.piece[2]);
      for (int pz = pl.z; pz <= ph.z; pz++)
        for (int py = pl.y; py <= ph.y; py++)
          for (int px = pl.x; px <= ph.x; px++) {
            ivec3 q = O + ivec3(px, py, pz);
            bool inRange = q.x >= a.x && q.x <= b.x && q.y >= a.y && q.y <= b.y && q.z >= a.z && q.z <= b.z;
            if (!inRange && seen.insert(q).second) todo.push_back(q);
          }
    }
  }
  if (out.empty() && why && !say.empty()) *why = say;
  return true;
}

}  // namespace build
