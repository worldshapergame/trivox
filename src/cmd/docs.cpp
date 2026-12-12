// Trivox commands: the reference part of the docs, made from the commands' own words (see docs.h).
#include "cmd/docs.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include "cmd/host.h"
#include "cmd/lexer.h"
#include "cmd/schema.h"
#include "cmd/vocab.h"
#include "core/util.h"
#include "world/registry.h"

namespace cmd {

const char* const kDocsPath = "docs/commands.md";
const char* const kDocsTitle = "TRIVOX COMMAND LANGUAGE REFERENCE";
const char* const kRefBegin = "<!-- REFERENCE BEGINS: made by the game (trivox_tests --docs data/docs/commands.md); do not edit by hand -->";
const char* const kRefEnd = "<!-- REFERENCE ENDS -->";

namespace {

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::string toLower(std::string s) {
  for (char& ch : s) ch = (char)std::tolower((unsigned char)ch);
  return s;
}

std::string effectWords(uint8_t e) {
  return e == O_CREATES ? "makes blocks" : e == O_DESTROYS ? "removes or replaces blocks" : "changes no blocks";
}

// `a`, `b` and `c`
std::string codeList(const std::vector<std::string>& v, size_t from = 0) {
  std::string s;
  for (size_t i = from; i < v.size(); i++) {
    if (i > from) s += i + 1 == v.size() ? " or " : ", ";
    s += "`" + v[i] + "`";
  }
  return s;
}

void commandEntry(std::string& o, const CmdDef& c) {
  o += "### " + c.name() + "\n\n";
  o += c.help + " (" + effectWords(c.effect) + ")";
  if (c.nameList.size() > 1) o += ". Also: " + codeList(c.nameList, 1);
  if (!c.mod.empty()) o += ". From the mod " + c.mod;
  o += ".\n\n";
  o += "    " + c.usage() + "\n\n";
  if (c.object) {
    o += "- the words right after it: " + std::string(kindName(c.object));
    if (!c.objectHelp.empty() && c.objectHelp != kindName(c.object)) o += " (" + c.objectHelp + ")";
    o += c.objectRequired ? ", needed\n" : ", may be left out\n";
  }
  for (auto& p : c.phrases) {
    o += "- ";
    if (p.keyList.empty()) o += "(no keyword)";
    else o += codeList(p.keyList);
    o += ": " + std::string(kindName(p.kind));
    if (!p.help.empty() && p.help != kindName(p.kind)) o += ", " + p.help;
    if (p.required) o += " (needed)";
    if (p.implicit && !p.keyList.empty()) o += " (the keyword may be left out)";
    o += "\n";
  }
  for (auto& f : c.flagList) {
    if (f.empty()) continue;
    o += "- flag " + codeList(f) + "\n";
  }
  if (!c.examples.empty()) {
    o += "\n```cmd\n";
    for (auto& e : c.examples) o += e + "\n";
    o += "```\n";
  }
  if (!c.more.empty()) o += "\n" + c.more + "\n";
  o += "\n";
}

std::string texTraits(const TextureDef& t) {
  std::vector<std::string> v;
  switch (t.physics) {
    case Physics::Powder: v.push_back("falls and piles up"); break;
    case Physics::Liquid: v.push_back("flows"); break;
    case Physics::Gas: v.push_back("rises and drifts"); break;
    case Physics::Fire: v.push_back("burns"); break;
    default: break;
  }
  if (t.glow > 0) v.push_back("glows");
  if (t.alpha == AlphaMode::Translucent) v.push_back("see-through");
  else if (t.alpha == AlphaMode::Cutout) v.push_back("has holes");
  if (t.explosive > 0) v.push_back("explodes");
  if (t.flammability >= 0.3f) v.push_back("catches fire");
  if (t.anim != Anim::None) v.push_back("moves");
  std::string s;
  for (size_t i = 0; i < v.size(); i++) s += (i ? ", " : "") + v[i];
  return s;
}

}  // namespace

std::string referenceMarkdown(const Registry& reg, bool withMods) {
  std::string o;
  o += "# Reference\n\n";
  o += "Every command, grouped as `/help` lists them. A word in <angle brackets> is a value to write there; what is in "
       "[square brackets] may be left out; phrases may come in any order. The examples run as they are (in a world "
       "where you look at a block).\n\n";
  std::vector<std::string> groups;
  for (const CmdDef* c : commands())
    if ((withMods || c->mod.empty()) && std::find(groups.begin(), groups.end(), c->group) == groups.end()) groups.push_back(c->group);
  for (auto& g : groups) {
    o += "## Commands: " + g + "\n\n";
    for (const CmdDef* c : commands())
      if (c->group == g && (withMods || c->mod.empty())) commandEntry(o, *c);
  }

  o += "## Rules\n\n";
  o += "`rule <name> on|off` sets one; `rule <name>` says whether it is on; `rules` lists them. They are saved with the "
       "world.\n\n";
  for (auto& r : ruleList()) {
    o += "- `" + r.nameList[0] + "`";
    if (r.nameList.size() > 1) o += " (also " + codeList(r.nameList, 1) + ")";
    o += ": " + r.help + (r.def ? " (on in a new world)" : " (off in a new world)") + "\n";
  }
  o += "\n";

  const Vocab& vc = vocab(reg);
  o += "## Textures\n\n";
  o += "What blocks are made of. A name may be written with spaces or `_`, and two-word names either way round "
       "(`planks oak` or `oak planks`); plurals work too. A texture alone makes a cube.\n\n";
  for (int i = 0; i < reg.textureCount(); i++) {
    const TextureDef& t = reg.tex(i);
    if (t.name.empty() || t.name == "air") continue;
    o += "- `" + normName(t.name) + "`";
    std::vector<std::string> al;
    for (auto& a : t.aliases) al.push_back(normName(a));
    if (!al.empty()) o += " (also " + codeList(al) + ")";
    std::string tr = texTraits(t);
    if (!tr.empty()) o += ": " + tr;
    if (t.hidden) o += (tr.empty() ? ": " : "; ") + std::string("not in the creative menu");
    o += "\n";
  }
  o += "\n## Models\n\n";
  o += "The shapes blocks take. Without one a block is a cube (`full`).\n\n";
  for (int i = 0; i < reg.modelCount(); i++) {
    const ModelDef& m = reg.model(i);
    // (the pieces a self-building arch or column becomes: its builder stands for them; models made on demand by a
    // family: there are as many as were ever asked for)
    if (m.name.empty() || archPiece(m) || m.generated) continue;
    o += "- `" + normName(m.name) + "`";
    std::vector<std::string> al;
    for (auto& a : m.aliases) al.push_back(normName(a));
    if (!al.empty()) o += " (also " + codeList(al) + ")";
    std::vector<std::string> tr;
    if (!m.family.empty()) tr.push_back("of the " + normName(m.family) + " family (thicken and thin step through it)");
    if (m.flip) tr.push_back("turns upside down on ceilings");
    if (m.archPart == (uint8_t)ArchPart::Builder)
      tr.push_back("builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes "
                   "one arch of its kind over the opening, more legs an arcade");
    if (m.profPart == (uint8_t)ProfPart::Builder)
      tr.push_back("builds itself: laid along a wall it stays a run; blocks k high and k deep along a run become one "
                   "k times as big; where two runs meet at a right angle the corner turns round it");
    if (m.hidden) tr.push_back("not in the creative menu");
    for (size_t k = 0; k < tr.size(); k++) o += (k ? ", " : ": ") + tr[k];
    o += "\n";
  }
  o += "\n## Mixes\n\n";
  o += "Two textures in one block: `<texture> and <texture> <mix> [<amount>%] [<parameter> <value>...]`, for example "
       "`stone and moss veins 30% scale 2 seed 7`. A bare percentage sets the mix's main amount.\n\n";
  for (int m = 1; m < MIX_COUNT; m++) {
    o += "- `" + Vocab::mixName(m) + "`";
    std::vector<std::string> other;
    for (auto& n : vc.mixNames)
      if (n.id == m && n.text != Vocab::mixName(m) && std::find(other.begin(), other.end(), n.text) == other.end()) other.push_back(n.text);
    if (!other.empty()) o += " (also " + codeList(other) + ")";
    std::vector<std::string> ps;
    for (int p = 0; p < 4; p++)
      if (std::strcmp(kMixParamNames[m][p], "-") != 0) ps.push_back(toLower(kMixParamNames[m][p]));
    if (!ps.empty()) o += ": " + codeList(ps);
    int a = Vocab::mixAmountParam(m);
    if (a >= 0 && std::strcmp(kMixParamNames[m][a], "-") != 0) o += "; a bare % sets " + toLower(kMixParamNames[m][a]);
    o += "\n";
  }
  o += "\n## Colours\n\n";
  o += "Any texture in any colour: before the texture (`red marble`, `#c03020 planks`, `colour sand stone`) or after it "
       "(`marble coloured #c03020`; also `colored`, `painted`, `dyed` or `stained`; a hex colour needs no word: `marble "
       "#c03020`), then how it lies on the texture and how much of it: `planks coloured ochre multiply 60%`. Each texture "
       "of a mix has its own (`stone and blue moss`, `stone and moss, moss coloured olive`). A colour is a name below, "
       "`#rgb` or `#rrggbb`; `no colour` (or `uncoloured`) is none. Texture names come first: `red sand` is the red sand "
       "texture, `colour red sand` sand coloured red, and `red sand coloured red` the red sand texture coloured red. "
       "`paint <area> with <colour>` colours blocks and keeps their "
       "textures; `red marble`, `coloured` and `uncoloured` pick blocks out.\n\n";
  o += "How the colour lies on the texture (`paint` unless another is said):\n\n";
  static const char* kModeHelp[PAINT_COUNT] = {
      "",
      "the block comes out the colour, with its texture's light and dark",
      "the texture times the colour: darker, as a glaze or a stain",
      "the opposite of multiply: lighter, as coloured light on it",
      "the texture plus the colour: lighter, toward white",
      "the texture less the colour: darker, toward black",
      "multiply in the texture's darks and screen in its lights: more contrast",
      "a gentler overlay",
      "overlay by the colour's light and dark instead of the texture's",
      "the darker of the texture and the colour, in each of red, green and blue",
      "the lighter of the two, in each of red, green and blue",
      "the colour's hue and saturation at the texture's lightness",
      "the colour's hue at the texture's saturation and lightness",
      "the texture as saturated as the colour",
      "the texture's hue and saturation at the colour's lightness",
      "the colour itself (the texture's relief still shows in its light)",
  };
  for (int m = PAINT_PAINT; m < PAINT_COUNT; m++) o += "- `" + toLower(kPaintModeNames[m]) + "`: " + kModeHelp[m] + "\n";
  for (int pig = 0; pig < 2; pig++) {
    o += pig ? "\nHistorical pigments (the picker's row of them):\n\n" : "\nColour names (`gray` works for every `grey`):\n\n";
    std::string line;
    for (const auto& cn : reg.colourNames()) {
      if (cn.pigment != (pig == 1)) continue;
      line += (line.empty() ? "" : ", ") + std::string("`") + cn.name + "` " + hexColour(cn.rgb);
    }
    o += (line.empty() ? std::string("none") : line) + "\n";
  }
  o += "\n";
  return o;
}

std::string modCommandsMarkdown() {
  std::string o;
  for (const CmdDef* c : commands())
    if (!c->mod.empty()) {
      if (o.empty()) o = "## Commands from mods\n\nCommands the mods in use added (see their mods for more).\n\n";
      commandEntry(o, *c);
    }
  return o;
}

std::string withReference(const std::string& doc, const Registry& reg) {
  size_t a = doc.find(kRefBegin), b = doc.find(kRefEnd);
  if (a == std::string::npos || b == std::string::npos || b < a) return "";
  a += std::strlen(kRefBegin);
  return doc.substr(0, a) + "\n\n" + referenceMarkdown(reg) + doc.substr(b);
}

std::string docsText() {
  size_t n = 0;
  const uint8_t* d = embeddedFile(kDocsPath, &n);
  return d ? std::string((const char*)d, n) : std::string();
}

std::vector<Lesson> lessons(const std::string& doc) {
  std::vector<Lesson> out;
  size_t end = doc.find(kRefBegin);
  size_t pos = 0;
  while (pos < doc.size() && pos < end) {
    size_t nl = doc.find('\n', pos);
    if (nl == std::string::npos) nl = doc.size();
    std::string line = doc.substr(pos, nl - pos);
    if (line.rfind("## ", 0) == 0) {
      Lesson l;
      l.title = line.substr(3);
      for (auto& w : strSplit(normName(l.title), ' '))
        if (w.size() > 2 && w != "and" && w != "the" && w != "your") l.keys.push_back(w);
      out.push_back(l);
    }
    pos = nl + 1;
  }
  return out;
}

int findLesson(const std::vector<Lesson>& ls, const std::string& words) {
  std::vector<std::string> ws;
  for (auto& w : strSplit(normName(words), ' '))
    if (!w.empty()) ws.push_back(w);
  if (ws.empty()) return -1;
  int best = -1, bestScore = 0;
  for (size_t i = 0; i < ls.size(); i++) {
    int score = 0;
    for (auto& w : ws)
      for (auto& k : ls[i].keys) {
        // a word of the title, its start, or the same but for a plural s
        if (k == w) score += 4;
        else if (k.rfind(w, 0) == 0 && w.size() >= 3) score += 2;
        else if (w.rfind(k, 0) == 0 && k.size() >= 4) score += 2;
      }
    if (score > bestScore) { bestScore = score; best = (int)i; }
  }
  return best;
}

std::vector<DocLine> docCommandLines(const std::string& doc) {
  std::vector<DocLine> out;
  bool inCmd = false, inOther = false;
  int ln = 0;
  size_t pos = 0;
  while (pos <= doc.size()) {
    size_t nl = doc.find('\n', pos);
    if (nl == std::string::npos) nl = doc.size();
    std::string line = doc.substr(pos, nl - pos);
    ln++;
    if (line.rfind("```", 0) == 0) {
      if (inCmd || inOther) inCmd = inOther = false;
      else if (line == "```cmd") inCmd = true;
      else inOther = true;
    } else if (inCmd) {
      if (!line.empty()) out.push_back({ln, line, false});
    } else if (!inOther && line.rfind("![scene:", 0) == 0 && line.size() > 9 && line.back() == ']') {
      std::string s = line.substr(8, line.size() - 9);
      // a scene's line, and the line it starts from (setup => line)
      size_t arrow = s.find("=>");
      if (arrow != std::string::npos) {
        out.push_back({ln, trim(s.substr(0, arrow)), true});
        out.push_back({ln, trim(s.substr(arrow + 2)), true});
      } else {
        out.push_back({ln, trim(s), true});
      }
    }
    if (nl == doc.size()) break;
    pos = nl + 1;
  }
  return out;
}

}  // namespace cmd
