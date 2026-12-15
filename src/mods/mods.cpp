#include "cmd/schema.h"
#include "cmd/docs.h"
#include "core/json.h"
#include "mods/mods.h"
#include "world/registry.h"
#include "world/chunk.h"
#include "core/util.h"
#include "core/json.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <cmath>
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#include "miniz.h"
#include "stb_image.h"

ModHooks g_modHooks;
ModManager* g_mods = nullptr;

// ====================================================================== helpers
static LuaHost* host(lua_State* L) {
  lua_getfield(L, LUA_REGISTRYINDEX, "trivox_host");
  LuaHost* h = (LuaHost*)lua_touserdata(L, -1);
  lua_pop(L, 1);
  return h;
}

static uint32_t parseColor(const std::string& s) {
  std::string h = s;
  if (!h.empty() && h[0] == '#') h = h.substr(1);
  uint32_t v = (uint32_t)strtoul(h.c_str(), nullptr, 16);
  uint32_t a = 255;
  if (h.size() == 8) { a = v & 255; v >>= 8; }
  uint32_t r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
  return r | (g << 8) | (b << 16) | (a << 24);
}

static std::string optString(lua_State* L, int t, const char* k, const std::string& def = "") {
  lua_getfield(L, t, k);
  std::string r = lua_isstring(L, -1) ? lua_tostring(L, -1) : def;
  lua_pop(L, 1);
  return r;
}
static double optNumber(lua_State* L, int t, const char* k, double def) {
  lua_getfield(L, t, k);
  double r = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : def;
  lua_pop(L, 1);
  return r;
}
static bool optBool(lua_State* L, int t, const char* k, bool def) {
  lua_getfield(L, t, k);
  bool r = lua_isboolean(L, -1) ? lua_toboolean(L, -1) : def;
  lua_pop(L, 1);
  return r;
}
// a list of names: {"a", "b"} or one "a"
static void readStrings(lua_State* L, int t, const char* k, std::vector<std::string>& out) {
  lua_getfield(L, t, k);
  if (lua_isstring(L, -1)) out.push_back(lua_tostring(L, -1));
  else if (lua_istable(L, -1)) {
    int n = (int)luaL_len(L, -1);
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_isstring(L, -1)) out.push_back(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

static int resolveTex(lua_State* L, int idx, Registry* reg) {
  if (lua_isinteger(L, idx)) return (int)lua_tointeger(L, idx);
  if (lua_isstring(L, idx)) {
    int id = reg->textureId(lua_tostring(L, idx));
    if (id < 0) luaL_error(L, "unknown texture '%s'", lua_tostring(L, idx));
    return id;
  }
  return 0;
}
static int resolveModel(lua_State* L, int idx, Registry* reg) {
  if (lua_isinteger(L, idx)) return (int)lua_tointeger(L, idx);
  if (lua_isstring(L, idx)) {
    int id = reg->modelId(lua_tostring(L, idx));
    if (id < 0) luaL_error(L, "unknown model '%s'", lua_tostring(L, idx));
    return id;
  }
  return reg->modelFull;
}

// ====================================================================== content API
// a texture's or pattern's surface: roughness and metal 0..1, relief 0..4 texels (left unset: -1)
static void readSurface(lua_State* L, float& roughness, float& metal, float& relief) {
  double r = optNumber(L, 1, "roughness", -1), m = optNumber(L, 1, "metal", -1), d = optNumber(L, 1, "relief", -1);
  if (r >= 0) roughness = (float)std::min(r, 1.0);
  if (m >= 0) metal = (float)std::min(m, 1.0);
  if (d >= 0) relief = (float)std::min(d, 4.0);
}

static int l_texture(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  TextureDef t;
  t.name = optString(L, 1, "name");
  if (t.name.empty()) return luaL_error(L, "texture needs a name");
  // pattern
  lua_getfield(L, 1, "pattern");
  if (lua_isinteger(L, -1)) t.pattern = (uint8_t)lua_tointeger(L, -1);
  else if (lua_isstring(L, -1)) {
    std::string p = lua_tostring(L, -1);
    bool found = false;
    for (int i = 0; i < PAT_COUNT; i++)
      if (p == kPatternNames[i]) { t.pattern = (uint8_t)i; found = true; }
    for (size_t i = 0; i < h->reg->customPatterns.size(); i++)
      if (p == h->reg->customPatterns[i].name) { t.pattern = (uint8_t)(32 + i); found = true; }
    if (!found) return luaL_error(L, "unknown pattern '%s'", p.c_str());
  }
  lua_pop(L, 1);
  // colours: "rrggbb rrggbb ..." or {"#rrggbb", 0xrrggbb, ...}
  lua_getfield(L, 1, "colors");
  if (lua_isstring(L, -1)) {
    auto parts = strSplit(lua_tostring(L, -1), ' ');
    int k = 0;
    for (auto& s : parts)
      if (!s.empty() && k < 4) t.colors[k++] = parseColor(s);
    for (; k < 4 && k > 0; k++) t.colors[k] = t.colors[k - 1];
  } else if (lua_istable(L, -1)) {
    int k = 0;
    for (int i = 1; i <= 4; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_isinteger(L, -1)) { uint32_t v = (uint32_t)lua_tointeger(L, -1); t.colors[k++] = ((v >> 16) & 255) | (v & 0xff00) | ((v & 255) << 16) | 0xff000000u; }
      else if (lua_isstring(L, -1)) t.colors[k++] = parseColor(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
    for (; k < 4 && k > 0; k++) t.colors[k] = t.colors[k - 1];
  }
  lua_pop(L, 1);
  lua_getfield(L, 1, "params");
  if (lua_istable(L, -1))
    for (int i = 1; i <= 4; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_isnumber(L, -1)) t.params[i - 1] = (uint8_t)std::clamp((int)std::lround(lua_tonumber(L, -1) * 255.0), 0, 255);
      lua_pop(L, 1);
    }
  lua_pop(L, 1);
  std::string a = optString(L, 1, "alpha", "opaque");
  t.alpha = a == "cutout" ? AlphaMode::Cutout : a == "translucent" ? AlphaMode::Translucent : AlphaMode::Opaque;
  std::string ph = optString(L, 1, "physics", "none");
  t.physics = ph == "powder" ? Physics::Powder : ph == "liquid" ? Physics::Liquid : ph == "gas" ? Physics::Gas : ph == "fire" ? Physics::Fire : Physics::None;
  std::string an = optString(L, 1, "anim", "none");
  t.anim = an == "flow" ? Anim::Flow : an == "flicker" ? Anim::Flicker : an == "pulse" ? Anim::Pulse : Anim::None;
  // light: `emission = 6` glows with the texture's own colours (the light is its average glowing colour times 6);
  // an old style colour {r, g, b} sets the same brightness, the colour still comes from the texture
  lua_getfield(L, 1, "emission");
  if (lua_istable(L, -1))
    for (int i = 1; i <= 3; i++) {
      lua_rawgeti(L, -1, i);
      t.emitLegacy[i - 1] = (float)luaL_optnumber(L, -1, 0);
      lua_pop(L, 1);
    }
  else if (lua_isnumber(L, -1)) t.glow = std::max(0.0f, (float)lua_tonumber(L, -1));
  lua_pop(L, 1);
  t.flammability = (float)optNumber(L, 1, "flammability", 0);
  t.density = (float)optNumber(L, 1, "density", 1);
  t.decay = (float)optNumber(L, 1, "decay", 0);
  t.speed = (int)optNumber(L, 1, "speed", 1);
  t.category = (int)optNumber(L, 1, "category", 0);
  t.hidden = optBool(L, 1, "hidden", false);
  t.burnsInto = optString(L, 1, "burns_into");
  t.explosive = std::max(0.0f, (float)optNumber(L, 1, "explosive", 0));
  t.blastFire = optBool(L, 1, "blast_fire", false);
  t.resist = (float)optNumber(L, 1, "resist", -1);
  readSurface(L, t.roughness, t.metal, t.relief);
  // optics (see TextureDef): index of refraction, and a thin film (nanometres) of index film_ior: iridescence
  t.ior = (float)optNumber(L, 1, "ior", -1);
  t.film = (float)optNumber(L, 1, "film", 0);
  t.filmIor = (float)optNumber(L, 1, "film_ior", 1.4);
  lua_getfield(L, 1, "parallax");  // a shape's name or number (see kParallaxNames)
  if (lua_isinteger(L, -1)) t.parallax = std::clamp((int)lua_tointeger(L, -1), 0, PAR_COUNT - 1);
  else if (lua_isstring(L, -1)) {
    std::string pn = lua_tostring(L, -1);
    t.parallax = -1;
    for (int i = 0; i < PAR_COUNT; i++)
      if (pn == kParallaxNames[i]) t.parallax = i;
    if (t.parallax < 0) return luaL_error(L, "unknown parallax shape '%s'", pn.c_str());
  }
  lua_pop(L, 1);
  lua_getfield(L, 1, "connect");  // how its faces join the same block beside them (see kConnectNames)
  if (lua_isstring(L, -1) && !lua_isnumber(L, -1)) {
    std::string cn = lua_tostring(L, -1);
    t.connect = -1;
    for (int i = 0; i < CONNECT_COUNT; i++)
      if (cn == kConnectNames[i]) t.connect = i;
    if (t.connect < 0) return luaL_error(L, "unknown connect kind '%s'", cn.c_str());
  } else if (!lua_isnil(L, -1)) return luaL_error(L, "connect: a kind's name (none, trunk, frame, shore)");
  lua_pop(L, 1);
  std::string img = optString(L, 1, "image");
  if (!img.empty()) {
    std::vector<uint8_t> bytes;
    if (!h->readFile || !h->readFile(img, bytes)) return luaL_error(L, "image '%s' not found", img.c_str());
    int w, hh, n;
    uint8_t* px = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &hh, &n, 4);
    if (!px) return luaL_error(L, "image '%s' is not a valid PNG", img.c_str());
    std::vector<uint32_t> im(256);
    for (int y = 0; y < 16; y++)
      for (int x = 0; x < 16; x++) {
        int sx = x * w / 16, sy = y * hh / 16;
        memcpy(&im[(size_t)(y * 16 + x)], px + (sy * w + sx) * 4, 4);
      }
    stbi_image_free(px);
    t.pattern = PAT_IMAGE;
    t.imageLayer = (int)h->reg->images.size();
    h->reg->images.push_back(std::move(im));
    if (t.alpha == AlphaMode::Opaque) {
      bool holes = false;
      for (uint32_t c : h->reg->images.back()) if ((c >> 24) < 128) holes = true;
      if (holes) t.alpha = AlphaMode::Cutout;
    }
  }
  readStrings(L, 1, "aliases", t.aliases);
  lua_pushinteger(L, h->reg->addTexture(t));
  return 1;
}

static void readPoints(lua_State* L, int idx, std::vector<float>& out) {
  // a list of numbers or a list of {x,y,z}
  int n = (int)luaL_len(L, idx);
  for (int i = 1; i <= n; i++) {
    lua_rawgeti(L, idx, i);
    if (lua_istable(L, -1)) {
      for (int k = 1; k <= 3; k++) { lua_rawgeti(L, -1, k); out.push_back((float)lua_tonumber(L, -1)); lua_pop(L, 1); }
    } else out.push_back((float)lua_tonumber(L, -1));
    lua_pop(L, 1);
  }
}

static void readBoxes(lua_State* L, int t, const char* key, std::vector<ModelBox>& out) {
  lua_getfield(L, t, key);
  if (lua_istable(L, -1)) {
    int n = (int)luaL_len(L, -1);
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, -1, i);
      std::vector<float> v;
      readPoints(L, lua_gettop(L), v);
      if (v.size() >= 6) {
        ModelBox b;
        for (int k = 0; k < 3; k++) { b.a[k] = std::min(v[k], v[k + 3]); b.b[k] = std::max(v[k], v[k + 3]); }
        out.push_back(b);
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

static int l_model(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  ModelDef m;
  m.name = optString(L, 1, "name");
  if (m.name.empty()) return luaL_error(L, "model needs a name");
  readBoxes(L, 1, "boxes", m.boxes);
  readBoxes(L, 1, "collision", m.collision);
  readBoxes(L, 1, "solid", m.solid);  // (the solid, exact: see ModelDef::exactSolid)
  m.exactSolid = !m.solid.empty();
  lua_getfield(L, 1, "polys");
  if (lua_istable(L, -1)) {
    int n = (int)luaL_len(L, -1);
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, -1, i);
      std::vector<float> v;
      readPoints(L, lua_gettop(L), v);
      lua_pop(L, 1);
      int nv = (int)v.size() / 3;
      if (nv < 3 || nv > 4) continue;
      ModelPoly p;
      p.n = nv;
      for (int k = 0; k < nv; k++) p.v[k] = vec3(v[k * 3], v[k * 3 + 1], v[k * 3 + 2]);
      vec3 c = cross(p.v[1] - p.v[0], p.v[2] - p.v[0]);
      if (nv == 4 && length(c) < 1e-6f) c = cross(p.v[2] - p.v[0], p.v[3] - p.v[0]);
      if (length(c) < 1e-6f) continue;  // (no area)
      p.normal = normalize(c);
      m.polys.push_back(p);
    }
  }
  lua_pop(L, 1);
  // relief = {box = {x0, x1, y0, y1}, regions = {{k, x1, y1, x2, y2, ...[, bev = {w, ...}][, dark = d]}, ...}}: a
  // flat drawing seen from the front made solid 16 deep, each region a convex outline set back k from both faces,
  // its edges chamfered w, drawn d darker (see reliefModel): its polygons, and
  // its solid exactly (unless the solid is given)
  bool fromRelief = false;
  lua_getfield(L, 1, "relief");
  if (lua_istable(L, -1)) {
    const int t = lua_gettop(L);
    std::vector<float> bx;
    lua_getfield(L, t, "box");
    if (lua_istable(L, -1)) readPoints(L, lua_gettop(L), bx);
    lua_pop(L, 1);
    if (bx.size() != 4) return luaL_error(L, "model '%s': relief needs box = {x0, x1, y0, y1}", m.name.c_str());
    std::vector<ReliefRegion> regs;
    lua_getfield(L, t, "regions");
    if (lua_istable(L, -1)) {
      const int n = (int)luaL_len(L, -1);
      regs.reserve((size_t)n);
      std::vector<float> v;
      for (int i = 1; i <= n; i++) {
        lua_rawgeti(L, -1, i);
        v.clear();
        readPoints(L, lua_gettop(L), v);
        ReliefRegion g;
        if (lua_istable(L, -1)) {  // (bev = {w1, w2, ...}: each edge's chamfer)
          lua_getfield(L, -1, "bev");
          if (lua_istable(L, -1)) readPoints(L, lua_gettop(L), g.bev);
          lua_pop(L, 1);
          g.dark = (float)optNumber(L, lua_gettop(L), "dark", 0);
        }
        lua_pop(L, 1);
        if (v.size() < 7 || !(v.size() & 1)) continue;  // (k and three corners at least)
        g.k = v[0];
        for (size_t k = 1; k + 1 < v.size(); k += 2) g.pts.push_back(vec2(v[k], v[k + 1]));
        regs.push_back(std::move(g));
      }
    }
    lua_pop(L, 1);
    std::vector<ModelBox> sol;
    reliefModel(regs, bx.data(), m.polys, sol);
    if (!m.exactSolid) m.solid = sol, m.exactSolid = !sol.empty();
    fromRelief = true;
  }
  lua_pop(L, 1);
  // mesh = "file.obj": a mesh made in a 3D program (Blender...), in voxels, standing on y 0 and centred on x 0, z 0
  // (scale = how many voxels one of its units is; the front faces +z). Its counter-clockwise faces face out, and
  // the normals it gives at their corners shade it (smooth or sharp, as it was made).
  bool fromFile = false;
  {
    std::string mesh = optString(L, 1, "mesh", "");
    if (!mesh.empty()) {
      std::vector<uint8_t> bytes;
      if (!h->readFile || !h->readFile(mesh, bytes)) return luaL_error(L, "model '%s': mesh '%s' not found", m.name.c_str(), mesh.c_str());
      std::vector<ModelPoly> polys;
      bool normals = false;
      std::string err;
      if (!parseObjMesh(std::string(bytes.begin(), bytes.end()), polys, normals, err))
        return luaL_error(L, "model '%s': mesh '%s': %s", m.name.c_str(), mesh.c_str(), err.c_str());
      const float sc = (float)optNumber(L, 1, "scale", 1.0);
      vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
      for (ModelPoly& p : polys)
        for (int k = 0; k < p.n; k++) {
          p.v[k] = p.v[k] * sc;
          for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], p.v[k][a]); hi[a] = std::max(hi[a], p.v[k][a]); }
        }
      if (sc < 0)
        for (ModelPoly& p : polys) { p.normal = -p.normal; for (int k = 0; k < p.n; k++) p.vn[k] = -p.vn[k]; }
      // its size in voxels (as wide as twice its furthest side from the middle): one voxel, or a real-size model
      const float eps = 1.0f / 64;
      float sz[3] = {2 * std::max(-lo.x, hi.x), std::max(hi.y, 0.0f), 2 * std::max(-lo.z, hi.z)};
      bool big = sz[0] > 1 + eps || sz[1] > 1 + eps || sz[2] > 1 + eps;
      for (int a = 0; a < 3; a++) {
        sz[a] = big ? std::max(1.0f, std::ceil(sz[a] * 16 - 1e-3f) / 16) : 1.0f;
        if (sz[a] > MAX_MODEL_CELLS)
          return luaL_error(L, "model '%s': mesh '%s' is %.2f voxels across (at most %.2f)", m.name.c_str(), mesh.c_str(),
                            (double)sz[a], (double)MAX_MODEL_CELLS);
      }
      if (big)
        for (int a = 0; a < 3; a++) m.cells[a] = sz[a];
      // top = true: its top at the top of the block (a capital on a column) rather than standing on its bottom
      const float lift = optBool(L, 1, "top", false) ? sz[1] - hi.y : 0.0f;
      for (ModelPoly& p : polys)
        for (int k = 0; k < p.n; k++)
          p.v[k] = vec3((p.v[k].x + sz[0] * 0.5f) * 16, (p.v[k].y + lift) * 16, (p.v[k].z + sz[2] * 0.5f) * 16);
      if (m.polys.size() + polys.size() > (size_t)MAX_MODEL_POLYS)
        return luaL_error(L, "model '%s': more than %d polygons", m.name.c_str(), MAX_MODEL_POLYS);
      m.polys.insert(m.polys.end(), polys.begin(), polys.end());
      fromFile = true;
      if (!normals) smoothPolys(m.polys, 35);  // (a file without normals: smooth up to 35 degrees)
    }
  }
  if (m.polys.size() > (size_t)MAX_MODEL_POLYS) return luaL_error(L, "model '%s': more than %d polygons", m.name.c_str(), MAX_MODEL_POLYS);
  // ccw = true: the polygons' corners go counter-clockwise seen from outside, and that is which way they face (any
  // shape, hollow ones too). Otherwise each faces away from the middle of all their corners (right for shapes with
  // no hollows: wedges, spikes, plants).
  const bool ccw = fromFile || fromRelief || optBool(L, 1, "ccw", false);
  if (!m.polys.empty() && !ccw) {
    vec3 c(0, 0, 0);
    int cnt = 0;
    for (auto& p : m.polys) for (int k = 0; k < p.n; k++) { c += p.v[k]; cnt++; }
    for (auto& b : m.boxes) { c += (vec3(b.a[0], b.a[1], b.a[2]) + vec3(b.b[0], b.b[1], b.b[2])) * 0.5f; cnt++; }
    c = c / (float)cnt;
    for (auto& p : m.polys) {
      vec3 pc(0, 0, 0);
      for (int k = 0; k < p.n; k++) pc += p.v[k];
      pc = pc / (float)p.n;
      if (dot(p.normal, pc - c) < -0.01f) p.normal = -p.normal;
    }
  }
  // smooth = degrees: a curved surface. Each corner gets the surface's direction there from the polygons meeting at
  // it, so that many flat polygons shade as one smooth surface; edges sharper than this many degrees stay sharp.
  {
    lua_getfield(L, 1, "smooth");
    const bool given = !lua_isnil(L, -1);
    const float crease = lua_isboolean(L, -1) ? (lua_toboolean(L, -1) ? 35.0f : 0.0f) : (float)lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (given) {
      if (crease > 0) smoothPolys(m.polys, crease);
      else
        for (ModelPoly& p : m.polys) p.smooth = false;
    }
  }
  std::string r = optString(L, 1, "rule", "upright");
  m.rule = r == "none" ? PlaceRule::None : r == "attach" ? PlaceRule::Attach : r == "random4" ? PlaceRule::Random4 : PlaceRule::Upright;
  m.flip = optBool(L, 1, "flip", false);
  {
    const std::string u = optString(L, 1, "use", "");
    m.use = u == "climb" ? Use::Climb : u == "sit" ? Use::Sit : u == "open" ? Use::Open : u == "toggle" ? Use::Toggle : Use::None;
    if (!u.empty() && m.use == Use::None)
      return luaL_error(L, "model '%s': use is \"climb\", \"sit\", \"open\" or \"toggle\"", m.name.c_str());
    m.lean = (float)optNumber(L, 1, "lean", 0);
    if (m.lean < 0 || m.lean > 1) return luaL_error(L, "model '%s': lean is 0 to 1", m.name.c_str());
  }
  m.collide = optBool(L, 1, "collide", true);
  m.category = (int)optNumber(L, 1, "category", 0);
  m.hidden = optBool(L, 1, "hidden", false);
  // thickness families: a model tapped with one of its family (same material) grows by the held one's thickness
  m.family = optString(L, 1, "family", "");
  m.thickness = (float)optNumber(L, 1, "thickness", 0);
  m.fills = optBool(L, 1, "fills", false);
  {
    std::string g = optString(L, 1, "grow", "");
    m.growFaces = 0;
    for (size_t i = 0; i < g.size(); i++) {
      char c = g[i];
      if (c != 'x' && c != 'y' && c != 'z') continue;
      int ax = c - 'x';
      char sg = i > 0 ? g[i - 1] : 0;
      if (sg != '-') m.growFaces |= (uint8_t)(1u << (ax * 2));      // +axis
      if (sg != '+') m.growFaces |= (uint8_t)(1u << (ax * 2 + 1));  // -axis
    }
  }
  readStrings(L, 1, "aliases", m.aliases);
  m.profile = optBool(L, 1, "profile", false);
  // arch = {kind = "roman", part = "builder" | "built" | "end" | "jamb" | "impost" | "half", span = n, sides = 1 | 2}: a part
  // of a self-building arch (see arch/archfit.h)
  lua_getfield(L, 1, "arch");
  if (lua_istable(L, -1)) {
    const int t = lua_gettop(L);
    m.archKind = optString(L, t, "kind", "");
    const std::string part = optString(L, t, "part", "");
    m.archPart = (uint8_t)(part == "builder" ? ArchPart::Builder : part == "built" ? ArchPart::Built
                           : part == "jamb" ? ArchPart::Jamb : part == "impost" ? ArchPart::Impost
                           : part == "half" ? ArchPart::Half : part == "end" ? ArchPart::End : ArchPart::None);
    m.archSpan = (uint8_t)std::clamp((int)optNumber(L, t, "span", 0), 0, 255);
    m.archSides = (uint8_t)std::clamp((int)optNumber(L, t, "sides", 0), 0, 2);
    if (m.archKind.empty() || m.archPart == (uint8_t)ArchPart::None)
      return luaL_error(L, "model '%s': arch needs a kind and a part (builder, built, jamb, impost or half)", m.name.c_str());
  }
  lua_pop(L, 1);
  // column = {order = "doric", part = "builder" | "shaft" | "capital", k = w, n = h, foot = f}: a part of a
  // self-building column (see arch/columnfit.h); a shaft's k and n: the footprint (k x k) and height of the column it
  // is for; a capital's foot: where the shaft's top meets it, above its lowest point (1/16 of a block)
  lua_getfield(L, 1, "column");
  if (lua_istable(L, -1)) {
    const int t = lua_gettop(L);
    m.colOrder = optString(L, t, "order", "");
    const std::string part = optString(L, t, "part", "");
    m.colPart = (uint8_t)(part == "builder" ? ColPart::Builder : part == "shaft" ? ColPart::Shaft
                          : part == "capital" ? ColPart::Capital : ColPart::None);
    m.colK = (uint8_t)std::clamp((int)optNumber(L, t, "k", 0), 0, 64);
    m.colN = (uint8_t)std::clamp((int)optNumber(L, t, "n", 0), 0, 64);
    m.colFoot = (float)std::clamp(optNumber(L, t, "foot", 0), 0.0, 16.0);
    if (m.colOrder.empty() || m.colPart == (uint8_t)ColPart::None ||
        (m.colPart == (uint8_t)ColPart::Shaft && (m.colK < 1 || m.colN < 1)))
      return luaL_error(L, "model '%s': column needs an order and a part (builder, shaft or capital; a shaft its k and n)", m.name.c_str());
  }
  lua_pop(L, 1);
  // moulding = {kind = "cornice", part = "builder" | "run" | "outer" | "inner", k = w, n = l}: a part of a
  // self-building moulding (see arch/profilefit.h); a run's k and n: its cross-section (k x k cells) and its length
  lua_getfield(L, 1, "moulding");
  if (lua_istable(L, -1)) {
    const int t = lua_gettop(L);
    m.profKind = optString(L, t, "kind", "");
    const std::string part = optString(L, t, "part", "");
    m.profPart = (uint8_t)(part == "builder" ? ProfPart::Builder : part == "run" ? ProfPart::Run
                           : part == "outer" ? ProfPart::Outer : part == "inner" ? ProfPart::Inner : ProfPart::None);
    m.profK = (uint8_t)std::clamp((int)optNumber(L, t, "k", 0), 0, 64);
    m.profN = (uint8_t)std::clamp((int)optNumber(L, t, "n", 0), 0, 64);
    if (m.profKind.empty() || m.profPart == (uint8_t)ProfPart::None ||
        (m.profPart == (uint8_t)ProfPart::Run && (m.profK < 1 || m.profN < 1)))
      return luaL_error(L, "model '%s': moulding needs a kind and a part (builder, run, outer or inner; a run its k and n)", m.name.c_str());
  }
  lua_pop(L, 1);
  // cells = {w, h, d}: a real-size model, drawn in its real 1/16 units (see ModelDef::cells; a mesh's own size)
  lua_getfield(L, 1, "cells");
  if (lua_istable(L, -1) && !fromFile) {
    for (int k = 0; k < 3; k++) {
      lua_rawgeti(L, -1, k + 1);
      m.cells[k] = (float)lua_tonumber(L, -1);
      lua_pop(L, 1);
      if (m.cells[k] < 0 || m.cells[k] > MAX_MODEL_CELLS)
        return luaL_error(L, "model '%s': cells go from 0 to %.2f voxels (bigger things are made of several blocks)",
                          m.name.c_str(), (double)MAX_MODEL_CELLS);
    }
  }
  lua_pop(L, 1);
  m.generated = h->maker;
  const int id = h->reg->addModel(m);
  if (id < 0) return luaL_error(L, "model '%s': too many models", m.name.c_str());
  lua_pushinteger(L, id);
  return 1;
}
// game.family{prefix = "roman_arch_", module = "arches", fn = "make"}: a family of models made when first needed
// (an arch of any span): a model named prefix.. that is not there is made by module.fn(name), which adds it with
// game.model (it may add others of the family with it). It runs in a Lua state of its own, on any thread.
static int l_family(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  Registry::ModelFamily f{optString(L, 1, "prefix"), h->currentMod, optString(L, 1, "module"), optString(L, 1, "fn")};
  if (f.prefix.empty() || f.module.empty() || f.fn.empty()) return luaL_error(L, "family needs a prefix, a module and a fn");
  if (h->maker) return 0;
  h->reg->families.push_back(f);
  return 0;
}

static int l_pattern(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  Registry::CustomPattern p;
  p.name = optString(L, 1, "name");
  p.glsl = optString(L, 1, "glsl");
  if (p.name.empty() || p.glsl.empty()) return luaL_error(L, "pattern needs name and glsl");
  readSurface(L, p.roughness, p.metal, p.relief);
  for (size_t i = 0; i < h->reg->customPatterns.size(); i++)
    if (h->reg->customPatterns[i].name == p.name) { h->reg->customPatterns[i] = p; lua_pushinteger(L, 32 + (lua_Integer)i); return 1; }
  if (h->reg->customPatterns.size() >= 200) return luaL_error(L, "too many custom patterns");
  h->reg->customPatterns.push_back(p);
  lua_pushinteger(L, 31 + (lua_Integer)h->reg->customPatterns.size());
  return 1;
}

static int l_reaction(lua_State* L) {
  LuaHost* h = host(L);
  Registry::Reaction r{resolveTex(L, 1, h->reg), resolveTex(L, 2, h->reg), lua_isnoneornil(L, 3) ? -1 : resolveTex(L, 3, h->reg),
                       lua_isnoneornil(L, 4) ? -1 : resolveTex(L, 4, h->reg)};
  h->reg->reactions.push_back(r);
  return 0;
}

// game.alias("texture" | "model", name, {"other name", ...}): more names commands know it by
static int l_alias(lua_State* L) {
  LuaHost* h = host(L);
  std::string kind = luaL_checkstring(L, 1), name = luaL_checkstring(L, 2);
  std::vector<std::string> names;
  if (lua_isstring(L, 3)) names.push_back(lua_tostring(L, 3));
  else if (lua_istable(L, 3)) {
    int n = (int)luaL_len(L, 3);
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, 3, i);
      if (lua_isstring(L, -1)) names.push_back(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
  }
  if (kind == "texture") {
    int id = h->reg->textureId(name);
    if (id < 0) return luaL_error(L, "unknown texture '%s'", name.c_str());
    auto& a = h->reg->texturesMut()[(size_t)id].aliases;
    a.insert(a.end(), names.begin(), names.end());
  } else if (kind == "model") {
    int id = h->reg->modelId(name);
    if (id < 0) return luaL_error(L, "unknown model '%s'", name.c_str());
    auto& a = h->reg->modelsMut()[(size_t)id].aliases;
    a.insert(a.end(), names.begin(), names.end());
  } else {
    return luaL_error(L, "game.alias: kind must be \"texture\" or \"model\"");
  }
  h->reg->contentChanged();
  return 0;
}
// game.colours{ {name, "#rrggbb"}, ... }: colour names for commands, the picker and inspect (a later one of a name
// replaces it). game.colours({...}, {pigment = true}): historical pigments, which the picker shows in a row of their own
static int l_colours(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  bool pigment = false;
  if (lua_istable(L, 2)) {
    lua_getfield(L, 2, "pigment");
    pigment = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
  }
  const int n = (int)luaL_len(L, 1);
  for (int i = 1; i <= n; i++) {
    lua_rawgeti(L, 1, i);
    std::string name, hex;
    if (lua_istable(L, -1)) {
      lua_rawgeti(L, -1, 1);
      if (lua_isstring(L, -1)) name = lua_tostring(L, -1);
      lua_pop(L, 1);
      lua_rawgeti(L, -1, 2);
      if (lua_isstring(L, -1)) hex = lua_tostring(L, -1);
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
    uint32_t rgb = 0;
    if (name.empty() || !parseHexColour(hex, rgb)) return luaL_error(L, "game.colours: entry %d is not {name, \"#rrggbb\"}", i);
    h->reg->addColourName(name, rgb, pigment);
  }
  h->reg->contentChanged();
  return 0;
}
static int l_texId(lua_State* L) { lua_pushinteger(L, host(L)->reg->textureId(luaL_checkstring(L, 1))); return 1; }
static int l_modelId(lua_State* L) { lua_pushinteger(L, host(L)->reg->modelId(luaL_checkstring(L, 1))); return 1; }

// a colour from Lua: a colour's name ("vermilion"), "#c03020" (or "c03020") or 0xRRGGBB
static bool luaColour(lua_State* L, int idx, Registry* reg, uint32_t& rgb) {
  if (lua_isinteger(L, idx)) {
    rgb = (uint32_t)lua_tointeger(L, idx) & 0xffffffu;
    return true;
  }
  if (!lua_isstring(L, idx)) return false;
  const std::string s = lua_tostring(L, idx);
  const int ci = s.empty() || s[0] == '#' ? -1 : reg->colourNamed(s);
  if (ci >= 0) {
    rgb = reg->colourNames()[(size_t)ci].rgb;
    return true;
  }
  return parseHexColour(s, rgb);
}
// the colour a table gives one texture: <key> (or its "color" spelling), <key>_mode ("multiply"), <key>_amount
// (0..1); 0 for none
static uint16_t readPaint(lua_State* L, int t, Registry* reg, const std::string& key) {
  std::string k = key;
  lua_getfield(L, t, k.c_str());
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    k = "color" + key.substr(6);
    lua_getfield(L, t, k.c_str());
  }
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  uint32_t rgb = 0;
  const bool ok = luaColour(L, -1, reg, rgb);
  lua_pop(L, 1);
  if (!ok) luaL_error(L, "%s: not a colour (a colour's name, \"#rrggbb\" or 0xRRGGBB)", k.c_str());
  int mode = PAINT_PAINT;
  lua_getfield(L, t, (k + "_mode").c_str());
  if (lua_isstring(L, -1)) mode = paintModeNamed(lua_tostring(L, -1));
  lua_pop(L, 1);
  if (mode <= PAINT_NONE) luaL_error(L, "%s_mode: not a mode (paint, multiply, screen, overlay, soft light...)", k.c_str());
  const double amount = optNumber(L, t, (k + "_amount").c_str(), 1.0);
  return reg->internPaint(Paint::of(rgb, mode, std::clamp((int)std::lround(amount * 255.0), 0, 255)));
}

static void readLayer(lua_State* L, int t, Registry* reg, Layer& l) {
  lua_getfield(L, t, "model"); l.model = (uint16_t)resolveModel(L, -1, reg); lua_pop(L, 1);
  lua_getfield(L, t, "tex"); l.texA = (uint16_t)resolveTex(L, -1, reg); lua_pop(L, 1);
  lua_getfield(L, t, "tex_b"); l.texB = lua_isnil(L, -1) ? l.texA : (uint16_t)resolveTex(L, -1, reg); lua_pop(L, 1);
  lua_getfield(L, t, "mix");
  if (lua_isinteger(L, -1)) l.mix = (uint8_t)lua_tointeger(L, -1);
  else if (lua_isstring(L, -1)) {
    std::string s = strLower(lua_tostring(L, -1));
    for (int i = 0; i < MIX_COUNT; i++) if (strLower(kMixNames[i]) == s) l.mix = (uint8_t)i;
  }
  lua_pop(L, 1);
  l.rot = (uint8_t)((int)optNumber(L, t, "rot", 0) % 24);
  // a transform (turn, mirror, size, offset) read from game.layers, kept as it is
  uint32_t xf = (uint32_t)optNumber(L, t, "xf", 0);
  l.xf = xf < reg->xformCount() ? xf : 0;
  lua_getfield(L, t, "p");
  if (lua_istable(L, -1))
    for (int i = 1; i <= 4; i++) { lua_rawgeti(L, -1, i); if (lua_isnumber(L, -1)) l.p[i - 1] = (uint8_t)std::clamp((int)lua_tointeger(L, -1), 0, 255); lua_pop(L, 1); }
  lua_pop(L, 1);
  // colours: on texture A (colour, colour_mode, colour_amount) and on B (colour_b...)
  l.paintA = readPaint(L, t, reg, "colour");
  l.paintB = readPaint(L, t, reg, "colour_b");
}

// game.state{model=,tex=,...}  or  game.state{{...},{...}}  (static = true: a static block)
static int l_state(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  Layer layers[MAX_LAYERS];
  int n = 0;
  lua_getfield(L, 1, "model");
  lua_getfield(L, 1, "tex");
  bool single = !lua_isnil(L, -1) || !lua_isnil(L, -2);
  lua_pop(L, 2);
  if (single) { readLayer(L, 1, h->reg, layers[0]); n = 1; }
  else {
    int len = (int)luaL_len(L, 1);
    for (int i = 1; i <= len && n < MAX_LAYERS; i++) {
      lua_rawgeti(L, 1, i);
      readLayer(L, lua_gettop(L), h->reg, layers[n++]);
      lua_pop(L, 1);
    }
  }
  uint32_t s = n ? h->reg->internLayers(layers, n) : 0;
  lua_getfield(L, 1, "static");  // (a static block: stays where it is put, whatever is around it)
  if (s && lua_toboolean(L, -1)) s = h->reg->withFixed(s, true);
  lua_pop(L, 1);
  lua_pushinteger(L, s);
  return 1;
}

static int l_layers(lua_State* L) {
  LuaHost* h = host(L);
  uint32_t s = (uint32_t)luaL_checkinteger(L, 1);
  if (s >= h->reg->stateCount()) return 0;
  const BlockState& st = h->reg->state(s);
  lua_createtable(L, st.n, 0);
  for (int i = 0; i < st.n; i++) {
    const Layer& l = st.l[i];
    lua_createtable(L, 0, 6);
    lua_pushstring(L, h->reg->model(l.model).name.c_str()); lua_setfield(L, -2, "model");
    lua_pushstring(L, h->reg->tex(l.texA).name.c_str()); lua_setfield(L, -2, "tex");
    lua_pushstring(L, h->reg->tex(l.texB).name.c_str()); lua_setfield(L, -2, "tex_b");
    lua_pushinteger(L, l.mix); lua_setfield(L, -2, "mix");
    lua_pushinteger(L, l.rot); lua_setfield(L, -2, "rot");
    if (l.xf) {
      lua_pushinteger(L, l.xf);
      lua_setfield(L, -2, "xf");
      // what the transform is (the xf number is this game's own: two games, a host and a visitor, compare these)
      const Xform& x = h->reg->xform(l.xf);
      lua_createtable(L, 0, 5);
      auto ints = [&](const char* key, std::initializer_list<int> v) {
        lua_createtable(L, (int)v.size(), 0);
        int k = 1;
        for (int i : v) { lua_pushinteger(L, i); lua_rawseti(L, -2, k++); }
        lua_setfield(L, -2, key);
      };
      ints("q", {x.q[0], x.q[1], x.q[2], x.q[3]});
      ints("off", {x.off[0], x.off[1], x.off[2]});
      ints("piece", {x.piece[0], x.piece[1], x.piece[2]});
      lua_pushboolean(L, x.mirror & 1); lua_setfield(L, -2, "mirror");
      lua_pushinteger(L, x.sz()); lua_setfield(L, -2, "size");
      lua_setfield(L, -2, "transform");
    }
    // colours, as game.state reads them ("#c03020", "multiply", 0.6)
    auto pushPaint = [&](uint16_t id, const std::string& key) {
      if (!id) return;
      const Paint& pt = h->reg->paint(id);
      lua_pushstring(L, hexColour(pt.rgb()).c_str());
      lua_setfield(L, -2, key.c_str());
      std::string m = kPaintModeNames[pt.mode < PAINT_COUNT ? pt.mode : 0];
      for (char& ch : m) ch = (char)std::tolower((unsigned char)ch);
      lua_pushstring(L, m.c_str());
      lua_setfield(L, -2, (key + "_mode").c_str());
      lua_pushnumber(L, pt.amount / 255.0);
      lua_setfield(L, -2, (key + "_amount").c_str());
    };
    pushPaint(l.paintA, "colour");
    if (l.mix != MIX_NONE) pushPaint(l.paintB, "colour_b");
    lua_createtable(L, 4, 0);
    for (int k = 0; k < 4; k++) { lua_pushinteger(L, l.p[k]); lua_rawseti(L, -2, k + 1); }
    lua_setfield(L, -2, "p");
    lua_rawseti(L, -2, i + 1);
  }
  if (st.fixed) {
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "static");
  }
  return 1;
}

// ====================================================================== world / player API
static int l_get(lua_State* L) {
  if (!g_modHooks.getBlock) return 0;
  lua_pushinteger(L, g_modHooks.getBlock((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3)));
  return 1;
}
static int l_set(lua_State* L) {
  if (g_modHooks.setBlock)
    g_modHooks.setBlock((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3), (uint32_t)luaL_checkinteger(L, 4));
  return 0;
}
static thread_local uint32_t* t_cells = nullptr;
static int l_cget(lua_State* L) {
  int x = (int)luaL_checkinteger(L, 1), y = (int)luaL_checkinteger(L, 2), z = (int)luaL_checkinteger(L, 3);
  if (!t_cells || x < 0 || y < 0 || z < 0 || x >= CS || y >= CS || z >= CS) { lua_pushinteger(L, 0); return 1; }
  lua_pushinteger(L, t_cells[cidx(x, y, z)]);
  return 1;
}
static int l_cset(lua_State* L) {
  int x = (int)luaL_checkinteger(L, 1), y = (int)luaL_checkinteger(L, 2), z = (int)luaL_checkinteger(L, 3);
  if (t_cells && x >= 0 && y >= 0 && z >= 0 && x < CS && y < CS && z < CS) t_cells[cidx(x, y, z)] = (uint32_t)luaL_checkinteger(L, 4);
  return 0;
}
static int l_player(lua_State* L) {
  lua_createtable(L, 0, 7);
  if (g_modHooks.playerPos) {
    vec3 p = g_modHooks.playerPos();  // (metres)
    lua_pushnumber(L, p.x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, p.y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, p.z); lua_setfield(L, -2, "z");
    // the block the feet are in, as commands count (3 blocks a metre)
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, (lua_Integer)std::floor(p.x * VOXELS_PER_METER)); lua_setfield(L, -2, "x");
    lua_pushinteger(L, (lua_Integer)std::floor(p.y * VOXELS_PER_METER + 1e-3f)); lua_setfield(L, -2, "y");
    lua_pushinteger(L, (lua_Integer)std::floor(p.z * VOXELS_PER_METER)); lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "block");
  }
  ivec3 there;
  if (g_modHooks.playerThere && g_modHooks.playerThere(there)) {  // the block looked at (nil: the sky)
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, there.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, there.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, there.z); lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "there");
  }
  if (g_modHooks.playerLook) {
    vec2 l = g_modHooks.playerLook();
    lua_pushnumber(L, l.x); lua_setfield(L, -2, "yaw");
    lua_pushnumber(L, l.y); lua_setfield(L, -2, "pitch");
  }
  if (g_modHooks.playerFlying) { lua_pushboolean(L, g_modHooks.playerFlying()); lua_setfield(L, -2, "flying"); }
  if (g_modHooks.heldSlot) { lua_pushinteger(L, g_modHooks.heldSlot() + 1); lua_setfield(L, -2, "slot"); }
  return 1;
}
static int l_teleport(lua_State* L) {
  if (g_modHooks.teleport) g_modHooks.teleport(vec3((float)luaL_checknumber(L, 1), (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3)));
  return 0;
}
static int l_fly(lua_State* L) { if (g_modHooks.setFlying) g_modHooks.setFlying(lua_toboolean(L, 1)); return 0; }
static int l_hotbar(lua_State* L) {
  int slot = (int)luaL_checkinteger(L, 1) - 1;
  if (!lua_isnoneornil(L, 2)) { if (g_modHooks.hotbarSet) g_modHooks.hotbarSet(slot, (uint32_t)luaL_checkinteger(L, 2)); return 0; }
  lua_pushinteger(L, g_modHooks.hotbarGet ? g_modHooks.hotbarGet(slot) : 0);
  return 1;
}
static int l_chat(lua_State* L) { if (g_modHooks.chat) g_modHooks.chat(luaL_checkstring(L, 1)); return 0; }
// game.show(text [, kind]): a line in this screen's chat only, not said by anyone (kind: "info", "done", "error",
// "warning")
static int l_show(lua_State* L) {
  std::string k = luaL_optstring(L, 2, "");
  int kind = k == "info" ? 0 : k == "done" ? 1 : k == "error" ? 2 : k == "warning" ? 3 : -1;
  if (g_modHooks.show) g_modHooks.show(luaL_checkstring(L, 1), kind);
  return 0;
}
// game.chat_live([title [, text]]): a faint block under this screen's chat that is not a chat line: the title, then
// the last lines of text (what is happening now, such as a long job's progress). Each call replaces it; no
// arguments remove it.
static int l_chatLive(lua_State* L) {
  if (g_modHooks.chatLive) g_modHooks.chatLive(luaL_optstring(L, 1, ""), luaL_optstring(L, 2, ""));
  return 0;
}
static int l_toast(lua_State* L) { if (g_modHooks.toast) g_modHooks.toast(luaL_checkstring(L, 1)); return 0; }
static int l_send(lua_State* L) { if (g_modHooks.netSend) g_modHooks.netSend(luaL_checkstring(L, 1), luaL_checkstring(L, 2)); return 0; }
static uint32_t luaColor(lua_State* L, int idx) {
  if (lua_isstring(L, idx) && !lua_isnumber(L, idx)) return parseColor(lua_tostring(L, idx));
  if (lua_isinteger(L, idx)) { uint32_t v = (uint32_t)lua_tointeger(L, idx); return ((v >> 16) & 255) | (v & 0xff00) | ((v & 255) << 16) | 0xff000000u; }
  return 0xffffffffu;
}
static int l_text(lua_State* L) {
  if (g_modHooks.drawText)
    g_modHooks.drawText((float)luaL_checknumber(L, 1), (float)luaL_checknumber(L, 2), luaL_checkstring(L, 3), (float)luaL_optnumber(L, 4, 2), luaColor(L, 5));
  return 0;
}
// game.text_width(text [, size]): how wide and how tall game.text draws it (UI units)
static int l_textWidth(lua_State* L) {
  vec2 s = g_modHooks.textSize ? g_modHooks.textSize(luaL_checkstring(L, 1), (float)luaL_optnumber(L, 2, 2)) : vec2(0, 0);
  lua_pushnumber(L, s.x);
  lua_pushnumber(L, s.y);
  return 2;
}
static int l_rect(lua_State* L) {
  if (g_modHooks.drawRect)
    g_modHooks.drawRect((float)luaL_checknumber(L, 1), (float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3), (float)luaL_checknumber(L, 4), luaColor(L, 5));
  return 0;
}
static int l_setting(lua_State* L) {
  std::string k = luaL_checkstring(L, 1);
  if (!lua_isnoneornil(L, 2)) { if (g_modHooks.setSetting) g_modHooks.setSetting(k, luaL_tolstring(L, 2, nullptr)); return 0; }
  std::string v = g_modHooks.getSetting ? g_modHooks.getSetting(k) : "";
  lua_pushstring(L, v.c_str());
  return 1;
}
// game.time() -> time of day 0..1 (0 midnight, 0.5 noon), day number; game.time(t [, day]) sets the world's clock
static int l_time(lua_State* L) {
  const double d = g_modHooks.getTime ? g_modHooks.getTime() : 0.5;
  if (!lua_isnoneornil(L, 1)) {
    double t = luaL_checknumber(L, 1);
    t -= std::floor(t);
    const double day = lua_isnoneornil(L, 2) ? std::floor(d) : std::max(0.0, std::floor(luaL_checknumber(L, 2)));
    if (g_modHooks.setTime) g_modHooks.setTime(day + t);
    return 0;
  }
  lua_pushnumber(L, d - std::floor(d));
  lua_pushinteger(L, (lua_Integer)std::floor(d));
  return 2;
}
static int l_log(lua_State* L) {
  LuaHost* h = host(L);
  std::string s;
  int n = lua_gettop(L);
  for (int i = 1; i <= n; i++) { if (i > 1) s += " "; s += luaL_tolstring(L, i, nullptr); lua_pop(L, 1); }
  logInfo("[mod %s] %s", h->currentMod.c_str(), s.c_str());
  h->log.push_back(s);
  if (h->log.size() > 100) h->log.erase(h->log.begin());
  return 0;
}
static int l_read(lua_State* L) {  // read a file from the mod being loaded
  LuaHost* h = host(L);
  std::vector<uint8_t> d;
  if (!h->readFile || !h->readFile(luaL_checkstring(L, 1), d)) return 0;
  lua_pushlstring(L, (const char*)d.data(), d.size());
  return 1;
}
static int l_require(lua_State* L) {  // load another lua file from the current mod
  LuaHost* h = host(L);
  std::string f = luaL_checkstring(L, 1);
  if (!strEndsWith(f, ".lua")) f += ".lua";
  std::vector<uint8_t> d;
  if (!h->readFile || !h->readFile(f, d)) return luaL_error(L, "file '%s' not found in mod %s", f.c_str(), h->currentMod.c_str());
  std::string name = "@" + h->currentMod + "/" + f;
  if (luaL_loadbuffer(L, (const char*)d.data(), d.size(), name.c_str()) != LUA_OK) return lua_error(L);
  lua_call(L, 0, 1);
  return 1;
}
static int l_on(lua_State* L) {
  LuaHost* h = host(L);
  const char* ev = luaL_checkstring(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  lua_getfield(L, LUA_REGISTRYINDEX, "trivox_events");
  lua_getfield(L, -1, ev);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, ev);
  }
  lua_pushvalue(L, 2);
  lua_rawseti(L, -2, (lua_Integer)luaL_len(L, -2) + 1);
  lua_pop(L, 2);
  (void)h;
  return 0;
}


// ====================================================================== commands
// Json <-> Lua (a command's context and values, a command block's data)
static void pushJson(lua_State* L, const Json& j) {
  switch (j.type) {
    case Json::Bool: lua_pushboolean(L, j.b); break;
    case Json::Num:
      if (j.n == std::floor(j.n) && std::fabs(j.n) < 9e15) lua_pushinteger(L, (lua_Integer)j.n);
      else lua_pushnumber(L, j.n);
      break;
    case Json::Str: lua_pushlstring(L, j.s.data(), j.s.size()); break;
    case Json::Arr:
      lua_createtable(L, (int)j.a.size(), 0);
      for (size_t i = 0; i < j.a.size(); i++) {
        pushJson(L, j.a[i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
      }
      break;
    case Json::Obj:
      lua_createtable(L, 0, (int)j.o.size());
      for (auto& e : j.o) {
        pushJson(L, e.second);
        lua_setfield(L, -2, e.first.c_str());
      }
      break;
    default: lua_pushnil(L); break;
  }
}
static Json toJson(lua_State* L, int idx, int depth = 0) {
  idx = lua_absindex(L, idx);
  switch (lua_type(L, idx)) {
    case LUA_TBOOLEAN: return Json(lua_toboolean(L, idx) != 0);
    case LUA_TNUMBER: return Json((double)lua_tonumber(L, idx));
    case LUA_TSTRING: return Json(std::string(lua_tostring(L, idx)));
    case LUA_TTABLE: {
      if (depth > 16) return Json();
      lua_Integer n = (lua_Integer)luaL_len(L, idx);
      if (n > 0) {
        Json a = Json::array();
        for (lua_Integer i = 1; i <= n; i++) {
          lua_rawgeti(L, idx, i);
          a.push(toJson(L, -1, depth + 1));
          lua_pop(L, 1);
        }
        return a;
      }
      Json o = Json::object();
      lua_pushnil(L);
      while (lua_next(L, idx)) {
        if (lua_type(L, -2) == LUA_TSTRING) o[lua_tostring(L, -2)] = toJson(L, -1, depth + 1);
        lua_pop(L, 1);
      }
      return o;
    }
    default: return Json();
  }
}

// the kind of value a phrase takes, by its Lua name
static uint32_t kindNamed(const std::string& k) {
  static const std::pair<const char*, uint32_t> kinds[] = {
      {"number", cmd::K_NUM}, {"num", cmd::K_NUM}, {"pos", cmd::K_POS}, {"position", cmd::K_POS}, {"place", cmd::K_POS},
      {"area", cmd::K_AREA}, {"target", cmd::K_TARGET}, {"blocks", cmd::K_TARGET}, {"filter", cmd::K_FILTER},
      {"block", cmd::K_BLOCK}, {"players", cmd::K_PLAYERS}, {"player", cmd::K_PLAYERS}, {"duration", cmd::K_DURATION},
      {"time", cmd::K_DURATION}, {"angle", cmd::K_ANGLE}, {"axis", cmd::K_AXIS}, {"direction", cmd::K_DIR},
      {"dir", cmd::K_DIR}, {"text", cmd::K_TEXT}, {"bool", cmd::K_BOOL}, {"boolean", cmd::K_BOOL},
      {"commands", cmd::K_GROUP}, {"group", cmd::K_GROUP}, {"condition", cmd::K_COND}, {"word", cmd::K_WORD},
      {"name", cmd::K_NAME}, {"size", cmd::K_SIZE}, {"any", cmd::K_ANY}};
  for (auto& e : kinds)
    if (k == e.first) return e.second;
  return 0;
}

// game.command{ name = "greet|hello", help = "...", object = "players", phrases = { {"with", "text", "what to say"} },
//   flags = {"loud|shout"}, examples = {"greet everyone with hi"}, run = function(ctx, args) ... end }
static int l_command(lua_State* L) {
  LuaHost* h = host(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  cmd::CmdDef c;
  c.names = optString(L, 1, "name");
  std::string syn = optString(L, 1, "synonyms");
  if (lua_getfield(L, 1, "synonyms") == LUA_TTABLE) {
    std::vector<std::string> v;
    lua_pop(L, 1);
    readStrings(L, 1, "synonyms", v);
    for (auto& x : v) c.names += "|" + x;
  } else {
    lua_pop(L, 1);
    if (!syn.empty()) c.names += "|" + syn;
  }
  c.help = optString(L, 1, "help", "a command from the mod " + h->currentMod);
  c.group = optString(L, 1, "group", "Mods");
  c.more = optString(L, 1, "more");
  std::string eff = optString(L, 1, "effect", "reads");
  c.effect = eff == "creates" ? cmd::O_CREATES : eff == "destroys" ? cmd::O_DESTROYS : cmd::O_READS;
  std::string obj = optString(L, 1, "object");
  if (!obj.empty()) {
    c.object = kindNamed(obj);
    if (!c.object) return luaL_error(L, "game.command: unknown kind of value '%s'", obj.c_str());
    c.objectHelp = optString(L, 1, "object_help", obj);
    c.objectRequired = optBool(L, 1, "object_required", false);
  }
  if (lua_getfield(L, 1, "phrases") == LUA_TTABLE) {
    int n = (int)luaL_len(L, -1);
    for (int i = 1; i <= n; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_istable(L, -1)) {
        int t = lua_gettop(L);
        lua_rawgeti(L, t, 1);
        std::string keys = lua_isstring(L, -1) ? lua_tostring(L, -1) : optString(L, t, "keys");
        lua_pop(L, 1);
        lua_rawgeti(L, t, 2);
        std::string kind = lua_isstring(L, -1) ? lua_tostring(L, -1) : optString(L, t, "kind", "any");
        lua_pop(L, 1);
        lua_rawgeti(L, t, 3);
        std::string help = lua_isstring(L, -1) ? lua_tostring(L, -1) : optString(L, t, "help");
        lua_pop(L, 1);
        cmd::PhraseDef p;
        p.keys = keys;
        p.kind = kindNamed(kind);
        if (!p.kind) return luaL_error(L, "game.command: unknown kind of value '%s'", kind.c_str());
        p.required = optBool(L, t, "required", false);
        p.help = help;
        c.phrases.push_back(p);
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
  readStrings(L, 1, "flags", c.flags);
  readStrings(L, 1, "examples", c.examples);
  if (lua_getfield(L, 1, "run") != LUA_TFUNCTION) return luaL_error(L, "game.command: run = function(ctx, args) is missing");
  c.modRef = luaL_ref(L, LUA_REGISTRYINDEX);
  c.mod = h->currentMod;
  std::string why;
  if (!cmd::addModCommand(std::move(c), why)) return luaL_error(L, "game.command: %s", why.c_str());
  return 0;
}

// game.run("fill selection with stone; say done" [, on_done | {on_done = fn, undo = "name"}]) -> job: runs commands as
// you (what they say goes to the chat). job.ok: whether the line could be read (job.error, job.column: the mistake);
// once it has finished, job.done, job.blocks (blocks changed) and job.error (what went wrong) are set and on_done(job)
// is called (in a later frame, never inside game.run). Lines with the same undo name undo together.
static int l_run(lua_State* L) {
  std::string line = luaL_checkstring(L, 1);
  LuaHost* h = host(L);
  int fnArg = 0;
  ModHooks::JobOpts opts;
  if (lua_isfunction(L, 2)) {
    fnArg = 2;
  } else if (lua_istable(L, 2)) {
    lua_getfield(L, 2, "undo");
    if (lua_isstring(L, -1)) opts.undoGroup = std::string("mod ") + h->currentMod + ": " + lua_tostring(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 2, "quiet");
    opts.quiet = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, 2, "on_done");
    if (lua_isfunction(L, -1)) fnArg = lua_gettop(L);
    else lua_pop(L, 1);
  } else if (!lua_isnoneornil(L, 2)) {
    return luaL_error(L, "game.run(line [, on_done | {on_done = function, undo = name}])");
  }
  lua_createtable(L, 0, 6);  // the job
  int job = lua_gettop(L);
  lua_pushstring(L, line.c_str());
  lua_setfield(L, job, "line");
  if (!g_modHooks.runJob) {
    if (g_modHooks.runCommand) g_modHooks.runCommand(line);
    lua_pushboolean(L, 1);
    lua_setfield(L, job, "ok");
    return 1;
  }
  int jobRef = LUA_NOREF, fnRef = LUA_NOREF;
  lua_pushvalue(L, job);
  jobRef = luaL_ref(L, LUA_REGISTRYINDEX);
  if (fnArg) {
    lua_pushvalue(L, fnArg);
    fnRef = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  uint32_t gen = h->generation;
  auto endedP = std::make_shared<bool>(false);  // (told later, or at once when it ran to the end inside game.run)
  auto r = g_modHooks.runJob(line, opts, [h, gen, jobRef, fnRef, endedP](bool ok, int64_t blocks, const std::string& err,
                                                                         const std::vector<std::string>& said) {
    std::lock_guard<std::recursive_mutex> lk(h->mu);
    *endedP = true;
    if (h->generation != gen || !h->L) return;
    h->jobsEnded.push_back({jobRef, fnRef, ok, blocks, err, said});
  });
  lua_pushboolean(L, r.ok);
  lua_setfield(L, job, "ok");
  if (!r.ok) {
    lua_pushstring(L, r.error.c_str());
    lua_setfield(L, job, "error");
    if (r.column > 0) {
      lua_pushinteger(L, r.column);
      lua_setfield(L, job, "column");
    }
  }
  if (r.task) {
    lua_pushinteger(L, r.task);
    lua_setfield(L, job, "task");
  }
  bool ended = *endedP;
  if (!r.ok || (!r.task && !ended)) {
    // nothing will run (a mistake in it, an empty line, or it runs where the world is): done now, on_done not called
    // when it could not be read
    if (r.ok && !ended) h->jobsEnded.push_back({jobRef, fnRef, true, 0, "", {}});
    else {
      lua_pushboolean(L, 1);
      lua_setfield(L, job, "done");
      lua_pushinteger(L, 0);
      lua_setfield(L, job, "blocks");
      luaL_unref(L, LUA_REGISTRYINDEX, jobRef);
      if (fnRef != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, fnRef);
    }
  }
  lua_settop(L, job);
  return 1;
}

// game.shape{...} and game.carve{...}: a table made into a line of the shape or carve command, run as game.run runs
// it (undo, quiet and on_done as there). Numbers as words, places as {x, y, z} (or a place's words, "there")
namespace {
std::string luaNum(double v) {
  char b[40];
  std::snprintf(b, sizeof b, "%.9g", v);
  return b;
}

// field `key` of the table at 1 as words: a number, a string, or a list of numbers ({x, y, z} or {x = , y = , z = });
// false when it is not there
bool fieldWords(lua_State* L, const char* key, std::string& out) {
  out.clear();
  lua_getfield(L, 1, key);
  bool ok = true;
  if (lua_type(L, -1) == LUA_TNUMBER) out = luaNum(lua_tonumber(L, -1));
  else if (lua_type(L, -1) == LUA_TSTRING) out = lua_tostring(L, -1);
  else if (lua_istable(L, -1)) {
    const char* xyz[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; i++) {
      lua_rawgeti(L, -1, i + 1);
      if (lua_type(L, -1) != LUA_TNUMBER) {
        lua_pop(L, 1);
        lua_getfield(L, -1, xyz[i]);
      }
      if (lua_type(L, -1) == LUA_TNUMBER) out += (out.empty() ? "" : " ") + luaNum(lua_tonumber(L, -1));
      lua_pop(L, 1);
    }
    ok = !out.empty();
  } else ok = false;
  lua_pop(L, 1);
  return ok;
}

bool fieldTrue(lua_State* L, const char* key) {
  lua_getfield(L, 1, key);
  const bool on = lua_toboolean(L, -1) != 0;
  lua_pop(L, 1);
  return on;
}

// the table's phrases and flags after the command's name (only those the command has; it says when one is wrong)
void shapeWords(lua_State* L, std::string& line, bool carve) {
  std::string w;
  static const char* const kNums[] = {"radius", "height", "diameter", "width", "depth", "sides", "tube", "turns",
                                      "tread", "band", "scale"};
  for (const char* k : kNums)
    if (fieldWords(L, k, w)) line += std::string(" ") + k + " " + w;
  if (fieldWords(L, "size", w)) line += " size " + w;
  if (fieldWords(L, "sized", w)) line += " sized " + w;
  if (!carve && fieldWords(L, "thickness", w)) line += " thickness " + w;
  if (fieldWords(L, "at", w)) line += " at " + w;
  if (fieldWords(L, "pointing", w)) line += " pointing " + w;
  for (const char* k : {"turned", "tilted", "rolled"})
    if (fieldWords(L, k, w)) line += std::string(" ") + k + " " + w;
  if (fieldWords(L, carve ? "only" : "replacing", w)) line += (carve ? " only " : " replacing ") + w;
  if (!carve)
    for (const char* k : {"hollow", "open", "keep"})
      if (fieldTrue(L, k)) line += std::string(" ") + k;
  if (fieldTrue(L, "stepped")) line += " stepped";
  if (fieldTrue(L, "force")) line += " force";
}

// the line made, then game.run(line, the table)
int runMade(lua_State* L, const std::string& line) {
  lua_settop(L, 1);
  lua_pushstring(L, line.c_str());
  lua_insert(L, 1);
  return l_run(L);
}
}  // namespace

// game.shape{"sphere", block = "stone", radius = 6, at = {x, y, z}, hollow = true, stepped = true, undo = "tower"}
static int l_shape(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  std::string kind, w;
  lua_rawgeti(L, 1, 1);
  if (lua_isstring(L, -1)) kind = lua_tostring(L, -1);
  lua_pop(L, 1);
  if (kind.empty() && fieldWords(L, "shape", w)) kind = w;
  if (kind.empty()) return luaL_error(L, "game.shape{\"sphere\", block = \"stone\", radius = 5, at = {x, y, z}}: which shape?");
  std::string line = kind;
  if (fieldWords(L, "text", w)) line += " \"" + w + "\"";
  if (fieldWords(L, "block", w)) line += " of " + w;
  shapeWords(L, line, false);
  return runMade(L, line);
}

// game.carve{"sphere", radius = 3, at = {x, y, z}} carves a shape; game.carve{with = "slab stone", at = {x, y, z},
// tilted = 30, sized = 2} carves a block's shape
static int l_carve(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  std::string kind, w;
  lua_rawgeti(L, 1, 1);
  if (lua_isstring(L, -1)) kind = lua_tostring(L, -1);
  lua_pop(L, 1);
  if (kind.empty() && fieldWords(L, "shape", w)) kind = w;
  std::string line;
  if (fieldWords(L, "with", w)) line = "carve with " + w;
  else if (!kind.empty()) line = "carve " + kind;
  else return luaL_error(L, "game.carve{\"sphere\", radius = 3, at = {x, y, z}} or game.carve{with = \"slab stone\", at = {x, y, z}}");
  shapeWords(L, line, true);
  return runMade(L, line);
}

// game.stamp{from = {x, y, z}, to = {x, y, z}, at = {x, y, z}, turned = 30, around = "x", sized = 2, copies = 6,
// stepped = true, carved = true}: what the box holds (or area = "selection", any area's words) lands at `at` as the
// stamp command lands it (paste's turns, sizes, copies and carving), nobody's clipboard touched
static int l_stamp(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  std::string w, a, b;
  std::string line = "stamp";
  if (fieldWords(L, "area", w)) line += " " + w;
  else if (fieldWords(L, "from", a) && fieldWords(L, "to", b)) line += " from " + a + " to " + b;
  else return luaL_error(L, "game.stamp{from = {x, y, z}, to = {x, y, z}, at = {x, y, z}}: what to stamp?");
  if (!fieldWords(L, "at", w)) return luaL_error(L, "game.stamp{from = ..., to = ..., at = {x, y, z}}: where it goes?");
  line += " at " + w;
  for (const char* k : {"turned", "around", "mirrored", "sized", "copies"})
    if (fieldWords(L, k, w)) line += std::string(" ") + k + " " + w;
  if (fieldTrue(L, "stepped")) line += " stepped";
  if (fieldTrue(L, "carved")) line += " carved";
  if (fieldTrue(L, "skip_air")) line += " skip air";
  if (fieldTrue(L, "force")) line += " force";
  return runMade(L, line);
}

// game.after(seconds, fn): fn runs once that much time has passed (in a frame of its own)
static int l_after(lua_State* L) {
  double s = luaL_checknumber(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  LuaHost* h = host(L);
  lua_pushvalue(L, 2);
  int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  h->timers.push_back({h->clock + std::max(0.0, s), ref});
  return 0;
}

// game.command_block(x, y, z) -> {text=, trigger=, param=, ...} or nil; game.command_block(x, y, z, data) sets it
static int l_commandBlock(lua_State* L) {
  ivec3 p((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3));
  if (lua_isnoneornil(L, 4)) {
    Json j;
    if (!g_modHooks.cmdBlockGet || !g_modHooks.cmdBlockGet(p, j)) return 0;
    pushJson(L, j);
    return 1;
  }
  luaL_checktype(L, 4, LUA_TTABLE);
  Json j = toJson(L, 4);
  bool ok = g_modHooks.cmdBlockSet && g_modHooks.cmdBlockSet(p, j);
  lua_pushboolean(L, ok);
  return 1;
}

// a mod's command running: its function gets the context and the values; it may return what to say, or false and
// why it failed
static bool runModCommand(LuaHost& h, const cmd::CmdDef& d, const Json& ctx, const Json& args, std::string& said, std::string& err) {
  std::lock_guard<std::recursive_mutex> lk(h.mu);
  lua_State* L = h.L;
  if (!L || d.modRef < 0) return err = "the mod that added `" + d.name() + "` is not running", false;
  lua_rawgeti(L, LUA_REGISTRYINDEX, d.modRef);
  pushJson(L, ctx);
  pushJson(L, args);
  if (lua_pcall(L, 2, 2, 0) != LUA_OK) {
    err = d.name() + " (" + d.mod + "): " + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
    lua_pop(L, 1);
    h.log.push_back("error in command " + d.name() + ": " + err);
    if (h.log.size() > 100) h.log.erase(h.log.begin());
    return false;
  }
  bool ok = true;
  if (lua_isboolean(L, -2) && !lua_toboolean(L, -2)) {
    ok = false;
    if (lua_isstring(L, -1)) err = lua_tostring(L, -1);
  } else if (lua_isstring(L, -2)) {
    said = lua_tostring(L, -2);
  }
  lua_pop(L, 2);
  return ok;
}


// ====================================================================== JSON, a world's files
// game.json(value [, pretty]) -> text; game.unjson(text) -> value (nil and why when it is not JSON)
static int l_json(lua_State* L) {
  std::string s = toJson(L, 1).dump(lua_toboolean(L, 2) ? 2 : 0);
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}
static int l_unjson(lua_State* L) {
  size_t n = 0;
  const char* s = luaL_checklstring(L, 1, &n);
  bool ok = false;
  Json j = Json::parse(std::string(s, n), &ok);
  if (!ok) {
    lua_pushnil(L);
    lua_pushstring(L, "not JSON");
    return 2;
  }
  pushJson(L, j);
  return 1;
}

// game.store(name) -> text (nil: none); game.store(name, text [, "append"]) keeps it (or adds to its end) in the
// open world's folder (mods/<name>), with the world. Names: letters, digits, - _ and ., up to 64.
static bool storePath(lua_State* L, std::string& out) {
  std::string name = luaL_checkstring(L, 1);
  bool fine = !name.empty() && name.size() <= 64 && name.find("..") == std::string::npos && name[0] != '.';
  for (char c : name) fine = fine && (std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.');
  if (!fine) return luaL_error(L, "game.store: a name of letters, digits, - _ and . (up to 64)"), false;
  std::string dir = g_modHooks.worldDir ? g_modHooks.worldDir() : std::string();
  if (dir.empty()) return false;
  dir = pathJoin(dir, "mods");
  makeDirs(dir);
  out = pathJoin(dir, name);
  return true;
}
static int l_store(lua_State* L) {
  std::string path;
  if (!storePath(L, path)) return 0;
  if (lua_isnoneornil(L, 2)) {
    std::vector<uint8_t> d;
    if (!readFile(path, d)) return 0;
    lua_pushlstring(L, (const char*)d.data(), d.size());
    return 1;
  }
  size_t n = 0;
  const char* s = luaL_checklstring(L, 2, &n);
  const bool append = lua_isstring(L, 3) && std::string(lua_tostring(L, 3)) == "append";
  FILE* f = std::fopen(path.c_str(), append ? "ab" : "wb");
  bool ok = f && std::fwrite(s, 1, n, f) == n;
  if (f) ok = std::fclose(f) == 0 && ok;
  lua_pushboolean(L, ok);
  return 1;
}

// game.hosting(): whether this side runs the world (alone, or as the host of a shared game)
static int l_hosting(lua_State* L) {
  lua_pushboolean(L, !g_modHooks.hosting || g_modHooks.hosting());
  return 1;
}

// game.events(since[, max]): the game's log after line number `since` (0: all it keeps, the last 20,000 lines), the
// oldest first, each {seq, t, kind, text}; and the number of the last line (pass it next time for what is new).
// Kinds: chat, command, command said, command error, break, place, join, quit, zone, behaviour, behaviour error,
// picture, info, error (what the game and mods print) and what mods note.
static int l_events(lua_State* L) {
  uint64_t since = (uint64_t)std::max<lua_Integer>(0, luaL_optinteger(L, 1, 0));
  size_t max = (size_t)std::clamp<lua_Integer>(luaL_optinteger(L, 2, 1000), 1, 20000);
  std::vector<LogEntry> got;
  uint64_t last = eventLogSince(since, got, max);
  lua_createtable(L, (int)got.size(), 0);
  for (size_t i = 0; i < got.size(); i++) {
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, (lua_Integer)got[i].seq); lua_setfield(L, -2, "seq");
    lua_pushnumber(L, got[i].t); lua_setfield(L, -2, "t");
    lua_pushlstring(L, got[i].kind.data(), got[i].kind.size()); lua_setfield(L, -2, "kind");
    lua_pushlstring(L, got[i].text.data(), got[i].text.size()); lua_setfield(L, -2, "text");
    lua_rawseti(L, -2, (lua_Integer)i + 1);
  }
  lua_pushinteger(L, (lua_Integer)last);
  return 2;
}
// game.note(kind, text): a line of a mod's own into the game log
static int l_note(lua_State* L) {
  eventLog(luaL_checkstring(L, 1), luaL_checkstring(L, 2));
  return 0;
}

static std::string base64(const uint8_t* d, size_t n) {
  static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string s;
  s.reserve((n + 2) / 3 * 4);
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    s += k[(v >> 18) & 63];
    s += k[(v >> 12) & 63];
    s += i + 1 < n ? k[(v >> 6) & 63] : '=';
    s += i + 2 < n ? k[v & 63] : '=';
  }
  return s;
}
// game.base64(bytes): bytes as base64 text
static int l_base64(lua_State* L) {
  size_t n = 0;
  const char* d = luaL_checklstring(L, 1, &n);
  std::string s = base64((const uint8_t*)d, n);
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}
// game.picture(name): a picture the `picture` command took (by its name: "picture 1", "castle"), as PNG bytes, and
// where its file is; nil when there is none
static int l_picture(lua_State* L) {
  std::string name = luaL_checkstring(L, 1), file;
  for (char c : name) file += std::isalnum((unsigned char)c) || c == '-' || c == '_' ? (char)std::tolower((unsigned char)c) : '_';
  std::string dir = g_modHooks.worldDir ? g_modHooks.worldDir() : std::string();
  if (dir.empty() || file.empty()) return 0;
  std::string path = pathJoin(pathJoin(dir, "pictures"), file + ".png");
  std::vector<uint8_t> d;
  if (!readFile(path, d)) return 0;
  lua_pushlstring(L, (const char*)d.data(), d.size());
  lua_pushstring(L, path.c_str());
  return 2;
}

// `lua <code>` (the command): print() comes back as its output; an expression alone gives its value back
static int l_capturePrint(lua_State* L) {
  LuaHost* h = host(L);
  std::string s;
  int n = lua_gettop(L);
  for (int i = 1; i <= n; i++) { if (i > 1) s += "\t"; s += luaL_tolstring(L, i, nullptr); lua_pop(L, 1); }
  if (h->capture && h->capture->size() < (1u << 20)) *h->capture += s + "\n";
  return 0;
}
static void luaBudget(lua_State* L, lua_Debug*) { luaL_error(L, "it ran too long (100 million steps): a loop that never ends?"); }
static bool runLuaCommand(LuaHost& h, lua_State* L, const std::string& code, std::string& out) {
  std::lock_guard<std::recursive_mutex> lk(h.mu);
  if (!L) { out = "Lua is not running"; return false; }
  int top = lua_gettop(L);
  lua_Hook oldHook = lua_gethook(L);
  int oldMask = lua_gethookmask(L), oldCount = lua_gethookcount(L);
  std::string* oldCapture = h.capture;
  lua_getglobal(L, "print");
  int oldPrint = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushcfunction(L, l_capturePrint);
  lua_setglobal(L, "print");
  h.capture = &out;
  lua_sethook(L, luaBudget, LUA_MASKCOUNT, 100000000);
  auto finish = [&](bool ok) {
    if (!ok) out += lua_tostring(L, -1) ? lua_tostring(L, -1) : "unknown error";
    lua_sethook(L, oldHook, oldMask, oldCount);
    lua_settop(L, top);
    lua_rawgeti(L, LUA_REGISTRYINDEX, oldPrint);
    lua_setglobal(L, "print");
    luaL_unref(L, LUA_REGISTRYINDEX, oldPrint);
    h.capture = oldCapture;
    return ok;
  };
  std::string asExpr = "return " + code;
  if (luaL_loadbuffer(L, asExpr.c_str(), asExpr.size(), "=lua") != LUA_OK) {
    lua_pop(L, 1);
    if (luaL_loadbuffer(L, code.c_str(), code.size(), "=lua") != LUA_OK) return finish(false);
  }
  if (lua_pcall(L, 0, LUA_MULTRET, 0) != LUA_OK) return finish(false);
  int n = lua_gettop(L);
  for (int i = top + 1; i <= n; i++) {
    out += luaL_tolstring(L, i, nullptr);
    out += i < n ? "\t" : "\n";
    lua_pop(L, 1);
  }
  return finish(true);
}
// game.lua(code) -> ok, output: runs Lua the way the `lua` command does (print() and the value of an expression come
// back as its output; a loop that never ends stops after 100 million steps)
static int l_lua(lua_State* L) {
  std::string code = luaL_checkstring(L, 1), out;
  bool ok = runLuaCommand(*host(L), L, code, out);
  lua_pushboolean(L, ok);
  lua_pushlstring(L, out.data(), out.size());
  return 2;
}
// game.docs() -> the titles of the lessons and of the reference's parts; game.docs(topic) -> the part of the built-in
// command docs (data/docs/commands.md) whose title matches best (a lesson, a command, "Textures", "Models"...)
static int l_docs(lua_State* L) {
  std::string all = cmd::docsText();
  struct Part { size_t at, end; int level; std::string title; };
  std::vector<Part> parts;
  for (size_t i = 0; i < all.size();) {
    size_t nl = all.find('\n', i);
    if (nl == std::string::npos) nl = all.size();
    if (all.compare(i, 3, "## ") == 0 || all.compare(i, 4, "### ") == 0) {
      int lv = all[i + 2] == '#' ? 3 : 2;
      for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (it->end) break;
        if (it->level >= lv) it->end = i;
      }
      parts.push_back({i, 0, lv, all.substr(i + (size_t)lv + 1, nl - i - (size_t)lv - 1)});
    }
    i = nl + 1;
  }
  for (auto& p : parts)
    if (!p.end) p.end = all.size();
  if (lua_isnoneornil(L, 1)) {
    std::string s;
    for (auto& p : parts) s += (p.level == 2 ? "\n" : ", ") + p.title;
    lua_pushstring(L, s.c_str());
    return 1;
  }
  auto low = [](std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  };
  std::string q = low(luaL_checkstring(L, 1));
  int best = -1, bestScore = 0;
  for (size_t i = 0; i < parts.size(); i++) {
    std::string t = low(parts[i].title);
    int sc = t == q ? 100 : t == "commands: " + q ? 90 : t.find(q) != std::string::npos ? 50 - (int)(t.size() - q.size()) / 4 : 0;
    if (sc > bestScore) bestScore = sc, best = (int)i;
  }
  if (best < 0) return 0;
  const Part& p = parts[(size_t)best];
  std::string s = all.substr(p.at, std::min<size_t>(p.end - p.at, 16000));
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}

static const luaL_Reg kGameFns[] = {
    {"texture", l_texture}, {"model", l_model}, {"family", l_family}, {"pattern", l_pattern}, {"reaction", l_reaction}, {"alias", l_alias},
    {"colours", l_colours}, {"colors", l_colours},
    {"tex_id", l_texId}, {"model_id", l_modelId}, {"state", l_state}, {"layers", l_layers},
    {"get", l_get}, {"set", l_set}, {"cget", l_cget}, {"cset", l_cset},
    {"player", l_player}, {"teleport", l_teleport}, {"fly", l_fly}, {"hotbar", l_hotbar},
    {"chat", l_chat}, {"toast", l_toast}, {"show", l_show}, {"chat_live", l_chatLive}, {"send", l_send}, {"text", l_text}, {"text_width", l_textWidth}, {"rect", l_rect},
    {"setting", l_setting}, {"time", l_time}, {"log", l_log}, {"read", l_read}, {"require", l_require},
    {"on", l_on}, {"command", l_command}, {"run", l_run}, {"shape", l_shape}, {"carve", l_carve}, {"stamp", l_stamp}, {"after", l_after}, {"command_block", l_commandBlock},
    {"json", l_json}, {"unjson", l_unjson}, {"store", l_store}, {"hosting", l_hosting},
    {"events", l_events}, {"note", l_note}, {"base64", l_base64}, {"picture", l_picture},
    {"lua", l_lua}, {"docs", l_docs},
    {nullptr, nullptr}};

// ====================================================================== LuaHost
LuaHost::~LuaHost() { close(); }
void LuaHost::close() {
  std::lock_guard<std::recursive_mutex> lk(mu);
  generation++;  // (jobs still running and timers belong to the state that goes)
  jobsEnded.clear();
  timers.clear();
  if (L) {
    if (!maker) cmd::retireModCommands();  // (their functions go with this Lua state)
    lua_close(L);
  }
  L = nullptr;
}

void LuaHost::worldClosed() {
  std::lock_guard<std::recursive_mutex> lk(mu);
  generation++;  // (the jobs of that world will not end: their commands went with it)
  if (L) {
    for (auto& e : jobsEnded) {
      luaL_unref(L, LUA_REGISTRYINDEX, e.jobRef);
      if (e.fnRef != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, e.fnRef);
    }
    for (auto& t : timers) luaL_unref(L, LUA_REGISTRYINDEX, t.fnRef);
  }
  jobsEnded.clear();
  timers.clear();
}

void LuaHost::reset(Registry* r) {
  std::lock_guard<std::recursive_mutex> lk(mu);
  close();
  reg = r;
  L = luaL_newstate();
  // safe subset of the standard library (no io / os.execute / loadlib)
  luaL_requiref(L, "_G", luaopen_base, 1); lua_pop(L, 1);
  luaL_requiref(L, "table", luaopen_table, 1); lua_pop(L, 1);
  luaL_requiref(L, "string", luaopen_string, 1); lua_pop(L, 1);
  luaL_requiref(L, "math", luaopen_math, 1); lua_pop(L, 1);
  luaL_requiref(L, "utf8", luaopen_utf8, 1); lua_pop(L, 1);
  luaL_requiref(L, "coroutine", luaopen_coroutine, 1); lua_pop(L, 1);
  lua_pushnil(L); lua_setglobal(L, "dofile");
  lua_pushnil(L); lua_setglobal(L, "loadfile");
  lua_pushlightuserdata(L, this);
  lua_setfield(L, LUA_REGISTRYINDEX, "trivox_host");
  if (!maker) {
    cmd::g_luaCommand = [this](const std::string& code, std::string& out) { return runLuaCommand(*this, L, code, out); };
    cmd::g_modCommand = [this](const cmd::CmdDef& d, const Json& ctx, const Json& args, std::string& said, std::string& err) {
      return runModCommand(*this, d, ctx, args, said, err);
    };
  }
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, "trivox_events");
  luaL_newlib(L, kGameFns);
  // constants
  lua_createtable(L, MIX_COUNT, 0);
  for (int i = 0; i < MIX_COUNT; i++) { lua_pushstring(L, kMixNames[i]); lua_rawseti(L, -2, i); }
  lua_setfield(L, -2, "mix_modes");
  lua_pushinteger(L, CS); lua_setfield(L, -2, "chunk_size");
  lua_pushinteger(L, 3); lua_setfield(L, -2, "voxels_per_meter");
  lua_pushstring(L, TRIVOX_VERSION); lua_setfield(L, -2, "version");
  lua_setglobal(L, "game");
  lua_pushcfunction(L, l_log);
  lua_setglobal(L, "print");
  hasAny_ = false;
  log.clear();
}

bool LuaHost::run(const std::string& code, const std::string& chunkName, std::string& err) {
  std::lock_guard<std::recursive_mutex> lk(mu);
  if (!L) return false;
  if (luaL_loadbuffer(L, code.data(), code.size(), ("@" + chunkName).c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
    err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "unknown error";
    lua_pop(L, 1);
    return false;
  }
  return true;
}

bool LuaHost::has(const char* ev) {
  if (!L) return false;
  std::lock_guard<std::recursive_mutex> lk(mu);
  lua_getfield(L, LUA_REGISTRYINDEX, "trivox_events");
  lua_getfield(L, -1, ev);
  bool r = lua_istable(L, -1) && luaL_len(L, -1) > 0;
  lua_pop(L, 2);
  return r;
}

// Calls every handler of `ev`. push(L) pushes the arguments and returns their count.
// Returns false if any handler returned exactly `false`.
template <class F>
static bool fire(LuaHost& h, const char* ev, F push, bool* consumed = nullptr) {
  lua_State* L = h.L;
  if (!L) return true;
  std::lock_guard<std::recursive_mutex> lk(h.mu);
  lua_getfield(L, LUA_REGISTRYINDEX, "trivox_events");
  lua_getfield(L, -1, ev);
  if (!lua_istable(L, -1)) { lua_pop(L, 2); return true; }
  int n = (int)luaL_len(L, -1);
  bool ok = true;
  for (int i = 1; i <= n; i++) {
    lua_rawgeti(L, -1, i);
    int nargs = push(L);
    if (lua_pcall(L, nargs, 1, 0) != LUA_OK) {
      std::string e = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
      logError("mod event %s: %s", ev, e.c_str());
      h.log.push_back("error in " + std::string(ev) + ": " + e);
      if (h.log.size() > 100) h.log.erase(h.log.begin());
    } else {
      if (lua_isboolean(L, -1)) {
        if (!lua_toboolean(L, -1)) ok = false;
        else if (consumed) *consumed = true;
      }
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 2);
  return ok;
}

void LuaHost::tick(float dt) {
  if (!L) return;
  std::lock_guard<std::recursive_mutex> lk(mu);
  clock += dt;
  // game.run's jobs that ended: the job table filled in, then on_done(job)
  if (!jobsEnded.empty()) {
    std::vector<JobEnd> ended;
    ended.swap(jobsEnded);
    for (auto& e : ended) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, e.jobRef);
      int job = lua_gettop(L);
      lua_pushboolean(L, 1);
      lua_setfield(L, job, "done");
      lua_pushinteger(L, (lua_Integer)e.blocks);
      lua_setfield(L, job, "blocks");
      lua_createtable(L, (int)e.said.size(), 0);
      for (size_t k = 0; k < e.said.size(); k++) {
        lua_pushlstring(L, e.said[k].data(), e.said[k].size());
        lua_rawseti(L, -2, (lua_Integer)k + 1);
      }
      lua_setfield(L, job, "output");
      if (!e.ok) {
        lua_pushboolean(L, 0);
        lua_setfield(L, job, "ok");
        lua_pushstring(L, e.error.c_str());
        lua_setfield(L, job, "error");
      }
      if (e.fnRef != LUA_NOREF) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, e.fnRef);
        lua_pushvalue(L, job);
        if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
          std::string m = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
          logError("mod on_done: %s", m.c_str());
          log.push_back("error in on_done: " + m);
          if (log.size() > 100) log.erase(log.begin());
          lua_pop(L, 1);
        }
        luaL_unref(L, LUA_REGISTRYINDEX, e.fnRef);
      }
      lua_settop(L, job - 1);
      luaL_unref(L, LUA_REGISTRYINDEX, e.jobRef);
    }
  }
  // game.after's timers that are due
  if (!timers.empty()) {
    std::vector<Timer> due;
    for (size_t i = 0; i < timers.size();) {
      if (timers[i].at <= clock) {
        due.push_back(timers[i]);
        timers.erase(timers.begin() + (std::ptrdiff_t)i);
      } else {
        i++;
      }
    }
    for (auto& t : due) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, t.fnRef);
      luaL_unref(L, LUA_REGISTRYINDEX, t.fnRef);
      if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        std::string m = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        logError("mod game.after: %s", m.c_str());
        log.push_back("error in game.after: " + m);
        if (log.size() > 100) log.erase(log.begin());
        lua_pop(L, 1);
      }
    }
  }
  fire(*this, "tick", [&](lua_State* L) { lua_pushnumber(L, dt); return 1; });
}
bool LuaHost::place(ivec3 p, uint32_t s) {
  return fire(*this, "place", [&](lua_State* L) {
    lua_pushinteger(L, p.x); lua_pushinteger(L, p.y); lua_pushinteger(L, p.z); lua_pushinteger(L, s);
    return 4;
  });
}
bool LuaHost::breakBlock(ivec3 p, uint32_t s) {
  return fire(*this, "break", [&](lua_State* L) {
    lua_pushinteger(L, p.x); lua_pushinteger(L, p.y); lua_pushinteger(L, p.z); lua_pushinteger(L, s);
    return 4;
  });
}
bool LuaHost::chat(const std::string& who, const std::string& msg) {
  return fire(*this, "chat", [&](lua_State* L) { lua_pushstring(L, who.c_str()); lua_pushstring(L, msg.c_str()); return 2; });
}
bool LuaHost::command(const std::string& who, const std::string& line) {
  return fire(*this, "command", [&](lua_State* L) { lua_pushstring(L, who.c_str()); lua_pushstring(L, line.c_str()); return 2; });
}
void LuaHost::drawHud(int w, int h) { fire(*this, "draw_hud", [&](lua_State* L) { lua_pushinteger(L, w); lua_pushinteger(L, h); return 2; }); }
bool LuaHost::pointer(const char* kind, float x, float y) {
  bool consumed = false;
  fire(*this, "pointer", [&](lua_State* L) { lua_pushstring(L, kind); lua_pushnumber(L, x); lua_pushnumber(L, y); return 3; }, &consumed);
  return consumed;
}
void LuaHost::chunkGenerated(ivec3 c, uint32_t* cells) {
  std::lock_guard<std::recursive_mutex> lk(mu);
  t_cells = cells;
  fire(*this, "chunk_generated", [&](lua_State* L) { lua_pushinteger(L, c.x); lua_pushinteger(L, c.y); lua_pushinteger(L, c.z); return 3; });
  t_cells = nullptr;
}
void LuaHost::netMessage(const std::string& from, const std::string& ch, const std::string& data) {
  fire(*this, "net", [&](lua_State* L) {
    lua_pushstring(L, from.c_str()); lua_pushstring(L, ch.c_str()); lua_pushlstring(L, data.data(), data.size());
    return 3;
  });
}
void LuaHost::worldLoaded() { fire(*this, "world_loaded", [&](lua_State*) { return 0; }); }
void LuaHost::worldReady() { fire(*this, "world_ready", [&](lua_State*) { return 0; }); }

// ====================================================================== ModManager
static const char* kBaseId = "base";

void ModManager::init(const std::string& dir) {
  modsDir = dir;
  makeDirs(dir);
  scan();
}

bool ModManager::readMeta(ModInfo& m) {
  std::vector<uint8_t> d;
  if (!readModFile(m, "mod.json", d)) return true;  // optional
  Json j = Json::parse(std::string(d.begin(), d.end()));
  if (j.has("name")) m.name = j["name"].str();
  if (j.has("version")) m.version = j["version"].str();
  if (j.has("author")) m.author = j["author"].str();
  if (j.has("description")) m.description = j["description"].str();
  if (j.has("depends"))
    for (size_t i = 0; i < j["depends"].size(); i++) m.deps.push_back(j["depends"][i].str());
  return true;
}

bool ModManager::readModFile(const ModInfo& m, const std::string& rel, std::vector<uint8_t>& out) const {
  if (rel.find("..") != std::string::npos) return false;
  if (m.builtin) {
    size_t n = 0;
    const uint8_t* d = embeddedFile(m.id + "/" + rel, &n);
    if (!d) return false;
    out.assign(d, d + n);
    return true;
  }
  return readFile(pathJoin(m.dir, rel), out);
}

static void listTree(const std::string& base, const std::string& rel, std::vector<std::string>& out) {
  std::string full = rel.empty() ? base : pathJoin(base, rel);
  for (auto& d : listDir(full, true)) listTree(base, rel.empty() ? d : rel + "/" + d, out);
  auto all = listDir(full, false);
  auto dirs = listDir(full, true);
  for (auto& f : all)
    if (std::find(dirs.begin(), dirs.end(), f) == dirs.end()) out.push_back(rel.empty() ? f : rel + "/" + f);
}

void ModManager::computeHash(ModInfo& m) const {
  std::vector<std::string> files;
  if (m.builtin) {
    for (auto& f : embeddedList(m.id + "/")) files.push_back(f.substr(m.id.size() + 1));
  } else listTree(m.dir, "", files);
  std::sort(files.begin(), files.end());
  uint64_t h = 0x7472697678ull;
  for (auto& f : files) {
    std::vector<uint8_t> d;
    readModFile(m, f, d);
    h = hash64(f.data(), f.size(), h);
    h = hash64(d.data(), d.size(), h);
  }
  m.hash = strFormat("%016llx", (unsigned long long)h);
}

void ModManager::scan() {
  // config: order + enabled flags
  std::map<std::string, bool> enabled;
  std::vector<std::string> order;
  std::string cfg;
  if (readTextFile(pathJoin(modsDir, "mods.json"), cfg)) {
    Json j = Json::parse(cfg);
    for (size_t i = 0; i < j["order"].size(); i++) {
      std::string id = j["order"][i]["id"].str();
      order.push_back(id);
      enabled[id] = j["order"][i]["enabled"].boolean(true);
    }
  }
  std::vector<ModInfo> found;
  ModInfo base;
  base.id = kBaseId;
  base.name = "Trivox base";
  base.builtin = true;
  base.author = "Trivox";
  readMeta(base);
  computeHash(base);
  found.push_back(base);
  for (auto& d : listDir(modsDir, true)) {
    if (d == kBaseId) continue;
    ModInfo m;
    m.id = d;
    m.name = d;
    m.dir = pathJoin(modsDir, d);
    if (!fileExists(pathJoin(m.dir, "init.lua"))) continue;
    readMeta(m);
    computeHash(m);
    if (enabled.count(d)) m.enabled = enabled[d];
    found.push_back(m);
  }
  // order: base first, then config order, then new mods alphabetically
  mods.clear();
  mods.push_back(found[0]);
  if (enabled.count(kBaseId)) mods[0].enabled = enabled[kBaseId];
  for (auto& id : order)
    for (auto& m : found)
      if (m.id == id && id != kBaseId) mods.push_back(m);
  for (auto& m : found)
    if (find(m.id) < 0) mods.push_back(m);
}

void ModManager::saveConfig() {
  Json arr = Json::array();
  for (auto& m : mods) {
    Json e = Json::object();
    e["id"] = Json(m.id);
    e["enabled"] = Json(m.enabled);
    arr.push(e);
  }
  Json j = Json::object();
  j["order"] = arr;
  writeTextFile(pathJoin(modsDir, "mods.json"), j.dump());
}

int ModManager::find(const std::string& id) const {
  for (size_t i = 0; i < mods.size(); i++)
    if (mods[i].id == id) return (int)i;
  return -1;
}
void ModManager::move(int i, int d) {
  int j = i + d;
  if (i <= 0 || j <= 0 || i >= (int)mods.size() || j >= (int)mods.size()) return;  // base stays first
  std::swap(mods[(size_t)i], mods[(size_t)j]);
  saveConfig();
  dirty = true;
}
void ModManager::setEnabled(int i, bool e) {
  if (i < 0 || i >= (int)mods.size()) return;
  mods[(size_t)i].enabled = e;
  saveConfig();
  dirty = true;
}
bool ModManager::remove(const std::string& id) {
  int i = find(id);
  if (i <= 0 || mods[(size_t)i].builtin) return false;
  removeTree(mods[(size_t)i].dir);
  mods.erase(mods.begin() + i);
  saveConfig();
  dirty = true;
  return true;
}

// whether Lua can read the code (it is not run): "palace/init.lua:12: '=' expected near 'x'" when not
static bool luaSyntaxOk(const std::vector<uint8_t>& code, const std::string& chunk, std::string& err) {
  lua_State* L = luaL_newstate();
  if (!L) return true;
  bool ok = luaL_loadbuffer(L, (const char*)code.data(), code.size(), ("@" + chunk).c_str()) == LUA_OK;
  if (!ok) err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "it does not read as Lua";
  lua_close(L);
  return ok;
}

static std::string sanitizeId(std::string s) {
  s = strLower(s);
  std::string r;
  for (char c : s) r += (isalnum((unsigned char)c) || c == '_' || c == '-') ? c : '_';
  if (r.empty()) r = "mod";
  return r.substr(0, 48);
}

bool ModManager::installTree(const std::string& idIn, const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string& msg) {
  std::string id = sanitizeId(idIn);
  if (id == kBaseId) id = "base_mod";
  std::string dir = pathJoin(modsDir, id);
  removeTree(dir);
  makeDirs(dir);
  for (auto& f : files) {
    if (f.first.find("..") != std::string::npos) continue;
    std::string p = pathJoin(dir, f.first);
    size_t slash = p.find_last_of('/');
    if (slash != std::string::npos) makeDirs(p.substr(0, slash));
    writeFile(p, f.second.data(), f.second.size());
  }
  if (!fileExists(pathJoin(dir, "mod.json"))) {
    Json j = Json::object();
    j["name"] = Json(idIn);
    j["version"] = Json("1.0");
    writeTextFile(pathJoin(dir, "mod.json"), j.dump());
  }
  msg += (msg.empty() ? "" : ", ") + id;
  // a mistake in how init.lua is written is said now, with its line (what it does is found when it runs)
  for (auto& f : files)
    if (f.first == "init.lua") {
      std::string err;
      if (!luaSyntaxOk(f.second, id + "/init.lua", err)) msg += " (but " + err + ")";
    }
  return true;
}

bool ModManager::importFile(const std::string& path, std::string& msg) {
  std::vector<uint8_t> d;
  std::string name = pickedFileName(path);  // (on Android the picker gives a content:// address)
  if (!readFile(path, d)) { msg = "cannot read " + (name.empty() ? path : name); return false; }
  return importBytes(name, d, msg);
}

// what a file without a telling name holds: a zip starts with PK, a .lua is text
static bool looksLikeZip(const std::vector<uint8_t>& b) { return b.size() >= 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4; }
static bool looksLikeText(const std::vector<uint8_t>& b) {
  size_t n = std::min<size_t>(b.size(), 65536);
  for (size_t i = 0; i < n; i++)
    if (b[i] == 0) return false;
  return !b.empty();
}

bool ModManager::importBytes(const std::string& filenameIn, const std::vector<uint8_t>& bytes, std::string& msg) {
  std::string filename = filenameIn;
  std::string lower = strLower(filename);
  bool lua = strEndsWith(lower, ".lua"), zip = strEndsWith(lower, ".zip");
  if (!lua && !zip) {
    // a name that does not say (palace.txt, or no name at all): what is in it does
    zip = looksLikeZip(bytes);
    lua = !zip && looksLikeText(bytes);
    if (!zip && !lua) { msg = (filename.empty() ? std::string("that file") : filename) + " is not a .lua or .zip file"; return false; }
    if (filename.empty()) filename = "mod";
  }
  size_t dot = filename.find_last_of('.');
  std::string stem = dot == std::string::npos || dot == 0 ? filename : filename.substr(0, dot);
  int before = (int)mods.size();
  bool ok = false;
  if (lua) {
    ok = installTree(stem, {{"init.lua", bytes}}, msg);
  } else {
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) { msg = filename + " is not a .lua or .zip file (or the zip is damaged)"; return false; }
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    int n = (int)mz_zip_reader_get_num_files(&zip);
    for (int i = 0; i < n; i++) {
      mz_zip_archive_file_stat st;
      if (!mz_zip_reader_file_stat(&zip, (mz_uint)i, &st) || st.m_is_directory) continue;
      size_t sz = 0;
      void* p = mz_zip_reader_extract_to_heap(&zip, (mz_uint)i, &sz, 0);
      if (!p) continue;
      std::string name = st.m_filename;
      std::replace(name.begin(), name.end(), '\\', '/');
      files.push_back({name, std::vector<uint8_t>((uint8_t*)p, (uint8_t*)p + sz)});
      mz_free(p);
    }
    mz_zip_reader_end(&zip);
    // group by mod root: a folder that directly contains init.lua (or the archive root)
    std::vector<std::string> roots;
    for (auto& f : files) {
      std::string nm = f.first;
      if (nm == "init.lua" || strEndsWith(nm, "/init.lua")) {
        std::string root = nm.size() > 8 ? nm.substr(0, nm.size() - 8) : "";
        roots.push_back(root);
      }
    }
    // a root nested inside another root belongs to that mod (unless it's the archive root packing many mods)
    std::sort(roots.begin(), roots.end(), [](const std::string& a, const std::string& b) { return a.size() < b.size(); });
    std::vector<std::string> mroots;
    for (auto& r : roots) {
      bool nested = false;
      for (auto& m : mroots)
        if (!m.empty() && r.compare(0, m.size(), m) == 0) nested = true;
      if (!nested) mroots.push_back(r);
    }
    for (auto& r : mroots) {
      std::vector<std::pair<std::string, std::vector<uint8_t>>> mf;
      for (auto& f : files) {
        if (f.first.compare(0, r.size(), r) != 0) continue;
        std::string rel = f.first.substr(r.size());
        // files belonging to a deeper mod root are skipped for the archive-root mod
        bool deeper = false;
        for (auto& o : mroots)
          if (o.size() > r.size() && f.first.compare(0, o.size(), o) == 0) deeper = true;
        if (!deeper) mf.push_back({rel, f.second});
      }
      std::string id = r.empty() ? stem : r.substr(0, r.size() - 1);
      size_t sl = id.find_last_of('/');
      if (sl != std::string::npos) id = id.substr(sl + 1);
      ok |= installTree(id, mf, msg);
    }
    // nested zips / lua files at the top level of a "mod pack" archive
    for (auto& f : files) {
      bool inRoot = false;
      for (auto& r : mroots)
        if (f.first.compare(0, r.size(), r) == 0 && !(r.empty() && f.first.find('/') == std::string::npos && strEndsWith(strLower(f.first), ".zip")))
          inRoot = true;
      if (inRoot && !mroots.empty()) continue;
      std::string l = strLower(f.first);
      if (strEndsWith(l, ".zip")) { std::string m2; ok |= importBytes(pathFilename(f.first), f.second, m2); if (!m2.empty()) msg += (msg.empty() ? "" : ", ") + m2; }
      else if (strEndsWith(l, ".lua") && mroots.empty()) { std::string fn = pathFilename(f.first); ok |= installTree(fn.substr(0, fn.size() - 4), {{"init.lua", f.second}}, msg); }
    }
    if (!ok && msg.empty()) msg = "no mods found in archive (need init.lua)";
  }
  if (ok) {
    scan();
    saveConfig();
    dirty = true;
    msg = "Imported: " + msg;
  }
  (void)before;
  return ok;
}

std::vector<uint8_t> ModManager::packMod(const ModInfo& m) const {
  std::vector<std::string> files;
  if (m.builtin) for (auto& f : embeddedList(m.id + "/")) files.push_back(f.substr(m.id.size() + 1));
  else listTree(m.dir, "", files);
  mz_zip_archive zip;
  memset(&zip, 0, sizeof(zip));
  mz_zip_writer_init_heap(&zip, 0, 0);
  for (auto& f : files) {
    std::vector<uint8_t> d;
    if (readModFile(m, f, d)) mz_zip_writer_add_mem(&zip, f.c_str(), d.data(), d.size(), MZ_BEST_COMPRESSION);
  }
  void* buf = nullptr;
  size_t sz = 0;
  mz_zip_writer_finalize_heap_archive(&zip, &buf, &sz);
  std::vector<uint8_t> out((uint8_t*)buf, (uint8_t*)buf + sz);
  mz_zip_writer_end(&zip);
  return out;
}

ModInfo ModManager::modFromDir(const std::string& id, const std::string& dir) const {
  ModInfo m;
  m.id = id;
  m.name = id;
  m.dir = dir;
  const_cast<ModManager*>(this)->readMeta(m);
  computeHash(m);
  return m;
}

bool ModManager::unpackZip(const std::vector<uint8_t>& bytes, const std::string& dir) {
  mz_zip_archive zip;
  memset(&zip, 0, sizeof(zip));
  if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) return false;
  bool ok = true;
  makeDirs(dir);
  int n = (int)mz_zip_reader_get_num_files(&zip);
  for (int i = 0; i < n && ok; i++) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, (mz_uint)i, &st)) { ok = false; break; }
    if (st.m_is_directory) continue;
    std::string name = st.m_filename;
    // only plain relative paths inside the folder
    if (name.empty() || name[0] == '/' || name[0] == '\\' || name.find("..") != std::string::npos || name.find(':') != std::string::npos ||
        name.find('\\') != std::string::npos || st.m_uncomp_size > (64u << 20)) {
      ok = false;
      break;
    }
    size_t sz = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip, (mz_uint)i, &sz, 0);
    if (!data) { ok = false; break; }
    std::string p = pathJoin(dir, name);
    size_t slash = p.find_last_of('/');
    if (slash != std::string::npos) makeDirs(p.substr(0, slash));
    ok = writeFile(p, data, sz);
    mz_free(data);
  }
  mz_zip_reader_end(&zip);
  return ok;
}

std::vector<std::string> ModManager::enabledList() const {
  std::vector<std::string> r;
  for (auto& m : active())
    if (m.enabled) r.push_back(m.id + "@" + m.hash);
  return r;
}
std::string ModManager::fingerprint() const {
  std::string s;
  for (auto& e : enabledList()) s += e + ";";
  return s;
}

bool ModManager::loadAll(Registry& reg, std::string& errors) {
  maker_.close();  // (its modules belong to the content that goes)
  reg.clearContent();
  reg.resetStates();
  lua.reset(&reg);
  bool ok = true;
  auto& list = active();
  // dependency check
  for (auto& m : list) {
    m.error.clear();
    if (!m.enabled) continue;
    for (auto& d : m.deps) {
      const ModInfo* dep = nullptr;
      for (auto& o : list)
        if (o.id == d) dep = &o;
      if (!dep || !dep->enabled) { m.error = "missing dependency: " + d; }
    }
  }
  for (auto& m : list) {
    if (!m.enabled || !m.error.empty()) {
      if (!m.error.empty()) { errors += m.id + ": " + m.error + "\n"; ok = false; }
      continue;
    }
    std::vector<uint8_t> code;
    if (!readModFile(m, "init.lua", code)) { m.error = "init.lua missing"; errors += m.id + ": init.lua missing\n"; ok = false; continue; }
    lua.currentMod = m.id;
    const ModInfo* mp = &m;
    lua.readFile = [this, mp](const std::string& rel, std::vector<uint8_t>& out) { return readModFile(*mp, rel, out); };
    std::string err;
    if (!lua.run(std::string(code.begin(), code.end()), m.id + "/init.lua", err)) {
      m.error = err;
      errors += m.id + ": " + err + "\n";
      logError("mod %s failed: %s", m.id.c_str(), err.c_str());
      ok = false;
    }
  }
  lua.readFile = nullptr;
  lua.currentMod = "";
  reg.resolveWellKnown();
  makerMods_.clear();
  for (auto& m : list)
    if (m.enabled && m.error.empty()) makerMods_.push_back(m);
  if (!reg.families.empty()) reg.modelMaker = [this, &reg](const std::string& n) { return makeModel(reg, n); };
  dirty = false;
  return ok;
}

bool ModManager::makeModel(Registry& reg, const std::string& name) {
  const Registry::ModelFamily* fam = nullptr;
  for (const Registry::ModelFamily& f : reg.families)
    if (name.compare(0, f.prefix.size(), f.prefix) == 0 && (!fam || f.prefix.size() > fam->prefix.size())) fam = &f;
  if (!fam) return false;
  const ModInfo* mod = nullptr;
  for (const ModInfo& m : makerMods_)
    if (m.id == fam->mod) mod = &m;
  if (!mod) return false;
  std::lock_guard<std::recursive_mutex> lk(maker_.mu);
  if (!maker_.L) {
    maker_.maker = true;
    maker_.reset(&reg);
  }
  lua_State* L = maker_.L;
  maker_.currentMod = mod->id;
  maker_.readFile = [this, mod](const std::string& rel, std::vector<uint8_t>& out) { return readModFile(*mod, rel, out); };
  const int top = lua_gettop(L);
  const std::string key = "trivox_family:" + mod->id + "/" + fam->module;  // (each module loaded once)
  lua_getfield(L, LUA_REGISTRYINDEX, key.c_str());
  bool ok = true;
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_getglobal(L, "game");
    lua_getfield(L, -1, "require");
    lua_remove(L, -2);
    lua_pushstring(L, fam->module.c_str());
    ok = lua_pcall(L, 1, 1, 0) == LUA_OK && lua_istable(L, -1);
    if (ok) {
      lua_pushvalue(L, -1);
      lua_setfield(L, LUA_REGISTRYINDEX, key.c_str());
    }
  }
  if (ok) {
    lua_getfield(L, -1, fam->fn.c_str());
    lua_pushstring(L, name.c_str());
    ok = lua_pcall(L, 1, 0, 0) == LUA_OK;
  }
  if (!ok) logError("model %s not made: %s", name.c_str(), lua_isstring(L, -1) ? lua_tostring(L, -1) : "its module is no table");
  lua_settop(L, top);
  maker_.readFile = nullptr;
  maker_.currentMod = "";
  return ok && reg.modelId(name) >= 0;
}
