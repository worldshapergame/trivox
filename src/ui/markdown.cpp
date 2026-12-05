// The docs' Markdown as blocks (see markdown.h).
#include "ui/markdown.h"

namespace md {

namespace {

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
std::string trimLeft(const std::string& s, size_t& n) {
  n = s.find_first_not_of(' ');
  if (n == std::string::npos) n = s.size();
  return s.substr(n);
}

}  // namespace

std::vector<Block> parse(const std::string& src) {
  std::vector<std::string> L;
  {
    size_t pos = 0;
    while (pos <= src.size()) {
      size_t nl = src.find('\n', pos);
      if (nl == std::string::npos) nl = src.size();
      std::string line = src.substr(pos, nl - pos);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      L.push_back(line);
      if (nl == src.size()) break;
      pos = nl + 1;
    }
  }
  std::vector<Block> out;
  size_t i = 0;
  auto blank = [&](size_t k) { return L[k].find_first_not_of(' ') == std::string::npos; };
  while (i < L.size()) {
    const std::string& s = L[i];
    int ln = (int)i + 1;
    if (blank(i)) { i++; continue; }
    if (startsWith(s, "<!--")) {  // comments (the reference's markers) are left out
      while (i < L.size() && L[i].find("-->") == std::string::npos) i++;
      i++;
      continue;
    }
    if (startsWith(s, "```")) {
      Block b;
      b.kind = CODE;
      b.lang = s.substr(3);
      b.line = ln;
      i++;
      while (i < L.size() && !startsWith(L[i], "```")) b.lines.push_back(L[i++]);
      i++;  // (the closing fence)
      for (size_t k = 0; k < b.lines.size(); k++) b.text += (k ? "\n" : "") + b.lines[k];
      out.push_back(b);
      continue;
    }
    if (startsWith(s, "    ")) {  // an indented line: a usage line, as written
      Block b;
      b.kind = USAGE;
      b.line = ln;
      b.text = s.substr(4);
      out.push_back(b);
      i++;
      continue;
    }
    if (startsWith(s, "# ") || startsWith(s, "## ") || startsWith(s, "### ")) {
      Block b;
      b.kind = startsWith(s, "### ") ? H3 : startsWith(s, "## ") ? H2 : H1;
      b.text = s.substr(b.kind == H3 ? 4 : b.kind == H2 ? 3 : 2);
      b.line = ln;
      out.push_back(b);
      i++;
      continue;
    }
    if (s == "---" || s == "***") {
      Block b;
      b.kind = RULE;
      b.line = ln;
      out.push_back(b);
      i++;
      continue;
    }
    if (startsWith(s, "![") && s.back() == ']' && s.find(':') != std::string::npos) {
      Block b;
      b.kind = IMAGE;
      b.line = ln;
      size_t c = s.find(':');
      b.imageKind = s.substr(2, c - 2);
      size_t a = s.find_first_not_of(' ', c + 1);
      b.text = a == std::string::npos ? "" : s.substr(a, s.size() - 1 - a);
      while (!b.text.empty() && b.text.back() == ' ') b.text.pop_back();
      out.push_back(b);
      i++;
      continue;
    }
    size_t ind = 0;
    std::string t = trimLeft(s, ind);
    if (startsWith(t, "- ") || startsWith(t, "* ")) {
      Block b;
      b.kind = BULLET;
      b.indent = (int)(ind / 2);
      b.line = ln;
      b.text = t.substr(2);
      i++;
      // continuation lines: indented further than the bullet's mark, not a new bullet
      while (i < L.size() && !blank(i)) {
        size_t ci = 0;
        std::string ct = trimLeft(L[i], ci);
        if (ci <= ind || startsWith(ct, "- ") || startsWith(ct, "* ") || startsWith(ct, "```")) break;
        b.text += " " + ct;
        i++;
      }
      out.push_back(b);
      continue;
    }
    Block b;
    b.kind = PARA;
    b.line = ln;
    b.text = t;
    i++;
    while (i < L.size() && !blank(i)) {
      const std::string& n = L[i];
      size_t ni = 0;
      std::string nt = trimLeft(n, ni);
      if (startsWith(n, "#") || startsWith(n, "```") || startsWith(n, "![") || startsWith(n, "    ") || startsWith(nt, "- ") ||
          startsWith(n, "<!--"))
        break;
      b.text += " " + nt;
      i++;
    }
    out.push_back(b);
  }
  return out;
}

std::vector<Span> inlineSpans(const std::string& t) {
  std::vector<Span> out;
  int style = PLAIN;
  std::string cur;
  auto flush = [&] {
    if (!cur.empty()) out.push_back({cur, style});
    cur.clear();
  };
  for (size_t i = 0; i < t.size(); i++) {
    char c = t[i];
    if (c == '`') {
      size_t e = t.find('`', i + 1);
      if (e != std::string::npos) {
        flush();
        out.push_back({t.substr(i + 1, e - i - 1), CODE_SPAN});
        i = e;
        continue;
      }
    }
    if (c == '*' && i + 1 < t.size() && t[i + 1] == '*') {
      flush();
      style ^= BOLD;
      i++;
      continue;
    }
    // *italic*: a star next to a letter (not "2 * 3")
    if (c == '*' && ((i + 1 < t.size() && t[i + 1] != ' ' && !(style & ITALIC)) || ((style & ITALIC) && i > 0 && t[i - 1] != ' '))) {
      flush();
      style ^= ITALIC;
      continue;
    }
    if (c == '\\' && i + 1 < t.size() && (t[i + 1] == '*' || t[i + 1] == '`' || t[i + 1] == '\\')) {
      cur += t[++i];
      continue;
    }
    cur += c;
  }
  flush();
  return out;
}

std::string plain(const std::string& text) {
  std::string s;
  for (auto& sp : inlineSpans(text)) s += sp.text;
  return s;
}

}  // namespace md
