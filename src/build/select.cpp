#include "build/select.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace build {

bool connectedCells(const std::function<bool(ivec3)>& same, ivec3 start, size_t cap, std::vector<ivec3>& out) {
  out.clear();
  if (!same(start)) return true;
  std::unordered_set<ivec3, IVec3Hash> seen;
  seen.insert(start);
  out.push_back(start);
  size_t next = 0;  // (breadth first: what is kept when it is cut short lies nearest the start)
  while (next < out.size()) {
    const ivec3 p = out[next++];
    for (int f = 0; f < 6; f++) {
      const ivec3 q = p + DIRS[f];
      if (!seen.insert(q).second || !same(q)) continue;
      if (out.size() >= cap) return false;
      out.push_back(q);
    }
  }
  return true;
}

void growBox(ivec3& lo, ivec3& hi, ivec3 c) {
  for (int a = 0; a < 3; a++) {
    lo[a] = std::min(lo[a], c[a]);
    hi[a] = std::max(hi[a], c[a]);
  }
}

int boxSideHit(ivec3 lo, ivec3 hi, D3 o, D3 d, double maxT, double* at) {
  double tn = -1e300, tf = 1e300;
  int side = -1;
  bool inside = true;
  for (int a = 0; a < 3; a++) {
    const double l = lo[a], h = hi[a] + 1.0;
    inside = inside && o[a] > l && o[a] < h;
    if (std::fabs(d[a]) < 1e-12) {
      if (o[a] < l || o[a] > h) return -1;
      continue;
    }
    double t0 = (l - o[a]) / d[a], t1 = (h - o[a]) / d[a];
    // (entering through the low side means going up this axis: that side faces down it)
    int s = d[a] > 0 ? 2 * a + 1 : 2 * a;
    if (t0 > t1) std::swap(t0, t1);
    if (t0 > tn) {
      tn = t0;
      side = s;
    }
    tf = std::min(tf, t1);
  }
  if (inside || side < 0 || tn > tf || tn < 0 || tn > maxT) return -1;
  if (at) *at = tn;
  return side;
}

bool alongLine(D3 p, D3 n, D3 o, D3 d, double& s) {
  const D3 w = p - o;
  const double a = dot(n, n), b = dot(n, d), c = dot(d, d), dn = dot(n, w), e = dot(d, w);
  const double den = a * c - b * b;
  if (den < 1e-6 * a * c) return false;
  const double t = (a * e - b * dn) / den;
  if (t <= 0) return false;
  s = (b * e - c * dn) / den;
  return std::isfinite(s);
}

std::vector<Move> floatMoves(const Move& from, const Move& to, int n, bool smear) {
  // the way from where it was to the ghost, in the world (about where it was: its bottom middle then)
  const Move way = from.inverse().then(to);
  if (smear) {
    const double far = std::max({std::fabs(way.shift.x), std::fabs(way.shift.y), std::fabs(way.shift.z)});
    n = std::clamp((int)std::ceil(far - 1e-6), 1, kSmearMax);
  }
  if (n >= -1 && n <= 1) return {to};
  std::vector<Move> out;
  for (const Move& m : copies(way, n)) out.push_back(from.then(m));
  return out;
}

Move anchorMove(ivec3 at, const double R[3][3], double size) {
  Move m;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) m.R[i][j] = R[i][j];
  m.size = size;
  // turned about the anchor cell's middle c (a quarter turn about any axis keeps every cell on the grid), then sized
  // about its low corner (a whole-number size keeps every block on the grid, and its bottom stays where it is):
  // p goes to at + size c + size R (p - c)
  m.pivot = D3(0.5, 0.5, 0.5);
  m.shift = D3(at) + D3(0.5, 0.5, 0.5) * (size - 1);
  return m;
}

}  // namespace build
