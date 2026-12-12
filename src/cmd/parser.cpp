#include "cmd/parser.h"
#include "cmd/lexer.h"
#include "cmd/vocab.h"
#include "cmd/schema.h"
#include "world/registry.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace cmd {

const char* kindName(uint32_t k) {
  if (k & K_TARGET) return "what (blocks or an area)";
  if (k & K_AREA) return "an area";
  if (k & K_POS) return "a place";
  if (k & K_FILTER) return "what blocks";
  if (k & K_BLOCK) return "a block";
  if (k & K_PLAYERS) return "who";
  if (k & K_DURATION) return "how long";
  if (k & K_ANGLE) return "an angle";
  if (k & K_SIZE) return "a size";
  if (k & K_NUM) return "a number";
  if (k & K_GROUP) return "{ commands }";
  if (k & K_COND) return "a condition";
  if (k & K_TEXT) return "some text";
  if (k & K_VAR) return "a $variable";
  if (k & K_BOOL) return "on or off";
  if (k & K_DIR) return "a direction";
  if (k & K_AXIS) return "an axis";
  if (k & (K_WORD | K_NAME)) return "a word";
  if (k & K_ANY) return "a value";
  if (k & K_VERB) return "a command";
  if (k & K_MODEL) return "a model";
  if (k & K_MIX) return "how they mix";
  if (k & K_TRIGGER) return "when it runs";
  return "something";
}

namespace {

bool inList(const std::string& s, std::initializer_list<const char*> l) {
  for (const char* x : l)
    if (s == x) return true;
  return false;
}

const std::initializer_list<const char*> kProps = {
    "air", "solid", "solids", "liquid", "liquids", "fluid", "fluids", "gas", "gases", "powder", "powders", "glowing",
    "glow", "lights", "emissive", "transparent", "translucent", "clear", "opaque", "explosive", "explosives", "turned",
    "transformed", "rotated", "mixed", "layered", "anything", "everything", "blocks", "block", "any", "nonair", "static",
    "coloured", "colored", "painted", "uncoloured", "uncolored", "unpainted"};
std::string canonicalProp(const std::string& w) {
  if (inList(w, {"solids"})) return "solid";
  if (inList(w, {"liquids", "fluid", "fluids"})) return "liquid";
  if (inList(w, {"gases"})) return "gas";
  if (inList(w, {"powders"})) return "powder";
  if (inList(w, {"glow", "lights", "emissive"})) return "glowing";
  if (inList(w, {"translucent", "clear"})) return "transparent";
  if (inList(w, {"explosives"})) return "explosive";
  if (inList(w, {"transformed", "rotated"})) return "turned";
  if (inList(w, {"everything", "blocks", "block", "any", "nonair"})) return "anything";
  if (inList(w, {"colored", "painted"})) return "coloured";
  if (inList(w, {"uncolored", "unpainted"})) return "uncoloured";
  return w;
}

int faceOfDir(ivec3 d) {
  for (int f = 0; f < 6; f++)
    if (DIRS[f] == d) return f;
  return -1;
}

struct Mat {
  int tex = -1, model = -1, n = 0;
  int bothModel = -1;   // the texture's words name a model too ("crystal", "reed")
  int cut = -1;         // one word run together ("icecube"): where the model starts
};

struct Parser {
  const Registry& reg;
  const Vocab& vb;
  Script& sc;
  const ParseOpts& o;
  std::vector<Token> t;
  std::vector<std::string> w;  // each word normalized ("" for what is not a word)
  size_t i = 0, end = 0;
  const CmdDef* cmd = nullptr;
  int noAnd = 0;     // "checker of A and B": and is not a mix there
  std::shared_ptr<BlockAst> lastBlk;  // the block the statement named last (running {...} after a phrase goes to it)
  int depth = 0;

  Parser(const Registry& r, Script& s, const ParseOpts& op, const std::string& src, int base, int d)
      : reg(r), vb(vocab(r)), sc(s), o(op), depth(d) {
    for (auto& k : lex(src, base)) {
      if (k.t == T::Comment) {
        Span sp;
        sp.pos = k.pos;
        sp.len = k.len;
        sp.cat = Cat::Comment;
        sc.spans.push_back(sp);
        continue;
      }
      if (k.t == T::End) continue;
      t.push_back(std::move(k));
    }
    w.resize(t.size());
    for (size_t k = 0; k < t.size(); k++)
      if (t[k].t == T::Word) w[k] = normName(t[k].text);
    end = t.size();
  }

  // ------------------------------------------------------------------ tokens
  bool done() const { return i >= end; }
  bool isWord(size_t k) const { return k < end && t[k].t == T::Word; }
  bool wd(size_t k, const char* s) const { return isWord(k) && w[k] == s; }
  bool is(const char* s) const { return wd(i, s); }
  bool sym(size_t k, const char* s) const { return k < end && t[k].t == T::Sym && t[k].text == s; }
  bool isSym(const char* s) const { return sym(i, s); }
  bool isTok(T ty) const { return i < end && t[i].t == ty; }
  // words at k making up a phrase ("in front of"; "upside-down" as one word or two): how many tokens, 0 if not
  int phrase(size_t k, const std::string& ph) const {
    if (ph.empty() || !isWord(k)) return 0;
    std::string acc;
    for (size_t j = k; j < end && t[j].t == T::Word; j++) {
      acc = acc.empty() ? w[j] : acc + " " + w[j];
      if (acc == ph) return (int)(j - k + 1);
      if (acc.size() >= ph.size() || ph.compare(0, acc.size(), acc) != 0) return 0;
    }
    return 0;
  }
  int endPos() const {
    if (i == 0 || t.empty()) return t.empty() ? 0 : t[0].pos;
    size_t k = std::min(i, t.size()) - 1;
    return t[k].pos + t[k].len;
  }
  int posAt() const { return i < end ? t[i].pos : endPos(); }

  // ------------------------------------------------------------------ marks
  void mark(size_t k, Cat c, uint8_t outline = O_NONE, uint8_t deco = 0, int id = -1, uint8_t axis = 0) {
    if (k >= t.size()) return;
    Span s;
    s.pos = t[k].pos;
    s.len = t[k].len;
    s.cat = c;
    s.outline = outline;
    s.deco = deco;
    s.id = id;
    s.axis = axis;
    s.depth = depth;
    sc.spans.push_back(s);
  }
  void markN(size_t k, int n, Cat c, uint8_t outline = O_NONE, uint8_t deco = 0, int id = -1) {
    for (int j = 0; j < n; j++) mark(k + (size_t)j, c, outline, deco, id);
  }
  void error(size_t k, const std::string& msg, std::vector<std::string> fixes = {}) {
    Diag d;
    if (k < end && k < t.size()) {
      d.pos = t[k].pos;
      d.len = t[k].len;
      mark(k, Cat::Error, O_NONE, D_ERROR);
    } else {
      d.pos = endPos();
      d.len = 0;
    }
    d.msg = msg;
    d.fixes = std::move(fixes);
    sc.diags.push_back(std::move(d));
  }
  void assume(int pos, int len, const std::string& msg) {
    Diag d;
    d.pos = pos;
    d.len = len;
    d.msg = msg;
    d.error = false;
    sc.diags.push_back(std::move(d));
  }
  void expect(uint32_t kinds, std::vector<std::string> words = {}) {
    Expect e;
    e.pos = posAt();
    e.kinds = kinds;
    e.words = std::move(words);
    sc.expects.push_back(std::move(e));
  }
  NodeP mk(N k, size_t from) const {
    auto n = std::make_shared<Node>();
    n->k = k;
    n->pos = from < t.size() ? t[from].pos : endPos();
    return n;
  }
  NodeP fin(NodeP n) const {
    n->len = std::max(0, endPos() - n->pos);
    return n;
  }
  struct Mark { size_t i, spans, diags, expects; };
  Mark save() const { return {i, sc.spans.size(), sc.diags.size(), sc.expects.size()}; }
  void restore(const Mark& m) {
    i = m.i;
    sc.spans.resize(m.spans);
    sc.diags.resize(m.diags);
    sc.expects.resize(m.expects);
  }
  int errorsSince(const Mark& m) const {
    int n = 0;
    for (size_t k = m.diags; k < sc.diags.size(); k++) n += sc.diags[k].error ? 1 : 0;
    return n;
  }
  bool filler() {
    if (isWord(i) && inList(w[i], {"the", "a", "an", "please", "some"})) {
      mark(i, Cat::Filler);
      i++;
      return true;
    }
    return false;
  }
  void fillers() {
    while (filler()) {}
  }

  // ------------------------------------------------------------------ names
  // a flag of the command being read starts at k ("fill ... with stone hollow": hollow is the flag, not the model)
  bool flagAt(size_t k) const {
    if (!cmd || !isWord(k)) return false;
    for (auto& f : cmd->flagList)
      for (auto& sp : f)
        if (phrase(k, sp)) return true;
    return false;
  }
  Mat material(size_t k) const {
    Mat m;
    if (!isWord(k)) return m;
    int nt = 0, nm = 0;
    int tx = vb.matchTex(w, k, nt), md = vb.matchModel(w, k, nm);
    if (k + (size_t)nt > end) tx = -1;
    if (k + (size_t)nm > end || flagAt(k)) md = -1;
    if (tx >= 0 && nt >= nm) {
      m.tex = tx;
      m.n = nt;
      if (md >= 0 && nm == nt) m.bothModel = md;
      int n2 = 0;
      int md2 = k + (size_t)nt < end && !flagAt(k + (size_t)nt) ? vb.matchModel(w, k + (size_t)nt, n2) : -1;
      if (md2 >= 0 && k + (size_t)(nt + n2) <= end) {
        m.model = md2;
        m.n += n2;
        m.bothModel = -1;
      }
      return m;
    }
    if (md >= 0) {
      m.model = md;
      m.n = nm;
      return m;
    }
    int ct, cm, cut = 0;
    if (vb.compound(t[k].text, ct, cm, &cut)) {
      m.tex = ct;
      m.model = cm;
      m.n = 1;
      m.cut = cut;
    }
    return m;
  }
  void markMat(size_t k, const Mat& m, uint8_t outline) {
    if (m.cut >= 0) {  // one word: its texture part and its model part
      Span a;
      a.pos = t[k].pos;
      a.len = m.cut;
      a.cat = Cat::Texture;
      a.outline = outline;
      a.id = m.tex;
      a.deco = reg.tex(m.tex).glow > 0 ? D_GLOW : 0;
      a.depth = depth;
      sc.spans.push_back(a);
      Span b = a;
      b.pos += m.cut;
      b.len = t[k].len - m.cut;
      b.cat = Cat::Model;
      b.id = m.model;
      b.deco = 0;
      sc.spans.push_back(b);
      return;
    }
    int nt = 0;
    if (m.tex >= 0) vb.matchTex(w, k, nt);
    for (int j = 0; j < m.n; j++) {
      bool isTex = j < nt;
      uint8_t deco = isTex && reg.tex(m.tex).glow > 0 ? D_GLOW : 0;
      mark(k + (size_t)j, isTex ? Cat::Texture : Cat::Model, outline, deco, isTex ? m.tex : m.model);
    }
  }
  std::vector<std::string> nearNames(const std::string& word) const {
    auto a = vb.near(vb.texNames, word, 3);
    auto b = vb.near(vb.modelNames, word, 2);
    a.insert(a.end(), b.begin(), b.end());
    return a;
  }
  int dirAt(size_t k, Dir& d) const { return isWord(k) && direction(w[k], d) ? 1 : 0; }
  bool unitWord(size_t k) const {
    if (!isWord(k)) return false;
    std::string u = canonicalUnit(t[k].text);
    // (a phrase of the command followed by its value is not a unit: "height 20 turns 3")
    if (keywordAt(k) && k + 1 < end && (t[k + 1].t == T::Number || t[k + 1].t == T::Var)) return false;
    return !u.empty() && u != "x";
  }
  // "5 north", "2 m above", "$n up": an offset (a number and a direction)
  bool offsetAt(size_t k) const {
    if (k < end && t[k].t == T::Sym && t[k].text == "(") {  // "there + ($i % 3) up": the amount in brackets
      int depth = 0;
      for (size_t j = k; j < end; j++) {
        if (t[j].t != T::Sym) continue;
        if (t[j].text == "(") depth++;
        else if (t[j].text == ")" && --depth == 0) {
          k = j;
          break;
        }
      }
      if (depth) return false;
    } else if (k >= end || (t[k].t != T::Number && t[k].t != T::Var)) {
      return false;
    }
    Dir d;
    if (dirAt(k + 1, d)) return true;
    return unitWord(k + 1) && dirAt(k + 2, d);
  }

  // ------------------------------------------------------------------ what can start where
  bool posWord(size_t k) const {
    if (!isWord(k)) return false;
    return inList(w[k], {"here", "there", "that", "it", "me", "myself", "player", "you", "self", "this", "spawn", "origin",
                         "under", "below", "beneath", "underneath", "above", "over", "atop", "on", "beside", "next",
                         "behind", "top", "bottom", "center", "centre", "middle", "corner", "nearest", "closest",
                         "all", "every", "each", "mark", "zone"}) ||
           phrase(k, "in front of") > 0;
  }
  bool startsPos(size_t k) const {
    if (k >= end) return false;
    const Token& x = t[k];
    if (x.t == T::Number || x.t == T::Rel || x.t == T::View || x.t == T::Var || x.t == T::At) return true;
    if (x.t == T::Sym) return x.text == "(";
    if (x.t != T::Word) return false;
    Dir d;
    return posWord(k) || dirAt(k, d) || material(k).n > 0;
  }
  bool shapeWordAt(size_t k) const {
    if (!isWord(k) || !inList(w[k], {"sphere", "ball", "box", "cube", "cylinder", "tube"})) return false;
    return wd(k + 1, "of") || wd(k + 1, "radius") || wd(k + 1, "size") || wd(k + 1, "at") || wd(k + 1, "around") ||
           wd(k + 1, "with") || (k + 1 < end && t[k + 1].t == T::Number);
  }
  bool areaWord(size_t k) const {
    if (!isWord(k)) return false;
    if (inList(w[k], {"from", "between", "selection", "sel", "selected", "around", "within", "in", "inside", "chunk",
                      "column", "connected", "structure", "building", "zone"}))
      return true;
    if (inList(w[k], {"all", "every", "each"}) && startsFilter(k + 1)) return true;
    return shapeWordAt(k);
  }
  bool startsArea(size_t k) const { return areaWord(k) || startsPos(k); }
  bool propWord(size_t k) const { return isWord(k) && inList(w[k], kProps); }
  // A colour at k: "#c03020", a colour's name ("red", "light blue", "egyptian blue"), "colour" or "color" and a name
  // (a colour even where a texture has that name: "colour sand"), or none ("no colour", "uncoloured"); then how it
  // lies on the texture ("multiply", "soft light") and how much of it ("60%"). How many tokens it takes (0: none
  // there). Texture names come first where it is called: "red sand" is the red sand texture.
  size_t colourAt(size_t k, Paint& out, size_t* nameLen = nullptr) const {
    out = Paint();
    if (k >= end) return 0;
    if (int n = std::max(phrase(k, "no colour"), phrase(k, "no color"))) return (size_t)n;
    if (wd(k, "uncoloured") || wd(k, "uncolored") || wd(k, "unpainted")) return 1;
    size_t j = k;
    if ((wd(j, "colour") || wd(j, "color")) && j + 1 < end && (t[j + 1].t == T::Colour || isWord(j + 1))) j++;
    uint32_t rgb = 0;
    if (t[j].t == T::Colour) {
      rgb = (uint32_t)t[j].num;
      j++;
    } else {
      int nc = 0;
      const int ci = isWord(j) ? vb.matchColour(w, j, nc) : -1;
      if (ci < 0 || ci >= (int)reg.colourNames().size() || j + (size_t)nc > end) return 0;
      rgb = reg.colourNames()[(size_t)ci].rgb;
      j += (size_t)nc;
    }
    if (nameLen) *nameLen = j - k;
    out = Paint::of(rgb, PAINT_PAINT, 255);
    if (isWord(j)) {  // how it lies: "multiply", "soft light"
      int mode = isWord(j + 1) ? paintModeNamed(w[j] + " " + w[j + 1]) : -1, nm = 2;
      if (mode < 0) {
        mode = paintModeNamed(w[j]);
        nm = 1;
      }
      if (mode > PAINT_NONE) {
        out.mode = (uint8_t)mode;
        j += (size_t)nm;
      }
    }
    if (j < end && t[j].t == T::Number && t[j].unit == "%") {  // how much of it
      out.amount = (uint8_t)std::clamp((int)std::lround(t[j].num * 2.55), 0, 255);
      j++;
    }
    return j - k;
  }
  // the words colourAt took: the colour in itself, its mode, its amount
  void markColour(size_t k, size_t n, const Paint& pc) {
    Paint again;
    size_t nameLen = n;
    colourAt(k, again, &nameLen);
    for (size_t j = k; j < k + n && j < end; j++) {
      if (t[j].t == T::Number) mark(j, Cat::Number);
      else if (pc.mode == PAINT_NONE) mark(j, Cat::Keyword);  // ("no colour")
      else if (j >= k + nameLen) mark(j, Cat::Mix);           // (its mode: "soft light")
      else mark(j, Cat::Colour, O_MADE, 0, (int)pc.rgb());
    }
  }
  // "coloured" and the words like it that lead a colour after its texture ("marble coloured #c03020")
  bool colouredWord(size_t k) const {
    return wd(k, "coloured") || wd(k, "colored") || wd(k, "painted") || wd(k, "dyed") || wd(k, "stained");
  }
  bool startsColour(size_t k) const {
    if (k >= end) return false;
    if (t[k].t == T::Colour) return true;
    Paint pc;
    return material(k).n == 0 && colourAt(k, pc) > 0;
  }
  bool startsFilter(size_t k) const {
    if (k >= end) return false;
    if (t[k].t == T::Var) return true;
    if (!isWord(k)) return false;
    if (inList(w[k], {"not", "non", "no", "nearest", "closest"})) return startsFilter(k + 1);
    return propWord(k) || phrase(k, "command block") > 0 || phrase(k, "command blocks") > 0 || material(k).n > 0 ||
           startsColour(k);
  }
  bool startsBlock(size_t k) const {
    if (k >= end) return false;
    const Token& x = t[k];
    if (x.t == T::Var) return true;
    if (x.t == T::Number) return x.unit == "%";
    if (x.t == T::Colour) return true;
    if (!isWord(k)) return false;
    if (inList(w[k], {"air", "nothing", "empty", "void", "random", "randomly", "checker", "checkered", "checkerboard",
                      "chequered", "stripes", "striped"}))
      return true;
    if (w[k] == "gradient" && (wd(k + 1, "from") || wd(k + 1, "of"))) return true;
    return material(k).n > 0 || startsColour(k);
  }
  bool startsPlayers(size_t k) const {
    if (k >= end) return false;
    if (t[k].t == T::At || t[k].t == T::Var) return true;
    if (!isWord(k)) return false;
    if (inList(w[k], {"nearest", "closest"})) return wd(k + 1, "player");
    if (w[k] == "all") return wd(k + 1, "players") || wd(k + 1, "of");
    return inList(w[k], {"me", "myself", "player", "you", "everyone", "everybody", "others", "players", "someone"});
  }
  bool startsNum(size_t k) const {
    if (k >= end) return false;
    const Token& x = t[k];
    if (x.t == T::Number || x.t == T::Var) return true;
    if (x.t == T::Sym) return x.text == "(" || x.text == "-";
    if (!isWord(k)) return false;
    if (inList(w[k], {"here", "there", "that", "me", "player", "self", "spawn"}) && sym(k + 1, ".")) return true;  // there.y
    return inList(w[k], {"pi", "sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "abs", "min", "max", "floor", "ceil",
                         "round", "random", "sign", "log", "ln", "exp", "pow", "clamp", "int", "count", "number",
                         "distance", "time", "day", "x", "y", "z"});
  }
  bool canStart(uint32_t kind, size_t k) const {
    if (k >= end) return false;
    if ((kind & K_TARGET) && (startsFilter(k) || startsArea(k))) return true;
    if ((kind & K_AREA) && startsArea(k)) return true;
    if ((kind & K_AXIS) && axisAt(k)) return true;
    if ((kind & K_POS) && startsPos(k)) return true;
    if ((kind & K_FILTER) && startsFilter(k)) return true;
    if ((kind & K_BLOCK) && startsBlock(k)) return true;
    if ((kind & K_PLAYERS) && startsPlayers(k)) return true;
    if ((kind & (K_NUM | K_DURATION | K_ANGLE | K_SIZE)) && startsNum(k)) return true;
    if ((kind & K_GROUP) && t[k].t == T::Group) return true;
    if ((kind & K_TRIGGER) && extraAt(k)) return true;
    if ((kind & K_VAR) && t[k].t == T::Var) return true;
    if ((kind & K_BOOL) && isWord(k) && inList(w[k], {"on", "off", "yes", "no", "true", "false", "toggle"})) return true;
    if ((kind & K_DIR)) {
      Dir d;
      if (dirAt(k, d)) return true;
    }
    if ((kind & (K_WORD | K_NAME)) && (isWord(k) || t[k].t == T::String)) return true;
    if (kind & (K_TEXT | K_COND | K_ANY)) return t[k].t != T::Group || (kind & K_ANY);
    return false;
  }

  // ------------------------------------------------------------------ values
  NodeP value(uint32_t kind) {
    if (kind != K_TEXT) fillers();  // (text is taken as written: "say a word")
    if ((kind & K_AXIS) && axisAt(i)) return axisNode();
    if (kind & K_DIR) {
      Dir d;
      if (dirAt(i, d)) return dirNode();
    }
    if (kind & K_SIZE) return dims();
    if (kind & K_TRIGGER) return trigger();
    if ((kind & K_TARGET) && (kind & K_PLAYERS) && startsPlayers(i) && !startsFilter(i) && !startsArea(i)) return players();
    if (kind & K_TARGET) return target();
    if (kind & K_AREA) return area();
    if (kind & K_POS) return pos();
    if (kind & K_FILTER) return filter();
    if (kind & K_BLOCK) return block();
    if (kind & K_PLAYERS) return players();
    if (kind & (K_NUM | K_DURATION | K_ANGLE)) return num();
    if ((kind & K_GROUP) && (isTok(T::Group) || !(kind & (K_TEXT | K_ANY | K_COND)))) return group();
    if (kind & K_COND) return cond();
    if (kind & K_VAR) return var();
    if (kind & (K_WORD | K_NAME | K_BOOL | K_DIR | K_AXIS)) return word();
    if (kind & K_TEXT) return text();
    if (kind & K_ANY) return any();
    return nullptr;
  }

  // an axis: x, y, z (the x axis), vertical(ly), horizontal(ly) or sideways (your left-right), a direction (north,
  // up, left...: it has a sense, which a turn follows), or two directions of one axis (left-right, north-south).
  // v: the axis; a: 0 the world's, 1 yours (x right, y up, z forward); b: 1 when it has a sense
  static bool axisOf(const std::string& x, ivec3& v, int& kind, bool& sense) {
    sense = false;
    kind = 0;
    if (x == "x") { v = ivec3(1, 0, 0); return true; }
    if (x == "y" || x == "vertical" || x == "vertically" || x == "upright") { v = ivec3(0, 1, 0); return true; }
    if (x == "z") { v = ivec3(0, 0, 1); return true; }
    if (x == "horizontal" || x == "horizontally" || x == "sideways") { v = ivec3(1, 0, 0); kind = 1; return true; }
    auto single = [](ivec3 d) { return std::abs(d.x) + std::abs(d.y) + std::abs(d.z) == 1; };
    Dir d;
    if (direction(x, d)) {
      if (!single(d.d)) return false;  // (not north-east)
      v = d.d;
      kind = d.kind;
      sense = true;
      return true;
    }
    size_t sp = x.find(' ');
    if (sp != std::string::npos) {  // left-right, north-south, up-down
      Dir a, b;
      std::string second = x.substr(sp + 1);
      if (second.compare(0, 3, "to ") == 0) second = second.substr(3);  // left to right
      if (direction(x.substr(0, sp), a) && direction(second, b) && a.kind == b.kind && single(a.d) &&
          a.d + b.d == ivec3(0, 0, 0)) {
        v = ivec3(std::abs(a.d.x), std::abs(a.d.y), std::abs(a.d.z));
        kind = a.kind;
        return true;
      }
    }
    return false;
  }
  bool axisAt(size_t k) const {
    if (!isWord(k)) return false;
    ivec3 v;
    int kind;
    bool sense;
    return axisOf(w[k], v, kind, sense);
  }
  NodeP axisNode() {
    auto n = mk(N::Word, i);
    int kind;
    bool sense;
    axisOf(w[i], n->v, kind, sense);
    n->s = "axis";
    n->a = kind;
    n->b = sense ? 1 : 0;
    uint8_t ax = w[i] == "x" ? 1 : w[i] == "y" ? 2 : w[i] == "z" ? 3 : 0;
    mark(i, Cat::Direction, O_NONE, 0, -1, ax);
    i++;
    if (is("axis")) {
      mark(i, Cat::Keyword);
      i++;
    }
    return fin(n);
  }
  NodeP dirNode() {
    Dir d;
    dirAt(i, d);
    auto n = mk(N::Word, i);
    n->s = "dir";
    n->v = d.d;
    n->a = d.kind;
    mark(i, Cat::Direction);
    i++;
    return fin(n);
  }
  // a size: 10, 10 by 6 by 8, 10 x 6 x 8, 10x6x8, 10 6 8 (width, height, depth); each a plain number, a $variable or
  // a ( calculation )
  NodeP dims() {
    auto n = mk(N::Word, i);
    n->s = "size";
    for (int k = 0; k < 3; k++) {
      if (!startsNum(i) || (isWord(i) && inList(w[i], {"x", "y", "z"}))) {
        if (k == 0) {
          expect(K_SIZE);
          error(i, "a size should be here (10, or 10 by 6 by 8)");
          return nullptr;
        }
        break;
      }
      NodeP v = unary();
      if (!v) return nullptr;
      if (v->k == N::Num && v->unit == "x") v->unit.clear();  // 10x6x8
      n->kids.push_back(v);
      if (k == 2) break;
      if (is("by") || is("x") || isSym("*") || isSym("\xC3\x97")) {
        size_t sep = i;
        if (!startsNum(i + 1)) break;
        mark(sep, isTok(T::Word) ? Cat::Keyword : Cat::Operator);
        i++;
        continue;
      }
      if (!(i < end && t[i].t == T::Number)) break;  // 10 6 8
    }
    return fin(n);
  }
  NodeP var() {
    if (!isTok(T::Var)) {
      expect(K_VAR);
      error(i, "a $variable should be here");
      return nullptr;
    }
    auto n = mk(N::Var, i);
    n->s = t[i].text;
    mark(i, Cat::Variable);
    i++;
    return fin(n);
  }
  NodeP word() {
    if (done()) {
      error(i, "a word is missing");
      return nullptr;
    }
    auto n = mk(N::Word, i);
    if (t[i].t == T::String) {
      n->s = t[i].text;
      mark(i, Cat::String);
    } else if (t[i].t == T::Number) {
      n->k = N::Num;
      n->num = t[i].num;
      n->unit = t[i].unit;
      mark(i, Cat::Number);
    } else {
      n->s = t[i].t == T::Word ? w[i] : t[i].text;
      mark(i, Cat::Keyword);
    }
    i++;
    return fin(n);
  }
  NodeP text() {
    if (done()) {
      expect(K_TEXT);
      error(i, "the text is missing");
      return nullptr;
    }
    auto n = mk(N::Str, i);
    if (t[i].t == T::String && (i + 1 == end || keywordAt(i + 1) || flagAt(i + 1))) {
      n->s = t[i].text;
      mark(i, Cat::String);
      i++;
      return fin(n);
    }
    // the rest of the statement as written ($variables in it are filled in)
    int a = t[i].pos, b = t[end - 1].pos + t[end - 1].len;
    n->s = sc.src.substr((size_t)a, (size_t)(b - a));
    for (; i < end; i++) mark(i, t[i].t == T::Var ? Cat::Variable : Cat::String);
    if (n->s.size() >= 2 && n->s.front() == '"' && n->s.back() == '"') n->s = n->s.substr(1, n->s.size() - 2);
    return fin(n);
  }
  NodeP group() {
    if (!isTok(T::Group)) {
      expect(K_GROUP, {"{"});
      error(i, "a { ... } group of commands should be here");
      return nullptr;
    }
    const Token g = t[i];
    auto n = mk(N::Group, i);
    n->s = g.text;  // (as written: what a command block made with it holds)
    Span open;
    open.pos = g.pos;
    open.len = 1;
    open.cat = Cat::Brace;
    open.depth = depth;
    sc.spans.push_back(open);
    if (g.closed) {
      Span close = open;
      close.pos = g.pos + g.len - 1;
      sc.spans.push_back(close);
    } else {
      Diag d;
      d.pos = g.pos;
      d.len = 1;
      d.msg = "this { has no } to close it";
      sc.diags.push_back(d);
    }
    auto sub = std::make_shared<Script>();
    sub->src = sc.src;
    Parser p2(reg, sc, o, g.text, g.inner, depth + 1);
    p2.statements(sub->stmts);
    n->script = sub;
    i++;
    return fin(n);
  }

  // ---- numbers
  NodeP num() { return expr(1); }
  int prec(size_t k, std::string& op) const {
    if (k >= end || t[k].t != T::Sym) return 0;
    const std::string& s = t[k].text;
    if (s == "+" || s == "-") { op = s; return 1; }
    if (s == "*" || s == "/" || s == "%") { op = s; return 2; }
    if (s == "\xC3\x97") { op = "*"; return 2; }
    if (s == "\xC3\xB7") { op = "/"; return 2; }
    if (s == "^") { op = s; return 3; }
    return 0;
  }
  NodeP expr(int minPrec) {
    NodeP lhs = unary();
    if (!lhs) return nullptr;
    for (;;) {
      std::string op;
      int p = prec(i, op);
      if (!p || p < minPrec) break;
      if ((op == "+" || op == "-") && offsetAt(i + 1)) break;  // "there + 2 up": the place takes it
      size_t at = i;
      mark(i, Cat::Operator);
      i++;
      NodeP rhs = expr(op == "^" ? p : p + 1);
      if (!rhs) {
        error(at, "a number should follow " + op);
        return lhs;
      }
      auto b = std::make_shared<Node>();
      b->k = N::Bin;
      b->s = op;
      b->pos = lhs->pos;
      b->kids = {lhs, rhs};
      lhs = fin(b);
    }
    return lhs;
  }
  NodeP prop(NodeP base) {
    // .x .y .z after a place ("there.y", "$p.x")
    if (isSym(".") && isWord(i + 1) && inList(w[i + 1], {"x", "y", "z"})) {
      mark(i, Cat::Operator);
      mark(i + 1, Cat::Property);
      auto n = std::make_shared<Node>();
      n->k = N::Prop;
      n->pos = base->pos;
      n->s = w[i + 1];
      n->kids = {base};
      i += 2;
      return fin(n);
    }
    return base;
  }
  NodeP unary() {
    if (done()) {
      expect(K_NUM);
      error(i, "a number is missing");
      return nullptr;
    }
    size_t s = i;
    if (isSym("-")) {
      mark(i, Cat::Operator);
      i++;
      NodeP x = unary();
      if (!x) return nullptr;
      auto n = mk(N::Neg, s);
      n->kids = {x};
      return fin(n);
    }
    if (isSym("(")) {
      mark(i, Cat::Operator);
      i++;
      NodeP x = expr(1);
      if (isSym(")")) {
        mark(i, Cat::Operator);
        i++;
      } else {
        error(i, "a ) is missing");
      }
      return x;
    }
    const Token& k = t[i];
    if (k.t == T::Number) {
      auto n = mk(N::Num, i);
      n->num = k.num;
      n->unit = k.unit;
      mark(i, Cat::Number);
      i++;
      if (n->unit.empty() && unitWord(i) && !(isWord(i) && (w[i] == "b" || w[i] == "c") && offsetAt(i))) {
        n->unit = canonicalUnit(t[i].text);
        mark(i, Cat::Unit);
        i++;
      }
      return fin(n);
    }
    if (k.t == T::Var) {
      auto n = mk(N::Var, i);
      n->s = k.text;
      mark(i, Cat::Variable);
      i++;
      return prop(fin(n));
    }
    if (k.t == T::Word) {
      const std::string& x = w[i];
      if (x == "pi") {
        auto n = mk(N::Num, i);
        n->num = 3.14159265358979;
        mark(i, Cat::Number);
        i++;
        return fin(n);
      }
      if (inList(x, {"sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "abs", "min", "max", "floor", "ceil", "round",
                     "random", "sign", "log", "ln", "exp", "pow", "clamp", "int"})) {
        auto n = mk(N::Call, i);
        n->s = x;
        mark(i, Cat::Function);
        i++;
        if (isSym("(")) {
          mark(i, Cat::Operator);
          i++;
          while (!done() && !isSym(")")) {
            NodeP a = expr(1);
            if (!a) break;
            n->kids.push_back(a);
            if (isSym(",")) { mark(i, Cat::Operator); i++; }
            else break;
          }
          if (isSym(")")) { mark(i, Cat::Operator); i++; }
          else error(i, "a ) is missing");
        } else if (x == "random" && startsNum(i)) {  // random 1 to 6
          NodeP a = expr(2);
          if (a) n->kids.push_back(a);
          if (is("to") || is("and")) {
            mark(i, Cat::Keyword);
            i++;
            NodeP b = expr(2);
            if (b) n->kids.push_back(b);
          }
        } else if (x != "random") {
          NodeP a = expr(3);  // sqrt 2
          if (a) n->kids.push_back(a);
        }
        return fin(n);
      }
      if (x == "count" || (x == "number" && wd(i + 1, "of"))) {
        auto n = mk(N::Count, i);
        mark(i, Cat::Function);
        i++;
        if (is("of")) { mark(i, Cat::Keyword); i++; }
        NodeP f = filter();
        if (!f) return nullptr;
        n->kids.push_back(f);
        if (areaWord(i) && !wd(i, "from")) n->kids.push_back(area());
        return fin(n);
      }
      if (x == "distance") {
        auto n = mk(N::Dist, i);
        mark(i, Cat::Function);
        i++;
        NodeP a, b;
        if (is("between")) {
          mark(i, Cat::Keyword);
          i++;
          a = pos();
          if (is("and")) { mark(i, Cat::Keyword); i++; }
          b = pos();
        } else {
          if (is("from")) { mark(i, Cat::Keyword); i++; a = pos(); }
          if (is("to")) { mark(i, Cat::Keyword); i++; b = pos(); }
        }
        n->kids = {a, b};
        return fin(n);
      }
      if (x == "time" || x == "day") {
        auto n = mk(N::Word, i);
        n->s = x;
        mark(i, Cat::Function);
        i++;
        return fin(n);
      }
      if (inList(x, {"x", "y", "z"}) && wd(i + 1, "of")) {
        auto n = mk(N::Prop, i);
        n->s = x;
        mark(i, Cat::Property);
        mark(i + 1, Cat::Keyword);
        i += 2;
        NodeP p = pos();
        if (!p) return nullptr;
        n->kids = {p};
        return fin(n);
      }
      if (inList(x, {"here", "there", "that", "me", "player", "self", "spawn"}) && sym(i + 1, ".")) {
        NodeP p = posTerm();
        return p ? prop(p) : nullptr;
      }
    }
    expect(K_NUM);
    error(i, "a number should be here");
    return nullptr;
  }

  // ---- places
  NodeP pos() {
    NodeP p = pos1();
    // places one after another: 0 40 0, 10 45 5, there
    if (p && isSym(",") && startsPos(i + 1) && !startsBlock(i + 1)) {
      auto l = std::make_shared<Node>();
      l->k = N::PosList;
      l->pos = p->pos;
      l->kids = {p};
      while (isSym(",") && startsPos(i + 1) && !startsBlock(i + 1)) {
        mark(i, Cat::Operator);
        i++;
        NodeP q = pos1();
        if (!q) break;
        l->kids.push_back(q);
      }
      return fin(l);
    }
    return p;
  }
  NodeP pos1() {
    fillers();
    NodeP p = posTerm();
    if (!p) return nullptr;
    while ((isSym("+") || isSym("-")) && offsetAt(i + 1)) {
      bool neg = isSym("-");
      mark(i, Cat::Operator);
      i++;
      NodeP amt = unary();
      Dir d;
      dirAt(i, d);
      mark(i, Cat::Direction);
      i++;
      auto o = std::make_shared<Node>();
      o->k = N::Offset;
      o->pos = p->pos;
      o->v = neg ? ivec3(0, 0, 0) - d.d : d.d;
      o->a = d.kind;
      o->kids = {p, amt};
      p = fin(o);
    }
    return p;
  }
  bool startsCoord(size_t k) const {
    if (k >= end) return false;
    const Token& x = t[k];
    return x.t == T::Number || x.t == T::Rel || x.t == T::View || x.t == T::Var || (x.t == T::Sym && x.text == "(");
  }
  NodeP coord(int ax) {
    if (done()) return nullptr;
    const Token& k = t[i];
    if (k.t == T::Rel || k.t == T::View) {
      auto c = mk(N::Coord, i);
      c->a = k.t == T::Rel ? 1 : 2;
      mark(i, Cat::Number, O_NONE, 0, -1, (uint8_t)(ax + 1));
      NodeP off;
      if (k.hasNum) {
        off = mk(N::Num, i);
        off->num = k.num;
        off->unit = k.unit;
      }
      i++;
      if (!done() && !t[i].spaceBefore && (isTok(T::Var) || isSym("("))) {  // ~$h, ~(2 * $h)
        size_t sp = sc.spans.size();
        NodeP e = unary();
        for (size_t q = sp; q < sc.spans.size(); q++)
          if (sc.spans[q].cat == Cat::Number) sc.spans[q].axis = (uint8_t)(ax + 1);
        if (e) {
          if (off) {
            auto b = std::make_shared<Node>();
            b->k = N::Bin;
            b->s = "+";
            b->kids = {off, e};
            off = b;
          } else {
            off = e;
          }
        }
      }
      if (off) c->kids.push_back(off);
      return fin(c);
    }
    if (!startsCoord(i)) return nullptr;
    size_t s = i, sp = sc.spans.size();
    NodeP e = expr(1);
    if (!e) return nullptr;
    for (size_t q = sp; q < sc.spans.size(); q++)
      if (sc.spans[q].cat == Cat::Number) sc.spans[q].axis = (uint8_t)(ax + 1);
    auto c = mk(N::Coord, s);
    c->kids = {e};
    return fin(c);
  }
  NodeP coords(NodeP first, size_t s, size_t firstSpans) {
    auto c = mk(N::Coords, s);
    for (int ax = 0; ax < 3; ax++) {
      NodeP comp;
      if (ax == 0 && first) {
        for (size_t q = firstSpans; q < sc.spans.size(); q++)
          if (sc.spans[q].cat == Cat::Number) sc.spans[q].axis = 1;
        comp = std::make_shared<Node>();
        comp->k = N::Coord;
        comp->pos = first->pos;
        comp->len = first->len;
        comp->kids = {first};
      } else {
        comp = coord(ax);
      }
      if (!comp) {
        expect(K_NUM);
        error(i, "a place needs three numbers: x y z");
        return nullptr;
      }
      c->kids.push_back(comp);
    }
    return fin(c);
  }
  NodeP me(size_t s, uint8_t outline) {
    auto pl = mk(N::PMe, s);
    pl->s = w[s];
    mark(s, Cat::Player, outline);
    i = s + 1;
    fin(pl);
    if (outline == O_PERSON) return pl;
    auto p = mk(N::PlayerPos, s);
    p->kids = {pl};
    return fin(p);
  }
  // the place a side word leads to ("under player"); none given: you
  NodeP sideOf(size_t s, const char* side, int taken) {
    markN(s, taken, Cat::Place);
    i = s + (size_t)taken;
    if (is("of")) { mark(i, Cat::Keyword); i++; }
    fillers();
    auto n = mk(N::Side, s);
    n->s = side;
    if (startsPos(i) && !(cmd && keywordAt(i))) {
      NodeP b = posTerm();
      if (!b) return nullptr;
      n->kids.push_back(b);
    }
    return fin(n);
  }
  // a phrase keyword of the command being read starts here (a value stops before it)
  bool keywordAt(size_t k) const {
    if (!cmd) return false;
    // (for each $c in stone from A to B: from and to are the area's, not the numbers')
    bool eachIn = inPhrase && cmd->name() == "for each" && inPhrase->name() == "in";
    for (auto& p : cmd->phrases) {
      if (eachIn && (p.kind & K_NUM)) continue;
      for (auto& key : p.keyList)
        if (phrase(k, key)) return true;
    }
    return false;
  }
  const PhraseDef* inPhrase = nullptr;  // the phrase whose value is being read
  NodeP posTerm() {
    fillers();
    expect(K_POS, {"here", "there", "me", "under", "above", "on", "north of", "~ ~ ~"});
    if (done()) {
      error(i, "a place is missing (x y z, here, there, me, under me...)");
      return nullptr;
    }
    size_t s = i;
    const Token& k = t[i];
    if (k.t == T::Rel || k.t == T::View) return coords(nullptr, s, sc.spans.size());
    if (k.t == T::Number || isSym("(") || isSym("-")) {
      size_t sp = sc.spans.size();
      NodeP n = unary();
      if (!n) return nullptr;
      while (true) {  // (an expression: 2 * 5 north)
        std::string op;
        int p = prec(i, op);
        if (!p || ((op == "+" || op == "-") && offsetAt(i + 1))) break;
        Mark m = save();
        mark(i, Cat::Operator);
        i++;
        NodeP r = unary();
        if (!r) { restore(m); break; }
        auto b = std::make_shared<Node>();
        b->k = N::Bin;
        b->s = op;
        b->pos = n->pos;
        b->kids = {n, r};
        n = fin(b);
      }
      Dir d;
      if (unitWord(i) && dirAt(i + 1, d) && n->k == N::Num && n->unit.empty()) {
        n->unit = canonicalUnit(t[i].text);
        mark(i, Cat::Unit);
        i++;
      }
      if (dirAt(i, d)) return offsetOf(n, d, s);
      if (startsCoord(i)) return coords(n, s, sp);
      expect(K_DIR, {"north", "south", "east", "west", "up", "down", "above", "below"});
      error(i, "a place needs three numbers (x y z) or a direction (5 above me)");
      return nullptr;
    }
    if (k.t == T::Var) {
      Mark m = save();
      size_t sp = sc.spans.size();
      NodeP n = expr(1);
      if (n && startsCoord(i) && !offsetAt(i)) return coords(n, s, sp);
      restore(m);
      Dir d;
      if (offsetAt(i)) {  // $n north of there
        NodeP amt = unary();
        if (unitWord(i)) { mark(i, Cat::Unit); i++; }
        dirAt(i, d);
        return offsetOf(amt, d, s);
      }
      auto v = mk(N::Var, i);
      v->s = k.text;
      mark(i, Cat::Variable);
      i++;
      return fin(v);
    }
    if (k.t == T::At) {
      auto pl = mk(N::PName, i);
      pl->s = k.text;
      mark(i, Cat::Player, O_POSITION);
      i++;
      fin(pl);
      auto p = mk(N::PlayerPos, s);
      p->kids = {pl};
      return fin(p);
    }
    if (k.t != T::Word) {
      error(i, "a place should be here (x y z, here, there, me, under me...)");
      return nullptr;
    }
    const std::string x = w[i];
    auto named = [&](const char* name) {
      auto n = mk(N::Named, s);
      n->s = name;
      mark(i, Cat::Place);
      i++;
      if (wd(i, "block") && (std::string(name) == "self" || std::string(name) == "there")) { mark(i, Cat::Place); i++; }
      return fin(n);
    };
    if (x == "here") return named("here");
    if (inList(x, {"me", "myself", "player", "you"})) return me(s, O_POSITION);
    if (inList(x, {"there", "that", "it"})) {
      NodeP n = named("there");
      // there 10 away: the cell 10 blocks along the look, whatever is there (sky or not)
      size_t u = i + 1;
      if (isTok(T::Number) && unitWord(u)) u++;
      if (isTok(T::Number) && (wd(u, "away") || wd(u, "ahead") || wd(u, "out") || wd(u, "far"))) {
        auto d = mk(N::Num, i);
        d->num = t[i].num;
        mark(i, Cat::Number);
        i++;
        if (i < u) {
          d->unit = canonicalUnit(t[i].text);
          mark(i, Cat::Unit);
          i++;
        }
        fin(d);
        mark(i, Cat::Keyword);
        i++;
        n->kids = {d};
      }
      return n;
    }
    if (inList(x, {"self", "this"})) return named("self");
    if (x == "spawn") return named("spawn");
    if ((x == "mark" || x == "zone") && i + 1 < end && (t[i + 1].t == T::String || isWord(i + 1))) {  // mark gate; zone castle (its middle)
      auto n = mk(x == "mark" ? N::MarkPos : N::Zone, s);
      mark(i, Cat::Keyword);
      i++;
      n->s = t[i].text;
      mark(i, Cat::Place);
      i++;
      return fin(n);
    }
    if (x == "origin") return named("origin");
    if (inList(x, {"under", "below", "beneath", "underneath"})) return sideOf(s, "under", 1);
    if (inList(x, {"above", "over", "atop"})) return sideOf(s, "above", 1);
    if (int n = phrase(i, "on top of")) return sideOf(s, "above", n);
    if (x == "on") return sideOf(s, "above", 1);
    if (int n = phrase(i, "in front of")) return sideOf(s, "front", n);
    if (int n = phrase(i, "next to")) return sideOf(s, "beside", n);
    if (x == "beside") return sideOf(s, "beside", 1);
    if (x == "behind") return sideOf(s, "behind", 1);
    if (inList(x, {"top", "bottom", "center", "centre", "middle", "corner"})) {
      auto n = mk(N::AreaPoint, s);
      n->s = x == "centre" || x == "middle" ? "center" : x;
      mark(i, Cat::Place);
      i++;
      if (n->s == "corner") {
        if (isTok(T::Number)) {
          n->a = (int)t[i].num;
          mark(i, Cat::Number);
          i++;
        } else {
          n->a = 1;
        }
      }
      if (is("of")) { mark(i, Cat::Keyword); i++; }
      NodeP a = startsArea(i) ? areaTerm() : nullptr;
      if (!a) {  // the selection
        a = mk(N::Sel, i);
      }
      n->kids = {a};
      return fin(n);
    }
    if (inList(x, {"nearest", "closest", "all", "every", "each"}) && startsFilter(i + 1)) {
      auto n = mk(N::FilterPos, s);
      n->a = (x == "nearest" || x == "closest") ? 0 : 1;
      mark(i, Cat::Place);
      i++;
      NodeP f = filter();
      if (!f) return nullptr;
      n->kids = {f};
      if (areaWord(i) && !wd(i, "from")) n->kids.push_back(areaTerm());
      return fin(n);
    }
    Dir d;
    if (dirAt(i, d)) {  // north (of P), up 5
      mark(i, Cat::Direction);
      i++;
      auto o = mk(N::Offset, s);
      o->v = d.d;
      o->a = d.kind;
      NodeP amt;
      if (isTok(T::Number) || isTok(T::Var)) amt = unary();
      if (is("of") || is("from")) {
        mark(i, Cat::Keyword);
        i++;
        NodeP base = posTerm();
        if (!base) return nullptr;
        o->kids = {base, amt};
        o->b = 1;
      } else {
        o->kids = {nullptr, amt};
      }
      return fin(o);
    }
    Mat m = material(i);
    if (m.n) {  // the nearest of a kind of block
      auto n = mk(N::FilterPos, s);
      NodeP f = filterTerm();
      if (!f) return nullptr;
      n->kids = {f};
      return fin(n);
    }
    error(i, "`" + t[i].text + "` is not a place (x y z, here, there, me, under me, 5 north of there...)");
    return nullptr;
  }
  // amount + direction (+ of base): "5 above me", "3 north", "10 forward", "3 north of there"
  NodeP offsetOf(NodeP amt, Dir d, size_t s) {
    // above, below, under, behind take their place without "of": "3 above here", "2 behind me"
    bool bare = isWord(i) && inList(w[i], {"above", "below", "under", "beneath", "underneath", "behind", "over"});
    mark(i, Cat::Direction);
    i++;
    auto o = mk(N::Offset, s);
    o->v = d.d;
    o->a = d.kind;
    if (is("of") || is("from") || (bare && startsPos(i) && !keywordAt(i) && !material(i).n)) {
      if (is("of") || is("from")) {
        mark(i, Cat::Keyword);
        i++;
      }
      NodeP base = posTerm();
      if (!base) return nullptr;
      o->kids = {base, amt};
      o->b = 1;
    } else {
      o->kids = {nullptr, amt};
    }
    return fin(o);
  }

  // ---- areas
  NodeP target() {
    fillers();
    if (startsFilter(i) && !areaWord(i) && !(isWord(i) && posWord(i) && !material(i).n)) {
      size_t s = i;
      NodeP f = filter();
      if (!f) return nullptr;
      auto n = mk(N::Matching, s);
      n->kids = {f};
      if (!done() && startsArea(i) && !keywordAt(i)) {
        NodeP a = area();
        if (a) n->kids.push_back(a);
      }
      return fin(n);
    }
    return area();
  }
  // an area phrase: every word of it is part of the same numbered area (drawn with that area's colour)
  NodeP area() {
    size_t sp0 = sc.spans.size();
    int no = sc.areas++;
    NodeP a = areaOf();
    if (a) a->area = no;
    for (size_t q = sp0; q < sc.spans.size(); q++)
      if (sc.spans[q].area < 0 && sc.spans[q].cat != Cat::Comment) {
        sc.spans[q].area = no;
        sc.spans[q].deco |= D_AREA;
      }
    return a;
  }
  NodeP areaOf() {
    fillers();
    NodeP a = areaTerm();
    if (!a) return nullptr;
    for (;;) {
      if (is("and") && !noAnd && startsArea(i + 1) && !keywordAt(i + 1)) {
        mark(i, Cat::Keyword);
        i++;
        NodeP b = areaTerm();
        if (!b) break;
        auto u = std::make_shared<Node>();
        u->k = N::Union;
        u->pos = a->pos;
        u->kids = {a, b};
        a = fin(u);
        continue;
      }
      int n = 0;
      if (is("except") || is("excluding") || is("minus") || is("without")) n = 1;
      else if (int m = phrase(i, "but not")) n = m;
      else if (int m2 = phrase(i, "apart from")) n = m2;
      if (n) {
        markN(i, n, Cat::Keyword);
        i += (size_t)n;
        fillers();
        auto u = std::make_shared<Node>();
        u->pos = a->pos;
        if (startsFilter(i) && !areaWord(i) && !(posWord(i) && !material(i).n)) {
          u->k = N::ExceptFilter;
          NodeP f = filter();
          if (!f) break;
          u->kids = {a, f};
        } else {
          u->k = N::Except;
          NodeP b = areaTerm();
          if (!b) break;
          u->kids = {a, b};
        }
        a = fin(u);
        continue;
      }
      if (is("intersecting") || is("overlapping") || (is("inside") && startsArea(i + 1) && !keywordAt(i))) {
        mark(i, Cat::Keyword);
        i++;
        NodeP b = areaTerm();
        if (!b) break;
        auto u = std::make_shared<Node>();
        u->k = N::Intersect;
        u->pos = a->pos;
        u->kids = {a, b};
        a = fin(u);
        continue;
      }
      break;
    }
    return a;
  }
  NodeP radiusOpt() {
    if (is("with")) { mark(i, Cat::Keyword); i++; }
    if (is("radius") || is("r") || is("size")) {
      mark(i, Cat::Keyword);
      i++;
      if (is("of")) { mark(i, Cat::Keyword); i++; }
      return num();
    }
    return nullptr;
  }
  NodeP areaTerm() {
    fillers();
    expect(K_AREA, {"from", "between", "selection", "around", "within", "all", "chunk", "sphere", "connected"});
    if (done()) {
      error(i, "an area is missing (from x y z to x y z, selection, around me radius 5...)");
      return nullptr;
    }
    size_t s = i;
    if (is("in") || is("inside") || is("into")) {
      mark(i, Cat::Keyword);
      i++;
      return areaTerm();
    }
    if (is("from")) {
      mark(i, Cat::Keyword);
      i++;
      NodeP a = pos();
      if (!a) return nullptr;
      if (is("to") || is("till") || is("until") || is("through") || is("thru")) {
        mark(i, Cat::Keyword);
        i++;
      } else {
        expect(0, {"to"});
        error(i, "from ... to ...: the other corner is missing");
        return nullptr;
      }
      NodeP b = pos();
      if (!b) return nullptr;
      auto n = mk(N::Box, s);
      n->kids = {a, b};
      return fin(n);
    }
    if (is("between")) {
      mark(i, Cat::Keyword);
      i++;
      noAnd++;
      NodeP a = pos();
      noAnd--;
      if (!a) return nullptr;
      if (is("and")) { mark(i, Cat::Keyword); i++; }
      else { error(i, "between ... and ...: the other corner is missing"); return nullptr; }
      NodeP b = pos();
      if (!b) return nullptr;
      auto n = mk(N::Box, s);
      n->kids = {a, b};
      return fin(n);
    }
    if (is("zone") && i + 1 < end && (t[i + 1].t == T::String || isWord(i + 1))) {  // zone castle, zone "old tower"
      mark(i, Cat::Keyword);
      i++;
      auto n = mk(N::Zone, s);
      n->s = t[i].text;
      mark(i, Cat::Place, O_NONE, D_AREA);
      i++;
      return fin(n);
    }
    if (is("selection") || is("sel") || is("selected")) {
      auto n = mk(N::Sel, s);
      mark(i, Cat::Place, O_NONE, D_AREA);
      i++;
      if (is("area")) { mark(i, Cat::Place); i++; }
      return fin(n);
    }
    if (is("around")) {
      mark(i, Cat::Keyword);
      i++;
      auto n = mk(N::Sphere, s);
      NodeP c = pos();
      if (!c) return nullptr;
      n->kids = {c, radiusOpt()};
      return fin(n);
    }
    if (is("within")) {
      mark(i, Cat::Keyword);
      i++;
      auto n = mk(N::Sphere, s);
      NodeP r = num();
      if (!r) return nullptr;
      if (unitWord(i)) { mark(i, Cat::Unit); i++; }
      NodeP c;
      if (is("of") || is("from") || is("around")) {
        mark(i, Cat::Keyword);
        i++;
        c = pos();
      }
      n->kids = {c, r};
      return fin(n);
    }
    if (shapeWordAt(i)) {
      std::string x = w[i];
      auto n = mk(x == "cylinder" || x == "tube" ? N::Cyl : (x == "box" || x == "cube") ? N::Cube : N::Sphere, s);
      mark(i, Cat::Keyword);
      i++;
      NodeP c, r, h;
      for (int guard = 0; guard < 6 && !done(); guard++) {
        if (is("of") || (is("with") && (wd(i + 1, "radius") || wd(i + 1, "r") || wd(i + 1, "size") || wd(i + 1, "height")))) {
          mark(i, Cat::Keyword);
          i++;
          continue;
        }
        if (is("radius") || is("r") || is("size")) { mark(i, Cat::Keyword); i++; r = num(); continue; }
        if (is("height") || is("tall")) { mark(i, Cat::Keyword); i++; h = num(); continue; }
        if (is("at") || is("around")) { mark(i, Cat::Keyword); i++; c = pos(); continue; }
        if (!r && isTok(T::Number)) { r = num(); continue; }
        break;
      }
      n->kids = {c, r, h};
      return fin(n);
    }
    if (is("chunk") || is("column")) {
      auto n = mk(is("chunk") ? N::Chunk : N::Column, s);
      mark(i, Cat::Keyword);
      i++;
      if (is("at") || is("of")) { mark(i, Cat::Keyword); i++; }
      if (startsPos(i) && !keywordAt(i)) n->kids.push_back(pos());
      return fin(n);
    }
    if (is("connected")) {
      auto n = mk(N::Connected, s);
      mark(i, Cat::Keyword);
      i++;
      NodeP f = startsFilter(i) ? filter() : nullptr;
      NodeP p;
      if (is("at") || is("from") || is("starting")) {
        mark(i, Cat::Keyword);
        i++;
        if (is("at")) { mark(i, Cat::Keyword); i++; }
        p = pos();
      }
      n->kids = {f, p};
      return fin(n);
    }
    if (is("structure") || is("building")) {
      auto n = mk(N::Structure, s);
      mark(i, Cat::Keyword);
      i++;
      if (is("at") || is("of")) { mark(i, Cat::Keyword); i++; }
      if (startsPos(i) && !keywordAt(i)) n->kids.push_back(pos());
      return fin(n);
    }
    if ((is("all") || is("every") || is("each")) && startsFilter(i + 1)) {
      auto n = mk(N::Matching, s);
      mark(i, Cat::Keyword);
      i++;
      NodeP f = filter();
      if (!f) return nullptr;
      n->kids = {f};
      if (!done() && areaWord(i) && !wd(i, "from") && !keywordAt(i)) n->kids.push_back(areaTerm());
      return fin(n);
    }
    NodeP p = pos();
    if (!p) return nullptr;
    auto n = mk(N::PosArea, s);
    n->kids = {p};
    return fin(n);
  }

  // ---- what blocks
  NodeP filter() {
    fillers();
    if ((is("nearest") || is("closest")) && startsFilter(i + 1)) {  // "find the nearest lamp"
      mark(i, Cat::Filler);
      i++;
    }
    NodeP f = filterTerm();
    if (!f) return nullptr;
    for (;;) {
      bool joiner = is("or") || isSym(",") || (is("and") && !noAnd);
      if (!(joiner && startsFilter(i + 1))) break;
      mark(i, isTok(T::Word) ? Cat::Keyword : Cat::Operator);
      i++;
      NodeP g = filterTerm();
      if (!g) break;
      if (f->k != N::FOr) {
        auto o = std::make_shared<Node>();
        o->k = N::FOr;
        o->pos = f->pos;
        o->kids = {f};
        f = o;
      }
      f->kids.push_back(g);
      fin(f);
    }
    return f;
  }
  NodeP filterTerm() {
    fillers();
    expect(K_FILTER, {"not", "air", "solid", "liquid", "glowing", "anything", "command blocks"});
    if (done()) {
      error(i, "what blocks? (a texture, a model or both: ice, stairs, oak stairs)");
      return nullptr;
    }
    size_t s = i;
    if (isTok(T::Var)) return var();
    // a colour on what follows ("red marble", "uncoloured stone"), or alone: whatever has it ("red", "coloured")
    int colour = -1;
    if (propWord(i) && material(i + 1).n) {  // any colour or none on what follows: "coloured marble", "uncoloured stone"
      const std::string p = canonicalProp(w[i]);
      if (p == "coloured" || p == "uncoloured") {
        mark(i, Cat::Property, O_MATCHED);
        i++;
        colour = p == "coloured" ? -3 : -2;
      }
    }
    if (colour == -1 && material(i).n == 0 && !propWord(i)) {
      Paint pc;
      if (size_t nc = colourAt(i, pc)) {
        markColour(i, nc, pc);
        i += nc;
        colour = pc.none() ? -2 : (int)pc.rgb();
        if (material(i).n == 0) {
          auto f = mk(N::FProp, s);
          f->s = colour == -2 ? "uncoloured" : "colour";
          f->colour = colour;
          return fin(f);
        }
      }
    }
    if (colour == -1 && (is("not") || is("non") || is("no"))) {
      mark(i, Cat::Logic);
      i++;
      NodeP x = filterTerm();
      if (!x) return nullptr;
      auto n = mk(N::FNot, s);
      n->kids = {x};
      return fin(n);
    }
    if (int n = std::max(phrase(i, "command blocks"), phrase(i, "command block"))) {
      auto f = mk(N::FProp, s);
      f->s = "command";
      markN(i, n, Cat::Property, O_MATCHED);
      i += (size_t)n;
      return fin(f);
    }
    Mat m = material(i);
    if (m.n) {
      markMat(i, m, O_MATCHED);
      i += (size_t)m.n;
      NodeP f;
      if (m.tex >= 0 && m.model >= 0) {
        f = mk(N::FBoth, s);
        f->a = m.tex;
        f->b = m.model;
      } else if (m.tex >= 0) {
        f = mk(N::FTex, s);
        f->a = m.tex;
        f->b = m.bothModel;  // a word naming a model too: either
      } else {
        f = mk(N::FModel, s);
        f->b = m.model;
      }
      // a colour after it: "marble coloured red"
      if (colour == -1 && m.tex >= 0 && colouredWord(i)) {
        Paint pc;
        if (size_t nc = colourAt(i + 1, pc)) {
          mark(i, Cat::Keyword);
          markColour(i + 1, nc, pc);
          i += 1 + nc;
          colour = pc.none() ? -2 : (int)pc.rgb();
        }
      }
      f->colour = m.tex >= 0 ? colour : -1;
      return fin(f);
    }
    if (propWord(i)) {
      auto f = mk(N::FProp, s);
      f->s = canonicalProp(w[i]);
      mark(i, Cat::Property, O_MATCHED);
      i++;
      return fin(f);
    }
    error(i, "unknown block `" + t[i].text + "`", isWord(i) ? nearNames(w[i]) : std::vector<std::string>{});
    return nullptr;
  }

  // ---- blocks
  // a block, and what a command block made of it holds and when it runs (running { ... } every 2 s)
  NodeP block() {
    NodeP n = blockCore();
    if (n && n->blk && !n->blk->air) {
      while (takeExtra(*n->blk)) {}
      fin(n);
      lastBlk = n->blk;
    }
    return n;
  }
  // ---- command blocks
  bool triggerWordAt(size_t k) const {
    return isWord(k) && inList(w[k], {"near", "nearby", "close", "within", "stepped", "walked", "stood", "steps", "walks",
                                      "stands", "touched", "bumped", "touches", "bumps", "loaded", "opened", "loads",
                                      "neighbour", "neighbor", "neighbours", "neighbors", "something", "signal",
                                      "signalled", "signaled", "a", "someone", "anyone", "somebody", "player", "players",
                                      "the", "it", "world", "block"});
  }
  // the words a command block's commands or trigger start with here: how many (0: none)
  int extraAt(size_t k) const {
    if (!isWord(k)) return 0;
    const std::string& x = w[k];
    if (x == "running" || x == "runs" || x == "executing") return 1;
    if ((x == "that" || x == "which") && wd(k + 1, "runs")) return 2;
    if (x == "with" && (wd(k + 1, "commands") || wd(k + 1, "command")) && k + 2 < end &&
        (t[k + 2].t == T::Group || t[k + 2].t == T::String))
      return 2;
    if (x == "every" && startsNum(k + 1)) return 1;
    if ((x == "when" || x == "while" || x == "whenever") && triggerWordAt(k + 1)) return 1;
    if (x == "on" && isWord(k + 1) &&
        inList(w[k + 1], {"signal", "load", "loading", "start", "step", "touch", "change", "neighbour", "neighbor"}))
      return 2;
    if (x == "listening" && (wd(k + 1, "for") || wd(k + 1, "to"))) return 2;
    if (x == "manually" || x == "disabled" || x == "enabled") return 1;
    return 0;
  }
  // takes one if it is here and no phrase of the command takes as many words
  bool takeExtra(BlockAst& b) {
    int n = extraAt(i);
    if (!n) return false;
    if (cmd)
      for (auto& p : cmd->phrases)
        for (auto& key : p.keyList)
          if (phrase(i, key) > n) return false;
    cmdExtra(b);
    return true;
  }
  void signalName(BlockAst& b) {
    b.trigger = "signal";
    if (isWord(i) || isTok(T::String)) {
      b.signal = isWord(i) ? w[i] : t[i].text;
      mark(i, Cat::String);
      i++;
    } else {
      expect(K_WORD);
      error(i, "which signal? (on signal <name>)");
    }
  }
  void cmdExtra(BlockAst& b) {
    int n = extraAt(i);
    const std::string x = w[i];
    if (x == "running" || x == "runs" || x == "executing" || x == "that" || x == "which" || x == "with") {
      markN(i, n, Cat::Logic);
      i += (size_t)n;
      if (isTok(T::Group)) {
        b.commands = t[i].text;
        b.commandsPos = t[i].inner;
        b.hasCommands = true;
        group();  // (the commands in it are coloured and checked as they are written)
      } else if (isTok(T::String)) {
        b.commands = t[i].text;
        b.commandsPos = t[i].pos + 1;
        b.hasCommands = true;
        mark(i, Cat::String);
        i++;
      } else {
        expect(K_GROUP, {"{"});
        error(i, "running { commands }");
      }
      return;
    }
    if (x == "every") {
      mark(i, Cat::Logic);
      i++;
      if (b.trigger == "while near") {
        b.triggerPeriod = num();
      } else {
        b.trigger = "every";
        b.triggerArg = num();
      }
      return;
    }
    if (x == "disabled" || x == "enabled") {
      mark(i, Cat::Logic);
      i++;
      b.enabled = x == "enabled" ? 1 : 0;
      return;
    }
    if (x == "manually") {
      mark(i, Cat::Logic);
      i++;
      b.trigger = "manual";
      return;
    }
    if (x == "listening") {
      markN(i, 2, Cat::Logic);
      i += 2;
      if (is("signal")) { mark(i, Cat::Logic); i++; }
      signalName(b);
      return;
    }
    if (x == "on") {
      std::string y = w[i + 1];
      markN(i, 2, Cat::Logic);
      i += 2;
      if (y == "signal") signalName(b);
      else if (y == "load" || y == "loading" || y == "start") b.trigger = "load";
      else if (y == "step") b.trigger = "step";
      else if (y == "touch") b.trigger = "touch";
      else {
        if (is("change") || is("changes")) { mark(i, Cat::Logic); i++; }
        b.trigger = "change";
      }
      return;
    }
    // when / while / whenever ...
    bool whileNear = x == "while";
    mark(i, Cat::Logic);
    i++;
    while (isWord(i) && inList(w[i], {"a", "someone", "anyone", "somebody", "player", "players", "the", "is", "are", "comes",
                                      "come", "gets", "get", "it", "goes", "go", "walks"}) &&
           !(w[i] == "walks" && (wd(i + 1, "on") || wd(i + 1, "onto")))) {
      mark(i, inList(w[i], {"someone", "anyone", "somebody", "player", "players"}) ? Cat::Player : Cat::Filler, O_POSITION);
      i++;
    }
    if (is("near") || is("nearby") || is("close") || is("within")) {
      mark(i, Cat::Logic);
      i++;
      if (is("to") || is("of")) { mark(i, Cat::Keyword); i++; }
      b.trigger = whileNear ? "while near" : "near";
      if (startsNum(i)) b.triggerArg = num();
      if (is("blocks") || is("block")) { mark(i, Cat::Unit); i++; }
      if (whileNear && is("every") && startsNum(i + 1)) {
        mark(i, Cat::Logic);
        i++;
        b.triggerPeriod = num();
      }
      return;
    }
    if (isWord(i) && inList(w[i], {"stepped", "walked", "stood", "steps", "walks", "stands"})) {
      mark(i, Cat::Logic);
      i++;
      if (is("on") || is("onto") || is("upon")) { mark(i, Cat::Keyword); i++; }
      if (is("it")) { mark(i, Cat::Filler); i++; }
      b.trigger = "step";
      return;
    }
    if (isWord(i) && inList(w[i], {"touched", "bumped", "touches", "bumps"})) {
      mark(i, Cat::Logic);
      i++;
      if (is("into")) { mark(i, Cat::Keyword); i++; }
      if (is("it")) { mark(i, Cat::Filler); i++; }
      b.trigger = "touch";
      return;
    }
    if (isWord(i) && inList(w[i], {"loaded", "opened", "world", "loads"})) {
      while (isWord(i) && inList(w[i], {"loaded", "opened", "world", "loads", "opens", "is"})) { mark(i, Cat::Logic); i++; }
      b.trigger = "load";
      return;
    }
    if (isWord(i) && inList(w[i], {"neighbour", "neighbor", "neighbours", "neighbors", "something", "block"})) {
      while (isWord(i) && inList(w[i], {"neighbour", "neighbor", "neighbours", "neighbors", "something", "block", "next",
                                        "to", "beside", "it", "changes", "changed", "change", "is"})) {
        mark(i, Cat::Logic);
        i++;
      }
      b.trigger = "change";
      return;
    }
    if (is("signal") || is("signalled") || is("signaled")) {
      mark(i, Cat::Logic);
      i++;
      signalName(b);
      return;
    }
    expect(0, {"near", "stepped on", "touched", "loaded", "a neighbour changes", "signal"});
    error(i, "when what? (when a player is near 5, when stepped on, when touched, when loaded, when a neighbour changes, on signal <name>)");
  }
  // a trigger alone (set trigger of there to every 2 s)
  NodeP trigger() {
    auto n = mk(N::Block, i);
    n->blk = std::make_shared<BlockAst>();
    expect(K_TRIGGER, {"every", "when a player is near", "while a player is near", "when stepped on", "when touched",
                       "on load", "when a neighbour changes", "on signal", "manually", "disabled", "enabled"});
    bool any = false;
    while (extraAt(i)) {
      cmdExtra(*n->blk);
      any = true;
    }
    if (!any) {
      error(i, "when it runs: every 2 s, when a player is near 5, when stepped on, when touched, on load, when a "
               "neighbour changes, on signal <name>, or manually");
      return nullptr;
    }
    return fin(n);
  }
  NodeP blockCore() {
    fillers();
    expect(K_BLOCK, {"air", "random", "checker of", "stripes of", "gradient from"});
    if (done()) {
      error(i, "what block? (a texture and a model: stone, oak stairs, glass pane)");
      return nullptr;
    }
    size_t s = i;
    auto n = mk(N::Block, s);
    auto b = std::make_shared<BlockAst>();
    n->blk = b;
    if (is("air") || is("nothing") || is("empty") || is("void")) {
      mark(i, Cat::Texture, O_MADE);
      i++;
      n->k = N::Air;
      b->air = true;
      return fin(n);
    }
    if (isTok(T::Var)) {
      b->var = var();
      LayerAst L;  // (a turn or facing may follow)
      while (modifier(L)) {}
      if (!L.ops.empty() || L.facing >= 0 || L.up != -1 || L.rot) b->layers.push_back(L);
      return fin(n);
    }
    if (isTok(T::Number) && t[i].unit == "%") {  // 50% stone, 30% andesite, 20% gravel
      b->variety = BlockAst::WEIGHTED;
      for (;;) {
        NodeP wgt = unary();
        auto sub = std::make_shared<BlockAst>();
        noAnd++;
        layers(*sub);
        noAnd--;
        if (sub->layers.empty()) {
          error(i, "a block should follow the share");
          break;
        }
        b->choices.push_back({wgt, sub});
        if ((isSym(",") || is("and")) && i + 1 < end && t[i + 1].t == T::Number && t[i + 1].unit == "%") {
          mark(i, isTok(T::Word) ? Cat::Keyword : Cat::Operator);
          i++;
          continue;
        }
        break;
      }
      return fin(n);
    }
    if ((is("random") || is("randomly")) && (wd(i + 1, "of") || wd(i + 1, "mix") || startsBlock(i + 1))) {
      b->variety = BlockAst::RANDOM;
      mark(i, Cat::Mix);
      i++;
      if (is("mix")) { mark(i, Cat::Mix); i++; }
      if (is("of")) { mark(i, Cat::Keyword); i++; }
      list(*b, false);
      return fin(n);
    }
    if (is("checker") || is("checkered") || is("checkerboard") || is("chequered")) {
      b->variety = BlockAst::CHECKER;
      mark(i, Cat::Mix);
      i++;
      if (is("of")) { mark(i, Cat::Keyword); i++; }
      list(*b, true);
      if (is("size") || is("sized")) { mark(i, Cat::Keyword); i++; b->size = num(); }
      return fin(n);
    }
    if (is("stripes") || is("striped")) {
      b->variety = BlockAst::STRIPES;
      mark(i, Cat::Mix);
      i++;
      if (is("of")) { mark(i, Cat::Keyword); i++; }
      list(*b, true);
      for (int g = 0; g < 2; g++) {
        if (is("along") || is("across")) {
          mark(i, Cat::Keyword);
          i++;
          b->axis = axisWord();
        } else if (is("width") || is("wide") || is("size")) {
          mark(i, Cat::Keyword);
          i++;
          b->size = num();
        }
      }
      return fin(n);
    }
    if (is("gradient") && (wd(i + 1, "from") || wd(i + 1, "of"))) {
      b->variety = BlockAst::GRADIENT;
      mark(i, Cat::Mix);
      mark(i + 1, Cat::Keyword);
      i += 2;
      auto a = std::make_shared<BlockAst>();
      noAnd++;
      layers(*a);
      if (is("to") || is("and")) { mark(i, Cat::Keyword); i++; }
      auto c = std::make_shared<BlockAst>();
      layers(*c);
      noAnd--;
      if (a->layers.empty() || c->layers.empty()) {
        error(i, "gradient from <block> to <block>");
        return nullptr;
      }
      b->choices = {{nullptr, a}, {nullptr, c}};
      b->axis = ivec3(0, 1, 0);
      if (is("along") || is("going")) {
        mark(i, Cat::Keyword);
        i++;
        b->axis = axisWord();
      } else {
        Dir d;
        if (dirAt(i, d) && d.kind == 0) {
          mark(i, Cat::Direction);
          i++;
          b->axis = d.d;
        }
      }
      return fin(n);
    }
    layers(*b);
    if (b->layers.empty()) {
      if (i == s) error(i, isWord(i) ? "unknown block `" + t[i].text + "`" : "what block?",
                        isWord(i) ? nearNames(w[i]) : std::vector<std::string>{});
      return nullptr;
    }
    return fin(n);
  }
  // blocks joined by , or and (or): random of A, B or C; checker of A and B
  void list(BlockAst& b, bool two) {
    for (;;) {
      auto sub = std::make_shared<BlockAst>();
      noAnd++;
      layers(*sub);
      noAnd--;
      if (sub->layers.empty()) {
        error(i, "a block should be here");
        return;
      }
      b.choices.push_back({nullptr, sub});
      if ((isSym(",") || is("and") || is("or")) && startsBlock(i + 1)) {
        mark(i, isTok(T::Word) ? Cat::Keyword : Cat::Operator);
        i++;
        continue;
      }
      break;
    }
    if (two && b.choices.size() < 2) error(i, "two blocks are needed: <block> and <block>");
  }
  ivec3 axisWord() {
    if (isWord(i)) {
      std::string x = w[i];
      ivec3 a(0, 0, 0);
      if (x == "x" || x == "east west" || x == "west east") a = ivec3(1, 0, 0);
      else if (x == "y" || x == "vertical" || x == "vertically" || x == "up down" || x == "down up") a = ivec3(0, 1, 0);
      else if (x == "z" || x == "north south" || x == "south north") a = ivec3(0, 0, 1);
      else {
        Dir d;
        if (direction(x, d) && d.kind == 0) a = ivec3(std::abs(d.d.x), std::abs(d.d.y), std::abs(d.d.z));
      }
      if (a != ivec3(0, 0, 0)) {
        mark(i, Cat::Direction);
        i++;
        return a;
      }
    }
    expect(K_AXIS, {"x", "y", "z", "up", "north", "east"});
    error(i, "which way? x, y, z (or up, north, east)");
    return ivec3(0, 1, 0);
  }
  void layers(BlockAst& b) {
    for (;;) {
      LayerAst L;
      size_t s = i;
      if (!layer(L)) {
        i = s;
        break;
      }
      if (L.model < 0 && L.texA >= 0) assume(t[s].pos, std::max(1, endPos() - t[s].pos), "no model given: a cube");
      b.layers.push_back(L);
      if (isSym("+") && startsBlock(i + 1) && b.layers.size() < (size_t)MAX_LAYERS) {
        mark(i, Cat::Operator);
        i++;
        continue;
      }
      break;
    }
  }
  bool layer(LayerAst& L) {
    bool any = false;
    int bothModel = -1;
    for (;;) {
      if (done()) break;
      if (filler()) continue;
      // a colour before its texture ("red marble", "#c03020 planks", "colour sand stone"), or a colour alone
      // ("paint ... with ochre"): texture names come first ("red sand" is the red sand texture)
      if (L.texA < 0 && !L.paintSaid[0] && material(i).n == 0) {
        Paint pc;
        if (size_t nc = colourAt(i, pc)) {
          markColour(i, nc, pc);
          L.paint[0] = pc;
          L.paintSaid[0] = true;
          L.paintPos[0] = t[i].pos;
          i += nc;
          any = true;
          continue;
        }
      }
      // a colour after its texture: "marble coloured #c03020", "planks painted ochre multiply 60%" (the second
      // texture's, after a mix's: "stone and moss coloured olive")
      if (L.texA >= 0 && colouredWord(i)) {
        const int slot = L.texB >= 0 ? 1 : 0;
        Paint pc;
        size_t nc = L.paintSaid[slot] ? 0 : colourAt(i + 1, pc);
        if (nc) {
          mark(i, Cat::Keyword);
          markColour(i + 1, nc, pc);
          L.paint[slot] = pc;
          L.paintSaid[slot] = true;
          L.paintPos[slot] = t[i + 1].pos;
          i += 1 + nc;
          any = true;
          continue;
        }
      }
      // "marble #c03020": a colour in hex straight after its texture needs no "coloured"
      if (L.texA >= 0 && isTok(T::Colour) && !L.paintSaid[L.texB >= 0 ? 1 : 0]) {
        const int slot = L.texB >= 0 ? 1 : 0;
        Paint pc;
        if (size_t nc = colourAt(i, pc)) {
          markColour(i, nc, pc);
          L.paint[slot] = pc;
          L.paintSaid[slot] = true;
          L.paintPos[slot] = t[i].pos;
          i += nc;
          any = true;
          continue;
        }
      }
      // ", moss coloured olive": a colour for one texture of a mix, by its name
      if (L.texB >= 0 && isSym(",")) {
        Mat mm = material(i + 1);
        const size_t kw = i + 1 + (size_t)mm.n;
        if (mm.tex >= 0 && mm.model < 0 && (mm.tex == L.texA || mm.tex == L.texB) && colouredWord(kw)) {
          Paint pc;
          if (size_t nc = colourAt(kw + 1, pc)) {
            const int slot = mm.tex == L.texB && mm.tex != L.texA ? 1 : 0;
            mark(i, Cat::Operator);
            markMat(i + 1, mm, O_MADE);
            mark(kw, Cat::Keyword);
            markColour(kw + 1, nc, pc);
            L.paint[slot] = pc;
            L.paintSaid[slot] = true;
            L.paintPos[slot] = t[kw + 1].pos;
            i = kw + 1 + nc;
            any = true;
            continue;
          }
        }
      }
      Mat m = material(i);
      if (m.n) {
        bool took = false;
        if (m.tex >= 0 && L.texA < 0 && (m.model < 0 || L.model < 0)) {
          L.texA = m.tex;
          L.texPos = t[i].pos;
          if (m.model >= 0) {
            L.model = m.model;
            L.modelPos = t[i].pos;
          }
          bothModel = m.bothModel;
          took = true;
        } else if (m.tex < 0 && m.model >= 0 && L.model < 0) {
          L.model = m.model;
          L.modelPos = t[i].pos;
          took = true;
        } else if (m.tex >= 0 && m.model < 0 && m.bothModel >= 0 && L.texA >= 0 && L.model < 0) {
          // the word names a model too, after a texture: the model ("crystal crystal")
          Mat mm;
          mm.model = m.bothModel;
          mm.n = m.n;
          markMat(i, mm, O_MADE);
          L.model = m.bothModel;
          L.modelPos = t[i].pos;
          i += (size_t)m.n;
          any = true;
          continue;
        }
        if (took) {
          markMat(i, m, O_MADE);
          i += (size_t)m.n;
          any = true;
          if (L.texA >= 0 && L.model < 0) expect(K_MODEL, {"and", "mixed with"});
          continue;
        }
        break;
      }
      // mixing: stone and moss, stone mixed with moss
      if (L.texA >= 0 && L.texB < 0 && !noAnd) {
        int n = is("and") ? 1 : 0;
        if (!n) n = phrase(i, "mixed with");
        if (!n) n = phrase(i, "blended with");
        if (!n) n = phrase(i, "with") && cmd == nullptr ? 1 : 0;
        // (the second texture's colour may come first: "stone and blue moss")
        Paint pb;
        size_t nb = n && material(i + (size_t)n).n == 0 ? colourAt(i + (size_t)n, pb) : 0;
        if (n && material(i + (size_t)n + nb).tex >= 0) {
          markN(i, n, Cat::Keyword);
          i += (size_t)n;
          if (nb) {
            markColour(i, nb, pb);
            L.paint[1] = pb;
            L.paintSaid[1] = true;
            L.paintPos[1] = t[i].pos;
            i += nb;
          }
          Mat m2 = material(i);
          L.texB = m2.tex;
          if (m2.model >= 0 && L.model < 0) {
            L.model = m2.model;
            L.modelPos = t[i].pos;
          }
          markMat(i, m2, O_MADE);
          i += (size_t)m2.n;
          any = true;
          expect(L.model < 0 ? K_MIX | K_MODEL : K_MIX);
          continue;
        }
      }
      // how they mix: veins, as veins, in spots
      if (L.texA >= 0 && L.mix < 0) {
        size_t lead = (is("as") || is("in") || is("with")) && isWord(i + 1) ? 1 : 0;
        int nm = 0;
        int mode = isWord(i + lead) ? vb.matchMix(w, i + lead, nm) : -1;
        // (not a variety: "random of", and not a direction/size word that starts a modifier)
        if (mode >= 0 && i + lead + (size_t)nm <= end) {
          if (lead) mark(i, Cat::Keyword);
          markN(i + lead, nm, Cat::Mix);
          for (size_t q = sc.spans.size() - (size_t)nm; q < sc.spans.size(); q++) {
            sc.spans[q].id = L.texA;
            sc.spans[q].id2 = L.texB;
          }
          i += lead + (size_t)nm;
          L.mix = mode;
          any = true;
          if (isTok(T::Number) && t[i].unit == "%") {
            int pi = Vocab::mixAmountParam(mode);
            if (pi >= 0) L.mixP[pi] = unary();
          }
          continue;
        }
      }
      // a mix parameter: scale 50%, soft 30, seed 7
      if (L.mix > 0 && isWord(i)) {
        int pidx = -1, n = 1;
        if (isWord(i + 1)) {
          pidx = Vocab::mixParam(L.mix, w[i] + " " + w[i + 1]);
          if (pidx >= 0) n = 2;
        }
        if (pidx < 0) pidx = Vocab::mixParam(L.mix, w[i]);
        if (pidx >= 0 && startsNum(i + (size_t)n) && !(w[i] == "offset" && offsetAt(i + 1))) {
          markN(i, n, Cat::Property);
          i += (size_t)n;
          if (is("of")) { mark(i, Cat::Keyword); i++; }
          L.mixP[pidx] = num();
          any = true;
          continue;
        }
      }
      // stairs of oak, stairs made of oak
      if (L.model >= 0 && L.texA < 0) {
        int n = is("of") ? 1 : 0;
        if (!n) n = phrase(i, "made of");
        if (!n) n = phrase(i, "out of");
        if (n && (material(i + (size_t)n).tex >= 0 || startsColour(i + (size_t)n))) {
          markN(i, n, Cat::Keyword);
          i += (size_t)n;
          continue;
        }
      }
      if (any && modifier(L)) continue;
      break;
    }
    if (L.texA >= 0 && L.model < 0 && bothModel >= 0) L.model = bothModel;  // a reed is a reed of reed
    return any && (L.texA >= 0 || L.model >= 0 || L.colourOnly());
  }
  // facing, upside down, turned, tilted, rolled, mirrored, sized, offset: how the block is placed
  bool modifier(LayerAst& L) {
    if (done()) return false;
    // (a phrase of the command comes first: "sphere of glass turned 30" turns the sphere, not each block)
    if (keywordAt(i)) return false;
    size_t s = i;
    if (is("facing") || is("toward") || is("towards") || is("pointing")) {
      mark(i, Cat::Keyword);
      i++;
      if (is("to") || is("toward") || is("towards") || is("at")) { mark(i, Cat::Keyword); i++; }
      fillers();
      Dir d;
      if (is("me") || is("you") || is("player") || is("us")) {
        mark(i, Cat::Player, O_POSITION);
        i++;
        L.facing = 0;
        return true;
      }
      if (is("away")) {
        mark(i, Cat::Place);
        i++;
        if (is("from")) { mark(i, Cat::Keyword); i++; if (is("me") || is("you")) { mark(i, Cat::Player); i++; } }
        L.facing = 1;
        return true;
      }
      if (dirAt(i, d) && d.kind == 0 && faceOfDir(d.d) >= 0) {
        mark(i, Cat::Direction);
        i++;
        L.facing = 2 + faceOfDir(d.d);
        return true;
      }
      expect(K_DIR, {"north", "south", "east", "west", "up", "down", "me", "away"});
      error(i, "facing which way? north, south, east, west, up, down, me or away");
      return true;
    }
    if (int n = phrase(i, "upside down")) {
      markN(i, n, Cat::Keyword);
      i += (size_t)n;
      L.up = 3;
      return true;
    }
    if (is("hanging") || is("inverted")) {
      mark(i, Cat::Keyword);
      i++;
      L.up = 3;
      return true;
    }
    if (is("upright") || is("standing")) {
      mark(i, Cat::Keyword);
      i++;
      L.up = 2;
      return true;
    }
    if (int n = phrase(i, "on its side")) {
      markN(i, n, Cat::Keyword);
      i += (size_t)n;
      L.up = -2;
      return true;
    }
    if (is("sideways") || is("lying")) {
      mark(i, Cat::Keyword);
      i++;
      L.up = -2;
      return true;
    }
    if ((is("rot") || is("rotation") || is("orientation")) && startsNum(i + 1)) {
      mark(i, Cat::Keyword);
      i++;
      L.rot = num();
      return true;
    }
    auto op = [&](uint8_t kind) {
      mark(i, Cat::Keyword);
      i++;
      if (is("by")) { mark(i, Cat::Keyword); i++; }
      LayerAst::Op o;
      o.kind = kind;
      o.axis = kind == LayerAst::TURN ? ivec3(0, 1, 0) : kind == LayerAst::TILT ? ivec3(1, 0, 0) : ivec3(0, 0, 1);
      o.world = false;
      o.amount = num();
      if (o.amount && unitWord(i)) {  // 30 degrees
        if (o.amount->k == N::Num && o.amount->unit.empty()) o.amount->unit = canonicalUnit(t[i].text);
        mark(i, Cat::Unit);
        i++;
      }
      if (is("around") || is("about") || is("on")) {
        mark(i, Cat::Keyword);
        i++;
        if (is("the")) { mark(i, Cat::Filler); i++; }
        o.axis = axisWord();
        if (is("axis")) { mark(i, Cat::Keyword); i++; }
        o.world = true;
      } else if (kind == LayerAst::TILT && (is("toward") || is("towards") || is("to"))) {
        mark(i, Cat::Keyword);
        i++;
        Dir d;
        if (dirAt(i, d) && d.kind == 0 && d.d.y == 0) {
          mark(i, Cat::Direction);
          i++;
          // tipping toward d: about the axis up x d
          o.axis = ivec3(d.d.z, 0, -d.d.x);
          o.world = true;
        } else {
          error(i, "tilted toward which way? north, south, east or west");
        }
      }
      L.ops.push_back(o);
      return true;
    };
    if ((is("turned") || is("rotated") || is("spun") || is("twisted")) && startsNum(i + 1 + (wd(i + 1, "by") ? 1 : 0))) return op(LayerAst::TURN);
    if ((is("tilted") || is("tipped") || is("leaning") || is("pitched")) && startsNum(i + 1 + (wd(i + 1, "by") ? 1 : 0))) return op(LayerAst::TILT);
    if ((is("rolled") || is("banked")) && startsNum(i + 1 + (wd(i + 1, "by") ? 1 : 0))) return op(LayerAst::ROLL);
    if (is("mirrored") || is("flipped") || is("reflected")) {
      mark(i, Cat::Keyword);
      i++;
      LayerAst::Op o;
      o.kind = LayerAst::MIRROR;
      o.axis = ivec3(1, 0, 0);
      o.world = false;
      if (is("left right") || is("right left") || is("sideways") || is("horizontally")) { mark(i, Cat::Direction); i++; }
      else if (is("up down") || is("down up") || is("vertically")) { mark(i, Cat::Direction); i++; o.axis = ivec3(0, 1, 0); }
      else if (is("front back") || is("back front")) { mark(i, Cat::Direction); i++; o.axis = ivec3(0, 0, 1); }
      else if (is("along") || is("across") || is("on")) {
        mark(i, Cat::Keyword);
        i++;
        o.axis = axisWord();
        o.world = true;
      } else if (isWord(i) && inList(w[i], {"x", "y", "z", "east west", "north south"})) {
        o.axis = axisWord();
        o.world = true;
      }
      L.ops.push_back(o);
      return true;
    }
    if ((is("sized") || is("scaled") || is("size") || is("scale")) && startsNum(i + 1 + (wd(i + 1, "by") || wd(i + 1, "to") ? 1 : 0))) {
      // (a mix with a size parameter took "size" already)
      mark(i, Cat::Keyword);
      i++;
      if (is("by") || is("to")) { mark(i, Cat::Keyword); i++; }
      LayerAst::Op o;
      o.kind = LayerAst::SIZE;
      o.world = false;
      o.amount = num();
      if (o.amount && unitWord(i)) {
        if (o.amount->k == N::Num && o.amount->unit.empty()) o.amount->unit = canonicalUnit(t[i].text);
        mark(i, Cat::Unit);
        i++;
      }
      L.ops.push_back(o);
      return true;
    }
    if ((is("offset") || is("shifted") || is("nudged")) && (offsetAt(i + 1) || (wd(i + 1, "by") && offsetAt(i + 2)))) {
      mark(i, Cat::Keyword);
      i++;
      if (is("by")) { mark(i, Cat::Keyword); i++; }
      LayerAst::Op o;
      o.kind = LayerAst::OFFSET;
      o.amount = unary();
      if (unitWord(i)) {
        if (o.amount && o.amount->k == N::Num && o.amount->unit.empty()) o.amount->unit = canonicalUnit(t[i].text);
        mark(i, Cat::Unit);
        i++;
      }
      Dir d;
      dirAt(i, d);
      mark(i, Cat::Direction);
      i++;
      o.axis = d.d;
      o.world = d.kind == 0;
      L.ops.push_back(o);
      return true;
    }
    (void)s;
    return false;
  }

  // ---- players
  NodeP players() {
    fillers();
    expect(K_PLAYERS, {"me", "everyone", "others", "nearest player", "@"});
    if (done()) {
      error(i, "who? (me, @name, everyone, others, nearest player)");
      return nullptr;
    }
    size_t s = i;
    if (isTok(T::At)) {
      auto n = mk(N::PName, i);
      n->s = t[i].text;
      mark(i, Cat::Player, O_PERSON);
      i++;
      return fin(n);
    }
    if (isTok(T::Var)) return var();
    if (is("me") || is("myself") || is("player") || is("you") || is("i")) return me(s, O_PERSON);
    if (is("everyone") || is("everybody") || (is("all") && wd(i + 1, "players")) || (is("players") && !wd(i + 1, "within"))) {
      auto n = mk(N::PAll, s);
      mark(i, Cat::Player, O_PERSON);
      if (is("all")) { i++; mark(i, Cat::Player, O_PERSON); }
      i++;
      return fin(n);
    }
    if (is("others") || phrase(i, "everyone else") || phrase(i, "other players")) {
      int n = std::max(1, std::max(phrase(i, "everyone else"), phrase(i, "other players")));
      auto p = mk(N::POthers, s);
      markN(i, n, Cat::Player, O_PERSON);
      i += (size_t)n;
      return fin(p);
    }
    if ((is("nearest") || is("closest")) && wd(i + 1, "player")) {
      auto p = mk(N::PNearest, s);
      markN(i, 2, Cat::Player, O_PERSON);
      i += 2;
      if (is("to")) {
        mark(i, Cat::Keyword);
        i++;
        p->kids.push_back(pos());
      }
      return fin(p);
    }
    if ((is("players") || is("everyone")) && wd(i + 1, "within")) {
      auto p = mk(N::PWithin, s);
      mark(i, Cat::Player, O_PERSON);
      mark(i + 1, Cat::Keyword);
      i += 2;
      NodeP r = num();
      NodeP c;
      if (is("of") || is("from") || is("around")) {
        mark(i, Cat::Keyword);
        i++;
        c = pos();
      }
      p->kids = {r, c};
      return fin(p);
    }
    error(i, "who? (me, @name, everyone, others, nearest player)");
    return nullptr;
  }

  // ---- conditions
  NodeP cond() {
    NodeP a = condAnd();
    while (a && (is("or") || isSym("||"))) {
      mark(i, Cat::Logic);
      i++;
      NodeP b = condAnd();
      if (!b) break;
      auto n = std::make_shared<Node>();
      n->k = N::Or;
      n->pos = a->pos;
      n->kids = {a, b};
      a = fin(n);
    }
    return a;
  }
  NodeP condAnd() {
    NodeP a = condNot();
    while (a && (is("and") || isSym("&&"))) {
      mark(i, Cat::Logic);
      i++;
      NodeP b = condNot();
      if (!b) break;
      auto n = std::make_shared<Node>();
      n->k = N::And;
      n->pos = a->pos;
      n->kids = {a, b};
      a = fin(n);
    }
    return a;
  }
  NodeP condNot() {
    if (is("not") || isSym("!")) {
      size_t s = i;
      mark(i, Cat::Logic);
      i++;
      NodeP x = condNot();
      if (!x) return nullptr;
      auto n = mk(N::Not, s);
      n->kids = {x};
      return fin(n);
    }
    return condAtom();
  }
  std::string cmpOp() {
    if (isTok(T::Sym)) {
      const std::string& s = t[i].text;
      if (s == "<" || s == ">" || s == "<=" || s == ">=" || s == "==" || s == "!=" || s == "=") {
        mark(i, Cat::Operator);
        i++;
        return s == "=" ? "==" : s;
      }
      return "";
    }
    static const struct { const char* ph; const char* op; } kOps[] = {
        {"is not", "!="}, {"isn't", "!="}, {"is less than", "<"}, {"is more than", ">"}, {"is greater than", ">"},
        {"is at least", ">="}, {"is at most", "<="}, {"is below", "<"}, {"is above", ">"}, {"is under", "<"},
        {"is over", ">"}, {"less than", "<"}, {"more than", ">"}, {"greater than", ">"}, {"at least", ">="},
        {"at most", "<="}, {"equals", "=="}, {"is", "=="}, {"are", "=="}};
    for (auto& k : kOps)
      if (int n = phrase(i, k.ph)) {
        markN(i, n, Cat::Logic);
        i += (size_t)n;
        return k.op;
      }
    return "";
  }
  NodeP condAtom() {
    fillers();
    expect(K_COND, {"there is", "time is", "not", "true", "false"});
    if (done()) {
      error(i, "a condition is missing (there is ice under me, $x > 3, time is night...)");
      return nullptr;
    }
    size_t s = i;
    if (is("true") || is("yes") || is("false") || is("no")) {
      auto n = mk(N::Bool, i);
      n->a = (is("true") || is("yes")) ? 1 : 0;
      mark(i, Cat::Logic);
      i++;
      return fin(n);
    }
    if (isSym("(")) {
      Mark m = save();
      mark(i, Cat::Operator);
      i++;
      NodeP c = cond();
      if (c && isSym(")")) {
        mark(i, Cat::Operator);
        i++;
        std::string op;
        if (!prec(i, op)) return c;
      }
      restore(m);
    }
    int n = std::max({phrase(i, "there is"), phrase(i, "there are"), phrase(i, "there's")});
    if (n) {
      markN(i, n, Cat::Logic);
      i += (size_t)n;
      auto c = mk(N::ThereIs, s);
      if (is("no")) { mark(i, Cat::Logic); i++; c->a = 1; }
      if (is("any")) { mark(i, Cat::Filler); i++; }
      NodeP f = filter();
      if (!f) return nullptr;
      NodeP where;
      if (!done() && !is("and") && !is("or") && !isTok(T::Group)) where = areaWord(i) ? area() : pos();
      c->kids = {f, where};
      return fin(c);
    }
    if ((is("time") || is("it")) && wd(i + 1, "is")) {
      auto c = mk(N::TimeIs, s);
      markN(i, 2, Cat::Logic);
      i += 2;
      if (isWord(i)) {
        c->s = w[i];
        mark(i, Cat::Keyword);
        i++;
        return fin(c);
      }
      error(i, "time is day, night, morning, evening, noon or midnight");
      return nullptr;
    }
    if (startsPlayers(i)) {
      Mark m = save();
      NodeP pl = players();
      if (pl && (is("is") || is("are"))) {
        mark(i, Cat::Logic);
        i++;
        auto c = mk(N::PlayerIs, s);
        if (is("not")) { mark(i, Cat::Logic); i++; c->a = 1; }
        if (is("flying") || is("crouching") || is("sneaking")) {
          c->s = w[i] == "sneaking" ? "crouching" : w[i];
          mark(i, Cat::Keyword);
          i++;
          c->kids = {pl};
          return fin(c);
        }
        if (is("near") || is("within") || is("in") || is("inside") || is("at")) {
          c->s = w[i];
          if (c->s == "near" || c->s == "within") {
            mark(i, Cat::Keyword);
            i++;
            NodeP r = isTok(T::Number) || isTok(T::Var) ? num() : nullptr;
            if (r && unitWord(i)) { mark(i, Cat::Unit); i++; }
            if (is("of") || is("to")) { mark(i, Cat::Keyword); i++; }
            NodeP p = pos();
            c->kids = {pl, p, r};
          } else {
            mark(i, Cat::Keyword);
            i++;
            NodeP a = c->s == "at" ? nullptr : areaTerm();
            NodeP p = c->s == "at" ? pos() : nullptr;
            c->kids = {pl, p, nullptr, a};
          }
          return fin(c);
        }
      }
      restore(m);
    }
    if (startsPos(i) && !startsNum(i)) {
      Mark m = save();
      NodeP p = pos();
      if (p && (is("is") || is("isn't") || phrase(i, "is not")) ) {
        int k = phrase(i, "is not") ? 2 : 1;
        bool neg = k == 2 || is("isn't");
        if (startsFilter(i + (size_t)k)) {
          markN(i, k, Cat::Logic);
          i += (size_t)k;
          auto c = mk(N::Is, s);
          c->a = neg ? 1 : 0;
          NodeP f = filter();
          if (!f) return nullptr;
          c->kids = {p, f};
          return fin(c);
        }
      }
      restore(m);
    }
    NodeP a = num();
    if (!a) return nullptr;
    // "$p is ice": a place in a variable
    if (a->k == N::Var && (is("is") || is("isn't")) && startsFilter(i + 1)) {
      bool neg = is("isn't");
      mark(i, Cat::Logic);
      i++;
      auto c = mk(N::Is, s);
      c->a = neg ? 1 : 0;
      NodeP f = filter();
      if (!f) return nullptr;
      c->kids = {a, f};
      return fin(c);
    }
    std::string op = cmpOp();
    auto c = mk(N::Cmp, s);
    if (op.empty()) {  // a number alone: not 0
      c->s = "!=";
      auto z = mk(N::Num, i);
      c->kids = {a, z};
      return fin(c);
    }
    NodeP b = num();
    if (!b) return nullptr;
    c->s = op;
    c->kids = {a, b};
    return fin(c);
  }

  // ---- one value given to a command of your own (mytower 4 stone): x y z, a number, a block, a place, players,
  // what blocks or an area (the first that reads without errors), else one word as text
  NodeP argValue() {
    fillers();
    if (done()) return nullptr;
    if (isTok(T::String)) {
      auto n = mk(N::Str, i);
      n->s = t[i].text;
      mark(i, Cat::String);
      i++;
      return fin(n);
    }
    Mark m = save();
    if (startsCoord(i) && startsCoord(i + 1) && startsCoord(i + 2)) {
      NodeP v = pos();
      if (v && !errorsSince(m)) return v;
      restore(m);
    }
    const uint32_t order[] = {K_NUM, K_BLOCK, K_POS, K_PLAYERS, K_FILTER, K_AREA};
    for (uint32_t k : order) {
      restore(m);
      if (!canStart(k, i)) continue;
      if (k == K_AREA && !areaWord(i)) continue;
      NodeP v = value(k);
      if (v && i > m.i && !errorsSince(m)) return v;
    }
    restore(m);
    auto n = mk(N::Str, i);
    n->s = isWord(i) ? t[i].raw : t[i].raw;
    mark(i, t[i].t == T::Var ? Cat::Variable : Cat::String);
    i++;
    return fin(n);
  }

  // ---- anything (let): the first kind that reads all of it
  NodeP any() {
    fillers();
    Mark m = save();
    if (isTok(T::String)) return text();
    const uint32_t order[] = {K_NUM, K_BLOCK, K_AREA, K_POS, K_PLAYERS, K_FILTER};
    for (uint32_t k : order) {
      restore(m);
      if (!canStart(k, i)) continue;
      if (k == K_AREA && !areaWord(i)) continue;
      NodeP v = value(k);
      if (v && done() && !errorsSince(m)) return v;
    }
    restore(m);
    return text();
  }

  // ------------------------------------------------------------------ statements
  bool separator(size_t k) const {
    return (t[k].t == T::Sym && (t[k].text == ";" || t[k].text == "\n")) || (t[k].t == T::Word && w[k] == "then");
  }
  bool elseAt(size_t k) const { return t[k].t == T::Word && (w[k] == "else" || w[k] == "otherwise"); }
  static bool isIf(const StmtP& st) { return st && st->cmd && (st->cmd->name() == "if" || st->cmd->name() == "unless"); }
  void statements(std::vector<StmtP>& out) {
    size_t k = 0;
    std::vector<StmtP> all;
    bool ifBody = false;  // the statement after "if X then": "else" ends it
    while (k < t.size()) {
      size_t e = k;
      while (e < t.size() && !separator(e) && !(ifBody && elseAt(e))) e++;
      bool thenAfter = e < t.size() && t[e].t == T::Word && w[e] == "then";
      bool wasIfBody = ifBody;
      ifBody = false;
      if (e > k) {
        end = e;
        const Mark m0 = save();
        const int areas0 = sc.areas;
        const std::set<std::string> taught0 = sc.taught;
        StmtP st = statement(k, e, thenAfter);
        if (errorsSince(m0)) {
          // "place stone #add more later": a # and three or six hex digits where no colour can go starts a comment
          // to the end of its line, as it did before colours (the last one first; taken only if the line reads then)
          bool fixed = false;
          for (size_t c = e; c-- > k && !fixed;) {
            if (t[c].t != T::Colour) continue;
            size_t le = c;
            while (le < t.size() && !(t[le].t == T::Sym && t[le].text == "\n")) le++;
            std::vector<Token> t0(t.begin() + (long)c, t.begin() + (long)le);
            std::vector<std::string> w0(w.begin() + (long)c, w.begin() + (long)le);
            restore(m0);
            sc.areas = areas0;
            sc.taught = taught0;
            t.erase(t.begin() + (long)c, t.begin() + (long)le);
            w.erase(w.begin() + (long)c, w.begin() + (long)le);
            size_t e2 = k;
            while (e2 < t.size() && !separator(e2) && !(wasIfBody && elseAt(e2))) e2++;
            const bool then2 = e2 < t.size() && t[e2].t == T::Word && w[e2] == "then";
            end = e2;
            StmtP st2 = e2 > k ? statement(k, e2, then2) : nullptr;
            if (!errorsSince(m0)) {
              Span sp;
              sp.pos = t0.front().pos;
              sp.len = t0.back().pos + t0.back().len - sp.pos;
              sp.cat = Cat::Comment;
              sc.spans.push_back(sp);
              st = st2;
              e = e2;
              thenAfter = then2;
              fixed = true;
              break;
            }
            restore(m0);  // (not that one: put it back)
            sc.areas = areas0;
            sc.taught = taught0;
            t.insert(t.begin() + (long)c, t0.begin(), t0.end());
            w.insert(w.begin() + (long)c, w0.begin(), w0.end());
            end = e;
          }
          if (!fixed) {  // the first reading, with its errors
            restore(m0);
            sc.areas = areas0;
            sc.taught = taught0;
            st = statement(k, e, thenAfter);
          }
        }
        if (st) {
          st->sep = e < t.size() ? (t[e].t == T::Word ? (elseAt(e) ? "else" : "then") : t[e].text) : "";
          all.push_back(st);
          ifBody = isIf(st) && st->sep == "then" && !st->phrase(st->cmd->phraseIndex("do"));
        }
      }
      (void)wasIfBody;
      if (e < t.size()) mark(e, t[e].t == T::Word ? Cat::Logic : Cat::Operator);
      k = e + 1;
    }
    end = t.size();
    // "if X then Y": the statement after then is the body of one that has none
    for (size_t j = 0; j < all.size(); j++) {
      StmtP st = all[j];
      out.push_back(st);
      if (!st->cmd || st->sep != "then" || j + 1 >= all.size()) continue;
      for (size_t p = 0; p < st->cmd->phrases.size(); p++) {
        const PhraseDef& ph = st->cmd->phrases[p];
        if (!(ph.kind & K_GROUP) || !ph.required || st->phrase((int)p)) continue;
        auto g = std::make_shared<Node>();
        g->k = N::Group;
        g->pos = all[j + 1]->pos;
        g->len = all[j + 1]->len;
        g->script = std::make_shared<Script>();
        g->script->src = sc.src;
        g->script->stmts.push_back(all[j + 1]);
        st->phrases.push_back({(int)p, g});
        st->sep = all[j + 1]->sep;
        j++;
        // if X then Y else Z
        int ep = st->cmd->phraseIndex("else");
        if (st->sep == "else" && ep >= 0 && j + 1 < all.size() && !st->phrase(ep)) {
          auto g2 = std::make_shared<Node>();
          g2->k = N::Group;
          g2->pos = all[j + 1]->pos;
          g2->len = all[j + 1]->len;
          g2->script = std::make_shared<Script>();
          g2->script->src = sc.src;
          g2->script->stmts.push_back(all[j + 1]);
          st->phrases.push_back({ep, g2});
          st->sep = all[j + 1]->sep;
          j++;
        }
        break;
      }
    }
  }
  const CmdDef* matchVerb(size_t k, int& n) const {
    static std::unordered_map<std::string, const CmdDef*> byName;
    static int maxWords = 1;
    static uint32_t version = 0;
    if (version != commandsVersion()) {  // (mods added or took away commands)
      byName.clear();
      for (const CmdDef* c : commands())
        for (auto& nm : c->nameList) {
          byName.emplace(nm, c);
          maxWords = std::max(maxWords, (int)std::count(nm.begin(), nm.end(), ' ') + 1);
        }
      version = commandsVersion();
    }
    n = 0;
    const CmdDef* best = nullptr;
    std::string acc;
    for (int len = 1; len <= maxWords && k + (size_t)len <= end && isWord(k + (size_t)len - 1); len++) {
      acc = len == 1 ? w[k] : acc + " " + w[k + (size_t)len - 1];
      auto it = byName.find(acc);
      if (it != byName.end()) {
        best = it->second;
        n = len;
      }
    }
    return best;
  }
  std::vector<std::string> nearVerbs(const std::string& x) const {
    std::vector<std::pair<int, std::string>> c;
    for (const CmdDef* d : commands())
      for (auto& nm : d->nameList) {
        int e = editDistance(x, nm, 2);
        if (e <= maxTypos(x.size()) || (x.size() >= 3 && nm.compare(0, x.size(), x) == 0))
          c.push_back({std::min(e, 2), d->name()});
      }
    std::sort(c.begin(), c.end());
    std::vector<std::string> out;
    for (auto& p : c)
      if (std::find(out.begin(), out.end(), p.second) == out.end() && out.size() < 3) out.push_back(p.second);
    return out;
  }
  StmtP statement(size_t k, size_t e, bool thenAfter) {
    i = k;
    end = e;
    lastBlk.reset();
    auto st = std::make_shared<Stmt>();
    st->pos = t[k].pos;
    st->len = t[e - 1].pos + t[e - 1].len - st->pos;
    if (isSym("/")) {
      mark(i, Cat::Verb);
      i++;
    }
    fillers();
    if (done()) return nullptr;
    std::vector<std::string> verbs;
    for (const CmdDef* c : commands()) verbs.push_back(c->name());
    expect(K_VERB, verbs);
    // a { group } alone: do it
    if (isTok(T::Group)) {
      const CmdDef* d = command("do");
      st->cmd = d;
      st->verb = "do";
      st->verbPos = t[i].pos;
      cmd = d;
      body(*st, thenAfter);
      cmd = nullptr;
      return st;
    }
    // $x = 5, $x += 1 (let $x = 5, global $x = 0)
    auto assigns = [&](size_t k) {
      return k < end && t[k].t == T::Var &&
             (sym(k + 1, "=") || ((sym(k + 1, "+") || sym(k + 1, "-") || sym(k + 1, "*") || sym(k + 1, "/")) && sym(k + 2, "=")));
    };
    const CmdDef* asg = assigns(i) ? command("let") : nullptr;
    if (!asg && isWord(i) && assigns(i + 1)) {
      int vn = 0;
      const CmdDef* v = matchVerb(i, vn);
      if (v && vn == 1 && (v->name() == "let" || v->name() == "global" || w[i] == "set")) {
        asg = v->name() == "global" ? v : command("let");
        mark(i, Cat::Verb);
        i++;
      }
    }
    if (asg) {
      const CmdDef* let = asg;
      st->cmd = let;
      st->verb = let->name();
      st->verbPos = t[i].pos;
      st->object = var();
      std::string op = isSym("=") ? "" : t[i].text;
      mark(i, Cat::Operator);
      i++;
      if (!op.empty()) { mark(i, Cat::Operator); i++; }
      cmd = let;
      NodeP v = op.empty() ? any() : num();
      if (v && !op.empty()) {
        auto b = std::make_shared<Node>();
        b->k = N::Bin;
        b->s = op;
        b->pos = st->object->pos;
        b->kids = {st->object, v};
        v = fin(b);
      }
      if (v) st->phrases.push_back({0, v});
      if (!done()) error(i, "this does not fit after the value");
      cmd = nullptr;
      return st;
    }
    int n = 0;
    const CmdDef* c = matchVerb(i, n);
    if (c && c->name() == "place" && w[i] == "set" && n == 1) {  // set $x to 5, set time to noon: set chooses
      if (isTok(T::Var) || (i + 1 < end && t[i + 1].t == T::Var)) c = command("let");
      else if (wd(i + 1, "time")) { c = command("time"); n = 2; }
    }
    if (!c) {
      if (isWord(i) && ((o.isDefinition && o.isDefinition(w[i])) || sc.taught.count(w[i]))) {
        st->def = w[i];
        st->verbPos = t[i].pos;
        st->verbLen = t[i].len;
        mark(i, Cat::Definition);
        i++;
        while (!done()) {
          size_t at = i;
          NodeP a = argValue();
          if (!a) { if (i == at) i++; continue; }
          st->args.push_back(a);
        }
        return st;
      }
      std::string x = isWord(i) ? w[i] : t[i].raw;
      error(i, "`" + x + "` is not a command", isWord(i) ? nearVerbs(x) : std::vector<std::string>{});
      st->bad = true;
      for (size_t q = i + 1; q < end; q++) mark(q, Cat::None);
      i = end;
      return st;
    }
    st->cmd = c;
    st->verbPos = t[i].pos;
    st->verbLen = t[i + (size_t)n - 1].pos + t[i + (size_t)n - 1].len - st->verbPos;
    for (int j = 0; j < n; j++) {
      st->verb += (j ? " " : "") + w[i + (size_t)j];
      mark(i + (size_t)j, Cat::Verb, c->effect, c->effect == O_DESTROYS ? D_DESTROYS : 0);
    }
    i += (size_t)n;
    if (c->name() == "define" || c->name() == "alias") {
      cmd = c;
      teach(*st, c->name() == "alias");
      cmd = nullptr;
      return st;
    }
    if (c->name() == "let" && is("set")) { mark(i, Cat::Verb); i++; }
    if (c->name() == "whenever") {
      cmd = c;
      whenever(*st);
      cmd = nullptr;
      return st;
    }
    cmd = c;
    body(*st, thenAfter);
    cmd = nullptr;
    return st;
  }
  // define <name> [$a $b | ($a, $b) | with $a and $b] { commands }; alias <name> [= | as | means] <words> | { commands }
  void teach(Stmt& st, bool alias) {
    Expect e;
    e.pos = posAt();
    e.kinds = K_NAME;
    sc.expects.push_back(e);
    if (done() || !(isWord(i) || isTok(T::String))) {
      error(i, alias ? "alias what? (alias ss = sphere of stone)" : "define what? (define tower $h { ... })");
      return;
    }
    auto nm = mk(N::Word, i);
    nm->s = isWord(i) ? w[i] : t[i].text;
    const std::string shown = isWord(i) ? t[i].raw : nm->s;  // (as written: big_tree)
    if (!command(nm->s)) sc.taught.insert(nm->s);  // (define tower {...}; tower 20: one line, or a pasted build)
    mark(i, Cat::Definition);
    i++;
    st.object = fin(nm);
    const int doIx = st.cmd->phraseIndex(alias ? "as" : "do");
    if (alias) {
      if (isSym("=") || is("as") || is("means") || is("for") || is("is")) {
        mark(i, isSym("=") ? Cat::Operator : Cat::Keyword);
        i++;
      }
      if (done()) {
        Expect x;
        x.pos = posAt();
        x.kinds = K_VERB;
        sc.expects.push_back(x);
        error(i, "alias " + shown + " = what? (the words it stands for)");
        return;
      }
      NodeP v;
      if (isTok(T::Group) && i + 1 == end) v = group();
      else {
        // the words as written (coloured as the command they start)
        int a = t[i].pos, b = t[end - 1].pos + t[end - 1].len;
        auto n = mk(N::Str, i);
        n->s = sc.src.substr((size_t)a, (size_t)(b - a));
        size_t from = i;
        int vn = 0;
        const CmdDef* vc = matchVerb(i, vn);
        for (; i < end; i++) {
          bool verb = vc && i < from + (size_t)vn;
          mark(i, verb ? Cat::Verb : t[i].t == T::Var ? Cat::Variable : t[i].t == T::Number ? Cat::Number : Cat::String,
               verb ? vc->effect : O_NONE);
        }
        v = fin(n);
      }
      if (v) st.phrases.push_back({doIx, v});
      return;
    }
    // its $values
    bool paren = false;
    while (!done() && !isTok(T::Group)) {
      if (isSym("(") || isSym(")") || isSym(",")) {
        if (isSym("(")) paren = true;
        mark(i, Cat::Operator);
        i++;
        continue;
      }
      if (is("with") || is("taking") || is("and") || is("of") || is("do") || is("as") || isSym("=")) {
        mark(i, isSym("=") ? Cat::Operator : Cat::Keyword);
        i++;
        continue;
      }
      if (isTok(T::Var)) {
        auto v = mk(N::Var, i);
        v->s = t[i].text;
        mark(i, Cat::Variable);
        i++;
        st.args.push_back(fin(v));
        continue;
      }
      Expect x;
      x.pos = posAt();
      x.kinds = K_VAR | K_GROUP;
      sc.expects.push_back(x);
      error(i, "`" + t[i].raw + "` does not fit here: after the name come its $values, then { what it does } (define " +
                   shown + " $h $w { ... })");
      i++;
    }
    (void)paren;
    if (done()) {
      Expect x;
      x.pos = posAt();
      x.kinds = K_VAR | K_GROUP;
      x.words = {"{"};
      sc.expects.push_back(x);
      error(i, "what it does goes in { } (define " + shown + " { place stone at there })");
      return;
    }
    NodeP g = group();
    if (g) st.phrases.push_back({doIx, g});
    if (!done()) error(i, "this does not fit after the { }");
  }
  // whenever <what happens, in words> { commands } [named <name>]: the words around the { } say what sets the behaviour
  // off (read when it is made: see commands_world.cpp), the { } what it does
  void whenever(Stmt& st) {
    size_t a = i;
    while (i < end && !isTok(T::Group)) {
      mark(i, t[i].t == T::Var ? Cat::Variable : t[i].t == T::Number ? Cat::Number : t[i].t == T::String ? Cat::String : Cat::Keyword);
      i++;
    }
    std::string words;
    if (i > a) words = sc.src.substr((size_t)t[a].pos, (size_t)(t[i - 1].pos + t[i - 1].len - t[a].pos));
    NodeP g;
    if (isTok(T::Group)) {
      g = group();
    } else {
      expect(K_GROUP, {"{"});
      error(i, "what it does goes in { } (whenever someone steps on water { fill $block with ice })");
    }
    size_t b = i;
    while (i < end) {
      mark(i, t[i].t == T::String ? Cat::String : Cat::Keyword);
      i++;
    }
    if (i > b) words += " " + sc.src.substr((size_t)t[b].pos, (size_t)(t[i - 1].pos + t[i - 1].len - t[b].pos));
    if (words.empty()) {
      error(a, "whenever what? (whenever someone steps on water { ... }, whenever i enter zone home { ... })");
      return;
    }
    auto n = mk(N::Str, a);
    n->s = words;
    st.object = fin(n);
    if (g) st.phrases.push_back({0, g});
  }
  void body(Stmt& st, bool thenAfter) {
    const CmdDef& c = *st.cmd;
    std::vector<char> used(c.phrases.size(), 0);
    bool objDone = c.object == 0, objBad = false;
    while (!done()) {
      // (text is taken as written: "say a word", "tell @bob a secret")
      bool textNext = !objDone && c.object == K_TEXT;
      for (size_t p = 0; p < c.phrases.size() && !textNext; p++)
        textNext = c.phrases[p].implicit && c.phrases[p].kind == K_TEXT && objDone && !st.phrase((int)p);
      if (!textNext && filler()) continue;
      {
        Expect e;
        e.pos = posAt();
        e.kinds = objDone ? 0 : c.object;
        for (size_t p = 0; p < c.phrases.size(); p++) {
          if (used[p]) continue;
          if (c.phrases[p].implicit) e.kinds |= c.phrases[p].kind;
          for (auto& key : c.phrases[p].keyList) e.words.push_back(key);
        }
        for (auto& f : c.flagList)
          if (!f.empty()) e.words.push_back(f[0]);
        sc.expects.push_back(e);
      }
      size_t before = i;
      int fl = -1, fn = 0;
      for (size_t f = 0; f < c.flagList.size(); f++)
        for (auto& sp : c.flagList[f]) {
          int n = phrase(i, sp);
          if (n > fn) { fn = n; fl = (int)f; }
        }
      int pk = -1, pn = 0;
      for (size_t p = 0; p < c.phrases.size(); p++)
        for (auto& key : c.phrases[p].keyList) {
          int n = phrase(i, key);
          if (n > pn) { pn = n; pk = (int)p; }
        }
      // (a keyword that only starts the object here: "fill from A to B" reads from...to as the area)
      if (pk >= 0 && !objDone && c.phrases[(size_t)pk].kind != c.object && (c.object & (K_AREA | K_TARGET)) &&
          areaWord(i) && !used[(size_t)pk] && (c.phrases[(size_t)pk].kind & (K_AREA | K_TARGET)) == 0 && w[i] == "from") {
        pk = -1;
      }
      // a command block's commands or trigger after the command's phrases ("place command block at there running {
      // ... } every 2 s"): they go with the block named last
      if (lastBlk) {
        int xn = extraAt(i);
        if (xn > 0 && xn >= pn && xn >= fn) {
          cmdExtra(*lastBlk);
          continue;
        }
      }
      // "sphere of glass with radius 4": with right before another of the command's keywords is only a word
      if (isWord(i) && w[i] == "with" && isWord(i + 1) && w[i + 1] != "with") {
        bool key = false;
        for (auto& p : c.phrases)
          for (auto& k : p.keyList) key = key || phrase(i + 1, k) > 0;
        if (key) {
          mark(i, Cat::Keyword);
          i++;
          continue;
        }
      }
      if (fl >= 0 && fn >= pn) {
        markN(i, fn, Cat::Flag);
        i += (size_t)fn;
        st.flags |= 1ull << fl;
        // "the walls of the selection": the flag says which part of what comes next
        if (!objDone && wd(i, "of")) {
          Mark m = save();
          i++;
          fillers();
          bool next = canStart(c.object, i);
          restore(m);
          if (next) {
            mark(i, Cat::Keyword);
            i++;
          }
        }
        continue;
      }
      if (pk >= 0) {
        const PhraseDef& ph = c.phrases[(size_t)pk];
        if (used[(size_t)pk])
          error(i, "`" + ph.name() + "` is given twice" +
                       (isWord(i) && w[i] != normName(ph.name()) ? " (`" + t[i].raw + "` is another word for it)" : ""));
        markN(i, pn, Cat::Keyword);
        i += (size_t)pn;
        inPhrase = &ph;
        NodeP v = value(ph.kind);
        inPhrase = nullptr;
        used[(size_t)pk] = 1;  // (when it failed, it said why: not "needs" as well)
        if (v) st.phrases.push_back({pk, v});
        else if (i == before + (size_t)pn && !done()) i++;
        continue;
      }
      if (st.object && st.object->k == N::Block && st.object->blk && !st.object->blk->layers.empty() &&
          modifier(st.object->blk->layers.back()))
        continue;
      if (!objDone && canStart(c.object, i)) {
        NodeP v = value(c.object);
        objDone = true;
        if (v) st.object = v;
        else objBad = true;
        if (i == before) i++;
        continue;
      }
      bool took = false;
      // a bare number where both a place and a number could go ("clone selection 5 times 10 east"): a place only
      // when a direction or two more numbers follow it
      bool numberToo = false;
      for (size_t p = 0; p < c.phrases.size(); p++)
        if (c.phrases[p].implicit && !used[p] && (c.phrases[p].kind & (K_NUM | K_ANGLE | K_DURATION | K_SIZE)) &&
            canStart(c.phrases[p].kind, i))
          numberToo = true;
      for (size_t p = 0; p < c.phrases.size() && !took; p++) {
        const PhraseDef& ph = c.phrases[p];
        if (!ph.implicit || used[p] || !canStart(ph.kind, i)) continue;
        if ((ph.kind & K_POS) && numberToo && (isTok(T::Number) || isTok(T::Var)) && !offsetAt(i) &&
            !(startsCoord(i + 1) && startsCoord(i + 2)))
          continue;
        NodeP v = value(ph.kind);
        if (v) {
          st.phrases.push_back({(int)p, v});
          used[p] = 1;
        }
        took = true;
      }
      if (took) {
        if (i == before) i++;
        continue;
      }
      // a word where a block should be that names none: "give apple to me"
      if (!objDone && isWord(i) && (c.object & (K_BLOCK | K_FILTER | K_TARGET)) && !keywordAt(i) && !flagAt(i)) {
        error(i, "unknown block `" + t[i].text + "`", nearNames(w[i]));
        objDone = objBad = true;
        i++;
        continue;
      }
      unexpected(st);
      i++;
    }
    if (c.objectRequired && !st.object && !objBad) {
      expect(c.object);
      error(i, c.name() + " needs " + (c.objectHelp.empty() ? std::string(kindName(c.object)) : c.objectHelp));
    }
    for (size_t p = 0; p < c.phrases.size(); p++) {
      const PhraseDef& ph = c.phrases[p];
      if (!ph.required || used[p]) continue;
      if ((ph.kind & K_GROUP) && thenAfter) continue;
      expect(ph.implicit || ph.keyList.empty() ? ph.kind : 0, ph.keyList);  // (its keyword comes first)
      std::string what = ph.name().empty() ? std::string(kindName(ph.kind)) : "`" + ph.name() + " <" + std::string(kindName(ph.kind)) + ">`";
      error(i, c.name() + " needs " + what);
    }
  }
  void unexpected(const Stmt& st) {
    const CmdDef& c = *st.cmd;
    std::vector<std::string> fixes;
    std::string x = isWord(i) ? w[i] : t[i].raw;
    if (isWord(i)) {
      std::vector<std::pair<int, std::string>> cand;
      for (auto& p : c.phrases)
        for (auto& key : p.keyList) cand.push_back({editDistance(x, key, 2), key});
      for (auto& f : c.flagList)
        for (auto& sp : f) cand.push_back({editDistance(x, sp, 2), sp});
      std::sort(cand.begin(), cand.end());
      for (auto& cc : cand)
        if (cc.first <= maxTypos(x.size()) && fixes.size() < 3) fixes.push_back(cc.second);
      if (fixes.empty()) fixes = nearNames(x);
    }
    std::string msg = "`" + x + "` does not fit here";
    if (st.object && st.object->k == N::Block && isWord(i) && material(i).n)
      msg += " (one block at a time: join textures with `and`, layers with +)";
    else if (!c.phrases.empty()) {
      msg += ": " + c.name() + " takes ";
      int n = 0;
      for (auto& p : c.phrases)
        if (!p.name().empty() && n < 6) msg += (n++ ? ", " : "") + p.name();
      if (!n) msg += kindName(c.object);
    }
    // a word on from here that belongs to other commands says which (`place glass at there with radius 4`: radius
    // is a shape's); of several, the one the fewest commands take says the most
    std::vector<std::string> by;
    size_t best = 0;
    int bestAll = 0;
    for (size_t k = i; k < end && k < i + 6; k++) {
      if (k > i && separator(k)) break;  // (the next command's words are its own)
      if (!isWord(k)) continue;
      const std::string& word = w[k];
      auto takes = [&](const CmdDef& d) {
        for (auto& p : d.phrases)
          for (auto& key : p.keyList)
            if (key == word) return true;
        return false;
      };
      if (takes(c)) continue;
      std::vector<std::string> names;
      int all = 0;
      for (const CmdDef* o : commands())
        if (o != &c && takes(*o) && all++ < 5) names.push_back(o->name());
      if (!names.empty() && (by.empty() || all < bestAll)) by = names, best = k, bestAll = all;
    }
    if (!by.empty()) {
      msg += " (`" + t[best].raw + "` goes with ";
      for (size_t b = 0; b < by.size(); b++) msg += (b ? (b + 1 == by.size() && bestAll == (int)by.size() ? " or " : ", ") : "") + by[b];
      if (bestAll > (int)by.size()) msg += "...";
      msg += ")";
    }
    error(i, msg, fixes);
  }
};

}  // namespace

ScriptP parse(const Registry& reg, const std::string& src, const ParseOpts& o) {
  auto sc = std::make_shared<Script>();
  sc->src = src;
  Parser p(reg, *sc, o, src, 0, 0);
  p.statements(sc->stmts);
  std::stable_sort(sc->spans.begin(), sc->spans.end(), [](const Span& a, const Span& b) { return a.pos < b.pos; });
  return sc;
}

NodeP parseValue(const Registry& reg, const std::string& src, uint32_t kinds, bool* consumed, ScriptP* out) {
  auto sc = std::make_shared<Script>();
  sc->src = src;
  ParseOpts o;
  Parser p(reg, *sc, o, src, 0, 0);
  NodeP n = p.value(kinds);
  if (consumed) *consumed = n && p.done() && sc->ok();
  if (out) *out = sc;
  return n;
}

}  // namespace cmd
