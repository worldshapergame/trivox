#pragma once
// The pause menu's Tutorials tab: the lessons and the reference of the command language, drawn from the docs the
// game carries (data/docs/commands.md, see cmd/docs.h). Command lines are coloured as they are where you type them
// and have a Try button (the line goes to the chat). Every lesson has pictures:
//   ![scene: <line>]            what the line makes, made by running it (game/scenes.h), with the areas and places
//                               it names outlined in their colours
//   ![scene: <setup> => <line>] before and after the line
//   ![blocks: <block>; <block>] the blocks some names make (textures, shapes, mixes, turns)
//   ![diagram: <name>]          a drawing (tutorialDiagrams(): directions, units, colours, keys, phone, chains...)
// The text stays plain Markdown, so it reads the same out of the game file.
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "gfx/draw2d.h"
#include "ui/markdown.h"
#include "ui/ui.h"

class Renderer;
class Registry;
class SceneMaker;

// the drawings ![diagram: name] can show
const std::vector<std::string>& tutorialDiagrams();

class Tutorials {
 public:
  Tutorials();
  ~Tutorials();
  struct Hooks {
    std::function<void(const std::string&)> tryLine;        // Try: a line of commands to put in the chat
    std::function<bool(const std::string&)> isDefinition;   // the world's own commands (colours)
  };
  void draw(UI& ui, Renderer& ren, Registry& reg, Rect area, const Hooks& hooks);
  // pictures being made (the main thread, each frame while the tab shows); dataDir: where their little world goes
  void update(Registry& reg, const std::string& dataDir, double budgetMs);
  // show the lesson or reference page some words name ("" or nothing found: the first lesson); false: not found
  bool show(const std::string& words);
  // the world was left: the pictures and their little world go
  void release();

 private:
  struct Page {
    std::string title;
    size_t from = 0, to = 0;  // blocks [from, to)
    bool reference = false;
  };
  struct Hit { int page; size_t block; std::string text; };
  std::vector<md::Block> blocks_;
  std::vector<Page> pages_;
  int page_ = 0;
  uint32_t modsVersion_ = 0;
  size_t modsFrom_ = 0;  // where the mods' commands start in blocks_ (none: blocks_.size())
  std::unique_ptr<SceneMaker> scenes_;
  std::string scenesDir_;
  UI::Scroll scroll_, listScroll_;
  std::string search_;
  bool listOpen_ = false;    // narrow screens: the list of lessons over the page
  long scrollTo_ = -1;       // a block to bring to the top (search)
  // the page laid out at a width: where each block starts
  int layoutPage_ = -1;
  float layoutW_ = 0, layoutPx_ = 0;
  std::vector<float> ys_;
  float contentH_ = 0;
  std::unordered_map<std::string, std::vector<TextRun>> runCache_;
  std::vector<std::string> defined_;  // names the docs define (their lines colour them)

  void load();
  void syncMods();
  float drawBlock(UI& ui, Renderer& ren, Registry& reg, const md::Block& b, size_t index, float x, float y, float w, bool draw,
                  const Hooks& hooks);
  float rich(UI& ui, Registry& reg, float x, float y, float w, const std::string& text, float px, Color base, bool draw);
  float cmdLine(UI& ui, Registry& reg, float x, float y, float w, const std::string& line, float px, bool draw, const Hooks& hooks);
  const std::vector<TextRun>& runsFor(Registry& reg, const std::string& text, bool prose, const Hooks& hooks);
  float picture(UI& ui, Renderer& ren, Registry& reg, const md::Block& b, size_t index, float x, float y, float w, bool draw, const Hooks& hooks);
  float diagram(UI& ui, Renderer& ren, Registry& reg, const std::string& name, float x, float y, float w, bool draw, const Hooks& hooks);
  void drawList(UI& ui, Rect r);
  std::vector<Hit> search(const std::string& q) const;
};
