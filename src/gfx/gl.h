#pragma once
// Self-contained loader for the OpenGL ES 3.0 / OpenGL 3.3 core subset used by the engine.
// Same code on Android (GLES3), Windows and Linux (GL 3.3 core).
#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define TVGLAPI __stdcall
#else
#define TVGLAPI
#endif

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned char GLubyte;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_ZERO 0
#define GL_ONE 1
#define GL_NO_ERROR 0
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_POINTS 0x0000
#define GL_LINES 0x0001
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_LESS 0x0201
#define GL_LEQUAL 0x0203
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_FRONT 0x0404
#define GL_BACK 0x0405
#define GL_CW 0x0900
#define GL_CCW 0x0901
#define GL_CULL_FACE 0x0B44
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_TEXTURE_2D 0x0DE1
#define GL_BYTE 0x1400
#define GL_UNSIGNED_BYTE 0x1401
#define GL_SHORT 0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_INT 0x1404
#define GL_UNSIGNED_INT 0x1405
#define GL_FLOAT 0x1406
#define GL_DEPTH_COMPONENT 0x1902
#define GL_RED 0x1903
#define GL_RGB 0x1907
#define GL_RGBA 0x1908
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_REPEAT 0x2901
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_RGB8 0x8051
#define GL_RGBA8 0x8058
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_TEXTURE_BASE_LEVEL 0x813C
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_R8 0x8229
#define GL_RG 0x8227
#define GL_RG8 0x822B
#define GL_R32UI 0x8236
#define GL_R16UI 0x8234
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_TEXTURE2 0x84C2
#define GL_TEXTURE3 0x84C3
#define GL_TEXTURE4 0x84C4
#define GL_TEXTURE5 0x84C5
#define GL_TEXTURE6 0x84C6
#define GL_TEXTURE7 0x84C7
#define GL_TEXTURE8 0x84C8
#define GL_TEXTURE9 0x84C9
#define GL_RGBA16F 0x881A
#define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FF
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STREAM_DRAW 0x88E0
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_TEXTURE_3D 0x806F
#define GL_TEXTURE_WRAP_R 0x8072
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_RGBA32UI 0x8D70
#define GL_RED_INTEGER 0x8D94
#define GL_RGBA_INTEGER 0x8D99

#define TV_GL_FUNCS(X)                                                                                         \
  X(void, glClear, (GLbitfield))                                                                               \
  X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                                  \
  X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                        \
  X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                         \
  X(void, glEnable, (GLenum))                                                                                  \
  X(void, glDisable, (GLenum))                                                                                 \
  X(void, glBlendFunc, (GLenum, GLenum))                                                                       \
  X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))                                               \
  X(void, glDepthFunc, (GLenum))                                                                               \
  X(void, glDepthMask, (GLboolean))                                                                            \
  X(void, glCullFace, (GLenum))                                                                                \
  X(void, glFrontFace, (GLenum))                                                                               \
  X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                           \
  X(void, glPolygonOffset, (GLfloat, GLfloat))                                                                 \
  X(const GLubyte*, glGetString, (GLenum))                                                                     \
  X(void, glGetIntegerv, (GLenum, GLint*))                                                                     \
  X(GLenum, glGetError, (void))                                                                                \
  X(void, glPixelStorei, (GLenum, GLint))                                                                      \
  X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                               \
  X(void, glFinish, (void))                                                                                    \
  X(void, glGenTextures, (GLsizei, GLuint*))                                                                   \
  X(void, glDeleteTextures, (GLsizei, const GLuint*))                                                          \
  X(void, glBindTexture, (GLenum, GLuint))                                                                     \
  X(void, glActiveTexture, (GLenum))                                                                           \
  X(void, glTexParameteri, (GLenum, GLenum, GLint))                                                            \
  X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))          \
  X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))       \
  X(void, glTexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))  \
  X(void, glTexSubImage3D,                                                                                     \
    (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void*))              \
  X(void, glGenerateMipmap, (GLenum))                                                                          \
  X(void, glGenBuffers, (GLsizei, GLuint*))                                                                    \
  X(void, glDeleteBuffers, (GLsizei, const GLuint*))                                                           \
  X(void, glBindBuffer, (GLenum, GLuint))                                                                      \
  X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum))                                             \
  X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*))                                        \
  X(void, glGenVertexArrays, (GLsizei, GLuint*))                                                               \
  X(void, glDeleteVertexArrays, (GLsizei, const GLuint*))                                                      \
  X(void, glBindVertexArray, (GLuint))                                                                         \
  X(void, glEnableVertexAttribArray, (GLuint))                                                                 \
  X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                     \
  X(void, glVertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void*))                               \
  X(void, glVertexAttribDivisor, (GLuint, GLuint))                                                             \
  X(void, glDrawArrays, (GLenum, GLint, GLsizei))                                                              \
  X(void, glDrawElements, (GLenum, GLsizei, GLenum, const void*))                                              \
  X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei))                                            \
  X(GLuint, glCreateShader, (GLenum))                                                                          \
  X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                               \
  X(void, glCompileShader, (GLuint))                                                                           \
  X(void, glGetShaderiv, (GLuint, GLenum, GLint*))                                                             \
  X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                            \
  X(void, glDeleteShader, (GLuint))                                                                            \
  X(GLuint, glCreateProgram, (void))                                                                           \
  X(void, glAttachShader, (GLuint, GLuint))                                                                    \
  X(void, glBindAttribLocation, (GLuint, GLuint, const GLchar*))                                               \
  X(void, glLinkProgram, (GLuint))                                                                             \
  X(void, glGetProgramiv, (GLuint, GLenum, GLint*))                                                            \
  X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                           \
  X(void, glDeleteProgram, (GLuint))                                                                           \
  X(void, glUseProgram, (GLuint))                                                                              \
  X(GLint, glGetUniformLocation, (GLuint, const GLchar*))                                                      \
  X(void, glUniform1i, (GLint, GLint))                                                                         \
  X(void, glUniform1f, (GLint, GLfloat))                                                                       \
  X(void, glUniform1ui, (GLint, GLuint))                                                                       \
  X(void, glUniform4uiv, (GLint, GLsizei, const GLuint*))                                                      \
  X(void, glUniform3i, (GLint, GLint, GLint, GLint))                                                           \
  X(void, glUniform2f, (GLint, GLfloat, GLfloat))                                                              \
  X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))                                                     \
  X(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                                            \
  X(void, glUniform3fv, (GLint, GLsizei, const GLfloat*))                                                      \
  X(void, glUniform4fv, (GLint, GLsizei, const GLfloat*))                                                      \
  X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*))                                     \
  X(void, glGenFramebuffers, (GLsizei, GLuint*))                                                               \
  X(void, glDeleteFramebuffers, (GLsizei, const GLuint*))                                                      \
  X(void, glBindFramebuffer, (GLenum, GLuint))                                                                 \
  X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                     \
  X(GLenum, glCheckFramebufferStatus, (GLenum))                                                                \
  X(void, glGenRenderbuffers, (GLsizei, GLuint*))                                                              \
  X(void, glDeleteRenderbuffers, (GLsizei, const GLuint*))                                                     \
  X(void, glBindRenderbuffer, (GLenum, GLuint))                                                                \
  X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                           \
  X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                                         \
  X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))

#define TV_DECL(ret, name, args) \
  typedef ret(TVGLAPI* PFN_##name) args;  \
  extern PFN_##name tv_##name;
TV_GL_FUNCS(TV_DECL)
#undef TV_DECL

#define glClear tv_glClear
#define glClearColor tv_glClearColor
#define glViewport tv_glViewport
#define glScissor tv_glScissor
#define glEnable tv_glEnable
#define glDisable tv_glDisable
#define glBlendFunc tv_glBlendFunc
#define glBlendFuncSeparate tv_glBlendFuncSeparate
#define glDepthFunc tv_glDepthFunc
#define glDepthMask tv_glDepthMask
#define glCullFace tv_glCullFace
#define glFrontFace tv_glFrontFace
#define glColorMask tv_glColorMask
#define glPolygonOffset tv_glPolygonOffset
#define glGetString tv_glGetString
#define glGetIntegerv tv_glGetIntegerv
#define glGetError tv_glGetError
#define glPixelStorei tv_glPixelStorei
#define glReadPixels tv_glReadPixels
#define glFinish tv_glFinish
#define glGenTextures tv_glGenTextures
#define glDeleteTextures tv_glDeleteTextures
#define glBindTexture tv_glBindTexture
#define glActiveTexture tv_glActiveTexture
#define glTexParameteri tv_glTexParameteri
#define glTexImage2D tv_glTexImage2D
#define glTexSubImage2D tv_glTexSubImage2D
#define glTexImage3D tv_glTexImage3D
#define glTexSubImage3D tv_glTexSubImage3D
#define glGenerateMipmap tv_glGenerateMipmap
#define glGenBuffers tv_glGenBuffers
#define glDeleteBuffers tv_glDeleteBuffers
#define glBindBuffer tv_glBindBuffer
#define glBufferData tv_glBufferData
#define glBufferSubData tv_glBufferSubData
#define glGenVertexArrays tv_glGenVertexArrays
#define glDeleteVertexArrays tv_glDeleteVertexArrays
#define glBindVertexArray tv_glBindVertexArray
#define glEnableVertexAttribArray tv_glEnableVertexAttribArray
#define glVertexAttribPointer tv_glVertexAttribPointer
#define glVertexAttribIPointer tv_glVertexAttribIPointer
#define glVertexAttribDivisor tv_glVertexAttribDivisor
#define glDrawArrays tv_glDrawArrays
#define glDrawElements tv_glDrawElements
#define glDrawArraysInstanced tv_glDrawArraysInstanced
#define glCreateShader tv_glCreateShader
#define glShaderSource tv_glShaderSource
#define glCompileShader tv_glCompileShader
#define glGetShaderiv tv_glGetShaderiv
#define glGetShaderInfoLog tv_glGetShaderInfoLog
#define glDeleteShader tv_glDeleteShader
#define glCreateProgram tv_glCreateProgram
#define glAttachShader tv_glAttachShader
#define glBindAttribLocation tv_glBindAttribLocation
#define glLinkProgram tv_glLinkProgram
#define glGetProgramiv tv_glGetProgramiv
#define glGetProgramInfoLog tv_glGetProgramInfoLog
#define glDeleteProgram tv_glDeleteProgram
#define glUseProgram tv_glUseProgram
#define glGetUniformLocation tv_glGetUniformLocation
#define glUniform1i tv_glUniform1i
#define glUniform1f tv_glUniform1f
#define glUniform1ui tv_glUniform1ui
#define glUniform4uiv tv_glUniform4uiv
#define glUniform3i tv_glUniform3i
#define glUniform2f tv_glUniform2f
#define glUniform3f tv_glUniform3f
#define glUniform4f tv_glUniform4f
#define glUniform3fv tv_glUniform3fv
#define glUniform4fv tv_glUniform4fv
#define glUniformMatrix4fv tv_glUniformMatrix4fv
#define glGenFramebuffers tv_glGenFramebuffers
#define glDeleteFramebuffers tv_glDeleteFramebuffers
#define glBindFramebuffer tv_glBindFramebuffer
#define glFramebufferTexture2D tv_glFramebufferTexture2D
#define glCheckFramebufferStatus tv_glCheckFramebufferStatus
#define glGenRenderbuffers tv_glGenRenderbuffers
#define glDeleteRenderbuffers tv_glDeleteRenderbuffers
#define glBindRenderbuffer tv_glBindRenderbuffer
#define glRenderbufferStorage tv_glRenderbufferStorage
#define glFramebufferRenderbuffer tv_glFramebufferRenderbuffer
#define glBlitFramebuffer tv_glBlitFramebuffer

// Returns false if any function failed to load.
bool glLoadFunctions(void* (*getProc)(const char*));

// Optional entry points: null when the driver lacks them.
// compute shaders and storage buffers (desktop OpenGL 4.3: GPU light tracing)
typedef struct __GLsync* GLsync;
typedef uint64_t GLuint64;
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_COMPUTE_SHADER 0x91B9
#define GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS 0x90DB
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#define GL_BUFFER_UPDATE_BARRIER_BIT 0x00000200
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x00000001
#define GL_ALREADY_SIGNALED 0x911A
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_CONDITION_SATISFIED 0x911C
#define GL_WAIT_FAILED 0x911D
#define GL_STREAM_READ 0x88E1
#define GL_DYNAMIC_READ 0x88E9
#define GL_TIME_ELAPSED 0x88BF        // GL 3.3 core; GL_TIME_ELAPSED_EXT on GLES (EXT_disjoint_timer_query)
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#define GL_GPU_DISJOINT_EXT 0x8FBB
struct GLOptional {
  void(TVGLAPI* genQueries)(GLsizei, GLuint*) = nullptr;
  void(TVGLAPI* deleteQueries)(GLsizei, const GLuint*) = nullptr;
  void(TVGLAPI* beginQuery)(GLenum, GLuint) = nullptr;
  void(TVGLAPI* endQuery)(GLenum) = nullptr;
  void(TVGLAPI* getQueryObjectuiv)(GLuint, GLenum, GLuint*) = nullptr;
  void(TVGLAPI* getQueryObjectui64v)(GLuint, GLenum, uint64_t*) = nullptr;
  void(TVGLAPI* invalidateFramebuffer)(GLenum, GLsizei, const GLenum*) = nullptr;  // GLES 3.0 / GL 4.3
  void(TVGLAPI* depthRangef)(GLfloat, GLfloat) = nullptr;   // GLES 3.0 / GL 4.1
  void(TVGLAPI* depthRange)(double, double) = nullptr;      // desktop GL
  void(TVGLAPI* dispatchCompute)(GLuint, GLuint, GLuint) = nullptr;
  void(TVGLAPI* memoryBarrier)(GLbitfield) = nullptr;
  void(TVGLAPI* bindBufferBase)(GLenum, GLuint, GLuint) = nullptr;
  GLsync(TVGLAPI* fenceSync)(GLenum, GLbitfield) = nullptr;
  GLenum(TVGLAPI* clientWaitSync)(GLsync, GLbitfield, GLuint64) = nullptr;
  void(TVGLAPI* deleteSync)(GLsync) = nullptr;
  void(TVGLAPI* getBufferSubData)(GLenum, GLintptr, GLsizeiptr, void*) = nullptr;  // desktop GL only
  int glVersion = 0;  // major * 10 + minor
  bool compute() const {
    return glVersion >= 43 && dispatchCompute && memoryBarrier && bindBufferBase && fenceSync && clientWaitSync && deleteSync &&
           getBufferSubData;
  }
  void setDepthRange(float n, float f) const {
    if (depthRangef) depthRangef(n, f);
    else if (depthRange) depthRange(n, f);
  }
  bool timer() const { return genQueries && beginQuery && endQuery && getQueryObjectuiv && getQueryObjectui64v; }
};
extern GLOptional g_glx;
// hasExt: whether the context lists an extension (GPU timing on GLES needs EXT_disjoint_timer_query)
void glLoadOptional(void* (*getProc)(const char*), bool (*hasExt)(const char*));
extern bool g_glES;  // true when running on an OpenGL ES 3 context
extern int g_shaderErrors;  // shaders that failed to compile or link (a test run fails on any)

// Shader helpers. Sources are written in GLSL ES 3.00 style without the #version line.
GLuint glCompileProgram(const char* name, const char* vs, const char* fs);
// A compute program (desktop GLSL 4.30; the source has no #version line). 0 on failure (logged, not counted as a
// shader error: callers fall back to the CPU).
GLuint glCompileCompute(const char* name, const char* src);
