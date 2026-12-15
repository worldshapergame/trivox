#pragma once
// Rigid voxel bodies: clusters of voxels that are no longer attached to anything. They fall, land, stack, get
// pushed by players and can be grabbed, carried and turned (a carried body turns with you, 15 degrees at a time, and
// the rotation pad turns it any way). A turned body keeps its cells as they are and is drawn and lit turned; it
// collides with those cells sampled onto the world's grid.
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
#include <unordered_set>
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
  // What collides: cells on the world's grid. A body that is not turned collides with its own cells (shape == look);
  // a turned one with its cells sampled onto the world's grid around it (see Bodies::turn).
  std::shared_ptr<const BodyShape> shape;
  std::shared_ptr<const BodyShape> look;  // its own cells in its own space: drawn, lit, edited, saved
  ivec3 texel{0, 0, 0};    // texel origin: textures stay glued to the body as it moves
  vec3 pos{0, 0, 0};       // world position of `shape` cell (0,0,0); x and z are always whole numbers
  vec3 vel{0, 0, 0};
  vec4 q{0, 0, 0, 1};      // turned: the turn about the centre of `look`
  vec3 pcen{0, 0, 0};      // turned: that centre in the world, from pos
  bool turned = false;
  // Flying: thrown by a blast, tumbling through the air (see Bodies::fly) until it hits something and falls as usual
  enum State : uint8_t { Falling = 0, Resting = 1, Held = 2, Flying = 3 };
  uint8_t state = Falling;
  uint32_t simVersion = 1;     // bumped by main-thread moves; stale physics results are dropped
  uint32_t meshVersion = 1;    // bumped when the shape changes
  uint32_t meshedVersion = 0;  // renderer bookkeeping
  std::vector<uint64_t> partKeys;  // renderer bookkeeping
  float pushAcc[3] = {0, 0, 0};
  vec3 slide{0, 0, 0};     // drawn this far from pos (pushes and carried moves glide instead of jumping a cell)
  float holdDist = 8;
  vec3 spin{0, 0, 0};      // Flying: turning this fast (radians a second) about this axis
  float flyT = 0;          // Flying: for how long
  vec4 netQ{0, 0, 0, 1};   // clients: the turn the host last sent (a flying body turns smoothly to it)
  double created = 0;
  bool movedSinceRest = true;
  vec3 mn() const { return pos; }
  vec3 mx() const { return pos + shape->size.f(); }
  vec3 centre() const { return look->size.f() * 0.5f; }  // the turn's centre in body space
  vec3 pivot() const { return pos + (turned ? pcen : centre()); }  // the same in the world
  vec3 toWorld(vec3 l) const { return turned ? pos + pcen + qrot(q, l - centre()) : pos + l; }
  vec3 toLocal(vec3 w) const { return turned ? qrot(qinv(q), w - pos - pcen) + centre() : w - pos; }
  vec3 dirToLocal(vec3 d) const { return turned ? qrot(qinv(q), d) : d; }
  ivec3 parts() const { return ivec3((look->size.x + CS - 1) / CS, (look->size.y + CS - 1) / CS, (look->size.z + CS - 1) / CS); }
  // how part `idx` (see Bodies::partKey) is drawn: its mesh origin in the world, the turn and the turn's centre in
  // the part's mesh space (no turn: q = 0). `at` is the body's position to use (pos, or where it is drawn).
  void partXform(int idx, vec3 at, vec3& origin, vec4& rq, vec3& pivotLocal) const {
    ivec3 np = parts();
    ivec3 part(idx % np.x, idx / (np.x * np.z), (idx / np.x) % np.z);
    if (!turned) { origin = at + (part * CS).f(); rq = vec4(0, 0, 0, 0); pivotLocal = vec3(0, 0, 0); return; }
    origin = at + pcen;
    rq = q;
    pivotLocal = centre() - (part * CS).f();
  }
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
  void onSimEdits(const std::vector<std::pair<ivec3, uint32_t>>& edits, const std::vector<uint32_t>& old, bool seed = true);
  void update(float dt);
  // what the generator left that may hang on nothing (World::takeLoose): checked once the chunks around it are
  // there; what floats comes loose and falls
  void addLoose(std::vector<LooseCheck>&& v);
  size_t looseWaiting() const { return loose_.size(); }
  BodyHit raycast(vec3 o, vec3 d, float maxDist) const;
  // drawn: where bodies are drawn (a pushed body glides to its cell: the player is held back by what it sees)
  void collisionBoxes(const AABB& area, std::vector<AABB>& out, bool drawn = false) const;
  // edits on bodies (hit from raycast)
  bool place(const BodyHit& h, uint32_t state);
  bool addLayer(const BodyHit& h, const Layer& l);
  bool breakCell(const BodyHit& h);
  // the whole block the hit layer belongs to: a bigger block's pieces in every cell it reaches (with the hit cell)
  bool breakBlock(const BodyHit& h);
  // Carve: a cutter (a cell's state, as a block placed in the hit cell would be, in the body's own space: all of the
  // block its layers belong to) cut out of every cell of the body it reaches, each to its exact shape. What is left in
  // separate parts falls apart; nothing left, and the body is gone
  bool carve(const BodyHit& h, uint32_t cutter);
  // grabbing. Each player carries at most one body; holder 0 is the local player, the others are players of a
  // multiplayer game (the host carries for them)
  void grabBody(uint32_t id, float dist, int holder = 0);
  void grabWorld(ivec3 cell, float dist, int holder = 0);
  void release(int holder = 0);
  uint32_t heldId(int holder = 0) const;
  bool grabPending(int holder = 0) const;  // a grab may still be looked up
  void setHoldTarget(vec3 eye, vec3 dir, int holder = 0);
  // turn what a holder carries to q (a unit quaternion, from the body as it came loose) about its centre, which
  // stays where it is. Nothing happens when the turned body would not fit, even lifted a little.
  void turnHeld(vec4 q, int holder = 0);
  // turn a body (host): false when it would not fit (force: turn it anyway)
  bool turnBody(Body& b, vec4 q, bool force = false);
  void dropHolder(int holder);  // a player left: what they carried falls
  // the player walked into a body with this intended move
  void pushFrom(const AABB& player, vec3 move);
  // Blasts. throwCells: cells cut out of the world (already gone from it) fly off as one body, at vel, tumbling at
  // spin. blastPush: bodies near a blast are thrown away from it (strength: the speed right at its centre, in voxels a
  // second; lighter ones fly faster). addSeeds: cells next to what a blast took, which may now hang on nothing.
  uint32_t throwCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec3 vel, vec3 spin);
  // Commands turning a build by any angle (the way a grabbed body turns): its cells become one body turned by q
  // about pivot (world). canTurnCells asks while the cells are still in the world (they are not in the way): 1 it
  // fits (lifted `lift` voxels, as a landing body is), 0 something is in the way, -1 too big to turn. turnCells
  // makes it once they are gone from the world: its id (0: none).
  int canTurnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float& lift, int maxLift = 48);
  uint32_t turnCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot, float lift);
  bool remove(uint32_t id) {  // (undo)
    if (!find(id)) return false;
    removeBody(id);
    return true;
  }
  void blastPush(vec3 centre, float reach, float strength, uint32_t seed);
  void addSeeds(const std::vector<ivec3>& cells) { seeds_.insert(seeds_.end(), cells.begin(), cells.end()); }
  int flyingCount() const;

  // ---- multiplayer. On a client (remote) the host owns every body: nothing is searched or simulated here, the
  // bodies are copies the host sends (netUpsert / netMove / netRemove), and edits, grabs and pushes become
  // requests (onNetRequest) that the host carries out with execute().
  bool remote = false;
  struct NetRequest {
    enum Kind : uint8_t { GrabBody = 0, GrabWorld, Release, Place, AddLayer, Break, Push, BreakBlock, Turn, Carve, KindCount };
    uint8_t kind = GrabBody;
    uint32_t body = 0;
    ivec3 cell{0, 0, 0};
    uint8_t face = 2, layer = 0;
    uint32_t state = 0;  // Place / AddLayer (a one-layer state); Carve (the cutter)
    float dist = 8;
    AABB box{{0, 0, 0}, {0, 0, 0}};
    vec3 move{0, 0, 0};
    vec4 q{0, 0, 0, 1};  // Turn
  };
  std::function<void(const NetRequest&)> onNetRequest;
  void execute(const NetRequest& r, int holder);
  // how a body is turned, as files and the network carry it: the turn and its centre in the world
  struct Turn { bool on = false; vec4 q{0, 0, 0, 1}; vec3 pivot{0, 0, 0}; };
  static Turn turnOf(const Body& b) { return {b.turned, b.q, b.pivot()}; }
  void netUpsert(uint32_t id, std::shared_ptr<BodyShape> look, vec3 pos, ivec3 texel, uint8_t state, const Turn& t);
  void netMove(uint32_t id, vec3 pos, uint8_t state, const Turn& t);
  void netRemove(uint32_t id);
  void netSetHeld(uint32_t id) { netHeld_ = id; netGrabPending_ = false; }
  // one body (shape, position, state) as bytes: save files and the network
  void writeBody(ByteWriter& w, const Body& b) const;
  std::shared_ptr<BodyShape> readBody(ByteReader& r, vec3& pos, float& vy, uint8_t& state, ivec3& texel, Turn& turn,
                                      bool withTurn = true) const;

  std::vector<std::unique_ptr<Body>>& list() { return bodies_; }
  Body* find(uint32_t id);
  int fallingCount() const;
  bool busy() const { return searching_ || stepping_; }

  // mesh one 32^3 part of a body (worker thread safe)
  static void meshPart(const Registry& reg, const BodyShape& s, ivec3 part, MeshData& out);
  static uint64_t partKey(uint32_t id, int index) { return ((uint64_t)id << 32) | (uint32_t)index; }

  std::function<void(Body&)> onShapeChanged;   // re-mesh
  std::function<void(Body&)> onRemoved;        // drop meshes
  // what world cells become (a body came loose or was picked up: the cells it took, as they were) and what a body
  // becomes (it landed and merged: the world cells it filled, the body, and where its cell 0 went); a body that goes
  // without merging (onDiscard). Its cells' home (texel + cell) names them whatever happens to the body.
  std::function<void(const std::vector<std::pair<ivec3, uint32_t>>& cells)> onDetach;
  std::function<void(const Body&, ivec3 origin, const std::vector<std::pair<ivec3, uint32_t>>& cells)> onMerge;
  std::function<void(const Body&)> onDiscard;
  // a body this says yes to becomes world cells again as soon as it rests on the grid, unturned (command blocks run
  // where they land)
  std::function<bool(const Body&)> mergeWhenResting;
  std::function<void(Body&)> onMoved;          // move meshes (pos changed)
  std::function<void(Body&)> onDrawn;          // only where it is drawn changed (b.pos + b.slide, the turn)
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
  void collisionBoxesOf(const Body& b, const AABB& area, std::vector<AABB>& out, vec3 at) const;
  void removeBody(uint32_t id);
  void wake(Body& b);
  void wakeNear(vec3 mn, vec3 mx, uint32_t except);
  bool fits(const Body& b, ivec3 delta) const;
  // the cells `cells` of S placed at `pos` overlap neither the world nor other bodies (moving one way: the cells on
  // that side are enough)
  bool fitsCells(const Body& self, const BodyShape& S, vec3 pos, const std::vector<BodyCell>& cells) const;
  bool fitsAll(const Body& self, const BodyShape& S, vec3 pos) const;
  bool tryMove(Body& b, ivec3 delta, bool glide = true);
  // the collision cells of `look` turned by q about its centre at P: false when that would be too big
  bool turnedShape(const BodyShape& look, vec4 q, vec3 P, std::shared_ptr<BodyShape>& out, vec3& pos, vec3& pcen);
  void setTurn(Body& b, vec4 q, std::shared_ptr<const BodyShape> shape, vec3 pos, vec3 pcen);
  uint32_t solidState();
  uint32_t solid_ = 0;
  std::shared_ptr<BodyShape> shapeOfCells(const std::vector<std::pair<ivec3, uint32_t>>& cells, ivec3& lo) const;
  const std::unordered_set<ivec3, IVec3Hash>* ignore_ = nullptr;  // world cells fitsCells does not count (canTurnCells)
  // the shapes the last canTurnCells made (turnCells uses them when it turns the same cells the same way)
  struct TurnPrep {
    uint64_t key = 0;
    std::shared_ptr<BodyShape> look, turned;
    ivec3 lo{0, 0, 0};
    vec3 pos{0, 0, 0}, pcen{0, 0, 0};
  };
  TurnPrep turnPrep_;
  static uint64_t turnKey(const std::vector<std::pair<ivec3, uint32_t>>& cells, vec4 q, vec3 pivot);
  void replaceShape(Body& b, std::shared_ptr<BodyShape> s, ivec3 shift);
  void splitAndWake(Body& b);
  bool mergeIntoWorld(Body& b);
  void moveHeld();
  // flying bodies: they fly and turn on the main thread (few, small and short-lived), touching the world at a few
  // points of their box; where they hit it they land, keeping their turn if they fit there (else lying straight)
  void startFlying(Body& b, vec3 vel, vec3 spin);
  void fly(float dt);
  bool flyHits(const Body& b, vec3 pivot, vec4 q) const;
  void land(Body& b, vec3 pivot);
  World* w_ = nullptr;
  const Registry* reg_ = nullptr;
  std::vector<std::unique_ptr<Body>> bodies_;
  uint32_t nextId_ = 1;
  struct Hold { int holder; uint32_t body; };
  std::vector<Hold> holds_;
  std::vector<uint32_t> restMerge_;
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
