// Curved models: smooth corners for polygons, and meshes read from OBJ files (see registry.h).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_map>
#include "world/registry.h"

namespace {
// a corner's place, to 1/256 of a model unit: corners of neighbouring polygons that meet there share it
int64_t placeKey(vec3 p) {
  auto q = [](float v) { return (int64_t)std::llround((double)v * 256.0) & 0x1fffff; };
  return q(p.x) | (q(p.y) << 21) | (q(p.z) << 42);
}
}  // namespace

void smoothPolys(std::vector<ModelPoly>& polys, float creaseDeg) {
  const float cosCrease = std::cos(std::clamp(creaseDeg, 0.0f, 180.0f) * 3.14159265f / 180.0f);
  // every corner by its place: (polygon, corner)
  std::unordered_map<int64_t, std::vector<std::pair<int, int>>> at;
  at.reserve(polys.size() * 3);
  for (int i = 0; i < (int)polys.size(); i++)
    for (int k = 0; k < polys[(size_t)i].n; k++) at[placeKey(polys[(size_t)i].v[k])].push_back({i, k});
  // the angle of polygon i at corner k (how much of the surface around that point it is)
  auto angleAt = [&](int i, int k) {
    const ModelPoly& p = polys[(size_t)i];
    vec3 a = p.v[(k + p.n - 1) % p.n] - p.v[k], b = p.v[(k + 1) % p.n] - p.v[k];
    float la = length(a), lb = length(b);
    if (la < 1e-6f || lb < 1e-6f) return 0.0f;
    return std::acos(std::clamp(dot(a, b) / (la * lb), -1.0f, 1.0f));
  };
  std::vector<std::array<vec3, 4>> out(polys.size());
  for (int i = 0; i < (int)polys.size(); i++) {
    const ModelPoly& p = polys[(size_t)i];
    for (int k = 0; k < p.n; k++) {
      vec3 sum(0, 0, 0);
      for (const auto& [j, c] : at[placeKey(p.v[k])]) {
        const ModelPoly& o = polys[(size_t)j];
        if (dot(o.normal, p.normal) < cosCrease - 1e-4f) continue;
        sum += o.normal * std::max(angleAt(j, c), 1e-3f);
      }
      out[(size_t)i][(size_t)k] = length(sum) > 1e-6f ? normalize(sum) : p.normal;
    }
  }
  for (int i = 0; i < (int)polys.size(); i++) {
    ModelPoly& p = polys[(size_t)i];
    bool flat = true;
    for (int k = 0; k < p.n; k++) flat = flat && dot(out[(size_t)i][(size_t)k], p.normal) > 0.9999f;
    p.smooth = !flat;
    for (int k = 0; k < p.n; k++) p.vn[k] = p.smooth ? out[(size_t)i][(size_t)k] : p.normal;
  }
}

namespace {
struct Corner { vec3 p, n; bool hasN = false; };

// a face of the file as convex polygons: a flat convex quad stays one, anything else is cut into triangles (ear
// clipping in the face's own plane, so bent and hollow faces come out right)
void addFace(const std::vector<Corner>& f, std::vector<ModelPoly>& out, bool& normals) {
  const int n = (int)f.size();
  if (n < 3) return;
  // the face's normal (Newell's: right for any face, bent or not)
  vec3 nrm(0, 0, 0);
  for (int i = 0; i < n; i++) {
    vec3 a = f[(size_t)i].p, b = f[(size_t)((i + 1) % n)].p;
    nrm += vec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
  }
  if (length(nrm) < 1e-12f) return;  // (no area)
  nrm = normalize(nrm);
  auto emit = [&](std::initializer_list<int> idx) {
    ModelPoly p;
    p.n = (int)idx.size();
    int k = 0;
    for (int i : idx) {
      p.v[k] = f[(size_t)i].p;
      p.vn[k] = f[(size_t)i].hasN ? normalize(f[(size_t)i].n) : vec3(0, 0, 0);
      k++;
    }
    vec3 c = cross(p.v[1] - p.v[0], p.v[2] - p.v[0]);
    if (p.n == 4 && length(c) < 1e-9f) c = cross(p.v[2] - p.v[0], p.v[3] - p.v[0]);
    if (length(c) < 1e-9f) return;  // (a sliver)
    p.normal = normalize(c);
    bool any = false;
    for (int i = 0; i < p.n; i++) {
      if (length(p.vn[i]) < 0.5f) p.vn[i] = p.normal;
      else any = true;
    }
    if (any) {
      normals = true;
      bool flat = true;
      for (int i = 0; i < p.n; i++) flat = flat && dot(p.vn[i], p.normal) > 0.9999f;
      p.smooth = !flat;
    }
    out.push_back(p);
  };
  if (n == 3) { emit({0, 1, 2}); return; }
  if (n == 4) {
    // flat (the fourth corner on the first three's plane) and convex (every turn the same way): one quad
    vec3 a = f[0].p, b = f[1].p, c = f[2].p, d = f[3].p;
    float size = std::max({length(b - a), length(c - b), length(d - c), length(a - d)});
    bool flat = std::fabs(dot(d - a, nrm)) < 1e-3f * std::max(size, 1e-3f) && std::fabs(dot(b - a, nrm)) < 1e-3f * std::max(size, 1e-3f) &&
                std::fabs(dot(c - a, nrm)) < 1e-3f * std::max(size, 1e-3f);
    bool convex = dot(cross(b - a, c - b), nrm) > 0 && dot(cross(c - b, d - c), nrm) > 0 && dot(cross(d - c, a - d), nrm) > 0 &&
                  dot(cross(a - d, b - a), nrm) > 0;
    if (flat && convex) { emit({0, 1, 2, 3}); return; }
  }
  // ear clipping in the plane across nrm
  vec3 u = std::fabs(nrm.x) < 0.9f ? normalize(cross(vec3(1, 0, 0), nrm)) : normalize(cross(vec3(0, 1, 0), nrm));
  vec3 v = cross(nrm, u);
  std::vector<vec2> q((size_t)n);
  for (int i = 0; i < n; i++) q[(size_t)i] = vec2(dot(f[(size_t)i].p, u), dot(f[(size_t)i].p, v));
  std::vector<int> idx((size_t)n);
  for (int i = 0; i < n; i++) idx[(size_t)i] = i;
  auto crs = [](vec2 o, vec2 a, vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
  int guard = 0;
  while (idx.size() > 3 && guard++ < n * n) {
    bool cut = false;
    const int m = (int)idx.size();
    for (int i = 0; i < m && !cut; i++) {
      int ia = idx[(size_t)((i + m - 1) % m)], ib = idx[(size_t)i], ic = idx[(size_t)((i + 1) % m)];
      vec2 A = q[(size_t)ia], B = q[(size_t)ib], C = q[(size_t)ic];
      if (crs(A, B, C) <= 1e-12f) continue;  // (a reflex corner, or none)
      bool empty = true;
      for (int j = 0; j < m && empty; j++) {
        int ij = idx[(size_t)j];
        if (ij == ia || ij == ib || ij == ic) continue;
        vec2 P = q[(size_t)ij];
        empty = !(crs(A, B, P) >= 0 && crs(B, C, P) >= 0 && crs(C, A, P) >= 0);
      }
      if (!empty) continue;
      emit({ia, ib, ic});
      idx.erase(idx.begin() + i);
      cut = true;
    }
    if (!cut) break;  // (a face that crosses itself: what is left is fanned)
  }
  for (size_t i = 1; i + 1 < idx.size(); i++) emit({idx[0], idx[i], idx[i + 1]});
}
}  // namespace

bool parseObjMesh(const std::string& text, std::vector<ModelPoly>& out, bool& normals, std::string& err) {
  std::vector<vec3> vs, ns;
  normals = false;
  size_t pos = 0;
  int line = 0;
  while (pos < text.size()) {
    size_t e = text.find('\n', pos);
    if (e == std::string::npos) e = text.size();
    std::string l = text.substr(pos, e - pos);
    pos = e + 1;
    line++;
    if (!l.empty() && l.back() == '\r') l.pop_back();
    size_t a = l.find_first_not_of(" \t");
    if (a == std::string::npos || l[a] == '#') continue;
    l = l.substr(a);
    auto nums = [&](size_t from, float* o, int want) {
      const char* c = l.c_str() + from;
      for (int i = 0; i < want; i++) {
        char* end = nullptr;
        o[i] = std::strtof(c, &end);
        if (end == c) return false;
        c = end;
      }
      return true;
    };
    if (l.rfind("v ", 0) == 0 || l.rfind("v\t", 0) == 0) {
      float o[3];
      if (!nums(2, o, 3)) { err = "line " + std::to_string(line) + ": a corner needs x y z"; return false; }
      vs.push_back(vec3(o[0], o[1], o[2]));
    } else if (l.rfind("vn ", 0) == 0 || l.rfind("vn\t", 0) == 0) {
      float o[3];
      if (!nums(3, o, 3)) { err = "line " + std::to_string(line) + ": a normal needs x y z"; return false; }
      ns.push_back(vec3(o[0], o[1], o[2]));
    } else if (l.rfind("f ", 0) == 0 || l.rfind("f\t", 0) == 0) {
      std::vector<Corner> f;
      size_t c = 2;
      while (c < l.size()) {
        while (c < l.size() && (l[c] == ' ' || l[c] == '\t')) c++;
        if (c >= l.size()) break;
        size_t w = c;
        while (w < l.size() && l[w] != ' ' && l[w] != '\t') w++;
        std::string tok = l.substr(c, w - c);
        c = w;
        // v, v/vt, v//vn, v/vt/vn (indices from 1; negative: back from the last one so far)
        int idx[3] = {0, 0, 0};
        size_t s0 = 0;
        for (int k = 0; k < 3; k++) {
          size_t sl = tok.find('/', s0);
          std::string part = tok.substr(s0, sl == std::string::npos ? std::string::npos : sl - s0);
          if (!part.empty()) idx[k] = std::atoi(part.c_str());
          if (sl == std::string::npos) break;
          s0 = sl + 1;
        }
        int vi = idx[0] < 0 ? (int)vs.size() + idx[0] : idx[0] - 1;
        int ni = idx[2] < 0 ? (int)ns.size() + idx[2] : idx[2] - 1;
        if (vi < 0 || vi >= (int)vs.size()) { err = "line " + std::to_string(line) + ": a face names a corner that is not there"; return false; }
        Corner cn;
        cn.p = vs[(size_t)vi];
        if (idx[2] != 0) {
          if (ni < 0 || ni >= (int)ns.size()) { err = "line " + std::to_string(line) + ": a face names a normal that is not there"; return false; }
          cn.n = ns[(size_t)ni];
          cn.hasN = length(cn.n) > 1e-6f;
        }
        f.push_back(cn);
      }
      addFace(f, out, normals);
      if (out.size() > (size_t)MAX_MODEL_POLYS) {
        err = "more than " + std::to_string(MAX_MODEL_POLYS) + " polygons";
        return false;
      }
    }
    // (everything else: texture corners, groups, materials, smoothing groups: not used)
  }
  if (out.empty()) { err = "no faces"; return false; }
  return true;
}
