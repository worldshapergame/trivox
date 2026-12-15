// The game as commands see it: see gamecmd.h.
#include "game/gamecmd.h"
#include <algorithm>
#include <unordered_map>
#include "app/settings.h"
#include "game/game.h"
#include "sim/sim.h"
#include "world/chunk.h"
#include "world/world.h"

namespace {
// which cells one batch of edits changed: a bit per cell, a chunk at a time (a batch is a chunk's worth or a few
// thousand cells, so this stays small)
struct CellBits {
  std::unordered_map<ivec3, std::vector<uint64_t>, IVec3Hash> m;
  ivec3 lastC{INT32_MIN, 0, 0};
  std::vector<uint64_t>* last = nullptr;
  std::vector<uint64_t>* at(ivec3 c, bool make) {
    if (c == lastC && last) return last;
    auto it = m.find(c);
    if (it == m.end()) {
      if (!make) return nullptr;
      it = m.emplace(c, std::vector<uint64_t>((size_t)CS3 / 64, 0)).first;
    }
    lastC = c;
    last = &it->second;
    return last;
  }
  static int idx(ivec3 p) { return cidx(p.x & (CS - 1), p.y & (CS - 1), p.z & (CS - 1)); }
  static ivec3 chunk(ivec3 p) { return ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS); }
  void add(ivec3 p) {
    int i = idx(p);
    (*at(chunk(p), true))[(size_t)(i >> 6)] |= 1ull << (i & 63);
  }
  bool has(ivec3 p) {
    auto* b = at(chunk(p), false);
    if (!b) return false;
    int i = idx(p);
    return ((*b)[(size_t)(i >> 6)] >> (i & 63)) & 1ull;
  }
};
}  // namespace

World& GameCmdEnv::world() { return *g_.world; }

std::vector<cmd::PlayerInfo> GameCmdEnv::players() {
  std::vector<cmd::PlayerInfo> out;
  const Player& pl = g_.player;
  cmd::PlayerInfo me;
  me.id = 0;
  me.name = g_settings.playerName.empty() ? "Player" : g_settings.playerName;
  me.feet = pl.pos;
  me.eye = pl.eye();
  me.look = pl.forward();
  me.yaw = pl.yaw;
  me.pitch = pl.pitch;
  me.height = pl.height();
  me.flying = pl.flying;
  me.crouching = pl.crouching;
  me.hasMark = g_.tweakThere && !g_.pcControls;
  me.mark = g_.tweakCell;
  out.push_back(me);
  for (auto& a : g_.avatars) {
    cmd::PlayerInfo p;
    p.id = a.id;
    p.name = a.name;
    p.feet = a.feet;
    p.eye = a.eye;
    p.look = length(a.look) > 1e-3f ? normalize(a.look) : vec3(0, 0, -1);
    p.yaw = a.yaw;
    p.pitch = a.pitch;
    p.height = a.crouching ? Player::CROUCH_H : Player::STAND_H;
    p.flying = a.flying;
    p.crouching = a.crouching;
    p.hasMark = a.hasMark;
    p.mark = a.mark;
    out.push_back(p);
  }
  return out;
}

void GameCmdEnv::output(int player, const std::string& text, int kind) {
  if (player <= 0) g_.addChat(text, kind);  // (-1: everyone, here too)
  if (player != 0 && g_.onCommandOutput) g_.onCommandOutput(player, text, kind);
}

void GameCmdEnv::say(const std::string& from, const std::string& text) { output(-1, "[" + from + "] " + text, -1); }

void GameCmdEnv::teleport(int player, vec3 feet) {
  if (player == 0) {
    Player& pl = g_.player;
    pl.pos = feet;
    pl.vel = vec3(0, 0, 0);
    pl.eyeSmooth = 0;
    // somewhere not loaded yet: wait there ("Generating terrain...") until the ground is
    ivec3 c(ifloor(feet.x) >> CS_BITS, ifloor(feet.y) >> CS_BITS, ifloor(feet.z) >> CS_BITS);
    if (!g_.world->chunkReady(c)) g_.ready = false;
    return;
  }
  for (auto& a : g_.avatars)
    if (a.id == player) {
      vec3 d = feet - a.feet;
      a.feet = feet;
      a.pos = feet;
      a.eye += d;
    }
  Game::PlayerDo d;
  d.what = Game::PlayerDo::TP;
  d.pos = feet;
  if (g_.onPlayerDo) g_.onPlayerDo(player, d);
}

void GameCmdEnv::setFlying(int player, bool on) {
  if (player == 0) {
    g_.player.flying = on;
    if (on) g_.player.vel = vec3(0, 0, 0);
    return;
  }
  for (auto& a : g_.avatars)
    if (a.id == player) a.flying = on;
  Game::PlayerDo d;
  d.what = Game::PlayerDo::FLY;
  d.on = on;
  if (g_.onPlayerDo) g_.onPlayerDo(player, d);
}

void GameCmdEnv::look(int player, float yaw, float pitch) {
  pitch = std::clamp(pitch, -1.55f, 1.55f);
  if (player == 0) {
    g_.player.yaw = yaw;
    g_.player.pitch = pitch;
    return;
  }
  for (auto& a : g_.avatars)
    if (a.id == player) {
      a.yaw = yaw;
      a.pitch = pitch;
      a.look = vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
    }
  Game::PlayerDo d;
  d.what = Game::PlayerDo::LOOK;
  d.yaw = yaw;
  d.pitch = pitch;
  if (g_.onPlayerDo) g_.onPlayerDo(player, d);
}

bool GameCmdEnv::give(int player, uint32_t state, int slot) {
  if (slot > 8) return false;
  if (player == 0) {
    g_.hotbar[slot < 0 ? g_.selected : slot] = state;
    if (slot >= 0) g_.selected = slot;
    return true;
  }
  bool found = false;
  for (auto& a : g_.avatars)
    if (a.id == player) {
      if (slot < 0) a.held = state;
      found = true;
    }
  if (!found || !g_.onPlayerDo) return false;
  Game::PlayerDo d;
  d.what = Game::PlayerDo::GIVE;
  d.state = state;
  d.slot = slot;
  g_.onPlayerDo(player, d);
  return true;
}

uint32_t GameCmdEnv::held(int player) {
  if (player == 0) return g_.hotbar[g_.selected];
  for (auto& a : g_.avatars)
    if (a.id == player) return a.held;
  return 0;
}

// What a command changed goes where explosions' edits go: light near it is worked out again (further for what
// glows), bodies near it wake, what it took away from under something may leave that hanging on nothing (it comes
// loose and falls, as when you break it by hand), sand, water, gas and fire at its edge move on, and the other
// players get the cells.
void GameCmdEnv::edited(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old) {
  if (!g_.world || edits.empty()) return;
  const Registry& reg = g_.world->reg();
  g_.bodies.onSimEdits(edits, old, false);
  CellBits in;
  for (auto& e : edits) in.add(e.first);
  std::vector<ivec3> plain, glow, seeds;
  plain.reserve(edits.size());
  for (size_t i = 0; i < edits.size(); i++) {
    ivec3 p = edits[i].first;
    uint32_t a = old[i], b = edits[i].second;
    const BlockState& as = reg.state(a);
    const BlockState& bs = reg.state(b);
    bool gl = (a && (as.flags & SF_EMISSIVE)) || (b && (bs.flags & SF_EMISSIVE));
    (gl ? glow : plain).push_back(p);
    bool supportGone = a && (as.bonds || as.colTop > 0) && !(b && bs.bonds);
    // (a block made loose again, static sand say, moves now: its cell is woken too)
    bool moves = (a && as.motion() != Physics::None) || (b && bs.motion() != Physics::None) || (a && b && as.fixed != bs.fixed);
    if (a && b && as.fixed && !bs.fixed && bs.bonds) seeds.push_back(p);  // (no longer static: does anything hold it?)
    if (!supportGone && !moves) continue;
    // only the edge of what changed matters: inside it there is nothing left to fall or to flow
    bool edge = false;
    for (int f = 0; f < 6; f++) {
      ivec3 q = p + DIRS[f];
      if (in.has(q)) continue;
      edge = true;
      if (supportGone) seeds.push_back(q);
    }
    if (edge && g_.simulate) g_.sim->wake(p);
  }
  if (!plain.empty()) g_.lighting.onBlocksChanged(plain);
  if (!glow.empty()) g_.lighting.onBlocksChanged(glow, 28.0f);
  if (!seeds.empty()) g_.bodies.addSeeds(seeds);
  if (g_.onSimEdits) g_.onSimEdits(edits);
}

void GameCmdEnv::clockChanged() {
  if (g_.onClockChanged) g_.onClockChanged();
}

void GameCmdEnv::toast(int player, const std::string& text) {
  if (player <= 0) g_.toast(text, 3.5);
  if (player != 0 && g_.onRemoteToast) {
    if (player > 0) g_.onRemoteToast(player, text);
    else
      for (auto& a : g_.avatars) g_.onRemoteToast(a.id, text);
  }
}

vec3 GameCmdEnv::spawn() { return g_.spawnPoint(); }
void GameCmdEnv::save() { g_.save(); }
double GameCmdEnv::now() { return g_.cmdClock; }

// A build turned by any angle becomes one rigid body, turned the way a grabbed one is (drawn and lit turned, landing
// on what is under it): the bodies are the host's, and the other players get it as they get any body.
int GameCmdEnv::canTurn(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float& lift, std::string& why) {
  int r = g_.bodies.canTurnCells(cells, q, pivot, lift);
  if (r < 0) why = "it is too big to turn by that angle (turn a smaller part, or a quarter turn at a time)";
  return r;
}
uint32_t GameCmdEnv::turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float lift) {
  return g_.bodies.turnCells(cells, q, pivot, lift);
}
bool GameCmdEnv::removeBody(uint32_t id) { return g_.bodies.remove(id); }

// The rules of the world: the motion each stops sleeps where it is (and moves on when it starts again); with
// explosives off nothing goes off. (Command blocks and time are the command host's and the world's own.)
void GameCmdEnv::ruleChanged(const std::string& name, bool on) {
  if (name == "sand falls") g_.sim->setStill(Physics::Powder, !on);
  else if (name == "liquids flow") g_.sim->setStill(Physics::Liquid, !on);
  else if (name == "gas rises") g_.sim->setStill(Physics::Gas, !on);
  else if (name == "fire burns") g_.sim->setStill(Physics::Fire, !on);
  else if (name == "explosives") g_.blasts.enabled = on;
  else if (name == "survival building") {
    g_.buildSurvival = on;
    if (g_.onClockChanged) g_.onClockChanged();  // (a shared game: everyone learns it with the clock, at once)
  }
}

// Explosives set off by a command: one spark for each joined group (a blast takes every explosive voxel joined to
// the one lit), each after `fuse` seconds
void GameCmdEnv::ignite(const std::vector<ivec3>& cells, float fuse) {
  std::unordered_set<ivec3, IVec3Hash> left(cells.begin(), cells.end());
  std::vector<ivec3> stack;
  for (ivec3 c : cells) {
    if (!left.erase(c)) continue;
    g_.blasts.ignite(c, fuse);
    stack.push_back(c);
    while (!stack.empty()) {
      ivec3 p = stack.back();
      stack.pop_back();
      for (auto& d : DIRS)
        if (left.erase(p + d)) stack.push_back(p + d);
    }
  }
}

// Cells a command cut loose (drop, launch): one body, thrown at vel, turning a little as a thrown thing does
bool GameCmdEnv::throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 vel) {
  if (cells.empty()) return false;
  float sp = length(vel) * 0.04f;
  vec3 spin(vel.z * 0.03f, 0, -vel.x * 0.03f);
  if (sp <= 0) spin = vec3(0, 0, 0);
  return g_.bodies.throwCells(cells, vel, spin) != 0;
}

// (only the player at this screen: a visitor's /tutorial says where the tutorials are instead)
std::string GameCmdEnv::dataDir() { return g_.dir; }
bool GameCmdEnv::openTutorial(int player, const std::string& words) { return player == 0 && g_.onTutorial && g_.onTutorial(words); }

void GameCmdEnv::setSpawn(vec3 feet) {
  g_.spawnSet = true;
  g_.spawnAt = feet;
}
