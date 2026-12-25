/* SPDX-License-Identifier: GPL-3.0-only */
/* foma in the browser: the API of fm1.h over a simulated FM-1, compiled with your code to
 * WebAssembly (tools/build.py) and run in an AudioWorklet (web/worklet.js). Producing sound moves
 * the device's clock: one pass of loop() per millisecond, the audio callback every 256 frames, as
 * on the FM-1. The page sends the panel in and reads the screen, the LEDs, MIDI and the settings, and talks to it in
 * the FM-1's SysEx (who it is, sharing: share.c) as a helper on USB would. */
#include <stdint.h>

#include "fm1.h"
#include "libc.c"

typedef struct { /* as gfx.c */
  uint8_t h;
  uint8_t pad;
  uint8_t first, last;
  const uint8_t *adv;
  const uint8_t *bw;
  const uint16_t *off;
  const uint8_t *data;
} felucca_font_t;
#include "felucca_font.h"
#include "common.c"

#define EXPORT(name) __attribute__((export_name(#name)))
#define HALF_FRAMES 256u

static uint32_t now_ms, now_us, fb_gen;
#if FOMA_MIDI_CLOCK
#define CLOCK_MUL ((uint64_t)44100u * 4294967296u / 1000000u) /* now_us -> frames */
#include "clock.c"
#endif
#if FOMA_USB_AUDIO
const int32_t *audio_in(void) { return 0; } /* (the emulator has no audio from a computer yet) */
#endif

uint32_t millis(void) { return now_ms; }
uint32_t micros(void) { return now_us; }

/* ---- the panel: the page sets what is held; loop() sees it as the FM-1 shows it */
static uint32_t web_k, web_b, web_master_v = 700;
static int32_t web_e[ENC_COUNT];
static uint32_t in_keys, in_kp, in_kr, in_btn, in_bp, in_br, led_k, led_b, led_bg;
static int32_t in_enc[ENC_COUNT];
static uint32_t taps_k, taps_b; /* presses shorter than a millisecond still count */

EXPORT(web_keys)
void web_keys(uint32_t m) {
  taps_k |= m & ~web_k;
  web_k = m;
}
EXPORT(web_buttons)
void web_buttons(uint32_t m) {
  taps_b |= m & ~web_b;
  web_b = m;
}
EXPORT(web_encoder)
void web_encoder(int e, int32_t n) {
  if ((unsigned)e < ENC_COUNT) {
    web_e[e] += n;
  }
}
EXPORT(web_master)
void web_master(uint32_t v) { web_master_v = v > 1023u ? 1023u : v; }
EXPORT(web_led_keys)
uint32_t web_led_keys(void) { return led_k; }
EXPORT(web_led_buttons)
uint32_t web_led_buttons(void) { return led_b; }
EXPORT(web_led_backlight)
uint32_t web_led_backlight(void) { return led_bg; }

static void input_snapshot(void) {
  int e;
  in_kp = taps_k | (web_k & ~in_keys);
  in_kr = (in_keys & ~web_k) | (taps_k & ~web_k);
  in_keys = web_k;
  in_bp = taps_b | (web_b & ~in_btn);
  in_br = (in_btn & ~web_b) | (taps_b & ~web_b);
  in_btn = web_b;
  taps_k = taps_b = 0;
  for (e = 0; e < ENC_COUNT; e++) {
    in_enc[e] = web_e[e];
    web_e[e] = 0;
  }
}
uint32_t keys(void) { return in_keys; }
int key_held(int k) { return (unsigned)k < KEY_COUNT && (in_keys >> k & 1u); }
int key_pressed(int k) { return (unsigned)k < KEY_COUNT && (in_kp >> k & 1u); }
int key_released(int k) { return (unsigned)k < KEY_COUNT && (in_kr >> k & 1u); }
uint32_t buttons(void) { return in_btn; }
int button_held(int b) { return (unsigned)b < BTN_COUNT && (in_btn >> b & 1u); }
int button_pressed(int b) { return (unsigned)b < BTN_COUNT && (in_bp >> b & 1u); }
int button_released(int b) { return (unsigned)b < BTN_COUNT && (in_br >> b & 1u); }
int32_t encoder(int e) { return (unsigned)e < ENC_COUNT ? in_enc[e] : 0; }
uint32_t master_knob(void) { return web_master_v; }
void led_key(int k, int on) {
  if ((unsigned)k < KEY_COUNT) {
    led_k = on ? led_k | 1u << k : led_k & ~(1u << k);
  }
}
void led_key_color(int k, uint16_t color) { led_key(k, color != 0); }
/* the emulator is an FM-1: no velocity, wheels or faders */
int key_velocity(int k) {
  (void)k;
  return 100;
}
int pitch_wheel(void) { return 0; }
int mod_wheel(void) { return 0; }
int fader(int i) {
  (void)i;
  return -1;
}
void led_button(int b, int on) {
  if ((unsigned)b < BTN_COUNT) {
    led_b = on ? led_b | 1u << b : led_b & ~(1u << b);
  }
}
void led_backlight(int level) { led_bg = level < 0 ? 0u : level > 2 ? 2u
                                                                    : (uint32_t)level; }

/* ---- the screen: the page reads fb when fb_gen moves */
EXPORT(web_fb)
uint16_t *web_fb(void) { return fb; }
EXPORT(web_fb_gen)
uint32_t web_fb_gen(void) { return fb_gen; }
static void screen_flush(void) {
  if (fb_y0 < fb_y1) {
    fb_gen++;
  }
  fb_y0 = SCREEN_H;
  fb_y1 = 0;
}

/* ---- MIDI: two rings of packed messages (status | d1 << 8 | d2 << 16) */
#define MQ 256u
static uint32_t mq_in[MQ], mq_out[MQ], mi_w, mi_r, mo_w, mo_r;
EXPORT(web_midi_in)
void web_midi_in(uint32_t st, uint32_t d1, uint32_t d2) {
#if FOMA_MIDI_CLOCK
  if (st >= 0xF8u) {
    clock_in(st, MIDI_USB, now_us);
    return;
  }
#endif
  if (mi_w - mi_r < MQ) {
    mq_in[mi_w++ % MQ] = (st & 0xFFu) | (d1 & 0x7Fu) << 8 | (d2 & 0x7Fu) << 16;
  }
}
EXPORT(web_midi_out)
int32_t web_midi_out(void) { /* -1: none */
  return mo_r == mo_w ? -1 : (int32_t)mq_out[mo_r++ % MQ];
}
int midi_read(uint8_t *status, uint8_t *d1, uint8_t *d2) {
  uint32_t m;
  if (mi_r == mi_w) {
    return 0;
  }
  m = mq_in[mi_r++ % MQ];
  *status = (uint8_t)m;
  *d1 = (uint8_t)(m >> 8);
  *d2 = (uint8_t)(m >> 16);
  return MIDI_USB; /* (the page's MIDI in stands for USB) */
}
void midi_frame(uint32_t at) { (void)at; }
void midi_send(uint8_t status, uint8_t d1, uint8_t d2) {
  if (mo_w - mo_r < MQ) {
    mq_out[mo_w++ % MQ] = status | (uint32_t)(d1 & 0x7Fu) << 8 | (uint32_t)(d2 & 0x7Fu) << 16;
  }
}

/* ---- settings: the page keeps them (localStorage) and gives them back before boot */
static uint8_t store[SETTINGS_MAX];
static int32_t store_len = -1;
static uint32_t store_gen;
EXPORT(web_store)
uint8_t *web_store(void) { return store; }
EXPORT(web_store_len)
int32_t web_store_len(void) { return store_len; }
EXPORT(web_store_set_len)
void web_store_set_len(int32_t n) { store_len = n > (int32_t)SETTINGS_MAX ? (int32_t)SETTINGS_MAX : n; }
EXPORT(web_store_gen)
uint32_t web_store_gen(void) { return store_gen; }
int settings_load(void *p, uint32_t n) {
  if (store_len < 0 || (uint32_t)store_len != n) {
    return -1;
  }
  memcpy(p, store, n);
  return 0;
}
int settings_save(const void *p, uint32_t n) {
  if (n > sizeof store) {
    return -1;
  }
  memcpy(store, p, n);
  store_len = (int32_t)n;
  store_gen++;
  return 0;
}

/* ---- SysEx with a helper, as on the FM-1 (ota.c's frames: who it is, and sharing, share.c; never an update): the
 * page hands in one whole message (F0..F7) at a time, and takes out what it answered */
static uint8_t sx_in[4200], sx_out[4096];
static uint32_t app_sx_n; /* a Yamaha message for the app (fm1.h sysex_read), still in sx_in */
static uint32_t sx_in_n, sx_out_n;
static int ota_wire_send(const uint8_t *p, uint32_t n) {
  if (sx_out_n + n > sizeof sx_out) {
    return -1;
  }
  memcpy(sx_out + sx_out_n, p, n);
  sx_out_n += n;
  return 0;
}
static int ota_frame_get(const uint8_t **p, uint32_t *n) {
  if (app_sx_n) {
    return 0;
  }
  *p = sx_in + 1; /* between F0 and F7 */
  *n = sx_in_n - 2;
  return sx_in_n > 2;
}
static void ota_frame_done(void) { sx_in_n = 0; }
static uint32_t ota_now_ms(void) { return now_ms; }
static void ota_idle(void) {}
static int ota_erase(uint32_t off) { return -1; }
static int ota_prog(uint32_t off, const void *p, uint32_t n) { return -1; }
static int ota_fread(uint32_t off, void *p, uint32_t n) { return -1; }
static void ota_show(uint32_t step, int32_t code) {}
static void ota_commit(const uint8_t *parm) {}
static void share_frame(uint32_t cmd, const uint8_t *b, uint32_t n);
#define OTA_MORE share_frame
#include "ota.c"
/* the store (fm1.h): flash here is memory, which the page keeps (as the settings) */
static uint8_t flash[STORE_MAX + 4096u];
static uint32_t flash_gen;
static const uint8_t *store_mem(void) { return flash; }
static int store_erase(uint32_t off) {
  memset(flash + off, 0xFF, 4096u);
  return 0;
}
static int store_prog(uint32_t off, const uint8_t *p, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    flash[off + i] &= p[i]; /* as flash: only clears bits */
  }
  if (off == STORE_MAX) {
    flash_gen++; /* the record: it's done */
  }
  return 0;
}
#include "share.c"
EXPORT(web_flash)
uint8_t *web_flash(void) { return flash; }
EXPORT(web_flash_len)
uint32_t web_flash_len(void) { return sizeof flash; }
EXPORT(web_flash_gen)
uint32_t web_flash_gen(void) { return flash_gen; }
EXPORT(web_sysex_buf)
uint8_t *web_sysex_buf(void) { return sx_in; }
EXPORT(web_sysex_in)
int32_t web_sysex_in(uint32_t n) { /* 0: taken; -1: one is still waiting (the helper asks again, as with the FM-1) */
  if (sx_in_n || n < 3 || n > sizeof sx_in || sx_in[0] != 0xF0 || sx_in[n - 1] != 0xF7) {
    return -1;
  }
  sx_in_n = n;
  app_sx_n = sx_in[1] == 0x43 ? n : 0;
  return 0;
}
const uint8_t *sysex_read(uint32_t *n) { return *n = app_sx_n, app_sx_n ? sx_in : 0; }
void sysex_done(void) { app_sx_n = sx_in_n = 0; }
EXPORT(web_sysex_out)
uint8_t *web_sysex_out(void) { return sx_out; }
EXPORT(web_sysex_out_len)
uint32_t web_sysex_out_len(void) { return sx_out_n; }
EXPORT(web_sysex_out_clear)
void web_sysex_out_clear(void) { sx_out_n = 0; }

/* ---- print: a text ring the page drains into its console */
#define LOG 4096u
static char log_buf[LOG];
static uint32_t log_w, log_r;
static char log_out[LOG + 1];
void print(const char *s) {
  while (*s) {
    log_buf[log_w++ % LOG] = *s++;
    if (log_w - log_r > LOG) {
      log_r = log_w - LOG;
    }
  }
  log_buf[log_w++ % LOG] = '\n';
}
EXPORT(web_log)
char *web_log(void) { /* "" when nothing new */
  uint32_t n = 0;
  while (log_r != log_w) {
    log_out[n++] = log_buf[log_r++ % LOG];
  }
  log_out[n] = 0;
  return log_out;
}

/* ---- the clock: each millisecond one pass of loop(); the sound in blocks of 256 frames into a ring */
#define RING 4096u
static float ring[RING * 2u], out_l[1024], out_r[1024];
static uint32_t ring_w, ring_r, owed;
static int32_t blk[2u * HALF_FRAMES];

static void tick(void) {
  now_ms++;
  now_us += 1000u;
  ota_service(); /* as the FM-1's main loop, between passes of loop() */
  input_snapshot();
  loop();
  screen_flush();
  owed += SAMPLE_RATE;
  while (owed >= 1000u * HALF_FRAMES) {
    uint32_t i, q12 = (web_master_v * web_master_v) >> 8;
    owed -= 1000u * HALF_FRAMES;
    for (i = 0; i < 2u * HALF_FRAMES; i++) {
      blk[i] = 0;
    }
#if FOMA_MIDI_CLOCK
    clock_block(HALF_FRAMES, now_us);
#endif
    audio(blk, HALF_FRAMES);
    for (i = 0; i < HALF_FRAMES; i++) {
      uint32_t r = (ring_w++ % RING) * 2u, c;
      for (c = 0; c < 2u; c++) {
        int32_t v = (blk[2u * i + c] * (int32_t)q12) >> 12;
        v = v > 32767 ? 32767 : v < -32767 ? -32767
                                           : v;
        ring[r + c] = (float)v / 65536.0f; /* the FM-1's DAC gets it 6 dB down */
      }
    }
  }
}

EXPORT(web_boot)
void web_boot(void) {
  setup();
  screen_flush();
  fb_gen++;
}
EXPORT(web_out_l)
float *web_out_l(void) { return out_l; }
EXPORT(web_out_r)
float *web_out_r(void) { return out_r; }
EXPORT(web_now)
uint32_t web_now(void) { return now_ms; }
EXPORT(web_render)
void web_render(uint32_t n) { /* n frames (<= 1024) into out_l / out_r */
  uint32_t k;
  if (n > 1024u) {
    n = 1024u;
  }
  while (ring_w - ring_r < n) {
    tick();
  }
  for (k = 0; k < n; k++) {
    uint32_t i = (ring_r++ % RING) * 2u;
    out_l[k] = ring[i];
    out_r[k] = ring[i + 1u];
  }
}
