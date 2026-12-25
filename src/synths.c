/* fomaseq's synth engines, from fomajam: a host for Felucca's engines (in vendor/) and two more. Each track that uses one
 * gets up to four voices with an ADSR envelope, an envelope sweep of the filter, accent, glide and mono mode, all
 * rendered in 32-frame blocks as Felucca does.
 *
 *   ANALOG LOFI TRIO WHEEL NOISE   from Felucca-Engines (MIT)
 *   PHASE VOICE PHYS               from Felucca (GPL-3.0-only)
 *   STRING                         fomajam's: Karplus-Strong (eng_string.h)
 *   SUPERSAW                       fomajam's: the JP-8000's, after Szabo (eng_supersaw.h)
 *
 * PHYS, STRING and SUPERSAW need memory for their voices: tracks share one arena, and get theirs when their machine is
 * chosen (memory()). When it is full a track gets fewer voices, or none.
 *
 * The engines read their parameters from Felucca's track struct (p[]), which is filled from song.track every
 * block. This code runs in audio(), except the synth_* functions, which the screen uses. */
#define track_t song_track_t /* ours is a song's track; Felucca's is its own */
#include "song.h"
#undef track_t
#include "tables.h"

/* song.h names its parameters P_* too: Felucca's from here */
#define P_ATK FP_ATK
#define P_DEC FP_DEC
#define P_SUS FP_SUS
#define P_REL FP_REL
#define P_FTYPE FP_FTYPE
#define P_ROOT FP_ROOT
#define P_E0 FP_E0
#define P_E7 FP_E7

#define NVOICE 4
#define NPART TRACKS
#define MAXV 16
#include "fe_tables.h"
#include "felucca_engine.h"

enum { P_ATK,
       P_DEC,
       P_SUS,
       P_REL,
       P_FTYPE,
       P_ROOT,
       P_E0,
       P_E1,
       P_E2,
       P_E3,
       P_E4,
       P_E5,
       P_E6,
       P_E7,
       P_COUNT };
typedef struct track {
  int16_t p[P_COUNT];
  voice_t v[NVOICE];
} track_t;
static track_t trk[NPART];

/* what PHYS needs from its host: a block of memory per track, and random numbers */
#define PHYS_POLY NVOICE
#define ENG_MEM_PART 17408u /* four voices of the largest */
#define ENG_MEM_FITS(name, size) _Static_assert((size) <= ENG_MEM_PART, name " state over ENG_MEM_PART")
#define ARENA 52224u
static uint8_t arena[ARENA] POOL;
static uint8_t *eng_mem[NPART];
static uint8_t eng_voices[NPART]; /* how many voices its memory holds */
#define ENG_MEM(p) ((void *)eng_mem[p])
static uint32_t rng(void) { return random32(); }

#include "dsp.c"
#include "eng_analog.c"
#include "eng_formant.c"
#include "eng_lofi.c"
#include "eng_noise.c"
#include "eng_phase.c"
#include "eng_phys.c"
#include "eng_trio.c"
#include "eng_wheel.c"
#include "eng_string.h"
#include "eng_supersaw.h"

static const engine_t *const ENGINES[] = {&ENG_ANALOG, &ENG_LOFI, &ENG_TRIO, &ENG_WHEEL, &ENG_NOISE, &ENG_PHASE, &ENG_FORMANT, &ENG_PHYS, &ENG_STRING, &ENG_SUPERSAW};
#define ENGINES_N ((int)NELEM(ENGINES))

/* ---- for the screen */
const char *synth_name(int e) { return ENGINES[e]->name; }
const char *synth_page(int e, int page) { return ENGINES[e]->page_title[page & 1]; }
int synth_presets(int e) { return ENGINES[e]->npresets; }
const char *synth_preset_name(int e, int p) { return ENGINES[e]->presets[p].name; }

static void params(track_t *T, const song_track_t *s) { /* song.track -> Felucca's p[] */
  for (int k = 0; k < 8; k++) {
    T->p[P_E0 + k] = s->e[k];
  }
  T->p[P_ATK] = s->atk;
  T->p[P_DEC] = s->dec;
  T->p[P_SUS] = s->sus;
  T->p[P_REL] = s->rel;
  T->p[P_FTYPE] = s->ftype;
  T->p[P_ROOT] = 0;
}

void synth_param(int t, int k, synth_param_t *out) {
  static track_t ui; /* an engine's parameter names can depend on its other parameters (its mode) */
  const engine_t *E = ENGINES[song.track[t].machine - M_ANALOG];
  const param_desc_t *d = 0;
  params(&ui, &song.track[t]);
  if (E->desc) {
    d = E->desc(&ui, (uint32_t)k);
  }
  if (!d) {
    d = &E->edit[k];
  }
  out->name = d->label;
  out->lo = d->min;
  out->hi = d->max;
  out->def = d->def;
  out->names = d->fmt == F_ENUM ? d->names : 0;
  out->semi = d->fmt == F_SEMI || d->min < 0;
}

void synth_load(int t, int p) {
  song_track_t *s = &song.track[t];
  int e = s->machine - M_ANALOG;
  if (!IS_ENGINE(s->machine) || p < 0 || p >= ENGINES[e]->npresets) {
    return;
  }
  const preset_t *pr = &ENGINES[e]->presets[p];
  for (int k = 0; k < 8; k++) {
    s->e[k] = pr->e[k];
  }
  s->atk = pr->env[0];
  s->dec = pr->env[1];
  s->sus = pr->env[2];
  s->rel = pr->env[3];
  s->fenv = pr->fenv;
  s->mono = pr->mono;
  s->ftype = 0;
  s->prog = (uint8_t)p;
}

/* ---- the voices */
static int8_t cur[NPART] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; /* the engine each track's voices are of */
static int32_t last_amp[NPART][NVOICE];
_Static_assert(NPART == 12, "cur[] starts at -1");

/* a voice's memory in each engine: ANALOG LOFI TRIO WHEEL NOISE PHASE VOICE need none */
static const uint16_t VOICE_MEM[ENGINES_N] = {[M_PHYS - M_ANALOG] = sizeof(phys_slot_t), [M_STRING - M_ANALOG] = STRING_LEN * 2, [M_SUPERSAW - M_ANALOG] = sizeof(ss_voice_t)};

/* room in the arena for track t's engine: the first gap that holds four voices, else three .. one */
static void memory(int t, int e) {
  uint32_t one = e < 0 ? 0 : VOICE_MEM[e];
  eng_mem[t] = 0;
  eng_voices[t] = NVOICE;
  for (int n = NVOICE; one && n > 0; n--) {
    uint32_t need = (one * (uint32_t)n + 3u) & ~3u, at = 0;
    for (int again = 1; again;) {
      again = 0;
      for (int o = 0; o < NPART; o++) {
        uint32_t lo = eng_mem[o] ? (uint32_t)(eng_mem[o] - arena) : 0, size = eng_mem[o] ? (VOICE_MEM[cur[o]] * eng_voices[o] + 3u) & ~3u : 0;
        if (size && at < lo + size && lo < at + need) {
          at = lo + size;
          again = 1;
        }
      }
    }
    if (at + need <= ARENA) {
      eng_mem[t] = arena + at;
      eng_voices[t] = (uint8_t)n;
      for (uint32_t k = 0; k < need; k++) {
        arena[at + k] = 0;
      }
      return;
    }
  }
  if (one) {
    eng_voices[t] = 0;
  }
}
int synth_memory(int t) { return !IS_ENGINE(song.track[t].machine) || cur[t] != song.track[t].machine - M_ANALOG || eng_voices[t]; }

static void voice_on(track_t *T, const engine_t *E, voice_t *v, int note, int vel) { /* as Felucca's */
  int sounding = v->active && v->stage != 0;
  uint32_t ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2];
  int32_t s[8];
  for (int k = 0; k < 8; k++) {
    s[k] = v->s[k];
  }
  v->note = (uint8_t)note;
  v->vel = (uint8_t)vel;
  v->gate = 1;
  v->active = 1;
  v->stage = 1;
  v->age = ++voice_age;
  v->pitch16 = v->pitch_cur = note * 16;
  v->fine = 0;
  if (!sounding) {
    v->env = v->env_out = 0;
  }
  E->note_on(T, v);
  if (sounding) { /* a retrigger keeps the phases and what the engine asks to keep */
    v->ph[0] = ph0;
    v->ph[1] = ph1;
    v->ph[2] = ph2;
    for (uint32_t k = 0; k < 8u; k++) {
      if (k != 2u && k != 3u && (E->keep >> k & 1u)) {
        v->s[k] = s[k];
      }
    }
  }
}

static void release(voice_t *v) {
  if (v->active && v->stage != 4) {
    v->gate = 0;
    v->stage = 3;
  }
}

void synths_on(int t, int note, int vel, int legato) {
  const song_track_t *s = &song.track[t];
  int e = s->machine - M_ANALOG;
  if (cur[t] != e || !eng_voices[t]) {
    return; /* (the track's first block sets the engine up) */
  }
  const engine_t *E = ENGINES[e];
  track_t *T = &trk[t];
  params(T, s);
  int pick = 0;
  voice_t *last = 0;
  for (int i = 0; i < eng_voices[t]; i++) {
    voice_t *v = &T->v[i];
    if (v->active && v->stage != 4 && (!last || v->age > last->age)) {
      last = v;
    }
  }
  if (!s->mono) { /* the same note, else a free voice, else one let go, else the oldest */
    for (int i = 0; i < eng_voices[t]; i++) {
      voice_t *v = &T->v[i], *p = &T->v[pick];
      if (v->active && v->note == note) {
        pick = i;
        break;
      }
      if (p->active && (!v->active || v->gate < p->gate || (v->gate == p->gate && v->age < p->age))) {
        pick = i;
      }
    }
  }
  voice_t *v = &T->v[pick];
  if (s->mono && legato && v->active && v->gate && v->stage != 4) { /* legato: there, with no new attack */
    v->note = (uint8_t)note;
    v->pitch16 = note * 16;
    v->vel = (uint8_t)vel;
    v->age = ++voice_age;
    if (!s->glide) {
      v->pitch_cur = v->pitch16;
    }
  } else {
    int from = last && s->glide ? last->pitch_cur : note * 16;
    voice_on(T, E, v, note, vel);
    v->pitch_cur = from;
  }
  hits[t]++;
}

void synths_off(int t, int note) {
  for (int i = 0; i < NVOICE; i++) {
    if (trk[t].v[i].note == note) {
      release(&trk[t].v[i]);
    }
  }
}

void synths_release(int t) {
  for (int i = 0; i < NVOICE; i++) {
    release(&trk[t].v[i]);
  }
}

void synths_kill(int t) { /* fades over a block */
  for (int i = 0; i < NVOICE; i++) {
    if (trk[t].v[i].active) {
      trk[t].v[i].gate = 0;
      trk[t].v[i].stage = 4;
    }
  }
}

void synths_voices(uint8_t *n) {
  for (int t = 0; t < NPART; t++) {
    for (int i = 0; i < NVOICE; i++) {
      n[t] += trk[t].v[i].active && trk[t].v[i].stage != 4;
    }
  }
}
static voice_t *victim(uint32_t *score) {
  voice_t *best = 0;
  *score = 0;
  for (int t = 0; t < NPART; t++) {
    for (int i = 0; i < NVOICE; i++) {
      voice_t *v = &trk[t].v[i];
      uint32_t s = (v->gate ? 0 : 1u << 30) + (voice_age - v->age) + 1u;
      if (v->active && v->stage != 4 && s > *score) {
        best = v, *score = s;
      }
    }
  }
  return best;
}
uint32_t synths_victim(void) {
  uint32_t s;
  victim(&s);
  return s;
}
int synths_steal(void) {
  uint32_t s;
  voice_t *v = victim(&s);
  for (int t = 0; v && t < NPART; t++) {
    if (v >= trk[t].v && v < trk[t].v + NVOICE) {
      v->gate = 0;
      v->stage = 4;
      return t;
    }
  }
  return 0;
}

/* one block of Felucca's ADSR; Q15 */
static int32_t env_tick(const track_t *T, voice_t *v) {
  const int16_t *p = T->p;
  int32_t sus = (int32_t)p[P_SUS] << 17;
  switch (v->stage) {
    case 1:
      v->env += (int32_t)ENV_LIN[p[P_ATK] & 127];
      if (v->env >= (1 << 24)) {
        v->env = 1 << 24;
        v->stage = 2;
      }
      break;
    case 2:
      v->env += mulq16(sus - v->env, ENV_EXP[p[P_DEC] & 127]);
      break;
    case 3:
      v->env -= mulq16(v->env, ENV_EXP[p[P_REL] & 127]);
      if (v->env < (1 << 12)) {
        v->env = 0;
        v->stage = 0;
        v->active = 0;
      }
      break;
    case 4: /* given way to another: this block fades it (synths_render ends it after) */
      v->env = 0;
      break;
    default:
      v->env = 0;
      break;
  }
  return v->env >> 9;
}

static uint32_t vib_ph[TRACKS];
#define VIB_INC 535693u /* 5.5 Hz a frame: 5.5 * 2^32 / 44100 */

int synths_render(int t, int32_t *out) {
  const uint32_t n = CTL;
  const song_track_t *s = &song.track[t];
  int e = IS_ENGINE(s->machine) ? s->machine - M_ANALOG : -1;
  track_t *T = &trk[t];
  if (e != cur[t]) { /* another engine: its voices start from nothing */
    for (int i = 0; i < NVOICE; i++) {
      voice_t *v = &T->v[i];
      uint8_t *b = (uint8_t *)v;
      for (uint32_t k = 0; k < sizeof *v; k++) {
        b[k] = 0;
      }
      last_amp[t][i] = 0;
    }
    memory(t, e);
    cur[t] = (int8_t)e;
  }
  int any = 0;
  for (int i = 0; i < NVOICE; i++) {
    any |= T->v[i].active;
  }
  if (e < 0 || !any) {
    return 0;
  }
  const engine_t *E = ENGINES[e];
  int wheel = clampi(cc_now[t][1] + touch_now[t], 0, 127);
  int32_t buf[CTL], tune = s->semi * 16 + bend_now[t] * (s->bend ? s->bend : 2) / 512;
  int32_t fine = s->cents; /* cents over the 1/16 semitones: in the phase step */
  if (wheel) {
    vib_ph[t] += VIB_INC * n;
    tune += sine(vib_ph[t]) * wheel >> 19;
  }
  params(T, s);
  if (E->block) {
    E->block(T);
  }
  for (uint32_t i = 0; i < n; i++) {
    buf[i] = 0;
  }
  for (int i = 0; i < NVOICE; i++) {
    voice_t *v = &T->v[i];
    if (!v->active) {
      continue;
    }
    int dying = v->stage == 4;
    int32_t a = env_tick(T, v);
    if (E->amp) {
      a = E->amp(T, v, a);
    }
    if (!v->active) {
      continue;
    }
    if (!a && !last_amp[t][i] && v->stage == 2) { /* held at a silent sustain: nothing to hear */
      continue;
    }
    if (v->pitch_cur != v->pitch16) { /* glide: SLIDE sets how fast */
      int32_t d = v->pitch16 - v->pitch_cur, st = (int32_t)(ENV_LIN[(s->glide ? s->glide : 40) & 127] >> 14);
      st = st < 1 ? 1 : st;
      v->pitch_cur += d > 0 ? (d < st ? d : st) : (-d < st ? d : -st);
    }
    vmod_t m;
    int32_t env = a;
    a = a * (v->vel > 110 ? 127 : v->vel) >> 7;
    m.pitch16 = clamp(v->pitch_cur + tune, 0, 2047);
    m.inc = pitch_inc((uint32_t)m.pitch16);
    m.inc += (uint32_t)(((int64_t)m.inc * (fine * 2422)) >> 22);
    m.fine = 0;
    m.amp0 = last_amp[t][i];
    m.amp1 = a;
    m.envq15 = env;
    m.cutoff = (env * s->fenv) >> 7;
    m.cutoff += (cc_now[t][74] - 64) / 2; /* the brightness controller */
    if (v->vel > 110) {                   /* an accent opens the filter with the envelope */
      m.cutoff += (env * 24) >> 7;
    }
    m.shape = 64 << 8;
    last_amp[t][i] = a;
    E->render(T, v, buf, n, &m);
    if (dying) {
      v->active = 0;
      v->stage = 0;
    }
  }
  int32_t ex = (cc_now[t][11] + 1) * 256;
  for (uint32_t i = 0; i < n; i++) {
    out[i] += mul15(buf[i], ex);
  }
  return 1;
}
