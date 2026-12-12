#include "world/polybvh.h"

namespace {
struct Builder {
  const std::vector<vec3>& lo;
  const std::vector<vec3>& hi;
  std::vector<PolyBvh::Node>& nodes;
  std::vector<uint32_t>& order;
  int leaf;
  vec3 mid(uint32_t i) const { return (lo[i] + hi[i]) * 0.5f; }
  void make(uint32_t b, uint32_t e, int depth) {
    const uint32_t me = (uint32_t)nodes.size();
    nodes.push_back({});
    vec3 l = lo[order[b]], h = hi[order[b]], cl = mid(order[b]), ch = cl;
    for (uint32_t k = b + 1; k < e; k++) {
      const uint32_t i = order[k];
      const vec3 c = mid(i);
      for (int a = 0; a < 3; a++) {
        l[a] = std::min(l[a], lo[i][a]);
        h[a] = std::max(h[a], hi[i][a]);
        cl[a] = std::min(cl[a], c[a]);
        ch[a] = std::max(ch[a], c[a]);
      }
    }
    // (a little bigger: a ray along a face still meets it)
    const vec3 pad(1e-3f, 1e-3f, 1e-3f);
    nodes[me].lo = l - pad;
    nodes[me].hi = h + pad;
    int ax = 0;
    vec3 ext = ch - cl;
    if (ext.y > ext[ax]) ax = 1;
    if (ext.z > ext[ax]) ax = 2;
    if (e - b <= (uint32_t)leaf || depth >= PolyBvh::kMaxDepth || ext[ax] <= 0) {
      nodes[me].first = b;
      nodes[me].count = e - b;
      return;
    }
    const uint32_t m = b + (e - b) / 2;
    std::nth_element(order.begin() + b, order.begin() + m, order.begin() + e,
                     [&](uint32_t x, uint32_t y) { return mid(x)[ax] < mid(y)[ax]; });
    make(b, m, depth + 1);
    const uint32_t right = (uint32_t)nodes.size();
    make(m, e, depth + 1);
    nodes[me].first = right;
    nodes[me].count = 0;
  }
};
}  // namespace

void PolyBvh::build(const std::vector<vec3>& lo, const std::vector<vec3>& hi, int leaf) {
  clear();
  if (lo.empty()) return;
  order.resize(lo.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = (uint32_t)i;
  nodes.reserve(lo.size() / (size_t)std::max(1, leaf / 2) + 1);
  Builder B{lo, hi, nodes, order, std::max(1, leaf)};
  B.make(0, (uint32_t)lo.size(), 0);
}
