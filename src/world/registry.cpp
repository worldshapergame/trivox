#include "world/registry.h"
#include "core/util.h"
#include "world/mixshare.h"
#include "build/carve.h"
#include <cstring>
#include <cctype>
#include <algorithm>
#include <cmath>

Registry* g_reg = nullptr;

const char* kPatternNames[PAT_COUNT] = {
    "solid", "noise", "stone", "speckle", "strata", "dirt", "grass", "sand", "gravel", "planks", "bark",
    "rings", "leaves", "bricks", "cobble", "tiles", "metal", "glass", "ore", "lamp", "crystal", "water",
    "lava", "fire", "smoke", "fabric", "ice", "marble", "moss", "plant", "flower", "image"};

const char* kParallaxNames[PAR_COUNT] = {"none", "bond", "grid", "boards", "panel"};
const char* kConnectNames[CONNECT_COUNT] = {"none", "trunk", "frame", "shore"};

SurfaceDefaults patternSurface(int pattern) {
  // roughness, metal, relief (texels), parallax shape, connection
  static const SurfaceDefaults k[PAT_COUNT] = {
      {0.8f, 0, 0.5f, PAR_NONE},   // solid
      {0.85f, 0, 1.0f, PAR_NONE},  // noise
      {0.8f, 0, 1.5f, PAR_NONE},   // stone
      {0.6f, 0, 1.0f, PAR_NONE},   // speckle
      {0.85f, 0, 1.5f, PAR_NONE},  // strata
      {0.95f, 0, 1.5f, PAR_NONE},  // dirt
      {0.9f, 0, 1.5f, PAR_NONE},   // grass
      {0.95f, 0, 1.0f, PAR_NONE, CONNECT_SHORE},  // sand
      {0.9f, 0, 2.5f, PAR_NONE},   // gravel
      {0.7f, 0, 1.5f, PAR_BOARDS}, // planks
      {0.9f, 0, 3.0f, PAR_NONE, CONNECT_TRUNK},   // bark
      {0.7f, 0, 1.0f, PAR_NONE, CONNECT_TRUNK},   // rings
      {0.6f, 0, 2.0f, PAR_NONE, CONNECT_NONE, 1.45f},  // leaves (their waxy skin)
      {0.85f, 0, 2.5f, PAR_BOND},  // bricks
      {0.85f, 0, 3.0f, PAR_NONE},  // cobble
      {0.35f, 0, 1.5f, PAR_GRID},  // tiles
      {0.35f, 1, 1.5f, PAR_PANEL}, // metal
      {0.05f, 0, 1.0f, PAR_NONE, CONNECT_FRAME, 1.52f},  // glass
      {0.8f, 0, 1.5f, PAR_NONE},   // ore
      {0.4f, 0, 1.5f, PAR_PANEL, CONNECT_FRAME},  // lamp
      {0.1f, 0, 2.0f, PAR_NONE, CONNECT_NONE, 1.54f},  // crystal (quartz)
      {0.05f, 0, 1.0f, PAR_NONE, CONNECT_SHORE, 1.33f},  // water
      {0.6f, 0, 2.0f, PAR_NONE, CONNECT_SHORE},   // lava
      {1.0f, 0, 0.0f, PAR_NONE},   // fire
      {1.0f, 0, 0.0f, PAR_NONE},   // smoke
      {1.0f, 0, 1.0f, PAR_NONE},   // fabric
      {0.1f, 0, 1.0f, PAR_NONE, CONNECT_NONE, 1.31f},  // ice
      {0.3f, 0, 0.5f, PAR_NONE, CONNECT_NONE, 1.6f},  // marble (calcite)
      {0.95f, 0, 2.0f, PAR_NONE},  // moss
      {0.7f, 0, 1.0f, PAR_NONE},   // plant
      {0.6f, 0, 1.0f, PAR_NONE},   // flower
      {0.8f, 0, 0.0f, PAR_NONE},   // image
  };
  return pattern >= 0 && pattern < PAT_COUNT ? k[pattern] : k[PAT_SOLID];
}

static uint8_t unitByte(float v) { return (uint8_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); }

void packTexDef(const TextureDef& t, uint8_t p[TEXDEF_BYTES]) {
  memset(p, 0, TEXDEF_BYTES);
  p[0] = t.pattern;
  // p[1], p[2]: a coloured copy's id less its texture's, the seed of its pattern (Renderer::paintedTex); 0 here (the
  // alpha mode and the animation are the CPU's)
  p[3] = (uint8_t)std::max(0, t.imageLayer);
  memcpy(p + 4, t.params, 4);
  memcpy(p + 8, t.colors, 16);
  // glow (0..16): the face shows its own colours this many times brighter than lit
  p[24] = p[25] = p[26] = unitByte(t.glow / 16.0f);
  p[28] = unitByte(t.roughness);
  p[29] = unitByte(t.metal);
  p[30] = unitByte(t.relief / 4.0f);
  p[31] = (uint8_t)std::clamp(t.parallax, 0, PAR_COUNT - 1);
  // optics: index of refraction 1..3 (unset: 1.5), thin film thickness (4 nm steps, to 1020) and index 1..3
  p[27] = unitByte(((t.ior < 1.0f ? 1.5f : t.ior) - 1.0f) / 2.0f);
  p[32] = (uint8_t)std::clamp((int)std::lround(t.film / 4.0f), 0, 255);
  p[33] = unitByte((t.filmIor - 1.0f) / 2.0f);
}

const char* kMixNames[MIX_COUNT] = {"None", "Noise", "Veins", "Spots", "Stripes", "Checker", "Gradient V", "Edge",
                                    "Top cover", "Dither", "Cracks", "Random", "Luma", "Tint", "Gradient H", "Grid"};
const char* kMixParamNames[MIX_COUNT][4] = {
    {"-", "-", "-", "-"},
    {"Scale", "Amount B", "Softness", "Seed"},
    {"Scale", "Width", "Softness", "Seed"},
    {"Size", "Density", "Softness", "Seed"},
    {"Width", "Amount B", "Angle", "Seed"},
    {"Size", "-", "-", "Seed"},
    {"Span", "Offset", "Softness", "Seed"},
    {"Width", "Roughness", "-", "Seed"},
    {"Depth", "Roughness", "Side cover", "Seed"},
    {"-", "Amount B", "-", "Seed"},
    {"Scale", "Width", "-", "Seed"},
    {"-", "Amount B", "-", "Seed"},
    {"-", "Strength", "-", "-"},
    {"-", "Strength", "-", "-"},
    {"Span", "Offset", "Softness", "Seed"},
    {"Size", "Line width", "Offset", "Seed"},
};

// ------------------------------------------------------------------ orientations
namespace {
Orientation g_orient[24];
int g_orientUp[24], g_orientFront[24];
bool g_orientInit = false;

int faceOf(ivec3 d) {
  for (int i = 0; i < 6; i++)
    if (DIRS[i] == d) return i;
  return 2;
}
ivec3 icross(ivec3 a, ivec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

void initOrient() {
  if (g_orientInit) return;
  const int ups[6] = {2, 3, 0, 1, 4, 5};
  const int defFront[6] = {4, 4, 4, 4, 2, 2};
  for (int ui = 0; ui < 6; ui++) {
    ivec3 up = DIRS[ups[ui]];
    ivec3 front = DIRS[defFront[ui]];
    for (int k = 0; k < 4; k++) {
      int r = ui * 4 + k;
      ivec3 c0 = icross(up, front);
      Orientation& o = g_orient[r];
      for (int row = 0; row < 3; row++) {
        o.m[row][0] = c0[row];
        o.m[row][1] = up[row];
        o.m[row][2] = front[row];
      }
      g_orientUp[r] = ups[ui];
      g_orientFront[r] = faceOf(front);
      front = icross(up, front);
    }
  }
  g_orientInit = true;
}
}  // namespace

const Orientation& orientation(int rot) { initOrient(); return g_orient[rot % 24]; }
int orientationFrom(int upFace, int frontFace) {
  initOrient();
  for (int r = 0; r < 24; r++)
    if (g_orientUp[r] == upFace && g_orientFront[r] == frontFace) return r;
  for (int r = 0; r < 24; r++)
    if (g_orientUp[r] == upFace) return r;
  return 0;
}
ivec3 rotateDir(int rot, ivec3 d) {
  const Orientation& o = orientation(rot);
  return {o.m[0][0] * d.x + o.m[0][1] * d.y + o.m[0][2] * d.z, o.m[1][0] * d.x + o.m[1][1] * d.y + o.m[1][2] * d.z,
          o.m[2][0] * d.x + o.m[2][1] * d.y + o.m[2][2] * d.z};
}
vec3 rotatePoint16(int rot, vec3 p) {
  const Orientation& o = orientation(rot);
  vec3 q = p - vec3(8, 8, 8);
  return vec3(o.m[0][0] * q.x + o.m[0][1] * q.y + o.m[0][2] * q.z, o.m[1][0] * q.x + o.m[1][1] * q.y + o.m[1][2] * q.z,
              o.m[2][0] * q.x + o.m[2][1] * q.y + o.m[2][2] * q.z) +
         vec3(8, 8, 8);
}
int rotateFace(int rot, int face) { return faceOf(rotateDir(rot, DIRS[face])); }
int composeRot(int outer, int inner) {
  ivec3 x = rotateDir(outer, rotateDir(inner, ivec3(1, 0, 0))), y = rotateDir(outer, rotateDir(inner, ivec3(0, 1, 0)));
  for (int r = 0; r < 24; r++)
    if (rotateDir(r, ivec3(1, 0, 0)) == x && rotateDir(r, ivec3(0, 1, 0)) == y) return r;
  return outer;
}
int retiredModelParts(const Registry& reg, const std::string& name, std::pair<int, int> out[4]) {
  // the turn that brings the high (back) side from -Z to -X, staying upright
  int quarter = 0;
  for (int r = 0; r < 24; r++)
    if (rotateDir(r, ivec3(0, 1, 0)) == ivec3(0, 1, 0) && rotateDir(r, ivec3(0, 0, -1)) == ivec3(-1, 0, 0)) { quarter = r; break; }
  auto two = [&](const char* a, int ra, const char* b, int rb) {
    int ma = reg.modelId(a), mb = reg.modelId(b);
    if (ma < 0 || mb < 0) return 0;
    out[0] = {ma, ra};
    out[1] = {mb, rb};
    return 2;
  };
  if (name == "wedge_inner") return two("wedge", 0, "wedge", quarter);
  if (name == "stairs_inner") return two("stairs", 0, "stairs", quarter);
  if (name == "stairs_outer") {
    int up = 0;  // the eighth moved to the upper back left corner
    for (int r = 0; r < 24; r++) {
      vec3 c = rotatePoint16(r, vec3(4, 4, 4));
      if (std::fabs(c.x - 4) < 0.01f && std::fabs(c.y - 12) < 0.01f && std::fabs(c.z - 4) < 0.01f) { up = r; break; }
    }
    return two("slab", 0, "eighth", up);
  }
  return 0;
}

// ------------------------------------------------------------------ registry
static vec3 srgbToLin(uint32_t c) {
  auto f = [](uint32_t v) { float x = (v & 255) / 255.0f; return x * x; };
  return vec3(f(c), f(c >> 8), f(c >> 16));
}

Registry::Registry() {
  initOrient();
  xfPages_[0].reset(new Xform[PAGE]);
  xfCount_.store(1);
  paints_.reset(new Paint[kMaxPaints + 1]);
  BlockState air;
  intern(air);
  Material m;
  internMaterial(m);
}

void Registry::clearContent() {
  contentVersion_++;
  textures_.clear();
  models_.clear();
  texByName_.clear();
  modelByName_.clear();
  notMade_.clear();
  modelMaker = nullptr;
  families.clear();
  reactions.clear();
  images.clear();
  customPatterns.clear();
  colourNames_.clear();
  colourByName_.clear();
}

// a colour's name as it is kept: lower case, words apart by one space, "gray" as "grey" (as commands read it)
static std::string colourKey(const std::string& s) {
  std::string r;
  for (char ch : s) {
    char k = ch == '_' || ch == '-' || ch == '\t' ? ' ' : (char)std::tolower((unsigned char)ch);
    if (k == ' ' && (r.empty() || r.back() == ' ')) continue;
    r += k;
  }
  while (!r.empty() && r.back() == ' ') r.pop_back();
  for (size_t at = r.find("gray"); at != std::string::npos; at = r.find("gray", at + 4)) r.replace(at, 4, "grey");
  return r;
}

void Registry::addColourName(const std::string& name, uint32_t rgb, bool pigment) {
  const std::string k = colourKey(name);
  if (k.empty()) return;
  auto it = colourByName_.find(k);
  if (it != colourByName_.end()) {
    ColourName& c = colourNames_[(size_t)it->second];
    c.rgb = rgb & 0xffffffu;
    c.pigment = pigment;
    return;
  }
  colourByName_.emplace(k, (int)colourNames_.size());
  colourNames_.push_back({k, rgb & 0xffffffu, pigment});
}

int Registry::colourNamed(const std::string& name) const {
  auto it = colourByName_.find(colourKey(name));
  return it == colourByName_.end() ? -1 : it->second;
}

std::string Registry::colourNameOf(uint32_t rgb) const {
  for (const ColourName& c : colourNames_)
    if (c.rgb == (rgb & 0xffffffu)) return c.name;
  return "";
}

static float lum(vec3 c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }

// light given by a texture: its average glowing colour (each texel weighed by its gGlow) times its glow (an old
// style colour sets the same brightness)
void Registry::finishTexture(TextureDef& t) const {
  if (t.emitLegacy.x + t.emitLegacy.y + t.emitLegacy.z > 0) t.glow = lum(t.emitLegacy) / std::max(lum(t.albedo), 0.02f);
  t.emission = (t.glowAlbedo.x >= 0 ? t.glowAlbedo : t.albedo) * t.glow;
}

void Registry::setAlbedo(int id, vec3 albedo, float opacity, vec3 glowAlbedo) {
  if (id < 0 || id >= (int)textures_.size()) return;
  textures_[(size_t)id].albedo = albedo;
  textures_[(size_t)id].glowAlbedo = glowAlbedo;
  textures_[(size_t)id].opacity = textures_[(size_t)id].alpha == AlphaMode::Translucent ? std::clamp(opacity, 0.0f, 1.0f) : 1.0f;
  finishTexture(textures_[(size_t)id]);
}

void Registry::setFaces(int id, const vec3 albedo[3], const float cover[3], const vec3 shaded[3], const float a2[3], const float metal[3]) {
  if (id < 0 || id >= (int)textures_.size()) return;
  for (int k = 0; k < 3; k++) {
    textures_[(size_t)id].faceAlbedo[k] = albedo[k];
    textures_[(size_t)id].faceCover[k] = std::clamp(cover[k], 0.0f, 1.0f);
    textures_[(size_t)id].faceShaded[k] = shaded[k];
    textures_[(size_t)id].faceA2[k] = std::clamp(a2[k], 0.0f, 1.0f);
    textures_[(size_t)id].faceMetal[k] = std::clamp(metal[k], 0.0f, 1.0f);
  }
}

int Registry::addTexture(TextureDef t) {
  contentVersion_++;
  // albedo from weighted palette
  const float w[4] = {0.4f, 0.3f, 0.2f, 0.1f};
  vec3 a(0, 0, 0);
  for (int i = 0; i < 4; i++) a += srgbToLin(t.colors[i]) * w[i];
  t.albedo = a;
  for (int k = 0; k < 3; k++) { t.faceAlbedo[k] = t.faceShaded[k] = a; t.faceCover[k] = 1; }  // (until the renderer measures them)
  t.opacity = t.alpha == AlphaMode::Translucent ? 0.5f : 1.0f;  // (until the renderer measures it)
  // surface: what the texture leaves unset comes from its pattern (a mod's pattern may set its own)
  SurfaceDefaults sd = patternSurface(t.pattern < PAT_COUNT ? t.pattern : PAT_SOLID);
  if (t.pattern >= 32 && (size_t)(t.pattern - 32) < customPatterns.size()) {
    const CustomPattern& cp = customPatterns[(size_t)(t.pattern - 32)];
    if (cp.roughness >= 0) sd.roughness = cp.roughness;
    if (cp.metal >= 0) sd.metal = cp.metal;
    if (cp.relief >= 0) sd.relief = cp.relief;
  }
  if (t.roughness < 0) t.roughness = sd.roughness;
  if (t.metal < 0) t.metal = sd.metal;
  if (t.relief < 0) t.relief = sd.relief;
  if (t.parallax < 0) t.parallax = sd.parallax;
  if (t.connect < 0) t.connect = sd.connect;
  if (t.ior < 0) t.ior = sd.ior;
  t.ior = std::clamp(t.ior, 1.0f, 3.0f);
  t.film = std::clamp(t.film, 0.0f, 1020.0f);
  t.filmIor = std::clamp(t.filmIor, 1.0f, 3.0f);
  t.connect = std::clamp(t.connect, 0, CONNECT_COUNT - 1);
  t.roughness = std::clamp(t.roughness, 0.0f, 1.0f);
  t.metal = std::clamp(t.metal, 0.0f, 1.0f);
  t.relief = std::clamp(t.relief, 0.0f, 4.0f);
  t.parallax = std::clamp(t.parallax, 0, PAR_COUNT - 1);
  {  // (until the renderer measures them: as the world shader has it for a texel of the plain surface)
    const float r = std::max(t.roughness, 0.03f);
    const float a2 = std::min(1.0f, r * r * r * r + std::min(0.5f, 0.06f * t.relief * t.relief));
    for (int k = 0; k < 3; k++) { t.faceA2[k] = a2; t.faceMetal[k] = t.metal; }
  }
  finishTexture(t);
  auto it = texByName_.find(t.name);
  if (it != texByName_.end()) { textures_[(size_t)it->second] = t; return it->second; }  // mods may override
  int id = (int)textures_.size();
  texByName_[t.name] = id;
  textures_.push_back(std::move(t));
  return id;
}

// height of a (non-vertical) polygon above the XZ point, if the point lies inside its XZ projection
static bool polyHeightAt(const ModelPoly& p, float x, float z, float& y) {
  for (int t = 1; t + 1 < p.n; t++) {
    vec3 a = p.v[0], b = p.v[t], c = p.v[t + 1];
    float d = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
    if (std::fabs(d) < 1e-4f) continue;
    float l1 = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / d;
    float l2 = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / d;
    float l3 = 1 - l1 - l2;
    if (l1 < -1e-3f || l2 < -1e-3f || l3 < -1e-3f) continue;
    y = l1 * a.y + l2 * b.y + l3 * c.y;
    return true;
  }
  return false;
}

// Exact solid enclosed by a model's polygons, on the model's 1/16 grid. For every 1/16 column the vertical
// line through its centre crosses the closed surface an even number of times and the solid lies between
// pairs of crossings (open shapes are closed at their lowest point). Columns with the same intervals are
// merged into boxes, so a slope becomes a 1/16 staircase that follows the real surface.
static void polySolid(const ModelDef& m, std::vector<ModelBox>& out) {
  if (m.polys.empty()) return;
  float polyMinY = 16;
  for (auto& p : m.polys)
    for (int i = 0; i < p.n; i++) polyMinY = std::min(polyMinY, p.v[i].y);
  // solid intervals along the vertical line at (x, z)
  auto intervals = [&](float x, float z) {
    std::vector<float> ys;
    auto test = [&](const ModelPoly& p) {
      float y;
      if (polyHeightAt(p, x, z, y)) ys.push_back(y);
    };
    if (!m.bvh.empty())
      m.bvh.walk(vec3(x, polyMinY - 1, z), vec3(0, 1, 0), [] { return 1e30f; }, [&](uint32_t i) { test(m.polys[i]); });
    else
      for (auto& p : m.polys) test(p);
    std::sort(ys.begin(), ys.end());
    std::vector<float> u;  // crossings shared by neighbouring polygons count once
    for (float y : ys)
      if (u.empty() || y - u.back() > 0.01f) u.push_back(y);
    if (u.size() & 1) u.insert(u.begin(), polyMinY);
    std::vector<float> iv;
    for (size_t i = 0; i + 1 < u.size(); i += 2)
      if (u[i + 1] - u[i] > 0.05f) { iv.push_back(u[i]); iv.push_back(u[i + 1]); }
    return iv;
  };
  // each 1/16 column covers the surface over its whole square (centre + corners), so nothing resting on a
  // slope ever sinks into the visible surface
  std::vector<std::vector<float>> col(256);
  for (int z = 0; z < 16; z++)
    for (int x = 0; x < 16; x++) {
      std::vector<float> iv = intervals(x + 0.5f, z + 0.5f);
      const float cx[4] = {0.02f, 0.98f, 0.02f, 0.98f}, cz[4] = {0.02f, 0.02f, 0.98f, 0.98f};
      for (int k = 0; k < 4; k++) {
        std::vector<float> c = intervals(x + cx[k], z + cz[k]);
        if (c.size() != iv.size()) continue;
        for (size_t i = 0; i < iv.size(); i += 2) { iv[i] = std::min(iv[i], c[i]); iv[i + 1] = std::max(iv[i + 1], c[i + 1]); }
      }
      for (float& v : iv) v = std::round(v * 16) / 16;
      col[(size_t)(z * 16 + x)] = std::move(iv);
    }
  bool used[256] = {};
  for (int z = 0; z < 16; z++)
    for (int x = 0; x < 16; x++) {
      size_t k = (size_t)(z * 16 + x);
      if (used[k] || col[k].empty()) continue;
      int x1 = x + 1;
      while (x1 < 16 && !used[z * 16 + x1] && col[(size_t)(z * 16 + x1)] == col[k]) x1++;
      int z1 = z + 1;
      for (; z1 < 16; z1++) {
        bool ok = true;
        for (int xx = x; xx < x1 && ok; xx++) ok = !used[z1 * 16 + xx] && col[(size_t)(z1 * 16 + xx)] == col[k];
        if (!ok) break;
      }
      for (int zz = z; zz < z1; zz++)
        for (int xx = x; xx < x1; xx++) used[zz * 16 + xx] = true;
      const auto& iv = col[k];
      for (size_t i = 0; i + 1 < iv.size(); i += 2) out.push_back({{(float)x, iv[i], (float)z}, {(float)x1, iv[i + 1], (float)z1}});
    }
}

// A carved model's collision: its solid (grid: the 1/16 cells, (y*16+z)*16+x) on a grid 2 x 1 x 2 units, a cell of it
// solid where 2 of its 4 columns are; merged into boxes (a body on a carved ball tests a few boxes, not one a column)
static void coarseCollision(const std::vector<uint8_t>& grid, std::vector<ModelBox>& out) {
  uint8_t c[16][8][8] = {};  // [y][z][x]
  for (int y = 0; y < 16; y++)
    for (int z = 0; z < 8; z++)
      for (int x = 0; x < 8; x++) {
        int k = 0;
        for (int dz = 0; dz < 2; dz++)
          for (int dx = 0; dx < 2; dx++) k += grid[(size_t)((y * 16 + z * 2 + dz) * 16 + x * 2 + dx)];
        c[y][z][x] = k >= 2;
      }
  for (int y = 0; y < 16; y++)
    for (int z = 0; z < 8; z++)
      for (int x = 0; x < 8; x++) {
        if (!c[y][z][x]) continue;
        int x1 = x + 1;
        while (x1 < 8 && c[y][z][x1]) x1++;
        int z1 = z + 1;
        for (; z1 < 8; z1++) {
          bool ok = true;
          for (int xx = x; xx < x1 && ok; xx++) ok = c[y][z1][xx];
          if (!ok) break;
        }
        int y1 = y + 1;
        for (; y1 < 16; y1++) {
          bool ok = true;
          for (int zz = z; zz < z1 && ok; zz++)
            for (int xx = x; xx < x1 && ok; xx++) ok = c[y1][zz][xx];
          if (!ok) break;
        }
        for (int yy = y; yy < y1; yy++)
          for (int zz = z; zz < z1; zz++)
            for (int xx = x; xx < x1; xx++) c[yy][zz][xx] = 0;
        out.push_back({{(float)(x * 2), (float)y, (float)(z * 2)}, {(float)(x1 * 2), (float)y1, (float)(z1 * 2)}});
      }
}

void Registry::finalizeModel(ModelDef& m) {
  m.full = m.polys.empty() && m.boxes.size() == 1 && m.boxes[0].a[0] <= 0 && m.boxes[0].a[1] <= 0 && m.boxes[0].a[2] <= 0 &&
           m.boxes[0].b[0] >= 16 && m.boxes[0].b[1] >= 16 && m.boxes[0].b[2] >= 16;
  buildPolyBvh(m.polys, m.bvh);
  if (!m.exactSolid) {
    m.solid = m.boxes;
    polySolid(m, m.solid);
  }
  // volume: count the 1/16 cells covered by the solid (overlapping boxes counted once)
  static thread_local std::vector<uint8_t> grid;
  {
    grid.assign(4096, 0);
    for (auto& b : m.solid)
      for (int y = std::max(0, (int)std::floor(b.a[1])); y < std::min(16, (int)std::ceil(b.b[1])); y++)
        for (int z = std::max(0, (int)std::floor(b.a[2])); z < std::min(16, (int)std::ceil(b.b[2])); z++)
          for (int x = std::max(0, (int)std::floor(b.a[0])); x < std::min(16, (int)std::ceil(b.b[0])); x++) grid[(size_t)((y * 16 + z) * 16 + x)] = 1;
    int n = 0;
    for (uint8_t g : grid) n += g;
    m.volume = n / 4096.0f;
  }
  if (m.collision.empty() && m.collide) {
    if (m.carvedOf >= 0) coarseCollision(grid, m.collision);
    else m.collision = m.solid;
  }
  if (!m.collide) m.collision.clear();
  for (int r = 0; r < 24; r++) {
    m.rotCollision[r].clear();
    if (m.natural != 16 || m.carvedOf >= 0) continue;
    for (auto& b : m.collision) {
      vec3 p0 = rotatePoint16(r, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(r, vec3(b.b[0], b.b[1], b.b[2]));
      m.rotCollision[r].push_back({{std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::min(p0.z, p1.z)},
                                   {std::max(p0.x, p1.x), std::max(p0.y, p1.y), std::max(p0.z, p1.z)}});
    }
  }
}

// A real-size model, drawn in its real 1/16 units, into the 0..16 cube: its longest side fills it, centred across
// and standing on the bottom (where a sized block turn grows from: see layerAffine)
static void scaleToCells(ModelDef& m) {
  float D = 0;
  for (int a = 0; a < 3; a++) {
    m.cells[a] = std::max(0.0f, m.cells[a]);
    D = std::max(D, m.cells[a]);
  }
  if (D <= 0) return;
  for (int a = 0; a < 3; a++)
    if (m.cells[a] <= 0) m.cells[a] = 1;
  D = std::min(std::max(D, 1.0f), MAX_MODEL_CELLS);
  m.natural = (uint16_t)std::clamp((int)std::lround(D * 16), 16, MAX_XFORM_SIZE);
  const float s = 16.0f / m.natural;
  auto map = [&](vec3 p) { return vec3(8 + (p.x - 8 * m.cells[0]) * s, p.y * s, 8 + (p.z - 8 * m.cells[2]) * s); };
  auto mapBoxes = [&](std::vector<ModelBox>& bs) {
    for (ModelBox& b : bs) {
      vec3 a = map(vec3(b.a[0], b.a[1], b.a[2])), c = map(vec3(b.b[0], b.b[1], b.b[2]));
      for (int k = 0; k < 3; k++) { b.a[k] = std::min(a[k], c[k]); b.b[k] = std::max(a[k], c[k]); }
    }
  };
  mapBoxes(m.boxes);
  mapBoxes(m.collision);
  mapBoxes(m.solid);
  for (ModelPoly& p : m.polys)
    for (int i = 0; i < p.n; i++) p.v[i] = map(p.v[i]);  // (a uniform scale: normals stay)
}

int Registry::addModel(ModelDef m, bool sized, bool finalized) {
  if (m.generated) m.hidden = true;
  else contentVersion_++;  // (a family's member made later adds no name to commands or lists)
  if (!sized) scaleToCells(m);
  if (!finalized) finalizeModel(m);
  std::unique_lock<std::shared_mutex> lk(modelNameMu_);
  auto it = modelByName_.find(m.name);
  if (it != modelByName_.end()) { models_[(size_t)it->second] = m; return it->second; }
  const int id = (int)models_.size();
  const std::string name = m.name;
  if (!models_.push_back(std::move(m))) return -1;
  modelByName_[name] = id;
  return id;
}
int Registry::modelOrMake(const std::string& name) {
  int id = modelId(name);
  if (id >= 0) return id;
  if (name.size() > 2 && name[name.size() - 2] == '~') {  // (a twin: of the model named before the "~")
    const char k = name.back();
    const Twin kind = k == 'f' ? Twin::Framed : k == 'm' ? Twin::Marker : k == 'b' ? Twin::Built : Twin::None;
    if (kind == Twin::None) return -1;
    const int base = modelOrMake(name.substr(0, name.size() - 2));
    return base < 0 ? -1 : twin(base, kind);
  }
  if (name.find("~c") != std::string::npos) {  // (a carved model: made from its recipe, see build/carve.h)
    build::makeCarvedModel(*this, name);
    return modelId(name);
  }
  if (!modelMaker) return id;
  std::lock_guard<std::mutex> lk(makeMu_);
  if ((id = modelId(name)) >= 0 || notMade_.count(name)) return id;
  modelMaker(name);
  if ((id = modelId(name)) < 0) notMade_.insert(name);
  return id;
}
int Registry::addMadeModel(ModelDef m) {
  m.generated = m.hidden = true;
  finalizeModel(m);  // (outside the lock: a big carved model takes a while)
  std::lock_guard<std::mutex> lk(makeMu_);
  const int id = modelId(m.name);
  if (id >= 0) return id;
  if (models_.size() + 1024 >= (size_t)ModelStore::MAX) return -1;
  return addModel(std::move(m), true, true);
}
int Registry::twin(int model, Twin kind) {
  if (model < 0 || model >= (int)models_.size() || kind == Twin::None) return -1;
  const ModelDef& src = models_[(size_t)model];
  if (src.twinKind) return src.twinKind == (uint8_t)kind ? model : twin(src.twinOf, kind);
  const std::string name = src.name + (kind == Twin::Framed ? "~f" : kind == Twin::Marker ? "~m" : "~b");
  int id = modelId(name);
  if (id >= 0) return id;
  std::lock_guard<std::mutex> lk(makeMu_);
  if ((id = modelId(name)) >= 0) return id;
  ModelDef m = src;  // (already in the cube: added as it is)
  m.name = name;
  m.aliases.clear();
  m.family.clear();
  m.archPart = m.colPart = m.profPart = 0;
  m.generated = m.hidden = true;
  m.twinOf = model;
  m.twinKind = (uint8_t)kind;
  if (kind == Twin::Marker) {
    m.boxes.clear();
    m.polys.clear();
    m.collision.clear();
    m.solid.clear();
    m.exactSolid = true;  // (nothing: not sampled again)
    m.collide = false;
    m.use = Use::None;
    m.lean = 0;
  }
  return addModel(std::move(m), true);
}
int Registry::thickerModel(int model, int added) const {
  if (model < 0 || added < 0 || model >= (int)models_.size() || added >= (int)models_.size()) return -1;
  const ModelDef &a = models_[(size_t)model], &b = models_[(size_t)added];
  if (a.family.empty() || a.family != b.family) return -1;
  // a family that fills the cell at 16 (slabs, panes, pillars) ends in the full cube
  float maxT = 0;
  for (auto& m : models_)
    if (m.family == a.family) maxT = std::max(maxT, m.thickness);
  float cap = a.fills ? 16.0f : maxT;
  if (b.thickness >= cap || a.thickness >= cap) return -1;  // (holding the thickest places it beside as usual)
  float want = std::min(a.thickness + b.thickness, cap);
  int best = -1;
  for (int i = 0; i < (int)models_.size(); i++) {
    const ModelDef& m = models_[(size_t)i];
    if (m.family != a.family || m.thickness < want - 0.01f) continue;
    if (best < 0 || m.thickness < models_[(size_t)best].thickness) best = i;
  }
  if (best < 0 && a.fills) best = modelFull;
  return best;
}
int Registry::textureId(const std::string& n) const { auto it = texByName_.find(n); return it == texByName_.end() ? -1 : it->second; }
int Registry::modelId(const std::string& n) const {
  std::shared_lock<std::shared_mutex> lk(modelNameMu_);
  auto it = modelByName_.find(n);
  return it == modelByName_.end() ? -1 : it->second;
}

float Registry::blastResist(uint32_t s) const {
  if (!s) return 0;
  const BlockState& b = state(s);
  if (!b.n) return 0;
  const TextureDef& t = propTex(b, 0);
  float r = t.resist;
  if (r < 0) {
    switch (t.physics) {
      case Physics::Gas: case Physics::Fire: r = 0; break;
      case Physics::Liquid: r = 0.5f; break;
      case Physics::Powder: r = 0.35f; break;
      default: r = t.alpha == AlphaMode::Cutout ? 0.12f : 1.0f; break;
    }
  }
  // a thin block (slab, pane, plant) holds back less than a whole one
  float vol = 0;
  for (int i = 0; i < b.n; i++)
    if (b.shp[i]) vol += b.shp[i]->volume;
  return r * std::clamp(vol, 0.15f, 1.0f);
}

void Registry::resolveWellKnown() {
  texWater = textureId("water");
  texLava = textureId("lava");
  texFire = textureId("fire");
  texSmoke = textureId("smoke");
  texSteam = textureId("steam");
  texStone = textureId("stone");
  texAsh = textureId("ash");
  texChar = textureId("char");
  modelFull = std::max(0, modelId("full"));
}

std::vector<int> Registry::creativeTextures() const {
  std::vector<int> r;
  for (int i = 0; i < (int)textures_.size(); i++)
    if (!textures_[(size_t)i].hidden) r.push_back(i);
  std::stable_sort(r.begin(), r.end(), [&](int a, int b) { return textures_[(size_t)a].category < textures_[(size_t)b].category; });
  return r;
}
std::vector<int> Registry::creativeModels() const {
  std::vector<int> r;
  for (int i = 0; i < (int)models_.size(); i++)
    if (!models_[(size_t)i].hidden) r.push_back(i);
  std::stable_sort(r.begin(), r.end(), [&](int a, int b) { return models_[(size_t)a].category < models_[(size_t)b].category; });
  return r;
}

// face f of the cell fully covered by one of these boxes?
static uint8_t boxCover(const std::vector<ShapeBox>& boxes) {
  uint8_t c = 0;
  for (auto& b : boxes) {
    bool fx = b.a[0] <= 0 && b.b[0] >= 16, fy = b.a[1] <= 0 && b.b[1] >= 16, fz = b.a[2] <= 0 && b.b[2] >= 16;
    if (fy && fz) { if (b.b[0] >= 16) c |= 1; if (b.a[0] <= 0) c |= 2; }
    if (fx && fz) { if (b.b[1] >= 16) c |= 4; if (b.a[1] <= 0) c |= 8; }
    if (fx && fy) { if (b.b[2] >= 16) c |= 16; if (b.a[2] <= 0) c |= 32; }
  }
  return c;
}

// marks the 4x4 face-grid cells covered by the rectangle [u0,u1]x[v0,v1] (0..16 units)
static uint16_t rectMask(float u0, float u1, float v0, float v1) {
  uint16_t m = 0;
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 4; i++) {
      float a0 = i * 4.0f, a1 = a0 + 4, b0 = j * 4.0f, b1 = b0 + 4;
      bool ou = (u1 > a0 + 0.01f && u0 < a1 - 0.01f) || (u0 == u1 && u0 >= a0 && u0 <= a1);
      bool ov = (v1 > b0 + 0.01f && v0 < b1 - 0.01f) || (v0 == v1 && v0 >= b0 && v0 <= b1);
      if (ou && ov) m |= (uint16_t)(1u << (j * 4 + i));
    }
  return m;
}
// where a layer's surfaces touch the sides of its cell (see BlockState::contact)
static void surfaceContacts(const std::vector<ShapeBox>& boxes, const std::vector<ModelPoly>& polys, uint16_t out[6]) {
  for (const ShapeBox& b : boxes) {
    for (int f = 0; f < 6; f++) {
      int a = f >> 1, u, v;
      faceAxes(f, u, v);
      bool touches = (f & 1) ? b.a[a] <= 0.01f : b.b[a] >= 15.99f;
      if (touches) out[f] |= rectMask(b.a[u], b.b[u], b.a[v], b.b[v]);
    }
  }
  for (const ModelPoly& p : polys) {
    const vec3* v = p.v;
    for (int f = 0; f < 6; f++) {
      int a = f >> 1, u, w;
      faceAxes(f, u, w);
      float plane = (f & 1) ? 0.0f : 16.0f;
      // vertices lying on the plane: a face (>=3) or an edge (2) touching the neighbour
      vec3 on[4];
      int k = 0;
      for (int i = 0; i < p.n; i++)
        if (std::fabs(v[i][a] - plane) < 0.02f) on[k++] = v[i];
      if (k >= 3) {
        float u0 = 16, u1 = 0, w0 = 16, w1 = 0;
        for (int i = 0; i < k; i++) { u0 = std::min(u0, on[i][u]); u1 = std::max(u1, on[i][u]); w0 = std::min(w0, on[i][w]); w1 = std::max(w1, on[i][w]); }
        out[f] |= rectMask(u0, u1, w0, w1);
      } else if (k == 1) {  // apex resting against the neighbour
        out[f] |= rectMask(std::min(15.9f, std::max(0.1f, on[0][u])), std::min(15.9f, std::max(0.1f, on[0][u])),
                           std::min(15.9f, std::max(0.1f, on[0][w])), std::min(15.9f, std::max(0.1f, on[0][w])));
      } else if (k == 2) {
        for (int t = 0; t <= 8; t++) {
          vec3 q = on[0] + (on[1] - on[0]) * (t / 8.0f);
          float qu = std::min(15.9f, std::max(0.1f, q[u])), qv = std::min(15.9f, std::max(0.1f, q[w]));
          out[f] |= rectMask(qu, qu, qv, qv);
        }
      }
    }
  }
}

// ------------------------------------------------------------------ transforms and layer shapes
void quatToMatrix(const int16_t q[4], float m[3][3]) {
  float x = q[0], y = q[1], z = q[2], w = q[3];
  float n = std::sqrt(x * x + y * y + z * z + w * w);
  if (n < 1) { x = y = z = 0; w = 1; n = 1; }
  x /= n; y /= n; z /= n; w /= n;
  m[0][0] = 1 - 2 * (y * y + z * z); m[0][1] = 2 * (x * y - z * w);     m[0][2] = 2 * (x * z + y * w);
  m[1][0] = 2 * (x * y + z * w);     m[1][1] = 1 - 2 * (x * x + z * z); m[1][2] = 2 * (y * z - x * w);
  m[2][0] = 2 * (x * z - y * w);     m[2][1] = 2 * (y * z + x * w);     m[2][2] = 1 - 2 * (x * x + y * y);
  // quarter turns come out exact (the quaternion's integers round sin 45 a little)
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      float& v = m[i][j];
      if (std::fabs(v) < 2e-4f) v = 0;
      else if (std::fabs(v - 1) < 2e-4f) v = 1;
      else if (std::fabs(v + 1) < 2e-4f) v = -1;
    }
}
int nearestRot(const float m[3][3]) {
  int best = 0;
  float bs = -1e9f;
  for (int r = 0; r < 24; r++) {
    const Orientation& o = orientation(r);
    float sc = 0;
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) sc += (float)o.m[i][j] * m[i][j];
    if (sc > bs) { bs = sc; best = r; }
  }
  return best;
}
static void mul33(const float a[3][3], const float b[3][3], float o[3][3]) {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}
static vec3 mulv(const float m[3][3], vec3 v) {
  return vec3(m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
              m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z);
}
// p' = O ( s R Mir (p - c) + (0, 8s - 8, 0) + off ) + c: the model turns about its centre, grows away from the face it
// stands on (its bottom stays where a one-voxel block's would be) and moves by the offset
Affine layerAffine(int rot, const Xform& x) {
  const Orientation& O = orientation(rot);
  float o[3][3], r[3][3], or_[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) o[i][j] = (float)O.m[i][j];
  quatToMatrix(x.q, r);
  mul33(o, r, or_);
  float s = x.sz() / 16.0f;
  Affine A;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) A.m[i][j] = or_[i][j] * s * ((j == 0 && (x.mirror & 1)) ? -1.0f : 1.0f);
  vec3 c(8, 8, 8);
  vec3 lift(x.off[0], 8 * s - 8 + x.off[1], x.off[2]);
  A.t = c - mulv(A.m, c) + mulv(o, lift);
  return A;
}

bool rayTri(vec3 o, vec3 d, vec3 a, vec3 b, vec3 c, float& t);  // (world.cpp)
bool pointInModel(const ModelDef& m, vec3 p) {
  for (const ModelBox& b : m.boxes)
    if (p.x > b.a[0] && p.x < b.b[0] && p.y > b.a[1] && p.y < b.b[1] && p.z > b.a[2] && p.z < b.b[2]) return true;
  if (!modelHasInside(m)) return false;  // (a lone sheet has no inside)
  const vec3 dir(0.5377f, 0.8221f, 0.1873f);             // (no polygon edge or face lies along it)
  int crossings = 0;
  auto test = [&](const ModelPoly& pl) {
    float t;
    if (rayTri(p, dir, pl.v[0], pl.v[1], pl.v[2], t)) crossings++;
    if (pl.n == 4 && rayTri(p, dir, pl.v[0], pl.v[2], pl.v[3], t)) crossings++;
  };
  if (!m.bvh.empty())
    m.bvh.walk(p, dir, [] { return 1e30f; }, [&](uint32_t i) { test(m.polys[i]); });
  else
    for (const ModelPoly& pl : m.polys) test(pl);
  return crossings & 1;
}

void buildPolyBvh(const std::vector<ModelPoly>& polys, PolyBvh& out) {
  if (polys.size() <= PolyBvh::kMinItems) {
    out.clear();
    return;
  }
  std::vector<vec3> lo(polys.size()), hi(polys.size());
  for (size_t i = 0; i < polys.size(); i++) {
    const ModelPoly& p = polys[i];
    lo[i] = hi[i] = p.v[0];
    for (int k = 1; k < p.n; k++)
      for (int a = 0; a < 3; a++) {
        lo[i][a] = std::min(lo[i][a], p.v[k][a]);
        hi[i][a] = std::max(hi[i][a], p.v[k][a]);
      }
  }
  out.build(lo, hi);
}

namespace {
// keeps the part of a convex polygon with p[axis] >= plane (above) or <= plane; its corners' normals (nin, nout:
// both or neither) are blended along a cut edge as the corners are
int clipPlane(const vec3* in, int n, vec3* out, int axis, float plane, bool above, const vec3* nin = nullptr,
              vec3* nout = nullptr) {
  int k = 0;
  for (int i = 0; i < n; i++) {
    vec3 a = in[i], b = in[(i + 1) % n];
    float da = above ? a[axis] - plane : plane - a[axis];
    float db = above ? b[axis] - plane : plane - b[axis];
    if (da >= 0) {
      if (nin) nout[k] = nin[i];
      out[k++] = a;
    }
    if ((da >= 0) != (db >= 0)) {
      float f = da / (da - db);
      vec3 p = a + (b - a) * f;
      p[axis] = plane;
      if (nin) nout[k] = normalize(nin[i] + (nin[(i + 1) % n] - nin[i]) * f);
      out[k++] = p;
    }
  }
  return k;
}
bool insideBox(const ModelBox& b, vec3 p, float eps) {
  return p.x > b.a[0] - eps && p.x < b.b[0] + eps && p.y > b.a[1] - eps && p.y < b.b[1] + eps && p.z > b.a[2] - eps &&
         p.z < b.b[2] + eps;
}
// merges set cells of a 16^3 grid into boxes
void gridBoxes(std::vector<uint8_t>& g, std::vector<ModelBox>& out) {
  auto at = [&](int x, int y, int z) -> uint8_t& { return g[(size_t)((y * 16 + z) * 16 + x)]; };
  for (int y = 0; y < 16; y++)
    for (int z = 0; z < 16; z++)
      for (int x = 0; x < 16; x++) {
        if (at(x, y, z) != 1) continue;
        int x1 = x + 1;
        while (x1 < 16 && at(x1, y, z) == 1) x1++;
        int z1 = z + 1;
        for (; z1 < 16; z1++) {
          bool ok = true;
          for (int xx = x; xx < x1 && ok; xx++) ok = at(xx, y, z1) == 1;
          if (!ok) break;
        }
        int y1 = y + 1;
        for (; y1 < 16; y1++) {
          bool ok = true;
          for (int zz = z; zz < z1 && ok; zz++)
            for (int xx = x; xx < x1 && ok; xx++) ok = at(xx, y1, zz) == 1;
          if (!ok) break;
        }
        for (int yy = y; yy < y1; yy++)
          for (int zz = z; zz < z1; zz++)
            for (int xx = x; xx < x1; xx++) at(xx, yy, zz) = 2;
        out.push_back({{(float)x, (float)y, (float)z}, {(float)x1, (float)y1, (float)z1}});
      }
}
// splits a convex polygon into quads and triangles (a fan); vn: its corners' normals (a smooth surface), or none
void addFan(const vec3* v, int n, vec3 normal, std::vector<ModelPoly>& out, const vec3* vn = nullptr, uint8_t shade = 0) {
  for (int i = 1; i + 1 < n;) {
    ModelPoly p;
    p.normal = normal;
    p.shade = shade;
    p.v[0] = v[0]; p.v[1] = v[i]; p.v[2] = v[i + 1];
    const int c[4] = {0, i, i + 1, i + 2};
    if (i + 2 < n) { p.v[3] = v[i + 2]; p.n = 4; i += 2; }
    else { p.n = 3; i += 1; }
    if (vn) {
      p.smooth = true;
      for (int k = 0; k < p.n; k++) p.vn[k] = vn[c[k]];
    }
    out.push_back(p);
  }
}
}  // namespace

// The geometry of a model with its orientation alone: the model's boxes and polygons turned.
static void plainShape(const ModelDef& m, int rot, LayerShape& S) {
  const Orientation& O = orientation(rot);
  for (const ModelBox& b : m.boxes) {
    vec3 p0 = rotatePoint16(rot, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(rot, vec3(b.b[0], b.b[1], b.b[2]));
    ShapeBox sb;
    for (int a = 0; a < 3; a++) { sb.a[a] = std::min(p0[a], p1[a]); sb.b[a] = std::max(p0[a], p1[a]); }
    S.boxes.push_back(sb);
  }
  for (const ModelPoly& p : m.polys) {
    ModelPoly q;
    q.n = p.n;
    for (int i = 0; i < p.n; i++) q.v[i] = rot ? rotatePoint16(rot, p.v[i]) : p.v[i];  // (unturned: exactly the model's)
    auto turn = [&](vec3 n) {
      return vec3(O.m[0][0] * n.x + O.m[0][1] * n.y + O.m[0][2] * n.z, O.m[1][0] * n.x + O.m[1][1] * n.y + O.m[1][2] * n.z,
                  O.m[2][0] * n.x + O.m[2][1] * n.y + O.m[2][2] * n.z);
    };
    q.normal = turn(p.normal);
    q.smooth = p.smooth;
    q.shade = p.shade;
    if (p.smooth)
      for (int i = 0; i < p.n; i++) q.vn[i] = turn(p.vn[i]);
    S.polys.push_back(q);
  }
  S.collision = m.rotCollision[rot];
  if (m.natural != 16 || m.carvedOf >= 0)  // (a real-size model without its block turn, a carved one: turned here)
    for (auto& b : m.collision) {
      vec3 p0 = rotatePoint16(rot, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(rot, vec3(b.b[0], b.b[1], b.b[2]));
      S.collision.push_back({{std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::min(p0.z, p1.z)},
                             {std::max(p0.x, p1.x), std::max(p0.y, p1.y), std::max(p0.z, p1.z)}});
    }
  S.cover = boxCover(S.boxes);
  surfaceContacts(S.boxes, S.polys, S.contact);
  S.cube = m.full;
  S.texRot = rot;
  S.volume = m.volume;
}

// The geometry of a transformed layer: the model mapped by layerAffine into the frame of its block's own cell, then
// cut to the cell of this piece. Surfaces are cut, not closed, so the pieces of a block together draw exactly its
// surface. Its solid is sampled on the 1/16 grid (collisions of turned shapes, contacts, inside tests).
static void xformShape(const ModelDef& m, int rot, const Xform& x, LayerShape& S) {
  Affine A = layerAffine(rot, x);
  vec3 P(16.0f * x.piece[0], 16.0f * x.piece[1], 16.0f * x.piece[2]);  // this piece's cell (block frame)
  bool aligned = true;
  for (int i = 0; i < 3 && aligned; i++) {
    int nz = 0;
    for (int j = 0; j < 3; j++) nz += A.m[i][j] != 0;
    aligned = nz == 1;
  }
  auto map = [&](vec3 p) { return mulv(A.m, p) + A.t; };
  float s = x.sz() / 16.0f;
  // inverse: m^-1 = Mir R^T O^T / s (the linear part is a turn, a mirror and a scale)
  float inv[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) inv[i][j] = A.m[j][i] / (s * s);
  auto unmap = [&](vec3 p) { return mulv(inv, p - A.t); };
  S.transformed = true;
  memcpy(S.inv, inv, sizeof inv);
  S.invOff = mulv(inv, P - A.t);
  float L[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) L[i][j] = A.m[i][j] / s;  // normals turn (and mirror) with the shape
  {
    float rm[3][3];
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) rm[i][j] = L[i][j] * (j == 0 && (x.mirror & 1) ? -1.0f : 1.0f);
    S.texRot = nearestRot(rm);
  }

  // surfaces: the polygons, and the faces of boxes that do not stay axis aligned
  auto addPoly = [&](const vec3* src, int n, vec3 nrm, const vec3* srcN = nullptr, uint8_t shade = 0) {
    vec3 a[16], b[16], an[16], bn[16];
    int k = n;
    for (int i = 0; i < n; i++) a[i] = map(src[i]);
    if (srcN)
      for (int i = 0; i < n; i++) an[i] = normalize(mulv(L, srcN[i]));
    vec3 wn = normalize(mulv(L, nrm));
    // a polygon lying in a plane between cells belongs to the cell on its solid side
    const int order[3] = {1, 2, 0};
    bool onPlane[3] = {false, false, false};
    for (int ax = 0; ax < 3; ax++) {
      float v0 = a[0][ax];
      float k16 = std::round(v0 / 16) * 16;
      bool on = std::fabs(v0 - k16) < 1e-3f;
      for (int i = 1; i < n && on; i++) on = std::fabs(a[i][ax] - k16) < 1e-3f;
      if (!on) continue;
      float lo = wn[ax] > 0 ? k16 - 16 : k16;  // the owning cell's low side
      if (std::fabs(lo - P[ax]) > 0.5f) return;
      onPlane[ax] = true;
    }
    for (int oi = 0; oi < 3 && k >= 3; oi++) {
      int ax = order[oi];
      if (onPlane[ax]) continue;
      k = clipPlane(a, k, b, ax, P[ax], true, srcN ? an : nullptr, bn);
      k = clipPlane(b, k, a, ax, P[ax] + 16, false, srcN ? bn : nullptr, an);
    }
    if (k < 3) return;
    vec3 area(0, 0, 0);
    for (int i = 1; i + 1 < k; i++) area += cross(a[i] - a[0], a[i + 1] - a[0]);
    if (length(area) < 1e-3f) return;
    for (int i = 0; i < k; i++) a[i] = a[i] - P;
    addFan(a, k, wn, S.polys, srcN ? an : nullptr, shade);
  };
  for (const ModelBox& b : m.boxes) {
    vec3 c0(b.a[0], b.a[1], b.a[2]), c1(b.b[0], b.b[1], b.b[2]);
    if (aligned) {
      vec3 p0 = map(c0), p1 = map(c1);
      ShapeBox sb;
      bool any = true;
      for (int a = 0; a < 3; a++) {
        float lo = std::min(p0[a], p1[a]), hi = std::max(p0[a], p1[a]);
        float clo = std::max(lo, P[a]), chi = std::min(hi, P[a] + 16);
        if (chi < clo || (chi - clo < 1e-3f && hi - lo >= 1e-3f)) { any = false; break; }
        if (lo < P[a] - 1e-3f) sb.open |= (uint8_t)(1u << (a * 2 + 1));
        if (hi > P[a] + 16 + 1e-3f) sb.open |= (uint8_t)(1u << (a * 2));
        sb.a[a] = clo - P[a];
        sb.b[a] = chi - P[a];
      }
      if (any) S.boxes.push_back(sb);
      continue;
    }
    // six faces, corners counter-clockwise seen from outside
    for (int f = 0; f < 6; f++) {
      int ax = f >> 1, u = (ax + 1) % 3, v = (ax + 2) % 3;
      bool pos = (f & 1) == 0;
      vec3 q[4];
      float fu[4] = {0, 1, 1, 0}, fv[4] = {0, 0, 1, 1};
      for (int i = 0; i < 4; i++) {
        vec3 c;
        c[ax] = pos ? c1[ax] : c0[ax];
        c[u] = fu[i] ? c1[u] : c0[u];
        c[v] = fv[i] ? c1[v] : c0[v];
        q[pos ? i : 3 - i] = c;
      }
      vec3 nrm(0, 0, 0);
      nrm[ax] = pos ? 1.0f : -1.0f;
      addPoly(q, 4, nrm);
    }
  }
  for (const ModelPoly& p : m.polys) addPoly(p.v, p.n, p.normal, p.smooth ? p.vn : nullptr, p.shade);

  // caps: where the solid crosses a side of this cell. Every box is convex, and so is what a model's polygons
  // enclose, so each part's cut through the side's plane is the convex hull of where its edges cross it, then
  // clipped to the cell's square.
  {
    std::vector<std::vector<vec3>> parts;
    for (const ModelBox& b : m.boxes) {
      if (aligned) break;  // (axis-aligned boxes mark their cut sides open instead)
      std::vector<vec3> c;
      for (int k = 0; k < 8; k++) c.push_back(map(vec3(k & 1 ? b.b[0] : b.a[0], k & 2 ? b.b[1] : b.a[1], k & 4 ? b.b[2] : b.a[2])));
      parts.push_back(c);
    }
    // the polygons' corners make one part only when they bound something convex: every corner on or behind every
    // polygon's plane (wedges, spikes). Sheets (plants) and hollow shapes get no caps rather than wrong ones.
    bool convex = !m.polys.empty();
    for (size_t pi = 0; pi < m.polys.size() && convex; pi++)
      for (size_t oi = 0; oi < m.polys.size() && convex; oi++)
        for (int i = 0; i < m.polys[oi].n && convex; i++)
          convex = dot(m.polys[pi].normal, m.polys[oi].v[i] - m.polys[pi].v[0]) <= 0.01f;
    if (convex) {
      std::vector<vec3> c;
      for (const ModelPoly& p : m.polys)
        for (int i = 0; i < p.n; i++) c.push_back(map(p.v[i]));
      parts.push_back(c);
    }
    for (int f = 0; f < 6; f++) {
      int ax = f >> 1, u = (ax + 1) % 3, v = (ax + 2) % 3;
      float k = (f & 1) ? P[ax] : P[ax] + 16;
      vec3 out = vec3(DIRS[f].x, DIRS[f].y, DIRS[f].z);
      for (const auto& c : parts) {
        bool above = false, below = false;
        for (const vec3& q : c) { above |= q[ax] > k + 1e-3f; below |= q[ax] < k - 1e-3f; }
        if (!above || !below) continue;  // (only touching the side, or not reaching it)
        std::vector<vec2> pts;
        for (size_t i = 0; i < c.size(); i++) {
          float di = c[i][ax] - k;
          if (std::fabs(di) <= 1e-3f) { pts.push_back(vec2(c[i][u], c[i][v])); continue; }
          for (size_t j = i + 1; j < c.size(); j++) {
            float dj = c[j][ax] - k;
            if ((di > 1e-3f && dj < -1e-3f) || (di < -1e-3f && dj > 1e-3f)) {
              vec3 q = c[i] + (c[j] - c[i]) * (di / (di - dj));
              pts.push_back(vec2(q[u], q[v]));
            }
          }
        }
        // convex hull (monotone chain), counter-clockwise in (u, v)
        std::sort(pts.begin(), pts.end(), [](vec2 a, vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
        auto crs = [](vec2 o, vec2 a, vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
        std::vector<vec2> h(pts.size() * 2);
        int n = 0;
        for (size_t i = 0; i < pts.size(); i++) {
          while (n >= 2 && crs(h[n - 2], h[n - 1], pts[i]) <= 1e-6f) n--;
          h[n++] = pts[i];
        }
        for (int i = (int)pts.size() - 2, lo = n + 1; i >= 0; i--) {
          while (n >= lo && crs(h[n - 2], h[n - 1], pts[(size_t)i]) <= 1e-6f) n--;
          h[n++] = pts[(size_t)i];
        }
        if (n < 4) continue;  // (a hull of fewer than three corners has no area)
        h.resize((size_t)n - 1);
        // clipped to the cell's side
        float lo2[2] = {P[u], P[v]}, hi2[2] = {P[u] + 16, P[v] + 16};
        for (int e = 0; e < 4 && h.size() >= 3; e++) {
          int a2 = e >> 1;
          bool keepAbove = (e & 1) == 0;
          float lim = keepAbove ? lo2[a2] : hi2[a2];
          std::vector<vec2> o;
          for (size_t i = 0; i < h.size(); i++) {
            vec2 A2 = h[i], B2 = h[(i + 1) % h.size()];
            float da = (a2 ? A2.y : A2.x) - lim, db = (a2 ? B2.y : B2.x) - lim;
            if (!keepAbove) { da = -da; db = -db; }
            if (da >= 0) o.push_back(A2);
            if ((da >= 0) != (db >= 0)) o.push_back(A2 + (B2 - A2) * (da / (da - db)));
          }
          h = o;
        }
        if (h.size() < 3 || h.size() > 16) continue;
        float area = 0;
        for (size_t i = 0; i < h.size(); i++) area += h[i].x * h[(i + 1) % h.size()].y - h[(i + 1) % h.size()].x * h[i].y;
        if (std::fabs(area) < 0.02f) continue;
        vec3 poly[16];
        int pn = (int)h.size();
        for (int i = 0; i < pn; i++) {
          vec3 q;
          q[ax] = k; q[u] = h[(size_t)i].x; q[v] = h[(size_t)i].y;
          poly[i] = q - P;
        }
        // corners counter-clockwise seen from outside, like every other surface
        vec3 nn = cross(poly[1] - poly[0], poly[2] - poly[0]);
        for (int i = 2; i + 1 < pn && length(nn) < 1e-6f; i++) nn = cross(poly[i] - poly[0], poly[i + 1] - poly[0]);
        if (dot(nn, out) < 0) std::reverse(poly, poly + pn);
        addFan(poly, pn, out, S.caps[f]);
      }
    }
  }

  // the solid on the 1/16 grid
  S.occ.assign(64, 0);
  std::vector<uint8_t> grid(4096, 0);
  int filled = 0;
  if (aligned) {  // each box stays a box: the 1/16 cells whose middles it holds
    for (const ModelBox& b : m.solid) {
      vec3 p0 = map(vec3(b.a[0], b.a[1], b.a[2])) - P, p1 = map(vec3(b.b[0], b.b[1], b.b[2])) - P;
      int lo[3], hi[3];
      for (int a = 0; a < 3; a++) {
        lo[a] = std::max(0, (int)std::floor(std::min(p0[a], p1[a]) - 0.5f) + 1);
        hi[a] = std::min(15, (int)std::ceil(std::max(p0[a], p1[a]) - 0.5f) - 1);
      }
      for (int y = lo[1]; y <= hi[1]; y++)
        for (int z = lo[2]; z <= hi[2]; z++)
          for (int xx = lo[0]; xx <= hi[0]; xx++) grid[(size_t)((y * 16 + z) * 16 + xx)] = 1;
    }
    for (int i = 0; i < 4096; i++)
      if (grid[(size_t)i]) {
        S.occ[(size_t)(i >> 6)] |= 1ull << (i & 63);
        filled++;
      }
  } else
    for (int y = 0; y < 16; y++)
      for (int z = 0; z < 16; z++)
        for (int xx = 0; xx < 16; xx++) {
          vec3 pm = unmap(vec3(xx + 0.5f, y + 0.5f, z + 0.5f) + P);
          bool in = false;
          for (const ModelBox& b : m.solid)
            if (insideBox(b, pm, 0)) { in = true; break; }
          if (!in) continue;
          int i = (y * 16 + z) * 16 + xx;
          S.occ[(size_t)(i >> 6)] |= 1ull << (i & 63);
          grid[(size_t)i] = 1;
          filled++;
        }
  S.volume = filled / 4096.0f;
  // collisions: exact boxes while the shape stays axis aligned, else the sampled solid
  if (m.collide) {
    if (aligned) {
      for (const ModelBox& b : m.collision) {
        vec3 p0 = map(vec3(b.a[0], b.a[1], b.a[2])), p1 = map(vec3(b.b[0], b.b[1], b.b[2]));
        ModelBox cb;
        bool any = true;
        for (int a = 0; a < 3; a++) {
          float lo = std::max(std::min(p0[a], p1[a]), P[a]), hi = std::min(std::max(p0[a], p1[a]), P[a] + 16);
          if (hi - lo < 1e-3f) { any = false; break; }
          cb.a[a] = lo - P[a];
          cb.b[a] = hi - P[a];
        }
        if (any) S.collision.push_back(cb);
      }
    } else {
      bool same = m.collision.size() == m.solid.size();
      if (!same) {
        grid.assign(4096, 0);
        for (int y = 0; y < 16; y++)
          for (int z = 0; z < 16; z++)
            for (int xx = 0; xx < 16; xx++) {
              vec3 pm = unmap(vec3(xx + 0.5f, y + 0.5f, z + 0.5f) + P);
              for (const ModelBox& b : m.collision)
                if (insideBox(b, pm, 0)) { grid[(size_t)((y * 16 + z) * 16 + xx)] = 1; break; }
            }
      }
      gridBoxes(grid, S.collision);
    }
  }
  // cover: a side wholly inside one box (corners of a square inside a box: all of it is)
  if (aligned) S.cover = boxCover(S.boxes);
  else
    for (int f = 0; f < 6; f++) {
      int ax = f >> 1, u, v;
      faceAxes(f, u, v);
      float d = (f & 1) ? 0.02f : 15.98f;
      for (const ModelBox& b : m.boxes) {
        bool all = true;
        for (int k = 0; k < 4 && all; k++) {
          vec3 c;
          c[ax] = d;
          c[u] = (k & 1) ? 15.98f : 0.02f;
          c[v] = (k & 2) ? 15.98f : 0.02f;
          all = insideBox(b, unmap(c + P), 0.01f);
        }
        if (all) { S.cover |= (uint8_t)(1u << f); break; }
      }
    }
  // contacts: surfaces touching a side, and the solid going on into the next cell (pieces of one block hold together)
  surfaceContacts(S.boxes, S.polys, S.contact);
  for (int f = 0; f < 6; f++) {
    int ax = f >> 1, u, v;
    faceAxes(f, u, v);
    int layer = (f & 1) ? 0 : 15;
    for (int j = 0; j < 16; j++)
      for (int i = 0; i < 16; i++) {
        int c[3];
        c[ax] = layer; c[u] = i; c[v] = j;
        if (S.solidAt(c[0], c[1], c[2])) S.contact[f] |= (uint16_t)(1u << ((j >> 2) * 4 + (i >> 2)));
      }
  }
  S.cube = S.polys.empty() && S.boxes.size() == 1 && S.boxes[0].a[0] <= 0 && S.boxes[0].a[1] <= 0 && S.boxes[0].a[2] <= 0 &&
           S.boxes[0].b[0] >= 16 && S.boxes[0].b[1] >= 16 && S.boxes[0].b[2] >= 16;
  if (S.cube) S.boxes[0].open = 0;
}

// (same: the model's own polygon tree, when the shape's polygons are exactly the model's)
static void finishShape(LayerShape& S, const PolyBvh* same = nullptr) {
  S.lo = vec3(16, 16, 16);
  S.hi = vec3(0, 0, 0);
  auto add = [&](vec3 p) {
    for (int a = 0; a < 3; a++) { S.lo[a] = std::min(S.lo[a], p[a]); S.hi[a] = std::max(S.hi[a], p[a]); }
  };
  for (auto& b : S.boxes) { add(vec3(b.a[0], b.a[1], b.a[2])); add(vec3(b.b[0], b.b[1], b.b[2])); }
  for (auto& p : S.polys)
    for (int i = 0; i < p.n; i++) add(p.v[i]);
  bool solid = false;
  for (uint64_t w : S.occ) solid = solid || w;
  S.empty = S.boxes.empty() && S.polys.empty() && !solid;
  if (same) S.bvh = *same;
  else buildPolyBvh(S.polys, S.bvh);
  if (S.hi.x < S.lo.x) { S.lo = vec3(0, 0, 0); S.hi = vec3(16, 16, 16); }
  // seal: on each side, what lies on it (as corners across the side, to 1/64), compared with the opposite side
  {
    std::vector<std::vector<int>> on[6];
    for (const ModelPoly& p : S.polys)
      for (int f = 0; f < 6; f++) {
        const int ax = f >> 1;
        const float k = (f & 1) ? 0.0f : 16.0f;
        bool all = true;
        for (int i = 0; i < p.n && all; i++) all = std::fabs(p.v[i][ax] - k) < 1e-3f;
        if (!all) continue;
        std::vector<int> c;
        for (int i = 0; i < p.n; i++)
          for (int a = 0; a < 3; a++)
            if (a != ax) c.push_back((int)std::lround(p.v[i][a] * 4));
        // (corners as a set of pairs, in order)
        std::vector<std::pair<int, int>> pr;
        for (size_t i = 0; i + 1 < c.size(); i += 2) pr.push_back({c[i], c[i + 1]});
        std::sort(pr.begin(), pr.end());
        c.clear();
        for (auto& q : pr) { c.push_back(q.first); c.push_back(q.second); }
        on[f].push_back(c);
      }
    for (const ShapeBox& b : S.boxes)
      for (int f = 0; f < 6; f++) {
        const int ax = f >> 1;
        const bool pos = (f & 1) == 0;
        if (pos ? b.b[ax] < 16 - 1e-3f : b.a[ax] > 1e-3f) continue;
        if ((b.open >> f) & 1) continue;
        std::vector<int> c{-1};  // (a box's face, told from a polygon)
        for (int a = 0; a < 3; a++)
          if (a != ax) { c.push_back((int)std::lround(b.a[a] * 4)); c.push_back((int)std::lround(b.b[a] * 4)); }
        on[f].push_back(c);
      }
    for (int ax = 0; ax < 3; ax++) {
      auto& A = on[ax * 2];
      auto& B = on[ax * 2 + 1];
      if (A.empty() || A.size() != B.size()) continue;
      std::sort(A.begin(), A.end());
      std::sort(B.begin(), B.end());
      if (A == B) S.seal |= (uint8_t)(3u << (ax * 2));
    }
  }
}

const LayerShape& Registry::shapeOf(const Layer& l) {
  uint64_t key = (uint64_t)l.model | ((uint64_t)l.rot << 16) | ((uint64_t)l.xf << 24);
  std::lock_guard<std::mutex> lk(shapeMu_);
  auto it = shapes_.find(key);
  if (it != shapes_.end()) return *it->second;
  auto S = std::make_unique<LayerShape>();
  const PolyBvh* same = nullptr;
  if (l.model < models_.size()) {
    const ModelDef& m = models_[l.model];
    if (l.xf == 0) plainShape(m, l.rot % 24, *S);
    else xformShape(m, l.rot % 24, xform(l.xf), *S);
    // (unturned and untransformed: the model's polygons as they are, so its tree, built once when it was made, serves;
    // a carved block's thousands of polygons are not sorted twice)
    if (l.xf == 0 && l.rot % 24 == 0 && S->polys.size() == m.polys.size() &&
        (m.bvh.empty() ? m.polys.size() <= PolyBvh::kMinItems : m.bvh.order.size() == m.polys.size()))
      same = &m.bvh;
  }
  finishShape(*S, same);
  const LayerShape& r = *S;
  shapes_.emplace(key, std::move(S));
  return r;
}

uint32_t Registry::internXform(const Xform& x) {
  if (x.identity()) return 0;
  uint64_t h = hash64(&x, sizeof(Xform));
  std::lock_guard<std::mutex> lk(xfMu_);
  auto& bucket = xfHash_[h];
  for (uint32_t id : bucket)
    if (xform(id) == x) return id;
  uint32_t id = xfCount_.load(std::memory_order_relaxed);
  if ((id >> PAGE_BITS) >= MAX_PAGES) return 0;
  if (!xfPages_[id >> PAGE_BITS]) xfPages_[id >> PAGE_BITS].reset(new Xform[PAGE]);
  xfPages_[id >> PAGE_BITS][id & (PAGE - 1)] = x;
  xfCount_.store(id + 1, std::memory_order_release);
  bucket.push_back(id);
  return id;
}

uint16_t Registry::internPaint(const Paint& p) {
  // (a paint that changes nothing on any texture is none: Multiply by white, Add black and the like)
  if (p.none() || (paintForm(p, vec3(0.2f, 0.5f, 0.8f)).identity() && paintForm(p, vec3(0.7f, 0.3f, 0.1f)).identity())) return 0;
  const uint64_t key = (uint64_t)p.r | (uint64_t)p.g << 8 | (uint64_t)p.b << 16 | (uint64_t)p.mode << 24 | (uint64_t)p.amount << 32;
  std::lock_guard<std::mutex> lk(paintMu_);
  auto it = paintIds_.find(key);
  if (it != paintIds_.end()) return it->second;
  uint32_t id = paintCount_.load(std::memory_order_relaxed);
  if (id <= kMaxPaints) {
    paints_[id] = p;
    paintCount_.store(id + 1, std::memory_order_release);
    paintIds_.emplace(key, (uint16_t)id);
    return (uint16_t)id;
  }
  // full: the nearest there, in the same mode if any is (by colour, then by amount)
  paintsFull_.store(true, std::memory_order_relaxed);
  uint32_t best = 0;
  int64_t bestD = -1;  // (64 bits: long is 32 on Windows)
  for (uint32_t i = 1; i <= kMaxPaints; i++) {
    const Paint& q = paints_[i];
    int64_t dr = (int64_t)q.r - p.r, dg = (int64_t)q.g - p.g, db = (int64_t)q.b - p.b, da = (int64_t)q.amount - p.amount;
    int64_t d = (q.mode == p.mode ? 0 : (int64_t)1 << 40) + (dr * dr + dg * dg + db * db) * 4 + da * da;
    if (bestD < 0 || d < bestD) { bestD = d; best = i; }
  }
  return (uint16_t)best;
}

PaintForm Registry::paintFormOf(const Material& m, int slot) const {
  const uint16_t id = slot == 0 ? m.paintA : m.paintB;
  const int t = slot == 0 ? m.texA : (m.texB < textures_.size() ? m.texB : m.texA);
  if (!id || t >= (int)textures_.size()) return PaintForm();
  // the texture's average colour in its texels' own (gamma) values, as the forms take them
  const vec3 al = textures_[(size_t)t].albedo;
  return paintForm(paint(id), vec3(std::sqrt(std::max(0.0f, al.x)), std::sqrt(std::max(0.0f, al.y)), std::sqrt(std::max(0.0f, al.z))));
}

Layer Registry::canonical(Layer l) {
  if (!l.xf) return l;
  const Xform& x = xform(l.xf);
  if (x.mirror || x.sz() != 16 || x.off[0] || x.off[1] || x.off[2] || x.piece[0] || x.piece[1] || x.piece[2]) return l;
  float r[3][3];
  quatToMatrix(x.q, r);
  int nr = nearestRot(r);
  const Orientation& o = orientation(nr);
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if ((float)o.m[i][j] != r[i][j]) return l;
  l.rot = (uint8_t)composeRot(l.rot, nr);
  l.xf = 0;
  return l;
}

void Registry::blockCells(const Layer& l, ivec3& lo, ivec3& hi) {
  lo = hi = ivec3(0, 0, 0);
  vec3 mn, mx;
  if (!blockBounds(l, mn, mx)) return;
  for (int a = 0; a < 3; a++) {
    lo[a] = (int)std::floor((mn[a] + 1e-3f) / 16);
    hi[a] = (int)std::floor((mx[a] - 1e-3f) / 16);
    if (hi[a] < lo[a]) hi[a] = lo[a];
  }
}

bool Registry::blockBounds(const Layer& l, vec3& mn, vec3& mx) {
  mn = mx = vec3(0, 0, 0);
  if (!l.xf || l.model >= models_.size()) return false;
  Xform x = xform(l.xf);
  memset(x.piece, 0, sizeof x.piece);
  Affine A = layerAffine(l.rot % 24, x);
  const ModelDef& m = models_[l.model];
  mn = vec3(1e9f, 1e9f, 1e9f), mx = vec3(-1e9f, -1e9f, -1e9f);
  auto add = [&](vec3 p) {
    vec3 q = mulv(A.m, p) + A.t;
    for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], q[a]); mx[a] = std::max(mx[a], q[a]); }
  };
  for (auto& b : m.boxes)
    for (int k = 0; k < 8; k++) add(vec3((k & 1) ? b.b[0] : b.a[0], (k & 2) ? b.b[1] : b.a[1], (k & 4) ? b.b[2] : b.a[2]));
  for (auto& p : m.polys)
    for (int i = 0; i < p.n; i++) add(p.v[i]);
  if (mx.x < mn.x) {
    mn = mx = vec3(0, 0, 0);
    return false;
  }
  return true;
}

Xform Registry::withNatural(int model, Xform x) const {
  if (model < 0 || model >= (int)models_.size()) return x;
  const ModelDef& m = models_[(size_t)model];
  if (m.natural == 16) return x;
  const int size = std::clamp((int)std::lround(m.natural * (x.sz() / 16.0)), 1, MAX_XFORM_SIZE);
  for (int a = 0; a < 3; a += 2) {  // (across: x and z; it stands on y)
    const float side = m.cells[a] * size / m.natural;
    const int k = std::max(1, (int)std::ceil(side - 1e-3f));
    if (!(k & 1)) x.off[a] = (int8_t)std::clamp(x.off[a] + 8, -127, 127);
  }
  x.setSz(size);
  return x;
}

void Registry::occupancy(const Layer& l, uint64_t out[64]) {
  memset(out, 0, 64 * sizeof(uint64_t));
  if (l.model >= models_.size()) return;
  if (l.xf) {
    const LayerShape& S = shapeOf(l);
    if (S.occ.size() == 64) memcpy(out, S.occ.data(), 64 * sizeof(uint64_t));
    return;
  }
  const ModelDef& m = models_[l.model];
  for (const ModelBox& b : m.solid) {
    vec3 p0 = rotatePoint16(l.rot % 24, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(l.rot % 24, vec3(b.b[0], b.b[1], b.b[2]));
    int lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
      lo[a] = std::max(0, (int)std::lround(std::min(p0[a], p1[a])));
      hi[a] = std::min(16, (int)std::lround(std::max(p0[a], p1[a])));
    }
    for (int y = lo[1]; y < hi[1]; y++)
      for (int z = lo[2]; z < hi[2]; z++)
        for (int x = lo[0]; x < hi[0]; x++) {
          int i = (y * 16 + z) * 16 + x;
          out[i >> 6] |= 1ull << (i & 63);
        }
  }
}

bool Registry::overlaps(const Layer& a, const Layer& b) {
  uint64_t oa[64], ob[64];
  occupancy(a, oa);
  occupancy(b, ob);
  for (int i = 0; i < 64; i++)
    if (oa[i] & ob[i]) return true;
  return false;
}

// a layer you see through (glass, leaves, water: either texture of it): what is inside it still shows
static bool seeThrough(const Registry& r, const Layer& l) {
  return r.tex(l.texA).alpha != AlphaMode::Opaque || r.tex(l.texB).alpha != AlphaMode::Opaque;
}

bool Registry::fits(uint32_t st, const Layer& l) {
  const BlockState& s = state(st);
  if (s.n >= MAX_LAYERS) return false;
  if (!s.n || seeThrough(*this, l)) return true;
  uint64_t ol[64], o[64];
  occupancy(l, ol);
  for (int k = 0; k < s.n; k++) {
    if (seeThrough(*this, s.l[k])) continue;
    occupancy(s.l[k], o);
    for (int i = 0; i < 64; i++)
      if (ol[i] & o[i]) return false;
  }
  return true;
}

// How much of each colour passes through a translucent surface: the light that goes through its clear part plus
// what its coloured part lets through, the hue of its average colour (darker colours let less through). Volumes
// (water, smoke) take a little of that per voxel.
static vec3 transmittance(vec3 albedo, float opacity, bool volume) {
  float mx = std::max(std::max(albedo.x, albedo.y), std::max(albedo.z, 1e-3f));
  vec3 filter = albedo * (std::min(1.0f, 0.35f + mx) / mx);
  // a pane takes on its full colour once it is about half opaque (stained glass: the light behind it is its
  // colour); clear glass, faintly tinted and mostly see-through, passes most light unchanged
  float k = volume ? 0.35f * opacity : std::min(1.0f, 1.75f * opacity);
  vec3 t = vec3(1, 1, 1) * (1 - k) + filter * k;
  if (volume) t = t * (1.0f - 0.05f * opacity);
  return vec3(std::clamp(t.x, 0.0f, 1.0f), std::clamp(t.y, 0.0f, 1.0f), std::clamp(t.z, 0.0f, 1.0f));
}

void Registry::derive(BlockState& s) {
  s.cover = s.coverAny = 0;
  for (auto& p : s.shp) p = nullptr;
  for (int f = 0; f < 6; f++) s.contact[f] = 0;
  s.colBot = 16; s.colTop = 0;
  s.bonds = false;
  s.flags = 0;
  s.connect = CONNECT_NONE; s.connAxis = 1; s.slope = false;
  s.physics = Physics::None;
  s.emission = vec3(0, 0, 0);
  s.glowLayers = 0;
  s.albedo = vec3(0, 0, 0);
  s.tint = vec3(1, 1, 1);
  s.tintVolume = false;
  for (int i = 0; i < s.n; i++) {
    const Layer& L = s.l[i];
    const LayerShape& shp = shapeOf(L);
    s.shp[i] = &shp;
    if (L.model >= models_.size() || L.texA >= textures_.size()) continue;
    const ModelDef& m = models_[L.model];
    const TextureDef& ta = textures_[L.texA];
    const TextureDef& tb = textures_[L.texB < textures_.size() ? L.texB : L.texA];
    Material mat;
    mat.texA = L.texA; mat.texB = L.texB < textures_.size() ? L.texB : L.texA; mat.mix = L.mix;
    memcpy(mat.p, L.p, 4);
    mat.paintA = L.paintA; mat.paintB = L.mix == MIX_NONE ? L.paintA : L.paintB;
    s.mat[i] = internMaterial(mat);
    const Material& M = material(s.mat[i]);
    // behaviour comes from the texture that covers most of the layer (sand falls, water flows, wood burns)
    s.ptex[i] = M.prop < textures_.size() ? M.prop : L.texA;
    const TextureDef& tp = textures_[s.ptex[i]];
    bool mixing = L.mix != MIX_NONE && L.mix != MIX_LUMA && L.mix != MIX_TINT;
    AlphaMode am = L.mix == MIX_LUMA ? tb.alpha : ta.alpha;  // luma shows B's pattern (in A's colour)
    if (mixing && (int)tb.alpha > (int)am) am = tb.alpha;
    s.alpha[i] = am;
    uint8_t rc = shp.cover;
    s.coverAny |= rc;
    if (am == AlphaMode::Opaque) s.cover |= rc;
    if (am == AlphaMode::Translucent) s.flags |= SF_TRANSLUCENT;
    if (am == AlphaMode::Cutout) s.flags |= SF_CUTOUT;
    // light blocking: opaque geometry, and cutout geometry with real volume (leaves); thin cutout plants and
    // translucent layers let light through. The tracer intersects the exact model shape.
    if (am == AlphaMode::Opaque || (am == AlphaMode::Cutout && m.collide && m.volume > 0.02f)) s.flags |= SF_SOLID_LIGHT;
    bool fluid = tp.physics == Physics::Liquid || tp.physics == Physics::Gas || tp.physics == Physics::Fire;
    if (m.collide && !fluid) s.flags |= SF_COLLIDE;
    // (static sand holds what it touches, as stone does; static water is still water)
    bool solidMatter = tp.physics == Physics::None || (s.fixed && tp.physics == Physics::Powder);
    if (solidMatter) {
      s.bonds = true;
      for (int f = 0; f < 6; f++) s.contact[f] |= shp.contact[f];
    }
    if (m.collide && !fluid) {
        for (const ModelBox& cb : shp.collision) {
          s.colBot = (uint8_t)std::min<int>(s.colBot, (int)std::floor(cb.a[1]));
          s.colTop = (uint8_t)std::max<int>(s.colTop, (int)std::ceil(cb.b[1]));
        }
    }
    // light: the average colour of the glowing faces times their glow, every layer adds its own
    if (M.emission.x + M.emission.y + M.emission.z > 0) {
      s.flags |= SF_EMISSIVE;
      s.glowLayers |= (uint8_t)(1u << i);
      s.emission += M.emission;
      if (mixing && (M.texA != M.texB || M.paintA != M.paintB) && length(M.emitA - M.emitB) > 1e-6f) s.flags |= SF_EMIT_VARIES;
    }
    if (i == 0) s.albedo = M.albedo;
    // light through translucent layers takes their colour (fire glows, it does not filter)
    if (am == AlphaMode::Translucent && tp.physics != Physics::Fire) {
      bool vol = tp.physics == Physics::Liquid || tp.physics == Physics::Gas;
      s.tint = s.tint * transmittance(M.albedo, M.opacity, vol);
      s.tintVolume = s.tintVolume || vol;
      s.flags |= SF_TINT;
    }
  }
  if (s.colTop == 0) s.colBot = 0;
  if (s.n == 1) {
    const Layer& L = s.l[0];
    if (L.model < models_.size() && s.shp[0] && s.shp[0]->cube && s.cover == 63) s.flags |= SF_FULL_OPAQUE;
    if (L.xf) {
      ivec3 lo, hi;
      blockCells(L, lo, hi);
      if (lo != hi) s.flags |= SF_PIECE;
    }
    if (L.texA < textures_.size()) {
      s.physics = textures_[s.ptex[0]].physics;
      if (s.physics == Physics::Liquid) s.flags |= SF_LIQUID;
    }
    // connected textures: a full cube of one texture (or tinted) joins by its texture's kind; a top cover that
    // reaches down the sides continues down a slope
    if (s.shp[0] && s.shp[0]->cube && L.texA < textures_.size()) {
      const Material& M = material(s.mat[0]);
      if (M.mix == MIX_NONE || M.mix == MIX_TINT) s.connect = (uint8_t)textures_[M.texA].connect;
      s.slope = M.mix == MIX_TOP && M.p[0] > 0;
      const Orientation& o = orientation(s.shp[0]->texRot);
      for (int j = 0; j < 3; j++)
        if (o.m[j][1] != 0) s.connAxis = (uint8_t)j;
      if (s.connect != CONNECT_NONE || s.slope) s.flags |= SF_CONNECT;
    }
  }
}

uint32_t Registry::intern(const BlockState& in) {
  BlockState s;
  s.n = in.n;
  for (int i = 0; i < in.n; i++) {
    s.l[i] = in.l[i];
    if (s.l[i].mix == MIX_NONE) s.l[i].paintB = s.l[i].paintA;  // (only A is drawn)
  }
  s.fixed = in.fixed && in.n > 0;
  uint64_t h = hash64(&s.n, 1);
  h = hash64(s.l, sizeof(Layer) * s.n, h);
  if (s.fixed) h = hash64("static", 6, h);
  std::lock_guard<std::mutex> lk(stateMu_);
  auto& bucket = stateHash_[h];
  for (uint32_t id : bucket) {
    const BlockState& o = state(id);
    if (o.n != s.n || o.fixed != s.fixed) continue;
    bool eq = true;
    for (int i = 0; i < s.n; i++) if (!(o.l[i] == s.l[i])) { eq = false; break; }
    if (eq) return id;
  }
  uint32_t id = stateCount_.load(std::memory_order_relaxed);
  if ((id >> PAGE_BITS) >= MAX_PAGES) return 0;
  if (!pages_[id >> PAGE_BITS]) pages_[id >> PAGE_BITS].reset(new BlockState[PAGE]);
  derive(s);
  pages_[id >> PAGE_BITS][id & (PAGE - 1)] = s;
  stateCount_.store(id + 1, std::memory_order_release);
  bucket.push_back(id);
  return id;
}

uint32_t Registry::internLayers(const Layer* layers, int n) {
  BlockState s;
  s.n = (uint8_t)std::min(n, MAX_LAYERS);
  for (int i = 0; i < s.n; i++) s.l[i] = layers[i];
  return intern(s);
}
uint32_t Registry::simple(int model, int tex, int rot, uint16_t paint) {
  Layer l;
  l.model = (uint16_t)model; l.texA = l.texB = (uint16_t)tex; l.rot = (uint8_t)rot;
  l.paintA = l.paintB = paint;
  return internLayers(&l, 1);
}
uint32_t Registry::mixed(int model, int texA, int texB, int mix, const uint8_t p[4], int rot, uint16_t paintA, uint16_t paintB) {
  Layer l;
  l.model = (uint16_t)model; l.texA = (uint16_t)texA; l.texB = (uint16_t)texB; l.rot = (uint8_t)rot; l.mix = (uint8_t)mix;
  memcpy(l.p, p, 4);
  l.paintA = paintA; l.paintB = paintB;
  return internLayers(&l, 1);
}
uint32_t Registry::withLayer(uint32_t st, const Layer& l) {
  const BlockState& s = state(st);
  if (s.n >= MAX_LAYERS) return 0;
  BlockState n = s;
  n.l[n.n++] = l;
  return intern(n);
}
uint32_t Registry::withoutLayer(uint32_t st, int idx) {
  const BlockState& s = state(st);
  if (idx < 0 || idx >= s.n) return st;
  BlockState n;
  for (int i = 0; i < s.n; i++)
    if (i != idx) n.l[n.n++] = s.l[i];
  n.fixed = s.fixed;
  return intern(n);
}
uint32_t Registry::withFixed(uint32_t st, bool fixed) {
  if (!st) return 0;
  const BlockState& s = state(st);
  if (s.fixed == fixed) return st;
  BlockState n;
  n.n = s.n;
  for (int i = 0; i < s.n; i++) n.l[i] = s.l[i];
  n.fixed = fixed;
  return intern(n);
}
void Registry::resetStates() {
  std::lock_guard<std::mutex> lk(stateMu_);
  {
    std::lock_guard<std::mutex> sl(shapeMu_);
    shapes_.clear();
  }
  stateHash_.clear();
  stateCount_.store(0);
  BlockState air;
  pages_[0].reset(new BlockState[PAGE]);
  pages_[0][0] = air;
  stateCount_.store(1);
  uint64_t h = hash64(&air.n, 1);
  stateHash_[h].push_back(0);
}

uint32_t Registry::internMaterial(const Material& m) {
  uint64_t h = hash64(&m.texA, 2, hash64(&m.texB, 2, hash64(&m.mix, 1, hash64(m.p, 4))));
  if (m.paintA || m.paintB) h = hash64(&m.paintA, 2, hash64(&m.paintB, 2, h));
  std::lock_guard<std::mutex> lk(matMu_);
  auto& bucket = matHash_[h];
  for (uint32_t id : bucket)
    if (material(id) == m) return id;
  uint32_t id = matCount_.load(std::memory_order_relaxed);
  if ((id >> PAGE_BITS) >= MAX_PAGES) return 0;
  if (!matPages_[id >> PAGE_BITS]) matPages_[id >> PAGE_BITS].reset(new Material[PAGE]);
  Material d = m;
  deriveMaterial(d);
  matPages_[id >> PAGE_BITS][id & (PAGE - 1)] = d;
  matCount_.store(id + 1, std::memory_order_release);
  bucket.push_back(id);
  return id;
}

// The texture that covers most of the material gives it its behaviour; half and half (to the 1% the sliders
// show) goes to the simpler, more static one. Colour and light are the share-weighted averages.
void Registry::deriveMaterial(Material& m) const {
  int n = (int)textures_.size();
  for (int k = 0; k < 3; k++) { m.face[k] = m.shaded[k] = m.sunlit[k] = vec3(0, 0, 0); m.cover[k] = 1; m.a2[k] = 1; m.metal[k] = 0; }
  if (n == 0 || m.texA >= n) {
    m.prop = 0; m.shareB = 0; m.albedo = m.emission = m.emitA = m.emitB = vec3(0, 0, 0); m.opacity = 1;
    return;
  }
  int a = m.texA, b = m.texB < n ? m.texB : m.texA;
  const TextureDef &A = textures_[(size_t)a], &B = textures_[(size_t)b];
  // each texture's colours with its paint on (see world/paint.h): its average light, the light it gives and its colour
  // on each side of a block, as the world shader draws them
  const PaintForm fa = paintFormOf(m, 0), fb = paintFormOf(m, 1);
  const bool pa = !fa.identity(), pb = !fb.identity();
  auto lin = [](const PaintForm& f, bool on, vec3 c) { return on ? f.applyLinear(c) : c; };
  auto emit = [&](const TextureDef& T, const PaintForm& f, bool on) {
    return on ? f.applyLinear(T.glowAlbedo.x >= 0 ? T.glowAlbedo : T.albedo) * T.glow : T.emission;
  };
  const vec3 albA = lin(fa, pa, A.albedo), albB = lin(fb, pb, B.albedo);
  m.emitA = emit(A, fa, pa);
  m.emitB = emit(B, fb, pb);
  float faceShare[3];
  float share = mixShares(m, faceShare);
  int pct = mixSharePercent(m, share);
  m.shareB = share;
  m.prop = (uint16_t)(pct > 50 ? b : pct < 50 ? a : (simplerTexture(A, a, B, b) ? a : b));
  bool mixing = m.mix != MIX_NONE && m.mix != MIX_LUMA && m.mix != MIX_TINT && (a != b || m.paintA != m.paintB);
  m.albedo = mixing ? albA * (1 - share) + albB * share : albA;
  m.opacity = mixing ? A.opacity * (1 - share) + B.opacity * share : m.mix == MIX_LUMA ? B.opacity : A.opacity;
  m.emission = mixing ? m.emitA * (1 - share) + m.emitB * share : m.emitA;
  // per side of a block, as the world shader draws the material (materialColor in gfx/shaders.cpp)
  auto gamma = [](uint32_t c) { return vec3((float)(c & 255u), (float)((c >> 8) & 255u), (float)((c >> 16) & 255u)) * (1.0f / 255.0f); };
  auto gam = [&](const PaintForm& f, bool on, uint32_t c) { return on ? f.apply(gamma(c)) : gamma(c); };
  const float amount = m.p[1] / 255.0f;
  for (int k = 0; k < 3; k++) {
    m.a2[k] = A.faceA2[k];
    m.metal[k] = A.faceMetal[k];
    const vec3 faceA = lin(fa, pa, A.faceAlbedo[k]), faceB = lin(fb, pb, B.faceAlbedo[k]);
    const vec3 shadedA = lin(fa, pa, A.faceShaded[k]), shadedB = lin(fb, pb, B.faceShaded[k]);
    if (mixing) {
      // each texture's share of the face, and of what is drawn of it
      float wa = A.faceCover[k] * (1 - faceShare[k]), wb = B.faceCover[k] * faceShare[k];
      m.cover[k] = wa + wb;
      if (wa + wb <= 1e-6f) { wa = 1 - faceShare[k]; wb = faceShare[k]; }
      const float inv = 1.0f / std::max(wa + wb, 1e-6f);
      m.face[k] = (faceA * wa + faceB * wb) * inv;
      m.shaded[k] = (shadedA * wa + shadedB * wb) * inv;
      m.a2[k] = (A.faceA2[k] * wa + B.faceA2[k] * wb) * inv;
      m.metal[k] = (A.faceMetal[k] * wa + B.faceMetal[k] * wb) * inv;
    } else if (m.mix == MIX_LUMA) {
      // the light and dark of B's pattern in A's colour: on the texel's own (gamma) values
      vec3 gb(std::sqrt(faceB.x), std::sqrt(faceB.y), std::sqrt(faceB.z));
      const float l = gb.x * 0.3f + gb.y * 0.59f + gb.z * 0.11f;
      const vec3 meanA = (gamma(A.colors[1]) + gamma(A.colors[2])) * 0.5f;
      vec3 g = gb * (1 - amount) + (pa ? fa.apply(meanA) : meanA) * (l * 2.0f * amount);
      m.face[k] = vec3(g.x * g.x, g.y * g.y, g.z * g.z);
      m.cover[k] = B.faceCover[k];
      m.a2[k] = B.faceA2[k];  // (the surface is the pattern's)
      m.metal[k] = B.faceMetal[k];
      // (B's crevices)
      const vec3 fb2 = B.faceAlbedo[k], sb = B.faceShaded[k];
      m.shaded[k] = vec3(m.face[k].x * (fb2.x > 1e-5f ? sb.x / fb2.x : 1.0f), m.face[k].y * (fb2.y > 1e-5f ? sb.y / fb2.y : 1.0f),
                         m.face[k].z * (fb2.z > 1e-5f ? sb.z / fb2.z : 1.0f));
    } else if (m.mix == MIX_TINT) {
      // A's texels times B's first colour (twice it at full strength): squared, as light is
      vec3 t = gam(fb, pb, B.colors[0]) * (2.0f * amount) + vec3(1 - amount, 1 - amount, 1 - amount);
      t = vec3(t.x * t.x, t.y * t.y, t.z * t.z);
      m.face[k] = vec3(faceA.x * t.x, faceA.y * t.y, faceA.z * t.z);
      m.shaded[k] = vec3(shadedA.x * t.x, shadedA.y * t.y, shadedA.z * t.z);
      m.cover[k] = A.faceCover[k];
    } else {
      m.face[k] = faceA;
      m.shaded[k] = shadedA;
      m.cover[k] = A.faceCover[k];
    }
    // in the sun a crevice is darker by half of what it is out of it (see the world shader's aoS)
    m.sunlit[k] = (m.face[k] + m.shaded[k]) * 0.5f;
  }
}

void Registry::refreshDerived() {
  derivedVersion_.fetch_add(1, std::memory_order_acq_rel);  // (the paints' forms follow the textures' colours)
  {
    std::lock_guard<std::mutex> lk(matMu_);
    uint32_t n = matCount_.load();
    for (uint32_t id = 0; id < n; id++) deriveMaterial(matPages_[id >> PAGE_BITS][id & (PAGE - 1)]);
  }
  std::lock_guard<std::mutex> lk(stateMu_);
  uint32_t n = stateCount_.load();
  for (uint32_t id = 1; id < n; id++) derive(pages_[id >> PAGE_BITS][id & (PAGE - 1)]);
}

vec3 Registry::emissionAt(uint32_t sid, ivec3 cell) const {
  const BlockState& s = state(sid);
  if (!(s.flags & SF_EMIT_VARIES)) return s.emission;
  vec3 e(0, 0, 0);
  for (int i = 0; i < s.n; i++) {
    const Material& M = material(s.mat[i]);
    bool mixing = M.mix != MIX_NONE && M.mix != MIX_LUMA && M.mix != MIX_TINT && (M.texA != M.texB || M.paintA != M.paintB);
    if (!mixing || M.texB >= textures_.size()) { e += M.emission; continue; }
    float sh = blockShare(M, cell);
    e += M.emitA * (1 - sh) + M.emitB * sh;  // (each texture's light with its paint)
  }
  return e;
}
