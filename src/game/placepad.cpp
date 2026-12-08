#include "game/placepad.h"
#include <cmath>
#include <algorithm>
#include <cstring>

void PlacePad::resetTurn() {
  float I[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  memcpy(R, I, sizeof R);
  mirror = false;
}
void PlacePad::resetAll() {
  resetTurn();
  size = 16;
  off[0] = off[1] = off[2] = 0;
  fixed = false;
}
bool PlacePad::turnIsIdentity() const {
  if (mirror) return false;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      if (std::fabs(R[i][j] - (i == j ? 1.0f : 0.0f)) > 1e-4f) return false;
  return true;
}
bool PlacePad::identity() const { return turnIsIdentity() && size == 16 && !off[0] && !off[1] && !off[2]; }

// keeps R a rotation after many small turns (Gram-Schmidt on its columns)
static void orthonormalize(float R[3][3]) {
  vec3 c0(R[0][0], R[1][0], R[2][0]), c1(R[0][1], R[1][1], R[2][1]);
  c0 = normalize(c0);
  c1 = normalize(c1 - c0 * dot(c0, c1));
  vec3 c2 = cross(c0, c1);
  for (int i = 0; i < 3; i++) { R[i][0] = c0[i]; R[i][1] = c1[i]; R[i][2] = c2[i]; }
  // quarter turns land exactly
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      float& v = R[i][j];
      if (std::fabs(v) < 1e-5f) v = 0;
      else if (std::fabs(std::fabs(v) - 1) < 1e-5f) v = v > 0 ? 1.0f : -1.0f;
    }
}
static void mul(const float a[3][3], const float b[3][3], float o[3][3]) {
  float t[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
  memcpy(o, t, sizeof t);
}

void PlacePad::turn(ivec3 axis, float deg) {
  vec3 a((float)axis.x, (float)axis.y, (float)axis.z);
  // whole multiples of 90 degrees come out exact
  float rad = deg * PI / 180.0f;
  float c = std::cos(rad), s = std::sin(rad);
  float q = std::fmod(std::fabs(deg), 90.0f);
  if (q < 1e-4f || 90.0f - q < 1e-4f) { c = std::round(c); s = std::round(s); }
  float T[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) T[i][j] = (i == j ? c : 0.0f) + (1 - c) * a[i] * a[j];
  T[0][1] -= s * a.z; T[0][2] += s * a.y;
  T[1][0] += s * a.z; T[1][2] -= s * a.x;
  T[2][0] -= s * a.y; T[2][1] += s * a.x;
  mul(T, R, R);
  orthonormalize(R);
}

// the whole transform is R * Mx^mirror; mirroring it in the world, S * R * Mx^m, is R' * Mx^(1-m) with
// R' = S * R * Mx (a rotation again: two mirrors)
void PlacePad::flip(ivec3 axis) {
  float S[3][3], Mx[3][3] = {{-1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  int a[3] = {axis.x, axis.y, axis.z};
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) S[i][j] = (i == j ? 1.0f : 0.0f) - 2.0f * a[i] * a[j];
  mul(S, R, R);
  mul(R, Mx, R);
  orthonormalize(R);
  mirror = !mirror;
}

Xform PlacePad::build(const float R[3][3], bool mirror, int size, const int off[3], int maxSize, int maxOff) {
  float m00 = R[0][0], m11 = R[1][1], m22 = R[2][2];
  float w, x, y, z;
  float tr = m00 + m11 + m22;
  if (tr > 0) {
    float S = std::sqrt(tr + 1) * 2;
    w = 0.25f * S; x = (R[2][1] - R[1][2]) / S; y = (R[0][2] - R[2][0]) / S; z = (R[1][0] - R[0][1]) / S;
  } else if (m00 > m11 && m00 > m22) {
    float S = std::sqrt(1 + m00 - m11 - m22) * 2;
    w = (R[2][1] - R[1][2]) / S; x = 0.25f * S; y = (R[0][1] + R[1][0]) / S; z = (R[0][2] + R[2][0]) / S;
  } else if (m11 > m22) {
    float S = std::sqrt(1 + m11 - m00 - m22) * 2;
    w = (R[0][2] - R[2][0]) / S; x = (R[0][1] + R[1][0]) / S; y = 0.25f * S; z = (R[1][2] + R[2][1]) / S;
  } else {
    float S = std::sqrt(1 + m22 - m00 - m11) * 2;
    w = (R[1][0] - R[0][1]) / S; x = (R[0][2] + R[2][0]) / S; y = (R[1][2] + R[2][1]) / S; z = 0.25f * S;
  }
  // one sign for each turn (q and -q are the same), so equal turns intern as one
  float v[4] = {x, y, z, w};
  int lead = 3;
  if (std::fabs(w) < 1e-6f) lead = std::fabs(x) > 1e-6f ? 0 : std::fabs(y) > 1e-6f ? 1 : 2;
  if (v[lead] < 0)
    for (float& c : v) c = -c;
  Xform X;
  for (int i = 0; i < 4; i++) X.q[i] = (int16_t)std::clamp((int)std::lround(v[i] * 32767.0f), -32767, 32767);
  X.mirror = mirror ? 1 : 0;
  X.size = (uint8_t)std::clamp(size, 1, std::min(maxSize, 255));
  if (maxSize <= kMaxSize) X.size = (uint8_t)std::max<int>(X.size, PlacePad::kMinSize);
  for (int i = 0; i < 3; i++) X.off[i] = (int8_t)std::clamp(off[i], -std::min(maxOff, 127), std::min(maxOff, 127));
  return X;
}

Xform PlacePad::xform() const { return build(R, mirror, size, off); }

// The whole linear map in your frame is L = R Mx (Mx: the model's x mirrored, when mirror is on). In the block's frame
// it is C L C^T with C = block^T you (both integer turns), written again as R' Mx; offsets go the same way, C off.
Xform PlacePad::xformIn(const Orientation& block, const Orientation& you) const {
  float C[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      C[i][j] = (float)(block.m[0][i] * you.m[0][j] + block.m[1][i] * you.m[1][j] + block.m[2][i] * you.m[2][j]);
  float L[3][3], T[3][3], Rb[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) L[i][j] = R[i][j] * (mirror && j == 0 ? -1.0f : 1.0f);
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) T[i][j] = C[i][0] * L[0][j] + C[i][1] * L[1][j] + C[i][2] * L[2][j];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      float v = T[i][0] * C[j][0] + T[i][1] * C[j][1] + T[i][2] * C[j][2];  // (T C^T)
      Rb[i][j] = v * (mirror && j == 0 ? -1.0f : 1.0f);
    }
  int o[3];
  for (int i = 0; i < 3; i++) o[i] = (int)std::lround(C[i][0] * off[0] + C[i][1] * off[1] + C[i][2] * off[2]);
  return build(Rb, mirror, size, o);
}

ivec3 PlacePad::forwardAxis(vec3 f) {
  if (std::fabs(f.x) > std::fabs(f.z)) return ivec3(f.x > 0 ? 1 : -1, 0, 0);
  return ivec3(0, 0, f.z > 0 ? 1 : -1);
}
ivec3 PlacePad::rightAxis(vec3 f) {
  ivec3 a = forwardAxis(f);
  return ivec3(-a.z, 0, a.x);  // forward x up
}

void PlacePad::write(ByteWriter& w) const {
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) w.f32(R[i][j]);
  w.u8(mirror);
  w.u16((uint16_t)step);
  w.u16((uint16_t)size);
  for (int i = 0; i < 3; i++) w.u8((uint8_t)(int8_t)off[i]);
  w.u8(fixed ? 1 : 0);  // (added later: older saves end before it)
}
void PlacePad::read(ByteReader& r) {
  PlacePad p;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) p.R[i][j] = r.f32();
  p.mirror = r.u8() != 0;
  p.step = std::clamp<int>(r.u16(), 1, 180);
  p.size = std::clamp<int>(r.u16(), kMinSize, kMaxSize);
  for (int i = 0; i < 3; i++) p.off[i] = std::clamp<int>((int8_t)r.u8(), -kMaxOff, kMaxOff);
  if (r.err) return;
  if (r.pos < r.n) p.fixed = (r.u8() & 1) != 0;
  orthonormalize(p.R);
  *this = p;
}
