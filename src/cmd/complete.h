#pragma once
// Suggestions while typing a command: what the grammar allows at the caret (commands, keywords, textures, models,
// mixes, places, players, variables), matched to what is typed of the word (its start, a word inside a name, the
// letters in order, a typo or two), ranked by how well it fits, how often you use it and what you look at; the grey
// rest of the line after the caret (the rest of the best word, then what the command still needs); and the line
// under the input (what is wrong, else how the command goes).
#include <string>
#include <unordered_map>
#include <vector>
#include "cmd/ast.h"

class Registry;

namespace cmd {

enum SuggestKind : uint8_t {
  SK_WORD = 0, SK_VERB, SK_KEYWORD, SK_FLAG, SK_TEXTURE, SK_MODEL, SK_MIX, SK_PLACE, SK_PLAYER, SK_VARIABLE,
  SK_DEFINITION, SK_VALUE, SK_COLOUR
};

struct Suggestion {
  std::string text;   // what goes in (in place of the word being typed)
  std::string desc;   // one line: what it is
  uint8_t kind = SK_WORD;
  int tex = -1, model = -1;  // a block icon
  int rgb = -1;              // a colour (0xRRGGBB): the icon's block in it
  int score = 0;
  int from = -1;      // where what it replaces starts, when that is before the word ("oak pl" -> oak planks)
};

struct CompleteCtx {
  std::vector<std::string> players;      // names (without @)
  std::vector<std::string> variables;    // names (without $)
  std::vector<std::string> definitions;
  std::unordered_map<std::string, int> recent;  // word -> how often it was used
  int lookTex = -1, lookModel = -1;      // the block you look at
  int heldTex = -1, heldModel = -1;      // the block in your hand
};

struct Completion {
  int from = 0, to = 0;    // the word being typed (a suggestion replaces these bytes)
  std::string typed;       // what is typed of it (up to the caret)
  std::vector<Suggestion> items;
  std::string ghost;       // grey text after the caret
  std::string hint;        // the line under the input
  bool hintError = false;
};

Completion complete(const Script& sc, const Registry& reg, int caret, const CompleteCtx& cx, size_t max = 40);
// the text after accepting suggestion s at the word [from, to): the new text and where the caret goes
std::string applySuggestion(const std::string& text, const Completion& c, const Suggestion& s, int& caret);

}  // namespace cmd
