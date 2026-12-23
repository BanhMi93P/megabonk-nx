#ifndef MB_JNI_H
#define MB_JNI_H

#include <stdarg.h>
#include <stdint.h>
#include <switch.h>

/* Called once per frame from sd2_input.c with fresh Switch HID pad state. */
void mb_input_update(uint64_t buttons, HidAnalogStickState l, HidAnalogStickState r);

/* Returns 1 if cls/method is handled by OpenBonk/Megabonk bridge. */
int      mb_owns_call(const char *cls, const char *name);
void    *mb_dispatch_object(void *recv, const void *id, va_list va);
uint64_t mb_dispatch_int(void *recv, const void *id, va_list va);
void     mb_dispatch_void(void *recv, const void *id, va_list va);

/* Optional SharedPreferences defaults for "openbonk_launcher" / "megabonk_mod_state". */
int mb_pref_get_int(const char *key, int def_val, int *handled);

#endif /* MB_JNI_H */
