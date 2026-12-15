#pragma once
// The build tools inside Place and Break: shapes (Line, Wall, Floor, Box, Ball, Prism, Circle; see build/stroke.h)
// and Face (WorldShaper's truder, build/truder.h), chosen in the Build wheel (PC: hold Left Alt; phone: hold the
// mode button, or tap the shape chip beside the pad). Single is today's tap.
//
// PC: the right button sets a shape's points one after another (start, end, height; the last one builds), the left
// button the same in Break; the point being placed follows the crosshair and the scroll wheel moves it nearer or
// further (the height: up or down). X drops an extra point there, C clears them, Esc drops the shape. Face: holding
// the right button pushes the face aimed at out, a layer at a time; holding the left pulls it in.
// Phone: hold a block a moment, then drag: the shape follows the finger; or tap the start, then the end. Then
// handles move its points (the arrows beside the one touched last step it up or down), + Point adds extra points,
// and the tick builds it (the cross drops it). Face: a tap pushes (Place) or pulls (Break) the face tapped.
//
// Carve (the Build wheel's Cells or Carve, for Break): the held block is the cutting tool, at the pad's turn, size and
// offset, sunk into what is aimed at; its exact shape is cut out (build/carve.h) instead of whole cells. A tap carves
// once (PC: the left button, held: again and again); shapes carve along their spots. Smooth Ball, Prism and Circle are
// exact either way: Place trims their edge blocks to the round solid, Break cuts it out.
//
// Repeats (the wheel's right panel): what each action does (a tap, a shape, Face, a carve) is done again by every
// repeat in turn, 4 at most: Mirror (up to three planes through a point, or one through three points at any tilt),
// Array (copies a step apart, each turned a little more if asked, or spread along a smooth curve through points,
// turning with it) and Radial (slices round an axis, upright or through two points). Their planes, axes and copies
// show in the world as fine drifting lines; the others see them too. Random takes each spot's block (a shape's
// spots, each tap) from the hotbar slots ticked, at random or in turn.
//
// What it changes is one undo step, whoever does it. Its ghost is the player's (the others see it too).
#include <cstdint>
#include <string>
#include <vector>
#include "build/carve.h"
#include "build/place.h"
#include "build/stroke.h"
#include "build/truder.h"
#include "core/math.h"
#include "ui/ui.h"
#include "world/world.h"

class Game;

// The repeats' guides in the world, as pairs of points (segments): a mirror's planes as fine grids, a radial's axis
// and its slices, an array's copies along their way; t (seconds) drifts the lines (motion) so they read as guides
void repeatGuides(const std::vector<build::Repeat>& reps, double t, bool motion, std::vector<vec3>& seg);

class BuildTool {
 public:
  explicit BuildTool(Game& g);
  // ---- what it makes
  build::Shape shape = build::Shape::Single;
  build::Shape lastShape = build::Shape::Line;  // (a tap of Alt flips between Single and it)
  build::ShapeOpts opts;
  struct FaceOpts {
    int depth = 1;                         // layers a push or pull moves (1 to 16)
    build::FacePart part = build::FacePart::Whole;
    bool overwrite = false;                // pushing out replaces what is in the way (off: only fills air)
    bool copy = false;                     // each cell pushed out copies the face's own block (off: the held block)
    bool diagonal = false;                 // cells touching at a corner are one face
  } face;
  // Break carves with the held block (its exact shape) instead of taking whole cells
  bool carve = false;
  bool carving() const { return carve && shape != build::Shape::Face; }
  void setShape(build::Shape s);
  bool shaping() const { return shape != build::Shape::Single; }
  // the tools act here: a shape or Face chosen, with PC controls or in Place or Break mode
  bool active() const;

  // ---- a shape being drawn
  bool drawing() const { return !pts_.empty(); }
  bool breaking() const { return breaking_; }
  void cancel();
  bool escape();  // Esc: the wheel or the strip closes, or the shape is dropped (true when one of them happened)
  // ---- PC
  // the mouse buttons this frame (clicks: pressed since the last frame): true when the tool took them
  bool mouse(bool lmbClick, bool rmbClick, bool lmb, bool rmb);
  bool wheel(float dy, bool ctrl);
  bool keyDown(int key, bool repeat);  // Left Alt (the wheel), X (an extra point), C (clear them): true when taken
  void keyUp(int key);
  bool wheelOpen() const { return wheelOpen_; }
  void openWheel(bool on);
  // ---- phone: a finger on the 3D view (dir: the ray through it): true when the tool took it (it does not look
  // around, and is no tap)
  bool pointer(Pointer& p, vec3 dir);
  // ---- each frame
  void update();  // the live point under the crosshair, Face held, the ghost
  // the ghost (cells relative to at); false: none (the held block's own shows)
  bool ghostCells(uint8_t& look, ivec3& at, std::vector<std::pair<ivec3, uint32_t>>& cells, bool& hasBox, ivec3& lo,
                  ivec3& hi) const;
  // the wheel, the chip and strip, handles, tick and cross, sizes (padArea: where the pad is, or would be)
  void drawHUD(UI& ui, Rect padArea, Rect modeBtn, bool touch);

  // ---- Repeats
  static constexpr int kMaxRepeats = 4;
  std::vector<build::Repeat> repeats;
  bool repeatsOn = true;  // (all of them off at once, kept)
  bool repeating() const { return repeatsOn && !repeats.empty(); }
  // the moves the repeats make of what is done (the first: none, it as it is); just that one when none are on
  std::vector<build::Move> repeatMoves() const;
  size_t repeatCount() const;  // how many that is (without working them out)
  // a new repeat where the player aims (a mirror across the way they look, an array of 3 along it, 4 slices about
  // the upright through what they aim at); false: there are 4 already
  bool addRepeat(build::Repeat::Kind k);
  void removeRepeat(int i);
  void selectRepeat(int i) { repSel_ = i; }  // (the one the wheel's panel shows opened up)
  // an array's step: a gap, and a turn about the upright through its point (each copy turned that much more)
  static build::Move arrayStep(build::D3 point, build::D3 gap, double turnDeg);
  static void arrayParts(const build::Repeat& r, build::D3& gap, double& turnDeg);
  // ---- Random from the hotbar
  bool randomOn = false, randomInTurn = false;
  uint16_t randomSlots = 0;  // (bit i: hotbar slot i is ticked)
  // the block the next tap puts down (the held one, or Random's pick); tapDone: a tap placed it (the next pick)
  uint32_t nextTapItem() const;
  void tapDone();
  // ---- a tap's change done again by the repeats (Game::placeAt and breakAt call these in the tap's undo step)
  void repeatPlace(const std::vector<BuildPiece>& ps, uint32_t item, ivec3 target);
  void repeatFramed(uint32_t item, ivec3 target, const RayHit& wh, vec3 dir);
  void repeatBreak(ivec3 cell, uint32_t was, int layer, bool whole);  // (was: the cell before the tap broke it)
  // the held block's ghost (cells relative to at) with the repeats' copies added
  void repeatGhost(ivec3 at, std::vector<std::pair<ivec3, uint32_t>>& cells) const;
  // ---- setting a repeat's points (Mirror: 3, a tilted plane; Radial: 2, its axis; Array: 2 or more, its curve):
  // the next clicks or taps set them
  bool picking() const { return pickRep_ >= 0; }
  void startPick(int rep);
  bool pickAt(vec3 o, vec3 dir);  // a point where the ray hits (the block's middle)
  bool endPick();                 // done (an Array's curve: once it has 2); false: not enough yet
  void cancelPick();
  int pickNeed() const;           // points the one being set needs (an Array: at least)
  const std::vector<build::D3>& pickPoints() const { return pickPts_; }

  // ---- tests (tour verbs) and the HUD's buttons
  // a point set as a click (PC) or a tap (phone) would set it, aimed along a ray from o
  bool pointAlong(vec3 o, vec3 dir, bool place);
  void addExtra(ivec3 c) { if (drawing()) extra_.push_back(c); }
  bool finish();  // build what is drawn (the tick); false: nothing to build
  bool faceAction(vec3 o, vec3 dir, bool place);  // Face: one push or pull at what the ray hits
  bool carveAt(vec3 o, vec3 dir);                 // Carve: the held block's shape cut out where the ray hits
  std::string lastReport;  // what the last action did ("Wall: 40 blocks"), or why it did nothing
  size_t lastCount = 0;    // cells it changed
  size_t ghostBlocks() const { return ghostBlocks_; }
  const std::vector<ivec3>& points() const { return pts_; }

 private:
  Game& g_;
  // the shape: its points as set (cells), extra points, whether it takes away
  std::vector<ivec3> pts_, extra_;
  bool breaking_ = false;
  RayHit hitA_;  // what the first point was set on (how the held block is placed)
  vec3 dirA_{0, 0, -1};
  bool pending_ = false;  // (phone) all its points are set: handles, + Point, the tick
  // the live point (PC: under the crosshair; phone: under the dragging finger)
  bool hasLive_ = false;
  ivec3 live_{0, 0, 0};
  int nearer_ = 0;  // (the scroll wheel) cells the live point is moved further (+) or nearer (-); the height: up
  // phone
  int64_t holdPtr_ = -1;  // the finger drawing a shape by holding then dragging
  bool armExtra_ = false;  // + Point: the next tap drops an extra point
  int sel_ = -1;           // the handle touched last (0.. points, 100.. extras): its arrows step it up or down
  bool stripOpen_ = false;  // the shape strip above the chip
  // Face held (PC): repeats
  double faceNext_ = 0;
  // the wheel
  bool wheelOpen_ = false, wheelHeldAlt_ = false;
  double altDownAt_ = -1;
  int wheelHover_ = -1;
  // the ghost: worked out when the stroke, the held block or the pad change
  uint64_t ghostKey_ = 0;
  std::vector<std::pair<ivec3, uint32_t>> ghost_;  // absolute cells (the nearest kGhostShow of them)
  ivec3 ghostLo_{0, 0, 0}, ghostHi_{0, 0, 0};
  bool ghostOk_ = false, ghostCut_ = false;  // (cut: more than it shows)
  std::string ghostWhy_;
  size_t ghostBlocks_ = 0;

  uint32_t held() const;
  int need() const;
  build::Stroke stroke(bool withLive) const;
  bool pick(vec3 o, vec3 dir, int which, ivec3& out, bool forPlace) const;
  void heldSource(std::vector<std::pair<ivec3, uint32_t>>& src, build::D3& mid) const;
  // the stroke's moves, done again by the repeats; false (why): more than cap
  bool repeated(std::vector<build::Move>& mv, size_t cap, std::string& why) const;
  bool workOut(bool withLive, size_t cap, std::vector<std::pair<ivec3, uint32_t>>& out, std::string& why,
               size_t& blocks) const;
  bool commit();
  bool commitFramed();
  // carving: the blocks' cutters (a bigger block's pieces once), each taken along by every move; the world's cells
  // they change, cut by each in turn (water and the like stay, as Break leaves them)
  void cutters(const std::vector<std::pair<ivec3, uint32_t>>& src, const std::vector<build::Move>& mv,
               std::vector<build::Cut>& out) const;
  bool carveCells(const std::vector<build::Cut>& cuts, size_t cap, std::vector<std::pair<ivec3, uint32_t>>& out,
                  std::string& why) const;
  // a Smooth round shape's exact solid (false: not one, or a hollow Break, which takes whole cells)
  bool exactSolid(build::Cut& solid, build::Cut& hole, bool& hollow) const;
  bool smoothPlace(const build::Cut& solid, const build::Cut& hole, bool hollow, std::vector<std::pair<ivec3, uint32_t>>& out,
                   std::string& why) const;
  bool carveStroke(std::vector<std::pair<ivec3, uint32_t>>& out, std::string& why, size_t& blocks) const;
  void startAt(vec3 o, vec3 dir, bool place);
  void fillPending();
  void report(const std::string& s, bool toast = true);
  std::string label() const;
  bool faceRegion(vec3 o, vec3 dir, build::FaceRegion& r, std::vector<ivec3>& part, RayHit& h) const;
  bool moveHandle(int k, vec3 dir);
  ivec3* handlePoint(int k);
  // Random
  uint32_t spotItem(size_t i) const;  // a shape's spot i (the held one without Random)
  std::vector<uint32_t> randomItems() const;  // the ticked slots' blocks
  uint64_t randomSeed_ = 0x9E3779B97F4A7C15ull;  // (a new one after each shape: the next one differs)
  uint32_t tapTurn_ = 0;
  // the held block (or Random's picks) at the moves: spot i of the stroke at moves i, i + spots, i + 2 spots...
  void stampSpots(const std::vector<build::Move>& mv, size_t spots, std::vector<std::pair<ivec3, uint32_t>>& out) const;
  void sourceOf(uint32_t item, std::vector<std::pair<ivec3, uint32_t>>& src, build::D3& mid) const;
  // cells moved by the repeats (their middles), the first as they are
  void repeatCells(const std::vector<ivec3>& in, std::vector<ivec3>& out) const;
  // Repeats: setting points, the one chosen in the panel
  int pickRep_ = -1;
  std::vector<build::D3> pickPts_;
  int repSel_ = -1;
  bool aimCell(ivec3& c) const;  // what the crosshair (the screen's middle) aims at, else where the player stands
  void drawRepeats(UI& ui, Rect r, bool touch);
  void drawWheel(UI& ui, bool touch);
  void drawShapeIcon(UI& ui, Rect r, build::Shape s, Color c) const;
  void drawOptions(UI& ui, Rect r);
  bool toScreen(UI& ui, vec3 p, vec2& out) const;
};
