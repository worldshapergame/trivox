#pragma once
// Content registry: textures (with material behaviour), models (shapes), block states and
// render materials (texture A/B + mixing). Block states are interned and immutable, so worker
// threads can read them without locks.
#include <vector>
#include <string>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <array>
#include <memory>
#include "core/math.h"

constexpr int TEX_SIZE = 16;  // texels per voxel edge (pixel-art resolution of procedural textures)

enum class AlphaMode : uint8_t { Opaque = 0, Cutout = 1, Translucent = 2 };
enum class Physics : uint8_t { None = 0, Powder, Liquid, Gas, Fire };
enum class Anim : uint8_t { None = 0, Flow = 1, Flicker = 2, Pulse = 3 };

// Procedural texture patterns, evaluated on the GPU from 3D world-space texel coordinates, so
// textures never repeat or tile. Must match the switch in the world shader (gfx/shaders.cpp).
enum TexPattern : uint8_t {
  PAT_SOLID = 0, PAT_NOISE, PAT_STONE, PAT_SPECKLE, PAT_STRATA, PAT_DIRT, PAT_GRASS, PAT_SAND, PAT_GRAVEL,
  PAT_PLANKS, PAT_BARK, PAT_RINGS, PAT_LEAVES, PAT_BRICKS, PAT_COBBLE, PAT_TILES, PAT_METAL, PAT_GLASS,
  PAT_ORE, PAT_LAMP, PAT_CRYSTAL, PAT_WATER, PAT_LAVA, PAT_FIRE, PAT_SMOKE, PAT_FABRIC, PAT_ICE, PAT_MARBLE,
  PAT_MOSS, PAT_PLANT, PAT_FLOWER, PAT_IMAGE, PAT_COUNT
};
extern const char* kPatternNames[PAT_COUNT];

struct TextureDef {
  std::string name;
  uint8_t pattern = PAT_NOISE;
  uint32_t colors[4] = {0xff808080, 0xff707070, 0xff909090, 0xff606060};  // RGBA, r in low byte
  uint8_t params[4] = {128, 128, 128, 128};  // pattern specific (scale, contrast, ...)
  int imageLayer = -1;                       // PAT_IMAGE: layer in the mod image array
  AlphaMode alpha = AlphaMode::Opaque;
  Physics physics = Physics::None;
  Anim anim = Anim::None;
  // Light: a glowing face shows its own colours times `glow`, so the light it gives is its average colour
  // (albedo) times glow. Mods set glow as `emission = 6`; an old style colour {r, g, b} only sets the strength.
  float glow = 0;
  vec3 emitLegacy{0, 0, 0};      // `emission = {r, g, b}` from a mod (converted to glow)
  vec3 emission{0, 0, 0};        // light given (linear, = albedo * glow, computed)
  vec3 albedo{0.5f, 0.5f, 0.5f}; // average linear colour of the face as drawn (measured by the renderer)
  float opacity = 1;             // average opacity as drawn (translucent textures; measured by the renderer)
  float flammability = 0;        // 0..1 chance per fire tick to ignite
  float density = 1;             // powders/liquids sink through lighter ones
  float decay = 0;               // gases: chance per tick to vanish
  int speed = 1;                 // liquids: ticks between moves (lava slower)
  int category = 0;              // creative list grouping
  bool hidden = false;           // not shown in creative menu
  std::string burnsInto;         // texture name left behind when burnt (default: nothing)
};

struct ModelBox { float a[3], b[3]; };  // 0..16 units
struct ModelPoly {                       // convex polygon (3 or 4 verts) in 0..16 units
  int n = 4;
  vec3 v[4];
  vec3 normal;
};
enum class PlaceRule : uint8_t { None = 0, Upright, Attach, Random4 };

struct ModelDef {
  std::string name;
  std::vector<ModelBox> boxes;
  std::vector<ModelPoly> polys;   // sloped / diagonal faces
  std::vector<ModelBox> collision;// explicit (mod given) or derived from the exact model shape (0..16)
  std::vector<ModelBox> solid;    // the model's exact solid (boxes + polygon volume on the 1/16 grid)
  std::vector<ModelBox> rotCollision[24];  // collision boxes per orientation (min/max sorted, 0..16)
  PlaceRule rule = PlaceRule::Upright;
  bool flip = false;              // upright models flip upside down when placed on ceilings / upper half
  bool collide = true;
  bool full = false;              // exactly one 0..16 box and no polys
  int category = 0;
  bool hidden = false;
  float volume = 0;               // fraction of the cell filled (0..1)
};

// One model+material layer inside a voxel. Up to 4 layers ("inside" placement).
struct Layer {
  uint16_t model = 0, texA = 0, texB = 0;
  uint8_t rot = 0, mix = 0;
  uint8_t p[4] = {128, 128, 128, 0};
  bool operator==(const Layer& o) const {
    return model == o.model && texA == o.texA && texB == o.texB && rot == o.rot && mix == o.mix &&
           p[0] == o.p[0] && p[1] == o.p[1] && p[2] == o.p[2] && p[3] == o.p[3];
  }
};
constexpr int MAX_LAYERS = 4;

enum StateFlags : uint16_t {
  SF_SOLID_LIGHT = 1,   // blocks light rays
  SF_FULL_OPAQUE = 2,   // single full opaque cube (greedy-meshable)
  SF_TRANSLUCENT = 4,
  SF_EMISSIVE = 8,
  SF_COLLIDE = 16,
  SF_LIQUID = 32,
  SF_CUTOUT = 64,
  SF_EMIT_VARIES = 128, // a mix of textures that glow differently: each block's light depends on where it is
  SF_TINT = 256,        // light passing through takes its colour (glass, ice, water: see BlockState::tint)
};

struct BlockState {
  uint8_t n = 0;
  Layer l[MAX_LAYERS];
  // derived
  uint8_t cover = 0;      // bit f: face f fully covered by opaque geometry
  uint8_t coverAny = 0;   // bit f: face f fully covered by any geometry (for culling same-material translucents)
  uint16_t flags = 0;
  Physics physics = Physics::None;
  vec3 emission{0, 0, 0};
  uint8_t glowLayers = 0;  // bit i: layer i glows
  vec3 albedo{0, 0, 0};
  // Light through its translucent layers (SF_TINT): the share of each colour that passes, from their average colour
  // and opacity. Glass and ice tint light once where a ray crosses them; liquids and gases (tintVolume) for every
  // voxel of water a ray travels through.
  vec3 tint{1, 1, 1};
  bool tintVolume = false;
  uint32_t mat[MAX_LAYERS] = {0, 0, 0, 0};
  // per layer: the texture whose behaviour it has (the majority of its mix, see world/mixshare.h) and how it
  // is drawn (luma shows B's alpha, a mix the less opaque of both)
  uint16_t ptex[MAX_LAYERS] = {0, 0, 0, 0};
  AlphaMode alpha[MAX_LAYERS] = {AlphaMode::Opaque, AlphaMode::Opaque, AlphaMode::Opaque, AlphaMode::Opaque};
  // rigid-body physics: 4x4 contact mask per face (bit v*4+u in the face plane; opposite faces use the
  // same u/v axes so two cells bond across face f when contact[f] & other.contact[f^1] != 0)
  uint16_t contact[6] = {0, 0, 0, 0, 0, 0};
  uint8_t colBot = 0, colTop = 0;  // collision extent along Y in 1/16 voxel (top 0 = no collision)
  bool bonds = false;              // solid matter that can be part of a rigid body
};
// face plane axes used by contact masks: axis X -> (z, y), axis Y -> (x, z), axis Z -> (x, y)
inline void faceAxes(int face, int& u, int& v) {
  int a = face >> 1;
  u = a == 0 ? 2 : 0;
  v = a == 1 ? 2 : 1;
}

// Render material = textures + mix settings. Shared by many states. Uploaded to a GPU table.
struct Material {
  uint16_t texA = 0, texB = 0;
  uint8_t mix = 0;
  uint8_t p[4] = {128, 128, 128, 0};
  // derived (not part of the identity): the texture whose behaviour it has, the share of B (0..1), and its
  // average colour and light, both weighted by the share of each texture
  uint16_t prop = 0;
  float shareB = 0;
  vec3 albedo{0, 0, 0}, emission{0, 0, 0};
  float opacity = 1;
  bool operator==(const Material& o) const { return texA == o.texA && texB == o.texB && mix == o.mix && !memcmp(p, o.p, 4); }
};

enum MixMode : uint8_t {
  MIX_NONE = 0, MIX_NOISE, MIX_VEINS, MIX_SPOTS, MIX_STRIPES, MIX_CHECKER, MIX_GRADIENT_V, MIX_EDGE,
  MIX_TOP, MIX_DITHER, MIX_CRACKS, MIX_RANDOM, MIX_LUMA, MIX_TINT, MIX_GRADIENT_H, MIX_GRID, MIX_COUNT
};
extern const char* kMixNames[MIX_COUNT];
extern const char* kMixParamNames[MIX_COUNT][4];

// 24 orientations: rot = up*4 + yaw
struct Orientation { int m[3][3]; };  // integer rotation matrix (columns = images of x,y,z)
const Orientation& orientation(int rot);
int orientationFrom(int upFace, int frontFace);  // faces as DIRS indices; returns 0..23
vec3 rotatePoint16(int rot, vec3 p);           // rotate a point in 0..16 space about the cell centre
int rotateFace(int rot, int face);             // rotated face index
int composeRot(int outer, int inner);          // the orientation of "inner, then outer"
// Models the base game dropped because layers build the same shape (inner slope corner, inner/outer stair
// corners): the layers (model, orientation in the old model's frame) that replace one in old saves. 0 if not one.
int retiredModelParts(const class Registry& reg, const std::string& name, std::pair<int, int> out[4]);
ivec3 rotateDir(int rot, ivec3 d);

class Registry {
 public:
  Registry();
  // content (called while loading mods; not thread-safe)
  int addTexture(TextureDef t);
  int addModel(ModelDef m);
  void finalizeModel(ModelDef& m);
  int textureId(const std::string& name) const;
  int modelId(const std::string& name) const;
  const TextureDef& tex(int id) const { return textures_[(size_t)id]; }
  const ModelDef& model(int id) const { return models_[(size_t)id]; }
  int textureCount() const { return (int)textures_.size(); }
  int modelCount() const { return (int)models_.size(); }
  std::vector<TextureDef>& texturesMut() { return textures_; }
  std::vector<ModelDef>& modelsMut() { return models_; }
  void clearContent();

  // block states (thread-safe interning; reads are lock free)
  uint32_t intern(const BlockState& s);
  uint32_t internLayers(const Layer* layers, int n);
  uint32_t simple(int model, int tex, int rot = 0);
  uint32_t mixed(int model, int texA, int texB, int mix, const uint8_t p[4], int rot = 0);
  const BlockState& state(uint32_t id) const { return pages_[id >> PAGE_BITS][id & (PAGE - 1)]; }
  uint32_t stateCount() const { return stateCount_.load(std::memory_order_acquire); }
  // add a layer to an existing state (returns 0 if no room / overlap)
  uint32_t withLayer(uint32_t state, const Layer& l);
  uint32_t withoutLayer(uint32_t state, int layerIndex);
  void resetStates();
  // the renderer measured a texture's average colour as drawn: its light and every mix using it follow
  void setAlbedo(int tex, vec3 albedo, float opacity);
  // recompute what materials and states derive from textures (after setAlbedo; no world may be running)
  void refreshDerived();
  // The light a block gives: the average colour of its glowing faces. For a mix this depends on the block's
  // position (patterns are laid out in world space), so a block that shows little of the glowing texture
  // gives little light.
  vec3 emissionAt(uint32_t state, ivec3 cell) const;
  // the texture whose behaviour layer i of a state has
  const TextureDef& propTex(const BlockState& s, int i) const { return textures_[s.ptex[i]]; }

  // materials
  uint32_t internMaterial(const Material& m);
  const Material& material(uint32_t id) const { return matPages_[id >> PAGE_BITS][id & (PAGE - 1)]; }
  uint32_t materialCount() const { return matCount_.load(std::memory_order_acquire); }
  uint32_t materialUploadedCount = 0;  // renderer bookkeeping

  // reactions between textures (lava+water -> stone+steam)
  struct Reaction { int a, b, resultA, resultB; };
  std::vector<Reaction> reactions;

  // mod-provided content for the renderer
  std::vector<std::vector<uint32_t>> images;       // 16x16 RGBA images (PAT_IMAGE layers)
  struct CustomPattern { std::string name, glsl; };
  std::vector<CustomPattern> customPatterns;       // pattern id = 32 + index (GLSL body, see shaders.cpp)

  // well-known ids (resolved after content load)
  int texWater = -1, texLava = -1, texFire = -1, texSmoke = -1, texSteam = -1, texStone = -1, texAsh = -1;
  int modelFull = 0;
  void resolveWellKnown();

  // creative ordering
  std::vector<int> creativeTextures() const;
  std::vector<int> creativeModels() const;

 private:
  void derive(BlockState& s);
  void deriveMaterial(Material& m) const;
  void finishTexture(TextureDef& t) const;
  std::vector<TextureDef> textures_;
  std::vector<ModelDef> models_;
  std::unordered_map<std::string, int> texByName_, modelByName_;

  static constexpr int PAGE_BITS = 12, PAGE = 1 << PAGE_BITS, MAX_PAGES = 4096;
  std::unique_ptr<BlockState[]> pages_[MAX_PAGES];
  std::atomic<uint32_t> stateCount_{0};
  std::unordered_map<uint64_t, std::vector<uint32_t>> stateHash_;
  std::mutex stateMu_;

  std::unique_ptr<Material[]> matPages_[MAX_PAGES];
  std::atomic<uint32_t> matCount_{0};
  std::unordered_map<uint64_t, std::vector<uint32_t>> matHash_;
  std::mutex matMu_;
};

extern Registry* g_reg;
