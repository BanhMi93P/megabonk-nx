#ifndef NX_CLOCKS_H
#define NX_CLOCKS_H

#include <stdint.h>

/* Initializes clock sessions and snapshots stock CPU/GPU frequencies. */
void nx_clocks_init(void);

/* Applies target safe game clocks (CPU 1224 MHz, Handheld GPU 460.8 MHz, RAM untouched). */
void nx_clocks_apply_game(void);

/* Restores snapshot CPU/GPU frequencies and closes clock sessions. */
void nx_clocks_shutdown(void);

/* Marks whether boot FastLoad has disarmed so focus resume re-applies game clocks. */
void nx_clocks_set_game_active(int active);

/* Read-only probe returning live CPU/GPU/EMC clocks in MHz without modifying rates. */
void nx_clocks_get_live(unsigned *cpu_mhz, unsigned *gpu_mhz, unsigned *emc_mhz);

/* Read-only probe logging live CPU/GPU/EMC clocks without modifying rates. */
void nx_clocks_log_live(void);

#endif
