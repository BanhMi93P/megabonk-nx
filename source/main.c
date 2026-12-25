/* main.c -- megabonk_nx (Megabonk / OpenBonk 0.1.45) Nintendo Switch wrapper.
 *
 * Unity 2023.2.22f1 (arm64-v8a IL2CPP, Vulkan primary via Mesa 26.2.4 NVK)
 * + OBB data (main.39.com.megabonk.nativeport.splittest.obb)
 * + optional libmegabonk_lua.so for local Lua mods.
 */
#define _GNU_SOURCE
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <unistd.h>
#include <time.h>
#include <stdio.h>
#include <sys/stat.h>
#include <switch.h>
#include <SDL2/SDL.h>

#include "config.h"
#include "util.h"
#include "error.h"
#include "so_util.h"
#include "imports.h"
#include "jni_fake.h"
#include "android_native_unity.h"
#include "mb_entrypoints.h"
#include "mb_region_patch.h"
#include "mb_baseapk.h"
#if __has_include("mb_startup.h")
#include "mb_startup.h"
#else
static inline void mb_startup_show(void) {}
#endif
#include "wod_aaudio.h"
#include "diag.h"
#include "sd2_root.h"
#include "sd2_time.h"
#include "sd2_config.h"
#include "nx_clocks.h"

void cp_gpua_enable(void);

#define DATA_ROOT  cp_game_root()
#define LIB_UNITY  "libunity.so"
#define LIB_IL2CPP "libil2cpp.so"
#define LIB_LUA    "libmegabonk_lua.so"

void *jni_lookup_unity_native(const char *name);
void unity_environment_init(const char *data_root);

/* libnx 4.12.0+ uses the native HOS 21.0.0+ TLS ABI; reserving dummy slots
 * exhausts the 12-slot libnx TLS pool and breaks pthread_key_create_fake. */
static s32 g_hos21_tls_first = -1, g_hos21_tls_last = -1;
static void __attribute__((unused)) hos21_reserve_tls_slots(void) {}

static void *heap_so_base = NULL;
static size_t heap_so_limit = 0;

void  *g_mmap_arena_base = NULL;
size_t g_mmap_arena_size = 0;
int    g_overcommit      = 0;
u64    g_alias_base = 0, g_alias_size = 0;
unsigned g_oc_heap_mb = 0, g_oc_freed_mb = 0;
int      g_oc_hint_map = 0, g_oc_hint_unmap = 0;
unsigned g_oc_alias_mb = 0;
void    *g_oc_win = NULL;
int      g_oc_probe_tried = 0, g_oc_shrink_tried = 0;
extern int oc_arena_init(void *window, size_t window_bytes, void *pool, size_t pool_bytes);
unsigned g_oc_probe_rc = 0, g_oc_shrink_rc = 0;
unsigned long g_oc_win_addr = 0;
u64      g_oc_sysres = 0;

so_module unity_mod, il2cpp_mod, lua_mod;
static int g_lua_loaded = 0;

/* Resolve faulting addresses across libunity.so, libil2cpp.so, libmegabonk_lua.so */
int crash_resolve_module(uintptr_t addr, char *name_out, size_t name_cap, uintptr_t *base_out) {
  const struct { const char *n; so_module *m; } mods[] = {
    { "libunity.so",        &unity_mod },
    { "libil2cpp.so",       &il2cpp_mod },
    { "libmegabonk_lua.so", &lua_mod },
  };
  for (unsigned i = 0; i < sizeof(mods)/sizeof(*mods); i++) {
    uintptr_t b = (uintptr_t)mods[i].m->load_virtbase;
    if (b && addr >= b && addr < b + mods[i].m->load_size) {
      snprintf(name_out, name_cap, "%s", mods[i].n);
      *base_out = b;
      return 1;
    }
  }
  return 0;
}

extern uintptr_t g_il2cpp_base;
extern size_t    g_il2cpp_size;
extern void nx_sd_flush(void);

static volatile uint32_t g_frame_count = 0;
uint32_t port_frame_count(void) { return g_frame_count; }
void port_frame_tick(void) { g_frame_count++; }

static void *g_main_tls;
void cp_set_main_tls(void *buf) { g_main_tls = buf; }
void cp_reassert_main_tls(void) { if (g_main_tls) install_bionic_tls(g_main_tls); }

/* libunity (24.28 MB) + libil2cpp (62.35 MB) + libmegabonk_lua (0.27 MB) + headroom = 112 MB */
#define SO_REGION_BYTES (112u * 1024 * 1024)

static void *oc_find_stack_window(size_t want, size_t *out_size) {
  *out_size = 0;
  u64 sbase = 0, ssize = 0;
  svcGetInfo(&sbase, InfoType_StackRegionAddress, CUR_PROCESS_HANDLE, 0);
  svcGetInfo(&ssize, InfoType_StackRegionSize,    CUR_PROCESS_HANDLE, 0);
  if (!sbase || !ssize) return NULL;

  const u64 stack_headroom = (u64)64 * 1024 * 1024;
  if (ssize <= stack_headroom + MMAP_ARENA_ALIGN) return NULL;
  u64 win_start = (sbase + stack_headroom + (MMAP_ARENA_ALIGN - 1)) & ~(MMAP_ARENA_ALIGN - 1);
  u64 win_end   = (sbase + ssize) & ~(MMAP_ARENA_ALIGN - 1);
  if (win_end <= win_start) return NULL;
  u64 avail = win_end - win_start;
  if (avail > want) avail = want;
  win_end = win_start + avail;

  struct { u64 s, e; } spans[8];
  int nspans = 0;

  u64 end = sbase + ssize, a = sbase, best_l = 0;
  int holes = 0, mapped = 0;
  while (a < end) {
    MemoryInfo mi; u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, a))) break;
    u64 ms = mi.addr, me = mi.addr + mi.size;
    if (me <= a) break;
    if (mi.type == MemType_Unmapped) {
      u64 hs = ms < sbase ? sbase : ms, he = me > end ? end : me;
      if (he > hs) {
        if (he - hs > best_l) best_l = he - hs;
        if (holes < 8)
          debugPrintf("[oc] stack hole %d: %p .. %p (%u MB)\n",
                      holes++, (void *)hs, (void *)he, (unsigned)((he - hs) >> 20));
        u64 cs = hs < win_start ? win_start : hs;
        u64 ce = he > win_end   ? win_end   : he;
        if (ce > cs && nspans < 8) {
          spans[nspans].s = cs;
          spans[nspans].e = ce;
          nspans++;
        }
      }
    } else mapped++;
    a = me;
  }
  debugPrintf("[oc] stack scan: base=%p size=%u MB, %d holes, %d mapped spans, largest=%u MB\n",
              (void *)sbase, (unsigned)(ssize >> 20), holes, mapped, (unsigned)(best_l >> 20));
  if (nspans == 0) return NULL;

  u64 reserved_bytes = 0;
  virtmemLock();
  for (int i = 0; i < nspans; i++) {
    VirtmemReservation *rv = virtmemAddReservation((void *)spans[i].s, spans[i].e - spans[i].s);
    if (rv) reserved_bytes += (spans[i].e - spans[i].s);
  }
  virtmemUnlock();

  if (reserved_bytes < ((u64)256 * 1024 * 1024)) return NULL;
  *out_size = (size_t)avail;
  return (void *)win_start;
}

static int overcommit_setup(void *addr, size_t size, size_t so_zone,
                            void **out_addr, size_t *out_fake) {
  (void)addr; (void)size; (void)so_zone; (void)out_addr; (void)out_fake;
  g_oc_hint_map   = envIsSyscallHinted(0x2c);
  g_oc_hint_unmap = envIsSyscallHinted(0x2d);
  svcGetInfo(&g_alias_base, InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0);
  svcGetInfo(&g_alias_size, InfoType_AliasRegionSize,    CUR_PROCESS_HANDLE, 0);
  g_oc_alias_mb = (unsigned)(g_alias_size >> 20);
  svcGetInfo(&g_oc_sysres, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0);
  return 0;
}

void __libnx_initheap(void) {
  void *addr;
  size_t size = 0;
  size_t mem_available = 0, mem_used = 0;

  if (envHasHeapOverride()) {
    addr = envGetHeapOverrideAddr();
    size = envGetHeapOverrideSize();
  } else {
    svcGetInfo(&mem_available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const size_t gfx_reserve = (size_t)GFX_RESERVE_MB * 1024 * 1024;
    if (mem_available > mem_used + gfx_reserve)
      size = (mem_available - mem_used - gfx_reserve) & ~0x1FFFFF;
    if (size == 0)
      size = 0x2000000 * 16;
    Result rc = svcSetHeapSize(&addr, size);
    if (R_FAILED(rc))
      diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
  }

  const size_t MB = 1024 * 1024;
  size_t so_zone = SO_REGION_BYTES;
  if (so_zone > size / 2)
    so_zone = size / 2;

  extern char *fake_heap_start;
  extern char *fake_heap_end;

  void *oc_addr; size_t oc_fake;
  if (overcommit_setup(addr, size, so_zone, &oc_addr, &oc_fake)) {
    fake_heap_start = (char *)oc_addr;
    fake_heap_end   = (char *)oc_addr + oc_fake;
    heap_so_base    = (void *)ALIGN_MEM((uintptr_t)oc_addr + oc_fake, 0x1000);
    heap_so_limit   = so_zone;
    return;
  }

  const size_t big_align    = MMAP_ARENA_ALIGN;
  const size_t newlib_floor = 384 * MB;
  size_t arena_sz = MMAP_ARENA_RESERVE;
  size_t fake_heap_size;

  if (size > so_zone + big_align + newlib_floor + 256 * MB) {
    size_t avail = size - so_zone - big_align - newlib_floor;
    if (arena_sz > avail) arena_sz = avail & ~(big_align - 1);
    size_t usable    = size - so_zone - big_align;
    size_t arena_cap = ((usable * 30) / 100) & ~(big_align - 1);
    if (arena_sz > arena_cap) arena_sz = arena_cap;
    size_t gfx = (size_t)GFX_RESERVE_MB * MB;
    size_t body = size - so_zone - arena_sz - big_align;
    fake_heap_size = (body > gfx + newlib_floor) ? body - gfx : body;
  } else {
    fake_heap_size = (size > so_zone) ? size - so_zone : size / 2;
    arena_sz = 0;
  }

  fake_heap_start = (char *)addr;
  fake_heap_end   = (char *)addr + fake_heap_size;

  heap_so_base  = (void *)ALIGN_MEM((uintptr_t)addr + fake_heap_size, 0x1000);
  heap_so_limit = so_zone;

  if (arena_sz) {
    g_mmap_arena_base = (void *)ALIGN_MEM((uintptr_t)heap_so_base + so_zone, big_align);
    g_mmap_arena_size = arena_sz;
  }
}

static void check_syscalls(void) {
  int has_proc = (envGetOwnProcessHandle() != INVALID_HANDLE);
  int has_proc_cm = envIsSyscallHinted(0x77) && envIsSyscallHinted(0x78) && envIsSyscallHinted(0x73);
  int has_cm = envIsSyscallHinted(0x4B) && envIsSyscallHinted(0x4C);
  if (has_proc && has_proc_cm) {
    debugPrintf("[boot] code mapping: svcMapProcessCodeMemory (real process handle)\n");
    return;
  }
  if (has_cm) {
    debugPrintf("[boot] code mapping: svcCreateCodeMemory/svcControlCodeMemory fallback (Ryujinx / no process handle)\n");
    return;
  }
  if (!has_proc_cm) fatal_error("svcMapProcessCodeMemory / CodeMemory unavailable (do NOT run in Applet Mode).");
  fatal_error("Own process handle is unavailable.");
}

static void check_data(void) {
  const char *files[] = {
    LIB_UNITY,
    LIB_IL2CPP,
    "assets/bin/Data/Managed/Metadata/global-metadata.dat",
    "obb/" CS_OBB_NAME,
  };
  char path[768];
  struct stat st;
  for (unsigned i = 0; i < sizeof(files)/sizeof(*files); i++) {
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, files[i]);
    if (stat(path, &st) < 0)
      fatal_error("Missing data file:\n  %s\n\nSearched in:\n  %s\n\n"
                  "Extract libunity.so, libil2cpp.so, and assets/ from OpenBonk 0.1.45.apk,\n"
                  "and obb/" CS_OBB_NAME " from OpenBonk-v0.1.37-beta-full-apkvision.apk.",
                  files[i], DATA_ROOT);
  }
}

static int load_module(so_module *mod, const char *name) {
  char path[768];
  snprintf(path, sizeof path, "%s/%s", DATA_ROOT, name);
  if (so_load(mod, path, heap_so_base, heap_so_limit) < 0)
    return -1;
  size_t used = ALIGN_MEM(mod->load_size, 0x1000);
  heap_so_base = (char *)heap_so_base + used;
  heap_so_limit -= used;
  crx_resolve_imports(mod);
  return 0;
}

extern void mb_pgo_dump_now(const char *reason);
void cp_boot_focus(int focused);
static AppletHookCookie g_applet_cookie;
static void nx_applet_hook(AppletHookType hook, void *param) {
  (void)param;
  if (hook == AppletHookType_OnFocusState || hook == AppletHookType_OnExitRequest) {
    mb_pgo_dump_now("applet_hook");
    nx_sd_flush();
  }
  if (hook == AppletHookType_OnFocusState) {
    int focused = (appletGetFocusState() == AppletFocusState_InFocus);
    cp_boot_focus(focused);
    if (focused)
      nx_clocks_apply_game();
  }
}

static int mb_install_region_patch_rw(so_module *unity) {
  uintptr_t base = (uintptr_t)unity->load_base;
  if (!base) {
    debugPrintf("[region] ABORT: unity load_base is NULL\n");
    return 0;
  }
  for (size_t i = 0; i < MB_REGION_WORDS_N; i++) {
    const MbPatchWord *p = &MB_REGION_WORDS[i];
    uint32_t got = *(volatile uint32_t *)(base + p->off);
    if (got != p->from) {
      debugPrintf("[region] ABORT: site %u @+0x%06x expected %08x, found %08x\n",
                  (unsigned)i, p->off, p->from, got);
      return 0;
    }
  }
  for (size_t i = 0; i < MB_REGION_WORDS_N; i++) {
    const MbPatchWord *p = &MB_REGION_WORDS[i];
    *(volatile uint32_t *)(base + p->off) = p->to;
  }
  debugPrintf("[region] %u/%u sites patched: region granularity 256MB -> %dMB\n",
              (unsigned)MB_REGION_WORDS_N, (unsigned)MB_REGION_WORDS_N,
              MB_REGION_GRANULARITY_MB);

  /* ChoreographerBase::Get() @ libunity+0x90d6d8 -> return NULL (prevents
   * frame-16 stall waiting forever on Java HandlerThread Choreographer callback). */
  {
    const uintptr_t ch_off = 0x0090d6d8u;
    uint32_t g0 = *(volatile uint32_t *)(base + ch_off);
    uint32_t g1 = *(volatile uint32_t *)(base + ch_off + 4);
    if (g0 == 0xd10343ffu && g1 == 0xf90053feu) {
      *(volatile uint32_t *)(base + ch_off)     = 0xd2800000u; /* mov x0, #0 */
      *(volatile uint32_t *)(base + ch_off + 4) = 0xd65f03c0u; /* ret */
      debugPrintf("[patch] ChoreographerBase::Get() @+0x%x -> NULL\n", (unsigned)ch_off);
    } else {
      debugPrintf("[patch] ChoreographerBase::Get() SKIP (got %08x/%08x)\n", g0, g1);
    }
  }

  /* WaitVSync @ libunity+0x90d508 (branch @ +0x90d534): bypass cond_wait so
   * UnityMain doesn't stall forever when no Java Choreographer delivers vsyncs. */
  {
    const uintptr_t vs_fn = 0x0090d508u;
    const uintptr_t vs_br = 0x0090d534u;
    uint32_t g0 = *(volatile uint32_t *)(base + vs_fn);
    uint32_t gb = *(volatile uint32_t *)(base + vs_br);
    if (g0 == 0xf81d0ffeu && gb == 0x540000aau) {
      *(volatile uint32_t *)(base + vs_br) = 0x14000005u; /* b.ge +20 -> b +20 */
      debugPrintf("[patch] WaitVSync bypassed @+0x%x (b.ge -> b)\n", (unsigned)vs_br);
    } else {
      debugPrintf("[patch] WaitVSync SKIP (got %08x/%08x)\n", g0, gb);
    }
  }

  /* Redirect VSync frame-timestamp interpolation (0x8ec5d0) back to the real
   * monotonic GetTimeSinceStartup() path (0x8ec5c4) so TimeManager::SetTime
   * receives advancing wall-clock timestamps instead of a frozen VSync clock. */
  {
    volatile uint32_t *ft_src = (volatile uint32_t *)(base + 0x008ec5c4u);
    volatile uint32_t *ft_dst = (volatile uint32_t *)(base + 0x008ec5d0u);
    if (ft_src[0] == 0x97fa6e5au && ft_dst[0] == 0x1e281920u) {
      ft_dst[0] = 0x17fffffdu; /* b 0x8ec5c4 (GetTimeSinceStartup -> d8 -> 0x8ec694) */
      debugPrintf("[patch] FrameTime VSync-clock -> GetTimeSinceStartup @+0x8ec5d0\n");
    } else {
      debugPrintf("[patch] FrameTime guard mismatch @+0x8ec5c4/+0x8ec5d0: %08x %08x\n",
                  ft_src[0], ft_dst[0]);
    }
  }
  return 1;
}

int cp_boot_and_run(void);

int main(int argc, char *argv[]) {
  cp_resolve_game_root(argc, argv);
  sd2_config_load(cp_game_root());

  /* Ensure runtime dirs exist before anything touches SD. */
  const char *subdirs[] = { "logs", "files", "cache", "obb", "shader_cache" };
  for (unsigned i = 0; i < sizeof(subdirs)/sizeof(*subdirs); i++) {
    char d[600];
    snprintf(d, sizeof d, "%s/%s", DATA_ROOT, subdirs[i]);
    mkdir(d, 0777);
  }

  socketInitializeDefault();
#if defined(MB_BACKEND_DEKO3D)
  debugPrintf("[boot] === megabonk_nx v1.0.4 start (Megabonk / OpenBonk 0.1.45 / Unity 2023.2.22f1 / OpenGLES3 deko3d dkgles3) ===\n");
#elif MISIDE_USE_VULKAN
  debugPrintf("[boot] === megabonk_nx v1.0.4 start (Megabonk / OpenBonk 0.1.45 / Unity 2023.2.22f1 / Vulkan NVK) ===\n");
#else
  debugPrintf("[boot] === megabonk_nx v1.0.4 start (Megabonk / OpenBonk 0.1.45 / Unity 2023.2.22f1 / OpenGLES3 switch-mesa) ===\n");
#endif
  debugPrintf("[boot] cfg: log=%d debug=%d fps=%d vsync=%d res=%dx%d oc=%d vk_diag=%d show_fps=%d low_perf=%d lua_mods=%d\n",
              sd2_config.log, sd2_config.debug, sd2_config.fps, sd2_config.vsync,
              sd2_config.width, sd2_config.height, sd2_config.oc_mode,
              sd2_config.vk_diag, sd2_config.show_fps, sd2_config.low_perf,
              sd2_config.lua_mods);
  debugPrintf("[boot] HOS TLS guard: reserved slots %d..%d\n",
              (int)g_hos21_tls_first, (int)g_hos21_tls_last);
  cp_root_report(argc, argv);

  {
    char cwd[256] = {0};
    getcwd(cwd, sizeof cwd);
    int rc = chdir(DATA_ROOT);
    debugPrintf("[boot] cwd '%s' -> chdir(%s)=%d\n", cwd, DATA_ROOT, rc);
  }

  cpu_boost(1);
  debugPrintf("[boot] CPU boost ON (FastLoad) for module load\n");

  check_syscalls();
  debugPrintf("[boot] syscalls ok (Full RAM Title Override confirmed)\n");
#ifndef MB_BACKEND_DEKO3D
  setenv("MESA_NO_ERROR", "1", 1);
  debugPrintf("[gfx] MESA_NO_ERROR=1 enabled\n");
#else
  debugPrintf("[gfx] backend: deko3d (native Maxwell dkgles3)\n");
#endif
  nx_clocks_init();
  mb_startup_show();

  {
    extern char *fake_heap_start, *fake_heap_end;
    u64 tot = 0, used = 0;
    svcGetInfo(&tot,  InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize,  CUR_PROCESS_HANDLE, 0);
    debugPrintf("[boot] mem: newlib=%u MB, mmap arena=%u MB, phys total=%u MB used=%u MB free=%u MB\n",
                (unsigned)((fake_heap_end - fake_heap_start) >> 20),
                (unsigned)(g_mmap_arena_size >> 20),
                (unsigned)(tot >> 20), (unsigned)(used >> 20),
                (unsigned)((tot - used) >> 20));
    debugPrintf("[boot] oc_probe: alias=%u MB sysres=%u MB hint_map=%d hint_unmap=%d\n",
                g_oc_alias_mb, (unsigned)(g_oc_sysres >> 20),
                g_oc_hint_map, g_oc_hint_unmap);
  }

  {
    void *pool = NULL;
    size_t winsz = 0;
    void *win = oc_find_stack_window(OC_WINDOW_BYTES, &winsz);
    if (win && winsz) {
      pool = memalign(0x1000, OC_POOL_BYTES);
      if (pool && oc_arena_init(win, winsz, pool, OC_POOL_BYTES))
        debugPrintf("[oc] ARMED: window %u MB @ %p, pool %u MB @ %p\n",
                    (unsigned)(winsz >> 20), win, (unsigned)(OC_POOL_BYTES >> 20), pool);
      else
        debugPrintf("[oc] DISABLED: pool init failed -> heap-backed only\n");
    }
  }

  screen_width  = sd2_config.width  > 0 ? sd2_config.width  : CP_FORCE_SCREEN_W;
  screen_height = sd2_config.height > 0 ? sd2_config.height : CP_FORCE_SCREEN_H;
  debugPrintf("[gfx] mode=%s render=%dx%d\n",
              appletGetOperationMode() == AppletOperationMode_Console ? "DOCKED" : "HANDHELD",
              screen_width, screen_height);

  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_GAMECONTROLLER) < 0)
    debugPrintf("SDL_Init failed: %s\n", SDL_GetError());

  check_data();
  mb_ensure_base_apk(DATA_ROOT);

  debugPrintf("[boot] loading modules...\n");
  if (load_module(&unity_mod,  LIB_UNITY)  < 0) fatal_error("Could not load %s", LIB_UNITY);
  if (load_module(&il2cpp_mod, LIB_IL2CPP) < 0) fatal_error("Could not load %s", LIB_IL2CPP);

  if (sd2_config.lua_mods) {
    char lp[768];
    struct stat st;
    snprintf(lp, sizeof lp, "%s/%s", DATA_ROOT, LIB_LUA);
    if (stat(lp, &st) == 0) {
      if (load_module(&lua_mod, LIB_LUA) == 0) {
        g_lua_loaded = 1;
        debugPrintf("[boot] loaded optional %s (%zu KB)\n", LIB_LUA, lua_mod.load_size >> 10);
      } else {
        debugPrintf("[boot] WARNING: failed to load %s (continuing without Lua mods)\n", LIB_LUA);
      }
    }
  }

  g_il2cpp_base = (uintptr_t)il2cpp_mod.load_virtbase;
  g_il2cpp_size = il2cpp_mod.load_size;
  debugPrintf("[boot] libunity=%p (%zu KB) libil2cpp=%p (%zu KB) liblua=%p (%zu KB)\n",
              unity_mod.load_virtbase, unity_mod.load_size >> 10,
              il2cpp_mod.load_virtbase, il2cpp_mod.load_size >> 10,
              g_lua_loaded ? lua_mod.load_virtbase : NULL,
              g_lua_loaded ? (lua_mod.load_size >> 10) : 0);

  mb_install_region_patch_rw(&unity_mod);
  so_finalize(&unity_mod);  so_flush_caches(&unity_mod);
  so_finalize(&il2cpp_mod); so_flush_caches(&il2cpp_mod);
  if (g_lua_loaded) { so_finalize(&lua_mod); so_flush_caches(&lua_mod); }
  debugPrintf("[boot] modules finalized + flushed\n");

  static uint8_t main_tls[BIONIC_TLS_SIZE] __attribute__((aligned(16)));
  install_bionic_tls(main_tls);
  cp_set_main_tls(main_tls);

  so_execute_init_array(&unity_mod);
  so_execute_init_array(&il2cpp_mod);
  if (g_lua_loaded) so_execute_init_array(&lua_mod);
  so_free_temp(&unity_mod);
  so_free_temp(&il2cpp_mod);
  if (g_lua_loaded) so_free_temp(&lua_mod);
  debugPrintf("[boot] init arrays run; staging buffers freed\n");

  jni_init();
  unity_environment_init(DATA_ROOT);

  android_native_update_mode();
  android_native_input_init();
  appletHook(&g_applet_cookie, nx_applet_hook, NULL);
  install_bionic_tls(main_tls);

  {
    typedef int (*fn_jnionload)(void *, void *);
    fn_jnionload Unity_JNI_OnLoad =
        (fn_jnionload)so_try_find_addr_rx(&unity_mod, "JNI_OnLoad");
    if (!Unity_JNI_OnLoad) fatal_error("libunity JNI_OnLoad not found");
    debugPrintf("[boot] calling libunity JNI_OnLoad(fake_vm)...\n");
    int jver = Unity_JNI_OnLoad(fake_vm, NULL);
    debugPrintf("[boot] libunity JNI_OnLoad returned 0x%x\n", jver);

    fn_jnionload Il2cpp_JNI_OnLoad =
        (fn_jnionload)so_try_find_addr_rx(&il2cpp_mod, "JNI_OnLoad");
    if (Il2cpp_JNI_OnLoad) {
      int ilver = Il2cpp_JNI_OnLoad(fake_vm, NULL);
      debugPrintf("[boot] libil2cpp JNI_OnLoad returned 0x%x\n", ilver);
    }
  }

  cp_gpua_enable();
  diag_thread_register(NULL, 1);
  diag_set_name(NULL, "mb-main");
  if (sd2_config.log)
    diag_watchdog_start();

  int rc = cp_boot_and_run();

  if (sd2_config.log)
    diag_watchdog_stop();
  nx_sd_flush();
  debugPrintf("[boot] exit rc=%d\n", rc);
  wod_aaudio_shutdown();
#ifdef MB_BACKEND_DEKO3D
  { extern void dkgles_shutdown(void); dkgles_shutdown(); }
#endif
  nx_clocks_shutdown();
  SDL_Quit();
  socketExit();

  extern void NX_NORETURN __libnx_exit(int rc);
  __libnx_exit(0);
  return 0;
}
