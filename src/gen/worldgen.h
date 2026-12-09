#pragma once
// Deterministic world generator. All functions are pure functions of (seed, params, position) so any
// device generates identical chunks, previews and LOD terrain.
#include <cstdint>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>
#include <unordered_map>
#include <memory>
#include "core/noise.h"
#include "core/util.h"
#include "core/math.h"
#include "core/json.h"
#include "world/registry.h"

constexpr int VPM = 3;  // voxels per meter

enum Biome : uint8_t {
  B_OCEAN = 0, B_DEEP_OCEAN, B_BEACH, B_PLAINS, B_FOREST, B_BIRCH, B_BLOSSOM, B_TAIGA, B_SNOWY, B_DESERT,
  B_BADLANDS, B_SAVANNA, B_JUNGLE, B_SWAMP, B_MOUNTAINS, B_PEAKS, B_RIVER, B_COUNT
};
extern const char* kBiomeNames[B_COUNT];
// the biomes a world can be made of alone (GenParams::biome)
constexpr int kLandBiomeCount = 12;
extern const Biome kLandBiomes[kLandBiomeCount];

struct LooseCheck;
struct GenParams {
  uint64_t seed = 12345;
  int preset = 0;               // 0 default, 1 amplified, 2 islands, 3 caves, 4 flat (the preset only sets sliders)
  float seaLevel = 0;           // meters: the water's surface (the land stays where it is)
  float datum = 0;              // meters: where the land's shape sits (worlds made when sea level moved the land
                                // with it keep theirs: their sea level)
  float heightScale = 1;
  float flatness = 0;           // 0: the land's own shape .. 1: flat at flatHeight (rivers and caves still cut it)
  float land = 0;               // more land (+) or more sea (-)
  int biome = -1;               // one biome for all the land (a Biome), -1: mixed by climate
  float continentScale = 1;
  float mountains = 1;
  float roughness = 1;
  float erosion = 1;
  float overhangs = 0.35f;
  float biomeScale = 1;
  float temperature = 0;
  float humidity = 0;
  float rivers = 1;
  float caves = 1;
  float caveSize = 1;
  float ores = 1;
  float trees = 1;
  float vegetation = 1;         // all small plants and details at once
  float grass = 1, flowers = 1, mushrooms = 1, details = 1;  // each kind (details: stones, twigs, litter, logs...)
  float smoothing = 1;
  float snowLine = 95;          // meters (above the datum)
  float beachWidth = 1;
  float flatHeight = 4;         // meters: the ground height flatness pulls the land to
  float structures = 1;         // houses, towers, ruins, wells (0 = none)
  Json toJson() const;
  void fromJson(const Json& j);
  void applyPreset(int p);
};

struct ColumnInfo {
  float height = 0;        // surface height in voxels (float)
  float temp = 0, humid = 0, cont = 0, erosion = 0, mountain = 0, river = 0, weird = 0;
  Biome biome = B_PLAINS;
};

struct OutlineCells;
struct CoarseGrid;

class WorldGen {
 public:
  void init(const GenParams& p, Registry& reg);
  const GenParams& params() const { return p_; }

  ColumnInfo column(int x, int z) const;                   // x,z in voxels
  float overhang(int x, int y, int z, const ColumnInfo& c) const;  // density offset (globally aligned lattice)
  bool cave(int x, int y, int z, float colHeight) const;   // true if carved
  bool solidAt(int x, int y, int z) const;                  // terrain density only (no caves)
  int surfaceY(int x, int z) const;                         // y of top terrain voxel (no caves)
  int surfaceY(int x, int z, const ColumnInfo& c) const;  // (c: column(x, z), when the caller has it)
  // how far overhangs reach above and below a column's surface height, in voxels (at least 1)
  int overhangReach() const;
  // ...under it where the mountain value (ColumnInfo::mountain) is at most `mountain` and the overhang noise at
  // least `least` (overhangLeast): air from overhangs lies no deeper under a column's height than that
  int overhangDepth(float mountain, float least) const;
  // the least value of the overhang noise (before its amplitude) in a box of voxels: the least of the points of the
  // noise's lattice around it, between which overhang() blends
  float overhangLeast(ivec3 vmin, ivec3 vmax) const;
  // The columns a chunk takes (those of a column of chunks, cx cz): (CS + 2)^2, its own and one around, as
  // generate() works them out; x and then z, from (cx * CS - 1, cz * CS - 1)
  static constexpr int kChunkCols = 34;  // (CS + 2)
  void chunkColumns(int cx, int cz, ColumnInfo* cols) const;
  // fills CS^3 states; loose (optional): what may hang on nothing, for the world to check once the chunks around
  // it are there (see settle); cols (optional): its columns, from chunkColumns, when the caller has them (the same
  // voxels come out)
  void generate(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose = nullptr, const ColumnInfo* cols = nullptr) const;
  // preview / LOD
  uint32_t previewColor(int x, int z, const ColumnInfo& c) const;  // RGBA for top-down map
  uint32_t sliceColor(int x, int y, int z) const;
  uint32_t biomeSurfaceColor(Biome b, float heightVox) const;
  // LOD: coarse voxels of size 2^level for a column of LOD tiles (see gen/coarse.h). halfTops: the land's height
  // in steps of half a cell (CoarseGrid::half), else of whole cells. cards: with the cells to draw as crossed cards
  // (CoarseGrid::cards)
  void generateCoarse(int level, int tx, int tz, CoarseGrid& out, bool halfTops = true, bool cards = true) const;
  // trees, boulders and logs written into the outlines of coarse voxels (the same code, the same voxels as chunks get)
  void coarseFeatures(OutlineCells& v) const;
  // ...and where cells are too big for that (16 voxels): each tree where it stands, as boxes the size of its crown
  void coarseCrowns(OutlineCells& v) const;
  int seaLevelVox() const { return seaY_; }

  // prebuilt states
  struct States {
    uint32_t air = 0, stone, deepstone, dirt, grass, grassForest, grassDry, grassLush, grassCold, snowGrass, sand, redSand,
        sandstone, terracotta, gravel, clay, mud, snow, ice, water, lava, swampTop, mossStone, bedrockish, podzol;
    uint32_t stoneVar[6];
    uint32_t ores[6];
    uint32_t gravelBed, sandBed;
    // models
    int mWedge = -1, mOuter = -1, mStub4 = -1, mStub8 = -1, mStub12 = -1, mCylinder = -1, mCurtain = -1, mTuft = -1, mFlower = -1, mPebbles = -1, mCarpet = -1, mPillar4 = -1,
        mPillar8 = -1, mPillar12 = -1, mLeafCluster = -1, mCone = -1, mCrystal = -1, mMushroom = -1, mReed = -1,
        mPlate = -1, mSphere = -1, mBush = -1, mFull = 0, mSlab = -1, mFrond = -1, mTwig = -1, mRock = -1, mLilyPad = -1,
        mDome = -1, mSprout = -1, mCross = -1;
    // textures
    int tLeaves = -1, tLeavesBirch = -1, tLeavesPine = -1, tLeavesJungle = -1, tLeavesAcacia = -1, tBlossom = -1,
        tBarkOak = -1, tBarkBirch = -1, tBarkPine = -1, tBarkJungle = -1, tBarkAcacia = -1, tBarkPalm = -1, tPlant = -1,
        tPlantDry = -1, tFlowers[6] = {-1, -1, -1, -1, -1, -1}, tCactus = -1, tMushRed = -1, tMushBrown = -1, tReed = -1,
        tLily = -1, tCrystal = -1, tStone = -1, tGravel = -1, tMoss = -1, tSnow = -1, tVine = -1, tCalcite = -1,
        tPalmLeaf = -1, tIce = -1, tDeadBush = -1, tMushStem = -1, tLitter = -1;
    // structures (resolved by name; missing ones fall back to stone/full)
    int tCobble = 0, tMossyCobble = 0, tStoneBricks = 0, tSandBricks = 0, tBricks = 0, tPlaster = 0, tPlanksOak = 0,
        tPlanksPine = 0, tPlanksDark = 0, tRoofTiles = 0, tThatch = 0, tSlate = 0, tGlass = 0, tLampWarm = 0,
        tWoolRed = 0, tWoolWhite = 0, tSandstone = 0, tWater = 0, tIron = 0, tTiles = 0;
    int mPane = 0, mStairs = 0, mTable = 0, mChair = 0, mLantern = 0, mBed = 0, mShelf = 0, mLadder = 0, mFence = 0,
        mChain = 0, mFrame = 0, mBeam = 0, mPillar2 = 0, mWedgeHalf = 0, mPanel = 0, mBackPanel = 0, mLayer12 = 0;
    int tEmber = 0;
  } S;
  // Small things turned about the vertical (in steps of 5.625 degrees), sized, mirrored and moved about in their
  // cell, each kind as a fixed set of copies (states); and blocks bigger than a voxel as their pieces. Built once,
  // the first time a chunk needs them, from fixed seeds and integer turns: every device makes the same ones.
  struct Variants {
    std::vector<uint32_t> states;
    uint32_t pick(uint32_t h) const { return states.empty() ? 0 : states[h % states.size()]; }
  };
  struct BigBlock { std::vector<std::pair<ivec3, uint32_t>> pieces; };  // (cell from its own, state), bottom up
  struct Deco {
    Variants tuft, tuftDry, tallGrass, sprout, deadBush, flower[6], flowerPair[6], mushRed, mushBrown, mushCluster,
        pebbles, pebblesStone, stones, stonesSand, reed, lily, seagrass, bushJungle, bushLeaves, twig[3], litter,
        petals, moss, crystal, coneUp, coneUpPale, coneDown, coneDownPale;
    std::vector<BigBlock> toadRed, toadBrown, rocks, rocksSand, rocksRed;
  };
  const Deco& deco() const;
  bool anyFeatures() const;  // trees or anything else placed over the ground cells (see featuresT)
  // structures: a plan per region cell (deterministic). Exposed for tests/LOD/previews.
  struct StructPlan {
    int kind = 0;               // 1 house 2 tower 3 ruin 4 well 5 stilt hut
    int x0 = 0, z0 = 0, w = 0, d = 0;
    int floorY = 0, footY = 0, groundMin = 0, groundMax = 0;
    int stories = 1, storyH = 10, style = 0, doorSide = 0;
    bool basement = false, ridgeX = true;
    uint32_t seed = 0;
  };
  bool structurePlan(int rx, int rz, StructPlan& out) const;
  // Commands growing a tree or building a structure where they are asked to (the same code the world grows them
  // with). A feature: 1 oak 2 birch 3 pine 4 jungle giant 5 acacia 6 blossom 7 palm 8 cactus 9 boulder 10 fallen log
  // 11 giant mushroom 12 rock, standing at x y z (the cell above the ground), as it grows in that biome. Each writes
  // what lands in the chunk at cpos into out (the chunk's cells as they are: changed in place).
  struct ForcedFeature {
    int kind = 1, x = 0, y = 0, z = 0;
    uint32_t seed = 0;
    Biome biome = B_FOREST;
  };
  void featureInto(const ForcedFeature& f, ivec3 cpos, uint32_t* out) const;
  // ...or into a box (lo, size; out: its cells, x fastest, then z, then y)
  void featureInBox(const ForcedFeature& f, ivec3 lo, ivec3 size, uint32_t* out) const;
  void structureInto(const StructPlan& p, ivec3 cpos, uint32_t* out) const;
  // A structure as distant terrain draws it where it is smaller than a few cells: as boxes of one material a side,
  // about its size (walls and half the roof's height; a tower as a square of its disc's area). lo, hi: voxels, hi
  // exclusive; top: what its top shows, side: what its sides show.
  struct StructBox {
    ivec3 lo, hi;
    uint32_t top = 0, side = 0;
  };
  void structureBoxes(const StructPlan& p, std::vector<StructBox>& out) const;
  bool nearStructure(int x, int z, int margin) const;
  static constexpr int STRUCT_CELL = 144;
  // the box of voxels a structure may write (what placeStructures tests chunks against), lo and hi inclusive
  static void structureBox(const StructPlan& p, ivec3& lo, ivec3& hi);
  // A place where a feature stands (a tree, a boulder, a log...: the kinds of ForcedFeature): the head of the
  // feature code's loop, for whoever needs to know what stands where without growing it. Such places lie on a
  // grid of FEATURE_CELL voxels, one at most in each cell (gx, gz); nothing they grow reaches farther than
  // FEATURE_REACH voxels to the side.
  struct FeatureSite {
    int x = 0, y = 0, z = 0;  // the cell above the ground
    int kind = 0;
    ColumnInfo c;             // of its column
    Rng r;                    // the random numbers, as the kind's own code takes them over
  };
  static constexpr int FEATURE_CELL = 10, FEATURE_REACH = 22;
  // false: nothing stands in that cell, or nothing that could reach the heights yLo..yHi
  bool featureSite(int gx, int gz, int yLo, int yHi, FeatureSite& s) const;
  // How big it grows: the first random numbers its kind's code draws (a trunk's or a cactus's height or a log's
  // length, a thick or doubled trunk, where a pine's branches begin, the way a palm leans or a log lies, a
  // boulder's radius)
  struct FeatureSize {
    int th = 0, startY = 0, dir = 0;
    bool big = false;
    float rad = 0;
  };
  static FeatureSize featureSize(int kind, Rng& r);
  // A tree as a few boxes, for cells too big to hold its voxels: its trunk and its crown as its kind's code grows
  // them on average (held to grown trees by the tests). Voxels from the trunk's foot, hi exclusive; tex: what it
  // is made of; quarters: how much of each of its voxels is matter (0..4: a crown is mostly air)
  struct CrownBox {
    ivec3 lo, hi;
    int tex = 0, quarters = 4;
  };
  int crownBoxes(const FeatureSite& s, const FeatureSize& f, CrownBox out[4]) const;

 private:
  void buildStates(Registry& reg);
  // hw: height above the water, hd: above the datum (meters)
  Biome pickBiome(float hw, float hd, float t, float hu, float w, float mountain, float river, float cont) const;
  void placeFeatures(ivec3 cpos, uint32_t* out) const;
  void generateCells(ivec3 cpos, uint32_t* out, const ColumnInfo* given) const;
  void settle(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose) const;
  template <class WR> void featuresT(WR& W, const ForcedFeature* F = nullptr) const;
  // surface materials: the top voxel (steep: height change per voxel), the layer under it, and deeper ground
  uint32_t topMaterial(const ColumnInfo& c, int x, int y, int z, float steep) const;
  uint32_t subMaterial(const ColumnInfo& c, int y) const;
  uint32_t deepMaterial(const ColumnInfo& c, int x, int y, int z, int depth, bool ores) const;
  void placeStructures(ivec3 cpos, uint32_t* out) const;
  // distant terrain (gen/lodgen.cpp): structures and trees written into a tile column's coarse cells. solid: what
  // each cell is to the cells beside it; ground: each column's averaged height
  void coarseStructures(CoarseGrid& G) const;
  void coarseTrees(CoarseGrid& G, const std::vector<float>& ground) const;
  void buildStructure(const StructPlan& p, int bx, int by, int bz, uint32_t* out) const;
  // the textures a structure is built of, drawn from its own numbers r (as buildStructure draws them)
  void structureTextures(const StructPlan& p, Rng& r, int& wallT, int& postT, int& roofT, int& floorT, int& foundT) const;
  void coarseStructureBoxes(CoarseGrid& G) const;  // (gen/lodgen.cpp)
  GenParams p_;
  Noise nCont, nEro, nPeak, nHill, nDet, nWarp, nRiver, nTemp, nHum, nWeird, nOver, nCave1, nCave2, nCave3, nOre, nStoneVar, nSurf;
  int seaY_ = 0, lavaY_ = 0, deepY_ = 0, snowY_ = 0;
  uint64_t paramKey_ = 0;  // a hash of all the params (caches keyed by it)
  void buildDeco(Deco& d) const;
  mutable std::mutex decoMu_;
  mutable std::unique_ptr<Deco> deco_;
  mutable std::atomic<const Deco*> decoPtr_{nullptr};
  Registry* reg_ = nullptr;
};
