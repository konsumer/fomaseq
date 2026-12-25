/* fomaseq's effects. Each bus (and the master) has two slots, one into the next; any effect goes in either. Delay,
 * reverb, chorus and flanger need memory for what they remember: they share one arena, given out when an effect is
 * chosen and taken back when it goes. When it is full the effect is passed by (fx_memory: the screen says so).
 *
 * Every effect works on a stereo block of CTL frames in place, with four parameters of 0..127. The ones with a MIX
 * replace the sound at 127 (a bus that tracks send to) and blend below it (a bus tracks go through, the master).
 * This code runs in audio(): integers only. */
#include "dsp.h"

const char *const FX_NAME[FXS] = {"OFF", "DELAY", "REVERB", "CHORUS", "FLANGER", "PHASER", "FILTER", "DRIVE", "CRUSH", "EQ", "COMP", "DUCK", "TREMOLO", "RINGMOD"};
const char *const FX_PARAM[FXS][4] = {
    {"-", "-", "-", "-"},
    {"TIME", "FDBK", "TONE", "MIX"},
    {"SIZE", "DAMP", "LCUT", "MIX"},
    {"RATE", "DPTH", "FDBK", "MIX"},
    {"RATE", "DPTH", "FDBK", "MIX"},
    {"RATE", "DPTH", "FDBK", "MIX"},
    {"CUT", "RESO", "RATE", "DPTH"},
    {"TYPE", "DRIV", "TONE", "MIX"},
    {"BITS", "RATE", "TONE", "MIX"},
    {"LOW", "MID", "HIGH", "FREQ"},
    {"THRS", "RATO", "RLSE", "GAIN"},
    {"KEY", "AMNT", "RLSE", "ATCK"},
    {"RATE", "DPTH", "PAN", "SHAP"},
    {"FREQ", "FINE", "SWEP", "MIX"},
};
const uint8_t FX_DEFAULT[FXS][4] = {{0, 0, 0, 0}, {64, 60, 80, 127}, {80, 50, 20, 127}, {40, 60, 0, 127}, {20, 90, 80, 70}, {30, 100, 60, 64}, {64, 30, 30, 0}, {16, 40, 100, 127}, {40, 40, 127, 127}, {64, 64, 64, 60}, {80, 50, 50, 40}, {0, 90, 50, 10}, {60, 80, 0, 0}, {50, 64, 0, 64}};
const char *const DRIVE_NAME[DRIVES] = {"SOFT", "HARD", "TUBE", "DIODE", "FUZZ", "FOLD", "WAVE", "RECT", "OCTV"};

#define UNITS ((BUSES + 1) * SLOTS)
#define ARENA 118784u
static int16_t arena[ARENA / 2] POOL;

typedef struct {
  uint8_t type, none; /* what is set up; none: there was no memory */
  int16_t *mem;
  uint32_t size; /* samples */
  uint32_t pos, ph;
  int32_t lp[8], hp[2], a, b, dc[4]; /* what each effect keeps between blocks */
  uint16_t at[16];
  svfs_t f[6];
  uint32_t quiet; /* blocks with nothing in and nothing out */
} fx_t;
static fx_t unit[UNITS];

/* ---- the reverb's lines: Freeverb's combs, and allpasses for each side, at half the rate */
static const uint16_t COMB[8] = {558, 594, 639, 678, 711, 745, 779, 809}, ALLP[8] = {278, 221, 171, 113, 289, 232, 182, 124};
#define REVERB_LEN (558 + 594 + 639 + 678 + 711 + 745 + 779 + 809 + 278 + 221 + 171 + 113 + 289 + 232 + 182 + 124)
#define DELAY_SIDE 12288u /* a side's line, at half the rate: 557 ms */
#define CHORUS_LEN 2048u
#define FLANGE_LEN 1024u /* a side */

static void set_up(int u, int type) { /* another effect: memory for it, cleared */
  static const uint32_t NEED[FXS] = {[FX_DELAY] = 2 * DELAY_SIDE, [FX_REVERB] = REVERB_LEN, [FX_CHORUS] = 2 * CHORUS_LEN, [FX_FLANGER] = 2 * FLANGE_LEN};
  fx_t *x = &unit[u];
  uint32_t need = NEED[type], at = 0;
  uint8_t *z = (uint8_t *)x;
  for (uint32_t i = 0; i < sizeof *x; i++) {
    z[i] = 0;
  }
  x->type = (uint8_t)type;
  if (!need) {
    return;
  }
  for (int again = 1; again;) { /* the first gap it fits */
    again = 0;
    for (int i = 0; i < UNITS; i++) {
      uint32_t lo = unit[i].mem ? (uint32_t)(unit[i].mem - arena) : 0;
      if (unit[i].mem && at < lo + unit[i].size && lo < at + need) {
        at = lo + unit[i].size;
        again = 1;
      }
    }
  }
  if (at + need > ARENA / 2) {
    x->none = 1;
    return;
  }
  x->mem = arena + at;
  x->size = need;
  for (uint32_t i = 0; i < need; i++) {
    x->mem[i] = 0;
  }
}
int fx_memory(int bus, int slot) { return !unit[bus * SLOTS + slot].none; }

/* ---- helpers */
static uint32_t rate_inc(int r) { /* an LFO's step a block: 0.03 .. 12 Hz */
  return (uint32_t)(((uint64_t)exp2c(r * 81) * 93500u) >> 16);
}
static inline int32_t tri(uint32_t ph) { /* -32768 .. 32767 */
  int32_t s = (int32_t)(ph >> 15);
  return s < 65536 ? s - 32768 : 98303 - s;
}
static inline int32_t clip16(int32_t v) { return clampi(v, -32767, 32767); }
static inline int32_t blend(int32_t dry, int32_t wet, int mix) { /* all of both in the middle */
  int32_t w = mix >= 64 ? 128 : mix * 2, d = mix <= 64 ? 128 : (127 - mix) * 128 / 63;
  return (int32_t)(((int64_t)dry * d + (int64_t)wet * w) >> 7);
}
static inline int32_t mulz(int32_t a, int32_t b) { /* a * b (Q15), rounded toward 0: else a loop never quite dies out */
  int32_t p = a * b;
  return (p + ((p >> 31) & 32767)) >> 15;
}

static int32_t block_peak(const stereo_t *s) {
  int32_t p = 0;
  for (int i = 0; i < CTL; i++) {
    int32_t l = s->l[i] < 0 ? -s->l[i] : s->l[i], r = s->r[i] < 0 ? -s->r[i] : s->r[i];
    p = l > p ? l : p;
    p = r > p ? r : p;
  }
  return p;
}

/* ---- delay: ping-pong, in time with the song. The lines run at half the rate */
static const uint8_t TIMES[16] = {3, 4, 6, 8, 9, 12, 16, 18, 24, 32, 36, 48, 64, 72, 96, 144}; /* ticks (96 a beat) */
static void delay(fx_t *x, const uint8_t *p, stereo_t *s) {
  uint32_t len = TIMES[p[0] >> 3] * (beat_frames() / 2u) / 96u;
  while (len >= DELAY_SIDE) { /* (too long for the line: half of it) */
    len /= 2;
  }
  len = len < 16 ? 16 : len;
  int32_t fb = p[1] * 245, tone = pole_coef(cut_g(4500 + p[2] * 72));
  int16_t *l = x->mem, *r = x->mem + DELAY_SIDE;
  if (!x->a) {
    x->a = (int32_t)len << 8;
  }
  int32_t to = (int32_t)len << 8;
  for (int i = 0; i < CTL; i += 2) {
    x->a += (to - x->a) >> 8; /* a new time is swept to, as tape */
    if (to - x->a < 256 && x->a - to < 256) {
      x->a = to;
    }
    uint32_t whole = (uint32_t)x->a >> 8, frac = (uint32_t)x->a & 255, k = x->pos + DELAY_SIDE - whole;
    uint32_t k0 = k >= DELAY_SIDE ? k - DELAY_SIDE : k, k1 = k0 ? k0 - 1 : DELAY_SIDE - 1;
    int32_t wl = l[k0] + ((l[k1] - l[k0]) * (int32_t)frac >> 8), wr = r[k0] + ((r[k1] - r[k0]) * (int32_t)frac >> 8);
    int32_t in = (s->l[i] + s->r[i] + s->l[i + 1] + s->r[i + 1]) >> 2;
    x->lp[0] += (int32_t)(((int64_t)tone * (wr - x->lp[0])) >> 16);
    x->lp[1] += (int32_t)(((int64_t)tone * (wl - x->lp[1])) >> 16);
    l[x->pos] = (int16_t)clip16(in + mulz(x->lp[0], fb));
    r[x->pos] = (int16_t)clip16(mulz(x->lp[1], 32440));
    x->pos = x->pos + 1 == DELAY_SIDE ? 0 : x->pos + 1;
    int32_t ml = (x->lp[2] + wl) >> 1, mr = (x->lp[3] + wr) >> 1; /* back to the full rate */
    x->lp[2] = wl, x->lp[3] = wr;
    s->l[i] = blend(s->l[i], ml, p[3]), s->l[i + 1] = blend(s->l[i + 1], wl, p[3]);
    s->r[i] = blend(s->r[i], mr, p[3]), s->r[i + 1] = blend(s->r[i + 1], wr, p[3]);
  }
}

/* Freeverb's combs and allpasses, each a whole block at a time (their lines are all longer than one), at half the rate:
 * what they'd add over 11 kHz is damped anyway */
#define HALF (CTL / 2)
static void reverb(fx_t *x, const uint8_t *p, stereo_t *s) {
  int32_t fb = 22938 + p[0] * 9175 / 127, d1 = p[1] * 19660 / 127, damp = d1 * d1 >> 15; /* (a frame here is two) */
  int32_t cut = pole_coef(cut_g(p[2] * 60 + 2400)), y[HALF], l[HALF], r[HALF], hp = x->hp[0];
  for (int i = 0; i < HALF; i++) {
    int32_t in = (s->l[2 * i] + s->r[2 * i] + s->l[2 * i + 1] + s->r[2 * i + 1]) >> 2;
    hp += (int32_t)(((int64_t)cut * (in * 16 - hp)) >> 16);
    y[i] = (in - (hp >> 4)) >> 3;
    l[i] = r[i] = 0;
  }
  x->hp[0] = hp;
  int16_t *b = x->mem;
  for (int c = 0; c < 8; c++) {
    int32_t lp = x->lp[c], side = c & 1 ? -1 : 1;
    uint32_t at = x->at[c], len = COMB[c];
    for (uint32_t i = 0; i < HALF;) { /* up to the line's end, then from its start */
      uint32_t to = len - at < HALF - i ? i + len - at : HALF;
      int16_t *q = b + at;
      at = at + (to - i) == len ? 0 : at + (to - i);
      UNROLL
      for (; i < to; i++) {
        int32_t o = *q;
        lp = o + mulz(lp - o, damp);
        *q++ = (int16_t)clip16(y[i] + mulz(lp, fb));
        l[i] += o;
        r[i] += o * side;
      }
    }
    x->lp[c] = lp;
    x->at[c] = (uint16_t)at;
    b += len;
  }
  for (int i = 0; i < HALF; i++) {
    l[i] >>= 1;
  }
  for (int a = 0; a < 8; a++) {
    int32_t *w = a < 4 ? l : r;
    uint32_t at = x->at[8 + a], len = ALLP[a];
    for (uint32_t i = 0; i < HALF;) {
      uint32_t to = len - at < HALF - i ? i + len - at : HALF;
      int16_t *q = b + at;
      at = at + (to - i) == len ? 0 : at + (to - i);
      UNROLL
      for (; i < to; i++) {
        int32_t o = *q;
        *q++ = (int16_t)clip16(w[i] + o / 2);
        w[i] = o - w[i];
      }
    }
    x->at[8 + a] = (uint16_t)at;
    b += len;
  }
  int32_t l0 = x->dc[0], r0 = x->dc[1];
  for (int i = 0; i < HALF; i++) { /* back to the full rate */
    int32_t l1 = l[i], r1 = r[i];
    s->l[2 * i] = blend(s->l[2 * i], (l0 + l1) >> 1, p[3]), s->l[2 * i + 1] = blend(s->l[2 * i + 1], l1, p[3]);
    s->r[2 * i] = blend(s->r[2 * i], (r0 + r1) >> 1, p[3]), s->r[2 * i + 1] = blend(s->r[2 * i + 1], r1, p[3]);
    l0 = l1, r0 = r1;
  }
  x->dc[0] = l0, x->dc[1] = r0;
}

static inline int32_t tap(const int16_t *b, uint32_t mask, uint32_t pos, int32_t d) { /* d: Q8 samples back */
  uint32_t w = (uint32_t)d >> 8;
  int32_t y0 = b[(pos - w) & mask], y1 = b[(pos - w - 1) & mask];
  return y0 + ((y1 - y0) * (d & 255) >> 8);
}

static void sweep(fx_t *x, const uint8_t *p, stereo_t *s, uint32_t len, int32_t base, int32_t depth, int chorus) {
  int16_t *bl = x->mem, *br = x->mem + len;
  uint32_t inc = rate_inc(p[0]);
  int32_t fb = p[2] * (chorus ? 180 : 240);
  int32_t d0 = base + (int32_t)(((int64_t)tri(x->ph) * depth) >> 15), e0 = base + (int32_t)(((int64_t)tri(x->ph + 0x40000000u) * depth) >> 15);
  x->ph += inc;
  int32_t d1 = base + (int32_t)(((int64_t)tri(x->ph) * depth) >> 15), e1 = base + (int32_t)(((int64_t)tri(x->ph + 0x40000000u) * depth) >> 15);
  for (int i = 0; i < CTL; i++) {
    int32_t d = d0 + (d1 - d0) * i / CTL, e = e0 + (e1 - e0) * i / CTL;
    int32_t wl = tap(bl, len - 1, x->pos, d), wr = tap(br, len - 1, x->pos, e);
    if (chorus) { /* a second voice, the other way round */
      wl = (wl + tap(br, len - 1, x->pos, 2 * base - e)) * 3 >> 2;
      wr = (wr + tap(bl, len - 1, x->pos, 2 * base - d)) * 3 >> 2;
    }
    x->pos++;
    bl[x->pos & (len - 1)] = (int16_t)clip16(s->l[i] + mulz(clip16(wl), fb));
    br[x->pos & (len - 1)] = (int16_t)clip16(s->r[i] + mulz(clip16(wr), fb));
    s->l[i] = blend(s->l[i], wl, p[3]);
    s->r[i] = blend(s->r[i], wr, p[3]);
  }
}

static void phaser(fx_t *x, const uint8_t *p, stereo_t *s) {
  x->ph += rate_inc(p[0]);
  int32_t fb = p[2] * 230;
  for (int c = 0; c < 2; c++) {
    int32_t *b = c ? s->r : s->l, a = pole_coef(cut_g(7200 + (sine(x->ph + (c ? 0x40000000u : 0)) * p[1] >> 16) * 38));
    int32_t last = c ? x->b : x->a;
    for (int i = 0; i < CTL; i++) {
      int32_t y = b[i] + mulz(clip16(last), fb);
      for (int k = 0; k < 4; k++) { /* four allpasses */
        svfs_t *z = &x->f[k];
        int32_t *m = c ? &z->c2 : &z->c1, v = (int32_t)(((int64_t)a * (y * 32 - *m)) >> 16), lp = v + *m;
        *m = lp + v;
        y = (lp >> 4) - y;
      }
      last = y;
      b[i] = blend(b[i], y, p[3]);
    }
    *(c ? &x->b : &x->a) = last;
  }
}

static void dj_filter(fx_t *x, const uint8_t *p, stereo_t *s) { /* one knob: low pass below the middle, high pass above */
  int cut = p[0] * 16;
  if (p[3]) {
    x->ph += rate_inc(p[2]);
    cut += sine(x->ph) * p[3] >> 13;
  }
  cut = clampi(cut, 0, 2032);
  if (cut > 1008 && cut < 1040 && !p[3]) {
    return;
  }
  int high = cut >= 1024;
  svfc_t c;
  svf_coef(&c, cut_g(high ? 2000 + (cut - 1024) * 9 : 4000 + cut * 9), 92682 - p[1] * 700);
  for (int ch = 0; ch < 2; ch++) {
    int32_t *b = ch ? s->r : s->l, bp;
    for (int i = 0; i < CTL; i++) {
      int32_t v = clampi(b[i], -262144, 262144), y = svf_step(&c, &x->f[ch], v, &bp);
      b[i] = high ? v - (int32_t)(((int64_t)c.k * bp) >> 16) - y : y;
    }
  }
}

static int32_t fold(int32_t v) { /* a triangle fold back into +-32768 */
  uint32_t p = (uint32_t)(v + 32768) & 131071;
  return p < 65536 ? (int32_t)p - 32768 : 98304 - (int32_t)p;
}
static int32_t shape(int32_t x, int type, int d) { /* fomajam's distortions, d: 0..127 */
  int32_t v;
  switch (type) {
    case 1:
      return clampi(x * (256 + d * 16) >> 8, -24000, 24000);
    case 2: /* TUBE: more on one side (even harmonics) */
      v = clampi(x * (256 + d * 10) >> 8, -98304, 98304);
      return sat15(v + (int32_t)((int64_t)v * (v < 0 ? -v : v) >> 15) * d / 254);
    case 3: /* DIODE: soft above, a hard knee below */
      v = x * (256 + d * 14) >> 8;
      return v > 0 ? sat15(v) : clampi(v, -14000, 0) + sat15(v - clampi(v, -14000, 0)) / 8;
    case 4:
      v = x * (512 + d * 48) >> 8;
      return clampi(v, -12000, 20000) * 3 / 2;
    case 5:
      return fold(x * (256 + d * 20) >> 8);
    case 6: { /* WAVE: a fold with round tops */
      int64_t s = fold(x * (256 + d * 20) >> 8);
      return (int32_t)(s * 3 / 2 - (s * s * s >> 31));
    }
    case 7: /* RECT: rectified in as it turns: an octave up, fuzzy */
      v = sat15(x * (256 + d * 8) >> 8);
      return (clip16(x) * (127 - d) + (v < 0 ? -v : v) * 2 * d) / 127;
    case 8: /* OCTV: a full rectifier into a soft knee */
      v = (x < 0 ? -x : x) * 2 - 16384;
      return sat15(v * (256 + d * 14) >> 8);
    default:
      return sat15(x * (256 + d * 14) >> 8);
  }
}

static void drive(fx_t *x, const uint8_t *p, stereo_t *s) {
  int type = p[0] * DRIVES >> 7;
  int32_t tone = pole_coef(cut_g(5500 + p[2] * 65));
  for (int c = 0; c < 2; c++) {
    int32_t *b = c ? s->r : s->l;
    for (int i = 0; i < CTL; i++) {
      int32_t v = shape(clampi(b[i], -98304, 98304), type, p[1]);
      int32_t y = v - x->dc[c] + (int32_t)((int64_t)x->dc[2 + c] * 32604 / 32768); /* the uneven kinds leave an offset: out */
      x->dc[c] = v, x->dc[2 + c] = y;
      x->lp[c] += (int32_t)(((int64_t)tone * (y - x->lp[c])) >> 16);
      b[i] = blend(b[i], p[2] == 127 ? y : x->lp[c], p[3]);
    }
  }
}

static void crush(fx_t *x, const uint8_t *p, stereo_t *s) {
  int sh = p[0] * 13 / 127;
  uint32_t step = exp2c(-(int32_t)p[1] * 47); /* the rate kept: all .. 1/32 */
  int32_t tone = pole_coef(cut_g(5500 + p[2] * 65));
  for (int i = 0; i < CTL; i++) {
    x->pos += step;
    if (x->pos >= 65536u) {
      x->pos &= 65535u;
      x->a = clip16(s->l[i]) >> sh << sh;
      x->b = clip16(s->r[i]) >> sh << sh;
    }
    x->lp[0] += (int32_t)(((int64_t)tone * (x->a - x->lp[0])) >> 16);
    x->lp[1] += (int32_t)(((int64_t)tone * (x->b - x->lp[1])) >> 16);
    s->l[i] = blend(s->l[i], p[2] == 127 ? x->a : x->lp[0], p[3]);
    s->r[i] = blend(s->r[i], p[2] == 127 ? x->b : x->lp[1], p[3]);
  }
}

static void eq(fx_t *x, const uint8_t *p, stereo_t *s) { /* shelves at 200 Hz and 4 kHz, a wide bell between; +-15 dB */
  int32_t lo = pole_coef(cut_g(5500)), hi = pole_coef(cut_g(10700)), g[3];
  for (int k = 0; k < 3; k++) {
    g[k] = (int32_t)db_gain((p[k] - 64) * 24) - 65536;
  }
  svfc_t c;
  svf_coef(&c, cut_g(5500 + p[3] * 50), 80000);
  for (int ch = 0; ch < 2; ch++) {
    int32_t *b = ch ? s->r : s->l, bp;
    for (int i = 0; i < CTL; i++) {
      int32_t v = clampi(b[i], -262144, 262144);
      x->lp[ch] += (int32_t)(((int64_t)lo * (v * 16 - x->lp[ch])) >> 16);
      x->lp[2 + ch] += (int32_t)(((int64_t)hi * (v * 16 - x->lp[2 + ch])) >> 16);
      svf_step(&c, &x->f[ch], v, &bp);
      int64_t y = (int64_t)(x->lp[ch] >> 4) * g[0] + (((int64_t)c.k * bp) >> 16) * g[1] + (int64_t)(v - (x->lp[2 + ch] >> 4)) * g[2];
      b[i] = v + (int32_t)(y >> 16);
    }
  }
}

static int32_t log2q8(uint32_t v) { /* 256 log2(v) */
  int32_t n = 0;
  v = v ? v : 1;
  while (v >= 512) {
    v >>= 1;
    n += 256;
  }
  while (v < 256) {
    v <<= 1;
    n -= 256;
  }
  int32_t f = (int32_t)v - 256;
  return n + 2048 + f + ((f * (256 - f)) * 88 >> 16);
}
static void comp(fx_t *x, const uint8_t *p, stereo_t *s) {               /* a gain a block, from the loudest of it, drawn in a line */
  int32_t lvl = (log2q8((uint32_t)block_peak(s)) - 15 * 256) * 602 >> 8; /* 1/100 dB under full scale */
  int32_t thr = -4000 + p[0] * 31, over = lvl - thr;
  int32_t cut = over > 0 ? over * p[1] / 135 : 0; /* 1:1 .. 16:1 */
  int32_t rel = 1 + 1200 / (4 + p[2]);            /* a block, 1/100 dB x 16 */
  x->a = cut * 16 > x->a ? x->a + ((cut * 16 - x->a) * 3 >> 3) : (x->a - rel < cut * 16 ? cut * 16 : x->a - rel);
  int32_t g = (int32_t)db_gain(p[3] * 19 - x->a / 16), g0 = x->b ? x->b : g;
  for (int i = 0; i < CTL; i++) {
    int32_t k = g0 + (g - g0) / CTL * i;
    s->l[i] = (int32_t)(((int64_t)s->l[i] * k) >> 16);
    s->r[i] = (int32_t)(((int64_t)s->r[i] * k) >> 16);
  }
  x->b = g;
}

int32_t fx_key[TRACKS];
static void duck(fx_t *x, const uint8_t *p, stereo_t *s) {
  int32_t key = clampi(fx_key[p[0] * TRACKS >> 7] * 2, 0, 32767) << 8;
  if (key > x->a) {
    x->a += (key - x->a) / (1 + p[3] / 4);
  } else {
    x->a -= (int32_t)((int64_t)x->a * (1500 / (4 + p[2])) >> 13) + 1;
    x->a = x->a < key ? key : x->a;
  }
  int32_t g = 32768 - (x->a >> 8) * p[1] / 127, g0 = x->b ? x->b : g;
  for (int i = 0; i < CTL; i++) {
    int32_t k = g0 + (g - g0) * i / CTL;
    s->l[i] = mul15(s->l[i], k);
    s->r[i] = mul15(s->r[i], k);
  }
  x->b = g ? g : 1;
}

static void tremolo(fx_t *x, const uint8_t *p, stereo_t *s) {
  uint32_t inc = rate_inc(p[0]) / CTL, off = (uint32_t)p[2] << 24;
  for (int i = 0; i < CTL; i++) {
    x->ph += inc;
    int32_t l = sine(x->ph), r = sine(x->ph + off); /* PAN 127: the sides opposite */
    if (p[3]) {                                     /* SHAP: towards a square */
      l = sat15(l * (32 + p[3]) >> 5), r = sat15(r * (32 + p[3]) >> 5);
    }
    s->l[i] = mul15(s->l[i], 32767 - (l + 32767) * p[1] / 256);
    s->r[i] = mul15(s->r[i], 32767 - (r + 32767) * p[1] / 256);
  }
}

static void ring(fx_t *x, const uint8_t *p, stereo_t *s) {
  x->pos += rate_inc(60);
  uint32_t inc = (uint32_t)(((uint64_t)note_inc(p[0]) * exp2c((p[1] - 64) * 3 + (sine(x->pos) * p[2] >> 15) * 10)) >> 16);
  for (int i = 0; i < CTL; i++) {
    x->ph += inc;
    int32_t m = sine(x->ph);
    s->l[i] = blend(s->l[i], mul15(s->l[i], m), p[3]);
    s->r[i] = blend(s->r[i], mul15(s->r[i], m), p[3]);
  }
}

int fx_awake(int bus) { /* a tail to hear, or an effect to set up */
  for (int s = 0; s < SLOTS; s++) {
    const fx_t *x = &unit[bus * SLOTS + s];
    int type = song.bus[bus].type[s];
    if (type != x->type || (type && !x->none && x->quiet <= 1500)) {
      return 1;
    }
  }
  return 0;
}
void fx_run(int bus, int slot, stereo_t *s) {
  const bus_t *b = &song.bus[bus];
  fx_t *x = &unit[bus * SLOTS + slot];
  const uint8_t p[4] = {b->p[slot][0], b->p[slot][1], b->p[slot][2], b->p[slot][3]}; /* (a copy: nothing written can change it) */
  int type = b->type[slot] < FXS ? b->type[slot] : 0;
  if (type != x->type) {
    set_up(bus * SLOTS + slot, type);
  }
  if (!type || x->none) {
    return;
  }
  int32_t in = block_peak(s);
  if (in < 2 && x->quiet > 1500) { /* nothing in, and its tail is over (1500 blocks: a second of nothing) */
    return;
  }
  switch (type) {
    case FX_DELAY:
      delay(x, p, s);
      break;
    case FX_REVERB:
      reverb(x, p, s);
      break;
    case FX_CHORUS:
      sweep(x, p, s, CHORUS_LEN, 700 << 8, p[1] * 1100, 1);
      break;
    case FX_FLANGER:
      sweep(x, p, s, FLANGE_LEN, 260 << 8, p[1] * 500, 0);
      break;
    case FX_PHASER:
      phaser(x, p, s);
      break;
    case FX_FILTER:
      dj_filter(x, p, s);
      break;
    case FX_DRIVE:
      drive(x, p, s);
      break;
    case FX_CRUSH:
      crush(x, p, s);
      break;
    case FX_EQ:
      eq(x, p, s);
      break;
    case FX_COMP:
      comp(x, p, s);
      break;
    case FX_DUCK:
      duck(x, p, s);
      break;
    case FX_TREM:
      tremolo(x, p, s);
      break;
    default:
      ring(x, p, s);
      break;
  }
  x->quiet = in < 2 && block_peak(s) < 2 ? x->quiet + 1 : 0;
}
