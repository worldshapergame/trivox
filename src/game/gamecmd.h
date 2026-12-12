#pragma once
// The game as commands see it (cmd::CmdEnv): who plays and where, the chat, the hotbar, and where the cells a command
// changed go next (light, rigid bodies, falling sand and flowing water, the other players).
#include "cmd/host.h"

class Game;

class GameCmdEnv : public cmd::CmdEnv {
 public:
  explicit GameCmdEnv(Game& g) : g_(g) {}
  World& world() override;
  std::vector<cmd::PlayerInfo> players() override;
  void output(int player, const std::string& text, int kind) override;
  void say(const std::string& from, const std::string& text) override;
  void teleport(int player, vec3 feet) override;
  void setFlying(int player, bool on) override;
  void look(int player, float yaw, float pitch) override;
  bool give(int player, uint32_t state, int slot) override;
  uint32_t held(int player) override;
  void edited(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old) override;
  void clockChanged() override;
  void toast(int player, const std::string& text) override;
  vec3 spawn() override;
  void save() override;
  double now() override;
  int canTurn(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float& lift, std::string& why) override;
  uint32_t turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float lift) override;
  bool removeBody(uint32_t id) override;
  void ruleChanged(const std::string& name, bool on) override;
  void ignite(const std::vector<ivec3>& cells, float fuse) override;
  bool throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 vel) override;
  void setSpawn(vec3 feet) override;
  bool openTutorial(int player, const std::string& words) override;
  std::string dataDir() override;

 private:
  Game& g_;
};
