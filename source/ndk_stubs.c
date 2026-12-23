/* ndk_stubs.c -- no-op bodies for the NDK functions imports.c registers that
 * cr3_nx's dropped android_native.c / text2bitmap.c used to define.
 *
 * ZOOKEEPER DX (Unity IL2CPP) never calls these: it loads assets through the
 * Java AssetManager (handled in unity_jni.c) and feeds input via JNI
 * nativeInjectEvent (unity_input.c), not the AInputQueue/AMotionEvent NDK path.
 * They exist only so the imports.c table links. Signatures match the extern
 * declarations in imports.c exactly.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "sd2_root.h"
#include "util.h"

/* AInputQueue / AInputEvent / AMotionEvent / AKeyEvent */
void    AInputQueue_attachLooper(void *a, void *b, int c, void *d, void *e) { (void)a;(void)b;(void)c;(void)d;(void)e; }
void    AInputQueue_detachLooper(void *a) { (void)a; }
int32_t AInputQueue_getEvent(void *a, void **b) { (void)a;(void)b; return -1; }   /* no events */
int32_t AInputQueue_preDispatchEvent(void *a, void *b) { (void)a;(void)b; return 0; }
void    AInputQueue_finishEvent(void *a, void *b, int c) { (void)a;(void)b;(void)c; }
int32_t AInputEvent_getType(const void *a) { (void)a; return 0; }
int32_t AMotionEvent_getAction(const void *a) { (void)a; return 0; }
size_t  AMotionEvent_getPointerCount(const void *a) { (void)a; return 0; }
int32_t AMotionEvent_getPointerId(const void *a, size_t b) { (void)a;(void)b; return 0; }
float   AMotionEvent_getX(const void *a, size_t b) { (void)a;(void)b; return 0.0f; }
float   AMotionEvent_getY(const void *a, size_t b) { (void)a;(void)b; return 0.0f; }
int32_t AKeyEvent_getKeyCode(const void *a) { (void)a; return 0; }
int32_t AKeyEvent_getFlags(const void *a) { (void)a; return 0; }
int32_t AKeyEvent_getRepeatCount(const void *a) { (void)a; return 0; }

/* AConfiguration */
void *AConfiguration_new(void) { return NULL; }
void  AConfiguration_fromAssetManager(void *a, void *b) { (void)a;(void)b; }
void  AConfiguration_getLanguage(void *a, char *out) { (void)a; if (out) { out[0]='e'; out[1]='n'; } }
void  AConfiguration_getCountry(void *a, char *out) { (void)a; if (out) { out[0]='U'; out[1]='S'; } }
void  AConfiguration_delete(void *a) { (void)a; }

/* AAsset (Unity uses the Java AssetManager instead) */
void *AAssetManager_fromJava(void *a, void *b) { (void)a;(void)b; return NULL; }
void *AAssetManager_open(void *a, const char *b, int c) {
  (void)a;(void)c;
  extern int debugPrintf(char *, ...);
  debugPrintf("[io] NDK AAssetManager_open(%s) -> NULL (stub!)\n", b ? b : "(null)");
  return NULL;
}
const void *AAsset_getBuffer(void *a) { (void)a; return NULL; }
int64_t AAsset_getLength(void *a) { (void)a; return 0; }
void  AAsset_close(void *a) { (void)a; }

/* AndroidBitmap (engine dynamic-text path; unused) */
int AndroidBitmap_getInfo(void *a, void *b, void *c) { (void)a;(void)b;(void)c; return -1; }
int AndroidBitmap_lockPixels(void *a, void *b, void **c) { (void)a;(void)b;(void)c; return -1; }
int AndroidBitmap_unlockPixels(void *a, void *b) { (void)a;(void)b; return 0; }

/* --------------------------------------------------------------------------
 * Android NDK ASystemFontIterator / AFont -> Nintendo Switch Shared Font
 * -------------------------------------------------------------------------- */
static char g_sysfont_path[320];
static int  g_sysfont_ready = 0;
static int  g_fake_afont = 1;

typedef struct {
  int idx;
} FakeFontIter;

static void log_font_magic(const char *path, const char *label, long sz) {
  unsigned char m[4] = {0, 0, 0, 0};
  FILE *fp = fopen(path, "rb");
  size_t nr = 0;
  if (fp) { nr = fread(m, 1, 4, fp); fclose(fp); }
  debugPrintf("[font] %s (%ld bytes, magic=%02x %02x %02x %02x [%zu]): %s\n",
              label, sz, m[0], m[1], m[2], m[3], nr, path);
}

void nx_prepare_system_font(void) {
  const char *root = cp_game_root();
  char fonts_dir[320], sd_path[352], xml_path[352];
  snprintf(fonts_dir, sizeof(fonts_dir), "%s/fonts", root);
  (void)mkdir(fonts_dir, 0755);
  snprintf(sd_path, sizeof(sd_path), "%s/sysfont.ttf", fonts_dir);
  snprintf(xml_path, sizeof(xml_path), "%s/fonts.xml", fonts_dir);
  snprintf(g_sysfont_path, sizeof(g_sysfont_path), "/system/fonts/sysfont.ttf");

  struct stat st;
  if (stat(sd_path, &st) == 0 && st.st_size > 16384) {
    g_sysfont_ready = 1;
    log_font_magic(sd_path, "using cached Switch shared font", (long)st.st_size);
  } else {
    Result rc = plInitialize(PlServiceType_User);
    if (R_FAILED(rc)) {
      debugPrintf("[font] WARN: plInitialize failed: 0x%x\n", rc);
      return;
    }
    PlFontData fd;
    memset(&fd, 0, sizeof(fd));
    rc = plGetSharedFontByType(&fd, PlSharedFontType_Standard);
    if (R_SUCCEEDED(rc) && fd.address && fd.size > 0) {
      FILE *fp = fopen(sd_path, "wb");
      if (fp) {
        size_t wr = fwrite(fd.address, 1, fd.size, fp);
        fclose(fp);
        if (wr == fd.size) {
          g_sysfont_ready = 1;
          log_font_magic(sd_path, "exported Switch Standard shared font", (long)fd.size);
        } else {
          debugPrintf("[font] WARN: short write (%zu/%u) to %s\n",
                      wr, (unsigned)fd.size, sd_path);
        }
      } else {
        debugPrintf("[font] WARN: cannot open %s for write\n", sd_path);
      }
    } else {
      debugPrintf("[font] WARN: plGetSharedFontByType failed: 0x%x (sz=%u)\n",
                  rc, (unsigned)fd.size);
    }
    plExit();
  }

  FILE *xf = fopen(xml_path, "wb");
  if (xf) {
    static const char kFontsXml[] =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<familyset version=\"22\">\n"
      "  <family name=\"sans-serif\">\n"
      "    <font weight=\"400\" style=\"normal\">sysfont.ttf</font>\n"
      "  </family>\n"
      "</familyset>\n";
    fwrite(kFontsXml, 1, sizeof(kFontsXml) - 1, xf);
    fclose(xf);
    debugPrintf("[font] wrote synthetic %s\n", xml_path);
  } else {
    debugPrintf("[font] WARN: cannot open %s for write\n", xml_path);
  }
}

void *ASystemFontIterator_open(void) {
  if (!g_sysfont_ready) return NULL;
  static int logged = 0;
  if (!logged) {
    logged = 1;
    debugPrintf("[font] ASystemFontIterator_open -> %s\n", g_sysfont_path);
  }
  FakeFontIter *it = (FakeFontIter *)calloc(1, sizeof(FakeFontIter));
  return it;
}

void *ASystemFontIterator_next(void *iter) {
  FakeFontIter *it = (FakeFontIter *)iter;
  if (!it || it->idx != 0) return NULL;
  it->idx = 1;
  return &g_fake_afont;
}

void ASystemFontIterator_close(void *iter) {
  free(iter);
}

const char *AFont_getFontFilePath(const void *font) {
  (void)font;
  return g_sysfont_ready ? g_sysfont_path : NULL;
}

const char *AFont_getLocale(const void *font) {
  (void)font;
  return NULL;
}

size_t AFont_getCollectionIndex(const void *font) {
  (void)font;
  return 0;
}

void AFont_close(const void *font) {
  (void)font;
}
