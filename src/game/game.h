#pragma once
// One running world session: world + bodies + simulation + player + HUD.
#include <memory>
#include <string>
#include <deque>
#include <functional>
#include "world/world.h"
#include "phys/bodies.h"
#include "light/lighting.h"
#include "game/worldview.h"
#include "lod/lod.h"
#include "game/player.h"
#include "ui/ui.h"
#include "gfx/scenetarget.h"

class Sim;
class CreativeMenu;

enum class ToolMode : int { Place = 0, Break = 1, Inside = 2, Grab = 3 };

struct Toast { std::string text; double until; };
struct ChatLine { std::string text; double time; };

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
  bool wantsMouseCapture() const;  // playing with no menu, chat or pause in the way
  void mouseMotion(float dx, float dy);
  void mouseButton(int button, bool down);  // SDL_BUTTON_LEFT / MIDDLE / RIGHT
  void toast(const std::string& s, double secs = 2.5);
  void addChat(const std::string& s);
  void sendChat(const std::string& msg);  // as the local player (shown here, and sent to the others)

  bool paused = false;
  bool wantsPause = false;      // HUD pause button pressed (the app shows its pause menu)
  bool chatOpen = false;
  std::string chatInput;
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
  std::unique_ptr<CreativeMenu> creative;
  uint32_t hotbar[9] = {};
  int selected = 0;
  ToolMode mode = ToolMode::Place;
  bool modeMenu = false;
  bool ready = false;           // spawn area generated
  double sessionTime = 0;
  std::deque<Toast> toasts;
  std::deque<ChatLine> chat;
  // ---- multiplayer (set by NetGame)
  std::function<void(ivec3, uint32_t)> onWorldEdit;  // a cell changed here (not one that came from the network)
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&)> onSimEdits;   // falling sand, water, fire
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&)> onBulkEdits;  // bodies coming loose / landing
  std::function<void(const std::string&)> onChatSend;
  std::function<void(int holder, const std::string&)> onRemoteToast;  // a message for another player
  std::function<void()> onClockChanged;  // the world's time was set here (the pause menu's World tab)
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
  };
  std::vector<Avatar> avatars;       // the other players
  // apply cells that came from the network (lighting, meshes; never sent on again)
  void applyRemoteEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, std::vector<ivec3>* notReady = nullptr);

  double gpuMs() const { return gpuTimer_.ms(); }  // GPU time of the last measured 3D view (< 0: none)
  int viewWidth() const { return scene_.width(); }   // the 3D view's resolution
  int viewHeight() const { return scene_.height(); }

  // actions (also used by the network host for remote players)
  bool placeAt(vec3 origin, vec3 dir, uint32_t item, ToolMode m);
  uint32_t orientedState(uint32_t item, const RayHit& h, vec3 lookDir, ivec3 target) const;

 private:
  void defaultHotbar();
  void loadPlayer();
  void savePlayer();
  void findSpawn();
  void drawHUD(UI& ui);
  void handleWorldPointers(UI& ui, WidgetId worldId);
  void tapAt(float sx, float sy);
  void updateInput(UI& ui, float dt);
  void mouseActions();  // PC controls: clicks and held buttons, at the crosshair
  bool lmb_ = false, rmb_ = false, mmb_ = false, keyZ_ = false;
  bool lmbClick_ = false, rmbClick_ = false, mmbClick_ = false;  // pressed since the last frame
  double lmbNext_ = 0, rmbNext_ = 0;   // held buttons repeat
  bool mouseGrab_ = false;             // carrying with the middle button: dropped when it is let go
  bool aimHit_ = false;                // the cell under the crosshair (outlined)
  vec3 aimMin_, aimMax_;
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
  bool arrowUp_ = false, arrowDown_ = false, arrowUpPrev_ = false, arrowDownPrev_ = false;
  vec2 stick_;
  bool chatFocused_ = false;
  float fps_ = 0;
  double lastSave_ = 0;
  std::vector<LodDraw> lodFar_, lodNear_;
  // the 3D view's resolution (Settings > Graphics > 3D resolution) and what measures it
  SceneTarget scene_;
  GpuTimer gpuTimer_;
  ResolutionAuto resAuto_;
  bool resAutoInit_ = false;
  double cpuMs_ = -1;  // CPU time of the last frame, without waiting for the display
  double lastFrameT0_ = 0;  // when the last frame started: Auto measures the real interval
};
