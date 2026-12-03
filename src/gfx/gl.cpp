#include "gfx/gl.h"
#include "core/util.h"
#include <string>
#include <vector>

#define TV_DEF(ret, name, args) PFN_##name tv_##name = nullptr;
TV_GL_FUNCS(TV_DEF)
#undef TV_DEF

bool g_glES = false;
int g_shaderErrors = 0;

bool glLoadFunctions(void* (*getProc)(const char*)) {
  bool ok = true;
#define TV_LOAD(ret, name, args)                                   \
  tv_##name = (PFN_##name)getProc(#name);                          \
  if (!tv_##name) { logError("GL function missing: %s", #name); ok = false; }
  TV_GL_FUNCS(TV_LOAD)
#undef TV_LOAD
  return ok;
}

static GLuint compile(GLenum type, const char* name, const char* src) {
  std::string full;
  if (g_glES)
    full = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2D;\nprecision mediump sampler2DArray;\n";
  else
    full = "#version 330 core\n";
  full += src;
  GLuint s = glCreateShader(type);
  const char* p = full.c_str();
  glShaderSource(s, 1, &p, nullptr);
  glCompileShader(s);
  GLint okc = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &okc);
  if (!okc) {
    GLint len = 0;
    glGetShaderiv(s, GL_INFO_LOG_LENGTH, &len);
    std::vector<char> log((size_t)len + 1);
    glGetShaderInfoLog(s, len, nullptr, log.data());
    logError("Shader '%s' (%s) compile error:\n%s", name, type == GL_VERTEX_SHADER ? "vs" : "fs", log.data());
    g_shaderErrors++;
    glDeleteShader(s);
    return 0;
  }
  return s;
}

GLuint glCompileProgram(const char* name, const char* vs, const char* fs) {
  GLuint v = compile(GL_VERTEX_SHADER, name, vs);
  GLuint f = compile(GL_FRAGMENT_SHADER, name, fs);
  if (!v || !f) return 0;
  GLuint p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    GLint len = 0;
    glGetProgramiv(p, GL_INFO_LOG_LENGTH, &len);
    std::vector<char> log((size_t)len + 1);
    glGetProgramInfoLog(p, len, nullptr, log.data());
    logError("Program '%s' link error:\n%s", name, log.data());
    g_shaderErrors++;
    glDeleteProgram(p);
    return 0;
  }
  return p;
}
