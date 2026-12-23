/* sd2_root.c -- resolve megabonk_nx data root at runtime (argv[0] first). */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "config.h"
#include "sd2_root.h"

static char g_root[512] = GAME_HOME;
static char g_log[576]  = LOG_NAME;
static int  g_resolved;

const char *cp_game_root(void) { return g_root; }
const char *cp_log_path(void)  { return g_log; }

static int has_libunity(const char *dir) {
  char p[600];
  struct stat st;
  snprintf(p, sizeof p, "%s/libunity.so", dir);
  return stat(p, &st) == 0;
}

static void adopt(const char *dir) {
  char logdir[576];
  snprintf(g_root, sizeof g_root, "%s", dir);
  size_t n = strlen(g_root);
  while (n > 1 && g_root[n - 1] == '/' && g_root[n - 2] != ':')
    g_root[--n] = '\0';
  snprintf(logdir, sizeof logdir, "%s/logs", g_root);
  mkdir(logdir, 0777);
  snprintf(g_log, sizeof g_log, "%s/logs/megabonk_nx.log", g_root);
}

static const char *const CANDIDATES[] = {
  "sdmc:/switch/megabonk_nx",
  "sdmc:/switch/Megabonk",
  "sdmc:/switch/megabonk",
  "sdmc:/megabonk_nx",
  "sdmc:/switch",
  ".",
};

const char *cp_resolve_game_root(int argc, char **argv) {
  if (g_resolved)
    return g_root;
  g_resolved = 1;

  if (argc > 0 && argv && argv[0] && argv[0][0]) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s", argv[0]);
    char *slash = strrchr(dir, '/');
    if (slash) {
      *slash = '\0';
      if (dir[0] && has_libunity(dir)) {
        adopt(dir);
        return g_root;
      }
    }
  }

  for (unsigned i = 0; i < sizeof(CANDIDATES) / sizeof(*CANDIDATES); i++) {
    if (has_libunity(CANDIDATES[i])) {
      adopt(CANDIDATES[i]);
      return g_root;
    }
  }

  return g_root;
}

void cp_root_report(int argc, char **argv) {
  extern int debugPrintf(char *text, ...);
  debugPrintf("[root] argv[0]=%s\n",
              (argc > 0 && argv && argv[0]) ? argv[0] : "(none)");
  debugPrintf("[root] data root = %s%s\n", g_root,
              has_libunity(g_root) ? "" : "   <-- libunity.so NOT found here");
  debugPrintf("[root] log        = %s\n", g_log);
}
