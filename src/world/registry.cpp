#include "world/registry.h"
#include "core/util.h"
#include "world/mixshare.h"
#include <cstring>
#include <algorithm>
#include <cmath>

Registry* g_reg = nullptr;

const char* kPatternNames[PAT_COUNT] = {
    "solid", "noise", "stone", "speckle", "strata", "dirt", "grass", "sand", "gravel", "planks", "bark",
    "rings", "leaves", "bricks", "cobble", "tiles", "metal", "glass", "ore", "lamp", "crystal", "water",
    "lava", "fire", "smoke", "fabric", "ice", "marble", "moss", "plant", "flower", "image"};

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
  BlockState air;
  intern(air);
  Material m;
  internMaterial(m);
}

void Registry::clearContent() {
  textures_.clear();
  models_.clear();
  texByName_.clear();
  modelByName_.clear();
  reactions.clear();
  images.clear();
  customPatterns.clear();
}

static float lum(vec3 c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }

// light given by a texture: its average colour times its glow (an old style colour sets the same brightness)
void Registry::finishTexture(TextureDef& t) const {
  if (t.emitLegacy.x + t.emitLegacy.y + t.emitLegacy.z > 0) t.glow = lum(t.emitLegacy) / std::max(lum(t.albedo), 0.02f);
  t.emission = t.albedo * t.glow;
}

void Registry::setAlbedo(int id, vec3 albedo, float opacity) {
  if (id < 0 || id >= (int)textures_.size()) return;
  textures_[(size_t)id].albedo = albedo;
  textures_[(size_t)id].opacity = textures_[(size_t)id].alpha == AlphaMode::Translucent ? std::clamp(opacity, 0.0f, 1.0f) : 1.0f;
  finishTexture(textures_[(size_t)id]);
}

int Registry::addTexture(TextureDef t) {
  // albedo from weighted palette
  const float w[4] = {0.4f, 0.3f, 0.2f, 0.1f};
  vec3 a(0, 0, 0);
  for (int i = 0; i < 4; i++) a += srgbToLin(t.colors[i]) * w[i];
  t.albedo = a;
  t.opacity = t.alpha == AlphaMode::Translucent ? 0.5f : 1.0f;  // (until the renderer measures it)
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
    for (auto& p : m.polys) {
      float y;
      if (polyHeightAt(p, x, z, y)) ys.push_back(y);
    }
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

void Registry::finalizeModel(ModelDef& m) {
  m.full = m.polys.empty() && m.boxes.size() == 1 && m.boxes[0].a[0] <= 0 && m.boxes[0].a[1] <= 0 && m.boxes[0].a[2] <= 0 &&
           m.boxes[0].b[0] >= 16 && m.boxes[0].b[1] >= 16 && m.boxes[0].b[2] >= 16;
  m.solid = m.boxes;
  polySolid(m, m.solid);
  // volume: count the 1/16 cells covered by the solid (overlapping boxes counted once)
  {
    static thread_local std::vector<uint8_t> grid;
    grid.assign(4096, 0);
    for (auto& b : m.solid)
      for (int y = std::max(0, (int)std::floor(b.a[1])); y < std::min(16, (int)std::ceil(b.b[1])); y++)
        for (int z = std::max(0, (int)std::floor(b.a[2])); z < std::min(16, (int)std::ceil(b.b[2])); z++)
          for (int x = std::max(0, (int)std::floor(b.a[0])); x < std::min(16, (int)std::ceil(b.b[0])); x++) grid[(size_t)((y * 16 + z) * 16 + x)] = 1;
    int n = 0;
    for (uint8_t g : grid) n += g;
    m.volume = n / 4096.0f;
  }
  if (m.collision.empty() && m.collide) m.collision = m.solid;
  if (!m.collide) m.collision.clear();
  for (int r = 0; r < 24; r++) {
    m.rotCollision[r].clear();
    for (auto& b : m.collision) {
      vec3 p0 = rotatePoint16(r, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(r, vec3(b.b[0], b.b[1], b.b[2]));
      m.rotCollision[r].push_back({{std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::min(p0.z, p1.z)},
                                   {std::max(p0.x, p1.x), std::max(p0.y, p1.y), std::max(p0.z, p1.z)}});
    }
  }
}

int Registry::addModel(ModelDef m) {
  finalizeModel(m);
  auto it = modelByName_.find(m.name);
  if (it != modelByName_.end()) { models_[(size_t)it->second] = m; return it->second; }
  int id = (int)models_.size();
  modelByName_[m.name] = id;
  models_.push_back(std::move(m));
  return id;
}
int Registry::textureId(const std::string& n) const { auto it = texByName_.find(n); return it == texByName_.end() ? -1 : it->second; }
int Registry::modelId(const std::string& n) const { auto it = modelByName_.find(n); return it == modelByName_.end() ? -1 : it->second; }

void Registry::resolveWellKnown() {
  texWater = textureId("water");
  texLava = textureId("lava");
  texFire = textureId("fire");
  texSmoke = textureId("smoke");
  texSteam = textureId("steam");
  texStone = textureId("stone");
  texAsh = textureId("ash");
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

// face f fully covered by a box of the (unrotated) model?
static uint8_t modelCover(const ModelDef& m) {
  uint8_t c = 0;
  for (auto& b : m.boxes) {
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
static void layerContacts(const ModelDef& m, int rot, uint16_t out[6]) {
  for (const ModelBox& b : m.boxes) {
    vec3 p0 = rotatePoint16(rot, vec3(b.a[0], b.a[1], b.a[2])), p1 = rotatePoint16(rot, vec3(b.b[0], b.b[1], b.b[2]));
    vec3 mn(std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::min(p0.z, p1.z)), mx(std::max(p0.x, p1.x), std::max(p0.y, p1.y), std::max(p0.z, p1.z));
    for (int f = 0; f < 6; f++) {
      int a = f >> 1, u, v;
      faceAxes(f, u, v);
      bool touches = (f & 1) ? mn[a] <= 0.01f : mx[a] >= 15.99f;
      if (touches) out[f] |= rectMask(mn[u], mx[u], mn[v], mx[v]);
    }
  }
  for (const ModelPoly& p : m.polys) {
    vec3 v[4];
    for (int i = 0; i < p.n; i++) v[i] = rotatePoint16(rot, p.v[i]);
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

// How much of each colour passes through a translucent surface: the light that goes through its clear part plus
// what its coloured part lets through, the hue of its average colour (darker colours let less through). Volumes
// (water, smoke) take a little of that per voxel.
static vec3 transmittance(vec3 albedo, float opacity, bool volume) {
  float mx = std::max(std::max(albedo.x, albedo.y), std::max(albedo.z, 1e-3f));
  vec3 filter = albedo * (std::min(1.0f, 0.35f + mx) / mx);
  float k = volume ? 0.35f * opacity : std::sqrt(opacity);
  vec3 t = vec3(1, 1, 1) * (1 - k) + filter * k;
  if (volume) t = t * (1.0f - 0.05f * opacity);
  return vec3(std::clamp(t.x, 0.0f, 1.0f), std::clamp(t.y, 0.0f, 1.0f), std::clamp(t.z, 0.0f, 1.0f));
}

void Registry::derive(BlockState& s) {
  s.cover = s.coverAny = 0;
  for (int f = 0; f < 6; f++) s.contact[f] = 0;
  s.colBot = 16; s.colTop = 0;
  s.bonds = false;
  s.flags = 0;
  s.physics = Physics::None;
  s.emission = vec3(0, 0, 0);
  s.glowLayers = 0;
  s.albedo = vec3(0, 0, 0);
  s.tint = vec3(1, 1, 1);
  s.tintVolume = false;
  for (int i = 0; i < s.n; i++) {
    const Layer& L = s.l[i];
    if (L.model >= models_.size() || L.texA >= textures_.size()) continue;
    const ModelDef& m = models_[L.model];
    const TextureDef& ta = textures_[L.texA];
    const TextureDef& tb = textures_[L.texB < textures_.size() ? L.texB : L.texA];
    Material mat;
    mat.texA = L.texA; mat.texB = L.texB < textures_.size() ? L.texB : L.texA; mat.mix = L.mix;
    memcpy(mat.p, L.p, 4);
    s.mat[i] = internMaterial(mat);
    const Material& M = material(s.mat[i]);
    // behaviour comes from the texture that covers most of the layer (sand falls, water flows, wood burns)
    s.ptex[i] = M.prop < textures_.size() ? M.prop : L.texA;
    const TextureDef& tp = textures_[s.ptex[i]];
    bool mixing = L.mix != MIX_NONE && L.mix != MIX_LUMA && L.mix != MIX_TINT;
    AlphaMode am = L.mix == MIX_LUMA ? tb.alpha : ta.alpha;  // luma shows B's pattern (in A's colour)
    if (mixing && (int)tb.alpha > (int)am) am = tb.alpha;
    s.alpha[i] = am;
    uint8_t mc = modelCover(m), rc = 0;
    for (int f = 0; f < 6; f++)
      if (mc & (1 << f)) rc |= (uint8_t)(1 << rotateFace(L.rot, f));
    s.coverAny |= rc;
    if (am == AlphaMode::Opaque) s.cover |= rc;
    if (am == AlphaMode::Translucent) s.flags |= SF_TRANSLUCENT;
    if (am == AlphaMode::Cutout) s.flags |= SF_CUTOUT;
    // light blocking: opaque geometry, and cutout geometry with real volume (leaves); thin cutout plants and
    // translucent layers let light through. The tracer intersects the exact model shape.
    if (am == AlphaMode::Opaque || (am == AlphaMode::Cutout && m.collide && m.volume > 0.02f)) s.flags |= SF_SOLID_LIGHT;
    bool fluid = tp.physics == Physics::Liquid || tp.physics == Physics::Gas || tp.physics == Physics::Fire;
    if (m.collide && !fluid) s.flags |= SF_COLLIDE;
    bool solidMatter = tp.physics == Physics::None;
    if (solidMatter) {
      s.bonds = true;
      layerContacts(m, L.rot, s.contact);
    }
    if (m.collide && !fluid) {
        for (const ModelBox& cb : m.rotCollision[L.rot]) {
          s.colBot = (uint8_t)std::min<int>(s.colBot, (int)std::floor(cb.a[1]));
          s.colTop = (uint8_t)std::max<int>(s.colTop, (int)std::ceil(cb.b[1]));
        }
    }
    // light: the average colour of the glowing faces times their glow, every layer adds its own
    if (M.emission.x + M.emission.y + M.emission.z > 0) {
      s.flags |= SF_EMISSIVE;
      s.glowLayers |= (uint8_t)(1u << i);
      s.emission += M.emission;
      if (mixing && M.texA != M.texB && length(ta.emission - tb.emission) > 1e-6f) s.flags |= SF_EMIT_VARIES;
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
    if (L.model < models_.size() && models_[L.model].full && s.cover == 63) s.flags |= SF_FULL_OPAQUE;
    if (L.texA < textures_.size()) {
      s.physics = textures_[s.ptex[0]].physics;
      if (s.physics == Physics::Liquid) s.flags |= SF_LIQUID;
    }
  }
}

uint32_t Registry::intern(const BlockState& in) {
  BlockState s;
  s.n = in.n;
  for (int i = 0; i < in.n; i++) s.l[i] = in.l[i];
  uint64_t h = hash64(&s.n, 1);
  h = hash64(s.l, sizeof(Layer) * s.n, h);
  std::lock_guard<std::mutex> lk(stateMu_);
  auto& bucket = stateHash_[h];
  for (uint32_t id : bucket) {
    const BlockState& o = state(id);
    if (o.n != s.n) continue;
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
uint32_t Registry::simple(int model, int tex, int rot) {
  Layer l;
  l.model = (uint16_t)model; l.texA = l.texB = (uint16_t)tex; l.rot = (uint8_t)rot;
  return internLayers(&l, 1);
}
uint32_t Registry::mixed(int model, int texA, int texB, int mix, const uint8_t p[4], int rot) {
  Layer l;
  l.model = (uint16_t)model; l.texA = (uint16_t)texA; l.texB = (uint16_t)texB; l.rot = (uint8_t)rot; l.mix = (uint8_t)mix;
  memcpy(l.p, p, 4);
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
  return intern(n);
}
void Registry::resetStates() {
  std::lock_guard<std::mutex> lk(stateMu_);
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
  if (n == 0 || m.texA >= n) { m.prop = 0; m.shareB = 0; m.albedo = m.emission = vec3(0, 0, 0); m.opacity = 1; return; }
  int a = m.texA, b = m.texB < n ? m.texB : m.texA;
  const TextureDef &A = textures_[(size_t)a], &B = textures_[(size_t)b];
  float share = mixShareB(m);
  int pct = mixSharePercent(m, share);
  m.shareB = share;
  m.prop = (uint16_t)(pct > 50 ? b : pct < 50 ? a : (simplerTexture(A, a, B, b) ? a : b));
  bool mixing = m.mix != MIX_NONE && m.mix != MIX_LUMA && m.mix != MIX_TINT && a != b;
  m.albedo = mixing ? A.albedo * (1 - share) + B.albedo * share : A.albedo;
  m.opacity = mixing ? A.opacity * (1 - share) + B.opacity * share : m.mix == MIX_LUMA ? B.opacity : A.opacity;
  m.emission = mixing ? A.emission * (1 - share) + B.emission * share : A.emission;
}

void Registry::refreshDerived() {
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
    bool mixing = M.mix != MIX_NONE && M.mix != MIX_LUMA && M.mix != MIX_TINT && M.texA != M.texB;
    if (!mixing || M.texB >= textures_.size()) { e += M.emission; continue; }
    const TextureDef &A = textures_[M.texA], &B = textures_[M.texB];
    float sh = blockShare(M, cell);
    e += A.emission * (1 - sh) + B.emission * sh;
  }
  return e;
}
