// Trivox commands: names for places, behaviours the world runs by itself, and ways to look at the world closely.
// zone (an area of any shape with a name: zone castle is selection; zone tower is ... part of castle), zones,
// unzone; mark (one cell with a name), marks, unmark; whenever (a behaviour: whenever someone steps on water { ... }),
// behaviours, unhook; there distance; lua (Lua in the mods' state: the host only); shape, slice, map, scan (what is
// in an area, to a sixteenth of a block); picture, highlight, read picture, pixel (pictures of the world where every
// pixel is known: which block, which cell, how far). Zones, marks and behaviours are saved with the world
// (commands.json).
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <unordered_set>
#include "cmd/cmdutil.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "cmd/vocab.h"
#include "core/util.h"
#include "world/world.h"
#include "stb_image_write.h"

namespace cmd {

std::function<bool(const std::string& code, std::string& out)> g_luaCommand;

// ------------------------------------------------------------------ behaviours
enum HookEv : int { EV_STEP = 0, EV_ENTER, EV_LEAVE, EV_SEE, EV_LOOK, EV_BREAK, EV_PLACE, EV_CHAT, EV_JOIN, EV_QUIT, EV_EVERY, EV_COND };

struct Hook {
  std::string name;   // (its number unless it was named)
  std::string when;   // what sets it off, as written ("someone steps on water")
  std::string body;   // its commands
  std::string owner;  // who made it ("": the host)
  bool enabled = true;
  int ev = EV_COND;
  int who = 0;        // 0 anyone, 1 its owner, 2 the player whoName
  std::string whoName;
  NodeP what;         // which blocks (step, see, look, break, place); the area (enter, leave); the condition; the time
  NodeP in;           // only there (step, see, look, break, place, chat)
  std::string text;   // chat: words the line has ("": any line)
  double every = 0, within = 0;
  std::vector<ScriptP> keep;
  ScriptP script;
  // running (not saved)
  double nextAt = 0;
  bool was = false, wasKnown = false;
  struct Per {
    bool known = false, inside = false;
    ivec3 cell{0, 0, 0};
    std::unordered_set<ivec3, IVec3Hash> seen;
  };
  std::map<int, Per> per;
  int live = 0, errors = 0;
  uint64_t runs = 0;
};

namespace {

const Stmt& noStmt() {
  static Stmt s;
  return s;
}
ivec3 cellOf(vec3 p) { return ivec3((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z)); }
vec3 fv(ivec3 c) { return vec3((float)c.x, (float)c.y, (float)c.z); }
vec3 cellMid(ivec3 c) { return fv(c) + vec3(0.5f, 0.5f, 0.5f); }
ivec3 imin(ivec3 a, ivec3 b) { return ivec3(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)); }
ivec3 imax(ivec3 a, ivec3 b) { return ivec3(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)); }

std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// what makes `e` true with an Exec whose "me" is a player (-1: no one) and whose selection and variables are session's
template <class F>
bool withExec(CommandHost& h, int player, int session, F f, std::string* err = nullptr) {
  Task t;
  t.ctx.player = player;
  t.ctx.session = session;
  Exec ex(h, t, noStmt());
  bool ok = f(ex);
  if (!ok && err) *err = ex.error().empty() ? "it cannot be worked out" : ex.error();
  return ok;
}

int ownerId(const std::vector<PlayerInfo>& ps, const std::string& owner) {
  if (owner.empty()) return 0;
  for (auto& p : ps)
    if (lower(p.name) == lower(owner)) return p.id;
  return 0;
}
bool online(const std::vector<PlayerInfo>& ps, int id) {
  for (auto& p : ps)
    if (p.id == id) return true;
  return false;
}
std::string nameOf(const std::vector<PlayerInfo>& ps, int id) {
  for (auto& p : ps)
    if (p.id == id) return p.name.empty() ? "player " + std::to_string(id) : p.name;
  return id < 0 ? std::string("no one") : "player " + std::to_string(id);
}
bool whoMatches(const Hook& k, const PlayerInfo& p) {
  if (k.who == 1) return k.owner.empty() ? p.id == 0 : lower(p.name) == lower(k.owner);
  if (k.who == 2) return lower(p.name) == k.whoName;
  return true;
}

struct Word {
  std::string w;   // lower case (a quoted one as written)
  size_t a = 0, b = 0;
  bool quoted = false;
};
std::vector<Word> splitWords(const std::string& s) {
  std::vector<Word> out;
  size_t i = 0;
  while (i < s.size()) {
    if (std::isspace((unsigned char)s[i])) { i++; continue; }
    Word w;
    w.a = i;
    if (s[i] == '"') {
      size_t j = s.find('"', i + 1);
      if (j == std::string::npos) j = s.size();
      w.w = s.substr(i + 1, j - i - 1);
      w.quoted = true;
      i = j < s.size() ? j + 1 : j;
    } else {
      size_t j = i;
      while (j < s.size() && !std::isspace((unsigned char)s[j])) j++;
      w.w = lower(s.substr(i, j - i));
      i = j;
    }
    w.b = i;
    out.push_back(w);
  }
  return out;
}
std::string span(const std::string& s, const std::vector<Word>& w, size_t a, size_t b) {  // words a..b-1 as written
  if (a >= b || a >= w.size()) return std::string();
  return s.substr(w[a].a, w[b - 1].b - w[a].a);
}

struct EvWord {
  const char* words;
  int ev;
};
const EvWord kEvWords[] = {
    {"leaves the game", EV_QUIT}, {"leave the game", EV_QUIT}, {"quits", EV_QUIT}, {"quit", EV_QUIT},
    {"disconnects", EV_QUIT}, {"disconnect", EV_QUIT}, {"logs off", EV_QUIT},
    {"joins", EV_JOIN}, {"join", EV_JOIN}, {"arrives", EV_JOIN}, {"arrive", EV_JOIN}, {"connects", EV_JOIN},
    {"connect", EV_JOIN}, {"logs on", EV_JOIN},
    {"steps on", EV_STEP}, {"step on", EV_STEP}, {"walks on", EV_STEP}, {"walk on", EV_STEP}, {"stands on", EV_STEP},
    {"stand on", EV_STEP}, {"walks over", EV_STEP}, {"walk over", EV_STEP}, {"steps onto", EV_STEP},
    {"step onto", EV_STEP}, {"lands on", EV_STEP}, {"land on", EV_STEP}, {"runs on", EV_STEP}, {"run on", EV_STEP},
    {"is on", EV_STEP}, {"am on", EV_STEP}, {"are on", EV_STEP}, {"touches", EV_STEP}, {"touch", EV_STEP},
    {"goes into", EV_ENTER}, {"go into", EV_ENTER}, {"walks into", EV_ENTER}, {"walk into", EV_ENTER},
    {"comes into", EV_ENTER}, {"come into", EV_ENTER}, {"gets into", EV_ENTER}, {"get into", EV_ENTER},
    {"enters", EV_ENTER}, {"enter", EV_ENTER}, {"goes in", EV_ENTER}, {"go in", EV_ENTER},
    {"goes out of", EV_LEAVE}, {"go out of", EV_LEAVE}, {"gets out of", EV_LEAVE}, {"get out of", EV_LEAVE},
    {"comes out of", EV_LEAVE}, {"come out of", EV_LEAVE}, {"leaves", EV_LEAVE}, {"leave", EV_LEAVE},
    {"exits", EV_LEAVE}, {"exit", EV_LEAVE},
    {"looks at", EV_LOOK}, {"look at", EV_LOOK}, {"aims at", EV_LOOK}, {"aim at", EV_LOOK}, {"points at", EV_LOOK},
    {"point at", EV_LOOK}, {"is looking at", EV_LOOK}, {"am looking at", EV_LOOK}, {"are looking at", EV_LOOK},
    {"can see", EV_SEE}, {"sees", EV_SEE}, {"see", EV_SEE}, {"spots", EV_SEE}, {"spot", EV_SEE},
    {"notices", EV_SEE}, {"notice", EV_SEE},
    {"breaks", EV_BREAK}, {"break", EV_BREAK}, {"mines", EV_BREAK}, {"mine", EV_BREAK}, {"digs", EV_BREAK},
    {"dig", EV_BREAK}, {"destroys", EV_BREAK}, {"destroy", EV_BREAK}, {"removes", EV_BREAK}, {"remove", EV_BREAK},
    {"places", EV_PLACE}, {"place", EV_PLACE}, {"puts", EV_PLACE}, {"put", EV_PLACE}, {"builds with", EV_PLACE},
    {"build with", EV_PLACE}, {"builds", EV_PLACE}, {"build", EV_PLACE},
    {"says", EV_CHAT}, {"say", EV_CHAT}, {"writes", EV_CHAT}, {"write", EV_CHAT}, {"types", EV_CHAT},
    {"type", EV_CHAT}, {"chats", EV_CHAT}, {"chat", EV_CHAT},
};

// the words of an event at k: how many (0: none there)
int evAt(const std::vector<Word>& w, size_t k, int& ev) {
  int best = 0;
  for (auto& e : kEvWords) {
    std::vector<std::string> parts = strSplit(e.words, ' ');
    if (k + parts.size() > w.size()) continue;
    bool ok = true;
    for (size_t j = 0; j < parts.size() && ok; j++) ok = !w[k + j].quoted && w[k + j].w == parts[j];
    if (ok && (int)parts.size() > best) {
      best = (int)parts.size();
      ev = e.ev;
    }
  }
  return best;
}

bool isFiller(const std::string& x) {
  return x == "a" || x == "an" || x == "the" || x == "this" || x == "that" || x == "my" || x == "our" || x == "some" ||
         x == "any" || x == "its";
}

// a value of some kind from words (all of them), kept alive by the hook
NodeP valueOf(Registry& reg, Hook& k, const std::string& src, uint32_t kinds) {
  bool all = false;
  ScriptP sc;
  NodeP n = parseValue(reg, src, kinds, &all, &sc);
  if (!n || !all) return nullptr;
  k.keep.push_back(sc);
  return n;
}

// Reads what sets a behaviour off: [who] <what happens> [what] [in <area>] [within <n>] [every <time>] [named <name>]
// (who: i, me, @bob, someone...; nothing: anyone). Anything else is a condition, run whenever it becomes true.
bool readWhen(CommandHost& h, Hook& k, const std::string& src, std::string& err) {
  Registry& reg = h.env.world().reg();
  std::vector<Word> w = splitWords(src);
  size_t n = w.size();
  // named <name> (anywhere at the end)
  for (size_t q = 0; q + 1 < n; q++)
    if ((w[q].w == "named" || w[q].w == "called") && !w[q].quoted && q + 2 == n) {
      k.name = normName(w[q + 1].w);
      n = q;
      break;
    }
  if (!n) return err = "whenever what? (whenever someone steps on water { ... })", false;
  size_t i = 0;
  k.who = 0;
  if (w[0].w == "i" || w[0].w == "me" || w[0].w == "myself") { k.who = 1; i = 1; }
  else if (!w[0].w.empty() && w[0].w[0] == '@') { k.who = 2; k.whoName = lower(w[0].w.substr(1)); i = 1; }
  else if (w[0].w == "someone" || w[0].w == "somebody" || w[0].w == "anyone" || w[0].w == "anybody" ||
           w[0].w == "everyone" || w[0].w == "everybody" || w[0].w == "players" || w[0].w == "player" ||
           w[0].w == "people" || w[0].w == "they" || w[0].w == "you") i = 1;
  else if ((w[0].w == "a" || w[0].w == "any" || w[0].w == "some" || w[0].w == "each" || w[0].w == "every") && n > 1 &&
           (w[1].w == "player" || w[1].w == "one" || w[1].w == "body" || w[1].w == "person"))
    i = 2;
  int ev = -1;
  int vn = i < n ? evAt(w, i, ev) : 0;
  if (i < n && !vn && w[i].w == "every" && i == 0) {  // every 5 s
    k.ev = EV_EVERY;
    k.what = valueOf(reg, k, span(src, w, 1, n), K_DURATION);
    if (!k.what) return err = "every how long? (whenever every 5 s { ... })", false;
    return true;
  }
  if (!vn) {  // a condition: runs when it becomes true (checked every 0.25 s, or every <time>)
    for (size_t q = n; q-- > 0;)
      if (w[q].w == "every" && !w[q].quoted && q > 0) {
        NodeP t = valueOf(reg, k, span(src, w, q + 1, n), K_DURATION);
        if (t) {
          double s = 0;
          std::string e2;
          if (withExec(h, 0, 0, [&](Exec& ex) { return ex.seconds(t, s); }, &e2)) k.every = s;
          n = q;
        }
        break;
      }
    k.ev = EV_COND;
    k.what = valueOf(reg, k, span(src, w, 0, n), K_COND);
    if (!k.what)
      return err = "`" + span(src, w, 0, n) +
                   "` is not something that happens (steps on, enters, leaves, sees, looks at, breaks, places, says, "
                   "joins, quits, every 5 s) or a condition (there is fire within 5 of me, time is night)",
             false;
    return true;
  }
  k.ev = ev;
  size_t a = i + (size_t)vn;
  // every <time> (how often what players see is looked at)
  for (size_t q = n; q-- > a;)
    if (w[q].w == "every" && !w[q].quoted) {
      NodeP t = valueOf(reg, k, span(src, w, q + 1, n), K_DURATION);
      if (!t) break;
      double s = 0;
      if (withExec(h, 0, 0, [&](Exec& ex) { return ex.seconds(t, s); })) k.every = s;
      n = q;
      break;
    }
  // within <distance> (sees, looks at)
  if (ev == EV_SEE || ev == EV_LOOK)
    for (size_t q = n; q-- > a;)
      if (w[q].w == "within" && !w[q].quoted) {
        NodeP d = valueOf(reg, k, span(src, w, q + 1, n), K_NUM);
        if (!d) break;
        double v = 0;
        if (withExec(h, 0, 0, [&](Exec& ex) { return ex.blocks(d, v); })) k.within = v;
        n = q;
        break;
      }
  // in <area>
  if (ev != EV_ENTER && ev != EV_LEAVE && ev != EV_JOIN && ev != EV_QUIT)
    for (size_t q = n; q-- > a;)
      if ((w[q].w == "in" || w[q].w == "inside") && !w[q].quoted) {
        NodeP r = valueOf(reg, k, span(src, w, q, n), K_AREA);
        if (!r) continue;
        k.in = r;
        n = q;
        break;
      }
  while (a < n && !w[a].quoted && isFiller(w[a].w)) a++;
  std::string obj = span(src, w, a, n);
  std::string lo = lower(obj);
  switch (ev) {
    case EV_STEP: case EV_SEE: case EV_LOOK: case EV_BREAK: case EV_PLACE:
      if (lo.empty() || lo == "anything" || lo == "something" || lo == "block" || lo == "blocks" || lo == "any block")
        return true;
      k.what = valueOf(reg, k, obj, K_FILTER);
      if (!k.what) return err = "`" + obj + "` is not a kind of block (water, stone, red marble, ice or snow...)", false;
      return true;
    case EV_ENTER: case EV_LEAVE:
      if (lo.empty()) {
        if (ev == EV_LEAVE) { k.ev = EV_QUIT; return true; }
        return err = "enters where? (whenever someone enters zone castle { ... })", false;
      }
      k.what = valueOf(reg, k, obj, K_AREA);
      if (!k.what) {  // a zone's name alone: whenever i enter home
        auto z = std::make_shared<Node>();
        z->k = N::Zone;
        z->s = obj;
        k.what = z;
        if (!h.zones.count(normName(obj)))
          return err = "`" + obj + "` is no area and no zone (zones lists them; zone home is selection makes one)", false;
      }
      return true;
    case EV_CHAT:
      if (!w.empty() && a < n && w[a].quoted && a + 1 == n) lo = lower(w[a].w);
      k.text = lo;
      return true;
    default:
      return true;
  }
}

// a behaviour's words back, whole (to save it or list it)
std::string hookLine(const Hook& k) {
  std::string s = "whenever " + k.when + " { " + k.body + " }";
  return s;
}

void tellOwner(CommandHost& h, const Hook& k, const std::string& msg, int kind) {
  std::vector<PlayerInfo> ps = h.env.players();
  int id = ownerId(ps, k.owner);
  if (online(ps, id)) h.env.output(id, msg, kind);
  eventLog(kind == 2 ? "behaviour error" : "behaviour", msg);
}

// runs a behaviour's commands: me, here and there are the player who set it off; $player, $block (the block it was
// about), $blocks (all of them: what was seen), $where (the player's feet), $message (what was said)
void fire(CommandHost& h, const HookP& k, int player, const std::vector<ivec3>& cells, const std::string& message,
          const std::vector<PlayerInfo>& ps) {
  if (!k->enabled || k->live >= 16) return;
  static double winAt = -1e9;
  static int winN = 0;
  double now = h.env.now();
  if (now - winAt > 1) {
    winAt = now;
    winN = 0;
  }
  if (++winN > 200) return;  // (at most 200 behaviours start a second)
  if (!k->script) {
    ParseOpts o;
    o.chat = false;
    o.isDefinition = h.isDefinition;
    k->script = parse(h.env.world().reg(), k->body, o);
    if (const Diag* d = k->script->firstError()) {
      k->enabled = false;
      tellOwner(h, *k, "Behaviour " + k->name + " stopped: its commands do not read (" + d->msg + ")", 2);
      k->script = nullptr;
      return;
    }
  }
  int owner = ownerId(ps, k->owner);
  Ctx c;
  c.player = player >= 0 ? player : online(ps, owner) ? owner : -1;
  c.session = owner;
  c.said = std::make_shared<std::vector<std::string>>();
  c.quiet = true;
  Task& t = h.spawn(c, k->script, &k->script->stmts, 0, true);
  t.label = "whenever " + k->when;
  if (player >= 0) {
    Val v;
    v.t = Val::PLAYERS;
    v.players = {player};
    t.locals["player"] = v;
    for (auto& p : ps)
      if (p.id == player) {
        Val w;
        w.t = Val::POS;
        Anchor an = Anchor::at(cellOf(p.feet + vec3(0, 0.01f, 0)));
        an.exact = p.feet;
        an.hasExact = true;
        w.pos = {an};
        t.locals["where"] = w;
      }
  }
  if (!cells.empty()) {
    Val b;
    b.t = Val::POS;
    b.pos = {Anchor::at(cells[0])};
    t.locals["block"] = b;
    Val all;
    all.t = Val::POS;
    for (auto& q : cells) all.pos.push_back(Anchor::at(q));
    t.locals["blocks"] = all;
  }
  if (!message.empty() || k->ev == EV_CHAT) {
    Val m;
    m.t = Val::TEXT;
    m.text = message;
    t.locals["message"] = m;
  }
  k->live++;
  k->runs++;
  h.hookRuns++;
  std::weak_ptr<Hook> wk = k;
  CommandHost* hp = &h;
  t.onEnd = [wk, hp](const Task& t) {
    auto k = wk.lock();
    if (!k) return;
    k->live = std::max(0, k->live - 1);
    if (t.error.empty()) {
      k->errors = 0;
      return;
    }
    tellOwner(*hp, *k, "Behaviour " + k->name + " (whenever " + k->when + "): " + t.error, 2);
    if (++k->errors >= 5) {
      k->enabled = false;
      tellOwner(*hp, *k, "Behaviour " + k->name + " stopped after failing 5 times in a row (make it again, or unhook " + k->name + ")", 3);
    }
  };
  eventLog("behaviour", "behaviour " + k->name + " ran" + (player >= 0 ? " for " + nameOf(ps, player) : std::string()) +
                            (cells.empty() ? std::string() : " at " + fmtPos(cells[0])));
}

// its blocks and where (the owner is "me" in them)
bool hookFilters(CommandHost& h, Hook& k, int owner, FilterP& f, RegionP& in, std::string& err) {
  f = nullptr;
  in = nullptr;
  return withExec(h, owner, owner, [&](Exec& ex) {
    if (k.what && k.ev != EV_ENTER && k.ev != EV_LEAVE && !ex.filter(k.what, f)) return false;
    if (k.in && !ex.area(k.in, in)) return false;
    return true;
  }, &err);
}

void stopHook(CommandHost& h, Hook& k, const std::string& why) {
  k.enabled = false;
  tellOwner(h, k, "Behaviour " + k.name + " stopped: " + why, 2);
}

// a picture's directions: eye, forward, right, up
struct Cam {
  vec3 eye{0, 0, 0}, fwd{0, 0, -1}, right{1, 0, 0}, up{0, 1, 0};
};
void basis(Cam& c) {
  c.fwd = normalize(c.fwd);
  vec3 r = cross(c.fwd, vec3(0, 1, 0));
  if (length(r) < 1e-4f) r = vec3(1, 0, 0);
  c.right = normalize(r);
  c.up = cross(c.right, c.fwd);
}

// what players see (rays over the view, 48 x 27): the cells hit, and how far
void seenBy(World& w, const PlayerInfo& p, float maxDist, std::vector<std::pair<ivec3, float>>& out) {
  out.clear();
  Cam c;
  c.eye = p.eye;
  c.fwd = p.look;
  basis(c);
  const int W = 48, H = 27;
  float ty = std::tan(35.0f * 3.14159265f / 180.0f), tx = ty * 16.0f / 9.0f;
  std::unordered_set<ivec3, IVec3Hash> got;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float u = (2.0f * ((float)x + 0.5f) / W - 1.0f) * tx, v = (1.0f - 2.0f * ((float)y + 0.5f) / H) * ty;
      vec3 d = normalize(c.fwd + c.right * u + c.up * v);
      RayHit hit = w.raycast(c.eye, d, maxDist, true);
      if (hit.hit && got.insert(hit.cell).second) out.push_back({hit.cell, hit.t});
    }
}

}  // namespace

// ------------------------------------------------------------------ the game tells what players do
void CommandHost::event(const std::string& kind, int player, ivec3 cell, uint32_t state, const std::string& text) {
  std::vector<PlayerInfo> ps = env.players();
  std::string who = nameOf(ps, player);
  Registry& reg = env.world().reg();
  int ev = -1;
  if (kind == "break") {
    ev = EV_BREAK;
    eventLog("break", who + " broke " + stateWords(reg, state) + " at " + fmtPos(cell));
  } else if (kind == "place") {
    ev = EV_PLACE;
    eventLog("place", who + " placed " + stateWords(reg, state) + " at " + fmtPos(cell));
  } else if (kind == "chat") {
    ev = EV_CHAT;
    eventLog("chat", who + ": " + text);
  } else if (kind == "join") {
    ev = EV_JOIN;
    eventLog("join", who + " joined the game");
  } else if (kind == "quit") {
    ev = EV_QUIT;
    eventLog("quit", who + " left the game");
  } else {
    eventLog(kind, who + ": " + text);
    return;
  }
  std::vector<HookP> list = hooks;
  std::unique_ptr<Reader> rd;
  for (auto& k : list) {
    if (!k->enabled || k->ev != ev) continue;
    bool match = false;
    for (auto& p : ps)
      if (p.id == player && whoMatches(*k, p)) match = true;
    if (!match && !(ev == EV_QUIT && k->who == 0)) continue;
    int owner = ownerId(ps, k->owner);
    if (ev == EV_BREAK || ev == EV_PLACE) {
      FilterP f;
      RegionP in;
      std::string err;
      if (!hookFilters(*this, *k, owner, f, in, err)) { stopHook(*this, *k, err); continue; }
      if (f && !f->matches(reg, state)) continue;
      if (in) {
        if (!rd) rd = std::make_unique<Reader>(env.world());
        if (!in->contains(cell, rd.get())) continue;
      }
      fire(*this, k, player, {cell}, "", ps);
    } else if (ev == EV_CHAT) {
      if (!k->text.empty() && lower(text).find(k->text) == std::string::npos) continue;
      fire(*this, k, player, {}, text, ps);
    } else {
      fire(*this, k, player, {}, "", ps);
    }
  }
}

void CommandHost::watch() {
  if (hooks.empty() && zones.empty()) return;
  double now = env.now();
  if (now < watchAt_) return;
  watchAt_ = now + 0.1;
  std::vector<PlayerInfo> ps = env.players();
  World& w = env.world();
  Registry& reg = w.reg();
  Reader rd(w);
  // who went into which zone (the game log)
  if (zones.size() <= 256)
    for (auto& p : ps) {
      ivec3 at = cellOf(p.feet + vec3(0, 0.01f, 0));
      for (auto& z : zones) {
        if (!z.second.area) continue;
        const Region& r = *z.second.area;
        bool in = at.x >= r.lo.x && at.y >= r.lo.y && at.z >= r.lo.z && at.x <= r.hi.x && at.y <= r.hi.y && at.z <= r.hi.z &&
                  r.contains(at, &rd);
        auto key = std::make_pair(p.id, z.first);
        auto it = inZone_.find(key);
        if (it != inZone_.end() && it->second != in)
          eventLog("zone", nameOf(ps, p.id) + (in ? " went into zone " : " came out of zone ") + z.first);
        inZone_[key] = in;
      }
    }
  std::vector<HookP> list = hooks;
  std::map<int, std::vector<std::pair<ivec3, float>>> seen;  // (once a round, for every behaviour that sees)
  for (auto& k : list) {
    if (!k->enabled) continue;
    int owner = ownerId(ps, k->owner);
    switch (k->ev) {
      case EV_STEP: case EV_LOOK: case EV_SEE: {
        if (k->ev == EV_SEE) {
          if (now < k->nextAt) break;
          k->nextAt = now + std::max(0.25, k->every > 0 ? k->every : 0.5);
        }
        FilterP f;
        RegionP in;
        std::string err;
        if (!hookFilters(*this, *k, owner, f, in, err)) { stopHook(*this, *k, err); break; }
        auto fits = [&](ivec3 c, uint32_t s) { return s && (!f || f->matches(reg, s)) && (!in || in->contains(c, &rd)); };
        for (auto& p : ps) {
          if (!whoMatches(*k, p)) continue;
          Hook::Per& s = k->per[p.id];
          if (k->ev == EV_STEP) {
            ivec3 under = cellOf(p.feet - vec3(0, 0.05f, 0));
            if (s.known && s.cell == under) continue;
            s.known = true;
            s.cell = under;
            if (fits(under, rd.get(under))) fire(*this, k, p.id, {under}, "", ps);
          } else if (k->ev == EV_LOOK) {
            ivec3 c(INT32_MIN, 0, 0);
            if (p.hasMark) c = p.mark;
            else {
              RayHit hit = w.raycast(p.eye, normalize(p.look), (float)(k->within > 0 ? k->within : 64), true);
              if (hit.hit) c = hit.cell;
            }
            if (s.known && s.cell == c) continue;
            s.known = true;
            s.cell = c;
            if (c.x != INT32_MIN && fits(c, rd.get(c))) fire(*this, k, p.id, {c}, "", ps);
          } else {
            auto it = seen.find(p.id);
            if (it == seen.end()) {
              it = seen.emplace(p.id, std::vector<std::pair<ivec3, float>>()).first;
              seenBy(w, p, 96.0f, it->second);
            }
            float within = (float)(k->within > 0 ? k->within : 64);
            std::unordered_set<ivec3, IVec3Hash> now2;
            std::vector<std::pair<float, ivec3>> fresh;
            for (auto& c : it->second) {
              if (c.second > within || !fits(c.first, rd.get(c.first))) continue;
              now2.insert(c.first);
              if (!s.seen.count(c.first)) fresh.push_back({c.second, c.first});
            }
            s.seen = std::move(now2);
            if (fresh.empty()) continue;
            std::sort(fresh.begin(), fresh.end(), [](const std::pair<float, ivec3>& a, const std::pair<float, ivec3>& b) { return a.first < b.first; });
            std::vector<ivec3> cells;
            for (auto& q : fresh) cells.push_back(q.second);
            fire(*this, k, p.id, cells, "", ps);
          }
        }
        break;
      }
      case EV_ENTER: case EV_LEAVE: {
        RegionP a;
        std::string err;
        if (!withExec(*this, owner, owner, [&](Exec& ex) { return ex.area(k->what, a); }, &err)) { stopHook(*this, *k, err); break; }
        for (auto& p : ps) {
          if (!whoMatches(*k, p)) continue;
          ivec3 at = cellOf(p.feet + vec3(0, 0.01f, 0));
          bool in = at.x >= a->lo.x && at.y >= a->lo.y && at.z >= a->lo.z && at.x <= a->hi.x && at.y <= a->hi.y &&
                    at.z <= a->hi.z && a->contains(at, &rd);
          Hook::Per& s = k->per[p.id];
          bool was = s.known ? s.inside : (k->ev == EV_ENTER ? false : in);  // (someone already inside has not entered)
          if (!s.known && k->ev == EV_ENTER) was = in;
          s.known = true;
          s.inside = in;
          if (in != was && (in == (k->ev == EV_ENTER))) fire(*this, k, p.id, {at}, "", ps);
        }
        break;
      }
      case EV_EVERY: {
        if (now < k->nextAt) break;
        double s = 1;
        std::string err;
        if (!withExec(*this, owner, owner, [&](Exec& ex) { return ex.seconds(k->what, s); }, &err)) { stopHook(*this, *k, err); break; }
        k->nextAt = now + std::max(0.05, s);
        fire(*this, k, -1, {}, "", ps);
        break;
      }
      case EV_COND: {
        if (now < k->nextAt) break;
        k->nextAt = now + std::max(0.1, k->every > 0 ? k->every : 0.25);
        bool v = false;
        std::string err;
        if (!withExec(*this, online(ps, owner) ? owner : -1, owner, [&](Exec& ex) { return ex.cond(k->what, v); }, &err)) {
          stopHook(*this, *k, err);
          break;
        }
        bool rose = v && !(k->wasKnown && k->was);
        k->was = v;
        k->wasKnown = true;
        if (rose) fire(*this, k, -1, {}, "", ps);
        break;
      }
      default: break;
    }
  }
}

std::string hookName(const HookP& k) { return k ? k->name : std::string(); }
bool hookEnabled(const HookP& k) { return k && k->enabled; }

// ------------------------------------------------------------------ saved with the world
void worldNamesJson(const CommandHost& h, Json& j) {
  Json zs = Json::array();
  for (auto& e : h.zones) {
    Json r = e.second.area ? regionJson(e.second.area) : Json();
    if (r.isNull()) continue;
    Json o = Json::object();
    o["name"] = e.first;
    if (!e.second.parent.empty()) o["parent"] = e.second.parent;
    if (!e.second.about.empty()) o["about"] = e.second.about;
    o["area"] = r;
    zs.push(o);
  }
  j["zones"] = zs;
  Json ms = Json::array();
  for (auto& e : h.marks) {
    Json o = Json::object();
    o["name"] = e.first;
    Json c = Json::array();
    c.push(e.second.cell.x);
    c.push(e.second.cell.y);
    c.push(e.second.cell.z);
    o["cell"] = c;
    if (!e.second.about.empty()) o["about"] = e.second.about;
    ms.push(o);
  }
  j["marks"] = ms;
  Json hs = Json::array();
  for (auto& k : h.hooks) {
    Json o = Json::object();
    o["name"] = k->name;
    o["when"] = k->when;
    o["do"] = k->body;
    if (!k->owner.empty()) o["owner"] = k->owner;
    if (!k->enabled) o["off"] = true;
    hs.push(o);
  }
  j["behaviours"] = hs;
}

void worldNamesClear(CommandHost& h) {
  h.zones.clear();
  h.marks.clear();
  h.hooks.clear();
  h.pictures.clear();
  h.nextHook = 1;
  h.nextPicture = 1;
}

void worldNamesLoad(CommandHost& h, const Json& j) {
  worldNamesClear(h);
  for (auto& o : j["zones"].a) {
    Zone z;
    z.name = normName(o["name"].str());
    z.parent = o["parent"].str();
    z.about = o["about"].str();
    z.area = regionFromJson(o["area"]);
    if (!z.name.empty() && z.area) h.zones[z.name] = z;
  }
  for (auto& o : j["marks"].a) {
    WorldMark m;
    m.name = normName(o["name"].str());
    const Json& c = o["cell"];
    if (m.name.empty() || c.size() != 3) continue;
    m.cell = ivec3(c[(size_t)0].i(), c[(size_t)1].i(), c[(size_t)2].i());
    m.about = o["about"].str();
    h.marks[m.name] = m;
  }
  for (auto& o : j["behaviours"].a) {
    auto k = std::make_shared<Hook>();
    std::string err;
    k->when = o["when"].str();
    k->body = o["do"].str();
    k->owner = o["owner"].str();
    if (!readWhen(h, *k, k->when, err)) {
      logError("behaviour `%s` no longer reads: %s", k->when.c_str(), err.c_str());
      k->enabled = false;
    }
    k->name = o["name"].str();
    if (o["off"].boolean()) k->enabled = false;
    if (k->name.empty()) k->name = std::to_string(h.nextHook);
    h.nextHook++;
    if (k->ev == EV_EVERY) k->nextAt = h.env.now() + 1;
    h.hooks.push_back(k);
  }
}

namespace {

// ------------------------------------------------------------------ zones and marks
std::string nameWord(Exec& ex, const NodeP& n) {
  std::string s;
  if (!n || !ex.text(n, s)) return std::string();
  return normName(s);
}

int runZone(Exec& ex, const Stmt& st) {
  std::string name = nameWord(ex, st.object);
  if (name.empty()) return ex.fail("zone <name> is <area> (zone castle is selection)"), RES_ERR;
  NodeP an = ex.ph("is"), parent = ex.ph("part of"), about = ex.ph("about");
  auto it = ex.host.zones.find(name);
  if (!an) {
    if (it == ex.host.zones.end()) return ex.fail("no zone is called `" + name + "` (zone " + name + " is <area> makes it)"), RES_ERR;
    Zone& z = it->second;
    if (parent || about) {  // changing only its parent or what it is about
      if (parent) z.parent = nameWord(ex, parent);
      if (about && !ex.text(about, z.about)) return RES_ERR;
      ex.out("Zone " + name + " changed", 1);
      return RES_OK;
    }
    const Region& r = *z.area;
    ivec3 d = r.hi - r.lo + ivec3(1, 1, 1);
    ex.out("Zone " + name + (z.parent.empty() ? "" : " (part of " + z.parent + ")") + ": from " + fmtPos(r.lo) + " to " +
               fmtPos(r.hi) + " (" + std::to_string(d.x) + " x " + std::to_string(d.y) + " x " + std::to_string(d.z) + "), " +
               plural(r.count(&ex.reader()), "cell", "cells") + (z.about.empty() ? "" : ": " + z.about),
           0);
    std::string kids;
    for (auto& e : ex.host.zones)
      if (e.second.parent == name) kids += (kids.empty() ? "" : ", ") + e.first;
    if (!kids.empty()) ex.out("  Has in it: " + kids, 0);
    return RES_OK;
  }
  RegionP r;
  if (!ex.area(an, r)) return RES_ERR;
  if (r->empty()) return ex.fail("that area is empty"), RES_ERR;
  if (r->readsWorld || r->chunksOnly) {  // (what blocks are where: the cells it holds now)
    Reader& rd = ex.reader();
    if (r->volume() > 4000000) return ex.fail("that area is too big to keep as cells (4,000,000 at most)"), RES_ERR;
    std::vector<ivec3> cells;
    for (int y = r->lo.y; y <= r->hi.y; y++)
      for (int z = r->lo.z; z <= r->hi.z; z++)
        for (int x = r->lo.x; x <= r->hi.x; x++)
          if (r->contains(ivec3(x, y, z), &rd)) cells.push_back(ivec3(x, y, z));
    if (cells.empty()) return ex.fail("there is nothing in that area to keep"), RES_ERR;
    r = cellsRegion(cells);
  }
  if (regionJson(r).isNull()) return ex.fail("that area cannot be kept (too many cells?)"), RES_ERR;
  Zone z;
  if (it != ex.host.zones.end()) z = it->second;
  z.name = name;
  z.area = r;
  if (parent) {
    z.parent = nameWord(ex, parent);
    if (z.parent == name) return ex.fail("a zone cannot be part of itself"), RES_ERR;
    if (!ex.host.zones.count(z.parent)) return ex.fail("no zone is called `" + z.parent + "` (make it first)"), RES_ERR;
  }
  if (about && !ex.text(about, z.about)) return RES_ERR;
  bool had = it != ex.host.zones.end();
  ex.host.zones[name] = z;
  ivec3 d = r->hi - r->lo + ivec3(1, 1, 1);
  ex.out(std::string(had ? "Changed" : "Made") + " zone " + name + ": " + std::to_string(d.x) + " x " + std::to_string(d.y) +
             " x " + std::to_string(d.z) + " from " + fmtPos(r->lo) + (z.parent.empty() ? "" : ", part of " + z.parent),
         1);
  eventLog("zone", (had ? "zone changed: " : "zone made: ") + name);
  return RES_OK;
}

void zoneTree(Exec& ex, const std::string& parent, int depth, std::set<std::string>& shown) {
  for (auto& e : ex.host.zones) {
    if (e.second.parent != parent || shown.count(e.first)) continue;
    shown.insert(e.first);
    const Region& r = *e.second.area;
    ivec3 d = r.hi - r.lo + ivec3(1, 1, 1);
    ex.out(std::string((size_t)(2 + depth * 2), ' ') + e.first + ": " + std::to_string(d.x) + " x " + std::to_string(d.y) + " x " +
               std::to_string(d.z) + " from " + fmtPos(r.lo) + (e.second.about.empty() ? "" : " - " + e.second.about),
           0);
    if (depth < 16) zoneTree(ex, e.first, depth + 1, shown);
  }
}

int runZones(Exec& ex, const Stmt&) {
  if (ex.host.zones.empty()) {
    ex.out("No zones yet (zone castle is selection; zone tower is ... part of castle)", 0);
    return RES_OK;
  }
  ex.out("Zones:", 0);
  std::set<std::string> shown;
  zoneTree(ex, "", 0, shown);
  for (auto& e : ex.host.zones)  // (whose parent is gone)
    if (!shown.count(e.first)) {
      ex.out("  " + e.first + " (part of " + e.second.parent + ", which is gone)", 0);
    }
  return RES_OK;
}

int runUnzone(Exec& ex, const Stmt& st) {
  std::string name = nameWord(ex, st.object);
  if (name == "all" || name == "everything") {
    size_t n = ex.host.zones.size();
    ex.host.zones.clear();
    ex.out("Forgot " + plural((int64_t)n, "zone", "zones"), 1);
    return RES_OK;
  }
  if (!ex.host.zones.erase(name)) return ex.fail("no zone is called `" + name + "`"), RES_ERR;
  ex.out("Forgot zone " + name, 1);
  return RES_OK;
}

int runMark(Exec& ex, const Stmt& st) {
  std::string name = nameWord(ex, st.object);
  if (name.empty()) return ex.fail("mark <name> at <place> (mark gate at there)"), RES_ERR;
  Anchor a = ex.here();
  if (NodeP p = ex.ph("at"))
    if (!ex.pos1(p, a)) return RES_ERR;
  WorldMark m;
  auto it = ex.host.marks.find(name);
  if (it != ex.host.marks.end()) m = it->second;
  m.name = name;
  m.cell = a.cell;
  if (NodeP ab = ex.ph("about"))
    if (!ex.text(ab, m.about)) return RES_ERR;
  ex.host.marks[name] = m;
  ex.out("Marked " + name + " at " + fmtPos(m.cell), 1);
  return RES_OK;
}

int runMarks(Exec& ex, const Stmt&) {
  if (ex.host.marks.empty()) {
    ex.out("No marks yet (mark gate at there)", 0);
    return RES_OK;
  }
  ex.out("Marks:", 0);
  Anchor h = ex.here();
  for (auto& e : ex.host.marks) {
    vec3 d = fv(e.second.cell - h.cell);
    ex.out("  " + e.first + ": " + fmtPos(e.second.cell) + " (" + num1(length(d)) + " blocks away)" +
               (e.second.about.empty() ? "" : " - " + e.second.about),
           0);
  }
  return RES_OK;
}

int runUnmark(Exec& ex, const Stmt& st) {
  std::string name = nameWord(ex, st.object);
  if (name == "all" || name == "everything") {
    size_t n = ex.host.marks.size();
    ex.host.marks.clear();
    ex.out("Forgot " + plural((int64_t)n, "mark", "marks"), 1);
    return RES_OK;
  }
  if (!ex.host.marks.erase(name)) return ex.fail("no mark is called `" + name + "`"), RES_ERR;
  ex.out("Forgot mark " + name, 1);
  return RES_OK;
}

// ------------------------------------------------------------------ whenever
int runWhenever(Exec& ex, const Stmt& st) {
  NodeP g = ex.ph("do");
  if (!st.object || !g || !g->script) return ex.fail("whenever <what happens> { commands } (whenever someone steps on water { fill $block with ice })"), RES_ERR;
  auto k = std::make_shared<Hook>();
  std::string err;
  if (!readWhen(ex.host, *k, st.object->s, err)) return ex.fail(err), RES_ERR;
  if (const Diag* d = g->script->firstError()) return ex.fail("its commands: " + d->msg), RES_ERR;
  // what it said, without "named x" (kept apart)
  std::string when = strTrim(st.object->s);
  {
    std::vector<Word> w = splitWords(when);
    if (w.size() >= 2 && (w[w.size() - 2].w == "named" || w[w.size() - 2].w == "called")) when = strTrim(when.substr(0, w[w.size() - 2].a));
  }
  k->when = when;
  k->body = strTrim(g->s);
  if (k->body.size() >= 2 && k->body.front() == '{' && k->body.back() == '}') k->body = strTrim(k->body.substr(1, k->body.size() - 2));
  PlayerInfo me;  // (its owner: who "i" and "me" are; the host's are kept with no name, so they stay theirs)
  if (!ex.ctx().hasSelf && ex.runner(me) && me.id != 0) k->owner = me.name;
  // its blocks, areas and condition work out now (a zone's name spelt wrong says so here, not later)
  std::vector<PlayerInfo> ps = ex.env.players();
  int owner = ownerId(ps, k->owner);
  bool ok = withExec(ex.host, owner, owner, [&](Exec& e2) {
    FilterP f;
    RegionP r;
    bool b;
    double s;
    switch (k->ev) {
      case EV_ENTER: case EV_LEAVE: if (!e2.area(k->what, r)) return false; break;
      case EV_EVERY: if (!e2.seconds(k->what, s)) return false; if (s < 0.05) return e2.fail("every 0.05 s at the least"), false; break;
      case EV_COND: if (!e2.cond(k->what, b)) return false; break;
      default: if (k->what && !e2.filter(k->what, f)) return false;
    }
    if (k->in && !e2.area(k->in, r)) return false;
    return true;
  }, &err);
  if (!ok) return ex.fail(err), RES_ERR;
  bool replaced = false;
  if (k->name.empty()) k->name = std::to_string(ex.host.nextHook++);
  else
    for (auto& h : ex.host.hooks)
      if (h->name == k->name) {
        h = k;
        replaced = true;
      }
  if (!replaced) ex.host.hooks.push_back(k);
  if (k->ev == EV_EVERY) {
    double s = 1;
    withExec(ex.host, owner, owner, [&](Exec& e2) { return e2.seconds(k->what, s); });
    k->nextAt = ex.env.now() + s;
  }
  if (ex.host.hooks.size() > 512) {
    ex.host.hooks.erase(ex.host.hooks.begin());
    ex.out("(512 behaviours at most: the oldest one is gone)", 3);
  }
  static const char* kWhat[] = {"steps on", "goes into", "comes out of", "sees", "looks at", "breaks", "places", "says", "joins", "quits", "every", "becomes true"};
  ex.out(std::string(replaced ? "Changed" : "Made") + " behaviour " + k->name + " (" + kWhat[k->ev] +
             "): it runs by itself from now on (behaviours lists them, unhook " + k->name + " stops it)",
         1);
  eventLog("behaviour", "behaviour " + k->name + " made: " + hookLine(*k));
  return RES_OK;
}

int runBehaviours(Exec& ex, const Stmt&) {
  if (ex.host.hooks.empty()) {
    ex.out("No behaviours yet (whenever someone steps on water { fill $block with ice })", 0);
    return RES_OK;
  }
  ex.out("Behaviours:", 0);
  for (auto& k : ex.host.hooks) {
    std::string b = k->body;
    for (char& c : b)
      if (c == '\n') c = ' ';
    if (b.size() > 80) b = b.substr(0, 77) + "...";
    ex.out("  " + k->name + ": whenever " + k->when + " { " + b + " }" + (k->enabled ? "" : " (stopped)") +
               (k->runs ? " - ran " + plural((int64_t)k->runs, "time", "times") : std::string()) +
               (k->owner.empty() ? "" : " (" + k->owner + "'s)"),
           0);
  }
  return RES_OK;
}

int runUnhook(Exec& ex, const Stmt& st) {
  std::string name;
  if (!st.object || !ex.text(st.object, name)) return ex.fail("unhook <name or number> (or all)"), RES_ERR;
  name = normName(name);
  auto& hs = ex.host.hooks;
  if (name == "all" || name == "everything") {
    size_t n = hs.size();
    hs.clear();
    ex.out("Stopped " + plural((int64_t)n, "behaviour", "behaviours"), 1);
    return RES_OK;
  }
  for (size_t i = 0; i < hs.size(); i++)
    if (normName(hs[i]->name) == name) {
      hs.erase(hs.begin() + (long)i);
      ex.out("Stopped behaviour " + name, 1);
      return RES_OK;
    }
  return ex.fail("no behaviour is called `" + name + "` (behaviours lists them)"), RES_ERR;
}

int runThereDistance(Exec& ex, const Stmt& st) {
  if (!st.object) {
    ex.out("there, looking at the sky: " + num1(ex.session().thereDistance) + " blocks away (there distance 30 changes it)", 0);
    return RES_OK;
  }
  double d;
  if (!ex.blocks(st.object, d)) return RES_ERR;
  if (d < 1 || d > 512) return ex.fail("1 to 512 blocks"), RES_ERR;
  ex.session().thereDistance = d;
  ex.out("there, looking at the sky: " + num1(d) + " blocks away", 1);
  return RES_OK;
}

// ------------------------------------------------------------------ lua
int runLua(Exec& ex, const Stmt& st) {
  std::string code = st.object ? st.object->s : std::string();  // (as written: $ is Lua's own)
  if (code.size() >= 2 && code.front() == '{' && code.back() == '}') code = code.substr(1, code.size() - 2);
  if (ex.ctx().hasSelf) return ex.fail("lua runs from the host's chat, a mod or the AI, not from command blocks"), RES_ERR;
  if (ex.ctx().player > 0) return ex.fail("only the host runs Lua"), RES_ERR;
  if (!g_luaCommand) return ex.fail("Lua is not running here"), RES_ERR;
  std::string out;
  bool ok = g_luaCommand(code, out);
  while (!out.empty() && out.back() == '\n') out.pop_back();
  if (!ok) return ex.fail("lua: " + out), RES_ERR;
  for (auto& line : strSplit(out, '\n')) ex.out(line, 0);
  if (out.empty()) ex.out("(Lua ran)", 1);
  return RES_OK;
}

// ------------------------------------------------------------------ looking closely: shape, slice, map, scan
// letters for kinds of block, the most common first ('.' air)
struct Letters {
  std::map<uint32_t, char> of;
  std::vector<std::pair<char, uint32_t>> legend;
  void make(const std::map<uint32_t, int64_t>& counts) {
    std::vector<std::pair<int64_t, uint32_t>> v;
    for (auto& e : counts)
      if (e.first) v.push_back({e.second, e.first});
    std::sort(v.begin(), v.end(), [](const std::pair<int64_t, uint32_t>& a, const std::pair<int64_t, uint32_t>& b) { return a.first > b.first; });
    static const char kAll[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (size_t i = 0; i < v.size(); i++) {
      char c = i < sizeof(kAll) - 1 ? kAll[i] : '?';
      of[v[i].second] = c;
      if (c != '?') legend.push_back({c, v[i].second});
    }
  }
  char at(uint32_t s) const {
    if (!s) return '.';
    auto it = of.find(s);
    return it == of.end() ? '?' : it->second;
  }
  void tell(Exec& ex) const {
    std::string line;
    for (auto& l : legend) {
      std::string one = std::string(1, l.first) + " " + stateWords(ex.reg, l.second);
      if (line.size() + one.size() > 100) {
        ex.out("  " + line, 0);
        line.clear();
      }
      line += (line.empty() ? "" : ", ") + one;
    }
    if (!line.empty()) ex.out("  " + line, 0);
  }
};

// what shape, scan, slice and map look at: an area, or blocks in one (stone in zone castle)
bool targetOf(Exec& ex, RegionP& area, FilterP& f) {
  f = nullptr;
  NodeP n = ex.ph("of");
  if (!n) return ex.fail("of what? (an area: zone castle, selection, around me radius 10; or blocks in one: stone in selection)"), false;
  return ex.target(n, area, &f);
}

// reads every cell of an area that is in it (and matches f): false when too big or not loaded (it says why)
bool readArea(Exec& ex, const RegionP& r, const FilterP& f, int64_t maxVol, Grid& g, std::map<uint32_t, int64_t>& counts) {
  if (r->empty()) return ex.fail("that area is empty"), false;
  if (r->volume() > maxVol) return ex.fail("that area holds " + fmtCount(r->volume()) + " cells: " + fmtCount(maxVol) + " at most here (a smaller part, or scan)"), false;
  Reader& rd = ex.reader();
  g.init(r->lo, r->hi);
  for (int y = r->lo.y; y <= r->hi.y; y++)
    for (int z = r->lo.z; z <= r->hi.z; z++)
      for (int x = r->lo.x; x <= r->hi.x; x++) {
        ivec3 p(x, y, z);
        if (!r->contains(p, &rd)) continue;
        uint32_t s = rd.get(p);
        if (f && (!s || !f->matches(ex.reg, s))) continue;
        g.at(p) = s;
        counts[s]++;
      }
  if (rd.missing) return ex.fail("part of that area is not loaded yet (go closer, or try again)"), false;
  return true;
}

// the solid part of a block that does not fill its cell, in sixteenths: "x 0-16, y 0-8, z 0-16"
std::string partOf(Registry& reg, uint32_t s) {
  const BlockState& b = reg.state(s);
  if (b.cover == 63) return std::string();
  float lo[3] = {16, 16, 16}, hi[3] = {0, 0, 0};
  bool any = false;
  for (int i = 0; i < b.n; i++) {
    const LayerShape& sh = reg.shapeOf(b.l[i]);
    for (auto& bx : sh.boxes)
      for (int a = 0; a < 3; a++) {
        lo[a] = std::min(lo[a], bx.a[a]);
        hi[a] = std::max(hi[a], bx.b[a]);
        any = true;
      }
    for (auto& p : sh.polys)
      for (int v = 0; v < p.n; v++)
        for (int a = 0; a < 3; a++) {
          lo[a] = std::min(lo[a], p.v[v][a]);
          hi[a] = std::max(hi[a], p.v[v][a]);
          any = true;
        }
  }
  if (!any) return " (nothing solid)";
  int boxes = 0, polys = 0;
  for (int i = 0; i < b.n; i++) {
    boxes += (int)reg.shapeOf(b.l[i]).boxes.size();
    polys += (int)reg.shapeOf(b.l[i]).polys.size();
  }
  auto r = [](float v) { return num1(std::round(v * 10) / 10); };
  return " (part of its cell, in 16ths: x " + r(lo[0]) + "-" + r(hi[0]) + ", y " + r(lo[1]) + "-" + r(hi[1]) + ", z " + r(lo[2]) +
         "-" + r(hi[2]) + "; " + plural(boxes, "box", "boxes") + (polys ? " + " + plural(polys, "slanted face", "slanted faces") : "") + ")";
}

int runShape(Exec& ex, const Stmt& st) {
  (void)st;
  RegionP area;
  FilterP f;
  if (!targetOf(ex, area, f)) return RES_ERR;
  Grid g;
  std::map<uint32_t, int64_t> counts;
  if (!readArea(ex, area, f, 4000000, g, counts)) return RES_ERR;
  int64_t total = 0;
  ivec3 lo(INT32_MAX, INT32_MAX, INT32_MAX), hi(INT32_MIN, INT32_MIN, INT32_MIN);
  for (int y = g.lo.y; y <= g.hi.y; y++)
    for (int z = g.lo.z; z <= g.hi.z; z++)
      for (int x = g.lo.x; x <= g.hi.x; x++)
        if (g.c[g.ix(ivec3(x, y, z))]) {
          total++;
          lo = imin(lo, ivec3(x, y, z));
          hi = imax(hi, ivec3(x, y, z));
        }
  if (!total) {
    ex.out("Nothing there (only air)", 0);
    return RES_OK;
  }
  ivec3 d = hi - lo + ivec3(1, 1, 1);
  ex.out("Shape: " + plural(total, "block", "blocks") + " from " + fmtPos(lo) + " to " + fmtPos(hi) + " (" + std::to_string(d.x) +
             " wide (x), " + std::to_string(d.y) + " high (y), " + std::to_string(d.z) + " deep (z); " +
             num1(100.0 * (double)total / ((double)d.x * d.y * d.z)) + "% of that box)",
         0);
  // each kind as boxes: grown along x, then z, then y (every cell in exactly one box)
  std::vector<std::pair<int64_t, uint32_t>> kinds;
  for (auto& e : counts)
    if (e.first) kinds.push_back({e.second, e.first});
  std::sort(kinds.begin(), kinds.end(), [](const std::pair<int64_t, uint32_t>& a, const std::pair<int64_t, uint32_t>& b) { return a.first > b.first; });
  std::vector<uint8_t> used(g.c.size(), 0);
  int lines = 0;
  for (size_t ki = 0; ki < kinds.size(); ki++) {
    uint32_t s = kinds[ki].second;
    if (ki >= 24) {
      ex.out("  ... and " + plural((int64_t)(kinds.size() - ki), "more kind", "more kinds"), 0);
      break;
    }
    std::vector<std::string> boxes;
    int64_t nb = 0;
    for (int y = g.lo.y; y <= g.hi.y; y++)
      for (int z = g.lo.z; z <= g.hi.z; z++)
        for (int x = g.lo.x; x <= g.hi.x; x++) {
          ivec3 p(x, y, z);
          size_t i0 = g.ix(p);
          if (used[i0] || g.c[i0] != s) continue;
          auto free = [&](ivec3 q) { return g.in(q) && !used[g.ix(q)] && g.c[g.ix(q)] == s; };
          int x1 = x;
          while (free(ivec3(x1 + 1, y, z))) x1++;
          int z1 = z;
          for (;;) {
            bool ok = true;
            for (int xx = x; xx <= x1 && ok; xx++) ok = free(ivec3(xx, y, z1 + 1));
            if (!ok) break;
            z1++;
          }
          int y1 = y;
          for (;;) {
            bool ok = true;
            for (int zz = z; zz <= z1 && ok; zz++)
              for (int xx = x; xx <= x1 && ok; xx++) ok = free(ivec3(xx, y1 + 1, zz));
            if (!ok) break;
            y1++;
          }
          for (int yy = y; yy <= y1; yy++)
            for (int zz = z; zz <= z1; zz++)
              for (int xx = x; xx <= x1; xx++) used[g.ix(ivec3(xx, yy, zz))] = 1;
          nb++;
          if (boxes.size() < 16)
            boxes.push_back(x == x1 && y == y1 && z == z1 ? fmtPos(p) : "from " + fmtPos(p) + " to " + fmtPos(ivec3(x1, y1, z1)));
        }
    std::string line = "  " + stateWords(ex.reg, s) + partOf(ex.reg, s) + ": " + plural(kinds[ki].first, "block", "blocks") + " in " +
                       plural(nb, "box", "boxes") + ": ";
    for (size_t i = 0; i < boxes.size(); i++) line += (i ? "; " : "") + boxes[i];
    if (nb > (int64_t)boxes.size()) line += "; ... " + plural(nb - (int64_t)boxes.size(), "more", "more");
    ex.out(line, 0);
    if (++lines > 60) break;
  }
  return RES_OK;
}

int runScan(Exec& ex, const Stmt& st) {
  (void)st;
  RegionP area;
  FilterP f;
  if (!targetOf(ex, area, f)) return RES_ERR;
  if (area->empty()) return ex.fail("that area is empty"), RES_ERR;
  if (area->volume() > 64000000) return ex.fail("64,000,000 cells at most"), RES_ERR;
  Reader& rd = ex.reader();
  struct K {
    int64_t n = 0;
    ivec3 lo{INT32_MAX, INT32_MAX, INT32_MAX}, hi{INT32_MIN, INT32_MIN, INT32_MIN};
    int64_t sy = 0;
  };
  std::map<uint32_t, K> ks;
  int64_t cells = 0;
  for (int y = area->lo.y; y <= area->hi.y; y++)
    for (int z = area->lo.z; z <= area->hi.z; z++)
      for (int x = area->lo.x; x <= area->hi.x; x++) {
        ivec3 p(x, y, z);
        if (!area->contains(p, &rd)) continue;
        cells++;
        uint32_t s = rd.get(p);
        if (!s || (f && !f->matches(ex.reg, s))) continue;
        K& k = ks[s];
        k.n++;
        k.lo = imin(k.lo, p);
        k.hi = imax(k.hi, p);
        k.sy += y;
      }
  if (rd.missing) return ex.fail("part of that area is not loaded yet (go closer, or try again)"), RES_ERR;
  int64_t total = 0;
  std::vector<std::pair<int64_t, uint32_t>> v;
  for (auto& e : ks) {
    total += e.second.n;
    v.push_back({e.second.n, e.first});
  }
  std::sort(v.begin(), v.end(), [](const std::pair<int64_t, uint32_t>& a, const std::pair<int64_t, uint32_t>& b) { return a.first > b.first; });
  ex.out("Scan of " + plural(cells, "cell", "cells") + " from " + fmtPos(area->lo) + " to " + fmtPos(area->hi) + ": " +
             plural(total, "block", "blocks") + ", " + plural((int64_t)v.size(), "kind", "kinds"),
         0);
  for (size_t i = 0; i < v.size() && i < 40; i++) {
    K& k = ks[v[i].second];
    ex.out("  " + stateWords(ex.reg, v[i].second) + ": " + fmtCount(k.n) + " (" + num1(100.0 * (double)k.n / (double)std::max<int64_t>(1, cells)) +
               "%), from " + fmtPos(k.lo) + " to " + fmtPos(k.hi) + ", mean height " + num1((double)k.sy / (double)k.n),
           0);
  }
  if (v.size() > 40) ex.out("  ... and " + plural((int64_t)v.size() - 40, "more kind", "more kinds"), 0);
  return RES_OK;
}

int runSlice(Exec& ex, const Stmt& st) {
  (void)st;
  RegionP area;
  FilterP f;
  if (!targetOf(ex, area, f)) return RES_ERR;
  int axis = 1;
  double at = 0;
  NodeP n;
  if ((n = ex.ph("at x"))) axis = 0;
  else if ((n = ex.ph("at z"))) axis = 2;
  else n = ex.ph("at y");
  if (n && !ex.num(n, at)) return RES_ERR;
  if (!n) at = (double)((area->lo.y + area->hi.y) / 2);
  int a0 = axis == 0 ? 2 : 0, a1 = axis == 1 ? 2 : 1;  // (columns, rows)
  ivec3 lo = area->lo, hi = area->hi;
  int v = (int)std::floor(at);
  if (v < lo[axis] || v > hi[axis]) return ex.fail("that area goes from " + std::to_string(lo[axis]) + " to " + std::to_string(hi[axis]) + " there"), RES_ERR;
  int cols = hi[a0] - lo[a0] + 1, rows = hi[a1] - lo[a1] + 1;
  if (cols > 128 || rows > 128) return ex.fail("a slice of 128 x 128 at most (this one is " + std::to_string(cols) + " x " + std::to_string(rows) + ")"), RES_ERR;
  Reader& rd = ex.reader();
  std::vector<uint32_t> cell((size_t)cols * rows, 0);
  std::map<uint32_t, int64_t> counts;
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      ivec3 p;
      p[axis] = v;
      p[a0] = lo[a0] + c;
      p[a1] = axis == 1 ? lo[a1] + r : hi[a1] - r;  // (up the page: north at a level, up on a wall)
      uint32_t s = area->contains(p, &rd) ? rd.get(p) : 0;
      if (s && f && !f->matches(ex.reg, s)) s = 0;
      cell[(size_t)r * cols + c] = s;
      counts[s]++;
    }
  if (rd.missing) return ex.fail("part of that area is not loaded yet"), RES_ERR;
  Letters L;
  L.make(counts);
  const char* an[3] = {"x", "y", "z"};
  ex.out(std::string("Slice at ") + an[axis] + " " + std::to_string(v) + ": columns " + an[a0] + " " + std::to_string(lo[a0]) + " to " +
             std::to_string(hi[a0]) + ", rows " + an[a1] + " " + (axis == 1 ? std::to_string(lo[a1]) + " (top) to " + std::to_string(hi[a1])
                                                                          : std::to_string(hi[a1]) + " (top) to " + std::to_string(lo[a1])) +
             " ('.' air)",
         0);
  for (int r = 0; r < rows; r++) {
    std::string line;
    for (int c = 0; c < cols; c++) line += L.at(cell[(size_t)r * cols + c]);
    ex.out("  " + line, 0);
  }
  L.tell(ex);
  return RES_OK;
}

int runMap(Exec& ex, const Stmt& st) {
  (void)st;
  RegionP area;
  FilterP f;
  if (!targetOf(ex, area, f)) return RES_ERR;
  ivec3 lo = area->lo, hi = area->hi;
  int cols = hi.x - lo.x + 1, rows = hi.z - lo.z + 1;
  if (cols > 128 || rows > 128) return ex.fail("a map of 128 x 128 at most (this one is " + std::to_string(cols) + " x " + std::to_string(rows) + ")"), RES_ERR;
  if (area->volume() > 16000000) return ex.fail("too tall a map (16,000,000 cells at most)"), RES_ERR;
  Reader& rd = ex.reader();
  std::vector<uint32_t> top((size_t)cols * rows, 0);
  std::vector<int> ht((size_t)cols * rows, INT32_MIN);
  std::map<uint32_t, int64_t> counts;
  int hmin = INT32_MAX, hmax = INT32_MIN;
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      for (int y = hi.y; y >= lo.y; y--) {
        ivec3 p(lo.x + c, y, lo.z + r);
        if (!area->contains(p, &rd)) continue;
        uint32_t s = rd.get(p);
        if (!s || (f && !f->matches(ex.reg, s))) continue;
        top[(size_t)r * cols + c] = s;
        ht[(size_t)r * cols + c] = y;
        hmin = std::min(hmin, y);
        hmax = std::max(hmax, y);
        break;
      }
      counts[top[(size_t)r * cols + c]]++;
    }
  if (rd.missing) return ex.fail("part of that area is not loaded yet"), RES_ERR;
  if (hmax == INT32_MIN) {
    ex.out("Nothing there (only air)", 0);
    return RES_OK;
  }
  Letters L;
  L.make(counts);
  ex.out("Map from above: columns x " + std::to_string(lo.x) + " to " + std::to_string(hi.x) + ", rows z " + std::to_string(lo.z) +
             " (north, top) to " + std::to_string(hi.z) + ". What is on top:",
         0);
  for (int r = 0; r < rows; r++) {
    std::string line;
    for (int c = 0; c < cols; c++) line += L.at(top[(size_t)r * cols + c]);
    ex.out("  " + line, 0);
  }
  L.tell(ex);
  static const char kH[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  int span = hmax - hmin;
  int step = std::max(1, (span + 61) / 62);
  ex.out("Heights (y " + std::to_string(hmin) + " is 0, each step " + plural(step, "block", "blocks") + " up, '.' nothing):", 0);
  for (int r = 0; r < rows; r++) {
    std::string line;
    for (int c = 0; c < cols; c++) {
      int y = ht[(size_t)r * cols + c];
      line += y == INT32_MIN ? '.' : kH[std::min(61, (y - hmin) / step)];
    }
    ex.out("  " + line, 0);
  }
  return RES_OK;
}

// ------------------------------------------------------------------ pictures
vec3 toSrgb(vec3 c) {
  return vec3(std::pow(std::max(0.0f, c.x), 1 / 2.2f), std::pow(std::max(0.0f, c.y), 1 / 2.2f), std::pow(std::max(0.0f, c.z), 1 / 2.2f));
}

vec3 blockColour(Registry& reg, uint32_t s, int face) {
  const BlockState& b = reg.state(s);
  int f = face == 2 ? 0 : face == 3 ? 2 : 1;
  vec3 c = reg.material(b.mat[0]).face[f];
  if (c.x + c.y + c.z < 1e-4f) c = b.albedo;
  if (c.x + c.y + c.z < 1e-4f) {
    uint32_t t = reg.tex(b.l[0].texA).colors[0];
    c = vec3((float)(t & 255) / 255.0f, (float)((t >> 8) & 255) / 255.0f, (float)((t >> 16) & 255) / 255.0f);
    return c;
  }
  return toSrgb(c);
}

void render(Exec& ex, Picture& pic) {
  size_t n = (size_t)pic.w * pic.h;
  pic.state.assign(n, 0);
  pic.cell.assign(n, ivec3(0, 0, 0));
  pic.depth.assign(n, 0);
  pic.face.assign(n, 0);
  pic.rgb.assign(n * 3, 0);
  pic.lit.assign(n, 0);
  pic.greyed = false;
  Reader& rd = ex.reader();
  float ty = std::tan(pic.fov * 0.5f * 3.14159265f / 180.0f), tx = ty * (float)pic.w / (float)pic.h;
  const float maxD = 512;
  for (int y = 0; y < pic.h; y++)
    for (int x = 0; x < pic.w; x++) {
      size_t i = (size_t)y * pic.w + x;
      float u = 2.0f * ((float)x + 0.5f) / (float)pic.w - 1.0f, v = 1.0f - 2.0f * ((float)y + 0.5f) / (float)pic.h;
      vec3 o = pic.eye, d;
      if (pic.ortho) {
        o = pic.eye + pic.right * (u * pic.fov * (float)pic.w * 0.5f) + pic.up * (v * pic.fov * (float)pic.h * 0.5f);
        d = pic.fwd;
      } else {
        d = normalize(pic.fwd + pic.right * (u * tx) + pic.up * (v * ty));
      }
      RayHit h = ex.world.raycast(o, d, maxD, true);
      vec3 c;
      if (h.hit) {
        uint32_t s = rd.get(h.cell);
        pic.state[i] = s;
        pic.cell[i] = h.cell;
        pic.depth[i] = std::max(0.01f, h.t);
        pic.face[i] = (uint8_t)h.face;
        c = s ? blockColour(ex.reg, s, h.face) : vec3(1, 0, 1);
        static const float shade[6] = {0.82f, 0.82f, 1.0f, 0.55f, 0.7f, 0.7f};
        c = c * shade[(unsigned)h.face % 6];
        float fog = std::min(1.0f, h.t / 400.0f);
        c = c * (1 - fog * fog * 0.6f) + vec3(0.78f, 0.86f, 0.94f) * (fog * fog * 0.6f);
      } else {
        float k = std::max(0.0f, d.y);
        c = vec3(0.78f, 0.86f, 0.94f) * (1 - k) + vec3(0.42f, 0.62f, 0.9f) * k;
      }
      for (int q = 0; q < 3; q++) pic.rgb[i * 3 + q] = (uint8_t)std::lround(std::min(1.0f, std::max(0.0f, c[q])) * 255.0f);
    }
  pic.base = pic.rgb;
}

std::string safeFile(const std::string& name) {
  std::string s;
  for (char c : name) s += std::isalnum((unsigned char)c) || c == '-' || c == '_' ? c : '_';
  return s.empty() ? "picture" : s;
}

void savePicture(Exec& ex, Picture& pic) {
  std::string dir = ex.env.dataDir();
  if (dir.empty()) return;
  dir = pathJoin(dir, "pictures");
  makeDirs(dir);
  std::string path = pathJoin(dir, safeFile(pic.name) + ".png");
  if (stbi_write_png(path.c_str(), pic.w, pic.h, 3, pic.rgb.data(), pic.w * 3)) pic.file = path;
}

std::string dirWords(vec3 f) {
  float pitch = std::asin(std::max(-1.0f, std::min(1.0f, f.y))) * 180.0f / 3.14159265f;
  std::string s;
  if (std::fabs(f.x) + std::fabs(f.z) > 1e-3f) {
    static const char* n[8] = {"north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"};
    float d = std::atan2(f.x, -f.z) * 180.0f / 3.14159265f;
    int k = (int)std::lround(d / 45.0f);
    s = n[((k % 8) + 8) % 8];
  }
  int p = (int)std::lround(pitch);
  if (p > 85) return "straight up";
  if (p < -85) return "straight down";
  if (p) s += ", " + std::to_string(std::abs(p)) + (p < 0 ? " degrees down" : " degrees up");
  return s;
}

// what most of a picture shows: "sky 31%, grass 25%..."
std::string contents(Exec& ex, const Picture& pic, size_t most = 10) {
  std::map<std::string, int64_t> by;
  for (size_t i = 0; i < pic.state.size(); i++) by[pic.state[i] ? stateWords(ex.reg, pic.state[i]) : "sky"]++;
  std::vector<std::pair<int64_t, std::string>> v;
  for (auto& e : by) v.push_back({e.second, e.first});
  std::sort(v.begin(), v.end(), [](const std::pair<int64_t, std::string>& a, const std::pair<int64_t, std::string>& b) { return a.first > b.first; });
  std::string s;
  double n = (double)std::max<size_t>(1, pic.state.size());
  for (size_t i = 0; i < v.size() && i < most; i++) s += (i ? ", " : "") + v[i].second + " " + num1(std::round(1000.0 * (double)v[i].first / n) / 10) + "%";
  if (v.size() > most) s += ", ...";
  return s;
}

// pixels that pass a test, coloured; where they are (groups of touching pixels, the biggest first)
void highlight(Exec& ex, Picture& pic, const std::function<bool(size_t)>& test, vec3 colour, const std::string& what) {
  size_t n = (size_t)pic.w * pic.h;
  std::vector<uint8_t> hit(n, 0);
  int64_t count = 0;
  for (size_t i = 0; i < n; i++)
    if (test(i)) {
      hit[i] = 1;
      count++;
    }
  if (!pic.greyed) {  // (the first highlight greys the rest, so what it colours stands out)
    for (size_t i = 0; i < n; i++) {
      if (hit[i]) continue;
      float g = (0.3f * pic.rgb[i * 3] + 0.59f * pic.rgb[i * 3 + 1] + 0.11f * pic.rgb[i * 3 + 2]) * 0.55f;
      for (int q = 0; q < 3; q++) pic.rgb[i * 3 + q] = (uint8_t)g;
    }
    pic.greyed = true;
  }
  for (size_t i = 0; i < n; i++)
    if (hit[i]) {
      pic.lit[i] = 1;
      for (int q = 0; q < 3; q++)
        pic.rgb[i * 3 + q] = (uint8_t)std::lround(std::min(255.0f, colour[q] * 255.0f * 0.8f + (float)pic.base[i * 3 + q] * 0.2f));
    }
  savePicture(ex, pic);
  if (!count) {
    ex.out("No pixel of picture " + pic.name + " shows " + what, 0);
    return;
  }
  ex.out("Picture " + pic.name + ": " + what + " in " + plural(count, "pixel", "pixels") + " (" +
             num1(std::round(1000.0 * (double)count / (double)n) / 10) + "% of it), coloured" + (pic.file.empty() ? "" : " (" + pic.file + ")"),
         0);
  // groups of touching pixels
  std::vector<int> group(n, -1);
  struct G {
    int64_t n = 0;
    int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    double sx = 0, sy = 0;
    float near = 1e30f;
    ivec3 nearCell{0, 0, 0};
    std::set<ivec3, bool (*)(const ivec3&, const ivec3&)>* cells = nullptr;
    int64_t distinct = 0;
  };
  std::vector<G> gs;
  std::vector<size_t> stack;
  for (size_t i = 0; i < n; i++) {
    if (!hit[i] || group[i] >= 0) continue;
    int id = (int)gs.size();
    gs.push_back(G());
    G& g = gs.back();
    std::unordered_set<ivec3, IVec3Hash> cells;
    stack.push_back(i);
    group[i] = id;
    while (!stack.empty()) {
      size_t j = stack.back();
      stack.pop_back();
      int x = (int)(j % (size_t)pic.w), y = (int)(j / (size_t)pic.w);
      g.n++;
      g.x0 = std::min(g.x0, x);
      g.x1 = std::max(g.x1, x);
      g.y0 = std::min(g.y0, y);
      g.y1 = std::max(g.y1, y);
      g.sx += x;
      g.sy += y;
      if (pic.state[j]) {
        cells.insert(pic.cell[j]);
        if (pic.depth[j] < g.near) {
          g.near = pic.depth[j];
          g.nearCell = pic.cell[j];
        }
      }
      const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
      for (int q = 0; q < 4; q++) {
        int xx = x + dx[q], yy = y + dy[q];
        if (xx < 0 || yy < 0 || xx >= pic.w || yy >= pic.h) continue;
        size_t k = (size_t)yy * pic.w + xx;
        if (hit[k] && group[k] < 0) {
          group[k] = id;
          stack.push_back(k);
        }
      }
    }
    gs.back().distinct = (int64_t)cells.size();
  }
  std::vector<size_t> order(gs.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = i;
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return gs[a].n > gs[b].n; });
  ex.out("  " + plural((int64_t)gs.size(), "patch", "patches") + " (pixel x from the left, y from the top):", 0);
  for (size_t k = 0; k < order.size() && k < 8; k++) {
    G& g = gs[order[k]];
    std::string s = "  " + std::to_string(k + 1) + ". " + plural(g.n, "pixel", "pixels") + ", x " + std::to_string(g.x0) + "-" +
                    std::to_string(g.x1) + ", y " + std::to_string(g.y0) + "-" + std::to_string(g.y1) + ", middle " +
                    std::to_string((int)std::lround(g.sx / (double)g.n)) + " " + std::to_string((int)std::lround(g.sy / (double)g.n));
    if (g.near < 1e29f)
      s += "; " + plural(g.distinct, "block", "blocks") + ", the nearest at " + fmtPos(g.nearCell) + " (" + num1(std::round(g.near * 10) / 10) + " away)";
    ex.out(s, 0);
  }
  if (gs.size() > 8) ex.out("  ... and " + plural((int64_t)gs.size() - 8, "smaller patch", "smaller patches"), 0);
}

// by its name or number ("": the last one taken)
std::shared_ptr<Picture> pictureNamed(Exec& ex, const std::string& name) {
  auto& ps = ex.host.pictures;
  std::string key = name.empty() ? " last" : normName(name);
  auto it = ps.find(key);
  if (it == ps.end() && !name.empty()) it = ps.find("picture " + key);
  return it == ps.end() ? nullptr : it->second;
}

int runPicture(Exec& ex, const Stmt& st) {
  auto pic = std::make_shared<Picture>();
  std::string name;
  if (NodeP nm = ex.ph("named")) {
    if (!ex.text(nm, name)) return RES_ERR;
    name = normName(name);
  }
  if (name.empty()) name = "picture " + std::to_string(ex.host.nextPicture++);
  pic->name = name;
  int w = 160, h = 90;
  if (NodeP sz = ex.ph("size")) {
    double d[3];
    int cnt = 0;
    if (!ex.size(sz, d, cnt)) return RES_ERR;
    w = (int)d[0];
    h = cnt > 1 ? (int)d[1] : (int)std::lround(d[0] * 9.0 / 16.0);
  }
  if (w < 8 || h < 8 || w > 640 || h > 480) return ex.fail("pictures are 8 x 8 to 640 x 480 pixels"), RES_ERR;
  double fov = 70;
  if (NodeP fv = ex.ph("fov"))
    if (!ex.num(fv, fov)) return RES_ERR;
  if (fov < 5 || fov > 150) return ex.fail("a field of view of 5 to 150 degrees"), RES_ERR;
  Cam c;
  PlayerInfo me;
  bool hasMe = ex.runner(me);
  c.eye = hasMe ? me.eye : cellMid(ex.here().cell) + vec3(0, 2, 0);
  c.fwd = hasMe ? me.look : vec3(0, -0.3f, -1);
  bool above = ex.flag("from above");
  RegionP of;
  if (NodeP o = ex.ph("of"))
    if (!ex.area(o, of)) return RES_ERR;
  if (NodeP fr = ex.ph("from")) {
    Anchor a;
    if (!ex.pos1(fr, a)) return RES_ERR;
    c.eye = a.hasExact ? a.exact + vec3(0, hasMe ? me.eye.y - me.feet.y : 5.0f, 0) : cellMid(a.cell);
  }
  if (NodeP lk = ex.ph("looking")) {
    ivec3 d;
    if (!ex.dir(lk, d)) return RES_ERR;
    c.fwd = fv(d);
  }
  if (NodeP at = ex.ph("at")) {
    Anchor a;
    if (!ex.pos1(at, a)) return RES_ERR;
    vec3 t = fv(a.lo + a.hi + ivec3(1, 1, 1)) * 0.5f;
    if (length(t - c.eye) < 0.01f) return ex.fail("that is where the picture is taken from"), RES_ERR;
    c.fwd = t - c.eye;
  }
  pic->fov = (float)fov;
  if (above) {  // straight down, every pixel the same size (a map; north up)
    RegionP r = of;
    if (!r) {
      Anchor hh = ex.here();
      r = boxRegion(hh.cell - ivec3(32, 32, 32), hh.cell + ivec3(32, 32, 32));
    }
    int nx = r->hi.x - r->lo.x + 1, nz = r->hi.z - r->lo.z + 1;
    if (!ex.ph("size")) {
      float k = std::min(1.0f, 320.0f / (float)std::max(nx, nz));
      w = std::max(8, (int)std::lround(nx * std::max(k, 1.0f / 8)));
      h = std::max(8, (int)std::lround(nz * std::max(k, 1.0f / 8)));
      if (std::max(nx, nz) <= 64) {  // (small: 4 pixels a block)
        w = nx * 4;
        h = nz * 4;
      }
    }
    pic->ortho = true;
    pic->fov = std::max((float)nx / (float)w, (float)nz / (float)h);  // (voxels a pixel)
    c.eye = vec3((float)(r->lo.x + r->hi.x + 1) * 0.5f, (float)r->hi.y + 2.0f, (float)(r->lo.z + r->hi.z + 1) * 0.5f);
    c.fwd = vec3(0, -1, 0);
    c.right = vec3(1, 0, 0);
    c.up = vec3(0, 0, -1);
  } else {
    if (of) {  // the whole area in view, seen from where you look from (or from the south-east, above)
      vec3 mid = fv(of->lo + of->hi + ivec3(1, 1, 1)) * 0.5f;
      float rad = 0.5f * length(fv(of->hi - of->lo + ivec3(1, 1, 1)));
      vec3 d = ex.ph("at") || ex.ph("looking") ? normalize(c.fwd) : vec3(0, 0, 0);
      if (length(d) < 0.5f) {
        vec3 hz = hasMe ? vec3(me.look.x, 0, me.look.z) : vec3(-1, 0, -1);
        if (length(hz) < 1e-3f) hz = vec3(-1, 0, -1);
        hz = normalize(hz);
        d = normalize(hz * 0.85f + vec3(0, -0.5f, 0));
      }
      if (!ex.ph("from")) {
        float ty = std::tan((float)fov * 0.5f * 3.14159265f / 180.0f);
        c.eye = mid - d * (rad / ty * 1.05f + 1);
      }
      c.fwd = ex.ph("from") ? mid - c.eye : d;
    }
    basis(c);
  }
  pic->w = w;
  pic->h = h;
  pic->eye = c.eye;
  pic->fwd = c.fwd;
  pic->right = c.right;
  pic->up = c.up;
  render(ex, *pic);
  if (NodeP sh = ex.ph("showing")) {
    FilterP f;
    if (!ex.filter(sh, f)) return RES_ERR;
    savePicture(ex, *pic);
    ex.out("Took picture " + pic->name + " (" + std::to_string(w) + " x " + std::to_string(h) + ")", 0);
    Registry& reg = ex.reg;
    highlight(ex, *pic, [&](size_t i) { return pic->state[i] && f->matches(reg, pic->state[i]); }, vec3(1, 0.1f, 0.9f), f->describe(reg));
  } else {
    savePicture(ex, *pic);
    ex.out("Took picture " + pic->name + " (" + std::to_string(w) + " x " + std::to_string(h) + (pic->ortho ? ", from above, north up" : "") +
               ") from " + fmtPos(cellOf(c.eye)) + (pic->ortho ? std::string() : " looking " + dirWords(normalize(c.fwd))) +
               (pic->file.empty() ? std::string() : ", saved as " + pic->file),
           0);
  }
  ex.out("  It shows " + contents(ex, *pic), 0);
  float nd = 1e30f;
  size_t ni = 0;
  for (size_t i = 0; i < pic->depth.size(); i++)
    if (pic->state[i] && pic->depth[i] < nd) {
      nd = pic->depth[i];
      ni = i;
    }
  size_t mid = (size_t)(h / 2) * w + (size_t)(w / 2);
  if (pic->state[mid])
    ex.out("  In the middle: " + stateWords(ex.reg, pic->state[mid]) + " at " + fmtPos(pic->cell[mid]) + " (" + num1(std::round(pic->depth[mid] * 10) / 10) + " away)", 0);
  if (nd < 1e29f && !pic->ortho)
    ex.out("  Nearest: " + stateWords(ex.reg, pic->state[ni]) + " at " + fmtPos(pic->cell[ni]) + " (" + num1(std::round(nd * 10) / 10) + " away)", 0);
  ex.host.pictures[pic->name] = pic;
  ex.host.pictures[" last"] = pic;
  if (ex.host.pictures.size() > 33) {  // (the 32 newest are kept)
    std::string oldest;
    for (auto& e : ex.host.pictures)
      if (e.first != " last" && e.second != pic && (oldest.empty() || e.first < oldest)) oldest = e.first;
    if (!oldest.empty()) ex.host.pictures.erase(oldest);
  }
  eventLog("picture", "picture " + pic->name + " taken" + (pic->file.empty() ? std::string() : ": " + pic->file));
  return RES_OK;
}

// "highlight <what> [in picture <name>] [as <colour>]": what is sky, edges, nearer than 10, farther than 10, above y 5,
// below y 5, colour #rrggbb [within 40], zone castle, mark gate, or blocks (stone, red marble...)
int runHighlight(Exec& ex, const Stmt& st) {
  if (!st.object) return ex.fail("highlight <what> in picture <name> (highlight stone in picture 1 as red)"), RES_ERR;
  std::string src = st.object->s;
  std::vector<Word> w = splitWords(src);
  size_t n = w.size();
  vec3 colour(1, 0.1f, 0.9f);
  for (size_t q = n; q-- > 0;)  // as <colour>
    if (w[q].w == "as" && q + 1 < n) {
      ScriptP sc;
      bool all = false;
      std::string cs = span(src, w, q + 1, n);
      NodeP b = parseValue(ex.reg, "colour " + cs, K_BLOCK, &all, &sc);
      BlockP bv;
      if (b && all && ex.block(b, bv) && bv->colourOnly) {
        uint32_t prgb = ex.reg.paint(bv->paintA).rgb();
        colour = vec3((float)((prgb >> 16) & 255) / 255.0f, (float)((prgb >> 8) & 255) / 255.0f, (float)(prgb & 255) / 255.0f);
        n = q;
      } else {
        return ex.fail("`" + cs + "` is not a colour (red, #ff8000...)"), RES_ERR;
      }
      break;
    }
  std::string picName;
  for (size_t q = n; q-- > 0;)
    if ((w[q].w == "in" || w[q].w == "on" || w[q].w == "of") && q + 1 < n && w[q + 1].w == "picture") {
      picName = span(src, w, q + 2, n);
      n = q;
      break;
    }
  auto pic = pictureNamed(ex, picName);
  if (!pic) return ex.fail(picName.empty() ? "take a picture first (picture)" : "no picture is called `" + picName + "`"), RES_ERR;
  if (!n) return ex.fail("highlight what?"), RES_ERR;
  std::string what = span(src, w, 0, n), lw = lower(what);
  Picture& P = *pic;
  std::function<bool(size_t)> test;
  auto numAfter = [&](size_t k, double& v) {
    if (k >= n) return false;
    char* e = nullptr;
    v = std::strtod(w[k].w.c_str(), &e);
    return e && *e == 0;
  };
  double v = 0;
  if (lw == "sky" || lw == "the sky" || lw == "nothing") test = [&](size_t i) { return P.state[i] == 0; };
  else if (lw == "edges" || lw == "outlines" || lw == "edge" || lw == "outline")
    test = [&](size_t i) {
      int x = (int)(i % (size_t)P.w), y = (int)(i / (size_t)P.w);
      const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
      for (int q = 0; q < 4; q++) {
        int xx = x + dx[q], yy = y + dy[q];
        if (xx < 0 || yy < 0 || xx >= P.w || yy >= P.h) continue;
        size_t k = (size_t)yy * P.w + xx;
        if ((P.state[k] == 0) != (P.state[i] == 0)) return true;
        if (P.state[i] && P.state[k] && (P.state[k] != P.state[i] || std::fabs(P.depth[k] - P.depth[i]) > 0.08f * P.depth[i] + 0.5f)) {
          if (P.depth[i] <= P.depth[k]) return true;
        }
      }
      return false;
    };
  else if ((w[0].w == "nearer" || w[0].w == "closer") && n >= 3 && w[1].w == "than" && numAfter(2, v))
    test = [&P, v](size_t i) { return P.state[i] && P.depth[i] < v; };
  else if (w[0].w == "within" && n >= 2 && numAfter(1, v))
    test = [&P, v](size_t i) { return P.state[i] && P.depth[i] <= v; };
  else if (w[0].w == "farther" && n >= 3 && w[1].w == "than" && numAfter(2, v))
    test = [&P, v](size_t i) { return !P.state[i] || P.depth[i] > v; };
  else if ((w[0].w == "above" || w[0].w == "below") && n >= 3 && w[1].w == "y" && numAfter(2, v)) {
    bool up = w[0].w == "above";
    test = [&P, v, up](size_t i) { return P.state[i] && (up ? P.cell[i].y > v : P.cell[i].y < v); };
  } else if (w[0].w == "colour" || w[0].w == "color" || w[0].w == "pixels" || w[0].w == "like") {
    size_t k = 1;
    if (w[0].w == "pixels" && k < n && (w[k].w == "like" || w[k].w == "coloured" || w[k].w == "colored")) k++;
    double tol = 40;
    size_t e = n;
    for (size_t q = k; q + 1 < n; q++)
      if (w[q].w == "within" && numAfter(q + 1, tol)) {
        e = q;
        break;
      }
    ScriptP sc;
    bool all = false;
    std::string cs = span(src, w, k, e);
    NodeP b = parseValue(ex.reg, "colour " + cs, K_BLOCK, &all, &sc);
    BlockP bv;
    if (!b || !all || !ex.block(b, bv) || !bv->colourOnly) return ex.fail("`" + cs + "` is not a colour (#c03020, red...)"), RES_ERR;
    uint32_t rgb = ex.reg.paint(bv->paintA).rgb();
    int r0 = (rgb >> 16) & 255, g0 = (rgb >> 8) & 255, b0 = rgb & 255;
    test = [&P, r0, g0, b0, tol](size_t i) {
      int dr = P.base[i * 3] - r0, dg = P.base[i * 3 + 1] - g0, db = P.base[i * 3 + 2] - b0;
      return std::sqrt((double)(dr * dr + dg * dg + db * db)) <= tol;
    };
  } else if (w[0].w == "zone" && n >= 2) {
    std::string zn = normName(span(src, w, 1, n));
    auto it = ex.host.zones.find(zn);
    if (it == ex.host.zones.end()) return ex.fail("no zone is called `" + zn + "`"), RES_ERR;
    RegionP r = it->second.area;
    Reader& rd = ex.reader();
    test = [&P, r, &rd](size_t i) { return P.state[i] && r->contains(P.cell[i], &rd); };
  } else if (w[0].w == "mark" && n >= 2) {
    std::string mn = normName(span(src, w, 1, n));
    auto it = ex.host.marks.find(mn);
    if (it == ex.host.marks.end()) return ex.fail("no mark is called `" + mn + "`"), RES_ERR;
    ivec3 c = it->second.cell;
    test = [&P, c](size_t i) { return P.state[i] && P.cell[i] == c; };
  } else {
    ScriptP sc;
    bool all = false;
    NodeP fn = parseValue(ex.reg, what, K_FILTER, &all, &sc);
    FilterP f;
    if (!fn || !all) return ex.fail("`" + what + "`: highlight sky, edges, nearer than 10, farther than 10, above y 5, below y 5, colour #c03020 within 40, zone <name>, mark <name>, or blocks (stone, red marble...)"), RES_ERR;
    if (!ex.filter(fn, f)) return RES_ERR;
    Registry& reg = ex.reg;
    test = [&P, f, &reg](size_t i) { return P.state[i] && f->matches(reg, P.state[i]); };
  }
  highlight(ex, P, test, colour, what);
  return RES_OK;
}

int runReadPicture(Exec& ex, const Stmt& st) {
  std::string name;
  if (st.object && !ex.text(st.object, name)) return RES_ERR;
  if (lower(name).rfind("picture ", 0) == 0 && !ex.host.pictures.count(normName(name))) name = name.substr(8);
  auto pic = pictureNamed(ex, name);
  if (!pic) return ex.fail(name.empty() ? "take a picture first (picture)" : "no picture is called `" + name + "`"), RES_ERR;
  Picture& P = *pic;
  int cols = std::min(P.w, 96), rows = std::max(1, (int)std::lround((double)cols * P.h / P.w / 2.0));  // (letters are twice as tall)
  std::map<uint32_t, int64_t> counts;
  for (auto s : P.state) counts[s]++;
  Letters L;
  L.make(counts);
  ex.out("Picture " + P.name + " (" + std::to_string(P.w) + " x " + std::to_string(P.h) + ") as letters, " + std::to_string(cols) + " x " +
             std::to_string(rows) + " (' ' sky, '#' highlighted):",
         0);
  for (int r = 0; r < rows; r++) {
    std::string line;
    for (int c = 0; c < cols; c++) {
      int x = (int)(((double)c + 0.5) * P.w / cols), y = (int)(((double)r + 0.5) * P.h / rows);
      size_t i = (size_t)y * P.w + x;
      line += P.lit[i] ? '#' : P.state[i] ? L.at(P.state[i]) : ' ';
    }
    ex.out("  |" + line + "|", 0);
  }
  L.tell(ex);
  return RES_OK;
}

int runPixel(Exec& ex, const Stmt& st) {
  if (!st.object) return ex.fail("pixel <x> <y> [of picture <name>]"), RES_ERR;
  std::string src = st.object->s;
  std::vector<Word> w = splitWords(src);
  if (w.size() < 2) return ex.fail("pixel <x> <y> [of picture <name>] (x from the left, y from the top)"), RES_ERR;
  int x = std::atoi(w[0].w.c_str()), y = std::atoi(w[1].w.c_str());
  std::string name;
  if (w.size() > 3 && (w[2].w == "of" || w[2].w == "in") && w[3].w == "picture") name = span(src, w, 4, w.size());
  else if (w.size() > 2 && (w[2].w == "of" || w[2].w == "in")) name = span(src, w, 3, w.size());
  auto pic = pictureNamed(ex, name);
  if (!pic) return ex.fail(name.empty() ? "take a picture first (picture)" : "no picture is called `" + name + "`"), RES_ERR;
  Picture& P = *pic;
  if (x < 0 || y < 0 || x >= P.w || y >= P.h) return ex.fail("picture " + P.name + " is " + std::to_string(P.w) + " x " + std::to_string(P.h)), RES_ERR;
  size_t i = (size_t)y * P.w + x;
  char hex[16];
  std::snprintf(hex, sizeof hex, "#%02x%02x%02x", P.base[i * 3], P.base[i * 3 + 1], P.base[i * 3 + 2]);
  if (!P.state[i]) {
    ex.out("Pixel " + std::to_string(x) + " " + std::to_string(y) + " of " + P.name + ": sky (" + hex + ")", 0);
    return RES_OK;
  }
  static const char* faces[6] = {"east side", "west side", "top", "bottom", "south side", "north side"};
  ex.out("Pixel " + std::to_string(x) + " " + std::to_string(y) + " of " + P.name + ": " + stateWords(ex.reg, P.state[i]) + " at " +
             fmtPos(P.cell[i]) + ", its " + faces[P.face[i] % 6] + ", " + num1(std::round(P.depth[i] * 100) / 100) + " away (" + hex + ")" +
             (P.lit[i] ? ", highlighted" : ""),
         0);
  return RES_OK;
}

}  // namespace

void addWorldCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef& c) { out.push_back(c); };
  {
    CmdDef c;
    c.names = "zone|name area";
    c.group = "Info";
    c.help = "gives an area of any shape a name the world keeps (zones inside zones: part of), or tells about one";
    c.object = K_WORD;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.phrases = {P("is|are|=|covers|as", K_AREA, false, false, "area"), P("part of|inside zone|in zone", K_WORD, false, false, "zone"),
                 P("about|described as|note", K_TEXT, false, false, "what it is")};
    c.examples = {"zone castle is selection about the old castle", "zone tower is cylinder at 10 60 4 radius 4 height 20 part of castle",
                  "zone castle", "fill zone tower with glass"};
    c.more = "Use a zone wherever an area goes (zone castle), or a place (its middle: tp me to zone castle). Areas that "
             "depend on what is where (all ice within 20) keep the cells they hold when the zone is made. Saved with the world.";
    c.run = runZone;
    add(c);
  }
  {
    CmdDef c;
    c.names = "zones";
    c.group = "Info";
    c.help = "lists the zones, those inside others under them";
    c.examples = {"zones"};
    c.run = runZones;
    add(c);
  }
  {
    CmdDef c;
    c.names = "unzone|forget zone";
    c.group = "Info";
    c.help = "forgets a zone (or all)";
    c.object = K_WORD;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.examples = {"unzone castle", "unzone all"};
    c.run = runUnzone;
    add(c);
  }
  {
    CmdDef c;
    c.names = "mark|name place";
    c.group = "Info";
    c.help = "gives one place a name the world keeps (nothing shows it: mark gate is a place for commands)";
    c.object = K_WORD;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.phrases = {P("at|is|=", K_POS, false, true, "place"), P("about|note", K_TEXT, false, false, "what it is")};
    c.examples = {"mark gate at there", "mark well at 10 64 -3 about the village well", "tp me to mark gate"};
    c.run = runMark;
    add(c);
  }
  {
    CmdDef c;
    c.names = "marks";
    c.group = "Info";
    c.help = "lists the marks and how far each is";
    c.examples = {"marks"};
    c.run = runMarks;
    add(c);
  }
  {
    CmdDef c;
    c.names = "unmark|forget mark";
    c.group = "Info";
    c.help = "forgets a mark (or all)";
    c.object = K_WORD;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.examples = {"unmark gate"};
    c.run = runUnmark;
    add(c);
  }
  {
    CmdDef c;
    c.names = "whenever";
    c.group = "Scripting";
    c.help = "a behaviour the world runs by itself from now on, whenever something happens";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "what happens";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }")};
    c.examples = {"whenever i walk on water { place ice at $block }",
                  "whenever someone enters zone home { explode at zone home }",
                  "whenever i see stone { paint $blocks with red }",
                  "whenever someone breaks diamond ore in zone mine { tell $player not here }",
                  "whenever @bob says hello { say hi bob }", "whenever every 10 s { time add 1 hour } named clock",
                  "whenever time is night { say good night }"};
    c.more = "What happens: [who] steps on / walks on <blocks>, enters / leaves <area or zone>, sees <blocks> [within "
             "<n>], looks at <blocks>, breaks / places <blocks>, says <words>, joins, quits; or every <time>; or any "
             "condition (it runs each time it becomes true). Who: i or me (you), @name, someone (anyone: the same as "
             "nothing). After it: in <area> (only there), every <time> (how often sees and conditions look), named "
             "<name>. In its commands, me, here and there are the player who set it off, and $player, $block, $blocks "
             "(all it saw), $where (their feet) and $message (what they said) hold what happened. Behaviours are saved "
             "with the world: behaviours lists them, unhook stops one.";
    c.run = runWhenever;
    add(c);
  }
  {
    CmdDef c;
    c.names = "behaviours|behaviors|hooks";
    c.group = "Scripting";
    c.help = "lists the behaviours the world runs by itself (whenever)";
    c.examples = {"behaviours"};
    c.run = runBehaviours;
    add(c);
  }
  {
    CmdDef c;
    c.names = "unhook|forget behaviour|forget behavior";
    c.group = "Scripting";
    c.help = "stops a behaviour (by its name or number, or all)";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "name or number";
    c.examples = {"unhook 2", "unhook clock", "unhook all"};
    c.run = runUnhook;
    add(c);
  }
  {
    CmdDef c;
    c.names = "there distance|sky distance";
    c.group = "Player & world";
    c.help = "how far `there` is while you look at the sky (there 10 away is always 10 along your look)";
    c.object = K_NUM;
    c.objectHelp = "blocks";
    c.examples = {"there distance 30", "place stone at there 8 away"};
    c.run = runThereDistance;
    add(c);
  }
  {
    CmdDef c;
    c.names = "lua";
    c.group = "Scripting";
    c.help = "runs Lua in the mods' state, with all a mod can do (the host only)";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "Lua code";
    c.examples = {"lua print(game.time())", "lua for i = 1, 3 do game.run('place stone at 0 ' .. (60 + i) .. ' 0') end"};
    c.more = "What print() prints comes back. The functions mods have (game.*) are all there; see the modding guide.";
    c.run = runLua;
    add(c);
  }
  {
    CmdDef c;
    c.names = "shape of|geometry|exact shape";
    c.group = "Info";
    c.help = "the exact shape of what is in an area: each kind of block as boxes of cells, and parts of cells in 16ths";
    c.phrases = {P("of", K_TARGET, true, true, "area or blocks")};
    c.examples = {"shape of zone tower", "shape of stone in selection", "shape of connected from there"};
    c.run = runShape;
    add(c);
  }
  {
    CmdDef c;
    c.names = "scan|survey";
    c.group = "Info";
    c.help = "what kinds of block an area holds: how many, where each kind lies, how high";
    c.phrases = {P("of", K_TARGET, true, true, "area or blocks")};
    c.examples = {"scan around me radius 20", "scan zone castle", "scan stone in chunk"};
    c.run = runScan;
    add(c);
  }
  {
    CmdDef c;
    c.names = "slice|cut view|cross section";
    c.group = "Info";
    c.help = "one layer of an area as letters (each letter a kind of block)";
    c.phrases = {P("of", K_TARGET, true, true, "area"), P("at y|at height|at level", K_NUM, false, false, "height"),
                 P("at x", K_NUM, false, false, "x"), P("at z", K_NUM, false, false, "z")};
    c.examples = {"slice zone house at y 65", "slice selection at x 10"};
    c.run = runSlice;
    add(c);
  }
  {
    CmdDef c;
    c.names = "map|top view";
    c.group = "Info";
    c.help = "an area from above as letters: what is on top of each column, and how high";
    c.phrases = {P("of", K_TARGET, true, true, "area")};
    c.examples = {"map around me radius 20", "map of zone village"};
    c.run = runMap;
    add(c);
  }
  {
    CmdDef c;
    c.names = "picture|photo|snapshot|take picture|take a picture";
    c.group = "Info";
    c.help = "takes a picture of the world where every pixel is known (which block, where, how far), saved as a PNG";
    c.phrases = {P("of", K_AREA, false, false, "area to show whole"), P("from", K_POS, false, false, "place"),
                 P("at|looking at|toward|towards", K_POS, false, false, "place"), P("looking|facing", K_DIR, false, false, "direction"),
                 P("size", K_SIZE, false, false, "width by height"), P("fov|field of view", K_NUM, false, false, "degrees"),
                 P("showing|highlighting", K_FILTER, false, false, "blocks"), P("named|called", K_WORD, false, false, "name")};
    c.flags = {"from above|top down|overhead"};
    c.examples = {"picture", "picture of zone castle named castle", "picture of selection from above",
                  "picture from mark hill at zone tower size 320 by 180", "picture showing stone"};
    c.more = "Then: highlight <what> in picture <name> colours the pixels that show something and says where they are; "
             "read picture <name> gives it as letters; pixel <x> <y> of picture <name> tells what one pixel shows.";
    c.run = runPicture;
    add(c);
  }
  {
    CmdDef c;
    c.names = "highlight|colour pixels|color pixels";
    c.group = "Info";
    c.help = "colours the pixels of a picture that show something, and says where they are (patches, nearest blocks)";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "what [in picture <name>] [as <colour>]";
    c.examples = {"highlight stone in picture castle as red", "highlight sky", "highlight edges", "highlight nearer than 10",
                  "highlight colour #c03020 within 50", "highlight zone tower in picture 2", "highlight above y 80"};
    c.run = runHighlight;
    add(c);
  }
  {
    CmdDef c;
    c.names = "read picture|describe picture|picture letters";
    c.group = "Info";
    c.help = "a picture as letters (each letter a kind of block; # highlighted)";
    c.object = K_TEXT;
    c.objectHelp = "picture name";
    c.examples = {"read picture castle", "read picture"};
    c.run = runReadPicture;
    add(c);
  }
  {
    CmdDef c;
    c.names = "pixel";
    c.group = "Info";
    c.help = "what one pixel of a picture shows: the block, its cell and side, how far, its colour";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "x y [of picture <name>]";
    c.examples = {"pixel 80 45", "pixel 10 20 of picture castle"};
    c.run = runPixel;
    add(c);
  }
}

}  // namespace cmd
