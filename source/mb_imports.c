/* mb_imports.c -- the 8 additional UND imports needed by OpenBonk 0.1.45
 * (libunity.so +3, libmegabonk_lua.so +5) beyond the wod-nx import tables.
 *
 * Verified by tools/audit_imports.py:
 *   libunity.so:        422/425 -> 425/425 (0 missing)
 *   libil2cpp.so:       295/295 -> 295/295 (0 missing)
 *   libmegabonk_lua.so:  74/79  ->  79/79  (0 missing)
 */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "so_util.h"
#include "sd2_root.h"
#include "util.h"

struct mb_iovec {
  void  *iov_base;
  size_t iov_len;
};

/* AConfiguration_getSdkVersion -> Android 14 (API 34) */
static int32_t mb_AConfiguration_getSdkVersion(void *config) {
  (void)config;
  return 34;
}

/* __android_log_buf_write(int bufID, int prio, const char *tag, const char *text) */
static int mb_android_log_buf_write(int buf_id, int prio, const char *tag, const char *text) {
  (void)buf_id; (void)prio;
  if (text && text[0])
    debugPrintf("[unity:%s] %s\n", tag ? tag : "?", text);
  return 0;
}

/* writev implemented sequentially via write() so libunity logging/sockets work cleanly. */
static ssize_t mb_writev(int fd, const struct mb_iovec *iov, int iovcnt) {
  if (!iov || iovcnt < 0) { errno = EINVAL; return -1; }
  ssize_t total = 0;
  for (int i = 0; i < iovcnt; i++) {
    if (!iov[i].iov_base || iov[i].iov_len == 0) continue;
    ssize_t w = write(fd, iov[i].iov_base, iov[i].iov_len);
    if (w < 0) return total > 0 ? total : -1;
    total += w;
    if ((size_t)w < iov[i].iov_len) break;
  }
  return total;
}

/* system() is unavailable on Horizon OS. */
static int mb_system_stub(const char *cmd) {
  (void)cmd;
  return -1;
}

/* tmpfile()/tmpnam() placed safely under <game_root>/cache/. */
static unsigned g_tmp_seq = 0;
static char g_tmp_buf[576];

static char *mb_tmpnam(char *s) {
  char *dst = s ? s : g_tmp_buf;
  snprintf(dst, sizeof g_tmp_buf, "%s/cache/tmp_%u.bin", cp_game_root(), ++g_tmp_seq);
  return dst;
}

static FILE *mb_tmpfile(void) {
  char path[576];
  snprintf(path, sizeof path, "%s/cache/tmpf_%u.bin", cp_game_root(), ++g_tmp_seq);
  return fopen(path, "w+b");
}

DynLibFunction mb_imports[] = {
  { "AConfiguration_getSdkVersion", (uintptr_t)&mb_AConfiguration_getSdkVersion },
  { "__android_log_buf_write",      (uintptr_t)&mb_android_log_buf_write },
  { "writev",                       (uintptr_t)&mb_writev },
  { "freopen",                      (uintptr_t)&freopen },
  { "frexp",                        (uintptr_t)&frexp },
  { "system",                       (uintptr_t)&mb_system_stub },
  { "tmpfile",                      (uintptr_t)&mb_tmpfile },
  { "tmpnam",                       (uintptr_t)&mb_tmpnam },
};
const int mb_imports_num = (int)(sizeof(mb_imports) / sizeof(*mb_imports));
