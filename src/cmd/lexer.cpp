#include "cmd/lexer.h"
#include <cctype>
#include <cstdlib>

namespace cmd {

int colourEnd(const std::string& s, int i) {
  const int n = (int)s.size();
  if (i < 0 || i >= n || s[(size_t)i] != '#') return -1;
  int j = i + 1;
  while (j < n && std::isxdigit((unsigned char)s[(size_t)j])) j++;
  const int digits = j - i - 1;
  if (digits != 3 && digits != 6) return -1;
  if (j < n && (std::isalnum((unsigned char)s[(size_t)j]) || s[(size_t)j] == '_')) return -1;  // ("#c03020ff", "#abcd")
  return j;
}

static bool isWordStart(unsigned char c) { return std::isalpha(c) || c == '_' || c >= 0x80; }
static bool isWordChar(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

std::string canonicalUnit(const std::string& w) {
  static const struct { const char* a; const char* u; } kUnits[] = {
      {"m", "m"}, {"metre", "m"}, {"metres", "m"}, {"meter", "m"}, {"meters", "m"},
      {"b", "b"}, {"block", "b"}, {"blocks", "b"}, {"voxel", "b"}, {"voxels", "b"},
      {"c", "c"}, {"chunk", "c"}, {"chunks", "c"},
      {"deg", "deg"}, {"degree", "deg"}, {"degrees", "deg"}, {"\xc2\xb0", "deg"}, {"\xc2\xba", "deg"},
      {"rad", "rad"}, {"radian", "rad"}, {"radians", "rad"},
      {"turn", "turn"}, {"turns", "turn"},
      {"%", "%"}, {"percent", "%"},
      {"s", "s"}, {"sec", "s"}, {"secs", "s"}, {"second", "s"}, {"seconds", "s"},
      {"ms", "ms"}, {"min", "min"}, {"mins", "min"}, {"minute", "min"}, {"minutes", "min"},
      {"h", "h"}, {"hr", "h"}, {"hrs", "h"}, {"hour", "h"}, {"hours", "h"},
      {"tick", "tick"}, {"ticks", "tick"}, {"x", "x"},
  };
  for (auto& u : kUnits)
    if (w == u.a) return u.u;
  return "";
}

std::string normName(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  bool sp = false;
  for (unsigned char c : s) {
    if (c == '_' || c == '-' || c == ' ' || c == '\t') { sp = !o.empty(); continue; }
    if (sp) { o += ' '; sp = false; }
    o += (char)std::tolower(c);
  }
  return o;
}

std::string quoted(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    if (c == '\n') { o += "\\n"; continue; }
    o += c;
  }
  return o + "\"";
}

std::string whereIn(const std::string& src, int pos, int len) {
  if (pos < 0) pos = 0;
  if (pos > (int)src.size()) pos = (int)src.size();
  int line = 1, col = 1;
  bool lines = src.find('\n') != std::string::npos;
  for (int k = 0; k < pos; k++) {
    if (src[(size_t)k] == '\n') { line++; col = 1; }
    else if (((unsigned char)src[(size_t)k] & 0xC0) != 0x80) col++;  // (a letter, not a byte)
  }
  std::string o = lines ? "line " + std::to_string(line) + ", column " + std::to_string(col) : "column " + std::to_string(col);
  std::string word;
  if (len > 0 && pos + len <= (int)src.size()) word = src.substr((size_t)pos, (size_t)len);
  else if (pos >= (int)src.size()) return o + ", at the end";
  size_t nl = word.find('\n');
  if (nl != std::string::npos) word.resize(nl);
  if (word.size() > 40) word = word.substr(0, 37) + "...";
  if (!word.empty()) o += ", at `" + word + "`";
  return o;
}

std::vector<Token> lex(const std::string& s, int base) {
  std::vector<Token> out;
  const int n = (int)s.size();
  int i = 0;
  bool space = true;
  auto push = [&](Token t, int start, int end) {
    t.pos = base + start;
    t.len = end - start;
    t.raw = s.substr((size_t)start, (size_t)(end - start));
    t.spaceBefore = space;
    out.push_back(std::move(t));
    space = false;
  };
  // a value-like token just before: a '-' right after it is a minus, not a sign
  auto valueBefore = [&]() {
    if (out.empty() || space) return false;
    const Token& p = out.back();
    return p.t == T::Word || p.t == T::Number || p.t == T::Var || p.t == T::Rel || p.t == T::View ||
           (p.t == T::Sym && p.text == ")");
  };
  auto readNumber = [&](int& j, double& v) -> bool {
    int k = j;
    if (k < n && (s[k] == '-' || s[k] == '+')) k++;
    int digits = 0;
    while (k < n && std::isdigit((unsigned char)s[k])) { k++; digits++; }
    if (k < n && s[k] == '.' && k + 1 < n && std::isdigit((unsigned char)s[k + 1])) {
      k++;
      while (k < n && std::isdigit((unsigned char)s[k])) { k++; digits++; }
    }
    if (!digits) return false;
    // exponent (1e3), only when digits follow
    if (k + 1 < n && (s[k] == 'e' || s[k] == 'E') &&
        (std::isdigit((unsigned char)s[k + 1]) || ((s[k + 1] == '-' || s[k + 1] == '+') && k + 2 < n && std::isdigit((unsigned char)s[k + 2])))) {
      int e = k + 1;
      if (s[e] == '-' || s[e] == '+') e++;
      int m = e;
      while (m < n && std::isdigit((unsigned char)s[m])) m++;
      // (not when letters follow: "2e3x" stays a number with the word after)
      k = m;
    }
    v = std::strtod(s.substr((size_t)j, (size_t)(k - j)).c_str(), nullptr);
    j = k;
    return true;
  };
  while (i < n) {
    unsigned char c = (unsigned char)s[i];
    if (c == ' ' || c == '\t' || c == '\r') { i++; space = true; continue; }
    int start = i;
    Token t;
    if (c == '\n') {
      t.t = T::Sym;
      t.text = "\n";
      i++;
      push(t, start, i);
      space = true;
      continue;
    }
    if (c == '#') {
      const int ce = colourEnd(s, i);
      if (ce > 0) {
        std::string hex = s.substr((size_t)i, (size_t)(ce - i));
        for (char& ch : hex) ch = (char)std::tolower((unsigned char)ch);
        if (hex.size() == 4) hex = std::string("#") + hex[1] + hex[1] + hex[2] + hex[2] + hex[3] + hex[3];
        t.t = T::Colour;
        t.text = hex;
        t.num = (double)std::strtoul(hex.c_str() + 1, nullptr, 16);
        i = ce;
        push(t, start, i);
        continue;
      }
      while (i < n && s[i] != '\n') i++;
      t.t = T::Comment;
      t.text = s.substr((size_t)start + 1, (size_t)(i - start - 1));
      push(t, start, i);
      continue;
    }
    if (c == '"') {
      i++;
      std::string v;
      bool closed = false;
      while (i < n) {
        char d = s[i];
        if (d == '\\' && i + 1 < n) {
          char e = s[i + 1];
          v += e == 'n' ? '\n' : e == 't' ? '\t' : e;
          i += 2;
          continue;
        }
        if (d == '"') { closed = true; i++; break; }
        v += d;
        i++;
      }
      t.t = T::String;
      t.text = v;
      t.closed = closed;
      push(t, start, i);
      continue;
    }
    if (c == '{') {
      // to the matching brace (strings inside may hold braces)
      int depth = 0, j = i;
      bool closed = false;
      while (j < n) {
        char d = s[j];
        if (d == '"') {
          j++;
          while (j < n && s[j] != '"') { if (s[j] == '\\') j++; j++; }
          j++;
          continue;
        }
        if (d == '#') {  // (a comment inside runs to the end of its line; a colour is a word)
          const int ce = colourEnd(s, j);
          if (ce > 0) {
            j = ce;
            continue;
          }
          while (j < n && s[j] != '\n') j++;
          continue;
        }
        if (d == '{') depth++;
        if (d == '}' && --depth == 0) { closed = true; break; }
        j++;
      }
      t.t = T::Group;
      t.inner = base + i + 1;
      t.text = s.substr((size_t)i + 1, (size_t)((closed ? j : n) - i - 1));
      t.closed = closed;
      i = closed ? j + 1 : n;
      push(t, start, i);
      continue;
    }
    if (c == '$') {
      int j = i + 1;
      while (j < n && isWordChar((unsigned char)s[j])) j++;
      t.t = T::Var;
      t.text = normName(s.substr((size_t)i + 1, (size_t)(j - i - 1)));
      i = j;
      push(t, start, i);
      continue;
    }
    if (c == '@') {
      int j = i + 1;
      while (j < n && (isWordChar((unsigned char)s[j]) || s[j] == '-' || s[j] == '.')) j++;
      t.t = T::At;
      t.text = s.substr((size_t)i + 1, (size_t)(j - i - 1));
      i = j;
      push(t, start, i);
      continue;
    }
    if (c == '~' || c == '^') {
      int j = i + 1;
      double v = 0;
      t.t = c == '~' ? T::Rel : T::View;
      if (j < n && (std::isdigit((unsigned char)s[j]) || s[j] == '-' || s[j] == '+' || s[j] == '.')) {
        int k = j;
        if (readNumber(k, v)) { t.num = v; t.hasNum = true; j = k; }
        // a unit written against it: ~5m, ~2c
        if (t.hasNum && j < n && std::isalpha((unsigned char)s[j])) {
          int m = j;
          while (m < n && std::isalpha((unsigned char)s[m])) m++;
          std::string u = canonicalUnit(std::string(s.begin() + j, s.begin() + m));
          if (!u.empty() && (m >= n || !isWordChar((unsigned char)s[m]))) { t.unit = u; j = m; }
        }
      }
      i = j;
      push(t, start, i);
      continue;
    }
    bool signedNum = (c == '-' || c == '+') && i + 1 < n &&
                     (std::isdigit((unsigned char)s[i + 1]) || (s[i + 1] == '.' && i + 2 < n && std::isdigit((unsigned char)s[i + 2]))) &&
                     !valueBefore();
    if (std::isdigit(c) || signedNum || (c == '.' && i + 1 < n && std::isdigit((unsigned char)s[i + 1]))) {
      int j = i;
      double v = 0;
      if (c == '.') {  // .5
        int k = i + 1;
        while (k < n && std::isdigit((unsigned char)s[k])) k++;
        v = std::strtod(s.substr((size_t)i, (size_t)(k - i)).c_str(), nullptr);
        j = k;
      } else {
        readNumber(j, v);
      }
      t.t = T::Number;
      t.num = v;
      // a unit written against it
      int k = j;
      if (k < n && s[k] == '%') { t.unit = "%"; k++; }
      else if (k + 1 < n && (unsigned char)s[k] == 0xC2 && ((unsigned char)s[k + 1] == 0xB0 || (unsigned char)s[k + 1] == 0xBA)) { t.unit = "deg"; k += 2; }
      else if (k + 1 < n && (s[k] == 'x' || s[k] == 'X') && std::isdigit((unsigned char)s[k + 1])) { t.unit = "x"; k++; }  // 10x6x8
      else if (k < n && std::isalpha((unsigned char)s[k])) {
        int m = k;
        while (m < n && std::isalpha((unsigned char)s[m])) m++;
        std::string u = canonicalUnit(std::string(s.begin() + k, s.begin() + m));
        // (only a whole unit: "5m" is metres, "3rd" is a number and a word)
        if (!u.empty() && (m >= n || !isWordChar((unsigned char)s[m]))) { t.unit = u; k = m; }
      }
      i = k;
      push(t, start, i);
      continue;
    }
    if (isWordStart(c) || std::isdigit(c)) {
      int j = i;
      while (j < n) {
        unsigned char d = (unsigned char)s[j];
        if (isWordChar(d)) { j++; continue; }
        // inner - and ' join words (oak-planks, player's)
        if ((d == '-' || d == '\'') && j + 1 < n && j > i && std::isalpha((unsigned char)s[j - 1]) && std::isalpha((unsigned char)s[j + 1])) { j++; continue; }
        break;
      }
      t.t = T::Word;
      std::string w = s.substr((size_t)i, (size_t)(j - i));
      for (char& ch : w) ch = (char)std::tolower((unsigned char)ch);
      t.text = w;
      i = j;
      push(t, start, i);
      continue;
    }
    // symbols
    t.t = T::Sym;
    if (i + 1 < n) {
      std::string two = s.substr((size_t)i, 2);
      if (two == "<=" || two == ">=" || two == "==" || two == "!=" || two == "&&" || two == "||") {
        t.text = two;
        i += 2;
        push(t, start, i);
        continue;
      }
    }
    if (c == '}') {  // a stray closing brace
      t.text = "}";
      i++;
      push(t, start, i);
      continue;
    }
    if (c >= 0x80) {  // other UTF-8 characters: one symbol per character
      int j = i + 1;
      while (j < n && ((unsigned char)s[j] & 0xC0) == 0x80) j++;
      t.text = s.substr((size_t)i, (size_t)(j - i));
      i = j;
      push(t, start, i);
      continue;
    }
    t.text = std::string(1, (char)c);
    i++;
    push(t, start, i);
  }
  return out;
}

}  // namespace cmd
