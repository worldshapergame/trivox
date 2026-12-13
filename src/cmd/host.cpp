// Trivox commands: working out what a statement's words mean in the world now, running statements in order, and
// putting their edits into the world a slice at a time.
#include "cmd/host.h"
#include "cmd/parser.h"
#include "cmd/vocab.h"
#include "cmd/lexer.h"
#include "world/world.h"
#include "world/chunk.h"
#include "game/placepad.h"
#include "build/place.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace cmd {

namespace {
std::mt19937_64& rng() {
  static std::mt19937_64 r(0x7419u ^ (uint64_t)(nowSeconds() * 1000.0));
  return r;
}
ivec3 floorv(vec3 p) { return ivec3(ifloor(p.x), ifloor(p.y), ifloor(p.z)); }
vec3 centre(ivec3 c) { return vec3((float)c.x + 0.5f, (float)c.y + 0.5f, (float)c.z + 0.5f); }
ivec3 vmin3(ivec3 a, ivec3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
ivec3 vmax3(ivec3 a, ivec3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
bool numKind(N k) {
  return k == N::Num || k == N::Bin || k == N::Neg || k == N::Call || k == N::Prop || k == N::Count || k == N::Dist ||
         k == N::Word;
}
bool posKind(N k) {
  return k == N::Coords || k == N::Named || k == N::PlayerPos || k == N::Offset || k == N::Side || k == N::AreaPoint ||
         k == N::FilterPos || k == N::PosList || k == N::MarkPos;
}
bool areaKind(N k) {
  return k == N::Box || k == N::Sel || k == N::Sphere || k == N::Cube || k == N::Cyl || k == N::Chunk || k == N::Column ||
         k == N::Connected || k == N::Structure || k == N::Matching || k == N::Union || k == N::Except ||
         k == N::ExceptFilter || k == N::Intersect || k == N::PosArea || k == N::Zone;
}
bool filterKind(N k) { return k == N::FTex || k == N::FModel || k == N::FBoth || k == N::FProp || k == N::FNot || k == N::FOr; }
bool playersKind(N k) {
  return k == N::PMe || k == N::PName || k == N::PAll || k == N::POthers || k == N::PNearest || k == N::PWithin;
}
bool condKind(N k) {
  return k == N::Cmp || k == N::Is || k == N::ThereIs || k == N::And || k == N::Or || k == N::Not || k == N::TimeIs ||
         k == N::PlayerIs || k == N::Bool;
}
double unitScale(const std::string& u) {
  if (u == "m") return 3;
  if (u == "c") return CS;
  if (u == "ms") return 0.001;
  if (u == "min") return 60;
  if (u == "h") return 3600;
  if (u == "tick") return 0.05;
  if (u == "rad") return 180.0 / 3.14159265358979;
  if (u == "turn") return 360;
  if (u == "%") return 0.01;
  return 1;
}
const Stmt& dummyStmt() {
  static Stmt s;
  return s;
}
}  // namespace

double CmdEnv::wall() { return nowSeconds(); }

double inBlocks(double v, const std::string& unit) { return v * (unit == "m" ? 3 : unit == "c" ? CS : 1); }
double inSeconds(double v, const std::string& unit) { return v * unitScale(unit); }
double inDegrees(double v, const std::string& unit) { return v * (unit == "rad" ? 180.0 / 3.14159265358979 : unit == "turn" ? 360 : 1); }
bool isLengthUnit(const std::string& u) { return u == "m" || u == "c" || u == "b"; }

// ------------------------------------------------------------------ Exec
Exec::Exec(CommandHost& h, Task& t, const Stmt& s)
    : host(h), env(h.env), task(t), st(s), reg(h.env.world().reg()), world(h.env.world()) {}
const Ctx& Exec::ctx() const { return task.ctx; }
int Exec::fail(const std::string& msg) {
  if (err_.empty()) err_ = msg;
  return RES_ERR;
}
int Exec::fail(const NodeP& at, const std::string& msg) {
  (void)at;
  return fail(msg);
}
void Teller::operator()(const std::string& s, int kind) const {
  if (!host) return;
  eventLog(kind == 2 ? "command error" : kind == 3 ? "command warning" : "command said", s);
  if (said && said->size() < 2000) said->push_back(kind == 2 ? "error: " + s : kind == 3 ? "warning: " + s : s);
  if (hasSelf) host->blockLog(self, s, kind);
  if (player >= 0 && !quiet) host->env.output(player, s, kind);
}
static Teller tellerOf(CommandHost* h, const Ctx& c) {
  Teller t;
  t.host = h;
  t.hasSelf = c.hasSelf;
  t.self = c.self;
  t.player = c.hasSelf ? c.reportTo : c.player;
  t.said = c.said;
  t.quiet = c.quiet;
  return t;
}
Teller Exec::teller() { return tellerOf(&host, ctx()); }
void Exec::out(const std::string& s, int kind) {
  if (task.quiet && kind == 1) return;  // (a task in the background: no "done" lines)
  teller()(s, kind);
}
NodeP Exec::ph(const char* key) const {
  if (!st.cmd) return nullptr;
  int i = st.cmd->phraseIndex(key);
  return i >= 0 ? st.phrase(i) : nullptr;
}
bool Exec::flag(const char* name) const {
  int f = st.cmd ? st.cmd->flagIndex(name) : -1;
  return f >= 0 && st.flag(f);
}
Session& Exec::session() { return host.session(ctx().session); }
Reader& Exec::reader() {
  if (!reader_) reader_ = std::make_unique<Reader>(world);
  return *reader_;
}

bool Exec::playerInfo(int id, PlayerInfo& out) const {
  for (auto& p : env.players())
    if (p.id == id) {
      out = p;
      return true;
    }
  return false;
}
bool Exec::runner(PlayerInfo& out) const {
  if (ctx().player >= 0 && playerInfo(ctx().player, out)) return true;
  if (!ctx().hasSelf) return false;
  // a command block with no one who set it off: the nearest player
  float best = 1e30f;
  bool any = false;
  for (auto& p : env.players()) {
    vec3 d = p.feet - centre(ctx().self);
    float d2 = dot(d, d);
    if (d2 < best) {
      best = d2;
      out = p;
      any = true;
    }
  }
  return any;
}
static Anchor playerAnchor(const PlayerInfo& p) {
  Anchor a;
  a.cell = floorv(p.feet + vec3(0, 0.01f, 0));
  a.lo = a.cell;
  a.hi = a.cell + ivec3(0, std::max(1, (int)std::ceil(p.height - 0.01f)) - 1, 0);
  a.player = p.id;
  a.exact = p.feet;
  a.hasExact = true;
  return a;
}
Anchor Exec::here() {
  if (ctx().hasSelf) return Anchor::at(ctx().self);
  PlayerInfo p;
  if (runner(p)) return playerAnchor(p);
  return Anchor::at(ivec3(0, 0, 0));
}
bool Exec::there(Anchor& out, bool quiet) {
  PlayerInfo p;
  if (!runner(p)) {
    if (ctx().hasSelf) {
      out = Anchor::at(ctx().self);
      return true;
    }
    if (!quiet) fail("there: no one is looking at a block");
    return false;
  }
  if (p.hasMark) {
    out = Anchor::at(p.mark);
    return true;
  }
  RayHit h = world.raycast(p.eye, normalize(p.look), 512.0f);
  if (!h.hit) {  // the sky: the cell `there distance` along the look
    (void)quiet;
    out = Anchor::at(floorv(p.eye + normalize(p.look) * (float)session().thereDistance));
    return true;
  }
  out = Anchor::at(h.cell);
  out.face = h.face;
  return true;
}
int Exec::faceToward(bool away) {
  PlayerInfo p;
  if (!runner(p)) return away ? 5 : 4;
  ivec3 f = PlacePad::forwardAxis(p.look);
  int face = f.x > 0 ? 1 : f.x < 0 ? 0 : f.z > 0 ? 5 : 4;
  return away ? (face ^ 1) : face;
}

Val* Exec::var(const std::string& name) {
  auto it = task.locals.find(name);
  if (it != task.locals.end()) return &it->second;
  Session& s = session();
  auto it2 = s.vars.find(name);
  if (it2 != s.vars.end()) return &it2->second;
  auto it3 = host.globals().find(name);
  if (it3 != host.globals().end()) return &it3->second;
  return nullptr;
}
void Exec::setVar(const std::string& name, const Val& v, bool global) {
  if (task.locals.count(name)) {
    task.locals[name] = v;
    return;
  }
  if (global || host.globals().count(name)) {
    host.globals()[name] = v;
    return;
  }
  session().vars[name] = v;
}

// ---- numbers
bool Exec::num(const NodeP& n, double& v) {
  if (!n) return fail("a number is missing"), false;
  switch (n->k) {
    case N::Num: v = n->num * unitScale(n->unit); return true;
    case N::Var: {
      Val* x = var(n->s);
      if (!x) return fail("$" + n->s + " has no value yet (let $" + n->s + " = ...)"), false;
      if (x->t == Val::NUM || x->t == Val::BOOL) { v = x->num; return true; }
      if (x->t == Val::TEXT) {
        char* e = nullptr;
        v = std::strtod(x->text.c_str(), &e);
        if (e && *e == 0 && !x->text.empty()) return true;
      }
      return fail("$" + n->s + " is " + x->show(reg) + ", not a number"), false;
    }
    case N::Neg: if (!num(n->kid(0), v)) return false; v = -v; return true;
    case N::Bin: {
      double a, b;
      if (!num(n->kid(0), a) || !num(n->kid(1), b)) return false;
      const std::string& o = n->s;
      if (o == "+") v = a + b;
      else if (o == "-") v = a - b;
      else if (o == "*") v = a * b;
      else if (o == "/") {
        if (b == 0) return fail("division by zero"), false;
        v = a / b;
      } else if (o == "%") {
        if (b == 0) return fail("division by zero"), false;
        v = std::fmod(a, b);
        if (v < 0) v += std::fabs(b);
      } else if (o == "^") v = std::pow(a, b);
      else return fail("unknown operator " + o), false;
      if (!std::isfinite(v)) return fail("that number is too big"), false;
      return true;
    }
    case N::Call: {
      std::vector<double> a;
      for (auto& k : n->kids) {
        double x;
        if (!num(k, x)) return false;
        a.push_back(x);
      }
      const std::string& f = n->s;
      const double D = 3.14159265358979 / 180.0;
      auto need = [&](size_t c) {
        if (a.size() < c) { fail(f + " needs " + std::to_string(c) + " number" + (c > 1 ? "s" : "")); return false; }
        return true;
      };
      if (f == "random") {
        if (a.size() >= 2) {
          double lo = std::min(a[0], a[1]), hi = std::max(a[0], a[1]);
          if (lo == std::floor(lo) && hi == std::floor(hi))
            v = (double)std::uniform_int_distribution<int64_t>((int64_t)lo, (int64_t)hi)(rng());
          else v = std::uniform_real_distribution<double>(lo, hi)(rng());
        } else if (a.size() == 1) {
          v = (double)std::uniform_int_distribution<int64_t>(1, std::max<int64_t>(1, (int64_t)a[0]))(rng());
        } else {
          v = std::uniform_real_distribution<double>(0, 1)(rng());
        }
        return true;
      }
      if (f == "min" || f == "max") {
        if (!need(1)) return false;
        v = a[0];
        for (double x : a) v = f == "min" ? std::min(v, x) : std::max(v, x);
        return true;
      }
      if (f == "pow") { if (!need(2)) return false; v = std::pow(a[0], a[1]); return true; }
      if (f == "clamp") { if (!need(3)) return false; v = std::clamp(a[0], std::min(a[1], a[2]), std::max(a[1], a[2])); return true; }
      if (!need(1)) return false;
      double x = a[0];
      if (f == "sin") v = std::sin(x * D);
      else if (f == "cos") v = std::cos(x * D);
      else if (f == "tan") v = std::tan(x * D);
      else if (f == "asin") v = std::asin(std::clamp(x, -1.0, 1.0)) / D;
      else if (f == "acos") v = std::acos(std::clamp(x, -1.0, 1.0)) / D;
      else if (f == "atan") v = a.size() >= 2 ? std::atan2(a[0], a[1]) / D : std::atan(x) / D;
      else if (f == "sqrt") { if (x < 0) return fail("the square root of a negative number"), false; v = std::sqrt(x); }
      else if (f == "abs") v = std::fabs(x);
      else if (f == "floor") v = std::floor(x);
      else if (f == "ceil") v = std::ceil(x);
      else if (f == "round") v = std::round(x);
      else if (f == "int") v = std::trunc(x);
      else if (f == "sign") v = x > 0 ? 1 : x < 0 ? -1 : 0;
      else if (f == "log") { if (x <= 0) return fail("log of a number that is not above 0"), false; v = std::log10(x); }
      else if (f == "ln") { if (x <= 0) return fail("ln of a number that is not above 0"), false; v = std::log(x); }
      else if (f == "exp") v = std::exp(x);
      else return fail("unknown function " + f), false;
      if (!std::isfinite(v)) return fail(f + " gave no number"), false;
      return true;
    }
    case N::Prop: {
      std::vector<Anchor> p;
      if (!pos(n->kid(0), p)) return false;
      if (p.empty()) return fail("no place"), false;
      int ax = n->s == "x" ? 0 : n->s == "y" ? 1 : 2;
      v = p[0].cell[ax];
      return true;
    }
    case N::Count: {
      if (preview) return false;  // (counting searches the world)
      FilterP f;
      if (!filter(n->kid(0), f)) return false;
      RegionP r;
      std::string what;
      if (n->kid(1)) {
        if (!area(n->kid(1), r)) return false;
      } else {
        r = defaultArea(what);
      }
      if (r->volume() > 64ll * 1024 * 1024) return fail("that area is too big to count"), false;
      Reader& rd = reader();
      int64_t c = 0;
      for (int y = r->lo.y; y <= r->hi.y; y++)
        for (int z = r->lo.z; z <= r->hi.z; z++)
          for (int x = r->lo.x; x <= r->hi.x; x++) {
            ivec3 p(x, y, z);
            if (r->contains(p, &rd) && f->matches(reg, rd.get(p))) c++;
          }
      v = (double)c;
      return true;
    }
    case N::Dist: {
      Anchor a = here(), b;
      if (n->kid(0) && !pos1(n->kid(0), a)) return false;
      if (!n->kid(1)) return fail("distance to where?"), false;
      if (!pos1(n->kid(1), b)) return false;
      vec3 pa = a.hasExact ? a.exact : centre(a.cell), pb = b.hasExact ? b.exact : centre(b.cell);
      v = length(pb - pa);
      return true;
    }
    case N::Word:
      if (n->s == "time") { v = world.time * 24.0; return true; }
      if (n->s == "day") { v = (double)world.day; return true; }
      return fail("`" + n->s + "` is not a number"), false;
    default:
      if (condKind(n->k)) {
        bool b;
        if (!cond(n, b)) return false;
        v = b ? 1 : 0;
        return true;
      }
      return fail("a number should be there"), false;
  }
}
bool Exec::blocks(const NodeP& n, double& v) { return num(n, v); }
bool Exec::seconds(const NodeP& n, double& v) { return num(n, v); }
bool Exec::degrees(const NodeP& n, double& v) { return num(n, v); }

// ---- axes, directions, sizes, distances
ivec3 Exec::lookAxis(bool level) {
  PlayerInfo p;
  vec3 f(0, 0, -1);
  if (runner(p)) f = p.look;
  if (!level && std::fabs(f.y) > std::max(std::fabs(f.x), std::fabs(f.z))) return ivec3(0, f.y > 0 ? 1 : -1, 0);
  if (std::fabs(f.x) < 1e-4f && std::fabs(f.z) < 1e-4f && runner(p)) f = vec3(std::sin(p.yaw), 0, -std::cos(p.yaw));
  return PlacePad::forwardAxis(f);
}
namespace {
// yours (x right, y up, z forward, level) in the world, snapped to its axes
ivec3 viewToWorld(ivec3 v, ivec3 fwd) {
  ivec3 right(-fwd.z, 0, fwd.x);
  return right * v.x + ivec3(0, v.y, 0) + fwd * v.z;
}
}  // namespace
bool Exec::axis(const NodeP& n, ivec3& out, bool* sense) {
  if (!n) return fail("which axis? x, y, z, up, north, left-right..."), false;
  if (n->k == N::Word && n->s == "axis") {
    out = n->a == 1 ? viewToWorld(n->v, lookAxis()) : n->v;
    if (!n->b) out = ivec3(std::abs(out.x), std::abs(out.y), std::abs(out.z));
    if (sense) *sense = n->b != 0;
    return true;
  }
  if (n->k == N::Word && n->s == "dir") {
    out = n->a == 1 ? viewToWorld(n->v, lookAxis()) : n->v;
    if (sense) *sense = true;
    return true;
  }
  std::string w = n->k == N::Word ? n->s : "that";
  return fail("`" + w + "` is not an axis (x, y, z, up, north, left-right, vertically...)"), false;
}
bool Exec::dir(const NodeP& n, ivec3& out) {
  if (n && n->k == N::Word && (n->s == "dir" || n->s == "axis")) {
    out = n->a == 1 ? viewToWorld(n->v, lookAxis()) : n->v;
    return true;
  }
  if (n && n->k == N::Word && (n->s == "me" || n->s == "away" || n->s == "forward")) {
    out = lookAxis(false);
    if (n->s == "me") out = ivec3(0, 0, 0) - out;
    return true;
  }
  std::string w = n && n->k == N::Word ? n->s : "that";
  return fail("`" + w + "` is not a direction (north, up, left, forward...)"), false;
}
bool Exec::size(const NodeP& n, double out[3], int& count) {
  count = 0;
  if (!n) return fail("how big?"), false;
  if (n->k == N::Word && n->s == "size") {
    for (auto& k : n->kids) {
      if (count == 3) break;
      if (!blocks(k, out[count])) return false;
      count++;
    }
    if (!count) return fail("how big?"), false;
    for (int i = count; i < 3; i++) out[i] = out[count - 1];
    return true;
  }
  double v;
  if (!blocks(n, v)) return false;
  out[0] = out[1] = out[2] = v;
  count = 1;
  return true;
}
bool Exec::offset(const NodeP& n, ivec3& out) {
  out = ivec3(0, 0, 0);
  if (!n) return fail("how far, which way? (5 up, 3 north, 2 0 5)"), false;
  switch (n->k) {
    case N::Offset: {
      if (n->b) return fail("that is a place, not a distance: say how far and which way (3 north, 5 up)"), false;
      if (n->kid(0) && !offset(n->kid(0), out)) return false;
      double amt = 1;
      if (n->kid(1) && !blocks(n->kid(1), amt)) return false;
      ivec3 d = n->a == 1 ? viewToWorld(n->v, lookAxis()) : n->v;
      out = out + ivec3((int)std::lround(d.x * amt), (int)std::lround(d.y * amt), (int)std::lround(d.z * amt));
      return true;
    }
    case N::Coords: {
      for (auto& k : n->kids)
        if (k->a == 2) return fail("^ does not go in a distance: say 2 0 5, or 5 forward"), false;
      for (int ax = 0; ax < 3; ax++) {
        double v = 0;
        NodeP k = n->kid((size_t)ax);
        if (k && k->kid(0) && !blocks(k->kid(0), v)) return false;
        out[ax] = (int)std::lround(v);
      }
      return true;
    }
    case N::Word:
      if (n->s == "dir" || n->s == "axis") {
        out = n->a == 1 ? viewToWorld(n->v, lookAxis()) : n->v;
        return true;
      }
      break;
    default: break;
  }
  return fail("say how far and which way: 5 up, 3 north, 10 forward, 2 0 5"), false;
}

// ---- places
bool Exec::pos1(const NodeP& n, Anchor& out) {
  std::vector<Anchor> v;
  if (!pos(n, v)) return false;
  if (v.empty()) return fail("that place is nowhere"), false;
  out = v[0];
  return true;
}
bool Exec::pos(const NodeP& n, std::vector<Anchor>& out) {
  out.clear();
  if (!n) return fail("a place is missing"), false;
  switch (n->k) {
    case N::PosList: {
      std::vector<Anchor> all, one;
      for (auto& k : n->kids) {
        if (!pos(k, one)) return false;
        all.insert(all.end(), one.begin(), one.end());
      }
      out = std::move(all);
      return true;
    }
    case N::Coords: {
      int views = 0;
      for (auto& k : n->kids) views += k->a == 2 ? 1 : 0;
      if (views && views != 3) return fail("^ goes on all three numbers or none (^right ^up ^forward)"), false;
      double c[3];
      for (int ax = 0; ax < 3; ax++) {
        c[ax] = 0;
        NodeP k = n->kid((size_t)ax);
        if (k->kid(0) && !num(k->kid(0), c[ax])) return false;
      }
      if (views == 3) {
        PlayerInfo p;
        if (!runner(p)) return fail("^ ^ ^ needs someone looking"), false;
        vec3 f = normalize(p.look);
        vec3 r = normalize(cross(f, vec3(0, 1, 0)));
        if (length(r) < 0.5f) r = vec3(1, 0, 0);
        vec3 u = cross(r, f);
        vec3 q = p.eye + r * (float)c[0] + u * (float)c[1] + f * (float)c[2];
        out.push_back(Anchor::at(floorv(q)));
        return true;
      }
      Anchor h = here();
      ivec3 cell;
      for (int ax = 0; ax < 3; ax++) {
        double v = c[ax];
        if (n->kid((size_t)ax)->a == 1) v += (double)h.cell[ax];
        cell[ax] = (int)std::floor(v + 1e-9);
      }
      out.push_back(Anchor::at(cell));
      return true;
    }
    case N::Named: {
      if (n->s == "here") {  // a place: the cell at your feet ("me" is you: "above me" is over your head)
        out.push_back(Anchor::at(here().cell));
        return true;
      }
      if (n->s == "there") {
        Anchor a;
        if (n->kid(0)) {  // there 10 away
          double d;
          PlayerInfo p;
          if (!blocks(n->kid(0), d)) return false;
          if (!runner(p)) return fail("there 10 away needs someone looking"), false;
          out.push_back(Anchor::at(floorv(p.eye + normalize(p.look) * (float)d)));
          return true;
        }
        if (!there(a)) return false;
        out.push_back(a);
        return true;
      }
      if (n->s == "self") {
        if (!ctx().hasSelf) return fail("self is a command block's own cell (this runs from chat)"), false;
        out.push_back(Anchor::at(ctx().self));
        return true;
      }
      if (n->s == "spawn") { out.push_back(Anchor::at(floorv(env.spawn()))); return true; }
      if (n->s == "origin") { out.push_back(Anchor::at(ivec3(0, 0, 0))); return true; }
      return fail("unknown place " + n->s), false;
    }
    case N::MarkPos: {
      auto it = host.marks.find(normName(n->s));
      if (it == host.marks.end()) return fail("no mark is called `" + n->s + "` (marks lists them)"), false;
      out.push_back(Anchor::at(it->second.cell));
      return true;
    }
    case N::Zone: {  // (a zone as a place: its middle, and all of it)
      auto it = host.zones.find(normName(n->s));
      if (it == host.zones.end() || !it->second.area) return fail("no zone is called `" + n->s + "` (zones lists them)"), false;
      const Region& r = *it->second.area;
      Anchor a = Anchor::at(ivec3((r.lo.x + r.hi.x) >> 1, (r.lo.y + r.hi.y) >> 1, (r.lo.z + r.hi.z) >> 1));
      a.lo = r.lo;
      a.hi = r.hi;
      out.push_back(a);
      return true;
    }
    case N::PlayerPos: {
      std::vector<int> ids;
      if (!players(n->kid(0), ids)) return false;
      for (int id : ids) {
        PlayerInfo p;
        if (playerInfo(id, p)) out.push_back(playerAnchor(p));
      }
      if (out.empty()) return fail("no such player here"), false;
      return true;
    }
    case N::Offset: {
      std::vector<Anchor> base;
      if (n->kid(0)) {
        if (!pos(n->kid(0), base)) return false;
      } else {
        base.push_back(here());
      }
      double amt = 1;
      if (n->kid(1) && !num(n->kid(1), amt)) return false;
      vec3 d((float)n->v.x, (float)n->v.y, (float)n->v.z);
      if (n->a == 1) {  // yours: x right, y up, z forward (level)
        PlayerInfo p;
        vec3 f(0, 0, -1);
        if (runner(p)) {
          f = vec3(p.look.x, 0, p.look.z);
          if (length(f) < 1e-4f) f = vec3(std::sin(p.yaw), 0, -std::cos(p.yaw));
          f = normalize(f);
        }
        vec3 r = normalize(cross(f, vec3(0, 1, 0)));
        d = r * d.x + vec3(0, 1, 0) * d.y + f * d.z;
      }
      for (auto& a : base) {
        ivec3 s = a.cell;
        if (n->b) {  // from its side ("5 above player": over the head)
          if (d.y > 0.5f) s.y = a.hi.y; else if (d.y < -0.5f) s.y = a.lo.y;
          if (d.x > 0.5f) s.x = a.hi.x; else if (d.x < -0.5f) s.x = a.lo.x;
          if (d.z > 0.5f) s.z = a.hi.z; else if (d.z < -0.5f) s.z = a.lo.z;
        }
        vec3 q = centre(s) + d * (float)amt;
        Anchor o = Anchor::at(floorv(q));
        out.push_back(o);
      }
      return true;
    }
    case N::Side: {
      std::vector<Anchor> base;
      if (n->kid(0)) {
        if (!pos(n->kid(0), base)) return false;
      } else {
        base.push_back(here());
      }
      PlayerInfo me;
      bool hasMe = runner(me);
      for (auto& a : base) {
        ivec3 c = a.cell;
        if (n->s == "under") c = ivec3(a.cell.x, a.lo.y - 1, a.cell.z);
        else if (n->s == "above") c = ivec3(a.cell.x, a.hi.y + 1, a.cell.z);
        else {
          ivec3 dir(0, 0, 1);
          if (a.face >= 0) dir = DIRS[a.face];  // the face looked at
          else if (a.player >= 0) {
            PlayerInfo p;
            if (playerInfo(a.player, p)) dir = PlacePad::forwardAxis(p.look);
          } else if (hasMe) {
            vec3 d = me.feet - centre(a.cell);
            dir = std::fabs(d.x) > std::fabs(d.z) ? ivec3(d.x > 0 ? 1 : -1, 0, 0) : ivec3(0, 0, d.z > 0 ? 1 : -1);
          }
          if (n->s == "behind") dir = ivec3(0, 0, 0) - dir;
          else if (n->s == "beside") dir = ivec3(-dir.z, 0, dir.x);
          c = a.cell + dir;
        }
        out.push_back(Anchor::at(c));
      }
      return true;
    }
    case N::AreaPoint: {
      NodeP an = n->kid(0);
      if (an && an->k == N::Sel && n->s == "corner") {
        Session& s = session();
        if (n->a == 2 ? !s.hasB : !s.hasA) return fail("that corner is not set (pos1 / pos2, or select ...)"), false;
        out.push_back(Anchor::at(n->a == 2 ? s.b : s.a));
        return true;
      }
      RegionP r;
      if (!area(an, r)) return false;
      if (r->empty()) return fail("that area is empty"), false;
      ivec3 c((r->lo.x + r->hi.x) >> 1, (r->lo.y + r->hi.y) >> 1, (r->lo.z + r->hi.z) >> 1);
      if (n->s == "top") c.y = r->hi.y;
      else if (n->s == "bottom") c.y = r->lo.y;
      else if (n->s == "corner") c = n->a == 2 ? r->hi : r->lo;
      Anchor a = Anchor::at(c);
      if (n->s == "center") { a.lo = r->lo; a.hi = r->hi; }
      out.push_back(a);
      return true;
    }
    case N::FilterPos: {
      if (preview) return false;  // (finding the nearest ice searches the world)
      FilterP f;
      if (!filter(n->kid(0), f)) return false;
      RegionP r;
      Anchor h = here();
      if (n->kid(1)) {
        if (!area(n->kid(1), r)) return false;
      } else {
        r = sphereRegion(centre(h.cell), n->a == 0 ? 48.0f : 16.0f);
      }
      if (r->volume() > 16ll * 1024 * 1024) return fail("that area is too big to search"), false;
      Reader& rd = reader();
      int64_t best = INT64_MAX;
      Anchor bestA;
      for (int y = r->lo.y; y <= r->hi.y; y++)
        for (int z = r->lo.z; z <= r->hi.z; z++)
          for (int x = r->lo.x; x <= r->hi.x; x++) {
            ivec3 p(x, y, z);
            if (!r->contains(p, &rd) || !f->matches(reg, rd.get(p))) continue;
            if (n->a == 1) {
              out.push_back(Anchor::at(p));
              if ((int64_t)out.size() > CommandHost::kSearchMax) return fail("too many places"), false;
              continue;
            }
            ivec3 d = p - h.cell;
            int64_t d2 = (int64_t)d.x * d.x + (int64_t)d.y * d.y + (int64_t)d.z * d.z;
            if (d2 < best) { best = d2; bestA = Anchor::at(p); }
          }
      if (n->a == 0 && best != INT64_MAX) out.push_back(bestA);
      if (out.empty()) return fail("there is no " + f->describe(reg) + " " + (n->kid(1) ? "there" : "near") ), false;
      return true;
    }
    case N::Var: {
      Val* x = var(n->s);
      if (!x) return fail("$" + n->s + " has no value yet"), false;
      if (x->t == Val::POS) { out = x->pos; return true; }
      if (x->t == Val::PLAYERS) {
        for (int id : x->players) {
          PlayerInfo p;
          if (playerInfo(id, p)) out.push_back(playerAnchor(p));
        }
        return true;
      }
      if (x->t == Val::AREA && x->area) {
        Anchor a = Anchor::at(ivec3((x->area->lo.x + x->area->hi.x) >> 1, (x->area->lo.y + x->area->hi.y) >> 1,
                                    (x->area->lo.z + x->area->hi.z) >> 1));
        a.lo = x->area->lo;
        a.hi = x->area->hi;
        out.push_back(a);
        return true;
      }
      return fail("$" + n->s + " is " + x->show(reg) + ", not a place"), false;
    }
    default:
      if (areaKind(n->k)) {
        RegionP r;
        if (!area(n, r)) return false;
        Anchor a = Anchor::at(ivec3((r->lo.x + r->hi.x) >> 1, (r->lo.y + r->hi.y) >> 1, (r->lo.z + r->hi.z) >> 1));
        a.lo = r->lo;
        a.hi = r->hi;
        out.push_back(a);
        return true;
      }
      return fail("a place should be there"), false;
  }
}

// ---- areas
RegionP Exec::defaultArea(std::string& what) {
  Session& s = session();
  if (s.hasSel()) {
    what = "in the selection";
    return boxRegion(s.a, s.b);
  }
  what = "within 16 of " + std::string(ctx().hasSelf ? "the block" : "you");
  return sphereRegion(centre(here().cell), 16.0f);
}
bool Exec::area(const NodeP& n, RegionP& out) {
  if (!n) return fail("an area is missing"), false;
  switch (n->k) {
    case N::Box: {
      Anchor a, b;
      if (!pos1(n->kid(0), a) || !pos1(n->kid(1), b)) return false;
      out = boxRegion(a.cell, b.cell);
      return true;
    }
    case N::Sel: {
      Session& s = session();
      if (!s.hasSel()) return fail("nothing is selected (select from ... to ..., or pos1 and pos2)"), false;
      out = boxRegion(s.a, s.b);
      return true;
    }
    case N::Zone: {
      auto it = host.zones.find(normName(n->s));
      if (it == host.zones.end() || !it->second.area) return fail("no zone is called `" + n->s + "` (zones lists them)"), false;
      out = it->second.area;
      return true;
    }
    case N::Sphere: case N::Cube: case N::Cyl: {
      Anchor c = here();
      if (n->kid(0) && !pos1(n->kid(0), c)) return false;
      double r = n->k == N::Cube ? 2 : n->k == N::Cyl ? 3 : 5, h = 1;
      if (n->kid(1) && !num(n->kid(1), r)) return false;
      if (n->kid(2) && !num(n->kid(2), h)) return false;
      if (r < 0 || r > 1024) return fail("the radius should be 0 to 1,024"), false;
      if (n->k == N::Sphere) out = sphereRegion(centre(c.cell), (float)r);
      else if (n->k == N::Cube) {
        int ri = (int)std::lround(r);
        out = boxRegion(c.cell - ivec3(ri, ri, ri), c.cell + ivec3(ri, ri, ri));
      } else {
        out = cylinderRegion(vec3((float)c.cell.x + 0.5f, (float)c.cell.y, (float)c.cell.z + 0.5f), (float)r, (int)std::lround(h));
      }
      return true;
    }
    case N::Chunk: case N::Column: {
      Anchor c = here();
      if (n->kid(0) && !pos1(n->kid(0), c)) return false;
      if (n->k == N::Chunk) {
        ivec3 ch(c.cell.x >> CS_BITS, c.cell.y >> CS_BITS, c.cell.z >> CS_BITS);
        out = boxRegion(ch * CS, ch * CS + ivec3(CS - 1, CS - 1, CS - 1));
      } else {
        out = boxRegion(ivec3(c.cell.x, c.cell.y - 64, c.cell.z), ivec3(c.cell.x, c.cell.y + 64, c.cell.z));
      }
      return true;
    }
    case N::Connected: case N::Structure: {
      if (preview) return false;  // (following blocks searches the world)
      Anchor s;
      if (n->k == N::Connected ? n->kid(1) != nullptr : n->kid(0) != nullptr) {
        if (!pos1(n->k == N::Connected ? n->kid(1) : n->kid(0), s)) return false;
      } else if (!there(s)) {
        return false;
      }
      Reader& rd = reader();
      std::vector<ivec3> cells;
      bool ok;
      if (n->k == N::Connected) {
        FilterP f;
        if (n->kid(0) && !filter(n->kid(0), f)) return false;
        uint32_t s0 = rd.get(s.cell);
        const Registry& R = reg;
        ok = floodFill(rd, s.cell, [&](ivec3, uint32_t st) { return f ? f->matches(R, st) : st == s0; }, CommandHost::kSearchMax, cells);
      } else {
        const Registry& R = reg;
        auto natural = [&](uint32_t st) {
          if (!st) return true;
          const BlockState& b = R.state(st);
          if (b.physics == Physics::Liquid || b.physics == Physics::Gas) return true;
          int cat = R.tex(b.l[0].texA).category;
          return cat <= 2;
        };
        bool startNatural = natural(rd.get(s.cell));
        ok = floodFill(rd, s.cell, [&](ivec3, uint32_t st) { return st != 0 && (startNatural || !natural(st)); }, CommandHost::kSearchMax, cells);
      }
      if (!ok) return fail("that reaches more than " + fmtCount(CommandHost::kSearchMax) + " blocks"), false;
      if (cells.empty()) return fail("there is nothing there to follow"), false;
      out = cellsRegion(cells);
      return true;
    }
    case N::Matching: {
      FilterP f;
      if (!filter(n->kid(0), f)) return false;
      RegionP r;
      std::string what;
      if (n->kid(1)) {
        if (!area(n->kid(1), r)) return false;
      } else {
        r = defaultArea(what);
      }
      out = filterRegion(r, f, true);
      return true;
    }
    case N::Union: case N::Except: case N::Intersect: {
      RegionP a, b;
      if (!area(n->kid(0), a) || !area(n->kid(1), b)) return false;
      out = n->k == N::Union ? unionRegion(a, b) : n->k == N::Except ? exceptRegion(a, b) : intersectRegion(a, b);
      return true;
    }
    case N::ExceptFilter: {
      RegionP a;
      FilterP f;
      if (!area(n->kid(0), a) || !filter(n->kid(1), f)) return false;
      out = filterRegion(a, f, false);
      return true;
    }
    case N::PosArea: {
      std::vector<Anchor> p;
      if (!pos(n->kid(0), p)) return false;
      if (p.size() == 1) {
        out = boxRegion(p[0].cell, p[0].cell);
        return true;
      }
      std::vector<ivec3> cells;
      for (auto& a : p) cells.push_back(a.cell);
      out = cellsRegion(cells);
      return true;
    }
    case N::Var: {
      Val* x = var(n->s);
      if (!x) return fail("$" + n->s + " has no value yet"), false;
      if (x->t == Val::AREA && x->area) { out = x->area; return true; }
      if (x->t == Val::POS) {
        std::vector<ivec3> cells;
        for (auto& a : x->pos) cells.push_back(a.cell);
        out = cellsRegion(cells);
        return true;
      }
      return fail("$" + n->s + " is " + x->show(reg) + ", not an area"), false;
    }
    default:
      if (posKind(n->k)) {
        std::vector<Anchor> p;
        if (!pos(n, p)) return false;
        std::vector<ivec3> cells;
        for (auto& a : p) cells.push_back(a.cell);
        out = cellsRegion(cells);
        return true;
      }
      return fail("an area should be there"), false;
  }
}
bool Exec::target(const NodeP& n, RegionP& out, FilterP* filterOut) {
  if (!n) return fail("what? (blocks or an area)"), false;
  if (n->k == N::Matching) {
    FilterP f;
    if (!filter(n->kid(0), f)) return false;
    RegionP r;
    std::string what;
    if (n->kid(1)) {
      if (!area(n->kid(1), r)) return false;
    } else {
      r = defaultArea(what);
    }
    if (filterOut) *filterOut = f;
    out = filterRegion(r, f, true);
    return true;
  }
  return area(n, out);
}

// ---- what blocks
bool Exec::filter(const NodeP& n, FilterP& out) {
  if (!n) return fail("what blocks?"), false;
  auto f = std::make_shared<FilterVal>();
  switch (n->k) {
    case N::FTex: f->t = FilterVal::TEX; f->tex = n->a; f->model = n->b; f->colour = n->colour; break;
    case N::FModel: f->t = FilterVal::MODEL; f->model = n->b; break;
    case N::FBoth: f->t = FilterVal::BOTH; f->tex = n->a; f->model = n->b; f->colour = n->colour; break;
    case N::FProp: f->t = FilterVal::PROP; f->prop = n->s; f->colour = n->colour; break;
    case N::FNot: {
      f->t = FilterVal::NOT;
      FilterP k;
      if (!filter(n->kid(0), k)) return false;
      f->kids.push_back(k);
      break;
    }
    case N::FOr: {
      f->t = FilterVal::OR;
      for (auto& kn : n->kids) {
        FilterP k;
        if (!filter(kn, k)) return false;
        f->kids.push_back(k);
      }
      break;
    }
    case N::Var: {
      Val* x = var(n->s);
      if (!x) return fail("$" + n->s + " has no value yet"), false;
      if (x->t == Val::FILTER && x->filter) { out = x->filter; return true; }
      if (x->t == Val::BLOCK && x->block && !x->block->pieces.empty() && x->block->pieces[0].n) {
        const Layer& l = x->block->pieces[0].l[0];
        f->t = FilterVal::BOTH;
        f->tex = l.texA;
        f->model = l.model;
        break;
      }
      return fail("$" + n->s + " is " + x->show(reg) + ", not a kind of block"), false;
    }
    default: return fail("what blocks?"), false;
  }
  out = f;
  return true;
}

// ---- blocks
bool Exec::layerOf(const LayerAst& L, Layer& l, Xform& xf, bool& hasXf, bool& randomYaw, const NodeP& at) {
  (void)at;
  int texA = L.texA, texB = L.texB, mix = L.mix;
  uint8_t p[4] = {128, 128, 128, 0};
  uint16_t paintA = 0, paintB = 0;
  if (texA < 0) {  // only a model (or a colour): in what you hold, in its colours
    uint32_t h = env.held(ctx().player >= 0 ? ctx().player : 0);
    if (h && reg.state(h).n) {
      const Layer& hl = reg.state(h).l[0];
      texA = hl.texA;
      texB = hl.texB;
      if (mix < 0) mix = hl.mix;
      std::memcpy(p, hl.p, 4);
      paintA = hl.paintA;
      paintB = hl.paintB;
    } else {
      texA = reg.texStone >= 0 ? reg.texStone : 0;
    }
  }
  if (texB < 0) texB = texA;
  if (mix < 0) mix = L.texB >= 0 ? MIX_NOISE : MIX_NONE;
  if (mix == MIX_NONE) texB = texA;
  // the colours said: on texture A and on B ("no colour": none); a colour alone colours both textures of a mix
  if (L.texA < 0 && L.paintSaid[0] && !L.paintSaid[1]) paintA = paintB = reg.internPaint(L.paint[0]);
  else {
    if (L.paintSaid[0]) paintA = reg.internPaint(L.paint[0]);
    if (L.paintSaid[1]) paintB = reg.internPaint(L.paint[1]);
  }
  if ((L.paintSaid[0] || L.paintSaid[1]) && reg.paintsFull() && !paintsFullTold_) {
    paintsFullTold_ = true;
    out("This world has as many colours as it can hold (65,535): the nearest one there was taken", 2);
  }
  if (mix == MIX_NONE) paintB = paintA;
  for (int i = 0; i < 4; i++) {
    if (!L.mixP[i]) continue;
    double v;
    if (L.mixP[i]->k == N::Num) v = L.mixP[i]->num;  // (as written: 30% and 30 are both 30)
    else if (!num(L.mixP[i], v)) return false;
    std::string pn = normName(kMixParamNames[mix][i]);
    double b = pn == "seed" ? v : pn == "angle" ? v / 180.0 * 255.0 : v / 100.0 * 255.0;
    p[i] = (uint8_t)std::clamp((int)std::lround(b), 0, 255);
  }
  int model = L.model >= 0 ? L.model : reg.modelFull;
  const ModelDef& m = reg.model(model);
  int rot = 0;
  randomYaw = false;
  if (L.rot) {
    double r;
    if (!num(L.rot, r)) return false;
    if (r < 0 || r > 23) return fail("rot is 0 to 23"), false;
    rot = (int)r;
  } else {
    int toward = faceToward(false);
    int front = L.facing == 0 ? toward : L.facing == 1 ? (toward ^ 1) : L.facing >= 2 ? L.facing - 2 : -1;
    int up = L.up;
    bool given = L.facing >= 0 || L.up != -1;
    auto orient = [&](int u, int f) {
      if (u == -1) u = 2;
      if (u == -2) {  // on its side: its top toward where it faces
        u = f >= 0 && f != 2 && f != 3 ? f : toward;
        return orientationFrom(u, 2);
      }
      if (f < 0) f = toward;
      if (f / 2 == u / 2) {  // facing along its own up: stood that way
        u = f;
        f = (u == 2 || u == 3) ? toward : 2;
      }
      return orientationFrom(u, f);
    };
    switch (m.rule) {
      case PlaceRule::None: rot = given ? orient(up, front) : 0; break;
      case PlaceRule::Random4:
        if (given) rot = orient(up, front);
        else {
          rot = orientationFrom(2, 4);
          randomYaw = true;
        }
        break;
      case PlaceRule::Upright: rot = orient(up, front); break;
      case PlaceRule::Attach:
        if (L.facing >= 2) {
          int f = L.facing - 2;
          rot = orientationFrom(f, (f == 2 || f == 3) ? toward : 2);
        } else {
          rot = orient(up == -1 ? 2 : up, front);
        }
        break;
    }
  }
  l = Layer();
  l.model = (uint16_t)model;
  l.texA = (uint16_t)texA;
  l.texB = (uint16_t)texB;
  l.mix = (uint8_t)mix;
  l.rot = (uint8_t)rot;
  std::memcpy(l.p, p, 4);
  l.paintA = paintA;
  l.paintB = paintB;
  // turned, tilted, rolled, mirrored, sized, offset: in the block's own frame (world axes when named)
  hasXf = false;
  if (L.ops.empty()) return true;
  const Orientation& O = orientation(rot);
  auto own = [&](ivec3 w) {
    return ivec3(O.m[0][0] * w.x + O.m[1][0] * w.y + O.m[2][0] * w.z, O.m[0][1] * w.x + O.m[1][1] * w.y + O.m[2][1] * w.z,
                 O.m[0][2] * w.x + O.m[1][2] * w.y + O.m[2][2] * w.z);
  };
  PlacePad pad;
  int size = 16, off[3] = {0, 0, 0};
  for (auto& o : L.ops) {
    ivec3 ax = o.world ? own(o.axis) : o.axis;
    double v = 0;
    if (o.kind != LayerAst::MIRROR && o.amount && !num(o.amount, v)) return false;
    switch (o.kind) {
      case LayerAst::TURN:  // (clockwise seen from above, like a compass)
        pad.turn(ax, (float)(o.world && o.axis.y == 0 ? v : -v));
        break;
      case LayerAst::TILT:
      case LayerAst::ROLL: pad.turn(ax, (float)v); break;
      case LayerAst::MIRROR: pad.flip(ivec3(std::abs(ax.x), std::abs(ax.y), std::abs(ax.z))); break;
      case LayerAst::SIZE:
        if (v <= 0 || v > MAX_XFORM_SIZE / 16.0) return fail("sized: 1/16 to " + std::to_string(MAX_XFORM_SIZE / 16) + " blocks"), false;
        size = std::clamp((int)std::lround(v * 16.0), 1, MAX_XFORM_SIZE);
        break;
      case LayerAst::OFFSET:
        for (int i = 0; i < 3; i++) off[i] += (int)std::lround(v * 16.0) * ax[i];
        break;
    }
  }
  for (int i = 0; i < 3; i++)
    if (std::abs(off[i]) > 127) return fail("offset: up to 7.9 blocks"), false;
  if (pad.turnIsIdentity() && size == 16 && !off[0] && !off[1] && !off[2]) return true;
  xf = PlacePad::build(pad.R, pad.mirror, size, off, MAX_XFORM_SIZE, 127);
  hasXf = true;
  return true;
}
bool Exec::blockAst(const BlockAst& b, BlockVal& out, const NodeP& at) {
  if (b.air) {
    out.air = true;
    out.state = 0;
    BlockPiece p0;
    out.pieces = {p0};
    return true;
  }
  if (b.var) {
    Val* x = var(b.var->s);
    if (!x) return fail("$" + b.var->s + " has no value yet"), false;
    if (x->t == Val::BLOCK && x->block) {
      out = *x->block;
      return true;
    }
    if (x->t == Val::TEXT) {
      bool all = false;
      NodeP n = parseValue(reg, x->text, K_BLOCK, &all);
      if (n && all && n->blk) return blockAst(*n->blk, out, at);
    }
    return fail("$" + b.var->s + " is " + x->show(reg) + ", not a block"), false;
  }
  out.variety = b.variety;
  if (b.variety != BlockAst::SINGLE) {
    for (auto& ch : b.choices) {
      auto sub = std::make_shared<BlockVal>();
      if (!blockAst(*ch.second, *sub, at)) return false;
      double w = 1;
      if (ch.first) {
        if (ch.first->k == N::Num) w = ch.first->num;
        else if (!num(ch.first, w)) return false;
      }
      out.choices.push_back({w, sub});
    }
    out.axis = b.axis;
    if (b.size) {
      double s;
      if (!num(b.size, s)) return false;
      out.size = std::max(1, (int)std::lround(s));
    }
    return true;
  }
  // a colour alone ("paint ... with ochre"): paint keeps the blocks' textures; elsewhere it is the block held
  if (b.layers.size() == 1 && b.layers[0].colourOnly()) {
    const LayerAst& L = b.layers[0];
    out.colourOnly = true;
    out.paintA = L.paintSaid[0] ? reg.internPaint(L.paint[0]) : 0;
    out.paintB = L.paintSaid[1] ? reg.internPaint(L.paint[1]) : out.paintA;
  }
  std::vector<BlockPiece> merged;
  bool yaw = false;
  for (auto& L : b.layers) {
    Layer l;
    Xform xf;
    bool hasXf = false, randomYaw = false;
    if (!layerOf(L, l, xf, hasXf, randomYaw, at)) return false;
    if ((int)l.model < reg.modelCount() && reg.model(l.model).natural != 16) {  // (a real-size model: its own size)
      xf = reg.withNatural(l.model, hasXf ? xf : Xform());
      hasXf = true;
    }
    std::vector<BlockPiece> ps = blockPieces(reg, &l, 1, hasXf ? xf : Xform(), ivec3(0, 0, 0));
    if (b.layers.size() == 1 && !hasXf && randomYaw) yaw = true;
    for (auto& p : ps) {
      BlockPiece* into = nullptr;
      for (auto& m : merged)
        if (m.cell == p.cell) into = &m;
      if (!into) {
        merged.push_back(BlockPiece());
        into = &merged.back();
        into->cell = p.cell;
      }
      for (int i = 0; i < p.n; i++) {
        if (into->n >= MAX_LAYERS) return fail("a cell holds at most 4 layers"), false;
        into->l[into->n++] = p.l[i];
      }
    }
  }
  if (merged.empty()) return fail("what block?"), false;
  // piece 0 (its own cell) first
  for (size_t k = 0; k < merged.size(); k++)
    if (merged[k].cell == ivec3(0, 0, 0) && k) std::swap(merged[0], merged[k]);
  out.pieces = merged;
  out.state = merged[0].n ? reg.internLayers(merged[0].l, merged[0].n) : 0;
  out.pmin = out.pmax = merged[0].cell;
  for (auto& m : merged) {
    out.pmin = vmin3(out.pmin, m.cell);
    out.pmax = vmax3(out.pmax, m.cell);
  }
  if (yaw && merged.size() == 1 && merged[0].n == 1) {
    for (int k = 0; k < 4; k++) {
      Layer l = merged[0].l[0];
      l.rot = (uint8_t)(orientationFrom(2, 4) + k);
      out.yawStates[k] = reg.internLayers(&l, 1);
    }
  }
  return true;
}
// what a block written with running {...}, a trigger or disabled gives the command blocks it makes
bool Exec::cmdSpec(const BlockAst& b, std::shared_ptr<const CmdSpec>& out) {
  out.reset();
  if (!b.hasCommands && b.trigger.empty() && b.enabled < 0) return true;
  auto sp = std::make_shared<CmdSpec>();
  if (b.hasCommands) {
    if (b.commands.size() > CMD_TEXT_MAX) return fail("a command block holds at most 16 MB of commands"), false;
    sp->text = true;
    sp->b.text = b.commands;
  }
  if (!b.trigger.empty()) {
    int t = triggerFromName(b.trigger);
    if (t < 0) return fail("unknown trigger `" + b.trigger + "`"), false;
    sp->trigger = true;
    sp->b.trigger = (uint8_t)t;
    double v = 0;
    if (t == TR_EVERY) {
      if (!seconds(b.triggerArg, v)) return false;
      if (v < 0.05 || v > 86400) return fail("every 0.05 s to a day"), false;
      sp->b.param = v;
    } else if (t == TR_NEAR || t == TR_WHILE_NEAR) {
      v = 5;
      if (b.triggerArg && !blocks(b.triggerArg, v)) return false;
      if (v <= 0 || v > 256) return fail("near: 0 to 256 blocks"), false;
      sp->b.param = v;
      if (b.triggerPeriod) {
        if (!seconds(b.triggerPeriod, v)) return false;
        if (v < 0.05 || v > 86400) return fail("every 0.05 s to a day"), false;
        sp->b.period = v;
      }
    } else if (t == TR_SIGNAL) {
      sp->b.signal = normName(b.signal);
      if (sp->b.signal.empty()) return fail("on signal <name>"), false;
    }
  }
  if (b.enabled >= 0) {
    sp->enabled = true;
    sp->b.enabled = b.enabled != 0;
  }
  out = sp;
  return true;
}
static bool hasCommandBlock(CmdBlocks& cb, const BlockVal& v) {
  if (cb.isBlock(v.state)) return true;
  for (auto& c : v.choices)
    if (c.second && hasCommandBlock(cb, *c.second)) return true;
  return false;
}
bool Exec::block(const NodeP& n, BlockP& out) {
  if (!n) return fail("what block?"), false;
  if (n->k == N::Var) {
    Val* x = var(n->s);
    if (x && x->t == Val::BLOCK && x->block) {
      out = x->block;
      return true;
    }
    return fail("$" + n->s + " is not a block"), false;
  }
  if ((n->k != N::Block && n->k != N::Air) || !n->blk) return fail("a block should be there"), false;
  auto v = std::make_shared<BlockVal>();
  if (!blockAst(*n->blk, *v, n)) return false;
  std::shared_ptr<const CmdSpec> sp;
  if (!cmdSpec(*n->blk, sp)) return false;
  if (sp) {
    if (!hasCommandBlock(host.blocks, *v))
      return fail("only a command block runs commands: make it of command (place command block running { ... })"), false;
    v->cmd = sp;
    spec = sp;
  } else if (v->cmd) {
    spec = v->cmd;
  }
  out = v;
  return true;
}

// ---- players
bool Exec::players(const NodeP& n, std::vector<int>& out) {
  out.clear();
  if (!n) return fail("who?"), false;
  auto all = env.players();
  switch (n->k) {
    case N::PMe: {
      PlayerInfo p;
      if (!runner(p)) return fail("no player runs this"), false;
      out.push_back(p.id);
      return true;
    }
    case N::PName: {
      std::string want = normName(n->s);
      for (auto& p : all)
        if (normName(p.name) == want) { out.push_back(p.id); return true; }
      for (auto& p : all)
        if (normName(p.name).compare(0, want.size(), want) == 0) { out.push_back(p.id); return true; }
      return fail("no player called @" + n->s + " is here"), false;
    }
    case N::PAll: for (auto& p : all) out.push_back(p.id); return true;
    case N::POthers:
      for (auto& p : all)
        if (p.id != ctx().player) out.push_back(p.id);
      return true;
    case N::PNearest: case N::PWithin: {
      Anchor c = here();
      NodeP pn = n->k == N::PNearest ? n->kid(0) : n->kid(1);
      if (pn && !pos1(pn, c)) return false;
      double r = 1e18;
      if (n->k == N::PWithin && !num(n->kid(0), r)) return false;
      double best = 1e30;
      int bestId = -1;
      for (auto& p : all) {
        if (n->k == N::PNearest && !pn && p.id == ctx().player) continue;
        double d = length(p.feet - centre(c.cell));
        if (n->k == N::PWithin) {
          if (d <= r + 0.5) out.push_back(p.id);
        } else if (d < best) {
          best = d;
          bestId = p.id;
        }
      }
      if (n->k == N::PNearest) {
        if (bestId < 0) return fail("no other player is here"), false;
        out.push_back(bestId);
      }
      return true;
    }
    case N::Var: {
      Val* x = var(n->s);
      if (x && x->t == Val::PLAYERS) { out = x->players; return true; }
      return fail("$" + n->s + " is not players"), false;
    }
    default:
      if (n->k == N::PlayerPos) return players(n->kid(0), out);
      return fail("who?"), false;
  }
}

// ---- text: $variables in it are filled in (players by their names)
static std::string shownIn(Exec& ex, const Val& v) {
  if (v.t != Val::PLAYERS || v.players.empty() || v.players.size() > 8) return v.show(ex.reg);
  std::vector<PlayerInfo> ps = ex.env.players();
  std::string s;
  for (int id : v.players)
    for (auto& p : ps)
      if (p.id == id) s += (s.empty() ? "" : ", ") + p.name;
  return s.empty() ? v.show(ex.reg) : s;
}
bool Exec::text(const NodeP& n, std::string& out) {
  if (!n) return fail("what text?"), false;
  if (n->k != N::Str && n->k != N::Word) {
    Val v;
    if (!any(n, v)) return false;
    out = shownIn(*this, v);
    return true;
  }
  const std::string& s = n->s;
  out.clear();
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '$' && i + 1 < s.size() && (std::isalnum((unsigned char)s[i + 1]) || s[i + 1] == '_')) {
      size_t j = i + 1;
      while (j < s.size() && (std::isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
      std::string name = normName(s.substr(i + 1, j - i - 1));
      Val* v = var(name);
      out += v ? shownIn(*this, *v) : "$" + name;
      i = j - 1;
      continue;
    }
    out += s[i];
  }
  return true;
}

// ---- conditions
bool Exec::cond(const NodeP& n, bool& out) {
  if (!n) return fail("a condition is missing"), false;
  switch (n->k) {
    case N::Bool: out = n->a != 0; return true;
    case N::Not: if (!cond(n->kid(0), out)) return false; out = !out; return true;
    case N::And: {
      bool a;
      if (!cond(n->kid(0), a)) return false;
      if (!a) { out = false; return true; }
      return cond(n->kid(1), out);
    }
    case N::Or: {
      bool a;
      if (!cond(n->kid(0), a)) return false;
      if (a) { out = true; return true; }
      return cond(n->kid(1), out);
    }
    case N::Cmp: {
      double a, b;
      if (!num(n->kid(0), a) || !num(n->kid(1), b)) return false;
      const std::string& o = n->s;
      const double e = 1e-9;
      out = o == "<" ? a < b : o == ">" ? a > b : o == "<=" ? a <= b + e : o == ">=" ? a >= b - e : o == "!=" ? std::fabs(a - b) > e : std::fabs(a - b) <= e;
      return true;
    }
    case N::Is: {
      std::vector<Anchor> p;
      FilterP f;
      if (!pos(n->kid(0), p) || !filter(n->kid(1), f)) return false;
      out = !p.empty();
      for (auto& a : p) out = out && f->matches(reg, reader().get(a.cell));
      if (n->a) out = !out;
      return true;
    }
    case N::ThereIs: {
      FilterP f;
      if (!filter(n->kid(0), f)) return false;
      bool found = false;
      NodeP w = n->kid(1);
      if (w && areaKind(w->k) && w->k != N::PosArea) {
        RegionP r;
        if (!area(w, r)) return false;
        if (r->volume() > 16ll * 1024 * 1024) return fail("that area is too big to search"), false;
        Reader& rd = reader();
        for (int y = r->lo.y; y <= r->hi.y && !found; y++)
          for (int z = r->lo.z; z <= r->hi.z && !found; z++)
            for (int x = r->lo.x; x <= r->hi.x && !found; x++) {
              ivec3 p(x, y, z);
              found = r->contains(p, &rd) && f->matches(reg, rd.get(p));
            }
      } else {
        std::vector<Anchor> p;
        if (w) {
          if (!pos(w->k == N::PosArea ? w->kid(0) : w, p)) return false;
        } else {
          p.push_back(here());
        }
        for (auto& a : p) found = found || f->matches(reg, reader().get(a.cell));
      }
      out = n->a ? !found : found;
      return true;
    }
    case N::TimeIs: {
      double t = world.time;
      const std::string& s = n->s;
      if (s == "day" || s == "daytime") out = t >= 0.25 && t < 0.75;
      else if (s == "night" || s == "nighttime" || s == "dark") out = t < 0.25 || t >= 0.75;
      else if (s == "morning") out = t >= 0.2 && t < 0.42;
      else if (s == "noon" || s == "midday") out = t >= 0.45 && t < 0.55;
      else if (s == "afternoon") out = t >= 0.5 && t < 0.7;
      else if (s == "evening" || s == "dusk") out = t >= 0.68 && t < 0.82;
      else if (s == "midnight") out = t < 0.05 || t >= 0.95;
      else return fail("time is day, night, morning, noon, afternoon, evening or midnight"), false;
      return true;
    }
    case N::PlayerIs: {
      std::vector<int> ids;
      if (!players(n->kid(0), ids)) return false;
      bool all = !ids.empty();
      for (int id : ids) {
        PlayerInfo p;
        if (!playerInfo(id, p)) { all = false; continue; }
        bool v = false;
        if (n->s == "flying") v = p.flying;
        else if (n->s == "crouching") v = p.crouching;
        else if (n->s == "near" || n->s == "within") {
          Anchor c;
          if (!pos1(n->kid(1), c)) return false;
          double r = 5;
          if (n->kid(2) && !num(n->kid(2), r)) return false;
          v = length(p.feet - centre(c.cell)) <= r + 0.5;
        } else if (n->s == "at") {
          Anchor c;
          if (!pos1(n->kid(1), c)) return false;
          v = playerAnchor(p).cell == c.cell;
        } else {
          RegionP r;
          if (!area(n->kid(3), r)) return false;
          v = r->contains(playerAnchor(p).cell, &reader());
        }
        all = all && v;
      }
      out = n->a ? !all : all;
      return true;
    }
    default: {
      double v;
      if (!num(n, v)) return false;
      out = v != 0;
      return true;
    }
  }
}

bool Exec::any(const NodeP& n, Val& out) {
  out = Val();
  if (!n) return fail("a value is missing"), false;
  if (n->k == N::Var) {
    Val* x = var(n->s);
    if (!x) return fail("$" + n->s + " has no value yet"), false;
    out = *x;
    return true;
  }
  if (n->k == N::Str) {
    out.t = Val::TEXT;
    return text(n, out.text);
  }
  if (numKind(n->k)) {
    out.t = Val::NUM;
    return num(n, out.num);
  }
  if (posKind(n->k)) {
    out.t = Val::POS;
    return pos(n, out.pos);
  }
  if (areaKind(n->k)) {
    out.t = Val::AREA;
    return area(n, out.area);
  }
  if (n->k == N::Block || n->k == N::Air) {
    out.t = Val::BLOCK;
    return block(n, out.block);
  }
  if (filterKind(n->k)) {
    out.t = Val::FILTER;
    return filter(n, out.filter);
  }
  if (playersKind(n->k)) {
    out.t = Val::PLAYERS;
    return players(n, out.players);
  }
  if (condKind(n->k)) {
    out.t = Val::BOOL;
    bool b;
    if (!cond(n, b)) return false;
    out.num = b ? 1 : 0;
    return true;
  }
  return fail("that has no value"), false;
}

int Exec::edit(std::unique_ptr<EditOp> op) {
  op->session = ctx().session;
  op->player = ctx().player;
  op->task = task.id;
  if (op->verb.empty()) op->verb = src.size() > 80 ? src.substr(0, 77) + "..." : src;
  op->quiet = task.quiet;
  op->tell = teller();
  if (!op->cmdSpec && spec) op->cmdSpec = spec;
  if (op->fixed < 0 && flag("static")) op->fixed = 1;
  return host.startOp(std::move(op), task, 1.5);  // (small edits are done at once; big ones go on over frames)
}

// ------------------------------------------------------------------ CommandHost
CommandHost::CommandHost(CmdEnv& e) : env(e), blocks(e.world().reg()) {
  isDefinition = [this](const std::string& n) { return defs.count(n) > 0; };
}
CommandHost::~CommandHost() {
  if (!wanted_.empty()) env.world().setPinned({});
}

void CommandHost::preview(const Script& sc, const Ctx& ctx, std::vector<PreviewShape>& out) {
  out.clear();
  Task t;
  t.ctx = ctx;
  t.quiet = true;
  size_t total = 0;  // line points (enough to show a lot, never so many that drawing them costs)
  const size_t maxPoints = 60000;
  auto add = [&](int area, const std::vector<vec3>& L) {
    if (L.empty() || total + L.size() > maxPoints) return;
    total += L.size();
    PreviewShape ps;
    ps.area = area;
    ps.lines = L;
    out.push_back(std::move(ps));
  };
  for (const StmtP& sp : sc.stmts) {
    if (!sp || !sp->cmd) continue;
    const Stmt& st = *sp;
    auto visit = [&](const NodeP& n, uint32_t kind) {
      if (!n) return;
      Exec ex(*this, t, st);
      ex.preview = true;
      std::vector<vec3> L;
      if (n->area >= 0) {
        RegionP r;
        if (!ex.area(n, r) || !r || r->empty() || r->volume() > 64ll * 1024 * 1024) return;
        r->outline(L);
        add(n->area, L);
      } else if (kind & K_POS) {
        std::vector<Anchor> p;
        if (!ex.pos(n, p)) return;
        for (size_t k = 0; k < p.size() && k < 64; k++) {
          // the cell, and a cross through it that reaches out of it (a cell alone is small from afar)
          std::vector<vec3> c;
          RegionP one = boxRegion(p[k].cell, p[k].cell);
          one->outline(c);
          L.insert(L.end(), c.begin(), c.end());
          vec3 m = p[k].cell.f() + vec3(0.5f, 0.5f, 0.5f);
          for (int ax = 0; ax < 3; ax++) {
            vec3 d(0, 0, 0);
            d[ax] = 1.6f;
            L.push_back(m - d);
            L.push_back(m + d);
          }
        }
        add(-1, L);
      }
    };
    visit(st.object, st.cmd->object);
    for (auto& ph : st.phrases)
      if (ph.first >= 0 && ph.first < (int)st.cmd->phrases.size()) visit(ph.second, st.cmd->phrases[(size_t)ph.first].kind);
    if (st.cmd->preview) {  // where it puts things
      Exec ex(*this, t, st);
      ex.preview = true;
      std::vector<PreviewShape> more;
      st.cmd->preview(ex, st, more);
      for (auto& m : more) add(m.area, m.lines);
    }
  }
}

void CommandHost::run(const std::string& line, int player, bool chat) {
  Ctx c;
  c.player = player;
  c.session = player;
  run(line, c, chat);
}
void CommandHost::run(const std::string& line, const Ctx& ctx, bool chat) { run(line, ctx, chat, "", nullptr); }

CommandHost::RunResult CommandHost::run(const std::string& line, const Ctx& ctx, bool chat, const std::string& undoGroup,
                                        std::function<void(const Task&)> onEnd) {
  RunResult res;
  if (allowLine && !allowLine(ctx, line)) {
    res.ok = false;
    res.error = "not allowed here";
    return res;
  }
  {
    std::string who = ctx.hasSelf ? "command block at " + fmtPos(ctx.self) : "player " + std::to_string(ctx.player);
    for (auto& p : env.players())
      if (!ctx.hasSelf && p.id == ctx.player) who = p.name;
    eventLog("command", who + ": " + line);
  }
  ParseOpts o;
  o.chat = chat;
  o.isDefinition = isDefinition;
  ScriptP sc = parse(env.world().reg(), line, o);
  if (const Diag* d = sc->firstError()) {
    std::string msg = d->msg;
    if (line.size() > 60 || line.find('\n') != std::string::npos) msg += " (" + whereIn(line, d->pos, d->len) + ")";
    if (!d->fixes.empty()) {
      msg += " (did you mean ";
      for (size_t i = 0; i < d->fixes.size(); i++) msg += (i ? i + 1 == d->fixes.size() ? " or " : ", " : "") + d->fixes[i];
      msg += "?)";
    }
    tellerOf(this, ctx)(msg, 2);
    res.ok = false;
    res.error = msg;
    res.pos = d->pos;
    res.len = d->len;
    return res;
  }
  if (sc->stmts.empty()) return res;
  Session& s = session(ctx.session);
  s.history.push_back(line);
  if (s.history.size() > 200) s.history.erase(s.history.begin());
  Task& t = spawn(ctx, sc, &sc->stmts, 0, false);
  t.undoGroup = undoGroup;
  t.onEnd = std::move(onEnd);
  res.task = t.id;
  stepTask(t, env.wall() + 0.0015);  // (what is left goes on in the next frames)
  if (!stepping_) reapTasks();
  return res;
}

// tasks that have ended go, after whoever waits for them is told
void CommandHost::reapTasks() {
  if (reaping_) return;  // (a line run by whoever was told: its task is reaped later)
  struct Guard {
    bool& b;
    explicit Guard(bool& x) : b(x) { b = true; }
    ~Guard() { b = false; }
  } guard(reaping_);
  for (size_t k = 0; k < tasks_.size(); k++) {
    Task& t = *tasks_[k];
    if (!t.dead || !t.onEnd) continue;
    auto fn = std::move(t.onEnd);
    t.onEnd = nullptr;
    fn(t);  // (it may run more lines: tasks_ may grow, so by index)
  }
  tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(), [](const std::unique_ptr<Task>& x) { return x->dead && !x->onEnd; }),
               tasks_.end());
}

Task& CommandHost::spawn(const Ctx& ctx, ScriptP script, const std::vector<StmtP>* list, double wakeAt, bool quiet) {
  auto t = std::make_unique<Task>();
  t->id = nextId_++;
  t->ctx = ctx;
  t->wakeAt = wakeAt;
  t->quiet = quiet;
  t->startedAt = env.now();
  Task::Frame f;
  f.keep = script;
  f.list = list;
  t->stack.push_back(f);
  tasks_.push_back(std::move(t));
  return *tasks_.back();
}

void CommandHost::push(Task& t, const NodeP& group, Task::Frame::Kind kind, int64_t count, NodeP cond, bool until) {
  if (!group || !group->script) return;
  Task::Frame f;
  f.keep = group->script;
  f.list = &group->script->stmts;
  f.kind = kind;
  f.left = count;
  f.cond = cond;
  f.until = until;
  t.stack.push_back(f);
}

void CommandHost::report(Task& t, const std::string& msg, int kind) {
  if (kind == 2 && t.error.empty()) t.error = msg;
  tellerOf(this, t.ctx)(msg, kind);
}

int CommandHost::runStmt(Task& t, const Stmt& st) {
  if (!st.def.empty() && defs.count(st.def)) {  // a command the world was taught (define, alias)
    Exec ex(*this, t, st);
    if (!t.stack.empty() && t.stack.back().keep && st.pos >= 0 && (size_t)st.pos < t.stack.back().keep->src.size())
      ex.src = t.stack.back().keep->src.substr((size_t)st.pos, (size_t)st.len);
    int r = runDefinition(ex, st);
    if (r == RES_ERR) report(t, ex.error().empty() ? st.def + " failed" : ex.error(), 2);
    return r;
  }
  if (st.cmd && st.cmd->modRef >= 0) {  // a mod's command (game.command)
    Exec ex(*this, t, st);
    int r = runModCommand(ex, st);
    if (r == RES_ERR) report(t, ex.error().empty() ? st.cmd->name() + " failed" : ex.error(), 2);
    return r;
  }
  if (!st.cmd || !st.cmd->run) {
    report(t, st.def.empty() ? "that command cannot run" : "`" + st.def + "` is not defined", 2);
    return RES_ERR;
  }
  Exec ex(*this, t, st);
  if (!t.stack.empty() && t.stack.back().keep && st.pos >= 0 && (size_t)st.pos < t.stack.back().keep->src.size())
    ex.src = t.stack.back().keep->src.substr((size_t)st.pos, (size_t)st.len);
  int r = st.cmd->run(ex, st);
  if (r == RES_ERR) report(t, ex.error().empty() ? st.cmd->name() + " failed" : ex.error(), 2);
  return r;
}

void CommandHost::stepTask(Task& t, double deadline) {
  struct Depth {  // (a line run from inside a statement, by a mod's command: it leaves the task list as it is)
    int& d;
    explicit Depth(int& x) : d(x) { d++; }
    ~Depth() { d--; }
  } depth(stepping_);
  bool first = true;
  while (!t.dead && (first || env.wall() < deadline)) {
    first = false;
    if (t.waitOp) {
      bool running = false;
      for (auto& op : ops_)
        if (op->id == t.waitOp) running = true;
      if (running) return;
      t.waitOp = 0;
    }
    if (t.wakeAt > env.now()) return;
    if (t.stack.empty()) {
      t.dead = true;
      return;
    }
    Task::Frame& f = t.stack.back();
    if (f.pc >= f.list->size()) {
      bool again = false;
      if (f.kind == Task::Frame::REPEAT) again = --f.left > 0;
      else if (f.kind == Task::Frame::FOREVER) again = true;
      else if (f.kind == Task::Frame::WHILE) {
        Exec ex(*this, t, dummyStmt());
        bool c = false;
        if (!ex.cond(f.cond, c)) {
          report(t, ex.error(), 2);
          t.dead = true;
          return;
        }
        again = c != f.until;
      }
      if (again && f.endAt > 0 && env.now() + f.every > f.endAt) again = false;
      if (f.kind == Task::Frame::EACH && f.items) {  // the next value
        again = ++f.item < f.items->size();
        if (again) t.locals[f.var] = (*f.items)[f.item];
      }
      if (again) {
        f.pc = 0;
        if (++t.steps > maxSteps) {
          report(t, "stopped: over " + fmtCount(maxSteps) + " steps (a loop that never ends?)", 2);
          t.dead = true;
          return;
        }
        if (f.every > 0) {  // the next round when its time comes
          t.wakeAt = env.now() + f.every;
          t.steps = 0;      // (a task that repeats forever: its budget is per round)
          return;
        }
        continue;
      }
      for (auto it = f.saved.rbegin(); it != f.saved.rend(); ++it) {  // its $variables as they were
        if (it->second) t.locals[it->first] = *it->second;
        else t.locals.erase(it->first);
      }
      t.stack.pop_back();
      continue;
    }
    const Stmt& st = *(*f.list)[f.pc++];
    if (++t.steps > maxSteps) {
      report(t, "stopped: over " + fmtCount(maxSteps) + " commands ran (a loop that never ends?)", 2);
      t.dead = true;
      return;
    }
    int r = runStmt(t, st);
    if (r == RES_ERR || r == RES_STOP) {
      t.dead = true;
      return;
    }
    if (r == RES_WAIT) return;
  }
}

static void chunksOf(const Region& r, std::vector<ivec3>& out) {
  out.clear();
  if (r.empty()) return;
  ivec3 a(r.lo.x >> CS_BITS, r.lo.y >> CS_BITS, r.lo.z >> CS_BITS), b(r.hi.x >> CS_BITS, r.hi.y >> CS_BITS, r.hi.z >> CS_BITS);
  for (int y = a.y; y <= b.y; y++)
    for (int z = a.z; z <= b.z; z++)
      for (int x = a.x; x <= b.x; x++) out.push_back(ivec3(x, y, z));
}

int CommandHost::startOp(std::unique_ptr<EditOp> op, Task& t, double budgetMs) {
  op->id = nextId_++;
  if (op->record) {
    op->undo = std::make_shared<UndoRec>();
    op->undo->label = op->verb;
    // (a line's edits undo together: undo takes back all of fill ...; fill ...; a mod names a group for a build)
    op->undo->group = t.undoGroup.empty() ? "task " + std::to_string(t.id) : t.undoGroup;
  }
  if (op->area) chunksOf(*op->area, op->chunks);
  bool idle = ops_.empty();
  if (idle && work(*op, env.wall() + budgetMs / 1000.0)) {
    finishOp(*op);
    if (ops_.empty() && !wanted_.empty()) {  // (reading pinned chunks it no longer needs)
      wanted_.clear();
      wantedVersion_++;
      env.world().setPinned(wanted_);
    }
    return op->error.empty() ? RES_OK : RES_STOP;  // (finishOp said what went wrong)
  }
  t.waitOp = op->id;
  ops_.push_back(std::move(op));
  repin(*ops_.front());
  return RES_WAIT;
}

// the chunks the edit going on now needs next (the world loads them whatever the distance)
void CommandHost::repin(const EditOp& head) {
  std::vector<ivec3> want;
  if (head.area && !head.planned) {
    for (size_t k = head.next; k < head.chunks.size() && want.size() < 1024; k++) want.push_back(head.chunks[k]);
  } else {
    for (size_t k = head.next; k < head.list.size() && want.size() < 1024; k++) {
      ivec3 p = head.list[k].first;
      ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
      if (std::find(want.begin(), want.end(), c) == want.end()) want.push_back(c);
    }
  }
  if (want == wanted_) return;
  wanted_ = want;
  wantedVersion_++;
  env.world().setPinned(wanted_);
}

// Command blocks among cells an edit set: what was a command block and is not any more loses its commands, what it
// makes gets the commands it gives (running {...}) or carries (moved, copied, undone), and the undo record keeps
// both (entryChanged: a cell whose commands changed although its block did not).
void CommandHost::blockChange(EditOp& op, const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old,
                              const std::vector<uint8_t>& applied, std::vector<char>& entryChanged) {
  bool any = op.cmdSpec || !op.carry.empty() || blocks.size() > 0;
  entryChanged.assign(edits.size(), 0);
  if (!any) return;
  for (size_t i = 0; i < edits.size(); i++) {
    if (!applied[i]) continue;
    ivec3 p = edits[i].first;
    uint32_t nw = edits[i].second;
    bool isCmd = blocks.isBlock(nw);
    auto c = op.carry.empty() ? op.carry.end() : op.carry.find(p);
    bool carried = c != op.carry.end();
    if (!carried && !(isCmd && op.cmdSpec) && !blocks.near(p)) continue;
    const CmdBlock* before = blocks.get(p);
    std::shared_ptr<const CmdBlock> was = before ? std::make_shared<CmdBlock>(*before) : nullptr;
    if (!isCmd) {
      if (before) blocks.erase(p);
    } else if (carried) {
      if (c->second) blocks.set(p, *c->second);
      else if (before) blocks.erase(p);
    } else if (op.cmdSpec) {
      CmdBlock b = before ? *before : CmdBlock();
      op.cmdSpec->apply(b);
      blocks.set(p, b);
    }
    const CmdBlock* after = blocks.get(p);
    bool changed = (was != nullptr) != (after != nullptr) || (was && after && !was->sameData(*after));
    if (old[i] != nw) blocks.cellChanged(p, nw);  // (blocks next to it that run when it changes)
    if (!changed) continue;
    entryChanged[i] = 1;
    if (op.undo) {
      op.undo->cbWas.push_back({p, was});
      op.undo->cbNow.push_back({p, after ? std::make_shared<CmdBlock>(*after) : nullptr});
    }
  }
}

void CommandHost::applyEdits(EditOp& op, std::vector<std::pair<ivec3, uint32_t>>& edits) {
  if (edits.empty()) return;
  if (op.fixed >= 0) {  // (fill ... static: every block it places stays where it is)
    Registry& reg = env.world().reg();
    for (auto& e : edits)
      if (e.second) e.second = reg.withFixed(e.second, op.fixed != 0);
  }
  std::vector<uint32_t> old;
  std::vector<uint8_t> applied;
  env.world().setBulk(edits, nullptr, &applied, &old);
  std::vector<char> entryChanged;
  blockChange(op, edits, old, applied, entryChanged);
  size_t k = 0;
  int64_t entriesOnly = 0;
  for (size_t i = 0; i < edits.size(); i++) {
    if (!applied[i] || (old[i] == edits[i].second && !entryChanged[i])) continue;
    if (old[i] == edits[i].second) entriesOnly++;
    edits[k] = edits[i];
    old[k] = old[i];
    k++;
  }
  edits.resize(k);
  old.resize(k);
  if (!k) return;
  if (op.undo && op.undo->bytes() + k * (sizeof(ivec3) + 8) > undoBytesMax) {  // too big to keep
    op.undo.reset();
    op.undoDropped = true;
  }
  if (op.undo) {
    for (size_t i = 0; i < k; i++) {
      op.undo->cells.push_back(edits[i].first);
      op.undo->was.push_back(old[i]);
      op.undo->now.push_back(edits[i].second);
    }
  }
  op.changed += (int64_t)k;
  if (entriesOnly) {  // (only commands changed there: nothing for light, sand or the other players' blocks)
    size_t j = 0;
    for (size_t i = 0; i < k; i++)
      if (old[i] != edits[i].second) {
        edits[j] = edits[i];
        old[j] = old[i];
        j++;
      }
    edits.resize(j);
    old.resize(j);
    if (!j) return;
  }
  env.edited(edits, old);
}

bool CommandHost::work(EditOp& op, double deadline) {
  World& w = env.world();
  std::vector<std::pair<ivec3, uint32_t>> edits;
  auto waitFor = [&](ivec3 c) {
    (void)c;
    if (op.waitingSince < 0) op.waitingSince = env.now();
    if (env.now() - op.waitingSince > timeoutSec) {
      op.error = "the area did not load in time (it is far away or very big)";
      return true;
    }
    return false;
  };
  if (op.area && !op.planned) {
    std::unique_ptr<Reader> rd;
    if (op.area->readsWorld) rd = std::make_unique<Reader>(w);
    std::vector<uint32_t>& cells = op.cells;
    while (op.next < op.chunks.size()) {
      if (op.cancelled) return true;
      ivec3 c = op.chunks[op.next];
      if (!w.chunkReady(c)) return waitFor(c);
      op.waitingSince = -1;
      if (op.cellsOf != op.next) {  // (read once: the layers still to go are as they were)
        auto ch = w.chunk(c);
        if (!ch) return waitFor(c);
        cells.resize((size_t)CS3);
        std::lock_guard<std::mutex> l(ch->mu);
        ch->blocks.decode(cells.data());
        op.cellsOf = op.next;
      }
      if (op.area->chunksOnly) {  // (a generator: it reads whole chunks itself once they are all there)
        op.next++;
        continue;
      }
      ivec3 base = c * CS;
      ivec3 a = vmax3(op.area->lo, base), b = vmin3(op.area->hi, base + ivec3(CS - 1, CS - 1, CS - 1));
      // a few layers at a time (what changes goes to the light, the sand and the other players with each), so one
      // frame's slice stays short even when a whole chunk changes
      const int kLayers = op.plan ? CS : 4;
      int y0 = std::max(a.y, base.y + op.layer), y1 = std::min(b.y, y0 + kLayers - 1);
      edits.clear();
      for (int y = y0; y <= y1; y++)
        for (int z = a.z; z <= b.z; z++)
          for (int x = a.x; x <= b.x; x++) {
            ivec3 p(x, y, z);
            if (!op.area->contains(p, rd.get())) continue;
            uint32_t cur = cells[(size_t)cidx(x - base.x, y - base.y, z - base.z)], nw = cur;
            if (op.plan) {  // (read first)
              if (cur || op.readAir) op.read.push_back({p, cur});
              continue;
            }
            if (!op.fn(p, cur, nw) || nw == cur || nw == BlockVal::KEEP) continue;
            edits.push_back({p, nw});
          }
      if (!op.plan) applyEdits(op, edits);
      if (y1 < b.y) {
        op.layer = y1 + 1 - base.y;
      } else {
        op.layer = 0;
        op.next++;
      }
      if (env.wall() > deadline && op.next < op.chunks.size()) return false;
    }
    std::vector<uint32_t>().swap(op.cells);
    op.cellsOf = (size_t)-1;
    if (!op.plan) return true;
    // everything read: what it becomes
    op.plan(op);
    op.planned = true;
    std::vector<std::pair<ivec3, uint32_t>>().swap(op.read);
    op.next = 0;
    if (!op.error.empty() || op.list.empty()) return true;
    repin(op);
    if (env.wall() > deadline) return false;
  }
  while (op.next < op.list.size()) {
    if (op.cancelled) return true;
    size_t e = std::min(op.list.size(), op.next + 2048);
    for (size_t k = op.next; k < e; k++) {
      ivec3 p = op.list[k].first;
      ivec3 c(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS);
      if (!w.chunkReady(c)) return waitFor(c);
    }
    op.waitingSince = -1;
    edits.assign(op.list.begin() + (std::ptrdiff_t)op.next, op.list.begin() + (std::ptrdiff_t)e);
    applyEdits(op, edits);
    op.next = e;
    if (env.wall() > deadline) return op.next >= op.list.size();
  }
  return true;
}

void CommandHost::finishOp(EditOp& op) {
  op.finished = true;
  for (auto& t : tasks_)
    if (t->id == op.task) {
      t->changed += op.changed;
      if (!op.error.empty() && t->error.empty()) t->error = op.error;
    }
  if (op.undo && op.changed > 0) keepUndo(op.session, op.undo);
  if (!op.error.empty()) {
    op.tell(op.error + (op.changed ? " (" + fmtCount(op.changed) + " blocks changed; /undo takes them back)" : ""), 2);
    return;
  }
  if (op.cancelled) {
    op.tell("Cancelled after " + fmtCount(op.changed) + " blocks", 3);
    return;
  }
  if (op.applied) op.applied(op);
  if (op.done) op.done(op);
}

// One step for a session's undo (a command's, or a hand edit: a tap, a build tool's action). A record of the same
// group as the last one joins it (one line of commands, or a mod's build), so one undo takes back both.
void CommandHost::keepUndo(int sess, std::shared_ptr<UndoRec> rec) {
  if (!rec || rec->cells.empty()) return;
  {
    Session& s = session(sess);
    UndoRec* back = s.undo.empty() ? nullptr : s.undo.back().get();
    const UndoRec& r = *rec;
    if (back && back->group == r.group && !back->body && !r.body && !back->selMoved && !r.selMoved &&
        back->bytes() + r.bytes() <= undoBytesMax / 2) {
      // the same line (or mod build) as the last record: one undo takes back both
      size_t before = back->bytes();
      back->cells.insert(back->cells.end(), r.cells.begin(), r.cells.end());
      back->was.insert(back->was.end(), r.was.begin(), r.was.end());
      back->now.insert(back->now.end(), r.now.begin(), r.now.end());
      for (auto& c : r.cbWas) {  // (undo gives a command block what it had first)
        bool had = false;
        for (auto& b : back->cbWas) had |= b.first == c.first;
        if (!had) back->cbWas.push_back(c);
      }
      back->cbNow.insert(back->cbNow.end(), r.cbNow.begin(), r.cbNow.end());
      if (back->label.size() < 4 || back->label.compare(back->label.size() - 4, 4, " ...") != 0) back->label += " ...";
      s.undoBytes += back->bytes() - before;
      s.redo.clear();
    } else {
      s.undo.push_back(rec);
      s.undoBytes += rec->bytes();
      s.redo.clear();
    }
    while (!s.undo.empty() && (s.undo.size() > undoMax || (s.undoBytes > undoBytesMax && s.undo.size() > 1))) {
      s.undoBytes -= s.undo.front()->bytes();
      s.undo.pop_front();
    }
  }
}

// ------------------------------------------------------------------ command blocks
bool CommandHost::runBlock(ivec3 p, int player, int depth, int reportTo) {
  if (!blocks.isBlock(env.world().get(p))) return false;
  BlockRun r;
  r.cell = p;
  r.player = player;
  r.depth = depth;
  r.reportTo = reportTo;
  runs_.push_back(r);
  return true;
}

int CommandHost::signal(const std::string& name, int player, int depth) {
  std::string n = normName(name);
  int count = 0;
  std::vector<ivec3> cells;
  for (auto& e : blocks.all())
    if (e.second.trigger == TR_SIGNAL && e.second.signal == n) cells.push_back(e.first);
  std::sort(cells.begin(), cells.end(), [](ivec3 a, ivec3 b) { return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x; });
  for (ivec3 p : cells)
    if (runBlock(p, player, depth)) count++;
  return count;
}

void CommandHost::blockLog(ivec3 p, const std::string& text, int kind) {
  // (only while it is still a command block: what a block says after it was broken is not kept)
  if (blocks.isBlock(env.world().get(p))) blocks.log(p, text, kind);
}

void CommandHost::worldOpened() {
  for (auto& e : blocks.all())
    if (e.second.trigger == TR_LOAD) runBlock(e.first, -1, 0);
}

// a block's commands start running (as a task of their own: what they wait for does not hold up the others)
void CommandHost::startBlock(const BlockRun& r) {
  CmdBlock* b = blocks.get(r.cell);
  if (!b || !b->enabled || b->text.empty()) return;
  uint32_t s = env.world().get(r.cell);
  if (!blocks.isBlock(s)) {  // (it is not a command block any more)
    blocks.erase(r.cell);
    return;
  }
  if (b->ranTick == tick_) {  // once a tick: it runs again in the next one (requests meanwhile are one run)
    for (auto& l : later_)
      if (l.cell == r.cell) return;
    BlockRun n = r;
    n.depth = 0;
    later_.push_back(n);
    return;
  }
  if (r.depth > 64 || runsThisTick_ >= maxBlockRunsPerTick) {  // a long chain goes on next tick
    BlockRun n = r;
    n.depth = 0;
    later_.push_back(n);
    return;
  }
  b->ranTick = tick_;
  b->runs++;
  runsThisTick_++;
  blockRuns++;
  auto& pc = parsed_[r.cell];
  if (!pc.second || pc.first != b->text) {
    ParseOpts o;
    o.chat = false;
    o.isDefinition = isDefinition;
    pc.first = b->text;
    pc.second = parse(env.world().reg(), b->text, o);
  }
  ScriptP sc = pc.second;
  Ctx c;
  c.player = r.player;
  c.session = r.player >= 0 ? r.player : -1;  // (whoever set it off can undo what it did)
  c.hasSelf = true;
  c.self = r.cell;
  c.depth = r.depth;
  c.reportTo = r.reportTo;
  if (const Diag* d = sc->firstError()) {
    tellerOf(this, c)(d->msg, 2);
    return;
  }
  if (sc->stmts.empty()) return;
  Task& t = spawn(c, sc, &sc->stmts, 0, false);
  t.label = "command block at " + fmtPos(r.cell);
}

void CommandHost::drainRuns() {
  // (runs a block asks for while it runs join the queue: the loop goes on until it is empty)
  while (!runs_.empty()) {
    BlockRun r = runs_.front();
    runs_.pop_front();
    startBlock(r);
  }
}

// what sets blocks off: time, players near them, on them or touching them, a block next to them changing
void CommandHost::blockTriggers() {
  if (blocks.paused) {  // (rule command blocks off)
    blocks.takeChanged();
    return;
  }
  for (ivec3 p : blocks.takeChanged()) runBlock(p, -1, 0);
  if (blocks.size() == 0) return;
  double now = env.now();
  std::vector<PlayerInfo> ps;
  bool havePlayers = false;
  World& w = env.world();
  for (auto& e : blocks.all()) {
    const CmdBlock& b = e.second;
    if (!b.enabled || b.trigger == TR_MANUAL || b.trigger == TR_LOAD || b.trigger == TR_CHANGE || b.trigger == TR_SIGNAL) continue;
    ivec3 p = e.first;
    if (!w.chunkReady(ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS))) continue;  // (only where the world is loaded)
    CmdBlock& m = const_cast<CmdBlock&>(b);
    if (b.trigger == TR_EVERY) {
      if (m.nextAt < 0) m.nextAt = now + b.param;
      if (now >= m.nextAt) {
        m.nextAt = std::max(m.nextAt + b.param, now);  // (behind: catches up once, never in a burst)
        runBlock(p, -1, 0);
      }
      continue;
    }
    if (!havePlayers) {
      ps = env.players();
      havePlayers = true;
    }
    // who is near, on or touching it (the first one sets it off)
    int who = -1;
    vec3 c = vec3((float)p.x + 0.5f, (float)p.y + 0.5f, (float)p.z + 0.5f);
    for (auto& pl : ps) {
      bool hit = false;
      if (b.trigger == TR_NEAR || b.trigger == TR_WHILE_NEAR) {
        vec3 mid = pl.feet + vec3(0, pl.height * 0.5f, 0);
        vec3 d = mid - c;
        hit = dot(d, d) <= (float)(b.param * b.param);
      } else {
        vec3 lo = pl.feet - vec3(pl.halfWidth, 0, pl.halfWidth), hi = pl.feet + vec3(pl.halfWidth, pl.height, pl.halfWidth);
        if (b.trigger == TR_STEP) {  // standing on its top
          hit = lo.x < (float)p.x + 1 && hi.x > (float)p.x && lo.z < (float)p.z + 1 && hi.z > (float)p.z &&
                pl.feet.y >= (float)p.y + 0.5f && pl.feet.y <= (float)p.y + 1.15f && !pl.flying;
        } else {  // touching any side
          const float e = 0.08f;
          hit = lo.x < (float)p.x + 1 + e && hi.x > (float)p.x - e && lo.y < (float)p.y + 1 + e && hi.y > (float)p.y - e &&
                lo.z < (float)p.z + 1 + e && hi.z > (float)p.z - e;
        }
      }
      if (hit) {
        who = pl.id;
        break;
      }
    }
    bool in = who >= 0;
    if (b.trigger == TR_WHILE_NEAR) {
      if (in && (m.nextAt < 0 || now >= m.nextAt || !m.inside)) {
        m.nextAt = now + b.period;
        runBlock(p, who, 0);
      }
    } else if (in && !m.inside) {
      runBlock(p, who, 0);
    }
    m.inside = in;
  }
}

void CommandHost::update(double budgetMs) {
  double deadline = env.wall() + budgetMs / 1000.0;
  bool changed = false;
  tick_++;
  runsThisTick_ = 0;
  for (auto& r : later_) runs_.push_back(r);
  later_.clear();
  blockTriggers();
  watch();
  drainRuns();
  while (!ops_.empty()) {
    EditOp& op = *ops_.front();
    if (!work(op, deadline)) break;
    finishOp(op);
    if (!op.error.empty() || op.cancelled)  // what came after it does not run
      for (auto& t : tasks_)
        if (t->id == op.task) t->dead = true;
    ops_.pop_front();
    changed = true;
    if (env.wall() > deadline) break;
  }
  if (changed) {
    if (!ops_.empty()) {
      repin(*ops_.front());
    } else if (!wanted_.empty()) {
      wanted_.clear();
      wantedVersion_++;
      env.world().setPinned(wanted_);
    }
  }
  for (size_t k = 0; k < tasks_.size(); k++) {
    stepTask(*tasks_[k], deadline);
    drainRuns();  // (blocks it ran start now and run in this tick too, after it)
  }
  reapTasks();
  if (parsed_.size() > blocks.size() + 256)  // (texts of blocks that are gone)
    for (auto it = parsed_.begin(); it != parsed_.end();) it = blocks.get(it->first) ? std::next(it) : parsed_.erase(it);
}

void CommandHost::cancel(int s) {
  for (auto& op : ops_)
    if (op->session == s) op->cancelled = true;
  for (auto& t : tasks_)
    if (t->ctx.session == s) t->dead = true;
}

std::vector<ivec3> CommandHost::wantedChunks() const { return wanted_; }

bool CommandHost::kill(int id) {
  for (auto& t : tasks_)
    if (t->id == id && !t->dead) {
      t->dead = true;
      if (t->waitOp)
        for (auto& op : ops_)
          if (op->id == t->waitOp) op->cancelled = true;
      return true;
    }
  return false;
}

void CommandHost::finishAll(double maxSeconds, const std::function<void()>& pump) {
  double t0 = env.now();
  while (busy() && env.now() - t0 < maxSeconds) {
    update(50);
    if (busy() && pump) pump();
  }
}

}  // namespace cmd
