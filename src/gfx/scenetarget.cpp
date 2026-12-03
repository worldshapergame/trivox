#include "gfx/scenetarget.h"
#include "core/util.h"
#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ GPU timer
void GpuTimer::poll() {
  for (int i = 0; i < N; i++) {  // oldest first
    int k = (head_ + i) % N;
    if (!pending_[k]) continue;
    GLuint avail = 0;
    g_glx.getQueryObjectuiv(q_[k], GL_QUERY_RESULT_AVAILABLE, &avail);
    if (!avail) continue;
    uint64_t ns = 0;
    g_glx.getQueryObjectui64v(q_[k], GL_QUERY_RESULT, &ns);
    pending_[k] = false;
    GLint disjoint = 0;  // GLES: a clock change (power state) during the query makes its result meaningless
    if (g_glES) glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
    if (!disjoint) ms_ = (double)ns / 1e6;
  }
}
void GpuTimer::begin() {
  if (!available() || open_) return;
  if (!q_[0]) g_glx.genQueries(N, q_);
  poll();
  if (pending_[head_]) return;  // all queries still in flight: skip this frame rather than wait
  g_glx.beginQuery(GL_TIME_ELAPSED, q_[head_]);
  open_ = true;
}
void GpuTimer::end() {
  if (!open_) return;
  g_glx.endQuery(GL_TIME_ELAPSED);
  pending_[head_] = true;
  head_ = (head_ + 1) % N;
  open_ = false;
}
void GpuTimer::release() {
  if (q_[0] && g_glx.deleteQueries) g_glx.deleteQueries(N, q_);
  for (int i = 0; i < N; i++) { q_[i] = 0; pending_[i] = false; }
  open_ = false;
  ms_ = -1;
}

// ------------------------------------------------------------------ scene target
static const char* kUpVS = R"(
out vec2 vUV;
void main(){
  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
  vUV = p * 0.5 + 0.5;
  gl_Position = vec4(p, 0.0, 1.0);
}
)";
static const char* kUpFS = R"(
in vec2 vUV;
uniform mediump sampler2D uTex;
uniform vec2 uScale;  // the rendered corner of the texture
uniform vec2 uMax;    // last texel centre of that corner: no bleeding from outside it
out vec4 oColor;
void main(){ oColor = vec4(texture(uTex, min(vUV * uScale, uMax)).rgb, 1.0); }
)";

bool SceneTarget::ensure(int w, int h) {
  if (!prog_) {
    prog_ = glCompileProgram("upscale", kUpVS, kUpFS);
    if (!prog_) return false;
    glUseProgram(prog_);
    glUniform1i(glGetUniformLocation(prog_, "uTex"), 0);
    uScale_ = glGetUniformLocation(prog_, "uScale");
    uMax_ = glGetUniformLocation(prog_, "uMax");
    glGenVertexArrays(1, &vao_);
  }
  if (fbo_ && tw_ == w && th_ == h) return true;
  if (!fbo_) {
    glGenFramebuffers(1, &fbo_);
    glGenTextures(1, &color_);
    glGenRenderbuffers(1, &depth_);
  }
  tw_ = w;
  th_ = h;
  glBindTexture(GL_TEXTURE_2D, color_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindRenderbuffer(GL_RENDERBUFFER, depth_);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!ok) logError("3D render target incomplete: drawing at full resolution");
  return ok;
}

void SceneTarget::begin(int w, int h, float scale) {
  w_ = w;
  h_ = h;
  scale = std::clamp(scale, 0.25f, 1.0f);
  offscreen_ = scale < 0.995f && !failed_;
  if (offscreen_ && !ensure(w, h)) failed_ = true, offscreen_ = false;
  if (!offscreen_) {
    rw_ = w;
    rh_ = h;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    return;
  }
  rw_ = std::max(1, (int)std::lround(w * scale));
  rh_ = std::max(1, (int)std::lround(h * scale));
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glViewport(0, 0, rw_, rh_);
}

void SceneTarget::end() {
  if (!offscreen_) return;
  if (g_glx.invalidateFramebuffer) {  // tile-based GPUs then never write the depth buffer out to memory
    GLenum a = GL_DEPTH_ATTACHMENT;
    g_glx.invalidateFramebuffer(GL_FRAMEBUFFER, 1, &a);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w_, h_);
  glDisable(GL_SCISSOR_TEST);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);  // nothing of the last frame needs loading back
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glUseProgram(prog_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, color_);
  glUniform2f(uScale_, (float)rw_ / (float)tw_, (float)rh_ / (float)th_);
  glUniform2f(uMax_, ((float)rw_ - 0.5f) / (float)tw_, ((float)rh_ - 0.5f) / (float)th_);
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
}

void SceneTarget::release() {
  if (fbo_) glDeleteFramebuffers(1, &fbo_);
  if (color_) glDeleteTextures(1, &color_);
  if (depth_) glDeleteRenderbuffers(1, &depth_);
  if (prog_) glDeleteProgram(prog_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  fbo_ = color_ = depth_ = prog_ = vao_ = 0;
  tw_ = th_ = 0;
  failed_ = offscreen_ = false;
}

// ------------------------------------------------------------------ automatic scale
void ResolutionAuto::update(double dt, double gpuMs, double cpuMs, double targetMs, bool enabled) {
  if (dt <= 0) return;
  dt = std::min(dt, 0.5);
  // one long stall (loading, the app in the background) says nothing about the GPU: a frame counts as at most
  // three times the average
  double ms = frameAvg > 0 ? std::min(dt * 1000.0, frameAvg * 3.0) : dt * 1000.0;
  double a = std::min(1.0, ms * 0.004);  // averages over about a quarter second
  auto ema = [&](double& v, double x) { v = v < 0 ? x : v + (x - v) * a; };
  ema(frameAvg, ms);
  if (cpuMs >= 0) ema(cpuAvg, cpuMs);
  if (gpuMs >= 0) ema(gpuAvg, gpuMs);
  bool slow = frameAvg > targetMs * 1.2;
  bool cpuBound = cpuAvg >= 0 && cpuAvg >= frameAvg * 0.7;
  slowTime = slow ? slowTime + ms * 0.001 : 0;
  if (!enabled) {  // the scale is set by hand: nothing to judge
    settle = good = noGain = 0;
    noGainLen = 60;
    trialFrom = 0;
    failed = 2;
    return;
  }
  failedAge += dt;
  noGain -= dt;
  settle -= dt;
  if (settle > 0) return;
  float s = scale;
  if (trialFrom > 0) {  // judge the last trial: frames at least 10% faster, or it is undone
    bool helped = frameAvg < trialFrame * 0.9;
    if (!helped) {
      scale = trialFrom;
      noGain = noGainLen;
      noGainLen = std::min(noGainLen * 2, 600.0);
      settle = 1.0;
    } else {
      noGainLen = 60;
    }
    trialFrom = 0;
    if (!helped) return;
  }
  // The GPU time is used when it is plausible: not well above the time between frames (some phone drivers
  // report nonsense). A timer that reported a small part of slow frames the CPU does not explain is not used
  // again (a tile-based GPU can be timed before it has drawn: the frame is drawn when it is shown).
  if (slow && slowTime >= 0.5 && !cpuBound && gpuAvg > 0 && gpuAvg < frameAvg * 0.25) timerBad = true;
  bool timerOk = !timerBad && gpuAvg > 0 && gpuAvg < frameAvg * 1.3 + 2.0;
  if (timerOk) {
    double budget = targetMs * 0.8;  // the rest of the frame: the interface, and slack
    float ideal = std::clamp((float)(s * std::sqrt(budget / gpuAvg)), MIN, MAX);
    if (ideal < s * 0.97f) {
      scale = std::max(ideal, s - std::max(0.15f, (s - ideal) * 0.5f));
      settle = 0.5;
    } else if (ideal > s * 1.08f) {
      scale = std::min(ideal, s + 0.05f);
      settle = 1.0;
    }
    return;
  }
  if (slow && slowTime >= 0.5 && cpuAvg >= 0 && !cpuBound && s > MIN && noGain <= 0) {
    failed = s;
    failedAge = 0;
    float ideal = std::max(MIN, (float)(s * std::sqrt(targetMs / frameAvg)));
    scale = std::max(ideal, s - std::max(0.15f, (s - ideal) * 0.5f));
    trialFrom = s;
    trialFrame = frameAvg;
    settle = 1.0;
    good = 0;
    return;
  }
  good = frameAvg < targetMs * 1.1 ? good + dt : 0;
  if (good > 3.0 && s < MAX) {
    float up = std::min(MAX, s + 0.05f);
    if (failedAge > 30) failed = 2;  // conditions change (another view, cooler phone): try again now and then
    if (up < failed - 0.01f) {
      scale = up;
      settle = 1.0;
      good = 0;
    }
  }
}
