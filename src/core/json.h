#pragma once
// Minimal JSON value + parser + writer (enough for settings, world.json, mod.json).
#include <string>
#include <vector>
#include <map>
#include <memory>

struct Json {
  enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::map<std::string, Json> o;

  Json() = default;
  Json(bool v) : type(Bool), b(v) {}
  Json(int v) : type(Num), n(v) {}
  Json(double v) : type(Num), n(v) {}
  Json(float v) : type(Num), n(v) {}
  Json(const char* v) : type(Str), s(v) {}
  Json(const std::string& v) : type(Str), s(v) {}
  static Json array() { Json j; j.type = Arr; return j; }
  static Json object() { Json j; j.type = Obj; return j; }

  bool isNull() const { return type == Null; }
  const Json& operator[](const std::string& k) const;
  Json& operator[](const std::string& k) { if (type != Obj) { type = Obj; } return o[k]; }
  const Json& operator[](size_t i) const;
  void push(const Json& v) { if (type != Arr) type = Arr; a.push_back(v); }
  size_t size() const { return type == Arr ? a.size() : (type == Obj ? o.size() : 0); }
  bool has(const std::string& k) const { return type == Obj && o.count(k); }

  double num(double def = 0) const { return type == Num ? n : (type == Bool ? (b ? 1 : 0) : def); }
  int i(int def = 0) const { return type == Num ? (int)n : def; }
  bool boolean(bool def = false) const { return type == Bool ? b : (type == Num ? n != 0 : def); }
  std::string str(const std::string& def = "") const { return type == Str ? s : def; }

  std::string dump(int indent = 2) const;
  static Json parse(const std::string& text, bool* ok = nullptr);
};
