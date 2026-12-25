/* SPDX-License-Identifier: GPL-3.0-only */
/* Making a bank (fsbank.c). It takes memory once and touches no files, so any host can use it:
 *
 *   fsb_t *b = fsb_new(mem, size);              the bank, its texts and tables live in mem: 2 MB is plenty
 *   fsb_dir(b, "piano/");                       where the next instrument's files are (put before their names)
 *   fsb_sfz(b, "PIANO", text, n, 0);            each instrument (any #include already put in); its samples' names collect
 *   fsb_syx(b, data, n);                        DX7 voices: .syx files, banks or single voices
 *   for (i < fsb_samples(b)) fsb_sample_info(b, i, ...);     what each file is (fsb_sample_path); skip a missing one
 *   rate = fsb_plan(b, STORE_MAX, 32000, 0);    how they fit: the rate they get (0: they don't)
 *   for (i < fsb_samples(b)) fsb_sample_pcm(b, i, pcm);      one after the other, so one at a time in memory
 *   bank = fsb_finish(b, &size);                what to send as block 1 of sharing (platform/src/share.c)
 *   fsb_log(b)                                  opcodes it can't play, files that weren't there */
#ifndef FSB_MAKE_H
#define FSB_MAKE_H
#include "fsbank.h"

typedef struct fsb fsb_t;
fsb_t *fsb_new(void *mem, uint32_t size);
void fsb_dir(fsb_t *b, const char *dir);
int fsb_sfz(fsb_t *b, const char *name, const char *text, uint32_t n, int kit); /* its regions, -1: no room */
int fsb_syx(fsb_t *b, const uint8_t *data, uint32_t n);                         /* its voices */
int fsb_samples(const fsb_t *b);                                                /* (the same file twice when it's cut or looped two ways) */
const char *fsb_sample_path(const fsb_t *b, int i);
/* loop0, loop1: the file's own loop (its smpl chunk: the first frame, the one after the last), 0 0 none; root: its own
 * root key, -1 none */
void fsb_sample_info(fsb_t *b, int i, uint32_t rate, int channels, uint32_t frames, int32_t loop0, int32_t loop1, int root);
int fsb_plan(fsb_t *b, uint32_t capacity, uint32_t max_rate, int stereo);
int fsb_seconds_cut(const fsb_t *b);
void fsb_sample_pcm(fsb_t *b, int i, const float *pcm); /* all its frames, interleaved, -1 .. 1 (1 or 2 channels) */
const uint8_t *fsb_finish(fsb_t *b, uint32_t *size);
const char *fsb_log(const fsb_t *b);
#endif
