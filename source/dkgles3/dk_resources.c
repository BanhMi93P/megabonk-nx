/* dk_resources.c -- Native Deko3D buffers, VAOs, textures, samplers, FBOs & RBOs. */
#include "dk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../util.h"

extern int mb_etc2_decode_gl(unsigned gl_fmt, unsigned width, unsigned height,
                             const uint8_t *src, size_t src_size, uint8_t *dst_rgba);

static int is_small_etc2_gl_fmt(GLenum fmt, int w, int h, DkImageFormat *out_dk_fmt) {
  if (w >= 64 && h >= 64) return 0;
  switch (fmt) {
    case 0x8D64 /* GL_ETC1_RGB8_OES */:
    case GL_COMPRESSED_RGB8_ETC2:
    case GL_COMPRESSED_RGBA8_ETC2_EAC:
      *out_dk_fmt = DkImageFormat_RGBA8_Unorm;
      return 1;
    case GL_COMPRESSED_SRGB8_ETC2:
    case GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC:
      *out_dk_fmt = DkImageFormat_RGBA8_Unorm_sRGB;
      return 1;
    default:
      return 0;
  }
}

static inline uint32_t align_up32(uint32_t v, uint32_t a) {
  return (v + a - 1u) & ~(a - 1u);
}

/* ---- Format & sampler mappers ------------------------------------------ */
DkImageFormat dkgles_map_format(GLenum internal_fmt, GLenum fmt, GLenum type,
                                DkImageSwizzle swz[4], int *is_comp, int *is_depth,
                                int *need_rgb_expand) {
  swz[0] = DkImageSwizzle_Red;
  swz[1] = DkImageSwizzle_Green;
  swz[2] = DkImageSwizzle_Blue;
  swz[3] = DkImageSwizzle_Alpha;
  *is_comp = 0;
  *is_depth = 0;
  *need_rgb_expand = 0;

  GLenum key = internal_fmt ? internal_fmt : fmt;
  switch (key) {
    /* Compressed formats (Maxwell hardware native!) */
    case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:        *is_comp = 1; return DkImageFormat_RGB_BC1;
    case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:       *is_comp = 1; return DkImageFormat_RGBA_BC1;
    case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:       *is_comp = 1; return DkImageFormat_RGBA_BC2;
    case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:       *is_comp = 1; return DkImageFormat_RGBA_BC3;
    case GL_COMPRESSED_SRGB_S3TC_DXT1_EXT:       *is_comp = 1; return DkImageFormat_RGB_BC1_sRGB;
    case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT: *is_comp = 1; return DkImageFormat_RGBA_BC1_sRGB;
    case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT: *is_comp = 1; return DkImageFormat_RGBA_BC2_sRGB;
    case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT: *is_comp = 1; return DkImageFormat_RGBA_BC3_sRGB;
    case GL_COMPRESSED_RGBA_BPTC_UNORM_EXT:      *is_comp = 1; return DkImageFormat_RGBA_BC7_Unorm;
    case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT:*is_comp = 1; return DkImageFormat_RGBA_BC7_Unorm_sRGB;
    case 0x8E8E /* GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT_EXT */:
      *is_comp = 1; return DkImageFormat_RGBA_BC6H_SF16_Float;
    case 0x8E8F /* GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT */:
      *is_comp = 1; return DkImageFormat_RGBA_BC6H_UF16_Float;
    case 0x8DBB /* GL_COMPRESSED_RED_RGTC1 */:             *is_comp = 1; return DkImageFormat_R_BC4_Unorm;
    case 0x8DBC /* GL_COMPRESSED_SIGNED_RED_RGTC1 */:      *is_comp = 1; return DkImageFormat_R_BC4_Snorm;
    case 0x8DBD /* GL_COMPRESSED_RG_RGTC2 */:              *is_comp = 1; return DkImageFormat_RG_BC5_Unorm;
    case 0x8DBE /* GL_COMPRESSED_SIGNED_RG_RGTC2 */:       *is_comp = 1; return DkImageFormat_RG_BC5_Snorm;
    case 0x8D64 /* GL_ETC1_RGB8_OES */:                    *is_comp = 1; return DkImageFormat_RGB_ETC2;
    case GL_COMPRESSED_RGB8_ETC2:                          *is_comp = 1; return DkImageFormat_RGB_ETC2;
    case GL_COMPRESSED_SRGB8_ETC2:                         *is_comp = 1; return DkImageFormat_RGB_ETC2_sRGB;
    case 0x9276 /* GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2 */:
      *is_comp = 1; return DkImageFormat_RGB_PTA_ETC2;
    case 0x9277 /* GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2 */:
      *is_comp = 1; return DkImageFormat_RGB_PTA_ETC2_sRGB;
    case GL_COMPRESSED_RGBA8_ETC2_EAC:                     *is_comp = 1; return DkImageFormat_RGBA_ETC2;
    case GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC:              *is_comp = 1; return DkImageFormat_RGBA_ETC2_sRGB;
    case 0x9270 /* GL_COMPRESSED_R11_EAC */:               *is_comp = 1; return DkImageFormat_R_ETC2_Unorm;
    case 0x9271 /* GL_COMPRESSED_SIGNED_R11_EAC */:        *is_comp = 1; return DkImageFormat_R_ETC2_Snorm;
    case 0x9272 /* GL_COMPRESSED_RG11_EAC */:              *is_comp = 1; return DkImageFormat_RG_ETC2_Unorm;
    case 0x9273 /* GL_COMPRESSED_SIGNED_RG11_EAC */:       *is_comp = 1; return DkImageFormat_RG_ETC2_Snorm;
    case 0x93B0 /* ASTC 4x4 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_4x4;
    case 0x93B1 /* ASTC 5x4 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_5x4;
    case 0x93B2 /* ASTC 5x5 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_5x5;
    case 0x93B3 /* ASTC 6x5 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_6x5;
    case 0x93B4 /* ASTC 6x6 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_6x6;
    case 0x93B5 /* ASTC 8x5 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x5;
    case 0x93B6 /* ASTC 8x6 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x6;
    case 0x93B7 /* ASTC 8x8 */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x8;
    case 0x93B8 /* ASTC 10x5 */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x5;
    case 0x93B9 /* ASTC 10x6 */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x6;
    case 0x93BA /* ASTC 10x8 */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x8;
    case 0x93BB /* ASTC 10x10 */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x10;
    case 0x93BC /* ASTC 12x10 */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_12x10;
    case 0x93BD /* ASTC 12x12 */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_12x12;
    case 0x93D0 /* ASTC 4x4 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_4x4_sRGB;
    case 0x93D1 /* ASTC 5x4 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_5x4_sRGB;
    case 0x93D2 /* ASTC 5x5 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_5x5_sRGB;
    case 0x93D3 /* ASTC 6x5 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_6x5_sRGB;
    case 0x93D4 /* ASTC 6x6 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_6x6_sRGB;
    case 0x93D5 /* ASTC 8x5 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x5_sRGB;
    case 0x93D6 /* ASTC 8x6 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x6_sRGB;
    case 0x93D7 /* ASTC 8x8 sRGB */:   *is_comp = 1; return DkImageFormat_RGBA_ASTC_8x8_sRGB;
    case 0x93D8 /* ASTC 10x5 sRGB */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x5_sRGB;
    case 0x93D9 /* ASTC 10x6 sRGB */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x6_sRGB;
    case 0x93DA /* ASTC 10x8 sRGB */:  *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x8_sRGB;
    case 0x93DB /* ASTC 10x10 sRGB */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_10x10_sRGB;
    case 0x93DC /* ASTC 12x10 sRGB */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_12x10_sRGB;
    case 0x93DD /* ASTC 12x12 sRGB */: *is_comp = 1; return DkImageFormat_RGBA_ASTC_12x12_sRGB;

    /* Alpha / Luminance legacy GLES2/Unity font atlas formats */
    case GL_ALPHA:
    case 0x803C /* GL_ALPHA8_EXT */:
      swz[0] = DkImageSwizzle_Zero;
      swz[1] = DkImageSwizzle_Zero;
      swz[2] = DkImageSwizzle_Zero;
      swz[3] = DkImageSwizzle_Red;
      return DkImageFormat_R8_Unorm;
    case GL_LUMINANCE:
    case 0x8040 /* GL_LUMINANCE8_EXT */:
      swz[0] = DkImageSwizzle_Red;
      swz[1] = DkImageSwizzle_Red;
      swz[2] = DkImageSwizzle_Red;
      swz[3] = DkImageSwizzle_One;
      return DkImageFormat_R8_Unorm;
    case GL_LUMINANCE_ALPHA:
    case 0x8045 /* GL_LUMINANCE8_ALPHA8_EXT */:
      swz[0] = DkImageSwizzle_Red;
      swz[1] = DkImageSwizzle_Red;
      swz[2] = DkImageSwizzle_Red;
      swz[3] = DkImageSwizzle_Green;
      return DkImageFormat_RG8_Unorm;

    case GL_RED:
    case GL_R8:        return DkImageFormat_R8_Unorm;
    case GL_RG:
    case GL_RG8:       return DkImageFormat_RG8_Unorm;
    case GL_R16F:      return DkImageFormat_R16_Float;
    case GL_R32F:      return DkImageFormat_R32_Float;
    case GL_RG16F:     return DkImageFormat_RG16_Float;
    case GL_RG32F:     return DkImageFormat_RG32_Float;

    case 0x80E1 /* GL_BGRA_EXT */:
      swz[0] = DkImageSwizzle_Blue;
      swz[1] = DkImageSwizzle_Green;
      swz[2] = DkImageSwizzle_Red;
      swz[3] = DkImageSwizzle_Alpha;
      return DkImageFormat_RGBA8_Unorm;
    case GL_RGB:
    case GL_RGB8:
      if (type == GL_UNSIGNED_SHORT_5_6_5) return DkImageFormat_BGR565_Unorm;
      *need_rgb_expand = 1;
      return DkImageFormat_RGBA8_Unorm;
    case 0x8C40 /* GL_SRGB */:
      *need_rgb_expand = 1;
      return DkImageFormat_RGBA8_Unorm_sRGB;
    case 0x8C42 /* GL_SRGB_ALPHA */:
      return DkImageFormat_RGBA8_Unorm_sRGB;
    case GL_SRGB8:
      *need_rgb_expand = 1;
      return DkImageFormat_RGBA8_Unorm_sRGB;
    case GL_RGB565:    return DkImageFormat_BGR565_Unorm;
    case GL_RGBA4:
    case GL_RGB5_A1:
      *need_rgb_expand = 1;
      return DkImageFormat_RGBA8_Unorm;
    case GL_RGB10_A2:  return DkImageFormat_RGB10A2_Unorm;
    case GL_R11F_G11F_B10F: return DkImageFormat_RG11B10_Float;
    case GL_SRGB8_ALPHA8: return DkImageFormat_RGBA8_Unorm_sRGB;
    case GL_RGBA16F:
    case GL_RGB16F:    return DkImageFormat_RGBA16_Float;
    case GL_RGBA32F:
    case GL_RGB32F:    return DkImageFormat_RGBA32_Float;

    case GL_DEPTH_COMPONENT:
    case GL_DEPTH_COMPONENT16:
      *is_depth = 1;
      return DkImageFormat_Z16;
    case GL_DEPTH_COMPONENT24:
      *is_depth = 1;
      return DkImageFormat_Z24X8;
    case GL_DEPTH_COMPONENT32F:
      *is_depth = 1;
      return DkImageFormat_ZF32;
    case GL_DEPTH_STENCIL:
    case GL_DEPTH24_STENCIL8:
    case GL_DEPTH32F_STENCIL8:
      *is_depth = 1;
      return DkImageFormat_Z24S8;

    case GL_RGBA:
    case GL_RGBA8:
    default:
      if (key != GL_RGBA && key != GL_RGBA8 && key != 0) {
        static int n_ufmt;
        if (n_ufmt < 16) {
          n_ufmt++;
          debugPrintf("[dkgles3/WARN] unmapped GL format 0x%x (fmt=0x%x type=0x%x)\n", key, fmt, type);
        }
      }
      if (type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) {
        *need_rgb_expand = 1;
        return DkImageFormat_RGBA8_Unorm;
      }
      if (type == GL_HALF_FLOAT || type == 0x8D61 /* GL_HALF_FLOAT_OES */) return DkImageFormat_RGBA16_Float;
      if (type == GL_FLOAT)                  return DkImageFormat_RGBA32_Float;
      return DkImageFormat_RGBA8_Unorm;
  }
}

void dkgles_get_fmt_metrics(DkImageFormat fmt, uint32_t *out_bw, uint32_t *out_bh, uint32_t *out_bpb) {
  uint32_t bw = 1, bh = 1, bpb = 4;
  switch (fmt) {
    case DkImageFormat_R8_Unorm:
    case DkImageFormat_R8_Snorm:
    case DkImageFormat_R8_Uint:
    case DkImageFormat_R8_Sint:
    case DkImageFormat_S8:
      bpb = 1; break;
    case DkImageFormat_RG8_Unorm:
    case DkImageFormat_RG8_Snorm:
    case DkImageFormat_RG8_Uint:
    case DkImageFormat_RG8_Sint:
    case DkImageFormat_R16_Float:
    case DkImageFormat_R16_Unorm:
    case DkImageFormat_BGR565_Unorm:
    case DkImageFormat_RGB565_Unorm:
    case DkImageFormat_Z16:
      bpb = 2; break;
    case DkImageFormat_RGBA16_Float:
    case DkImageFormat_RG32_Float:
      bpb = 8; break;
    case DkImageFormat_RGBA32_Float:
      bpb = 16; break;
    case DkImageFormat_RGB_BC1:
    case DkImageFormat_RGBA_BC1:
    case DkImageFormat_RGB_BC1_sRGB:
    case DkImageFormat_RGBA_BC1_sRGB:
    case DkImageFormat_R_BC4_Unorm:
    case DkImageFormat_R_BC4_Snorm:
    case DkImageFormat_RGB_ETC2:
    case DkImageFormat_RGB_ETC2_sRGB:
    case DkImageFormat_RGB_PTA_ETC2:
    case DkImageFormat_RGB_PTA_ETC2_sRGB:
    case DkImageFormat_R_ETC2_Unorm:
    case DkImageFormat_R_ETC2_Snorm:
      bw = 4; bh = 4; bpb = 8; break;
    case DkImageFormat_RGBA_BC2:
    case DkImageFormat_RGBA_BC3:
    case DkImageFormat_RGBA_BC2_sRGB:
    case DkImageFormat_RGBA_BC3_sRGB:
    case DkImageFormat_RG_BC5_Unorm:
    case DkImageFormat_RG_BC5_Snorm:
    case DkImageFormat_RGBA_BC6H_SF16_Float:
    case DkImageFormat_RGBA_BC6H_UF16_Float:
    case DkImageFormat_RGBA_BC7_Unorm:
    case DkImageFormat_RGBA_BC7_Unorm_sRGB:
    case DkImageFormat_RGBA_ETC2:
    case DkImageFormat_RGBA_ETC2_sRGB:
    case DkImageFormat_RG_ETC2_Unorm:
    case DkImageFormat_RG_ETC2_Snorm:
      bw = 4; bh = 4; bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_4x4:   case DkImageFormat_RGBA_ASTC_4x4_sRGB:   bw = 4;  bh = 4;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_5x4:   case DkImageFormat_RGBA_ASTC_5x4_sRGB:   bw = 5;  bh = 4;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_5x5:   case DkImageFormat_RGBA_ASTC_5x5_sRGB:   bw = 5;  bh = 5;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_6x5:   case DkImageFormat_RGBA_ASTC_6x5_sRGB:   bw = 6;  bh = 5;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_6x6:   case DkImageFormat_RGBA_ASTC_6x6_sRGB:   bw = 6;  bh = 6;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_8x5:   case DkImageFormat_RGBA_ASTC_8x5_sRGB:   bw = 8;  bh = 5;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_8x6:   case DkImageFormat_RGBA_ASTC_8x6_sRGB:   bw = 8;  bh = 6;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_8x8:   case DkImageFormat_RGBA_ASTC_8x8_sRGB:   bw = 8;  bh = 8;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_10x5:  case DkImageFormat_RGBA_ASTC_10x5_sRGB:  bw = 10; bh = 5;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_10x6:  case DkImageFormat_RGBA_ASTC_10x6_sRGB:  bw = 10; bh = 6;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_10x8:  case DkImageFormat_RGBA_ASTC_10x8_sRGB:  bw = 10; bh = 8;  bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_10x10: case DkImageFormat_RGBA_ASTC_10x10_sRGB: bw = 10; bh = 10; bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_12x10: case DkImageFormat_RGBA_ASTC_12x10_sRGB: bw = 12; bh = 10; bpb = 16; break;
    case DkImageFormat_RGBA_ASTC_12x12: case DkImageFormat_RGBA_ASTC_12x12_sRGB: bw = 12; bh = 12; bpb = 16; break;
    default:
      bw = 1; bh = 1; bpb = 4; break;
  }
  if (out_bw) *out_bw = bw;
  if (out_bh) *out_bh = bh;
  if (out_bpb) *out_bpb = bpb;
}

static int fmt_bpp(GLenum fmt, GLenum type) {
  int comps = 4;
  switch (fmt) {
    case GL_ALPHA:
    case GL_LUMINANCE:
    case GL_RED:           comps = 1; break;
    case GL_LUMINANCE_ALPHA:
    case GL_RG:            comps = 2; break;
    case GL_RGB:           comps = 3; break;
    case GL_RGBA:
    case 0x80E1 /* GL_BGRA_EXT */:
    default:               comps = 4; break;
  }
  switch (type) {
    case GL_UNSIGNED_SHORT_4_4_4_4:
    case GL_UNSIGNED_SHORT_5_5_5_1:
    case GL_UNSIGNED_SHORT_5_6_5: return 2;
    case GL_HALF_FLOAT:
    case 0x8D61 /* GL_HALF_FLOAT_OES */:
    case GL_UNSIGNED_SHORT:
    case GL_SHORT:                return comps * 2;
    case GL_FLOAT:
    case GL_UNSIGNED_INT:
    case GL_INT:                  return comps * 4;
    case GL_UNSIGNED_BYTE:
    case GL_BYTE:
    default:                      return comps;
  }
}

DkCompareOp dkgles_map_cmp(GLenum e) {
  switch (e) {
    case GL_NEVER:    return DkCompareOp_Never;
    case GL_LESS:     return DkCompareOp_Less;
    case GL_EQUAL:    return DkCompareOp_Equal;
    case GL_LEQUAL:   return DkCompareOp_Lequal;
    case GL_GREATER:  return DkCompareOp_Greater;
    case GL_NOTEQUAL: return DkCompareOp_NotEqual;
    case GL_GEQUAL:   return DkCompareOp_Gequal;
    case GL_ALWAYS:
    default:          return DkCompareOp_Always;
  }
}

static DkWrapMode map_wrap(GLenum e) {
  switch (e) {
    case GL_REPEAT:          return DkWrapMode_Repeat;
    case GL_MIRRORED_REPEAT: return DkWrapMode_MirroredRepeat;
    case GL_CLAMP_TO_BORDER: return DkWrapMode_ClampToBorder;
    case GL_CLAMP_TO_EDGE:
    default:                 return DkWrapMode_ClampToEdge;
  }
}

void dkgles_fill_sampler(DkSampler *out, GLenum minf, GLenum magf, GLenum ws, GLenum wt,
                         GLenum cmode, GLenum cfunc, float aniso) {
  dkSamplerDefaults(out);
  out->magFilter = (magf == GL_NEAREST) ? DkFilter_Nearest : DkFilter_Linear;
  switch (minf) {
    case GL_NEAREST:                out->minFilter = DkFilter_Nearest; out->mipFilter = DkMipFilter_None; break;
    case GL_LINEAR:                 out->minFilter = DkFilter_Linear;  out->mipFilter = DkMipFilter_None; break;
    case GL_NEAREST_MIPMAP_NEAREST: out->minFilter = DkFilter_Nearest; out->mipFilter = DkMipFilter_Nearest; break;
    case GL_LINEAR_MIPMAP_NEAREST:  out->minFilter = DkFilter_Linear;  out->mipFilter = DkMipFilter_Nearest; break;
    case GL_NEAREST_MIPMAP_LINEAR:  out->minFilter = DkFilter_Nearest; out->mipFilter = DkMipFilter_Linear; break;
    case GL_LINEAR_MIPMAP_LINEAR:
    default:                        out->minFilter = DkFilter_Linear;  out->mipFilter = DkMipFilter_Linear; break;
  }
  out->wrapMode[0] = map_wrap(ws);
  out->wrapMode[1] = map_wrap(wt);
  out->wrapMode[2] = DkWrapMode_ClampToEdge;
  if (cmode == GL_COMPARE_REF_TO_TEXTURE) {
    out->compareEnable = true;
    out->compareOp = dkgles_map_cmp(cfunc);
  }
  if (aniso >= 1.0f) out->maxAnisotropy = (aniso > 16.0f) ? 16.0f : aniso;
}

/* ---- Buffers ----------------------------------------------------------- */
static DkGlesBuffer *get_buf_for_target(GLenum target) {
  GLuint id = 0;
  if (target == GL_ARRAY_BUFFER) id = g_dk.cur_vbo;
  else if (target == GL_ELEMENT_ARRAY_BUFFER) {
    DkGlesVao *vao = (g_dk.cur_vao > 0 && g_dk.cur_vao < DK_MAX_VAOS)
                       ? &g_dk.vaos[g_dk.cur_vao] : &g_dk.default_vao;
    id = vao->ibo;
  } else if (target == GL_UNIFORM_BUFFER) id = g_dk.cur_ubo;
  else if (target == 0x88EB /* GL_PIXEL_PACK_BUFFER */) id = g_dk.cur_pack_buf;
  else if (target == 0x88EC /* GL_PIXEL_UNPACK_BUFFER */) id = g_dk.cur_unpack_buf;
  else if (target == 0x8F36 /* GL_COPY_READ_BUFFER */) id = g_dk.cur_copy_read_buf;
  else if (target == 0x8F37 /* GL_COPY_WRITE_BUFFER */) id = g_dk.cur_copy_write_buf;
  else if (target == 0x8C8E /* GL_TRANSFORM_FEEDBACK_BUFFER */) id = g_dk.cur_tfb_buf;
  else if (target == 0x90D2 /* GL_SHADER_STORAGE_BUFFER */) id = g_dk.cur_ssbo_buf;
  else if (target == 0x92C0 /* GL_ATOMIC_COUNTER_BUFFER */) id = g_dk.cur_atomic_buf;
  else if (target == 0x8F3F /* GL_DRAW_INDIRECT_BUFFER */ ||
           target == 0x90EE /* GL_DISPATCH_INDIRECT_BUFFER */) id = g_dk.cur_indirect_buf;
  if (id == 0 || id >= DK_MAX_BUFFERS || !g_dk.buffers[id].used) return NULL;
  return &g_dk.buffers[id];
}

DkGpuAddr dkgles_get_buffer_gpu(DkGlesBuffer *b) {
  if (!b || !b->used || b->size == 0 || !b->cpu_shadow) return 0;
  /* Dynamic buffer fast path: stream directly into staging ring (zero barrier!)
   * only while actively updated so static meshes uploaded twice at load time
   * settle into the GPU pool instead of re-copying every frame forever. */
  if (b->update_count >= 2 && b->size <= 512u * 1024u &&
      g_dk.frame_count >= b->last_update_frame &&
      (g_dk.frame_count - b->last_update_frame) <= 16u) {
    if (!b->dirty && b->stage_gpu &&
        b->stage_frame == g_dk.frame_count &&
        b->stage_gen == g_dk.flush_gen) {
      return b->stage_gpu;
    }
    uint64_t bt0 = armGetSystemTick();
    DkStageAlloc st = dkgles_staging_alloc(b->size, 256);
    if (st.cpu) {
      memcpy(st.cpu, b->cpu_shadow, b->size);
      b->stage_gpu = st.gpu;
      b->stage_frame = g_dk.frame_count;
      b->stage_gen = g_dk.flush_gen;
      b->dirty = 0;
      g_dk.perf_dyn_bytes += b->size;
      g_dk.perf_buf_ticks += armGetSystemTick() - bt0;
      return st.gpu;
    }
    g_dk.perf_buf_ticks += armGetSystemTick() - bt0;
  }
  /* Static / large buffer path */
  if (b->dirty || b->gpu_off == UINT32_MAX || b->gpu_cap < b->size) {
    uint64_t bt0 = armGetSystemTick();
    int addr_changed = 0;
    if (b->gpu_off == UINT32_MAX || b->gpu_cap < b->size) {
      if (b->gpu_off != UINT32_MAX) dkgles_defer_data_free(b->gpu_pool, b->gpu_off);
      uint32_t cap = align_up32(b->size, 256);
      b->gpu_pool = 0;
      b->gpu_off = dkgles_data_alloc(cap, 256, &b->gpu_pool);
      b->gpu_cap = (b->gpu_off != UINT32_MAX) ? cap : 0;
      addr_changed = 1;
    }
    if (b->gpu_off == UINT32_MAX) { g_dk.perf_buf_ticks += armGetSystemTick() - bt0; return 0; }
    DkStageAlloc st = dkgles_staging_alloc(b->size, 256);
    if (st.cpu) {
      memcpy(st.cpu, b->cpu_shadow, b->size);
      if (g_dk.draws_since_barrier) {
        dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
        g_dk.draws_since_barrier = 0;
      }
      dkCmdBufCopyBuffer(g_dk.cmdbuf, st.gpu,
                         g_dk.data_pools[b->gpu_pool].gpu_base + b->gpu_off, b->size);
      g_dk.xfer_dirty |= DK_XFER_BUF;
    } else {
      memcpy((uint8_t *)g_dk.data_pools[b->gpu_pool].cpu_base + b->gpu_off,
             b->cpu_shadow, b->size);
      g_dk.xfer_dirty |= DK_XFER_BUF;
    }
    if (addr_changed) {
      memset(g_dk.bound_vs_ubos, 0, sizeof(g_dk.bound_vs_ubos));
      memset(g_dk.bound_vs_ubo_sz, 0, sizeof(g_dk.bound_vs_ubo_sz));
      memset(g_dk.bound_fs_ubos, 0, sizeof(g_dk.bound_fs_ubos));
      memset(g_dk.bound_fs_ubo_sz, 0, sizeof(g_dk.bound_fs_ubo_sz));
    }
    b->dirty = 0;
    g_dk.perf_buf_ticks += armGetSystemTick() - bt0;
  }
  return g_dk.data_pools[b->gpu_pool].gpu_base + b->gpu_off;
}

void dkgles_sync_buffer_gpu(DkGlesBuffer *b) {
  (void)dkgles_get_buffer_gpu(b);
}

void dk_glGenBuffers(GLsizei n, GLuint *buffers) {
  if (!buffers) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (GLuint k = 1; k < DK_MAX_BUFFERS; k++) {
      if (!g_dk.buffers[k].used) {
        memset(&g_dk.buffers[k], 0, sizeof(g_dk.buffers[k]));
        g_dk.buffers[k].used = 1;
        g_dk.buffers[k].gpu_off = UINT32_MAX;
        id = k;
        break;
      }
    }
    buffers[i] = id;
    if (id == 0) {
      static int n_bf;
      if (!n_bf) { n_bf = 1; debugPrintf("[dkgles3] WARN: buffer table FULL (DK_MAX_BUFFERS=%d)\n", DK_MAX_BUFFERS); }
    }
  }
}

void dk_glDeleteBuffers(GLsizei n, const GLuint *buffers) {
  if (!buffers) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = buffers[i];
    if (id == 0 || id >= DK_MAX_BUFFERS) continue;
    DkGlesBuffer *b = &g_dk.buffers[id];
    if (b->gpu_off != UINT32_MAX) dkgles_defer_data_free(b->gpu_pool, b->gpu_off);
    free(b->cpu_shadow);
    memset(b, 0, sizeof(*b));
    b->gpu_off = UINT32_MAX;
    if (g_dk.cur_vbo == id) g_dk.cur_vbo = 0;
    if (g_dk.cur_ubo == id) g_dk.cur_ubo = 0;
    if (g_dk.cur_pack_buf == id) g_dk.cur_pack_buf = 0;
    if (g_dk.cur_unpack_buf == id) g_dk.cur_unpack_buf = 0;
    if (g_dk.cur_copy_read_buf == id) g_dk.cur_copy_read_buf = 0;
    if (g_dk.cur_copy_write_buf == id) g_dk.cur_copy_write_buf = 0;
    if (g_dk.cur_tfb_buf == id) g_dk.cur_tfb_buf = 0;
    if (g_dk.cur_ssbo_buf == id) g_dk.cur_ssbo_buf = 0;
    if (g_dk.cur_atomic_buf == id) g_dk.cur_atomic_buf = 0;
    if (g_dk.cur_indirect_buf == id) g_dk.cur_indirect_buf = 0;
    for (int u = 0; u < DK_MAX_UBO_BINDINGS; u++) {
      if (g_dk.ubo_bindings[u].buf == id) {
        g_dk.ubo_bindings[u].buf = 0;
        g_dk.ubo_bindings[u].offset = 0;
        g_dk.ubo_bindings[u].size = 0;
      }
    }
  }
}

void dk_glBindBuffer(GLenum target, GLuint buffer) {
  if (target == GL_ARRAY_BUFFER) g_dk.cur_vbo = buffer;
  else if (target == GL_ELEMENT_ARRAY_BUFFER) {
    DkGlesVao *vao = (g_dk.cur_vao > 0 && g_dk.cur_vao < DK_MAX_VAOS)
                       ? &g_dk.vaos[g_dk.cur_vao] : &g_dk.default_vao;
    vao->ibo = buffer;
  } else if (target == GL_UNIFORM_BUFFER) g_dk.cur_ubo = buffer;
  else if (target == 0x88EB /* GL_PIXEL_PACK_BUFFER */) g_dk.cur_pack_buf = buffer;
  else if (target == 0x88EC /* GL_PIXEL_UNPACK_BUFFER */) g_dk.cur_unpack_buf = buffer;
  else if (target == 0x8F36 /* GL_COPY_READ_BUFFER */) g_dk.cur_copy_read_buf = buffer;
  else if (target == 0x8F37 /* GL_COPY_WRITE_BUFFER */) g_dk.cur_copy_write_buf = buffer;
  else if (target == 0x8C8E /* GL_TRANSFORM_FEEDBACK_BUFFER */) g_dk.cur_tfb_buf = buffer;
  else if (target == 0x90D2 /* GL_SHADER_STORAGE_BUFFER */) g_dk.cur_ssbo_buf = buffer;
  else if (target == 0x92C0 /* GL_ATOMIC_COUNTER_BUFFER */) g_dk.cur_atomic_buf = buffer;
  else if (target == 0x8F3F /* GL_DRAW_INDIRECT_BUFFER */ ||
           target == 0x90EE /* GL_DISPATCH_INDIRECT_BUFFER */) g_dk.cur_indirect_buf = buffer;
  else {
    static int n_unk;
    if (n_unk < 5) { n_unk++; debugPrintf("[dkgles3] WARN: unknown BindBuffer target=0x%x\n", target); }
  }
}

void dk_glBindBufferBase(GLenum target, GLuint index, GLuint buffer) {
  if (target == GL_UNIFORM_BUFFER && index < DK_MAX_UBO_BINDINGS) {
    g_dk.ubo_bindings[index].buf = buffer;
    g_dk.ubo_bindings[index].offset = 0;
    g_dk.ubo_bindings[index].size = 0;
  }
  dk_glBindBuffer(target, buffer);
}

void dk_glBindBufferRange(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size) {
  if (target == GL_UNIFORM_BUFFER && index < DK_MAX_UBO_BINDINGS) {
    g_dk.ubo_bindings[index].buf = buffer;
    g_dk.ubo_bindings[index].offset = (offset > 0) ? (uint32_t)offset : 0u;
    g_dk.ubo_bindings[index].size = (size > 0) ? (uint32_t)size : 0u;
  }
  dk_glBindBuffer(target, buffer);
}

void dk_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
  (void)usage;
  DkGlesBuffer *b = get_buf_for_target(target);
  if (!b || size < 0) return;
  uint32_t sz = (uint32_t)size;
  if (sz != b->size) {
    uint8_t *nb = (uint8_t *)realloc(b->cpu_shadow, sz ? sz : 1);
    if (!nb) return;
    b->cpu_shadow = nb;
    b->size = sz;
  }
  if (data && sz > 0) memcpy(b->cpu_shadow, data, sz);
  b->dirty = 1;
  b->update_count++;
  b->last_update_frame = g_dk.frame_count;
  b->stage_gpu = 0;
}

void dk_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
  DkGlesBuffer *b = get_buf_for_target(target);
  if (!b || !b->cpu_shadow || !data || offset < 0 || size <= 0) return;
  if ((uint64_t)offset <= b->size && (uint64_t)size <= b->size - (uint64_t)offset) {
    memcpy(b->cpu_shadow + offset, data, (size_t)size);
    b->dirty = 1;
    b->update_count++;
    b->last_update_frame = g_dk.frame_count;
    b->stage_gpu = 0;
  }
}

void *dk_glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
  DkGlesBuffer *b = get_buf_for_target(target);
  if (!b || !b->cpu_shadow || offset < 0 || length <= 0 ||
      (uint64_t)offset > b->size || (uint64_t)length > b->size - (uint64_t)offset)
    return NULL;
  b->mapped = 1;
  b->map_off = (uint32_t)offset;
  b->map_len = (uint32_t)length;
  b->map_access = access;
  return b->cpu_shadow + offset;
}

void dk_glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length) {
  (void)offset; (void)length;
  DkGlesBuffer *b = get_buf_for_target(target);
  if (b) { b->dirty = 1; b->update_count++; b->last_update_frame = g_dk.frame_count; b->stage_gpu = 0; }
}

GLboolean dk_glUnmapBuffer(GLenum target) {
  DkGlesBuffer *b = get_buf_for_target(target);
  if (!b) return GL_FALSE;
  b->mapped = 0;
  b->dirty = 1;
  b->update_count++;
  b->last_update_frame = g_dk.frame_count;
  b->stage_gpu = 0;
  return GL_TRUE;
}

void dk_glCopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr sz) {
  DkGlesBuffer *src = get_buf_for_target(rt);
  DkGlesBuffer *dst = get_buf_for_target(wt);
  if (!src || !dst || !src->cpu_shadow || !dst->cpu_shadow || ro < 0 || wo < 0 || sz <= 0) return;
  if ((uint64_t)ro <= src->size && (uint64_t)sz <= src->size - (uint64_t)ro &&
      (uint64_t)wo <= dst->size && (uint64_t)sz <= dst->size - (uint64_t)wo) {
    memcpy(dst->cpu_shadow + wo, src->cpu_shadow + ro, (size_t)sz);
    dst->dirty = 1;
    dst->update_count++;
    dst->last_update_frame = g_dk.frame_count;
    dst->stage_gpu = 0;
  }
}

/* ---- VAOs & Vertex Attribs --------------------------------------------- */
static DkGlesVao *cur_vao_ptr(void) {
  return (g_dk.cur_vao > 0 && g_dk.cur_vao < DK_MAX_VAOS && g_dk.vaos[g_dk.cur_vao].used)
           ? &g_dk.vaos[g_dk.cur_vao] : &g_dk.default_vao;
}

void dk_glGenVertexArrays(GLsizei n, GLuint *arrays) {
  if (!arrays) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (GLuint k = 1; k < DK_MAX_VAOS; k++) {
      if (!g_dk.vaos[k].used) {
        memset(&g_dk.vaos[k], 0, sizeof(g_dk.vaos[k]));
        g_dk.vaos[k].used = 1;
        id = k;
        break;
      }
    }
    arrays[i] = id;
    if (id == 0) {
      static int n_vf;
      if (!n_vf) { n_vf = 1; debugPrintf("[dkgles3] WARN: VAO table FULL (DK_MAX_VAOS=%d)\n", DK_MAX_VAOS); }
    }
  }
}

void dk_glDeleteVertexArrays(GLsizei n, const GLuint *arrays) {
  if (!arrays) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = arrays[i];
    if (id == 0 || id >= DK_MAX_VAOS) continue;
    memset(&g_dk.vaos[id], 0, sizeof(g_dk.vaos[id]));
    if (g_dk.cur_vao == id) g_dk.cur_vao = 0;
  }
}

void dk_glBindVertexArray(GLuint array) {
  if (array < DK_MAX_VAOS) g_dk.cur_vao = array;
}

GLboolean dk_glIsVertexArray(GLuint array) {
  return (array > 0 && array < DK_MAX_VAOS && g_dk.vaos[array].used) ? GL_TRUE : GL_FALSE;
}

void dk_glEnableVertexAttribArray(GLuint index) {
  if (index < DK_MAX_ATTRIBS) {
    DkGlesVao *vao = cur_vao_ptr();
    vao->attribs[index].enabled = 1;
    vao->enabled_mask |= (uint16_t)(1u << index);
  }
}

void dk_glDisableVertexAttribArray(GLuint index) {
  if (index < DK_MAX_ATTRIBS) {
    DkGlesVao *vao = cur_vao_ptr();
    vao->attribs[index].enabled = 0;
    vao->enabled_mask &= (uint16_t)~(1u << index);
  }
}

void dk_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized,
                              GLsizei stride, const void *pointer) {
  if (index >= DK_MAX_ATTRIBS) return;
  DkGlesVao *vao = cur_vao_ptr();
  DkVtxAttrib *a = &vao->attribs[index];
  a->size = size;
  a->type = type;
  a->normalized = normalized;
  a->stride = stride;
  a->pointer = pointer;
  a->vbo = g_dk.cur_vbo;
  a->is_int = 0;
  if (g_dk.cur_vbo != 0) vao->vbo_mask |= (uint16_t)(1u << index);
  else vao->vbo_mask &= (uint16_t)~(1u << index);
}

void dk_glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) {
  if (index >= DK_MAX_ATTRIBS) return;
  DkGlesVao *vao = cur_vao_ptr();
  DkVtxAttrib *a = &vao->attribs[index];
  a->size = size;
  a->type = type;
  a->normalized = GL_FALSE;
  a->stride = stride;
  a->pointer = pointer;
  a->vbo = g_dk.cur_vbo;
  a->is_int = 1;
  if (g_dk.cur_vbo != 0) vao->vbo_mask |= (uint16_t)(1u << index);
  else vao->vbo_mask &= (uint16_t)~(1u << index);
}

void dk_glVertexAttribDivisor(GLuint index, GLuint divisor) {
  if (index < DK_MAX_ATTRIBS) cur_vao_ptr()->attribs[index].divisor = divisor;
}

void dk_glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
  if (index >= DK_MAX_ATTRIBS) return;
  g_dk.default_attribs[index][0] = x;
  g_dk.default_attribs[index][1] = y;
  g_dk.default_attribs[index][2] = z;
  g_dk.default_attribs[index][3] = w;
  g_dk.default_attr_gpu[index] = 0;
}

void dk_glVertexAttrib4fv(GLuint index, const GLfloat *v) {
  if (index >= DK_MAX_ATTRIBS || !v) return;
  memcpy(g_dk.default_attribs[index], v, 16);
  g_dk.default_attr_gpu[index] = 0;
}

void dk_glGetVertexAttribiv(GLuint index, GLenum pname, GLint *params) {
  if (!params || index >= DK_MAX_ATTRIBS) return;
  (void)pname;
  *params = 0;
}

/* ---- Textures & Samplers ----------------------------------------------- */
static int is_cube_target(GLenum target) {
  return target == GL_TEXTURE_CUBE_MAP ||
         (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X &&
          target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6);
}

static uint16_t cube_face_layer(GLenum target) {
  if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X &&
      target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6)
    return (uint16_t)(target - GL_TEXTURE_CUBE_MAP_POSITIVE_X);
  return 0;
}

static DkGlesTexture *bound_tex_ptr(GLenum target) {
  uint32_t u = (g_dk.active_tex_unit < DK_MAX_TEX_UNITS) ? g_dk.active_tex_unit : 0;
  GLuint id = 0;
  if (is_cube_target(target))
    id = g_dk.bound_tex_cube[u];
  else if (target == GL_TEXTURE_2D_ARRAY)
    id = g_dk.bound_tex_2d_array[u];
  else if (target == GL_TEXTURE_2D)
    id = g_dk.bound_tex_2d[u];
  else
    return NULL;
  if (id == 0 || id >= DK_MAX_TEXTURES || !g_dk.textures[id].used) return NULL;
  return &g_dk.textures[id];
}

DkImageFormat dkgles_strip_srgb_fmt(DkImageFormat fmt) {
  switch (fmt) {
    case DkImageFormat_RGBX8_Unorm_sRGB:     return DkImageFormat_RGBX8_Unorm;
    case DkImageFormat_RGBA8_Unorm_sRGB:     return DkImageFormat_RGBA8_Unorm;
    case DkImageFormat_BGRX8_Unorm_sRGB:     return DkImageFormat_BGRX8_Unorm;
    case DkImageFormat_BGRA8_Unorm_sRGB:     return DkImageFormat_BGRA8_Unorm;
    case DkImageFormat_RGB_BC1_sRGB:         return DkImageFormat_RGB_BC1;
    case DkImageFormat_RGBA_BC1_sRGB:        return DkImageFormat_RGBA_BC1;
    case DkImageFormat_RGBA_BC2_sRGB:        return DkImageFormat_RGBA_BC2;
    case DkImageFormat_RGBA_BC3_sRGB:        return DkImageFormat_RGBA_BC3;
    case DkImageFormat_RGBA_BC7_Unorm_sRGB:  return DkImageFormat_RGBA_BC7_Unorm;
    case DkImageFormat_RGB_ETC2_sRGB:        return DkImageFormat_RGB_ETC2;
    case DkImageFormat_RGB_PTA_ETC2_sRGB:    return DkImageFormat_RGB_PTA_ETC2;
    case DkImageFormat_RGBA_ETC2_sRGB:       return DkImageFormat_RGBA_ETC2;
    case DkImageFormat_RGBA_ASTC_4x4_sRGB:   return DkImageFormat_RGBA_ASTC_4x4;
    case DkImageFormat_RGBA_ASTC_5x4_sRGB:   return DkImageFormat_RGBA_ASTC_5x4;
    case DkImageFormat_RGBA_ASTC_5x5_sRGB:   return DkImageFormat_RGBA_ASTC_5x5;
    case DkImageFormat_RGBA_ASTC_6x5_sRGB:   return DkImageFormat_RGBA_ASTC_6x5;
    case DkImageFormat_RGBA_ASTC_6x6_sRGB:   return DkImageFormat_RGBA_ASTC_6x6;
    case DkImageFormat_RGBA_ASTC_8x5_sRGB:   return DkImageFormat_RGBA_ASTC_8x5;
    case DkImageFormat_RGBA_ASTC_8x6_sRGB:   return DkImageFormat_RGBA_ASTC_8x6;
    case DkImageFormat_RGBA_ASTC_8x8_sRGB:   return DkImageFormat_RGBA_ASTC_8x8;
    case DkImageFormat_RGBA_ASTC_10x5_sRGB:  return DkImageFormat_RGBA_ASTC_10x5;
    case DkImageFormat_RGBA_ASTC_10x6_sRGB:  return DkImageFormat_RGBA_ASTC_10x6;
    case DkImageFormat_RGBA_ASTC_10x8_sRGB:  return DkImageFormat_RGBA_ASTC_10x8;
    case DkImageFormat_RGBA_ASTC_10x10_sRGB: return DkImageFormat_RGBA_ASTC_10x10;
    case DkImageFormat_RGBA_ASTC_12x10_sRGB: return DkImageFormat_RGBA_ASTC_12x10;
    case DkImageFormat_RGBA_ASTC_12x12_sRGB: return DkImageFormat_RGBA_ASTC_12x12;
    default:                                 return fmt;
  }
}

int dkgles_is_srgb_fmt(DkImageFormat fmt) {
  return dkgles_strip_srgb_fmt(fmt) != fmt;
}

void dkgles_flush_texture_desc(DkGlesTexture *t) {
  if (!t || !t->used || !t->has_storage) return;
  DkImageView sv = t->dk_view;
  if (t->desc_skip_srgb) {
    sv.format = dkgles_strip_srgb_fmt(t->dk_fmt);
  }
  dkgles_update_image_desc(t->desc_idx, &sv);
}

/* Tegra X1 GM20B workaround: avoid hardware trilinear mip blending on non-4x4 ASTC blocks (e.g. ASTC_6x6). */
static GLenum clamp_non4x4_astc_minf(const DkGlesTexture *t, GLenum minf) {
  if (!t || !t->used || !t->is_compressed) return minf;
  uint32_t bw = 1, bh = 1, bpb = 4;
  dkgles_get_fmt_metrics(t->dk_fmt, &bw, &bh, &bpb);
  if (bw != 4 || bh != 4) {
    if (minf == GL_LINEAR_MIPMAP_LINEAR) return GL_LINEAR_MIPMAP_NEAREST;
    if (minf == GL_NEAREST_MIPMAP_LINEAR) return GL_NEAREST_MIPMAP_NEAREST;
  }
  return minf;
}

uint32_t dkgles_sampler_slot_for(DkGlesTexture *t, DkGlesSamplerObj *so) {
  if (so && so->used) {
    GLenum minf = clamp_non4x4_astc_minf(t, so->min_filter);
    if (minf != so->min_filter) {
      return dkgles_intern_sampler(minf, so->mag_filter, so->wrap_s, so->wrap_t,
                                   so->compare_mode, so->compare_func, so->max_aniso);
    }
    if (so->dirty) {
      so->samp_idx = dkgles_intern_sampler(so->min_filter, so->mag_filter, so->wrap_s, so->wrap_t,
                                           so->compare_mode, so->compare_func, so->max_aniso);
      so->dirty = 0;
    }
    return so->samp_idx;
  }
  if (!t || !t->used) return 0;
  if (t->samp_dirty) {
    GLenum minf = clamp_non4x4_astc_minf(t, t->min_filter);
    t->samp_idx = dkgles_intern_sampler(minf, t->mag_filter, t->wrap_s, t->wrap_t,
                                        t->compare_mode, t->compare_func, t->max_aniso);
    t->samp_dirty = 0;
  }
  return t->samp_idx;
}

static void tex_apply_mip_range(DkGlesTexture *t) {
  if (!t || !t->has_storage || t->levels < 1) return;
  int b = t->base_level;
  if (b < 0) b = 0;
  if (b >= t->levels) b = t->levels - 1;
  int m = t->max_level;
  if (m < b) m = b;
  if (m >= t->levels) m = t->levels - 1;
  t->dk_view.mipLevelOffset = (uint8_t)b;
  t->dk_view.mipLevelCount = (uint8_t)(m - b + 1);
}

static void tex_free_storage(DkGlesTexture *t) {
  if (t->has_storage && t->img_off != UINT32_MAX) {
    dkgles_defer_img_free(t->img_pool, t->img_off);
    t->img_pool = 0;
    t->img_off = UINT32_MAX;
    t->img_size = 0;
    t->has_storage = 0;
  }
}

static int g_skip_r8_zero;

static int tex_alloc_storage_d(DkGlesTexture *t, int w, int h, int depth, int levels,
                               GLenum internal_fmt, GLenum fmt, GLenum type, int *need_rgb_expand) {
  if (w <= 0 || h <= 0) return 0;
  if (depth < 1) depth = 1;
  if (levels < 1) levels = 1;
  DkImageSwizzle swz[4];
  int is_comp = 0, is_depth = 0;
  DkImageFormat dk_fmt = dkgles_map_format(internal_fmt, fmt, type, swz, &is_comp, &is_depth, need_rgb_expand);
  /* Workaround: small (<64px) ETC2/EAC textures lose their right half under
   * deko3d + Ryujinx (AMD Vulkan software ETC2 decoder). Decode them cleanly
   * to RGBA8_Unorm[_sRGB] on CPU (+~3 KB for 32x32, keeps >=64x64 native). */
  DkImageFormat sw_fmt = DkImageFormat_None;
  int sw_etc2 = (is_comp && is_small_etc2_gl_fmt(internal_fmt ? internal_fmt : fmt, w, h, &sw_fmt)) ? 1 : 0;
  if (sw_etc2) {
    dk_fmt = sw_fmt;
    is_comp = 0;
  }

  if (t->has_storage && t->width == w && t->height == h && t->depth == depth &&
      t->levels == levels && t->dk_fmt == dk_fmt && t->is_depth == is_depth &&
      t->sw_etc2 == (uint8_t)sw_etc2) {
    return 1;
  }

  tex_free_storage(t);
  /* Old image storage is freed via dkgles_defer_img_free and descriptors
   * update via FIFO PushData, so no synchronous GPU drain is needed here. */

  DkImageLayoutMaker lm;
  dkImageLayoutMakerDefaults(&lm, g_dk.device);
  if (t->target == GL_TEXTURE_CUBE_MAP) {
    lm.type = DkImageType_Cubemap;
    lm.dimensions[2] = 1;
  } else if (t->target == GL_TEXTURE_2D_ARRAY) {
    lm.type = DkImageType_2DArray;
    lm.dimensions[2] = (uint32_t)depth;
  } else {
    lm.type = DkImageType_2D;
    lm.dimensions[2] = 1;
  }
  lm.flags = is_comp ? 0u : (DkImageFlags_Usage2DEngine | DkImageFlags_UsageRender);
  lm.format = dk_fmt;
  lm.dimensions[0] = (uint32_t)w;
  lm.dimensions[1] = (uint32_t)h;
  lm.mipLevels = (uint32_t)levels;

  DkImageLayout layout;
  dkImageLayoutInitialize(&layout, &lm);
  uint32_t sz = (uint32_t)dkImageLayoutGetSize(&layout);
  uint32_t al = dkImageLayoutGetAlignment(&layout);
  uint8_t pool_idx = 0;
  uint32_t off = dkgles_img_alloc(sz, al, &pool_idx);
  if (off == UINT32_MAX) return 0;

  dkImageInitialize(&t->dk_img, &layout, g_dk.img_pools[pool_idx].mem, off);
  dkImageViewDefaults(&t->dk_view, &t->dk_img);
  for (int c = 0; c < 4; c++) {
    if (!(t->swz_override_mask & (1u << c))) t->swizzle[c] = swz[c];
    t->dk_view.swizzle[c] = t->swizzle[c];
  }
  t->dk_view.mipLevelOffset = 0;
  t->dk_view.mipLevelCount = (uint8_t)levels;

  t->img_pool = pool_idx;
  t->img_off = off;
  t->img_size = sz;
  t->width = w;
  t->height = h;
  t->depth = depth;
  t->levels = levels;
  t->internal_fmt = internal_fmt;
  t->dk_fmt = dk_fmt;
  t->is_compressed = is_comp;
  t->sw_etc2 = (uint8_t)sw_etc2;
  t->is_depth = is_depth;
  t->has_storage = 1;
  if (is_comp) t->samp_dirty = 1;
  tex_apply_mip_range(t);
  if (is_comp) g_dk.tex_alloc_comp++;
  else g_dk.tex_alloc_raw++;

  if (!g_skip_r8_zero && t->target == GL_TEXTURE_2D && dk_fmt == DkImageFormat_R8_Unorm && w > 0 && h > 0 && (uint64_t)w * (uint64_t)h <= 4u * 1024u * 1024u) {
    uint32_t zbytes = (uint32_t)(w * h);
    DkStageAlloc zst = dkgles_staging_alloc(zbytes, 256);
    if (zst.cpu) {
      memset(zst.cpu, 0, zbytes);
      DkImageView zv;
      dkImageViewDefaults(&zv, &t->dk_img);
      zv.mipLevelOffset = 0;
      zv.mipLevelCount = 1;
      DkCopyBuf zcb = { zst.gpu, 0, 0 };
      DkImageRect zrc = { 0, 0, 0, (uint32_t)w, (uint32_t)h, 1 };
      dkCmdBufCopyBufferToImage(g_dk.cmdbuf, &zcb, &zv, &zrc, 0);
      g_dk.xfer_dirty |= DK_XFER_IMAGE;
    }
  }
  t->desc_skip_srgb = (t->srgb_decode == 0x8A4Au /* GL_SKIP_DECODE_EXT */) ? 1u : 0u;
  dkgles_flush_texture_desc(t);
  return 1;
}

static int tex_alloc_storage(DkGlesTexture *t, int w, int h, int levels,
                             GLenum internal_fmt, GLenum fmt, GLenum type, int *need_rgb_expand) {
  return tex_alloc_storage_d(t, w, h, 1, levels, internal_fmt, fmt, type, need_rgb_expand);
}

static uint16_t f32_to_f16(float f) {
  uint32_t x;
  memcpy(&x, &f, 4);
  uint32_t sign = (x >> 16) & 0x8000u;
  int32_t exp = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
  uint32_t mant = x & 0x7FFFFFu;
  if (exp <= 0) {
    if (exp < -10) return (uint16_t)sign;
    mant = (mant | 0x800000u) >> (1 - exp);
    return (uint16_t)(sign | ((mant + 0x1000u) >> 13));
  }
  if (exp >= 31) {
    return (uint16_t)(sign | 0x7C00u | (mant ? 0x0200u : 0u));
  }
  return (uint16_t)(sign | ((uint32_t)exp << 10) | ((mant + 0x1000u) >> 13));
}

static void upload_tex_pixels(DkGlesTexture *t, uint16_t layer, int level, int x, int y, int w, int h,
                              GLenum fmt, GLenum type, const void *pixels, int need_rgb_expand) {
  if (!t || !t->has_storage || t->is_compressed || w <= 0 || h <= 0) return;
  if (level < 0 || level >= t->levels) return;
  if (t->target == GL_TEXTURE_CUBE_MAP) {
    if (layer >= 6) return;
  } else if (t->target == GL_TEXTURE_2D_ARRAY) {
    if (layer >= t->depth) return;
  } else {
    layer = 0;
  }

  int mw = t->width >> level; if (mw < 1) mw = 1;
  int mh = t->height >> level; if (mh < 1) mh = 1;
  if (x < 0 || y < 0 || x >= mw || y >= mh) return;
  if (x + w > mw) w = mw - x;
  if (y + h > mh) h = mh - y;
  if (w <= 0 || h <= 0) return;

  uint32_t bw = 1, bh = 1, gpu_bpp = 4;
  dkgles_get_fmt_metrics(t->dk_fmt, &bw, &bh, &gpu_bpp);

  int bpp = fmt_bpp(fmt, type);
  uint32_t src_row = (uint32_t)(w * bpp);
  uint32_t align = (g_dk.unpack_align > 0) ? (uint32_t)g_dk.unpack_align : 4u;
  uint32_t src_pitch = (g_dk.unpack_row_len > 0)
                         ? (uint32_t)(g_dk.unpack_row_len * bpp)
                         : align_up32(src_row, align);
  const void *src_ptr = pixels;
  if (g_dk.cur_unpack_buf > 0 && g_dk.cur_unpack_buf < DK_MAX_BUFFERS && g_dk.buffers[g_dk.cur_unpack_buf].used) {
    DkGlesBuffer *pbo = &g_dk.buffers[g_dk.cur_unpack_buf];
    size_t off = (size_t)(uintptr_t)pixels;
    size_t need = (size_t)src_pitch * (size_t)(h - 1) + (size_t)src_row;
    if (!pbo->cpu_shadow || off + need > pbo->size) return;
    src_ptr = pbo->cpu_shadow + off;
  } else if (!src_ptr || (uintptr_t)src_ptr < 0x10000u) {
    return;
  }

  int f32_to_f16_conv = (t->dk_fmt == DkImageFormat_RGBA16_Float && type == GL_FLOAT &&
                         (fmt == GL_RGBA || fmt == GL_RGB));
  int f16_rgb_expand = (t->dk_fmt == DkImageFormat_RGBA16_Float && fmt == GL_RGB &&
                        (type == GL_HALF_FLOAT || type == 0x8D61 /* GL_HALF_FLOAT_OES */));
  uint32_t dst_bpp = (f32_to_f16_conv || f16_rgb_expand) ? 8u : (need_rgb_expand ? 4u : (uint32_t)bpp);
  uint32_t stage_bpp = (dst_bpp >= gpu_bpp) ? dst_bpp : gpu_bpp;
  uint32_t dst_row = (uint32_t)w * stage_bpp;
  uint32_t total = dst_row * (uint32_t)h;

  uint64_t tx_t0 = armGetSystemTick();
  DkStageAlloc st = dkgles_staging_alloc(total, 256);
  if (!st.cpu) { g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0; return; }
  if (dst_bpp != gpu_bpp)
    memset(st.cpu, 0, total);
  dkgles_record_op("texUpload ly=%u lv=%d %dx%d+%d,%d fmt=0x%x type=0x%x dk=%d bpp=%u/%u",
                   (unsigned)layer, level, w, h, x, y, fmt, type, (int)t->dk_fmt, dst_bpp, gpu_bpp);

  const uint8_t *sp = (const uint8_t *)src_ptr;
  uint8_t *dp = (uint8_t *)st.cpu;
  if (f32_to_f16_conv) {
    int ncomp = (fmt == GL_RGB) ? 3 : 4;
    for (int row = 0; row < h; row++) {
      const float *sr = (const float *)(sp + (size_t)row * src_pitch);
      uint16_t *dr = (uint16_t *)(dp + (size_t)row * dst_row);
      for (int col = 0; col < w; col++) {
        dr[col * 4 + 0] = f32_to_f16(sr[col * ncomp + 0]);
        dr[col * 4 + 1] = f32_to_f16(sr[col * ncomp + 1]);
        dr[col * 4 + 2] = f32_to_f16(sr[col * ncomp + 2]);
        dr[col * 4 + 3] = (ncomp == 4) ? f32_to_f16(sr[col * 4 + 3]) : 0x3C00u;
      }
    }
  } else if (f16_rgb_expand) {
    for (int row = 0; row < h; row++) {
      const uint16_t *sr = (const uint16_t *)(sp + (size_t)row * src_pitch);
      uint16_t *dr = (uint16_t *)(dp + (size_t)row * dst_row);
      for (int col = 0; col < w; col++) {
        dr[col * 4 + 0] = sr[col * 3 + 0];
        dr[col * 4 + 1] = sr[col * 3 + 1];
        dr[col * 4 + 2] = sr[col * 3 + 2];
        dr[col * 4 + 3] = 0x3C00u;
      }
    }
  } else if (need_rgb_expand && fmt == GL_RGB && type == GL_UNSIGNED_BYTE) {
    for (int row = 0; row < h; row++) {
      const uint8_t *sr = sp + (size_t)row * src_pitch;
      uint8_t *dr = dp + (size_t)row * dst_row;
      for (int col = 0; col < w; col++) {
        dr[col * 4 + 0] = sr[col * 3 + 0];
        dr[col * 4 + 1] = sr[col * 3 + 1];
        dr[col * 4 + 2] = sr[col * 3 + 2];
        dr[col * 4 + 3] = 255;
      }
    }
  } else if (need_rgb_expand && fmt == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5) {
    for (int row = 0; row < h; row++) {
      const uint16_t *sr = (const uint16_t *)(sp + (size_t)row * src_pitch);
      uint8_t *dr = dp + (size_t)row * dst_row;
      for (int col = 0; col < w; col++) {
        uint16_t px = sr[col];
        dr[col * 4 + 0] = (uint8_t)(((px >> 11) & 0x1Fu) * 255u / 31u);
        dr[col * 4 + 1] = (uint8_t)(((px >> 5)  & 0x3Fu) * 255u / 63u);
        dr[col * 4 + 2] = (uint8_t)(( px        & 0x1Fu) * 255u / 31u);
        dr[col * 4 + 3] = 255;
      }
    }
  } else if (need_rgb_expand && type == GL_UNSIGNED_SHORT_4_4_4_4) {
    for (int row = 0; row < h; row++) {
      const uint16_t *sr = (const uint16_t *)(sp + (size_t)row * src_pitch);
      uint8_t *dr = dp + (size_t)row * dst_row;
      for (int col = 0; col < w; col++) {
        uint16_t px = sr[col];
        dr[col * 4 + 0] = (uint8_t)(((px >> 12) & 0xFu) * 17u);
        dr[col * 4 + 1] = (uint8_t)(((px >> 8)  & 0xFu) * 17u);
        dr[col * 4 + 2] = (uint8_t)(((px >> 4)  & 0xFu) * 17u);
        dr[col * 4 + 3] = (uint8_t)(( px        & 0xFu) * 17u);
      }
    }
  } else if (need_rgb_expand && type == GL_UNSIGNED_SHORT_5_5_5_1) {
    for (int row = 0; row < h; row++) {
      const uint16_t *sr = (const uint16_t *)(sp + (size_t)row * src_pitch);
      uint8_t *dr = dp + (size_t)row * dst_row;
      for (int col = 0; col < w; col++) {
        uint16_t px = sr[col];
        dr[col * 4 + 0] = (uint8_t)(((px >> 11) & 0x1Fu) * 255u / 31u);
        dr[col * 4 + 1] = (uint8_t)(((px >> 6)  & 0x1Fu) * 255u / 31u);
        dr[col * 4 + 2] = (uint8_t)(((px >> 1)  & 0x1Fu) * 255u / 31u);
        dr[col * 4 + 3] = (px & 1u) ? 255u : 0u;
      }
    }
  } else {
    uint32_t copy_row = (uint32_t)w * dst_bpp;
    if (dst_row == src_pitch && copy_row == dst_row) {
      memcpy(dp, sp, (size_t)copy_row * (size_t)h);
    } else {
      for (int row = 0; row < h; row++) {
        memcpy(dp + (size_t)row * dst_row, sp + (size_t)row * src_pitch, copy_row);
      }
    }
  }

  DkImageView v;
  dkImageViewDefaults(&v, &t->dk_img);
  v.layerOffset = layer;
  v.layerCount = 1;
  v.mipLevelOffset = (uint8_t)level;
  v.mipLevelCount = 1;
  DkCopyBuf cb = { st.gpu, 0, 0 };
  DkImageRect rc = { (uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1 };
  if (g_dk.draws_since_barrier) {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
    g_dk.draws_since_barrier = 0;
  }
  dkCmdBufCopyBufferToImage(g_dk.cmdbuf, &cb, &v, &rc, 0);
  g_dk.xfer_dirty |= DK_XFER_IMAGE;
  g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0;
}

void dk_glActiveTexture(GLenum texture) {
  if (texture >= GL_TEXTURE0 && texture < GL_TEXTURE0 + DK_MAX_TEX_UNITS)
    g_dk.active_tex_unit = texture - GL_TEXTURE0;
  else {
    static int n_bad;
    if (n_bad < 10) { n_bad++; debugPrintf("[dkgles3] ActiveTexture out-of-range: 0x%x\n", texture); }
  }
}

void dk_glGenTextures(GLsizei n, GLuint *textures) {
  if (!textures) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (int pass = 0; pass < 2 && id == 0; pass++) {
      for (GLuint k = 1; k < DK_MAX_TEXTURES; k++) {
        if (!g_dk.textures[k].used && g_dk.frame_count >= g_dk.textures[k].retire_frame) {
          DkGlesTexture *t = &g_dk.textures[k];
          memset(t, 0, sizeof(*t));
          t->used = 1;
          t->img_off = UINT32_MAX;
          t->target = GL_TEXTURE_2D;
          t->base_level = 0;
          t->max_level = 1000;
          t->min_filter = GL_NEAREST_MIPMAP_LINEAR;
          t->mag_filter = GL_LINEAR;
          t->wrap_s = GL_REPEAT;
          t->wrap_t = GL_REPEAT;
          t->compare_func = GL_LEQUAL;
          t->srgb_decode = 0x8A49u /* GL_DECODE_EXT */;
          t->desc_skip_srgb = 0;
          t->max_aniso = 1.0f;
          t->samp_dirty = 1;
          t->desc_idx = k;
          t->samp_idx = 0;
          id = k;
          break;
        }
      }
      if (id == 0 && pass == 0) {
        dkgles_drain_all_deferred();
        for (GLuint k = 1; k < DK_MAX_TEXTURES; k++) {
          if (!g_dk.textures[k].used) g_dk.textures[k].retire_frame = 0;
        }
      }
    }
    textures[i] = id;
    if (id == 0) {
      static int n_tf;
      if (!n_tf) { n_tf = 1; debugPrintf("[dkgles3] WARN: texture table FULL (DK_MAX_TEXTURES=%d)\n", DK_MAX_TEXTURES); }
    }
  }
}

void dk_glDeleteTextures(GLsizei n, const GLuint *textures) {
  if (!textures) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = textures[i];
    if (id == 0 || id >= DK_MAX_TEXTURES) continue;
    tex_free_storage(&g_dk.textures[id]);
    g_dk.textures[id].retire_frame = g_dk.frame_count + DK_FB_COUNT + 1;
    g_dk.textures[id].used = 0;
    for (int u = 0; u < DK_MAX_TEX_UNITS; u++) {
      if (g_dk.bound_tex_2d[u] == id) g_dk.bound_tex_2d[u] = 0;
      if (g_dk.bound_tex_cube[u] == id) g_dk.bound_tex_cube[u] = 0;
      if (g_dk.bound_tex_2d_array[u] == id) g_dk.bound_tex_2d_array[u] = 0;
    }
  }
}

void dk_glBindTexture(GLenum target, GLuint texture) {
  uint32_t u = (g_dk.active_tex_unit < DK_MAX_TEX_UNITS) ? g_dk.active_tex_unit : 0;
  if (target == GL_TEXTURE_CUBE_MAP) {
    g_dk.bound_tex_cube[u] = texture;
    if (texture > 0 && texture < DK_MAX_TEXTURES && g_dk.textures[texture].used)
      g_dk.textures[texture].target = GL_TEXTURE_CUBE_MAP;
  } else if (target == GL_TEXTURE_2D_ARRAY) {
    g_dk.bound_tex_2d_array[u] = texture;
    if (texture > 0 && texture < DK_MAX_TEXTURES && g_dk.textures[texture].used)
      g_dk.textures[texture].target = GL_TEXTURE_2D_ARRAY;
  } else if (target == GL_TEXTURE_2D) {
    g_dk.bound_tex_2d[u] = texture;
    if (texture > 0 && texture < DK_MAX_TEXTURES && g_dk.textures[texture].used)
      g_dk.textures[texture].target = GL_TEXTURE_2D;
  }
}

void dk_glPixelStorei(GLenum pname, GLint param) {
  if (pname == GL_UNPACK_ALIGNMENT) g_dk.unpack_align = param;
  else if (pname == GL_PACK_ALIGNMENT) g_dk.pack_align = param;
  else if (pname == GL_UNPACK_ROW_LENGTH) g_dk.unpack_row_len = param;
  else {
    static int s_ps_warn = 0;
    if (s_ps_warn < 4) {
      s_ps_warn++;
      debugPrintf("[dkgles3/WARN] unhandled glPixelStorei pname=0x%x param=%d\n", pname, param);
    }
  }
}

void dk_glTexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t) return;
  int expand = 0;
  tex_alloc_storage(t, width, height, levels, internalformat, 0, 0, &expand);
}

void dk_glTexImage2D(GLenum target, GLint level, GLint internalformat,
                     GLsizei width, GLsizei height, GLint border,
                     GLenum format, GLenum type, const void *pixels) {
  (void)border;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t) return;
  if (level > 0) return; /* only level 0 allocates for non-storage textures */
  int expand = 0;
  g_skip_r8_zero = (pixels != NULL || g_dk.cur_unpack_buf > 0);
  int ok = tex_alloc_storage(t, width, height, 1, (GLenum)internalformat, format, type, &expand);
  g_skip_r8_zero = 0;
  if (!ok)
    return;
  if (pixels || g_dk.cur_unpack_buf > 0) {
    upload_tex_pixels(t, cube_face_layer(target), level, 0, 0, width, height, format, type, pixels, expand);
  }
}

void dk_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                        GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || !t->has_storage) return;
  int expand = ((format == GL_RGB && t->dk_fmt != DkImageFormat_BGR565_Unorm) ||
                ((type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) &&
                 t->dk_fmt == DkImageFormat_RGBA8_Unorm)) ? 1 : 0;
  upload_tex_pixels(t, cube_face_layer(target), level, xoffset, yoffset, width, height, format, type, pixels, expand);
}

static void upload_comp_tex(DkGlesTexture *t, const char *tag, uint16_t layer, int level,
                            int xoffset, int yoffset, int width, int height,
                            GLenum gl_fmt, GLsizei imageSize, const void *data) {
  if (!t || !t->has_storage || level < 0 || level >= t->levels || imageSize <= 0) return;
  if (t->target == GL_TEXTURE_CUBE_MAP) {
    if (layer >= 6) return;
  } else if (t->target == GL_TEXTURE_2D_ARRAY) {
    if (layer >= t->depth) return;
  } else {
    layer = 0;
  }
  if (t->sw_etc2) {
    int mw = t->width >> level; if (mw < 1) mw = 1;
    int mh = t->height >> level; if (mh < 1) mh = 1;
    if (xoffset < 0 || yoffset < 0 || xoffset >= mw || yoffset >= mh) return;
    if (xoffset + width > mw) width = mw - xoffset;
    if (yoffset + height > mh) height = mh - yoffset;
    if (width <= 0 || height <= 0) return;

    const void *src_ptr = data;
    if (g_dk.cur_unpack_buf > 0 && g_dk.cur_unpack_buf < DK_MAX_BUFFERS && g_dk.buffers[g_dk.cur_unpack_buf].used) {
      DkGlesBuffer *pbo = &g_dk.buffers[g_dk.cur_unpack_buf];
      size_t off = (size_t)(uintptr_t)data;
      if (!pbo->cpu_shadow || off + (size_t)imageSize > pbo->size) return;
      src_ptr = pbo->cpu_shadow + off;
    } else if (!src_ptr || (uintptr_t)src_ptr < 0x10000u) {
      return;
    }

    uint64_t tx_t0 = armGetSystemTick();
    uint32_t total = (uint32_t)width * (uint32_t)height * 4u;
    DkStageAlloc st = dkgles_staging_alloc(total, 256);
    if (!st.cpu) { g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0; return; }
    if (!mb_etc2_decode_gl(gl_fmt ? gl_fmt : t->internal_fmt, (unsigned)width, (unsigned)height,
                           (const uint8_t *)src_ptr, (size_t)imageSize, (uint8_t *)st.cpu)) {
      memset(st.cpu, 0, total);
    }
    DkImageView v = t->dk_view;
    v.layerOffset = layer;
    v.layerCount = 1;
    v.mipLevelOffset = (uint8_t)level;
    v.mipLevelCount = 1;
    DkCopyBuf cb = { st.gpu, 0, 0 };
    DkImageRect rc = { (uint32_t)xoffset, (uint32_t)yoffset, 0, (uint32_t)width, (uint32_t)height, 1 };
    if (g_dk.draws_since_barrier) {
      dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
      g_dk.draws_since_barrier = 0;
    }
    dkCmdBufCopyBufferToImage(g_dk.cmdbuf, &cb, &v, &rc, 0);
    g_dk.xfer_dirty |= DK_XFER_IMAGE;
    g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0;
    return;
  }
  if (!t->is_compressed) {
    debugPrintf("[dkgles3/ERR] %s on non-compressed tex id=%u fmt=0x%x dk=%d\n",
                tag, t->desc_idx, gl_fmt, (int)t->dk_fmt);
    return;
  }
  int mw = t->width >> level; if (mw < 1) mw = 1;
  int mh = t->height >> level; if (mh < 1) mh = 1;
  if (xoffset < 0 || yoffset < 0 || xoffset >= mw || yoffset >= mh) return;
  if (xoffset + width > mw) width = mw - xoffset;
  if (yoffset + height > mh) height = mh - yoffset;
  if (width <= 0 || height <= 0) return;

  const void *src_ptr = data;
  if (g_dk.cur_unpack_buf > 0 && g_dk.cur_unpack_buf < DK_MAX_BUFFERS && g_dk.buffers[g_dk.cur_unpack_buf].used) {
    DkGlesBuffer *pbo = &g_dk.buffers[g_dk.cur_unpack_buf];
    size_t off = (size_t)(uintptr_t)data;
    if (!pbo->cpu_shadow || off + (size_t)imageSize > pbo->size) return;
    src_ptr = pbo->cpu_shadow + off;
  } else if (!src_ptr || (uintptr_t)src_ptr < 0x10000u) {
    return;
  }

  uint32_t bw = 4, bh = 4, bpb = 16;
  dkgles_get_fmt_metrics(t->dk_fmt, &bw, &bh, &bpb);
  uint32_t bx = ((uint32_t)width + bw - 1u) / bw;
  uint32_t by = ((uint32_t)height + bh - 1u) / bh;
  uint32_t need = bx * by * bpb;
  uint32_t alloc_sz = ((uint32_t)imageSize > need) ? (uint32_t)imageSize : need;

  uint64_t tx_t0 = armGetSystemTick();
  DkStageAlloc st = dkgles_staging_alloc(alloc_sz, 256);
  if (!st.cpu) { g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0; return; }
  uint32_t copy_sz = ((uint32_t)imageSize < alloc_sz) ? (uint32_t)imageSize : alloc_sz;
  memcpy(st.cpu, src_ptr, copy_sz);
  if (alloc_sz > copy_sz)
    memset((uint8_t *)st.cpu + copy_sz, 0, alloc_sz - copy_sz);

  dkgles_record_op("%s ly=%u lv=%d %dx%d+%d,%d fmt=0x%x dk=%d imgSz=%d need=%u",
                   tag, (unsigned)layer, level, width, height, xoffset, yoffset, gl_fmt, (int)t->dk_fmt, imageSize, need);

  DkImageView v = t->dk_view;
  v.layerOffset = layer;
  v.layerCount = 1;
  v.mipLevelOffset = (uint8_t)level;
  v.mipLevelCount = 1;
  DkCopyBuf cb = { st.gpu, 0, 0 };
  DkImageRect rc = { (uint32_t)xoffset, (uint32_t)yoffset, 0, (uint32_t)width, (uint32_t)height, 1 };
  if (g_dk.draws_since_barrier) {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
    g_dk.draws_since_barrier = 0;
  }
  dkCmdBufCopyBufferToImage(g_dk.cmdbuf, &cb, &v, &rc, 0);
  g_dk.xfer_dirty |= DK_XFER_IMAGE;
  g_dk.perf_tex_ticks += armGetSystemTick() - tx_t0;
}

void dk_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat,
                               GLsizei width, GLsizei height, GLint border,
                               GLsizei imageSize, const void *data) {
  (void)border;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || level > 0) return;
  int expand = 0;
  if (!tex_alloc_storage(t, width, height, 1, internalformat, internalformat, 0, &expand)) return;
  upload_comp_tex(t, "compTex2D", cube_face_layer(target), level, 0, 0, width, height, internalformat, imageSize, data);
}

void dk_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                                  GLsizei width, GLsizei height, GLenum format,
                                  GLsizei imageSize, const void *data) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || !t->has_storage || imageSize <= 0 || level >= t->levels) return;
  upload_comp_tex(t, "compTexSub2D", cube_face_layer(target), level, xoffset, yoffset, width, height, format, imageSize, data);
}

void dk_glTexStorage3D(GLenum target, GLsizei levels, GLenum internalformat,
                       GLsizei width, GLsizei height, GLsizei depth) {
  if (target != GL_TEXTURE_2D_ARRAY) return;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || depth <= 0) return;
  int expand = 0;
  tex_alloc_storage_d(t, width, height, depth, levels, internalformat, 0, 0, &expand);
}

void dk_glTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
                        GLsizei width, GLsizei height, GLsizei depth,
                        GLenum format, GLenum type, const void *pixels) {
  if (target != GL_TEXTURE_2D_ARRAY) return;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || !t->has_storage || depth <= 0 || zoffset < 0) return;
  int expand = ((format == GL_RGB && t->dk_fmt != DkImageFormat_BGR565_Unorm) ||
                ((type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) &&
                 t->dk_fmt == DkImageFormat_RGBA8_Unorm)) ? 1 : 0;
  int bpp = fmt_bpp(format, type);
  uint32_t row = (uint32_t)(width * bpp);
  uint32_t align = (g_dk.unpack_align > 0) ? (uint32_t)g_dk.unpack_align : 4u;
  uint32_t pitch = (g_dk.unpack_row_len > 0) ? (uint32_t)(g_dk.unpack_row_len * bpp) : align_up32(row, align);
  size_t slice_sz = (size_t)pitch * (size_t)height;
  for (GLsizei z = 0; z < depth; z++) {
    const uint8_t *p = pixels ? ((const uint8_t *)pixels + (size_t)z * slice_sz) : NULL;
    upload_tex_pixels(t, (uint16_t)(zoffset + z), level, xoffset, yoffset, width, height, format, type, p, expand);
  }
}

void dk_glCompressedTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
                                  GLsizei width, GLsizei height, GLsizei depth,
                                  GLenum format, GLsizei imageSize, const void *data) {
  if (target != GL_TEXTURE_2D_ARRAY) return;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || !t->has_storage || depth <= 0 || zoffset < 0 || imageSize <= 0 || !data) return;
  GLsizei per_slice = imageSize / depth;
  for (GLsizei z = 0; z < depth; z++) {
    const uint8_t *p = (const uint8_t *)data + (size_t)z * (size_t)per_slice;
    upload_comp_tex(t, "compTexSub3D", (uint16_t)(zoffset + z), level, xoffset, yoffset, width, height, format, per_slice, p);
  }
}

void dk_glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y, GLsizei w, GLsizei h, GLint border) {
  (void)target; (void)level; (void)internalformat; (void)x; (void)y; (void)w; (void)h; (void)border;
}
void dk_glCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h) {
  (void)target; (void)level; (void)xo; (void)yo; (void)x; (void)y; (void)w; (void)h;
}

void dk_glGenerateMipmap(GLenum target) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t || !t->has_storage || t->levels <= 1 || t->is_compressed) return;
  dkgles_ensure_frame();
  dkgles_record_op("genMipmap %dx%d lv=%d dk=%d", t->width, t->height, t->levels, (int)t->dk_fmt);
  for (int l = 1; l < t->levels; l++) {
    int sw = t->width >> (l - 1); if (sw < 1) sw = 1;
    int sh = t->height >> (l - 1); if (sh < 1) sh = 1;
    int dw = t->width >> l; if (dw < 1) dw = 1;
    int dh = t->height >> l; if (dh < 1) dh = 1;
    DkImageView sv = t->dk_view; sv.mipLevelOffset = (uint8_t)(l - 1); sv.mipLevelCount = 1;
    DkImageView dv = t->dk_view; dv.mipLevelOffset = (uint8_t)l; dv.mipLevelCount = 1;
    DkImageRect sr = { 0, 0, 0, (uint32_t)sw, (uint32_t)sh, 1 };
    DkImageRect dr = { 0, 0, 0, (uint32_t)dw, (uint32_t)dh, 1 };
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    dkCmdBufBlitImage(g_dk.cmdbuf, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    g_dk.xfer_dirty = 0;
    g_dk.draws_since_barrier = 0;
  }
}

static DkImageSwizzle map_gl_swizzle(GLint p) {
  switch (p) {
    case GL_ZERO:  return DkImageSwizzle_Zero;
    case GL_ONE:   return DkImageSwizzle_One;
    case GL_RED:   return DkImageSwizzle_Red;
    case 0x1904 /* GL_GREEN */: return DkImageSwizzle_Green;
    case 0x1905 /* GL_BLUE */:  return DkImageSwizzle_Blue;
    case GL_ALPHA: return DkImageSwizzle_Alpha;
    default:       return DkImageSwizzle_Red;
  }
}

void dk_glTexParameteri(GLenum target, GLenum pname, GLint param) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t) return;
  switch (pname) {
    case GL_TEXTURE_MIN_FILTER:   t->min_filter = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_MAG_FILTER:   t->mag_filter = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_WRAP_S:       t->wrap_s = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_WRAP_T:       t->wrap_t = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_COMPARE_MODE: t->compare_mode = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_COMPARE_FUNC: t->compare_func = (GLenum)param; t->samp_dirty = 1; break;
    case GL_TEXTURE_BASE_LEVEL:
      if (t->base_level != param) {
        t->base_level = param;
        if (t->has_storage) { tex_apply_mip_range(t); dkgles_flush_texture_desc(t); }
      }
      break;
    case GL_TEXTURE_MAX_LEVEL:
      if (t->max_level != param) {
        t->max_level = param;
        if (t->has_storage) { tex_apply_mip_range(t); dkgles_flush_texture_desc(t); }
      }
      break;
    case 0x8E42 /* GL_TEXTURE_SWIZZLE_R */:
      t->swizzle[0] = t->dk_view.swizzle[0] = map_gl_swizzle(param);
      t->swz_override_mask |= 0x01u;
      dkgles_flush_texture_desc(t);
      break;
    case 0x8E43 /* GL_TEXTURE_SWIZZLE_G */:
      t->swizzle[1] = t->dk_view.swizzle[1] = map_gl_swizzle(param);
      t->swz_override_mask |= 0x02u;
      dkgles_flush_texture_desc(t);
      break;
    case 0x8E44 /* GL_TEXTURE_SWIZZLE_B */:
      t->swizzle[2] = t->dk_view.swizzle[2] = map_gl_swizzle(param);
      t->swz_override_mask |= 0x04u;
      dkgles_flush_texture_desc(t);
      break;
    case 0x8E45 /* GL_TEXTURE_SWIZZLE_A */:
      t->swizzle[3] = t->dk_view.swizzle[3] = map_gl_swizzle(param);
      t->swz_override_mask |= 0x08u;
      dkgles_flush_texture_desc(t);
      break;
    case 0x8A48 /* GL_TEXTURE_SRGB_DECODE_EXT */:
      if (t->srgb_decode != (GLenum)param) {
        t->srgb_decode = (GLenum)param;
        uint8_t skip = (param == 0x8A4A /* GL_SKIP_DECODE_EXT */) ? 1u : 0u;
        if (t->has_storage && t->desc_skip_srgb != skip) {
          t->desc_skip_srgb = skip;
          dkgles_flush_texture_desc(t);
        }
        static int s_srgb_tex_log = 0;
        if (s_srgb_tex_log < 4) {
          s_srgb_tex_log++;
          debugPrintf("[dkgles3] glTexParameteri SRGB_DECODE tex=%u val=0x%x (dk=%d)\n",
                      t->desc_idx, (unsigned)param, (int)t->dk_fmt);
        }
      }
      break;
    default: break;
  }
}

void dk_glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!t) return;
  if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) { t->max_aniso = param; t->samp_dirty = 1; }
  else dk_glTexParameteri(target, pname, (GLint)param);
}

void dk_glTexParameteriv(GLenum target, GLenum pname, const GLint *params) {
  if (!params) return;
  if (pname == 0x8E46 /* GL_TEXTURE_SWIZZLE_RGBA */) {
    DkGlesTexture *t = bound_tex_ptr(target);
    if (!t) return;
    for (int i = 0; i < 4; i++) {
      t->swizzle[i] = t->dk_view.swizzle[i] = map_gl_swizzle(params[i]);
    }
    t->swz_override_mask |= 0x0Fu;
    dkgles_flush_texture_desc(t);
    return;
  }
  dk_glTexParameteri(target, pname, params[0]);
}

void dk_glGetTexParameteriv(GLenum target, GLenum pname, GLint *params) {
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!params || !t) return;
  switch (pname) {
    case GL_TEXTURE_MIN_FILTER: *params = (GLint)t->min_filter; break;
    case GL_TEXTURE_MAG_FILTER: *params = (GLint)t->mag_filter; break;
    case GL_TEXTURE_WRAP_S:     *params = (GLint)t->wrap_s; break;
    case GL_TEXTURE_WRAP_T:     *params = (GLint)t->wrap_t; break;
    case 0x8A48 /* GL_TEXTURE_SRGB_DECODE_EXT */: *params = (GLint)t->srgb_decode; break;
    default: *params = 0; break;
  }
}

void dk_glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *params) {
  (void)level;
  DkGlesTexture *t = bound_tex_ptr(target);
  if (!params) return;
  if (!t) { *params = 0; return; }
  if (pname == GL_TEXTURE_WIDTH) *params = t->width;
  else if (pname == GL_TEXTURE_HEIGHT) *params = t->height;
  else *params = 0;
}

void dk_glGetTexLevelParameterfv(GLenum target, GLint level, GLenum pname, GLfloat *params) {
  GLint v = 0;
  dk_glGetTexLevelParameteriv(target, level, pname, &v);
  if (params) *params = (GLfloat)v;
}

/* Sampler objects */
void dk_glGenSamplers(GLsizei n, GLuint *samplers) {
  if (!samplers) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (int pass = 0; pass < 2 && id == 0; pass++) {
      for (GLuint k = 1; k < DK_MAX_SAMPLER_OBJS; k++) {
        if (!g_dk.samplers[k].used && g_dk.frame_count >= g_dk.samplers[k].retire_frame) {
          DkGlesSamplerObj *s = &g_dk.samplers[k];
          memset(s, 0, sizeof(*s));
          s->used = 1;
          s->min_filter = GL_NEAREST_MIPMAP_LINEAR;
          s->mag_filter = GL_LINEAR;
          s->wrap_s = GL_REPEAT;
          s->wrap_t = GL_REPEAT;
          s->compare_func = GL_LEQUAL;
          s->srgb_decode = 0x8A49u /* GL_DECODE_EXT */;
          s->max_aniso = 1.0f;
          s->dirty = 1;
          s->samp_idx = 0;
          id = k;
          break;
        }
      }
      if (id == 0 && pass == 0) {
        dkgles_drain_all_deferred();
        for (GLuint k = 1; k < DK_MAX_SAMPLER_OBJS; k++) {
          if (!g_dk.samplers[k].used) g_dk.samplers[k].retire_frame = 0;
        }
      }
    }
    samplers[i] = id;
    if (id == 0) {
      static int n_sf;
      if (!n_sf) { n_sf = 1; debugPrintf("[dkgles3] WARN: sampler obj table FULL (DK_MAX_SAMPLER_OBJS=%d)\n", DK_MAX_SAMPLER_OBJS); }
    }
  }
}

void dk_glDeleteSamplers(GLsizei n, const GLuint *samplers) {
  if (!samplers) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = samplers[i];
    if (id == 0 || id >= DK_MAX_SAMPLER_OBJS) continue;
    g_dk.samplers[id].retire_frame = g_dk.frame_count + DK_FB_COUNT + 1;
    g_dk.samplers[id].used = 0;
    for (int u = 0; u < DK_MAX_TEX_UNITS; u++)
      if (g_dk.bound_sampler[u] == id) g_dk.bound_sampler[u] = 0;
  }
}

void dk_glBindSampler(GLuint unit, GLuint sampler) {
  if (unit < DK_MAX_TEX_UNITS) g_dk.bound_sampler[unit] = sampler;
}

void dk_glSamplerParameteri(GLuint sampler, GLenum pname, GLint param) {
  if (sampler == 0 || sampler >= DK_MAX_SAMPLER_OBJS || !g_dk.samplers[sampler].used) return;
  DkGlesSamplerObj *s = &g_dk.samplers[sampler];
  switch (pname) {
    case GL_TEXTURE_MIN_FILTER:   s->min_filter = (GLenum)param; s->dirty = 1; break;
    case GL_TEXTURE_MAG_FILTER:   s->mag_filter = (GLenum)param; s->dirty = 1; break;
    case GL_TEXTURE_WRAP_S:       s->wrap_s = (GLenum)param; s->dirty = 1; break;
    case GL_TEXTURE_WRAP_T:       s->wrap_t = (GLenum)param; s->dirty = 1; break;
    case GL_TEXTURE_COMPARE_MODE: s->compare_mode = (GLenum)param; s->dirty = 1; break;
    case GL_TEXTURE_COMPARE_FUNC: s->compare_func = (GLenum)param; s->dirty = 1; break;
    case 0x8A48 /* GL_TEXTURE_SRGB_DECODE_EXT */:
      s->srgb_decode = (GLenum)param;
      {
        static int s_srgb_samp_log = 0;
        if (s_srgb_samp_log < 4) {
          s_srgb_samp_log++;
          debugPrintf("[dkgles3] glSamplerParameteri SRGB_DECODE samp=%u val=0x%x\n",
                      sampler, (unsigned)param);
        }
      }
      break;
    default: break;
  }
}

void dk_glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param) {
  if (sampler == 0 || sampler >= DK_MAX_SAMPLER_OBJS || !g_dk.samplers[sampler].used) return;
  DkGlesSamplerObj *s = &g_dk.samplers[sampler];
  if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) { s->max_aniso = param; s->dirty = 1; }
  else dk_glSamplerParameteri(sampler, pname, (GLint)param);
}

/* ---- Renderbuffers & Framebuffers -------------------------------------- */
void dk_glGenRenderbuffers(GLsizei n, GLuint *rbos) {
  if (!rbos) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (GLuint k = 1; k < DK_MAX_RBOS; k++) {
      if (!g_dk.rbos[k].used) {
        memset(&g_dk.rbos[k], 0, sizeof(g_dk.rbos[k]));
        g_dk.rbos[k].used = 1;
        g_dk.rbos[k].img_off = UINT32_MAX;
        id = k;
        break;
      }
    }
    rbos[i] = id;
    if (id == 0) {
      static int n_rf;
      if (!n_rf) { n_rf = 1; debugPrintf("[dkgles3] WARN: RBO table FULL (DK_MAX_RBOS=%d)\n", DK_MAX_RBOS); }
    }
  }
}

void dk_glDeleteRenderbuffers(GLsizei n, const GLuint *rbos) {
  if (!rbos) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = rbos[i];
    if (id == 0 || id >= DK_MAX_RBOS) continue;
    DkGlesRbo *r = &g_dk.rbos[id];
    if (r->has_storage && r->img_off != UINT32_MAX) dkgles_defer_img_free(r->img_pool, r->img_off);
    memset(r, 0, sizeof(*r));
    r->img_off = UINT32_MAX;
    if (g_dk.cur_rbo == id) g_dk.cur_rbo = 0;
  }
}

void dk_glBindRenderbuffer(GLenum target, GLuint renderbuffer) {
  (void)target;
  g_dk.cur_rbo = renderbuffer;
}

void dk_glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
  (void)target;
  if (g_dk.cur_rbo == 0 || g_dk.cur_rbo >= DK_MAX_RBOS || !g_dk.rbos[g_dk.cur_rbo].used) return;
  if (width <= 0 || height <= 0) return;
  DkGlesRbo *r = &g_dk.rbos[g_dk.cur_rbo];
  if (r->has_storage && r->img_off != UINT32_MAX) {
    dkgles_defer_img_free(r->img_pool, r->img_off);
    r->img_pool = 0;
    r->img_off = UINT32_MAX;
    r->has_storage = 0;
  }
  DkImageSwizzle swz[4]; int ic = 0, idp = 0, exp = 0;
  DkImageFormat dk_fmt = dkgles_map_format(internalformat, internalformat, 0, swz, &ic, &idp, &exp);
  DkImageLayoutMaker lm;
  dkImageLayoutMakerDefaults(&lm, g_dk.device);
  lm.type = DkImageType_2D;
  lm.flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  lm.format = dk_fmt;
  lm.dimensions[0] = (uint32_t)width;
  lm.dimensions[1] = (uint32_t)height;
  lm.dimensions[2] = 1;
  DkImageLayout layout;
  dkImageLayoutInitialize(&layout, &lm);
  uint32_t sz = (uint32_t)dkImageLayoutGetSize(&layout);
  uint32_t al = dkImageLayoutGetAlignment(&layout);
  uint8_t pool_idx = 0;
  uint32_t off = dkgles_img_alloc(sz, al, &pool_idx);
  if (off == UINT32_MAX) return;
  dkImageInitialize(&r->dk_img, &layout, g_dk.img_pools[pool_idx].mem, off);
  dkImageViewDefaults(&r->dk_view, &r->dk_img);
  r->img_pool = pool_idx;
  r->img_off = off;
  r->img_size = sz;
  r->internal_fmt = internalformat;
  r->dk_fmt = dk_fmt;
  r->width = width;
  r->height = height;
  r->is_depth = idp;
  r->has_storage = 1;
  dkgles_invalidate_rt();
}

void dk_glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height) {
  (void)samples; /* 1x single-sample only */
  dk_glRenderbufferStorage(target, internalformat, width, height);
}

void dk_glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params) {
  (void)target;
  if (!params) return;
  if (g_dk.cur_rbo == 0 || g_dk.cur_rbo >= DK_MAX_RBOS) { *params = 0; return; }
  DkGlesRbo *r = &g_dk.rbos[g_dk.cur_rbo];
  if (pname == GL_RENDERBUFFER_WIDTH) *params = r->width;
  else if (pname == GL_RENDERBUFFER_HEIGHT) *params = r->height;
  else if (pname == GL_RENDERBUFFER_INTERNAL_FORMAT) *params = (GLint)r->internal_fmt;
  else *params = 0;
}

void dk_glGenFramebuffers(GLsizei n, GLuint *fbos) {
  if (!fbos) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = 0;
    for (GLuint k = 1; k < DK_MAX_FBOS; k++) {
      if (!g_dk.fbos[k].used) {
        memset(&g_dk.fbos[k], 0, sizeof(g_dk.fbos[k]));
        g_dk.fbos[k].used = 1;
        g_dk.fbos[k].draw_bufs[0] = GL_COLOR_ATTACHMENT0;
        g_dk.fbos[k].num_draw_bufs = 1;
        id = k;
        break;
      }
    }
    fbos[i] = id;
    if (id == 0) {
      static int n_ff;
      if (!n_ff) { n_ff = 1; debugPrintf("[dkgles3] WARN: FBO table FULL (DK_MAX_FBOS=%d)\n", DK_MAX_FBOS); }
    }
  }
}

void dk_glDeleteFramebuffers(GLsizei n, const GLuint *fbos) {
  if (!fbos) return;
  for (GLsizei i = 0; i < n; i++) {
    GLuint id = fbos[i];
    if (id == 0 || id >= DK_MAX_FBOS) continue;
    memset(&g_dk.fbos[id], 0, sizeof(g_dk.fbos[id]));
    if (g_dk.cur_draw_fbo == id) g_dk.cur_draw_fbo = 0;
    if (g_dk.cur_read_fbo == id) g_dk.cur_read_fbo = 0;
    dkgles_invalidate_rt();
  }
}

void dk_glBindFramebuffer(GLenum target, GLuint fbo) {
  if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) {
    if (g_dk.cur_draw_fbo != fbo) { g_dk.cur_draw_fbo = fbo; dkgles_invalidate_rt(); }
  }
  if (target == GL_FRAMEBUFFER || target == GL_READ_FRAMEBUFFER) {
    g_dk.cur_read_fbo = fbo;
  }
}

static GLuint fbo_for_target(GLenum target) {
  return (target == GL_READ_FRAMEBUFFER) ? g_dk.cur_read_fbo : g_dk.cur_draw_fbo;
}

void dk_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
  (void)textarget;
  GLuint fid = fbo_for_target(target);
  if (fid == 0 || fid >= DK_MAX_FBOS || !g_dk.fbos[fid].used) return;
  DkGlesFbo *f = &g_dk.fbos[fid];
  if (attachment >= GL_COLOR_ATTACHMENT0 && attachment < GL_COLOR_ATTACHMENT0 + DK_MAX_MRT) {
    int idx = (int)(attachment - GL_COLOR_ATTACHMENT0);
    f->color_is_rbo[idx] = 0; f->color_id[idx] = texture; f->color_level[idx] = level; f->color_layer[idx] = 0;
  } else if (attachment == GL_DEPTH_ATTACHMENT || attachment == GL_DEPTH_STENCIL_ATTACHMENT) {
    f->depth_is_rbo = 0; f->depth_id = texture; f->depth_level = level;
    f->has_stencil = (attachment == GL_DEPTH_STENCIL_ATTACHMENT);
  }
  dkgles_invalidate_rt();
}

void dk_glFramebufferTextureLayer(GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer) {
  GLuint fid = fbo_for_target(target);
  if (fid == 0 || fid >= DK_MAX_FBOS || !g_dk.fbos[fid].used) return;
  DkGlesFbo *f = &g_dk.fbos[fid];
  if (attachment >= GL_COLOR_ATTACHMENT0 && attachment < GL_COLOR_ATTACHMENT0 + DK_MAX_MRT) {
    int idx = (int)(attachment - GL_COLOR_ATTACHMENT0);
    f->color_is_rbo[idx] = 0; f->color_id[idx] = texture; f->color_level[idx] = level; f->color_layer[idx] = layer;
    dkgles_invalidate_rt();
  } else {
    dk_glFramebufferTexture2D(target, attachment, GL_TEXTURE_2D, texture, level);
  }
}

void dk_glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum rbo_target, GLuint renderbuffer) {
  (void)rbo_target;
  GLuint fid = fbo_for_target(target);
  if (fid == 0 || fid >= DK_MAX_FBOS || !g_dk.fbos[fid].used) return;
  DkGlesFbo *f = &g_dk.fbos[fid];
  if (attachment >= GL_COLOR_ATTACHMENT0 && attachment < GL_COLOR_ATTACHMENT0 + DK_MAX_MRT) {
    int idx = (int)(attachment - GL_COLOR_ATTACHMENT0);
    f->color_is_rbo[idx] = 1; f->color_id[idx] = renderbuffer; f->color_level[idx] = 0; f->color_layer[idx] = 0;
  } else if (attachment == GL_DEPTH_ATTACHMENT || attachment == GL_DEPTH_STENCIL_ATTACHMENT) {
    f->depth_is_rbo = 1; f->depth_id = renderbuffer; f->depth_level = 0;
    f->has_stencil = (attachment == GL_DEPTH_STENCIL_ATTACHMENT);
  }
  dkgles_invalidate_rt();
}

GLenum dk_glCheckFramebufferStatus(GLenum target) {
  (void)target;
  return GL_FRAMEBUFFER_COMPLETE;
}

void dk_glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint *params) {
  if (!params) return;
  *params = 0;
  if (pname == 0x8210 /* GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING */) {
    GLuint fid = fbo_for_target(target);
    if (fid == 0) {
      *params = 0x2601 /* GL_LINEAR */;
      return;
    }
    if (fid < DK_MAX_FBOS && g_dk.fbos[fid].used &&
        attachment >= GL_COLOR_ATTACHMENT0 && attachment < GL_COLOR_ATTACHMENT0 + DK_MAX_MRT) {
      int att = (int)(attachment - GL_COLOR_ATTACHMENT0);
      DkGlesFbo *f = &g_dk.fbos[fid];
      GLuint cid = f->color_id[att];
      DkImageFormat df = DkImageFormat_None;
      if (f->color_is_rbo[att] && cid > 0 && cid < DK_MAX_RBOS && g_dk.rbos[cid].has_storage) {
        df = g_dk.rbos[cid].dk_fmt;
      } else if (!f->color_is_rbo[att] && cid > 0 && cid < DK_MAX_TEXTURES && g_dk.textures[cid].has_storage) {
        df = g_dk.textures[cid].dk_fmt;
      }
      *params = dkgles_is_srgb_fmt(df) ? 0x8C40 /* GL_SRGB */ : 0x2601 /* GL_LINEAR */;
    }
  }
}

void dk_glDrawBuffers(GLsizei n, const GLenum *bufs) {
  if (g_dk.cur_draw_fbo == 0 || g_dk.cur_draw_fbo >= DK_MAX_FBOS || !g_dk.fbos[g_dk.cur_draw_fbo].used) return;
  DkGlesFbo *f = &g_dk.fbos[g_dk.cur_draw_fbo];
  int cnt = (n > DK_MAX_MRT) ? DK_MAX_MRT : (int)n;
  if (cnt < 0) cnt = 0;
  f->num_draw_bufs = cnt;
  for (int i = 0; i < cnt; i++) f->draw_bufs[i] = bufs ? bufs[i] : GL_NONE;
  dkgles_invalidate_rt();
}
void dk_glReadBuffer(GLenum src) { (void)src; }
void dk_glInvalidateFramebuffer(GLenum target, GLsizei n, const GLenum *att) { (void)target; (void)n; (void)att; }

static const DkImageView *get_fbo_color_view(GLuint fid, int *out_w, int *out_h) {
  if (fid == 0) {
    *out_w = g_dk.fb_w; *out_h = g_dk.fb_h;
    return &g_dk.sc_views[g_dk.sc_slot];
  }
  if (fid >= DK_MAX_FBOS || !g_dk.fbos[fid].used) return NULL;
  DkGlesFbo *f = &g_dk.fbos[fid];
  if (f->color_id[0] == 0) return NULL;
  if (f->color_is_rbo[0]) {
    if (f->color_id[0] >= DK_MAX_RBOS) return NULL;
    DkGlesRbo *r = &g_dk.rbos[f->color_id[0]];
    if (!r->used || !r->has_storage) return NULL;
    *out_w = r->width; *out_h = r->height;
    return &r->dk_view;
  } else {
    if (f->color_id[0] >= DK_MAX_TEXTURES) return NULL;
    DkGlesTexture *t = &g_dk.textures[f->color_id[0]];
    if (!t->used || !t->has_storage) return NULL;
    *out_w = t->width; *out_h = t->height;
    return &t->dk_view;
  }
}

void dk_glBlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1,
                          GLint dx0, GLint dy0, GLint dx1, GLint dy1,
                          GLbitfield mask, GLenum filter) {
  if (!(mask & GL_COLOR_BUFFER_BIT)) return;
  dkgles_ensure_frame();
  int sw = 0, sh = 0, dw = 0, dh = 0;
  const DkImageView *sv = get_fbo_color_view(g_dk.cur_read_fbo, &sw, &sh);
  const DkImageView *dv = get_fbo_color_view(g_dk.cur_draw_fbo, &dw, &dh);
  if (!sv || !dv || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;

  uint32_t flags = (filter == GL_LINEAR) ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest;
  if ((sx0 > sx1) != (dx0 > dx1)) flags |= DkBlitFlag_FlipX;
  if ((sy0 > sy1) != (dy0 > dy1)) flags |= DkBlitFlag_FlipY;

  int sminx = sx0 < sx1 ? sx0 : sx1, smaxx = sx0 < sx1 ? sx1 : sx0;
  int sminy = sy0 < sy1 ? sy0 : sy1, smaxy = sy0 < sy1 ? sy1 : sy0;
  int dminx = dx0 < dx1 ? dx0 : dx1, dmaxx = dx0 < dx1 ? dx1 : dx0;
  int dminy = dy0 < dy1 ? dy0 : dy1, dmaxy = dy0 < dy1 ? dy1 : dy0;
  int srw = smaxx - sminx, srh = smaxy - sminy;
  int drw = dmaxx - dminx, drh = dmaxy - dminy;
  if (srw <= 0 || srh <= 0 || drw <= 0 || drh <= 0) return;

  /* Convert GL bottom-left Y to Deko3D 2D blit top-left Y */
  int sy_top = sh - smaxy; if (sy_top < 0) sy_top = 0;
  int dy_top = dh - dmaxy; if (dy_top < 0) dy_top = 0;
  DkImageRect sr = { (uint32_t)sminx, (uint32_t)sy_top, 0, (uint32_t)srw, (uint32_t)srh, 1 };
  DkImageRect dr = { (uint32_t)dminx, (uint32_t)dy_top, 0, (uint32_t)drw, (uint32_t)drh, 1 };
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
  dkCmdBufBlitImage(g_dk.cmdbuf, sv, &sr, dv, &dr, flags, 0);
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
  g_dk.xfer_dirty = 0;
  g_dk.draws_since_barrier = 0;
  dkgles_invalidate_rt();
  g_dk.state_dirty = DK_DIRTY_ALL;
}
