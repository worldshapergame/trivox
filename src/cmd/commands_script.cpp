// Trivox commands: teaching the world new commands and how it behaves. for each (a $variable takes each value in
// turn: places, players, the cells of an area, numbers), define (a command of your own with $arguments), alias (a
// short name for words), undefine, rule (fire burns off, liquids flow on...) and rules. What the world was taught,
// its rules and its global $variables are saved with it (commands.json).
#include <algorithm>
#include <cmath>
#include "cmd/cmdutil.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "cmd/vocab.h"
#include "world/world.h"

namespace cmd {

// ------------------------------------------------------------------ rules
const std::vector<RuleDef>& ruleList() {
  static std::vector<RuleDef> list = [] {
    std::vector<RuleDef> v = {
        {"sand falls|powders fall|gravity|sand", "sand, gravel and snow fall and pile up", true, {}},
        {"liquids flow|water flows|liquids|water|lava flows", "water, lava and oil flow and level out", true, {}},
        {"gas rises|gases rise|gas|smoke rises|smoke", "smoke and steam rise and drift", true, {}},
        {"fire burns|fire spreads|fire", "fire burns what it touches and spreads", true, {}},
        {"explosives|explosions|explosives go off|tnt", "fire, lava and blasts set explosives off", true, {}},
        {"command blocks|command blocks run|blocks run", "command blocks run on their own (every, near, on signal...)", true, {}},
        {"time passes|daylight cycle|day cycle|time", "the sun and the moon move (time stop does the same)", true, {}},
        {"survival building|survival|building survival",
         "the build tools are limited in reach: 15 voxels away, 32 a side, 1024 blocks and 8 copies at once", false, {}},
    };
    for (auto& r : v) r.nameList = splitKeys(r.names);
    return v;
  }();
  return list;
}

const RuleDef* ruleNamed(const std::string& words) {
  std::string w = normName(words);
  for (auto& r : ruleList())
    for (auto& n : r.nameList)
      if (n == w) return &r;
  return nullptr;
}

bool CommandHost::rule(const std::string& name) const {
  const RuleDef* r = ruleNamed(name);
  if (r && r->nameList[0] == "time passes") return env.world().timeCycle;  // (the world keeps it: time stop)
  auto it = rules_.find(r ? r->nameList[0] : name);
  if (it != rules_.end()) return it->second;
  return r ? r->def : true;
}

void CommandHost::setRule(const std::string& name, bool on) {
  const RuleDef* r = ruleNamed(name);
  if (!r) return;
  const std::string& n = r->nameList[0];
  if (n == "time passes") {  // (the world keeps it, as time stop and time start do)
    env.world().timeCycle = on;
    env.clockChanged();
    return;
  }
  if (on == r->def) rules_.erase(n);
  else rules_[n] = on;
  if (n == "command blocks") blocks.paused = !on;
  env.ruleChanged(n, on);
}

// ------------------------------------------------------------------ saved with the world
namespace {
Json valJson(const Val& v) {
  Json j = Json::object();
  switch (v.t) {
    case Val::NUM: j["num"] = v.num; break;
    case Val::TEXT: j["text"] = v.text; break;
    case Val::BOOL: j["bool"] = v.num != 0; break;
    case Val::POS: {
      Json a = Json::array();
      for (auto& p : v.pos) {
        Json c = Json::array();
        c.push(p.cell.x);
        c.push(p.cell.y);
        c.push(p.cell.z);
        a.push(c);
      }
      j["places"] = a;
      break;
    }
    default: return Json();  // (areas, blocks, players: only while the world is open)
  }
  return j;
}
bool jsonVal(const Json& j, Val& v) {
  v = Val();
  if (j.has("num")) { v.t = Val::NUM; v.num = j["num"].num(); return true; }
  if (j.has("text")) { v.t = Val::TEXT; v.text = j["text"].str(); return true; }
  if (j.has("bool")) { v.t = Val::BOOL; v.num = j["bool"].boolean() ? 1 : 0; return true; }
  if (j.has("places")) {
    v.t = Val::POS;
    for (auto& c : j["places"].a)
      if (c.size() == 3) v.pos.push_back(Anchor::at(ivec3(c[(size_t)0].i(), c[(size_t)1].i(), c[(size_t)2].i())));
    return true;
  }
  return false;
}
}  // namespace

Json CommandHost::stateJson() const {
  Json j = Json::object();
  Json d = Json::array();
  for (auto& e : defs) {
    const Definition& df = e.second;
    Json o = Json::object();
    o["name"] = df.name;
    if (df.alias) o["alias"] = true;
    if (!df.params.empty()) {
      Json ps = Json::array();
      for (auto& p : df.params) ps.push(p);
      o["params"] = ps;
    }
    o["body"] = df.body;
    d.push(o);
  }
  j["definitions"] = d;
  Json r = Json::object();
  for (auto& e : rules_) r[e.first] = e.second;
  j["rules"] = r;
  Json g = Json::object();
  for (auto& e : globals_) {
    Json v = valJson(e.second);
    if (!v.isNull()) g[e.first] = v;
  }
  j["globals"] = g;
  worldNamesJson(*this, j);
  return j;
}

void CommandHost::clearState() {
  defs.clear();
  for (auto& e : std::map<std::string, bool>(rules_)) setRule(e.first, !e.second);  // (back to the default)
  rules_.clear();
  globals_.clear();
  worldNamesClear(*this);
  if (onDefsChanged) onDefsChanged();
}

void CommandHost::loadState(const Json& j) {
  defs.clear();
  for (auto& o : j["definitions"].a) {
    Definition df;
    df.name = normName(o["name"].str());
    df.alias = o["alias"].boolean();
    for (auto& p : o["params"].a) df.params.push_back(p.str());
    df.body = o["body"].str();
    if (df.name.empty() || df.name.find(' ') != std::string::npos || command(df.name)) continue;
    defs[df.name] = df;
  }
  for (auto& e : j["rules"].o) setRule(e.first, e.second.boolean(true));
  for (auto& e : j["globals"].o) {
    Val v;
    if (jsonVal(e.second, v)) globals_[e.first] = v;
  }
  worldNamesLoad(*this, j);
  if (onDefsChanged) onDefsChanged();
}

namespace {

// a taught command's name as it is typed: big tree is stored as "big tree" (names keep _, - and spaces alike), so
// big_tree runs it
std::string typedName(const std::string& name) {
  std::string s = name;
  for (char& c : s)
    if (c == ' ') c = '_';
  return s;
}

std::string defUsage(const Definition& d) {
  std::string s = typedName(d.name);
  for (auto& p : d.params) s += " <$" + p + ">";
  return s;
}

ScriptP parseBody(Exec& ex, const std::string& text) {
  ParseOpts o;
  o.chat = false;
  o.isDefinition = ex.host.isDefinition;
  return parse(ex.reg, text, o);
}

// ------------------------------------------------------------------ for each
int runForEach(Exec& ex, const Stmt& st) {
  if (!st.object || st.object->k != N::Var)
    return ex.fail("for each $name in <places, players or an area> { ... } (or from 1 to 10)"), RES_ERR;
  NodeP g = ex.ph("do");
  if (!g || !g->script) return ex.fail("for each $" + st.object->s + " ... what? ({ commands })"), RES_ERR;
  const size_t kMax = 100000;
  auto items = std::make_shared<std::vector<Val>>();
  if (NodeP from = ex.ph("from")) {
    double a, b, step = 1;
    NodeP to = ex.ph("to");
    if (!to) return ex.fail("for each $" + st.object->s + " from 1 to 10 (to what?)"), RES_ERR;
    if (!ex.num(from, a) || !ex.num(to, b)) return RES_ERR;
    if (NodeP sp = ex.ph("step"))
      if (!ex.num(sp, step)) return RES_ERR;
    if (step == 0) return ex.fail("a step of 0 never gets there"), RES_ERR;
    step = std::fabs(step) * (b < a ? -1 : 1);  // (from 10 to 1 counts down)
    double n = std::floor((b - a) / step + 1e-9) + 1;
    if (n > (double)kMax) return ex.fail("that is " + fmtCount((int64_t)n) + " rounds: " + fmtCount((int64_t)kMax) + " at most"), RES_ERR;
    for (int64_t k = 0; k < (int64_t)n; k++) {
      Val v;
      v.t = Val::NUM;
      v.num = a + (double)k * step;
      items->push_back(v);
    }
  } else if (NodeP in = ex.ph("in")) {
    std::vector<int> ids;
    bool playersNode = in->k == N::PMe || in->k == N::PName || in->k == N::PAll || in->k == N::POthers ||
                       in->k == N::PNearest || in->k == N::PWithin;
    Val* var = in->k == N::Var ? ex.var(in->s) : nullptr;
    if (in->k == N::Var && !var) return ex.fail("$" + in->s + " has no value yet"), RES_ERR;
    if (playersNode || (var && var->t == Val::PLAYERS)) {
      if (!ex.players(in, ids)) return RES_ERR;
      for (int id : ids) {
        Val v;
        v.t = Val::PLAYERS;
        v.players = {id};
        items->push_back(v);
      }
    } else if (var && var->t == Val::POS) {
      for (auto& a : var->pos) {
        Val v;
        v.t = Val::POS;
        v.pos = {a};
        items->push_back(v);
      }
    } else if (var && var->t == Val::NUM) {
      return ex.fail("for each needs many values: $" + in->s + " is one number (for each $i from 1 to $" + in->s + ")"), RES_ERR;
    } else {
      RegionP r;
      if (!ex.target(in, r)) return RES_ERR;
      if (r->empty()) return RES_OK;
      Reader& rd = ex.reader();
      for (int y = r->lo.y; y <= r->hi.y; y++)
        for (int z = r->lo.z; z <= r->hi.z; z++)
          for (int x = r->lo.x; x <= r->hi.x; x++) {
            ivec3 p(x, y, z);
            if (!r->contains(p, &rd)) continue;
            if (items->size() >= kMax)
              return ex.fail("over " + fmtCount((int64_t)kMax) + " places: for each takes a smaller area"), RES_ERR;
            Val v;
            v.t = Val::POS;
            v.pos = {Anchor::at(p)};
            items->push_back(v);
          }
      if (rd.missing) return ex.fail("part of that area is not loaded yet (go closer, or try again)"), RES_ERR;
    }
  } else {
    return ex.fail("for each $" + st.object->s + " in what? (in everyone, in ice within 10, in selection, from 1 to 10)"), RES_ERR;
  }
  if (items->empty()) return RES_OK;
  if (ex.task.stack.size() > 256) return ex.fail("commands inside commands more than 256 deep"), RES_ERR;
  ex.host.push(ex.task, g, Task::Frame::EACH, 0, nullptr, false);
  Task::Frame& f = ex.task.stack.back();
  f.items = items;
  f.item = 0;
  f.var = st.object->s;
  auto it = ex.task.locals.find(f.var);
  f.saved.push_back({f.var, it == ex.task.locals.end() ? nullptr : std::make_shared<Val>(it->second)});
  ex.task.locals[f.var] = (*items)[0];
  return RES_PUSH;
}

// ------------------------------------------------------------------ define, alias, undefine
bool nameFree(Exec& ex, const std::string& name) {
  if (name.empty()) return ex.fail("what is it called? (define tower $h { ... })"), false;
  if (command(name)) return ex.fail("`" + typedName(name) + "` is a command already: call yours something else"), false;
  return true;
}

int runDefine(Exec& ex, const Stmt& st) {
  std::string name;
  if (!st.object || !ex.text(st.object, name)) return ex.fail("define <name> [$arguments] { commands }"), RES_ERR;
  name = normName(name);
  if (!nameFree(ex, name)) return RES_ERR;
  NodeP g = ex.ph("do");
  if (!g || !g->script) return ex.fail("define " + name + " ... { what it does }"), RES_ERR;
  Definition d;
  d.name = name;
  for (auto& a : st.args)
    if (a && a->k == N::Var) d.params.push_back(a->s);
  d.body = g->s;  // (the text between its braces)
  bool had = ex.host.defs.count(name) > 0;
  ex.host.defs[name] = d;
  if (ex.host.onDefsChanged) ex.host.onDefsChanged();
  ex.out((had ? "Changed " : "Defined ") + defUsage(d) + ": type /" + typedName(name) + (d.params.empty() ? "" : " and its values") +
             " to run it",
         1);
  return RES_OK;
}

int runAlias(Exec& ex, const Stmt& st) {
  std::string name;
  if (!st.object || !ex.text(st.object, name)) return ex.fail("alias <name> = <words> (alias ss = sphere of stone)"), RES_ERR;
  name = normName(name);
  if (!nameFree(ex, name)) return RES_ERR;
  NodeP v = ex.ph("as");
  std::string body;
  if (v && v->k == N::Group) body = v->s;
  else if (!v || !ex.text(v, body)) return ex.fail("alias " + name + " = what? (the words it stands for)"), RES_ERR;
  while (!body.empty() && body[0] == '/') body.erase(0, 1);
  if (body.empty()) return ex.fail("alias " + name + " = what? (the words it stands for)"), RES_ERR;
  Definition d;
  d.name = name;
  d.body = body;
  d.alias = true;
  bool had = ex.host.defs.count(name) > 0;
  ex.host.defs[name] = d;
  if (ex.host.onDefsChanged) ex.host.onDefsChanged();
  ex.out(std::string(had ? "Changed " : "Made ") + "/" + typedName(name) + " = " + body, 1);
  return RES_OK;
}

int runUndefine(Exec& ex, const Stmt& st) {
  std::string name;
  if (!st.object || !ex.text(st.object, name)) return ex.fail("undefine <name>"), RES_ERR;
  name = normName(name);
  if (name == "all" || name == "everything") {
    size_t n = ex.host.defs.size();
    ex.host.defs.clear();
    if (ex.host.onDefsChanged) ex.host.onDefsChanged();
    ex.out("Forgot " + plural((int64_t)n, "definition", "definitions"), 1);
    return RES_OK;
  }
  if (!ex.host.defs.erase(name)) return ex.fail("`" + typedName(name) + "` is not defined"), RES_ERR;
  if (ex.host.onDefsChanged) ex.host.onDefsChanged();
  ex.out("Forgot /" + typedName(name), 1);
  return RES_OK;
}

int runDefinitions(Exec& ex, const Stmt&) {
  if (ex.host.defs.empty()) {
    ex.out("Nothing is defined yet (define tower $h { ... }, alias ss = sphere of stone)", 0);
    return RES_OK;
  }
  ex.out("Defined:", 0);
  for (auto& e : ex.host.defs) {
    const Definition& d = e.second;
    std::string b = d.body;
    for (char& c : b)
      if (c == '\n') c = ' ';
    if (b.size() > 60) b = b.substr(0, 57) + "...";
    ex.out("  " + (d.alias ? typedName(d.name) + " = " + b : defUsage(d) + " { " + b + " }"), 0);
  }
  return RES_OK;
}

// ------------------------------------------------------------------ rules
bool boolOf(const std::string& w, bool& v) {
  if (w == "on" || w == "yes" || w == "true" || w == "enabled" || w == "allowed") { v = true; return true; }
  if (w == "off" || w == "no" || w == "false" || w == "disabled" || w == "stopped") { v = false; return true; }
  return false;
}

// building survival|creative: the rule survival building, in words
int runBuilding(Exec& ex, const Stmt& st) {
  const char* rn = "survival building";
  if (!st.object) {
    ex.out(ex.host.rule(rn) ? "Building: survival (15 voxels away, 32 a side, 1024 blocks and 8 copies at once)"
                            : "Building: creative (no limits)", 0);
    return RES_OK;
  }
  std::string text;
  if (!ex.text(st.object, text)) return ex.fail("building survival|creative"), RES_ERR;
  const std::string w = normName(text);
  bool surv;
  if (w == "survival" || w == "limited" || w == "survival mode") surv = true;
  else if (w == "creative" || w == "unlimited" || w == "creative mode") surv = false;
  else return ex.fail("building survival|creative (not `" + w + "`)"), RES_ERR;
  ex.host.setRule(rn, surv);
  ex.out(surv ? "Building: survival. Every tool is there, limited in reach: 15 voxels away, 32 a side, 1024 blocks "
                "and 8 copies at once"
              : "Building: creative (no limits)", 1);
  return RES_OK;
}

int runRule(Exec& ex, const Stmt& st) {
  std::string text;
  if (!st.object || !ex.text(st.object, text)) return ex.fail("rule <name> on|off (rules lists them)"), RES_ERR;
  std::vector<std::string> w;
  {
    std::string cur;
    for (char c : normName(text) + " ") {
      if (c == ' ') {
        if (!cur.empty()) w.push_back(cur);
        cur.clear();
      } else {
        cur += c;
      }
    }
  }
  bool on = true, set = false, toggle = false;
  if (!w.empty() && boolOf(w.back(), on)) {
    set = true;
    w.pop_back();
  } else if (!w.empty() && w.back() == "toggle") {
    toggle = set = true;
    w.pop_back();
  }
  std::string name;
  for (auto& x : w) name += (name.empty() ? "" : " ") + x;
  const RuleDef* r = ruleNamed(name);
  if (!r) {
    std::string all;
    for (auto& d : ruleList()) all += (all.empty() ? "" : ", ") + d.nameList[0];
    return ex.fail("no rule is called `" + name + "` (rules: " + all + ")"), RES_ERR;
  }
  const std::string& n = r->nameList[0];
  if (toggle) on = !ex.host.rule(n);
  if (!set) {
    ex.out("Rule " + n + ": " + (ex.host.rule(n) ? "on" : "off") + " (" + r->help + ")", 0);
    return RES_OK;
  }
  ex.host.setRule(n, on);
  ex.out("Rule " + n + ": " + (on ? "on" : "off"), 1);
  return RES_OK;
}

int runRules(Exec& ex, const Stmt&) {
  ex.out("Rules of this world (rule <name> on|off):", 0);
  for (auto& r : ruleList()) {
    const std::string& n = r.nameList[0];
    bool on = ex.host.rule(n);
    ex.out("  " + n + ": " + (on ? "on" : "off") + (on != r.def ? " (changed)" : "") + " - " + r.help, 0);
  }
  return RES_OK;
}

}  // namespace

// a command the world was taught, run: its $arguments get the values written after its name (an alias: its words
// with what follows the name added)
int runDefinition(Exec& ex, const Stmt& st) {
  auto it = ex.host.defs.find(st.def);
  if (it == ex.host.defs.end()) return ex.fail("`" + typedName(st.def) + "` is not defined"), RES_ERR;
  Definition& d = it->second;
  if (ex.task.stack.size() > 256) return ex.fail("commands inside commands more than 256 deep (" + typedName(d.name) + " runs itself?)"), RES_ERR;
  if (d.alias) {
    std::string rest;
    if (st.verbLen > 0) {
      size_t from = (size_t)std::max(0, st.verbPos + st.verbLen - st.pos);
      if (from < ex.src.size()) rest = ex.src.substr(from);
    }
    std::string line = d.body + rest;
    ScriptP sc = parseBody(ex, line);
    if (const Diag* e = sc->firstError()) return ex.fail("in /" + typedName(d.name) + " (" + line + "): " + e->msg), RES_ERR;
    auto n = std::make_shared<Node>();
    n->k = N::Group;
    n->script = sc;
    ex.host.push(ex.task, n, Task::Frame::SEQ, 0, nullptr, false);
    return RES_PUSH;
  }
  if (!d.parsed) {
    d.parsed = parseBody(ex, d.body);
    if (const Diag* e = d.parsed->firstError()) {
      std::string msg = "in the definition of " + typedName(d.name) + ": " + e->msg + " (" + whereIn(d.body, e->pos, e->len) + ")";
      d.parsed.reset();
      return ex.fail(msg), RES_ERR;
    }
  }
  if (st.args.size() > d.params.size())
    return ex.fail(typedName(d.name) + " takes " + plural((int64_t)d.params.size(), "value", "values") + ": " + defUsage(d)), RES_ERR;
  std::vector<Val> vals(st.args.size());
  for (size_t k = 0; k < st.args.size(); k++)
    if (!ex.any(st.args[k], vals[k])) return RES_ERR;
  auto n = std::make_shared<Node>();
  n->k = N::Group;
  n->script = d.parsed;
  ex.host.push(ex.task, n, Task::Frame::SEQ, 0, nullptr, false);
  Task::Frame& f = ex.task.stack.back();
  for (size_t k = 0; k < d.params.size(); k++) {
    const std::string& p = d.params[k];
    auto old = ex.task.locals.find(p);
    f.saved.push_back({p, old == ex.task.locals.end() ? nullptr : std::make_shared<Val>(old->second)});
    if (k < vals.size()) ex.task.locals[p] = vals[k];
    else ex.task.locals.erase(p);  // (not given: no value)
  }
  return RES_PUSH;
}

void addScriptCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef c) { out.push_back(std::move(c)); };
  {
    CmdDef c;
    c.names = "for each|foreach|for every|for all|for";
    c.group = "Scripting";
    c.help = "runs commands once for each place, player, cell of an area or number, with a $variable set to it";
    c.object = K_VAR;
    c.objectRequired = true;
    c.objectHelp = "$name";
    c.phrases = {P("in|of|among|over|across", K_TARGET | K_PLAYERS, false, false, "places, players or an area"),
                 P("from", K_NUM, false, false, "first number"), P("to|through|up to|down to", K_NUM, false, false, "last number"),
                 P("step|by|every", K_NUM, false, false, "step"), P("do", K_GROUP, true, true, "{ commands }")};
    c.examples = {"for each $p in everyone { place glass under $p }", "for each $i from 1 to 10 { place stone at there + $i up }",
                  "for each $c in tnt within 20 { place glass above $c }", "for each $x from 0 to 30 step 5 { say $x }"};
    c.more = "In an area it takes every cell (100,000 at most); with ice within 10, only the cells that are ice. The "
             "$variable has its old value again afterwards.";
    c.run = runForEach;
    add(c);
  }
  {
    CmdDef c;
    c.names = "define|def|teach|new command";
    c.group = "Scripting";
    c.help = "makes a command of your own: its name, its $values, then what it does in { }";
    c.object = K_NAME;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.phrases = {P("do", K_GROUP, true, true, "{ commands }")};
    c.examples = {"define tower $h { cylinder of stone radius 3 height $h at there; dome of glass radius 3 at there + $h up }",
                  "define lamp { place lamp_warm at there }", "define spire($h, $what) { fill from there to there + $h up with $what }",
                  "define stone_wall $h do { fill from there to there + 9 east + $h up with stone }"};
    c.more = "Then /tower 20 runs it, with $h = 20. A name is one word, and it may have _ or - in it (stone_wall, "
             "big-tree): they are the same in names, so stone_wall and stone-wall are one command. Definitions are saved "
             "with the world; undefine forgets one and definitions lists them.";
    c.run = runDefine;
    add(c);
  }
  {
    CmdDef c;
    c.names = "alias";
    c.group = "Scripting";
    c.help = "a short name for words: what you type after it is added to them";
    c.object = K_NAME;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.phrases = {P("as|=|means|for|is", K_TEXT | K_GROUP, true, true, "the words")};
    c.examples = {"alias ss = sphere of stone", "alias day = time noon", "alias home { tp me to spawn; say home }"};
    c.more = "With alias ss = sphere of stone, /ss radius 5 runs sphere of stone radius 5.";
    c.run = runAlias;
    add(c);
  }
  {
    CmdDef c;
    c.names = "undefine|undef|forget|unalias";
    c.group = "Scripting";
    c.help = "forgets a command you defined (or all of them)";
    c.object = K_NAME;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.examples = {"undefine tower", "undefine all"};
    c.run = runUndefine;
    add(c);
  }
  {
    CmdDef c;
    c.names = "definitions|defined|aliases|my commands";
    c.group = "Scripting";
    c.help = "lists the commands this world was taught (define, alias)";
    c.examples = {"definitions"};
    c.run = runDefinitions;
    add(c);
  }
  {
    CmdDef c;
    c.names = "rule|gamerule|set rule";
    c.group = "Player & world";
    c.help = "turns a rule of the world on or off (sand falls, liquids flow, gas rises, fire burns, explosives, command "
             "blocks, time passes, survival building)";
    c.object = K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "rule and on/off";
    c.examples = {"rule fire burns off", "rule liquids flow off", "rule explosives off", "rule sand falls on", "rule time passes"};
    c.more = "Rules are saved with the world. A rule alone says whether it is on.";
    c.run = runRule;
    add(c);
  }
  {
    CmdDef c;
    c.names = "building|set building|building mode";
    c.group = "Player & world";
    c.help = "survival or creative building: in survival every build tool is there, limited in reach (15 voxels away, "
             "32 a side, 1024 blocks and 8 copies at once)";
    c.object = K_TEXT;
    c.objectHelp = "survival or creative";
    c.examples = {"building survival", "building creative", "building"};
    c.more = "The same as rule survival building on|off, and the World tab's switch. It is the world's: saved with it, "
             "and in a shared game the host's, who checks everyone's building.";
    c.run = runBuilding;
    add(c);
  }
  {
    CmdDef c;
    c.names = "rules|gamerules";
    c.group = "Player & world";
    c.help = "lists the rules of this world and whether each is on";
    c.examples = {"rules"};
    c.run = runRules;
    add(c);
  }
}


// ------------------------------------------------------------------ a mod's command (game.command)
namespace {
Json cellJson(ivec3 p) {
  Json a = Json::array();
  a.push((double)p.x);
  a.push((double)p.y);
  a.push((double)p.z);
  return a;
}
// a phrase's value as its Lua function gets it: numbers, {x, y, z} places, {lo=, hi=} areas, player names, block
// states, text
bool modValue(Exec& ex, const NodeP& n, uint32_t kind, Json& out) {
  if ((kind & K_GROUP) && n->k == N::Group) {
    out = n->s;
    return true;
  }
  if (kind & K_NUM) {
    double v;
    if (!ex.num(n, v)) return false;
    out = v;
    return true;
  }
  if (kind & K_DURATION) {
    double v;
    if (!ex.seconds(n, v)) return false;
    out = v;
    return true;
  }
  if (kind & K_ANGLE) {
    double v;
    if (!ex.degrees(n, v)) return false;
    out = v;
    return true;
  }
  if (kind & K_SIZE) {
    double v[3];
    int c = 0;
    if (!ex.size(n, v, c)) return false;
    out = Json::array();
    for (int i = 0; i < c; i++) out.push(v[i]);
    return true;
  }
  if (kind & K_POS) {
    std::vector<Anchor> v;
    if (!ex.pos(n, v)) return false;
    if (v.size() == 1) {
      out = cellJson(v[0].cell);
    } else {
      out = Json::array();
      for (auto& a : v) out.push(cellJson(a.cell));
    }
    return true;
  }
  if (kind & (K_AREA | K_TARGET)) {
    RegionP r;
    FilterP f;
    if (!((kind & K_TARGET) ? ex.target(n, r, &f) : ex.area(n, r))) return false;
    out = Json::object();
    out["lo"] = cellJson(r->lo);
    out["hi"] = cellJson(r->hi);
    if (f) out["filter"] = f->describe(ex.reg);
    return true;
  }
  if (kind & K_PLAYERS) {
    std::vector<int> ids;
    if (!ex.players(n, ids)) return false;
    out = Json::array();
    for (int id : ids) {
      PlayerInfo p;
      if (ex.playerInfo(id, p)) out.push(p.name);
    }
    return true;
  }
  if (kind & K_BLOCK) {
    BlockP b;
    if (!ex.block(n, b)) return false;
    out = Json::object();
    out["state"] = (double)(b->air ? 0 : b->state);
    out["name"] = b->describe(ex.reg);
    return true;
  }
  if (kind & K_FILTER) {
    FilterP f;
    if (!ex.filter(n, f)) return false;
    out = f ? f->describe(ex.reg) : std::string("anything");
    return true;
  }
  if (kind & (K_BOOL | K_COND)) {
    bool b;
    if (!ex.cond(n, b)) return false;
    out = b;
    return true;
  }
  if (kind & K_DIR) {
    ivec3 d;
    if (!ex.dir(n, d)) return false;
    out = cellJson(d);
    return true;
  }
  std::string t;
  if ((kind & (K_TEXT | K_WORD | K_NAME)) && ex.text(n, t)) {
    out = t;
    return true;
  }
  Val v;
  if (!ex.any(n, v)) return false;
  if (v.t == Val::NUM) out = v.num;
  else if (v.t == Val::BOOL) out = v.num != 0;
  else out = v.t == Val::TEXT ? v.text : v.show(ex.reg);
  return true;
}
}  // namespace

int runModCommand(Exec& ex, const Stmt& st) {
  const CmdDef& d = *st.cmd;
  if (!g_modCommand) return ex.fail("the mod that added `" + d.name() + "` is not running"), RES_ERR;
  Json ctx = Json::object();
  PlayerInfo me;
  if (ex.runner(me)) {
    ctx["player"] = me.name;
    ctx["id"] = (double)me.id;
    Json f = Json::array();
    f.push((double)me.feet.x);
    f.push((double)me.feet.y);
    f.push((double)me.feet.z);
    ctx["pos"] = f;
  }
  if (ex.ctx().hasSelf) ctx["self"] = cellJson(ex.ctx().self);
  Anchor th;
  if (ex.there(th, true)) ctx["there"] = cellJson(th.cell);
  ctx["line"] = ex.src;
  Json args = Json::object();
  if (st.object) {
    Json v;
    if (!modValue(ex, st.object, d.object, v)) return RES_ERR;
    args["object"] = v;
  }
  for (size_t i = 0; i < d.phrases.size(); i++)
    if (NodeP n = st.phrase((int)i)) {
      Json v;
      if (!modValue(ex, n, d.phrases[i].kind, v)) return RES_ERR;
      args[d.phrases[i].name().empty() ? std::string("value") : d.phrases[i].name()] = v;
    }
  Json flags = Json::object();
  for (size_t f = 0; f < d.flagList.size(); f++)
    if (st.flag((int)f) && !d.flagList[f].empty()) flags[d.flagList[f][0]] = true;
  args["flags"] = flags;
  std::string said, err;
  if (!g_modCommand(d, ctx, args, said, err)) return ex.fail(err.empty() ? d.name() + " failed" : err), RES_ERR;
  if (!said.empty()) ex.out(said, 1);
  return RES_OK;
}

}  // namespace cmd
