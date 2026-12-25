/* dk_draw.c -- Native Deko3D draw calls, clears, state emission & GL queries. */
#include "dk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../util.h"

static inline void debug_log_commit(void) { /* nd_log_write already flushes */ }

/* ---- Enum mappers ------------------------------------------------------ */
DkBlendOp dkgles_map_blend_op(GLenum e) {
  switch (e) {
    case GL_FUNC_SUBTRACT:         return DkBlendOp_Sub;
    case GL_FUNC_REVERSE_SUBTRACT: return DkBlendOp_RevSub;
    case GL_MIN:                   return DkBlendOp_Min;
    case GL_MAX:                   return DkBlendOp_Max;
    case GL_FUNC_ADD:
    default:                       return DkBlendOp_Add;
  }
}

DkBlendFactor dkgles_map_blend_factor(GLenum e) {
  switch (e) {
    case GL_ZERO:                     return DkBlendFactor_Zero;
    case GL_ONE:                      return DkBlendFactor_One;
    case GL_SRC_COLOR:                return DkBlendFactor_SrcColor;
    case GL_ONE_MINUS_SRC_COLOR:      return DkBlendFactor_InvSrcColor;
    case GL_SRC_ALPHA:                return DkBlendFactor_SrcAlpha;
    case GL_ONE_MINUS_SRC_ALPHA:      return DkBlendFactor_InvSrcAlpha;
    case GL_DST_ALPHA:                return DkBlendFactor_DstAlpha;
    case GL_ONE_MINUS_DST_ALPHA:      return DkBlendFactor_InvDstAlpha;
    case GL_DST_COLOR:                return DkBlendFactor_DstColor;
    case GL_ONE_MINUS_DST_COLOR:      return DkBlendFactor_InvDstColor;
    case GL_SRC_ALPHA_SATURATE:       return DkBlendFactor_SrcAlphaSaturate;
    case GL_CONSTANT_COLOR:           return DkBlendFactor_ConstColor;
    case GL_ONE_MINUS_CONSTANT_COLOR: return DkBlendFactor_InvConstColor;
    case GL_CONSTANT_ALPHA:           return DkBlendFactor_ConstAlpha;
    case GL_ONE_MINUS_CONSTANT_ALPHA: return DkBlendFactor_InvConstAlpha;
    default:                          return DkBlendFactor_One;
  }
}

DkStencilOp dkgles_map_stencil_op(GLenum e) {
  switch (e) {
    case GL_ZERO:      return DkStencilOp_Zero;
    case GL_REPLACE:   return DkStencilOp_Replace;
    case GL_INCR:      return DkStencilOp_Incr;
    case GL_DECR:      return DkStencilOp_Decr;
    case GL_INVERT:    return DkStencilOp_Invert;
    case GL_INCR_WRAP: return DkStencilOp_IncrWrap;
    case GL_DECR_WRAP: return DkStencilOp_DecrWrap;
    case GL_KEEP:
    default:           return DkStencilOp_Keep;
  }
}

static DkPrimitive map_prim(GLenum mode) {
  switch (mode) {
    case GL_POINTS:         return DkPrimitive_Points;
    case GL_LINES:          return DkPrimitive_Lines;
    case GL_LINE_LOOP:      return DkPrimitive_LineLoop;
    case GL_LINE_STRIP:     return DkPrimitive_LineStrip;
    case GL_TRIANGLE_STRIP: return DkPrimitive_TriangleStrip;
    case GL_TRIANGLE_FAN:   return DkPrimitive_TriangleFan;
    case GL_TRIANGLES:
    default:                return DkPrimitive_Triangles;
  }
}

static int gl_type_bytes(GLenum t) {
  switch (t) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:  return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
    case GL_HALF_FLOAT:
    case 0x8D61 /* GL_HALF_FLOAT_OES */: return 2;
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT:
    default:                return 4;
  }
}

static DkVtxAttribSize map_vtx_size(GLint comps, GLenum type) {
  if (type == GL_UNSIGNED_INT_2_10_10_10_REV || type == GL_INT_2_10_10_10_REV)
    return DkVtxAttribSize_10_10_10_2;
  int b = gl_type_bytes(type);
  if (b == 1) {
    if (comps == 1) return DkVtxAttribSize_1x8;
    if (comps == 2) return DkVtxAttribSize_2x8;
    if (comps == 3) return DkVtxAttribSize_3x8;
    return DkVtxAttribSize_4x8;
  }
  if (b == 2) {
    if (comps == 1) return DkVtxAttribSize_1x16;
    if (comps == 2) return DkVtxAttribSize_2x16;
    if (comps == 3) return DkVtxAttribSize_3x16;
    return DkVtxAttribSize_4x16;
  }
  if (comps == 1) return DkVtxAttribSize_1x32;
  if (comps == 2) return DkVtxAttribSize_2x32;
  if (comps == 3) return DkVtxAttribSize_3x32;
  return DkVtxAttribSize_4x32;
}

static DkVtxAttribType map_vtx_type(GLenum type, GLboolean norm, int is_int) {
  if (type == GL_FLOAT || type == GL_HALF_FLOAT || type == 0x8D61 /* GL_HALF_FLOAT_OES */)
    return DkVtxAttribType_Float;
  if (is_int) {
    return (type == GL_BYTE || type == GL_SHORT || type == GL_INT || type == GL_INT_2_10_10_10_REV)
             ? DkVtxAttribType_Sint : DkVtxAttribType_Uint;
  }
  if (type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT ||
      type == GL_UNSIGNED_INT || type == GL_UNSIGNED_INT_2_10_10_10_REV) {
    return norm ? DkVtxAttribType_Unorm : DkVtxAttribType_Uscaled;
  }
  return norm ? DkVtxAttribType_Snorm : DkVtxAttribType_Sscaled;
}

/* ---- Render target binding --------------------------------------------- */
void dkgles_flush_rt(void) {
  dkgles_ensure_frame();
  if (g_dk.rt_bound && g_dk.rt_fbo_bound == g_dk.cur_draw_fbo) return;

  const DkImageView *cvs[DK_MAX_MRT] = { NULL, NULL, NULL, NULL };
  DkImageView cv_views[DK_MAX_MRT];
  const DkImageView *dv = NULL;
  DkImageView dv_view;
  uint32_t nc = 0;
  int w = g_dk.fb_w, h = g_dk.fb_h;

  if (g_dk.cur_draw_fbo == 0) {
    cvs[0] = g_dk.lsfg_rt_view ? g_dk.lsfg_rt_view : &g_dk.sc_views[g_dk.sc_slot];
    dv = &g_dk.sc_depth_view;
    nc = 1;
  } else if (g_dk.cur_draw_fbo < DK_MAX_FBOS && g_dk.fbos[g_dk.cur_draw_fbo].used) {
    DkGlesFbo *f = &g_dk.fbos[g_dk.cur_draw_fbo];
    int nb = (f->num_draw_bufs > 0) ? f->num_draw_bufs : 1;
    if (nb > DK_MAX_MRT) nb = DK_MAX_MRT;
    for (int i = 0; i < nb; i++) {
      GLenum db = (f->num_draw_bufs > 0) ? f->draw_bufs[i] : GL_COLOR_ATTACHMENT0;
      if (db < GL_COLOR_ATTACHMENT0 || db >= GL_COLOR_ATTACHMENT0 + DK_MAX_MRT) continue;
      int att = (int)(db - GL_COLOR_ATTACHMENT0);
      GLuint cid = f->color_id[att];
      if (!cid) continue;
      if (f->color_is_rbo[att] && cid < DK_MAX_RBOS && g_dk.rbos[cid].has_storage) {
        cvs[nc++] = &g_dk.rbos[cid].dk_view;
        if (nc == 1) { w = g_dk.rbos[cid].width; h = g_dk.rbos[cid].height; }
      } else if (!f->color_is_rbo[att] && cid < DK_MAX_TEXTURES && g_dk.textures[cid].has_storage) {
        DkGlesTexture *ct = &g_dk.textures[cid];
        int lvl = f->color_level[att];
        int layer = f->color_layer[att];
        if (lvl < 0) lvl = 0;
        if (layer < 0) layer = 0;
        uint32_t nc_idx = nc;
        if (lvl > 0 || layer > 0 || ct->dk_view.mipLevelOffset != 0 || ct->dk_view.mipLevelCount != 1) {
          cv_views[nc_idx] = ct->dk_view;
          cv_views[nc_idx].mipLevelOffset = (uint8_t)lvl;
          cv_views[nc_idx].mipLevelCount = 1;
          cv_views[nc_idx].layerOffset = (uint16_t)layer;
          cv_views[nc_idx].layerCount = 1;
          cvs[nc++] = &cv_views[nc_idx];
        } else {
          cvs[nc++] = &ct->dk_view;
        }
        if (nc == 1) {
          w = ct->width >> lvl; if (w < 1) w = 1;
          h = ct->height >> lvl; if (h < 1) h = 1;
        }
      }
    }
    if (f->depth_id > 0) {
      if (f->depth_is_rbo && f->depth_id < DK_MAX_RBOS && g_dk.rbos[f->depth_id].has_storage) {
        dv = &g_dk.rbos[f->depth_id].dk_view;
        if (nc == 0) { w = g_dk.rbos[f->depth_id].width; h = g_dk.rbos[f->depth_id].height; }
      } else if (!f->depth_is_rbo && f->depth_id < DK_MAX_TEXTURES && g_dk.textures[f->depth_id].has_storage) {
        DkGlesTexture *dt = &g_dk.textures[f->depth_id];
        int lvl = f->depth_level;
        if (lvl < 0) lvl = 0;
        if (lvl > 0 || dt->dk_view.mipLevelOffset != 0 || dt->dk_view.mipLevelCount != 1) {
          dv_view = dt->dk_view;
          dv_view.mipLevelOffset = (uint8_t)lvl;
          dv_view.mipLevelCount = 1;
          dv = &dv_view;
        } else {
          dv = &dt->dk_view;
        }
        if (nc == 0) {
          w = dt->width >> lvl; if (w < 1) w = 1;
          h = dt->height >> lvl; if (h < 1) h = 1;
        }
      }
    }
  }

  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Fragments, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache | DkInvalidateFlags_Zcull);
  if (nc > 0) {
    dkCmdBufBindRenderTargets(g_dk.cmdbuf, cvs, nc, dv);
  } else {
    dkCmdBufBindRenderTargets(g_dk.cmdbuf, NULL, 0, dv);
  }
  g_dk.rt_bound = 1;
  g_dk.rt_fbo_bound = g_dk.cur_draw_fbo;
  g_dk.rt_w = w;
  g_dk.rt_h = h;
  g_dk.state_dirty |= DK_DIRTY_VP | DK_DIRTY_SCISSOR;
  g_dk.perf_fbo_sw++;
}

/* ---- State setters ----------------------------------------------------- */
void dk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
  if (g_dk.vp_x != x || g_dk.vp_y != y || g_dk.vp_w != w || g_dk.vp_h != h) {
    g_dk.vp_x = x; g_dk.vp_y = y; g_dk.vp_w = w; g_dk.vp_h = h;
    g_dk.state_dirty |= DK_DIRTY_VP;
  }
}
void dk_glDepthRangef(GLfloat n, GLfloat f) {
  if (g_dk.depth_near != n || g_dk.depth_far != f) {
    g_dk.depth_near = n; g_dk.depth_far = f;
    g_dk.state_dirty |= DK_DIRTY_VP;
  }
}
void dk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
  if (g_dk.sc_x != x || g_dk.sc_y != y || g_dk.sc_w != w || g_dk.sc_h != h) {
    g_dk.sc_x = x; g_dk.sc_y = y; g_dk.sc_w = w; g_dk.sc_h = h;
    g_dk.state_dirty |= DK_DIRTY_SCISSOR;
  }
}
void dk_glEnable(GLenum cap) {
  switch (cap) {
    case GL_CULL_FACE:           if (!g_dk.cull_enable) { g_dk.cull_enable = 1; g_dk.state_dirty |= DK_DIRTY_RASTER; } break;
    case GL_BLEND:               if (!g_dk.blend_enable) { g_dk.blend_enable = 1; g_dk.state_dirty |= DK_DIRTY_COLOR | DK_DIRTY_BLEND; } break;
    case GL_DEPTH_TEST:          if (!g_dk.depth_test) { g_dk.depth_test = 1; g_dk.state_dirty |= DK_DIRTY_DEPTH; } break;
    case GL_STENCIL_TEST:        if (!g_dk.stencil_test) { g_dk.stencil_test = 1; g_dk.state_dirty |= DK_DIRTY_DEPTH; } break;
    case GL_SCISSOR_TEST:        if (!g_dk.sc_enable) { g_dk.sc_enable = 1; g_dk.state_dirty |= DK_DIRTY_SCISSOR; } break;
    case GL_POLYGON_OFFSET_FILL: if (!g_dk.poly_offset_fill) { g_dk.poly_offset_fill = 1; g_dk.state_dirty |= DK_DIRTY_RASTER; } break;
    default: break;
  }
}
void dk_glDisable(GLenum cap) {
  switch (cap) {
    case GL_CULL_FACE:           if (g_dk.cull_enable) { g_dk.cull_enable = 0; g_dk.state_dirty |= DK_DIRTY_RASTER; } break;
    case GL_BLEND:               if (g_dk.blend_enable) { g_dk.blend_enable = 0; g_dk.state_dirty |= DK_DIRTY_COLOR | DK_DIRTY_BLEND; } break;
    case GL_DEPTH_TEST:          if (g_dk.depth_test) { g_dk.depth_test = 0; g_dk.state_dirty |= DK_DIRTY_DEPTH; } break;
    case GL_STENCIL_TEST:        if (g_dk.stencil_test) { g_dk.stencil_test = 0; g_dk.state_dirty |= DK_DIRTY_DEPTH; } break;
    case GL_SCISSOR_TEST:        if (g_dk.sc_enable) { g_dk.sc_enable = 0; g_dk.state_dirty |= DK_DIRTY_SCISSOR; } break;
    case GL_POLYGON_OFFSET_FILL: if (g_dk.poly_offset_fill) { g_dk.poly_offset_fill = 0; g_dk.state_dirty |= DK_DIRTY_RASTER; } break;
    default: break;
  }
}
GLboolean dk_glIsEnabled(GLenum cap) {
  switch (cap) {
    case GL_CULL_FACE:           return g_dk.cull_enable ? GL_TRUE : GL_FALSE;
    case GL_BLEND:               return g_dk.blend_enable ? GL_TRUE : GL_FALSE;
    case GL_DEPTH_TEST:          return g_dk.depth_test ? GL_TRUE : GL_FALSE;
    case GL_STENCIL_TEST:        return g_dk.stencil_test ? GL_TRUE : GL_FALSE;
    case GL_SCISSOR_TEST:        return g_dk.sc_enable ? GL_TRUE : GL_FALSE;
    case GL_POLYGON_OFFSET_FILL: return g_dk.poly_offset_fill ? GL_TRUE : GL_FALSE;
    default:                     return GL_FALSE;
  }
}
void dk_glCullFace(GLenum mode) {
  if (g_dk.cull_mode != mode) { g_dk.cull_mode = mode; g_dk.state_dirty |= DK_DIRTY_RASTER; }
}
void dk_glFrontFace(GLenum mode) {
  if (g_dk.front_face != mode) { g_dk.front_face = mode; g_dk.state_dirty |= DK_DIRTY_RASTER; }
}
void dk_glPolygonOffset(GLfloat f, GLfloat u) {
  if (g_dk.poly_offset_factor != f || g_dk.poly_offset_units != u) {
    g_dk.poly_offset_factor = f; g_dk.poly_offset_units = u;
    g_dk.state_dirty |= DK_DIRTY_RASTER;
  }
}
void dk_glBlendFunc(GLenum s, GLenum d) {
  if (g_dk.blend_src_rgb != s || g_dk.blend_src_a != s || g_dk.blend_dst_rgb != d || g_dk.blend_dst_a != d) {
    g_dk.blend_src_rgb = g_dk.blend_src_a = s; g_dk.blend_dst_rgb = g_dk.blend_dst_a = d;
    g_dk.state_dirty |= DK_DIRTY_BLEND;
  }
}
void dk_glBlendFuncSeparate(GLenum sr, GLenum dr, GLenum sa, GLenum da) {
  if (g_dk.blend_src_rgb != sr || g_dk.blend_dst_rgb != dr || g_dk.blend_src_a != sa || g_dk.blend_dst_a != da) {
    g_dk.blend_src_rgb = sr; g_dk.blend_dst_rgb = dr; g_dk.blend_src_a = sa; g_dk.blend_dst_a = da;
    g_dk.state_dirty |= DK_DIRTY_BLEND;
  }
}
void dk_glBlendEquation(GLenum m) {
  if (g_dk.blend_eq_rgb != m || g_dk.blend_eq_a != m) {
    g_dk.blend_eq_rgb = g_dk.blend_eq_a = m;
    g_dk.state_dirty |= DK_DIRTY_BLEND;
  }
}
void dk_glBlendEquationSeparate(GLenum mr, GLenum ma) {
  if (g_dk.blend_eq_rgb != mr || g_dk.blend_eq_a != ma) {
    g_dk.blend_eq_rgb = mr; g_dk.blend_eq_a = ma;
    g_dk.state_dirty |= DK_DIRTY_BLEND;
  }
}
void dk_glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  if (g_dk.blend_const[0] != r || g_dk.blend_const[1] != g || g_dk.blend_const[2] != b || g_dk.blend_const[3] != a) {
    g_dk.blend_const[0] = r; g_dk.blend_const[1] = g; g_dk.blend_const[2] = b; g_dk.blend_const[3] = a;
    g_dk.state_dirty |= DK_DIRTY_BLEND;
  }
}
void dk_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
  if (g_dk.color_mask[0] != r || g_dk.color_mask[1] != g || g_dk.color_mask[2] != b || g_dk.color_mask[3] != a) {
    g_dk.color_mask[0] = r; g_dk.color_mask[1] = g; g_dk.color_mask[2] = b; g_dk.color_mask[3] = a;
    g_dk.state_dirty |= DK_DIRTY_CWRITE;
  }
}
void dk_glDepthFunc(GLenum f) {
  if (g_dk.depth_func != f) { g_dk.depth_func = f; g_dk.state_dirty |= DK_DIRTY_DEPTH; }
}
void dk_glDepthMask(GLboolean f) {
  int w = f ? 1 : 0;
  if (g_dk.depth_write != w) { g_dk.depth_write = w; g_dk.state_dirty |= DK_DIRTY_DEPTH; }
}
void dk_glStencilFunc(GLenum f, GLint r, GLuint m) {
  if (g_dk.st_func_f != f || g_dk.st_func_b != f || g_dk.st_ref_f != r || g_dk.st_ref_b != r || g_dk.st_mask_f != m || g_dk.st_mask_b != m) {
    g_dk.st_func_f = g_dk.st_func_b = f; g_dk.st_ref_f = g_dk.st_ref_b = r; g_dk.st_mask_f = g_dk.st_mask_b = m;
    g_dk.state_dirty |= DK_DIRTY_DEPTH;
  }
}
void dk_glStencilFuncSeparate(GLenum face, GLenum f, GLint r, GLuint m) {
  int chg = 0;
  if (face == GL_FRONT || face == GL_FRONT_AND_BACK) {
    if (g_dk.st_func_f != f || g_dk.st_ref_f != r || g_dk.st_mask_f != m) { g_dk.st_func_f = f; g_dk.st_ref_f = r; g_dk.st_mask_f = m; chg = 1; }
  }
  if (face == GL_BACK || face == GL_FRONT_AND_BACK) {
    if (g_dk.st_func_b != f || g_dk.st_ref_b != r || g_dk.st_mask_b != m) { g_dk.st_func_b = f; g_dk.st_ref_b = r; g_dk.st_mask_b = m; chg = 1; }
  }
  if (chg) g_dk.state_dirty |= DK_DIRTY_DEPTH;
}
void dk_glStencilMask(GLuint m) {
  if (g_dk.st_wmask_f != m || g_dk.st_wmask_b != m) {
    g_dk.st_wmask_f = g_dk.st_wmask_b = m;
    g_dk.state_dirty |= DK_DIRTY_DEPTH;
  }
}
void dk_glStencilMaskSeparate(GLenum face, GLuint m) {
  int chg = 0;
  if ((face == GL_FRONT || face == GL_FRONT_AND_BACK) && g_dk.st_wmask_f != m) {
    g_dk.st_wmask_f = m; chg = 1;
  }
  if ((face == GL_BACK || face == GL_FRONT_AND_BACK) && g_dk.st_wmask_b != m) {
    g_dk.st_wmask_b = m; chg = 1;
  }
  if (chg) g_dk.state_dirty |= DK_DIRTY_DEPTH;
}
void dk_glStencilOp(GLenum sf, GLenum df, GLenum dp) {
  if (g_dk.st_sfail_f != sf || g_dk.st_sfail_b != sf || g_dk.st_dfail_f != df || g_dk.st_dfail_b != df || g_dk.st_dpass_f != dp || g_dk.st_dpass_b != dp) {
    g_dk.st_sfail_f = g_dk.st_sfail_b = sf; g_dk.st_dfail_f = g_dk.st_dfail_b = df; g_dk.st_dpass_f = g_dk.st_dpass_b = dp;
    g_dk.state_dirty |= DK_DIRTY_DEPTH;
  }
}
void dk_glStencilOpSeparate(GLenum face, GLenum sf, GLenum df, GLenum dp) {
  int chg = 0;
  if (face == GL_FRONT || face == GL_FRONT_AND_BACK) {
    if (g_dk.st_sfail_f != sf || g_dk.st_dfail_f != df || g_dk.st_dpass_f != dp) { g_dk.st_sfail_f = sf; g_dk.st_dfail_f = df; g_dk.st_dpass_f = dp; chg = 1; }
  }
  if (face == GL_BACK || face == GL_FRONT_AND_BACK) {
    if (g_dk.st_sfail_b != sf || g_dk.st_dfail_b != df || g_dk.st_dpass_b != dp) { g_dk.st_sfail_b = sf; g_dk.st_dfail_b = df; g_dk.st_dpass_b = dp; chg = 1; }
  }
  if (chg) g_dk.state_dirty |= DK_DIRTY_DEPTH;
}
void dk_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  g_dk.clear_color[0] = r; g_dk.clear_color[1] = g; g_dk.clear_color[2] = b; g_dk.clear_color[3] = a;
}
void dk_glClearDepthf(GLfloat d) { g_dk.clear_depth = d; }
void dk_glClearStencil(GLint s) { g_dk.clear_stencil = s; }

/* ---- Clears ------------------------------------------------------------ */
static void apply_scissor(void) {
  int x = g_dk.sc_enable ? g_dk.sc_x : 0;
  int y = g_dk.sc_enable ? g_dk.sc_y : 0;
  int w = g_dk.sc_enable ? g_dk.sc_w : g_dk.rt_w;
  int h = g_dk.sc_enable ? g_dk.sc_h : g_dk.rt_h;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (w < 0) w = 0;
  if (h < 0) h = 0;
  if (x > g_dk.rt_w) { x = g_dk.rt_w; w = 0; }
  if (y > g_dk.rt_h) { y = g_dk.rt_h; h = 0; }
  if (x + w > g_dk.rt_w) w = g_dk.rt_w - x;
  if (y + h > g_dk.rt_h) h = g_dk.rt_h - y;
  if (w < 0) w = 0;
  if (h < 0) h = 0;
  DkScissor sc = { (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h };
  dkCmdBufSetScissors(g_dk.cmdbuf, 0, &sc, 1);
}

void dk_glClear(GLbitfield mask) {
  dkgles_flush_rt();
  apply_scissor();
  if (mask & GL_COLOR_BUFFER_BIT) {
    uint32_t cm = (g_dk.color_mask[0] ? DkColorMask_R : 0) |
                  (g_dk.color_mask[1] ? DkColorMask_G : 0) |
                  (g_dk.color_mask[2] ? DkColorMask_B : 0) |
                  (g_dk.color_mask[3] ? DkColorMask_A : 0);
    dkCmdBufClearColorFloat(g_dk.cmdbuf, 0, cm,
                            g_dk.clear_color[0], g_dk.clear_color[1],
                            g_dk.clear_color[2], g_dk.clear_color[3]);
  }
  if ((mask & GL_DEPTH_BUFFER_BIT) || (mask & GL_STENCIL_BUFFER_BIT)) {
    dkCmdBufClearDepthStencil(g_dk.cmdbuf,
                              (mask & GL_DEPTH_BUFFER_BIT) != 0, g_dk.clear_depth,
                              (mask & GL_STENCIL_BUFFER_BIT) ? 0xFF : 0x00,
                              (uint8_t)(g_dk.clear_stencil & 0xFF));
  }
  g_dk.state_dirty |= DK_DIRTY_SCISSOR | DK_DIRTY_CWRITE;
}

void dk_glClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat *value) {
  if (!value) return;
  dkgles_flush_rt();
  apply_scissor();
  if (buffer == GL_COLOR && drawbuffer >= 0 && drawbuffer < DK_MAX_MRT) {
    dkCmdBufClearColorFloat(g_dk.cmdbuf, (uint32_t)drawbuffer, DkColorMask_RGBA, value[0], value[1], value[2], value[3]);
  } else if (buffer == GL_DEPTH) {
    dkCmdBufClearDepthStencil(g_dk.cmdbuf, true, value[0], 0, 0);
  }
}

void dk_glClearBufferuiv(GLenum buffer, GLint drawbuffer, const GLuint *value) {
  if (!value) return;
  dkgles_flush_rt();
  if (buffer == GL_COLOR && drawbuffer >= 0 && drawbuffer < DK_MAX_MRT) {
    dkCmdBufClearColorUint(g_dk.cmdbuf, (uint32_t)drawbuffer, DkColorMask_RGBA, value[0], value[1], value[2], value[3]);
  }
}

void dk_glClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil) {
  (void)buffer; (void)drawbuffer;
  dkgles_flush_rt();
  dkCmdBufClearDepthStencil(g_dk.cmdbuf, true, depth, 0xFF, (uint8_t)(stencil & 0xFF));
}

/* ---- Draw state emission ----------------------------------------------- */
static int prepare_draw(uint32_t client_vtx_hint) {
  if (g_dk.cur_program == 0 || g_dk.cur_program >= DK_MAX_PROGRAMS) return 0;
  DkGlesProgram *p = &g_dk.programs[g_dk.cur_program];
  if (!p->used || !p->linked || !p->vs || !p->fs) {
    static int n_pd;
    if (n_pd < 3) { n_pd++; debugPrintf("[dkgles3] skip draw prog=%u used=%d linked=%d vs=%p fs=%p\n", g_dk.cur_program, p->used, p->linked, (void*)p->vs, (void*)p->fs); }
    return 0;
  }

  dkgles_ensure_frame();
  uint64_t prep_t0 = armGetSystemTick();

  /* Stage all dynamic VBO/client/default-attrib data FIRST, then UBOs, BEFORE
   * binding RT or pipeline state so a mid-frame staging flush can never
   * invalidate already-staged UBO GPU addresses or emitted draw state! */
  DkGlesVao *vao = (g_dk.cur_vao > 0 && g_dk.cur_vao < DK_MAX_VAOS && g_dk.vaos[g_dk.cur_vao].used)
                     ? &g_dk.vaos[g_dk.cur_vao] : &g_dk.default_vao;
  DkVtxAttribState attribs[DK_MAX_ATTRIBS];
  DkVtxBufferState bufs[DK_MAX_ATTRIBS];
  DkBufExtents exts[DK_MAX_ATTRIBS];
  uint32_t used_mask = 0;
  int max_loc = -1;
  DkGpuAddr vs_ubo_gpu = 0;
  uint32_t vs_ubo_sz = 0;
  DkGpuAddr fs_ubo_gpu = 0;
  uint32_t fs_ubo_sz = 0;
  DkGpuAddr blk_gpu[DK_MAX_UBO_BINDINGS];
  uint32_t  blk_sz[DK_MAX_UBO_BINDINGS];

  for (int stage_try = 0; stage_try < 2; stage_try++) {
  uint32_t stage_gen = g_dk.flush_gen;
  used_mask = 0;
  max_loc = -1;
  vs_ubo_gpu = 0;
  vs_ubo_sz = 0;
  fs_ubo_gpu = 0;
  fs_ubo_sz = 0;
  memset(blk_gpu, 0, sizeof(blk_gpu));
  memset(blk_sz, 0, sizeof(blk_sz));

  for (uint32_t i = 0; i < p->vs->num_attribs && i < DK_MAX_ATTRIBS; i++) {
    const DkPackAttr *pa = &p->vs->attribs[i];
    if (pa->loc >= DK_MAX_ATTRIBS) continue;
    int uloc = (int)p->attr_user_loc[i];
    if (uloc < 0 || uloc >= DK_MAX_ATTRIBS) continue;
    uint32_t slot = pa->loc;
    if ((int)slot > max_loc) max_loc = (int)slot;
    used_mask |= (1u << slot);
    const DkVtxAttrib *va = &vao->attribs[uloc];
    DkVtxAttribState *as = &attribs[slot];
    memset(as, 0, sizeof(*as));
    memset(&exts[slot], 0, sizeof(exts[slot]));
    if (va->enabled) {
      int stride = va->stride ? va->stride : (va->size * gl_type_bytes(va->type));
      as->bufferId = slot;
      as->offset = 0;
      as->size = map_vtx_size(va->size, va->type);
      as->type = map_vtx_type(va->type, va->normalized, va->is_int);
      bufs[slot].stride = (uint32_t)stride;
      bufs[slot].divisor = va->divisor;
      if (va->vbo > 0 && va->vbo < DK_MAX_BUFFERS && g_dk.buffers[va->vbo].used) {
        DkGlesBuffer *vb = &g_dk.buffers[va->vbo];
        DkGpuAddr vb_gpu = dkgles_get_buffer_gpu(vb);
        uint32_t voff = (uint32_t)(uintptr_t)va->pointer;
        if (vb_gpu && voff < vb->size) {
          exts[slot].addr = vb_gpu + voff;
          exts[slot].size = vb->size - voff;
        } else {
          exts[slot].addr = g_dk.staging_gpu[g_dk.frame_slot];
          exts[slot].size = 256;
        }
      } else if (va->pointer) {
        uint32_t bytes = (uint32_t)stride * (client_vtx_hint ? client_vtx_hint : 4u);
        DkStageAlloc st = dkgles_staging_alloc(bytes, 16);
        if (st.cpu) {
          memcpy(st.cpu, va->pointer, bytes);
          exts[slot].addr = st.gpu;
          exts[slot].size = bytes;
        } else {
          exts[slot].addr = g_dk.staging_gpu[g_dk.frame_slot];
          exts[slot].size = 256;
        }
      } else {
        exts[slot].addr = g_dk.staging_gpu[g_dk.frame_slot];
        exts[slot].size = 16;
      }
    } else {
      /* Constant default attribute (1 vertex, stride 0; cached per frame/gen) */
      DkGpuAddr da_gpu = g_dk.default_attr_gpu[uloc];
      if (!da_gpu || g_dk.default_attr_frame[uloc] != g_dk.frame_count ||
          g_dk.default_attr_gen[uloc] != g_dk.flush_gen) {
        DkStageAlloc st = dkgles_staging_alloc(16, 16);
        if (st.cpu) {
          memcpy(st.cpu, g_dk.default_attribs[uloc], 16);
          da_gpu = st.gpu;
          g_dk.default_attr_gpu[uloc] = da_gpu;
          g_dk.default_attr_frame[uloc] = g_dk.frame_count;
          g_dk.default_attr_gen[uloc] = g_dk.flush_gen;
        }
      }
      as->bufferId = slot;
      as->offset = 0;
      as->size = DkVtxAttribSize_4x32;
      as->type = DkVtxAttribType_Float;
      bufs[slot].stride = 0;
      bufs[slot].divisor = 0;
      exts[slot].addr = da_gpu ? da_gpu : g_dk.staging_gpu[g_dk.frame_slot];
      exts[slot].size = 16;
    }
  }

  /* Stage VS/FS _DK_UBO (slot 0) AFTER vertex staging so a mid-frame flush can't stale them */
  if (p->vs->ubo_size > 0 && p->vs->ubo_size <= DK_MAX_SHADOW_UBO && p->vs_ubo) {
    uint32_t alloc_sz = (p->vs->ubo_size + 255u) & ~255u;
    if (!p->vs_ubo_dirty && p->vs_ubo_gpu &&
        p->vs_ubo_frame == g_dk.frame_count && p->vs_ubo_gen == g_dk.flush_gen) {
      vs_ubo_gpu = p->vs_ubo_gpu;
      vs_ubo_sz = alloc_sz;
    } else {
      DkStageAlloc st = dkgles_staging_alloc(alloc_sz, DK_UNIFORM_BUF_ALIGNMENT);
      if (st.cpu) {
        memcpy(st.cpu, p->vs_ubo, p->vs->ubo_size);
        if (alloc_sz > p->vs->ubo_size)
          memset((uint8_t *)st.cpu + p->vs->ubo_size, 0, alloc_sz - p->vs->ubo_size);
        vs_ubo_gpu = st.gpu;
        vs_ubo_sz = alloc_sz;
        p->vs_ubo_gpu = st.gpu;
        p->vs_ubo_frame = g_dk.frame_count;
        p->vs_ubo_gen = g_dk.flush_gen;
        p->vs_ubo_dirty = 0;
        g_dk.perf_ubo_up++;
      }
    }
  }
  if (p->fs->ubo_size > 0 && p->fs->ubo_size <= DK_MAX_SHADOW_UBO && p->fs_ubo) {
    uint32_t alloc_sz = (p->fs->ubo_size + 255u) & ~255u;
    if (!p->fs_ubo_dirty && p->fs_ubo_gpu &&
        p->fs_ubo_frame == g_dk.frame_count && p->fs_ubo_gen == g_dk.flush_gen) {
      fs_ubo_gpu = p->fs_ubo_gpu;
      fs_ubo_sz = alloc_sz;
    } else {
      DkStageAlloc st = dkgles_staging_alloc(alloc_sz, DK_UNIFORM_BUF_ALIGNMENT);
      if (st.cpu) {
        memcpy(st.cpu, p->fs_ubo, p->fs->ubo_size);
        if (alloc_sz > p->fs->ubo_size)
          memset((uint8_t *)st.cpu + p->fs->ubo_size, 0, alloc_sz - p->fs->ubo_size);
        fs_ubo_gpu = st.gpu;
        fs_ubo_sz = alloc_sz;
        p->fs_ubo_gpu = st.gpu;
        p->fs_ubo_frame = g_dk.frame_count;
        p->fs_ubo_gen = g_dk.flush_gen;
        p->fs_ubo_dirty = 0;
        g_dk.perf_ubo_up++;
      }
    }
  }

  /* Stage any real GLES3 std140 UBO blocks (slots 1..15) before RT/state bind */
  for (int bi = 0; bi < p->num_prog_ubos; bi++) {
    const DkProgUboBlock *pb = &p->prog_ubos[bi];
    if (pb->gl_binding >= DK_MAX_UBO_BINDINGS) continue;
    const DkUboBinding *ub = &g_dk.ubo_bindings[pb->gl_binding];
    if (ub->buf == 0 || ub->buf >= DK_MAX_BUFFERS || !g_dk.buffers[ub->buf].used) continue;
    DkGlesBuffer *b = &g_dk.buffers[ub->buf];
    DkGpuAddr base = dkgles_get_buffer_gpu(b);
    if (!base || ub->offset >= b->size) continue;
    uint32_t avail = b->size - ub->offset;
    uint32_t req = (ub->size > 0 && ub->size < avail) ? ub->size : avail;
    if (pb->size > 0 && req < pb->size && pb->size <= avail) req = pb->size;
    uint32_t asz = (req + 255u) & ~255u;
    if (asz < 256u) asz = 256u;
    if (asz > 65536u) asz = 65536u;
    blk_gpu[bi] = base + ub->offset;
    blk_sz[bi] = asz;
  }
  if (g_dk.flush_gen == stage_gen) break;
  }

  if (g_dk.frame_count < 8) {
    dkgles_record_op("draw prog=%u vs=%016llx fs=%016llx fbo=%u",
                     g_dk.cur_program,
                     (unsigned long long)p->vs->hash,
                     (unsigned long long)p->fs->hash,
                     g_dk.cur_draw_fbo);
  }

  dkgles_flush_rt();

  if (g_dk.desc_dirty) g_dk.xfer_dirty |= DK_XFER_DESC;
  if (g_dk.xfer_dirty) dkgles_flush_xfer_barrier();

  uint32_t dirty = g_dk.state_dirty;
  if (dirty & DK_DIRTY_VP) {
    DkViewport vp = {
      (float)g_dk.vp_x, (float)g_dk.vp_y,
      (float)(g_dk.vp_w > 0 ? g_dk.vp_w : g_dk.rt_w),
      (float)(g_dk.vp_h > 0 ? g_dk.vp_h : g_dk.rt_h),
      g_dk.depth_near, g_dk.depth_far
    };
    dkCmdBufSetViewports(g_dk.cmdbuf, 0, &vp, 1);
  }
  if (dirty & DK_DIRTY_SCISSOR) {
    apply_scissor();
  }
  if (dirty & DK_DIRTY_RASTER) {
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    if (!g_dk.cull_enable) rs.cullMode = DkFace_None;
    else if (g_dk.cull_mode == GL_FRONT) rs.cullMode = DkFace_Front;
    else if (g_dk.cull_mode == GL_FRONT_AND_BACK) rs.cullMode = DkFace_FrontAndBack;
    else rs.cullMode = DkFace_Back;
    rs.frontFace = (g_dk.front_face == GL_CW) ? DkFrontFace_CW : DkFrontFace_CCW;
    rs.depthBiasEnableMask = g_dk.poly_offset_fill ? DkPolygonFlag_Fill : 0;
    dkCmdBufBindRasterizerState(g_dk.cmdbuf, &rs);
    if (g_dk.poly_offset_fill) {
      dkCmdBufSetDepthBias(g_dk.cmdbuf, g_dk.poly_offset_units, 0.0f, g_dk.poly_offset_factor);
    }
  }
  if (dirty & DK_DIRTY_MS) {
    DkMultisampleState ms;
    dkMultisampleStateDefaults(&ms);
    dkCmdBufBindMultisampleState(g_dk.cmdbuf, &ms);
  }
  if (dirty & DK_DIRTY_COLOR) {
    DkColorState cs;
    dkColorStateDefaults(&cs);
    for (int i = 0; i < DK_MAX_MRT; i++)
      dkColorStateSetBlendEnable(&cs, i, g_dk.blend_enable != 0);
    dkCmdBufBindColorState(g_dk.cmdbuf, &cs);
  }
  if (dirty & DK_DIRTY_CWRITE) {
    DkColorWriteState cws;
    dkColorWriteStateDefaults(&cws);
    uint32_t cm = (g_dk.color_mask[0] ? DkColorMask_R : 0) |
                  (g_dk.color_mask[1] ? DkColorMask_G : 0) |
                  (g_dk.color_mask[2] ? DkColorMask_B : 0) |
                  (g_dk.color_mask[3] ? DkColorMask_A : 0);
    for (int i = 0; i < DK_MAX_MRT; i++)
      dkColorWriteStateSetMask(&cws, i, cm);
    dkCmdBufBindColorWriteState(g_dk.cmdbuf, &cws);
  }
  if (dirty & DK_DIRTY_BLEND) {
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkBlendStateSetOps(&bs, dkgles_map_blend_op(g_dk.blend_eq_rgb),
                            dkgles_map_blend_op(g_dk.blend_eq_a));
    dkBlendStateSetFactors(&bs, dkgles_map_blend_factor(g_dk.blend_src_rgb),
                                dkgles_map_blend_factor(g_dk.blend_dst_rgb),
                                dkgles_map_blend_factor(g_dk.blend_src_a),
                                dkgles_map_blend_factor(g_dk.blend_dst_a));
    dkCmdBufBindBlendState(g_dk.cmdbuf, 0, &bs);
    dkCmdBufSetBlendConst(g_dk.cmdbuf, g_dk.blend_const[0], g_dk.blend_const[1],
                          g_dk.blend_const[2], g_dk.blend_const[3]);
  }
  if (dirty & DK_DIRTY_DEPTH) {
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = g_dk.depth_test ? 1 : 0;
    ds.depthWriteEnable = g_dk.depth_write ? 1 : 0;
    ds.depthCompareOp = dkgles_map_cmp(g_dk.depth_func);
    ds.stencilTestEnable = g_dk.stencil_test ? 1 : 0;
    ds.stencilFrontFailOp = dkgles_map_stencil_op(g_dk.st_sfail_f);
    ds.stencilFrontDepthFailOp = dkgles_map_stencil_op(g_dk.st_dfail_f);
    ds.stencilFrontPassOp = dkgles_map_stencil_op(g_dk.st_dpass_f);
    ds.stencilFrontCompareOp = dkgles_map_cmp(g_dk.st_func_f);
    ds.stencilBackFailOp = dkgles_map_stencil_op(g_dk.st_sfail_b);
    ds.stencilBackDepthFailOp = dkgles_map_stencil_op(g_dk.st_dfail_b);
    ds.stencilBackPassOp = dkgles_map_stencil_op(g_dk.st_dpass_b);
    ds.stencilBackCompareOp = dkgles_map_cmp(g_dk.st_func_b);
    dkCmdBufBindDepthStencilState(g_dk.cmdbuf, &ds);
    if (g_dk.stencil_test) {
      dkCmdBufSetStencil(g_dk.cmdbuf, DkFace_Front, (uint8_t)g_dk.st_wmask_f,
                         (uint8_t)g_dk.st_ref_f, (uint8_t)g_dk.st_mask_f);
      dkCmdBufSetStencil(g_dk.cmdbuf, DkFace_Back, (uint8_t)g_dk.st_wmask_b,
                         (uint8_t)g_dk.st_ref_b, (uint8_t)g_dk.st_mask_b);
    }
  }
  /* Lazy-upload shaders if not yet resident in GPU code pool */
  dkgles_ensure_shader_uploaded((DkPackEntry *)p->vs);
  dkgles_ensure_shader_uploaded((DkPackEntry *)p->fs);
  if (g_dk.code_dirty) {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives,
                    DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
    g_dk.code_dirty = 0;
  }
  if (!p->vs->uploaded || !p->fs->uploaded) {
    static int n_skip;
    if (n_skip < 12) {
      n_skip++;
      debugPrintf("[dkgles3/ERR] skipping draw: shader not uploaded (vs=%016llx up=%d fail=%d, fs=%016llx up=%d fail=%d)\n",
                  (unsigned long long)p->vs->hash, (int)p->vs->uploaded, (int)p->vs->load_failed,
                  (unsigned long long)p->fs->hash, (int)p->fs->uploaded, (int)p->fs->load_failed);
    }
    return 0;
  }

  if ((dirty & DK_DIRTY_SHADER) || g_dk.bound_program != g_dk.cur_program) {
    const DkShader *sh_ptrs[2] = { &p->vs->dk_shader, &p->fs->dk_shader };
    dkCmdBufBindShaders(g_dk.cmdbuf, DkStageFlag_Vertex | DkStageFlag_Fragment, sh_ptrs, 2);
    g_dk.bound_program = g_dk.cur_program;
    g_dk.perf_sh_sw++;
  }
  g_dk.state_dirty = 0;

  /* Uniform buffers: slot 0 (_DK_UBO) + slots 1..15 (real std140 UBO blocks) */
  if (vs_ubo_gpu && vs_ubo_sz > 0 &&
      (g_dk.bound_vs_ubos[0] != vs_ubo_gpu || g_dk.bound_vs_ubo_sz[0] != vs_ubo_sz)) {
    dkCmdBufBindUniformBuffer(g_dk.cmdbuf, DkStage_Vertex, 0, vs_ubo_gpu, vs_ubo_sz);
    g_dk.bound_vs_ubos[0] = vs_ubo_gpu;
    g_dk.bound_vs_ubo_sz[0] = vs_ubo_sz;
  }
  if (fs_ubo_gpu && fs_ubo_sz > 0 &&
      (g_dk.bound_fs_ubos[0] != fs_ubo_gpu || g_dk.bound_fs_ubo_sz[0] != fs_ubo_sz)) {
    dkCmdBufBindUniformBuffer(g_dk.cmdbuf, DkStage_Fragment, 0, fs_ubo_gpu, fs_ubo_sz);
    g_dk.bound_fs_ubos[0] = fs_ubo_gpu;
    g_dk.bound_fs_ubo_sz[0] = fs_ubo_sz;
  }
  for (int bi = 0; bi < p->num_prog_ubos; bi++) {
    if (!blk_gpu[bi] || !blk_sz[bi]) continue;
    const DkProgUboBlock *pb = &p->prog_ubos[bi];
    if (pb->vs_slot >= 1 && pb->vs_slot < 16 &&
        (g_dk.bound_vs_ubos[pb->vs_slot] != blk_gpu[bi] || g_dk.bound_vs_ubo_sz[pb->vs_slot] != blk_sz[bi])) {
      dkCmdBufBindUniformBuffer(g_dk.cmdbuf, DkStage_Vertex, (uint32_t)pb->vs_slot, blk_gpu[bi], blk_sz[bi]);
      g_dk.bound_vs_ubos[pb->vs_slot] = blk_gpu[bi];
      g_dk.bound_vs_ubo_sz[pb->vs_slot] = blk_sz[bi];
    }
    if (pb->fs_slot >= 1 && pb->fs_slot < 16 &&
        (g_dk.bound_fs_ubos[pb->fs_slot] != blk_gpu[bi] || g_dk.bound_fs_ubo_sz[pb->fs_slot] != blk_sz[bi])) {
      dkCmdBufBindUniformBuffer(g_dk.cmdbuf, DkStage_Fragment, (uint32_t)pb->fs_slot, blk_gpu[bi], blk_sz[bi]);
      g_dk.bound_fs_ubos[pb->fs_slot] = blk_gpu[bi];
      g_dk.bound_fs_ubo_sz[pb->fs_slot] = blk_sz[bi];
    }
  }

  /* Textures & Samplers for VS and FS (bind-cached) */
  if (g_dk.desc_dirty) g_dk.xfer_dirty |= DK_XFER_DESC;
  if (g_dk.xfer_dirty) dkgles_flush_xfer_barrier();
  for (int stg = 0; stg < 2; stg++) {
    const DkPackEntry *pe = (stg == 0) ? p->vs : p->fs;
    DkStage dk_stg = (stg == 0) ? DkStage_Vertex : DkStage_Fragment;
    int *sunits = (stg == 0) ? p->vs_sampler_units : p->sampler_units;
    uint64_t *cache = (stg == 0) ? g_dk.bound_vs_tex_handle : g_dk.bound_tex_handle;
    for (uint32_t i = 0; i < pe->num_samplers; i++) {
      uint32_t b = pe->samplers[i].binding;
      int unit = (b < DK_MAX_SAMPLERS_PER_SH) ? sunits[b] : 0;
      if (unit < 0 || unit >= DK_MAX_TEX_UNITS) unit = 0;
      GLuint glt = pe->samplers[i].gl_type;
      GLuint tid = (glt == GL_SAMPLER_CUBE) ? g_dk.bound_tex_cube[unit] :
                   (glt == GL_SAMPLER_2D_ARRAY) ? g_dk.bound_tex_2d_array[unit] :
                   g_dk.bound_tex_2d[unit];
      DkGlesTexture *t = (tid > 0 && tid < DK_MAX_TEXTURES) ? &g_dk.textures[tid] : NULL;
      GLuint sid = g_dk.bound_sampler[unit];
      DkGlesSamplerObj *so = (sid > 0 && sid < DK_MAX_SAMPLER_OBJS) ? &g_dk.samplers[sid] : NULL;
      DkResHandle h;
      if (t && t->used && t->has_storage) {
        uint8_t want_skip = (so && so->used)
                              ? ((so->srgb_decode == 0x8A4Au) ? 1u : 0u)
                              : ((t->srgb_decode == 0x8A4Au) ? 1u : 0u);
        if (t->desc_skip_srgb != want_skip) {
          t->desc_skip_srgb = want_skip;
          dkgles_flush_texture_desc(t);
        }
        uint32_t samp_slot = dkgles_sampler_slot_for(t, so);
        if (g_dk.desc_dirty) g_dk.xfer_dirty |= DK_XFER_DESC;
        if (g_dk.xfer_dirty) dkgles_flush_xfer_barrier();
        h = dkMakeTextureHandle(t->desc_idx, samp_slot);
      } else {
        h = dkMakeTextureHandle(0, 0);
      }
      if (b < DK_MAX_SAMPLERS_PER_SH) {
        uint64_t key = (uint64_t)h + 1u;
        if (cache[b] != key) {
          dkCmdBufBindTexture(g_dk.cmdbuf, dk_stg, b, h);
          cache[b] = key;
          g_dk.perf_tex_b++;
        }
      } else {
        dkCmdBufBindTexture(g_dk.cmdbuf, dk_stg, b, h);
        g_dk.perf_tex_b++;
      }
    }
  }

  /* Bind vertex attributes & buffers (only fill gaps, cache-skip redundant binds) */
  if (max_loc >= 0) {
    uint32_t nbind = (uint32_t)(max_loc + 1);
    for (uint32_t s = 0; s < nbind; s++) {
      if (!(used_mask & (1u << s))) {
        memset(&attribs[s], 0, sizeof(attribs[s]));
        attribs[s].bufferId = s;
        attribs[s].size = DkVtxAttribSize_4x32;
        attribs[s].type = DkVtxAttribType_Float;
        bufs[s].stride = 0;
        bufs[s].divisor = 0;
        memset(&exts[s], 0, sizeof(exts[s]));
        exts[s].addr = g_dk.staging_gpu[g_dk.frame_slot];
        exts[s].size = 16;
      }
    }
    int same = (g_dk.last_vtx_nbind == (int)nbind &&
                memcmp(g_dk.last_vtx_attribs, attribs, nbind * sizeof(attribs[0])) == 0 &&
                memcmp(g_dk.last_vtx_bufs, bufs, nbind * sizeof(bufs[0])) == 0 &&
                memcmp(g_dk.last_vtx_exts, exts, nbind * sizeof(exts[0])) == 0);
    if (!same) {
      dkCmdBufBindVtxAttribState(g_dk.cmdbuf, attribs, nbind);
      dkCmdBufBindVtxBufferState(g_dk.cmdbuf, bufs, nbind);
      for (uint32_t s = 0; s < nbind; s++) {
        dkCmdBufBindVtxBuffers(g_dk.cmdbuf, s, &exts[s], 1);
      }
      g_dk.last_vtx_nbind = (int)nbind;
      memcpy(g_dk.last_vtx_attribs, attribs, nbind * sizeof(attribs[0]));
      memcpy(g_dk.last_vtx_bufs, bufs, nbind * sizeof(bufs[0]));
      memcpy(g_dk.last_vtx_exts, exts, nbind * sizeof(exts[0]));
    }
  }
  g_dk.perf_prep_ticks += armGetSystemTick() - prep_t0;
  return 1;
}

static DkIdxFormat map_idx_fmt(GLenum type, uint32_t *elem_sz) {
  if (type == GL_UNSIGNED_BYTE)  { *elem_sz = 1; return DkIdxFormat_Uint8; }
  if (type == GL_UNSIGNED_INT)   { *elem_sz = 4; return DkIdxFormat_Uint32; }
  *elem_sz = 2; return DkIdxFormat_Uint16;
}

static void do_draw_indexed(GLenum mode, GLsizei count, GLenum type, const void *indices,
                            GLsizei instances, GLint basevertex) {
  if (count <= 0 || instances <= 0) return;
  uint64_t dt0 = armGetSystemTick();
  if (g_dk.frame_active && g_dk.staging_head > DK_STAGING_SIZE - (1024u * 1024u))
    dkgles_flush_midframe();
  uint32_t esz = 2;
  DkIdxFormat ifmt = map_idx_fmt(type, &esz);
  DkGlesVao *vao = (g_dk.cur_vao > 0 && g_dk.cur_vao < DK_MAX_VAOS && g_dk.vaos[g_dk.cur_vao].used)
                     ? &g_dk.vaos[g_dk.cur_vao] : &g_dk.default_vao;

  uint32_t max_vtx = (uint32_t)count;
  DkGpuAddr idx_addr = 0;
  uint32_t first_idx = 0;
  const uint8_t *cpu_idx = NULL;
  DkGlesBuffer *ib = NULL;

  if (vao->ibo > 0 && vao->ibo < DK_MAX_BUFFERS && g_dk.buffers[vao->ibo].used) {
    ib = &g_dk.buffers[vao->ibo];
    idx_addr = dkgles_get_buffer_gpu(ib);
    if (!idx_addr) {
      static int n_sk1;
      if (n_sk1 < 5) { n_sk1++; debugPrintf("[dkgles3] skip DE: ibo=%u sz=%u gpu_off=INVALID\n", vao->ibo, ib->size); }
      return;
    }
    first_idx = (uint32_t)((uintptr_t)indices / esz);
    if (ib->cpu_shadow && (first_idx + (uint32_t)count) * esz <= ib->size)
      cpu_idx = ib->cpu_shadow + first_idx * esz;
  } else if (indices) {
    uint32_t bytes = (uint32_t)count * esz;
    DkStageAlloc st = dkgles_staging_alloc(bytes, 16);
    if (!st.cpu) return;
    memcpy(st.cpu, indices, bytes);
    idx_addr = st.gpu;
    first_idx = 0;
    cpu_idx = (const uint8_t *)indices;
  } else {
    static int n_sk2;
    if (n_sk2 < 5) { n_sk2++; debugPrintf("[dkgles3] skip DE: ibo=%u indices=NULL\n", vao->ibo); }
    return;
  }

  /* Scan CPU index buffer only if any enabled attribute uses client-side memory */
  if (cpu_idx && (vao->enabled_mask & ~vao->vbo_mask) != 0) {
    uint32_t mx = 0;
    for (GLsizei i = 0; i < count; i++) {
      uint32_t v = (esz == 1) ? cpu_idx[i]
                 : (esz == 2) ? ((const uint16_t *)cpu_idx)[i]
                              : ((const uint32_t *)cpu_idx)[i];
      if (v > mx) mx = v;
    }
    if (mx + 1 > max_vtx) max_vtx = mx + 1;
  }

  uint32_t gen_before = g_dk.flush_gen;
  if (!prepare_draw(max_vtx)) return;
  if (g_dk.flush_gen != gen_before) {
    if (ib) {
      idx_addr = dkgles_get_buffer_gpu(ib);
      if (!idx_addr) return;
    } else if (indices) {
      uint32_t bytes = (uint32_t)count * esz;
      DkStageAlloc st = dkgles_staging_alloc(bytes, 16);
      if (!st.cpu) return;
      memcpy(st.cpu, indices, bytes);
      idx_addr = st.gpu;
      first_idx = 0;
    }
  }
  dkCmdBufBindIdxBuffer(g_dk.cmdbuf, ifmt, idx_addr);
  dkCmdBufDrawIndexed(g_dk.cmdbuf, map_prim(mode), (uint32_t)count, (uint32_t)instances,
                      first_idx, (int32_t)basevertex, 0);
  g_dk.draws_since_barrier = 1;
  g_dk.draw_count++;
  g_dk.perf_draws++;
  g_dk.perf_tris += (uint64_t)(count / 3) * (uint64_t)instances;
  g_dk.perf_draw_ticks += armGetSystemTick() - dt0;
}

void dk_glDrawElements(GLenum m, GLsizei c, GLenum t, const void *ind) { do_draw_indexed(m, c, t, ind, 1, 0); }
void dk_glDrawElementsInstanced(GLenum m, GLsizei c, GLenum t, const void *ind, GLsizei ic) { do_draw_indexed(m, c, t, ind, ic, 0); }
void dk_glDrawElementsBaseVertex(GLenum m, GLsizei c, GLenum t, const void *ind, GLint bv) { do_draw_indexed(m, c, t, ind, 1, bv); }
void dk_glDrawElementsInstancedBaseVertex(GLenum m, GLsizei c, GLenum t, const void *ind, GLsizei ic, GLint bv) { do_draw_indexed(m, c, t, ind, ic, bv); }

void dk_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
  if (count <= 0) return;
  uint64_t dt0 = armGetSystemTick();
  if (g_dk.frame_active && g_dk.staging_head > DK_STAGING_SIZE - (512u * 1024u))
    dkgles_flush_midframe();
  if (!prepare_draw((uint32_t)(first + count))) return;
  dkCmdBufDraw(g_dk.cmdbuf, map_prim(mode), (uint32_t)count, 1, (uint32_t)first, 0);
  g_dk.draws_since_barrier = 1;
  g_dk.draw_count++;
  g_dk.perf_draws++;
  g_dk.perf_tris += (uint64_t)(count / 3);
  g_dk.perf_draw_ticks += armGetSystemTick() - dt0;
}

void dk_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei ic) {
  if (count <= 0 || ic <= 0) return;
  uint64_t dt0 = armGetSystemTick();
  if (g_dk.frame_active && g_dk.staging_head > DK_STAGING_SIZE - (512u * 1024u))
    dkgles_flush_midframe();
  if (!prepare_draw((uint32_t)(first + count))) return;
  dkCmdBufDraw(g_dk.cmdbuf, map_prim(mode), (uint32_t)count, (uint32_t)ic, (uint32_t)first, 0);
  g_dk.draws_since_barrier = 1;
  g_dk.draw_count++;
  g_dk.perf_draws++;
  g_dk.perf_tris += (uint64_t)(count / 3) * (uint64_t)ic;
  g_dk.perf_draw_ticks += armGetSystemTick() - dt0;
}

/* ---- Readback / Sync / Queries ----------------------------------------- */
void dk_glFinish(void) {
  if (!g_dk.initialized) return;
  if (g_dk.frame_active) dkgles_flush_midframe();
  dkQueueWaitIdle(g_dk.queue);
}
void dk_glFlush(void) {
  if (g_dk.initialized && g_dk.frame_active) dkQueueFlush(g_dk.queue);
}

void dk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *pixels) {
  (void)format; (void)type;
  if (w <= 0 || h <= 0) return;
  uint32_t bytes = (uint32_t)w * (uint32_t)h * 4;
  uint8_t *dst_cpu = (uint8_t *)pixels;
  DkGlesBuffer *pbo = NULL;
  if (g_dk.cur_pack_buf > 0 && g_dk.cur_pack_buf < DK_MAX_BUFFERS && g_dk.buffers[g_dk.cur_pack_buf].used) {
    pbo = &g_dk.buffers[g_dk.cur_pack_buf];
    size_t off = (size_t)(uintptr_t)pixels;
    if (!pbo->cpu_shadow || off + bytes > pbo->size) return;
    dst_cpu = pbo->cpu_shadow + off;
  } else if (!dst_cpu || (uintptr_t)dst_cpu < 0x10000u) {
    return;
  }
  dkgles_ensure_frame();
  const DkImageView *sv = (g_dk.cur_read_fbo == 0)
                              ? (g_dk.lsfg_rt_view ? g_dk.lsfg_rt_view : &g_dk.sc_views[g_dk.sc_slot])
                              : NULL;
  if (!sv && g_dk.cur_read_fbo < DK_MAX_FBOS && g_dk.fbos[g_dk.cur_read_fbo].used) {
    DkGlesFbo *f = &g_dk.fbos[g_dk.cur_read_fbo];
    if (f->color_id[0] > 0 && !f->color_is_rbo[0] && g_dk.textures[f->color_id[0]].has_storage)
      sv = &g_dk.textures[f->color_id[0]].dk_view;
  }
  if (!sv) { memset(dst_cpu, 0, bytes); return; }
  DkStageAlloc st = dkgles_staging_alloc(bytes, 256);
  if (!st.cpu) return;
  DkImageRect sr = { (uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1 };
  DkCopyBuf dst = { st.gpu, 0, 0 };
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache);
  dkCmdBufCopyImageToBuffer(g_dk.cmdbuf, sv, &sr, &dst, 0);
  dkgles_flush_midframe();
  memcpy(dst_cpu, st.cpu, bytes);
  if (pbo) pbo->dirty = 1;
}

GLenum dk_glGetError(void) { GLenum e = g_dk.last_error; g_dk.last_error = GL_NO_ERROR; return e; }

/* ---- Strings & Capability Queries -------------------------------------- */
static const char *const k_gl_exts[] = {
  "GL_EXT_texture_compression_dxt1",
  "GL_EXT_texture_compression_s3tc",
  "GL_EXT_texture_compression_s3tc_srgb",
  "GL_EXT_texture_compression_rgtc",
  "GL_EXT_texture_compression_bptc",
  "GL_EXT_texture_filter_anisotropic",
  "GL_OES_compressed_ETC1_RGB8_texture",
  "GL_OES_compressed_ETC2_RGB8_texture",
  "GL_OES_compressed_ETC2_RGBA8_texture",
  "GL_KHR_texture_compression_astc_ldr",
  "GL_NV_sRGB_formats",
  "GL_EXT_sRGB",
  "GL_EXT_texture_sRGB_decode",
  "GL_OES_depth24",
  "GL_OES_packed_depth_stencil",
  "GL_OES_texture_half_float",
  "GL_OES_texture_half_float_linear",
  "GL_OES_texture_float",
  "GL_OES_texture_float_linear",
  "GL_EXT_color_buffer_half_float",
  "GL_EXT_color_buffer_float",
  "GL_OES_element_index_uint",
  "GL_OES_vertex_array_object",
  "GL_EXT_map_buffer_range",
  "GL_OES_mapbuffer",
  "GL_EXT_texture_format_BGRA8888",
  "GL_EXT_texture_sRGB",
};
static const int k_num_exts = (int)(sizeof(k_gl_exts) / sizeof(k_gl_exts[0]));

const GLubyte *dk_glGetString(GLenum name) {
  switch (name) {
    case GL_VENDOR:                   return (const GLubyte *)"Nintendo Switch (deko3d)";
    case GL_RENDERER:                 return (const GLubyte *)"Maxwell NX (dkgles3)";
    case GL_VERSION:                  return (const GLubyte *)"OpenGL ES 3.0 dkgles3 1.0";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
    case GL_EXTENSIONS:               return (const GLubyte *)"GL_EXT_texture_compression_dxt1 GL_EXT_texture_compression_s3tc GL_EXT_texture_compression_s3tc_srgb GL_EXT_texture_compression_rgtc GL_EXT_texture_compression_bptc GL_OES_compressed_ETC1_RGB8_texture GL_OES_compressed_ETC2_RGB8_texture GL_OES_compressed_ETC2_RGBA8_texture GL_KHR_texture_compression_astc_ldr GL_NV_sRGB_formats GL_EXT_sRGB GL_EXT_texture_sRGB GL_EXT_texture_sRGB_decode GL_OES_depth24 GL_OES_packed_depth_stencil GL_OES_texture_half_float GL_OES_texture_float GL_OES_vertex_array_object GL_OES_element_index_uint";
    default:                          return (const GLubyte *)"";
  }
}

const GLubyte *dk_glGetStringi(GLenum name, GLuint index) {
  if (name == GL_EXTENSIONS && (int)index < k_num_exts) return (const GLubyte *)k_gl_exts[index];
  return (const GLubyte *)"";
}

void dk_glGetIntegerv(GLenum pname, GLint *data) {
  if (!data) return;
  switch (pname) {
    case GL_MAJOR_VERSION:                 *data = 3; break;
    case GL_MINOR_VERSION:                 *data = 0; break;
    case GL_NUM_EXTENSIONS:                *data = k_num_exts; break;
    case GL_MAX_TEXTURE_SIZE:
    case GL_MAX_RENDERBUFFER_SIZE:         *data = 4096; break;
    case GL_MAX_CUBE_MAP_TEXTURE_SIZE:     *data = 2048; break;
    case GL_MAX_3D_TEXTURE_SIZE:           *data = 256; break;
    case GL_MAX_ARRAY_TEXTURE_LAYERS:      *data = 256; break;
    case GL_MAX_VERTEX_ATTRIBS:            *data = DK_MAX_ATTRIBS; break;
    case GL_MAX_VERTEX_UNIFORM_VECTORS:    *data = 256; break;
    case GL_MAX_FRAGMENT_UNIFORM_VECTORS:  *data = 256; break;
    case GL_MAX_VARYING_VECTORS:           *data = 16; break;
    case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: *data = 32; break;
    case GL_MAX_TEXTURE_IMAGE_UNITS:       *data = DK_MAX_TEX_UNITS; break;
    case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS:*data = DK_MAX_TEX_UNITS; break;
    case GL_MAX_COLOR_ATTACHMENTS:
    case GL_MAX_DRAW_BUFFERS:              *data = DK_MAX_MRT; break;
    case GL_MAX_SAMPLES:
    case GL_MAX_COLOR_TEXTURE_SAMPLES:
    case GL_MAX_DEPTH_TEXTURE_SAMPLES:
    case GL_MAX_INTEGER_SAMPLES:
    case GL_SAMPLE_BUFFERS:
    case GL_SAMPLES:                       *data = 0; break;
    case GL_MAX_UNIFORM_BUFFER_BINDINGS:   *data = 16; break;
    case GL_MAX_UNIFORM_BLOCK_SIZE:        *data = 65536; break;
    case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT:*data = 256; break;
    case 0x8A2B /* GL_MAX_VERTEX_UNIFORM_BLOCKS */:               *data = 12; break;
    case 0x8A2D /* GL_MAX_FRAGMENT_UNIFORM_BLOCKS */:             *data = 12; break;
    case 0x8A2E /* GL_MAX_COMBINED_UNIFORM_BLOCKS */:             *data = 24; break;
    case 0x8B4A /* GL_MAX_VERTEX_UNIFORM_COMPONENTS */:           *data = 1024; break;
    case 0x8B49 /* GL_MAX_FRAGMENT_UNIFORM_COMPONENTS */:         *data = 1024; break;
    case 0x8A31 /* GL_MAX_COMBINED_VERTEX_UNIFORM_COMPONENTS */:  *data = 50000; break;
    case 0x8A33 /* GL_MAX_COMBINED_FRAGMENT_UNIFORM_COMPONENTS */:*data = 50000; break;
    case 0x90DD /* GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS */:        *data = 16; break;
    case 0x90DC /* GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS */:        *data = 16; break;
    case 0x90DB /* GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS */:         *data = 16; break;
    case 0x90D6 /* GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS */:          *data = 16; break;
    case 0x90D7 /* GL_MAX_GEOMETRY_SHADER_STORAGE_BLOCKS */:        *data = 16; break;
    case 0x90D8 /* GL_MAX_TESS_CONTROL_SHADER_STORAGE_BLOCKS */:    *data = 16; break;
    case 0x90D9 /* GL_MAX_TESS_EVALUATION_SHADER_STORAGE_BLOCKS */: *data = 16; break;
    case 0x90DA /* GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS */:        *data = 16; break;
    case 0x90DE /* GL_MAX_SHADER_STORAGE_BLOCK_SIZE */:             *data = 16777216; break;
    case 0x8F38 /* GL_MAX_IMAGE_UNITS */:                           *data = 8; break;
    case 0x92DC /* GL_MAX_ATOMIC_COUNTER_BUFFER_BINDINGS */:        *data = 0; break;
    case 0x90EB /* GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS */:        *data = 1024; break;
    case 0x8262 /* GL_MAX_COMPUTE_SHARED_MEMORY_SIZE */:            *data = 32768; break;
    case 0x90CF /* GL_MAX_FRAGMENT_IMAGE_UNIFORMS */:               *data = 8; break;
    case 0x8F39 /* GL_MAX_COMBINED_IMAGE_UNIFORMS */:               *data = 8; break;
    case 0x90D1 /* GL_MAX_COMPUTE_IMAGE_UNIFORMS */:                *data = 8; break;
    case GL_NUM_PROGRAM_BINARY_FORMATS:    *data = 0; break;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS:*data = 12; break;
    case GL_COMPRESSED_TEXTURE_FORMATS:
      data[0]  = GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
      data[1]  = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
      data[2]  = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
      data[3]  = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
      data[4]  = GL_COMPRESSED_SRGB_S3TC_DXT1_EXT;
      data[5]  = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT;
      data[6]  = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT;
      data[7]  = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT;
      data[8]  = GL_COMPRESSED_RGB8_ETC2;
      data[9]  = GL_COMPRESSED_RGBA8_ETC2_EAC;
      data[10] = GL_COMPRESSED_RGBA_ASTC_4x4_KHR;
      data[11] = GL_COMPRESSED_RGBA_ASTC_6x6_KHR;
      break;
    case GL_MAX_VIEWPORT_DIMS:             data[0] = 4096; data[1] = 4096; break;
    case GL_VIEWPORT:                      data[0] = g_dk.vp_x; data[1] = g_dk.vp_y; data[2] = g_dk.vp_w; data[3] = g_dk.vp_h; break;
    case GL_SCISSOR_BOX:                   data[0] = g_dk.sc_x; data[1] = g_dk.sc_y; data[2] = g_dk.sc_w; data[3] = g_dk.sc_h; break;
    case GL_FRAMEBUFFER_BINDING:           *data = (GLint)g_dk.cur_draw_fbo; break;
    case GL_READ_FRAMEBUFFER_BINDING:      *data = (GLint)g_dk.cur_read_fbo; break;
    case GL_RENDERBUFFER_BINDING:          *data = (GLint)g_dk.cur_rbo; break;
    case GL_CURRENT_PROGRAM:               *data = (GLint)g_dk.cur_program; break;
    case GL_ACTIVE_TEXTURE:                *data = (GLint)(GL_TEXTURE0 + g_dk.active_tex_unit); break;
    case GL_TEXTURE_BINDING_2D:            *data = (GLint)g_dk.bound_tex_2d[g_dk.active_tex_unit]; break;
    case 0x88ED /* GL_PIXEL_PACK_BUFFER_BINDING */:   *data = (GLint)g_dk.cur_pack_buf; break;
    case 0x88EF /* GL_PIXEL_UNPACK_BUFFER_BINDING */: *data = (GLint)g_dk.cur_unpack_buf; break;
    case 0x8F36 /* GL_COPY_READ_BUFFER_BINDING */:    *data = (GLint)g_dk.cur_copy_read_buf; break;
    case 0x8F37 /* GL_COPY_WRITE_BUFFER_BINDING */:   *data = (GLint)g_dk.cur_copy_write_buf; break;
    case GL_RED_BITS:
    case GL_GREEN_BITS:
    case GL_BLUE_BITS:
    case GL_ALPHA_BITS:
    case GL_STENCIL_BITS:                  *data = 8; break;
    case GL_DEPTH_BITS:                    *data = 24; break;
    case GL_SUBPIXEL_BITS:                 *data = 8; break;
    default:                               *data = 0; break;
  }
}

void dk_glGetIntegeri_v(GLenum target, GLuint index, GLint *data) {
  if (!data) return;
  switch (target) {
    case 0x91BF /* GL_MAX_COMPUTE_WORK_GROUP_SIZE */:
      *data = (index == 2) ? 64 : 1024;
      break;
    case 0x91BE /* GL_MAX_COMPUTE_WORK_GROUP_COUNT */:
      *data = 65535;
      break;
    default:
      *data = 0;
      break;
  }
}

void dk_glGetInternalformativ(GLenum target, GLenum internalformat, GLenum pname, GLsizei bufSize, GLint *params) {
  (void)target; (void)internalformat;
  if (!params || bufSize <= 0) return;
  if (pname == GL_SAMPLES || pname == GL_NUM_SAMPLE_COUNTS) *params = 0;
  else *params = 0;
}

void dk_glGetBooleanv(GLenum pname, GLboolean *data) {
  if (!data) return;
  if (pname == GL_COLOR_WRITEMASK) { memcpy(data, g_dk.color_mask, 4); return; }
  GLint v = 0; dk_glGetIntegerv(pname, &v); *data = v ? GL_TRUE : GL_FALSE;
}

void dk_glGetFloatv(GLenum pname, GLfloat *data) {
  if (!data) return;
  if (pname == GL_COLOR_CLEAR_VALUE) { memcpy(data, g_dk.clear_color, 16); return; }
  if (pname == GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT) { *data = 16.0f; return; }
  *data = 0.0f;
}
