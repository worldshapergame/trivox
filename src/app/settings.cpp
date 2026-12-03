#include "app/settings.h"
#include <algorithm>
#include "core/json.h"
#include "core/util.h"

Settings g_settings;

void Settings::load(const std::string& path) {
  std::string text;
  if (!readTextFile(path, text)) return;
  Json j = Json::parse(text);
  renderDistance = std::max(2, std::min(32, j["renderDistance"].i(renderDistance)));
  lightMode = j["lightMode"].i(lightMode);
  lightQuality = std::clamp(j["lightQuality"].i(lightQuality), 0, 3);
  lightDetail = std::clamp(j["lightDetail"].i(lightDetail), 1, 32);
  lightDetailAuto = j["lightDetailAuto"].boolean(lightDetailAuto);
  lod = j["lod2"].boolean(lod);  // (lod2: on by default since distant terrain exists, whatever older settings said)
  lodDetail = std::clamp(j["lodDetail"].i(lodDetail), 0, 3);
  lodKm = std::clamp(j["lodKm"].i(lodKm), 1, 64);
  guiScale = (float)j["guiScale"].num(guiScale);
  fov = (float)j["fov2"].num(fov);  // (fov2: phones start at 50, whatever older settings said)
  sensitivity = (float)j["sensitivity"].num(sensitivity);
  invertY = j["invertY"].boolean(invertY);
  crouchToggle = j["crouchToggle"].boolean(crouchToggle);
  resScale = std::clamp((float)j["resScale"].num(resScale), 0.4f, 1.0f);
  resAuto = j["resAuto"].boolean(resAuto);
  showStats = j["showStats"].boolean(showStats);
  dayCycle = j["dayCycle"].boolean(dayCycle);
  playerName = j["playerName"].str(playerName);
  turnServer = j["turnServer"].str(turnServer);
  turnUser = j["turnUser"].str(turnUser);
  turnPass = j["turnPass"].str(turnPass);
}

void Settings::save(const std::string& path) const {
  Json j = Json::object();
  j["renderDistance"] = renderDistance;
  j["lightMode"] = lightMode;
  j["lightQuality"] = lightQuality;
  j["lightDetail"] = lightDetail;
  j["lightDetailAuto"] = lightDetailAuto;
  j["lod2"] = lod;
  j["lodDetail"] = lodDetail;
  j["lodKm"] = lodKm;
  j["guiScale"] = guiScale;
  j["fov2"] = fov;
  j["sensitivity"] = sensitivity;
  j["invertY"] = invertY;
  j["crouchToggle"] = crouchToggle;
  j["resScale"] = resScale;
  j["resAuto"] = resAuto;
  j["showStats"] = showStats;
  j["dayCycle"] = dayCycle;
  j["playerName"] = playerName;
  j["turnServer"] = turnServer;
  j["turnUser"] = turnUser;
  j["turnPass"] = turnPass;
  writeTextFile(path, j.dump());
}
