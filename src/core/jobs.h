#pragma once
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <vector>
#include <atomic>

// Simple prioritized worker pool. Lower priority value runs first.
// Completion work that must run on the main thread is posted with postMain().
class JobSystem {
 public:
  void start(int threads);
  void stop();
  void submit(std::function<void()> fn, int priority = 100);
  void postMain(std::function<void()> fn);
  void runMainQueue(double budgetSeconds);
  int threadCount() const { return (int)workers_.size(); }
  size_t pending();
  // If there are no worker threads (single-core device), run queued jobs inline.
  void runInline(double budgetSeconds);

 private:
  struct Job { int prio; uint64_t seq; std::function<void()> fn; };
  struct Cmp { bool operator()(const Job& a, const Job& b) const { return a.prio != b.prio ? a.prio > b.prio : a.seq > b.seq; } };
  void workerLoop();
  std::vector<std::thread> workers_;
  std::vector<Job> heap_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool quit_ = false;
  uint64_t seq_ = 0;
  std::mutex mainMu_;
  std::deque<std::function<void()>> mainQ_;
};

extern JobSystem g_jobs;

// Physics (blocks coming loose and falling as bodies, their fall, falling sand and flowing water) runs one job of each
// kind at a time, so it goes ahead of the light and the meshes: those keep every worker busy near the camera, and
// behind them a floating block could wait minutes to fall on a slow machine
constexpr int kPhysicsJobPriority = 15;
