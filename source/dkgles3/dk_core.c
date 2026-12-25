/* dk_core.c -- Native Deko3D device, queue, pools, swapchain, frame ring & overlay. */
#include "dk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "../config.h"
#include "../error.h"
#include "../libc_shim.h"
#include "../lsfg/mb_lsfg.h"
#include "../util.h"

static inline void debug_log_commit(void) { debug_log_flush(); }
#define crashPrintf debugPrintf

DkGlesState g_dk;
static int g_frame_submitted[DK_FB_COUNT];
static char g_last_dk_err[256];
static char g_last_dk_op[256];
static int g_dk_err_crash_logged;

void dkgles_record_op(const char *fmt, ...) {
  if (!fmt) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_last_dk_op, sizeof(g_last_dk_op), fmt, ap);
  va_end(ap);
}

static void dk_debug_cb(void *userData, const char *ctx, DkResult res, const char *msg) {
  (void)userData;
  snprintf(g_last_dk_err, sizeof(g_last_dk_err), "%s (rc=%d): %s",
           ctx ? ctx : "?", (int)res, msg ? msg : "");
  debugPrintf("[dkgles3/ERR] %s\n", g_last_dk_err);
  if (g_dk_err_crash_logged < 32) {
    g_dk_err_crash_logged++;
    crashPrintf("[dkgles3/ERR] %s\n", g_last_dk_err);
  }
}

static inline uint32_t align_up32(uint32_t v, uint32_t a) {
  return (v + a - 1u) & ~(a - 1u);
}

static void dk_cmdbuf_add_mem_cb(void *userData, DkCmdBuf cmdbuf, size_t minReqSize) {
  (void)userData;
  if (g_dk.num_extra_cmdmem >= DK_MAX_EXTRA_CMDMEM) {
    crashPrintf("[dkgles3/ERR] cmdbuf overflow: extra_cmdmem slots exhausted (req=%zu)\n", minReqSize);
    debugPrintf("[dkgles3/ERR] cmdbuf overflow: extra_cmdmem slots exhausted (req=%zu)\n", minReqSize);
    return;
  }
  uint32_t want = (uint32_t)(minReqSize > (1024u * 1024u) ? minReqSize : (1024u * 1024u));
  want = align_up32(want, DK_MEMBLOCK_ALIGNMENT);
  DkMemBlockMaker cm;
  dkMemBlockMakerDefaults(&cm, g_dk.device, want);
  cm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
  DkMemBlock mb = dkMemBlockCreate(&cm);
  if (!mb) {
    crashPrintf("[dkgles3/ERR] cmdbuf overflow: dkMemBlockCreate(%u) failed\n", want);
    debugPrintf("[dkgles3/ERR] cmdbuf overflow: dkMemBlockCreate(%u) failed\n", want);
    return;
  }
  g_dk.extra_cmdmem[g_dk.num_extra_cmdmem++] = mb;
  dkCmdBufAddMemory(cmdbuf, mb, 0, want - 256);
  debugPrintf("[dkgles3] cmdbuf expanded +%u KB (slot %d/%d)\n",
              want >> 10, g_dk.num_extra_cmdmem, DK_MAX_EXTRA_CMDMEM);
}

/* ---- Coalescing free-list sub-allocator -------------------------------- */
static int dk_pool_init(DkSubPool *p, DkDevice dev, uint32_t size, uint32_t flags) {
  memset(p, 0, sizeof(*p));
  DkMemBlockMaker mm;
  dkMemBlockMakerDefaults(&mm, dev, align_up32(size, DK_MEMBLOCK_ALIGNMENT));
  mm.flags = flags;
  p->mem = dkMemBlockCreate(&mm);
  if (!p->mem) return 0;
  p->cpu_base = dkMemBlockGetCpuAddr(p->mem);
  p->gpu_base = dkMemBlockGetGpuAddr(p->mem);
  p->total_size = dkMemBlockGetSize(p->mem);
  p->blocks[0].offset = 0;
  p->blocks[0].size = p->total_size;
  p->blocks[0].used = 0;
  p->nblocks = 1;
  return 1;
}

static uint32_t dk_pool_alloc_internal(DkSubPool *p, uint32_t size, uint32_t align, int log_oom) {
  if (size == 0) size = 16;
  if (align == 0) align = 16;
  for (int i = 0; i < p->nblocks; i++) {
    DkFreeBlock *b = &p->blocks[i];
    if (b->used) continue;
    uint32_t aligned = align_up32(b->offset, align);
    uint32_t pad = aligned - b->offset;
    if (b->size < pad + size) continue;
    /* Split leading padding */
    if (pad > 0) {
      if (p->nblocks >= DK_MAX_ALLOC_BLOCKS) continue;
      memmove(&p->blocks[i + 1], &p->blocks[i],
              (size_t)(p->nblocks - i) * sizeof(DkFreeBlock));
      p->blocks[i].size = pad;
      p->blocks[i].used = 0;
      p->nblocks++;
      i++;
      b = &p->blocks[i];
      b->offset = aligned;
      b->size -= pad;
    }
    /* Split trailing free space */
    if (b->size > size && p->nblocks < DK_MAX_ALLOC_BLOCKS) {
      memmove(&p->blocks[i + 2], &p->blocks[i + 1],
              (size_t)(p->nblocks - i - 1) * sizeof(DkFreeBlock));
      p->blocks[i + 1].offset = b->offset + size;
      p->blocks[i + 1].size = b->size - size;
      p->blocks[i + 1].used = 0;
      b->size = size;
      p->nblocks++;
    }
    b->used = 1;
    return b->offset;
  }
  if (log_oom) {
    debugPrintf("[dkgles3] OOM in subpool (req=%u align=%u total=%u blocks=%d)\n",
                size, align, p->total_size, p->nblocks);
  }
  return UINT32_MAX;
}

uint32_t dk_pool_alloc(DkSubPool *p, uint32_t size, uint32_t align) {
  return dk_pool_alloc_internal(p, size, align, 1);
}

uint32_t dkgles_img_alloc(uint32_t size, uint32_t align, uint8_t *out_pool) {
  for (int i = 0; i < g_dk.num_img_pools; i++) {
    uint32_t off = dk_pool_alloc_internal(&g_dk.img_pools[i], size, align, 0);
    if (off != UINT32_MAX) {
      if (out_pool) *out_pool = (uint8_t)i;
      return off;
    }
  }
  {
    int any_def = 0;
    for (int s = 0; s < DK_FB_COUNT; s++) {
      if (g_dk.deferred_cnt[s] > 0) { any_def = 1; break; }
    }
    if (any_def) {
      dkgles_drain_all_deferred();
      for (int i = 0; i < g_dk.num_img_pools; i++) {
        uint32_t off = dk_pool_alloc_internal(&g_dk.img_pools[i], size, align, 0);
        if (off != UINT32_MAX) {
          if (out_pool) *out_pool = (uint8_t)i;
          return off;
        }
      }
    }
  }
  if (g_dk.num_img_pools < DK_MAX_IMG_POOLS) {
    int idx = g_dk.num_img_pools;
    uint32_t min_need = size + (16u << 20);
    uint32_t req = (min_need > DK_IMG_OVERFLOW_SIZE)
                     ? align_up32(min_need, DK_MEMBLOCK_ALIGNMENT)
                     : DK_IMG_OVERFLOW_SIZE;
    int ok = dk_pool_init(&g_dk.img_pools[idx], g_dk.device, req,
                          DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!ok && req > (64u << 20) && size <= (64u << 20)) {
      req = 64u << 20;
      ok = dk_pool_init(&g_dk.img_pools[idx], g_dk.device, req,
                        DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    }
    if (ok) {
      g_dk.num_img_pools++;
      debugPrintf("[dkgles3] img_pool[%d] expanded +%u MB (total=%u MB)\n",
                  idx, (unsigned)(g_dk.img_pools[idx].total_size >> 20),
                  (unsigned)(dkgles_img_total_bytes() >> 20));
      uint32_t off = dk_pool_alloc_internal(&g_dk.img_pools[idx], size, align, 0);
      if (off != UINT32_MAX) {
        if (out_pool) *out_pool = (uint8_t)idx;
        return off;
      }
    }
  }
  debugPrintf("[dkgles3] OOM in pool_images (req=%u align=%u pools=%d total=%u MB)\n",
              size, align, g_dk.num_img_pools, (unsigned)(dkgles_img_total_bytes() >> 20));
  return UINT32_MAX;
}

void dkgles_img_free(uint8_t pool_idx, uint32_t offset) {
  if (pool_idx < g_dk.num_img_pools)
    dk_pool_free(&g_dk.img_pools[pool_idx], offset);
}

uint32_t dkgles_img_used_bytes(void) {
  uint32_t used = 0;
  for (int p = 0; p < g_dk.num_img_pools; p++) {
    DkSubPool *sp = &g_dk.img_pools[p];
    for (int i = 0; i < sp->nblocks; i++) {
      if (sp->blocks[i].used) used += sp->blocks[i].size;
    }
  }
  return used;
}

uint32_t dkgles_img_total_bytes(void) {
  uint32_t total = 0;
  for (int p = 0; p < g_dk.num_img_pools; p++) {
    total += g_dk.img_pools[p].total_size;
  }
  return total;
}

uint32_t dkgles_data_alloc(uint32_t size, uint32_t align, uint8_t *out_pool) {
  for (int i = 0; i < g_dk.num_data_pools; i++) {
    uint32_t off = dk_pool_alloc_internal(&g_dk.data_pools[i], size, align, 0);
    if (off != UINT32_MAX) {
      if (out_pool) *out_pool = (uint8_t)i;
      return off;
    }
  }
  {
    int any_def = 0;
    for (int s = 0; s < DK_FB_COUNT; s++) {
      if (g_dk.deferred_cnt[s] > 0) { any_def = 1; break; }
    }
    if (any_def) {
      dkgles_drain_all_deferred();
      for (int i = 0; i < g_dk.num_data_pools; i++) {
        uint32_t off = dk_pool_alloc_internal(&g_dk.data_pools[i], size, align, 0);
        if (off != UINT32_MAX) {
          if (out_pool) *out_pool = (uint8_t)i;
          return off;
        }
      }
    }
  }
  if (g_dk.num_data_pools < DK_MAX_DATA_POOLS) {
    int idx = g_dk.num_data_pools;
    uint32_t min_need = size + (8u << 20);
    uint32_t req = (min_need > DK_DATA_OVERFLOW_SIZE)
                     ? align_up32(min_need, DK_MEMBLOCK_ALIGNMENT)
                     : DK_DATA_OVERFLOW_SIZE;
    int ok = dk_pool_init(&g_dk.data_pools[idx], g_dk.device, req,
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!ok && req > (32u << 20) && size <= (32u << 20)) {
      req = 32u << 20;
      ok = dk_pool_init(&g_dk.data_pools[idx], g_dk.device, req,
                        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    }
    if (ok) {
      g_dk.num_data_pools++;
      debugPrintf("[dkgles3] data_pool[%d] expanded +%u MB (total=%u MB)\n",
                  idx, (unsigned)(g_dk.data_pools[idx].total_size >> 20),
                  (unsigned)(dkgles_data_total_bytes() >> 20));
      uint32_t off = dk_pool_alloc_internal(&g_dk.data_pools[idx], size, align, 0);
      if (off != UINT32_MAX) {
        if (out_pool) *out_pool = (uint8_t)idx;
        return off;
      }
    }
  }
  debugPrintf("[dkgles3] OOM in pool_data (req=%u align=%u pools=%d total=%u MB)\n",
              size, align, g_dk.num_data_pools, (unsigned)(dkgles_data_total_bytes() >> 20));
  return UINT32_MAX;
}

void dkgles_data_free(uint8_t pool_idx, uint32_t offset) {
  if (pool_idx < g_dk.num_data_pools)
    dk_pool_free(&g_dk.data_pools[pool_idx], offset);
}

uint32_t dkgles_data_used_bytes(void) {
  uint32_t used = 0;
  for (int p = 0; p < g_dk.num_data_pools; p++) {
    DkSubPool *sp = &g_dk.data_pools[p];
    for (int i = 0; i < sp->nblocks; i++) {
      if (sp->blocks[i].used) used += sp->blocks[i].size;
    }
  }
  return used;
}

uint32_t dkgles_data_total_bytes(void) {
  uint32_t total = 0;
  for (int p = 0; p < g_dk.num_data_pools; p++) {
    total += g_dk.data_pools[p].total_size;
  }
  return total;
}

static void drain_deferred_slot(int slot) {
  if (slot < 0 || slot >= DK_FB_COUNT) return;
  int cnt = g_dk.deferred_cnt[slot];
  for (int i = 0; i < cnt; i++) {
    DkDeferredFree *d = &g_dk.deferred[slot][i];
    if (d->kind == 0) dkgles_img_free(d->pool_idx, d->offset);
    else dkgles_data_free(d->pool_idx, d->offset);
  }
  g_dk.deferred_cnt[slot] = 0;
}

void dkgles_drain_all_deferred(void) {
  if (g_dk.queue) dkQueueWaitIdle(g_dk.queue);
  for (int s = 0; s < DK_FB_COUNT; s++) {
    drain_deferred_slot(s);
  }
}

void dkgles_defer_img_free(uint8_t pool_idx, uint32_t offset) {
  if (offset == UINT32_MAX) return;
  if (!g_dk.initialized) { dkgles_img_free(pool_idx, offset); return; }
  int slot = g_dk.frame_slot;
  if (g_dk.deferred_cnt[slot] >= DK_MAX_DEFERRED_FREES) {
    dkgles_drain_all_deferred();
  }
  int idx = g_dk.deferred_cnt[slot]++;
  g_dk.deferred[slot][idx].kind = 0;
  g_dk.deferred[slot][idx].pool_idx = pool_idx;
  g_dk.deferred[slot][idx].offset = offset;
}

void dkgles_defer_data_free(uint8_t pool_idx, uint32_t offset) {
  if (offset == UINT32_MAX) return;
  if (!g_dk.initialized) { dkgles_data_free(pool_idx, offset); return; }
  int slot = g_dk.frame_slot;
  if (g_dk.deferred_cnt[slot] >= DK_MAX_DEFERRED_FREES) {
    dkgles_drain_all_deferred();
  }
  int idx = g_dk.deferred_cnt[slot]++;
  g_dk.deferred[slot][idx].kind = 1;
  g_dk.deferred[slot][idx].pool_idx = pool_idx;
  g_dk.deferred[slot][idx].offset = offset;
}

void dk_pool_free(DkSubPool *p, uint32_t offset) {
  if (offset == UINT32_MAX) return;
  for (int i = 0; i < p->nblocks; i++) {
    if (p->blocks[i].offset == offset && p->blocks[i].used) {
      p->blocks[i].used = 0;
      /* Coalesce with next */
      if (i + 1 < p->nblocks && !p->blocks[i + 1].used) {
        p->blocks[i].size += p->blocks[i + 1].size;
        memmove(&p->blocks[i + 1], &p->blocks[i + 2],
                (size_t)(p->nblocks - i - 2) * sizeof(DkFreeBlock));
        p->nblocks--;
      }
      /* Coalesce with prev */
      if (i > 0 && !p->blocks[i - 1].used) {
        p->blocks[i - 1].size += p->blocks[i].size;
        memmove(&p->blocks[i], &p->blocks[i + 1],
                (size_t)(p->nblocks - i - 1) * sizeof(DkFreeBlock));
        p->nblocks--;
      }
      return;
    }
  }
}

/* ---- Descriptor updates ------------------------------------------------ */
void dkgles_update_image_desc(uint32_t idx, const DkImageView *view) {
  if (idx >= DK_MAX_IMG_DESCS || !g_dk.img_descs) return;
  DkImageDescriptor desc;
  dkImageDescriptorInitialize(&desc, view, false, false);
  if (g_dk.initialized) {
    dkgles_ensure_frame();
    DkGpuAddr dst = g_dk.data_pools[0].gpu_base + g_dk.img_desc_off +
                    (uint64_t)idx * sizeof(DkImageDescriptor);
    if (g_dk.draws_since_barrier) {
      dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
      g_dk.draws_since_barrier = 0;
    }
    dkCmdBufPushData(g_dk.cmdbuf, dst, &desc, (uint32_t)sizeof(desc));
    g_dk.xfer_dirty |= DK_XFER_DESC;
  } else {
    g_dk.img_descs[idx] = desc;
  }
  g_dk.desc_dirty = 1;
}

void dkgles_update_sampler_desc(uint32_t idx, const DkSampler *sampler) {
  if (idx >= DK_MAX_SAMP_DESCS || !g_dk.samp_descs) return;
  DkSamplerDescriptor desc;
  dkSamplerDescriptorInitialize(&desc, sampler);
  if (g_dk.initialized) {
    dkgles_ensure_frame();
    DkGpuAddr dst = g_dk.data_pools[0].gpu_base + g_dk.samp_desc_off +
                    (uint64_t)idx * sizeof(DkSamplerDescriptor);
    if (g_dk.draws_since_barrier) {
      dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Primitives, 0);
      g_dk.draws_since_barrier = 0;
    }
    dkCmdBufPushData(g_dk.cmdbuf, dst, &desc, (uint32_t)sizeof(desc));
    g_dk.xfer_dirty |= DK_XFER_DESC;
  } else {
    g_dk.samp_descs[idx] = desc;
  }
  g_dk.desc_dirty = 1;
}

uint32_t dkgles_intern_sampler(GLenum minf, GLenum magf, GLenum ws, GLenum wt,
                               GLenum cmode, GLenum cfunc, float aniso) {
  float a = (aniso >= 1.0f) ? (aniso > 16.0f ? 16.0f : aniso) : 1.0f;
  uint16_t aq = (uint16_t)(a * 16.0f + 0.5f);
  for (uint32_t i = 0; i < g_dk.samp_cache_cnt; i++) {
    const DkSamplerKey *k = &g_dk.samp_cache[i];
    if (k->valid &&
        k->min_filter == minf && k->mag_filter == magf &&
        k->wrap_s == ws && k->wrap_t == wt &&
        k->compare_mode == cmode && k->compare_func == cfunc &&
        k->max_aniso_q == aq) {
      return i;
    }
  }
  if (g_dk.samp_cache_cnt >= DK_MAX_SAMP_DESCS) {
    static int n_ov;
    if (!n_ov) { n_ov = 1; debugPrintf("[dkgles3] WARN: sampler cache full (%d)\n", DK_MAX_SAMP_DESCS); }
    return 0;
  }
  uint32_t slot = g_dk.samp_cache_cnt++;
  DkSamplerKey *k = &g_dk.samp_cache[slot];
  k->min_filter = minf;
  k->mag_filter = magf;
  k->wrap_s = ws;
  k->wrap_t = wt;
  k->compare_mode = cmode;
  k->compare_func = cfunc;
  k->max_aniso_q = aq;
  k->valid = 1;
  DkSampler ds;
  dkgles_fill_sampler(&ds, minf, magf, ws, wt, cmode, cfunc, a);
  dkgles_update_sampler_desc(slot, &ds);
  return slot;
}

void dkgles_mark_desc_dirty(void) {
  g_dk.desc_dirty = 1;
}

void dkgles_flush_xfer_barrier(void) {
  uint32_t xd = g_dk.xfer_dirty;
  if (!xd) return;
  uint32_t inv = DkInvalidateFlags_L2Cache;
  if (xd & (DK_XFER_IMAGE | DK_XFER_DESC)) inv |= DkInvalidateFlags_Image;
  if (xd & DK_XFER_DESC) inv |= DkInvalidateFlags_Descriptors;
  if (xd & DK_XFER_BUF) inv |= DkInvalidateFlags_Shader;
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, inv);
  if (xd & DK_XFER_DESC) {
    memset(g_dk.bound_vs_tex_handle, 0, sizeof(g_dk.bound_vs_tex_handle));
    memset(g_dk.bound_tex_handle, 0, sizeof(g_dk.bound_tex_handle));
    g_dk.desc_dirty = 0;
  }
  g_dk.xfer_dirty = 0;
  g_dk.draws_since_barrier = 0;
}

void dkgles_invalidate_rt(void) {
  g_dk.rt_bound = 0;
}

static void bind_desc_sets(void) {
  dkCmdBufBindImageDescriptorSet(
      g_dk.cmdbuf,
      g_dk.data_pools[0].gpu_base + g_dk.img_desc_off,
      DK_MAX_IMG_DESCS);
  dkCmdBufBindSamplerDescriptorSet(
      g_dk.cmdbuf,
      g_dk.data_pools[0].gpu_base + g_dk.samp_desc_off,
      DK_MAX_SAMP_DESCS);
}

/* ---- Init -------------------------------------------------------------- */
int dkgles_init(void) {
  if (g_dk.initialized) return 1;
  memset(&g_dk, 0, sizeof(g_dk));
  rmutexInit(&g_dk.lock);
  g_dk.lock_init = 1;
  memset(g_frame_submitted, 0, sizeof(g_frame_submitted));
  g_last_dk_err[0] = '\0';
  g_last_dk_op[0] = '\0';
  g_dk_err_crash_logged = 0;

  g_dk.fb_w = (screen_width > 0) ? screen_width : DK_FB_W;
  g_dk.fb_h = (screen_height > 0) ? screen_height : DK_FB_H;
  g_dk.swap_interval = 1;
  g_dk.unpack_align = 4;
  g_dk.pack_align = 4;
  g_dk.vp_w = g_dk.fb_w;
  g_dk.vp_h = g_dk.fb_h;
  g_dk.sc_w = g_dk.fb_w;
  g_dk.sc_h = g_dk.fb_h;
  g_dk.depth_near = 0.0f;
  g_dk.depth_far = 1.0f;
  g_dk.cull_mode = GL_BACK;
  g_dk.front_face = GL_CCW;
  g_dk.blend_src_rgb = GL_ONE;
  g_dk.blend_dst_rgb = GL_ZERO;
  g_dk.blend_src_a = GL_ONE;
  g_dk.blend_dst_a = GL_ZERO;
  g_dk.blend_eq_rgb = GL_FUNC_ADD;
  g_dk.blend_eq_a = GL_FUNC_ADD;
  g_dk.color_mask[0] = g_dk.color_mask[1] = g_dk.color_mask[2] = g_dk.color_mask[3] = GL_TRUE;
  g_dk.depth_write = 1;
  g_dk.depth_func = GL_LESS;
  g_dk.st_func_f = g_dk.st_func_b = GL_ALWAYS;
  g_dk.st_mask_f = g_dk.st_mask_b = 0xFFFFFFFFu;
  g_dk.st_wmask_f = g_dk.st_wmask_b = 0xFFFFFFFFu;
  g_dk.st_sfail_f = g_dk.st_dfail_f = g_dk.st_dpass_f = GL_KEEP;
  g_dk.st_sfail_b = g_dk.st_dfail_b = g_dk.st_dpass_b = GL_KEEP;
  g_dk.clear_depth = 1.0f;
  for (int i = 0; i < DK_MAX_ATTRIBS; i++) {
    g_dk.default_attribs[i][3] = 1.0f;
  }

  /* Create DkDevice with OpenGL ES NDC & origin conventions */
  DkDeviceMaker dm;
  dkDeviceMakerDefaults(&dm);
  dm.cbDebug = dk_debug_cb;
  dm.flags = DkDeviceFlags_DepthMinusOneToOne | DkDeviceFlags_OriginLowerLeft;
  g_dk.device = dkDeviceCreate(&dm);
  if (!g_dk.device) {
    fatal_error("deko3d init failed at dkDeviceCreate\nLast dk error: %s",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }

  DkQueueMaker qm;
  dkQueueMakerDefaults(&qm, g_dk.device);
  qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute | DkQueueFlags_MediumPrio | DkQueueFlags_DisableZcull;
  qm.commandMemorySize = 1024 * 1024;
  qm.flushThreshold = 128 * 1024;
  qm.perWarpScratchMemorySize = 65536;
  g_dk.queue = dkQueueCreate(&qm);
  if (!g_dk.queue) {
    fatal_error("deko3d init failed at dkQueueCreate\nLast dk error: %s",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }

  if (!dk_pool_init(&g_dk.pool_code, g_dk.device, DK_CODE_POOL_SIZE,
                    DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
    fatal_error("deko3d init failed at pool_code (%u MB)\nLast dk error: %s",
                (unsigned)(DK_CODE_POOL_SIZE >> 20),
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }

  {
    const uint32_t img_tries[] = {
      DK_IMAGE_POOL_SIZE,
      256u * 1024 * 1024,
      192u * 1024 * 1024,
      128u * 1024 * 1024,
    };
    int img_ok = 0;
    for (unsigned i = 0; i < sizeof(img_tries) / sizeof(*img_tries); i++) {
      if (dk_pool_init(&g_dk.img_pools[0], g_dk.device, img_tries[i],
                       DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)) {
        g_dk.num_img_pools = 1;
        img_ok = 1;
        if (i > 0)
          debugPrintf("[dkgles3] pool_images fallback: %u MB\n", (unsigned)(img_tries[i] >> 20));
        break;
      }
    }
    if (!img_ok) {
      fatal_error("deko3d init failed at pool_images (tried 384/256/192/128 MB)\nLast dk error: %s",
                  g_last_dk_err[0] ? g_last_dk_err : "(none)");
    }
  }

  {
    const uint32_t data_tries[] = {
      DK_DATA_POOL_SIZE,
      96u * 1024 * 1024,
      64u * 1024 * 1024,
    };
    int data_ok = 0;
    for (unsigned i = 0; i < sizeof(data_tries) / sizeof(*data_tries); i++) {
      if (dk_pool_init(&g_dk.data_pools[0], g_dk.device, data_tries[i],
                       DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        g_dk.num_data_pools = 1;
        data_ok = 1;
        if (i > 0)
          debugPrintf("[dkgles3] pool_data fallback: %u MB\n", (unsigned)(data_tries[i] >> 20));
        break;
      }
    }
    if (!data_ok) {
      fatal_error("deko3d init failed at pool_data (tried 128/96/64 MB)\nLast dk error: %s",
                  g_last_dk_err[0] ? g_last_dk_err : "(none)");
    }
  }

  /* Allocate per-frame command memory & staging rings */
  for (int i = 0; i < DK_FB_COUNT; i++) {
    DkMemBlockMaker cm, sm;
    dkMemBlockMakerDefaults(&cm, g_dk.device, DK_CMDMEM_SIZE);
    cm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    g_dk.cmdmem[i] = dkMemBlockCreate(&cm);

    dkMemBlockMakerDefaults(&sm, g_dk.device, DK_STAGING_SIZE);
    sm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached;
    g_dk.staging_mem[i] = dkMemBlockCreate(&sm);
    if (!g_dk.cmdmem[i] || !g_dk.staging_mem[i]) {
      fatal_error("deko3d init failed at cmdmem/staging_mem slot %d\nLast dk error: %s",
                  i, g_last_dk_err[0] ? g_last_dk_err : "(none)");
    }
    g_dk.staging_cpu[i] = dkMemBlockGetCpuAddr(g_dk.staging_mem[i]);
    g_dk.staging_gpu[i] = dkMemBlockGetGpuAddr(g_dk.staging_mem[i]);
  }

  DkCmdBufMaker cbm;
  dkCmdBufMakerDefaults(&cbm, g_dk.device);
  cbm.cbAddMem = dk_cmdbuf_add_mem_cb;
  g_dk.cmdbuf = dkCmdBufCreate(&cbm);
  if (!g_dk.cmdbuf) {
    fatal_error("deko3d init failed at dkCmdBufCreate\nLast dk error: %s",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }

  /* Allocate image & sampler descriptor sets */
  uint32_t img_desc_bytes = DK_MAX_IMG_DESCS * sizeof(DkImageDescriptor);
  uint32_t samp_desc_bytes = DK_MAX_SAMP_DESCS * sizeof(DkSamplerDescriptor);
  g_dk.img_desc_off = dk_pool_alloc(&g_dk.data_pools[0], img_desc_bytes, 256);
  g_dk.samp_desc_off = dk_pool_alloc(&g_dk.data_pools[0], samp_desc_bytes, 256);
  g_dk.img_descs = (DkImageDescriptor *)((uint8_t *)g_dk.data_pools[0].cpu_base + g_dk.img_desc_off);
  g_dk.samp_descs = (DkSamplerDescriptor *)((uint8_t *)g_dk.data_pools[0].cpu_base + g_dk.samp_desc_off);
  memset(g_dk.img_descs, 0, img_desc_bytes);
  memset(g_dk.samp_descs, 0, samp_desc_bytes);
  g_dk.next_img_desc = 1;
  g_dk.next_samp_desc = 1;

  /* Slot 0 default sampler (linear clamp) */
  {
    DkSampler s0;
    dkSamplerDefaults(&s0);
    s0.minFilter = DkFilter_Linear;
    s0.magFilter = DkFilter_Linear;
    s0.wrapMode[0] = DkWrapMode_ClampToEdge;
    s0.wrapMode[1] = DkWrapMode_ClampToEdge;
    s0.wrapMode[2] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(&g_dk.samp_descs[0], &s0);
    g_dk.samp_cache[0].min_filter = GL_LINEAR;
    g_dk.samp_cache[0].mag_filter = GL_LINEAR;
    g_dk.samp_cache[0].wrap_s = GL_CLAMP_TO_EDGE;
    g_dk.samp_cache[0].wrap_t = GL_CLAMP_TO_EDGE;
    g_dk.samp_cache[0].compare_mode = 0;
    g_dk.samp_cache[0].compare_func = GL_LEQUAL;
    g_dk.samp_cache[0].max_aniso_q = 16;
    g_dk.samp_cache[0].valid = 1;
    g_dk.samp_cache_cnt = 1;
  }

  /* Create 2-slot Swapchain images + Z24S8 depth buffer */
  DkImageLayoutMaker ilm;
  dkImageLayoutMakerDefaults(&ilm, g_dk.device);
  ilm.type = DkImageType_2D;
  ilm.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine;
  ilm.format = DkImageFormat_RGBA8_Unorm;
  ilm.dimensions[0] = (uint32_t)g_dk.fb_w;
  ilm.dimensions[1] = (uint32_t)g_dk.fb_h;
  ilm.dimensions[2] = 1;

  DkImageLayout fb_layout;
  dkImageLayoutInitialize(&fb_layout, &ilm);
  uint32_t fb_sz = (uint32_t)dkImageLayoutGetSize(&fb_layout);
  uint32_t fb_al = dkImageLayoutGetAlignment(&fb_layout);

  const DkImage *sc_ptrs[DK_FB_COUNT];
  for (int i = 0; i < DK_FB_COUNT; i++) {
    g_dk.sc_mem_off[i] = dk_pool_alloc(&g_dk.img_pools[0], fb_sz, fb_al);
    if (g_dk.sc_mem_off[i] == UINT32_MAX) {
      fatal_error("deko3d init failed at sc_images slot %d\nLast dk error: %s",
                  i, g_last_dk_err[0] ? g_last_dk_err : "(none)");
    }
    dkImageInitialize(&g_dk.sc_images[i], &fb_layout, g_dk.img_pools[0].mem, g_dk.sc_mem_off[i]);
    dkImageViewDefaults(&g_dk.sc_views[i], &g_dk.sc_images[i]);
    sc_ptrs[i] = &g_dk.sc_images[i];
  }

  DkImageLayoutMaker dlm;
  dkImageLayoutMakerDefaults(&dlm, g_dk.device);
  dlm.type = DkImageType_2D;
  dlm.flags = DkImageFlags_UsageRender;
  dlm.format = DkImageFormat_Z24S8;
  dlm.dimensions[0] = (uint32_t)g_dk.fb_w;
  dlm.dimensions[1] = (uint32_t)g_dk.fb_h;
  dlm.dimensions[2] = 1;
  DkImageLayout d_layout;
  dkImageLayoutInitialize(&d_layout, &dlm);
  g_dk.sc_depth_off = dk_pool_alloc(&g_dk.img_pools[0],
                                    (uint32_t)dkImageLayoutGetSize(&d_layout),
                                    dkImageLayoutGetAlignment(&d_layout));
  dkImageInitialize(&g_dk.sc_depth, &d_layout, g_dk.img_pools[0].mem, g_dk.sc_depth_off);
  dkImageViewDefaults(&g_dk.sc_depth_view, &g_dk.sc_depth);

  /* Create 1x1 RGBA8 white fallback texture at image descriptor slot 0, and
   * clear both swapchain buffers + depth buffer so uninitialized VRAM never shows. */
  {
    DkImageLayoutMaker wlm;
    dkImageLayoutMakerDefaults(&wlm, g_dk.device);
    wlm.type = DkImageType_2D;
    wlm.flags = DkImageFlags_Usage2DEngine;
    wlm.format = DkImageFormat_RGBA8_Unorm;
    wlm.dimensions[0] = 1;
    wlm.dimensions[1] = 1;
    wlm.dimensions[2] = 1;
    DkImageLayout w_layout;
    dkImageLayoutInitialize(&w_layout, &wlm);
    g_dk.fallback_tex_off = dk_pool_alloc(&g_dk.img_pools[0],
                                          (uint32_t)dkImageLayoutGetSize(&w_layout),
                                          dkImageLayoutGetAlignment(&w_layout));
    dkImageInitialize(&g_dk.fallback_tex, &w_layout, g_dk.img_pools[0].mem, g_dk.fallback_tex_off);
    dkImageViewDefaults(&g_dk.fallback_tex_view, &g_dk.fallback_tex);
    dkImageDescriptorInitialize(&g_dk.img_descs[0], &g_dk.fallback_tex_view, false, false);

    uint32_t wpx_off = dk_pool_alloc(&g_dk.data_pools[0], 256, 256);
    uint32_t *wpx = (uint32_t *)((uint8_t *)g_dk.data_pools[0].cpu_base + wpx_off);
    *wpx = 0xFFFFFFFFu;

    dkCmdBufClear(g_dk.cmdbuf);
    dkCmdBufAddMemory(g_dk.cmdbuf, g_dk.cmdmem[0], 0, DK_CMDMEM_SIZE - 256);
    DkCopyBuf wcb = { g_dk.data_pools[0].gpu_base + wpx_off, 0, 0 };
    DkImageRect wrc = { 0, 0, 0, 1, 1, 1 };
    dkCmdBufCopyBufferToImage(g_dk.cmdbuf, &wcb, &g_dk.fallback_tex_view, &wrc, 0);
    for (int i = 0; i < DK_FB_COUNT; i++) {
      const DkImageView *cv = &g_dk.sc_views[i];
      DkScissor full = { 0, 0, (uint32_t)g_dk.fb_w, (uint32_t)g_dk.fb_h };
      dkCmdBufBindRenderTargets(g_dk.cmdbuf, &cv, 1, &g_dk.sc_depth_view);
      dkCmdBufSetScissors(g_dk.cmdbuf, 0, &full, 1);
      dkCmdBufClearColorFloat(g_dk.cmdbuf, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
      dkCmdBufClearDepthStencil(g_dk.cmdbuf, true, 1.0f, 0xFF, 0);
    }
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    DkCmdList init_list = dkCmdBufFinishList(g_dk.cmdbuf);
    dkQueueSubmitCommands(g_dk.queue, init_list);
    dkQueueFlush(g_dk.queue);
    dkQueueWaitIdle(g_dk.queue);
    dk_pool_free(&g_dk.data_pools[0], wpx_off);
  }

  NWindow *nw = nwindowGetDefault();
  nwindowReleaseBuffers(nw);
  nwindowSetDimensions(nw, (u32)g_dk.fb_w, (u32)g_dk.fb_h);
  nwindowSetCrop(nw, 0, 0, (u32)g_dk.fb_w, (u32)g_dk.fb_h);
  /* The device renders from a lower-left origin, while VI expects top-left. */
  nwindowSetTransform(nw, NATIVE_WINDOW_TRANSFORM_FLIP_V);
  nwindowSetSwapInterval(nw, 1);

  DkSwapchainMaker scm;
  dkSwapchainMakerDefaults(&scm, g_dk.device, nw, sc_ptrs, DK_FB_COUNT);
  g_dk.swapchain = dkSwapchainCreate(&scm);
  if (!g_dk.swapchain) {
    fatal_error("deko3d init failed at dkSwapchainCreate\nLast dk error: %s",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }
  dkSwapchainSetCrop(g_dk.swapchain, 0, 0, g_dk.fb_w, g_dk.fb_h);
  dkSwapchainSetSwapInterval(g_dk.swapchain, (uint32_t)g_dk.swap_interval);

  g_dk.initialized = 1;

  mb_lsfg_configure(g_dk.device, g_dk.fb_w, g_dk.fb_h,
                    g_dk.sc_images, g_dk.sc_views, DK_FB_COUNT);

  /* Load offline uam.exe .dksh shader pack */
  dkgles_load_shader_pack();

  debugPrintf("[dkgles3] NATIVE DEKO3D READY: %dx%d swapchain=%d images=%uMB data=%uMB code=%uMB shaders=%d\n",
              g_dk.fb_w, g_dk.fb_h, DK_FB_COUNT,
              (unsigned)(g_dk.img_pools[0].total_size >> 20),
              (unsigned)(g_dk.data_pools[0].total_size >> 20),
              (unsigned)(g_dk.pool_code.total_size >> 20),
              g_dk.num_pack);
  debug_log_commit();
  return 1;
}

static void dk_check_queue_error(const char *where) {
  if (g_dk.queue && dkQueueIsInErrorState(g_dk.queue)) {
    fatal_error("deko3d GPU queue error at %s (frame=%lu draws=%lu)\nLast op: %s\nLast dk error: %s",
                where, (unsigned long)g_dk.frame_count, (unsigned long)g_dk.draw_count,
                g_last_dk_op[0] ? g_last_dk_op : "(none)",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }
}

void dkgles_ensure_frame(void) {
  if (!g_dk.initialized) dkgles_init();
  if (g_dk.frame_active) return;

  int slot = g_dk.frame_slot;
  if (g_frame_submitted[slot]) {
    uint64_t w0 = armGetSystemTick();
    DkResult wr = dkFenceWait(&g_dk.frame_fences[slot], 10000000000LL);
    g_dk.perf_gpu_wait_ticks += armGetSystemTick() - w0;
    dk_check_queue_error("ensure_frame/fence_wait");
    if (wr != DkResult_Success) {
      fatal_error("deko3d GPU timeout at ensure_frame (rc=%d) frame=%lu draws=%lu\nLast op: %s\nLast err: %s",
                  (int)wr, (unsigned long)g_dk.frame_count, (unsigned long)g_dk.draw_count,
                  g_last_dk_op[0] ? g_last_dk_op : "(none)",
                  g_last_dk_err[0] ? g_last_dk_err : "(none)");
    }
  }
  drain_deferred_slot(slot);
  dkCmdBufClear(g_dk.cmdbuf);
  dkCmdBufAddMemory(g_dk.cmdbuf, g_dk.cmdmem[slot], 0, DK_CMDMEM_SIZE - 256);
  g_dk.staging_head = 0;
  g_dk.flush_gen++;
  g_dk.frame_active = 1;
  g_dk.rt_bound = 0;
  g_dk.desc_dirty = 0;
  g_dk.code_dirty = 0;
  g_dk.xfer_dirty = 0;
  g_dk.draws_since_barrier = 0;
  g_dk.state_dirty = DK_DIRTY_ALL;
  g_dk.bound_program = 0;
  memset(g_dk.bound_vs_ubos, 0, sizeof(g_dk.bound_vs_ubos));
  memset(g_dk.bound_vs_ubo_sz, 0, sizeof(g_dk.bound_vs_ubo_sz));
  memset(g_dk.bound_fs_ubos, 0, sizeof(g_dk.bound_fs_ubos));
  memset(g_dk.bound_fs_ubo_sz, 0, sizeof(g_dk.bound_fs_ubo_sz));
  g_dk.last_vtx_nbind = -1;
  memset(g_dk.bound_vs_tex_handle, 0, sizeof(g_dk.bound_vs_tex_handle));
  memset(g_dk.bound_tex_handle, 0, sizeof(g_dk.bound_tex_handle));

  if (!g_dk.sc_acquired) {
    g_dk.lsfg_rt_view = (const DkImageView *)mb_lsfg_begin_frame(
        g_dk.queue, g_dk.swapchain, (uint32_t)g_dk.swap_interval);
    if (!g_dk.lsfg_rt_view) {
      dk_check_queue_error("ensure_frame/pre_acquire");
      g_dk.sc_slot = dkQueueAcquireImage(g_dk.queue, g_dk.swapchain);
    }
    g_dk.sc_acquired = 1;
  }
  bind_desc_sets();
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full,
                  DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                  DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors |
                  DkInvalidateFlags_Zcull);
}

void dkgles_flush_midframe(void) {
  if (!g_dk.frame_active) return;
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, 0);
  DkCmdList list = dkCmdBufFinishList(g_dk.cmdbuf);
  dk_check_queue_error("flush_midframe/pre_submit");
  __asm__ volatile("dsb sy" ::: "memory");
  dkQueueSubmitCommands(g_dk.queue, list);
  DkFence f;
  dkQueueSignalFence(g_dk.queue, &f, true);
  dkQueueFlush(g_dk.queue);
  uint64_t w0 = armGetSystemTick();
  DkResult wr = dkFenceWait(&f, 10000000000LL);
  g_dk.perf_gpu_wait_ticks += armGetSystemTick() - w0;
  g_dk.perf_midflush++;
  dk_check_queue_error("flush_midframe/post_wait");
  if (wr != DkResult_Success) {
    fatal_error("deko3d GPU timeout at flush_midframe (rc=%d) frame=%lu draws=%lu\nLast op: %s\nLast err: %s",
                (int)wr, (unsigned long)g_dk.frame_count, (unsigned long)g_dk.draw_count,
                g_last_dk_op[0] ? g_last_dk_op : "(none)",
                g_last_dk_err[0] ? g_last_dk_err : "(none)");
  }

  int slot = g_dk.frame_slot;
  dkCmdBufClear(g_dk.cmdbuf);
  dkCmdBufAddMemory(g_dk.cmdbuf, g_dk.cmdmem[slot], 0, DK_CMDMEM_SIZE - 256);
  g_dk.staging_head = 0;
  g_dk.flush_gen++;
  g_dk.rt_bound = 0;
  g_dk.desc_dirty = 0;
  g_dk.code_dirty = 0;
  g_dk.xfer_dirty = 0;
  g_dk.draws_since_barrier = 0;
  g_dk.state_dirty = DK_DIRTY_ALL;
  g_dk.bound_program = 0;
  memset(g_dk.bound_vs_ubos, 0, sizeof(g_dk.bound_vs_ubos));
  memset(g_dk.bound_vs_ubo_sz, 0, sizeof(g_dk.bound_vs_ubo_sz));
  memset(g_dk.bound_fs_ubos, 0, sizeof(g_dk.bound_fs_ubos));
  memset(g_dk.bound_fs_ubo_sz, 0, sizeof(g_dk.bound_fs_ubo_sz));
  g_dk.last_vtx_nbind = -1;
  memset(g_dk.bound_vs_tex_handle, 0, sizeof(g_dk.bound_vs_tex_handle));
  memset(g_dk.bound_tex_handle, 0, sizeof(g_dk.bound_tex_handle));
  bind_desc_sets();
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full,
                  DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader |
                  DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors |
                  DkInvalidateFlags_Zcull);
}

DkStageAlloc dkgles_staging_alloc(uint32_t size, uint32_t align) {
  DkStageAlloc out = { NULL, 0, 0 };
  if (!g_dk.initialized) dkgles_init();
  dkgles_ensure_frame();
  if (align == 0) align = 256;
  uint32_t off = align_up32(g_dk.staging_head, align);
  if (off + size > DK_STAGING_SIZE) {
    dkgles_flush_midframe();
    off = 0;
    if (size > DK_STAGING_SIZE) {
      debugPrintf("[dkgles3] WARNING: staging req %u > ring %u\n", size, DK_STAGING_SIZE);
      return out;
    }
  }
  int slot = g_dk.frame_slot;
  out.offset = off;
  out.cpu = (uint8_t *)g_dk.staging_cpu[slot] + off;
  out.gpu = g_dk.staging_gpu[slot] + off;
  g_dk.staging_head = off + size;
  return out;
}

EGLBoolean dk_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
  (void)dpy; (void)surface;
  if (!g_dk.initialized) return EGL_FALSE;
  if (g_dk.lock_init) rmutexLock(&g_dk.lock);
  uint64_t sw0 = armGetSystemTick();
  if (!g_dk.frame_active) dkgles_ensure_frame();

  int slot = g_dk.frame_slot;
  if (g_dk.lsfg_rt_view) {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
    DkCmdList list = dkCmdBufFinishList(g_dk.cmdbuf);
    dk_check_queue_error("swap/pre_submit_lsfg");
    __asm__ volatile("dsb sy" ::: "memory");
    dkQueueSubmitCommands(g_dk.queue, list);
    mb_lsfg_submit_and_present(g_dk.queue, &g_dk.frame_fences[slot]);
    g_frame_submitted[slot] = 1;
    g_dk.lsfg_rt_view = NULL;
  } else {
    dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Full, 0);
    DkCmdList list = dkCmdBufFinishList(g_dk.cmdbuf);
    dk_check_queue_error("swap/pre_submit");
    __asm__ volatile("dsb sy" ::: "memory");
    dkQueueSubmitCommands(g_dk.queue, list);
    dkQueueSignalFence(g_dk.queue, &g_dk.frame_fences[slot], true);
    g_frame_submitted[slot] = 1;
    if (g_dk.frame_count < 2) {
      dkQueueFlush(g_dk.queue);
      DkResult wr = dkFenceWait(&g_dk.frame_fences[slot], 5000000000LL);
      dk_check_queue_error("swap/boot_fence");
      if (wr != DkResult_Success) {
        fatal_error("deko3d GPU timeout (rc=%d) frame=%lu draws=%lu staging=%uKB\nLast op: %s\nLast err: %s",
                    (int)wr, (unsigned long)g_dk.frame_count, (unsigned long)g_dk.draw_count,
                    g_dk.staging_head >> 10,
                    g_last_dk_op[0] ? g_last_dk_op : "(none)",
                    g_last_dk_err[0] ? g_last_dk_err : "(none)");
      }
    }
    dkQueuePresentImage(g_dk.queue, g_dk.swapchain, g_dk.sc_slot);
    dkQueueFlush(g_dk.queue);
  }

  if (g_dk.num_extra_cmdmem > 0) {
    dkQueueWaitIdle(g_dk.queue);
    for (int i = 0; i < g_dk.num_extra_cmdmem; i++) {
      if (g_dk.extra_cmdmem[i]) dkMemBlockDestroy(g_dk.extra_cmdmem[i]);
      g_dk.extra_cmdmem[i] = NULL;
    }
    g_dk.num_extra_cmdmem = 0;
  }

  if (g_dk.frame_count < 8 || g_dk.frame_count == 120 || g_dk.frame_count == 180 ||
      (g_dk.frame_count > 0 && g_dk.frame_count % 300 == 0)) {
    uint32_t fbos_used = 0;
    for (uint32_t fi = 1; fi < DK_MAX_FBOS; fi++) {
      if (g_dk.fbos[fi].used) fbos_used++;
    }
    debugPrintf("[dkgles3] present #%lu draws=%lu staging_peak=%uKB miss_sh=%lu img=%u/%uMB pools=%d data=%u/%uMB comp=%u raw=%u fbo=%u/%d\n",
                (unsigned long)g_dk.frame_count, (unsigned long)g_dk.draw_count,
                g_dk.staging_head >> 10, (unsigned long)g_dk.miss_shader_count,
                (unsigned)(dkgles_img_used_bytes() >> 20),
                (unsigned)(dkgles_img_total_bytes() >> 20),
                g_dk.num_img_pools,
                (unsigned)(dkgles_data_used_bytes() >> 20),
                (unsigned)(dkgles_data_total_bytes() >> 20),
                g_dk.tex_alloc_comp, g_dk.tex_alloc_raw,
                fbos_used, DK_MAX_FBOS);
    if (g_dk.frame_count < 8) debug_log_commit();
  }
  g_dk.frame_slot = (slot + 1) % DK_FB_COUNT;
  g_dk.frame_active = 0;
  g_dk.sc_acquired = 0;
  g_dk.rt_bound = 0;
  g_dk.frame_count++;
  g_dk.perf_frames++;
  g_dk.perf_swap_ticks += armGetSystemTick() - sw0;
  if (g_dk.lock_init) rmutexUnlock(&g_dk.lock);
  return EGL_TRUE;
}

void dkgles_perf_log_and_reset(double fps, double render_ms) {
  if (g_dk.lock_init) rmutexLock(&g_dk.lock);
  double nf = (g_dk.perf_frames > 0) ? (double)g_dk.perf_frames : 1.0;
  double draw_ms = (double)armTicksToNs(g_dk.perf_draw_ticks) / 1e6 / nf;
  double prep_ms = (double)armTicksToNs(g_dk.perf_prep_ticks) / 1e6 / nf;
  double buf_ms  = (double)armTicksToNs(g_dk.perf_buf_ticks)  / 1e6 / nf;
  double tex_ms  = (double)armTicksToNs(g_dk.perf_tex_ticks)  / 1e6 / nf;
  double swap_ms = (double)armTicksToNs(g_dk.perf_swap_ticks) / 1e6 / nf;
  double wait_ms = (double)armTicksToNs(g_dk.perf_gpu_wait_ticks) / 1e6 / nf;
  double uni_ms  = (double)armTicksToNs(g_dk.perf_uni_ticks)  / 1e6 / nf;
  debugPrintf("[perf] fps=%.1f render=%.2fms | draw=%.2fms prep=%.2fms buf=%.2fms tex=%.2fms uni=%.2fms swap=%.2fms gpuWait=%.2fms | draws=%.0f tris=%.0f fbo=%.0f sh=%.0f ubo=%.0f texB=%.0f dyn=%.0fKB mid=%lu | img=%u/%uMB data=%u/%uMB\n",
              fps, render_ms, draw_ms, prep_ms, buf_ms, tex_ms, uni_ms, swap_ms, wait_ms,
              (double)g_dk.perf_draws / nf,
              (double)g_dk.perf_tris / nf,
              (double)g_dk.perf_fbo_sw / nf,
              (double)g_dk.perf_sh_sw / nf,
              (double)g_dk.perf_ubo_up / nf,
              (double)g_dk.perf_tex_b / nf,
              (double)g_dk.perf_dyn_bytes / 1024.0 / nf,
              (unsigned long)g_dk.perf_midflush,
              (unsigned)(dkgles_img_used_bytes() >> 20),
              (unsigned)(dkgles_img_total_bytes() >> 20),
              (unsigned)(dkgles_data_used_bytes() >> 20),
              (unsigned)(dkgles_data_total_bytes() >> 20));
  g_dk.perf_frames = 0;
  g_dk.perf_draws = 0;
  g_dk.perf_tris = 0;
  g_dk.perf_fbo_sw = 0;
  g_dk.perf_sh_sw = 0;
  g_dk.perf_ubo_up = 0;
  g_dk.perf_tex_b = 0;
  g_dk.perf_dyn_bytes = 0;
  g_dk.perf_midflush = 0;
  g_dk.perf_draw_ticks = 0;
  g_dk.perf_prep_ticks = 0;
  g_dk.perf_buf_ticks = 0;
  g_dk.perf_tex_ticks = 0;
  g_dk.perf_swap_ticks = 0;
  g_dk.perf_gpu_wait_ticks = 0;
  g_dk.perf_uni_ticks = 0;
  if (g_dk.lock_init) rmutexUnlock(&g_dk.lock);
}

/* ---- Native Deko3D FPS overlay (replaces GLES glScissor+glClear) -------- */
void dkgles_draw_overlay_begin(int fb_w, int fb_h) {
  (void)fb_w; (void)fb_h;
  if (!g_dk.initialized) return;
  dkgles_ensure_frame();
  g_dk.in_overlay = 1;
  const DkImageView *cv = g_dk.lsfg_rt_view ? g_dk.lsfg_rt_view : &g_dk.sc_views[g_dk.sc_slot];
  dkCmdBufBarrier(g_dk.cmdbuf, DkBarrier_Fragments, 0);
  dkCmdBufBindRenderTargets(g_dk.cmdbuf, &cv, 1, &g_dk.sc_depth_view);
  DkColorWriteState cws;
  dkColorWriteStateDefaults(&cws);
  dkCmdBufBindColorWriteState(g_dk.cmdbuf, &cws);
}

void dkgles_draw_overlay_rect(int fb_w, int fb_h, int x, int y, int w, int h,
                              float r, float g, float b) {
  if (!g_dk.in_overlay || w <= 0 || h <= 0) return;
  if (x >= fb_w || y >= fb_h) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > fb_w) w = fb_w - x;
  if (y + h > fb_h) h = fb_h - y;
  if (w <= 0 || h <= 0) return;
  /* Device origin is lower-left */
  DkScissor sc = { (uint32_t)x, (uint32_t)(fb_h - y - h), (uint32_t)w, (uint32_t)h };
  dkCmdBufSetScissors(g_dk.cmdbuf, 0, &sc, 1);
  dkCmdBufClearColorFloat(g_dk.cmdbuf, 0, DkColorMask_RGBA, r, g, b, 1.0f);
}

void dkgles_draw_overlay_end(void) {
  g_dk.in_overlay = 0;
  g_dk.rt_bound = 0;
  g_dk.state_dirty = DK_DIRTY_ALL;
}

void dkgles_shutdown(void) {
  if (!g_dk.initialized) return;
  if (g_dk.lock_init) rmutexLock(&g_dk.lock);
  dkQueueWaitIdle(g_dk.queue);
  mb_lsfg_shutdown();
  g_dk.lsfg_rt_view = NULL;
  for (int s = 0; s < DK_FB_COUNT; s++) {
    drain_deferred_slot(s);
  }
  dkSwapchainDestroy(g_dk.swapchain);
  dkCmdBufDestroy(g_dk.cmdbuf);
  for (int i = 0; i < g_dk.num_extra_cmdmem; i++) {
    if (g_dk.extra_cmdmem[i]) dkMemBlockDestroy(g_dk.extra_cmdmem[i]);
    g_dk.extra_cmdmem[i] = NULL;
  }
  g_dk.num_extra_cmdmem = 0;
  for (int i = 0; i < DK_FB_COUNT; i++) {
    dkMemBlockDestroy(g_dk.cmdmem[i]);
    dkMemBlockDestroy(g_dk.staging_mem[i]);
  }
  for (int i = 0; i < g_dk.num_data_pools; i++) {
    if (g_dk.data_pools[i].mem) dkMemBlockDestroy(g_dk.data_pools[i].mem);
  }
  g_dk.num_data_pools = 0;
  for (int i = 0; i < g_dk.num_img_pools; i++) {
    if (g_dk.img_pools[i].mem) dkMemBlockDestroy(g_dk.img_pools[i].mem);
  }
  g_dk.num_img_pools = 0;
  dkMemBlockDestroy(g_dk.pool_code.mem);
  for (int i = 0; i < DK_MAX_PROGRAMS; i++) {
    free(g_dk.programs[i].vs_ubo);
    free(g_dk.programs[i].fs_ubo);
    free(g_dk.programs[i].prog_ubo_members);
    g_dk.programs[i].vs_ubo = NULL;
    g_dk.programs[i].fs_ubo = NULL;
    g_dk.programs[i].prog_ubo_members = NULL;
    g_dk.programs[i].num_prog_ubo_members = 0;
    g_dk.programs[i].vs_ubo_cap = 0;
    g_dk.programs[i].fs_ubo_cap = 0;
  }
  if (g_dk.pack_entries) {
    for (int i = 0; i < g_dk.num_pack; i++) {
      free(g_dk.pack_entries[i].ubo_members);
      g_dk.pack_entries[i].ubo_members = NULL;
    }
  }
  free(g_dk.pack_entries);
  g_dk.pack_entries = NULL;
  if (g_dk.pack_fp) {
    fclose_fake((FILE *)g_dk.pack_fp);
    g_dk.pack_fp = NULL;
  }
  free(g_dk.pack_ht);
  g_dk.pack_ht = NULL;
  g_dk.pack_cap = 0;
  g_dk.num_pack = 0;
  g_dk.pack_ht_mask = 0;
  dkQueueDestroy(g_dk.queue);
  dkDeviceDestroy(g_dk.device);
  g_dk.initialized = 0;
  if (g_dk.lock_init) rmutexUnlock(&g_dk.lock);
}
