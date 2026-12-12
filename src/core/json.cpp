#include <cstring>
#include "core/json.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>

static const Json kNull;
const Json& Json::operator[](const std::string& k) const {
  if (type != Obj) return kNull;
  auto it = o.find(k);
  return it == o.end() ? kNull : it->second;
}
const Json& Json::operator[](size_t i) const { return (type == Arr && i < a.size()) ? a[i] : kNull; }

static void esc(std::string& out, const std::string& s) {
  out += '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += (char)c;
    }
  }
  out += '"';
}

static void dumpRec(const Json& j, std::string& out, int indent, int depth) {
  auto nl = [&](int d) { if (indent > 0) { out += '\n'; out.append((size_t)(d * indent), ' '); } };
  switch (j.type) {
    case Json::Null: out += "null"; break;
    case Json::Bool: out += j.b ? "true" : "false"; break;
    case Json::Num: {
      char b[64];
      if (std::floor(j.n) == j.n && std::fabs(j.n) < 1e15) snprintf(b, sizeof b, "%.0f", j.n);
      else snprintf(b, sizeof b, "%.9g", j.n);
      out += b;
      break;
    }
    case Json::Str: esc(out, j.s); break;
    case Json::Arr: {
      out += '[';
      for (size_t i = 0; i < j.a.size(); i++) { if (i) out += ','; nl(depth + 1); dumpRec(j.a[i], out, indent, depth + 1); }
      if (!j.a.empty()) nl(depth);
      out += ']';
      break;
    }
    case Json::Obj: {
      out += '{';
      bool first = true;
      for (auto& kv : j.o) {
        if (!first) out += ',';
        first = false;
        nl(depth + 1);
        esc(out, kv.first);
        out += indent > 0 ? ": " : ":";
        dumpRec(kv.second, out, indent, depth + 1);
      }
      if (!j.o.empty()) nl(depth);
      out += '}';
      break;
    }
  }
}
std::string Json::dump(int indent) const { std::string s; dumpRec(*this, s, indent, 0); return s; }

namespace {
struct Parser {
  const std::string& t; size_t p = 0; bool ok = true;
  void ws() { while (p < t.size() && (t[p] == ' ' || t[p] == '\n' || t[p] == '\r' || t[p] == '\t')) p++; }
  bool lit(const char* s) { size_t l = strlen(s); if (t.compare(p, l, s) == 0) { p += l; return true; } return false; }
  static void utf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
    else {
      o += (char)(0xF0 | (cp >> 18));
      o += (char)(0x80 | ((cp >> 12) & 63));
      o += (char)(0x80 | ((cp >> 6) & 63));
      o += (char)(0x80 | (cp & 63));
    }
  }
  std::string str() {
    std::string o;
    p++;  // opening quote
    while (p < t.size() && t[p] != '"') {
      char c = t[p++];
      if (c == '\\' && p < t.size()) {
        char e = t[p++];
        switch (e) {
          case 'n': o += '\n'; break;
          case 't': o += '\t'; break;
          case 'r': o += '\r'; break;
          case 'b': o += '\b'; break;
          case 'f': o += '\f'; break;
          case 'u': {
            unsigned cp = (unsigned)strtoul(t.substr(p, 4).c_str(), nullptr, 16);
            p += 4;
            // a pair of UTF-16 halves (\ud83d\ude00): one character beyond the first 65,536
            if (cp >= 0xD800 && cp < 0xDC00 && p + 6 <= t.size() && t[p] == '\\' && t[p + 1] == 'u') {
              unsigned lo = (unsigned)strtoul(t.substr(p + 2, 4).c_str(), nullptr, 16);
              if (lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                p += 6;
              }
            }
            utf8(o, cp);
            break;
          }
          default: o += e;
        }
      } else o += c;
    }
    p++;
    return o;
  }
  Json val() {
    ws();
    if (p >= t.size()) { ok = false; return {}; }
    char c = t[p];
    if (c == '{') {
      Json j = Json::object(); p++; ws();
      if (p < t.size() && t[p] == '}') { p++; return j; }
      while (ok && p < t.size()) {
        ws();
        if (t[p] != '"') { ok = false; break; }
        std::string k = str(); ws();
        if (p >= t.size() || t[p] != ':') { ok = false; break; }
        p++;
        j.o[k] = val(); ws();
        if (p < t.size() && t[p] == ',') { p++; continue; }
        if (p < t.size() && t[p] == '}') { p++; break; }
        ok = false;
      }
      return j;
    }
    if (c == '[') {
      Json j = Json::array(); p++; ws();
      if (p < t.size() && t[p] == ']') { p++; return j; }
      while (ok && p < t.size()) {
        j.a.push_back(val()); ws();
        if (p < t.size() && t[p] == ',') { p++; continue; }
        if (p < t.size() && t[p] == ']') { p++; break; }
        ok = false;
      }
      return j;
    }
    if (c == '"') return Json(str());
    if (lit("true")) return Json(true);
    if (lit("false")) return Json(false);
    if (lit("null")) return Json();
    char* end = nullptr;
    double d = strtod(t.c_str() + p, &end);
    if (end == t.c_str() + p) { ok = false; return {}; }
    p = (size_t)(end - t.c_str());
    return Json(d);
  }
};
}  // namespace

Json Json::parse(const std::string& text, bool* ok) {
  Parser ps{text};
  Json j = ps.val();
  if (ok) *ok = ps.ok;
  return j;
}
