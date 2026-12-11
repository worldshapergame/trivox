#pragma once
// The colour picker, as WorldShaper has it: a hue ring with a triangle inside that turns with the hue. Its coloured
// corner points at the hue on the ring, black and white sit on the other two corners. Drag on the ring for the hue
// and in the triangle for how light and how strong the colour is. R G B and H S V sliders and a #RRGGBB field all
// follow each other.
// H, S and V are what it holds (not R G B), so a colour taken to black or to grey keeps the hue it had: drag it back
// up and the hue is still there.
#include <cstdint>
#include <string>
#include "ui/ui.h"

struct ColourWheel {
  float h = 0, s = 1, v = 1;  // 0..1 each
  std::string hex;            // the #RRGGBB field's text (what is typed, while it is typed)

  // to and from 0xRRGGBB; a grey keeps the wheel's hue
  void set(uint32_t rgb);
  uint32_t rgb() const;

  // the ring and the triangle in r (made square, centred). A press on the ring or outside it turns the hue; a press
  // inside it sets lightness and strength, and keeps doing that for the whole drag: outside the triangle, it slides
  // along its edge. True when the colour changed.
  bool wheel(UI& ui, WidgetId wid, Rect r);
  // the sliders (R, G, B, then H, S, V) and the hex field in r, one row each of rowH with gap between. True when the
  // colour changed.
  bool fields(UI& ui, const char* idName, Rect r, float rowH, float gap);
  static int fieldRows() { return 7; }
};
