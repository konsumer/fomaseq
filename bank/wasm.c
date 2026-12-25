/* SPDX-License-Identifier: GPL-3.0-only */
/* The converter for the page (web/fsbank.js): fsbank.c in 64 MB of its own, and room to put a file in. */
#include "fsbank.c"

#define EXPORT(n) __attribute__((export_name(#n)))
extern unsigned char __heap_base;
static fsb_t *made;
static uint32_t io_at, last_size;

#define PAGE 65536u
#define WORK (16u << 20)
EXPORT(start)
int start(void) { /* a new bank */
  uint32_t base = ((uint32_t)&__heap_base + 15u) & ~15u, have = __builtin_wasm_memory_size(0) * PAGE;
  io_at = base + WORK;
  if (have < io_at && __builtin_wasm_memory_grow(0, (io_at - have + PAGE - 1u) / PAGE) == (uint32_t)-1) {
    return 0;
  }
  made = fsb_new((void *)base, WORK);
  return made != 0;
}
EXPORT(io)
uint32_t io(uint32_t n) { /* where to put n bytes for the next call */
  uint32_t have = __builtin_wasm_memory_size(0) * PAGE;
  if (have < io_at + n && __builtin_wasm_memory_grow(0, (io_at + n - have + PAGE - 1u) / PAGE) == (uint32_t)-1) {
    return 0;
  }
  return io_at;
}
/* io: its name, a 0, where its files are, a 0, the text */
EXPORT(sfz)
int sfz(uint32_t name_n, uint32_t dir_n, uint32_t text_n, int kit) {
  const char *p = (const char *)io_at;
  fsb_dir(made, p + name_n + 1);
  return fsb_sfz(made, p, p + name_n + dir_n + 2, text_n, kit);
}
EXPORT(syx)
int syx(uint32_t n) { return fsb_syx(made, (const uint8_t *)io_at, n); }
EXPORT(samples)
int samples(void) { return fsb_samples(made); }
EXPORT(path)
const char *path(int i) { return fsb_sample_path(made, i); }
EXPORT(info)
void info(int i, uint32_t rate, int channels, uint32_t frames, int loop0, int loop1, int root) { fsb_sample_info(made, i, rate, channels, frames, loop0, loop1, root); }
EXPORT(plan)
int plan(uint32_t capacity, uint32_t rate, int stereo) { return fsb_plan(made, capacity, rate, stereo); }
EXPORT(cuts)
int cuts(void) { return fsb_seconds_cut(made); }
EXPORT(pcm)
void pcm(int i) { fsb_sample_pcm(made, i, (const float *)io_at); }
EXPORT(finish)
const uint8_t *finish(void) { return fsb_finish(made, &last_size); }
EXPORT(size)
uint32_t size(void) { return last_size; }
EXPORT(log)
const char *log_text(void) { return fsb_log(made); }

/* (the compiler may call these) */
void *memcpy(void *d, const void *s, unsigned long n) {
  copy(d, s, (uint32_t)n);
  return d;
}
void *memset(void *d, int c, unsigned long n) {
  volatile uint8_t *p = d;
  while (n--) {
    *p++ = (uint8_t)c;
  }
  return d;
}
void *memmove(void *d, const void *s, unsigned long n) {
  uint8_t *a = d;
  const uint8_t *b = s;
  if (a < b) {
    copy(d, s, (uint32_t)n);
  } else {
    while (n--) {
      a[n] = b[n];
    }
  }
  return d;
}
