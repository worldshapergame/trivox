#pragma once
// The command editor: a text field that understands commands. Every word is coloured as it is typed (see
// cmd/highlight.h), suggestions follow the caret, the grey rest of the line shows what comes next, and the line under
// it says what is wrong or how the command goes.
//
// PC: arrows, Home/End, Ctrl+arrows (a word at a time), Shift to select, Backspace/Delete (Ctrl: a word),
// Ctrl+A/C/X/V. Up/Down pick a suggestion and Enter takes it (with none picked, Enter sends the line); Tab completes
// the word at the caret (again: the next suggestion); Esc closes the list. On an empty line (or with the list
// closed) Up/Down, and PageUp/PageDown, go through the lines sent before.
// Phone: tap in the text to move the caret, tap a suggestion chip to take it; the Complete and Send buttons beside the
// field do what Tab and Enter do.
#include <functional>
#include <string>
#include <vector>
#include "cmd/ast.h"
#include "cmd/complete.h"
#include "ui/ui.h"

class Registry;

class CmdEditor {
 public:
  std::string text;
  size_t caret = 0, anchor = 0;  // the selection is between anchor and caret
  bool commands = false;         // every line is commands (command blocks); else only a line that starts with /
  size_t maxLen = 8000;
  std::vector<std::string>* history = nullptr;  // lines sent before, the newest last
  cmd::CompleteCtx ctx;          // what suggestions know (players, variables, what you look at)
  std::function<bool(const std::string&)> isDefinition;
  // what the text is now
  cmd::ScriptP script;
  std::vector<TextRun> runs;
  cmd::Completion comp;
  int sel = -1;                  // the picked suggestion (-1: none)

  void setText(const std::string& t, const Registry& reg);  // the caret at the end
  bool isCommand() const { return commands || (!text.empty() && text[0] == '/'); }
  // this frame's keys and typed text (while it has the focus); returns 1 when the line is sent (Enter)
  int input(UI& ui, const Registry& reg);
  void completeWord(const Registry& reg, int dir = 1);  // Tab (Shift+Tab: back)
  void accept(size_t i, const Registry& reg);           // take suggestion i
  void insertText(const std::string& s, const Registry& reg);  // as if typed (in place of the selection)
  bool escape();                 // closes the suggestions; false when they were not open
  bool listOpen() const { return !listHidden_ && !comp.items.empty() && isCommand(); }
  void refresh(const Registry& reg);  // parse again (the text, or what suggestions know, changed)

  // the field: one line, scrolled to keep the caret in view; a tap in it moves the caret
  void draw(UI& ui, WidgetId wid, Rect r, float px, bool focused);
  // PC: the suggestions as a list under (or over) the field, with an icon, the word and what it is. Returns the
  // row tapped (taken already) or -1. icon: draws a block's icon in a square
  int drawList(UI& ui, WidgetId wid, Rect field, float px, bool above, const Registry& reg,
               const std::function<void(Rect, const cmd::Suggestion&)>& icon, int rows = 8);
  // phone: the suggestions as big chips in the area (as many rows as fit); returns the chip tapped (taken) or -1
  int drawChips(UI& ui, WidgetId wid, Rect area, float px, const Registry& reg,
                const std::function<void(Rect, const cmd::Suggestion&)>& icon, float& usedH);
  // the line under the field: what is wrong, or how the command goes; returns its height
  float drawHint(UI& ui, float x, float y, float w, float px);

 private:
  int histPos_ = -1;             // which old line is shown (-1: the one being written)
  std::string histDraft_;
  int tabIdx_ = -1;              // Tab: which suggestion went in last...
  std::string tabBase_;          // ...the text before the first Tab...
  size_t tabCaret_ = 0;
  cmd::Completion tabComp_;      // ...and the suggestions then
  bool tabbing_ = false;
  bool listHidden_ = false;
  float scroll_ = 0;
  int listTop_ = 0;
  void erase(size_t a, size_t b);
  void moveCaret(size_t to, bool extend);
  void changed(const Registry& reg);
  void showHistory(int pos, const Registry& reg);
};
