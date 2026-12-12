#pragma once
// A tree of boxes over many polygons (or triangles), so that a ray meets only the few that lie near it: a model may
// then have any number of polygons, and a ray, a tap or a light sample against it costs about the log of their
// number instead of their number.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>
#include "core/math.h"

struct PolyBvh {
  // count 0: an inner node, whose children are the next node (i + 1) and node `first`; else a leaf holding `count`
  // items from slot `first` of `order`
  struct Node {
    vec3 lo, hi;
    uint32_t first = 0, count = 0;
  };
  std::vector<Node> nodes;
  std::vector<uint32_t> order;  // the items, leaf after leaf
  // no deeper than this (the GPU walks the tree with a stack of this size)
  static constexpr int kMaxDepth = 24;
  // a tree only pays for itself above this many items (fewer: test them all)
  static constexpr size_t kMinItems = 16;

  bool empty() const { return nodes.empty(); }
  void clear() {
    nodes.clear();
    order.clear();
  }
  // over items given by their boxes, up to `leaf` of them in a leaf
  void build(const std::vector<vec3>& lo, const std::vector<vec3>& hi, int leaf = 4);

  // Calls visit(item) for every item of each leaf whose box the ray o + d t meets for some 0 <= t <= limit(); limit is
  // asked again at every node, so a search for the nearest hit narrows the walk as it finds closer ones.
  template <class Limit, class Visit>
  void walk(vec3 o, vec3 d, Limit limit, Visit visit) const {
    if (nodes.empty()) return;
    vec3 inv;
    for (int a = 0; a < 3; a++) inv[a] = std::fabs(d[a]) < 1e-12f ? (d[a] < 0 ? -1e30f : 1e30f) : 1.0f / d[a];
    uint32_t stack[kMaxDepth + 2];
    int sp = 0;
    uint32_t i = 0;
    for (;;) {
      const Node& n = nodes[i];
      float t0 = 0, t1 = limit();
      for (int a = 0; a < 3 && t0 <= t1; a++) {
        float ta = (n.lo[a] - o[a]) * inv[a], tb = (n.hi[a] - o[a]) * inv[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
      }
      if (t0 <= t1) {
        if (n.count) {
          for (uint32_t k = 0; k < n.count; k++) visit(order[n.first + k]);
        } else {
          stack[sp++] = n.first;
          i++;
          continue;
        }
      }
      if (!sp) return;
      i = stack[--sp];
    }
  }
};
