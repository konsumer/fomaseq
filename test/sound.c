/* The sound on a computer: test/run.sh builds and runs it.
 *
 *   sound machines [PART PARTS] | fx | seq        checks
 *   sound demo FILE.wav [SECONDS]    the song it starts with
 *   sound play BANK.fsb INST NOTE VEL SECONDS FILE.wav */
#include "host.h"

static void one_track(int machine) {
  song_new();
  for (int b = 0; b <= BUSES; b++) {
    song.bus[b].type[0] = song.bus[b].type[1] = 0;
  }
  param_set(0, P_MACHINE, machine);
  song.track[0].level = 100;
  song.track[0].pan = 64;
  quiet();
}

static int machines(int part, int parts) { /* (a share of them, to run side by side) */
  char name[16], sound[16];
  for (int m = 1; m < M_808; m++) {
    if (m % parts != part) {
      continue;
    }
    one_track(m);
    int lo, hi;
    param_text(0, P_MACHINE, m, name);
    param_range(0, P_PROG, &lo, &hi);
    for (int p = 0; p <= hi; p++) {
      param_set(0, P_PROG, p);
      param_text(0, P_PROG, p, sound);
      quiet();
      record(0.1);
      CHECK(peak_of(0, frames) < 0.003, "%s %s: noise before a note, %f", name, sound, peak_of(0, frames));
      live_on(0, 57, 100);
      record(1);
      double pk = peak_of(0, frames), hz = pitch_of(22050, 4096);
      live_off(0, 57);
      record(9);
      double tail = peak_of(frames - 4410, frames);
      printf("%-9s %-10s peak %.2f  %7.1f Hz  after %.4f\n", name, sound, pk, hz, tail);
      CHECK(pk > 0.05 && pk < 1.0, "%s %s: peak %f", name, sound, pk);
      CHECK(tail < 0.02, "%s %s: still sounds after release, %f", name, sound, tail);
    }
  }
  for (int m = M_808; m <= M_CR78; m++) {
    if (m % parts != part) {
      continue;
    }
    one_track(m);
    param_text(0, P_MACHINE, m, name);
    for (int i = 0; drum_note(i) >= 0; i++) {
      live_on(0, drum_note(i), 100);
      record(0.5);
      double pk = peak_of(0, frames);
      CHECK(pk > 0.05 && pk < 1.0, "%s %s: peak %f", name, drum_name(drum_note(i)), pk);
      record(6);
      CHECK(peak_of(frames - 4410, frames) < 0.01, "%s %s: rings on", name, drum_name(drum_note(i)));
    }
  }
  if (part) {
    return done("machines");
  }
  /* the pitch: INIT VOICE is a sine */
  one_track(M_DX7);
  param_set(0, P_PROG, 15);
  quiet();
  for (int n = 33; n < 100; n += 11) {
    live_on(0, n, 100);
    record(0.5);
    double want = 440 * pow(2, (n - 69) / 12.0), got = steps_of(4410, 16000);
    CHECK(fabs(1200 * log2(got / want)) < 1, "DX7 note %d: %f Hz, not %f", n, got, want);
    live_off(0, n);
    record(0.3);
  }
  /* bend, mono, the pedal */
  live_bend(0, 8191);
  live_on(0, 57, 100);
  record(0.4);
  CHECK(fabs(1200 * log2(pitch_of(4410, 8192) / 246.94)) < 6, "a bend of two semitones: %f", pitch_of(4410, 8192));
  live_bend(0, 0);
  live_cc(0, 64, 127);
  live_off(0, 57);
  record(1);
  CHECK(peak_of(frames - 4410, frames) > 0.1, "the pedal holds");
  live_cc(0, 64, 0);
  record(1);
  CHECK(peak_of(frames - 4410, frames) < 0.01, "the pedal lets go");
  param_set(0, P_MONO, 1);
  live_on(0, 57, 100);
  record(0.2);
  live_on(0, 69, 100);
  record(0.4);
  CHECK(fabs(pitch_of(4410, 8192) - 440) < 2, "mono: the second note, %f", pitch_of(4410, 8192));
  live_off(0, 69);
  record(0.4);
  CHECK(fabs(pitch_of(4410, 8192) - 220) < 2, "mono: back to the first, %f", pitch_of(4410, 8192));
  live_off(0, 57);
  /* all voices at once, on every machine: no clipping of the numbers */
  song_new();
  for (int t = 0; t < TRACKS; t++) {
    for (int k = 0; k < 6; k++) {
      live_on(t, 40 + k * 5 + t, 127);
    }
    record(0.02);
  }
  record(2);
  CHECK(peak_of(0, frames) <= 1.0, "72 notes: %f", peak_of(0, frames));
  return done("machines");
}

static int effects(void) {
  for (int f = 0; f < FXS; f++) {
    for (int where = 0; where < 2; where++) { /* on a bus, on the master */
      one_track(M_DX7);
      param_set(0, P_PROG, 15);
      int b = where ? MASTER : 1;
      param_set(0, P_BUS_TYPE + b * SLOTS, f);
      if (!where) {
        song.track[0].out = 2;
      }
      quiet();
      double most = 0;
      for (int set = 0; set < 6; set++) { /* its defaults, all low, all high, and some between */
        for (int k = 0; k < 4 && set; k++) {
          song.bus[b].p[0][k] = set == 1 ? 0 : set == 2 ? 127
                                                        : (uint8_t)(random32() >> 25);
        }
        for (int n = 0; n < 4; n++) {
          live_on(0, 45 + 12 * n, 127);
        }
        record(1.2);
        most = fmax(most, peak_of(0, frames));
        if (!set && f != FX_DUCK) {
          CHECK(peak_of(0, frames) > 0.02, "%s is silent", FX_NAME[f]);
        }
        dx7_release(0);
        quiet();
      }
      for (int k = 0; k < 4; k++) {
        song.bus[b].p[0][k] = f == FX_REVERB || f == FX_DELAY ? 60 : 127;
      }
      record(14);
      printf("%-9s %s  peak %.2f  after %.5f\n", FX_NAME[f], where ? "master" : "bus   ", most, peak_of(frames - 4410, frames));
      CHECK(most <= 1.0, "%s: %f", FX_NAME[f], most);
      CHECK(peak_of(frames - 4410, frames) < 0.001, "%s rings on: %f", FX_NAME[f], peak_of(frames - 4410, frames));
      CHECK(fx_memory(b, 0), "%s: no memory", FX_NAME[f]);
    }
  }
  /* routing: a chain backwards (4 > 3 > 2 > 1 > main), a ring of sends, a bus going nowhere */
  one_track(M_DX7);
  param_set(0, P_PROG, 15);
  quiet();
  song.track[0].out = 4;
  song.bus[3].out = 3, song.bus[2].out = 2, song.bus[1].out = 1;
  live_on(0, 57, 100);
  record(0.5);
  CHECK(peak_of(4410, frames) > 0.1, "a chain of busses backwards");
  song.bus[0].out = 0xFF;
  record(0.5);
  CHECK(peak_of(4410, frames) < 0.001, "a bus that goes nowhere");
  song.bus[0].out = 0;
  song.bus[0].send[3] = song.bus[1].send[0] = song.bus[3].send[1] = 127;
  record(2);
  CHECK(peak_of(0, frames) <= 1.0, "a ring of busses stays in range");
  one_track(M_DX7);
  for (int b = 0; b < BUSES; b++) { /* more memory than there is: passed by, not broken */
    param_set(0, P_BUS_TYPE + b * SLOTS, FX_DELAY);
    param_set(0, P_BUS_TYPE + b * SLOTS + 1, FX_REVERB);
  }
  record(0.1);
  int fits = 0;
  for (int b = 0; b < BUSES; b++) {
    fits += fx_memory(b, 0) + fx_memory(b, 1);
  }
  printf("4 delays and 4 reverbs: %d fit\n", fits);
  CHECK(fits >= 3 && fits < 8, "%d fit", fits);
  /* ducking follows its track */
  one_track(M_DX7);
  param_set(0, P_PROG, 15);
  param_set(1, P_MACHINE, M_909);
  param_set(0, P_BUS_TYPE + MASTER * SLOTS, FX_OFF);
  param_set(0, P_BUS_TYPE + 0, FX_DUCK);
  song.bus[0].p[0][0] = 11, song.bus[0].p[0][1] = 127;
  song.track[0].out = 1;
  quiet();
  live_on(0, 69, 100);
  record(0.5);
  double before = tone(left, 11025, 2205, 440);
  live_on(1, 36, 127);
  record(1.5);
  CHECK(tone(left, 882, 2205, 440) < before * 0.5, "the kick ducks the note");
  CHECK(tone(left, frames - 4410, 2205, 440) > before * 0.9, "and it comes back");
  return done("effects");
}

static int count_hits(void) { /* onsets: a loud frame after 40 ms of quiet */
  int n = 0, last = -10000;
  for (int i = 0; i < frames; i++) {
    if (fabs(left[i]) > 0.1) {
      n += i - last > 1764;
      last = i;
    }
  }
  return n;
}
static int sequencer(void) {
  one_track(M_808);
  song.bpm10 = 1200;
  int c = clip_new(4);
  CHECK(c == 1, "the first clip is 1");
  for (int i = 3; i >= 0; i--) { /* put in backwards: they end up in order */
    event_add(c, i * 96, 37, 120, 12);
  }
  CHECK(song.event[0].at == 0 && song.event[3].at == 288, "events in order");
  place_add(0, 0, 8, c); /* two rounds of the clip */
  CHECK(place_at(0, 7) == 0 && place_at(0, 8) < 0, "place_at");
  CHECK(place_add(0, 4, 4, c) < 0, "no place over another");
  engine_play(0);
  record(8);
  CHECK(count_hits() == 8, "8 beats: %d hits", count_hits());
  CHECK(!playing, "it stops at its end");
  int a = first_loud(0.1);
  CHECK(a >= 0 && a < 512, "the first note at once: frame %d", a);
  engine_play(2 * PPQ);
  record(4);
  CHECK(count_hits() == 6, "from beat 2: %d hits", count_hits());
  song.loop = 1, song.loop_at = 2, song.loop_len = 1;
  engine_play(2 * PPQ);
  record(3.9);
  CHECK(count_hits() == 8 && playing, "a loop of one beat: %d hits in 4 s", count_hits());
  engine_stop();
  record(1);
  CHECK(!playing, "stopped");
  song.loop = 0;
  /* swing: the second 16th of a pair comes late */
  clip_clear(c);
  event_add(c, 24, 37, 120, 12);
  int at[2];
  for (int s = 0; s < 2; s++) {
    song.swing = (uint16_t)(s * 100);
    engine_play(0);
    record(2);
    at[s] = first_loud(0.1);
    engine_stop();
    record(1);
  }
  CHECK(abs(at[1] - at[0] - 2756) < 400, "swing moves it by half a 16th: %d frames", at[1] - at[0]);
  song.swing = 0;
  /* a note's length, transposing, an offset, mute, automation */
  one_track(M_DX7);
  param_set(0, P_PROG, 15);
  quiet();
  song.bpm10 = 1200;
  c = clip_new(4);
  event_add(c, 0, 57, 100, 48);
  event_add(c, 192, 69, 100, 48);
  int p = place_add(0, 0, 4, c);
  engine_play(0);
  record(0.9);
  CHECK(fabs(pitch_of(4410, 4096) - 220) < 2 && peak_of(30000, 39000) < 0.02, "an 8th note at 220 Hz: %f, after it %f", pitch_of(4410, 4096), peak_of(30000, 39000));
  engine_stop();
  record(0.5);
  song.place[p].semi = 12, song.place[p].offset = 2;
  engine_play(0);
  record(0.4);
  CHECK(fabs(pitch_of(4410, 4096) - 880) < 5, "the place's offset and transposition: %f", pitch_of(4410, 4096));
  engine_stop();
  record(0.5);
  song.place[p].semi = 0, song.place[p].offset = 0;
  clip_clear(c);
  event_add(c, 0, 57, 100, 380);
  event_add(c, 0, 128 + P_LEVEL, 0, 0);
  event_add(c, 1, 128 + P_LEVEL, 127, 380);
  engine_play(0);
  record(1.9);
  double q1 = rms_of(left, 11025, 15435), q2 = rms_of(left, 66150, 70560);
  CHECK(q2 > q1 * 4, "a fade in by automation: %f %f", q1, q2);
  engine_stop();
  record(0.5);
  song.track[0].level = 100;
  song.mute = 1;
  engine_play(0);
  record(1);
  CHECK(peak_of(0, frames) < 0.001, "muted");
  engine_stop();
  song.mute = 0;
  record(0.5);
  /* clips: many, copied, cleared; the song stays sound */
  int d = clip_copy(c);
  CHECK(d && song.clip[d].count == song.clip[c].count, "a clip's copy");
  for (int i = 0; i < 3000; i++) {
    int k = 1 + (int)(random32() % 20);
    if (!song.clip[k].len) {
      while (clip_new(4) && !song.clip[k].len) {
      }
    }
    int r = (int)(random32() % 10);
    if (r < 7) {
      event_add(k, (int)(random32() % 384), (int)(random32() % 256), 90, 10);
    } else if (r < 8 && song.clip[k].count) {
      event_delete(song.clip[k].first + (int)(random32() % song.clip[k].count));
    } else if (r < 9 && song.clip[k].count) {
      event_move(song.clip[k].first + (int)(random32() % song.clip[k].count), (int)(random32() % 384));
    } else if (random32() % 40 == 0) {
      clip_clear(k);
    }
  }
  int n = 0;
  for (int k = 1; k < CLIPS; k++) {
    CHECK(song.clip[k].first == n || !song.clip[k].count, "clip %d starts at %d, not %d", k, song.clip[k].first, n);
    n += song.clip[k].count;
  }
  CHECK(n == song.events, "%d events in clips, %d in all", n, song.events);
  CHECK(song_check(), "the song still checks");
  printf("song %zu bytes of %u\n", sizeof song, SETTINGS_MAX);
  /* a full song: no more than there's room for */
  while (event_add(1, (int)(random32() % 384), (int)(random32() % 128), 90, 10) >= 0 && song.events < EVENTS) {
    if (song.clip[1].count > 300) {
      break;
    }
  }
  CHECK(song.events <= EVENTS, "not past its end");
  song_demo();
  CHECK(song_check(), "the first song checks");
  /* MIDI tracks: every note that goes on goes off */
  song_new();
  param_set(0, P_MACHINE, M_MIDI);
  c = clip_new(4);
  for (int i = 0; i < 16; i++) {
    event_add(c, i * 24, 60 + i % 5, 100, 30);
  }
  place_add(0, 0, 4, c);
  sents = 0;
  engine_play(0);
  record(2.5);
  int on = 0, off = 0;
  for (int i = 0; i < sents; i++) {
    on += (sent[i][0] & 0xF0) == 0x90, off += (sent[i][0] & 0xF0) == 0x80;
  }
  CHECK(on == 16 && off >= 16, "MIDI: %d on, %d off", on, off);
  return done("sequencer");
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "";
  run_block();
  if (!strcmp(mode, "machines")) {
    return machines(argc > 2 ? atoi(argv[2]) : 0, argc > 3 ? atoi(argv[3]) : 1);
  }
  if (!strcmp(mode, "fx")) {
    return effects();
  }
  if (!strcmp(mode, "seq")) {
    return sequencer();
  }
  if (!strcmp(mode, "demo") && argc > 2) {
    song_demo();
    engine_play(0);
    record(argc > 3 ? atof(argv[3]) : 18);
    printf("peak %.2f, rms %.3f\n", peak_of(0, frames), rms_of(left, 0, frames));
    for (int t = 0; t < TRACKS + BUSES + 1; t++) {
      printf("%d:%d ", t + 1, hits[t < TRACKS ? t : 0]);
    }
    printf("\n");
    wav_write(argv[2]);
    return 0;
  }
  if (!strcmp(mode, "play") && argc > 7) {
    FILE *f = fopen(argv[2], "rb");
    store_n = f ? (uint32_t)fread(store, 1, sizeof store, f) : 0;
    bank_open();
    printf("%d instruments\n", bank_insts());
    one_track(M_SAMPLER);
    param_set(0, P_PROG, atoi(argv[3]));
    quiet();
    live_on(0, atoi(argv[4]), atoi(argv[5]));
    record(atof(argv[6]));
    printf("peak %.3f, %.1f Hz\n", peak_of(0, frames), pitch_of(4410, 4096));
    wav_write(argv[7]);
    return 0;
  }
  fprintf(stderr, "sound machines [PART PARTS] | fx | seq | demo FILE.wav | play BANK INST NOTE VEL SECONDS FILE.wav\n");
  return 2;
}
