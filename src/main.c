/* fomaseq: a sequencer, sampler and synthesizer. 12 tracks, each with its own machine: a sampler that plays SFZ
 * instruments, a DX7, ten more synth engines, four modeled drum machines or MIDI out. Clips of notes and automation are
 * placed on a timeline; four effects busses with routing, and a master.
 *
 * This file is the user interface. Every page has the same three parts: a header (page, track, position, tempo), the
 * body, and a knob bar that shows what KNOB1-4 do there, always in the same four colors.
 *
 *   SEQ        TIMELINE  the song: clips on tracks. SEQ again: CLIP, the notes of the clip under the cursor
 *   EDIT       SOUND     the track's machine, its sound and how it is mixed
 *   HOME       SCOPE     then MIX, then MIDI IN
 *   FX         BUSSES    their effects and where they go (SELECT picks the bus)
 *   GLO        SONG      tempo, look, MIDI, a new song
 *   SEL        the next page of knobs
 *   SELECT     picks the track       PRESETS    picks its sound       ALGORITHM  the tempo (a DX7's: its algorithm)
 *   LFO        TIMELINE: again after it (one more place of the clip)   CLIP: twice as long, its notes doubled
 *   ARP        TIMELINE: a copy of the clip of its own   CLIP: its notes to the grid   SOUND: the DX7's next operator
 *   ENV        TIMELINE: takes the place away    CLIP: the note       (elsewhere) all sound off
 *   PLAY REC SAVE OCT- OCT+
 *
 * The keys always play the track (MIX: they mute and solo). With REC on they record into the clip, playing or (on CLIP)
 * step by step; knobs turned while it plays and records become automation. */
#include "song.h"
#include "themes.h"

#define HEAD_H 24
#define BODY_Y 26
#define BODY_H 156
#define KNOB_Y 184

enum { PG_TIME,
       PG_CLIP,
       PG_SOUND,
       PG_FX,
       PG_SONG,
       PG_SCOPE,
       PG_MIX,
       PG_MIDI,
       PAGES };
static const char *const PAGE_NAME[PAGES] = {"TIME", "CLIP", "SOUND", "BUS", "SONG", "SCOPE", "MIX", "MIDI"};
#if FOMA_SMK37 /* its labels: PATCH opens the sound, PARA the mix */
#define B_SOUND BTN_PATCH
#define B_MIX BTN_PARA
#else
#define B_SOUND BTN_EDIT
#define B_MIX BTN_HOME
#endif
static const uint8_t PAGE_BTN[PAGES] = {BTN_SEQ, BTN_SEQ, B_SOUND, BTN_FX, BTN_GLO, B_MIX, B_MIX, B_MIX};

static int page = PG_SCOPE, sub, track, bus, dx_op, octave = -1; /* dx_op: 0..5, operator 1..6 */
static const theme_t *th;
static int beat;                   /* TIMELINE: the cursor, a beat */
static int zoom = 1;               /* a beat's pixels: ZOOM[] */
static int clip, step, pitch = 60; /* CLIP: which, the cursor's tick, its note */
static int roll = 1;               /* the beats it shows: ROLL[] */
static int note_len = 24, note_vel = 100;
static int lane = P_E0; /* the parameter AUTOMATION edits */
static int dirty, save_pending;
static uint32_t stopped_at, ask_until;
static const uint8_t ZOOM[5] = {1, 2, 4, 8, 16}, ROLL[4] = {2, 4, 8, 16};

static uint16_t tcol(int t) { return th->track[t % 9]; }

/* ---- the knobs: a parameter of song.h, or one of the screen's own */
enum { K_NONE = 2000,
       K_POS,
       K_CLIP,
       K_LEN,
       K_ZOOM,
       K_TRANS,
       K_OFFSET,
       K_CPOS,
       K_NOTE,
       K_NLEN,
       K_VEL,
       K_SIZE,
       K_ROLL,
       K_MOVE, /* every note of the clip up or down */
       K_LANE,
       K_VALUE,
       K_RAMP };
static int knobs[4];

typedef struct {
  const char *name;
  int16_t k[4];
} tab_t;
static const tab_t T_TIME[] = {{"PLACE", {K_POS, K_CLIP, K_LEN, K_ZOOM}}, {"SHIFT", {K_POS, K_TRANS, K_OFFSET, K_ZOOM}}, {"LOOP", {P_LOOP, P_LOOP_AT, P_LOOP_LEN, P_BEATS}}};
static const tab_t T_CLIP[] = {{"NOTES", {K_CPOS, K_NOTE, K_NLEN, K_VEL}}, {"CLIP", {P_QUANT, K_SIZE, K_ROLL, K_MOVE}}, {"AUTO", {K_CPOS, K_LANE, K_VALUE, K_RAMP}}};
static const tab_t T_SONG[] = {{"SONG", {P_TEMPO, P_SWING, P_BEATS, P_CLICK}}, {"MIDI", {P_MIDIIN, P_SYNC, P_CLOCK, P_SELCH}}, {"LOOK", {P_THEME, P_LIGHTS, P_QUANT, K_NONE}}};
static const tab_t T_TRACK[] = {{"MIX", {P_LEVEL, P_PAN, P_OUT, P_MONO}}, {"SENDS", {P_SEND1, P_SEND2, P_SEND3, P_SEND4}}, {"PITCH", {P_SEMI, P_CENTS, P_GLIDE, P_BENDR}}, {"MIDI", {P_RXCH, P_MUTE, P_SOLO, K_NONE}}};
static const tab_t T_FIRST = {"SOUND", {P_MACHINE, P_PROG, P_LEVEL, P_PAN}};
static const tab_t T_E1 = {"MACHINE", {P_E0, P_E0 + 1, P_E0 + 2, P_E0 + 3}}, T_E2 = {"MORE", {P_E0 + 4, P_E0 + 5, P_E0 + 6, P_E0 + 7}};
static const tab_t T_ENV = {"ENVELOPE", {P_ATK, P_DEC, P_SUS, P_REL}}, T_FLT = {"FILTER", {P_FENV, P_FTYPE, P_SEND1, P_SEND2}};
static const tab_t T_OUT[] = {{"OUT", {P_MCH, P_PROG, K_NONE, K_NONE}}, {"CONTROL", {P_CC1, P_CC2, P_CC3, P_CC4}}, {"NUMBERS", {P_CCN1, P_CCN2, P_CCN3, P_CCN4}}};
#define DX(n) (P_DX + (n))
#define OP(n) (P_DX + (n)) /* + 21 * the operator */
static const tab_t T_DX[] = {{"OPERATOR", {OP(16), OP(18), OP(19), OP(20)}}, {"OP RATES", {OP(0), OP(1), OP(2), OP(3)}}, {"OP LEVELS", {OP(4), OP(5), OP(6), OP(7)}}, {"OP SCALE", {OP(8), OP(9), OP(10), OP(13)}}, {"OP CURVE", {OP(11), OP(12), OP(15), OP(14)}}, {"OP MODE", {OP(17), OP(16), OP(18), OP(19)}}, {"VOICE", {DX(134), DX(135), DX(136), DX(144)}}, {"LFO", {DX(137), DX(138), DX(142), DX(141)}}, {"LFO DEPTH", {DX(139), DX(140), DX(143), K_NONE}}, {"PITCH RATE", {DX(126), DX(127), DX(128), DX(129)}}, {"PITCH LEVEL", {DX(130), DX(131), DX(132), DX(133)}}};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define DX_OPS 6 /* the first of T_DX are an operator's */

/* page's tab i, or 0 */
static const tab_t *tab(int i) {
  static tab_t made;
  int m = song.track[track].machine;
  switch (page) {
    case PG_TIME:
      return i < N(T_TIME) ? &T_TIME[i] : 0;
    case PG_CLIP:
      return i < N(T_CLIP) ? &T_CLIP[i] : 0;
    case PG_SONG:
      return i < N(T_SONG) ? &T_SONG[i] : 0;
    case PG_FX: {
      static const char *const NAME[5] = {"EFFECT 1", "EFFECT 2", "ROUTE", "TO BUSSES", "LEVEL"};
      if (i > 4 || (i == 3 && bus == MASTER)) {
        if (i > 4) {
          return 0;
        }
        i = 4;
      } else if (bus == MASTER && i > 3) {
        return 0;
      }
      made.name = NAME[i];
      for (int k = 0; k < 4; k++) {
        made.k[k] = (int16_t)(i < 2 ? P_BUS + bus * P_BUS_N + i * 4 + k : i == 3 ? P_BUS_SEND + bus * BUSES + k
                                                                                 : K_NONE);
      }
      if (i == 2) {
        made.k[0] = (int16_t)(P_BUS_TYPE + bus * SLOTS), made.k[1] = (int16_t)(P_BUS_TYPE + bus * SLOTS + 1);
        made.k[2] = (int16_t)(bus == MASTER ? K_NONE : P_BUS_OUT + bus);
        made.k[3] = (int16_t)(P_BUS + bus * P_BUS_N + 8);
      } else if (i == 4) {
        made.k[0] = (int16_t)(P_BUS + bus * P_BUS_N + 8), made.k[1] = (int16_t)(P_BUS + bus * P_BUS_N + 9);
        made.k[2] = (int16_t)(P_BUS_MUTE + bus);
      }
      return &made;
    }
    case PG_SOUND: {
      if (!i--) {
        return &T_FIRST;
      }
      if (m == M_MIDI) {
        if (i < N(T_OUT)) {
          return &T_OUT[i];
        }
        i -= N(T_OUT);
      } else {
        if (!i--) {
          return &T_E1;
        }
        if (!IS_DRUMS(m) && !i--) {
          return &T_E2;
        }
        if (IS_ENGINE(m)) {
          if (i < 2) {
            return i ? &T_FLT : &T_ENV;
          }
          i -= 2;
        }
      }
      if (i < N(T_TRACK)) {
        return &T_TRACK[i];
      }
      i -= N(T_TRACK);
      if (m == M_DX7 && i < N(T_DX)) {
        made = T_DX[i];
        for (int k = 0; i < DX_OPS && k < 4; k++) {
          made.k[k] = (int16_t)(made.k[k] + 21 * (5 - dx_op)); /* (the voice has operator 6 first) */
        }
        return &made;
      }
      return 0;
    }
    default:
      return i ? 0 : &T_TRACK[0];
  }
}
static int tabs(void) {
  int n = 0;
  while (tab(n)) {
    n++;
  }
  return n;
}
static void pick_knobs(void) {
  if (!tab(sub)) {
    sub = 0;
  }
  const tab_t *t = tab(sub);
  for (int k = 0; k < 4; k++) {
    knobs[k] = t->k[k];
  }
}

/* ---- little texts */
static char *put(char *o, const char *s) {
  while (*s) {
    *o++ = *s++;
  }
  *o = 0;
  return o;
}
static char *put_int(char *o, int v) {
  format_int(o, v);
  while (*o) {
    o++;
  }
  return o;
}
static char *put_note(char *o, int n) {
  static const char *const NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return put_int(put(o, NOTE[n % 12]), n / 12 - 1);
}
static char *put_pos(char *o, int tick) { /* bar.beat.16th */
  int b = tick / PPQ;
  o = put(put_int(o, b / song.beats + 1), ".");
  o = put(put_int(o, b % song.beats + 1), ".");
  return put_int(o, tick % PPQ / 24 + 1);
}
static int len(const char *s) {
  int n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}
static void text_center(int x, int w, int y, const char *s, uint16_t c, int font) { text(x + (w - text_width(s, font)) / 2, y, s, c, font); }
static void text_fit(int x, int w, int y, const char *s, uint16_t c) { /* cut to the room there is */
  char o[32];
  int n = 0;
  for (; s[n] && n < 31; n++) {
    o[n] = s[n];
  }
  o[n] = 0;
  while (n && text_width(o, FONT_SMALL) > w) {
    o[--n] = 0;
  }
  text(x, y, o, c, FONT_SMALL);
}

/* ---- the header */
static char toast_msg[24];
static uint32_t toast_until;

static void draw_transport(void) {
  char s[24];
  uint16_t c = recording ? RGB(255, 60, 60) : th->text;
  rect(140, 0, 100, HEAD_H, th->panel);
  put_pos(s, page == PG_TIME && !playing ? beat * PPQ : (int)play_tick);
  text(142, 4, s, th->dim, FONT_SMALL);
  uint32_t bpm = song_bpm10();
  if (song.sync && !clock_bpm()) {
    put(s, "--");
  } else {
    format_int(s, (int32_t)(bpm + 5) / 10);
  }
  text(222 - text_width(s, FONT_SMALL), 4, s, song.sync ? th->accent : th->text, FONT_SMALL);
  if (playing) {
    for (int i = 0; i < 6; i++) {
      rect(227 + i, 6 + i, 1, 13 - 2 * i, c);
    }
  } else {
    rect(227, 7, 10, 10, recording ? c : th->dim);
  }
}
static void draw_chip(void) {
  int x = text_width(PAGE_NAME[page], FONT_SMALL) + 16;
  char s[32];
  rect(x, 0, (toast_until ? 240 : 140) - x, HEAD_H, th->panel);
  if (toast_until) {
    text_fit(x + 2, 238 - x, 4, toast_msg, th->accent);
    return;
  }
  if (page == PG_FX) {
    if (bus == MASTER) {
      put(s, "MASTER");
    } else {
      put_int(put(s, "BUS "), bus + 1);
    }
  } else {
    char *o = put(put_int(s, track + 1), " ");
    param_text(track, P_MACHINE, song.track[track].machine, o);
  }
  int w = text_width(s, FONT_SMALL) + 8;
  w = w > 138 - x ? 138 - x : w;
  rect(x, 3, w, 18, page == PG_FX ? th->accent : tcol(track));
  text_fit(x + 4, w - 4, 4, s, th->bg);
}
static void draw_header(void) {
  int w = text_width(PAGE_NAME[page], FONT_SMALL) + 12;
  rect(0, 0, w, HEAD_H, th->accent);
  text(6, 4, PAGE_NAME[page], th->bg, FONT_SMALL);
  rect(w, 0, 4, HEAD_H, th->panel);
  draw_chip();
  if (!toast_until) {
    draw_transport();
  }
}
static void toast(const char *s) {
  int i = 0;
  for (; s[i] && i < 23; i++) {
    toast_msg[i] = s[i];
  }
  toast_msg[i] = 0;
  toast_until = (millis() + 1300) | 1;
  draw_chip();
}

/* ---- the screen's own knobs */
static int here(void) { return place_at(track, beat); } /* the place under the cursor */
static int grid(void) { return song.quant ? QUANT[song.quant] : 6; }
static int cell(void) { /* the note under CLIP's cursor: it starts in the grid's step */
  return clip ? event_find(clip, step, grid(), pitch) : -1;
}
static int lane_cell(void) { return clip ? event_find(clip, step, grid(), 128 + lane) : -1; }

static void own_range(int id, int *lo, int *hi) {
  *lo = 0, *hi = 127;
  switch (id) {
    case K_CLIP:
      *hi = CLIPS;
      break;
    case K_POS:
      *hi = 60000;
      break;
    case K_LEN:
    case K_SIZE:
      *lo = 1, *hi = id == K_LEN ? 999 : 255;
      break;
    case K_ZOOM:
      *hi = 4;
      break;
    case K_ROLL:
      *hi = 3;
      break;
    case K_TRANS:
      *lo = -36, *hi = 36;
      break;
    case K_OFFSET:
      *hi = here() >= 0 ? song.clip[song.place[here()].clip].len - 1 : 0;
      break;
    case K_CPOS:
      *hi = clip ? song.clip[clip].len * PPQ - 1 : 0;
      break;
    case K_NLEN:
      *lo = 1, *hi = 96 * 64;
      break;
    case K_VEL:
      *lo = 1;
      break;
    case K_RAMP:
      *hi = 96 * 64;
      break;
    case K_LANE:
      *hi = AUTOS - 1;
      break;
    default:
      break;
  }
}
static int own_get(int id) {
  int p = here(), e = -1;
  if (id == K_NLEN || id == K_VEL) {
    e = cell();
  } else if (id == K_VALUE || id == K_RAMP) {
    e = lane_cell();
  }
  switch (id) {
    case K_POS:
      return beat;
    case K_CLIP:
      return p >= 0 ? song.place[p].clip : 0;
    case K_LEN:
      return p >= 0 ? song.place[p].len : 0;
    case K_ZOOM:
      return zoom;
    case K_TRANS:
      return p >= 0 ? song.place[p].semi : 0;
    case K_OFFSET:
      return p >= 0 ? song.place[p].offset : 0;
    case K_CPOS:
      return step;
    case K_NOTE:
      return pitch;
    case K_NLEN:
      return e >= 0 ? song.event[e].len : note_len;
    case K_VEL:
      return e >= 0 ? song.event[e].vel : note_vel;
    case K_SIZE:
      return clip ? song.clip[clip].len : 0;
    case K_ROLL:
      return roll;
    case K_LANE:
      return lane;
    case K_VALUE:
      return e >= 0 ? song.event[e].vel : -1;
    case K_RAMP:
      return e >= 0 ? song.event[e].len : 0;
    default:
      return 0;
  }
}
static const char *const OWN_NAME[] = {"", "POS", "CLIP", "LEN", "ZOOM", "TRNS", "OFFS", "POS", "NOTE", "LEN", "VEL", "SIZE", "VIEW", "MOVE", "WHAT", "VALU", "RAMP"};

static int lane_ok(int id) { /* what automation makes sense on this track */
  int m = song.track[track].machine;
  if (id < P_TRACK_AUTO) {
    return id <= P_E7 ? m != M_MIDI && param_name(track, id)[0] != '-' : id <= P_FTYPE ? IS_ENGINE(m)
                                                                     : id >= P_CC1     ? m == M_MIDI
                                                                                       : 1;
  }
  return id <= P_BRIGHT || (id >= P_BUS && id <= P_TEMPO && param_name(track, id)[0] != '-');
}
static void lane_name(int id, char *o) { /* "2:TIME" is bus 2's */
  if (id >= P_BUS && id < P_TEMPO) {
    int b = (id - P_BUS) / P_BUS_N;
    *o++ = b == MASTER ? 'M' : (char)('1' + b);
    *o++ = ':';
  }
  put(o, param_name(track, id));
}

static void own_text(int id, char *s) {
  int v = own_get(id), p = here();
  switch (id) {
    case K_POS:
    case K_CPOS:
      put_pos(s, id == K_POS ? v * PPQ : v);
      break;
    case K_CLIP:
    case K_LEN:
      if (p < 0) {
        put(s, "-");
      } else {
        format_int(s, v);
      }
      break;
    case K_ZOOM:
      format_int(s, ZOOM[v]);
      break;
    case K_ROLL:
      put_int(s, ROLL[v]);
      break;
    case K_NOTE:
      if (IS_DRUMS(song.track[track].machine) && drum_name(v)) {
        put(s, drum_name(v));
      } else {
        put_note(s, v);
      }
      break;
    case K_NLEN:
    case K_RAMP: /* in 16ths */
      put_int(s, v / 24);
      if (v % 24) {
        char *o = put(s + len(s), ".");
        put_int(o, v % 24 * 10 / 24);
      }
      break;
    case K_TRANS:
      format_int(s, v);
      break;
    case K_MOVE:
      put(s, "-+");
      break;
    case K_LANE:
      lane_name(v, s);
      break;
    case K_VALUE:
      if (v < 0) {
        put(s, "-");
      } else {
        param_text(track, lane, param_scaled(track, lane, v), s);
      }
      break;
    default:
      format_int(s, v);
      break;
  }
}

/* ---- the knob bar */
static void draw_knob(int k) {
  int id = knobs[k], x = k * 60, v, lo, hi;
  uint16_t c = th->knob[k];
  char s[24];
  rect(x, KNOB_Y, 59, 56, th->panel);
  if (id == K_NONE) {
    return;
  }
  const char *name;
  if (id > K_NONE) {
    name = OWN_NAME[id - K_NONE];
    v = own_get(id);
    own_range(id, &lo, &hi);
    own_text(id, s);
  } else {
    name = param_name(track, id);
    v = param_get(track, id);
    param_range(track, id, &lo, &hi);
    param_text(track, id, v, s);
  }
  rect(x, KNOB_Y, 59, 2, c);
  text_center(x, 59, KNOB_Y + 4, name, c, FONT_SMALL);
  if (id == P_THEME) {
    put(s, th->name);
  }
  if (len(s) <= 3) {
    text_center(x, 59, KNOB_Y + 18, s, th->text, FONT_BIG);
  } else if (text_width(s, FONT_SMALL) <= 58) {
    text_center(x, 59, KNOB_Y + 26, s, th->text, FONT_SMALL);
  } else {
    text_fit(x + 1, 58, KNOB_Y + 26, s, th->text);
  }
  int fill = v <= lo ? 0 : hi > lo ? (int)((int64_t)(v - lo) * 51 >> 0) / (hi - lo)
                                   : 51;
  fill = fill > 51 ? 51 : fill;
  rect(x + 4, KNOB_Y + 50, fill, 3, c);
  rect(x + 4 + fill, KNOB_Y + 50, 51 - fill, 3, th->off);
}
static void draw_knobs(void) {
  pick_knobs();
  for (int k = 0; k < 4; k++) {
    draw_knob(k);
  }
}
static void draw_tab(int y) { /* which page of knobs: its name, and how many there are */
  char s[24];
  int n = tabs();
  const tab_t *t = tab(sub);
  rect(0, y, 240, 16, th->bg);
  char *o = put(s, t->name);
  if (page == PG_SOUND && t->k[0] >= P_DX && t->k[0] < P_DX + 126) {
    put_int(put(o, " "), dx_op + 1);
  }
  text(4, y, s, th->accent, FONT_SMALL);
  int w = n > 12 ? 6 : 10;
  for (int i = 0; i < n; i++) {
    rect(236 - (n - i) * w, y + 6, w - 2, 4, i == sub ? th->accent : th->off);
  }
}

/* ---- TIMELINE: a ruler, then a row a track */
#define RULER_Y BODY_Y
#define RULER_H 12
#define ROWS_Y (RULER_Y + RULER_H)
#define ROW_H 12
#define LABEL_W 34
#define TIME_W (240 - LABEL_W)
static int view; /* the first beat on the screen */

static void time_view(void) { /* keeps the cursor on it */
  int fit = TIME_W / ZOOM[zoom], bar = song.beats;
  if (beat < view) {
    view = beat / bar * bar;
  } else if (beat >= view + fit) {
    view = (beat - fit / 2) / bar * bar;
  }
}
static void draw_ruler(void) {
  int z = ZOOM[zoom], fit = TIME_W / z, at = (int)(play_tick / PPQ);
  rect(0, RULER_Y, 240, RULER_H, th->bg);
  if (song.loop) {
    int a = clampi(song.loop_at - view, 0, fit), b = clampi(song.loop_at + song.loop_len - view, 0, fit);
    rect(LABEL_W + a * z, RULER_Y + 8, (b - a) * z, 3, th->accent);
  }
  int every = song.beats * (z >= 8 ? 1 : z >= 4 ? 2
                                     : z >= 2   ? 4
                                                : 8);
  for (int b = view / every * every; b < view + fit; b += every) {
    if (b >= view) {
      rect(LABEL_W + (b - view) * z, RULER_Y + 2, 1, 9, th->dim);
    }
  }
  if (at >= view && at < view + fit) {
    rect(LABEL_W + (at - view) * z, RULER_Y, z < 3 ? 3 : z, RULER_H - 1, playing ? th->text : th->beat);
  }
}
static void draw_row(int t) {
  static const char *const SHORT[MACHINES] = {"SMP", "DX7", "ANA", "LOF", "TRI", "WHL", "NOI", "PHS", "VOX", "PHY", "STR", "SSW", "808", "909", "SDS", "C78", "MID"};
  int z = ZOOM[zoom], y = ROWS_Y + t * ROW_H, fit = TIME_W / z, off = (song.mute >> t & 1) || (song.solo && !(song.solo >> t & 1));
  uint16_t c = off ? th->dim : tcol(t);
  rect(0, y, 240, ROW_H, th->bg);
  if (t == track) {
    rect(0, y, LABEL_W - 2, ROW_H - 1, c);
  }
  text(3, y - 3, SHORT[song.track[t].machine], t == track ? th->bg : c, FONT_SMALL);
  rect(LABEL_W, y, TIME_W, ROW_H - 1, th->off);
  for (int b = view; b < view + fit; b += song.beats) {
    rect(LABEL_W + (b - view) * z, y, 1, ROW_H - 1, th->beat);
  }
  for (int i = 0; i < song.places; i++) {
    const place_t *p = &song.place[i];
    if (p->track != t || p->at >= view + fit || p->at + p->len <= view) {
      continue;
    }
    int a = p->at < view ? 0 : (p->at - view) * z, b = clampi((p->at + p->len - view) * z, 0, TIME_W);
    const clip_t *k = &song.clip[p->clip];
    rect(LABEL_W + a, y, b - a - 1, ROW_H - 1, c);
    for (int e = 0; e < k->count; e++) { /* its notes, small, as often as it loops */
      const event_t *v = &song.event[k->first + e];
      for (int l = v->at / PPQ - p->offset; v->note < 128 && l < p->len; l += k->len) {
        int x = (p->at + l - view) * z + v->at % PPQ * z / PPQ;
        if (l >= 0 && x >= a && x < b - 1) {
          rect(LABEL_W + x, y + 9 - clampi((v->note - 30) / 8, 0, 8), 1, 2, th->bg);
        }
      }
    }
    for (int l = k->len - p->offset; l < p->len; l += k->len) {
      if ((p->at + l - view) * z > a) {
        rect(LABEL_W + (p->at + l - view) * z, y, 1, 3, th->bg);
      }
    }
    if (b - a > 20) {
      char s[8];
      format_int(s, p->clip);
      rect(LABEL_W + a, y, text_width(s, FONT_SMALL) + 2, 11, th->bg);
      text(LABEL_W + a + 1, y - 3, s, c, FONT_SMALL);
    }
  }
  if (t == track && beat >= view && beat < view + fit) {
    int w = z * (z < 8 ? song.beats : 1);
    frame(LABEL_W + (beat - view) * z, y, clampi(w, 3, 240), ROW_H - 1, th->text);
  }
}
static void draw_time(void) {
  time_view();
  draw_ruler();
  for (int t = 0; t < TRACKS; t++) {
    draw_row(t);
  }
}

/* ---- CLIP: a piano roll, or the automation of one parameter */
#define ROLL_Y (BODY_Y + 26)
#define ROLL_N 16
#define ROLL_H 8
#define ROLL_X 14
#define ROLL_W 224
static int roll_at(void) { return step / (ROLL[roll] * PPQ) * (ROLL[roll] * PPQ); } /* the first tick shown */
static int roll_lo = 52;

static void draw_roll_head(void) {
  int from = roll_at(), wide = ROLL[roll] * PPQ, end = clip ? song.clip[clip].len * PPQ : 0;
  rect(0, ROLL_Y - 9, 240, 8, th->bg);
  for (int b = 0; b < ROLL[roll]; b++) {
    rect(ROLL_X + b * ROLL_W / ROLL[roll], ROLL_Y - ((from / PPQ + b) % song.beats ? 5 : 9), 1, 8, th->dim);
  }
  int p = clip ? place_at(track, (int)play_tick / PPQ) : -1;
  if (playing && p >= 0 && song.place[p].clip == clip && end) {
    int at = ((int)play_tick - song.place[p].at * PPQ + song.place[p].offset * PPQ) % end - from;
    if (at >= 0 && at < wide) {
      rect(ROLL_X + at * ROLL_W / wide, ROLL_Y - 9, 3, 8, th->text);
    }
  }
}
static void draw_clip(void) {
  char s[40];
  int from = roll_at(), wide = ROLL[roll] * PPQ, g = grid();
  draw_tab(BODY_Y);
  rect(0, BODY_Y + 16, 240, BODY_H - 16, th->bg);
  if (!clip) {
    text_center(0, 240, 90, "NO CLIP HERE", th->dim, FONT_SMALL);
    text_center(0, 240, 110, "TURN LEN OR RECORD", th->dim, FONT_SMALL);
    return;
  }
  const clip_t *k = &song.clip[clip];
  char *o = put_int(put(s, "CLIP "), clip);
  if (sub == 2) {
    lane_name(lane, put(o, " "));
  } else {
    put(put_int(put(o, " "), k->len), " BT");
  }
  rect(80, BODY_Y, 100, 16, th->bg);
  text_fit(82, 100, BODY_Y, s, th->text);
  draw_roll_head();
  int end = k->len * PPQ;
  for (int b = 0; b < ROLL[roll] * 4; b++) { /* the grid: 16ths */
    int at = from + b * 24, x = ROLL_X + b * ROLL_W / (ROLL[roll] * 4), w = ROLL_X + (b + 1) * ROLL_W / (ROLL[roll] * 4) - x;
    rect(x, ROLL_Y, w - (w > 3), ROLL_N * ROLL_H, at >= end ? th->bg : b % 4 ? th->off
                                                                             : th->beat);
  }
  int cx = ROLL_X + (step - from) * ROLL_W / wide, cw = clampi(g * ROLL_W / wide, 3, 60);
  if (sub == 2) { /* automation: its values as bars, ramps as lines to them */
    int px = -1, py = 0;
    for (int e = 0; e < k->count; e++) {
      const event_t *v = &song.event[k->first + e];
      if (v->note != 128 + lane) {
        continue;
      }
      int x = ROLL_X + (v->at - from) * ROLL_W / wide, x1 = ROLL_X + (v->at + v->len - from) * ROLL_W / wide, y = ROLL_Y + ROLL_N * ROLL_H - 2 - v->vel * (ROLL_N * ROLL_H - 4) / 127;
      if (px >= 0 && x >= ROLL_X && x1 < 238) {
        line(px < ROLL_X ? ROLL_X : px, py, x, py, th->dim);
        line(x, py, x1, y, tcol(track));
      }
      if (x1 >= ROLL_X && x1 < 238) {
        rect(x1 - 1, y - 1, 4, 4, tcol(track));
      }
      px = x1, py = y;
    }
    frame(cx, ROLL_Y, cw, ROLL_N * ROLL_H, th->text);
    return;
  }
  if (pitch < roll_lo || pitch >= roll_lo + ROLL_N) {
    roll_lo = clampi(pitch - ROLL_N / 2, 0, 112);
  }
  for (int r = 0; r < ROLL_N; r++) { /* the keys at the left */
    int n = roll_lo + ROLL_N - 1 - r, black = 0x54A >> n % 12 & 1;
    rect(0, ROLL_Y + r * ROLL_H, ROLL_X - 2, ROLL_H - 1, n == pitch ? th->accent : black ? th->off
                                                                               : n % 12  ? th->beat
                                                                                         : th->dim);
    rect(ROLL_X, ROLL_Y + r * ROLL_H + ROLL_H - 1, ROLL_W, 1, th->bg);
  }
  for (int e = 0; e < k->count; e++) {
    const event_t *v = &song.event[k->first + e];
    int at = v->at - from, r = roll_lo + ROLL_N - 1 - v->note;
    if (v->note > 127 || at >= wide || at + v->len <= 0) {
      continue;
    }
    int x = ROLL_X + (at < 0 ? 0 : at) * ROLL_W / wide, x1 = ROLL_X + clampi(at + v->len, 0, wide) * ROLL_W / wide;
    int w = clampi(x1 - x - 1, 2, 240), y = r < 0 ? ROLL_Y : r >= ROLL_N ? ROLL_Y + ROLL_N * ROLL_H - 2
                                                                         : ROLL_Y + r * ROLL_H;
    if (r < 0 || r >= ROLL_N) { /* out of view: a mark at the edge */
      rect(x, y, 2, 2, tcol(track));
      continue;
    }
    rect(x, y, w, ROLL_H - 1, tcol(track));
    rect(x, y, clampi(v->vel * w / 127, 1, w), 2, th->text);
  }
  frame(cx, ROLL_Y + (roll_lo + ROLL_N - 1 - pitch) * ROLL_H, cw, ROLL_H - 1, th->text);
}

/* ---- SCOPE */
#define SCOPE_X 8
#define SCOPE_W 224
static uint8_t scope_lo[SCOPE_W], scope_hi[SCOPE_W];
static void draw_scope(int all, int mid, int size) { /* what each column has drawn is taken back, not the whole screen */
  static uint32_t next;
  uint32_t now = millis();
  if (!all && (int32_t)(now - next) < 0) {
    return;
  }
  next = now + 40;
  if (all) {
    rect(0, mid - size, 240, size * 2, th->bg);
    for (int x = 0; x < SCOPE_W; x++) {
      scope_lo[x] = scope_hi[x] = (uint8_t)mid;
    }
  }
  uint32_t end = scope_at, start = end - SCOPE_LEN + 1, at = end - SCOPE_W * 2;
  for (uint32_t i = end - SCOPE_W * 2; i > start; i--) { /* from where it crosses upward */
    if (scope[(i - 1) & (SCOPE_LEN - 1)] < 0 && scope[i & (SCOPE_LEN - 1)] >= 0) {
      at = i;
      break;
    }
  }
  rect(SCOPE_X, mid, SCOPE_W, 1, th->off);
  int prev = mid;
  for (int x = 0; x < SCOPE_W; x++) {
    int y = mid - scope[(at + (uint32_t)x * 2) & (SCOPE_LEN - 1)] * (size - 2) / 32768;
    int lo = x && prev < y ? prev : y, hi = x && prev > y ? prev : y;
    prev = y;
    if (lo == scope_lo[x] && hi == scope_hi[x]) {
      continue;
    }
    rect(SCOPE_X + x, scope_lo[x], 1, scope_hi[x] - scope_lo[x] + 1, th->bg);
    if (scope_lo[x] <= mid && scope_hi[x] >= mid) {
      rect(SCOPE_X + x, mid, 1, 1, th->off);
    }
    rect(SCOPE_X + x, lo, 1, hi - lo + 1, th->accent);
    scope_lo[x] = (uint8_t)lo, scope_hi[x] = (uint8_t)hi;
  }
}

/* ---- SOUND */
static void draw_sound(void) {
  char s[24];
  const track_t *d = &song.track[track];
  int m = d->machine;
  draw_tab(BODY_Y);
  rect(0, BODY_Y + 16, 240, BODY_H - 16, th->bg);
  param_text(track, P_MACHINE, m, s);
  text(6, 46, s, tcol(track), FONT_BIG);
  param_text(track, P_PROG, d->prog, s);
  if (m == M_DX7) { /* (the voice may have been edited since, or have come by SysEx) */
    int k = 0;
    for (; k < 10; k++) {
      uint8_t c = d->data[145 + k] & 127;
      s[k] = c < 32 || c == 127 ? ' ' : (char)c;
    }
    s[k] = 0;
  }
  if (!IS_DRUMS(m)) {
    text(8, 80, s, th->text, FONT_SMALL);
  }
  if (IS_ENGINE(m) && !synth_memory(track)) {
    text(8, 100, "NO MEMORY LEFT FOR IT", RGB(255, 80, 80), FONT_SMALL);
  }
  if (m == M_SAMPLER && !bank_insts()) {
    text(8, 100, "LOAD SAMPLES FROM THE", th->dim, FONT_SMALL);
    text(8, 116, "PAGE OR FM1BUDDY", th->dim, FONT_SMALL);
  }
  if (m == M_DX7) { /* the six operators: carriers bright, levels as bars */
    int carriers = dx7_carriers(d->data[134]);
    for (int o = 0; o < 6; o++) {
      const uint8_t *b = &d->data[21 * (5 - o)];
      int x = 6 + o * 39, h = b[16] * 40 / 99, carrier = carriers >> o & 1;
      rect(x, 112, 34, 42, th->off);
      rect(x, 154 - h, 34, h, carrier ? tcol(track) : th->dim);
      format_int(s, o + 1);
      text(x + 3, 156, s, o == dx_op ? th->accent : th->dim, FONT_SMALL);
      if (b[17]) {
        put(s, "F");
      } else {
        put(s, "X");
        format_int(s + 1, b[18]);
      }
      text(x + 12, 156, s, th->dim, FONT_SMALL);
    }
  } else {
    draw_scope(1, 146, 28);
  }
}

/* ---- the busses: each a column, its effects and where it goes */
static void draw_fx(void) {
  char s[24];
  draw_tab(BODY_Y);
  rect(0, BODY_Y + 16, 240, BODY_H - 16, th->bg);
  for (int b = 0; b <= BUSES; b++) {
    const bus_t *d = &song.bus[b];
    int x = b * 48, on = b == bus;
    rect(x, 44, 46, 16, on ? th->accent : th->panel);
    if (b == MASTER) {
      put(s, "MAIN");
    } else {
      put_int(put(s, "BUS"), b + 1);
    }
    text_center(x, 46, 44, s, on ? th->bg : th->text, FONT_SMALL);
    for (int i = 0; i < SLOTS; i++) {
      int bad = d->type[i] && !fx_memory(b, i);
      rect(x, 63 + i * 20, 46, 18, on && sub == i ? th->beat : th->off);
      for (int k = 0; k < 5; k++) {
        s[k] = FX_NAME[d->type[i]][k];
        s[k + 1] = 0;
        if (!s[k]) {
          break;
        }
      }
      text_center(x, 46, 64 + i * 20, d->type[i] ? s : "-", bad ? RGB(255, 80, 80) : d->type[i] ? th->text
                                                                                                : th->dim,
                  FONT_SMALL);
    }
    if (b != MASTER) {
      param_text(0, P_BUS_OUT + b, d->out == 0xFF ? BUSES + 1 : d->out, s);
      text_center(x, 46, 104, s, d->mute ? th->dim : th->text, FONT_SMALL);
      for (int k = 0; k < BUSES; k++) { /* sends to the other busses */
        rect(x + 3 + k * 11, 122, 8, 18, th->off);
        int h = d->send[k] * 18 / 127;
        rect(x + 3 + k * 11, 140 - h, 8, h, k == b ? th->off : th->knob[k]);
      }
    }
  }
}
static void draw_meter(int x, int y, int w, int h, int v, uint16_t c) { /* v: Q15 */
  int f = clampi(v * h / 32768, 0, h);
  rect(x, y, w, h - f, th->off);
  rect(x, y + h - f, w, f, v > 32767 ? RGB(255, 60, 60) : c);
}
static void draw_meters(void) {
  if (page == PG_MIX) {
    for (int t = 0; t < TRACKS; t++) {
      draw_meter(4 + t * 20, 46, 6, 116, meter[t], tcol(t));
    }
  } else if (page == PG_FX) {
    for (int b = 0; b <= BUSES; b++) {
      rect(b * 48 + 2, 146, 42, 30, th->bg);
      int w = clampi(meter[TRACKS + b] * 42 / 32768, 0, 42);
      rect(b * 48 + 2, 150, w, 8, th->accent);
      rect(b * 48 + 2 + w, 150, 42 - w, 8, th->off);
    }
  }
}
static void draw_mix(void) {
  char s[8];
  rect(0, BODY_Y, 240, BODY_H, th->bg);
  for (int t = 0; t < TRACKS; t++) {
    int x = 2 + t * 20, off = (song.mute >> t & 1) || (song.solo && !(song.solo >> t & 1)), h = song.track[t].level * 116 / 127;
    format_int(s, t + 1);
    if (t == track) {
      rect(x, 27, 18, 16, tcol(t));
    }
    text_center(x, 18, 27, s, t == track ? th->bg : off ? th->dim
                                                        : tcol(t),
                FONT_SMALL);
    rect(x + 9, 46, 8, 116, th->off);
    rect(x + 9, 162 - h, 8, h, off ? th->dim : th->beat);
    rect(x + 9, 160 - h, 8, 3, off ? th->dim : th->text);
    rect(x + 2, 168, 15, 3, th->off);
    rect(x + 2 + song.track[t].pan * 12 / 127, 167, 3, 5, th->text);
    if (song.solo >> t & 1) {
      rect(x + 2, 175, 15, 4, th->accent);
    }
  }
  draw_meters();
}

#define MLOG 9
static uint8_t mlog[MLOG][3];
static uint32_t mlog_n;
static void draw_midi(int all) {
  static uint32_t seen;
  static const char *const KIND[7] = {"OFF", "ON", "TCH", "CC", "PRG", "PRS", "BND"};
  if (!all && seen == mlog_n) {
    return;
  }
  seen = mlog_n;
  rect(0, BODY_Y, 240, BODY_H, th->bg);
  if (!mlog_n) {
    text_center(0, 240, 90, "WAITING FOR MIDI", th->dim, FONT_SMALL);
  }
  for (uint32_t i = 0; i < MLOG && i < mlog_n; i++) {
    const uint8_t *m = mlog[(mlog_n - 1 - i) % MLOG];
    char s[32];
    if (m[0] < 0x80 || m[0] >= 0xF0) {
      continue;
    }
    format_int(s, (m[0] & 15) + 1);
    text(6, BODY_Y + 4 + (int)i * 16, s, i ? th->dim : th->accent, FONT_SMALL);
    text(36, BODY_Y + 4 + (int)i * 16, KIND[(m[0] >> 4) - 8], i ? th->dim : th->text, FONT_SMALL);
    if (m[0] < 0xA0) {
      put_note(s, m[1]);
    } else {
      format_int(s, m[1]);
    }
    text(90, BODY_Y + 4 + (int)i * 16, s, i ? th->dim : th->text, FONT_SMALL);
    format_int(s, m[2]);
    text(150, BODY_Y + 4 + (int)i * 16, s, i ? th->dim : th->text, FONT_SMALL);
  }
}

static void draw_line(int y, const char *name, int a, int b) {
  char s[24];
  char *o = put_int(s, a);
  if (b >= 0) {
    put_int(put(o, " / "), b);
  }
  rect(0, y, 240, 16, th->bg);
  text(8, y, name, th->dim, FONT_SMALL);
  text(120, y, s, th->text, FONT_SMALL);
}
static void draw_load(void) {
#if defined(__wasm__)
  rect(0, 140, 240, 16, th->bg);
#else
  draw_line(140, "CPU %", cpu_load, cpu_peak);
#endif
  draw_line(156, "VOICES", voices_now, -1);
}
static void draw_song(void) {
  uint32_t n;
  store_data(&n);
  draw_tab(BODY_Y);
  rect(0, BODY_Y + 16, 240, BODY_H - 16, th->bg);
  text(8, 44, APP_NAME " " APP_VER, th->accent, FONT_SMALL);
  draw_line(62, "NOTES", song.events, EVENTS);
  draw_line(78, "PLACES", song.places, PLACES);
  draw_line(94, "INSTRUMENTS", bank_insts(), -1);
  draw_line(110, "SAMPLES KB", (int)(n / 1024), STORE_MAX / 1024);
  text(8, 126, "ARP: NEW SONG", th->dim, FONT_SMALL);
  draw_load();
}

static void draw_body(void) {
  switch (page) {
    case PG_TIME:
      draw_time();
      break;
    case PG_CLIP:
      draw_clip();
      break;
    case PG_SOUND:
      draw_sound();
      break;
    case PG_FX:
      draw_fx();
      break;
    case PG_SONG:
      draw_song();
      break;
    case PG_SCOPE:
      rect(0, BODY_Y, 240, BODY_H, th->bg);
      draw_scope(1, 104, 74);
      break;
    case PG_MIX:
      draw_mix();
      break;
    default:
      draw_midi(1);
      break;
  }
}
static void draw_all(void) {
  if (song.theme >= THEME_COUNT) {
    song.theme = 0;
  }
  th = &THEMES[song.theme];
  clear(th->bg);
  draw_header();
  draw_body();
  draw_knobs();
}

/* ---- moving about */
static void clip_here(void) { /* CLIP shows the clip at the timeline's cursor, or where it plays */
  int p = here();
  if (p < 0 && playing) {
    p = place_at(track, (int)(play_tick / PPQ));
  }
  int was = clip;
  clip = p >= 0 ? song.place[p].clip : 0;
  if (clip != was) {
    step = 0;
    for (int i = 0; i < song.clip[clip].count; i++) { /* the first note, in view */
      const event_t *e = &song.event[song.clip[clip].first + i];
      if (e->note < 128) {
        pitch = e->note;
        break;
      }
    }
  }
}
static int clip_make(void) { /* CLIP on an empty stretch of timeline: a clip there, two bars */
  if (!clip) {
    int c = clip_new(song.beats * 2), at = beat / song.beats * song.beats;
    int p = c ? place_add(track, at, song.beats * 2, c) : -1;
    if (p < 0) {
      if (c) {
        clip_free_unused();
      }
      toast("NO ROOM");
      return 0;
    }
    beat = at;
    clip = c;
    step = 0;
    dirty = 1;
  }
  return clip;
}
static void set_page(int p) {
  if (p != page) {
    page = p;
    sub = 0;
  }
  if (p == PG_CLIP) {
    clip_here();
  }
  draw_all();
}
static void set_track(int t) {
  t = clampi(t, 0, TRACKS - 1);
  if (t != track) {
    int kind = song.track[track].machine;
    track = t;
    if (page == PG_SOUND && song.track[t].machine != kind) {
      sub = 0;
    }
    clip_here();
    draw_header();
    draw_body();
    draw_knobs();
  }
}
static void redraw(void) { /* after an edit */
  dirty = 1;
  draw_body();
  draw_knobs();
}

/* ---- recording */
static int rec_place(uint32_t tick, int *at) { /* the clip under the playhead, made if need be; at: the tick in it */
  int b = (int)(tick / PPQ), p = place_at(track, b);
  if (p < 0) {
    int from = b / song.beats * song.beats, size = song.beats * 4, c = clip_new(size);
    if (song.loop && from + size > song.loop_at + song.loop_len && from < song.loop_at + song.loop_len) {
      size = song.loop_at + song.loop_len - from;
      clip_length(c, size);
    }
    p = c ? place_add(track, from, size, c) : -1;
    if (p < 0) {
      if (c) {
        clip_free_unused();
      }
      return 0;
    }
  }
  const place_t *l = &song.place[p];
  *at = (int)((tick - l->at * PPQ + l->offset * PPQ) % (song.clip[l->clip].len * PPQ));
  return l->clip;
}
static struct {
  uint8_t on, note, vel, track;
  uint32_t tick, ms;
} down[12];                /* keys down while it records */
static uint8_t steps_down; /* step input: keys down, the chord moves on with the last */

static void record_on(int note, int vel) {
  if (!recording) {
    return;
  }
  if (playing) {
    for (int i = 0; i < N(down); i++) {
      if (!down[i].on) {
        down[i].on = 1, down[i].note = (uint8_t)note, down[i].vel = (uint8_t)vel, down[i].track = (uint8_t)track;
        down[i].tick = play_tick, down[i].ms = millis();
        return;
      }
    }
  } else if (page == PG_CLIP && clip_make()) { /* step by step */
    if (event_add(clip, step, note, vel, note_len) < 0) {
      toast("FULL");
    }
    pitch = note;
    steps_down++;
    redraw();
  }
}
static void record_off(int note) {
  for (int i = 0; i < N(down); i++) {
    if (down[i].on && down[i].note == note) {
      int at, was = track;
      uint32_t q = (uint32_t)QUANT[song.quant], ticks = (millis() - down[i].ms) * song_bpm10() / 100u * PPQ / 6000u;
      uint32_t tick = (down[i].tick + q / 2) / q * q;
      down[i].on = 0;
      if (song.loop && tick >= (uint32_t)(song.loop_at + song.loop_len) * PPQ && down[i].tick < tick) {
        tick = song.loop_at * PPQ; /* (rounded over the loop's end: its start) */
      }
      track = down[i].track;
      int c = rec_place(tick, &at);
      track = was;
      if (!c || event_add(c, at, note, down[i].vel, (int)(ticks < 6 ? 6 : ticks)) < 0) {
        toast("FULL");
        return;
      }
      if (playing && tick > play_tick) {
        seq_skip(down[i].track, note);
      }
      dirty = 1;
      if (page == PG_TIME || (page == PG_CLIP && (c == clip || !clip))) {
        clip = page == PG_CLIP ? c : clip;
        draw_body();
      }
    }
  }
  if (steps_down && !--steps_down && recording && !playing && page == PG_CLIP && clip) {
    step += grid();
    if (step >= song.clip[clip].len * PPQ) {
      step = 0;
    }
    draw_body();
    draw_knobs();
  }
}
static void record_param(int id) { /* a knob turned while it records: automation */
  int at;
  if (recording && playing && id < AUTOS) {
    int c = rec_place(play_tick / 6 * 6, &at);
    if (c && event_add(c, at, 128 + id, param_to7(track, id, param_get(track, id)), 0) < 0) {
      toast("FULL");
    }
  }
}

/* ---- the knobs turned */
static int accel(int e, int32_t d) {
  static uint32_t last[ENC_COUNT];
  uint32_t now = millis(), dt = now - last[e];
  if (!d) {
    return 0;
  }
  last[e] = now;
  return d * (dt < 25 ? 4 : dt < 60 ? 2
                                    : 1);
}
static void clock_setup(void) {
  clock_follow(song.sync == 1 ? MIDI_USB : song.sync == 2 ? MIDI_TRS
                                       : song.sync        ? MIDI_ANY
                                                          : 0);
  clock_send(song.clock);
  clock_tempo(song.bpm10 * 10u);
}

static void own_turn(int id, int d) {
  int p = here(), lo, hi, e, g = grid();
  own_range(id, &lo, &hi);
  int v = own_get(id), n = clampi(v + d, lo, hi);
  switch (id) {
    case K_POS: {
      int s = ZOOM[zoom] < 8 ? song.beats : 1;
      beat = clampi((beat / s + d) * s, lo, hi);
      draw_transport();
      break;
    }
    case K_CLIP:
      if (p < 0) { /* the clip the track played last before here, or a new one */
        int c = 0, best = -1;
        for (int i = 0; i < song.places; i++) {
          if (song.place[i].track == track && song.place[i].at < beat && song.place[i].at > best) {
            best = song.place[i].at, c = song.place[i].clip;
          }
        }
        c = d > 0 && c ? c : clip_new(song.beats * 2);
        if (!c || place_add(track, beat, song.clip[c].len, c) < 0) {
          toast("NO ROOM");
        }
      } else { /* the next clip in use; past the last a new one */
        int c = v + (d > 0 ? 1 : -1);
        while (c > 0 && c < CLIPS && !song.clip[c].len) {
          c += d > 0 ? 1 : -1;
        }
        c = c >= CLIPS ? (song.clip[v].count ? clip_new(song.beats * 2) : v) : c;
        if (c > 0) {
          song.place[p].clip = (uint8_t)c;
        }
      }
      clip_here();
      redraw();
      return;
    case K_LEN:
      if (p >= 0) {
        int s = ZOOM[zoom] < 8 ? song.beats : 1, l = clampi((v / s + d) * s, s, hi);
        for (int i = 0; i < song.places; i++) { /* up to the next */
          if (song.place[i].track == track && song.place[i].at > song.place[p].at) {
            l = clampi(l, 1, song.place[i].at - song.place[p].at);
          }
        }
        song.place[p].len = (uint16_t)l;
        dirty = 1;
      }
      break;
    case K_ZOOM:
      zoom = n;
      view = beat / song.beats * song.beats;
      break;
    case K_TRANS:
    case K_OFFSET:
      if (p >= 0) {
        *(id == K_TRANS ? (uint8_t *)&song.place[p].semi : &song.place[p].offset) = (uint8_t)n;
        dirty = 1;
      }
      break;
    case K_CPOS:
      step = clampi((step / g + d) * g, lo, hi / g * g);
      break;
    case K_NOTE:
      pitch = n;
      break;
    case K_NLEN:
    case K_VEL:
      e = cell();
      if (id == K_NLEN) {
        n = clampi((v / 6 + d * (g >= 12 ? g / 6 : 1)) * 6, 6, hi);
      }
      if (e < 0) { /* nothing here: turning adds a note */
        if (d < 0 || !clip_make()) {
          return;
        }
        if (event_add(clip, step, pitch, note_vel, note_len) < 0) {
          toast("FULL");
        } else {
          live_on(track, pitch, note_vel);
          live_off(track, pitch);
        }
      } else if (id == K_NLEN) {
        song.event[e].len = (uint16_t)(note_len = n);
      } else {
        song.event[e].vel = (uint8_t)(note_vel = n);
      }
      dirty = 1;
      break;
    case K_SIZE:
      if (clip) {
        clip_length(clip, n);
        if (step >= n * PPQ) {
          step = 0;
        }
        dirty = 1;
      }
      break;
    case K_ROLL:
      roll = n;
      break;
    case K_MOVE:
      for (int i = 0; clip && i < song.clip[clip].count; i++) {
        event_t *q = &song.event[song.clip[clip].first + i];
        if (q->note < 128) {
          q->note = (uint8_t)clampi(q->note + d, 0, 127);
        }
      }
      pitch = clampi(pitch + d, 0, 127);
      dirty = 1;
      break;
    case K_LANE:
      for (int i = d < 0 ? -d : d; i > 0; i--) {
        int l = lane;
        do {
          l += d > 0 ? 1 : -1;
        } while (l >= 0 && l < AUTOS && !lane_ok(l));
        lane = l >= 0 && l < AUTOS ? l : lane;
      }
      break;
    case K_VALUE:
    case K_RAMP:
      e = lane_cell();
      if (!clip_make()) {
        return;
      }
      if (e < 0) {
        event_add(clip, step, 128 + lane, param_to7(track, lane, param_get(track, lane)), 0);
      } else if (id == K_VALUE) {
        song.event[e].vel = (uint8_t)clampi(v + d, 0, 127);
      } else {
        song.event[e].len = (uint16_t)clampi((v / 6 + d * 4) * 6, 0, hi);
      }
      dirty = 1;
      break;
    default:
      break;
  }
  draw_body();
  draw_knobs();
}

static void changed(int id) { /* a parameter of the song changed: show it */
  dirty = 1;
  if (id == P_TEMPO || id == P_SYNC || id == P_CLOCK) {
    clock_setup();
    if (!toast_until) {
      draw_transport();
    }
  }
  if (id == P_THEME) {
    draw_all();
    return;
  }
  if (id == P_MACHINE || id == P_PROG) {
    draw_chip();
    draw_knobs();
  }
  if (page == PG_MIX || page == PG_FX || (page == PG_TIME && (id == P_MUTE || id == P_SOLO || id >= P_LOOP)) || (page == PG_SOUND && (id == P_MACHINE || id == P_PROG || id >= P_DX))) {
    draw_body();
  }
  if (page == PG_FX && id >= P_BUS_TYPE) {
    draw_knobs();
  }
  for (int k = 0; k < 4; k++) {
    if (knobs[k] == id) {
      draw_knob(k);
    }
  }
}
static void param_turn(int id, int d, int e) {
  int lo, hi, v = param_get(track, id);
  param_range(track, id, &lo, &hi);
  if (id == P_THEME) {
    hi = THEME_COUNT - 1;
  } else if (id == P_TEMPO) {
    d *= 10;
  }
  d = hi - lo > 24 ? accel(e, d) : d;
  int n = clampi(v + d, lo, hi);
  if (n != v) {
    param_set(track, id, n);
    changed(id);
    record_param(id);
  }
}
static void turn(int id, int e) {
  int d = encoder(e);
  if (!d || id == K_NONE) {
    return;
  }
  if (id > K_NONE) {
    own_turn(id, id == K_NOTE || id == K_VEL || id == K_VALUE ? accel(e, d) : d);
  } else {
    param_turn(id, d, e);
  }
}

/* ---- the keys */
static int key_note(int k) { /* key k plays: a note, or a drum */
  int m = song.track[track].machine;
  return IS_DRUMS(m) ? drum_note(k) : clampi(KEY_FIRST_NOTE + 12 * octave + k, 0, 127);
}
static void play_note(int note, int vel) {
  live_on(track, note, vel);
  record_on(note, vel);
  if (page == PG_CLIP && !recording && note != pitch) {
    pitch = note;
    draw_body();
    draw_knobs();
  }
}
static void keys_run(void) {
  static uint8_t held[KEY_COUNT], held_t[KEY_COUNT];
  for (int k = 0; k < KEY_COUNT; k++) {
    if (key_pressed(k) && page == PG_MIX && k < TRACKS * 2) { /* the first 12 mute, the next 12 solo */
      int id = k < TRACKS ? P_MUTE : P_SOLO, t = k % TRACKS;
      param_set(t, id, !param_get(t, id));
      changed(id);
    } else if (key_pressed(k) && key_note(k) >= 0) {
      held[k] = (uint8_t)(key_note(k) + 1); /* a key stops the note it started, whatever the octave or track is now */
      held_t[k] = (uint8_t)track;
      play_note(held[k] - 1, key_velocity(k));
    }
    if (key_released(k) && held[k]) {
      live_off(held_t[k], held[k] - 1);
      record_off(held[k] - 1);
      held[k] = 0;
    }
  }
#if FOMA_SMK37
  static uint8_t kheld[KEYBED_COUNT], kheld_t[KEYBED_COUNT];
  for (int k = 0; k < KEYBED_COUNT; k++) {
    if (keybed_pressed(k)) {
      int n = clampi(KEY_FIRST_NOTE - KEYBED_F3 + 12 * (octave + 1) + k, 0, 127);
      kheld[k] = (uint8_t)(n + 1);
      kheld_t[k] = (uint8_t)track;
      play_note(n, keybed_velocity(k));
    }
    if (keybed_released(k) && kheld[k]) {
      live_off(kheld_t[k], kheld[k] - 1);
      record_off(kheld[k] - 1);
      kheld[k] = 0;
    }
  }
#endif
}

/* ---- MIDI in (CC.md): each track has a channel; SLCH is the selected track's */
static const uint8_t CC_PARAM[][2] = {{5, P_GLIDE}, {7, P_LEVEL}, {10, P_PAN}, {71, P_E0 + 1}, {72, P_REL}, {73, P_ATK}, {75, P_DEC}, {79, P_SUS}, {20, P_E0}, {21, P_E0 + 1}, {22, P_E0 + 2}, {23, P_E0 + 3}, {24, P_E0 + 4}, {25, P_E0 + 5}, {26, P_E0 + 6}, {27, P_E0 + 7}, {91, P_SEND2}, {92, P_SEND4}, {93, P_SEND3}, {94, P_SEND1}, {102, P_SEND1}, {103, P_SEND2}, {104, P_SEND3}, {105, P_SEND4}};
static int cc_param(int cc) {
  for (int i = 0; i < N(CC_PARAM); i++) {
    if (CC_PARAM[i][0] == cc) {
      return CC_PARAM[i][1];
    }
  }
  return -1;
}
static void message(int t, int st, int d1, int d2) {
  int kind = st & 0xF0, on = kind == 0x90 && d2;
  if (on) {
    live_on(t, d1, d2);
    if (t == track) {
      record_on(d1, d2);
    }
  } else if (kind == 0x80 || kind == 0x90) {
    live_off(t, d1);
    if (t == track) {
      record_off(d1);
    }
  } else if (kind == 0xA0) {
    live_touch(t, d1, d2);
  } else if (kind == 0xD0) {
    live_touch(t, -1, d1);
  } else if (kind == 0xE0) {
    live_bend(t, (d1 | d2 << 7) - 8192);
  } else if (kind == 0xC0) {
    param_set(t, P_PROG, d1);
    if (t == track) {
      changed(P_PROG);
    }
  } else if (kind == 0xB0) {
    if (d1 == 120 || d1 == 123) {
      live_reset(t);
      return;
    }
    int id = cc_param(d1);
    if (id >= 0 && song.track[t].machine != M_MIDI) {
      param_set(t, id, param_scaled(t, id, d2));
      if (t == track) {
        changed(id);
        record_param(id);
      }
    }
    if (d1 < 120) {
      live_cc(t, d1, d2); /* (the sampler's opcodes listen to any) */
    }
    if (t == track && (d1 == 1 || d1 == 11 || d1 == 74) && recording && playing) {
      int at, c = rec_place(play_tick / 6 * 6, &at);
      if (c) {
        event_add(c, at, 128 + (d1 == 1 ? P_MOD : d1 == 11 ? P_EXPR
                                                           : P_BRIGHT),
                  d2, 0);
      }
    }
  }
}
static void midi_in(void) {
  uint8_t st, d1, d2;
  for (int src; (src = midi_read(&st, &d1, &d2));) {
    if (st >= 0xF0 || (song.midiin && song.midiin != src)) {
      continue;
    }
    mlog[mlog_n % MLOG][0] = st, mlog[mlog_n % MLOG][1] = d1, mlog[mlog_n % MLOG][2] = d2;
    mlog_n++;
    int ch = (st & 15) + 1, done = 0;
    for (int t = 0; t < TRACKS; t++) {
      if (song.track[t].rxch == ch && song.selch != ch) {
        message(t, st, d1, d2);
        done |= t == track;
      }
    }
    if (song.selch == ch && !done) {
      message(track, st, d1, d2);
    }
  }
}

/* DX7 SysEx: a voice goes into the selected track (or the first DX7 one), a bank into the cartridge, a parameter where it
 * says */
static int dx_track(void) {
  for (int i = 0; i < TRACKS; i++) {
    int t = (track + i) % TRACKS;
    if (song.track[t].machine == M_DX7) {
      return t;
    }
  }
  return -1;
}
static int dx_sum(const uint8_t *b, uint32_t n) { /* the bytes and their checksum come to 0 */
  int s = 0;
  while (n--) {
    s += *b++;
  }
  return !(s & 127);
}
static void sysex_in(void) {
  uint32_t n;
  const uint8_t *m = sysex_read(&n);
  if (!m) {
    return;
  }
  int t = dx_track();
  uint8_t kind = n > 6 ? m[2] & 0x70 : 0xFF;
  if (kind == 0 && m[3] == 0 && n >= 163 && n <= 164 && dx_sum(m + 6, 156)) {
    if (t < 0) {
      toast("NO DX7 TRACK");
    } else {
      live_reset(t);
      for (int i = 0; i < 155; i++) {
        song.track[t].data[i] = m[6 + i];
      }
      song.track[t].data[155] = 63;
      dx7_valid(song.track[t].data);
      dirty = 1;
      draw_body();
      draw_knobs();
      toast("DX7 VOICE");
    }
  } else if (kind == 0 && m[3] == 9 && n == 4104 && dx_sum(m + 6, 4097)) {
    for (int i = 0; i < 4096; i++) {
      song.cartridge[i] = m[6 + i];
    }
    song.cart_on = 1;
    dirty = 1;
    if (t >= 0) { /* the DX7 track plays its first voice */
      param_set(t, P_PROG, bank_cartridge());
    }
    draw_body();
    draw_knobs();
    toast("DX7 BANK: 32 VOICES");
  } else if (kind == 0x10 && n == 7 && t >= 0 && (m[3] & 0x7C) == 0) {
    int p = (m[3] & 3) << 7 | m[4];
    if (p <= 155) {
      song.track[t].data[p] = m[5];
      dx7_valid(song.track[t].data);
      changed(P_DX + p);
    }
  } else {
    toast("SYSEX: NOT DX7");
  }
  sysex_done();
}

/* ---- power-on, saving, sharing */
static void sounds_find(void) { /* a sampler track's instrument, by its name: the bank may be another one */
  for (int t = 0; t < TRACKS; t++) {
    track_t *d = &song.track[t];
    if (d->machine == M_SAMPLER) {
      d->data[FSB_NAME - 1] = 0;
      int i = bank_find((const char *)d->data);
      if (i >= 0) {
        d->prog = (uint8_t)i;
      } else if (d->prog >= bank_insts()) {
        d->prog = 0;
      }
    }
    live_reset(t);
  }
}
static void song_ready(void) {
  clock_setup();
  sounds_find();
  beat = step = view = 0;
  clip_here();
  draw_all();
}

void setup(void) {
  bank_open();
  if (settings_load(&song, sizeof song) || !song_check()) {
    song.cart_on = 0;
    song_demo();
  }
  song_ready();
}

const void *share_get(uint32_t *n) {
  *n = sizeof song;
  return &song;
}
static int save(void) {
  save_pending = 0;
  if (settings_save(&song, sizeof song)) {
    toast("SAVE FAILED");
    return SHARE_FAILED;
  }
  dirty = 0;
  return SHARE_OK;
}
int share_put(const void *p, uint32_t n) {
  const uint8_t *b = p;
  if (playing) {
    return SHARE_BUSY;
  }
  if (n != sizeof song || b[0] != SONG_VERSION) {
    return SHARE_BAD;
  }
  song_lock = 1;
  for (uint32_t i = 0; i < n; i++) {
    ((uint8_t *)&song)[i] = b[i];
  }
  int good = song_check();
  song_lock = 0;
  if (!good) { /* (it said it was one: back to what was saved) */
    if (settings_load(&song, sizeof song) || !song_check()) {
      song_demo();
    }
    song_ready();
    return SHARE_BAD;
  }
  song_ready();
  int r = save();
  if (r == SHARE_OK) {
    toast("SONG LOADED");
  }
  return r;
}
int store_begin(void) {
  if (playing) {
    return SHARE_BUSY;
  }
  bank_close();
  return SHARE_OK;
}
void store_done(void) {
  uint32_t n;
  bank_open();
  sounds_find();
  draw_all();
  toast(store_data(&n) ? "SAMPLES LOADED" : "NO SAMPLES");
}

/* ---- the SMK-37's wheels, and its faders as the four knobs (or, FADER BANK, the tracks' levels) */
static int fbank;
static void wheels(void) {
  static int bend_was, mod_was;
  int b = pitch_wheel(), m = mod_wheel();
  if (b != bend_was) {
    live_bend(track, bend_was = b);
  }
  if (m != mod_was) {
    live_cc(track, 1, mod_was = m);
  }
  static int last[FADER_COUNT] = {-1, -1, -1, -1}, what[FADER_COUNT];
  for (int i = 0; i < FADER_COUNT; i++) {
    int v = fader(i), w = fbank ? 10000 + fbank : knobs[i] << 4 | track, moved = last[i] >= 0 && w == what[i];
    if (v < 0 || (v == last[i] && moved)) {
      continue;
    }
    what[i] = w, last[i] = v;
    if (!moved) {
      continue; /* (it takes over only once it moves) */
    }
    int t = fbank ? (fbank - 1) * FADER_COUNT + i : track, id = fbank ? P_LEVEL : knobs[i];
    if (id < K_NONE) {
      param_set(t, id, param_scaled(t, id, v));
      changed(id);
      if (t == track) {
        record_param(id);
      }
    }
  }
}

/* ---- the LEDs */
static void leds(void) {
  uint32_t held = keys();
  for (int k = 0; k < KEY_COUNT; k++) {
    int on = held >> k & 1, t = k % TRACKS;
    uint16_t c = tcol(track);
    if (page == PG_MIX) {
      c = tcol(t);
      on = k < TRACKS ? !(song.mute >> t & 1) : k < 2 * TRACKS && (song.solo >> t & 1);
    } else if (page == PG_CLIP && key_note(k) == pitch) {
      on = 1;
    }
    led_key_color(k, on ? c : 0);
  }
  for (int i = 0; i < PAGES; i++) {
    led_button(PAGE_BTN[i], PAGE_BTN[i] == PAGE_BTN[page]);
  }
  led_button(BTN_SEL, tabs() > 1);
  led_button(BTN_PLAY, playing && play_tick % PPQ < 48);
  led_button(BTN_REC, recording);
  led_button(BTN_SAVE, dirty);
  led_button(BTN_OCT_DOWN, ask_until || octave < 0);
  led_button(BTN_OCT_UP, ask_until || octave > 0);
  led_button(BTN_FADER_BANK, fbank != 0);
  led_backlight(2 - song.lights);
}

/* ---- the buttons that edit */
static void edit_buttons(void) {
  int again = button_pressed(BTN_LFO), own = button_pressed(BTN_ARP), del = button_pressed(BTN_ENV), p = here();
  if (!(again | own | del)) {
    return;
  }
  if (page == PG_TIME) {
    if (del && p >= 0) {
      place_delete(p);
      clip_free_unused();
    } else if (again && p >= 0) { /* once more, right after it */
      place_t was = song.place[p];
      int n = place_add(track, was.at + was.len, was.len, was.clip);
      if (n < 0) {
        toast("NO ROOM");
        return;
      }
      song.place[n].semi = was.semi, song.place[n].offset = was.offset;
      beat = song.place[n].at;
    } else if (own && p >= 0) {
      int c = clip_copy(song.place[p].clip);
      if (!c) {
        toast("NO ROOM");
        return;
      }
      song.place[p].clip = (uint8_t)c;
      toast("ITS OWN COPY");
    }
    clip_here();
    redraw();
  } else if (page == PG_CLIP && clip) {
    if (del) {
      int e = sub == 2 ? lane_cell() : cell();
      if (e >= 0) {
        event_delete(e);
      }
    } else if (again) { /* twice as long, the second half as the first */
      int n = song.clip[clip].count, l = song.clip[clip].len;
      if (l * 2 > 255 || song.events + n > EVENTS) {
        toast("TOO LONG");
        return;
      }
      clip_length(clip, l * 2);
      for (int i = 0; i < n; i++) {
        event_t e = song.event[song.clip[clip].first + i];
        if (e.at < l * PPQ) {
          event_add(clip, e.at + l * PPQ, e.note, e.vel, e.len);
        }
      }
    } else { /* to the grid */
      int g = grid();
      for (int i = 0; i < song.clip[clip].count; i++) {
        int at = song.event[song.clip[clip].first + i].at, to = (at + g / 2) / g * g;
        if (to != at) {
          event_move(song.clip[clip].first + i, to);
        }
      }
      toast("QUANTIZED");
    }
    redraw();
  } else if (page == PG_SOUND && own && song.track[track].machine == M_DX7) {
    dx_op = (dx_op + 1) % 6;
    draw_body();
    draw_knobs();
  } else if (page == PG_SONG && own) {
    ask_until = millis() + 4000;
    toast("NEW SONG? OCT+ YES");
    toast_until = ask_until;
  } else if (del) {
    for (int t = 0; t < TRACKS; t++) {
      live_reset(t);
    }
    toast("ALL OFF");
  }
}

void loop(void) {
  static uint32_t tick_drawn, meter_at, was_playing;
  uint32_t now = millis();
  /* the pages */
  if (button_pressed(BTN_SEQ)) {
    set_page(page == PG_TIME ? PG_CLIP : PG_TIME);
  }
  if (button_pressed(B_SOUND)) {
    set_page(PG_SOUND);
  }
  if (button_pressed(B_MIX)) {
    set_page(page == PG_SCOPE ? PG_MIX : page == PG_MIX ? PG_MIDI
                                                        : PG_SCOPE);
  }
  if (button_pressed(BTN_FX)) {
    set_page(PG_FX);
  }
  if (button_pressed(BTN_GLO)) {
    set_page(PG_SONG);
  }
  if (button_pressed(BTN_SEL) || button_pressed(BTN_KNOB_BANK) || button_pressed(BTN_RIGHT)) {
    int n = tabs();
    sub = (sub + 1) % n;
    draw_body();
    draw_knobs();
  } else if (button_pressed(BTN_LEFT)) {
    sub = (sub + tabs() - 1) % tabs();
    draw_body();
    draw_knobs();
  }
  if (button_pressed(BTN_FADER_BANK)) {
    fbank = (fbank + 1) % (1 + TRACKS / FADER_COUNT);
    toast(fbank ? "FADERS: LEVELS" : "FADERS: KNOBS");
  }
  /* OCT- and OCT+ answer a question, else move the keys */
  int up = button_pressed(BTN_OCT_UP), dn = button_pressed(BTN_OCT_DOWN);
  if (ask_until) {
    if (up) {
      engine_stop();
      song_new();
      song_ready();
      dirty = 1;
      toast("NEW SONG");
    }
    if (up || dn || (int32_t)(now - ask_until) >= 0) {
      ask_until = 0;
    }
  } else if (up || dn) {
    octave = clampi(octave + up - dn, -4, 4);
    char s[16];
    put_int(put(s, "OCTAVE "), octave);
    toast(s);
  }
  edit_buttons();
  /* the encoders */
  for (int k = 0; k < 4; k++) {
    turn(knobs[k], ENC_KNOB1 + k);
  }
  int d = encoder(ENC_SELECT);
  if (d && page == PG_FX) {
    bus = clampi(bus + d, 0, BUSES);
    if (!tab(sub)) {
      sub = 0;
    }
    draw_header();
    draw_body();
    draw_knobs();
  } else if (d) {
    set_track(track + d);
  }
  if ((d = encoder(ENC_PRESETS))) {
    param_turn(P_PROG, d, ENC_PRESETS);
    if (page != PG_SOUND) {
      char s[16];
      param_text(track, P_PROG, song.track[track].prog, s);
      toast(s);
    }
  }
  if ((d = encoder(ENC_ALGORITHM))) {
    param_turn(page == PG_SOUND && song.track[track].machine == M_DX7 ? P_DX + 134 : P_TEMPO, d, ENC_ALGORITHM);
  }
  /* the transport */
  if (button_pressed(BTN_PLAY)) {
    if (playing) {
      engine_stop();
    } else {
      int from = page == PG_TIME ? beat : song.loop ? song.loop_at
                                                    : 0; /* on TIMELINE, from the cursor */
      if (song.loop && from >= song.loop_at + song.loop_len) {
        from = song.loop_at;
      }
      engine_play((uint32_t)from * PPQ);
    }
  }
  if (button_pressed(BTN_REC)) {
    recording = !recording;
    toast(recording ? "RECORD" : "RECORD OFF");
    draw_transport();
  }
  keys_run();
  midi_in();
  sysex_in();
  wheels();
  /* saving stalls the sound, so it waits for it to stop */
  if (button_pressed(BTN_SAVE)) {
    save_pending = 1;
    if (playing) {
      toast("SAVES WHEN STOPPED");
    }
  }
  if (playing) {
    stopped_at = now;
  }
  if (save_pending && !playing && now - stopped_at > 300) {
    if (save() == SHARE_OK) {
      toast("SAVED");
    }
  }
  /* what moves on the screen */
  if (toast_until && (int32_t)(now - toast_until) >= 0) {
    toast_until = 0;
    draw_header();
  }
  if (play_tick / 24 != tick_drawn / 24 || was_playing != playing) {
    if (was_playing && !playing) {
      for (int i = 0; i < N(down); i++) {
        down[i].on = 0;
      }
    }
    tick_drawn = play_tick;
    was_playing = playing;
    if (!toast_until) {
      draw_transport();
    }
    if (page == PG_TIME) {
      draw_ruler();
    } else if (page == PG_CLIP && clip) {
      draw_roll_head();
    }
  }
  if (page == PG_SCOPE) {
    draw_scope(0, 104, 74);
  } else if (page == PG_SOUND && song.track[track].machine != M_DX7) {
    draw_scope(0, 146, 28);
  } else if (page == PG_MIDI) {
    draw_midi(0);
  }
  if (now - meter_at > 60) {
    meter_at = now;
    draw_meters();
    if (page == PG_SONG && now % 5 == 0) {
      draw_load();
    }
    if (playing) { /* automation moves the knobs too */
      static int16_t shown[4];
      for (int k = 0; k < 4; k++) {
        if (knobs[k] < AUTOS && shown[k] != (int16_t)param_get(track, knobs[k])) {
          shown[k] = (int16_t)param_get(track, knobs[k]);
          draw_knob(k);
        }
      }
    }
  }
  leds();
}
