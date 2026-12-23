/* mb_baseapk.c -- Auto-upgrade assets/bin/Data/boot.config and build a pure
 * ZIP_STORED (method 0) base.apk on-device on first launch.
 *
 * Unity 2023.2 ApkAddCentralDirectory requires pure STORED entries inside
 * base.apk. Generating it directly on the Switch lets users copy raw extracted
 * APK contents (libunity.so, libil2cpp.so, assets/, obb/) with no PC tools.
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include <switch.h>

#include "mb_baseapk.h"
#include "util.h"
#include "error.h"
#include "sd2_time.h"

#define MAX_APK_ENTRIES 4096
#define COPY_BUF_SIZE   (128u * 1024u)
#define MIN_VALID_APK   (10u * 1024u * 1024u)
#define MAX_CD_SIZE     (256u * 1024u)
#define ZIP_DOS_DATE    0x5421u /* 2022-01-01 */

static const char k_opt_boot_config[] =
  "gfx-disable-mt-rendering=0\n"
  "gfx-threading-mode=1\n"
  "gfx-enable-gfx-jobs=1\n"
  "wait-for-native-debugger=0\n"
  "hdr-display-enabled=0\n"
  "gc-max-time-slice=3\n"
  "androidStartInFullscreen=1\n"
  "androidRenderOutsideSafeArea=1\n"
  "build-guid=66ac488dc61f4a73a393114e8d6d5a80\n"
  "background-job-worker-count=4\n";

static inline void wr16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void wr32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint16_t rd16(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] |
         ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static void mkdir_p_parent(const char *path) {
  char tmp[768];
  snprintf(tmp, sizeof tmp, "%s", path);
  for (char *p = tmp + 1; *p; p++) {
    if (*p == '/') {
      *p = '\0';
      mkdir(tmp, 0777);
      *p = '/';
    }
  }
}

static int ensure_boot_config(const char *data_root, uint32_t *out_size) {
  char bc_path[768];
  snprintf(bc_path, sizeof bc_path, "%s/assets/bin/Data/boot.config", data_root);

  int need_write = 1;
  FILE *f = fopen(bc_path, "rb");
  if (f) {
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    if (strstr(buf, "background-job-worker-count=") &&
        strstr(buf, "gfx-threading-mode=1")) {
      need_write = 0;
    }
  }

  if (need_write) {
    mkdir_p_parent(bc_path);
    FILE *out = fopen(bc_path, "wb");
    if (!out)
      fatal_error("Cannot write boot.config:\n  %s", bc_path);
    size_t expect = sizeof(k_opt_boot_config) - 1;
    size_t wrote = fwrite(k_opt_boot_config, 1, expect, out);
    int close_rc = fclose(out);
    if (wrote != expect || close_rc != 0)
      fatal_error("Failed writing boot.config:\n  %s", bc_path);
    debugPrintf("[baseapk] updated assets/bin/Data/boot.config for MT GLES3\n");
  }

  struct stat st;
  if (stat(bc_path, &st) != 0 || st.st_size <= 0)
    fatal_error("Cannot stat boot.config:\n  %s", bc_path);
  *out_size = (uint32_t)st.st_size;
  return need_write;
}

static int is_valid_base_apk(const char *apk_path, uint32_t boot_cfg_size,
                             uint16_t *out_entries, unsigned long *out_size) {
  struct stat st;
  if (stat(apk_path, &st) != 0 || (uint64_t)st.st_size < MIN_VALID_APK)
    return 0;

  FILE *f = fopen(apk_path, "rb");
  if (!f)
    return 0;

  uint8_t eocd[22];
  if (fseeko(f, (off_t)(st.st_size - 22), SEEK_SET) != 0 ||
      fread(eocd, 1, 22, f) != 22) {
    fclose(f);
    return 0;
  }

  if (rd32(eocd) != 0x06054b50u) {
    fclose(f);
    return 0;
  }

  uint16_t cd_entries = rd16(eocd + 10);
  uint32_t cd_size    = rd32(eocd + 12);
  uint32_t cd_off     = rd32(eocd + 16);
  uint16_t cmt_len    = rd16(eocd + 20);

  if (cmt_len != 0 || cd_entries < 10 || cd_size == 0 || cd_size > MAX_CD_SIZE ||
      (uint64_t)cd_off + cd_size + 22u != (uint64_t)st.st_size) {
    fclose(f);
    return 0;
  }

  uint8_t *cd = (uint8_t *)malloc(cd_size);
  if (!cd) {
    fclose(f);
    return 0;
  }

  if (fseeko(f, (off_t)cd_off, SEEK_SET) != 0 ||
      fread(cd, 1, cd_size, f) != cd_size) {
    free(cd);
    fclose(f);
    return 0;
  }
  fclose(f);

  int has_meta = 0;
  int has_boot = 0;
  uint32_t pos = 0;
  for (uint16_t i = 0; i < cd_entries; i++) {
    if (pos + 46u > cd_size) {
      free(cd);
      return 0;
    }
    const uint8_t *hdr = cd + pos;
    if (rd32(hdr) != 0x02014b50u) {
      free(cd);
      return 0;
    }
    uint16_t method      = rd16(hdr + 10);
    uint32_t comp_size   = rd32(hdr + 20);
    uint32_t uncomp_size = rd32(hdr + 24);
    uint16_t name_len    = rd16(hdr + 28);
    uint16_t extra_len   = rd16(hdr + 30);
    uint16_t fcmt_len    = rd16(hdr + 32);
    uint32_t next_pos    = pos + 46u + name_len + extra_len + fcmt_len;
    if (method != 0 || comp_size != uncomp_size || next_pos > cd_size) {
      free(cd);
      return 0;
    }
    const char *name = (const char *)(hdr + 46u);
    static const char k_meta[] = "assets/bin/Data/Managed/Metadata/global-metadata.dat";
    static const char k_boot[] = "assets/bin/Data/boot.config";
    if (name_len == sizeof(k_meta) - 1 && memcmp(name, k_meta, name_len) == 0) {
      has_meta = 1;
    } else if (name_len == sizeof(k_boot) - 1 && memcmp(name, k_boot, name_len) == 0) {
      if (uncomp_size != boot_cfg_size) {
        free(cd);
        return 0;
      }
      has_boot = 1;
    }
    pos = next_pos;
  }

  free(cd);
  if (!has_meta || !has_boot || pos != cd_size)
    return 0;

  *out_entries = cd_entries;
  *out_size = (unsigned long)st.st_size;
  return 1;
}

typedef struct {
  char   **items;
  size_t   count;
  size_t   cap;
} PathList;

static void path_list_free(PathList *pl) {
  for (size_t i = 0; i < pl->count; i++)
    free(pl->items[i]);
  free(pl->items);
  pl->items = NULL;
  pl->count = 0;
  pl->cap = 0;
}

static void path_list_push(PathList *pl, const char *rel) {
  if (pl->count >= MAX_APK_ENTRIES)
    fatal_error("Too many files under assets/ (limit %d)", MAX_APK_ENTRIES);
  if (pl->count == pl->cap) {
    size_t ncap = pl->cap ? pl->cap * 2 : 64;
    if (ncap > MAX_APK_ENTRIES) ncap = MAX_APK_ENTRIES;
    char **nitems = (char **)realloc(pl->items, ncap * sizeof(char *));
    if (!nitems)
      fatal_error("Out of memory collecting assets/ for base.apk");
    pl->items = nitems;
    pl->cap = ncap;
  }
  size_t len = strlen(rel);
  char *dup = (char *)malloc(len + 1);
  if (!dup)
    fatal_error("Out of memory duplicating asset path");
  memcpy(dup, rel, len + 1);
  pl->items[pl->count++] = dup;
}

static int cmp_str_ptr(const void *a, const void *b) {
  const char *sa = *(const char *const *)a;
  const char *sb = *(const char *const *)b;
  return strcmp(sa, sb);
}

static int should_skip_dir(const char *rel) {
  return strcmp(rel, "assets/dexopt") == 0 ||
         strcmp(rel, "assets/openbonk-diagnostic") == 0 ||
         strcmp(rel, "assets/openbonk-migrations") == 0;
}

static int ends_with_obb(const char *name) {
  size_t len = strlen(name);
  return len >= 4 && strcasecmp(name + len - 4, ".obb") == 0;
}

static void collect_assets(const char *data_root, const char *rel_dir, PathList *pl) {
  char full_dir[768];
  snprintf(full_dir, sizeof full_dir, "%s/%s", data_root, rel_dir);
  DIR *dp = opendir(full_dir);
  if (!dp)
    return;

  struct dirent *de;
  while ((de = readdir(dp)) != NULL) {
    const char *nm = de->d_name;
    if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0')))
      continue;
    if (nm[0] == '.' && nm[1] == '_')
      continue;

    char rel[512];
    if (snprintf(rel, sizeof rel, "%s/%s", rel_dir, nm) >= (int)sizeof(rel))
      continue;

    char full[768];
    if (snprintf(full, sizeof full, "%s/%s", data_root, rel) >= (int)sizeof(full))
      continue;

    struct stat st;
    if (stat(full, &st) != 0)
      continue;

    if (S_ISDIR(st.st_mode)) {
      if (should_skip_dir(rel))
        continue;
      collect_assets(data_root, rel, pl);
    } else if (S_ISREG(st.st_mode)) {
      if (ends_with_obb(nm))
        continue;
      path_list_push(pl, rel);
    }
  }
  closedir(dp);
}

typedef struct {
  uint32_t crc;
  uint32_t size;
  uint32_t local_off;
} ApkMeta;

void mb_ensure_base_apk(const char *data_root) {
  uint32_t boot_cfg_size = 0;
  int boot_cfg_updated = ensure_boot_config(data_root, &boot_cfg_size);

  char apk_path[768];
  char tmp_path[768];
  snprintf(apk_path, sizeof apk_path, "%s/base.apk", data_root);
  snprintf(tmp_path, sizeof tmp_path, "%s/base.apk.tmp", data_root);

  if (!boot_cfg_updated) {
    uint16_t entries = 0;
    unsigned long fsz = 0;
    if (is_valid_base_apk(apk_path, boot_cfg_size, &entries, &fsz)) {
      debugPrintf("[baseapk] valid pure-STORED base.apk (%u entries, %lu B)\n",
                  (unsigned)entries, fsz);
      return;
    }
  }

  u64 t0 = armGetSystemTick();

  PathList pl = {0};
  collect_assets(data_root, "assets", &pl);
  if (pl.count < 5) {
    path_list_free(&pl);
    fatal_error("Too few files in assets/ (%u).\n"
                "Extract the assets/ folder from OpenBonk 0.1.45.apk.",
                (unsigned)pl.count);
  }
  qsort(pl.items, pl.count, sizeof(char *), cmp_str_ptr);

  ApkMeta *meta = (ApkMeta *)calloc(pl.count, sizeof(ApkMeta));
  uint8_t *copy_buf = (uint8_t *)malloc(COPY_BUF_SIZE);
  char *io_buf = (char *)malloc(COPY_BUF_SIZE);
  if (!meta || !copy_buf || !io_buf) {
    free(meta);
    free(copy_buf);
    free(io_buf);
    path_list_free(&pl);
    fatal_error("Out of memory building base.apk");
  }

  remove(tmp_path);
  FILE *out = fopen(tmp_path, "wb");
  if (!out) {
    free(meta);
    free(copy_buf);
    free(io_buf);
    path_list_free(&pl);
    fatal_error("Cannot create temporary file:\n  %s", tmp_path);
  }
  setvbuf(out, io_buf, _IOFBF, COPY_BUF_SIZE);

  for (size_t i = 0; i < pl.count; i++) {
    const char *rel = pl.items[i];
    size_t name_len = strlen(rel);
    if (name_len > 0xFFFFu) {
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("Asset path too long for ZIP: %s", rel);
    }

    char full[768];
    snprintf(full, sizeof full, "%s/%s", data_root, rel);
    FILE *in = fopen(full, "rb");
    if (!in) {
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("Cannot open asset while building base.apk:\n  %s", full);
    }

    off_t loc_off = ftello(out);
    if (loc_off < 0 || (uint64_t)loc_off > 0xFFFFFFFFu) {
      fclose(in);
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("base.apk exceeded 4 GiB ZIP limit");
    }
    meta[i].local_off = (uint32_t)loc_off;

    uint8_t lfh[30];
    memset(lfh, 0, sizeof lfh);
    wr32(lfh + 0,  0x04034b50u);
    wr16(lfh + 4,  20u);           /* version needed */
    wr16(lfh + 6,  0u);            /* flags */
    wr16(lfh + 8,  0u);            /* method: STORED */
    wr16(lfh + 10, 0u);            /* mod time */
    wr16(lfh + 12, ZIP_DOS_DATE);  /* mod date */
    wr16(lfh + 26, (uint16_t)name_len);
    wr16(lfh + 28, 0u);            /* extra len */

    if (fwrite(lfh, 1, sizeof lfh, out) != sizeof lfh ||
        fwrite(rel, 1, name_len, out) != name_len) {
      fclose(in);
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("Write error building base.apk header for:\n  %s", rel);
    }

    uint32_t crc = (uint32_t)crc32(0L, Z_NULL, 0);
    uint32_t total = 0;
    for (;;) {
      size_t r = fread(copy_buf, 1, COPY_BUF_SIZE, in);
      if (r > 0) {
        if ((uint64_t)total + r > 0xFFFFFFFFu) {
          fclose(in);
          fclose(out);
          remove(tmp_path);
          free(meta);
          free(copy_buf);
          free(io_buf);
          path_list_free(&pl);
          fatal_error("Asset exceeds 4 GiB ZIP limit:\n  %s", rel);
        }
        crc = (uint32_t)crc32(crc, copy_buf, (uInt)r);
        total += (uint32_t)r;
        if (fwrite(copy_buf, 1, r, out) != r) {
          fclose(in);
          fclose(out);
          remove(tmp_path);
          free(meta);
          free(copy_buf);
          free(io_buf);
          path_list_free(&pl);
          fatal_error("Write error building base.apk data for:\n  %s", rel);
        }
      }
      if (r < COPY_BUF_SIZE) {
        if (ferror(in)) {
          fclose(in);
          fclose(out);
          remove(tmp_path);
          free(meta);
          free(copy_buf);
          free(io_buf);
          path_list_free(&pl);
          fatal_error("Read error while packaging asset:\n  %s", rel);
        }
        break;
      }
    }
    fclose(in);

    meta[i].crc = crc;
    meta[i].size = total;

    off_t end_off = ftello(out);
    uint8_t patch[12];
    wr32(patch + 0, crc);
    wr32(patch + 4, total);
    wr32(patch + 8, total);
    if (end_off < 0 ||
        fseeko(out, loc_off + 14, SEEK_SET) != 0 ||
        fwrite(patch, 1, sizeof patch, out) != sizeof patch ||
        fseeko(out, end_off, SEEK_SET) != 0) {
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("Failed patching ZIP header for:\n  %s", rel);
    }
  }

  off_t cd_off = ftello(out);
  if (cd_off < 0 || (uint64_t)cd_off > 0xFFFFFFFFu) {
    fclose(out);
    remove(tmp_path);
    free(meta);
    free(copy_buf);
    free(io_buf);
    path_list_free(&pl);
    fatal_error("base.apk central directory offset overflow");
  }

  for (size_t i = 0; i < pl.count; i++) {
    const char *rel = pl.items[i];
    uint16_t name_len = (uint16_t)strlen(rel);
    uint8_t cdh[46];
    memset(cdh, 0, sizeof cdh);
    wr32(cdh + 0,  0x02014b50u);
    wr16(cdh + 4,  20u);             /* version made by */
    wr16(cdh + 6,  20u);             /* version needed */
    wr16(cdh + 8,  0u);              /* flags */
    wr16(cdh + 10, 0u);              /* method: STORED */
    wr16(cdh + 12, 0u);              /* mod time */
    wr16(cdh + 14, ZIP_DOS_DATE);    /* mod date */
    wr32(cdh + 16, meta[i].crc);
    wr32(cdh + 20, meta[i].size);
    wr32(cdh + 24, meta[i].size);
    wr16(cdh + 28, name_len);
    wr32(cdh + 42, meta[i].local_off);

    if (fwrite(cdh, 1, sizeof cdh, out) != sizeof cdh ||
        fwrite(rel, 1, name_len, out) != name_len) {
      fclose(out);
      remove(tmp_path);
      free(meta);
      free(copy_buf);
      free(io_buf);
      path_list_free(&pl);
      fatal_error("Write error writing base.apk central directory");
    }
  }

  off_t eocd_off = ftello(out);
  uint32_t cd_size = (uint32_t)(eocd_off - cd_off);
  uint8_t eocd[22];
  memset(eocd, 0, sizeof eocd);
  wr32(eocd + 0,  0x06054b50u);
  wr16(eocd + 8,  (uint16_t)pl.count);
  wr16(eocd + 10, (uint16_t)pl.count);
  wr32(eocd + 12, cd_size);
  wr32(eocd + 16, (uint32_t)cd_off);
  wr16(eocd + 20, 0u);

  int write_ok = (eocd_off >= cd_off && fwrite(eocd, 1, sizeof eocd, out) == sizeof eocd);
  int flush_ok = write_ok && (fflush(out) == 0) && !ferror(out);
  int close_ok = (fclose(out) == 0);
  unsigned long final_size = (unsigned long)(eocd_off + 22);
  unsigned entry_count = (unsigned)pl.count;

  free(meta);
  free(copy_buf);
  free(io_buf);
  path_list_free(&pl);

  if (!write_ok || !flush_ok || !close_ok) {
    remove(tmp_path);
    fatal_error("Failed finalizing base.apk.tmp on SD card");
  }

  remove(apk_path);
  if (rename(tmp_path, apk_path) != 0) {
    remove(tmp_path);
    fatal_error("Failed renaming base.apk.tmp -> base.apk");
  }
  fsdevCommitDevice("sdmc");

  unsigned elapsed_ms = (unsigned)(armTicksToNs(armGetSystemTick() - t0) / 1000000ull);
  debugPrintf("[baseapk] built pure-STORED base.apk (%u entries, %lu B) in %u ms\n",
              entry_count, final_size, elapsed_ms);
}
