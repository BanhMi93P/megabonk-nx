#ifndef MB_FRAMEGEN_H
#define MB_FRAMEGEN_H

#include <stdbool.h>
#include <deko3d.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MB_FRAMEGEN_OFF,
    MB_FRAMEGEN_BALANCED,
    MB_FRAMEGEN_PERFORMANCE,
    MB_FRAMEGEN_MODE_COUNT
};

void mb_framegen_configure(DkDevice device, unsigned width, unsigned height, int mode);
void mb_framegen_shutdown(void);
void mb_framegen_set_mode(int mode);
int mb_framegen_get_mode(void);
void mb_framegen_menu_tick(void);
void mb_framegen_set_focus(bool focused);
int mb_framegen_limit(int fps);

/* The graphics submission must precede this call on the same queue.
 * Returns true if this call took ownership of presenting the source slot. */
bool mb_framegen_present(DkQueue queue, DkSwapchain swapchain,
                         const DkImage *images, const DkImageView *slots,
                         int slot_count, int source_slot, int base_swap_interval);

#ifdef __cplusplus
}
#endif

#endif
