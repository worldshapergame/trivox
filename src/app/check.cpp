#include "app/check.h"
#include <cstdio>
#include "cmd/parser.h"
#include "core/util.h"
#include "mods/mods.h"
#include "world/registry.h"

int checkCommandsFile(const std::string& file, const std::string& dataDir) {
  std::string text;
  if (!readTextFile(file, text)) {
    std::fprintf(stderr, "cannot read %s\n", file.c_str());
    return 2;
  }
  static Registry reg;
  static ModManager mods;
  g_reg = &reg;
  g_mods = &mods;
  mods.init(pathJoin(dataDir, "mods"));
  std::string errors;
  bool loaded = mods.loadAll(reg, errors);
  reg.resolveWellKnown();
  if (!errors.empty()) std::fprintf(stderr, "mods: %s\n", errors.c_str());
  if (!loaded) return 2;
  // the whole file at once, as a command block or a pasted build reads it (a definition counts from where it is made)
  cmd::ParseOpts po;
  po.chat = true;
  cmd::ScriptP sc = cmd::parse(reg, text, po);
  auto lineCol = [&](int pos, int& line, int& col) {
    line = 1;
    col = 1;
    for (int k = 0; k < pos && k < (int)text.size(); k++) {
      if (text[k] == '\n') {
        line++;
        col = 1;
      } else if (((unsigned char)text[k] & 0xC0) != 0x80) {
        col++;
      }
    }
  };
  int errs = 0, notes = 0;
  for (auto& d : sc->diags) {
    int line, col;
    lineCol(d.pos, line, col);
    std::string at = d.len > 0 && d.pos >= 0 && d.pos + d.len <= (int)text.size() ? text.substr(d.pos, d.len) : "";
    if (at.find('\n') != std::string::npos) at = at.substr(0, at.find('\n'));
    std::string fix;
    for (size_t i = 0; i < d.fixes.size() && i < 3; i++) fix += (i ? ", " : " (did you mean ") + d.fixes[i];
    if (!fix.empty()) fix += "?)";
    std::printf("%s:%d:%d: %s: %s%s%s\n", file.c_str(), line, col, d.error ? "error" : "note", d.msg.c_str(),
                at.empty() ? "" : (" [" + at + "]").c_str(), fix.c_str());
    (d.error ? errs : notes)++;
  }
  std::printf("%s: %zu statement%s, %d error%s, %d note%s\n", file.c_str(), sc->stmts.size(),
              sc->stmts.size() == 1 ? "" : "s", errs, errs == 1 ? "" : "s", notes, notes == 1 ? "" : "s");
  return errs ? 1 : 0;
}
