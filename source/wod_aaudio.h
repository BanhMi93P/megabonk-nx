/* wod_aaudio.h -- Android libaaudio.so -> libnx audout bridge for World of Demons (Wwise). */
#ifndef WOD_AAUDIO_H
#define WOD_AAUDIO_H

#include <stdint.h>
#include "imports.h"

void wod_aaudio_shutdown(void);

extern DynLibFunction wod_aaudio_imports[];
extern const int      wod_aaudio_imports_num;

#endif /* WOD_AAUDIO_H */
