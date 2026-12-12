#include "world/world.h"
#include "core/jobs.h"
#include "core/util.h"
#include "mesh/mesher.h"
#include <algorithm>
#include <climits>
#include <thread>
#include <cmath>

// ------------------------------------------------------------------ ChunkStore
static ivec3 regionOf(ivec3 c) { return {c.x >> 3, c.y >> 3, c.z >> 3}; }
static uint32_t regionLocal(ivec3 c) { return (uint32_t)((c.x & 7) | ((c.y & 7) << 3) | ((c.z & 7) << 6)); }

void ChunkStore::open(const std::string& dir) {
  std::lock_guard<std::mutex> l(mu_);
  dir_ = dir;
  regions_.clear();
  if (!dir_.empty()) makeDirs(pathJoin(dir_, "regions"));
}
ChunkStore::Region& ChunkStore::region(ivec3 r) {
  Region& rg = regions_[r];
  if (!rg.loaded) {
    rg.loaded = true;
    std::vector<uint8_t> buf;
    std::string path = pathJoin(pathJoin(dir_, "regions"), strFormat("r.%d.%d.%d.bin", r.x, r.y, r.z));
    if (readFile(path, buf) && buf.size() >= 8) {
      ByteReader br(buf);
      uint32_t magic = br.u32();
      uint32_t n = br.u32();
      if (magic == 0x52565254) {
        for (uint32_t i = 0; i < n && !br.err; i++) {
          uint32_t key = br.u16();
          rg.chunks[key] = br.blob();
        }
      }
    }
  }
  return rg;
}
bool ChunkStore::load(ivec3 c, std::vector<uint8_t>& out) {
  if (dir_.empty()) return false;
  std::lock_guard<std::mutex> l(mu_);
  Region& rg = region(regionOf(c));
  auto it = rg.chunks.find(regionLocal(c));
  if (it == rg.chunks.end()) return false;
  out = it->second;
  return true;
}
void ChunkStore::put(ivec3 c, std::vector<uint8_t> data) {
  if (dir_.empty()) return;
  std::lock_guard<std::mutex> l(mu_);
  Region& rg = region(regionOf(c));
  rg.chunks[regionLocal(c)] = std::move(data);
  rg.dirty = true;
}
void ChunkStore::flush() {
  if (dir_.empty()) return;
  std::lock_guard<std::mutex> l(mu_);
  for (auto& kv : regions_) {
    if (!kv.second.dirty) continue;
    ByteWriter w;
    w.u32(0x52565254);
    w.u32((uint32_t)kv.second.chunks.size());
    for (auto& c : kv.second.chunks) { w.u16((uint16_t)c.first); w.blob(c.second); }
    std::string path = pathJoin(pathJoin(dir_, "regions"), strFormat("r.%d.%d.%d.bin", kv.first.x, kv.first.y, kv.first.z));
    writeFile(path, w.buf.data(), w.buf.size());
    kv.second.dirty = false;
  }
}
std::vector<ivec3> ChunkStore::allChunks() {
  std::vector<ivec3> r;
  if (dir_.empty()) return r;
  std::lock_guard<std::mutex> l(mu_);
  for (auto& f : listDir(pathJoin(dir_, "regions"))) {
    int rx, ry, rz;
    if (sscanf(f.c_str(), "r.%d.%d.%d.bin", &rx, &ry, &rz) != 3) continue;
    Region& rg = region({rx, ry, rz});
    for (auto& c : rg.chunks) {
      uint32_t k = c.first;
      r.push_back({rx * 8 + (int)(k & 7), ry * 8 + (int)((k >> 3) & 7), rz * 8 + (int)((k >> 6) & 7)});
    }
  }
  return r;
}

// ------------------------------------------------------------------ World
World::~World() {
  shutting_ = true;  // queued generation jobs return at once
  while (genPending_.load() > 0) {
    g_jobs.runInline(0.01);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

void World::init(const GenParams& params, const std::string& saveDir) {
  gen_.init(params, reg_);
  store_.open(saveDir);
  {
    std::lock_guard<std::mutex> l(modMu_);
    modified_.clear();
    modQueue_.clear();
    for (ivec3 c : store_.allChunks()) modified_.insert(c);
  }
  texNameTable.clear();
  modelNameTable.clear();
  for (int i = 0; i < reg_.textureCount(); i++) texNameTable.push_back(reg_.tex(i).name);
  for (int i = 0; i < reg_.modelCount(); i++) modelNameTable.push_back(reg_.model(i).name);
  setNameTables(texNameTable, modelNameTable);
}

void World::setNameTables(const std::vector<std::string>& tex, const std::vector<std::string>& models) {
  // file tables keep their order (old saves stay readable); names new to this world are appended
  texNameTable = tex;
  modelNameTable = models;
  for (int i = 0; i < reg_.textureCount(); i++)
    if (std::find(texNameTable.begin(), texNameTable.end(), reg_.tex(i).name) == texNameTable.end()) texNameTable.push_back(reg_.tex(i).name);
  for (int i = 0; i < reg_.modelCount(); i++)
    if (std::find(modelNameTable.begin(), modelNameTable.end(), reg_.model(i).name) == modelNameTable.end()) modelNameTable.push_back(reg_.model(i).name);
  texRemap.assign(texNameTable.size(), 0);
  modelRemap.assign(modelNameTable.size(), 0);
  texToFile.assign((size_t)reg_.textureCount(), 0);
  int fallbackTex = std::max(0, reg_.textureId("stone"));
  for (size_t i = 0; i < texNameTable.size(); i++) {
    int id = reg_.textureId(texNameTable[i]);
    texRemap[i] = id < 0 ? fallbackTex : id;
    if (id >= 0) texToFile[(size_t)id] = (int)i;
  }
  modelExpand.assign(modelNameTable.size(), {});
  modelToFile.assign(ModelStore::MAX + 1, -1);  // (models made later have none: their name goes with them, see writeLayer)
  for (size_t i = 0; i < modelNameTable.size(); i++) {
    int id = reg_.modelOrMake(modelNameTable[i]);  // (a family's member is made again: an arch of its span)
    modelRemap[i] = id < 0 ? reg_.modelFull : id;
    if (id >= 0) modelToFile[(size_t)id] = (int)i;
    std::pair<int, int> parts[4];
    int n = id < 0 ? retiredModelParts(reg_, modelNameTable[i], parts) : 0;
    for (int k = 0; k < n; k++) modelExpand[i].push_back(parts[k]);
  }
}
int World::fileLayers(uint16_t m, const Layer& in, Layer* out, int room) const {
  if (room <= 0) return 0;
  if (m < modelExpand.size() && !modelExpand[m].empty()) {
    int k = 0;
    for (auto& pr : modelExpand[m]) {
      if (k >= room) break;
      out[k] = in;
      out[k].model = (uint16_t)pr.first;
      out[k].rot = (uint8_t)composeRot(in.rot, pr.second);
      k++;
    }
    return k;
  }
  out[0] = in;
  return 1;
}
uint16_t World::fileTex(int id) const { return (uint16_t)(id >= 0 && (size_t)id < texToFile.size() ? texToFile[(size_t)id] : id); }
uint16_t World::fileModel(int id) const {
  if (modelToFile.empty()) return (uint16_t)id;  // (no name tables: ids as they are)
  return (uint16_t)(id >= 0 && (size_t)id < modelToFile.size() && modelToFile[(size_t)id] >= 0 ? modelToFile[(size_t)id] : 0xFFFF);
}

World::ChunkPtr World::chunk(ivec3 c) const {
  std::shared_lock<std::shared_mutex> l(mapMu_);
  auto it = chunks_.find(c);
  return it == chunks_.end() ? nullptr : it->second;
}
std::vector<World::ChunkPtr> World::loadedChunks() const {
  std::shared_lock<std::shared_mutex> l(mapMu_);
  std::vector<ChunkPtr> r;
  r.reserve(chunks_.size());
  for (auto& kv : chunks_) r.push_back(kv.second);
  return r;
}
size_t World::loadedCount() const { std::shared_lock<std::shared_mutex> l(mapMu_); return chunks_.size(); }

uint32_t World::get(int x, int y, int z) const {
  ivec3 c(x >> CS_BITS, y >> CS_BITS, z >> CS_BITS);
  auto ch = chunk(c);
  if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) return 0;
  std::lock_guard<std::mutex> l(ch->mu);
  return ch->get(x & (CS - 1), y & (CS - 1), z & (CS - 1));
}

bool World::chunkReady(ivec3 c) const {
  auto ch = chunk(c);
  return ch && ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready;
}
bool World::neighborsReady(ivec3 c) const {
  for (int f = 0; f < 6; f++)
    if (!chunkReady(c + DIRS[f])) return false;
  return true;
}
bool World::settledLocked(ivec3 c) const {
  for (int f = 0; f < 6; f++) {
    const ivec3 n = c + DIRS[f];
    auto it = chunks_.find(n);
    if (it != chunks_.end()) {
      if (it->second->stage.load(std::memory_order_acquire) != ChunkStage::Ready) return false;
      continue;
    }
    if (wantSet_.count(n)) return false;  // on its way
    if (DIRS[f].y == 0 && wantCols_.count(colKey(n.x, n.z))) return false;  // its column ends lower or higher
  }
  return true;
}
bool World::neighborsSettled(ivec3 c) const {
  std::shared_lock<std::shared_mutex> l(mapMu_);
  return settledLocked(c);
}
bool World::meshSoon(ivec3 c) const {
  std::shared_lock<std::shared_mutex> l(mapMu_);
  if (meshR_ < 0 || (!wantSet_.count(c) && !chunks_.count(c))) return false;
  const ivec3 d = c - meshCenter_;
  if ((int64_t)d.x * d.x + (int64_t)d.z * d.z > (int64_t)(meshR_ + 1) * (meshR_ + 1)) return false;
  return settledLocked(c);
}

void World::updateColumnTop(ivec3 cpos, int localTop) {
  if (localTop < 0) return;
  uint64_t key = ((uint64_t)(uint32_t)cpos.x << 32) | (uint32_t)cpos.z;
  int y = cpos.y * CS + localTop;
  std::lock_guard<std::mutex> l(colMu_);
  auto it = columnTop_.find(key);
  if (it == columnTop_.end() || it->second < y) columnTop_[key] = y;
}
int World::columnTop(int cx, int cz) const {
  uint64_t key = ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cz;
  std::lock_guard<std::mutex> l(colMu_);
  auto it = columnTop_.find(key);
  return it == columnTop_.end() ? INT_MIN : it->second;
}

bool World::set(int x, int y, int z, uint32_t s, int flags) {
  ivec3 c(x >> CS_BITS, y >> CS_BITS, z >> CS_BITS);
  auto ch = chunk(c);
  if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) return false;
  int lx = x & (CS - 1), ly = y & (CS - 1), lz = z & (CS - 1);
  int i = cidx(lx, ly, lz);
  uint32_t old;
  {
    std::lock_guard<std::mutex> l(ch->mu);
    old = ch->blocks.get(i);
    if (old == s) return false;
    ch->blocks.set(i, s);
    if (ch->blocks.palette().size() > 96) {
      // compact palette occasionally
      std::vector<uint32_t> tmp(CS3);
      ch->blocks.decode(tmp.data());
      ch->blocks.encode(tmp.data());
    }
    const BlockState& ns = reg_.state(s);
    ch->setOcc(i, ns.flags);
    auto& em = ch->emitters;
    em.erase(std::remove(em.begin(), em.end(), (uint16_t)i), em.end());
    if (ns.flags & SF_EMISSIVE) em.push_back((uint16_t)i);
    ch->modified = true;
    ch->dirtySave = true;
    ch->version++;
    markMesh(*ch);
  }
  markModified(c);
  if (reg_.state(s).flags & (SF_SOLID_LIGHT | SF_TINT)) updateColumnTop(c, ly);
  noteChanged(c);
  // neighbours on borders need remeshing
  auto touch = [&](ivec3 nc) { auto n = chunk(nc); if (n) markMesh(*n); };
  if (lx == 0) touch(c + ivec3(-1, 0, 0));
  if (lx == CS - 1) touch(c + ivec3(1, 0, 0));
  if (ly == 0) touch(c + ivec3(0, -1, 0));
  if (ly == CS - 1) touch(c + ivec3(0, 1, 0));
  if (lz == 0) touch(c + ivec3(0, 0, -1));
  if (lz == CS - 1) touch(c + ivec3(0, 0, 1));
  // connected textures: faces as far as this block's (or the old one's) connections reach see it, a whole square of
  // logs (see meshChunk), or the cells around it (a pane's frame, a grassy slope: on a chunk's edge or corner)
  auto reach = [&](uint32_t st) {
    const BlockState& b = reg_.state(st);
    return !(b.flags & SF_CONNECT) ? 0 : b.connect == CONNECT_TRUNK ? TRUNK_MAX : 1;
  };
  if (int r = std::max(reach(old), reach(s))) {
    for (int cy = (y - r) >> CS_BITS; cy <= (y + r) >> CS_BITS; cy++)
      for (int cz = (z - r) >> CS_BITS; cz <= (z + r) >> CS_BITS; cz++)
        for (int cx = (x - r) >> CS_BITS; cx <= (x + r) >> CS_BITS; cx++)
          if (ivec3(cx, cy, cz) != c) touch(ivec3(cx, cy, cz));
  }
  if ((flags & SET_NOTIFY) && onChange) onChange({x, y, z}, old, s, flags);
  return true;
}

// A layer in files and messages: model (0xFFFF: a model not in the name table, made since, then its name),
// textures, orientation (bit 7: a transform follows), mix (bit 7: paints follow) and its settings, then the
// transform itself if any (its fields, never its session id; size's high bits beside the mirror), then the paints on
// texture A and B if any (colour, mode and amount: 5 bytes each, never their session ids)
void World::writeLayer(ByteWriter& w, const Layer& L) const {
  const uint16_t fm = fileModel(L.model);
  w.u16(fm);
  if (fm == 0xFFFF) w.str(reg_.model(L.model).name);
  w.u16(fileTex(L.texA)); w.u16(fileTex(L.texB));
  w.u8((uint8_t)(L.rot | (L.xf ? 0x80 : 0))); w.u8((uint8_t)(L.mix | (L.painted() ? 0x80 : 0)));
  w.bytes(L.p, 4);
  if (L.xf) {
    const Xform& x = reg_.xform(L.xf);
    for (int i = 0; i < 4; i++) w.u16((uint16_t)x.q[i]);
    w.u8(x.mirror); w.u8(x.size);
    for (int i = 0; i < 3; i++) w.u8((uint8_t)x.off[i]);
    for (int i = 0; i < 3; i++) w.u8((uint8_t)x.piece[i]);
  }
  if (L.painted()) {
    for (uint16_t id : {L.paintA, L.paintB}) {
      const Paint& p = reg_.paint(id);  // (0: none, which reads back as none)
      w.u8(p.r); w.u8(p.g); w.u8(p.b); w.u8(id ? p.mode : (uint8_t)PAINT_NONE); w.u8(p.amount);
    }
  }
}
void World::readLayer(ByteReader& r, Layer& L, uint16_t& fileModelId, bool lenient) const {
  uint16_t m = r.u16();
  int made = -1;
  if (m == 0xFFFF) {
    made = const_cast<Registry&>(reg_).modelOrMake(r.str());
    if (made < 0) made = reg_.modelFull;
  }
  uint16_t ta = r.u16(), tb = r.u16();
  fileModelId = m;
  if (made >= 0) {
    L.model = (uint16_t)made;
    L.texA = (uint16_t)(ta < texRemap.size() ? texRemap[ta] : (texRemap.empty() && ta < (uint16_t)reg_.textureCount() ? ta : 0));
    L.texB = (uint16_t)(tb < texRemap.size() ? texRemap[tb] : (texRemap.empty() && tb < (uint16_t)reg_.textureCount() ? tb : 0));
  } else if (lenient) {
    L.model = (uint16_t)(m < modelRemap.size() ? modelRemap[m] : (m < (uint16_t)reg_.modelCount() && modelRemap.empty() ? m : reg_.modelFull));
    L.texA = (uint16_t)(ta < texRemap.size() ? texRemap[ta] : (texRemap.empty() && ta < (uint16_t)reg_.textureCount() ? ta : 0));
    L.texB = (uint16_t)(tb < texRemap.size() ? texRemap[tb] : (texRemap.empty() && tb < (uint16_t)reg_.textureCount() ? tb : 0));
  } else {
    L.model = (uint16_t)(m < modelRemap.size() ? modelRemap[m] : reg_.modelFull);
    L.texA = (uint16_t)(ta < texRemap.size() ? texRemap[ta] : 0);
    L.texB = (uint16_t)(tb < texRemap.size() ? texRemap[tb] : 0);
  }
  uint8_t rot = r.u8(), mix = r.u8();
  L.rot = (uint8_t)((rot & 0x7f) % 24); L.mix = (uint8_t)(mix & 0x7f);
  r.bytes(L.p, 4);
  L.xf = 0;
  if (rot & 0x80) {
    Xform x;
    for (int i = 0; i < 4; i++) x.q[i] = (int16_t)r.u16();
    x.mirror = r.u8(); x.size = r.u8(); x.setSz(x.sz());  // (kept in 1..MAX_XFORM_SIZE)
    for (int i = 0; i < 3; i++) x.off[i] = (int8_t)r.u8();
    for (int i = 0; i < 3; i++) x.piece[i] = (int8_t)r.u8();
    L.xf = const_cast<Registry&>(reg_).internXform(x);
  }
  L.paintA = L.paintB = 0;
  if (mix & 0x80) {
    uint16_t ids[2];
    for (uint16_t& id : ids) {
      Paint p;
      p.r = r.u8(); p.g = r.u8(); p.b = r.u8(); p.mode = r.u8(); p.amount = r.u8();
      id = const_cast<Registry&>(reg_).internPaint(p);  // (a mode this build does not know is none)
    }
    L.paintA = ids[0];
    L.paintB = ids[1];
  }
}
// A block in files and messages: how many layers (bit 7: static), then each layer
void World::writeState(ByteWriter& w, uint32_t s) const {
  const BlockState& st = reg_.state(s);
  w.u8((uint8_t)(st.n | (st.fixed ? 0x80 : 0)));
  for (int i = 0; i < st.n; i++) writeLayer(w, st.l[i]);
}
uint32_t World::readState(ByteReader& r) const {
  uint8_t nb = r.u8();
  int n = std::min<int>(nb & 0x7f, MAX_LAYERS);
  Layer ls[MAX_LAYERS];
  int k = 0;
  for (int i = 0; i < n; i++) {
    Layer L;
    uint16_t m;
    readLayer(r, L, m, true);
    k += fileLayers(m, L, ls + k, MAX_LAYERS - k);
  }
  if (k == 0) return 0;
  Registry& reg = const_cast<Registry&>(reg_);
  uint32_t s = reg.internLayers(ls, k);
  return (nb & 0x80) ? reg.withFixed(s, true) : s;
}

std::vector<ivec3> World::setBulk(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>* expect,
                                  std::vector<uint8_t>* applied, std::vector<uint32_t>* oldOut) {
  if (applied) applied->assign(edits.size(), 0);
  if (oldOut) {
    oldOut->resize(edits.size());
    for (size_t i = 0; i < edits.size(); i++) (*oldOut)[i] = edits[i].second;
  }
  std::unordered_map<ivec3, std::vector<size_t>, IVec3Hash> by;
  for (size_t i = 0; i < edits.size(); i++) {
    ivec3 p = edits[i].first;
    by[ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS)].push_back(i);
  }
  std::vector<ivec3> touched;
  for (auto& kv : by) {
    auto ch = chunk(kv.first);
    if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) continue;
    int top = -1;
    bool any = false;
    bool border[6] = {false, false, false, false, false, false};
    {
      std::lock_guard<std::mutex> l(ch->mu);
      for (size_t i : kv.second) {
        ivec3 p = edits[i].first;
        uint32_t s = edits[i].second;
        int lx = p.x & (CS - 1), ly = p.y & (CS - 1), lz = p.z & (CS - 1);
        int ci = cidx(lx, ly, lz);
        uint32_t old = ch->blocks.get(ci);
        if (expect && (*expect)[i] != old) {
          if (oldOut) (*oldOut)[i] = old;
          continue;
        }
        if (oldOut) (*oldOut)[i] = old;
        if (old == s) { if (applied) (*applied)[i] = 1; continue; }
        ch->blocks.set(ci, s);
        if (applied) (*applied)[i] = 1;
        const BlockState& ns = reg_.state(s);
        ch->setOcc(ci, ns.flags);
        auto& em = ch->emitters;
        if (reg_.state(old).flags & SF_EMISSIVE) em.erase(std::remove(em.begin(), em.end(), (uint16_t)ci), em.end());
        if (ns.flags & SF_EMISSIVE) em.push_back((uint16_t)ci);
        if (ns.flags & (SF_SOLID_LIGHT | SF_TINT)) top = std::max(top, ly);
        if (lx == 0) border[1] = true;
        if (lx == CS - 1) border[0] = true;
        if (ly == 0) border[3] = true;
        if (ly == CS - 1) border[2] = true;
        if (lz == 0) border[5] = true;
        if (lz == CS - 1) border[4] = true;
        any = true;
      }
      if (any) {
        if (ch->blocks.palette().size() > 96) {
          std::vector<uint32_t> tmp(CS3);
          ch->blocks.decode(tmp.data());
          ch->blocks.encode(tmp.data());
        }
        ch->modified = true;
        ch->dirtySave = true;
        ch->version++;
        markMesh(*ch);
      }
    }
    if (!any) continue;
    markModified(kv.first);
    touched.push_back(kv.first);
    updateColumnTop(kv.first, top);
    noteChanged(kv.first);
    for (int f = 0; f < 6; f++)
      if (border[f]) { auto n = chunk(kv.first + DIRS[f]); if (n) markMesh(*n); }
  }
  return touched;
}

void World::finishChunk(Chunk& c, const uint32_t* cells) {
  std::vector<uint16_t> em;
  int top = -1;
  {
    std::lock_guard<std::mutex> l(c.mu);
    c.blocks.encode(cells);
    c.occ.reset();
    c.occFull.reset();
    c.tint.reset();
    for (int i = 0; i < CS3; i++) {
      uint32_t s = cells[i];
      if (!s) continue;
      const BlockState& st = reg_.state(s);
      if (st.flags & (SF_SOLID_LIGHT | SF_TINT)) { c.setOcc(i, st.flags); top = std::max(top, i >> (2 * CS_BITS)); }
      if (st.flags & SF_EMISSIVE) em.push_back((uint16_t)i);
    }
    c.emitters = std::move(em);
    c.version++;
    markMesh(c);
  }
  updateColumnTop(c.pos, top);
}

void World::generateJob(ChunkPtr c) {
  if (shutting_) { genPending_--; return; }
  std::vector<uint32_t> cells(CS3);
  std::vector<uint8_t> saved;
  bool fromSave = false;
  if (chunkOverride && chunkOverride(c->pos, saved) && deserializeChunk(saved, cells.data())) fromSave = true;
  else if (store_.load(c->pos, saved) && deserializeChunk(saved, cells.data())) fromSave = true;
  std::vector<LooseCheck> loose;
  if (!fromSave) gen_.generate(c->pos, cells.data(), &loose);
  if (!loose.empty()) {
    std::lock_guard<std::mutex> l(looseMu_);
    for (auto& lc : loose) loose_.push_back(std::move(lc));
  }
  finishChunk(*c, cells.data());
  c->modified = fromSave;
  c->stage.store(ChunkStage::Ready, std::memory_order_release);
  noteChanged(c->pos);
  // neighbours may now be meshable / need border updates
  for (int f = 0; f < 6; f++) {
    auto n = chunk(c->pos + DIRS[f]);
    if (n) markMesh(*n);
  }
  genPending_--;
}

std::vector<LooseCheck> World::takeLoose() {
  std::lock_guard<std::mutex> l(looseMu_);
  std::vector<LooseCheck> out;
  out.swap(loose_);
  return out;
}

void World::replaceChunkData(ivec3 cpos, const std::vector<uint8_t>& data) {
  auto c = chunk(cpos);
  if (!c || c->stage.load() != ChunkStage::Ready) return;
  std::vector<uint32_t> cells(CS3);
  if (!deserializeChunk(data, cells.data())) return;
  finishChunk(*c, cells.data());
  c->modified = true;
  markModified(cpos);
  noteChanged(cpos);
  for (int f = 0; f < 6; f++) { auto n = chunk(cpos + DIRS[f]); if (n) markMesh(*n); }
}

void World::update(vec3 center, int radius, int vRadius, const std::vector<vec3>& extra, int extraR) {
  auto chunkOf = [](vec3 p) { return ivec3(ifloor(p.x) >> CS_BITS, ifloor(p.y) >> CS_BITS, ifloor(p.z) >> CS_BITS); };
  ivec3 pc = chunkOf(center);
  std::vector<ivec3> ec;
  for (vec3 e : extra) ec.push_back(chunkOf(e));
  // The wanted chunks only change when a centre chunk or the radius does: build the list (nearest first) then,
  // and unload what is now too far, instead of every frame
  if (pc != wantCenter_ || radius != wantR_ || vRadius != wantVR_ || ec != wantExtra_ || extraR != wantExtraR_ ||
      pinVersion_ != wantPinVersion_) {
    wantPinVersion_ = pinVersion_;
    wantCenter_ = pc;
    wantR_ = radius;
    wantVR_ = vRadius;
    wantExtra_ = ec;
    wantExtraR_ = extraR;
    want_.clear();
    wantCursor_ = 0;
    if (surfaceChunk_.size() > 200000) surfaceChunk_.clear();
    std::unordered_set<ivec3, IVec3Hash> added;
    std::unordered_set<uint64_t> cols;
    auto column = [&](ivec3 c0, int cx, int cz, int vRad) {
      const int dx = cx - c0.x, dz = cz - c0.z, d2 = dx * dx + dz * dz;
      int ylo = c0.y - vRad, yhi = c0.y + vRad;
      // always include the terrain surface of this column (mountains / valleys)
      const uint64_t key = colKey(cx, cz);
      cols.insert(key);
      auto it = surfaceChunk_.find(key);
      if (it == surfaceChunk_.end())
        it = surfaceChunk_.emplace(key, ifloor(gen_.column(cx * CS + CS / 2, cz * CS + CS / 2).height) >> CS_BITS).first;
      int sc = it->second;
      ylo = std::min(ylo, sc - 1);
      yhi = std::max(yhi, sc + 1);
      ylo = std::max(ylo, c0.y - vRad - 4);
      yhi = std::min(yhi, c0.y + vRad + 8);
      for (int cy = ylo; cy <= yhi; cy++) {
        int dy = cy - c0.y;
        ivec3 c(cx, cy, cz);
        if (added.insert(c).second) want_.push_back({c, d2 + dy * dy / 4});
      }
    };
    // Whole groups of 2 x 2 columns, those whose middle lies within rad of the middle of chunk c0 (about as many
    // columns as a circle of that radius holds), and always those that hold the columns right around c0 (what the
    // player touches: a radius under 3 can leave one out). Twice the distance in chunks, across: 4 gx + 1 - 2 c0.x;
    // a group holds a column next to c0's across if that is 3 or less either way.
    auto around = [&](ivec3 c0, int rad, int vRad) {
      const int r2 = 4 * rad * rad;
      for (int gz = (c0.z - rad - 2) >> 1; gz <= (c0.z + rad + 1) >> 1; gz++)
        for (int gx = (c0.x - rad - 2) >> 1; gx <= (c0.x + rad + 1) >> 1; gx++) {
          const int ex = 4 * gx + 1 - 2 * c0.x, ez = 4 * gz + 1 - 2 * c0.z;
          if (ex * ex + ez * ez > r2 && (std::abs(ex) > 3 || std::abs(ez) > 3)) continue;
          for (int k = 0; k < 4; k++) column(c0, 2 * gx + (k & 1), 2 * gz + (k >> 1), vRad);
        }
    };
    for (ivec3 c : pinned_)
      if (added.insert(c).second) want_.push_back({c, -1});
    around(pc, radius, vRadius);
    for (ivec3 c : ec) around(c, extraR, 2);
    std::sort(want_.begin(), want_.end(), [](const Want& a, const Want& b) { return a.d < b.d; });
    // unload far chunks
    std::vector<ivec3> drop, waiting;
    std::unique_lock<std::shared_mutex> l(mapMu_);
    wantSet_.swap(added);
    wantCols_.swap(cols);
    meshCenter_ = pc;
    meshR_ = radius;
    // (no column loaded lies farther than radius + 0.71 from the centre chunk, whole groups by their middle, or 2.83,
    // those right around it)
    int ur = std::max(radius, 1) + 2, er = std::max(extraR, 1) + 2;
    for (auto& kv : chunks_) {
      ivec3 d = kv.first - pc;
      bool far = d.x * d.x + d.z * d.z > ur * ur || d.y < -vRadius - 8 || d.y > vRadius + 12;
      for (size_t i = 0; i < ec.size() && far; i++) {
        ivec3 e = kv.first - ec[i];
        far = e.x * e.x + e.z * e.z > er * er || e.y < -2 - 8 || e.y > 2 + 12;
      }
      if (far && pinnedSet_.count(kv.first)) far = false;
      if (far) {
        if (kv.second->stage.load() != ChunkStage::Ready) continue;
        drop.push_back(kv.first);
      } else if (kv.second->needsMesh.load() && kv.second->stage.load() == ChunkStage::Ready) {
        // a chunk that waited for a neighbour no longer wanted can be meshed now (WorldView dropped it until then)
        waiting.push_back(kv.first);
      }
    }
    if (!waiting.empty()) {
      std::lock_guard<std::mutex> q(queueMu_);
      meshDirty_.insert(waiting.begin(), waiting.end());
    }
    for (auto& c : drop) {
      auto ch = chunks_[c];
      if (ch->dirtySave && store_.enabled()) {
        std::lock_guard<std::mutex> cl(ch->mu);
        store_.put(c, serializeChunk(*ch));
        ch->dirtySave = false;
      }
      chunks_.erase(c);
      noteChanged(c);
    }
    if (!drop.empty()) {
      std::lock_guard<std::mutex> q(queueMu_);
      unloaded_.insert(unloaded_.end(), drop.begin(), drop.end());
      for (ivec3 c : drop) meshDirty_.erase(c);
    }
  }
  int maxPending = std::max(4, g_jobs.threadCount() * 3);
  if (genPending_.load() >= maxPending || wantCursor_ >= want_.size()) return;
  std::unique_lock<std::shared_mutex> l(mapMu_);
  while (wantCursor_ < want_.size() && chunks_.count(want_[wantCursor_].c)) wantCursor_++;
  for (size_t i = wantCursor_; i < want_.size() && genPending_.load() < maxPending; i++) {
    const Want& w = want_[i];
    if (chunks_.count(w.c)) continue;
    auto c = std::make_shared<Chunk>();
    c->pos = w.c;
    c->stage = ChunkStage::Generating;
    c->lastTouched = nowSeconds();
    chunks_[w.c] = c;
    genPending_++;
    g_jobs.submit([this, c] { generateJob(c); }, 10 + w.d);
  }
}

void World::setPinned(const std::vector<ivec3>& chunks) {
  if (chunks == pinned_) return;
  pinned_ = chunks;
  pinnedSet_.clear();
  pinnedSet_.insert(chunks.begin(), chunks.end());
  pinVersion_++;
}

void World::setChangeFeed(bool on) {
  feedOn_ = on;
  if (!on) {
    std::lock_guard<std::mutex> l(feedMu_);
    feed_.clear();
    feed_.shrink_to_fit();
  }
}
std::vector<ivec3> World::takeChanged() {
  std::lock_guard<std::mutex> l(feedMu_);
  std::vector<ivec3> r;
  r.swap(feed_);
  return r;
}

std::vector<ivec3> World::takeUnloaded() {
  std::lock_guard<std::mutex> q(queueMu_);
  std::vector<ivec3> r;
  r.swap(unloaded_);
  return r;
}
void World::markMesh(Chunk& c) {
  c.needsMesh = true;
  std::lock_guard<std::mutex> q(queueMu_);
  meshDirty_.insert(c.pos);
}
std::vector<ivec3> World::takeMeshDirty() {
  std::lock_guard<std::mutex> q(queueMu_);
  std::vector<ivec3> r(meshDirty_.begin(), meshDirty_.end());
  meshDirty_.clear();
  return r;
}

void World::markModified(ivec3 c) {
  std::lock_guard<std::mutex> l(modMu_);
  modified_.insert(c);
  modQueue_.push_back(c);
}
void World::modifiedChunksIn(ivec3 a, ivec3 b, std::vector<ivec3>& out) const {
  std::lock_guard<std::mutex> l(modMu_);
  for (const ivec3& c : modified_)
    if (c.x >= a.x && c.y >= a.y && c.z >= a.z && c.x <= b.x && c.y <= b.y && c.z <= b.z) out.push_back(c);
}
bool World::modifiedCells(ivec3 c, uint32_t* out) {
  if (auto ch = chunk(c)) {
    if (ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready && ch->modified) {
      std::lock_guard<std::mutex> l(ch->mu);
      ch->blocks.decode(out);
      return true;
    }
  }
  std::vector<uint8_t> data;
  return store_.load(c, data) && deserializeChunk(data, out);
}
void World::realCells(ivec3 c, uint32_t* out, const ColumnInfo* cols) {
  bool mod;
  {
    std::lock_guard<std::mutex> l(modMu_);
    mod = modified_.count(c) != 0;
  }
  if (mod && modifiedCells(c, out)) return;
  if (auto ch = chunk(c)) {
    if (ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready) {
      std::lock_guard<std::mutex> l(ch->mu);
      ch->blocks.decode(out);
      return;
    }
  }
  gen_.generate(c, out, nullptr, cols);
}
bool World::chunkBlob(ivec3 c, std::vector<uint8_t>& out) {
  {
    std::lock_guard<std::mutex> l(modMu_);
    if (!modified_.count(c)) return false;
  }
  if (auto ch = chunk(c)) {
    if (ch->stage.load(std::memory_order_acquire) == ChunkStage::Ready && ch->modified) {
      std::lock_guard<std::mutex> l(ch->mu);
      out = serializeChunk(*ch);
      return true;
    }
  }
  return store_.load(c, out);
}
void World::storeChunk(ivec3 c, std::vector<uint8_t> data) {
  store_.put(c, std::move(data));
  markModified(c);
}
std::vector<ivec3> World::modifiedList() const {
  std::lock_guard<std::mutex> l(modMu_);
  return std::vector<ivec3>(modified_.begin(), modified_.end());
}
ChunkStage World::chunkStage(ivec3 c) const {
  auto ch = chunk(c);
  return ch ? ch->stage.load(std::memory_order_acquire) : ChunkStage::Empty;
}

std::vector<ivec3> World::takeModifiedQueue() {
  std::lock_guard<std::mutex> l(modMu_);
  std::vector<ivec3> r;
  r.swap(modQueue_);
  return r;
}

void World::snapshot(ivec3 c, uint32_t* out) const {
  std::fill(out, out + PAD * PAD * PAD, 0u);
  auto center = chunk(c);
  if (center) {
    std::vector<uint32_t> tmp(CS3);
    {
      std::lock_guard<std::mutex> l(center->mu);
      center->blocks.decode(tmp.data());
    }
    for (int y = 0; y < CS; y++)
      for (int z = 0; z < CS; z++) memcpy(&out[pidx(0, y, z)], &tmp[(size_t)cidx(0, y, z)], CS * 4);
  }
  // borders from 26 neighbours (faces are what matter; edges/corners for completeness of face culling). One that is
  // not there (past the loaded chunks: neighborsSettled) gets the chunk's own edge, as if the ground went on: no
  // faces against it (they would face away from the player, who is inside), and textures that join their
  // neighbours join as across any other chunk's edge.
  for (int dy = -1; dy <= 1; dy++)
    for (int dz = -1; dz <= 1; dz++)
      for (int dx = -1; dx <= 1; dx++) {
        if (!dx && !dy && !dz) continue;
        int x0 = dx < 0 ? -1 : dx > 0 ? CS : 0, x1 = dx < 0 ? -1 : dx > 0 ? CS : CS - 1;
        int y0 = dy < 0 ? -1 : dy > 0 ? CS : 0, y1 = dy < 0 ? -1 : dy > 0 ? CS : CS - 1;
        int z0 = dz < 0 ? -1 : dz > 0 ? CS : 0, z1 = dz < 0 ? -1 : dz > 0 ? CS : CS - 1;
        auto n = chunk(c + ivec3(dx, dy, dz));
        if (!n || n->stage.load() != ChunkStage::Ready) {
          for (int y = y0; y <= y1; y++)
            for (int z = z0; z <= z1; z++)
              for (int x = x0; x <= x1; x++)
                out[pidx(x, y, z)] = out[pidx(std::clamp(x, 0, CS - 1), std::clamp(y, 0, CS - 1), std::clamp(z, 0, CS - 1))];
          continue;
        }
        std::lock_guard<std::mutex> l(n->mu);
        for (int y = y0; y <= y1; y++)
          for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++)
              out[pidx(x, y, z)] = n->get(x & (CS - 1), y & (CS - 1), z & (CS - 1));
      }
}

// ------------------------------------------------------------------ queries
bool rayBox(vec3 o, vec3 d, vec3 mn, vec3 mx, float& tEnter, int& face) {
  float t0 = -1e30f, t1 = 1e30f;
  int f = -1;
  for (int a = 0; a < 3; a++) {
    if (std::fabs(d[a]) < 1e-9f) {
      if (o[a] < mn[a] || o[a] > mx[a]) return false;
      continue;
    }
    float inv = 1.0f / d[a];
    float ta = (mn[a] - o[a]) * inv, tb = (mx[a] - o[a]) * inv;
    int fa = a * 2 + 1, fb = a * 2;  // entering through min side => face -axis
    if (ta > tb) { std::swap(ta, tb); std::swap(fa, fb); }
    if (ta > t0) { t0 = ta; f = fa; }
    if (tb < t1) t1 = tb;
    if (t0 > t1) return false;
  }
  if (t1 < 0) return false;
  tEnter = t0;
  face = f < 0 ? 2 : f;
  return true;
}
bool rayTri(vec3 o, vec3 d, vec3 a, vec3 b, vec3 c, float& t) {
  vec3 e1 = b - a, e2 = c - a;
  vec3 p = cross(d, e2);
  float det = dot(e1, p);
  if (std::fabs(det) < 1e-9f) return false;
  float inv = 1.0f / det;
  vec3 s = o - a;
  float u = dot(s, p) * inv;
  if (u < 0 || u > 1) return false;
  vec3 q = cross(s, e1);
  float v = dot(d, q) * inv;
  if (v < 0 || u + v > 1) return false;
  t = dot(e2, q) * inv;
  return t >= 0;
}

// the axis face a polygon normal is closest to, facing against the ray
static int polyFace(vec3 n, vec3 d) {
  if (dot(n, d) > 0) n = -n;
  return std::fabs(n.y) >= std::fabs(n.x) && std::fabs(n.y) >= std::fabs(n.z) ? (n.y > 0 ? 2 : 3)
         : std::fabs(n.x) >= std::fabs(n.z) ? (n.x > 0 ? 0 : 1) : (n.z > 0 ? 4 : 5);
}
static bool rayPoly(vec3 o, vec3 d, vec3 base, const ModelPoly& p, float& t) {
  vec3 v0 = base + p.v[0] / 16.0f, v1 = base + p.v[1] / 16.0f, v2 = base + p.v[2] / 16.0f;
  if (rayTri(o, d, v0, v1, v2, t)) return true;
  return p.n == 4 && rayTri(o, d, v0, v2, base + p.v[3] / 16.0f, t);
}
// whether a ray can meet a layer's polygons at all: a curved model has many, and most rays pass beside it (only the
// box around them is tested then)
static bool mayHitPolys(const LayerShape& S, vec3 o, vec3 d, vec3 base) {
  if (S.polys.size() <= 6) return !S.polys.empty();
  float te;
  int fc;
  const vec3 e(1.0f / 256, 1.0f / 256, 1.0f / 256);
  return rayBox(o, d, base + S.lo / 16.0f - e, base + S.hi / 16.0f + e, te, fc);
}
// visit(p) for each polygon of a layer that the ray o + d t, 0 <= t <= limit(), may meet: all of them, or with many
// only those near it (through the layer's tree, in its 1/16 units: the same t)
template <class Limit, class Visit>
static void polysNear(const LayerShape& S, vec3 o, vec3 d, vec3 base, Limit limit, Visit visit) {
  if (S.bvh.empty()) {
    if (mayHitPolys(S, o, d, base))
      for (const ModelPoly& p : S.polys) visit(p);
    return;
  }
  S.bvh.walk((o - base) * 16.0f, d * 16.0f, limit, [&](uint32_t i) { visit(S.polys[i]); });
}

bool rayCell(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, bool hitLiquids, float& outT, int& outFace, int& outLayer,
             bool& outBoundary) {
  const BlockState& st = reg.state(s);
  float bestT = 1e30f;
  int bestFace = 2, bestLayer = 0;
  bool boundary = true;
  for (int li = 0; li < st.n; li++) {
    const LayerShape& S = *st.shp[li];
    Physics lp = reg.propTex(st, li).physics;
    if (!hitLiquids && lp != Physics::None && lp != Physics::Powder) continue;
    for (auto& b : S.boxes) {
      vec3 mn(b.a[0], b.a[1], b.a[2]), mx(b.b[0], b.b[1], b.b[2]);
      mn = mn / 16.0f; mx = mx / 16.0f;
      vec3 grow(0.06f, 0.06f, 0.06f);  // make tiny shapes easier to tap
      float te; int fc;
      if (rayBox(o, d, base + mn - grow, base + mx + grow, te, fc) && te < bestT) {
        bestT = te; bestFace = fc; bestLayer = li;
        int ax = fc >> 1;
        float plane = (fc & 1) ? mn[ax] : mx[ax];
        boundary = (fc & 1) ? plane <= 0.001f : plane >= 0.999f;
      }
    }
    polysNear(S, o, d, base, [&] { return bestT; }, [&](const ModelPoly& p) {
      float tt;
      if (rayPoly(o, d, base, p, tt) && tt < bestT) {
        bestT = tt; bestLayer = li;
        bestFace = polyFace(p.normal, d);
        boundary = false;
      }
    });
  }
  if (bestT > 1e29f) return false;
  outT = bestT; outFace = bestFace; outLayer = bestLayer; outBoundary = boundary;
  return true;
}

// Whether layer li of a state blocks light (opaque, or cutout with volume such as leaves; thin plants, translucent
// layers, liquids, gases and fire let it through)
static bool blocksLight(const Registry& reg, const BlockState& st, int li) {
  const ModelDef& m = reg.model(st.l[li].model);
  const TextureDef& t = reg.propTex(st, li);
  if (st.alpha[li] == AlphaMode::Translucent) return false;
  if (st.alpha[li] == AlphaMode::Cutout && !(m.collide && m.volume > 0.02f)) return false;
  return !(t.physics == Physics::Liquid || t.physics == Physics::Gas || t.physics == Physics::Fire);
}

// Light ray against the exact shape of a cell: boxes and polygons of every layer that blocks light.
// Hits closer than tMin are ignored, except that starting inside a box counts as blocked.
bool rayCellLight(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, float tMin, float& outT, int& outFace, unsigned skipLayers) {
  const BlockState& st = reg.state(s);
  float bestT = 1e30f;
  int bestFace = 2;
  for (int li = 0; li < st.n; li++) {
    if ((skipLayers >> li) & 1u) continue;
    if (!blocksLight(reg, st, li)) continue;
    const LayerShape& S = *st.shp[li];
    for (auto& b : S.boxes) {
      float te;
      int fc;
      if (!rayBox(o, d, base + vec3(b.a[0], b.a[1], b.a[2]) / 16.0f, base + vec3(b.b[0], b.b[1], b.b[2]) / 16.0f, te, fc)) continue;
      if (te < tMin) te = tMin;  // inside (or grazing the start): blocked right away
      if (te < bestT) { bestT = te; bestFace = fc; }
    }
    polysNear(S, o, d, base, [&] { return bestT; }, [&](const ModelPoly& p) {
      float tt;
      if (rayPoly(o, d, base, p, tt) && tt >= tMin && tt < bestT) {
        bestT = tt;
        bestFace = polyFace(p.normal, d);
      }
    });
  }
  if (bestT > 1e29f) return false;
  outT = bestT;
  outFace = bestFace;
  return true;
}

// Whether the ray o + d t, t0 <= t <= t1, crosses one of the translucent layers that tint light in a cell
// (glass, ice: SF_TINT). A full cube is always crossed.
bool rayCellTint(const Registry& reg, uint32_t s, vec3 base, vec3 o, vec3 d, float t0, float t1) {
  const BlockState& st = reg.state(s);
  for (int li = 0; li < st.n; li++) {
    if (st.alpha[li] != AlphaMode::Translucent || reg.propTex(st, li).physics == Physics::Fire) continue;
    const LayerShape& S = *st.shp[li];
    if (S.cube) return true;
    for (auto& b : S.boxes) {
      float te;
      int fc;
      if (rayBox(o, d, base + vec3(b.a[0], b.a[1], b.a[2]) / 16.0f, base + vec3(b.b[0], b.b[1], b.b[2]) / 16.0f, te, fc) && te <= t1) return true;
    }
    bool hit = false;
    polysNear(S, o, d, base, [&] { return hit ? -1.0f : t1; }, [&](const ModelPoly& p) {
      float tt;
      if (!hit && rayPoly(o, d, base, p, tt) && tt >= t0 - 1e-3f && tt <= t1) hit = true;
    });
    if (hit) return true;
  }
  return false;
}

// Whether point p lies inside the light-blocking shape of a cell (the layers rayCellLight tests): inside one of
// its boxes, or inside the closed polygon solid of a layer (an odd number of its polygons along a ray from p).
// Turned or resized layers (cut at the cell's sides, so not closed) test the point in the model's own frame.
bool pointInCellLight(const Registry& reg, uint32_t s, vec3 base, vec3 p) {
  const BlockState& st = reg.state(s);
  const vec3 dir(0.5377f, 0.8221f, 0.1873f);  // (no polygon edge or face lies along it)
  vec3 q = p - base;
  for (int li = 0; li < st.n; li++) {
    if (!blocksLight(reg, st, li)) continue;
    const LayerShape& S = *st.shp[li];
    if (S.transformed) {  // exactly: the point taken back into the model's own frame
      if (q.x >= 0 && q.y >= 0 && q.z >= 0 && q.x <= 1 && q.y <= 1 && q.z <= 1 &&
          pointInModel(reg.model(st.l[li].model),
                       vec3(S.inv[0][0] * q.x + S.inv[0][1] * q.y + S.inv[0][2] * q.z,
                            S.inv[1][0] * q.x + S.inv[1][1] * q.y + S.inv[1][2] * q.z,
                            S.inv[2][0] * q.x + S.inv[2][1] * q.y + S.inv[2][2] * q.z) * 16.0f + S.invOff))
        return true;
      continue;
    }
    for (auto& b : S.boxes)
      if (q.x * 16 > b.a[0] && q.x * 16 < b.b[0] && q.y * 16 > b.a[1] && q.y * 16 < b.b[1] && q.z * 16 > b.a[2] && q.z * 16 < b.b[2])
        return true;
    if (S.polys.empty() || !modelHasInside(reg.model(st.l[li].model))) continue;  // (a lone sheet has no inside)
    int crossings = 0;
    auto test = [&](const ModelPoly& pl) {
      vec3 v0 = base + pl.v[0] / 16.0f, v1 = base + pl.v[1] / 16.0f, v2 = base + pl.v[2] / 16.0f;
      float tt;
      if (rayTri(p, dir, v0, v1, v2, tt)) crossings++;
      if (pl.n == 4 && rayTri(p, dir, v0, v2, base + pl.v[3] / 16.0f, tt)) crossings++;
    };
    if (!S.bvh.empty())
      S.bvh.walk(q * 16.0f, dir * 16.0f, [] { return 1e30f; }, [&](uint32_t i) { test(S.polys[i]); });
    else
      for (const ModelPoly& pl : S.polys) test(pl);
    if (crossings & 1) return true;
  }
  return false;
}

void cellCollision(const Registry& reg, uint32_t s, vec3 base, std::vector<AABB>& out) {
  const BlockState& st = reg.state(s);
  if (!(st.flags & SF_COLLIDE)) return;
  for (int li = 0; li < st.n; li++) {
    const Layer& L = st.l[li];
    const TextureDef& t = reg.propTex(st, li);
    if (t.physics == Physics::Liquid || t.physics == Physics::Gas || t.physics == Physics::Fire) continue;
    if (!reg.model(L.model).collide) continue;
    for (auto& b : st.shp[li]->collision)
      out.push_back({base + vec3(b.a[0], b.a[1], b.a[2]) / 16.0f, base + vec3(b.b[0], b.b[1], b.b[2]) / 16.0f});
  }
}

RayHit World::raycast(vec3 o, vec3 d, float maxDist, bool hitLiquids) const {
  RayHit best;
  d = normalize(d);
  ivec3 cell(ifloor(o.x), ifloor(o.y), ifloor(o.z));
  ivec3 step(d.x > 0 ? 1 : -1, d.y > 0 ? 1 : -1, d.z > 0 ? 1 : -1);
  vec3 tDelta(std::fabs(1.0f / (d.x == 0 ? 1e-9f : d.x)), std::fabs(1.0f / (d.y == 0 ? 1e-9f : d.y)), std::fabs(1.0f / (d.z == 0 ? 1e-9f : d.z)));
  vec3 tMax;
  for (int a = 0; a < 3; a++) {
    float edge = d[a] > 0 ? (float)(cell[a] + 1) : (float)cell[a];
    tMax[a] = std::fabs(d[a]) < 1e-9f ? 1e30f : (edge - o[a]) / d[a];
  }
  float t = 0;
  int guard = 0;
  while (t <= maxDist && guard++ < 4096) {
    uint32_t s = get(cell);
    float ht; int hf, hl; bool hb;
    if (s && rayCell(reg_, s, cell.f(), o, d, hitLiquids, ht, hf, hl, hb) && ht <= maxDist) {
      best.hit = true;
      best.cell = cell;
      best.face = hf;
      best.layer = hl;
      best.t = std::max(0.0f, ht);
      best.point = o + d * best.t;
      best.boundaryFace = hb;
      return best;
    }
    int a = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
    t = tMax[a];
    tMax[a] += tDelta[a];
    cell[a] += step[a];
  }
  return best;
}

void World::collisionBoxes(const AABB& area, std::vector<AABB>& out) const {
  int x0 = ifloor(area.mn.x), y0 = ifloor(area.mn.y), z0 = ifloor(area.mn.z);
  int x1 = ifloor(area.mx.x), y1 = ifloor(area.mx.y), z1 = ifloor(area.mx.z);
  for (int y = y0; y <= y1; y++)
    for (int z = z0; z <= z1; z++)
      for (int x = x0; x <= x1; x++) {
        ivec3 c(x >> CS_BITS, y >> CS_BITS, z >> CS_BITS);
        auto ch = chunk(c);
        if (!ch || ch->stage.load(std::memory_order_acquire) != ChunkStage::Ready) {
          out.push_back({vec3((float)x, (float)y, (float)z), vec3((float)x + 1, (float)y + 1, (float)z + 1)});  // unloaded = solid
          continue;
        }
        uint32_t s = get(x, y, z);
        if (s) cellCollision(reg_, s, vec3((float)x, (float)y, (float)z), out);
      }
}

bool World::isLiquidAt(vec3 p) const {
  uint32_t s = get(ifloor(p.x), ifloor(p.y), ifloor(p.z));
  if (!s) return false;
  const BlockState& st = reg_.state(s);
  for (int i = 0; i < st.n; i++)
    if (reg_.propTex(st, i).physics == Physics::Liquid) return true;
  return false;
}

// ------------------------------------------------------------------ serialization
std::vector<uint8_t> World::serializeChunk(const Chunk& c) const {
  std::vector<uint32_t> cells(CS3);
  c.blocks.decode(cells.data());
  std::vector<uint32_t> pal;
  std::unordered_map<uint32_t, uint32_t> map;
  std::vector<uint16_t> idx(CS3);
  for (int i = 0; i < CS3; i++) {
    auto it = map.find(cells[i]);
    if (it == map.end()) { it = map.emplace(cells[i], (uint32_t)pal.size()).first; pal.push_back(cells[i]); }
    idx[i] = (uint16_t)it->second;
  }
  ByteWriter w;
  // 2: layers may carry a transform (see writeLayer); 3: blocks may be static (bit 7 of their layer count); 4: layers
  // may carry paints (bit 7 of their mix); 5: models by name, transforms over 255/16 voxels. A chunk stays at the
  // lowest of these that holds it, so the games before static, coloured or bigger blocks can still read it
  bool anyFixed = false, anyPaint = false, anyBig = false;
  for (uint32_t s : pal) {
    const BlockState& st = reg_.state(s);
    anyFixed |= st.fixed;
    for (int i = 0; i < st.n; i++) {
      anyPaint |= st.l[i].painted();
      anyBig |= fileModel(st.l[i].model) == 0xFFFF || (st.l[i].xf && reg_.xform(st.l[i].xf).sz() > 255);
    }
  }
  w.u8(anyBig ? 5 : anyPaint ? 4 : anyFixed ? 3 : 2);
  w.varu(pal.size());
  for (uint32_t s : pal) writeState(w, s);
  if (pal.size() > 1) {
    if (pal.size() <= 256) for (int i = 0; i < CS3; i++) w.u8((uint8_t)idx[i]);
    else for (int i = 0; i < CS3; i++) w.u16(idx[i]);
  }
  return compressBytes(w.buf.data(), w.buf.size(), 6);
}

bool World::deserializeChunk(const std::vector<uint8_t>& data, uint32_t* cells) const {
  std::vector<uint8_t> raw;
  if (!decompressBytes(data.data(), data.size(), raw)) return false;
  ByteReader r(raw);
  uint8_t ver = r.u8();
  if (ver < 1 || ver > 5) return false;
  size_t np = (size_t)r.varu();
  if (np == 0 || np > CS3) return false;
  std::vector<uint32_t> pal(np);
  for (size_t k = 0; k < np; k++) {
    int n = r.u8();
    bool fixed = ver >= 3 && (n & 0x80);
    if (ver >= 3) n &= 0x7f;
    Layer ls[MAX_LAYERS];
    n = std::min(n, MAX_LAYERS);
    int got = 0;
    for (int i = 0; i < n; i++) {
      Layer L;
      uint16_t m;
      readLayer(r, L, m, false);
      got += fileLayers(m, L, ls + got, MAX_LAYERS - got);
    }
    pal[k] = got == 0 ? 0 : const_cast<Registry&>(reg_).internLayers(ls, got);
    if (fixed && pal[k]) pal[k] = const_cast<Registry&>(reg_).withFixed(pal[k], true);
  }
  if (np == 1) { std::fill(cells, cells + CS3, pal[0]); return !r.err; }
  for (int i = 0; i < CS3; i++) {
    uint32_t ix = np <= 256 ? r.u8() : r.u16();
    cells[i] = ix < np ? pal[ix] : 0;
  }
  return !r.err;
}

void World::saveAll() {
  if (!store_.enabled()) return;
  for (auto& c : loadedChunks()) {
    if (!c->dirtySave || c->stage.load() != ChunkStage::Ready) continue;
    std::vector<uint8_t> data;
    {
      std::lock_guard<std::mutex> l(c->mu);
      data = serializeChunk(*c);
      c->dirtySave = false;
    }
    store_.put(c->pos, std::move(data));
  }
  store_.flush();
}
