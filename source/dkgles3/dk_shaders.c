/* dk_shaders.c -- Offline DKPK (.dksh) shader loader, FNV-1a lookup & uniforms. */
#include "dk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../config.h"
#include "../libc_shim.h"
#include "../sd2_root.h"
#include "../util.h"

static inline void debug_log_commit(void) { debug_log_flush(); }

typedef struct {
  char     magic[4];
  uint32_t version;
  uint32_t num_entries;
  uint32_t reserved;
} DkpkHeader;

typedef struct {
  uint32_t magic;
  uint32_t header_sz;
  uint32_t control_sz;
  uint32_t code_sz;
  uint32_t programs_off;
  uint32_t num_programs;
} DkshHdr;

static uint64_t fnv1a_64(const char *s, size_t n) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < n; i++) {
    h ^= (uint8_t)s[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static int restore_world_icon_instancing_layout(DkPackEntry *entry) {
  /* The v3 pack flattens this shader's struct array into a single vec4 member.
   * Its compiled std140 layout has 16 instances, each with two vec4[4] matrices. */
  if (entry->stage != 0 ||
      (entry->hash != 0xf90318b66ff8fb60ULL && entry->hash != 0x2838fe0ea2ddadeeULL) ||
      entry->num_ubo_blocks != 1 || entry->ubo_blocks[0].size != 16 ||
      entry->num_ubo_members != 1 ||
      strcmp(entry->ubo_blocks[0].name, "UnityInstancing_PerDraw0") != 0 ||
      strcmp(entry->ubo_members[0].name, "unity_Builtins0Array") != 0)
    return 1;

  enum { instance_count = 16, matrix_bytes = 64, instance_bytes = 2 * matrix_bytes };
  DkPackUboMember *members = calloc(instance_count * 2, sizeof(*members));
  if (!members)
    return 0;

  for (unsigned i = 0; i < instance_count; ++i) {
    DkPackUboMember *object_to_world = &members[i * 2];
    snprintf(object_to_world->name, sizeof(object_to_world->name),
             "unity_Builtins0Array[%u].hlslcc_mtx4x4unity_ObjectToWorldArray", i);
    object_to_world->offset = i * instance_bytes;
    object_to_world->count = 4;
    object_to_world->stride = 16;
    object_to_world->gl_type = GL_FLOAT_VEC4;

    DkPackUboMember *world_to_object = object_to_world + 1;
    *world_to_object = *object_to_world;
    snprintf(world_to_object->name, sizeof(world_to_object->name),
             "unity_Builtins0Array[%u].hlslcc_mtx4x4unity_WorldToObjectArray", i);
    world_to_object->offset += matrix_bytes;
  }

  free(entry->ubo_members);
  entry->ubo_members = members;
  entry->num_ubo_members = instance_count * 2;
  entry->ubo_blocks[0].size = instance_count * instance_bytes;
  return 1;
}

static inline uint32_t align_up32(uint32_t v, uint32_t a) {
  return (v + a - 1u) & ~(a - 1u);
}

static uint64_t pack_ht_key(uint64_t hash, uint32_t stage) {
  uint64_t k = hash ^ ((uint64_t)stage * 0x9E3779B97F4A7C15ULL);
  k ^= k >> 33;
  k *= 0xFF51AFD7ED558CCDULL;
  k ^= k >> 33;
  return k;
}

static void pack_ht_insert(int idx, uint64_t hash, uint32_t stage) {
  if (!g_dk.pack_ht || g_dk.pack_ht_mask == 0) return;
  uint32_t slot = (uint32_t)pack_ht_key(hash, stage) & g_dk.pack_ht_mask;
  for (uint32_t p = 0; p <= g_dk.pack_ht_mask; p++) {
    uint32_t cur = (slot + p) & g_dk.pack_ht_mask;
    if (g_dk.pack_ht[cur] == 0) {
      g_dk.pack_ht[cur] = idx + 1;
      return;
    }
  }
}

static void upload_shader_from_mem(DkPackEntry *e, const uint8_t *dksh, uint32_t dksh_sz) {
  if (!e || e->uploaded || e->load_failed || !dksh || dksh_sz < sizeof(DkshHdr)) return;
  DkshHdr shh;
  memcpy(&shh, dksh, sizeof(shh));
  uint32_t code_off = align_up32(g_dk.code_head, DK_SHADER_CODE_ALIGNMENT);
  if (code_off + shh.code_sz + DK_SHADER_CODE_UNUSABLE_SIZE <= g_dk.pool_code.total_size &&
      shh.control_sz + shh.code_sz <= dksh_sz) {
    memcpy((uint8_t *)g_dk.pool_code.cpu_base + code_off, dksh + shh.control_sz, shh.code_sz);
    DkShaderMaker sm;
    dkShaderMakerDefaults(&sm, g_dk.pool_code.mem, code_off);
    sm.control = dksh;
    sm.programId = 0;
    dkShaderInitialize(&e->dk_shader, &sm);
    if (dkShaderIsValid(&e->dk_shader)) {
      e->uploaded = 1;
      e->valid = 1;
      g_dk.code_dirty = 1;
      g_dk.code_head = code_off + align_up32(shh.code_sz, DK_SHADER_CODE_ALIGNMENT);
    } else {
      e->load_failed = 1;
    }
  } else {
    static int n_full;
    if (n_full < 4) {
      n_full++;
      debugPrintf("[dkgles3] ERROR: pool_code FULL (%u/%u KB) for sh=%016llx sz=%u\n",
                  g_dk.code_head >> 10, g_dk.pool_code.total_size >> 10,
                  (unsigned long long)e->hash, shh.code_sz);
    }
    e->load_failed = 1;
  }
}

void dkgles_ensure_shader_uploaded(DkPackEntry *e) {
  if (!e || e->uploaded || e->load_failed || e->dksh_size == 0 || !g_dk.pack_path[0]) return;
  FILE *f = (FILE *)g_dk.pack_fp;
  int opened_tmp = 0;
  if (!f) {
    f = fopen_fake(g_dk.pack_path, "rb");
    if (!f) { e->load_failed = 1; return; }
    opened_tmp = 1;
  }
  if (fseek(f, (long)e->dksh_file_off, SEEK_SET) != 0) {
    if (opened_tmp) fclose_fake(f);
    e->load_failed = 1;
    return;
  }
  uint8_t *dksh = (uint8_t *)malloc(e->dksh_size);
  if (!dksh || fread(dksh, 1, e->dksh_size, f) != e->dksh_size) {
    free(dksh);
    if (opened_tmp) fclose_fake(f);
    e->load_failed = 1;
    return;
  }
  if (opened_tmp) fclose_fake(f);
  upload_shader_from_mem(e, dksh, e->dksh_size);
  free(dksh);
}

void dkgles_load_shader_pack(void) {
  uint64_t t0_tick = armGetSystemTick();
  char path[600];
  snprintf(path, sizeof path, "%s/shaders.dkpack", cp_game_root());
  FILE *f = fopen_fake(path, "rb");
  if (!f) {
    debugPrintf("[dkgles3] WARNING: missing %s (run tools/build_mb_dksh_pack.py)\n", path);
    return;
  }
  fseek(f, 0, SEEK_END);
  long fsz_l = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (fsz_l < (long)sizeof(DkpkHeader)) {
    debugPrintf("[dkgles3] ERROR: shaders.dkpack too small (%ld bytes)\n", fsz_l);
    fclose_fake(f);
    return;
  }
  size_t fsz = (size_t)fsz_l;
  uint8_t *buf = (uint8_t *)malloc(fsz);
  if (!buf) {
    debugPrintf("[dkgles3] ERROR: OOM reading shaders.dkpack (%zu bytes)\n", fsz);
    fclose_fake(f);
    return;
  }
  /* Single sequential bulk read (1 MB chunks) — avoids 300k tiny fsdev IPCs! */
  size_t got = 0;
  const size_t chunk = 1024u * 1024u;
  while (got < fsz) {
    size_t want = (fsz - got > chunk) ? chunk : (fsz - got);
    size_t r = fread(buf + got, 1, want, f);
    if (r == 0) break;
    got += r;
  }
  if (got != fsz) {
    debugPrintf("[dkgles3] ERROR: short read shaders.dkpack (%zu/%zu bytes)\n", got, fsz);
    free(buf);
    fclose_fake(f);
    return;
  }

  DkpkHeader hdr;
  memcpy(&hdr, buf, sizeof(hdr));
  if (memcmp(hdr.magic, "DKPK", 4) != 0 || (hdr.version != 1 && hdr.version != 2 && hdr.version != 3)) {
    debugPrintf("[dkgles3] ERROR: invalid DKPK header in %s (ver=%u)\n", path, hdr.version);
    free(buf);
    fclose_fake(f);
    return;
  }
  snprintf(g_dk.pack_path, sizeof(g_dk.pack_path), "%s", path);
  g_dk.pack_version = (int)hdr.version;
  if (g_dk.pack_fp) fclose_fake((FILE *)g_dk.pack_fp);
  g_dk.pack_fp = f;
  setvbuf(f, NULL, _IOFBF, 16 * 1024);

  if (g_dk.pack_entries) {
    for (int i = 0; i < g_dk.num_pack; i++) {
      free(g_dk.pack_entries[i].ubo_members);
    }
  }
  free(g_dk.pack_entries);
  free(g_dk.pack_ht);
  g_dk.pack_entries = NULL;
  g_dk.pack_ht = NULL;
  g_dk.pack_cap = 0;
  g_dk.num_pack = 0;
  g_dk.pack_ht_mask = 0;
  g_dk.code_head = 0;

  if (hdr.num_entries == 0) {
    free(buf);
    return;
  }

  g_dk.pack_entries = (DkPackEntry *)calloc(hdr.num_entries, sizeof(DkPackEntry));
  uint32_t ht_sz = 64u;
  while (ht_sz < hdr.num_entries * 2u) ht_sz <<= 1;
  g_dk.pack_ht = (int *)calloc(ht_sz, sizeof(int));
  if (!g_dk.pack_entries || !g_dk.pack_ht) {
    debugPrintf("[dkgles3] ERROR: OOM allocating shader pack (%u entries)\n", hdr.num_entries);
    free(g_dk.pack_entries);
    free(g_dk.pack_ht);
    g_dk.pack_entries = NULL;
    g_dk.pack_ht = NULL;
    free(buf);
    return;
  }
  g_dk.pack_cap = (int)hdr.num_entries;
  g_dk.pack_ht_mask = ht_sz - 1u;

  size_t pos = sizeof(hdr);
  for (uint32_t i = 0; i < hdr.num_entries && g_dk.num_pack < g_dk.pack_cap; i++) {
    uint64_t e_hash = 0;
    uint32_t e_stage = 0, e_ubo_sz = 0, e_na = 0, e_nu = 0, e_ns = 0, e_nb = 0, e_nm = 0, e_dksh_sz = 0;
    if (hdr.version == 3) {
      struct __attribute__((packed)) {
        uint64_t hash;
        uint32_t stage;
        uint32_t ubo_size;
        uint32_t num_attribs;
        uint32_t num_uniforms;
        uint32_t num_samplers;
        uint32_t num_ubo_blocks;
        uint32_t num_ubo_members;
        uint32_t dksh_size;
      } eh3;
      _Static_assert(sizeof(eh3) == 40, "DKPK v3 entry header must be 40 bytes");
      if (pos + sizeof(eh3) > fsz) break;
      memcpy(&eh3, buf + pos, sizeof(eh3));
      pos += sizeof(eh3);
      e_hash = eh3.hash; e_stage = eh3.stage; e_ubo_sz = eh3.ubo_size;
      e_na = eh3.num_attribs; e_nu = eh3.num_uniforms; e_ns = eh3.num_samplers;
      e_nb = eh3.num_ubo_blocks; e_nm = eh3.num_ubo_members; e_dksh_sz = eh3.dksh_size;
    } else if (hdr.version == 2) {
      struct __attribute__((packed)) {
        uint64_t hash;
        uint32_t stage;
        uint32_t ubo_size;
        uint32_t num_attribs;
        uint32_t num_uniforms;
        uint32_t num_samplers;
        uint32_t num_ubo_blocks;
        uint32_t dksh_size;
      } eh2;
      _Static_assert(sizeof(eh2) == 36, "DKPK v2 entry header must be 36 bytes");
      if (pos + sizeof(eh2) > fsz) break;
      memcpy(&eh2, buf + pos, sizeof(eh2));
      pos += sizeof(eh2);
      e_hash = eh2.hash; e_stage = eh2.stage; e_ubo_sz = eh2.ubo_size;
      e_na = eh2.num_attribs; e_nu = eh2.num_uniforms; e_ns = eh2.num_samplers;
      e_nb = eh2.num_ubo_blocks; e_nm = 0; e_dksh_sz = eh2.dksh_size;
    } else {
      struct __attribute__((packed)) {
        uint64_t hash;
        uint32_t stage;
        uint32_t ubo_size;
        uint32_t num_attribs;
        uint32_t num_uniforms;
        uint32_t num_samplers;
        uint32_t dksh_size;
      } eh1;
      _Static_assert(sizeof(eh1) == 32, "DKPK v1 entry header must be 32 bytes");
      if (pos + sizeof(eh1) > fsz) break;
      memcpy(&eh1, buf + pos, sizeof(eh1));
      pos += sizeof(eh1);
      e_hash = eh1.hash; e_stage = eh1.stage; e_ubo_sz = eh1.ubo_size;
      e_na = eh1.num_attribs; e_nu = eh1.num_uniforms; e_ns = eh1.num_samplers;
      e_nb = 0; e_nm = 0; e_dksh_sz = eh1.dksh_size;
    }

    DkPackEntry *e = &g_dk.pack_entries[g_dk.num_pack];
    memset(e, 0, sizeof(*e));
    e->hash = e_hash;
    e->stage = e_stage;
    e->ubo_size = e_ubo_sz;
    e->num_attribs = (e_na < DK_MAX_ATTRS_PER_SH) ? e_na : DK_MAX_ATTRS_PER_SH;
    e->num_uniforms = (e_nu < DK_MAX_UNIFORMS_PER_SH) ? e_nu : DK_MAX_UNIFORMS_PER_SH;
    e->num_samplers = (e_ns < DK_MAX_SAMPLERS_PER_SH) ? e_ns : DK_MAX_SAMPLERS_PER_SH;
    e->num_ubo_blocks = (e_nb < DK_MAX_UBO_BLOCKS_PER_SH) ? e_nb : DK_MAX_UBO_BLOCKS_PER_SH;

    for (uint32_t a = 0; a < e_na; a++) {
      if (pos + 72 > fsz) break;
      if (a < DK_MAX_ATTRS_PER_SH) {
        memcpy(e->attribs[a].name, buf + pos, 64);
        memcpy(&e->attribs[a].loc, buf + pos + 64, 4);
        memcpy(&e->attribs[a].gl_type, buf + pos + 68, 4);
      }
      pos += 72;
    }
    for (uint32_t u = 0; u < e_nu; u++) {
      if (pos + 80 > fsz) break;
      if (u < DK_MAX_UNIFORMS_PER_SH) {
        memcpy(e->uniforms[u].name, buf + pos, 64);
        memcpy(&e->uniforms[u].offset, buf + pos + 64, 4);
        memcpy(&e->uniforms[u].count, buf + pos + 68, 4);
        memcpy(&e->uniforms[u].stride, buf + pos + 72, 4);
        memcpy(&e->uniforms[u].gl_type, buf + pos + 76, 4);
      }
      pos += 80;
    }
    for (uint32_t s = 0; s < e_ns; s++) {
      if (pos + 72 > fsz) break;
      if (s < DK_MAX_SAMPLERS_PER_SH) {
        memcpy(e->samplers[s].name, buf + pos, 64);
        memcpy(&e->samplers[s].binding, buf + pos + 64, 4);
        memcpy(&e->samplers[s].gl_type, buf + pos + 68, 4);
      }
      pos += 72;
    }
    for (uint32_t b = 0; b < e_nb; b++) {
      if (pos + 76 > fsz) break;
      if (b < DK_MAX_UBO_BLOCKS_PER_SH) {
        memcpy(e->ubo_blocks[b].name, buf + pos, 64);
        memcpy(&e->ubo_blocks[b].dk_slot, buf + pos + 64, 4);
        memcpy(&e->ubo_blocks[b].gl_binding, buf + pos + 68, 4);
        memcpy(&e->ubo_blocks[b].size, buf + pos + 72, 4);
      }
      pos += 76;
    }
    if (e_nm > 0) {
      e->ubo_members = (DkPackUboMember *)calloc(e_nm, sizeof(DkPackUboMember));
      uint32_t stored = 0;
      for (uint32_t m = 0; m < e_nm; m++) {
        if (pos + 84 > fsz) break;
        if (e->ubo_members) {
          memcpy(e->ubo_members[m].name, buf + pos, 64);
          e->ubo_members[m].name[63] = '\0';
          memcpy(&e->ubo_members[m].block_idx, buf + pos + 64, 4);
          memcpy(&e->ubo_members[m].offset, buf + pos + 68, 4);
          memcpy(&e->ubo_members[m].count, buf + pos + 72, 4);
          memcpy(&e->ubo_members[m].stride, buf + pos + 76, 4);
          memcpy(&e->ubo_members[m].gl_type, buf + pos + 80, 4);
          stored++;
        }
        pos += 84;
      }
      e->num_ubo_members = stored;
    }

    if (pos + e_dksh_sz > fsz) break;
    e->dksh_file_off = (uint64_t)pos;
    e->dksh_size = e_dksh_sz;
    e->valid = 1;
    e->uploaded = 0;

    pos = (pos + e_dksh_sz + 7u) & ~(size_t)7u;
    if (!restore_world_icon_instancing_layout(e)) {
      free(e->ubo_members);
      continue;
    }

    if (e->hash == 0 && e->stage == 0) g_dk.fallback_vs = e;
    if (e->hash == 1 && e->stage == 4) g_dk.fallback_fs = e;
    pack_ht_insert(g_dk.num_pack, e->hash, e->stage);
    g_dk.num_pack++;
  }

  /* Eagerly upload fallback VS/FS straight from RAM buffer */
  if (g_dk.fallback_vs)
    upload_shader_from_mem((DkPackEntry *)g_dk.fallback_vs,
                           buf + g_dk.fallback_vs->dksh_file_off,
                           g_dk.fallback_vs->dksh_size);
  if (g_dk.fallback_fs)
    upload_shader_from_mem((DkPackEntry *)g_dk.fallback_fs,
                           buf + g_dk.fallback_fs->dksh_file_off,
                           g_dk.fallback_fs->dksh_size);
  free(buf);

  uint64_t ms = armTicksToNs(armGetSystemTick() - t0_tick) / 1000000ULL;
  debugPrintf("[dkgles3] indexed %d/%u DKPKv%u shaders in %llu ms (bulk RAM parse, lazy upload, code pool=%u MB, ht=%u)\n",
              g_dk.num_pack, hdr.num_entries, hdr.version,
              (unsigned long long)ms,
              g_dk.pool_code.total_size >> 20,
              g_dk.pack_ht_mask + 1u);
}

static const DkPackEntry *find_pack_shader(uint64_t hash, GLenum gl_type) {
  if (!g_dk.pack_entries || !g_dk.pack_ht || g_dk.pack_ht_mask == 0) return NULL;
  uint32_t stage = (gl_type == GL_VERTEX_SHADER) ? 0u : 4u;
  uint32_t slot = (uint32_t)pack_ht_key(hash, stage) & g_dk.pack_ht_mask;
  for (uint32_t p = 0; p <= g_dk.pack_ht_mask; p++) {
    int ent = g_dk.pack_ht[(slot + p) & g_dk.pack_ht_mask];
    if (ent == 0) return NULL;
    const DkPackEntry *e = &g_dk.pack_entries[ent - 1];
    if (e->hash == hash && e->stage == stage)
      return e;
  }
  return NULL;
}

static void dump_missing_shader(uint64_t hash, GLenum type, const char *src, size_t len) {
  g_dk.miss_shader_count++;
  const char *ext = (type == GL_VERTEX_SHADER) ? "vs" : "fs";
  const char *tn = (type == GL_VERTEX_SHADER) ? "VERTEX" : "FRAGMENT";
  char dir[580];
  snprintf(dir, sizeof dir, "%s/logs/shaders", cp_game_root());
  mkdir(dir, 0777);
  char p[640];
  snprintf(p, sizeof p, "%s/sh_%016llx_%s.glsl",
           dir, (unsigned long long)hash, ext);
  FILE *f = fopen_fake(p, "wb");
  if (f) {
    fprintf(f, "// type: %s\n// hash: %016llx\n// len: %zu\n", tn, (unsigned long long)hash, len);
    fwrite(src, 1, len, f);
    fclose_fake(f);
    debug_log_commit();
  }
  debugPrintf("[dkgles3] MISS shader %016llx (%s len=%zu) -> dumped to %s\n",
              (unsigned long long)hash, ext, len, p);
}

/* ---- Shader API -------------------------------------------------------- */
GLuint dk_glCreateShader(GLenum type) {
  for (int i = 1; i < DK_MAX_SHADERS; i++) {
    if (!g_dk.shaders[i].used) {
      memset(&g_dk.shaders[i], 0, sizeof(g_dk.shaders[i]));
      g_dk.shaders[i].used = 1;
      g_dk.shaders[i].type = type;
      return (GLuint)i;
    }
  }
  return 0;
}

void dk_glShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length) {
  if (shader == 0 || shader >= DK_MAX_SHADERS || !g_dk.shaders[shader].used) return;
  if (!string || count <= 0) return;
  size_t total = 0;
  for (GLsizei i = 0; i < count; i++) {
    if (!string[i]) continue;
    total += (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
  }
  char *buf = (char *)malloc(total + 1);
  if (!buf) return;
  size_t pos = 0;
  for (GLsizei i = 0; i < count; i++) {
    if (!string[i]) continue;
    size_t l = (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
    memcpy(buf + pos, string[i], l);
    pos += l;
  }
  buf[pos] = '\0';
  DkGlesShader *sh = &g_dk.shaders[shader];
  free(sh->src);
  sh->src = buf;
  sh->src_len = pos;
  sh->hash = fnv1a_64(buf, pos);
  sh->pack = find_pack_shader(sh->hash, sh->type);
  if (!sh->pack) {
    /* Try trailing-newline trimmed form */
    size_t trim = pos;
    while (trim > 0 && (buf[trim - 1] == '\n' || buf[trim - 1] == '\r')) trim--;
    if (trim != pos) {
      uint64_t ht = fnv1a_64(buf, trim);
      sh->pack = find_pack_shader(ht, sh->type);
      if (sh->pack) sh->hash = ht;
    }
    /* Try normalized canonical #version 320 es + UNITY_SUPPORTS_UNIFORM_LOCATION 1 */
    if (!sh->pack) {
      const char *v300 = strstr(buf, "#version 300 es");
      const char *v310 = strstr(buf, "#version 310 es");
      const char *vp = v300 ? v300 : v310;
      int patch_ver = (vp && (size_t)(vp - buf) < 64u);
      const char *ul0 = strstr(buf, "#define UNITY_SUPPORTS_UNIFORM_LOCATION 0");
      int patch_ul = (ul0 && (size_t)(ul0 - buf) < 512u);
      if (patch_ver || patch_ul) {
        char *tmp = (char *)malloc(pos + 1);
        if (tmp) {
          memcpy(tmp, buf, pos + 1);
          if (patch_ver) tmp[(size_t)(vp - buf) + 10] = '2'; /* '0'/'1' -> '2' */
          if (patch_ul)  tmp[(size_t)(ul0 - buf) + 40] = '1'; /* '0' -> '1' */
          uint64_t hnorm = fnv1a_64(tmp, pos);
          sh->pack = find_pack_shader(hnorm, sh->type);
          if (sh->pack) sh->hash = hnorm;
          else if (trim != pos) {
            uint64_t hnormt = fnv1a_64(tmp, trim);
            sh->pack = find_pack_shader(hnormt, sh->type);
            if (sh->pack) sh->hash = hnormt;
          }
          free(tmp);
        }
      }
    }
  }
  if (!sh->pack) {
    dump_missing_shader(sh->hash, sh->type, buf, pos);
    sh->pack = (sh->type == GL_VERTEX_SHADER) ? g_dk.fallback_vs : g_dk.fallback_fs;
  }
}

void dk_glCompileShader(GLuint shader) {
  if (shader == 0 || shader >= DK_MAX_SHADERS || !g_dk.shaders[shader].used) return;
  DkGlesShader *sh = &g_dk.shaders[shader];
  if (sh->pack) dkgles_ensure_shader_uploaded((DkPackEntry *)sh->pack);
  sh->compiled = 1;
}

void dk_glGetShaderiv(GLuint shader, GLenum pname, GLint *params) {
  if (!params) return;
  if (shader == 0 || shader >= DK_MAX_SHADERS || !g_dk.shaders[shader].used) { *params = 0; return; }
  DkGlesShader *sh = &g_dk.shaders[shader];
  switch (pname) {
    case GL_SHADER_TYPE:     *params = (GLint)sh->type; break;
    case GL_COMPILE_STATUS:  *params = sh->compiled ? GL_TRUE : GL_FALSE; break;
    case GL_INFO_LOG_LENGTH: *params = 0; break;
    default:                 *params = 0; break;
  }
}

void dk_glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {
  (void)shader;
  if (length) *length = 0;
  if (infoLog && bufSize > 0) infoLog[0] = '\0';
}

void dk_glGetShaderSource(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *source) {
  if (shader == 0 || shader >= DK_MAX_SHADERS || !g_dk.shaders[shader].used) {
    if (length) *length = 0;
    return;
  }
  DkGlesShader *sh = &g_dk.shaders[shader];
  if (!sh->src) { if (length) *length = 0; return; }
  GLsizei n = (bufSize > 0 && (size_t)bufSize - 1 < sh->src_len) ? bufSize - 1 : (GLsizei)sh->src_len;
  if (source && bufSize > 0) { memcpy(source, sh->src, (size_t)n); source[n] = '\0'; }
  if (length) *length = n;
}

void dk_glGetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint *range, GLint *precision) {
  (void)shadertype;
  if (range) {
    if (precisiontype >= GL_HIGH_INT) { range[0] = 31; range[1] = 30; }
    else { range[0] = 127; range[1] = 127; }
  }
  if (precision) {
    *precision = (precisiontype >= GL_HIGH_INT) ? 0 : 23;
  }
}

void dk_glDeleteShader(GLuint shader) {
  if (shader == 0 || shader >= DK_MAX_SHADERS) return;
  free(g_dk.shaders[shader].src);
  memset(&g_dk.shaders[shader], 0, sizeof(g_dk.shaders[shader]));
}

/* ---- Program API ------------------------------------------------------- */
GLuint dk_glCreateProgram(void) {
  for (int i = 1; i < DK_MAX_PROGRAMS; i++) {
    if (!g_dk.programs[i].used) {
      memset(&g_dk.programs[i], 0, sizeof(g_dk.programs[i]));
      g_dk.programs[i].used = 1;
      for (int s = 0; s < DK_MAX_SAMPLERS_PER_SH; s++) {
        g_dk.programs[i].vs_sampler_units[s] = s;
        g_dk.programs[i].sampler_units[s] = s;
      }
      return (GLuint)i;
    }
  }
  return 0;
}

void dk_glAttachShader(GLuint program, GLuint shader) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  if (shader == 0 || shader >= DK_MAX_SHADERS || !g_dk.shaders[shader].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (g_dk.shaders[shader].type == GL_VERTEX_SHADER) p->vs_id = shader;
  else if (g_dk.shaders[shader].type == GL_FRAGMENT_SHADER) p->fs_id = shader;
}

void dk_glDetachShader(GLuint program, GLuint shader) {
  if (program == 0 || program >= DK_MAX_PROGRAMS) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (p->vs_id == shader) p->vs_id = 0;
  if (p->fs_id == shader) p->fs_id = 0;
}

void dk_glBindAttribLocation(GLuint program, GLuint index, const GLchar *name) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used || !name) return;
  DkGlesProgram *p = &g_dk.programs[program];
  for (int i = 0; i < p->num_bind_attrs; i++) {
    if (strcmp(p->bind_attrs[i].name, name) == 0) {
      p->bind_attrs[i].user_loc = (int)index;
      return;
    }
  }
  if (p->num_bind_attrs < DK_MAX_ATTRS_PER_SH) {
    DkBindAttr *ba = &p->bind_attrs[p->num_bind_attrs++];
    snprintf(ba->name, sizeof ba->name, "%s", name);
    ba->user_loc = (int)index;
  }
}

void dk_glLinkProgram(GLuint program) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  p->vs = (p->vs_id > 0 && p->vs_id < DK_MAX_SHADERS) ? g_dk.shaders[p->vs_id].pack : g_dk.fallback_vs;
  p->fs = (p->fs_id > 0 && p->fs_id < DK_MAX_SHADERS) ? g_dk.shaders[p->fs_id].pack : g_dk.fallback_fs;
  if (p->vs) dkgles_ensure_shader_uploaded((DkPackEntry *)p->vs);
  if (p->fs) dkgles_ensure_shader_uploaded((DkPackEntry *)p->fs);

  uint32_t vs_need = (p->vs && p->vs->ubo_size > 0) ? align_up32(p->vs->ubo_size, 256u) : 0u;
  uint32_t fs_need = (p->fs && p->fs->ubo_size > 0) ? align_up32(p->fs->ubo_size, 256u) : 0u;
  if (vs_need > DK_MAX_SHADOW_UBO) vs_need = DK_MAX_SHADOW_UBO;
  if (fs_need > DK_MAX_SHADOW_UBO) fs_need = DK_MAX_SHADOW_UBO;
  if (vs_need > p->vs_ubo_cap) {
    free(p->vs_ubo);
    p->vs_ubo = (uint8_t *)calloc(1, vs_need);
    p->vs_ubo_cap = p->vs_ubo ? vs_need : 0;
  } else if (p->vs_ubo && p->vs_ubo_cap > 0) {
    memset(p->vs_ubo, 0, p->vs_ubo_cap);
  }
  if (fs_need > p->fs_ubo_cap) {
    free(p->fs_ubo);
    p->fs_ubo = (uint8_t *)calloc(1, fs_need);
    p->fs_ubo_cap = p->fs_ubo ? fs_need : 0;
  } else if (p->fs_ubo && p->fs_ubo_cap > 0) {
    memset(p->fs_ubo, 0, p->fs_ubo_cap);
  }
  p->vs_ubo_dirty = 1;
  p->fs_ubo_dirty = 1;
  p->vs_ubo_gpu = 0;
  p->fs_ubo_gpu = 0;
  for (int i = 0; i < DK_MAX_ATTRS_PER_SH; i++) p->attr_user_loc[i] = -1;
  for (int i = 0; i < DK_MAX_UNIFORMS_PER_SH; i++) p->vs_to_fs_uni[i] = -1;
  if (p->vs) {
    for (uint32_t i = 0; i < p->vs->num_attribs && i < DK_MAX_ATTRS_PER_SH; i++) {
      int uloc = (int)p->vs->attribs[i].loc;
      for (int b = 0; b < p->num_bind_attrs; b++) {
        if (strcmp(p->bind_attrs[b].name, p->vs->attribs[i].name) == 0) {
          uloc = p->bind_attrs[b].user_loc;
          break;
        }
      }
      p->attr_user_loc[i] = (int8_t)uloc;
    }
    if (p->fs) {
      for (uint32_t i = 0; i < p->vs->num_uniforms && i < DK_MAX_UNIFORMS_PER_SH; i++) {
        for (uint32_t j = 0; j < p->fs->num_uniforms && j < DK_MAX_UNIFORMS_PER_SH; j++) {
          if (strcmp(p->fs->uniforms[j].name, p->vs->uniforms[i].name) == 0) {
            p->vs_to_fs_uni[i] = (int8_t)j;
            break;
          }
        }
      }
    }
  }

  /* Merge real std140 UBO blocks & their members across VS and FS */
  p->num_prog_ubos = 0;
  memset(p->prog_ubos, 0, sizeof(p->prog_ubos));
  int vs_blk_map[DK_MAX_UBO_BLOCKS_PER_SH];
  int fs_blk_map[DK_MAX_UBO_BLOCKS_PER_SH];
  for (int i = 0; i < DK_MAX_UBO_BLOCKS_PER_SH; i++) { vs_blk_map[i] = -1; fs_blk_map[i] = -1; }
  if (p->vs) {
    for (uint32_t i = 0; i < p->vs->num_ubo_blocks && p->num_prog_ubos < DK_MAX_UBO_BINDINGS; i++) {
      const DkPackUboBlock *ub = &p->vs->ubo_blocks[i];
      int pidx = p->num_prog_ubos++;
      vs_blk_map[i] = pidx;
      DkProgUboBlock *pb = &p->prog_ubos[pidx];
      snprintf(pb->name, sizeof(pb->name), "%s", ub->name);
      pb->vs_slot = (int8_t)ub->dk_slot;
      pb->fs_slot = -1;
      pb->size = ub->size;
      pb->gl_binding = (ub->gl_binding < DK_MAX_UBO_BINDINGS) ? ub->gl_binding : 0u;
    }
  }
  if (p->fs) {
    for (uint32_t i = 0; i < p->fs->num_ubo_blocks; i++) {
      const DkPackUboBlock *ub = &p->fs->ubo_blocks[i];
      int found = -1;
      for (int k = 0; k < p->num_prog_ubos; k++) {
        if (strcmp(p->prog_ubos[k].name, ub->name) == 0) { found = k; break; }
      }
      if (found >= 0) {
        fs_blk_map[i] = found;
        p->prog_ubos[found].fs_slot = (int8_t)ub->dk_slot;
        if (ub->size > p->prog_ubos[found].size) p->prog_ubos[found].size = ub->size;
      } else if (p->num_prog_ubos < DK_MAX_UBO_BINDINGS) {
        int pidx = p->num_prog_ubos++;
        fs_blk_map[i] = pidx;
        DkProgUboBlock *pb = &p->prog_ubos[pidx];
        snprintf(pb->name, sizeof(pb->name), "%s", ub->name);
        pb->vs_slot = -1;
        pb->fs_slot = (int8_t)ub->dk_slot;
        pb->size = ub->size;
        pb->gl_binding = (ub->gl_binding < DK_MAX_UBO_BINDINGS) ? ub->gl_binding : 0u;
      }
    }
  }

  free(p->prog_ubo_members);
  p->prog_ubo_members = NULL;
  p->num_prog_ubo_members = 0;
  uint32_t max_m = (p->vs ? p->vs->num_ubo_members : 0u) + (p->fs ? p->fs->num_ubo_members : 0u);
  if (max_m > 0) {
    p->prog_ubo_members = (DkPackUboMember *)calloc(max_m, sizeof(DkPackUboMember));
    if (p->prog_ubo_members) {
      if (p->vs && p->vs->ubo_members) {
        for (uint32_t i = 0; i < p->vs->num_ubo_members; i++) {
          const DkPackUboMember *sm = &p->vs->ubo_members[i];
          if (sm->block_idx >= DK_MAX_UBO_BLOCKS_PER_SH || vs_blk_map[sm->block_idx] < 0) continue;
          DkPackUboMember *dm = &p->prog_ubo_members[p->num_prog_ubo_members++];
          *dm = *sm;
          dm->block_idx = (uint32_t)vs_blk_map[sm->block_idx];
        }
      }
      if (p->fs && p->fs->ubo_members) {
        for (uint32_t i = 0; i < p->fs->num_ubo_members; i++) {
          const DkPackUboMember *sm = &p->fs->ubo_members[i];
          if (sm->block_idx >= DK_MAX_UBO_BLOCKS_PER_SH || fs_blk_map[sm->block_idx] < 0) continue;
          uint32_t pb_idx = (uint32_t)fs_blk_map[sm->block_idx];
          int dup = 0;
          for (int k = 0; k < p->num_prog_ubo_members; k++) {
            if (p->prog_ubo_members[k].block_idx == pb_idx &&
                strcmp(p->prog_ubo_members[k].name, sm->name) == 0) {
              dup = 1;
              break;
            }
          }
          if (dup) continue;
          DkPackUboMember *dm = &p->prog_ubo_members[p->num_prog_ubo_members++];
          *dm = *sm;
          dm->block_idx = pb_idx;
        }
      }
    }
  }

  p->linked = (p->vs && p->fs) ? 1 : 0;
  if (g_dk.cur_program == program) {
    g_dk.state_dirty |= DK_DIRTY_SHADER;
    g_dk.bound_program = 0;
  }
}

void dk_glValidateProgram(GLuint program) { (void)program; }

void dk_glUseProgram(GLuint program) {
  if (program < DK_MAX_PROGRAMS && g_dk.cur_program != program) {
    g_dk.cur_program = program;
    g_dk.state_dirty |= DK_DIRTY_SHADER;
  }
}

void dk_glDeleteProgram(GLuint program) {
  if (program == 0 || program >= DK_MAX_PROGRAMS) return;
  if (g_dk.cur_program == program) g_dk.cur_program = 0;
  free(g_dk.programs[program].vs_ubo);
  free(g_dk.programs[program].fs_ubo);
  free(g_dk.programs[program].prog_ubo_members);
  memset(&g_dk.programs[program], 0, sizeof(g_dk.programs[program]));
}

static GLint prog_bare_uniform_count(const DkGlesProgram *p) {
  GLint cnt = 0;
  if (p->vs) cnt += (GLint)(p->vs->num_uniforms + p->vs->num_samplers);
  if (p->fs) {
    for (uint32_t i = 0; i < p->fs->num_uniforms; i++) {
      int dup = 0;
      if (p->vs) {
        for (uint32_t j = 0; j < p->vs->num_uniforms; j++)
          if (strcmp(p->vs->uniforms[j].name, p->fs->uniforms[i].name) == 0) { dup = 1; break; }
      }
      if (!dup) cnt++;
    }
    cnt += (GLint)p->fs->num_samplers;
  }
  return cnt;
}

static int prog_get_uniform_info(const DkGlesProgram *p, GLuint index,
                                 const char **out_name, GLint *out_size, GLenum *out_type,
                                 GLint *out_blk, GLint *out_off, GLint *out_arr_stride, GLint *out_mat_stride) {
  uint32_t cur = 0;
  if (p->vs) {
    for (uint32_t i = 0; i < p->vs->num_uniforms; i++, cur++) {
      if (cur == index) {
        if (out_name) *out_name = p->vs->uniforms[i].name;
        if (out_size) *out_size = (GLint)p->vs->uniforms[i].count;
        if (out_type) *out_type = p->vs->uniforms[i].gl_type;
        if (out_blk) *out_blk = -1;
        if (out_off) *out_off = -1;
        if (out_arr_stride) *out_arr_stride = -1;
        if (out_mat_stride) *out_mat_stride = -1;
        return 1;
      }
    }
    for (uint32_t i = 0; i < p->vs->num_samplers; i++, cur++) {
      if (cur == index) {
        if (out_name) *out_name = p->vs->samplers[i].name;
        if (out_size) *out_size = 1;
        if (out_type) *out_type = p->vs->samplers[i].gl_type;
        if (out_blk) *out_blk = -1;
        if (out_off) *out_off = -1;
        if (out_arr_stride) *out_arr_stride = -1;
        if (out_mat_stride) *out_mat_stride = -1;
        return 1;
      }
    }
  }
  if (p->fs) {
    for (uint32_t i = 0; i < p->fs->num_uniforms; i++) {
      int dup = 0;
      if (p->vs) {
        for (uint32_t j = 0; j < p->vs->num_uniforms; j++)
          if (strcmp(p->vs->uniforms[j].name, p->fs->uniforms[i].name) == 0) { dup = 1; break; }
      }
      if (dup) continue;
      if (cur == index) {
        if (out_name) *out_name = p->fs->uniforms[i].name;
        if (out_size) *out_size = (GLint)p->fs->uniforms[i].count;
        if (out_type) *out_type = p->fs->uniforms[i].gl_type;
        if (out_blk) *out_blk = -1;
        if (out_off) *out_off = -1;
        if (out_arr_stride) *out_arr_stride = -1;
        if (out_mat_stride) *out_mat_stride = -1;
        return 1;
      }
      cur++;
    }
    for (uint32_t i = 0; i < p->fs->num_samplers; i++, cur++) {
      if (cur == index) {
        if (out_name) *out_name = p->fs->samplers[i].name;
        if (out_size) *out_size = 1;
        if (out_type) *out_type = p->fs->samplers[i].gl_type;
        if (out_blk) *out_blk = -1;
        if (out_off) *out_off = -1;
        if (out_arr_stride) *out_arr_stride = -1;
        if (out_mat_stride) *out_mat_stride = -1;
        return 1;
      }
    }
  }
  if (index >= cur && (int)(index - cur) < p->num_prog_ubo_members && p->prog_ubo_members) {
    const DkPackUboMember *m = &p->prog_ubo_members[index - cur];
    if (out_name) *out_name = m->name;
    if (out_size) *out_size = (GLint)(m->count > 0 ? m->count : 1);
    if (out_type) *out_type = m->gl_type;
    if (out_blk) *out_blk = (GLint)m->block_idx;
    if (out_off) *out_off = (GLint)m->offset;
    if (out_arr_stride) *out_arr_stride = (m->count > 1) ? (GLint)m->stride : 0;
    if (out_mat_stride) *out_mat_stride = (m->gl_type == GL_FLOAT_MAT4 || m->gl_type == GL_FLOAT_MAT3) ? 16 : 0;
    return 1;
  }
  return 0;
}

void dk_glGetProgramiv(GLuint program, GLenum pname, GLint *params) {
  if (!params) return;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) { *params = 0; return; }
  DkGlesProgram *p = &g_dk.programs[program];
  switch (pname) {
    case GL_LINK_STATUS:
    case GL_VALIDATE_STATUS: *params = p->linked ? GL_TRUE : GL_FALSE; break;
    case GL_INFO_LOG_LENGTH: *params = 0; break;
    case GL_ACTIVE_ATTRIBUTES:
      *params = p->vs ? (GLint)p->vs->num_attribs : 0;
      break;
    case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: *params = 64; break;
    case GL_ACTIVE_UNIFORMS:
      *params = prog_bare_uniform_count(p) + p->num_prog_ubo_members;
      break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH: *params = 96; break;
    case GL_ACTIVE_UNIFORM_BLOCKS: *params = (GLint)p->num_prog_ubos; break;
    case GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH: *params = (p->num_prog_ubos > 0) ? 64 : 0; break;
    default: *params = 0; break;
  }
}

void dk_glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {
  (void)program;
  if (length) *length = 0;
  if (infoLog && bufSize > 0) infoLog[0] = '\0';
}

GLint dk_glGetAttribLocation(GLuint program, const GLchar *name) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used || !name) return -1;
  DkGlesProgram *p = &g_dk.programs[program];
  if (!p->vs) return -1;
  for (uint32_t i = 0; i < p->vs->num_attribs; i++) {
    if (strcmp(p->vs->attribs[i].name, name) == 0) {
      for (int b = 0; b < p->num_bind_attrs; b++) {
        if (strcmp(p->bind_attrs[b].name, name) == 0) return p->bind_attrs[b].user_loc;
      }
      return (GLint)p->vs->attribs[i].loc;
    }
  }
  return -1;
}

void dk_glGetActiveAttrib(GLuint program, GLuint index, GLsizei bufSize,
                          GLsizei *length, GLint *size, GLenum *type, GLchar *name) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (!p->vs || index >= p->vs->num_attribs) return;
  const DkPackAttr *a = &p->vs->attribs[index];
  if (size) *size = 1;
  if (type) *type = a->gl_type;
  size_t l = strlen(a->name);
  if (name && bufSize > 0) {
    size_t c = (l < (size_t)bufSize - 1) ? l : (size_t)bufSize - 1;
    memcpy(name, a->name, c); name[c] = '\0';
    if (length) *length = (GLsizei)c;
  } else if (length) *length = (GLsizei)l;
}

/* Location encoding (MUST keep samplers at 0..31 because Unity assigns
 * texture_unit = glGetUniformLocation(prog, sampler_name)!):
 *   0..31    : sampler binding (0..31)
 *   32..159  : VS uniform idx (plus matching FS name searched)
 *   160..287 : FS-only uniform idx
 *   + arr_elem * 1024 for array element indexing ("foo[k]"). */
#define DK_LOC_VS_UNI_BASE DK_MAX_SAMPLERS_PER_SH
#define DK_LOC_FS_UNI_BASE (DK_MAX_SAMPLERS_PER_SH + DK_MAX_UNIFORMS_PER_SH)

static int decode_loc_uni(DkGlesProgram *p, GLint loc,
                          const DkPackUniform **vs_u, const DkPackUniform **fs_u,
                          int *arr_elem, int *samp_binding) {
  *vs_u = NULL; *fs_u = NULL; *arr_elem = 0; *samp_binding = -1;
  if (loc < 0 || !p) return 0;
  int elem = loc / 1024;
  int base = loc % 1024;
  *arr_elem = elem;
  if (base < DK_MAX_SAMPLERS_PER_SH) {
    *samp_binding = base;
    return 2;
  }
  if (base >= DK_LOC_VS_UNI_BASE && base < DK_LOC_FS_UNI_BASE) {
    uint32_t vi = (uint32_t)(base - DK_LOC_VS_UNI_BASE);
    if (p->vs && vi < p->vs->num_uniforms) {
      *vs_u = &p->vs->uniforms[vi];
      if (vi < DK_MAX_UNIFORMS_PER_SH) {
        int fi = p->vs_to_fs_uni[vi];
        if (fi >= 0 && p->fs && (uint32_t)fi < p->fs->num_uniforms)
          *fs_u = &p->fs->uniforms[fi];
      }
      return 1;
    }
  }
  if (base >= DK_LOC_FS_UNI_BASE && base < DK_LOC_FS_UNI_BASE + DK_MAX_UNIFORMS_PER_SH && p->fs) {
    uint32_t fi = (uint32_t)(base - DK_LOC_FS_UNI_BASE);
    if (fi < p->fs->num_uniforms) {
      *fs_u = &p->fs->uniforms[fi];
      return 1;
    }
  }
  return 0;
}

GLuint dk_glGetUniformBlockIndex(GLuint program, const GLchar *uniformBlockName) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used || !uniformBlockName)
    return GL_INVALID_INDEX;
  DkGlesProgram *p = &g_dk.programs[program];
  for (int i = 0; i < p->num_prog_ubos; i++) {
    if (strcmp(p->prog_ubos[i].name, uniformBlockName) == 0) return (GLuint)i;
  }
  return GL_INVALID_INDEX;
}

void dk_glUniformBlockBinding(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (uniformBlockIndex >= (GLuint)p->num_prog_ubos || uniformBlockBinding >= DK_MAX_UBO_BINDINGS) return;
  p->prog_ubos[uniformBlockIndex].gl_binding = uniformBlockBinding;
}

void dk_glGetActiveUniformBlockiv(GLuint program, GLuint uniformBlockIndex, GLenum pname, GLint *params) {
  if (!params) return;
  if (pname != GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES) *params = 0;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (uniformBlockIndex >= (GLuint)p->num_prog_ubos) return;
  const DkProgUboBlock *pb = &p->prog_ubos[uniformBlockIndex];
  switch (pname) {
    case GL_UNIFORM_BLOCK_BINDING: *params = (GLint)pb->gl_binding; break;
    case GL_UNIFORM_BLOCK_DATA_SIZE: *params = (GLint)pb->size; break;
    case GL_UNIFORM_BLOCK_NAME_LENGTH: *params = (GLint)(strlen(pb->name) + 1); break;
    case GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS: {
      GLint cnt = 0;
      for (int k = 0; k < p->num_prog_ubo_members; k++) {
        if (p->prog_ubo_members[k].block_idx == uniformBlockIndex) cnt++;
      }
      *params = cnt;
      break;
    }
    case GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES: {
      GLint base = prog_bare_uniform_count(p);
      int out_i = 0;
      for (int k = 0; k < p->num_prog_ubo_members; k++) {
        if (p->prog_ubo_members[k].block_idx == uniformBlockIndex) {
          params[out_i++] = base + k;
        }
      }
      break;
    }
    case GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER: *params = (pb->vs_slot >= 1) ? GL_TRUE : GL_FALSE; break;
    case GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER: *params = (pb->fs_slot >= 1) ? GL_TRUE : GL_FALSE; break;
    default: break;
  }
}

static size_t uniform_base_name_length(const char *name) {
  size_t len = strlen(name);
  return len >= 3 && memcmp(name + len - 3, "[0]", 3) == 0 ? len - 3 : len;
}

static int uniform_needs_array_suffix(const char *name, GLint size) {
  return size > 1 && uniform_base_name_length(name) == strlen(name);
}

void dk_glGetActiveUniformsiv(GLuint program, GLsizei uniformCount, const GLuint *uniformIndices,
                              GLenum pname, GLint *params) {
  if (!params || !uniformIndices || uniformCount <= 0) return;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) {
    for (GLsizei i = 0; i < uniformCount; i++) params[i] = (pname == GL_UNIFORM_BLOCK_INDEX) ? -1 : 0;
    return;
  }
  const DkGlesProgram *p = &g_dk.programs[program];
  for (GLsizei i = 0; i < uniformCount; i++) {
    const char *nm = NULL;
    GLint sz = 1, blk = -1, off = -1, ast = -1, mst = -1;
    GLenum tp = GL_FLOAT;
    if (!prog_get_uniform_info(p, uniformIndices[i], &nm, &sz, &tp, &blk, &off, &ast, &mst)) {
      params[i] = (pname == GL_UNIFORM_BLOCK_INDEX || pname == GL_UNIFORM_OFFSET) ? -1 : 0;
      continue;
    }
    switch (pname) {
      case GL_UNIFORM_TYPE:          params[i] = (GLint)tp; break;
      case GL_UNIFORM_SIZE:          params[i] = sz; break;
      case GL_UNIFORM_NAME_LENGTH:   params[i] = (GLint)(strlen(nm) + (uniform_needs_array_suffix(nm, sz) ? 3 : 0) + 1); break;
      case GL_UNIFORM_BLOCK_INDEX:   params[i] = blk; break;
      case GL_UNIFORM_OFFSET:        params[i] = off; break;
      case GL_UNIFORM_ARRAY_STRIDE:  params[i] = ast; break;
      case GL_UNIFORM_MATRIX_STRIDE: params[i] = mst; break;
      case GL_UNIFORM_IS_ROW_MAJOR:  params[i] = 0; break;
      default:                       params[i] = 0; break;
    }
  }
}

void dk_glGetUniformIndices(GLuint program, GLsizei uniformCount, const GLchar *const *uniformNames,
                            GLuint *uniformIndices) {
  if (!uniformIndices || !uniformNames || uniformCount <= 0) return;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) {
    for (GLsizei i = 0; i < uniformCount; i++) uniformIndices[i] = GL_INVALID_INDEX;
    return;
  }
  const DkGlesProgram *p = &g_dk.programs[program];
  GLuint total = (GLuint)(prog_bare_uniform_count(p) + p->num_prog_ubo_members);
  for (GLsizei i = 0; i < uniformCount; i++) {
    uniformIndices[i] = GL_INVALID_INDEX;
    if (!uniformNames[i]) continue;
    const char *query = uniformNames[i];
    size_t query_len = uniform_base_name_length(query);
    for (GLuint idx = 0; idx < total; idx++) {
      const char *nm = NULL;
      if (prog_get_uniform_info(p, idx, &nm, NULL, NULL, NULL, NULL, NULL, NULL) &&
          nm && uniform_base_name_length(nm) == query_len && memcmp(nm, query, query_len) == 0) {
        uniformIndices[i] = idx;
        break;
      }
    }
  }
}

void dk_glGetProgramInterfaceiv(GLuint program, GLenum programInterface, GLenum pname, GLint *params) {
  if (!params) return;
  *params = 0;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  const DkGlesProgram *p = &g_dk.programs[program];
  if (programInterface == GL_UNIFORM) {
    if (pname == GL_ACTIVE_RESOURCES) *params = prog_bare_uniform_count(p) + p->num_prog_ubo_members;
    else if (pname == GL_MAX_NAME_LENGTH) *params = 96;
  } else if (programInterface == GL_UNIFORM_BLOCK) {
    if (pname == GL_ACTIVE_RESOURCES) *params = p->num_prog_ubos;
    else if (pname == GL_MAX_NAME_LENGTH) *params = 64;
    else if (pname == GL_MAX_NUM_ACTIVE_VARIABLES) *params = p->num_prog_ubo_members;
  }
}

GLuint dk_glGetProgramResourceIndex(GLuint program, GLenum programInterface, const GLchar *name) {
  if (!name || program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used)
    return GL_INVALID_INDEX;
  if (programInterface == GL_UNIFORM_BLOCK)
    return dk_glGetUniformBlockIndex(program, name);
  if (programInterface == GL_UNIFORM) {
    GLuint idx = GL_INVALID_INDEX;
    dk_glGetUniformIndices(program, 1, &name, &idx);
    return idx;
  }
  return GL_INVALID_INDEX;
}

void dk_glGetProgramResourceName(GLuint program, GLenum programInterface, GLuint index,
                                 GLsizei bufSize, GLsizei *length, GLchar *name) {
  if (length) *length = 0;
  if (name && bufSize > 0) name[0] = '\0';
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  if (programInterface == GL_UNIFORM_BLOCK) {
    dk_glGetActiveUniformBlockName(program, index, bufSize, length, name);
  } else if (programInterface == GL_UNIFORM) {
    GLint sz = 0; GLenum tp = 0;
    dk_glGetActiveUniform(program, index, bufSize, length, &sz, &tp, name);
  }
}

void dk_glGetProgramResourceiv(GLuint program, GLenum programInterface, GLuint index,
                               GLsizei propCount, const GLenum *props, GLsizei bufSize,
                               GLsizei *length, GLint *params) {
  if (length) *length = 0;
  if (!props || !params || propCount <= 0 || bufSize <= 0) return;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  const DkGlesProgram *p = &g_dk.programs[program];
  GLsizei out_n = 0;
  if (programInterface == GL_UNIFORM) {
    const char *nm = NULL;
    GLint sz = 1, blk = -1, off = -1, ast = -1, mst = -1;
    GLenum tp = GL_FLOAT;
    if (!prog_get_uniform_info(p, index, &nm, &sz, &tp, &blk, &off, &ast, &mst)) return;
    for (GLsizei i = 0; i < propCount && out_n < bufSize; i++) {
      GLint v = 0;
      switch (props[i]) {
        case GL_NAME_LENGTH:  v = (GLint)(strlen(nm) + (uniform_needs_array_suffix(nm, sz) ? 3 : 0) + 1); break;
        case GL_TYPE:         v = (GLint)tp; break;
        case GL_ARRAY_SIZE:   v = sz; break;
        case GL_OFFSET:       v = off; break;
        case GL_BLOCK_INDEX:  v = blk; break;
        case GL_ARRAY_STRIDE: v = ast; break;
        case GL_MATRIX_STRIDE:v = mst; break;
        case GL_IS_ROW_MAJOR: v = 0; break;
        case GL_LOCATION:     v = (blk < 0) ? dk_glGetUniformLocation(program, nm) : -1; break;
        default:              v = 0; break;
      }
      params[out_n++] = v;
    }
  } else if (programInterface == GL_UNIFORM_BLOCK) {
    if (index >= (GLuint)p->num_prog_ubos) return;
    const DkProgUboBlock *pb = &p->prog_ubos[index];
    for (GLsizei i = 0; i < propCount && out_n < bufSize; i++) {
      switch (props[i]) {
        case GL_NAME_LENGTH: params[out_n++] = (GLint)(strlen(pb->name) + 1); break;
        case GL_BUFFER_BINDING: params[out_n++] = (GLint)pb->gl_binding; break;
        case GL_BUFFER_DATA_SIZE: params[out_n++] = (GLint)pb->size; break;
        case GL_REFERENCED_BY_VERTEX_SHADER: params[out_n++] = (pb->vs_slot >= 1) ? 1 : 0; break;
        case GL_REFERENCED_BY_FRAGMENT_SHADER: params[out_n++] = (pb->fs_slot >= 1) ? 1 : 0; break;
        case GL_NUM_ACTIVE_VARIABLES: {
          GLint cnt = 0;
          for (int k = 0; k < p->num_prog_ubo_members; k++)
            if (p->prog_ubo_members[k].block_idx == index) cnt++;
          params[out_n++] = cnt;
          break;
        }
        case GL_ACTIVE_VARIABLES: {
          GLint base = prog_bare_uniform_count(p);
          for (int k = 0; k < p->num_prog_ubo_members && out_n < bufSize; k++)
            if (p->prog_ubo_members[k].block_idx == index) params[out_n++] = base + k;
          break;
        }
        default: params[out_n++] = 0; break;
      }
    }
  }
  if (length) *length = out_n;
}

void dk_glGetActiveUniformBlockName(GLuint program, GLuint uniformBlockIndex, GLsizei bufSize,
                                    GLsizei *length, GLchar *uniformBlockName) {
  if (length) *length = 0;
  if (uniformBlockName && bufSize > 0) uniformBlockName[0] = '\0';
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  if (uniformBlockIndex >= (GLuint)p->num_prog_ubos) return;
  size_t l = strlen(p->prog_ubos[uniformBlockIndex].name);
  if (uniformBlockName && bufSize > 0) {
    size_t c = (l < (size_t)bufSize - 1) ? l : (size_t)bufSize - 1;
    memcpy(uniformBlockName, p->prog_ubos[uniformBlockIndex].name, c);
    uniformBlockName[c] = '\0';
    if (length) *length = (GLsizei)c;
  } else if (length) {
    *length = (GLsizei)l;
  }
}

GLint dk_glGetUniformLocation(GLuint program, const GLchar *name) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used || !name) return -1;
  DkGlesProgram *p = &g_dk.programs[program];
  char base[64];
  int arr_elem = 0;
  const char *br = strchr(name, '[');
  if (br) {
    size_t l = (size_t)(br - name);
    if (l >= sizeof(base)) l = sizeof(base) - 1;
    memcpy(base, name, l); base[l] = '\0';
    arr_elem = atoi(br + 1);
  } else {
    snprintf(base, sizeof base, "%s", name);
  }

  /* Check samplers FIRST -> return binding 0..15 directly! */
  if (p->fs) {
    for (uint32_t i = 0; i < p->fs->num_samplers; i++) {
      if (strcmp(p->fs->samplers[i].name, base) == 0)
        return (GLint)p->fs->samplers[i].binding;
    }
  }
  if (p->vs) {
    for (uint32_t i = 0; i < p->vs->num_samplers; i++) {
      if (strcmp(p->vs->samplers[i].name, base) == 0)
        return (GLint)p->vs->samplers[i].binding;
    }
  }
  /* Check VS uniforms -> 32..159 */
  if (p->vs) {
    for (uint32_t i = 0; i < p->vs->num_uniforms; i++) {
      if (strcmp(p->vs->uniforms[i].name, base) == 0)
        return arr_elem * 1024 + DK_LOC_VS_UNI_BASE + (GLint)i;
    }
  }
  /* Check FS-only uniforms -> 160..287 */
  if (p->fs) {
    for (uint32_t i = 0; i < p->fs->num_uniforms; i++) {
      if (strcmp(p->fs->uniforms[i].name, base) == 0)
        return arr_elem * 1024 + DK_LOC_FS_UNI_BASE + (GLint)i;
    }
  }
  return -1;
}

void dk_glGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize,
                           GLsizei *length, GLint *size, GLenum *type, GLchar *name) {
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  const char *found_name = NULL;
  GLint found_sz = 1;
  GLenum found_type = GL_FLOAT_VEC4;
  if (!prog_get_uniform_info(p, index, &found_name, &found_sz, &found_type, NULL, NULL, NULL, NULL) || !found_name) {
    if (length) *length = 0;
    return;
  }
  if (size) *size = found_sz;
  if (type) *type = found_type;
  char name_buf[96];
  const char *out_name = found_name;
  if (uniform_needs_array_suffix(found_name, found_sz)) {
    snprintf(name_buf, sizeof(name_buf), "%s[0]", found_name);
    out_name = name_buf;
  }
  size_t l = strlen(out_name);
  if (name && bufSize > 0) {
    size_t c = (l < (size_t)bufSize - 1) ? l : (size_t)bufSize - 1;
    memcpy(name, out_name, c); name[c] = '\0';
    if (length) *length = (GLsizei)c;
  } else if (length) *length = (GLsizei)l;
}

void dk_glGetUniformiv(GLuint program, GLint loc, GLint *params) {
  if (!params || program == 0 || program >= DK_MAX_PROGRAMS) return;
  DkGlesProgram *p = &g_dk.programs[program];
  const DkPackUniform *vu, *fu; int elem, sb;
  int kind = decode_loc_uni(p, loc, &vu, &fu, &elem, &sb);
  if (kind == 2 && sb >= 0 && sb < DK_MAX_SAMPLERS_PER_SH) {
    *params = p->sampler_units[sb];
  } else {
    *params = 0;
  }
}

/* Write helper for std140 UBOs */
static void write_prog_uni_data(GLuint program, GLint loc, int comps, GLsizei count, const void *src, int is_vec) {
  (void)is_vec;
  if (program == 0 || program >= DK_MAX_PROGRAMS || !g_dk.programs[program].used) return;
  DkGlesProgram *p = &g_dk.programs[program];
  const DkPackUniform *vu, *fu; int elem, sb;
  int kind = decode_loc_uni(p, loc, &vu, &fu, &elem, &sb);
  if (kind == 2) {
    if (sb >= 0 && src && count > 0) {
      for (GLsizei i = 0; i < count; i++) {
        int slot = sb + (int)i;
        if (slot < 0 || slot >= DK_MAX_SAMPLERS_PER_SH) break;
        int unit = ((const GLint *)src)[i];
        if (unit >= 0 && unit < DK_MAX_TEX_UNITS) {
          p->sampler_units[slot] = unit;
          p->vs_sampler_units[slot] = unit;
        } else {
          static int n_bu;
          if (n_bu < 5) { n_bu++; debugPrintf("[dkgles3] sampler prog=%u loc=%d slot=%d bad unit=%d\n", program, loc, slot, unit); }
        }
      }
    }
    return;
  }
  if (kind != 1 || !src || count <= 0) return;

  uint64_t ut0 = armGetSystemTick();
  const uint8_t *sbytes = (const uint8_t *)src;
  for (int pass = 0; pass < 2; pass++) {
    const DkPackUniform *u = (pass == 0) ? vu : fu;
    if (!u) continue;
    uint8_t *dst_base = (pass == 0) ? p->vs_ubo : p->fs_ubo;
    uint32_t dst_cap  = (pass == 0) ? p->vs_ubo_cap : p->fs_ubo_cap;
    if (!dst_base || dst_cap == 0) continue;
    uint32_t copy_bytes = (uint32_t)(comps * 4);
    uint32_t step = (u->stride >= copy_bytes) ? u->stride : copy_bytes;
    uint32_t avail = (u->count > (uint32_t)elem) ? ((uint32_t)(u->count - elem) * u->stride) : 0;
    int max_c = (step > 0) ? (int)(avail / step) : 0;
    if (max_c <= 0) continue;
    int n = (count < max_c) ? count : max_c;
    int changed = 0;
    uint32_t base_off = u->offset + (uint32_t)elem * u->stride;
    if (step == copy_bytes) {
      size_t total = (size_t)n * copy_bytes;
      if (base_off + total <= dst_cap && memcmp(dst_base + base_off, sbytes, total) != 0) {
        memcpy(dst_base + base_off, sbytes, total);
        changed = 1;
      }
    } else {
      for (int i = 0; i < n; i++) {
        uint32_t off = base_off + (uint32_t)i * step;
        if (off + copy_bytes <= dst_cap) {
          if (memcmp(dst_base + off, sbytes + (size_t)i * copy_bytes, copy_bytes) != 0) {
            memcpy(dst_base + off, sbytes + (size_t)i * copy_bytes, copy_bytes);
            changed = 1;
          }
        }
      }
    }
    if (changed) {
      if (pass == 0) p->vs_ubo_dirty = 1;
      else p->fs_ubo_dirty = 1;
    }
  }
  g_dk.perf_uni_ticks += armGetSystemTick() - ut0;
}

static void write_uni_data(GLint loc, int comps, GLsizei count, const void *src, int is_vec) {
  write_prog_uni_data(g_dk.cur_program, loc, comps, count, src, is_vec);
}

void dk_glUniform1f(GLint loc, GLfloat v0) { write_uni_data(loc, 1, 1, &v0, 0); }
void dk_glUniform1fv(GLint loc, GLsizei c, const GLfloat *v) { write_uni_data(loc, 1, c, v, 0); }
void dk_glUniform1i(GLint loc, GLint v0) { write_uni_data(loc, 1, 1, &v0, 0); }
void dk_glUniform1iv(GLint loc, GLsizei c, const GLint *v) { write_uni_data(loc, 1, c, v, 0); }
void dk_glUniform1uiv(GLint loc, GLsizei c, const GLuint *v) { write_uni_data(loc, 1, c, v, 0); }
void dk_glUniform2f(GLint loc, GLfloat a, GLfloat b) { GLfloat v[2]={a,b}; write_uni_data(loc, 2, 1, v, 1); }
void dk_glUniform2fv(GLint loc, GLsizei c, const GLfloat *v) { write_uni_data(loc, 2, c, v, 1); }
void dk_glUniform2iv(GLint loc, GLsizei c, const GLint *v) { write_uni_data(loc, 2, c, v, 1); }
void dk_glUniform2uiv(GLint loc, GLsizei c, const GLuint *v) { write_uni_data(loc, 2, c, v, 1); }
void dk_glUniform3f(GLint loc, GLfloat a, GLfloat b, GLfloat d) { GLfloat v[3]={a,b,d}; write_uni_data(loc, 3, 1, v, 1); }
void dk_glUniform3fv(GLint loc, GLsizei c, const GLfloat *v) { write_uni_data(loc, 3, c, v, 1); }
void dk_glUniform3iv(GLint loc, GLsizei c, const GLint *v) { write_uni_data(loc, 3, c, v, 1); }
void dk_glUniform3uiv(GLint loc, GLsizei c, const GLuint *v) { write_uni_data(loc, 3, c, v, 1); }
void dk_glUniform4f(GLint loc, GLfloat a, GLfloat b, GLfloat d, GLfloat e) { GLfloat v[4]={a,b,d,e}; write_uni_data(loc, 4, 1, v, 1); }
void dk_glUniform4fv(GLint loc, GLsizei c, const GLfloat *v) { write_uni_data(loc, 4, c, v, 1); }
void dk_glUniform4iv(GLint loc, GLsizei c, const GLint *v) { write_uni_data(loc, 4, c, v, 1); }
void dk_glUniform4uiv(GLint loc, GLsizei c, const GLuint *v) { write_uni_data(loc, 4, c, v, 1); }
void dk_glUniformMatrix3fv(GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_uni_data(loc, 9, c, v, 1); }
void dk_glUniformMatrix4fv(GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_uni_data(loc, 16, c, v, 1); }

void dk_glProgramUniform1f(GLuint prog, GLint loc, GLfloat v0) { write_prog_uni_data(prog, loc, 1, 1, &v0, 0); }
void dk_glProgramUniform1fv(GLuint prog, GLint loc, GLsizei c, const GLfloat *v) { write_prog_uni_data(prog, loc, 1, c, v, 0); }
void dk_glProgramUniform1i(GLuint prog, GLint loc, GLint v0) { write_prog_uni_data(prog, loc, 1, 1, &v0, 0); }
void dk_glProgramUniform1iv(GLuint prog, GLint loc, GLsizei c, const GLint *v) { write_prog_uni_data(prog, loc, 1, c, v, 0); }
void dk_glProgramUniform1uiv(GLuint prog, GLint loc, GLsizei c, const GLuint *v) { write_prog_uni_data(prog, loc, 1, c, v, 0); }
void dk_glProgramUniform2fv(GLuint prog, GLint loc, GLsizei c, const GLfloat *v) { write_prog_uni_data(prog, loc, 2, c, v, 1); }
void dk_glProgramUniform2iv(GLuint prog, GLint loc, GLsizei c, const GLint *v) { write_prog_uni_data(prog, loc, 2, c, v, 1); }
void dk_glProgramUniform2uiv(GLuint prog, GLint loc, GLsizei c, const GLuint *v) { write_prog_uni_data(prog, loc, 2, c, v, 1); }
void dk_glProgramUniform3fv(GLuint prog, GLint loc, GLsizei c, const GLfloat *v) { write_prog_uni_data(prog, loc, 3, c, v, 1); }
void dk_glProgramUniform3iv(GLuint prog, GLint loc, GLsizei c, const GLint *v) { write_prog_uni_data(prog, loc, 3, c, v, 1); }
void dk_glProgramUniform3uiv(GLuint prog, GLint loc, GLsizei c, const GLuint *v) { write_prog_uni_data(prog, loc, 3, c, v, 1); }
void dk_glProgramUniform4fv(GLuint prog, GLint loc, GLsizei c, const GLfloat *v) { write_prog_uni_data(prog, loc, 4, c, v, 1); }
void dk_glProgramUniform4iv(GLuint prog, GLint loc, GLsizei c, const GLint *v) { write_prog_uni_data(prog, loc, 4, c, v, 1); }
void dk_glProgramUniform4uiv(GLuint prog, GLint loc, GLsizei c, const GLuint *v) { write_prog_uni_data(prog, loc, 4, c, v, 1); }
void dk_glProgramUniformMatrix2fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 4, c, v, 1); }
void dk_glProgramUniformMatrix3fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 9, c, v, 1); }
void dk_glProgramUniformMatrix4fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 16, c, v, 1); }
void dk_glProgramUniformMatrix2x3fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 6, c, v, 1); }
void dk_glProgramUniformMatrix3x2fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 6, c, v, 1); }
void dk_glProgramUniformMatrix2x4fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 8, c, v, 1); }
void dk_glProgramUniformMatrix4x2fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 8, c, v, 1); }
void dk_glProgramUniformMatrix3x4fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 12, c, v, 1); }
void dk_glProgramUniformMatrix4x3fv(GLuint prog, GLint loc, GLsizei c, GLboolean tr, const GLfloat *v) { (void)tr; write_prog_uni_data(prog, loc, 12, c, v, 1); }
