#include "nx_clocks.h"
#include "sd2_config.h"

#include <switch.h>

extern void debugPrintf(const char *fmt, ...);

#define NX_MILD_CPU_HZ 1224000000u
#define NX_MILD_GPU_HZ  460800000u
#define NX_HIGH_CPU_HZ 1581000000u
#define NX_HIGH_GPU_HZ  768000000u

static int          g_clocks_ready = 0;
static int          g_game_active  = 0;
static int          g_logged_apply = 0;
static ClkrstSession g_cpu_sess;
static ClkrstSession g_gpu_sess;
static int          g_has_cpu      = 0;
static int          g_has_gpu      = 0;
static u32          g_orig_cpu_hz  = 0;
static u32          g_orig_gpu_hz  = 0;

void nx_clocks_get_live(unsigned *cpu_mhz, unsigned *gpu_mhz, unsigned *emc_mhz) {
  if (cpu_mhz) *cpu_mhz = 0;
  if (gpu_mhz) *gpu_mhz = 0;
  if (emc_mhz) *emc_mhz = 0;
  if (!hosversionAtLeast(8, 0, 0))
    return;

  u32 cpu_hz = 0, gpu_hz = 0, emc_hz = 0;
  int opened_tmp = 0;
  ClkrstSession tmp_cpu = {0}, tmp_gpu = {0}, tmp_emc = {0};

  if (!g_clocks_ready) {
    if (R_FAILED(clkrstInitialize()))
      return;
    opened_tmp = 1;
    if (R_SUCCEEDED(clkrstOpenSession(&tmp_cpu, PcvModuleId_CpuBus, 3))) {
      clkrstGetClockRate(&tmp_cpu, &cpu_hz);
      clkrstCloseSession(&tmp_cpu);
    }
    if (R_SUCCEEDED(clkrstOpenSession(&tmp_gpu, PcvModuleId_GPU, 3))) {
      clkrstGetClockRate(&tmp_gpu, &gpu_hz);
      clkrstCloseSession(&tmp_gpu);
    }
  } else {
    if (g_has_cpu) clkrstGetClockRate(&g_cpu_sess, &cpu_hz);
    if (g_has_gpu) clkrstGetClockRate(&g_gpu_sess, &gpu_hz);
  }

  if (R_SUCCEEDED(clkrstOpenSession(&tmp_emc, PcvModuleId_EMC, 3))) {
    clkrstGetClockRate(&tmp_emc, &emc_hz);
    clkrstCloseSession(&tmp_emc);
  }

  if (opened_tmp)
    clkrstExit();

  if (cpu_mhz) *cpu_mhz = (unsigned)(cpu_hz / 1000000u);
  if (gpu_mhz) *gpu_mhz = (unsigned)(gpu_hz / 1000000u);
  if (emc_mhz) *emc_mhz = (unsigned)(emc_hz / 1000000u);
}

void nx_clocks_log_live(void) {
  unsigned cpu_m = 0, gpu_m = 0, emc_m = 0;
  nx_clocks_get_live(&cpu_m, &gpu_m, &emc_m);
  debugPrintf("[clocks] live hw: CPU=%u MHz GPU=%u MHz EMC=%u MHz (oc_mode=%d)\n",
              cpu_m, gpu_m, emc_m, sd2_config.oc_mode);
}

void nx_clocks_init(void) {
  if (g_clocks_ready)
    return;

  if (sd2_config.oc_mode == WOD_OC_STOCK) {
    debugPrintf("[clocks] oc_mode=stock (using system default CPU/GPU/RAM clocks)\n");
    nx_clocks_log_live();
    return;
  }

  if (!hosversionAtLeast(8, 0, 0)) {
    debugPrintf("[clocks] clkrst requires HOS 8.0.0+, keeping stock defaults\n");
    return;
  }

  Result rc = clkrstInitialize();
  if (R_FAILED(rc)) {
    debugPrintf("[clocks] clkrstInitialize failed: 0x%x\n", rc);
    return;
  }

  rc = clkrstOpenSession(&g_cpu_sess, PcvModuleId_CpuBus, 3);
  if (R_SUCCEEDED(rc)) {
    g_has_cpu = 1;
    if (R_FAILED(clkrstGetClockRate(&g_cpu_sess, &g_orig_cpu_hz)))
      g_orig_cpu_hz = 1020000000u;
  } else {
    debugPrintf("[clocks] open CPU session failed: 0x%x\n", rc);
  }

  rc = clkrstOpenSession(&g_gpu_sess, PcvModuleId_GPU, 3);
  if (R_SUCCEEDED(rc)) {
    g_has_gpu = 1;
    if (R_FAILED(clkrstGetClockRate(&g_gpu_sess, &g_orig_gpu_hz)))
      g_orig_gpu_hz = 384000000u;
  } else {
    debugPrintf("[clocks] open GPU session failed: 0x%x\n", rc);
  }

  g_clocks_ready = 1;
  debugPrintf("[clocks] init ok (orig CPU=%u MHz GPU=%u MHz, oc_mode=%d, RAM stock)\n",
              (unsigned)(g_orig_cpu_hz / 1000000u),
              (unsigned)(g_orig_gpu_hz / 1000000u),
              sd2_config.oc_mode);
}

void nx_clocks_set_game_active(int active) {
  g_game_active = active ? 1 : 0;
}

void nx_clocks_apply_game(void) {
  if (!g_clocks_ready || !g_game_active || sd2_config.oc_mode == WOD_OC_STOCK)
    return;

  u32 target_cpu = (sd2_config.oc_mode == WOD_OC_HIGH) ? NX_HIGH_CPU_HZ : NX_MILD_CPU_HZ;
  u32 target_gpu = (sd2_config.oc_mode == WOD_OC_HIGH) ? NX_HIGH_GPU_HZ : NX_MILD_GPU_HZ;
  u32 applied_cpu = 0, applied_gpu = 0;

  if (g_has_cpu) {
    clkrstSetClockRate(&g_cpu_sess, target_cpu);
    clkrstGetClockRate(&g_cpu_sess, &applied_cpu);
  }
  if (g_has_gpu) {
    u32 cur_gpu = 0;
    clkrstGetClockRate(&g_gpu_sess, &cur_gpu);
    AppletOperationMode mode = appletGetOperationMode();
    if (mode == AppletOperationMode_Handheld || cur_gpu < target_gpu)
      clkrstSetClockRate(&g_gpu_sess, target_gpu);
    clkrstGetClockRate(&g_gpu_sess, &applied_gpu);
  }

  if (!g_logged_apply) {
    g_logged_apply = 1;
    debugPrintf("[clocks] applied CPU=%u MHz GPU=%u MHz (RAM stock)\n",
                (unsigned)(applied_cpu / 1000000u),
                (unsigned)(applied_gpu / 1000000u));
    nx_clocks_log_live();
  }
}

void nx_clocks_shutdown(void) {
  if (!g_clocks_ready)
    return;

  g_game_active = 0;
  if (g_has_cpu) {
    if (g_orig_cpu_hz > 0) clkrstSetClockRate(&g_cpu_sess, g_orig_cpu_hz);
    clkrstCloseSession(&g_cpu_sess);
    g_has_cpu = 0;
  }
  if (g_has_gpu) {
    if (g_orig_gpu_hz > 0) clkrstSetClockRate(&g_gpu_sess, g_orig_gpu_hz);
    clkrstCloseSession(&g_gpu_sess);
    g_has_gpu = 0;
  }
  clkrstExit();
  g_clocks_ready = 0;
  debugPrintf("[clocks] restored stock clocks and exited\n");
}
