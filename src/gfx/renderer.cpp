#include "gfx/renderer.h"
#include "lod/lodmesh.h"
#include "gfx/occlusion.h"
#include "gfx/shaders.h"
#include "world/registry.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>

static const int OFS = 67108864;

// ------------------------------------------------------------------ camera
void Camera::update() {
  vec3 f = forward();
  view = mat4::lookDir(vec3(0, 0, 0), f, vec3(0, 1, 0));
  proj = mat4::perspective(fovDeg * PI / 180.0f, (float)w / (float)std::max(1, h), znear, zfar);
  viewProj = proj * view;
  frustum.fromMatrix(viewProj);
}
vec3 Camera::rayDir(float sx, float sy) const {
  float nx = sx / (float)w * 2 - 1, ny = 1 - sy / (float)h * 2;
  mat4 inv = viewProj.inverse();
  vec4 a = inv * vec4(nx, ny, -1, 1), b = inv * vec4(nx, ny, 1, 1);
  vec3 pa = a.xyz() / a.w, pb = b.xyz() / b.w;
  return normalize(pb - pa);
}

// ------------------------------------------------------------------ sky
// The sky at time of day t with the moon at `phase`. The moon trails the sun around the sky by its phase: a full
// moon rises as the sun sets and is highest at midnight, a new moon stays next to the sun (and can't be seen). Its
// light follows the phase as the real moon's does: a half moon gives about a tenth of a full moon's light, a thin
// crescent next to nothing. With no moon up the night has only the stars and the faint glow of the sky: as dark as
// a moonless night away from towns. (Eyes adapt: auto exposure brings some of it back, as far as eyes do.)
void SkyState::compute(float t, float phase) {
  time = t;
  moonPhase = phase;
  float a = (t - 0.25f) * 2 * PI;
  sunPos = normalize(vec3(std::cos(a), std::sin(a), 0.35f));
  float ma = a - phase * 2 * PI;
  moonDir = normalize(vec3(std::cos(ma), std::sin(ma), 0.35f));
  float e = sunPos.y;
  daylight = smoothstepf(-0.12f, 0.25f, e);
  float sunset = smoothstepf(0.35f, 0.0f, std::fabs(e)) * smoothstepf(-0.2f, 0.0f, e);
  // the moon's brightness from the angle between full and now (the astronomical magnitude law), fading out as it
  // sets
  float th = std::fabs(phase - 0.5f) * 360.0f;
  float dm = 0.026f * th + 4e-9f * th * th * th * th;
  moonBright = std::pow(10.0f, -0.4f * dm) * smoothstepf(-0.03f, 0.15f, moonDir.y);
  const vec3 moonLight = vec3(0.045f, 0.052f, 0.07f) * moonBright;  // a full moon high up
  vec3 dayZ(0.28f, 0.50f, 0.92f), dayH(0.68f, 0.80f, 0.97f);
  // the night sky: starlight and airglow, deep blue under a bright moon
  vec3 nightZ = vec3(0.0025f, 0.003f, 0.007f) + vec3(0.010f, 0.014f, 0.034f) * moonBright;
  vec3 nightH = vec3(0.004f, 0.0045f, 0.008f) + vec3(0.014f, 0.018f, 0.036f) * moonBright;
  skyZenith = lerp(nightZ, dayZ, daylight);
  skyHorizon = lerp(lerp(nightH, dayH, daylight), vec3(0.95f, 0.55f, 0.3f), sunset * 0.7f);
  glow = vec3(0.003f, 0.0035f, 0.005f) + moonLight * 0.15f;
  ambient = lerp(vec3(0.0035f, 0.004f, 0.006f) + moonLight * 0.25f, vec3(0.42f, 0.5f, 0.65f), daylight);
  // the light that casts shadows: the sun until its disc is gone, then the moon if it is up
  if (e > 0) {
    sunDir = sunPos;
    sunColor = lerp(vec3(1.0f, 0.55f, 0.3f), vec3(1.0f, 0.97f, 0.9f), smoothstepf(0.0f, 0.4f, e)) * (2.6f * daylight * smoothstepf(0.0f, 0.05f, e));
  } else {
    sunDir = moonDir.y > 0 ? moonDir : sunPos;
    sunColor = moonDir.y > 0 ? moonLight : vec3(0, 0, 0);
  }
}
vec3 SkyState::skyColor(vec3 dir) const {
  float h = clampf(dir.y, 0, 1);
  return lerp(skyHorizon, skyZenith, std::sqrt(h));
}

// ------------------------------------------------------------------ light atlas
void LightAtlas::init(int rows, bool twoChannels, int maxRows) {
  H = rows;
  maxRows_ = std::max(rows, maxRows);
  rg = twoChannels;
  for (auto& p : more_) glDeleteTextures(1, &p->tex);
  more_.clear();
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  if (rg) {
    std::vector<uint16_t> init((size_t)W * H, 0x80ffu);  // lit, half the sky
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, W, H, 0, GL_RG, GL_UNSIGNED_BYTE, init.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  } else {
    std::vector<uint32_t> init((size_t)W * H, 0xff4e4e4eu);  // (light 0.56, see encodeLight in lighting.cpp)
    init[0] = 0xff5a5a5au;  // texel 0: light 1.0
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, init.data());
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  free_.clear();
  free_[1] = H - 1;
  used_ = 1;
}
int LightAtlas::alloc(int texels, bool grow) {
  int base = allocHere(texels, grow);
  if (base >= 0) return base;
  // the next pages, as tall as they have grown (a new one when they are all full and there may be more)
  if (maxPages_ > 1 && texels <= maxRows_ * W) {
    for (size_t i = 0; i < more_.size(); i++) {
      int b = more_[i]->allocHere(texels, grow);
      if (b >= 0) return (int)(i + 1) << kPageShift | b;
    }
    if (grow && pages() < maxPages_) {
      more_.push_back(std::make_unique<LightAtlas>());
      more_.back()->init(std::min(2048, maxRows_), rg, maxRows_);
      logInfo("light atlas: page %d of %d", pages(), maxPages_);
      int b = more_.back()->allocHere(texels, grow);
      if (b >= 0) return (int)more_.size() << kPageShift | b;
    }
  }
  failed++;
  return -1;
}
int LightAtlas::allocHere(int texels, bool grow) {
  int rows = std::max(1, (texels + W - 1) / W);
  for (int pass = 0; pass < 2; pass++) {
    for (auto it = free_.begin(); it != free_.end(); ++it) {
      if (it->second >= rows) {
        int start = it->first, len = it->second;
        free_.erase(it);
        if (len > rows) free_[start + rows] = len - rows;
        used_ += rows;
        return start * W;
      }
    }
    if (!grow || pass) break;
    // full: a taller texture (twice as tall, or as much as this block needs at the end)
    int tail = 0;
    if (!free_.empty() && free_.rbegin()->first + free_.rbegin()->second == H) tail = free_.rbegin()->second;
    if (!growTo(std::max(H * 2, H - tail + rows))) break;
  }
  return -1;
}
int LightAtlas::usedRows() const {
  int n = used_;
  for (const auto& p : more_) n += p->used_;
  return n;
}
size_t LightAtlas::bytes() const {
  size_t n = (size_t)H * W * (rg ? 2 : 4);
  for (const auto& p : more_) n += p->bytes();
  return n;
}
bool LightAtlas::growTo(int rows) {
  rows = std::min(rows, maxRows_);
  if (rows <= H || rg) return false;
  GLuint nt = 0;
  glGenTextures(1, &nt);
  glBindTexture(GL_TEXTURE_2D, nt);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  // copy what is there (GPU to GPU), leaving every other framebuffer setting as it was
  GLint prevRead = 0, prevDraw = 0, scissor = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
  glGetIntegerv(GL_SCISSOR_TEST, &scissor);
  glDisable(GL_SCISSOR_TEST);
  GLuint fb[2] = {0, 0};
  glGenFramebuffers(2, fb);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, nt, 0);
  glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prevRead);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prevDraw);
  glDeleteFramebuffers(2, fb);
  if (scissor) glEnable(GL_SCISSOR_TEST);
  glDeleteTextures(1, &tex);
  tex = nt;
  // the new rows are free (joined to a free run at the old end)
  int start = H, len = rows - H;
  if (!free_.empty() && free_.rbegin()->first + free_.rbegin()->second == H) {
    start = free_.rbegin()->first;
    len += free_.rbegin()->second;
    free_.erase(start);
  }
  free_[start] = len;
  logInfo("light atlas: %d -> %d rows (%d MB)", H, rows, (int)((size_t)rows * W * 4 >> 20));
  H = rows;
  return true;
}
void LightAtlas::free(int base, int texels) {
  if (base < 0) return;
  if (int page = pageOf(base)) {
    if (page <= (int)more_.size()) more_[(size_t)page - 1]->free(inPage(base), texels);
    return;
  }
  int rows = std::max(1, (texels + W - 1) / W);
  int start = base / W;
  used_ -= rows;
  auto it = free_.emplace(start, rows).first;
  auto nx = std::next(it);
  if (nx != free_.end() && it->first + it->second == nx->first) { it->second += nx->second; free_.erase(nx); }
  if (it != free_.begin()) {
    auto pv = std::prev(it);
    if (pv->first + pv->second == it->first) { pv->second += it->second; free_.erase(it); }
  }
}
// where icons and previews show a block in the world's texture space. Patterns laid out in a checkerboard of
// voxels (the nuclear texture's staggered logos) show the same on every face of a block whose x + y, z + y and
// x + z are all even, so every face of an icon gets one.
static const ivec3 kIconAt(7, 301, 11);

namespace {
template <class T>
void uploadRows(GLuint tex, int W, int base, const T* data, int count, GLenum fmt, GLenum type = GL_UNSIGNED_BYTE) {
  if (base < 0 || count <= 0) return;
  glBindTexture(GL_TEXTURE_2D, tex);
  if (sizeof(T) == 2) glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  int row = base / W, col = base % W;
  if (col) {  // ranges of a block start anywhere in a row
    int c = std::min(count, W - col);
    glTexSubImage2D(GL_TEXTURE_2D, 0, col, row, c, 1, fmt, type, data);
    data += c;
    count -= c;
    row++;
  }
  if (count > 0) {
    int full = count / W, rem = count % W;
    if (full > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, W, full, fmt, type, data);
    if (rem > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row + full, rem, 1, fmt, type, data + (size_t)full * W);
  }
  if (sizeof(T) == 2) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}
}  // namespace
void LightAtlas::upload(int base, const uint32_t* data, int count) {
  if (base >= 0) uploadRows(texOf(pageOf(base)), W, inPage(base), data, count, GL_RGBA);
}
void LightAtlas::initQuads(int rows) {
  H = rows;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, W, H, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  free_.clear();
  free_[0] = H;
  used_ = 0;
}
void LightAtlas::uploadQuads(int base, const void* data, int count) {
  if (base < 0 || count <= 0) return;
  const uint8_t* p = (const uint8_t*)data;
  glBindTexture(GL_TEXTURE_2D, tex);
  int row = base / W;  // blocks start at a row
  int full = count / W, rem = count % W;
  if (full > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, W, full, GL_RGBA_INTEGER, GL_UNSIGNED_INT, p);
  if (rem > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row + full, rem, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, p + (size_t)full * W * 16);
}
void LightAtlas::uploadRG(int base, const uint16_t* data, int count) {
  if (base >= 0) uploadRows(texOf(pageOf(base)), W, inPage(base), data, count, GL_RG);
}

// ------------------------------------------------------------------ renderer
static const char* kSkyVS = R"(
out vec2 vNdc;
void main(){
  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
  vNdc = p; gl_Position = vec4(p, 1.0, 1.0);
}
)";
static const char* kSkyFS = R"(
in vec2 vNdc;
uniform mat4 uInvViewProj;
uniform vec3 uZenith; uniform vec3 uHorizon; uniform vec3 uSunDir; uniform vec3 uMoonDir; uniform float uMoonBright; uniform float uDaylight;
uniform float uTime; uniform float uExposure;
out vec4 oColor;
uint hsh(uint x){ x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
void main(){
  vec4 a = uInvViewProj * vec4(vNdc, -1.0, 1.0), b = uInvViewProj * vec4(vNdc, 1.0, 1.0);
  vec3 d = normalize(b.xyz / b.w - a.xyz / a.w);
  float h = clamp(d.y, 0.0, 1.0);
  vec3 col = mix(uHorizon, uZenith, sqrt(h));
  if (d.y < 0.0) col = mix(uHorizon, uHorizon * 0.6, clamp(-d.y * 3.0, 0.0, 1.0));
  vec3 sd = normalize(uSunDir);
  float sunAmt = dot(d, sd);
  // the sun's disc and glow
  if (sunAmt > 0.9985 && sd.y > -0.05) col = vec3(1.0, 0.95, 0.8) * 1.6;
  col += vec3(1.0, 0.7, 0.4) * pow(max(0.0, sunAmt), 64.0) * 0.4 * uDaylight;
  // the moon: a pixelated sphere lit from the sun's side, which makes its phase (a pale disc by day)
  vec3 mf = normalize(uMoonDir);
  bool onMoon = false;
  if (dot(d, mf) > 0.995) {
    vec3 mr = normalize(cross(mf, abs(mf.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 mu = cross(mr, mf);
    vec2 g = floor(vec2(dot(d, mr), dot(d, mu)) / 0.046 * 7.0);
    vec2 q = (g + 0.5) / 7.0;
    float r2 = dot(q, q);
    if (r2 < 1.0) {
      onMoon = true;
      vec3 n = mr * q.x + mu * q.y - mf * sqrt(1.0 - r2);
      uint mh = hsh(uint(g.x + 16.0) * 31u + uint(g.y + 16.0) * 977u);
      vec3 mc = vec3(0.86, 0.87, 0.9) * (0.72 + 0.28 * float(mh & 3u) / 3.0);
      if (dot(n, sd) > 0.0) col = mix(mc * 0.32, mix(col, vec3(1.0), 0.45 * mc.x), uDaylight);
      else col = mix(col, col * 0.85, uDaylight);  // (the dark side hides the stars behind it)
    }
  }
  // stars, fewer where a bright moon lights the air
  if (uDaylight < 0.6 && d.y > 0.0 && !onMoon) {
    vec3 q = floor(d * 300.0);
    uint hh = hsh(uint(q.x + 512.0) * 73856093u ^ uint(q.y + 512.0) * 19349663u ^ uint(q.z + 512.0) * 83492791u);
    if ((hh & 1023u) < 2u) col += vec3(0.8) * (1.0 - uDaylight / 0.6) * (1.0 - 0.6 * uMoonBright) * (0.3 + 0.7 * float((hh >> 10) & 7u) / 7.0);
  }
  col = max(col * uExposure, vec3(0.0));
  oColor = vec4(sqrt(col / max(1.0, max(col.r, max(col.g, col.b)))), 1.0);
}
)";
static const char* kLineVS = R"(
layout(location=0) in vec3 aPos;
uniform mat4 uViewProj;
void main(){ gl_Position = uViewProj * vec4(aPos, 1.0); }
)";
static const char* kLineFS = R"(
uniform vec4 uColor; out vec4 oColor;
void main(){ oColor = uColor; }
)";

static const char* kSolidVS = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aColor;
uniform mat4 uViewProj;
out vec3 vN; out vec4 vC; out float vDist;
void main(){ gl_Position = uViewProj * vec4(aPos, 1.0); vN = aNormal; vC = aColor; vDist = length(aPos); }
)";
static const char* kSolidFS = R"(
in vec3 vN; in vec4 vC; in float vDist;
uniform vec3 uSunDir; uniform vec3 uSun; uniform vec3 uAmbient; uniform vec3 uFog; uniform float uFogEnd; uniform float uExposure;
out vec4 oColor;
void main(){
  vec3 n = normalize(vN);
  vec3 alb = vC.rgb * vC.rgb;
  vec3 light = uAmbient * (0.75 + 0.25 * n.y) + uSun * max(dot(n, uSunDir), 0.0);
  vec3 col = max(alb * light * uExposure, vec3(0.0));
  col = sqrt(col / max(1.0, max(col.r, max(col.g, col.b))));
  float f = clamp(vDist / max(uFogEnd, 1.0), 0.0, 1.0);
  oColor = vec4(mix(col, uFog, f * f), 1.0);
}
)";

// particles: little cubes (uCube 1) or puffs facing the camera (uCube 0), one instance each
static const char* kPartVS = R"(
layout(location=0) in vec3 aCorner;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 iPosSize;
layout(location=3) in vec4 iColor;
layout(location=4) in vec4 iQ;
uniform mat4 uViewProj; uniform vec3 uRight; uniform vec3 uUp; uniform int uCube;
out vec4 vC; out vec2 vUV; out float vDist; out float vShade; out vec2 vShape;
vec3 qrot(vec4 q, vec3 v){ return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main(){
  vec3 p;
  if (uCube == 1) {
    p = iPosSize.xyz + qrot(iQ, aCorner * iPosSize.w);
    vec3 n = qrot(iQ, aNormal);
    vShade = 0.72 + 0.28 * n.y + 0.08 * n.x;
    vUV = vec2(0.0); vShape = vec2(0.0);
  } else {
    float a = iQ.x, c = cos(a), s = sin(a);
    vec2 k = aCorner.xy;
    vec2 r = vec2(c * k.x - s * k.y, s * k.x + c * k.y);
    // (iQ.w squashes it upright: dust lying low)
    p = iPosSize.xyz + (uRight * r.x + uUp * (r.y * iQ.w)) * iPosSize.w;
    vUV = k; vShade = 1.0; vShape = iQ.yz;
  }
  gl_Position = uViewProj * vec4(p, 1.0);
  vC = iColor; vDist = length(p);
}
)";
static const char* kPartFS = R"(
in vec4 vC; in vec2 vUV; in float vDist; in float vShade; in vec2 vShape;
uniform float uExposure; uniform vec3 uFog; uniform float uFogEnd; uniform int uCube; uniform int uAdd;
out vec4 oColor;
float h2(vec2 p){ return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vn2(vec2 p){ vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h2(i), h2(i + vec2(1.0, 0.0)), f.x), mix(h2(i + vec2(0.0, 1.0)), h2(i + vec2(1.0, 1.0)), f.x), f.y); }
void main(){
  float a = vC.a;
  float shade = vShade;
  if (uCube == 0) {
    float d = length(vUV);
    if (d >= 1.0) discard;
    float hard = vShape.x;
    // a ragged, billowing edge (two octaves of noise, a different puff for every seed)
    vec2 o = vec2(vShape.y * 7.31, vShape.y * 3.17);
    float n = vn2(vUV * 2.2 + o) * 0.65 + vn2(vUV * 4.7 + o.yx) * 0.35;
    float edge = mix(1.0 - d * d - (n - 0.5) * 0.9, 1.0 - pow(d, 6.0), hard);
    a *= clamp(edge * mix(1.6, 4.0, hard), 0.0, 1.0);
    if (a < 0.004) discard;
    shade = mix(0.78 + 0.44 * n - 0.25 * vUV.y * (1.0 - hard), 1.0, hard);  // lighter on top, darker below
  }
  vec3 col = max(vC.rgb * shade * uExposure, vec3(0.0));
  col = sqrt(col / max(1.0, max(col.r, max(col.g, col.b))));
  float f = clamp(vDist / max(uFogEnd, 1.0), 0.0, 1.0);
  if (uAdd == 1) oColor = vec4(col * a * (1.0 - f * f), 1.0);
  else oColor = vec4(mix(col, uFog, f * f), uCube == 1 ? 1.0 : a);
}
)";

// the world shader's tone map (toneMap in shaders.cpp), for colours set from the CPU (fog)
static vec3 toneMapCpu(vec3 c) {
  c = vec3(std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f));
  float m = std::max(1.0f, std::max(c.x, std::max(c.y, c.z)));
  return vec3(std::sqrt(c.x / m), std::sqrt(c.y / m), std::sqrt(c.z / m));
}

void Renderer::loadProg(Prog& p, GLuint id) {
  p.id = id;
  p.uViewProj = glGetUniformLocation(id, "uViewProj");
  p.uChunkOffset = glGetUniformLocation(id, "uChunkOffset");
  p.uChunkTexel = glGetUniformLocation(id, "uChunkTexel");
  p.uBodyQ = glGetUniformLocation(id, "uBodyQ");
  p.uDynN = glGetUniformLocation(id, "uDynN");
  p.uDynPos = glGetUniformLocation(id, "uDynPos");
  p.uDynCol = glGetUniformLocation(id, "uDynCol");
  p.uPivot = glGetUniformLocation(id, "uPivot");
  p.turnSet = false;
  p.uLightBase = glGetUniformLocation(id, "uLightBase");
  p.uLightSub = glGetUniformLocation(id, "uLightSub");
  p.uDetailBase = glGetUniformLocation(id, "uDetailBase");
  p.uDirBase = glGetUniformLocation(id, "uDirBase");
  p.uFogColor = glGetUniformLocation(id, "uFogColor");
  p.uFogStart = glGetUniformLocation(id, "uFogStart");
  p.uFogEnd = glGetUniformLocation(id, "uFogEnd");
  p.uPass = glGetUniformLocation(id, "uPass");
  p.uFlatLight = glGetUniformLocation(id, "uFlatLight");
  p.uFlatDir = glGetUniformLocation(id, "uFlatDir");
  p.uTime = glGetUniformLocation(id, "uTime");
  p.uCamWorld = glGetUniformLocation(id, "uCamWorld");
  p.uScale = glGetUniformLocation(id, "uScale");
  p.uLodLight = glGetUniformLocation(id, "uLodLight");
  p.uSunDir = glGetUniformLocation(id, "uSunDir");
  p.uSunCol = glGetUniformLocation(id, "uSunCol");
  p.uAmb = glGetUniformLocation(id, "uAmb");
  p.uZenith = glGetUniformLocation(id, "uZenith");
  p.uHorizon = glGetUniformLocation(id, "uHorizon");
  p.uVoxCam = glGetUniformLocation(id, "uVoxCam");
  p.uVoxFrac = glGetUniformLocation(id, "uVoxFrac");
  p.uVoxLo = glGetUniformLocation(id, "uVoxLo");
  p.uVoxHi = glGetUniformLocation(id, "uVoxHi");
  p.uVoxSteps = glGetUniformLocation(id, "uVoxSteps");
  p.uCamFwd = glGetUniformLocation(id, "uCamFwd");
  p.uZMin = glGetUniformLocation(id, "uZMin");
  p.uCamRel = glGetUniformLocation(id, "uCamRel");
  p.uSeaRel = glGetUniformLocation(id, "uSeaRel");
  p.uRuns = glGetUniformLocation(id, "uRuns");
  p.uClip = glGetUniformLocation(id, "uClip");
  p.uGreedy = glGetUniformLocation(id, "uGreedy");
  p.uGhost = glGetUniformLocation(id, "uGhost");
  p.uGhostKind = glGetUniformLocation(id, "uGhostKind");
  p.uExposure = glGetUniformLocation(id, "uExposure");
  glUseProgram(id);
  // chunk drawing unless a LOD pass sets otherwise (and puts these back)
  glUniform2f(p.uScale, 1, 1);
  glUniform1i(p.uLodLight, 0);
  glUniform1ui(p.uDirBase, 0u);
  glUniform1f(p.uZMin, -1e30f);
  glUniform1i(glGetUniformLocation(id, "uTexDef"), 0);
  glUniform1i(glGetUniformLocation(id, "uMat"), 1);
  glUniform1i(glGetUniformLocation(id, "uLight"), 2);
  glUniform1i(glGetUniformLocation(id, "uImages"), 3);
  glUniform1i(glGetUniformLocation(id, "uNoise"), 4);
  glUniform1i(glGetUniformLocation(id, "uQuads"), 5);
  glUniform1i(glGetUniformLocation(id, "uDetail"), 6);
  glUniform1i(glGetUniformLocation(id, "uVox"), 7);
  glUniform1i(glGetUniformLocation(id, "uVoxC"), 8);
  glUniform1i(glGetUniformLocation(id, "uLodCol"), 9);
  glUniform1i(p.uVoxSteps, 0);  // (until a pass says where the blocks are)
}

bool Renderer::init() {
  // the world programs; flat surfaces if the chosen depth does not compile on this device
  worldReady_ = recompileWorld();
  if (!worldReady_ && (relief_ || texDebug_)) {
    logError("surface depth %d: the world shaders did not compile, using flat surfaces", relief_);
    relief_ = texDebug_ = 0;
    worldReady_ = recompileWorld();
  }
  skyProg_ = glCompileProgram("sky", kSkyVS, kSkyFS);
  lineProg = glCompileProgram("lines", kLineVS, kLineFS);
  solidProg_ = glCompileProgram("solid", kSolidVS, kSolidFS);
  partProg_ = glCompileProgram("particles", kPartVS, kPartFS);
  if (!worldReady_ || !skyProg_ || !lineProg || !solidProg_ || !partProg_) return false;
  glGenVertexArrays(1, &skyVao_);
  glGenVertexArrays(1, &lineVao_);
  glGenBuffers(1, &lineVbo_);
  glBindVertexArray(lineVao_);
  glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void*)0);
  glBindVertexArray(0);
  glGenVertexArrays(1, &solidVao_);
  glGenBuffers(1, &solidVbo_);
  glBindVertexArray(solidVao_);
  glBindBuffer(GL_ARRAY_BUFFER, solidVbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SolidVert), (void*)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(SolidVert), (void*)12);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(SolidVert), (void*)24);
  glBindVertexArray(0);
  {
    // particle meshes: a unit cube (36 corners with normals), then a quad (4 corners, a strip)
    std::vector<float> m;
    const float N[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int f = 0; f < 6; f++) {
      vec3 n(N[f][0], N[f][1], N[f][2]);
      vec3 u = std::fabs(n.y) > 0.5f ? vec3(1, 0, 0) : vec3(0, 1, 0);
      vec3 v = cross(n, u);
      vec3 c[4] = {n * 0.5f - u * 0.5f - v * 0.5f, n * 0.5f + u * 0.5f - v * 0.5f, n * 0.5f + u * 0.5f + v * 0.5f, n * 0.5f - u * 0.5f + v * 0.5f};
      int idx[6] = {0, 1, 2, 0, 2, 3};
      for (int i : idx) m.insert(m.end(), {c[i].x, c[i].y, c[i].z, n.x, n.y, n.z});
    }
    float quad[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (auto& qd : quad) m.insert(m.end(), {qd[0], qd[1], 0.0f, 0.0f, 0.0f, 1.0f});
    glGenBuffers(1, &partMeshVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, partMeshVbo_);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m.size() * sizeof(float)), m.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &partInstVbo_);
    for (GLuint* vao : {&partCubeVao_, &partQuadVao_}) {
      glGenVertexArrays(1, vao);
      glBindVertexArray(*vao);
      glBindBuffer(GL_ARRAY_BUFFER, partMeshVbo_);
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void*)12);
      glBindBuffer(GL_ARRAY_BUFFER, partInstVbo_);
      for (int a = 0; a < 3; a++) {
        glEnableVertexAttribArray(2 + a);
        glVertexAttribPointer(2 + a, 4, GL_FLOAT, GL_FALSE, sizeof(ParticleInst), (void*)(size_t)(a * 16));
        glVertexAttribDivisor(2 + a, 1);
      }
    }
    glBindVertexArray(0);
  }

  glGenTextures(1, &texDef_);
  glGenTextures(1, &matTex_);
  glGenTextures(1, &images_);
  glBindTexture(GL_TEXTURE_2D_ARRAY, images_);
  uint32_t white[16 * 16];
  for (auto& w : white) w = 0xffffffffu;
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 16, 16, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  {
    // Random values on a 64^3 lattice that wraps. Linear filtering interpolates 8 of them in one fetch, which is
    // what smooth value noise does with 8 hashes per lookup. Generated, never loaded: the same on every device.
    const int N = 64;
    std::vector<uint8_t> v((size_t)N * N * N);
    for (size_t i = 0; i < v.size(); i++) v[i] = (uint8_t)(mix64(i + 0x2545f4914f6cdd1dull) >> 56);
    glGenTextures(1, &noise_);
    glBindTexture(GL_TEXTURE_3D, noise_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, N, N, N, 0, GL_RED, GL_UNSIGNED_BYTE, v.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
  }
  {
    // light atlas: 1024 wide, as tall as the GPU allows up to 16384 rows (64 MB). The plain light starts at 8 MB and
    // grows with the chunks loaded; the finer per-face light ("light detail") of the nearest chunks has its own fixed
    // 16 MB on phones, 32 MB on PCs
    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    // Computers draw 24 chunks around them to start with: over 3,300 chunks with faces in hills, of about 10,000 light
    // texels each (35,000 rows of 1,024, about 140 MB, measured 11 December 2026), more than two textures as tall as
    // GPUs allow (16,384 rows). So their light goes on in more pages, up to four (256 MB: about 6,500 chunks, 33 chunks
    // around in hills). A phone's 6 chunks take a quarter of a page (4,061 rows, measured the same day), and a second
    // page is there for a phone whose textures may only be half as tall. (TRIVOX_LIGHT_PAGES and TRIVOX_LIGHT_ROWS:
    // another number of pages and another height for each, for tests)
#ifdef __ANDROID__
    const int maxRows = std::max(2048, std::min(16384, (int)maxTex));
    light.init(2048, false, maxRows);
    light.setMaxPages(2);
#else
    const int maxRows = getenv("TRIVOX_LIGHT_ROWS") ? std::clamp(atoi(getenv("TRIVOX_LIGHT_ROWS")), 64, std::min(16384, (int)maxTex))
                                                    : std::max(2048, std::min(16384, (int)maxTex));
    light.init(std::min(2048, maxRows), false, maxRows);
    light.setMaxPages(getenv("TRIVOX_LIGHT_PAGES") ? std::clamp(atoi(getenv("TRIVOX_LIGHT_PAGES")), 1, 64) : 4);
#endif
#ifdef __ANDROID__
    detail.init(std::max(2048, std::min(4096, (int)maxTex)));
#else
    // (TRIVOX_DETAIL_ROWS: another size, e.g. a phone's 4096, for tests)
    detail.init(std::max(2048, std::min(getenv("TRIVOX_DETAIL_ROWS") ? atoi(getenv("TRIVOX_DETAIL_ROWS")) : 8192, (int)maxTex)));
#endif
    // LOD tiles: sun and sky visibility per coarse face (two bytes a texel) and its colour beside it (two more), in
    // pages of 16 MB on phones (up to 3) and 32 MB on computers (up to 4). Distant terrain at a phone's default detail
    // takes more than one page when the 3D picture is 720 pixels high or more.
#ifdef __ANDROID__
    lodLightRows_ = std::max(1024, std::min(4096, (int)maxTex));
    lodLightMaxPages_ = 3;
#else
    // (TRIVOX_LOD_ROWS: another size, e.g. a phone's 4096, or a few rows to see what happens when it is full: then
    // one page only, unless TRIVOX_LOD_PAGES says how many, e.g. a phone's 3)
    lodLightRows_ = getenv("TRIVOX_LOD_ROWS") ? std::clamp(atoi(getenv("TRIVOX_LOD_ROWS")), 16, (int)maxTex) : std::max(1024, std::min(8192, (int)maxTex));
    lodLightMaxPages_ = getenv("TRIVOX_LOD_PAGES") ? std::clamp(atoi(getenv("TRIVOX_LOD_PAGES")), 1, 16) : getenv("TRIVOX_LOD_ROWS") ? 1 : 4;
#endif
    lodLight_.clear();
    lodColor_.clear();
    addLodLightPage();
  }
  return true;
}

// a page of light for LOD tiles, and the texture of their colours beside it (16 bits a face cell, see lodPackColor)
void Renderer::addLodLightPage() {
  lodLight_.push_back(std::make_unique<LightAtlas>());
  lodLight_.back()->init(lodLightRows_, true);
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R16UI, LightAtlas::W, lodLightRows_, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  lodColor_.push_back(t);
}

void Renderer::setSurface(int relief, int debug, int reflect) {
  relief = std::clamp(relief, 0, 2);
  debug = std::clamp(debug, 0, 5);
  reflect = std::clamp(reflect, 0, 2);
  bool same = relief == relief_ && debug == texDebug_ && (reflect > 0) == (reflect_ > 0);
  int r0 = relief_, d0 = texDebug_, f0 = reflect_;
  relief_ = relief;
  texDebug_ = debug;
  reflect_ = reflect;  // (near and far are the same programs: only the steps differ)
  if (same) return;
  if (worldReady_ && !recompileWorld()) {
    relief_ = r0;
    texDebug_ = d0;
    reflect_ = f0;
    logError("surface depth %d, reflections %d: the world shaders did not compile, keeping %d, %d", relief, reflect, r0, f0);
  }
}

bool Renderer::recompileWorld() {
  // (parallax: the opaque faces of chunks, where a texture with a height shape is near enough to stand out; cut-out
  // and see-through faces, model triangles and distant terrain only relief shading. Base textures with a height shape
  // are all opaque.)
  int r1 = std::min(relief_, 1);
  // (reflections: chunks and their model triangles, not distant terrain, which lies beyond the blocks they trace)
  bool rf = reflect_ > 0;
  std::string fs = worldFS(false, r1, texDebug_, rf), fso = worldFS(true, relief_, texDebug_, rf);
  std::string fs1 = worldFS(false, r1, texDebug_);
  std::string fst = rf ? worldFS(false, r1, texDebug_, true) : fs1;
  GLuint q = glCompileProgram("world_quads", worldQuadVS().c_str(), fs.c_str());
  GLuint o = glCompileProgram("world_opaque", worldQuadVS().c_str(), fso.c_str());
  GLuint os = relief_ >= 2 ? glCompileProgram("world_opaque_shaded", worldQuadVS().c_str(), worldFS(true, r1, texDebug_, rf).c_str()) : 0;
  // (model triangles: their own normals, flat and smooth, light them rather than their face's axis)
  GLuint t = glCompileProgram("world_tris", worldTriVS().c_str(), ("#define TRI_SHADE 1\n" + fst).c_str());
  // distant terrain: nearly all of it flat (its opaque faces: without discard, so early depth tests work, but for
  // the few coarse tiles that reach in among the chunks); what glows, and water, by the world shader
  GLuint lq = glCompileProgram("lod_quads", lodVS().c_str(), fs1.c_str());
  const std::string lfv = lodFlatVS(relief_ > 0, kLodGlossA2, kLodShareStep);
  GLuint lf = glCompileProgram("lod_flat", lfv.c_str(), lodFlatFS(false, texDebug_).c_str());
  GLuint lc = glCompileProgram("lod_flat_clip", lfv.c_str(), lodFlatFS(true, texDebug_).c_str());
  // (crossed cards: cut out, with the discard of coarse tiles too)
  GLuint lk = glCompileProgram("lod_cards", lodFlatVS(relief_ > 0, kLodGlossA2, kLodShareStep, true).c_str(), lodFlatFS(true, texDebug_, true).c_str());
  // the ghost: lit flat (no parallax, no reflections, as icons), with its pattern
  const std::string fsg = "#define GHOST 1\n" + fs1;
  GLuint gq = glCompileProgram("ghost_quads", worldQuadVS().c_str(), fsg.c_str());
  GLuint gt = glCompileProgram("ghost_tris", worldTriVS().c_str(), ("#define TRI_SHADE 1\n" + fsg).c_str());
  if (!q || !o || (relief_ >= 2 && !os) || !t || !lq || !lf || !lc || !lk || !gq || !gt) {
    for (GLuint id : {q, o, os, t, lq, lf, lc, lk, gq, gt})
      if (id) glDeleteProgram(id);
    return false;
  }
  for (Prog* p : {&quadProg_, &opaqueProg_, &opaqueShadedProg_, &triProg_, &lodProg_, &lodFlatProg_, &lodFlatClipProg_, &lodCardProg_,
                  &ghostQuadProg_, &ghostTriProg_})
    if (p->id) glDeleteProgram(p->id);
  loadProg(quadProg_, q);
  loadProg(opaqueProg_, o);
  if (os) loadProg(opaqueShadedProg_, os);
  else opaqueShadedProg_ = Prog();
  loadProg(triProg_, t);
  loadProg(lodProg_, lq);
  loadProg(lodFlatProg_, lf);
  loadProg(lodFlatClipProg_, lc);
  loadProg(lodCardProg_, lk);
  loadProg(ghostQuadProg_, gq);
  loadProg(ghostTriProg_, gt);
  clearIconCache();
  return true;
}

void Renderer::uploadTexDefs(const Registry& r) {
  reg = &r;
  baseTex_ = r.textureCount();
  baseImages_ = (int)r.images.size();
  texDefBytes_.assign((size_t)baseTex_ * TEXDEF_BYTES, 0);
  for (int i = 0; i < baseTex_; i++) packTexDef(r.tex(i), &texDefBytes_[(size_t)i * TEXDEF_BYTES]);
  imagePx_.clear();
  for (auto& im : r.images) imagePx_.insert(imagePx_.end(), im.begin(), im.end());
  // the coloured copies start again as materials come (syncMaterials)
  painted_.clear();
  paintedList_.clear();
  paintVersion_ = r.derivedVersion();
  if (!maxTexDefRows_) {
    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    maxTexDefRows_ = std::min(65536, std::max(2048, (int)maxTex));  // (ids are 16 bits in the material table)
  }
  texDefRows_ = 0;
  uploadTexDefRows(0, true);
  matUploaded_ = 0;
  matRows_ = 0;
  clearIconCache();
}

void Renderer::uploadTexDefRows(int from, bool images) {
  const int rows = (int)(texDefBytes_.size() / TEXDEF_BYTES);
  glBindTexture(GL_TEXTURE_2D, texDef_);
  if (rows > texDefRows_) {
    // room for some more copies, so that each new one is not a new texture
    texDefRows_ = std::max(rows, std::min(maxTexDefRows_, std::max(64, texDefRows_ + texDefRows_ / 2)));
    std::vector<uint8_t> all((size_t)texDefRows_ * TEXDEF_BYTES, 0);
    std::copy(texDefBytes_.begin(), texDefBytes_.end(), all.begin());
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, TEXDEF_BYTES / 4, texDefRows_, 0, GL_RGBA, GL_UNSIGNED_BYTE, all.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  } else if (from < rows) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, from, TEXDEF_BYTES / 4, rows - from, GL_RGBA, GL_UNSIGNED_BYTE,
                    &texDefBytes_[(size_t)from * TEXDEF_BYTES]);
  }
  // mod images (16x16 RGBA layers), and the copies' (with none, the white layer init made stays)
  if (images && !imagePx_.empty()) {
    glBindTexture(GL_TEXTURE_2D_ARRAY, images_);
    imageLayers_ = (int)(imagePx_.size() / 256);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 16, 16, (GLsizei)imageLayers_, 0, GL_RGBA, GL_UNSIGNED_BYTE, imagePx_.data());
  }
}

uint16_t Renderer::paintedTex(const Registry& r, uint16_t tex, uint16_t paint, bool& image) {
  if (!paint || (int)tex >= baseTex_ || r.paint(paint).none()) return tex;
  const uint32_t key = (uint32_t)tex | (uint32_t)paint << 16;
  auto it = painted_.find(key);
  if (it != painted_.end()) return it->second;
  const TextureDef& T = r.tex(tex);
  const bool img = T.pattern == PAT_IMAGE && T.imageLayer >= 0 && T.imageLayer < baseImages_;
  const size_t id = (size_t)baseTex_ + paintedList_.size();
  // the texture's row: as many as the GPU's textures are tall; an image layer: 256 at most (a byte of the row)
  if (id >= (size_t)maxTexDefRows_ || (img && imagePx_.size() / 256 >= 256)) {
    if (!paintedFull_) logError("colours on blocks: this GPU holds %zu coloured textures; more are drawn without their colour", paintedList_.size());
    paintedFull_ = true;
    return tex;
  }
  int16_t layer = -1;
  if (img) {
    layer = (int16_t)(imagePx_.size() / 256);
    imagePx_.resize(imagePx_.size() + 256);
    image = true;
  }
  painted_.emplace(key, (uint16_t)id);
  paintedList_.push_back({tex, paint, layer});
  texDefBytes_.resize((id + 1) * TEXDEF_BYTES);
  paintCopy(r, paintedList_.size() - 1);
  return (uint16_t)id;
}

void Renderer::paintCopy(const Registry& r, size_t i) {
  const PaintedTex& c = paintedList_[i];
  const TextureDef& T = r.tex(c.tex);
  const Paint& P = r.paint(c.paint);
  // the texture's average colour in its texels' own (gamma) values, as the registry works its forms against it
  // (Registry::paintFormOf): Paint, Hue and Saturation need it
  const vec3 mean(std::sqrt(std::max(0.0f, T.albedo.x)), std::sqrt(std::max(0.0f, T.albedo.y)), std::sqrt(std::max(0.0f, T.albedo.z)));
  auto colour = [&](uint8_t* px) {
    const vec3 o = paintReference(P, vec3(px[0], px[1], px[2]) * (1.0f / 255.0f), mean);
    px[0] = (uint8_t)std::lround(o.x * 255.0f);
    px[1] = (uint8_t)std::lround(o.y * 255.0f);
    px[2] = (uint8_t)std::lround(o.z * 255.0f);  // (its alpha kept)
  };
  uint8_t* p = &texDefBytes_[((size_t)baseTex_ + i) * TEXDEF_BYTES];
  packTexDef(T, p);
  const size_t step = (size_t)baseTex_ + i - c.tex;  // (the pattern's seed: how far its id is from its texture's)
  p[1] = (uint8_t)(step & 255);
  p[2] = (uint8_t)(step >> 8);
  for (int k = 0; k < 4; k++) colour(p + 8 + k * 4);  // the palette: every texel the pattern draws comes from it
  if (c.layer >= 0) {
    p[3] = (uint8_t)c.layer;
    const uint32_t* src = &imagePx_[(size_t)T.imageLayer * 256];
    uint32_t* dst = &imagePx_[(size_t)c.layer * 256];
    for (int k = 0; k < 256; k++) {
      uint8_t b[4];
      memcpy(b, &src[k], 4);
      colour(b);
      memcpy(&dst[k], b, 4);
    }
  }
}

// The average colour of every texture as the world shader draws it: the colour of the light it passes on, and
// (weighed by how brightly each texel glows) of its light when it glows. Drawn once (one pixel per texel, 32
// textures per pass, then again for the glow) and read back; kept in a file under a hash of everything the
// pattern library reads, so later starts skip it.
void Renderer::measureTextures(Registry& r, const std::string& cachePath) {
  int n = r.textureCount();
  if (n == 0) return;
  std::string fs = measureFS();
  uint64_t key = hash64(fs.data(), fs.size(), 0x7472766fu + 5);
  for (int i = 0; i < n; i++) {
    // everything in the texture's row but its glow (which a pattern's colours do not read)
    uint8_t h[TEXDEF_BYTES];
    packTexDef(r.tex(i), h);
    h[24] = h[25] = h[26] = 0;
    key = hash64(h, sizeof h, key);
  }
  for (auto& im : r.images) key = hash64(im.data(), im.size() * 4, key);
  // per texture: its average colour (rgb) and opacity, then the colour weighed by glow (rgb, and 0), then the
  // colour of its top, its sides and its underside, each with the share of it that is drawn, then the same three
  // as the world shader shades them out of the sun, then for the same three how wide a highlight is from far away
  // and how much is metal (and 0, and the share drawn again)
  const size_t K = 44;
  std::vector<float> means((size_t)n * K);
  auto apply = [&]() {
    for (int i = 0; i < n; i++) {
      const float* m = &means[(size_t)i * K];
      r.setAlbedo(i, vec3(m[0], m[1], m[2]), m[3], vec3(m[4], m[5], m[6]));
      const vec3 fc[3] = {vec3(m[8], m[9], m[10]), vec3(m[12], m[13], m[14]), vec3(m[16], m[17], m[18])};
      const float cv[3] = {m[11], m[15], m[19]};
      const vec3 sh[3] = {vec3(m[20], m[21], m[22]), vec3(m[24], m[25], m[26]), vec3(m[28], m[29], m[30])};
      const float a2[3] = {m[32], m[36], m[40]}, mt[3] = {m[33], m[37], m[41]};
      r.setFaces(i, fc, cv, sh, a2, mt);
    }
  };
  std::vector<uint8_t> file;
  if (!cachePath.empty() && readFile(cachePath, file) && file.size() == 12 + (size_t)n * K * 4) {
    uint64_t k;
    uint32_t cnt;
    memcpy(&k, file.data(), 8);
    memcpy(&cnt, file.data() + 8, 4);
    if (k == key && (int)cnt == n) {
      memcpy(means.data(), file.data() + 12, (size_t)n * K * 4);
      apply();
      return;
    }
  }
  static const char* kVS = "void main(){ gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n";
  GLuint prog = glCompileProgram("measure", kVS, fs.c_str());
  if (!prog) return;  // keeps the estimate from the palette
  const int W = 256, PER = 32, H = 64 * PER;
  GLuint fbo = 0, tex = 0;
  glGenFramebuffers(1, &fbo);
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (ok) {
    glUseProgram(prog);
    glUniform1i(glGetUniformLocation(prog, "uTexDef"), 0);
    glUniform1i(glGetUniformLocation(prog, "uMat"), 1);
    glUniform1i(glGetUniformLocation(prog, "uLight"), 2);
    glUniform1i(glGetUniformLocation(prog, "uImages"), 3);
    glUniform1i(glGetUniformLocation(prog, "uNoise"), 4);
    glUniform1i(glGetUniformLocation(prog, "uDetail"), 6);
    GLint uTex0 = glGetUniformLocation(prog, "uTex0");
    bindWorldCommon(prog, Camera(), SkyState(), 0, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(skyVao_);
    std::vector<uint8_t> px((size_t)W * H * 4);
    GLint uGlow = glGetUniformLocation(prog, "uGlowPass");
    for (int pass = 0; pass < 4; pass++) {
      glUniform1i(uGlow, pass);
      for (int t0 = 0; t0 < n; t0 += PER) {
        int cnt = std::min(PER, n - t0);
        glViewport(0, 0, W, 64 * cnt);
        glUniform1i(uTex0, t0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, W, 64 * cnt, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int k = 0; k < cnt; k++) {
          // faces: top, two sides, bottom (a block shows one top, four sides and one bottom)
          const float wFace[4] = {1, 2, 2, 1};
          vec3 total(0, 0, 0);
          float opacity = 0;
          vec3 side[3] = {vec3(0, 0, 0), vec3(0, 0, 0), vec3(0, 0, 0)};  // top, sides, underside: colour x drawn
          float drawn[3] = {0, 0, 0};
          for (int f = 0; f < 4; f++) {
            double sr = 0, sg = 0, sb = 0, sa = 0, pr = 0, pg = 0, pb = 0;
            for (int y = 0; y < 64; y++)
              for (int x = 0; x < 64; x++) {
                const uint8_t* q = &px[(((size_t)(k * 64 + y)) * W + (size_t)(f * 64 + x)) * 4];
                double cr = q[0] / 255.0, cg = q[1] / 255.0, cb = q[2] / 255.0, a = q[3] / 255.0;
                cr *= cr; cg *= cg; cb *= cb;  // the shader lights c * c
                sr += cr * a; sg += cg * a; sb += cb * a; sa += a;
                pr += cr; pg += cg; pb += cb;
              }
            // what is drawn of the face: texels weighted by their opacity (cut out holes show nothing)
            vec3 m = sa > 1.0 ? vec3((float)(sr / sa), (float)(sg / sa), (float)(sb / sa)) : vec3((float)(pr / 4096), (float)(pg / 4096), (float)(pb / 4096));
            total += m * (wFace[f] / 6.0f);
            opacity += (float)(sa / 4096) * (wFace[f] / 6.0f);
            const int kind = f == 0 ? 0 : f == 3 ? 2 : 1;
            const float cov = (float)(sa / 4096) * (kind == 1 ? 0.5f : 1.0f);
            side[kind] += m * std::max(cov, 1e-4f);
            drawn[kind] += cov;
          }
          if (pass < 2) {
            float* out = &means[(size_t)(t0 + k) * K + (size_t)pass * 4];
            float sc = pass == 1 ? 4.0f : 1.0f;  // (the glow pass drew a quarter)
            out[0] = total.x * sc;
            out[1] = total.y * sc;
            out[2] = total.z * sc;
            out[3] = pass == 1 ? 0.0f : opacity;
          }
          if (pass != 1)
            for (int kind = 0; kind < 3; kind++) {
              float* o = &means[(size_t)(t0 + k) * K + (pass == 0 ? 8 : pass == 2 ? 20 : 32) + (size_t)kind * 4];
              // (a side has two faces here: each counted with at least a little, so one never drawn has a colour)
              const float wsum = std::max(drawn[kind], kind == 1 ? 2e-4f : 1e-4f);
              o[0] = side[kind].x / wsum;
              o[1] = side[kind].y / wsum;
              o[2] = side[kind].z / wsum;
              o[3] = drawn[kind];
            }
        }
      }
    }
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &tex);
  glDeleteProgram(prog);
  if (!ok) { logError("texture colours: render target incomplete, using palette estimates"); return; }
  apply();
  if (!cachePath.empty()) {
    file.assign(12 + (size_t)n * K * 4, 0);
    uint32_t cnt = (uint32_t)n;
    memcpy(file.data(), &key, 8);
    memcpy(file.data() + 8, &cnt, 4);
    memcpy(file.data() + 12, means.data(), (size_t)n * K * 4);
    writeFile(cachePath, file.data(), file.size());
  }
}

void Renderer::syncMaterials(const Registry& r) {
  uint32_t n = r.materialCount();
  const uint32_t dv = r.derivedVersion();
  if (dv != paintVersion_) {
    // the textures' average colours changed: the copies coloured again, under the same ids
    paintVersion_ = dv;
    for (size_t i = 0; i < paintedList_.size(); i++) paintCopy(r, i);
    if (!paintedList_.empty()) {
      uploadTexDefRows(baseTex_, imagePx_.size() / 256 > (size_t)baseImages_);
      clearIconCache();
    }
  }
  if (n == matUploaded_) return;
  const size_t copies = paintedList_.size();
  bool images = false;
  int rows = (int)((n + 1023) / 1024);
  glBindTexture(GL_TEXTURE_2D, matTex_);
  if (rows > matRows_) {
    int newRows = std::max(rows, std::max(4, matRows_ * 2));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 1024, newRows, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    matRows_ = newRows;
    matUploaded_ = 0;
  }
  uint32_t startRow = matUploaded_ / 1024;
  std::vector<uint32_t> buf;
  for (uint32_t row = startRow; row < (uint32_t)rows; row++) {
    buf.assign(1024 * 4, 0);
    for (uint32_t i = 0; i < 1024; i++) {
      uint32_t id = row * 1024 + i;
      if (id >= n) break;
      const Material& m = r.material(id);
      // the textures drawn: a coloured one's copy
      const uint32_t a = paintedTex(r, m.texA, m.paintA, images), b = paintedTex(r, m.texB, m.paintB, images);
      buf[i * 4 + 0] = a | b << 16;
      buf[i * 4 + 1] = (uint32_t)m.mix | ((uint32_t)m.p[0] << 8) | ((uint32_t)m.p[1] << 16) | ((uint32_t)m.p[2] << 24);
      buf[i * 4 + 2] = m.p[3];
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)row, 1024, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, buf.data());
  }
  matUploaded_ = n;
  if (paintedList_.size() > copies) uploadTexDefRows(baseTex_ + (int)copies, images);
}

void Renderer::setupQuadVAO(GLuint vao, GLuint vbo, size_t offset) {
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribIPointer(0, 4, GL_UNSIGNED_INT, 16, (void*)offset);
  glVertexAttribDivisor(0, 1);
  glBindVertexArray(0);
}
void Renderer::setupTriVAO(GLuint vao, GLuint vbo) {
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_SHORT, GL_FALSE, sizeof(TriVert), (void*)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_BYTE, GL_TRUE, sizeof(TriVert), (void*)6);
  glEnableVertexAttribArray(2);
  glVertexAttribIPointer(2, 1, GL_UNSIGNED_BYTE, sizeof(TriVert), (void*)9);
  glEnableVertexAttribArray(3);
  glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(TriVert), (void*)12);
  glEnableVertexAttribArray(4);
  glVertexAttribIPointer(4, 1, GL_UNSIGNED_INT, sizeof(TriVert), (void*)16);
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(5, 3, GL_BYTE, GL_TRUE, sizeof(TriVert), (void*)20);
  glEnableVertexAttribArray(6);
  glVertexAttribPointer(6, 1, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(TriVert), (void*)23);  // (pad: the polygon's shade)
  glBindVertexArray(0);
}

bool Renderer::buildGPU(ChunkGPU& g, const MeshData& md) {
  size_t nq = md.opaque.size() + md.cutout.size() + md.translucent.size();
  if (nq) {
    glGenBuffers(1, &g.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nq * sizeof(QuadInst)), nullptr, GL_STATIC_DRAW);
    size_t off = 0;
    const std::vector<QuadInst>* lists[3] = {&md.opaque, &md.cutout, &md.translucent};
    for (int i = 0; i < 3; i++) {
      g.count[i] = (int)lists[i]->size();
      if (g.count[i]) {
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(off * sizeof(QuadInst)), (GLsizeiptr)(lists[i]->size() * sizeof(QuadInst)), lists[i]->data());
        glGenVertexArrays(1, &g.vao[i]);
        setupQuadVAO(g.vao[i], g.vbo, off * sizeof(QuadInst));
      }
      off += lists[i]->size();
    }
  }
  // kept to be sorted unless all lie in one plane facing one way (a stretch of open water): no order to keep there
  bool onePlane = true;
  auto planeOf = [](const QuadInst& q) {
    uint32_t face = (q.b >> 20) & 7u;
    uint32_t axis = face >> 1;
    return (face << 16) | ((q.a >> (10 * axis)) & 1023u) | (((q.b >> 29) & 1u) << 12);
  };
  for (size_t i = 1; i < md.translucent.size() && onePlane; i++) onePlane = planeOf(md.translucent[i]) == planeOf(md.translucent[0]);
  if (!onePlane) g.trans = md.translucent;
  // whether an opaque face's texture stands out at Parallax, as the world shader decides it (its material not a mix, or
  // only tinted, and the texture with a height shape)
  g.relief = false;
  for (size_t i = 0; reg && i < md.opaque.size() && !g.relief; i++) {
    const Material& m = reg->material(md.opaque[i].c & 0xffffffu);
    g.relief = (m.mix == 0 || m.mix == 13) && reg->tex(m.texA).parallax != 0;
  }
  if (!md.tris.empty()) {
    glGenBuffers(1, &g.triVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.triVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(md.tris.size() * sizeof(TriVert)), md.tris.data(), GL_STATIC_DRAW);
    glGenVertexArrays(1, &g.triVao);
    setupTriVAO(g.triVao, g.triVbo);
    g.nTris = (int)md.tris.size();
  }
  // the light block: (N+1)^2 = 4 corners for each face (block faces first, then model faces; see lightBlockSize), then
  // a texel for each face saying where its light comes from (lightDirOffset)
  g.greedy = 0;
  while ((size_t)g.greedy < md.faces.size() && md.faces[(size_t)g.greedy].kind == 0) g.greedy++;
  g.lightCount = (int)md.faces.size() * 5;
  g.lightBase = light.alloc(g.lightCount, true);
  g.dirBase = g.lightBase < 0 ? -1 : g.lightBase + (int)md.faces.size() * 4;
  if (g.lightBase < 0 && light.failed < 4)
    logInfo("light atlas full (%d rows in %d pages): a chunk is drawn without its light", light.usedRows(), light.pages());
  return true;
}
void Renderer::freeGPU(ChunkGPU& g) {
  if (g.vbo) glDeleteBuffers(1, &g.vbo);
  if (g.triVbo) glDeleteBuffers(1, &g.triVbo);
  for (int i = 0; i < 3; i++) if (g.vao[i]) glDeleteVertexArrays(1, &g.vao[i]);
  if (g.triVao) glDeleteVertexArrays(1, &g.triVao);
  light.free(g.lightBase, g.lightCount);
  g = ChunkGPU();
}

void Renderer::setLightDetail(ivec3 cpos, int base, int sub) {
  auto it = chunks_.find(cpos);
  if (it == chunks_.end()) return;
  it->second.detailBase = base;
  it->second.lightSub = sub;
}
void Renderer::setPartLightDetail(uint64_t key, int base, int sub) {
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  it->second.detailBase = base;
  it->second.lightSub = sub;
}

int Renderer::uploadChunk(const MeshData& md) {
  removeChunk(md.cpos);
  if (md.empty()) return -1;
  ChunkGPU g;
  g.pos = md.cpos;
  g.version = md.version;
  g.origin = (md.cpos * CS).f();
  g.texel = md.cpos * (CS * 16);
  buildGPU(g, md);
  chunks_[md.cpos] = g;
  return g.lightBase;
}

void Renderer::removeChunk(ivec3 pos) {
  auto it = chunks_.find(pos);
  if (it == chunks_.end()) return;
  freeGPU(it->second);
  chunks_.erase(it);
}

int Renderer::uploadPart(uint64_t key, const MeshData& md, ivec3 texelOrigin, vec3 origin) {
  removePart(key);
  if (md.empty()) return -1;
  ChunkGPU g;
  g.pos = md.cpos;
  g.origin = origin;
  g.texel = texelOrigin;
  buildGPU(g, md);
  parts_[key] = g;
  return g.lightBase;
}
void Renderer::removePart(uint64_t key) {
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  freeGPU(it->second);
  parts_.erase(it);
}
void Renderer::setPartXform(uint64_t key, vec3 origin, vec4 q, vec3 pivot) {
  auto it = parts_.find(key);
  if (it == parts_.end()) return;
  ChunkGPU& g = it->second;
  g.origin = origin;
  g.turned = q.x != 0 || q.y != 0 || q.z != 0 || q.w != 0;
  g.q = q;
  g.pivot = pivot;
}
void Renderer::setDyn(Prog& p, vec3 cam) {
  float pos[4 * kMaxDyn], col[3 * kMaxDyn];
  int n = (int)std::min(dyn_.size(), (size_t)kMaxDyn);
  for (int i = 0; i < n; i++) {
    vec3 r = dyn_[(size_t)i].pos - cam;
    pos[i * 4] = r.x; pos[i * 4 + 1] = r.y; pos[i * 4 + 2] = r.z; pos[i * 4 + 3] = dyn_[(size_t)i].reach;
    col[i * 3] = dyn_[(size_t)i].col.x; col[i * 3 + 1] = dyn_[(size_t)i].col.y; col[i * 3 + 2] = dyn_[(size_t)i].col.z;
  }
  glUniform1i(p.uDynN, n);
  if (n > 0) {
    glUniform4fv(p.uDynPos, n, pos);
    glUniform3fv(p.uDynCol, n, col);
  }
}
void Renderer::setSky(Prog& p, const SkyState& sky) {
  glUniform3f(p.uSunDir, sky.sunDir.x, sky.sunDir.y, sky.sunDir.z);
  glUniform3f(p.uSunCol, sky.sunColor.x, sky.sunColor.y, sky.sunColor.z);
  glUniform3f(p.uAmb, sky.ambient.x, sky.ambient.y, sky.ambient.z);
  glUniform3f(p.uZenith, sky.skyZenith.x, sky.skyZenith.y, sky.skyZenith.z);
  glUniform3f(p.uHorizon, sky.skyHorizon.x, sky.skyHorizon.y, sky.skyHorizon.z);
}
// Reflections trace the blocks around the camera (WorldGrid); positions relative to the camera's cell keep them exact
// far from the world's origin. Near: 24 steps a ray (a voxel each, four across open air), far: 64.
void Renderer::setVox(Prog& p, vec3 cam) {
  if (p.uVoxSteps < 0) return;
  if (!reflections() || !grid.ready()) { glUniform1i(p.uVoxSteps, 0); return; }
  ivec3 cc(ifloor(cam.x), ifloor(cam.y), ifloor(cam.z));
  ivec3 lo = grid.lo() - cc, hi = grid.hi() - cc;
  glUniform3i(p.uVoxCam, (cc.x & (WorldGrid::SX - 1)) + 2 * WorldGrid::SX, (cc.y & (WorldGrid::SY - 1)) + 2 * WorldGrid::SY,
              (cc.z & (WorldGrid::SZ - 1)) + 2 * WorldGrid::SZ);
  glUniform3f(p.uVoxFrac, cam.x - (float)cc.x, cam.y - (float)cc.y, cam.z - (float)cc.z);
  glUniform3i(p.uVoxLo, lo.x, lo.y, lo.z);
  glUniform3i(p.uVoxHi, hi.x, hi.y, hi.z);
  glUniform1i(p.uVoxSteps, reflect_ >= 2 ? 64 : 24);
}
// a turned body's part is drawn turned; everything else with no turn (the uniforms stay as they are until then)
void Renderer::setTurn(Prog& p, const ChunkGPU& g) {
  if (!g.turned && !p.turnSet) return;
  glUniform4f(p.uBodyQ, g.q.x, g.q.y, g.q.z, g.q.w);
  glUniform3f(p.uPivot, g.pivot.x, g.pivot.y, g.pivot.z);
  p.turnSet = g.turned;
}

Renderer::Anchored Renderer::anchored(const Camera& cam) {
  Anchored a;
  a.anchor = vec3(std::floor(cam.pos.x / 1024.0f) * 1024.0f, std::floor(cam.pos.y / 1024.0f) * 1024.0f, std::floor(cam.pos.z / 1024.0f) * 1024.0f);
  a.rel = cam.pos - a.anchor;
  a.viewProj = cam.viewProj * mat4::translate(vec3(-a.rel.x, -a.rel.y, -a.rel.z));
  return a;
}
void Renderer::setCamera(Prog& p, const Anchored& a) {
  glUniformMatrix4fv(p.uViewProj, 1, GL_FALSE, a.viewProj.m);
  glUniform3f(p.uCamRel, a.rel.x, a.rel.y, a.rel.z);
}

// A chunk that got no room in the light atlas (only when it is as large as the GPU allows) is drawn with plain
// directional light instead of reading texels that belong to other chunks.
void Renderer::noLight(Prog& p, bool on) {
  glUniform1f(p.uFlatLight, on ? 0.8f : 0.0f);
  if (on) glUniform3f(p.uFlatDir, 0.4f, 0.9f, 0.6f);
}
void Renderer::setChunkLight(Prog& p, const ChunkGPU& g) {
  const bool lit = g.lightBase >= 0;
  const int page = lit ? LightAtlas::pageOf(g.lightBase) : lightBound_;
  if (page != lightBound_) {
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, light.texOf(page));
    glActiveTexture(GL_TEXTURE0);
    lightBound_ = page;
  }
  glUniform1ui(p.uLightBase, lit ? (unsigned)LightAtlas::inPage(g.lightBase) : 0u);
  noLight(p, !lit);
  glUniform1ui(p.uDirBase, g.dirBase < 0 || g.turned ? 0u : (unsigned)LightAtlas::inPage(g.dirBase));
}

void Renderer::bindWorldCommon(GLuint, const Camera&, const SkyState&, float, float) {
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texDef_);
  glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, matTex_);
  glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, light.tex);
  lightBound_ = 0;
  glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D_ARRAY, images_);
  glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_3D, noise_);
  glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_2D, detail.tex);
  glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_3D, grid.tex());
  glActiveTexture(GL_TEXTURE8); glBindTexture(GL_TEXTURE_3D, grid.coarse());
  glActiveTexture(GL_TEXTURE0);
}

void Renderer::renderSky(const Camera& cam, const SkyState& sky) {
  // drawn after the opaque world, only where nothing is (at the far end of the depth range): no pixel is shaded twice
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_FALSE);
  glUseProgram(skyProg_);
  mat4 inv = cam.viewProj.inverse();
  glUniformMatrix4fv(glGetUniformLocation(skyProg_, "uInvViewProj"), 1, GL_FALSE, inv.m);
  glUniform3f(glGetUniformLocation(skyProg_, "uZenith"), sky.skyZenith.x, sky.skyZenith.y, sky.skyZenith.z);
  glUniform3f(glGetUniformLocation(skyProg_, "uHorizon"), sky.skyHorizon.x, sky.skyHorizon.y, sky.skyHorizon.z);
  glUniform1f(glGetUniformLocation(skyProg_, "uExposure"), exposure);
  glUniform3f(glGetUniformLocation(skyProg_, "uSunDir"), sky.sunPos.x, sky.sunPos.y, sky.sunPos.z);
  glUniform3f(glGetUniformLocation(skyProg_, "uMoonDir"), sky.moonDir.x, sky.moonDir.y, sky.moonDir.z);
  glUniform1f(glGetUniformLocation(skyProg_, "uMoonBright"), sky.moonBright);
  glUniform1f(glGetUniformLocation(skyProg_, "uDaylight"), sky.daylight);
  glBindVertexArray(skyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
}

namespace {
// (rel: its opaque faces need the program with parallax, see opaqueShadedProg_)
struct Vis { ChunkGPU* g; float d; bool rel = false; };
}

double Renderer::clock() const { return testClock >= 0 ? testClock : nowSeconds(); }

void Renderer::render(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd) {
  time_ = clock();
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(GL_CCW);
  vec3 fogc = sky.skyHorizon;
  fogc = toneMapCpu(fogc * exposure);

  std::vector<Vis> vis;
  vis.reserve(chunks_.size() + parts_.size());
  auto consider = [&](ChunkGPU& g, bool world) {
    vec3 mn, mx;
    g.bounds(cam.pos, mn, mx);
    if (!cam.frustum.boxVisible(mn, mx)) return;
    vec3 c = (mn + mx) * 0.5f;
    float d = length(c);
    if (d > fogEnd + CS) return;
    if (world && occlusion && !occlusion->visible(g.pos)) {  // behind solid ground
      stats.occluded++;
      return;
    }
    if (world && chunkVisible && !chunkVisible(g.pos)) return;  // a LOD tile draws this part
    // (the parallax program where a face with a height shape may lie nearer than 40 voxels, where it stops standing
    // out; never on turned bodies)
    vec3 near(clampf(0.0f, mn.x, mx.x), clampf(0.0f, mn.y, mx.y), clampf(0.0f, mn.z, mx.z));
    bool rel = g.relief && !g.turned && length(near) < 41.0f;
    vis.push_back({&g, d, rel});
  };
  for (auto& kv : chunks_) consider(kv.second, true);
  for (auto& kv : parts_) consider(kv.second, false);
  std::sort(vis.begin(), vis.end(), [](const Vis& a, const Vis& b) { return a.d < b.d; });
  float t = (float)std::fmod(time_, 3600.0);

  const Anchored an = anchored(cam);
  auto setCommon = [&](Prog& p) {
    glUseProgram(p.id);
    setCamera(p, an);
    glUniform3f(p.uFogColor, fogc.x, fogc.y, fogc.z);
    glUniform1f(p.uFogStart, fogStart);
    glUniform1f(p.uFogEnd, fogEnd);
    glUniform1f(p.uFlatLight, 0);
    glUniform1f(p.uExposure, exposure);
    glUniform1f(p.uTime, t);
    setDyn(p, cam.pos);
    setSky(p, sky);
    setVox(p, cam.pos);
  };
  auto setChunk2 = [&](Prog& p, ChunkGPU* g) {
    setTurn(p, *g);
    vec3 off = g->origin - an.anchor;
    glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
    ivec3 ct = g->texel;
    glUniform3i(p.uChunkTexel, ct.x + OFS, ct.y + OFS, ct.z + OFS);
    setChunkLight(p, *g);
    bool det = g->lightSub > 1 && g->detailBase >= 0;
    glUniform1ui(p.uLightSub, det ? (unsigned)g->lightSub : 1u);
    glUniform1ui(p.uDetailBase, det ? (unsigned)g->detailBase : 0u);
    glUniform1ui(p.uGreedy, (unsigned)g->greedy);
  };

  // opaque quads, nearest first, with a program that never discards: hidden pixels are rejected before shading. At
  // Parallax, chunks without a face that stands out near enough use the program without it (opaqueShadedProg_)
  Prog* shaded = opaqueShadedProg_.id ? &opaqueShadedProg_ : &opaqueProg_;
  if (shaded != &opaqueProg_) {
    setCommon(*shaded);
    glUniform1i(shaded->uPass, 0);
  }
  setCommon(opaqueProg_);
  glUniform1i(opaqueProg_.uPass, 0);
  Prog* cur = &opaqueProg_;
  for (auto& v : vis) {
    if (!v.g->count[0]) continue;
    Prog* p = v.rel ? &opaqueProg_ : shaded;
    if (p != cur) {
      glUseProgram(p->id);
      cur = p;
    }
    setChunk2(*p, v.g);
    glBindVertexArray(v.g->vao[0]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, v.g->count[0]);
    stats.quads += v.g->count[0];
    stats.drawCalls++;
  }
  // cutout quads
  setCommon(quadProg_);
  glUniform1i(quadProg_.uPass, 1);
  for (auto& v : vis) {
    if (!v.g->count[1]) continue;
    setChunk2(quadProg_, v.g);
    glBindVertexArray(v.g->vao[1]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, v.g->count[1]);
    stats.quads += v.g->count[1];
    stats.drawCalls++;
  }
  // triangles (slopes, plants) - two sided
  glDisable(GL_CULL_FACE);
  setCommon(triProg_);
  glUniform1i(triProg_.uPass, 1);
  for (auto& v : vis) {
    if (!v.g->nTris) continue;
    setChunk2(triProg_, v.g);
    glBindVertexArray(v.g->triVao);
    glDrawArrays(GL_TRIANGLES, 0, v.g->nTris);
    stats.tris += v.g->nTris / 3;
    stats.drawCalls++;
  }
  glEnable(GL_CULL_FACE);
  glBindVertexArray(0);
  const ChunkGPU none;
  for (Prog* p : {&opaqueProg_, &opaqueShadedProg_, &quadProg_, &triProg_}) {
    if (!p->id) continue;
    glUseProgram(p->id);
    setTurn(*p, none);
  }
  stats.chunksDrawn = (int)vis.size();
}

// Translucent faces are drawn without writing depth, so they must come back to front: a chunk's own in order of the
// distance of their centres from the camera (`rel`: the camera relative to the chunk's origin), farthest first.
// Their light comes with each quad, so only the order in the buffer changes.
void Renderer::sortTranslucent(ChunkGPU& g, vec3 rel) {
  g.sortedAt = rel;
  static thread_local std::vector<std::pair<float, uint32_t>> key;
  static thread_local std::vector<QuadInst> sorted;
  const size_t n = g.trans.size();
  key.resize(n);
  for (size_t i = 0; i < n; i++) {
    const QuadInst& q = g.trans[i];
    vec3 p((float)(q.a & 1023u), (float)((q.a >> 10) & 1023u), (float)((q.a >> 20) & 1023u));
    float w = (float)(q.b & 1023u), h = (float)((q.b >> 10) & 1023u);
    int face = (int)((q.b >> 20) & 7u);
    vec3 U = face < 2 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    vec3 V = face < 2 ? vec3(0, 1, 0) : (face < 4 ? vec3(0, 0, 1) : vec3(0, 1, 0));
    vec3 c = (p + U * (w * 0.5f) + V * (h * 0.5f)) * (1.0f / 16.0f);
    if ((q.b >> 29) & 1u) c.y -= 0.125f;  // a liquid's lowered top
    vec3 d = c - rel;
    key[i] = {dot(d, d), (uint32_t)i};
  }
  std::sort(key.begin(), key.end(), [](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) {
    return a.first > b.first || (a.first == b.first && a.second < b.second);
  });
  sorted.resize(n);
  bool same = true;
  for (size_t i = 0; i < n; i++) {
    sorted[i] = g.trans[key[i].second];
    same = same && key[i].second == i;
  }
  if (same) return;
  g.trans.swap(sorted);
  glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
  glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)(g.count[0] + g.count[1]) * sizeof(QuadInst)),
                  (GLsizeiptr)(n * sizeof(QuadInst)), g.trans.data());
}

void Renderer::renderTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd) {
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  std::vector<Vis> vis;
  auto consider = [&](ChunkGPU& g, bool world) {
    if (!g.count[2]) return;
    vec3 mn, mx;
    g.bounds(cam.pos, mn, mx);
    if (!cam.frustum.boxVisible(mn, mx)) return;
    if (world && occlusion && !occlusion->visible(g.pos)) return;
    if (world && chunkVisible && !chunkVisible(g.pos)) return;
    vis.push_back({&g, length((mn + mx) * 0.5f)});
  };
  for (auto& kv : chunks_) consider(kv.second, true);
  for (auto& kv : parts_) consider(kv.second, false);
  std::sort(vis.begin(), vis.end(), [](const Vis& a, const Vis& b) { return a.d > b.d; });
  // each chunk's own quads back to front too (nearest chunks first, a bounded amount of work each frame)
  int budget = 40000;
  for (size_t i = vis.size(); i-- > 0 && budget > 0;) {
    ChunkGPU& g = *vis[i].g;
    if (g.trans.size() < 2) continue;
    vec3 rel = g.toMesh(cam.pos);
    if (length(rel - g.sortedAt) < std::max(0.25f, vis[i].d * 0.02f)) continue;
    budget -= (int)g.trans.size();
    sortTranslucent(g, rel);
  }
  vec3 fogc = sky.skyHorizon;
  fogc = toneMapCpu(fogc * exposure);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  Prog& p = quadProg_;
  glUseProgram(p.id);
  const Anchored an = anchored(cam);
  setCamera(p, an);
  glUniform3f(p.uFogColor, fogc.x, fogc.y, fogc.z);
  glUniform1f(p.uFogStart, fogStart);
  glUniform1f(p.uFogEnd, fogEnd);
  glUniform1f(p.uFlatLight, 0);
  glUniform1f(p.uExposure, exposure);
  glUniform1f(p.uTime, (float)std::fmod(clock(), 3600.0));
  glUniform1i(p.uPass, 2);
  setDyn(p, cam.pos);
  setSky(p, sky);
  setVox(p, cam.pos);
  for (auto& v : vis) {
    setTurn(p, *v.g);
    vec3 off = v.g->origin - an.anchor;
    glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
    ivec3 ct = v.g->texel;
    glUniform3i(p.uChunkTexel, ct.x + OFS, ct.y + OFS, ct.z + OFS);
    setChunkLight(p, *v.g);
    bool det = v.g->lightSub > 1 && v.g->detailBase >= 0;
    glUniform1ui(p.uLightSub, det ? (unsigned)v.g->lightSub : 1u);
    glUniform1ui(p.uDetailBase, det ? (unsigned)v.g->detailBase : 0u);
    glUniform1ui(p.uGreedy, (unsigned)v.g->greedy);
    glBindVertexArray(v.g->vao[2]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, v.g->count[2]);
    stats.drawCalls++;
  }
  setTurn(p, ChunkGPU());
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
}

// ------------------------------------------------------------------ LOD tiles
bool Renderer::uploadLod(uint64_t key, const LodMesh& m, vec3 origin, float scale) {
  freeLod(key);  // (its page of light is given back, if it is left empty, only once the new tile has its place)
  LodGPU g;
  g.origin = origin;
  g.scale = scale;
  g.texel = ivec3(m.tile.x, m.tile.y, m.tile.z) * (LOD_N * 16);
  g.bmin = origin + m.bmin.f() * scale;
  g.bmax = origin + m.bmax.f() * scale;
  g.lightCount = (int)m.faces.size();
  g.quadCount = 0;
  for (const auto& q : m.quads) g.quadCount += (int)q.size();
  if (g.quadCount > LightAtlas::W * kLodQuadRows) return false;
  // its quads: one block in a page of the quad texture (a new page when none has room)
  for (size_t i = 0; i < lodQuadPages_.size() && g.quadBase < 0; i++) {
    g.quadBase = lodQuadPages_[i]->alloc(g.quadCount);
    if (g.quadBase >= 0) g.page = (int)i;
  }
  if (g.quadBase < 0) {
    if (lodQuadPages_.size() >= 16) return false;  // 128 MB of quads: enough for far more than any setting draws
    lodQuadPages_.push_back(std::make_unique<LightAtlas>());
    lodQuadPages_.back()->initQuads(kLodQuadRows);
    g.page = (int)lodQuadPages_.size() - 1;
    g.quadBase = lodQuadPages_.back()->alloc(g.quadCount);
  }
  // its light: one block in a page of the light texture (a new page when none has room, while more may be made)
  for (size_t i = 0; i < lodLight_.size() && g.lightBase < 0; i++) {
    g.lightBase = lodLight_[i]->alloc(g.lightCount);
    if (g.lightBase >= 0) g.lightPage = (int)i;
  }
  if (g.lightBase < 0 && (int)lodLight_.size() < lodLightMaxPages_) {
    addLodLightPage();
    g.lightPage = (int)lodLight_.size() - 1;
    g.lightBase = lodLight_.back()->alloc(g.lightCount);
  }
  if (g.lightBase < 0) {
    lodQuadPages_[(size_t)g.page]->free(g.quadBase, g.quadCount);
    dropEmptyLodLight();
    return false;
  }
  lodLight_[(size_t)g.lightPage]->uploadRG(g.lightBase, m.light.data(), g.lightCount);
  if ((int)m.color.size() == g.lightCount)
    uploadRows(lodColor_[(size_t)g.lightPage], LightAtlas::W, g.lightBase, m.color.data(), g.lightCount, GL_RED_INTEGER, GL_UNSIGNED_SHORT);
  std::vector<QuadInst> all;
  all.reserve((size_t)g.quadCount);
  uint32_t off = 0;
  for (int p = 0; p < LOD_PASSES; p++) {
    g.count[p] = (int)m.quads[p].size();
    all.insert(all.end(), m.quads[p].begin(), m.quads[p].end());
    for (int k = 0; k <= LOD_GROUPS; k++) g.group[p][k] = off + m.groupStart[p][k];
    if (p < 2) g.layers[p] = m.layers[p];
    off += (uint32_t)m.quads[p].size();
  }
  lodQuadPages_[(size_t)g.page]->uploadQuads(g.quadBase, all.data(), g.quadCount);
  lod_[key] = g;
  dropEmptyLodLight();
  return true;
}
void Renderer::updateLodLight(uint64_t key, const std::vector<uint16_t>& l) {
  auto it = lod_.find(key);
  if (it == lod_.end() || (int)l.size() != it->second.lightCount) return;
  lodLight_[(size_t)it->second.lightPage]->uploadRG(it->second.lightBase, l.data(), (int)l.size());
}
void Renderer::removeLod(uint64_t key) {
  if (freeLod(key)) dropEmptyLodLight();
}
bool Renderer::freeLod(uint64_t key) {
  auto it = lod_.find(key);
  if (it == lod_.end()) return false;
  LodGPU& g = it->second;
  if (g.page >= 0) lodQuadPages_[(size_t)g.page]->free(g.quadBase, g.quadCount);
  if (g.lightPage >= 0) lodLight_[(size_t)g.lightPage]->free(g.lightBase, g.lightCount);
  lod_.erase(it);
  return true;
}
void Renderer::dropEmptyLodLight() {
  // (a page's first row is never given out: one row in use is an empty page)
  while (lodLight_.size() > 1 && lodLight_.back()->usedRows() <= 1) {
    glDeleteTextures(1, &lodLight_.back()->tex);
    glDeleteTextures(1, &lodColor_.back());
    lodLight_.pop_back();
    lodColor_.pop_back();
  }
}
size_t Renderer::lodLightFree() const {
  size_t n = (size_t)std::max(0, lodLightMaxPages_ - (int)lodLight_.size()) * (size_t)(lodLightRows_ - 1) * LightAtlas::W;
  for (const auto& p : lodLight_) n += (size_t)p->freeTexels();
  return n;
}
size_t Renderer::lodLightBytes(bool used) const {
  size_t rows = 0;
  for (const auto& p : lodLight_) rows += (size_t)(used ? p->usedRows() : p->H);
  return rows * LightAtlas::W * kLodTexelBytes;
}

void Renderer::lodPass(Prog& p, const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, int pass) {
  vec3 fogc = sky.skyHorizon;
  fogc = toneMapCpu(fogc * exposure);
  glUseProgram(p.id);
  const Anchored an = anchored(cam);
  setCamera(p, an);
  glUniform1f(p.uSeaRel, seaTop - an.anchor.y);
  glUniform3f(p.uFogColor, fogc.x, fogc.y, fogc.z);
  glUniform1f(p.uFogStart, fogStart);
  glUniform1f(p.uFogEnd, fogEnd);
  glUniform1f(p.uFlatLight, 0);
  glUniform1f(p.uExposure, exposure);
  glUniform1f(p.uTime, (float)std::fmod(time_, 3600.0));
  glUniform1i(p.uPass, pass);
  glUniform1ui(p.uLightSub, 1u);
  glUniform1ui(p.uDetailBase, 0u);
  glUniform1ui(p.uDirBase, 0u);
  glUniform1i(p.uLodLight, 1);
  setSky(p, sky);
  vec3 f = cam.forward();
  glUniform3f(p.uCamFwd, f.x, f.y, f.z);
}

// one tile, one pass: the groups of quads that can show (visible eighth, facing the camera, seams only where
// another level is drawn next to them), merged into runs where they follow each other, up to 16 runs a draw.
// camY: the camera's height (of the faces up and down, only the layers that can face it are taken)
void Renderer::drawLodTile(Prog& p, GLint runsLoc, const LodDraw& d, int pass, const vec3& anchor, float camY) {
  const LodGPU& g = *d.g;
  if (!g.count[pass]) return;
  static const int kFaceOf[6] = {2, 0, 1, 4, 5, 3};  // face order -> DIRS face
  constexpr int kRuns = 16;  // (as kLodVS has them)
  GLuint runs[kRuns * 4];
  int nr = 0;
  uint32_t total = 0, runStart = 0, runEnd = 0;
  bool open = false;
  bool uniformsSet = false;
  auto flush = [&]() {
    if (!nr) return;
    if (!uniformsSet) {
      vec3 off = g.origin - anchor;
      glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
      glUniform3i(p.uChunkTexel, g.texel.x + OFS, g.texel.y + OFS, g.texel.z + OFS);
      glUniform1ui(p.uLightBase, (unsigned)g.lightBase);
      glUniform2f(p.uScale, 2.0f, g.scale);
      uniformsSet = true;
    }
    for (int k = nr; k < kRuns; k++) { runs[k * 4] = 0; runs[k * 4 + 1] = 0; runs[k * 4 + 2] = 0xffffffffu; runs[k * 4 + 3] = 0; }
    glUniform4uiv(runsLoc, kRuns, runs);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)total);
    stats.lodQuads += (int)total;
    stats.lodRuns += nr;
    stats.lodDraws++;
    stats.drawCalls++;
    nr = 0;
    total = 0;
  };
  auto closeRun = [&]() {
    if (!open) return;
    open = false;
    if (runEnd == runStart) return;
    if (nr == kRuns) flush();
    runs[nr * 4] = (GLuint)g.quadBase + runStart;
    runs[nr * 4 + 1] = total;
    total += runEnd - runStart;
    runs[nr * 4 + 2] = total;
    runs[nr * 4 + 3] = 0;
    nr++;
  };
  // the layer of the tile the camera is in (it may lie under or over the tile)
  const int camLayer = (int)std::floor((camY - g.origin.y) / g.scale);
  for (int k = 0; k < LOD_GROUPS; k++) {
    uint32_t a = g.group[pass][k], b = g.group[pass][k + 1];
    if (a == b) continue;  // empty: does not break a run
    const int oct = k & 7, seam = (k >> 3) & 1, f = kFaceOf[k >> 4];
    const bool want = ((d.octMask >> oct) & 1) && ((d.faces[oct] >> f) & 1) && (!seam || ((d.seams[oct] >> f) & 1));
    if (!want) { closeRun(); continue; }
    int t;
    if (pass < 2 && !lodWhole && LodLayers::index(k, t)) {
      // A top shows from above its plane, an underside from below. Tops: the layers up to the camera's own (its
      // top lies over the camera, but the sea's surface lies inside its cell). Undersides: the layers above it.
      const uint32_t n = g.layers[pass].upTo(t, camLayer - ((oct >> 1) & 1) * (LOD_N / 2), b - a);
      if (t < 16) b = a + n;
      else a += n;
      if (a == b) continue;  // (the run goes on only if the next group starts where it ended, which it does not)
    }
    if (open && runEnd == a) { runEnd = b; continue; }
    closeRun();
    open = true;
    runStart = a;
    runEnd = b;
  }
  closeRun();
  flush();
}

bool Renderer::lodClipped(const Camera& cam, const LodDraw& d) const {
  if (lodClipR <= 0 || d.g->scale < 4.0f) return false;  // (level 1 is hidden where the chunks are by its own masks)
  const vec3 mn = d.g->bmin, mx = d.g->bmax;
  if (mx.y <= lodClipY0 || mn.y >= lodClipY1) return false;
  float dx = std::max({0.0f, mn.x - cam.pos.x, cam.pos.x - mx.x}), dz = std::max({0.0f, mn.z - cam.pos.z, cam.pos.z - mx.z});
  return dx * dx + dz * dz < lodClipR * lodClipR;
}
void Renderer::setLodClip(Prog& p, const Camera& cam, bool on) {
  if (on) glUniform4f(p.uClip, lodClipR * lodClipR, lodClipY0 - cam.pos.y, lodClipY1 - cam.pos.y, 0.0f);
  else glUniform4f(p.uClip, -1.0f, 0.0f, 0.0f, 0.0f);
}

void Renderer::renderLod(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, const std::vector<LodDraw>& draws) {
  if (draws.empty()) return;
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
  glBindVertexArray(skyVao_);  // no attributes: the quads come from the quad texture
  const vec3 anchor = anchored(cam).anchor;
  // the flat quads without discard (early depth tests), except the few coarse tiles that reach in among the chunks;
  // then the quads the world shader draws (what glows: as a cutout pass, which draws opaque materials whole)
  for (int run = 0; run < 3; run++) {
    const int list = run == 2 ? LOD_MATERIAL : LOD_FLAT;
    Prog& p = run == 0 ? lodFlatProg_ : run == 1 ? lodFlatClipProg_ : lodProg_;
    bool begun = false;
    int page = -1, lightPage = -1;
    for (const LodDraw& d : draws) {
      if (!d.g->count[list]) continue;
      bool clip = lodClipped(cam, d);
      if (run < 2 && clip != (run == 1)) continue;
      if (!begun) { lodPass(p, cam, sky, fogStart, fogEnd, 1); begun = true; }
      if (run > 0) setLodClip(p, cam, clip);
      if (d.g->page != page) {
        page = d.g->page;
        glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, lodQuadPages_[(size_t)page]->tex);
      }
      if (d.g->lightPage != lightPage) {
        lightPage = d.g->lightPage;
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, lodLight_[(size_t)lightPage]->tex);
        if (run < 2) { glActiveTexture(GL_TEXTURE9); glBindTexture(GL_TEXTURE_2D, lodColor_[(size_t)lightPage]); }
      }
      drawLodTile(p, p.uRuns, d, list, anchor, cam.pos.y);
    }
    if (begun && run > 0) setLodClip(p, cam, false);
  }
  // Crossed cards, cut out (no early depth writes: after all that is opaque, so what it hides is not shaded), seen
  // from either side: every face direction may show
  {
    Prog& p = lodCardProg_;
    bool begun = false;
    int page = -1, lightPage = -1;
    for (const LodDraw& d0 : draws) {
      if (!d0.g->count[LOD_CARD]) continue;
      if (!begun) {
        lodPass(p, cam, sky, fogStart, fogEnd, 1);
        glDisable(GL_CULL_FACE);
        begun = true;
      }
      setLodClip(p, cam, lodClipped(cam, d0));
      if (d0.g->page != page) {
        page = d0.g->page;
        glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, lodQuadPages_[(size_t)page]->tex);
      }
      if (d0.g->lightPage != lightPage) {
        lightPage = d0.g->lightPage;
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, lodLight_[(size_t)lightPage]->tex);
        glActiveTexture(GL_TEXTURE9); glBindTexture(GL_TEXTURE_2D, lodColor_[(size_t)lightPage]);
      }
      LodDraw d = d0;
      for (int o = 0; o < 8; o++) d.faces[o] = d.faces[o] ? 63 : 0;
      drawLodTile(p, p.uRuns, d, LOD_CARD, anchor, cam.pos.y);
    }
    if (begun) {
      setLodClip(p, cam, false);
      glEnable(GL_CULL_FACE);
    }
  }
  stats.lodTiles += (int)draws.size();
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, light.tex); glActiveTexture(GL_TEXTURE0);
  lightBound_ = 0;
}

void Renderer::renderLodTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd, const std::vector<LodDraw>& draws,
                                    float zMin) {
  bool any = false;
  for (const LodDraw& d : draws) any |= d.g->count[2] > 0;
  if (!any) return;
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(skyVao_);
  Prog& p = lodProg_;
  lodPass(p, cam, sky, fogStart, fogEnd, 2);
  glUniform1f(p.uZMin, zMin);
  // The far range: the sea lies less than a voxel over its floor, and tens of kilometres away, seen from high up,
  // that is less than a step of the depth buffer: the water would win and lose against its own floor from pixel to
  // pixel. A few steps towards the camera keep it in front. (Nothing else gets behind it by that: in screen space
  // water lies over nothing but its floor, and where a coarse voxel is in front of it, that is nearer by more.)
  const bool farRange = zMin > 0;
  if (farRange) {
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, -8.0f);
  }
  const vec3 anchor = anchored(cam).anchor;
  int page = -1, lightPage = -1;
  for (auto it = draws.rbegin(); it != draws.rend(); ++it) {  // farthest first
    if (!it->g->count[2]) continue;
    if (it->g->page != page) {
      page = it->g->page;
      glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, lodQuadPages_[(size_t)page]->tex);
    }
    if (it->g->lightPage != lightPage) {
      lightPage = it->g->lightPage;
      glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, lodLight_[(size_t)lightPage]->tex);
    }
    // water and glass are seen from both sides: every face direction may show (of the eighths in view: the others
    // have none)
    LodDraw d = *it;
    for (int o = 0; o < 8; o++) d.faces[o] = d.faces[o] ? 63 : 0;
    setLodClip(p, cam, lodClipped(cam, d));
    drawLodTile(p, p.uRuns, d, 2, anchor, cam.pos.y);
  }
  setLodClip(p, cam, false);
  glUniform1f(p.uZMin, -1e30f);
  if (farRange) {
    glPolygonOffset(0.0f, 0.0f);
    glDisable(GL_POLYGON_OFFSET_FILL);
  }
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, light.tex); glActiveTexture(GL_TEXTURE0);
  lightBound_ = 0;
}

void Renderer::clearIconCache() {
  for (auto& kv : icons_) {
    IconMesh& m = kv.second;
    if (m.vbo) glDeleteBuffers(1, &m.vbo);
    if (m.triVbo) glDeleteBuffers(1, &m.triVbo);
    for (int i = 0; i < 3; i++) if (m.vao[i]) glDeleteVertexArrays(1, &m.vao[i]);
    if (m.triVao) glDeleteVertexArrays(1, &m.triVao);
  }
  icons_.clear();
  for (auto& kv : cellIcons_) freeIconMesh(kv.second);
  cellIcons_.clear();
  cellIconOrder_.clear();
}

void Renderer::beginIcons(int sw, int sh) { screenW_ = sw; screenH_ = sh; }

Renderer::IconMesh Renderer::buildIconMesh(const std::vector<uint32_t>& cells) {
  MeshData md;
  meshChunk(*reg, cells.data(), md);
  IconMesh m;
  {
    size_t nq = md.opaque.size() + md.cutout.size() + md.translucent.size();
    if (nq) {
      glGenBuffers(1, &m.vbo);
      glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nq * sizeof(QuadInst)), nullptr, GL_STATIC_DRAW);
      size_t off = 0;
      const std::vector<QuadInst>* lists[3] = {&md.opaque, &md.cutout, &md.translucent};
      for (int i = 0; i < 3; i++) {
        m.count[i] = (int)lists[i]->size();
        if (m.count[i]) {
          glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(off * sizeof(QuadInst)), (GLsizeiptr)(m.count[i] * sizeof(QuadInst)), lists[i]->data());
          glGenVertexArrays(1, &m.vao[i]);
          setupQuadVAO(m.vao[i], m.vbo, off * sizeof(QuadInst));
        }
        off += lists[i]->size();
      }
    }
    if (!md.tris.empty()) {
      glGenBuffers(1, &m.triVbo);
      glBindBuffer(GL_ARRAY_BUFFER, m.triVbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(md.tris.size() * sizeof(TriVert)), md.tris.data(), GL_STATIC_DRAW);
      glGenVertexArrays(1, &m.triVao);
      setupTriVAO(m.triVao, m.triVbo);
      m.nTris = (int)md.tris.size();
    }
  }
  return m;
}
void Renderer::freeIconMesh(IconMesh& m) {
  if (m.vbo) glDeleteBuffers(1, &m.vbo);
  if (m.triVbo) glDeleteBuffers(1, &m.triVbo);
  for (int i = 0; i < 3; i++) if (m.vao[i]) glDeleteVertexArrays(1, &m.vao[i]);
  if (m.triVao) glDeleteVertexArrays(1, &m.triVao);
  m = IconMesh();
}

// the mesh of a few cells around the middle of a chunk (the cell of a block's own at 16,16,16); kept for the last
// few blocks asked for (sliders make a new one every step)
Renderer::IconMesh& Renderer::cellsMesh(const CellList& list) {
  uint64_t key = 1469598103934665603ull;
  for (auto& c : list) {
    uint32_t v[4] = {(uint32_t)c.first.x, (uint32_t)c.first.y, (uint32_t)c.first.z, c.second};
    key = hash64(v, sizeof v, key);
  }
  auto it = cellIcons_.find(key);
  if (it != cellIcons_.end()) return it->second;
  while (cellIconOrder_.size() >= 32) {  // (tutorial pages show several pictures at once)
    auto old = cellIcons_.find(cellIconOrder_.front());
    if (old != cellIcons_.end()) { freeIconMesh(old->second); cellIcons_.erase(old); }
    cellIconOrder_.pop_front();
  }
  static std::vector<uint32_t> cells;
  cells.assign((size_t)PAD * PAD * PAD, 0);
  for (auto& c : list) {
    ivec3 p = c.first + ivec3(16, 16, 16);
    if (p.x < 0 || p.y < 0 || p.z < 0 || p.x >= CS || p.y >= CS || p.z >= CS) continue;
    cells[(size_t)pidx(p.x, p.y, p.z)] = c.second;
  }
  cellIconOrder_.push_back(key);
  return cellIcons_.emplace(key, buildIconMesh(cells)).first->second;
}

Renderer::IconView Renderer::fitIconView(const std::vector<vec3>& pts, float yaw, float pitch, float aspect, float margin) {
  IconView v;
  v.rot = mat4::rotateX(pitch) * mat4::rotateY(yaw);
  if (pts.empty()) return v;
  vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
  for (const vec3& p : pts) {
    vec3 q = v.view(p);
    lo = vec3(std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z));
    hi = vec3(std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z));
  }
  v.cx = (lo.x + hi.x) * 0.5f;
  v.cy = (lo.y + hi.y) * 0.5f;
  float hx = std::max(0.05f, (hi.x - lo.x) * 0.5f), hy = std::max(0.05f, (hi.y - lo.y) * 0.5f);
  aspect = std::max(aspect, 0.05f);
  v.eh = std::max(hy, hx / aspect) * margin;
  v.ew = v.eh * aspect;
  v.depth = std::max(std::fabs(lo.z), std::fabs(hi.z)) + 2.0f;
  return v;
}

void Renderer::drawCellsIcon(Draw2D& d2, Rect r, const CellList& list, const IconView& view, const std::vector<IconLines>& lines) {
  if (!reg) return;
  d2.flush();
  IconMesh& m = cellsMesh(list);
  vec2 o = d2.origin();
  int fbH = d2.height();
  int vx = (int)(r.x + o.x), vy = fbH - (int)(r.y + o.y + r.h), vw = (int)r.w, vh = (int)r.h;
  Rect sc = r, cl;
  if (d2.clip(cl)) {
    float x0 = std::max(sc.x, cl.x), y0 = std::max(sc.y, cl.y), x1 = std::min(sc.r(), cl.r()), y1 = std::min(sc.b(), cl.b());
    if (x1 <= x0 || y1 <= y0) return;
    sc = {x0, y0, x1 - x0, y1 - y0};
  }
  glViewport(vx, vy, vw, vh);
  glEnable(GL_SCISSOR_TEST);
  glScissor((int)(sc.x + o.x), fbH - (int)(sc.y + o.y + sc.h), (int)sc.w, (int)sc.h);
  glClear(GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  bindWorldCommon(0, Camera(), SkyState(), 0, 0);
  mat4 vp = view.viewProj();
  // lit from above, a little from the left and from in front, as the view has it: the top brightest, then the left,
  // the front and the right side (each face of a block seen square-on still reads as its own)
  vec3 lv = normalize(vec3(-0.3f, 0.8f, 0.5f)), ld;
  const mat4& R = view.rot;
  ld = vec3(R(0, 0) * lv.x + R(1, 0) * lv.y + R(2, 0) * lv.z, R(0, 1) * lv.x + R(1, 1) * lv.y + R(2, 1) * lv.z,
            R(0, 2) * lv.x + R(1, 2) * lv.y + R(2, 2) * lv.z);
  auto drawWith = [&](Prog& p, int pass) {
    glUseProgram(p.id);
    glUniformMatrix4fv(p.uViewProj, 1, GL_FALSE, vp.m);
    glUniform3f(p.uChunkOffset, -16, -16, -16);
    glUniform3f(p.uCamRel, 0, 0, 0);
    glUniform3i(p.uChunkTexel, OFS + 16 * kIconAt.x, OFS + 16 * kIconAt.y, OFS + 16 * kIconAt.z);
    glUniform1ui(p.uLightBase, 0);
    glUniform1ui(p.uDirBase, 0u);
    glUniform1ui(p.uLightSub, 1u);
    glUniform1f(p.uFlatLight, 1.05f);
    glUniform1f(p.uExposure, 1.0f);
    glUniform3f(p.uFlatDir, ld.x, ld.y, ld.z);
    glUniform3f(p.uFogColor, 0, 0, 0);
    glUniform1f(p.uFogStart, 1e6f);
    glUniform1f(p.uFogEnd, 2e6f);
    glUniform1f(p.uTime, (float)std::fmod(clock(), 3600.0));
    glUniform1i(p.uPass, pass);
    glUniform1f(p.uGhost, 0.0f);
  };
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  drawWith(quadProg_, 1);
  for (int i = 0; i < 2; i++)
    if (m.count[i]) { glBindVertexArray(m.vao[i]); glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, m.count[i]); }
  if (m.nTris) {
    drawWith(triProg_, 1);
    glBindVertexArray(m.triVao);
    glDrawArrays(GL_TRIANGLES, 0, m.nTris);
  }
  if (m.count[2]) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    drawWith(quadProg_, 2);
    glBindVertexArray(m.vao[2]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, m.count[2]);
  }
  glBindVertexArray(0);
  // lines over everything: the one-voxel frame and the facing arrow
  glDisable(GL_DEPTH_TEST);
  for (auto& L : lines) drawLinesVP(vp, L.pts, L.color);
  d2.restoreState();
}

void Renderer::drawGhost(const Camera& cam, const CellList& list, ivec3 at, float alpha, GhostLook look, bool motion) {
  if (!reg || list.empty() || alpha <= 0) return;
  const float t = motion ? (float)std::fmod(clock(), 3600.0) : 0.0f;
  IconMesh& m = cellsMesh(list);
  const Anchored an = anchored(cam);
  vec3 origin((float)(at.x - 16), (float)(at.y - 16), (float)(at.z - 16));
  bindWorldCommon(0, cam, SkyState(), 0, 0);
  vec3 off = origin - an.anchor;
  auto drawWith = [&](Prog& p, int pass) {
    glUseProgram(p.id);
    setCamera(p, an);
    glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
    glUniform3i(p.uChunkTexel, (at.x - 16) * 16 + OFS, (at.y - 16) * 16 + OFS, (at.z - 16) * 16 + OFS);
    glUniform1ui(p.uLightBase, 0);
    glUniform1ui(p.uDirBase, 0u);
    glUniform1ui(p.uLightSub, 1u);
    glUniform1f(p.uFlatLight, 1.1f);
    glUniform1f(p.uExposure, 1.0f);
    vec3 ld = normalize(vec3(0.35f, 0.9f, 0.55f));
    glUniform3f(p.uFlatDir, ld.x, ld.y, ld.z);
    glUniform3f(p.uFogColor, 0, 0, 0);
    glUniform1f(p.uFogStart, 1e6f);
    glUniform1f(p.uFogEnd, 2e6f);
    glUniform1f(p.uZMin, -1e30f);
    glUniform4f(p.uClip, 0, 0, 0, 0);
    glUniform1f(p.uTime, t);
    glUniform1i(p.uPass, pass);
    glUniform1f(p.uGhost, alpha);
    glUniform1i(p.uGhostKind, (int)look);
  };
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glEnable(GL_CULL_FACE);
  // (what will be broken lies on the blocks it shows: drawn a little nearer, so that it is not lost in them)
  if (look == GhostLook::Break) {
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -4.0f);
  }
  drawWith(ghostQuadProg_, 2);
  for (int i = 0; i < 3; i++)
    if (m.count[i]) { glBindVertexArray(m.vao[i]); glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, m.count[i]); }
  glDisable(GL_CULL_FACE);
  if (m.nTris) {
    drawWith(ghostTriProg_, 2);
    glBindVertexArray(m.triVao);
    glDrawArrays(GL_TRIANGLES, 0, m.nTris);
  }
  glDisable(GL_POLYGON_OFFSET_FILL);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
}

void Renderer::boxSegments(vec3 a, vec3 b, std::vector<vec3>& out) {
  vec3 c[8] = {{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z},
               {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}};
  static const int e[24] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
  for (int i : e) out.push_back(c[i]);
}

void Renderer::bracketSegments(vec3 a, vec3 b, std::vector<vec3>& out) {
  vec3 len = b - a;
  for (int i = 0; i < 8; i++) {
    vec3 p((i & 1) ? b.x : a.x, (i & 2) ? b.y : a.y, (i & 4) ? b.z : a.z);
    for (int k = 0; k < 3; k++) {
      float l = std::min(3.0f, len[k] * 0.25f);
      vec3 q = p;
      q[k] += (((i >> k) & 1) ? -l : l);
      out.push_back(p);
      out.push_back(q);
    }
  }
}

void Renderer::drawOutline(const Camera& cam, const std::vector<vec3>& seg, OutlineLook look, float px, float alpha, bool motion,
                           bool xray) {
  if (seg.size() < 2 || alpha <= 0 || !lineProg) return;
  // world units a pixel wide at a distance of 1 (fovDeg is the view's height)
  const float perPx = 2.0f * std::tan(cam.fovDeg * PI / 360.0f) / (float)std::max(1, cam.h);
  const float t = motion ? (float)std::fmod(clock(), 3600.0) : 0.0f;
  // the dashes: half a voxel on, a little less off, marching along each segment; longer on very long outlines
  // (no more than about 20000 strips)
  float total = 0;
  for (size_t i = 0; i + 1 < seg.size(); i += 2) total += length(seg[i + 1] - seg[i]);
  const float period = std::max(0.9f, total / 20000.0f), on = 0.55f;
  std::vector<vec3> pieces;  // (camera-relative, a pair a piece)
  pieces.reserve(seg.size());
  for (size_t i = 0; i + 1 < seg.size(); i += 2) {
    vec3 a = seg[i] - cam.pos, b = seg[i + 1] - cam.pos;
    if (look != OutlineLook::Dashed) {
      pieces.push_back(a);
      pieces.push_back(b);
      continue;
    }
    float l = length(b - a);
    if (l < 1e-5f) continue;
    vec3 d = (b - a) / l;
    float s0 = -std::fmod(t * 0.6f, period);  // (the pattern moves along: start a period before)
    for (float s = s0; s < l; s += period) {
      float x0 = std::max(0.0f, s), x1 = std::min(l, s + period * on);
      if (x1 > x0) {
        pieces.push_back(a + d * x0);
        pieces.push_back(a + d * x1);
      }
    }
  }
  auto strips = [&](float w, std::vector<vec3>& tri) {
    tri.clear();
    tri.reserve(pieces.size() * 3);
    for (size_t i = 0; i + 1 < pieces.size(); i += 2) {
      vec3 a = pieces[i], b = pieces[i + 1];
      float la = length(a), lb = length(b);
      if (la < 0.05f || lb < 0.05f) continue;
      // (pulled toward the eye a little, so that the faces it lies on do not cover it)
      a = a * (1.0f - (0.03f + 0.002f * la) / la);
      b = b * (1.0f - (0.03f + 0.002f * lb) / lb);
      vec3 side = cross(b - a, (a + b) * 0.5f);
      float sl = length(side);
      if (sl < 1e-7f) continue;
      side = side / sl;
      vec3 wa = side * (w * 0.5f * perPx * la), wb = side * (w * 0.5f * perPx * lb);
      vec3 p0 = a - wa, p1 = a + wa, p2 = b + wb, p3 = b - wb;
      tri.insert(tri.end(), {p0, p1, p2, p0, p2, p3});
    }
  };
  std::vector<vec3> tri;
  glUseProgram(lineProg);
  glUniformMatrix4fv(glGetUniformLocation(lineProg, "uViewProj"), 1, GL_FALSE, cam.viewProj.m);
  const GLint uColor = glGetUniformLocation(lineProg, "uColor");
  glBindVertexArray(lineVao_);
  glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_CULL_FACE);
  auto pass = [&](float w, float r, float g, float bl, float a, bool depth) {
    strips(w, tri);
    if (tri.empty()) return;
    glUniform4f(uColor, r, g, bl, a * alpha);
    if (depth) glEnable(GL_DEPTH_TEST);
    else glDisable(GL_DEPTH_TEST);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(tri.size() * sizeof(vec3)), tri.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)tri.size());
  };
  const float halo = std::max(1.0f, px * 0.6f);
  const float main = look == OutlineLook::Double ? px * 2.4f : px;
  if (xray) pass(main, 1, 1, 1, 0.22f, false);  // (seen through what is in front, faintly)
  glDepthMask(GL_FALSE);
  pass(main + 2 * halo, 0.05f, 0.05f, 0.06f, 0.55f, true);  // a dark edge, so it shows on light ground too
  pass(main, 1, 1, 1, 0.95f, true);
  if (look == OutlineLook::Double) pass(px * 0.8f, 0.05f, 0.05f, 0.06f, 0.9f, true);  // (white, dark, white)
  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glBindVertexArray(0);
}

void Renderer::drawStateIcon(Draw2D& d2, Rect r, uint32_t state, float angle, float pitch, bool flat) {
  if (!state || !reg) return;
  d2.flush();
  auto it = icons_.find(state);
  if (it == icons_.end()) {
    static std::vector<uint32_t> cells;
    cells.assign((size_t)PAD * PAD * PAD, 0);
    cells[(size_t)pidx(0, 0, 0)] = state;
    it = icons_.emplace(state, buildIconMesh(cells)).first;
  }
  IconMesh& m = it->second;
  vec2 o = d2.origin();  // 2D coordinates are relative to the safe area
  int fbH = d2.height();
  int vx = (int)(r.x + o.x), vy = fbH - (int)(r.y + o.y + r.h), vw = (int)r.w, vh = (int)r.h;
  Rect sc = r, cl;
  if (d2.clip(cl)) {
    float x0 = std::max(sc.x, cl.x), y0 = std::max(sc.y, cl.y), x1 = std::min(sc.r(), cl.r()), y1 = std::min(sc.b(), cl.b());
    if (x1 <= x0 || y1 <= y0) return;
    sc = {x0, y0, x1 - x0, y1 - y0};
  }
  glViewport(vx, vy, vw, vh);
  glEnable(GL_SCISSOR_TEST);
  glScissor((int)(sc.x + o.x), fbH - (int)(sc.y + o.y + sc.h), (int)sc.w, (int)sc.h);
  glClear(GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  bindWorldCommon(0, Camera(), SkyState(), 0, 0);
  mat4 vp;
  if (flat) vp = mat4::ortho(-0.5f, 0.5f, -0.5f, 0.5f, -2, 2) * mat4::translate(vec3(-0.5f, -0.5f, -1.0f));
  else vp = mat4::ortho(-0.9f, 0.9f, -0.9f, 0.9f, -4, 4) * mat4::rotateX(pitch) * mat4::rotateY(angle) * mat4::translate(vec3(-0.5f, -0.5f, -0.5f));
  auto drawWith = [&](Prog& p, int pass) {
    glUseProgram(p.id);
    glUniformMatrix4fv(p.uViewProj, 1, GL_FALSE, vp.m);
    glUniform3f(p.uChunkOffset, 0, 0, 0);
    glUniform3f(p.uCamRel, 0, 0, 0);
    glUniform3i(p.uChunkTexel, OFS + 16 * kIconAt.x, OFS + 16 * kIconAt.y, OFS + 16 * kIconAt.z);
    glUniform1ui(p.uLightBase, 0);
    glUniform1ui(p.uDirBase, 0u);
    glUniform1ui(p.uLightSub, 1u);
    glUniform1f(p.uFlatLight, 1.15f);
    glUniform1f(p.uExposure, 1.0f);
    glUniform3f(p.uFlatDir, 0.4f, 0.9f, 0.6f);
    glUniform3f(p.uFogColor, 0, 0, 0);
    glUniform1f(p.uFogStart, 1e6f);
    glUniform1f(p.uFogEnd, 2e6f);
    glUniform1f(p.uTime, (float)std::fmod(clock(), 3600.0));
    glUniform1i(p.uPass, pass);
    glUniform1f(p.uGhost, 0.0f);
  };
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  drawWith(quadProg_, 1);
  for (int i = 0; i < 2; i++)
    if (m.count[i]) { glBindVertexArray(m.vao[i]); glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, m.count[i]); }
  if (m.nTris) {
    drawWith(triProg_, 1);
    glBindVertexArray(m.triVao);
    glDrawArrays(GL_TRIANGLES, 0, m.nTris);
  }
  if (m.count[2]) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    drawWith(quadProg_, 2);
    glBindVertexArray(m.vao[2]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, m.count[2]);
  }
  glBindVertexArray(0);
  glDisable(GL_DEPTH_TEST);
  d2.restoreState();
}

void Renderer::drawLinesVP(const mat4& vp, const std::vector<vec3>& pts, Color c) {
  if (pts.empty()) return;
  glUseProgram(lineProg);
  glUniformMatrix4fv(glGetUniformLocation(lineProg, "uViewProj"), 1, GL_FALSE, vp.m);
  glUniform4f(glGetUniformLocation(lineProg, "uColor"), c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f);
  glBindVertexArray(lineVao_);
  glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(pts.size() * sizeof(vec3)), pts.data(), GL_STREAM_DRAW);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDrawArrays(GL_LINES, 0, (GLsizei)pts.size());
  glDisable(GL_BLEND);
  glBindVertexArray(0);
}

void Renderer::drawLines(const Camera& cam, const std::vector<vec3>& pts, Color c, bool xray) {
  if (pts.empty()) return;
  std::vector<vec3> rel(pts.size());
  for (size_t i = 0; i < pts.size(); i++) rel[i] = pts[i] - cam.pos;
  glUseProgram(lineProg);
  glUniformMatrix4fv(glGetUniformLocation(lineProg, "uViewProj"), 1, GL_FALSE, cam.viewProj.m);
  glUniform4f(glGetUniformLocation(lineProg, "uColor"), c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f);
  glBindVertexArray(lineVao_);
  glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(rel.size() * sizeof(vec3)), rel.data(), GL_STREAM_DRAW);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  if (xray) glDisable(GL_DEPTH_TEST);
  else glEnable(GL_DEPTH_TEST);
  glDrawArrays(GL_LINES, 0, (GLsizei)rel.size());
  if (xray) glEnable(GL_DEPTH_TEST);
  glBindVertexArray(0);
}

void Renderer::drawParticleSet(GLuint vao, GLint first, GLsizei verts, const std::vector<ParticleInst>& v) {
  if (v.empty()) return;
  glBindBuffer(GL_ARRAY_BUFFER, partInstVbo_);
  size_t bytes = v.size() * sizeof(ParticleInst);
  if (bytes > partInstCap_) {
    partInstCap_ = std::max(bytes, partInstCap_ * 2);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)partInstCap_, nullptr, GL_STREAM_DRAW);
  } else {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)partInstCap_, nullptr, GL_STREAM_DRAW);  // (orphaned: no stall)
  }
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, v.data());
  glBindVertexArray(vao);
  glDrawArraysInstanced(vao == partCubeVao_ ? GL_TRIANGLES : GL_TRIANGLE_STRIP, first, verts, (GLsizei)v.size());
  stats.drawCalls++;
}

void Renderer::drawParticles(const Camera& cam, const SkyState& sky, const std::vector<ParticleInst>& cubes,
                             const std::vector<ParticleInst>& blended, const std::vector<ParticleInst>& added) {
  if (!partProg_ || (cubes.empty() && blended.empty() && added.empty())) return;
  glUseProgram(partProg_);
  glUniformMatrix4fv(glGetUniformLocation(partProg_, "uViewProj"), 1, GL_FALSE, cam.viewProj.m);
  vec3 fwd = cam.forward();
  vec3 right = normalize(cross(fwd, vec3(0, 1, 0)));
  if (length(right) < 0.5f) right = vec3(std::cos(cam.yaw), 0, std::sin(cam.yaw));
  vec3 up = cross(right, fwd);
  glUniform3f(glGetUniformLocation(partProg_, "uRight"), right.x, right.y, right.z);
  glUniform3f(glGetUniformLocation(partProg_, "uUp"), up.x, up.y, up.z);
  vec3 fog = toneMapCpu(sky.skyHorizon * exposure);
  glUniform3f(glGetUniformLocation(partProg_, "uFog"), fog.x, fog.y, fog.z);
  glUniform1f(glGetUniformLocation(partProg_, "uFogEnd"), cam.zfar);
  glUniform1f(glGetUniformLocation(partProg_, "uExposure"), exposure);
  GLint uCube = glGetUniformLocation(partProg_, "uCube"), uAdd = glGetUniformLocation(partProg_, "uAdd");
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  // debris: solid
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glUniform1i(uCube, 1);
  glUniform1i(uAdd, 0);
  drawParticleSet(partCubeVao_, 0, 36, cubes);
  // smoke and dust over it, then fire and sparks adding their light (neither writes depth)
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glUniform1i(uCube, 0);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  drawParticleSet(partQuadVao_, 36, 4, blended);
  glUniform1i(uAdd, 1);
  glBlendFunc(GL_ONE, GL_ONE);
  drawParticleSet(partQuadVao_, 36, 4, added);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glBindVertexArray(0);
}

void Renderer::drawSolid(const Camera& cam, const SkyState& sky, const std::vector<SolidVert>& tris) {
  if (tris.empty() || !solidProg_) return;
  std::vector<SolidVert> rel(tris);
  for (auto& v : rel) v.p = v.p - cam.pos;
  glUseProgram(solidProg_);
  glUniformMatrix4fv(glGetUniformLocation(solidProg_, "uViewProj"), 1, GL_FALSE, cam.viewProj.m);
  glUniform3f(glGetUniformLocation(solidProg_, "uSunDir"), sky.sunDir.x, sky.sunDir.y, sky.sunDir.z);
  vec3 sun = sky.sunColor * (sky.sunDir.y > 0 ? 1.0f : 0.0f);
  glUniform3f(glGetUniformLocation(solidProg_, "uSun"), sun.x, sun.y, sun.z);
  glUniform3f(glGetUniformLocation(solidProg_, "uAmbient"), sky.ambient.x, sky.ambient.y, sky.ambient.z);
  vec3 fog = toneMapCpu(sky.skyHorizon * exposure);
  glUniform3f(glGetUniformLocation(solidProg_, "uFog"), fog.x, fog.y, fog.z);
  glUniform1f(glGetUniformLocation(solidProg_, "uFogEnd"), cam.zfar);
  glUniform1f(glGetUniformLocation(solidProg_, "uExposure"), exposure);
  glBindVertexArray(solidVao_);
  glBindBuffer(GL_ARRAY_BUFFER, solidVbo_);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(rel.size() * sizeof(SolidVert)), rel.data(), GL_STREAM_DRAW);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glDrawArrays(GL_TRIANGLES, 0, (GLsizei)rel.size());
  glBindVertexArray(0);
}
