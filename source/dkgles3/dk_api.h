/* dk_api.h -- Public interface for Fate Seeker's native deko3d GLES3 backend. */
#ifndef DK_API_H
#define DK_API_H

#include "dk_gl_types.h"

/* Native overlay helper (used by ha_overlay.c for FPS counter) */
void dkgles_draw_overlay_begin(int fb_w, int fb_h);
void dkgles_draw_overlay_rect(int fb_w, int fb_h, int x, int y, int w, int h,
                              float r, float g, float b);
void dkgles_draw_overlay_end(void);
void dkgles_shutdown(void);
void dkgles_perf_log_and_reset(double fps, double render_ms);

/* Lookup table for eglGetProcAddress / dlsym("gl*") */
void *dkgles_get_proc_address(const char *name);

/* EGL */
EGLDisplay dk_eglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean dk_eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor);
EGLBoolean dk_eglTerminate(EGLDisplay dpy);
const char *dk_eglQueryString(EGLDisplay dpy, EGLint name);
EGLBoolean dk_eglGetConfigs(EGLDisplay dpy, EGLConfig *configs, EGLint config_size, EGLint *num_config);
EGLBoolean dk_eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs, EGLint config_size, EGLint *num_config);
EGLBoolean dk_eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value);
EGLSurface dk_eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, EGLNativeWindowType win, const EGLint *attrib_list);
EGLSurface dk_eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list);
EGLBoolean dk_eglDestroySurface(EGLDisplay dpy, EGLSurface surface);
EGLBoolean dk_eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value);
EGLBoolean dk_eglSurfaceAttrib(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint value);
EGLContext dk_eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list);
EGLBoolean dk_eglDestroyContext(EGLDisplay dpy, EGLContext ctx);
EGLBoolean dk_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
EGLContext dk_eglGetCurrentContext(void);
EGLSurface dk_eglGetCurrentSurface(EGLint readdraw);
EGLBoolean dk_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface);
EGLBoolean dk_eglSwapInterval(EGLDisplay dpy, EGLint interval);
EGLint     dk_eglGetError(void);
__eglMustCastToProperFunctionPointerType dk_eglGetProcAddress(const char *procname);

/* GLES 3 core (PLT + dynamic) */
void dk_glActiveTexture(GLenum texture);
void dk_glAttachShader(GLuint program, GLuint shader);
void dk_glBindAttribLocation(GLuint program, GLuint index, const GLchar *name);
void dk_glBindBuffer(GLenum target, GLuint buffer);
void dk_glBindBufferBase(GLenum target, GLuint index, GLuint buffer);
void dk_glBindBufferRange(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size);
void dk_glBindFramebuffer(GLenum target, GLuint framebuffer);
void dk_glBindRenderbuffer(GLenum target, GLuint renderbuffer);
void dk_glBindSampler(GLuint unit, GLuint sampler);
void dk_glBindTexture(GLenum target, GLuint texture);
void dk_glBindVertexArray(GLuint array);
void dk_glBlendColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
void dk_glBlendEquation(GLenum mode);
void dk_glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha);
void dk_glBlendFunc(GLenum sfactor, GLenum dfactor);
void dk_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha);
void dk_glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                          GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                          GLbitfield mask, GLenum filter);
void dk_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage);
void dk_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data);
GLenum dk_glCheckFramebufferStatus(GLenum target);
void dk_glClear(GLbitfield mask);
void dk_glClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil);
void dk_glClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat *value);
void dk_glClearBufferuiv(GLenum buffer, GLint drawbuffer, const GLuint *value);
void dk_glClearColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
void dk_glClearDepthf(GLfloat d);
void dk_glClearStencil(GLint s);
void dk_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);
void dk_glCompileShader(GLuint shader);
void dk_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat,
                               GLsizei width, GLsizei height, GLint border,
                               GLsizei imageSize, const void *data);
void dk_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                                  GLsizei width, GLsizei height, GLenum format,
                                  GLsizei imageSize, const void *data);
void dk_glCopyBufferSubData(GLenum readTarget, GLenum writeTarget, GLintptr readOffset, GLintptr writeOffset, GLsizeiptr size);
void dk_glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y, GLsizei width, GLsizei height, GLint border);
void dk_glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height);
GLuint dk_glCreateProgram(void);
GLuint dk_glCreateShader(GLenum type);
void dk_glCullFace(GLenum mode);
void dk_glDeleteBuffers(GLsizei n, const GLuint *buffers);
void dk_glDeleteFramebuffers(GLsizei n, const GLuint *framebuffers);
void dk_glDeleteProgram(GLuint program);
void dk_glDeleteRenderbuffers(GLsizei n, const GLuint *renderbuffers);
void dk_glDeleteSamplers(GLsizei n, const GLuint *samplers);
void dk_glDeleteShader(GLuint shader);
void dk_glDeleteTextures(GLsizei n, const GLuint *textures);
void dk_glDeleteVertexArrays(GLsizei n, const GLuint *arrays);
void dk_glDepthFunc(GLenum func);
void dk_glDepthMask(GLboolean flag);
void dk_glDepthRangef(GLfloat n, GLfloat f);
void dk_glDetachShader(GLuint program, GLuint shader);
void dk_glDisable(GLenum cap);
void dk_glDisableVertexAttribArray(GLuint index);
void dk_glDrawArrays(GLenum mode, GLint first, GLsizei count);
void dk_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instancecount);
void dk_glDrawBuffers(GLsizei n, const GLenum *bufs);
void dk_glTexStorage3D(GLenum target, GLsizei levels, GLenum internalformat,
                       GLsizei width, GLsizei height, GLsizei depth);
void dk_glTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
                        GLsizei width, GLsizei height, GLsizei depth,
                        GLenum format, GLenum type, const void *pixels);
void dk_glCompressedTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
                                  GLsizei width, GLsizei height, GLsizei depth,
                                  GLenum format, GLsizei imageSize, const void *data);
GLuint dk_glGetUniformBlockIndex(GLuint program, const GLchar *uniformBlockName);
void dk_glUniformBlockBinding(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding);
void dk_glGetActiveUniformBlockiv(GLuint program, GLuint uniformBlockIndex, GLenum pname, GLint *params);
void dk_glGetActiveUniformBlockName(GLuint program, GLuint uniformBlockIndex, GLsizei bufSize,
                                    GLsizei *length, GLchar *uniformBlockName);
void dk_glGetActiveUniformsiv(GLuint program, GLsizei uniformCount, const GLuint *uniformIndices,
                              GLenum pname, GLint *params);
void dk_glGetUniformIndices(GLuint program, GLsizei uniformCount, const GLchar *const *uniformNames,
                            GLuint *uniformIndices);
void dk_glGetProgramInterfaceiv(GLuint program, GLenum programInterface, GLenum pname, GLint *params);
GLuint dk_glGetProgramResourceIndex(GLuint program, GLenum programInterface, const GLchar *name);
void dk_glGetProgramResourceName(GLuint program, GLenum programInterface, GLuint index,
                                 GLsizei bufSize, GLsizei *length, GLchar *name);
void dk_glGetProgramResourceiv(GLuint program, GLenum programInterface, GLuint index,
                               GLsizei propCount, const GLenum *props, GLsizei bufSize,
                               GLsizei *length, GLint *params);
void dk_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices);
void dk_glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint basevertex);
void dk_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount);
void dk_glDrawElementsInstancedBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount, GLint basevertex);
void dk_glEnable(GLenum cap);
void dk_glEnableVertexAttribArray(GLuint index);
void dk_glFinish(void);
void dk_glFlush(void);
void dk_glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length);
void dk_glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
void dk_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
void dk_glFramebufferTextureLayer(GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer);
void dk_glFrontFace(GLenum mode);
void dk_glGenBuffers(GLsizei n, GLuint *buffers);
void dk_glGenerateMipmap(GLenum target);
void dk_glGenFramebuffers(GLsizei n, GLuint *framebuffers);
void dk_glGenRenderbuffers(GLsizei n, GLuint *renderbuffers);
void dk_glGenSamplers(GLsizei n, GLuint *samplers);
void dk_glGenTextures(GLsizei n, GLuint *textures);
void dk_glGenVertexArrays(GLsizei n, GLuint *arrays);
void dk_glGetActiveAttrib(GLuint program, GLuint index, GLsizei bufSize, GLsizei *length, GLint *size, GLenum *type, GLchar *name);
void dk_glGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei *length, GLint *size, GLenum *type, GLchar *name);
GLint dk_glGetAttribLocation(GLuint program, const GLchar *name);
void dk_glGetBooleanv(GLenum pname, GLboolean *data);
GLenum dk_glGetError(void);
void dk_glGetFloatv(GLenum pname, GLfloat *data);
void dk_glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint *params);
void dk_glGetIntegerv(GLenum pname, GLint *data);
void dk_glGetIntegeri_v(GLenum target, GLuint index, GLint *data);
void dk_glGetInternalformativ(GLenum target, GLenum internalformat, GLenum pname, GLsizei bufSize, GLint *params);
void dk_glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog);
void dk_glGetProgramiv(GLuint program, GLenum pname, GLint *params);
void dk_glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params);
void dk_glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog);
void dk_glGetShaderiv(GLuint shader, GLenum pname, GLint *params);
void dk_glGetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint *range, GLint *precision);
void dk_glGetShaderSource(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *source);
const GLubyte *dk_glGetString(GLenum name);
const GLubyte *dk_glGetStringi(GLenum name, GLuint index);
void dk_glGetTexLevelParameterfv(GLenum target, GLint level, GLenum pname, GLfloat *params);
void dk_glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *params);
void dk_glGetTexParameteriv(GLenum target, GLenum pname, GLint *params);
void dk_glGetUniformiv(GLuint program, GLint location, GLint *params);
GLint dk_glGetUniformLocation(GLuint program, const GLchar *name);
void dk_glGetVertexAttribiv(GLuint index, GLenum pname, GLint *params);
void dk_glInvalidateFramebuffer(GLenum target, GLsizei numAttachments, const GLenum *attachments);
GLboolean dk_glIsEnabled(GLenum cap);
GLboolean dk_glIsVertexArray(GLuint array);
void dk_glLinkProgram(GLuint program);
void *dk_glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access);
void dk_glPixelStorei(GLenum pname, GLint param);
void dk_glPolygonOffset(GLfloat factor, GLfloat units);
void dk_glReadBuffer(GLenum src);
void dk_glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels);
void dk_glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height);
void dk_glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height);
void dk_glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param);
void dk_glSamplerParameteri(GLuint sampler, GLenum pname, GLint param);
void dk_glScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void dk_glShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length);
void dk_glStencilFunc(GLenum func, GLint ref, GLuint mask);
void dk_glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask);
void dk_glStencilMask(GLuint mask);
void dk_glStencilMaskSeparate(GLenum face, GLuint mask);
void dk_glStencilOp(GLenum fail, GLenum zfail, GLenum zpass);
void dk_glStencilOpSeparate(GLenum face, GLenum sfail, GLenum dpfail, GLenum dppass);
void dk_glTexImage2D(GLenum target, GLint level, GLint internalformat,
                     GLsizei width, GLsizei height, GLint border,
                     GLenum format, GLenum type, const void *pixels);
void dk_glTexParameterf(GLenum target, GLenum pname, GLfloat param);
void dk_glTexParameteri(GLenum target, GLenum pname, GLint param);
void dk_glTexParameteriv(GLenum target, GLenum pname, const GLint *params);
void dk_glTexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height);
void dk_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                        GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels);
void dk_glUniform1f(GLint loc, GLfloat v0);
void dk_glUniform1fv(GLint loc, GLsizei count, const GLfloat *value);
void dk_glUniform1i(GLint loc, GLint v0);
void dk_glUniform1iv(GLint loc, GLsizei count, const GLint *value);
void dk_glUniform1uiv(GLint loc, GLsizei count, const GLuint *value);
void dk_glUniform2f(GLint loc, GLfloat v0, GLfloat v1);
void dk_glUniform2fv(GLint loc, GLsizei count, const GLfloat *value);
void dk_glUniform2iv(GLint loc, GLsizei count, const GLint *value);
void dk_glUniform2uiv(GLint loc, GLsizei count, const GLuint *value);
void dk_glUniform3f(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2);
void dk_glUniform3fv(GLint loc, GLsizei count, const GLfloat *value);
void dk_glUniform3iv(GLint loc, GLsizei count, const GLint *value);
void dk_glUniform3uiv(GLint loc, GLsizei count, const GLuint *value);
void dk_glUniform4f(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
void dk_glUniform4fv(GLint loc, GLsizei count, const GLfloat *value);
void dk_glUniform4iv(GLint loc, GLsizei count, const GLint *value);
void dk_glUniform4uiv(GLint loc, GLsizei count, const GLuint *value);
void dk_glUniformMatrix3fv(GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glUniformMatrix4fv(GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniform1f(GLuint program, GLint loc, GLfloat v0);
void dk_glProgramUniform1fv(GLuint program, GLint loc, GLsizei count, const GLfloat *value);
void dk_glProgramUniform1i(GLuint program, GLint loc, GLint v0);
void dk_glProgramUniform1iv(GLuint program, GLint loc, GLsizei count, const GLint *value);
void dk_glProgramUniform1uiv(GLuint program, GLint loc, GLsizei count, const GLuint *value);
void dk_glProgramUniform2fv(GLuint program, GLint loc, GLsizei count, const GLfloat *value);
void dk_glProgramUniform2iv(GLuint program, GLint loc, GLsizei count, const GLint *value);
void dk_glProgramUniform2uiv(GLuint program, GLint loc, GLsizei count, const GLuint *value);
void dk_glProgramUniform3fv(GLuint program, GLint loc, GLsizei count, const GLfloat *value);
void dk_glProgramUniform3iv(GLuint program, GLint loc, GLsizei count, const GLint *value);
void dk_glProgramUniform3uiv(GLuint program, GLint loc, GLsizei count, const GLuint *value);
void dk_glProgramUniform4fv(GLuint program, GLint loc, GLsizei count, const GLfloat *value);
void dk_glProgramUniform4iv(GLuint program, GLint loc, GLsizei count, const GLint *value);
void dk_glProgramUniform4uiv(GLuint program, GLint loc, GLsizei count, const GLuint *value);
void dk_glProgramUniformMatrix2fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix3fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix4fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix2x3fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix3x2fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix2x4fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix4x2fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix3x4fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
void dk_glProgramUniformMatrix4x3fv(GLuint program, GLint loc, GLsizei count, GLboolean transpose, const GLfloat *value);
GLboolean dk_glUnmapBuffer(GLenum target);
void dk_glUseProgram(GLuint program);
void dk_glValidateProgram(GLuint program);
void dk_glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w);
void dk_glVertexAttrib4fv(GLuint index, const GLfloat *v);
void dk_glVertexAttribDivisor(GLuint index, GLuint divisor);
void dk_glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer);
void dk_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer);
void dk_glViewport(GLint x, GLint y, GLsizei width, GLsizei height);

#endif /* DK_API_H */
