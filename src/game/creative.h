#pragma once
// Creative inventory: textures (left) and models (right) as spinning icon grids, each with its name under it (a
// search field in the header narrows both lists by name). A large preview of
// the combined block sits in the corner and can be dragged onto a hotbar slot. "Mixing" switches to three
// lists (texture A, texture B, model) and enables the mixing settings panel (mode + sliders) while the live
// preview stays visible. A colour button over each texture list opens the colour picker for that texture (a hue
// ring with a triangle, sliders, a #RRGGBB field, how the colour lies on the texture and how much of it, the last
// colours used, historical pigments).
#include <vector>
#include <string>
#include "ui/ui.h"
#include "ui/colourwheel.h"
#include "world/registry.h"

class Game;
class Renderer;

class CreativeMenu {
 public:
  bool open = false;
  void toggle() { open = !open; }
  // draws the menu; returns true while it covers the screen
  void draw(UI& ui, Game& g, Renderer& ren);
  uint32_t previewState(Registry& reg) const;
  void setSearch(const std::string& q) { search_ = q; }

  int texA = -1, texB = -1, model = -1;
  bool mixing = false, settings = false;
  int mix = MIX_NOISE;
  uint8_t p[4] = {128, 128, 128, 0};
  // the colour on texture A and on texture B (a mix's second texture), none at first
  Paint paint[2];
  // the picker: open for texture 0 (A) or 1 (B), -1 closed
  void openPicker(int slot);
  void closePicker();  // (its colour goes first among the recent ones)
  int picking() const { return picking_; }

 private:
  UI::Scroll scrollA_, scrollB_, scrollM_;
  std::string search_;
  int picking_ = -1;
  ColourWheel wheel_;
  int mode_ = PAINT_PAINT, amount_ = 255;  // what the picker gives (kept while it is closed)
  std::string swatchName_;                 // the name of the swatch last tapped (shown over the wheel)
  // The colours the preview block has: the picker's, taken at most four times a second while it is dragged, since
  // every colour a block is made with is kept for the session (65,535 at most, see Registry::internPaint)
  Paint shown_[2];
  double shownAt_ = -1;
  bool held_ = false;
  void colourButton(UI& ui, Registry& reg, Rect r, int slot);
  void picker(UI& ui, Registry& reg, Rect r);
  void grid(UI& ui, Renderer& ren, Registry& reg, Rect r, UI::Scroll& sc, const char* idName, const std::vector<int>& items, int& sel,
            bool models);
};
