#pragma once
// Deterministic world generator. All functions are pure functions of (seed, params, position) so any
// device generates identical chunks, previews and LOD terrain.
#include <cstdint>
#include <vector>
#include <string>
#include <mutex>
#include <unordered_map>
#include <memory>
#include "core/noise.h"
#include "core/math.h"
#include "core/json.h"
#include "world/registry.h"

constexpr int VPM = 3;  // voxels per meter

enum Biome : uint8_t {
  B_OCEAN = 0, B_DEEP_OCEAN, B_BEACH, B_PLAINS, B_FOREST, B_BIRCH, B_BLOSSOM, B_TAIGA, B_SNOWY, B_DESERT,
  B_BADLANDS, B_SAVANNA, B_JUNGLE, B_SWAMP, B_MOUNTAINS, B_PEAKS, B_RIVER, B_COUNT
};
extern const char* kBiomeNames[B_COUNT];

struct LooseCheck;
struct GenParams {
  uint64_t seed = 12345;
  int preset = 0;               // 0 default, 1 amplified, 2 islands, 3 caves, 4 flat
  float seaLevel = 0;           // meters
  float heightScale = 1;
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
  float vegetation = 1;
  float smoothing = 1;
  float snowLine = 95;          // meters above sea level
  float beachWidth = 1;
  float flatHeight = 4;         // meters (flat preset)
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

struct CoarseVotes;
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
  // fills CS^3 states; loose (optional): what may hang on nothing, for the world to check once the chunks around
  // it are there (see settle)
  void generate(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose = nullptr) const;
  // preview / LOD
  uint32_t previewColor(int x, int z, const ColumnInfo& c) const;  // RGBA for top-down map
  uint32_t sliceColor(int x, int y, int z) const;
  uint32_t biomeSurfaceColor(Biome b, float heightVox) const;
  // LOD: coarse voxels of size 2^level for a column of LOD tiles (see gen/coarse.h)
  void generateCoarse(int level, int tx, int tz, CoarseGrid& out) const;
  // trees, boulders and logs counted into coarse voxels (the same placement as chunks get)
  void coarseFeatures(CoarseVotes& v) const;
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
        mPlate = -1, mSphere = -1, mBush = -1, mFull = 0, mSlab = -1, mFrond = -1;
    // textures
    int tLeaves = -1, tLeavesBirch = -1, tLeavesPine = -1, tLeavesJungle = -1, tLeavesAcacia = -1, tBlossom = -1,
        tBarkOak = -1, tBarkBirch = -1, tBarkPine = -1, tBarkJungle = -1, tBarkAcacia = -1, tBarkPalm = -1, tPlant = -1,
        tPlantDry = -1, tFlowers[6] = {-1, -1, -1, -1, -1, -1}, tCactus = -1, tMushRed = -1, tMushBrown = -1, tReed = -1,
        tLily = -1, tCrystal = -1, tStone = -1, tGravel = -1, tMoss = -1, tSnow = -1, tVine = -1, tCalcite = -1,
        tPalmLeaf = -1, tIce = -1, tDeadBush = -1;
    // structures (resolved by name; missing ones fall back to stone/full)
    int tCobble = 0, tMossyCobble = 0, tStoneBricks = 0, tSandBricks = 0, tBricks = 0, tPlaster = 0, tPlanksOak = 0,
        tPlanksPine = 0, tPlanksDark = 0, tRoofTiles = 0, tThatch = 0, tSlate = 0, tGlass = 0, tLampWarm = 0,
        tWoolRed = 0, tWoolWhite = 0, tSandstone = 0, tWater = 0, tIron = 0, tTiles = 0;
    int mPane = 0, mStairs = 0, mTable = 0, mChair = 0, mLantern = 0, mBed = 0, mShelf = 0, mLadder = 0, mFence = 0,
        mChain = 0, mFrame = 0, mBeam = 0, mPillar2 = 0, mWedgeHalf = 0, mPanel = 0, mBackPanel = 0, mLayer12 = 0;
    int tEmber = 0;
  } S;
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
  bool nearStructure(int x, int z, int margin) const;
  static constexpr int STRUCT_CELL = 144;

 private:
  void buildStates(Registry& reg);
  Biome pickBiome(float h, float t, float hu, float w, float mountain, float river, float cont) const;
  void placeFeatures(ivec3 cpos, uint32_t* out) const;
  void generateCells(ivec3 cpos, uint32_t* out) const;
  void settle(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose) const;
  template <class WR> void featuresT(WR& W) const;
  // surface materials: the top voxel (steep: height change per voxel), the layer under it, and deeper ground
  uint32_t topMaterial(const ColumnInfo& c, int x, int y, int z, float steep) const;
  uint32_t subMaterial(const ColumnInfo& c, int y) const;
  uint32_t deepMaterial(const ColumnInfo& c, int x, int y, int z, int depth, bool ores) const;
  void placeStructures(ivec3 cpos, uint32_t* out) const;
  void buildStructure(const StructPlan& p, int bx, int by, int bz, uint32_t* out) const;
  GenParams p_;
  Noise nCont, nEro, nPeak, nHill, nDet, nWarp, nRiver, nTemp, nHum, nWeird, nOver, nCave1, nCave2, nCave3, nOre, nStoneVar, nSurf;
  int seaY_ = 0, lavaY_ = 0, deepY_ = 0, snowY_ = 0;
  Registry* reg_ = nullptr;
};
