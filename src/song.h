/* fomaseq: what the screen (main.c), the sound (engine.c, sampler.c, dx7.c, drums.c, synths.c, fx.c) and the timeline
 * (seq.c) share. */
#ifndef SONG_H
#define SONG_H
#include "fm1.h"

#define TRACKS 12
#define BUSES 4 /* shared effects busses; the master is one more, after them */
#define MASTER BUSES
#define SLOTS 2  /* effects in a bus, one into the next */
#define CLIPS 64 /* clip 0 is none */
#define PLACES 192
#define EVENTS 2480
#define PPQ 96 /* ticks a beat */
#define SONG_VERSION 1

/* ---- a track plays one machine */
enum { M_SAMPLER, /* an instrument of the bank (SFZ), or a kit of fomajam's */
       M_DX7,
       M_ANALOG, /* the synth engines (synths.c): Felucca's, STRING and SUPERSAW */
       M_LOFI,
       M_TRIO,
       M_WHEEL,
       M_NOISE,
       M_PHASE,
       M_VOICE,
       M_PHYS,
       M_STRING,
       M_SUPERSAW,
       M_808, /* the modeled drum machines (drums.c) */
       M_909,
       M_SDS,
       M_CR78,
       M_MIDI, /* its notes go out */
       MACHINES };
#define IS_ENGINE(m) ((m) >= M_ANALOG && (m) <= M_SUPERSAW)
#define IS_DRUMS(m) ((m) >= M_808 && (m) <= M_CR78)

#define DX_BYTES 156 /* a DX7 voice, unpacked as its single-voice SysEx has it (155), and the operators switched on */

typedef struct {
  uint8_t machine, prog; /* prog: the instrument, the DX7 voice or the preset it has (0: the first) */
  uint8_t level, pan;    /* pan: 64 the middle */
  uint8_t send[BUSES];
  uint8_t out; /* where its sound goes: 0 the master, 1.. a bus */
  uint8_t mono, glide;
  int8_t semi, cents;
  uint8_t bend;               /* the pitch bend's range in semitones (0: the machine's own) */
  int8_t e[8];                /* a synth engine's parameters, a drum machine's (TUNE DECAY TONE EXTRA), the sampler's
                               * and the DX7's quick ones (offsets) */
  uint8_t atk, dec, sus, rel; /* a synth engine's envelope */
  int8_t fenv;                /* and how far it sweeps the filter */
  uint8_t ftype;              /* ANALOG's filter */
  uint8_t mch, rxch;          /* MIDI: the channel it sends on (0..15), the one that plays it (0 none, else 1 + it) */
  uint8_t cc[4], ccn[4];      /* a MIDI track's controllers */
  uint8_t spare[8];
  uint8_t data[DX_BYTES]; /* DX7: its voice; the sampler: the instrument's name (so another bank finds it) */
} track_t;

/* ---- the busses. A bus takes what tracks and other busses send it, through its effects, to the master and to other
 * busses (to one before it, or a ring of them, too: that comes a block later) */
typedef struct {
  uint8_t type[SLOTS]; /* FX_* */
  uint8_t p[SLOTS][4];
  uint8_t level, pan;
  uint8_t out; /* 0 the master, 1.. a bus, 0xFF nowhere */
  uint8_t send[BUSES];
  uint8_t mute;
} bus_t;

/* ---- the timeline: clips (loops of notes) placed on tracks. Every place that plays a clip plays the same one */
typedef struct {
  uint16_t at;  /* ticks from the clip's start; a clip's events are in order */
  uint8_t note; /* 0..127 a note; 128 + a parameter (AUTO_*) */
  uint8_t vel;  /* its velocity; a parameter's value 0..127 of its range */
  uint16_t len; /* ticks; a parameter: how long it takes to get there (0 at once) */
} event_t;

typedef struct {
  uint16_t first, count; /* its events, in song.event (clips follow each other there, in their order) */
  uint16_t len;          /* beats; 0: the clip is not used */
  uint16_t spare;
} clip_t;

typedef struct {
  uint16_t at, len; /* beats; a len longer than the clip loops it */
  uint8_t clip, track;
  int8_t semi;    /* transposed */
  uint8_t offset; /* beats into the clip it starts */
} place_t;

typedef struct {
  uint8_t version, theme, lights, clock; /* clock: 1 sends MIDI clock */
  uint16_t bpm10, swing;                 /* BPM x 10; swing 0..100 */
  uint16_t loop_at, loop_len;            /* beats */
  uint16_t mute, solo;                   /* bit t: track t */
  uint8_t loop, beats;                   /* beats: in a bar */
  uint8_t quant;                         /* what recording rounds to: QUANT[] */
  uint8_t click;                         /* the metronome: 0 off, 1 recording, 2 playing */
  uint8_t sync, midiin, selch, ccout;    /* as fomajam's: MIDI clock followed; MIDI in from; the selected track's channel */
  uint16_t events, places;               /* how many are used */
  uint8_t cart_on;
  uint8_t spare[7];
  track_t track[TRACKS];
  bus_t bus[BUSES + 1];
  clip_t clip[CLIPS];
  place_t place[PLACES];
  event_t event[EVENTS];
  uint8_t cartridge[4096]; /* the last 32-voice DX7 bank that came by SysEx (cart_on: one did) */
} song_t;
_Static_assert(sizeof(song_t) <= SETTINGS_MAX, "the song must fit the settings");

extern song_t song;                /* written by loop() (and by audio(): automation) */
extern volatile uint8_t song_lock; /* loop() is moving events, clips or places: audio() leaves them for a block */

/* ---- parameters: everything a knob, an automation event or a MIDI controller can move. 0..127 of these are what
 * automation can (event_t.note - 128) */
enum {
  P_E0, /* the machine's own eight */
  P_E7 = P_E0 + 7,
  P_ATK,
  P_DEC,
  P_SUS,
  P_REL,
  P_FENV,
  P_FTYPE,
  P_LEVEL,
  P_PAN,
  P_SEND1,
  P_SEND2,
  P_SEND3,
  P_SEND4,
  P_GLIDE,
  P_SEMI,
  P_CENTS,
  P_CC1,
  P_CC2,
  P_CC3,
  P_CC4,
  P_TRACK_AUTO,         /* the track's end here */
  P_MOD = P_TRACK_AUTO, /* controllers into the machine: the mod wheel, pitch bend, expression (CC 11), CC 74 */
  P_BEND,
  P_EXPR,
  P_BRIGHT,
  P_BUS = 40, /* bus b's from P_BUS + b * P_BUS_N: its effects' 2 x 4, then level and pan (the master is bus BUSES) */
  P_BUS_N = 10,
  P_TEMPO = P_BUS + (BUSES + 1) * P_BUS_N, /* 90 */
  AUTOS,
  /* and what it can't */
  P_MACHINE = 128,
  P_PROG,
  P_OUT,
  P_MONO,
  P_BENDR,
  P_MCH,
  P_RXCH,
  P_CCN1,
  P_CCN2,
  P_CCN3,
  P_CCN4,
  P_MUTE,
  P_SOLO,
  P_SWING,
  P_BEATS,
  P_THEME,
  P_LIGHTS,
  P_CLOCK,
  P_SYNC,
  P_MIDIIN,
  P_SELCH,
  P_CLICK,
  P_QUANT,
  P_LOOP,
  P_LOOP_AT,
  P_LOOP_LEN,
  P_BUS_TYPE = 160,                              /* + b * 2 + slot */
  P_BUS_SEND = P_BUS_TYPE + (BUSES + 1) * SLOTS, /* + b * 4 + to */
  P_BUS_OUT = P_BUS_SEND + (BUSES + 1) * BUSES,  /* + b */
  P_BUS_MUTE = P_BUS_OUT + BUSES + 1,            /* + b */
  P_DX = 256,                                    /* the DX7 voice's bytes, as its SysEx numbers them */
  P_NONE = 1000
};
int param_get(int t, int id);
void param_set(int t, int id, int v); /* (clamped to its range) */
void param_range(int t, int id, int *lo, int *hi);
const char *param_name(int t, int id);
void param_text(int t, int id, int v, char *out); /* up to 7 characters */
int param_scaled(int t, int id, int v7);          /* 0..127 -> its range */
int param_to7(int t, int id, int v);              /* and back */

/* ---- the engine (engine.c) */
extern volatile uint8_t playing, recording;
extern volatile uint32_t play_tick; /* where it is (or stopped) */
extern volatile uint8_t cpu_load, cpu_peak, voices_now;
extern volatile uint16_t hits[TRACKS]; /* counts each sound started, for the screen */
#define SCOPE_LEN 512
extern int16_t scope[SCOPE_LEN];
extern volatile uint32_t scope_at;
extern volatile uint16_t meter[TRACKS + BUSES + 1]; /* peaks, Q15, falling */
void engine_play(uint32_t tick);                    /* from there */
void engine_stop(void);
void engine_seek(uint32_t tick);
void live_on(int t, int note, int vel);
void live_off(int t, int note);
void live_cc(int t, int cc, int v);      /* 0..127; the sustain pedal, the mod wheel, what the sampler's opcodes listen to */
void live_bend(int t, int bend);         /* -8192..8191 */
void live_touch(int t, int note, int v); /* aftertouch: of a note, or (-1) the channel */
void live_reset(int t);                  /* another sound on it: what sounds goes at once */
void midi_out(int status, int d1, int d2);
/* what the machines read */
extern uint8_t cc_now[TRACKS][128];
extern int16_t bend_now[TRACKS];  /* -8192..8191 */
extern uint8_t touch_now[TRACKS]; /* channel aftertouch */
extern uint8_t cc_gen[TRACKS];    /* moves when one of them does */
uint32_t song_bpm10(void);        /* the tempo now (the song's, or the clock's coming in) */
uint32_t beat_frames(void);

/* ---- the machines: each voice that starts takes the next age. Rendering adds n (CTL) frames to a stereo pair, and
 * what a voice sends the busses itself (SFZ effect1, effect2) to fx */
#define CTL 32
typedef struct {
  int32_t l[CTL], r[CTL];
} stereo_t;
extern uint32_t voice_age;

void sampler_on(int t, int note, int vel, int legato);
void sampler_off(int t, int note);
void sampler_release(int t);
void sampler_kill(int t);
void sampler_rebind(int t); /* its controllers have been reset */
void sampler_cc(int t, int cc, int was, int now);
/* (these four: whether anything sounded; if not, they left out as it was) */
int sampler_render(int t, stereo_t *out, stereo_t *fx);
void sampler_voices(uint8_t *n); /* adds each track's to n[track] (but those that are fading out) */
uint32_t sampler_victim(void);   /* how much its best voice to lose is (0 none) */
int sampler_steal(void);         /* and lose it: fade it out. Its track */

void dx7_on(int t, int note, int vel, int legato);
void dx7_off(int t, int note);
void dx7_release(int t);
void dx7_kill(int t);
int dx7_render(int t, stereo_t *out);
void dx7_voices(uint8_t *n);
uint32_t dx7_victim(void);
int dx7_steal(void);

void synths_on(int t, int note, int vel, int legato);
void synths_off(int t, int note);
void synths_release(int t);
void synths_kill(int t);
int synths_render(int t, int32_t *out);
void synths_voices(uint8_t *n);
uint32_t synths_victim(void);
int synths_steal(void);

void drums_on(int t, int note, int vel);
void drums_kill(int t);
int drums_render(int t, int32_t *out);

/* ---- for the screen: machines and what they have */
typedef struct {
  const char *name;
  const char *const *names; /* the values' names, or 0 */
  int16_t lo, hi, def;
  uint8_t semi; /* 1: shown with its sign */
} synth_param_t;
const char *synth_name(int e); /* e: machine - M_ANALOG */
const char *synth_page(int e, int page);
void synth_param(int t, int k, synth_param_t *out);
int synth_presets(int e);
const char *synth_preset_name(int e, int p);
void synth_load(int t, int p);
int synth_memory(int t);         /* 0: the engine has no memory left to play in (too many PHYS and STRING tracks) */
const char *drum_name(int note); /* "BD", or 0: no drum there */
int drum_note(int i);            /* the General MIDI note of the i-th drum (key), -1 past the last */

/* ---- the bank (bank.c): what the store holds */
#include "fsbank.h"
void bank_open(void);
void bank_close(void);            /* it's about to be rewritten */
extern volatile uint8_t bank_gen; /* moves when another one is there */
int bank_insts(void);
const char *bank_inst_name(int i);
int bank_inst_kit(int i);
int bank_find(const char *name); /* -1: none */
const fsb_inst_t *bank_inst(int i);
const fsb_region_t *bank_region(int i);
const fsb_op_t *bank_op(uint32_t i);
const fsb_smp_t *bank_sample(int i);
const uint8_t *bank_data(void);
int bank_voices(void);    /* DX7 voices: the built-in ones, the cartridge (32, once one came by SysEx), the bank's */
int bank_cartridge(void); /* the first of the cartridge's */
int bank_voice(int i, uint8_t vced[DX_BYTES]);
void bank_voice_name(int i, char out[11]);
void bank_kit_name(int inst, int note, char out[8]); /* a kit's sample on a key */
void dx7_unpack(const uint8_t *vmem, uint8_t vced[DX_BYTES]);
void dx7_pack(const uint8_t vced[DX_BYTES], uint8_t *vmem);
int dx7_carriers(int alg);
int dx7_valid(const uint8_t vced[DX_BYTES]); /* clamps it; 0 if it was nothing like a voice */

/* ---- the effects (fx.c) */
enum { FX_OFF,
       FX_DELAY,
       FX_REVERB,
       FX_CHORUS,
       FX_FLANGER,
       FX_PHASER,
       FX_FILTER,
       FX_DRIVE,
       FX_CRUSH,
       FX_EQ,
       FX_COMP,
       FX_DUCK,
       FX_TREM,
       FX_RING,
       FXS };
extern const char *const FX_NAME[FXS];
extern const char *const FX_PARAM[FXS][4];
extern const uint8_t FX_DEFAULT[FXS][4];
extern const char *const DRIVE_NAME[];
#define DRIVES 9
void fx_run(int bus, int slot, stereo_t *x);
int fx_awake(int bus);            /* 0: with nothing going in, nothing would come out */
extern int32_t fx_key[TRACKS];    /* how loud each track is, Q15, for DUCK */
int fx_memory(int bus, int slot); /* 0: it wants memory there is none left of */

/* ---- the timeline (seq.c). The editing is loop()'s */
extern const uint8_t QUANT[];
extern const char *const QUANT_NAME[];
#define QUANTS 9
void song_new(void);     /* an empty song */
void song_demo(void);    /* the one it starts with */
int song_check(void);    /* a song from outside: 1 when it's good (its small faults are set right) */
int clip_new(int beats); /* 0: none left */
int clip_copy(int c);
void clip_free_unused(void);
void clip_length(int c, int beats);
void clip_clear(int c);
int event_add(int c, int at, int note, int vel, int len); /* its index, -1 when full */
void event_delete(int i);
int event_move(int i, int at);
int event_find(int c, int at, int width, int note); /* the first of note (-1 any) starting in at .. at + width - 1 */
int place_at(int t, int beat);                      /* the place on track t at beat, -1 none */
int place_add(int t, int beat, int len, int clip);
void place_delete(int i);
uint32_t song_end(void); /* beats */
/* and what audio() asks */
void seq_tick(uint32_t tick); /* plays what falls on it (engine_note, engine_auto) */
void engine_note(int t, int note, int vel, uint32_t ticks);
void engine_auto(int t, int id, int v7, uint32_t ticks);
void seq_skip(int t, int note); /* just recorded, it sounds already: not again this once */

static inline __attribute__((always_inline)) int32_t clampi(int32_t v, int32_t lo, int32_t hi) { /* (one after the other: 2 cycles; as one ?: 25) */
  v = v < hi ? v : hi;
  return v > lo ? v : lo;
}
static inline __attribute__((always_inline)) int32_t mul15(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 15); }
#endif
