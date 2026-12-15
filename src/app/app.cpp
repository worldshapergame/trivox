#include "app/app.h"
#include "audio/audio.h"
#include <climits>
#include "net/netgame.h"
#include "net/netcheck.h"
#include "net/portmap.h"
#include "net/tcp.h"
#include <algorithm>
#include <ctime>
#include "app/settings.h"
#include "core/jobs.h"
#include "core/json.h"
#include "core/util.h"
#include "game/buildtool.h"
#include "game/creative.h"
#include "game/game.h"
#include "cmd/host.h"
#include "mods/mods.h"
#include "light/gputrace.h"
#include "gfx/shaders.h"
#include "stb_image_write.h"

App* g_app = nullptr;

namespace {
void* glProc(const char* n) { return (void*)SDL_GL_GetProcAddress(n); }

std::string sanitizeName(const std::string& s) {
  std::string r;
  for (char c : s) {
    if (isalnum((unsigned char)c) || c == '-' || c == '_') r += c;
    else if (c == ' ') r += '_';
  }
  if (r.empty()) r = "world";
  return r.substr(0, 40);
}

uint64_t parseSeed(const std::string& s) {
  if (s.empty()) return ((uint64_t)SDL_GetTicksNS() * 0x9E3779B97F4A7C15ull) >> 16;
  bool num = !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isdigit((unsigned char)c) || c == '-'; });
  if (num) return (uint64_t)std::strtoll(s.c_str(), nullptr, 10);
  return hash64(s.data(), s.size(), 7);
}

struct ParamSlider { const char* label; float GenParams::*field; float mn, mx; };
const ParamSlider kParamSliders[] = {
    {"Sea level (m)", &GenParams::seaLevel, -40, 60},     {"Height", &GenParams::heightScale, 0.2f, 3},
    {"Flatness", &GenParams::flatness, 0, 1},             {"Ground height (m)", &GenParams::flatHeight, -30, 100},
    {"Land", &GenParams::land, -0.8f, 0.8f},              {"Continent size", &GenParams::continentScale, 0.25f, 4},
    {"Mountains", &GenParams::mountains, 0, 3},           {"Roughness", &GenParams::roughness, 0, 3},
    {"Erosion", &GenParams::erosion, 0, 3},               {"Overhangs", &GenParams::overhangs, 0, 1},
    {"Biome size", &GenParams::biomeScale, 0.25f, 4},     {"Temperature", &GenParams::temperature, -1, 1},
    {"Humidity", &GenParams::humidity, -1, 1},            {"Rivers", &GenParams::rivers, 0, 3},
    {"Caves", &GenParams::caves, 0, 3},                   {"Cave size", &GenParams::caveSize, 0.3f, 3},
    {"Ores", &GenParams::ores, 0, 3},                     {"Trees", &GenParams::trees, 0, 3},
    {"Vegetation (all)", &GenParams::vegetation, 0, 3},   {"Grass", &GenParams::grass, 0, 3},
    {"Flowers", &GenParams::flowers, 0, 3},               {"Mushrooms", &GenParams::mushrooms, 0, 3},
    {"Details", &GenParams::details, 0, 3},               {"Structures", &GenParams::structures, 0, 3},
    {"Smoothing", &GenParams::smoothing, 0, 2},           {"Snow line (m)", &GenParams::snowLine, 20, 300},
    {"Beaches", &GenParams::beachWidth, 0, 3},
};
}  // namespace

// ------------------------------------------------------------------ previews
void GenPreview::request(const GenParams& p, Registry& reg) {
  uint64_t ver = ++version;
  float rng = range;
  vec2 la = a, lb = b;
  for (int pass = 0; pass < 2; pass++) {
    int n = pass == 0 ? 64 : 192, sw = pass == 0 ? 96 : 256, sh = pass == 0 ? 48 : 128;
    running++;
    g_jobs.submit(
        [this, p, &reg, ver, n, sw, sh, rng, la, lb]() {
          if (version.load() != ver) { running--; return; }
          WorldGen gen;
          gen.init(p, reg);
          Result r{ver, n, sw, sh, {}, {}};
          r.map.resize((size_t)n * n);
          for (int j = 0; j < n; j++) {
            if (version.load() != ver) { running--; return; }
            for (int i = 0; i < n; i++) {
              int x = (int)((i / (float)(n - 1) - 0.5f) * rng), z = (int)((j / (float)(n - 1) - 0.5f) * rng);
              r.map[(size_t)j * n + i] = gen.previewColor(x, z, gen.column(x, z));
            }
          }
          r.slice.resize((size_t)sw * sh);
          float sea = (float)gen.seaLevelVox();
          float top = sea + std::max(480.0f, 200.0f * p.heightScale), bottom = sea - 200.0f;
          for (int i = 0; i < sw; i++) {
            if (version.load() != ver) { running--; return; }
            float t = i / (float)(sw - 1);
            vec2 q = la + (lb - la) * t;
            int x = (int)(q.x * rng), z = (int)(q.y * rng);
            for (int j = 0; j < sh; j++) {
              int y = (int)(top - (top - bottom) * (j + 0.5f) / sh);
              r.slice[(size_t)j * sw + i] = gen.sliceColor(x, y, z);
            }
          }
          {
            std::lock_guard<std::mutex> l(mu);
            ready.push_back(std::move(r));
          }
          running--;
        },
        pass == 0 ? 3 : 4);
  }
}

void GenPreview::upload() {
  std::vector<Result> rs;
  {
    std::lock_guard<std::mutex> l(mu);
    rs.swap(ready);
  }
  for (auto& r : rs) {
    if (r.ver != version.load()) continue;
    if (!mapTex) glGenTextures(1, &mapTex);
    if (!sliceTex) glGenTextures(1, &sliceTex);
    auto up = [](GLuint t, int w, int h, const std::vector<uint32_t>& px) {
      glBindTexture(GL_TEXTURE_2D, t);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };
    // keep the fine pass if a coarse one arrives late
    if (r.n >= mapN || r.n > 64) {
      up(mapTex, r.n, r.n, r.map);
      mapN = r.n;
      up(sliceTex, r.sw, r.sh, r.slice);
      sliceW = r.sw;
      sliceH = r.sh;
    }
  }
}

// ------------------------------------------------------------------ init / shutdown
App::App() = default;
App::~App() = default;

bool App::init(int argc, char** argv) {
  g_app = this;
  int winW = 1280, winH = 720;
  bool forceES = false;
  std::string testScript, dataOverride;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--test" && i + 1 < argc) testScript = argv[++i];
    else if (a == "--shots" && i + 1 < argc) shotDir_ = argv[++i];
    else if (a == "--data" && i + 1 < argc) dataOverride = argv[++i];
    else if (a == "--size" && i + 1 < argc) sscanf(argv[++i], "%dx%d", &winW, &winH);
    else if (a == "--gles") forceES = true;
    else if (a == "--insets" && i + 1 < argc)  // left,top,right,bottom pixels: test a phone's notch / bars on a PC
      sscanf(argv[++i], "%d,%d,%d,%d", &testInsets_[0], &testInsets_[1], &testInsets_[2], &testInsets_[3]);
    else if (a == "--density" && i + 1 < argc) testDensity_ = (float)atof(argv[++i]);  // test a phone's dense screen
  }
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
  SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
  SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
    logError("SDL_Init: %s", SDL_GetError());
    return false;
  }
  g_audio.init();  // (no output device: the game plays on in silence)
#if defined(__ANDROID__)
  bool es = true;
#else
  bool es = forceES;  // --gles: run the phones' OpenGL ES 3.0 path on a PC (Mesa supports it)
#endif
  if (es) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    g_glES = true;
  } else {
    // 4.3 where the driver has it (compute shaders: GPU light tracing), else 3.3 (below)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  }
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(__ANDROID__)
  wflags |= SDL_WINDOW_FULLSCREEN;  // immersive: the status and navigation bars stay hidden until swiped in
#endif
  window = SDL_CreateWindow(TRIVOX_NAME, winW, winH, wflags);
  if (!window) {
    logError("SDL_CreateWindow: %s", SDL_GetError());
    return false;
  }
  gl = SDL_GL_CreateContext(window);
  if (!gl && !es) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    gl = SDL_GL_CreateContext(window);
  }
  if (!gl) {
    logError("GL context: %s", SDL_GetError());
    return false;
  }
  SDL_GL_MakeCurrent(window, gl);
  SDL_GL_SetSwapInterval(testScript.empty() ? 1 : 0);
  if (!glLoadFunctions(glProc)) {
    logError("missing OpenGL functions");
    return false;
  }
  glLoadOptional(glProc, [](const char* e) { return (bool)SDL_GL_ExtensionSupported(e); });
  logInfo("GL: %s / %s%s", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER),
          g_glx.timer() ? " (GPU timing)" : "");

  // folders
  if (!dataOverride.empty()) dataDir = dataOverride;
  else {
    char* pp = SDL_GetPrefPath("Trivox", "Trivox");
    dataDir = pp ? pp : "./trivox-data/";
    SDL_free(pp);
  }
  makeDirs(dataDir);
  worldsDir = pathJoin(dataDir, "worlds");
  makeDirs(worldsDir);
  g_settings.load(pathJoin(dataDir, "settings.json"));
  // game.setting(name [, value]): what mods keep, saved at once
  g_modHooks.getSetting = [](const std::string& k) {
    if (k == "player name") return g_settings.playerName;  // (read only: the name players see)
    auto it = g_settings.modSettings.find(k);
    return it == g_settings.modSettings.end() ? std::string() : it->second;
  };
  g_modHooks.setSetting = [this](const std::string& k, const std::string& v) {
    if (k == "player name") return;
    if (v.empty()) g_settings.modSettings.erase(k);
    else g_settings.modSettings[k] = v;
    g_settings.save(pathJoin(dataDir, "settings.json"));
  };
  {
    std::string hist;
    if (readTextFile(pathJoin(dataDir, "chat_history.json"), hist)) {
      Json j = Json::parse(hist);
      for (size_t i = 0; i < j.size(); i++)
        if (!j[i].str().empty()) chatHistory_.push_back(j[i].str());
    }
  }
  netStartup();

  int cores = SDL_GetNumLogicalCPUCores();
#if defined(__ANDROID__)
  // Phones: half the cores are small power-saving ones, and every busy core heats the phone, which then slows
  // its GPU too. Leave room for the main thread and the graphics driver.
  g_jobs.start(std::max(1, std::min(4, cores / 2)));
#else
  g_jobs.start(std::max(1, std::min(12, cores - 1)));
#endif

  // content: the base game is itself a Lua mod
  g_reg = &reg;
  g_mods = &mods;
  mods.init(pathJoin(dataDir, "mods"));
  std::string errors;
  if (!reloadContent(errors)) message(errors);
  if (!ui.init()) {
    logError("UI init failed");
    return false;
  }
  g_ui = &ui;
  ui.guiScale = g_settings.guiScale;
  newParams_ = GenParams();
  lastTime = SDL_GetTicks() / 1000.0;
  refreshWorlds();
  netGame = std::make_unique<NetGame>(*this);

  if (!testScript.empty()) {
    std::string text;
    if (!readTextFile(testScript, text)) { logError("cannot read test script %s", testScript.c_str()); return false; }
    script_ = strSplit(text, '\n');
    testMode_ = true;
    pcControls_ = false;  // scripts tap like fingers unless they ask for PC controls ("controls pc")
    makeDirs(shotDir_);
  }
  return true;
}

bool App::reloadContent(std::string& errors) {
  if (game) return false;
  reg.clearContent();
  reg.resetStates();
  mods.scan();
  bool ok = mods.loadAll(reg, errors);
  reg.resolveWellKnown();
  setModPatterns(reg);
  static bool rendererReady = false;
  if (!rendererReady) {
    ren.setSurface(g_settings.surface, g_settings.texDebug, g_settings.reflections);
    if (!ren.init()) { errors += "renderer init failed\n"; return false; }
    rendererReady = true;
  } else {
    ren.recompileWorld();
  }
  ren.uploadTexDefs(reg);
  // light colours: the measured average colour of each texture (glow from old style colours follows it)
  ren.measureTextures(reg, pathJoin(dataDir, "texture_colours.bin"));
  reg.refreshDerived();
  ren.uploadTexDefs(reg);
  ren.clearIconCache();
  contentDirty_ = false;
  logInfo("content: %d textures, %d models%s", reg.textureCount(), reg.modelCount(), errors.empty() ? "" : " (with errors)");
  if (!errors.empty()) logError("%s", errors.c_str());
  return ok;
}

void App::quit() {
  if (netGame && netGame->busy()) netGame->leave();
  if (game) leaveWorld();
  netGame.reset();
  PortMapper::get().shutdown();  // give the router its ports back
  g_settings.save(pathJoin(dataDir, "settings.json"));
  g_jobs.stop();
  if (gl) SDL_GL_DestroyContext(gl);
  if (window) SDL_DestroyWindow(window);
  g_audio.shutdown();
  SDL_Quit();
}

// ------------------------------------------------------------------ worlds
void App::refreshWorlds() {
  worlds_.clear();
  for (auto& d : listDir(worldsDir, true)) {
    WorldEntry e;
    e.dir = pathJoin(worldsDir, d);
    e.name = d;
    std::string text;
    if (readTextFile(pathJoin(e.dir, "world.json"), text)) {
      Json j = Json::parse(text);
      e.name = j["name"].str(d);
      e.lastPlayed = j["lastPlayed"].num(0);
    }
    worlds_.push_back(e);
  }
  std::sort(worlds_.begin(), worlds_.end(), [](const WorldEntry& a, const WorldEntry& b) { return a.lastPlayed > b.lastPlayed; });
}

bool App::startWorld(const std::string& dir, const std::string& name, const GenParams& p, bool isNew) {
  if (contentDirty_) {
    std::string err;
    reloadContent(err);
  }
  game = std::make_unique<Game>(reg, ren);
  game->chatHistory = chatHistory_;
  if (!game->start(dir, name, p, isNew)) {
    game.reset();
    message("Could not open the world");
    return false;
  }
  screen = Screen::Playing;
  return true;
}

void App::keepChatHistory() {
  if (game) chatHistory_ = game->chatHistory;
  Json j = Json::array();
  for (auto& l : chatHistory_)
    if (l.size() <= (256u << 10)) j.push(l);  // (a whole pasted build stays for this run only)
  writeTextFile(pathJoin(dataDir, "chat_history.json"), j.dump());
}

void App::leaveWorld() {
  if (netGame && netGame->busy()) netGame->leave();  // (a visit also ends here: back to the player's own mods)
  if (!game) return;
  keepChatHistory();
  game->stop();
  game.reset();
  tutorials_.release();  // (the tutorials' pictures and their little world)
  screen = Screen::Title;
  refreshWorlds();
}

void App::importMods(const std::vector<std::string>& paths) {
  std::string all;
  bool any = false;
  for (auto& p : paths) {
    std::string m;
    bool ok = mods.importFile(p, m);
    any |= ok;
    if (!ok) logError("mod import: %s", m.c_str());
    else logInfo("mod import: %s", m.c_str());
    all += (all.empty() ? "" : "; ") + (ok ? m : "Not imported: " + m);
  }
  if (any) {
    contentDirty_ = true;
    all += screen == Screen::Mods ? " (it starts when you leave this screen)" : " (it starts with the next world you open)";
  }
  message(all);
}

// ------------------------------------------------------------------ events
bool App::mouseToGame() const { return pcControls_ && game && screen == Screen::Playing && game->wantsMouseCapture(); }

bool App::event(const SDL_Event& e) {
  float sx = 1, sy = 1;
  {
    int ww, wh;
    SDL_GetWindowSize(window, &ww, &wh);
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    if (ww > 0 && wh > 0) { sx = (float)pw / ww; sy = (float)ph / wh; }
  }
  // a test script drives the game alone: someone using the computer meanwhile (a click on its window, a key) would
  // change what it shows (a click turns on the PC controls), so real input is left out; closing the window still works
  if (testMode_ && !script_.empty())
    switch (e.type) {
      case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED:
      case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_MOTION:
      case SDL_EVENT_MOUSE_WHEEL: case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT:
        return true;
      default: break;
    }
  switch (e.type) {
    case SDL_EVENT_QUIT: return false;
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
    case SDL_EVENT_TERMINATING:
      if (game) game->save(), keepChatHistory();
      g_settings.save(pathJoin(dataDir, "settings.json"));
      break;
    // fingers on a touchscreen; a laptop touchpad also reports fingers, but it moves the mouse (handled below), so
    // it neither taps the screen nor brings back the joystick
    case SDL_EVENT_FINGER_DOWN:
      if (SDL_GetTouchDeviceType(e.tfinger.touchID) != SDL_TOUCH_DEVICE_DIRECT) break;
      pcControls_ = false;  // a finger on the screen: the touch controls (until the mouse is clicked again)
      ui.pointerDown((int64_t)e.tfinger.fingerID + 16, e.tfinger.x * pw, e.tfinger.y * ph);
      break;
    case SDL_EVENT_FINGER_MOTION:
      if (SDL_GetTouchDeviceType(e.tfinger.touchID) != SDL_TOUCH_DEVICE_DIRECT) break;
      ui.pointerMove((int64_t)e.tfinger.fingerID + 16, e.tfinger.x * pw, e.tfinger.y * ph);
      break;
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
      if (SDL_GetTouchDeviceType(e.tfinger.touchID) != SDL_TOUCH_DEVICE_DIRECT) break;
      ui.pointerUp((int64_t)e.tfinger.fingerID + 16, e.tfinger.x * pw, e.tfinger.y * ph);
      break;
    // PC controls: while playing with no menu open the mouse looks around and its buttons act at the crosshair;
    // otherwise (menus, pause, chat, other screens) the left button is a pointer like a finger
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      if (e.button.which == SDL_TOUCH_MOUSEID) break;
      if (kDesktop && !pcControls_) {
        pcControls_ = true;
        if (game && screen == Screen::Playing) { game->pcControls = true; if (game->wantsMouseCapture()) break; }  // (only switches)
      }
      if (mouseToGame()) game->mouseButton(e.button.button, true);
      else if (e.button.button == SDL_BUTTON_LEFT) ui.pointerDown(1, e.button.x * sx, e.button.y * sy);
      break;
    case SDL_EVENT_MOUSE_MOTION:
      if (e.motion.which == SDL_TOUCH_MOUSEID) break;
      if (mouseToGame()) game->mouseMotion(e.motion.xrel, e.motion.yrel);
      else ui.pointerMove(1, e.motion.x * sx, e.motion.y * sy);
      break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
      if (e.button.which == SDL_TOUCH_MOUSEID) break;
      if (game) game->mouseButton(e.button.button, false);  // (a button let go after a menu opened still ends)
      if (e.button.button == SDL_BUTTON_LEFT) ui.pointerUp(1, e.button.x * sx, e.button.y * sy);
      break;
    case SDL_EVENT_MOUSE_WHEEL: {
      float mx, my;
      SDL_GetMouseState(&mx, &my);
      ui.wheel(mx * sx, my * sy, e.wheel.y);
      if (game && screen == Screen::Playing) game->wheel(e.wheel.y);
      break;
    }
    case SDL_EVENT_TEXT_INPUT: ui.textInput(e.text.text); break;
    case SDL_EVENT_KEY_DOWN: keyEvent((int)e.key.key, (int)e.key.mod, e.key.repeat); break;
    case SDL_EVENT_KEY_UP:
      if (game) game->keyUp((int)e.key.key);
      break;
    case SDL_EVENT_DROP_FILE:
      if (e.drop.data) importMods({e.drop.data});
      break;
    default: break;
  }
  return true;
}

// a key pressed: to what is being typed in (Esc: the suggestions close first, then the chat), else to the game
void App::keyEvent(int key, int mods, bool repeat) {
  ui.keyPressed(key, mods, repeat);
  bool typing = ui.textEntryActive();
  if (key == SDLK_ESCAPE || key == SDLK_AC_BACK) {
    // a block's panel: its suggestions close, then the panel (what was written is kept)
    if (game && screen == Screen::Playing && game->tweak.open) {
      if (game->tweakEscape() == 2) ui.unfocus();
      return;
    }
    if (typing) {
      if (!(game && game->chatEscape())) {
        ui.unfocus();
        if (game) game->chatOpen = false;
      }
    } else if (game && screen == Screen::Playing) {
      if (game->padMenu) game->padMenu = false;
      else if (game->creative->open) game->creative->open = false;
      else if (!game->paused && game->tool && game->tool->escape()) {}  // (the Build wheel closes, or a shape is dropped)
      else game->paused = !game->paused;
    } else if (screen != Screen::Title && screen != Screen::Playing) screen = game ? Screen::Playing : Screen::Title;
    return;
  }
  if (!typing && game && screen == Screen::Playing && !game->paused) game->keyDown(key, repeat);
}

// ------------------------------------------------------------------ frame
Rect App::safeArea() const {
  Rect full{0, 0, (float)pw, (float)ph};
  Rect r = full;
  int ww = 0, wh = 0;
  SDL_Rect sa;
  if (SDL_GetWindowSize(window, &ww, &wh) && ww > 0 && wh > 0 && SDL_GetWindowSafeArea(window, &sa) && sa.w > 0 && sa.h > 0) {
    float kx = (float)pw / ww, ky = (float)ph / wh;  // window points -> framebuffer pixels
    r = {sa.x * kx, sa.y * ky, sa.w * kx, sa.h * ky};
  }
  r.x += testInsets_[0];
  r.y += testInsets_[1];
  r.w -= testInsets_[0] + testInsets_[2];
  r.h -= testInsets_[1] + testInsets_[3];
  // never let a bad report shrink the UI to nothing
  if (r.w < pw * 0.5f || r.h < ph * 0.5f) r = full;
  return r;
}

bool App::iterate() {
  double now = SDL_GetTicks() / 1000.0;
  float dt = (float)std::min(0.1, now - lastTime);
  if (testMode_) dt = 1.0f / 30.0f;
  lastTime = now;
  frameNo_++;
  if (testMode_) testStep();
  if (quitting) return false;
  g_jobs.runMainQueue(0.006);
  if (g_jobs.threadCount() == 0) g_jobs.runInline(0.008);
  SDL_GetWindowSizeInPixels(window, &pw, &ph);
  ui.guiScale = g_settings.guiScale;
  {
    float ds = SDL_GetWindowDisplayScale(window);
    ui.density = testDensity_ > 0 ? testDensity_ : (ds > 0 ? ds : 1.0f);
  }
  ui.beginFrame(pw, ph, safeArea(), now);
  glViewport(0, 0, pw, ph);
  ren.syncMaterials(reg);  // new block states (icons, mixing) need their material rows on the GPU
  ren.setSurface(g_settings.surface, g_settings.texDebug, g_settings.reflections);

  if (game) game->pcControls = pcControls_;
  {
    // the mouse is captured (hidden, moves the view) while it looks around; test runs never capture it
    bool capture = !testMode_ && mouseToGame();
    if (capture != mouseCaptured_) {
      SDL_SetWindowRelativeMouseMode(window, capture);
      mouseCaptured_ = capture;
    }
  }
  if (netGame) netGame->update(dt);
  drawScreen(dt);
  if (!msg_.empty() && now < msgUntil_) {
    float tw = ui.d.textWidth(msg_, ui.fontScale);
    Rect r{ui.sw * 0.5f - tw * 0.5f - ui.u(6), ui.sh - ui.u(64), tw + ui.u(12), ui.u(16)};
    ui.d.rect(r, Color(0, 0, 0, 180));
    ui.labelCentered(r, msg_, ui.theme.text);
  }
  // fake pointers of the test driver are drawn so screenshots show taps
  if (testMode_)
    for (auto& p : ui.pointers()) ui.d.ring(p.x, p.y, ui.u(6), ui.u(1), Color(255, 60, 60, 220));
  ui.endFrame();

  bool wantText = ui.textEntryActive();
  if (wantText != textInputOn_) {
    textInputOn_ = wantText;
    if (wantText) SDL_StartTextInput(window);
    else SDL_StopTextInput(window);
  }
  if (testMode_ && !script_.empty()) {
    // screenshot requests are taken after the frame is complete
  }
  SDL_GL_SwapWindow(window);
  return !quitting;
}

// ------------------------------------------------------------------ screens
void App::drawScreen(float dt) {
  if (screen == Screen::Playing && game) {
    if (game->wantsPause) { game->wantsPause = false; game->paused = true; }
    if (!game->onTutorial)
      game->onTutorial = [this](const std::string& words) {  // /tutorial: the pause menu's Tutorials tab at that lesson
        tutorials_.show(words);
        pauseTab_ = 2;
        game->paused = true;
        return true;
      };
    game->frame(dt, ui);
    if (game->paused) drawPause();
    return;
  }
  if (game && game->shared) {
    // menus opened from the pause menu of a world others play in: it keeps going (and shows) behind them
    game->paused = true;
    game->frame(dt, ui);
    ui.d.rect(ui.full(), Color(0, 0, 0, 90));
    ui.blocker(ui.full());
  } else {
    glClearColor(0.45f, 0.62f, 0.85f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    drawBackground();
  }
  switch (screen) {
    case Screen::Title: drawTitle(); break;
    case Screen::Worlds: drawWorlds(); break;
    case Screen::Create: drawCreate(); break;
    case Screen::Settings: drawSettings(); break;
    case Screen::Mods: drawMods(); break;
    case Screen::Multiplayer: drawMultiplayer(); break;
    default: screen = Screen::Title; break;
  }
}

void App::drawBackground() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  ui.d.gradientRect(ui.full(), Color(92, 142, 210), Color(186, 214, 236));
  // a few slowly spinning blocks
  static const char* tex[] = {"grass", "stone_bricks", "planks_oak", "glass", "roof_tiles", "lamp_warm"};
  static const char* models[] = {"full", "full", "stairs", "full", "wedge", "lantern"};
  ren.beginIcons(pw, ph);
  for (int i = 0; i < 6; i++) {
    int t = reg.textureId(tex[i]), m = reg.modelId(models[i]);
    if (t < 0 || m < 0) continue;
    float sz = ui.u(46);
    float x = W * (0.08f + 0.168f * i), y = H * 0.78f + std::sin((float)ui.time * 0.7f + i) * ui.u(6);
    ren.drawStateIcon(ui.d, {x - sz / 2, y - sz / 2, sz, sz}, reg.simple(m, t), (float)ui.time * 0.4f + i, 0.45f);
  }
}

void App::drawTitle() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  float ts = std::max(2.0f, std::floor(ui.fontScale * 3));
  ui.d.textCentered({0, H * 0.10f, W, ui.u(40)}, TRIVOX_NAME, ts, Color(255, 255, 255));
  ui.labelCentered({0, H * 0.10f + ui.u(38), W, ui.u(12)}, "creative voxel sandbox", Color(235, 240, 250), 0.75f);
  float bw = ui.u(170), bh = ui.u(26), x = W * 0.5f - bw * 0.5f, y = H * 0.33f;
  if (ui.button(ui.id("t_play"), {x, y, bw, bh}, "Play")) { refreshWorlds(); screen = Screen::Worlds; }
  y += bh + ui.u(6);
  if (ui.button(ui.id("t_mp"), {x, y, bw, bh}, "Play together")) screen = Screen::Multiplayer;
  y += bh + ui.u(6);
  if (ui.button(ui.id("t_mods"), {x, y, bw, bh}, "Mods")) screen = Screen::Mods;
  y += bh + ui.u(6);
  if (ui.button(ui.id("t_set"), {x, y, bw, bh}, "Settings")) { settingsBack = Screen::Title; screen = Screen::Settings; }
#if !defined(__ANDROID__)
  y += bh + ui.u(6);
  if (ui.button(ui.id("t_quit"), {x, y, bw, bh}, "Quit")) quitting = true;
#endif
  ui.label(ui.u(4), H - ui.u(10), "v" TRIVOX_VERSION, Color(255, 255, 255, 180), 0.5f);
}

void App::drawWorlds() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  Rect panel{W * 0.5f - ui.u(200), ui.u(10), ui.u(400), H - ui.u(20)};
  ui.panel(panel, ui.theme.panel);
  ui.labelCentered({panel.x, panel.y + ui.u(4), panel.w, ui.u(16)}, "Worlds", ui.theme.text);
  Rect list{panel.x + ui.u(6), panel.y + ui.u(24), panel.w - ui.u(12), panel.h - ui.u(62)};
  float off = ui.scrollBegin(ui.id("w_scroll"), list, worldsScroll_);
  float rowH = ui.u(30), y = list.y - off;
  for (size_t i = 0; i < worlds_.size(); i++, y += rowH + ui.u(3)) {
    auto& w = worlds_[i];
    Rect row{list.x, y, list.w - ui.u(4), rowH};
    ui.d.rect(row, Color(255, 255, 255, 18));
    ui.label(row.x + ui.u(6), row.y + ui.u(5), w.name, ui.theme.text);
    if (w.lastPlayed > 0) {
      time_t t = (time_t)w.lastPlayed;
      char buf[64];
      strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", localtime(&t));
      ui.label(row.x + ui.u(6), row.y + ui.u(17), buf, ui.theme.textDim, 0.5f);
    }
    if (confirmDelete_ == w.dir) {
      if (ui.button(ui.id("w_delyes", (int)i), {row.r() - ui.u(150), row.y + ui.u(3), ui.u(70), rowH - ui.u(6)}, "Delete!")) {
        removeTree(w.dir);
        confirmDelete_.clear();
        refreshWorlds();
        break;
      }
      if (ui.button(ui.id("w_delno", (int)i), {row.r() - ui.u(76), row.y + ui.u(3), ui.u(72), rowH - ui.u(6)}, "Keep")) confirmDelete_.clear();
    } else {
      if (ui.button(ui.id("w_play", (int)i), {row.r() - ui.u(150), row.y + ui.u(3), ui.u(70), rowH - ui.u(6)}, "Play")) {
        std::string text;
        GenParams p;
        if (readTextFile(pathJoin(w.dir, "world.json"), text)) p.fromJson(Json::parse(text)["params"]);
        startWorld(w.dir, w.name, p, false);
        ui.scrollEnd(list, worldsScroll_, 0);
        return;
      }
      if (ui.button(ui.id("w_del", (int)i), {row.r() - ui.u(76), row.y + ui.u(3), ui.u(72), rowH - ui.u(6)}, "Delete")) confirmDelete_ = w.dir;
    }
  }
  if (worlds_.empty()) ui.labelCentered({list.x, list.y + ui.u(20), list.w, ui.u(12)}, "No worlds yet", ui.theme.textDim);
  ui.scrollEnd(list, worldsScroll_, (rowH + ui.u(3)) * worlds_.size());
  float by = panel.b() - ui.u(32);
  if (ui.button(ui.id("w_back"), {panel.x + ui.u(6), by, ui.u(120), ui.u(26)}, "Back")) screen = Screen::Title;
  if (ui.button(ui.id("w_new"), {panel.r() - ui.u(166), by, ui.u(160), ui.u(26)}, "Create new world", true, true)) {
    newParams_ = GenParams();
    newSeed_.clear();
    newName_ = "World " + std::to_string(worlds_.size() + 1);
    previewDirty_ = true;
    screen = Screen::Create;
  }
}

void App::drawCreate() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  Rect panel{ui.u(6), ui.u(6), W - ui.u(12), H - ui.u(12)};
  ui.panel(panel, ui.theme.panel);
  float lw = std::min(ui.u(230), panel.w * 0.42f);
  Rect left{panel.x + ui.u(6), panel.y + ui.u(6), lw, panel.h - ui.u(44)};
  float rowH = ui.u(22), gap = ui.u(4);
  // name + seed + preset
  float y = left.y;
  ui.textField(ui.id("c_name"), {left.x, y, lw, rowH}, newName_, "World name", 40);
  y += rowH + gap;
  if (ui.textField(ui.id("c_seed"), {left.x, y, lw, rowH}, newSeed_, "Seed (empty = random)", 40) && !newSeed_.empty()) {
    newParams_.seed = parseSeed(newSeed_);
    previewDirty_ = true;
  }
  y += rowH + gap;
  int preset = newParams_.preset;
  if (ui.cycle(ui.id("c_preset"), {left.x, y, lw, rowH}, "Preset", preset, {"Default", "Amplified", "Islands", "Caves", "Flat"})) {
    uint64_t seed = newParams_.seed;
    newParams_ = GenParams();
    newParams_.applyPreset(preset);
    newParams_.preset = preset;
    newParams_.seed = seed;
    previewDirty_ = true;
  }
  y += rowH + gap;
  Rect sl{left.x, y, lw, left.b() - y};
  float off = ui.scrollBegin(ui.id("c_scroll"), sl, createScroll_);
  float yy = sl.y - off;
  {
    // the land's biome: mixed by climate, or one for all of it
    std::vector<std::string> names{"Mixed"};
    int cur = 0;
    for (int i = 0; i < kLandBiomeCount; i++) {
      names.push_back(kBiomeNames[kLandBiomes[i]]);
      if (newParams_.biome == (int)kLandBiomes[i]) cur = i + 1;
    }
    if (ui.cycle(ui.id("c_biome"), {sl.x, yy, sl.w - ui.u(4), rowH}, "Biome", cur, names)) {
      newParams_.biome = cur == 0 ? -1 : (int)kLandBiomes[cur - 1];
      previewDirty_ = true;
    }
    yy += rowH + gap;
  }
  int idx = 0;
  for (auto& ps : kParamSliders) {
    if (ps.field == &GenParams::flatHeight && newParams_.flatness <= 0) continue;  // (only means something then)
    float v = newParams_.*(ps.field);
    if (ui.slider(ui.id("c_sl", idx), {sl.x, yy, sl.w - ui.u(4), rowH}, ps.label, v, ps.mn, ps.mx)) {
      newParams_.*(ps.field) = v;
      previewDirty_ = true;
    }
    yy += rowH + gap;
    idx++;
  }
  ui.scrollEnd(sl, createScroll_, yy + off - sl.y);

  // live previews: top-down map (drag to set the slice line) + vertical slice
  Rect right{left.r() + ui.u(8), panel.y + ui.u(6), panel.r() - left.r() - ui.u(14), panel.h - ui.u(44)};
  float mapSize = std::min(right.w, right.h * 0.64f);
  Rect map{right.x + (right.w - mapSize) * 0.5f, right.y, mapSize, mapSize};
  Rect slice{right.x, map.b() + ui.u(6), right.w, right.b() - map.b() - ui.u(6)};
  if (previewDirty_ && preview_.running.load() == 0) {
    preview_.request(newParams_, reg);
    previewDirty_ = false;
  } else if (previewDirty_ && preview_.running.load() > 0) {
    // newer request cancels the running one at its next row
    preview_.request(newParams_, reg);
    previewDirty_ = false;
  }
  preview_.upload();
  ui.d.rect(map, Color(0, 0, 0, 120));
  if (preview_.mapTex) ui.d.image(map, preview_.mapTex);
  WidgetId mid = ui.id("c_map");
  ui.hit(mid, map);
  if (Pointer* p = ui.owned(mid)) {
    if (p->moved) {
      preview_.a = vec2((p->sx - map.x) / map.w - 0.5f, (p->sy - map.y) / map.h - 0.5f);
      preview_.b = vec2(clampf((p->x - map.x) / map.w, 0, 1) - 0.5f, clampf((p->y - map.y) / map.h, 0, 1) - 0.5f);
      if (p->released) previewDirty_ = true;
    }
  }
  {
    // slice line on the map
    vec2 a(map.x + (preview_.a.x + 0.5f) * map.w, map.y + (preview_.a.y + 0.5f) * map.h);
    vec2 b(map.x + (preview_.b.x + 0.5f) * map.w, map.y + (preview_.b.y + 0.5f) * map.h);
    int n = 40;
    for (int i = 0; i <= n; i++) {
      vec2 q = a + (b - a) * (i / (float)n);
      ui.d.rect({q.x - ui.u(0.7f), q.y - ui.u(0.7f), ui.u(1.4f), ui.u(1.4f)}, Color(255, 60, 60));
    }
    ui.d.circle(map.cx(), map.cy(), ui.u(2), Color(255, 255, 255));  // spawn
  }
  float km = preview_.range / VOXELS_PER_METER / 1000.0f;
  ui.label(map.x + ui.u(3), map.y + ui.u(3), strFormat("%.1f km", km), Color(255, 255, 255), 0.5f);
  if (ui.button(ui.id("c_zin"), {map.r() - ui.u(42), map.y + ui.u(2), ui.u(20), ui.u(18)}, "+")) {
    preview_.range = std::max(750.0f, preview_.range * 0.5f);
    previewDirty_ = true;
  }
  if (ui.button(ui.id("c_zout"), {map.r() - ui.u(21), map.y + ui.u(2), ui.u(20), ui.u(18)}, "-")) {
    preview_.range = std::min(96000.0f, preview_.range * 2.0f);
    previewDirty_ = true;
  }
  ui.d.rect(slice, Color(0, 0, 0, 120));
  if (preview_.sliceTex) ui.d.image(slice, preview_.sliceTex);
  if (preview_.running.load() > 0) ui.label(slice.x + ui.u(3), slice.y + ui.u(3), "updating...", Color(255, 255, 255), 0.5f);

  float by = panel.b() - ui.u(32);
  if (ui.button(ui.id("c_back"), {panel.x + ui.u(6), by, ui.u(110), ui.u(26)}, "Back")) screen = Screen::Worlds;
  if (ui.button(ui.id("c_go"), {panel.r() - ui.u(146), by, ui.u(140), ui.u(26)}, "Create", true, true)) {
    if (newSeed_.empty()) newParams_.seed = parseSeed("");
    std::string base = sanitizeName(newName_), dir = pathJoin(worldsDir, base);
    for (int k = 2; fileExists(dir); k++) dir = pathJoin(worldsDir, base + "_" + std::to_string(k));
    startWorld(dir, newName_, newParams_, true);
  }
}

// what Trivox does with data (the same as the privacy policy's summary)
static const char* kPrivacy =
    "Trivox has no accounts, ads or tracking, and collects no personal data: worlds, settings and mods stay on this "
    "device. When you play together, devices connect to each other directly. To find each other they send short "
    "notes through public relays, sealed with a key that comes from the room code, so the relays cannot read them. "
    "Everything the players then send each other (chat, the world, edits) is encrypted with a key that comes from "
    "the room code too, so only the players in the game can read it. The other players, the relays and the servers "
    "that tell a device its own address (STUN) see your device's internet address, as in any game where devices "
    "connect directly.";

// The rules everyone agrees to before playing together (Play's rules for content users make require them, apart
// from the privacy policy). A change that matters gets a new version, and everyone is asked again.
static const int kRulesVersion = 1;
static const char* kRules =
    "These rules cover everything you share with other players: chat, your name, what you build in a shared world "
    "and the mods your games use.\n"
    "Not allowed:\n"
    "- harassing, bullying or threatening anyone;\n"
    "- hate against people for who they are (race, ethnicity, nationality, religion, disability, sex, gender, sexual "
    "orientation, age or anything like it);\n"
    "- sexual content of any kind, and anything at all that sexualises children;\n"
    "- violent extremism, or urging anyone to hurt themselves or others;\n"
    "- other people's personal details (addresses, phone numbers, photos and the like);\n"
    "- scams, spam, or pretending to be someone else;\n"
    "- anything else that is illegal.\n"
    "If someone breaks them: mute or block them, or report them, under Play together > Players. A host can also "
    "remove them from the game. A report goes to Trivox's makers by email, with the player's last chat lines; it is "
    "read and answered, and passed on to the authorities where someone may be in danger or the law requires it. "
    "Trivox keeps no chat and has no accounts, so a report is all there is to go on.\n"
    "Players who break the rules can be removed, blocked and reported by anyone they play with.";

void App::drawAbout(Rect panel) {
  ui.labelCentered({panel.x, panel.y + ui.u(4), panel.w, ui.u(14)}, "About Trivox", ui.theme.text);
  Rect list{panel.x + ui.u(6), panel.y + ui.u(24), panel.w - ui.u(12), panel.h - ui.u(60)};
  float w = list.w - ui.u(6), mul = 0.62f, px = ui.textPx(mul), lineH = std::max(10 * px, ui.u(8));
  if (aboutW_ != w || aboutPx_ != px) {
    aboutW_ = w;
    aboutPx_ = px;
    aboutLines_.clear();
    auto add = [&](const std::string& text, int kind) {  // kind 0 text, 1 heading, 2 licence text
      for (auto& raw : strSplit(text, '\n')) {
        std::string t = strTrim(raw);
        if (t.empty()) { aboutLines_.push_back({"", kind}); continue; }
        for (auto& l : ui.wrap(t, w, px)) aboutLines_.push_back({l, kind});
      }
    };
    add(std::string("Trivox ") + TRIVOX_VERSION, 1);
    add("", 0);
    add("Privacy", 1);
    add(kPrivacy, 0);
    add("", 0);
    add("Play together rules", 1);
    add(kRules, 0);
    add("", 0);
    add("Trivox is made with these libraries, each under its own licence:", 0);
    for (auto& path : embeddedList("licenses/")) {
      size_t n = 0;
      const uint8_t* d = embeddedFile(path, &n);
      std::string text(reinterpret_cast<const char*>(d), n);
      size_t nl = text.find('\n');
      add("", 0);
      add(text.substr(0, nl), 1);
      add(nl == std::string::npos ? "" : text.substr(nl + 1), 2);
    }
  }
  float off = ui.scrollBegin(ui.id("ab_scroll"), list, aboutScroll_);
  float y = list.y - off;
  for (auto& l : aboutLines_) {
    if (!l.first.empty() && y + lineH > list.y && y < list.b())
      ui.label(list.x, y, l.first, l.second == 1 ? ui.theme.text : l.second == 2 ? ui.theme.textDim : Color(220, 220, 210), l.second == 1 ? 0.75f : mul);
    y += l.second == 1 ? std::max(lineH, 10 * ui.textPx(0.75f)) + ui.u(2) : lineH;
  }
  ui.scrollEnd(list, aboutScroll_, y + off - list.y);
  if (ui.button(ui.id("ab_back"), {panel.x + ui.u(6), panel.b() - ui.u(32), ui.u(120), ui.u(26)}, "Back")) aboutOpen_ = false;
}

void App::drawSettings() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  Rect panel{W * 0.5f - ui.u(190), ui.u(8), ui.u(380), H - ui.u(16)};
  ui.panel(panel, ui.theme.panel);
  if (aboutOpen_) { drawAbout(panel); return; }
  ui.labelCentered({panel.x, panel.y + ui.u(4), panel.w, ui.u(14)}, "Settings", ui.theme.text);
  // tabs
  static const char* kTabs[3] = {"Graphics", "Controls", "Other"};
  float tw = (panel.w - ui.u(12) - ui.u(8)) / 3;
  for (int t = 0; t < 3; t++) {
    Rect tr{panel.x + ui.u(6) + t * (tw + ui.u(4)), panel.y + ui.u(20), tw, ui.u(20)};
    if (ui.button(ui.id(kTabs[t]), tr, kTabs[t], true, settingsTab_ == t) && settingsTab_ != t) {
      settingsTab_ = t;
      settingsScroll_ = {};
      resetArmed_ = -1;
    }
  }
  Rect list{panel.x + ui.u(6), panel.y + ui.u(46), panel.w - ui.u(12), panel.h - ui.u(82)};
  float off = ui.scrollBegin(ui.id("s_scroll"), list, settingsScroll_);
  float y = list.y - off, rowH = ui.u(22), gap = ui.u(4), w = list.w - ui.u(6);
  auto& s = g_settings;
  if (settingsTab_ == 0) {
    ui.sliderInt(ui.id("s_rd"), {list.x, y, w, rowH}, "Render distance (chunks)", s.renderDistance, 3, 24);
    y += rowH + gap;
    {
      // the 3D view drawn with fewer pixels than the screen and stretched over it; the interface stays sharp
      float aw = ui.u(64);
      int pct = (int)std::lround(s.resScale * 100);
      std::string rl = strFormat("3D resolution: %d%%", pct);
      if (ui.sliderInt(ui.id("s_res"), {list.x, y, w - aw - gap, rowH}, rl, pct, 40, 100, "")) {
        s.resScale = (float)pct / 100.0f;
        s.resAuto = false;
      }
      if (ui.button(ui.id("s_resa"), {list.x + w - aw, y, aw, rowH}, s.resAuto ? "Auto: on" : "Auto", true, s.resAuto))
        s.resAuto = !s.resAuto;
      y += rowH + ui.u(2);
      y += ui.paragraph(list.x, y, w, s.resAuto ? "Auto: as sharp as keeps 60 fps" : "Lower is faster on phones. Auto picks the sharpest that keeps 60 fps", ui.theme.textDim) + gap;
    }
    ui.cycle(ui.id("s_lm"), {list.x, y, w, rowH}, "Lighting", s.lightMode, {"Shadows", "Path traced"});
    y += rowH + gap;
    ui.cycle(ui.id("s_lq"), {list.x, y, w, rowH}, "Light quality", s.lightQuality, {"Low", "Medium", "High", "Unlimited"});
    y += rowH + ui.u(2);
    if (s.lightQuality == 3)
      y += ui.paragraph(list.x, y, w, "Unlimited: path-traced light keeps getting smoother while there is nothing else to light", ui.theme.textDim);
    y += gap;
    // light detail: N x N light texels per voxel face; Auto keeps it as high as the device holds 60 fps with
    float aw = ui.u(64);
    std::string dl = strFormat("Light detail: %dx%d per face", s.lightDetail, s.lightDetail);
    if (ui.sliderInt(ui.id("s_ld"), {list.x, y, w - aw - gap, rowH}, dl, s.lightDetail, 1, Lighting::kMaxDetail, "")) s.lightDetailAuto = false;
    if (ui.button(ui.id("s_lda"), {list.x + w - aw, y, aw, rowH}, s.lightDetailAuto ? "Auto: on" : "Auto", true, s.lightDetailAuto))
      s.lightDetailAuto = !s.lightDetailAuto;
    y += rowH + ui.u(2);
    y += ui.paragraph(list.x, y, w,
                      s.lightDetailAuto ? "Auto: as much detail as keeps 60 fps; more when fewer faces are in view"
                                        : "Finer light and shadow on each face. Auto picks the most that keeps 60 fps",
                      ui.theme.textDim) +
         gap;
#if !defined(__ANDROID__)
    {
      // path tracing on the graphics card: the CPU's cores are left to generating and meshing chunks
      bool can = g_glx.compute() && !(game && game->lighting.gpuFailed());
      ui.toggle(ui.id("s_gpul"), {list.x, y, w, rowH}, "GPU light tracing", s.gpuLight);
      y += rowH + ui.u(2);
      const char* gt = !can ? "Not available with this graphics card or driver (needs OpenGL 4.3): the CPU traces light"
                       : s.lightMode != 1 ? "Used with path-traced lighting"
                                          : "Light rays are traced on the graphics card, so light appears much faster and the CPU stays free for loading chunks";
      y += ui.paragraph(list.x, y, w, gt, ui.theme.textDim) + gap;
    }
#endif
    ui.cycle(ui.id("s_surf"), {list.x, y, w, rowH}, "Surface depth", s.surface, {"Flat", "Shaded", "Parallax"});
    y += rowH + ui.u(2);
    y += ui.paragraph(list.x, y, w,
                      s.surface == 0   ? "Flat textures: the fastest"
                      : s.surface == 1 ? "Bricks, stones and boards are shaded by their relief: edges catch the light, gaps are darker"
                                       : "Shaded relief, and the gaps of bricks, tiles and boards look deep when seen at an angle",
                      ui.theme.textDim) +
         gap;
    if (s.surface > 0) {
      ui.cycle(ui.id("s_refl"), {list.x, y, w, rowH}, "Reflections", s.reflections, {"Sky only", "Near", "Far"});
      y += rowH + ui.u(2);
      y += ui.paragraph(list.x, y, w,
                        s.reflections == 0   ? "Smooth surfaces reflect the sky, and the light around them where it is covered"
                        : s.reflections == 1 ? "Water, glass, ice, polished stone and metal reflect the blocks around them, as they are lit"
                                             : "Water, glass, ice, polished stone and metal reflect the world up to about 60 blocks away",
                        ui.theme.textDim) +
           gap;
    }
    ui.toggle(ui.id("s_lod"), {list.x, y, w, rowH}, "Unlimited view distance", s.lod);
    y += rowH + gap;
    if (s.lod) {
      // past the chunks, the terrain is drawn as voxels twice as big every time the distance doubles
      static const int kKm[8] = {2, 4, 8, 16, 32, 64, 128, 256};
      int ki = 0;
      while (ki < 7 && kKm[ki] < s.lodKm) ki++;
      ui.cycle(ui.id("s_lodkm"), {list.x, y, w, rowH}, "View distance", ki,
               {"2 km", "4 km", "8 km", "16 km", "32 km", "64 km", "128 km", "256 km"});
      s.lodKm = kKm[ki];
      y += rowH + gap;
      ui.cycle(ui.id("s_loddet"), {list.x, y, w, rowH}, "Distant detail", s.lodDetail, {"Low", "Medium", "High", "Ultra"});
      y += rowH + ui.u(2);
      y += ui.paragraph(list.x, y, w,
                        strFormat("A distant voxel looks up to %.0f pixels big. Render distance sets the full-detail chunks; past them "
                                  "the terrain continues in coarser voxels",
                                  LodManager::detailPixels(s.lodDetail)),
                        ui.theme.textDim) +
           gap;
      ui.cycle(ui.id("s_lodcards"), {list.x, y, w, rowH}, "Distant trees", s.lodCards, {"Blocks", "Cards, near", "Cards"});
      y += rowH + ui.u(2);
      y += ui.paragraph(list.x, y, w,
                        s.lodCards == 0 ? "Trees past the chunks are blocks of their real shape"
                        : s.lodCards == 1
                            ? "Trees just past the chunks are crossed cards cut out as their leaves, farther ones blocks. On a phone this takes up to a tenth more time per frame"
                            : "Trees past the chunks are crossed cards cut out as their leaves, on the three nearest levels of distant terrain. On a phone this takes more time than Cards, near",
                        ui.theme.textDim) +
           gap;
    }
    ui.slider(ui.id("s_fov"), {list.x, y, w, rowH}, "Field of view", s.fov, 50, 110, "%.0f");
    y += rowH + gap;
    ui.toggle(ui.id("s_stats"), {list.x, y, w, rowH}, "Show statistics", s.showStats);
    y += rowH + gap;
    if (s.showStats) {
      // (for making textures: one channel of every texture instead of the lit world; not saved)
      ui.cycle(ui.id("s_texdbg"), {list.x, y, w, rowH}, "Texture channels", s.texDebug, {"Off", "Colour", "Roughness", "Metal", "Height", "Normal"});
      y += rowH + gap;
    } else {
      s.texDebug = 0;
    }
  } else if (settingsTab_ == 1) {
    ui.slider(ui.id("s_sens"), {list.x, y, w, rowH}, "Look sensitivity", s.sensitivity, 0.2f, 3);
    y += rowH + gap;
    ui.toggle(ui.id("s_inv"), {list.x, y, w, rowH}, "Invert look", s.invertY);
    y += rowH + gap;
    ui.toggle(ui.id("s_crouch"), {list.x, y, w, rowH}, "Down arrow toggles crouch", s.crouchToggle);
    y += rowH + gap;
    ui.toggle(ui.id("s_motion"), {list.x, y, w, rowH}, "Reduce motion (previews stand still)", s.reduceMotion);
    y += rowH + gap;
    ui.toggle(ui.id("s_others"), {list.x, y, w, rowH}, "Show what others are about to build", s.othersPreviews);
    y += rowH + gap;
    ui.slider(ui.id("s_gui"), {list.x, y, w, rowH}, "Interface size", s.guiScale, 0.6f, 1.6f);
    y += rowH + gap;
  } else {
    ui.label(list.x, y + ui.u(6), "Name", ui.theme.textDim);
    ui.textField(ui.id("s_name"), {list.x + ui.u(60), y, w - ui.u(60), rowH}, s.playerName, "Player", 24);
    y += rowH + gap;
    {
      int pct = (int)std::lround(s.volume * 100);
      if (ui.sliderInt(ui.id("s_vol"), {list.x, y, w, rowH}, "Sound volume (%)", pct, 0, 100)) s.volume = (float)pct / 100.0f;
    }
    y += rowH + gap;
    y += ui.paragraph(list.x, y + ui.u(4), w, "Optional TURN relay (only for very strict networks)", ui.theme.textDim) + ui.u(6);
    ui.textField(ui.id("s_turn"), {list.x, y, w, rowH}, s.turnServer, "turn:host:3478", 120);
    y += rowH + gap;
    ui.textField(ui.id("s_turnu"), {list.x, y, w * 0.5f - gap, rowH}, s.turnUser, "user", 64);
    ui.textField(ui.id("s_turnp"), {list.x + w * 0.5f, y, w * 0.5f, rowH}, s.turnPass, "password", 64);
    y += rowH + gap;
    {
      ui.toggle(ui.id("s_vcmd"), {list.x, y, w, rowH}, "Visitors can use commands (when you host)", s.visitorCommands);
      y += rowH + gap;
    }
    y += gap;
    if (ui.button(ui.id("s_about"), {list.x, y, std::min(w, ui.u(200)), rowH}, "About and licences")) {
      aboutOpen_ = true;
      aboutScroll_ = {};
    }
    y += rowH + gap;
  }
  ui.scrollEnd(list, settingsScroll_, y + off - list.y);
  if (ui.button(ui.id("s_back"), {panel.x + ui.u(6), panel.b() - ui.u(32), ui.u(120), ui.u(26)}, "Done")) {
    g_settings.save(pathJoin(dataDir, "settings.json"));
    screen = settingsBack;
    resetArmed_ = -1;
  }
  {
    // this tab back to its defaults; the first tap asks, the second (within 4 s) resets
    double now = SDL_GetTicks() / 1000.0;
    bool armed = resetArmed_ >= 0 && now - resetArmed_ < 4.0;
    float rw = ui.u(150);
    std::string label = armed ? "Tap again to reset" : std::string("Reset ") + kTabs[settingsTab_];
    if (ui.button(ui.id("s_reset"), {panel.r() - ui.u(6) - rw, panel.b() - ui.u(32), rw, ui.u(26)}, label, true, armed)) {
      if (armed) {
        g_settings.resetTab(settingsTab_);
        if (settingsTab_ == 1) ui.guiScale = g_settings.guiScale;
        g_settings.save(pathJoin(dataDir, "settings.json"));
        resetArmed_ = -1;
      } else {
        resetArmed_ = now;
      }
    }
  }
}

void App::drawMods() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  Rect panel{W * 0.5f - ui.u(210), ui.u(8), ui.u(420), H - ui.u(16)};
  ui.panel(panel, ui.theme.panel);
  ui.labelCentered({panel.x, panel.y + ui.u(4), panel.w, ui.u(14)}, "Mods", ui.theme.text);
  Rect list{panel.x + ui.u(6), panel.y + ui.u(22), panel.w - ui.u(12), panel.h - ui.u(76)};
  float off = ui.scrollBegin(ui.id("m_scroll"), list, modsScroll_);
  float rowH = ui.u(34), y = list.y - off;
  for (size_t i = 0; i < mods.mods.size(); i++, y += rowH + ui.u(3)) {
    ModInfo& m = mods.mods[i];
    Rect row{list.x, y, list.w - ui.u(4), rowH};
    ui.d.rect(row, m.enabled ? Color(255, 255, 255, 22) : Color(0, 0, 0, 60));
    ui.label(row.x + ui.u(5), row.y + ui.u(4), m.name + "  " + m.version, m.enabled ? ui.theme.text : ui.theme.textDim);
    std::string sub = !m.error.empty() ? m.error : (m.description.empty() ? m.id : m.description);
    {
      // as much as fits left of the buttons
      float avail = row.w - ui.u(m.builtin ? 10 : 130);
      while (!sub.empty() && ui.d.textWidth(sub, ui.textPx(0.5f)) > avail) sub.pop_back();
      ui.label(row.x + ui.u(5), row.y + ui.u(18), sub, m.error.empty() ? ui.theme.textDim : Color(255, 120, 100), 0.5f);
    }
    if (m.builtin) continue;
    float bx = row.r() - ui.u(4);
    auto btn = [&](const char* label, float w, int k) {
      bx -= w + ui.u(3);
      return ui.button(ui.id(label, (int)i * 8 + k), {bx, row.y + ui.u(5), w, rowH - ui.u(10)}, label);
    };
    if (btn("Del", ui.u(34), 0)) { mods.remove(m.id); contentDirty_ = true; break; }
    if (btn("v", ui.u(20), 1)) { mods.move((int)i, 1); contentDirty_ = true; }
    if (btn("^", ui.u(20), 2)) { mods.move((int)i, -1); contentDirty_ = true; }
    if (btn(m.enabled ? "On" : "Off", ui.u(34), 3)) { mods.setEnabled((int)i, !m.enabled); contentDirty_ = true; }
  }
  ui.scrollEnd(list, modsScroll_, (rowH + ui.u(3)) * mods.mods.size());
  float by = panel.b() - ui.u(50);
  ui.paragraph(panel.x + ui.u(8), by, panel.w - ui.u(16), "Import a .lua file, a mod .zip or a .zip with many mods (or drop files on the window)",
               ui.theme.textDim);
  by += ui.u(16);
  if (ui.button(ui.id("m_back"), {panel.x + ui.u(6), by, ui.u(100), ui.u(26)}, "Back")) {
    if (contentDirty_) {
      std::string err;
      if (!reloadContent(err)) message("Mod errors: " + err.substr(0, 120));
      else message("Mods applied");
    }
    screen = Screen::Title;
  }
  if (ui.button(ui.id("m_import"), {panel.r() - ui.u(126), by, ui.u(120), ui.u(26)}, "Import...", true, true)) {
#if defined(__ANDROID__)
    // (Android picks by kind of file, and it knows no kind for .lua: it would let only .zip files be picked. So every
    // file can be, and importing says when one is not a mod)
    static const SDL_DialogFileFilter filters[] = {{"Mods (.lua, .zip)", "*"}};
#else
    static const SDL_DialogFileFilter filters[] = {{"Mods (.lua, .zip)", "lua;zip"}};
#endif
    SDL_ShowOpenFileDialog(
        [](void*, const char* const* files, int) {
          if (!files) return;
          std::vector<std::string> paths;
          for (int i = 0; files[i]; i++) paths.push_back(files[i]);
          g_jobs.postMain([paths]() { if (g_app) g_app->importMods(paths); });
        },
        nullptr, window, filters, 1, nullptr, true);
  }
  if (contentDirty_)
    ui.labelCentered({panel.x, by - ui.u(30), panel.w, ui.u(12)}, "Changes apply when you leave this screen", Color(255, 220, 120), 0.75f);
}

void App::drawPause() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  ui.d.rect(ui.full(), Color(0, 0, 0, 120));
  ui.blocker(ui.full());
  float bw = ui.u(180), bh = ui.u(26), x = W * 0.5f - bw * 0.5f;
  // tabs: the game (resume, play together, settings, quit) and the world (its clock)
  float ty = ui.u(10);
  ui.labelCentered({0, ty, W, ui.u(16)}, "Paused", ui.theme.text, 1.5f);
  ty += ui.u(24);
  const float tabW = std::min(ui.u(88), (W - ui.u(24)) / 3);
  const char* tabs[3] = {"Game", "World", "Tutorials"};
  for (int i = 0; i < 3; i++)
    if (ui.button(ui.id("p_tab", i), {W * 0.5f - tabW * 1.5f - ui.u(6) + i * (tabW + ui.u(6)), ty, tabW, ui.u(22)}, tabs[i], true, pauseTab_ == i)) pauseTab_ = i;
  ty += ui.u(22) + ui.u(10);
  if (pauseTab_ == 1) {
    drawWorldTab({0, ty, W, H - ty});
    return;
  }
  if (pauseTab_ == 2) {
    // the lessons and the reference; Try puts a line in the chat and goes back to the game
    Tutorials::Hooks h;
    h.tryLine = [this](const std::string& line) {
      game->paused = false;
      game->openChat("/" + line);
    };
    h.isDefinition = [this](const std::string& n) { return game && game->isDefName(n); };
    tutorials_.update(reg, dataDir, 4);
    tutorials_.draw(ui, ren, reg, {0, ty, W, H - ty}, h);
    return;
  }
  float y = std::max(ty + ui.u(6), H * 0.3f);
  if (ui.button(ui.id("p_resume"), {x, y, bw, bh}, "Resume", true, true)) game->paused = false;
  y += bh + ui.u(6);
  std::string mpLabel = "Play together";
  if (netGame && netGame->role == NetGame::Role::Host) mpLabel = "Open to friends: " + netGame->code;
  else if (netGame && netGame->role == NetGame::Role::Client) mpLabel = "Players and code";
  if (ui.button(ui.id("p_mp"), {x, y, bw, bh}, mpLabel)) { game->paused = false; screen = Screen::Multiplayer; }
  y += bh + ui.u(6);
  if (ui.button(ui.id("p_set"), {x, y, bw, bh}, "Settings")) { settingsBack = Screen::Playing; screen = Screen::Settings; game->paused = false; }
  y += bh + ui.u(6);
  bool visiting = netGame && netGame->role == NetGame::Role::Client;
  if (ui.button(ui.id("p_quit"), {x, y, bw, bh}, visiting ? "Leave the game" : "Save & quit")) leaveWorld();
}

// The world's clock: the time of day on a dial (drag the knob around: the scene inside shows that hour), the day
// (the moon's phase follows the days) and whether time passes. It belongs to the world: saved with it, and in a
// shared game everyone's (a visitor's change goes to the host, who passes it on).
void App::drawWorldTab(Rect area) {
  World& w = *game->world;
  bool changed = false;
  const bool wide = area.w > area.h * 1.25f;
  const float pad = ui.u(8);
  // the dial: as big as fits, on the left when the screen is wide, on top otherwise
  float dial = wide ? std::min(area.h - pad * 2, area.w * 0.5f - pad * 2) : std::min(area.w - pad * 2, area.h - ui.u(182));
  dial = std::clamp(dial, ui.u(90), ui.u(260));
  Rect dr = wide ? Rect{area.cx() - dial - pad, area.y + (area.h - dial) * 0.5f - pad, dial, dial}
                 : Rect{area.cx() - dial * 0.5f, area.y, dial, dial};
  changed |= timeDial_.draw(ui, ui.id("w_dial"), dr, w.time, w.day);
  // the controls: beside the dial or under it
  float cw = ui.u(200), ch = ui.u(26);
  float cx = wide ? area.cx() + pad : area.cx() - cw * 0.5f;
  float cy = wide ? area.y + area.h * 0.5f - ui.u(100) : dr.b() + pad;
  int mins = (int)std::floor(w.time * 24 * 60 + 0.5) % (24 * 60);
  ui.labelCentered({cx, cy, cw, ui.u(16)}, strFormat("%02d:%02d", mins / 60, mins % 60), ui.theme.text, 1.5f);
  cy += ui.u(20);
  const float phase = moonPhaseAt(w.days());
  ui.labelCentered({cx, cy, cw, ui.u(12)}, moonPhaseName(phase), ui.theme.textDim);
  cy += ui.u(16);
  // the day: earlier or later (the moon changes with it)
  const float sb = ui.u(40);
  if (ui.button(ui.id("w_dayless"), {cx, cy, sb, ch}, "<", w.day > 0)) { w.day = std::max<int64_t>(0, w.day - 1); changed = true; }
  ui.labelCentered({cx + sb, cy, cw - 2 * sb, ch}, strFormat("Day %lld", (long long)w.day + 1), ui.theme.text);
  if (ui.button(ui.id("w_daymore"), {cx + cw - sb, cy, sb, ch}, ">")) { w.day++; changed = true; }
  cy += ch + ui.u(6);
  bool cyc = w.timeCycle;
  if (ui.toggle(ui.id("w_cycle"), {cx, cy, cw, ch}, "Time passes", cyc)) { w.timeCycle = cyc; changed = true; }
  cy += ch + ui.u(6);
  // survival building (the rule): every build tool, limited in reach. The host's (or a lone player's) to switch.
  const bool visitor = netGame && netGame->role == NetGame::Role::Client;
  bool surv = game->buildSurvival;
  if (!visitor && game->cmds) {
    if (ui.toggle(ui.id("w_surv"), {cx, cy, cw, ch}, "Survival building", surv)) {
      game->cmds->setRule("survival building", surv);
      game->toast(surv ? "Survival building: 15 voxels away, 32 a side, 1024 blocks and 8 copies at once"
                       : "Creative building: no limits");
    }
  } else
    ui.labelCentered({cx, cy, cw, ch}, surv ? "Building: survival (the host's)" : "Building: creative (the host's)",
                     ui.theme.textDim);
  cy += ch + ui.u(10);
  if (ui.button(ui.id("w_resume"), {cx, cy, cw, ch}, "Resume", true, true)) game->paused = false;
  if (changed && game->onClockChanged) game->onClockChanged();
}

void App::drawMultiplayer() {
  float W = (float)ui.sw, H = (float)ui.sh;  // the safe area
  Rect panel{W * 0.5f - ui.u(200), ui.u(14), ui.u(400), H - ui.u(28)};
  if (panel.x < ui.u(4)) { panel.x = ui.u(4); panel.w = W - ui.u(8); }
  ui.panel(panel, ui.theme.panel);
  ui.labelCentered({panel.x, panel.y + ui.u(6), panel.w, ui.u(14)}, "Play together", ui.theme.text);
  NetGame& N = *netGame;
  if (showNetCheck_) { drawNetCheck(panel); return; }
  float x = panel.x + ui.u(12), y = panel.y + ui.u(28), w = panel.w - ui.u(24);
  // text that wraps at the panel's width
  auto para = [&](const std::string& text, Color c, float scale = 0.75f) {
    float px = ui.textPx(scale);  // (measured as it is drawn: small text has a smallest size on dense screens)
    for (auto& l : ui.wrap(text, w, px)) {
      ui.label(x, y, l, c, scale);
      y += 10 * px + ui.u(2);
    }
  };
  auto players = [&]() {
    auto list = N.playerList();
    para(strFormat("Players (%d):", (int)list.size()), ui.theme.textDim);
    bool any = false;
    for (size_t k = 0; k < list.size(); k++) {
      auto& p = list[k];
      bool other = k > 0;  // (the list starts with this player)
      float rowH = other ? ui.u(22) : ui.u(12);
      float ty = y + (rowH - ui.u(10)) / 2;
      ui.d.rect({x + ui.u(2), ty + ui.u(1), ui.u(8), ui.u(8)}, Color((uint8_t)(p.color & 255), (uint8_t)((p.color >> 8) & 255), (uint8_t)((p.color >> 16) & 255)));
      std::string label = p.name + (p.id == 0 ? "  (host)" : "") + (other && N.muted(p.id) ? "  (muted)" : "");
      ui.label(x + ui.u(14), ty, label, ui.theme.text, 0.75f);
      if (other) {
        any = any || playerMenu_ == p.id;
        float mw = ui.u(80);
        if (ui.button(ui.id("mp_pl", p.id), {x + w - mw, y, mw, ui.u(20)}, playerMenu_ == p.id ? "Close" : "Options"))
          playerMenu_ = playerMenu_ == p.id ? -1 : p.id;
      }
      y += rowH + ui.u(2);
      if (other && playerMenu_ == p.id) {  // what can be done about them
        float bx = x + ui.u(14), bh2 = ui.u(22), bw2 = std::min(ui.u(84), (w - ui.u(14) - ui.u(18)) / 4);
        bool muted = N.muted(p.id);
        if (ui.button(ui.id("mp_mute", p.id), {bx, y, bw2, bh2}, muted ? "Unmute" : "Mute", !g_settings.isBlocked(p.name))) N.setMuted(p.id, !muted);
        bx += bw2 + ui.u(6);
        if (ui.button(ui.id("mp_block", p.id), {bx, y, bw2, bh2}, "Block", !g_settings.isBlocked(p.name))) {
          message(p.name + (N.role == NetGame::Role::Host ? " is blocked: they were removed and can't join your games" : " is blocked: you won't see their messages"));
          N.block(p.id);
          playerMenu_ = -1;
        }
        bx += bw2 + ui.u(6);
        if (ui.button(ui.id("mp_report", p.id), {bx, y, bw2, bh2}, "Report")) reportPlayer(p.id);
        bx += bw2 + ui.u(6);
        if (N.role == NetGame::Role::Host && ui.button(ui.id("mp_kick", p.id), {bx, y, bw2, bh2}, "Remove")) {
          message(p.name + " was removed from the game");
          N.kick(p.id);
          playerMenu_ = -1;
        }
        y += bh2 + ui.u(6);
      }
    }
    if (!any) playerMenu_ = -1;  // (they left)
  };
  auto codeBox = [&](const std::string& intro) {
    para(intro, ui.theme.textDim);
    y += ui.u(2);
    float ts = std::max(1.0f, std::floor(ui.fontScale * 2));
    ui.d.textCentered({panel.x, y, panel.w, ui.u(26)}, N.code, ts, Color(255, 236, 150));
    y += ui.u(30);
    if (ui.button(ui.id("mp_copy"), {panel.cx() - ui.u(60), y, ui.u(120), ui.u(24)}, "Copy code")) {
      SDL_SetClipboardText(N.code.c_str());
      message("Code copied");
    }
    y += ui.u(32);
  };
  float bw = ui.u(170), bh = ui.u(26);
  if (N.role == NetGame::Role::Host) {
    codeBox("Your world is open to friends. They choose Play together and type this code (any of them can pass it on):");
    players();
    y += ui.u(4);
    if (ui.toggle(ui.id("mp_vcmd"), {x, y, std::min(w, ui.u(260)), ui.u(22)}, "Visitors can use commands", g_settings.visitorCommands))
      g_settings.save(pathJoin(dataDir, "settings.json"));
    y += ui.u(26);
    if (ui.button(ui.id("mp_stop"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Close to friends")) N.leave("");
  } else if (N.role == NetGame::Role::Client) {
    switch (N.step) {
      case NetGame::Step::ConfirmMods: {
        para("This game uses mods you don't have. They are downloaded for this visit only and deleted when you leave; "
             "your own mods stay as they are. Mods run code, so join only people you trust.", ui.theme.text);
        y += ui.u(4);
        for (auto& m : N.mods)
          if (!m.have) para("- " + m.name + " " + m.version + strFormat("  (%.0f KB)", m.size / 1024.0), ui.theme.textDim);
        if (ui.button(ui.id("mp_dl"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Download and join", true, true)) N.acceptMods(true);
        if (ui.button(ui.id("mp_no"), {panel.r() - ui.u(18) - bw * 2, panel.b() - ui.u(32), bw * 0.7f, bh}, "Cancel")) N.acceptMods(false);
        break;
      }
      case NetGame::Step::Downloading: {
        para(N.status, ui.theme.text);
        Rect bar{x, y + ui.u(4), w, ui.u(10)};
        ui.d.rect(bar, Color(0, 0, 0, 90));
        float f = N.dlTotal ? std::min(1.0f, (float)N.dlDone / (float)N.dlTotal) : 0.0f;
        ui.d.rect({bar.x, bar.y, bar.w * f, bar.h}, ui.theme.accent);
        if (ui.button(ui.id("mp_cancel"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Cancel")) N.leave("");
        break;
      }
      case NetGame::Step::Loading:
      case NetGame::Step::Playing:
        codeBox("You are in a friend's game. Others can join with the same code:");
        players();
        if (ui.button(ui.id("mp_leave"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Leave the game")) leaveWorld();
        break;
      default:
        para(N.status, ui.theme.text);
        if (ui.button(ui.id("mp_cancel"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Cancel")) N.leave("");
        break;
    }
  } else if (g_settings.rulesAccepted < kRulesVersion) {
    // first time here: the rules, which everyone agrees to before playing with others
    para("Before you play with others, read and agree to the rules:", ui.theme.text);
    y += ui.u(4);
    Rect list{x, y, w, panel.b() - ui.u(40) - y};
    float px = ui.textPx(0.62f), lineH = std::max(10 * px, ui.u(8));
    float off = ui.scrollBegin(ui.id("mp_rules"), list, rulesScroll_);
    float ly = list.y - off;
    for (auto& raw : strSplit(kRules, '\n')) {
      for (auto& l : ui.wrap(strTrim(raw), list.w - ui.u(6), px)) {
        if (ly + lineH > list.y && ly < list.b()) ui.label(list.x, ly, l, Color(220, 220, 210), 0.62f);
        ly += lineH;
      }
      ly += ui.u(3);
    }
    ui.scrollEnd(list, rulesScroll_, ly + off - list.y);
    if (ui.button(ui.id("mp_agree"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "I agree", true, true)) {
      g_settings.rulesAccepted = kRulesVersion;
      g_settings.save(pathJoin(dataDir, "settings.json"));
    }
  } else {
    para("Your name", ui.theme.textDim);
    ui.textField(ui.id("mp_name"), {x, y, std::min(w, ui.u(200)), ui.u(24)}, g_settings.playerName, "Player", 24);
    y += ui.u(32);
    para("Join a friend: type the code they share with you.", ui.theme.textDim);
    float fw = std::min(w - ui.u(96), ui.u(220));
    ui.textField(ui.id("mp_code"), {x, y, fw, ui.u(24)}, joinCode_, "ABCD-2345", 12);
    if (ui.button(ui.id("mp_join"), {x + fw + ui.u(8), y, ui.u(88), ui.u(24)}, "Join", !joinCode_.empty(), true)) N.join(joinCode_);
    y += ui.u(34);
    if (game) {
      para("Or let friends into this world:", ui.theme.textDim);
      if (ui.button(ui.id("mp_host"), {x, y, bw + ui.u(30), bh}, "Open to friends", true, true)) {
        std::string err;
        if (!N.openToFriends(err)) message(err);
      }
      y += bh + ui.u(8);
    } else {
      para("To host, open one of your worlds and choose Play together in its pause menu.", ui.theme.textDim);
    }
    y += ui.u(4);
    if (!g_settings.blocked.empty()) {  // players blocked earlier (by name), and the way back
      para("Blocked players (their messages are hidden, and they can't join your games):", ui.theme.textDim, 0.62f);
      for (size_t k = 0; k < g_settings.blocked.size() && k < 4; k++) {
        ui.label(x + ui.u(8), y + ui.u(5), g_settings.blocked[k], ui.theme.text, 0.75f);
        if (ui.button(ui.id("mp_unblock", (int)k), {x + std::min(w, ui.u(260)) - ui.u(80), y, ui.u(80), ui.u(20)}, "Unblock")) {
          g_settings.blocked.erase(g_settings.blocked.begin() + (long)k);
          g_settings.save(pathJoin(dataDir, "settings.json"));
          break;
        }
        y += ui.u(22);
      }
      if (g_settings.blocked.size() > 4) para(strFormat("and %d more", (int)g_settings.blocked.size() - 4), ui.theme.textDim, 0.62f);
      y += ui.u(4);
    }
    if (!N.status.empty()) para(N.status, Color(255, 220, 120));
    para("Friends can play on any device: phones and computers mix. Devices connect directly, so nothing needs "
         "setting up; a few networks (some offices and mobile carriers) block that.", ui.theme.textDim, 0.62f);
    if (ui.button(ui.id("mp_check"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, "Check connection")) {
      if (!netCheck_) netCheck_ = std::make_unique<NetCheck>();
      if (!netCheck_->running()) netCheck_->start();
      showNetCheck_ = true;
    }
  }
  if (ui.button(ui.id("mp_back"), {panel.x + ui.u(6), panel.b() - ui.u(32), ui.u(110), ui.u(26)}, "Back")) screen = game ? Screen::Playing : Screen::Title;
}

// What this device's network allows, checked live (net/netcheck.h): the room servers, the NAT, IPv6 and the router.
// a report about another player: an email to the game's support address with who it is and what they said lately
// (the player adds what happened), or, in a build without an address, the same text copied to paste anywhere
void App::reportPlayer(int id) {
  std::string name = netGame->nameOf(id);
  std::string body = netGame->reportText(id);
  logInfo("[report] about %s:\n%s", name.c_str(), body.c_str());
  auto enc = [](const std::string& t) {
    std::string o;
    for (unsigned char c : t) {
      if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
      else o += strFormat("%%%02X", c);
    }
    return o;
  };
  std::string to = TRIVOX_SUPPORT_EMAIL;
  if (!to.empty() && SDL_OpenURL(("mailto:" + to + "?subject=" + enc("Trivox player report: " + name) + "&body=" + enc(body)).c_str())) {
    message("Your email app opened with the report: add what happened and send it");
    return;
  }
  SDL_SetClipboardText(((to.empty() ? "" : "To: " + to + "\n") + "Trivox player report\n" + body).c_str());
  message(to.empty() ? "Report copied: paste it into a message to whoever runs this game" : "Report copied: email it to " + to);
}

void App::drawNetCheck(Rect panel) {
  float x = panel.x + ui.u(12), y = panel.y + ui.u(28), w = panel.w - ui.u(24);
  NetCheckResult r = netCheck_ ? netCheck_->result() : NetCheckResult();
  bool running = netCheck_ && netCheck_->running();
  const Color good(150, 225, 140), warn(255, 220, 120), bad(255, 140, 120), dim = ui.theme.textDim;
  auto para = [&](const std::string& text, Color c, float scale) {
    std::string line;
    for (auto& word : strSplit(text, ' ')) {
      std::string t = line.empty() ? word : line + " " + word;
      if (!line.empty() && ui.d.textWidth(t, ui.fontScale * scale) > w) {
        ui.label(x, y, line, c, scale);
        y += 10 * ui.fontScale * scale + ui.u(2);
        line = word;
      } else {
        line = t;
      }
    }
    if (!line.empty()) { ui.label(x, y, line, c, scale); y += 10 * ui.fontScale * scale + ui.u(2); }
  };
  // one line: what was checked, then what was found
  auto row = [&](const char* what, const std::string& found, Color c) {
    ui.label(x, y, what, dim, 0.75f);
    ui.label(x + std::min(w * 0.42f, ui.u(130)), y, found, c, 0.75f);
    y += 10 * ui.fontScale * 0.75f + ui.u(5);
  };
  ui.labelCentered({panel.x, panel.y + ui.u(6) + ui.u(12), panel.w, ui.u(10)}, "Connection check", dim, 0.7f);
  y += ui.u(4);
  if (!r.serversDone) row("Room servers", "checking...", dim);
  else row("Room servers", strFormat("%d of %d reached", r.reached, r.servers),
           r.reached == 0 ? bad : r.reached < r.servers ? warn : good);
  if (!r.natDone) {
    row("Network", "checking...", dim);
    row("IPv6", "checking...", dim);
  } else {
    NatReport::Mapping m = r.nat.mapping;
    if (!r.nat.udp) row("Network", r.nat.asked ? "blocks direct connections" : "couldn't check (offline?)", r.nat.asked ? bad : dim);
    else row("Network", natName(m), m == NatReport::Strict ? warn : good);
    row("IPv6", r.nat.ipv6 ? "works" : r.nat.udp || r.nat.asked ? "not on this network" : "couldn't check", r.nat.ipv6 ? good : dim);
  }
  if (!r.routerDone) row("Router", "checking...", dim);
  else if (r.router.method.empty()) row("Router", "doesn't forward ports for games", dim);
  else if (r.router.behindAnotherNat) row("Router", "forwards ports (" + r.router.method + "), but sits behind another", dim);
  else row("Router", "forwards ports (" + r.router.method + ")", good);
  y += ui.u(6);
  if (r.done) para(r.summary(), ui.theme.text, 0.75f);
  if (r.done) {
    // the servers that didn't answer, and why (for whoever looks after this network)
    for (auto& l : r.links) {
      if (y > panel.b() - ui.u(48)) break;  // (as many as fit)
      if (!l.connected && !l.problem.empty()) para(l.name + ": " + l.problem, dim, 0.55f);
    }
  }
  float bw = ui.u(150), bh = ui.u(26);
  if (ui.button(ui.id("mp_recheck"), {panel.r() - ui.u(12) - bw, panel.b() - ui.u(32), bw, bh}, running ? "Checking..." : "Check again", !running))
    netCheck_->start();
  if (ui.button(ui.id("mp_checkback"), {panel.x + ui.u(6), panel.b() - ui.u(32), ui.u(110), ui.u(26)}, "Back")) showNetCheck_ = false;
}

// ------------------------------------------------------------------ test driver
bool App::screenshot(const std::string& path) {
  std::vector<uint8_t> px((size_t)pw * ph * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  std::vector<uint8_t> flipped(px.size());
  for (int y = 0; y < ph; y++) memcpy(&flipped[(size_t)y * pw * 4], &px[(size_t)(ph - 1 - y) * pw * 4], (size_t)pw * 4);
  for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
  return stbi_write_png(path.c_str(), pw, ph, 4, flipped.data(), pw * 4) != 0;
}

void App::testStep() {
  // advance synthetic pointers
  for (auto it = fakes_.begin(); it != fakes_.end();) {
    auto& f = *it;
    f.frames++;
    if (f.frames == 1) f.t0 = nowSeconds();
    else if (f.still > 0 && nowSeconds() - f.t0 < f.still) f.held++;
    const int mf = f.frames - f.held;
    float t = f.total > 0 ? std::min(1.0f, mf / (float)f.total) : 1.0f;
    float x = f.x0 + (f.x1 - f.x0) * t, y = f.y0 + (f.y1 - f.y0) * t;
    if (f.frames == 1) ui.pointerDown(f.id, x, y);
    else ui.pointerMove(f.id, x, y);
    if (mf > f.total) {
      ui.pointerUp(f.id, x, y);
      it = fakes_.erase(it);
    } else {
      ++it;
    }
  }
  if (waitFrames_ > 0) { waitFrames_--; return; }
  if (waitUntil_ > 0) {
    bool done = game && game->ready && game->view.pending() == 0;
    if (!done && SDL_GetTicks() / 1000.0 < waitUntil_) return;
    waitUntil_ = 0;
  }
  if (waitWorld_ > 0) {
    double now = SDL_GetTicks() / 1000.0;
    int cnt = game ? game->view.meshedCount() + game->lod.stats().tiles * 100000 : -1;
    // (distant terrain is busy too while its levels are about to move: the picture changed its size, or the memory
    // budget lets far levels get finer again)
    bool lodBusy = game && game->lod.active() &&
                   (game->lod.stats().jobs > 0 || game->lod.stats().queued > 0 || game->lod.stats().settling ||
                    game->lod.stats().exactWaiting > 0);
    if (cnt != worldCount_ || !game || !game->ready || game->view.pending() > 0 || lodBusy) {
      // (what kept it busy, for the line below when the wait runs out)
      worldWhy_.clear();
      if (!game || !game->ready) worldWhy_ = " not ready";
      else {
        const LodStats& L = game->lod.stats();
        if (cnt != worldCount_) worldWhy_ += " chunks or distant tiles changing (" + std::to_string(game->view.meshedCount()) + " chunks, " +
                                             std::to_string(L.tiles) + " tiles)";
        if (game->view.pending() > 0) worldWhy_ += " " + std::to_string(game->view.pending()) + " meshes pending";
        if (lodBusy)
          worldWhy_ += " distant terrain: " + std::to_string(L.jobs) + " jobs, " + std::to_string(L.queued) + " queued, settling " +
                       std::to_string((int)L.settling) + ", " + std::to_string(L.exactWaiting) + " exact tiles waiting";
      }
      worldCount_ = cnt;
      worldChanged_ = now;
    }
    if (now - worldChanged_ < 2.0 && now < waitWorld_) return;
    if (now - worldChanged_ < 2.0) logInfo("[test] world still busy at the wait's limit:%s", worldWhy_.c_str());
    logInfo("[test] world settled: %d chunks", game ? game->view.meshedCount() : -1);
    if (game && game->lod.active()) {
      const LodStats& L = game->lod.stats();
      logInfo("[test] distant terrain: %d levels to %.1f km, %d columns, %d tiles (%d drawn, %d quads), %.1f ms per column, "
              "GPU %.1f MB, CPU %.1f MB, %d columns coarser for lack of memory, light %.1f MB in %d pages of %.1f MB, "
              "voxels up to %.1f px, budget step %d, %d columns made so far, re-lighting %.0f ms a second",
              L.levels, game->lod.reach() / 3000.0f, L.columns, L.tiles, L.drawn, game->ren.stats.lodQuads, L.genMs, L.gpuBytes / 1048576.0,
              L.cpuBytes / 1048576.0, L.stalled, game->ren.lodLightBytes(true) / 1048576.0, game->ren.lodLightPages(),
              game->ren.lodLightBytes(false) / 1048576.0 / std::max(1, game->ren.lodLightPages()), L.pixels, L.pressure, L.made,
              (double)L.relightLoad * 1000.0);
      if (game->lod.exactLevels() > 0)
        logInfo("[test] exact tiles: levels 1 to %d, %d columns, %d to make, %.0f ms per column", game->lod.exactLevels(), L.exact,
                L.exactWaiting, L.exactMs);
    }
    waitWorld_ = 0;
  }
  if (bench_.on && game) {
    uint64_t t = SDL_GetTicksNS();
    if (bench_.last) bench_.frames.push_back((float)((t - bench_.last) * 1e-6));
    bench_.last = t;
    if (game->gpuMs() >= 0) bench_.gpuSum += game->gpuMs(), bench_.gpuN++;
    double el = (t - bench_.t0) * 1e-9;
    const LightingStats& ls = game->lighting.stats;
    bool done = bench_.all ? ls.allDone : ls.viewDone;
    if (!((done && el > bench_.minTime) || el > bench_.timeout)) return;
    std::vector<float> fr = bench_.frames;
    std::sort(fr.begin(), fr.end());
    double sum = 0;
    for (float x : fr) sum += x;
    float avg = fr.empty() ? 0 : (float)(sum / fr.size()), p95 = fr.empty() ? 0 : fr[(size_t)(fr.size() * 0.95)], mx = fr.empty() ? 0 : fr.back();
    int slow = 0;
    for (float x : fr) slow += x > 1000.0f / 60.0f;
    logInfo("[bench] %s: %s %.2f s | texel evals %.0fk rays %.1fM uploaded %.2f MB | frame avg %.2f ms p95 %.2f ms max %.2f ms, %d/%d over 16.7 ms | "
            "detail %d, in view %d chunks (%d detailed), %d faces in view, detail texels %.0fk, jobs<=%d, rate %.0fk/s",
            bench_.label.c_str(), done ? "done after" : bench_.minTime >= bench_.timeout ? "measured" : "TIMEOUT at", el, (ls.evals - bench_.evals0) / 1000.0, (ls.rays - bench_.rays0) / 1e6,
            (ls.uploaded - bench_.up0) * 4.0 / 1e6, avg, p95, mx, slow, (int)fr.size(), ls.autoDetail, ls.inView, ls.detailChunks, ls.visibleFaces,
            ls.detailTexels / 1000.0, ls.jobLimit, ls.evalRate / 1000);
    if (!done) logInfo("[bench] %s: %s", bench_.label.c_str(), game->lighting.debugUnsettled(8).c_str());
    const RenderStats& rs = game->ren.stats;
    logInfo("[bench] %s: drawn %d chunks, %d draw calls, %dk quads, %dk tris | cave culling %s: %d hidden, search %d chunks %.3f ms",
            bench_.label.c_str(), rs.chunksDrawn, rs.drawCalls, rs.quads / 1000, rs.tris / 1000,
            g_settings.caveCull ? "on" : "off", rs.occluded, game->occlusion.reached(), game->occlusion.searchMs());
    if (game->lod.active())
      logInfo("[bench] %s: distant terrain %d tile draws in %d draw calls of %d runs, %d quads", bench_.label.c_str(), rs.lodTiles, rs.lodDraws,
              rs.lodRuns, rs.lodQuads);
    logInfo("[bench] %s: 3D view %dx%d (%.0f%% %s), GPU %s", bench_.label.c_str(), game->viewWidth(), game->viewHeight(),
            g_settings.resScale * 100, g_settings.resAuto ? "auto" : "fixed",
            bench_.gpuN ? strFormat("%.2f ms avg over %d frames", bench_.gpuSum / bench_.gpuN, bench_.gpuN).c_str() : "not measured");
    if (const GpuTracer* gt = game->lighting.gpu(); gt && ls.gpu)
      logInfo("[bench] %s: GPU light %.1fM samples/s, %.2f ms per dispatch (cap %d), %llu samples, world copy %d chunks (%d pending, cover %d), sync %.2f ms",
              bench_.label.c_str(), gt->stats.rate / 1e6, gt->stats.gpuMs, gt->stats.cap, (unsigned long long)gt->stats.samples, gt->stats.mirrored,
              gt->stats.pending, gt->stats.coverR, gt->stats.syncMs);
    bench_.on = false;
  }
  while (scriptPos_ < script_.size()) {
    std::string line = strTrim(script_[scriptPos_++]);
    if (line.empty() || line[0] == '#') continue;
    auto a = strSplit(line, ' ');
    std::string c = a[0];
    auto f = [&](size_t i, float def = 0) { return i < a.size() ? (float)atof(a[i].c_str()) : def; };
    if (realWaitUntil_ == 0) logInfo("[test] %s", line.c_str());  // (once, not every frame of a wait)
    if (c == "wait") { waitFrames_ = (int)f(1, 1); return; }
    if (c == "waitworld") { waitWorld_ = SDL_GetTicks() / 1000.0 + f(1, 120); worldCount_ = -1; worldChanged_ = SDL_GetTicks() / 1000.0; return; }
    if (c == "waitready") { waitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60); return; }
    if (c == "tap") { fakes_.push_back({200 + (int64_t)scriptPos_, f(1) * pw, f(2) * ph, f(1) * pw, f(2) * ph, 0, 2, false}); waitFrames_ = 4; return; }
    if (c == "drag") {
      int frames = (int)f(5, 20);
      fakes_.push_back({200 + (int64_t)scriptPos_, f(1) * pw, f(2) * ph, f(3) * pw, f(4) * ph, 0, frames, false});
      waitFrames_ = frames + 3;
      return;
    }
    if (c == "holddrag") {  // holddrag fx fy fx2 fy2 secs frames: a finger held still secs, then dragged (a shape drawn)
      FakePointer fp{200 + (int64_t)scriptPos_, f(1) * pw, f(2) * ph, f(3) * pw, f(4) * ph, 0, (int)f(6, 20), false};
      fp.still = f(5, 0.5);
      fakes_.push_back(fp);
      continue;
    }
    if (c == "hold") {  // hold fx fy frames (joystick / arrows)
      int frames = (int)f(3, 30);
      fakes_.push_back({200 + (int64_t)scriptPos_, f(1) * pw, f(2) * ph, f(1) * pw, f(2) * ph, 0, frames, false});
      continue;
    }
    if (c == "shot") {
      // render this frame first, then capture after swap preparation: capture current back buffer next iteration
      std::string path = pathJoin(shotDir_, a.size() > 1 ? a[1] : "shot.png");
      // draw a frame now so the capture shows the current state
      ui.beginFrame(pw, ph, safeArea(), SDL_GetTicks() / 1000.0);
      drawScreen(0.0001f);
      ui.endFrame();
      logInfo("[test] screenshot %s: %s", path.c_str(), screenshot(path) ? "ok" : "FAILED");
      continue;
    }
    // gen params given as name=value (the names world.json uses), after the preset
    auto setParams = [&](GenParams& p, size_t from) {
      Json j = p.toJson();
      for (size_t k = from; k < a.size(); k++) {
        size_t e = a[k].find('=');
        if (e != std::string::npos) j[a[k].substr(0, e)] = std::atof(a[k].c_str() + e + 1);
      }
      p.fromJson(j);
    };
    if (c == "param") {  // the world creator's settings
      setParams(newParams_, 1);
      previewDirty_ = true;
      continue;
    }
    if (c == "create") {
      GenParams p;
      if (a.size() > 2) p.applyPreset(atoi(a[2].c_str())), p.preset = atoi(a[2].c_str());
      p.seed = a.size() > 1 ? parseSeed(a[1]) : 1;
      setParams(p, 3);
      std::string dir = pathJoin(worldsDir, "test_" + (a.size() > 1 ? a[1] : std::string("1")));
      removeTree(dir);
      startWorld(dir, "Test", p, true);
      if (game && testCycle_ >= 0) game->world->timeCycle = testCycle_ != 0;
      continue;
    }
    if (c == "open") {  // reopen an existing test world
      std::string dir = pathJoin(worldsDir, "test_" + (a.size() > 1 ? a[1] : std::string("1")));
      std::string text;
      GenParams p;
      if (readTextFile(pathJoin(dir, "world.json"), text)) p.fromJson(Json::parse(text)["params"]);
      startWorld(dir, "Test", p, false);
      if (game && testCycle_ >= 0) game->world->timeCycle = testCycle_ != 0;
      continue;
    }
    if (c == "leave") { leaveWorld(); continue; }
    if (c == "netcheck") {  // Play together > Check connection
      screen = Screen::Multiplayer;
      if (!netCheck_) netCheck_ = std::make_unique<NetCheck>();
      if (!netCheck_->running()) netCheck_->start();
      showNetCheck_ = true;
      continue;
    }
    if (c == "screen") {
      std::string s = a.size() > 1 ? a[1] : "title";
      screen = s == "worlds" ? Screen::Worlds : s == "create" ? Screen::Create : s == "settings" ? Screen::Settings : s == "mods" ? Screen::Mods
             : s == "mp" ? Screen::Multiplayer : s == "game" ? Screen::Playing : s == "about" ? Screen::Settings : Screen::Title;
      aboutOpen_ = s == "about";  // (Settings > Other > About and licences)
      continue;
    }
    if (c == "look" && game) { game->player.yaw = f(1) * PI / 180; game->player.pitch = f(2) * PI / 180; continue; }
    if (c == "tp" && game) { game->player.pos = vec3(f(1), f(2), f(3)) * 3.0f; game->player.vel = vec3(0, 0, 0); continue; }
    if (c == "place" && game) {  // place X Y Z [ON]: the held item placed in that cell as a player would, on its first
      // block of below, the four sides and above (so an arch's builders build it), or on the block ON names (-x, +x,
      // -y, +y, -z, +z: a moulding against its wall); the player kept out of the way
      const ivec3 t((int)f(1), (int)f(2), (int)f(3));
      static const ivec3 kFrom[6] = {ivec3(0, -1, 0), ivec3(-1, 0, 0), ivec3(1, 0, 0), ivec3(0, 0, -1), ivec3(0, 0, 1), ivec3(0, 1, 0)};
      static const char* kOn[6] = {"-y", "-x", "+x", "-z", "+z", "+y"};
      const std::string on = a.size() > 4 ? a[4] : "";
      for (int i = 0; i < 6; i++)
        if (const ivec3 d = kFrom[i]; (on.empty() || on == kOn[i]) && game->world->get(t + d)) {
          // (aimed from the cell at the first spot of that block's side the ray meets it there: a thin block's
          // middle may be open)
          const vec3 dv((float)d.x, (float)d.y, (float)d.z);
          const vec3 u = d.x ? vec3(0, 1, 0) : vec3(1, 0, 0), w = d.z ? vec3(0, 1, 0) : vec3(0, 0, 1);
          vec3 o(t.x + 0.5f, t.y + 0.5f, t.z + 0.5f);
          for (int s = 0; s < 225; s++) {
            const int si = s % 15, sj = s / 15;  // (from the middle out, to a 60th of the side)
            const float fu = ((si & 1) ? -1.0f : 1.0f) * ((si + 1) / 2) * 0.07f,
                        fw = ((sj & 1) ? -1.0f : 1.0f) * ((sj + 1) / 2) * 0.07f;
            const vec3 q = vec3(t.x + 0.5f, t.y + 0.5f, t.z + 0.5f) + u * fu + w * fw;
            const RayHit h = game->world->raycast(q, dv, 2.0f);
            if (h.hit && h.cell == t + d && h.cell + DIRS[h.face] == t) {
              o = q;
              break;
            }
          }
          game->placeAt(o, dv, game->hotbar[game->selected], ToolMode::Place);
          break;
        }
      continue;
    }
    if (c == "tapray" && game) {  // tapray X Y Z DX DY DZ [inside]: the held item placed as a tap along that ray places it
      // (from the point X Y Z, in blocks, the way DX DY DZ; the player kept out of the way): turned builders laid onto
      // each other's faces
      const vec3 o(f(1), f(2), f(3)), dv(f(4), f(5), f(6));
      const bool inside = a.size() > 7 && a[7] == "inside";
      game->toasts.clear();
      const bool ok = game->placeAt(o, dv, inside ? game->hotbar[game->selected] : game->tool->nextTapItem(), inside ? ToolMode::Inside : ToolMode::Place);
      if (ok && !inside) game->tool->tapDone();  // (Random: the next pick)
      const RayHit h = game->world->raycast(o, normalize(dv), 8.0f);
      logInfo("[test] tapray %s: %s (hit %d %d %d face %d%s%s)", line.c_str() + 7, ok ? "placed" : "not placed", h.cell.x, h.cell.y,
              h.cell.z, h.face, game->toasts.empty() ? "" : ": ", game->toasts.empty() ? "" : game->toasts.back().text.c_str());
      continue;
    }
    if (c == "view" && game) {  // view X Y Z YAW PITCH DIST: the eye DIST blocks from block X Y Z, looking at it
      float yaw = f(4) * PI / 180, pitch = f(5) * PI / 180;
      vec3 dir(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
      vec3 eye = vec3(f(1) + 0.5f, f(2) + 0.5f, f(3) + 0.5f) - dir * f(6, 40);
      game->player.pos = eye - vec3(0, game->player.eyeH - game->player.eyeSmooth, 0);
      game->player.vel = vec3(0, 0, 0);
      game->player.yaw = yaw;
      game->player.pitch = pitch;
      continue;
    }
    if (c == "tpbiome" && game) {  // to the nearest ground of a biome (by name, spaces as _), from the origin outward
      std::string want = a.size() > 1 ? a[1] : "Plains";
      std::replace(want.begin(), want.end(), '_', ' ');
      const WorldGen& g = game->world->gen();
      bool done = false;
      for (int r = 0; r < 160 && !done; r++)
        for (int i = -r; i <= r && !done; i++)
          for (int k = 0; k < 4 && !done; k++) {
            int x = (k == 0 ? i : k == 1 ? -i : k == 2 ? r : -r) * 48, z = (k == 0 ? r : k == 1 ? -r : k == 2 ? -i : i) * 48;
            ColumnInfo ci = g.column(x, z);
            if (want != kBiomeNames[ci.biome] || ci.height <= g.seaLevelVox() + 2) continue;
            game->player.pos = vec3(x + 0.5f, (float)g.surfaceY(x, z) + 1.0f, z + 0.5f);
            game->player.vel = vec3(0, 0, 0);
            std::printf("tpbiome %s: %d %d\n", want.c_str(), x, z);
            done = true;
          }
      continue;
    }
    if (c == "fly" && game) { game->player.flying = a.size() > 1 && a[1] == "on"; continue; }
    if (c == "mode" && game) {
      std::string m = a.size() > 1 ? a[1] : "place";
      game->mode = m == "break" ? ToolMode::Break : m == "inside" ? ToolMode::Inside : m == "grab" ? ToolMode::Grab
                   : m == "tweak" ? ToolMode::Tweak : m == "select" ? ToolMode::Select : ToolMode::Place;
      continue;
    }
    if (c == "tweak" && game) {  // tweak X Y Z: the panel of the block at that cell (blocks); tweak close
      if (a.size() > 1 && a[1] == "close") game->closeTweak();
      else game->openTweak(ivec3((int)f(1), (int)f(2), (int)f(3)));
      continue;
    }
    if (c == "slot" && game) { game->selected = std::clamp((int)f(1), 0, 8); continue; }
    if (c == "item" && game) {  // item slot model texture [texB mix]
      int slot = (int)f(1);
      int m = reg.modelId(a.size() > 2 ? a[2] : "full"), t = reg.textureId(a.size() > 3 ? a[3] : "stone");
      if (m >= 0 && t >= 0 && slot >= 0 && slot < 9) {
        if (a.size() > 5) {
          uint8_t p[4] = {128, 128, 128, 0};
          game->hotbar[slot] = reg.mixed(m, t, std::max(0, reg.textureId(a[4])), atoi(a[5].c_str()), p);
        } else {
          game->hotbar[slot] = reg.simple(m, t);
        }
      }
      continue;
    }
    if (c == "atlas" && game) {  // light atlas use (tests)
      long long held = 0, rowsHeld = 0, wanted = 0;
      int n = 0, none = 0;
      for (auto& kv : game->ren.chunks()) {
        n++;
        if (kv.second.lightBase < 0) { none++; wanted += kv.second.lightCount; continue; }
        held += kv.second.lightCount;
        rowsHeld += (kv.second.lightCount + LightAtlas::W - 1) / LightAtlas::W;
      }
      logInfo("[test] atlas: light %d of %d rows in %d pages, %d MB (chunks %d hold %lld texels, %lld rows; %d without light, "
              "wanting %lld texels), detail %d of %d rows",
              game->ren.light.usedRows(), game->ren.light.maxRows(), game->ren.light.pages(), (int)(game->ren.light.bytes() >> 20), n,
              held, rowsHeld, none, wanted, game->ren.detail.usedRows(), game->ren.detail.totalTexels() / LightAtlas::W);
      continue;
    }
    if (c == "lightcell" && game) {  // lightcell dx dy dz: the light faces of a cell (relative to the player's feet)
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      logInfo("[test] lightcell %s", game->lighting.debugCell(o + ivec3((int)f(1), (int)f(2), (int)f(3))).c_str());
      continue;
    }
    if (c == "darkscan" && game) {  // polygon faces near the player that are black although lit (tests)
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      int shown = 0, dark = 0, total = 0;
      for (int cz = -1; cz <= 1; cz++)
        for (int cy = -1; cy <= 1; cy++)
          for (int cx = -1; cx <= 1; cx++) {
            ivec3 cp((o.x >> CS_BITS) + cx, (o.y >> CS_BITS) + cy, (o.z >> CS_BITS) + cz);
            auto lc = game->lighting.get(cp);
            if (!lc) continue;
            for (size_t i = lc->greedy; i < lc->faces.size(); i++) {
              const LightFace& lf = lc->faces[i];
              if (lf.kind < 2) continue;
              total++;
              vec3 e = decodeLightTexel(lc->enc[i].load());
              if (e.x + e.y + e.z > 0.05f || (lc->enc[i].load() >> 24) != 255) continue;
              dark++;
              if (shown++ >= 6) continue;
              vec3 c = lc->origin + vec3(lf.x, lf.y, lf.z) / 16.0f;
              ivec3 cell(ifloor(c.x - lf.nx / 127.0f * 0.01f), ifloor(c.y - lf.ny / 127.0f * 0.01f), ifloor(c.z - lf.nz / 127.0f * 0.01f));
              std::string nb;
              for (int f = 0; f < 6; f++) {
                uint32_t st = game->world->get(cell + DIRS[f]);
                const BlockState& bs = reg.state(st);
                nb += " " + std::to_string(f) + ":" + (bs.n ? reg.model(bs.l[0].model).name + "/r" + std::to_string(bs.l[0].rot) : std::string("air"));
              }
              const BlockState& me = reg.state(game->world->get(cell));
              logInfo("[test] dark kind %d at %.2f %.2f %.2f n %d %d %d uv (%d %d %d)(%d %d %d) cell %s/r%d |%s", lf.kind, c.x, c.y, c.z, lf.nx, lf.ny, lf.nz,
                      lf.u[0], lf.u[1], lf.u[2], lf.v[0], lf.v[1], lf.v[2], me.n ? reg.model(me.l[0].model).name.c_str() : "air", me.n ? me.l[0].rot : 0, nb.c_str());
            }
          }
      logInfo("[test] darkscan: %d of %d polygon faces dark", dark, total);
      continue;
    }
    if (c == "time" && game) {  // time t [day]
      game->world->time = f(1);
      if (a.size() > 2) game->world->day = (int64_t)f(2);
      if (game->onClockChanged) game->onClockChanged();  // (as the World tab's dial does: shared)
      continue;
    }
    if (c == "layer" && game) {
      // layer dx dy dz model texture: adds a layer inside the block there (as the Inside mode does)
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      ivec3 p = o + ivec3((int)f(1), (int)f(2), (int)f(3));
      int m = reg.modelId(a.size() > 4 ? a[4] : "full"), t = reg.textureId(a.size() > 5 ? a[5] : "stone");
      if (m >= 0 && t >= 0) {
        uint32_t ns = reg.withLayer(game->world->get(p), reg.state(reg.simple(m, t)).l[0]);
        if (ns) game->world->set(p, ns);
      }
      continue;
    }
    if (c == "fill" && game) {
      // fill dx0 dy0 dz0 dx1 dy1 dz1 model texture [textureB mix p0 p1 p2 p3] (relative to the player's feet,
      // voxels; mix: a mixing mode by name, spaces as _, e.g. Gradient_V; parameters 0-255)
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      int m = a.size() > 7 ? reg.modelId(a[7]) : reg.modelFull;
      int t = a.size() > 8 ? reg.textureId(a[8]) : reg.texStone;
      uint32_t st = (a.size() > 8 && a[8] == "air") ? 0u : reg.simple(std::max(0, m), std::max(0, t));
      if (st && a.size() > 10) {
        int tb = std::max(0, reg.textureId(a[9])), mix = 0;
        for (int i = 0; i < MIX_COUNT; i++) {
          std::string n = kMixNames[i];
          std::replace(n.begin(), n.end(), ' ', '_');
          if (n == a[10]) mix = i;
        }
        uint8_t p[4] = {128, 128, 128, 0};
        for (int i = 0; i < 4; i++)
          if (a.size() > (size_t)(11 + i)) p[i] = (uint8_t)std::clamp((int)f(11 + i), 0, 255);
        st = reg.mixed(std::max(0, m), std::max(0, t), tb, mix, p);
      }
      int x0 = (int)f(1), y0 = (int)f(2), z0 = (int)f(3), x1 = (int)f(4), y1 = (int)f(5), z1 = (int)f(6);
      for (int y = std::min(y0, y1); y <= std::max(y0, y1); y++)
        for (int z = std::min(z0, z1); z <= std::max(z0, z1); z++)
          for (int x = std::min(x0, x1); x <= std::max(x0, x1); x++) game->world->set(o + ivec3(x, y, z), st);
      continue;
    }
    if (c == "ignite" && game) {  // ignite dx dy dz [fuse]: sets off the explosive there (relative to the feet)
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      ivec3 at = o + ivec3((int)f(1), (int)f(2), (int)f(3));
      uint32_t st = game->world->get(at);
      logInfo("[test] ignite %d %d %d: state %u, explosive %.1f", at.x, at.y, at.z, st, reg.explosiveOf(st));
      game->blasts.ignite(at, a.size() > 4 ? f(4) : -1.0f);
      continue;
    }
    if (c == "waitblasts" && game) {  // waitblasts SECS: until every fuse has burned and every blast is in
      if (!game->blasts.idle()) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: %s (blasts still going)", line.c_str());
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      continue;
    }
    if (c == "blaststats" && game) {  // main-thread time on explosives since the last blaststats
      logInfo("[test] blasts: %d frames, main thread avg %.2f ms, max %.2f ms, particles %d, bodies %d",
              game->blastFrames, game->blastFrames ? game->blastMsSum / game->blastFrames : 0.0, game->blastMsMax,
              (int)game->particles(), (int)game->bodies.list().size());
      game->blastMsMax = game->blastMsSum = 0;
      game->blastFrames = 0;
      continue;
    }
    if (c == "cmdstats" && game) {  // main-thread time on commands since the last cmdstats (frames they were busy)
      logInfo("[test] commands: %d frames, main thread avg %.2f ms, max %.2f ms", game->cmdFrames,
              game->cmdFrames ? game->cmdMsSum / game->cmdFrames : 0.0, game->cmdMsMax);
      game->cmdMsMax = game->cmdMsSum = 0;
      game->cmdFrames = 0;
      continue;
    }
    if (c == "modified" && game) {  // the chunks edited so far (where and how many)
      auto list = game->world->modifiedList();
      ivec3 lo(INT_MAX, INT_MAX, INT_MAX), hi(INT_MIN, INT_MIN, INT_MIN);
      for (ivec3 m : list)
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], m[k]); hi[k] = std::max(hi[k], m[k]); }
      logInfo("[test] modified chunks %d, from %d %d %d to %d %d %d", (int)list.size(), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
      continue;
    }
    if (c == "bodies" && game) {
      for (auto& b : game->bodies.list())
        logInfo("[test] body %u pos %.2f %.2f %.2f size %d %d %d cells %d state %d parts %d turned %d q %.3f %.3f %.3f %.3f collide %d %d %d", b->id,
                b->pos.x, b->pos.y, b->pos.z, b->look->size.x, b->look->size.y, b->look->size.z, b->look->count, (int)b->state,
                (int)b->partKeys.size(), (int)b->turned, b->q.x, b->q.y, b->q.z, b->q.w, b->shape->size.x, b->shape->size.y, b->shape->size.z);
      logInfo("[test] player %.2f %.2f %.2f  time %.4f  exposure %.2f (target %.2f, scene %.3f)", game->player.pos.x, game->player.pos.y,
              game->player.pos.z, game->world->time, game->exposure, game->exposureTarget, game->exposureAvg);
      logInfo("[test] view %dx%d  light %d  quality %d  lod %d active %d tiles %d", game->viewWidth(), game->viewHeight(), g_settings.lightMode,
              g_settings.lightQuality, (int)g_settings.lod, (int)game->lod.active(), game->lod.stats().tiles);
      continue;
    }
    if (c == "turnbodies" && game) {  // turnbodies DEG [SECS]: once there is a body (fails after SECS), every body
      if (game->bodies.list().empty()) {  // turned DEG about the vertical (host; tests)
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(2, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: %s (no bodies)", line.c_str());
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      int n = 0;
      for (auto& b : game->bodies.list()) { game->bodies.turnBody(*b, qmul(qaxis(vec3(0, 1, 0), f(1) * PI / 180), b->q), true); n++; }
      logInfo("[test] turned %d bodies", n);
      continue;
    }
    if (c == "waitturned" && game) {  // waitturned N SECS: until at least N bodies are turned (fails after SECS)
      int n = 0;
      for (auto& b : game->bodies.list()) n += b->turned ? 1 : 0;
      if (n < (int)f(1)) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(2, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: %s (%d turned)", line.c_str(), n);
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      continue;
    }
    if (c == "checkparts") {  // checkparts N: the renderer draws exactly N body parts (none left from another world)
      int n = (int)ren.partKeys().size();
      if (n != (int)f(1)) {
        logError("[test] FAILED: %s (%d parts)", line.c_str(), n);
        testFailed_ = true;
      }
      continue;
    }
    if (c == "framebench" && game) {  // framebench label seconds: frame times over a fixed time
      bench_ = Bench();
      bench_.on = true;
      bench_.label = a.size() > 1 ? a[1] : "frames";
      bench_.minTime = bench_.timeout = f(2, 5);
      bench_.all = true;
      bench_.t0 = SDL_GetTicksNS();
      const LightingStats& ls = game->lighting.stats;
      bench_.evals0 = ls.evals;
      bench_.rays0 = ls.rays;
      bench_.up0 = ls.uploaded;
      return;
    }
    if (c == "lightbench" && game) {  // lightbench label [timeout] [all]
      bench_ = Bench();
      bench_.on = true;
      bench_.label = a.size() > 1 ? a[1] : "bench";
      bench_.timeout = f(2, 60);
      bench_.all = a.size() > 3 && a[3] == "all";
      bench_.t0 = SDL_GetTicksNS();
      const LightingStats& ls = game->lighting.stats;
      bench_.evals0 = ls.evals;
      bench_.rays0 = ls.rays;
      bench_.up0 = ls.uploaded;
      return;
    }
    if (c == "lodstats" && game) {  // lodstats label: what distant terrain has made so far, and the work it took
      const LodStats& L = game->lod.stats();
      logInfo("[test] lodstats %s at %.1f s: %d columns made, %.0f ms each; %d exact, %d to make (%d in view), %d made, %.0f "
              "ms each, %.1f s of work in all (%.1f s of a core); %d jobs, %d waiting; camera at %.0f %.0f %.0f",
              a.size() > 1 ? a[1].c_str() : "", SDL_GetTicks() / 1000.0, L.made, L.genMs, L.exact, L.exactWaiting,
              L.exactWaitingInView, L.exactMade, L.exactMs, L.exactWorkMs / 1000.0, L.exactCpuMs / 1000.0, L.jobs, L.queued,
              game->player.pos.x, game->player.pos.y, game->player.pos.z);
      continue;
    }
    if (c == "lodcover" && game) {
      // lodcover: every place around the camera, out to the view distance, is drawn by one level of distant terrain:
      // by none would be a hole, by two a coarse level showing through a finer one
      int points = 0, holes = 0, doubles = 0;
      game->lod.coverage(game->cam.pos, points, holes, doubles);
      logInfo("[test] distant terrain: of %d places around, %d are drawn by no level and %d by more than one", points, holes, doubles);
      if (points == 0 || holes || doubles) {
        logError("[test] FAILED: lodcover");
        testFailed_ = true;
      }
      return;
    }
    if (c == "lodstall" && game) {  // lodstall LEVEL: every other tile column of that level is gone, as for lack of memory
      game->lod.testStall((int)f(1, 2));
      continue;
    }
    if (c == "lodsame" && game) {
      // lodsame [SECS]: the distant terrain drawn with only the quads that can show is the same picture as with every
      // quad of the tiles in view. The clock of the animations stands still meanwhile, and two frames drawn alike
      // have to come out alike before and after: while they do not (light or tiles still arriving, the exposure
      // settling after a turn), it is tried again on a later frame, for SECS real seconds.
      auto grab = [&](bool whole, int& quads) {
        game->lod.drawWhole = game->ren.lodWhole = whole;
        ui.beginFrame(pw, ph, safeArea(), SDL_GetTicks() / 1000.0);
        drawScreen(0.0001f);
        ui.endFrame();
        quads = game->ren.stats.lodQuads;
        std::vector<uint8_t> px((size_t)pw * ph * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        return px;
      };
      auto differ = [](const std::vector<uint8_t>& x, const std::vector<uint8_t>& y) {
        size_t n = 0;
        for (size_t i = 0; i + 3 < x.size(); i += 4) n += x[i] != y[i] || x[i + 1] != y[i + 1] || x[i + 2] != y[i + 2];
        return n;
      };
      int qAll = 0, qShown = 0, q = 0;
      const bool stats = g_settings.showStats;
      g_settings.showStats = false;  // (its numbers change every frame)
      game->ren.testClock = std::fmod(nowSeconds(), 3600.0);
      const auto first = grab(true, qAll), whole = grab(true, q), shown = grab(false, qShown), last = grab(true, q);
      game->ren.testClock = -1;
      game->lod.drawWhole = game->ren.lodWhole = false;
      g_settings.showStats = stats;
      const size_t unsteady = differ(first, whole) + differ(whole, last), diff = differ(whole, shown);
      if (unsteady) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 30);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
      }
      realWaitUntil_ = 0;
      if (unsteady || diff) {  // the two pictures that differ, to look at
        const std::vector<uint8_t>* px[2] = {differ(first, whole) ? &first : &whole, differ(first, whole) ? &whole : unsteady ? &last : &shown};
        const char* names[2] = {"lodsame_a.png", "lodsame_b.png"};
        for (int k = 0; k < 2; k++) {
          std::vector<uint8_t> flipped(px[k]->size());
          for (int y = 0; y < ph; y++) memcpy(&flipped[(size_t)y * pw * 4], &(*px[k])[(size_t)(ph - 1 - y) * pw * 4], (size_t)pw * 4);
          for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
          stbi_write_png(pathJoin(shotDir_, names[k]).c_str(), pw, ph, 4, flipped.data(), pw * 4);
        }
      }
      if (unsteady) {
        logError("[test] FAILED: lodsame: the picture does not hold still (%zu pixels change by themselves)", unsteady);
        testFailed_ = true;
      } else if (diff) {
        logError("[test] FAILED: lodsame: %zu pixels differ with %d of the %d quads drawn", diff, qShown, qAll);
        testFailed_ = true;
      } else logInfo("[test] distant terrain: the same picture with %d of %d quads drawn", qShown, qAll);
      continue;
    }
    if (c == "setting") {
      std::string k = a.size() > 1 ? a[1] : "";
      if (k == "light") g_settings.lightMode = (int)f(2);
      if (k == "quality") g_settings.lightQuality = (int)f(2);
      if (k == "distance") g_settings.renderDistance = (int)f(2);
      if (k == "stats") g_settings.showStats = f(2) != 0;
      if (k == "reducemotion") g_settings.reduceMotion = f(2) != 0;
      if (k == "otherspreviews") g_settings.othersPreviews = f(2) != 0;
      if (k == "lod") g_settings.lod = f(2) != 0;
      if (k == "lodkm") g_settings.lodKm = std::clamp((int)f(2), 1, Settings::kLodKmMax);
      if (k == "loddetail") g_settings.lodDetail = std::clamp((int)f(2), 0, 3);
      if (k == "lodcards") g_settings.lodCards = std::clamp((int)f(2), 0, 2);
      if (k == "detail") g_settings.lightDetail = std::clamp((int)f(2), 1, Lighting::kMaxDetail), g_settings.lightDetailAuto = false;
      if (k == "detailauto") g_settings.lightDetailAuto = f(2) != 0;
      if (k == "lightcull") g_settings.lightCull = f(2) != 0;
      if (k == "cavecull") g_settings.caveCull = f(2) != 0;
      if (k == "lightguard") g_settings.lightGuard = f(2) != 0;
      if (k == "gpulight") g_settings.gpuLight = f(2) != 0;
      if (k == "surface") g_settings.surface = std::clamp((int)f(2), 0, 2);
      if (k == "reflect") g_settings.reflections = std::clamp((int)f(2), 0, 2);
      if (k == "texdebug") g_settings.texDebug = std::clamp((int)f(2), 0, 5);
      if (k == "daycycle") {  // (the world's own: applies to the next world created or opened, and the one open)
        testCycle_ = f(2) != 0 ? 1 : 0;
        if (game) game->world->timeCycle = testCycle_ != 0;
      }
      if (k == "res") g_settings.resScale = std::clamp((float)f(2), 0.4f, 1.0f), g_settings.resAuto = false;
      if (k == "resauto") g_settings.resAuto = f(2) != 0;
      if (k == "fov") g_settings.fov = std::clamp((float)f(2), 50.0f, 110.0f);
      if (k == "settingstab") settingsTab_ = (int)f(2);
      continue;
    }
    if (c == "key" && game) {
      std::string kn = a.size() > 1 ? a[1] : "";
      std::replace(kn.begin(), kn.end(), '_', ' ');  // key names with spaces: Left_Shift
      SDL_Keycode k = SDL_GetKeyFromName(kn.c_str());
      if (k == SDLK_UNKNOWN) logInfo("[test] unknown key %s", kn.c_str());
      std::string how = a.size() > 2 ? a[2] : "press";
      if (how == "down" || how == "press") game->keyDown((int)k, false);
      if (how == "up" || how == "press") game->keyUp((int)k);
      continue;
    }
    if (c == "pause" && game) {  // pause [game|world|tutorials]: the pause menu on that tab; "pause off" resumes
      std::string t = a.size() > 1 ? a[1] : "game";
      game->paused = t != "off";
      pauseTab_ = t == "world" ? 1 : t == "tutorials" ? 2 : 0;
      // pause tutorials WORDS: at the lesson they name
      if (pauseTab_ == 2) tutorials_.show(line.size() > 16 ? line.substr(16) : "");
      continue;
    }
    if (c == "ghost" && game) {  // ghost place|break|stamp X Y Z [X2 Y2 Z2] (a box of the held block; break: what is there) | ghost off
      std::string k = a.size() > 1 ? a[1] : "off";
      game->hasTestGhost = k != "off";
      if (game->hasTestGhost) {
        Game::BuildGhost g;
        g.look = k == "break" ? 2 : k == "stamp" ? 3 : 1;
        ivec3 p((int)f(2), (int)f(3), (int)f(4)), q = a.size() > 7 ? ivec3((int)f(5), (int)f(6), (int)f(7)) : p;
        g.lo = ivec3(std::min(p.x, q.x), std::min(p.y, q.y), std::min(p.z, q.z));
        g.hi = ivec3(std::max(p.x, q.x), std::max(p.y, q.y), std::max(p.z, q.z));
        g.at = g.lo;
        g.hasBox = true;
        for (int z = g.lo.z; z <= g.hi.z; z++)
          for (int y = g.lo.y; y <= g.hi.y; y++)
            for (int x = g.lo.x; x <= g.hi.x; x++) {
              uint32_t s = g.look == 2 ? game->world->get(ivec3(x, y, z)) : game->hotbar[game->selected];
              if (s) g.cells.push_back({ivec3(x, y, z) - g.at, s});
            }
        game->testGhost = std::move(g);
      }
      continue;
    }
    // the build tools: "shape NAME [options]" chooses a shape (single line wall floor box ball prism circle face) and
    // its options (smooth stepped filled hollow frame equal star; thick N, cut F, sides N, top F; Face: depth N,
    // whole edges inside border, overwrite, copy, diagonal; carve: Break carves with the held block); "carve X Y Z DX
    // DY DZ" carves once with the held block where that ray hits; "point X Y Z DX DY DZ [break]" sets its next point as a
    // click (PC) or a tap (phone) along that ray (Face: pushes, or pulls); "extra X Y Z" drops an extra point;
    // "build" builds what is drawn (the tick); "wheel open|close"
    if (c == "shape" && game) {
      BuildTool& t = *game->tool;
      std::string n = a.size() > 1 ? a[1] : "single";
      build::Shape s = build::Shape::Single;
      for (int i = 0; i < build::kShapes; i++) {
        std::string w = build::shapeName((build::Shape)i);
        for (char& ch : w) ch = (char)std::tolower((unsigned char)ch);
        if (w == n) s = (build::Shape)i;
      }
      t.setShape(s);
      t.opts = build::ShapeOpts();
      t.face = BuildTool::FaceOpts();
      t.carve = false;
      for (size_t i = 2; i < a.size(); i++) {
        const std::string& o = a[i];
        auto num = [&]() { return i + 1 < a.size() ? std::atof(a[++i].c_str()) : 0.0; };
        if (o == "smooth") t.opts.smooth = true;
        else if (o == "stepped") t.opts.smooth = false;
        else if (o == "filled") t.opts.fill = build::Fill::Filled;
        else if (o == "hollow") t.opts.fill = build::Fill::Hollow;
        else if (o == "frame") t.opts.fill = build::Fill::Frame;
        else if (o == "equal") t.opts.equal = true;
        else if (o == "star") t.opts.star = true;
        else if (o == "thick") t.opts.thick = (int)num();
        else if (o == "cut") t.opts.cut = num();
        else if (o == "sides") t.opts.sides = (int)num();
        else if (o == "top") t.opts.top = num();
        else if (o == "depth") t.face.depth = (int)num();
        else if (o == "whole") t.face.part = build::FacePart::Whole;
        else if (o == "edges") t.face.part = build::FacePart::Edges;
        else if (o == "inside") t.face.part = build::FacePart::Inside;
        else if (o == "border") t.face.part = build::FacePart::Border;
        else if (o == "overwrite") t.face.overwrite = true;
        else if (o == "copy") t.face.copy = true;
        else if (o == "diagonal") t.face.diagonal = true;
        else if (o == "carve") t.carve = true;
      }
      continue;
    }
    if (c == "carve" && game) {
      const bool ok = game->tool->carveAt(vec3(f(1), f(2), f(3)), vec3(f(4), f(5), f(6)));
      logInfo("[test] carve: %s: %s", ok ? "carved" : "nothing", game->tool->lastReport.c_str());
      continue;
    }
    if (c == "wheel" && game) {  // wheel open [powers] | wheel close: the Build wheel (powers: its Powers row opened up)
      game->tool->openWheel(a.size() > 1 && a[1] == "open");
      game->tool->openPowers(a.size() > 2 && a[2] == "powers");
      continue;
    }
    if (c == "point" && game) {
      const bool ok = game->tool->pointAlong(vec3(f(1), f(2), f(3)), vec3(f(4), f(5), f(6)), !(a.size() > 7 && a[7] == "break"));
      logInfo("[test] point: %s, %zu points: %s", ok ? "set" : "not set", game->tool->points().size(), game->tool->lastReport.c_str());
      continue;
    }
    if (c == "extra" && game) { game->tool->addExtra(ivec3((int)f(1), (int)f(2), (int)f(3))); continue; }
    // the build tools' repeats (cells' middles; "edge": their far corners): "repeat clear|on|off"; "repeat mirror X Y Z
    // [x] [y] [z] [edge]" (planes across those axes, x when none named); "repeat mirror3 X1 Y1 Z1 X2 Y2 Z2 X3 Y3 Z3" (one
    // plane through three cells); "repeat array X Y Z COUNT DX DY DZ [turn DEG]" (each copy DX DY DZ on, turned DEG more
    // about the upright through X Y Z); "repeat path COUNT follow|straight X Y Z X Y Z ..." (spread along the curve
    // through those cells); "repeat radial X Y Z SLICES [x|y|z] [edge]"; and Random from the hotbar: "random off",
    // "random any|turn SLOT..." (slots 0 to 8)
    if (c == "repeat" && game) {
      BuildTool& t = *game->tool;
      const std::string k = a.size() > 1 ? a[1] : "";
      auto cellMid = [&](size_t i) { return build::D3(std::floor(f(i)) + 0.5, std::floor(f(i + 1)) + 0.5, std::floor(f(i + 2)) + 0.5); };
      bool edge = false;
      for (size_t i = 2; i < a.size(); i++) edge = edge || a[i] == "edge";
      build::Repeat r;
      bool add = true;
      if (k == "clear") { t.repeats.clear(); add = false; }
      else if (k == "on" || k == "off") { t.repeatsOn = k == "on"; add = false; }
      else if (k == "mirror") {
        r.kind = build::Repeat::Mirror;
        r.point = cellMid(2) + (edge ? build::D3(0.5, 0.5, 0.5) : build::D3());
        r.planes = 0;
        for (size_t i = 5; i < a.size(); i++)
          if ((a[i] == "x" || a[i] == "y" || a[i] == "z") && r.planes < 3)
            r.normal[r.planes++] = build::D3(a[i] == "x", a[i] == "y", a[i] == "z");
        if (!r.planes) r.normal[r.planes++] = build::D3(1, 0, 0);
      } else if (k == "mirror3") {
        r.kind = build::Repeat::Mirror;
        const build::D3 p0 = cellMid(2), p1 = cellMid(5), p2 = cellMid(8);
        r.point = p0;
        r.planes = 1;
        r.normal[0] = build::normalize(build::cross(p1 - p0, p2 - p0));
      } else if (k == "array") {
        r.kind = build::Repeat::Array;
        r.point = cellMid(2);
        r.count = (int)f(5);
        const double turn = a.size() > 10 && a[9] == "turn" ? f(10) : 0.0;
        r.step = BuildTool::arrayStep(r.point, build::D3(f(6), f(7), f(8)), turn);
      } else if (k == "path") {
        r.kind = build::Repeat::Array;
        r.count = (int)f(2);
        r.follow = !(a.size() > 3 && a[3] == "straight");
        for (size_t i = 4; i + 2 < a.size(); i += 3) r.path.push_back(cellMid(i));
        if (!r.path.empty()) r.point = r.path[0];
      } else if (k == "radial") {
        r.kind = build::Repeat::Radial;
        r.point = cellMid(2) + (edge ? build::D3(0.5, 0.5, 0.5) : build::D3());
        r.count = (int)f(5);
        const std::string ax = a.size() > 6 ? a[6] : "y";
        r.normal[0] = build::D3(ax == "x", ax == "y" || (ax != "x" && ax != "z"), ax == "z");
      } else {
        logError("[test] FAILED: repeat %s: no such repeat", k.c_str());
        testFailed_ = true;
        continue;
      }
      if (add) {
        t.repeats.push_back(r);
        t.repeatsOn = true;
        t.selectRepeat((int)t.repeats.size() - 1);
      }
      logInfo("[test] repeat %s: %zu repeats, %zu copies", k.c_str(), t.repeats.size(), t.repeatCount());
      continue;
    }
    if (c == "random" && game) {
      BuildTool& t = *game->tool;
      const std::string k = a.size() > 1 ? a[1] : "off";
      t.randomOn = k != "off";
      t.randomInTurn = k == "turn";
      t.randomSlots = 0;
      for (size_t i = 2; i < a.size(); i++)
        if (int s = atoi(a[i].c_str()); s >= 0 && s < 9) t.randomSlots |= (uint16_t)(1u << s);
      continue;
    }
    // Select (mode select): "select X Y Z X Y Z" (its corners), "select none", "select connected X Y Z DX DY DZ" (the
    // blocks of one kind joined to the one that ray hits); "selact NAME" (copy cut paste duplicate move stack smear
    // erase fill replace mirror extrude clear, as the bar's buttons); the floating copy: "float X Y Z" (its anchor, its
    // bottom middle, pinned there), "float drop", "slide DX DY DZ N" (N cells along a way), "copies N", "stamp";
    // "stamphow exact|stepped|loose|carve", "overwrite all|solid|air"
    if (c == "select" && game) {
      BuildTool& t = *game->tool;
      const std::string k = a.size() > 1 ? a[1] : "";
      bool ok = true;
      if (k == "none") t.selectNone();
      else if (k == "connected") ok = t.selectConnected(vec3(f(2), f(3), f(4)), vec3(f(5), f(6), f(7)));
      else t.select(ivec3((int)f(1), (int)f(2), (int)f(3)), ivec3((int)f(4), (int)f(5), (int)f(6)));
      ivec3 lo(0, 0, 0), hi(0, 0, 0);
      const bool has = t.selection(lo, hi);
      logInfo("[test] select %s: %s, box %d %d %d .. %d %d %d, %zu joined: %s", k.c_str(), ok && has ? "selected" : "none", lo.x, lo.y,
              lo.z, hi.x, hi.y, hi.z, t.selMaskSize(), t.lastReport.c_str());
      continue;
    }
    if (c == "selact" && game) {
      BuildTool& t = *game->tool;
      const std::string k = a.size() > 1 ? a[1] : "";
      int which = -1;
      for (int i = 0; i < BuildTool::kSelActs; i++) {
        std::string w = BuildTool::selActName((BuildTool::SelAct)i);
        for (char& ch : w) ch = (char)std::tolower((unsigned char)ch);
        if (w == k) which = i;
      }
      if (which < 0) {
        logError("[test] FAILED: selact %s: no such action", k.c_str());
        testFailed_ = true;
        continue;
      }
      const bool ok = t.selAction((BuildTool::SelAct)which);
      logInfo("[test] selact %s: %s, floating %d: %s", k.c_str(), ok ? "done" : "not done", t.floating() ? 1 : 0, t.lastReport.c_str());
      continue;
    }
    if (c == "float" && game) {
      BuildTool& t = *game->tool;
      bool ok = true;
      if (a.size() > 1 && a[1] == "drop") t.dropFloat();
      else ok = t.floatAt(ivec3((int)f(1), (int)f(2), (int)f(3)));
      logInfo("[test] float: %s, floating %d", ok ? "done" : "not done", t.floating() ? 1 : 0);
      continue;
    }
    if (c == "slide" && game) {
      const bool ok = game->tool->slideFloat(ivec3((int)f(1), (int)f(2), (int)f(3)), (int)f(4, 1));
      logInfo("[test] slide: %s", ok ? "moved" : "not moved");
      continue;
    }
    if (c == "copies" && game) {
      game->tool->setFloatCopies((int)f(1, 1));
      logInfo("[test] copies: %d", game->tool->floatCopies());
      continue;
    }
    if (c == "stamp" && game) {
      const bool ok = game->tool->stampFloat();
      logInfo("[test] stamp: %s, floating %d: %s", ok ? "stamped" : "nothing", game->tool->floating() ? 1 : 0, game->tool->lastReport.c_str());
      continue;
    }
    if (c == "stamphow" && game) {
      const std::string k = a.size() > 1 ? a[1] : "exact";
      game->tool->stampHow = k == "stepped" ? BuildTool::StampHow::Stepped : k == "loose" ? BuildTool::StampHow::Loose
                             : k == "carve"  ? BuildTool::StampHow::Carve : BuildTool::StampHow::Exact;
      continue;
    }
    if (c == "overwrite" && game) {
      const std::string k = a.size() > 1 ? a[1] : "all";
      game->tool->overwrite = k == "solid" ? BuildTool::Overwrite::Solid : k == "air" ? BuildTool::Overwrite::Air : BuildTool::Overwrite::All;
      continue;
    }
    if (c == "power" && game) {  // power air|replace|fast|static|far|noclip on|off: a Build wheel power
      const std::string k = a.size() > 1 ? a[1] : "", v = a.size() > 2 ? a[2] : "on";
      const bool on = v != "off";
      Game::Powers& pw = game->powers;
      if (k == "air") pw.air = on;
      else if (k == "replace") pw.replace = on;
      else if (k == "fast") pw.fast = on;
      else if (k == "static") game->pad.fixed = on;
      else if (k == "far") pw.farReach = on;
      else if (k == "noclip") pw.noClip = on;
      logInfo("[test] power %s %s: reach %.1f, air %d (%.1f), replace %d, fast %d, far %d, noclip %d", k.c_str(), on ? "on" : "off",
              game->reach(), pw.air ? 1 : 0, game->airDistance(), pw.replace ? 1 : 0, pw.fast ? 1 : 0, pw.farReach ? 1 : 0,
              pw.noClip ? 1 : 0);
      continue;
    }
    if (c == "airdist" && game) {  // airdist N: Air place's distance (voxels)
      game->powers.airDist = std::clamp((int)f(1, 9), 3, 48);
      logInfo("[test] airdist: %.1f", game->airDistance());
      continue;
    }
    if (c == "survival" && game && game->cmds) {  // survival on|off: survival building (the rule)
      game->cmds->setRule("survival building", !(a.size() > 1 && a[1] == "off"));
      logInfo("[test] survival: %s, reach %.1f", game->buildSurvival ? "on" : "off", game->reach());
      continue;
    }
    if (c == "fastsweep" && game) {  // fastsweep X Y Z DX DY DZ DX DY DZ N place|break: Fast, a held button swept
      const vec3 o(f(1), f(2), f(3)), d0(f(4), f(5), f(6)), d1(f(7), f(8), f(9));
      const bool place = !(a.size() > 11 && a[11] == "break");
      game->toasts.clear();
      const int n = game->fastSweep(o, normalize(d0), normalize(d1), (int)f(10, 16), place);
      logInfo("[test] fastsweep: %d %s%s%s", n, place ? "placed" : "broken", game->toasts.empty() ? "" : ": ",
              game->toasts.empty() ? "" : game->toasts.back().text.c_str());
      continue;
    }
    if (c == "breakray" && game) {  // breakray X Y Z DX DY DZ [whole]: a tap of Break along that ray (whole: held)
      const vec3 o(f(1), f(2), f(3)), dv(f(4), f(5), f(6));
      const bool ok = game->breakAt(o, dv, a.size() > 7 && a[7] == "whole");
      logInfo("[test] breakray: %s", ok ? "broke" : "nothing");
      continue;
    }
    if (c == "build" && game) {
      const bool ok = game->tool->finish();
      logInfo("[test] build: %s: %s", ok ? "built" : "nothing", game->tool->lastReport.c_str());
      continue;
    }
    if (c == "hud" && game) { game->hudHidden = a.size() > 1 && a[1] == "off"; continue; }  // hud on|off
    if (c == "controls") { pcControls_ = a.size() > 1 && a[1] == "pc"; if (game) game->pcControls = pcControls_; continue; }
    // multiplayer between two test runs: "host FILE" opens the world and writes its code to FILE, "join FILE"
    // waits for that file and joins; "netwait playing|players N [seconds]" waits for the game to be joined
    if (c == "host") {
      std::string err;
      if (!netGame->openToFriends(err)) { logError("[test] FAILED: host: %s", err.c_str()); testFailed_ = true; continue; }
      if (a.size() > 1) writeTextFile(a[1], netGame->code);
      logInfo("[test] room %s", netGame->code.c_str());
      continue;
    }
    if (c == "join") {
      std::string code = a.size() > 1 ? a[1] : "";
      if (a.size() > 1 && fileExists(a[1])) readTextFile(a[1], code);
      else if (a.size() > 1 && a[1].find('/') != std::string::npos) {  // a file not written yet (the host is still loading)
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + 300;
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        realWaitUntil_ = 0;
        logError("[test] FAILED: no room code in %s", a[1].c_str());
        testFailed_ = true;
        continue;
      }
      realWaitUntil_ = 0;
      netGame->join(strTrim(code));
      continue;
    }
    if (c == "waitghost" && game) {  // waitghost LOOK [seconds]: another player's ghost of that look (1 place, 2 break, 3 stamp; 0 any) is shown here
      int want = (int)f(1, 0);
      bool ok = false;
      for (auto& kv : game->othersGhosts) ok |= want == 0 || kv.second.look == want;
      if (!ok) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(2, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: waitghost %d timed out", want);
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      for (auto& kv : game->othersGhosts)
        logInfo("[test] ghost of player %d: look %d, %zu cells%s", kv.first, kv.second.look, kv.second.cells.size(), kv.second.hasBox ? ", outlined" : "");
      continue;
    }
    if (c == "netwait") {
      std::string what = a.size() > 1 ? a[1] : "playing";
      double secs = what == "players" ? f(3, 60) : f(2, 60);
      bool ok = what == "players" ? netGame->readyClients() >= (int)f(2, 1)
              : what == "off"     ? netGame->role == NetGame::Role::Off
              : what == "mods"    ? netGame->step == NetGame::Step::ConfirmMods
                                  : (netGame->step == NetGame::Step::Playing && game && game->ready);
      if (!ok) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + secs;
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: netwait %s timed out (%s)", what.c_str(), netGame->status.c_str());
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      continue;
    }
    if (c == "acceptmods") { netGame->acceptMods(true); continue; }
    if (c == "sleep") {  // real seconds (the other test run keeps its own pace)
      if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 1);
      if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
      realWaitUntil_ = 0;
      continue;
    }
    if (c == "say" && game) { game->sendChat(line.substr(4)); continue; }
    // keeping players in check, as Play together > Players does: mute NAME, unmute NAME, block NAME (a player here,
    // or a name), unblock NAME, kick NAME, report NAME (logged); waitheard SECS NAME TEXT: until NAME's last lines
    // (as a report shows them, muted or not) have TEXT
    if (c == "mute" || c == "unmute" || c == "block" || c == "unblock" || c == "kick" || c == "report" || c == "waitheard") {
      bool waits = c == "waitheard";
      std::string who = a.size() > (waits ? 2u : 1u) ? a[waits ? 2 : 1] : "";
      int id = -1;
      auto list = netGame->playerList();
      for (size_t k = 1; k < list.size(); k++)
        if (list[k].name == who) id = list[k].id;
      if (c == "unblock") {
        auto& b = g_settings.blocked;
        b.erase(std::remove(b.begin(), b.end(), who), b.end());
        continue;
      }
      if (c == "block" && id < 0) {  // (not here: by name)
        if (!g_settings.isBlocked(who)) g_settings.blocked.push_back(who);
        continue;
      }
      if (waits) {
        size_t at = 0;
        for (int k = 0; k < 3 && at != std::string::npos; k++) at = line.find(' ', at + 1);
        std::string want = at == std::string::npos ? "" : line.substr(at + 1);
        bool ok = id >= 0 && netGame->reportText(id).find(want) != std::string::npos;
        if (!ok) {
          if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
          if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
          logError("[test] FAILED: waitheard: %s never said '%s'", who.c_str(), want.c_str());
          testFailed_ = true;
        }
        realWaitUntil_ = 0;
        continue;
      }
      if (id < 0) { logError("[test] FAILED: %s: no player %s", c.c_str(), who.c_str()); testFailed_ = true; continue; }
      if (c == "mute" || c == "unmute") netGame->setMuted(id, c == "mute");
      else if (c == "block") netGame->block(id);
      else if (c == "kick") netGame->kick(id);
      else reportPlayer(id);
      continue;
    }
    // typing as a player would: "chattype TEXT" types into what has the keyboard (the chat once it is open),
    // "uikey KEY [ctrl|shift|ctrl+shift]" presses a key as the keyboard does (to the text being typed, else the game)
    if (c == "chattype") { ui.textInput(line.size() > 9 ? line.substr(9).c_str() : ""); waitFrames_ = 2; return; }
    if (c == "uikey") {
      std::string kn = a.size() > 1 ? a[1] : "";
      std::replace(kn.begin(), kn.end(), '_', ' ');
      SDL_Keycode k = SDL_GetKeyFromName(kn.c_str());
      if (k == SDLK_UNKNOWN) logInfo("[test] unknown key %s", kn.c_str());
      std::string m = a.size() > 2 ? a[2] : "";
      int mods = (m.find("ctrl") != std::string::npos ? SDL_KMOD_LCTRL : 0) | (m.find("shift") != std::string::npos ? SDL_KMOD_LSHIFT : 0);
      keyEvent((int)k, mods, false);
      if (game && !ui.textEntryActive()) game->keyUp((int)k);
      waitFrames_ = 2;
      return;
    }
    if (c == "cmd" && game) {  // cmd LINE: a command, as typed in the chat
      double t0 = nowSeconds();
      game->runCommand(line.substr(4));
      double ms = (nowSeconds() - t0) * 1000.0;
      if (ms > 1.0) logInfo("[test] the command took %.2f ms of the frame it was sent in", ms);
      continue;
    }
    if (c == "setcblock" && game) {  // setcblock X Y Z TEXT: a command block's commands, as its panel sets them
      size_t at = 0;
      for (int k = 0; k < 4 && at != std::string::npos; k++) at = line.find(' ', at + 1);
      ivec3 p((int)f(1), (int)f(2), (int)f(3));
      cmd::CmdBlock b;
      if (game->cmds)
        if (const cmd::CmdBlock* cur = game->cmds->blocks.get(p)) b = *cur;
      b.text = at == std::string::npos ? "" : line.substr(at + 1);
      game->setCmdBlock(p, b);
      continue;
    }
    if (c == "waitnetcheck") {  // waitnetcheck SECS: until the connection check has ended
      if (netCheck_ && netCheck_->running()) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 30);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: %s", line.c_str());
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      if (netCheck_) logInfo("[test] connection check: %s", netCheck_->result().summary().c_str());
      continue;
    }
    if (c == "waitcmds" || c == "waitchat" || c == "waitcblock" || c == "waitdef" || c == "waitfingers") {
      // waitcmds SECS: until the commands running here are done; waitfingers SECS: until every finger a tap, drag,
      // holddrag or hold put down is lifted (they run beside the lines after them); waitchat SECS TEXT: until a chat
      // line has TEXT;
      // waitcblock SECS X Y Z TEXT: until the command block there holds TEXT (here: a visitor sees what the host has);
      // waitdef SECS NAME: until NAME is known here as a definition (a visitor learns the host's)
      bool ok = true;
      if (c == "waitcmds") ok = !game || !game->cmds || !game->cmds->busy();
      else if (c == "waitfingers") ok = fakes_.empty();
      else if (c == "waitdef") ok = game && a.size() > 2 && game->isDefName(a[2]);
      else if (c == "waitcblock") {
        size_t at = 0;
        for (int k = 0; k < 5 && at != std::string::npos; k++) at = line.find(' ', at + 1);
        std::string want = at == std::string::npos ? "" : line.substr(at + 1);
        const cmd::CmdBlock* b = game && game->cmds ? game->cmds->blocks.get(ivec3((int)f(2), (int)f(3), (int)f(4))) : nullptr;
        ok = b && b->text.find(want) != std::string::npos;
      } else {
        size_t at = line.find(' ');
        if (at != std::string::npos) at = line.find(' ', at + 1);
        std::string want = at == std::string::npos ? "" : line.substr(at + 1);
        ok = false;
        if (game)
          for (auto& l : game->chat) ok = ok || l.text.find(want) != std::string::npos;
      }
      if (!ok) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
        logError("[test] FAILED: %s", line.c_str());
        if (game)
          for (size_t k = game->chat.size() > 12 ? game->chat.size() - 12 : 0; k < game->chat.size(); k++)
            logInfo("[test]   chat: %s", game->chat[k].text.c_str());
        testFailed_ = true;
      }
      realWaitUntil_ = 0;
      continue;
    }
    if (c == "netlog") {
      logInfo("[test] net role %d step %d status '%s' code %s", (int)netGame->role, (int)netGame->step, netGame->status.c_str(), netGame->code.c_str());
      for (auto& p : netGame->playerList()) logInfo("[test]   player %d %s", p.id, p.name.c_str());
      if (game) {
        for (auto& av : game->avatars) logInfo("[test]   avatar %s at %.1f %.1f %.1f", av.name.c_str(), av.pos.x / 3, av.pos.y / 3, av.pos.z / 3);
        for (auto& ch : game->chat) logInfo("[test]   chat: %s", ch.text.c_str());
        logInfo("[test]   mods active: %d (session %d)", (int)mods.active().size(), (int)mods.sessionActive);
      }
      continue;
    }
    if (c == "avatar" && game) {  // avatar NAME x y z yaw [crouch]: a stand-in player (metres, degrees)
      Game::Avatar av;
      av.id = 900 + (int)game->avatars.size();
      av.name = a.size() > 1 ? a[1] : "Someone";
      av.pos = vec3(f(2), f(3), f(4)) * 3.0f;
      av.yaw = f(5) * PI / 180;
      av.crouching = a.size() > 6 && a[6] == "crouch";
      av.color = Color(90, 160, 220);
      game->avatars.push_back(av);
      continue;
    }
    if (c == "name") { g_settings.playerName = a.size() > 1 ? a[1] : "Player"; continue; }
    if (c == "click" && game) {  // click left|right|middle [down|up|press]: PC mouse buttons
      std::string b = a.size() > 1 ? a[1] : "left", how = a.size() > 2 ? a[2] : "press";
      int btn = b == "right" ? SDL_BUTTON_RIGHT : b == "middle" ? SDL_BUTTON_MIDDLE : SDL_BUTTON_LEFT;
      if (how == "down" || how == "press") game->mouseButton(btn, true);
      if (how == "up" || how == "press") game->mouseButton(btn, false);
      waitFrames_ = 2;
      return;
    }
    if (c == "pad" && game) {  // pad reset | pad size N | pad turn ax ay az deg: the rotation pad, as its menu sets it
      std::string what = a.size() > 1 ? a[1] : "";
      if (what == "reset") game->pad.resetAll();
      if (what == "size") game->pad.size = std::clamp((int)f(2, 16), PlacePad::kMinSize, PlacePad::kMaxSize);
      if (what == "turn") game->pad.turn(ivec3((int)f(2), (int)f(3), (int)f(4)), f(5));
      continue;
    }
    if (c == "rules") { g_settings.rulesAccepted = a.size() > 1 && a[1] == "agree" ? kRulesVersion : 0; continue; }  // rules agree|reset
    if (c == "creative" && game) { game->creative->open = a.size() > 1 && a[1] == "on"; continue; }
    if (c == "search" && game) { game->creative->setSearch(line.size() > 7 ? line.substr(7) : ""); continue; }
    if (c == "picker" && game) {
      // picker 0|1 [#rrggbb [MODE [AMOUNT]]]: the creative menu open with its colour picker on texture A or B, in that
      // colour (MODE as one word: softlight; AMOUNT in %); picker off: the picker closed
      if (a.size() > 1 && a[1] == "off") {
        game->creative->closePicker();
        continue;
      }
      const int slot = std::clamp((int)f(1, 0), 0, 1);
      uint32_t rgb = 0xc03020;
      if (a.size() > 2) parseHexColour(a[2], rgb);
      int mode = a.size() > 3 ? paintModeNamed(a[3]) : (int)PAINT_PAINT;
      if (mode <= PAINT_NONE) mode = PAINT_PAINT;
      game->creative->open = true;
      game->creative->paint[slot] = Paint::of(rgb, mode, std::clamp((int)std::lround(f(4, 100) * 2.55f), 0, 255));
      game->creative->openPicker(slot);
      continue;
    }
    if (c == "mixing" && game) { game->creative->mixing = a.size() > 1 && a[1] == "on"; game->creative->settings = a.size() > 2 && a[2] == "settings"; continue; }
    if (c == "check" || c == "waitfor") {
      // check EXPR: a Lua expression that must be true; waitfor SECS EXPR: until it is (real seconds)
      size_t at = line.find(' ');
      if (c == "waitfor" && at != std::string::npos) at = line.find(' ', at + 1);
      std::string expr = at == std::string::npos ? "false" : line.substr(at + 1), err;
      bool ok = mods.lua.run("if not (" + expr + ") then error('false', 0) end", "check", err);
      if (!ok && c == "waitfor") {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
      }
      realWaitUntil_ = 0;
      if (!ok) {
        logError("[test] FAILED: %s (%s)", line.c_str(), err.c_str());
        testFailed_ = true;
      }
      continue;
    }
    if (c == "lua") {
      std::string code = line.substr(4), err;
      if (!mods.lua.run(code, "test", err)) logError("[test] lua: %s", err.c_str());
      continue;
    }
    if (c == "save" && game) { game->save(); continue; }
    if (c == "texdump") {  // texdump FILE: every texture's measured colour, opacity and light, as CSV (in --shots)
      // (cover: the share of a face of each kind that is drawn, top, side and underside: cut out holes are not)
      std::string out = "name,pattern,albedo_r,albedo_g,albedo_b,luminance,opacity,glow,emit_r,emit_g,emit_b,cover_top,cover_side,cover_under\n";
      for (int i = 0; i < reg.textureCount(); i++) {
        const TextureDef& t = reg.tex(i);
        float lum = 0.2126f * t.albedo.x + 0.7152f * t.albedo.y + 0.0722f * t.albedo.z;
        out += strFormat("%s,%d,%.4f,%.4f,%.4f,%.4f,%.3f,%.2f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f\n", t.name.c_str(), (int)t.pattern, t.albedo.x,
                         t.albedo.y, t.albedo.z, lum, t.opacity, t.glow, t.emission.x, t.emission.y, t.emission.z, t.faceCover[0],
                         t.faceCover[1], t.faceCover[2]);
      }
      if (!writeTextFile(pathJoin(shotDir_, a.size() > 1 ? a[1] : "textures.csv"), out)) logError("[test] texdump: can't write");
      continue;
    }
    if (c == "probe" && game) {  // probe dx dy dz face: the light of one face, relative to the player's feet
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      ivec3 p = o + ivec3((int)f(1), (int)f(2), (int)f(3));
      logInfo("[test] probe %d %d %d face %d: %s", p.x, p.y, p.z, (int)f(4), game->lighting.debugFace(p, (int)f(4)).c_str());
      continue;
    }
    if (c == "waitlit" && game) {
      // waitlit SECS [bodies]: until the light of everything in view is worked out (with bodies: there is a rigid body,
      // and the light of every one is, at the detail it has so far: more detail may still be on its way); fails after
      // SECS and says what is not
      const bool bodies = a.size() > 2 && a[2] == "bodies";
      const LightingStats& ls = game->lighting.stats;
      const bool ok = bodies ? !game->bodies.list().empty() && ls.bodiesDone : ls.viewDone;
      if (!ok) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
      }
      realWaitUntil_ = 0;
      if (ok) {
        logInfo("[test] %s lit", bodies ? "every body" : "everything in view");
      } else {
        logError("[test] FAILED: %s (%s)", line.c_str(), game->lighting.debugUnsettled(8).c_str());
        testFailed_ = true;
      }
      continue;
    }
    if (c == "waitlamp" && game) {
      // waitlamp SECS DX DY DZ FACE [LDX LDY LDZ] (relative to the player's feet): until the light face FACE (0..5:
      // +x -x +y -y +z -z) of that cell knows that the lamp at LDX LDY LDZ lights it (the highlights and relief of
      // placed lamps depend on it), or without a lamp, that no lamp does; fails after SECS
      ivec3 o(ifloor(game->player.pos.x), ifloor(game->player.pos.y), ifloor(game->player.pos.z));
      ivec3 p = o + ivec3((int)f(2), (int)f(3), (int)f(4)), lp = o + ivec3((int)f(6), (int)f(7), (int)f(8));
      float share = 0;
      vec3 mid, rest;
      bool known = game->lighting.lightDirAt(p, (int)f(5), share, mid, rest);
      vec3 d = mid - (lp.f() + vec3(0.5f, 0.5f, 0.5f));
      bool ok = a.size() > 8 ? known && share > 0 && dot(d, d) < 1.0f : known && share == 0;
      if (!ok) {
        if (realWaitUntil_ == 0) realWaitUntil_ = SDL_GetTicks() / 1000.0 + f(1, 60);
        if (SDL_GetTicks() / 1000.0 < realWaitUntil_) { scriptPos_--; return; }
      }
      realWaitUntil_ = 0;
      logInfo("[test] light of %d %d %d face %d: %s, lamps %.2f of it, their middle %.2f %.2f %.2f", p.x, p.y, p.z, (int)f(5),
              known ? "known" : "not known", share, mid.x, mid.y, mid.z);
      if (!ok) {
        logError("[test] FAILED: %s", line.c_str());
        testFailed_ = true;
      }
      continue;
    }
    if (c == "quit") {
      if (g_shaderErrors) {
        logError("[test] FAILED: %d shader(s) did not compile on %s", g_shaderErrors, g_glES ? "OpenGL ES" : "OpenGL");
        testFailed_ = true;
      }
      quitting = true;
      return;
    }
    logError("[test] unknown command: %s", line.c_str());
  }
  if (scriptPos_ >= script_.size() && fakes_.empty()) quitting = true;
}
