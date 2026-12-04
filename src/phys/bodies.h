#pragma once
// Rigid voxel bodies: clusters of voxels that are no longer attached to anything. They translate only
// (never rotate): fall, land, stack, get pushed by players and can be grabbed and carried.
//
// Attachment is geometry aware: two neighbouring cells are bonded only when their models actually touch
// across the shared face (BlockState::contact masks). Cells resting on loose ground (sand, gravel) count
// as supported. After an edit, a worker job runs a bounded best-first search (lowest cells first) from the
// edit's neighbours; a component that reaches neither deep ground, loose ground, an unloaded chunk nor the
// size limit is cut out of the world in one bulk edit and becomes a body.
//
// Cost model (so size and count do not hit the frame rate):
//  * searches, detaching and physics steps run on worker threads;
//  * a falling body only tests its precomputed bottom faces against the world (O(footprint), worker);
//  * resting bodies cost nothing until something near them changes;
//  * each body is meshed once in its own space and drawn with one instanced draw per 32^3 part, moved by
//    a uniform, so motion never re-meshes anything.
#include <memory>
#include <vector>
#include <functional>
#include <atomic>
#include <string>
#include <unordered_map>
#include "core/math.h"
#include "core/util.h"
#include "world/world.h"
#include "mesh/mesher.h"

struct BodyCell { int16_t x, y, z; uint8_t lo, hi; };  // local cell + overall collision extent along Y (1/16 voxel)

struct BodyShape {
  ivec3 size{0, 0, 0};
  std::vector<uint32_t> cells;           // (y*size.z + z)*size.x + x
  int count = 0;
  std::vector<BodyCell> faces[6];        // cells whose neighbour in direction f is not part of the body
  float minBottom = 0;                   // lowest bottom surface (local)
  size_t idx(int x, int y, int z) const { return ((size_t)y * (size_t)size.z + (size_t)z) * (size_t)size.x + (size_t)x; }
  bool inside(int x, int y, int z) const { return x >= 0 && y >= 0 && z >= 0 && x < size.x && y < size.y && z < size.z; }
  uint32_t at(int x, int y, int z) const { return inside(x, y, z) ? cells[idx(x, y, z)] : 0; }
  void build(const Registry& reg);
  static void extent(const Registry& reg, uint32_t s, int& lo, int& hi);  // physics Y extent of a body cell
};

struct Body {
  uint32_t id = 0;
  std::shared_ptr<const BodyShape> shape;
  ivec3 texel{0, 0, 0};    // texel origin: textures stay glued to the body as it moves
  vec3 pos{0, 0, 0};       // world position of local cell (0,0,0); x and z are always whole numbers
  vec3 vel{0, 0, 0};
  enum State : uint8_t { Falling = 0, Resting = 1, Held = 2 };
  uint8_t state = Falling;
  uint32_t simVersion = 1;     // bumped by main-thread moves; stale physics results are dropped
  uint32_t meshVersion = 1;    // bumped when the shape changes
  uint32_t meshedVersion = 0;  // renderer bookkeeping
  std::vector<uint64_t> partKeys;  // renderer bookkeeping
  float pushAcc[3] = {0, 0, 0};
  float holdDist = 8;
  double created = 0;
  bool movedSinceRest = true;
  vec3 mn() const { return pos; }
  vec3 mx() const { return pos + shape->size.f(); }
  ivec3 parts() const { return ivec3((shape->size.x + CS - 1) / CS, (shape->size.y + CS - 1) / CS, (shape->size.z + CS - 1) / CS); }
};

struct BodyHit {
  bool hit = false;
  uint32_t body = 0;
  ivec3 cell{0, 0, 0};  // local cell
  int face = 2;
  int layer = 0;
  float t = 0;
  vec3 point;
};

class Bodies {
 public:
  ~Bodies();
  void init(World* w);
  void clear();
  // feed every world edit here (World::onChange)
  void onWorldChange(ivec3 p, uint32_t oldS, uint32_t newS, int flags);
  // many simulation edits at once (falling sand / water / fire)
  void onSimEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old);
  void update(float dt);
  // what the generator left that may hang on nothing (World::takeLoose): checked once the chunks around it are
  // there; what floats comes loose and falls
  void addLoose(std::vector<LooseCheck>&& v);
  size_t looseWaiting() const { return loose_.size(); }
  BodyHit raycast(vec3 o, vec3 d, float maxDist) const;
  void collisionBoxes(const AABB& area, std::vector<AABB>& out) const;
  // edits on bodies (hit from raycast)
  bool place(const BodyHit& h, uint32_t state);
  bool addLayer(const BodyHit& h, const Layer& l);
  bool breakCell(const BodyHit& h);
  // the whole block the hit layer belongs to: a bigger block's pieces in every cell it reaches (with the hit cell)
  bool breakBlock(const BodyHit& h);
  // grabbing. Each player carries at most one body; holder 0 is the local player, the others are players of a
  // multiplayer game (the host carries for them)
  void grabBody(uint32_t id, float dist, int holder = 0);
  void grabWorld(ivec3 cell, float dist, int holder = 0);
  void release(int holder = 0);
  uint32_t heldId(int holder = 0) const;
  bool grabPending(int holder = 0) const;  // a grab may still be looked up
  void setHoldTarget(vec3 eye, vec3 dir, int holder = 0);
  void dropHolder(int holder);  // a player left: what they carried falls
  // the player walked into a body with this intended move
  void pushFrom(const AABB& player, vec3 move);

  // ---- multiplayer. On a client (remote) the host owns every body: nothing is searched or simulated here, the
  // bodies are copies the host sends (netUpsert / netMove / netRemove), and edits, grabs and pushes become
  // requests (onNetRequest) that the host carries out with execute().
  bool remote = false;
  struct NetRequest {
    enum Kind : uint8_t { GrabBody = 0, GrabWorld, Release, Place, AddLayer, Break, Push, BreakBlock, KindCount };
    uint8_t kind = GrabBody;
    uint32_t body = 0;
    ivec3 cell{0, 0, 0};
    uint8_t face = 2, layer = 0;
    uint32_t state = 0;  // Place / AddLayer (a one-layer state)
    float dist = 8;
    AABB box{{0, 0, 0}, {0, 0, 0}};
    vec3 move{0, 0, 0};
  };
  std::function<void(const NetRequest&)> onNetRequest;
  void execute(const NetRequest& r, int holder);
  void netUpsert(uint32_t id, std::shared_ptr<BodyShape> shape, vec3 pos, ivec3 texel, uint8_t state);
  void netMove(uint32_t id, vec3 pos, uint8_t state);
  void netRemove(uint32_t id);
  void netSetHeld(uint32_t id) { netHeld_ = id; netGrabPending_ = false; }
  // one body (shape, position, state) as bytes: save files and the network
  void writeBody(ByteWriter& w, const Body& b) const;
  std::shared_ptr<BodyShape> readBody(ByteReader& r, vec3& pos, float& vy, uint8_t& state, ivec3& texel) const;

  std::vector<std::unique_ptr<Body>>& list() { return bodies_; }
  Body* find(uint32_t id);
  int fallingCount() const;
  bool busy() const { return searching_ || stepping_; }

  // mesh one 32^3 part of a body (worker thread safe)
  static void meshPart(const Registry& reg, const BodyShape& s, ivec3 part, MeshData& out);
  static uint64_t partKey(uint32_t id, int index) { return ((uint64_t)id << 32) | (uint32_t)index; }

  std::function<void(Body&)> onShapeChanged;   // re-mesh
  std::function<void(Body&)> onRemoved;        // drop meshes
  std::function<void(Body&)> onMoved;          // move meshes (pos changed)
  std::function<void(Body&)> onRest;           // came to rest (re-light)
  std::function<void(int holder, const std::string&)> toast;
  // bulk world edits made by bodies (detach / merge): lighting, simulation wake-ups, network
  // many cells changed at once (a body broke loose or landed): each cell and its new state
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>&, const std::vector<ivec3>& chunks)> onBulkEdit;

  std::vector<uint8_t> save() const;
  void load(const std::vector<uint8_t>& data);

  int searchLimit = 40000;  // a component this big counts as anchored
  int searchDepth = 160;    // reaching this far below the start counts as anchored (ground)
  int grabLimit = 8000;     // biggest thing a player can pick up
  int maxBodies = 384;      // beyond this the oldest resting bodies merge back into the world
  double clock = 0;

 private:
  struct Found {
    std::shared_ptr<BodyShape> shape;
    ivec3 origin;
    std::vector<std::pair<ivec3, uint32_t>> removed;
    std::vector<ivec3> chunks;
    bool grabbed = false;
  };
  void startSearch();
  void finishSearch(std::vector<Found>& found, bool grab, int grabHolder, float grabDist, bool grabAnchored);
  void startStep(float dt);
  uint32_t addBody(std::shared_ptr<BodyShape> shape, vec3 pos, ivec3 texel);
  void collisionBoxesOf(const Body& b, const AABB& area, std::vector<AABB>& out) const;
  void removeBody(uint32_t id);
  void wake(Body& b);
  void wakeNear(vec3 mn, vec3 mx, uint32_t except);
  bool fits(const Body& b, ivec3 delta) const;
  bool tryMove(Body& b, ivec3 delta);
  void replaceShape(Body& b, std::shared_ptr<BodyShape> s, ivec3 shift);
  void splitAndWake(Body& b);
  bool mergeIntoWorld(Body& b);
  void moveHeld();
  World* w_ = nullptr;
  const Registry* reg_ = nullptr;
  std::vector<std::unique_ptr<Body>> bodies_;
  uint32_t nextId_ = 1;
  struct Hold { int holder; uint32_t body; };
  std::vector<Hold> holds_;
  struct Target { vec3 eye{0, 0, 0}, dir{0, 0, -1}; };
  std::unordered_map<int, Target> targets_;  // where each holder looks
  struct GrabReq { int holder; ivec3 cell; float dist; };
  std::vector<GrabReq> grabReqs_;
  int searchGrabHolder_ = -1;  // the holder whose grab the running search looks up
  uint32_t netHeld_ = 0;       // client: what the host says the local player carries
  bool netGrabPending_ = false;
  uint32_t addBodyWithId(uint32_t id, std::shared_ptr<BodyShape> shape, vec3 pos, ivec3 texel);
  std::vector<ivec3> seeds_;
  std::vector<LooseCheck> loose_;
  void checkLoose();
  bool looseFloats(const LooseCheck& lc) const;
  std::atomic<bool> searching_{false};
  std::atomic<bool> stepping_{false};
  bool searchPending_ = false, stepPending_ = false;  // results not yet applied on the main thread
  float simAcc_ = 0;
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
};
