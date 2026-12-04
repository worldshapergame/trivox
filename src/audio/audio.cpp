#include "audio/audio.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <map>
#include "core/util.h"
#include "core/jobs.h"
#include "app/settings.h"

Audio g_audio;

namespace {
constexpr float kTau = 6.2831853f;
constexpr float kVoxPerMeter = 3.0f;
constexpr float kSoundSpeed = 343.0f;  // m/s
// one-pole low-pass coefficient for a cutoff (Hz)
float lpCoef(float fc) { return 1.0f - std::exp(-kTau * std::max(fc, 1.0f) / (float)Audio::kRate); }

struct Lp {  // two one-poles: 12 dB an octave
  float a = 1, y1 = 0, y2 = 0;
  float operator()(float x) {
    y1 += a * (x - y1);
    y2 += a * (y1 - y2);
    return y2;
  }
};

void normalize(std::vector<float>& v, float peak) {
  float m = 1e-6f;
  for (float x : v) m = std::max(m, std::fabs(x));
  float k = peak / m;
  for (float& x : v) x *= k;
}

// rendered sounds kept for reuse (by kind, size and variant): a chain of charges synthesizes each once
std::mutex g_cacheMu;
std::map<uint64_t, std::shared_ptr<const std::vector<float>>> g_cache;
}  // namespace

// ---------------------------------------------------------------- synthesis
std::vector<float> Audio::synthBoom(uint32_t seed, float energy, bool nuclear) {
  Rng r(seed * 2246822519u + 7u);
  const float rate = (float)kRate;
  // bigger charges sound deeper and last longer (a lump of TNT ten times bigger: about 30% longer, a third lower)
  const float sc = nuclear ? 1.0f : std::clamp(std::pow(std::max(energy, 1.0f), 0.13f), 1.0f, 2.4f);
  const float dur = nuclear ? 11.0f : 2.4f * sc;
  const int n = (int)(dur * rate);
  std::vector<float> out((size_t)n, 0.0f);
  Lp body, rumble, crackHp;
  float brown = 0, ph = 0, ph2 = 0;
  // slow wobble of the rumble (the ground and the air between are not still)
  float wobF = 5.0f + 4.0f * r.nextf(), wobP = r.nextf() * kTau;
  for (int i = 0; i < n; i++) {
    float t = (float)i / rate;
    float w = r.nextf() * 2.0f - 1.0f;
    float s = 0;
    if (!nuclear) {
      // the crack: a few milliseconds of bright noise
      if (t < 0.012f) {
        float h = w - crackHp(w);
        s += h * (1.0f - t / 0.012f) * 1.6f;
      }
      // the body: noise whose brightness falls fast (the hot gas expanding), louder than everything else
      float fc = 180.0f / sc + 4200.0f / sc * std::exp(-t / (0.06f * sc));
      body.a = lpCoef(fc);
      float b = body(w) * std::sqrt(rate * 0.5f / fc) * 0.55f;
      s += b * std::exp(-t / (0.18f * sc)) * std::min(1.0f, t / 0.0015f);
      // the thump: a falling low tone (driven hard, so small speakers still give it weight)
      float f = (34.0f + 70.0f * std::exp(-t / 0.07f)) / std::sqrt(sc);
      ph += kTau * f / rate;
      float th = std::sin(ph) * std::exp(-t / (0.28f * sc)) * std::min(1.0f, t / 0.004f);
      s += std::tanh(th * 2.2f) * 0.75f;
      // the rumble: brown noise, low, dying slowly
      brown = brown * 0.996f + w * 0.06f;
      rumble.a = lpCoef(160.0f / sc);
      float ru = rumble(brown) * 6.0f;
      float env = std::min(1.0f, t / 0.05f) * std::exp(-t / (0.75f * sc)) * (0.75f + 0.25f * std::sin(t * wobF * kTau + wobP));
      s += std::tanh(ru * env * 1.5f) * 0.55f;
    } else {
      // a heavy, slower onset: the pressure wave of something enormous, far away
      float on = std::min(1.0f, t / 0.035f);
      float fc = 90.0f + 1700.0f * std::exp(-t / 0.35f);
      body.a = lpCoef(fc);
      float b = body(w) * std::sqrt(rate * 0.5f / fc) * 0.5f;
      s += b * on * std::exp(-t / 1.1f);
      // the deep thump, long and falling
      float f = 26.0f + 52.0f * std::exp(-t / 0.4f);
      ph += kTau * f / rate;
      float th = std::sin(ph) * on * std::exp(-t / 2.2f);
      s += std::tanh(th * 2.8f) * 0.8f;
      // the ground shock coming in again
      const float t2 = 1.35f;
      if (t > t2) {
        float u = t - t2;
        float f2 = 30.0f + 60.0f * std::exp(-u / 0.1f);
        ph2 += kTau * f2 / rate;
        s += std::tanh(std::sin(ph2) * std::exp(-u / 0.55f) * std::min(1.0f, u / 0.01f) * 2.5f) * 0.6f;
      }
      // the long roar under it all
      brown = brown * 0.997f + w * 0.05f;
      rumble.a = lpCoef(130.0f);
      float ru = rumble(brown) * 7.0f;
      float env = std::min(1.0f, t / 0.3f) * std::exp(-t / 3.8f) * (0.7f + 0.3f * std::sin(t * wobF * 0.5f * kTau + wobP));
      s += std::tanh(ru * env * 1.6f) * 0.7f;
    }
    out[(size_t)i] = s;
  }
  // nuclear: thunder rolling back from hills and clouds all around, for seconds
  if (nuclear) {
    int rolls = 9;
    for (int k = 0; k < rolls; k++) {
      float t0 = 0.5f + 7.0f * r.nextf() * r.nextf() + 0.3f * (float)k;
      float amp = 0.55f * std::exp(-t0 / 4.0f) * (0.6f + 0.4f * r.nextf());
      float dec = 0.6f + 1.2f * r.nextf(), fc = 70.0f + 160.0f * r.nextf();
      Lp a, b;
      a.a = lpCoef(fc);
      b.a = lpCoef(fc * 0.7f);
      float br = 0;
      for (int i = (int)(t0 * rate); i < n; i++) {
        float u = (float)i / rate - t0;
        float env = std::min(1.0f, u / 0.12f) * std::exp(-u / dec);
        if (env < 0.002f && u > 0.2f) break;
        float w = r.nextf() * 2.0f - 1.0f;
        br = br * 0.995f + w * 0.06f;
        out[(size_t)i] += std::tanh(b(a(br)) * 9.0f * env) * amp;
      }
    }
  }
  // debris pattering down: short ticks, then fewer
  int ticks = nuclear ? 40 : (int)(22 * sc);
  for (int k = 0; k < ticks; k++) {
    float t0 = (nuclear ? 2.0f : 0.25f) + (nuclear ? 5.0f : 1.4f * sc) * std::sqrt(r.nextf());
    float amp = (nuclear ? 0.05f : 0.12f) * (0.3f + 0.7f * r.nextf()) * std::exp(-(t0 - 0.25f) * (nuclear ? 0.3f : 1.2f));
    float dec = 0.002f + 0.008f * r.nextf();
    Lp hp;
    hp.a = lpCoef(800.0f + 1500.0f * r.nextf());
    for (int i = (int)(t0 * rate), e = std::min(n, i + (int)(dec * 6 * rate)); i < e; i++) {
      float u = (float)i / rate - t0;
      float w = r.nextf() * 2.0f - 1.0f;
      out[(size_t)i] += (w - hp(w)) * amp * std::exp(-u / dec);
    }
  }
  // the very end fades to nothing
  int fade = (int)(0.3f * rate);
  for (int i = 0; i < fade && i < n; i++) out[(size_t)(n - 1 - i)] *= (float)i / (float)fade;
  normalize(out, 0.95f);
  return out;
}

std::vector<float> Audio::synthFuse(uint32_t seed, float secs, bool nuclear) {
  Rng r(seed * 3266489917u + 3u);
  const float rate = (float)kRate;
  const int n = (int)(std::clamp(secs, 0.05f, 12.0f) * rate);
  std::vector<float> out((size_t)n, 0.0f);
  Lp lp, hp, crackle;
  lp.a = lpCoef(7000.0f);
  hp.a = lpCoef(1800.0f);
  float pop = 0, ph = 0, ph2 = 0;
  for (int i = 0; i < n; i++) {
    float t = (float)i / rate, u = t / std::max(secs, 0.05f);
    float w = r.nextf() * 2.0f - 1.0f;
    // hiss: bright noise, fluttering as the fuse burns unevenly
    float h = lp(w);
    h -= hp(h);
    float flutter = 0.6f + 0.4f * std::sin(t * 31.0f + std::sin(t * 7.3f) * 3.0f);
    // crackles: little pops of burning powder
    if (r.nextf() < 0.0009f) pop = 1.0f;
    pop *= 0.992f;
    float c = crackle(w) * pop * 3.0f;
    float s = h * flutter * (nuclear ? 0.25f : 0.55f) + c * (nuclear ? 0.15f : 0.4f);
    if (nuclear) {
      // a hum, and a whine rising as it arms
      ph += kTau * 50.0f / rate;
      float hum = std::sin(ph) + 0.33f * std::sin(ph * 3.0f) + 0.2f * std::sin(ph * 5.0f) + 0.14f * std::sin(ph * 7.0f);
      float f = 320.0f + 1300.0f * u * u;
      ph2 += kTau * f / rate;
      float whine = std::sin(ph2) * (0.5f + 0.5f * std::sin(t * 9.0f));
      s += hum * 0.22f + whine * 0.16f * (0.3f + 0.7f * u);
    }
    float env = std::min(1.0f, t / 0.04f) * std::min(1.0f, (secs - t) / 0.05f);
    out[(size_t)i] = s * env;
  }
  normalize(out, 0.6f);
  return out;
}

// ---------------------------------------------------------------- output
bool Audio::init() {
  if (stream_) return true;
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    logInfo("[audio] no audio: %s", SDL_GetError());
    return false;
  }
  SDL_AudioSpec spec;
  spec.format = SDL_AUDIO_F32;
  spec.channels = 2;
  spec.freq = kRate;
  stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Audio::feed, this);
  if (!stream_) {
    logInfo("[audio] no output device: %s", SDL_GetError());
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return false;
  }
  SDL_ResumeAudioStreamDevice(stream_);
  logInfo("[audio] output open (%d Hz stereo)", kRate);
  return true;
}

void Audio::shutdown() {
  if (!stream_) return;
  SDL_DestroyAudioStream(stream_);
  stream_ = nullptr;
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
  std::lock_guard<std::mutex> l(mu_);
  voices_.clear();
}

void Audio::stopAll() {
  std::lock_guard<std::mutex> l(mu_);
  voices_.clear();
}

void Audio::feed(void* ud, SDL_AudioStream* s, int additional, int total) {
  (void)total;
  Audio* a = (Audio*)ud;
  int frames = additional / (int)(sizeof(float) * 2);
  if (frames <= 0) return;
  a->mix_.assign((size_t)frames * 2, 0.0f);
  a->render(a->mix_.data(), frames);
  SDL_PutAudioStreamData(s, a->mix_.data(), frames * (int)sizeof(float) * 2);
}

void Audio::render(float* out, int frames) {
  int64_t c0 = clock_.load();
  {
    std::lock_guard<std::mutex> l(mu_);
    for (size_t vi = 0; vi < voices_.size();) {
      Voice& v = voices_[vi];
      const std::vector<float>& d = *v.data;
      const int64_t n = (int64_t)d.size();
      int i0 = (int)std::max<int64_t>(0, v.start - c0);
      for (int i = i0; i < frames; i++) {
        int64_t k = c0 + i - v.start;
        if (k >= n) break;
        float x = d[(size_t)k] * v.gain;
        v.lp1 += v.lpA * (x - v.lp1);
        v.lp2 += v.lpA * (v.lp1 - v.lp2);
        out[i * 2] += v.lp2 * v.l;
        out[i * 2 + 1] += v.lp2 * v.r;
      }
      if (c0 + frames - v.start >= n) voices_.erase(voices_.begin() + (long)vi);
      else vi++;
    }
  }
  // a soft limit: many sounds at once get louder, never harsh
  float vol = std::clamp(g_settings.volume, 0.0f, 1.0f);
  for (int i = 0; i < frames * 2; i++) out[i] = std::tanh(out[i] * 0.9f) * vol;
  clock_.store(c0 + frames);
}

void Audio::place(Voice& v, vec3 pos, float refMeters) {
  vec3 d = pos - lpos_;
  float m = length(d) / kVoxPerMeter;
  // quieter with distance (1/r past the reference), and duller: air takes the highs first
  v.gain = std::min(1.0f, refMeters / std::max(m, 0.1f));
  v.lpA = lpCoef(18000.0f / (1.0f + m / 60.0f));
  // which side: equal power panning, never quite all to one ear
  float side = m > 0.01f ? std::clamp(dot(d / (m * kVoxPerMeter), lright_), -1.0f, 1.0f) * 0.8f : 0.0f;
  float ang = (side + 1.0f) * 0.25f * 3.14159265f;
  v.l = std::cos(ang) * 1.41421356f;
  v.r = std::sin(ang) * 1.41421356f;
  v.pos = pos;
}

void Audio::play(std::shared_ptr<const std::vector<float>> data, vec3 pos, float refMeters, float gain, bool boom, int64_t at) {
  std::lock_guard<std::mutex> l(mu_);
  Voice v;
  place(v, pos, refMeters);
  v.gain *= gain;
  v.data = std::move(data);
  v.boom = boom;
  float m = length(pos - lpos_) / kVoxPerMeter;
  v.start = std::max(clock_.load() + 256, at + (int64_t)(m / kSoundSpeed * (float)kRate));
  if (v.gain < 1e-4f) return;
  if (boom) {
    // arriving with another boom from about the same place: the two are one, louder
    for (Voice& o : voices_)
      if (o.boom && o.data == v.data && std::llabs(o.start - v.start) < kRate / 12 && length(o.pos - pos) < 24.0f) {
        o.gain = std::min(std::sqrt(o.gain * o.gain + v.gain * v.gain), std::max(o.gain, 1.0f) * 1.5f);
        return;
      }
  }
  // at most 24 at once: the quietest goes
  if (voices_.size() >= 24) {
    size_t q = 0;
    for (size_t i = 1; i < voices_.size(); i++)
      if (voices_[i].gain < voices_[q].gain) q = i;
    if (voices_[q].gain > v.gain) return;
    voices_.erase(voices_.begin() + (long)q);
  }
  voices_.push_back(std::move(v));
}

void Audio::blast(vec3 pos, float energy, bool nuclear, uint32_t seed) {
  if (!stream_) return;
  // sizes in steps of about 2.5x energy, three variants of each
  int bucket = nuclear ? 0 : std::clamp((int)std::lround(std::log2(std::max(energy, 1.0f)) / 1.3f), 0, 12);
  int variant = (int)(seed % 3u);
  uint64_t key = ((uint64_t)nuclear << 40) | ((uint64_t)bucket << 8) | (uint64_t)variant;
  float e = nuclear ? 64.0f : std::exp2((float)bucket * 1.3f);
  float ref = nuclear ? 400.0f : 6.0f * std::cbrt(std::max(energy, 1.0f));  // metres where it is at full volume
  int64_t at = clock_.load();
  std::shared_ptr<const std::vector<float>> data;
  {
    std::lock_guard<std::mutex> l(g_cacheMu);
    auto it = g_cache.find(key);
    if (it != g_cache.end()) data = it->second;
  }
  if (data) { play(data, pos, ref, 1.0f, true, at); return; }
  g_jobs.submit(
      [this, key, e, nuclear, variant, pos, ref, at]() {
        auto d = std::make_shared<const std::vector<float>>(synthBoom(0x5eed0000u + (uint32_t)key * 31u + (uint32_t)variant, e, nuclear));
        {
          std::lock_guard<std::mutex> l(g_cacheMu);
          g_cache[key] = d;
        }
        play(d, pos, ref, 1.0f, true, at);
      },
      2);
}

void Audio::fuse(vec3 pos, float secs, bool nuclear, uint32_t seed) {
  if (!stream_ || secs <= 0.05f) return;
  int64_t at = clock_.load();
  g_jobs.submit(
      [this, pos, secs, nuclear, seed, at]() {
        auto d = std::make_shared<const std::vector<float>>(synthFuse(seed, secs, nuclear));
        play(d, pos, nuclear ? 8.0f : 4.0f, 1.0f, false, at);
      },
      3);
}
