#include "gfx/worldgrid.h"
#include <algorithm>
#include <cmath>
#include "core/util.h"
#include "light/lighting.h"
#include "world/registry.h"
#include "world/world.h"

static inline uint8_t byte01(float v) { return (uint8_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); }
static inline float lum(vec3 c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }

void WorldGrid::packChunk(const Registry& reg, const uint32_t* cells, const std::vector<FaceAcc>* faces, uint8_t* out, uint8_t* occ) {
  std::fill(occ, occ + 512, 0);
  for (int z = 0; z < CS; z++)
    for (int y = 0; y < CS; y++)
      for (int x = 0; x < CS; x++) {
        int i = cidx(x, y, z);
        uint8_t* o = out + ((size_t)((z * CS + y) * CS + x)) * 4;
        uint32_t s = cells[i];
        o[0] = o[1] = o[2] = o[3] = 0;
        if (!s) continue;
        const BlockState& b = reg.state(s);
        // what rays stop at: what blocks light (and everything that glows: lamps, lava, embers); water and glass
        // let them through (their own surfaces reflect), as do plants
        bool glow = (b.flags & SF_EMISSIVE) != 0;
        if (!glow && ((b.flags & SF_LIQUID) || !(b.flags & SF_SOLID_LIGHT))) continue;
        occ[((z >> 2) * 8 + (y >> 2)) * 8 + (x >> 2)] = 255;
        vec3 rad;
        float q = 1;
        if (glow) {
          rad = b.emission;
        } else {
          const FaceAcc* a = faces ? &(*faces)[(size_t)i] : nullptr;
          if (!a || (!a->ns && !a->nt)) {  // light not known: lit as the reflecting place is
            o[0] = byte01(std::sqrt(std::max(b.albedo.x, 0.0f)));
            o[1] = byte01(std::sqrt(std::max(b.albedo.y, 0.0f)));
            o[2] = byte01(std::sqrt(std::max(b.albedo.z, 0.0f)));
            o[3] = 255;
            continue;
          }
          vec3 main = a->ns ? a->side * (1.0f / a->ns) : a->top * (1.0f / a->nt);
          if (a->ns && a->nt) q = lum(a->top * (1.0f / a->nt)) / std::max(lum(main), 1e-4f);
          rad = vec3(b.albedo.x * main.x, b.albedo.y * main.y, b.albedo.z * main.z);
        }
        o[0] = byte01(std::sqrt(std::clamp(rad.x * 0.125f, 0.0f, 1.0f)));
        o[1] = byte01(std::sqrt(std::clamp(rad.y * 0.125f, 0.0f, 1.0f)));
        o[2] = byte01(std::sqrt(std::clamp(rad.z * 0.125f, 0.0f, 1.0f)));
        o[3] = (uint8_t)(1 + std::lround(std::sqrt(std::clamp(q, 0.0f, 8.0f) * 0.125f) * 253.0f));
      }
}

bool WorldGrid::init() {
  glGenTextures(1, &tex_);
  glGenTextures(1, &coarse_);
  glActiveTexture(GL_TEXTURE7);
  glBindTexture(GL_TEXTURE_3D, tex_);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, SX, SY, SZ, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glActiveTexture(GL_TEXTURE8);
  glBindTexture(GL_TEXTURE_3D, coarse_);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, SX / 4, SY / 4, SZ / 4, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
  for (int u = 7; u <= 8; u++) {
    glActiveTexture((GLenum)(GL_TEXTURE0 + u));
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
  }
  glActiveTexture(GL_TEXTURE0);
  buf_.resize((size_t)CS3 * 4);
  occ_.resize(512);
  cells_.resize(CS3);
  return tex_ && coarse_;
}

int WorldGrid::slotOf(ivec3 c) const {
  int x = ((c.x % NX) + NX) % NX, y = ((c.y % NY) + NY) % NY, z = ((c.z % NZ) + NZ) % NZ;
  return (z * NY + y) * NX + x;
}

void WorldGrid::write(const World& w, const Registry& reg, const Lighting& light, Slot& s, ivec3 c, double now) {
  auto ch = w.chunk(c);
  bool loaded = ch && ch->stage.load() == ChunkStage::Ready;
  uint32_t ver = 0;
  if (loaded) {
    std::lock_guard<std::mutex> l(ch->mu);
    ver = ch->version.load();
    ch->blocks.decode(cells_.data());
  } else {
    std::fill(cells_.begin(), cells_.end(), 0u);  // not there yet: open (written again when it comes)
  }
  uint32_t stamp = loaded ? light.lightStamp(c) : 0;
  bool lit = false;
  if (stamp) {
    faces_.assign(CS3, FaceAcc());
    lit = light.faceLights(c, [&](int cell, int face, vec3 L) {
      if (cell < 0 || cell >= CS3) return;
      FaceAcc& a = faces_[(size_t)cell];
      if (face == 2) a.top = a.top + L, a.nt++;
      else a.side = a.side + L, a.ns++;
    });
  }
  packChunk(reg, cells_.data(), lit ? &faces_ : nullptr, buf_.data(), occ_.data());
  int sx = ((c.x % NX) + NX) % NX, sy = ((c.y % NY) + NY) % NY, sz = ((c.z % NZ) + NZ) % NZ;
  glActiveTexture(GL_TEXTURE7);
  glBindTexture(GL_TEXTURE_3D, tex_);
  glTexSubImage3D(GL_TEXTURE_3D, 0, sx * CS, sy * CS, sz * CS, CS, CS, CS, GL_RGBA, GL_UNSIGNED_BYTE, buf_.data());
  glActiveTexture(GL_TEXTURE8);
  glBindTexture(GL_TEXTURE_3D, coarse_);
  glTexSubImage3D(GL_TEXTURE_3D, 0, sx * 8, sy * 8, sz * 8, 8, 8, 8, GL_RED, GL_UNSIGNED_BYTE, occ_.data());
  glActiveTexture(GL_TEXTURE0);
  s.chunk = c;
  s.version = ver;
  s.light = stamp;
  s.loaded = loaded;
  s.at = now;
  written++;
}

void WorldGrid::update(const World& w, const Registry& reg, const Lighting& light, vec3 cam) {
  written = 0;
  if (!tex_ && !init()) return;
  double now = nowSeconds();
  // the box: the camera within 24 voxels of its middle (it moves a chunk at a time, not back and forth)
  ivec3 N(NX, NY, NZ);
  ivec3 want = box_;
  for (int k = 0; k < 3; k++) {
    float mid = (float)(box_[k] * CS) + N[k] * CS * 0.5f;
    if (box_.x == INT32_MIN || std::fabs(cam[k] - mid) > 24.0f) want[k] = (int)std::lround(cam[k] / CS) - N[k] / 2;
  }
  if (box_.x == INT32_MIN) want = ivec3((int)std::lround(cam.x / CS) - NX / 2, (int)std::lround(cam.y / CS) - NY / 2,
                                        (int)std::lround(cam.z / CS) - NZ / 2);
  if (!(want == box_)) {
    box_ = want;
    // rays keep the part of the old box that is still in the new one while the rest is written
    for (int k = 0; k < 3; k++) {
      shownLo_[k] = std::max(shownLo_[k], box_[k]);
      shownHi_[k] = std::min(shownHi_[k], box_[k] + N[k]);
    }
    if (!(shownLo_.x < shownHi_.x && shownLo_.y < shownHi_.y && shownLo_.z < shownHi_.z)) shownLo_ = shownHi_ = ivec3(0, 0, 0);
  }
  // what to write: chunks the box does not hold yet (nearest first), then edited ones, then light that changed
  struct Job { int pri; float d; ivec3 c; };
  Job jobs[NX * NY * NZ];
  int nj = 0;
  bool complete = true;
  for (int z = 0; z < NZ; z++)
    for (int y = 0; y < NY; y++)
      for (int x = 0; x < NX; x++) {
        ivec3 c = box_ + ivec3(x, y, z);
        Slot& s = slots_[slotOf(c)];
        vec3 mid((c.x + 0.5f) * CS, (c.y + 0.5f) * CS, (c.z + 0.5f) * CS);
        float d = length(mid - cam);
        if (!(s.chunk == c)) {
          jobs[nj++] = {0, d, c};
          complete = false;
          continue;
        }
        auto ch = w.chunk(c);
        bool loaded = ch && ch->stage.load() == ChunkStage::Ready;
        if (loaded != s.loaded || (loaded && ch->version.load() != s.version)) {
          jobs[nj++] = {1, d, c};
          continue;
        }
        if (loaded && now - s.at > 1.0 && light.lightStamp(c) != s.light) jobs[nj++] = {2, d, c};
      }
  std::sort(jobs, jobs + nj, [](const Job& a, const Job& b) { return a.pri != b.pri ? a.pri < b.pri : a.d < b.d; });
  // a few chunks a frame (each is 128 KB): up to four while the box is being filled, two edited ones, and one whose
  // light changed (light refines for a while after a change: once a second is enough for a reflection)
  const int budget[3] = {4, 2, 1};
  int used[3] = {0, 0, 0}, left = 0, total = 0;
  for (int i = 0; i < nj; i++) {
    int pr = jobs[i].pri;
    if (used[pr] >= budget[pr] || total >= 4) { if (pr == 0) left++; continue; }
    used[pr]++;
    total++;
    write(w, reg, light, slots_[slotOf(jobs[i].c)], jobs[i].c, now);
  }
  if (!complete && left == 0) {  // every chunk of the box is in: rays may use all of it
    shownLo_ = box_;
    shownHi_ = box_ + N;
  }
}

void WorldGrid::clear() {
  for (Slot& s : slots_) s = Slot();
  box_ = ivec3(INT32_MIN, 0, 0);
  shownLo_ = shownHi_ = ivec3(0, 0, 0);
}

void WorldGrid::release() {
  if (tex_) glDeleteTextures(1, &tex_);
  if (coarse_) glDeleteTextures(1, &coarse_);
  tex_ = coarse_ = 0;
  clear();
}
