#pragma once
// User settings (settings.json in the app's data folder).
#include <string>

struct Settings {
  int renderDistance = 8;     // chunks (1 chunk = 32 voxels = 10.7 m)
  int lightMode = 0;          // 0 shadows, 1 path traced
  int lightQuality = 1;       // 0 low, 1 medium, 2 high
  int lightDetail = 1;        // light texels per voxel face edge (N x N per face), 1..8
  bool lightDetailAuto = false;  // pick the highest detail that keeps 60 fps
  // not saved: switches for measuring what view-dependent lighting work saves
  bool lightCull = true, lightGuard = true;
  bool caveCull = true;          // skip chunks hidden behind solid ground (off only to measure it)
  bool lod = true;            // unlimited view distance: terrain past the chunks as coarser and coarser voxels
#if defined(__ANDROID__)
  int lodDetail = 1;          // 0 low .. 3 ultra: how big a distant voxel may look (see lod/lod.h)
  int lodKm = 8;              // how far distant terrain reaches (km)
#else
  int lodDetail = 2;
  int lodKm = 16;
#endif
  float guiScale = 1.0f;
#if defined(__ANDROID__)
  float fov = 50;             // a phone is held further from the eye than its size suggests: a narrower view
#else
  float fov = 70;
#endif
  float sensitivity = 1.0f;
  bool invertY = false;
  bool crouchToggle = false;
  float resScale = 1.0f;      // 3D render resolution scale (0.4-1 per axis)
  bool resAuto = true;        // pick the scale that keeps 60 fps
  bool showStats = false;
  bool dayCycle = false;
  std::string playerName = "Player";
  std::string turnServer, turnUser, turnPass;  // optional TURN relay for strict NATs
  void load(const std::string& path);
  void save(const std::string& path) const;
};
extern Settings g_settings;
