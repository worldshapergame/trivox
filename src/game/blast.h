#pragma once
// Explosives: TNT, nuclear, and anything a mod gives `explosive` energy (TextureDef::explosive). The host (or a game
// played alone) works blasts out; the other players get their edits, the bodies they throw and their effects
// through the network like everything else.
//
//  * Fire, lava or another blast sets an explosive voxel off. Every explosive voxel joined to it goes off with it, as
//    one blast whose energy is their sum: a bigger lump is a bigger blast. The fuse burns 2.5 s (4 s for anything
//    nuclear), 0.1 to 0.35 s when another blast set it off. Fuses running out together close by go off as one.
//  * The blast sends rays out in every direction from its centre. A ray starts with the blast's reach (it grows with
//    the cube root of the energy, as real craters do) and loses one for every voxel it travels plus what each voxel
//    it crosses holds back (TextureDef::resist): the open air carries it far, dirt less, stone less again, and a wall
//    shelters what is behind it. Solid voxels a ray breaks through are gone. Where rays stop they scorch: char is
//    mixed into the texture, more the closer to the centre. Pieces of the crater's wall break off in irregular
//    fragments, grown from random seeds over the scorched cells, and are thrown out tumbling; bodies near it are
//    thrown too, lighter ones further. Sand, water and gas it reaches are thrown outward instead of destroyed, as
//    far as their weight allows, and the simulation lets them fall and flow back. Other explosives it reaches go
//    off next. A nuclear blast sets what it reaches on fire.
//  * All of that is worked out on a worker thread from a copy of the chunks it reaches. The main thread puts the
//    edits in a few slices a frame (about 2 ms of work at most; nearest first, so the crater opens outward) and starts
//    the next blasts only as fast as they finish, so a huge blast or a chain of hundreds never stalls a frame.
#include <vector>
#include <memory>
#include <functional>
#include <unordered_set>
#include <atomic>
#include "core/math.h"

class World;

// what everyone sees and hears of a blast (the host sends it to the other players)
struct BlastFx {
  enum Kind : uint8_t { Fuse = 0, Blast = 1 };
  uint8_t kind = Blast;
  bool nuclear = false;
  vec3 pos{0, 0, 0};
  float reach = 0;   // voxels
  float energy = 0;  // in TNT voxels
  float fuse = 0;    // Fuse: seconds until it goes off
  uint32_t seed = 0;
  vec3 dust{0.35f, 0.3f, 0.26f};  // the colour of what is around it (debris and dust)
};

struct BlastFragment {
  std::vector<std::pair<ivec3, uint32_t>> cells;
  vec3 vel{0, 0, 0}, spin{0, 0, 0};
};

struct BlastResult {
  vec3 centre{0, 0, 0};
  float reach = 0, energy = 0;
  bool nuclear = false;
  uint32_t seed = 0;
  std::vector<std::pair<ivec3, uint32_t>> edits;  // nearest first
  std::vector<uint32_t> expect;                   // what each cell held when it was worked out
  std::vector<BlastFragment> fragments;
  std::vector<ivec3> chain;   // other explosives it reached
  std::vector<ivec3> around;  // solid cells left next to what it took (they may hang on nothing now)
  std::vector<ivec3> wake;    // sand, water, gas and fire it moved or uncovered (the simulation goes on with them)
  ivec3 lo{0, 0, 0}, hi{0, 0, 0};  // the box it changed
  vec3 dust{0.35f, 0.3f, 0.26f};   // average colour of what it broke (debris, dust)
  int destroyed = 0, thrown = 0, charred = 0, burning = 0;
  std::vector<ivec3> lump;  // the explosive cells that went off (burning until the edits are in)
  size_t next = 0;          // edits applied so far
};

class Blasts {
 public:
  ~Blasts();
  void init(World* w);
  void clear();  // (waits for jobs still running)
  // something set off the explosive at `cell`: it goes off after `fuse` seconds (< 0: its own fuse), with every
  // explosive voxel joined to it
  void ignite(ivec3 cell, float fuse = -1);
  bool enabled = true;  // (rule explosives off: nothing goes off)
  void update(double now);
  bool idle() const { return fuses_.empty() && ready_.empty() && jobs_.load() == 0 && fills_.load() == 0; }
  size_t fuses() const { return fuses_.size(); }
  std::function<void(const BlastFx&)> onFx;
  // applied world edits (old states alongside): lighting, the simulation, the network
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&, const std::vector<uint32_t>&)> onEdits;
  // a blast's edits are all in: throw its fragments, push bodies and players, set off what it reached
  std::function<void(BlastResult&)> onDone;
  int editsPerFrame = 1024;  // edits per slice
  double msPerFrame = 2.0;    // main-thread time a frame may spend putting them in
  int maxJobs = 2;
  static float reachFor(float energy, bool nuclear);
  // the work of one blast (worker thread; public for the tests)
  static void compute(const World& w, const std::vector<ivec3>& cells, uint32_t seed, BlastResult& out);

 private:
  struct Fuse {
    std::vector<ivec3> cells;
    double t = 0;
    vec3 centre{0, 0, 0};
    float energy = 0;
    bool nuclear = false;
  };
  World* w_ = nullptr;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  std::unordered_set<ivec3, IVec3Hash> lit_;      // in a lump whose fuse burns (or that is going off)
  std::unordered_set<ivec3, IVec3Hash> filling_;  // lumps being found
  std::vector<Fuse> fuses_, due_;                 // due_: ran out, waiting for a free worker
  std::vector<std::shared_ptr<BlastResult>> ready_;
  std::atomic<int> jobs_{0}, fills_{0};
  double now_ = 0;
  uint32_t seq_ = 1;
  void detonate(Fuse& f);
};
