#pragma once
#include <algorithm>
// One running world session: world + bodies + simulation + player + HUD.
#include <memory>
#include <string>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include "world/world.h"
#include "phys/bodies.h"
#include "light/lighting.h"
#include "game/worldview.h"
#include "lod/lod.h"
#include "game/player.h"
#include "ui/ui.h"
#include "gfx/scenetarget.h"
#include "game/placepad.h"
#include "game/blast.h"
#include "game/effects.h"
#include "build/place.h"
#include "build/shaper.h"
#include "ui/cmdedit.h"
#include "cmd/cmdblocks.h"

class Sim;
class CreativeMenu;
class BuildTool;
// What placing goes by (the build tools too): loose small plants (grass tufts, flowers: a tap on them places into
// their cell), what a placed block takes the place of (air, water, gas, fire, those plants), and cells holding
// nothing but markers of framed builders (arch/framed.h)
namespace placing {
bool softPlant(const Registry& reg, uint32_t s);
bool replaceable(const Registry& reg, uint32_t s);
bool markersOnly(const Registry& reg, uint32_t s);
}  // namespace placing
class GameCmdEnv;
namespace cmd { class CommandHost; struct PreviewShape; }

// Select: an area and what is done with it (the build tools' Select; see game/buildtool.h)
enum class ToolMode : int { Place = 0, Break = 1, Inside = 2, Grab = 3, Tweak = 4, Select = 5 };
constexpr int kToolModes = 6;

struct Toast { std::string text; double until; };
// kind: -1 chat, 0 a command's information, 1 done, 2 error, 3 warning, 4 a command as typed
struct ChatLine {
  std::string text;
  double time;
  int kind = -1;
  std::vector<TextRun> runs;  // a command as typed (kind 4): its words in their colours
};

class Game {
 public:
  Game(Registry& reg, Renderer& ren);
  ~Game();
  // dir: world folder; returns false on error
  bool start(const std::string& dir, const std::string& name, const GenParams& params, bool isNew);
  void stop();  // saves
  void save();
  void frame(float dt, UI& ui);   // update + render + HUD
  void keyDown(int key, bool repeat);
  void keyUp(int key);
  void wheel(float dy);
  // PC controls: the mouse looks around and acts at the crosshair (left breaks, right places, Z held with right
  // places inside, middle held carries). The app turns them on for a mouse and off when a finger touches the screen.
  bool pcControls = false;
  bool hudHidden = false;  // (test scripts: pictures of the world alone)
  bool wantsMouseCapture() const;  // playing with no menu, chat or pause in the way
  void mouseMotion(float dx, float dy);
  void mouseButton(int button, bool down);  // SDL_BUTTON_LEFT / MIDDLE / RIGHT
  void toast(const std::string& s, double secs = 2.5);
  // a flash of light that fades out over dur seconds (explosions)
  void addFlash(vec3 pos, vec3 col, float reach, double dur);
  void addChat(const std::string& s, int kind = -1);
  void sendChat(const std::string& msg);  // as the local player (shown here, and sent to the others)

  // ---- commands (src/cmd): they run where the world is simulated (alone: here; in a shared game: the host)
  std::unique_ptr<cmd::CommandHost> cmds;
  void runCommand(const std::string& line);                 // typed here (a visitor's goes to the host)
  void runVisitorCommand(int id, const std::string& line);  // (host) a visitor's, run as that visitor
  // Undo by hand: everything one action changes (a tap, a held break, a build tool's action) is one step of the same
  // list as commands' (`undo`, `history`). Ctrl+Z / Ctrl+Y, or the phone's undo arrow. Where the world is not
  // simulated (a visitor) the host keeps the step: each message of a visitor's edits is one (see keepHand).
  void undoHand(bool redo);
  // (the host) a hand edit kept for undo in a session: the cells, what they held before and what they hold now
  void keepHand(int session, const std::vector<ivec3>& cells, const std::vector<uint32_t>& was,
                const std::vector<uint32_t>& now,
                const std::vector<std::pair<ivec3, std::shared_ptr<const cmd::CmdBlock>>>* cbWas = nullptr,
                const std::string* label = nullptr);
  // A build tool's change (game/buildtool.h): the cells' new states put into the world as one undo step named
  // label ("wall of stone"); a big one in bulk. Returns the cells changed.
  size_t buildEdit(const std::vector<std::pair<ivec3, uint32_t>>& sets, const std::string& label);
  // the build tools inside Place and Break: shapes, Face, the Build wheel
  std::unique_ptr<BuildTool> tool;
  static constexpr float kReach = 96.0f;  // voxels (32 m): taps reach far, this is creative mode
  // ---- Powers: the Build wheel's switches (Axiom's Left-Alt ones). Static is the pad's own (pad.fixed).
  struct Powers {
    bool air = false;       // Air place: with nothing nearer, a tap (or a shape's point) goes airDist from the eye
    int airDist = 9;        // (3 m; 3 to 48)
    bool replace = false;   // Place swaps the block aimed at instead of placing against it
    bool fast = false;      // a held button acts again wherever the aim moves (phone: hold, then drag)
    bool farReach = false;  // 256 voxels instead of 96
    bool noClip = true;     // flying passes through blocks (off: flying bumps into them)
  } powers;
  // Survival building (the rule "survival building"; the World tab; `building survival`): every tool and power is
  // there, only limited in reach (build::Limits::survivalReach: 15 voxels away, 32 a side, 1024 blocks and 8 copies
  // an action, a 32-voxel selection; no Far reach or No clip). A visitor learns it from the host, who checks it.
  bool buildSurvival = false;
  build::Limits limits() const {
    build::Limits L = buildSurvival ? build::Limits::survivalReach() : build::Limits::creative();
    if (!buildSurvival) L.reach = powers.farReach ? build::kFarReach : kReach;
    return L;
  }
  float reach() const { return (float)limits().reach; }  // how far the hand reaches (voxels from the eye)
  // Air place's distance as it is now (survival: within reach)
  float airDistance() const { return std::min((float)powers.airDist, reach() - 0.5f); }
  // how far a cell is for the hand: from the eye to its nearest point (a ray's hit is on it: what a tap reaches is in
  // reach)
  static float cellReach(vec3 eye, ivec3 c) { return (float)build::cellReach(eye, c); }
  // The limits' check of an action changing `sets` (cells; with `copies` copies and repeats multiplied together):
  // "" when allowed, else why not. Its reach is measured from `eye` to the nearest point of each cell (slack: that
  // many voxels more).
  std::string checkAction(const std::vector<std::pair<ivec3, uint32_t>>& sets, vec3 eye, int copies = 1,
                          float slack = 0) const;
  double handAt = -1e9;  // (sessionTime) when an action here last changed the world by hand
  // what a command did to a player (the host tells a visitor's game, which does it to its player)
  struct PlayerDo {
    enum : uint8_t { TP = 1, FLY, LOOK, GIVE } what = TP;
    vec3 pos{0, 0, 0};
    float yaw = 0, pitch = 0;
    bool on = false;
    uint32_t state = 0;
    int slot = -1;
  };
  void applyPlayerDo(const PlayerDo& d);
  std::function<void(const std::string&)> onCommandSend;                     // (visitor) a line for the host
  std::function<void(int id, const std::string&, int kind)> onCommandOutput;  // (host) a result line for a visitor
  std::function<void(int id, const PlayerDo&)> onPlayerDo;                   // (host) ...done to a visitor
  vec3 spawnPoint() const;  // where a new player starts (above the ground near 0, 0, or where spawnpoint set it)
  bool spawnSet = false;    // (spawnpoint: saved with the world)
  vec3 spawnAt{0, 0, 0};
  // ---- Tweak (the mode; PC: holding the right button on a command block, or I): a block's panel. A command
  // block's shows its commands to edit (coloured, with suggestions, several lines), when it runs, Run, and what it
  // said; any other block's shows what it is, the command that makes it (edit it and Apply), and its place as a
  // corner of the selection. On a phone the block tapped last is `there` in commands.
  struct TweakPanel {
    bool open = false;
    ivec3 cell{0, 0, 0};
    uint32_t state = 0;          // the block when it was opened
    bool isCmd = false;
    CmdEditor ed;                // the commands (several lines), or the line that makes the block
    cmd::CmdBlock data;          // the trigger and switch as the panel shows them
    cmd::CmdBlock saved;         // what the block held when the panel last read it
    bool edFocus = false;
    float logScroll = 0;
    float lastH = 0;             // how tall it was last frame (a panel only as tall as what it shows)
  } tweak;
  bool tweakThere = false;       // (phone) `there` is the block tapped last in Tweak mode
  ivec3 tweakCell{0, 0, 0};
  void openTweak(ivec3 cell);
  void closeTweak();
  // Esc while the panel is open: 1 the suggestions closed, 2 the panel closed (the app lets go of the keyboard), 0 not open
  int tweakEscape();
  // a command block's new commands, trigger or switch: here when this game simulates the world, else to the host
  void setCmdBlock(ivec3 p, const cmd::CmdBlock& b);
  std::function<void(ivec3, const cmd::CmdBlock&)> onCmdBlockSend;  // (visitor) to the host
  double cmdClock = 0;      // commands' time: it stops while the game is paused (alone)

  bool paused = false;
  bool wantsPause = false;      // HUD pause button pressed (the app shows its pause menu)
  bool chatOpen = false;
  CmdEditor chatEd;
  std::vector<cmd::PreviewShape> cmdPreview_;  // what the command being typed would touch (drawn in the world)                       // the chat's input: commands coloured as they are typed, suggestions
  std::vector<std::string> chatHistory;   // lines sent (Up/Down, PageUp/PageDown)
  std::unordered_map<std::string, int> cmdRecent;  // words used in commands, and how often (suggestions)
  void openChat(const std::string& with = "");  // T: empty; /: a command started
  void fillCompleteCtx(cmd::CompleteCtx& cx);  // what suggestions know: players, variables, what you hold and look at
  bool chatEscape();  // Esc while typing: closes the suggestions (true); false: the chat closes
  std::string name, dir;
  Registry& reg;
  Renderer& ren;
  std::unique_ptr<World> world;
  Bodies bodies;
  Lighting lighting;
  Occlusion occlusion;          // cave culling (shared by drawing and lighting)
  WorldView view;
  LodManager lod;               // distant terrain (unlimited view distance)
  Player player;
  Camera cam;
  SkyState sky;
  std::unique_ptr<Sim> sim;
  Blasts blasts;                // explosives (worked out where the simulation runs: here alone, or the host)
  std::unique_ptr<CreativeMenu> creative;
  uint32_t hotbar[9] = {};
  int selected = 0;
  ToolMode mode = ToolMode::Place;
  ToolMode modeBeforeSelect = ToolMode::Place;  // (B goes back to it)
  bool modeMenu = false;
  bool ready = false;           // spawn area generated
  double sessionTime = 0;
  std::deque<Toast> toasts;
  std::deque<ChatLine> chat;
  std::string liveTitle_, liveText_;  // a mod's faint block under the chat (game.chat_live)
  // ---- multiplayer (set by NetGame)
  std::function<void(ivec3, uint32_t)> onWorldEdit;  // a cell changed here (not one that came from the network)
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&)> onSimEdits;   // falling sand, water, fire
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&)> onBulkEdits;  // bodies coming loose / landing
  std::function<void(const std::string&)> onChatSend;
  std::function<void(int holder, const std::string&)> onRemoteToast;  // a message for another player
  std::function<void()> onClockChanged;  // the world's time was set here (the pause menu's World tab)
  std::function<bool(const std::string&)> onTutorial;  // /tutorial: the pause menu's Tutorials tab at a lesson (the app)
  // the names of the commands this world was taught (define, alias): coloured and suggested as commands. The host
  // knows them; the other players get them (setDefNames)
  std::vector<std::string> defNames;
  std::function<void()> onDefsChanged;  // (the host: send them)
  bool isDefName(const std::string& n) const { return std::binary_search(defNames.begin(), defNames.end(), n); }
  void setDefNames(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    defNames = std::move(names);
  }
  std::function<void(const BlastFx&)> onBlastFx;  // a fuse lit or a blast here (the host sends it to the others)
  // what a blast looks, sounds and feels like here: flash, fire, smoke, debris, sound, shaking, the push
  void showBlastFx(const BlastFx& fx);
  bool simulate = true;              // false on clients: the host runs falling sand and bodies
  bool shared = false;               // others play in this world: pausing (menus) does not stop it
  std::vector<vec3> extraCenters;    // host: chunks stay loaded around the other players too
  struct Avatar {
    int id = 0;
    vec3 pos;            // feet (voxels)
    float yaw = 0, pitch = 0;
    bool crouching = false, flying = false;
    std::string name;
    Color color;
    vec3 feet{0, 0, 0}, eye{0, 0, 0}, look{0, 0, -1};  // exactly (pos is smoothed for drawing)
    uint32_t held = 0;                                 // (host) the block they hold, as their last command said
    bool hasMark = false;                              // (host) their `there` on a phone (see PlayerInfo)
    ivec3 mark{0, 0, 0};
  };
  std::vector<Avatar> avatars;       // the other players
  // What a player is about to build or break, drawn as a ghost: its pattern and outline say what will happen
  // (Renderer::GhostLook), and the other players see it too (net/netgame.cpp sends it when it changes)
  struct BuildGhost {
    uint8_t look = 1;     // Renderer::GhostLook: 1 place, 2 break, 3 stamp
    ivec3 at{0, 0, 0};    // the cells are relative to it
    std::vector<std::pair<ivec3, uint32_t>> cells;
    bool hasBox = false;  // an outline around cells lo..hi (absolute)
    ivec3 lo{0, 0, 0}, hi{0, 0, 0};
    std::vector<build::Repeat> repeats;  // the build tools' repeats on (their planes, axes and copies show as guides)
    bool hasSel = false;  // a selection (Select): corner brackets around selLo..selHi (absolute)
    ivec3 selLo{0, 0, 0}, selHi{0, 0, 0};
    bool over = false;    // past a survival limit (mine only): faded, its box crossed
  };
  BuildGhost myGhost;        // mine this frame (where a tap would put the held block, what a tool shows)
  bool hasMyGhost = false;
  BuildGhost testGhost;      // (test scripts: `ghost place|break|stamp ...`) shown as a tool would show it
  bool hasTestGhost = false;
  std::unordered_map<int, BuildGhost> othersGhosts;  // the other players' (by player id), fainter, with their names
  // apply cells that came from the network (lighting, meshes; never sent on again)
  void applyRemoteEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, std::vector<ivec3>* notReady = nullptr);

  double gpuMs() const { return gpuTimer_.ms(); }  // GPU time of the last measured 3D view (< 0: none)
  int viewWidth() const { return scene_.width(); }   // the 3D view's resolution
  int viewHeight() const { return scene_.height(); }

  // actions
  bool placeAt(vec3 origin, vec3 dir, uint32_t item, ToolMode m);
  // Air place (a power): with nothing nearer than its distance (nearest: what the ray hit first), the ray stops in
  // the air there, as if on the face of the cell before it toward the eye. false: off, or something is nearer.
  bool airHit(vec3 o, vec3 d, float nearest, RayHit& out) const;
  bool replacing(uint32_t item) const;  // Replace is on and takes this block (not a framed builder: its group places it)
  // (tests) Fast: a held button swept from d0 to d1 in steps, from o; what it did (places or breaks)
  int fastSweep(vec3 o, vec3 d0, vec3 d1, int steps, bool place);
  // breaks what the ray hits: one voxel's worth (a bigger block loses just the piece in that cell), or with whole the
  // whole block (what holding does)
  bool breakAt(vec3 origin, vec3 dir, bool whole);
  bool aimsAtBigBlock(vec3 origin, vec3 dir);  // a block reaching more than one cell (a hold breaks all of it)
  // One cell's part of a placed block. Blocks are oriented by the face they are placed against (never the camera),
  // then turned, mirrored, sized and moved as the rotation pad says; one that reaches other cells comes in pieces.
  using Piece = BuildPiece;
  std::vector<Piece> placement(uint32_t item, const RayHit& h, ivec3 target, bool usePad = true) const;
  std::vector<Piece> placementAsIs(uint32_t item, const RayHit& h, ivec3 target, bool usePad) const;  // (no twin)
  uint32_t orientedState(uint32_t item, const RayHit& h, vec3 lookDir, ivec3 target) const;  // the tapped cell's piece
  bool previewPlacement(vec3 origin, vec3 dir, uint32_t item, ToolMode m, std::vector<Piece>& out, ivec3& at);
  PlacePad pad;                 // the rotation pad (Place and Inside modes)
  bool worldReadyTold_ = false;  // the mods heard world_ready
  bool padMenu = false;         // its settings (holding the pad's centre): turn step, size, offset

 private:
  void defaultHotbar();
  void loadPlayer();
  void savePlayer();
  void findSpawn();
  void drawHUD(UI& ui);
  void drawTweak(UI& ui);
  bool tweakDirty() const;
  void handleWorldPointers(UI& ui, WidgetId worldId);
  void tapAt(float sx, float sy);
  void updateInput(UI& ui, float dt);
  void mouseActions();  // PC controls: clicks and held buttons, at the crosshair
  bool placePieces(const std::vector<Piece>& pieces, bool inside, bool fixed = false);  // fixed: static blocks
  // the cells' new states put into the world, unless one would be in the player or a mod says no
  bool commitPlace(std::vector<std::pair<ivec3, uint32_t>> sets, bool fixed);
  // what one hand action changes while it runs (nested: the outermost one ends the step)
  struct HandEdit {
    int depth = 0;
    std::unordered_map<ivec3, size_t, IVec3Hash> at;
    std::vector<ivec3> cells;
    std::vector<uint32_t> was, now;
    std::vector<std::pair<ivec3, std::shared_ptr<const cmd::CmdBlock>>> cbWas;
    std::string label;  // (a build tool's: the step's name; else it is named by what changed)
  } hand_;
  struct HandScope {
    Game& g;
    explicit HandScope(Game& game) : g(game) { g.hand_.depth++; }
    ~HandScope() { g.handEnd(); }
  };
  void handSaw(ivec3 p, uint32_t was, uint32_t now);
  void handEnd();
  double undoShown_ = -1e9;  // (sessionTime) the phone's undo arrows were last used: redo shows beside undo
  void buildArches(ivec3 cell);  // (a self-building arch's builder placed there)
  void buildColumns(ivec3 cell);  // (a self-building column's block placed there)
  void buildLadders(ivec3 cell);  // (a ladder block placed there: see arch/ladderfit.h)
  void buildProfiles(ivec3 cell);  // (a self-building moulding's block placed there)
  // a framed builder (arch/framed.h) placed on what was tapped (l: a piece of it as placed at target): put where it
  // goes in its group, and its group built
  bool placeFramed(const Layer& l, ivec3 target, const RayHit& wh, vec3 dir);  // (dir: the tap's way)
  bool thicken(const RayHit& hit, uint32_t item);
  bool breakLayer(ivec3 cell, int layer, bool whole);
  // the rotation pad: its buttons above the mode button (touch), its settings panel, keys (PC: no buttons), and
  // the ghost in the world
  void drawPad(UI& ui, Rect area);
  void drawPadMenu(UI& ui, Rect avoid);
  void updatePadCells();
  void padPress(int button);
  // A carried body turns with you, a step (the pad's, 15 degrees) at a time about the vertical, and the pad turns it
  // any way while it is carried: the turn is holdBaseQ_ after holdYaw_ (radians you turned since it was picked up)
  void updateHeldTurn();
  // lights that move (see gatherDynLights)
  void gatherDynLights();
  struct BodyGlow { uint32_t version = 0; const void* look = nullptr; std::vector<std::pair<vec3, vec3>> lights; };
  std::unordered_map<uint32_t, BodyGlow> bodyGlow_;
  struct Flash { vec3 pos, col; float reach; double t0, dur; };
  std::vector<Flash> flashes_;
  double blastClock_ = 0;  // the fuses' clock (stops while the game is paused)
  Effects fx_;             // fire, sparks, debris, smoke
 public:
  // main-thread time spent on explosives (blasts, their edits, effects) per frame: the most and the sum, and frames
  double blastMsMax = 0, blastMsSum = 0;
  int blastFrames = 0;
  // the same for commands, in the frames they were busy (big fills, turns, tasks)
  double cmdMsMax = 0, cmdMsSum = 0;
  int cmdFrames = 0;
  size_t particles() const { return fx_.count(); }
 private:
  vec3 lightNear(vec3 p);  // the light around a point (what smoke there is lit by)
  // a blast's push reaches the player when its shock does (sound speed), as does the shaking
  struct Shock { vec3 pos; float reach, energy; bool nuclear; double at; };
  std::vector<Shock> shocks_;
  float shake_ = 0;        // camera shake (decays)
  uint32_t shakeSeq_ = 0;
  vec4 heldWantQ() const;
  uint32_t holdTurnBody_ = 0;
  float holdYaw_ = 0, holdLastYaw_ = 0;
  vec4 holdBaseQ_{0, 0, 0, 1}, holdSent_{0, 0, 0, 1};
  double holdTryAt_ = 0;
  int facingFace() const;
  void drawPadPreview(UI& ui, Rect r, bool frame);
  void drawGhost();
  void drawBuildGhost(const BuildGhost& g, float alpha, bool outlined = false);  // (outlined: around its cells too)
  void drawRepeatGuides(const std::vector<build::Repeat>& reps, float alpha);
  float outlinePx() const { return std::max(1.5f, (float)cam.h / 340.0f); }  // (outlines' width: pixels of the 3D view)
  Renderer::CellList padCells_;   // the held block as the pad shows it (cached)
  uint64_t padCellsKey_ = 0;
  vec3 padLo_, padHi_;
  std::vector<vec3> padPts_;      // the corners of what it fills (the preview frames these)
  bool padHoldOpened_ = false;    // the menu opened by holding the centre (its release does not reset)
  std::string padStepText_;
  float padOrbit_ = 0;            // the settings' preview, turned by dragging it
  static constexpr double kPadHold = 0.45, kGhostTime = 1.6;
  bool lmb_ = false, rmb_ = false, mmb_ = false, keyZ_ = false, keyCtrl_ = false;
  // breaking a bigger block: a click breaks the piece under it when let go, holding breaks the whole block
  bool lmbPendingBig_ = false;
  double lmbDownAt_ = 0;
  int64_t holdBrokePointer_ = -1;      // the touch whose hold broke a whole block (its release is no tap)
  static constexpr double kBreakHold = 0.45;
  vec2 holdRingAt_;                    // a touch hold breaking a whole block: where, and how far along (< 0: none)
  float holdRingK_ = -1;
  bool lmbClick_ = false, rmbClick_ = false, mmbClick_ = false;  // pressed since the last frame
  // the right button on a command block: a click places when it is let go, holding opens the block's panel
  bool rmbPendingCmd_ = false;
  double rmbDownAt_ = 0;
  ivec3 rmbCell_{0, 0, 0};
  bool rmbHeldOpen_ = false;
  bool tweakUnfocus_ = false;
  double lmbNext_ = 0, rmbNext_ = 0;   // held buttons repeat
  // Fast (a power): what a held button or finger placed or broke since it went down (never built on or dug through:
  // it acts again only where the aim moves to), and the touch sweeping (held still kFastHold first)
  std::unordered_set<ivec3, IVec3Hash> fastDone_;
  int64_t fastPointer_ = -1;
  static constexpr double kFastHold = 0.3;
  bool fastAct(vec3 o, vec3 d, bool place);
  bool mouseGrab_ = false;             // carrying with the middle button: dropped when it is let go
  bool aimHit_ = false;                // the cell under the crosshair (outlined)
  bool aimWorld_ = false;              // ...a cell of the world (not a body's)
  ivec3 aimCell_{0, 0, 0};
  vec3 aimC_[8];  // the corners of the cell under the crosshair (a turned body's cells are turned)
  // keyboard state mirrored onto the on-screen controls
  bool keyW_ = false, keyA_ = false, keyS_ = false, keyD_ = false, keyUp_ = false, keyDown_ = false;
  uint64_t lightBodiesSig_ = 0;
  // auto exposure: a few rays from the camera each frame read the light where they land (log average of the
  // last 96), and the exposure follows it slowly, as eyes adapt
  void meterExposure(float dt);
  float expLog_[96] = {};
  int expCount_ = 0;
  uint32_t expSeq_ = 0;
 public:
  float exposure = 1.0f, exposureTarget = 1.0f, exposureAvg = 1.0f;
 private:
  bool keyUpTap_ = false, keyDownTap_ = false;
  bool grabTap_ = false;  // F or the Climb button: take hold of the ladder the player touches
  bool arrowUp_ = false, arrowDown_ = false, arrowUpPrev_ = false, arrowDownPrev_ = false;
  vec2 stick_;
  bool chatFocused_ = false;
  std::unique_ptr<GameCmdEnv> cmdEnv_;
  friend class GameCmdEnv;
  friend class BuildTool;
  bool modeHeldOpened_ = false;  // (phone) holding the mode button opened the Build wheel: its release is no tap
  float fps_ = 0;
  double lastSave_ = 0;
  std::vector<LodDraw> lodFar_, lodNear_;
  // the 3D view's resolution (Settings > Graphics > 3D resolution) and what measures it
  SceneTarget scene_;
  GpuTimer gpuTimer_;
  ResolutionAuto resAuto_;
  bool resAutoInit_ = false;
  float lodScale_ = 0;  // the resolution scale the levels of distant terrain go by (LodManager::followScale)
  int lodCardsEnv_ = -1;  // TRIVOX_LOD_CARDS: levels with crossed cards whatever the setting (-1: the setting's)
  double cpuMs_ = -1;  // CPU time of the last frame, without waiting for the display
  double lastFrameT0_ = 0;  // when the last frame started: Auto measures the real interval
};
