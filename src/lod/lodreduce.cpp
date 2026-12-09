// The outline rule's bookkeeping: outlines and materials per coarse cell (see lod/lodreduce.h).
#include "lod/lodreduce.h"
#include "gen/coarse.h"
#include "world/registry.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>

void OutlineCells::init(Registry* r, int level, ivec3 vmin, ivec3 n) {
  reg = r;
  shift = level;
  s = 1 << level;
  m = std::min(s, 8);
  ushift = shift > 3 ? shift - 3 : 0;
  bx = vmin.x; by = vmin.y; bz = vmin.z;
  nx = n.x; ny = n.y; nz = n.z;
  sx = nx << shift; sy = ny << shift; sz = nz << shift;
  const size_t nc = (size_t)nx * ny * nz;
  bits.assign(nc * (m <= 4 ? 1 : 3), 0);
  cand.assign(nc, 0);
  cnt.assign(nc, 0);
  weight.assign(nc, 0);
  full_ = 4u * (uint32_t)s * (uint32_t)s * (uint32_t)s;
  // (states are looked up afresh for every box: a registry may have changed since the last one)
  map_.clear();
  lastS_ = 0xffffffffu;
}

const OutlineCells::Info& OutlineCells::info(uint32_t st) {
  if (st == lastS_) return last_;
  auto it = map_.find(st);
  if (it == map_.end()) {
    Info f;
    const BlockState& b = reg->state(st);
    // what a body cannot pass: plants and liquids are not matter here
    if (st && (b.flags & SF_COLLIDE) && !(b.flags & SF_LIQUID)) {
      float vol = 0, high = 0;
      for (int i = 0; i < b.n; i++) {
        const LayerShape* sh = b.shp[i];
        if (!sh || sh->empty) continue;
        vol = std::max(vol, sh->volume);
        const float ex = std::max(0.0f, sh->hi.x - sh->lo.x), ey = std::max(0.0f, sh->hi.y - sh->lo.y), ez = std::max(0.0f, sh->hi.z - sh->lo.z);
        // (in 1/16 voxel: half of a voxel's side is 128)
        if (ey * ez >= 128.0f) f.axes |= 1;
        if (ex * ez >= 128.0f) f.axes |= 2;
        if (ex * ey >= 128.0f) f.axes |= 4;
        high = std::max(high, ey);
      }
      f.flat = f.axes == 2 && high <= 3.0f;
      f.w = (uint8_t)std::clamp((int)std::lround(vol * 4), 0, 4);
      if (f.axes && !f.w) f.w = 1;
      f.votes = f.w;
      if (f.axes) {
        f.cube = coarseCube(*reg, st);
        if (reg->state(f.cube).alpha[0] == AlphaMode::Cutout) f.votes = (uint8_t)(f.w * 2);
      }
    }
    it = map_.emplace(st, f).first;
  }
  lastS_ = st;
  last_ = it->second;
  return last_;
}

bool OutlineCells::opaque(uint32_t cube) const { return cube && reg->state(cube).alpha[0] == AlphaMode::Opaque; }
bool OutlineCells::cardable(uint32_t cube) const {
  if (!cube) return false;
  const int p = reg->propTex(reg->state(cube), 0).pattern;
  return p == PAT_LEAVES || p == PAT_BARK || p == PAT_RINGS;
}
bool OutlineCells::counts(uint32_t st) { return st && info(st).axes != 0; }
bool OutlineCells::flat(uint32_t st) { return st && info(st).flat; }

void OutlineCells::vote(size_t ci, uint32_t cube, uint32_t w, uint32_t votes) {
  weight[ci] = (uint16_t)std::min<uint32_t>(65535u, weight[ci] + w);
  // weighted majority vote: the candidate left standing is what most of the matter is, if anything is
  if (cand[ci] == cube) cnt[ci] = (uint16_t)std::min<uint32_t>(65535u, cnt[ci] + votes);
  else if (cnt[ci] < votes) { cand[ci] = cube; cnt[ci] = (uint16_t)(votes - cnt[ci]); }
  else cnt[ci] = (uint16_t)(cnt[ci] - votes);
}

void OutlineCells::add(size_t ci, int ux, int uy, int uz, const Info& f) {
  if (m <= 4) {
    uint64_t b = 0;
    if (f.axes & 1) b |= 1ull << (uy * m + uz);
    if (f.axes & 2) b |= 1ull << (16 + uz * m + ux);
    if (f.axes & 4) b |= 1ull << (32 + uy * m + ux);
    bits[ci] |= b;
  } else {
    uint64_t* b = &bits[ci * 3];
    if (f.axes & 1) b[0] |= 1ull << (uy * 8 + uz);
    if (f.axes & 2) b[1] |= 1ull << (uz * 8 + ux);
    if (f.axes & 4) b[2] |= 1ull << (uy * 8 + ux);
  }
  vote(ci, f.cube, f.w, f.votes);
}

void OutlineCells::set(int x, int y, int z, uint32_t st, bool) {
  if (!st || !in(x, y, z)) return;
  const Info& f = info(st);
  if (!f.axes || f.flat) return;
  const int lx = x - bx, ly = y - by, lz = z - bz;
  add(cell(lx >> shift, ly >> shift, lz >> shift), (lx & (s - 1)) >> ushift, (ly & (s - 1)) >> ushift, (lz & (s - 1)) >> ushift, f);
}

void OutlineCells::setFlat(int x, int y, int z, uint32_t st) {
  if (!st || !in(x, y, z)) return;
  const Info& f = info(st);
  if (!f.axes) return;
  const int lx = x - bx, ly = y - by, lz = z - bz;
  add(cell(lx >> shift, ly >> shift, lz >> shift), (lx & (s - 1)) >> ushift, (ly & (s - 1)) >> ushift, (lz & (s - 1)) >> ushift, f);
}

void OutlineCells::box(ivec3 lo, ivec3 hi, uint32_t cube, int quarterVoxels) {
  if (!cube) return;
  // clip to the box written
  const int x0 = std::max(lo.x, bx), y0 = std::max(lo.y, by), z0 = std::max(lo.z, bz);
  const int x1 = std::min(hi.x, bx + sx), y1 = std::min(hi.y, by + sy), z1 = std::min(hi.z, bz + sz);
  if (x0 >= x1 || y0 >= y1 || z0 >= z1) return;
  const int u = 1 << ushift;
  // one cell's share: the outline bits whose middle the box covers (rounding to the nearest bit keeps its size),
  // [a, b) in bits along each axis; false when it covers none
  auto span = [&](int c0, int c1, int cellMin, int& a, int& b) {
    a = std::clamp((std::max(c0, cellMin) - cellMin + u / 2) >> ushift, 0, m);
    b = std::clamp((std::min(c1, cellMin + s) - cellMin + u / 2) >> ushift, 0, m);
    return b > a;
  };
  for (int cy = (y0 - by) >> shift; cy <= (y1 - 1 - by) >> shift; cy++)
    for (int cz = (z0 - bz) >> shift; cz <= (z1 - 1 - bz) >> shift; cz++)
      for (int cx = (x0 - bx) >> shift; cx <= (x1 - 1 - bx) >> shift; cx++) {
        const int vx = bx + (cx << shift), vy = by + (cy << shift), vz = bz + (cz << shift);
        const size_t ci = cell(cx, cy, cz);
        // its matter: the voxels of the box in this cell
        const int ox = std::min(x1, vx + s) - std::max(x0, vx), oy = std::min(y1, vy + s) - std::max(y0, vy), oz = std::min(z1, vz + s) - std::max(z0, vz);
        const uint32_t w = (uint32_t)std::min<int64_t>(65535, (int64_t)ox * oy * oz * quarterVoxels);
        vote(ci, cube, w, w);
        int ax, bxn, ay, byn, az, bzn;
        const bool hx = span(x0, x1, vx, ax, bxn), hy = span(y0, y1, vy, ay, byn), hz = span(z0, z1, vz, az, bzn);
        auto rect = [&](int r0, int r1, int c0, int c1, int bitsPerRow) {
          uint64_t row = ((1ull << (c1 - c0)) - 1) << c0, out = 0;
          for (int r = r0; r < r1; r++) out |= row << (r * bitsPerRow);
          return out;
        };
        if (m <= 4) {
          uint64_t b = 0;
          if (hy && hz) b |= rect(ay, byn, az, bzn, m);
          if (hz && hx) b |= rect(az, bzn, ax, bxn, m) << 16;
          if (hy && hx) b |= rect(ay, byn, ax, bxn, m) << 32;
          bits[ci] |= b;
        } else {
          uint64_t* b = &bits[ci * 3];
          if (hy && hz) b[0] |= rect(ay, byn, az, bzn, 8);
          if (hz && hx) b[1] |= rect(az, bzn, ax, bxn, 8);
          if (hy && hx) b[2] |= rect(ay, byn, ax, bxn, 8);
        }
      }
}

int OutlineCells::covered(size_t ci, int a, int fromRow) const {
  uint64_t b;
  if (m <= 4) b = (bits[ci] >> (16 * a)) & 0xffffull;
  else b = bits[ci * 3 + a];
  if (fromRow > 0 && a != 1) {
    if (fromRow >= m) return 0;
    b >>= fromRow * m;
  }
  return __builtin_popcountll(b);
}

int OutlineCells::coveredAbove(int cx, int cy0, int cz) const {
  uint64_t b = 0;
  for (int cy = std::max(cy0, 0); cy < ny; cy++) {
    const size_t ci = cell(cx, cy, cz);
    b |= m <= 4 ? (bits[ci] >> 16) & 0xffffull : bits[ci * 3 + 1];
  }
  return __builtin_popcountll(b);
}

int OutlineCells::rowsHeld(size_t ci, int fromRow) const {
  const uint64_t b = m <= 4 ? (bits[ci] & 0xffffull) | ((bits[ci] >> 32) & 0xffffull) : bits[ci * 3] | bits[ci * 3 + 2];
  const uint64_t row = (1ull << m) - 1;
  int n = 0;
  for (int r = std::max(fromRow, 0); r < m; r++) n += ((b >> (r * m)) & row) != 0;
  return n;
}

bool OutlineCells::rowsFull(size_t ci, int a, int fromRow) const {
  if (fromRow >= m) return false;
  const uint64_t b = m <= 4 ? (bits[ci] >> (16 * a)) & 0xffffull : bits[ci * 3 + a];
  const uint64_t row = (1ull << m) - 1;
  for (int r = std::max(fromRow, 0); r < m; r++)
    if (!((b >> (r * m)) & row)) return false;
  return true;
}

int OutlineCells::lowestRow(size_t ci) const {
  // (both side outlines have a bit in a row wherever one has: either tells the lowest row, unless a state covers
  // one side only)
  uint64_t b;
  if (m <= 4) b = (bits[ci] & 0xffffull) | ((bits[ci] >> 32) & 0xffffull);
  else b = bits[ci * 3] | bits[ci * 3 + 2];
  if (!b) return m;
  return __builtin_ctzll(b) / m;
}

uint64_t OutlineCells::masks4(size_t ci) const {
  if (m == 4) return bits[ci] & 0xffffffffffffull;
  uint64_t out = 0;
  for (int a = 0; a < 3; a++) {
    uint32_t o = 0;
    if (m == 2) {
      const uint32_t b = (uint32_t)(bits[ci] >> (16 * a)) & 15u;
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
          if ((b >> ((r >> 1) * 2 + (c >> 1))) & 1) o |= 1u << (r * 4 + c);
    } else if (m == 8) {
      const uint64_t b = bits[ci * 3 + a];
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
          if ((b >> (2 * r * 8 + 2 * c)) & 0x303ull) o |= 1u << (r * 4 + c);
    }
    out |= (uint64_t)o << (16 * a);
  }
  return out;
}

void outlineCardCells(const OutlineCells& V, const CoarseGrid& G, ivec3 at, uint32_t kinds, std::vector<uint32_t>& out) {
  for (int cy = 0; cy < V.ny; cy++) {
    const int gy = at.y + cy;
    if (gy < 0 || gy >= G.ny) continue;
    for (int cz = 0; cz < V.nz; cz++) {
      const int gz = at.z + cz;
      if (gz < LOD_PAD || gz >= LOD_PAD + LOD_N) continue;
      for (int cx = 0; cx < V.nx; cx++) {
        const int gx = at.x + cx;
        if (gx < LOD_PAD || gx >= LOD_PAD + LOD_N) continue;
        const size_t vi = V.cell(cx, cy, cz);
        if (!V.any(vi) || !V.material(vi)) continue;
        const size_t g = G.idx(gx, gy, gz);
        const uint8_t k = G.kind[g];
        if (k != LC_OPEN && !((kinds >> k) & 1)) continue;
        out.push_back((uint32_t)g);
      }
    }
  }
}

void outlineCards(const OutlineCells& V, CoarseGrid& G, ivec3 at, const std::vector<uint32_t>& cand) {
  const size_t layer = (size_t)G.nx * G.nz;
  for (const uint32_t g : cand) {
    const int gy = (int)(g / layer), gz = (int)((g % layer) / (size_t)G.nx), gx = (int)(g % (size_t)G.nx);
    const int cx = gx - at.x, cy = gy - at.y, cz = gz - at.z;
    if (!V.inCells(cx, cy, cz)) continue;
    const size_t vi = V.cell(cx, cy, cz);
    const uint64_t mk = V.masks4(vi);
    if (!mk) continue;
    const uint8_t k = G.kind[g];
    if (k == LC_GROWN && mk == 0xffffffffffffull) continue;  // (whole from every side: the block)
    const bool kept = k == LC_THIN || k == LC_GROWN;
    const uint32_t st = kept ? G.cells[g] : V.material(vi);
    // (leaves and the wood of trees only: sand left on a slope, a stone, a plank wall are what they are as blocks)
    if (!V.cardable(st)) continue;
    G.cards.push_back({g, st, mk});
  }
}

uint32_t lodDither(int level, int cx, int cz, uint32_t seed) {
  constexpr int K = 8;  // levels handed down: each settles two more bits of the number
  uint32_t u = hash3i(cx >> K, level + K, cz >> K, seed + 9173);
  for (int k = K - 1; k >= 0; k--) {
    // the order in which the four columns of this column of level + k + 1 take the quarters
    uint32_t h = hash3i(cx >> (k + 1), level + k + 1, cz >> (k + 1), seed + 9174);
    int order[4] = {0, 1, 2, 3};
    for (int i = 3; i > 0; i--) {
      std::swap(order[i], order[h % (uint32_t)(i + 1)]);
      h /= (uint32_t)(i + 1);
    }
    const int child = ((cx >> k) & 1) | (((cz >> k) & 1) << 1);
    u = ((uint32_t)order[child] << 30) | (u >> 2);
  }
  return u;
}

