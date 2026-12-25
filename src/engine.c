/* fomaseq's sound: the timeline's clock, every note's way to its machine, the mix. Everything runs in 32-frame blocks
 * (CTL). This code runs in audio(): integers only, no screen, no flash.
 *
 *   track -> its level and pan -> the master, or a bus (OUT), and the sends to the four busses
 *   bus   -> its two effects -> its level and pan -> the master or another bus, and its sends to the other busses
 *   master -> its two effects -> a soft clip -> the output
 * The busses go in order; what one sends to a bus before it is heard a block (0.7 ms) later, so any routing works.
 *
 * The timeline follows the platform's MIDI clock (fm1.h clock_*): 24 ticks a beat, its own tempo or one coming in, with
 * four of ours (PPQ 96) between two of them. */
#include "song.h"

volatile uint8_t playing, recording;
volatile uint32_t play_tick;
volatile uint16_t hits[TRACKS];
volatile uint8_t cpu_load, cpu_peak, voices_now;
int16_t scope[SCOPE_LEN];
volatile uint32_t scope_at;
volatile uint16_t meter[TRACKS + BUSES + 1];
uint32_t voice_age;
uint8_t cc_now[TRACKS][128], touch_now[TRACKS], cc_gen[TRACKS];
int16_t bend_now[TRACKS];

uint32_t song_bpm10(void) {
  uint32_t b = clock_bpm();
  return b >= 2000 ? b / 10u : song.bpm10;
}
uint32_t beat_frames(void) {
  static uint32_t was, f = 22050;
  uint32_t b = song_bpm10();
  if (b != was) {
    was = b;
    f = 26460000u / (b < 200 ? 200 : b); /* 44100 * 60 * 10 */
  }
  return f;
}

/* ---- requests from loop(): loop() queues them, audio() carries them out */
enum { EV_ON,
       EV_OFF,
       EV_MIDI,
       EV_CC,
       EV_BEND,
       EV_TOUCH,
       EV_RESET };
#define QLEN 128
static struct {
  uint8_t kind, a, b, c;
} queue[QLEN];
static volatile uint8_t q_head, q_tail; /* loop() writes the head, audio() the tail */

static void push(int kind, int a, int b, int c) {
  uint8_t h = q_head, next = (h + 1) & (QLEN - 1);
  if (next == q_tail) {
    return; /* full: drop it */
  }
  queue[h].kind = (uint8_t)kind;
  queue[h].a = (uint8_t)a;
  queue[h].b = (uint8_t)b;
  queue[h].c = (uint8_t)c;
  compiler_barrier();
  q_head = next;
}
void live_on(int t, int note, int vel) { push(EV_ON, t, note, vel); }
void live_off(int t, int note) { push(EV_OFF, t, note, 0); }
void live_cc(int t, int cc, int v) { push(EV_CC, t, cc, v); }
void live_bend(int t, int bend) { push(EV_BEND, t, (bend + 8192) & 127, (bend + 8192) >> 7); }
void live_touch(int t, int note, int v) { push(EV_TOUCH, t, note < 0 ? 255 : note, v); }
void live_reset(int t) { push(EV_RESET, t, 0, 0); }
void midi_out(int status, int d1, int d2) { push(EV_MIDI, status, d1, d2); }

/* ---- a track's notes: the keys down, in order, for MONO (the one before comes back) and legato */
#define KEYS 10
static struct {
  uint8_t n, note[KEYS], vel[KEYS];
  uint32_t pend[4]; /* let go, but the pedal holds them */
} down[TRACKS];

static uint8_t fresh;         /* notes started: make_room() is due */
static uint16_t took[TRACKS]; /* what each track's voices took this block, us */
static void machine_on(int t, int note, int vel, int legato) {
  int m = song.track[t].machine;
  if (m == M_SAMPLER) {
    fresh = 1;
    sampler_on(t, note, vel, legato);
  } else if (m == M_DX7) {
    fresh = 1;
    dx7_on(t, note, vel, legato);
  } else if (IS_ENGINE(m)) {
    fresh = 1;
    synths_on(t, note, vel, legato);
  } else if (IS_DRUMS(m)) {
    drums_on(t, note, vel);
  } else {
    midi_send((uint8_t)(0x90 | song.track[t].mch), (uint8_t)note, (uint8_t)vel);
    hits[t]++;
  }
}
static void machine_off(int t, int note) {
  int m = song.track[t].machine;
  if (m == M_SAMPLER) {
    sampler_off(t, note);
  } else if (m == M_DX7) {
    dx7_off(t, note);
  } else if (IS_ENGINE(m)) {
    synths_off(t, note);
  } else if (m == M_MIDI) {
    midi_send((uint8_t)(0x80 | song.track[t].mch), (uint8_t)note, 0);
  }
}

static void note_on(int t, int note, int vel) {
  int n = down[t].n, legato = n > 0;
  for (int i = 0; i < n; i++) { /* the same key again (a clip's over a live one) */
    if (down[t].note[i] == note) {
      for (n--; i < n; i++) {
        down[t].note[i] = down[t].note[i + 1], down[t].vel[i] = down[t].vel[i + 1];
      }
    }
  }
  if (n == KEYS) {
    for (int i = 0; i < KEYS - 1; i++) {
      down[t].note[i] = down[t].note[i + 1], down[t].vel[i] = down[t].vel[i + 1];
    }
    n--;
  }
  down[t].note[n] = (uint8_t)note, down[t].vel[n] = (uint8_t)vel;
  down[t].n = (uint8_t)(n + 1);
  down[t].pend[note >> 5] &= ~(1u << (note & 31));
  machine_on(t, note, vel < 1 ? 1 : vel > 127 ? 127
                                              : vel,
             legato);
}

static void note_off(int t, int note) {
  int n = down[t].n, last = n && down[t].note[n - 1] == note, m = song.track[t].machine;
  for (int i = 0; i < n; i++) {
    if (down[t].note[i] == note) {
      for (n--; i < n; i++) {
        down[t].note[i] = down[t].note[i + 1], down[t].vel[i] = down[t].vel[i + 1];
      }
    }
  }
  down[t].n = (uint8_t)n;
  if (song.track[t].mono && n && m != M_MIDI && !IS_DRUMS(m)) { /* the key still down takes over */
    if (last) {
      machine_on(t, down[t].note[n - 1], down[t].vel[n - 1], 1);
    }
    return;
  }
  if (cc_now[t][64] >= 64 && m != M_SAMPLER && m != M_MIDI) { /* (the sampler has its own pedal) */
    down[t].pend[note >> 5] |= 1u << (note & 31);
    return;
  }
  machine_off(t, note);
}

static void set_cc(int t, int cc, int v) {
  int was = cc_now[t][cc], m = song.track[t].machine;
  cc_now[t][cc] = (uint8_t)v;
  cc_gen[t]++;
  if (m == M_SAMPLER) {
    sampler_cc(t, cc, was, v);
  } else if (m == M_MIDI) {
    midi_send((uint8_t)(0xB0 | song.track[t].mch), (uint8_t)cc, (uint8_t)v);
  } else if (cc == 64 && was >= 64 && v < 64) {
    for (int k = 0; k < 128; k++) {
      if (down[t].pend[k >> 5] >> (k & 31) & 1) {
        machine_off(t, k);
      }
    }
    for (int i = 0; i < 4; i++) {
      down[t].pend[i] = 0;
    }
  }
}
static void set_bend(int t, int b) {
  bend_now[t] = (int16_t)b;
  cc_gen[t]++;
  if (song.track[t].machine == M_MIDI) {
    midi_send((uint8_t)(0xE0 | song.track[t].mch), (uint8_t)((b + 8192) & 127), (uint8_t)((b + 8192) >> 7));
  }
}

static void all_off(int t) { /* let go of everything */
  for (int i = 0; i < down[t].n; i++) {
    if (song.track[t].machine == M_MIDI) {
      machine_off(t, down[t].note[i]);
    }
  }
  down[t].n = 0;
  for (int i = 0; i < 4; i++) {
    down[t].pend[i] = 0;
  }
  sampler_release(t);
  dx7_release(t);
  synths_release(t);
}
static void controllers_reset(int t) {
  for (int c = 0; c < 128; c++) {
    cc_now[t][c] = 0;
  }
  cc_now[t][7] = 100, cc_now[t][10] = 64, cc_now[t][11] = 127, cc_now[t][74] = 64;
  bend_now[t] = 0;
  touch_now[t] = 0;
  cc_gen[t]++;
  sampler_rebind(t); /* (its set_cc values again) */
}
static void reset(int t) { /* another machine or sound */
  all_off(t);
  sampler_kill(t);
  dx7_kill(t);
  synths_kill(t);
  drums_kill(t);
  controllers_reset(t);
}

/* ---- what the timeline plays: notes with an end, parameters on their way */
#define PENDING 72
static struct {
  uint16_t left; /* ticks */
  uint8_t track, note;
} due[PENDING];
#define RAMPS 24
static struct {
  uint32_t left, len;
  uint8_t track, id, from, to;
} ramp[RAMPS];

void engine_note(int t, int note, int vel, uint32_t ticks) {
  int pick = 0;
  for (int i = 0; i < PENDING; i++) {
    if (due[i].left && due[i].track == t && due[i].note == note) { /* it sounds still: this one starts over */
      note_off(t, note);
      pick = i;
      break;
    }
    if (!due[i].left || (due[pick].left && due[i].left < due[pick].left)) {
      pick = due[pick].left ? i : pick;
    }
  }
  if (due[pick].left && !(due[pick].track == t && due[pick].note == note)) { /* full: the one that ends first ends now */
    note_off(due[pick].track, due[pick].note);
  }
  note_on(t, note, vel);
  due[pick].track = (uint8_t)t, due[pick].note = (uint8_t)note;
  due[pick].left = (uint16_t)(ticks < 1 ? 1 : ticks > 65535 ? 65535
                                                            : ticks);
}

static void apply(int t, int id, int v7) { param_set(t, id, param_scaled(t, id, v7)); }

void engine_auto(int t, int id, int v7, uint32_t ticks) {
  int pick = -1;
  for (int i = 0; i < RAMPS; i++) {
    if (ramp[i].left && ramp[i].id == id && (id >= P_BUS || ramp[i].track == t)) {
      ramp[i].left = 0; /* (this takes over) */
    }
    pick = ramp[i].left ? pick : i;
  }
  if (!ticks || pick < 0) {
    apply(t, id, v7);
    return;
  }
  ramp[pick].track = (uint8_t)t, ramp[pick].id = (uint8_t)id;
  ramp[pick].from = (uint8_t)param_to7(t, id, param_get(t, id)), ramp[pick].to = (uint8_t)v7;
  ramp[pick].left = ramp[pick].len = ticks;
}

static void run_tick(uint32_t tick) {
  for (int i = 0; i < PENDING; i++) {
    if (due[i].left && !--due[i].left) {
      note_off(due[i].track, due[i].note);
    }
  }
  for (int i = 0; i < RAMPS; i++) {
    if (ramp[i].left) {
      ramp[i].left--;
      int32_t in = (int32_t)(ramp[i].len - ramp[i].left);
      apply(ramp[i].track, ramp[i].id, ramp[i].from + (ramp[i].to - ramp[i].from) * in / (int32_t)ramp[i].len);
    }
  }
  seq_tick(tick);
}

static void silence(void) { /* the timeline stopped, or jumped: its notes end */
  for (int i = 0; i < PENDING; i++) {
    if (due[i].left) {
      due[i].left = 0;
      note_off(due[i].track, due[i].note);
    }
  }
  for (int i = 0; i < RAMPS; i++) {
    ramp[i].left = 0;
  }
}

/* ---- the clock */
static int32_t pos, base; /* the next tick to play; the tick of the last clock */
static uint32_t since;    /* frames since then */
static uint8_t started;   /* the first clock after a start is tick 0 */
static volatile int32_t start_at, seek_to = -1;
static int32_t click_left, click_ph, click_hi;

void engine_play(uint32_t tick) {
  start_at = (int32_t)tick;
  clock_start();
}
void engine_stop(void) { clock_stop(); }
void engine_seek(uint32_t tick) { seek_to = (int32_t)tick; }

static void clock_tick(void) {
  if (started) {
    started = 0;
  } else {
    base += 4;
  }
  since = 0;
}

static void advance(void) {
  uint32_t one = beat_frames() / PPQ, sub = since / (one ? one : 1);
  int32_t to = base + (int32_t)(sub > 3 ? 3 : sub);
  if (song_lock || started) {
    return;
  }
  while (pos <= to && playing) {
    if (pos % PPQ == 0) {
      uint32_t end = song_end();
      if (!song.loop && !recording && end && (uint32_t)pos >= end * PPQ) { /* the end of the song */
        playing = 0;
        clock_stop();
        silence();
        pos = 0;
        break;
      }
      if (song.click == 2 || (song.click && recording)) {
        click_left = 1300;
        click_hi = pos / PPQ % song.beats == 0;
      }
    }
    play_tick = (uint32_t)pos;
    run_tick((uint32_t)pos);
    pos++;
    int32_t end = (song.loop_at + song.loop_len) * PPQ;
    if (song.loop && song.loop_len && pos == end) {
      int32_t l = song.loop_len * PPQ;
      pos -= l, base -= l, to -= l;
    }
  }
}

static void transport(int what) {
  if (what == CLOCK_STOP) {
    if (playing) {
      playing = 0;
      silence();
    }
    return;
  }
  if (what == CLOCK_START) {
    silence();
    pos = start_at;
    start_at = 0;
    for (int t = 0; t < TRACKS; t++) { /* each MIDI track's program, as the song starts */
      if (song.track[t].machine == M_MIDI && song.track[t].prog) {
        midi_send((uint8_t)(0xC0 | song.track[t].mch), (uint8_t)(song.track[t].prog - 1), 0);
      }
    }
  } else if (playing) {
    return; /* (continue only from stopped) */
  }
  base = pos;
  since = 0;
  started = 1;
  play_tick = (uint32_t)pos;
  playing = 1;
}

/* ---- the mix */
static stereo_t bus_in[BUSES + 1], late[BUSES];                        /* late: for the next block (a send to a bus before) */
static int32_t gain_l[TRACKS + BUSES + 1], gain_r[TRACKS + BUSES + 1]; /* where the last block's level and pan ended, Q15 */

static void clear_s(stereo_t *s) {
  for (int i = 0; i < CTL; i++) {
    s->l[i] = s->r[i] = 0;
  }
}
HOT static void add_s(stereo_t *to, const stereo_t *x, int32_t g) { /* g: Q12 */
  if (!g) {
    return;
  }
  if (g == 4096) { /* (most of them) */
    UNROLL
    for (int i = 0; i < CTL; i++) {
      to->l[i] += x->l[i];
      to->r[i] += x->r[i];
    }
    return;
  }
  UNROLL
  for (int i = 0; i < CTL; i++) {
    to->l[i] += (int32_t)(((int64_t)x->l[i] * g) >> 12);
    to->r[i] += (int32_t)(((int64_t)x->r[i] * g) >> 12);
  }
}

static void metered(int s, int32_t peak) { /* a strip's meter, and what ducking listens to */
  int32_t was = meter[s];
  was -= (was >> 7) + 1;
  peak = clampi(peak, 0, 65535);
  meter[s] = (uint16_t)(peak > was ? peak : was < 0 ? 0
                                                    : was);
  if (s < TRACKS) {
    fx_key[s] = peak;
  }
}
/* a strip's level and pan on x, moving in a line from where they were (no zipper noise); its meter */
HOT static void strip(int s, stereo_t *x, const int32_t *mono, int level, int pan) {
  /* Q15: a bus at 100 is as it is (127: +4 dB); a track is 7 dB under its machine's loudness, so that twelve fit */
  int32_t g = level * level * (s < TRACKS ? 24000 : 53687) >> 14;
  int32_t gl = pan > 64 ? g * (127 - pan) / 63 : g, gr = pan < 64 ? g * pan / 64 : g;
  int32_t peak = 0;
  const int32_t *xl = mono ? mono : x->l, *xr = mono ? mono : x->r;
  if (gl == gain_l[s] && gr == gain_r[s]) { /* (as it nearly always is) */
    UNROLL
    for (int i = 0; i < CTL; i++) {
      int32_t a = (int32_t)(((int64_t)xl[i] * gl) >> 15), b = (int32_t)(((int64_t)xr[i] * gr) >> 15);
      x->l[i] = a, x->r[i] = b;
      a = a < 0 ? -a : a, b = b < 0 ? -b : b;
      a = a > b ? a : b;
      peak = a > peak ? a : peak;
    }
  } else {
    int32_t l = gain_l[s] * CTL, r = gain_r[s] * CTL, dl = gl - gain_l[s], dr = gr - gain_r[s];
    for (int i = 0; i < CTL; i++) {
      l += dl, r += dr;
      int32_t a = (int32_t)(((int64_t)xl[i] * l) >> 20), b = (int32_t)(((int64_t)xr[i] * r) >> 20);
      x->l[i] = a, x->r[i] = b;
      a = a < 0 ? -a : a, b = b < 0 ? -b : b;
      a = a > b ? a : b;
      peak = a > peak ? a : peak;
    }
    gain_l[s] = gl, gain_r[s] = gr;
  }
  metered(s, peak);
}

static int32_t send_gain(int v) { return v * v * 1066 >> 12; } /* 0..127 -> Q12, 127: +0.2 dB */

/* most of the time most tracks and busses are silent: what has nothing in it is not mixed, only what is awake */
static uint8_t fed[BUSES + 1], late_fed[BUSES + 1];     /* something was added to it (else what's in it is old) */
static void feed(int b, const stereo_t *x, int32_t g) { /* g: Q12 */
  if (!g) {
    return;
  }
  if (!fed[b]) {
    clear_s(&bus_in[b]);
    fed[b] = 1;
  }
  add_s(&bus_in[b], x, g);
}
static void feed_late(int b, const stereo_t *x, int32_t g) {
  if (!g) {
    return;
  }
  if (!late_fed[b]) {
    clear_s(&late[b]);
    late_fed[b] = 1;
  }
  add_s(&late[b], x, g);
}

HOT static void render(int32_t *out) {
  static uint16_t was_mute;
  static stereo_t x, fx;
  static int32_t mono[CTL];
  static uint8_t clean; /* 1: x and fx are all 0; 2: mono is */
  uint16_t off = (uint16_t)(song.mute | (song.solo ? ~song.solo : 0));
  for (int b = 0; b <= BUSES; b++) {
    fed[b] = late_fed[b];
    if (fed[b]) {
      bus_in[b] = late[b];
      late_fed[b] = 0;
    }
  }
  for (int t = 0; t < TRACKS; t++) {
    const track_t *d = &song.track[t];
    if ((off & ~was_mute) >> t & 1) {
      all_off(t);
    }
    if (!(clean & 1)) {
      clear_s(&x);
      clear_s(&fx);
    }
    if (!(clean & 2)) {
      for (int i = 0; i < CTL; i++) {
        mono[i] = 0;
      }
    }
    clean = 3;
    uint32_t from = micros();
    int any = sampler_render(t, &x, &fx); /* (each notices a track that stopped being its own) */
    any |= dx7_render(t, &x);
    int one = synths_render(t, mono);
    one |= drums_render(t, mono);
    took[t] += (uint16_t)(micros() - from);
    if (!(any | one)) {
      metered(t, 0);
      continue;
    }
    clean = 0;
    if (one && !any) { /* (nothing in x: its strip writes it) */
      strip(t, &x, mono, off >> t & 1 ? 0 : d->level, d->pan);
    } else if (one) {
      UNROLL
      for (int i = 0; i < CTL; i++) {
        x.l[i] += mono[i];
        x.r[i] += mono[i];
      }
    }
    if (any) {
      strip(t, &x, 0, off >> t & 1 ? 0 : d->level, d->pan);
    }
    feed(d->out ? d->out - 1 : MASTER, &x, 4096);
    for (int b = 0; b < BUSES; b++) {
      feed(b, &x, send_gain(d->send[b]));
    }
    if (d->machine == M_SAMPLER && !(off >> t & 1)) { /* effect1 and effect2: busses 1 and 2 */
      int32_t f1 = 0, f2 = 0;
      for (int i = 0; i < CTL; i++) {
        f1 |= fx.l[i], f2 |= fx.r[i];
      }
      for (int b = 0; b < 2; b++) {
        if (b ? !f2 : !f1) {
          continue;
        }
        if (!fed[b]) {
          clear_s(&bus_in[b]);
          fed[b] = 1;
        }
        const int32_t *f = b ? fx.r : fx.l;
        for (int i = 0; i < CTL; i++) {
          bus_in[b].l[i] += f[i], bus_in[b].r[i] += f[i];
        }
      }
    }
  }
  was_mute = off;
  for (int b = 0; b <= BUSES; b++) {
    const bus_t *d = &song.bus[b];
    stereo_t *y = &bus_in[b];
    if (!fed[b]) {
      if (!fx_awake(b)) { /* nothing in, and no tail left */
        metered(TRACKS + b, 0);
        if (b == MASTER) {
          clear_s(y);
        }
        continue;
      }
      clear_s(y);
    }
    for (int i = 0; i < CTL; i++) { /* (a ring of busses that grows stops here) */
      y->l[i] = clampi(y->l[i], -262143, 262143);
      y->r[i] = clampi(y->r[i], -262143, 262143);
    }
    for (int s = 0; s < SLOTS; s++) {
      fx_run(b, s, y);
    }
    strip(TRACKS + b, y, 0, d->mute ? 0 : d->level, d->pan);
    if (b == MASTER) {
      break;
    }
    if (d->out <= BUSES && d->out != b + 1) {
      int to = d->out ? d->out - 1 : MASTER;
      if (to > b) {
        feed(to, y, 4096);
      } else {
        feed_late(to, y, 4096);
      }
    }
    for (int to = 0; to < BUSES; to++) {
      if (to > b) {
        feed(to, y, send_gain(d->send[to]));
      } else if (to < b) {
        feed_late(to, y, send_gain(d->send[to]));
      }
    }
  }
  const stereo_t *m = &bus_in[MASTER];
  for (int i = 0; i < CTL; i++) {
    int32_t c = 0;
    if (click_left > 0) {
      click_ph += click_hi ? 195000000 : 146000000;
      c = sine((uint32_t)click_ph) * click_left / 5200;
      click_left--;
    }
    for (int k = 0; k < 2; k++) {
      int32_t v = clampi((k ? m->r[i] : m->l[i]) + c, -49151, 49151);
      int32_t y = v - (int32_t)((((((int64_t)v * v) >> 15) * v >> 15) * 4855) >> 15); /* soft clip */
      out[2 * i + k] += y;
    }
    scope[(scope_at + (uint32_t)i) & (SCOPE_LEN - 1)] = (int16_t)clampi((out[2 * i] + out[2 * i + 1]) / 2, -32767, 32767);
  }
  scope_at += CTL;
}

/* ---- too many voices for the time there is: the ones let go longest ago give way, then the oldest */
/* Voices make way for new ones before a block would come late, which clicks. What each track's voices take is measured
 * as they play; when notes started, the time it would all take is added up, and what there is no time for is faded out,
 * the released and the oldest first */
static uint16_t cost[TRACKS]; /* a voice, for CTL frames: us, Q4 */
static uint32_t rest;         /* all but the voices, for CTL frames: us, Q4: at its most of late */
static uint8_t had[TRACKS], stolen;
#define CTL_US16 (CTL * 22676u / 1000u * 16u) /* (how long they last, us, Q4) */
static uint32_t cost_of(int t) {              /* one not heard yet: a guess on the safe side */
  static uint8_t is[TRACKS];
  int m = song.track[t].machine;
  if (is[t] != m || !cost[t]) {
    is[t] = (uint8_t)m;
    cost[t] = m == M_SUPERSAW ? 1000 : m == M_DX7 ? 650
                                                  : 450; /* (580: 5 % of the time) */
  }
  return cost[t];
}
static void make_room(void) {
  uint8_t n[TRACKS] = {0};
  sampler_voices(n);
  dx7_voices(n);
  synths_voices(n);
  uint32_t all = 0, need = rest;
  for (int t = 0; t < TRACKS; t++) {
    all += n[t];
    need += n[t] ? n[t] * cost_of(t) : 0;
  }
  while (need > CTL_US16 * 88u / 100u && all > 2) {
    uint32_t a = sampler_victim(), b = dx7_victim(), c = synths_victim();
    if (!(a | b | c)) {
      break;
    }
    int t = a >= b && a >= c ? sampler_steal() : b >= c ? dx7_steal()
                                                        : synths_steal();
    uint32_t less = cost_of(t);
    need = need > less ? need - less : 0;
    n[t] -= n[t] > 0;
    all--;
    stolen += stolen < 255;
  }
  for (int t = 0; t < TRACKS; t++) {
    had[t] = n[t];
  }
  voices_now = (uint8_t)all;
}
static void measured(uint32_t us, uint32_t blocks) { /* after a block of that many times CTL */
  for (int t = 0; t < TRACKS; t++) {
    if (had[t]) {
      uint32_t c = took[t] * 16u / (blocks * had[t]);
      us -= took[t];
      c = c > 4000 ? 4000 : c;
      cost[t] = (uint16_t)(c > cost[t] ? (c + cost[t] + 1) / 2 : cost[t] - (cost[t] - c) / 16);
    }
    took[t] = 0;
  }
  us = us * 16u / blocks;
  rest = us > rest ? us : rest - (rest - us) / 128;
  make_room();
}
uint32_t app_stat(void) { /* (./fm1 flash --load) */
  uint32_t v = (uint32_t)stolen << 8 | voices_now;
  stolen = 0;
  return v;
}

static void carry_out(void) {
  while (q_tail != q_head) {
    uint8_t q = q_tail;
    int t = queue[q].a, kind = queue[q].kind, b = queue[q].b, c = queue[q].c;
    if (kind == EV_MIDI) {
      midi_send(queue[q].a, queue[q].b, queue[q].c);
    } else if (t < TRACKS) {
      if (kind == EV_ON) {
        note_on(t, b & 127, c);
      } else if (kind == EV_OFF) {
        note_off(t, b & 127);
      } else if (kind == EV_CC) {
        set_cc(t, b & 127, c & 127);
      } else if (kind == EV_BEND) {
        set_bend(t, (b | c << 7) - 8192);
      } else if (kind == EV_TOUCH && b > 127) {
        touch_now[t] = (uint8_t)(c & 127);
        cc_gen[t]++;
      } else if (kind == EV_RESET) {
        reset(t);
      }
    }
    q_tail = (q + 1) & (QLEN - 1);
  }
}

HOT void audio(int32_t *out, uint32_t frames) {
  static uint8_t up;
  static uint32_t avg, peak; /* Q8 % */
  uint32_t t0 = micros();
  if (!up) {
    up = 1;
    for (int t = 0; t < TRACKS; t++) {
      controllers_reset(t);
    }
  }
  carry_out();
  if (seek_to >= 0) {
    silence();
    base = pos = seek_to;
    play_tick = (uint32_t)pos;
    seek_to = -1;
  }
  const clock_event_t *ev;
  int nev = clock_events(&ev), e = 0;
  for (uint32_t i = 0; i + CTL <= frames; i += CTL) {
    for (; e < nev && ev[e].at < i + CTL; e++) {
      midi_frame(ev[e].at);
      if (ev[e].what == CLOCK_TICK) {
        if (playing) {
          clock_tick();
        }
      } else {
        transport(ev[e].what);
      }
    }
    midi_frame(i);
    if (playing) {
      advance();
      since += CTL;
    }
    if (fresh) {
      fresh = 0;
      make_room();
    }
    render(out + 2 * i);
  }
#if FOMA_USB_AUDIO
  const int32_t *in = audio_in(); /* a computer playing to the FM-1: added to the output as it comes (stereo) */
  for (uint32_t i = 0; in && i < 2 * frames; i++) {
    out[i] += in[i];
  }
#endif
  /* how long that took, of the time the block lasts (22.676 us a frame): smoothed, and the peak held a while */
  uint32_t load = (micros() - t0) * 100u * 256u / (frames * 22676u / 1000u + 1u);
  avg += (uint32_t)(((int32_t)load - (int32_t)avg) >> 4);
  peak = load > peak ? load : peak - (peak >> 9);
  cpu_load = (uint8_t)(avg >> 8 > 255 ? 255 : avg >> 8);
  cpu_peak = (uint8_t)(peak >> 8 > 255 ? 255 : peak >> 8);
  measured(micros() - t0, frames / CTL);
}
