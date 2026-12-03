#pragma once
// User settings (settings.json in the app's data folder).
#include <string>

struct Settings {
  int renderDistance = 8;     // chunks (1 chunk = 32 voxels = 10.7 m)
  int lightMode = 0;          // 0 shadows, 1 path traced
  int lightQuality = 1;       // 0 low, 1 medium, 2 high
  bool lod = false;           // unlimited view distance
  int lodRings = 6;           // LOD levels when enabled
  float guiScale = 1.0f;
  float fov = 70;
  float sensitivity = 1.0f;
  bool invertY = false;
  bool crouchToggle = false;
  float resScale = 1.0f;      // 3D render resolution scale
  bool showStats = false;
  bool dayCycle = false;
  std::string playerName = "Player";
  std::string turnServer, turnUser, turnPass;  // optional TURN relay for strict NATs
  void load(const std::string& path);
  void save(const std::string& path) const;
};
extern Settings g_settings;
