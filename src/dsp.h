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

static const int16_t SAT[194] = {0, 512, 1024, 1535, 2046, 2555, 3064, 3571, 4077, 4581, 5083, 5583, 6081, 6576, 7068, 7557, 8043, 8526, 9006, 9481, 9953, 10421, 10885, 11344, 11799, 12249, 12695, 13136, 13572, 14003, 14428, 14849, 15264, 15673, 16077, 16476, 16869, 17256, 17637, 18013, 18383, 18747, 19104, 19456, 19802, 20142, 20477, 20805, 21127, 21443, 21753, 22057, 22356, 22648, 22935, 23215, 23490, 23759, 24023, 24281, 24533, 24779, 25020, 25256, 25486, 25711, 25931, 26145, 26354, 26559, 26758, 26952, 27142, 27326, 27506, 27682, 27852, 28019, 28180, 28338, 28491, 28640, 28785, 28926, 29063, 29196, 29326, 29451, 29573, 29692, 29807, 29918, 30027, 30132, 30233, 30332, 30427, 30520, 30610, 30696, 30780, 30862, 30940, 31016, 31090, 31161, 31230, 31296, 31360, 31422, 31482, 31539, 31595, 31649, 31700, 31750, 31798, 31844, 31889, 31931, 31972, 32012, 32050, 32086, 32121, 32155, 32187, 32218, 32248, 32276, 32303, 32330, 32354, 32378, 32401, 32423, 32443, 32463, 32482, 32500, 32517, 32533, 32549, 32564, 32577, 32591, 32603, 32615, 32626, 32637, 32647, 32656, 32665, 32673, 32681, 32689, 32696, 32702, 32708, 32714, 32719, 32724, 32728, 32732, 32736, 32740, 32743, 32746, 32749, 32751, 32753, 32755, 32757, 32759, 32760, 32761, 32763, 32764, 32764, 32765, 32766, 32766, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767};
static inline int32_t sat15(int32_t v) { /* a smooth tanh, +-32767: x (27 + x^2) / (27 + 9 x^2), up to 3 */
  int32_t a = v < 0 ? -v : v;
  a = a > 98304 ? 98304 : a;
  int32_t k = a >> 9, y = SAT[k] + ((SAT[k + 1] - SAT[k]) * (a & 511) >> 9);
  return (y ^ v >> 31) - (v >> 31); /* (no jump) */
}
#endif
