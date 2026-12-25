/* sd2_boot.c -- Megabonk (Unity 2023.2.22f1) lifecycle, render loop & perf telemetry. */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <malloc.h>
#include <time.h>
#include <sys/stat.h>
#include <switch.h>

#ifdef MB_PGO_GEN
extern void __gcov_dump(void);
extern void __gcov_reset(void);
extern FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
  if (path && strstr(path, ".gcda")) {
    char fixed[256];
    size_t i = 0;
    for (; path[i] && i + 1 < sizeof(fixed); i++)
      fixed[i] = (path[i] == '\\') ? '/' : path[i];
    fixed[i] = '\0';
    return __real_fopen(fixed, mode);
  }
  return __real_fopen(path, mode);
}
#endif

#include "so_util.h"
#include "util.h"
#include "jni_fake.h"
#include "mb_entrypoints.h"
#include "nx_clocks.h"
#include "sd2_jni.h"
#include "sd2_time.h"
#include "sd2_root.h"
#include "android_native_unity.h"
#include "diag.h"
#include "config.h"
#include "sd2_config.h"
#ifdef MB_BACKEND_DEKO3D
#include "framegen/mb_framegen.h"
#endif

__attribute__((noinline)) void mb_pgo_dump_now(const char *reason) {
#ifdef MB_PGO_GEN
  static Mutex pgo_lock;
  mutexLock(&pgo_lock);
  mkdir("pgo_data", 0777);
  __gcov_dump();
  __gcov_reset();
  fsdevCommitDevice("sdmc");
  mutexUnlock(&pgo_lock);
  debugPrintf("[pgo] dumped & committed .gcda (%s)\n", reason ? reason : "auto");
  debug_log_flush();
#else
  (void)reason;
#endif
}

static __attribute__((noinline)) void mb_pgo_tick(uint64_t frame_no) {
#ifdef MB_PGO_GEN
  if (frame_no > 0 && (frame_no % 900) == 0)
    mb_pgo_dump_now("periodic-900f");
#else
  (void)frame_no;
#endif
}

#ifndef CP_DISABLE_IL2CPP_GC
#error "config.h not included -- feature flags in this file would compile out silently"
#endif

extern so_module unity_mod, il2cpp_mod;
extern void *fake_env, *fake_vm;
extern void *fake_unityplayer_thiz, *fake_context_obj, *fake_surface_obj;
extern volatile int jni_quit_requested;

extern void cp_pump_input(void *env, void *thiz, fn_inject inject);
extern void nx_sd_flush(void);
extern void port_frame_tick(void);
extern unsigned cp_gpua_peak_mb(void);
extern unsigned cp_gpua_live_mb(void);
extern void mb_etc2_log_stats(void);

static uint64_t g_swap_ns_sum = 0;
static uint64_t g_swap_count  = 0;

void mb_perf_record_swap(uint64_t ns) {
  __atomic_fetch_add(&g_swap_ns_sum, ns, __ATOMIC_RELAXED);
  __atomic_fetch_add(&g_swap_count, 1, __ATOMIC_RELAXED);
}

typedef void *(*fn_resolve_icall)(const char *);
typedef float (*fn_time_f)(void);
typedef int32_t (*fn_time_i)(void);
static struct {
  int tried;
  fn_time_f get_time;
  fn_time_f get_dt;
  fn_time_f get_udt;
  fn_time_f get_scale;
  fn_time_i get_fc;
} g_tprobe;

static void time_probe_init(void) {
  if (g_tprobe.tried) return;
  g_tprobe.tried = 1;
  fn_resolve_icall res = (fn_resolve_icall)so_try_find_addr_rx(&il2cpp_mod, "il2cpp_resolve_icall");
  if (!res) {
    debugPrintf("[time] il2cpp_resolve_icall missing\n");
    return;
  }
  g_tprobe.get_time  = (fn_time_f)res("UnityEngine.Time::get_time");
  g_tprobe.get_dt    = (fn_time_f)res("UnityEngine.Time::get_deltaTime");
  g_tprobe.get_udt   = (fn_time_f)res("UnityEngine.Time::get_unscaledDeltaTime");
  g_tprobe.get_scale = (fn_time_f)res("UnityEngine.Time::get_timeScale");
  g_tprobe.get_fc    = (fn_time_i)res("UnityEngine.Time::get_frameCount");
  debugPrintf("[time] probe resolved: time=%p dt=%p udt=%p scale=%p fc=%p\n",
              g_tprobe.get_time, g_tprobe.get_dt, g_tprobe.get_udt,
              g_tprobe.get_scale, g_tprobe.get_fc);
}

static struct {
  fn_initJni_u2023 initJni;
  fn_gfxstate      recreateGfxState;
  fn_v             sendSurfaceChanged;
  fn_vz            setRunning;
  fn_z             render;
  fn_v             resume;
  fn_z             pause;
  fn_vz            focusChanged;
  fn_inject        injectEvent;
  fn_v             applicationUnload;
  fn_z             done;
} U;

static void *resolve_native(const char *name, uint32_t expect_rva, bool required) {
  void *fn = jni_lookup_unity_native(name);
  if (!fn) {
    debugPrintf("[boot] native %-30s MISSING%s\n", name,
                required ? "  <-- FATAL" : " (optional)");
    return NULL;
  }
  uintptr_t rva = (uintptr_t)fn - (uintptr_t)unity_mod.load_virtbase;
  if (expect_rva && rva != expect_rva)
    debugPrintf("[boot] native %-30s @0x%06x (expected 0x%06x)\n",
                name, (unsigned)rva, expect_rva);
  else
    debugPrintf("[boot] native %-30s @0x%06x\n", name, (unsigned)rva);
  return fn;
}

#define RESOLVE(field, type, nm, req) \
  U.field = (type)resolve_native(#nm, OFF_##nm, req)

static int resolve_all(void) {
  memset(&U, 0, sizeof(U));

  RESOLVE(initJni,            fn_initJni_u2023, initJni,                       true);
  RESOLVE(recreateGfxState,   fn_gfxstate,      nativeRecreateGfxState,        true);
  RESOLVE(sendSurfaceChanged, fn_v,             nativeSendSurfaceChangedEvent, true);
  RESOLVE(setRunning,         fn_vz,            nativeUnityPlayerSetRunning,   true);
  RESOLVE(render,             fn_z,             nativeRender,                  true);
  RESOLVE(resume,             fn_v,             nativeResume,                  true);
  RESOLVE(done,               fn_z,             nativeDone,                    true);

  RESOLVE(pause,              fn_z,             nativePause,                   false);
  RESOLVE(focusChanged,       fn_vz,            nativeFocusChanged,            false);
  RESOLVE(injectEvent,        fn_inject,        nativeInjectEvent,             false);
  RESOLVE(applicationUnload,  fn_v,             nativeApplicationUnload,       false);

  if (!U.initJni || !U.recreateGfxState || !U.sendSurfaceChanged ||
      !U.setRunning || !U.render || !U.resume || !U.done) {
    debugPrintf("[boot] FATAL: a required UnityPlayer native did not register\n");
    return -1;
  }
  return 0;
}
#undef RESOLVE

static int64_t (*g_gc_used_size)(void) = NULL;
static int64_t (*g_gc_heap_size)(void) = NULL;

static void disable_gc(void) {
  g_gc_used_size =
      (int64_t (*)(void))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_get_used_size");
  g_gc_heap_size =
      (int64_t (*)(void))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_get_heap_size");
#if CP_DISABLE_IL2CPP_GC
  void (*gc_set_mode)(int) =
      (void (*)(int))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_set_mode");
  void (*gc_disable)(void) =
      (void (*)(void))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_disable");
  if (gc_set_mode) gc_set_mode(1);
  if (gc_disable)  gc_disable();
  debugPrintf("[boot] il2cpp GC disabled for Phase 3 bring-up (set_mode=%s disable=%s)\n",
              gc_set_mode ? "ok" : "absent", gc_disable ? "ok" : "absent");
#else
  int (*gc_is_disabled)(void) =
      (int (*)(void))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_is_disabled");
  int (*gc_is_incremental)(void) =
      (int (*)(void))so_try_find_addr_rx(&il2cpp_mod, "il2cpp_gc_is_incremental");
  int dis = gc_is_disabled ? gc_is_disabled() : -1;
  int inc = gc_is_incremental ? gc_is_incremental() : -1;
  debugPrintf("[boot] il2cpp GC left enabled (disabled=%d incremental=%d) -- STW handled by pthread_kill_gc bridge\n",
              dis, inc);
#endif
}

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void perf_log_write(const char *line) {
  if (!sd2_config.log) return;
  char path[600];
  snprintf(path, sizeof path, "%s/logs/perf.log", cp_game_root());
  FILE *f = fopen(path, "a");
  if (f) {
    fputs(line, f);
    fclose(f);
  }
}

static int game_frame_limit(const char *path, int previous_limit) {
  FILE *file = fopen(path, "r");
  if (!file)
    return previous_limit;

  char line[256];
  int limit = previous_limit;
  while (fgets(line, sizeof line, file)) {
    float requested;
    int value_end = 0;
    if (sscanf(line, " \"fps_limit\" : %f %n", &requested, &value_end) == 1 &&
        (line[value_end] == '\0' || line[value_end] == ',' || line[value_end] == '}')) {
      limit = requested >= 1.0f && requested < sd2_config.fps
          ? (int)requested : sd2_config.fps;
      break;
    }
  }
  fclose(file);
  return limit;
}

static int g_loop_running;
static int g_focused = 1;

void cp_boot_focus(int focused) {
  if (!g_loop_running || focused == g_focused)
    return;
  g_focused = focused;
#ifdef MB_BACKEND_DEKO3D
  mb_framegen_set_focus(focused != 0);
#endif
  debugPrintf("[boot] focus %s\n", focused ? "regained: resume" : "lost: pause");
  if (focused) {
    U.resume(fake_env, fake_unityplayer_thiz);
    if (U.focusChanged)
      U.focusChanged(fake_env, fake_unityplayer_thiz, 1);
  } else {
    if (U.focusChanged)
      U.focusChanged(fake_env, fake_unityplayer_thiz, 0);
    if (U.pause)
      U.pause(fake_env, fake_unityplayer_thiz);
  }
}

int cp_boot_and_run(void) {
  if (resolve_all() < 0)
    return -1;

  cp_reassert_main_tls();

  if (!fake_unityplayer_thiz || !fake_context_obj || !fake_surface_obj) {
    debugPrintf("[boot] FATAL: fake objects NULL (thiz=%p ctx=%p surface=%p)\n",
                fake_unityplayer_thiz, fake_context_obj, fake_surface_obj);
    return -1;
  }

  /* Unity 2023.2.22f1: 4-arg initJni(env, thiz, Context, displayId=0) */
  debugPrintf("[boot] initJni(env, thiz, ctx, 0)\n");
  U.initJni(fake_env, fake_unityplayer_thiz, fake_context_obj, 0);

  debugPrintf("[boot] nativeRecreateGfxState + nativeSendSurfaceChangedEvent\n");
  U.recreateGfxState(fake_env, fake_unityplayer_thiz, 0, fake_surface_obj);
  U.sendSurfaceChanged(fake_env, fake_unityplayer_thiz);

  disable_gc();

  U.resume(fake_env, fake_unityplayer_thiz);
  if (U.focusChanged)
    U.focusChanged(fake_env, fake_unityplayer_thiz, 1);

  /* CRITICAL on Unity 2023.2+: gates the nativeRender frame loop! */
  debugPrintf("[boot] nativeUnityPlayerSetRunning(1)\n");
  U.setRunning(fake_env, fake_unityplayer_thiz, 1);

  debugPrintf("[boot] entering render loop (%dx%d target=%d fps oc=%d)\n",
              screen_width, screen_height, sd2_config.fps, sd2_config.oc_mode);

  int fast_frames = 0, boosted = 1;
  uint64_t frame_no = 0;
  uint64_t frames = 0, last_log = now_ns();
  double win_ms_sum = 0.0, win_ms_max = 0.0;
  uint64_t t_boot = last_log;
  uint64_t next_fps_update = 0;
  int frame_limit = sd2_config.fps;
  char game_settings_path[600];
  snprintf(game_settings_path, sizeof game_settings_path,
           "%s/files/Saves/LocalDir/config.json", cp_game_root());

  perf_log_write("# t_s,frame,fps_avg,frame_ms_avg,cpu_ms_avg,swap_ms_avg,frame_ms_max,heap_used_mb,gpua_live_mb,gpua_peak_mb,res,clk_cpu,clk_gpu,clk_emc\n");

  appletLockExit();
  g_loop_running = 1;
  while (appletMainLoop() && !jni_quit_requested) {
    uint64_t frame_start = now_ns();

    /* Apply the Video menu's saved limit even without Android frame scheduling. */
    if (frame_start >= next_fps_update) {
      frame_limit = game_frame_limit(game_settings_path, frame_limit);
      next_fps_update = frame_start + 1000000000ull;
    }

    diag_frame((int)frame_no);
    port_frame_tick();
    if ((frame_no % 60) == 0)
      android_native_update_mode();
    cp_time_tick();

    cp_pump_input(fake_env, fake_unityplayer_thiz, U.injectEvent);
    cp_jni_rumble_tick();

    int mark = (frame_no < 20) || (frame_no % 600 == 0);
    if (frame_no >= 20 && frame_no <= 32)
      nx_window_report("pre-render");
    if (mark)
      debugPrintf("[loop] --> nativeRender frame %llu\n", (unsigned long long)frame_no);

    uint64_t r0 = now_ns();
    uint8_t rendered = U.render(fake_env, fake_unityplayer_thiz);
    uint64_t rdt = now_ns() - r0;
    double r_ms = (double)rdt / 1e6;
    win_ms_sum += r_ms;
    if (r_ms > win_ms_max) win_ms_max = r_ms;

    if (mark || rdt > 100000000ull)
      debugPrintf("[loop] <-- nativeRender frame %llu returned (%.1f ms)\n",
                  (unsigned long long)frame_no, r_ms);

    if (boosted) {
      fast_frames = (rdt < 100000000ull) ? fast_frames + 1 : 0;
      if ((frame_no >= 160 && fast_frames >= 20) || frame_no >= 240) {
        cpu_boost(0);
        boosted = 0;
        debugPrintf("[loop] FastLoad CPU boost OFF at frame %llu\n",
                    (unsigned long long)frame_no);
        nx_clocks_set_game_active(1);
        nx_clocks_apply_game();
        nx_clocks_log_live();
      }
    }

    if (frame_no == 5)
      time_probe_init();
    if (frame_no == 30 || frame_no == 90)
      mb_etc2_log_stats();

    if (!rendered) {
      debugPrintf("[boot] nativeRender returned false -- engine requested exit\n");
      break;
    }

#ifdef MB_BACKEND_DEKO3D
    if (frame_no >= 30 && frame_no % 15 == 0)
      mb_framegen_menu_tick();
#endif

    frames++;
    frame_no++;

    if ((frame_no % 600) == 0)
      nx_sd_flush();

    mb_pgo_tick(frame_no);

    int paced_fps = frame_limit;
#ifdef MB_BACKEND_DEKO3D
    paced_fps = mb_framegen_limit(frame_limit);
#endif
    uint64_t target_ns = (1000000000ull + paced_fps - 1) / paced_fps;
    uint64_t elapsed = now_ns() - frame_start;
    if (elapsed < target_ns)
      svcSleepThread(target_ns - elapsed);
    else
      svcSleepThread(0);

    uint64_t t = now_ns();
    if (sd2_config.log && t - last_log >= 5000000000ull) {
      double fps_avg = frames * 1e9 / (double)(t - last_log);
      double ms_avg = frames ? (win_ms_sum / (double)frames) : 0.0;
      uint64_t swap_ns = __atomic_exchange_n(&g_swap_ns_sum, 0, __ATOMIC_RELAXED);
      uint64_t swap_cnt = __atomic_exchange_n(&g_swap_count, 0, __ATOMIC_RELAXED);
      double swap_avg = swap_cnt
          ? ((double)swap_ns / 1e6 / (double)swap_cnt) : 0.0;
      double cpu_avg = (ms_avg > swap_avg) ? (ms_avg - swap_avg) : 0.0;
      struct mallinfo mi = mallinfo();
      unsigned heap_mb = (unsigned)((size_t)mi.uordblks >> 20);
      unsigned glive = cp_gpua_live_mb();
      unsigned gpeak = cp_gpua_peak_mb();
      unsigned gc_used_mb = g_gc_used_size ? (unsigned)((uint64_t)g_gc_used_size() >> 20) : 0;
      unsigned gc_heap_mb = g_gc_heap_size ? (unsigned)((uint64_t)g_gc_heap_size() >> 20) : 0;
      double t_s = (double)(t - t_boot) / 1e9;

      unsigned clk_cpu = 0, clk_gpu = 0, clk_emc = 0;
      nx_clocks_get_live(&clk_cpu, &clk_gpu, &clk_emc);
      float ut = g_tprobe.get_time  ? g_tprobe.get_time()  : -1.0f;
      float udt = g_tprobe.get_dt   ? g_tprobe.get_dt()    : -1.0f;
      float uudt = g_tprobe.get_udt ? g_tprobe.get_udt()   : -1.0f;
      float uts = g_tprobe.get_scale ? g_tprobe.get_scale() : -1.0f;
      int32_t ufc = g_tprobe.get_fc ? g_tprobe.get_fc()    : -1;
      debugPrintf("[perf] frame=%llu fps=%.1f render_avg=%.1fms cpu=%.1fms swap=%.1fms render_max=%.1fms heap=%uMB gpua=%u/%uMB gc=%u/%uMB clk=%u/%u/%u | t=%.2f dt=%.5f udt=%.5f ts=%.2f fc=%d\n",
                  (unsigned long long)frame_no, fps_avg, ms_avg, cpu_avg, swap_avg, win_ms_max,
                  heap_mb, glive, gpeak, gc_used_mb, gc_heap_mb, clk_cpu, clk_gpu, clk_emc, ut, udt, uudt, uts, (int)ufc);
#ifdef MB_BACKEND_DEKO3D
      { extern void dkgles_perf_log_and_reset(double fps, double render_ms);
        dkgles_perf_log_and_reset(fps_avg, ms_avg); }
#endif
      mb_etc2_log_stats();
      char pline[288];
      snprintf(pline, sizeof pline, "%.1f,%llu,%.2f,%.2f,%.2f,%.2f,%.2f,%u,%u,%u,%dx%d,%u,%u,%u\n",
               t_s, (unsigned long long)frame_no, fps_avg, ms_avg, cpu_avg, swap_avg, win_ms_max,
               heap_mb, glive, gpeak, screen_width, screen_height,
               clk_cpu, clk_gpu, clk_emc);
      perf_log_write(pline);

      frames = 0;
      win_ms_sum = 0.0;
      win_ms_max = 0.0;
      last_log = t;
    }
  }

  debugPrintf("[boot] shutting down\n");
  g_loop_running = 0;
  mb_pgo_dump_now("shutdown");
  U.setRunning(fake_env, fake_unityplayer_thiz, 0);
  if (U.pause)
    U.pause(fake_env, fake_unityplayer_thiz);
  nx_sd_flush();
  debugPrintf("[boot] saved and flushed\n");
  debug_log_flush();
  appletUnlockExit();
  return 0;
}
