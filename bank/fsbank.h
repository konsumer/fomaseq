/* SPDX-License-Identifier: GPL-3.0-only */
/* fomaseq's bank: what the store holds (platform/src/share.c block 1): sampler instruments (everything an SFZ file says
 * that the sampler plays), their samples, and DX7 voices. The firmware (src/bank.c, src/sampler.c) reads it where it is
 * in flash; fsbank.c makes it, on the page (bank/wasm.c), on a computer (bank/cli.c) or in another helper (fm1buddy).
 *
 * All numbers are little-endian, every table is 4-byte aligned, and the tables follow each other in this order:
 *   fsb_head_t                    the counts
 *   fsb_inst_t  [insts]           an instrument: its name, its regions
 *   fsb_region_t[regions]         a region: its keys and velocities, its sample, its opcodes
 *   fsb_op_t    [ops]             the regions' opcodes
 *   fsb_smp_t   [samples]         the samples
 *   128 bytes   [voices]          DX7 voices, as in a 32-voice SysEx bank (packed)
 *   the samples' data             at fsb_smp_t.data, from the bank's start
 *
 * A region says only what differs from the SFZ defaults (FSB_DEFAULT). An opcode the firmware doesn't know is skipped, so
 * a newer bank still plays. An opcode is set, or modulated: src FSB_SET sets the value, any other src adds val times
 * the source (0 .. 1; pitch bend -1 .. 1): SFZ's cutoff_cc74=2400 is {FSB_CUTOFF, 74, 2400}. */
#ifndef FSBANK_H
#define FSBANK_H
#include <stdint.h>

#define FSB_MAGIC 0x31425346u /* "FSB1" */
#define FSB_NAME 12
#define FSB_KEYFRAME 1024u /* ADPCM: the decoder's state every so many samples (for offsets) */

typedef struct {
  uint32_t magic, size; /* size: the whole bank */
  uint16_t insts, regions, samples, voices;
  uint32_t ops, zero;
} fsb_head_t; /* 24 */

typedef struct {
  char name[FSB_NAME]; /* A-Z 0-9 and space, 0 after */
  uint16_t first, regions;
  uint8_t kit;          /* 1: a drum kit or one sample a key (the screen shows it as keys, not notes) */
  uint8_t sw;           /* the keyswitch it starts on (sw_default), 0xFF none */
  uint8_t sw_lo, sw_hi; /* keyswitches (sw_lokey..sw_hikey): these keys pick, they don't sound; lo > hi: none */
} fsb_inst_t;           /* 20 */

typedef struct {
  uint8_t lokey, hikey, lovel, hivel;
  uint16_t sample; /* an index, or FSB_GEN_* */
  uint16_t ops;
  uint32_t first; /* its first opcode */
} fsb_region_t;   /* 12 */

typedef struct {
  uint8_t id, src;
  int16_t val;
} fsb_op_t; /* 4 */

typedef struct {
  uint32_t data, len;       /* where; how many samples */
  uint32_t rate;            /* Hz, Q8 */
  uint32_t loop0, loop1;    /* the loop: its first sample, and the one after its last (0 0: none) */
  uint32_t frames;          /* ADPCM: where its keyframes are (fsb_key_t, one every FSB_KEYFRAME samples), 0 none */
  uint8_t fmt, idx0;        /* FSB_ADPCM or FSB_PCM16; the ADPCM step index it starts at */
  int16_t pred0;            /* and its predictor */
  uint8_t loop_idx, center; /* the state at loop0 (after decoding sample loop0 - 1); the .wav's own root key */
  int16_t loop_pred;
} fsb_smp_t; /* 32 */

typedef struct {
  int16_t pred;
  uint8_t idx, zero;
} fsb_key_t;

enum { FSB_ADPCM, /* IMA, 4 bits each, the first in the low nibble (as fomajam's kits) */
       FSB_PCM16 };

/* sample=*sine and so on */
enum { FSB_GEN = 0xFFF0,
       FSB_GEN_SILENCE = FSB_GEN,
       FSB_GEN_SINE,
       FSB_GEN_SAW,
       FSB_GEN_SQUARE,
       FSB_GEN_TRIANGLE,
       FSB_GEN_NOISE };

/* where a modulation comes from: 0..127 a MIDI controller, or */
#define FSB_SRC_BEND 128
#define FSB_SRC_CHANAFT 129
#define FSB_SRC_POLYAFT 130
#define FSB_SRC_VEL 131 /* the note's velocity (ampeg_vel2attack, eq1_vel2gain ..) */
#define FSB_SET 255

/* times are in ms up to 16383, then 16383 + tens of ms (up to ~180 s) */
static inline int32_t fsb_ms(int32_t v) { return v <= 16383 ? v : 16383 + (v - 16383) * 10; }

/* the opcodes. Those before FSB_GATES are values the sampler keeps; the rest decide if a region plays */
enum {
  /* pitch: cents */
  FSB_KEYCENTER, /* a key */
  FSB_KEYTRACK,  /* cents a key */
  FSB_TUNE,      /* transpose and tune */
  FSB_PITCH_VEL,
  FSB_PITCH_RANDOM,
  FSB_BEND_UP,
  FSB_BEND_DOWN,
  /* level: volumes 1/100 dB, percents 1/10 */
  FSB_VOLUME,
  FSB_AMPLITUDE,
  FSB_PAN,
  FSB_WIDTH,
  FSB_POSITION,
  FSB_AMP_KEYTRACK,
  FSB_AMP_KEYCENTER,
  FSB_AMP_VELTRACK,
  FSB_AMP_RANDOM,
  FSB_RT_DECAY, /* 1/100 dB a second */
  FSB_FX1,
  FSB_FX2,
  /* the sample */
  FSB_OFFSET, /* samples / 4 */
  FSB_OFFSET_RANDOM,
  FSB_LOOP, /* FSB_LOOP_* */
  FSB_COUNT,
  FSB_DELAY, /* ms */
  FSB_DELAY_RANDOM,
  FSB_SYNC_BEATS, /* 1/100 beat */
  FSB_SYNC_OFFSET,
  /* the filters: a cutoff is cents above MIDI note 0 (8.1758 Hz), a resonance 1/10 dB */
  FSB_FIL_TYPE, /* FSB_FIL_* */
  FSB_CUTOFF,
  FSB_RESONANCE,
  FSB_FIL_KEYTRACK,
  FSB_FIL_KEYCENTER,
  FSB_FIL_VELTRACK,
  FSB_FIL_RANDOM,
  FSB_FIL2_TYPE,
  FSB_CUTOFF2,
  FSB_RESONANCE2,
  /* the envelopes: amplitude, filter, pitch, eight each in this order (times ms, levels 1/10 %, depths cents) */
  FSB_AEG_START,
  FSB_AEG_DELAY,
  FSB_AEG_ATTACK,
  FSB_AEG_HOLD,
  FSB_AEG_DECAY,
  FSB_AEG_SUSTAIN,
  FSB_AEG_RELEASE,
  FSB_AEG_DEPTH, /* (not used) */
  FSB_FEG_START,
  FSB_FEG_DEPTH = FSB_FEG_START + 7,
  FSB_PEG_START,
  FSB_PEG_DEPTH = FSB_PEG_START + 7,
  /* the LFOs: amplitude, filter, pitch, four each (ms, ms, 1/100 Hz, cents or 1/100 dB) */
  FSB_ALFO_DELAY,
  FSB_ALFO_FADE,
  FSB_ALFO_FREQ,
  FSB_ALFO_DEPTH,
  FSB_FLFO_DELAY,
  FSB_FLFO_DEPTH = FSB_FLFO_DELAY + 3,
  FSB_PLFO_DELAY,
  FSB_PLFO_DEPTH = FSB_PLFO_DELAY + 3,
  /* the equalizer: three bands of frequency (cents, as a cutoff), width (1/100 octave), gain (1/100 dB) */
  FSB_EQ1_FREQ,
  FSB_EQ1_BW,
  FSB_EQ1_GAIN,
  FSB_EQ2_FREQ,
  FSB_EQ2_BW,
  FSB_EQ2_GAIN,
  FSB_EQ3_FREQ,
  FSB_EQ3_BW,
  FSB_EQ3_GAIN,
  FSB_GLIDE_, /* (spare) */
  /* its place among the others */
  FSB_GROUP,
  FSB_OFF_BY,
  FSB_OFF_MODE, /* 0 fast, 1 normal, 2 time */
  FSB_OFF_TIME,
  FSB_POLYPHONY,      /* in its group */
  FSB_NOTE_POLYPHONY, /* of the same key */
  FSB_SUSTAIN_SW,     /* 0: the pedal doesn't hold it */
  FSB_VALUES,

  /* crossfades: val is where it starts, the next opcode (the same id + 1) where it ends */
  FSB_XFIN_LOKEY = 100,
  FSB_XFIN_HIKEY,
  FSB_XFOUT_LOKEY,
  FSB_XFOUT_HIKEY,
  FSB_XFIN_LOVEL,
  FSB_XFIN_HIVEL,
  FSB_XFOUT_LOVEL,
  FSB_XFOUT_HIVEL,
  FSB_XFIN_LOCC, /* src: the controller */
  FSB_XFIN_HICC,
  FSB_XFOUT_LOCC,
  FSB_XFOUT_HICC,
  FSB_XF_CURVE, /* bit 0 key, 1 velocity, 2 cc: 1 gain (linear), 0 power */
  FSB_VELCURVE, /* src: a velocity, val: its amplitude, Q15 (amp_velcurve_N) */

  FSB_GATES = 128,
  FSB_TRIGGER = FSB_GATES, /* FSB_TRIG_* */
  FSB_SEQ_LENGTH,
  FSB_SEQ_POSITION,
  FSB_LORAND, /* Q15 */
  FSB_HIRAND,
  FSB_LOCC, /* src: the controller */
  FSB_HICC,
  FSB_LOBEND, /* / 4 */
  FSB_HIBEND,
  FSB_LOCHANAFT,
  FSB_HICHANAFT,
  FSB_LOPOLYAFT,
  FSB_HIPOLYAFT,
  FSB_LOBPM, /* 1/10 */
  FSB_HIBPM,
  FSB_SW_LAST, /* the last keyswitch pressed is this */
  FSB_SW_DOWN, /* this key is held */
  FSB_SW_UP,
  FSB_SW_PREVIOUS, /* the note before was this */
  FSB_SW_VEL,      /* 1: the velocity of the note before */
  FSB_ON_LOCC,     /* a controller coming into this range plays it (src) */
  FSB_ON_HICC,
  FSB_SET_CC /* in a region nothing plays: controller src starts at this */
};

enum { FSB_LOOP_NONE,
       FSB_LOOP_ONE_SHOT,
       FSB_LOOP_CONTINUOUS,
       FSB_LOOP_SUSTAIN,
       FSB_LOOP_SAMPLE /* what the sample says: a loop if it has one */ };
enum { FSB_TRIG_ATTACK,
       FSB_TRIG_RELEASE,
       FSB_TRIG_FIRST,
       FSB_TRIG_LEGATO,
       FSB_TRIG_RELEASE_KEY };
enum { FSB_FIL_NONE,
       FSB_FIL_LPF1,
       FSB_FIL_HPF1,
       FSB_FIL_LPF2,
       FSB_FIL_HPF2,
       FSB_FIL_BPF2,
       FSB_FIL_BRF2,
       FSB_FIL_LPF4,
       FSB_FIL_HPF4,
       FSB_FIL_LPF6,
       FSB_FIL_HPF6,
       FSB_FIL_PKF2,
       FSB_FIL_BPF1,
       FSB_FIL_BRF1,
       FSB_FIL_APF1,
       FSB_FIL_LSH,
       FSB_FIL_HSH };

/* the values an SFZ region starts with: {id, value}, the rest 0 */
#define FSB_DEFAULTS                                                                                          \
  {FSB_KEYCENTER, 60}, {FSB_KEYTRACK, 100}, {FSB_BEND_UP, 200}, {FSB_BEND_DOWN, -200}, {FSB_AMPLITUDE, 1000}, \
      {FSB_WIDTH, 1000}, {FSB_AMP_KEYCENTER, 60}, {FSB_AMP_VELTRACK, 1000}, {FSB_LOOP, FSB_LOOP_SAMPLE},      \
      {FSB_CUTOFF, 13500}, {FSB_CUTOFF2, 13500}, {FSB_FIL_KEYCENTER, 60}, {FSB_AEG_SUSTAIN, 1000},            \
      {FSB_FEG_START + 5, 1000}, {FSB_PEG_START + 5, 1000}, {FSB_EQ1_FREQ, 3135}, {FSB_EQ1_BW, 100},          \
      {FSB_EQ2_FREQ, 7121}, {FSB_EQ2_BW, 100}, {FSB_EQ3_FREQ, 11107}, {FSB_EQ3_BW, 100}, {FSB_SUSTAIN_SW, 1}, \
  { FSB_OFF_TIME, 6 }

#endif
