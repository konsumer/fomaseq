/* fomaseq's timeline: clips of notes and automation, placed on the tracks. loop() edits, audio() plays (seq_tick).
 *
 * Every clip's events lie next to each other in song.event, in time order, and the clips in their numbers' order, so
 * adding one moves the rest along. song_lock is up while they move: audio() then leaves the timeline alone for a block
 * and catches up in the next. */
#include "song.h"

song_t song;
volatile uint8_t song_lock;

const uint8_t QUANT[QUANTS] = {1, 96, 48, 24, 12, 6, 32, 16, 8}; /* ticks */
const char *const QUANT_NAME[QUANTS] = {"OFF", "1/4", "1/8", "1/16", "1/32", "1/64", "1/8T", "1/16T", "1/32T"};

static void lock(void) {
  song_lock = 1;
  compiler_barrier();
}
static void unlock(void) {
  compiler_barrier();
  song_lock = 0;
}

static void zero(void *p, uint32_t n) {
  uint8_t *b = p;
  while (n--) {
    *b++ = 0;
  }
}

/* ---- events */
static void open_gap(int at, int n) { /* room for n events at index at (n < 0: close one) */
  event_t *e = song.event;
  if (n > 0) {
    for (int i = song.events - 1; i >= at; i--) {
      e[i + n] = e[i];
    }
  } else {
    for (int i = at; i < song.events + n; i++) {
      e[i] = e[i - n];
    }
  }
  song.events = (uint16_t)(song.events + n);
}

static void clips_after(int c, int n) { /* the clips after c moved by n events */
  for (int i = c + 1; i < CLIPS; i++) {
    song.clip[i].first = (uint16_t)(song.clip[i].first + n);
  }
}

static int clip_of(int i) {
  for (int c = 1; c < CLIPS; c++) {
    if (i >= song.clip[c].first && i < song.clip[c].first + song.clip[c].count) {
      return c;
    }
  }
  return 0;
}

static int add_locked(int c, const event_t *ev) {
  clip_t *k = &song.clip[c];
  if (song.events >= EVENTS) {
    return -1;
  }
  int i = k->first, end = k->first + k->count;
  while (i < end && song.event[i].at <= ev->at) {
    i++;
  }
  open_gap(i, 1);
  song.event[i] = *ev;
  k->count++;
  clips_after(c, 1);
  return i;
}

static void delete_locked(int i) {
  int c = clip_of(i);
  if (c) {
    open_gap(i, -1);
    song.clip[c].count--;
    clips_after(c, -1);
  }
}

int event_add(int c, int at, int note, int vel, int len) {
  if (c < 1 || c >= CLIPS || !song.clip[c].len) {
    return -1;
  }
  event_t ev = {(uint16_t)clampi(at, 0, song.clip[c].len * PPQ - 1), (uint8_t)note, (uint8_t)vel, (uint16_t)clampi(len, note < 128 ? 1 : 0, 65535)};
  lock();
  int i = event_find(c, ev.at, 1, note); /* the same again: it replaces it */
  if (i >= 0) {
    song.event[i] = ev;
  } else {
    i = add_locked(c, &ev);
  }
  unlock();
  return i;
}

void event_delete(int i) {
  lock();
  delete_locked(i);
  unlock();
}

int event_move(int i, int at) {
  int c = clip_of(i);
  if (!c) {
    return -1;
  }
  lock();
  event_t ev = song.event[i];
  delete_locked(i);
  ev.at = (uint16_t)clampi(at, 0, song.clip[c].len * PPQ - 1);
  i = add_locked(c, &ev);
  unlock();
  return i;
}

int event_find(int c, int at, int width, int note) {
  const clip_t *k = &song.clip[c];
  for (int i = k->first; i < k->first + k->count; i++) {
    const event_t *e = &song.event[i];
    if (e->at >= at + width) {
      break;
    }
    if (e->at >= at && (note < 0 ? e->note < 128 : e->note == note)) {
      return i;
    }
  }
  return -1;
}

/* ---- clips */
int clip_new(int beats) {
  for (int c = 1; c < CLIPS; c++) {
    if (!song.clip[c].len) {
      lock();
      song.clip[c].count = 0;
      song.clip[c].first = c > 1 ? (uint16_t)(song.clip[c - 1].first + song.clip[c - 1].count) : 0;
      song.clip[c].len = (uint16_t)clampi(beats, 1, 255);
      unlock();
      return c;
    }
  }
  return 0;
}

int clip_copy(int from) {
  int n = song.clip[from].count;
  if (song.events + n > EVENTS) {
    return 0;
  }
  int c = clip_new(song.clip[from].len);
  if (c) {
    lock();
    int at = song.clip[c].first;
    open_gap(at, n);
    clips_after(c, n);
    song.clip[c].count = (uint16_t)n;
    for (int i = 0; i < n; i++) {
      song.event[at + i] = song.event[song.clip[from].first + i];
    }
    unlock();
  }
  return c;
}

void clip_clear(int c) {
  int n = song.clip[c].count;
  lock();
  if (n) {
    open_gap(song.clip[c].first, -n);
    song.clip[c].count = 0;
    clips_after(c, -n);
  }
  unlock();
}

void clip_length(int c, int beats) { /* (events past a shorter end stay, unheard, until it's longer again) */
  if (c > 0 && c < CLIPS) {
    song.clip[c].len = (uint16_t)clampi(beats, 1, 255);
  }
}

void clip_free_unused(void) { /* clips no place plays, with nothing in them */
  for (int c = 1; c < CLIPS; c++) {
    int used = 0;
    for (int i = 0; i < song.places && !used; i++) {
      used = song.place[i].clip == c;
    }
    if (!used && song.clip[c].len && !song.clip[c].count) {
      song.clip[c].len = 0;
    }
  }
}

/* ---- places. No two on a track overlap */
int place_at(int t, int beat) {
  for (int i = 0; i < song.places; i++) {
    const place_t *p = &song.place[i];
    if (p->track == t && beat >= p->at && beat < p->at + p->len) {
      return i;
    }
  }
  return -1;
}

void place_delete(int i) {
  if (i < 0 || i >= song.places) {
    return;
  }
  lock();
  for (; i < song.places - 1; i++) {
    song.place[i] = song.place[i + 1];
  }
  song.places--;
  unlock();
}

int place_add(int t, int beat, int len, int clip) { /* shortened to the next one on the track; -1 when there's no room */
  if (song.places >= PLACES || place_at(t, beat) >= 0 || beat < 0 || beat > 60000) {
    return -1;
  }
  for (int i = 0; i < song.places; i++) {
    const place_t *p = &song.place[i];
    if (p->track == t && p->at > beat && p->at < beat + len) {
      len = p->at - beat;
    }
  }
  place_t n = {(uint16_t)beat, (uint16_t)len, (uint8_t)clip, (uint8_t)t, 0, 0};
  lock();
  song.place[song.places] = n;
  compiler_barrier();
  song.places++;
  unlock();
  return song.places - 1;
}

uint32_t song_end(void) {
  uint32_t end = 0;
  for (int i = 0; i < song.places; i++) {
    uint32_t e = song.place[i].at + song.place[i].len;
    end = e > end ? e : end;
  }
  return end;
}

/* ---- playing: tick by tick. Swing moves every second 16th late: a played tick takes the clip's ticks that swing puts
 * on it */
static uint32_t unswing(uint32_t y) {
  uint32_t pair = y / 48 * 48, r = y - pair, s = 24 + song.swing * 12u / 100u; /* the first 16th of the pair: 24 .. 36 ticks */
  if (s == 24) {
    return y;
  }
  return pair + (r < s ? (r * 24 + s - 1) / s : 24 + ((r - s) * 24 + (48 - s) - 1) / (48 - s));
}

static struct {
  uint8_t track, note, left;
} skip[8];
void seq_skip(int t, int note) {
  for (int i = 0; i < 8; i++) {
    if (!skip[i].left) {
      skip[i].track = (uint8_t)t, skip[i].note = (uint8_t)note;
      compiler_barrier();
      skip[i].left = 60;
      return;
    }
  }
}
static int skipped(int t, int note) {
  for (int i = 0; i < 8; i++) {
    if (skip[i].left && skip[i].track == t && skip[i].note == note) {
      skip[i].left = 0;
      return 1;
    }
  }
  return 0;
}

static void play_range(const place_t *p, uint32_t from, uint32_t to, uint32_t left) {
  const clip_t *k = &song.clip[p->clip];
  int lo = k->first, hi = k->first + k->count;
  while (lo < hi) { /* the first at or after from */
    int m = (lo + hi) / 2;
    if (song.event[m].at < from) {
      lo = m + 1;
    } else {
      hi = m;
    }
  }
  for (hi = k->first + k->count; lo < hi && song.event[lo].at < to; lo++) {
    const event_t *e = &song.event[lo];
    if (e->note >= 128) {
      engine_auto(p->track, e->note - 128, e->vel, e->len);
    } else if (!skipped(p->track, e->note)) {
      int n = IS_DRUMS(song.track[p->track].machine) ? e->note : e->note + p->semi;
      if (n >= 0 && n < 128) {
        engine_note(p->track, n, e->vel, e->len < left ? e->len : left);
      }
    }
  }
}

void seq_tick(uint32_t tick) {
  uint32_t beat = tick / PPQ;
  for (int i = 0; i < 8; i++) {
    skip[i].left -= skip[i].left != 0;
  }
  for (int i = 0; i < song.places; i++) {
    const place_t *p = &song.place[i];
    if (beat < p->at || beat >= (uint32_t)p->at + p->len || !song.clip[p->clip].len || (song.mute >> p->track & 1) ||
        (song.solo && !(song.solo >> p->track & 1))) {
      continue;
    }
    uint32_t in = tick - p->at * PPQ, len = song.clip[p->clip].len * PPQ;
    uint32_t at = (in + p->offset * PPQ) % len;
    play_range(p, unswing(at), unswing(at + 1), p->len * PPQ - in);
  }
}

/* ---- songs */
static void track_init(int t, int machine) {
  track_t *d = &song.track[t];
  zero(d, sizeof *d);
  d->level = 90;
  d->pan = 64;
  d->bend = 0;
  d->sus = 127;
  d->rxch = (uint8_t)(t + 1);
  d->mch = (uint8_t)t;
  d->ccn[0] = 74, d->ccn[1] = 71, d->ccn[2] = 1, d->ccn[3] = 10;
  d->cc[0] = d->cc[3] = 64;
  param_set(t, P_MACHINE, machine);
}

static void bus_init(int b, int slot, int type) {
  song.bus[b].type[slot] = (uint8_t)type;
  for (int k = 0; k < 4; k++) {
    song.bus[b].p[slot][k] = FX_DEFAULT[type][k];
  }
}

void song_new(void) {
  static const uint8_t KINDS[TRACKS] = {M_909, M_ANALOG, M_DX7, M_SAMPLER, M_SUPERSAW, M_STRING, M_808, M_SAMPLER, M_DX7, M_PHASE, M_WHEEL, M_MIDI};
  uint8_t theme = song.theme, lights = song.lights, cart = song.cart_on;
  lock();
  zero(&song, sizeof song - sizeof song.cartridge); /* (the DX7 bank stays) */
  song.cart_on = cart;
  song.version = SONG_VERSION;
  song.theme = theme, song.lights = lights;
  song.bpm10 = 1200;
  song.beats = 4;
  song.quant = 3;
  song.click = 1;
  song.loop_len = 16;
  song.selch = 16;
  for (int b = 0; b <= BUSES; b++) {
    song.bus[b].level = 100;
    song.bus[b].pan = 64;
  }
  bus_init(0, 0, FX_DELAY);
  bus_init(1, 0, FX_REVERB);
  bus_init(2, 0, FX_CHORUS);
  bus_init(3, 0, FX_COMP);
  bus_init(3, 1, FX_DRIVE);
  bus_init(MASTER, 1, FX_COMP);
  for (int t = 0; t < TRACKS; t++) {
    track_init(t, KINDS[t]);
  }
  unlock();
}

/* a short piece to hear it with: drums, bass, electric piano, pad and lead over eight bars, through the busses */
void song_demo(void) {
  static const uint8_t ROOT[4] = {33, 29, 36, 31}; /* A F C G */
  static const uint8_t CHORD[4][4] = {{57, 60, 64, 67}, {57, 60, 65, 69}, {55, 60, 64, 67}, {55, 59, 62, 69}};
  static const uint8_t TUNE[14][3] = {{0, 76, 6}, {6, 74, 6}, {12, 72, 8}, {22, 69, 6}, {32, 72, 6}, {38, 74, 6}, {44, 76, 12}, {60, 79, 4}, {64, 76, 14}, {80, 74, 6}, {86, 72, 6}, {96, 74, 16}, {116, 71, 6}, {122, 72, 6}};
  song_new();
  song.bpm10 = 1100;
  song.swing = 12;
  int beat = clip_new(4), fill = clip_new(4), bass = clip_new(16), keys = clip_new(16), pad = clip_new(16), lead = clip_new(32), sweep = clip_new(16);
  for (int s = 0; s < 16; s++) {
    if (s % 4 == 0) {
      event_add(beat, s * 24, 36, 115, 12);
    }
    if (s % 8 == 4) {
      event_add(beat, s * 24, 38, 105, 12);
      event_add(fill, s * 24, 38, 105, 12);
    }
    event_add(beat, s * 24, s % 4 == 2 ? 46 : 42, s % 2 ? 60 : 90, 12);
    if (s % 4 == 0 || s >= 13) {
      event_add(fill, s * 24, s >= 13 ? 38 : 36, 80 + s * 2, 12);
    }
  }
  for (int b = 0; b < 4; b++) {
    for (int s = 0; s < 16; s++) {
      if (s % 4 != 0) {
        event_add(bass, (b * 16 + s) * 24, ROOT[b] + (s % 4 == 3 ? 12 : 0), s % 4 == 2 ? 110 : 85, 18);
      }
    }
    for (int n = 0; n < 4; n++) {
      event_add(keys, b * 384, CHORD[b][n], 90, 130);
      event_add(keys, b * 384 + 144, CHORD[b][n], 70, 60);
      event_add(keys, b * 384 + 264, CHORD[b][n], 80, 90);
      event_add(pad, b * 384, CHORD[b][n] + (n ? 0 : 12), 70, 380);
    }
  }
  for (int i = 0; i < 14; i++) {
    event_add(lead, TUNE[i][0] * 24, TUNE[i][1], 95, TUNE[i][2] * 24 - 4);
  }
  event_add(sweep, 0, 128 + P_E0 + 4, 30, 0); /* the bass's cutoff opens over four bars */
  event_add(sweep, 1, 128 + P_E0 + 4, 80, 15 * PPQ);
  for (int i = 0; i < song.clip[bass].count; i++) {
    event_t e = song.event[song.clip[bass].first + i];
    event_add(sweep, e.at, e.note, e.vel, e.len);
  }
  place_add(0, 0, 12, beat);
  place_add(0, 12, 4, fill);
  place_add(0, 16, 12, beat);
  place_add(0, 28, 4, fill);
  place_add(1, 0, 16, sweep);
  place_add(1, 16, 16, bass);
  place_add(2, 0, 32, keys);
  place_add(4, 16, 16, pad);
  place_add(5, 0, 32, lead);
  synth_load(1, 4); /* ACID */
  synth_load(5, 0);
  static const uint8_t MIX[6][6] = {{100, 64, 0, 6, 0, 0}, {78, 64, 0, 0, 0, 0}, {74, 54, 20, 40, 50, 0}, {90, 64, 0, 0, 0, 0}, {52, 72, 0, 60, 40, 0}, {84, 74, 60, 45, 0, 0}};
  for (int t = 0; t < 6; t++) {
    song.track[t].level = MIX[t][0], song.track[t].pan = MIX[t][1];
    for (int b = 0; b < BUSES; b++) {
      song.track[t].send[b] = MIX[t][2 + b];
    }
  }
  song.bus[0].send[1] = 30; /* the echoes into the reverb */
  song.loop = 1;
  song.loop_len = 32;
}

int song_check(void) {
  int at = 0;
  if (song.version != SONG_VERSION || song.events > EVENTS || song.places > PLACES) {
    return 0;
  }
  for (int c = 1; c < CLIPS; c++) {
    clip_t *k = &song.clip[c];
    if (k->count && (k->first != at || !k->len)) {
      return 0;
    }
    if (!k->count) {
      k->first = (uint16_t)at;
    }
    at += k->count;
    if (at > song.events || k->len > 255) {
      return 0;
    }
    for (int i = 1; i < k->count; i++) {
      if (song.event[k->first + i].at < song.event[k->first + i - 1].at) {
        return 0;
      }
    }
  }
  if (at != song.events) {
    return 0;
  }
  for (int i = 0; i < song.places; i++) {
    if (song.place[i].track >= TRACKS || song.place[i].clip >= CLIPS || !song.place[i].clip || !song.place[i].len) {
      return 0;
    }
  }
  song.clip[0] = (clip_t){0, 0, 0, 0};
  song.bpm10 = (uint16_t)clampi(song.bpm10, 200, 3000);
  song.beats = (uint8_t)clampi(song.beats, 1, 16);
  song.swing = (uint16_t)clampi(song.swing, 0, 100);
  song.quant = (uint8_t)clampi(song.quant, 0, QUANTS - 1);
  song.loop_len = (uint16_t)clampi(song.loop_len, 1, 9999);
  song.lights = (uint8_t)clampi(song.lights, 0, 2);
  song.cart_on = song.cart_on != 0;
  song.selch = (uint8_t)clampi(song.selch, 0, 16);
  for (int t = 0; t < TRACKS; t++) {
    track_t *d = &song.track[t];
    d->machine = (uint8_t)clampi(d->machine, 0, MACHINES - 1);
    d->out = (uint8_t)clampi(d->out, 0, BUSES);
    d->mch &= 15;
    d->rxch = (uint8_t)clampi(d->rxch, 0, 16);
    d->bend = (uint8_t)clampi(d->bend, 0, 48);
    if (d->machine == M_DX7) {
      dx7_valid(d->data);
    }
    for (int id = 0; id < P_TRACK_AUTO; id++) { /* every value into its range */
      param_set(t, id, param_get(t, id));
    }
  }
  for (int b = 0; b <= BUSES; b++) {
    for (int s = 0; s < SLOTS; s++) {
      song.bus[b].type[s] = (uint8_t)clampi(song.bus[b].type[s], 0, FXS - 1);
      for (int k = 0; k < 4; k++) {
        song.bus[b].p[s][k] &= 127;
      }
    }
    song.bus[b].level &= 127;
    song.bus[b].pan &= 127;
    if (song.bus[b].out > BUSES && song.bus[b].out != 0xFF) {
      song.bus[b].out = 0;
    }
  }
  return 1;
}
