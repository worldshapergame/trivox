#include "net/netgame.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include "app/app.h"
#include "app/settings.h"
#include "core/json.h"
#include "core/util.h"
#include "game/game.h"
#include "cmd/host.h"
#include "mods/mods.h"
#include "net/portmap.h"
#include "net/stun.h"
#include "sim/sim.h"

namespace {
// reliable messages: client -> host
enum : uint8_t { C_HELLO = 1, C_MODREQ, C_READY, C_CHUNKREQ, C_SETS, C_CHAT, C_BODYREQ, C_MODMSG, C_BYE, C_TIME, C_CMD, C_CBLOCK, C_GHOST };
// reliable messages: host -> client
enum : uint8_t {
  H_WELCOME = 101, H_REJECT, H_MODDATA, H_START, H_CHUNK, H_SETS, H_CHAT, H_JOIN, H_LEAVE, H_TIME,
  H_BODY, H_BODYPOS, H_BODYDEL, H_HELD, H_TOAST, H_MODMSG, H_BYE, H_FX, H_CMDOUT, H_PLAYERDO, H_CBLOCK, H_DEFS, H_GHOST
};
// datagrams
enum : uint8_t { U_PLAYER = 201, U_PLAYERS = 202 };
// signalling notes (through the brokers, encrypted)
// offers and answers end with the protocol version (protocol 10 on; S_OLD answers an offer from another version)
enum : uint8_t { S_OFFER = 1, S_ANSWER = 2, S_FULL = 3, S_OLD = 4 };

// What each side says about its network, in one byte at the end of the offer and of the answer (older versions
// leave it out): the NAT's mapping (net/stun.h) in the low bits, whether IPv6 works, and whether the router
// forwards a port. When a connection fails it says whose network is the hard one.
enum : uint8_t { NAT_IPV6 = 0x10, NAT_FORWARDED = 0x20, NAT_KNOWN = 0x80 };
static uint8_t natByte() {
  uint8_t b = 0;
  NatReport r;
  if (natProbeReady(&r)) b = NAT_KNOWN | (uint8_t)(r.mapping & 3) | (r.ipv6 ? NAT_IPV6 : 0);
  PortMapper::Status st = PortMapper::get().status();
  if (!st.method.empty() && !st.behindAnotherNat) b |= NAT_FORWARDED;
  return b;
}
// strict mapping and no forwarded port: reachable only from friendlier networks
static bool strictNat(uint8_t b) { return (b & NAT_KNOWN) && (b & 3) == NatReport::Strict && !(b & NAT_FORWARDED); }
static std::string natText(uint8_t b) {
  if (!(b & NAT_KNOWN)) return "unknown";
  std::string s = natName((NatReport::Mapping)(b & 3));
  if (b & NAT_IPV6) s += ", IPv6";
  if (b & NAT_FORWARDED) s += ", port forwarded";
  return s;
}
// why a direct connection failed, as far as the two reports tell
std::string failureText(uint8_t mine, uint8_t host) {
  if (strictNat(mine) && strictNat(host))
    return "Couldn't connect: your network and the host's are both strict (common on mobile data), so they can't "
           "reach each other. One of you can switch to Wi-Fi or a phone's hotspot.";
  if (strictNat(mine))
    return "Couldn't connect to the host's device. Your network is strict (common on mobile data); try Wi-Fi or a "
           "phone's hotspot.";
  if (strictNat(host))
    return "Couldn't connect to the host's device. The host's network is strict; the host can try Wi-Fi or a "
           "phone's hotspot.";
  return "Couldn't connect to the host's device. Both networks may block direct connections; try another network.";
}

constexpr uint32_t kMagic = 0x31585654;  // "TVX1"
constexpr int kMaxPlayers = 8;
constexpr size_t kModPart = 48 * 1024;

void putF64(ByteWriter& w, double d) { uint64_t u; memcpy(&u, &d, 8); w.u64(u); }
double getF64(ByteReader& r) { uint64_t u = r.u64(); double d; memcpy(&d, &u, 8); return d; }
// the world's clock: time of day, day count, whether time passes
void putClock(ByteWriter& w, const World& W) {
  putF64(w, W.time);
  w.u64((uint64_t)W.day);
  w.u8(W.timeCycle ? 1 : 0);
}
bool getClock(ByteReader& r, double& time, int64_t& day, bool& cycle) {
  time = getF64(r);
  day = (int64_t)r.u64();
  cycle = r.u8() != 0;
  if (r.err || !std::isfinite(time) || day < 0 || day > 1000000000LL) return false;
  time -= std::floor(time);
  return true;
}
void putVec(ByteWriter& w, vec3 v) { w.f32(v.x); w.f32(v.y); w.f32(v.z); }
vec3 getVec(ByteReader& r) { vec3 v; v.x = r.f32(); v.y = r.f32(); v.z = r.f32(); return v; }
void putIvec(ByteWriter& w, ivec3 v) { w.i32(v.x); w.i32(v.y); w.i32(v.z); }
ivec3 getIvec(ByteReader& r) { ivec3 v; v.x = r.i32(); v.y = r.i32(); v.z = r.i32(); return v; }

// A ghost (what a player is about to build, Game::BuildGhost) in a message: none, or its look, its cells (4096 at
// most; their states as the world file writes them), its outline and the build tools' repeats on (for their guides)
static constexpr size_t kGhostCellsMax = 4096;
static constexpr size_t kGhostRepeatsMax = 4, kGhostPathMax = 32;
static constexpr int64_t kGhostSelMax = 1 << 20;  // (a selection's side, at most: brackets drawn for anything sane)
static void putD3(ByteWriter& w, build::D3 v) { w.f32((float)v.x); w.f32((float)v.y); w.f32((float)v.z); }
static build::D3 getD3(ByteReader& r, bool& bad) {
  build::D3 v;
  for (int i = 0; i < 3; i++) {
    float f = r.f32();
    if (!std::isfinite(f) || std::fabs(f) > 1e8f) bad = true;
    else v[i] = f;
  }
  return v;
}
static void putRepeats(ByteWriter& w, const std::vector<build::Repeat>& reps) {
  size_t n = std::min(reps.size(), kGhostRepeatsMax);
  w.u8((uint8_t)n);
  for (size_t i = 0; i < n; i++) {
    const build::Repeat& rp = reps[i];
    w.u8(rp.kind);
    putD3(w, rp.point);
    w.u8((uint8_t)std::clamp(rp.planes, 0, 3));
    for (int k = 0; k < 3; k++) putD3(w, rp.normal[k]);
    w.u16((uint16_t)std::clamp(rp.count, 1, build::kMaxRepeatCount));
    for (int a = 0; a < 3; a++)
      for (int c = 0; c < 3; c++) w.f32((float)rp.step.R[a][c]);
    w.f32((float)rp.step.size);
    putD3(w, rp.step.pivot);
    putD3(w, rp.step.shift);
    size_t np = std::min(rp.path.size(), kGhostPathMax);
    w.u8((uint8_t)np);
    for (size_t k = 0; k < np; k++) putD3(w, rp.path[k]);
    w.u8(rp.follow ? 1 : 0);
  }
}
static bool getRepeats(ByteReader& r, std::vector<build::Repeat>& reps) {
  reps.clear();
  size_t n = r.u8();
  if (n > kGhostRepeatsMax) return false;
  bool bad = false;
  for (size_t i = 0; i < n && !r.err; i++) {
    build::Repeat rp;
    uint8_t kind = r.u8();
    if (kind > build::Repeat::Radial) return false;
    rp.kind = (build::Repeat::Kind)kind;
    rp.point = getD3(r, bad);
    rp.planes = std::min<int>(r.u8(), 3);
    for (int k = 0; k < 3; k++) rp.normal[k] = getD3(r, bad);
    rp.count = std::clamp<int>(r.u16(), 1, build::kMaxRepeatCount);
    for (int a = 0; a < 3; a++)
      for (int c = 0; c < 3; c++) {
        float f = r.f32();
        if (!std::isfinite(f) || std::fabs(f) > 2) bad = true;
        else rp.step.R[a][c] = f;
      }
    float sz = r.f32();
    if (!std::isfinite(sz) || sz <= 0 || sz > 64) bad = true;
    else rp.step.size = sz;
    rp.step.pivot = getD3(r, bad);
    rp.step.shift = getD3(r, bad);
    size_t np = r.u8();
    if (np > kGhostPathMax) return false;
    for (size_t k = 0; k < np; k++) rp.path.push_back(getD3(r, bad));
    rp.follow = r.u8() != 0;
    reps.push_back(rp);
  }
  return !bad && !r.err;
}
static void putGhost(ByteWriter& w, World& world, const Game::BuildGhost* g) {
  w.u8(g ? 1 : 0);
  if (!g) return;
  w.u8(g->look);
  putIvec(w, g->at);
  w.u8(g->hasBox ? 1 : 0);
  if (g->hasBox) {
    putIvec(w, g->lo);
    putIvec(w, g->hi);
  }
  size_t n = std::min(g->cells.size(), kGhostCellsMax);
  w.varu(n);
  for (size_t i = 0; i < n; i++) {
    putIvec(w, g->cells[i].first);
    world.writeState(w, g->cells[i].second);
  }
  putRepeats(w, g->repeats);
  w.u8(g->hasSel ? 1 : 0);  // (Select: their selection, as corner brackets)
  if (g->hasSel) {
    putIvec(w, g->selLo);
    putIvec(w, g->selHi);
  }
}
static bool getGhost(ByteReader& r, World& world, Game::BuildGhost& g, bool& has) {
  has = r.u8() != 0;
  if (!has) return !r.err;
  g = Game::BuildGhost();
  g.look = r.u8();
  if (g.look < 1 || g.look > 3) g.look = 1;
  g.at = getIvec(r);
  g.hasBox = r.u8() != 0;
  if (g.hasBox) {
    g.lo = getIvec(r);
    g.hi = getIvec(r);
  }
  size_t n = (size_t)r.varu();
  if (n > kGhostCellsMax) return false;
  for (size_t i = 0; i < n && !r.err; i++) {
    ivec3 p = getIvec(r);
    uint32_t s = world.readState(r);
    if (s && std::abs(p.x) < 64 && std::abs(p.y) < 64 && std::abs(p.z) < 64) g.cells.push_back({p, s});
  }
  if (r.err || !getRepeats(r, g.repeats)) return false;
  g.hasSel = r.u8() != 0;
  if (g.hasSel) {
    g.selLo = getIvec(r);
    g.selHi = getIvec(r);
    for (int k = 0; k < 3; k++)
      if (g.selHi[k] < g.selLo[k] || (int64_t)g.selHi[k] - g.selLo[k] > kGhostSelMax) g.hasSel = false;
  }
  return !r.err;
}

// a command block: its cell, then whether it has commands, and what (text, trigger, its numbers, signal, on)
void putCmdBlock(ByteWriter& w, ivec3 p, const cmd::CmdBlock* b) {
  w.i32(p.x); w.i32(p.y); w.i32(p.z);
  w.u8(b ? 1 : 0);
  if (!b) return;
  w.str(b->text);
  w.u8(b->trigger);
  putF64(w, b->param);
  putF64(w, b->period);
  w.str(b->signal);
  w.u8(b->enabled ? 1 : 0);
}
bool getCmdBlock(ByteReader& r, ivec3& p, bool& has, cmd::CmdBlock& b) {
  p.x = r.i32(); p.y = r.i32(); p.z = r.i32();
  has = r.u8() != 0;
  if (has) {
    b.text = r.str();
    b.trigger = r.u8();
    b.param = getF64(r);
    b.period = getF64(r);
    b.signal = r.str();
    b.enabled = r.u8() != 0;
  }
  if (r.err || b.text.size() > cmd::CMD_TEXT_MAX || b.signal.size() > 256 || b.trigger >= cmd::TR_COUNT || !std::isfinite(b.param) ||
      !std::isfinite(b.period))
    return false;
  b.param = std::clamp(b.param, 0.0, 1e6);
  b.period = std::clamp(b.period, 0.05, 1e6);
  return true;
}
bool finite3(vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

uint32_t colorFor(const std::string& name) {
  uint64_t h = hash64(name.data(), name.size(), 77);
  float hue = (float)(h % 360) / 60.0f, s = 0.6f, v = 0.72f;
  int i = (int)hue;
  float f = hue - (float)i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  float r, g, b;
  switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
  }
  return (uint32_t)(r * 255) | (uint32_t)(g * 255) << 8 | (uint32_t)(b * 255) << 16;
}
Color toColor(uint32_t c) { return Color((uint8_t)(c & 255), (uint8_t)((c >> 8) & 255), (uint8_t)((c >> 16) & 255)); }
std::string platformName() {
#if defined(__ANDROID__)
  return "Android";
#elif defined(_WIN32)
  return "Windows";
#else
  return "Linux";
#endif
}
ivec3 chunkOf(ivec3 p) { return ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS); }
}  // namespace

std::string connectFailure(uint8_t mine, uint8_t host) { return failureText(mine, host); }

NetGame::NetGame(App& app) : app_(app) {
  removeTree(sessionDir());  // what a visit that ended badly left behind
}

NetGame::~NetGame() { reset(); }

std::string NetGame::sessionDir() const { return pathJoin(app_.dataDir, "visit"); }
Game* NetGame::game() const { return app_.game.get(); }

int NetGame::readyClients() const {
  int n = 0;
  for (auto& c : clients_) n += c->st == Client::Ready;
  return n;
}

std::vector<NetGame::PlayerInfo> NetGame::playerList() const {
  std::vector<PlayerInfo> r;
  r.push_back({myId_, g_settings.playerName, colorFor(g_settings.playerName)});
  if (role == Role::Host)
    for (auto& c : clients_)
      if (c->st == Client::Ready) r.push_back({c->id, c->r.name, c->r.color});
  if (role == Role::Client)
    for (auto& o : others_) r.push_back({o.id, o.name, o.color});
  return r;
}

std::string NetGame::nameOf(int id) const {
  if (id == myId_) return g_settings.playerName;
  for (auto& c : clients_)
    if (c->id == id) return c->r.name;
  for (auto& o : others_)
    if (o.id == id) return o.name;
  return "";
}

bool NetGame::muted(int id) const {
  if (id < 0 || id == myId_) return false;
  return muted_.count(id) || g_settings.isBlocked(nameOf(id));
}

void NetGame::setMuted(int id, bool on) {
  if (on) muted_.insert(id);
  else muted_.erase(id);
  logInfo("[net] %s %s", nameOf(id).c_str(), on ? "muted" : "unmuted");
}

void NetGame::block(int id) {
  std::string name = nameOf(id);
  if (name.empty() || id == myId_) return;
  if (!g_settings.isBlocked(name)) {
    g_settings.blocked.push_back(name);
    g_settings.save(pathJoin(app_.dataDir, "settings.json"));
  }
  logInfo("[net] %s blocked", name.c_str());
  if (role == Role::Host) kick(id);
}

void NetGame::kick(int id) {
  if (role != Role::Host) return;
  for (auto& c : clients_)
    if (c->id == id) refuse(*c, "The host removed you from the game.", "removed by the host");
}

void NetGame::refuse(Client& c, const std::string& why, const std::string& logWhy) {
  if (c.dropAt > 0) return;
  ByteWriter w;
  w.u8(H_REJECT);
  w.str(why);
  sendTo(c, w.buf);
  c.dropAt = nowSeconds() + 1.0;  // (a moment for the reason to arrive before the connection closes)
  c.dropWhy = logWhy;
}

void NetGame::heard(int from, const std::string& line) {
  if (from < 0) return;
  auto& d = said_[from];
  d.push_back(line);
  while (d.size() > 20) d.pop_front();
}

std::string NetGame::reportText(int id) const {
  std::string name = nameOf(id);
  time_t t = time(nullptr);
  char when[40];
  strftime(when, sizeof when, "%Y-%m-%d %H:%M UTC", gmtime(&t));
  std::string s = "Player: " + name + "\nWhen: " + when + "\nTrivox " + TRIVOX_VERSION + " on " + platformName() +
                  "\n\nWhat happened (please describe it):\n\n\nWhat they said lately:\n";
  auto it = said_.find(id);
  if (it == said_.end() || it->second.empty()) s += "(nothing)\n";
  else
    for (auto& l : it->second) s += l + "\n";
  return s;
}

// ------------------------------------------------------------------ shared
void NetGame::reset() {
  pump_.stop();
  sig_.stop();
  clients_.clear();
  muted_.clear();
  said_.clear();
  host_.reset();
  outEdits_.clear();
  pending_.clear();
  bodiesSent_.clear();
  modZips_.clear();
  others_.clear();
  need_.clear();
  requested_.clear();
  {
    std::lock_guard<std::mutex> l(arrivedMu_);
    arrived_.clear();
  }
  myEdits_.clear();
  dl_.clear();
  dlSize_.clear();
  mods.clear();
  dlDone = dlTotal = 0;
  pendingStart_.clear();
  role = Role::Off;
  step = Step::None;
  code.clear();
  myId_ = 0;
  nextId_ = 1;
}

void NetGame::fail(const std::string& why) {
  logInfo("[net] %s", why.c_str());
  leave(why);
}

void NetGame::writeEdits(ByteWriter& w, const std::vector<std::pair<ivec3, uint32_t>>& e) {
  ByteWriter raw;
  raw.varu(e.size());
  for (auto& x : e) {
    putIvec(raw, x.first);
    game()->world->writeState(raw, x.second);
  }
  if (raw.buf.size() > 600) {
    w.u8(1);
    w.blob(compressBytes(raw.buf.data(), raw.buf.size(), 1));
  } else {
    w.u8(0);
    w.bytes(raw.buf.data(), raw.buf.size());
  }
}

std::vector<std::pair<ivec3, uint32_t>> NetGame::readEdits(ByteReader& r) {
  std::vector<std::pair<ivec3, uint32_t>> out;
  std::vector<uint8_t> unpacked;
  ByteReader* rr = &r;
  ByteReader sub(nullptr, 0);
  if (r.u8() == 1) {
    auto b = r.blob();
    if (!decompressBytes(b.data(), b.size(), unpacked)) return out;
    sub = ByteReader(unpacked);
    rr = &sub;
  }
  size_t n = (size_t)rr->varu();
  if (n > 2000000) return out;
  out.reserve(n);
  for (size_t i = 0; i < n && !rr->err; i++) {
    ivec3 p = getIvec(*rr);
    uint32_t s = game()->world->readState(*rr);
    if (!rr->err) out.push_back({p, s});
  }
  return out;
}

void NetGame::detachGame() {
  Game* g = game();
  if (!g) return;
  g->shared = false;
  g->othersGhosts.clear();
  ghostSent_.clear();
  g->onWorldEdit = nullptr;
  g->onSimEdits = nullptr;
  g->onBulkEdits = nullptr;
  g->onChatSend = nullptr;
  g->onClockChanged = nullptr;
  g->onBlastFx = nullptr;
  g->onRemoteToast = nullptr;
  g->onCommandSend = nullptr;
  g->onCommandOutput = nullptr;
  g->onPlayerDo = nullptr;
  g->onCmdBlockSend = nullptr;
  g->onDefsChanged = nullptr;
  if (g->cmds) g->cmds->blocks.onChanged = nullptr;
  g->extraCenters.clear();
  g->avatars.clear();
  g->bodies.onNetRequest = nullptr;
  for (auto& c : clients_) g->bodies.dropHolder(c->id);
  g_modHooks.netSend = nullptr;
}

void NetGame::leave(const std::string& why) {
  if (leaving_) return;
  leaving_ = true;
  if (role == Role::Host) {
    ByteWriter w;
    w.u8(H_BYE);
    broadcast(w.buf);
    // give the goodbye a moment to leave (it is also noticed when the connection goes quiet)
    double t = nowSeconds();
    while (nowSeconds() - t < 0.15) {
      size_t b = 0;
      for (auto& c : clients_) b += c->peer->backlog();
      if (!b) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    detachGame();
    reset();
    if (!why.empty()) app_.message(why);
  } else if (role == Role::Client) {
    if (host_ && host_->connected()) {
      ByteWriter w;
      w.u8(C_BYE);
      host_->send(w.buf);
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
    }
    bool hadGame = step == Step::Loading || step == Step::Playing;
    detachGame();
    reset();
    if (hadGame && app_.game) app_.leaveWorld();
    // the visit is over: the downloaded mods and the world copy go, and the player's own mods come back
    auto& M = app_.mods;
    bool wasSession = M.sessionActive;
    M.sessionActive = false;
    M.session.clear();
    removeTree(sessionDir());
    if (wasSession) {
      std::string err;
      app_.reloadContent(err);
    }
    app_.screen = Screen::Multiplayer;
    status = why;
    if (!why.empty()) app_.message(why);
  }
  leaving_ = false;
}

// ------------------------------------------------------------------ host
bool NetGame::openToFriends(std::string& err) {
  if (!game() || !game()->world) { err = "Open a world first"; return false; }
  if (role != Role::Off) return role == Role::Host;
  std::string c = newRoomCode();
  keys_ = roomKeys(c);
  code = formatRoomCode(c);
  sig_.start(keys_.key);
  sig_.listen(keys_.topic);
  natProbeStart();  // so answers can say how friends reach this device
  PortMapper::get().discover();
  role = Role::Host;
  myId_ = 0;
  t0_ = nowSeconds();
  // the mods of this game, packed once for whoever needs them
  for (auto& m : app_.mods.active())
    if (m.enabled) modZips_[m.id] = app_.mods.packMod(m);
  attachHost();
  status = "Open to friends";
  logInfo("[net] hosting, room %s", code.c_str());
  return true;
}

void NetGame::attachHost() {
  Game* g = game();
  g->shared = true;
  g->onWorldEdit = [this](ivec3 p, uint32_t s) { outEdits_.push_back({p, s, 0}); };
  auto bulk = [this](const std::vector<std::pair<ivec3, uint32_t>>& e) {
    for (auto& x : e) outEdits_.push_back({x.first, x.second, 0});
  };
  g->onSimEdits = bulk;
  g->onBulkEdits = bulk;
  g->onClockChanged = [this]() { lastTime_ = 0; };  // (sent to everyone with the next update)
  // the names of the commands this world was taught (define, alias): everyone colours and suggests them
  g->onDefsChanged = [this]() { broadcast(defsMsg()); };
  g->onBlastFx = [this](const BlastFx& fx) {
    // (ahead of its edits, which follow over the next frames)
    ByteWriter w;
    w.u8(H_FX);
    w.u8(fx.kind);
    w.u8(fx.nuclear ? 1 : 0);
    putVec(w, fx.pos);
    w.f32(fx.reach);
    w.f32(fx.energy);
    w.f32(fx.fuse);
    w.u32(fx.seed);
    putVec(w, fx.dust);
    broadcast(w.buf);
  };
  g->onChatSend = [this](const std::string& msg) {
    ByteWriter w;
    w.u8(H_CHAT);
    w.str("<" + g_settings.playerName + "> " + msg);
    w.u32(0);  // who said it (the host)
    broadcast(w.buf);
  };
  g->onRemoteToast = [this](int holder, const std::string& s) {
    for (auto& c : clients_)
      if (c->id == holder) {
        ByteWriter w;
        w.u8(H_TOAST);
        w.str(s);
        sendTo(*c, w.buf);
      }
  };
  // commands (they run here): what they say to a visitor (-1: everyone), and what they do to one
  g->onCommandOutput = [this](int id, const std::string& text, int kind) {
    ByteWriter w;
    w.u8(H_CMDOUT);
    w.u8((uint8_t)(kind + 1));
    w.str(text);
    if (id < 0) broadcast(w.buf);
    else
      for (auto& c : clients_)
        if (c->id == id && c->st == Client::Ready) sendTo(*c, w.buf);
  };
  g->onPlayerDo = [this](int id, const Game::PlayerDo& d) {
    Game* gg = game();
    if (!gg) return;
    for (auto& c : clients_) {
      if (c->id != id || c->st != Client::Ready) continue;
      ByteWriter w;
      w.u8(H_PLAYERDO);
      w.u8(d.what);
      Remote& o = c->r;
      switch (d.what) {
        case Game::PlayerDo::TP:
          putVec(w, d.pos);
          o.eye += d.pos - o.pos;  // (until their game says where they are)
          o.pos = o.shown = d.pos;
          break;
        case Game::PlayerDo::FLY:
          w.u8(d.on ? 1 : 0);
          o.flags = (uint8_t)((o.flags & ~2) | (d.on ? 2 : 0));
          break;
        case Game::PlayerDo::LOOK:
          w.f32(d.yaw);
          w.f32(d.pitch);
          o.yaw = d.yaw;
          o.pitch = d.pitch;
          o.dir = vec3(std::cos(d.pitch) * std::sin(d.yaw), std::sin(d.pitch), -std::cos(d.pitch) * std::cos(d.yaw));
          break;
        case Game::PlayerDo::GIVE:
          w.u8((uint8_t)(d.slot + 1));
          gg->world->writeState(w, d.state);
          if (d.slot < 0) o.held = d.state;
          break;
        default: break;
      }
      sendTo(*c, w.buf);
    }
  };
  // command blocks: every change of what one holds goes to everyone (what they show in their panels)
  if (g->cmds)
    g->cmds->blocks.onChanged = [this](ivec3 p, const cmd::CmdBlock* b) {
      ByteWriter w;
      w.u8(H_CBLOCK);
      putCmdBlock(w, p, b);
      broadcast(w.buf);
    };
  g_modHooks.netSend = [this](const std::string& ch, const std::string& data) {
    ByteWriter w;
    w.u8(H_MODMSG);
    w.str(g_settings.playerName);
    w.str(ch);
    w.str(data);
    broadcast(w.buf);
  };
}

void NetGame::sendTo(Client& c, const std::vector<uint8_t>& m) {
  if (c.peer) c.peer->send(m);
}
std::vector<uint8_t> NetGame::defsMsg() {
  ByteWriter w;
  w.u8(H_DEFS);
  Game* g = game();
  size_t n = g ? std::min<size_t>(g->defNames.size(), 4096) : 0;
  w.varu(n);
  for (size_t i = 0; i < n; i++) w.str(g->defNames[i]);
  return w.buf;
}

void NetGame::broadcast(const std::vector<uint8_t>& m, int except) {
  for (auto& c : clients_)
    if (c->st == Client::Ready && c->id != except) sendTo(*c, m);
}

void NetGame::hostSignal() {
  for (auto& msg : sig_.poll()) {
    if (msg.first != keys_.topic) continue;
    ByteReader r(msg.second);
    if (r.u8() != S_OFFER) continue;
    std::string from = r.str(), sdp = r.str(), name = r.str();
    uint8_t nat = r.pos < r.n ? r.u8() : 0;
    uint16_t proto = r.pos + 2 <= r.n ? r.u16() : 0;
    if (r.err || from.size() != 16 || from.find_first_not_of("0123456789abcdef") != std::string::npos) continue;
    if (proto != TRIVOX_PROTOCOL) {  // a different version can't talk to this one: tell it (versions before 10 can't hear it)
      ByteWriter w;
      w.u8(S_OLD);
      w.u16(TRIVOX_PROTOCOL);
      sig_.send(keys_.topic + "/" + from, w.buf);
      continue;
    }
    Client* c = nullptr;
    for (auto& x : clients_)
      if (x->sigId == from) c = x.get();
    if (!c) {
      if ((int)clients_.size() + 1 >= kMaxPlayers) {
        ByteWriter w;
        w.u8(S_FULL);
        sig_.send(keys_.topic + "/" + from, w.buf);
        continue;
      }
      auto nc = std::make_unique<Client>();
      nc->id = nextId_++;
      nc->sigId = from;
      nc->created = nowSeconds();
      nc->r.name = name.substr(0, 32);
      nc->r.id = nc->id;
      nc->nat = nat;
      nc->peer = std::make_shared<Peer>();
      if (!nc->peer->start(keys_.key) || !nc->peer->setRemote(sdp)) continue;
      pump_.add(nc->peer);
      logInfo("[net] %s wants to join (network: %s)", nc->r.name.c_str(), natText(nat).c_str());
      clients_.push_back(std::move(nc));
    } else if (!c->answer.empty() && nowSeconds() - c->lastAnswer > 1.0) {
      // the answer may have been lost on the way: send it again
      ByteWriter w;
      w.u8(S_ANSWER);
      w.str(c->answer);
      w.u8(natByte());
      w.u16(TRIVOX_PROTOCOL);
      sig_.send(keys_.topic + "/" + c->sigId, w.buf);
      c->lastAnswer = nowSeconds();
    }
  }
  // answers go out once this side knows its addresses (or after a short wait for slow STUN)
  for (auto& c : clients_) {
    if (!c->answer.empty() || c->st != Client::Ice) continue;
    if (!c->peer->gathered() && nowSeconds() - c->created < 3.0) continue;
    c->answer = c->peer->localDescription();
    ByteWriter w;
    w.u8(S_ANSWER);
    w.str(c->answer);
    w.u8(natByte());
    w.u16(TRIVOX_PROTOCOL);
    sig_.send(keys_.topic + "/" + c->sigId, w.buf);
    c->lastAnswer = nowSeconds();
  }
}

std::vector<uint8_t> NetGame::welcomeFor(const Client& c) {
  Game* g = game();
  World& W = *g->world;
  ByteWriter w;
  w.u8(H_WELCOME);
  w.u16(TRIVOX_PROTOCOL);
  w.u32((uint32_t)c.id);
  w.str(g->name);
  w.str(W.gen().params().toJson().dump());
  putClock(w, W);
  putVec(w, g->player.pos);
  w.varu(W.texNameTable.size());
  for (auto& t : W.texNameTable) w.str(t);
  w.varu(W.modelNameTable.size());
  for (auto& m : W.modelNameTable) w.str(m);
  std::vector<const ModInfo*> list;
  for (auto& m : app_.mods.active())
    if (m.enabled) list.push_back(&m);
  w.varu(list.size());
  for (auto* m : list) {
    w.str(m->id);
    w.str(m->name);
    w.str(m->version);
    w.str(m->hash);
    auto it = modZips_.find(m->id);
    w.u32(it == modZips_.end() ? 0u : (uint32_t)it->second.size());
  }
  return w.buf;
}

std::vector<uint8_t> NetGame::startFor(const Client& c) {
  Game* g = game();
  ByteWriter w;
  w.u8(H_START);
  // every chunk the host has changed (the client fetches them as it comes near)
  ByteWriter mods;
  auto list = g->world->modifiedList();
  mods.varu(list.size());
  for (ivec3 m : list) putIvec(mods, m);
  w.blob(compressBytes(mods.buf.data(), mods.buf.size(), 6));
  // the loose bodies as they are now
  auto& bl = g->bodies.list();
  w.varu(bl.size());
  for (auto& b : bl) {
    w.u32(b->id);
    g->bodies.writeBody(w, *b);
  }
  // who is here
  std::vector<const Client*> here;
  for (auto& o : clients_)
    if (o->st == Client::Ready && o->id != c.id) here.push_back(o.get());
  w.varu(here.size() + 1);
  w.u32(0);
  w.str(g_settings.playerName);
  w.u32(colorFor(g_settings.playerName));
  for (auto* o : here) {
    w.u32((uint32_t)o->id);
    w.str(o->r.name);
    w.u32(o->r.color);
  }
  return w.buf;
}

// my ghost for the others, when it changed (10 times a second at most)
bool NetGame::ghostMessage(uint8_t type, std::vector<uint8_t>& out) {
  Game* g = game();
  double now = nowSeconds();
  if (!g || !g->world || now - ghostAt_ < 0.1) return false;
  ByteWriter body;
  putGhost(body, *g->world, g->hasMyGhost ? &g->myGhost : nullptr);
  if (body.buf == ghostSent_) return false;
  ghostSent_ = body.buf;
  ghostAt_ = now;
  ByteWriter w;
  w.u8(type);
  if (type == H_GHOST) w.u32(0);  // (the host's own: player 0)
  w.bytes(body.buf.data(), body.buf.size());
  out = std::move(w.buf);
  return true;
}

void NetGame::hostDropClient(size_t i, const std::string& why) {
  Client& c = *clients_[i];
  logInfo("[net] %s left (%s)", c.r.name.c_str(), why.c_str());
  if (c.st == Client::Ready) {
    if (game()) {
      game()->bodies.dropHolder(c.id);
      game()->othersGhosts.erase(c.id);
      game()->addChat(c.r.name + " left");
      if (game()->cmds) game()->cmds->event("quit", c.id, ivec3(0, 0, 0), 0, "");
    }
    ByteWriter w;
    w.u8(H_LEAVE);
    w.u32((uint32_t)c.id);
    broadcast(w.buf, c.id);
  }
  pump_.remove(c.peer);
  clients_.erase(clients_.begin() + (long)i);
}

void NetGame::hostMessage(Client& c, const std::vector<uint8_t>& m) {
  Game* g = game();
  if (m.empty() || !g || c.dropAt > 0) return;  // (removed: nothing more is taken from them)
  ByteReader r(m);
  uint8_t type = r.u8();
  switch (type) {
    case C_HELLO: {
      uint32_t magic = r.u32();
      uint16_t proto = r.u16();
      std::string name = r.str(), platform = r.str(), version = r.str();
      if (magic != kMagic || proto != TRIVOX_PROTOCOL) {
        ByteWriter w;
        w.u8(H_REJECT);
        w.str(strFormat("The game versions differ (yours %s, the host's %s). Both players need the latest build.", version.c_str(), TRIVOX_VERSION));
        sendTo(c, w.buf);
        return;
      }
      c.r.name = name.empty() ? "Player" : name.substr(0, 32);
      if (g_settings.isBlocked(c.r.name)) {
        refuse(c, "The host of this game isn't letting you in.", "blocked");
        return;
      }
      c.r.color = colorFor(c.r.name);
      c.st = Client::Hello;
      logInfo("[net] %s (%s, %s) connected via %s", c.r.name.c_str(), platform.c_str(), version.c_str(), c.peer->route().c_str());
      sendTo(c, welcomeFor(c));
      break;
    }
    case C_MODREQ: {
      std::string id = r.str();
      auto it = modZips_.find(id);
      if (it == modZips_.end()) return;
      c.modSends.push_back({it->second, id, 0});
      break;
    }
    case C_READY: {
      hostFlushBodies(true);
      c.st = Client::Ready;
      sendTo(c, startFor(c));
      if (g->cmds) {  // the command blocks: what they hold (their panels show it); the commands the world was taught
        for (auto& e : g->cmds->blocks.all()) {
          ByteWriter w;
          w.u8(H_CBLOCK);
          putCmdBlock(w, e.first, &e.second);
          sendTo(c, w.buf);
        }
        if (!g->defNames.empty()) sendTo(c, defsMsg());
      }
      for (auto& e : g->othersGhosts) {  // what the others are about to build (mine goes again on the next tick)
        if (e.first == c.id) continue;
        ByteWriter gw;
        gw.u8(H_GHOST);
        gw.u32((uint32_t)e.first);
        putGhost(gw, *g->world, &e.second);
        sendTo(c, gw.buf);
      }
      ghostSent_.clear();
      ByteWriter w;
      w.u8(H_JOIN);
      w.u32((uint32_t)c.id);
      w.str(c.r.name);
      w.u32(c.r.color);
      broadcast(w.buf, c.id);
      g->addChat(c.r.name + " joined");
      if (g->cmds) g->cmds->event("join", c.id, ivec3(0, 0, 0), 0, "");
      break;
    }
    case C_CHUNKREQ: {
      size_t n = (size_t)r.varu();
      for (size_t i = 0; i < n && i < 256 && !r.err; i++) c.chunkReqs.push_back(getIvec(r));
      break;
    }
    case C_SETS: {
      auto edits = readEdits(r);
      // survival building: one frame of a visitor's changes is checked here, leniently (their game checks each action
      // exactly; this is the backstop): what they did is within reach of where they were a moment ago, and with what
      // builds itself after it (arches, columns) no more than twice the limits. Past them none of it is taken, and
      // their game gets the cells back.
      if (g->buildSurvival && c.r.hasState && !edits.empty()) {
        const vec3 eye = c.r.pos + vec3(0, Player::STAND_EYE, 0);
        build::ActionSize a = build::measure(edits, eye, 1);
        a.farthest = 1e30;
        for (auto& e : edits) a.farthest = std::min(a.farthest, build::cellReach(eye, e.first));
        build::Limits L = g->limits();
        L.reach += 6;
        L.maxSide *= 2;
        L.maxCells *= 2;
        const std::string why = build::check(L, a);
        if (!why.empty()) {
          std::vector<std::pair<ivec3, uint32_t>> back;
          for (auto& e : edits)
            if (g->world->chunkStage(chunkOf(e.first)) == ChunkStage::Ready) back.push_back({e.first, g->world->get(e.first)});
          if (!back.empty()) {
            ByteWriter w;
            w.u8(H_SETS);
            writeEdits(w, back);
            sendTo(c, w.buf);
          }
          ByteWriter t;
          t.u8(H_TOAST);
          t.str("Survival: " + why);
          sendTo(c, t.buf);
          logInfo("[net] survival: %d cells from player %d refused (%s; seen at %.1f %.1f %.1f, nearest %.1f away)", (int)edits.size(),
                  c.id, why.c_str(), c.r.pos.x, c.r.pos.y, c.r.pos.z, a.farthest);
          break;
        }
      }
      int told = 0;
      // what one message of a visitor's changes is one step of their undo (a visitor sends a frame's edits at once:
      // one tap, or one build action)
      std::vector<ivec3> cells;
      std::vector<uint32_t> wasS, nowS;
      for (auto& e : edits) {
        ivec3 ch = chunkOf(e.first);
        if (g->world->chunkStage(ch) == ChunkStage::Ready) {
          uint32_t was = g->world->get(e.first);
          g->world->set(e.first, e.second, World::SET_NOTIFY | World::SET_FROM_NET);
          if (g->cmds && was != e.second && told++ < 4)  // (behaviours, the game log: what they placed or broke)
            g->cmds->event(e.second ? "place" : "break", c.id, e.first, e.second ? e.second : was, "");
          outEdits_.push_back({e.first, e.second, c.id});
          cells.push_back(e.first);
          wasS.push_back(was);
          nowS.push_back(e.second);
        } else {
          pending_.push_back({e.first, e.second, c.id, nowSeconds() + 30});
        }
      }
      g->keepHand(c.id, cells, wasS, nowS);
      break;
    }
    case C_TIME: {
      // a visitor set the world's time (the pause menu's World tab): it is everyone's
      double t;
      int64_t d;
      bool cyc;
      if (!getClock(r, t, d, cyc)) return;
      g->world->time = t;
      g->world->day = d;
      g->world->timeCycle = cyc;
      lastTime_ = 0;  // (sent to everyone with the next update)
      break;
    }
    case C_CHAT: {
      std::string msg = r.str().substr(0, 400);
      if (msg.empty()) return;
      if (g_mods && !g_mods->lua.chat(c.r.name, msg)) return;
      if (g->cmds) g->cmds->event("chat", c.id, ivec3(0, 0, 0), 0, msg);
      std::string line = "<" + c.r.name + "> " + msg;
      heard(c.id, line);
      if (!muted(c.id)) g->addChat(line);
      ByteWriter w;
      w.u8(H_CHAT);
      w.str(line);
      w.u32((uint32_t)c.id);  // (each player hides those they muted)
      broadcast(w.buf, c.id);
      break;
    }
    case C_CBLOCK: {
      // a visitor changed a command block in its panel (the host keeps it and tells everyone)
      ivec3 p;
      bool has = false;
      cmd::CmdBlock b;
      if (!getCmdBlock(r, p, has, b) || !g->cmds) return;
      if (!g_settings.visitorCommands) {
        ByteWriter w;
        w.u8(H_CMDOUT);
        w.u8(2 + 1);
        w.str("The host has turned commands off for visitors: command blocks stay as they are");
        sendTo(c, w.buf);
        // (what they show goes back to what it is)
        ByteWriter w2;
        w2.u8(H_CBLOCK);
        putCmdBlock(w2, p, g->cmds->blocks.get(p));
        sendTo(c, w2.buf);
        return;
      }
      if (!g->cmds->blocks.isBlock(g->world->get(p))) return;
      if (has) g->cmds->blocks.set(p, b);
      else g->cmds->blocks.erase(p);
      break;
    }
    case C_CMD: {
      // a visitor's command: where they are and what they hold come with it (it runs here, as them)
      std::string line = r.str();
      vec3 p = getVec(r);
      float yaw = r.f32(), pitch = r.f32();
      uint8_t flags = r.u8();
      vec3 eye = getVec(r), dir = getVec(r);
      uint32_t held = g->world->readState(r);
      bool hasMark = r.u8() != 0;
      ivec3 mark = getIvec(r);
      if (r.err || line.empty() || line.size() > cmd::CMD_TEXT_MAX || !finite3(p) || !finite3(eye) || !finite3(dir) || !std::isfinite(yaw) ||
          !std::isfinite(pitch))
        return;
      if (!g_settings.visitorCommands) {
        ByteWriter w;
        w.u8(H_CMDOUT);
        w.u8(2 + 1);
        w.str("The host has turned commands off for visitors");
        sendTo(c, w.buf);
        return;
      }
      if (g_mods && !g_mods->lua.chat(c.r.name, line)) return;
      c.r.pos = p;
      if (!c.r.hasState) c.r.shown = p;
      c.r.hasState = true;
      c.r.yaw = yaw;
      c.r.pitch = pitch;
      c.r.flags = flags;
      c.r.eye = eye;
      c.r.dir = dir;
      c.r.held = held;
      c.r.hasMark = hasMark;
      c.r.mark = mark;
      setAvatars(0);
      g->runVisitorCommand(c.id, line);
      break;
    }
    case C_BODYREQ: {
      Bodies::NetRequest q;
      q.kind = r.u8();
      q.body = r.u32();
      q.cell = getIvec(r);
      q.face = r.u8();
      q.layer = r.u8();
      q.state = g->world->readState(r);
      q.dist = r.f32();
      q.box.mn = getVec(r);
      q.box.mx = getVec(r);
      q.move = getVec(r);
      q.q.x = r.f32(); q.q.y = r.f32(); q.q.z = r.f32(); q.q.w = r.f32();
      if (r.err || q.kind >= Bodies::NetRequest::KindCount || !std::isfinite(q.dist) || !finite3(q.box.mn) || !finite3(q.box.mx) || !finite3(q.move) ||
          !std::isfinite(q.q.x) || !std::isfinite(q.q.y) || !std::isfinite(q.q.z) || !std::isfinite(q.q.w))
        return;
      q.dist = std::clamp(q.dist, 2.0f, 200.0f);
      g->bodies.execute(q, c.id);
      break;
    }
    case C_MODMSG: {
      std::string ch = r.str(), data = r.str();
      if (g_mods) g_mods->lua.netMessage(c.r.name, ch, data);
      ByteWriter w;
      w.u8(H_MODMSG);
      w.str(c.r.name);
      w.str(ch);
      w.str(data);
      broadcast(w.buf, c.id);
      break;
    }
    case C_BYE: c.bye = true; break;  // dropped below
    case C_GHOST: {  // what they are about to build: shown here, and passed on to the others
      Game::BuildGhost gh;
      bool has = false;
      if (!getGhost(r, *g->world, gh, has)) return;
      ByteWriter w;
      w.u8(H_GHOST);
      w.u32((uint32_t)c.id);
      putGhost(w, *g->world, has ? &gh : nullptr);
      broadcast(w.buf, c.id);
      // their Select tool's selection is theirs for commands too (when it changed: a command may have set another)
      const bool sel = has && gh.hasSel;
      if (g->cmds && sel && (!c.selSeen || gh.selLo != c.selLo || gh.selHi != c.selHi)) {
        cmd::Session& s = g->cmds->session(c.id);
        s.a = gh.selLo;
        s.b = gh.selHi;
        s.hasA = s.hasB = true;
      }
      c.selSeen = sel;
      if (sel) {
        c.selLo = gh.selLo;
        c.selHi = gh.selHi;
      }
      if (has) g->othersGhosts[c.id] = std::move(gh);
      else g->othersGhosts.erase(c.id);
      break;
    }
    default: break;
  }
}

void NetGame::hostDatagram(Client& c, const std::vector<uint8_t>& m) {
  ByteReader r(m);
  if (r.u8() != U_PLAYER) return;
  vec3 p = getVec(r);
  float yaw = r.f32(), pitch = r.f32();
  uint8_t flags = r.u8();
  vec3 eye = getVec(r), dir = getVec(r);
  if (r.err || !finite3(p) || !finite3(eye) || !finite3(dir) || !std::isfinite(yaw) || !std::isfinite(pitch)) return;
  c.r.pos = p;
  if (!c.r.hasState) c.r.shown = p;
  c.r.hasState = true;
  c.r.yaw = yaw;
  c.r.pitch = pitch;
  c.r.flags = flags;
  c.r.eye = eye;
  c.r.dir = dir;
  c.r.lastState = nowSeconds();
  if (game()) game()->bodies.setHoldTarget(eye, normalize(dir), c.id);
}

void NetGame::hostFlushBodies(bool force) {
  Game* g = game();
  if (!g) return;
  double now = nowSeconds();
  if (!force && now - lastBodies_ < 0.05) return;
  lastBodies_ = now;
  bool anyone = readyClients() > 0;
  std::vector<uint8_t> msgs;
  ByteWriter pos;
  pos.u8(H_BODYPOS);
  ByteWriter posBody;
  size_t moved = 0;
  std::unordered_set<uint32_t> alive;
  for (auto& bp : g->bodies.list()) {
    Body& b = *bp;
    alive.insert(b.id);
    auto it = bodiesSent_.find(b.id);
    if (it == bodiesSent_.end() || it->second.mesh != b.meshVersion) {
      if (anyone) {
        ByteWriter w;
        w.u8(H_BODY);
        w.u32(b.id);
        g->bodies.writeBody(w, b);
        broadcast(w.buf);
      }
      bodiesSent_[b.id] = {b.meshVersion, b.pos, b.state, b.q, b.turned};
    } else if (length(it->second.pos - b.pos) > 1e-4f || it->second.state != b.state || it->second.turned != b.turned ||
               (b.turned && std::fabs(it->second.q.x - b.q.x) + std::fabs(it->second.q.y - b.q.y) + std::fabs(it->second.q.z - b.q.z) +
                                std::fabs(it->second.q.w - b.q.w) > 1e-6f)) {
      posBody.u32(b.id);
      putVec(posBody, b.pos);
      posBody.u8(b.state);
      // its turn, and the turn's centre (a turned body's cells are where they are about it)
      posBody.u8(b.turned ? 1 : 0);
      if (b.turned) {
        posBody.f32(b.q.x); posBody.f32(b.q.y); posBody.f32(b.q.z); posBody.f32(b.q.w);
        putVec(posBody, b.pivot());
      }
      moved++;
      it->second.pos = b.pos;
      it->second.state = b.state;
      it->second.q = b.q;
      it->second.turned = b.turned;
    }
  }
  if (moved && anyone) {
    pos.varu(moved);
    pos.bytes(posBody.buf.data(), posBody.buf.size());
    broadcast(pos.buf);
  }
  std::vector<uint32_t> gone;
  for (auto& kv : bodiesSent_)
    if (!alive.count(kv.first)) gone.push_back(kv.first);
  if (!gone.empty()) {
    for (uint32_t id : gone) bodiesSent_.erase(id);
    if (anyone) {
      ByteWriter w;
      w.u8(H_BODYDEL);
      w.varu(gone.size());
      for (uint32_t id : gone) w.u32(id);
      broadcast(w.buf);
    }
  }
}

void NetGame::hostUpdate(float dt) {
  Game* g = game();
  if (!g) { leave(""); return; }
  hostSignal();
  double now = nowSeconds();
  // connections: messages, timeouts
  for (size_t i = 0; i < clients_.size();) {
    Client& c = *clients_[i];
    std::vector<uint8_t> m;
    while (c.peer->takeMessage(m)) hostMessage(c, m);
    while (c.peer->takeDatagram(m)) hostDatagram(c, m);
    bool dead = c.bye || c.peer->failed() || (c.st == Client::Ice && now - c.created > 45) ||
                (c.st != Client::Ice && now - c.peer->lastHeard() > 20) || (c.dropAt > 0 && now >= c.dropAt);
    if (dead) {
      hostDropClient(i, c.dropAt > 0 ? c.dropWhy : c.bye ? "left the game" : c.peer->failed() ? "connection failed" : "no answer");
      continue;
    }
    if (c.st == Client::Ice && c.peer->connected() && c.answer.size()) {
      // (waits for HELLO)
    }
    // mods on their way, a part at a time while the line is free
    while (!c.modSends.empty() && c.peer->backlog() < 256 * 1024) {
      auto& ms = c.modSends.front();
      size_t k = std::min(kModPart, ms.zip.size() - ms.off);
      ByteWriter w;
      w.u8(H_MODDATA);
      w.str(ms.id);
      w.u32((uint32_t)ms.zip.size());
      w.u32((uint32_t)ms.off);
      w.blob(std::vector<uint8_t>(ms.zip.begin() + (long)ms.off, ms.zip.begin() + (long)(ms.off + k)));
      sendTo(c, w.buf);
      ms.off += k;
      if (ms.off >= ms.zip.size()) c.modSends.pop_front();
    }
    i++;
  }
  // edits that waited for their chunk to load
  for (size_t i = 0; i < pending_.size();) {
    auto& p = pending_[i];
    if (g->world->chunkStage(chunkOf(p.p)) == ChunkStage::Ready) {
      g->world->set(p.p, p.s, World::SET_NOTIFY | World::SET_FROM_NET);
      outEdits_.push_back({p.p, p.s, p.from});
    } else if (now < p.until) {
      i++;
      continue;
    }
    pending_[i] = pending_.back();
    pending_.pop_back();
  }
  // chunks the clients asked for (a few a frame, while their line is free)
  int budget = 24;
  for (auto& c : clients_) {
    while (budget > 0 && !c->chunkReqs.empty() && c->peer->backlog() < 384 * 1024) {
      ivec3 ch = c->chunkReqs.front();
      c->chunkReqs.pop_front();
      std::vector<uint8_t> blob;
      g->world->chunkBlob(ch, blob);  // (empty: never changed)
      ByteWriter w;
      w.u8(H_CHUNK);
      putIvec(w, ch);
      w.blob(blob);
      sendTo(*c, w.buf);
      budget--;
    }
  }
  // edits made here or by anyone, to everyone else
  if (!outEdits_.empty()) {
    for (auto& c : clients_) {
      if (c->st != Client::Ready) continue;
      std::vector<std::pair<ivec3, uint32_t>> e;
      for (auto& o : outEdits_)
        if (o.from != c->id) e.push_back({o.p, o.s});
      if (e.empty()) continue;
      ByteWriter w;
      w.u8(H_SETS);
      writeEdits(w, e);
      sendTo(*c, w.buf);
    }
    outEdits_.clear();
  }
  hostFlushBodies(false);
  // what I am about to build, to everyone
  {
    std::vector<uint8_t> gm;
    if (ghostMessage(H_GHOST, gm))
      for (auto& c : clients_)
        if (c->st == Client::Ready) sendTo(*c, gm);
  }
  // what each player carries
  for (auto& c : clients_) {
    if (c->st != Client::Ready) continue;
    uint32_t h = g->bodies.heldId(c->id);
    if (h != c->heldSent) {
      c->heldSent = h;
      ByteWriter w;
      w.u8(H_HELD);
      w.u32(h);
      sendTo(*c, w.buf);
    }
  }
  // where everyone is, 20 times a second
  if (now - lastPlayers_ > 0.05) {
    lastPlayers_ = now;
    for (auto& c : clients_) {
      if (c->st != Client::Ready) continue;
      ByteWriter w;
      w.u8(U_PLAYERS);
      std::vector<const Remote*> list;
      for (auto& o : clients_)
        if (o->st == Client::Ready && o->id != c->id && o->r.hasState) list.push_back(&o->r);
      w.u8((uint8_t)(list.size() + 1));
      w.u16(0);
      putVec(w, g->player.pos);
      w.f32(g->player.yaw);
      w.f32(g->player.pitch);
      w.u8((uint8_t)((g->player.crouching ? 1 : 0) | (g->player.flying ? 2 : 0)));
      for (auto* o : list) {
        w.u16((uint16_t)o->id);
        putVec(w, o->pos);
        w.f32(o->yaw);
        w.f32(o->pitch);
        w.u8(o->flags);
      }
      c->peer->sendDatagram(w.buf);
    }
  }
  if (now - lastTime_ > 5) {
    lastTime_ = now;
    ByteWriter w;
    w.u8(H_TIME);
    putClock(w, *g->world);
    w.u8(g->buildSurvival ? 1 : 0);  // (and the world's building: survival or creative)
    broadcast(w.buf);
  }
  // keep the chunks around every player loaded here (their edits, sand and bodies happen on this device)
  g->extraCenters.clear();
  for (auto& c : clients_)
    if (c->st == Client::Ready && c->r.hasState) g->extraCenters.push_back(c->r.pos);
  setAvatars(dt);
}

void NetGame::setAvatars(float dt) {
  Game* g = game();
  if (!g) return;
  g->avatars.clear();
  auto add = [&](Remote& o) {
    if (!o.hasState) return;
    vec3 d = o.pos - o.shown;
    if (length(d) > 30) o.shown = o.pos;
    else o.shown += d * (1.0f - std::exp(-dt * 14.0f));
    Game::Avatar a;
    a.id = o.id;
    a.pos = o.shown;
    a.yaw = o.yaw;
    a.pitch = o.pitch;
    a.crouching = o.flags & 1;
    a.flying = (o.flags & 2) != 0;
    a.name = o.name;
    a.color = toColor(o.color);
    a.feet = o.pos;
    a.eye = role == Role::Host ? o.eye : o.pos + vec3(0, a.crouching ? 2.5f : 5.4f, 0);
    a.look = o.dir;
    a.held = o.held;
    a.hasMark = o.hasMark;
    a.mark = o.mark;
    g->avatars.push_back(a);
  };
  if (role == Role::Host)
    for (auto& c : clients_)
      if (c->st == Client::Ready) add(c->r);
  if (role == Role::Client)
    for (auto& o : others_) add(o);
}

// ------------------------------------------------------------------ client
void NetGame::join(const std::string& typed) {
  std::string c = normalizeRoomCode(typed);
  if (c.empty()) { status = "That is not a room code (8 letters and digits, like ABCD-2345)"; return; }
  if (role != Role::Off) leave("");
  reset();
  keys_ = roomKeys(c);
  code = formatRoomCode(c);
  role = Role::Client;
  step = Step::Finding;
  stepT0_ = t0_ = nowSeconds();
  mySig_ = randomHex(8);
  myNat_ = hostNat_ = 0;
  natProbeStart();  // (it ends within the first offer's wait; offers sent later carry the result)
  PortMapper::get().discover();
  sig_.start(keys_.key);
  sig_.listen(keys_.topic + "/" + mySig_);
  host_ = std::make_shared<Peer>();
  if (!host_->start(keys_.key)) { fail("Could not start networking on this device"); return; }
  pump_.add(host_);
  status = "Looking for the game " + code + "...";
  logInfo("[net] joining %s", code.c_str());
}

void NetGame::sendHost(const std::vector<uint8_t>& m) {
  if (host_) host_->send(m);
}

void NetGame::acceptMods(bool yes) {
  if (step != Step::ConfirmMods) return;
  if (!yes) { leave(""); return; }
  step = Step::Downloading;
  stepT0_ = nowSeconds();
  dlDone = 0;
  dlTotal = 0;
  for (auto& m : mods)
    if (!m.have) {
      dlTotal += m.size;
      ByteWriter w;
      w.u8(C_MODREQ);
      w.str(m.id);
      sendHost(w.buf);
    }
  status = "Downloading mods...";
}

void NetGame::startLoading() {
  step = Step::Loading;
  status = "Loading the world...";
  auto& M = app_.mods;
  // leave the player's own world (it is saved)
  if (app_.game) app_.leaveWorld();
  // the game's mods, in its order: the player's own copy where it is the same, else the download
  std::vector<ModInfo> list;
  for (auto& need : mods) {
    ModInfo mi;
    bool found = false;
    if (need.have)
      for (auto& own : M.mods)
        if (own.id == need.id && own.hash == need.hash) { mi = own; found = true; }
    if (!found) {
      mi = M.modFromDir(need.id, pathJoin(pathJoin(sessionDir(), "mods"), need.id));
      if (mi.hash != need.hash) { fail("A downloaded mod did not arrive intact. Try joining again."); return; }
    }
    mi.enabled = true;
    list.push_back(mi);
  }
  M.session = list;
  M.sessionActive = true;
  std::string err;
  app_.reloadContent(err);
  if (!err.empty()) logInfo("[net] mod errors: %s", err.c_str());
  // a copy of the world for this visit: the host's ids for blocks, nothing saved back
  std::string wdir = pathJoin(sessionDir(), "world");
  removeTree(wdir);
  makeDirs(wdir);
  Json j = Json::object();
  j["name"] = worldName_;
  j["params"] = Json::parse(paramsJson_);
  j["time"] = hostTime_;
  j["day"] = (double)hostDay_;
  j["cycle"] = hostCycle_;
  Json tex = Json::array(), mdl = Json::array();
  for (auto& t : texNames_) tex.push(t);
  for (auto& m : modelNames_) mdl.push(m);
  j["textures"] = tex;
  j["models"] = mdl;
  writeTextFile(pathJoin(wdir, "world.json"), j.dump());
  GenParams gp;
  gp.fromJson(Json::parse(paramsJson_));
  if (!app_.startWorld(wdir, worldName_, gp, false)) { fail("Could not open the game's world"); return; }
  Game* g = game();
  g->simulate = false;
  g->bodies.remote = true;
  g->player.pos = spawn_;
  besideHost_ = true;
  g->player.vel = vec3(0, 0, 0);
  g->ready = false;
  attachClient();
  ByteWriter w;
  w.u8(C_READY);
  sendHost(w.buf);
  step = Step::Playing;
  status = "Playing in " + worldName_;
  if (!pendingStart_.empty()) {
    auto ps = std::move(pendingStart_);
    pendingStart_.clear();
    clientMessage(ps);
  }
}

void NetGame::attachClient() {
  Game* g = game();
  g->shared = true;
  g->onWorldEdit = [this](ivec3 p, uint32_t s) { myEdits_.push_back({p, s}); };
  g->onChatSend = [this](const std::string& msg) {
    ByteWriter w;
    w.u8(C_CHAT);
    w.str(msg);
    sendHost(w.buf);
  };
  g->onClockChanged = [this]() {
    Game* gg = game();
    if (!gg) return;
    ByteWriter w;
    w.u8(C_TIME);
    putClock(w, *gg->world);
    sendHost(w.buf);
  };
  g->onCommandSend = [this](const std::string& line) {
    Game* gg = game();
    if (!gg) return;
    const Player& pl = gg->player;
    ByteWriter w;
    w.u8(C_CMD);
    w.str(line);
    putVec(w, pl.pos);
    w.f32(pl.yaw);
    w.f32(pl.pitch);
    w.u8((uint8_t)((pl.crouching ? 1 : 0) | (pl.flying ? 2 : 0)));
    putVec(w, pl.eye());
    putVec(w, pl.forward());
    gg->world->writeState(w, gg->hotbar[gg->selected]);
    w.u8(gg->tweakThere && !gg->pcControls ? 1 : 0);  // (a phone's `there`: the block tapped last in Tweak mode)
    putIvec(w, gg->tweakCell);
    sendHost(w.buf);
  };
  g->onCmdBlockSend = [this](ivec3 p, const cmd::CmdBlock& b) {
    ByteWriter w;
    w.u8(C_CBLOCK);
    putCmdBlock(w, p, &b);
    sendHost(w.buf);
  };
  g->bodies.onNetRequest = [this](const Bodies::NetRequest& q) {
    Game* gg = game();
    if (!gg) return;
    ByteWriter w;
    w.u8(C_BODYREQ);
    w.u8(q.kind);
    w.u32(q.body);
    putIvec(w, q.cell);
    w.u8(q.face);
    w.u8(q.layer);
    gg->world->writeState(w, q.state);
    w.f32(q.dist);
    putVec(w, q.box.mn);
    putVec(w, q.box.mx);
    putVec(w, q.move);
    w.f32(q.q.x); w.f32(q.q.y); w.f32(q.q.z); w.f32(q.q.w);
    sendHost(w.buf);
  };
  g_modHooks.netSend = [this](const std::string& ch, const std::string& data) {
    ByteWriter w;
    w.u8(C_MODMSG);
    w.str(ch);
    w.str(data);
    sendHost(w.buf);
  };
  // chunks the host changed come from the host, even when they arrive while the chunk is being made here
  g->world->chunkOverride = [this](ivec3 c, std::vector<uint8_t>& out) {
    std::lock_guard<std::mutex> l(arrivedMu_);
    auto it = arrived_.find(c);
    if (it == arrived_.end()) return false;
    out = std::move(it->second);
    arrived_.erase(it);
    return true;
  };
}

void NetGame::clientMessage(const std::vector<uint8_t>& m) {
  if (m.empty()) return;
  ByteReader r(m);
  uint8_t type = r.u8();
  Game* g = game();
  switch (type) {
    case H_REJECT: fail(r.str()); return;
    case H_BYE: fail("The host closed the game"); return;
    case H_WELCOME: {
      if (step != Step::Welcome) return;
      uint16_t proto = r.u16();
      if (proto != TRIVOX_PROTOCOL) { fail("The game versions differ: update Trivox"); return; }
      myId_ = (int)r.u32();
      worldName_ = r.str();
      paramsJson_ = r.str();
      if (!getClock(r, hostTime_, hostDay_, hostCycle_)) hostTime_ = 0.3, hostDay_ = 0, hostCycle_ = true;
      spawn_ = getVec(r);
      texNames_.clear();
      modelNames_.clear();
      size_t nt = (size_t)r.varu();
      for (size_t i = 0; i < nt && i < 65536 && !r.err; i++) texNames_.push_back(r.str());
      size_t nm = (size_t)r.varu();
      for (size_t i = 0; i < nm && i < 65536 && !r.err; i++) modelNames_.push_back(r.str());
      size_t nmods = (size_t)r.varu();
      mods.clear();
      for (size_t i = 0; i < nmods && i < 512 && !r.err; i++) {
        ModNeed n;
        n.id = r.str();
        n.name = r.str();
        n.version = r.str();
        n.hash = r.str();
        n.size = r.u32();
        for (auto& own : app_.mods.mods)
          if (own.id == n.id && own.hash == n.hash) n.have = true;
        // only plain folder names
        bool okId = !n.id.empty() && n.id.size() <= 64 && n.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
        if (!okId) { fail("The game sent a mod with an invalid name"); return; }
        mods.push_back(n);
      }
      if (r.err || !finite3(spawn_)) { fail("The game sent something this version cannot read"); return; }
      bool missing = false;
      for (auto& n : mods) missing |= !n.have;
      logInfo("[net] welcome to %s (%zu mods, %s)", worldName_.c_str(), mods.size(), missing ? "some to download" : "all here");
      if (missing) {
        step = Step::ConfirmMods;
        status = "This game uses mods you don't have";
        app_.screen = Screen::Multiplayer;
      } else {
        startLoading();
      }
      return;
    }
    case H_MODDATA: {
      std::string id = r.str();
      uint32_t total = r.u32(), off = r.u32();
      auto part = r.blob();
      if (r.err || total > (256u << 20)) return;
      bool asked = false;
      for (auto& n : mods) asked |= (!n.have && n.id == id);
      if (!asked) return;
      auto& buf = dl_[id];
      if (buf.size() != total) buf.assign(total, 0);
      if ((size_t)off + part.size() > total) return;
      memcpy(buf.data() + off, part.data(), part.size());
      dlSize_[id] += (uint32_t)part.size();
      dlDone += part.size();
      // all there?
      bool all = true;
      for (auto& n : mods)
        if (!n.have && (!dlSize_.count(n.id) || dlSize_[n.id] < dl_[n.id].size() || dl_[n.id].empty())) all = false;
      if (all) {
        for (auto& n : mods) {
          if (n.have) continue;
          std::string dir = pathJoin(pathJoin(sessionDir(), "mods"), n.id);
          removeTree(dir);
          if (!ModManager::unpackZip(dl_[n.id], dir)) { fail("A downloaded mod could not be unpacked"); return; }
        }
        dl_.clear();
        startLoading();
      }
      return;
    }
    default: break;
  }
  if (!g || step != Step::Playing) {
    if (type == H_START) pendingStart_ = m;  // (arrives before the world is up only if loading was quick)
    return;
  }
  switch (type) {
    case H_START: {
      auto blob = r.blob();
      std::vector<uint8_t> raw;
      if (decompressBytes(blob.data(), blob.size(), raw)) {
        ByteReader mr(raw);
        size_t n = (size_t)mr.varu();
        for (size_t i = 0; i < n && !mr.err; i++) need_.insert(getIvec(mr));
      }
      size_t nb = (size_t)r.varu();
      for (size_t i = 0; i < nb && !r.err; i++) {
        uint32_t id = r.u32();
        vec3 pos;
        float vy;
        uint8_t st;
        ivec3 texel;
        Bodies::Turn turn;
        auto sh = g->bodies.readBody(r, pos, vy, st, texel, turn);
        if (!sh) break;
        g->bodies.netUpsert(id, sh, pos, texel, st, turn);
      }
      size_t np = (size_t)r.varu();
      others_.clear();
      for (size_t i = 0; i < np && i < 64 && !r.err; i++) {
        Remote o;
        o.id = (int)r.u32();
        o.name = r.str();
        o.color = r.u32();
        others_.push_back(o);
      }
      logInfo("[net] in the game: %zu changed chunks, %zu bodies, %zu others", need_.size(), nb, others_.size());
      break;
    }
    case H_CHUNK: {
      ivec3 c = getIvec(r);
      auto blob = r.blob();
      if (r.err) return;
      requested_.erase(c);
      need_.erase(c);
      if (blob.empty()) return;
      ChunkStage st = g->world->chunkStage(c);
      if (st == ChunkStage::Ready) {
        g->world->replaceChunkData(c, blob);
        vec3 mn = (c * CS).f();
        g->lighting.onRegionChanged(mn, mn + vec3((float)CS, (float)CS, (float)CS));
      } else if (st == ChunkStage::Generating) {
        std::lock_guard<std::mutex> l(arrivedMu_);
        arrived_[c] = std::move(blob);
      } else {
        g->world->storeChunk(c, std::move(blob));
      }
      break;
    }
    case H_SETS: {
      auto edits = readEdits(r);
      std::vector<ivec3> notReady;
      g->applyRemoteEdits(edits, &notReady);
      for (ivec3 p : notReady) need_.insert(chunkOf(p));  // fetched fresh when it is here
      break;
    }
    case H_CHAT: {
      std::string line = r.str();
      int from = (int)r.u32();
      if (r.err) from = -1;
      heard(from, line);
      if (!muted(from)) g->addChat(line);
      break;
    }
    case H_JOIN: {
      Remote o;
      o.id = (int)r.u32();
      o.name = r.str();
      o.color = r.u32();
      others_.push_back(o);
      g->addChat(o.name + " joined");
      break;
    }
    case H_GHOST: {
      int id = (int)r.u32();
      Game::BuildGhost gh;
      bool has = false;
      if (!getGhost(r, *g->world, gh, has) || id == myId_) break;
      if (has) g->othersGhosts[id] = std::move(gh);
      else g->othersGhosts.erase(id);
      break;
    }
    case H_LEAVE: {
      int id = (int)r.u32();
      g->othersGhosts.erase(id);
      for (size_t i = 0; i < others_.size(); i++)
        if (others_[i].id == id) {
          g->addChat(others_[i].name + " left");
          others_.erase(others_.begin() + (long)i);
          break;
        }
      break;
    }
    case H_FX: {
      BlastFx fx;
      fx.kind = r.u8();
      fx.nuclear = r.u8() != 0;
      fx.pos = getVec(r);
      fx.reach = r.f32();
      fx.energy = r.f32();
      fx.fuse = r.f32();
      fx.seed = r.u32();
      fx.dust = getVec(r);
      if (r.err || fx.kind > BlastFx::Blast) break;
      if (fx.kind == BlastFx::Blast) logInfo("[net] blast: energy %.0f%s at %.0f %.0f %.0f", fx.energy, fx.nuclear ? " (nuclear)" : "", fx.pos.x, fx.pos.y, fx.pos.z);
      g->showBlastFx(fx);
      break;
    }
    case H_TIME: {
      double t;
      int64_t d;
      bool cyc;
      if (getClock(r, t, d, cyc)) {
        g->world->time = t;
        g->world->day = d;
        g->world->timeCycle = cyc;
        if (r.pos < r.n) {  // (survival building: the host's; it checks what visitors build)
          const bool surv = (r.u8() & 1) != 0;
          if (surv != g->buildSurvival) g->toast(surv ? "Building: survival (limited in reach)" : "Building: creative");
          g->buildSurvival = surv;
        }
      }
      break;
    }
    case H_BODY: {
      uint32_t id = r.u32();
      vec3 pos;
      float vy;
      uint8_t st;
      ivec3 texel;
      Bodies::Turn turn;
      auto sh = g->bodies.readBody(r, pos, vy, st, texel, turn);
      if (sh) g->bodies.netUpsert(id, sh, pos, texel, st, turn);
      break;
    }
    case H_BODYPOS: {
      size_t n = (size_t)r.varu();
      for (size_t i = 0; i < n && !r.err; i++) {
        uint32_t id = r.u32();
        vec3 p = getVec(r);
        uint8_t st = r.u8();
        Bodies::Turn turn;
        if (r.u8()) {
          turn.on = true;
          turn.q.x = r.f32(); turn.q.y = r.f32(); turn.q.z = r.f32(); turn.q.w = r.f32();
          turn.pivot = getVec(r);
          if (!std::isfinite(turn.q.x) || !std::isfinite(turn.q.y) || !std::isfinite(turn.q.z) || !std::isfinite(turn.q.w) || !finite3(turn.pivot)) turn = Bodies::Turn();
          else turn.q = qnorm(turn.q);
        }
        if (!r.err && finite3(p)) g->bodies.netMove(id, p, st, turn);
      }
      break;
    }
    case H_BODYDEL: {
      size_t n = (size_t)r.varu();
      for (size_t i = 0; i < n && !r.err; i++) g->bodies.netRemove(r.u32());
      break;
    }
    case H_HELD: g->bodies.netSetHeld(r.u32()); break;
    case H_TOAST: g->toast(r.str()); break;
    case H_DEFS: {
      size_t n = (size_t)r.varu();
      std::vector<std::string> names;
      for (size_t i = 0; i < n && i < 4096 && !r.err; i++) names.push_back(r.str());
      if (!r.err) g->setDefNames(std::move(names));
      break;
    }
    case H_CMDOUT: {
      int kind = (int)r.u8() - 1;
      std::string text = r.str();
      if (!r.err) g->addChat(text, std::clamp(kind, -1, 4));
      break;
    }
    case H_CBLOCK: {
      // what a command block holds (the host runs it; this game shows it in the block's panel)
      ivec3 p;
      bool has = false;
      cmd::CmdBlock b;
      if (!getCmdBlock(r, p, has, b) || !g->cmds) return;
      if (has) g->cmds->blocks.set(p, b, true);
      else g->cmds->blocks.erase(p, true);
      break;
    }
    case H_PLAYERDO: {
      // what a command on the host did to this player
      Game::PlayerDo d;
      uint8_t what = r.u8();
      bool ok = true;
      switch (what) {
        case Game::PlayerDo::TP: d.pos = getVec(r); ok = finite3(d.pos); break;
        case Game::PlayerDo::FLY: d.on = r.u8() != 0; break;
        case Game::PlayerDo::LOOK:
          d.yaw = r.f32();
          d.pitch = r.f32();
          ok = std::isfinite(d.yaw) && std::isfinite(d.pitch);
          break;
        case Game::PlayerDo::GIVE:
          d.slot = (int)r.u8() - 1;
          d.state = g->world->readState(r);
          ok = d.slot < 9;
          break;
        default: ok = false; break;
      }
      if (ok && !r.err) {
        d.what = (decltype(d.what))what;
        g->applyPlayerDo(d);
      }
      break;
    }
    case H_MODMSG: {
      std::string from = r.str(), ch = r.str(), data = r.str();
      if (g_mods) g_mods->lua.netMessage(from, ch, data);
      break;
    }
    default: break;
  }
}

void NetGame::clientDatagram(const std::vector<uint8_t>& m) {
  ByteReader r(m);
  if (r.u8() != U_PLAYERS) return;
  int n = r.u8();
  for (int i = 0; i < n && !r.err; i++) {
    int id = r.u16();
    vec3 p = getVec(r);
    float yaw = r.f32(), pitch = r.f32();
    uint8_t flags = r.u8();
    if (r.err || !finite3(p)) break;
    for (auto& o : others_)
      if (o.id == id) {
        if (!o.hasState) o.shown = p;
        o.hasState = true;
        o.pos = p;
        o.yaw = yaw;
        o.pitch = pitch;
        o.flags = flags;
        o.lastState = nowSeconds();
      }
  }
}

void NetGame::clientChunks() {
  Game* g = game();
  if (!g) return;  // (what arrived is put in place even when nothing more is needed)
  // what arrived while its chunk was still being made: in place once it is ready (or kept for later)
  {
    std::lock_guard<std::mutex> l(arrivedMu_);
    for (auto it = arrived_.begin(); it != arrived_.end();) {
      ChunkStage st = g->world->chunkStage(it->first);
      if (st == ChunkStage::Ready) {
        g->world->replaceChunkData(it->first, it->second);
        vec3 mn = (it->first * CS).f();
        g->lighting.onRegionChanged(mn, mn + vec3((float)CS, (float)CS, (float)CS));
        it = arrived_.erase(it);
      } else if (st == ChunkStage::Empty) {
        g->world->storeChunk(it->first, std::move(it->second));
        it = arrived_.erase(it);
      } else {
        ++it;
      }
    }
  }
  // ask for the nearest changed chunks (a few at a time)
  if (need_.empty() || requested_.size() >= 12) return;
  ivec3 pc(ifloor(g->player.pos.x) >> CS_BITS, ifloor(g->player.pos.y) >> CS_BITS, ifloor(g->player.pos.z) >> CS_BITS);
  int R = g_settings.renderDistance + 1;
  std::vector<std::pair<int, ivec3>> cand;
  for (ivec3 c : need_) {
    if (requested_.count(c)) continue;
    ivec3 d = c - pc;
    int d2 = d.x * d.x + d.z * d.z;
    if (d2 > R * R || std::abs(d.y) > 12) continue;
    cand.push_back({d2 + d.y * d.y, c});
  }
  if (cand.empty()) return;
  size_t take = std::min<size_t>(cand.size(), 12 - requested_.size());
  std::partial_sort(cand.begin(), cand.begin() + (long)take, cand.end(), [](auto& a, auto& b) { return a.first < b.first; });
  ByteWriter w;
  w.u8(C_CHUNKREQ);
  w.varu(take);
  for (size_t i = 0; i < take; i++) {
    putIvec(w, cand[i].second);
    requested_.insert(cand[i].second);
  }
  sendHost(w.buf);
}

void NetGame::clientUpdate(float dt) {
  double now = nowSeconds();
  // signalling: offer until the host answers
  if (step == Step::Finding) {
    for (auto& msg : sig_.poll()) {
      ByteReader r(msg.second);
      uint8_t t = r.u8();
      if (t == S_FULL) { fail("That game is full"); return; }
      if (t == S_OLD) {
        uint16_t theirs = r.u16();
        if (r.err) continue;
        fail(theirs > TRIVOX_PROTOCOL ? "The host has a newer Trivox: update Trivox to join" : "The host has an older Trivox: they need to update it");
        return;
      }
      if (t != S_ANSWER) continue;
      std::string sdp = r.str();
      uint8_t nat = r.pos < r.n ? r.u8() : 0;
      uint16_t proto = r.pos + 2 <= r.n ? r.u16() : 0;
      if (r.err) continue;
      if (proto != TRIVOX_PROTOCOL) {
        fail(proto > TRIVOX_PROTOCOL ? "The host has a newer Trivox: update Trivox to join" : "The host has an older Trivox: they need to update it");
        return;
      }
      if (!host_->setRemote(sdp)) continue;
      hostNat_ = nat;
      step = Step::Connecting;
      stepT0_ = now;
      status = "Connecting to the host...";
      logInfo("[net] the host answered (networks: ours %s, the host's %s)", natText(myNat_).c_str(), natText(hostNat_).c_str());
      break;
    }
    if (step == Step::Finding) {
      bool ready = host_->gathered() || now - t0_ > 3.0;
      if (ready && sig_.connectedCount() > 0 && now - lastOffer_ > 2.5) {
        lastOffer_ = now;
        ByteWriter w;
        w.u8(S_OFFER);
        w.str(mySig_);
        w.str(host_->localDescription());
        w.str(g_settings.playerName);
        myNat_ = natByte();
        w.u8(myNat_);
        w.u16(TRIVOX_PROTOCOL);
        sig_.send(keys_.topic, w.buf);
      }
      if (sig_.connectedCount() == 0 && now - t0_ > 12) {
        fail("Can't reach the room servers. Check that this device is online; some networks (schools, offices) block them.");
        return;
      }
      if (now - t0_ > 40) { fail("No game with the code " + code + " answered. Check the code, and that the game is open to friends."); return; }
    }
  }
  if (step == Step::Connecting) {
    if (host_->connected()) {
      ByteWriter w;
      w.u8(C_HELLO);
      w.u32(kMagic);
      w.u16(TRIVOX_PROTOCOL);
      w.str(g_settings.playerName);
      w.str(platformName());
      w.str(TRIVOX_VERSION);
      host_->send(w.buf);
      step = Step::Welcome;
      stepT0_ = now;
      status = "Connected, joining...";
      logInfo("[net] connected via %s", host_->route().c_str());
      sig_.stop();  // (no longer needed)
    } else if (host_->failed() || now - stepT0_ > 30) {
      fail(connectFailure(myNat_, hostNat_));
      return;
    }
  }
  if (step >= Step::Welcome) {
    if (host_->failed() || now - host_->lastHeard() > 20) { fail("Lost the connection to the host"); return; }
    if (step == Step::Welcome && now - stepT0_ > 30) { fail("The host did not let us in"); return; }
    std::vector<uint8_t> m;
    while (role == Role::Client && host_ && host_->takeMessage(m)) clientMessage(m);
    while (role == Role::Client && host_ && host_->takeDatagram(m)) clientDatagram(m);
    if (role != Role::Client) return;
  }
  if (step != Step::Playing || !game()) return;
  Game* g = game();
  // arrive 2 m from the host, standing on the ground, once that place is here (at the host's feet if no spot fits)
  if (besideHost_ && g->ready) {
    besideHost_ = false;
    auto spot = [&](vec3 q) {
      return g->player.fits(*g->world, &g->bodies, q, Player::STAND_H) &&
             !g->player.fits(*g->world, &g->bodies, q - vec3(0, 0.5f, 0), Player::STAND_H);
    };
    const vec3 offs[] = {{6, 0, 0}, {-6, 0, 0}, {0, 0, 6}, {0, 0, -6}, {4, 0, 4}, {-4, 0, 4}, {4, 0, -4}, {-4, 0, -4}};
    bool placed = false;
    for (vec3 o : offs)
      for (int dy : {0, 1, -1, 2, -2, 3})
        if (!placed && spot(spawn_ + o + vec3(0, (float)dy, 0))) {
          g->player.pos = spawn_ + o + vec3(0, (float)dy, 0);
          placed = true;
        }
  }
  // my edits, in one message a frame
  if (!myEdits_.empty()) {
    ByteWriter w;
    w.u8(C_SETS);
    writeEdits(w, myEdits_);
    sendHost(w.buf);
    myEdits_.clear();
  }
  {  // what I am about to build
    std::vector<uint8_t> gm;
    if (ghostMessage(C_GHOST, gm)) sendHost(gm);
  }
  clientChunks();
  // where I am (and where I look, for what I carry), 20 times a second
  if (now - lastSend_ > 0.05) {
    lastSend_ = now;
    ByteWriter w;
    w.u8(U_PLAYER);
    putVec(w, g->player.pos);
    w.f32(g->player.yaw);
    w.f32(g->player.pitch);
    w.u8((uint8_t)((g->player.crouching ? 1 : 0) | (g->player.flying ? 2 : 0)));
    putVec(w, g->cam.pos);
    putVec(w, g->cam.forward());
    host_->sendDatagram(w.buf);
  }
  setAvatars(dt);
}

void NetGame::update(float dt) {
  if (role == Role::Host) hostUpdate(dt);
  else if (role == Role::Client) clientUpdate(dt);
}
