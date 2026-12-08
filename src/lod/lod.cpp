#include "lod/lod.h"
#include <algorithm>
#include <cmath>
#include <thread>
#include <chrono>
#include "core/jobs.h"
#include "core/util.h"
#include "world/world.h"
#include "game/worldview.h"
#include "gen/coarse.h"

namespace {
const float kDetailRadius[4] = {96, 128, 192, 256};  // level radius / coarse voxel size, per detail setting

}  // namespace

// Edited and saved chunks laid over the generated coarse voxels: each coarse cell inside a modified chunk becomes
// what most of its voxels are (ground, water or air), showing the material its tops show, if any
void lodOverlayEdits(World& w, Registry& reg, CoarseGrid& G) {
  const int s = G.s;
  if (s > CS) return;  // a chunk is less than one coarse voxel
  ivec3 vmin = G.voxelMin();
  ivec3 vmax = vmin + ivec3(G.nx * s, G.ny * s, G.nz * s) - ivec3(1, 1, 1);
  std::vector<ivec3> list;
  w.modifiedChunksIn(ivec3(vmin.x >> CS_BITS, vmin.y >> CS_BITS, vmin.z >> CS_BITS), ivec3(vmax.x >> CS_BITS, vmax.y >> CS_BITS, vmax.z >> CS_BITS), list);
  if (list.empty()) return;
  std::vector<uint32_t> cells(CS3);
  // per state: 0 air, 1 liquid, 2 ground (most of the cell filled), 3 small things (count as air)
  std::unordered_map<uint32_t, uint8_t> kind;
  auto kindOf = [&](uint32_t st) -> uint8_t {
    if (!st) return 0;
    auto it = kind.find(st);
    if (it != kind.end()) return it->second;
    const BlockState& b = reg.state(st);
    float vol = 0;
    for (int i = 0; i < b.n; i++) vol = std::max(vol, reg.model(b.l[i].model).volume);
    uint8_t k = (b.flags & SF_LIQUID) ? 1 : vol >= 0.5f ? 2 : 3;
    kind.emplace(st, k);
    return k;
  };
  const int per = CS / s;
  for (ivec3 c : list) {
    if (!w.modifiedCells(c, cells.data())) continue;
    for (int b = 0; b < per; b++)
      for (int d = 0; d < per; d++)
        for (int a = 0; a < per; a++) {
          int gx = (c.x * CS) / s + a - G.x0, gy = (c.y * CS) / s + b - G.y0, gz = (c.z * CS) / s + d - G.z0;
          if (gx < 0 || gy < 0 || gz < 0 || gx >= G.nx || gy >= G.ny || gz >= G.nz) continue;
          int n[4] = {0, 0, 0, 0};
          uint32_t cand = 0, topCand = 0, liq = 0;
          int cnt = 0, topCnt = 0;
          for (int y = 0; y < s; y++)
            for (int z = 0; z < s; z++)
              for (int x = 0; x < s; x++) {
                int lx = a * s + x, ly = b * s + y, lz = d * s + z;
                uint32_t st = cells[(size_t)cidx(lx, ly, lz)];
                uint8_t k = kindOf(st);
                n[k]++;
                if (k == 1) liq = st;
                if (k != 2) continue;
                if (cand == st) cnt++;
                else if (cnt == 0) { cand = st; cnt = 1; }
                else cnt--;
              }
          // its top: what each column shows from above. The ground's surface may lie in the cell above (a layer
          // of grass one voxel thick over dirt leaves that cell mostly air, so this one is the top coarse cell
          // and must show the grass, not the dirt under it).
          const int yTop = std::min(CS - 1, b * s + 2 * s - 1);
          for (int z = 0; z < s; z++)
            for (int x = 0; x < s; x++) {
              int lx = a * s + x, lz = d * s + z;
              for (int ly = yTop; ly >= b * s; ly--) {
                uint32_t st = cells[(size_t)cidx(lx, ly, lz)];
                if (kindOf(st) != 2) continue;
                bool open = ly + 1 >= CS || kindOf(cells[(size_t)cidx(lx, ly + 1, lz)]) != 2;
                if (open) {
                  if (topCand == st) topCnt++;
                  else if (topCnt == 0) { topCand = st; topCnt = 1; }
                  else topCnt--;
                }
                break;  // (the highest ground in the column decides)
              }
            }
          int vol = s * s * s;
          uint32_t out = 0;
          if (n[2] * 2 > vol) out = coarseCube(reg, topCand ? topCand : cand);
          else if (n[1] * 2 > vol) out = coarseCube(reg, liq);
          size_t gi = G.idx(gx, gy, gz);
          if (G.cells[gi] == out) continue;
          G.cells[gi] = out;
          size_t col = (size_t)gz * G.nx + gx;
          if (G.waterY[col] == gy) G.waterY[col] = -1;  // no longer the sea's surface
        }
  }
}

float LodManager::levelRadius(int detail, int level, float nearVoxels) {
  // level k reaches detail * 2^k voxels, so its voxels look about as big wherever it starts; level 1 also reaches
  // past the loaded chunks (so a coarser level never draws over them), and each level at least half a tile past
  // the one inside it
  const float q = kDetailRadius[std::clamp(detail, 0, 3)];
  float r = std::max(q * 2.0f, nearVoxels + 96.0f);
  for (int k = 2; k <= level; k++) r = std::max(q * (float)(1 << k), r + (float)(LOD_N << k) * 0.5f);
  return r;
}

LodManager::~LodManager() { shutdown(); }

void LodManager::init(World* w, Renderer* r, WorldView* v) {
  shutdown();
  w_ = w;
  ren_ = r;
  view_ = v;
  alive_ = std::make_shared<int>(1);
}

void LodManager::shutdown() {
  alive_ = std::make_shared<int>(1);  // results of running jobs are dropped
  // every job counts itself off on the main thread: wait for all of them (see WorldView::shutdown)
  while (inflight_.load() > 0) {
    g_jobs.runInline(0.005);
    g_jobs.runMainQueue(0.001);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  clearAll();
  heightEst_.clear();
  enabled_ = false;
  relights_ = 0;
}

void LodManager::clearAll() {
  if (ren_)
    for (auto& kv : cols_)
      for (int ty : kv.second.tys) ren_->removeLod(tileKey(kv.second.level, kv.second.tx, ty, kv.second.tz));
  cols_.clear();
  vis_.clear();
  wanted_.clear();
}

void LodManager::dropColumn(uint64_t key) {
  auto it = cols_.find(key);
  if (it == cols_.end()) return;
  for (int ty : it->second.tys) ren_->removeLod(tileKey(it->second.level, it->second.tx, ty, it->second.tz));
  cols_.erase(it);
}

float LodManager::estimateHeight(int level, int tx, int tz) {
  uint64_t k = colKey(level, tx, tz);
  auto it = heightEst_.find(k);
  if (it != heightEst_.end()) return it->second;
  if (heightEst_.size() > 100000) heightEst_.clear();
  int T = LOD_N << level;
  float h = w_->gen().column(tx * T + T / 2, tz * T + T / 2).height;
  heightEst_[k] = h;
  return h;
}

void LodManager::startJob(Column& c, const SkyState& sky, int prio) {
  c.inflight = true;
  inflight_++;
  static uint32_t counter = 0;
  const uint32_t gen = ++counter;
  c.gen = gen;
  const int level = c.level, tx = c.tx, tz = c.tz;
  const vec3 sunDir = sky.sunDir;
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  World* w = w_;
  std::weak_ptr<int> alive = alive_;
  const uint64_t key = colKey(level, tx, tz);
  g_jobs.submit(
      [this, w, level, tx, tz, sunDir, sunUp, gen, key, alive]() {
        if (alive.expired()) { g_jobs.postMain([this]() { inflight_--; }); return; }
        double t0 = nowSeconds();
        Registry& reg = w->reg();
        CoarseGrid G;
        w->gen().generateCoarse(level, tx, tz, G);
        lodOverlayEdits(*w, reg, G);
        auto occ = std::make_shared<LodOcc>();
        occ->build(reg, G);
        auto meshes = std::make_shared<std::vector<std::shared_ptr<LodMesh>>>();
        int ty0 = floordiv(G.y0, LOD_N), ty1 = floordiv(G.y0 + G.ny - 1, LOD_N);
        for (int ty = ty0; ty <= ty1; ty++) {
          auto m = std::make_shared<LodMesh>();
          meshLodTile(reg, G, ty, *m);
          if (m->empty()) continue;
          lightLodTile(*occ, level, ty, sunDir, sunUp, *m);
          meshes->push_back(m);
        }
        const float s = (float)G.s;
        float hmin = G.y0 * s, hmax = (G.y0 + G.ny) * s;
        double ms = (nowSeconds() - t0) * 1000.0;
        g_jobs.postMain([this, level, tx, tz, gen, key, alive, occ, meshes, hmin, hmax, ms, sunDir, sunUp]() {
          inflight_--;
          if (alive.expired()) return;
          auto it = cols_.find(key);
          if (it == cols_.end() || it->second.gen != gen) return;
          Column& c = it->second;
          c.inflight = false;
          for (int ty : c.tys) ren_->removeLod(tileKey(level, tx, ty, tz));
          c.tys.clear();
          c.light.clear();
          const float s = (float)(1 << level);
          bool room = true;
          for (auto& m : *meshes) {
            vec3 origin((float)((double)tx * LOD_N * s), (float)((double)m->tile.y * LOD_N * s), (float)((double)tz * LOD_N * s));
            if (!ren_->uploadLod(tileKey(level, tx, m->tile.y, tz), *m, origin, s)) { room = false; break; }
            c.tys.push_back(m->tile.y);
            c.light.push_back(m);
          }
          if (!room) {
            // No room on the GPU for all of its tiles. A column that showed only some of them would count as made
            // and hide the coarser level behind it: a hole where the missing tile is. So none of them is shown,
            // the coarser level goes on covering the place, and the column is made again later (room comes back
            // as the camera moves on), waiting longer each time
            for (int ty : c.tys) ren_->removeLod(tileKey(level, tx, ty, tz));
            c.tys.clear();
            c.light.clear();
            c.occ.reset();
            c.ready = false;
            c.fails = std::min(c.fails + 1, 5);
            c.retryAt = nowSeconds() + 4.0 * (1 << c.fails);  // 8 s, 16 s ... 2 minutes
            c.needTexels = 0;
            for (auto& m : *meshes) c.needTexels += ((int)m->faces.size() + LightAtlas::W - 1) / LightAtlas::W * LightAtlas::W;
            return;
          }
          for (auto& m : c.light)
            for (auto& q : m->quads) std::vector<QuadInst>().swap(q);  // on the GPU now
          c.fails = 0;
          c.retryAt = 0;
          c.needTexels = 0;
          c.occ = occ;
          c.sunDir = sunDir;
          c.sunUp = sunUp;
          c.hmin = hmin;
          c.hmax = hmax;
          c.ready = true;
          genMsSum_ += ms;
          genCount_++;
        });
      },
      prio);
}

void LodManager::startRelight(Column& c, const SkyState& sky) {
  if (!c.occ || c.light.empty()) {
    c.sunDir = sky.sunDir;
    return;
  }
  c.relighting = true;
  relights_++;
  inflight_++;
  const vec3 sunDir = sky.sunDir;
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  const int level = c.level, tx = c.tx, tz = c.tz;
  const uint32_t gen = c.gen;
  const uint64_t key = colKey(level, tx, tz);
  auto occ = c.occ;
  auto lights = c.light;
  std::weak_ptr<int> alive = alive_;
  g_jobs.submit(
      [this, occ, lights, level, tx, tz, sunDir, sunUp, gen, key, alive]() {
        auto res = std::make_shared<std::vector<std::vector<uint16_t>>>();
        if (!alive.expired())
          for (auto& m : lights) {
            LodMesh tmp;
            tmp.faces = m->faces;
            tmp.light = m->light;
            lightLodTile(*occ, level, m->tile.y, sunDir, sunUp, tmp, true);
            res->push_back(std::move(tmp.light));
          }
        g_jobs.postMain([this, res, level, tx, tz, sunDir, sunUp, gen, key, alive]() {
          inflight_--;
          if (alive.expired()) return;
          relights_--;
          auto it = cols_.find(key);
          if (it == cols_.end() || it->second.gen != gen) return;
          Column& c = it->second;
          c.relighting = false;
          if (res->size() != c.light.size()) return;
          for (size_t i = 0; i < res->size(); i++) {
            c.light[i]->light = (*res)[i];
            ren_->updateLodLight(tileKey(level, tx, c.tys[i], tz), (*res)[i]);
          }
          c.sunDir = sunDir;
          c.sunUp = sunUp;
        });
      },
      150);
}

void LodManager::update(const Camera& cam, const SkyState& sky, bool enabled, int detail, float reachVoxels, float nearVoxels) {
  if (!enabled || !w_) {
    if (enabled_) clearAll();
    enabled_ = false;
    vis_.clear();
    return;
  }
  if (detail != detail_) {
    clearAll();
    detail_ = detail;
  }
  enabled_ = true;
  reach_ = reachVoxels;
  near_ = nearVoxels;
  kmax_ = 1;
  while (kmax_ < 14 && levelRadius(detail, kmax_, nearVoxels) < reachVoxels) kmax_++;
  const double now = nowSeconds();
  const vec3 p = cam.pos;

  // edited chunks: the tiles over them are made again once the editing has paused
  for (ivec3 c : w_->takeModifiedQueue())
    for (int k = 1; k <= std::min(kmax_, 5); k++) {
      int T = LOD_N << k;
      auto it = cols_.find(colKey(k, floordiv(c.x * CS, T), floordiv(c.z * CS, T)));
      if (it != cols_.end()) it->second.dirtySince = now;
    }

  // the columns each level wants: within its radius (in 3D, to the heights the column spans)
  wanted_.clear();
  for (int k = 1; k <= kmax_; k++) {
    const float R = levelRadius(detail, k, nearVoxels), keep = R * 1.3f;
    const int T = LOD_N << k;
    int x0 = (int)std::floor((p.x - keep) / T), x1 = (int)std::floor((p.x + keep) / T);
    int z0 = (int)std::floor((p.z - keep) / T), z1 = (int)std::floor((p.z + keep) / T);
    for (int tz = z0; tz <= z1; tz++)
      for (int tx = x0; tx <= x1; tx++) {
        float dx = std::max({0.0f, tx * (float)T - p.x, p.x - (tx + 1) * (float)T});
        float dz = std::max({0.0f, tz * (float)T - p.z, p.z - (tz + 1) * (float)T});
        float dxz = std::sqrt(dx * dx + dz * dz);
        if (dxz > keep) continue;
        uint64_t key = colKey(k, tx, tz);
        auto it = cols_.find(key);
        float hmin, hmax;
        if (it != cols_.end() && it->second.ready) { hmin = it->second.hmin; hmax = it->second.hmax; }
        else { float h = estimateHeight(k, tx, tz); hmin = h - T * 0.5f; hmax = h + T * 0.5f; }
        float dy = std::max({0.0f, hmin - p.y, p.y - hmax});
        float d = std::sqrt(dxz * dxz + dy * dy);
        if (d > keep) continue;
        if (it == cols_.end()) {
          if (d > R) continue;
          Column c;
          c.level = k; c.tx = tx; c.tz = tz;
          c.hmin = hmin; c.hmax = hmax;
          it = cols_.emplace(key, c).first;
        }
        Column& c = it->second;
        c.lastWanted = now;
        // (a column that found no room for its tiles waits, and for the room it needs: making it costs a job)
        if (!c.ready && !c.inflight && d <= R && now >= c.retryAt && (c.needTexels == 0 || ren_->lodLight.freeTexels() >= c.needTexels))
          wanted_.push_back({(kmax_ - k) * 64 + (int)(d * 8 / T), key});
      }
  }
  // start jobs: coarse levels first (they cover everything), then finer, nearest first
  std::sort(wanted_.begin(), wanted_.end());
  const int maxJobs = std::max(1, g_jobs.threadCount() / 2);
  for (auto& wk : wanted_) {
    if (inflight_.load() - relights_ >= maxJobs) break;
    auto it = cols_.find(wk.second);
    if (it != cols_.end()) startJob(it->second, sky, 40 + wk.first);
  }
  // made again after edits; re-lit when the sun has moved; dropped when no longer wanted and covered from above
  const bool sunUp = sky.sunColor.x + sky.sunColor.y + sky.sunColor.z > 0.01f;
  static float relightCos[16];
  if (relightCos[0] == 0)
    for (int k = 0; k < 16; k++) relightCos[k] = std::cos(std::min(6.0f, 1.5f * (1.0f + 0.5f * std::max(0, k - 2))) * 3.14159265f / 180.0f);
  std::vector<uint64_t> drop;
  for (auto& kv : cols_) {
    Column& c = kv.second;
    if (c.inflight || c.relighting) continue;
    if (now - c.lastWanted > 0.5) {
      if (c.level >= kmax_ || columnReady(c.level + 1, floordiv(c.tx, 2), floordiv(c.tz, 2))) drop.push_back(kv.first);
      continue;
    }
    if (!c.ready) continue;
    if (c.dirtySince > 0 && now - c.dirtySince > 3.0 && inflight_.load() - relights_ < maxJobs) {
      c.dirtySince = 0;
      startJob(c, sky, 30);
      continue;
    }
    // re-lit when the sun has moved 1.5 degrees (near levels) to 6 (far levels, where shadows are a cell or two)
    if (relights_ < 2 && (dot(c.sunDir, sky.sunDir) < relightCos[std::min(c.level, 15)] || c.sunUp != sunUp)) startRelight(c, sky);
  }
  for (uint64_t k : drop) dropColumn(k);

  // what is drawn: each eighth of a tile unless something finer covers it
  vis_.clear();
  maskOf_.clear();
  size_t gpu = 0, cpu = 0;
  int tiles = 0, stalled = 0;
  struct Drawn { const LodGPU* g; int level, tx, ty, tz; uint8_t mask; };
  static std::vector<Drawn> drawn;
  drawn.clear();
  for (auto& kv : cols_) {
    const Column& c = kv.second;
    if (!c.ready) {
      stalled += c.fails > 0 && !c.inflight;
      continue;
    }
    if (c.occ) cpu += c.occ->bytes();
    for (size_t i = 0; i < c.tys.size(); i++) {
      int ty = c.tys[i];
      uint64_t key = tileKey(c.level, c.tx, ty, c.tz);
      const LodGPU* g = ren_->lod(key);
      if (!g) continue;
      tiles++;
      gpu += (size_t)g->quadCount * sizeof(QuadInst) + (size_t)g->lightCount * 2;
      cpu += c.light[i]->faces.size() * 6;
      uint8_t mask = 0;
      for (int o = 0; o < 8; o++) {
        int ox = o & 1, oy = (o >> 1) & 1, oz = (o >> 2) & 1;
        bool covered = c.level == 1 ? view_->groupComplete(ivec3(2 * c.tx + ox, 2 * ty + oy, 2 * c.tz + oz))
                                    : columnReady(c.level - 1, 2 * c.tx + ox, 2 * c.tz + oz);
        if (!covered) mask |= (uint8_t)(1u << o);
      }
      maskOf_[key] = mask;
      if (mask) drawn.push_back({g, c.level, c.tx, ty, c.tz, mask});
    }
  }
  // seam faces show only where the terrain across them is drawn at another level (finer ground may be lower,
  // coarser ground too): across an eighth's side lies another eighth of this tile or one of the next tile
  for (const Drawn& d : drawn) {
    Vis v;
    v.g = d.g;
    v.mask = d.mask;
    for (int o = 0; o < 8; o++) {
      v.seams[o] = 0;
      if (!((d.mask >> o) & 1)) continue;
      for (int f = 0; f < 6; f++) {
        const int axis = f >> 1, bit = 1 << axis;
        const bool positive = (f & 1) == 0, upper = (o & bit) != 0;
        uint8_t across;
        if (positive != upper) across = (uint8_t)((d.mask >> (o ^ bit)) & 1);  // inside this tile
        else {
          ivec3 t(d.tx, d.ty, d.tz);
          (&t.x)[axis] += positive ? 1 : -1;
          auto it = maskOf_.find(tileKey(d.level, t.x, t.y, t.z));
          across = it == maskOf_.end() ? 0 : (uint8_t)((it->second >> (o ^ bit)) & 1);
        }
        if (!across) v.seams[o] |= (uint8_t)(1u << f);
      }
    }
    vis_.push_back(v);
  }
  stats_.columns = (int)cols_.size();
  stats_.tiles = tiles;
  stats_.jobs = inflight_.load();
  stats_.queued = (int)wanted_.size();
  stats_.stalled = stalled;
  stats_.levels = kmax_;
  stats_.gpuBytes = gpu;
  stats_.cpuBytes = cpu;
  stats_.genMs = genCount_ ? genMsSum_ / genCount_ : 0;
}

bool LodManager::chunkVisible(ivec3 c) const {
  if (!enabled_) return true;
  if (view_->groupComplete(ivec3(c.x >> 1, c.y >> 1, c.z >> 1))) return true;
  // no level-1 tile there yet: better the chunk than a hole
  return !columnReady(1, floordiv(c.x, 4), floordiv(c.z, 4));
}

void LodManager::drawLists(const Camera& nearCam, const Camera* farCam, float fogEnd, std::vector<LodDraw>& far,
                           std::vector<LodDraw>& near) const {
  far.clear();
  near.clear();
  const vec3 f = nearCam.forward();
  const float split = nearCam.zfar;
  int drawn = 0;
  for (const Vis& v : vis_) {
    vec3 mn = v.g->bmin - nearCam.pos, mx = v.g->bmax - nearCam.pos;
    // distance to the box (fog) and its extent along the view (which half of the depth split draws it)
    vec3 q(std::max({mn.x, -mx.x, 0.0f}), std::max({mn.y, -mx.y, 0.0f}), std::max({mn.z, -mx.z, 0.0f}));
    float dmin = length(q);
    if (dmin > fogEnd) continue;
    float zmin = 1e30f, zmax = -1e30f;
    for (int k = 0; k < 8; k++) {
      vec3 c((k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z);
      float z = dot(c, f);
      zmin = std::min(zmin, z);
      zmax = std::max(zmax, z);
    }
    bool inFar = farCam && zmax > farCam->znear && farCam->frustum.boxVisible(mn, mx);
    bool inNear = zmin < split && nearCam.frustum.boxVisible(mn, mx);
    if (!inFar && !inNear) continue;
    // per eighth, the face directions that can face the camera (a +x face at x = X shows when the camera's x > X)
    LodDraw d;
    d.g = v.g;
    d.octMask = v.mask;
    d.dist = dmin;
    const float half = LOD_N / 2 * v.g->scale;
    for (int o = 0; o < 8; o++) {
      d.seams[o] = v.seams[o];
      d.faces[o] = 0;
      if (!((v.mask >> o) & 1)) continue;
      vec3 lo = v.g->origin + vec3((o & 1) * half, ((o >> 1) & 1) * half, ((o >> 2) & 1) * half);
      vec3 hi = lo + vec3(half, half, half);
      lo = vec3(std::max(lo.x, v.g->bmin.x), std::max(lo.y, v.g->bmin.y), std::max(lo.z, v.g->bmin.z));
      hi = vec3(std::min(hi.x, v.g->bmax.x), std::min(hi.y, v.g->bmax.y), std::min(hi.z, v.g->bmax.z));
      const vec3 c = nearCam.pos;
      d.faces[o] = (uint8_t)((c.x > lo.x ? 1 : 0) | (c.x < hi.x ? 2 : 0) | (c.y > lo.y ? 4 : 0) | (c.y < hi.y ? 8 : 0) |
                             (c.z > lo.z ? 16 : 0) | (c.z < hi.z ? 32 : 0));
    }
    if (inFar) far.push_back(d);
    if (inNear) near.push_back(d);
    drawn++;
  }
  auto byDist = [](const LodDraw& a, const LodDraw& b) { return a.dist < b.dist; };
  std::sort(far.begin(), far.end(), byDist);
  std::sort(near.begin(), near.end(), byDist);
  const_cast<LodStats&>(stats_).drawn = drawn;
}
