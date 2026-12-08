// Trivox commands: the table of commands (see commands.cpp for each one), with its lists filled in.
#include "cmd/schema.h"
#include "cmd/lexer.h"
#include <deque>
#include <mutex>
#include <unordered_map>

namespace cmd {

void addCommands(std::vector<CmdDef>& out);  // commands.cpp

std::vector<std::string> splitKeys(const std::string& s) {
  std::vector<std::string> out;
  size_t a = 0;
  while (a <= s.size()) {
    size_t b = s.find('|', a);
    if (b == std::string::npos) b = s.size();
    std::string k = normName(s.substr(a, b - a));
    if (!k.empty()) out.push_back(k);
    a = b + 1;
  }
  return out;
}

int CmdDef::phraseIndex(const std::string& key) const {
  std::string k = normName(key);
  for (size_t p = 0; p < phrases.size(); p++)
    for (auto& x : phrases[p].keyList)
      if (x == k) return (int)p;
  return -1;
}

int CmdDef::flagIndex(const std::string& word) const {
  std::string k = normName(word);
  for (size_t f = 0; f < flagList.size(); f++)
    for (auto& x : flagList[f])
      if (x == k) return (int)f;
  return -1;
}

std::string CmdDef::usage() const {
  std::string s = name();
  if (object) {
    std::string o = "<" + (objectHelp.empty() ? std::string(kindName(object)) : objectHelp) + ">";
    s += " " + (objectRequired ? o : "[" + o + "]");
  }
  for (auto& p : phrases) {
    std::string v = (p.name().empty() ? "" : p.name() + " ") + "<" + (p.help.empty() ? std::string(kindName(p.kind)) : p.help) + ">";
    s += " " + (p.required ? v : "[" + v + "]");
  }
  // the flags as one choice: [hollow|walls|floor]
  std::string fl;
  for (auto& f : flagList)
    if (!f.empty()) fl += (fl.empty() ? "" : "|") + f[0];
  if (!fl.empty()) s += " [" + fl + "]";
  return s;
}

namespace {
// the built-in commands, the ones mods added (every one ever added stays: lines parsed before a reload still point
// at theirs), and the list and names of those in use now
struct Table {
  std::vector<CmdDef> builtin;
  std::deque<CmdDef> mods;
  std::vector<const CmdDef*> live;
  std::unordered_map<std::string, const CmdDef*> by;
  size_t firstLiveMod = 0;  // (mods[firstLiveMod...] are in use)
  uint32_t version = 1;
};
void fillIn(CmdDef& c) {
  c.nameList = splitKeys(c.names);
  for (auto& p : c.phrases) p.keyList = splitKeys(p.keys);
  c.flagList.clear();
  for (auto& f : c.flags) c.flagList.push_back(splitKeys(f));
}
Table& table() {
  static Table t;
  static std::once_flag once;
  std::call_once(once, [] {
    addCommands(t.builtin);
    // every command that puts blocks in the world can make them static: fill ... with gravel static
    static const char* kAlsoPlace[] = {"replace", "move", "rotate", "tilt", "roll", "mirror", "resize", "reshape"};
    static const char* kNotBlocks[] = {"give", "set commands", "set trigger", "enable", "disable", "make static", "make loose"};
    for (auto& c : t.builtin) {
      std::string name = splitKeys(c.names)[0];
      bool places = c.effect == O_CREATES;
      for (auto* n : kAlsoPlace) places |= name == n;
      for (auto* n : kNotBlocks) places &= name != n;
      if (places && c.flags.size() < 60) c.flags.push_back(kStaticFlag);
    }
    for (auto& c : t.builtin) {
      fillIn(c);
      t.live.push_back(&c);
      for (auto& n : c.nameList) t.by.emplace(n, &c);
    }
  });
  return t;
}
}  // namespace

const std::vector<const CmdDef*>& commands() { return table().live; }
uint32_t commandsVersion() { return table().version; }

const CmdDef* command(const std::string& name) {
  Table& t = table();
  auto it = t.by.find(normName(name));
  return it == t.by.end() ? nullptr : it->second;
}

const CmdDef* addModCommand(CmdDef c, std::string& why) {
  Table& t = table();
  fillIn(c);
  if (c.nameList.empty()) return why = "a command needs a name", nullptr;
  for (auto& n : c.nameList)
    if (t.by.count(n)) return why = "`" + n + "` is a command already", nullptr;
  if (c.flagList.size() > 60) return why = "a command has at most 60 flags", nullptr;
  t.mods.push_back(std::move(c));
  const CmdDef* d = &t.mods.back();
  t.live.push_back(d);
  for (auto& n : d->nameList) t.by.emplace(n, d);
  t.version++;
  return d;
}

void retireModCommands() {
  Table& t = table();
  if (t.firstLiveMod == t.mods.size()) return;
  t.live.resize(t.builtin.size());
  t.by.clear();
  for (auto& c : t.builtin)
    for (auto& n : c.nameList) t.by.emplace(n, &c);
  t.firstLiveMod = t.mods.size();
  t.version++;
}

std::function<bool(const CmdDef& def, const Json& ctx, const Json& args, std::string& said, std::string& err)> g_modCommand;

}  // namespace cmd
