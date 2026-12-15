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
#include <cstring>
#include <memory>
#include <shared_mutex>
#include <functional>
#include <unordered_set>
#include "core/math.h"
#include "world/paint.h"
#include "world/polybvh.h"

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
// Height shapes a texture can stand out with at Parallax: boxes (a brick, a tile, a board or a panel) between joints
// a texel wide, an exact shape that is cheap to compute, so texels never swim. 1 brick bond (rows of 4 texels, bricks
// of 8, every other row half a brick along), 2 tile grid (square cells of 4, 8 or 16 texels by params.x), 3 boards (4
// texels wide along model X; on the x faces their 4 x 4 ends), 4 panels (16 texels, joints at the voxel's edges).
// Must match parJoint in the world shader.
enum ParallaxShape : uint8_t { PAR_NONE = 0, PAR_BOND, PAR_GRID, PAR_BOARDS, PAR_PANEL, PAR_COUNT };
extern const char* kParallaxNames[PAR_COUNT];
// Connected textures: how a full cube's faces join the faces beside them of the same block (see meshChunk, which
// works it out, and gConn in the world shader, which draws it). TRUNK: log ends in a square of 2 x 2 up to 8 x 8 make
// one thick trunk (its rings around the square's middle, bark only around it); FRAME: blocks side by side are one
// pane or panel, framed only around the outside; SHORE: a liquid's surface shows where it meets land, and land's top
// where it meets water.
enum ConnectKind : uint8_t { CONNECT_NONE = 0, CONNECT_TRUNK, CONNECT_FRAME, CONNECT_SHORE, CONNECT_COUNT };
extern const char* kConnectNames[CONNECT_COUNT];
constexpr int TRUNK_MAX = 8;  // the widest trunk a square of logs makes
// a pattern's own roughness, metalness, relief (texels), parallax shape and connection
struct SurfaceDefaults { float roughness, metal, relief; uint8_t parallax, connect; float ior = 1.5f; };
SurfaceDefaults patternSurface(int pattern);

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
  // the same, each texel weighed by how brightly it glows (a pattern's gGlow: a lamp's frame gives no light, its
  // middle the most), so the light it gives is what it shows; -1 until measured (then albedo stands for it)
  vec3 glowAlbedo{-1.0f, -1.0f, -1.0f};
  float opacity = 1;             // average opacity as drawn (translucent textures; measured by the renderer)
  // The colour again, apart for the top, the sides and the underside of a block (bark and rings, grass and its
  // soil), and how much of each is drawn at all (cut out textures: the leaves of a leaf block). What distant
  // terrain colours a face with (lod/lodmesh.h). Until measured: the average colour, all of it drawn.
  vec3 faceAlbedo[3] = {{0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}};
  float faceCover[3] = {1, 1, 1};
  // ...and as the world shader shows them where no sun reaches, with surface depth on: darker by their crevices
  vec3 faceShaded[3] = {{0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}};
  // ...and how they reflect where a pixel covers many texels: how wide a highlight is (the world shader's a2 at its
  // far end: by the roughness and by the slopes of the relief, which average out there), and how much is metal
  float faceA2[3] = {1, 1, 1}, faceMetal[3] = {0, 0, 0};
  // Surface, for shading now and for lighting later (see gfx/shaders.cpp): roughness and metalness (0..1), relief (how
  // deep its crevices are, in texels, 0..4) and parallax (the height shape its texels shift with when seen at an
  // angle, PAR_*). Below 0: the pattern's own (patternSurface), which addTexture fills in.
  float roughness = -1, metal = -1, relief = -1;
  int parallax = -1;
  // Optics, for its reflections (see the world shader): the index of refraction of a non-metal (how much it reflects
  // head on: 1.5 about 4%, water's 1.33 2%; below 0: the pattern's), and a thin film on it (an oxide, a skin)
  // `film` nanometres thick (0: none) of index `filmIor`, whose interference colours it (iridescence)
  float ior = -1, film = 0, filmIor = 1.4f;
  int connect = -1;              // CONNECT_*; below 0: the pattern's own
  float flammability = 0;        // 0..1 chance per fire tick to ignite
  float density = 1;             // powders/liquids sink through lighter ones
  float decay = 0;               // gases: chance per tick to vanish
  int speed = 1;                 // liquids: ticks between moves (lava slower)
  int category = 0;              // creative list grouping
  bool hidden = false;           // not shown in creative menu
  std::string burnsInto;         // texture name left behind when burnt (default: nothing)
  // explosives: the energy one voxel of it sets free when it goes off (TNT 1); blastFire: what it blows up is set on
  // fire around the crater (nuclear). resist: how much a voxel of it holds back a blast (stone about 1.2, dirt 0.6,
  // leaves 0.1); below 0 it is taken from what the texture is (see Registry::blastResist)
  float explosive = 0;
  bool blastFire = false;
  float resist = -1;
  // other names commands know it by ("oak" for planks_oak); the name itself with spaces for _ and its two words the
  // other way round ("oak planks") come on their own (see cmd/vocab.h)
  std::vector<std::string> aliases;
};

struct ModelBox { float a[3], b[3]; };  // 0..16 units
struct ModelPoly {                       // convex polygon (3 or 4 verts) in 0..16 units
  int n = 4;
  vec3 v[4];
  vec3 normal;
  // a curved surface's own direction at each corner (unit length), which the drawing blends across the polygon so
  // that many flat polygons look like one smooth surface; only when smooth (else every corner has the normal)
  vec3 vn[4];
  bool smooth = false;
  uint8_t shade = 0;  // how much darker its colour is drawn (0..255: none to black), as mortar in a joint
  vec3 cornerNormal(int i) const { return smooth ? vn[i] : normal; }
};
enum class PlaceRule : uint8_t { None = 0, Upright, Attach, Random4 };
// What a player does with a block of the model (`use = "climb"`, ...): climb it (a ladder: see Player), sit on it,
// open and close it, switch it on and off
enum class Use : uint8_t { None = 0, Climb, Sit, Open, Toggle };

struct ModelDef {
  std::string name;
  std::vector<ModelBox> boxes;
  std::vector<ModelPoly> polys;   // sloped / diagonal faces
  PolyBvh bvh;                    // a tree over polys when there are many (see PolyBvh; empty: test them all)
  std::vector<ModelBox> collision;// explicit (mod given) or derived from the exact model shape (0..16)
  std::vector<ModelBox> solid;    // the model's exact solid (boxes + polygon volume on the 1/16 grid)
  // the mod gave the solid itself (`solid = {...}`, in its real units): kept as it is rather than sampled from the
  // polygons on the cube's 1/16 grid (a real-size model shrunk into the cube would come out as coarse as its scale)
  bool exactSolid = false;
  // collision boxes per orientation (min/max sorted, 0..16); none for a real-size model, always placed as a block turn
  // (its collisions come from its pieces' shapes)
  std::vector<ModelBox> rotCollision[24];
  PlaceRule rule = PlaceRule::Upright;
  Use use = Use::None;
  float lean = 0;                 // a ladder leaning on its wall: how far its foot goes out per voxel up (0: upright)
  bool flip = false;              // upright models flip upside down when placed on ceilings / upper half
  bool collide = true;
  bool full = false;              // exactly one 0..16 box and no polys
  int category = 0;
  bool hidden = false;
  float volume = 0;               // fraction of the cell filled (0..1)
  // thickness family (slabs, panes, pillars): tapping a model with one of its family makes it thicker
  std::string family;
  float thickness = 0;            // 1/16 voxel
  uint8_t growFaces = 0;          // bit f: tapping model face f (unturned) grows it
  bool fills = false;             // the family ends in the full cube (16 thick)
  std::vector<std::string> aliases;  // other names commands know it by ("cube" for full)
  // Real size (`cells = {w, h, d}` in voxels; 0: a model of one voxel). A mod draws such a model in its real 1/16
  // units (0..16w, 0..16h, 0..16d); addModel keeps it in the usual 0..16 cube, its longest side filling it, centred
  // across and standing on the bottom, and every placement gives it back its size as a block turn (withNatural):
  // natural is its longest side in 1/16 voxel.
  float cells[3] = {0, 0, 0};
  uint16_t natural = 16;
  // a profile (`profile = true`): a moulding drawn along x, its cross-section in y and z; lines and curves of it sweep
  // it along the way (see arch/sweep.h)
  bool profile = false;
  // a part of a self-building arch (see arch/archfit.h): its kind ("roman", ...), what part (ArchPart), the span in
  // voxels of a built arch, and the sides a jamb or impost faces the opening on (1: +x, 2: both)
  std::string archKind;
  uint8_t archPart = 0;
  uint8_t archSpan = 0;
  uint8_t archSides = 0;
  // a part of a self-building column (see arch/columnfit.h): its order ("tuscan", ...), what part (ColPart), and for a
  // shaft the footprint (k x k cells) and the height (n cells) of the column it is made for
  std::string colOrder;
  uint8_t colPart = 0;
  uint8_t colK = 0, colN = 0;
  float colFoot = 0;  // (a capital: where the shaft's top meets it, above its lowest point: the Ionic volutes hang lower)
  // a part of a self-building moulding (see arch/profilefit.h): its kind (its builder's name: "cornice", ...), what
  // part (ProfPart), and for a run the size of its cross-section (k x k cells) and its length (n cells)
  std::string profKind;
  uint8_t profPart = 0;
  uint8_t profK = 0, profN = 0;
  // made the first time something needs it (a member of a family of sizes, see Registry::modelOrMake): hidden, and
  // kept out of the world's name table (files and messages carry its name)
  bool generated = false;
  // a twin (Registry::twin, see arch/framed.h): the model it copies, and what it is (Twin); its name is the model's
  // with "~f", "~m" or "~b" after it
  int twinOf = -1;
  uint8_t twinKind = 0;
  // a carved model (see build/carve.h): the model it was carved from (its name is that model's, "~c", the cuts).
  // Its collision is its solid on a coarser grid, turned when a shape needs it (no rotCollision kept)
  int carvedOf = -1;
};
// A model's twin for a self-building block turned or sized (arch/framed.h). Framed: a builder placed turned or sized,
// drawn as it is (not a builder to the upright builds); Marker: where such a builder went into a build, drawn as
// nothing and never in the way; Built: a piece the build made, drawn as it is (not a piece to the upright builds).
enum class Twin : uint8_t { None = 0, Framed, Marker, Built };
// (End: a built arch's end, over the outer half of an end leg)
enum class ArchPart : uint8_t { None = 0, Builder, Built, Jamb, Impost, Half, End };
// whether a model's polygons enclose a solid (not a lone sheet): more than a fiftieth of a voxel of it at its real
// size (a real-size model is kept shrunk into the cell: its own volume there is far less)
// (Builder: the block you place, the column's base; Shaft: the shaft of a built column with its foot and top;
// Capital: the column's capital above its necking)
enum class ColPart : uint8_t { None = 0, Builder, Shaft, Capital };
// (Builder: the block you place, one block of the moulding; Run: a run of the moulding k times as big; Outer, Inner:
// the moulding turning round a corner, outside a building's corner or inside a room's)
enum class ProfPart : uint8_t { None = 0, Builder, Run, Outer, Inner };
// One of the pieces a self-building arch, column or moulding becomes (not its builder)
inline bool archPiece(const ModelDef& m) {
  return (m.archPart != (uint8_t)ArchPart::None && m.archPart != (uint8_t)ArchPart::Builder) ||
         (m.colPart != (uint8_t)ColPart::None && m.colPart != (uint8_t)ColPart::Builder) ||
         (m.profPart != (uint8_t)ProfPart::None && m.profPart != (uint8_t)ProfPart::Builder);
}
inline bool modelHasInside(const ModelDef& m) {
  const float s = m.natural / 16.0f;
  return !m.polys.empty() && m.volume * s * s * s >= 0.02f;
}
// a block turn's largest size, in 1/16 voxel (64 voxels: a block's pieces are counted in int8)
constexpr int MAX_XFORM_SIZE = 64 * 16;
constexpr float MAX_MODEL_CELLS = MAX_XFORM_SIZE / 16.0f;  // the longest side of a real-size model
// polygons in one model: no real limit (rays meet a many-sided model through its PolyBvh), only a guard against a
// broken file eating all memory
constexpr int MAX_MODEL_POLYS = 1 << 22;
// a tree over polygons (in their own units) when there are enough of them to need one; else `out` is left empty
void buildPolyBvh(const std::vector<ModelPoly>& polys, PolyBvh& out);

// Smooth corners: each corner of each polygon gets the surface's direction there, the average of the normals of the
// polygons that meet at that point (weighted by their angle at it) and lie within `crease` degrees of its own
// polygon's. Edges sharper than that stay sharp. Polygons whose corners all come out as their own normal stay flat.
void smoothPolys(std::vector<ModelPoly>& polys, float creaseDeg);
// A mesh made in a 3D program, as an OBJ file's text: its faces as convex polygons of 3 or 4 corners (a bigger or
// bent face is cut into triangles), in the file's own units, and the normals it gives at their corners (then
// `normals` is true; corners without one get their polygon's). Counter-clockwise faces face out. False and why when
// it has no faces or a line it cannot read.
bool parseObjMesh(const std::string& text, std::vector<ModelPoly>& out, bool& normals, std::string& err);
// A flat drawing seen from the front (x across, y up, 1/16 units) made solid 16 deep, in relief: each region a convex
// outline (either way round) set back k from both faces (a part standing out of a wall: k 0, the wall behind it a
// little more). Where two regions meet only the step between their faces is drawn. Gives its polygons
// (counter-clockwise, facing out) and its solid exactly on the 1/16 grid (for each column 1 wide, the spans the
// regions cover at its middle; see ModelDef::exactSolid), both inside box {x0, x1, y0, y1} and from its corner.
// bev: for each edge (from corner i to the next) its chamfer: the face's edge cut back that wide and deep at 45
// degrees, on both faces (all the chamfered edges of a region one width, the largest given; 0: a sharp edge).
// dark: its colour drawn that much darker (0..1), with the sides of the step down into it (mortar in a joint)
struct ReliefRegion { float k = 0; std::vector<vec2> pts; std::vector<float> bev; float dark = 0; };
void reliefModel(const std::vector<ReliefRegion>& regions, const float box[4], std::vector<ModelPoly>& polys,
                 std::vector<ModelBox>& solid);

// A layer's free transform, on top of its orientation (rot): any turn, a mirror, a size and an offset. Blocks
// bigger than a voxel (or moved partly out of it) are kept as pieces, one layer per cell they reach, each drawing
// only its own cell's part of the block: every cell stays self-contained for drawing, light and collisions.
// All integers, so every machine derives exactly the same geometry from it.
struct Xform {
  int16_t q[4] = {0, 0, 0, 32767};  // turn as a unit quaternion (x, y, z, w) * 32767, in the frame of rot
  uint8_t mirror = 0;               // bit 0: the model's x is mirrored before it is turned; bits 1-7: size's high bits
  uint8_t size = 16;                // size's low 8 bits (see sz)
  int8_t off[3] = {0, 0, 0};        // offset in 1/16 voxel, in the frame of rot (y: away from the face it stands on)
  int8_t piece[3] = {0, 0, 0};      // which cell of the block this layer holds, from the block's own (world axes)
  // size in 1/16 voxel (16: one voxel, up to MAX_XFORM_SIZE); grows from the face it stands on
  int sz() const { return size | (mirror >> 1) << 8; }
  void setSz(int s) {
    s = s < 1 ? 1 : s > MAX_XFORM_SIZE ? MAX_XFORM_SIZE : s;
    size = (uint8_t)(s & 255);
    mirror = (uint8_t)((mirror & 1) | (s >> 8) << 1);
  }
  bool mir() const { return mirror & 1; }
  void setMir(bool m) { mirror = (uint8_t)((mirror & ~1) | (m ? 1 : 0)); }
  bool operator==(const Xform& o) const { return !memcmp(this, &o, sizeof(Xform)); }
  bool identity() const { return *this == Xform(); }
  bool sameBlock(const Xform& o) const {  // equal apart from the piece
    return !memcmp(q, o.q, sizeof q) && mirror == o.mirror && size == o.size && !memcmp(off, o.off, sizeof off);
  }
};
static_assert(sizeof(Xform) == 16, "Xform size");

// One model+material layer inside a voxel. Up to 4 layers ("inside" placement).
struct Layer {
  uint16_t model = 0, texA = 0, texB = 0;
  uint8_t rot = 0, mix = 0;
  uint8_t p[4] = {128, 128, 128, 0};
  // a colour laid over each texture (an interned Paint, 0: none; see world/paint.h). Without a mix only paintA is
  // drawn, and paintB is the same (Registry::intern). Ids are per session: files and the network carry the paints
  uint16_t paintA = 0, paintB = 0;
  uint32_t xf = 0;  // interned Xform (0: none); ids are per session, files and the network carry the Xform itself
  bool operator==(const Layer& o) const {
    return model == o.model && texA == o.texA && texB == o.texB && rot == o.rot && mix == o.mix &&
           p[0] == o.p[0] && p[1] == o.p[1] && p[2] == o.p[2] && p[3] == o.p[3] && paintA == o.paintA &&
           paintB == o.paintB && xf == o.xf;
  }
  bool sameMaterial(const Layer& o) const {
    return texA == o.texA && texB == o.texB && mix == o.mix && !memcmp(p, o.p, 4) && paintA == o.paintA && paintB == o.paintB;
  }
  bool painted() const { return paintA || paintB; }
};
static_assert(sizeof(Layer) == 20, "Layer size");  // (no padding: states are hashed byte by byte)
constexpr int MAX_LAYERS = 4;

// The geometry of one layer in its cell (0..16 units), with its orientation and transform applied and cut to the
// cell. Shared by every state that has the same model, orientation and transform.
struct ShapeBox {
  float a[3], b[3];
  uint8_t open = 0;  // bit f: face f is where the block was cut at the cell's side (inside the block: not drawn)
};
struct LayerShape {
  std::vector<ShapeBox> boxes;      // axis aligned
  std::vector<ModelPoly> polys;     // anything else (3 or 4 corners, normal of unit length)
  PolyBvh bvh;                      // a tree over polys when there are many (empty: test them all)
  // turned pieces of a bigger block: the block's cut through each side of the cell where it goes on into the next
  // one, facing out. Drawn only when the next cell no longer holds the block's next piece (broken off, or never
  // placed), so a block missing pieces stays closed. (Axis-aligned pieces mark the same sides as ShapeBox::open.)
  std::vector<ModelPoly> caps[6];
  std::vector<ModelBox> collision;  // sorted min/max
  uint16_t contact[6] = {0, 0, 0, 0, 0, 0};  // see BlockState::contact
  uint8_t cover = 0;                // bit f: face f of the cell fully covered
  // bit f: what lies on side f of the cell (polygons, box faces) is exactly what lies on the opposite side, so where
  // the same shape is next to it on that side the two meet face to face and neither is seen (a stacked column)
  uint8_t seal = 0;
  bool cube = false;                // exactly the whole cell (one box, nothing else)
  bool empty = true;                // nothing of the block in this cell
  int texRot = 0;                   // the orientation textures follow (the nearest of the 24)
  float volume = 0;                 // share of the cell filled
  vec3 lo{16, 16, 16}, hi{0, 0, 0}; // bounds
  std::vector<uint64_t> occ;        // transformed layers: the solid on the 1/16 grid (bit i = (y*16+z)*16+x)
  // transformed layers: where a point of this cell (1/16 units) lies in the model's own frame, inv * p + invOff
  // (exact inside tests against the model: see pointInModel)
  bool transformed = false;
  float inv[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  vec3 invOff{0, 0, 0};
  bool solidAt(int x, int y, int z) const {  // (transformed layers only)
    int i = (y * 16 + z) * 16 + x;
    return (occ[(size_t)(i >> 6)] >> (i & 63)) & 1u;
  }
};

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
  SF_PIECE = 512,       // one cell's piece of a turned or resized block that reaches more than one cell
  SF_CONNECT = 1024,    // its faces join those of the blocks around it (connect or slope below)
};

struct BlockState {
  uint8_t n = 0;
  Layer l[MAX_LAYERS];
  // static: it stays where it was put. Sand does not fall, water does not flow, fire neither spreads nor dies, and
  // nothing the simulation does moves or changes it; a build it is part of is held up by it (as if it stood on the
  // ground). Part of what the block is (two blocks alike apart from this are two states)
  bool fixed = false;
  // derived
  uint8_t cover = 0;      // bit f: face f fully covered by opaque geometry
  uint8_t coverAny = 0;   // bit f: face f fully covered by any geometry (for culling same-material translucents)
  uint16_t flags = 0;
  // connected textures (a single full cube; see ConnectKind): its texture's kind (a plain or tinted material), the
  // world axis its model Y lies along (a trunk's rings face that way), and slope: a top cover (MIX_TOP) whose side
  // is covered all the way down where the same block lies one lower in front of it (a grassy slope)
  uint8_t connect = CONNECT_NONE, connAxis = 1;
  bool slope = false;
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
  const LayerShape* shp[MAX_LAYERS] = {nullptr, nullptr, nullptr, nullptr};  // each layer's geometry
  // how it moves: its physics, unless it is static (what it is made of, liquid or powder, is still `physics`)
  Physics motion() const { return fixed ? Physics::None : physics; }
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
  uint16_t paintA = 0, paintB = 0;  // the colour on each texture (interned Paint ids, 0: none)
  // derived (not part of the identity): the texture whose behaviour it has, the share of B (0..1), and its
  // average colour and light, both weighted by the share of each texture
  uint16_t prop = 0;
  float shareB = 0;
  vec3 albedo{0, 0, 0}, emission{0, 0, 0};
  float opacity = 1;
  // its colour as drawn on the top, the sides and the underside of a block (a top cover shows on top, its body on
  // the sides; a tint or luma mix as the shader draws it), and how much of each is drawn (see TextureDef)
  vec3 face[3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
  float cover[3] = {1, 1, 1};
  // with surface depth on: the same out of the sun (darker by its crevices) and in it (by half of that)
  vec3 shaded[3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, sunlit[3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
  // how each reflects from far away (see TextureDef::faceA2)
  float a2[3] = {1, 1, 1}, metal[3] = {0, 0, 0};
  // the light each texture gives, its colour painted (a mix's blocks give each texture's by its share there)
  vec3 emitA{0, 0, 0}, emitB{0, 0, 0};
  bool operator==(const Material& o) const {
    return texA == o.texA && texB == o.texB && mix == o.mix && !memcmp(p, o.p, 4) && paintA == o.paintA && paintB == o.paintB;
  }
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
int nearestRot(const float m[3][3]);           // the orientation closest to a rotation matrix

// Where a layer's model points end up in the cell of its block's own (piece 0): p' = m p + t (1/16 units)
struct Affine { float m[3][3]; vec3 t; };
Affine layerAffine(int rot, const Xform& x);
void quatToMatrix(const int16_t q[4], float m[3][3]);
struct ModelDef;
// whether a point (1/16 units, the model's own frame) lies inside a model's solid: one of its boxes, or the closed
// solid its polygons make (an odd number of them along a ray from the point)
bool pointInModel(const ModelDef& m, vec3 p);  // unit rotation matrix (entries that are nearly 0 or 1 snapped)

// The models, in pages that never move: a model made while the game runs (Registry::modelOrMake, on any thread)
// is added while other threads read the others. One writer at a time (the registry's name lock).
class ModelStore {
 public:
  static constexpr int BITS = 8, PAGE = 1 << BITS, MAX = 65535;  // (ids are u16; 0xFFFF marks a name in files)
  size_t size() const { return n_.load(std::memory_order_acquire); }
  bool empty() const { return size() == 0; }
  ModelDef& operator[](size_t i) { return pages_[i >> BITS][i & (PAGE - 1)]; }
  const ModelDef& operator[](size_t i) const { return pages_[i >> BITS][i & (PAGE - 1)]; }
  bool push_back(ModelDef m) {
    const size_t i = n_.load(std::memory_order_relaxed);
    if (i >= (size_t)MAX) return false;
    if (!pages_[i >> BITS]) pages_[i >> BITS].reset(new ModelDef[PAGE]);
    pages_[i >> BITS][i & (PAGE - 1)] = std::move(m);
    n_.store(i + 1, std::memory_order_release);
    return true;
  }
  void clear() {
    for (auto& p : pages_) p.reset();
    n_.store(0, std::memory_order_release);
  }
  template <class S, class M> struct It {
    S* s; size_t i;
    M& operator*() const { return (*s)[i]; }
    It& operator++() { i++; return *this; }
    bool operator!=(const It& o) const { return i != o.i; }
  };
  It<ModelStore, ModelDef> begin() { return {this, 0}; }
  It<ModelStore, ModelDef> end() { return {this, size()}; }
  It<const ModelStore, const ModelDef> begin() const { return {this, 0}; }
  It<const ModelStore, const ModelDef> end() const { return {this, size()}; }

 private:
  std::unique_ptr<ModelDef[]> pages_[(MAX + PAGE) / PAGE];
  std::atomic<size_t> n_{0};
};

class Registry {
 public:
  Registry();
  // content (called while loading mods; not thread-safe)
  int addTexture(TextureDef t);
  // (sized: kept as it is, already in the cube; finalized: finalizeModel already done)
  int addModel(ModelDef m, bool sized = false, bool finalized = false);
  void finalizeModel(ModelDef& m);
  int textureId(const std::string& name) const;
  int modelId(const std::string& name) const;
  // A model by name, made now if it is not there yet and a family (game.family) makes it: the member of a family of
  // sizes a build needs (an arch of any span). Any thread; one model is made at a time. -1: no such model.
  int modelOrMake(const std::string& name);
  // A model's twin of a kind (see Twin), made when first asked (any thread): the same model but not a part of a
  // self-building block (a Marker: nothing drawn, nothing in the way), hidden. -1: no such model.
  int twin(int model, Twin kind);
  // a model made while the game runs (a carved one) added, any thread: the one of its name if it is there already;
  // -1 when the store is nearly full (some room is kept for the families and twins a world needs)
  int addMadeModel(ModelDef m);
  // what makes a family's model by its name (set by the mods; true: it added the model)
  std::function<bool(const std::string& name)> modelMaker;
  // the families (game.family): names starting with the prefix are made by fn(name) of a Lua module of the mod
  struct ModelFamily { std::string prefix, mod, module, fn; };
  std::vector<ModelFamily> families;
  const TextureDef& tex(int id) const { return textures_[(size_t)id]; }
  const ModelDef& model(int id) const { return models_[(size_t)id]; }
  int textureCount() const { return (int)textures_.size(); }
  // the family member a model becomes when one `added` thick joins it (-1: none thicker / not one family)
  int thickerModel(int model, int added) const;
  int modelCount() const { return (int)models_.size(); }
  std::vector<TextureDef>& texturesMut() { return textures_; }
  // content changes (mods loaded again): what is derived from names (the command vocabulary) is built again
  uint32_t contentVersion() const { return contentVersion_; }
  void contentChanged() { contentVersion_++; }  // (names added: game.alias)
  ModelStore& modelsMut() { return models_; }
  void clearContent();
  // colour names (game.colours): what commands, the colour picker and inspect call colours. Pigments are historical
  // ones, which the picker shows in a row of their own, in the order they came. Names are kept lower case, words
  // apart by one space ("Light_Blue" and "light-blue" are "light blue")
  struct ColourName {
    std::string name;
    uint32_t rgb = 0;  // 0xRRGGBB
    bool pigment = false;
  };
  void addColourName(const std::string& name, uint32_t rgb, bool pigment);  // (a later one of a name replaces it)
  const std::vector<ColourName>& colourNames() const { return colourNames_; }
  int colourNamed(const std::string& name) const;  // its index in colourNames(), -1 if none
  std::string colourNameOf(uint32_t rgb) const;    // the first name of exactly this colour, "" if none

  // block states (thread-safe interning; reads are lock free)
  uint32_t intern(const BlockState& s);
  uint32_t internLayers(const Layer* layers, int n);
  uint32_t simple(int model, int tex, int rot = 0, uint16_t paint = 0);
  uint32_t mixed(int model, int texA, int texB, int mix, const uint8_t p[4], int rot = 0, uint16_t paintA = 0, uint16_t paintB = 0);
  const BlockState& state(uint32_t id) const { return pages_[id >> PAGE_BITS][id & (PAGE - 1)]; }
  uint32_t stateCount() const { return stateCount_.load(std::memory_order_acquire); }
  // add a layer to an existing state (returns 0 when it already has MAX_LAYERS). It does not test overlap: world
  // generation grows leaves around thin wood on purpose. What a player or the builder adds asks fits() first.
  uint32_t withLayer(uint32_t state, const Layer& l);
  // The layer budget: whether l can join the state's layers. No when the cell already has MAX_LAYERS, or when l's
  // solid and a layer's there share any 1/16 cell. Sheets with no inside (plants, panes of no thickness) share with
  // anything, and so do layers you see through (glass, leaves, water: a lantern in a glass case). The solid: the
  // layer's on the 1/16 grid of its cell, turned and cut as it is drawn (overlaps tests that alone).
  bool fits(uint32_t state, const Layer& l);
  bool overlaps(const Layer& a, const Layer& b);
  // the layer's solid on the 1/16 grid of its cell (bit i = (y*16+z)*16+x), 64 words
  void occupancy(const Layer& l, uint64_t out[64]);
  // a block turn with the model's real size given back: x's size times the model's natural size (x's 16 = the
  // natural size), and half a voxel more offset across each side whose size rounds up to an even number of voxels,
  // so the block fills whole cells from the one it is placed in. A model of one voxel: x as it is.
  Xform withNatural(int model, Xform x) const;
  uint32_t withoutLayer(uint32_t state, int layerIndex);
  // the same block, static or not (air stays air)
  uint32_t withFixed(uint32_t state, bool fixed);
  void resetStates();
  // transforms (thread-safe interning; reads lock free). 0 is "none" (the identity)
  uint32_t internXform(const Xform& x);
  const Xform& xform(uint32_t id) const { return xfPages_[id >> PAGE_BITS][id & (PAGE - 1)]; }
  uint32_t xformCount() const { return xfCount_.load(std::memory_order_acquire); }
  // paints (thread-safe interning; reads lock free). 0 is "none" (a paint that changes nothing is none too). A session
  // holds at most kMaxPaints: past that the nearest one there is given instead, and paintsFull() says so
  static constexpr uint32_t kMaxPaints = 65535;
  uint16_t internPaint(const Paint& p);
  const Paint& paint(uint16_t id) const { return paints_[id]; }
  uint32_t paintCount() const { return paintCount_.load(std::memory_order_acquire); }
  bool paintsFull() const { return paintsFull_.load(std::memory_order_relaxed); }
  // the form a material's paint takes on one of its textures (slot 0: A, 1: B), worked out from that texture's
  // average colour (see paintForm); the identity without a paint
  PaintForm paintFormOf(const Material& m, int slot) const;
  // raised whenever what the forms are worked out from changes (refreshDerived): the renderer uploads them again
  uint32_t derivedVersion() const { return derivedVersion_.load(std::memory_order_acquire); }
  // the geometry of a layer (built when first asked; shared, never freed while states live)
  const LayerShape& shapeOf(const Layer& l);
  // a layer with its transform folded into rot when it is just a quarter turn (fewer, simpler shapes)
  Layer canonical(Layer l);
  // the cells a layer's block reaches, relative to the cell of its piece 0 (lo..hi inclusive)
  void blockCells(const Layer& l, ivec3& lo, ivec3& hi);
  // ...and its bounds there, in 1/16 voxel from that cell's corner (false: no block turn, or nothing drawn)
  bool blockBounds(const Layer& l, vec3& mn, vec3& mx);
  // the renderer measured a texture's average colour as drawn: its light and every mix using it follow
  void setAlbedo(int tex, vec3 albedo, float opacity, vec3 glowAlbedo = vec3(-1.0f, -1.0f, -1.0f));
  // ...and its colour on the top, the sides and the underside of a block, with the share of each that is drawn
  // (shaded: out of the sun with surface depth on, see TextureDef::faceShaded), and how each reflects from far away
  void setFaces(int tex, const vec3 albedo[3], const float cover[3], const vec3 shaded[3], const float a2[3], const float metal[3]);
  // recompute what materials and states derive from textures (after setAlbedo; no world may be running)
  void refreshDerived();
  // The light a block gives: the average colour of its glowing faces. For a mix this depends on the block's
  // position (patterns are laid out in world space), so a block that shows little of the glowing texture
  // gives little light.
  vec3 emissionAt(uint32_t state, ivec3 cell) const;
  // the texture whose behaviour layer i of a state has
  const TextureDef& propTex(const BlockState& s, int i) const { return textures_[s.ptex[i]]; }
  // how much a voxel of state s holds back a blast (0 for air; liquids, gases and loose powders are thrown, not
  // broken, and hold back little)
  float blastResist(uint32_t s) const;
  float explosiveOf(uint32_t s) const { return s ? propTex(state(s), 0).explosive : 0.0f; }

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
  // roughness, metal, relief: what textures of the pattern have unless they say (below 0: as a plain colour)
  struct CustomPattern { std::string name, glsl; float roughness = -1, metal = -1, relief = -1; };
  std::vector<CustomPattern> customPatterns;       // pattern id = 32 + index (GLSL body, see shaders.cpp)

  // well-known ids (resolved after content load)
  int texWater = -1, texLava = -1, texFire = -1, texSmoke = -1, texSteam = -1, texStone = -1, texAsh = -1, texChar = -1;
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
  ModelStore models_;
  uint32_t contentVersion_ = 1;
  std::unordered_map<std::string, int> texByName_, modelByName_;
  mutable std::shared_mutex modelNameMu_;  // modelByName_ and adding models
  std::mutex makeMu_;                      // one model made at a time
  std::unordered_set<std::string> notMade_;  // names no family made (not tried again)

  static constexpr int PAGE_BITS = 12, PAGE = 1 << PAGE_BITS, MAX_PAGES = 4096;
  std::unique_ptr<BlockState[]> pages_[MAX_PAGES];
  std::atomic<uint32_t> stateCount_{0};
  std::unordered_map<uint64_t, std::vector<uint32_t>> stateHash_;
  std::mutex stateMu_;

  std::unique_ptr<Xform[]> xfPages_[MAX_PAGES];
  std::atomic<uint32_t> xfCount_{0};
  std::unordered_map<uint64_t, std::vector<uint32_t>> xfHash_;
  std::mutex xfMu_;
  std::unordered_map<uint64_t, std::unique_ptr<LayerShape>> shapes_;
  std::mutex shapeMu_;

  std::unique_ptr<Material[]> matPages_[MAX_PAGES];
  std::atomic<uint32_t> matCount_{0};
  std::unordered_map<uint64_t, std::vector<uint32_t>> matHash_;
  std::mutex matMu_;
  std::atomic<uint32_t> derivedVersion_{1};

  std::unique_ptr<Paint[]> paints_;  // kMaxPaints + 1 of them (0: none), so reads need no lock
  std::atomic<uint32_t> paintCount_{1};
  std::atomic<bool> paintsFull_{false};
  std::unordered_map<uint64_t, uint16_t> paintIds_;
  std::mutex paintMu_;

  std::vector<ColourName> colourNames_;
  std::unordered_map<std::string, int> colourByName_;
};

extern Registry* g_reg;

// A texture's row of the renderer's texture table (8 RGBA8 texels, see the world shader's tdef): 0 pattern, alpha,
// animation, image layer; 1 params; 2-5 colours; 6 glow; 7 roughness, metal, relief / 4, parallax shape.
constexpr int TEXDEF_BYTES = 36;
void packTexDef(const TextureDef& t, uint8_t out[TEXDEF_BYTES]);
