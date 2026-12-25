/* dk_internal.h -- Internal state & pools for native deko3d GLES3 backend. */
#ifndef DK_INTERNAL_H
#define DK_INTERNAL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <deko3d.h>
#include <switch.h>

#include "dk_gl_types.h"
#include "dk_api.h"

#define DK_FB_COUNT          2
#define DK_FB_W              1280
#define DK_FB_H              720

#define DK_CODE_POOL_SIZE    (24 * 1024 * 1024)
#define DK_IMAGE_POOL_SIZE   (256 * 1024 * 1024)
#define DK_MAX_IMG_POOLS     6
#define DK_IMG_OVERFLOW_SIZE (128 * 1024 * 1024)
#define DK_DATA_POOL_SIZE    (96 * 1024 * 1024)
#define DK_MAX_DATA_POOLS    4
#define DK_DATA_OVERFLOW_SIZE (64 * 1024 * 1024)
#define DK_CMDMEM_SIZE       (4 * 1024 * 1024)
#define DK_STAGING_SIZE      (16 * 1024 * 1024)
#define DK_MAX_EXTRA_CMDMEM  8

#define DK_MAX_IMG_DESCS     16384
#define DK_MAX_SAMP_DESCS    512

#define DK_MAX_BUFFERS       8192
#define DK_MAX_TEXTURES      12288
#define DK_MAX_SAMPLER_OBJS  256
_Static_assert(DK_MAX_SAMP_DESCS <= 4096, "Maxwell SET_TEX_SAMPLER_POOL max is 4096");
_Static_assert(DK_MAX_TEXTURES < DK_MAX_IMG_DESCS,
               "Texture image descriptor indices must fit within DK_MAX_IMG_DESCS");
#define DK_MAX_RBOS          512
#define DK_MAX_FBOS          1024
#define DK_MAX_VAOS          512
#define DK_MAX_SHADERS       4096
#define DK_MAX_PROGRAMS      2048
#define DK_MAX_PACK_SHADERS  8192
#define DK_MAX_TEX_UNITS     32
#define DK_MAX_ATTRIBS       16
#define DK_MAX_UNIFORMS_PER_SH   128
#define DK_MAX_SAMPLERS_PER_SH   32
#define DK_MAX_ATTRS_PER_SH      16
#define DK_MAX_UBO_BLOCKS_PER_SH 15
#define DK_MAX_UBO_BINDINGS      16
#define DK_MAX_MRT               4
#define DK_MAX_SHADOW_UBO        65536

/* Simple coalescing free-list sub-allocator inside a DkMemBlock */
#define DK_MAX_ALLOC_BLOCKS 8192
typedef struct {
  uint32_t offset;
  uint32_t size;
  int      used;
} DkFreeBlock;

typedef struct {
  DkMemBlock  mem;
  void       *cpu_base;
  DkGpuAddr   gpu_base;
  uint32_t    total_size;
  DkFreeBlock blocks[DK_MAX_ALLOC_BLOCKS];
  int         nblocks;
} DkSubPool;

uint32_t dk_pool_alloc(DkSubPool *p, uint32_t size, uint32_t align);
void     dk_pool_free(DkSubPool *p, uint32_t offset);
uint32_t dkgles_img_alloc(uint32_t size, uint32_t align, uint8_t *out_pool);
void     dkgles_img_free(uint8_t pool_idx, uint32_t offset);
uint32_t dkgles_img_used_bytes(void);
uint32_t dkgles_img_total_bytes(void);
uint32_t dkgles_data_alloc(uint32_t size, uint32_t align, uint8_t *out_pool);
void     dkgles_data_free(uint8_t pool_idx, uint32_t offset);
uint32_t dkgles_data_used_bytes(void);
uint32_t dkgles_data_total_bytes(void);
void     dkgles_defer_img_free(uint8_t pool_idx, uint32_t offset);
void     dkgles_defer_data_free(uint8_t pool_idx, uint32_t offset);
void     dkgles_drain_all_deferred(void);

#define DK_DIRTY_VP      (1u << 0)
#define DK_DIRTY_SCISSOR (1u << 1)
#define DK_DIRTY_RASTER  (1u << 2)
#define DK_DIRTY_COLOR   (1u << 3)
#define DK_DIRTY_CWRITE  (1u << 4)
#define DK_DIRTY_BLEND   (1u << 5)
#define DK_DIRTY_DEPTH   (1u << 6)
#define DK_DIRTY_SHADER  (1u << 7)
#define DK_DIRTY_MS      (1u << 8)
#define DK_DIRTY_ALL     0xFFFFFFFFu

#define DK_XFER_IMAGE    (1u << 0)
#define DK_XFER_DESC     (1u << 1)
#define DK_XFER_BUF      (1u << 2)

/* Staging ring allocation (auto-flushes safely if full) */
typedef struct {
  void     *cpu;
  DkGpuAddr gpu;
  uint32_t  offset;
} DkStageAlloc;

DkStageAlloc dkgles_staging_alloc(uint32_t size, uint32_t align);
void         dkgles_ensure_frame(void);
void         dkgles_flush_midframe(void);
void         dkgles_update_image_desc(uint32_t idx, const DkImageView *view);
void         dkgles_update_sampler_desc(uint32_t idx, const DkSampler *sampler);
void         dkgles_invalidate_rt(void);
void         dkgles_mark_desc_dirty(void);
void         dkgles_flush_xfer_barrier(void);

/* Loaded .dksh shader pack entry */
typedef struct {
  char     name[64];
  uint32_t loc;
  uint32_t gl_type;
} DkPackAttr;

typedef struct {
  char     name[64];
  uint32_t offset;
  uint32_t count;
  uint32_t stride;
  uint32_t gl_type;
} DkPackUniform;

typedef struct {
  char     name[64];
  uint32_t binding;
  uint32_t gl_type;
} DkPackSampler;

typedef struct {
  char     name[64];
  uint32_t dk_slot;    /* Maxwell CB slot 1..15 in compiled .dksh */
  uint32_t gl_binding; /* Default GL binding from UNITY_BINDING(x) */
  uint32_t size;       /* std140 byte size */
} DkPackUboBlock;

typedef struct {
  char     name[64];
  uint32_t block_idx;  /* index into shader's ubo_blocks[] (or program's prog_ubos[]) */
  uint32_t offset;     /* std140 byte offset inside block */
  uint32_t count;      /* array element count (>= 1) */
  uint32_t stride;     /* array stride in bytes */
  uint32_t gl_type;    /* GL_FLOAT_VEC4, etc. */
} DkPackUboMember;

typedef struct {
  uint64_t         hash;
  uint32_t         stage;        /* 0 = VS, 4 = FS */
  uint32_t         ubo_size;
  uint32_t         num_attribs;
  uint32_t         num_uniforms;
  uint32_t         num_samplers;
  uint32_t         num_ubo_blocks;
  uint32_t         num_ubo_members;
  uint64_t         dksh_file_off;
  uint32_t         dksh_size;
  uint8_t          uploaded;
  uint8_t          load_failed;
  DkPackAttr       attribs[DK_MAX_ATTRS_PER_SH];
  DkPackUniform    uniforms[DK_MAX_UNIFORMS_PER_SH];
  DkPackSampler    samplers[DK_MAX_SAMPLERS_PER_SH];
  DkPackUboBlock   ubo_blocks[DK_MAX_UBO_BLOCKS_PER_SH];
  DkPackUboMember *ubo_members;
  DkShader         dk_shader;
  int              valid;
} DkPackEntry;

/* GL objects */
typedef struct {
  int       used;
  uint32_t  size;
  uint8_t  *cpu_shadow;
  uint8_t   gpu_pool;
  uint32_t  gpu_off;
  uint32_t  gpu_cap;
  uint32_t  update_count;
  DkGpuAddr stage_gpu;
  uint64_t  stage_frame;
  uint32_t  stage_gen;
  int       dirty;
  int       mapped;
  uint32_t  map_off;
  uint32_t  map_len;
  GLbitfield map_access;
} DkGlesBuffer;

typedef struct {
  int            used;
  GLenum         target;
  GLenum         internal_fmt;
  DkImageFormat  dk_fmt;
  DkImageSwizzle swizzle[4];
  uint8_t        swz_override_mask;
  int            width;
  int            height;
  int            depth;
  int            levels;
  int            base_level;
  int            max_level;
  int            is_compressed;
  uint8_t        sw_etc2;
  int            is_depth;
  uint8_t        img_pool;
  uint32_t       img_off;
  uint32_t       img_size;
  DkImage        dk_img;
  DkImageView    dk_view;
  uint32_t       desc_idx;
  int            has_storage;
  /* Sampler parameters */
  GLenum min_filter;
  GLenum mag_filter;
  GLenum wrap_s;
  GLenum wrap_t;
  GLenum compare_mode;
  GLenum compare_func;
  GLenum srgb_decode;
  uint8_t desc_skip_srgb;
  float  max_aniso;
  int    samp_dirty;
  uint32_t samp_idx;
  uint64_t retire_frame;
} DkGlesTexture;

typedef struct {
  int      used;
  GLenum   min_filter;
  GLenum   mag_filter;
  GLenum   wrap_s;
  GLenum   wrap_t;
  GLenum   compare_mode;
  GLenum   compare_func;
  GLenum   srgb_decode;
  float    max_aniso;
  int      dirty;
  uint32_t samp_idx;
  uint64_t retire_frame;
} DkGlesSamplerObj;

typedef struct {
  int           used;
  GLenum        internal_fmt;
  DkImageFormat dk_fmt;
  int           width;
  int           height;
  int           is_depth;
  uint8_t       img_pool;
  uint32_t      img_off;
  uint32_t      img_size;
  DkImage       dk_img;
  DkImageView   dk_view;
  int           has_storage;
} DkGlesRbo;

typedef struct {
  int    used;
  int    color_is_rbo[DK_MAX_MRT];
  GLuint color_id[DK_MAX_MRT];
  int    color_level[DK_MAX_MRT];
  int    color_layer[DK_MAX_MRT];
  GLenum draw_bufs[DK_MAX_MRT];
  int    num_draw_bufs;
  int    depth_is_rbo;
  GLuint depth_id;
  int    depth_level;
  int    has_stencil;
} DkGlesFbo;

typedef struct {
  int        enabled;
  GLint      size;
  GLenum     type;
  GLboolean  normalized;
  GLsizei    stride;
  const void *pointer;
  GLuint     vbo;
  GLuint     divisor;
  int        is_int;
} DkVtxAttrib;

typedef struct {
  int         used;
  GLuint      ibo;
  uint16_t    enabled_mask;
  uint16_t    vbo_mask;
  DkVtxAttrib attribs[DK_MAX_ATTRIBS];
} DkGlesVao;

typedef struct {
  int      used;
  GLenum   type;
  uint64_t hash;
  char    *src;
  size_t   src_len;
  int      compiled;
  const DkPackEntry *pack;
} DkGlesShader;

typedef struct {
  char name[64];
  int  user_loc;
} DkBindAttr;

typedef struct {
  char     name[64];
  int8_t   vs_slot;    /* -1 if unused in VS, else 1..15 */
  int8_t   fs_slot;    /* -1 if unused in FS, else 1..15 */
  uint32_t size;
  uint32_t gl_binding; /* 0..DK_MAX_UBO_BINDINGS-1 */
} DkProgUboBlock;

typedef struct {
  int      used;
  GLuint   vs_id;
  GLuint   fs_id;
  const DkPackEntry *vs;
  const DkPackEntry *fs;
  int      linked;
  DkBindAttr bind_attrs[DK_MAX_ATTRS_PER_SH];
  int      num_bind_attrs;
  int8_t   attr_user_loc[DK_MAX_ATTRS_PER_SH];
  int8_t   vs_to_fs_uni[DK_MAX_UNIFORMS_PER_SH];
  uint8_t *vs_ubo;
  uint32_t vs_ubo_cap;
  uint8_t *fs_ubo;
  uint32_t fs_ubo_cap;
  int      vs_ubo_dirty;
  int      fs_ubo_dirty;
  DkGpuAddr vs_ubo_gpu;
  uint64_t  vs_ubo_frame;
  uint32_t  vs_ubo_gen;
  DkGpuAddr fs_ubo_gpu;
  uint64_t  fs_ubo_frame;
  uint32_t  fs_ubo_gen;
  int      vs_sampler_units[DK_MAX_SAMPLERS_PER_SH];
  int      sampler_units[DK_MAX_SAMPLERS_PER_SH]; /* FS sampler binding -> GL tex unit */
  DkProgUboBlock   prog_ubos[DK_MAX_UBO_BINDINGS];
  int              num_prog_ubos;
  DkPackUboMember *prog_ubo_members;
  int              num_prog_ubo_members;
} DkGlesProgram;

typedef struct {
  GLuint   buf;
  uint32_t offset;
  uint32_t size; /* 0 = whole buffer from offset */
} DkUboBinding;

typedef struct {
  GLenum   min_filter;
  GLenum   mag_filter;
  GLenum   wrap_s;
  GLenum   wrap_t;
  GLenum   compare_mode;
  GLenum   compare_func;
  uint16_t max_aniso_q;
  uint8_t  valid;
} DkSamplerKey;

#define DK_MAX_DEFERRED_FREES 1024
typedef struct {
  uint8_t  kind;     /* 0 = img, 1 = data */
  uint8_t  pool_idx;
  uint32_t offset;
} DkDeferredFree;

typedef struct {
  /* Core deko3d */
  DkDevice    device;
  DkQueue     queue;
  DkCmdBuf    cmdbuf;
  DkMemBlock  cmdmem[DK_FB_COUNT];
  DkMemBlock  extra_cmdmem[DK_MAX_EXTRA_CMDMEM];
  int         num_extra_cmdmem;
  DkFence     frame_fences[DK_FB_COUNT];
  DkMemBlock  staging_mem[DK_FB_COUNT];
  void       *staging_cpu[DK_FB_COUNT];
  DkGpuAddr   staging_gpu[DK_FB_COUNT];
  uint32_t    staging_head;
  int         frame_slot;
  int         frame_active;
  DkDeferredFree deferred[DK_FB_COUNT][DK_MAX_DEFERRED_FREES];
  int            deferred_cnt[DK_FB_COUNT];
  RMutex         lock;
  int            lock_init;

  DkSubPool   pool_code;
  uint32_t    code_head;
  DkSubPool   img_pools[DK_MAX_IMG_POOLS];
  int         num_img_pools;
  DkSubPool   data_pools[DK_MAX_DATA_POOLS];
  int         num_data_pools;
  uint32_t    flush_gen;
  uint32_t    state_dirty;
  GLuint      bound_program;
  DkGpuAddr   bound_vs_ubos[16];
  uint32_t    bound_vs_ubo_sz[16];
  DkGpuAddr   bound_fs_ubos[16];
  uint32_t    bound_fs_ubo_sz[16];
  uint64_t    bound_vs_tex_handle[DK_MAX_SAMPLERS_PER_SH];
  uint64_t    bound_tex_handle[DK_MAX_SAMPLERS_PER_SH];
  DkUboBinding ubo_bindings[DK_MAX_UBO_BINDINGS];
  DkSamplerKey samp_cache[DK_MAX_SAMP_DESCS];
  uint32_t     samp_cache_cnt;
  char         pack_path[600];
  void        *pack_fp;
  int          pack_version;
  int         last_vtx_nbind;
  DkVtxAttribState last_vtx_attribs[DK_MAX_ATTRIBS];
  DkVtxBufferState last_vtx_bufs[DK_MAX_ATTRIBS];
  DkBufExtents     last_vtx_exts[DK_MAX_ATTRIBS];

  /* Descriptor sets inside pool_data */
  uint32_t    img_desc_off;
  DkImageDescriptor *img_descs;
  uint32_t    samp_desc_off;
  DkSamplerDescriptor *samp_descs;
  uint32_t    next_img_desc;
  uint32_t    next_samp_desc;
  int         desc_dirty;
  int         code_dirty;
  uint32_t    xfer_dirty;
  int         draws_since_barrier;

  /* Swapchain */
  DkSwapchain swapchain;
  DkImage     sc_images[DK_FB_COUNT];
  DkImageView sc_views[DK_FB_COUNT];
  const DkImageView *lsfg_rt_view;
  uint32_t    sc_mem_off[DK_FB_COUNT];
  DkImage     sc_depth;
  DkImageView sc_depth_view;
  uint32_t    sc_depth_off;
  DkImage     fallback_tex;
  DkImageView fallback_tex_view;
  uint32_t    fallback_tex_off;
  int         sc_slot;
  int         sc_acquired;
  int         fb_w;
  int         fb_h;
  int         swap_interval;
  int         initialized;
  int         in_overlay;

  /* Shader pack (dynamic + O(1) open-addressing hash table) */
  DkPackEntry *pack_entries;
  int          num_pack;
  int          pack_cap;
  int         *pack_ht;
  uint32_t     pack_ht_mask;
  const DkPackEntry *fallback_vs;
  const DkPackEntry *fallback_fs;

  /* GL object tables */
  DkGlesBuffer     buffers[DK_MAX_BUFFERS];
  DkGlesTexture    textures[DK_MAX_TEXTURES];
  DkGlesSamplerObj samplers[DK_MAX_SAMPLER_OBJS];
  DkGlesRbo        rbos[DK_MAX_RBOS];
  DkGlesFbo        fbos[DK_MAX_FBOS];
  DkGlesVao        vaos[DK_MAX_VAOS];
  DkGlesShader     shaders[DK_MAX_SHADERS];
  DkGlesProgram    programs[DK_MAX_PROGRAMS];
  DkGlesVao        default_vao;

  /* Current GL state */
  GLenum last_error;
  GLuint cur_vbo;
  GLuint cur_ubo;
  GLuint cur_pack_buf;
  GLuint cur_unpack_buf;
  GLuint cur_copy_read_buf;
  GLuint cur_copy_write_buf;
  GLuint cur_tfb_buf;
  GLuint cur_ssbo_buf;
  GLuint cur_atomic_buf;
  GLuint cur_indirect_buf;
  GLuint cur_vao;
  GLuint cur_draw_fbo;
  GLuint cur_read_fbo;
  GLuint cur_rbo;
  GLuint cur_program;
  GLuint active_tex_unit;
  GLuint bound_tex_2d[DK_MAX_TEX_UNITS];
  GLuint bound_tex_cube[DK_MAX_TEX_UNITS];
  GLuint bound_tex_2d_array[DK_MAX_TEX_UNITS];
  GLuint bound_sampler[DK_MAX_TEX_UNITS];
  GLint  unpack_align;
  GLint  pack_align;
  GLint  unpack_row_len;

  /* Render target binding cache */
  int    rt_bound;
  GLuint rt_fbo_bound;
  int    rt_w;
  int    rt_h;

  /* Raster / blend / depth / stencil / viewport */
  int       vp_x, vp_y, vp_w, vp_h;
  float     depth_near, depth_far;
  int       sc_enable;
  int       sc_x, sc_y, sc_w, sc_h;
  int       cull_enable;
  GLenum    cull_mode;
  GLenum    front_face;
  int       poly_offset_fill;
  float     poly_offset_factor, poly_offset_units;
  int       blend_enable;
  GLenum    blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a;
  GLenum    blend_eq_rgb, blend_eq_a;
  float     blend_const[4];
  GLboolean color_mask[4];
  int       depth_test;
  int       depth_write;
  GLenum    depth_func;
  int       stencil_test;
  GLenum    st_func_f, st_func_b;
  GLint     st_ref_f, st_ref_b;
  GLuint    st_mask_f, st_mask_b;
  GLuint    st_wmask_f, st_wmask_b;
  GLenum    st_sfail_f, st_dfail_f, st_dpass_f;
  GLenum    st_sfail_b, st_dfail_b, st_dpass_b;
  float     clear_color[4];
  float     clear_depth;
  int       clear_stencil;
  float     default_attribs[DK_MAX_ATTRIBS][4];
  DkGpuAddr default_attr_gpu[DK_MAX_ATTRIBS];
  uint64_t  default_attr_frame[DK_MAX_ATTRIBS];
  uint32_t  default_attr_gen[DK_MAX_ATTRIBS];

  /* Stats */
  uint64_t  frame_count;
  uint64_t  draw_count;
  uint64_t  miss_shader_count;
  uint32_t  tex_alloc_comp;
  uint32_t  tex_alloc_raw;
  /* Periodic [perf] counters (reset every ~2s by dkgles_perf_log_and_reset) */
  uint64_t  perf_frames;
  uint64_t  perf_draws;
  uint64_t  perf_tris;
  uint64_t  perf_fbo_sw;
  uint64_t  perf_sh_sw;
  uint64_t  perf_ubo_up;
  uint64_t  perf_tex_b;
  uint64_t  perf_dyn_bytes;
  uint64_t  perf_midflush;
  uint64_t  perf_draw_ticks;
  uint64_t  perf_prep_ticks;
  uint64_t  perf_buf_ticks;
  uint64_t  perf_tex_ticks;
  uint64_t  perf_swap_ticks;
  uint64_t  perf_gpu_wait_ticks;
  uint64_t  perf_uni_ticks;
} DkGlesState;

extern DkGlesState g_dk;

/* Shared helpers */
int  dkgles_init(void);
void dkgles_load_shader_pack(void);
void dkgles_flush_rt(void);
void dkgles_flush_texture_desc(DkGlesTexture *t);
DkImageFormat dkgles_strip_srgb_fmt(DkImageFormat fmt);
int  dkgles_is_srgb_fmt(DkImageFormat fmt);
DkGpuAddr dkgles_get_buffer_gpu(DkGlesBuffer *b);
void      dkgles_sync_buffer_gpu(DkGlesBuffer *b);
uint32_t dkgles_sampler_slot_for(DkGlesTexture *t, DkGlesSamplerObj *so);
uint32_t dkgles_intern_sampler(GLenum minf, GLenum magf, GLenum ws, GLenum wt,
                               GLenum cmode, GLenum cfunc, float aniso);
void dkgles_ensure_shader_uploaded(DkPackEntry *e);
DkCompareOp dkgles_map_cmp(GLenum e);
DkBlendOp   dkgles_map_blend_op(GLenum e);
DkBlendFactor dkgles_map_blend_factor(GLenum e);
DkStencilOp dkgles_map_stencil_op(GLenum e);
DkImageFormat dkgles_map_format(GLenum internal_fmt, GLenum fmt, GLenum type,
                                DkImageSwizzle swz[4], int *is_comp, int *is_depth,
                                int *need_rgb_expand);
void dkgles_get_fmt_metrics(DkImageFormat fmt, uint32_t *out_bw, uint32_t *out_bh, uint32_t *out_bpb);
void dkgles_record_op(const char *fmt, ...);
void dkgles_fill_sampler(DkSampler *out, GLenum minf, GLenum magf, GLenum ws, GLenum wt,
                         GLenum cmode, GLenum cfunc, float aniso);

#endif /* DK_INTERNAL_H */
