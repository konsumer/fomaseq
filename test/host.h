/* The platform as the tests see it: a clock that ticks at the song's tempo, a store in memory, no screen. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "song.h"

int32_t sine(uint32_t ph) { return (int32_t)(sin(ph / 4294967296.0 * 2 * M_PI) * 32767); }
uint32_t note_inc(int n) { return (uint32_t)(440.0 * pow(2, (n - 69) / 12.0) / 44100 * 4294967296.0); }
static uint32_t now_ms;
uint32_t millis(void) { return now_ms; }
uint32_t micros(void) { return 0; }
uint32_t random32(void) {
  static uint32_t x = 2463534242u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return x;
}
void format_int(char *b, int32_t v) { sprintf(b, "%d", v); }
static uint8_t store[STORE_MAX];
static uint32_t store_n;
const uint8_t *store_data(uint32_t *n) {
  *n = store_n;
  return store_n ? store : 0;
}
static uint8_t sent[4096][3];
static int sents;
void midi_send(uint8_t a, uint8_t b, uint8_t c) {
  if (sents < 4096) {
    sent[sents][0] = a, sent[sents][1] = b, sent[sents++][2] = c;
  }
}
void midi_frame(uint32_t at) { (void)at; }
const int32_t *audio_in(void) { return 0; }
/* the clock, as clock.c's own */
static clock_event_t ck[CLOCK_EVENTS];
static int ck_n, ck_req;
static double ck_next;
int clock_events(const clock_event_t **e) {
  *e = ck;
  return ck_n;
}
uint32_t clock_bpm(void) { return song.bpm10 * 10u; }
void clock_tempo(uint32_t b) { (void)b; }
void clock_follow(int f) { (void)f; }
void clock_send(int f) { (void)f; }
void clock_start(void) { ck_req = CLOCK_START; }
void clock_continue(void) { ck_req = CLOCK_CONTINUE; }
void clock_stop(void) { ck_req = CLOCK_STOP; }

static int32_t block[512];
static void run_block(void) { /* 256 frames */
  ck_n = 0;
  if (ck_req) {
    ck[ck_n].at = 0, ck[ck_n++].what = (uint8_t)ck_req;
    if (ck_req != CLOCK_STOP) {
      ck_next = 0;
    }
    ck_req = 0;
  }
  while (ck_next < 256) {
    ck[ck_n].at = (uint16_t)ck_next, ck[ck_n++].what = CLOCK_TICK;
    ck_next += 44100 * 60.0 / 24 * 10 / song.bpm10;
  }
  ck_next -= 256;
  memset(block, 0, sizeof block);
  audio(block, 256);
  now_ms += 6;
}

/* records: seconds of the output, as doubles -1 .. 1 */
static double left[44100 * 80], right[44100 * 80];
static int frames;
static void record(double seconds) {
  frames = 0;
  while (frames < seconds * 44100 && frames < 44100 * 80 - 256) {
    run_block();
    for (int i = 0; i < 256; i++, frames++) {
      left[frames] = block[2 * i] / 32768.0, right[frames] = block[2 * i + 1] / 32768.0;
    }
  }
}
static void quiet(void) {
  for (int t = 0; t < TRACKS; t++) {
    live_reset(t);
  }
  record(0.1);
}
static double peak_of(int a, int b) {
  double p = 0;
  for (int i = a; i < b && i < frames; i++) {
    p = fabs(left[i]) > p ? fabs(left[i]) : p;
    p = fabs(right[i]) > p ? fabs(right[i]) : p;
  }
  return p;
}
static double rms_of(const double *x, int a, int b) {
  double s = 0;
  for (int i = a; i < b; i++) {
    s += x[i] * x[i];
  }
  return sqrt(s / (b - a));
}
static double pitch_of(int a, int n) { /* Hz: the best autocorrelation, 40 Hz .. 4 kHz, refined */
  double best = 0, r0 = 0;
  int at = 0;
  static double r[1200];
  for (int i = a; i < a + n; i++) {
    r0 += left[i] * left[i];
  }
  for (int l = 10; l < 1100; l++) {
    r[l] = 0;
    for (int i = a; i < a + n; i++) {
      r[l] += left[i] * left[i + l];
    }
    best = r[l] > best ? r[l] : best;
  }
  for (int l = 11; l < 1099 && !at; l++) {
    at = r[l] > best * 0.93 && r[l] >= r[l - 1] && r[l] >= r[l + 1] ? l : 0;
  }
  if (!at || r0 < 1e-6) {
    return 0;
  }
  double d = (r[at - 1] - r[at + 1]) / (2 * (r[at - 1] - 2 * r[at] + r[at + 1]));
  return 44100 / (at + d);
}
static double tone(const double *x, int a, int n, double hz) { /* how much of a frequency (a Goertzel, Hann window) */
  double re = 0, im = 0;
  for (int i = 0; i < n; i++) {
    double w = 0.5 - 0.5 * cos(2 * M_PI * i / n), p = 2 * M_PI * hz * i / 44100;
    re += x[a + i] * w * cos(p), im += x[a + i] * w * sin(p);
  }
  return 4 * sqrt(re * re + im * im) / n;
}
static double steps_of(int a, int n) { /* Hz of a plain wave, by where it crosses 0 going up */
  double first = -1, last = 0;
  int c = 0;
  for (int i = a; i < a + n; i++) {
    if (left[i] < 0 && left[i + 1] >= 0) {
      last = i - left[i] / (left[i + 1] - left[i]);
      first = first < 0 ? last : first;
      c++;
    }
  }
  return c > 1 ? 44100 * (c - 1) / (last - first) : 0;
}

static int first_loud(double level) {
  for (int i = 0; i < frames; i++) {
    if (fabs(left[i]) > level) {
      return i;
    }
  }
  return -1;
}
static void wav_write(const char *path) {
  FILE *f = fopen(path, "wb");
  uint32_t n = (uint32_t)frames * 4, h[11] = {0x46464952, n + 36, 0x45564157, 0x20746d66, 16, 0x00020001, 44100, 176400, 0x00100004, 0x61746164, n};
  fwrite(h, 4, 11, f);
  for (int i = 0; i < frames; i++) {
    int16_t s[2] = {(int16_t)(fmax(-1, fmin(1, left[i])) * 32767), (int16_t)(fmax(-1, fmin(1, right[i])) * 32767)};
    fwrite(s, 2, 2, f);
  }
  fclose(f);
}
static int bad, good;
#define CHECK(c, ...)      \
  do {                     \
    if (c) {               \
      good++;              \
    } else {               \
      bad++;               \
      printf("FAIL ");     \
      printf(__VA_ARGS__); \
      printf("\n");        \
    }                      \
  } while (0)
static int done(const char *what) {
  printf("%s: %d ok, %d failed\n", what, good, bad);
  return bad != 0;
}
