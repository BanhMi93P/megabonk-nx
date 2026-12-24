/* dk_gl_aliases.h -- Map GLES/EGL call names in imports.c/libc_shim.c/unity_imports.c
 * directly to native deko3d (dk_egl* / dk_gl*) when ND_BACKEND_DEKO3D is enabled. */
#ifndef DK_GL_ALIASES_H
#define DK_GL_ALIASES_H

#include "dk_api.h"

/* EGL */
#define eglGetDisplay             dk_eglGetDisplay
#define eglInitialize             dk_eglInitialize
#define eglTerminate              dk_eglTerminate
#define eglQueryString            dk_eglQueryString
#define eglGetConfigs             dk_eglGetConfigs
#define eglChooseConfig           dk_eglChooseConfig
#define eglGetConfigAttrib        dk_eglGetConfigAttrib
#define eglCreateWindowSurface    dk_eglCreateWindowSurface
#define eglCreatePbufferSurface   dk_eglCreatePbufferSurface
#define eglDestroySurface         dk_eglDestroySurface
#define eglQuerySurface           dk_eglQuerySurface
#define eglSurfaceAttrib          dk_eglSurfaceAttrib
#define eglCreateContext          dk_eglCreateContext
#define eglDestroyContext         dk_eglDestroyContext
#define eglMakeCurrent            dk_eglMakeCurrent
#define eglGetCurrentContext      dk_eglGetCurrentContext
#define eglGetCurrentSurface      dk_eglGetCurrentSurface
#define eglSwapBuffers            dk_eglSwapBuffers
#define eglSwapInterval           dk_eglSwapInterval
#define eglGetError               dk_eglGetError
#define eglGetProcAddress         dk_eglGetProcAddress

/* GLES */
#define glActiveTexture           dk_glActiveTexture
#define glAttachShader            dk_glAttachShader
#define glBindBuffer              dk_glBindBuffer
#define glBindFramebuffer         dk_glBindFramebuffer
#define glBindRenderbuffer        dk_glBindRenderbuffer
#define glBindTexture             dk_glBindTexture
#define glBlendEquationSeparate   dk_glBlendEquationSeparate
#define glBlendFunc               dk_glBlendFunc
#define glBufferData              dk_glBufferData
#define glClear                   dk_glClear
#define glClearColor              dk_glClearColor
#define glClearDepthf             dk_glClearDepthf
#define glClearStencil            dk_glClearStencil
#define glColorMask               dk_glColorMask
#define glCompileShader           dk_glCompileShader
#define glCompressedTexImage2D    dk_glCompressedTexImage2D
#define glCompressedTexSubImage2D dk_glCompressedTexSubImage2D
#define glCreateProgram           dk_glCreateProgram
#define glCreateShader            dk_glCreateShader
#define glCullFace                dk_glCullFace
#define glDeleteBuffers           dk_glDeleteBuffers
#define glDeleteFramebuffers      dk_glDeleteFramebuffers
#define glDeleteProgram           dk_glDeleteProgram
#define glDeleteRenderbuffers     dk_glDeleteRenderbuffers
#define glDeleteShader            dk_glDeleteShader
#define glDeleteTextures          dk_glDeleteTextures
#define glDepthFunc               dk_glDepthFunc
#define glDepthMask               dk_glDepthMask
#define glDisable                 dk_glDisable
#define glDisableVertexAttribArray dk_glDisableVertexAttribArray
#define glDrawArrays              dk_glDrawArrays
#define glDrawElements            dk_glDrawElements
#define glEnable                  dk_glEnable
#define glEnableVertexAttribArray dk_glEnableVertexAttribArray
#define glFramebufferRenderbuffer dk_glFramebufferRenderbuffer
#define glFramebufferTexture2D    dk_glFramebufferTexture2D
#define glGenBuffers              dk_glGenBuffers
#define glGenFramebuffers         dk_glGenFramebuffers
#define glGenRenderbuffers        dk_glGenRenderbuffers
#define glGenTextures             dk_glGenTextures
#define glGetAttribLocation       dk_glGetAttribLocation
#define glGetError                dk_glGetError
#define glGetProgramInfoLog       dk_glGetProgramInfoLog
#define glGetProgramiv            dk_glGetProgramiv
#define glGetShaderInfoLog        dk_glGetShaderInfoLog
#define glGetShaderiv             dk_glGetShaderiv
#define glGetUniformLocation      dk_glGetUniformLocation
#define glLinkProgram             dk_glLinkProgram
#define glPixelStorei             dk_glPixelStorei
#define glPolygonOffset           dk_glPolygonOffset
#define glReadPixels              dk_glReadPixels
#define glRenderbufferStorage     dk_glRenderbufferStorage
#define glScissor                 dk_glScissor
#define glShaderSource            dk_glShaderSource
#define glStencilFunc             dk_glStencilFunc
#define glStencilMask             dk_glStencilMask
#define glStencilOp               dk_glStencilOp
#define glTexImage2D              dk_glTexImage2D
#define glTexParameteri           dk_glTexParameteri
#define glTexSubImage2D           dk_glTexSubImage2D
#define glUniform1fv              dk_glUniform1fv
#define glUniform1i               dk_glUniform1i
#define glUniform2fv              dk_glUniform2fv
#define glUniform3fv              dk_glUniform3fv
#define glUniform4fv              dk_glUniform4fv
#define glUniformMatrix4fv        dk_glUniformMatrix4fv
#define glUseProgram              dk_glUseProgram
#define glVertexAttribPointer     dk_glVertexAttribPointer
#define glViewport                dk_glViewport

#endif /* DK_GL_ALIASES_H */
