#pragma once
// Falling-sand cellular automaton for powders (sand, gravel, snow), liquids (water, lava, oil),
// gases (smoke, steam) and fire. Only "active" cells are processed: a cell sleeps once it cannot move and
// is woken when a neighbour changes, so a settled world costs nothing. Ticks run on a worker thread at a
// fixed rate with a per-tick budget; their edits are applied on the main thread in one bulk write.
// Rigid bodies count as solid (a snapshot of their shapes is handed to each tick).
#include <vector>
#include <unordered_set>
#include <functional>
#include <atomic>
#include <memory>
#include "core/math.h"
#include "world/registry.h"

class World;
class Registry;
struct BodyShape;

class Sim {
 public:
  struct BodyRef { std::shared_ptr<const BodyShape> shape; vec3 pos; };
  void init(World* w);
  void shutdown();
  void wake(ivec3 p);  // p and its 6 neighbours become active
  void wakeOnly(const std::vector<ivec3>& cells) { active_.insert(cells.begin(), cells.end()); }  // just these
  void update(float dt, std::vector<BodyRef> bodies = {});
  bool enabled = true;  // only the host simulates in multiplayer
  // a kind of motion stopped (rules: sand falls off...): bit (int)Physics. Cells of that kind that would have moved
  // sleep where they are, and wake again when it starts again (setStill)
  void setStill(Physics p, bool still);
  bool still(Physics p) const { return (still_.load() >> (int)p) & 1u; }
  int activeCount() const { return activeCount_; }
  float tickRate = 20;
  int budget = 6000;  // cell updates per tick
  // applied edits (old state included) and the chunks they touched: lighting, bodies, network
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old,
                     const std::vector<ivec3>& chunks)>
      onEdits;
  // explosives that fire or lava touched (see Blasts)
  std::function<void(const std::vector<ivec3>& cells)> onIgnite;

  struct Result {
    std::vector<std::pair<ivec3, uint32_t>> edits;
    std::vector<uint32_t> expect;
    std::vector<ivec3> keep;  // still active next tick (gas, fire, budget overflow)
    std::vector<ivec3> ignite;  // explosives set off by fire or lava
    std::vector<ivec3> held;    // would have moved, but their kind of motion is stopped
  };

 private:
  World* w_ = nullptr;
  const Registry* reg_ = nullptr;
  std::unordered_set<ivec3, IVec3Hash> active_;
  std::atomic<uint8_t> still_{0};
  std::unordered_set<ivec3, IVec3Hash> held_;  // cells waiting for their motion to start again
  std::atomic<bool> running_{false};
  bool pending_ = false;
  int activeCount_ = 0;
  float acc_ = 0;
  uint32_t tickNo_ = 0;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  void apply(Result& r);
};
