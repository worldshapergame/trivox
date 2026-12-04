#pragma once
// Sound. Every sound is synthesized when it is needed (no recordings ship with the game, as no textures do), on a
// worker thread, and mixed into one SDL audio stream. A sound starts when it would reach the listener: light is
// instant, sound takes a second to cross 343 m. Distance makes it quieter and duller (the air takes the highs
// first), and it comes from its side. Sounds arriving together from about the same place are one louder sound, so
// a chain of a hundred charges is one roll of thunder, not a hundred voices clipping.
//
// Explosions (synthBoom): a crack, a burst of noise whose brightness falls away, a thump that drops in pitch, a
// rumble that dies slowly and debris pattering down. A nuclear blast is deeper and far longer: a slow, heavy onset,
// the ground shock arriving again a second later, and thunder rolling back from all around for seconds. Fuses hiss
// and crackle; a nuclear one hums and whines as it arms.
#include <vector>
#include <mutex>
#include <memory>
#include <atomic>
#include <cstdint>
#include "core/math.h"

struct SDL_AudioStream;

class Audio {
 public:
  bool init();  // opens the default output (false: no sound, everything else still works)
  void shutdown();
  void listener(vec3 pos, vec3 right) { std::lock_guard<std::mutex> l(mu_); lpos_ = pos; lright_ = right; }
  void blast(vec3 pos, float energy, bool nuclear, uint32_t seed);
  void fuse(vec3 pos, float secs, bool nuclear, uint32_t seed);
  void stopAll();
  bool on() const { return stream_ != nullptr; }
  static constexpr int kRate = 44100;
  // the synthesizers (mono, kRate; public for the tests)
  static std::vector<float> synthBoom(uint32_t seed, float energy, bool nuclear);
  static std::vector<float> synthFuse(uint32_t seed, float secs, bool nuclear);

 private:
  struct Voice {
    std::shared_ptr<const std::vector<float>> data;
    int64_t start = 0;  // sample clock
    float gain = 1, l = 1, r = 1;
    float lpA = 1, lp1 = 0, lp2 = 0;  // distance: two one-pole low-passes
    vec3 pos;
    bool boom = false;
  };
  SDL_AudioStream* stream_ = nullptr;
  std::mutex mu_;
  std::vector<Voice> voices_;
  std::vector<float> mix_;
  std::atomic<int64_t> clock_{0};
  vec3 lpos_{0, 0, 0}, lright_{1, 0, 0};
  std::shared_ptr<int> alive_ = std::make_shared<int>(1);
  // what a sound at pos sounds like here: its delay (samples), gain, pan and dullness
  void place(Voice& v, vec3 pos, float refMeters);
  void play(std::shared_ptr<const std::vector<float>> data, vec3 pos, float refMeters, float gain, bool boom, int64_t at);
  static void feed(void* ud, SDL_AudioStream* s, int additional, int total);
  void render(float* out, int frames);
};
extern Audio g_audio;
