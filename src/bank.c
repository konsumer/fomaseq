/* fomaseq's bank: what the store (fm1.h, filled over USB by the page's Library tab or fm1buddy) holds, checked once so
 * audio() can read it as it is. It's one of
 *   "FSB1"  fomaseq's own (bank/fsbank.h): SFZ instruments, their samples, DX7 voices
 *   "FJB1"  fomajam's kits (folders of .wav files: fm1buddy makes them from a setup's kits/ folder): each kit becomes
 *           an instrument here, made in RAM at power-on
 * and the DX7 voices: the built-in ones (dx7_voices.h), the cartridge (32, once a bank came by SysEx) and the bank's. */
#include "song.h"
#include "dx7_voices.h"

volatile uint8_t bank_gen;

static const uint8_t *bank;
static const fsb_inst_t *insts;
static const fsb_region_t *regions;
static const fsb_op_t *ops;
static const fsb_smp_t *samples;
static const uint8_t *voices;
static uint16_t n_insts, n_regions, n_samples, n_voices;

/* fomajam's kits as instruments */
#define KIT_MAX 4
#define KIT_ENTRIES 108
static fsb_inst_t kit_inst[KIT_MAX];
static fsb_region_t kit_region[KIT_ENTRIES];
static fsb_smp_t kit_sample[KIT_ENTRIES];
static const uint8_t *kit_names; /* the entries, 20 bytes each, their names first */
/* one shot; closed hi-hats (group 1) cut open ones off */
static const fsb_op_t KIT_OPS[] = {{FSB_LOOP, FSB_SET, FSB_LOOP_ONE_SHOT}, {FSB_KEYTRACK, FSB_SET, 0}, {FSB_GROUP, FSB_SET, 1}, {FSB_LOOP, FSB_SET, FSB_LOOP_ONE_SHOT}, {FSB_KEYTRACK, FSB_SET, 0}, {FSB_OFF_BY, FSB_SET, 1}};

/* the General MIDI notes of a kit's voices, in fomajam's order: BD BD2 SD SD2 RS CP LT MT HT CH OH CY RD CB CB2 TB LC MC
 * HC TI MA CL (src/drums.h) */
static const uint8_t GM[22] = {36, 35, 38, 40, 37, 39, 41, 45, 48, 42, 46, 49, 51, 56, 68, 54, 64, 61, 60, 65, 69, 75};

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static int open_fsb(const uint8_t *b, uint32_t size) {
  const fsb_head_t *h = (const fsb_head_t *)b;
  if (size < sizeof *h || h->magic != FSB_MAGIC || h->size > size || h->ops > size / 4u) {
    return 0;
  }
  uint32_t at = sizeof *h, need = at + h->insts * sizeof(fsb_inst_t) + h->regions * sizeof(fsb_region_t) + h->ops * sizeof(fsb_op_t) + h->samples * sizeof(fsb_smp_t) + h->voices * 128u;
  if (need > h->size) {
    return 0;
  }
  const fsb_inst_t *in = (const fsb_inst_t *)(b + at);
  const fsb_region_t *re = (const fsb_region_t *)(in + h->insts);
  const fsb_op_t *op = (const fsb_op_t *)(re + h->regions);
  const fsb_smp_t *sm = (const fsb_smp_t *)(op + h->ops);
  for (int i = 0; i < h->insts; i++) {
    if (in[i].first + in[i].regions > h->regions || in[i].name[FSB_NAME - 1]) {
      return 0;
    }
  }
  for (int i = 0; i < h->regions; i++) {
    if (re[i].first > h->ops || re[i].ops > h->ops - re[i].first || (re[i].sample >= h->samples && re[i].sample < FSB_GEN)) {
      return 0;
    }
  }
  for (int i = 0; i < h->samples; i++) {
    const fsb_smp_t *s = &sm[i];
    uint32_t bytes = s->fmt == FSB_PCM16 ? s->len * 2u : (s->len + 1u) / 2u;
    if (s->fmt > FSB_PCM16 || !s->len || s->len > h->size * 2u || s->data > h->size || bytes > h->size - s->data || s->idx0 > 88 || s->loop_idx > 88 ||
        s->loop1 > s->len || (s->loop1 && s->loop0 >= s->loop1) || (s->data & 1u) || s->rate < 1000u << 8 || s->rate > 96000u << 8) {
      return 0;
    }
    if (s->frames && (s->frames & 3u || s->frames > h->size || (s->len / FSB_KEYFRAME + 1u) * sizeof(fsb_key_t) > h->size - s->frames)) {
      return 0;
    }
  }
  bank = b;
  insts = in, regions = re, ops = op, samples = sm;
  voices = (const uint8_t *)(sm + h->samples);
  n_insts = h->insts, n_regions = h->regions, n_samples = h->samples, n_voices = h->voices;
  return 1;
}

static int open_kits(const uint8_t *b, uint32_t size) {
  if (size < 8 || b[0] != 'F' || b[1] != 'J' || b[2] != 'B' || b[3] != '1' || b[4] > KIT_MAX || b[5] > KIT_ENTRIES) {
    return 0;
  }
  int kits = b[4], entries = b[5];
  const uint8_t *e = b + 8 + 12 * kits;
  if (size < 8u + 12u * kits + 20u * entries) {
    return 0;
  }
  for (int i = 0; i < entries; i++) {
    const uint8_t *p = e + 20 * i;
    uint32_t off = rd32(p + 8), len = rd32(p + 12), rate = p[16] | p[17] << 8;
    if (off > size || !len || len / 2 > size - off || rate < 4000 || rate > 48000 || p[18] > 88) {
      return 0;
    }
    kit_sample[i] = (fsb_smp_t){off, len & ~1u, rate << 8, 0, 0, 0, FSB_ADPCM, p[18], 0, 0, 60, 0};
  }
  for (int k = 0; k < kits; k++) {
    const uint8_t *h = b + 8 + 12 * k;
    if (h[8] + h[9] > entries) {
      return 0;
    }
    fsb_inst_t *in = &kit_inst[k];
    *in = (fsb_inst_t){"", h[8], h[9], 1, 0xFF, 1, 0};
    for (int c = 0; c < 8 && h[c] >= ' ' && h[c] < 127; c++) {
      in->name[c] = (char)h[c];
    }
    for (int i = 0; i < h[9]; i++) {
      int n = h[8] + i, v = e[20 * n + 19], drum = h[10] == 1 && v < 22;
      uint8_t key = drum ? GM[v] : (uint8_t)clampi(KEY_FIRST_NOTE - 12 + i, 0, 127); /* (one a key from the FM-1's first) */
      int hat = drum && v == 9 ? 0 : drum && v == 10 ? 3
                                                     : -1;
      kit_region[n] = (fsb_region_t){key, key, 0, 127, (uint16_t)n, (uint16_t)(hat < 0 ? 2 : 3), (uint32_t)(hat < 0 ? 0 : hat)};
    }
  }
  bank = b;
  insts = kit_inst, regions = kit_region, ops = KIT_OPS, samples = kit_sample;
  kit_names = e;
  n_insts = (uint16_t)kits, n_regions = n_samples = (uint16_t)entries, n_voices = 0;
  return 1;
}

void bank_close(void) {
  n_insts = n_regions = n_samples = n_voices = 0;
  for (int t = 0; t < TRACKS; t++) {
    live_reset(t);
  }
  bank_gen++;
}

void bank_open(void) {
  uint32_t n;
  const uint8_t *b = store_data(&n);
  n_insts = n_regions = n_samples = n_voices = 0;
  kit_names = 0;
  bank = 0;
  if (b && !open_fsb(b, n)) {
    open_kits(b, n);
  }
  bank_gen++;
}

int bank_insts(void) { return n_insts; }
const fsb_inst_t *bank_inst(int i) { return i >= 0 && i < n_insts ? &insts[i] : 0; }
const fsb_region_t *bank_region(int i) { return &regions[i]; }
const fsb_op_t *bank_op(uint32_t i) { return &ops[i]; }
const fsb_smp_t *bank_sample(int i) { return i < n_samples ? &samples[i] : 0; }
const uint8_t *bank_data(void) { return bank; }
const char *bank_inst_name(int i) { return i >= 0 && i < n_insts ? insts[i].name : "NONE"; }
int bank_inst_kit(int i) { return i >= 0 && i < n_insts && insts[i].kit; }

int bank_find(const char *name) {
  for (int i = 0; i < n_insts; i++) {
    int k = 0;
    while (k < FSB_NAME && insts[i].name[k] == name[k] && name[k]) {
      k++;
    }
    if (k && k < FSB_NAME && insts[i].name[k] == name[k]) {
      return i;
    }
  }
  return -1;
}

void bank_kit_name(int inst, int note, char out[8]) {
  const fsb_inst_t *in = bank_inst(inst);
  out[0] = 0;
  for (int i = 0; in && i < in->regions; i++) {
    const fsb_region_t *r = &regions[in->first + i];
    if (note >= r->lokey && note <= r->hikey) {
      if (kit_names) {
        int k = 0;
        for (; k < 6 && kit_names[20 * r->sample + k] >= ' ' && kit_names[20 * r->sample + k] < 127; k++) {
          out[k] = (char)kit_names[20 * r->sample + k];
        }
        out[k] = 0;
      } else {
        out[0] = '#';
        format_int(out + 1, i + 1);
      }
      return;
    }
  }
}

/* ---- DX7 voices */
#define BUILT_IN ((int)(sizeof DX7_VOICES / 128))
int bank_cartridge(void) { return BUILT_IN; }
int bank_voices(void) { return BUILT_IN + 32 * song.cart_on + n_voices; }

static const uint8_t *voice_of(int i) {
  int cart = song.cart_on ? 32 : 0;
  return i < 0 ? 0 : i < BUILT_IN      ? DX7_VOICES[i]
                 : i < BUILT_IN + cart ? song.cartridge + 128 * (i - BUILT_IN)
                 : i < bank_voices()   ? voices + 128 * (i - BUILT_IN - cart)
                                       : 0;
}

int bank_voice(int i, uint8_t vced[DX_BYTES]) {
  const uint8_t *v = voice_of(i);
  if (!v) {
    return 0;
  }
  dx7_unpack(v, vced);
  dx7_valid(vced);
  return 1;
}

void bank_voice_name(int i, char out[11]) {
  const uint8_t *v = voice_of(i);
  int k = 0;
  for (; v && k < 10; k++) {
    uint8_t c = v[118 + k] & 127;
    out[k] = c < ' ' || c == 127 ? ' ' : (char)c;
  }
  while (k && out[k - 1] == ' ') {
    k--;
  }
  out[k] = 0;
}
