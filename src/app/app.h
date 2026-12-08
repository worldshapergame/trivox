#pragma once
// Application shell: window, GL context, input routing, screens and the scripted test driver.
#include <memory>
#include <string>
#include <vector>
#include <atomic>
#include <SDL3/SDL.h>
#include "gfx/renderer.h"
#include "ui/ui.h"
#include "ui/timedial.h"
#include "app/tutorials.h"
#include "world/registry.h"
#include "gen/worldgen.h"
#include "mods/mods.h"

class Game;
class NetGame;
class NetCheck;

enum class Screen { Title, Worlds, Create, Playing, Settings, Mods, Multiplayer };

struct WorldEntry { std::string dir, name; double lastPlayed = 0; };

// Background-generated previews for the world creation screen (top-down map + vertical slice).
struct GenPreview {
  GLuint mapTex = 0, sliceTex = 0;
  int mapN = 0, sliceW = 0, sliceH = 0;
  std::atomic<uint64_t> version{0};
  std::atomic<int> running{0};
  float range = 6000;          // voxels across the map
  vec2 a{-0.4f, 0.0f}, b{0.4f, 0.0f};  // slice line in map space (-0.5..0.5)
  void request(const GenParams& p, Registry& reg);
  void upload();
  struct Result { uint64_t ver; int n, sw, sh; std::vector<uint32_t> map, slice; };
  std::mutex mu;
  std::vector<Result> ready;
};

class App {
 public:
  App();
  ~App();
  bool init(int argc, char** argv);
  void quit();
  bool event(const SDL_Event& e);  // false: quit
  bool iterate();                  // false: quit

  SDL_Window* window = nullptr;
  SDL_GLContext gl = nullptr;
  Renderer ren;
  UI ui;
  Registry reg;
  ModManager mods;
  std::unique_ptr<Game> game;
  std::unique_ptr<NetGame> netGame;  // multiplayer (hosting or visiting)
  Screen screen = Screen::Title;
  Screen settingsBack = Screen::Title;
  std::string dataDir, worldsDir;
  int pw = 1280, ph = 720;  // framebuffer pixels
  // the part of the framebuffer clear of system bars, notches and gesture edges (pixels)
  Rect safeArea() const;
  int testInsets_[4] = {0, 0, 0, 0};
  float testDensity_ = 0;
  double lastTime = 0;
  bool quitting = false;

  // screens
  void drawTitle();
  void drawWorlds();
  void drawCreate();
  void drawSettings();
  void drawMods();
  void drawMultiplayer();
  void drawNetCheck(Rect panel);
  void drawPause();
  void drawUpdateNotice();          // the title screen's corner: an update on its way, or waiting to start
  std::string updateStatusText();   // Settings > Other: where updates stand, in words
  std::string tokenMsg_;            // Settings > Other: why the GitHub token pasted was not taken
  void keyEvent(int key, int mods, bool repeat);  // a key pressed (SDL keycode and modifiers)
  void drawWorldTab(Rect area);  // the pause menu's World tab: the world's clock
  int pauseTab_ = 0;
  TimeDial timeDial_;
  Tutorials tutorials_;  // the pause menu's Tutorials tab
  void drawBackground();
  void drawScreen(float dt);  // the current screen (a running game, its pause menu, or a menu screen)

  // actions
  void refreshWorlds();
  bool startWorld(const std::string& dir, const std::string& name, const GenParams& p, bool isNew);
  void leaveWorld();
  // the lines sent in the chat (Up/Down and the phone's arrows bring them back): kept from world to world and saved
  std::vector<std::string> chatHistory_;
  void keepChatHistory();
  bool reloadContent(std::string& errors);
  void importMods(const std::vector<std::string>& paths);
  void message(const std::string& m) { msg_ = m; msgUntil_ = SDL_GetTicks() / 1000.0 + 4; }

  // test driver (--test script)
  void testStep();
  bool screenshot(const std::string& path);

 private:
  std::vector<WorldEntry> worlds_;
  std::string confirmDelete_;
  // create screen state
  std::string newName_ = "New World", newSeed_;
  GenParams newParams_;
  GenPreview preview_;
  bool previewDirty_ = true;
  UI::Scroll createScroll_, modsScroll_, worldsScroll_, settingsScroll_;
  // Settings > Other > About and licences: what Trivox does with data, and the libraries' licences (wrapped once
  // for the panel's width; only the lines in view are drawn)
  bool aboutOpen_ = false;
  UI::Scroll aboutScroll_;
  UI::Scroll rulesScroll_;
  float aboutW_ = -1, aboutPx_ = -1;
  std::vector<std::pair<std::string, int>> aboutLines_;
  void drawAbout(Rect panel);
  int settingsTab_ = 0;
  int testCycle_ = -1;  // tests: the day cycle of worlds they open (-1 as saved)
  double resetArmed_ = -1;
  // PC controls (mouse look, crosshair, mouse buttons): on for desktops, off once a finger touches the screen
#if defined(__ANDROID__)
  static constexpr bool kDesktop = false;
#else
  static constexpr bool kDesktop = true;
#endif
  bool pcControls_ = kDesktop;
  bool mouseCaptured_ = false;
  bool mouseToGame() const;  // the mouse looks around and acts in the world (not a pointer)  // when Reset was tapped once (a second tap resets the tab)
  std::string msg_;
  double msgUntil_ = 0;
  bool contentDirty_ = false;
  bool textInputOn_ = false;
  // multiplayer UI
  std::string joinCode_;
  int playerMenu_ = -1;  // the player whose actions (mute, block, report, remove) are open in Play together
  void reportPlayer(int id);
  std::unique_ptr<NetCheck> netCheck_;  // Play together > Check connection
  bool showNetCheck_ = false;
  double realWaitUntil_ = 0;  // test driver: waiting in real time (netwait, sleep, waitfor)
  // test driver
  std::vector<std::string> script_;
  size_t scriptPos_ = 0;
  int waitFrames_ = 0;
  double waitUntil_ = 0;
  double waitWorld_ = 0, worldChanged_ = 0;  // waitworld: until streaming has settled
  int worldCount_ = -1;
  // lightbench: measures light work until the view (or everything) is lit at its detail
  struct Bench { bool on = false, all = false; std::string label; uint64_t t0 = 0, last = 0; double timeout = 60, minTime = 0.6;
                 uint64_t evals0 = 0, rays0 = 0, up0 = 0; std::vector<float> frames; double gpuSum = 0; int gpuN = 0; };
  Bench bench_;
  std::string shotDir_ = ".";
  struct FakePointer { int64_t id; float x0, y0, x1, y1; int frames, total; bool up; };
  std::vector<FakePointer> fakes_;
  bool testMode_ = false;
  bool testFailed_ = false;
 public:
  bool testFailed() const { return testFailed_; }
 private:
  int frameNo_ = 0;
};

extern App* g_app;
