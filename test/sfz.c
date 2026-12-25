/* SFZ text in, sound out: bank/fsbank.c makes the bank, src/bank.c and src/sampler.c play it. test/run.sh runs it. */
#include "host.h"
#include "make.h"

/* the "files", made here by name: sine (440 Hz, 2 s), short (0.1 s), dc (steady 0.5), ramp (0 up to 1 over 1 s), wave (one
 * cycle, 100 frames), step (0.25 s silence, then a sine), stereo (440 left, 660 right), noise; LOOP: with a loop of its own */
static float pcm[2 * 44100 * 2];
static int file_make(const char *p, uint32_t *n, int *ch, int32_t *l0, int32_t *l1, int *root) {
  int len = 88200;
  *ch = 1, *l0 = *l1 = 0, *root = -1;
  memset(pcm, 0, sizeof pcm);
  if (strstr(p, "missing")) {
    return 0;
  }
  if (strstr(p, "root57")) {
    *root = 57;
  }
  if (strstr(p, "LOOP")) {
    *l0 = 22050, *l1 = 22050 + 4410;
  }
  if (strstr(p, "short")) {
    len = 4410;
  }
  if (strstr(p, "wave")) {
    len = 100, *l1 = 100;
  }
  if (strstr(p, "ramp")) {
    len = 44100;
  }
  for (int i = 0; i < len; i++) {
    double s = 0.5 * sin(2 * M_PI * 440 * i / 44100);
    if (strstr(p, "wave")) {
      s = 0.5 * sin(2 * M_PI * i / 100);
    } else if (strstr(p, "dc")) {
      s = 0.5;
    } else if (strstr(p, "ramp")) {
      s *= 2.0 * i / len;
    } else if (strstr(p, "step")) {
      s = i < 11025 ? 0 : s;
    } else if (strstr(p, "noise")) {
      s = (int32_t)random32() / 2147483648.0 * 0.3;
    } else if (strstr(p, "low")) {
      s = 0.5 * sin(2 * M_PI * 110 * i / 44100);
    }
    if (strstr(p, "stereo")) {
      *ch = 2;
      pcm[2 * i] = (float)s, pcm[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * 660 * i / 44100));
    } else {
      pcm[i] = (float)s;
    }
  }
  *n = (uint32_t)len;
  return 1;
}

static uint8_t work[24 << 20];
static char last_log[2048];
static int plan_rate;
static int load(const char *text, uint32_t cap, int stereo) { /* text -> the store -> track 1 plays it */
  fsb_t *b = fsb_new(work, sizeof work);
  int got = fsb_sfz(b, "Test", text, (uint32_t)strlen(text), 0), ch, root;
  uint32_t n;
  int32_t l0, l1;
  for (int i = 0; i < fsb_samples(b); i++) {
    if (file_make(fsb_sample_path(b, i), &n, &ch, &l0, &l1, &root)) {
      fsb_sample_info(b, i, 44100, ch, n, l0, l1, root);
    }
  }
  plan_rate = fsb_plan(b, cap, 44100, stereo);
  for (int i = 0; plan_rate && i < fsb_samples(b); i++) {
    if (file_make(fsb_sample_path(b, i), &n, &ch, &l0, &l1, &root)) {
      fsb_sample_pcm(b, i, pcm);
    }
  }
  const uint8_t *bank = fsb_finish(b, &n);
  snprintf(last_log, sizeof last_log, "%s", fsb_log(b));
  store_n = bank ? n : 0;
  CHECK(bank && n <= cap, "a bank of %u bytes in %u", n, cap);
  if (bank) {
    memcpy(store, bank, n);
  }
  song_new();
  for (int i = 0; i <= BUSES; i++) {
    song.bus[i].type[0] = song.bus[i].type[1] = 0;
  }
  bank_open();
  param_set(0, P_MACHINE, M_SAMPLER);
  param_set(0, P_PROG, 0);
  song.track[0].level = 100, song.track[0].pan = 64;
  quiet();
  return got;
}
static double play(int note, int vel, double seconds) { /* its loudness (rms) */
  live_on(0, note, vel);
  record(seconds);
  return rms_of(left, frames / 4, frames);
}
static void stop(int note) {
  live_off(0, note);
  record(0.4);
}
static double cents(double hz, double want) { return hz > 0 ? 1200 * log2(hz / want) : 9999; }
static double db(double a, double b) { return 20 * log10(a / (b > 1e-9 ? b : 1e-9)); }
#define T(s) load("<region> sample=sine.wav key=69 " s, STORE_MAX, 0)
#define NEAR(what, got, want, by)                                                     \
  do {                                                                                \
    double g_ = (got);                                                                \
    CHECK(fabs(g_ - (want)) <= (by), "%s: %.3f, not %.3f", what, g_, (double)(want)); \
  } while (0)

int main(void) {
  run_block();
  /* pitch */
  load("<region> sample=sine.wav pitch_keycenter=69", STORE_MAX, 0);
  for (int n = 45; n <= 93; n += 12) {
    play(n, 127, 0.4);
    NEAR("pitch, by octaves", cents(steps_of(4410, 8000), 440 * pow(2, (n - 69) / 12.0)), 0, 4);
    stop(n);
  }
  load("<region> sample=sine.wav pitch_keycenter=a4 tune=50 transpose=-12", STORE_MAX, 0);
  play(69, 127, 0.4);
  NEAR("tune and transpose", cents(steps_of(4410, 8000), 220), 50, 4);
  load("<region> sample=sine.wav pitch_keycenter=69 pitch_keytrack=0", STORE_MAX, 0);
  play(50, 127, 0.4);
  NEAR("keytrack 0", cents(steps_of(4410, 8000), 440), 0, 4);
  load("<region> sample=sine_root57.wav pitch_keycenter=sample", STORE_MAX, 0);
  play(57, 127, 0.4);
  NEAR("the file's own root", cents(steps_of(4410, 8000), 440), 0, 4);
  T("bend_up=1200 bend_down=-1200");
  live_bend(0, 8191);
  play(69, 127, 0.4);
  NEAR("bend_up", cents(steps_of(4410, 8000), 880), 0, 6);
  T("pitch_oncc20=700");
  live_cc(0, 20, 127);
  play(69, 127, 0.4);
  NEAR("pitch_oncc", cents(steps_of(4410, 8000), 440), 700, 8);
  /* level */
  T("");
  double full = play(69, 127, 0.4);
  CHECK(full > 0.08, "it sounds at all: %f", full);
  stop(69);
  NEAR("velocity 64 (its square)", db(play(69, 64, 0.4), full), 40 * log10(64 / 127.0), 0.8);
  T("volume=-6");
  NEAR("volume=-6", db(play(69, 127, 0.4), full), -6, 0.3);
  T("amp_veltrack=0");
  NEAR("amp_veltrack=0", db(play(69, 10, 0.4), full), 0, 0.3);
  T("amplitude=50");
  NEAR("amplitude=50", db(play(69, 127, 0.4), full), -6, 0.3);
  T("volume_oncc7=-12");
  live_cc(0, 7, 127);
  NEAR("volume_oncc7", db(play(69, 127, 0.4), full), -12, 0.6);
  T("pan=-100");
  play(69, 127, 0.3);
  CHECK(rms_of(right, 4000, frames) < 0.001 && rms_of(left, 4000, frames) > 0.05, "pan=-100: %f %f", rms_of(left, 4000, frames), rms_of(right, 4000, frames));
  load("<control> set_cc20=127 <region> sample=sine.wav key=69 volume_oncc20=-12", STORE_MAX, 0);
  live_reset(0);
  record(0.1);
  NEAR("set_cc", db(play(69, 127, 0.4), full), -12, 0.6);
  /* inheritance and text */
  load("// a comment\n#define $ROOT 69\n#define $VOL -12\n<global> volume=-20 ampeg_release=0.05\n<master> pan=0 <group> volume=$VOL\n<region> sample=my sine.wav key=$ROOT\n<group>\n<region> sample=sine.wav key=70 pitch_keycenter=69\n", STORE_MAX, 0);
  NEAR("a group's own volume, #define, a name with a space", db(play(69, 127, 0.4), full), -12, 0.4);
  stop(69);
  NEAR("back to <global>'s", db(play(70, 127, 0.4), full), -20, 0.4);
  /* zones */
  load("<region> sample=sine.wav lokey=60 hikey=64 lovel=1 hivel=63 pitch_keytrack=0 pitch_keycenter=69\n<region> sample=low.wav lokey=60 hikey=64 lovel=64 hivel=127 pitch_keytrack=0", STORE_MAX, 0);
  play(62, 40, 0.3);
  NEAR("the soft layer", steps_of(4410, 8000), 440, 3);
  stop(62);
  play(62, 100, 0.3);
  NEAR("the loud layer", steps_of(4410, 8000), 110, 2);
  stop(62);
  CHECK(play(65, 100, 0.2) < 0.001 && play(59, 100, 0.2) < 0.001, "outside the zone");
  /* round robin, random */
  load("<group> key=60 seq_length=2 pitch_keycenter=60\n<region> sample=sine.wav seq_position=1\n<region> sample=low.wav seq_position=2", STORE_MAX, 0);
  double rr[4];
  for (int i = 0; i < 4; i++) {
    play(60, 100, 0.3);
    rr[i] = steps_of(4410, 8000);
    stop(60);
  }
  CHECK(fabs(rr[0] - rr[1]) > 200 && fabs(rr[0] - rr[2]) < 3 && fabs(rr[1] - rr[3]) < 3, "round robin: %f %f %f %f", rr[0], rr[1], rr[2], rr[3]);
  load("<group> key=60 pitch_keycenter=60\n<region> sample=sine.wav hirand=0.5\n<region> sample=low.wav lorand=0.5", STORE_MAX, 0);
  int high = 0;
  for (int i = 0; i < 40; i++) {
    live_on(0, 60, 100);
    record(0.12);
    high += steps_of(1500, 3500) > 300;
    live_off(0, 60);
    record(0.05);
  }
  CHECK(high > 8 && high < 32, "random: %d of 40 high", high);
  /* keyswitches */
  load("<global> sw_lokey=24 sw_hikey=25 sw_default=24 key=60 pitch_keycenter=60\n<region> sample=sine.wav sw_last=24\n<region> sample=low.wav sw_last=25", STORE_MAX, 0);
  play(60, 100, 0.3);
  NEAR("sw_default", steps_of(4410, 8000), 440, 3);
  stop(60);
  live_on(0, 25, 100), record(0.05), live_off(0, 25), record(0.05);
  play(60, 100, 0.3);
  NEAR("switched", steps_of(4410, 8000), 110, 2);
  stop(60);
  /* triggers */
  load("<region> sample=sine.wav key=69 trigger=release", STORE_MAX, 0);
  CHECK(play(69, 100, 0.3) < 0.001, "trigger=release waits");
  live_off(0, 69);
  record(0.3);
  CHECK(rms_of(left, 4410, frames) > 0.03, "and sounds at the end: %f", rms_of(left, 4410, frames));
  load("<region> sample=sine.wav trigger=first pitch_keytrack=0\n<region> sample=low.wav trigger=legato pitch_keytrack=0", STORE_MAX, 0);
  play(60, 100, 0.2);
  NEAR("first", steps_of(2000, 6000), 440, 4);
  live_on(0, 64, 100);
  record(0.3);
  CHECK(tone(left, 4410, 8000, 110) > 0.02, "legato joins in");
  /* loop modes */
  load("<region> sample=short.wav key=69", STORE_MAX, 0);
  play(69, 100, 0.5);
  CHECK(peak_of(8820, frames) < 0.001, "no loop: it ends");
  T("loop_mode=loop_continuous loop_start=4410 loop_end=8819");
  play(69, 127, 5);
  NEAR("a loop goes on", db(rms_of(left, 200000, 220000), full), 0, 0.5);
  NEAR("at its pitch", cents(steps_of(200000, 8000), 440), 0, 4);
  T("loop_mode=one_shot");
  live_on(0, 69, 127), record(0.05), live_off(0, 69), record(1);
  NEAR("one_shot ignores the key going up", db(rms_of(left, 20000, 40000), full), 0, 0.5);
  load("<region> sample=wave.wav key=69 pitch_keycenter=69 loop_mode=loop_continuous", STORE_MAX, 0);
  play(69, 127, 1);
  NEAR("a wave of one cycle", steps_of(20000, 16000), 441, 0.6);
  CHECK(tone(left, 20000, 16000, 882) < 0.003, "and clean: %f", tone(left, 20000, 16000, 882));
  load("<region> sample=sineLOOP.wav key=69", STORE_MAX, 0);
  play(69, 127, 4);
  NEAR("the file's own loop", db(rms_of(left, 150000, 170000), full), 0, 0.5);
  load("<region> sample=step.wav key=69 loop_mode=loop_sustain loop_start=100 loop_end=5000 ampeg_release=2", STORE_MAX, 0);
  play(69, 127, 1);
  CHECK(peak_of(0, frames) < 0.002, "loop_sustain stays in its loop: %f", peak_of(0, frames));
  live_off(0, 69);
  record(1);
  CHECK(peak_of(0, frames) > 0.03, "and goes on after it: %f", peak_of(0, frames));
  /* a loop that doesn't fit its wave clicks once a round; a crossfade mends it */
  double jump[2];
  for (int k = 0; k < 2; k++) {
    char text[200];
    snprintf(text, sizeof text, "<region> sample=low.wav key=60 loop_mode=loop_continuous loop_start=20000 loop_end=30150 %s", k ? "loop_crossfade=0.1" : "");
    load(text, STORE_MAX, 0);
    play(60, 127, 2);
    jump[k] = 0;
    for (int i = 10000; i < 80000; i++) {
      jump[k] = fmax(jump[k], fabs(left[i + 1] - 2 * left[i] + left[i - 1]));
    }
  }
  CHECK(jump[1] < jump[0] / 4, "loop_crossfade: a jump of %f, %f without", jump[1], jump[0]);
  /* where it starts and ends */
  load("<region> sample=step.wav key=69 offset=11025", STORE_MAX, 0);
  play(69, 127, 0.3);
  CHECK(first_loud(0.02) >= 0 && first_loud(0.02) < 600, "offset: %d", first_loud(0.02));
  load("<region> sample=step.wav key=69", STORE_MAX, 0);
  play(69, 127, 0.5);
  NEAR("no offset", first_loud(0.02), 11025, 500);
  T("end=11025");
  play(69, 127, 0.6);
  CHECK(peak_of(12000, frames) < 0.001 && peak_of(5000, 10000) > 0.1, "end");
  T("delay=0.2");
  play(69, 127, 0.5);
  NEAR("delay", first_loud(0.02), 8820, 500);
  load("<region> sample=ramp.wav key=69 direction=reverse", STORE_MAX, 0);
  play(69, 127, 0.9);
  CHECK(rms_of(left, 2000, 8000) > 3 * rms_of(left, 32000, 38000), "reverse: loud first");
  T("count=2 end=4409");
  play(69, 127, 0.6);
  CHECK(peak_of(5000, 8400) > 0.05 && peak_of(9800, frames) < 0.001, "count=2");
  /* envelopes */
  T("ampeg_attack=0.4");
  play(69, 127, 0.8);
  NEAR("attack, half way", rms_of(left, 8820 - 1000, 8820 + 1000) / full, 0.5, 0.08);
  T("ampeg_decay=0.3 ampeg_sustain=25");
  play(69, 127, 1);
  NEAR("sustain=25", db(rms_of(left, 30000, 44000), full), -12, 0.6);
  T("ampeg_release=1");
  play(69, 127, 0.3);
  live_off(0, 69);
  record(1.6);
  CHECK(rms_of(left, 4000, 8000) > 0.01 * full && rms_of(left, 60000, 70000) < 0.002, "release=1: %f %f", rms_of(left, 4000, 8000), rms_of(left, 60000, 70000));
  T("ampeg_release=0.01");
  play(69, 127, 0.3);
  live_off(0, 69);
  record(0.3);
  CHECK(peak_of(2500, frames) < 0.003, "release=0.01: %f", peak_of(2500, frames));
  T("pitcheg_attack=0.001 pitcheg_decay=0.3 pitcheg_sustain=0 pitcheg_depth=1200");
  play(69, 127, 0.8);
  CHECK(steps_of(600, 1500) > 700 && fabs(steps_of(25000, 8000) - 440) < 4, "pitcheg: %f %f", steps_of(600, 1500), steps_of(25000, 8000));
  /* filters */
  static const struct {
    const char *type;
    int low, high; /* passes 200 Hz, 6 kHz */
  } F[] = {{"lpf_1p", 1, 0}, {"lpf_2p", 1, 0}, {"lpf_4p", 1, 0}, {"lpf_6p", 1, 0}, {"hpf_1p", 0, 1}, {"hpf_2p", 0, 1}, {"hpf_4p", 0, 1}, {"hpf_6p", 0, 1}, {"bpf_2p", 0, 0}, {"brf_2p", 1, 1}};
  for (int i = 0; i < 10; i++) {
    char text[200];
    double open[2], got[2];
    snprintf(text, sizeof text, "<region> sample=noise.wav key=60 pitch_keycenter=60 fil_type=%s cutoff=1100", F[i].type);
    for (int k = 0; k < 2; k++) {
      load(k ? text : "<region> sample=noise.wav key=60 pitch_keycenter=60", STORE_MAX, 0);
      play(60, 127, 1.2);
      double *to = k ? got : open;
      to[0] = to[1] = 0;
      for (int f = 0; f < 40; f++) {
        to[0] += pow(tone(left, 8000, 40000, 150 + f * 2.5), 2), to[1] += pow(tone(left, 8000, 40000, 6000 + f * 10), 2);
      }
    }
    double lo = 10 * log10(got[0] / open[0]), hi = 10 * log10(got[1] / open[1]);
    printf("%-8s 200 Hz %6.1f dB   6 kHz %6.1f dB\n", F[i].type, lo, hi);
    CHECK((lo > -3) == F[i].low && (hi > -3) == F[i].high, "%s: %f %f dB", F[i].type, lo, hi);
  }
  load("<region> sample=sine.wav key=69 cutoff=200 cutoff_oncc74=6000", STORE_MAX, 0);
  double shut = play(69, 127, 0.4);
  live_cc(0, 74, 127);
  record(0.4);
  CHECK(rms_of(left, 4410, frames) > shut * 2, "cutoff_oncc74 opens it while it sounds");
  load("<region> sample=low.wav key=60 eq1_freq=110 eq1_bw=1 eq1_gain=-12", STORE_MAX, 0);
  double cutdown = play(60, 127, 0.6);
  load("<region> sample=low.wav key=60", STORE_MAX, 0);
  NEAR("eq1_gain", db(cutdown, play(60, 127, 0.6)), -12, 1);
  /* LFOs */
  T("amplfo_freq=5 amplfo_depth=6");
  play(69, 127, 1);
  double lo = 9, hi = 0;
  for (int i = 8000; i < 40000; i += 882) {
    double r = rms_of(left, i, i + 882);
    lo = fmin(lo, r), hi = fmax(hi, r);
  }
  NEAR("amplfo swings +-6 dB", db(hi, lo), 12, 2.5);
  T("pitchlfo_freq=2 pitchlfo_depth=100");
  play(69, 127, 1.2);
  lo = 9999, hi = 0;
  for (int i = 4000; i < 46000; i += 1000) {
    double r = steps_of(i, 1500);
    lo = fmin(lo, r), hi = fmax(hi, r);
  }
  NEAR("pitchlfo swings +-100 cents", cents(hi, lo), 200, 30);
  T("lfo1_freq=2 lfo1_pitch=100");
  play(69, 127, 1.2);
  CHECK(fabs(steps_of(8000, 1500) - steps_of(19000, 1500)) > 15, "SFZ 2's lfo1_pitch");
  /* groups that cut each other */
  load("<region> sample=sine.wav key=60 pitch_keycenter=60 group=1 off_by=2 loop_mode=one_shot\n<region> sample=low.wav key=62 pitch_keycenter=62 group=2 off_by=1 loop_mode=one_shot", STORE_MAX, 0);
  live_on(0, 60, 127);
  record(0.2);
  live_on(0, 62, 127);
  record(0.4);
  CHECK(tone(left, 6000, 8000, 440) < 0.003 && tone(left, 6000, 8000, 110) > 0.05, "off_by: %f %f", tone(left, 6000, 8000, 440), tone(left, 6000, 8000, 110));
  /* crossfades, controllers */
  load("<region> sample=sine.wav key=60 pitch_keycenter=60 amp_veltrack=0 xfin_lovel=1 xfin_hivel=127", STORE_MAX, 0);
  double weak = play(60, 32, 0.3);
  stop(60);
  CHECK(play(60, 127, 0.3) > weak * 1.7, "xfin by velocity");
  load("<region> sample=sine.wav key=60 pitch_keycenter=60 locc1=64 hicc1=127", STORE_MAX, 0);
  CHECK(play(60, 127, 0.2) < 0.001, "locc1 shut");
  live_cc(0, 1, 100);
  CHECK(play(60, 127, 0.2) > 0.05, "locc1 open");
  load("<region> sample=sine.wav pitch_keycenter=60 hikey=-1 on_locc30=64 on_hicc30=127", STORE_MAX, 0);
  CHECK(play(60, 127, 0.2) < 0.001, "no key plays it");
  live_cc(0, 30, 127);
  record(0.3);
  CHECK(peak_of(0, frames) > 0.05, "on_locc does");
  /* generators, stereo, both effects */
  load("<region> sample=*saw key=69", STORE_MAX, 0);
  play(69, 127, 0.4);
  NEAR("*saw", pitch_of(4410, 4096), 440, 4);
  load("<region> sample=stereo.wav key=60 pitch_keycenter=60", STORE_MAX, 1);
  play(60, 127, 0.4);
  CHECK(tone(left, 4000, 8000, 440) > 0.05 && tone(left, 4000, 8000, 660) < 0.004 && tone(right, 4000, 8000, 660) > 0.05 && tone(right, 4000, 8000, 440) < 0.004, "stereo: %f %f %f %f", tone(left, 4000, 8000, 440), tone(left, 4000, 8000, 660), tone(right, 4000, 8000, 660), tone(right, 4000, 8000, 440));
  /* fitting, faults */
  load("<region> sample=sine.wav key=69\n<region> sample=low.wav key=60\n<region> sample=stereo.wav key=62\n<region> sample=noise.wav key=64", 80 * 1024, 0);
  printf("4 samples of 2 s in 80 KiB: at %d Hz\n", plan_rate);
  play(69, 127, 0.4);
  NEAR("resampled, its pitch", cents(steps_of(4410, 8000), 440), 0, 4);
  NEAR("resampled, its loudness", db(rms_of(left, 4410, frames), full), 0, 0.5);
  load("<region> sample=sine.wav key=69\n<region> sample=missing.wav key=60\n<region> sample=sine.wav key=61 some_opcode=3", STORE_MAX, 0);
  CHECK(strstr(last_log, "missing: missing.wav") && strstr(last_log, "some_opcode"), "the log: %s", last_log);
  CHECK(play(60, 127, 0.2) < 0.001 && play(61, 127, 0.2) > 0.05, "a missing file leaves the rest");
  CHECK(load("<region>", STORE_MAX, 0) <= 0, "nothing in it");
  char junk[3000];
  for (int k = 0; k < 60; k++) { /* nonsense: no crash (the sanitizers watch) */
    static const char *const W[] = {"<region>", "<group>", "<", ">", "=", "sample=", "sine.wav", "key=", "c#4", "\n", " ", "$", "#define ", "cutoff_oncc", "999999999999", "-1", "volume=", "/*", "lfo1_pitch=", "xfin_locc", "loop_start=", "end=", "1e30"};
    junk[0] = 0;
    while (strlen(junk) < 2900) {
      strcat(junk, W[random32() % 23]);
    }
    load(junk, STORE_MAX, 0);
    live_on(0, 61, 100);
    record(0.02);
  }
  for (int k = 0; k < 400; k++) { /* a broken bank: refused or silent, no crash */
    if (k % 40 == 0) {
      T("cutoff=900 loop_mode=loop_continuous loop_start=100 loop_end=9000");
    }
    store[random32() % (k & 1 ? 400 : store_n)] ^= (uint8_t)(1 << random32() % 8);
    bank_open();
    live_on(0, 69, 100);
    record(0.02);
  }
  /* DX7 voices: every parameter of a single-voice dump, and of the same voice in a bank of 32, as the machine has it */
  static const uint8_t OP_MAX[21] = {99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 3, 3, 7, 3, 7, 99, 1, 31, 99, 14}, REST[19] = {99, 99, 99, 99, 99, 99, 99, 99, 31, 7, 1, 99, 99, 99, 99, 1, 5, 7, 48};
  uint8_t v[155], dump[163] = {0xF0, 0x43, 0, 0, 1, 0x1B}, cart[4104] = {0xF0, 0x43, 0, 9, 0x20, 0};
  for (int i = 0; i < 155; i++) {
    v[i] = i < 126 ? (uint8_t)(random32() % (OP_MAX[i % 21] + 1u)) : i < 145 ? (uint8_t)(random32() % (REST[i - 126] + 1u))
                                                                             : (uint8_t)("MY VOICE  "[i - 145]);
  }
  memcpy(dump + 6, v, 155);
  dump[162] = 0xF7;
  fsb_t *b = fsb_new(work, sizeof work);
  CHECK(fsb_syx(b, dump, 163) == 1, "a single voice");
  fsb_plan(b, STORE_MAX, 44100, 0);
  uint32_t n;
  const uint8_t *bank = fsb_finish(b, &n);
  for (int k = 0; k < 32; k++) { /* the packed voice, 32 times */
    memcpy(cart + 6 + 128 * k, bank + n - 128, 128);
  }
  cart[4103] = 0xF7;
  b = fsb_new(work, sizeof work);
  CHECK(fsb_syx(b, cart, 4104) == 32, "a bank of 32");
  fsb_plan(b, STORE_MAX, 44100, 0);
  bank = fsb_finish(b, &n);
  memcpy(store, bank, n);
  store_n = n;
  song_new();
  bank_open();
  param_set(0, P_MACHINE, M_DX7);
  int lo_, hi_, wrong = 0;
  char text[16];
  param_range(0, P_PROG, &lo_, &hi_);
  param_set(0, P_PROG, hi_);
  param_text(0, P_PROG, hi_, text);
  CHECK(hi_ >= 47 && !strncmp(text, "MY VOIC", 7), "the last of %d voices: %s", hi_ + 1, text);
  for (int i = 0; i < 145; i++) {
    if (song.track[0].data[i] != v[i]) {
      wrong++;
      printf("parameter %d: %d, not %d\n", i, song.track[0].data[i], v[i]);
    }
  }
  CHECK(!wrong, "%d DX7 parameters wrong", wrong);
  return done("sfz");
}
