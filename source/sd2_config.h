/* sd2_config.h -- user settings read from config.txt next to megabonk_nx.nro. */
#ifndef SD2_CONFIG_H
#define SD2_CONFIG_H

enum {
  WOD_OC_STOCK = 0,
  WOD_OC_MILD  = 1,
  WOD_OC_HIGH  = 2,
};

typedef struct {
  int   log;            /* 1 writes logs/megabonk_nx.log, logs/perf.log, logs/crash.log */
  int   debug;          /* 1 enables verbose JNI/OpenBonk/boot trace logging */
  int   fps;            /* 60 or 30 */
  int   framegen;       /* 0=off, 1=balanced, 2=performance */
  int   vsync;          /* 1=VSync on, 0=off (avoids 20/30 FPS staircase) */
  int   width;          /* render width  (default 1280; can try 1152 or 960) */
  int   height;         /* render height (default 720;  can try 648 or 540) */
  int   oc_mode;        /* WOD_OC_STOCK (0), WOD_OC_MILD (1), WOD_OC_HIGH (2) */
  int   vk_diag;        /* 1 enables verbose Vulkan bridge logging */
  int   trace_files;    /* 1 enables extra file I/O tracing */
  int   show_fps;       /* 1 draws built-in OpenGLES3 FPS counter (L+R+Minus toggles) */
  int   low_perf;       /* 1 enables OpenBonk low_performance_mode */
  int   lua_mods;       /* 1 loads libmegabonk_lua.so if present */
  float cursor_speed;
  int   game_cursor;
} Sd2Config;

extern Sd2Config sd2_config;

/* Reads <root>/config.txt, writing a commented default when it is missing. */
void sd2_config_load(const char *root);
int sd2_config_save_framegen(const char *root, int mode);

#endif /* SD2_CONFIG_H */
