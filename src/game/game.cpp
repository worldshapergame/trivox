#include "game/game.h"
#include "cmd/highlight.h"
#include "cmd/parser.h"
#include "cmd/lexer.h"
#include "core/utf8.h"
#include "arch/archfit.h"
#include "arch/columnfit.h"
#include "arch/framed.h"
#include "arch/ladderfit.h"
#include "arch/profilefit.h"
#include "build/place.h"
#include "game/gamecmd.h"
#include "cmd/host.h"
#include "audio/audio.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include "app/settings.h"
#include "core/jobs.h"
#include "core/json.h"
#include "core/util.h"
#include "game/buildtool.h"
#include "game/creative.h"
#include "light/gputrace.h"
#include "mods/mods.h"
#include "sim/sim.h"

namespace {
const char* kModeNames[kToolModes] = {"Place", "Break", "Inside", "Grab", "Tweak", "Select"};

int horizontalFaceToward(vec3 d) {  // face index of the dominant horizontal axis of d
  if (std::fabs(d.x) > std::fabs(d.z)) return d.x > 0 ? 0 : 1;
  return d.z > 0 ? 4 : 5;
}
}  // namespace

namespace placing {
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
// a cell holding nothing but markers of framed builders (arch/framed.h): nothing there to see or bump into
bool markersOnly(const Registry& reg, uint32_t s) {
  const BlockState& st = reg.state(s);
  for (int i = 0; i < st.n; i++)
    if (framedKind(reg, st.l[i]) != Twin::Marker) return false;
  return st.n > 0;
}
}  // namespace placing
using placing::markersOnly;
using placing::replaceable;
using placing::softPlant;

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
  ren.grid.clear();  // (the blocks reflections trace are another world's)
  creative = std::make_unique<CreativeMenu>();
  sim = std::make_unique<Sim>();
  tool = std::make_unique<BuildTool>(*this);
}

Game::~Game() { stop(); }

// ------------------------------------------------------------------ session lifecycle
bool Game::start(const std::string& d, const std::string& n, const GenParams& params, bool isNew) {
  dir = d;
  name = n;
  makeDirs(dir);
  world = std::make_unique<World>(reg);
  world->init(params, pathJoin(dir, "regions"));
  spawnSet = false;
  blasts.enabled = true;  // (the world's rules come back with its commands.json)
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
      const Json& sp = j["spawn"];
      spawnSet = sp.a.size() == 3;
      if (spawnSet) spawnAt = vec3((float)sp.a[0].num(), (float)sp.a[1].num(), (float)sp.a[2].num());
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
  {
    // What distant terrain may take of memory: phones have little to spare. (TRIVOX_LOD_BUDGET_MB: another budget,
    // "64" for both or "64,48" for GPU and CPU, to see the levels get coarser on any machine.)
#ifdef __ANDROID__
    size_t gpuMb = 64, cpuMb = 48;
#else
    size_t gpuMb = 256, cpuMb = 192;
    if (const char* e = getenv("TRIVOX_LOD_BUDGET_MB")) {
      gpuMb = cpuMb = (size_t)std::clamp(atoi(e), 1, 4096);
      if (const char* c = strchr(e, ',')) cpuMb = (size_t)std::clamp(atoi(c + 1), 1, 4096);
    }
#endif
    lod.setBudget(gpuMb << 20, cpuMb << 20);
    // The levels made again from the real voxels once they are there (exact tiles): each level costs three to four
    // times the one before, and the third comes no closer to the real voxels than its quick tiles
    // (docs/distant-terrain.md). On phones, half a core at most goes to them. (TRIVOX_LOD_EXACT: another number of
    // levels, 0 for none; TRIVOX_LOD_EXACT_SHARE: another share of a core, 0 for no limit.)
#ifdef __ANDROID__
    int exact = 1;
    float exactShare = 0.5f;
#else
    int exact = 2;
    float exactShare = 0;
#endif
    if (const char* e = getenv("TRIVOX_LOD_EXACT")) exact = atoi(e);
    if (const char* e = getenv("TRIVOX_LOD_EXACT_SHARE")) exactShare = (float)atof(e);
    lod.setExactLevels(exact);
    lod.setExactShare(exactShare);
    // Leaves and the wood of trees as crossed cards, cut out as their outlines (meshLodTile), on the levels the
    // Distant trees setting names (TRIVOX_LOD_CARDS: another number of levels, 0 for none, whatever the setting)
    if (const char* e = getenv("TRIVOX_LOD_CARDS")) lodCardsEnv_ = std::max(0, atoi(e));
  }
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
    if (hand_.depth > 0 && !(flags & World::SET_FROM_NET)) handSaw(p, o, nw);  // (kept for undo: see HandEdit)
    if (cmds) cmds->blocks.cellChanged(p, nw);  // (a command block broken loses its commands)
    if (onWorldEdit && !(flags & World::SET_FROM_NET)) onWorldEdit(p, nw);
  };
  auto prevBulk = bodies.onBulkEdit;
  bodies.onBulkEdit = [this, prevBulk](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<ivec3>& chunks) {
    if (prevBulk) prevBulk(edits, chunks);
    if (simulate)
      for (auto& e : edits) sim->wake(e.first);
    if (cmds) cmds->blocks.cellsChanged(edits);
    if (onBulkEdits) onBulkEdits(edits);
  };
  // command blocks keep their commands while they are loose (falling, carried, thrown, turned): see CmdBlocks::park
  cmd::carryWithBodies(bodies, [this]() -> cmd::CmdBlocks* { return cmds && simulate ? &cmds->blocks : nullptr; });
  sim->onEdits = [this](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old,
                        const std::vector<ivec3>& chunks) {
    bodies.onSimEdits(edits, old);
    (void)chunks;
    if (cmds) cmds->blocks.cellsChanged(edits);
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
  // explosives: fire or lava sets them off (the simulation sees it), a blast's edits go in a slice per frame
  blasts.init(world.get());
  fx_.init(world.get());
  fx_.lightAt = [this](vec3 p) { return lightNear(p); };
  blastClock_ = 0;
  shocks_.clear();
  shake_ = 0;
  sim->onIgnite = [this](const std::vector<ivec3>& cells) {
    for (ivec3 c : cells) blasts.ignite(c);
  };
  blasts.onFx = [this](const BlastFx& fx) {
    showBlastFx(fx);
    if (onBlastFx) onBlastFx(fx);
  };
  blasts.onEdits = [this](const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old) {
    bodies.onSimEdits(edits, old, false);  // (bodies near it wake; what may hang on nothing comes with onDone)
    if (cmds) cmds->blocks.cellsChanged(edits);
    const Registry& reg = world->reg();
    std::vector<ivec3> plain, glow;
    plain.reserve(edits.size());
    for (size_t i = 0; i < edits.size(); i++) {
      uint32_t a = old[i], b = edits[i].second;
      bool g = (a && (reg.state(a).flags & SF_EMISSIVE)) || (b && (reg.state(b).flags & SF_EMISSIVE));
      (g ? glow : plain).push_back(edits[i].first);
    }
    if (!plain.empty()) lighting.onBlocksChanged(plain);
    if (!glow.empty()) lighting.onBlocksChanged(glow, 28.0f);
    if (onSimEdits) onSimEdits(edits);
  };
  blasts.onDone = [this](BlastResult& r) {
    // pieces of the crater's wall fly off (fewer when there are already many bodies about)
    int room = std::max(0, bodies.maxBodies - (int)bodies.list().size() - 32);
    for (auto& f : r.fragments) {
      if (room <= 0) break;
      if (bodies.throwCells(f.cells, f.vel, f.spin)) room--;
    }
    // bodies near it are thrown (even ones the blast did not touch)
    bodies.blastPush(r.centre, r.reach * (r.nuclear ? 1.6f : 1.3f), r.nuclear ? 70.0f : 40.0f, r.seed);
    bodies.addSeeds(r.around);  // (what may hang on nothing now falls)
    sim->wakeOnly(r.wake);       // sand falls back, water flows in, fire burns
  };
  // commands: run here when this game simulates the world (alone, or as the host)
  cmdEnv_ = std::make_unique<GameCmdEnv>(*this);
  cmds = std::make_unique<cmd::CommandHost>(*cmdEnv_);
  defNames.clear();
  // mods may stop a line of commands (game.on("command", function(who, line) return false end))
  cmds->allowLine = [this](const cmd::Ctx& c, const std::string& line) {
    if (!g_mods || !g_mods->lua.has("command")) return true;
    std::string who = g_settings.playerName;
    for (auto& a : avatars)
      if (a.id == c.player) who = a.name;
    return g_mods->lua.command(c.player < 0 ? std::string() : who, line);
  };
  cmds->onDefsChanged = [this] {
    std::vector<std::string> names;
    for (auto& d : cmds->defs) names.push_back(d.first);
    setDefNames(std::move(names));
    if (onDefsChanged) onDefsChanged();
  };
  cmdClock = 0;
  tweak = TweakPanel();
  tweakThere = false;
  if (!isNew) {  // command blocks: their commands and when they run
    std::string cb;
    if (readTextFile(pathJoin(dir, "commandblocks.json"), cb)) {
      bool ok = false;
      Json j = Json::parse(cb, &ok);
      if (ok) cmds->blocks.fromJson(j);
      else logInfo("commandblocks.json could not be read");
    }
    std::string cs;  // what commands taught the world: definitions, aliases, globals, rules
    if (readTextFile(pathJoin(dir, "commands.json"), cs)) {
      bool ok = false;
      Json j = Json::parse(cs, &ok);
      if (ok) cmds->loadState(j);
      else logInfo("commands.json could not be read");
    }
  }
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
  g_modHooks.playerThere = [this](ivec3& cell) {
    RayHit h = world->raycast(player.eye(), normalize(player.forward()), 512.0f);
    if (h.hit) cell = h.cell;
    return h.hit;
  };
  g_modHooks.teleport = [this](vec3 p) { player.pos = p * (float)VOXELS_PER_METER; player.vel = vec3(0, 0, 0); };
  g_modHooks.playerFlying = [this]() { return player.flying; };
  g_modHooks.setFlying = [this](bool f) { player.flying = f; };
  g_modHooks.toast = [this](const std::string& s) { toast(s); };
  // game.text / game.rect (from a mod's draw_hud): UI units, colours packed r | g << 8 | b << 16 | a << 24
  g_modHooks.drawText = [](float x, float y, const std::string& t, float size, uint32_t c) {
    if (g_ui) g_ui->label(x, y, t, Color(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24), std::max(0.25f, size * 0.5f));
  };
  g_modHooks.textSize = [](const std::string& t, float size) {
    if (!g_ui) return vec2(0, 0);
    float px = g_ui->textPx(std::max(0.25f, size * 0.5f));
    return vec2(g_ui->d.textWidth(t, px), 8 * px);
  };
  g_modHooks.drawRect = [](float x, float y, float w, float h, uint32_t c) {
    if (g_ui) g_ui->panel(Rect{x, y, w, h}, Color(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24));
  };
  g_modHooks.chat = [this](const std::string& s) { sendChat(s); };
  g_modHooks.show = [this](const std::string& s, int kind) { addChat(s, kind); };
  g_modHooks.chatLive = [this](const std::string& title, const std::string& text) {
    liveTitle_ = title;
    liveText_ = text.size() > 2000 ? text.substr(text.size() - 2000) : text;
  };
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
  g_modHooks.runCommand = [this](const std::string& line) { runCommand(line); };
  g_modHooks.runJob = [this](const std::string& line, const ModHooks::JobOpts& opts, ModHooks::JobDone done) {
    ModHooks::Job j;
    if (!simulate || !cmds) {  // (a visitor: the host runs it, and says nothing back)
      runCommand(line);
      return j;
    }
    if (!opts.quiet) addChat(line, 4);
    cmd::Ctx c;
    c.player = 0;
    c.session = 0;
    c.said = std::make_shared<std::vector<std::string>>();
    c.quiet = opts.quiet;
    auto r = cmds->run(line, c, true, opts.undoGroup, [done](const cmd::Task& t) {
      if (done) done(t.error.empty(), t.changed, t.error, t.ctx.said ? *t.ctx.said : std::vector<std::string>());
    });
    j.ok = r.ok;
    j.error = r.error;
    j.task = r.task;
    if (r.pos >= 0) {  // (its column on its line, a letter at a time, from 1)
      size_t from = line.rfind('\n', r.pos > 0 ? (size_t)r.pos - 1 : 0);
      from = from == std::string::npos || r.pos == 0 ? 0 : from + 1;
      j.column = 1;
      for (size_t k = from; k < (size_t)r.pos && k < line.size(); k++)
        if (((unsigned char)line[k] & 0xC0) != 0x80) j.column++;
    }
    return j;
  };
  g_modHooks.worldDir = [this]() { return dir; };
  g_modHooks.hosting = [this]() { return simulate; };
  g_modHooks.cmdBlockGet = [this](ivec3 p, Json& out) {
    const cmd::CmdBlock* b = cmds ? cmds->blocks.get(p) : nullptr;
    if (!b) return false;
    out = b->toJson();
    return true;
  };
  g_modHooks.cmdBlockSet = [this](ivec3 p, const Json& j) {  // (only what it names changes; the host's blocks only)
    if (!cmds || !simulate || !world || !cmds->blocks.isBlock(world->get(p))) return false;
    const cmd::CmdBlock* b = cmds->blocks.get(p);
    Json cur = b ? b->toJson() : Json::object();
    for (auto& e : j.o) cur[e.first] = e.second;
    cmds->blocks.set(p, cmd::CmdBlock::fromJson(cur));
    return true;
  };
  if (g_mods) g_mods->lua.worldLoaded();
  return true;
}

// Auto exposure. Eight rays a frame from the camera through spread-out points of the screen (a different set
// every frame) read the light on the faces they land on (the sky's own brightness where they land on nothing).
// The exposure brings the log average of the last 96 readings toward what a sunny day gives, partly (eyes do
// not make night into day): a sealed room has no light at all and stays black at any exposure.
void Game::meterExposure(float dt) {
  if (!world || ren.testClock >= 0) return;  // (tests comparing frames: it stands still with the clock)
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
  cmds.reset();  // (what it was still doing stops where it got to)
  cmdEnv_.reset();
  sim->onIgnite = nullptr;
  blasts.clear();
  blasts.onFx = nullptr;
  blasts.onEdits = nullptr;
  blasts.onDone = nullptr;
  fx_.clear();
  fx_.lightAt = nullptr;
  g_audio.stopAll();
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
  {  // (the app's own hooks outlive the world: the settings mods keep)
    ModHooks keep;
    keep.getSetting = std::move(g_modHooks.getSetting);
    keep.setSetting = std::move(g_modHooks.setSetting);
    g_modHooks = std::move(keep);
  }
  if (g_mods) g_mods->lua.worldClosed();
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
  if (spawnSet) {
    Json sp = Json::array();
    sp.push((double)spawnAt.x);
    sp.push((double)spawnAt.y);
    sp.push((double)spawnAt.z);
    j["spawn"] = sp;
  }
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
  if (cmds && simulate) {
    if (cmds->blocks.parkedCount()) {  // (loose commands whose block no body holds any more are gone)
      std::unordered_set<ivec3, IVec3Hash> homes;
      for (auto& bp : bodies.list()) {
        const BodyShape& sh = *bp->look;
        for (int y = 0; y < sh.size.y; y++)
          for (int z = 0; z < sh.size.z; z++)
            for (int x = 0; x < sh.size.x; x++)
              if (uint32_t c = sh.cells[sh.idx(x, y, z)])
                if (cmds->blocks.isBlock(c)) homes.insert(bp->texel + ivec3(x, y, z));
      }
      std::vector<ivec3> gone;
      for (auto& e : cmds->blocks.parked())
        if (!homes.count(e.first)) gone.push_back(e.first);
      for (ivec3 h : gone) cmds->blocks.dropParked(h);
    }
    writeTextFile(pathJoin(dir, "commandblocks.json"), cmds->blocks.toJson().dump(2));
    writeTextFile(pathJoin(dir, "commands.json"), cmds->stateJson().dump(2));
  }
  savePlayer();
}

void Game::savePlayer() {
  ByteWriter w;
  // 2: the hotbar holds coloured blocks (only then, so the games before colours still read the rest)
  bool painted = false;
  for (uint32_t s : hotbar) {
    const BlockState& st = reg.state(s);
    for (int i = 0; i < st.n; i++) painted |= st.l[i].painted();
  }
  w.u8(painted ? 2 : 1);
  w.f32(player.pos.x); w.f32(player.pos.y); w.f32(player.pos.z);
  w.f32(player.yaw); w.f32(player.pitch);
  w.u8(player.flying);
  w.u8((uint8_t)selected);
  w.u8((uint8_t)mode);
  for (uint32_t s : hotbar) world->writeState(w, s);
  pad.write(w);
  writeFile(pathJoin(dir, "player.bin"), w.buf.data(), w.buf.size());
}

void Game::loadPlayer() {
  std::vector<uint8_t> data;
  if (!readFile(pathJoin(dir, "player.bin"), data)) return;
  ByteReader r(data);
  const int ver = r.u8();
  if (ver != 1 && ver != 2) return;
  player.pos.x = r.f32(); player.pos.y = r.f32(); player.pos.z = r.f32();
  player.yaw = r.f32(); player.pitch = r.f32();
  player.flying = r.u8() != 0;
  selected = std::clamp<int>(r.u8(), 0, 8);
  mode = (ToolMode)std::clamp<int>(r.u8(), 0, kToolModes - 1);
  for (auto& s : hotbar) s = world->readState(r);
  if (r.err) { player.pos = vec3(0, 0, 0); return; }
  if (r.pos < r.n) pad.read(r);  // (older saves end before the pad)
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

vec3 Game::spawnPoint() const {
  if (spawnSet) return spawnAt;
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
  return vec3(bx + 0.5f, (float)std::max(by, sea) + 2.0f, bz + 0.5f);
}

void Game::findSpawn() {
  player.pos = spawnPoint();
  player.vel = vec3(0, 0, 0);
  ready = false;
}

void Game::toast(const std::string& s, double secs) {
  toasts.push_back({s, sessionTime + secs});
  while (toasts.size() > 4) toasts.pop_front();
}
void Game::addChat(const std::string& sIn, int kind) {
  // (a very long line, a whole pasted build, shows its start: it runs in full)
  const size_t kShown = 600;
  std::string cut;
  if (sIn.size() > kShown) {
    size_t n = kShown;
    while (n > 0 && ((unsigned char)sIn[n] & 0xC0) == 0x80) n--;
    cut = sIn.substr(0, n) + " ... (" + cmd::fmtCount((int64_t)(sIn.size() - n)) + " more letters)";
  }
  const std::string& s = cut.empty() ? sIn : cut;
  if (kind == 4) {  // a command as typed: one line, its words in their colours
    ChatLine l{s, sessionTime, kind, {}};
    cmd::ParseOpts o;
    o.isDefinition = [this](const std::string& n) { return isDefName(n); };
    cmd::ScriptP sc = cmd::parse(reg, s, o);
    cmd::highlight(*sc, reg, l.runs);
    chat.push_back(std::move(l));
  } else {
    size_t a = 0;
    while (a <= s.size()) {  // a line each
      size_t b = s.find('\n', a);
      if (b == std::string::npos) b = s.size();
      chat.push_back({s.substr(a, b - a), sessionTime, kind, {}});
      a = b + 1;
    }
  }
  while (chat.size() > 200) chat.pop_front();
}

void Game::openChat(const std::string& with) {
  chatOpen = true;
  chatEd.history = &chatHistory;
  chatEd.isDefinition = [this](const std::string& n) { return isDefName(n); };
  fillCompleteCtx(chatEd.ctx);  // what suggestions know: the players, your variables, what you hold and look at
  chatEd.setText(with, reg);
}

bool Game::chatEscape() { return chatOpen && chatEd.escape(); }

// ------------------------------------------------------------------ commands
void Game::runCommand(const std::string& line) {
  addChat(line, 4);
  if (!simulate) {  // a visitor: the host runs it
    if (onCommandSend) onCommandSend(line);
    else addChat("Commands run where the world is simulated, and that is not here", 2);
    return;
  }
  if (cmds) cmds->run(line, 0);
}

void Game::runVisitorCommand(int id, const std::string& line) {
  if (cmds) cmds->run(line, id);
}

void Game::applyPlayerDo(const PlayerDo& d) {
  switch (d.what) {
    case PlayerDo::TP: {
      player.pos = d.pos;
      player.vel = vec3(0, 0, 0);
      player.eyeSmooth = 0;
      ivec3 c(ifloor(d.pos.x) >> CS_BITS, ifloor(d.pos.y) >> CS_BITS, ifloor(d.pos.z) >> CS_BITS);
      if (!world->chunkReady(c)) ready = false;
      break;
    }
    case PlayerDo::FLY:
      player.flying = d.on;
      if (d.on) player.vel = vec3(0, 0, 0);
      break;
    case PlayerDo::LOOK:
      player.yaw = d.yaw;
      player.pitch = std::clamp(d.pitch, -1.55f, 1.55f);
      break;
    case PlayerDo::GIVE:
      if (d.slot >= 0 && d.slot < 9) {
        hotbar[d.slot] = d.state;
        selected = d.slot;
      } else {
        hotbar[selected] = d.state;
      }
      break;
    default: break;
  }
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
// The orientation a block gets from the face it is placed against (never from where the camera looks):
// upright models stand on the ground facing +Z, against the side of a block they face away from it, and with
// flip they hang upside down from a ceiling or the upper half of a side; attached ones point out of the face.
// How a block is placed before the pad turns it: it stands on the face it is placed on (upright models stay upright
// on walls, and hang upside down from ceilings and the upper half of a side), and its front (a stair's low step) faces
// out of a wall, or on the ground and ceilings, toward you (`facing`: the side face nearest to pointing at you).
static int frontFace(const RayHit& h, int facing) { return h.face != 2 && h.face != 3 ? h.face : facing; }
static int baseRot(const Registry& reg, const BlockState& st, const RayHit& h, ivec3 target, bool padTurns, int facing) {
  const ModelDef& m = reg.model(st.l[0].model);
  bool side = h.face != 2 && h.face != 3;
  switch (m.rule) {
    case PlaceRule::None: return st.l[0].rot;
    case PlaceRule::Random4:
      if (padTurns) return 0;  // turned by hand: as turned, not at random
      return orientationFrom(2, 4) + (int)(hash3i(target.x, target.y, target.z, 77) & 3);
    case PlaceRule::Upright: {
      int up = 2;
      if (m.flip) {
        float fy = h.point.y - std::floor(h.point.y);
        if (h.face == 3 || (side && fy > 0.5f && h.boundaryFace)) up = 3;
      }
      return orientationFrom(up, frontFace(h, facing));
    }
    case PlaceRule::Attach: return orientationFrom(h.face, side ? 2 : facing);
  }
  return 0;
}

// the side face of a block nearest to pointing at you (the way you look, snapped to the world's axes, reversed)
int Game::facingFace() const {
  ivec3 f = PlacePad::forwardAxis(cam.forward());
  return f.x > 0 ? 1 : f.x < 0 ? 0 : f.z > 0 ? 5 : 4;
}

std::vector<Game::Piece> Game::placement(uint32_t item, const RayHit& h, ivec3 target, bool usePad) const {
  std::vector<Piece> out = placementAsIs(item, h, target, usePad);
  // a builder of an arch, a column or a moulding placed other than upright: a framed builder (arch/framed.h)
  if (reg.state(item).n == 1)
    for (const Piece& pc : out)
      if (pc.n) {
        if (framedPlaced(reg, pc.l[0])) {
          const int fm = reg.twin(framedBase(reg, pc.l[0]), Twin::Framed);
          for (Piece& q : out)
            for (int i = 0; i < q.n && fm >= 0; i++) q.l[i].model = (uint16_t)fm;
        }
        break;
      }
  return out;
}

std::vector<Game::Piece> Game::placementAsIs(uint32_t item, const RayHit& h, ivec3 target, bool usePad) const {
  std::vector<Piece> out;
  const BlockState& st = reg.state(item);
  if (!st.n) return out;
  const bool real = reg.model(st.l[0].model).natural != 16;  // (a real-size model: always a sized block turn)
  bool turned = (usePad && !pad.identity()) || real;
  int facing = facingFace();
  int rot = baseRot(reg, st, h, target, turned && !pad.turnIsIdentity(), facing);
  Layer ls[MAX_LAYERS];
  for (int i = 0; i < st.n; i++) {
    ls[i] = st.l[i];
    ls[i].rot = (uint8_t)rot;
    ls[i].xf = 0;
  }
  if (!turned) {
    Piece pc;
    pc.cell = target;
    pc.n = st.n;
    for (int i = 0; i < st.n; i++) pc.l[i] = ls[i];
    out.push_back(pc);
    return out;
  }
  // the pad's turn is yours (right, up, away from you): in the block's own frame
  Xform x = usePad ? pad.xformIn(orientation(rot), orientation(orientationFrom(2, frontFace(h, facing)))) : Xform();
  x = reg.withNatural(st.l[0].model, x);
  Layer probe = ls[0];
  probe.xf = reg.internXform(x);
  probe = reg.canonical(probe);
  if (!probe.xf) {  // a quarter turn: just another orientation
    Piece pc;
    pc.cell = target;
    pc.n = st.n;
    for (int i = 0; i < st.n; i++) { pc.l[i] = ls[i]; pc.l[i].rot = probe.rot; }
    out.push_back(pc);
    return out;
  }
  // the cells the block reaches, one piece each (the tapped cell's first, even if the block left it)
  return blockPieces(reg, ls, st.n, x, target);
}

uint32_t Game::orientedState(uint32_t item, const RayHit& h, vec3, ivec3 target) const {
  auto ps = placement(item, h, target);
  if (ps.empty() || !ps[0].n) return 0;
  return reg.internLayers(ps[0].l, ps[0].n);
}

// Puts a block's pieces into the world. The tapped cell takes its piece as the new block (inside: as more layers);
// the cells a bigger block reaches take theirs where there is room: into empty cells, as more layers elsewhere,
// and not at all inside full cubes (they would not show).
bool Game::placePieces(const std::vector<Piece>& ps, bool inside, bool fixed) {
  if (ps.empty()) return false;
  std::vector<std::pair<ivec3, uint32_t>> sets;
  for (size_t k = 0; k < ps.size(); k++) {
    const Piece& pc = ps[k];
    uint32_t cur = world->get(pc.cell);
    uint32_t res = 0;
    if (k == 0 && !inside) {
      if (!pc.n) continue;
      res = reg.internLayers(pc.l, pc.n);
      const BlockState& cs = reg.state(cur);  // (where a framed builder went into a build: it stays)
      for (int i = 0; i < cs.n && res; i++)
        if (framedKind(reg, cs.l[i]) == Twin::Marker && reg.fits(res, cs.l[i])) res = reg.withLayer(res, cs.l[i]);
    } else {
      if (!pc.n) continue;
      if (k > 0 && replaceable(reg, cur)) res = reg.internLayers(pc.l, pc.n);
      else {
        if (k > 0 && cur && (reg.state(cur).flags & SF_FULL_OPAQUE)) continue;
        res = cur;
        for (int i = 0; i < pc.n && res; i++) res = reg.fits(res, pc.l[i]) ? reg.withLayer(res, pc.l[i]) : 0;  // (the layer budget)
        if (!res || res == cur) {
          if (k == 0) { toast("No room inside"); return false; }
          continue;
        }
      }
    }
    sets.push_back({pc.cell, res});
  }
  return commitPlace(sets, fixed);
}

bool Game::commitPlace(std::vector<std::pair<ivec3, uint32_t>> sets, bool fixed) {
  if (sets.empty()) return false;
  if (fixed)
    for (auto& e : sets) e.second = reg.withFixed(e.second, true);  // (the pad's Static: it stays where it is put)
  // never place into the player
  AABB pb = player.box();
  std::vector<AABB> boxes;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) return false;
  }
  if (g_mods)
    for (auto& e : sets)
      if (!g_mods->lua.place(e.first, e.second)) return false;
  bool any = false;
  for (auto& e : sets) any = world->set(e.first, e.second) || any;
  if (any && simulate && cmds) cmds->event("place", 0, sets[0].first, sets[0].second, "");  // (behaviours, the game log)
  return any;
}

// ------------------------------------------------------------------ undo by hand
// What one hand action changed is one undo step: "place stone", "break oak planks" (the history's words)
static std::string handLabel(const Registry& reg, const std::vector<uint32_t>& was, const std::vector<uint32_t>& now) {
  auto name = [&](uint32_t s) {
    const BlockState& st = reg.state(s);
    std::string n = st.n ? reg.tex(st.l[0].texA).name : std::string("block");
    std::replace(n.begin(), n.end(), '_', ' ');
    return n;
  };
  for (size_t i = 0; i < now.size(); i++)
    if (now[i] && now[i] != was[i]) return "place " + name(now[i]);
  for (size_t i = 0; i < was.size(); i++)
    if (was[i]) return "break " + name(was[i]);
  return "hand edit";
}

void Game::handSaw(ivec3 p, uint32_t was, uint32_t now) {
  auto it = hand_.at.find(p);
  if (it != hand_.at.end()) {  // (a cell changed twice: it was what it held first)
    hand_.now[it->second] = now;
    return;
  }
  hand_.at.emplace(p, hand_.cells.size());
  hand_.cells.push_back(p);
  hand_.was.push_back(was);
  hand_.now.push_back(now);
  if (cmds)
    if (const cmd::CmdBlock* cb = cmds->blocks.get(p)) hand_.cbWas.push_back({p, std::make_shared<cmd::CmdBlock>(*cb)});
}

void Game::handEnd() {
  if (--hand_.depth > 0) return;
  HandEdit h = std::move(hand_);
  hand_ = HandEdit();
  bool any = false;
  for (size_t i = 0; i < h.cells.size(); i++) any |= h.was[i] != h.now[i];
  if (!any) return;
  handAt = sessionTime;
  if (!simulate) return;  // (a visitor's: the host keeps it when the edits reach it)
  keepHand(0, h.cells, h.was, h.now, &h.cbWas, h.label.empty() ? nullptr : &h.label);
}

void Game::keepHand(int session, const std::vector<ivec3>& cells, const std::vector<uint32_t>& was,
                    const std::vector<uint32_t>& now, const std::vector<std::pair<ivec3, std::shared_ptr<const cmd::CmdBlock>>>* cbWas,
                    const std::string* label) {
  if (!cmds) return;
  auto r = std::make_shared<cmd::UndoRec>();
  for (size_t i = 0; i < cells.size() && i < was.size() && i < now.size(); i++)
    if (was[i] != now[i]) {
      r->cells.push_back(cells[i]);
      r->was.push_back(was[i]);
      r->now.push_back(now[i]);
    }
  if (r->cells.empty()) return;
  r->label = label ? *label : handLabel(reg, r->was, r->now);
  static uint64_t seq = 0;
  r->group = "\x01hand " + std::to_string(++seq);  // (each its own step: never joined to the last)
  if (cbWas)  // (a command block broken by hand gets its commands back with undo)
    for (auto& c : *cbWas) {
      r->cbWas.push_back(c);
      const cmd::CmdBlock* nowB = cmds->blocks.get(c.first);
      r->cbNow.push_back({c.first, nowB ? std::make_shared<cmd::CmdBlock>(*nowB) : nullptr});
    }
  cmds->keepUndo(session, r);
}

void Game::undoHand(bool redo) {
  undoShown_ = sessionTime;
  const std::string line = redo ? "redo" : "undo";
  if (!simulate) {  // (a visitor: the host keeps their steps, and runs it as them)
    if (onCommandSend) onCommandSend(line);
    return;
  }
  if (cmds) cmds->run(line, 0);
}

size_t Game::buildEdit(const std::vector<std::pair<ivec3, uint32_t>>& sets, const std::string& label) {
  if (!world || sets.empty()) return 0;
  if (buildSurvival) {  // (the tools check first and say why; this holds for anything that comes this way)
    const std::string why = checkAction(sets, player.eye(), 1, 0.5f);
    if (!why.empty()) {
      toast("Survival: " + why);
      return 0;
    }
  }
  HandScope hand(*this);
  if (!label.empty()) hand_.label = label;
  size_t n = 0;
  if (sets.size() <= 2048) {  // (the normal path: bodies, light near each, the network)
    for (auto& e : sets) n += world->set(e.first, e.second) ? 1 : 0;
    return n;
  }
  // in bulk: one lock per chunk, then what each cell's change would have told
  std::vector<uint8_t> applied;
  std::vector<uint32_t> old;
  world->setBulk(sets, nullptr, &applied, &old);
  std::vector<std::pair<ivec3, uint32_t>> done;
  std::vector<uint32_t> was;
  std::vector<ivec3> plain, glow;
  done.reserve(sets.size());
  for (size_t i = 0; i < sets.size(); i++) {
    if (i >= applied.size() || !applied[i] || old[i] == sets[i].second) continue;
    const ivec3 p = sets[i].first;
    const uint32_t a = old[i], b = sets[i].second;
    done.push_back(sets[i]);
    was.push_back(a);
    handSaw(p, a, b);
    bool g = (a && (reg.state(a).flags & SF_EMISSIVE)) || (b && (reg.state(b).flags & SF_EMISSIVE));
    (g ? glow : plain).push_back(p);
    if (simulate) sim->wake(p);
    if (cmds) cmds->blocks.cellChanged(p, b);
    if (onWorldEdit) onWorldEdit(p, b);
  }
  if (done.empty()) return 0;
  bodies.onSimEdits(done, was);
  if (!plain.empty()) lighting.onBlocksChanged(plain);
  if (!glow.empty()) lighting.onBlocksChanged(glow, 28.0f);
  return done.size();
}

// ------------------------------------------------------------------ powers and survival building
std::string Game::checkAction(const std::vector<std::pair<ivec3, uint32_t>>& sets, vec3 eye, int copies, float slack) const {
  const build::ActionSize a = build::measure(sets, eye, copies);
  build::Limits L = limits();
  L.reach += slack;
  return build::check(L, a);
}

bool Game::replacing(uint32_t item) const {
  if (!powers.replace) return false;
  const BlockState& is = reg.state(item);
  return !(is.n && framedKind(reg, is.l[0]) == Twin::Framed);  // (a framed builder goes where its group says)
}

bool Game::airHit(vec3 o, vec3 d, float nearest, RayHit& out) const {
  if (!powers.air) return false;
  const float dist = airDistance();
  if (nearest <= dist || dist < 1.0f) return false;
  d = normalize(d);
  const vec3 p = o + d * dist;
  const ivec3 t((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z));
  int f = 0;  // (the face of the cell before it that looks most toward the eye)
  for (int k = 1; k < 6; k++)
    if (-dot(DIRS[k].f(), d) > -dot(DIRS[f].f(), d)) f = k;
  out = RayHit();
  out.hit = true;
  out.face = f;
  out.cell = t - DIRS[f];
  out.layer = 0;
  out.point = t.f() + vec3(0.5f, 0.5f, 0.5f) - DIRS[f].f() * 0.5f;
  out.t = dist;
  out.boundaryFace = true;
  return true;
}

// Fast: placing or breaking again wherever the aim moves while the button or finger is held. Never on what this hold
// did: a block it placed is not built on (that would stack toward the eye), a hole it dug not dug through.
bool Game::fastAct(vec3 o, vec3 d, bool place) {
  if (!world || !ready) return false;
  d = normalize(d);
  RayHit wh = world->raycast(o, d, reach());
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
  if (bh.hit && (!wh.hit || bh.t < wh.t)) return false;  // (loose bodies: taps only)
  if (place) {
    const uint32_t item = tool ? tool->nextTapItem() : hotbar[selected];
    if (!item) return false;
    RayHit air;
    ivec3 t;
    if (airHit(o, d, wh.hit ? wh.t : 1e9f, air)) t = air.cell + DIRS[air.face];
    else {
      if (!wh.hit || fastDone_.count(wh.cell)) return false;
      const bool intoPlant = softPlant(reg, world->get(wh.cell)) && !softPlant(reg, item);
      t = replacing(item) || intoPlant ? wh.cell : wh.cell + DIRS[wh.face];
    }
    if (fastDone_.count(t)) return false;
    fastDone_.insert(t);
    const bool ok = placeAt(o, d, item, ToolMode::Place);
    if (ok && tool) tool->tapDone();
    return ok;
  }
  if (!wh.hit || fastDone_.count(wh.cell) || fastDone_.count(wh.cell + DIRS[wh.face])) return false;
  fastDone_.insert(wh.cell);
  return breakAt(o, d, false);
}

int Game::fastSweep(vec3 o, vec3 d0, vec3 d1, int steps, bool place) {
  fastDone_.clear();
  int n = 0;
  steps = std::clamp(steps, 1, 4096);
  for (int k = 0; k <= steps; k++) {
    const float t = (float)k / (float)steps;
    n += fastAct(o, d0 * (1 - t) + d1 * t, place) ? 1 : 0;
  }
  fastDone_.clear();
  return n;
}

// A builder of a self-building arch just placed: its group built into the arch it makes (see arch/archfit.h), unless
// that would close on you
void Game::buildArches(ivec3 cell) {
  std::string why;
  auto sets = archBuild(reg, [&](ivec3 c) { return world->get(c); }, cell, &why);
  if (sets.empty()) {
    if (!why.empty()) toast(why);
    return;
  }
  AABB pb = player.box();
  std::vector<AABB> boxes;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) {
        toast("Step out of the arch to let it build");
        return;
      }
  }
  for (auto& e : sets) world->set(e.first, e.second);
}

// A column block just placed: its group built into the columns it makes (see arch/columnfit.h), unless one would
// stand where you are
void Game::buildColumns(ivec3 cell) {
  auto sets = columnBuild(reg, [&](ivec3 c) { return world->get(c); }, cell, ColumnChange::Placed);
  if (sets.empty()) return;
  AABB pb = player.box();
  std::vector<AABB> boxes;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) {
        toast("Step out of the column to let it build");
        return;
      }
  }
  for (auto& e : sets) world->set(e.first, e.second);
}

// A ladder block just placed: its stack built into the leaning ladder it makes (see arch/ladderfit.h). A foot that
// would come down where you stand moves you back from the wall, where there is room; if there is none, nothing builds.
void Game::buildLadders(ivec3 cell) {
  auto sets = ladderBuild(reg, [&](ivec3 c) { return world->get(c); }, cell, LadderChange::Placed);
  if (sets.empty()) return;
  ivec3 out(0, 0, 0);  // (the way out of the wall: the placed block's +y)
  {
    const BlockState& st = reg.state(world->get(cell));
    for (int i = 0; i < st.n; i++)
      if (ladderLayer(reg, st.l[i])) {
        const Orientation& o = orientation(st.l[i].rot % 24);
        out = ivec3(o.m[0][1], o.m[1][1], o.m[2][1]);
      }
  }
  const int ax = out.x ? 0 : 2;
  const float sg = (float)(out.x + out.z);
  AABB pb = player.box();
  std::vector<AABB> boxes;
  float push = 0;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) push = std::max(push, sg > 0 ? b.mx[ax] - pb.mn[ax] : pb.mx[ax] - b.mn[ax]);
  }
  if (push > 0) {
    vec3 p = player.pos;
    p[ax] += sg * (push + 0.01f);
    if (!player.fits(*world, &bodies, p, player.height())) {
      toast("Step back from the wall to let the ladder lean");
      return;
    }
    player.pos = p;
  }
  for (auto& e : sets) world->set(e.first, e.second);
}

// A moulding's block just placed: its group built into the mouldings it makes (see arch/profilefit.h), unless one
// would stand where you are
void Game::buildProfiles(ivec3 cell) {
  auto sets = profileBuild(reg, [&](ivec3 c) { return world->get(c); }, cell, ProfileChange::Placed);
  if (sets.empty()) return;
  AABB pb = player.box();
  std::vector<AABB> boxes;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) {
        toast("Step out of the moulding to let it build");
        return;
      }
  }
  for (auto& e : sets) world->set(e.first, e.second);
}

// A framed builder: put where it goes in its group (against the framed builder or the built piece tapped), and its
// group built (see arch/framed.h), unless the build would close on you
bool Game::placeFramed(const Layer& l, ivec3 target, const RayHit& wh, vec3 dir) {
  auto get = [&](ivec3 c) { return world->get(c); };
  ivec3 at;
  std::string why;
  std::vector<Piece> ps = framedPlace(reg, get, l, target, wh.cell, wh.layer, wh.point, wh.face, at, &why, dir);
  if (ps.empty()) {
    if (!why.empty()) toast(why);
    return false;
  }
  const bool marker = framedKind(reg, ps[0].l[0]) == Twin::Marker;
  std::vector<std::pair<ivec3, uint32_t>> sets;
  if (marker) {  // (inside a build: it goes in only with the build it makes)
    const uint32_t withM = reg.withLayer(world->get(at), ps[0].l[0]);
    auto getM = [&](ivec3 c) { return c == at ? withM : world->get(c); };
    sets = framedBuild(reg, getM, at, ps[0].l[0], FramedChange::Placed, &why);
    if (sets.empty()) {
      toast(why.empty() ? "No room there" : why);
      return false;
    }
    bool hasAt = false;
    for (auto& e : sets) hasAt = hasAt || e.first == at;
    if (!hasAt) sets.push_back({at, withM});
  } else {
    auto put = framedPut(reg, get, ps);
    if (put.empty()) {
      toast("No room there");
      return false;
    }
    if (!commitPlace(std::move(put), pad.fixed)) return false;
    sets = framedBuild(reg, get, at, ps[0].l[0], FramedChange::Placed, &why);
    if (sets.empty()) {
      if (!why.empty()) toast(why);
      return true;
    }
  }
  AABB pb = player.box();
  std::vector<AABB> boxes;
  for (auto& e : sets) {
    boxes.clear();
    cellCollision(reg, e.second, e.first.f(), boxes);
    for (auto& b : boxes)
      if (b.overlaps(pb)) {
        toast("Step out of the way to let it build");
        return !marker;
      }
  }
  for (auto& e : sets) world->set(e.first, e.second);
  return true;
}

// Tapping a slab, pane or pillar with one of its family in the same material, on a side it grows from, makes it
// thicker (two slabs make a full block) instead of placing another beside it.
bool Game::thicken(const RayHit& wh, uint32_t item) {
  const BlockState& it = reg.state(item);
  if (it.n != 1 || !wh.hit) return false;
  uint32_t cur = world->get(wh.cell);
  const BlockState& st = reg.state(cur);
  if (wh.layer < 0 || wh.layer >= st.n) return false;
  Layer L = st.l[wh.layer];
  if (L.xf || !L.sameMaterial(it.l[0])) return false;
  int nm = reg.thickerModel(L.model, it.l[0].model);
  if (nm < 0 || nm == L.model) return false;
  int mf = -1;  // the model's own face that was tapped
  for (int f = 0; f < 6; f++)
    if (rotateFace(L.rot, f) == wh.face) mf = f;
  if (mf < 0 || !((reg.model(L.model).growFaces >> mf) & 1)) return false;
  Layer ls[MAX_LAYERS];
  for (int i = 0; i < st.n; i++) ls[i] = st.l[i];
  ls[wh.layer].model = (uint16_t)nm;
  if (nm == reg.modelFull) ls[wh.layer].rot = 0;
  uint32_t res = reg.internLayers(ls, st.n);
  std::vector<AABB> boxes;
  cellCollision(reg, res, wh.cell.f(), boxes);
  AABB pb = player.box();
  for (auto& b : boxes)
    if (b.overlaps(pb)) return true;  // (would grow into the player: nothing happens, nothing else either)
  if (g_mods && !g_mods->lua.place(wh.cell, res)) return true;
  world->set(wh.cell, res);
  if (simulate && cmds) cmds->event("place", 0, wh.cell, res, "");
  return true;
}

// Breaks one layer of a cell (the one tapped, when several models share it). With whole, a layer that is a piece of
// a bigger block takes the whole block's pieces with it; without, the block loses that piece alone (the pieces left
// close themselves where it was: see the mesher's caps).
bool Game::breakLayer(ivec3 cell, int layer, bool whole) {
  uint32_t cur = world->get(cell);
  const BlockState& st = reg.state(cur);
  if (!st.n) return false;
  layer = std::clamp(layer, 0, st.n - 1);
  Layer L = st.l[layer];
  std::vector<std::pair<ivec3, uint32_t>> sets;
  auto without = [&](uint32_t s, int i) { return reg.state(s).n > 1 ? reg.withoutLayer(s, i) : 0u; };
  if (const Twin tk = framedKind(reg, L); tk == Twin::Framed || tk == Twin::Built)  // (a turned or sized build)
    sets = framedBuild(reg, [&](ivec3 c) { return world->get(c); }, cell, L,
                       whole ? FramedChange::BrokeWhole : FramedChange::Broke);
  else if (columnLayer(reg, L))  // (a column's piece: the cell's column goes, and what is left builds again)
    sets = columnBuild(reg, [&](ivec3 c) { return world->get(c); }, cell,
                       whole ? ColumnChange::BrokeWhole : ColumnChange::Broke);
  else if (profileLayer(reg, L))  // (a moulding's piece: the same)
    sets = profileBuild(reg, [&](ivec3 c) { return world->get(c); }, cell,
                        whole ? ProfileChange::BrokeWhole : ProfileChange::Broke);
  else if (ladderLayer(reg, L))  // (a ladder's piece: its row goes, or the whole ladder; what is left builds again)
    sets = ladderBuild(reg, [&](ivec3 c) { return world->get(c); }, cell,
                       whole ? LadderChange::BrokeWhole : LadderChange::Broke);
  const bool built = !sets.empty();
  if (!built) sets.push_back({cell, without(cur, layer)});
  if (!built && L.xf && whole) {
    Xform x = reg.xform(L.xf);
    ivec3 own = cell - ivec3(x.piece[0], x.piece[1], x.piece[2]);
    ivec3 lo, hi;
    reg.blockCells(L, lo, hi);
    for (int pz = lo.z; pz <= hi.z; pz++)
      for (int py = lo.y; py <= hi.y; py++)
        for (int px = lo.x; px <= hi.x; px++) {
          ivec3 c = own + ivec3(px, py, pz);
          if (c == cell) continue;
          uint32_t s = world->get(c);
          const BlockState& cs = reg.state(s);
          for (int i = 0; i < cs.n; i++) {
            const Layer& M = cs.l[i];
            if (!M.xf || M.model != L.model || M.rot != L.rot || !M.sameMaterial(L)) continue;
            const Xform& mx = reg.xform(M.xf);
            if (!mx.sameBlock(x) || mx.piece[0] != px || mx.piece[1] != py || mx.piece[2] != pz) continue;
            sets.push_back({c, without(s, i)});
            break;
          }
        }
  }
  if (g_mods && !g_mods->lua.breakBlock(cell, cur)) return false;
  bool any = false;
  for (auto& e : sets) any = world->set(e.first, e.second) || any;
  if (any && simulate && cmds) cmds->event("break", 0, cell, cur, "");
  return any;
}

// what a tap would place and where (the cell of the block's own first), without placing it
bool Game::previewPlacement(vec3 o, vec3 d, uint32_t item, ToolMode m, std::vector<Piece>& out, ivec3& at) {
  out.clear();
  if (!item || !world || (m != ToolMode::Place && m != ToolMode::Inside)) return false;
  d = normalize(d);
  RayHit wh = world->raycast(o, d, reach());
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
  RayHit air;
  const bool inAir = m == ToolMode::Place && airHit(o, d, std::min(wh.hit ? wh.t : 1e9f, bh.hit ? bh.t : 1e9f), air);
  if (inAir) wh = air;
  else if (!wh.hit || (bh.hit && bh.t < wh.t)) return false;
  if (m == ToolMode::Inside) {
    at = wh.cell;
    out = placement(item, wh, at);
    return !out.empty();
  }
  bool intoPlant = !inAir && softPlant(reg, world->get(wh.cell)) && !softPlant(reg, item);
  at = intoPlant || (replacing(item) && !inAir) ? wh.cell : wh.cell + DIRS[wh.face];
  RayHit wt = wh;
  if (intoPlant) wt.face = 2;
  out = placement(item, wt, at);
  for (const Piece& pc : out)
    if (pc.n) {
      if (framedKind(reg, pc.l[0]) == Twin::Framed) {  // (where it goes in its group)
        const Layer l = pc.l[0];
        out = framedPlace(reg, [&](ivec3 c) { return world->get(c); }, l, at, wt.cell, wt.layer, wt.point, wt.face, at, nullptr, d);
        if (!out.empty() && out[0].n && framedKind(reg, out[0].l[0]) == Twin::Marker) {  // (shown as the builder)
          Layer f = out[0].l[0];
          f.model = l.model;
          const Xform x = f.xf ? reg.xform(f.xf) : Xform();
          f.xf = 0;
          out = blockPieces(reg, &f, 1, x, at);
        }
      }
      break;
    }
  return !out.empty();
}

bool Game::placeAt(vec3 o, vec3 d, uint32_t item, ToolMode m) {
  HandScope hand(*this);  // (all it changes is one undo step)
  d = normalize(d);
  RayHit wh = world->raycast(o, d, reach());
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
  bool onBody = bh.hit && (!wh.hit || bh.t < wh.t);
  RayHit air;  // (Air place: nothing nearer than its distance)
  const bool inAir = m == ToolMode::Place && item && airHit(o, d, std::min(wh.hit ? wh.t : 1e9f, bh.hit ? bh.t : 1e9f), air);
  if (inAir) {
    wh = air;
    onBody = false;
  }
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
      if (onBody) {  // (bodies take the piece in the tapped cell)
        uint32_t s = orientedState(item, asWorld, d, bh.cell + DIRS[bh.face]);
        return s && bodies.place(bh, s);
      }
      if (!wh.hit) return false;
      if (replacing(item) && !inAir) {  // (Replace: what is aimed at goes, the held block takes its cell)
        std::vector<Piece> ps = placement(item, wh, wh.cell);
        if (ps.empty() || !ps[0].n) return false;
        const uint32_t was = world->get(wh.cell);
        if (!breakLayer(wh.cell, wh.layer, true)) return false;
        if (tool) tool->repeatBreak(wh.cell, was, wh.layer, true);
        if (!placePieces(ps, false, pad.fixed)) return true;  // (broken: the undo puts it back)
        if (tool) tool->repeatPlace(ps, item, wh.cell);
        return true;
      }
      if (!inAir && thicken(wh, item)) return true;
      bool intoPlant = !inAir && softPlant(reg, world->get(wh.cell)) && !softPlant(reg, item);
      ivec3 t = intoPlant ? wh.cell : wh.cell + DIRS[wh.face];
      RayHit wt = wh;
      if (intoPlant) wt.face = 2;  // orient as if placed on the ground the plant stands on
      std::vector<Piece> ps = placement(item, wt, t);
      for (const Piece& pc : ps)
        if (pc.n) {
          if (framedKind(reg, pc.l[0]) == Twin::Framed) {
            const bool ok = placeFramed(pc.l[0], t, wt, d);
            if (ok && tool) tool->repeatFramed(item, t, wt, d);  // (the build tools' repeats: again at each)
            return ok;
          }
          break;
        }
      uint32_t cur = world->get(t);
      if (!replaceable(reg, cur) && !archMayReplace(reg, cur, item) && !markersOnly(reg, cur)) return false;
      if (!placePieces(ps, false, pad.fixed)) return false;
      if (tool) tool->repeatPlace(ps, item, t);
      buildArches(t);
      if (const BlockState& ps = reg.state(item); ps.n && reg.model(ps.l[0].model).colPart == (uint8_t)ColPart::Builder)
        buildColumns(t);
      if (const BlockState& ps = reg.state(item); ps.n && reg.model(ps.l[0].model).profPart == (uint8_t)ProfPart::Builder)
        buildProfiles(t);
      if (const BlockState& ps = reg.state(item); ps.n && ladderLayer(reg, ps.l[0])) buildLadders(t);
      return true;
    }
    case ToolMode::Break: {
      if (onBody) return bodies.breakCell(bh);
      if (!wh.hit) return false;
      const uint32_t was = world->get(wh.cell);
      if (!breakLayer(wh.cell, wh.layer, false)) return false;
      if (tool) tool->repeatBreak(wh.cell, was, wh.layer, false);
      return true;
    }
    case ToolMode::Inside: {
      if (!item) return false;
      if (onBody) {
        uint32_t s = orientedState(item, asWorld, d, bh.cell);
        return s && bodies.addLayer(bh, reg.state(s).l[0]);
      }
      if (!wh.hit) return false;
      return placePieces(placement(item, wh, wh.cell), true, pad.fixed);
    }
    case ToolMode::Tweak: {
      if (onBody) {
        toast("Put it down first: a carried or loose block has no panel");
        return false;
      }
      if (!wh.hit) return false;
      openTweak(wh.cell);
      return true;
    }
    case ToolMode::Grab: {
      if (bodies.heldId()) { bodies.release(); return true; }
      if (onBody) { bodies.grabBody(bh.body, std::max(4.0f, bh.t)); return true; }
      if (wh.hit) { bodies.grabWorld(wh.cell, std::max(4.0f, wh.t)); return true; }
      return false;
    }
    case ToolMode::Select: return false;  // (the build tools' Select takes its taps and clicks)
  }
  return false;
}

bool Game::breakAt(vec3 o, vec3 d, bool whole) {
  HandScope hand(*this);
  if (!whole) return placeAt(o, d, 0, ToolMode::Break);
  d = normalize(d);
  RayHit wh = world->raycast(o, d, reach());
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
  if (bh.hit && (!wh.hit || bh.t < wh.t)) return bodies.breakBlock(bh);
  if (!wh.hit) return false;
  const uint32_t was = world->get(wh.cell);
  if (!breakLayer(wh.cell, wh.layer, true)) return false;
  if (tool) tool->repeatBreak(wh.cell, was, wh.layer, true);
  return true;
}

bool Game::aimsAtBigBlock(vec3 o, vec3 d) {
  d = normalize(d);
  RayHit wh = world->raycast(o, d, reach());
  BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
  uint32_t s = 0;
  int layer = 0;
  if (bh.hit && (!wh.hit || bh.t < wh.t)) {
    if (const Body* b = bodies.find(bh.body)) s = b->look->at(bh.cell.x, bh.cell.y, bh.cell.z);
    layer = bh.layer;
  } else if (wh.hit) {
    s = world->get(wh.cell);
    layer = wh.layer;
  }
  const BlockState& st = reg.state(s);
  if (layer < 0 || layer >= st.n || !st.l[layer].xf) return false;
  ivec3 lo, hi;
  reg.blockCells(st.l[layer], lo, hi);
  return lo != hi;
}

void Game::tapAt(float sx, float sy) {
  if (!ready) return;
  vec3 dir = cam.rayDir(sx, sy);
  const uint32_t item = tool && mode == ToolMode::Place ? tool->nextTapItem() : hotbar[selected];  // (Random's pick)
  if (placeAt(player.eye(), dir, item, mode) && tool && mode == ToolMode::Place) tool->tapDone();
}

// ------------------------------------------------------------------ input
void Game::keyDown(int key, bool repeat) {
  if (chatOpen || tweak.open) return;
  if (tool && tool->keyDown(key, repeat)) return;  // (Left Alt: the Build wheel; X, C: a shape's extra points)
  switch (key) {
    case SDLK_W: keyW_ = true; break;
    case SDLK_A: keyA_ = true; break;
    case SDLK_S: keyS_ = true; break;
    case SDLK_D: keyD_ = true; break;
    case SDLK_SPACE: if (!repeat) keyUpTap_ = true; keyUp_ = true; break;
    case SDLK_LSHIFT: case SDLK_RSHIFT: if (!repeat) keyDownTap_ = true; keyDown_ = true; break;
    case SDLK_E: if (!repeat) creative->toggle(); break;
    case SDLK_F: if (!repeat) grabTap_ = true; break;
    case SDLK_Q: if (!repeat) mode = (ToolMode)(((int)mode + 1) % kToolModes); break;
    case SDLK_B: if (!repeat) mode = mode == ToolMode::Select ? modeBeforeSelect : ToolMode::Select; break;  // (Select and back)
    case SDLK_I:  // the panel of the block under the crosshair (a command block's commands, or what any block is)
      if (!repeat && ready) {
        RayHit h = world->raycast(player.eye(), cam.forward(), reach());
        if (h.hit) openTweak(h.cell);
      }
      break;
    case SDLK_T: if (!repeat) openChat(""); break;
    case SDLK_Z:
      if (keyCtrl_) undoHand(keyDown_);  // Ctrl+Z undo, Ctrl+Shift+Z redo (held: again and again)
      else keyZ_ = true;
      break;
    case SDLK_Y: if (keyCtrl_) undoHand(true); break;  // Ctrl+Y redo
    case SDLK_F3: if (!repeat) g_settings.showStats = !g_settings.showStats; break;
    // the rotation pad: up and down tilt, left and right roll (with Ctrl held: turn about the upright axis),
    // , mirrors left-right, . mirrors up-down, Backspace straightens, R opens its settings; / starts a command
    case SDLK_LCTRL: case SDLK_RCTRL: keyCtrl_ = true; break;
    case SDLK_UP: padPress(1); break;
    case SDLK_DOWN: padPress(7); break;
    case SDLK_LEFT: padPress(keyCtrl_ ? 6 : 3); break;
    case SDLK_RIGHT: padPress(keyCtrl_ ? 8 : 5); break;
    case SDLK_SLASH: if (!repeat) openChat("/"); break;
    case SDLK_COMMA: case SDLK_KP_DIVIDE: if (!repeat) padPress(0); break;
    case SDLK_PERIOD: case SDLK_KP_PERIOD: if (!repeat) padPress(2); break;
    case SDLK_BACKSPACE: if (!repeat) padPress(4); break;
    case SDLK_R: if (!repeat) padMenu = !padMenu; break;
    default:
      if (key >= (int)SDLK_1 && key <= (int)SDLK_9) selected = key - (int)SDLK_1;
  }
}
void Game::keyUp(int key) {
  if (tool) tool->keyUp(key);
  switch (key) {
    case SDLK_W: keyW_ = false; break;
    case SDLK_A: keyA_ = false; break;
    case SDLK_S: keyS_ = false; break;
    case SDLK_D: keyD_ = false; break;
    case SDLK_SPACE: keyUp_ = false; break;
    case SDLK_LSHIFT: case SDLK_RSHIFT: keyDown_ = false; break;
    case SDLK_Z: keyZ_ = false; break;
    case SDLK_LCTRL: case SDLK_RCTRL: keyCtrl_ = false; break;
  }
}
bool Game::wantsMouseCapture() const {
  return pcControls && world && ready && !paused && !wantsPause && !chatOpen && !creative->open && !padMenu && !tweak.open &&
         !(tool && tool->wheelOpen());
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
  if (!active) lmbPendingBig_ = rmbPendingCmd_ = false;
  if (active) {
    // a click acts at once; a held button repeats, as in creative block games
    const double kFirst = 0.3, kRepeat = 0.2;
    vec3 o = player.eye(), d = cam.forward();
    // the build tools (a shape or Face chosen in the Build wheel) take both buttons
    const bool toolTook = tool && tool->mouse(lmbClick_, rmbClick_, lmb_, rmb_);
    if (toolTook) lmbPendingBig_ = rmbPendingCmd_ = false;
    if (!toolTook) {
      // a bigger block: a click breaks the piece under the crosshair when the button is let go, a hold the whole block
      if (lmbClick_ && aimsAtBigBlock(o, d)) {
        lmbPendingBig_ = true;
        lmbDownAt_ = sessionTime;
        lmbClick_ = false;
      }
      if (lmbPendingBig_) {
        if (!lmb_) {
          lmbPendingBig_ = false;
          breakAt(o, d, false);
        } else if (sessionTime - lmbDownAt_ >= kBreakHold) {
          lmbPendingBig_ = false;
          breakAt(o, d, true);
          lmbNext_ = sessionTime + kFirst;
        }
      } else if (powers.fast && (lmbClick_ || lmb_)) {  // (Fast: again wherever the aim moves)
        if (lmbClick_) fastDone_.clear();
        fastAct(o, d, false);
      } else if (lmbClick_ || (lmb_ && sessionTime >= lmbNext_)) {
        bool repeat = !lmbClick_;
        lmbNext_ = sessionTime + (lmbClick_ ? kFirst : kRepeat);
        breakAt(o, d, repeat);  // (held: whole blocks)
      }
      // a command block: a click places when the button is let go, holding opens its panel
      if (rmbClick_ && cmds) {
        RayHit h = world->raycast(o, d, reach());
        BodyHit bh = bodies.raycast(o, d, h.hit ? h.t : reach());
        if (h.hit && !(bh.hit && bh.t < h.t) && cmds->blocks.isBlock(world->get(h.cell))) {
          rmbPendingCmd_ = true;
          rmbDownAt_ = sessionTime;
          rmbCell_ = h.cell;
          rmbClick_ = false;
        }
      }
      if (!rmb_) rmbHeldOpen_ = false;
      if (rmbPendingCmd_) {
        if (!rmb_) {
          rmbPendingCmd_ = false;
          if (placeAt(o, d, tool ? tool->nextTapItem() : hotbar[selected], keyZ_ ? ToolMode::Inside : ToolMode::Place) && tool)
            tool->tapDone();
          rmbNext_ = sessionTime + kFirst;
        } else if (sessionTime - rmbDownAt_ >= kBreakHold) {
          rmbPendingCmd_ = false;
          rmbHeldOpen_ = true;  // (the button still held does not place when the panel closes)
          openTweak(rmbCell_);
        }
      } else if (!rmbHeldOpen_ && powers.fast && !keyZ_ && (rmbClick_ || rmb_)) {
        if (rmbClick_) fastDone_.clear();
        fastAct(o, d, true);
      } else if (!rmbHeldOpen_ && (rmbClick_ || (rmb_ && sessionTime >= rmbNext_))) {
        rmbNext_ = sessionTime + (rmbClick_ ? kFirst : kRepeat);
        if (placeAt(o, d, tool ? tool->nextTapItem() : hotbar[selected], keyZ_ ? ToolMode::Inside : ToolMode::Place) && tool)
          tool->tapDone();  // (Random: the next pick)
      }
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
  aimWorld_ = false;
  if (active) {
    vec3 o = player.eye(), d = cam.forward();
    RayHit wh = world->raycast(o, d, reach());
    BodyHit bh = bodies.raycast(o, d, wh.hit ? wh.t : reach());
    const float g = 0.004f;  // (just outside the cell)
    if (bh.hit && (!wh.hit || bh.t < wh.t)) {
      if (Body* b = bodies.find(bh.body)) {
        aimHit_ = true;
        for (int k = 0; k < 8; k++) {
          vec3 c((k & 1) ? 1 + g : -g, (k & 2) ? 1 + g : -g, (k & 4) ? 1 + g : -g);
          aimC_[k] = b->toWorld(bh.cell.f() + c) + b->slide;  // (turned with it, where it is drawn)
        }
      }
    } else if (wh.hit) {
      aimHit_ = true;
      aimWorld_ = true;
      aimCell_ = wh.cell;
      for (int k = 0; k < 8; k++) aimC_[k] = wh.cell.f() + vec3((k & 1) ? 1 + g : -g, (k & 2) ? 1 + g : -g, (k & 4) ? 1 + g : -g);
    }
  }
}
void Game::wheel(float dy) {
  if (creative->open) return;
  if (tool && tool->wheel(dy, keyCtrl_)) return;  // (a shape being drawn: its point nearer or further)
  if (dy < 0) selected = (selected + 1) % 9;
  if (dy > 0) selected = (selected + 8) % 9;
}

void Game::handleWorldPointers(UI& ui, WidgetId worldId) {
  holdRingK_ = -1;
  float sens = 0.0042f * g_settings.sensitivity * (360.0f / std::max(1.0f, (float)std::min(ui.sw, ui.sh))) * 2.2f;
  const bool shaping = tool && (tool->active() || tool->picking());  // (or a repeat's points being set)
  if (fastPointer_ >= 0) {  // (a sweeping finger that went away without a release)
    bool there = false;
    for (auto& p : ui.pointers()) there = there || p.id == fastPointer_;
    if (!there) fastPointer_ = -1;
  }
  for (auto& p : ui.pointers()) {
    if (p.justPressed || p.owner != worldId) continue;
    // the build tools: holding then dragging draws a shape, taps set its points (and are no taps here)
    if (shaping && ready && tool->pointer(p, cam.rayDir(p.x + ui.ox, p.y + ui.oy))) continue;
    // Fast (a power): held still a moment, then dragged, a finger places or breaks along what it sweeps over
    if (powers.fast && ready && !shaping && (mode == ToolMode::Place || mode == ToolMode::Break)) {
      if (fastPointer_ != p.id && fastPointer_ < 0 && !p.moved && !p.released) {
        const double held = nowSeconds() - p.startTime;
        if (held >= kFastHold) {
          fastPointer_ = p.id;
          fastDone_.clear();
        } else if (held > 0.1) {
          holdRingK_ = (float)((held - 0.1) / (kFastHold - 0.1));
          holdRingAt_ = vec2(p.x, p.y);
        }
      }
      if (fastPointer_ == p.id) {
        fastAct(player.eye(), cam.rayDir(p.x + ui.ox, p.y + ui.oy), mode == ToolMode::Place);
        if (p.released) fastPointer_ = -1;
        continue;  // (no looking around, and its release is no tap)
      }
    }
    if (p.moved) {
      player.yaw += p.dx * sens;
      player.pitch -= p.dy * sens * (g_settings.invertY ? -1.0f : 1.0f);
      player.pitch = clampf(player.pitch, -1.55f, 1.55f);
    }
    // Break: holding still breaks the whole block (a bigger one with all its pieces); a tap one voxel's worth
    if (mode == ToolMode::Break && ready && !shaping && !powers.fast && !p.released && !p.moved && holdBrokePointer_ != p.id) {
      double held = nowSeconds() - p.startTime;
      if (held >= kBreakHold) {
        holdBrokePointer_ = p.id;
        breakAt(player.eye(), cam.rayDir(p.x + ui.ox, p.y + ui.oy), true);
      } else if (held > 0.12) {
        holdRingK_ = (float)((held - 0.12) / (kBreakHold - 0.12));
        holdRingAt_ = vec2(p.x, p.y);
      }
    }
    if (p.released) {
      bool held = holdBrokePointer_ == p.id;
      if (held) holdBrokePointer_ = -1;
      if (!p.moved && !held && !shaping) tapAt(p.x + ui.ox, p.y + ui.oy);  // UI coordinates -> framebuffer pixels
    }
  }
}

// ------------------------------------------------------------------ rotation pad
// Buttons 0..8, row by row: mirror left-right, tilt away, mirror up-down / roll left, the block, roll right /
// turn left, tilt toward, turn right. The axes are yours (see PlacePad): blocks are placed facing you.
void Game::padPress(int b) {
  const ivec3 F(0, 0, -1), Rt(1, 0, 0), U(0, 1, 0);
  float st = (float)pad.step;
  if (bodies.heldId()) {
    // carrying something: the pad turns it (in your frame, as it turns blocks); it cannot be mirrored
    if (b == 4) {
      holdBaseQ_ = vec4(0, 0, 0, 1);
      holdYaw_ = 0;
    } else {
      ivec3 ax;
      float deg;
      switch (b) {
        case 1: ax = Rt; deg = -st; break;
        case 3: ax = F; deg = -st; break;
        case 5: ax = F; deg = st; break;
        case 6: ax = U; deg = -st; break;
        case 7: ax = Rt; deg = st; break;
        case 8: ax = U; deg = st; break;
        default: toast("Carried things can't be mirrored"); return;
      }
      // your frame in the world: x to your right, y up, z toward you
      float yw = player.yaw;
      vec3 right(std::cos(yw), 0, std::sin(yw)), back(-std::sin(yw), 0, std::cos(yw));
      vec3 wa = right * (float)ax.x + vec3(0, (float)ax.y, 0) + back * (float)ax.z;
      vec4 W = qaxis(wa, deg * PI / 180.0f);
      // the turn so far is Y * base (Y: the steps you turned); W after it is Y * (Y^-1 W Y) * base
      float stepRad = (float)pad.step * PI / 180.0f;
      vec4 Y = qaxis(vec3(0, 1, 0), -std::round(holdYaw_ / stepRad) * stepRad);
      holdBaseQ_ = qnorm(qmul(qinv(Y), qmul(W, qmul(Y, holdBaseQ_))));
    }
    holdTryAt_ = 0;
    updateHeldTurn();
    return;
  }
  switch (b) {
    case 0: pad.flip(Rt); break;
    case 1: pad.turn(Rt, -st); break;  // the top away from you
    case 2: pad.flip(U); break;
    case 3: pad.turn(F, -st); break;   // counterclockwise as you see it
    case 4: pad.resetTurn(); break;
    case 5: pad.turn(F, st); break;
    case 6: pad.turn(U, -st); break;   // the side facing you goes left
    case 7: pad.turn(Rt, st); break;
    case 8: pad.turn(U, st); break;
    default: return;
  }
  pad.shownAt = sessionTime;
}

// Lights that move: glowing blocks in loose bodies (carried, falling or lying about: their light is not in the path
// tracer's world) and the flashes of explosions. Each body's glowing cells are gathered once per shape, in clusters
// of 8 x 8 x 8 cells; every frame the strongest near the camera are handed to the renderer.
void Game::addFlash(vec3 pos, vec3 col, float reach, double dur) { flashes_.push_back({pos, col, reach, sessionTime, dur}); }

// The light around a point, as smoke there would be lit: what the faces around it give off (six rays), the sky where
// a ray meets nothing, and the sun if it is in view.
vec3 Game::lightNear(vec3 p) {
  if (!world) return vec3(0.5f, 0.5f, 0.5f);
  static const vec3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  vec3 sum(0, 0, 0);
  for (const vec3& d : dirs) {
    RayHit h = world->raycast(p, d, 40.0f, false);
    if (h.hit) {
      vec3 L;
      if (lighting.lightAt(h.cell, h.face, L)) {
        vec3 a = reg.state(world->get(h.cell)).albedo;
        sum += vec3(L.x * a.x, L.y * a.y, L.z * a.z);
      }
    } else {
      vec3 sc = sky.skyColor(d);
      sum += vec3(sc.x * sc.x, sc.y * sc.y, sc.z * sc.z) * 1.6f;
    }
  }
  vec3 L = sum * (1.0f / 3.0f);  // (each ray stands for a sixth of the sphere; smoke scatters light from all of it)
  if (sky.sunDir.y > 0 && !world->raycast(p, sky.sunDir, 400.0f, false).hit) L += sky.sunColor * 0.8f;
  return L;
}

// A fuse lit or a blast, here: light, fire, smoke, debris and sound now; the push and the shaking when the shock
// arrives (it travels at the speed of sound, 343 m/s: a blast 100 m away is felt a third of a second after its flash)
void Game::showBlastFx(const BlastFx& fx) {
  fx_.blast(fx);
  if (fx.kind == BlastFx::Fuse) {
    g_audio.fuse(fx.pos, fx.fuse, fx.nuclear, fx.seed);
    return;
  }
  g_audio.blast(fx.pos, fx.energy, fx.nuclear, fx.seed);
  float R = std::max(fx.reach, 4.0f);
  float k = std::cbrt(std::max(fx.energy, 1.0f));
  if (fx.nuclear) {
    addFlash(fx.pos, vec3(260.0f, 220.0f, 170.0f) * (k / 4.0f), std::min(R * 6.0f, 600.0f), 0.5);  // the first instant
    addFlash(fx.pos + vec3(0, R * 0.3f, 0), vec3(120.0f, 60.0f, 18.0f) * (k / 4.0f), std::min(R * 4.0f, 400.0f), 4.0);
  } else {
    addFlash(fx.pos, vec3(40.0f, 28.0f, 15.0f) * k, R * 3.0f + 8.0f, 0.55 + 0.1 * k);
  }
  float dm = length(player.eye() - fx.pos) / (float)VOXELS_PER_METER;
  shocks_.push_back({fx.pos, R, fx.energy, fx.nuclear, sessionTime + dm / 343.0});
}

void Game::gatherDynLights() {
  struct Cand { Renderer::DynLight L; float score; };
  std::vector<Cand> cands;
  const vec3 eye = cam.pos;
  auto consider = [&](vec3 p, vec3 col, float reach) {
    float d = length(p - eye);
    if (d > reach + 64.0f) return;
    float lum = col.x * 0.3f + col.y * 0.59f + col.z * 0.11f;
    cands.push_back({{p, col, reach}, lum / (1.0f + d * d * 0.02f)});
  };
  const float kBodyReach = 24.0f;
  std::unordered_set<uint32_t> seen;
  for (auto& bp : bodies.list()) {
    const Body& b = *bp;
    seen.insert(b.id);
    BodyGlow& g = bodyGlow_[b.id];
    if (g.version != b.meshVersion || g.look != b.look.get()) {
      g.version = b.meshVersion;
      g.look = b.look.get();
      g.lights.clear();
      const BodyShape& S = *b.look;
      std::unordered_map<uint32_t, std::pair<vec3, vec3>> acc;  // cluster: weighted position sum, light
      for (int y = 0; y < S.size.y; y++)
        for (int z = 0; z < S.size.z; z++)
          for (int x = 0; x < S.size.x; x++) {
            uint32_t st = S.cells[S.idx(x, y, z)];
            if (!st) continue;
            const BlockState& bs = reg.state(st);
            if (!(bs.flags & SF_EMISSIVE)) continue;
            vec3 em = (bs.flags & SF_EMIT_VARIES) ? reg.emissionAt(st, b.texel + ivec3(x, y, z)) : bs.emission;
            float w = em.x + em.y + em.z;
            if (w < 1e-4f) continue;
            auto& a = acc[(uint32_t)(x >> 3) | ((uint32_t)(y >> 3) << 10) | ((uint32_t)(z >> 3) << 20)];
            a.first += (vec3((float)x, (float)y, (float)z) + vec3(0.5f, 0.5f, 0.5f)) * w;
            a.second += em;
          }
      for (auto& kv : acc) {
        float w = kv.second.second.x + kv.second.second.y + kv.second.second.z;
        g.lights.push_back({kv.second.first / w, kv.second.second});
      }
    }
    for (auto& l : g.lights) consider(b.toWorld(l.first) + b.slide, l.second, kBodyReach);
  }
  for (auto it = bodyGlow_.begin(); it != bodyGlow_.end();) it = seen.count(it->first) ? std::next(it) : bodyGlow_.erase(it);
  // explosions: a bright flash that fades out
  for (size_t i = 0; i < flashes_.size();) {
    const Flash& f = flashes_[i];
    float t = (float)((sessionTime - f.t0) / f.dur);
    if (t >= 1) { flashes_.erase(flashes_.begin() + (long)i); continue; }
    float k = (1 - t) * (1 - t);
    Cand c{{f.pos, f.col * k, f.reach}, 1e6f * k};  // (always first)
    cands.push_back(c);
    i++;
  }
  // burning fuses, a nuclear cloud's fireball
  {
    std::vector<Effects::Light> fl;
    fx_.lights(fl);
    for (auto& l : fl) consider(l.pos, l.col, l.reach);
  }
  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
  std::vector<Renderer::DynLight> out;
  for (size_t i = 0; i < cands.size() && i < (size_t)Renderer::kMaxDyn; i++) out.push_back(cands[i].L);
  ren.setDynLights(out);
}

vec4 Game::heldWantQ() const {
  float stepRad = (float)std::max(1, pad.step) * PI / 180.0f;
  // turning right turns it clockwise seen from above (about -y), so the side that faced you keeps facing you
  vec4 Y = qaxis(vec3(0, 1, 0), -std::round(holdYaw_ / stepRad) * stepRad);
  return qnorm(qmul(Y, holdBaseQ_));
}

void Game::updateHeldTurn() {
  uint32_t held = bodies.heldId();
  if (held != holdTurnBody_) {
    holdTurnBody_ = held;
    const Body* hb = held ? bodies.find(held) : nullptr;
    holdBaseQ_ = hb && hb->turned ? hb->q : vec4(0, 0, 0, 1);
    holdSent_ = holdBaseQ_;
    holdYaw_ = 0;
    holdLastYaw_ = player.yaw;
    holdTryAt_ = 0;
  }
  if (!held) return;
  float dy = player.yaw - holdLastYaw_;
  dy = std::remainder(dy, 2 * PI);
  holdYaw_ += dy;
  holdLastYaw_ = player.yaw;
  vec4 want = heldWantQ();
  const Body* hb = bodies.find(held);
  vec4 has = hb ? (hb->turned ? hb->q : vec4(0, 0, 0, 1)) : want;
  auto differ = [](vec4 a, vec4 b) {
    float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);  // (q and -q are the same turn)
    return d < 0.99999f;
  };
  // ask when the wanted turn changes; ask again now and then while it is not there yet (it did not fit)
  bool changed = differ(want, holdSent_);
  if (changed || (differ(want, has) && sessionTime >= holdTryAt_)) {
    holdSent_ = want;
    holdTryAt_ = sessionTime + 0.3;
    bodies.turnHeld(want);
  }
}

// the held block as placed on flat ground with the pad's turn, size and offset (cells around its own, at 0,0,0)
void Game::updatePadCells() {
  uint32_t item = hotbar[selected];
  ByteWriter w;
  pad.write(w);
  w.u32(item);
  w.u8((uint8_t)facingFace());  // (it faces you)
  uint64_t key = hash64(w.buf.data(), w.buf.size(), 0x9AD);
  if (key == padCellsKey_) return;
  padCellsKey_ = key;
  padCells_.clear();
  padPts_.clear();
  padLo_ = vec3(0, 0, 0);
  padHi_ = vec3(1, 1, 1);
  if (!item) return;
  RayHit h;
  h.hit = true;
  h.face = 2;
  h.cell = ivec3(0, -1, 0);
  h.point = vec3(0.5f, 0.0f, 0.5f);
  vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);  // what the block really fills
  for (auto& pc : placement(item, h, ivec3(0, 0, 0))) {
    if (!pc.n) continue;
    padCells_.push_back({pc.cell, reg.internLayers(pc.l, pc.n)});
    for (int i = 0; i < pc.n; i++) {
      const LayerShape& S = reg.shapeOf(pc.l[i]);
      if (S.empty) continue;
      vec3 a = pc.cell.f() + S.lo / 16.0f, b = pc.cell.f() + S.hi / 16.0f;
      lo = vec3(std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z));
      hi = vec3(std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z));
      // the real corners, not the box around them (a turned or round block fills less than its box)
      for (const ShapeBox& bx : S.boxes)
        for (int k = 0; k < 8; k++)
          padPts_.push_back(pc.cell.f() + vec3(k & 1 ? bx.b[0] : bx.a[0], k & 2 ? bx.b[1] : bx.a[1], k & 4 ? bx.b[2] : bx.a[2]) / 16.0f);
      for (const ModelPoly& pl : S.polys)
        for (int k = 0; k < pl.n; k++) padPts_.push_back(pc.cell.f() + pl.v[k] / 16.0f);
    }
  }
  if (hi.x >= lo.x) { padLo_ = lo; padHi_ = hi; }
}

static void seg2(Draw2D& d, vec2 a, vec2 b, float t, Color c) {
  vec2 v = b - a;
  float l = v.len();
  if (l < 1e-4f) return;
  vec2 n(-v.y / l * t * 0.5f, v.x / l * t * 0.5f);
  d.triangle(a + n, b + n, b - n, c);
  d.triangle(a + n, b - n, a - n, c);
}
// a hold filling up: a faint circle, and an arc going round it clockwise from the top as k goes 0..1
static void holdRing(Draw2D& d, vec2 c, float r, float t, float k) {
  const int N = 40;
  k = clampf(k, 0, 1);
  for (int i = 0; i < N; i++) {
    float a0 = -PI / 2 + 2 * PI * i / N, a1 = -PI / 2 + 2 * PI * (i + 1) / N;
    vec2 p0(c.x + r * std::cos(a0), c.y + r * std::sin(a0)), p1(c.x + r * std::cos(a1), c.y + r * std::sin(a1));
    bool on = (float)(i + 1) / N <= k + 1e-4f;
    seg2(d, p0, p1, t + (on ? 2.0f : 0.0f), on ? Color(255, 255, 255, 235) : Color(0, 0, 0, 110));
  }
}
// an elliptical arc (angles in radians, screen y down) with an arrowhead where it ends
static void arcArrow(Draw2D& d, vec2 c, float rx, float ry, float a0, float a1, float t, float head, Color col) {
  const int N = 16;
  vec2 prev;
  for (int i = 0; i <= N; i++) {
    float a = a0 + (a1 - a0) * (float)i / N;
    vec2 q(c.x + rx * std::cos(a), c.y + ry * std::sin(a));
    if (i) seg2(d, prev, q, t, col);
    prev = q;
  }
  float sg = a1 > a0 ? 1.0f : -1.0f;
  vec2 tg(-rx * std::sin(a1) * sg, ry * std::cos(a1) * sg);
  float l = tg.len();
  if (l < 1e-5f) return;
  tg = tg * (1.0f / l);
  vec2 n(-tg.y, tg.x);
  d.triangle(prev + tg * (head * 0.75f), prev - tg * (head * 0.25f) + n * (head * 0.55f), prev - tg * (head * 0.25f) - n * (head * 0.55f), col);
}
static void padGlyph(Draw2D& d, Rect r, int b, float t, Color c) {
  vec2 C(r.cx(), r.cy());
  float w = r.w, h = r.h, hd = w * 0.24f;
  const float D = PI / 180.0f;
  Color half(c.r, c.g, c.b, (uint8_t)(c.a / 2));
  switch (b) {
    case 0:  // mirror left-right: a vertical line between a shape and its mirror image
      seg2(d, {C.x, C.y - h * 0.34f}, {C.x, C.y + h * 0.34f}, t, c);
      d.triangle({C.x - w * 0.09f, C.y - h * 0.16f}, {C.x - w * 0.09f, C.y + h * 0.16f}, {C.x - w * 0.33f, C.y}, c);
      d.triangle({C.x + w * 0.09f, C.y - h * 0.16f}, {C.x + w * 0.33f, C.y}, {C.x + w * 0.09f, C.y + h * 0.16f}, half);
      break;
    case 2:  // mirror up-down
      seg2(d, {C.x - w * 0.34f, C.y}, {C.x + w * 0.34f, C.y}, t, c);
      d.triangle({C.x - w * 0.16f, C.y - h * 0.09f}, {C.x, C.y - h * 0.33f}, {C.x + w * 0.16f, C.y - h * 0.09f}, c);
      d.triangle({C.x - w * 0.16f, C.y + h * 0.09f}, {C.x + w * 0.16f, C.y + h * 0.09f}, {C.x, C.y + h * 0.33f}, half);
      break;
    case 1: arcArrow(d, C, w * 0.15f, h * 0.3f, 105 * D, -65 * D, t, hd, c); break;   // tilt away
    case 7: arcArrow(d, C, w * 0.15f, h * 0.3f, -105 * D, 65 * D, t, hd, c); break;   // tilt toward
    case 3: arcArrow(d, {C.x, C.y + h * 0.04f}, w * 0.26f, h * 0.26f, 35 * D, -200 * D, t, hd, c); break;  // roll left
    case 5: arcArrow(d, {C.x, C.y + h * 0.04f}, w * 0.26f, h * 0.26f, 145 * D, 380 * D, t, hd, c); break;  // roll right
    case 6: arcArrow(d, {C.x, C.y - h * 0.02f}, w * 0.32f, h * 0.14f, -15 * D, 178 * D, t, hd, c); break;   // turn left
    case 8: arcArrow(d, {C.x, C.y - h * 0.02f}, w * 0.32f, h * 0.14f, 195 * D, 2 * D, t, hd, c); break;    // turn right
  }
}

// The block as the pad has it, seen from where you look (from a little above), as big as the rect takes, with a
// thin arrow through it pointing the way you face (straight up the rect); with frame, the one-voxel cube it is
// placed in (what sticks out of it shows).
void Game::drawPadPreview(UI& ui, Rect r, bool frame) {
  updatePadCells();
  if (padCells_.empty()) return;
  std::vector<Renderer::IconLines> lines;
  std::vector<vec3> fit = padPts_;
  if (fit.empty()) fit = {padLo_, padHi_};
  if (frame) {
    Renderer::IconLines L;
    L.color = Color(255, 255, 255, 150);
    vec3 c[8];
    for (int k = 0; k < 8; k++) c[k] = vec3((float)(k & 1), (float)((k >> 1) & 1), (float)((k >> 2) & 1));
    for (int i = 0; i < 8; i++)
      for (int bit = 1; bit < 8; bit <<= 1)
        if (!(i & bit)) { L.pts.push_back(c[i]); L.pts.push_back(c[i | bit]); }  // the 12 edges
    lines.push_back(L);
    fit.insert(fit.end(), c, c + 8);  // the view takes in the cube too
  }
  const float pitch = 0.55f;
  float yaw = player.yaw + padOrbit_;
  Renderer::IconView v = Renderer::fitIconView(fit, yaw, pitch, r.w / std::max(1.0f, r.h), 1.05f);
  {
    vec3 f = cam.forward();
    f.y = 0;
    if (length(f) < 1e-3f) f = vec3(std::sin(player.yaw), 0, -std::cos(player.yaw));
    f = normalize(f);
    vec3 side(-f.z, 0, f.x);
    vec3 mid = (padLo_ + padHi_) * 0.5f;
    // just out of the block at both ends, but never out of the rect
    float k = std::max(padHi_.x - padLo_.x, padHi_.z - padLo_.z) * 0.5f + 0.15f;
    vec3 m = v.view(mid), fv = v.view(mid + f) - m;
    float lim = 1e9f;
    if (std::fabs(fv.x) > 1e-4f) lim = std::min(lim, (v.ew * 0.94f - std::fabs(m.x - v.cx)) / std::fabs(fv.x));
    if (std::fabs(fv.y) > 1e-4f) lim = std::min(lim, (v.eh * 0.94f - std::fabs(m.y - v.cy)) / std::fabs(fv.y));
    k = std::max(0.05f, std::min(k, lim));
    vec3 a = mid - f * k, b = mid + f * k;
    // the head as it looks on screen: as long as it is wide, whatever the arrow's foreshortening
    float onScreen = std::max(0.25f, std::sqrt(fv.x * fv.x + fv.y * fv.y));
    float hw = std::min(v.ew, v.eh) * 0.16f, hl = hw * 1.3f / onScreen;
    hl = std::min(hl, k * 0.8f);
    Renderer::IconLines L;
    L.color = Color(255, 214, 90, 235);
    L.pts = {a, b, b, b - f * hl + side * hw, b, b - f * hl - side * hw};
    lines.push_back(L);
  }
  ren.drawCellsIcon(ui.d, r, padCells_, v, lines);
}

void Game::drawPad(UI& ui, Rect area) {
  auto& d = ui.d;
  float c = area.w / 3;
  float t = std::max(1.0f, ui.s * 0.75f);
  for (int b = 0; b < 9; b++) {
    Rect rr = Rect{area.x + (b % 3) * c, area.y + (b / 3) * c, c, c}.shrink(ui.u(1));
    WidgetId wid = ui.id("pad_btn", b);
    ui.hit(wid, rr);
    Pointer* p = ui.owned(wid);
    bool down = p && !p->released;
    if (b == 4) {
      // tap: straighten (turn and mirrors back); hold: the settings
      double held = down ? nowSeconds() - p->startTime : 0;
      if (down && !p->moved && !padHoldOpened_ && held > kPadHold) {
        padMenu = true;
        padHoldOpened_ = true;
      }
      if (p && p->released) {
        if (!padHoldOpened_ && !p->moved && rr.contains(p->x, p->y)) padPress(4);
        padHoldOpened_ = false;
      }
      d.rect(rr, Color(0, 0, 0, down ? 150 : 110));
      drawPadPreview(ui, rr, pad.size != 16 || pad.off[0] || pad.off[1] || pad.off[2]);
      if (down && !padHoldOpened_ && !p->moved && held > 0.12) {  // the hold filling up
        float k = clampf((float)((held - 0.12) / (kPadHold - 0.12)), 0, 1);
        d.rect({rr.x, rr.b() - ui.u(2), rr.w * k, ui.u(2)}, ui.theme.accent);
      }
      if (padMenu) d.rectOutline(rr, std::max(1.0f, ui.s * 0.6f), ui.theme.accent);
    } else {
      if (p && p->released && rr.contains(p->x, p->y)) padPress(b);
      d.rect(rr, Color(0, 0, 0, down ? 150 : 90));
      padGlyph(d, rr, b, t, Color(255, 255, 255, down ? 255 : 205));
    }
  }
}

void Game::drawPadMenu(UI& ui, Rect avoid) {
  auto& d = ui.d;
  float W = (float)ui.sw, H = (float)ui.sh;
  float pw = std::min(std::max(ui.u(200), avoid.x - ui.u(16)), ui.u(380));
  // PC: the keys, under everything else (there are no buttons to show them)
  static const char* kKeys[8][2] = {{"Up/Down", "tilt"},          {"Left/Right", "roll"},
                                    {"Ctrl+Left/Right", "turn"},  {",", "mirror sideways"},
                                    {".", "mirror upside down"},  {"Backspace", "straighten"},
                                    {"R", "these settings"},      {"Esc", "close"}};
  const int kRows = 4;
  float kpx = ui.textPx(1.0f), klh = std::round(11 * kpx);
  float keysH = pcControls ? kRows * klh + ui.u(6) : 0;
  float ph = std::min(H - ui.u(12), ui.u(220) + keysH);
  Rect P{std::max(ui.u(6), (std::min(avoid.x, W) - pw) * 0.5f), std::max(ui.u(6), (H - ph) * 0.5f - ui.u(16)), pw, ph};
  ui.blocker(P);
  ui.panel(P, ui.theme.panel);
  float m = ui.u(6), rh = ui.u(20), gap = ui.u(4);
  ui.label(P.x + m, P.y + m + rh * 0.5f - 4 * ui.fontScale, "Placing", ui.theme.text);
  if (ui.button(ui.id("padm_close"), {P.r() - m - rh, P.y + m, rh, rh}, "X")) padMenu = false;
  float top = P.y + m + rh + gap;
  float side = std::min(P.b() - m - keysH - top, P.w * 0.42f);
  if (keysH > 0) {
    float ky = std::round(P.b() - m - kRows * klh), cw = std::round((P.w - 2 * m) * 0.5f);
    for (int i = 0; i < 2 * kRows; i++) {
      float kx = std::round(P.x + m) + (i % 2) * cw, yy = ky + (i / 2) * klh;
      d.text(kx, yy, kKeys[i][0], kpx, ui.theme.accent);
      d.text(kx + std::round(d.textWidth(kKeys[i][0], kpx) + 6 * kpx), yy, kKeys[i][1], kpx, ui.theme.text);
    }
  }
  Rect pv{P.x + m, top, side, side};
  d.rect(pv, Color(0, 0, 0, 100));
  WidgetId pvid = ui.id("padm_view");  // drag it to look around the block
  ui.hit(pvid, pv);
  if (Pointer* p = ui.owned(pvid))
    if (p->moved && !p->released) padOrbit_ += p->dx * 0.012f;
  drawPadPreview(ui, pv, true);
  ui.d.text(pv.x + ui.u(3), pv.b() - ui.u(3) - 8 * ui.textPx(0.5f), "drag to look around", ui.textPx(0.5f), ui.theme.textDim);

  float x = pv.r() + m, w = P.r() - m - x, y = top;
  // the turn step: typed, or one degree at a time
  {
    float lw = std::min(w * 0.42f, ui.u(70));
    ui.label(x, y + rh * 0.5f - 4 * ui.fontScale, "Turn step", ui.theme.text);
    Rect dec{x + lw, y, rh, rh}, inc{x + w - rh, y, rh, rh};
    Rect fld{dec.r() + gap, y, inc.x - gap - dec.r() - gap, rh};
    if (ui.button(ui.id("padm_step_dec"), dec, "-")) pad.step = std::max(1, pad.step - 1);
    if (ui.button(ui.id("padm_step_inc"), inc, "+")) pad.step = std::min(180, pad.step + 1);
    WidgetId fid = ui.id("padm_step");
    if (ui.focused() != fid) padStepText_ = std::to_string(pad.step) + " deg";
    else if (padStepText_.find(' ') != std::string::npos) padStepText_ = std::to_string(pad.step);
    bool was = ui.focused() == fid;
    if (ui.textField(fid, fld, padStepText_, "15", 3)) {
      std::string digits;
      for (char ch : padStepText_) if (ch >= '0' && ch <= '9') digits += ch;
      padStepText_ = digits;
      if (!digits.empty()) pad.step = std::clamp(std::atoi(digits.c_str()), 1, 180);
    }
    if (!was && ui.focused() == fid) padStepText_ = std::to_string(pad.step);
    y += rh + gap;
  }
  // size and offset: a slider, and a sixteenth of a voxel at a time with the buttons beside it
  auto fineRow = [&](int idx, int& v, int mn, int mx, const std::string& lbl, bool logScale) {
    Rect a{x, y, rh, rh}, b{x + w - rh, y, rh, rh}, sr{x + rh + gap, y, w - 2 * rh - 2 * gap, rh};
    int old = v;
    if (ui.button(ui.id("padm_dec", idx), a, "-")) v = std::max(mn, v - 1);
    if (ui.button(ui.id("padm_inc", idx), b, "+")) v = std::min(mx, v + 1);
    float tt = logScale ? std::log((float)v / mn) / std::log((float)mx / mn) : (float)(v - mn) / (float)(mx - mn);
    if (ui.slider(ui.id("padm_sl", idx), sr, lbl, tt, 0, 1, ""))
      v = logScale ? (int)std::lround(mn * std::pow((float)mx / mn, tt)) : (int)std::lround(mn + tt * (mx - mn));
    v = std::clamp(v, mn, mx);
    if (v != old) pad.shownAt = sessionTime;
    y += rh + gap;
  };
  auto vox = [](int sixteenths, bool sign) { return strFormat(sign ? "%+.4g" : "%.4g", sixteenths / 16.0); };
  fineRow(0, pad.size, PlacePad::kMinSize, PlacePad::kMaxSize, "Size x" + vox(pad.size, false), true);
  const char* axes[3] = {"Right ", "Up ", "Toward you "};
  for (int i = 0; i < 3; i++) fineRow(1 + i, pad.off[i], -PlacePad::kMaxOff, PlacePad::kMaxOff, axes[i] + vox(pad.off[i], true), false);
  // static: what is placed stays where it is (sand does not fall, water does not flow, a build does not drop)
  ui.toggle(ui.id("padm_static"), {x, y, w, rh}, "Static (stays put)", pad.fixed);
  y += rh + gap;
  {
    float bw = (w - gap) * 0.5f;
    if (ui.button(ui.id("padm_reset"), {x, y, bw, rh}, "Reset all")) { pad.resetAll(); pad.shownAt = sessionTime; }
    if (ui.button(ui.id("padm_done"), {x + bw + gap, y, bw, rh}, "Done")) padMenu = false;
  }
}

// The ghosts: mine (shortly after a turn or mirror, the block see-through where it would go, at the screen's middle;
// with PC controls the others see it all the time, where the crosshair is), a test script's, and the other players'.
void Game::drawGhost() {
  hasMyGhost = false;
  double age = sessionTime - pad.shownAt;
  bool shown = age >= 0 && age <= kGhostTime;
  if (ready && !creative->open && (shown || pcControls) && mode != ToolMode::Select) {
    ToolMode m = pcControls ? (keyZ_ ? ToolMode::Inside : ToolMode::Place) : mode;
    std::vector<Piece> ps;
    ivec3 at;
    if (previewPlacement(player.eye(), cam.forward(), tool && m == ToolMode::Place ? tool->nextTapItem() : hotbar[selected], m, ps, at)) {
      myGhost = BuildGhost();
      myGhost.look = (uint8_t)Renderer::GhostLook::Place;
      myGhost.at = at;
      for (auto& pc : ps)
        if (pc.n) myGhost.cells.push_back({pc.cell - at, reg.internLayers(pc.l, pc.n)});
      if (tool && m == ToolMode::Place) tool->repeatGhost(at, myGhost.cells);  // (and its copies by the repeats)
      hasMyGhost = !myGhost.cells.empty();
    }
  }
  BuildGhost toolGhost;
  const bool hasTool = tool && !creative->open &&
                       tool->ghostCells(toolGhost.look, toolGhost.at, toolGhost.cells, toolGhost.hasBox, toolGhost.lo, toolGhost.hi);
  if (hasTool) toolGhost.over = tool->ghostOver();
  if (hasTool) {  // (a shape being drawn, Face's push: shown whole here; the others get what is near its live point)
    myGhost = toolGhost;
    myGhost.cells.clear();
    for (auto& c : toolGhost.cells)
      if (std::abs(c.first.x) < 64 && std::abs(c.first.y) < 64 && std::abs(c.first.z) < 64) myGhost.cells.push_back(c);
    if (myGhost.cells.size() != toolGhost.cells.size() && !myGhost.hasBox) {
      myGhost.hasBox = true;
      myGhost.lo = myGhost.hi = toolGhost.at + toolGhost.cells[0].first;
      for (auto& c : toolGhost.cells) {
        ivec3 q = toolGhost.at + c.first;
        myGhost.lo = ivec3(std::min(myGhost.lo.x, q.x), std::min(myGhost.lo.y, q.y), std::min(myGhost.lo.z, q.z));
        myGhost.hi = ivec3(std::max(myGhost.hi.x, q.x), std::max(myGhost.hi.y, q.y), std::max(myGhost.hi.z, q.z));
      }
    }
    hasMyGhost = true;
    shown = false;
  }
  if (hasTestGhost) {  // (a test script's stands for a tool's: the others see it)
    myGhost = testGhost;
    hasMyGhost = true;
    shown = false;
  }
  // the repeats go with it (the others see their guides; with nothing else to show, a ghost of them alone)
  const bool repeating = tool && ready && tool->repeating();
  if (repeating && !hasMyGhost) {
    myGhost = BuildGhost();
    myGhost.at = ivec3((int)std::floor(player.pos.x), (int)std::floor(player.pos.y), (int)std::floor(player.pos.z));
    hasMyGhost = true;
    shown = false;
  }
  // and the selection (Select): the others see its corners
  ivec3 sLo, sHi;
  const bool selecting = tool && ready && mode == ToolMode::Select && tool->selection(sLo, sHi);
  if (selecting && !hasMyGhost) {
    myGhost = BuildGhost();
    myGhost.at = sLo;
    hasMyGhost = true;
    shown = false;
  }
  if (hasMyGhost) {
    myGhost.over = false;  // (the others see it as it is)
    if (repeating) myGhost.repeats = tool->repeats;
    else myGhost.repeats.clear();
    myGhost.hasSel = selecting;
    if (selecting) {
      myGhost.selLo = sLo;
      myGhost.selHi = sHi;
    }
  }
  if (hasMyGhost && shown) {
    float fade = age < kGhostTime - 0.5 ? 1.0f : (float)((kGhostTime - age) / 0.5);
    drawBuildGhost(myGhost, 0.72f * fade);
  }
  if (hasTool && !hasTestGhost) drawBuildGhost(toolGhost, 0.72f);
  if (hasTestGhost) drawBuildGhost(testGhost, 0.72f);
  if (g_settings.othersPreviews)
    for (auto& kv : othersGhosts) drawBuildGhost(kv.second, 0.5f, true);  // (fainter, and outlined: far off it shows)
  if (repeating && !creative->open) drawRepeatGuides(tool->repeats, 0.8f);
}

// the repeats' planes, axes and copies: fine lines, drifting slowly (still when Reduce motion is on)
void Game::drawRepeatGuides(const std::vector<build::Repeat>& reps, float alpha) {
  std::vector<vec3> seg;
  repeatGuides(reps, sessionTime, !g_settings.reduceMotion, seg);
  if (!seg.empty()) ren.drawOutline(cam, seg, Renderer::OutlineLook::Solid, outlinePx() * 0.5f, alpha, !g_settings.reduceMotion);
}

void Game::drawBuildGhost(const BuildGhost& g, float alpha, bool outlined) {
  const bool motion = !g_settings.reduceMotion;
  const float cellAlpha = g.over ? alpha * 0.4f : alpha;  // (past a survival limit: faded, its box crossed)
  if (!g.cells.empty()) {
    // (a ghost is drawn in tiles 32 cells across, each about its own anchor: the nearest 24, as the drawer keeps 32)
    auto tileOf = [](ivec3 c) { return ivec3((c.x + 16) >> 5, (c.y + 16) >> 5, (c.z + 16) >> 5); };
    bool one = true;
    for (auto& c : g.cells) one = one && tileOf(c.first) == ivec3(0, 0, 0);
    if (one) ren.drawGhost(cam, g.cells, g.at, cellAlpha, (Renderer::GhostLook)g.look, motion);
    else {
      std::unordered_map<ivec3, Renderer::CellList, IVec3Hash> tiles;
      for (auto& c : g.cells) {
        ivec3 t = tileOf(c.first);
        tiles[t].push_back({c.first - t * 32, c.second});
      }
      std::vector<std::pair<float, ivec3>> order;
      for (auto& kv : tiles) order.push_back({length((g.at + kv.first * 32).f() - cam.pos), kv.first});
      std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      if (order.size() > 24) order.resize(24);
      for (auto& o : order) ren.drawGhost(cam, tiles[o.second], g.at + o.second * 32, cellAlpha, (Renderer::GhostLook)g.look, motion);
    }
  }
  if (g.hasBox || ((outlined || g.over) && !g.cells.empty())) {
    ivec3 lo = g.lo, hi = g.hi;
    if (!g.hasBox) {
      lo = hi = g.at + g.cells[0].first;
      for (auto& c : g.cells) {
        ivec3 p = g.at + c.first;
        lo = ivec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = ivec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
      }
    }
    std::vector<vec3> L;
    Renderer::boxSegments(lo.f(), (hi + ivec3(1, 1, 1)).f(), L);
    if (g.over) {  // (crossed: its four long diagonals)
      const vec3 a = lo.f(), c = (hi + ivec3(1, 1, 1)).f();
      for (int k = 0; k < 4; k++) {
        const bool x = (k & 1) != 0, z = (k & 2) != 0;
        L.push_back(vec3(x ? c.x : a.x, a.y, z ? c.z : a.z));
        L.push_back(vec3(x ? a.x : c.x, c.y, z ? a.z : c.z));
      }
    }
    Renderer::OutlineLook ol = g.look == (uint8_t)Renderer::GhostLook::Break   ? Renderer::OutlineLook::Dashed
                               : g.look == (uint8_t)Renderer::GhostLook::Stamp ? Renderer::OutlineLook::Double
                                                                               : Renderer::OutlineLook::Solid;
    ren.drawOutline(cam, L, ol, outlinePx(), std::min(1.0f, alpha / 0.72f), motion);
  }
  if (outlined && !g.repeats.empty()) drawRepeatGuides(g.repeats, 0.45f);  // (another player's: fainter)
  if (outlined && g.hasSel) {  // (another player's selection: its corners)
    std::vector<vec3> L;
    Renderer::bracketSegments(g.selLo.f(), (g.selHi + ivec3(1, 1, 1)).f(), L);
    ren.drawOutline(cam, L, Renderer::OutlineLook::Solid, outlinePx(), 0.6f, false);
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
  if (!creative->open && !chatOpen && !paused && !pcControls && !tweak.open) {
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
      if (simulate && cmds) cmds->worldOpened();  // (command blocks that run when the world is opened)
      if (!worldReadyTold_) {  // (once: a teleport far away waits for the ground again, but the world was ready)
        worldReadyTold_ = true;
        if (g_mods) g_mods->lua.worldReady();
      }
    }
  }

  // blasts: the shock reaching the player throws them and shakes the view (a wall between them shelters)
  for (size_t i = 0; i < shocks_.size();) {
    const Shock& sh = shocks_[i];
    if (sessionTime < sh.at) { i++; continue; }
    vec3 eye = player.eye(), d = eye - sh.pos;
    float dist = length(d), far = sh.reach * (sh.nuclear ? 4.0f : 2.5f);
    if (dist < far) {
      float k = 1.0f - dist / far;
      k *= k;
      // sheltered: something solid between, beyond what the blast takes away
      RayHit h = world->raycast(eye, (sh.pos - eye) / std::max(dist, 1e-3f), dist, false);
      if (h.hit && length(h.point - sh.pos) > sh.reach * 0.8f) k *= 0.3f;
      float speed = std::min(28.0f * std::cbrt(std::max(sh.energy, 1.0f)), sh.nuclear ? 160.0f : 110.0f) * k;
      vec3 dir = dist > 1e-3f ? d / dist : vec3(0, 1, 0);
      dir.y = std::max(dir.y, 0.0f) * 0.6f + 0.5f;
      if (!player.flying && speed > 0.5f) {
        player.vel += normalize(dir) * speed;
        player.onGround = false;
      }
    }
    float felt = std::min(1.0f, (sh.nuclear ? 3.0f : 1.0f) * std::cbrt(std::max(sh.energy, 1.0f)) * sh.reach / std::max(dist + sh.reach * 0.5f, 1.0f));
    shake_ = std::max(shake_, felt);
    shocks_.erase(shocks_.begin() + (long)i);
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
    in.move = (chatOpen || creative->open || tweak.open) ? vec2(0, 0) : mv;
    in.up = arrowUp_ || keyUp_;
    in.down = arrowDown_ || keyDown_;
    in.upTapped = (arrowUp_ && !arrowUpPrev_) || keyUpTap_;
    in.downTapped = (arrowDown_ && !arrowDownPrev_) || keyDownTap_;
    in.grab = grabTap_;
    player.crouchToggle = g_settings.crouchToggle;
    player.noClip = powers.noClip && limits().noClip;  // (survival building: flying bumps into things)
    player.update(dt, in, *world, &bodies);
  }
  arrowUpPrev_ = arrowUp_;
  arrowDownPrev_ = arrowDown_;
  keyUpTap_ = keyDownTap_ = grabTap_ = false;

  // camera
  cam.pos = player.eye();
  cam.yaw = player.yaw;
  cam.pitch = player.pitch;
  cam.fovDeg = g_settings.fov;
  cam.w = ui.fw;
  cam.h = ui.fh;
  cam.zfar = std::max(600.0f, (float)(R + 2) * CS * 1.8f);
  if (shake_ > 0.002f) {
    // a blast's shaking: a quick, irregular tremble that dies away
    float t = (float)sessionTime, a = shake_ * shake_;
    cam.yaw += a * 0.035f * (std::sin(t * 41.0f) * 0.6f + std::sin(t * 67.0f + 1.7f) * 0.4f);
    cam.pitch += a * 0.035f * (std::sin(t * 53.0f + 0.4f) * 0.6f + std::sin(t * 29.0f + 2.9f) * 0.4f);
    cam.pos += vec3(std::sin(t * 47.0f), std::sin(t * 59.0f + 1.0f), std::sin(t * 37.0f + 2.0f)) * (a * 0.25f);
    shake_ *= std::exp(-dt * 2.5f);
  } else {
    shake_ = 0;
  }
  cam.update();
  {
    vec3 f = cam.forward();
    vec3 right = normalize(cross(f, vec3(0, 1, 0)));
    g_audio.listener(cam.pos, length(right) > 0.5f ? right : vec3(std::cos(cam.yaw), 0, std::sin(cam.yaw)));
  }
  mouseActions();
  if (mode != ToolMode::Select) modeBeforeSelect = mode;  // (B goes back to it)
  if (tool) tool->update();  // (a shape's live point, Face held, its ghost)

  // simulation
  bodies.setHoldTarget(cam.pos, cam.forward());
  updateHeldTurn();
  bodies.addLoose(world->takeLoose());
  if (!paused || shared) {  // (a world others play in keeps going while this player is in a menu)
    bodies.update(dt);
    std::vector<Sim::BodyRef> refs;
    if (simulate && sim->activeCount() > 0)
      for (auto& b : bodies.list())
        if (b->state != Body::Held && b->state != Body::Flying) refs.push_back({b->shape, b->pos});
    if (simulate) sim->update(dt, std::move(refs));
    blastClock_ += dt;
    double bt0 = nowSeconds();
    if (simulate) blasts.update(blastClock_);
    cmdClock += dt;
    if (simulate && cmds) {
      double ct0 = nowSeconds();
      bool was = cmds->busy();
      cmds->update(1.5);  // (a slice of a frame: big edits go in over frames)
      if (was) {
        double cms = (nowSeconds() - ct0) * 1000.0;
        cmdMsMax = std::max(cmdMsMax, cms);
        cmdMsSum += cms;
        cmdFrames++;
      }
    }
    fx_.update(dt);
    double bms = (nowSeconds() - bt0) * 1000.0;
    if (!blasts.idle() || fx_.count() > 0) {
      blastMsMax = std::max(blastMsMax, bms);
      blastMsSum += bms;
      blastFrames++;
    }
    if (g_mods) g_mods->lua.tick(dt);
  }
  // bodies cast shadows: hand the tracer a fresh snapshot whenever one moved or changed shape
  {
    uint64_t sig = 1469598103934665603ull;
    for (auto& b : bodies.list()) {
      int32_t q[3] = {(int32_t)std::lround(b->pos.x * 64), (int32_t)std::lround(b->pos.y * 64), (int32_t)std::lround(b->pos.z * 64)};
      int32_t t[3] = {(int32_t)std::lround(b->q.x * 4096), (int32_t)std::lround(b->q.y * 4096), (int32_t)std::lround(b->q.z * 4096)};
      uint64_t v[8] = {b->id, b->meshVersion, (uint32_t)q[0], (uint32_t)q[1], (uint32_t)q[2], (uint32_t)t[0], (uint32_t)t[1], (uint32_t)t[2]};
      for (uint64_t x : v) sig = (sig ^ x) * 1099511628211ull;
    }
    if (sig != lightBodiesSig_) {
      lightBodiesSig_ = sig;
      std::vector<LightBody> lb;
      lb.reserve(bodies.list().size());
      for (auto& b : bodies.list()) {
        LightBody L;
        L.id = b->id;
        L.shape = b->look;
        L.pos = b->pos;
        L.turned = b->turned;
        L.q = b->q;
        L.pivot = b->pivot();
        L.mn = b->mn();
        L.mx = b->mx();
        lb.push_back(L);
      }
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
  // where the chunks are (loaded and meshed around the player's chunk: R across by groups of 2 x 2 columns, max(3,
  // R / 2) up and down, see World::update), coarse distant terrain is not drawn (see Renderer::lodClipR); two
  // chunks and a quarter less across, so the edge never opens a gap: the groups leave the edge that much nearer at
  // the worst place (2.1 chunks at distance 12, from anywhere in the player's chunk)
  {
    int vR = std::max(3, R / 2), pcy = ifloor(player.pos.y) >> CS_BITS;
    ren.lodClipR = std::max(0.0f, ((float)R - 2.25f) * CS);
    ren.lodClipY0 = (float)((pcy - vR) * CS);
    ren.lodClipY1 = (float)((pcy + vR + 1) * CS);
  }
  {
    // (the 3D picture may be smaller than the window: its height counts, not the window's; a resolution that is
    // picked automatically moves with the view, and the levels follow it slowly)
    lodScale_ = g_settings.resAuto ? LodManager::followScale(lodScale_, resAuto_.scale, (float)std::min(interval, 0.5)) : resAuto_.scale;
    const float focalPx = (float)ui.fh * lodScale_ * 0.5f / std::tan(cam.fovDeg * PI / 360.0f);
    lod.setShaded(ren.surfaceRelief() > 0);
    lod.setCardLevels(lodCardsEnv_ >= 0 ? lodCardsEnv_ : Settings::lodCardLevels(g_settings.lodCards));
    lod.update(cam, sky, g_settings.lod, LodManager::detailPixels(g_settings.lodDetail), focalPx,
               (float)g_settings.lodKm * 1000.0f * VOXELS_PER_METER, (float)(R + 1) * CS);
  }
  if (g_settings.lightDetailAuto) g_settings.lightDetail = lighting.stats.autoDetail;  // the slider shows Auto's pick

  // render 3D, at the chosen resolution (scene_ stretches it over the screen)
  gpuTimer_.begin();
  scene_.begin(ui.fw, ui.fh, resAuto_.scale);
  glClearColor(sky.skyHorizon.x, sky.skyHorizon.y, sky.skyHorizon.z, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  ren.syncMaterials(reg);
  ren.beginFrame();
  if (ren.reflections()) ren.grid.update(*world, reg, lighting, cam.pos);
  gatherDynLights();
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
  fx_.draw(ren, cam, sky);
  // the other players
  if (!avatars.empty()) {
    std::vector<Renderer::SolidVert> tris;
    for (auto& a : avatars)
      if (length(a.pos - cam.pos) < cam.zfar) avatarTris(a, tris);
    ren.drawSolid(cam, sky, tris);
  }
  // outline of the carried body
  if (Body* hb = bodies.find(bodies.heldId())) {
    vec3 a(0, 0, 0), b = hb->look->size.f();
    std::vector<vec3> L;
    vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
    for (vec3& v : c) v = hb->toWorld(v) + hb->slide;  // (turned with it, where it is drawn)
    int e[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
    for (int i : e) L.push_back(c[i]);
    ren.drawOutline(cam, L, Renderer::OutlineLook::Solid, outlinePx(), 0.9f, !g_settings.reduceMotion);
  }
  // outline of the cell under the crosshair (PC controls)
  if (aimHit_ && !bodies.heldId()) {
    std::vector<vec3> L;
    for (int i = 0; i < 8; i++)
      for (int bit = 1; bit < 8; bit <<= 1)
        if (!(i & bit)) { L.push_back(aimC_[i]); L.push_back(aimC_[i | bit]); }  // the 12 edges
    // (thin and still where a tap places; dashed and marching where it breaks)
    bool breaking = !pcControls && mode == ToolMode::Break;
    ren.drawOutline(cam, L, breaking ? Renderer::OutlineLook::Dashed : Renderer::OutlineLook::Solid, outlinePx() * 0.8f,
                    0.75f, !g_settings.reduceMotion, false);
  }
  // the selection, and what the command being typed would touch: its areas in their overlines' colours, the places
  // it names in violet (faint where something is in front of them)
  if (cmds) {
    cmdPreview_.clear();
    if (chatOpen && chatEd.isCommand() && chatEd.script) {
      cmd::Ctx c;
      c.player = 0;
      c.session = 0;
      cmds->preview(*chatEd.script, c, cmdPreview_);
    } else if (tweak.open && tweak.ed.script) {  // (what a command block's commands, or the line in a panel, touch)
      cmd::Ctx c;
      c.player = 0;
      c.session = 0;
      c.hasSelf = tweak.isCmd;
      c.self = tweak.cell;
      cmds->preview(*tweak.ed.script, c, cmdPreview_);
    }
    if (tweak.open || tweakThere) {  // the block whose panel is open (on a phone, `there`)
      cmd::PreviewShape ps;
      ps.area = -1;
      cmd::boxRegion(tweak.open ? tweak.cell : tweakCell, tweak.open ? tweak.cell : tweakCell)->outline(ps.lines);
      cmdPreview_.push_back(std::move(ps));
    }
    const cmd::Session& ses = cmds->session(0);
    if (ses.hasSel()) {  // (corner brackets, and its edges faintly between them)
      vec3 lo((float)std::min(ses.a.x, ses.b.x), (float)std::min(ses.a.y, ses.b.y), (float)std::min(ses.a.z, ses.b.z));
      vec3 hi((float)std::max(ses.a.x, ses.b.x) + 1, (float)std::max(ses.a.y, ses.b.y) + 1, (float)std::max(ses.a.z, ses.b.z) + 1);
      std::vector<vec3> L;
      Renderer::boxSegments(lo, hi, L);
      ren.drawOutline(cam, L, Renderer::OutlineLook::Solid, outlinePx() * 0.6f, 0.3f, false);
      L.clear();
      Renderer::bracketSegments(lo, hi, L);
      ren.drawOutline(cam, L, Renderer::OutlineLook::Solid, outlinePx() * 1.3f, 1.0f, false);
    }
    // (where a move, copy, turn or shape puts things: light cyan)
    for (auto& ps : cmdPreview_) {
      Color col = ps.area >= 0 ? cmd::areaColor(ps.area)
                  : ps.area == cmd::PreviewShape::SELECTION ? Color(255, 255, 255)
                  : ps.area == cmd::PreviewShape::RESULT    ? Color(120, 235, 255)
                                                            : Color(206, 120, 255);
      ren.drawLines(cam, ps.lines, col.alpha(ps.area == -1 ? 150 : 80), true);
      ren.drawLines(cam, ps.lines, col.alpha(ps.area == -2 ? 170 : 255));
    }
  }
  drawGhost();
  if (nearRange) ren.setDepthRange(0.0f, 1.0f);
  scene_.end();
  gpuTimer_.end();
  ui.d.restoreState();
  if (!hudHidden) drawHUD(ui);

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
  // crosshair: PC controls act where it points (not while the Build wheel is open: the mouse is free then, and the
  // crosshair would show through the wheel's panels)
  if (pcControls && !creative->open && ready && !(tool && tool->wheelOpen())) {
    float k = ui.u(6), t = std::max(1.0f, std::round(s * 0.7f));
    float cx = std::round(W * 0.5f), cy = std::round(H * 0.5f);
    Color sh(0, 0, 0, 120), c(255, 255, 255, 220);
    d.rect({cx - k - 1, cy - t / 2 - 1, 2 * k + 2, t + 2}, sh);
    d.rect({cx - t / 2 - 1, cy - k - 1, t + 2, 2 * k + 2}, sh);
    d.rect({cx - k, cy - t / 2, 2 * k, t}, c);
    d.rect({cx - t / 2, cy - k, t, 2 * k}, c);
    if (lmbPendingBig_ && sessionTime - lmbDownAt_ > 0.12)  // holding on a bigger block: the whole of it goes
      holdRing(d, vec2(cx, cy), ui.u(11), t * 1.5f, (float)((sessionTime - lmbDownAt_ - 0.12) / (kBreakHold - 0.12)));
    if (rmbPendingCmd_ && sessionTime - rmbDownAt_ > 0.12)  // holding on a command block: its panel opens
      holdRing(d, vec2(cx, cy), ui.u(11), t * 1.5f, (float)((sessionTime - rmbDownAt_ - 0.12) / (kBreakHold - 0.12)));
    if (player.nearLadder && !player.climbing && !player.flying) {  // (what F does here)
      const char* tag = "F  Climb";
      float px = ui.textPx(0.75f), tw = d.textWidth(tag, px);
      Rect r{cx - tw * 0.5f - ui.u(3), cy + ui.u(14), tw + ui.u(6), ui.u(11)};
      d.rect(r, Color(0, 0, 0, 120));
      d.text(std::round(r.x + ui.u(3)), std::round(r.cy() - 4 * px), tag, px, Color(255, 255, 255));
    }
  }
  if (touchHud && holdRingK_ >= 0) holdRing(d, holdRingAt_ - vec2(0, ui.u(28)), ui.u(13), std::max(2.0f, ui.s * 1.2f), holdRingK_);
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
    arrowBtn(up, true, arrowUp_, player.flying || player.climbing);
    arrowBtn(dn, false, arrowDown_, player.crouching);
    // touching a ladder: Climb takes hold of it (the arrows then move along it, as they do held)
    if (player.nearLadder && !player.climbing && !player.flying) {
      Rect cb{up.x - ui.u(8) - ui.u(66), up.y + (bw - ui.u(30)) * 0.5f, ui.u(66), ui.u(30)};
      if (ui.button(ui.id("climb_btn"), cb, "Climb")) grabTap_ = true;
    }
  }

  // ---------------------------------------------------------- mode button + dropdown (right, above arrows)
  if (touchHud) {
    Rect mb{W - ui.u(80), H - ui.u(146), ui.u(68), ui.u(26)};  // (wide enough for "Select" beside its glyph)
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
        case 4: {  // tweak: a wrench (a handle, and a head open toward the upper right)
          vec2 hc(cx + k * 0.38f, cy - k * 0.38f);
          d.line(vec2(cx - k * 0.9f, cy + k * 0.9f), hc + vec2(-k * 0.2f, k * 0.2f), t * 1.8f, c);
          float R = k * 0.55f;
          const int seg = 10;
          for (int i = 0; i < seg; i++) {  // the head's arc, leaving the jaw open (about -45 degrees on screen)
            float a0 = 1.4f + (float)i / seg * 5.0f, a1 = 1.4f + (float)(i + 1) / seg * 5.0f;
            d.line(hc + vec2(std::cos(a0), -std::sin(a0)) * R, hc + vec2(std::cos(a1), -std::sin(a1)) * R, t * 1.4f, c);
          }
          break;
        }
        case 5: {  // select: a box's four corners
          const float q = k * 0.55f;
          for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
              vec2 p(cx + sx * k, cy + sy * k);
              d.line(p, p - vec2(sx * q, 0), t * 1.2f, c);
              d.line(p, p - vec2(0, sy * q), t * 1.2f, c);
            }
          break;
        }
      }
    };
    WidgetId mid = ui.id("mode_btn");
    ui.hit(mid, mb);
    Pointer* mp = ui.owned(mid);
    // holding it opens the Build wheel (shapes, their options, Face); a tap opens the modes
    const double modeHeld = mp ? nowSeconds() - mp->startTime : 0;
    if (mp && tool && !mp->released && !mp->moved && !modeHeldOpened_ && modeHeld >= kPadHold) {
      modeHeldOpened_ = true;
      modeMenu = false;
      tool->openWheel(true);
    }
    bool clicked = mp && mp->released && mb.contains(mp->x, mp->y) && !modeHeldOpened_;
    if (!mp || mp->released) modeHeldOpened_ = false;
    if (clicked) modeMenu = !modeMenu;
    d.rect(mb, Color(0, 0, 0, 120));
    d.rectOutline(mb, std::max(1.0f, s * 0.6f), modeMenu ? ui.theme.accent : Color(255, 255, 255, 110));
    Rect gl{mb.x + ui.u(2), mb.y, ui.u(20), mb.h};
    drawGlyph(gl, (int)mode, Color(255, 255, 255));
    {  // (the name in smaller type when it would run past the caret)
      float px = ui.textPx(0.5f);
      const float room = mb.r() - ui.u(8) - (gl.r() + ui.u(1));
      while (px > 1 && d.textWidth(kModeNames[(int)mode], px) > room) px -= 1;
      d.text(gl.r() + ui.u(1), mb.cy() - 4 * px, kModeNames[(int)mode], px, ui.theme.text);
    }
    if (mp && !mp->released && !mp->moved && !modeHeldOpened_ && modeHeld > 0.12)  // (holding: the wheel is coming)
      holdRing(d, vec2(mb.cx(), mb.y - ui.u(16)), ui.u(11), std::max(2.0f, ui.s * 1.2f), (float)((modeHeld - 0.12) / (kPadHold - 0.12)));
    // caret
    d.triangle(vec2(mb.r() - ui.u(7), mb.cy() + ui.u(2)), vec2(mb.r() - ui.u(3), mb.cy() + ui.u(2)), vec2(mb.r() - ui.u(5), mb.cy() - ui.u(2)),
               Color(255, 255, 255, 180));
    if (modeMenu) {
      float ih = ui.u(26);
      Rect menu{mb.x - ui.u(20), mb.y - kToolModes * ih - ui.u(4), mb.w + ui.u(20), kToolModes * ih + ui.u(2)};
      ui.blocker(menu);
      d.rect(menu, Color(20, 20, 26, 230));
      for (int i = 0; i < kToolModes; i++) {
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
    // undo (and redo, once undo was used) left of the mode button, for a few seconds after each change by hand:
    // the same steps as Ctrl+Z and the `undo` command
    const double kUndoShow = 6.0;
    bool showUndo = sessionTime - std::max(handAt, undoShown_) < kUndoShow;
    bool showRedo = sessionTime - undoShown_ < kUndoShow;
    if (!modeMenu && (showUndo || showRedo)) {
      auto undoBtn = [&](Rect r, bool redo) {
        WidgetId id = ui.id(redo ? "redo_btn" : "undo_btn");
        ui.hit(id, r);
        Pointer* p = ui.owned(id);
        d.rect(r, Color(0, 0, 0, 120));
        d.rectOutline(r, std::max(1.0f, s * 0.6f), Color(255, 255, 255, p ? 220 : 110));
        // a hooked arrow: an arch over the top, its head pointing down at the start (undo: left; redo: right)
        float k = r.h * 0.3f, t = std::max(1.0f, s * 0.9f), sx = redo ? -1.0f : 1.0f;
        vec2 c(r.cx(), r.cy() + k * 0.3f);
        const int seg = 10;
        for (int i = 0; i < seg; i++) {
          float a0 = PI * i / seg, a1 = PI * (i + 1) / seg;
          d.line(c + vec2(sx * std::cos(a0) * k, -std::sin(a0) * k), c + vec2(sx * std::cos(a1) * k, -std::sin(a1) * k), t * 1.3f,
                 Color(255, 255, 255, 230));
        }
        vec2 end = c + vec2(-sx * k, 0);
        d.triangle(end + vec2(0, k * 0.75f), end + vec2(-k * 0.45f, -k * 0.05f), end + vec2(k * 0.45f, -k * 0.05f),
                   Color(255, 255, 255, 230));
        if (p && p->released && r.contains(p->x, p->y)) undoHand(redo);
      };
      Rect rb{mb.x - ui.u(40), mb.y, ui.u(34), mb.h};
      Rect ub{rb.x - ui.u(38), mb.y, ui.u(34), mb.h};
      if (showUndo) undoBtn(ub, false);
      if (showRedo) undoBtn(rb, true);
    }
  }

  // ---------------------------------------------------------- rotation pad (Place and Inside) and its settings
  {
    bool placing = pcControls || mode == ToolMode::Place || mode == ToolMode::Inside || bodies.heldId() ||
                   (mode == ToolMode::Select && tool && tool->floating());  // (it turns, mirrors and sizes a floating copy)
    if (!placing || creative->open || !ready) padMenu = false;
    if (placing && !creative->open && ready && !(touchHud && modeMenu)) {
      if (pcControls) {
        // keys only (see keyDown): no buttons on screen, the ghost shows each turn; R opens the settings,
        // which the mouse reaches (it is let go while they are open)
        if (padMenu) drawPadMenu(ui, Rect{W, H, 0, 0});
      } else {
        // above the mode button, below the top bar however short the screen
        float c = std::min(ui.u(32), std::max(ui.u(20), (H - ui.u(150) - ui.u(40)) / 3));
        Rect area{W - ui.u(12) - 3 * c, H - ui.u(150) - 3 * c, 3 * c, 3 * c};
        drawPad(ui, area);
        if (padMenu) drawPadMenu(ui, area);
      }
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
    if (pad.fixed && (mode == ToolMode::Place || mode == ToolMode::Inside || pcControls)) {
      // (the placing settings' Static is on: what is placed stays where it is)
      float px = ui.textPx(0.5f);
      const char* tag = "STATIC";
      float tw = d.textWidth(tag, px) + ui.u(6);
      Rect tr{x0 + selected * slot + slot * 0.5f - tw * 0.5f, y0 - ui.u(2) - ui.u(11), tw, ui.u(9)};
      d.rect(tr, Color(40, 90, 150, 220));
      d.text(std::round(tr.x + ui.u(3)), std::round(tr.cy() - 4 * px), tag, px, Color(255, 255, 255));
    }
    // the powers on (the Build wheel's) and survival building: small chips right of the hotbar (wrapping upward, clear
    // of the arrows on a phone)
    {
      std::vector<std::string> chips;
      if (buildSurvival) chips.push_back("SURVIVAL");
      if (powers.air) chips.push_back("AIR " + std::to_string((int)std::lround(airDistance())));
      if (powers.replace) chips.push_back("REPLACE");
      if (powers.fast) chips.push_back("FAST");
      if (powers.farReach && !buildSurvival) chips.push_back("FAR REACH");
      const float px = ui.textPx(0.5f), left = x0 + total + ui.u(6), right = pcControls ? W - ui.u(8) : W - ui.u(64);
      float cx = left, cy = y0 + slot * 0.5f - ui.u(5);
      for (auto& c : chips) {
        const float tw = d.textWidth(c, px) + ui.u(6);
        if (cx + tw > right && cx > left) {
          cx = left;
          cy -= ui.u(12);
        }
        Rect tr{cx, cy, tw, ui.u(10)};
        d.rect(tr, Color(0, 0, 0, 150));
        d.rectOutline(tr, std::max(1.0f, s * 0.6f), Color(255, 255, 255, 170));
        d.text(std::round(tr.x + ui.u(3)), std::round(tr.cy() - 4 * px), c, px, Color(255, 255, 255));
        cx += tw + ui.u(3);
      }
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
      if (chatOpen) chatOpen = false;
      else openChat("");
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

  // ---------------------------------------------------------- whose ghost it is, over what the others are about to build
  if (g_settings.othersPreviews)
    for (auto& kv : othersGhosts) {
      const BuildGhost& gh = kv.second;
      const Avatar* who = nullptr;
      for (auto& a : avatars)
        if (a.id == kv.first) who = &a;
      if (!who || (gh.cells.empty() && !gh.hasBox && !gh.hasSel)) continue;
      vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
      auto grow = [&](vec3 a, vec3 b) {
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], a[k]); hi[k] = std::max(hi[k], b[k]); }
      };
      if (gh.hasBox) grow(gh.lo.f(), (gh.hi + ivec3(1, 1, 1)).f());
      if (gh.hasSel && gh.cells.empty() && !gh.hasBox) grow(gh.selLo.f(), (gh.selHi + ivec3(1, 1, 1)).f());
      for (auto& c : gh.cells) grow((gh.at + c.first).f(), (gh.at + c.first + ivec3(1, 1, 1)).f());
      vec3 rel = vec3((lo.x + hi.x) * 0.5f, hi.y + 0.6f, (lo.z + hi.z) * 0.5f) - cam.pos;
      if (length(rel) > 240) continue;
      vec4 c = cam.viewProj * vec4(rel.x, rel.y, rel.z, 1);
      if (c.w <= 0.1f) continue;
      float x = (c.x / c.w * 0.5f + 0.5f) * (float)ui.fw - ui.ox, y = (0.5f - c.y / c.w * 0.5f) * (float)ui.fh - ui.oy;
      float tw = d.textWidth(who->name, ui.fontScale * 0.6f);
      Rect r{x - tw * 0.5f - ui.u(2), y - ui.u(9), tw + ui.u(4), ui.u(8)};
      if (r.r() < 0 || r.x > W || r.b() < 0 || r.y > H) continue;
      d.rect(r, Color(0, 0, 0, 90));
      ui.labelCentered(r, who->name, Color(255, 255, 255, 220), 0.6f);
    }

  // ---------------------------------------------------------- the selection's size, over its top
  if (cmds) {
    const cmd::Session& ses = cmds->session(0);
    if (ses.hasSel()) {
      ivec3 lo(std::min(ses.a.x, ses.b.x), std::min(ses.a.y, ses.b.y), std::min(ses.a.z, ses.b.z));
      ivec3 hi(std::max(ses.a.x, ses.b.x), std::max(ses.a.y, ses.b.y), std::max(ses.a.z, ses.b.z));
      ivec3 sz = hi - lo + ivec3(1, 1, 1);
      vec3 top((lo.x + hi.x + 1) * 0.5f, (float)hi.y + 1.4f, (lo.z + hi.z + 1) * 0.5f);
      vec3 rel = top - cam.pos;
      vec4 c = cam.viewProj * vec4(rel.x, rel.y, rel.z, 1);
      if (c.w > 0.1f && length(rel) < 600) {
        float x = (c.x / c.w * 0.5f + 0.5f) * (float)ui.fw - ui.ox, y = (0.5f - c.y / c.w * 0.5f) * (float)ui.fh - ui.oy;
        std::string t = std::to_string(sz.x) + " \xC3\x97 " + std::to_string(sz.y) + " \xC3\x97 " + std::to_string(sz.z) + " = " +
                        cmd::fmtCount((int64_t)sz.x * sz.y * sz.z) + " blocks";
        float px = ui.textPx(0.75f), tw = d.textWidth(t, px);
        Rect r{x - tw * 0.5f - ui.u(3), y - ui.u(12), tw + ui.u(6), ui.u(11)};
        if (r.r() > 0 && r.x < W && r.b() > 0 && r.y < H) {
          // (kept whole on the screen when its middle is near an edge)
          r.x = std::clamp(r.x, ui.u(4), std::max(ui.u(4), W - r.w - ui.u(4)));
          r.y = std::clamp(r.y, ui.u(4), std::max(ui.u(4), H - r.h - ui.u(4)));
          d.rect(r, Color(0, 0, 0, 130));
          d.text(r.x + ui.u(3), std::floor(r.cy() - 4 * px), t, px, Color(255, 255, 255), true);
        }
      }
    }
  }

  // ---------------------------------------------------------- chat
  {
    // the input at the top (what is wrong or how the command goes under it; on a phone the suggestions as chips,
    // on a PC as a list over the chat), then the last lines (more while the chat is open), wrapped: what commands
    // said in their colours, and commands as typed with their words coloured
    float px = ui.textPx(0.75f), lineH = 10 * px, wrapW = std::max(ui.u(120), std::min(W * 0.6f, W - ui.u(16)));
    const float epx = ui.textPx(1);
    float y = ui.u(36);
    Rect tf{}, listAt{};
    auto icon = [&](Rect r, const cmd::Suggestion& sg) {
      int tex = sg.tex >= 0 ? sg.tex : chatEd.ctx.heldTex >= 0 ? chatEd.ctx.heldTex : std::max(0, reg.textureId("stone"));
      int model = sg.model >= 0 ? sg.model : reg.modelFull;
      // (a colour: the block in it)
      uint16_t paint = sg.rgb >= 0 ? reg.internPaint(Paint::of((uint32_t)sg.rgb)) : 0;
      ren.drawStateIcon(d, r, reg.simple(model, tex, 0, paint), (float)ui.time * 0.6f, 0.5f);
    };
    const WidgetId cid = ui.id("chat_field");
    if (chatOpen && chatFocused_ && ui.focused() != cid) chatOpen = false;  // (something else took the keyboard)
    if (chatOpen) {
      if (!chatFocused_) {
        ui.setFocus(cid);
        chatFocused_ = true;
      }
      const bool touch = !pcControls;
      const float bw = ui.u(28), hbw = ui.u(24);
      float fw = std::min(W - ui.u(140) - (touch ? 2 * bw + 2 * hbw + ui.u(8) : 0), ui.u(touch ? 280 : 380));
      tf = {ui.u(62), ui.u(6), fw, ui.u(24)};
      int sent = chatEd.input(ui, reg);
      if (touch) {
        // complete the word, the lines sent before (older, newer: as Up and Down on a keyboard), send
        Rect cb{tf.r() + ui.u(2), tf.y, bw, tf.h}, ub{cb.r() + ui.u(2), tf.y, hbw, tf.h}, db{ub.r() + ui.u(2), tf.y, hbw, tf.h},
            sb{db.r() + ui.u(2), tf.y, bw, tf.h};
        if (ui.button(ui.id("chat_complete"), cb, "\xE2\x87\xA5", chatEd.isCommand())) chatEd.completeWord(reg);  // tab arrow
        if (ui.button(ui.id("chat_older"), ub, "\xE2\x86\x91", chatEd.hasOlder())) chatEd.olderLine(reg);         // up arrow
        if (ui.button(ui.id("chat_newer"), db, "\xE2\x86\x93", chatEd.hasNewer())) chatEd.newerLine(reg);         // down arrow
        if (ui.button(ui.id("chat_send"), sb, "\xE2\x9E\xA4")) sent = 1;                                       // send arrow
      }
      chatEd.draw(ui, cid, tf, epx, true);
      float hy = tf.b() + ui.u(2);
      hy += chatEd.drawHint(ui, tf.x, hy, std::max(tf.w, W - tf.x - ui.u(8)), px);
      listAt = {tf.x, tf.y, std::max(tf.w, std::min(W - tf.x - ui.u(8), ui.u(320))), hy - tf.y};
      if (touch) {
        float used = 0;
        Rect area{ui.u(8), hy + ui.u(3), W - ui.u(16), std::max(0.0f, H * 0.45f - hy)};
        chatEd.drawChips(ui, ui.id("chat_chips"), area, epx, reg, icon, used);
        if (used > 0) hy += used + ui.u(3);
      }
      y = std::max(y, hy + ui.u(4));
      if (sent) {
        std::string msg = chatEd.text;
        while (!msg.empty() && msg.back() == ' ') msg.pop_back();
        cmd::ScriptP sc = chatEd.script;
        chatEd.setText("", reg);
        chatOpen = false;
        chatFocused_ = false;
        ui.unfocus();
        if (!msg.empty()) {
          if (chatHistory.empty() || chatHistory.back() != msg) chatHistory.push_back(msg);
          if (chatHistory.size() > 100) chatHistory.erase(chatHistory.begin());
          if (msg[0] == '/' && sc)  // the words a command used come first in suggestions next time
            for (const cmd::Span& sp : sc->spans) {
              if (sp.cat == cmd::Cat::Texture) cmdRecent["tex:" + std::to_string(sp.id)]++;
              else if (sp.cat == cmd::Cat::Model) cmdRecent["model:" + std::to_string(sp.id)]++;
              else if (sp.cat != cmd::Cat::Number && sp.cat != cmd::Cat::Comment && sp.cat != cmd::Cat::String && sp.pos + sp.len <= (int)msg.size())
                cmdRecent[cmd::normName(msg.substr((size_t)sp.pos, (size_t)sp.len))]++;
            }
        }
        if (!msg.empty() && (!g_mods || g_mods->lua.chat(g_settings.playerName, msg))) {
          if (msg[0] == '/') runCommand(msg);  // a command: the rest of the line says what
          else {
            sendChat(msg);
            if (simulate && cmds) cmds->event("chat", 0, ivec3(0, 0, 0), 0, msg);
          }
        }
      }
    } else if (chatFocused_) {
      chatFocused_ = false;
      ui.unfocus();
    }

    int maxLines = chatOpen ? 14 : 8;
    struct Piece { const ChatLine* line; size_t start, len; Color c; };
    std::vector<Piece> lines;
    std::vector<float> xs;
    std::vector<std::pair<size_t, size_t>> pieces;
    // cut at spaces into pieces no wider than the chat
    auto wrap = [&](const std::string& t) {
      d.textOffsets(t, px, xs);
      pieces.clear();
      for (size_t a = 0; a < t.size();) {
        size_t b = a, brk = std::string::npos;
        while (b < t.size()) {
          size_t nb = utf8Next(t, b);
          if (xs[nb] - xs[a] - px > wrapW && b > a) break;
          b = nb;
          if (t[b - 1] == ' ') brk = b;
        }
        size_t cut = b >= t.size() ? t.size() : (brk != std::string::npos && brk > a ? brk : b);
        pieces.push_back({a, cut - a});
        a = cut;
      }
      if (pieces.empty()) pieces.push_back({0, 0});
    };
    for (size_t i = chat.size(); i-- > 0 && (int)lines.size() < maxLines;) {
      if (!chatOpen && sessionTime - chat[i].time > (chat[i].kind == 2 ? 15 : 10)) continue;
      Color c = ui.theme.text;
      switch (chat[i].kind) {
        case 0: c = Color(196, 200, 212); break;   // what a command found out
        case 1: c = Color(140, 226, 140); break;   // done
        case 2: c = Color(255, 118, 104); break;   // error
        case 3: c = Color(255, 204, 96); break;    // warning
        case 4: c = Color(150, 156, 172); break;   // a command as typed
        default: break;
      }
      const std::string& t = chat[i].text;
      wrap(t);
      for (size_t k = pieces.size(); k-- > 0 && (int)lines.size() < maxLines;) lines.push_back({&chat[i], pieces[k].first, pieces[k].second, c});
    }
    std::vector<TextRun> pr;
    for (size_t k = lines.size(); k-- > 0;) {
      const Piece& p = lines[k];
      std::string part = p.line->text.substr(p.start, p.len);
      float tw = d.textWidth(part, px);
      d.rect({ui.u(8) - px * 2, y - px, tw + px * 4, lineH}, Color(0, 0, 0, 110));
      if (p.line->kind == 4 && !p.line->runs.empty()) {
        pr.clear();
        for (const TextRun& r : p.line->runs) {
          int a = std::max(r.start, (int)p.start), b = std::min(r.start + r.len, (int)(p.start + p.len));
          if (b <= a) continue;
          TextRun q = r;
          q.start = a - (int)p.start;
          q.len = b - a;
          q.style.overKind = LINE_NONE;  // (no lines over the chat's small text)
          pr.push_back(q);
        }
        TextStyle base = cmd::textBase();
        base.fill = p.c;
        d.styledText(ui.u(8), y, part, px, base, pr);
      } else {
        d.text(ui.u(8), y, part, px, p.c);
      }
      y += lineH;
    }
    // what is happening now (game.chat_live: a mod's title, then the last lines of its text as it comes), faint
    // under the lines; it is no chat line and goes when it is over
    if (!liveTitle_.empty() || !liveText_.empty()) {
      auto faint = [&](const std::string& part, Color c, int shade) {
        d.rect({ui.u(8) - px * 2, y - px, d.textWidth(part, px) + px * 4, lineH}, Color(0, 0, 0, shade));
        d.text(ui.u(8), y, part, px, c);
        y += lineH;
      };
      if (!liveTitle_.empty()) {
        wrap(liveTitle_);
        std::string t = liveTitle_.substr(pieces[0].first, pieces[0].second);
        faint(pieces.size() > 1 ? t + "..." : t, Color(150, 214, 255, 190), 70);
      }
      if (!liveText_.empty()) {
        std::string t;  // (one paragraph: its own line breaks become spaces)
        for (char ch : liveText_) {
          if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
          if (ch == ' ' && (t.empty() || t.back() == ' ')) continue;
          t += ch;
        }
        wrap(t);
        for (size_t k = pieces.size() > 3 ? pieces.size() - 3 : 0; k < pieces.size(); k++)
          faint(t.substr(pieces[k].first, pieces[k].second), Color(205, 210, 222, 125), 40);
      }
    }
    if (chatOpen && pcControls) chatEd.drawList(ui, ui.id("chat_list"), listAt, epx, false, reg, icon, 8);
  }

  // ---------------------------------------------------------- the build tools: the wheel, the shape chip, handles
  if (tool && ready && !creative->open) {
    float c = std::min(ui.u(32), std::max(ui.u(20), (H - ui.u(150) - ui.u(40)) / 3));
    Rect area{W - ui.u(12) - 3 * c, H - ui.u(150) - 3 * c, 3 * c, 3 * c};
    tool->drawHUD(ui, area, Rect{W - ui.u(80), H - ui.u(146), ui.u(68), ui.u(26)}, touchHud);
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
        std::string ls2 = strFormat("distant terrain: %d levels to %.0f km, voxels up to %.1f px, %d columns, %d tiles (%d drawn, %dk quads), "
                                    "%d jobs, %d waiting, %.0f ms per column, GPU %.0f of %.0f MB, CPU %.0f of %.0f MB",
                                    L.levels, lod.reach() / VOXELS_PER_METER / 1000,
                                    lodScale_ > 0 ? L.pixels * resAuto_.scale / lodScale_ : L.pixels, L.columns, L.tiles, L.drawn,
                                    rs.lodQuads / 1000, L.jobs, L.queued, L.genMs, L.gpuBytes / 1048576.0, L.gpuBudget / 1048576.0,
                                    L.cpuBytes / 1048576.0, L.cpuBudget / 1048576.0);
        if (L.cardsOff) ls2 += ", trees without cards to fit the memory";
        if (L.wholeTops) ls2 += ", far ground in whole steps to fit the memory";
        if (L.coarserSteps) ls2 += strFormat(", coarser to fit the memory (step %d)", L.coarserSteps);
        if (L.stalled) ls2 += strFormat(", %d coarser for lack of memory", L.stalled);
        if (lod.exactLevels() > 0)
          ls2 += strFormat(", %d exact (%d to make, %.0f ms each)", L.exact, std::max(0, L.exactWaiting), L.exactMs);
        line(ls2, ui.theme.textDim);
      }
    }
  }
  if (g_mods) g_mods->lua.drawHud(ui.sw, ui.sh);
  // a block's panel (Tweak), over everything
  if (tweakUnfocus_) {
    tweakUnfocus_ = false;
    if (!chatOpen) ui.unfocus();
  }
  if (tweak.open && (creative->open || !ready)) closeTweak();
  drawTweak(ui);
}
