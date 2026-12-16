/*
 * A capture's samples as console text, for servoterm-cli --capture (one
 * format for shared/comps/scope.c and shared/comps/acap.c):
 *   scope begin nch=N n=SAMPLES dt=SECONDS pre=SAMPLES_BEFORE_TRIGGER
 *   scope chC NAME min=V max=V                 one line per channel
 *   scope data BASE64 CRC16                    16 bit per sample, (v - min) /
 *                                              (max - min) * 65535, little
 *                                              endian, time major, channels
 *                                              interleaved; 24 samples a line
 *   scope end lines=L
 * The CRC is CRC-16/CCITT-FALSE of the line's bytes.
 */
#pragma once
#include <stdint.h>
#include <stdio.h>

static inline uint16_t capdump_crc16(const uint8_t *d, int n) {
  uint16_t c = 0xffff;
  for(int i = 0; i < n; i++) {
    c ^= (uint16_t)d[i] << 8;
    for(int b = 0; b < 8; b++) {
      c = c & 0x8000 ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
  }
  return c;
}

static inline void capdump_b64(const uint8_t *in, int n, char *out) {
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int o = 0;
  for(int i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++]   = t[(v >> 18) & 63];
    out[o++]   = t[(v >> 12) & 63];
    out[o++]   = i + 1 < n ? t[(v >> 6) & 63] : '=';
    out[o++]   = i + 2 < n ? t[v & 63] : '=';
  }
  out[o] = 0;
}

// the data lines and the end line: n samples of nch channels, get(ctx, i, c)
// the value of sample i (0 the oldest) of channel c; mn / mx each channel's
// range. Returns the number of data lines.
static inline int capdump_data(uint32_t n, uint32_t nch, float (*get)(void *, uint32_t, uint32_t), void *ctx,
                               const float *mn, const float *mx) {
  uint8_t raw[48];
  char line[72];
  int k = 0, lines = 0;
  for(uint32_t i = 0; i < n; i++) {
    for(uint32_t c = 0; c < nch; c++) {
      float v    = get(ctx, i, c);
      float span = mx[c] - mn[c];
      uint16_t q = span > 0.0f ? (uint16_t)((v - mn[c]) / span * 65535.0f + 0.5f) : 0;
      raw[k++]   = q & 0xff;
      raw[k++]   = q >> 8;
      if(k == sizeof(raw) || (i == n - 1 && c == nch - 1)) {
        capdump_b64(raw, k, line);
        printf("scope data %s %04x\n", line, capdump_crc16(raw, k));
        k = 0;
        lines++;
      }
    }
  }
  printf("scope end lines=%d\n", lines);
  return lines;
}
