/* config.h -- megabonk_nx (Megabonk / OpenBonk 0.1.45) Nintendo Switch configuration. */
#ifndef __CONFIG_H__
#define __CONFIG_H__

/* Newlib heap for engine / il2cpp managed heaps. */
#define MEMORY_MB 768

/* Graphics-driver headroom, held back from newlib heap for Mesa 26.2.4 NVK. */
#define GFX_RESERVE_MB 192u

/* mmap arena & overcommit sizing (matches MB_REGION_GRANULARITY_MB = 64) */
#define MMAP_ARENA_ALIGN    ((size_t)64 * 1024 * 1024)
#define MMAP_ARENA_RESERVE  ((size_t)64 * 1024 * 1024)
#define OC_WINDOW_BYTES     ((size_t)2048 * 1024 * 1024)
#define OC_POOL_BYTES       ((size_t) 672 * 1024 * 1024)
#define MMAP_VIRT_RESERVE   ((size_t)6144 * 1024 * 1024)
#define OVERCOMMIT_HEAP_MB  608u

/* OpenBonk 0.1.45 APK identity + APKVision v0.1.37 OBB versionCode=39 match.
 * Note: OBB SHA-256 (5e57197c...) is byte-identical between v0.1.37 and 0.1.45 target. */
#define CS_PACKAGE       "com.megabonk.nativeport.splittest"
#define CS_VERSION_NAME  "0.1.45-beta"
#define CS_VERSION_CODE  39
#define CS_APP_GUID      "242680f0-8a23-4f8b-87ec-fe6838b0a882"
#define CS_OBB_NAME      "main.39.com.megabonk.nativeport.splittest.obb"

#define LOG_NAME         "sdmc:/switch/megabonk_nx/logs/megabonk_nx.log"
#define GAME_HOME        "sdmc:/switch/megabonk_nx"

/* OpenBonk 0.1.45 BuildSettings m_GraphicsAPIs = [21, 11] (Vulkan primary, GLES3 secondary).
 * Use switch-mesa OpenGL ES 3 so both Ryujinx Canary and real Switch render natively. */
#define MISIDE_USE_VULKAN 0

/* Enable IL2CPP Boehm GC (incremental with gc-max-time-slice=3 in boot.config).
 * Leaving it disabled leaks ~33 MB/min during combat until GC_generic_malloc_inner
 * returns NULL and il2cpp_array_new_specific faults at libil2cpp.so+0x17f6284.
 * Stop-the-world is handled by the 8-guard-verified pthread_kill_gc bridge. */
#define CP_DISABLE_IL2CPP_GC 0

#define CP_STUB_RENDERING_REFRESH 0
#define CP_BUTTON_MAP_UNITY_ORDER 1
#define CP_STICK_Y_INVERT 1

#define CP_AUDIO_PERIOD_FRAMES 256
#define CP_AUDIO_UPFRONT_BUFFERS 0
#define CP_AUDIO_FRAMES_PER_BUFFER 64
#define CP_AUDIO_CALLBACK_FRAMES 1024
#define CP_AUDIO_DEVICE_RATE 48000
#define CP_PATCH_FMOD_BUFFER_GEOMETRY 0

#define CP_ENABLE_POINTER_INPUT 0
#define CP_VIDEO 0
#define CP_VIDEO_MAX_W 1280
#define CP_VIDEO_MAX_H 720
#define CP_VIDEO_DECODE_THREADS 1

#define DEBUG_LOG 1
#define TRACE_IO   0
#define TRACE_MMAP 0

/* Default render resolution: 1072x603 (configurable in config.txt: 1280x720, 1152x648, 1072x603, 960x540). */
#define CP_FORCE_SCREEN_W  1072
#define CP_FORCE_SCREEN_H  603
#define CP_DOCKED_SCREEN_W 1072
#define CP_DOCKED_SCREEN_H 603

extern int screen_width;
extern int screen_height;

#endif
