#include "cmd/vocab.h"
#include "cmd/lexer.h"
#include "world/registry.h"
#include <algorithm>
#include <mutex>
#include <memory>

namespace cmd {

namespace {
const char* kMixWords[MIX_COUNT] = {"none", "noise", "veins", "spots", "stripes", "checker", "gradient", "edge",
                                    "top", "dither", "cracks", "random", "luma", "tint", "sideways gradient", "grid"};
// more words for each mix mode
const struct { const char* w; int mode; } kMixSyn[] = {
    {"plain", MIX_NONE}, {"blend", MIX_NOISE}, {"blended", MIX_NOISE}, {"noisy", MIX_NOISE}, {"mottled", MIX_NOISE},
    {"patchy", MIX_NOISE}, {"vein", MIX_VEINS}, {"veined", MIX_VEINS}, {"marbled", MIX_VEINS}, {"spotted", MIX_SPOTS},
    {"specks", MIX_SPOTS}, {"speckled", MIX_SPOTS}, {"dots", MIX_SPOTS}, {"dotted", MIX_SPOTS}, {"striped", MIX_STRIPES},
    {"bands", MIX_STRIPES}, {"banded", MIX_STRIPES}, {"checkered", MIX_CHECKER}, {"checkerboard", MIX_CHECKER},
    {"chequered", MIX_CHECKER}, {"gradient v", MIX_GRADIENT_V}, {"vertical gradient", MIX_GRADIENT_V},
    {"fade", MIX_GRADIENT_V}, {"faded", MIX_GRADIENT_V}, {"edges", MIX_EDGE}, {"edged", MIX_EDGE}, {"border", MIX_EDGE},
    {"bordered", MIX_EDGE}, {"rim", MIX_EDGE}, {"top cover", MIX_TOP}, {"topped", MIX_TOP}, {"capped", MIX_TOP},
    {"covered", MIX_TOP}, {"dithered", MIX_DITHER}, {"cracked", MIX_CRACKS}, {"crackled", MIX_CRACKS},
    {"randomly", MIX_RANDOM}, {"scattered", MIX_RANDOM}, {"overlay", MIX_LUMA}, {"luminance", MIX_LUMA},
    {"tinted", MIX_TINT}, {"gradient h", MIX_GRADIENT_H}, {"horizontal gradient", MIX_GRADIENT_H},
    {"side gradient", MIX_GRADIENT_H}, {"gridded", MIX_GRID}, {"lines", MIX_GRID}, {"lined", MIX_GRID},
};
// more words for mix parameters (the registry's names are the first choice)
const struct { const char* w; const char* is; } kParamSyn[] = {
    {"amount", "amount b"}, {"ratio", "amount b"}, {"share", "amount b"}, {"proportion", "amount b"},
    {"soft", "softness"}, {"blur", "softness"}, {"rough", "roughness"}, {"sides", "side cover"},
    {"line", "line width"}, {"lines", "line width"}, {"thickness", "width"}, {"spread", "span"},
};

void add(std::unordered_map<std::string, int>& m, std::vector<Name>& names, const std::string& phrase, int id, bool primary,
         bool plural = false) {
  std::string k = normName(phrase);
  if (k.empty()) return;
  if (m.count(k)) return;  // (the first one keeps it: a texture's own name before another's alias)
  m[k] = id;
  names.push_back({k, id, primary, plural});
}
int words(const std::string& k) { return (int)std::count(k.begin(), k.end(), ' ') + 1; }
}  // namespace

void Vocab::build(const Registry& reg) {
  tex.clear(); model.clear(); mix.clear(); colour.clear();
  texNames.clear(); modelNames.clear(); mixNames.clear(); colourNames.clear();
  // own names first, then aliases, then the automatic forms (so a real name always wins)
  for (int i = 0; i < reg.textureCount(); i++) add(tex, texNames, reg.tex(i).name, i, true);
  for (int i = 0; i < reg.modelCount(); i++) add(model, modelNames, reg.model(i).name, i, true);
  for (int i = 0; i < reg.textureCount(); i++)
    for (auto& a : reg.tex(i).aliases) add(tex, texNames, a, i, false);
  for (int i = 0; i < reg.modelCount(); i++)
    for (auto& a : reg.model(i).aliases) add(model, modelNames, a, i, false);
  for (int i = 0; i < reg.textureCount(); i++) {
    std::string k = normName(reg.tex(i).name);
    size_t sp = k.find(' ');
    if (sp != std::string::npos && k.find(' ', sp + 1) == std::string::npos) add(tex, texNames, k.substr(sp + 1) + " " + k.substr(0, sp), i, false);
  }
  for (int i = 0; i < reg.modelCount(); i++) {
    std::string k = normName(reg.model(i).name);
    size_t sp = k.find(' ');
    if (sp != std::string::npos && k.find(' ', sp + 1) == std::string::npos) add(model, modelNames, k.substr(sp + 1) + " " + k.substr(0, sp), i, false);
  }
  // plurals (and a singular for names that are plural already: "stairs" -> "stair")
  auto plural = [](const std::string& k) {
    if (k.empty()) return k;
    char last = k.back();
    if (last == 's' || last == 'x' || (k.size() > 1 && k.compare(k.size() - 2, 2, "ch") == 0)) return k + "es";
    if (last == 'y' && k.size() > 1 && std::string("aeiou").find(k[k.size() - 2]) == std::string::npos) return k.substr(0, k.size() - 1) + "ies";
    return k + "s";
  };
  size_t nm = modelNames.size();
  for (size_t i = 0; i < nm; i++) {
    const std::string k = modelNames[i].text;
    int id = modelNames[i].id;
    if (k.back() == 's' && k.size() > 3 && k[k.size() - 2] != 's' && k[k.size() - 2] != 'u') add(model, modelNames, k.substr(0, k.size() - 1), id, false, true);
    else add(model, modelNames, plural(k), id, false, true);
  }
  size_t nt = texNames.size();
  for (size_t i = 0; i < nt; i++) {
    const std::string k = texNames[i].text;
    if (k.back() != 's') add(tex, texNames, plural(k), texNames[i].id, false, true);
    else if (k.size() > 3 && k[k.size() - 2] != 's' && k[k.size() - 2] != 'u') add(tex, texNames, k.substr(0, k.size() - 1), texNames[i].id, false, true);
  }
  for (int i = 0; i < MIX_COUNT; i++) add(mix, mixNames, kMixWords[i], i, true);
  for (auto& s : kMixSyn) add(mix, mixNames, s.w, s.mode, false);
  // colour names, and "gray" where they say "grey"
  const auto& cn = reg.colourNames();
  for (int i = 0; i < (int)cn.size(); i++) add(colour, colourNames, cn[(size_t)i].name, i, true);
  for (int i = 0; i < (int)cn.size(); i++) {
    std::string k = normName(cn[(size_t)i].name);
    size_t at = k.find("grey");
    if (at != std::string::npos) add(colour, colourNames, k.replace(at, 4, "gray"), i, false);
  }
  maxWords = 1;
  for (auto& n : texNames) maxWords = std::max(maxWords, words(n.text));
  for (auto& n : modelNames) maxWords = std::max(maxWords, words(n.text));
  for (auto& n : mixNames) maxWords = std::max(maxWords, words(n.text));
  for (auto& n : colourNames) maxWords = std::max(maxWords, words(n.text));
  version = reg.contentVersion();
}

int Vocab::match(const std::unordered_map<std::string, int>& m, const std::vector<std::string>& w, size_t i, int& n) const {
  n = 0;
  int best = -1;
  std::string k;
  for (int len = 1; len <= maxWords && i + (size_t)len <= w.size(); len++) {
    std::string part = normName(w[i + (size_t)len - 1]);
    if (part.empty()) break;
    k = len == 1 ? part : k + " " + part;
    auto it = m.find(k);
    if (it != m.end()) { best = it->second; n = len; }
  }
  return best;
}

bool Vocab::compound(const std::string& w, int& t, int& md, int* cutOut) const {
  std::string k = normName(w);
  if (k.find(' ') != std::string::npos || k.size() < 4) return false;
  for (size_t cut = k.size() - 2; cut >= 2; cut--) {  // (the longest texture name first)
    auto a = tex.find(k.substr(0, cut));
    auto b = model.find(k.substr(cut));
    if (a != tex.end() && b != model.end()) {
      t = a->second;
      md = b->second;
      if (cutOut) *cutOut = (int)cut;
      return true;
    }
  }
  return false;
}

int editDistance(const std::string& a, const std::string& b, int cap) {
  const size_t n = a.size(), m = b.size();
  if ((int)(n > m ? n - m : m - n) > cap) return cap + 1;
  std::vector<int> prev2(m + 1), prev(m + 1), cur(m + 1);
  for (size_t j = 0; j <= m; j++) prev[j] = (int)j;
  for (size_t i = 1; i <= n; i++) {
    cur[0] = (int)i;
    int rowMin = cur[0];
    for (size_t j = 1; j <= m; j++) {
      int c = a[i - 1] == b[j - 1] ? 0 : 1;
      cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + c});
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) cur[j] = std::min(cur[j], prev2[j - 2] + 1);
      rowMin = std::min(rowMin, cur[j]);
    }
    if (rowMin > cap) return cap + 1;
    prev2 = prev;
    prev = cur;
  }
  return prev[m];
}

std::vector<std::string> Vocab::near(const std::vector<Name>& names, const std::string& w, int max) const {
  std::string k = normName(w);
  std::vector<std::pair<int, std::string>> c;
  for (auto& nm : names) {
    const int cap = maxTypos(k.size());
    int d = editDistance(k, nm.text, 2);
    if (d > cap && !(k.size() >= 3 && nm.text.compare(0, k.size(), k) == 0)) continue;
    if (d > 2) d = 2;
    c.push_back({d * 2 + (nm.primary ? 0 : 1), nm.text});
  }
  std::sort(c.begin(), c.end());
  std::vector<std::string> out;
  for (auto& x : c) {
    if (std::find(out.begin(), out.end(), x.second) != out.end()) continue;
    out.push_back(x.second);
    if ((int)out.size() >= max) break;
  }
  return out;
}

int Vocab::mixParam(int mode, const std::string& word) {
  if (mode <= 0 || mode >= MIX_COUNT) return -1;
  std::string w = normName(word);
  for (auto& s : kParamSyn)
    if (w == s.w) { w = s.is; break; }
  for (int i = 0; i < 4; i++)
    if (normName(kMixParamNames[mode][i]) == w) return i;
  // "amount" for a mode whose amount has another name (density, width, strength...)
  if (w == "amount b") return mixAmountParam(mode);
  return -1;
}
int Vocab::mixAmountParam(int mode) {
  switch (mode) {
    case MIX_EDGE: case MIX_TOP: return 0;
    case MIX_CHECKER: case MIX_NONE: return -1;
    default: return 1;
  }
}
std::string Vocab::mixName(int mode) { return mode >= 0 && mode < MIX_COUNT ? kMixWords[mode] : "none"; }

const Vocab& vocab(const Registry& reg) {
  static std::mutex mu;
  static std::unique_ptr<Vocab> v;
  std::lock_guard<std::mutex> l(mu);
  if (!v || v->version != reg.contentVersion()) {
    auto nv = std::make_unique<Vocab>();
    nv->build(reg);
    v = std::move(nv);
  }
  return *v;
}

bool direction(const std::string& w, Dir& o) {
  static const struct { const char* w; int x, y, z, kind; } k[] = {
      {"north", 0, 0, -1, 0}, {"south", 0, 0, 1, 0}, {"east", 1, 0, 0, 0}, {"west", -1, 0, 0, 0},
      {"up", 0, 1, 0, 0}, {"upward", 0, 1, 0, 0}, {"upwards", 0, 1, 0, 0}, {"down", 0, -1, 0, 0},
      {"downward", 0, -1, 0, 0}, {"downwards", 0, -1, 0, 0}, {"above", 0, 1, 0, 0}, {"below", 0, -1, 0, 0},
      {"under", 0, -1, 0, 0}, {"beneath", 0, -1, 0, 0}, {"underneath", 0, -1, 0, 0},
      {"higher", 0, 1, 0, 0}, {"lower", 0, -1, 0, 0},
      {"northeast", 1, 0, -1, 0}, {"northwest", -1, 0, -1, 0}, {"southeast", 1, 0, 1, 0}, {"southwest", -1, 0, 1, 0},
      {"forward", 0, 0, 1, 1}, {"forwards", 0, 0, 1, 1}, {"ahead", 0, 0, 1, 1}, {"front", 0, 0, 1, 1},
      {"back", 0, 0, -1, 1}, {"backward", 0, 0, -1, 1}, {"backwards", 0, 0, -1, 1}, {"behind", 0, 0, -1, 1},
      {"left", -1, 0, 0, 1}, {"right", 1, 0, 0, 1},
  };
  for (auto& e : k)
    if (w == e.w) { o.d = ivec3(e.x, e.y, e.z); o.kind = e.kind; return true; }
  return false;
}
const char* dirName(ivec3 d) {
  if (d == ivec3(0, 0, -1)) return "north";
  if (d == ivec3(0, 0, 1)) return "south";
  if (d == ivec3(1, 0, 0)) return "east";
  if (d == ivec3(-1, 0, 0)) return "west";
  if (d == ivec3(0, 1, 0)) return "up";
  if (d == ivec3(0, -1, 0)) return "down";
  return "";
}

}  // namespace cmd
