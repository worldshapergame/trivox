#include "gfx/gl.h"
#include "core/util.h"
#include <string>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define TV_DEF(ret, name, args) PFN_##name tv_##name = nullptr;
TV_GL_FUNCS(TV_DEF)
#undef TV_DEF

bool g_glES = false;
GLOptional g_glx;

void glLoadOptional(void* (*getProc)(const char*), bool (*hasExt)(const char*)) {
  g_glx = GLOptional();
  g_glx.invalidateFramebuffer = (decltype(g_glx.invalidateFramebuffer))getProc("glInvalidateFramebuffer");
  g_glx.depthRangef = (decltype(g_glx.depthRangef))getProc("glDepthRangef");
  if (!g_glES) g_glx.depthRange = (decltype(g_glx.depthRange))getProc("glDepthRange");
  {
    GLint maj = 0, mnr = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &maj);
    glGetIntegerv(GL_MINOR_VERSION, &mnr);
    while (glGetError() != GL_NO_ERROR) {}
    g_glx.glVersion = maj * 10 + mnr;
  }
  if (!g_glES) {
    g_glx.dispatchCompute = (decltype(g_glx.dispatchCompute))getProc("glDispatchCompute");
    g_glx.memoryBarrier = (decltype(g_glx.memoryBarrier))getProc("glMemoryBarrier");
    g_glx.bindBufferBase = (decltype(g_glx.bindBufferBase))getProc("glBindBufferBase");
    g_glx.fenceSync = (decltype(g_glx.fenceSync))getProc("glFenceSync");
    g_glx.clientWaitSync = (decltype(g_glx.clientWaitSync))getProc("glClientWaitSync");
    g_glx.deleteSync = (decltype(g_glx.deleteSync))getProc("glDeleteSync");
    g_glx.getBufferSubData = (decltype(g_glx.getBufferSubData))getProc("glGetBufferSubData");
  }
  if (g_glES && !hasExt("GL_EXT_disjoint_timer_query")) return;
  g_glx.genQueries = (decltype(g_glx.genQueries))getProc("glGenQueries");
  g_glx.deleteQueries = (decltype(g_glx.deleteQueries))getProc("glDeleteQueries");
  g_glx.beginQuery = (decltype(g_glx.beginQuery))getProc("glBeginQuery");
  g_glx.endQuery = (decltype(g_glx.endQuery))getProc("glEndQuery");
  g_glx.getQueryObjectuiv = (decltype(g_glx.getQueryObjectuiv))getProc("glGetQueryObjectuiv");
  g_glx.getQueryObjectui64v = (decltype(g_glx.getQueryObjectui64v))getProc(g_glES ? "glGetQueryObjectui64vEXT" : "glGetQueryObjectui64v");
  if (g_glES) {  // the extension's own names, for drivers that only export those
    if (!g_glx.genQueries) g_glx.genQueries = (decltype(g_glx.genQueries))getProc("glGenQueriesEXT");
    if (!g_glx.deleteQueries) g_glx.deleteQueries = (decltype(g_glx.deleteQueries))getProc("glDeleteQueriesEXT");
    if (!g_glx.beginQuery) g_glx.beginQuery = (decltype(g_glx.beginQuery))getProc("glBeginQueryEXT");
    if (!g_glx.endQuery) g_glx.endQuery = (decltype(g_glx.endQuery))getProc("glEndQueryEXT");
    if (!g_glx.getQueryObjectuiv) g_glx.getQueryObjectuiv = (decltype(g_glx.getQueryObjectuiv))getProc("glGetQueryObjectuivEXT");
  }
}
static const char* kESHeader = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2D;\nprecision mediump sampler2DArray;\n";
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
    full = kESHeader;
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

// TRIVOX_DUMP_SHADERS=dir writes every program's full GLSL ES source (for offline mobile-GPU compilers)
static void dumpShader(const char* name, const char* stage, const char* src) {
  const char* dir = getenv("TRIVOX_DUMP_SHADERS");
  if (!dir || !*dir) return;
  std::string full = kESHeader;
  full += src;
  std::string path = std::string(dir) + "/" + name + "." + stage;
  if (FILE* f = fopen(path.c_str(), "wb")) { fwrite(full.data(), 1, full.size(), f); fclose(f); }
}

GLuint glCompileCompute(const char* name, const char* src) {
  std::string full = "#version 430 core\n";
  full += src;
  GLuint s = glCreateShader(GL_COMPUTE_SHADER);
  const char* p = full.c_str();
  glShaderSource(s, 1, &p, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    GLint len = 0;
    glGetShaderiv(s, GL_INFO_LOG_LENGTH, &len);
    std::vector<char> log((size_t)len + 1);
    glGetShaderInfoLog(s, len, nullptr, log.data());
    logError("Compute shader '%s' compile error:\n%s", name, log.data());
    glDeleteShader(s);
    return 0;
  }
  GLuint prog = glCreateProgram();
  glAttachShader(prog, s);
  glLinkProgram(prog);
  glDeleteShader(s);
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    GLint len = 0;
    glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
    std::vector<char> log((size_t)len + 1);
    glGetProgramInfoLog(prog, len, nullptr, log.data());
    logError("Compute program '%s' link error:\n%s", name, log.data());
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

GLuint glCompileProgram(const char* name, const char* vs, const char* fs) {
  dumpShader(name, "vert", vs);
  dumpShader(name, "frag", fs);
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
