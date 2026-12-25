/* fomaseq's modeled drum machines, from fomajam: the 808, 909, SDS and CR78, 22 voices each built from a few voice types
 * (tools/drums.py, from trommelsynthesizer). A track plays one machine; its notes are the General MIDI drums. Up to
 * DV voices play over all tracks. A closed hi-hat cuts off an open one on the same track.
 *
 * This code runs in audio(): integers only. */
#include "song.h"
#include "drums.h"

#include "gains.h"
#include "tables.h"

#define FULL (1 << 30) /* an envelope at its top, Q30 */
#define HZ_INC 97392u  /* phase step of 1 Hz: 2^32 / 44100 */
#define DV 14
#define clamp clampi

/* ---- the General MIDI drums: each voice's own note first, then the others that play it */
static const uint8_t NOTE_OF[V_COUNT] = {36, 35, 38, 40, 37, 39, 41, 45, 48, 42, 46, 49, 51, 56, 68, 54, 64, 61, 60, 65, 69, 75};
static const int8_t VOICE_OF[47] = {/* from 35 */
                                    V_BD2, V_BD, V_RS, V_SD, V_CP, V_SD2, V_LT, V_CH, V_LT, V_CH, V_MT, V_OH, V_MT, V_HT, V_CY, V_HT,
                                    V_RD, V_CY, V_RD, V_TB, V_CY, V_CB, V_CY, V_TB, V_RD, V_HC, V_MC, V_HC, V_HC, V_LC, V_TI, V_TI,
                                    V_CB, V_CB2, V_MA, V_MA, V_TI, V_TI, V_RS, V_CL, V_CL, V_CL, V_CL, V_CL, V_TB, V_TB, V_TB};

int drum_note(int i) { return i >= 0 && i < V_COUNT ? NOTE_OF[i] : -1; }
static int voice_of(int note) { return note >= 35 && note < 82 ? VOICE_OF[note - 35] : -1; }
const char *drum_name(int note) { return voice_of(note) >= 0 ? VOICE_NAME[voice_of(note)] : 0; }

static int own(int m, int v) { return PATCH[m][v].kind != K_NONE; }

/* the voice that really plays v on m, and how far it is retuned; -1: none. What stands in for a missing voice may be
 * missing too: then what stands in for that */
static int stand_in(int m, int v, int *semis, int deep) {
  *semis = 0;
  if (own(m, v)) {
    return v;
  }
  for (int i = 0; i < 3 && FALLBACK[v][i][0]; i++) {
    if (own(m, FALLBACK[v][i][0] - 1)) {
      *semis = FALLBACK[v][i][1];
      return FALLBACK[v][i][0] - 1;
    }
  }
  for (int i = 0; deep && i < 3 && FALLBACK[v][i][0]; i++) {
    int more, w = stand_in(m, FALLBACK[v][i][0] - 1, &more, deep - 1);
    if (w >= 0) {
      *semis = clamp(FALLBACK[v][i][1] + more, -24, 24);
      return w;
    }
  }
  return -1;
}
static int resolve(int m, int v, int *semis) { return stand_in(m, v, semis, 3); }

/* ---- building blocks */
typedef struct {
  int32_t a1, a2, a3, k, ic1, ic2; /* Q24 */
} svf_t;

static void svf_set(svf_t *s, int row, int f) {
  const int32_t *c = &SVF[(row * 128 + clamp(f, 0, 127)) * 3];
  s->a1 = c[0];
  s->a2 = c[1];
  s->a3 = c[2];
  s->k = SVF_K[row];
  s->ic1 = s->ic2 = 0;
}

/* the trapezoidal state-variable filter: stable at any frequency */
static inline int32_t svf_tick(svf_t *s, int32_t x, int32_t *bp, int32_t *hp) {
  int32_t v3 = x - s->ic2;
  int32_t v1 = (int32_t)(((int64_t)s->a1 * s->ic1 + (int64_t)s->a2 * v3) >> 24);
  int32_t v2 = s->ic2 + (int32_t)(((int64_t)s->a2 * s->ic1 + (int64_t)s->a3 * v3) >> 24);
  s->ic1 = 2 * v1 - s->ic1;
  s->ic2 = 2 * v2 - s->ic2;
  *bp = v1;
  if (hp) {
    *hp = x - (int32_t)(((int64_t)s->k * v1) >> 24) - v2;
  }
  return v2;
}

static inline int32_t decay(int32_t env, uint32_t coef) { return (int32_t)(((int64_t)env * coef) >> 31); }
static inline int32_t scale(int32_t x, int32_t env) { return (int32_t)(((int64_t)x * env) >> 30); }

static int32_t tanh_q15(int32_t u) { /* u: Q12 */
  int32_t a = u < 0 ? -u : u, y;
  if (a >= (8 << 12)) {
    y = 32767;
  } else {
    int i = a >> 7, fr = a & 127;
    y = TANH[i] + ((TANH[i + 1] - TANH[i]) * fr >> 7);
  }
  return (y ^ u >> 31) - (u >> 31);
}

/* a phase step moved by semitones */
static uint32_t tuned(uint32_t inc, int semis) {
  int s = semis + 48, oct = s / 12 - 4;
  uint32_t r = (uint32_t)(((uint64_t)inc * SEMI[s % 12]) >> 16);
  return oct >= 0 ? r << oct : r >> -oct;
}

static uint32_t xr = 2463534242u;
static inline int32_t noise(void) {
  xr ^= xr << 13;
  xr ^= xr >> 17;
  xr ^= xr << 5;
  return (int32_t)xr >> 16; /* +-32767 */
}

/* ---- voices */
typedef struct {
  const patch_t *p;
  uint32_t ph[6], inc[6], t, end;
  int32_t env[5];
  uint32_t coef[5];
  svf_t s1, s2;
  int32_t lp1, lp2, ca, cb, chk;
  int32_t m[6]; /* amounts, per kind */
  int32_t gain;
  uint8_t kind, voice, on, choke, track;
} dv_t;

static dv_t dv[DV];

static const uint16_t METAL_HZ10[6] = {2053, 3044, 3696, 5227, 5400, 8000};

/* TONE moves a frequency index by up to +-range/2 octaves */
static int tone_shift(int tone, int range12) { return (tone - 64) * range12 / 128; }

static void env_start(dv_t *v, int i, int tau) {
  v->env[i] = FULL;
  v->coef[i] = TAU[clamp(tau, 0, 255)];
}

static void voice_start(dv_t *v, const track_t *d, int m, int voice, int semis) {
  int tn = d->e[2], ex = d->e[3], ds = (d->e[1] - 64) * 36 / 128; /* DECAY: +-1.5 octaves of time */
  semis += (d->e[0] - 64) * 12 / 64 + d->semi;
  v->kind = 0;
  v->t = 0;
  v->chk = FULL;
  v->choke = 0;
  v->lp1 = v->lp2 = 0;
  for (int i = 0; i < 6; i++) {
    v->ph[i] = 0;
  }
  const patch_t *p = &PATCH[m][voice];
  v->p = p;
  v->kind = p->kind;
  switch (p->kind) {
    case K_SWEPT: {
      int td = p->k[4];
      v->inc[0] = tuned(p->hz[0] * HZ_INC, semis);
      env_start(v, 0, p->t[0]);      /* the sweep */
      env_start(v, 1, p->t[1] + ds); /* the body */
      env_start(v, 2, TAU_CLICK);
      v->m[0] = p->k[0];
      v->m[1] = p->k[1] * (ex * 64) >> 12; /* click * 2 * EXTRA */
      if (!td) {
        v->m[1] = v->m[1] * (tn * 64) >> 12; /* * 2 * TONE */
      }
      v->ca = ONEPOLE[clamp(p->f[0] + (td ? 0 : tone_shift(tn, 36)), 0, 127)];
      v->m[2] = td ? p->k[2] * (1638 + tn * 39) >> 12 : p->k[2]; /* drive */
      v->m[3] = p->k[3];
      v->m[4] = (1 << 27) / tanh_q15(v->m[2]); /* 1 / tanh(drive), Q12 */
      break;
    }
    case K_SNARE:
      v->inc[0] = tuned(p->hz[0] * HZ_INC, semis);
      v->inc[1] = tuned(p->hz[1] * HZ_INC, semis);
      env_start(v, 0, p->t[0] + ds);
      env_start(v, 1, p->t[1] + ds);
      env_start(v, 2, p->t[2] + ds + SNAPPY[ex]); /* the noise */
      env_start(v, 3, TAU_DROP);
      env_start(v, 4, TAU_SNAP);
      svf_set(&v->s1, p->qc, p->f[0]);
      v->ca = ONEPOLE[clamp(p->f[1] + tone_shift(tn, 24), 0, 127)];
      v->m[0] = p->k[0];
      v->m[1] = p->k[1] * (1229 + ex * 45) >> 12; /* noise * (0.3 + 1.4 EXTRA) */
      v->m[2] = p->k[2];
      v->m[3] = 2048 + tn * 32; /* the second drum's balance */
      break;
    case K_METAL:
      for (int i = 0; i < 6; i++) {
        v->inc[i] = tuned((uint32_t)((METAL_HZ10[i] * (HZ_INC / 10)) * (uint64_t)p->k[0] >> 12), semis);
      }
      svf_set(&v->s1, p->qc, p->f[0] + semis);
      svf_set(&v->s2, 0, p->f[1] + tone_shift(tn, 14));
      env_start(v, 0, p->t[0] + ds);
      env_start(v, 1, p->t[1] + ds);
      env_start(v, 2, TAU_TICK);
      v->m[0] = clamp(p->k[1] * (1638 + tn * 39) >> 12, 0, 4096); /* the slow decay's share */
      v->m[1] = p->k[2];
      v->m[2] = p->k[3];
      break;
    case K_PING:
      v->inc[0] = tuned(p->hz[0] * HZ_INC, semis);
      v->inc[1] = tuned(p->hz[1] * HZ_INC, semis);
      env_start(v, 0, p->t[0] + ds);
      env_start(v, 1, p->t[1] + ds);
      env_start(v, 2, p->t[2] + ds);
      if (p->k[4]) {
        svf_set(&v->s1, p->qc, p->f[0] + semis);
      }
      v->m[0] = p->k[0] * (1638 + tn * 39) >> 12;
      v->m[1] = p->k[1];
      v->m[4] = (1 << 27) / tanh_q15(p->k[1]);
      break;
    case K_CLAP:
      svf_set(&v->s1, p->qc, p->f[0] + tone_shift(tn, 12));
      svf_set(&v->s2, 0, p->f[1]);
      env_start(v, 0, p->t[0]);
      env_start(v, 1, p->t[1] + ds);
      v->end = p->hz[0] * p->k[0]; /* the bursts end here */
      break;
    case K_NOISE:
      svf_set(&v->s1, 0, p->f[0] + tone_shift(tn, 12));
      env_start(v, 0, p->t[0]);
      env_start(v, 1, p->t[1] + ds);
      break;
  }
}

void drums_on(int t, int note, int vel) {
  const track_t *d = &song.track[t];
  int m = d->machine - M_808, v = voice_of(note), semis;
  if (m < 0 || m >= M_MODELLED || v < 0) {
    return;
  }
  int r = resolve(m, v, &semis);
  if (r < 0) {
    return;
  }
  dv_t *pick = &dv[0];
  for (int i = 0; i < DV; i++) { /* the same voice again, else a free one, else the oldest */
    dv_t *x = &dv[i];
    if (x->on && x->track == t && x->voice == v) {
      pick = x;
      break;
    }
    if (pick->on && (!x->on || x->t > pick->t)) {
      pick = x;
    }
  }
  if (v == V_CH) {
    for (int i = 0; i < DV; i++) {
      if (dv[i].on && dv[i].track == t && dv[i].voice == V_OH && &dv[i] != pick) {
        dv[i].choke = 1;
      }
    }
  }
  voice_start(pick, d, m, r, semis);
  pick->gain = (vel * 127 * 2 * GAIN[m][r]) >> 15;
  pick->voice = (uint8_t)v;
  pick->track = (uint8_t)t;
  pick->on = 1;
  hits[t]++;
}

void drums_kill(int t) {
  for (int i = 0; i < DV; i++) {
    if (dv[i].track == t) {
      dv[i].choke = 1;
    }
  }
}

/* one voice into out for n frames: written out for each kind, on a copy that the compiler can keep in registers */
static inline __attribute__((always_inline)) void voice_as(dv_t *voice, int32_t *out, uint32_t n, const int kind) {
  dv_t copy = *voice, *v = &copy;
  const patch_t *p = v->p;
  uint32_t choke = TAU[TAU_CHOKE];
  for (uint32_t i = 0; i < n; i++) {
    int32_t x = 0, quiet = 0, bp, hp;
    switch (kind) {
      case K_SWEPT: {
        int32_t sweep = v->m[0] * (v->env[0] >> 15) >> 15; /* Q12 */
        v->ph[0] += v->inc[0] + (uint32_t)(((int64_t)v->inc[0] * sweep) >> 12);
        int32_t e = v->env[1], nz = noise();
        x = scale(sine(v->ph[0]), e);
        v->lp1 += (int32_t)(((int64_t)v->ca * (nz - v->lp1)) >> 16);
        x += scale(v->lp1, v->env[2]) * v->m[1] >> 12;
        if (v->m[3]) {
          v->lp2 += (nz - v->lp2) / 5;
          x += scale(v->lp2, scale(e, e)) * v->m[3] >> 12;
        }
        x = tanh_q15(x * v->m[2] >> 15) * v->m[4] >> 12;
        v->env[0] = decay(v->env[0], v->coef[0]);
        v->env[1] = decay(e, v->coef[1]);
        v->env[2] = decay(v->env[2], v->coef[2]);
        quiet = v->t > 441 && e < (FULL >> 11);
        break;
      }
      case K_SNARE: {
        int32_t drop = v->m[0] * (v->env[3] >> 15) >> 15; /* Q12 */
        v->ph[0] += v->inc[0] + (uint32_t)(((int64_t)v->inc[0] * drop) >> 12);
        v->ph[1] += v->inc[1] + (uint32_t)(((int64_t)v->inc[1] * drop) >> 12);
        int32_t body = scale(sine(v->ph[0]), v->env[0]) * 3 / 4 + (scale(sine(v->ph[1]), v->env[1]) * v->m[3] >> 13);
        svf_tick(&v->s1, noise(), &bp, &hp);
        v->lp1 += (int32_t)(((int64_t)v->ca * (hp - v->lp1)) >> 16);
        x = body * 3 / 5 + (scale(v->lp1, v->env[2]) * v->m[1] >> 13);
        x += scale(noise(), v->env[4]) * v->m[2] >> 12;
        for (int j = 0; j < 5; j++) {
          v->env[j] = decay(v->env[j], v->coef[j]);
        }
        quiet = v->t > 882 && v->env[0] < (FULL >> 11) && v->env[1] < (FULL >> 11) && v->env[2] < (FULL >> 11);
        break;
      }
      case K_METAL: {
        int c = 0;
        for (int j = 0; j < 6; j++) {
          v->ph[j] += v->inc[j];
          c += (int32_t)v->ph[j] < 0 ? -1 : 1;
        }
        int32_t s = c * 10922, nz = v->m[1];
        x = (s * (4096 - nz) >> 12) + (noise() * nz * 4 / 5 >> 12);
        svf_tick(&v->s1, x, &bp, 0);
        svf_tick(&v->s2, bp * 3 / 2 + x * 3 / 10, &bp, &hp);
        int32_t e = (int32_t)(((int64_t)v->env[0] * (4096 - v->m[0]) + (int64_t)v->env[1] * v->m[0]) >> 12);
        x = scale(hp + (scale(noise(), v->env[2]) * v->m[2] >> 13), e);
        v->env[0] = decay(v->env[0], v->coef[0]);
        v->env[1] = decay(v->env[1], v->coef[1]);
        v->env[2] = decay(v->env[2], v->coef[2]);
        quiet = v->t > 441 && e < (FULL >> 12);
        break;
      }
      case K_PING: {
        v->ph[0] += v->inc[0];
        v->ph[1] += v->inc[1];
        int32_t e;
        if (p->k[2]) { /* two square waves, band-passed */
          x = ((int32_t)v->ph[0] < 0 ? -32767 : 32767) + (((int32_t)v->ph[1] < 0 ? -32767 : 32767) * v->m[0] >> 12);
          e = (int32_t)(((int64_t)v->env[0] * (4096 - p->k[3]) + (int64_t)v->env[2] * p->k[3]) >> 12);
          if (p->k[4]) {
            svf_tick(&v->s1, x, &bp, 0);
            x = bp;
          }
          x = scale(x, e);
        } else { /* two sines, driven */
          x = scale(sine(v->ph[0]), v->env[0]) + (scale(sine(v->ph[1]), v->env[1]) * v->m[0] >> 12);
          x = tanh_q15(x * v->m[1] >> 15) * v->m[4] >> 12;
          e = v->env[0] > v->env[1] ? v->env[0] : v->env[1];
        }
        for (int j = 0; j < 3; j++) {
          v->env[j] = decay(v->env[j], v->coef[j]);
        }
        quiet = v->t > 220 && e < (FULL >> 11);
        break;
      }
      case K_CLAP: {
        int32_t e;
        if (v->t < v->end) { /* the bursts: each starts loud */
          if (v->t % p->hz[0] == 0) {
            v->env[0] = FULL;
          }
          e = v->env[0];
        } else {
          if (v->t == v->end) {
            v->env[0] = v->env[1] = FULL;
          }
          int64_t both = v->env[0] + (((int64_t)v->env[1] * p->k[1]) >> 12);
          e = both > INT32_MAX ? INT32_MAX : (int32_t)both;
          v->env[1] = decay(v->env[1], v->coef[1]);
        }
        v->env[0] = decay(v->env[0], v->coef[0]);
        svf_tick(&v->s1, noise(), &bp, 0);
        svf_tick(&v->s2, bp, &bp, &hp);
        x = scale(hp, e);
        quiet = v->t > v->end + 441 && e < (FULL >> 11);
        break;
      }
      case K_NOISE: {
        svf_tick(&v->s1, noise(), &bp, &hp);
        int32_t e = scale(FULL - v->env[0], v->env[1]);
        x = scale(hp, e);
        v->env[0] = decay(v->env[0], v->coef[0]);
        v->env[1] = decay(v->env[1], v->coef[1]);
        quiet = v->t > 220 && e < (FULL >> 11);
        break;
      }
    }
    if (v->choke) {
      v->chk = decay(v->chk, choke);
      x = scale(x, v->chk);
      quiet |= v->chk < (FULL >> 10);
    }
    v->t++;
    x = (int32_t)(((int64_t)x * v->gain) >> 15);
    out[i] += x;
    if (quiet) {
      v->on = 0;
      break;
    }
  }
  *voice = copy;
}
HOT static void voice_render(dv_t *v, int32_t *out, uint32_t n) {
  switch (v->kind) {
    case K_SWEPT:
      voice_as(v, out, n, K_SWEPT);
      break;
    case K_SNARE:
      voice_as(v, out, n, K_SNARE);
      break;
    case K_METAL:
      voice_as(v, out, n, K_METAL);
      break;
    case K_PING:
      voice_as(v, out, n, K_PING);
      break;
    case K_CLAP:
      voice_as(v, out, n, K_CLAP);
      break;
    default:
      voice_as(v, out, n, K_NOISE);
      break;
  }
}

HOT int drums_render(int t, int32_t *out) {
  int any = 0;
  for (int i = 0; i < DV; i++) {
    if (dv[i].on && dv[i].track == t) {
      voice_render(&dv[i], out, CTL);
      any = 1;
    }
  }
  return any;
}

const int16_t *gain_table(void) { return &GAIN[0][0]; } /* for test/render.c --calibrate */
