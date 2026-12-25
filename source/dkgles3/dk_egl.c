/* dk_egl.c -- Native EGL facade & full GLES3 proc lookup table for deko3d. */
#include "dk_internal.h"

#include <string.h>

#include "../config.h"
#include "../util.h"

static EGLint     g_egl_err = EGL_SUCCESS;
static EGLDisplay g_fake_dpy = (EGLDisplay)0x1;
static EGLConfig  g_fake_cfg = (EGLConfig)0x2;
static EGLSurface g_win_sfc  = (EGLSurface)0x3;
static EGLSurface g_pbuf_sfc = (EGLSurface)0x4;
static EGLContext g_ctx      = (EGLContext)0x5;
static __thread EGLContext g_tls_ctx = EGL_NO_CONTEXT;
static __thread EGLSurface g_tls_sfc = EGL_NO_SURFACE;

EGLDisplay dk_eglGetDisplay(EGLNativeDisplayType id) { (void)id; g_egl_err = EGL_SUCCESS; return g_fake_dpy; }
EGLBoolean dk_eglInitialize(EGLDisplay d, EGLint *maj, EGLint *min) {
  (void)d;
  if (maj) *maj = 1;
  if (min) *min = 5;
  g_egl_err = EGL_SUCCESS;
  return EGL_TRUE;
}
EGLBoolean dk_eglTerminate(EGLDisplay d) { (void)d; dkgles_shutdown(); g_egl_err = EGL_SUCCESS; return EGL_TRUE; }

const char *dk_eglQueryString(EGLDisplay d, EGLint name) {
  (void)d;
  switch (name) {
    case EGL_VENDOR:      return "Nintendo Switch (deko3d)";
    case EGL_VERSION:     return "1.5 dkgles3";
    case EGL_CLIENT_APIS: return "OpenGL_ES";
    case EGL_EXTENSIONS:  return "EGL_KHR_create_context EGL_KHR_surfaceless_context";
    default:              return "";
  }
}

EGLBoolean dk_eglGetConfigs(EGLDisplay d, EGLConfig *cfgs, EGLint sz, EGLint *num) {
  (void)d;
  if (cfgs && sz > 0) cfgs[0] = g_fake_cfg;
  if (num) *num = 1;
  return EGL_TRUE;
}
EGLBoolean dk_eglChooseConfig(EGLDisplay d, const EGLint *al, EGLConfig *cfgs, EGLint sz, EGLint *num) {
  (void)al;
  return dk_eglGetConfigs(d, cfgs, sz, num);
}
EGLBoolean dk_eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint attr, EGLint *val) {
  (void)d; (void)c;
  if (!val) return EGL_FALSE;
  switch (attr) {
    case EGL_RED_SIZE:
    case EGL_GREEN_SIZE:
    case EGL_BLUE_SIZE:
    case EGL_ALPHA_SIZE:
    case EGL_STENCIL_SIZE:     *val = 8; break;
    case EGL_DEPTH_SIZE:       *val = 24; break;
    case EGL_BUFFER_SIZE:      *val = 32; break;
    case EGL_SAMPLES:
    case EGL_SAMPLE_BUFFERS:   *val = 0; break;
    case EGL_CONFIG_ID:        *val = 1; break;
    case EGL_COLOR_BUFFER_TYPE:*val = EGL_RGB_BUFFER; break;
    case EGL_RENDERABLE_TYPE:  *val = EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT; break;
    case EGL_SURFACE_TYPE:     *val = EGL_WINDOW_BIT | EGL_PBUFFER_BIT; break;
    default:                   *val = 0; break;
  }
  return EGL_TRUE;
}

EGLSurface dk_eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType win, const EGLint *al) {
  (void)d; (void)c; (void)win; (void)al;
  if (!dkgles_init()) { g_egl_err = EGL_BAD_ALLOC; return EGL_NO_SURFACE; }
  g_egl_err = EGL_SUCCESS;
  return g_win_sfc;
}
EGLSurface dk_eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint *al) {
  (void)d; (void)c; (void)al;
  g_egl_err = EGL_SUCCESS;
  return g_pbuf_sfc;
}
EGLBoolean dk_eglDestroySurface(EGLDisplay d, EGLSurface s) { (void)d; (void)s; return EGL_TRUE; }
EGLBoolean dk_eglSurfaceAttrib(EGLDisplay d, EGLSurface s, EGLint a, EGLint v) { (void)d; (void)s; (void)a; (void)v; return EGL_TRUE; }

EGLBoolean dk_eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint attr, EGLint *val) {
  (void)d; (void)s;
  if (!val) return EGL_FALSE;
  int w = g_dk.fb_w > 0 ? g_dk.fb_w : (screen_width > 0 ? screen_width : DK_FB_W);
  int h = g_dk.fb_h > 0 ? g_dk.fb_h : (screen_height > 0 ? screen_height : DK_FB_H);
  if (attr == EGL_WIDTH)  { *val = w; return EGL_TRUE; }
  if (attr == EGL_HEIGHT) { *val = h; return EGL_TRUE; }
  if (attr == 0x309D /* EGL_GL_COLORSPACE */) { *val = 0x308A /* EGL_GL_COLORSPACE_LINEAR */; return EGL_TRUE; }
  *val = 0;
  return EGL_TRUE;
}

EGLContext dk_eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext sh, const EGLint *al) {
  (void)d; (void)c; (void)sh; (void)al;
  if (!dkgles_init()) { g_egl_err = EGL_BAD_ALLOC; return EGL_NO_CONTEXT; }
  g_egl_err = EGL_SUCCESS;
  return g_ctx;
}
EGLBoolean dk_eglDestroyContext(EGLDisplay d, EGLContext c) {
  (void)d;
  if (g_tls_ctx == c) { g_tls_ctx = EGL_NO_CONTEXT; g_tls_sfc = EGL_NO_SURFACE; }
  return EGL_TRUE;
}
EGLBoolean dk_eglMakeCurrent(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext c) {
  (void)d; (void)read;
  g_tls_ctx = c;
  g_tls_sfc = (c != EGL_NO_CONTEXT) ? draw : EGL_NO_SURFACE;
  g_egl_err = EGL_SUCCESS;
  return EGL_TRUE;
}
EGLContext dk_eglGetCurrentContext(void) { return g_tls_ctx; }
EGLSurface dk_eglGetCurrentSurface(EGLint rd) { (void)rd; return g_tls_sfc; }
EGLBoolean dk_eglSwapInterval(EGLDisplay d, EGLint interval) {
  (void)d;
  g_dk.swap_interval = (interval < 1) ? 1 : interval;
  if (g_dk.swapchain) dkSwapchainSetSwapInterval(g_dk.swapchain, (uint32_t)g_dk.swap_interval);
  return EGL_TRUE;
}
EGLint dk_eglGetError(void) { EGLint e = g_egl_err; g_egl_err = EGL_SUCCESS; return e; }

/* ---- Safe no-op stubs & wrappers for GLES 3.1/3.2 probes ---------------- */
static void dk_noop(void) {}
static void dk_glMemoryBarrier_wrap(GLbitfield barriers) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glMemoryBarrier(0x%x)\n", (unsigned)barriers);
  }
  if (g_dk.initialized && g_dk.frame_active && g_dk.cmdbuf) {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full,
                    DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache |
                    DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
    g_dk.xfer_dirty = 0;
    g_dk.draws_since_barrier = 0;
  }
}
static void dk_glBlendBarrier_wrap(void) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glBlendBarrier()\n");
  }
}
static void dk_glCopyImageSubData_wrap(GLuint srcName, GLenum srcTarget, GLint srcLevel,
                                       GLint srcX, GLint srcY, GLint srcZ,
                                       GLuint dstName, GLenum dstTarget, GLint dstLevel,
                                       GLint dstX, GLint dstY, GLint dstZ,
                                       GLsizei width, GLsizei height, GLsizei depth) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glCopyImageSubData(src=%u t=0x%x l=%d -> dst=%u t=0x%x l=%d %dx%dx%d)\n",
                srcName, srcTarget, srcLevel, dstName, dstTarget, dstLevel, width, height, depth);
  }
  (void)srcX; (void)srcY; (void)srcZ; (void)dstX; (void)dstY; (void)dstZ;
}
static void dk_glTexStorage2DMultisample_wrap(GLenum target, GLsizei samples, GLenum internalformat,
                                              GLsizei width, GLsizei height, GLboolean fixedsamplelocations) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glTexStorage2DMultisample(t=0x%x s=%d fmt=0x%x %dx%d fix=%d)\n",
                target, samples, internalformat, width, height, (int)fixedsamplelocations);
  }
}
static void dk_glTexImage2DMultisample_wrap(GLenum target, GLsizei samples, GLenum internalformat,
                                            GLsizei width, GLsizei height, GLboolean fixedsamplelocations) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glTexImage2DMultisample(t=0x%x s=%d fmt=0x%x %dx%d fix=%d)\n",
                target, samples, internalformat, width, height, (int)fixedsamplelocations);
  }
}
static void dk_glFramebufferTexture_wrap(GLenum target, GLenum attachment, GLuint texture, GLint level) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/NOOP] glFramebufferTexture(t=0x%x att=0x%x tex=%u lv=%d)\n",
                target, attachment, texture, level);
  }
}
static void dk_glColorMaski_wrap(GLuint buf, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/GL] glColorMaski(buf=%u %d%d%d%d)\n", buf, (int)r, (int)g, (int)b, (int)a);
  }
  if (buf == 0) dk_glColorMask(r, g, b, a);
}
static void dk_glBlendFuncSeparatei_wrap(GLuint buf, GLenum sr, GLenum dr, GLenum sa, GLenum da) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/GL] glBlendFuncSeparatei(buf=%u 0x%x/0x%x 0x%x/0x%x)\n", buf, sr, dr, sa, da);
  }
  if (buf == 0) dk_glBlendFuncSeparate(sr, dr, sa, da);
}
static void dk_glBlendEquationi_wrap(GLuint buf, GLenum mode) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/GL] glBlendEquationi(buf=%u 0x%x)\n", buf, mode);
  }
  if (buf == 0) dk_glBlendEquation(mode);
}
static void dk_glBlendEquationSeparatei_wrap(GLuint buf, GLenum mr, GLenum ma) {
  static int s_logged;
  if (!s_logged) {
    s_logged = 1;
    debugPrintf("[dkgles3/GL] glBlendEquationSeparatei(buf=%u 0x%x/0x%x)\n", buf, mr, ma);
  }
  if (buf == 0) dk_glBlendEquationSeparate(mr, ma);
}
static GLsync dk_glFenceSync(GLenum cond, GLbitfield flags) { (void)cond; (void)flags; return (GLsync)0x1; }
static GLenum dk_glClientWaitSync(GLsync s, GLbitfield f, GLuint64 t) { (void)s; (void)f; (void)t; return GL_ALREADY_SIGNALED; }
static void dk_glDeleteSync(GLsync s) { (void)s; }
static void dk_glGenQueries(GLsizei n, GLuint *ids) {
  static GLuint s_next_q = 1;
  if (!ids || n <= 0) return;
  for (GLsizei i = 0; i < n; i++) ids[i] = s_next_q++;
}
static void dk_glGetQueryObjectuiv(GLuint q, GLenum p, GLuint *res) { (void)q; (void)p; if (res) *res = 1; }
static void dk_glGetQueryObjectui64vEXT(GLuint id, GLenum pname, GLuint64 *params) { (void)id; (void)pname; if (params) *params = 0; }
static void dk_glGetQueryiv(GLenum t, GLenum p, GLint *res) { (void)t; (void)p; if (res) *res = 0; }
static void dk_glGetProgramBinary(GLuint p, GLsizei bufSize, GLsizei *length,
                                  GLenum *binaryFormat, void *binary) {
  (void)p; (void)bufSize; (void)binary;
  if (length) *length = 0;
  if (binaryFormat) *binaryFormat = 0;
}
static void dk_glGetObjectLabel(GLenum id, GLuint name, GLsizei bufSize, GLsizei *length, GLchar *label) {
  (void)id; (void)name;
  if (length) *length = 0;
  if (label && bufSize > 0) label[0] = '\0';
}

typedef struct { const char *name; void *fn; } DkProcEntry;
static const DkProcEntry k_procs[] = {
  /* EGL */
  { "eglGetDisplay", (void *)dk_eglGetDisplay },
  { "eglInitialize", (void *)dk_eglInitialize },
  { "eglTerminate", (void *)dk_eglTerminate },
  { "eglQueryString", (void *)dk_eglQueryString },
  { "eglGetConfigs", (void *)dk_eglGetConfigs },
  { "eglChooseConfig", (void *)dk_eglChooseConfig },
  { "eglGetConfigAttrib", (void *)dk_eglGetConfigAttrib },
  { "eglCreateWindowSurface", (void *)dk_eglCreateWindowSurface },
  { "eglCreatePbufferSurface", (void *)dk_eglCreatePbufferSurface },
  { "eglDestroySurface", (void *)dk_eglDestroySurface },
  { "eglQuerySurface", (void *)dk_eglQuerySurface },
  { "eglSurfaceAttrib", (void *)dk_eglSurfaceAttrib },
  { "eglCreateContext", (void *)dk_eglCreateContext },
  { "eglDestroyContext", (void *)dk_eglDestroyContext },
  { "eglMakeCurrent", (void *)dk_eglMakeCurrent },
  { "eglGetCurrentContext", (void *)dk_eglGetCurrentContext },
  { "eglGetCurrentSurface", (void *)dk_eglGetCurrentSurface },
  { "eglSwapBuffers", (void *)dk_eglSwapBuffers },
  { "eglSwapInterval", (void *)dk_eglSwapInterval },
  { "eglGetError", (void *)dk_eglGetError },
  { "eglGetProcAddress", (void *)dk_eglGetProcAddress },

  /* Core GLES3 */
  { "glActiveTexture", (void *)dk_glActiveTexture },
  { "glAttachShader", (void *)dk_glAttachShader },
  { "glBindAttribLocation", (void *)dk_glBindAttribLocation },
  { "glBindBuffer", (void *)dk_glBindBuffer },
  { "glBindBufferBase", (void *)dk_glBindBufferBase },
  { "glBindBufferRange", (void *)dk_glBindBufferRange },
  { "glBindFramebuffer", (void *)dk_glBindFramebuffer },
  { "glBindRenderbuffer", (void *)dk_glBindRenderbuffer },
  { "glBindSampler", (void *)dk_glBindSampler },
  { "glBindTexture", (void *)dk_glBindTexture },
  { "glBindVertexArray", (void *)dk_glBindVertexArray },
  { "glBlendColor", (void *)dk_glBlendColor },
  { "glBlendEquation", (void *)dk_glBlendEquation },
  { "glBlendEquationSeparate", (void *)dk_glBlendEquationSeparate },
  { "glBlendFunc", (void *)dk_glBlendFunc },
  { "glBlendFuncSeparate", (void *)dk_glBlendFuncSeparate },
  { "glBlitFramebuffer", (void *)dk_glBlitFramebuffer },
  { "glBlitFramebufferNV", (void *)dk_glBlitFramebuffer },
  { "glBufferData", (void *)dk_glBufferData },
  { "glBufferSubData", (void *)dk_glBufferSubData },
  { "glCheckFramebufferStatus", (void *)dk_glCheckFramebufferStatus },
  { "glClear", (void *)dk_glClear },
  { "glClearBufferfi", (void *)dk_glClearBufferfi },
  { "glClearBufferfv", (void *)dk_glClearBufferfv },
  { "glClearBufferuiv", (void *)dk_glClearBufferuiv },
  { "glClearColor", (void *)dk_glClearColor },
  { "glClearDepthf", (void *)dk_glClearDepthf },
  { "glClearStencil", (void *)dk_glClearStencil },
  { "glColorMask", (void *)dk_glColorMask },
  { "glCompileShader", (void *)dk_glCompileShader },
  { "glCompressedTexImage2D", (void *)dk_glCompressedTexImage2D },
  { "glCompressedTexSubImage2D", (void *)dk_glCompressedTexSubImage2D },
  { "glCopyBufferSubData", (void *)dk_glCopyBufferSubData },
  { "glCopyTexImage2D", (void *)dk_glCopyTexImage2D },
  { "glCopyTexSubImage2D", (void *)dk_glCopyTexSubImage2D },
  { "glCreateProgram", (void *)dk_glCreateProgram },
  { "glCreateShader", (void *)dk_glCreateShader },
  { "glCullFace", (void *)dk_glCullFace },
  { "glDeleteBuffers", (void *)dk_glDeleteBuffers },
  { "glDeleteFramebuffers", (void *)dk_glDeleteFramebuffers },
  { "glDeleteProgram", (void *)dk_glDeleteProgram },
  { "glDeleteRenderbuffers", (void *)dk_glDeleteRenderbuffers },
  { "glDeleteSamplers", (void *)dk_glDeleteSamplers },
  { "glDeleteShader", (void *)dk_glDeleteShader },
  { "glDeleteTextures", (void *)dk_glDeleteTextures },
  { "glDeleteVertexArrays", (void *)dk_glDeleteVertexArrays },
  { "glDepthFunc", (void *)dk_glDepthFunc },
  { "glDepthMask", (void *)dk_glDepthMask },
  { "glDepthRangef", (void *)dk_glDepthRangef },
  { "glDetachShader", (void *)dk_glDetachShader },
  { "glDisable", (void *)dk_glDisable },
  { "glDisableVertexAttribArray", (void *)dk_glDisableVertexAttribArray },
  { "glDrawArrays", (void *)dk_glDrawArrays },
  { "glDrawArraysInstanced", (void *)dk_glDrawArraysInstanced },
  { "glDrawBuffers", (void *)dk_glDrawBuffers },
  { "glDrawBuffersEXT", (void *)dk_glDrawBuffers },
  { "glDrawBuffersNV", (void *)dk_glDrawBuffers },
  { "glDrawElements", (void *)dk_glDrawElements },
  { "glDrawElementsBaseVertex", (void *)dk_glDrawElementsBaseVertex },
  { "glDrawElementsBaseVertexEXT", (void *)dk_glDrawElementsBaseVertex },
  { "glDrawElementsBaseVertexOES", (void *)dk_glDrawElementsBaseVertex },
  { "glDrawElementsInstanced", (void *)dk_glDrawElementsInstanced },
  { "glDrawElementsInstancedBaseVertex", (void *)dk_glDrawElementsInstancedBaseVertex },
  { "glDrawElementsInstancedBaseVertexEXT", (void *)dk_glDrawElementsInstancedBaseVertex },
  { "glDrawElementsInstancedBaseVertexOES", (void *)dk_glDrawElementsInstancedBaseVertex },
  { "glEnable", (void *)dk_glEnable },
  { "glEnableVertexAttribArray", (void *)dk_glEnableVertexAttribArray },
  { "glFinish", (void *)dk_glFinish },
  { "glFlush", (void *)dk_glFlush },
  { "glFlushMappedBufferRange", (void *)dk_glFlushMappedBufferRange },
  { "glFlushMappedBufferRangeEXT", (void *)dk_glFlushMappedBufferRange },
  { "glFramebufferRenderbuffer", (void *)dk_glFramebufferRenderbuffer },
  { "glFramebufferTexture2D", (void *)dk_glFramebufferTexture2D },
  { "glFramebufferTextureLayer", (void *)dk_glFramebufferTextureLayer },
  { "glFrontFace", (void *)dk_glFrontFace },
  { "glGenBuffers", (void *)dk_glGenBuffers },
  { "glGenerateMipmap", (void *)dk_glGenerateMipmap },
  { "glGenFramebuffers", (void *)dk_glGenFramebuffers },
  { "glGenRenderbuffers", (void *)dk_glGenRenderbuffers },
  { "glGenSamplers", (void *)dk_glGenSamplers },
  { "glGenTextures", (void *)dk_glGenTextures },
  { "glGenVertexArrays", (void *)dk_glGenVertexArrays },
  { "glGetActiveAttrib", (void *)dk_glGetActiveAttrib },
  { "glGetActiveUniform", (void *)dk_glGetActiveUniform },
  { "glGetAttribLocation", (void *)dk_glGetAttribLocation },
  { "glGetBooleanv", (void *)dk_glGetBooleanv },
  { "glGetError", (void *)dk_glGetError },
  { "glGetFloatv", (void *)dk_glGetFloatv },
  { "glGetFramebufferAttachmentParameteriv", (void *)dk_glGetFramebufferAttachmentParameteriv },
  { "glGetIntegerv", (void *)dk_glGetIntegerv },
  { "glGetIntegeri_v", (void *)dk_glGetIntegeri_v },
  { "glGetInternalformativ", (void *)dk_glGetInternalformativ },
  { "glGetProgramInfoLog", (void *)dk_glGetProgramInfoLog },
  { "glGetProgramiv", (void *)dk_glGetProgramiv },
  { "glGetRenderbufferParameteriv", (void *)dk_glGetRenderbufferParameteriv },
  { "glGetShaderInfoLog", (void *)dk_glGetShaderInfoLog },
  { "glGetShaderiv", (void *)dk_glGetShaderiv },
  { "glGetShaderPrecisionFormat", (void *)dk_glGetShaderPrecisionFormat },
  { "glGetShaderSource", (void *)dk_glGetShaderSource },
  { "glGetString", (void *)dk_glGetString },
  { "glGetStringi", (void *)dk_glGetStringi },
  { "glGetTexLevelParameterfv", (void *)dk_glGetTexLevelParameterfv },
  { "glGetTexLevelParameteriv", (void *)dk_glGetTexLevelParameteriv },
  { "glGetTexParameteriv", (void *)dk_glGetTexParameteriv },
  { "glGetUniformiv", (void *)dk_glGetUniformiv },
  { "glGetUniformLocation", (void *)dk_glGetUniformLocation },
  { "glGetVertexAttribiv", (void *)dk_glGetVertexAttribiv },
  { "glInvalidateFramebuffer", (void *)dk_glInvalidateFramebuffer },
  { "glIsEnabled", (void *)dk_glIsEnabled },
  { "glIsVertexArray", (void *)dk_glIsVertexArray },
  { "glLinkProgram", (void *)dk_glLinkProgram },
  { "glMapBufferRange", (void *)dk_glMapBufferRange },
  { "glMapBufferRangeEXT", (void *)dk_glMapBufferRange },
  { "glPixelStorei", (void *)dk_glPixelStorei },
  { "glPolygonOffset", (void *)dk_glPolygonOffset },
  { "glReadBuffer", (void *)dk_glReadBuffer },
  { "glReadPixels", (void *)dk_glReadPixels },
  { "glRenderbufferStorage", (void *)dk_glRenderbufferStorage },
  { "glRenderbufferStorageMultisample", (void *)dk_glRenderbufferStorageMultisample },
  { "glSamplerParameterf", (void *)dk_glSamplerParameterf },
  { "glSamplerParameteri", (void *)dk_glSamplerParameteri },
  { "glScissor", (void *)dk_glScissor },
  { "glShaderSource", (void *)dk_glShaderSource },
  { "glStencilFunc", (void *)dk_glStencilFunc },
  { "glStencilFuncSeparate", (void *)dk_glStencilFuncSeparate },
  { "glStencilMask", (void *)dk_glStencilMask },
  { "glStencilMaskSeparate", (void *)dk_glStencilMaskSeparate },
  { "glStencilOp", (void *)dk_glStencilOp },
  { "glStencilOpSeparate", (void *)dk_glStencilOpSeparate },
  { "glTexImage2D", (void *)dk_glTexImage2D },
  { "glTexParameterf", (void *)dk_glTexParameterf },
  { "glTexParameteri", (void *)dk_glTexParameteri },
  { "glTexParameteriv", (void *)dk_glTexParameteriv },
  { "glTexStorage2D", (void *)dk_glTexStorage2D },
  { "glTexSubImage2D", (void *)dk_glTexSubImage2D },
  { "glUniform1f", (void *)dk_glUniform1f },
  { "glUniform1fv", (void *)dk_glUniform1fv },
  { "glUniform1i", (void *)dk_glUniform1i },
  { "glUniform1iv", (void *)dk_glUniform1iv },
  { "glUniform1uiv", (void *)dk_glUniform1uiv },
  { "glUniform2f", (void *)dk_glUniform2f },
  { "glUniform2fv", (void *)dk_glUniform2fv },
  { "glUniform2iv", (void *)dk_glUniform2iv },
  { "glUniform2uiv", (void *)dk_glUniform2uiv },
  { "glUniform3f", (void *)dk_glUniform3f },
  { "glUniform3fv", (void *)dk_glUniform3fv },
  { "glUniform3iv", (void *)dk_glUniform3iv },
  { "glUniform3uiv", (void *)dk_glUniform3uiv },
  { "glUniform4f", (void *)dk_glUniform4f },
  { "glUniform4fv", (void *)dk_glUniform4fv },
  { "glUniform4iv", (void *)dk_glUniform4iv },
  { "glUniform4uiv", (void *)dk_glUniform4uiv },
  { "glUniformMatrix3fv", (void *)dk_glUniformMatrix3fv },
  { "glUniformMatrix4fv", (void *)dk_glUniformMatrix4fv },
  { "glUnmapBuffer", (void *)dk_glUnmapBuffer },
  { "glUnmapBufferEXT", (void *)dk_glUnmapBuffer },
  { "glUnmapBufferOES", (void *)dk_glUnmapBuffer },
  { "glUseProgram", (void *)dk_glUseProgram },
  { "glValidateProgram", (void *)dk_glValidateProgram },
  { "glVertexAttrib4f", (void *)dk_glVertexAttrib4f },
  { "glVertexAttrib4fv", (void *)dk_glVertexAttrib4fv },
  { "glVertexAttribDivisor", (void *)dk_glVertexAttribDivisor },
  { "glVertexAttribIPointer", (void *)dk_glVertexAttribIPointer },
  { "glVertexAttribPointer", (void *)dk_glVertexAttribPointer },
  { "glViewport", (void *)dk_glViewport },

  /* Sync / Queries / UniformBlock / Debug probes */
  { "glFenceSync", (void *)dk_glFenceSync },
  { "glClientWaitSync", (void *)dk_glClientWaitSync },
  { "glDeleteSync", (void *)dk_glDeleteSync },
  { "glGenQueries", (void *)dk_glGenQueries },
  { "glDeleteQueries", (void *)dk_noop },
  { "glBeginQuery", (void *)dk_noop },
  { "glEndQuery", (void *)dk_noop },
  { "glGetQueryiv", (void *)dk_glGetQueryiv },
  { "glGetQueryObjectuiv", (void *)dk_glGetQueryObjectuiv },
  { "glGetQueryObjectui64vEXT", (void *)dk_glGetQueryObjectui64vEXT },
  { "glGetUniformBlockIndex", (void *)dk_glGetUniformBlockIndex },
  { "glGetProgramResourceIndex", (void *)dk_glGetProgramResourceIndex },
  { "glGetProgramInterfaceiv", (void *)dk_glGetProgramInterfaceiv },
  { "glGetProgramResourceName", (void *)dk_glGetProgramResourceName },
  { "glGetProgramResourceiv", (void *)dk_glGetProgramResourceiv },
  { "glGetActiveUniformsiv", (void *)dk_glGetActiveUniformsiv },
  { "glGetUniformIndices", (void *)dk_glGetUniformIndices },
  { "glGetActiveUniformBlockiv", (void *)dk_glGetActiveUniformBlockiv },
  { "glGetActiveUniformBlockName", (void *)dk_glGetActiveUniformBlockName },
  { "glUniformBlockBinding", (void *)dk_glUniformBlockBinding },
  { "glProgramBinary", (void *)dk_noop },
  { "glGetProgramBinary", (void *)dk_glGetProgramBinary },
  { "glProgramParameteri", (void *)dk_noop },
  { "glDebugMessageControl", (void *)dk_noop },
  { "glDebugMessageCallback", (void *)dk_noop },
  { "glDebugMessageInsert", (void *)dk_noop },
  { "glObjectLabel", (void *)dk_noop },
  { "glGetObjectLabel", (void *)dk_glGetObjectLabel },
  { "glPushDebugGroup", (void *)dk_noop },
  { "glPopDebugGroup", (void *)dk_noop },
  { "glMemoryBarrier", (void *)dk_glMemoryBarrier_wrap },
  { "glBlendBarrier", (void *)dk_glBlendBarrier_wrap },
  { "glPatchParameteri", (void *)dk_noop },
  { "glFramebufferTexture", (void *)dk_glFramebufferTexture_wrap },
  { "glFramebufferTexture3D", (void *)dk_noop },
  { "glTexImage3D", (void *)dk_noop },
  { "glTexSubImage3D", (void *)dk_glTexSubImage3D },
  { "glCompressedTexImage3D", (void *)dk_noop },
  { "glCompressedTexSubImage3D", (void *)dk_glCompressedTexSubImage3D },
  { "glTexStorage3D", (void *)dk_glTexStorage3D },
  { "glTexStorage2DMultisample", (void *)dk_glTexStorage2DMultisample_wrap },
  { "glTexImage2DMultisample", (void *)dk_glTexImage2DMultisample_wrap },
  { "glTexStorage3DMultisample", (void *)dk_noop },
  { "glCopyImageSubData", (void *)dk_glCopyImageSubData_wrap },
  { "glBindImageTexture", (void *)dk_noop },
  { "glDispatchCompute", (void *)dk_noop },
  { "glDispatchComputeIndirect", (void *)dk_noop },
  { "glDrawArraysIndirect", (void *)dk_noop },
  { "glDrawElementsIndirect", (void *)dk_noop },
  { "glBlendFuncSeparatei", (void *)dk_glBlendFuncSeparatei_wrap },
  { "glBlendEquationi", (void *)dk_glBlendEquationi_wrap },
  { "glBlendEquationSeparatei", (void *)dk_glBlendEquationSeparatei_wrap },
  { "glColorMaski", (void *)dk_glColorMaski_wrap },
  { "glTexBuffer", (void *)dk_noop },
  { "glTextureViewOES", (void *)dk_noop },
  { "glProgramUniform1f", (void *)dk_glProgramUniform1f },
  { "glProgramUniform1fv", (void *)dk_glProgramUniform1fv },
  { "glProgramUniform1i", (void *)dk_glProgramUniform1i },
  { "glProgramUniform1iv", (void *)dk_glProgramUniform1iv },
  { "glProgramUniform2fv", (void *)dk_glProgramUniform2fv },
  { "glProgramUniform2iv", (void *)dk_glProgramUniform2iv },
  { "glProgramUniform3fv", (void *)dk_glProgramUniform3fv },
  { "glProgramUniform3iv", (void *)dk_glProgramUniform3iv },
  { "glProgramUniform4fv", (void *)dk_glProgramUniform4fv },
  { "glProgramUniform4iv", (void *)dk_glProgramUniform4iv },
  { "glProgramUniformMatrix2fv", (void *)dk_glProgramUniformMatrix2fv },
  { "glProgramUniformMatrix3fv", (void *)dk_glProgramUniformMatrix3fv },
  { "glProgramUniformMatrix4fv", (void *)dk_glProgramUniformMatrix4fv },
  { "glProgramUniformMatrix2x3fv", (void *)dk_glProgramUniformMatrix2x3fv },
  { "glProgramUniformMatrix3x2fv", (void *)dk_glProgramUniformMatrix3x2fv },
  { "glProgramUniformMatrix2x4fv", (void *)dk_glProgramUniformMatrix2x4fv },
  { "glProgramUniformMatrix4x2fv", (void *)dk_glProgramUniformMatrix4x2fv },
  { "glProgramUniformMatrix3x4fv", (void *)dk_glProgramUniformMatrix3x4fv },
  { "glProgramUniformMatrix4x3fv", (void *)dk_glProgramUniformMatrix4x3fv },
  { "glProgramUniform1uiv", (void *)dk_glProgramUniform1uiv },
  { "glProgramUniform2uiv", (void *)dk_glProgramUniform2uiv },
  { "glProgramUniform3uiv", (void *)dk_glProgramUniform3uiv },
  { "glProgramUniform4uiv", (void *)dk_glProgramUniform4uiv },
  { NULL, NULL }
};

void *dkgles_get_proc_address(const char *name) {
  if (!name) return NULL;
  for (int i = 0; k_procs[i].name; i++) {
    if (strcmp(k_procs[i].name, name) == 0) return k_procs[i].fn;
  }
  if ((name[0] == 'g' && name[1] == 'l') || (name[0] == 'e' && name[1] == 'g' && name[2] == 'l')) {
    static int n_noop;
    if (n_noop < 40) { n_noop++; debugPrintf("[dkgles3] proc->noop: %s\n", name); }
    return (void *)dk_noop;
  }
  return NULL;
}

__eglMustCastToProperFunctionPointerType dk_eglGetProcAddress(const char *procname) {
  return (__eglMustCastToProperFunctionPointerType)dkgles_get_proc_address(procname);
}

/* ---- Standard EGL symbol forwarders for libSDL2.a(SDL_egl.o) -----------
 * SDL2 is used only for audio + gamecontroller (never video/GL), but its
 * static archive references these 21 egl* symbols. Forwarding straight to
 * dkgles3 keeps ZERO Mesa/EGL/GLES/nouveau libraries in the final .nro. */
EGLDisplay eglGetDisplay(EGLNativeDisplayType id) { return dk_eglGetDisplay(id); }
EGLDisplay eglGetPlatformDisplay(EGLenum platform, void *native_display, const intptr_t *attrib_list) {
  (void)platform; (void)native_display; (void)attrib_list;
  return dk_eglGetDisplay((EGLNativeDisplayType)0);
}
EGLBoolean eglInitialize(EGLDisplay d, EGLint *maj, EGLint *min) { return dk_eglInitialize(d, maj, min); }
EGLBoolean eglTerminate(EGLDisplay d) { return dk_eglTerminate(d); }
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) { return dk_eglGetProcAddress(name); }
EGLBoolean eglChooseConfig(EGLDisplay d, const EGLint *al, EGLConfig *cfgs, EGLint sz, EGLint *num) {
  return dk_eglChooseConfig(d, al, cfgs, sz, num);
}
EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint attr, EGLint *val) {
  return dk_eglGetConfigAttrib(d, c, attr, val);
}
EGLContext eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext sh, const EGLint *al) {
  return dk_eglCreateContext(d, c, sh, al);
}
EGLBoolean eglDestroyContext(EGLDisplay d, EGLContext c) { return dk_eglDestroyContext(d, c); }
EGLSurface eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint *al) {
  return dk_eglCreatePbufferSurface(d, c, al);
}
EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType win, const EGLint *al) {
  return dk_eglCreateWindowSurface(d, c, win, al);
}
EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s) { return dk_eglDestroySurface(d, s); }
EGLBoolean eglMakeCurrent(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext c) {
  return dk_eglMakeCurrent(d, draw, read, c);
}
EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s) { return dk_eglSwapBuffers(d, s); }
EGLBoolean eglSwapInterval(EGLDisplay d, EGLint interval) { return dk_eglSwapInterval(d, interval); }
EGLBoolean eglWaitNative(EGLint engine) { (void)engine; return EGL_TRUE; }
EGLBoolean eglWaitGL(void) { return EGL_TRUE; }
EGLBoolean eglBindAPI(EGLenum api) { (void)api; return EGL_TRUE; }
EGLenum    eglQueryAPI(void) { return 0x30A0 /* EGL_OPENGL_ES_API */; }
const char *eglQueryString(EGLDisplay d, EGLint name) { return dk_eglQueryString(d, name); }
EGLint     eglGetError(void) { return dk_eglGetError(); }
