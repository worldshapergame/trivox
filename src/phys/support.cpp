#include "phys/support.h"
#include "world/registry.h"

// One flood fill per bonded piece over the box. The states are first mapped to a small local palette with what the
// bond test needs (most boxes hold a few dozen states), so the fill itself only touches flat arrays.
void findLoosePieces(const Registry& reg, const uint32_t* cells, ivec3 dims, int maxSize, std::vector<LoosePiece>& out,
                     std::vector<uint32_t>* members) {
  const size_t n = (size_t)dims.x * dims.y * dims.z;
  struct Entry {
    uint16_t contact[6];
    uint8_t bonds, plain, looseGround, liquid, colBot0, fixed;
  };
  std::vector<Entry> pal;
  std::vector<uint32_t> palState;
  std::vector<uint16_t> pi(n);
  uint32_t last = 0xffffffffu;
  uint16_t lastI = 0;
  for (size_t i = 0; i < n; i++) {
    uint32_t s = cells[i];
    if (s != last) {
      last = s;
      size_t k = 0;
      while (k < palState.size() && palState[k] != s) k++;
      if (k == palState.size()) {
        const BlockState& b = reg.state(s);
        Entry e;
        bool full = true;
        for (int f = 0; f < 6; f++) { e.contact[f] = b.contact[f]; full &= b.contact[f] == 0xFFFF; }
        e.bonds = s != 0 && b.bonds;
        e.plain = e.bonds && full;
        // resting on loose ground (as the bodies count it) or floating on water holds a piece up
        e.looseGround = s != 0 && !b.bonds && b.colTop >= 16 && (b.flags & SF_COLLIDE);
        e.liquid = s != 0 && (b.flags & SF_LIQUID);
        e.colBot0 = b.colBot == 0;
        e.fixed = s != 0 && b.fixed;  // (a static block holds up what it is part of)
        pal.push_back(e);
        palState.push_back(s);
        if (pal.size() > 65535) return;  // not a world box
      }
      lastI = (uint16_t)k;
    }
    pi[i] = lastI;
  }
  // solid rock (only whole bonding blocks, any mix of them): one piece reaching every side, nothing loose
  bool allPlain = true;
  for (const Entry& e : pal) allPlain &= e.plain != 0;
  if (allPlain) return;
  std::vector<uint8_t> seen(n, 0);
  std::vector<uint32_t> stack, piece;
  std::vector<std::pair<ivec3, uint8_t>> edges;
  const size_t sx = (size_t)dims.x, sxz = (size_t)dims.x * dims.z;
  // the stack holds packed coordinates (10 bits each: boxes up to 1024 cells on a side), no divisions per cell
  auto pack = [](int x, int y, int z) { return (uint32_t)x | ((uint32_t)y << 10) | ((uint32_t)z << 20); };
  if (dims.x > 1024 || dims.y > 1024 || dims.z > 1024) return;
  for (size_t i0 = 0; i0 < n; i0++) {
    if (seen[i0] || !pal[pi[i0]].bonds) continue;
    seen[i0] = 1;
    int x0 = (int)(i0 % sx), y0 = (int)(i0 / sxz), z0 = (int)((i0 / sx) % (size_t)dims.z);
    stack.assign(1, pack(x0, y0, z0));
    int size = 0;
    bool boundary = false, held = false, many = false;
    piece.clear();
    edges.clear();
    while (!stack.empty()) {
      uint32_t pk = stack.back();
      stack.pop_back();
      size++;
      int cx = (int)(pk & 1023), cy = (int)((pk >> 10) & 1023), cz = (int)(pk >> 20);
      size_t i = ((size_t)cy * dims.z + cz) * sx + cx;
      if (members) piece.push_back((uint32_t)i);
      const Entry& a = pal[pi[i]];
      if (a.fixed) held = true;
      for (int f = 0; f < 6; f++) {
        int qx = cx + DIRS[f].x, qy = cy + DIRS[f].y, qz = cz + DIRS[f].z;
        if (qx < 0 || qy < 0 || qz < 0 || qx >= dims.x || qy >= dims.y || qz >= dims.z) {
          // only matter reaching the side counts (a model that stops short of the face touches nothing there)
          if (a.contact[f]) {
            boundary = true;
            if ((int)edges.size() < kMaxLooseEdges) edges.push_back({ivec3(cx, cy, cz), (uint8_t)f});
            else many = true;
          }
          continue;
        }
        size_t q = ((size_t)qy * dims.z + qz) * sx + qx;
        const Entry& b = pal[pi[q]];
        bool bond = b.bonds && (a.plain && b.plain ? true : (a.contact[f] & b.contact[f ^ 1]) != 0);
        if (!bond) {
          if (f == 3 && ((b.looseGround && (a.contact[3] || a.colBot0)) || b.liquid)) held = true;
          continue;
        }
        if (seen[q]) continue;
        seen[q] = 1;
        stack.push_back(pack(qx, qy, qz));
      }
    }
    if (size <= maxSize && !held) {
      LoosePiece lp;
      lp.cell = ivec3(x0, y0, z0);
      lp.size = size;
      lp.boundary = boundary;
      lp.edges = edges;
      lp.manyEdges = many;
      if (members && !boundary) {
        lp.first = (uint32_t)members->size();
        members->insert(members->end(), piece.begin(), piece.end());
      }
      out.push_back(std::move(lp));
    }
  }
}
