#include "gen/worldgen.h"
#include "phys/support.h"
#include "gen/coarse.h"
#include "world/chunk.h"
#include "core/util.h"
#include <cmath>
#include <algorithm>

const char* kBiomeNames[B_COUNT] = {"Ocean", "Deep Ocean", "Beach", "Plains", "Forest", "Birch Forest", "Blossom Grove",
                                    "Taiga", "Snowy Tundra", "Desert", "Badlands", "Savanna", "Jungle", "Swamp",
                                    "Mountains", "Peaks", "River"};

// ------------------------------------------------------------------ params
Json GenParams::toJson() const {
  Json j = Json::object();
  j["seed"] = std::to_string(seed);
  j["preset"] = preset;
  j["seaLevel"] = seaLevel; j["heightScale"] = heightScale; j["continentScale"] = continentScale;
  j["mountains"] = mountains; j["roughness"] = roughness; j["erosion"] = erosion; j["overhangs"] = overhangs;
  j["biomeScale"] = biomeScale; j["temperature"] = temperature; j["humidity"] = humidity; j["rivers"] = rivers;
  j["caves"] = caves; j["caveSize"] = caveSize; j["ores"] = ores; j["trees"] = trees; j["vegetation"] = vegetation;
  j["smoothing"] = smoothing; j["snowLine"] = snowLine; j["beachWidth"] = beachWidth; j["flatHeight"] = flatHeight;
  j["structures"] = structures;
  return j;
}
void GenParams::fromJson(const Json& j) {
  if (j["seed"].type == Json::Str) seed = std::strtoull(j["seed"].s.c_str(), nullptr, 10);
  else if (j["seed"].type == Json::Num) seed = (uint64_t)j["seed"].n;
  preset = j["preset"].i(preset);
  auto f = [&](const char* k, float& v) { if (j.has(k)) v = (float)j[k].num(v); };
  f("seaLevel", seaLevel); f("heightScale", heightScale); f("continentScale", continentScale); f("mountains", mountains);
  f("roughness", roughness); f("erosion", erosion); f("overhangs", overhangs); f("biomeScale", biomeScale);
  f("temperature", temperature); f("humidity", humidity); f("rivers", rivers); f("caves", caves); f("caveSize", caveSize);
  f("ores", ores); f("trees", trees); f("vegetation", vegetation); f("smoothing", smoothing); f("snowLine", snowLine);
  f("beachWidth", beachWidth); f("flatHeight", flatHeight); f("structures", structures);
}
void GenParams::applyPreset(int p) {
  uint64_t s = seed;
  *this = GenParams();
  seed = s;
  preset = p;
  switch (p) {
    case 1: heightScale = 2.2f; mountains = 1.8f; overhangs = 0.6f; roughness = 1.3f; break;          // amplified
    case 2: continentScale = 0.45f; seaLevel = 10; mountains = 0.5f; beachWidth = 1.8f; break;          // islands
    case 3: caves = 2.2f; caveSize = 1.7f; overhangs = 0.8f; ores = 2.0f; break;                        // caves
    case 4: trees = 0.0f; vegetation = 0.0f; caves = 0; overhangs = 0; break;                           // flat
    default: break;
  }
}

// ------------------------------------------------------------------ helpers
namespace {
inline double lerpd(double a, double b, double t) { return a + (b - a) * t; }
inline double sstep(double a, double b, double x) {
  double t = (x - a) / (b - a);
  t = t < 0 ? 0 : (t > 1 ? 1 : t);
  return t * t * (3 - 2 * t);
}
inline double trilerp(const double c[8], double fx, double fy, double fz) {
  double x00 = lerpd(c[0], c[1], fx), x10 = lerpd(c[2], c[3], fx), x01 = lerpd(c[4], c[5], fx), x11 = lerpd(c[6], c[7], fx);
  return lerpd(lerpd(x00, x10, fy), lerpd(x01, x11, fy), fz);
}
// piecewise linear spline
double spline(const double* xs, const double* ys, int n, double x) {
  if (x <= xs[0]) return ys[0];
  for (int i = 1; i < n; i++)
    if (x <= xs[i]) return lerpd(ys[i - 1], ys[i], (x - xs[i - 1]) / (xs[i] - xs[i - 1]));
  return ys[n - 1];
}
inline float hashf(int x, int y, int z, uint32_t s) { return (hash3i(x, y, z, s) >> 8) * (1.0f / 16777216.0f); }
constexpr int LAT = 4;  // lattice spacing for 3D noise
}  // namespace

void WorldGen::init(const GenParams& p, Registry& reg) {
  p_ = p;
  reg_ = &reg;
  uint64_t s = p.seed;
  nCont.seed(s * 31 + 1); nEro.seed(s * 31 + 2); nPeak.seed(s * 31 + 3); nHill.seed(s * 31 + 4); nDet.seed(s * 31 + 5);
  nWarp.seed(s * 31 + 6); nRiver.seed(s * 31 + 7); nTemp.seed(s * 31 + 8); nHum.seed(s * 31 + 9); nWeird.seed(s * 31 + 10);
  nOver.seed(s * 31 + 11); nCave1.seed(s * 31 + 12); nCave2.seed(s * 31 + 13); nCave3.seed(s * 31 + 14); nOre.seed(s * 31 + 15);
  nStoneVar.seed(s * 31 + 16); nSurf.seed(s * 31 + 17);
  seaY_ = (int)std::floor(p.seaLevel * VPM);
  lavaY_ = (int)((p.seaLevel - 125) * VPM);
  deepY_ = (int)((p.seaLevel - 55) * VPM);
  snowY_ = (int)((p.seaLevel + p.snowLine) * VPM);
  buildStates(reg);
}

void WorldGen::buildStates(Registry& reg) {
  auto T = [&](const char* n, const char* fb = "stone") {
    int id = reg.textureId(n);
    if (id < 0) id = reg.textureId(fb);
    return id < 0 ? 0 : id;
  };
  auto M = [&](const char* n) { return reg.modelId(n); };
  int full = std::max(0, M("full"));
  S.mFull = full;
  auto simple = [&](const char* n) { return reg.simple(full, T(n)); };
  auto mix = [&](const char* a, const char* b, int mode, uint8_t p0, uint8_t p1, uint8_t p2, uint8_t p3) {
    uint8_t p[4] = {p0, p1, p2, p3};
    return reg.mixed(full, T(a), T(b), mode, p);
  };
  S.air = 0;
  S.stone = simple("stone");
  S.deepstone = simple("deepstone");
  S.dirt = simple("dirt");
  S.grass = mix("dirt", "grass", MIX_TOP, 110, 150, 160, 0);
  S.grassForest = mix("dirt", "grass_forest", MIX_TOP, 110, 150, 160, 1);
  S.grassDry = mix("dirt", "grass_dry", MIX_TOP, 90, 170, 130, 2);
  S.grassLush = mix("dirt", "grass_lush", MIX_TOP, 130, 150, 190, 3);
  S.grassCold = mix("dirt", "grass_cold", MIX_TOP, 100, 150, 150, 4);
  S.podzol = mix("dirt", "podzol", MIX_TOP, 120, 160, 140, 5);
  S.snowGrass = mix("dirt", "snow", MIX_TOP, 95, 120, 200, 6);  // 48% snow: the ground stays dirt (snow is powder)
  S.sand = simple("sand");
  S.redSand = simple("red_sand");
  S.sandstone = simple("sandstone");
  S.terracotta = simple("terracotta");
  S.gravel = simple("gravel");
  S.clay = simple("clay");
  S.mud = simple("mud");
  S.snow = simple("snow");
  S.ice = simple("ice");
  S.water = simple("water");
  S.lava = simple("lava");
  S.swampTop = mix("mud", "grass_lush", MIX_NOISE, 120, 140, 90, 7);
  S.mossStone = mix("stone", "moss", MIX_TOP, 150, 120, 200, 8);
  S.bedrockish = simple("deepstone");
  S.stoneVar[0] = mix("stone", "granite", MIX_NOISE, 90, 120, 60, 9);
  S.stoneVar[1] = mix("stone", "diorite", MIX_VEINS, 100, 90, 60, 10);
  S.stoneVar[2] = simple("andesite");
  S.stoneVar[3] = mix("stone", "slate", MIX_STRIPES, 70, 120, 20, 11);
  S.stoneVar[4] = mix("deepstone", "calcite", MIX_VEINS, 120, 70, 60, 12);
  S.stoneVar[5] = mix("granite", "stone", MIX_CRACKS, 100, 60, 0, 13);
  const char* ores[6] = {"ore_coal", "ore_copper", "ore_iron", "ore_gold", "ore_gem", "ore_ruby"};
  for (int i = 0; i < 6; i++) S.ores[i] = mix(i >= 3 ? "deepstone" : "stone", ores[i], MIX_SPOTS, 120, 110 + i * 5, 70, (uint8_t)(20 + i));
  S.gravelBed = mix("gravel", "sand", MIX_NOISE, 100, 110, 100, 30);
  S.sandBed = mix("sand", "clay", MIX_NOISE, 80, 90, 100, 31);
  S.mWedge = M("wedge"); S.mOuter = M("wedge_outer"); S.mTuft = M("tuft");
  S.mFlower = M("flower"); S.mPebbles = M("pebbles"); S.mCarpet = M("carpet"); S.mPillar4 = M("pillar_4");
  S.mPillar8 = M("pillar_8"); S.mPillar12 = M("pillar_12"); S.mLeafCluster = M("leaf_cluster"); S.mCone = M("cone");
  S.mCrystal = M("crystal"); S.mMushroom = M("mushroom"); S.mReed = M("reed"); S.mPlate = M("plate");
  S.mSphere = M("sphere"); S.mBush = M("bush"); S.mSlab = M("slab"); S.mFrond = M("frond");
  S.mStub4 = M("stub_4"); S.mStub8 = M("stub_8"); S.mStub12 = M("stub_12"); S.mCylinder = M("cylinder"); S.mCurtain = M("curtain");
  S.tLeaves = T("leaves"); S.tLeavesBirch = T("leaves_birch", "leaves"); S.tLeavesPine = T("leaves_pine", "leaves");
  S.tLeavesJungle = T("leaves_jungle", "leaves"); S.tLeavesAcacia = T("leaves_acacia", "leaves"); S.tBlossom = T("blossom", "leaves");
  S.tBarkOak = T("bark_oak"); S.tBarkBirch = T("bark_birch", "bark_oak"); S.tBarkPine = T("bark_pine", "bark_oak");
  S.tBarkJungle = T("bark_jungle", "bark_oak"); S.tBarkAcacia = T("bark_acacia", "bark_oak"); S.tBarkPalm = T("bark_palm", "bark_oak");
  S.tPlant = T("plant_grass"); S.tPlantDry = T("plant_dry", "plant_grass");
  const char* fl[6] = {"flower_red", "flower_yellow", "flower_blue", "flower_white", "flower_purple", "flower_orange"};
  for (int i = 0; i < 6; i++) S.tFlowers[i] = T(fl[i], "plant_grass");
  S.tCactus = T("cactus"); S.tMushRed = T("mushroom_red"); S.tMushBrown = T("mushroom_brown"); S.tReed = T("reed", "plant_grass");
  S.tLily = T("lily", "leaves"); S.tCrystal = T("crystal"); S.tStone = T("stone"); S.tGravel = T("gravel"); S.tMoss = T("moss");
  S.tSnow = T("snow"); S.tVine = T("vine", "leaves"); S.tCalcite = T("calcite"); S.tPalmLeaf = T("palm_leaf", "leaves");
  S.tIce = T("ice"); S.tDeadBush = T("dead_bush", "plant_dry");
  S.tCobble = T("cobble"); S.tMossyCobble = T("mossy_cobble", "cobble"); S.tStoneBricks = T("stone_bricks");
  S.tSandBricks = T("sandstone_bricks", "sandstone"); S.tBricks = T("bricks"); S.tPlaster = T("plaster", "calcite");
  S.tPlanksOak = T("planks_oak", "bark_oak"); S.tPlanksPine = T("planks_pine", "bark_pine"); S.tPlanksDark = T("planks_dark", "bark_pine");
  S.tRoofTiles = T("roof_tiles", "bricks"); S.tThatch = T("thatch", "plant_dry"); S.tSlate = T("slate");
  S.tGlass = T("glass", "ice"); S.tLampWarm = T("lamp_warm", "crystal"); S.tWoolRed = T("wool_red", "terracotta");
  S.tWoolWhite = T("wool_white", "snow"); S.tSandstone = T("sandstone"); S.tWater = T("water"); S.tIron = T("iron", "stone");
  S.tTiles = T("tiles_terracotta", "terracotta");
  auto M2 = [&](const char* n) { int id = reg.modelId(n); return id < 0 ? full : id; };
  S.mPane = M2("pane"); S.mStairs = M2("stairs"); S.mTable = M2("table"); S.mChair = M2("chair"); S.mLantern = M2("lantern");
  S.mBed = M2("bed"); S.mShelf = M2("shelf"); S.mLadder = M2("ladder"); S.mFence = M2("fence"); S.mChain = M2("chain");
  S.mFrame = M2("frame"); S.mBeam = M2("beam"); S.mPillar2 = M2("pillar_2"); S.mWedgeHalf = M2("wedge_half");
  S.mPanel = M2("panel"); S.mBackPanel = M2("back_panel"); S.mLayer12 = M2("layer_12"); S.tEmber = T("ember", "lava");
}

// ------------------------------------------------------------------ column
ColumnInfo WorldGen::column(int x, int z) const {
  ColumnInfo c;
  if (p_.preset == 4) { c.height = p_.flatHeight * VPM; c.biome = B_PLAINS; return c; }
  double mx = x / (double)VPM, mz = z / (double)VPM;
  double wx = mx + nWarp.fbm2(mx / 350.0, mz / 350.0, 2) * 70.0;
  double wz = mz + nWarp.fbm2(mx / 350.0 + 41.3, mz / 350.0 - 17.9, 2) * 70.0;
  double cs = 1.0 / (1500.0 * p_.continentScale);
  double cont = nCont.fbm2(wx * cs, wz * cs, 5) * 1.25;
  if (p_.preset == 2) cont -= 0.35;
  static const double cx[] = {-1.0, -0.5, -0.28, -0.14, 0.0, 0.25, 0.55, 1.0};
  static const double cy[] = {-48, -32, -10, 1.0, 4.0, 13, 28, 46};
  double base = spline(cx, cy, 8, cont);
  double ero = nEro.fbm2(wx / 900.0, wz / 900.0, 3) * 1.2 / std::max(0.2, (double)p_.erosion);
  double mf = sstep(0.15, -0.45, ero) * sstep(-0.1, 0.25, cont);
  double peaks = nPeak.ridged2(wx / 520.0, wz / 520.0, 5);
  double mountain = peaks * peaks * 240.0 * mf * p_.mountains;
  double hills = nHill.fbm2(wx / 160.0, wz / 160.0, 4) * 15.0 * p_.roughness * (0.35 + 0.65 * (1 - mf));
  double detail = nDet.fbm2(mx / 38.0, mz / 38.0, 3) * 2.4 * p_.roughness;
  double h = base + mountain + hills + detail;
  // rivers
  double rv = nRiver.fbm2(wx / 900.0, wz / 900.0, 3);
  double rw = 0.028 * p_.rivers;
  double river = p_.rivers > 0 ? (1.0 - sstep(rw * 0.35, rw, rv < 0 ? -rv : rv)) : 0;
  river *= 1.0 - sstep(22.0, 55.0, h);
  if (h > -3.0 && river > 0) h = lerpd(h, -2.6 - river * 1.5, river);
  h *= p_.heightScale;
  h += p_.seaLevel;
  c.height = (float)(h * VPM);
  c.cont = (float)cont;
  c.erosion = (float)ero;
  c.mountain = (float)mf;
  c.river = (float)river;
  double bs = 1.0 / (1100.0 * p_.biomeScale);
  double t = nTemp.fbm2(mx * bs, mz * bs, 3) * 1.3 + p_.temperature - std::max(0.0, h - p_.seaLevel - 22.0) / 160.0;
  double hu = nHum.fbm2(mx * bs + 91.7, mz * bs - 13.1, 3) * 1.3 + p_.humidity;
  c.temp = (float)t;
  c.humid = (float)hu;
  c.weird = (float)nWeird.fbm2(mx / 700.0, mz / 700.0, 2);
  c.biome = pickBiome((float)(h - p_.seaLevel), c.temp, c.humid, c.weird, c.mountain, c.river, c.cont);
  return c;
}

Biome WorldGen::pickBiome(float h, float t, float hu, float w, float mountain, float river, float cont) const {
  if (river > 0.55f && h < 1.0f) return B_RIVER;
  if (h < -14) return B_DEEP_OCEAN;
  if (h < -1.2f) return B_OCEAN;
  if (h < 2.6f * p_.beachWidth && cont < 0.08f && t > -0.45f) return B_BEACH;
  if (h > p_.snowLine) return B_PEAKS;
  if (mountain > 0.5f && h > 45) return B_MOUNTAINS;
  if (t < -0.5f) return B_SNOWY;
  if (t < -0.22f) return B_TAIGA;
  if (t > 0.32f) {
    if (hu < -0.12f) return w > 0.25f ? B_BADLANDS : B_DESERT;
    if (hu < 0.22f) return B_SAVANNA;
    return B_JUNGLE;
  }
  if (hu > 0.38f && h < 5 && t > -0.05f) return B_SWAMP;
  if (hu > 0.28f && w > 0.15f) return B_BLOSSOM;
  if (hu > 0.12f) return w < -0.2f ? B_BIRCH : B_FOREST;
  if (hu > -0.05f && w > 0.3f) return B_BIRCH;
  return B_PLAINS;
}

// globally-aligned lattice so any chunk computes identical values
float WorldGen::overhang(int x, int y, int z, const ColumnInfo& c) const {
  if (p_.overhangs <= 0) return 0;
  int x0 = floordiv(x, LAT) * LAT, y0 = floordiv(y, LAT) * LAT, z0 = floordiv(z, LAT) * LAT;
  double v[8];
  for (int i = 0; i < 8; i++) {
    int lx = x0 + (i & 1) * LAT, ly = y0 + ((i >> 1) & 1) * LAT, lz = z0 + ((i >> 2) & 1) * LAT;
    v[i] = nOver.n3(lx / (VPM * 26.0), ly / (VPM * 16.0), lz / (VPM * 26.0));
  }
  double n = trilerp(v, (x - x0) / (double)LAT, (y - y0) / (double)LAT, (z - z0) / (double)LAT);
  double amp = p_.overhangs * 11.0 * VPM * (0.25 + c.mountain * 1.5);
  return (float)(n * amp);
}

bool WorldGen::cave(int x, int y, int z, float colH) const {
  if (p_.caves <= 0) return false;
  if (y > colH - 7) return false;
  int x0 = floordiv(x, LAT) * LAT, y0 = floordiv(y, LAT) * LAT, z0 = floordiv(z, LAT) * LAT;
  double a[8], b[8], c[8];
  for (int i = 0; i < 8; i++) {
    int lx = x0 + (i & 1) * LAT, ly = y0 + ((i >> 1) & 1) * LAT, lz = z0 + ((i >> 2) & 1) * LAT;
    a[i] = nCave1.n3(lx / (VPM * 48.0), ly / (VPM * 26.0), lz / (VPM * 48.0));
    b[i] = nCave2.n3(lx / (VPM * 34.0), ly / (VPM * 22.0), lz / (VPM * 34.0));
    c[i] = nCave3.n3(lx / (VPM * 34.0) + 7.3, ly / (VPM * 22.0) - 3.1, lz / (VPM * 34.0) + 11.7);
  }
  double fx = (x - x0) / (double)LAT, fy = (y - y0) / (double)LAT, fz = (z - z0) / (double)LAT;
  double cheese = trilerp(a, fx, fy, fz);
  double depthBoost = std::min(1.0, (colH - y) / (VPM * 40.0));
  if (cheese > 0.62 - 0.12 * p_.caves * depthBoost) return true;
  double w = 0.055 * p_.caveSize * std::min(1.5, (double)p_.caves);
  double s1 = trilerp(b, fx, fy, fz), s2 = trilerp(c, fx, fy, fz);
  return (s1 < 0 ? -s1 : s1) < w && (s2 < 0 ? -s2 : s2) < w;
}

bool WorldGen::solidAt(int x, int y, int z) const {
  ColumnInfo c = column(x, z);
  return (c.height - (float)y) + overhang(x, y, z, c) > 0;
}

int WorldGen::surfaceY(int x, int z) const {
  ColumnInfo c = column(x, z);
  int top = (int)std::floor(c.height) + (p_.overhangs > 0 ? (int)(p_.overhangs * 11 * VPM * 1.75f) + 2 : 1);
  int bottom = (int)std::floor(c.height) - 80;
  for (int y = top; y > bottom; y--)
    if ((c.height - (float)y) + overhang(x, y, z, c) > 0) return y;
  return (int)std::floor(c.height);
}

// ------------------------------------------------------------------ chunk generation
namespace {
enum : uint8_t { C_SKY = 0, C_SOLID = 1, C_CAVE = 2 };
constexpr int PADXZ = CS + 2, PADY = CS + 10;  // local y range [-1, CS+8]
}

// surface materials (shared by chunk generation and the coarse LOD voxels)
uint32_t WorldGen::topMaterial(const ColumnInfo& c, int x, int y, int z, float steep) const {
  const uint32_t seed32 = (uint32_t)p_.seed;
  const int snowY = snowY_;
  if (y < seaY_ - 1) {
    switch (c.biome) {
      case B_RIVER: return hashf(x, 0, z, seed32 + 5) < 0.6f ? S.gravelBed : S.sand;
      case B_SWAMP: return S.mud;
      case B_DEEP_OCEAN: return nSurf.n2(x / 40.0, z / 40.0) > 0.2 ? S.gravel : S.sandBed;
      default: return nSurf.n2(x / 50.0, z / 50.0) > 0.35 ? S.gravelBed : (nSurf.n2(x / 30.0 + 9, z / 30.0) > 0.4 ? S.clay : S.sand);
    }
  }
  float snowNoise = (float)nSurf.n2(x / 60.0, z / 60.0) * 8 * VPM;
  if (y > snowY + snowNoise) return steep > 2.5f ? S.stone : S.snowGrass;
  if (steep > 3.2f && c.biome != B_DESERT && c.biome != B_BEACH) return c.mountain > 0.3f ? S.stoneVar[(x / 60 + z / 60) & 1] : S.stone;
  switch (c.biome) {
    case B_BEACH: return c.temp < -0.3f ? S.gravel : S.sand;
    case B_DESERT: return S.sand;
    case B_BADLANDS: return S.redSand;
    case B_SAVANNA: return S.grassDry;
    case B_JUNGLE: return S.grassLush;
    case B_SWAMP: return S.swampTop;
    case B_TAIGA: return nSurf.n2(x / 25.0, z / 25.0) > 0.1 ? S.podzol : S.grassCold;
    case B_SNOWY: return S.snowGrass;
    case B_FOREST: case B_BIRCH: return S.grassForest;
    case B_MOUNTAINS: return y > snowY - 20 * VPM ? S.grassCold : S.grass;
    case B_PEAKS: return S.snowGrass;
    case B_RIVER: return S.sand;
    default: return S.grass;
  }
}
uint32_t WorldGen::subMaterial(const ColumnInfo& c, int y) const {
  if (y < seaY_ - 1) return c.biome == B_SWAMP ? S.mud : (c.biome == B_RIVER ? S.gravel : S.sand);
  switch (c.biome) {
    case B_BEACH: case B_DESERT: return S.sand;
    case B_BADLANDS: return S.terracotta;
    case B_PEAKS: return S.stone;
    case B_SWAMP: return S.mud;
    default: return S.dirt;
  }
}
uint32_t WorldGen::deepMaterial(const ColumnInfo& c, int x, int y, int z, int depth, bool ores) const {
  const uint32_t seed32 = (uint32_t)p_.seed;
  const int deepY = deepY_;
  if (c.biome == B_DESERT && depth < 18) return S.sandstone;
  if (c.biome == B_BADLANDS && depth < 60) return S.terracotta;
  bool deep = y < deepY + (int)(nSurf.n2(x / 20.0, z / 20.0) * 6);
  // ores
  if (ores && p_.ores > 0) {
    double o = nOre.n3(x / (VPM * 3.5), y / (VPM * 3.5), z / (VPM * 3.5));
    double th = 0.72 - 0.06 * std::min(2.0, (double)p_.ores);
    if (o > th) {
      int kind = (int)(hash3i(x >> 4, y >> 4, z >> 4, seed32 + 77) % 6);
      int mhy = (int)(p_.seaLevel * VPM);
      if (kind == 3 && y > mhy - 30 * VPM) kind = 2;
      if (kind == 4 && y > mhy - 60 * VPM) kind = 1;
      if (kind == 5 && y > mhy - 45 * VPM) kind = 0;
      return S.ores[kind];
    }
  }
  double v = nStoneVar.n3(x / (VPM * 30.0), y / (VPM * 22.0), z / (VPM * 30.0));
  if (deep) return v > 0.4 ? S.stoneVar[4] : S.deepstone;
  if (v > 0.42) return S.stoneVar[0];
  if (v < -0.45) return S.stoneVar[1];
  double v2 = nStoneVar.n3(x / (VPM * 18.0) + 50, y / (VPM * 18.0), z / (VPM * 18.0) - 50);
  if (v2 > 0.5) return S.stoneVar[2];
  if (v2 < -0.55) return S.stoneVar[3];
  return S.stone;
}


void WorldGen::generate(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose) const {
  generateCells(cpos, out);
  settle(cpos, out, loose);
}

// What the generator wrote that hangs on nothing (no bonded path to the chunk's sides, not resting on sand or on
// water). Whole blocks of rock in a sand bank (over a cave) become that sand, specks of a few blocks go; anything
// bigger is left for the world to drop when it loads. Pieces reaching the chunk's sides may hang on the next
// chunk: the world checks them once that is there.
// (Floating islands, if they come, will need a mark that tells this pass to leave them be.)
void WorldGen::settle(ivec3 cpos, uint32_t* out, std::vector<LooseCheck>* loose) const {
  bool uniform = true;
  for (int i = 1; i < CS3 && uniform; i++) uniform = out[i] == out[0];
  if (uniform) return;
  const Registry& reg = *reg_;
  std::vector<LoosePiece> pieces;
  std::vector<uint32_t> members;
  findLoosePieces(reg, out, ivec3(CS, CS, CS), CS3, pieces, &members);
  const ivec3 base = cpos * CS;
  auto cube = [](const BlockState& b) {
    for (int f = 0; f < 6; f++)
      if (b.contact[f] != 0xFFFF) return false;
    return true;
  };
  for (const LoosePiece& lp : pieces) {
    if (lp.boundary) {
      if (loose && !lp.manyEdges && lp.size <= 4096) {
        LooseCheck lc;
        lc.cell = base + lp.cell;
        for (auto& e : lp.edges) lc.edges.push_back({base + e.first, e.second});
        loose->push_back(std::move(lc));
      }
      continue;
    }
    uint32_t sand = 0;
    bool rock = true;
    for (uint32_t k = lp.first; k < lp.first + (uint32_t)lp.size && rock; k++) {
      uint32_t i = members[k];
      rock = cube(reg.state(out[i]));
      int x = (int)(i % CS), z = (int)((i / CS) % CS), y = (int)(i / (CS * CS));
      for (int f = 0; f < 6 && !sand; f++) {
        int qx = x + DIRS[f].x, qy = y + DIRS[f].y, qz = z + DIRS[f].z;
        if ((unsigned)qx >= (unsigned)CS || (unsigned)qy >= (unsigned)CS || (unsigned)qz >= (unsigned)CS) continue;
        uint32_t q = out[cidx(qx, qy, qz)];
        if (!q) continue;
        const BlockState& b = reg.state(q);
        if (!b.bonds && (b.flags & SF_COLLIDE) && !(b.flags & SF_LIQUID) && cube(b)) sand = q;
      }
    }
    if (rock && sand) {
      for (uint32_t k = lp.first; k < lp.first + (uint32_t)lp.size; k++) out[members[k]] = sand;
      continue;
    }
    if (lp.size <= 8) {
      // a speck left in the air (rock in a cave, a crumb of an overhang): gone (or what is around: water, lava)
      for (uint32_t k = lp.first; k < lp.first + (uint32_t)lp.size; k++) {
        uint32_t i = members[k], fill = 0;
        int x = (int)(i % CS), z = (int)((i / CS) % CS), y = (int)(i / (CS * CS));
        for (int f = 0; f < 6 && !fill; f++) {
          int qx = x + DIRS[f].x, qy = y + DIRS[f].y, qz = z + DIRS[f].z;
          if ((unsigned)qx >= (unsigned)CS || (unsigned)qy >= (unsigned)CS || (unsigned)qz >= (unsigned)CS) continue;
          uint32_t q = out[cidx(qx, qy, qz)];
          if (q && (reg.state(q).flags & SF_LIQUID)) fill = q;
        }
        out[i] = fill;
      }
      continue;
    }
    if (loose) loose->push_back({base + lp.cell, {}});
  }
}

void WorldGen::generateCells(ivec3 cpos, uint32_t* out) const {
  const int bx = cpos.x * CS, by = cpos.y * CS, bz = cpos.z * CS;
  Registry& reg = *reg_;
  if (p_.preset == 4) {
    int top = (int)std::floor(p_.flatHeight * VPM);
    for (int ly = 0; ly < CS; ly++) {
      int y = by + ly;
      uint32_t s = y > top ? 0 : y == top ? S.grass : y > top - 9 ? S.dirt : y > top - 60 ? S.stone : S.deepstone;
      for (int i = 0; i < CS2; i++) out[ly * CS2 + i] = s;
    }
    return;
  }
  // column data (padded by one on each side for slope smoothing)
  std::vector<ColumnInfo> cols((size_t)PADXZ * PADXZ);
  float minH = 1e9f, maxH = -1e9f;
  for (int lz = -1; lz <= CS; lz++)
    for (int lx = -1; lx <= CS; lx++) {
      ColumnInfo c = column(bx + lx, bz + lz);
      cols[(size_t)(lz + 1) * PADXZ + (lx + 1)] = c;
      minH = std::min(minH, c.height);
      maxH = std::max(maxH, c.height);
    }
  float ohMargin = p_.overhangs > 0 ? p_.overhangs * 11 * VPM * 1.75f + 2 : 1;
  bool allAbove = by > maxH + ohMargin + 2;
  if (allAbove) {
    uint32_t fillState = 0;
    for (int ly = 0; ly < CS; ly++) {
      int y = by + ly;
      uint32_t s = y <= seaY_ ? S.water : fillState;
      for (int i = 0; i < CS2; i++) out[ly * CS2 + i] = s;
    }
    // ice on cold sea surface
    if (seaY_ >= by && seaY_ < by + CS)
      for (int lz = 0; lz < CS; lz++)
        for (int lx = 0; lx < CS; lx++) {
          const ColumnInfo& c = cols[(size_t)(lz + 1) * PADXZ + lx + 1];
          if (c.temp < -0.5f) out[cidx(lx, seaY_ - by, lz)] = S.ice;
        }
    placeFeatures(cpos, out);
    return;
  }
  bool anyCaves = p_.caves > 0 && by < maxH - 7;
  bool needOver = p_.overhangs > 0 && by - 1 < maxH + ohMargin && by + CS + 9 > minH - ohMargin;

  // lattice caches for this chunk's padded region
  const int gx0 = floordiv(bx - 1, LAT), gy0 = floordiv(by - 1, LAT), gz0 = floordiv(bz - 1, LAT);
  const int gx1 = floordiv(bx + CS, LAT) + 1, gy1 = floordiv(by + CS + 8, LAT) + 1, gz1 = floordiv(bz + CS, LAT) + 1;
  const int GX = gx1 - gx0 + 1, GY = gy1 - gy0 + 1, GZ = gz1 - gz0 + 1;
  std::vector<double> gOver, gA, gB, gC;
  if (needOver) gOver.resize((size_t)GX * GY * GZ);
  if (anyCaves) { gA.resize((size_t)GX * GY * GZ); gB.resize(gA.size()); gC.resize(gA.size()); }
  for (int k = 0; k < GZ; k++)
    for (int j = 0; j < GY; j++)
      for (int i = 0; i < GX; i++) {
        int lx = (gx0 + i) * LAT, ly = (gy0 + j) * LAT, lz = (gz0 + k) * LAT;
        size_t gi = ((size_t)k * GY + j) * GX + i;
        if (needOver) gOver[gi] = nOver.n3(lx / (VPM * 26.0), ly / (VPM * 16.0), lz / (VPM * 26.0));
        if (anyCaves) {
          gA[gi] = nCave1.n3(lx / (VPM * 48.0), ly / (VPM * 26.0), lz / (VPM * 48.0));
          gB[gi] = nCave2.n3(lx / (VPM * 34.0), ly / (VPM * 22.0), lz / (VPM * 34.0));
          gC[gi] = nCave3.n3(lx / (VPM * 34.0) + 7.3, ly / (VPM * 22.0) - 3.1, lz / (VPM * 34.0) + 11.7);
        }
      }
  auto latSample = [&](const std::vector<double>& g, int x, int y, int z) {
    int x0 = floordiv(x, LAT), y0 = floordiv(y, LAT), z0 = floordiv(z, LAT);
    double v[8];
    for (int i = 0; i < 8; i++) {
      int ii = x0 + (i & 1) - gx0, jj = y0 + ((i >> 1) & 1) - gy0, kk = z0 + ((i >> 2) & 1) - gz0;
      v[i] = g[((size_t)kk * GY + jj) * GX + ii];
    }
    return trilerp(v, (x - x0 * LAT) / (double)LAT, (y - y0 * LAT) / (double)LAT, (z - z0 * LAT) / (double)LAT);
  };

  // classify cells
  std::vector<uint8_t> cls((size_t)PADXZ * PADXZ * PADY);
  auto CL = [&](int lx, int ly, int lz) -> uint8_t& { return cls[((size_t)(ly + 1) * PADXZ + (lz + 1)) * PADXZ + (lx + 1)]; };
  for (int lz = -1; lz <= CS; lz++)
    for (int lx = -1; lx <= CS; lx++) {
      const ColumnInfo& c = cols[(size_t)(lz + 1) * PADXZ + (lx + 1)];
      int x = bx + lx, z = bz + lz;
      double amp = p_.overhangs * 11.0 * VPM * (0.25 + c.mountain * 1.5);
      for (int ly = -1; ly < CS + 9; ly++) {
        int y = by + ly;
        float d = c.height - (float)y;
        if (needOver && d > -ohMargin && d < ohMargin) d += (float)(latSample(gOver, x, y, z) * amp);
        uint8_t v = C_SKY;
        if (d > 0) {
          v = C_SOLID;
          if (anyCaves && y <= c.height - 7) {
            double depthBoost = std::min(1.0, (c.height - y) / (VPM * 40.0));
            double cheese = latSample(gA, x, y, z);
            bool carved = cheese > 0.62 - 0.12 * p_.caves * depthBoost;
            if (!carved) {
              double w = 0.055 * p_.caveSize * std::min(1.5, (double)p_.caves);
              double s1 = latSample(gB, x, y, z), s2 = latSample(gC, x, y, z);
              carved = (s1 < 0 ? -s1 : s1) < w && (s2 < 0 ? -s2 : s2) < w;
            }
            if (carved) v = C_CAVE;
          }
        }
        CL(lx, ly, lz) = v;
      }
    }

  const int lavaY = lavaY_;
  const int deepY = deepY_;
  const uint32_t seed32 = (uint32_t)p_.seed;
  auto deepMaterial = [&](const ColumnInfo& c, int x, int y, int z, int depth) { return this->deepMaterial(c, x, y, z, depth, true); };

  // fill
  for (int lz = 0; lz < CS; lz++)
    for (int lx = 0; lx < CS; lx++) {
      const ColumnInfo& c = cols[(size_t)(lz + 1) * PADXZ + (lx + 1)];
      int x = bx + lx, z = bz + lz;
      // steepness from neighbouring column heights
      float hx = cols[(size_t)(lz + 1) * PADXZ + lx + 2].height - cols[(size_t)(lz + 1) * PADXZ + lx].height;
      float hz = cols[(size_t)(lz + 2) * PADXZ + lx + 1].height - cols[(size_t)lz * PADXZ + lx + 1].height;
      float steep = std::sqrt(hx * hx + hz * hz) * 0.5f;
      int subDepth = 3 + (int)(hashf(x, 1, z, seed32) * 3);
      int depth = -1;
      uint8_t prev = CL(lx, CS + 8, lz);
      if (prev == C_SOLID) depth = std::max(0, (int)std::floor(c.height) - (by + CS + 8));
      for (int ly = CS + 7; ly >= 0; ly--) {
        uint8_t cur = CL(lx, ly, lz);
        int y = by + ly;
        if (cur == C_SOLID) {
          if (prev == C_SKY) depth = 0;
          else if (prev == C_CAVE) depth = 1000;
          else depth++;
        }
        prev = cur;
        if (ly >= CS) continue;
        uint32_t s;
        if (cur == C_SOLID) {
          if (depth == 0) s = topMaterial(c, x, y, z, steep);
          else if (depth <= subDepth && depth < 1000) s = subMaterial(c, y);
          else if (depth <= 8 && CL(lx, ly - 1, lz) != C_SOLID && !reg.state(subMaterial(c, y)).bonds)
            s = subMaterial(c, y);  // a cave just under a sand bank: sand down to its roof (no rock hangs in it)
          else s = deepMaterial(c, x, y, z, depth);
        } else if (cur == C_SKY) {
          s = y <= seaY_ ? ((y == seaY_ && c.temp < -0.5f) ? S.ice : S.water) : 0;
        } else {
          s = y < lavaY ? S.lava : 0;
        }
        out[cidx(lx, ly, lz)] = s;
      }
    }

  // decoration pass (slopes, vegetation, cave decor) on inner cells
  const float veg = p_.vegetation;
  for (int lz = 0; lz < CS; lz++)
    for (int lx = 0; lx < CS; lx++) {
      const ColumnInfo& c = cols[(size_t)(lz + 1) * PADXZ + (lx + 1)];
      int x = bx + lx, z = bz + lz;
      for (int ly = 0; ly < CS; ly++) {
        int y = by + ly;
        uint8_t cur = CL(lx, ly, lz), below = CL(lx, ly - 1, lz), above = CL(lx, ly + 1, lz);
        if (cur == C_SKY && below == C_SOLID && y > seaY_) {
          // ---- slope smoothing
          uint32_t base = ly > 0 ? out[cidx(lx, ly - 1, lz)] : topMaterial(c, x, y - 1, z, 0);
          const BlockState& bs = reg.state(base);
          bool placed = false;
          if (p_.smoothing > 0 && S.mWedge >= 0 && bs.n == 1 && hashf(x, y, z, seed32 + 3) < p_.smoothing) {
            bool up[4];
            const int cd[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            const int faces[4] = {0, 1, 4, 5};
            int cnt = 0;
            for (int k = 0; k < 4; k++) {
              int nx = lx + cd[k][0], nz = lz + cd[k][1];
              up[k] = CL(nx, ly, nz) == C_SOLID && CL(nx, ly + 1, nz) != C_SOLID;
              cnt += up[k];
            }
            const Layer& L = bs.l[0];
            int model = -1, rot = 0, rot2 = -1;
            if (cnt == 1) {
              for (int k = 0; k < 4; k++)
                if (up[k]) { model = S.mWedge; rot = orientationFrom(2, faces[k ^ 1]); }
            } else if (cnt == 2) {
              // two higher neighbours side by side: an inner corner, two slopes layered in one block
              for (int a = 0; a < 2 && model < 0; a++)
                for (int b = 2; b < 4 && model < 0; b++)
                  if (up[a] && up[b]) { model = S.mWedge; rot = orientationFrom(2, faces[a ^ 1]); rot2 = orientationFrom(2, faces[b ^ 1]); }
            } else if (cnt == 0 && S.mOuter >= 0) {
              const int dg[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
              for (int k = 0; k < 4 && model < 0; k++) {
                int nx = lx + dg[k][0], nz = lz + dg[k][1];
                if (CL(nx, ly, nz) == C_SOLID && CL(nx, ly + 1, nz) != C_SOLID) {
                  ivec3 want(dg[k][0], 0, dg[k][1]);
                  for (int r = 0; r < 4; r++) {
                    ivec3 d = rotateDir(r, ivec3(-1, 0, 0)) + rotateDir(r, ivec3(0, 0, -1));
                    if (d == want) { model = S.mOuter; rot = r; break; }
                  }
                }
              }
            }
            if (model >= 0) {
              uint8_t p[4] = {L.p[0], L.p[1], L.p[2], L.p[3]};
              uint32_t sl = reg.mixed(model, L.texA, L.texB, L.mix, p, rot);
              if (rot2 >= 0) {
                Layer two[2] = {reg.state(sl).l[0], reg.state(sl).l[0]};
                two[1].rot = (uint8_t)rot2;
                sl = reg.internLayers(two, 2);
              }
              out[cidx(lx, ly, lz)] = sl;
              placed = true;
            }
          }
          // ---- small vegetation
          if (!placed && veg > 0) {
            float h = hashf(x, y, z, seed32 + 11);
            int rot = (int)(hash3i(x, y, z, seed32 + 12) & 3);
            Biome b = c.biome;
            uint32_t s = 0;
            bool grassy = b == B_PLAINS || b == B_FOREST || b == B_BIRCH || b == B_BLOSSOM || b == B_SAVANNA || b == B_JUNGLE ||
                          b == B_SWAMP || b == B_TAIGA || b == B_MOUNTAINS;
            bool onSnow = bs.n == 1 && bs.l[0].texB == (uint16_t)S.tSnow;
            if (grassy && !onSnow) {
              float dens = b == B_JUNGLE ? 0.5f : b == B_PLAINS ? 0.38f : b == B_SAVANNA ? 0.3f : 0.22f;
              float flowers = b == B_PLAINS ? 0.035f : b == B_BLOSSOM ? 0.06f : 0.012f;
              if (h < flowers * veg && S.mFlower >= 0) {
                int fi = (int)((nSurf.n2(x / 45.0, z / 45.0) * 0.5 + 0.5) * 6) % 6;
                if (fi < 0) fi = 0;
                s = reg.simple(S.mFlower, S.tFlowers[fi], rot);
              } else if (h < (flowers + dens) * veg && S.mTuft >= 0) {
                s = reg.simple(S.mTuft, b == B_SAVANNA ? S.tPlantDry : S.tPlant, rot);
              } else if (h > 1 - 0.01f * veg && S.mPebbles >= 0) {
                s = reg.simple(S.mPebbles, S.tGravel, rot);
              } else if ((b == B_FOREST || b == B_SWAMP || b == B_TAIGA) && h > 1 - 0.025f * veg && S.mMushroom >= 0) {
                s = reg.simple(S.mMushroom, h > 1 - 0.012f ? S.tMushRed : S.tMushBrown, rot);
              } else if (b == B_JUNGLE && h > 1 - 0.06f * veg && S.mBush >= 0) {
                s = reg.simple(S.mBush, S.tLeavesJungle, rot);
              }
            } else if (b == B_DESERT || b == B_BADLANDS) {
              if (h < 0.006f * veg && S.mTuft >= 0) s = reg.simple(S.mTuft, S.tDeadBush, rot);
              else if (h > 1 - 0.008f * veg && S.mPebbles >= 0) s = reg.simple(S.mPebbles, S.tStone, rot);
            } else if (b == B_BEACH) {
              if (h < 0.01f * veg && S.mPebbles >= 0) s = reg.simple(S.mPebbles, S.tGravel, rot);
            } else if (b == B_SNOWY || onSnow) {
              if (h < 0.01f * veg && S.mPebbles >= 0) s = reg.simple(S.mPebbles, S.tStone, rot);
            }
            if (s) out[cidx(lx, ly, lz)] = s;
          }
        }
        // swamp / river edges: reeds next to water, lilies on water
        if (cur == C_SKY && y == seaY_ + 1 && below == C_SKY && veg > 0 && (c.biome == B_SWAMP || c.biome == B_RIVER)) {
          float h = hashf(x, y, z, seed32 + 21);
          if (h < 0.05f * veg && S.mCarpet >= 0) out[cidx(lx, ly, lz)] = reg.simple(S.mCarpet, S.tLily, (int)(hash3i(x, y, z, 5) & 3));
        }
        if (cur == C_SKY && below == C_SOLID && y == seaY_ + 1 && veg > 0 && S.mReed >= 0 && (c.biome == B_SWAMP || c.biome == B_RIVER || c.biome == B_BEACH)) {
          bool nearWater = false;
          for (int k = 0; k < 4; k++) {
            int nx = lx + (k == 0) - (k == 1), nz = lz + (k == 2) - (k == 3);
            if (CL(nx, ly - 1, nz) == C_SKY) nearWater = true;
          }
          if (nearWater && hashf(x, y, z, seed32 + 22) < 0.3f * veg) out[cidx(lx, ly, lz)] = reg.simple(S.mReed, S.tReed, (int)(hash3i(x, y, z, 6) & 3));
        }
        // seagrass
        if (cur == C_SKY && below == C_SOLID && y < seaY_ - 1 && veg > 0 && S.mTuft >= 0 && c.biome == B_OCEAN) {
          if (hashf(x, y, z, seed32 + 23) < 0.12f * veg) {
            Layer l2[2];
            l2[0].model = (uint16_t)S.mFull; l2[0].texA = l2[0].texB = (uint16_t)reg.textureId("water");
            l2[1].model = (uint16_t)S.mTuft; l2[1].texA = l2[1].texB = (uint16_t)S.tPlant;
            l2[1].rot = (uint8_t)(hash3i(x, y, z, 7) & 3);
            out[cidx(lx, ly, lz)] = reg.internLayers(l2, 2);
          }
        }
        // cave decorations
        if (cur == C_CAVE && y >= lavaY) {
          float h = hashf(x, y, z, seed32 + 31);
          // (only on rock in this chunk that holds them: a cone hanging from gravel would fall)
          auto holds = [&](int ny) { return ny >= 0 && ny < CS && out[cidx(lx, ny, lz)] && reg.state(out[cidx(lx, ny, lz)]).bonds; };
          if (above == C_SOLID && h < 0.03f && S.mCone >= 0) {
            if (holds(ly + 1)) out[cidx(lx, ly, lz)] = reg.simple(S.mCone, h < 0.012f ? S.tCalcite : S.tStone, orientationFrom(3, 4));
          } else if (below == C_SOLID) {
            if (h < 0.02f && S.mCone >= 0) { if (holds(ly - 1)) out[cidx(lx, ly, lz)] = reg.simple(S.mCone, S.tStone, (int)(hash3i(x, y, z, 8) & 3)); }
            else if (h > 0.996f - (y < deepY ? 0.006f : 0.0f) && S.mCrystal >= 0) out[cidx(lx, ly, lz)] = reg.simple(S.mCrystal, S.tCrystal, (int)(hash3i(x, y, z, 9) & 3));
            else if (h > 0.97f && S.mCarpet >= 0) out[cidx(lx, ly, lz)] = reg.simple(S.mCarpet, S.tMoss, 0);
          }
        }
      }
    }
  placeFeatures(cpos, out);
}

// ------------------------------------------------------------------ features (trees, boulders, logs)
namespace {
struct Writer {
  const WorldGen* g;
  Registry* reg;
  uint32_t* out;
  int bx, by, bz;
  static constexpr int sx = CS, sy = CS, sz = CS;  // the box written
  bool in(int x, int y, int z) const { return x >= bx && y >= by && z >= bz && x < bx + CS && y < by + CS && z < bz + CS; }
  uint32_t get(int x, int y, int z) const { return out[cidx(x - bx, y - by, z - bz)]; }
  bool replaceable(uint32_t s) const {
    if (s == 0) return true;
    const BlockState& b = reg->state(s);
    if (b.flags & SF_LIQUID) return false;
    if (!(b.flags & SF_COLLIDE)) return true;
    if (b.n != 1 || reg->model(b.l[0].model).volume >= 0.3f) return false;
    // small things (pebbles, carpets) give way; thin wood (another tree's root or branch) does not
    int m = b.l[0].model;
    const auto& S = g->S;
    return m != S.mPillar4 && m != S.mPillar8 && m != S.mPillar12 && m != S.mStub4 && m != S.mStub8 && m != S.mStub12;
  }
  void set(int x, int y, int z, uint32_t s, bool force = false) {
    if (!in(x, y, z)) return;
    uint32_t& c = out[cidx(x - bx, y - by, z - bz)];
    if (force || replaceable(c)) c = s;
  }
  // only into air/plants (for leaves so trunks are not overwritten)
  void soft(int x, int y, int z, uint32_t s) {
    if (!in(x, y, z)) return;
    uint32_t& c = out[cidx(x - bx, y - by, z - bz)];
    if (replaceable(c)) c = s;
  }
};
}  // namespace

void WorldGen::placeFeatures(ivec3 cpos, uint32_t* out) const {
  if (p_.structures > 0) placeStructures(cpos, out);
  if (p_.trees <= 0 && p_.vegetation <= 0) return;
  Writer W{this, reg_, out, cpos.x * CS, cpos.y * CS, cpos.z * CS};
  featuresT(W);
}

void WorldGen::coarseFeatures(CoarseVotes& v) const {
  if (p_.trees <= 0 && p_.vegetation <= 0) return;
  featuresT(v);
}

// Trees, boulders and logs, written voxel by voxel through W (a chunk, or the vote counter of coarse LOD voxels:
// the same code places the same trees in both)
template <class WR>
void WorldGen::featuresT(WR& W) const {
  Registry& reg = *reg_;
  const uint32_t seed32 = (uint32_t)p_.seed;
  const int CELL = 10, REACH = 22;
  int cx0 = floordiv(W.bx - REACH, CELL), cx1 = floordiv(W.bx + W.sx + REACH, CELL);
  int cz0 = floordiv(W.bz - REACH, CELL), cz1 = floordiv(W.bz + W.sz + REACH, CELL);
  int full = S.mFull;
  auto st = [&](int model, int tex, int rot = 0) { return reg.simple(model < 0 ? full : model, tex, rot); };
  const int pillarM[3] = {S.mPillar4, S.mPillar8, S.mPillar12};
  const int stubM[3] = {S.mStub4 >= 0 ? S.mStub4 : S.mPillar4, S.mStub8 >= 0 ? S.mStub8 : S.mPillar8, S.mStub12 >= 0 ? S.mStub12 : S.mPillar12};
  // a block of such wood already (another root or branch crossing, or a log): the two join in it
  auto isWood = [&](uint32_t cur) {
    const BlockState& bs = reg.state(cur);
    if (bs.n == 0) return false;
    if (bs.n == 1 && bs.l[0].model == full) {
      int t = bs.l[0].texA;
      return t == S.tBarkOak || t == S.tBarkBirch || t == S.tBarkPine || t == S.tBarkJungle || t == S.tBarkAcacia || t == S.tBarkPalm || t == S.tCactus;
    }
    for (int i = 0; i < bs.n; i++) {
      int m = bs.l[i].model;
      bool w = false;
      for (int k = 0; k < 3; k++) w |= m == pillarM[k] || m == stubM[k];
      if (!w) return false;
    }
    return true;
  };
  // a leaf in a cell: around thin wood already there (a branch inside the crown) the leaf grows in the same block,
  // so the leaves next to it hold on to it (the thin wood alone touches only the blocks along the branch)
  auto leafAt = [&](int x, int y, int z, uint32_t ls) {
    if (!W.in(x, y, z)) return;
    uint32_t cur = W.get(x, y, z);
    if (cur && isWood(cur)) {
      if (reg.state(cur).l[0].model == full) return;  // a log: the leaves beside it hold on to it as they are
      uint32_t m = reg.withLayer(cur, reg.state(ls).l[0]);
      if (m) W.set(x, y, z, m, true);
    } else W.soft(x, y, z, ls);
  };
  auto trunkCol = [&](int x, int y0, int z, int h, uint32_t s) {
    for (int y = y0; y < y0 + h; y++) W.set(x, y, z, s, false);
  };

  // Thin wood (branches, roots, bent trunks, cactus arms) as paths of blocks that each touch the next through a
  // face: a pillar where the path runs straight, an elbow of two stubs layered in one block where it turns (no
  // corner models needed). Thickness 0 = 4/16 of a voxel, 1 = 8/16, 2 = 12/16.
  auto faceOfDir = [](ivec3 d) { return d.x > 0 ? 0 : d.x < 0 ? 1 : d.y > 0 ? 2 : d.y < 0 ? 3 : d.z > 0 ? 4 : 5; };
  auto perp = [](int f) { return (f >> 1) == 1 ? 4 : 2; };
  auto pillarAlong = [&](int th, int tex, int f) { return st(pillarM[th], tex, orientationFrom(f, perp(f))); };
  // a stub from the middle of the block out to its face f
  auto stubLayer = [&](int th, int tex, int f) { return reg.state(st(stubM[th], tex, orientationFrom(f ^ 1, perp(f)))).l[0]; };
  // a block joining its neighbours through faces a and b (-1: none)
  auto joint = [&](int th, int tex, int a, int b) -> uint32_t {
    if (a < 0 && b < 0) return pillarAlong(th, tex, 2);
    if (a < 0 || b < 0 || a == b || a == (b ^ 1)) return pillarAlong(th, tex, a < 0 ? b : a);
    Layer two[2] = {stubLayer(th, tex, a), stubLayer(th, tex, b)};
    return reg.internLayers(two, 2);
  };
  // adds what a path through faces a and b needs to a wood block already there (another root or branch
  // crossing): a stub to each face it does not reach yet; a block with no room for more becomes whole wood
  auto joinInto = [&](uint32_t cur, int th, int tex, int a, int b) {
    uint32_t m = cur;
    int fs[2] = {a, b};
    for (int f : fs) {
      if (f < 0 || reg.state(m).contact[f]) continue;
      uint32_t n = reg.withLayer(m, stubLayer(th, tex, f));
      if (!n) return st(full, tex);
      m = n;
    }
    return m;
  };
  auto isCube = [&](const BlockState& bs) {
    for (int f = 0; f < 6; f++)
      if (bs.contact[f] != 0xFFFF) return false;
    return true;
  };
  // ground a root may grow through: a whole block that holds (not sand or gravel, not a slope)
  auto rootGround = [&](uint32_t cur) {
    if (!cur) return false;
    const BlockState& bs = reg.state(cur);
    return bs.bonds && !(bs.flags & SF_LIQUID) && isCube(bs);
  };
  // whether the matter at q still hangs on something with the cell 'gone' taken away: a small search over bonded
  // neighbours (in this chunk) that gives up (holds) once it has found a dozen blocks, or sand/water under it
  std::vector<ivec3> hwCells;
  auto heldWithout = [&](ivec3 q, ivec3 gone) {
    hwCells.assign(1, q);
    for (size_t k = 0; k < hwCells.size(); k++) {
      if (hwCells.size() > 12) return true;
      ivec3 p = hwCells[k];
      const BlockState& a = reg.state(W.get(p.x, p.y, p.z));
      for (int g2 = 0; g2 < 6; g2++) {
        ivec3 o = p + DIRS[g2];
        if (o == gone) continue;
        if (!W.in(o.x, o.y, o.z)) continue;  // not known here: not counted (the root rather passes this cell by)
        uint32_t os = W.get(o.x, o.y, o.z);
        if (!os) continue;
        const BlockState& b2 = reg.state(os);
        if (!bonded(a, b2, g2)) {
          if (g2 == 3 && ((b2.flags & SF_LIQUID) || (!b2.bonds && b2.colTop >= 16 && (b2.flags & SF_COLLIDE)))) return true;
          continue;
        }
        if (std::find(hwCells.begin(), hwCells.end(), o) == hwCells.end()) hwCells.push_back(o);
      }
    }
    return false;
  };
  // writes a path; prev0 is the face of its first block that touches what it grows from (-1: nothing).
  // intoGround (roots): only through solid ground, clearing small plants and carpets standing on it; a root
  // stops where the ground ends (a cave, sand, water) and its last block turns to hold on to the ground
  auto path = [&](const std::vector<ivec3>& cells, int prev0, int tex, auto thickAt, bool intoGround) {
    int lastI = -1;  // the last block this call wrote fresh (a root tip to tie to the ground if it stops)
    auto faceA = [&](size_t i) { return i == 0 ? prev0 : faceOfDir(cells[i - 1] - cells[i]); };
    auto tieTip = [&]() {
      if (lastI < 0) return;
      const ivec3& c = cells[lastI];
      int a = faceA(lastI);
      const int order[6] = {3, 0, 1, 4, 5, 2};
      for (int f : order) {
        if (f == a) continue;
        ivec3 q = c + DIRS[f];
        if (W.in(q.x, q.y, q.z) && rootGround(W.get(q.x, q.y, q.z))) {
          W.set(c.x, c.y, c.z, joint(thickAt(lastI), tex, a, f), true);
          return;
        }
      }
    };
    for (size_t i = 0; i < cells.size(); i++) {
      const ivec3& c = cells[i];
      if (!W.in(c.x, c.y, c.z)) { lastI = -1; continue; }
      int a = faceA(i);
      int b = i + 1 < cells.size() ? faceOfDir(cells[i + 1] - c) : -1;
      uint32_t s = joint(thickAt(i), tex, a, b);
      uint32_t cur = W.get(c.x, c.y, c.z);
      if (cur && isWood(cur)) {
        W.set(c.x, c.y, c.z, joinInto(cur, thickAt(i), tex, a, b), true);
        lastI = -1;
        continue;
      }
      if (intoGround) {
        if (!rootGround(cur)) { tieTip(); break; }
        // what hangs on this ground cell (a plant or a stone on top, a vine on its side, a cone under it) must
        // still hang on something: small things on top go; otherwise the root passes this cell by (the root
        // pieces on both sides touch that ground cell, which holds them)
        bool blocked = false;
        const BlockState& gs = reg.state(cur);
        const BlockState& rs = reg.state(s);
        for (int f = 0; f < 6 && !blocked; f++) {
          ivec3 q = c + DIRS[f];
          if (!W.in(q.x, q.y, q.z)) continue;
          if ((i > 0 && q == cells[i - 1]) || (i + 1 < cells.size() && q == cells[i + 1])) continue;
          uint32_t ns = W.get(q.x, q.y, q.z);
          if (!ns || isWood(ns)) continue;
          const BlockState& nb = reg.state(ns);
          if (!bonded(nb, gs, f ^ 1) || bonded(nb, rs, f ^ 1)) continue;
          if (f == 2 && W.replaceable(ns)) W.set(q.x, q.y, q.z, 0, true);  // a plant or a pebble on top: gone
          else if (!heldWithout(q, c)) blocked = true;
        }
        if (blocked) { lastI = -1; continue; }
        W.set(c.x, c.y, c.z, s, true);
        lastI = (int)i;
      } else W.set(c.x, c.y, c.z, s);  // not through another tree's leaves: they hold the branch on both sides
    }
  };
  // Compass directions in 16 steps of 22.5 degrees (a table: generation uses no sin/cos, so every device makes
  // the same trees)
  static const float kCos16[16] = {1.0f, 0.92388f, 0.70711f, 0.38268f, 0.0f, -0.38268f, -0.70711f, -0.92388f,
                                   -1.0f, -0.92388f, -0.70711f, -0.38268f, 0.0f, 0.38268f, 0.70711f, 0.92388f};
  auto cosK = [](int k) { return kCos16[((k % 16) + 16) % 16]; };
  auto sinK = [](int k) { return kCos16[(((k - 4) % 16) + 16) % 16]; };
  auto dirOf = [&](int k, float rise) { return normalize(vec3(cosK(k), rise, sinK(k))); };
  // n cells of a line from a (not included) along dir, bending down by droop * t^2; each block touches the one
  // before through a face (a step moves along one axis, toward where the line should be; the first one sideways,
  // out of a trunk rather than along it)
  auto lineCells = [&](std::vector<ivec3>& out, ivec3 a, vec3 dir, int n, float droop) {
    ivec3 c = a;
    int added = 0;
    for (int t = 1; added < n && t <= n * 2; t++) {
      const float fx = a.x + dir.x * t, fy = a.y + dir.y * t - droop * t * t, fz = a.z + dir.z * t;
      const ivec3 g((int)std::floor(fx + 0.5f), (int)std::floor(fy + 0.5f), (int)std::floor(fz + 0.5f));
      while (c != g && added < n) {
        const ivec3 dd = g - c;
        int ax = std::abs(dd.x), ay = std::abs(dd.y), az = std::abs(dd.z);
        if (added == 0 && (ax || az)) ay = -1;
        if (ax >= ay && ax >= az) c.x += dd.x > 0 ? 1 : -1;
        else if (az >= ay) c.z += dd.z > 0 ? 1 : -1;
        else c.y += dd.y > 0 ? 1 : -1;
        out.push_back(c);
        added++;
      }
    }
  };
  // A limb or twig of wood growing from the wood block 'from' (whose face 'fromFace' joins what it grows on),
  // along compass direction k, rising 'rise' per block out: thick (th0) for its first half, then thinner. The
  // block it grows from gets a stub out to it where it has none. Returns its tip and the tip's face back along it.
  struct Limb { ivec3 tip; int back; };
  std::vector<ivec3> limbCells;
  auto limb = [&](ivec3 from, int fromFace, int k, float rise, int len, int th0, int tex) -> Limb {
    limbCells.assign(1, from);
    lineCells(limbCells, from, dirOf(k, rise), len, 0.0f);
    const size_t n = limbCells.size();
    path(limbCells, fromFace, tex, [&](size_t i) { return i * 2 <= n ? th0 : std::max(0, th0 - 1); }, false);
    if (n < 2) return {from, fromFace};
    return {limbCells.back(), faceOfDir(limbCells[n - 2] - limbCells.back())};
  };
  // A leafy branch (a spray): from the wood tip o, a twig of leaves carries on along direction k, drooping, with
  // side shoots turning off it to alternate sides. Leaves grow along every twig: most to both sides of it, some on
  // top, a few under it, thinning toward the tip. Each leaf touches the twig block it grows from and each twig
  // block the one before, so the whole spray holds on to its branch (and the gaps between sprays stay open).
  struct Spray {
    float rise, droop;
    int len, shoots, turn;  // twig length, side shoots, how far they turn (compass steps)
    float shootLen;         // a shoot's length, of the twig's
    float side, up, down;   // how likely a leaf grows beside, above and under a twig block
  };
  // the leaves of a twig must hold on to the block it grows from: thin wood that had no room for a leaf in it
  // (where branches cross) gets a stub out to the twig instead, or becomes whole wood
  auto holdFrom = [&](ivec3 c, ivec3 next) {
    if (!W.in(c.x, c.y, c.z)) return;
    const uint32_t cur = W.get(c.x, c.y, c.z);
    if (!cur || !isWood(cur)) return;
    const int f = faceOfDir(next - c);
    const BlockState& bs = reg.state(cur);
    if (bs.contact[f]) return;
    W.set(c.x, c.y, c.z, joinInto(cur, 0, bs.l[0].texA, f, -1), true);
  };
  std::vector<ivec3> twig, shoot;
  auto spray = [&](ivec3 o, int k, const Spray& sh, uint32_t leaf, uint32_t cluster, uint32_t snow, std::vector<ivec3>* skel) {
    leafAt(o.x, o.y, o.z, leaf);
    auto leaves = [&](const std::vector<ivec3>& tw, ivec3 from, int kk) {
      const float ax = -sinK(kk), az = cosK(kk);  // across the twig
      for (size_t i = 0; i < tw.size(); i++) {
        const ivec3 c = tw[i];
        holdFrom(i ? tw[i - 1] : from, c);
        leafAt(c.x, c.y, c.z, leaf);
        if (skel) skel->push_back(c);
        const bool tip = i + 1 == tw.size();
        const float thin = 1.0f - 0.35f * (float)i / (float)tw.size();
        for (int f = 0; f < 6; f++) {
          float pr = f == 2 ? sh.up : f == 3 ? sh.down : sh.side * (0.3f + 0.7f * std::fabs(DIRS[f].x * ax + DIRS[f].z * az));
          pr *= thin;
          if (tip && f != 3) pr = std::max(pr, 0.5f);
          const ivec3 q = c + DIRS[f];
          const float h = hashf(q.x, q.y, q.z, seed32 + 303);
          if (h < pr) {
            holdFrom(c, q);
            leafAt(q.x, q.y, q.z, h < pr * 0.5f ? leaf : cluster);
          }
        }
        // snow on the twig (a carpet: a leaf grown there later takes its place)
        if (snow && W.in(c.x, c.y + 1, c.z) && W.get(c.x, c.y + 1, c.z) == 0 && hashf(c.x, c.y, c.z, seed32 + 55) < 0.7f)
          W.soft(c.x, c.y + 1, c.z, snow);
      }
    };
    twig.clear();
    lineCells(twig, o, dirOf(k, sh.rise), sh.len, sh.droop);
    leaves(twig, o, k);
    const std::vector<ivec3> main = twig;
    for (int sI = 0; sI < sh.shoots; sI++) {
      const size_t at = main.size() * (size_t)(sI + 1) / (size_t)(sh.shoots + 1);
      if (at >= main.size()) break;
      const int kk = k + ((sI & 1) ? sh.turn : -sh.turn);
      shoot.clear();
      lineCells(shoot, main[at], dirOf(kk, sh.rise), std::max(1, (int)(sh.len * sh.shootLen) - sI / 2), sh.droop);
      leaves(shoot, main[at], kk);
    }
  };

  // roots: branching paths that spread outward and downward through the soil, thinning with length
  auto roots = [&](Rng& r, int x, int y, int z, int tex, int count, int len, bool thick) {
    // around the compass, so turning by one step is turning by 45 degrees (never back)
    const int dirs[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
    std::vector<ivec3> cells;
    for (int k = 0; k < count; k++) {
      int d = (k * 3 + r.range(0, 2)) % 8;
      int rx = x, ry = y - 1, rz = z;
      int L = len / 2 + r.range(0, len / 2 + 1);
      cells.clear();
      int alt = k;
      for (int i = 0; i < L; i++) {
        cells.push_back(ivec3(rx, ry, rz));
        // move: first down out of the trunk's foot, then mostly outward near the trunk, mostly downward further away;
        // a diagonal one axis at a time
        float t = (float)i / (float)std::max(1, L);
        float down = i == 0 ? 1.0f : 0.25f + t * 0.5f;
        if (r.nextf() < down) ry--;
        else {
          int ddx = dirs[d][0], ddz = dirs[d][1];
          if (ddx && ddz) { if ((alt++) & 1) rx += ddx; else rz += ddz; }
          else { rx += ddx; rz += ddz; }
          if (r.nextf() < 0.25f) d = (d + (r.nextf() < 0.5f ? 1 : 7)) % 8;
        }
      }
      // a root stays in the chunk of its first block: whether it can grow on depends on the ground it meets,
      // which only that chunk knows, so no other chunk carries on a root that chunk stopped
      ivec3 k0(floordiv(cells[0].x, CS), floordiv(cells[0].y, CS), floordiv(cells[0].z, CS));
      for (size_t i = 1; i < cells.size(); i++)
        if (ivec3(floordiv(cells[i].x, CS), floordiv(cells[i].y, CS), floordiv(cells[i].z, CS)) != k0) { cells.resize(i); break; }
      int n = (int)cells.size();
      path(cells, 2, tex, [&](size_t i) { float t = (float)i / (float)std::max(1, n); return (thick && t < 0.3f) ? 2 : t < 0.6f ? 1 : 0; }, true);
    }
  };

  for (int gz = cz0; gz <= cz1; gz++)
    for (int gx = cx0; gx <= cx1; gx++) {
      uint32_t h0 = hash3i(gx, 0, gz, seed32 + 1000);
      Rng r(h0);
      int x = gx * CELL + 2 + (int)(r.nextu() % (CELL - 4));
      int z = gz * CELL + 2 + (int)(r.nextu() % (CELL - 4));
      ColumnInfo c = column(x, z);
      int hEst = (int)std::floor(c.height);
      if (hEst <= seaY_) continue;
      if (hEst + 110 < W.by || hEst - 40 > W.by + W.sy) continue;
      if (p_.structures > 0 && nearStructure(x, z, 9)) continue;
      float roll = r.nextf();
      Biome b = c.biome;
      float dens = 0;
      int kind = 0;  // 1 oak 2 birch 3 pine 4 jungle 5 acacia 6 blossom 7 palm 8 cactus 9 boulder 10 log
      switch (b) {
        case B_FOREST: dens = 0.55f; kind = roll < 0.2f ? 2 : 1; break;
        case B_BIRCH: dens = 0.5f; kind = 2; break;
        case B_PLAINS: dens = 0.035f; kind = 1; break;
        case B_BLOSSOM: dens = 0.3f; kind = 6; break;
        case B_TAIGA: dens = 0.55f; kind = 3; break;
        case B_SNOWY: dens = 0.07f; kind = 3; break;
        case B_JUNGLE: dens = 0.6f; kind = roll < 0.35f ? 4 : 1; break;
        case B_SAVANNA: dens = 0.07f; kind = 5; break;
        case B_SWAMP: dens = 0.18f; kind = 1; break;
        case B_DESERT: dens = 0.05f; kind = 8; break;
        case B_BEACH: dens = 0.05f; kind = 7; break;
        case B_MOUNTAINS: dens = 0.12f; kind = 3; break;
        default: break;
      }
      float rollB = r.nextf();
      bool tree = rollB < dens * p_.trees;
      if (!tree) {
        // boulders & fallen logs
        float rb = r.nextf();
        if ((b == B_PLAINS || b == B_TAIGA || b == B_MOUNTAINS || b == B_SNOWY) && rb < 0.06f * p_.vegetation) kind = 9;
        else if ((b == B_FOREST || b == B_TAIGA || b == B_BIRCH || b == B_JUNGLE) && rb < 0.08f * p_.vegetation) kind = 10;
        else continue;
      }
      int y = surfaceY(x, z) + 1;
      if (y <= seaY_ + 1 && kind != 9) continue;
      if (cave(x, y - 1, z, c.height)) continue;
      int maxH = kind == 4 ? 105 : 60;
      if (y + maxH < W.by || y - 12 > W.by + W.sy) continue;

      switch (kind) {
        case 1: case 6: {  // oak / blossom
          int tex = S.tBarkOak;
          int leafTex = kind == 6 ? S.tBlossom : (b == B_JUNGLE ? S.tLeavesJungle : S.tLeaves);
          bool big = kind == 1 && r.nextf() < 0.45f;
          int th = (kind == 6 ? 9 : 11) + r.range(0, 8) + (big ? 6 : 0);
          uint32_t log = st(full, tex);
          if (big) { for (int dx = 0; dx < 2; dx++) for (int dz = 0; dz < 2; dz++) trunkCol(x + dx, y, z + dz, th / 2, log); trunkCol(x, y + th / 2, z, th - th / 2, log); }
          else trunkCol(x, y, z, th, log);
          // root flare: slopes leaning on the trunk
          if (S.mWedge >= 0) {
            const int rd[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            const int f[4] = {0, 1, 4, 5};
            for (int k = 0; k < 4; k++) {
              int ox = x + rd[k][0] + (big && rd[k][0] > 0 ? 1 : 0), oz = z + rd[k][1] + (big && rd[k][1] > 0 ? 1 : 0);
              if (r.nextf() < 0.7f) W.set(ox, y, oz, st(S.mWedge, tex, orientationFrom(2, f[k])));
            }
          }
          roots(r, x, y, z, tex, big ? 8 : 5, big ? 16 : 11, big);
          // the crown: limbs from the upper trunk, each forking into twigs that end in leafy branches; a few more
          // twigs reach up from the trunk's top
          const uint32_t leaf = st(full, leafTex), cluster = S.mLeafCluster >= 0 ? st(S.mLeafCluster, leafTex) : leaf;
          std::vector<ivec3> skel;
          Spray sp{0.12f, 0.05f, 4, 2, 3, 0.6f, 0.8f, 0.55f, 0.1f};
          const int nb = 4 + r.range(0, 3) + (big ? 2 : 0), k0 = r.range(0, 16);
          for (int i = 0; i < nb; i++) {
            // low limbs reach far and nearly level, high ones are short and steep: a rounded crown
            const int k = k0 + i * 16 / nb + r.range(-1, 2);
            const int hy = y + th / 2 + (th / 2) * i / nb + r.range(0, 2);
            const float up = (float)i / (float)nb;
            const int len = 3 + r.range(0, 3) + (int)((1.0f - up) * 3.0f) + (big ? 3 : 0);
            const Limb L = limb(ivec3(x, std::min(hy, y + th - 2), z), 3, k, 0.3f + 0.8f * up + 0.3f * r.nextf(), len, 1, tex);
            // a leafy branch off the side of the limb, halfway out
            if (limbCells.size() > 3) {
              const int ks = k + ((i & 1) ? 4 : -4);
              Spray side = sp;
              side.len = 2 + r.range(0, 2);
              side.shoots = 1;
              spray(limbCells[limbCells.size() / 2], ks, side, leaf, cluster, 0, &skel);
            }
            const int nf = 2 + r.range(0, 2);
            for (int j = 0; j < nf; j++) {
              const int kf = k + (j == 0 ? -2 : j == 1 ? 2 : 0);
              const Limb F = limb(L.tip, L.back, kf, 0.3f + 0.4f * r.nextf(), 2 + r.range(0, 3), 0, tex);
              sp.len = 3 + r.range(0, 3) + (big ? 1 : 0);
              spray(F.tip, kf, sp, leaf, cluster, 0, &skel);
            }
          }
          const int nt = 2 + r.range(0, 2);
          for (int j = 0; j < nt; j++) {
            const int kt = k0 + 3 + j * 16 / nt;
            const Limb T = limb(ivec3(x, y + th - 1, z), 3, kt, 1.6f, 3 + r.range(0, 2), 0, tex);
            Spray up = sp;
            up.rise = 0.5f;
            up.len = 3 + r.range(0, 2);
            spray(T.tip, kt, up, leaf, cluster, 0, &skel);
          }
          if (b == B_SWAMP && S.mCurtain >= 0 && !skel.empty()) {
            // hanging vines: straight down from under the leafy twigs; leaves in the way hold the rest of it, and a
            // branch in the way carries it on through the same block (each block decides on its own, so a vine
            // across two chunks comes out the same in both)
            for (int i = 0; i < 10; i++) {
              const ivec3 tv = skel[(size_t)r.range(0, (int)skel.size())];
              const int len = 3 + r.range(0, 8);
              uint32_t vine = st(S.mCurtain, S.tVine, (hash3i(tv.x, 0, tv.z, seed32 + 77) & 1) ? orientationFrom(2, 4) : orientationFrom(2, 0));
              for (int k = 1; k <= len; k++) {
                const int vy = tv.y - k;
                if (!W.in(tv.x, vy, tv.z)) continue;
                uint32_t cur = W.get(tv.x, vy, tv.z);
                if (cur && isWood(cur) && reg.state(cur).l[0].model != full) {
                  uint32_t m = reg.withLayer(cur, reg.state(vine).l[0]);
                  if (m) W.set(tv.x, vy, tv.z, m, true);
                } else W.soft(tv.x, vy, tv.z, vine);
              }
            }
          }
          break;
        }
        case 2: {  // birch
          int th = 15 + r.range(0, 9);
          uint32_t log = st(S.mPillar12, S.tBarkBirch);
          trunkCol(x, y, z, th, log);
          roots(r, x, y, z, S.tBarkBirch, 4, 9, false);
          // a narrow crown: short twigs rise steeply from the upper trunk all around, and their leafy branches hang
          const uint32_t leaf = st(full, S.tLeavesBirch), cluster = S.mLeafCluster >= 0 ? st(S.mLeafCluster, S.tLeavesBirch) : leaf;
          const Spray sp{-0.1f, 0.12f, 3, 1, 4, 0.7f, 0.8f, 0.45f, 0.15f};
          int k = r.range(0, 16);
          for (int hy = y + th * 2 / 5; hy < y + th - 1; hy += 2 + r.range(0, 2)) {
            k += 5 + r.range(0, 3);
            const Limb T = limb(ivec3(x, hy, z), 3, k, 1.2f, 1 + r.range(0, 3), 0, S.tBarkBirch);
            Spray s2 = sp;
            s2.len = 2 + r.range(0, 2);
            spray(T.tip, k, s2, leaf, cluster, 0, nullptr);
          }
          Spray topS = sp;
          topS.rise = 2.5f;
          spray(ivec3(x, y + th - 1, z), k + 8, topS, leaf, cluster, 0, nullptr);
          break;
        }
        case 3: {  // pine / spruce
          int th = 18 + r.range(0, 14);
          bool thick = th > 26;
          int startY = 5 + r.range(0, 3);
          // a thin trunk below the branches, a full one inside them (the needles hold on to it)
          trunkCol(x, y, z, startY, st(thick ? full : S.mPillar12, S.tBarkPine));
          trunkCol(x, y + startY, z, th - startY, st(full, S.tBarkPine));
          roots(r, x, y, z, S.tBarkPine, thick ? 6 : 4, thick ? 13 : 9, thick);
          const uint32_t leaf = st(full, S.tLeavesPine), cl = S.mLeafCluster >= 0 ? st(S.mLeafCluster, S.tLeavesPine) : leaf;
          const bool snowy = b == B_SNOWY || c.temp < -0.45f;
          const uint32_t snowCap = snowy && S.mCarpet >= 0 ? st(S.mCarpet, S.tSnow) : 0;
          // whorls of needle-covered branches straight out from the trunk, longest at the bottom, each with short
          // shoots to both sides (a fishbone); the trunk shows between the whorls
          Spray sp{-0.05f, 0.03f, 4, 2, 4, 0.45f, 0.75f, 0.3f, 0.15f};
          int k = r.range(0, 16);
          const float R = thick ? 6.5f : 5.0f;
          for (int wy = startY; wy < th; wy += (wy - startY) * 2 < th - startY ? 3 : 2) {
            const float t = (float)(wy - startY) / (float)(th - startY);
            const int len = (int)((1.0f - t) * R + 1.2f + r.nextf());
            const int nw = len > 3 ? 5 : 4;
            k += 5;
            for (int j = 0; j < nw; j++) {
              sp.len = len;
              sp.shoots = len / 3;
              spray(ivec3(x, y + wy, z), k + j * 16 / nw + r.range(0, 2), sp, leaf, cl, snowCap, nullptr);
            }
          }
          // the leader: needles up the top of the trunk and past it
          for (int dy = th; dy < th + 2; dy++) leafAt(x, y + dy, z, leaf);
          if (snowCap) W.soft(x, y + th + 2, z, snowCap);
          break;
        }
        case 4: {  // jungle giant
          int th = 30 + r.range(0, 25);
          uint32_t log = st(full, S.tBarkJungle);
          for (int dx = 0; dx < 2; dx++) for (int dz = 0; dz < 2; dz++) trunkCol(x + dx, y, z + dz, th, log);
          // buttress roots above ground (posts leaning on the trunk) + deep roots below
          {
            const int bd[4][2] = {{-1, 0}, {2, 0}, {0, -1}, {0, 2}};
            const int toTrunk[4] = {0, 1, 4, 5};
            for (int k = 0; k < 4; k++)
              for (int h = 0; h < 3; h++) {
                Layer two[2] = {reg.state(st(S.mPillar8, S.tBarkJungle)).l[0], stubLayer(1, S.tBarkJungle, toTrunk[k])};
                W.set(x + bd[k][0], y + h, z + bd[k][1], reg.internLayers(two, 2));
              }
          }
          roots(r, x, y, z, S.tBarkJungle, 10, 18, true);
          // a wide, flat crown high up: long limbs fork into twigs with broad leafy branches
          {
            const uint32_t leaf = st(full, S.tLeavesJungle), cluster = S.mLeafCluster >= 0 ? st(S.mLeafCluster, S.tLeavesJungle) : leaf;
            Spray sp{0.05f, 0.04f, 5, 2, 3, 0.6f, 0.85f, 0.55f, 0.1f};
            const int nb = 5 + r.range(0, 3), k0 = r.range(0, 16);
            for (int i = 0; i < nb; i++) {
              const int k = k0 + i * 16 / nb + r.range(-1, 2);
              // from the side of the 2 x 2 trunk it faces
              const ivec3 from(x + (cosK(k) > 0.3f ? 1 : 0), y + th * 3 / 4 + (th / 4) * i / nb, z + (sinK(k) > 0.3f ? 1 : 0));
              const Limb L = limb(ivec3(from.x, std::min(from.y, y + th - 2), from.z), 3, k, 0.35f + 0.3f * r.nextf(), 5 + r.range(0, 5), 1, S.tBarkJungle);
              for (int j = 0; j < 3; j++) {
                const int kf = k + (j == 0 ? -3 : j == 1 ? 3 : 0);
                const Limb F = limb(L.tip, L.back, kf, 0.3f, 2 + r.range(0, 3), 0, S.tBarkJungle);
                sp.len = 4 + r.range(0, 3);
                spray(F.tip, kf, sp, leaf, cluster, 0, nullptr);
              }
            }
            for (int j = 0; j < 4; j++) {
              const int kt = k0 + 2 + j * 4;
              const Limb T = limb(ivec3(x + (cosK(kt) > 0.3f ? 1 : 0), y + th - 1, z + (sinK(kt) > 0.3f ? 1 : 0)), 3, kt, 1.0f, 3 + r.range(0, 2), 0, S.tBarkJungle);
              Spray up = sp;
              up.rise = 0.3f;
              up.len = 4 + r.range(0, 2);
              spray(T.tip, kt, up, leaf, cluster, 0, nullptr);
            }
          }
          if (S.mPlate >= 0)
            for (int i = 0; i < 14; i++) {
              int side = r.range(0, 4);
              int vx = x + (side == 0 ? 2 : side == 1 ? -1 : r.range(0, 2)), vz = z + (side == 2 ? 2 : side == 3 ? -1 : r.range(0, 2));
              int vy = y + r.range(4, th);
              int len = 3 + r.range(0, 10);
              int face = side == 0 ? 0 : side == 1 ? 1 : side == 2 ? 4 : 5;
              // each piece lies flat against the trunk (not hanging from the one above)
              for (int k = 0; k < len && vy - k >= y; k++) W.soft(vx, vy - k, vz, st(S.mPlate, S.tVine, orientationFrom(face, 2)));
            }
          break;
        }
        case 5: {  // acacia
          int th = 8 + r.range(0, 4);
          uint32_t log = st(S.mPillar12, S.tBarkAcacia);
          trunkCol(x, y, z, th, log);
          roots(r, x, y, z, S.tBarkAcacia, 5, 12, false);
          const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
          int d = r.range(0, 4);
          // the trunk bends over: out, up, out, up... from its top block
          std::vector<ivec3> cells{ivec3(x, y + th - 1, z)};
          int lx = x, ly = y + th - 1, lz = z;
          for (int i = 0; i < 5; i++) {
            lx += dirs[d][0]; lz += dirs[d][1];
            cells.push_back(ivec3(lx, ly, lz));
            ly++;
            cells.push_back(ivec3(lx, ly, lz));
          }
          if (W.in(x, y + th - 1, z)) W.set(x, y + th - 1, z, 0, true);  // the bend replaces the trunk's top block
          path(cells, 3, S.tBarkAcacia, [](size_t) { return 2; }, false);
          // a flat umbrella: twigs spread out level from the top of the bend, their leafy branches flat and wide
          {
            const uint32_t leaf = st(full, S.tLeavesAcacia), cluster = S.mLeafCluster >= 0 ? st(S.mLeafCluster, S.tLeavesAcacia) : leaf;
            Spray sp{0.0f, 0.0f, 4, 2, 3, 0.7f, 0.9f, 0.25f, 0.05f};
            const int nb = 5 + r.range(0, 2), k0 = r.range(0, 16);
            for (int i = 0; i < nb; i++) {
              const int k = k0 + i * 16 / nb;
              const Limb T = limb(ivec3(lx, ly, lz), 3, k, 0.25f, 2 + r.range(0, 3), 1, S.tBarkAcacia);
              sp.len = 3 + r.range(0, 3);
              spray(T.tip, k, sp, leaf, cluster, 0, nullptr);
            }
          }
          break;
        }
        case 7: {  // palm
          int th = 14 + r.range(0, 8);
          const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
          int d = r.range(0, 4);
          int px = x, pz = z;
          roots(r, x, y, z, S.tBarkPalm, 6, 6, false);
          // the trunk leans: every few blocks it steps sideways through an elbow
          std::vector<ivec3> cells;
          for (int i = 0; i < th; i++) {
            if (i > th / 3 && (i % 4) == 0) {
              px += dirs[d][0]; pz += dirs[d][1];
              cells.push_back(ivec3(px, y + i - 1, pz));
            }
            cells.push_back(ivec3(px, y + i, pz));
          }
          {
            // the crown sits on its top: the last block points up into it
            std::vector<ivec3> tc = cells;
            tc.push_back(ivec3(px, y + th, pz));
            for (size_t i = 0; i + 1 < tc.size(); i++) {
              const ivec3& cc = tc[i];
              if (!W.in(cc.x, cc.y, cc.z)) continue;
              int a = i == 0 ? 3 : faceOfDir(tc[i - 1] - cc), bb = faceOfDir(tc[i + 1] - cc);
              W.set(cc.x, cc.y, cc.z, joint(1, S.tBarkPalm, a, bb));
            }
          }
          int ty = y + th;
          uint32_t crown = st(full, S.tPalmLeaf);
          W.set(px, ty, pz, crown);
          // fronds: half blocks (slabs) running out from the crown and drooping half a block at a time; where one
          // drops a level, the block above or below gets the other half too, so each half touches the next
          int slabM = S.mSlab >= 0 ? S.mSlab : full;
          uint32_t lower = st(slabM, S.tPalmLeaf), upper = st(slabM, S.tPalmLeaf, orientationFrom(3, 4));
          auto half = [&](int hx, int h, int hz) {  // h: half levels (2y = the lower half of block y)
            int hy = floordiv(h, 2);
            if (!W.in(hx, hy, hz)) return;
            uint32_t cur = W.get(hx, hy, hz), want = (h & 1) ? upper : lower;
            if (cur == want || cur == crown) return;
            if ((cur == lower && want == upper) || (cur == upper && want == lower)) W.set(hx, hy, hz, crown, true);
            else W.soft(hx, hy, hz, want);
          };
          const int fd[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
          for (int k = 0; k < 8; k++) {
            int sx = fd[k][0], sz = fd[k][1];
            bool diag = sx && sz;
            int len = 4 + r.range(0, 3);
            int n = diag ? len + len / 2 : len;
            int fx = px, fz = pz, h = 2 * ty;
            for (int i = 1; i <= n; i++) {
              int ox = fx, oz = fz, oh = h;
              if (diag) { if (i & 1) fx += sx; else fz += sz; }
              else { fx += sx; fz += sz; }
              if (i > n / 3) h--;
              // bridge a drop where the frond leaves: an upper half gets the lower half under it, a lower half the
              // upper half of the block below
              if (h != oh) half(ox, oh - 1, oz);
              half(fx, h, fz);
            }
          }
          break;
        }
        case 8: {  // cactus
          int th = 5 + r.range(0, 7);
          uint32_t seg = st(S.mPillar12, S.tCactus);
          trunkCol(x, y, z, th, seg);
          roots(r, x, y, z, S.tCactus, 3, 5, false);
          int arms = r.range(0, 3);
          const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
          for (int a = 0; a < arms; a++) {
            int d = r.range(0, 4), ay = y + 2 + r.range(0, std::max(1, th - 3));
            int face = d == 0 ? 0 : d == 1 ? 1 : d == 2 ? 4 : 5;
            int len = 2 + r.range(0, 3);
            // the trunk block gets a stub out toward the arm
            if (W.in(x, ay, z) && ay < y + th) {
              uint32_t cur = W.get(x, ay, z);
              if (cur) {
                uint32_t with = reg.withLayer(cur, stubLayer(1, S.tCactus, face));
                if (with) W.set(x, ay, z, with, true);
              }
            }
            std::vector<ivec3> cells{ivec3(x + dirs[d][0], ay, z + dirs[d][1])};
            for (int k = 0; k < len; k++) cells.push_back(ivec3(x + dirs[d][0] * 2, ay + k, z + dirs[d][1] * 2));
            path(cells, face ^ 1, S.tCactus, [](size_t) { return 1; }, false);
          }
          break;
        }
        case 9: {  // boulder
          float rad = 1.5f + r.nextf() * 2.5f;
          int ir = (int)std::ceil(rad);
          uint32_t rock = S.mossStone, inner = S.stone;
          if (b == B_SNOWY || b == B_MOUNTAINS) rock = S.stoneVar[0];
          for (int dy = -ir; dy <= ir; dy++)
            for (int dz = -ir; dz <= ir; dz++)
              for (int dx = -ir; dx <= ir; dx++) {
                float d = std::sqrt((float)(dx * dx + dy * dy * 1.4f + dz * dz));
                if (d > rad) continue;
                W.set(x + dx, y + dy - 1, z + dz, d > rad - 1.2f ? rock : inner, true);
              }
          break;
        }
        case 10: {  // fallen log: round, lying on the ground
          int len = 5 + r.range(0, 6);
          int d = r.range(0, 2);
          int face = d == 0 ? 0 : 4;
          int tex = b == B_BIRCH ? S.tBarkBirch : b == B_TAIGA ? S.tBarkPine : S.tBarkOak;
          uint32_t log = st(S.mCylinder >= 0 ? S.mCylinder : full, tex, orientationFrom(face, 2));
          uint32_t moss = S.mCarpet >= 0 ? st(S.mCarpet, S.tMoss) : 0;
          for (int i = 0; i < len; i++) {
            int lx = x + (d == 0 ? i : 0), lz = z + (d == 1 ? i : 0);
            W.set(lx, y, lz, log);
            if (moss && hashf(lx, y, lz, 9) < 0.4f) W.soft(lx, y + 1, lz, moss);
          }
          break;
        }
        default: break;
      }
    }
}

// ------------------------------------------------------------------ previews / LOD colours
uint32_t WorldGen::biomeSurfaceColor(Biome b, float heightVox) const {
  float h = heightVox / VPM - p_.seaLevel;
  if (h > p_.snowLine) return 0xfff2f4f6;
  switch (b) {
    case B_OCEAN: return 0xffc28a3b;
    case B_DEEP_OCEAN: return 0xffa0662a;
    case B_BEACH: return 0xff8fd4e6;
    case B_PLAINS: return 0xff45ae6c;
    case B_FOREST: return 0xff2d8a3f;
    case B_BIRCH: return 0xff47a05a;
    case B_BLOSSOM: return 0xffb9a3ef;
    case B_TAIGA: return 0xff4c7a3a;
    case B_SNOWY: return 0xffeeeeee;
    case B_DESERT: return 0xff86cde8;
    case B_BADLANDS: return 0xff3a6fc8;
    case B_SAVANNA: return 0xff4aa7b0;
    case B_JUNGLE: return 0xff1f9a3a;
    case B_SWAMP: return 0xff48705a;
    case B_MOUNTAINS: return 0xff828a8c;
    case B_PEAKS: return 0xffe8e8e8;
    case B_RIVER: return 0xffd89a4a;
    default: return 0xff808080;
  }
}

uint32_t WorldGen::previewColor(int x, int z, const ColumnInfo& c) const {
  uint32_t col;
  if (c.height <= seaY_) {
    float depth = (seaY_ - c.height) / VPM;
    float t = std::min(1.0f, depth / 40.0f);
    int r = (int)(60 - 40 * t), g = (int)(120 - 60 * t), b = (int)(210 - 70 * t);
    if (c.temp < -0.5f) { r = 200; g = 220; b = 240; }
    col = 0xff000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
    return col;
  }
  col = biomeSurfaceColor(c.biome, c.height);
  // hill shading
  ColumnInfo cx = column(x + 6, z);
  float slope = (cx.height - c.height) / 6.0f;
  float shade = clampf(1.0f - slope * 0.6f, 0.55f, 1.35f);
  shade *= 0.85f + 0.15f * clampf((c.height / VPM - p_.seaLevel) / 120.0f, 0, 1);
  int r = std::min(255, (int)((col & 255) * shade)), g = std::min(255, (int)(((col >> 8) & 255) * shade)),
      b = std::min(255, (int)(((col >> 16) & 255) * shade));
  return 0xff000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

uint32_t WorldGen::sliceColor(int x, int y, int z) const {
  ColumnInfo c = column(x, z);
  float d = c.height - (float)y + overhang(x, y, z, c);
  if (d <= 0) {
    if (y <= seaY_) return 0xffd08040;
    return 0xffe0c890;  // sky
  }
  if (cave(x, y, z, c.height)) return y < (int)((p_.seaLevel - 125) * VPM) ? 0xff2060f0 : 0xff202020;
  if (d < 2) return biomeSurfaceColor(c.biome, c.height);
  if (d < 8 && c.biome != B_PEAKS) return c.biome == B_DESERT || c.biome == B_BEACH ? 0xff86cde8 : 0xff2d5a86;
  if (p_.ores > 0) {
    double o = nOre.n3(x / (VPM * 3.5), y / (VPM * 3.5), z / (VPM * 3.5));
    if (o > 0.72 - 0.06 * std::min(2.0, (double)p_.ores)) return 0xff30c0e0;
  }
  return y < (int)((p_.seaLevel - 55) * VPM) ? 0xff4a4a50 : 0xff808080;
}
