#pragma once
// Creative inventory: textures (left) and models (right) as spinning icon grids, no names (a search field in the
// header narrows both lists by name). A large preview of
// the combined block sits in the corner and can be dragged onto a hotbar slot. "Mixing" switches to three
// lists (texture A, texture B, model) and enables the mixing settings panel (mode + sliders) while the live
// preview stays visible.
#include <vector>
#include <string>
#include "ui/ui.h"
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

 private:
  UI::Scroll scrollA_, scrollB_, scrollM_;
  std::string search_;
  void grid(UI& ui, Renderer& ren, Registry& reg, Rect r, UI::Scroll& sc, const char* idName, const std::vector<int>& items, int& sel,
            bool models);
};
