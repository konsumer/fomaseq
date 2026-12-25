/* fomaseq: exponentials and filters for the sampler (sampler.c) and the effects (fx.c). Integers only. */
#ifndef DSP_H
#define DSP_H
#include "song.h"
#include "tables.h"

/* 2^(cents / 1200), Q16 (1 .. 2^31) */
static inline uint32_t exp2c(int32_t cents) {
  uint32_t c = (uint32_t)(clampi(cents, -19200, 17900) + 19200), oct = c / 1200u, r = c - oct * 1200u, s = r / 100u, f = r - s * 100u;
  uint32_t a = SEMI[s], b = s == 11 ? 131072u : SEMI[s + 1];
  a += (b - a) * f / 100u;
  return oct >= 16 ? a << (oct - 16) : a >> (16 - oct);
}
/* 1/100 dB -> a gain, Q16 */
static inline uint32_t db_gain(int32_t cdb) { return cdb <= -9000 ? 0 : exp2c(cdb * 2041 >> 10); }

/* a cutoff in cents above MIDI note 0 -> tan(pi fc / fs), Q20 */
static inline int32_t cut_g(int32_t cents) {
  uint32_t c = (uint32_t)clampi(cents, 0, 13900), s = c / 100u, f = c - s * 100u;
  return (int32_t)(CUT_G[s] + (CUT_G[s + 1] - CUT_G[s]) * f / 100u);
}

/* the trapezoidal state variable filter: low, band and high pass at once; stable however fast it's swept */
typedef struct {
  int32_t a1, a2, a3, k; /* Q15, Q30, Q30, Q16 */
} svfc_t;
typedef struct {
  int32_t c1, c2; /* the signal's units, Q6 */
} svfs_t;

static inline void svf_coef(svfc_t *f, int32_t g20, int32_t k16) {
  int64_t g = g20;
  uint32_t den = (uint32_t)((1 << 15) + ((g * (g + (k16 << 4))) >> 25)); /* 1 + g (g + k), Q15; g up to 6.3 */
  uint32_t a1 = 0x80000000u / den;                                       /* Q16 */
  f->a1 = (int32_t)(a1 >> 1);
  f->a2 = (int32_t)(((int64_t)a1 * g) >> 6); /* Q30 */
  f->a3 = (int32_t)(((int64_t)f->a2 * g) >> 20);
  f->k = k16;
}
static inline int32_t svf_step(const svfc_t *f, svfs_t *s, int32_t x, int32_t *bp) { /* returns the low pass */
  int32_t v0 = x * 64, v3 = v0 - s->c2;
  int32_t v1 = (int32_t)((((int64_t)f->a1 * s->c1) >> 15) + (((int64_t)f->a2 * v3) >> 30));
  int32_t v2 = s->c2 + (int32_t)(((int64_t)f->a2 * s->c1 + (int64_t)f->a3 * v3) >> 30);
  s->c1 = clampi(2 * v1 - s->c1, -(1 << 28), 1 << 28);
  s->c2 = clampi(2 * v2 - s->c2, -(1 << 28), 1 << 28);
  *bp = v1 >> 6;
  return v2 >> 6;
}
/* a one-pole low pass's coefficient, Q16: g / (1 + g) */
static inline int32_t pole_coef(int32_t g20) { return (int32_t)(((uint32_t)g20 << 9) / ((uint32_t)((1 << 20) + g20) >> 7)); }

static inline int32_t sat15(int32_t v) { /* a smooth tanh, +-32767 */
  int32_t s = clampi(v, -98304, 98304), u2 = (int32_t)((int64_t)s * s >> 15);
  int32_t r = ((27 * 32768 + u2) << 10) / ((27 * 32768 + 9 * u2) >> 5);
  return (int32_t)((int64_t)s * r >> 15);
}
#endif
