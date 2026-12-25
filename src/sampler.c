/* fomaseq's sampler: plays the bank's instruments (bank.c) as an SFZ player does. A note starts every region of the
 * instrument that its key, velocity and the regions' conditions (controllers, round robin, random, keyswitches,
 * trigger=release ..) let through; each is a voice with its own pitch, two filters, equalizer, three envelopes, three
 * LFOs, crossfades and what modulates them (bank/fsbank.h lists it all).
 *
 * A voice's opcodes are worked out into v[] when it starts, and again when a controller it listens to moves. Samples are
 * read straight from flash: 4-bit ADPCM decoded as it plays, or 16-bit. This code runs in audio(): integers only. */
#include "song.h"
#include "dsp.h"

#define VOICES 20
#define NEVER 0x7FFFFFFF

typedef struct {
  int32_t level; /* Q24 */
  uint32_t wait; /* frames left of the delay or the hold */
  uint8_t stage; /* 0 delay, 1 attack, 2 hold, 3 decay and sustain, 4 release, 5 over */
} adsr_t;
typedef struct {
  uint32_t ph, t; /* t: frames it has been running */
} lfo_t;
typedef struct {
  svfs_t s[3];
} filt_t;

typedef struct {
  uint8_t on, track, note, vel, held, dying, touch, gen;
  uint8_t moves, looping, idx, ended, pedal, one_shot; /* moves: its region has modulations */
  uint8_t choke;                                       /* a fast fade out: 6 ms */
  uint8_t cc_gen;
  uint32_t age, event; /* event: the note-on it came from */
  const fsb_region_t *r;
  const fsb_smp_t *s;
  uint16_t gen_kind;
  uint32_t dn, loops, wait; /* dn: the next sample to read; wait: frames before it starts */
  int32_t pred, h[4];       /* the decoder; the last four samples */
  uint32_t frac, ph;        /* Q16 */
  uint32_t seed;
  adsr_t aeg, feg, peg;
  lfo_t lfo[3];
  filt_t f1, f2, eq[3];
  int32_t slide, slide_step;        /* glide, cents Q8 */
  int32_t rnd_pitch, rnd_cut, base; /* base: what stays of the level (random, rt_decay), 1/100 dB */
  int32_t xgain, vgain;             /* crossfades and velocity, Q15 */
  int32_t gl, gr;                   /* the gains at the last block's end, Q15 */
  int16_t v[FSB_VALUES];
} sv_t;
static sv_t voice[VOICES];

static struct {
  uint16_t bound; /* the instrument and the bank this is about */
  uint8_t sw, prev, prev_vel, pedal;
  uint32_t held[4], on_cc[4], uses[4]; /* uses: the controllers its opcodes listen to */
  int32_t last_pitch;                  /* where a glide starts: cents */
} st[TRACKS];
static int uses(int t, int cc) { return st[t].uses[cc >> 5] >> (cc & 31) & 1; }
void sampler_rebind(int t) { st[t].bound = 0; }
static uint8_t key_vel[TRACKS][128] POOL;
static uint16_t key_seq[TRACKS][128] POOL, key_time[TRACKS][128] POOL; /* round robin; when it went down, blocks / 16 */
static uint32_t now_block, event_no;

static const int16_t DEFAULTS[][2] = {FSB_DEFAULTS};

/* ---- the opcodes, worked out for a voice */
static int32_t source(const sv_t *x, int src) { /* 0 .. 1 (bend -1 .. 1), Q15 */
  int t = x->track;
  return src < 128                ? cc_now[t][src] * 258
         : src == FSB_SRC_BEND    ? bend_now[t] * 4
         : src == FSB_SRC_CHANAFT ? touch_now[t] * 258
         : src == FSB_SRC_POLYAFT ? x->touch * 258
         : src == FSB_SRC_VEL     ? x->vel * 258
                                  : 0;
}

static int32_t xfade(int32_t at, int32_t lo, int32_t hi, int out, int linear) {
  int32_t g = at <= lo ? 0 : at >= hi ? 32767
                                      : (at - lo) * 32767 / (hi - lo);
  g = out ? 32767 - g : g;
  return linear ? g : sine((uint32_t)g << 15); /* equal power: a quarter of a sine */
}

static void resolve(sv_t *x) {
  int32_t v[FSB_VALUES], xg = 32767;
  const fsb_op_t *o = bank_op(x->r->first);
  int n = x->r->ops, curve = 0, vc_lo = 0, vc_hi = 127, vc_a = 0, vc_b = 32767, vc = 0;
  for (int i = 0; i < FSB_VALUES; i++) {
    v[i] = 0;
  }
  for (uint32_t i = 0; i < sizeof DEFAULTS / sizeof DEFAULTS[0]; i++) {
    v[DEFAULTS[i][0]] = DEFAULTS[i][1];
  }
  x->moves = 0;
  for (int i = 0; i < n; i++) {
    if (o[i].id < FSB_VALUES && o[i].src == FSB_SET) {
      v[o[i].id] = o[i].val;
    } else if (o[i].id == FSB_XF_CURVE) {
      curve = o[i].val;
    }
  }
  for (int i = 0; i < n; i++) {
    int id = o[i].id, src = o[i].src;
    if (id < FSB_VALUES && src != FSB_SET) {
      v[id] += o[i].val * source(x, src) >> 15;
      x->moves |= src != FSB_SRC_VEL;
    } else if (id >= FSB_XFIN_LOKEY && id <= FSB_XFOUT_HICC && !((id - FSB_XFIN_LOKEY) & 1) && i + 1 < n) {
      int kind = (id - FSB_XFIN_LOKEY) >> 2;
      int32_t at = kind == 0 ? x->note : kind == 1 ? x->vel
                                                   : cc_now[x->track][src & 127];
      xg = mul15(xg, xfade(at, o[i].val, o[i + 1].val, (id - FSB_XFIN_LOKEY) >> 1 & 1, curve >> kind & 1));
      x->moves |= kind == 2;
    } else if (id == FSB_VELCURVE) { /* the points around the velocity */
      vc = 1;
      if (src <= x->vel && src >= vc_lo) {
        vc_lo = src, vc_a = o[i].val;
      }
      if (src >= x->vel && src <= vc_hi) {
        vc_hi = src, vc_b = o[i].val;
      }
    }
  }
  const track_t *d = &song.track[x->track];
  v[FSB_CUTOFF] += d->e[0] * 100 + (uses(x->track, 74) ? 0 : (cc_now[x->track][74] - 64) * 50);
  v[FSB_RESONANCE] += d->e[1] * 3;
  if (v[FSB_FIL_TYPE] == FSB_FIL_NONE && v[FSB_CUTOFF] < 13500) {
    v[FSB_FIL_TYPE] = FSB_FIL_LPF2;
  }
  v[FSB_FEG_DEPTH] += d->e[2] * 75;
  if (d->e[2] && !v[FSB_FEG_START + 4] && v[FSB_FEG_START + 5] == 1000) { /* no filter envelope of its own: the level's */
    for (int i = 0; i < 7; i++) {
      v[FSB_FEG_START + i] = v[FSB_AEG_START + i];
    }
  }
  for (int i = 0; i < FSB_VALUES; i++) {
    x->v[i] = (int16_t)clampi(v[i], -32768, 32767);
  }
  x->xgain = xg;
  if (vc) {
    x->vgain = vc_hi > vc_lo ? vc_a + (vc_b - vc_a) * (x->vel - vc_lo) / (vc_hi - vc_lo) : vc_a;
  } else {
    int32_t sq = x->vel * x->vel * 65534 / 32258, tr = clampi(v[FSB_AMP_VELTRACK], -1000, 1000); /* (vel / 127)^2 */
    x->vgain = tr >= 0 ? 32767 - (32767 - sq) * tr / 1000 : 32767 + (int32_t)((int64_t)sq * tr / 1024);
  }
  x->cc_gen = cc_gen[x->track];
}

/* ---- the envelopes, a block at a time */
static uint32_t ms_frames(int32_t ms) { return (uint32_t)fsb_ms(ms < 0 ? 0 : ms) * 441u / 10u; }

static int32_t env_run(adsr_t *e, const int16_t *p, int expo, int faster) { /* p: start delay attack hold decay sustain release */
  int32_t sus = clampi(p[5], 0, 1000) * 16777, top = 1 << 24;
  if (e->stage == 0) {
    if (e->wait > CTL) {
      e->wait -= CTL;
      return e->level;
    }
    e->stage = 1;
    e->level = clampi(p[0], 0, 1000) * 16777;
  }
  if (e->stage == 1) {
    uint32_t n = ms_frames(p[2]);
    e->level = n <= CTL ? top : e->level + (int32_t)((1u << 29) / n);
    if (e->level >= top) {
      e->level = top;
      e->stage = 2;
      e->wait = ms_frames(p[3]);
    }
    return e->level;
  }
  if (e->stage == 2) {
    if (e->wait > CTL) {
      e->wait -= CTL;
      return e->level;
    }
    e->stage = 3;
  }
  int down = e->stage == 4;
  int32_t to = down ? 0 : sus;
  uint32_t n = ms_frames(down ? p[6] : p[4]);
  n = faster && n > 265 ? 265 : n;
  if (n <= CTL) {
    e->level = to;
  } else if (expo) {             /* -70 dB (of the way) in its time */
    uint32_t c = (1u << 22) / n; /* 8 * CTL / n, Q14 */
    c = c > 15000 ? 15000 : c;
    e->level += (int32_t)(((int64_t)(to - e->level) * c) >> 14);
  } else {
    int32_t s = (int32_t)((1u << 29) / n);
    e->level = e->level > to ? (e->level - s < to ? to : e->level - s) : (e->level + s > to ? to : e->level + s);
  }
  if (down && e->level < 4096) {
    e->level = 0;
    e->stage = 5;
  }
  return e->level;
}
static void env_begin(adsr_t *e, const int16_t *p) {
  e->stage = 0;
  e->level = 0;
  e->wait = ms_frames(p[1]);
}
static void env_release(adsr_t *e) {
  if (e->stage < 4) {
    e->stage = 4;
  }
}

static int32_t lfo_run(lfo_t *l, const int16_t *p) { /* p: delay fade freq depth; -> its depth's units */
  if (!p[3]) {
    return 0;
  }
  uint32_t d = ms_frames(p[0]), f = ms_frames(p[1]);
  l->t += CTL;
  if (l->t < d) {
    return 0;
  }
  l->ph += (uint32_t)clampi(p[2], 0, 10000) * 31165u; /* CTL / 44100 / 100 of a cycle */
  int32_t g = f && l->t - d < f ? (int32_t)((l->t - d) / (f / 1024u + 1u)) : 1024;
  return (int32_t)(((int64_t)(sine(l->ph) * clampi(g, 0, 1024)) * p[3]) >> 25);
}

/* ---- the samples */
static const uint16_t IMA_STEP[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const int8_t IMA_INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static inline int32_t ima(sv_t *x, const uint8_t *d) {
  int code = d[x->dn >> 1] >> ((x->dn & 1) << 2) & 15;
  int32_t step = IMA_STEP[x->idx], diff = step >> 3;
  if (code & 4) {
    diff += step;
  }
  if (code & 2) {
    diff += step >> 1;
  }
  if (code & 1) {
    diff += step >> 2;
  }
  x->pred = clampi(code & 8 ? x->pred - diff : x->pred + diff, -32768, 32767);
  x->idx = (uint8_t)clampi(x->idx + IMA_INDEX[code & 7], 0, 88);
  return x->pred;
}

static int32_t fetch(sv_t *x, const uint8_t *d) { /* the next sample, round its loop */
  const fsb_smp_t *s = x->s;
  if (x->looping && x->dn >= s->loop1) {
    x->dn = s->loop0;
    x->pred = s->loop_pred, x->idx = s->loop_idx;
  } else if (x->dn >= s->len) {
    if (!x->loops) {
      x->ended = x->ended < 4 ? x->ended + 1 : 4;
      return 0;
    }
    x->loops--;
    x->dn = 0;
    x->pred = s->pred0, x->idx = s->idx0;
  }
  if (s->fmt == FSB_PCM16) {
    return ((const int16_t *)d)[x->dn++];
  }
  int32_t y = ima(x, d);
  x->dn++;
  return y;
}

static void seek(sv_t *x, uint32_t to) {
  const fsb_smp_t *s = x->s;
  const uint8_t *d = bank_data() + s->data;
  x->dn = 0;
  x->pred = s->pred0, x->idx = s->idx0;
  if (s->fmt == FSB_PCM16 || !to) {
    x->dn = to;
    return;
  }
  if (!s->frames && to > 8192) { /* (fomajam's kits have no keyframes: not too far in) */
    to = 8192;
  }
  if (s->frames) {
    const fsb_key_t *k = (const fsb_key_t *)(bank_data() + s->frames) + to / FSB_KEYFRAME;
    x->dn = to / FSB_KEYFRAME * FSB_KEYFRAME;
    x->pred = k->pred, x->idx = k->idx > 88 ? 88 : k->idx;
  }
  while (x->dn < to) {
    ima(x, d);
    x->dn++;
  }
}

/* ---- the filters */
#define FLAT 92682 /* k = 1 / Q of no resonance, Q16 */
static void filter(filt_t *f, int32_t *b, int type, int32_t cents, int32_t res) {
  if (type == FSB_FIL_NONE) {
    return;
  }
  svfc_t c, c2;
  int32_t g = cut_g(cents), y, bp;
  int32_t k = (int32_t)(((uint64_t)db_gain(-res * 10) * FLAT) >> 16);
  k = clampi(k, 1500, 400000);
  if (type == FSB_FIL_LPF1 || type == FSB_FIL_HPF1 || type == FSB_FIL_APF1 || type == FSB_FIL_LSH || type == FSB_FIL_HSH ||
      type == FSB_FIL_BPF1 || type == FSB_FIL_BRF1) {
    int32_t a = pole_coef(g), gain = (int32_t)db_gain(res * 10) - 65536;
    for (int i = 0; i < CTL; i++) { /* one pole (BPF1, BRF1: a low and a high) */
      int32_t x = b[i], v = (int32_t)(((int64_t)a * (x * 64 - f->s[0].c1)) >> 16), lp = v + f->s[0].c1;
      f->s[0].c1 = lp + v;
      lp >>= 6;
      if (type == FSB_FIL_BPF1 || type == FSB_FIL_BRF1) {
        int32_t w = (int32_t)(((int64_t)a * ((x - lp) * 64 - f->s[0].c2)) >> 16), l2 = w + f->s[0].c2;
        f->s[0].c2 = l2 + w;
        l2 = l2 >> 5;
        b[i] = type == FSB_FIL_BPF1 ? l2 : x - l2;
      } else {
        b[i] = type == FSB_FIL_LPF1   ? lp
               : type == FSB_FIL_HPF1 ? x - lp
               : type == FSB_FIL_APF1 ? 2 * lp - x
               : type == FSB_FIL_LSH  ? x + (int32_t)(((int64_t)lp * gain) >> 16)
                                      : x + (int32_t)(((int64_t)(x - lp) * gain) >> 16);
      }
    }
    return;
  }
  int stages = type == FSB_FIL_LPF4 || type == FSB_FIL_HPF4 ? 2 : type == FSB_FIL_LPF6 || type == FSB_FIL_HPF6 ? 3
                                                                                                               : 1;
  int32_t peak = 0;
  if (type == FSB_FIL_PKF2) {
    peak = (int32_t)db_gain(res * 10) - 65536;
    k = 65536;
  }
  svf_coef(&c, g, k);
  if (stages > 1) {
    svf_coef(&c2, g, FLAT);
  }
  int hp = type == FSB_FIL_HPF2 || type == FSB_FIL_HPF4 || type == FSB_FIL_HPF6;
  for (int n = 0; n < stages; n++) {
    const svfc_t *q = n ? &c2 : &c;
    for (int i = 0; i < CTL; i++) {
      int32_t x = clampi(b[i], -262144, 262144);
      y = svf_step(q, &f->s[n], x, &bp);
      int32_t kb = (int32_t)(((int64_t)q->k * bp) >> 16);
      b[i] = hp ? x - kb - y : type == FSB_FIL_BPF2 ? kb
                           : type == FSB_FIL_BRF2   ? x - kb
                           : type == FSB_FIL_PKF2   ? x + (int32_t)(((int64_t)kb * peak) >> 16)
                                                    : y;
    }
  }
}

static void equalizer(sv_t *x, int32_t *b) {
  for (int n = 0; n < 3; n++) {
    const int16_t *p = &x->v[FSB_EQ1_FREQ + 3 * n];
    if (!p[2]) {
      continue;
    }
    int32_t bw = clampi(p[1], 1, 400), k = bw * 454 + bw * bw / 100 * bw * 36 / 1000; /* 2 sinh(ln2 / 2 * octaves), Q16 */
    int32_t gain = clampi(p[2], -9600, 2400), peak = (int32_t)db_gain(gain) - 65536, bp;
    svfc_t c;
    svf_coef(&c, cut_g(p[0]), k);
    for (int i = 0; i < CTL; i++) {
      int32_t y = clampi(b[i], -262144, 262144);
      svf_step(&c, &x->eq[n].s[0], y, &bp);
      b[i] = y + (int32_t)(((((int64_t)c.k * bp) >> 16) * peak) >> 16);
    }
  }
}

/* ---- starting and ending voices */
static void let_go(sv_t *x) {
  x->held = x->pedal = 0;
  if (!x->one_shot) {
    env_release(&x->aeg);
    env_release(&x->feg);
    env_release(&x->peg);
    if (x->v[FSB_LOOP] == FSB_LOOP_SUSTAIN) {
      x->looping = 0;
    }
  }
}

static void cut_off(sv_t *x) { /* off_by, polyphony: as off_mode says */
  int mode = x->v[FSB_OFF_MODE];
  if (mode == 1) {
    x->one_shot = 0;
    let_go(x);
  } else {
    if (mode == 2) {
      x->v[FSB_AEG_RELEASE] = x->v[FSB_OFF_TIME];
      x->moves = 0;
    }
    x->choke = mode != 2;
    env_release(&x->aeg);
    x->held = x->pedal = 0;
  }
}

static void start(int t, const fsb_region_t *r, int note, int vel, int32_t rt_blocks, int legato) {
  const track_t *d = &song.track[t];
  sv_t *x = 0;
  uint32_t best = 0;
  for (int i = 0; i < VOICES; i++) {
    uint32_t s = !voice[i].on ? 0xFFFFFFFFu : (voice[i].held ? 0 : 1u << 30) + (voice_age - voice[i].age);
    if (!x || s > best) {
      x = &voice[i], best = s;
    }
  }
  uint8_t *z = (uint8_t *)x;
  for (uint32_t i = 0; i < sizeof *x; i++) {
    z[i] = 0;
  }
  x->r = r;
  x->s = r->sample < FSB_GEN ? bank_sample(r->sample) : 0;
  x->gen_kind = r->sample;
  x->track = (uint8_t)t, x->note = (uint8_t)note, x->vel = (uint8_t)vel;
  x->gen = bank_gen;
  x->age = ++voice_age;
  x->event = event_no;
  x->seed = random32() | 1u;
  resolve(x);
  int16_t *v = x->v;
  int group = (uint16_t)v[FSB_GROUP], poly = v[FSB_POLYPHONY], same = v[FSB_NOTE_POLYPHONY];
  for (int i = 0; i < VOICES; i++) { /* who this one ends */
    sv_t *o = &voice[i];
    if (o != x && o->on && o->track == t && !o->choke && o->event != x->event) {
      if ((group && (uint16_t)o->v[FSB_OFF_BY] == group) || (d->mono && rt_blocks < 0)) {
        cut_off(o);
      } else if (poly || same) {
        int more = 0;
        for (int k = 0; k < VOICES; k++) { /* how many started after it */
          const sv_t *q = &voice[k];
          more += q != x && q->on && q->track == t && !q->choke && q->age > o->age && (poly ? q->v[FSB_GROUP] == o->v[FSB_GROUP] : q->note == o->note);
        }
        if ((poly && (uint16_t)o->v[FSB_GROUP] == group && more + 1 >= poly) || (same && o->note == note && more + 1 >= same)) {
          cut_off(o);
        }
      }
    }
  }
  int loop = v[FSB_LOOP];
  if (loop == FSB_LOOP_SAMPLE) {
    loop = x->s && x->s->loop1 ? FSB_LOOP_CONTINUOUS : FSB_LOOP_NONE;
  }
  x->one_shot = loop == FSB_LOOP_ONE_SHOT || v[FSB_COUNT] > 0 || rt_blocks >= 0;
  x->looping = (loop == FSB_LOOP_CONTINUOUS || loop == FSB_LOOP_SUSTAIN) && x->s && x->s->loop1;
  x->loops = v[FSB_COUNT] > 0 ? (uint32_t)v[FSB_COUNT] - 1u : 0;
  if (x->s) {
    uint32_t off = (uint32_t)clampi(v[FSB_OFFSET], 0, 32767) * 4u;
    if (v[FSB_OFFSET_RANDOM] > 0) {
      off += (random32() >> 16) % (uint32_t)v[FSB_OFFSET_RANDOM] * 4u;
    }
    off += x->s->len / 128u * (uint32_t)clampi(d->e[6], 0, 127);
    seek(x, off < x->s->len ? off : x->s->len - 1);
    const uint8_t *data = bank_data() + x->s->data;
    x->h[2] = fetch(x, data);
    x->h[3] = fetch(x, data);
    x->h[0] = x->h[1] = 0;
    x->frac = 1u << 16; /* (the first sample is due now) */
  }
  int32_t wait = fsb_ms(v[FSB_DELAY]);
  if (v[FSB_DELAY_RANDOM] > 0) {
    wait += (int32_t)((random32() >> 16) % (uint32_t)v[FSB_DELAY_RANDOM]);
  }
  x->wait = (uint32_t)clampi(wait, 0, 90000) * 441u / 10u;
  if (v[FSB_SYNC_BEATS] > 0 && playing) { /* the next multiple of sync_beats */
    uint32_t every = (uint32_t)v[FSB_SYNC_BEATS] * PPQ / 100u;
    every = every ? every : 1;
    x->wait += (every - 1 - (play_tick + every - 1) % every) * (beat_frames() / PPQ) + (uint32_t)clampi(v[FSB_SYNC_OFFSET], 0, 10000) * (beat_frames() / 100u);
  }
  x->rnd_pitch = v[FSB_PITCH_RANDOM] > 0 ? (int32_t)((random32() >> 16) % (2u * (uint32_t)v[FSB_PITCH_RANDOM] + 1u)) - v[FSB_PITCH_RANDOM] : 0;
  x->rnd_cut = v[FSB_FIL_RANDOM] > 0 ? (int32_t)((random32() >> 16) % (uint32_t)v[FSB_FIL_RANDOM]) : 0;
  x->base = v[FSB_AMP_RANDOM] > 0 ? (int32_t)((random32() >> 16) % (uint32_t)v[FSB_AMP_RANDOM]) : 0;
  if (rt_blocks >= 0) { /* a release sample: softer the longer the note was held (blocks of 16 x CTL frames) */
    x->base -= (int32_t)((int64_t)v[FSB_RT_DECAY] * rt_blocks * 761 >> 16);
  }
  env_begin(&x->aeg, &v[FSB_AEG_START]);
  env_begin(&x->feg, &v[FSB_FEG_START]);
  env_begin(&x->peg, &v[FSB_PEG_START]);
  if (d->glide && legato) {
    x->slide = (st[t].last_pitch - note * 100) * 256;
    x->slide_step = (x->slide < 0 ? -x->slide : x->slide) / (1 + d->glide * d->glide / 12) + 1;
  }
  x->held = rt_blocks < 0;
  x->gl = x->gr = -1; /* (starts at its level, not from nothing) */
  x->on = 1;
}

/* ---- which regions a note plays */
enum { BY_ON,
       BY_OFF,     /* the pedal up too */
       BY_KEY_OFF, /* the key alone */
       BY_CC };

static int down(int t, int k) { return st[t].held[k >> 5 & 3] >> (k & 31) & 1; }

static int plays(int t, const fsb_region_t *r, int note, int by, int others, int32_t rnd, int cc, int was) {
  const fsb_op_t *o = bank_op(r->first);
  int trigger = FSB_TRIG_ATTACK, prev = 0, len = 1, pos = 1, on_lo = -1, on_hi = 127, on_cc = -1;
  uint32_t bpm = 0;
  for (int i = 0; i < r->ops; i++) {
    int id = o[i].id, src = o[i].src, val = o[i].val;
    if (id < FSB_GATES) {
      continue;
    }
    switch (id) {
      case FSB_TRIGGER:
        trigger = val;
        break;
      case FSB_SEQ_LENGTH:
        len = val < 1 ? 1 : val;
        break;
      case FSB_SEQ_POSITION:
        pos = val;
        break;
      case FSB_LORAND:
        if (rnd < val) {
          return 0;
        }
        break;
      case FSB_HIRAND:
        if (rnd >= val && val < 32767) {
          return 0;
        }
        break;
      case FSB_LOCC:
      case FSB_HICC:
        if (id == FSB_LOCC ? cc_now[t][src & 127] < val : cc_now[t][src & 127] > val) {
          return 0;
        }
        break;
      case FSB_LOBEND:
      case FSB_HIBEND:
        if (id == FSB_LOBEND ? bend_now[t] < val * 4 : bend_now[t] > val * 4 + 3) {
          return 0;
        }
        break;
      case FSB_LOCHANAFT:
      case FSB_HICHANAFT:
        if (id == FSB_LOCHANAFT ? touch_now[t] < val : touch_now[t] > val) {
          return 0;
        }
        break;
      case FSB_LOBPM:
      case FSB_HIBPM:
        bpm = song_bpm10();
        if (id == FSB_LOBPM ? (int32_t)bpm < val : (int32_t)bpm >= val) {
          return 0;
        }
        break;
      case FSB_SW_LAST:
        if (st[t].sw != val) {
          return 0;
        }
        break;
      case FSB_SW_DOWN:
      case FSB_SW_UP:
        if (down(t, val) != (id == FSB_SW_DOWN)) {
          return 0;
        }
        break;
      case FSB_SW_PREVIOUS:
        if (st[t].prev != val) {
          return 0;
        }
        break;
      case FSB_SW_VEL:
        prev = val && others;
        break;
      case FSB_ON_LOCC:
        on_lo = val, on_cc = src;
        break;
      case FSB_ON_HICC:
        on_hi = val, on_cc = src;
        break;
      default:
        break;
    }
  }
  if (by == BY_CC) {
    int now = cc_now[t][cc];
    if (on_cc != cc || now < on_lo || now > on_hi || (was >= on_lo && was <= on_hi)) {
      return 0;
    }
  } else if (on_cc >= 0 ||
             !(by == BY_ON ? trigger == FSB_TRIG_ATTACK || (trigger == FSB_TRIG_FIRST && !others) || (trigger == FSB_TRIG_LEGATO && others)
                           : trigger == (by == BY_OFF ? FSB_TRIG_RELEASE : FSB_TRIG_RELEASE_KEY))) {
    return 0;
  }
  if (len > 1 && (key_seq[t][note] + (by == BY_ON ? 0 : len - 1)) % len != pos - 1) { /* (a release goes with its note-on) */
    return 0;
  }
  return 1 + prev; /* 2: at the velocity of the note before */
}

static const fsb_inst_t *bind(int t) { /* the track's instrument; a new one starts afresh */
  const fsb_inst_t *in = bank_inst(song.track[t].prog);
  uint16_t b = (uint16_t)(song.track[t].prog | bank_gen << 8);
  if (!in || st[t].bound == (b ^ 0x5555)) {
    return in;
  }
  st[t].bound = b ^ 0x5555;
  st[t].sw = in->sw;
  int bright = cc_now[t][74];
  for (int i = 0; i < 4; i++) {
    st[t].on_cc[i] = st[t].uses[i] = 0;
  }
  for (int i = 0; i < in->regions; i++) {
    const fsb_region_t *r = bank_region(in->first + i);
    const fsb_op_t *o = bank_op(r->first);
    for (int k = 0; k < r->ops; k++) {
      if (o[k].src < 128 && o[k].id != FSB_VELCURVE && o[k].id != FSB_SET_CC) {
        st[t].uses[o[k].src >> 5] |= 1u << (o[k].src & 31);
      }
      if (o[k].id == FSB_ON_LOCC || o[k].id == FSB_ON_HICC) {
        st[t].on_cc[o[k].src >> 5 & 3] |= 1u << (o[k].src & 31);
      } else if (o[k].id == FSB_SET_CC) {
        cc_now[t][o[k].src & 127] = (uint8_t)(o[k].val & 127);
        bright = o[k].src == 74 ? -1 : bright;
      }
    }
  }
  if (uses(t, 74) && bright == 64 && cc_now[t][74] == 64) { /* (64 is where fomaseq keeps its own: an SFZ expects 0) */
    cc_now[t][74] = 0;
  }
  return in;
}

static void trigger(int t, int note, int vel, int by, int others, int32_t held, int cc, int was) {
  const fsb_inst_t *in = bind(t);
  if (!in) {
    return;
  }
  int32_t rnd = (int32_t)(random32() >> 17);
  int any = 0;
  event_no++;
  for (int i = 0; i < in->regions; i++) {
    const fsb_region_t *r = bank_region(in->first + i);
    if (by == BY_CC || (note >= r->lokey && note <= r->hikey && vel >= r->lovel && vel <= r->hivel)) {
      int how = plays(t, r, note, by, others, rnd, cc, was);
      if (how) {
        start(t, r, note, how == 2 && st[t].prev_vel ? st[t].prev_vel : vel, by == BY_ON || by == BY_CC ? -1 : held, others);
        any = 1;
        if (by == BY_CC) {
          for (int k = 0; k < VOICES; k++) { /* (no key holds it) */
            voice[k].one_shot |= voice[k].on && voice[k].event == event_no;
          }
        }
      }
    }
  }
  if (any && by == BY_ON) {
    hits[t]++;
  }
}

void sampler_on(int t, int note, int vel, int legato) {
  const fsb_inst_t *in = bind(t);
  if (!in) {
    return;
  }
  st[t].held[note >> 5] |= 1u << (note & 31);
  if (in->sw_lo <= in->sw_hi && note >= in->sw_lo && note <= in->sw_hi) {
    st[t].sw = (uint8_t)note;
  }
  trigger(t, note, vel, BY_ON, legato, 0, 0, 0);
  key_vel[t][note] = (uint8_t)vel;
  key_seq[t][note] = (uint16_t)((key_seq[t][note] + 1u) % 5040u);
  key_time[t][note] = (uint16_t)(now_block >> 4);
  st[t].prev = (uint8_t)note, st[t].prev_vel = (uint8_t)vel;
  st[t].last_pitch = note * 100;
}

static void note_over(int t, int note, int by) {
  trigger(t, note, key_vel[t][note] ? key_vel[t][note] : 64, by, 0, (uint16_t)((now_block >> 4) - key_time[t][note]), 0, 0);
}

void sampler_off(int t, int note) {
  int pedal = cc_now[t][64] >= 64, late = 0;
  st[t].held[note >> 5] &= ~(1u << (note & 31));
  for (int i = 0; i < VOICES; i++) {
    sv_t *x = &voice[i];
    if (x->on && x->track == t && x->note == note && x->held) {
      if (pedal && x->v[FSB_SUSTAIN_SW]) {
        x->held = 0;
        x->pedal = 1;
        late = 1;
      } else {
        let_go(x);
      }
    }
  }
  note_over(t, note, BY_KEY_OFF);
  if (!late && !pedal) {
    note_over(t, note, BY_OFF);
  }
}

void sampler_cc(int t, int cc, int was, int now) {
  if (cc == 64 && was >= 64 && now < 64) { /* the pedal: what it held ends, each key's release samples once */
    uint32_t gone[4] = {0, 0, 0, 0};
    for (int i = 0; i < VOICES; i++) {
      sv_t *x = &voice[i];
      if (x->on && x->track == t && x->pedal) {
        gone[x->note >> 5] |= 1u << (x->note & 31);
        let_go(x);
      }
    }
    for (int k = 0; k < 128; k++) {
      if (gone[k >> 5] >> (k & 31) & 1) {
        note_over(t, k, BY_OFF);
      }
    }
  }
  if (bind(t) && (st[t].on_cc[cc >> 5 & 3] >> (cc & 31) & 1)) {
    trigger(t, 60, 127, BY_CC, 0, 0, cc, was);
  }
}

void sampler_release(int t) {
  for (int i = 0; i < VOICES; i++) {
    if (voice[i].on && voice[i].track == t && (voice[i].held || voice[i].pedal)) {
      let_go(&voice[i]);
    }
  }
  for (int i = 0; i < 4; i++) {
    st[t].held[i] = 0;
  }
}

void sampler_kill(int t) {
  for (int i = 0; i < VOICES; i++) {
    if (voice[i].on && voice[i].track == t) {
      voice[i].dying = 1;
    }
  }
  st[t].held[0] = st[t].held[1] = st[t].held[2] = st[t].held[3] = 0;
}

void sampler_voices(uint8_t *n) {
  for (int i = 0; i < VOICES; i++) {
    n[voice[i].track] += voice[i].on && !voice[i].dying;
  }
}
static sv_t *victim(uint32_t *score) {
  sv_t *best = 0;
  *score = 0;
  for (int i = 0; i < VOICES; i++) {
    sv_t *x = &voice[i];
    uint32_t s = (x->held ? 0 : 1u << 30) + (voice_age - x->age) + 1u;
    if (x->on && !x->dying && s > *score) {
      best = x, *score = s;
    }
  }
  return best;
}
uint32_t sampler_victim(void) {
  uint32_t s;
  victim(&s);
  return s;
}
int sampler_steal(void) {
  uint32_t s;
  sv_t *x = victim(&s);
  if (!x) {
    return 0;
  }
  x->dying = 1;
  return x->track;
}

/* a step up at phase 0, rounded off against aliasing (polyBLEP): what to add around it */
static int32_t rounded(uint32_t ph, uint32_t inc) {
  uint32_t w = inc >> 12 | 1u;
  if (ph < inc) {
    int32_t u = 4096 - (int32_t)(ph / w);
    return -(u * u >> 9);
  }
  if (~ph < inc) {
    int32_t u = 4096 - (int32_t)(~ph / w);
    return u * u >> 9;
  }
  return 0;
}

/* ---- a block of a voice */
HOT static void run(sv_t *x, stereo_t *out, stereo_t *fx) {
  const track_t *d = &song.track[x->track];
  int t = x->track;
  int32_t b[CTL];
  if (x->wait >= CTL) { /* its delay (a note let go meanwhile never sounds) */
    x->wait -= CTL;
    if ((!x->held && !x->pedal && !x->one_shot) || x->dying || x->choke) {
      x->on = 0;
    }
    return;
  }
  if (x->moves && x->cc_gen != cc_gen[t]) {
    resolve(x);
  }
  int16_t *v = x->v, amp[7];
  /* the envelopes, the knobs on top: ATCK DCAY RLSE -64..63 stretch the times up to 16 times either way */
  for (int i = 0; i < 7; i++) {
    amp[i] = v[FSB_AEG_START + i];
  }
  static const uint8_t KNOB[3][2] = {{2, 3}, {4, 4}, {6, 5}};
  for (int i = 0; i < 3; i++) {
    int e = d->e[KNOB[i][1]];
    if (e) {
      int32_t ms = fsb_ms(amp[KNOB[i][0]]);
      ms = (ms < 5 && e > 0 ? 5 : ms) * (int32_t)(exp2c(e * 100) >> 8) >> 8;
      amp[KNOB[i][0]] = (int16_t)(ms > 16383 ? 16383 : ms);
      if (i == 1 && amp[5] == 1000 && e < 0) {
        amp[5] = 0; /* (it never decayed: now it does) */
        amp[4] = (int16_t)(4000 >> (-e / 8));
      }
    }
  }
  int32_t a = env_run(&x->aeg, amp, 1, x->choke), f = env_run(&x->feg, &v[FSB_FEG_START], 0, 0), p = env_run(&x->peg, &v[FSB_PEG_START], 0, 0);
  int32_t la = lfo_run(&x->lfo[0], &v[FSB_ALFO_DELAY]), lf = lfo_run(&x->lfo[1], &v[FSB_FLFO_DELAY]);
  int32_t lp = lfo_run(&x->lfo[2], &v[FSB_PLFO_DELAY]);
  /* the pitch */
  int32_t bend = bend_now[t], up = d->bend ? d->bend * 100 : v[FSB_BEND_UP], dn = d->bend ? -d->bend * 100 : v[FSB_BEND_DOWN];
  int32_t cents = (x->note - v[FSB_KEYCENTER]) * v[FSB_KEYTRACK] + v[FSB_TUNE] + v[FSB_PITCH_VEL] * x->vel / 127 + x->rnd_pitch + lp;
  cents += (int32_t)(((int64_t)p * v[FSB_PEG_DEPTH]) >> 24) + d->semi * 100 + d->cents;
  cents += bend >= 0 ? up * bend / 8192 : dn * -bend / 8192;
  int wheel = d->e[7] + (x->moves ? 0 : cc_now[t][1]); /* (an instrument that listens to controllers does so itself) */
  if (wheel) {
    x->lfo[2].ph += v[FSB_PLFO_DEPTH] ? 0 : 5u * 97391u * CTL;
    cents += (sine(x->lfo[2].ph) >> 5) * wheel >> 11;
  }
  if (x->slide) {
    int32_t s = x->slide_step;
    x->slide = x->slide > s ? x->slide - s : x->slide < -s ? x->slide + s
                                                           : 0;
    cents += x->slide >> 8;
  }
  uint32_t rate = exp2c(cents); /* Q16 */
  if (x->s) {
    const uint8_t *data = bank_data() + x->s->data;
    uint32_t step = (uint32_t)(((uint64_t)rate * (x->s->rate * 64u / 11025u)) >> 16), frac = x->frac; /* rate / 44100, Q16 */
    int32_t *h = x->h;
    step = step > 32u << 16 ? 32u << 16 : step;
    for (int i = 0; i < CTL; i++) {
      while (frac >= 1u << 16) {
        h[0] = h[1], h[1] = h[2], h[2] = h[3];
        h[3] = fetch(x, data);
        frac -= 1u << 16;
      }
      int32_t c1 = (h[2] - h[0]) / 2, c3 = (h[3] - h[0]) / 2 + (h[1] - h[2]) * 3 / 2, c2 = h[0] - h[1] + c1 - c3, q = (int32_t)(frac >> 4);
      b[i] = ((((c3 * q >> 12) + c2) * q >> 12) + c1) * q / 4096 + h[1];
      frac += step;
    }
    x->frac = frac;
  } else {
    uint32_t inc = (uint32_t)(((uint64_t)note_inc(clampi(v[FSB_KEYCENTER], 0, 127)) * rate) >> 16), ph = x->ph;
    for (int i = 0; i < CTL; i++, ph += inc) {
      int32_t s = (int32_t)ph >> 16, y = 0;
      switch (x->gen_kind) {
        case FSB_GEN_SINE:
          y = sine(ph);
          break;
        case FSB_GEN_SAW:
          y = s - rounded(ph + 0x80000000u, inc);
          break;
        case FSB_GEN_SQUARE:
          y = (s < 0 ? -32767 : 32767) + rounded(ph, inc) - rounded(ph + 0x80000000u, inc);
          break;
        case FSB_GEN_TRIANGLE:
          y = (s < 0 ? -s : s) * 2 - 32768;
          break;
        case FSB_GEN_NOISE:
          x->seed ^= x->seed << 13, x->seed ^= x->seed >> 17, x->seed ^= x->seed << 5;
          y = (int32_t)x->seed >> 16;
          break;
        default:
          break;
      }
      b[i] = y;
    }
    x->ph = ph;
  }
  /* the filters */
  int32_t key = (x->note - v[FSB_FIL_KEYCENTER]) * v[FSB_FIL_KEYTRACK];
  int32_t cut = key + v[FSB_FIL_VELTRACK] * x->vel / 127 + x->rnd_cut + lf + (int32_t)(((int64_t)f * v[FSB_FEG_DEPTH]) >> 24);
  filter(&x->f1, b, v[FSB_FIL_TYPE], v[FSB_CUTOFF] + cut, v[FSB_RESONANCE]);
  filter(&x->f2, b, v[FSB_FIL2_TYPE], v[FSB_CUTOFF2] + key, v[FSB_RESONANCE2]);
  equalizer(x, b);
  /* the level */
  int32_t db = v[FSB_VOLUME] + x->base + la + (x->note - v[FSB_AMP_KEYCENTER]) * v[FSB_AMP_KEYTRACK];
  int32_t g = (int32_t)(db_gain(clampi(db, -14400, 2400)) >> 1); /* Q15, up to 16 */
  g = (int32_t)((int64_t)g * clampi(v[FSB_AMPLITUDE], 0, 4000) / 1024 * 131 >> 7);
  g = mul15(mul15(g, x->vgain), x->xgain);
  g = uses(t, 11) ? g : mul15(g, (cc_now[t][11] + 1) * 256);
  g = (int32_t)(((int64_t)g * a) >> 24);
  if (x->dying) {
    g = 0;
  }
  int32_t pan = clampi(v[FSB_PAN], -1000, 1000); /* a balance: the middle is as loud as the sample */
  int32_t gl = pan > 0 ? g * (1000 - pan) / 1000 : g, gr = pan < 0 ? g * (1000 + pan) / 1000 : g;
  if (x->gl < 0) {
    x->gl = x->aeg.stage == 1 ? 0 : gl;
    x->gr = x->aeg.stage == 1 ? 0 : gr;
  }
  int32_t l = x->gl * 32, r = x->gr * 32, dl = gl - x->gl, dr = gr - x->gr; /* Q20: a line to the new gains */
  int32_t f1 = v[FSB_FX1], f2 = v[FSB_FX2];
  for (int i = 0; i < CTL; i++) {
    l += dl, r += dr;
    int32_t yl = (int32_t)(((int64_t)b[i] * l) >> 20), yr = (int32_t)(((int64_t)b[i] * r) >> 20);
    out->l[i] += yl;
    out->r[i] += yr;
    if (f1 | f2) {
      fx->l[i] += (yl + yr) * f1 / 2048;
      fx->r[i] += (yl + yr) * f2 / 2048;
    }
  }
  x->gl = gl, x->gr = gr;
  if (x->dying || x->aeg.stage == 5 || x->ended >= 4 || (x->gen_kind == FSB_GEN_SILENCE && !x->held)) {
    x->on = 0;
  }
}

HOT int sampler_render(int t, stereo_t *out, stereo_t *fx) {
  static uint16_t busy; /* the tracks with a voice */
  int any = 0;
  if (!t) {
    now_block++;
    busy = 0;
    for (int i = 0; i < VOICES; i++) {
      busy |= (uint16_t)(voice[i].on ? 1u << voice[i].track : 0);
    }
  }
  if (!(busy >> t & 1)) {
    return 0;
  }
  for (int i = 0; i < VOICES; i++) {
    sv_t *x = &voice[i];
    if (x->on && x->track == t) {
      if (x->gen != bank_gen) { /* another bank: what it read is gone */
        x->on = 0;
        continue;
      }
      if (song.track[t].machine != M_SAMPLER) {
        x->dying = 1;
      }
      run(x, out, fx);
      any = 1;
    }
  }
  return any;
}
