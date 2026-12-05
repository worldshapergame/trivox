#include "build/place.h"
#include <algorithm>

std::vector<BuildPiece> blockPieces(Registry& reg, const Layer* ls, int n, const Xform& x, ivec3 target) {
  std::vector<BuildPiece> out;
  if (n <= 0) return out;
  Layer probe = ls[0];
  probe.xf = x.identity() ? 0 : reg.internXform(x);
  probe = reg.canonical(probe);
  if (!probe.xf) {  // no transform, or a quarter turn: just another orientation
    BuildPiece pc;
    pc.cell = target;
    pc.n = n;
    for (int i = 0; i < n; i++) {
      pc.l[i] = ls[i];
      pc.l[i].xf = 0;
      if (!x.identity()) pc.l[i].rot = probe.rot;
    }
    out.push_back(pc);
    return out;
  }
  ivec3 lo, hi;
  reg.blockCells(probe, lo, hi);
  uint32_t st = reg.internLayers(ls, n);
  if (n == 1 && reg.state(st).physics != Physics::None && lo != hi) return fallingCells(reg, ls[0], x, probe, target, lo, hi);
  for (int i = 0; i < 3; i++) {
    lo[i] = std::min(lo[i], 0);
    hi[i] = std::max(hi[i], 0);
  }
  for (int pz = lo.z; pz <= hi.z; pz++)
    for (int py = lo.y; py <= hi.y; py++)
      for (int px = lo.x; px <= hi.x; px++) {
        ivec3 P(px, py, pz);
        Xform xp = x;
        xp.piece[0] = (int8_t)px;
        xp.piece[1] = (int8_t)py;
        xp.piece[2] = (int8_t)pz;
        BuildPiece pc;
        pc.cell = target + P;
        for (int i = 0; i < n; i++) {
          Layer l = ls[i];
          l.xf = reg.internXform(xp);
          if (reg.shapeOf(l).empty) continue;
          pc.l[pc.n++] = l;
        }
        if (pc.n || P == ivec3(0, 0, 0)) {
          if (P == ivec3(0, 0, 0)) out.insert(out.begin(), pc);
          else out.push_back(pc);
        }
      }
  return out;
}

std::vector<BuildPiece> fallingCells(Registry& reg, const Layer& base, const Xform& x, const Layer& probe, ivec3 target,
                                     ivec3 lo, ivec3 hi) {
  std::vector<BuildPiece> out;
  Layer whole = base;
  whole.model = (uint16_t)reg.modelFull;
  whole.rot = 0;
  whole.xf = 0;
  BuildPiece first;
  first.cell = target;
  std::vector<BuildPiece> rest;
  for (int pz = lo.z; pz <= hi.z; pz++)
    for (int py = lo.y; py <= hi.y; py++)
      for (int px = lo.x; px <= hi.x; px++) {
        Xform xp = x;
        xp.piece[0] = (int8_t)px;
        xp.piece[1] = (int8_t)py;
        xp.piece[2] = (int8_t)pz;
        Layer l = base;
        l.xf = reg.internXform(xp);
        const LayerShape& S = reg.shapeOf(l);
        if (S.empty || !S.transformed || !S.solidAt(8, 8, 8)) continue;
        BuildPiece pc;
        pc.cell = target + ivec3(px, py, pz);
        pc.n = 1;
        pc.l[0] = whole;
        if (px == 0 && py == 0 && pz == 0) first = pc;
        else rest.push_back(pc);
      }
  if (!first.n && rest.empty()) {
    first.n = 1;
    first.l[0] = base;
    first.l[0].rot = (uint8_t)reg.shapeOf(probe).texRot;
    first.l[0].xf = 0;
  }
  out.push_back(first);
  out.insert(out.end(), rest.begin(), rest.end());
  return out;
}
