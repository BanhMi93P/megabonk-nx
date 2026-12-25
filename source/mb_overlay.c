/* mb_overlay.c -- 1-draw-call cached VAO top-left GLES3 FPS counter (no background).
 *
 * Renders the 5x7 bitmap FPS string directly to FBO 0 via a single cached
 * GL_TRIANGLES draw call (with automatic scissor-clear fallback if shader init
 * ever fails), eliminating 80-100 per-frame u_blitter scissor clears.
 */
#include "mb_overlay.h"

#include <stdint.h>
#include <stdio.h>
#ifdef MB_BACKEND_DEKO3D
#include <deko3d.h>
#include "dkgles3/dk_api.h"
#else
#include <GLES3/gl3.h>
#endif
#include <switch.h>

#include "sd2_config.h"

typedef struct {
  int x, y, w, h;
} Rect;

#ifndef MB_BACKEND_DEKO3D
typedef struct {
  float x, y, r, g, b;
} OverlayVert;

#define MAX_OVERLAY_RECTS 128
#define MAX_OVERLAY_VERTS (MAX_OVERLAY_RECTS * 2 * 6)
#else
#define MAX_OVERLAY_RECTS 128
#endif

static uint64_t g_last_tick = 0;
static uint32_t g_frames_win = 0;
static int      g_fps_val = 0;

static Rect        g_rects[MAX_OVERLAY_RECTS];
static int         g_rect_count = 0;
static int         g_cache_fps = -1;
static int         g_cache_w = -1;
static int         g_cache_h = -1;

#ifndef MB_BACKEND_DEKO3D
static OverlayVert g_verts[MAX_OVERLAY_VERTS];
static int         g_vert_count = 0;
static GLuint g_prog = 0;
static GLuint g_vao = 0;
static GLuint g_vbo = 0;
static int    g_gl_failed = 0;
#endif

static const uint8_t *glyph_5x7(char c) {
  static const uint8_t kDigits[10][7] = {
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, /* 2 */
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E }, /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, /* 5 */
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C }, /* 9 */
  };
  static const uint8_t kF[7] = { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 };
  static const uint8_t kP[7] = { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 };
  static const uint8_t kS[7] = { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E };
  static const uint8_t kSp[7] = { 0, 0, 0, 0, 0, 0, 0 };
  if (c >= '0' && c <= '9') return kDigits[c - '0'];
  if (c == 'F') return kF;
  if (c == 'P') return kP;
  if (c == 'S') return kS;
  return kSp;
}

static void cache_push_rect(int fb_w, int fb_h, int x, int y, int w, int h) {
  if (g_rect_count >= MAX_OVERLAY_RECTS || x >= fb_w || y >= fb_h || w <= 0 || h <= 0) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > fb_w) w = fb_w - x;
  if (y + h > fb_h) h = fb_h - y;
  if (w <= 0 || h <= 0) return;
  g_rects[g_rect_count++] = (Rect){ x, y, w, h };
}

#ifndef MB_BACKEND_DEKO3D
static GLuint compile_shader(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  if (!s) return 0;
  glShaderSource(s, 1, &src, NULL);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { glDeleteShader(s); return 0; }
  return s;
}

static int overlay_gl_init(void) {
  if (g_prog && g_vao && g_vbo) return 1;
  if (g_gl_failed) return 0;

  static const char *kVS =
    "#version 100\n"
    "attribute vec2 aPos;\n"
    "attribute vec3 aCol;\n"
    "varying vec3 vCol;\n"
    "void main() {\n"
    "  vCol = aCol;\n"
    "  gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "}\n";
  static const char *kFS =
    "#version 100\n"
    "precision mediump float;\n"
    "varying vec3 vCol;\n"
    "void main() {\n"
    "  gl_FragColor = vec4(vCol, 1.0);\n"
    "}\n";

  GLuint vs = compile_shader(GL_VERTEX_SHADER, kVS);
  GLuint fs = compile_shader(GL_FRAGMENT_SHADER, kFS);
  if (!vs || !fs) {
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    g_gl_failed = 1;
    return 0;
  }

  GLuint p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glBindAttribLocation(p, 0, "aPos");
  glBindAttribLocation(p, 1, "aCol");
  glLinkProgram(p);
  glDeleteShader(vs);
  glDeleteShader(fs);

  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    glDeleteProgram(p);
    g_gl_failed = 1;
    return 0;
  }

  GLint prev_vao = 0, prev_vbo = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);

  glGenVertexArrays(1, &g_vao);
  glGenBuffers(1, &g_vbo);
  glBindVertexArray(g_vao);
  glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(OverlayVert), (const void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(OverlayVert), (const void *)(2 * sizeof(float)));

  glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev_vbo);
  glBindVertexArray((GLuint)prev_vao);

  g_prog = p;
  return 1;
}

static inline void emit_quad(OverlayVert **vp, int fb_w, int fb_h,
                             int x, int y, int w, int h,
                             float r, float g, float b) {
  float inv_w = 2.0f / (float)fb_w;
  float inv_h = 2.0f / (float)fb_h;
  float x0 = (float)x * inv_w - 1.0f;
  float x1 = (float)(x + w) * inv_w - 1.0f;
  float y0 = 1.0f - (float)y * inv_h;
  float y1 = 1.0f - (float)(y + h) * inv_h;
  OverlayVert *v = *vp;
  v[0] = (OverlayVert){ x0, y0, r, g, b };
  v[1] = (OverlayVert){ x0, y1, r, g, b };
  v[2] = (OverlayVert){ x1, y1, r, g, b };
  v[3] = (OverlayVert){ x0, y0, r, g, b };
  v[4] = (OverlayVert){ x1, y1, r, g, b };
  v[5] = (OverlayVert){ x1, y0, r, g, b };
  *vp = v + 6;
}

static void rebuild_overlay_cache(int fb_w, int fb_h, int fps, int upload_vbo) {
  g_rect_count = 0;
  g_cache_fps = fps;
  g_cache_w = fb_w;
  g_cache_h = fb_h;

  char buf[16];
  snprintf(buf, sizeof buf, "%d FPS", fps);
  const int scale = 2;
  int cx = 16;
  for (const char *s = buf; *s; s++) {
    const uint8_t *rows = glyph_5x7(*s);
    for (int ry = 0; ry < 7; ry++) {
      uint8_t bits = rows[ry];
      if (!bits) continue;
      int rx = 0;
      while (rx < 5) {
        while (rx < 5 && !(bits & (1u << (4 - rx)))) rx++;
        if (rx >= 5) break;
        int start = rx;
        while (rx < 5 && (bits & (1u << (4 - rx)))) rx++;
        cache_push_rect(fb_w, fb_h, cx + start * scale, 16 + ry * scale,
                        (rx - start) * scale, scale);
      }
    }
    cx += 6 * scale;
  }

  OverlayVert *vp = g_verts;
  for (int i = 0; i < g_rect_count; i++)
    emit_quad(&vp, fb_w, fb_h, g_rects[i].x + 1, g_rects[i].y + 1,
              g_rects[i].w, g_rects[i].h, 0.0f, 0.0f, 0.0f);
  for (int i = 0; i < g_rect_count; i++)
    emit_quad(&vp, fb_w, fb_h, g_rects[i].x, g_rects[i].y,
              g_rects[i].w, g_rects[i].h, 0.25f, 1.0f, 0.25f);
  g_vert_count = (int)(vp - g_verts);

  if (upload_vbo && g_vbo && g_vert_count > 0) {
    GLint prev_vbo = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(g_vert_count * sizeof(OverlayVert)),
                 g_verts, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev_vbo);
  }
}

static void draw_scissor_fallback(int fb_w, int fb_h) {
  GLint     prev_fbo = 0;
  GLboolean prev_scissor_en = glIsEnabled(GL_SCISSOR_TEST);
  GLint     prev_scissor[4] = {0};
  GLfloat   prev_clear[4] = {0};
  GLboolean prev_mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };

  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
  glGetIntegerv(GL_SCISSOR_BOX, prev_scissor);
  glGetFloatv(GL_COLOR_CLEAR_VALUE, prev_clear);
  glGetBooleanv(GL_COLOR_WRITEMASK, prev_mask);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glEnable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  for (int i = 0; i < g_rect_count; i++) {
    int gl_y = fb_h - (g_rects[i].y + 1) - g_rects[i].h;
    if (gl_y < 0) gl_y = 0;
    glScissor(g_rects[i].x + 1, gl_y, g_rects[i].w, g_rects[i].h);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  glClearColor(0.25f, 1.0f, 0.25f, 1.0f);
  for (int i = 0; i < g_rect_count; i++) {
    int gl_y = fb_h - g_rects[i].y - g_rects[i].h;
    glScissor(g_rects[i].x, gl_y, g_rects[i].w, g_rects[i].h);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  glColorMask(prev_mask[0], prev_mask[1], prev_mask[2], prev_mask[3]);
  glClearColor(prev_clear[0], prev_clear[1], prev_clear[2], prev_clear[3]);
  glScissor(prev_scissor[0], prev_scissor[1], prev_scissor[2], prev_scissor[3]);
  if (!prev_scissor_en) glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);
}
#endif /* !MB_BACKEND_DEKO3D */

#ifdef MB_BACKEND_DEKO3D
static void rebuild_dk_overlay_cache(int fb_w, int fb_h, int fps) {
  g_rect_count = 0;
  g_cache_fps = fps;
  g_cache_w = fb_w;
  g_cache_h = fb_h;

  char buf[16];
  snprintf(buf, sizeof buf, "%d FPS", fps);
  const int scale = 2;
  int cx = 16;
  for (const char *s = buf; *s; s++) {
    const uint8_t *rows = glyph_5x7(*s);
    for (int ry = 0; ry < 7; ry++) {
      uint8_t bits = rows[ry];
      if (!bits) continue;
      int rx = 0;
      while (rx < 5) {
        while (rx < 5 && !(bits & (1u << (4 - rx)))) rx++;
        if (rx >= 5) break;
        int start = rx;
        while (rx < 5 && (bits & (1u << (4 - rx)))) rx++;
        cache_push_rect(fb_w, fb_h, cx + start * scale, 16 + ry * scale,
                        (rx - start) * scale, scale);
      }
    }
    cx += 6 * scale;
  }
}
#endif

#ifdef MB_BACKEND_DEKO3D
static Mutex g_overlay_lock;

static void overlay_tick_and_build_dk(int fb_w, int fb_h) {
  uint64_t now = armGetSystemTick();
  if (!g_last_tick) {
    g_last_tick = now;
  } else {
    g_frames_win++;
    uint64_t dt_ns = armTicksToNs(now - g_last_tick);
    if (dt_ns >= 500000000ull) {
      g_fps_val = (int)((g_frames_win * 1000000000ull + dt_ns / 2) / dt_ns);
      if (g_fps_val > 999) g_fps_val = 999;
      g_frames_win = 0;
      g_last_tick = now;
    }
  }
  if (sd2_config.show_fps && fb_w > 0 && fb_h > 0 &&
      (g_fps_val != g_cache_fps || fb_w != g_cache_w || fb_h != g_cache_h)) {
    rebuild_dk_overlay_cache(fb_w, fb_h, g_fps_val);
  }
}

void mb_overlay_record_dk(void *dk_cmdbuf, const void *dk_target_view, int fb_w, int fb_h) {
  DkCmdBuf cmd = (DkCmdBuf)dk_cmdbuf;
  const DkImageView *cv = (const DkImageView *)dk_target_view;
  mutexLock(&g_overlay_lock);
  overlay_tick_and_build_dk(fb_w, fb_h);
  if (sd2_config.show_fps && cmd && cv && fb_w > 0 && fb_h > 0 && g_rect_count > 0) {
    dkCmdBufBarrier(cmd, DkBarrier_Fragments, 0);
    dkCmdBufBindRenderTargets(cmd, &cv, 1, NULL);
    DkColorWriteState cws;
    dkColorWriteStateDefaults(&cws);
    dkCmdBufBindColorWriteState(cmd, &cws);
    for (int i = 0; i < g_rect_count; i++) {
      int x = g_rects[i].x + 1, y = g_rects[i].y + 1, w = g_rects[i].w, h = g_rects[i].h;
      if (x < fb_w && y < fb_h) {
        if (x + w > fb_w) w = fb_w - x;
        if (y + h > fb_h) h = fb_h - y;
        if (w > 0 && h > 0) {
          DkScissor sc = { (uint32_t)x, (uint32_t)(fb_h - y - h), (uint32_t)w, (uint32_t)h };
          dkCmdBufSetScissors(cmd, 0, &sc, 1);
          dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
        }
      }
    }
    for (int i = 0; i < g_rect_count; i++) {
      int x = g_rects[i].x, y = g_rects[i].y, w = g_rects[i].w, h = g_rects[i].h;
      if (x < fb_w && y < fb_h) {
        if (x + w > fb_w) w = fb_w - x;
        if (y + h > fb_h) h = fb_h - y;
        if (w > 0 && h > 0) {
          DkScissor sc = { (uint32_t)x, (uint32_t)(fb_h - y - h), (uint32_t)w, (uint32_t)h };
          dkCmdBufSetScissors(cmd, 0, &sc, 1);
          dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0.25f, 1.0f, 0.25f, 1.0f);
        }
      }
    }
  }
  mutexUnlock(&g_overlay_lock);
}
#endif

void mb_overlay_draw(int fb_w, int fb_h) {
#ifdef MB_BACKEND_DEKO3D
  mutexLock(&g_overlay_lock);
  overlay_tick_and_build_dk(fb_w, fb_h);
  if (!sd2_config.show_fps || fb_w <= 0 || fb_h <= 0 || g_rect_count <= 0) {
    mutexUnlock(&g_overlay_lock);
    return;
  }
  dkgles_draw_overlay_begin(fb_w, fb_h);
  for (int i = 0; i < g_rect_count; i++)
    dkgles_draw_overlay_rect(fb_w, fb_h, g_rects[i].x + 1, g_rects[i].y + 1,
                             g_rects[i].w, g_rects[i].h, 0.0f, 0.0f, 0.0f);
  for (int i = 0; i < g_rect_count; i++)
    dkgles_draw_overlay_rect(fb_w, fb_h, g_rects[i].x, g_rects[i].y,
                             g_rects[i].w, g_rects[i].h, 0.25f, 1.0f, 0.25f);
  dkgles_draw_overlay_end();
  mutexUnlock(&g_overlay_lock);
#else
  uint64_t now = armGetSystemTick();
  if (!g_last_tick) {
    g_last_tick = now;
  } else {
    g_frames_win++;
    uint64_t dt_ns = armTicksToNs(now - g_last_tick);
    if (dt_ns >= 500000000ull) {
      g_fps_val = (int)((g_frames_win * 1000000000ull + dt_ns / 2) / dt_ns);
      if (g_fps_val > 999) g_fps_val = 999;
      g_frames_win = 0;
      g_last_tick = now;
    }
  }

  if (!sd2_config.show_fps || fb_w <= 0 || fb_h <= 0)
    return;

  int gl_ok = overlay_gl_init();
  int need_rebuild = (g_fps_val != g_cache_fps || fb_w != g_cache_w || fb_h != g_cache_h);
  if (need_rebuild)
    rebuild_overlay_cache(fb_w, fb_h, g_fps_val, gl_ok);

  if (!gl_ok) {
    draw_scissor_fallback(fb_w, fb_h);
    return;
  }

  if (g_vert_count <= 0)
    return;

  GLint     prev_fbo = 0, prev_prog = 0, prev_vao = 0;
  GLint     prev_vp[4] = {0};
  GLboolean prev_mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
  GLboolean prev_depth = glIsEnabled(GL_DEPTH_TEST);
  GLboolean prev_cull  = glIsEnabled(GL_CULL_FACE);
  GLboolean prev_blend = glIsEnabled(GL_BLEND);
  GLboolean prev_sciss = glIsEnabled(GL_SCISSOR_TEST);

  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
  glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
  glGetIntegerv(GL_VIEWPORT, prev_vp);
  glGetBooleanv(GL_COLOR_WRITEMASK, prev_mask);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, fb_w, fb_h);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  if (prev_depth) glDisable(GL_DEPTH_TEST);
  if (prev_cull)  glDisable(GL_CULL_FACE);
  if (prev_blend) glDisable(GL_BLEND);
  if (prev_sciss) glDisable(GL_SCISSOR_TEST);

  glUseProgram(g_prog);
  glBindVertexArray(g_vao);
  glDrawArrays(GL_TRIANGLES, 0, g_vert_count);

  glBindVertexArray((GLuint)prev_vao);
  glUseProgram((GLuint)prev_prog);
  glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
  glColorMask(prev_mask[0], prev_mask[1], prev_mask[2], prev_mask[3]);
  if (prev_depth) glEnable(GL_DEPTH_TEST);
  if (prev_cull)  glEnable(GL_CULL_FACE);
  if (prev_blend) glEnable(GL_BLEND);
  if (prev_sciss) glEnable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);
#endif
}
