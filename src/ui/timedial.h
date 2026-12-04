#pragma once
// The pause menu's World tab clock: a ring to drag around for the time of day, around a little pixel-art scene of
// that time. Noon is at the top, midnight at the bottom, sunrise on the left and sunset on the right, so the knob
// follows the sun. Inside, the sky changes with the hour, the sun and the moon (in its phase) rise over the hills
// and set, stars come out, and the windows of a house light up at dusk and throw their light outside.
#include <cstdint>
#include <vector>
#include "gfx/gl.h"
#include "ui/ui.h"

class TimeDial {
 public:
  // Draws the dial in r (made square) and lets a pointer drag it. time, day: the world's clock; dragging past
  // midnight moves the day on (or back), so the moon's phase follows. True when the time changed.
  bool draw(UI& ui, WidgetId wid, Rect r, double& time, int64_t& day);

 private:
  static constexpr int N = 96;  // the picture's pixels across
  void paint(double time, double days, double anim);
  GLuint tex_ = 0;
  std::vector<uint32_t> px_;
};

// "Full moon", "Waxing crescent"... for a phase 0..1 (0 new, 0.5 full)
const char* moonPhaseName(float phase);
