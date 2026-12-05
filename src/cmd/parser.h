#pragma once
// Trivox commands: a line of text into statements (see ast.h), with what every word means, the errors (each with the
// word it is about and a fix when one is near) and what could be typed at each place.
#include <string>
#include <vector>
#include <functional>
#include "cmd/ast.h"

class Registry;

namespace cmd {

struct ParseOpts {
  bool chat = true;  // a chat line: may start with /
  // names the world added: definitions (define) and aliases (P5) are verbs too
  std::function<bool(const std::string&)> isDefinition;
};

ScriptP parse(const Registry& reg, const std::string& src, const ParseOpts& o = {});
// one value of the given kinds from a text alone (let: what a value is), or null; consumed: all of it was used
NodeP parseValue(const Registry& reg, const std::string& src, uint32_t kinds, bool* consumed = nullptr, ScriptP* out = nullptr);

}  // namespace cmd
