#include "gfx/renderer.h"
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
void SkyState::compute(float t) {
  time = t;
  float a = (t - 0.25f) * 2 * PI;
  sunDir = normalize(vec3(std::cos(a), std::sin(a), 0.35f));
  float e = sunDir.y;
  daylight = smoothstepf(-0.12f, 0.25f, e);
  float sunset = smoothstepf(0.35f, 0.0f, std::fabs(e)) * smoothstepf(-0.2f, 0.0f, e);
  vec3 dayZ(0.28f, 0.50f, 0.92f), dayH(0.68f, 0.80f, 0.97f);
  vec3 nightZ(0.01f, 0.012f, 0.035f), nightH(0.03f, 0.04f, 0.08f);
  skyZenith = lerp(nightZ, dayZ, daylight);
  skyHorizon = lerp(lerp(nightH, dayH, daylight), vec3(0.95f, 0.55f, 0.3f), sunset * 0.7f);
  sunColor = lerp(vec3(1.0f, 0.55f, 0.3f), vec3(1.0f, 0.97f, 0.9f), smoothstepf(0.0f, 0.4f, e)) * (2.6f * daylight);
  // moonlight when the sun is down
  if (e < 0) { sunDir = normalize(vec3(-sunDir.x, -sunDir.y, sunDir.z)); sunColor = vec3(0.12f, 0.15f, 0.25f) * smoothstepf(0.0f, 0.2f, -e); }
  ambient = lerp(vec3(0.03f, 0.035f, 0.06f), vec3(0.42f, 0.5f, 0.65f), daylight);
}
vec3 SkyState::skyColor(vec3 dir) const {
  float h = clampf(dir.y, 0, 1);
  return lerp(skyHorizon, skyZenith, std::sqrt(h));
}

// ------------------------------------------------------------------ light atlas
void LightAtlas::init(int rows) {
  H = rows;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  std::vector<uint32_t> init((size_t)W * H, 0xff606060u);
  init[0] = 0xff808080u;  // texel 0: light 1.0 (sqrt-encoded 0.5)
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, init.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  free_.clear();
  free_[1] = H - 1;
  used_ = 1;
}
int LightAtlas::alloc(int texels) {
  int rows = std::max(1, (texels + W - 1) / W);
  for (auto it = free_.begin(); it != free_.end(); ++it) {
    if (it->second >= rows) {
      int start = it->first, len = it->second;
      free_.erase(it);
      if (len > rows) free_[start + rows] = len - rows;
      used_ += rows;
      return start * W;
    }
  }
  return -1;
}
void LightAtlas::free(int base, int texels) {
  if (base < 0) return;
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
void LightAtlas::upload(int base, const uint32_t* data, int count) {
  if (base < 0 || count <= 0) return;
  glBindTexture(GL_TEXTURE_2D, tex);
  int row = base / W, col = base % W;
  if (col) {  // ranges of a block start anywhere in a row
    int c = std::min(count, W - col);
    glTexSubImage2D(GL_TEXTURE_2D, 0, col, row, c, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
    data += c;
    count -= c;
    row++;
    if (count <= 0) return;
  }
  int full = count / W, rem = count % W;
  if (full > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, W, full, GL_RGBA, GL_UNSIGNED_BYTE, data);
  if (rem > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row + full, rem, 1, GL_RGBA, GL_UNSIGNED_BYTE, data + (size_t)full * W);
}

// ------------------------------------------------------------------ renderer
static const char* kSkyVS = R"(
out vec2 vNdc;
void main(){
  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
  vNdc = p; gl_Position = vec4(p, 0.9999, 1.0);
}
)";
static const char* kSkyFS = R"(
in vec2 vNdc;
uniform mat4 uInvViewProj;
uniform vec3 uZenith; uniform vec3 uHorizon; uniform vec3 uSunDir; uniform float uDaylight; uniform float uTime;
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
  // pixelated sun / moon disc
  if (sunAmt > 0.9985) col = uDaylight > 0.05 ? vec3(1.0, 0.95, 0.8) * 1.6 : vec3(0.85, 0.88, 0.95);
  col += vec3(1.0, 0.7, 0.4) * pow(max(0.0, sunAmt), 64.0) * 0.4 * uDaylight;
  if (uDaylight < 0.6 && d.y > 0.0) {
    vec3 q = floor(d * 300.0);
    uint hh = hsh(uint(q.x + 512.0) * 73856093u ^ uint(q.y + 512.0) * 19349663u ^ uint(q.z + 512.0) * 83492791u);
    if ((hh & 1023u) < 2u) col += vec3(0.8) * (1.0 - uDaylight / 0.6);
  }
  oColor = vec4(sqrt(clamp(col, 0.0, 1.0)), 1.0);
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

void Renderer::loadProg(Prog& p, GLuint id) {
  p.id = id;
  p.uViewProj = glGetUniformLocation(id, "uViewProj");
  p.uChunkOffset = glGetUniformLocation(id, "uChunkOffset");
  p.uChunkTexel = glGetUniformLocation(id, "uChunkTexel");
  p.uLightBase = glGetUniformLocation(id, "uLightBase");
  p.uLightSub = glGetUniformLocation(id, "uLightSub");
  p.uDetailBase = glGetUniformLocation(id, "uDetailBase");
  p.uFogColor = glGetUniformLocation(id, "uFogColor");
  p.uFogStart = glGetUniformLocation(id, "uFogStart");
  p.uFogEnd = glGetUniformLocation(id, "uFogEnd");
  p.uPass = glGetUniformLocation(id, "uPass");
  p.uFlatLight = glGetUniformLocation(id, "uFlatLight");
  p.uFlatDir = glGetUniformLocation(id, "uFlatDir");
  p.uTime = glGetUniformLocation(id, "uTime");
  p.uCamWorld = glGetUniformLocation(id, "uCamWorld");
  glUseProgram(id);
  glUniform1i(glGetUniformLocation(id, "uTexDef"), 0);
  glUniform1i(glGetUniformLocation(id, "uMat"), 1);
  glUniform1i(glGetUniformLocation(id, "uLight"), 2);
  glUniform1i(glGetUniformLocation(id, "uImages"), 3);
  glUniform1i(glGetUniformLocation(id, "uNoise"), 4);
}

bool Renderer::init() {
  std::string fs = worldFS(), fso = worldFS(true);
  GLuint q = glCompileProgram("world_quads", worldQuadVS().c_str(), fs.c_str());
  GLuint o = glCompileProgram("world_opaque", worldQuadVS().c_str(), fso.c_str());
  GLuint t = glCompileProgram("world_tris", worldTriVS().c_str(), fs.c_str());
  skyProg_ = glCompileProgram("sky", kSkyVS, kSkyFS);
  lineProg = glCompileProgram("lines", kLineVS, kLineFS);
  if (!q || !o || !t || !skyProg_ || !lineProg) return false;
  loadProg(quadProg_, q);
  loadProg(opaqueProg_, o);
  loadProg(triProg_, t);
  glGenVertexArrays(1, &skyVao_);
  glGenVertexArrays(1, &lineVao_);
  glGenBuffers(1, &lineVbo_);
  glBindVertexArray(lineVao_);
  glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void*)0);
  glBindVertexArray(0);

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
    // light atlas: 1024 wide, as tall as the GPU allows up to 4096 rows (16 MB): finer per-face light
    // ("light detail") is budgeted inside it, nearest chunks first
    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    light.init(std::max(2048, std::min(4096, (int)maxTex)));
  }
  return true;
}

bool Renderer::recompileWorld() {
  std::string fs = worldFS(), fso = worldFS(true);
  GLuint q = glCompileProgram("world_quads", worldQuadVS().c_str(), fs.c_str());
  GLuint o = glCompileProgram("world_opaque", worldQuadVS().c_str(), fso.c_str());
  GLuint t = glCompileProgram("world_tris", worldTriVS().c_str(), fs.c_str());
  if (!q || !o || !t) {
    if (q) glDeleteProgram(q);
    if (o) glDeleteProgram(o);
    if (t) glDeleteProgram(t);
    return false;
  }
  if (quadProg_.id) glDeleteProgram(quadProg_.id);
  if (opaqueProg_.id) glDeleteProgram(opaqueProg_.id);
  if (triProg_.id) glDeleteProgram(triProg_.id);
  loadProg(quadProg_, q);
  loadProg(opaqueProg_, o);
  loadProg(triProg_, t);
  clearIconCache();
  return true;
}

void Renderer::uploadTexDefs(const Registry& r) {
  reg = &r;
  int n = std::max(64, r.textureCount());
  std::vector<uint8_t> data((size_t)n * 8 * 4, 0);
  for (int i = 0; i < r.textureCount(); i++) {
    const TextureDef& t = r.tex(i);
    uint8_t* p = &data[(size_t)i * 32];
    p[0] = t.pattern; p[1] = (uint8_t)t.alpha; p[2] = (uint8_t)t.anim; p[3] = (uint8_t)std::max(0, t.imageLayer);
    memcpy(p + 4, t.params, 4);
    memcpy(p + 8, t.colors, 16);
    // glow (0..16): the face shows its own colours this many times brighter than lit
    p[24] = p[25] = p[26] = (uint8_t)std::clamp((int)std::lround(t.glow / 16.0f * 255.0f), 0, 255);
  }
  glBindTexture(GL_TEXTURE_2D, texDef_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, n, 0, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  // mod images (16x16 RGBA layers)
  glBindTexture(GL_TEXTURE_2D_ARRAY, images_);
  if (!r.images.empty()) {
    std::vector<uint32_t> px;
    for (auto& im : r.images) px.insert(px.end(), im.begin(), im.end());
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 16, 16, (GLsizei)r.images.size(), 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  }
  matUploaded_ = 0;
  matRows_ = 0;
  clearIconCache();
}

// The average colour of every texture as the world shader draws it: the colour of its light when it glows
// and of the light it passes on. Drawn once (one pixel per texel, 32 textures per pass) and read back; kept in
// a file under a hash of everything the pattern library reads, so later starts skip it.
void Renderer::measureTextures(Registry& r, const std::string& cachePath) {
  int n = r.textureCount();
  if (n == 0) return;
  std::string fs = measureFS();
  uint64_t key = hash64(fs.data(), fs.size(), 0x7472766fu + 1);
  for (int i = 0; i < n; i++) {
    const TextureDef& t = r.tex(i);
    uint8_t h[24] = {t.pattern, (uint8_t)t.alpha, (uint8_t)t.anim, (uint8_t)std::max(0, t.imageLayer)};
    memcpy(h + 4, t.params, 4);
    memcpy(h + 8, t.colors, 16);
    key = hash64(h, sizeof h, key);
  }
  for (auto& im : r.images) key = hash64(im.data(), im.size() * 4, key);
  std::vector<vec3> means((size_t)n);
  std::vector<uint8_t> file;
  if (!cachePath.empty() && readFile(cachePath, file) && file.size() == 12 + (size_t)n * 12) {
    uint64_t k;
    uint32_t cnt;
    memcpy(&k, file.data(), 8);
    memcpy(&cnt, file.data() + 8, 4);
    if (k == key && (int)cnt == n) {
      memcpy(means.data(), file.data() + 12, (size_t)n * 12);
      for (int i = 0; i < n; i++) r.setAlbedo(i, means[(size_t)i]);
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
    GLint uTex0 = glGetUniformLocation(prog, "uTex0");
    bindWorldCommon(prog, Camera(), SkyState(), 0, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(skyVao_);
    std::vector<uint8_t> px((size_t)W * H * 4);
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
        }
        means[(size_t)(t0 + k)] = total;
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
  for (int i = 0; i < n; i++) r.setAlbedo(i, means[(size_t)i]);
  if (!cachePath.empty()) {
    file.assign(12 + (size_t)n * 12, 0);
    uint32_t cnt = (uint32_t)n;
    memcpy(file.data(), &key, 8);
    memcpy(file.data() + 8, &cnt, 4);
    memcpy(file.data() + 12, means.data(), (size_t)n * 12);
    writeFile(cachePath, file.data(), file.size());
  }
}

void Renderer::syncMaterials(const Registry& r) {
  uint32_t n = r.materialCount();
  if (n == matUploaded_) return;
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
      buf[i * 4 + 0] = (uint32_t)m.texA | ((uint32_t)m.texB << 16);
      buf[i * 4 + 1] = (uint32_t)m.mix | ((uint32_t)m.p[0] << 8) | ((uint32_t)m.p[1] << 16) | ((uint32_t)m.p[2] << 24);
      buf[i * 4 + 2] = m.p[3];
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)row, 1024, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, buf.data());
  }
  matUploaded_ = n;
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
  if (!md.tris.empty()) {
    glGenBuffers(1, &g.triVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g.triVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(md.tris.size() * sizeof(TriVert)), md.tris.data(), GL_STATIC_DRAW);
    glGenVertexArrays(1, &g.triVao);
    setupTriVAO(g.triVao, g.triVbo);
    g.nTris = (int)md.tris.size();
  }
  g.lightCount = (int)md.faces.size();
  g.lightBase = light.alloc(g.lightCount);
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
void Renderer::setPartOrigin(uint64_t key, vec3 origin) {
  auto it = parts_.find(key);
  if (it != parts_.end()) it->second.origin = origin;
}

void Renderer::bindWorldCommon(GLuint, const Camera&, const SkyState&, float, float) {
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texDef_);
  glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, matTex_);
  glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, light.tex);
  glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D_ARRAY, images_);
  glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_3D, noise_);
  glActiveTexture(GL_TEXTURE0);
}

void Renderer::renderSky(const Camera& cam, const SkyState& sky) {
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glUseProgram(skyProg_);
  mat4 inv = cam.viewProj.inverse();
  glUniformMatrix4fv(glGetUniformLocation(skyProg_, "uInvViewProj"), 1, GL_FALSE, inv.m);
  glUniform3f(glGetUniformLocation(skyProg_, "uZenith"), sky.skyZenith.x, sky.skyZenith.y, sky.skyZenith.z);
  glUniform3f(glGetUniformLocation(skyProg_, "uHorizon"), sky.skyHorizon.x, sky.skyHorizon.y, sky.skyHorizon.z);
  vec3 sd = sky.daylight > 0.05f ? sky.sunDir : sky.sunDir;
  glUniform3f(glGetUniformLocation(skyProg_, "uSunDir"), sd.x, sd.y, sd.z);
  glUniform1f(glGetUniformLocation(skyProg_, "uDaylight"), sky.daylight);
  glBindVertexArray(skyVao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
}

namespace {
struct Vis { ChunkGPU* g; float d; };
}

void Renderer::render(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd) {
  time_ = nowSeconds();
  stats = RenderStats();
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(GL_CCW);
  vec3 fogc = sky.skyHorizon;
  fogc = vec3(std::sqrt(clampf(fogc.x, 0, 1)), std::sqrt(clampf(fogc.y, 0, 1)), std::sqrt(clampf(fogc.z, 0, 1)));

  std::vector<Vis> vis;
  vis.reserve(chunks_.size() + parts_.size());
  auto consider = [&](ChunkGPU& g, bool world) {
    vec3 mn = g.origin - cam.pos;
    vec3 mx = mn + vec3(CS, CS, CS);
    if (!cam.frustum.boxVisible(mn, mx)) return;
    vec3 c = mn + vec3(CS / 2, CS / 2, CS / 2);
    float d = length(c);
    if (d > fogEnd + CS) return;
    if (world && occlusion && !occlusion->visible(g.pos)) {  // behind solid ground
      stats.occluded++;
      return;
    }
    vis.push_back({&g, d});
  };
  for (auto& kv : chunks_) consider(kv.second, true);
  for (auto& kv : parts_) consider(kv.second, false);
  std::sort(vis.begin(), vis.end(), [](const Vis& a, const Vis& b) { return a.d < b.d; });
  float t = (float)std::fmod(time_, 3600.0);

  auto setCommon = [&](Prog& p) {
    glUseProgram(p.id);
    glUniformMatrix4fv(p.uViewProj, 1, GL_FALSE, cam.viewProj.m);
    glUniform3f(p.uFogColor, fogc.x, fogc.y, fogc.z);
    glUniform1f(p.uFogStart, fogStart);
    glUniform1f(p.uFogEnd, fogEnd);
    glUniform1f(p.uFlatLight, 0);
    glUniform1f(p.uTime, t);
  };
  auto setChunk2 = [&](Prog& p, ChunkGPU* g) {
    vec3 off = g->origin - cam.pos;
    glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
    ivec3 ct = g->texel;
    glUniform3i(p.uChunkTexel, ct.x + OFS, ct.y + OFS, ct.z + OFS);
    glUniform1ui(p.uLightBase, g->lightBase < 0 ? 0u : (unsigned)g->lightBase);
    bool det = g->lightSub > 1 && g->detailBase >= 0;
    glUniform1ui(p.uLightSub, det ? (unsigned)g->lightSub : 1u);
    glUniform1ui(p.uDetailBase, det ? (unsigned)g->detailBase : 0u);
  };

  // opaque quads, nearest first, with a program that never discards: hidden pixels are rejected before shading
  setCommon(opaqueProg_);
  glUniform1i(opaqueProg_.uPass, 0);
  for (auto& v : vis) {
    if (!v.g->count[0]) continue;
    setChunk2(opaqueProg_, v.g);
    glBindVertexArray(v.g->vao[0]);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, v.g->count[0]);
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
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, v.g->count[1]);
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
  stats.chunksDrawn = (int)vis.size();
}

void Renderer::renderTranslucent(const Camera& cam, const SkyState& sky, float fogStart, float fogEnd) {
  bindWorldCommon(0, cam, sky, fogStart, fogEnd);
  std::vector<Vis> vis;
  auto consider = [&](ChunkGPU& g, bool world) {
    if (!g.count[2]) return;
    vec3 mn = g.origin - cam.pos;
    vec3 mx = mn + vec3(CS, CS, CS);
    if (!cam.frustum.boxVisible(mn, mx)) return;
    if (world && occlusion && !occlusion->visible(g.pos)) return;
    vis.push_back({&g, length(mn + vec3(CS / 2, CS / 2, CS / 2))});
  };
  for (auto& kv : chunks_) consider(kv.second, true);
  for (auto& kv : parts_) consider(kv.second, false);
  std::sort(vis.begin(), vis.end(), [](const Vis& a, const Vis& b) { return a.d > b.d; });
  vec3 fogc = sky.skyHorizon;
  fogc = vec3(std::sqrt(clampf(fogc.x, 0, 1)), std::sqrt(clampf(fogc.y, 0, 1)), std::sqrt(clampf(fogc.z, 0, 1)));
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  Prog& p = quadProg_;
  glUseProgram(p.id);
  glUniformMatrix4fv(p.uViewProj, 1, GL_FALSE, cam.viewProj.m);
  glUniform3f(p.uFogColor, fogc.x, fogc.y, fogc.z);
  glUniform1f(p.uFogStart, fogStart);
  glUniform1f(p.uFogEnd, fogEnd);
  glUniform1f(p.uFlatLight, 0);
  glUniform1f(p.uTime, (float)std::fmod(nowSeconds(), 3600.0));
  glUniform1i(p.uPass, 2);
  for (auto& v : vis) {
    vec3 off = v.g->origin - cam.pos;
    glUniform3f(p.uChunkOffset, off.x, off.y, off.z);
    ivec3 ct = v.g->texel;
    glUniform3i(p.uChunkTexel, ct.x + OFS, ct.y + OFS, ct.z + OFS);
    glUniform1ui(p.uLightBase, v.g->lightBase < 0 ? 0u : (unsigned)v.g->lightBase);
    bool det = v.g->lightSub > 1 && v.g->detailBase >= 0;
    glUniform1ui(p.uLightSub, det ? (unsigned)v.g->lightSub : 1u);
    glUniform1ui(p.uDetailBase, det ? (unsigned)v.g->detailBase : 0u);
    glBindVertexArray(v.g->vao[2]);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, v.g->count[2]);
    stats.drawCalls++;
  }
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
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
}

void Renderer::beginIcons(int sw, int sh) { screenW_ = sw; screenH_ = sh; }

void Renderer::drawStateIcon(Draw2D& d2, Rect r, uint32_t state, float angle, float pitch, bool flat) {
  if (!state || !reg) return;
  d2.flush();
  auto it = icons_.find(state);
  if (it == icons_.end()) {
    static std::vector<uint32_t> cells;
    cells.assign((size_t)PAD * PAD * PAD, 0);
    cells[(size_t)pidx(0, 0, 0)] = state;
    MeshData md;
    meshChunk(*reg, cells.data(), md);
    IconMesh m;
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
    it = icons_.emplace(state, m).first;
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
    glUniform3i(p.uChunkTexel, OFS + 16 * 7, OFS + 16 * 300, OFS + 16 * 11);
    glUniform1ui(p.uLightBase, 0);
    glUniform1ui(p.uLightSub, 1u);
    glUniform1f(p.uFlatLight, 1.15f);
    glUniform3f(p.uFlatDir, 0.4f, 0.9f, 0.6f);
    glUniform3f(p.uFogColor, 0, 0, 0);
    glUniform1f(p.uFogStart, 1e6f);
    glUniform1f(p.uFogEnd, 2e6f);
    glUniform1f(p.uTime, (float)std::fmod(nowSeconds(), 3600.0));
    glUniform1i(p.uPass, pass);
  };
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  drawWith(quadProg_, 1);
  for (int i = 0; i < 2; i++)
    if (m.count[i]) { glBindVertexArray(m.vao[i]); glDrawArraysInstanced(GL_TRIANGLES, 0, 6, m.count[i]); }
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
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, m.count[2]);
  }
  glBindVertexArray(0);
  glDisable(GL_DEPTH_TEST);
  d2.restoreState();
}

void Renderer::drawLines(const Camera& cam, const std::vector<vec3>& pts, Color c) {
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
  glEnable(GL_DEPTH_TEST);
  glDrawArrays(GL_LINES, 0, (GLsizei)rel.size());
  glBindVertexArray(0);
}
