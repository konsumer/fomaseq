/* fomaseq's DX7: the whole engine. Six sine operators with their four-stage envelopes, keyboard level and rate scaling
 * and velocity, the 32 algorithms with their feedback (those that feed back through two or three operators too), the
 * pitch envelope, the LFO with its delay, and the wheel, aftertouch and pitch bend. A track keeps its voice as the DX7's
 * own 155 bytes (song.track[t].data), so any voice or bank of the DX7's SysEx plays (bank.c, main.c).
 *
 * Derived from music-synthesizer-for-android (Google, Apache-2.0: LICENSES/Apache-2.0.txt): its envelope, pitch envelope,
 * LFO, operator kernel and scaling tables, rewritten in C for 32-frame blocks without floating point (the tables are made
 * by tools/dx7_tables.py). Ours: the feedback of algorithms 4 and 6, amplitude modulation, the controllers, the voices.
 *
 * Levels and frequencies are logarithms: 1 << 24 is a doubling. */
#include "song.h"
#include "dx7_tables.h"

#define DX_VOICES 12
#define LG_N 5 /* CTL frames */

/* the voice's bytes (as the SysEx parameter numbers): operator 6 first, 21 each; then the rest */
enum { OP_R1,
       OP_L1 = 4,
       OP_BP = 8,
       OP_LD,
       OP_RD,
       OP_LC,
       OP_RC,
       OP_RS,
       OP_AMS,
       OP_KVS,
       OP_OL,
       OP_MODE,
       OP_COARSE,
       OP_FINE,
       OP_DETUNE,
       V_PR1 = 126,
       V_PL1 = 130,
       V_ALG = 134,
       V_FB,
       V_OKS,
       V_LFS,
       V_LFD,
       V_LPMD,
       V_LAMD,
       V_LFKS,
       V_LFW,
       V_LPMS,
       V_TRNP,
       V_NAME,
       V_ON = 155 };

static const uint8_t VMAX[21] = {99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 3, 3, 7, 3, 7, 99, 1, 31, 99, 14};
static const uint8_t VMAX2[19] = {99, 99, 99, 99, 99, 99, 99, 99, 31, 7, 1, 99, 99, 99, 99, 1, 5, 7, 48};

void dx7_unpack(const uint8_t *m, uint8_t v[DX_BYTES]) {
  for (int o = 0; o < 6; o++, m += 17, v += 21) {
    for (int k = 0; k < 11; k++) {
      v[k] = m[k];
    }
    v[OP_LC] = m[11] & 3, v[OP_RC] = m[11] >> 2 & 3;
    v[OP_RS] = m[12] & 7, v[OP_DETUNE] = m[12] >> 3 & 15;
    v[OP_AMS] = m[13] & 3, v[OP_KVS] = m[13] >> 2 & 7;
    v[OP_OL] = m[14];
    v[OP_MODE] = m[15] & 1, v[OP_COARSE] = m[15] >> 1 & 31;
    v[OP_FINE] = m[16];
  }
  v -= 126, m -= 102;
  for (int k = 0; k < 9; k++) {
    v[126 + k] = m[102 + k];
  }
  v[V_ALG] &= 31;
  v[V_FB] = m[111] & 7, v[V_OKS] = m[111] >> 3 & 1;
  for (int k = 0; k < 4; k++) {
    v[V_LFS + k] = m[112 + k];
  }
  v[V_LFKS] = m[116] & 1, v[V_LFW] = m[116] >> 1 & 7, v[V_LPMS] = m[116] >> 4 & 7;
  for (int k = 0; k < 11; k++) {
    v[V_TRNP + k] = m[117 + k];
  }
  v[V_ON] = 63;
}

void dx7_pack(const uint8_t v[DX_BYTES], uint8_t *m) {
  for (int o = 0; o < 6; o++, m += 17, v += 21) {
    for (int k = 0; k < 11; k++) {
      m[k] = v[k];
    }
    m[11] = (uint8_t)(v[OP_LC] | v[OP_RC] << 2);
    m[12] = (uint8_t)(v[OP_RS] | v[OP_DETUNE] << 3);
    m[13] = (uint8_t)(v[OP_AMS] | v[OP_KVS] << 2);
    m[14] = v[OP_OL];
    m[15] = (uint8_t)(v[OP_MODE] | v[OP_COARSE] << 1);
    m[16] = v[OP_FINE];
  }
  v -= 126, m -= 102;
  for (int k = 0; k < 9; k++) {
    m[102 + k] = v[126 + k];
  }
  m[111] = (uint8_t)(v[V_FB] | v[V_OKS] << 3);
  for (int k = 0; k < 4; k++) {
    m[112 + k] = v[V_LFS + k];
  }
  m[116] = (uint8_t)(v[V_LFKS] | v[V_LFW] << 1 | v[V_LPMS] << 4);
  for (int k = 0; k < 11; k++) {
    m[117 + k] = v[V_TRNP + k];
  }
}

int dx7_valid(const uint8_t vced[DX_BYTES]) {
  uint8_t *v = (uint8_t *)vced;
  int bad = 0;
  for (int i = 0; i < 145; i++) {
    int max = i < 126 ? VMAX[i % 21] : VMAX2[i - 126];
    if (v[i] > max) {
      v[i] = (uint8_t)max;
      bad++;
    }
  }
  v[V_ON] &= 63;
  return bad < 20;
}

/* ---- the tables' lookups */
static inline __attribute__((always_inline)) int32_t sin24(int32_t ph) { /* a cycle over 2^24, Q24 */
  int i = ph >> 14 & 1023, f = ph & 16383;
  int32_t a = DX_SIN[i], b = DX_SIN[i + 1];
  return a + ((b - a) * f >> 14); /* (steps under 2^17: it fits) */
}
static int32_t exp24(int32_t x) { /* 2^x, both Q24 */
  int i = x >> 14 & 1023, f = x & 16383, sh = 6 - (x >> 24);
  int32_t a = DX_EXP[i], b = i == 1023 ? 0x7FFFFFFF : DX_EXP[i + 1];
  return sh > 30 ? 0 : sh < 0 ? 0x7FFFFFFF
                              : (a + (int32_t)(((int64_t)(b - a) * f) >> 14)) >> sh;
}
static int32_t freq24(int32_t x) { /* a log frequency -> the phase step a frame, a cycle 2^24 */
  int i = x >> 14 & 1023, f = x & 16383, sh = 20 - (x >> 24);
  int32_t a = DX_FREQ[i], b = DX_FREQ[i + 1];
  return sh < 0 || sh > 30 ? 0 : (a + (int32_t)(((int64_t)(b - a) * f) >> 14)) >> sh;
}

/* ---- the envelopes */
typedef struct {
  int32_t level, target, inc;
  uint8_t ix, rising, down;
} env_t;
typedef struct {
  env_t env;
  int32_t freq, gain, step, ol; /* freq: its log frequency; gain: at the last block's end; ol: its output level, scaled */
  uint32_t phase;
  uint8_t rate; /* rate scaling */
} op_t;
typedef struct {
  op_t op[6];
  env_t pitch;
  int32_t fb[2];
  uint32_t age;
  int32_t slide, slide_step; /* glide: how far the pitch still is from the note, log */
  uint32_t delay;            /* the LFO's */
  uint8_t on, held, track, note, vel, quiet, dying, pedal;
} dxv_t;
static dxv_t voice[DX_VOICES];

static const uint8_t LEVEL_LUT[20] = {0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46};
static int scale_level(int l) { return l >= 20 ? 28 + l : LEVEL_LUT[l]; }

static void env_advance(env_t *e, const uint8_t *p, int ol, int rs, int ix) {
  e->ix = (uint8_t)ix;
  if (ix < 4) {
    int l = ((scale_level(p[OP_L1 + ix]) >> 1) << 6) + ol - 4256;
    e->target = (l < 16 ? 16 : l) << 16;
    e->rising = e->target > e->level;
    int q = (p[OP_R1 + ix] * 41 >> 6) + rs;
    q = q > 63 ? 63 : q;
    e->inc = (4 + (q & 3)) << (2 + LG_N + (q >> 2));
  }
}
static int32_t env_next(env_t *e, const uint8_t *p, int ol, int rs) {
  if (e->ix < 3 || (e->ix < 4 && !e->down)) {
    if (e->rising) {
      if (e->level < 1716 << 16) {
        e->level = 1716 << 16;
      }
      e->level += (((17 << 24) - e->level) >> 24) * e->inc;
      if (e->level >= e->target) {
        e->level = e->target;
        env_advance(e, p, ol, rs, e->ix + 1);
      }
    } else {
      e->level -= e->inc;
      if (e->level <= e->target) {
        e->level = e->target;
        env_advance(e, p, ol, rs, e->ix + 1);
      }
    }
  }
  return e->level;
}

static const uint8_t PITCH_RATE[100] = {1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 16, 16, 17, 18, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 30, 31, 33, 34, 36, 37, 38, 39, 41, 42, 44, 46, 47, 49, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 79, 82, 85, 88, 91, 94, 98, 102, 106, 110, 115, 120, 125, 130, 135, 141, 147, 153, 159, 165, 171, 178, 185, 193, 202, 211, 232, 243, 254, 255};
static const int8_t PITCH_LEVEL[100] = {-128, -116, -104, -95, -85, -76, -68, -61, -56, -52, -49, -46, -43, -41, -39, -37, -35, -33, -32, -31, -30, -29, -28, -27, -26, -25, -24, -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12, -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 38, 40, 43, 46, 49, 53, 58, 65, 73, 82, 92, 103, 115, 127};
#define PITCH_UNIT 572 /* CTL * 2^24 / (21.3 * 44100) */

static void penv_advance(env_t *e, const uint8_t *v, int ix) {
  e->ix = (uint8_t)ix;
  if (ix < 4) {
    e->target = PITCH_LEVEL[v[V_PL1 + ix]] * (1 << 19);
    e->rising = e->target > e->level;
    e->inc = PITCH_RATE[v[V_PR1 + ix]] * PITCH_UNIT;
  }
}
static int32_t penv_next(env_t *e, const uint8_t *v) {
  if (e->ix < 3 || (e->ix < 4 && !e->down)) {
    e->level += e->rising ? e->inc : -e->inc;
    if (e->rising ? e->level >= e->target : e->level <= e->target) {
      e->level = e->target;
      penv_advance(e, v, e->ix + 1);
    }
  }
  return e->level;
}

/* ---- the LFO: one a track */
static struct {
  uint32_t phase;
  uint8_t rnd;
} lfo[TRACKS];
#define LFO_UNIT 18279u /* CTL * 25190424 / 44100 */

static int32_t lfo_next(int t, const uint8_t *v) { /* Q24, 0 .. 1 */
  int r = v[V_LFS], sr = r ? 165 * r >> 6 : 1;
  sr *= sr < 160 ? 11 : 11 + ((sr - 160) >> 4);
  uint32_t d = LFO_UNIT * (uint32_t)sr, ph = lfo[t].phase += d;
  switch (v[V_LFW]) {
    case 0:
      return (int32_t)((ph >> 31 ? ~ph : ph) >> 7) & 0xFFFFFF;
    case 1:
      return (int32_t)((~ph ^ 0x80000000u) >> 8);
    case 2:
      return (int32_t)((ph ^ 0x80000000u) >> 8);
    case 3:
      return (int32_t)(~ph >> 7 & 1u << 24);
    case 4:
      return (1 << 23) + (sin24((int32_t)(ph >> 8)) >> 1);
    default:
      if (ph < d) {
        lfo[t].rnd = (uint8_t)(lfo[t].rnd * 179 + 17);
      }
      return ((lfo[t].rnd ^ 0x80) + 1) << 16;
  }
}
static int32_t lfo_delay(dxv_t *x, const uint8_t *v) { /* how much of it is in, Q24 */
  int a = 99 - v[V_LFD];
  if (a == 99) {
    return 1 << 24;
  }
  a = (16 + (a & 15)) << (1 + (a >> 4));
  uint32_t i1 = LFO_UNIT * (uint32_t)a, i2 = LFO_UNIT * (uint32_t)((a & 0xFF80) < 0x80 ? 0x80 : a & 0xFF80);
  uint32_t d = x->delay + (x->delay < 1u << 31 ? i1 : i2);
  if (d < x->delay) {
    return 1 << 24;
  }
  x->delay = d;
  return d < 1u << 31 ? 0 : (int32_t)(d >> 7 & 0xFFFFFF);
}

/* ---- a note's start */
static const int32_t COARSE[32] = {-16777216, 0, 16777216, 26591258, 33554432, 38955489, 43368474, 47099600, 50331648, 53182516, 55732705, 58039632, 60145690, 62083076, 63876816, 65546747, 67108864, 68576247, 69959732, 71268397, 72509921, 73690858, 74816848, 75892776, 76922906, 77910978, 78860292, 79773775, 80654032, 81503396, 82323963, 83117622};
static int32_t op_freq(int note, const uint8_t *p) {
  if (!p[OP_MODE]) {
    return 50857777 + (1 << 24) / 12 * note + COARSE[p[OP_COARSE] & 31] + DX_FINE[p[OP_FINE]] + 12606 * (p[OP_DETUNE] - 7);
  }
  int32_t f = (4458616 * ((p[OP_COARSE] & 3) * 100 + p[OP_FINE])) >> 3; /* 1 Hz .. 9772 Hz */
  return f + (p[OP_DETUNE] > 7 ? 13457 * (p[OP_DETUNE] - 7) : 0);
}
static const uint8_t VELOCITY[64] = {0, 70, 86, 97, 106, 114, 121, 126, 132, 138, 142, 148, 152, 156, 160, 163, 166, 170, 173, 174, 178, 181, 184, 186, 189, 190, 194, 196, 198, 200, 202, 205, 206, 209, 211, 214, 216, 218, 220, 222, 224, 225, 227, 229, 230, 232, 233, 235, 237, 238, 240, 241, 242, 243, 244, 246, 246, 248, 249, 250, 251, 252, 253, 254};
static const uint8_t EXP_SCALE[33] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 16, 19, 23, 27, 33, 39, 47, 56, 66, 80, 94, 110, 126, 142, 158, 174, 190, 206, 222, 238, 250};

static int scale_curve(int group, int depth, int curve) {
  int s = curve == 0 || curve == 3 ? group * depth * 329 >> 12 : EXP_SCALE[group > 32 ? 32 : group] * depth * 329 >> 15;
  return curve < 2 ? -s : s;
}

static void op_setup(op_t *o, const uint8_t *p, int note, int vel) { /* what depends on the key and the velocity */
  int off = note - p[OP_BP] - 17, l = scale_level(p[OP_OL]);
  l += off >= 0 ? scale_curve(off / 3, p[OP_RD], p[OP_RC]) : scale_curve(-off / 3, p[OP_LD], p[OP_LC]);
  l = clampi(l, 0, 127) << 5;
  l += ((p[OP_KVS] * (VELOCITY[vel >> 1] - 239) + 7) >> 3) << 4;
  o->ol = l < 0 ? 0 : l;
  o->rate = (uint8_t)(p[OP_RS] * clampi(note / 3 - 7, 0, 31) >> 3);
  o->freq = op_freq(note, p);
}

static void key(dxv_t *x, const uint8_t *v, int down) {
  for (int o = 0; o < 6; o++) {
    x->op[o].env.down = (uint8_t)down;
    env_advance(&x->op[o].env, v + 21 * o, x->op[o].ol, x->op[o].rate, down ? 0 : 3);
  }
  x->pitch.down = (uint8_t)down;
  penv_advance(&x->pitch, v, down ? 0 : 3);
}

static int real_note(int note, const uint8_t *v) { return clampi(note + v[V_TRNP] - 24, 0, 127); }

void dx7_on(int t, int note, int vel, int legato) {
  const track_t *d = &song.track[t];
  const uint8_t *v = d->data;
  dxv_t *x = 0, *old = 0;
  int others = 0;
  for (int i = 0; i < DX_VOICES; i++) {
    dxv_t *y = &voice[i];
    if (!y->on || y->track != t || y->dying) {
      continue;
    }
    others |= y->held;
    if (d->mono ? y->held : y->note == note) {
      x = y;
    }
    if (!old || y->age > old->age) {
      old = y;
    }
  }
  int32_t from = old ? (old->note - note) * ((1 << 24) / 12) + old->slide : 0;
  int glide = d->glide && old && (legato || !d->mono || x);
  if (x && d->mono) { /* one voice: it moves on, its envelopes as they are */
    int32_t was = (x->note - note) * ((1 << 24) / 12) + x->slide;
    x->note = (uint8_t)note;
    x->age = ++voice_age;
    for (int o = 0; o < 6; o++) {
      op_setup(&x->op[o], v + 21 * o, real_note(note, v), x->vel);
    }
    x->slide = d->glide ? was : 0;
    x->slide_step = (was < 0 ? -was : was) / (1 + d->glide * d->glide / 12);
    hits[t]++;
    return;
  }
  if (!x) {
    uint32_t best = 0;
    for (int i = 0; i < DX_VOICES; i++) { /* a free one, else one let go, else the oldest */
      uint32_t s = !voice[i].on ? 0xFFFFFFFFu : (voice[i].held ? 0 : 1u << 30) + (voice_age - voice[i].age);
      if (!x || s > best) {
        x = &voice[i], best = s;
      }
    }
  }
  int keep = x->on && x->track == t; /* the same voice again: from where its levels are */
  x->on = x->held = 1;
  x->track = (uint8_t)t, x->note = (uint8_t)note, x->vel = (uint8_t)vel;
  x->age = ++voice_age;
  x->dying = x->quiet = x->pedal = 0;
  x->delay = 0;
  for (int o = 0; o < 6; o++) {
    op_setup(&x->op[o], v + 21 * o, real_note(note, v), vel);
    if (!keep) {
      x->op[o].env.level = 0;
      x->op[o].gain = 0;
    }
    if (v[V_OKS] || !keep) {
      x->op[o].phase = v[V_OKS] ? 0 : random32() & 0xFFFFFF;
    }
  }
  if (!keep) {
    x->fb[0] = x->fb[1] = 0;
  }
  x->pitch.level = PITCH_LEVEL[v[V_PL1 + 3]] * (1 << 19);
  x->slide = glide ? from : 0;
  x->slide_step = (from < 0 ? -from : from) / (1 + d->glide * d->glide / 12);
  key(x, v, 1);
  if (v[V_LFKS] && !others) {
    lfo[t].phase = 0x7FFFFFFFu;
  }
  hits[t]++;
}

void dx7_off(int t, int note) {
  for (int i = 0; i < DX_VOICES; i++) {
    dxv_t *x = &voice[i];
    if (x->on && x->held && x->track == t && x->note == note) {
      x->held = 0;
      key(x, song.track[t].data, 0);
    }
  }
}
void dx7_release(int t) {
  for (int i = 0; i < DX_VOICES; i++) {
    if (voice[i].on && voice[i].held && voice[i].track == t) {
      voice[i].held = 0;
      key(&voice[i], song.track[t].data, 0);
    }
  }
}
void dx7_kill(int t) {
  for (int i = 0; i < DX_VOICES; i++) {
    if (voice[i].on && voice[i].track == t) {
      voice[i].dying = 1;
    }
  }
}
void dx7_voices(uint8_t *n) {
  for (int i = 0; i < DX_VOICES; i++) {
    n[voice[i].track] += voice[i].on && !voice[i].dying;
  }
}
static dxv_t *victim(uint32_t *score) {
  dxv_t *best = 0;
  *score = 0;
  for (int i = 0; i < DX_VOICES; i++) {
    dxv_t *x = &voice[i];
    uint32_t s = (x->held ? 0 : 1u << 30) + (voice_age - x->age) + 1u;
    if (x->on && !x->dying && s > *score) {
      best = x, *score = s;
    }
  }
  return best;
}
uint32_t dx7_victim(void) {
  uint32_t s;
  victim(&s);
  return s;
}
int dx7_steal(void) {
  uint32_t s;
  dxv_t *x = victim(&s);
  if (!x) {
    return 0;
  }
  x->dying = 1;
  return x->track;
}

/* ---- the operators. Each algorithm is six steps, operator 6 first: bits 0-1 the bus it writes (0 the output), bit 2 it
 * adds, bits 4-5 the bus that modulates it, bit 6 the feedback comes in, bit 7 it goes out from here */
static const uint8_t ALGORITHM[32][6] = {
    {0xc1, 0x11, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x11, 0x14, 0xc1, 0x14}, {0xc1, 0x11, 0x14, 0x01, 0x11, 0x14}, {0x41, 0x11, 0x94, 0x01, 0x11, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x01, 0x14}, {0x41, 0x94, 0x01, 0x14, 0x01, 0x14}, {0xc1, 0x11, 0x05, 0x14, 0x01, 0x14}, {0x01, 0x11, 0xc5, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x05, 0x14, 0xc1, 0x14}, {0x01, 0x05, 0x14, 0xc1, 0x11, 0x14}, {0xc1, 0x05, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x05, 0x14, 0xc1, 0x14}, {0xc1, 0x05, 0x05, 0x14, 0x01, 0x14}, {0xc1, 0x05, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x05, 0x11, 0x14, 0xc1, 0x14}, {0xc1, 0x11, 0x02, 0x25, 0x05, 0x14}, {0x01, 0x11, 0x02, 0x25, 0xc5, 0x14}, {0x01, 0x11, 0x11, 0xc5, 0x05, 0x14}, {0xc1, 0x14, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x14}, {0x01, 0x14, 0x14, 0xc1, 0x14, 0x14}, {0xc1, 0x14, 0x14, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x14, 0x01, 0x14, 0x04}, {0xc1, 0x14, 0x14, 0x14, 0x04, 0x04}, {0xc1, 0x14, 0x14, 0x04, 0x04, 0x04}, {0xc1, 0x05, 0x14, 0x01, 0x14, 0x04}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x04}, {0x04, 0xc1, 0x11, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x04, 0x04}, {0x04, 0xc1, 0x11, 0x14, 0x04, 0x04}, {0xc1, 0x14, 0x04, 0x04, 0x04, 0x04}, {0xc4, 0x04, 0x04, 0x04, 0x04, 0x04}};
int dx7_carriers(int alg) { /* bit 0: operator 1 is heard */
  int c = 0;
  for (int o = 0; o < 6; o++) {
    c |= !(ALGORITHM[alg & 31][o] & 3) << (5 - o);
  }
  return c;
}
#define SILENT 1120 /* a gain nobody hears */

/* (a small function for each case: all in one, inside voice_run, the chip runs out of registers) */
#define OP_LOOP(name, M, OUT)                                                                                                          \
  HOT static __attribute__((noinline)) void name(uint32_t ph, uint32_t step, int32_t g, int32_t dg, const int32_t *in, int32_t *out) { \
    UNROLL                                                                                                                             \
    for (int i = 0; i < CTL; i++) {                                                                                                    \
      g += dg;                                                                                                                         \
      int32_t y = (int32_t)(((int64_t)sin24((int32_t)(ph + (uint32_t)(M))) * g) >> 24);                                                \
      out[i] OUT y;                                                                                                                    \
      ph += step;                                                                                                                      \
    }                                                                                                                                  \
  }
OP_LOOP(op_set, 0, =)
OP_LOOP(op_add, 0, +=)
OP_LOOP(op_mod_set, in[i], =)
OP_LOOP(op_mod_add, in[i], +=)
HOT static __attribute__((noinline)) void op_fb(const op_t *o, int32_t dg, int32_t *out, int32_t add, int32_t *fb, int sh) {
  int32_t y0 = fb[0], y = fb[1], g = o->gain, step = o->step; /* add: -1, or 0 to replace what's there */
  uint32_t ph = o->phase;
  for (int i = 0; i < CTL; i++) {
    g += dg;
    int32_t m = (y0 + y) >> sh;
    y0 = y;
    y = (int32_t)(((int64_t)sin24((int32_t)(ph + (uint32_t)m)) * g) >> 24);
    out[i] = (out[i] & add) + y;
    ph += (uint32_t)step;
  }
  fb[0] = y0, fb[1] = y;
}
static void op_run(const op_t *o, int32_t to, const int32_t *in, int32_t *out, int add, int32_t *fb, int fbs) {
  int32_t dg = (to - o->gain + CTL / 2) >> LG_N;
  if (fb) {
    op_fb(o, dg, out, add ? -1 : 0, fb, fbs + 1);
  } else {
    (in ? add ? op_mod_add : op_mod_set : add ? op_add
                                              : op_set)((uint32_t)o->phase, (uint32_t)o->step, o->gain, dg, in, out);
  }
}

/* algorithms 4 and 6: the feedback goes round through three operators, or two: frame by frame */
static void ring_run(op_t *o, const int32_t *to, int n, int32_t *out, int32_t *fb, int fbs) {
  int32_t g[3], dg[3], y0 = fb[0], y = fb[1];
  for (int k = 0; k < n; k++) {
    g[k] = o[k].gain, dg[k] = (to[k] - g[k] + CTL / 2) >> LG_N;
  }
  for (int i = 0; i < CTL; i++) {
    int32_t m = fbs < 16 ? (y0 + y) >> (fbs + 1) : 0;
    for (int k = 0; k < n; k++) {
      g[k] += dg[k];
      m = (int32_t)(((int64_t)sin24((int32_t)((uint32_t)o[k].phase + (uint32_t)i * (uint32_t)o[k].step + (uint32_t)m)) * g[k]) >> 24);
    }
    y0 = y, y = m;
    out[i] += m;
  }
  fb[0] = y0, fb[1] = y;
}

static const uint8_t PMS[8] = {0, 10, 20, 33, 55, 92, 153, 255};
static const uint8_t AMS[4] = {0, 66, 109, 255};

/* the machine's quick knobs (e[]): BRIT and EDGE lift the modulators and the feedback, ATCK and DCAY the carriers'
 * envelopes in time, VIBR and TREM what the wheel does without the wheel */
HOT static void voice_run(dxv_t *x, int32_t *out, int32_t lfov, const track_t *d, int32_t bend) {
  const uint8_t *v = d->data, *alg = ALGORITHM[v[V_ALG]];
  int32_t bus[2][CTL], to[6];
  int t = x->track, fbs = v[V_FB] + (d->e[1] >> 3) > 0 ? 8 - clampi(v[V_FB] + (d->e[1] >> 3), 1, 7) : 16;
  int32_t in = lfo_delay(x, v), wheel = cc_now[t][1] + touch_now[t];
  int32_t pmd = clampi((int32_t)(((int64_t)(v[V_LPMD] * 165 >> 6) * in) >> 24) + wheel + d->e[4], 0, 255);
  int32_t amd = clampi((int32_t)(((int64_t)(v[V_LAMD] * 165 >> 6) * in) >> 24) + d->e[5], 0, 255);
  int sens = PMS[v[V_LPMS]];
  if (!sens && (wheel || d->e[4])) {
    sens = 33; /* (a voice deaf to its LFO still hears the wheel) */
  }
  int32_t pm = penv_next(&x->pitch, v) + bend;
  pm += (int32_t)(((int64_t)(pmd * sens) * (lfov - (1 << 23))) >> 15);
  if (x->slide) {
    x->slide = x->slide > 0 ? (x->slide > x->slide_step ? x->slide - x->slide_step : 0) : (-x->slide > x->slide_step ? x->slide + x->slide_step : 0);
    pm += x->slide;
  }
  int loud = 0, quick = d->e[2] | d->e[3];
  for (int o = 0; o < 6; o++) {
    op_t *p = &x->op[o];
    const uint8_t *b = v + 21 * o;
    int carrier = !(alg[o] & 3), rs = p->rate;
    if (quick && carrier) {
      rs = clampi(rs - (p->env.ix == 0 ? d->e[2] : d->e[3]) / 2, -40, 63);
      rs = rs < -(b[OP_R1 + (p->env.ix & 3)] * 41 >> 6) ? -(b[OP_R1 + (p->env.ix & 3)] * 41 >> 6) : rs;
      if (p->env.ix < 4) { /* (the rate it's in, as the knob is now) */
        int q = clampi((b[OP_R1 + p->env.ix] * 41 >> 6) + rs, 0, 63);
        p->env.inc = (4 + (q & 3)) << (2 + LG_N + (q >> 2));
      }
    }
    int32_t l = env_next(&p->env, b, p->ol, rs);
    if (b[OP_AMS]) {
      l -= (int32_t)(((int64_t)(amd * AMS[b[OP_AMS]]) * ((1 << 24) - lfov)) >> 14);
    }
    if (!carrier) {
      l += d->e[0] * (1 << 18);
    }
    to[o] = v[V_ON] >> (5 - o) & 1 && l > 0 ? exp24(clampi(l, 0, 0xF7FFFFF) - (14 << 24)) : 0;
    if (x->dying) {
      to[o] = 0;
    }
    p->step = freq24(p->freq + (b[OP_MODE] ? 0 : pm));
    loud |= carrier && (to[o] >= SILENT || p->gain >= SILENT || (p->env.ix < 3 && p->env.rising));
  }
  int has = 0, o = 0;
  if (v[V_ALG] == 3 || v[V_ALG] == 5) {
    int n = v[V_ALG] == 3 ? 3 : 2;
    ring_run(x->op, to, n, out, x->fb, fbs);
    o = n;
  }
  for (; o < 6; o++) {
    int f = alg[o], from = f >> 4 & 3, w = f & 3, add = f >> 2 & 1;
    if (x->op[o].gain >= SILENT || to[o] >= SILENT) {
      if (w && !(has >> w & 1)) {
        add = 0;
      }
      op_run(&x->op[o], to[o], from && has >> from & 1 ? bus[from - 1] : 0, w ? bus[w - 1] : out, w ? add : 1, (f & 0xC0) == 0xC0 && fbs < 16 ? x->fb : 0, fbs);
      has |= 1 << w;
    } else if (w && !add) {
      has &= ~(1 << w);
    }
  }
  for (o = 0; o < 6; o++) {
    x->op[o].phase += (uint32_t)x->op[o].step << LG_N;
    x->op[o].gain = to[o];
  }
  x->quiet = loud ? 0 : (uint8_t)(x->quiet + 1);
  if (x->dying || (x->quiet > 40 && (!x->held || x->op[0].env.ix >= 3))) {
    x->on = 0;
  }
}

HOT int dx7_render(int t, stereo_t *out) {
  const track_t *d = &song.track[t];
  int any = 0;
  int32_t buf[CTL], lfov = 0, bend = 0;
  for (int i = 0; i < DX_VOICES; i++) {
    dxv_t *x = &voice[i];
    if (!x->on || x->track != t) {
      continue;
    }
    if (!any++) {
      for (int k = 0; k < CTL; k++) {
        buf[k] = 0;
      }
      lfov = lfo_next(t, d->data);
      bend = (int32_t)(((int64_t)bend_now[t] * ((d->bend ? d->bend : 2) * ((1 << 24) / 12))) >> 13);
      bend += d->semi * ((1 << 24) / 12) + d->cents * ((1 << 24) / 1200);
    }
    voice_run(x, buf, lfov, d, bend);
  }
  if (!any) {
    return 0;
  }
  /* the more carriers, the quieter each, as in the chip (it divides by their number: a little less strict here) */
  static const uint16_t SHARE[7] = {256, 256, 160, 120, 100, 86, 76};
  int n = 0;
  for (int c = dx7_carriers(d->data[V_ALG]); c; c &= c - 1) {
    n++;
  }
  int32_t ex = (cc_now[t][11] + 1) * SHARE[n];
  for (int k = 0; k < CTL; k++) {
    int32_t y = mul15(buf[k] >> 10, ex); /* one carrier at full level: 32767 */
    out->l[k] += y;
    out->r[k] += y;
  }
  return 1;
}
