#pragma once
// Small vector/matrix library. Units: 1 world unit = 1 voxel = 1/3 meter.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>

constexpr float PI = 3.14159265358979f;
constexpr int VOXELS_PER_METER = 3;

struct vec2 {
  float x = 0, y = 0;
  vec2() = default;
  constexpr vec2(float x_, float y_) : x(x_), y(y_) {}
  vec2 operator+(vec2 o) const { return {x + o.x, y + o.y}; }
  vec2 operator-(vec2 o) const { return {x - o.x, y - o.y}; }
  vec2 operator*(float s) const { return {x * s, y * s}; }
  float len() const { return std::sqrt(x * x + y * y); }
};

struct vec3 {
  float x = 0, y = 0, z = 0;
  vec3() = default;
  constexpr vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
  vec3 operator+(vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
  vec3 operator-(vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
  vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
  vec3 operator*(vec3 o) const { return {x * o.x, y * o.y, z * o.z}; }
  vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
  vec3 operator-() const { return {-x, -y, -z}; }
  vec3& operator+=(vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
  vec3& operator-=(vec3 o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
  vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
  float operator[](int i) const { return (&x)[i]; }
  float& operator[](int i) { return (&x)[i]; }
};
inline float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline vec3 cross(vec3 a, vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(vec3 a) { return std::sqrt(dot(a, a)); }
inline vec3 normalize(vec3 a) { float l = length(a); return l > 1e-12f ? a / l : vec3(0, 0, 0); }
inline vec3 lerp(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float smoothstepf(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }

struct vec4 {
  float x = 0, y = 0, z = 0, w = 0;
  vec4() = default;
  constexpr vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
  vec4(vec3 v, float w_) : x(v.x), y(v.y), z(v.z), w(w_) {}
  vec3 xyz() const { return {x, y, z}; }
};

// unit quaternions (x, y, z, w) as vec4. qrot of the zero quaternion leaves v as it is (shaders rely on it)
inline vec3 qrot(vec4 q, vec3 v) {
  vec3 u(q.x, q.y, q.z);
  vec3 t = cross(u, v) * 2.0f;
  return v + t * q.w + cross(u, t);
}
inline vec4 qinv(vec4 q) { return {-q.x, -q.y, -q.z, q.w}; }
inline vec4 qmul(vec4 a, vec4 b) {  // a after b
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline vec4 qaxis(vec3 axis, float rad) {
  vec3 a = axis * (std::sin(rad * 0.5f) / std::max(1e-12f, std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z)));
  return {a.x, a.y, a.z, std::cos(rad * 0.5f)};
}
inline vec4 qnorm(vec4 q) {
  float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (l < 1e-12f) return {0, 0, 0, 1};
  q = {q.x / l, q.y / l, q.z / l, q.w / l};
  if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};  // one sign for each turn
  return q;
}
inline bool qidentity(vec4 q, float eps = 1e-4f) { return std::fabs(q.x) < eps && std::fabs(q.y) < eps && std::fabs(q.z) < eps; }

struct ivec3 {
  int x = 0, y = 0, z = 0;
  ivec3() = default;
  constexpr ivec3(int x_, int y_, int z_) : x(x_), y(y_), z(z_) {}
  ivec3 operator+(ivec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
  ivec3 operator-(ivec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
  ivec3 operator*(int s) const { return {x * s, y * s, z * s}; }
  bool operator==(const ivec3& o) const { return x == o.x && y == o.y && z == o.z; }
  bool operator!=(const ivec3& o) const { return !(*this == o); }
  int operator[](int i) const { return (&x)[i]; }
  int& operator[](int i) { return (&x)[i]; }
  vec3 f() const { return {(float)x, (float)y, (float)z}; }
};
struct IVec3Hash {
  size_t operator()(const ivec3& v) const {
    uint64_t h = (uint64_t)(uint32_t)v.x * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t)(uint32_t)v.y * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
    h ^= (uint64_t)(uint32_t)v.z * 0x165667B19E3779F9ull + (h << 6) + (h >> 2);
    return (size_t)h;
  }
};
inline int floordiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }
inline int floormod(int a, int b) { int m = a % b; return m < 0 ? m + b : m; }
inline int ifloor(float f) { int i = (int)f; return (f < (float)i) ? i - 1 : i; }
inline int ifloor(double f) { int i = (int)f; return (f < (double)i) ? i - 1 : i; }

// Column-major 4x4 matrix (OpenGL convention).
struct mat4 {
  float m[16];
  static mat4 identity() { mat4 r{}; std::memset(r.m, 0, sizeof r.m); r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
  float& operator()(int row, int col) { return m[col * 4 + row]; }
  float operator()(int row, int col) const { return m[col * 4 + row]; }
  mat4 operator*(const mat4& b) const {
    mat4 r;
    for (int c = 0; c < 4; c++)
      for (int rr = 0; rr < 4; rr++) {
        float s = 0;
        for (int k = 0; k < 4; k++) s += (*this)(rr, k) * b(k, c);
        r(rr, c) = s;
      }
    return r;
  }
  vec4 operator*(vec4 v) const {
    return {m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12] * v.w, m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13] * v.w,
            m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] * v.w, m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15] * v.w};
  }
  static mat4 perspective(float fovyRad, float aspect, float znear, float zfar) {
    mat4 r{}; std::memset(r.m, 0, sizeof r.m);
    float f = 1.0f / std::tan(fovyRad / 2);
    r(0, 0) = f / aspect; r(1, 1) = f;
    r(2, 2) = (zfar + znear) / (znear - zfar); r(2, 3) = 2 * zfar * znear / (znear - zfar);
    r(3, 2) = -1;
    return r;
  }
  static mat4 ortho(float l, float rr, float b, float t, float n, float f) {
    mat4 r = identity();
    r(0, 0) = 2 / (rr - l); r(1, 1) = 2 / (t - b); r(2, 2) = -2 / (f - n);
    r(0, 3) = -(rr + l) / (rr - l); r(1, 3) = -(t + b) / (t - b); r(2, 3) = -(f + n) / (f - n);
    return r;
  }
  static mat4 translate(vec3 t) { mat4 r = identity(); r(0, 3) = t.x; r(1, 3) = t.y; r(2, 3) = t.z; return r; }
  static mat4 scale(vec3 s) { mat4 r = identity(); r(0, 0) = s.x; r(1, 1) = s.y; r(2, 2) = s.z; return r; }
  static mat4 rotateY(float a) { mat4 r = identity(); float c = std::cos(a), s = std::sin(a); r(0, 0) = c; r(0, 2) = s; r(2, 0) = -s; r(2, 2) = c; return r; }
  static mat4 rotateX(float a) { mat4 r = identity(); float c = std::cos(a), s = std::sin(a); r(1, 1) = c; r(1, 2) = -s; r(2, 1) = s; r(2, 2) = c; return r; }
  static mat4 lookDir(vec3 eye, vec3 fwd, vec3 up) {
    vec3 f = normalize(fwd), s = normalize(cross(f, up)), u = cross(s, f);
    mat4 r = identity();
    r(0, 0) = s.x; r(0, 1) = s.y; r(0, 2) = s.z;
    r(1, 0) = u.x; r(1, 1) = u.y; r(1, 2) = u.z;
    r(2, 0) = -f.x; r(2, 1) = -f.y; r(2, 2) = -f.z;
    r(0, 3) = -dot(s, eye); r(1, 3) = -dot(u, eye); r(2, 3) = dot(f, eye);
    return r;
  }
  mat4 inverse() const;
};

inline mat4 mat4::inverse() const {
  const float* a = m;
  float inv[16];
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  mat4 r;
  float id = det != 0 ? 1.0f / det : 0;
  for (int i = 0; i < 16; i++) r.m[i] = inv[i] * id;
  return r;
}

// Frustum culling with 6 planes extracted from a view-projection matrix.
struct Frustum {
  vec4 p[6];
  void fromMatrix(const mat4& vp) {
    auto row = [&](int r) { return vec4(vp(r, 0), vp(r, 1), vp(r, 2), vp(r, 3)); };
    vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    auto add = [](vec4 a, vec4 b) { return vec4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); };
    auto sub = [](vec4 a, vec4 b) { return vec4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w); };
    p[0] = add(r3, r0); p[1] = sub(r3, r0); p[2] = add(r3, r1);
    p[3] = sub(r3, r1); p[4] = add(r3, r2); p[5] = sub(r3, r2);
  }
  bool boxVisible(vec3 mn, vec3 mx) const {
    for (auto& pl : p) {
      vec3 v(pl.x >= 0 ? mx.x : mn.x, pl.y >= 0 ? mx.y : mn.y, pl.z >= 0 ? mx.z : mn.z);
      if (pl.x * v.x + pl.y * v.y + pl.z * v.z + pl.w < 0) return false;
    }
    return true;
  }
};

// 6 axis directions, index = face id.  0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z
constexpr ivec3 DIRS[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
inline int oppositeFace(int f) { return f ^ 1; }
