/* mb_lsfg.h -- Lossless Scaling Frame Generation (lsfg-deko3d, GPL-3.0-or-later) C API. */
#ifndef MB_LSFG_H
#define MB_LSFG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MB_LSFG_MODE_OFF    0
#define MB_LSFG_MODE_30_60  1
#define MB_LSFG_MODE_25_50  2
#define MB_LSFG_MODE_20_40  3
#define MB_LSFG_MODE_COUNT  4

typedef enum {
  MB_LSFG_STATUS_NOT_INSTALLED = 0,
  MB_LSFG_STATUS_READY_DLL     = 1, /* Lossless.dll found, cache not compiled yet */
  MB_LSFG_STATUS_COMPILING     = 2, /* background 8 MB thread compiling */
  MB_LSFG_STATUS_READY         = 3, /* cache found/loaded */
  MB_LSFG_STATUS_ERROR         = 4, /* compile/load error (see logs) */
} MbLsfgStatus;

#ifdef MB_BACKEND_DEKO3D

void mb_lsfg_init(const char *game_root);
void mb_lsfg_configure(void *dk_device, int width, int height,
                       const void *sc_images, const void *sc_views, int sc_count);
void mb_lsfg_shutdown(void);

int  mb_lsfg_get_mode(void);
void mb_lsfg_set_mode(int mode);
int  mb_lsfg_is_active(void);
int  mb_lsfg_frame_active(void);
int  mb_lsfg_frame_limit(int base_limit);

MbLsfgStatus mb_lsfg_get_status(int *out_done, int *out_total);
void mb_lsfg_format_label(char *buf, size_t cap);

const void *mb_lsfg_begin_frame(void *dk_queue, void *dk_swapchain, uint32_t base_swap_interval);
void        mb_lsfg_submit_and_present(void *dk_queue, void *frame_fence);
void        mb_lsfg_drain(void *dk_swapchain, uint32_t base_swap_interval);

void mb_lsfg_menu_tick(void);

#else /* !MB_BACKEND_DEKO3D */

static inline void mb_lsfg_init(const char *game_root) { (void)game_root; }
static inline void mb_lsfg_configure(void *d, int w, int h, const void *si, const void *sv, int sc) {
  (void)d; (void)w; (void)h; (void)si; (void)sv; (void)sc;
}
static inline void mb_lsfg_shutdown(void) {}
static inline int  mb_lsfg_get_mode(void) { return MB_LSFG_MODE_OFF; }
static inline void mb_lsfg_set_mode(int mode) { (void)mode; }
static inline int  mb_lsfg_is_active(void) { return 0; }
static inline int  mb_lsfg_frame_active(void) { return 0; }
static inline int  mb_lsfg_frame_limit(int base_limit) { return base_limit; }
static inline MbLsfgStatus mb_lsfg_get_status(int *d, int *t) {
  if (d) *d = 0; if (t) *t = 0; return MB_LSFG_STATUS_NOT_INSTALLED;
}
static inline void mb_lsfg_format_label(char *buf, size_t cap) {
  if (buf && cap) buf[0] = '\0';
}
static inline const void *mb_lsfg_begin_frame(void *q, void *s, uint32_t i) {
  (void)q; (void)s; (void)i; return NULL;
}
static inline void mb_lsfg_submit_and_present(void *q, void *f) { (void)q; (void)f; }
static inline void mb_lsfg_drain(void *s, uint32_t i) { (void)s; (void)i; }
static inline void mb_lsfg_menu_tick(void) {}

#endif /* MB_BACKEND_DEKO3D */

#ifdef __cplusplus
}
#endif

#endif /* MB_LSFG_H */
