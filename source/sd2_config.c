/* sd2_config.c -- user settings read from config.txt next to megabonk_nx.nro. */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sd2_config.h"

Sd2Config sd2_config = {
  .log          = 0,
  .debug        = 0,
  .fps          = 60,
  .vsync        = 0,
  .width        = 1072,
  .height       = 603,
  .oc_mode      = WOD_OC_STOCK,
  .vk_diag      = 0,
  .trace_files  = 0,
  .show_fps     = 1,
  .low_perf     = 0,
  .lua_mods     = 1,
  .cursor_speed = 12.0f,
  .game_cursor  = 0,
};

static const char DEFAULT_TEXT[] =
  "# megabonk_nx (Megabonk / OpenBonk 0.1.45) settings. Lines starting with # are ignored.\n"
  "#\n"
  "# Logging to logs/megabonk_nx.log, logs/perf.log, logs/stall.log (0=release/off, 1=on; logs/crash.log always writes on crash)\n"
  "log=0\n"
  "# Verbose debug trace (JNI/OpenBonk/boot/FS details) (0=release/off, 1=on)\n"
  "debug=0\n"
  "# Target frame rate: 60 or 30\n"
  "fps=60\n"
  "# VSync (1=on, 0=off; set 0 to remove 20/30 FPS VSync staircase)\n"
  "vsync=0\n"
  "# Render resolution (default 1072x603; alternatives: 1280x720, 1152x648, 960x540)\n"
  "width=1072\n"
  "height=603\n"
  "# Clock profile: stock (default), mild (1224 CPU / 460.8 GPU), high (1581 CPU / 768 GPU)\n"
  "oc_mode=stock\n"
  "# Extra Vulkan bridge diagnostics (0=off, 1=on)\n"
  "vk_diag=0\n"
  "# Extra file I/O tracing (0=off, 1=on)\n"
  "trace_files=0\n"
  "# Built-in OpenGLES3 FPS counter (top-left, no background; toggle L+R+Minus)\n"
  "show_fps=1\n"
  "# OpenBonk low_performance_mode hint (0=off, 1=on; forces 480p internal cap)\n"
  "low_perf=0\n"
  "# Load libmegabonk_lua.so for local Lua mods (1=on, 0=off)\n"
  "lua_mods=1\n";

void sd2_config_load(const char *root) {
  char path[600];
  snprintf(path, sizeof path, "%s/config.txt", root);

  FILE *f = fopen(path, "r");
  if (!f) {
    f = fopen(path, "w");
    if (f) {
      fputs(DEFAULT_TEXT, f);
      fclose(f);
    }
    return;
  }

  char line[160];
  while (fgets(line, sizeof line, f)) {
    int i;
    char s[64];
    if (line[0] == '#' || line[0] == '\r' || line[0] == '\n')
      continue;
    if (sscanf(line, "log=%d", &i) == 1)
      sd2_config.log = i != 0;
    else if (sscanf(line, "debug=%d", &i) == 1)
      sd2_config.debug = i != 0;
    else if (sscanf(line, "fps=%d", &i) == 1)
      sd2_config.fps = (i == 30) ? 30 : 60;
    else if (sscanf(line, "vsync=%d", &i) == 1)
      sd2_config.vsync = i != 0;
    else if (sscanf(line, "width=%d", &i) == 1 && i >= 640 && i <= 1920)
      sd2_config.width = i;
    else if (sscanf(line, "height=%d", &i) == 1 && i >= 360 && i <= 1080)
      sd2_config.height = i;
    else if (sscanf(line, "oc_mode=%63s", s) == 1) {
      if (strcasecmp(s, "mild") == 0) sd2_config.oc_mode = WOD_OC_MILD;
      else if (strcasecmp(s, "high") == 0) sd2_config.oc_mode = WOD_OC_HIGH;
      else sd2_config.oc_mode = WOD_OC_STOCK;
    }
    else if (sscanf(line, "vk_diag=%d", &i) == 1)
      sd2_config.vk_diag = i != 0;
    else if (sscanf(line, "trace_files=%d", &i) == 1)
      sd2_config.trace_files = i != 0;
    else if (sscanf(line, "show_fps=%d", &i) == 1)
      sd2_config.show_fps = i != 0;
    else if (sscanf(line, "low_perf=%d", &i) == 1)
      sd2_config.low_perf = i != 0;
    else if (sscanf(line, "lua_mods=%d", &i) == 1)
      sd2_config.lua_mods = i != 0;
  }
  fclose(f);
}
