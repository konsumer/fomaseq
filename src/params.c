/* fomaseq: every parameter by number (song.h P_*): what the knobs, the automation and MIDI controllers move, its range,
 * its name and how its value reads. */
#include "song.h"

static const char *const MACHINE_NAME[MACHINES] = {"SAMPLER", "DX7", "ANALOG", "LOFI", "TRIO", "WHEEL", "NOISE", "PHASE", "VOICE", "PHYS", "STRING", "SSAW", "808", "909", "SDS", "CR78", "MIDI"};
static const char *const DRUM_PARAM[4] = {"TUNE", "DCAY", "TONE", "XTRA"};
static const char *const SAMPLER_PARAM[8] = {"CUT", "RESO", "FENV", "ATCK", "DCAY", "RLSE", "STRT", "VIBR"};
static const char *const DX_PARAM[8] = {"BRIT", "FDBK", "ATCK", "DCAY", "VIBR", "TREM", "-", "-"};
static const char *const OUTS[] = {"MAIN", "BUS1", "BUS2", "BUS3", "BUS4", "NONE"};
static const char *const ONOFF[] = {"OFF", "ON"};
static const char *const FTYPES[] = {"LP", "BP", "HP", "NOTCH"};
static const char *const LIGHTS[] = {"ALL", "KEYS", "OFF"};
static const char *const CLICKS[] = {"OFF", "REC", "ON"};
static const char *const SYNCS[] = {"INT", "USB", "TRS", "ANY"};
static const char *const INS[] = {"ANY", "USB", "TRS"};

/* names, a range and a default for the plain ones; at: where a byte of it lies in track_t (-1: elsewhere) */
typedef struct {
  const char *name;
  int16_t lo, hi;
} range_t;
static const range_t TRACK_P[P_TRACK_AUTO] = {
    [P_ATK] = {"ATCK", 0, 127},
    [P_DEC] = {"DCAY", 0, 127},
    [P_SUS] = {"SUST", 0, 127},
    [P_REL] = {"RLSE", 0, 127},
    [P_FENV] = {"FENV", -64, 63},
    [P_FTYPE] = {"FTYP", 0, 3},
    [P_LEVEL] = {"LEVL", 0, 127},
    [P_PAN] = {"PAN", 0, 127},
    [P_SEND1] = {"SND1", 0, 127},
    [P_SEND2] = {"SND2", 0, 127},
    [P_SEND3] = {"SND3", 0, 127},
    [P_SEND4] = {"SND4", 0, 127},
    [P_GLIDE] = {"GLID", 0, 127},
    [P_SEMI] = {"SEMI", -24, 24},
    [P_CENTS] = {"FINE", -50, 50},
    [P_CC1] = {"CC1", 0, 127},
    [P_CC2] = {"CC2", 0, 127},
    [P_CC3] = {"CC3", 0, 127},
    [P_CC4] = {"CC4", 0, 127},
};
static const range_t CONTROL_P[4] = {{"MOD", 0, 127}, {"BEND", -8192, 8191}, {"EXPR", 0, 127}, {"BRIT", 0, 127}};
static const range_t OTHER_P[P_LOOP_LEN + 1 - P_MACHINE] = {
    [P_MACHINE - P_MACHINE] = {"TYPE", 0, MACHINES - 1},
    [P_PROG -
        P_MACHINE] = {"SOUND", 0, 127},
    [P_OUT -
        P_MACHINE] = {"OUT", 0, BUSES},
    [P_MONO -
        P_MACHINE] = {"MONO", 0, 1},
    [P_BENDR -
        P_MACHINE] = {"BNDR", 0, 24},
    [P_MCH -
        P_MACHINE] = {"CHAN", 0, 15},
    [P_RXCH -
        P_MACHINE] = {"RECV", 0, 16},
    [P_CCN1 -
        P_MACHINE] = {"NUM1", 0, 119},
    [P_CCN2 -
        P_MACHINE] = {"NUM2", 0, 119},
    [P_CCN3 -
        P_MACHINE] = {"NUM3", 0, 119},
    [P_CCN4 -
        P_MACHINE] = {"NUM4", 0, 119},
    [P_MUTE -
        P_MACHINE] = {"MUTE", 0, 1},
    [P_SOLO -
        P_MACHINE] = {"SOLO", 0, 1},
    [P_SWING -
        P_MACHINE] = {"SWNG", 0, 100},
    [P_BEATS -
        P_MACHINE] = {"METR", 1, 16},
    [P_THEME -
        P_MACHINE] = {"THEM", 0, 255},
    [P_LIGHTS -
        P_MACHINE] = {"LEDS", 0, 2},
    [P_CLOCK -
        P_MACHINE] = {"SEND", 0, 1},
    [P_SYNC -
        P_MACHINE] = {"SYNC", 0, 3},
    [P_MIDIIN -
        P_MACHINE] = {"MIDI", 0, 2},
    [P_SELCH -
        P_MACHINE] = {"SLCH", 0, 16},
    [P_CLICK -
        P_MACHINE] = {"CLIK", 0, 2},
    [P_QUANT -
        P_MACHINE] = {"QUNT", 0, QUANTS - 1},
    [P_LOOP -
        P_MACHINE] = {"LOOP", 0, 1},
    [P_LOOP_AT -
        P_MACHINE] = {"FROM", 0, 9999},
    [P_LOOP_LEN -
        P_MACHINE] = {"LEN", 1, 9999},
};

/* the DX7 voice's bytes: an operator's 21, then the voice's (as its SysEx) */
static const range_t DX_OP[21] = {{"R1", 0, 99}, {"R2", 0, 99}, {"R3", 0, 99}, {"R4", 0, 99}, {"L1", 0, 99}, {"L2", 0, 99}, {"L3", 0, 99}, {"L4", 0, 99}, {"BRKP", 0, 99}, {"LDEP", 0, 99}, {"RDEP", 0, 99}, {"LCRV", 0, 3}, {"RCRV", 0, 3}, {"RSCL", 0, 7}, {"AMS", 0, 3}, {"VELO", 0, 7}, {"LEVL", 0, 99}, {"MODE", 0, 1}, {"CORS", 0, 31}, {"FINE", 0, 99}, {"DTUN", 0, 14}};
static const range_t DX_V[19] = {{"PR1", 0, 99}, {"PR2", 0, 99}, {"PR3", 0, 99}, {"PR4", 0, 99}, {"PL1", 0, 99}, {"PL2", 0, 99}, {"PL3", 0, 99}, {"PL4", 0, 99}, {"ALGO", 0, 31}, {"FDBK", 0, 7}, {"SYNC", 0, 1}, {"LSPD", 0, 99}, {"LDLY", 0, 99}, {"PMD", 0, 99}, {"AMD", 0, 99}, {"LSYN", 0, 1}, {"WAVE", 0, 5}, {"PMS", 0, 7}, {"TRSP", 0, 48}};
static const char *const DX_CURVE[4] = {"-LIN", "-EXP", "+EXP", "+LIN"};
static const char *const DX_WAVE[6] = {"TRI", "SAWD", "SAWU", "SQR", "SINE", "S+H"};

static uint8_t *bus_byte(int id) { /* the bus parameter's byte in the song */
  if (id >= P_BUS && id < P_TEMPO) {
    bus_t *b = &song.bus[(id - P_BUS) / P_BUS_N];
    int k = (id - P_BUS) % P_BUS_N;
    return k < 8 ? &b->p[k >> 2][k & 3] : k == 8 ? &b->level
                                                 : &b->pan;
  }
  if (id >= P_BUS_TYPE && id < P_BUS_SEND) {
    return &song.bus[(id - P_BUS_TYPE) / SLOTS].type[(id - P_BUS_TYPE) % SLOTS];
  }
  if (id >= P_BUS_SEND && id < P_BUS_OUT) {
    return &song.bus[(id - P_BUS_SEND) / BUSES].send[(id - P_BUS_SEND) % BUSES];
  }
  if (id >= P_BUS_OUT && id < P_BUS_MUTE) {
    return &song.bus[id - P_BUS_OUT].out;
  }
  if (id >= P_BUS_MUTE && id < P_BUS_MUTE + BUSES + 1) {
    return &song.bus[id - P_BUS_MUTE].mute;
  }
  return 0;
}

static uint8_t *track_byte(track_t *d, int id) {
  switch (id) {
    case P_ATK:
      return &d->atk;
    case P_DEC:
      return &d->dec;
    case P_SUS:
      return &d->sus;
    case P_REL:
      return &d->rel;
    case P_FTYPE:
      return &d->ftype;
    case P_LEVEL:
      return &d->level;
    case P_PAN:
      return &d->pan;
    case P_GLIDE:
      return &d->glide;
    case P_MACHINE:
      return &d->machine;
    case P_PROG:
      return &d->prog;
    case P_OUT:
      return &d->out;
    case P_MONO:
      return &d->mono;
    case P_BENDR:
      return &d->bend;
    case P_MCH:
      return &d->mch;
    case P_RXCH:
      return &d->rxch;
    case P_BEATS:
      return &song.beats;
    case P_THEME:
      return &song.theme;
    case P_LIGHTS:
      return &song.lights;
    case P_CLOCK:
      return &song.clock;
    case P_SYNC:
      return &song.sync;
    case P_MIDIIN:
      return &song.midiin;
    case P_SELCH:
      return &song.selch;
    case P_CLICK:
      return &song.click;
    case P_QUANT:
      return &song.quant;
    case P_LOOP:
      return &song.loop;
    default:
      break;
  }
  if (id >= P_SEND1 && id <= P_SEND4) {
    return &d->send[id - P_SEND1];
  }
  if (id >= P_CC1 && id <= P_CC4) {
    return &d->cc[id - P_CC1];
  }
  if (id >= P_CCN1 && id <= P_CCN4) {
    return &d->ccn[id - P_CCN1];
  }
  if (id >= P_DX && id < P_DX + 145) {
    return &d->data[id - P_DX];
  }
  return 0;
}

int param_get(int t, int id) {
  track_t *d = &song.track[t];
  if (id <= P_E7) {
    return d->e[id];
  }
  const uint8_t *b = track_byte(d, id);
  b = b ? b : bus_byte(id);
  if (b) {
    return id >= P_BUS_OUT && id < P_BUS_MUTE && *b == 0xFF ? BUSES + 1 : *b;
  }
  switch (id) {
    case P_FENV:
      return d->fenv;
    case P_SEMI:
      return d->semi;
    case P_CENTS:
      return d->cents;
    case P_MOD:
      return cc_now[t][1];
    case P_BEND:
      return bend_now[t];
    case P_EXPR:
      return cc_now[t][11];
    case P_BRIGHT:
      return cc_now[t][74];
    case P_TEMPO:
      return song.bpm10;
    case P_MUTE:
      return song.mute >> t & 1;
    case P_SOLO:
      return song.solo >> t & 1;
    case P_SWING:
      return song.swing;
    case P_LOOP_AT:
      return song.loop_at;
    case P_LOOP_LEN:
      return song.loop_len;
    default:
      return 0;
  }
}

void param_range(int t, int id, int *lo, int *hi) {
  int m = song.track[t].machine;
  const range_t *r = 0;
  *lo = 0, *hi = 127;
  if (id <= P_E7) {
    if (IS_ENGINE(m)) {
      synth_param_t p;
      synth_param(t, id, &p);
      *lo = p.lo, *hi = p.hi;
    } else if (m == M_SAMPLER || m == M_DX7) {
      if (m == M_DX7 ? id < 4 : id < 6) {
        *lo = -64, *hi = 63;
      }
    }
    return;
  }
  if (id < P_TRACK_AUTO) {
    r = &TRACK_P[id];
  } else if (id <= P_BRIGHT) {
    r = &CONTROL_P[id - P_MOD];
  } else if (id >= P_MACHINE && id <= P_LOOP_LEN) {
    r = &OTHER_P[id - P_MACHINE];
  } else if (id >= P_DX && id < P_DX + 145) {
    r = id < P_DX + 126 ? &DX_OP[(id - P_DX) % 21] : &DX_V[id - P_DX - 126];
  }
  if (r) {
    *lo = r->lo, *hi = r->hi;
  } else if (id == P_TEMPO) {
    *lo = 200, *hi = 3000;
  } else if (id >= P_BUS_TYPE && id < P_BUS_SEND) {
    *hi = FXS - 1;
  } else if (id >= P_BUS_OUT && id < P_BUS_MUTE) {
    *hi = BUSES + 1;
  } else if (id >= P_BUS_MUTE && id < P_BUS_MUTE + BUSES + 1) {
    *hi = 1;
  }
  if (id == P_PROG) {
    *hi = m == M_SAMPLER ? bank_insts() - 1 : m == M_DX7 ? bank_voices() - 1
                                          : IS_ENGINE(m) ? synth_presets(m - M_ANALOG) - 1
                                          : m == M_MIDI  ? 128
                                                         : 0;
    *hi = *hi < 0 ? 0 : *hi > 255 ? 255
                                  : *hi;
  }
}

static void sound_load(int t) { /* the track's preset, its machine's own */
  track_t *d = &song.track[t];
  if (d->machine == M_DX7) {
    bank_voice(d->prog, d->data);
  } else if (d->machine == M_SAMPLER) {
    const char *n = bank_inst_name(d->prog);
    int k = 0;
    for (; k < FSB_NAME - 1 && n[k]; k++) {
      d->data[k] = (uint8_t)n[k];
    }
    d->data[k] = 0;
  } else if (IS_ENGINE(d->machine)) {
    synth_load(t, d->prog);
  }
}

void param_set(int t, int id, int v) {
  track_t *d = &song.track[t];
  int lo, hi;
  if (id == P_MACHINE) {
    v = clampi(v, 0, MACHINES - 1);
    d->machine = (uint8_t)v;
    d->prog = 0;
    d->mono = 0;
    d->glide = 0;
    for (int k = 0; k < 8; k++) {
      d->e[k] = IS_DRUMS(v) && k < 4 ? 64 : 0;
    }
    sound_load(t);
    live_reset(t);
    return;
  }
  param_range(t, id, &lo, &hi);
  v = clampi(v, lo, hi);
  if (id <= P_E7) {
    d->e[id] = (int8_t)v;
    return;
  }
  if (id == P_PROG) {
    d->prog = (uint8_t)v;
    sound_load(t);
    if (d->machine != M_MIDI) {
      live_reset(t);
    }
    return;
  }
  uint8_t *b = track_byte(d, id);
  b = b ? b : bus_byte(id);
  if (b) {
    *b = id >= P_BUS_OUT && id < P_BUS_MUTE && v == BUSES + 1 ? 0xFF : (uint8_t)v;
    if (id >= P_BUS_TYPE && id < P_BUS_SEND) { /* another effect: with its own settings */
      int bus = (id - P_BUS_TYPE) / SLOTS, slot = (id - P_BUS_TYPE) % SLOTS;
      for (int k = 0; k < 4; k++) {
        song.bus[bus].p[slot][k] = FX_DEFAULT[v][k];
      }
    }
    if (id >= P_CC1 && id <= P_CC4) {
      live_cc(t, d->ccn[id - P_CC1] & 127, v);
    }
    return;
  }
  switch (id) {
    case P_FENV:
      d->fenv = (int8_t)v;
      break;
    case P_SEMI:
      d->semi = (int8_t)v;
      break;
    case P_CENTS:
      d->cents = (int8_t)v;
      break;
    case P_MOD:
      live_cc(t, 1, v);
      break;
    case P_BEND:
      live_bend(t, v);
      break;
    case P_EXPR:
      live_cc(t, 11, v);
      break;
    case P_BRIGHT:
      live_cc(t, 74, v);
      break;
    case P_TEMPO:
      song.bpm10 = (uint16_t)v;
      clock_tempo((uint32_t)v * 10u);
      break;
    case P_MUTE:
      song.mute = (uint16_t)((song.mute & ~(1u << t)) | (uint32_t)v << t);
      break;
    case P_SOLO:
      song.solo = (uint16_t)((song.solo & ~(1u << t)) | (uint32_t)v << t);
      break;
    case P_SWING:
      song.swing = (uint16_t)v;
      break;
    case P_LOOP_AT:
      song.loop_at = (uint16_t)v;
      break;
    case P_LOOP_LEN:
      song.loop_len = (uint16_t)v;
      break;
    default:
      break;
  }
}

int param_scaled(int t, int id, int v7) {
  int lo, hi;
  param_range(t, id, &lo, &hi);
  return lo + (v7 * (hi - lo) + 63) / 127;
}
int param_to7(int t, int id, int v) {
  int lo, hi;
  param_range(t, id, &lo, &hi);
  return hi > lo ? clampi(((v - lo) * 127 + (hi - lo) / 2) / (hi - lo), 0, 127) : 0;
}

const char *param_name(int t, int id) {
  int m = song.track[t].machine;
  if (id <= P_E7) {
    if (IS_ENGINE(m)) {
      synth_param_t p;
      synth_param(t, id, &p);
      return p.name;
    }
    return m == M_SAMPLER ? SAMPLER_PARAM[id] : m == M_DX7          ? DX_PARAM[id]
                                            : IS_DRUMS(m) && id < 4 ? DRUM_PARAM[id]
                                                                    : "-";
  }
  if (id < P_TRACK_AUTO) {
    return TRACK_P[id].name;
  }
  if (id <= P_BRIGHT) {
    return CONTROL_P[id - P_MOD].name;
  }
  if (id >= P_BUS && id < P_TEMPO) {
    int k = (id - P_BUS) % P_BUS_N;
    return k < 8 ? FX_PARAM[song.bus[(id - P_BUS) / P_BUS_N].type[k >> 2]][k & 3] : k == 8 ? "LEVL"
                                                                                           : "PAN";
  }
  if (id == P_TEMPO) {
    return "BPM";
  }
  if (id >= P_MACHINE && id <= P_LOOP_LEN) {
    return id == P_PROG && m == M_MIDI ? "PROG" : OTHER_P[id - P_MACHINE].name;
  }
  if (id >= P_BUS_TYPE && id < P_BUS_SEND) {
    return (id - P_BUS_TYPE) % SLOTS ? "FX2" : "FX1";
  }
  if (id >= P_BUS_SEND && id < P_BUS_OUT) {
    static const char *const TO[BUSES] = {"TO 1", "TO 2", "TO 3", "TO 4"};
    return TO[(id - P_BUS_SEND) % BUSES];
  }
  if (id >= P_BUS_OUT && id < P_BUS_MUTE) {
    return "OUT";
  }
  if (id >= P_BUS_MUTE && id < P_BUS_MUTE + BUSES + 1) {
    return "MUTE";
  }
  if (id >= P_DX && id < P_DX + 145) {
    return id < P_DX + 126 ? DX_OP[(id - P_DX) % 21].name : DX_V[id - P_DX - 126].name;
  }
  return "";
}

static char *put(char *o, const char *s) {
  for (int n = 0; *s && n < 11; n++) {
    *o++ = *s++;
  }
  *o = 0;
  return o;
}
static void signed_text(char *o, int v) {
  if (v > 0) {
    *o++ = '+';
  }
  format_int(o, v);
}

void param_text(int t, int id, int v, char *out) { /* out: 12 */
  const track_t *d = &song.track[t];
  int m = d->machine;
  const char *name = 0;
  if (id <= P_E7) {
    if (IS_ENGINE(m)) {
      synth_param_t p;
      synth_param(t, id, &p);
      if (p.names && v >= p.lo) {
        name = p.names[v - p.lo];
      } else if (p.semi) {
        signed_text(out, v);
        return;
      }
    } else if (!IS_DRUMS(m) && (m == M_DX7 ? id < 4 : id < 6)) {
      signed_text(out, v);
      return;
    }
  } else if (id == P_PAN || (id >= P_BUS && id < P_TEMPO && (id - P_BUS) % P_BUS_N == 9)) {
    out[0] = v < 64 ? 'L' : 'R';
    format_int(out + 1, v < 64 ? 64 - v : v - 64);
    name = v == 64 ? "MID" : 0;
    if (!name) {
      return;
    }
  } else if (id == P_FENV || id == P_SEMI || id == P_CENTS) {
    signed_text(out, v);
    return;
  } else if (id == P_FTYPE) {
    name = FTYPES[v & 3];
  } else if (id == P_TEMPO) {
    format_int(out, v / 10);
    char *o = out;
    while (*o) {
      o++;
    }
    *o++ = '.', *o++ = (char)('0' + v % 10), *o = 0;
    return;
  } else if (id >= P_BUS && id < P_TEMPO) {
    int b = (id - P_BUS) / P_BUS_N, k = (id - P_BUS) % P_BUS_N;
    if (k < 8) {
      static const char *const DIV[16] = {"1/128", "1/96", "1/64", "1/48", "1/64.", "1/32", "1/24", "1/32.", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.", "1/4", "1/4."};
      int f = song.bus[b].type[k >> 2], p = k & 3;
      if (f == FX_DELAY && p == 0) {
        name = DIV[v >> 3];
      } else if (f == FX_DRIVE && p == 0) {
        name = DRIVE_NAME[v * DRIVES >> 7];
      } else if (f == FX_DUCK && p == 0) {
        out[0] = 'T';
        format_int(out + 1, (v * TRACKS >> 7) + 1);
        return;
      } else if (f == FX_FILTER && p == 0) {
        name = v == 64 ? "OPEN" : 0;
        if (!name) {
          put(out, v < 64 ? "LP " : "HP ");
          format_int(out + 3, v < 64 ? v : v - 64);
          return;
        }
      } else if (f == FX_EQ && p < 3) {
        signed_text(out, (v - 64) * 24 / 100);
        return;
      } else if (f == FX_OFF) {
        name = "-";
      }
    }
  } else if (id == P_MACHINE) {
    name = MACHINE_NAME[v];
  } else if (id == P_PROG) {
    if (m == M_SAMPLER) {
      name = bank_inst_name(v);
    } else if (m == M_DX7) {
      bank_voice_name(v, out);
      return;
    } else if (IS_ENGINE(m)) {
      name = synth_preset_name(m - M_ANALOG, v);
    } else if (m == M_MIDI) {
      name = v ? 0 : "-";
    } else {
      name = "-";
    }
  } else if (id == P_OUT) {
    name = OUTS[v];
  } else if (id >= P_BUS_OUT && id < P_BUS_MUTE) {
    name = id - P_BUS_OUT == MASTER ? "-" : OUTS[v];
  } else if (id == P_MONO || id == P_MUTE || id == P_SOLO || id == P_CLOCK || id == P_LOOP || id >= P_BUS_MUTE) {
    if (id < P_DX) {
      name = ONOFF[v & 1];
    }
  } else if (id == P_BENDR && !v) {
    name = "OWN";
  } else if (id == P_MCH) {
    v++;
  } else if ((id == P_RXCH || id == P_SELCH) && !v) {
    name = "OFF";
  } else if (id == P_LIGHTS) {
    name = LIGHTS[v % 3];
  } else if (id == P_CLICK) {
    name = CLICKS[v % 3];
  } else if (id == P_SYNC) {
    name = SYNCS[v & 3];
  } else if (id == P_MIDIIN) {
    name = INS[v % 3];
  } else if (id == P_QUANT) {
    name = QUANT_NAME[v];
  } else if (id >= P_BUS_TYPE && id < P_BUS_SEND) {
    name = FX_NAME[v];
  }
  if (id >= P_DX && id < P_DX + 145) {
    int k = id - P_DX, o = k % 21;
    if (k < 126) {
      name = o == 11 || o == 12 ? DX_CURVE[v & 3] : o == 17 ? (v ? "FIX" : "RATIO")
                                                            : 0;
      if (o == 20) {
        signed_text(out, v - 7);
        return;
      }
    } else if (k == 134) {
      v++;
    } else if (k == 136 || k == 141) {
      name = ONOFF[v & 1];
    } else if (k == 142) {
      name = DX_WAVE[v % 6];
    } else if (k == 144) {
      signed_text(out, v - 24);
      return;
    }
  }
  if (name) {
    put(out, name);
  } else {
    format_int(out, v);
  }
}
