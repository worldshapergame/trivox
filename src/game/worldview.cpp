#include "game/worldview.h"
#include <thread>
#include <chrono>
#include <algorithm>
#include "core/jobs.h"
#include "core/util.h"

void WorldView::init(World* w, Renderer* r, Lighting* l, Bodies* b, Occlusion* occ) {
  w_ = w;
  occ_ = occ;
  ren_ = r;
  light_ = l;
  bodies_ = b;
  alive_ = std::make_shared<int>(1);
  b->onShapeChanged = [this](Body& body) { meshBody(body); };
  b->onRemoved = [this](Body& body) {
    for (uint64_t k : body.partKeys) {
      ren_->removePart(k);
      light_->onPartRemoved(k);
    }
    body.partKeys.clear();
    light_->onRegionChanged(body.mn(), body.mx());  // its shadow is gone
  };
  b->onMoved = [this](Body& body) {
    ivec3 np = body.parts();
    for (uint64_t k : body.partKeys) {
      int idx = (int)(k & 0xffffffffu);
      ivec3 part(idx % np.x, idx / (np.x * np.z), (idx / np.x) % np.z);
      ren_->setPartOrigin(k, body.pos + (part * CS).f());
    }
  };
  b->onRest = [this](Body& body) {
    ivec3 np = body.parts();
    for (uint64_t k : body.partKeys) {
      int idx = (int)(k & 0xffffffffu);
      ivec3 part(idx % np.x, idx / (np.x * np.z), (idx / np.x) % np.z);
      light_->onPartMoved(k, body.pos + (part * CS).f());
    }
    light_->onRegionChanged(body.mn(), body.mx());  // shadow at its new place
  };
  b->onBulkEdit = [this](const std::vector<std::pair<ivec3, uint32_t>>&, const std::vector<ivec3>& chunks) {
    for (ivec3 c : chunks) light_->onBlockChanged(c * CS + ivec3(CS / 2, CS / 2, CS / 2));
  };
}

void WorldView::shutdown() {
  alive_ = std::make_shared<int>(1);
  double t0 = nowSeconds();
  while (inflight_.load() > 0 && nowSeconds() - t0 < 5) {
    g_jobs.runInline(0.005);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::vector<ivec3> all;
  for (auto& kv : ren_->chunks()) all.push_back(kv.first);
  for (ivec3 c : all) {
    ren_->removeChunk(c);
    light_->onChunkRemoved(c);
  }
  occ_->clear();
  pending_.clear();
  meshed_.clear();
  groupCount_.clear();
}

void WorldView::meshBody(Body& b) {
  uint32_t id = b.id, ver = b.meshVersion;
  std::shared_ptr<const BodyShape> shape = b.shape;
  const Registry* reg = &w_->reg();
  std::weak_ptr<int> alive = alive_;
  inflight_++;
  g_jobs.submit(
      [this, id, ver, shape, reg, alive]() {
        ivec3 np((shape->size.x + CS - 1) / CS, (shape->size.y + CS - 1) / CS, (shape->size.z + CS - 1) / CS);
        auto parts = std::make_shared<std::vector<std::pair<int, MeshData>>>();
        for (int py = 0; py < np.y; py++)
          for (int pz = 0; pz < np.z; pz++)
            for (int px = 0; px < np.x; px++) {
              MeshData md;
              Bodies::meshPart(*reg, *shape, ivec3(px, py, pz), md);
              if (md.empty()) continue;
              parts->push_back({(py * np.z + pz) * np.x + px, std::move(md)});
            }
        g_jobs.postMain([this, id, ver, parts, np, alive]() {
          inflight_--;
          if (alive.expired()) return;
          Body* b = bodies_->find(id);
          if (!b || b->meshVersion != ver) return;
          for (uint64_t k : b->partKeys) {
            ren_->removePart(k);
            light_->onPartRemoved(k);
          }
          b->partKeys.clear();
          for (auto& pm : *parts) {
            int idx = pm.first;
            ivec3 part(idx % np.x, idx / (np.x * np.z), (idx / np.x) % np.z);
            uint64_t key = Bodies::partKey(id, idx);
            vec3 origin = b->pos + (part * CS).f();
            int lb = ren_->uploadPart(key, pm.second, (b->texel + part * CS) * 16, origin);
            light_->onPartMeshed(key, pm.second, lb, origin);
            b->partKeys.push_back(key);
          }
          b->meshedVersion = ver;
        });
      },
      20);
}

void WorldView::dropChunk(ivec3 c) {
  ren_->removeChunk(c);
  light_->onChunkRemoved(c);
  occ_->erase(c);
  pending_.erase(c);
  if (meshed_.erase(c)) {
    ivec3 g(c.x >> 1, c.y >> 1, c.z >> 1);
    auto it = groupCount_.find(g);
    if (it != groupCount_.end() && --it->second <= 0) groupCount_.erase(it);
  }
}

void WorldView::update(vec3 cam, int radius) {
  ivec3 pc(ifloor(cam.x) >> CS_BITS, ifloor(cam.y) >> CS_BITS, ifloor(cam.z) >> CS_BITS);
  // chunks the world dropped: their meshes and light go too
  for (ivec3 c : w_->takeUnloaded()) dropChunk(c);
  // chunks flagged for meshing since the last frame (only those are looked at, not every loaded chunk)
  for (ivec3 c : w_->takeMeshDirty()) pending_.insert(c);
  int maxInflight = std::max(2, g_jobs.threadCount() * 2);
  if (inflight_.load() < maxInflight && !pending_.empty()) {
    struct Cand { World::ChunkPtr c; int d; };
    std::vector<Cand> cands;
    for (auto it = pending_.begin(); it != pending_.end();) {
      World::ChunkPtr ch = w_->chunk(*it);
      if (!ch || !ch->needsMesh.load()) { it = pending_.erase(it); continue; }
      if (ch->meshQueued.load() || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) { ++it; continue; }
      ivec3 d = ch->pos - pc;
      if (d.x * d.x + d.z * d.z > (radius + 1) * (radius + 1)) { ++it; continue; }  // until the player comes closer
      // a neighbour still missing: dropped here, flagged again when that neighbour is generated
      if (!w_->neighborsReady(ch->pos)) { it = pending_.erase(it); continue; }
      cands.push_back({ch, d.x * d.x + d.y * d.y * 2 + d.z * d.z});
      ++it;
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    const Registry* reg = &w_->reg();
    World* w = w_;
    std::weak_ptr<int> alive = alive_;
    for (auto& c : cands) {
      if (inflight_.load() >= maxInflight) break;
      World::ChunkPtr ch = c.c;
      ch->needsMesh = false;
      ch->meshQueued = true;
      pending_.erase(ch->pos);
      inflight_++;
      g_jobs.submit(
          [this, ch, reg, w, alive]() {
            auto md = std::make_shared<MeshData>();
            {
              std::vector<uint32_t> cells((size_t)PAD * PAD * PAD);
              uint32_t ver = ch->version.load();
              w->snapshot(ch->pos, cells.data());
              meshChunk(*reg, cells.data(), *md);
              md->conn = chunkConnectivity(*reg, cells.data());
              md->cpos = ch->pos;
              md->version = ver;
            }
            g_jobs.postMain([this, ch, md, alive]() {
              inflight_--;
              ch->meshQueued = false;
              if (alive.expired()) return;
              if (!w_->chunk(ch->pos)) return;  // unloaded meanwhile
              if (ch->needsMesh.load()) pending_.insert(ch->pos);  // edited while it was meshed
              ch->meshedVersion = md->version;
              occ_->set(md->cpos, md->conn);
              int lb = ren_->uploadChunk(*md);
              if (md->empty()) light_->onChunkRemoved(md->cpos);
              else light_->onChunkMeshed(*md, lb);
              if (meshed_.insert(md->cpos).second) groupCount_[ivec3(md->cpos.x >> 1, md->cpos.y >> 1, md->cpos.z >> 1)]++;
            });
          },
          15 + c.d);
    }
  }
}
