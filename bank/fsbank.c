/* SPDX-License-Identifier: GPL-3.0-only */
/* Makes fomaseq's bank (fsbank.h) from SFZ text, the samples it names and DX7 SysEx. One file, no libc, no files of its
 * own: it runs on the page (wasm.c), on a computer (cli.c) and in a helper with memory to spare (fm1buddy). See make.h
 * for how to use it. (This is not firmware: floats are fine here.) */
#include "make.h"

/* ---- what a C library would have had */
static void copy(void *d, const void *s, uint32_t n) {
  uint8_t *a = d;
  const uint8_t *b = s;
  while (n--) {
    *a++ = *b++;
  }
}
static void zero(void *d, uint32_t n) {
  uint8_t *a = d;
  while (n--) {
    *a++ = 0;
  }
}
static int slen(const char *s) {
  int n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}
static int same(const char *a, const char *b) {
  while (*a && *a == *b) {
    a++, b++;
  }
  return *a == *b;
}
static int starts(const char *s, const char *with) {
  while (*with) {
    if (*s++ != *with++) {
      return 0;
    }
  }
  return 1;
}
static double fl(double x) {
  double i = (double)(int64_t)x;
  return i > x ? i - 1 : i;
}
static double lg2(double x) {
  double n = 0;
  if (x <= 0) {
    return -100;
  }
  while (x >= 2) {
    x /= 2, n++;
  }
  while (x < 1) {
    x *= 2, n--;
  }
  double u = (x - 1) / (x + 1), s = 0, t = u;
  for (int k = 1; k < 40; k += 2) {
    s += t / k;
    t *= u * u;
  }
  return n + s * 2 / 0.693147180559945;
}
static double sn(double x) { /* sin(pi x) */
  x -= 2 * fl(x / 2 + 0.5);
  double a = x * 3.14159265358979, t = a, s = a;
  for (int k = 1; k < 12; k++) {
    t *= -a * a / (2 * k * (2 * k + 1));
    s += t;
  }
  return s;
}
static int32_t rnd(double x) { return (int32_t)fl(x + 0.5); }
static int32_t lim(double v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi
                                                                                   : rnd(v); }

/* ---- what is being made */
#define MAX_INST 64
#define MAX_TEXT 512 /* opcodes in force at once */
typedef struct {
  int32_t val;
  int32_t next; /* the region's next opcode, -1 */
  uint8_t id, src;
} op_t;
typedef struct {
  int16_t inst, sample, gen;                               /* sample: -1 with a generator */
  uint8_t lokey, hikey, lovel, hivel, center_auto, stereo; /* stereo: 1 the left, 2 the right */
  int32_t ops, n;
} reg_t;
typedef struct {
  const char *path;
  int32_t end, loop0, loop1; /* from the opcodes, in the file's frames; -1 not said */
  int32_t start;             /* what is before it no region plays (a slice of a long file): it's left out */
  uint8_t reverse, looped, tail, channel, state;
  double fade;           /* loop_crossfade, seconds */
  uint32_t rate, frames; /* the file's */
  int32_t f_loop0, f_loop1;
  int8_t root;
  uint8_t channels;
  int16_t other;               /* the right side of it */
  uint32_t len, l0, l1, bytes; /* in the bank */
  double out_rate, ratio;
  uint8_t fmt, faded;
  fsb_smp_t s;
} smp_t;
typedef struct {
  const char *name, *value;
} text_t;

struct fsb {
  uint8_t *mem;
  uint32_t size, lo, hi; /* what's given out: from the bottom to stay, from the top for a while */
  int fail;
  fsb_inst_t inst[MAX_INST];
  int insts;
  reg_t *reg;
  op_t *op;
  smp_t *smp;
  int regs, max_regs, ops, max_ops, smps, max_smps;
  uint8_t *voice;
  int voices;
  char log[2048];
  int log_n;
  uint8_t *out;
  uint32_t out_n, capacity;
  int stereo, planned;
  /* the parser */
  text_t text[5][MAX_TEXT]; /* control, global, master, group, region */
  int texts[5];
  int note_offset;
  const char *default_path, *dir;
  int set_cc[128], sets;
  struct {
    const char *name, *value;
  } def[128];
  int defs;
};

static void *take(fsb_t *b, uint32_t n) {
  n = (n + 7u) & ~7u;
  if (b->fail || n > b->hi - b->lo) {
    b->fail = 1;
    return 0;
  }
  void *p = b->mem + b->lo;
  b->lo += n;
  zero(p, n);
  return p;
}

static void say(fsb_t *b, const char *what, const char *name) { /* one line in the log, once */
  char line[96];
  int n = 0;
  for (; *what && n < 60; n++) {
    line[n] = *what++;
  }
  for (; *name && n < 94; n++) {
    line[n] = *name++;
  }
  line[n++] = '\n';
  for (int i = 0; i + n <= b->log_n; i++) {
    int k = 0;
    while (k < n && b->log[i + k] == line[k]) {
      k++;
    }
    if (k == n && (!i || b->log[i - 1] == '\n')) {
      return;
    }
  }
  if (b->log_n + n < (int)sizeof b->log) {
    copy(b->log + b->log_n, line, (uint32_t)n);
    b->log_n += n;
    b->log[b->log_n] = 0;
  }
}

static const char *joined(fsb_t *b, const char *dir, const char *name) {
  int n = slen(dir), m = slen(name);
  char *p = take(b, (uint32_t)(n + m + 1));
  if (!p) {
    return "";
  }
  copy(p, dir, (uint32_t)n);
  copy(p + n, name, (uint32_t)m);
  for (int i = 0; i < n + m; i++) {
    p[i] = p[i] == '\\' ? '/' : p[i];
  }
  return p;
}

fsb_t *fsb_new(void *mem, uint32_t size) {
  uint32_t at = (uint32_t)((8u - ((uintptr_t)mem & 7u)) & 7u);
  fsb_t *b = (fsb_t *)((uint8_t *)mem + at);
  if (size < at + sizeof *b + 65536u) {
    return 0;
  }
  zero(b, sizeof *b);
  b->mem = (uint8_t *)mem + at;
  b->size = b->hi = (size - at) & ~7u;
  b->lo = (sizeof *b + 7u) & ~7u;
  uint32_t room = b->size - b->lo;
  b->max_regs = (int)(room / 4u / sizeof(reg_t));
  b->max_regs = b->max_regs > 8000 ? 8000 : b->max_regs;
  b->max_ops = b->max_regs * 10;
  b->max_ops = (uint32_t)b->max_ops > room / 6u / sizeof(op_t) ? (int)(room / 6u / sizeof(op_t)) : b->max_ops;
  b->max_smps = (int)(room / 8u / sizeof(smp_t));
  b->max_smps = b->max_smps > 2000 ? 2000 : b->max_smps;
  b->reg = take(b, (uint32_t)b->max_regs * sizeof(reg_t));
  b->op = take(b, (uint32_t)b->max_ops * sizeof(op_t));
  b->smp = take(b, (uint32_t)b->max_smps * sizeof(smp_t));
  b->voice = take(b, 128u * 128u);
  b->dir = "";
  return b->fail ? 0 : b;
}
void fsb_dir(fsb_t *b, const char *dir) { b->dir = joined(b, dir, ""); }
const char *fsb_log(const fsb_t *b) { return b->log; }

/* ---- numbers out of text */
static int digit(char c) { return c >= '0' && c <= '9'; }
static double number(const char *s) {
  double v = 0, f = 1;
  int neg = *s == '-';
  s += *s == '-' || *s == '+';
  while (digit(*s)) {
    v = v * 10 + (*s++ - '0');
  }
  if (*s == '.') {
    for (s++; digit(*s); s++) {
      f /= 10;
      v += (*s - '0') * f;
    }
  }
  if ((*s == 'e' || *s == 'E') && (digit(s[1]) || s[1] == '-')) {
    int e = (int)number(s + 1);
    e = e > 30 ? 30 : e < -30 ? -30
                              : e;
    for (; e > 0; e--) {
      v *= 10;
    }
    for (; e < 0; e++) {
      v /= 10;
    }
  }
  v = v > 1e9 ? 1e9 : v; /* (more than anything here means: and it fits an int) */
  return neg ? -v : v;
}
static int note_number(const fsb_t *b, const char *s) { /* 60, c4, f#3, eb2 */
  static const int8_t SEMI[7] = {9, 11, 0, 2, 4, 5, 7};
  if (digit(*s) || *s == '-') {
    int n = (int)number(s);
    return n < 0 ? n : n + b->note_offset;
  }
  char c = *s | 32;
  if (c < 'a' || c > 'g') {
    return -1;
  }
  int n = SEMI[c - 'a'];
  s++;
  for (; *s == '#' || (*s | 32) == 'b' || (*s | 32) == 's'; s++) {
    n += (*s | 32) == 'b' ? -1 : 1;
  }
  return n + 12 * (lim(number(s), -2, 12) + 1) + b->note_offset;
}

/* ---- the opcodes */
enum { U_ONE,
       U_X10,
       U_X100,
       U_TIME, /* seconds */
       U_HZ,   /* cents above MIDI note 0; modulated, in cents */
       U_EQHZ, /* the same; modulated, in Hz */
       U_KEY,
       U_OFFSET,
       U_PERMIL };
static const struct {
  const char *name;
  uint8_t id, unit;
} OPS[] = {
    {"pitch_keycenter", FSB_KEYCENTER, U_KEY},
    {"pitch_keytrack", FSB_KEYTRACK, U_ONE},
    {"tune", FSB_TUNE, U_ONE},
    {"pitch", FSB_TUNE, U_ONE},
    {"pitch_veltrack", FSB_PITCH_VEL, U_ONE},
    {"pitch_random", FSB_PITCH_RANDOM, U_ONE},
    {"bend_up", FSB_BEND_UP, U_ONE},
    {"bendup", FSB_BEND_UP, U_ONE},
    {"bend_down", FSB_BEND_DOWN, U_ONE},
    {"benddown", FSB_BEND_DOWN, U_ONE},
    {"volume", FSB_VOLUME, U_X100},
    {"gain", FSB_VOLUME, U_X100},
    {"amplitude", FSB_AMPLITUDE, U_X10},
    {"pan", FSB_PAN, U_X10},
    {"width", FSB_WIDTH, U_X10},
    {"position", FSB_POSITION, U_X10},
    {"amp_keytrack", FSB_AMP_KEYTRACK, U_X100},
    {"amp_keycenter", FSB_AMP_KEYCENTER, U_KEY},
    {"amp_veltrack", FSB_AMP_VELTRACK, U_X10},
    {"amp_random", FSB_AMP_RANDOM, U_X100},
    {"rt_decay", FSB_RT_DECAY, U_X100},
    {"effect1", FSB_FX1, U_X10},
    {"effect2", FSB_FX2, U_X10},
    {"offset", FSB_OFFSET, U_OFFSET},
    {"offset_random", FSB_OFFSET_RANDOM, U_OFFSET},
    {"count", FSB_COUNT, U_ONE},
    {"delay", FSB_DELAY, U_TIME},
    {"delay_random", FSB_DELAY_RANDOM, U_TIME},
    {"sync_beats", FSB_SYNC_BEATS, U_X100},
    {"sync_offset", FSB_SYNC_OFFSET, U_X100},
    {"cutoff", FSB_CUTOFF, U_HZ},
    {"resonance", FSB_RESONANCE, U_X10},
    {"fil_gain", FSB_RESONANCE, U_X10},
    {"cutoff2", FSB_CUTOFF2, U_HZ},
    {"resonance2", FSB_RESONANCE2, U_X10},
    {"fil2_gain", FSB_RESONANCE2, U_X10},
    {"fil_keytrack", FSB_FIL_KEYTRACK, U_ONE},
    {"fil_keycenter", FSB_FIL_KEYCENTER, U_KEY},
    {"fil_veltrack", FSB_FIL_VELTRACK, U_ONE},
    {"fil_random", FSB_FIL_RANDOM, U_ONE},
    {"ampeg_start", FSB_AEG_START, U_PERMIL},
    {"ampeg_delay", FSB_AEG_DELAY, U_TIME},
    {"ampeg_attack", FSB_AEG_ATTACK, U_TIME},
    {"ampeg_hold", FSB_AEG_HOLD, U_TIME},
    {"ampeg_decay", FSB_AEG_DECAY, U_TIME},
    {"ampeg_sustain", FSB_AEG_SUSTAIN, U_PERMIL},
    {"ampeg_release", FSB_AEG_RELEASE, U_TIME},
    {"fileg_start", FSB_FEG_START, U_PERMIL},
    {"fileg_delay", FSB_FEG_START + 1, U_TIME},
    {"fileg_attack", FSB_FEG_START + 2, U_TIME},
    {"fileg_hold", FSB_FEG_START + 3, U_TIME},
    {"fileg_decay", FSB_FEG_START + 4, U_TIME},
    {"fileg_sustain", FSB_FEG_START + 5, U_PERMIL},
    {"fileg_release", FSB_FEG_START + 6, U_TIME},
    {"fileg_depth", FSB_FEG_DEPTH, U_ONE},
    {"pitcheg_start", FSB_PEG_START, U_PERMIL},
    {"pitcheg_delay", FSB_PEG_START + 1, U_TIME},
    {"pitcheg_attack", FSB_PEG_START + 2, U_TIME},
    {"pitcheg_hold", FSB_PEG_START + 3, U_TIME},
    {"pitcheg_decay", FSB_PEG_START + 4, U_TIME},
    {"pitcheg_sustain", FSB_PEG_START + 5, U_PERMIL},
    {"pitcheg_release", FSB_PEG_START + 6, U_TIME},
    {"pitcheg_depth", FSB_PEG_DEPTH, U_ONE},
    {"amplfo_delay", FSB_ALFO_DELAY, U_TIME},
    {"amplfo_fade", FSB_ALFO_FADE, U_TIME},
    {"amplfo_freq", FSB_ALFO_FREQ, U_X100},
    {"amplfo_depth", FSB_ALFO_DEPTH, U_X100},
    {"fillfo_delay", FSB_FLFO_DELAY, U_TIME},
    {"fillfo_fade", FSB_FLFO_DELAY + 1, U_TIME},
    {"fillfo_freq", FSB_FLFO_DELAY + 2, U_X100},
    {"fillfo_depth", FSB_FLFO_DEPTH, U_ONE},
    {"pitchlfo_delay", FSB_PLFO_DELAY, U_TIME},
    {"pitchlfo_fade", FSB_PLFO_DELAY + 1, U_TIME},
    {"pitchlfo_freq", FSB_PLFO_DELAY + 2, U_X100},
    {"pitchlfo_depth", FSB_PLFO_DEPTH, U_ONE},
    {"eq1_freq", FSB_EQ1_FREQ, U_EQHZ},
    {"eq1_bw", FSB_EQ1_BW, U_X100},
    {"eq1_gain", FSB_EQ1_GAIN, U_X100},
    {"eq2_freq", FSB_EQ2_FREQ, U_EQHZ},
    {"eq2_bw", FSB_EQ2_BW, U_X100},
    {"eq2_gain", FSB_EQ2_GAIN, U_X100},
    {"eq3_freq", FSB_EQ3_FREQ, U_EQHZ},
    {"eq3_bw", FSB_EQ3_BW, U_X100},
    {"eq3_gain", FSB_EQ3_GAIN, U_X100},
    {"off_time", FSB_OFF_TIME, U_TIME},
    {"polyphony", FSB_POLYPHONY, U_ONE},
    {"note_polyphony", FSB_NOTE_POLYPHONY, U_ONE},
};
/* a value from a list of words */
static const struct {
  const char *name, *word;
  uint8_t id, val;
} WORDS[] = {
    {"loop_mode", "no_loop", FSB_LOOP, FSB_LOOP_NONE},
    {"loop_mode", "one_shot", FSB_LOOP, FSB_LOOP_ONE_SHOT},
    {"loop_mode", "loop_continuous", FSB_LOOP, FSB_LOOP_CONTINUOUS},
    {"loop_mode", "loop_sustain", FSB_LOOP, FSB_LOOP_SUSTAIN},
    {"trigger", "attack", FSB_TRIGGER, FSB_TRIG_ATTACK},
    {"trigger", "release", FSB_TRIGGER, FSB_TRIG_RELEASE},
    {"trigger", "first", FSB_TRIGGER, FSB_TRIG_FIRST},
    {"trigger", "legato", FSB_TRIGGER, FSB_TRIG_LEGATO},
    {"trigger", "release_key", FSB_TRIGGER, FSB_TRIG_RELEASE_KEY},
    {"off_mode", "fast", FSB_OFF_MODE, 0},
    {"off_mode", "normal", FSB_OFF_MODE, 1},
    {"off_mode", "time", FSB_OFF_MODE, 2},
    {"sustain_sw", "on", FSB_SUSTAIN_SW, 1},
    {"sustain_sw", "off", FSB_SUSTAIN_SW, 0},
    {"sw_vel", "current", FSB_SW_VEL, 0},
    {"sw_vel", "previous", FSB_SW_VEL, 1},
    {"fil_type", "none", FSB_FIL_TYPE, FSB_FIL_NONE},
    {"fil_type", "lpf_1p", FSB_FIL_TYPE, FSB_FIL_LPF1},
    {"fil_type", "hpf_1p", FSB_FIL_TYPE, FSB_FIL_HPF1},
    {"fil_type", "bpf_1p", FSB_FIL_TYPE, FSB_FIL_BPF1},
    {"fil_type", "brf_1p", FSB_FIL_TYPE, FSB_FIL_BRF1},
    {"fil_type", "apf_1p", FSB_FIL_TYPE, FSB_FIL_APF1},
    {"fil_type", "lpf_2p", FSB_FIL_TYPE, FSB_FIL_LPF2},
    {"fil_type", "lpf_2p_sv", FSB_FIL_TYPE, FSB_FIL_LPF2},
    {"fil_type", "hpf_2p", FSB_FIL_TYPE, FSB_FIL_HPF2},
    {"fil_type", "hpf_2p_sv", FSB_FIL_TYPE, FSB_FIL_HPF2},
    {"fil_type", "bpf_2p", FSB_FIL_TYPE, FSB_FIL_BPF2},
    {"fil_type", "bpf_2p_sv", FSB_FIL_TYPE, FSB_FIL_BPF2},
    {"fil_type", "brf_2p", FSB_FIL_TYPE, FSB_FIL_BRF2},
    {"fil_type", "brf_2p_sv", FSB_FIL_TYPE, FSB_FIL_BRF2},
    {"fil_type", "lpf_4p", FSB_FIL_TYPE, FSB_FIL_LPF4},
    {"fil_type", "hpf_4p", FSB_FIL_TYPE, FSB_FIL_HPF4},
    {"fil_type", "lpf_6p", FSB_FIL_TYPE, FSB_FIL_LPF6},
    {"fil_type", "hpf_6p", FSB_FIL_TYPE, FSB_FIL_HPF6},
    {"fil_type", "pkf_2p", FSB_FIL_TYPE, FSB_FIL_PKF2},
    {"fil_type", "peq", FSB_FIL_TYPE, FSB_FIL_PKF2},
    {"fil_type", "lsh", FSB_FIL_TYPE, FSB_FIL_LSH},
    {"fil_type", "hsh", FSB_FIL_TYPE, FSB_FIL_HSH},
};
/* conditions: a plain number, or a key */
static const struct {
  const char *name;
  uint8_t id, unit;
} CONDS[] = {{"seq_length", FSB_SEQ_LENGTH, U_ONE}, {"seq_position", FSB_SEQ_POSITION, U_ONE}, {"lochanaft", FSB_LOCHANAFT, U_ONE}, {"hichanaft", FSB_HICHANAFT, U_ONE}, {"lobpm", FSB_LOBPM, U_X10}, {"hibpm", FSB_HIBPM, U_X10}, {"sw_last", FSB_SW_LAST, U_KEY}, {"sw_down", FSB_SW_DOWN, U_KEY}, {"sw_up", FSB_SW_UP, U_KEY}, {"sw_previous", FSB_SW_PREVIOUS, U_KEY}};
/* what changes nothing that matters here: no word about it */
static const char *const QUIET[] = {"group_label", "region_label", "master_label", "global_label", "sw_label", "label_", "hint_", "default_path", "octave_offset", "note_offset", "image", "locale", "md5"};

static double hz_cents(double f) { return f <= 0 ? 0 : 1200 * lg2(f / 8.17579891564); }
static int32_t time_val(double s) { /* fsb_ms() undone */
  double ms = s * 1000;
  return lim(ms <= 16383 ? ms : 16383 + (ms - 16383) / 10, 0, 32767);
}

/* ---- a region made out of the opcodes in force */
typedef struct {
  double v[FSB_VALUES];
  uint8_t has[FSB_VALUES];
} vals_t;
static void op_put(fsb_t *b, reg_t *r, int id, int src, int32_t val) { /* the same again replaces it */
  for (int i = r->ops, n = 0; n < r->n; n++, i = b->op[i].next) {
    if (b->op[i].id == id && b->op[i].src == src) {
      b->op[i].val = val;
      return;
    }
  }
  if (b->ops >= b->max_ops) {
    b->fail = 1;
    return;
  }
  b->op[b->ops] = (op_t){val, -1, (uint8_t)id, (uint8_t)src};
  int *link = &r->ops;
  for (int n = 0; n < r->n; n++) {
    link = &b->op[*link].next;
  }
  *link = b->ops++;
  r->n++;
}

static int cc_suffix(char *name, const char *const *mark) { /* cuts "_oncc74" or "cc74" off; -1: none */
  int n = slen(name), e = n;
  while (e > 0 && digit(name[e - 1])) {
    e--;
  }
  if (e == n) {
    return -1;
  }
  int cc = (int)number(name + e);
  for (; *mark; mark++) {
    int l = slen(*mark);
    if (e > l && starts(name + e - l, *mark)) {
      name[e - l] = 0;
      return cc;
    }
  }
  return -1;
}

static double level_of(const fsb_t *b, const char *name) { /* the sum over the levels: master_volume and so on add up */
  double v = 0;
  for (int l = 1; l < 5; l++) {
    for (int i = b->texts[l] - 1; i >= 0; i--) {
      if (same(b->text[l][i].name, name)) {
        v = number(b->text[l][i].value);
        break;
      }
    }
  }
  return v;
}

static int sample_of(fsb_t *b, const smp_t *want) {
  for (int i = 0; i < b->smps; i++) {
    const smp_t *s = &b->smp[i];
    if (same(s->path, want->path) && s->end == want->end && s->loop0 == want->loop0 && s->loop1 == want->loop1 && s->reverse == want->reverse &&
        s->looped == want->looped && s->tail == want->tail && s->channel == want->channel && s->fade == want->fade) {
      return i;
    }
  }
  if (b->smps >= b->max_smps) {
    b->fail = 1;
    return -1;
  }
  b->smp[b->smps] = *want;
  b->smp[b->smps].other = -1;
  return b->smps++;
}

static void region(fsb_t *b) {
  static const char *const CC[] = {"_oncc", "_cc", "cc", 0};
  static const char *const LFO_TO[3] = {"volume", "cutoff", "pitch"};
  if (b->fail || b->regs >= b->max_regs) {
    b->fail = 1;
    return;
  }
  reg_t *r = &b->reg[b->regs];
  *r = (reg_t){(int16_t)(b->insts - 1), -1, 0, 0, 127, 0, 127, 0, 0, -1, 0};
  smp_t s;
  zero(&s, sizeof s);
  s.end = s.loop0 = s.loop1 = -1;
  int loop = -1, lokey = 0, hikey = 127, lovel = 1, hivel = 127, transpose = 0, curves = 0;
  int xf[8] = {-1, -1, -1, -1, -1, -1, -1, -1}, xcc_cc[8], xcc_lo[8], xcc_hi[8], xcc_out[8], xccs = 0;
  double tune = 0, eq_hz[3] = {50, 500, 5000};
  struct {
    double freq, delay, fade, depth[3], depth_cc[3], freq_cc;
    int cc[3], fcc, used;
  } lfo[8];
  fsb_inst_t *in = &b->inst[b->insts - 1];
  for (int i = 0; i < 8; i++) {
    lfo[i].freq = lfo[i].delay = lfo[i].fade = lfo[i].freq_cc = 0;
    lfo[i].used = 0;
    lfo[i].fcc = -1;
    for (int k = 0; k < 3; k++) {
      lfo[i].depth[k] = lfo[i].depth_cc[k] = 0, lfo[i].cc[k] = -1;
    }
  }
  /* first the EQ's own frequencies (a controller's effect on them is in Hz) */
  for (int l = 1; l < 5; l++) {
    for (int i = 0; i < b->texts[l]; i++) {
      const char *n = b->text[l][i].name;
      if (n[0] == 'e' && n[1] == 'q' && n[2] >= '1' && n[2] <= '3' && same(n + 3, "_freq")) {
        eq_hz[n[2] - '1'] = number(b->text[l][i].value);
      }
    }
  }
  for (int l = 1; l < 5; l++) {
    for (int i = 0; i < b->texts[l]; i++) {
      char name[64];
      const char *val = b->text[l][i].value, *full = b->text[l][i].name;
      int n = 0, done = 0;
      for (; full[n] && n < 63; n++) {
        name[n] = full[n];
      }
      name[n] = 0;
      double v = number(val);
      if (same(name, "sample")) {
        s.path = 0;
        r->gen = 0;
        if (val[0] == '*') {
          static const char *const GEN[] = {"*silence", "*sine", "*saw", "*square", "*triangle", "*tri", "*noise"};
          static const uint8_t KIND[] = {0, 1, 2, 3, 4, 4, 5};
          r->gen = 1;
          for (int k = 0; k < 7; k++) {
            if (same(val, GEN[k])) {
              r->gen = (int16_t)(1 + KIND[k]);
            }
          }
        } else {
          s.path = joined(b, b->dir, joined(b, b->default_path, val));
        }
      } else if (same(name, "key") || same(name, "lokey") || same(name, "hikey")) {
        int k = note_number(b, val);
        if (name[0] != 'h') {
          lokey = k;
        }
        if (name[0] != 'l') {
          hikey = k;
        }
        if (name[0] == 'k') {
          op_put(b, r, FSB_KEYCENTER, FSB_SET, k);
          r->center_auto = 0;
        }
      } else if (same(name, "lovel")) {
        lovel = lim(v, 0, 127);
      } else if (same(name, "hivel")) {
        hivel = lim(v, 0, 127);
      } else if (same(name, "transpose")) {
        transpose = lim(v, -127, 127);
      } else if (same(name, "tune") || same(name, "pitch")) {
        tune = v;
      } else if (same(name, "pitch_keycenter") && starts(val, "sample")) {
        op_put(b, r, FSB_KEYCENTER, FSB_SET, 60); /* (until the file says) */
        r->center_auto = 1;
      } else if (same(name, "end")) {
        s.end = v < 0 ? -2 : rnd(v) + 1;
      } else if (same(name, "loop_start") || same(name, "loopstart")) {
        s.loop0 = rnd(v);
      } else if (same(name, "loop_end") || same(name, "loopend")) {
        s.loop1 = rnd(v) + 1;
      } else if (same(name, "loop_crossfade")) {
        s.fade = v > 0 ? v : 0;
      } else if (same(name, "direction")) {
        s.reverse = same(val, "reverse");
      } else if (same(name, "group") || same(name, "polyphony_group")) {
        op_put(b, r, FSB_GROUP, FSB_SET, (int16_t)(int64_t)v);
      } else if (same(name, "off_by") || same(name, "offby")) {
        op_put(b, r, FSB_OFF_BY, FSB_SET, (int16_t)(int64_t)v);
      } else if (same(name, "sw_lokey")) {
        in->sw_lo = (uint8_t)lim(note_number(b, val), 0, 127);
      } else if (same(name, "sw_hikey")) {
        in->sw_hi = (uint8_t)lim(note_number(b, val), 0, 127);
      } else if (same(name, "sw_default")) {
        in->sw = (uint8_t)lim(note_number(b, val), 0, 127);
      } else if (same(name, "sw_lolast")) {
        op_put(b, r, FSB_SW_LAST, FSB_SET, note_number(b, val));
        say(b, "only the first key of the range: ", full);
      } else if (same(name, "sw_hilast")) {
      } else if (same(name, "lorand") || same(name, "hirand")) {
        op_put(b, r, name[0] == 'l' ? FSB_LORAND : FSB_HIRAND, FSB_SET, lim(v * 32767, 0, 32767));
      } else if (same(name, "lobend") || same(name, "hibend")) {
        op_put(b, r, name[0] == 'l' ? FSB_LOBEND : FSB_HIBEND, FSB_SET, rnd(fl(v / 4)));
      } else if (starts(name, "xf_") && (same(name + 3, "keycurve") || same(name + 3, "velcurve") || same(name + 3, "cccurve"))) {
        int bit = name[3] == 'k' ? 1 : name[3] == 'v' ? 2
                                                      : 4;
        curves = same(val, "gain") ? curves | bit : curves & ~bit;
      } else if (starts(name, "amp_velcurve_")) {
        op_put(b, r, FSB_VELCURVE, lim(number(name + 13), 0, 127), lim(v * 32767, 0, 32767));
      } else if (same(name, "master_volume") || same(name, "global_volume") || same(name, "group_volume")) {
      } else if ((starts(name, "xfin_") || starts(name, "xfout_")) && (starts(name + (name[2] == 'i' ? 5 : 6), "lo") || starts(name + (name[2] == 'i' ? 5 : 6), "hi"))) {
        int out = name[2] == 'o';
        const char *w = name + (out ? 6 : 5);
        int hi = w[0] == 'h';
        if (same(w + 2, "key")) {
          xf[out * 2 + hi] = note_number(b, val);
        } else if (same(w + 2, "vel")) {
          xf[4 + out * 2 + hi] = lim(v, 0, 127);
        } else if (starts(w + 2, "cc") && xccs < 8) {
          int cc = lim(number(w + 4), 0, 127), k = 0;
          while (k < xccs && !(xcc_cc[k] == cc && xcc_out[k] == out)) {
            k++;
          }
          if (k == xccs) {
            xccs++;
            xcc_cc[k] = cc, xcc_out[k] = out, xcc_lo[k] = 0, xcc_hi[k] = 127;
          }
          *(hi ? &xcc_hi[k] : &xcc_lo[k]) = lim(v, 0, 127);
        }
      } else if (starts(name, "lfo") && digit(name[3])) { /* SFZ 2's LFOs onto the three there are */
        int k = lim(number(name + 3), 1, 8) - 1, cc = -1, to = -1;
        char *w = name + 3;
        while (digit(*w)) {
          w++;
        }
        w += *w == '_';
        cc = cc_suffix(w, CC);
        for (int j = 0; j < 3; j++) {
          to = same(w, LFO_TO[j]) ? j : to;
        }
        lfo[k].used = 1;
        if (to >= 0) {
          *(cc >= 0 ? &lfo[k].depth_cc[to] : &lfo[k].depth[to]) = v;
          lfo[k].cc[to] = cc >= 0 ? cc : lfo[k].cc[to];
        } else if (same(w, "freq")) {
          *(cc >= 0 ? &lfo[k].freq_cc : &lfo[k].freq) = v;
          lfo[k].fcc = cc >= 0 ? cc : lfo[k].fcc;
        } else if (same(w, "delay") && cc < 0) {
          lfo[k].delay = v;
        } else if (same(w, "fade") && cc < 0) {
          lfo[k].fade = v;
        } else {
          say(b, "not played: ", full);
        }
      } else {
        done = 1;
      }
      if (!done) {
        continue;
      }
      const char *word = same(name, "loopmode") ? "loop_mode" : same(name, "filtype") ? "fil_type"
                                                            : same(name, "fil2_type") ? "fil_type"
                                                                                      : name;
      for (int k = 0; done && k < (int)(sizeof WORDS / sizeof WORDS[0]); k++) {
        if (same(word, WORDS[k].name) && same(val, WORDS[k].word)) {
          op_put(b, r, same(name, "fil2_type") ? FSB_FIL2_TYPE : WORDS[k].id, FSB_SET, WORDS[k].val);
          loop = WORDS[k].id == FSB_LOOP ? WORDS[k].val : loop;
          done = 0;
        }
      }
      for (int k = 0; done && k < (int)(sizeof CONDS / sizeof CONDS[0]); k++) {
        if (same(name, CONDS[k].name)) {
          op_put(b, r, CONDS[k].id, FSB_SET, CONDS[k].unit == U_KEY ? note_number(b, val) : lim(v * (CONDS[k].unit == U_X10 ? 10 : 1), -32768, 32767));
          done = 0;
        }
      }
      if (!done) {
        continue;
      }
      static const struct {
        const char *name;
        uint8_t id;
      } CC_COND[] = {{"locc", FSB_LOCC}, {"hicc", FSB_HICC}, {"on_locc", FSB_ON_LOCC}, {"on_hicc", FSB_ON_HICC}, {"start_locc", FSB_ON_LOCC}, {"start_hicc", FSB_ON_HICC}};
      for (int k = 0; done && k < 6; k++) {
        if (starts(name, CC_COND[k].name) && digit(name[slen(CC_COND[k].name)])) {
          int cc = (int)number(name + slen(CC_COND[k].name));
          if (cc < 128) {
            op_put(b, r, CC_COND[k].id, cc, lim(v, 0, 127));
          } else {
            say(b, "not played: ", full);
          }
          done = 0;
        }
      }
      if (!done) {
        continue;
      }
      /* a value, or what modulates it: name_oncc74, namecc74, name_chanaft, ampeg_vel2attack */
      int src = cc_suffix(name, CC);
      if (src < 0 && slen(name) > 9 && same(name + slen(name) - 8, "chanaft")) {
        src = FSB_SRC_CHANAFT;
      }
      n = slen(name);
      if (src < 0 && n > 7 && same(name + n - 7, "chanaft")) {
        src = FSB_SRC_CHANAFT, name[n - 7] = 0;
      } else if (src < 0 && n > 7 && same(name + n - 7, "polyaft")) {
        src = FSB_SRC_POLYAFT, name[n - 7] = 0;
      } else if (src < 0) {
        for (int k = 0; name[k]; k++) {
          if (starts(name + k, "_vel2")) {
            copy(name + k + 1, name + k + 5, (uint32_t)(n - k - 4));
            src = FSB_SRC_VEL;
            break;
          }
        }
      }
      n = slen(name);
      if (src >= 0 && n && name[n - 1] == '_') {
        name[n - 1] = 0;
      }
      if (src > FSB_SRC_VEL) {
        say(b, "not played: ", full);
        continue;
      }
      for (int k = 0; done && k < (int)(sizeof OPS / sizeof OPS[0]); k++) {
        if (!same(name, OPS[k].name)) {
          continue;
        }
        int32_t x;
        int mod = src >= 0;
        switch (OPS[k].unit) {
          case U_X10:
          case U_PERMIL:
            x = lim(v * 10, -32768, 32767);
            break;
          case U_X100:
            x = lim(v * 100, -32768, 32767);
            break;
          case U_TIME:
            x = mod ? lim(v * 1000, -32768, 32767) : time_val(v);
            break;
          case U_HZ:
            x = mod ? lim(v, -32768, 32767) : lim(hz_cents(v), 0, 13900);
            break;
          case U_EQHZ:
            if (mod) {
              double base = eq_hz[(OPS[k].id - FSB_EQ1_FREQ) / 3];
              x = lim(hz_cents(base + v > 20 ? base + v : 20) - hz_cents(base), -32768, 32767);
            } else {
              x = lim(hz_cents(v), 0, 13900);
            }
            break;
          case U_KEY:
            x = note_number(b, val);
            break;
          case U_OFFSET:
            x = rnd(v); /* (frames of the file: scaled with the sample) */
            break;
          default:
            x = lim(v, -32768, 32767);
            break;
        }
        op_put(b, r, OPS[k].id, mod ? src : FSB_SET, x);
        if (OPS[k].id == FSB_KEYCENTER) {
          r->center_auto = 0;
        }
        done = 0;
      }
      for (int k = 0; done && k < (int)(sizeof QUIET / sizeof QUIET[0]); k++) {
        done = !starts(full, QUIET[k]);
      }
      if (done) {
        say(b, "not played: ", full);
      }
    }
  }
  if (!s.path && !r->gen) { /* a region with no sample: nothing to hear */
    return;
  }
  if (s.end == -2 || hivel < lovel) {
    return;
  }
  if (tune || transpose) {
    op_put(b, r, FSB_TUNE, FSB_SET, lim(tune + transpose * 100, -32768, 32767));
  }
  double extra = level_of(b, "master_volume") + level_of(b, "global_volume") + level_of(b, "group_volume");
  if (extra) {
    int32_t was = 0;
    for (int i = r->ops, n = 0; n < r->n; n++, i = b->op[i].next) {
      was = b->op[i].id == FSB_VOLUME && b->op[i].src == FSB_SET ? b->op[i].val : was;
    }
    op_put(b, r, FSB_VOLUME, FSB_SET, lim(was + extra * 100, -14400, 14400));
  }
  /* the crossfades, in pairs: where from, where to */
  static const uint8_t XF[4] = {FSB_XFIN_LOKEY, FSB_XFOUT_LOKEY, FSB_XFIN_LOVEL, FSB_XFOUT_LOVEL};
  for (int k = 0; k < 4; k++) {
    int lo = xf[k * 2], hi = xf[k * 2 + 1];
    if (lo >= 0 || hi >= 0) {
      op_put(b, r, XF[k], FSB_SET, lo < 0 ? 0 : lo);
      op_put(b, r, XF[k] + 1, FSB_SET, hi < 0 ? 127 : hi);
    }
  }
  for (int k = 0; k < xccs; k++) {
    int id = xcc_out[k] ? FSB_XFOUT_LOCC : FSB_XFIN_LOCC;
    op_put(b, r, id, xcc_cc[k], xcc_lo[k]);
    op_put(b, r, id + 1, xcc_cc[k], xcc_hi[k]);
  }
  if (curves) {
    op_put(b, r, FSB_XF_CURVE, FSB_SET, curves);
  }
  for (int to = 0; to < 3; to++) { /* SFZ 2's LFOs: the first for each of the three */
    int base = to == 0 ? FSB_ALFO_DELAY : to == 1 ? FSB_FLFO_DELAY
                                                  : FSB_PLFO_DELAY,
        taken = 0;
    double scale = to == 0 ? 100 : 1;
    for (int k = 0; k < 8; k++) {
      if (!lfo[k].used || (!lfo[k].depth[to] && !lfo[k].depth_cc[to])) {
        continue;
      }
      if (taken++) {
        say(b, "only the first LFO on ", LFO_TO[to]);
        break;
      }
      op_put(b, r, base, FSB_SET, time_val(lfo[k].delay));
      op_put(b, r, base + 1, FSB_SET, time_val(lfo[k].fade));
      op_put(b, r, base + 2, FSB_SET, lim(lfo[k].freq * 100, 0, 10000));
      op_put(b, r, base + 3, FSB_SET, lim(lfo[k].depth[to] * scale, -32768, 32767));
      if (lfo[k].cc[to] >= 0 && lfo[k].cc[to] <= FSB_SRC_VEL) {
        op_put(b, r, base + 3, lfo[k].cc[to], lim(lfo[k].depth_cc[to] * scale, -32768, 32767));
      }
      if (lfo[k].fcc >= 0 && lfo[k].fcc <= FSB_SRC_VEL) {
        op_put(b, r, base + 2, lfo[k].fcc, lim(lfo[k].freq_cc * 100, -32768, 32767));
      }
    }
  }
  if (lokey < 0 || hikey < 0 || hikey < lokey) { /* only controllers play it */
    lokey = 1, hikey = 0;
  }
  r->lokey = (uint8_t)lim(lokey, 0, 127), r->hikey = (uint8_t)lim(hikey, 0, 127);
  r->lovel = (uint8_t)lovel, r->hivel = (uint8_t)hivel;
  if (s.path) {
    s.looped = loop == FSB_LOOP_CONTINUOUS || loop == FSB_LOOP_SUSTAIN || loop == -1 ? 1 : 0;
    s.tail = loop == FSB_LOOP_SUSTAIN;
    r->sample = (int16_t)sample_of(b, &s);
  }
  b->regs++;
}

/* ---- the text: headers, opcodes, #define, comments */
static void name_put(char out[FSB_NAME], const char *s) {
  int n = 0;
  for (; *s && n < FSB_NAME - 1; s++) {
    char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
    if ((c >= 'A' && c <= 'Z') || digit(c)) {
      out[n++] = c;
    } else if (n && out[n - 1] != ' ') {
      out[n++] = ' ';
    }
  }
  while (n && out[n - 1] == ' ') {
    n--;
  }
  while (n < FSB_NAME) {
    out[n++] = 0;
  }
}

static int ident(char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

int fsb_sfz(fsb_t *b, const char *name, const char *src, uint32_t n, int kit) {
  if (b->insts >= MAX_INST || b->planned) {
    say(b, "no room for ", name);
    return -1;
  }
  fsb_inst_t *in = &b->inst[b->insts++];
  zero(in, sizeof *in);
  name_put(in->name, name);
  if (!in->name[0]) {
    name_put(in->name, "SOUND");
  }
  in->kit = (uint8_t)kit;
  in->sw = 0xFF, in->sw_lo = 1, in->sw_hi = 0;
  b->note_offset = 0;
  b->default_path = "";
  b->defs = 0;
  b->sets = 0;
  for (int i = 0; i < 128; i++) {
    b->set_cc[i] = -1;
  }
  for (int l = 0; l < 5; l++) {
    b->texts[l] = 0;
  }
  /* a copy without comments and with the #defines put in: twice the room is enough for any sane file */
  uint32_t room = n * 2u + 4096u, w = 0;
  char *t = take(b, room);
  if (!t) {
    return -1;
  }
  int line_start = 1;
  for (uint32_t i = 0; i < n && w + 200 < room;) {
    char c = src[i];
    if (c == '/' && i + 1 < n && src[i + 1] == '/') {
      while (i < n && src[i] != '\n') {
        i++;
      }
      continue;
    }
    if (c == '/' && i + 1 < n && src[i + 1] == '*') {
      for (i += 2; i + 1 < n && !(src[i] == '*' && src[i + 1] == '/'); i++) {
      }
      i += 2;
      continue;
    }
    if (c == '#' && line_start && i + 8 < n && starts(src + i, "#define")) {
      const char *part[2] = {"", ""};
      i += 7;
      for (int k = 0; k < 2; k++) {
        while (i < n && (src[i] == ' ' || src[i] == '\t')) {
          i++;
        }
        uint32_t at = i;
        while (i < n && src[i] != ' ' && src[i] != '\t' && src[i] != '\r' && src[i] != '\n') {
          i++;
        }
        char *p = take(b, i - at + 1);
        if (!p) {
          return -1;
        }
        copy(p, src + at, i - at);
        part[k] = p;
      }
      if (part[0][0] == '$' && b->defs < 128) {
        b->def[b->defs].name = part[0], b->def[b->defs++].value = part[1];
      }
      continue;
    }
    if (c == '#' && line_start && i + 8 < n && starts(src + i, "#include")) {
      say(b, "expand it first: ", "#include");
      while (i < n && src[i] != '\n') {
        i++;
      }
      continue;
    }
    if (c == '$') { /* the longest name that fits */
      int best = -1, bl = 0;
      for (int k = 0; k < b->defs; k++) {
        int l = slen(b->def[k].name);
        if (l > bl && i + (uint32_t)l <= n && starts(src + i, b->def[k].name)) {
          best = k, bl = l;
        }
      }
      if (best >= 0) {
        for (const char *v = b->def[best].value; *v && w + 100 < room; v++) {
          t[w++] = *v;
        }
        i += (uint32_t)bl;
        line_start = 0;
        continue;
      }
    }
    line_start = c == '\n' || c == '\r' || (line_start && (c == ' ' || c == '\t'));
    t[w++] = c == '\r' ? '\n' : c == '\t' ? ' '
                                          : c;
    i++;
  }
  t[w] = 0;
  /* the headers and opcodes */
  int level = -1, open = 0, first = b->regs;
  for (uint32_t i = 0; i <= w;) {
    while (i < w && (t[i] == ' ' || t[i] == '\n')) {
      i++;
    }
    if (i >= w || t[i] == '<') {
      if (open) {
        region(b);
        open = 0;
      }
      if (i >= w) {
        break;
      }
      static const char *const HEAD[] = {"<control>", "<global>", "<master>", "<group>", "<region>"};
      level = 5;
      for (int k = 0; k < 5; k++) {
        if (starts(t + i, HEAD[k])) {
          level = k;
        }
      }
      if (level == 5) {
        char h[24];
        int k = 0;
        for (; k < 22 && t[i + (uint32_t)k] && t[i + (uint32_t)k] != '\n'; k++) {
          h[k] = t[i + (uint32_t)k];
          if (h[k] == '>') {
            k++;
            break;
          }
        }
        h[k] = 0;
        say(b, "left out: ", h);
      }
      for (int k = level; k > 0 && k < 5; k++) { /* a new group forgets the last region ... */
        b->texts[k] = 0;
      }
      open = level == 4;
      while (i < w && t[i] != '>') {
        i++;
      }
      i++;
      continue;
    }
    uint32_t at = i;
    while (i < w && t[i] != '=' && t[i] != '\n' && t[i] != '<') {
      i++;
    }
    if (i >= w || t[i] != '=') {
      continue;
    }
    uint32_t e = i;
    while (e > at && t[e - 1] == ' ') {
      e--;
    }
    t[e] = 0;
    uint32_t v = ++i, end = v;
    while (i < w && t[i] != '\n' && !(t[i] == '<' && i + 2 < w && t[i + 1] >= 'a' && t[i + 1] <= 'z')) { /* up to the next name= (a file's name may have spaces) */
      if (t[i] == '=') {
        uint32_t k = i;
        while (k > v && ident(t[k - 1])) {
          k--;
        }
        if (k > v && k < i && t[k - 1] == ' ') {
          i = k;
          break;
        }
      }
      i++;
    }
    end = i;
    while (end > v && t[end - 1] == ' ') {
      end--;
    }
    if (level < 0 || level > 4) {
      continue;
    }
    char stop = t[end];
    const char *nm = t + at;
    char *vl = take(b, end - v + 1);
    if (!vl) {
      return -1;
    }
    copy(vl, t + v, end - v);
    t[end] = stop;
    if (level == 0) {
      if (same(nm, "default_path")) {
        b->default_path = vl;
      } else if (same(nm, "note_offset")) {
        b->note_offset += lim(number(vl), -127, 127);
      } else if (same(nm, "octave_offset")) {
        b->note_offset += 12 * lim(number(vl), -10, 10);
      } else if (starts(nm, "set_cc") && digit(nm[6]) && number(nm + 6) < 128) {
        b->set_cc[(int)number(nm + 6)] = lim(number(vl), 0, 127);
        b->sets++;
      }
    } else if (b->texts[level] < MAX_TEXT) {
      b->text[level][b->texts[level]].name = nm;
      b->text[level][b->texts[level]++].value = vl;
    }
  }
  if (b->sets && b->regs < b->max_regs) { /* set_ccN: a region nothing plays holds them */
    reg_t *r = &b->reg[b->regs++];
    *r = (reg_t){(int16_t)(b->insts - 1), -1, 1, 1, 0, 1, 0, 0, 0, -1, 0};
    for (int i = 0; i < 128; i++) {
      if (b->set_cc[i] >= 0) {
        op_put(b, r, FSB_SET_CC, i, b->set_cc[i]);
      }
    }
  }
  if (b->regs == first) {
    say(b, "nothing to play in ", name);
  }
  return b->fail ? -1 : b->regs - first;
}

/* ---- DX7 SysEx: banks of 32 and single voices */
int fsb_syx(fsb_t *b, const uint8_t *d, uint32_t n) {
  int got = 0;
  for (uint32_t i = 0; i + 163 <= n; i++) {
    if (d[i] != 0xF0 || d[i + 1] != 0x43 || (d[i + 2] & 0xF0)) {
      continue;
    }
    if (d[i + 3] == 9 && i + 6 + 4096 <= n) {
      for (int k = 0; k < 32 && b->voices < 128; k++, got++) {
        copy(b->voice + 128 * b->voices++, d + i + 6 + 128 * k, 128);
      }
      i += 4096 + 6;
    } else if (d[i + 3] == 0 && b->voices < 128) {
      const uint8_t *v = d + i + 6;
      uint8_t *m = b->voice + 128 * b->voices++;
      for (int o = 0; o < 6; o++, v += 21, m += 17) {
        copy(m, v, 11);
        m[11] = (uint8_t)(v[11] | v[12] << 2), m[12] = (uint8_t)(v[13] | v[20] << 3), m[13] = (uint8_t)(v[14] | v[15] << 2);
        m[14] = v[16], m[15] = (uint8_t)(v[17] | v[18] << 1), m[16] = v[19];
      }
      copy(m, v, 9);
      m[9] = (uint8_t)(v[9] | v[10] << 3);
      copy(m + 10, v + 11, 4);
      m[14] = (uint8_t)(v[15] | v[16] << 1 | v[17] << 4);
      copy(m + 15, v + 18, 11);
      got++;
      i += 162;
    }
  }
  if (!got && n == 4096 && b->voices <= 96) { /* a bare bank */
    copy(b->voice + 128 * b->voices, d, 4096);
    b->voices += 32;
    got = 32;
  }
  for (int i = 0; i < 128 * b->voices; i++) {
    b->voice[i] &= 127;
  }
  if (!got) {
    say(b, "no DX7 voices in it", "");
  }
  return got;
}

/* ---- the samples */
int fsb_samples(const fsb_t *b) { return b->smps; }
const char *fsb_sample_path(const fsb_t *b, int i) { return b->smp[i].path; }

void fsb_sample_info(fsb_t *b, int i, uint32_t rate, int channels, uint32_t frames, int32_t loop0, int32_t loop1, int root) {
  smp_t *s = &b->smp[i];
  s->rate = rate, s->channels = (uint8_t)channels, s->frames = frames;
  s->f_loop0 = loop0, s->f_loop1 = loop1;
  s->root = (int8_t)root;
  s->state = rate && frames ? 1 : 0;
}

static void size_up(smp_t *s, double rate, double seconds) { /* what of it goes in the bank, at which rate */
  int32_t end = s->end > 0 && s->end < (int32_t)s->frames ? s->end : (int32_t)s->frames;
  int32_t a = s->loop1 > 0 ? (s->loop0 < 0 ? 0 : s->loop0) : s->f_loop1 > 0 ? s->f_loop0
                                                                            : 0;
  int32_t z = s->loop1 > 0 ? s->loop1 : s->f_loop1;
  z = z > (int32_t)s->frames ? (int32_t)s->frames : z;
  int looped = s->looped && z > a + 1 && !s->reverse;
  s->start = s->start >= end ? end - 1 : s->start;
  s->start = looped && s->start > a ? a : s->start;
  s->start = s->start < 0 ? 0 : s->start;
  int cycle = looped && z - a < 4096 && z - s->start < 8192; /* a wave of a few cycles: as it is */
  double r = cycle || s->rate < rate ? s->rate : rate;
  double q = r / s->rate;
  s->l0 = s->l1 = 0;
  s->faded = 0;
  if (looped) {
    int32_t l = rnd((z - a) * q);
    l = l < 8 ? 8 : l;
    q = (double)l / (z - a);
    s->l0 = (uint32_t)rnd((a - s->start) * q);
    s->l1 = s->l0 + (uint32_t)l;
    s->len = s->tail ? (uint32_t)rnd((end - s->start) * q) : s->l1;
    s->len = s->len < s->l1 ? s->l1 : s->len;
  } else {
    s->len = (uint32_t)rnd((end - s->start) * q);
    if (s->len > seconds * r) {
      s->len = (uint32_t)(seconds * r);
      s->faded = 1;
    }
  }
  s->len = s->len < 1 ? 1 : s->len;
  s->ratio = q;
  s->out_rate = s->rate * q;
  s->fmt = s->len <= 1024 ? FSB_PCM16 : FSB_ADPCM;
  s->bytes = s->fmt == FSB_PCM16 ? s->len * 2 : (((s->len + 1) / 2 + 3) & ~3u) + (s->len / FSB_KEYFRAME + 1) * (uint32_t)sizeof(fsb_key_t);
  s->bytes = (s->bytes + 3) & ~3u;
}

static uint32_t tables_size(const fsb_t *b) { return (uint32_t)(sizeof(fsb_head_t) + (uint32_t)b->insts * sizeof(fsb_inst_t) + (uint32_t)b->regs * sizeof(fsb_region_t) + (uint32_t)b->smps * sizeof(fsb_smp_t)) + (uint32_t)b->voices * 128u; }

static uint32_t total(fsb_t *b, double rate, double seconds) {
  uint32_t n = tables_size(b);
  for (int i = 0; i < b->regs; i++) {
    n += (uint32_t)b->reg[i].n * 4u;
  }
  for (int i = 0; i < b->smps; i++) {
    if (b->smp[i].state) {
      size_up(&b->smp[i], rate, seconds);
      n += b->smp[i].bytes;
    }
  }
  return n;
}

int fsb_plan(fsb_t *b, uint32_t capacity, uint32_t max_rate, int stereo) {
  /* a stereo file: two samples, and each region of it two */
  int regs = b->regs, smps = b->smps;
  /* where each one is first played from: the smallest offset (0 when something can take it further back) */
  for (int i = 0; i < smps; i++) {
    b->smp[i].start = 0x7FFFFFFF;
  }
  for (int i = 0; i < regs; i++) {
    int32_t at = 0, back = 0;
    for (int o = b->reg[i].ops, n = 0; n < b->reg[i].n; n++, o = b->op[o].next) {
      if (b->op[o].id == FSB_OFFSET && b->op[o].src == FSB_SET) {
        at = b->op[o].val;
      } else if ((b->op[o].id == FSB_OFFSET || b->op[o].id == FSB_OFFSET_RANDOM) && b->op[o].val < 0) {
        back = 1;
      }
    }
    if (b->reg[i].sample >= 0) {
      smp_t *s = &b->smp[b->reg[i].sample];
      at = back ? 0 : at;
      s->start = at < s->start ? at : s->start;
    }
  }
  for (int i = 0; stereo && i < smps; i++) {
    if (b->smp[i].state && b->smp[i].channels == 2 && b->smps < b->max_smps) {
      b->smp[b->smps] = b->smp[i];
      b->smp[b->smps].channel = 2;
      b->smp[i].channel = 1;
      b->smp[i].other = (int16_t)b->smps++;
    }
  }
  for (int i = 0; stereo && i < regs; i++) {
    if (b->reg[i].sample < 0 || b->smp[b->reg[i].sample].channel != 1) {
      continue;
    }
    if (b->regs >= b->max_regs) {
      b->fail = 1;
      return 0;
    }
    reg_t *l = &b->reg[i], *r = &b->reg[b->regs++];
    *r = *l;
    r->ops = -1, r->n = 0;
    r->sample = b->smp[l->sample].other;
    double pan = 0, width = 1000, pos = 0;
    for (int o = l->ops, n = 0; n < l->n; n++, o = b->op[o].next) {
      if (b->op[o].src == FSB_SET) {
        pan = b->op[o].id == FSB_PAN ? b->op[o].val : pan;
        width = b->op[o].id == FSB_WIDTH ? b->op[o].val : width;
        pos = b->op[o].id == FSB_POSITION ? b->op[o].val : pos;
      }
      op_put(b, r, b->op[o].id, b->op[o].src, b->op[o].val);
    }
    op_put(b, l, FSB_PAN, FSB_SET, lim(pan + pos - width, -1000, 1000));
    op_put(b, r, FSB_PAN, FSB_SET, lim(pan + pos + width, -1000, 1000));
  }
  b->stereo = stereo;
  double lo = 5500, hi = max_rate, cap = 1e9;
  if (total(b, hi, cap) > capacity) {       /* the best rate that fits, the same for all */
    if (total(b, lo * 2, cap) > capacity) { /* under 11 kHz: rather shorter */
      double a = 0.02, z = 60;
      lo *= 2;
      for (int k = 0; k < 24; k++) {
        double m = (a + z) / 2;
        if (total(b, lo, m) > capacity) {
          z = m;
        } else {
          a = m;
        }
      }
      cap = a;
      hi = lo;
      if (total(b, hi, cap) > capacity) { /* the loops alone are too much */
        lo = 2000;
        for (int k = 0; k < 24; k++) {
          double m = (lo + hi) / 2;
          if (total(b, m, cap) > capacity) {
            hi = m;
          } else {
            lo = m;
          }
        }
        hi = lo;
      }
    } else {
      lo *= 2;
      for (int k = 0; k < 24; k++) {
        double m = (lo + hi) / 2;
        if (total(b, m, cap) > capacity) {
          hi = m;
        } else {
          lo = m;
        }
      }
      hi = lo;
    }
  }
  b->out_n = total(b, hi, cap);
  if (b->out_n > capacity) {
    say(b, "too much for the store", "");
    return 0;
  }
  b->out = take(b, b->out_n + 16);
  if (!b->out) {
    return 0;
  }
  b->planned = 1;
  b->capacity = b->out_n;
  /* where each one goes: after the tables */
  uint32_t at = tables_size(b);
  for (int i = 0; i < b->regs; i++) {
    at += (uint32_t)b->reg[i].n * 4u;
  }
  for (int i = 0; i < b->smps; i++) {
    b->smp[i].s.data = at;
    at += b->smp[i].state ? b->smp[i].bytes : 0;
  }
  return (int)hi;
}
int fsb_seconds_cut(const fsb_t *b) { /* how many samples were made shorter */
  int n = 0;
  for (int i = 0; i < b->smps; i++) {
    n += b->smp[i].faded;
  }
  return n;
}

static const uint16_t STEP[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

typedef struct {
  const float *x;
  smp_t *s;
  int32_t a, z, end; /* the loop in the file, where it ends */
  int32_t fade;      /* loop_crossfade, frames */
} wave_t;
static double raw_frame(const wave_t *w, int32_t k) {
  smp_t *s = w->s;
  if (k < 0 || k >= w->end) {
    return 0;
  }
  k = s->reverse ? w->end - 1 - k : k;
  const float *f = w->x + (uint32_t)k * s->channels;
  if (s->channels == 1) {
    return f[0];
  }
  return s->channel == 1 ? f[0] : s->channel == 2 ? f[1]
                                                  : (f[0] + f[1]) * 0.5;
}

static double at_frame(const wave_t *w, int32_t k) { /* frame k of the file, as it will sound: round the loop, 0 outside */
  smp_t *s = w->s;
  int32_t round = w->z - w->a;
  if (s->l1 && !s->tail && k >= w->z) {
    k = w->a + (k - w->a) % round;
  }
  double y = raw_frame(w, k);
  if (s->l1 && w->fade && k < w->z && k >= w->z - w->fade) { /* the loop's end fades into what comes before its start */
    double t = (double)(k - (w->z - w->fade) + 1) / w->fade;
    y = y * (1 - t) + raw_frame(w, k - round) * t;
  }
  return y;
}

void fsb_sample_pcm(fsb_t *b, int i, const float *pcm) {
  smp_t *s = &b->smp[i];
  if (!b->planned || !s->state) {
    return;
  }
  wave_t w = {pcm, s, 0, 0, s->end > 0 && s->end < (int32_t)s->frames ? s->end : (int32_t)s->frames, 0};
  if (s->l1) {
    w.a = s->loop1 > 0 ? (s->loop0 < 0 ? 0 : s->loop0) : s->f_loop0;
    w.z = s->loop1 > 0 ? s->loop1 : s->f_loop1;
    w.z = w.z > (int32_t)s->frames ? (int32_t)s->frames : w.z;
    w.fade = lim(s->fade * s->rate, 0, w.a < w.z - w.a ? w.a : w.z - w.a);
  }
  int straight = s->ratio > 0.999999 && s->ratio < 1.000001;
  double cut = s->ratio < 1 ? s->ratio * 0.95 : 0.98, half = straight ? 0 : 12 / cut;
  uint8_t *out = b->out + s->s.data;
  int32_t pred = 0, idx = 0;
  fsb_key_t *keys = 0;
  if (s->fmt == FSB_ADPCM) {
    double d = (at_frame(&w, s->start + 1) - at_frame(&w, s->start)) * 32768;
    d = d < 0 ? -d : d;
    while (idx < 88 && STEP[idx] < d) {
      idx++;
    }
    pred = lim(at_frame(&w, s->start) * 32767, -32768, 32767);
    s->s.pred0 = (int16_t)pred, s->s.idx0 = (uint8_t)idx;
    s->s.frames = s->s.data + (((s->len + 1) / 2 + 3) & ~3u);
    keys = (fsb_key_t *)(b->out + s->s.frames);
  }
  uint32_t fade = s->faded ? s->len / 4 : 0;
  for (uint32_t k = 0; k < s->len; k++) {
    double p = ((double)k - s->l0) / s->ratio + w.a, y = 0;
    if (!s->l1) {
      p = k / s->ratio + s->start;
    }
    if (straight) {
      y = at_frame(&w, rnd(p));
    } else { /* a windowed sinc */
      double g = 0;
      for (int32_t m = (int32_t)fl(p - half) + 1; m <= p + half; m++) {
        double d = m - p, x = d * cut, win = 0.5 + 0.5 * sn(d / half + 0.5), c = (x > -1e-6 && x < 1e-6 ? 1 : sn(x) / (3.14159265358979 * x)) * win;
        y += at_frame(&w, m) * c;
        g += c;
      }
      y /= g;
    }
    if (fade && s->len - k < fade) {
      y *= (double)(s->len - k) / fade;
    }
    int32_t v = lim(y * 32767, -32768, 32767);
    if (s->fmt == FSB_PCM16) {
      ((int16_t *)out)[k] = (int16_t)v;
      continue;
    }
    if (k % FSB_KEYFRAME == 0) {
      keys[k / FSB_KEYFRAME] = (fsb_key_t){(int16_t)pred, (uint8_t)idx, 0};
    }
    if (k == s->l0) {
      s->s.loop_pred = (int16_t)pred, s->s.loop_idx = (uint8_t)idx;
    }
    static const int8_t MOVE[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    int32_t step = STEP[idx], d = v - pred, code = d < 0 ? 8 : 0, diff = step >> 3;
    d = d < 0 ? -d : d;
    if (d >= step) {
      code |= 4, d -= step, diff += step;
    }
    if (d >= step >> 1) {
      code |= 2, d -= step >> 1, diff += step >> 1;
    }
    if (d >= step >> 2) {
      code |= 1, diff += step >> 2;
    }
    pred = lim(code & 8 ? pred - diff : pred + diff, -32768, 32767);
    idx += MOVE[code & 7];
    idx = idx < 0 ? 0 : idx > 88 ? 88
                                 : idx;
    out[k >> 1] = (uint8_t)(k & 1 ? out[k >> 1] | code << 4 : code);
  }
  if (keys && s->len % FSB_KEYFRAME == 0) {
    keys[s->len / FSB_KEYFRAME] = (fsb_key_t){(int16_t)pred, (uint8_t)idx, 0};
  }
  s->state = 2;
}

/* ---- the bank */
const uint8_t *fsb_finish(fsb_t *b, uint32_t *size) {
  *size = 0;
  if (!b->planned || b->fail) {
    return 0;
  }
  fsb_head_t *h = (fsb_head_t *)b->out;
  fsb_inst_t *in = (fsb_inst_t *)(h + 1);
  fsb_region_t *re = (fsb_region_t *)(in + b->insts);
  fsb_op_t *op = (fsb_op_t *)(re + b->regs);
  uint32_t ops = 0;
  int regs = 0;
  uint32_t all = 0;
  for (int i = 0; i < b->regs; i++) {
    all += (uint32_t)b->reg[i].n;
  }
  for (int i = 0; i < b->insts; i++) {
    in[i] = b->inst[i];
    in[i].first = (uint16_t)regs;
    for (int k = 0; k < b->regs; k++) {
      const reg_t *r = &b->reg[k];
      const smp_t *s = r->sample >= 0 ? &b->smp[r->sample] : 0;
      if (r->inst != i) {
        continue;
      }
      if (s && s->state != 2) {
        say(b, "missing: ", s->path);
        continue;
      }
      fsb_region_t *q = &re[regs++];
      *q = (fsb_region_t){r->lokey, r->hikey, r->lovel, r->hivel, (uint16_t)(s ? r->sample : FSB_GEN + r->gen - 1), 0, ops};
      for (int o = r->ops, n = 0; n < r->n; n++, o = b->op[o].next) {
        int32_t v = b->op[o].val;
        int id = b->op[o].id;
        if (id == FSB_OFFSET || id == FSB_OFFSET_RANDOM) {
          v -= s && id == FSB_OFFSET && b->op[o].src == FSB_SET ? s->start : 0;
          v = rnd(v * (s ? s->ratio : 1) / 4);
        }
        if (id == FSB_KEYCENTER && r->center_auto && s && s->root >= 0) {
          v = s->root;
        }
        if (id == FSB_WIDTH || id == FSB_POSITION) {
          continue; /* (they are in the two sides' pans) */
        }
        op[ops++] = (fsb_op_t){(uint8_t)id, b->op[o].src, (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767
                                                                                                    : v)};
      }
      q->ops = (uint16_t)(ops - q->first);
    }
    in[i].regions = (uint16_t)(regs - in[i].first);
  }
  /* (regions and opcodes left out leave a gap: the counts stay as planned, so the samples keep their place) */
  for (int k = regs; k < b->regs; k++) {
    re[k] = (fsb_region_t){1, 0, 1, 0, FSB_GEN_SILENCE, 0, 0};
  }
  for (; ops < all; ops++) {
    op[ops] = (fsb_op_t){0xFF, 0, 0};
  }
  fsb_smp_t *sm = (fsb_smp_t *)(op + all);
  for (int i = 0; i < b->smps; i++) {
    smp_t *s = &b->smp[i];
    if (s->state != 2) { /* missing: a sample of silence nothing refers to */
      s->s = (fsb_smp_t){0, 1, 22050 << 8, 0, 0, 0, FSB_PCM16, 0, 0, 0, 60, 0};
    } else {
      s->s.len = s->len;
      s->s.rate = (uint32_t)rnd(s->out_rate * 256);
      s->s.loop0 = s->l0, s->s.loop1 = s->l1;
      s->s.fmt = s->fmt;
      s->s.center = (uint8_t)(s->root < 0 ? 60 : s->root);
    }
    sm[i] = s->s;
  }
  copy(sm + b->smps, b->voice, 128u * (uint32_t)b->voices);
  *h = (fsb_head_t){FSB_MAGIC, b->out_n, (uint16_t)b->insts, (uint16_t)b->regs, (uint16_t)b->smps, (uint16_t)b->voices, all, 0};
  *size = b->out_n;
  return b->out;
}
