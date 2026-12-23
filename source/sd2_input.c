/* sd2_input.c -- Switch HID -> Unity input.
 *
 * STATUS: the sampling half is real; the injection half is NOT implemented. The
 * game will boot and render with this file as-is and will not respond to input.
 * See PORT_PLAN milestone [I].
 *
 * WHY THIS DOES NOT SAMPLE HID ITSELF.
 * An earlier draft of this file called padUpdate/hidGetTouchScreenStates
 * directly. That was wrong twice over: it duplicated work, and it was strictly
 * worse than what the substrate already does. android_native_feed_hid()
 * (android_native_unity.c) drives nx_pointer.c, which merges the touchscreen,
 * the analogue-stick cursor, gyro aiming and a USB mouse into ONE pointer
 * stream, maps it into render space, flips to Unity's bottom-left origin, and
 * hands the result to the slot tracker in sd2_touch.c. That path was
 * orphaned when main.c was rewritten -- nothing called it. This file calls it,
 * and reads the tracked state back out.
 *
 * WHY NOT THE badpiggies_nx APPROACH.
 * Bad Piggies hooked UnityEngine.Input.get_touchCount / GetMouseButton / GetTouch
 * at known il2cpp RVAs. CloverPit ships Rewired (Rewired_Android.dll and
 * Rewired_Core.dll are in its assembly list), which reads through its own device
 * abstraction, so hooking UnityEngine.Input can miss the path the game actually
 * consults. The engine-level route is nativeInjectEvent, which is what the Java
 * UnityPlayer calls for every real touch and key event.
 *
 * WHAT IS LEFT TO DO.
 * nativeInjectEvent(env, thiz, InputEvent, deviceId) takes a Java jobject that
 * Unity then queries back through JNI -- getActionMasked, getPointerCount,
 * getPointerId, getX, getY, getSource, getKeyCode, getEventTime... So the
 * remaining work is a stateful fake MotionEvent/KeyEvent in jni_fake.c whose
 * getters answer from the state below, the same trick unity_jni.c already uses
 * for InputStream. Source bits for the pads should be
 * SOURCE_GAMEPAD | SOURCE_JOYSTICK so Unity enumerates a controller through its
 * normal device path and Rewired picks it up; CloverPit is gamepad-native on
 * desktop, so that may be all it needs.
 *
 * MIT.
 */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <switch.h>

#include "util.h"
#include "config.h"
#include "sd2_config.h"
#include "jni_fake.h"
#include "android_native_unity.h"
#include "sd2_touch.h"
#include "mb_entrypoints.h"
#include "mb_jni.h"

/* android.view.InputDevice source bits, for when the events get built. */
#define ASOURCE_KEYBOARD     0x00000101
#define ASOURCE_GAMEPAD      0x00000401
#define ASOURCE_TOUCHSCREEN  0x00001002
#define ASOURCE_JOYSTICK     0x01000010

/* Device ids handed to nativeInjectEvent. Any stable nonzero pair works; Unity
 * uses them to bucket events per physical device. */
#define CP_DEVICE_PAD        1
#define CP_DEVICE_TOUCH      2

static uint64_t g_buttons_prev;
static int      g_warned;

static int64_t input_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void pump_touch_inject(void *env, void *thiz, fn_inject inject, int64_t now_ms) {
  static int touch_ready;
  static struct { uint32_t finger_id; float x, y; } active[10];
  static int active_n;
  static int64_t touch_down_ms;
  static int logged_down, logged_up;

  if (!touch_ready) { hidInitializeTouchScreen(); touch_ready = 1; }
  HidTouchScreenState tstate = {0};
  hidGetTouchScreenStates(&tstate, 1);

  float sx = (screen_width  > 0) ? ((float)screen_width  / 1280.0f) : 1.0f;
  float sy = (screen_height > 0) ? ((float)screen_height / 720.0f)  : 1.0f;

  int count = (tstate.count > 10) ? 10 : (int)tstate.count;
  uint32_t cur_id[10];
  float    cur_x[10], cur_y[10];
  for (int i = 0; i < count; i++) {
    cur_id[i] = tstate.touches[i].finger_id;
    cur_x[i]  = (float)tstate.touches[i].x * sx;
    cur_y[i]  = (float)tstate.touches[i].y * sy;
  }

  /* 1. Lift removed fingers (emit ACTION_POINTER_UP or ACTION_UP before shrinking) */
  for (int i = 0; i < active_n; ) {
    int still_down = 0;
    for (int j = 0; j < count; j++) {
      if (cur_id[j] == active[i].finger_id) { still_down = 1; break; }
    }
    if (!still_down) {
      int pids[10]; float xs[10], ys[10];
      for (int k = 0; k < active_n; k++) {
        pids[k] = (int)active[k].finger_id;
        xs[k]   = active[k].x;
        ys[k]   = active[k].y;
      }
      int act = (active_n > 1) ? (6 | (i << 8)) : 1; /* ACTION_POINTER_UP / ACTION_UP */
      void *ev = jni_make_touch_event(act, active_n, pids, xs, ys,
                                      touch_down_ms, now_ms, CP_DEVICE_TOUCH);
      uint8_t ok = inject(env, thiz, ev);
      if (logged_up < 10) {
        logged_up++;
        debugPrintf("[input] touch UP #%d @ (%.1f, %.1f) n=%d -> ret=%u\n",
                    logged_up, active[i].x, active[i].y, active_n - 1, (unsigned)ok);
      }
      for (int k = i; k + 1 < active_n; k++) active[k] = active[k + 1];
      active_n--;
    } else {
      i++;
    }
  }

  /* 2. Check motion among surviving fingers */
  int moved = 0;
  for (int i = 0; i < active_n; i++) {
    for (int j = 0; j < count; j++) {
      if (cur_id[j] == active[i].finger_id) {
        if (fabsf(cur_x[j] - active[i].x) > 0.5f || fabsf(cur_y[j] - active[i].y) > 0.5f)
          moved = 1;
        active[i].x = cur_x[j];
        active[i].y = cur_y[j];
        break;
      }
    }
  }
  if (moved && active_n > 0) {
    int pids[10]; float xs[10], ys[10];
    for (int k = 0; k < active_n; k++) {
      pids[k] = (int)active[k].finger_id;
      xs[k]   = active[k].x;
      ys[k]   = active[k].y;
    }
    void *ev = jni_make_touch_event(2 /* ACTION_MOVE */, active_n, pids, xs, ys,
                                    touch_down_ms, now_ms, CP_DEVICE_TOUCH);
    inject(env, thiz, ev);
  }

  /* 3. Press newly added fingers */
  for (int j = 0; j < count; j++) {
    int already = 0;
    for (int i = 0; i < active_n; i++) {
      if (active[i].finger_id == cur_id[j]) { already = 1; break; }
    }
    if (!already && active_n < 10) {
      int idx = active_n++;
      active[idx].finger_id = cur_id[j];
      active[idx].x = cur_x[j];
      active[idx].y = cur_y[j];
      if (active_n == 1) touch_down_ms = now_ms;
      int pids[10]; float xs[10], ys[10];
      for (int k = 0; k < active_n; k++) {
        pids[k] = (int)active[k].finger_id;
        xs[k]   = active[k].x;
        ys[k]   = active[k].y;
      }
      int act = (active_n == 1) ? 0 : (5 | (idx << 8)); /* ACTION_DOWN / ACTION_POINTER_DOWN */
      void *ev = jni_make_touch_event(act, active_n, pids, xs, ys,
                                      touch_down_ms, now_ms, CP_DEVICE_TOUCH);
      uint8_t ok = inject(env, thiz, ev);
      if (logged_down < 10) {
        logged_down++;
        debugPrintf("[input] touch DOWN #%d @ (%.1f, %.1f) n=%d -> ret=%u\n",
                    logged_down, cur_x[j], cur_y[j], active_n, (unsigned)ok);
      }
    }
  }
}

static void pump_pad_inject(void *env, void *thiz, fn_inject inject, int64_t now_ms,
                            uint64_t buttons, uint64_t changed,
                            HidAnalogStickState l, HidAnalogStickState r) {
  static const struct { uint64_t bit; int keycode; } keymap[] = {
    { HidNpadButton_A,      96  }, /* KEYCODE_BUTTON_A */
    { HidNpadButton_B,      97  }, /* KEYCODE_BUTTON_B */
    { HidNpadButton_X,      99  }, /* KEYCODE_BUTTON_X */
    { HidNpadButton_Y,      100 }, /* KEYCODE_BUTTON_Y */
    { HidNpadButton_L,      102 }, /* KEYCODE_BUTTON_L1 */
    { HidNpadButton_R,      103 }, /* KEYCODE_BUTTON_R1 */
    { HidNpadButton_ZL,     104 }, /* KEYCODE_BUTTON_L2 */
    { HidNpadButton_ZR,     105 }, /* KEYCODE_BUTTON_R2 */
    { HidNpadButton_StickL, 106 }, /* KEYCODE_BUTTON_THUMBL */
    { HidNpadButton_StickR, 107 }, /* KEYCODE_BUTTON_THUMBR */
    { HidNpadButton_Plus,   108 }, /* KEYCODE_BUTTON_START */
    { HidNpadButton_Minus,  109 }, /* KEYCODE_BUTTON_SELECT */
    { HidNpadButton_Up,     19  }, /* KEYCODE_DPAD_UP */
    { HidNpadButton_Down,   20  }, /* KEYCODE_DPAD_DOWN */
    { HidNpadButton_Left,   21  }, /* KEYCODE_DPAD_LEFT */
    { HidNpadButton_Right,  22  }, /* KEYCODE_DPAD_RIGHT */
  };
  static int logged_key;

  for (size_t i = 0; i < sizeof(keymap) / sizeof(keymap[0]); i++) {
    if (changed & keymap[i].bit) {
      int down = (buttons & keymap[i].bit) != 0;
      if (!logged_key) {
        logged_key = 1;
        debugPrintf("[input] first key injected keycode=%d down=%d\n", keymap[i].keycode, down);
      }
      void *ev = jni_make_key_event(down ? 0 : 1, keymap[i].keycode,
                                    ASOURCE_GAMEPAD | ASOURCE_KEYBOARD,
                                    CP_DEVICE_PAD, now_ms, now_ms);
      inject(env, thiz, ev);
    }
  }

  float lx = l.x / 32767.0f, ly = -(l.y / 32767.0f);
  float rx = r.x / 32767.0f, ry = -(r.y / 32767.0f);
  if (fabsf(lx) < 0.08f) lx = 0.0f;
  if (fabsf(ly) < 0.08f) ly = 0.0f;
  if (fabsf(rx) < 0.08f) rx = 0.0f;
  if (fabsf(ry) < 0.08f) ry = 0.0f;
  float hat_x = ((buttons & HidNpadButton_Right) ? 1.0f : 0.0f) - ((buttons & HidNpadButton_Left) ? 1.0f : 0.0f);
  float hat_y = ((buttons & HidNpadButton_Down)  ? 1.0f : 0.0f) - ((buttons & HidNpadButton_Up)   ? 1.0f : 0.0f);
  float lt = (buttons & HidNpadButton_ZL) ? 1.0f : 0.0f;
  float rt = (buttons & HidNpadButton_ZR) ? 1.0f : 0.0f;

  static float plx, ply, prx, pry, phx, phy, plt, prt;
  if (fabsf(lx - plx) > 0.01f || fabsf(ly - ply) > 0.01f ||
      fabsf(rx - prx) > 0.01f || fabsf(ry - pry) > 0.01f ||
      fabsf(hat_x - phx) > 0.01f || fabsf(hat_y - phy) > 0.01f ||
      fabsf(lt - plt) > 0.01f || fabsf(rt - prt) > 0.01f) {
    plx = lx; ply = ly; prx = rx; pry = ry;
    phx = hat_x; phy = hat_y; plt = lt; prt = rt;
    static int logged_joy;
    if (!logged_joy) {
      logged_joy = 1;
      debugPrintf("[input] first joystick injected lx=%.2f ly=%.2f rx=%.2f ry=%.2f\n",
                  lx, ly, rx, ry);
    }
    void *ev = jni_make_joystick_event(CP_DEVICE_PAD, now_ms,
                                       lx, ly, rx, ry, hat_x, hat_y, lt, rt);
    inject(env, thiz, ev);
  }
}

/* Snapshot of the pad, kept so the injection code can diff edges when it lands. */
uint64_t cp_input_buttons(void)      { return g_buttons_prev; }

void cp_pump_input(void *env, void *thiz, fn_inject inject) {
#if CP_ENABLE_POINTER_INPUT
  /* Drives nx_pointer -> sd2_touch (touchscreen + stick cursor + gyro +
   * USB mouse, merged into one pointer stream). */
  android_native_feed_hid();

  cp_touch touches[NX_MAX_TOUCH];
  int ntouch = cp_touch_poll(touches, NX_MAX_TOUCH);
#else
  int ntouch = 0;
#endif

  /* Pad -> il2cpp hooks. android_native_feed_hid already called padUpdate on the
   * substrate's own PadState, so re-reading here would double-update; use a
   * separate handle that only samples, never advances. */
  static PadState pad;
  static int pad_ready;
  if (!pad_ready) { padInitializeDefault(&pad); pad_ready = 1; }
  padUpdate(&pad);
  uint64_t buttons = padGetButtons(&pad);
  HidAnalogStickState l = padGetStickPos(&pad, 0);
  HidAnalogStickState r = padGetStickPos(&pad, 1);

  /* Built-in FPS HUD toggle on L + R + Minus rising edge */
  {
    const uint64_t combo = HidNpadButton_L | HidNpadButton_R | HidNpadButton_Minus;
    if ((buttons & combo) == combo && (g_buttons_prev & combo) != combo) {
      sd2_config.show_fps = !sd2_config.show_fps;
      debugPrintf("[hud] show_fps=%d\n", sd2_config.show_fps);
    }
  }
  /* Manual PGO profile dump on L + R + Plus rising edge (no-op in non-PGO builds) */
  {
    extern void mb_pgo_dump_now(const char *reason);
    const uint64_t combo_pgo = HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus;
    if ((buttons & combo_pgo) == combo_pgo && (g_buttons_prev & combo_pgo) != combo_pgo) {
      mb_pgo_dump_now("hotkey-LR+Plus");
    }
  }

  /* Push HID pad state directly into OpenBonkGameActivity JNI bridge. */
  mb_input_update(buttons, l, r);

  uint64_t changed = buttons ^ g_buttons_prev;
  g_buttons_prev = buttons;

  if (!inject)
    return;

  int64_t now_ms = input_now_ms();
  pump_touch_inject(env, thiz, inject, now_ms);
  pump_pad_inject(env, thiz, inject, now_ms, buttons, changed, l, r);
  (void)ntouch;

  if (!g_warned) {
    g_warned = 1;
    debugPrintf("[input] OpenBonkGameActivity JNI + Unity nativeInjectEvent (touch+pad) wired\n");
  }
}
