/* wod_aaudio.c -- Android libaaudio.so -> libnx audout bridge for World of Demons.
 *
 * libil2cpp.so translates iOS AudioUnit/CoreAudio calls from Wwise directly into
 * 20 AAudio_* calls. We drive a dedicated high-priority audout pump thread that
 * requests PCM frames from Wwise's dataCallback and submits double/triple
 * buffered 48 kHz stereo int16 PCM to Horizon audout.
 */
#include <malloc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "util.h"
#include "libc_shim.h"
#include "wod_aaudio.h"

/* AAudio constants matching Android NDK <aaudio/AAudio.h> */
enum {
  AAUDIO_OK = 0,
  AAUDIO_ERROR_BASE = -900,
  AAUDIO_ERROR_DISCONNECTED = -899,
  AAUDIO_ERROR_ILLEGAL_ARGUMENT = -898,
  AAUDIO_ERROR_INTERNAL = -896,
  AAUDIO_ERROR_INVALID_STATE = -895,
  AAUDIO_ERROR_UNIMPLEMENTED = -890,
  AAUDIO_ERROR_TIMEOUT = -885,
};

enum {
  AAUDIO_STREAM_STATE_UNINITIALIZED = 0,
  AAUDIO_STREAM_STATE_UNKNOWN = 1,
  AAUDIO_STREAM_STATE_OPEN = 2,
  AAUDIO_STREAM_STATE_STARTING = 3,
  AAUDIO_STREAM_STATE_STARTED = 4,
  AAUDIO_STREAM_STATE_PAUSING = 5,
  AAUDIO_STREAM_STATE_PAUSED = 6,
  AAUDIO_STREAM_STATE_FLUSHING = 7,
  AAUDIO_STREAM_STATE_FLUSHED = 8,
  AAUDIO_STREAM_STATE_STOPPING = 9,
  AAUDIO_STREAM_STATE_STOPPED = 10,
  AAUDIO_STREAM_STATE_CLOSING = 11,
  AAUDIO_STREAM_STATE_CLOSED = 12,
};

enum {
  AAUDIO_FORMAT_UNSPECIFIED = 0,
  AAUDIO_FORMAT_PCM_I16 = 1,
  AAUDIO_FORMAT_PCM_FLOAT = 2,
};

enum {
  AAUDIO_CALLBACK_RESULT_CONTINUE = 0,
  AAUDIO_CALLBACK_RESULT_STOP = 1,
};

typedef int32_t (*aaudio_data_cb_t)(void *stream, void *userData, void *audioData, int32_t numFrames);
typedef void    (*aaudio_err_cb_t)(void *stream, void *userData, int32_t error);

typedef struct {
  int32_t          format;
  int32_t          channels;
  int32_t          sample_rate;
  int32_t          perf_mode;
  int32_t          sharing_mode;
  int32_t          direction;
  int32_t          device_id;
  int32_t          buf_cap;
  int32_t          cb_frames;
  aaudio_data_cb_t data_cb;
  void            *data_user;
  aaudio_err_cb_t  err_cb;
  void            *err_user;
} AAudioBuilder;

#define WOD_AAUDIO_BUFS        3
#define WOD_AAUDIO_BURST       512
#define WOD_AAUDIO_RATE        48000

typedef struct {
  int32_t          format;
  int32_t          channels;
  int32_t          sample_rate;
  int32_t          frames_per_burst;
  int32_t          buf_cap;
  int32_t          buf_size;
  int32_t          device_id;
  volatile int32_t state;
  volatile int     run_thread;
  aaudio_data_cb_t data_cb;
  void            *data_user;
  aaudio_err_cb_t  err_cb;
  void            *err_user;
  Thread           thread;
  int              thread_created;
  Mutex            lock;
  CondVar          cond;
  AudioOutBuffer   aud_bufs[WOD_AAUDIO_BUFS];
  void            *pcm_bufs[WOD_AAUDIO_BUFS];
  float           *float_scratch;
  int              audout_ready;
} AAudioStreamObj;

static AAudioStreamObj *g_active_stream = NULL;

static inline int16_t f32_to_i16(float v) {
  if (v >  1.0f) v =  1.0f;
  if (v < -1.0f) v = -1.0f;
  return (int16_t)(v * 32767.0f);
}

static inline float catmull_rom(float p0, float p1, float p2, float p3, float t) {
  float a = -0.5f * p0 + 1.5f * p1 - 1.5f * p2 + 0.5f * p3;
  float b =         p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
  float c = -0.5f * p0             + 0.5f * p2;
  return ((a * t + b) * t + c) * t + p1;
}

static void float_to_i16(const float *src, int16_t *dst, size_t samples) {
  for (size_t i = 0; i < samples; i++)
    dst[i] = f32_to_i16(src[i]);
}

static void aaudio_pump_main(void *arg) {
  AAudioStreamObj *st = (AAudioStreamObj *)arg;
  /* Install per-thread bionic TLS because Wwise/libil2cpp callbacks check stack canary! */
  uint8_t tls[BIONIC_TLS_SIZE] __attribute__((aligned(16)));
  install_bionic_tls(tls);

  const int src_frames = st->frames_per_burst;
  const int src_ch     = st->channels;
  const int src_rate   = st->sample_rate;
  const int dst_rate   = WOD_AAUDIO_RATE;
  const int dst_ch     = 2;
  const int need_resample = (src_rate != dst_rate);
  const int max_out_frames = need_resample
      ? (int)(((uint64_t)src_frames * (uint64_t)dst_rate) / (uint64_t)src_rate) + 4
      : src_frames;
  const size_t max_data_bytes = (size_t)max_out_frames * (size_t)dst_ch * sizeof(int16_t);
  const size_t buf_bytes      = (max_data_bytes + 0xFFFu) & ~(size_t)0xFFFu;
  const uint64_t phase_step   = ((uint64_t)src_rate << 32) / (uint64_t)dst_rate;

  for (int i = 0; i < WOD_AAUDIO_BUFS; i++) {
    st->pcm_bufs[i] = memalign(0x1000, buf_bytes);
    memset(st->pcm_bufs[i], 0, buf_bytes);
    st->aud_bufs[i].next        = NULL;
    st->aud_bufs[i].buffer      = st->pcm_bufs[i];
    st->aud_bufs[i].buffer_size = buf_bytes;
    st->aud_bufs[i].data_size   = max_data_bytes;
    st->aud_bufs[i].data_offset = 0;
  }

  const size_t cb_bytes = (size_t)src_frames * (size_t)src_ch * sizeof(float);
  void *cb_buf = memalign(64, cb_bytes);
  float *src_stereo = need_resample
      ? (float *)memalign(64, (size_t)(src_frames + 3) * 2 * sizeof(float))
      : NULL;
  st->float_scratch = (float *)cb_buf;

  float hist[3][2];
  memset(hist, 0, sizeof(hist));
  uint64_t phase = 0;

  int primed = 0;
  int next_idx = 0;

  debugPrintf("[aaudio] pump thread started (src=%d Hz %dch -> audout=%d Hz %dch, fmt=%d, burst=%d, max_out=%d)\n",
              src_rate, src_ch, dst_rate, dst_ch, st->format, src_frames, max_out_frames);

  while (st->run_thread) {
    int cur_state = st->state;
    if (cur_state != AAUDIO_STREAM_STATE_STARTED) {
      memset(hist, 0, sizeof(hist));
      phase = 0;
      svcSleepThread(5000000ULL);
      continue;
    }

    AudioOutBuffer *out_buf = NULL;
    if (primed < WOD_AAUDIO_BUFS) {
      out_buf = &st->aud_bufs[primed++];
    } else {
      u32 rel_cnt = 0;
      AudioOutBuffer *rel = NULL;
      Result rc = audoutWaitPlayFinish(&rel, &rel_cnt, UINT64_MAX);
      if (R_FAILED(rc) || !rel) {
        out_buf = &st->aud_bufs[next_idx];
        next_idx = (next_idx + 1) % WOD_AAUDIO_BUFS;
      } else {
        out_buf = rel;
      }
    }

    int16_t *dst = (int16_t *)out_buf->buffer;
    memset(cb_buf, 0, cb_bytes);

    if (st->data_cb && st->state == AAUDIO_STREAM_STATE_STARTED) {
      int32_t cb_res = st->data_cb(st, st->data_user, cb_buf, src_frames);
      if (cb_res == AAUDIO_CALLBACK_RESULT_STOP) {
        st->state = AAUDIO_STREAM_STATE_STOPPED;
      }
    }

    int out_frames = 0;
    if (!need_resample) {
      if (st->format == AAUDIO_FORMAT_PCM_FLOAT) {
        const float *f = (const float *)cb_buf;
        if (src_ch == 2) {
          float_to_i16(f, dst, (size_t)src_frames * 2);
        } else {
          for (int i = 0; i < src_frames; i++) {
            int16_t s = f32_to_i16(f[i]);
            dst[i * 2 + 0] = s;
            dst[i * 2 + 1] = s;
          }
        }
      } else {
        const int16_t *s16 = (const int16_t *)cb_buf;
        if (src_ch == 2) {
          memcpy(dst, s16, (size_t)src_frames * 2 * sizeof(int16_t));
        } else {
          for (int i = 0; i < src_frames; i++) {
            int16_t s = s16[i];
            dst[i * 2 + 0] = s;
            dst[i * 2 + 1] = s;
          }
        }
      }
      out_frames = src_frames;
    } else if (src_stereo) {
      memcpy(src_stereo, hist, sizeof(hist));
      float *dst_f = src_stereo + 6;
      if (st->format == AAUDIO_FORMAT_PCM_FLOAT) {
        const float *f = (const float *)cb_buf;
        if (src_ch == 2) {
          memcpy(dst_f, f, (size_t)src_frames * 2 * sizeof(float));
        } else {
          for (int i = 0; i < src_frames; i++) {
            dst_f[i * 2 + 0] = f[i];
            dst_f[i * 2 + 1] = f[i];
          }
        }
      } else {
        const int16_t *s16 = (const int16_t *)cb_buf;
        const float inv = 1.0f / 32768.0f;
        if (src_ch == 2) {
          for (int i = 0; i < src_frames * 2; i++)
            dst_f[i] = (float)s16[i] * inv;
        } else {
          for (int i = 0; i < src_frames; i++) {
            float v = (float)s16[i] * inv;
            dst_f[i * 2 + 0] = v;
            dst_f[i * 2 + 1] = v;
          }
        }
      }

      while ((phase >> 32) < (uint64_t)src_frames && out_frames < max_out_frames) {
        uint32_t idx = (uint32_t)(phase >> 32);
        float t = (float)(phase & 0xFFFFFFFFu) * (1.0f / 4294967296.0f);
        for (int c = 0; c < 2; c++) {
          float v = catmull_rom(src_stereo[(idx + 0) * 2 + c],
                                src_stereo[(idx + 1) * 2 + c],
                                src_stereo[(idx + 2) * 2 + c],
                                src_stereo[(idx + 3) * 2 + c], t);
          dst[out_frames * 2 + c] = f32_to_i16(v);
        }
        out_frames++;
        phase += phase_step;
      }
      memcpy(hist, &src_stereo[(size_t)src_frames * 2], sizeof(hist));
      phase -= ((uint64_t)src_frames << 32);
    }

    if (out_frames > 0) {
      out_buf->data_size = (size_t)out_frames * (size_t)dst_ch * sizeof(int16_t);
      armDCacheFlush(dst, out_buf->data_size);
      audoutAppendAudioOutBuffer(out_buf);
    }
  }

  free(src_stereo);
  free(cb_buf);
  st->float_scratch = NULL;
  for (int i = 0; i < WOD_AAUDIO_BUFS; i++) {
    free(st->pcm_bufs[i]);
    st->pcm_bufs[i] = NULL;
  }
  debugPrintf("[aaudio] pump thread stopped\n");
}

static int32_t shim_AAudio_createStreamBuilder(AAudioBuilder **out) {
  if (!out) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  AAudioBuilder *b = (AAudioBuilder *)calloc(1, sizeof(AAudioBuilder));
  if (!b) return AAUDIO_ERROR_INTERNAL;
  b->format = AAUDIO_FORMAT_PCM_FLOAT;
  b->channels = 2;
  b->sample_rate = WOD_AAUDIO_RATE;
  *out = b;
  return AAUDIO_OK;
}

static int32_t shim_AAudioStreamBuilder_delete(AAudioBuilder *b) {
  free(b);
  return AAUDIO_OK;
}

static void shim_AAudioStreamBuilder_setFormat(AAudioBuilder *b, int32_t fmt) {
  if (b) b->format = fmt;
}
static void shim_AAudioStreamBuilder_setChannelCount(AAudioBuilder *b, int32_t ch) {
  if (b) b->channels = ch;
}
static void shim_AAudioStreamBuilder_setSampleRate(AAudioBuilder *b, int32_t rate) {
  if (b) b->sample_rate = rate;
}
static void shim_AAudioStreamBuilder_setPerformanceMode(AAudioBuilder *b, int32_t mode) {
  if (b) b->perf_mode = mode;
}
static void shim_AAudioStreamBuilder_setSharingMode(AAudioBuilder *b, int32_t mode) {
  if (b) b->sharing_mode = mode;
}
static void shim_AAudioStreamBuilder_setDirection(AAudioBuilder *b, int32_t dir) {
  if (b) b->direction = dir;
}
static void shim_AAudioStreamBuilder_setDeviceId(AAudioBuilder *b, int32_t id) {
  if (b) b->device_id = id;
}
static void shim_AAudioStreamBuilder_setBufferCapacityInFrames(AAudioBuilder *b, int32_t frames) {
  if (b) b->buf_cap = frames;
}
static void shim_AAudioStreamBuilder_setFramesPerDataCallback(AAudioBuilder *b, int32_t frames) {
  if (b) b->cb_frames = frames;
}
static void shim_AAudioStreamBuilder_setDataCallback(AAudioBuilder *b, aaudio_data_cb_t cb, void *user) {
  if (b) { b->data_cb = cb; b->data_user = user; }
}
static void shim_AAudioStreamBuilder_setErrorCallback(AAudioBuilder *b, aaudio_err_cb_t cb, void *user) {
  if (b) { b->err_cb = cb; b->err_user = user; }
}

static int32_t shim_AAudioStreamBuilder_openStream(AAudioBuilder *b, AAudioStreamObj **stream_out) {
  if (!b || !stream_out) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  AAudioStreamObj *st = (AAudioStreamObj *)calloc(1, sizeof(AAudioStreamObj));
  if (!st) return AAUDIO_ERROR_INTERNAL;

  st->format = (b->format == AAUDIO_FORMAT_PCM_I16) ? AAUDIO_FORMAT_PCM_I16 : AAUDIO_FORMAT_PCM_FLOAT;
  st->channels = (b->channels == 1 || b->channels == 2) ? b->channels : 2;
  st->sample_rate = (b->sample_rate >= 8000 && b->sample_rate <= 96000)
                      ? b->sample_rate : WOD_AAUDIO_RATE;
  st->frames_per_burst = (b->cb_frames >= 64 && b->cb_frames <= 4096) ? b->cb_frames : WOD_AAUDIO_BURST;
  st->buf_cap = (b->buf_cap >= st->frames_per_burst * 2) ? b->buf_cap : (st->frames_per_burst * 4);
  st->buf_size = st->frames_per_burst * 2;
  st->device_id = b->device_id ? b->device_id : 1;
  st->data_cb = b->data_cb;
  st->data_user = b->data_user;
  st->err_cb = b->err_cb;
  st->err_user = b->err_user;
  st->state = AAUDIO_STREAM_STATE_OPEN;
  mutexInit(&st->lock);
  condvarInit(&st->cond);

  Result rc = audoutInitialize();
  if (R_SUCCEEDED(rc)) {
    rc = audoutStartAudioOut();
    st->audout_ready = R_SUCCEEDED(rc);
    if (!st->audout_ready)
      debugPrintf("[aaudio] audoutStartAudioOut failed: 0x%x\n", rc);
  } else {
    debugPrintf("[aaudio] audoutInitialize failed: 0x%x\n", rc);
  }

  g_active_stream = st;
  *stream_out = st;
  debugPrintf("[aaudio] openStream: asked %d Hz %d ch fmt=%d -> stream %d Hz (audout %d Hz 2ch resample=%d) burst=%d audout=%d\n",
              b->sample_rate, b->channels, b->format, st->sample_rate,
              WOD_AAUDIO_RATE, (st->sample_rate != WOD_AAUDIO_RATE || st->channels != 2) ? 1 : 0,
              st->frames_per_burst, st->audout_ready);
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_requestStart(AAudioStreamObj *st) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  mutexLock(&st->lock);
  st->state = AAUDIO_STREAM_STATE_STARTED;
  if (!st->thread_created && st->audout_ready) {
    st->run_thread = 1;
    Result rc = threadCreate(&st->thread, aaudio_pump_main, st, NULL, 0x20000, 0x24, -2);
    if (R_SUCCEEDED(rc)) {
      threadStart(&st->thread);
      st->thread_created = 1;
    } else {
      debugPrintf("[aaudio] threadCreate failed: 0x%x\n", rc);
    }
  }
  condvarWakeAll(&st->cond);
  mutexUnlock(&st->lock);
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_requestStop(AAudioStreamObj *st) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  mutexLock(&st->lock);
  st->state = AAUDIO_STREAM_STATE_STOPPED;
  condvarWakeAll(&st->cond);
  mutexUnlock(&st->lock);
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_requestPause(AAudioStreamObj *st) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  mutexLock(&st->lock);
  st->state = AAUDIO_STREAM_STATE_PAUSED;
  condvarWakeAll(&st->cond);
  mutexUnlock(&st->lock);
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_requestFlush(AAudioStreamObj *st) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  mutexLock(&st->lock);
  st->state = AAUDIO_STREAM_STATE_FLUSHED;
  condvarWakeAll(&st->cond);
  mutexUnlock(&st->lock);
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_waitForStateChange(AAudioStreamObj *st, int32_t input_state,
                                                    int32_t *next_state, int64_t timeout_ns) {
  (void)timeout_ns;
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  int32_t cur = st->state;
  if (next_state) *next_state = cur;
  (void)input_state;
  return AAUDIO_OK;
}

static int32_t shim_AAudioStream_getState(AAudioStreamObj *st) {
  return st ? st->state : AAUDIO_STREAM_STATE_CLOSED;
}

static int32_t shim_AAudioStream_getSampleRate(AAudioStreamObj *st) {
  return st ? st->sample_rate : WOD_AAUDIO_RATE;
}

static int32_t shim_AAudioStream_getFramesPerBurst(AAudioStreamObj *st) {
  return st ? st->frames_per_burst : WOD_AAUDIO_BURST;
}

static int32_t shim_AAudioStream_getBufferCapacityInFrames(AAudioStreamObj *st) {
  return st ? st->buf_cap : (WOD_AAUDIO_BURST * 4);
}

static int32_t shim_AAudioStream_getBufferSizeInFrames(AAudioStreamObj *st) {
  return st ? st->buf_size : (WOD_AAUDIO_BURST * 2);
}

static int32_t shim_AAudioStream_setBufferSizeInFrames(AAudioStreamObj *st, int32_t numFrames) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  if (numFrames < st->frames_per_burst) numFrames = st->frames_per_burst;
  if (numFrames > st->buf_cap) numFrames = st->buf_cap;
  st->buf_size = numFrames;
  return st->buf_size;
}

static int32_t shim_AAudioStream_getDeviceId(AAudioStreamObj *st) {
  return st ? st->device_id : 1;
}

static int32_t shim_AAudioStream_getXRunCount(AAudioStreamObj *st) {
  (void)st;
  return 0;
}

static int32_t shim_AAudioStream_isMMapUsed(AAudioStreamObj *st) {
  (void)st;
  return 0;
}

static int32_t shim_AAudioStream_close(AAudioStreamObj *st) {
  if (!st) return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
  st->run_thread = 0;
  st->state = AAUDIO_STREAM_STATE_CLOSED;
  if (st->thread_created) {
    threadWaitForExit(&st->thread);
    threadClose(&st->thread);
    st->thread_created = 0;
  }
  if (st->audout_ready) {
    audoutStopAudioOut();
    audoutExit();
    st->audout_ready = 0;
  }
  if (g_active_stream == st)
    g_active_stream = NULL;
  free(st);
  return AAUDIO_OK;
}

static const char *shim_AAudio_convertResultToText(int32_t returnCode) {
  switch (returnCode) {
    case AAUDIO_OK: return "AAUDIO_OK";
    case AAUDIO_ERROR_DISCONNECTED: return "AAUDIO_ERROR_DISCONNECTED";
    case AAUDIO_ERROR_ILLEGAL_ARGUMENT: return "AAUDIO_ERROR_ILLEGAL_ARGUMENT";
    case AAUDIO_ERROR_INVALID_STATE: return "AAUDIO_ERROR_INVALID_STATE";
    case AAUDIO_ERROR_TIMEOUT: return "AAUDIO_ERROR_TIMEOUT";
    default: return "AAUDIO_ERROR";
  }
}

void wod_aaudio_shutdown(void) {
  if (g_active_stream)
    shim_AAudioStream_close(g_active_stream);
}

DynLibFunction wod_aaudio_imports[] = {
  { "AAudio_createStreamBuilder",                (uintptr_t)&shim_AAudio_createStreamBuilder },
  { "AAudioStreamBuilder_delete",                (uintptr_t)&shim_AAudioStreamBuilder_delete },
  { "AAudioStreamBuilder_setFormat",             (uintptr_t)&shim_AAudioStreamBuilder_setFormat },
  { "AAudioStreamBuilder_setChannelCount",       (uintptr_t)&shim_AAudioStreamBuilder_setChannelCount },
  { "AAudioStreamBuilder_setSampleRate",         (uintptr_t)&shim_AAudioStreamBuilder_setSampleRate },
  { "AAudioStreamBuilder_setPerformanceMode",    (uintptr_t)&shim_AAudioStreamBuilder_setPerformanceMode },
  { "AAudioStreamBuilder_setSharingMode",        (uintptr_t)&shim_AAudioStreamBuilder_setSharingMode },
  { "AAudioStreamBuilder_setDirection",          (uintptr_t)&shim_AAudioStreamBuilder_setDirection },
  { "AAudioStreamBuilder_setDeviceId",           (uintptr_t)&shim_AAudioStreamBuilder_setDeviceId },
  { "AAudioStreamBuilder_setBufferCapacityInFrames", (uintptr_t)&shim_AAudioStreamBuilder_setBufferCapacityInFrames },
  { "AAudioStreamBuilder_setFramesPerDataCallback",  (uintptr_t)&shim_AAudioStreamBuilder_setFramesPerDataCallback },
  { "AAudioStreamBuilder_setDataCallback",       (uintptr_t)&shim_AAudioStreamBuilder_setDataCallback },
  { "AAudioStreamBuilder_setErrorCallback",      (uintptr_t)&shim_AAudioStreamBuilder_setErrorCallback },
  { "AAudioStreamBuilder_openStream",            (uintptr_t)&shim_AAudioStreamBuilder_openStream },
  { "AAudioStream_close",                        (uintptr_t)&shim_AAudioStream_close },
  { "AAudioStream_requestStart",                 (uintptr_t)&shim_AAudioStream_requestStart },
  { "AAudioStream_requestStop",                  (uintptr_t)&shim_AAudioStream_requestStop },
  { "AAudioStream_requestPause",                 (uintptr_t)&shim_AAudioStream_requestPause },
  { "AAudioStream_requestFlush",                 (uintptr_t)&shim_AAudioStream_requestFlush },
  { "AAudioStream_waitForStateChange",           (uintptr_t)&shim_AAudioStream_waitForStateChange },
  { "AAudioStream_getState",                     (uintptr_t)&shim_AAudioStream_getState },
  { "AAudioStream_getSampleRate",                (uintptr_t)&shim_AAudioStream_getSampleRate },
  { "AAudioStream_getFramesPerBurst",            (uintptr_t)&shim_AAudioStream_getFramesPerBurst },
  { "AAudioStream_getBufferCapacityInFrames",    (uintptr_t)&shim_AAudioStream_getBufferCapacityInFrames },
  { "AAudioStream_getBufferSizeInFrames",        (uintptr_t)&shim_AAudioStream_getBufferSizeInFrames },
  { "AAudioStream_setBufferSizeInFrames",        (uintptr_t)&shim_AAudioStream_setBufferSizeInFrames },
  { "AAudioStream_getDeviceId",                  (uintptr_t)&shim_AAudioStream_getDeviceId },
  { "AAudioStream_getXRunCount",                 (uintptr_t)&shim_AAudioStream_getXRunCount },
  { "AAudioStream_isMMapUsed",                   (uintptr_t)&shim_AAudioStream_isMMapUsed },
  { "AAudio_convertResultToText",                (uintptr_t)&shim_AAudio_convertResultToText },
};

const int wod_aaudio_imports_num = (int)(sizeof(wod_aaudio_imports) / sizeof(wod_aaudio_imports[0]));
