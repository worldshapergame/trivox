#pragma once
// The Markdown the docs are written in (data/docs/commands.md), as blocks the Tutorials tab lays out: headings,
// paragraphs, bullets, code (```cmd: lines of commands, coloured and with Try buttons; others: plain), indented
// usage lines, illustrations (a line `![kind: what]`: a scene a command makes, blocks, or a drawn diagram) and
// rules. Inline: `code`, **bold** and *italic*. HTML comments are left out. Only what the docs use.
#include <string>
#include <vector>

namespace md {

enum Kind : int { H1, H2, H3, PARA, BULLET, CODE, USAGE, IMAGE, RULE };

struct Block {
  Kind kind = PARA;
  std::string text;               // headings, paragraphs and bullets: the text (lines joined); CODE: its lines
  std::vector<std::string> lines; // CODE: each line
  std::string lang;               // CODE: "cmd", "lua", ""
  std::string imageKind;          // IMAGE: "scene", "blocks", "diagram"
  int indent = 0;                 // BULLET: how deep (0, 1...)
  int line = 0;                   // where it starts in the file (1-based)
};

std::vector<Block> parse(const std::string& src);

// a piece of inline text
enum Style : int { PLAIN = 0, BOLD = 1, ITALIC = 2, CODE_SPAN = 4 };
struct Span {
  std::string text;
  int style = PLAIN;
};
std::vector<Span> inlineSpans(const std::string& text);
// the text without its marks (search, sizes)
std::string plain(const std::string& text);

}  // namespace md
