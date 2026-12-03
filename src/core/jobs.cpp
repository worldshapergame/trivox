#include "core/jobs.h"
#include "core/util.h"
#include <algorithm>
#include <SDL3/SDL.h>

JobSystem g_jobs;

void JobSystem::start(int threads) {
  quit_ = false;
  for (int i = 0; i < threads; i++) workers_.emplace_back([this] { workerLoop(); });
}
void JobSystem::stop() {
  { std::lock_guard<std::mutex> l(mu_); quit_ = true; heap_.clear(); }
  cv_.notify_all();
  for (auto& t : workers_) t.join();
  workers_.clear();
}
void JobSystem::submit(std::function<void()> fn, int priority) {
  {
    std::lock_guard<std::mutex> l(mu_);
    heap_.push_back({priority, seq_++, std::move(fn)});
    std::push_heap(heap_.begin(), heap_.end(), Cmp());
  }
  cv_.notify_one();
}
size_t JobSystem::pending() { std::lock_guard<std::mutex> l(mu_); return heap_.size(); }
void JobSystem::postMain(std::function<void()> fn) {
  std::lock_guard<std::mutex> l(mainMu_);
  mainQ_.push_back(std::move(fn));
}
void JobSystem::runMainQueue(double budget) {
  double t0 = nowSeconds();
  while (true) {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> l(mainMu_);
      if (mainQ_.empty()) return;
      fn = std::move(mainQ_.front());
      mainQ_.pop_front();
    }
    fn();
    if (nowSeconds() - t0 > budget) return;
  }
}
void JobSystem::runInline(double budget) {
  if (!workers_.empty()) return;
  double t0 = nowSeconds();
  while (nowSeconds() - t0 < budget) {
    Job j;
    {
      std::lock_guard<std::mutex> l(mu_);
      if (heap_.empty()) return;
      std::pop_heap(heap_.begin(), heap_.end(), Cmp());
      j = std::move(heap_.back());
      heap_.pop_back();
    }
    j.fn();
  }
}
void JobSystem::workerLoop() {
  // Background work (meshing, lighting, generation) must never take a core from the thread that draws the
  // frames, nor from the graphics driver's own threads: on phones those share a few fast cores with it.
  SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
  while (true) {
    Job j;
    {
      std::unique_lock<std::mutex> l(mu_);
      cv_.wait(l, [&] { return quit_ || !heap_.empty(); });
      if (quit_) return;
      std::pop_heap(heap_.begin(), heap_.end(), Cmp());
      j = std::move(heap_.back());
      heap_.pop_back();
    }
    j.fn();
  }
}
