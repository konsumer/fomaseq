/* SPDX-License-Identifier: GPL-3.0-only */
/* The converter on a computer:
 *
 *   cc -O2 -Ibank bank/cli.c -o build/fsbank
 *   build/fsbank out.fsb [-r RATE] [-c KIB] [-s] file.sfz ... bank.syx ...
 *
 * -r the highest sample rate (32000), -c how much may be used (264: the FM-1's store), -s stereo. Samples: .wav (8, 16, 24,
 * 32 bit, float). The page (Manager) reads FLAC, OGG and MP3 too, and sends the bank to the FM-1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsbank.c"

static uint8_t *slurp(const char *path, uint32_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return 0;
  }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  rewind(f);
  uint8_t *p = malloc((size_t)size + 1);
  *n = (uint32_t)fread(p, 1, (size_t)size, f);
  p[*n] = 0;
  fclose(f);
  return p;
}
static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

typedef struct {
  uint32_t rate, frames;
  int channels, root, loop0, loop1;
  float *pcm;
} wav_t;
static int wav_read(const char *path, wav_t *w) {
  uint32_t n, data = 0, bytes = 0;
  int bits = 0, kind = 0;
  uint8_t *b = slurp(path, &n);
  memset(w, 0, sizeof *w);
  w->root = -1;
  if (!b || n < 44 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) {
    free(b);
    return 0;
  }
  for (uint32_t i = 12; i + 8 <= n;) {
    uint32_t l = u32(b + i + 4), at = i + 8;
    l = l > n - at ? n - at : l;
    if (!memcmp(b + i, "fmt ", 4) && l >= 16) {
      kind = b[at] | b[at + 1] << 8;
      w->channels = b[at + 2];
      w->rate = u32(b + at + 4);
      bits = b[at + 14];
      kind = kind == 0xFFFE && l >= 26 ? b[at + 24] : kind;
    } else if (!memcmp(b + i, "data", 4)) {
      data = at, bytes = l;
    } else if (!memcmp(b + i, "smpl", 4) && l >= 36) {
      w->root = (int)u32(b + at + 12);
      if (u32(b + at + 28) && l >= 60) {
        w->loop0 = (int)u32(b + at + 44), w->loop1 = (int)u32(b + at + 48) + 1;
      }
    }
    i = at + l + (l & 1);
  }
  int size = bits / 8;
  if (!data || !size || w->channels < 1 || w->channels > 2 || (kind != 1 && kind != 3)) {
    free(b);
    return 0;
  }
  w->frames = bytes / (uint32_t)(size * w->channels);
  w->pcm = malloc(sizeof(float) * (w->frames + 1) * (size_t)w->channels);
  for (uint32_t i = 0; i < w->frames * (uint32_t)w->channels; i++) {
    const uint8_t *p = b + data + i * (uint32_t)size;
    float f;
    if (kind == 3) {
      memcpy(&f, p, 4);
    } else if (size == 1) {
      f = (p[0] - 128) / 128.0f;
    } else {
      f = (float)((int32_t)(size == 2 ? (uint32_t)p[0] << 16 | (uint32_t)p[1] << 24 : size == 3 ? (uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24
                                                                                                : u32(p)) /
                  2147483648.0);
    }
    w->pcm[i] = f;
  }
  free(b);
  return 1;
}

/* the .sfz with its #includes put in */
static char *expand(const char *path, int deep, uint32_t *out_n) {
  uint32_t n;
  char dir[1024], *t = (char *)slurp(path, &n), *slash;
  if (!t) {
    fprintf(stderr, "can't read %s\n", path);
    return 0;
  }
  snprintf(dir, sizeof dir, "%s", path);
  slash = strrchr(dir, '/');
  *(slash ? slash + 1 : dir) = 0;
  char *out = calloc(1, n + 1);
  uint32_t w = 0;
  for (char *l = t; *l;) {
    char *e = strchr(l, '\n'), *q = strstr(l, "#include"), inc[2048];
    size_t len = e ? (size_t)(e - l + 1) : strlen(l);
    char *a = q && q < l + len ? strchr(q, '"') : 0, *z = a ? strchr(a + 1, '"') : 0;
    uint32_t m = 0;
    char *more = 0;
    if (z && deep < 8) {
      snprintf(inc, sizeof inc, "%s%.*s", dir, (int)(z - a - 1), a + 1);
      more = expand(inc, deep + 1, &m);
    }
    out = realloc(out, w + len + m + 2);
    memcpy(out + w, more ? more : l, more ? m : len);
    w += more ? m : (uint32_t)len;
    if (more) {
      out[w++] = '\n';
    }
    free(more);
    l += len;
  }
  out[w] = 0;
  free(t);
  *out_n = w;
  return out;
}

int main(int argc, char **argv) {
  uint32_t rate = 32000, cap = 264 * 1024, size;
  int stereo = 0;
  const char *out = 0;
  fsb_t *b = fsb_new(malloc(32u << 20), 32u << 20);
  for (int i = 1; i < argc; i++) {
    uint32_t n;
    if (!strcmp(argv[i], "-r") && i + 1 < argc) {
      rate = (uint32_t)atoi(argv[++i]);
    } else if (!strcmp(argv[i], "-c") && i + 1 < argc) {
      cap = (uint32_t)atoi(argv[++i]) * 1024;
    } else if (!strcmp(argv[i], "-s")) {
      stereo = 1;
    } else if (!out) {
      out = argv[i];
    } else if (strstr(argv[i], ".syx") || strstr(argv[i], ".SYX")) {
      uint8_t *d = slurp(argv[i], &n);
      printf("%s: %d voices\n", argv[i], d ? fsb_syx(b, d, n) : -1);
      free(d);
    } else {
      char *t = expand(argv[i], 0, &n), name[256], dir[1024], *s = strrchr(argv[i], '/');
      if (!t) {
        return 1;
      }
      snprintf(name, sizeof name, "%s", s ? s + 1 : argv[i]);
      if (strrchr(name, '.')) {
        *strrchr(name, '.') = 0;
      }
      snprintf(dir, sizeof dir, "%.*s", s ? (int)(s - argv[i] + 1) : 0, argv[i]);
      fsb_dir(b, dir);
      printf("%s: %d regions\n", argv[i], fsb_sfz(b, name, t, n, 0));
      free(t);
    }
  }
  if (!out || argc < 3) {
    fprintf(stderr, "fsbank out.fsb [-r RATE] [-c KIB] [-s] file.sfz ... bank.syx ...\n");
    return 2;
  }
  wav_t w;
  for (int i = 0; i < fsb_samples(b); i++) {
    if (wav_read(fsb_sample_path(b, i), &w)) {
      fsb_sample_info(b, i, w.rate, w.channels, w.frames, w.loop0, w.loop1, w.root);
      free(w.pcm);
    }
  }
  int got = fsb_plan(b, cap, rate, stereo);
  for (int i = 0; got && i < fsb_samples(b); i++) {
    if (wav_read(fsb_sample_path(b, i), &w)) {
      fsb_sample_pcm(b, i, w.pcm);
      free(w.pcm);
    }
  }
  const uint8_t *bank = fsb_finish(b, &size);
  fputs(fsb_log(b), stdout);
  if (!bank) {
    fprintf(stderr, "no bank made\n");
    return 1;
  }
  FILE *f = fopen(out, "wb");
  if (!f || fwrite(bank, 1, size, f) != size || fclose(f)) {
    fprintf(stderr, "can't write %s\n", out);
    return 1;
  }
  printf("%s: %u bytes, at %d Hz, %d samples cut short\n", out, size, got, fsb_seconds_cut(b));
  return 0;
}
