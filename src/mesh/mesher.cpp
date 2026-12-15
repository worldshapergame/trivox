#include "mesh/mesher.h"
#include "world/registry.h"
#include <algorithm>
#include <cstring>
#include <cmath>

int32_t MeshData::lookupFace(int cell, int face) const {
  uint64_t key = (uint64_t)(cell * 8 + face) << 32;
  auto it = std::lower_bound(lookup.begin(), lookup.end(), key);
  if (it != lookup.end() && (*it >> 32) == (key >> 32)) return (int32_t)(*it & 0xffffffffu);
  return -1;
}

namespace {
const int kU[6] = {2, 2, 0, 0, 0, 0};
constexpr int kTransMerge = 4;
const int kV[6] = {1, 1, 2, 2, 1, 1};

// twoSided: a liquid's face, drawn from both sides (the water's surface from under water); other translucent faces
// show only their front, since their light is that of the side they face
inline QuadInst packQuad(int px, int py, int pz, int w, int h, int face, int rot, bool greedy, bool liquidTop, bool twoSided,
                         uint32_t mat, int alpha, uint32_t light) {
  QuadInst q;
  q.a = (uint32_t)px | ((uint32_t)py << 10) | ((uint32_t)pz << 20);
  q.b = (uint32_t)w | ((uint32_t)h << 10) | ((uint32_t)face << 20) | ((uint32_t)rot << 23) | ((uint32_t)greedy << 28) |
        ((uint32_t)liquidTop << 29) | ((uint32_t)twoSided << 30);
  q.c = (mat & 0xffffffu) | ((uint32_t)alpha << 24);
  q.d = light;
  return q;
}

}  // namespace

int materialAlpha(const Registry& reg, uint32_t matId) {
  const Material& m = reg.material(matId);
  int a = (int)reg.tex(m.mix == MIX_LUMA ? m.texB : m.texA).alpha;  // luma shows B's pattern
  bool mixing = m.mix != MIX_NONE && m.mix != MIX_LUMA && m.mix != MIX_TINT;
  if (mixing) a = std::max(a, (int)reg.tex(m.texB).alpha);
  return a;
}

// Does the neighbour across face f hold the next piece of the same bigger block as layer L? Then L's cut side there
// is inside the block and not drawn; once that piece is gone (broken off, or never placed) it is, and the block
// stays closed.
static bool continuesInto(const Registry& reg, uint32_t nb, const Layer& L, int f) {
  if (!nb || !L.xf) return false;
  const BlockState& ns = reg.state(nb);
  const Xform& x = reg.xform(L.xf);
  for (int i = 0; i < ns.n; i++) {
    const Layer& M = ns.l[i];
    if (!M.xf || M.model != L.model || M.rot != L.rot || !M.sameMaterial(L)) continue;
    const Xform& mx = reg.xform(M.xf);
    if (mx.sameBlock(x) && mx.piece[0] == x.piece[0] + DIRS[f].x && mx.piece[1] == x.piece[1] + DIRS[f].y &&
        mx.piece[2] == x.piece[2] + DIRS[f].z)
      return true;
  }
  return false;
}

// is face `f` of a cell (seen from inside the cell) hidden by neighbour state nb? By opaque geometry that covers the
// whole side; a see-through face also by its own texture covering it (no faces inside glass or water); and a liquid's
// by any see-through solid covering it: where water meets ice or glass only their face is drawn, as two faces in one
// plane both drawn without depth stack up into a dark wall (between two liquids, the one with the lower texture's).
bool hiddenBy(const Registry& reg, uint32_t nb, int f, int texA, int alpha, bool liquid) {
  if (nb == 0) return false;
  const BlockState& b = reg.state(nb);
  int opp = f ^ 1;
  if (b.cover & (1 << opp)) return true;
  if (alpha != 0 && (b.coverAny & (1 << opp))) {
    for (int i = 0; i < b.n; i++) {
      if (b.l[i].texA == texA) return true;
      if (!liquid || alpha != 2 || b.alpha[i] != AlphaMode::Translucent || !b.shp[i] || !((b.shp[i]->cover >> opp) & 1)) continue;
      if (reg.propTex(b, i).physics != Physics::Liquid || b.l[i].texA < texA) return true;
    }
  }
  return false;
}

// Is what a layer of shape S has on side f of its cell met face to face by the same shape in the next cell (nb)? Its
// sides match (LayerShape::seal), so nothing there is seen: a column of round pieces shows no caps inside it. The
// next one hides it when it is opaque, or the same block.
static bool sealedBy(const Registry& reg, uint32_t nb, uint32_t self, int f, const LayerShape& S) {
  if (nb == 0 || !((S.seal >> f) & 1)) return false;
  const BlockState& b = reg.state(nb);
  for (int i = 0; i < b.n; i++)
    if (b.shp[i] == &S && (nb == self || b.alpha[i] == AlphaMode::Opaque)) return true;
  return false;
}

uint16_t chunkConnectivity(const Registry& reg, const uint32_t* cells) {
  static thread_local std::vector<uint8_t> closed;  // 1 = full opaque cube or already flooded
  closed.assign((size_t)CS3, 0);
  int nSolid = 0;
  for (int y = 0; y < CS; y++)
    for (int z = 0; z < CS; z++)
      for (int x = 0; x < CS; x++) {
        uint32_t s = cells[pidx(x, y, z)];
        if (s && (reg.state(s).flags & SF_FULL_OPAQUE)) {
          closed[(size_t)cidx(x, y, z)] = 1;
          nSolid++;
        }
      }
  if (nSolid == 0) return CONN_ALL;
  if (nSolid == CS3) return 0;
  uint16_t conn = 0;
  static thread_local std::vector<uint16_t> stack;
  for (int start = 0; start < CS3; start++) {
    if (closed[(size_t)start]) continue;
    // flood one open region and note which chunk faces it touches
    int faces = 0;
    stack.clear();
    stack.push_back((uint16_t)start);
    closed[(size_t)start] = 1;
    while (!stack.empty()) {
      int i = stack.back();
      stack.pop_back();
      int x = i & (CS - 1), z = (i >> CS_BITS) & (CS - 1), y = i >> (2 * CS_BITS);
      if (x == CS - 1) faces |= 1; else if (!closed[(size_t)(i + 1)]) { closed[(size_t)(i + 1)] = 1; stack.push_back((uint16_t)(i + 1)); }
      if (x == 0) faces |= 2; else if (!closed[(size_t)(i - 1)]) { closed[(size_t)(i - 1)] = 1; stack.push_back((uint16_t)(i - 1)); }
      if (y == CS - 1) faces |= 4; else if (!closed[(size_t)(i + CS2)]) { closed[(size_t)(i + CS2)] = 1; stack.push_back((uint16_t)(i + CS2)); }
      if (y == 0) faces |= 8; else if (!closed[(size_t)(i - CS2)]) { closed[(size_t)(i - CS2)] = 1; stack.push_back((uint16_t)(i - CS2)); }
      if (z == CS - 1) faces |= 16; else if (!closed[(size_t)(i + CS)]) { closed[(size_t)(i + CS)] = 1; stack.push_back((uint16_t)(i + CS)); }
      if (z == 0) faces |= 32; else if (!closed[(size_t)(i - CS)]) { closed[(size_t)(i - CS)] = 1; stack.push_back((uint16_t)(i - CS)); }
    }
    for (int a = 0; a < 6; a++)
      for (int b = a + 1; b < 6; b++)
        if ((faces >> a & 1) && (faces >> b & 1)) conn |= (uint16_t)(1u << connBit(a, b));
    if (conn == CONN_ALL) break;
  }
  return conn;
}


// ---------------- connected textures
// How a face joins the faces beside it, 12 bits (gConn in the world shader): bits 9-10 the kind (CONNECT_*), and by
// kind, bits 0-8:
//   TRUNK  the quad's place in a square of logs, along the face's u (0-2) and v (3-5) axes, and the square's size - 1
//          (6-8). Until the quads are known a square goes by a key (trunkKey) the same for all of its cells.
//   FRAME  which cells beside it in the face's plane are the same block: bit 0 -u, 1 +u, 2 -v, 3 +v, then the
//          corners 4 (-u -v), 5 (+u -v), 6 (-u +v), 7 (+u +v)
//   SHORE  on a liquid's surface the same for land (solid, not a liquid) beside it; on land's top (wet sand), for
//          water beside it
// bit 11: a top cover's side is covered all the way down (the same block one lower in front of it: a grassy slope).
namespace {
struct Around {
  const uint32_t* cells;
  const CellFetch& beyond;
  uint32_t at(int x, int y, int z) const {
    if (x >= -1 && x <= CS && y >= -1 && y <= CS && z >= -1 && z <= CS) return cells[pidx(x, y, z)];
    return beyond ? beyond(x, y, z) : 0;
  }
};
// are a and b the same block (alike but for being static, say)?
bool joins(const Registry& reg, uint32_t a, uint32_t b) {
  if (a == b) return true;
  if (!a || !b) return false;
  const BlockState& A = reg.state(a);
  const BlockState& B = reg.state(b);
  return A.n == 1 && B.n == 1 && A.mat[0] == B.mat[0] && A.shp[0] == B.shp[0];
}
bool isLand(const Registry& reg, uint32_t s) {
  if (!s) return false;
  uint16_t f = reg.state(s).flags;
  return !(f & SF_LIQUID) && (f & SF_COLLIDE);
}
bool isWater(const Registry& reg, uint32_t s) {  // (a see-through liquid: water, oil; not lava)
  if (!s) return false;
  uint16_t f = reg.state(s).flags;
  return (f & SF_LIQUID) && (f & SF_TRANSLUCENT);
}
// a cell of face f's plane through cell c, du and dv along the face's u and v (chunk cells)
uint32_t inPlane(const Around& ar, int f, const int c[3], int du, int dv) {
  int p[3] = {c[0], c[1], c[2]};
  p[kU[f]] += du; p[kV[f]] += dv;
  return ar.at(p[0], p[1], p[2]);
}
constexpr uint32_t TRUNK_KEY = 1u << 31;
// The square of logs the face f of cell c (a log end) is part of: the runs of the same block along u and v through
// it as long (2 .. TRUNK_MAX), all of the square that block and none of it beside the square's sides. Returns a key
// (TRUNK_KEY, the square's corner u0, v0 in chunk cells + 8, its size - 1), or 0 when there is no such square.
uint32_t trunkKey(const Registry& reg, const Around& ar, uint32_t st, int f, const int c[3]) {
  auto same = [&](int du, int dv) { return joins(reg, st, inPlane(ar, f, c, du, dv)); };
  int a0 = 0, a1 = 0, b0 = 0, b1 = 0;
  while (a0 > -TRUNK_MAX && same(a0 - 1, 0)) a0--;
  while (a1 < TRUNK_MAX && same(a1 + 1, 0)) a1++;
  int n = a1 - a0 + 1;
  if (n < 2 || n > TRUNK_MAX) return 0;
  while (b0 > -n && same(0, b0 - 1)) b0--;
  while (b1 < n && same(0, b1 + 1)) b1++;
  if (b1 - b0 + 1 != n) return 0;
  for (int dv = b0; dv <= b1; dv++)
    for (int du = a0; du <= a1; du++)
      if ((du || dv) && !same(du, dv)) return 0;
  for (int k = 0; k < n; k++)
    if (same(a0 + k, b0 - 1) || same(a0 + k, b1 + 1) || same(a0 - 1, b0 + k) || same(a1 + 1, b0 + k)) return 0;
  return TRUNK_KEY | (uint32_t)(c[kU[f]] + a0 + 8) | ((uint32_t)(c[kV[f]] + b0 + 8) << 6) | ((uint32_t)(n - 1) << 12);
}
// a face's connection (but a trunk's, which is per square: trunkKey), see above
uint32_t faceConn(const Registry& reg, const Around& ar, uint32_t st, const BlockState& bs, int f, const int c[3]) {
  uint32_t code = 0;
  if (bs.connect == CONNECT_FRAME || (bs.connect == CONNECT_SHORE && f == 2)) {
    const bool liquid = (bs.flags & SF_LIQUID) != 0;
    static const int du[8] = {-1, 1, 0, 0, -1, 1, -1, 1}, dv[8] = {0, 0, -1, 1, -1, -1, 1, 1};
    uint32_t bits = 0;
    for (int k = 0; k < 8; k++) {
      uint32_t nb = inPlane(ar, f, c, du[k], dv[k]);
      if (bs.connect == CONNECT_FRAME ? joins(reg, st, nb) : liquid ? isLand(reg, nb) : isWater(reg, nb)) bits |= 1u << k;
    }
    if (bits) code = bits | ((uint32_t)bs.connect << 9);
  }
  if (bs.slope && (f >> 1) != 1 && joins(reg, st, ar.at(c[0] + DIRS[f].x, c[1] - 1, c[2] + DIRS[f].z))) code |= 1u << 11;
  return code;
}
}  // namespace

void meshChunk(const Registry& reg, const uint32_t* cells, MeshData& out, const CellFetch& beyond) {
  out.opaque.clear(); out.cutout.clear(); out.translucent.clear(); out.tris.clear(); out.faces.clear(); out.lookup.clear();
  uint32_t lightCount = 0;

  // classify cells: full single-layer cubes go through the greedy mesher
  static thread_local std::vector<uint8_t> isFull;
  isFull.assign((size_t)PAD * PAD * PAD, 0);
  bool anyModel = false;
  for (int y = 0; y < CS; y++)
    for (int z = 0; z < CS; z++)
      for (int x = 0; x < CS; x++) {
        uint32_t s = cells[pidx(x, y, z)];
        if (!s) continue;
        const BlockState& st = reg.state(s);
        if (st.n == 1 && st.shp[0] && st.shp[0]->cube) isFull[(size_t)pidx(x, y, z)] = 1;
        else anyModel = true;
      }

  // ---------------- greedy full cubes
  static thread_local std::vector<uint32_t> mask, cmask;
  mask.assign((size_t)CS * CS, 0);
  cmask.assign((size_t)CS * CS, 0);
  static_assert(6 * CS * CS * CS < (1 << CONN_SHIFT), "greedy light indices must leave room for connections");
  const Around ar{cells, beyond};
  for (int f = 0; f < 6; f++) {
    int n = f >> 1;
    bool pos = (f & 1) == 0;
    int U = kU[f], V = kV[f];
    ivec3 d = DIRS[f];
    for (int s = 0; s < CS; s++) {
      bool any = false;
      for (int v = 0; v < CS; v++)
        for (int u = 0; u < CS; u++) {
          int c[3];
          c[n] = s; c[U] = u; c[V] = v;
          int pi = pidx(c[0], c[1], c[2]);
          uint32_t val = 0;
          if (isFull[(size_t)pi]) {
            uint32_t st = cells[pi];
            const BlockState& bs = reg.state(st);
            uint32_t nb = cells[pidx(c[0] + d.x, c[1] + d.y, c[2] + d.z)];
            int alpha = materialAlpha(reg, bs.mat[0]);
            bool hidden = (nb == st && alpha != 0) || hiddenBy(reg, nb, f, bs.l[0].texA, alpha, (bs.flags & SF_LIQUID) != 0);
            if (!hidden) { val = st; any = true; }
          }
          mask[(size_t)v * CS + u] = val;
          cmask[(size_t)v * CS + u] = 0;
        }
      if (!any) continue;
      // connected textures: what each face joins (faces only merge with those that join alike)
      for (int v = 0; v < CS; v++)
        for (int u = 0; u < CS; u++) {
          uint32_t val = mask[(size_t)v * CS + u];
          if (!val) continue;
          const BlockState& bs = reg.state(val);
          if (!(bs.flags & SF_CONNECT) || cmask[(size_t)v * CS + u]) continue;
          int c[3];
          c[n] = s; c[U] = u; c[V] = v;
          if (bs.connect == CONNECT_TRUNK) {
            if (bs.connAxis != n) continue;  // a side of the log
            uint32_t key = trunkKey(reg, ar, val, f, c);
            if (!key) continue;
            // the same for the whole square (as far as it lies in this chunk)
            int u0 = (int)(key & 63u) - 8, v0 = (int)((key >> 6) & 63u) - 8, sz = (int)((key >> 12) & 7u) + 1;
            for (int vv = std::max(0, v0); vv < std::min(CS, v0 + sz); vv++)
              for (int uu = std::max(0, u0); uu < std::min(CS, u0 + sz); uu++) cmask[(size_t)vv * CS + uu] = key;
          } else {
            cmask[(size_t)v * CS + u] = faceConn(reg, ar, val, bs, f, c);
          }
        }
      for (int v = 0; v < CS; v++)
        for (int u = 0; u < CS;) {
          uint32_t val = mask[(size_t)v * CS + u], cv = cmask[(size_t)v * CS + u];
          if (!val) { u++; continue; }
          // see-through faces merge into pieces of at most kTransMerge cells a side: they are drawn back to front
          // by their centres, which a face as long as the chunk would not tell (see Renderer::sortTranslucent)
          const int lim = (reg.state(val).flags & SF_TRANSLUCENT) ? kTransMerge : CS;
          int w = 1;
          while (u + w < CS && w < lim && mask[(size_t)v * CS + u + w] == val && cmask[(size_t)v * CS + u + w] == cv) w++;
          int h = 1;
          bool ok = true;
          while (v + h < CS && h < lim && ok) {
            for (int k = 0; k < w; k++)
              if (mask[(size_t)(v + h) * CS + u + k] != val || cmask[(size_t)(v + h) * CS + u + k] != cv) { ok = false; break; }
            if (ok) h++;
          }
          for (int hh = 0; hh < h; hh++)
            for (int k = 0; k < w; k++) mask[(size_t)(v + hh) * CS + u + k] = 0;
          const BlockState& bs = reg.state(val);
          int alpha = materialAlpha(reg, bs.mat[0]);
          bool liquidTop = false;
          if (f == 2 && (bs.flags & SF_LIQUID)) liquidTop = true;
          int o[3];
          o[n] = (s + (pos ? 1 : 0)) * 16; o[U] = u * 16; o[V] = v * 16;
          uint32_t base = lightCount;
          // a trunk's quad: its place in the square (see above)
          if (cv & TRUNK_KEY)
            cv = (uint32_t)(u - ((int)(cv & 63u) - 8)) | ((uint32_t)(v - ((int)((cv >> 6) & 63u) - 8)) << 3) |
                 (((cv >> 12) & 7u) << 6) | ((uint32_t)CONNECT_TRUNK << 9);
          QuadInst q = packQuad(o[0], o[1], o[2], w * 16, h * 16, f, bs.shp[0]->texRot, true, liquidTop, (bs.flags & SF_LIQUID) != 0, bs.mat[0],
                                alpha, base | (cv << CONN_SHIFT));
          (alpha == 0 ? out.opaque : alpha == 1 ? out.cutout : out.translucent).push_back(q);
          for (int hh = 0; hh < h; hh++)
            for (int k = 0; k < w; k++) {
              int c[3];
              c[n] = s; c[U] = u + k; c[V] = v + hh;
              LightFace lf;
              int fc[3];
              fc[n] = (s + (pos ? 1 : 0)) * 16; fc[U] = (u + k) * 16 + 8; fc[V] = (v + hh) * 16 + 8;
              lf.x = (int16_t)fc[0]; lf.y = (int16_t)fc[1]; lf.z = (int16_t)fc[2];
              lf.nx = (int8_t)(d.x * 127); lf.ny = (int8_t)(d.y * 127); lf.nz = (int8_t)(d.z * 127);
              lf.kind = 0;
              for (int k3 = 0; k3 < 3; k3++) { lf.u[k3] = (int8_t)(k3 == U ? 8 : 0); lf.v[k3] = (int8_t)(k3 == V ? 8 : 0); }
              out.faces.push_back(lf);
              out.lookup.push_back(((uint64_t)(cidx(c[0], c[1], c[2]) * 8 + f) << 32) | lightCount);
              lightCount++;
            }
          u += w;
        }
    }
  }

  // ---------------- models / multi-layer cells
  if (anyModel) {
    for (int y = 0; y < CS; y++)
      for (int z = 0; z < CS; z++)
        for (int x = 0; x < CS; x++) {
          int pi = pidx(x, y, z);
          uint32_t s = cells[pi];
          if (!s || isFull[(size_t)pi]) continue;
          const BlockState& st = reg.state(s);
          uint32_t nbs[6];
          for (int f = 0; f < 6; f++) nbs[f] = cells[pidx(x + DIRS[f].x, y + DIRS[f].y, z + DIRS[f].z)];
          int cell = cidx(x, y, z);
          for (int li = 0; li < st.n; li++) {
            const Layer& L = st.l[li];
            const LayerShape& S = *st.shp[li];
            uint32_t mat = st.mat[li];
            int alpha = materialAlpha(reg, mat);
            const bool liquid = reg.propTex(st, li).physics == Physics::Liquid;
            for (const ShapeBox& b : S.boxes) {
              const float* mn = b.a;
              const float* mx = b.b;
              for (int f = 0; f < 6; f++) {
                if (((b.open >> f) & 1) && continuesInto(reg, nbs[f], L, f)) continue;  // cut, and inside the block
                int n = f >> 1;
                bool pos = (f & 1) == 0;
                int U = kU[f], V = kV[f];
                float plane = pos ? mx[n] : mn[n];
                bool boundary = pos ? plane >= 16 : plane <= 0;
                if (boundary) {
                  uint32_t nb = nbs[f];
                  if (nb == s && alpha != 0) continue;
                  if (hiddenBy(reg, nb, f, L.texA, alpha, liquid)) continue;
                  if (sealedBy(reg, nb, s, f, S)) continue;
                }
                int o[3];
                o[n] = (int)std::lround(plane); o[U] = (int)std::lround(mn[U]); o[V] = (int)std::lround(mn[V]);
                int w = (int)std::lround(mx[U]) - o[U], h = (int)std::lround(mx[V]) - o[V];
                if (w <= 0 || h <= 0) continue;
                int base16[3] = {x * 16, y * 16, z * 16};
                bool liquidTop = f == 2 && boundary && liquid && !(nbs[2] && reg.state(nbs[2]).flags & SF_LIQUID);
                QuadInst q = packQuad(base16[0] + o[0], base16[1] + o[1], base16[2] + o[2], w, h, f, S.texRot, false, liquidTop,
                                      liquid, mat, alpha, lightCount);
                (alpha == 0 ? out.opaque : alpha == 1 ? out.cutout : out.translucent).push_back(q);
                LightFace lf;
                int fc[3];
                fc[n] = base16[n] + o[n]; fc[U] = base16[U] + o[U] + w / 2; fc[V] = base16[V] + o[V] + h / 2;
                lf.x = (int16_t)fc[0]; lf.y = (int16_t)fc[1]; lf.z = (int16_t)fc[2];
                lf.nx = (int8_t)(DIRS[f].x * 127); lf.ny = (int8_t)(DIRS[f].y * 127); lf.nz = (int8_t)(DIRS[f].z * 127);
                lf.kind = 1;
                for (int k3 = 0; k3 < 3; k3++) { lf.u[k3] = (int8_t)(k3 == U ? w / 2 : 0); lf.v[k3] = (int8_t)(k3 == V ? h / 2 : 0); }
                out.faces.push_back(lf);
                out.lookup.push_back(((uint64_t)(cell * 8 + f) << 32) | lightCount);
                lightCount++;
              }
            }
            // a polygon's triangles, each corner lit by its light texel (blended across the triangle, see kTriVS)
            auto emitTris = [&](const ModelPoly& p, const uint32_t* light) {
              const vec3* v = p.v;
              vec3 nn = p.normal;
              auto mk = [&](int i) {
                const vec3 pp = v[i], sn = p.cornerNormal(i);
                TriVert t{};
                t.pad = p.shade;
                t.x = (int16_t)(x * TRI_UNIT + (int)std::lround(pp.x * (TRI_UNIT / 16)));
                t.y = (int16_t)(y * TRI_UNIT + (int)std::lround(pp.y * (TRI_UNIT / 16)));
                t.z = (int16_t)(z * TRI_UNIT + (int)std::lround(pp.z * (TRI_UNIT / 16)));
                t.nx = (int8_t)(nn.x * 127); t.ny = (int8_t)(nn.y * 127); t.nz = (int8_t)(nn.z * 127);
                t.sx = (int8_t)std::lround(sn.x * 127); t.sy = (int8_t)std::lround(sn.y * 127); t.sz = (int8_t)std::lround(sn.z * 127);
                // (bits 5 to 7: the corner on the cell's far side in x, y, z: its place in the cell is at the end)
                t.rot = (uint8_t)(S.texRot | (std::lround(pp.x * (TRI_UNIT / 16)) >= TRI_UNIT ? 32 : 0) |
                                  (std::lround(pp.y * (TRI_UNIT / 16)) >= TRI_UNIT ? 64 : 0) |
                                  (std::lround(pp.z * (TRI_UNIT / 16)) >= TRI_UNIT ? 128 : 0));
                t.mat = (mat & 0xffffffu) | ((uint32_t)(alpha == 2 ? 1 : alpha) << 24);
                t.light = light[i];
                return t;
              };
              out.tris.push_back(mk(0)); out.tris.push_back(mk(1)); out.tris.push_back(mk(2));
              if (p.n == 4) { out.tris.push_back(mk(0)); out.tris.push_back(mk(2)); out.tris.push_back(mk(3)); }
            };
            // a light texel for a polygon (sampled on a parallelogram inside it around its centroid)
            auto lightFor = [&](const ModelPoly& p) {
              const vec3* v = p.v;
              vec3 nn = p.normal;
              vec3 cen(0, 0, 0);
              for (int i = 0; i < p.n; i++) cen += v[i];
              cen = cen / (float)p.n;
              // the centre goes onto the 1/16 grid rounded outward (along the normal), never into the solid behind
              // the face: a sample traced from in there sees nothing (on a body, whose cells are not in the world to
              // tell, the face went black)
              auto out16 = [](float c, float n) { return (int)(n > 0.01f ? std::ceil(c - 1e-3f) : n < -0.01f ? std::floor(c + 1e-3f) : std::round(c)); };
              LightFace lf;
              lf.x = (int16_t)(x * 16 + out16(cen.x, nn.x));
              lf.y = (int16_t)(y * 16 + out16(cen.y, nn.y));
              lf.z = (int16_t)(z * 16 + out16(cen.z, nn.z));
              lf.nx = (int8_t)(nn.x * 127); lf.ny = (int8_t)(nn.y * 127); lf.nz = (int8_t)(nn.z * 127);
              lf.kind = p.n == 4 ? 2 : 3;  // polygon quad / triangle
              vec3 eu = (v[1] - v[0]) * (p.n == 4 ? 0.45f : 0.25f), ev = ((p.n == 4 ? v[3] : v[2]) - v[0]) * (p.n == 4 ? 0.45f : 0.25f);
              for (int k3 = 0; k3 < 3; k3++) {
                lf.u[k3] = (int8_t)std::clamp((int)std::lround(eu[k3]), -127, 127);
                lf.v[k3] = (int8_t)std::clamp((int)std::lround(ev[k3]), -127, 127);
              }
              out.faces.push_back(lf);
              // dominant axis lookup so bounce rays hitting slopes find a light value
              int f = std::fabs(nn.y) >= std::fabs(nn.x) && std::fabs(nn.y) >= std::fabs(nn.z) ? (nn.y > 0 ? 2 : 3)
                      : std::fabs(nn.x) >= std::fabs(nn.z) ? (nn.x > 0 ? 0 : 1) : (nn.z > 0 ? 4 : 5);
              out.lookup.push_back(((uint64_t)(cell * 8 + f) << 32) | lightCount);
              return lightCount++;
            };
            // A curved or detailed model has many small polygons: they share light texels, one for the corners facing
            // about the same way (26 directions) in each eighth of the cell, lit as the biggest polygon among them,
            // of flat ones the outermost (the light of a third of a metre hardly changes; their own normals shade
            // them; a deep groove's floor would give the face round it the groove's shadow in patches). Each corner
            // takes its group's light, by the surface's own direction there, so the light changes smoothly across a
            // curved surface (the corners its polygons share have the same) and only at its sharp edges. A few get
            // one each.
            const bool grouped = S.polys.size() > 12;
            static thread_local std::vector<char> polyShown;
            static thread_local std::vector<float> polyArea, polyOut;
            static thread_local std::vector<int> groupBig;
            static thread_local std::vector<float> groupArea, groupOut;
            static thread_local std::vector<int32_t> groupLight;
            auto q3 = [](float c) { return c > 0.38f ? 2 : c < -0.38f ? 0 : 1; };
            auto groupAt = [&](const ModelPoly& p, int i) {
              const vec3 n = p.cornerNormal(i), v = p.v[i];
              // (curved and flat polygons apart: a carved block's flat face round a hole is lit as that face, not
              // as the hole's curved inside facing the same way)
              return ((q3(n.x) * 9 + q3(n.y) * 3 + q3(n.z)) * 8 + (v.x >= 8 ? 1 : 0) + (v.y >= 8 ? 2 : 0) + (v.z >= 8 ? 4 : 0)) * 2 +
                     (p.smooth ? 1 : 0);
            };
            if (grouped) {
              polyShown.assign(S.polys.size(), 0);
              polyArea.assign(S.polys.size(), 0.0f);
              polyOut.assign(S.polys.size(), 0.0f);
              groupBig.assign(27 * 16, -1);
              groupArea.assign(27 * 16, -1.0f);
              groupOut.assign(27 * 16, -1e30f);
              groupLight.assign(27 * 16, -1);
            }
            for (size_t pi2 = 0; pi2 < S.polys.size(); pi2++) {
              const ModelPoly& p = S.polys[pi2];
              const vec3* v = p.v;
              bool onPlane[6] = {true, true, true, true, true, true};
              for (int i = 0; i < p.n; i++) {
                onPlane[0] &= v[i].x >= 15.99f; onPlane[1] &= v[i].x <= 0.01f;
                onPlane[2] &= v[i].y >= 15.99f; onPlane[3] &= v[i].y <= 0.01f;
                onPlane[4] &= v[i].z >= 15.99f; onPlane[5] &= v[i].z <= 0.01f;
              }
              bool culled = false;
              for (int f = 0; f < 6; f++)
                if (onPlane[f] && (hiddenBy(reg, nbs[f], f, L.texA, alpha, liquid) || sealedBy(reg, nbs[f], s, f, S))) culled = true;
              if (culled) continue;
              if (!grouped) {
                const uint32_t l1 = lightFor(p), l4[4] = {l1, l1, l1, l1};
                emitTris(p, l4);
                continue;
              }
              polyShown[pi2] = 1;
              polyArea[pi2] = length(cross(v[1] - v[0], v[2] - v[0])) + (p.n == 4 ? length(cross(v[2] - v[0], v[3] - v[0])) : 0);
              vec3 cen(0, 0, 0);
              for (int i = 0; i < p.n; i++) cen += v[i];
              polyOut[pi2] = dot(cen / (float)p.n, p.normal);  // (how far out its plane is, its own way)
              if (!p.smooth)
                for (int i = 0; i < p.n; i++) {
                  const int g = groupAt(p, i);
                  groupOut[(size_t)g] = std::max(groupOut[(size_t)g], polyOut[pi2]);
                }
            }
            // (each group's light: the biggest of its polygons, a flat one only within 1/16 voxel of the group's
            // outermost flat one; a curved surface's keep their own shadowed hollows)
            if (grouped)
              for (size_t pi2 = 0; pi2 < S.polys.size(); pi2++) {
                if (!polyShown[pi2]) continue;
                const ModelPoly& p = S.polys[pi2];
                for (int i = 0; i < p.n; i++) {
                  const int g = groupAt(p, i);
                  if ((p.smooth || polyOut[pi2] >= groupOut[(size_t)g] - 1.0f) && polyArea[pi2] > groupArea[(size_t)g]) {
                    groupArea[(size_t)g] = polyArea[pi2];
                    groupBig[(size_t)g] = (int)pi2;
                  }
                }
              }
            if (grouped)
              for (size_t pi2 = 0; pi2 < S.polys.size(); pi2++) {
                if (!polyShown[pi2]) continue;
                const ModelPoly& p = S.polys[pi2];
                uint32_t l4[4] = {0, 0, 0, 0};
                for (int i = 0; i < p.n; i++) {
                  const int g = groupAt(p, i);
                  if (groupLight[(size_t)g] < 0) groupLight[(size_t)g] = (int32_t)lightFor(S.polys[(size_t)groupBig[(size_t)g]]);
                  l4[i] = (uint32_t)groupLight[(size_t)g];
                }
                emitTris(p, l4);
              }
            // where a bigger block was cut and its next piece is missing: closed. A side's caps share one light
            // texel (the cuts of overlapping parts of one model lie on each other and must look the same).
            for (int f = 0; f < 6; f++) {
              const std::vector<ModelPoly>& cp = S.caps[f];
              if (cp.empty() || continuesInto(reg, nbs[f], L, f) || hiddenBy(reg, nbs[f], f, L.texA, alpha, liquid)) continue;
              size_t big = 0;
              float bigA = -1;
              for (size_t i = 0; i < cp.size(); i++) {
                const ModelPoly& p = cp[i];
                float a = length(cross(p.v[1] - p.v[0], p.v[2] - p.v[0])) + (p.n == 4 ? length(cross(p.v[2] - p.v[0], p.v[3] - p.v[0])) : 0);
                if (a > bigA) { bigA = a; big = i; }
              }
              const uint32_t li2 = lightFor(cp[big]), l4[4] = {li2, li2, li2, li2};
              for (const ModelPoly& p : cp) emitTris(p, l4);
            }
          }
        }
  }
  std::sort(out.lookup.begin(), out.lookup.end());
  // dedupe keys (keep first light index per key)
  out.lookup.erase(std::unique(out.lookup.begin(), out.lookup.end(), [](uint64_t a, uint64_t b) { return (a >> 32) == (b >> 32); }),
                   out.lookup.end());
}
