#pragma once
// Deterministic gradient noise. Uses only + - * / and floor so results are bit-identical on
// every platform (the engine is compiled with -ffp-contract=off and without fast-math).
#include <cstdint>
#include "core/util.h"

class Noise {
 public:
  Noise() { seed(0); }
  explicit Noise(uint64_t s) { seed(s); }
  void seed(uint64_t s) {
    Rng r(s);
    for (int i = 0; i < 256; i++) perm_[i] = (uint8_t)i;
    for (int i = 255; i > 0; i--) { int j = (int)(r.nextu() % (uint32_t)(i + 1)); uint8_t t = perm_[i]; perm_[i] = perm_[j]; perm_[j] = t; }
    for (int i = 0; i < 256; i++) perm_[256 + i] = perm_[i];
  }
  // 2D Perlin, range approx [-1,1]
  double n2(double x, double y) const {
    int xi = fl(x), yi = fl(y);
    double xf = x - xi, yf = y - yi;
    int X = xi & 255, Y = yi & 255;
    double u = fade(xf), v = fade(yf);
    int aa = perm_[perm_[X] + Y], ab = perm_[perm_[X] + Y + 1], ba = perm_[perm_[X + 1] + Y], bb = perm_[perm_[X + 1] + Y + 1];
    double x1 = lerp(g2(aa, xf, yf), g2(ba, xf - 1, yf), u);
    double x2 = lerp(g2(ab, xf, yf - 1), g2(bb, xf - 1, yf - 1), u);
    return lerp(x1, x2, v) * 1.41;
  }
  // 3D Perlin, range approx [-1,1]
  double n3(double x, double y, double z) const {
    int xi = fl(x), yi = fl(y), zi = fl(z);
    double xf = x - xi, yf = y - yi, zf = z - zi;
    int X = xi & 255, Y = yi & 255, Z = zi & 255;
    double u = fade(xf), v = fade(yf), w = fade(zf);
    int A = perm_[X] + Y, AA = perm_[A] + Z, AB = perm_[A + 1] + Z;
    int B = perm_[X + 1] + Y, BA = perm_[B] + Z, BB = perm_[B + 1] + Z;
    double r = lerp(lerp(lerp(g3(perm_[AA], xf, yf, zf), g3(perm_[BA], xf - 1, yf, zf), u),
                         lerp(g3(perm_[AB], xf, yf - 1, zf), g3(perm_[BB], xf - 1, yf - 1, zf), u), v),
                    lerp(lerp(g3(perm_[AA + 1], xf, yf, zf - 1), g3(perm_[BA + 1], xf - 1, yf, zf - 1), u),
                         lerp(g3(perm_[AB + 1], xf, yf - 1, zf - 1), g3(perm_[BB + 1], xf - 1, yf - 1, zf - 1), u), v),
                    w);
    return r * 1.1;
  }
  double fbm2(double x, double y, int oct, double lac = 2.0, double gain = 0.5) const {
    double s = 0, a = 1, norm = 0;
    for (int i = 0; i < oct; i++) { s += a * n2(x + i * 17.31, y - i * 9.73); norm += a; a *= gain; x *= lac; y *= lac; }
    return s / norm;
  }
  double fbm3(double x, double y, double z, int oct, double lac = 2.0, double gain = 0.5) const {
    double s = 0, a = 1, norm = 0;
    for (int i = 0; i < oct; i++) { s += a * n3(x + i * 17.31, y + i * 3.17, z - i * 9.73); norm += a; a *= gain; x *= lac; y *= lac; z *= lac; }
    return s / norm;
  }
  double ridged2(double x, double y, int oct) const {
    double s = 0, a = 1, norm = 0;
    for (int i = 0; i < oct; i++) {
      double v = 1.0 - abs_(n2(x + i * 31.7, y + i * 11.3));
      s += a * v * v; norm += a; a *= 0.5; x *= 2; y *= 2;
    }
    return s / norm;
  }

 private:
  uint8_t perm_[512];
  static int fl(double v) { int i = (int)v; return v < (double)i ? i - 1 : i; }
  static double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }
  static double lerp(double a, double b, double t) { return a + t * (b - a); }
  static double abs_(double v) { return v < 0 ? -v : v; }
  static double g2(int h, double x, double y) {
    switch (h & 7) {
      case 0: return x + y; case 1: return -x + y; case 2: return x - y; case 3: return -x - y;
      case 4: return x; case 5: return -x; case 6: return y; default: return -y;
    }
  }
  static double g3(int h, double x, double y, double z) {
    int hh = h & 15;
    double u = hh < 8 ? x : y, v = hh < 4 ? y : (hh == 12 || hh == 14 ? x : z);
    return ((hh & 1) ? -u : u) + ((hh & 2) ? -v : v);
  }
};
