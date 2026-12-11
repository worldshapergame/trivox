#pragma once
// Trivox commands: the lexer. A command line is words, numbers (with units), "strings", { groups } (command text
// inside a command, nesting without escapes), $variables, @players, ~ and ^ relative coordinates, symbols, colours
// (#c03020, #c32) and # comments (a # that is not a colour: "# a note"). Every token keeps where it came from in the
// line, so errors, colours and suggestions point at it.
#include <string>
#include <vector>
#include <cstdint>

namespace cmd {

enum class T : uint8_t {
  Word,     // letters, digits, _ and inner - ' (text: lowercased)
  Number,   // num, and the unit when written against it ("5m", "30deg", "40%"; canonical: m b c deg rad turn % s ms min h tick x)
  String,   // "...": text = the content with escapes undone
  Group,    // { ... }: text = the source between the braces, inner = where that starts in the line
  Var,      // $name (text: lowercased name)
  At,       // @name (text: the name as written)
  Rel,      // ~ or ~n (relative to you)
  View,     // ^ or ^n (relative to where you look)
  Sym,      // ; , ( ) + - * / % = < > ! . : [ ]  and <= >= == != ; "\n" for a line break
  Comment,  // # to the end of the line
  Colour,   // # and 3 or 6 hex digits, as a word of its own (text: "#rrggbb", lowercase; num: 0xRRGGBB)
  End
};

struct Token {
  T t = T::End;
  int pos = 0, len = 0;   // bytes in the whole line
  std::string text;
  std::string raw;        // the source as written
  double num = 0;
  bool hasNum = false;    // Rel / View: a number was written after it
  std::string unit;       // Number: canonical unit written against it
  bool closed = true;     // String / Group: the closing quote or brace was there
  bool spaceBefore = true;
  int inner = 0;          // Group: where the text between the braces starts in the line
};

// base: where src starts in the whole line (groups lexed on their own keep their place)
std::vector<Token> lex(const std::string& src, int base = 0);
// a unit word ("metres", "deg", "seconds"...) as its canonical form, or "" when it is not one
std::string canonicalUnit(const std::string& w);
// a colour at s[i] (a #, 3 or 6 hex digits, then no more of a word): where it ends, or -1 when it is not one
int colourEnd(const std::string& s, int i);
// a name as the vocabulary keys it: lowercase, _ and - as spaces, single spaces
std::string normName(const std::string& s);
// quote a text for a command line (escapes " and \)
std::string quoted(const std::string& s);
// where a place in a text is, for a message: "line 3, column 14, at `do`" (line only when there are lines)
std::string whereIn(const std::string& src, int pos, int len);

}  // namespace cmd
