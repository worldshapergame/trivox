// Trivox commands: command blocks. Running them (run block at there, run command blocks within 10, run self),
// signals (signal door: every block listening for it runs), and what they hold: set commands of there to { ... },
// set trigger of there to every 2 s, enable, disable, output of there. Commands that make blocks give command blocks
// their commands as they make them (place command block at there running { ... } every 5 s): see host.cpp.
#include <algorithm>
#include "cmd/cmdutil.h"
#include "cmd/lexer.h"
#include "cmd/parser.h"
#include "cmd/vocab.h"
#include "world/world.h"

namespace cmd {
namespace {

// The command blocks a statement is about: the area or place it names (every command block in it), else this
// block (in a command block) or the one you look at. anyBlock: every command block, else only ones that have
// commands (running needs some).
bool isFilterNode(const NodeP& n) {
  return n && (n->k == N::FTex || n->k == N::FModel || n->k == N::FBoth || n->k == N::FProp || n->k == N::FNot || n->k == N::FOr);
}
bool blockCells(Exec& ex, const Stmt& st, std::vector<ivec3>& out, std::string& where, bool anyBlock) {
  out.clear();
  CmdBlocks& cb = ex.host.blocks;
  NodeP obj = st.object, at = ex.ph("at");
  if (!obj && !at) {
    ivec3 p;
    if (ex.ctx().hasSelf) {
      p = ex.ctx().self;
      where = "this command block";
    } else {
      Anchor a;
      if (!ex.there(a)) return false;
      p = a.cell;
      where = "the block at " + fmtPos(p);
    }
    uint32_t s = ex.reader().get(p);
    if (!cb.isBlock(s)) {
      ex.fail(where + " is not a command block (" + (s ? stateWords(ex.reg, s) : std::string("air")) +
              "): a command block is any block made of command");
      return false;
    }
    out.push_back(p);
    return true;
  }
  RegionP area;
  FilterP f;
  if (obj && obj->k == N::Matching) {  // command blocks within 10
    if (!ex.filter(obj->kid(0), f)) return false;
    NodeP an = obj->kid(1) ? obj->kid(1) : at;
    if (an) {
      if (!ex.area(an, area)) return false;
    } else {
      area = ex.defaultArea(where);
    }
  } else if (isFilterNode(obj)) {  // command blocks in selection
    if (!ex.filter(obj, f)) return false;
    if (at) {
      if (!ex.area(at, area)) return false;
    } else {
      area = ex.defaultArea(where);
    }
  } else {
    if (!ex.area(obj ? obj : at, area)) return false;
    if (obj && at) {
      RegionP b;
      if (!ex.area(at, b)) return false;
      area = intersectRegion(area, b);
    }
  }
  if (!area || area->empty()) return ex.fail("that area is empty"), false;
  if (where.empty()) where = area->describe();
  if (!f && area->lo == area->hi) {  // one block: it has to be a command block
    uint32_t s = ex.reader().get(area->lo);
    if (!cb.isBlock(s))
      return ex.fail("the block at " + fmtPos(area->lo) + " is not a command block (" +
                     (s ? stateWords(ex.reg, s) : std::string("air")) + "): a command block is any block made of command"), false;
    out.push_back(area->lo);
    where = "the block at " + fmtPos(area->lo);
    return true;
  }
  if (f) area = filterRegion(area, f, true);
  if (!anyBlock && area->volume() > 4096) {  // (only blocks with commands can run: the list is quicker)
    for (ivec3 p : cb.inBox(area->lo, area->hi))
      if (area->contains(p, &ex.reader()) && cb.isBlock(ex.reader().get(p))) out.push_back(p);
    return true;
  }
  if (area->volume() > 8ll * 1024 * 1024) return ex.fail("that area is too big to look through for command blocks"), false;
  Reader& rd = ex.reader();
  for (int y = area->lo.y; y <= area->hi.y; y++)
    for (int z = area->lo.z; z <= area->hi.z; z++)
      for (int x = area->lo.x; x <= area->hi.x; x++) {
        ivec3 p(x, y, z);
        if (!area->contains(p, &rd)) continue;
        if (cb.isBlock(rd.get(p))) out.push_back(p);
      }
  return true;
}

std::string blocksWord(size_t n) { return plural((int64_t)n, "command block", "command blocks"); }

// ------------------------------------------------------------------ running
int runBlockCmd(Exec& ex, const Stmt& st) {
  const std::string& v = st.verb;
  bool self = v.find("self") != std::string::npos || v.find("itself") != std::string::npos || v.find("this") != std::string::npos;
  std::vector<ivec3> cells;
  std::string where;
  if (self) {
    if (!ex.ctx().hasSelf) return ex.fail("run self works in a command block (it runs that block again)"), RES_ERR;
    cells.push_back(ex.ctx().self);
  } else if (!blockCells(ex, st, cells, where, false)) {
    return RES_ERR;
  }
  if (cells.empty()) return ex.fail("there are no command blocks in " + where), RES_ERR;
  if (cells.size() > 100000) return ex.fail("that is " + fmtCount((int64_t)cells.size()) + " command blocks: run fewer at once"), RES_ERR;
  // who set it off goes on (a block run by a block that a player stepped on: that player); who hears it too
  int reportTo = ex.ctx().hasSelf ? ex.ctx().reportTo : ex.ctx().player;
  int n = 0, empty = 0;
  for (ivec3 p : cells) {
    const CmdBlock* b = ex.host.blocks.get(p);
    if (!b || b->text.empty()) {
      empty++;
      continue;
    }
    if (ex.host.runBlock(p, ex.ctx().player, ex.ctx().depth + 1, reportTo)) n++;
  }
  if (!ex.ctx().hasSelf) {
    if (!n) return ex.fail(cells.size() == 1 ? "it has no commands yet (set commands of there to { ... })" : "none of them has commands yet"), RES_ERR;
    ex.out("Running " + blocksWord((size_t)n) + (empty ? " (" + std::to_string(empty) + " with no commands)" : ""), 1);
  }
  return RES_OK;
}

int runSignal(Exec& ex, const Stmt& st) {
  std::string name;
  if (!ex.text(st.object, name)) return RES_ERR;
  name = normName(name);
  if (name.empty()) return ex.fail("signal <name>: blocks that run on signal <name> run"), RES_ERR;
  int n = ex.host.signal(name, ex.ctx().player, ex.ctx().depth + 1);
  if (!ex.ctx().hasSelf) ex.out("Signal " + name + ": " + (n ? blocksWord((size_t)n) + " listening" : "no command block listens for it"), n ? 1 : 3);
  return RES_OK;
}

// ------------------------------------------------------------------ what they hold
// changes what command blocks hold, as an edit (undo puts it back): each block's data goes through `change`
int changeBlocks(Exec& ex, const std::vector<ivec3>& cells, const std::function<void(CmdBlock&)>& change, const std::string& done) {
  Edits list;
  Carry carry;
  Reader& rd = ex.reader();
  for (ivec3 p : cells) {
    const CmdBlock* b = ex.host.blocks.get(p);
    auto nb = std::make_shared<CmdBlock>(b ? *b : CmdBlock());
    change(*nb);
    list.push_back({p, rd.get(p)});  // (the block stays as it is)
    carry[p] = nb;
  }
  Teller tell = ex.teller();
  return startList(ex, std::move(list), [tell, done](EditOp& op) {
    if (!tell.any() || op.quiet) return;
    tell(op.changed ? done : "Nothing to change", 1);
  }, true, std::move(carry));
}

int runSetCommands(Exec& ex, const Stmt& st) {
  std::vector<ivec3> cells;
  std::string where;
  if (!blockCells(ex, st, cells, where, true)) return RES_ERR;
  if (cells.empty()) return ex.fail("there are no command blocks in " + where), RES_ERR;
  NodeP to = ex.ph("to");
  std::string text;
  if (!to) return ex.fail("set commands of <place> to { commands }"), RES_ERR;
  if (to->k == N::Group) text = to->s;
  else if (!ex.text(to, text)) return RES_ERR;
  if (text.size() > CMD_TEXT_MAX) return ex.fail("a command block holds at most 16 MB of commands"), RES_ERR;
  // (the commands are checked now: a block that would only fail when it runs says so here instead)
  ParseOpts o;
  o.chat = false;
  o.isDefinition = ex.host.isDefinition;
  ScriptP sc = parse(ex.reg, text, o);
  if (const Diag* d = sc->firstError()) return ex.fail("in the commands: " + d->msg), RES_ERR;
  std::string done = (cells.size() == 1 ? "Set the commands of " + where : "Set the commands of " + blocksWord(cells.size()) + " in " + where);
  return changeBlocks(ex, cells, [text](CmdBlock& b) { b.text = text; }, done);
}

int runSetTrigger(Exec& ex, const Stmt& st) {
  std::vector<ivec3> cells;
  std::string where;
  if (!blockCells(ex, st, cells, where, true)) return RES_ERR;
  if (cells.empty()) return ex.fail("there are no command blocks in " + where), RES_ERR;
  NodeP to = ex.ph("to");
  if (!to || !to->blk) return ex.fail("set trigger of <place> to every 2 s (or when a player is near 5, on signal door...)"), RES_ERR;
  std::shared_ptr<const CmdSpec> sp;
  if (!ex.cmdSpec(*to->blk, sp)) return RES_ERR;
  if (!sp) return ex.fail("when should it run?"), RES_ERR;
  std::string words = sp->b.trigger == TR_MANUAL ? "manually" : sp->b.triggerWords();
  std::string done = (cells.size() == 1 ? where : blocksWord(cells.size())) + " now runs " + words;
  return changeBlocks(ex, cells, [sp](CmdBlock& b) { sp->apply(b); }, done);
}

int enableOrDisable(Exec& ex, const Stmt& st, bool on) {
  std::vector<ivec3> cells;
  std::string where;
  if (!blockCells(ex, st, cells, where, true)) return RES_ERR;
  if (cells.empty()) return ex.fail("there are no command blocks in " + where), RES_ERR;
  std::string done = std::string(on ? "Enabled " : "Disabled ") + (cells.size() == 1 ? where : blocksWord(cells.size()));
  return changeBlocks(ex, cells, [on](CmdBlock& b) { b.enabled = on; }, done);
}
int runEnable(Exec& ex, const Stmt& st) { return enableOrDisable(ex, st, true); }
int runDisable(Exec& ex, const Stmt& st) { return enableOrDisable(ex, st, false); }

int runOutput(Exec& ex, const Stmt& st) {
  std::vector<ivec3> cells;
  std::string where;
  if (!blockCells(ex, st, cells, where, true)) return RES_ERR;
  if (cells.empty()) return ex.fail("there are no command blocks in " + where), RES_ERR;
  bool clear = st.verb.find("clear") != std::string::npos;
  size_t shown = 0;
  for (ivec3 p : cells) {
    CmdBlock* b = ex.host.blocks.get(p);
    if (clear) {
      if (b) b->log.clear();
      ex.host.blocks.logVersion++;
      continue;
    }
    if (shown++ >= 8) {
      ex.out("(and " + std::to_string(cells.size() - 8) + " more)", 0);
      break;
    }
    if (!b) {
      ex.out("The command block at " + fmtPos(p) + " has no commands yet", 0);
      continue;
    }
    std::string when = b->trigger == TR_MANUAL ? "when something runs it" : b->triggerWords();
    ex.out("The command block at " + fmtPos(p) + " runs " + when + (b->enabled ? "" : " (disabled)") + ", " +
           plural(b->runs, "run", "runs") + " so far:", 0);
    std::string text = b->text;
    size_t lines = 0, a = 0;
    while (a < text.size() && lines < 6) {
      size_t e = text.find('\n', a);
      if (e == std::string::npos) e = text.size();
      ex.out("  | " + text.substr(a, e - a), 0);
      a = e + 1;
      lines++;
    }
    if (a < text.size()) ex.out("  | ...", 0);
    if (b->log.empty()) ex.out("  (it has said nothing yet)", 0);
    for (auto& l : b->log) ex.out("  > " + l.text, l.kind == 2 ? 2 : l.kind == 3 ? 3 : 0);
  }
  if (clear) ex.out("Cleared the output of " + (cells.size() == 1 ? where : blocksWord(cells.size())), 1);
  return RES_OK;
}

}  // namespace

void addBlockCommands(std::vector<CmdDef>& out) {
  auto add = [&](CmdDef c) { out.push_back(std::move(c)); };
  {
    CmdDef c;
    c.names = "run block|run blocks|run command block|run command blocks|run self|run itself|run this block|trigger|"
              "activate|press";
    c.group = "Scripting";
    c.help = "runs the commands of command blocks (the one you look at, the ones in an area, or itself)";
    c.object = K_TARGET;
    c.objectHelp = "where (a place or an area)";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where")};
    c.examples = {"run block at there", "run command blocks within 10", "run block at 4 40 0 then wait 1 s then run self",
                  "trigger there"};
    c.more = "A command block runs at most once a tick: a block that runs itself is a clock, not a freeze. Blocks "
             "running blocks more than 64 deep go on in the next tick.";
    c.run = runBlockCmd;
    add(c);
  }
  {
    CmdDef c;
    c.names = "signal|send signal|broadcast|emit";
    c.group = "Scripting";
    c.help = "sends a signal: every command block that runs on that signal runs";
    c.object = K_WORD | K_TEXT;
    c.objectRequired = true;
    c.objectHelp = "name";
    c.examples = {"signal door", "place command block at there running { fill from 0 40 0 to 0 42 0 with air } on signal door"};
    c.run = runSignal;
    add(c);
  }
  {
    CmdDef c;
    c.names = "set commands|set command|set the commands|program|give commands|write commands";
    c.group = "Scripting";
    c.effect = O_CREATES;
    c.help = "sets what a command block runs (the one you look at, or every one in an area)";
    c.object = K_TARGET;
    c.objectHelp = "which command block";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where"), P("to|as", K_GROUP | K_TEXT, true, false, "the commands")};
    c.examples = {"set commands of there to { say hello }", "set commands of 4 40 0 to { place lamp above self; wait 1 s; delete above self }"};
    c.run = runSetCommands;
    add(c);
  }
  {
    CmdDef c;
    c.names = "set trigger|set the trigger|change trigger|set when";
    c.group = "Scripting";
    c.effect = O_CREATES;
    c.help = "sets when a command block runs";
    c.object = K_TARGET;
    c.objectHelp = "which command block";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where"), P("to|as", K_TRIGGER, true, false, "when it runs")};
    c.examples = {"set trigger of there to every 2 s", "set trigger of there to when a player is near 5",
                  "set trigger of there to when stepped on", "set trigger of there to on signal door",
                  "set trigger of there to manually"};
    c.more = "Triggers: manually (only when something runs it), every <time>, when a player is near <blocks>, while a "
             "player is near <blocks> [every <time>], when stepped on, when touched, on load, when a neighbour changes, "
             "on signal <name>.";
    c.run = runSetTrigger;
    add(c);
  }
  {
    CmdDef c;
    c.names = "enable|switch on|unpause block";
    c.group = "Scripting";
    c.effect = O_CREATES;
    c.help = "lets a command block run again";
    c.object = K_TARGET;
    c.objectHelp = "which command block";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where")};
    c.examples = {"enable there", "enable command blocks within 20"};
    c.run = runEnable;
    add(c);
  }
  {
    CmdDef c;
    c.names = "disable|switch off|pause block";
    c.group = "Scripting";
    c.effect = O_CREATES;
    c.help = "stops a command block from running (until it is enabled)";
    c.object = K_TARGET;
    c.objectHelp = "which command block";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where")};
    c.examples = {"disable there", "disable command blocks in selection"};
    c.run = runDisable;
    add(c);
  }
  {
    CmdDef c;
    c.names = "output|log|show output|show log|read output|read log|show commands|read commands|clear output|clear log";
    c.group = "Scripting";
    c.help = "shows what a command block runs, when, and what it said last (clear output empties it)";
    c.object = K_TARGET;
    c.objectHelp = "which command block";
    c.phrases = {P("at|of|on|in|inside", K_AREA, false, true, "where")};
    c.examples = {"output of there", "show commands of 4 40 0", "clear output of there"};
    c.run = runOutput;
    add(c);
  }
}

}  // namespace cmd
