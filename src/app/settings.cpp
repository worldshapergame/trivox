#include "app/settings.h"
#include "world/paint.h"
#include <algorithm>
#include "core/json.h"
#include "core/util.h"

Settings g_settings;
static constexpr int kDefaultsVersion = 3;  // raise when the graphics defaults change

void Settings::resetTab(int tab) {
  Settings d;
  if (tab == 0) {
    renderDistance = d.renderDistance;
    lightMode = d.lightMode;
    lightQuality = d.lightQuality;
    lightDetail = d.lightDetail;
    lightDetailAuto = d.lightDetailAuto;
    gpuLight = d.gpuLight;
    lod = d.lod;
    lodDetail = d.lodDetail;
    lodKm = d.lodKm;
    lodCards = d.lodCards;
    fov = d.fov;
    resScale = d.resScale;
    resAuto = d.resAuto;
    showStats = d.showStats;
    surface = d.surface;
    reflections = d.reflections;
  } else if (tab == 1) {
    guiScale = d.guiScale;
    sensitivity = d.sensitivity;
    invertY = d.invertY;
    crouchToggle = d.crouchToggle;
    reduceMotion = d.reduceMotion;
    othersPreviews = d.othersPreviews;
  } else {
    volume = d.volume;
    playerName = d.playerName;
    turnServer = d.turnServer;
    turnUser = d.turnUser;
    turnPass = d.turnPass;
    visitorCommands = d.visitorCommands;
  }
}

void Settings::load(const std::string& path) {
  std::string text;
  if (!readTextFile(path, text)) return;
  Json j = Json::parse(text);
  // settings saved before the current defaults keep only what is not graphics (the graphics defaults changed: last on
  // 11 December 2026, to the best looking ones)
  bool graphics = j["defaults"].i(0) >= kDefaultsVersion;
  if (graphics) {
    // (renderDistance2 since the chunks reach the render distance all around, 10 December 2026)
    renderDistance = std::clamp(j["renderDistance2"].i(renderDistance), 2, 32);
    lightMode = j["lightMode"].i(lightMode);
    lightQuality = std::clamp(j["lightQuality"].i(lightQuality), 0, 3);
    lightDetail = std::clamp(j["lightDetail"].i(lightDetail), 1, 32);
    lightDetailAuto = j["lightDetailAuto"].boolean(lightDetailAuto);
    gpuLight = j["gpuLight"].boolean(gpuLight);
    lod = j["lod2"].boolean(lod);
    lodDetail = std::clamp(j["lodDetail2"].i(lodDetail), 0, 3);  // (since detail goes by pixels)
    lodKm = std::clamp(j["lodKm"].i(lodKm), 1, kLodKmMax);
    lodCards = std::clamp(j["lodCards"].i(lodCards), 0, 2);
    fov = (float)j["fov2"].num(fov);
    resScale = std::clamp((float)j["resScale"].num(resScale), 0.4f, 1.0f);
    resAuto = j["resAuto"].boolean(resAuto);
    showStats = j["showStats"].boolean(showStats);
    surface = std::clamp(j["surface2"].i(surface), 0, 2);  // (since Parallax became the default on phones too)
    reflections = std::clamp(j["reflections"].i(reflections), 0, 2);
  }
  guiScale = (float)j["guiScale"].num(guiScale);
  sensitivity = (float)j["sensitivity"].num(sensitivity);
  invertY = j["invertY"].boolean(invertY);
  crouchToggle = j["crouchToggle"].boolean(crouchToggle);
  reduceMotion = j["reduceMotion"].boolean(reduceMotion);
  othersPreviews = j["othersPreviews"].boolean(othersPreviews);
  volume = std::clamp((float)j["volume"].num(volume), 0.0f, 1.0f);
  playerName = j["playerName"].str(playerName);
  turnServer = j["turnServer"].str(turnServer);
  turnUser = j["turnUser"].str(turnUser);
  turnPass = j["turnPass"].str(turnPass);
  visitorCommands = j["visitorCommands"].boolean(visitorCommands);
  rulesAccepted = std::max(0, j["rulesAccepted"].i(0));
  modSettings.clear();
  for (auto& e : j["mods"].o)
    if (e.second.type == Json::Str) modSettings[e.first] = e.second.s;
  blocked.clear();
  const Json& bl = j["blocked"];
  for (size_t i = 0; i < bl.size(); i++)
    if (!bl[i].str().empty()) blocked.push_back(bl[i].str());
  recentColours.clear();
  const Json& rc = j["recentColours"];
  for (size_t i = 0; i < rc.size() && recentColours.size() < kRecentColours; i++) {
    uint32_t col = 0;
    if (parseHexColour(rc[i].str(), col)) recentColours.push_back(col);
  }
}

bool Settings::isBlocked(const std::string& name) const {
  for (auto& b : blocked)
    if (b == name) return true;
  return false;
}

void Settings::save(const std::string& path) const {
  Json j = Json::object();
  j["defaults"] = kDefaultsVersion;
  j["renderDistance2"] = renderDistance;
  j["lightMode"] = lightMode;
  j["lightQuality"] = lightQuality;
  j["lightDetail"] = lightDetail;
  j["lightDetailAuto"] = lightDetailAuto;
  j["gpuLight"] = gpuLight;
  j["lod2"] = lod;
  j["lodDetail2"] = lodDetail;
  j["lodKm"] = lodKm;
  j["lodCards"] = lodCards;
  j["surface2"] = surface;
  j["reflections"] = reflections;
  j["guiScale"] = guiScale;
  j["fov2"] = fov;
  j["sensitivity"] = sensitivity;
  j["invertY"] = invertY;
  j["crouchToggle"] = crouchToggle;
  j["reduceMotion"] = reduceMotion;
  j["othersPreviews"] = othersPreviews;
  j["resScale"] = resScale;
  j["resAuto"] = resAuto;
  j["showStats"] = showStats;
  j["volume"] = volume;
  j["playerName"] = playerName;
  j["turnServer"] = turnServer;
  j["turnUser"] = turnUser;
  j["turnPass"] = turnPass;
  j["visitorCommands"] = visitorCommands;
  j["rulesAccepted"] = rulesAccepted;
  if (!modSettings.empty()) {
    Json m = Json::object();
    for (auto& e : modSettings) m[e.first] = e.second;
    j["mods"] = m;
  }
  Json bl = Json::array();
  for (auto& b : blocked) bl.push(b);
  j["blocked"] = bl;
  Json rc = Json::array();
  for (uint32_t col : recentColours) rc.push(hexColour(col));
  j["recentColours"] = rc;
  writeTextFile(path, j.dump());
}
