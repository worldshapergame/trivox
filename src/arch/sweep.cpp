#include "arch/sweep.h"
#include <algorithm>
#include <cmath>
#include <map>
#include "game/placepad.h"

namespace {
constexpr float kTurnStep = 6.28318531f / 256.0f;  // (turns go in 1/256 steps)

// the way as a function of its length: where it is, length t along it (before its start and past its end: straight on)
struct Way {
  std::vector<vec3> p;
  std::vector<float> s;  // the length up to each point
  explicit Way(const std::vector<vec3>& pts) {
    for (const vec3& q : pts)
      if (p.empty() || length(q - p.back()) > 1e-4f) p.push_back(q);
    s.assign(p.size(), 0.0f);
    for (size_t k = 1; k < p.size(); k++) s[k] = s[k - 1] + length(p[k] - p[k - 1]);
  }
  float total() const { return s.empty() ? 0.0f : s.back(); }
  vec3 at(float t) const {
    if (p.size() < 2) return p.empty() ? vec3(0, 0, 0) : p[0];
    if (t <= 0) return p[0] + normalize(p[1] - p[0]) * t;
    const size_t n = p.size();
    if (t >= s[n - 1]) return p[n - 1] + normalize(p[n - 1] - p[n - 2]) * (t - s[n - 1]);
    size_t k = (size_t)(std::upper_bound(s.begin(), s.end(), t) - s.begin());
    k = std::clamp<size_t>(k, 1, n - 1);
    const float f = (t - s[k - 1]) / std::max(s[k] - s[k - 1], 1e-6f);
    return p[k - 1] + (p[k] - p[k - 1]) * f;
  }
  // the way's direction over a stretch: the chord from t - h to t + h
  vec3 dir(float t, float h) const {
    vec3 d = at(t + h) - at(t - h);
    return length(d) > 1e-6f ? normalize(d) : vec3(1, 0, 0);
  }
};

// x along d, y as near up as d lets it, z right of it: a yaw about up after a pitch about z, each in 1/256 turns
void turnAlong(vec3 d, float R[3][3]) {
  float yaw = std::atan2(-d.z, d.x), pitch = std::asin(std::clamp(d.y, -1.0f, 1.0f));
  yaw = std::round(yaw / kTurnStep) * kTurnStep;
  pitch = std::round(pitch / kTurnStep) * kTurnStep;
  const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const float Y[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
  const float Z[3][3] = {{cp, -sp, 0}, {sp, cp, 0}, {0, 0, 1}};
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) R[i][j] = Y[i][0] * Z[0][j] + Y[i][1] * Z[1][j] + Y[i][2] * Z[2][j];
}
}  // namespace

std::vector<SweepCopy> sweepCopies(const std::vector<vec3>& pts, int size) {
  std::vector<SweepCopy> out;
  Way w(pts);
  if (w.p.empty()) return out;
  size = std::clamp(size, 1, MAX_XFORM_SIZE);
  const float L = size / 16.0f;  // a copy's length (and its cross-section's)
  // the chain covers the cells of its ends: half a voxel past each
  const float t0 = -0.5f, t1 = w.total() + 0.5f;
  // overlap: a sixteenth (the offsets' steps), and the turns' and offsets' rounding at a copy's far corners. A
  // straight level way along x or z through points on sixteenths has nothing to round (quarter turns, whole
  // offsets): its copies go end to end, so a run's details (a cornice's dentils) repeat evenly, one copy per stretch
  bool exact = w.p.size() >= 2;
  {
    const vec3 d = w.p.size() >= 2 ? normalize(w.p.back() - w.p.front()) : vec3(0, 0, 0);
    exact = exact && std::fabs(d.y) < 1e-6f && (std::fabs(d.x) < 1e-6f || std::fabs(d.z) < 1e-6f);
    for (size_t k = 0; exact && k < w.p.size(); k++) {
      if (k > 0 && dot(normalize(w.p[k] - w.p[k - 1]), d) < 1 - 1e-6f) exact = false;
      for (int a = 0; a < 3; a++)
        if (std::fabs(w.p[k][a] * 16 - std::round(w.p[k][a] * 16)) > 1e-3f) exact = false;
    }
  }
  const float ov = exact ? 0.0f : 1.0f / 16 + 0.03f * L;
  float t = t0 + L * 0.5f;
  for (int guard = 0; guard < 100000; guard++) {
    const bool last = t + L * 0.5f >= t1;
    if (last) t = std::max(t0 + L * 0.5f, t1 - L * 0.5f);
    const vec3 d = w.dir(t, L * 0.5f), c = w.at(t);
    float R[3][3];
    turnAlong(d, R);
    SweepCopy cp;
    const float s = L;
    // the model's middle lands at (8, 8s, 8) + off of its cell (1/16 voxel; see layerAffine): the cell that keeps off small
    cp.cell = ivec3((int)std::floor(c.x), (int)std::floor(c.y - (s - 1) * 0.5f), (int)std::floor(c.z));
    int off[3];
    off[0] = (int)std::lround((c.x - cp.cell.x) * 16 - 8);
    off[1] = (int)std::lround((c.y - cp.cell.y) * 16 - 8 * s);
    off[2] = (int)std::lround((c.z - cp.cell.z) * 16 - 8);
    cp.x = PlacePad::build(R, false, size, off, MAX_XFORM_SIZE, 127);
    out.push_back(cp);
    if (last) break;
    // on a bend the next copy comes sooner: its outer corners (up to 0.71 L from the middle line) swing out by the turn
    const vec3 dn = w.dir(t + L, L * 0.5f);
    const float bend = std::acos(std::clamp(dot(d, dn), -1.0f, 1.0f));
    t += std::max(L * 0.25f, L - ov - 0.71f * L * bend);
  }
  return out;
}

std::vector<BuildPiece> sweepPieces(Registry& reg, const Layer& l, const std::vector<SweepCopy>& copies) {
  Layer base = l;
  base.xf = 0;
  base.rot = 0;
  std::map<std::tuple<int, int, int>, BuildPiece> cells;
  std::vector<std::tuple<int, int, int>> order;
  for (const SweepCopy& cp : copies)
    for (const BuildPiece& pc : blockPieces(reg, &base, 1, cp.x, cp.cell)) {
      if (!pc.n) continue;
      const auto key = std::make_tuple(pc.cell.x, pc.cell.y, pc.cell.z);
      auto it = cells.find(key);
      if (it == cells.end()) {
        cells[key] = pc;
        order.push_back(key);
        continue;
      }
      BuildPiece& into = it->second;
      for (int i = 0; i < pc.n && into.n < MAX_LAYERS; i++) into.l[into.n++] = pc.l[i];
    }
  std::vector<BuildPiece> out;
  out.reserve(order.size());
  for (const auto& k : order) out.push_back(cells[k]);
  return out;
}
