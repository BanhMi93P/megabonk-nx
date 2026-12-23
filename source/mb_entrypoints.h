/* mb_entrypoints.h -- UnityPlayer native methods recovered from
 * OpenBonk 0.1.45.apk lib/arm64-v8a/libunity.so (Unity 2023.2.22f1, arm64).
 *
 * Extracted by walking R_AARCH64_RELATIVE relocations in 24-byte JNINativeMethod
 * strides { const char *name; const char *sig; void *fn; }.
 * Runtime resolves by NAME from RegisterNatives capture; these RVAs cross-check.
 *
 * CRITICAL ABI differences vs wod-nx (2020.3) and miside-nx (Unity 6):
 *   - initJni:           (Landroid/content/Context;I)V   -> 4 C args (env, thiz, ctx, 0)
 *   - nativeInjectEvent: (Landroid/view/InputEvent;)Z    -> 3 C args (env, thiz, ev)
 *   - nativeUnityPlayerSetRunning: (Z)V                  -> MUST call with 1 before loop!
 */
#ifndef MB_ENTRYPOINTS_H
#define MB_ENTRYPOINTS_H

#include <stdint.h>

#define OFF_initJni                           0x009203a8 /* (Landroid/content/Context;I)V */
#define OFF_nativeDone                        0x0092041c /* ()Z */
#define OFF_nativeMemoryUsageChanged          0x009204ac /* (I)V */
#define OFF_nativePause                       0x00920500 /* ()Z */
#define OFF_nativeResume                      0x00920564 /* ()V */
#define OFF_nativeApplicationUnload           0x009205c4 /* ()V */
#define OFF_nativeFocusChanged                0x00920614 /* (Z)V */
#define OFF_nativeRecreateGfxState            0x00920678 /* (ILandroid/view/Surface;)V */
#define OFF_nativeSendSurfaceChangedEvent     0x009206e0 /* ()V */
#define OFF_nativeOnApplyWindowInsets         0x00920738 /* (Landroid/view/WindowInsets;)V */
#define OFF_nativeRender                      0x009208a4 /* ()Z */
#define OFF_nativeInjectEvent                 0x00920904 /* (Landroid/view/InputEvent;)Z */
#define OFF_nativeMuteMasterAudio             0x00921154 /* (Z)V */
#define OFF_nativeOrientationChanged          0x00921408 /* (II)V */
#define OFF_nativeUnityPlayerSetRunning       0x00921468 /* (Z)V */

typedef void    (*fn_initJni_u2023)(void *env, void *thiz, void *context, int display_id);
typedef void    (*fn_gfxstate)(void *env, void *thiz, int idx, void *surface);
typedef void    (*fn_v)(void *env, void *thiz);
typedef void    (*fn_vz)(void *env, void *thiz, uint8_t z);
typedef void    (*fn_vi)(void *env, void *thiz, int i);
typedef uint8_t (*fn_z)(void *env, void *thiz);
typedef uint8_t (*fn_inject)(void *env, void *thiz, void *event);

#endif /* MB_ENTRYPOINTS_H */
