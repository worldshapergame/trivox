#pragma once
// Trivox commands: the documentation. data/docs/commands.md (embedded in the game byte for byte, so it can be read
// out of the game file itself) has the lessons, written by hand, and a reference made from what the game knows:
// every command with its words, phrases, flags and examples, every rule, texture, model and mix. The reference is
// made here; the tests check that the file holds what this makes (trivox_tests --docs FILE writes it).
#include <string>
#include <vector>

class Registry;

namespace cmd {

extern const char* const kDocsPath;   // "docs/commands.md" (among the embedded files)
extern const char* const kDocsTitle;  // the first line of the docs: "TRIVOX COMMAND LANGUAGE REFERENCE"
extern const char* const kRefBegin;   // the lines the made part sits between
extern const char* const kRefEnd;

// the reference part: commands (the built-in ones; mods: those mods added too), rules, triggers, textures, models,
// mixes (Markdown)
std::string referenceMarkdown(const Registry& reg, bool withMods = false);
// the commands mods added (for the Tutorials tab: they are not in the file), "" when there are none
std::string modCommandsMarkdown();
// the docs with the part between kRefBegin and kRefEnd made again (empty when the markers are missing)
std::string withReference(const std::string& doc, const Registry& reg);
// the docs as the game holds them (embedded), or "" without them
std::string docsText();

// The lessons: each "## " heading before the reference, with the words that find it (/help areas, /tutorial colours)
struct Lesson {
  std::string title;              // "Places and areas"
  std::vector<std::string> keys;  // its words, normalized ("places", "areas"...)
};
std::vector<Lesson> lessons(const std::string& doc);
// the lesson some words name best (-1: none)
int findLesson(const std::vector<Lesson>& ls, const std::string& words);

// What the docs show as commands: the lines of ```cmd blocks and of `![scene: ...]` illustrations (with the line
// number), for the tests (each must parse) and the Tutorials tab
struct DocLine { int line = 0; std::string text; bool scene = false; };
std::vector<DocLine> docCommandLines(const std::string& doc);

}  // namespace cmd
