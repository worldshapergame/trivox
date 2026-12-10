#pragma once
// User settings (settings.json in the app's data folder).
#include <string>
#include <vector>

struct Settings {
  // Defaults are the same on phones and PCs (Auto picks resolution and light detail for each device), but for the
  // render distance, reflections, distant detail and distant trees.
  // Graphics
  // render distance in chunks (1 chunk = 32 voxels = 10.7 m). Phones start one lower: since the chunks reach it all
  // around (World::update, 10 December 2026), 4 draws as many chunks as 5 did before, when the outermost ring was left
  // out, or more, at the same time per frame on the phone benchmark (docs/distant-terrain.md).
#ifdef __ANDROID__
  int renderDistance = 4;
#else
  int renderDistance = 5;
#endif
  int lightMode = 1;          // 0 shadows, 1 path traced
  int lightQuality = 2;       // 0 low, 1 medium, 2 high, 3 unlimited
  int lightDetail = 1;        // light texels per voxel face edge (N x N per face), 1..8
  bool lightDetailAuto = true;   // pick the highest detail that keeps 60 fps
  bool gpuLight = true;          // path tracing on the graphics card where it can (PCs: OpenGL 4.3)
  // not saved: switches for measuring what view-dependent lighting work saves
  bool lightCull = true, lightGuard = true;
  bool caveCull = true;          // skip chunks hidden behind solid ground (off only to measure it)
  bool lod = true;            // unlimited view distance: terrain past the chunks as coarser and coarser voxels
  // 0 low .. 3 ultra: how big a distant voxel may look, in pixels of the 3D picture: 12, 8, 6, 4 (see lod/lod.h).
  // Phones start a step lower: with their small picture that is the detail High gave before detail went by pixels.
#ifdef __ANDROID__
  int lodDetail = 1;
#else
  int lodDetail = 2;
#endif
  int lodKm = 4;              // how far distant terrain reaches (km), up to kLodKmMax
  static constexpr int kLodKmMax = 256;
  // distant trees near the chunks: 0 as blocks, 1 as crossed cards cut out as their leaves on the nearest level of
  // distant terrain, 2 on the three nearest (LodManager::setCardLevels). Phones: blocks, as the cards cost them up
  // to a tenth more time per frame (docs/distant-terrain.md).
#ifdef __ANDROID__
  int lodCards = 0;
#else
  int lodCards = 2;
#endif
  static int lodCardLevels(int setting) { return setting <= 0 ? 0 : setting == 1 ? 1 : 3; }
  float fov = 50;
  float resScale = 1.0f;      // 3D render resolution scale (0.4-1 per axis)
  bool resAuto = true;        // pick the scale that keeps 60 fps
  bool showStats = false;
  // surface depth of the textures: 0 flat, 1 relief shading, 2 relief shading and parallax (on phones it costs about
  // what shading alone does: docs/phone-performance.md)
  int surface = 2;
  // reflections of the world on smooth surfaces (water, glass, polished stone, metal): 0 only the sky and the light
  // around, 1 near (rays follow 24 steps through the blocks around the camera), 2 far (64 steps). Needs surface depth.
#ifdef __ANDROID__
  int reflections = 1;
#else
  int reflections = 2;
#endif
  int texDebug = 0;           // not saved: a texture channel shown instead of the lit world (Renderer::setSurface)
  // Controls
  float guiScale = 1.0f;
  float sensitivity = 1.0f;
  bool invertY = false;
  bool crouchToggle = false;
  // Other
  float volume = 0.8f;        // sound (0 silent .. 1)
  std::string playerName = "Player";
  std::string turnServer, turnUser, turnPass;  // optional TURN relay for strict NATs
  // commands: whether visitors may use them
  bool visitorCommands = true;
  // players whose chat is hidden, and who may not join this player's games (by name; Play together > Players)
  std::vector<std::string> blocked;
  bool isBlocked(const std::string& name) const;
  // the version of the Play together rules this player agreed to (0: not yet; app.cpp kRulesVersion). Not a setting:
  // "reset" leaves it alone.
  int rulesAccepted = 0;
  void load(const std::string& path);
  // back to the defaults: one settings tab (0 graphics, 1 controls, 2 other)
  void resetTab(int tab);
  void save(const std::string& path) const;
};
extern Settings g_settings;
