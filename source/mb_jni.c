/* mb_jni.c -- OpenBonk (Megabonk Android port) JNI & hardware controller bridge.
 *
 * Mirrors the exact contract verified from:
 *   - martin2844/OpenBonk OpenBonkGameActivity.java
 *   - AndroidLauncherControlChoice.cs
 *   - AndroidPerformanceSettings.cs
 *   - OpenBonkLeaderboard.cs
 *   - global-metadata.dat (OpenBonk 0.1.45.apk)
 */
#include "mb_jni.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "sd2_config.h"
#include "util.h"

/* Must match jni_fake.c / unity_jni.c exactly. */
struct FakeID { uint32_t tag; char cls[96]; char name[64]; char sig[160]; };

extern void *jni_make_string(const char *utf);
extern void *jni_make_floatarray(const float *vals, int n);
extern const char *jni_string_utf(void *jstr);

static int has(const char *h, const char *n) { return h && n && strstr(h, n) != NULL; }

/* Live Switch controller snapshot read by OpenBonkGameActivity JNI getters. */
static volatile int   g_ob_buttons = 0;
static volatile float g_ob_stick_x = 0.0f;
static volatile float g_ob_stick_y = 0.0f;
static volatile float g_ob_look_x  = 0.0f;
static volatile float g_ob_look_y  = 0.0f;
static volatile float g_ob_hat_x   = 0.0f;
static volatile float g_ob_hat_y   = 0.0f;
static int            g_ob_logged  = 0;

static float apply_deadzone(float v, float dz) {
  return (fabsf(v) < dz) ? 0.0f : v;
}

void mb_input_update(uint64_t buttons, HidAnalogStickState l, HidAnalogStickState r) {
  /* Exact bit positions from OpenBonkGameActivity.java:
   *   bit 0: A  (KEYCODE_BUTTON_A)
   *   bit 1: B  (KEYCODE_BUTTON_B)
   *   bit 2: X  (KEYCODE_BUTTON_X)
   *   bit 3: Y  (KEYCODE_BUTTON_Y)
   *   bit 4: L1 (KEYCODE_BUTTON_L1)
   *   bit 5: R1 (KEYCODE_BUTTON_R1)
   *   bit 6: L2 (KEYCODE_BUTTON_L2)
   *   bit 7: R2 (KEYCODE_BUTTON_R2)
   * On Switch layout, swap A/B or keep physical Switch-to-Gamepad semantics:
   * map Switch A->A(0), B->B(1), X->X(2), Y->Y(3), L->L1(4), R->R1(5), ZL->L2(6), ZR->R2(7).
   */
  int mask = 0;
  if (buttons & HidNpadButton_A)  mask |= (1 << 0);
  if (buttons & HidNpadButton_B)  mask |= (1 << 1);
  if (buttons & HidNpadButton_X)  mask |= (1 << 2);
  if (buttons & HidNpadButton_Y)  mask |= (1 << 3);
  if (buttons & HidNpadButton_L)  mask |= (1 << 4);
  if (buttons & HidNpadButton_R)  mask |= (1 << 5);
  if (buttons & HidNpadButton_ZL) mask |= (1 << 6);
  if (buttons & HidNpadButton_ZR) mask |= (1 << 7);

  /* OpenBonkGameActivity.java:
   *   stickX = AXIS_X, stickY = -AXIS_Y (up positive)
   *   lookX  = AXIS_Z/RX, lookY = AXIS_RZ/RY (Switch right stick y is up positive)
   *   hatX   = AXIS_HAT_X, hatY = -AXIS_HAT_Y (up positive)
   */
  float lx = apply_deadzone((float)l.x / 32767.0f, 0.08f);
  float ly = apply_deadzone((float)l.y / 32767.0f, 0.08f);
  float rx = apply_deadzone((float)r.x / 32767.0f, 0.08f);
  float ry = apply_deadzone(-(float)r.y / 32767.0f, 0.08f);
  float hx = ((buttons & HidNpadButton_Right) ? 1.0f : 0.0f) - ((buttons & HidNpadButton_Left) ? 1.0f : 0.0f);
  float hy = ((buttons & HidNpadButton_Up)    ? 1.0f : 0.0f) - ((buttons & HidNpadButton_Down) ? 1.0f : 0.0f);

  g_ob_buttons = mask;
  g_ob_stick_x = lx;
  g_ob_stick_y = ly;
  g_ob_look_x  = rx;
  g_ob_look_y  = ry;
  g_ob_hat_x   = hx;
  g_ob_hat_y   = hy;
}

int mb_owns_call(const char *cls, const char *name) {
  if (!name) return 0;
  /* OpenBonkGameActivity methods invoked on currentActivity (even if resolved on generic Activity/Object) */
  if (!strcmp(name, "pollOpenBonkInput") ||
      !strcmp(name, "getOpenBonkControllerButtons") ||
      !strcmp(name, "getOpenBonkControllerRevision") ||
      !strcmp(name, "setOpenBonkPointerCapture") ||
      !strcmp(name, "markMenuReady"))
    return 1;
  /* Launcher Intent extras */
  if (!strcmp(name, "getIntExtra") ||
      !strcmp(name, "getStringExtra") ||
      !strcmp(name, "getBooleanExtra"))
    return 1;
  if (!cls) return 0;
  return has(cls, "com/megabonk/") ||
         has(cls, "com.megabonk.") ||
         has(cls, "com/openbonk/") ||
         has(cls, "com.openbonk.");
}

void *mb_dispatch_object(void *recv, const void *id_, va_list va) {
  const struct FakeID *id = id_;
  const char *cls = id->cls, *m = id->name;
  (void)recv;

  if (!strcmp(m, "pollOpenBonkInput")) {
    /* Exact 12-float layout from OpenBonkGameActivity.pollOpenBonkInput():
     *   [0] stickX, [1] stickY, [2] hatX, [3] hatY,
     *   [4] mouseX, [5] mouseY, [6] pointerCaptured, [7] rightMouseDown,
     *   [8] lookX,  [9] lookY,  [10] controllerAxes, [11] controllerLookAxes
     */
    float out[12];
    out[0]  = g_ob_stick_x;
    out[1]  = g_ob_stick_y;
    out[2]  = g_ob_hat_x;
    out[3]  = g_ob_hat_y;
    out[4]  = 0.0f;
    out[5]  = 0.0f;
    out[6]  = 0.0f;
    out[7]  = 0.0f;
    out[8]  = g_ob_look_x;
    out[9]  = g_ob_look_y;
    out[10] = 1.0f; /* hardware controllerAxes always active on Switch */
    out[11] = 1.0f; /* hardware controllerLookAxes always active on Switch */
    if (!g_ob_logged) {
      g_ob_logged = 1;
      debugPrintf("[openbonk] pollOpenBonkInput() active (Switch Joy-Con/Pro bridge)\n");
    }
    return jni_make_floatarray(out, 12);
  }

  if (!strcmp(m, "getStringExtra")) {
    const char *key = jni_string_utf(va_arg(va, void *));
    if (key && !strcmp(key, "openbonk_player_name")) {
      if (sd2_config.debug) debugPrintf("[openbonk] Intent.getStringExtra(%s) -> Bánh Mì\n", key);
      return jni_make_string("Bánh Mì");
    }
    return jni_make_string("");
  }

  if (has(cls, "megabonk") || has(cls, "openbonk")) {
    if (sd2_config.debug) debugPrintf("[openbonk] STUB obj %s.%s%s\n", cls, m, id->sig);
    return NULL;
  }

  return NULL;
}

uint64_t mb_dispatch_int(void *recv, const void *id_, va_list va) {
  const struct FakeID *id = id_;
  const char *cls = id->cls, *m = id->name;
  (void)recv;

  if (!strcmp(m, "getOpenBonkControllerButtons"))
    return (uint64_t)(uint32_t)g_ob_buttons;

  if (!strcmp(m, "getOpenBonkControllerRevision"))
    return 1;

  if (!strcmp(m, "getIntExtra")) {
    const char *key = jni_string_utf(va_arg(va, void *));
    int def = va_arg(va, int);
    if (key && !strcmp(key, "megabonk_launcher_touch_mode")) {
      debugPrintf("[openbonk] Intent.getIntExtra(%s) -> 0 (Controller Mode)\n", key);
      return 0; /* 0 = Controller mode, hides virtual touch controls */
    }
    return (uint64_t)(uint32_t)def;
  }

  if (!strcmp(m, "getBooleanExtra")) {
    const char *key = jni_string_utf(va_arg(va, void *));
    int def = va_arg(va, int);
    (void)key;
    return (uint64_t)(def ? 1 : 0);
  }

  if (!strcmp(m, "acknowledgeControlChoice")) {
    debugPrintf("[openbonk] SplitDataLauncher.acknowledgeControlChoice -> true\n");
    return 1;
  }

  if (has(cls, "megabonk") || has(cls, "openbonk")) {
    if (sd2_config.debug) debugPrintf("[openbonk] STUB int %s.%s%s\n", cls, m, id->sig);
    return 0;
  }

  return 0;
}

void mb_dispatch_void(void *recv, const void *id_, va_list va) {
  const struct FakeID *id = id_;
  const char *cls = id->cls, *m = id->name;
  (void)recv; (void)va;

  if (!strcmp(m, "setOpenBonkPointerCapture") || !strcmp(m, "markMenuReady")) {
    if (sd2_config.debug) debugPrintf("[openbonk] %s() -> ok (no-op)\n", m);
    return;
  }
  if (has(cls, "megabonk") || has(cls, "openbonk")) {
    if (sd2_config.debug) debugPrintf("[openbonk] STUB void %s.%s%s\n", cls, m, id->sig);
  }
}

int mb_pref_get_int(const char *key, int def_val, int *handled) {
  if (handled) *handled = 0;
  if (!key) return def_val;

  /* AndroidPerformanceSettings.cs reads "openbonk_launcher" SharedPreferences */
  if (!strcmp(key, "render_resolution_percent")) {
    /* Negative value encodes exact short side in pixels (-240..-2160). */
    int h = sd2_config.height;
    if (h >= 240 && h <= 1080) {
      if (handled) *handled = 1;
      return -h;
    }
    return 100;
  }
  if (!strcmp(key, "render_aspect")) {
    if (handled) *handled = 1;
    return 16; /* 16:9 PC aspect ratio */
  }
  if (!strcmp(key, "low_performance_mode")) {
    if (handled) *handled = 1;
    return sd2_config.low_perf ? 1 : 0;
  }
  if (!strcmp(key, "Screenmanager Resolution Width")) {
    extern int screen_width;
    if (handled) *handled = 1;
    return screen_width > 0 ? screen_width : sd2_config.width;
  }
  if (!strcmp(key, "Screenmanager Resolution Height")) {
    extern int screen_height;
    if (handled) *handled = 1;
    return screen_height > 0 ? screen_height : sd2_config.height;
  }
  return def_val;
}
