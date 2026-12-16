/*
 * acap: the accelerometer's capture scope and crash detector, at the
 * sensor's own rate (brdmot's docs/brdhead_hw.md §9). For a board where the samples
 * are not streamed (brdhead: smart serial or classic CAN): the samples are kept in RAM
 * around a trigger and downloaded afterwards over the console (smart
 * serial, CAN or USB); only the crash flag is real time.
 *
 * Reads vibbuf (shared/vibbuf.h, filled by the IIS3DWB driver at 26.667
 * kHz; vibsim in the simulator). One reader: not with vib on the same
 * board.
 *
 *   acap0.en = 1          take the samples (0: drained, nothing kept)
 *   acap0.div = 8         keep the mean of every div samples (1..64):
 *                         8 = 3.33 kHz for settling, 1 = the full 26.7 kHz
 *   acap0.pre = 0.2       share of the capture before the trigger
 *   acap0.len = 8192      samples per axis (64..ACAP_MEM): a short capture
 *                         downloads sooner over a ~0.9 kB/s console (1667 =
 *                         0.5 s at div 8: 17 kB of text, ~19 s; 8192: 83 kB)
 *   acap0.mode = 0        0 single, 1 normal (re-armed after each dump)
 *   acap0.arm             a rising edge arms (also: acaparm)
 *   acap0.trig            rising through 0.5 triggers: LinuxCNC's command
 *                         (e.g. a move ended), seen at the next rt period
 *   acap0.trig_g = 0      > 0: |a| (gravity out) at or over it triggers
 *                         (also: acaptrig forces)
 *   acap0.stamp           any value, recorded at the trigger in tstamp:
 *                         link the CAN SYNC counter to line the capture up
 *                         with LinuxCNC's own (halscope) trace
 *   acap0.shock_lim = 8   g; |a| (gravity out) at or over it latches crash
 *                         and keeps the largest |a| in shock (0: off);
 *                         reset = 1 clears both
 *   acap0.a               |a| now (the largest in the last rt period), g
 *   acap0.state           0 idle, 1 armed, 2 triggered, 3 done
 *   acap0.depth, dt       samples per axis, seconds between them
 *   acap0.lost            samples the buffer dropped (rt too late)
 * Memory: ACAP_MEM samples of x y z as int16 (8192: 48 KB). Gravity is
 * taken out by a 2 Hz low pass of each axis (for the thresholds only: the
 * capture keeps the raw samples, gravity included).
 * Commands: acaparm, acaptrig, acapstat, acapdump (shared/capdump.h's
 * format: servoterm-cli --capture FILE --capture-comp acap).
 */
#include "acap_comp.h"
#include "commands.h"
#include "hal.h"
#include "defines.h"
#include "vibbuf.h"
#include "capdump.h"
#include <stdio.h>
#include <math.h>

HAL_COMP(acap);

HAL_PIN(en);
HAL_PIN(div);
HAL_PIN(pre);
HAL_PIN(len);
HAL_PIN(mode);
HAL_PIN(arm);
HAL_PIN(trig);
HAL_PIN(trig_g);
HAL_PIN(stamp);
HAL_PIN(tstamp);
HAL_PIN(shock_lim);
HAL_PIN(crash);
HAL_PIN(shock);
HAL_PIN(reset);
HAL_PIN(a);
HAL_PIN(state);
HAL_PIN(depth);
HAL_PIN(dt);
HAL_PIN(lost);

#ifndef ACAP_MEM
#define ACAP_MEM 8192
#endif
enum { S_IDLE, S_ARMED, S_TRIG, S_DONE };

static int16_t acap_buf[ACAP_MEM][3];

struct acap_ctx_t {
  uint32_t depth, post, wp, count, div, divc;
  int32_t sum[3];
  float lp[3], g;  // gravity per axis; g per count of the capture
  int lp_init, hit;
  float last_trig, last_arm, dt;
  volatile int force, arm_cmd;
};

static struct acap_ctx_t *g_ctx;
static struct acap_pin_ctx_t *g_pins;

static void nrt_init(void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  struct acap_ctx_t *ctx      = (struct acap_ctx_t *)ctx_ptr;
  struct acap_pin_ctx_t *pins = (struct acap_pin_ctx_t *)pin_ptr;
  PIN(en)        = 1;
  PIN(div)       = 8;
  PIN(pre)       = 0.2;
  PIN(len)       = ACAP_MEM;
  PIN(shock_lim) = 8;
  PIN(depth)     = ACAP_MEM;
  g_ctx          = ctx;
  g_pins         = pins;
}

static void do_arm(struct acap_ctx_t *ctx, struct acap_pin_ctx_t *pins, float fs) {
  ctx->depth = (uint32_t)CLAMP(PIN(len), 64, ACAP_MEM);
  ctx->post  = ctx->depth - (uint32_t)(CLAMP(PIN(pre), 0.0, 1.0) * ctx->depth);
  if(ctx->post < 1) {
    ctx->post = 1;
  }
  ctx->div = (uint32_t)CLAMP(PIN(div), 1, 64);
  ctx->wp = ctx->count = ctx->divc = 0;
  ctx->sum[0] = ctx->sum[1] = ctx->sum[2] = 0;
  ctx->hit = ctx->force = 0;
  ctx->g      = vibbuf.g_per_lsb;
  ctx->dt     = fs > 0.0f ? ctx->div / fs : 0.0f;
  PIN(depth)  = ctx->depth;
  PIN(dt)     = ctx->dt;
  PIN(state)  = S_ARMED;
}

// a stored sample: trigger it if a hit is pending and the pre part is full
static void store(struct acap_ctx_t *ctx, struct acap_pin_ctx_t *pins) {
  int16_t *s = acap_buf[ctx->wp];
  for(int i = 0; i < 3; i++) {
    int32_t m = ctx->sum[i] / (int32_t)ctx->div;
    s[i]      = (int16_t)CLAMP(m, -32768, 32767);
    ctx->sum[i] = 0;
  }
  ctx->wp = (ctx->wp + 1) % ctx->depth;
  ctx->count++;
  if((int)PIN(state) == S_ARMED) {
    if(ctx->count >= ctx->depth - ctx->post && (ctx->hit || ctx->force)) {
      ctx->count  = 1;  // counts the post samples from the trigger sample
      PIN(tstamp) = PIN(stamp);
      PIN(state)  = ctx->post <= 1 ? S_DONE : S_TRIG;
    }
    ctx->hit = ctx->force = 0;  // a hit before the pre part is full is not a trigger
  } else if(ctx->count >= ctx->post) {
    PIN(state) = S_DONE;
  }
}

static void rt_func(float period, void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  (void)period;
  struct acap_ctx_t *ctx      = (struct acap_ctx_t *)ctx_ptr;
  struct acap_pin_ctx_t *pins = (struct acap_pin_ctx_t *)pin_ptr;
  float fs                    = vibbuf.fs;
  PIN(lost)                   = vibbuf.dropped;
  if(PIN(arm) > 0.0f && ctx->last_arm <= 0.0f) {
    ctx->arm_cmd = 1;
  }
  ctx->last_arm = PIN(arm);
  if(ctx->arm_cmd) {
    ctx->arm_cmd = 0;
    do_arm(ctx, pins, fs);
  }
  if(PIN(reset) > 0.0f) {
    PIN(crash) = 0;
    PIN(shock) = 0;
    PIN(reset) = 0;
  }
  int st = (int)PIN(state);
  if(PIN(trig) >= 0.5f && ctx->last_trig < 0.5f && st == S_ARMED) {
    ctx->hit = 1;  // the next stored sample
  }
  ctx->last_trig = PIN(trig);
  if(PIN(en) <= 0.0f || fs <= 0.0f) {
    vibbuf.rd = vibbuf.wr;
    return;
  }
  float g    = vibbuf.g_per_lsb;
  float k    = 2.0f * (float)M_PI * 2.0f / fs;  // 2 Hz
  float lim  = PIN(shock_lim), tg = PIN(trig_g);
  float amax = 0.0f;
  while(vibbuf_count(&vibbuf)) {
    vib_xyz_t r  = vibbuf_get(&vibbuf);
    float raw[3] = {r.x * g, r.y * g, r.z * g};
    if(!ctx->lp_init) {
      ctx->lp_init = 1;
      for(int i = 0; i < 3; i++) {
        ctx->lp[i] = raw[i];
      }
    }
    float m2 = 0.0f;
    for(int i = 0; i < 3; i++) {
      ctx->lp[i] += (raw[i] - ctx->lp[i]) * k;
      float d = raw[i] - ctx->lp[i];
      m2 += d * d;
    }
    amax = MAX(amax, m2);
    if(lim > 0.0f && m2 >= lim * lim) {
      PIN(crash) = 1;
      PIN(shock) = MAX(PIN(shock), sqrtf(m2));
    }
    st = (int)PIN(state);
    if(st != S_ARMED && st != S_TRIG) {
      continue;
    }
    if(st == S_ARMED && tg > 0.0f && m2 >= tg * tg) {
      ctx->hit = 1;
    }
    ctx->sum[0] += r.x;
    ctx->sum[1] += r.y;
    ctx->sum[2] += r.z;
    if(++ctx->divc >= ctx->div) {
      ctx->divc = 0;
      store(ctx, pins);
    }
  }
  PIN(a) = sqrtf(amax);
}

void acap_arm(char *ptr) {
  (void)ptr;
  if(g_ctx) {
    g_ctx->arm_cmd = 1;
    printf("acap: armed\n");
  }
}
COMMAND("acaparm", acap_arm, "arm the accelerometer capture");

void acap_trig(char *ptr) {
  (void)ptr;
  if(g_ctx) {
    g_ctx->force = 1;
  }
}
COMMAND("acaptrig", acap_trig, "force the accelerometer capture's trigger");

static const char *state_name[] = {"idle", "armed", "triggered", "done"};

void acap_stat(char *ptr) {
  (void)ptr;
  if(!g_ctx) {
    printf("acap: not loaded\n");
    return;
  }
  struct acap_pin_ctx_t *pins = g_pins;
  printf("acap: %s, 3 axes x %lu samples, dt %g s, crash %d (%g g)\n", state_name[(int)CLAMP(PIN(state), 0, 3)],
         (unsigned long)g_ctx->depth, (double)g_ctx->dt, (int)PIN(crash), (double)PIN(shock));
}
COMMAND("acapstat", acap_stat, "accelerometer capture state");

static float acap_get(void *ctx_ptr, uint32_t i, uint32_t c) {
  struct acap_ctx_t *ctx = (struct acap_ctx_t *)ctx_ptr;
  return acap_buf[(ctx->wp + i) % ctx->depth][c] * ctx->g;  // the oldest sample is at wp
}

void acap_dump(char *ptr) {
  (void)ptr;
  if(!g_ctx) {
    printf("acap: not loaded\n");
    return;
  }
  struct acap_ctx_t *ctx      = g_ctx;
  struct acap_pin_ctx_t *pins = g_pins;
  if((int)PIN(state) != S_DONE) {
    printf("acap: no capture (%s)\n", state_name[(int)CLAMP(PIN(state), 0, 3)]);
    return;
  }
  uint32_t n = ctx->depth;
  float mn[3], mx[3];
  for(uint32_t c = 0; c < 3; c++) {
    int16_t lo = acap_buf[0][c], hi = lo;
    for(uint32_t i = 1; i < n; i++) {
      lo = MIN(lo, acap_buf[i][c]);
      hi = MAX(hi, acap_buf[i][c]);
    }
    mn[c] = lo * ctx->g;
    mx[c] = hi * ctx->g;
  }
  printf("scope begin nch=3 n=%lu dt=%g pre=%lu\n", (unsigned long)n, (double)ctx->dt,
         (unsigned long)(ctx->depth - ctx->post));
  static const char ax[] = "xyz";
  for(uint32_t c = 0; c < 3; c++) {
    printf("scope ch%lu acap0.%c_g min=%.9g max=%.9g\n", (unsigned long)c, ax[c], (double)mn[c], (double)mx[c]);
  }
  capdump_data(n, 3, acap_get, ctx, mn, mx);
  if(PIN(mode) >= 1) {
    ctx->arm_cmd = 1;
  }
}
COMMAND("acapdump", acap_dump, "download the accelerometer capture (g)");

hal_comp_t acap_comp_struct = {
    .name      = "acap",
    .nrt       = 0,
    .rt        = rt_func,
    .frt       = 0,
    .nrt_init  = nrt_init,
    .rt_start  = 0,
    .frt_start = 0,
    .rt_stop   = 0,
    .frt_stop  = 0,
    .ctx_size  = sizeof(struct acap_ctx_t),
    .pin_count = sizeof(struct acap_pin_ctx_t) / sizeof(struct hal_pin_inst_t),
};
