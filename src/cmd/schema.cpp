// Trivox commands: the table of commands (see commands.cpp for each one), with its lists filled in.
#include "cmd/schema.h"
#include "cmd/lexer.h"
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

const std::vector<CmdDef>& commands() {
  static std::vector<CmdDef> all;
  static std::once_flag once;
  std::call_once(once, [] {
    addCommands(all);
    for (auto& c : all) {
      c.nameList = splitKeys(c.names);
      for (auto& p : c.phrases) p.keyList = splitKeys(p.keys);
      for (auto& f : c.flags) c.flagList.push_back(splitKeys(f));
    }
  });
  return all;
}

const CmdDef* command(const std::string& name) {
  static std::unordered_map<std::string, const CmdDef*> by;
  static std::once_flag once;
  std::call_once(once, [] {
    for (auto& c : commands())
      for (auto& n : c.nameList) by.emplace(n, &c);
  });
  auto it = by.find(normName(name));
  return it == by.end() ? nullptr : it->second;
}

}  // namespace cmd
