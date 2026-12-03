#pragma once
// The 3D view at a lower resolution than the screen, and the measurements that choose it.
//
// Every pixel of the world runs the procedural texture shader, so its cost grows with the pixel count. Phones
// have small GPUs behind screens of 2-3 million pixels. SceneTarget renders the 3D view at a scale of the
// window (0.4-1.0 per axis) into an offscreen image and stretches it over the window; the interface is drawn
// afterwards at full resolution. ResolutionAuto picks the scale from measured GPU time per frame.
#include <cstdint>
#include "gfx/gl.h"

// GPU time of a stretch of commands, read back a few frames later without waiting for the GPU.
class GpuTimer {
 public:
  void begin();
  void end();
  double ms() const { return ms_; }  // the latest completed measurement; < 0 while there is none
  bool available() const { return g_glx.timer(); }
  void release();

 private:
  static constexpr int N = 4;
  GLuint q_[N] = {};
  bool pending_[N] = {};
  int head_ = 0;
  bool open_ = false;
  double ms_ = -1;
  void poll();
};

class SceneTarget {
 public:
  // Start the 3D view at `scale` of the w x h window framebuffer; at scale 1 it is drawn straight into it.
  void begin(int w, int h, float scale);
  // Stretch it over the window framebuffer (and discard its depth). The window framebuffer is bound after.
  void end();
  int width() const { return rw_; }  // the 3D view's size in pixels
  int height() const { return rh_; }
  void release();

 private:
  bool ensure(int w, int h);
  GLuint fbo_ = 0, color_ = 0, depth_ = 0, prog_ = 0, vao_ = 0;
  GLint uScale_ = -1, uMax_ = -1;
  int tw_ = 0, th_ = 0;  // allocated: the window size, so any scale renders into a corner without reallocating
  int w_ = 0, h_ = 0, rw_ = 0, rh_ = 0;
  bool offscreen_ = false, failed_ = false;
};

// Chooses the 3D resolution scale that keeps a frame within its time budget.
//  * With GPU timing: GPU time grows with the pixel count, scale^2, so the scale that fits the budget is
//    predicted from the measured time. Lowering is quick, raising is gradual.
//  * Without it, or when the measurement is implausible: when frames miss the target while the CPU is not the
//    cause (the CPU part of the frame is well below the frame time), the GPU probably is; the scale is lowered
//    the same way, as a trial. A trial that did not make frames faster (the display's refresh, or something
//    else, was the limit) is undone, and lowering is not tried again for a while. The scale is raised again in
//    small steps after a few seconds at the target; a scale that just failed is not retried for a while.
struct ResolutionAuto {
  static constexpr float MIN = 0.4f, MAX = 1.0f;
  float scale = 1.0f;
  double gpuAvg = -1, frameAvg = -1, cpuAvg = -1;
  double settle = 0;   // seconds until the next change
  double good = 0;     // seconds spent at the target (no GPU timing)
  double slowTime = 0; // seconds the frames have been slow
  bool timerBad = false;  // the GPU timer gave implausible results: decide from frame times
  float failed = 2;    // a scale that missed the target (no GPU timing)
  double failedAge = 0;
  float trialFrom = 0;      // the scale before a trial lowering (0: none in progress)
  double trialFrame = 0;    // the frame time before it
  double noGain = 0;        // seconds before lowering may be tried again, after a trial that did not help
  double noGainLen = 60;    // the next such pause (doubles each time, up to 10 minutes)
  // dt: seconds since the last frame; gpuMs: GPU time of the 3D view (< 0: unknown); cpuMs: CPU time of the
  // frame (without waiting for the display); targetMs: the frame time to hold; enabled: false while the scale
  // is set by hand (only the averages are kept, for the statistics; Auto starts afresh when enabled)
  void update(double dt, double gpuMs, double cpuMs, double targetMs, bool enabled = true);
};
