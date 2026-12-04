#include "game/game.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include "app/settings.h"
#include "core/jobs.h"
#include "core/json.h"
#include "core/util.h"
#include "game/creative.h"
#include "light/gputrace.h"
#include "mods/mods.h"
#include "sim/sim.h"

namespace {
constexpr float REACH = 96.0f;  // voxels (32 m): taps reach far, this is creative mode
const char* kModeNames[4] = {"Place", "Break", "Inside", "Grab"};

int horizontalFaceToward(vec3 d) {  // face index of the dominant horizontal axis of d
  if (std::fabs(d.x) > std::fabs(d.z)) return d.x > 0 ? 0 : 1;
  return d.z > 0 ? 4 : 5;
}
// loose small plants (grass tufts, flowers): no collision, random turn; a tap on them places into their cell
bool softPlant(const Registry& reg, uint32_t s) {
  if (!s) return false;
  const BlockState& st = reg.state(s);
  return st.n == 1 && !(st.flags & SF_COLLIDE) && reg.model(st.l[0].model).rule == PlaceRule::Random4;
}
bool replaceable(const Registry& reg, uint32_t s) {
  if (!s) return true;
  const BlockState& st = reg.state(s);
  return st.physics == Physics::Liquid || st.physics == Physics::Gas || st.physics == Physics::Fire || softPlant(reg, s);
}
}  // namespace

// Another player, made of boxes: legs, body, arms and a head with eyes facing where they look.
void avatarTris(const Game::Avatar& a, std::vector<Renderer::SolidVert>& out) {
  vec3 fwd(std::sin(a.yaw), 0, -std::cos(a.yaw)), right(std::cos(a.yaw), 0, std::sin(a.yaw)), up(0, 1, 0);
  float k = a.crouching ? 0.5f : 1.0f;  // crouching: half the height
  auto col = [](Color c) { return (uint32_t)c.r | (uint32_t)c.g << 8 | (uint32_t)c.b << 16 | 0xff000000u; };
  auto box = [&](float x0, float x1, float y0, float y1, float z0, float z1, uint32_t c) {
    vec3 lo(x0, y0 * k, z0), hi(x1, y1 * k, z1);
    auto P = [&](float x, float y, float z) { return a.pos + right * x + up * y + fwd * z; };
    const int faces[6][4][3] = {
        {{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}, {{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}},
        {{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}};
    const vec3 ln[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int f = 0; f < 6; f++) {
      vec3 v[4];
      for (int i = 0; i < 4; i++)
        v[i] = P(faces[f][i][0] ? hi.x : lo.x, faces[f][i][1] ? hi.y : lo.y, faces[f][i][2] ? hi.z : lo.z);
      vec3 n = right * ln[f].x + up * ln[f].y + fwd * ln[f].z;
      int tri[6] = {0, 1, 2, 0, 2, 3};
      // wind counter-clockwise seen from outside, whichever way the basis turns
      if (dot(cross(v[1] - v[0], v[2] - v[0]), n) < 0) { tri[1] = 2; tri[2] = 1; tri[4] = 3; tri[5] = 2; }
      for (int i : tri) out.push_back({v[i], n, c});
    }
  };
  uint32_t shirt = col(a.color), skin = col(Color(190, 150, 120)), legs = col(Color(58, 66, 88)), eye = col(Color(30, 30, 40));
  box(-0.58f, -0.02f, 0.0f, 2.7f, -0.3f, 0.3f, legs);
  box(0.02f, 0.58f, 0.0f, 2.7f, -0.3f, 0.3f, legs);
  box(-0.75f, 0.75f, 2.7f, 4.95f, -0.38f, 0.38f, shirt);
  box(-1.2f, -0.77f, 2.85f, 4.95f, -0.27f, 0.27f, shirt);
  box(0.77f, 1.2f, 2.85f, 4.95f, -0.27f, 0.27f, shirt);
  box(-0.5f, 0.5f, 4.98f, 5.98f, -0.5f, 0.5f, skin);
  box(-0.33f, -0.1f, 5.45f, 5.62f, 0.5f, 0.53f, eye);
  box(0.1f, 0.33f, 5.45f, 5.62f, 0.5f, 0.53f, eye);
}

Game::Game(Registry& r, Renderer& rn) : reg(r), ren(rn) {
  creative = std::make_unique<CreativeMenu>();
  sim = std::make_unique<Sim>();
}

Game::~Game() { stop(); }

// ------------------------------------------------------------------ session lifecycle
bool Game::start(const std::string& d, const std::string& n, const GenParams& params, bool isNew) {
  dir = d;
  name = n;
  makeDirs(dir);
  world = std::make_unique<World>(reg);
  world->init(params, pathJoin(dir, "regions"));
  if (!isNew) {
    std::string text;
    if (readTextFile(pathJoin(dir, "world.json"), text)) {
      Json j = Json::parse(text);
      std::vector<std::string> tex, models;
      for (auto& t : j["textures"].a) tex.push_back(t.str());
      for (auto& m : j["models"].a) models.push_back(m.str());
      if (!tex.empty()) world->setNameTables(tex, models);
      world->time = j["time"].num(0.3);
      world->day = std::max<int64_t>(0, (int64_t)j["day"].num(0));
      world->timeCycle = j["cycle"].boolean(true);
    }
  } else {
    world->time = 0.3;
  }
  bodies.init(world.get());
  lighting.init(world.get(), &ren);
  lighting.setMode(g_settings.lightMode);
  lighting.setQuality(g_settings.lightQuality);
  view.init(world.get(), &ren, &lighting, &bodies, &occlusion);
  lod.init(world.get(), &ren, &view);
  ren.seaTop = (float)world->gen().seaLevelVox() + 0.875f;  // as chunks draw it: the top of the sea's cells, 1/8 low
  ren.chunkVisible = [this](ivec3 c) { return lod.chunkVisible(c); };
  ren.occlusion = &occlusion;
  lighting.setOcclusion(&occlusion);
  sim->init(world.get());
  bodies.toast = [this](int holder, const std::string& s) {
    if (holder == 0) toast(s);
    else if (onRemoteToast) onRemoteToast(holder, s);
  };
  world->onChange = [this](ivec3 p, uint32_t o, uint32_t nw, int flags) {
    bodies.onWorldChange(p, o, nw, flags);
    const Registry& reg = world->reg();
    bool glow = (o && (reg.state(o).flags & SF_EMISSIVE)) || (nw && (reg.state(nw).flags & SF_EMISSIVE));
    lighting.onBlockChanged(p, glow);  // only the light near it is worked out again (all a lamp reaches)
    if (simulate) sim->wake(p);
    if (onWorldEdit && !(flags & World::SET_FROM_NET)) onWorldEdit(p, nw);
  };
  auto prevBulk = bodies.onBulkEdit;
  bodies.onBulkEdit = [this, prevBulk](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<ivec3>& chunks) {
    if (prevBulk) prevBulk(edits, chunks);
    if (simulate)
      for (auto& e : edits) sim->wake(e.first);
    if (onBulkEdits) onBulkEdits(edits);
  };
  sim->onEdits = [this](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old,
                        const std::vector<ivec3>& chunks) {
    bodies.onSimEdits(edits, old);
    (void)chunks;
    // the light near what moved is worked out again; flowing lava (or anything that glows) reaches further
    const Registry& reg = world->reg();
    std::vector<ivec3> plain, glow;
    for (size_t i = 0; i < edits.size(); i++) {
      uint32_t a = i < old.size() ? old[i] : 0u, b = edits[i].second;
      bool g = (a && (reg.state(a).flags & SF_EMISSIVE)) || (b && (reg.state(b).flags & SF_EMISSIVE));
      (g ? glow : plain).push_back(edits[i].first);
    }
    if (!plain.empty()) lighting.onBlocksChanged(plain);
    if (!glow.empty()) lighting.onBlocksChanged(glow, 28.0f);
    if (onSimEdits) onSimEdits(edits);
  };
  defaultHotbar();
  player = Player();
  player.crouchToggle = g_settings.crouchToggle;
  ready = false;
  if (!isNew) {
    loadPlayer();
    std::vector<uint8_t> bb;
    if (readFile(pathJoin(dir, "bodies.bin"), bb)) bodies.load(bb);
  }
  if (isNew || player.pos.y == 0) findSpawn();
  sessionTime = 0;
  lastSave_ = nowSeconds();
  save();
  // mod hooks
  g_modHooks.getBlock = [this](int x, int y, int z) { return world->get(x, y, z); };
  g_modHooks.setBlock = [this](int x, int y, int z, uint32_t s) { world->set(x, y, z, s); };
  g_modHooks.playerPos = [this]() { return player.pos / (float)VOXELS_PER_METER; };
  g_modHooks.playerLook = [this]() { return vec2(player.yaw, player.pitch); };
  g_modHooks.teleport = [this](vec3 p) { player.pos = p * (float)VOXELS_PER_METER; player.vel = vec3(0, 0, 0); };
  g_modHooks.playerFlying = [this]() { return player.flying; };
  g_modHooks.setFlying = [this](bool f) { player.flying = f; };
  g_modHooks.toast = [this](const std::string& s) { toast(s); };
  g_modHooks.chat = [this](const std::string& s) { sendChat(s); };
  g_modHooks.getTime = [this]() { return world->days(); };
  g_modHooks.setTime = [this](double t) {
    const double f = std::floor(t);
    world->time = t - f;
    if (t >= 0) world->day = (int64_t)f;  // (a time of day alone keeps the day)
    if (onClockChanged) onClockChanged();
  };
  g_modHooks.heldSlot = [this]() { return selected; };
  g_modHooks.hotbarGet = [this](int i) { return (i >= 0 && i < 9) ? hotbar[i] : 0u; };
  g_modHooks.hotbarSet = [this](int i, uint32_t s) { if (i >= 0 && i < 9) hotbar[i] = s; };
  if (g_mods) g_mods->lua.worldLoaded();
  return true;
}

// Auto exposure. Eight rays a frame from the camera through spread-out points of the screen (a different set
// every frame) read the light on the faces they land on (the sky's own brightness where they land on nothing).
// The exposure brings the log average of the last 96 readings toward what a sunny day gives, partly (eyes do
// not make night into day): a sealed room has no light at all and stays black at any exposure.
void Game::meterExposure(float dt) {
  if (!world) return;
  const int kRays = 8;
  for (int i = 0; i < kRays; i++) {
    uint32_t n = expSeq_++;
    // R2 low-discrepancy points over the middle 90% of the screen
    float fx = std::fmod(0.5f + (float)n * 0.7548776662f, 1.0f), fy = std::fmod(0.5f + (float)n * 0.5698402910f, 1.0f);
    vec3 d = cam.rayDir((0.05f + 0.9f * fx) * (float)cam.w, (0.05f + 0.9f * fy) * (float)cam.h);
    RayHit h = world->raycast(cam.pos, d, 320.0f, true);
    float y;
    if (h.hit) {
      vec3 L;
      if (!lighting.lightAt(h.cell, h.face, L)) continue;  // not lit yet
      y = L.x * 0.3f + L.y * 0.59f + L.z * 0.11f;
    } else {
      vec3 sc = sky.skyColor(d);
      vec3 lin(sc.x * sc.x, sc.y * sc.y, sc.z * sc.z);
      y = (lin.x * 0.3f + lin.y * 0.59f + lin.z * 0.11f) * 1.6f * (d.y < 0 ? 0.25f : 1.0f);
    }
    expLog_[(size_t)(expCount_++ % 96)] = std::log(std::max(y, 1e-4f));
  }
  int m = std::min(expCount_, 96);
  if (m < 8) return;
  float sum = 0;
  for (int i = 0; i < m; i++) sum += expLog_[i];
  exposureAvg = std::exp(sum / (float)m);
  // a sunny day reads about 0.85 (lit ground, shade and sky together): exposure 1 there, partly more where it is darker
  const float kKey = 0.85f;
  exposureTarget = std::clamp(std::pow(kKey / std::max(exposureAvg, 1e-4f), 0.7f), 0.6f, 5.0f);
  // eyes adapt to bright light faster than to the dark
  float rate = exposureTarget < exposure ? 2.5f : 0.9f;
  exposure += (exposureTarget - exposure) * (1.0f - std::exp(-std::min(dt, 0.25f) * rate));
}

void Game::stop() {
  if (!world) return;
  save();
  sim->shutdown();
  bodies.onRemoved = nullptr;
  bodies.clear();
  lod.shutdown();
  ren.chunkVisible = nullptr;
  view.shutdown();
  ren.occlusion = nullptr;
  scene_.release();
  gpuTimer_.release();
  lastFrameT0_ = 0;
  lighting.clear();
  world->onChange = nullptr;
  world.reset();
  g_modHooks = ModHooks();
}

void Game::save() {
  if (!world) return;
  world->saveAll();
  Json j = Json::object();
  j["name"] = name;
  j["params"] = world->gen().params().toJson();
  j["time"] = world->time;
  j["day"] = (double)world->day;
  j["cycle"] = world->timeCycle;
  j["version"] = TRIVOX_VERSION;
  j["lastPlayed"] = (double)std::time(nullptr);
  Json tex = Json::array(), models = Json::array();
  for (auto& t : world->texNameTable) tex.push(t);
  for (auto& m : world->modelNameTable) models.push(m);
  j["textures"] = tex;
  j["models"] = models;
  if (g_mods) {
    Json mods = Json::array();
    for (auto& m : g_mods->enabledList()) mods.push(m);
    j["mods"] = mods;
  }
  writeTextFile(pathJoin(dir, "world.json"), j.dump());
  auto bb = bodies.save();
  writeFile(pathJoin(dir, "bodies.bin"), bb.data(), bb.size());
  savePlayer();
}

void Game::savePlayer() {
  ByteWriter w;
  w.u8(1);
  w.f32(player.pos.x); w.f32(player.pos.y); w.f32(player.pos.z);
  w.f32(player.yaw); w.f32(player.pitch);
  w.u8(player.flying);
  w.u8((uint8_t)selected);
  w.u8((uint8_t)mode);
  for (uint32_t s : hotbar) world->writeState(w, s);
  writeFile(pathJoin(dir, "player.bin"), w.buf.data(), w.buf.size());
}

void Game::loadPlayer() {
  std::vector<uint8_t> data;
  if (!readFile(pathJoin(dir, "player.bin"), data)) return;
  ByteReader r(data);
  if (r.u8() != 1) return;
  player.pos.x = r.f32(); player.pos.y = r.f32(); player.pos.z = r.f32();
  player.yaw = r.f32(); player.pitch = r.f32();
  player.flying = r.u8() != 0;
  selected = std::clamp<int>(r.u8(), 0, 8);
  mode = (ToolMode)std::clamp<int>(r.u8(), 0, 3);
  for (auto& s : hotbar) s = world->readState(r);
  if (r.err) player.pos = vec3(0, 0, 0);
}

void Game::defaultHotbar() {
  auto st = [&](const char* model, const char* tex) {
    int m = reg.modelId(model), t = reg.textureId(tex);
    return (m < 0 || t < 0) ? 0u : reg.simple(m, t);
  };
  hotbar[0] = st("full", "stone_bricks");
  hotbar[1] = st("full", "planks_oak");
  hotbar[2] = st("slab", "cobble");
  hotbar[3] = st("wedge", "roof_tiles");
  hotbar[4] = st("full", "glass");
  hotbar[5] = st("lantern", "lamp_warm");
  hotbar[6] = st("pillar_8", "bark_oak");
  hotbar[7] = st("full", "sand");
  hotbar[8] = st("full", "water");
  uint8_t p[4] = {120, 140, 128, 0};
  int g = reg.textureId("grass"), s = reg.textureId("stone");
  if (g >= 0 && s >= 0 && reg.modelId("full") >= 0) hotbar[8] = hotbar[8] ? hotbar[8] : reg.mixed(reg.modelId("full"), s, g, MIX_TOP, p);
}

void Game::findSpawn() {
  const WorldGen& gen = world->gen();
  int sea = gen.seaLevelVox();
  int bx = 0, bz = 0, by = gen.surfaceY(0, 0);
  for (int r = 0; r < 4000 && by <= sea; r += 48) {
    bool found = false;
    for (int a = 0; a < 16 && !found; a++) {
      float ang = a * (PI * 2 / 16);
      int x = (int)(std::cos(ang) * r), z = (int)(std::sin(ang) * r);
      int y = gen.surfaceY(x, z);
      if (y > sea + 2) { bx = x; bz = z; by = y; found = true; }
    }
  }
  player.pos = vec3(bx + 0.5f, (float)std::max(by, sea) + 2.0f, bz + 0.5f);
  player.vel = vec3(0, 0, 0);
  ready = false;
}

void Game::toast(const std::string& s, double secs) {
  toasts.push_back({s, sessionTime + secs});
  while (toasts.size() > 4) toasts.pop_front();
}
void Game::addChat(const std::string& s) {
  chat.push_back({s, sessionTime});
  while (chat.size() > 50) chat.pop_front();
}
void Game::sendChat(const std::string& msg) {
  if (msg.empty()) return;
  addChat("<" + g_settings.playerName + "> " + msg);
  if (onChatSend) onChatSend(msg);
}

void Game::applyRemoteEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, std::vector<ivec3>* notReady) {
  if (!world || edits.empty()) return;
  const Registry& reg = world->reg();
  std::vector<std::pair<ivec3, uint32_t>> ready;
  std::vector<uint32_t> old;
  ready.reserve(edits.size());
  for (auto& e : edits) {
    ivec3 c(e.first.x >> CS_BITS, e.first.y >> CS_BITS, e.first.z >> CS_BITS);
    if (world->chunkStage(c) != ChunkStage::Ready) {
      if (notReady) notReady->push_back(e.first);
      continue;
    }
    old.push_back(world->get(e.first));
    ready.push_back(e);
  }
  if (ready.empty()) return;
  if (ready.size() <= 8) {
    // single edits: the normal path (bodies, light near each)
    for (auto& e : ready) world->set(e.first, e.second, World::SET_NOTIFY | World::SET_FROM_NET);
    return;
  }
  world->setBulk(ready);
  bodies.onSimEdits(ready, old);
  std::vector<ivec3> plain, glow;
  for (size_t i = 0; i < ready.size(); i++) {
    uint32_t a = old[i], b = ready[i].second;
    bool g = (a && (reg.state(a).flags & SF_EMISSIVE)) || (b && (reg.state(b).flags & SF_EMISSIVE));
    (g ? glow : plain).push_back(ready[i].first);
    if (simulate) sim->wake(ready[i].first);
  }
  if (!plain.empty()) lighting.onBlocksChanged(plain);
  if (!glow.empty()) lighting.onBlocksChanged(glow, 28.0f);
}

// ------------------------------------------------------------------ placement
uint32_t Game::orientedState(uint32_t item, const RayHit& h, vec3 look, ivec3 target) const {
  const BlockState& st = reg.state(item);
  if (!st.n) return 0;
  const ModelDef& m = reg.model(st.l[0].model);
  int rot = st.l[0].rot;
  int towardPlayer = horizontalFaceToward(-look);
  switch (m.rule) {
    case PlaceRule::None: break;
    case PlaceRule::Random4: rot = orientationFrom(2, 4 + 0) + (int)(hash3i(target.x, target.y, target.z, 77) & 3); break;
    case PlaceRule::Upright: {
      int up = 2;
      if (m.flip) {
        float fy = h.point.y - std::floor(h.point.y);
        if (h.face == 3 || (h.face != 2 && fy > 0.5f && h.boundaryFace)) up = 3;
      }
      rot = orientationFrom(up, towardPlayer);
      break;
    }
    case PlaceRule::Attach: {
      int up = h.face;
      int front = (up == 2 || up == 3) ? towardPlayer : 2;
      rot = orientationFrom(up, front);
      break;
    }
  }
  Layer ls[MAX_LAYERS];
  for (int i = 0; i < st.n; i++) {
    ls[i] = st.l[i];
    ls[i].rot = (uint8_t)rot;
  }
  return reg.internLayers(ls, st.n);
}

bool Game::placeAt(vec3 o, vec3 d, uint32_t item, ToolMode m) {
  d = normalize(d);
  RayHit wh = world->raycast(o, d, REACH);
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : REACH);
  bool onBody = bh.hit && (!wh.hit || bh.t < wh.t);
  RayHit asWorld;  // body hits expressed as a RayHit for orientation rules
  if (onBody) {
    asWorld.hit = true;
    asWorld.face = bh.face;
    asWorld.point = bh.point;
    asWorld.cell = bh.cell;
    asWorld.boundaryFace = true;
  }
  switch (m) {
    case ToolMode::Place: {
      if (!item) return false;
      if (onBody) return bodies.place(bh, orientedState(item, asWorld, d, bh.cell + DIRS[bh.face]));
      if (!wh.hit) return false;
      bool intoPlant = softPlant(reg, world->get(wh.cell)) && !softPlant(reg, item);
      ivec3 t = intoPlant ? wh.cell : wh.cell + DIRS[wh.face];
      RayHit wt = wh;
      if (intoPlant) wt.face = 2;  // orient as if placed on the ground the plant stands on
      uint32_t cur = world->get(t);
      if (!replaceable(reg, cur)) return false;
      uint32_t s = orientedState(item, wt, d, t);
      // never place into the player
      std::vector<AABB> boxes;
      cellCollision(reg, s, t.f(), boxes);
      AABB pb = player.box();
      for (auto& b : boxes)
        if (b.overlaps(pb)) return false;
      if (g_mods && !g_mods->lua.place(t, s)) return false;
      return world->set(t, s);
    }
    case ToolMode::Break: {
      if (onBody) return bodies.breakCell(bh);
      if (!wh.hit) return false;
      uint32_t cur = world->get(wh.cell);
      const BlockState& st = reg.state(cur);
      uint32_t ns = st.n > 1 ? reg.withoutLayer(cur, wh.layer) : 0;
      if (g_mods && !g_mods->lua.breakBlock(wh.cell, cur)) return false;
      return world->set(wh.cell, ns);
    }
    case ToolMode::Inside: {
      if (!item) return false;
      const BlockState& it = reg.state(item);
      if (onBody) {
        uint32_t s = orientedState(item, asWorld, d, bh.cell);
        return bodies.addLayer(bh, reg.state(s).l[0]) || (it.n > 0 && false);
      }
      if (!wh.hit) return false;
      uint32_t cur = world->get(wh.cell);
      uint32_t s = orientedState(item, wh, d, wh.cell);
      const BlockState& ns = reg.state(s);
      uint32_t res = cur;
      for (int i = 0; i < ns.n && res; i++) res = reg.withLayer(res, ns.l[i]);
      if (!res || res == cur) { toast("No room inside"); return false; }
      if (g_mods && !g_mods->lua.place(wh.cell, res)) return false;
      return world->set(wh.cell, res);
    }
    case ToolMode::Grab: {
      if (bodies.heldId()) { bodies.release(); return true; }
      if (onBody) { bodies.grabBody(bh.body, std::max(4.0f, bh.t)); return true; }
      if (wh.hit) { bodies.grabWorld(wh.cell, std::max(4.0f, wh.t)); return true; }
      return false;
    }
  }
  return false;
}

void Game::tapAt(float sx, float sy) {
  if (!ready) return;
  vec3 dir = cam.rayDir(sx, sy);
  placeAt(player.eye(), dir, hotbar[selected], mode);
}

// ------------------------------------------------------------------ input
void Game::keyDown(int key, bool repeat) {
  if (chatOpen) return;
  switch (key) {
    case SDLK_W: keyW_ = true; break;
    case SDLK_A: keyA_ = true; break;
    case SDLK_S: keyS_ = true; break;
    case SDLK_D: keyD_ = true; break;
    case SDLK_SPACE: if (!repeat) keyUpTap_ = true; keyUp_ = true; break;
    case SDLK_LSHIFT: case SDLK_RSHIFT: if (!repeat) keyDownTap_ = true; keyDown_ = true; break;
    case SDLK_E: if (!repeat) creative->toggle(); break;
    case SDLK_Q: if (!repeat) mode = (ToolMode)(((int)mode + 1) % 4); break;
    case SDLK_T: if (!repeat) { chatOpen = true; chatInput.clear(); } break;
    case SDLK_Z: keyZ_ = true; break;
    case SDLK_F3: if (!repeat) g_settings.showStats = !g_settings.showStats; break;
    default:
      if (key >= (int)SDLK_1 && key <= (int)SDLK_9) selected = key - (int)SDLK_1;
  }
}
void Game::keyUp(int key) {
  switch (key) {
    case SDLK_W: keyW_ = false; break;
    case SDLK_A: keyA_ = false; break;
    case SDLK_S: keyS_ = false; break;
    case SDLK_D: keyD_ = false; break;
    case SDLK_SPACE: keyUp_ = false; break;
    case SDLK_LSHIFT: case SDLK_RSHIFT: keyDown_ = false; break;
    case SDLK_Z: keyZ_ = false; break;
  }
}
bool Game::wantsMouseCapture() const {
  return pcControls && world && ready && !paused && !wantsPause && !chatOpen && !creative->open;
}
void Game::mouseMotion(float dx, float dy) {
  if (!wantsMouseCapture()) return;
  float sens = 0.0025f * g_settings.sensitivity;  // radians per pixel of mouse movement
  player.yaw += dx * sens;
  player.pitch -= dy * sens * (g_settings.invertY ? -1.0f : 1.0f);
  player.pitch = clampf(player.pitch, -1.55f, 1.55f);
}
void Game::mouseButton(int button, bool down) {
  if (button == SDL_BUTTON_LEFT) { lmb_ = down; lmbClick_ |= down; }
  if (button == SDL_BUTTON_RIGHT) { rmb_ = down; rmbClick_ |= down; }
  if (button == SDL_BUTTON_MIDDLE) { mmb_ = down; mmbClick_ |= down; }
}
void Game::mouseActions() {
  bool active = ready && wantsMouseCapture();
  if (active) {
    // a click acts at once; a held button repeats, as in creative block games
    const double kFirst = 0.3, kRepeat = 0.2;
    vec3 o = player.eye(), d = cam.forward();
    if (lmbClick_ || (lmb_ && sessionTime >= lmbNext_)) {
      lmbNext_ = sessionTime + (lmbClick_ ? kFirst : kRepeat);
      placeAt(o, d, 0, ToolMode::Break);
    }
    if (rmbClick_ || (rmb_ && sessionTime >= rmbNext_)) {
      rmbNext_ = sessionTime + (rmbClick_ ? kFirst : kRepeat);
      placeAt(o, d, hotbar[selected], keyZ_ ? ToolMode::Inside : ToolMode::Place);
    }
    if (mmbClick_) {
      if (bodies.heldId()) bodies.release();
      placeAt(o, d, 0, ToolMode::Grab);
      mouseGrab_ = true;
    }
  }
  // what the middle button carries drops when it is let go (also when the grab is still being looked up)
  if (mouseGrab_ && (!mmb_ || !active)) {
    if (bodies.heldId()) { bodies.release(); mouseGrab_ = false; }
    else if (!bodies.grabPending()) mouseGrab_ = false;
  }
  lmbClick_ = rmbClick_ = mmbClick_ = false;
  // the outline of what the crosshair points at
  aimHit_ = false;
  if (active) {
    vec3 o = player.eye(), d = cam.forward();
    RayHit wh = world->raycast(o, d, REACH);
    BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : REACH);
    if (bh.hit && (!wh.hit || bh.t < wh.t)) {
      if (Body* b = bodies.find(bh.body)) {
        aimHit_ = true;
        aimMin_ = b->pos + bh.cell.f();
      }
    } else if (wh.hit) {
      aimHit_ = true;
      aimMin_ = wh.cell.f();
    }
    aimMax_ = aimMin_ + vec3(1, 1, 1);
  }
}
void Game::wheel(float dy) {
  if (creative->open) return;
  if (dy < 0) selected = (selected + 1) % 9;
  if (dy > 0) selected = (selected + 8) % 9;
}

void Game::handleWorldPointers(UI& ui, WidgetId worldId) {
  float sens = 0.0042f * g_settings.sensitivity * (360.0f / std::max(1.0f, (float)std::min(ui.sw, ui.sh))) * 2.2f;
  for (auto& p : ui.pointers()) {
    if (p.justPressed || p.owner != worldId) continue;
    if (p.moved) {
      player.yaw += p.dx * sens;
      player.pitch -= p.dy * sens * (g_settings.invertY ? -1.0f : 1.0f);
      player.pitch = clampf(player.pitch, -1.55f, 1.55f);
    }
    if (p.released && !p.moved) tapAt(p.x + ui.ox, p.y + ui.oy);  // UI coordinates -> framebuffer pixels
  }
}

// ------------------------------------------------------------------ frame
void Game::frame(float dt, UI& ui) {
  if (!world) return;
  double frameT0 = nowSeconds();
  // the 3D resolution. Auto measures the real interval between frames: dt is capped (and fixed in test runs)
  double interval = lastFrameT0_ > 0 ? frameT0 - lastFrameT0_ : 0;
  lastFrameT0_ = frameT0;
  if (!resAutoInit_) { resAuto_.scale = std::clamp(g_settings.resScale, ResolutionAuto::MIN, ResolutionAuto::MAX); resAutoInit_ = true; }
  // (also keeps the averages the statistics show while the scale is set by hand)
  resAuto_.update(interval, gpuTimer_.ms(), cpuMs_, 1000.0 / 60.0, g_settings.resAuto);
  if (g_settings.resAuto) g_settings.resScale = resAuto_.scale;  // the slider shows Auto's pick
  else resAuto_.scale = std::clamp(g_settings.resScale, ResolutionAuto::MIN, ResolutionAuto::MAX);
  dt = std::min(dt, 0.1f);
  sessionTime += dt;
  fps_ = fps_ * 0.95f + (dt > 0 ? 1.0f / dt : 0) * 0.05f;
  if (world->timeCycle && (!paused || shared)) world->addTime(dt / 1200.0);  // (a paused game stops the clock)

  // world pointer (lowest priority: everything drawn later sits on top)
  WidgetId worldId = ui.id("world");
  if (!creative->open && !chatOpen && !paused && !pcControls) {
    ui.hit(worldId, ui.full());  // the 3D view fills the whole screen, safe area or not
    handleWorldPointers(ui, worldId);
  }

  // streaming
  int R = g_settings.renderDistance;
  world->update(player.pos, R, std::max(3, R / 2), extraCenters, std::min(R, 4));
  view.update(player.pos, R);
  if (!ready) {
    ivec3 pc(ifloor(player.pos.x) >> CS_BITS, ifloor(player.pos.y) >> CS_BITS, ifloor(player.pos.z) >> CS_BITS);
    bool ok = true;  // the player's box can touch all 26 neighbouring chunks
    for (int dy = -1; dy <= 1 && ok; dy++)
      for (int dz = -1; dz <= 1 && ok; dz++)
        for (int dx = -1; dx <= 1 && ok; dx++) ok = world->chunkReady(pc + ivec3(dx, dy, dz));
    if (ok) {
      // stand on the actual ground (trees, structures and caves are only known after generation)
      int x = ifloor(player.pos.x), z = ifloor(player.pos.z);
      int y = ifloor(player.pos.y);
      if (!player.fits(*world, &bodies, player.pos, Player::STAND_H)) {
        for (int k = 0; k < 96; k++, y++)
          if (player.fits(*world, &bodies, vec3(x + 0.5f, (float)y, z + 0.5f), Player::STAND_H)) break;
        player.pos.y = (float)y;
      }
      ready = true;
    }
  }

  // player
  if (ready && !paused) {
    PlayerInput in;
    vec2 mv = stick_;
    if (keyW_) mv.y += 1;
    if (keyS_) mv.y -= 1;
    if (keyD_) mv.x += 1;
    if (keyA_) mv.x -= 1;
    float l = mv.len();
    if (l > 1) mv = mv * (1.0f / l);
    in.move = (chatOpen || creative->open) ? vec2(0, 0) : mv;
    in.up = arrowUp_ || keyUp_;
    in.down = arrowDown_ || keyDown_;
    in.upTapped = (arrowUp_ && !arrowUpPrev_) || keyUpTap_;
    in.downTapped = (arrowDown_ && !arrowDownPrev_) || keyDownTap_;
    player.crouchToggle = g_settings.crouchToggle;
    player.update(dt, in, *world, &bodies);
  }
  arrowUpPrev_ = arrowUp_;
  arrowDownPrev_ = arrowDown_;
  keyUpTap_ = keyDownTap_ = false;

  // camera
  cam.pos = player.eye();
  cam.yaw = player.yaw;
  cam.pitch = player.pitch;
  cam.fovDeg = g_settings.fov;
  cam.w = ui.fw;
  cam.h = ui.fh;
  cam.zfar = std::max(600.0f, (float)(R + 2) * CS * 1.8f);
  cam.update();
  mouseActions();

  // simulation
  bodies.setHoldTarget(cam.pos, cam.forward());
  bodies.addLoose(world->takeLoose());
  if (!paused || shared) {  // (a world others play in keeps going while this player is in a menu)
    bodies.update(dt);
    std::vector<Sim::BodyRef> refs;
    if (simulate && sim->activeCount() > 0)
      for (auto& b : bodies.list())
        if (b->state != Body::Held) refs.push_back({b->shape, b->pos});
    if (simulate) sim->update(dt, std::move(refs));
    if (g_mods) g_mods->lua.tick(dt);
  }
  // bodies cast shadows: hand the tracer a fresh snapshot whenever one moved or changed shape
  {
    uint64_t sig = 1469598103934665603ull;
    for (auto& b : bodies.list()) {
      int32_t q[3] = {(int32_t)std::lround(b->pos.x * 64), (int32_t)std::lround(b->pos.y * 64), (int32_t)std::lround(b->pos.z * 64)};
      uint64_t v[5] = {b->id, b->meshVersion, (uint32_t)q[0], (uint32_t)q[1], (uint32_t)q[2]};
      for (uint64_t x : v) sig = (sig ^ x) * 1099511628211ull;
    }
    if (sig != lightBodiesSig_) {
      lightBodiesSig_ = sig;
      std::vector<LightBody> lb;
      lb.reserve(bodies.list().size());
      for (auto& b : bodies.list()) lb.push_back({b->id, b->shape, b->pos});
      lighting.setBodies(std::move(lb));
    }
  }
  sky.compute((float)world->time, moonPhaseAt(world->days()));
  lighting.setMode(g_settings.lightMode);
  lighting.setQuality(g_settings.lightQuality);
  lighting.setDetail(g_settings.lightDetail, g_settings.lightDetailAuto);
  lighting.setCulling(g_settings.lightCull);
  lighting.setGuard(g_settings.lightGuard);
  lighting.setGpu(g_settings.gpuLight);
  occlusion.update(cam, g_settings.caveCull);
  lighting.update(cam, sky, dt);
  meterExposure(dt);
  ren.exposure = exposure;
  lod.update(cam, sky, g_settings.lod, g_settings.lodDetail, (float)g_settings.lodKm * 1000.0f * VOXELS_PER_METER,
             (float)(R + 1) * CS);
  if (g_settings.lightDetailAuto) g_settings.lightDetail = lighting.stats.autoDetail;  // the slider shows Auto's pick

  // where the chunks are (loaded around the player's chunk: R across, max(3, R / 2) up and down), coarse distant
  // terrain is not drawn (see Renderer::lodClipR); a chunk and a half less, so the edge never opens a gap
  {
    int vR = std::max(3, R / 2), pcy = ifloor(player.pos.y) >> CS_BITS;
    ren.lodClipR = std::max(0.0f, ((float)R - 1.5f) * CS);
    ren.lodClipY0 = (float)((pcy - vR + 1) * CS);
    ren.lodClipY1 = (float)((pcy + vR) * CS);
  }
  // render 3D, at the chosen resolution (scene_ stretches it over the screen)
  gpuTimer_.begin();
  scene_.begin(ui.fw, ui.fh, resAuto_.scale);
  glClearColor(sky.skyHorizon.x, sky.skyHorizon.y, sky.skyHorizon.z, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  ren.syncMaterials(reg);
  ren.beginFrame();
  bool nearRange = false;  // the near half of the depth buffer is in use (lines drawn later must use it too)
  if (lod.active()) {
    // Two depth ranges, so 0.1 voxel up close and kilometres away both keep their depth precision. The near range
    // (up to cam.zfar) is drawn first into depth 0..0.5, then distant terrain into 0.5..1 behind it: what near
    // ground hides is never shaded. Then the sky where nothing is, then water and glass from far to near.
    float fogEnd = lod.reach(), fogStart = fogEnd * 0.25f;
    Camera farCam = cam;
    farCam.znear = cam.zfar * 0.98f;
    farCam.zfar = fogEnd * 1.05f;
    farCam.update();
    lod.drawLists(cam, &farCam, fogEnd, lodFar_, lodNear_);
    if (ren.hasDepthRange()) {
      ren.setDepthRange(0.0f, 0.5f);
      ren.render(cam, sky, fogStart, fogEnd);
      ren.renderLod(cam, sky, fogStart, fogEnd, lodNear_);
      ren.setDepthRange(0.5f, 1.0f);
      ren.renderLod(farCam, sky, fogStart, fogEnd, lodFar_);
      ren.setDepthRange(0.0f, 1.0f);
      ren.renderSky(cam, sky);
      ren.setDepthRange(0.5f, 1.0f);
      ren.renderLodTranslucent(farCam, sky, fogStart, fogEnd, lodFar_, cam.zfar);  // the near range draws the rest
      ren.setDepthRange(0.0f, 0.5f);
      nearRange = true;
    } else {
      // no control of the depth range: the far range first, then the depth buffer cleared for the near range
      ren.renderLod(farCam, sky, fogStart, fogEnd, lodFar_);
      ren.renderSky(cam, sky);
      ren.renderLodTranslucent(farCam, sky, fogStart, fogEnd, lodFar_, cam.zfar);
      glClear(GL_DEPTH_BUFFER_BIT);
      ren.render(cam, sky, fogStart, fogEnd);
      ren.renderLod(cam, sky, fogStart, fogEnd, lodNear_);
    }
    ren.renderLodTranslucent(cam, sky, fogStart, fogEnd, lodNear_, -1e30f);
    ren.renderTranslucent(cam, sky, fogStart, fogEnd);
  } else {
    float fogEnd = (float)R * CS, fogStart = fogEnd * 0.6f;
    ren.render(cam, sky, fogStart, fogEnd);
    ren.renderSky(cam, sky);
    ren.renderTranslucent(cam, sky, fogStart, fogEnd);
  }
  // the other players
  if (!avatars.empty()) {
    std::vector<Renderer::SolidVert> tris;
    for (auto& a : avatars)
      if (length(a.pos - cam.pos) < cam.zfar) avatarTris(a, tris);
    ren.drawSolid(cam, sky, tris);
  }
  // outline of the carried body
  if (Body* hb = bodies.find(bodies.heldId())) {
    vec3 a = hb->pos, b = a + hb->shape->size.f();
    std::vector<vec3> L;
    vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
    int e[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
    for (int i : e) L.push_back(c[i]);
    ren.drawLines(cam, L, Color(255, 230, 120));
  }
  // outline of the cell under the crosshair (PC controls)
  if (aimHit_ && !bodies.heldId()) {
    vec3 a = aimMin_ - vec3(0.004f, 0.004f, 0.004f), b = aimMax_ + vec3(0.004f, 0.004f, 0.004f);
    std::vector<vec3> L;
    vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
    int e[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
    for (int i : e) L.push_back(c[i]);
    ren.drawLines(cam, L, Color(20, 20, 20));
  }
  if (nearRange) ren.setDepthRange(0.0f, 1.0f);
  scene_.end();
  gpuTimer_.end();
  ui.d.restoreState();
  drawHUD(ui);

  if (nowSeconds() - lastSave_ > 60) { lastSave_ = nowSeconds(); save(); }
  while (!toasts.empty() && toasts.front().until < sessionTime) toasts.pop_front();
  cpuMs_ = (nowSeconds() - frameT0) * 1000.0;
}

// ------------------------------------------------------------------ HUD
void Game::drawHUD(UI& ui) {
  float W = (float)ui.sw, H = (float)ui.sh;
  auto& d = ui.d;
  float s = ui.s;
  ren.beginIcons(ui.sw, ui.sh);

  if (!ready) {
    d.rect(ui.full(), Color(20, 24, 30, 200));
    ui.labelCentered({0, H * 0.45f, W, ui.u(20)}, "Generating terrain...", ui.theme.text, 1.5f);
  }

  if (creative->open) {
    creative->draw(ui, *this, ren);
  }

  // the on-screen controls hide while the creative menu covers the screen (they'd sit on its buttons), and with
  // PC controls (keys and mouse do their work: WASD, space, shift, E, Esc, T, the mouse buttons)
  bool touchHud = !creative->open && !pcControls;
  if (!touchHud) {
    stick_ = vec2(0, 0);
    arrowUp_ = arrowDown_ = false;
    modeMenu = false;
  }
  // crosshair: PC controls act where it points
  if (pcControls && !creative->open && ready) {
    float k = ui.u(6), t = std::max(1.0f, std::round(s * 0.7f));
    float cx = std::round(W * 0.5f), cy = std::round(H * 0.5f);
    Color sh(0, 0, 0, 120), c(255, 255, 255, 220);
    d.rect({cx - k - 1, cy - t / 2 - 1, 2 * k + 2, t + 2}, sh);
    d.rect({cx - t / 2 - 1, cy - k - 1, t + 2, 2 * k + 2}, sh);
    d.rect({cx - k, cy - t / 2, 2 * k, t}, c);
    d.rect({cx - t / 2, cy - k, t, 2 * k}, c);
  }
  // ---------------------------------------------------------- joystick (bottom-left)
  if (touchHud) {
    float R = ui.u(38);
    float cx = ui.u(62), cy = H - ui.u(62);
    Rect zone{0, H - ui.u(140), ui.u(150), ui.u(140)};
    WidgetId jid = ui.id("joystick");
    ui.hit(jid, zone);
    Pointer* p = ui.owned(jid);
    vec2 v(0, 0);
    if (p && !p->released) {
      v = vec2((p->x - cx) / R, (cy - p->y) / R);
      float l = v.len();
      if (l > 1) v = v * (1.0f / l);
    }
    stick_ = v;
    d.circle(cx, cy, R, Color(0, 0, 0, 70), 40);
    d.ring(cx, cy, R, std::max(1.0f, s), Color(255, 255, 255, 90));
    d.circle(cx + v.x * R, cy - v.y * R, R * 0.42f, Color(255, 255, 255, p ? 150 : 100), 28);
  }

  // ---------------------------------------------------------- up / down arrows (bottom-right)
  if (touchHud) {
    float bw = ui.u(46);
    Rect up{W - ui.u(58), H - ui.u(112), bw, bw};
    Rect dn{W - ui.u(58), H - ui.u(60), bw, bw};
    WidgetId uid = ui.id("arrow_up"), did = ui.id("arrow_down");
    ui.hit(uid, up);
    ui.hit(did, dn);
    Pointer* pu = ui.owned(uid);
    Pointer* pd = ui.owned(did);
    arrowUp_ = pu && !pu->released;
    arrowDown_ = pd && !pd->released;
    auto arrowBtn = [&](Rect r, bool pointsUp, bool pressed, bool active) {
      d.rect(r, Color(0, 0, 0, 90));
      d.rectOutline(r, std::max(1.0f, s * 0.6f), Color(255, 255, 255, pressed ? 200 : 90));
      if (active) d.rect(r.shrink(ui.u(2)), Color(98, 168, 84, 90));
      float m = r.w * 0.25f;
      vec2 a(r.cx(), pointsUp ? r.y + m : r.b() - m), b(r.x + m, pointsUp ? r.b() - m : r.y + m), c(r.r() - m, pointsUp ? r.b() - m : r.y + m);
      d.triangle(a, b, c, Color(255, 255, 255, pressed ? 240 : 170));
    };
    arrowBtn(up, true, arrowUp_, player.flying);
    arrowBtn(dn, false, arrowDown_, player.crouching);
  }

  // ---------------------------------------------------------- mode button + dropdown (right, above arrows)
  if (touchHud) {
    Rect mb{W - ui.u(70), H - ui.u(146), ui.u(58), ui.u(26)};
    auto drawGlyph = [&](Rect r, int m, Color c) {
      float cx = r.cx(), cy = r.cy(), k = r.h * 0.28f, t = std::max(1.0f, s * 0.8f);
      switch (m) {
        case 0:  // place: plus
          d.rect({cx - k, cy - t / 2, 2 * k, t}, c);
          d.rect({cx - t / 2, cy - k, t, 2 * k}, c);
          break;
        case 1:  // break: cross
          for (int i = -4; i <= 4; i++) {
            float f = i / 4.0f * k;
            d.rect({cx + f - t / 2, cy + f - t / 2, t, t}, c);
            d.rect({cx + f - t / 2, cy - f - t / 2, t, t}, c);
          }
          break;
        case 2:  // inside: nested squares
          d.rectOutline({cx - k, cy - k, 2 * k, 2 * k}, t, c);
          d.rect({cx - k * 0.4f, cy - k * 0.4f, k * 0.8f, k * 0.8f}, c);
          break;
        case 3:  // grab: hand-ish
          d.circle(cx, cy + k * 0.2f, k * 0.6f, c, 16);
          for (int i = 0; i < 4; i++) d.rect({cx - k * 0.6f + i * k * 0.4f, cy - k, t * 1.2f, k}, c);
          break;
      }
    };
    WidgetId mid = ui.id("mode_btn");
    ui.hit(mid, mb);
    Pointer* mp = ui.owned(mid);
    bool clicked = mp && mp->released && mb.contains(mp->x, mp->y);
    if (clicked) modeMenu = !modeMenu;
    d.rect(mb, Color(0, 0, 0, 120));
    d.rectOutline(mb, std::max(1.0f, s * 0.6f), modeMenu ? ui.theme.accent : Color(255, 255, 255, 110));
    Rect gl{mb.x + ui.u(2), mb.y, mb.h, mb.h};
    drawGlyph(gl, (int)mode, Color(255, 255, 255));
    d.text(gl.r() + ui.u(1), mb.cy() - 4 * ui.textPx(0.5f), kModeNames[(int)mode], ui.textPx(0.5f), ui.theme.text);
    // caret
    d.triangle(vec2(mb.r() - ui.u(7), mb.cy() + ui.u(2)), vec2(mb.r() - ui.u(3), mb.cy() + ui.u(2)), vec2(mb.r() - ui.u(5), mb.cy() - ui.u(2)),
               Color(255, 255, 255, 180));
    if (modeMenu) {
      float ih = ui.u(26);
      Rect menu{mb.x - ui.u(20), mb.y - 4 * ih - ui.u(4), mb.w + ui.u(20), 4 * ih + ui.u(2)};
      ui.blocker(menu);
      d.rect(menu, Color(20, 20, 26, 230));
      for (int i = 0; i < 4; i++) {
        Rect r{menu.x + ui.u(1), menu.y + ui.u(1) + i * ih, menu.w - ui.u(2), ih - ui.u(1)};
        WidgetId iid = ui.id("mode_item", i);
        ui.hit(iid, r);
        Pointer* p = ui.owned(iid);
        bool sel = (int)mode == i;
        d.rect(r, sel ? Color(98, 168, 84, 200) : (p ? Color(255, 255, 255, 60) : Color(255, 255, 255, 18)));
        drawGlyph({r.x + ui.u(2), r.y, r.h, r.h}, i, Color(255, 255, 255));
        ui.label(r.x + r.h + ui.u(4), r.cy() - 4 * ui.fontScale, kModeNames[i], ui.theme.text);
        if (p && p->released && r.contains(p->x, p->y)) {
          mode = (ToolMode)i;
          modeMenu = false;
          if (mode != ToolMode::Grab && bodies.heldId()) bodies.release();
        }
      }
      // tapping anywhere else closes the dropdown
      for (auto& p : ui.pointers())
        if (p.justPressed && !menu.contains(p.sx, p.sy) && !mb.contains(p.sx, p.sy)) modeMenu = false;
    }
  }

  // ---------------------------------------------------------- hotbar + creative button (bottom centre)
  {
    float slot = ui.u(24);
    float total = pcControls ? slot * 9 : slot * 10 + ui.u(4);  // (no creative button with PC controls: E)
    float x0 = W * 0.5f - total * 0.5f, y0 = H - slot - ui.u(4);
    d.rect({x0 - ui.u(2), y0 - ui.u(2), total + ui.u(4), slot + ui.u(4)}, Color(0, 0, 0, 110));
    for (int i = 0; i < 9; i++) {
      Rect r{x0 + i * slot, y0, slot, slot};
      WidgetId sid = ui.id("hotbar", i);
      ui.hit(sid, r);
      Pointer* p = ui.owned(sid);
      if (p && p->released && r.contains(p->x, p->y)) selected = i;
      // drop target for the creative preview
      if (ui.drag.active && ui.drag.dropped && r.contains(ui.drag.x, ui.drag.y) && ui.drag.kind == 1) {
        hotbar[i] = (uint32_t)ui.drag.payload;
        selected = i;
      }
      d.rect(r.shrink(ui.u(1)), Color(255, 255, 255, 25));
      if (hotbar[i]) ren.drawStateIcon(d, r.shrink(ui.u(3)), hotbar[i], 0.6f, 0.5f);
      if (i == selected) d.rectOutline(r, std::max(1.0f, s), Color(255, 255, 255, 230));
    }
    Rect cb{x0 + 9 * slot + ui.u(4), y0, slot, slot};
    if (!pcControls) {
      WidgetId cid = ui.id("creative_btn");
      ui.hit(cid, cb);
      Pointer* p = ui.owned(cid);
      if (p && p->released && cb.contains(p->x, p->y)) creative->toggle();
      d.rect(cb, creative->open ? Color(98, 168, 84, 220) : Color(60, 60, 70, 220));
      float k = slot * 0.25f, t = std::max(1.0f, s);
      d.rect({cb.cx() - k, cb.cy() - t / 2, 2 * k, t}, Color(255, 255, 255));
      d.rect({cb.cx() - t / 2, cb.cy() - k, t, 2 * k}, Color(255, 255, 255));
    }
  }

  // ---------------------------------------------------------- top bar: pause, chat
  if (touchHud) {
    Rect pb{ui.u(6), ui.u(6), ui.u(24), ui.u(24)};
    if (ui.iconButton(ui.id("pause_btn"), pb, [&](Rect r) {
          d.rect({r.cx() - ui.u(5), r.y + ui.u(6), ui.u(3), r.h - ui.u(12)}, Color(255, 255, 255));
          d.rect({r.cx() + ui.u(2), r.y + ui.u(6), ui.u(3), r.h - ui.u(12)}, Color(255, 255, 255));
        }))
      wantsPause = true;
    Rect chb{ui.u(34), ui.u(6), ui.u(24), ui.u(24)};
    if (ui.iconButton(ui.id("chat_btn"), chb, [&](Rect r) {
          d.rect({r.x + ui.u(5), r.y + ui.u(6), r.w - ui.u(10), r.h - ui.u(13)}, Color(255, 255, 255));
          d.triangle(vec2(r.x + ui.u(7), r.b() - ui.u(7)), vec2(r.x + ui.u(12), r.b() - ui.u(7)), vec2(r.x + ui.u(7), r.b() - ui.u(4)), Color(255, 255, 255));
        }, chatOpen)) {
      chatOpen = !chatOpen;
      chatInput.clear();
    }
  }

  // ---------------------------------------------------------- names over the other players
  for (auto& a : avatars) {
    vec3 rel = a.pos + vec3(0, (a.crouching ? 3.4f : 6.6f), 0) - cam.pos;
    float dist = length(rel);
    if (dist > 240) continue;
    vec4 c = cam.viewProj * vec4(rel.x, rel.y, rel.z, 1);
    if (c.w <= 0.1f) continue;
    float sx = (c.x / c.w * 0.5f + 0.5f) * (float)ui.fw, sy = (0.5f - c.y / c.w * 0.5f) * (float)ui.fh;
    float x = sx - ui.ox, y = sy - ui.oy;  // framebuffer -> UI
    float tw = d.textWidth(a.name, ui.fontScale * 0.75f);
    Rect r{x - tw * 0.5f - ui.u(3), y - ui.u(12), tw + ui.u(6), ui.u(11)};
    if (r.r() < 0 || r.x > W || r.b() < 0 || r.y > H) continue;
    d.rect(r, Color(0, 0, 0, 120));
    ui.labelCentered(r, a.name, Color(255, 255, 255), 0.75f);
  }

  // ---------------------------------------------------------- chat
  {
    float y = ui.u(36);
    size_t start = chat.size() > 8 ? chat.size() - 8 : 0;
    for (size_t i = start; i < chat.size(); i++) {
      if (!chatOpen && sessionTime - chat[i].time > 10) continue;
      ui.label(ui.u(8), y, chat[i].text, ui.theme.text, 0.75f);
      y += 10 * ui.fontScale * 0.75f;
    }
    if (chatOpen) {
      Rect tf{ui.u(62), ui.u(6), std::min(W - ui.u(140), ui.u(300)), ui.u(24)};
      WidgetId cid = ui.id("chat_field");
      if (!chatFocused_) { ui.setFocus(cid); chatFocused_ = true; }
      ui.textField(cid, tf, chatInput, "Say something...", 200);
      if (ui.focused() != cid) {  // enter pressed
        std::string msg = chatInput;
        chatInput.clear();
        chatOpen = false;
        if (!msg.empty() && (!g_mods || g_mods->lua.chat(g_settings.playerName, msg))) sendChat(msg);
      }
    } else if (chatFocused_) {
      chatFocused_ = false;
      ui.unfocus();
    }
  }

  // ---------------------------------------------------------- toasts, stats
  {
    float y = H * 0.22f;
    for (auto& t : toasts) {
      float tw = d.textWidth(t.text, ui.fontScale);
      Rect r{W * 0.5f - tw * 0.5f - ui.u(6), y, tw + ui.u(12), ui.u(16)};
      d.rect(r, Color(0, 0, 0, 150));
      ui.labelCentered(r, t.text, ui.theme.text);
      y += ui.u(18);
    }
    if (g_settings.showStats && !creative->open) {  // (not over the creative menu)
      LightingStats ls = lighting.stats;
      // wrapped to the screen and stacked, so the lines stay readable at a phone's text size
      float sx = ui.u(64), sy = ui.u(10), sw = W - sx - ui.u(4);
      auto line = [&](const std::string& t, Color c) { sy += ui.paragraph(sx, sy, sw, t, c, 0.5f, Color(0, 0, 0, 110)); };
      std::string st = strFormat("%.0f fps  chunks %d  meshing %d  bodies %d (%d falling)  sim %d  light jobs %d  rays/s %.1fM", fps_,
                                 view.meshedCount(), view.pending(), (int)bodies.list().size(), bodies.fallingCount(), sim->activeCount(),
                                 ls.jobs, ls.raysPerSec / 1e6);
      line(st, ui.theme.text);
      std::string pos = strFormat("x %.1f  y %.1f  z %.1f m  %s", player.pos.x / 3, player.pos.y / 3, player.pos.z / 3, player.flying ? "flying" : "");
      line(pos, ui.theme.textDim);
      std::string lt = strFormat("light detail %dx%d%s  chunks in view %d (%d detailed, %d unlit)  faces in view %d  %s  jobs<=%d  %.0fk texels/s  exposure %.2f",
                                 ls.autoDetail, ls.autoDetail, g_settings.lightDetailAuto ? " auto" : "", ls.inView, ls.detailChunks, ls.unlit,
                                 ls.visibleFaces, ls.viewDone ? "view lit" : "lighting", ls.jobLimit, ls.evalRate / 1000, exposure);
      line(lt, ui.theme.textDim);
      if (const GpuTracer* gt = lighting.gpu(); gt && ls.gpu) {
        const auto& gs = gt->stats;
        line(strFormat("GPU light: %d tasks  %.1fM samples/s  %.2f ms/dispatch (%dk max)  world copy %d chunks, %d to go, out to %d chunks, %.0f MB",
                       ls.gpuTasks, gs.rate / 1e6, gs.gpuMs, gs.cap / 1000, gs.mirrored, gs.pending, gs.coverR, gs.gpuBytes / 1e6),
             ui.theme.textDim);
      }
      const RenderStats& rs = ren.stats;
      std::string dr = strFormat("drawn %d chunks, %d draw calls, %dk quads, %dk tris  cave culling %s: %d hidden, search %d chunks %.2f ms",
                                 rs.chunksDrawn, rs.drawCalls, rs.quads / 1000, rs.tris / 1000, g_settings.caveCull ? "on" : "off",
                                 rs.occluded, occlusion.reached(), occlusion.searchMs());
      line(dr, ui.theme.textDim);
      double gms = gpuTimer_.ms();
      std::string pf = strFormat("3D %dx%d (%.0f%%%s)  frame %.1f ms  CPU %.1f ms  GPU %s", scene_.width(), scene_.height(),
                                 resAuto_.scale * 100, g_settings.resAuto ? " auto" : "", resAuto_.frameAvg, resAuto_.cpuAvg,
                                 gms >= 0 ? strFormat("%.1f ms", resAuto_.gpuAvg).c_str() : (gpuTimer_.available() ? "..." : "n/a"));
      line(pf, ui.theme.textDim);
      if (lod.active()) {
        const LodStats& L = lod.stats();
        std::string ls2 = strFormat("distant terrain: %d levels to %.1f km, %d columns, %d tiles (%d drawn, %dk quads), %d jobs, %d waiting, "
                                    "%.0f ms per column, GPU %.1f MB, CPU %.1f MB",
                                    L.levels, lod.reach() / VOXELS_PER_METER / 1000, L.columns, L.tiles, L.drawn, rs.lodQuads / 1000,
                                    L.jobs, L.queued, L.genMs, L.gpuBytes / 1048576.0, L.cpuBytes / 1048576.0);
        line(ls2, ui.theme.textDim);
      }
    }
  }
  if (g_mods) g_mods->lua.drawHud(ui.sw, ui.sh);
}
