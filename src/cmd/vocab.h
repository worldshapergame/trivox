#pragma once
// Trivox commands: the names commands know. Textures, models and mix modes by their names with spaces for _
// ("planks oak"), their two words the other way round ("oak planks"), plurals of models ("slabs"), every alias the
// content gives (game.alias, `aliases = {...}`), and texture+model words run together ("icecube" = ice + cube).
// Built from the registry and built again when its content changes.
#include <string>
#include <vector>
#include <unordered_map>
#include "core/math.h"

class Registry;

namespace cmd {

// a name and what it names (primary: its own name; plural: a plural or singular made from another name, which
// commands understand but suggestions do not offer)
struct Name { std::string text; int id; bool primary; bool plural = false; };

struct Vocab {
  uint32_t version = 0;
  std::unordered_map<std::string, int> tex, model, mix;  // normalized phrase -> id
  std::vector<Name> texNames, modelNames, mixNames;      // every phrase (suggestions)
  // colour names (game.colours; "gray" for every "grey"): phrase -> index in Registry::colourNames()
  std::unordered_map<std::string, int> colour;
  std::vector<Name> colourNames;
  int maxWords = 1;                                      // the longest name, in words
  void build(const Registry& reg);
  // the longest name of each kind made of words[i..] (normalized words); n: how many words it took
  int matchTex(const std::vector<std::string>& w, size_t i, int& n) const { return match(tex, w, i, n); }
  int matchModel(const std::vector<std::string>& w, size_t i, int& n) const { return match(model, w, i, n); }
  int matchMix(const std::vector<std::string>& w, size_t i, int& n) const { return match(mix, w, i, n); }
  int matchColour(const std::vector<std::string>& w, size_t i, int& n) const { return match(colour, w, i, n); }
  // one word that is a texture and a model run together ("icecube", "glasspane")
  bool compound(const std::string& w, int& tex, int& model, int* cut = nullptr) const;
  // the closest names of a kind to a mistyped word (edit distance <= 2, or a known prefix)
  std::vector<std::string> near(const std::vector<Name>& names, const std::string& w, int max = 3) const;
  int match(const std::unordered_map<std::string, int>& m, const std::vector<std::string>& w, size_t i, int& n) const;
  // a mix mode's parameter (0..3) named by a word ("scale", "amount", "soft"...), -1 when it has none of that name
  static int mixParam(int mode, const std::string& word);
  // the parameter a bare "30%" after a mix mode sets (its amount, density, width...), -1 when none
  static int mixAmountParam(int mode);
  static std::string mixName(int mode);  // as commands write it ("veins", "top cover")
};

// built (again) for the registry's current content; main thread or any thread once built
const Vocab& vocab(const Registry& reg);

// directions: world (north = -z, east = +x, up = +y) or yours (forward, back, left, right: kind 1)
struct Dir { ivec3 d; int kind; };  // kind 0 world, 1 view (d: x right, y up, z forward)
bool direction(const std::string& w, Dir& out);
const char* dirName(ivec3 d);  // "north", "up"... ("" when it is not one of the six)

int editDistance(const std::string& a, const std::string& b, int cap = 3);
// how many typos a word of this length may hold and still suggest a name ("st": none, "stne": 1, "cobblestnoe": 2)
inline int maxTypos(size_t len) { return len <= 2 ? 0 : len <= 5 ? 1 : 2; }

}  // namespace cmd
