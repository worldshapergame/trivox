#pragma once
#include <unordered_map>
#include <deque>
#include <vector>
#include <map>
#include <functional>
#include <memory>
#include "gfx/gl.h"
#include "gfx/worldgrid.h"
#include "lod/lodmesh.h"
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
  vec3 sunDir{0, 1, 0};    // the light that casts shadows: the sun while it is up, then the moon
  vec3 sunColor{1, 1, 1};  // its light (0 when neither is up)
  vec3 skyZenith, skyHorizon, ambient;
  vec3 glow{0.003f, 0.0035f, 0.005f};  // the night sky's own light (stars, airglow, moonlit air): its least radiance
  float daylight = 1;
  vec3 sunPos{0, 1, 0}, moonDir{0, -1, 0};  // where the sun and the moon are
  float moonPhase = 0.5f;   // 0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter
  float moonBright = 0;     // its light now, 1 = a full moon high up
  // t: time of day (0 midnight, 0.25 sunrise, 0.5 noon); phase: the moon's
  void compute(float t, float phase = 0.5f);
  vec3 skyColor(vec3 dir) const;  // CPU version for path tracer
};
// the moon's phase on a world's day count (and time of day): a full cycle every 29.53 days, a new world starting
// two days before a full moon
inline float moonPhaseAt(double days) {
  double p = (days + 12.3) / 29.530588;
  return (float)(p - std::floor(p));
}

class LightAtlas {
 public:
  static constexpr int W = 1024;
  int H = 2048;
  GLuint tex = 0;
  bool rg = false;                 // two channels (LOD tiles: sun and sky visibility)
  void init(int rows, bool twoChannels = false, int maxRows = 0);  // maxRows > rows: grows when full (alloc)
  void initQuads(int rows);        // RGBA32UI: 16-byte quads (LOD tiles)
  void uploadQuads(int base, const void* data, int count);
  // returns base texel index (row aligned) or -1. With pages (setMaxPages), a block that finds no room in the first
  // page grown as far as it may goes to the next: its base says which page in the bits from kPageShift up, and where
  // it starts there below them (pageOf, inPage). The shaders read a page with its own base (bound per draw: texOf).
  int alloc(int texels, bool grow = false);
  void free(int base, int texels);
  int freeTexels() const { return (H - used_) * W; }  // (of the first page)
  int totalTexels() const { return H * W; }
  void upload(int base, const uint32_t* data, int count);
  void uploadRG(int base, const uint16_t* data, int count);
  int usedRows() const;            // of every page
  int failed = 0;                  // allocations that found no room
  int maxRows() const { return maxRows_ * maxPages_; }
  static constexpr int kPageShift = 24;  // (a page holds at most 2^24 texels: 16384 rows)
  void setMaxPages(int n) { maxPages_ = std::max(1, n); }
  int pages() const { return 1 + (int)more_.size(); }
  static int pageOf(int base) { return base >> kPageShift; }
  static int inPage(int base) { return base & ((1 << kPageShift) - 1); }
  GLuint texOf(int page) const { return page <= 0 || page > (int)more_.size() ? tex : more_[(size_t)page - 1]->tex; }
  size_t bytes() const;            // of every page's texture
 private:
  int allocHere(int texels, bool grow);
  bool growTo(int rows);           // a taller texture, the old rows copied over on the GPU
  int maxRows_ = 0, maxPages_ = 1;
  std::map<int, int> free_;        // start row -> row count
  int used_ = 0;
  std::vector<std::unique_ptr<LightAtlas>> more_;  // pages after the first (each with one page)
};

struct ChunkGPU {
  ivec3 pos;
  vec3 origin;     // world position of the mesh origin (chunks: pos*CS; bodies: moving)
  ivec3 texel;     // texel-space origin for procedural textures (bodies keep the texels they had when they detached)
  GLuint vbo = 0, vao[3] = {0, 0, 0}, triVbo = 0, triVao = 0;
  int count[3] = {0, 0, 0};
  int nTris = 0;
  int lightBase = -1, lightCount = 0;
  int dirBase = -1;                   // where each face's light comes from: a texel a face (see lightDirOffset)
  int detailBase = -1, lightSub = 1;  // N x N light texels per face (block owned by Lighting)
  int greedy = 0;  // its first `greedy` faces are block faces: (N+1)^2 light corners each (see lighting.h)
  // it has opaque faces whose texture stands out at Parallax (a height shape: bricks, tiles, boards, panels); the
  // others are drawn by a program without it (opaqueShadedProg_)
  bool relief = false;
  uint32_t version = 0;
  // its translucent quads, kept to be drawn back to front: put in order again as the camera moves (sortedAt: the
  // camera relative to the origin at the last sort)
  std::vector<QuadInst> trans;
  vec3 sortedAt{1e9f, 1e9f, 1e9f};
  // a turned body's part: drawn turned by q about `pivot` (mesh space), which lies at `origin` in the world
  bool turned = false;
  vec4 q{0, 0, 0, 0};
  vec3 pivot{0, 0, 0};
  // the world box it may cover, from the camera's point of view (relative to cam): culling
  void bounds(vec3 cam, vec3& mn, vec3& mx) const {
    if (!turned) { mn = origin - cam; mx = mn + vec3(CS, CS, CS); return; }
    vec3 c = origin + qrot(q, vec3(CS / 2, CS / 2, CS / 2) - pivot) - cam;
    const float r = CS * 0.8661f;
    mn = c - vec3(r, r, r);
    mx = c + vec3(r, r, r);
  }
  // a world point in mesh space (sorting the translucent quads of a turned part)
  vec3 toMesh(vec3 w) const { return turned ? qrot(qinv(q), w - origin) + pivot : w - origin; }
};

struct RenderStats { int chunksDrawn = 0, quads = 0, tris = 0, drawCalls = 0, occluded = 0, lodTiles = 0, lodQuads = 0, lodDraws = 0, lodRuns = 0; };

// one LOD tile on the GPU: coarse voxels of size `scale`, its quads in a quad texture. Per pass (LOD_FLAT and
// LOD_CARD: a colour and a light value per face cell; LOD_MATERIAL and LOD_CLEAR: by the world shaders)
struct LodGPU {
  int page = -1, quadBase = -1, quadCount = 0;  // where its quads are (Renderer::lodQuads_)
  uint32_t group[LOD_PASSES][LOD_GROUPS + 1] = {};  // per pass: where each group of quads starts (see lodGroup)
  LodLayers layers[2];                          // flat and material: where the layers of the faces up and down end
  int count[LOD_PASSES] = {};
  int lightPage = -1, lightBase = -1, lightCount = 0;  // where its light and colours are (lodLight_, lodColor_)
  vec3 origin;     // world position of the tile's corner (voxels)
  float scale = 2;
  ivec3 texel;     // texture origin (coarse cells * 16)
  vec3 bmin, bmax; // world bounds of its faces
};
// what to draw of a LOD tile this frame
struct LodDraw {
  const LodGPU* g;
  uint8_t octMask;    // the eighths of the tile no finer terrain covers
  uint8_t faces[8];   // per eighth: the face directions (bits in DIRS order) that can face the camera
  uint8_t seams[8];   // per eighth: the directions in which a different level is drawn next to it (seam faces show)
  float dist;
};

class Renderer {
 public:
  bool init();
  bool recompileWorld();  // after mods changed the procedural pattern library
  // surface depth (0 flat, 1 relief shading, 2 and parallax), a texture channel to show instead of the lit world
  // (0 none, 1 colour, 2 roughness, 3 metal, 4 height, 5 normal) and reflections of the world (0 off, 1 near, 2 far:
  // how far smooth surfaces follow their reflected rays; with surface depth only); recompiles the world programs
  void setSurface(int relief, int debug, int reflect = 0);
  bool reflections() const { return reflect_ > 0 && relief_ > 0 && worldReady_; }
  int surfaceRelief() const { return relief_; }
  // the blocks around the camera that reflections trace (Game brings it up to date before drawing)
  WorldGrid grid;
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
  void setPartXform(uint64_t key, vec3 origin, vec4 q, vec3 pivot);
  // finer per-face light: faces read sub*sub texels from a separate atlas block (Lighting allocates it)
  void setLightDetail(ivec3 cpos, int base, int sub);
  void setPartLightDetail(uint64_t key, int base, int sub);
  bool hasChunk(ivec3 pos) const { return chunks_.count(pos) != 0; }
  void render(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd);
  // lights that move (glowing bodies, explosions): up to kMaxDyn, nearest / brightest first, drawn without shadows
  struct DynLight { vec3 pos; vec3 col; float reach; };
  static constexpr int kMaxDyn = 8;
  void setDynLights(const std::vector<DynLight>& v) { dyn_ = v; if (dyn_.size() > (size_t)kMaxDyn) dyn_.resize(kMaxDyn); }
  // LOD on: world chunks are drawn only where this says (where they cover a whole eighth of a level-1 tile)
  std::function<bool(ivec3)> chunkVisible;
  // ---- LOD tiles (distant terrain)
  bool uploadLod(uint64_t key, const LodMesh& m, vec3 origin, float scale);  // false: no room for its light
  void updateLodLight(uint64_t key, const std::vector<uint16_t>& light);
  void removeLod(uint64_t key);
  const LodGPU* lod(uint64_t key) const { auto it = lod_.find(key); return it == lod_.end() ? nullptr : &it->second; }
  size_t lodCount() const { return lod_.size(); }
  // opaque and cutout faces of the given tiles (nearest first)
  void renderLod(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, const std::vector<LodDraw>& draws);
  // their water and glass, farthest first; zMin: draw only what lies beyond this distance along the view
  void renderLodTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, const std::vector<LodDraw>& draws, float zMin);
  // the part of the depth buffer the next draws use (two depth ranges in one frame, see Game::frame)
  void setDepthRange(float n, float f) { g_glx.setDepthRange(n, f); }
  bool hasDepthRange() const { return g_glx.depthRangef || g_glx.depthRange; }
  void beginFrame() { stats = RenderStats(); }
  size_t lodQuadBytes() const { return lodQuadPages_.size() * (size_t)LightAtlas::W * kLodQuadRows * 16; }
  // The light of LOD tiles (sun and sky visibility per coarse face, two bytes a texel) lies in pages: textures of
  // a size every device has, of which another is made when the tiles need it, up to lodLightMaxPages_. Every page
  // has a second texture of the same size beside it with the colour of each face (two bytes a texel too).
  static constexpr int kLodTexelBytes = 4;  // light and colour of a face cell
  size_t lodLightFree() const;            // texels still to be had, in the pages there are and those that may be made
  size_t lodLightBytes(bool used) const;  // bytes in use, or of the pages there are (light and colour)
  int lodLightPages() const { return (int)lodLight_.size(); }
  float exposure = 1.0f;  // auto exposure: light is multiplied by it before tone mapping (world, sky, fog)
  float seaTop = 0;  // height of the sea's surface (voxels): LOD tiles draw it there at every level
  // Where the chunks are, coarse distant terrain (levels 2 and up) is not drawn: a cylinder around the camera
  // (radius in voxels, < 0 none) and the heights it spans (world voxels). While finer levels are still on their way
  // a coarse cell's ground or sea surface can stand above the real ground, even above the camera.
  float lodClipR = -1, lodClipY0 = 0, lodClipY1 = 0;
  const Occlusion* occlusion = nullptr;  // cave culling for world chunks (null: frustum only)
  void renderTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd);
  void sortTranslucent(ChunkGPU& g, vec3 camRel);
  void renderSky(const Camera& cam, const SkyState& sky);  // after the opaque world: fills what nothing covers
  // UI icons: draws a block state (rotating) into a pixel rect of the current framebuffer
  void drawStateIcon(Draw2D& d2, Rect r, uint32_t state, float angle, float pitch = 0.5f, bool flat = false);
  void beginIcons(int screenW, int screenH);
  void clearIconCache();
  // A block of a few cells (a turned or resized block comes in pieces; cells relative to the block's own) seen from
  // a fixed angle in a UI rect, with line lists drawn over it in the same view
  using CellList = std::vector<std::pair<ivec3, uint32_t>>;
  struct IconLines { std::vector<vec3> pts; Color color; };
  // An orthographic view turned by yaw and pitch, framed as tightly as the points allow (what the block really
  // fills, not a sphere around it): as big as the rect takes without anything poking out
  struct IconView {
    mat4 rot;                      // the turn (world -> view, before the frame)
    float cx = 0, cy = 0;          // the framed middle, in view units
    float ew = 1, eh = 1, depth = 4;  // half width and height of what the rect shows; depth either way
    vec3 view(vec3 p) const { vec4 q = rot * vec4(p.x, p.y, p.z, 1.0f); return vec3(q.x, q.y, q.z); }
    mat4 viewProj() const { return mat4::ortho(cx - ew, cx + ew, cy - eh, cy + eh, -depth, depth) * rot; }
  };
  static IconView fitIconView(const std::vector<vec3>& pts, float yaw, float pitch, float aspect, float margin);
  void drawCellsIcon(Draw2D& d2, Rect r, const CellList& cells, const IconView& view, const std::vector<IconLines>& lines);
  // What a ghost (a preview of what an action will do) looks like: its pattern says what will happen, never a colour
  // (colours belong to the commands): place, a soft light rising through it; break, slow stripes sliding across;
  // stamp, a gentle breathing. They stand still with motion false (the settings' Reduce motion).
  enum class GhostLook : int { Plain = 0, Place = 1, Break = 2, Stamp = 3 };
  // the same cells in the world with the block's own cell at `at`, see-through with plain light (placement ghost)
  void drawGhost(const Camera& cam, const CellList& cells, ivec3 at, float alpha, GhostLook look = GhostLook::Plain,
                 bool motion = true);
  // Outlines of what an action touches (seg: a pair of points a segment), px pixels wide strips facing the camera (GL
  // lines are one pixel on phones): white on a dark edge, so they show on any background, and faint where something
  // is in front of them. Solid (place), Dashed and marching (break, carve, erase), Double (stamp).
  enum class OutlineLook : int { Solid, Dashed, Double };
  void drawOutline(const Camera& cam, const std::vector<vec3>& seg, OutlineLook look, float px, float alpha = 1.0f,
                   bool motion = true, bool xray = true);
  // the segments of a box's corners only (a selection): each edge's ends, a quarter of it (3 voxels at most)
  static void bracketSegments(vec3 lo, vec3 hi, std::vector<vec3>& out);
  static void boxSegments(vec3 lo, vec3 hi, std::vector<vec3>& out);  // its 12 edges
  void drawLinesVP(const mat4& viewProj, const std::vector<vec3>& pts, Color c);
  // Face light: every chunk's plain light (one value per face, corners for block faces) in `light`, which grows
  // as more chunks need it, and the finer light detail blocks of the nearest chunks in `detail`, whose fixed size
  // is the detail budget. Kept apart so detail can never take the room a chunk needs for its light at all.
  LightAtlas light, detail;
  RenderStats stats;
  // tests: the clock the animations run by stands at this (below 0: it runs), and of a distant tile every quad of
  // the eighths wanted is drawn, also those that cannot face the camera (the picture has to be the same)
  double testClock = -1;
  bool lodWhole = false;
  const Registry* reg = nullptr;
  std::unordered_map<ivec3, ChunkGPU, IVec3Hash>& chunks() { return chunks_; }
  std::vector<uint64_t> partKeys() const {
    std::vector<uint64_t> k;
    for (auto& kv : parts_) k.push_back(kv.first);
    return k;
  }
  GLuint lineProg = 0;
  // world-space line list (xray: seen through what is in front of it too)
  void drawLines(const Camera& cam, const std::vector<vec3>& pts, Color c, bool xray = false);
  // simple shaded triangles (other players): position, normal, colour; lit by the sun and the sky
  struct SolidVert { vec3 p, n; uint32_t rgba; };
  void drawSolid(const Camera& cam, const SkyState& sky, const std::vector<SolidVert>& tris);
  // Particles (explosions), positions relative to the camera, colours linear and lit (exposure and tone mapping
  // here). cubes: little tumbling cubes (size: edge, q: their turn); blended: soft puffs drawn over what is behind
  // them in the given order (smoke, dust); added: puffs that add light (fire, sparks). Puffs: size is the radius,
  // q.x the puff's turn, q.y how hard its edge is (0 soft and ragged, 1 a hard dot), q.z a seed for its shape, q.w its
  // height over its width.
  struct ParticleInst { vec3 pos; float size; vec4 col; vec4 q; };
  void drawParticles(const Camera& cam, const SkyState& sky, const std::vector<ParticleInst>& cubes,
                     const std::vector<ParticleInst>& blended, const std::vector<ParticleInst>& added);

 private:
  void bindWorldCommon(GLuint prog, const Camera& cam, const SkyState& sky, float fs, float fe);
  void setupQuadVAO(GLuint vao, GLuint vbo, size_t offsetBytes);
  void setupTriVAO(GLuint vao, GLuint vbo);
  struct Prog {
    GLuint id = 0;
    GLint uViewProj, uChunkOffset, uChunkTexel, uLightBase, uLightSub, uDetailBase, uFogColor, uFogStart, uFogEnd, uPass, uFlatLight, uFlatDir, uTime, uCamWorld;
    GLint uScale, uLodLight, uSunDir, uSunCol, uAmb, uCamFwd, uZMin, uCamRel, uSeaRel, uRuns, uGreedy, uExposure, uClip, uGhost, uGhostKind;
    GLint uZenith = -1, uHorizon = -1;
    GLint uVoxCam = -1, uVoxFrac = -1, uVoxLo = -1, uVoxHi = -1, uVoxSteps = -1;
    GLint uBodyQ = -1, uPivot = -1, uDynN = -1, uDynPos = -1, uDynCol = -1, uDirBase = -1;
    bool turnSet = false;  // uBodyQ / uPivot hold a turn (set back to none before drawing anything else)
  };
  void setTurn(Prog& p, const ChunkGPU& g);
  void setDyn(Prog& p, vec3 cam);
  void setSky(Prog& p, const SkyState& sky);  // the sun, sky and ambient light a world program lights and reflects
  void setVox(Prog& p, vec3 cam);             // where the blocks reflections trace are (none: no tracing)
  std::vector<DynLight> dyn_;
  // Meshes are placed relative to an anchor, the camera position snapped to 1024 voxels, instead of the camera
  // itself: every vertex position is then exact, so meshes that share an edge put it on exactly the same pixels
  // (no hairline cracks between chunks or LOD tiles). The camera's offset from the anchor goes into the matrix.
  struct Anchored { vec3 anchor, rel; mat4 viewProj; };
  static Anchored anchored(const Camera& cam);
  void setCamera(Prog& p, const Anchored& a);
  void noLight(Prog& p, bool on);
  // a chunk's light: its page of `light` bound (when another is), and where its block and its light directions
  // start in that page
  void setChunkLight(Prog& p, const ChunkGPU& g);
  int lightBound_ = 0;  // the page of `light` on texture unit 2 (-1: something else)
  void loadProg(Prog& p, GLuint id);
  Prog quadProg_, triProg_;
  // the ghost's (drawGhost): the same, with its pattern (GHOST), which the world's programs leave out
  Prog ghostQuadProg_, ghostTriProg_;
  Prog opaqueProg_;  // quads of the opaque pass: the world shader without discard, so early depth tests work
  // At Parallax, the same for chunks where nothing stands out (no texture with a height shape within its reach): its
  // code alone makes the whole program hold more registers (Mali spills them to memory), which every pixel paid for
  Prog opaqueShadedProg_;
  GLuint skyProg_ = 0, skyVao_ = 0;
  GLuint texDef_ = 0, matTex_ = 0, images_ = 0;
  GLuint noise_ = 0;  // 64^3 random lattice values: value noise in one filtered fetch (see vn in shaders.cpp)
  int matRows_ = 0;
  int relief_ = 0, texDebug_ = 0, reflect_ = 0;
  bool worldReady_ = false;
  uint32_t matUploaded_ = 0;
  // Colours on blocks: a coloured texture is drawn as a copy of its definition with its four colours coloured on the
  // CPU (paintReference, as an image editor works the mode on each; with a mod image, each of its pixels too), under
  // an id of its own after the textures' (and a layer of its own after the images'). Its row also says how far its id
  // is from its texture's, so its pattern has the same seed (texColor): the same pattern in its colours, and a
  // coloured texel costs the world shader nothing more. Made as materials come; coloured again, under the same ids,
  // when the textures' average colours change (Registry::derivedVersion: Paint, Hue and Saturation work against them).
  std::vector<uint8_t> texDefBytes_;                // uTexDef's rows: the textures, then the copies
  std::vector<uint32_t> imagePx_;                   // uImages' layers: the images, then the copies'
  int texDefRows_ = 0, imageLayers_ = 0;            // allocated on the GPU
  int baseTex_ = 0, baseImages_ = 0, maxTexDefRows_ = 0;
  std::unordered_map<uint32_t, uint16_t> painted_;  // texture | paint << 16 -> its copy's id
  struct PaintedTex { uint16_t tex, paint; int16_t layer; };  // (layer: its image's copy, -1 none)
  std::vector<PaintedTex> paintedList_;             // the copies, by id - baseTex_
  uint32_t paintVersion_ = 0;
  bool paintedFull_ = false;                        // (said once)
  // the id texture tex is drawn under with paint on it: its own with none, its copy (made if new), or its own again
  // past what the GPU holds (said once); image: set when a new copy took a new image layer
  uint16_t paintedTex(const Registry& r, uint16_t tex, uint16_t paint, bool& image);
  void paintCopy(const Registry& r, size_t copy);   // colours copy's row (and its image layer)
  void uploadTexDefRows(int from, bool images);     // uTexDef from that row on (all, larger, when outgrown); uImages
  std::unordered_map<ivec3, ChunkGPU, IVec3Hash> chunks_;
  std::unordered_map<uint64_t, ChunkGPU> parts_;
  std::unordered_map<uint64_t, LodGPU> lod_;
  static constexpr int kLodQuadRows = 512;          // a page of LOD quads: 512 x 1024 quads (8 MB)
  std::vector<std::unique_ptr<LightAtlas>> lodQuadPages_;
  std::vector<std::unique_ptr<LightAtlas>> lodLight_;
  std::vector<GLuint> lodColor_;                    // per page of light: the colours of the same face cells
  int lodLightRows_ = 4096, lodLightMaxPages_ = 1;
  void addLodLightPage();
  bool freeLod(uint64_t key);  // gives a tile's quads and light back; false when there is no such tile
  void dropEmptyLodLight();    // pages of light at the end that hold nothing are given back (the first one stays)
  Prog lodProg_;                                    // LOD tiles by the world shader: quads read from the quad texture
  Prog lodFlatProg_, lodFlatClipProg_;              // ...and drawn flat (without and with the discard of coarse tiles)
  Prog lodCardProg_;                                // ...and their crossed cards (LOD_CARD)
  void lodPass(Prog& p, const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, int pass);
  bool lodClipped(const Camera& cam, const LodDraw& d) const;  // a coarse tile reaching into the chunks' cylinder
  void setLodClip(Prog& p, const Camera& cam, bool on);
  void drawLodTile(Prog& p, GLint runsLoc, const LodDraw& d, int pass, const vec3& anchor, float camY);
  bool buildGPU(ChunkGPU& g, const MeshData& md);
  void freeGPU(ChunkGPU& g);
  struct IconMesh { GLuint vbo = 0, vao[3] = {0, 0, 0}, triVbo = 0, triVao = 0; int count[3] = {0, 0, 0}; int nTris = 0; };
  std::unordered_map<uint32_t, IconMesh> icons_;
  std::unordered_map<uint64_t, IconMesh> cellIcons_;
  std::deque<uint64_t> cellIconOrder_;
  IconMesh buildIconMesh(const std::vector<uint32_t>& paddedCells);
  void freeIconMesh(IconMesh& m);
  IconMesh& cellsMesh(const CellList& cells);
  int screenW_ = 1, screenH_ = 1;
  GLuint lineVao_ = 0, lineVbo_ = 0;
  GLuint solidProg_ = 0, solidVao_ = 0, solidVbo_ = 0;
  GLuint partProg_ = 0, partCubeVao_ = 0, partQuadVao_ = 0, partMeshVbo_ = 0, partInstVbo_ = 0;
  size_t partInstCap_ = 0;
  void drawParticleSet(GLuint vao, GLint first, GLsizei verts, const std::vector<ParticleInst>& v);
  double time_ = 0;
  double clock() const;  // the time the animations run by (seconds)
};
