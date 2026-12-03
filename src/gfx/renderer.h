#pragma once
#include <unordered_map>
#include <vector>
#include <map>
#include "gfx/gl.h"
#include "gfx/draw2d.h"
#include "core/math.h"
#include "mesh/mesher.h"

class Registry;
class Occlusion;

struct Camera {
  vec3 pos;          // world position (voxels)
  float yaw = 0, pitch = 0;
  float fovDeg = 70;
  int w = 1, h = 1;
  float znear = 0.1f, zfar = 6000;
  mat4 view, proj, viewProj;  // view is camera-relative (translation removed)
  Frustum frustum;
  vec3 forward() const { return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)}; }
  void update();
  // world-space ray direction through a screen pixel
  vec3 rayDir(float sx, float sy) const;
};

struct SkyState {
  float time = 0.3f;
  vec3 sunDir{0, 1, 0};
  vec3 sunColor{1, 1, 1};
  vec3 skyZenith, skyHorizon, ambient;
  float daylight = 1;
  void compute(float t);
  vec3 skyColor(vec3 dir) const;  // CPU version for path tracer
};

class LightAtlas {
 public:
  static constexpr int W = 1024;
  int H = 2048;
  GLuint tex = 0;
  void init(int rows);
  int alloc(int texels);           // returns base texel index (row aligned) or -1
  void free(int base, int texels);
  int freeTexels() const { return (H - used_) * W; }
  int totalTexels() const { return H * W; }
  void upload(int base, const uint32_t* data, int count);
  int usedRows() const { return used_; }
 private:
  std::map<int, int> free_;        // start row -> row count
  int used_ = 0;
};

struct ChunkGPU {
  ivec3 pos;
  vec3 origin;     // world position of the mesh origin (chunks: pos*CS; bodies: moving)
  ivec3 texel;     // texel-space origin for procedural textures (bodies keep the texels they had when they detached)
  GLuint vbo = 0, vao[3] = {0, 0, 0}, triVbo = 0, triVao = 0;
  int count[3] = {0, 0, 0};
  int nTris = 0;
  int lightBase = -1, lightCount = 0;
  int detailBase = -1, lightSub = 1;  // N x N light texels per face (block owned by Lighting)
  uint32_t version = 0;
};

struct RenderStats { int chunksDrawn = 0, quads = 0, tris = 0, drawCalls = 0, occluded = 0; };

class Renderer {
 public:
  bool init();
  bool recompileWorld();  // after mods changed the procedural pattern library
  void uploadTexDefs(const Registry& reg);
  // measure the average colour of every texture as drawn (after uploadTexDefs); cached in cachePath
  void measureTextures(Registry& reg, const std::string& cachePath);
  void syncMaterials(const Registry& reg);
  // returns light base (or -1)
  int uploadChunk(const MeshData& md);
  void removeChunk(ivec3 pos);
  // moving meshes (rigid bodies): one entry per 32^3 part, drawn at an arbitrary origin
  int uploadPart(uint64_t key, const MeshData& md, ivec3 texelOrigin, vec3 origin);
  void removePart(uint64_t key);
  void setPartOrigin(uint64_t key, vec3 origin);
  // finer per-face light: faces read sub*sub texels from a separate atlas block (Lighting allocates it)
  void setLightDetail(ivec3 cpos, int base, int sub);
  void setPartLightDetail(uint64_t key, int base, int sub);
  bool hasChunk(ivec3 pos) const { return chunks_.count(pos) != 0; }
  void render(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd);
  const Occlusion* occlusion = nullptr;  // cave culling for world chunks (null: frustum only)
  void renderTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd);
  void renderSky(const Camera& cam, const SkyState& sky);
  // UI icons: draws a block state (rotating) into a pixel rect of the current framebuffer
  void drawStateIcon(Draw2D& d2, Rect r, uint32_t state, float angle, float pitch = 0.5f, bool flat = false);
  void beginIcons(int screenW, int screenH);
  void clearIconCache();
  LightAtlas light;
  RenderStats stats;
  const Registry* reg = nullptr;
  std::unordered_map<ivec3, ChunkGPU, IVec3Hash>& chunks() { return chunks_; }
  GLuint lineProg = 0;
  void drawLines(const Camera& cam, const std::vector<vec3>& pts, Color c);  // world-space line list

 private:
  void bindWorldCommon(GLuint prog, const Camera& cam, const SkyState& sky, float fs, float fe);
  void setupQuadVAO(GLuint vao, GLuint vbo, size_t offsetBytes);
  void setupTriVAO(GLuint vao, GLuint vbo);
  struct Prog { GLuint id = 0; GLint uViewProj, uChunkOffset, uChunkTexel, uLightBase, uLightSub, uDetailBase, uFogColor, uFogStart, uFogEnd, uPass, uFlatLight, uFlatDir, uTime, uCamWorld; };
  void loadProg(Prog& p, GLuint id);
  Prog quadProg_, triProg_;
  Prog opaqueProg_;  // quads of the opaque pass: the world shader without discard, so early depth tests work
  GLuint skyProg_ = 0, skyVao_ = 0;
  GLuint texDef_ = 0, matTex_ = 0, images_ = 0;
  GLuint noise_ = 0;  // 64^3 random lattice values: value noise in one filtered fetch (see vn in shaders.cpp)
  int matRows_ = 0;
  uint32_t matUploaded_ = 0;
  std::unordered_map<ivec3, ChunkGPU, IVec3Hash> chunks_;
  std::unordered_map<uint64_t, ChunkGPU> parts_;
  bool buildGPU(ChunkGPU& g, const MeshData& md);
  void freeGPU(ChunkGPU& g);
  struct IconMesh { GLuint vbo = 0, vao[3] = {0, 0, 0}, triVbo = 0, triVao = 0; int count[3] = {0, 0, 0}; int nTris = 0; };
  std::unordered_map<uint32_t, IconMesh> icons_;
  int screenW_ = 1, screenH_ = 1;
  GLuint lineVao_ = 0, lineVbo_ = 0;
  double time_ = 0;
};
