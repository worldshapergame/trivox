// Suggestions while typing a command: see complete.h.
#include "cmd/complete.h"
#include <algorithm>
#include <cctype>
#include <unordered_set>
#include "cmd/lexer.h"
#include "cmd/schema.h"
#include "cmd/vocab.h"
#include "world/registry.h"

namespace cmd {

namespace {

bool wordByte(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

// how well a name fits what is typed of it (both normalized): 0 not at all
int matchScore(const std::string& c, const std::string& t) {
  if (t.empty()) return 1;
  if (c.compare(0, t.size(), t) == 0) return 1000 - std::min(200, (int)(c.size() - t.size()) * 3);
  // a word inside the name starts with it ("planks" in "oak planks")
  for (size_t p = c.find(' '); p != std::string::npos; p = c.find(' ', p + 1))
    if (c.compare(p + 1, t.size(), t) == 0) return 720 - std::min(150, (int)(c.size() - t.size()) * 3);
  // its letters in order, the first one first ("stbr": stone bricks)
  if (t.size() >= 2 && c[0] == t[0]) {
    size_t k = 0;
    int gaps = 0;
    for (size_t j = 0; j < c.size() && k < t.size(); j++) {
      if (c[j] == t[k]) k++;
      else if (k > 0) gaps++;
    }
    if (k == t.size()) return 450 - std::min(200, gaps * 10);
  }
  // a typo or two in what is typed so far
  if (t.size() >= 3) {
    int cap = t.size() >= 6 ? 2 : 1;
    int d = std::min(editDistance(c.substr(0, std::min(c.size(), t.size())), t, cap + 1), editDistance(c, t, cap + 1));
    if (d <= cap) return 320 - 70 * d;
  }
  return 0;
}

const char* wordHelp(const std::string& w) {
  static const std::pair<const char*, const char*> kHelp[] = {
      {"here", "the block at your feet"}, {"there", "the block you point at"}, {"me", "you"},
      {"selection", "the area you selected"}, {"everyone", "all players"}, {"others", "everyone but you"},
      {"nearest player", "the closest player"}, {"@", "a player by name"}, {"from", "a box from one corner to another"},
      {"between", "a box between two corners"}, {"around", "a ball round a place"},
      {"within", "everything within a distance of a place"}, {"all", "every block of a kind"},
      {"chunk", "a whole chunk (32 blocks a side)"}, {"sphere", "a ball"}, {"connected", "touching blocks of a kind"},
      {"air", "nothing: empty space"}, {"random", "a random block from a list"},
      {"checker of", "two blocks in a checkerboard"}, {"stripes of", "blocks in stripes"},
      {"gradient from", "one block fading into another"}, {"~ ~ ~", "where you stand (relative: ~5 is 5 more)"},
      {"north", "towards -z"}, {"south", "towards +z"}, {"east", "towards +x"}, {"west", "towards -x"},
      {"up", "towards +y"}, {"down", "towards -y"}, {"above", "over it"}, {"below", "under it"}, {"under", "under it"},
      {"on", "on top of it"}, {"north of", "to the north of a place"}, {"away", "facing away from you"},
      {"x", "the east-west axis"}, {"y", "the up-down axis"}, {"z", "the north-south axis"},
      {"not", "anything but"}, {"solid", "solid blocks"}, {"liquid", "water, lava and other liquids"},
      {"glowing", "blocks that give light"}, {"anything", "any block that is not air"},
      {"command blocks", "blocks with the command texture"}, {"{", "a group of commands"},
      {"there is", "a block test"}, {"time is", "a time of day test"}, {"true", "always"}, {"false", "never"},
      {"and", "mix in a second texture"}, {"mixed with", "mix in a second texture"},
      {"on", "on top of"}, {"to", "where it goes"}, {"with", "what it is made of"},
  };
  for (auto& h : kHelp)
    if (w == h.first) return h.second;
  return nullptr;
}

int verbPopularity(const std::string& n) {
  static const char* kTop[] = {"place", "fill", "delete", "replace", "give", "tp", "help", "undo", "select", "copy",
                               "paste", "count", "time", "fly", "redo", "say"};
  for (int i = 0; i < (int)(sizeof(kTop) / sizeof(kTop[0])); i++)
    if (n == kTop[i]) return 40 - i * 2;
  return 0;
}

struct Cand {
  std::string text, desc;
  uint8_t kind = SK_WORD;
  int tex = -1, model = -1;
  int base = 0;
  bool multiOnly = false;  // only as the rest of words already typed ("oak pl" -> oak planks)
  int mix = -1;
  int rgb = -1;
};

}  // namespace

Completion complete(const Script& sc, const Registry& reg, int caret, const CompleteCtx& cx, size_t max) {
  Completion out;
  const std::string& s = sc.src;
  caret = std::clamp(caret, 0, (int)s.size());
  // the word at the caret ($ and @ start one)
  int from = caret;
  while (from > 0 && wordByte((unsigned char)s[(size_t)from - 1])) from--;
  if (from > 0 && (s[(size_t)from - 1] == '$' || s[(size_t)from - 1] == '@')) from--;
  int to = caret;
  while (to < (int)s.size() && wordByte((unsigned char)s[(size_t)to])) to++;
  out.from = from;
  out.to = to;
  out.typed = s.substr((size_t)from, (size_t)(caret - from));
  const char sigil = !out.typed.empty() && (out.typed[0] == '$' || out.typed[0] == '@') ? out.typed[0] : 0;
  const std::string typed = normName(sigil ? out.typed.substr(1) : out.typed);
  // the words typed before it (for names of several words)
  std::vector<int> prevStarts;
  {
    int p = from;
    for (int k = 0; k < 3 && p > 0; k++) {
      int q = p;
      while (q > 0 && (s[(size_t)q - 1] == ' ' || s[(size_t)q - 1] == '_' || s[(size_t)q - 1] == '-')) q--;
      if (q == p || q == 0 || !wordByte((unsigned char)s[(size_t)q - 1])) break;
      while (q > 0 && wordByte((unsigned char)s[(size_t)q - 1])) q--;
      prevStarts.push_back(q);
      p = q;
    }
  }

  // what the grammar allows here: what the parser expected where this word starts (or, between words, at the
  // next word or the end of the last one)
  uint32_t kinds = 0;
  std::vector<std::string> words;
  {
    int lo = from, hi = from;
    if (from == caret && to == caret) {
      lo = caret;
      while (lo > 0 && std::isspace((unsigned char)s[(size_t)lo - 1])) lo--;
      hi = caret;
      while (hi < (int)s.size() && std::isspace((unsigned char)s[(size_t)hi])) hi++;
    }
    for (const Expect& e : sc.expects)
      if (e.pos >= lo && e.pos <= hi) {
        kinds |= e.kinds;
        for (auto& w : e.words)
          if (std::find(words.begin(), words.end(), w) == words.end()) words.push_back(w);
      }
  }
  // the statement the caret is in
  const Stmt* st = nullptr;
  for (auto& x : sc.stmts)
    if (x && x->pos <= caret) st = x.get();
  const CmdDef* cmd = st ? st->cmd : nullptr;

  // the first words of each kind of value (where the parser stopped before trying one: the end of the line)
  {
    static const std::pair<uint32_t, std::vector<std::string>> kStarters[] = {
        {K_AREA, {"from", "selection", "around", "between", "within", "all", "chunk", "sphere", "connected"}},
        {K_POS, {"here", "there", "me", "~ ~ ~"}},
        {K_PLAYERS, {"me", "everyone", "others", "nearest player"}},
        {K_FILTER, {"not", "air", "solid", "liquid", "glowing", "anything"}},
        {K_BLOCK, {"air", "random", "checker of", "stripes of", "gradient from"}},
        {K_DIR, {"north", "south", "east", "west", "up", "down"}},
        {K_AXIS, {"x", "y", "z"}},
        {K_COND, {"there is", "time is", "not"}},
        {K_GROUP, {"{"}},
    };
    for (auto& ks : kStarters)
      if (kinds & ks.first)
        for (auto& w : ks.second)
          if (std::find(words.begin(), words.end(), w) == words.end()) words.push_back(w);
  }
  std::vector<Cand> cand;
  for (auto& w : words) {
    if ((kinds & K_VERB) && command(w)) continue;  // (verbs come with what they do, below)
    Cand c;
    c.text = w;
    c.kind = SK_KEYWORD;
    c.base = 30;
    if (cmd) {
      for (auto& ph : cmd->phrases)
        if (std::find(ph.keyList.begin(), ph.keyList.end(), w) != ph.keyList.end())
          c.desc = ph.help.empty() ? std::string(kindName(ph.kind)) : ph.help;
      for (auto& f : cmd->flagList)
        if (!f.empty() && f[0] == w) {
          c.kind = SK_FLAG;
          c.desc = "flag";
          c.base = 20;
        }
    }
    if (const char* h = wordHelp(w)) {
      if (c.desc.empty() || c.kind == SK_KEYWORD) c.desc = c.desc.empty() ? h : c.desc;
      if (kinds & (K_POS | K_AREA | K_PLAYERS)) c.kind = SK_PLACE;
    }
    if (c.desc.empty()) c.desc = "keyword";
    cand.push_back(c);
  }
  if (kinds & K_VERB) {
    for (const CmdDef* cp : commands())
      for (size_t k = 0; k < cp->nameList.size(); k++) {
        const CmdDef& c = *cp;
        Cand v;
        v.text = c.nameList[k];
        v.kind = SK_VERB;
        v.desc = k == 0 ? c.help : c.name() + ": " + c.help;
        v.base = verbPopularity(c.name()) + (k == 0 ? 10 : 0);
        v.multiOnly = false;
        if (k > 0 && typed.empty()) continue;  // (no list of every synonym before a letter is typed)
        cand.push_back(v);
      }
    for (auto& d : cx.definitions) cand.push_back({d, "your definition", SK_DEFINITION, -1, -1, 25, false});
  }
  const Vocab& vb = vocab(reg);
  const bool blocks = kinds & (K_BLOCK | K_FILTER | K_TARGET);
  if (blocks || (kinds & K_MODEL)) {
    for (auto& n : vb.texNames) {
      if (n.plural) continue;
      Cand c;
      c.text = n.text;
      c.kind = SK_TEXTURE;
      c.tex = n.id;
      c.desc = reg.tex(n.id).glow > 0 ? "texture (glows)" : "texture";
      c.base = n.primary ? 2 : 0;
      c.multiOnly = !blocks;
      cand.push_back(c);
    }
  }
  if (blocks || (kinds & K_MODEL)) {
    for (auto& n : vb.modelNames) {
      if (n.plural) continue;
      Cand c;
      c.text = n.text;
      c.kind = SK_MODEL;
      c.model = n.id;
      c.desc = "model";
      c.base = (n.primary ? 2 : 0) + ((kinds & K_MODEL) ? 15 : 0);
      cand.push_back(c);
    }
  }
  if (kinds & K_MIX)
    for (auto& n : vb.mixNames) cand.push_back({n.text, "how the two textures mix", SK_MIX, -1, -1, 20 + (n.primary ? 8 : 0), false, n.id});
  // colours (after textures of the same name: "red sand" is a texture)
  if (blocks)
    for (auto& n : vb.colourNames) {
      if (n.id < 0 || n.id >= (int)reg.colourNames().size()) continue;
      const auto& cn = reg.colourNames()[(size_t)n.id];
      Cand c;
      c.text = n.text;
      c.kind = SK_COLOUR;
      c.desc = cn.pigment ? "colour (a historical pigment)" : "colour";
      c.base = n.primary ? 1 : 0;
      c.rgb = (int)cn.rgb;
      cand.push_back(c);
    }
  if (kinds & (K_PLAYERS | K_POS | K_TARGET)) {
    for (auto& p : cx.players) cand.push_back({"@" + p, "a player", SK_PLAYER, -1, -1, 18, false});
  }
  if (kinds & (K_VAR | K_NUM | K_POS | K_AREA | K_BLOCK | K_PLAYERS | K_ANY | K_FILTER | K_TARGET))
    for (auto& v : cx.variables) cand.push_back({"$" + v, "a variable", SK_VARIABLE, -1, -1, 22, false});
  if (kinds & K_BOOL) {
    cand.push_back({"on", "yes", SK_VALUE, -1, -1, 30, false});
    cand.push_back({"off", "no", SK_VALUE, -1, -1, 30, false});
  }

  // match and rank; for each texture and model only its best name
  std::unordered_map<long long, size_t> best;  // (kind, id) -> index in out.items
  std::unordered_set<std::string> seen;
  for (const Cand& c : cand) {
    bool sig = !c.text.empty() && (c.text[0] == '$' || c.text[0] == '@');
    if (sigil && (!sig || c.text[0] != sigil)) continue;
    std::string name = normName(sig ? c.text.substr(1) : c.text);
    int m = 0, start = -1;
    // the rest of a name of several words ("oak pl": oak planks)
    if (name.find(' ') != std::string::npos && !sigil)
      for (size_t k = prevStarts.size(); k-- > 0;) {
        std::string phrase = normName(s.substr((size_t)prevStarts[k], (size_t)(caret - prevStarts[k])));
        // (after a space the next word of the name must start there: "moss " is not "mossy")
        bool boundary = typed.empty() ? name.size() > phrase.size() && name[phrase.size()] == ' ' : true;
        if (phrase.size() > typed.size() && boundary && name.compare(0, phrase.size(), phrase) == 0) {
          m = 1100 + 40 * (int)k;
          start = prevStarts[k];
          break;
        }
      }
    if (!m && !c.multiOnly) m = matchScore(name, typed);
    if (!m) continue;
    int score = m + c.base;
    // (textures and models are remembered by what they are, whatever name was used)
    std::string rkey = c.kind == SK_TEXTURE ? "tex:" + std::to_string(c.tex) : c.kind == SK_MODEL ? "model:" + std::to_string(c.model) : normName(c.text);
    auto rc = cx.recent.find(rkey);
    if (rc != cx.recent.end()) score += std::min(rc->second, 6) * 15;
    if (c.kind == SK_TEXTURE && (c.tex == cx.lookTex || c.tex == cx.heldTex)) score += 80;
    if (c.kind == SK_MODEL && (c.model == cx.lookModel || c.model == cx.heldModel)) score += 60;
    Suggestion sg;
    sg.text = c.text;
    sg.desc = c.desc;
    sg.kind = c.kind;
    sg.tex = c.tex;
    sg.model = c.model;
    sg.rgb = c.rgb;
    sg.score = score;
    sg.from = start;
    if (c.kind == SK_TEXTURE || c.kind == SK_MODEL || c.kind == SK_MIX) {
      int id = c.kind == SK_TEXTURE ? c.tex : c.kind == SK_MODEL ? c.model : c.mix;
      long long key = ((long long)c.kind << 32) | (uint32_t)id;
      auto it = best.find(key);
      if (it != best.end()) {
        Suggestion& o = out.items[it->second];
        // the better fit wins; between equals the shorter name (not a plural)
        if (score > o.score || (score == o.score && sg.text.size() < o.text.size())) o = sg;
        continue;
      }
      best[key] = out.items.size();
    } else if (!seen.insert(c.text).second) {
      continue;
    }
    out.items.push_back(sg);
  }
  std::stable_sort(out.items.begin(), out.items.end(), [](const Suggestion& a, const Suggestion& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.text < b.text;
  });
  if (out.items.size() > max) out.items.resize(max);

  // the grey rest: the rest of the best word, then what the command still needs
  const bool atEnd = caret == (int)s.size();
  int endTrim = (int)s.size();
  while (endTrim > 0 && std::isspace((unsigned char)s[(size_t)endTrim - 1])) endTrim--;
  if (atEnd) {
    if (!out.items.empty() && !typed.empty()) {
      const Suggestion& b = out.items[0];
      int f = b.from >= 0 ? b.from : from;
      std::string have = s.substr((size_t)f, (size_t)(caret - f));
      if (b.text.size() > have.size() && normName(b.text.substr(0, have.size())) == normName(have) &&
          b.text.compare(0, have.size(), have) == 0)
        out.ghost = b.text.substr(have.size());
    }
    bool wrong = false;  // (a statement with a mistake in it before the caret: no guesses about the rest)
    for (const Diag& d : sc.diags)
      if (d.error && d.pos < from && d.pos < endTrim) wrong = true;
    if (st && st->cmd && !st->bad && !wrong) {
      std::string needs;
      const CmdDef& c = *st->cmd;
      // the keywords already written in this statement (a phrase whose value is still being typed counts)
      std::unordered_set<std::string> written;
      std::string lastKey;
      int lastEnd = -1;
      for (const Span& sp : sc.spans) {
        if (sp.pos < st->pos || sp.pos >= caret) continue;
        if (sp.cat == Cat::Keyword) written.insert(normName(s.substr((size_t)sp.pos, (size_t)sp.len)));
        if (sp.pos + sp.len > lastEnd) {
          lastEnd = sp.pos + sp.len;
          lastKey = sp.cat == Cat::Keyword ? normName(s.substr((size_t)sp.pos, (size_t)sp.len)) : std::string();
        }
      }
      const std::string bestWord = !out.items.empty() && !out.ghost.empty() ? normName(out.items[0].text) : std::string();
      bool started = false;  // (something after the verb: the object is being written)
      for (const Span& sp : sc.spans)
        if (sp.pos >= st->verbPos + st->verbLen && sp.pos < from && sp.cat != Cat::Comment) started = true;
      if (c.objectRequired && !st->object && !started && !(from < caret && st->verbPos == from))
        needs += " <" + (c.objectHelp.empty() ? std::string(kindName(c.object)) : c.objectHelp) + ">";
      for (size_t p = 0; p < c.phrases.size(); p++) {
        const PhraseDef& ph = c.phrases[p];
        if (!ph.required || st->phrase((int)p)) continue;
        bool keyed = false, typing = false;
        for (auto& k : ph.keyList) {
          if (written.count(k)) keyed = true;
          if (k == bestWord) typing = true;
        }
        std::string v = "<" + (ph.help.empty() ? std::string(kindName(ph.kind)) : ph.help) + ">";
        if (keyed) {
          // its keyword is the last thing written: its value comes next
          if (typed.empty() && std::find(ph.keyList.begin(), ph.keyList.end(), lastKey) != ph.keyList.end()) needs += " " + v;
          continue;
        }
        needs += typing || ph.name().empty() ? " " + v : " " + ph.name() + " " + v;
      }
      if (!needs.empty() && out.ghost.empty() && !s.empty() && s.back() == ' ') needs.erase(0, 1);
      if (!out.typed.empty() && out.ghost.empty() && st->verbPos == from) needs.clear();  // (still typing the verb)
      out.ghost += needs;
    }
  }

  // the line under the input: what is wrong (not the word being typed), what was assumed, else how it goes
  const Diag* err = nullptr;
  const Diag* note = nullptr;
  for (const Diag& d : sc.diags) {
    bool typing = d.pos <= caret && caret <= d.pos + d.len && d.pos >= from;
    // (what is missing at the end of the line is what comes next, not a mistake)
    bool needsAtEnd = d.pos >= endTrim && caret >= endTrim;
    if (d.error) {
      if (!typing && !needsAtEnd && !err) err = &d;
    } else if (!note) note = &d;
  }
  if (err) {
    out.hint = err->msg;
    if (!err->fixes.empty()) {
      out.hint += " (did you mean ";
      for (size_t k = 0; k < err->fixes.size(); k++) out.hint += (k ? ", " : "") + err->fixes[k];
      out.hint += "?)";
    }
    out.hintError = true;
  } else if (note) {
    out.hint = note->msg;
  } else if (cmd) {
    out.hint = cmd->usage() + " - " + cmd->help;
  }
  return out;
}

std::string applySuggestion(const std::string& text, const Completion& c, const Suggestion& s, int& caret) {
  int from = std::clamp(s.from >= 0 ? s.from : c.from, 0, (int)text.size());
  int to = std::clamp(std::max(c.to, from), 0, (int)text.size());
  std::string out = text.substr(0, (size_t)from) + s.text;
  std::string rest = text.substr((size_t)to);
  const bool glue = s.text == "@";  // (the name comes right after it)
  if (!glue && (rest.empty() || rest[0] != ' ')) out += ' ';
  caret = (int)out.size();
  if (!glue && !rest.empty() && rest[0] == ' ') caret++;
  return out + rest;
}

}  // namespace cmd
