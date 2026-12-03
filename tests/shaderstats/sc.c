// Compiles GLSL ES shader pairs on whatever GLES driver EGL loads and prints the driver's debug messages
// (with FD_MESA_DEBUG=shaderdb / PAN_MESA_DEBUG=shaderdb these are per-shader statistics).
// usage: sc name.vert name.frag [...]
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <stdlib.h>
static char* slurp(const char* p) {
  FILE* f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  char* b = malloc(n + 1); if (fread(b, 1, n, f) != (size_t)n) exit(1); b[n] = 0; fclose(f); return b;
}
static void GL_APIENTRY cb(GLenum src, GLenum type, GLuint id, GLenum sev, GLsizei len, const GLchar* msg, const void* u) {
  printf("  [%s] %s\n", (const char*)u, msg);
}
static GLuint comp(GLenum t, const char* path) {
  GLuint s = glCreateShader(t); const char* src = slurp(path);
  glShaderSource(s, 1, &src, NULL); glCompileShader(s);
  GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { char log[8192]; glGetShaderInfoLog(s, sizeof log, NULL, log); printf("COMPILE FAIL %s:\n%s\n", path, log); }
  return s;
}
int main(int argc, char** argv) {
  PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void*)eglGetProcAddress("eglGetPlatformDisplayEXT");
  EGLDisplay d = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
  if (!eglInitialize(d, NULL, NULL)) { printf("eglInitialize failed\n"); return 1; }
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint ca[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_CONTEXT_OPENGL_DEBUG, EGL_TRUE, EGL_NONE};
  EGLContext c = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
  if (!c || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) { printf("context failed 0x%x\n", eglGetError()); return 1; }
  printf("GL_RENDERER: %s\n", glGetString(GL_RENDERER));
  PFNGLDEBUGMESSAGECALLBACKKHRPROC dmc = (void*)eglGetProcAddress("glDebugMessageCallbackKHR");
  glEnable(GL_DEBUG_OUTPUT_KHR); glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR);
  for (int i = 1; i + 1 < argc; i += 2) {
    printf("== %s + %s\n", argv[i], argv[i + 1]);
    if (dmc) dmc(cb, argv[i + 1]);
    GLuint v = comp(GL_VERTEX_SHADER, argv[i]), f = comp(GL_FRAGMENT_SHADER, argv[i + 1]);
    GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[8192]; glGetProgramInfoLog(p, sizeof log, NULL, log); printf("LINK FAIL:\n%s\n", log); }
    glUseProgram(p);
    // every sampler on its own unit: mixed sampler types on one unit make draws invalid
    { GLint n = 0, unit = 0; glGetProgramiv(p, GL_ACTIVE_UNIFORMS, &n);
      for (GLint u = 0; u < n; u++) { char nm[256]; GLint sz; GLenum ty; glGetActiveUniform(p, u, sizeof nm, NULL, &sz, &ty, nm);
        if (ty == GL_SAMPLER_2D || ty == GL_UNSIGNED_INT_SAMPLER_2D || ty == GL_SAMPLER_2D_ARRAY || ty == GL_INT_SAMPLER_2D || ty == GL_SAMPLER_3D)
          glUniform1i(glGetUniformLocation(p, nm), unit++); } }
    // a draw makes drivers that compile lazily build the real variant
    GLuint vao; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    GLuint fb, tex; glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glViewport(0, 0, 64, 64); glDrawArrays(GL_TRIANGLES, 0, 3); printf("  draw error 0x%x\n", glGetError()); unsigned char px[4]; glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); glFinish();
  }
  return 0;
}
