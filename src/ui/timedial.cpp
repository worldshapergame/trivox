#include "ui/timedial.h"
#include <algorithm>
#include <cmath>
#include "gfx/renderer.h"

namespace {
uint32_t hashu(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
// the game's tone map (light times exposure -> what the screen shows)
vec3 tone(vec3 c) {
  c = vec3(std::max(c.x, 0.0f), std::max(c.y, 0.0f), std::max(c.z, 0.0f));
  float m = std::max(1.0f, std::max(c.x, std::max(c.y, c.z)));
  return vec3(std::sqrt(c.x / m), std::sqrt(c.y / m), std::sqrt(c.z / m));
}
uint32_t pack(vec3 c, float a = 1) {
  auto b = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
  return b(c.x) | (b(c.y) << 8) | (b(c.z) << 16) | (b(a) << 24);
}
vec3 mix3(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
// what an eye adapted to this sky would see: the game's auto exposure, a little further at night so the picture
// still reads
float exposureFor(const SkyState& s) {
  float lum = s.sunColor.y * 0.5f + s.ambient.y * 1.5f + 1e-4f;
  return std::clamp(std::pow(0.85f / lum, 0.7f), 0.6f, 9.0f);
}
float sqr(float x) { return x * x; }

// the scene, in the unit disc (y down): hills, a tree, a house on flat ground
constexpr float kHx0 = 0.02f, kHx1 = 0.50f, kBase = 0.37f;  // the house: left, right, where it stands
constexpr float kWallTop = kBase - 0.25f, kRoofTop = kWallTop - 0.19f;
constexpr float kWin[2][2] = {{0.07f, 0.16f}, {0.36f, 0.45f}};  // windows (left, right)
constexpr float kWinTop = kBase - 0.20f, kWinBot = kBase - 0.11f;
constexpr float kTreeX = -0.55f;
float hills(float x) { return 0.31f + 0.05f * std::sin(x * 3.1f + 0.6f) + 0.025f * std::sin(x * 7.3f + 1.3f); }
float groundAt(float x) {
  float flat = smoothstepf(kHx0 - 0.14f, kHx0 - 0.04f, x) * (1.0f - smoothstepf(kHx1 + 0.04f, kHx1 + 0.14f, x));
  return lerpf(hills(x), kBase, flat);
}
// where the sun or moon is in the picture at hour angle th (0 rising on the left, pi/2 highest)
vec2 arcPos(float th) { return vec2(-std::cos(th) * 0.74f, 0.31f - std::sin(th) * 0.80f); }
}  // namespace

const char* moonPhaseName(float p) {
  p -= std::floor(p);
  if (p < 0.034f || p >= 0.966f) return "New moon";
  if (p < 0.216f) return "Waxing crescent";
  if (p < 0.284f) return "First quarter";
  if (p < 0.466f) return "Waxing gibbous";
  if (p < 0.534f) return "Full moon";
  if (p < 0.716f) return "Waning gibbous";
  if (p < 0.784f) return "Last quarter";
  return "Waning crescent";
}

void TimeDial::paint(double time, double days, double anim) {
  px_.assign((size_t)N * N, 0u);
  const float phase = moonPhaseAt(days);
  SkyState sky;
  sky.compute((float)time, phase);
  const float E = exposureFor(sky);
  // the ring: the sky of every hour around the clock
  vec3 ring[96];
  for (int k = 0; k < 96; k++) {
    SkyState s;
    s.compute((k + 0.5f) / 96.0f, phase);
    vec3 c = tone(mix3(s.skyHorizon, s.skyZenith, 0.35f) * std::min(exposureFor(s), 2.5f));
    ring[k] = vec3(std::max(c.x, 0.07f), std::max(c.y, 0.08f), std::max(c.z, 0.16f));
  }
  const float th = (float)((time - 0.25) * 2 * PI);
  const vec2 sunP = arcPos(th), moonP = arcPos(th - phase * 2 * PI);
  const float lampOn = smoothstepf(0.45f, 0.12f, sky.daylight);  // the house's lights: on at dusk, off at dawn
  const vec3 warm(1.0f, 0.78f, 0.42f);
  // light on the land: the sun or moon from above, the sky all around
  const vec3 landLight = sky.ambient * 1.1f + sky.sunColor * std::max(0.0f, sky.sunDir.y) * 0.8f;
  const vec3 wallLight = sky.ambient * 0.9f + sky.sunColor * std::max(0.0f, sky.sunDir.y) * 0.45f;
  // the moon's sunlit side: toward the sun in the picture, more of it the fuller the moon
  vec2 toSun = sunP - moonP;
  float tl = std::sqrt(toSun.x * toSun.x + toSun.y * toSun.y);
  toSun = tl > 1e-4f ? vec2(toSun.x / tl, toSun.y / tl) : vec2(1, 0);
  const float psi = phase * 2 * PI;
  const float sp = std::fabs(std::sin(psi));  // (waxing or waning, the lit side faces the sun)
  const vec3 moonSun(sp * toSun.x, sp * toSun.y, -std::cos(psi));
  const float smokeT = (float)std::fmod(anim * 0.12, 1.0);

  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++) {
      float u = (i + 0.5f) / (N * 0.5f) - 1, v = (j + 0.5f) / (N * 0.5f) - 1;
      float r = std::sqrt(u * u + v * v);
      if (r > 1.0f) continue;
      uint32_t& out = px_[(size_t)j * N + i];
      if (r > 0.86f) {
        // the ring: the hour's sky, a dark rim and hour marks (longer every six hours)
        float a = std::atan2(-v, -u) / (2 * PI) + 0.25f;
        a -= std::floor(a);
        vec3 c = ring[std::min(95, (int)(a * 96))];
        float hr = a * 24.0f, dh = std::fabs(hr - std::round(hr));
        bool six = ((int)std::round(hr)) % 6 == 0;
        if (r > 0.975f || r < 0.88f) c = c * 0.35f;
        else if (dh < (six ? 0.16f : 0.09f) && r > (six ? 0.89f : 0.93f)) c = c * 0.55f;
        out = pack(c);
        continue;
      }
      // the scene (unit disc inside the ring)
      const float x = u / 0.86f, y = v / 0.86f;
      const float gy = groundAt(x);
      vec3 lin;
      bool sky_ = y < gy, scenery = false;
      if (sky_) {
        float h = std::clamp((gy - y) / 1.25f, 0.0f, 1.0f);
        lin = mix3(sky.skyHorizon, sky.skyZenith, std::sqrt(h));
        float ds = sqr(x - sunP.x) + sqr(y - sunP.y);
        lin += vec3(1.0f, 0.7f, 0.4f) * (0.5f * sky.daylight * std::exp(-ds * 18.0f));
      } else {
        // grass on top, earth below
        bool top = y < gy + 0.05f;
        uint32_t hh = hashu((uint32_t)(i * 73 + j * 9277));
        vec3 alb = top ? vec3(0.12f, 0.30f, 0.08f) : vec3(0.20f, 0.13f, 0.07f);
        alb = alb * (0.85f + 0.3f * (float)(hh & 255) / 255.0f);
        lin = alb * landLight;
      }
      // the tree
      {
        float tg = groundAt(kTreeX);
        if (std::fabs(x - kTreeX) < 0.025f && y > tg - 0.2f && y < tg + 0.01f) { lin = vec3(0.25f, 0.15f, 0.07f) * landLight; scenery = true; }
        float dc = sqr(x - kTreeX) + sqr((y - (tg - 0.27f)) * 1.15f);
        if (dc < sqr(0.13f)) {
          uint32_t hh = hashu((uint32_t)(i * 31 + j * 131));
          lin = vec3(0.07f, 0.24f, 0.06f) * (0.75f + 0.5f * (float)(hh & 255) / 255.0f) * landLight;
          scenery = true;
        }
      }
      // the house: walls of planks, a tiled roof, a chimney, a door and two windows
      bool window = false;
      if (x > kHx0 && x < kHx1 && y > kWallTop && y < kBase) {
        bool seam = std::fmod((y - kWallTop) / 0.05f, 1.0f) < 0.18f;
        lin = vec3(0.46f, 0.31f, 0.16f) * (seam ? 0.7f : 1.0f) * wallLight;
        scenery = true;
        if (x > 0.22f && x < 0.30f && y > kBase - 0.15f) lin = vec3(0.28f, 0.16f, 0.07f) * wallLight;
        for (auto& w : kWin)
          if (x > w[0] && x < w[1] && y > kWinTop && y < kWinBot) {
            window = true;
            bool bar = std::fabs(x - (w[0] + w[1]) * 0.5f) < 0.008f || std::fabs(y - (kWinTop + kWinBot) * 0.5f) < 0.008f;
            lin = bar ? vec3(0.30f, 0.18f, 0.08f) * wallLight : mix3(sky.skyHorizon, sky.skyZenith, 0.5f) * 0.6f;
            if (bar) window = false;
          }
      }
      {
        // roof: a triangle over the walls with a little overhang
        float half = (kHx1 - kHx0) * 0.5f + 0.05f, mid = (kHx0 + kHx1) * 0.5f;
        float t = (y - kRoofTop) / (kWallTop - kRoofTop);
        if (t >= 0 && t <= 1.0f && std::fabs(x - mid) < half * t) {
          bool row = std::fmod(t * 5.0f, 1.0f) < 0.2f;
          lin = vec3(0.45f, 0.12f, 0.08f) * (row ? 0.7f : 1.0f) * (sky.ambient * 0.9f + sky.sunColor * std::max(0.0f, sky.sunDir.y) * 0.7f);
          scenery = true;
        }
        if (x > 0.37f && x < 0.43f && y > kRoofTop + 0.02f && y < kWallTop - 0.08f) {
          lin = vec3(0.36f, 0.34f, 0.33f) * wallLight;
          scenery = true;
        }
      }
      vec3 c = tone(lin * E);
      // the lamps inside: lit windows, their glow outside and the light they throw on the ground
      if (lampOn > 0) {
        if (window) c = mix3(c, warm, lampOn);
        else {
          float g = 0;
          for (auto& w : kWin) {
            float wx = (w[0] + w[1]) * 0.5f, wy = (kWinTop + kWinBot) * 0.5f;
            g += std::exp(-(sqr(x - wx) + sqr(y - wy)) / 0.006f) * 0.55f;
            if (!sky_ && !scenery) g += std::exp(-(sqr((x - wx) / 0.12f) + sqr((y - (kBase + 0.05f)) / 0.035f))) * 0.7f;
          }
          c += warm * (g * lampOn);
        }
      }
      if (sky_ && !scenery) {
        // the moon (its sunlit side: the phase), the sun, the stars
        bool hides = false;
        float mr = 0.075f;
        vec2 q((x - moonP.x) / mr, (y - moonP.y) / mr);
        float q2 = q.x * q.x + q.y * q.y;
        if (q2 < 1.0f) {
          hides = true;
          vec3 n(q.x, q.y, std::sqrt(1.0f - q2));
          if (n.x * moonSun.x + n.y * moonSun.y + n.z * moonSun.z > 0) {
            uint32_t hh = hashu((uint32_t)((int)(q.x * 4 + 8) * 31 + (int)(q.y * 4 + 8) * 977));
            vec3 mc = vec3(0.86f, 0.87f, 0.9f) * (0.75f + 0.25f * (float)(hh & 3) / 3.0f);
            c = mix3(mc, mix3(c, vec3(1, 1, 1), 0.5f * mc.x), sky.daylight);
          }
        }
        float ds = std::sqrt(sqr(x - sunP.x) + sqr(y - sunP.y));
        if (ds < 0.095f) {
          hides = true;
          c = mix3(vec3(1.0f, 0.55f, 0.22f), vec3(1.0f, 0.9f, 0.45f), smoothstepf(0.0f, 0.3f, sky.sunPos.y));
          if (ds > 0.07f) c = mix3(c, vec3(1, 1, 1), 0.25f);
        }
        const float starsOut = smoothstepf(-0.06f, -0.2f, sky.sunPos.y);  // (after twilight)
        if (!hides && starsOut > 0) {
          uint32_t hh = hashu((uint32_t)(i * 7919 + j * 104729));
          if (hh % 61 == 0) {
            float tw = 0.6f + 0.4f * std::sin((float)anim * 2.5f + (float)(hh >> 8));
            float s = starsOut * (1.0f - 0.6f * sky.moonBright) * tw * (0.4f + 0.6f * (float)((hh >> 16) & 7) / 7.0f);
            c = c + vec3(0.9f, 0.92f, 1.0f) * s;
          }
        }
      }
      // smoke from the chimney, drifting up
      for (int k = 0; k < 3; k++) {
        float s = std::fmod(smokeT + k / 3.0f, 1.0f);
        float sx = 0.40f + 0.06f * s + 0.015f * std::sin(s * 9.0f + k), sy = kRoofTop + 0.01f - 0.32f * s, sr = 0.022f + 0.03f * s;
        if (sqr(x - sx) + sqr(y - sy) < sr * sr) c = mix3(c, tone(vec3(0.55f, 0.55f, 0.57f) * landLight * E), 0.55f * (1.0f - s));
      }
      out = pack(c);
    }
}

bool TimeDial::draw(UI& ui, WidgetId wid, Rect r, double& time, int64_t& day) {
  const float sz = std::min(r.w, r.h);
  const Rect sq{r.cx() - sz * 0.5f, r.cy() - sz * 0.5f, sz, sz};
  const float cx = sq.cx(), cy = sq.cy(), R = sz * 0.5f;
  ui.hit(wid, sq);
  bool changed = false;
  if (Pointer* p = ui.owned(wid)) {
    float dx = p->x - cx, dy = p->y - cy;
    if (dx * dx + dy * dy > sqr(R * 0.12f)) {
      double nt = std::atan2(-dy, -dx) / (2 * PI) + 0.25;
      nt -= std::floor(nt);
      if (time > 0.75 && nt < 0.25) day++;        // dragged on past midnight: the next day
      else if (time < 0.25 && nt > 0.75) day--;   // and back
      if (nt != time) {
        time = nt;
        changed = true;
      }
    }
  }
  paint(time, (double)day + time, ui.time);
  glActiveTexture(GL_TEXTURE0);
  if (!tex_) {
    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glBindTexture(GL_TEXTURE_2D, tex_);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, px_.data());
  ui.d.image(sq, tex_);
  // the knob on the ring: a sun by day, a moon by night
  const double th = (time - 0.25) * 2 * PI;
  const float kr = R * 0.93f, kx = cx - (float)std::cos(th) * kr, ky = cy - (float)std::sin(th) * kr;
  SkyState s;
  s.compute((float)time, moonPhaseAt((double)day + time));
  const bool held = ui.owned(wid) != nullptr;
  ui.d.circle(kx, ky, R * (held ? 0.135f : 0.115f), ui.theme.border);
  ui.d.circle(kx, ky, R * (held ? 0.11f : 0.09f), s.daylight > 0.3f ? Color(255, 210, 80) : Color(214, 220, 236));
  return changed;
}
