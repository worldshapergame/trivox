// Flat drawings made solid with relief (see registry.h: reliefModel).
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include "world/registry.h"

namespace {
// a place on the 1/4096 grid (the same corner, the same number)
int64_t q4096(double v) { return (int64_t)std::floor(v * 4096 + 0.5); }
int64_t pointKey(vec2 p) { return ((q4096(p.x) + (1 << 25)) << 26) | (q4096(p.y) + (1 << 25)); }
struct EdgeHash {
  size_t operator()(const std::pair<int64_t, int64_t>& e) const {
    return std::hash<int64_t>()(e.first * 1000003 ^ (e.second << 1));
  }
};
// a corner of an outline and what the edge from it to the next corner carries (its chamfer)
struct Corner { vec2 p; float w; };
// the part of a convex outline inside the box (an edge cut short keeps what it carries; the box's own edges carry 0)
std::vector<Corner> clipToBox(std::vector<Corner> p, const float box[4]) {
  for (int side = 0; side < 4 && !p.empty(); side++) {
    const int ax = side >> 1;  // (box: x0, x1, y0, y1)
    const float lim = box[side];
    const bool keepAbove = !(side & 1);
    auto val = [&](vec2 a) { return ax ? a.y : a.x; };
    auto in = [&](vec2 a) { return keepAbove ? val(a) >= lim : val(a) <= lim; };
    std::vector<Corner> o;
    for (size_t i = 0; i < p.size(); i++) {
      const Corner a = p[i], b = p[(i + 1) % p.size()];
      const bool ia = in(a.p), ib = in(b.p);
      if (ia) o.push_back(a);
      if (ia != ib) {
        vec2 c = a.p + (b.p - a.p) * ((lim - val(a.p)) / (val(b.p) - val(a.p)));
        (ax ? c.y : c.x) = lim;
        o.push_back({c, ia ? 0.0f : a.w});  // (leaving: along the box's edge; coming in: the rest of a's edge)
      }
    }
    p.swap(o);
  }
  return p;
}
// on the 1/4096 grid, counter-clockwise, without repeated corners (empty: no area)
std::vector<Corner> tidy(const std::vector<Corner>& p) {
  std::vector<Corner> o;
  for (const Corner& c : p) {
    vec2 q((float)(q4096(c.p.x) / 4096.0), (float)(q4096(c.p.y) / 4096.0));
    if (o.empty() || o.back().p.x != q.x || o.back().p.y != q.y) o.push_back({q, c.w});
    else o.back().w = c.w;  // (the edge from the repeated corner is the one that goes on)
  }
  if (o.size() > 1 && o.front().p.x == o.back().p.x && o.front().p.y == o.back().p.y) o.pop_back();
  if (o.size() < 3) return {};
  double s = 0;
  for (size_t i = 0; i < o.size(); i++) {
    const vec2 a = o[i].p, b = o[(i + 1) % o.size()].p;
    s += (double)a.x * b.y - (double)b.x * a.y;
  }
  if (std::fabs(s) < 1e-6) return {};
  if (s < 0) {  // (turned round: each edge now starts at the corner it ended at)
    const size_t n = o.size();
    std::vector<Corner> r(n);
    for (size_t j = 0; j < n; j++) r[j] = {o[n - 1 - j].p, o[(2 * n - 2 - j) % n].w};
    o.swap(r);
  }
  return o;
}
float cross2(vec2 a, vec2 b) { return a.x * b.y - a.y * b.x; }
float dot2(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
vec2 unit2(vec2 a) {
  const float l = std::sqrt(dot2(a, a));
  return l > 0 ? a * (1.0f / l) : a;
}
// the outline p (counter-clockwise) with each edge moved in by its chamfer w (all one width or 0): the face's
// outline. Empty when the chamfers would not fit (an edge would vanish or turn round)
std::vector<vec2> inset(const std::vector<vec2>& p, const std::vector<float>& w) {
  const size_t n = p.size();
  std::vector<vec2> d(n), a(n), q(n);
  for (size_t i = 0; i < n; i++) {
    d[i] = unit2(p[(i + 1) % n] - p[i]);
    a[i] = p[i] + vec2(-d[i].y, d[i].x) * w[i];
  }
  for (size_t i = 0; i < n; i++) {
    const size_t h = (i + n - 1) % n;
    const float den = cross2(d[h], d[i]);
    if (std::fabs(den) < 1e-6f) q[i] = a[i];  // (a straight corner)
    else q[i] = a[h] + d[h] * (cross2(a[i] - a[h], d[i]) / den);
  }
  for (size_t i = 0; i < n; i++)
    if (dot2(q[(i + 1) % n] - q[i], d[i]) < 0.1f) return {};
  return q;
}
}  // namespace

void reliefModel(const std::vector<ReliefRegion>& regions, const float box[4], std::vector<ModelPoly>& polys,
                 std::vector<ModelBox>& solid) {
  // k: how far its outline is set back (its face's, plus the chamfers'); kf: its face's; q: its face's outline
  struct R { float k, kf; std::vector<vec2> p, q; std::vector<float> w; std::vector<int64_t> key; uint8_t shade; };
  std::vector<R> rs;
  for (const ReliefRegion& g : regions) {
    std::vector<Corner> cs;
    for (size_t i = 0; i < g.pts.size(); i++) cs.push_back({g.pts[i], i < g.bev.size() ? std::max(0.0f, g.bev[i]) : 0.0f});
    cs = tidy(clipToBox(std::move(cs), box));
    if (cs.empty()) continue;
    R r{g.k, g.k, {}, {}, {}, {}, (uint8_t)std::lround(std::clamp(g.dark, 0.0f, 1.0f) * 255)};
    float c = 0;
    for (const Corner& k : cs) r.p.push_back(k.p), c = std::max(c, k.w);
    if (c > 0) {
      for (const Corner& k : cs) r.w.push_back(k.w > 1e-4f ? c : 0.0f);
      r.q = inset(r.p, r.w);
      if (!r.q.empty()) r.k = g.k + c;
    }
    for (vec2 v : r.p) r.key.push_back(pointKey(v));
    rs.push_back(std::move(r));
  }
  std::unordered_map<std::pair<int64_t, int64_t>, int, EdgeHash> edges;  // (from, to): the region with that edge
  for (size_t i = 0; i < rs.size(); i++)
    for (size_t j = 0; j < rs[i].key.size(); j++) edges[{rs[i].key[j], rs[i].key[(j + 1) % rs[i].key.size()]}] = (int)i;
  auto at = [&](vec2 p, float z) { return vec3(p.x - box[0], p.y - box[2], z); };
  uint8_t shade = 0;  // (the region's being drawn)
  auto emit = [&](const vec3* v, int n, vec3 normal) {
    vec3 c = cross(v[1] - v[0], v[2] - v[0]);
    if (n == 4 && length(c) < 1e-6f) c = cross(v[2] - v[0], v[3] - v[0]);
    if (length(c) < 1e-6f) return;  // (no area: corners on one line)
    ModelPoly q;
    q.n = n;
    for (int i = 0; i < n; i++) q.v[i] = v[i], q.vn[i] = normal;
    q.normal = normal;
    q.shade = shade;
    polys.push_back(q);
  };
  for (const R& r : rs) {
    const std::vector<vec2>& p = r.p;
    const int n = (int)p.size();
    shade = r.shade;
    // the faces, front and back (as a fan of quads and a last triangle)
    const std::vector<vec2>& fp = r.q.empty() ? p : r.q;
    for (int j = 1; j + 1 < n;) {
      const int m = j + 2 < n ? 4 : 3;
      vec3 f[4], b[4];
      const int idx[4] = {0, j, j + 1, j + 2};
      for (int i = 0; i < m; i++) {
        f[i] = at(fp[(size_t)idx[i]], 16 - r.kf);
        b[m - 1 - i] = at(fp[(size_t)idx[i]], r.kf);
      }
      emit(f, m, vec3(0, 0, 1));
      emit(b, m, vec3(0, 0, -1));
      j += m - 2;
    }
    // chamfered: from the face's outline down to the outline, front and back: a slope 45 degrees where an edge is
    // chamfered, else straight down (only where a chamfer beside it cut the corner)
    if (!r.q.empty()) {
      const float c = r.k - r.kf;
      for (int i = 0; i < n; i++) {
        const int i2 = (i + 1) % n;
        const vec2 out2 = unit2(vec2(p[(size_t)i2].y - p[(size_t)i].y, p[(size_t)i].x - p[(size_t)i2].x));
        const float s = r.w[(size_t)i];
        const vec3 nf = normalize(vec3(out2.x * c, out2.y * c, s)), nb = vec3(nf.x, nf.y, -nf.z);
        const vec3 f[4] = {at(p[(size_t)i], 16 - r.k), at(p[(size_t)i2], 16 - r.k), at(r.q[(size_t)i2], 16 - r.kf),
                           at(r.q[(size_t)i], 16 - r.kf)};
        const vec3 b[4] = {at(p[(size_t)i2], r.k), at(p[(size_t)i], r.k), at(r.q[(size_t)i], r.kf),
                           at(r.q[(size_t)i2], r.kf)};
        emit(f, 4, nf);
        emit(b, 4, nb);
      }
    }
    // the sides: where no region goes on from this one, through the whole depth; where one set back less goes
    // on, the steps between the faces
    for (int i = 0; i < n; i++) {
      const int i2 = (i + 1) % n;
      const vec2 a = p[(size_t)i], b = p[(size_t)i2];
      const vec3 want = normalize(vec3(b.y - a.y, a.x - b.x, 0));
      auto wall = [&](float z0, float z1) {
        const vec3 v[4] = {at(a, z0), at(b, z0), at(b, z1), at(a, z1)};
        emit(v, 4, want);
      };
      auto it = edges.find({r.key[(size_t)i2], r.key[(size_t)i]});
      if (it == edges.end()) wall(r.k, 16 - r.k);
      else if (rs[(size_t)it->second].k > r.k) {
        const float k2 = rs[(size_t)it->second].k;
        shade = std::max(r.shade, rs[(size_t)it->second].shade);  // (the step down into a dark joint is the joint's)
        wall(r.k, k2);
        wall(16 - k2, 16 - r.k);
        shade = r.shade;
      }
    }
  }
  // the solid: for each column 1 wide, the spans the regions cover at its middle, the same columns side by side
  // joined into one box
  const int W = (int)std::lround(box[1] - box[0]);
  std::vector<std::vector<vec2>> cols((size_t)std::max(W, 0));
  for (const R& r : rs) {
    float x0 = r.p[0].x, x1 = x0;
    for (vec2 c : r.p) x0 = std::min(x0, c.x), x1 = std::max(x1, c.x);
    for (int c = std::max(0, (int)std::ceil(x0 - box[0] - 0.5f)); c <= std::min(W - 1, (int)std::floor(x1 - box[0] - 0.5f)); c++) {
      const float xc = box[0] + c + 0.5f;
      float lo = 1e30f, hi = -1e30f;
      for (size_t i = 0; i < r.p.size(); i++) {
        const vec2 a = r.p[i], b = r.p[(i + 1) % r.p.size()];
        if (a.x != b.x && (a.x - xc) * (b.x - xc) <= 0) {
          const float y = a.y + (b.y - a.y) * (xc - a.x) / (b.x - a.x);
          lo = std::min(lo, y), hi = std::max(hi, y);
        }
      }
      if (hi > lo) cols[(size_t)c].push_back(vec2(lo, hi));
    }
  }
  for (auto& l : cols) {  // (joined where they meet)
    std::sort(l.begin(), l.end(), [](vec2 a, vec2 b) { return a.x < b.x; });
    std::vector<vec2> o;
    for (vec2 s : l)
      if (!o.empty() && s.x <= o.back().y + 1e-5f) o.back().y = std::max(o.back().y, s.y);
      else o.push_back(s);
    l.swap(o);
  }
  auto same = [](const std::vector<vec2>& a, const std::vector<vec2>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
      if (std::fabs(a[i].x - b[i].x) > 1e-5f || std::fabs(a[i].y - b[i].y) > 1e-5f) return false;
    return true;
  };
  for (int c = 0, c0 = 0; c <= W; c++) {
    if (c > c0 && (c == W || !same(cols[(size_t)c], cols[(size_t)c0]))) {
      for (vec2 s : cols[(size_t)c0]) {
        ModelBox bx;
        bx.a[0] = (float)c0, bx.a[1] = s.x - box[2], bx.a[2] = 0;
        bx.b[0] = (float)c, bx.b[1] = s.y - box[2], bx.b[2] = 16;
        solid.push_back(bx);
      }
      c0 = c;
    }
  }
}
