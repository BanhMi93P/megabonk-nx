/* mb_etc2_fast.c -- 3-core fast wrapper for Mesa's _mesa_unpack_etc2_format.
 *
 * Switch hardware profile (HW Test #5 stall.log) showed 9/12 stalls during the
 * 83-second boot inside single-threaded _mesa_unpack_etc2_format:
 *   _mesa_unpack_etc2_format <- st_UnmapTextureImage <- _mesa_CompressedTexSubImage2D
 *
 * This wrapper:
 *   1. Uses a fast per-block decoder for the 4 hot ETC2/EAC formats (0x12a, 0x12b,
 *      0x12e, 0x12f) that decodes each 4x4 block in one pass (instead of Mesa's
 *      per-texel re-parsing).
 *   2. Self-checks bit-exactness against __real__mesa_unpack_etc2_format on the
 *      first 4 calls per format. Any mismatch disables the fast path for that
 *      format and falls back to 3-core parallel __real__mesa_unpack_etc2_format.
 *   3. Splits large textures across 3 cores (caller on core 0 + 2 persistent libnx
 *      workers on cores 1 and 2) using libnx Semaphores (zero spin).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MESA_ETC2_RGB8                  0x12au
#define MESA_ETC2_SRGB8                 0x12bu
#define MESA_ETC2_RGB8_PT_ALPHA1        0x12cu
#define MESA_ETC2_SRGB8_PT_ALPHA1       0x12du
#define MESA_ETC2_RGBA8_EAC             0x12eu
#define MESA_ETC2_SRGB8_ALPHA8_EAC      0x12fu

extern void __real__mesa_unpack_etc2_format(uint8_t *dst_row,
                                            unsigned dst_stride,
                                            const uint8_t *src_row,
                                            unsigned src_stride,
                                            unsigned src_width,
                                            unsigned src_height,
                                            unsigned format,
                                            bool bgra);

static inline uint8_t clamp_u8(int v) {
  if ((unsigned)v <= 255u) return (uint8_t)v;
  return (v < 0) ? 0u : 255u;
}

static inline uint8_t ext4to8(int v) {
  return (uint8_t)((v << 4) | v);
}

static inline uint8_t ext5to8(int v) {
  return (uint8_t)((v << 3) | (v >> 2));
}

static inline uint8_t ext6to8(int v) {
  return (uint8_t)((v << 2) | (v >> 4));
}

static inline uint8_t ext7to8(int v) {
  return (uint8_t)((v << 1) | (v >> 6));
}

/* ES 3.0 Table C.2 modifier table indexed by [table][((msb<<1)|lsb)] */
static const int16_t k_etc_mod[8][4] = {
  {  2,   8,  -2,   -8 },
  {  5,  17,  -5,  -17 },
  {  9,  29,  -9,  -29 },
  { 13,  42, -13,  -42 },
  { 18,  60, -18,  -60 },
  { 24,  80, -24,  -80 },
  { 33, 106, -33, -106 },
  { 47, 183, -47, -183 },
};

/* ES 3.0 Table C.6 T/H-mode distance table */
static const uint8_t k_etc_dist[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };

/* ES 3.0 Table C.8 EAC modifier table */
static const int8_t k_eac_mod[16][8] = {
  { -3, -6,  -9, -15, 2, 5, 8, 14 },
  { -3, -7, -10, -13, 2, 6, 9, 12 },
  { -2, -5,  -8, -13, 1, 4, 7, 12 },
  { -2, -4,  -6, -13, 1, 3, 5, 12 },
  { -3, -6,  -8, -12, 2, 5, 7, 11 },
  { -3, -7,  -9, -11, 2, 6, 8, 10 },
  { -4, -7,  -8, -11, 3, 6, 7, 10 },
  { -3, -5,  -8, -11, 2, 4, 7, 10 },
  { -2, -6,  -8, -10, 1, 5, 7,  9 },
  { -2, -5,  -8, -10, 1, 4, 7,  9 },
  { -2, -4,  -8, -10, 1, 3, 7,  9 },
  { -2, -5,  -7, -10, 1, 4, 6,  9 },
  { -3, -4,  -7, -10, 2, 3, 6,  9 },
  { -1, -2,  -3, -10, 0, 1, 2,  9 },
  { -4, -6,  -8,  -9, 3, 5, 7,  8 },
  { -3, -5,  -7,  -9, 2, 4, 6,  8 },
};

static inline int sign_ext3(int v) {
  return (v & 4) ? (v - 8) : v;
}

static void decode_eac_alpha_block(const uint8_t *src, uint8_t alpha[16]) {
  int base = src[0];
  int mult = src[1] >> 4;
  int tbl  = src[1] & 0xf;
  const int8_t *m = k_eac_mod[tbl];
  uint64_t bits =
      ((uint64_t)src[2] << 40) |
      ((uint64_t)src[3] << 32) |
      ((uint64_t)src[4] << 24) |
      ((uint64_t)src[5] << 16) |
      ((uint64_t)src[6] <<  8) |
      ((uint64_t)src[7]);

  /* ES 3.0 §C.1.4: pixel index p = x*4 + y, bit offset = 45 - 3*p.
   * For 8-bit EAC alpha, mult == 0 yields exact constant alpha = base. */
  if (mult == 0) {
    for (int p = 0; p < 16; p++) {
      alpha[p] = (uint8_t)base;
    }
  } else {
    for (int p = 0; p < 16; p++) {
      int idx = (int)((bits >> (45 - 3 * p)) & 7u);
      alpha[p] = clamp_u8(base + m[idx] * mult);
    }
  }
}

static void decode_etc2_rgb_block(const uint8_t *src, uint8_t rgb[16][3]) {
  uint8_t b0 = src[0], b1 = src[1], b2 = src[2], b3 = src[3];
  uint32_t pix = ((uint32_t)src[4] << 24) | ((uint32_t)src[5] << 16) |
                 ((uint32_t)src[6] <<  8) |  (uint32_t)src[7];
  int diff = (b3 >> 1) & 1;

  if (!diff) {
    /* Individual mode */
    int r1 = ext4to8(b0 >> 4), r2 = ext4to8(b0 & 0xf);
    int g1 = ext4to8(b1 >> 4), g2 = ext4to8(b1 & 0xf);
    int b1c = ext4to8(b2 >> 4), b2c = ext4to8(b2 & 0xf);
    const int16_t *t1 = k_etc_mod[(b3 >> 5) & 7];
    const int16_t *t2 = k_etc_mod[(b3 >> 2) & 7];
    int flip = b3 & 1;
    for (int x = 0; x < 4; x++) {
      for (int y = 0; y < 4; y++) {
        int p = (x << 2) | y;
        int msb = (int)((pix >> (p + 16)) & 1u);
        int lsb = (int)((pix >> p) & 1u);
        int idx = (msb << 1) | lsb;
        int sub = flip ? (y >= 2) : (x >= 2);
        int mod = sub ? t2[idx] : t1[idx];
        int r = sub ? r2 : r1;
        int g = sub ? g2 : g1;
        int b = sub ? b2c : b1c;
        rgb[p][0] = clamp_u8(r + mod);
        rgb[p][1] = clamp_u8(g + mod);
        rgb[p][2] = clamp_u8(b + mod);
      }
    }
    return;
  }

  int r1_5 = b0 >> 3;
  int g1_5 = b1 >> 3;
  int b1_5 = b2 >> 3;
  int r2_5 = r1_5 + sign_ext3(b0 & 7);
  int g2_5 = g1_5 + sign_ext3(b1 & 7);
  int b2_5 = b1_5 + sign_ext3(b2 & 7);

  if ((unsigned)r2_5 > 31u) {
    /* T-mode (matches etc2_rgb8_parse_block 0x121f98..0x122068) */
    int r1 = ext4to8(((b0 >> 1) & 0x0c) | (b0 & 0x03));
    int g1 = ext4to8(b1 >> 4);
    int b1c = ext4to8(b1 & 0x0f);
    int r2 = ext4to8(b2 >> 4);
    int g2 = ext4to8(b2 & 0x0f);
    int b2c = ext4to8(b3 >> 4);
    int d_idx = ((b3 >> 1) & 0x06) | (b3 & 0x01);
    int dist = k_etc_dist[d_idx];
    uint8_t pal[4][3] = {
      { (uint8_t)r1, (uint8_t)g1, (uint8_t)b1c },
      { clamp_u8(r2 + dist), clamp_u8(g2 + dist), clamp_u8(b2c + dist) },
      { (uint8_t)r2, (uint8_t)g2, (uint8_t)b2c },
      { clamp_u8(r2 - dist), clamp_u8(g2 - dist), clamp_u8(b2c - dist) },
    };
    for (int p = 0; p < 16; p++) {
      int msb = (int)((pix >> (p + 16)) & 1u);
      int lsb = (int)((pix >> p) & 1u);
      int idx = (msb << 1) | lsb;
      rgb[p][0] = pal[idx][0];
      rgb[p][1] = pal[idx][1];
      rgb[p][2] = pal[idx][2];
    }
    return;
  }

  if ((unsigned)g2_5 > 31u) {
    /* H-mode (matches etc2_rgb8_parse_block 0x1220a8..0x122148 & ES 3.0 Table C.4) */
    int r1 = ext4to8((b0 >> 3) & 0x0f);
    int g1 = ext4to8(((b0 & 0x07) << 1) | ((b1 >> 4) & 0x01));
    int b1c = ext4to8((b1 & 0x08) | ((b1 & 0x03) << 1) | (b2 >> 7));
    int r2 = ext4to8((b2 >> 3) & 0x0f);
    int g2 = ext4to8(((b2 & 0x07) << 1) | (b3 >> 7));
    int b2c = ext4to8((b3 >> 3) & 0x0f);
    int c1 = (r1 << 16) | (g1 << 8) | b1c;
    int c2 = (r2 << 16) | (g2 << 8) | b2c;
    int d_idx = (b3 & 0x04) | ((b3 & 0x01) << 1) | (c1 >= c2 ? 1 : 0);
    int dist = k_etc_dist[d_idx];
    uint8_t pal[4][3] = {
      { clamp_u8(r1 + dist), clamp_u8(g1 + dist), clamp_u8(b1c + dist) },
      { clamp_u8(r1 - dist), clamp_u8(g1 - dist), clamp_u8(b1c - dist) },
      { clamp_u8(r2 + dist), clamp_u8(g2 + dist), clamp_u8(b2c + dist) },
      { clamp_u8(r2 - dist), clamp_u8(g2 - dist), clamp_u8(b2c - dist) },
    };
    for (int p = 0; p < 16; p++) {
      int msb = (int)((pix >> (p + 16)) & 1u);
      int lsb = (int)((pix >> p) & 1u);
      int idx = (msb << 1) | lsb;
      rgb[p][0] = pal[idx][0];
      rgb[p][1] = pal[idx][1];
      rgb[p][2] = pal[idx][2];
    }
    return;
  }

  if ((unsigned)b2_5 > 31u) {
    /* Planar mode (ES 3.0 Table C.5, matches etc2_rgb8_parse_block 0x122258+) */
    uint8_t b4 = src[4], b5 = src[5], b6 = src[6], b7 = src[7];
    int ro = ext6to8((b0 >> 1) & 0x3f);
    int go = ext7to8(((b0 & 0x01) << 6) | ((b1 >> 1) & 0x3f));
    int bo = ext6to8(((b1 & 0x01) << 5) | (b2 & 0x18) | ((b2 & 0x03) << 1) | (b3 >> 7));
    int rh = ext6to8(((b3 >> 1) & 0x3e) | (b3 & 0x01));
    int gh = ext7to8(b4 >> 1);
    int bh = ext6to8(((b4 & 0x01) << 5) | (b5 >> 3));
    int rv = ext6to8(((b5 & 0x07) << 3) | (b6 >> 5));
    int gv = ext7to8(((b6 & 0x1f) << 2) | (b7 >> 6));
    int bv = ext6to8(b7 & 0x3f);
    for (int x = 0; x < 4; x++) {
      for (int y = 0; y < 4; y++) {
        int p = (x << 2) | y;
        rgb[p][0] = clamp_u8((x * (rh - ro) + y * (rv - ro) + 4 * ro + 2) >> 2);
        rgb[p][1] = clamp_u8((x * (gh - go) + y * (gv - go) + 4 * go + 2) >> 2);
        rgb[p][2] = clamp_u8((x * (bh - bo) + y * (bv - bo) + 4 * bo + 2) >> 2);
      }
    }
    return;
  }

  /* Differential mode */
  {
    int r1 = ext5to8(r1_5), r2 = ext5to8(r2_5);
    int g1 = ext5to8(g1_5), g2 = ext5to8(g2_5);
    int b1c = ext5to8(b1_5), b2c = ext5to8(b2_5);
    const int16_t *t1 = k_etc_mod[(b3 >> 5) & 7];
    const int16_t *t2 = k_etc_mod[(b3 >> 2) & 7];
    int flip = b3 & 1;
    for (int x = 0; x < 4; x++) {
      for (int y = 0; y < 4; y++) {
        int p = (x << 2) | y;
        int msb = (int)((pix >> (p + 16)) & 1u);
        int lsb = (int)((pix >> p) & 1u);
        int idx = (msb << 1) | lsb;
        int sub = flip ? (y >= 2) : (x >= 2);
        int mod = sub ? t2[idx] : t1[idx];
        int r = sub ? r2 : r1;
        int g = sub ? g2 : g1;
        int b = sub ? b2c : b1c;
        rgb[p][0] = clamp_u8(r + mod);
        rgb[p][1] = clamp_u8(g + mod);
        rgb[p][2] = clamp_u8(b + mod);
      }
    }
  }
}

static void fast_decode_strip(uint8_t *dst_row,
                              unsigned dst_stride,
                              const uint8_t *src_row,
                              unsigned src_stride,
                              unsigned src_width,
                              unsigned src_height,
                              bool has_alpha,
                              bool bgra) {
  unsigned block_bytes = has_alpha ? 16u : 8u;
  uint8_t rgb[16][3];
  uint8_t alpha[16];

  for (unsigned by = 0; by < src_height; by += 4) {
    unsigned bh = src_height - by;
    if (bh > 4) bh = 4;
    const uint8_t *sb = src_row;
    uint8_t *dy = dst_row + (size_t)by * dst_stride;

    for (unsigned bx = 0; bx < src_width; bx += 4) {
      unsigned bw = src_width - bx;
      if (bw > 4) bw = 4;

      if (has_alpha) {
        decode_eac_alpha_block(sb, alpha);
        decode_etc2_rgb_block(sb + 8, rgb);
      } else {
        decode_etc2_rgb_block(sb, rgb);
      }

      uint8_t *dp = dy + (size_t)bx * 4u;
      for (unsigned y = 0; y < bh; y++) {
        uint8_t *row = dp + (size_t)y * dst_stride;
        for (unsigned x = 0; x < bw; x++) {
          unsigned p = (x << 2) | y;
          uint8_t r = rgb[p][0];
          uint8_t g = rgb[p][1];
          uint8_t b = rgb[p][2];
          uint8_t a = has_alpha ? alpha[p] : 255u;
          if (bgra) {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = a;
          } else {
            row[x * 4 + 0] = r;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = b;
            row[x * 4 + 3] = a;
          }
        }
      }
      sb += block_bytes;
    }
    src_row += src_stride;
  }
}

/* Public standalone ETC2/EAC -> RGBA8 decoder (shared by deko3d small-ETC2 workaround). */
int mb_etc2_decode_gl(unsigned gl_fmt, unsigned width, unsigned height,
                      const uint8_t *src, size_t src_size, uint8_t *dst_rgba) {
  if (!src || !dst_rgba || width == 0 || height == 0) return 0;
  bool has_alpha = false;
  switch (gl_fmt) {
    case 0x8D64u: /* GL_ETC1_RGB8_OES */
    case 0x9274u: /* GL_COMPRESSED_RGB8_ETC2 */
    case 0x9275u: /* GL_COMPRESSED_SRGB8_ETC2 */
      has_alpha = false; break;
    case 0x9278u: /* GL_COMPRESSED_RGBA8_ETC2_EAC */
    case 0x9279u: /* GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC */
      has_alpha = true; break;
    default:
      return 0;
  }
  unsigned bx = (width + 3u) / 4u;
  unsigned by = (height + 3u) / 4u;
  unsigned bpb = has_alpha ? 16u : 8u;
  size_t need = (size_t)bx * (size_t)by * (size_t)bpb;
  if (src_size < need) return 0;
  fast_decode_strip(dst_rgba, width * 4u, src, bx * bpb, width, height, has_alpha, false);
  return 1;
}

#ifdef MB_BACKEND_DEKO3D
void mb_etc2_log_stats(void) {}
#else

#include <stdlib.h>
#include <time.h>
#include <switch.h>

#include "util.h"

/* -------------------------------------------------------------------------- */
/* Format dispatch + bit-exact self-check                                     */
/* -------------------------------------------------------------------------- */

static int fmt_to_idx(unsigned fmt, bool *has_alpha) {
  switch (fmt) {
    case MESA_ETC2_RGB8:            *has_alpha = false; return 0;
    case MESA_ETC2_SRGB8:           *has_alpha = false; return 1;
    case MESA_ETC2_RGBA8_EAC:       *has_alpha = true;  return 2;
    case MESA_ETC2_SRGB8_ALPHA8_EAC:*has_alpha = true;  return 3;
    default:                        *has_alpha = false; return -1;
  }
}

static int g_fast_verified[4];
static int g_fast_disabled[4];

static void decode_strip_auto(uint8_t *dst_row,
                              unsigned dst_stride,
                              const uint8_t *src_row,
                              unsigned src_stride,
                              unsigned src_width,
                              unsigned src_height,
                              unsigned format,
                              bool bgra) {
  bool has_alpha = false;
  int idx = fmt_to_idx(format, &has_alpha);
  if (idx >= 0 && !g_fast_disabled[idx]) {
    fast_decode_strip(dst_row, dst_stride, src_row, src_stride,
                      src_width, src_height, has_alpha, bgra);
  } else {
    __real__mesa_unpack_etc2_format(dst_row, dst_stride, src_row, src_stride,
                                    src_width, src_height, format, bgra);
  }
}

/* -------------------------------------------------------------------------- */
/* 3-core persistent worker pool (caller core 0 + workers on cores 1 & 2)     */
/* -------------------------------------------------------------------------- */

#define ETC2_NUM_WORKERS 2

typedef struct {
  uint8_t *dst_row;
  unsigned dst_stride;
  const uint8_t *src_row;
  unsigned src_stride;
  unsigned src_width;
  unsigned src_height;
  unsigned format;
  bool     bgra;
} Etc2Job;

static int       g_pool_state = 0; /* 0 = uninit, 1 = ready, -1 = failed */
static Thread    g_workers[ETC2_NUM_WORKERS];
static Semaphore g_start_sem[ETC2_NUM_WORKERS];
static Semaphore g_done_sem[ETC2_NUM_WORKERS];
static Etc2Job   g_jobs[ETC2_NUM_WORKERS];

static void etc2_worker_entry(void *arg) {
  int id = (int)(intptr_t)arg;
  for (;;) {
    semaphoreWait(&g_start_sem[id]);
    Etc2Job j = g_jobs[id];
    decode_strip_auto(j.dst_row, j.dst_stride, j.src_row, j.src_stride,
                      j.src_width, j.src_height, j.format, j.bgra);
    semaphoreSignal(&g_done_sem[id]);
  }
}

static int etc2_pool_init(void) {
  if (g_pool_state != 0) return (g_pool_state == 1);
  for (int i = 0; i < ETC2_NUM_WORKERS; i++) {
    semaphoreInit(&g_start_sem[i], 0);
    semaphoreInit(&g_done_sem[i], 0);
    int core = i + 1; /* cores 1 and 2 */
    Result rc = threadCreate(&g_workers[i], etc2_worker_entry,
                             (void *)(intptr_t)i, NULL, 0x10000, 0x2C, core);
    if (R_FAILED(rc))
      rc = threadCreate(&g_workers[i], etc2_worker_entry,
                        (void *)(intptr_t)i, NULL, 0x10000, 0x2C, -2);
    if (R_FAILED(rc)) {
      debugPrintf("[etc2] worker %d create failed rc=0x%x -> single-thread fallback\n", i, rc);
      g_pool_state = -1;
      return 0;
    }
    threadStart(&g_workers[i]);
  }
  g_pool_state = 1;
  debugPrintf("[etc2] 3-core ETC2 worker pool ready (2 persistent workers)\n");
  return 1;
}

/* -------------------------------------------------------------------------- */
/* Stats & wrapped entry point                                                */
/* -------------------------------------------------------------------------- */

static uint64_t etc2_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static volatile int      g_in_etc2 = 0;
static volatile uint64_t g_calls = 0;
static volatile uint64_t g_fast_calls = 0;
static volatile uint64_t g_real_calls = 0;
static volatile uint64_t g_total_pixels = 0;
static volatile uint64_t g_total_ns = 0;
static uint64_t          g_last_logged_ns = 0;
static uint64_t          g_last_logged_calls = 0;

void mb_etc2_log_stats(void) {
  uint64_t calls = g_calls;
  uint64_t tns = g_total_ns;
  if (calls == g_last_logged_calls) return;
  if (g_last_logged_calls != 0 && (tns - g_last_logged_ns) < 250000000ull) return;
  g_last_logged_calls = calls;
  g_last_logged_ns = tns;
  debugPrintf("[etc2] stats: calls=%llu (fast=%llu real=%llu) mpix=%.2f total_ms=%.1f\n",
              (unsigned long long)calls,
              (unsigned long long)g_fast_calls,
              (unsigned long long)g_real_calls,
              (double)g_total_pixels / 1e6,
              (double)tns / 1e6);
}

static void self_check_format(int idx,
                              uint8_t *dst_row,
                              unsigned dst_stride,
                              const uint8_t *src_row,
                              unsigned src_stride,
                              unsigned src_width,
                              unsigned src_height,
                              unsigned format,
                              bool bgra) {
  if (g_fast_verified[idx] >= 4 || g_fast_disabled[idx]) return;
  unsigned check_h = src_height;
  if ((uint64_t)src_width * check_h > 256ull * 256ull) {
    check_h = (src_height > 64u) ? 64u : src_height;
  }
  size_t row_bytes = (size_t)src_width * 4u;
  uint8_t *ref = (uint8_t *)malloc((size_t)check_h * row_bytes);
  if (!ref) return;

  __real__mesa_unpack_etc2_format(ref, (unsigned)row_bytes, src_row, src_stride,
                                  src_width, check_h, format, bgra);

  for (unsigned y = 0; y < check_h; y++) {
    const uint8_t *got_row = dst_row + (size_t)y * dst_stride;
    const uint8_t *exp_row = ref + (size_t)y * row_bytes;
    if (memcmp(got_row, exp_row, row_bytes) != 0) {
      for (unsigned x = 0; x < src_width; x++) {
        if (memcmp(got_row + x * 4, exp_row + x * 4, 4) != 0) {
          debugPrintf("[etc2] MISMATCH fmt=0x%x bgra=%d (%ux%u) at (%u,%u) "
                      "got=%02x,%02x,%02x,%02x exp=%02x,%02x,%02x,%02x -> fallback to mesa\n",
                      format, (int)bgra, src_width, src_height, x, y,
                      got_row[x * 4 + 0], got_row[x * 4 + 1],
                      got_row[x * 4 + 2], got_row[x * 4 + 3],
                      exp_row[x * 4 + 0], exp_row[x * 4 + 1],
                      exp_row[x * 4 + 2], exp_row[x * 4 + 3]);
          break;
        }
      }
      g_fast_disabled[idx] = 1;
      free(ref);
      /* Overwrite entire destination with exact Mesa output */
      __real__mesa_unpack_etc2_format(dst_row, dst_stride, src_row, src_stride,
                                      src_width, src_height, format, bgra);
      return;
    }
  }

  free(ref);
  g_fast_verified[idx]++;
  if (g_fast_verified[idx] == 1) {
    debugPrintf("[etc2] fast path VERIFIED bit-exact for fmt=0x%x (bgra=%d, %ux%u)\n",
                format, (int)bgra, src_width, src_height);
  }
}

void __wrap__mesa_unpack_etc2_format(uint8_t *dst_row,
                                     unsigned dst_stride,
                                     const uint8_t *src_row,
                                     unsigned src_stride,
                                     unsigned src_width,
                                     unsigned src_height,
                                     unsigned format,
                                     bool bgra) {
  if (!dst_row || !src_row || src_width == 0 || src_height == 0)
    return;

  uint64_t t0 = etc2_now_ns();
  bool has_alpha = false;
  int idx = fmt_to_idx(format, &has_alpha);
  bool use_fast = (idx >= 0 && !g_fast_disabled[idx]);

  if (g_in_etc2) {
    decode_strip_auto(dst_row, dst_stride, src_row, src_stride,
                      src_width, src_height, format, bgra);
    return;
  }
  g_in_etc2 = 1;

  bool can_mt = (src_height >= 12u) &&
                ((uint64_t)src_width * (uint64_t)src_height >= 4096ull) &&
                etc2_pool_init();

  if (can_mt) {
    unsigned block_rows = (src_height + 3u) / 4u;
    unsigned br1 = block_rows / 3u;
    unsigned br2 = (block_rows * 2u) / 3u;
    unsigned starts[3] = { 0u, br1, br2 };
    unsigned ends[3]   = { br1, br2, block_rows };

    int launched = 0;
    for (int s = 1; s < 3; s++) {
      if (ends[s] <= starts[s]) continue;
      unsigned y0 = starts[s] * 4u;
      unsigned y1 = ends[s] * 4u;
      if (y1 > src_height) y1 = src_height;
      if (y1 <= y0) continue;
      int w = s - 1;
      g_jobs[w].dst_row    = dst_row + (size_t)y0 * dst_stride;
      g_jobs[w].dst_stride = dst_stride;
      g_jobs[w].src_row    = src_row + (size_t)starts[s] * src_stride;
      g_jobs[w].src_stride = src_stride;
      g_jobs[w].src_width  = src_width;
      g_jobs[w].src_height = y1 - y0;
      g_jobs[w].format     = format;
      g_jobs[w].bgra       = bgra;
      semaphoreSignal(&g_start_sem[w]);
      launched |= (1 << w);
    }

    if (ends[0] > starts[0]) {
      unsigned y1 = ends[0] * 4u;
      if (y1 > src_height) y1 = src_height;
      decode_strip_auto(dst_row, dst_stride, src_row, src_stride,
                        src_width, y1, format, bgra);
    }

    for (int w = 0; w < ETC2_NUM_WORKERS; w++) {
      if (launched & (1 << w))
        semaphoreWait(&g_done_sem[w]);
    }
  } else {
    decode_strip_auto(dst_row, dst_stride, src_row, src_stride,
                      src_width, src_height, format, bgra);
  }

  uint64_t dt = etc2_now_ns() - t0;
  if (use_fast && g_fast_verified[idx] < 4) {
    self_check_format(idx, dst_row, dst_stride, src_row, src_stride,
                      src_width, src_height, format, bgra);
  }

  g_calls++;
  if (use_fast && !g_fast_disabled[idx]) g_fast_calls++;
  else g_real_calls++;
  g_total_pixels += (uint64_t)src_width * (uint64_t)src_height;
  g_total_ns += dt;
  g_in_etc2 = 0;
}

#endif /* !MB_BACKEND_DEKO3D */
