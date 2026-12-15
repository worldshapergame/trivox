#pragma once
// Touch-first immediate-mode UI. Mouse is treated exactly like a finger, so the UI and controls
// are identical on PC and phones.
#include <vector>
#include <string>
#include <functional>
#include <cstdint>
#include "gfx/draw2d.h"

using WidgetId = uint64_t;
constexpr WidgetId kNoWidget = 0;

struct Pointer {
  int64_t id = 0;
  float x = 0, y = 0, sx = 0, sy = 0;  // current & start position
  float dx = 0, dy = 0;                // movement since last frame
  double startTime = 0;
  bool justPressed = true;
  bool released = false;
  bool moved = false;                  // moved beyond tap slop
  WidgetId owner = kNoWidget;
  WidgetId candidate = kNoWidget;
  uint64_t capturedFrame = 0;
  float totalDist() const { float ax = x - sx, ay = y - sy; return std::sqrt(ax * ax + ay * ay); }
};

struct KeyEv { int key = 0; int mods = 0; bool repeat = false; };  // SDL keycode and modifiers

struct Theme {
  Color panel = Color(30, 30, 36, 235);
  Color panelLight = Color(58, 58, 68, 240);
  Color button = Color(92, 92, 104);
  Color buttonHi = Color(120, 120, 140);
  Color buttonDown = Color(70, 110, 70);
  Color accent = Color(98, 168, 84);
  Color text = Color(240, 240, 240);
  Color textDim = Color(170, 170, 180);
  Color border = Color(16, 16, 20);
};

class UI {
 public:
  Draw2D d;
  Theme theme;
  float s = 2;             // pixels per UI unit
  float fontScale = 2;     // integer pixel size of one font pixel
  int sw = 0, sh = 0;      // the UI's screen: the safe area (clear of system bars, notches and gesture edges)
  int fw = 0, fh = 0;      // the whole framebuffer
  float ox = 0, oy = 0;    // where the safe area starts on the framebuffer
  // the whole framebuffer in UI coordinates (for backgrounds, and the 3D view's touch area)
  Rect full() const { return {-ox, -oy, (float)fw, (float)fh}; }
  uint64_t frame = 0;
  double time = 0;
  float guiScale = 1.0f;
  // the display's density (1 on a typical PC monitor, ~2-3.5 on phones): small text never gets smaller than this
  // many screen pixels per font pixel, so it stays readable on dense phone screens
  float density = 1.0f;
  float textMin = 1.0f;    // worked out per frame from density and fontScale
  // the mouse (pointer 1) where it last was, pressed or not (UI coordinates): what it hovers over
  bool hasHover = false;
  float hoverX = 0, hoverY = 0;

  bool init() { return d.init(); }
  // events
  void pointerDown(int64_t id, float x, float y);
  void pointerMove(int64_t id, float x, float y);
  void pointerUp(int64_t id, float x, float y);
  void textInput(const char* utf8);
  void keyPressed(int key, int mods = 0, bool repeat = false);  // SDL keycode and modifiers (while a widget has the focus)
  // the focused widget's keys and typed text since it last took them (a widget that edits text itself)
  std::vector<KeyEv> takeKeys() { std::vector<KeyEv> k; k.swap(keys_); return k; }
  std::string takeText() { std::string t; t.swap(textBuf_); return t; }
  void wheel(float x, float y, float dy) { wheelDelta_ += dy; wheelX_ = x - ox; wheelY_ = y - oy; }

  // pointer and wheel positions are framebuffer pixels; UI coordinates start at the safe area's corner
  void beginFrame(int fullW, int fullH, Rect safe, double t);
  void beginFrame(int w, int h, double t) { beginFrame(w, h, Rect{0, 0, (float)w, (float)h}, t); }
  void endFrame();

  // ids
  WidgetId id(const char* name, int idx = 0) const;
  // register rect as a hit candidate for newly pressed pointers (topmost/last registered wins)
  void hit(WidgetId wid, Rect r);
  // pointer captured by widget, or nullptr
  Pointer* owned(WidgetId wid);
  std::vector<Pointer>& pointers() { return ptrs_; }
  // true if any pointer was pressed this frame inside r (no capture)
  bool anyPress(Rect r) const;
  // blocks all hits below (registers a full-rect hit with an id that ignores input)
  void blocker(Rect r) { hit(id("__blocker", (int)(r.x * 7 + r.y * 13)), r); }

  // widgets
  bool button(WidgetId wid, Rect r, const std::string& label, bool enabled = true, bool highlighted = false);
  bool iconButton(WidgetId wid, Rect r, std::function<void(Rect)> drawIcon, bool active = false);
  bool toggle(WidgetId wid, Rect r, const std::string& label, bool& value);
  bool slider(WidgetId wid, Rect r, const std::string& label, float& value, float mn, float mx, const char* fmt = "%.2f");
  bool sliderInt(WidgetId wid, Rect r, const std::string& label, int& value, int mn, int mx, const char* fmt = "%.0f");
  bool cycle(WidgetId wid, Rect r, const std::string& label, int& value, const std::vector<std::string>& options);
  bool textField(WidgetId wid, Rect r, std::string& value, const std::string& placeholder = "", size_t maxLen = 64);
  void panel(Rect r, Color c);
  void label(float x, float y, const std::string& t, Color c, float scaleMul = 1);
  // the pixel size of a font pixel for text drawn scaleMul times the normal size (small text: never below textMin)
  float textPx(float scaleMul = 1) const;
  // text wrapped at spaces to width w; returns the height it took (lines of at least 8 units)
  // (back: a backing behind each line, for text over the 3D view)
  float paragraph(float x, float y, float w, const std::string& t, Color c, float scaleMul = 0.5f, Color back = Color(0, 0, 0, 0));
  std::vector<std::string> wrap(const std::string& t, float w, float px) const;
  void labelCentered(Rect r, const std::string& t, Color c, float scaleMul = 1);
  // vertical scroll region: returns content offset; call scrollEnd afterwards
  struct Scroll { float offset = 0, velocity = 0, contentH = 0; WidgetId dragging = 0; };
  float scrollBegin(WidgetId wid, Rect r, Scroll& sc);
  void scrollEnd(Rect r, Scroll& sc, float contentH);
  // returns true when a pointer owned by the scroll region was tapped (released without drag) at (tx,ty)
  bool scrollTapped(WidgetId wid, float& tx, float& ty);

  WidgetId focused() const { return focus_; }
  void unfocus();
  void setFocus(WidgetId w) { focus_ = w; textBuf_.clear(); keys_.clear(); pendingBackspace_ = 0; pendingEnter_ = false; }
  bool textEntryActive() const { return focus_ != kNoWidget; }
  float u(float units) const { return units * s; }

  // drag & drop payload shared between widgets
  struct Drag { bool active = false; int64_t pointerId = 0; int kind = 0; int payload = 0; float x = 0, y = 0; bool dropped = false; };
  Drag drag;

 private:
  std::vector<Pointer> ptrs_;
  std::vector<std::pair<WidgetId, Rect>> tapped_;
  WidgetId focus_ = kNoWidget;
  std::string textBuf_;
  std::vector<KeyEv> keys_;
  int pendingBackspace_ = 0;
  bool pendingEnter_ = false;
  float wheelDelta_ = 0, wheelX_ = 0, wheelY_ = 0;
  float lastWheel_ = 0;
  friend class App;
};

extern UI* g_ui;
