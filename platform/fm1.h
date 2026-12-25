/* SPDX-License-Identifier: GPL-3.0-only */
/* foma: everything your firmware can use. The same calls work on the FM-1 and in the browser
 * emulator. Your code supplies three functions:
 *
 *   void setup(void)                           once, at power-on
 *   void loop(void)                            over and over; keep each pass short (a few ms)
 *   void audio(int32_t *out, uint32_t frames)  the sound: add to out, L R L R ..., +-32767
 *
 * The chip has no FPU: integers only (no float, no double, no 64-bit division). */
#ifndef FM1_H
#define FM1_H
#include <stdint.h>

/* ---- build options: firmware.json "options" turns them on or off (all on unless it says otherwise). What an
 * option adds is only there when it is on: using it otherwise fails the build */
#ifndef FOMA_USB_AUDIO
#define FOMA_USB_AUDIO 1 /* usb_audio: a computer or tablet plays into the FM-1 over USB: audio_in() */
#endif
#ifndef FOMA_TRS_MIDI
#define FOMA_TRS_MIDI 1 /* trs_midi: MIDI in on the 3.5 mm jack too, through midi_read() */
#endif
#ifndef FOMA_MIDI_CLOCK
#define FOMA_MIDI_CLOCK 1 /* midi_clock: one MIDI clock for audio(), its own or followed: clock_*() */
#endif
#ifndef FOMA_BLUETOOTH
#define FOMA_BLUETOOTH 0 /* bluetooth: BLE MIDI, bt_*() (firmware.json "boards": "fm1bt") */
#endif
/* the board: 0 the FM-1 (and the emulator), 1 the M-Vave SMK-37 (firmware.json "boards"). The calls below are the
 * same on both; the SMK-37's extras (velocity, wheels, faders, its four more buttons, colored pads) answer
 * "nothing there" on the FM-1 */
#ifndef FOMA_SMK37
#define FOMA_SMK37 0
#endif

void setup(void);
void loop(void);
void audio(int32_t *out, uint32_t frames);

/* ---- time */
#define SAMPLE_RATE 44100u
uint32_t millis(void); /* ms since power-on */
uint32_t micros(void); /* us, wraps every ~179 s: use differences */

/* ---- keys: 27, bit 0 = F3 .. bit 26 = G5. "pressed" / "released" are for this pass of loop() */
#define KEY_COUNT 27
#define KEY_FIRST_NOTE 53 /* MIDI note of key 0 (F3) */
uint32_t keys(void);      /* bit k: key k held */
int key_held(int k);
int key_pressed(int k);
int key_released(int k);
int key_velocity(int k); /* 1..127: how hard key k was last played (SMK-37: its pad); the FM-1: always 100 */

/* ---- the SMK-37's keybed (FOMA_SMK37 only): 37 keys, C3..C6. Its note keys are the pads; the keybed is apart,
 * and its key 5 (F3) is where note key 0 is */
#define KEYBED_COUNT 37
#define KEYBED_F3 5
int keybed_pressed(int k);
int keybed_released(int k);
int keybed_velocity(int k); /* 1..127 */

/* ---- buttons */
enum {
  BTN_OCT_DOWN,
  BTN_OCT_UP,
  BTN_FX,
  BTN_SEL,
  BTN_ENV,
  BTN_LFO,
  BTN_EDIT,
  BTN_GLO,
  BTN_HOME,
  BTN_SAVE,
  BTN_ARP,
  BTN_SEQ,
  BTN_PLAY,
  BTN_REC,
  BTN_KNOB_BANK, /* the SMK-37's own four: never pressed on the FM-1 */
  BTN_FADER_BANK,
  BTN_LEFT,
  BTN_RIGHT,
  BTN_COUNT
};
/* the SMK-37's buttons by their labels: each is the FM-1 button it stands for (OCTAVE-/+, FX, ARP and SEQ have the
 * FM-1's names; KNOB BANK, FADER BANK, < and > are above) */
#define BTN_SCALE BTN_SEL
#define BTN_CHORD BTN_ENV
#define BTN_NOTE_REPEAT BTN_LFO
#define BTN_PARA BTN_EDIT
#define BTN_GLOBE BTN_GLO
#define BTN_PATCH BTN_HOME
#define BTN_BT BTN_SAVE
#define BTN_SEQ_PLAY BTN_PLAY
#define BTN_SEQ_REC BTN_REC
uint32_t buttons(void); /* bit b: button b held */
int button_held(int b);
int button_pressed(int b);
int button_released(int b);

/* ---- encoders: detents turned since the last pass of loop(), + = clockwise */
enum {
  ENC_SELECT,
  ENC_ALGORITHM,
  ENC_KNOB1,
  ENC_KNOB2,
  ENC_KNOB3,
  ENC_KNOB4,
  ENC_PRESETS,
  ENC_COUNT
};
int32_t encoder(int e);
uint32_t master_knob(void); /* the MASTER knob 0..1023; it is also the volume */

/* ---- the SMK-37's wheels and faders (the FM-1: none) */
int pitch_wheel(void); /* -8192..8191, 0 at rest (it calibrates itself as it is used); the FM-1: 0 */
int mod_wheel(void);   /* 0..127, 0 at the bottom; the FM-1: 0 */
#define FADER_COUNT 4
int fader(int i); /* fader i (0..3, left to right): 0..127; -1 if there is none (the FM-1) */

/* ---- LEDs */
void led_key(int k, int on);
void led_key_color(int k, uint16_t color); /* RGB565, 0 = off: the SMK-37's pads (the white keys) light in it; the
                                              FM-1's key LEDs just go on */
void led_button(int b, int on);
void led_backlight(int level); /* every key and button glows dimly: 0 off, 1 low, 2 full */

/* ---- screen: 240 x 240, RGB565. Draw anywhere, any time in loop(); what changed is sent
 * after loop() returns. Sending is ~0.3 ms per row: draw only what changed. */
#define SCREEN_W 240
#define SCREEN_H 240
#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define BLACK 0x0000u
#define WHITE 0xFFFFu
enum { FONT_SMALL,
       FONT_BIG }; /* 8 x 16 (ASCII); 16 x 32 (capitals, digits, signs) */
void clear(uint16_t color);
void pixel(int x, int y, uint16_t color);
void rect(int x, int y, int w, int h, uint16_t color);
void frame(int x, int y, int w, int h, uint16_t color); /* outline */
void line(int x0, int y0, int x1, int y1, uint16_t color);
int text(int x, int y, const char *s, uint16_t color, int font); /* returns the x after it */
int text_width(const char *s, int font);
int text_height(int font);

/* ---- MIDI in over USB (and the TRS jack: trs_midi; BLE: bluetooth), out over USB (and BLE) (any channel; SysEx
 * belongs to the updater).
 * midi_read gives channel messages, and clock / start / continue / stop (0xF8 0xFA 0xFB 0xFC) unless the clock
 * helper (midi_clock) takes them. midi_send works from loop() and audio() */
enum { MIDI_USB = 1,
       MIDI_TRS = 2,
       MIDI_BLE = 4,
       MIDI_ANY = 7 };
int midi_read(uint8_t *status, uint8_t *d1, uint8_t *d2); /* 0: none; else where it came from: MIDI_USB, MIDI_TRS, MIDI_BLE */
void midi_send(uint8_t status, uint8_t d1, uint8_t d2);
void midi_frame(uint32_t at); /* audio() only: the frame of this block the next midi_send calls fall on (Bluetooth
                               * MIDI stamps them with that time; USB has no time stamps). 0 when audio() starts */

#if FOMA_MIDI_CLOCK
/* ---- MIDI clock (midi_clock): one clock for the app, 24 ticks a beat. It runs at clock_tempo(), or follows the
 * clock coming in (clock_follow); either way, in audio(), clock_events() gives this block's ticks and start /
 * continue / stop, in order, each at the frame it falls on. Count ticks to keep time: a 16th note is 6.
 * clock_send(1) sends it out over USB MIDI too (a followed clock is passed on). Set it up from loop() */
enum { CLOCK_TICK = 1,
       CLOCK_START,
       CLOCK_CONTINUE,
       CLOCK_STOP };
typedef struct {
  uint16_t at;  /* the frame in this block */
  uint8_t what; /* CLOCK_* */
} clock_event_t;
#define CLOCK_EVENTS 32            /* at most this many a block */
void clock_follow(int from);       /* 0: its own tempo; MIDI_USB, MIDI_TRS or MIDI_ANY: the clock coming in */
void clock_send(int on);           /* 1: send it over USB MIDI */
void clock_tempo(uint32_t bpm100); /* its own tempo, BPM x 100 (12000: 120 BPM) */
void clock_start(void);            /* start, continue, stop from the app (following: the other device's too) */
void clock_continue(void);
void clock_stop(void);
int clock_events(const clock_event_t **ev); /* audio() only: this block's events; returns how many */
uint32_t clock_bpm(void);                   /* BPM x 100: its tempo, or the followed clock's (0: none coming) */
#endif

#if FOMA_BLUETOOTH
/* ---- Bluetooth MIDI (bluetooth). Off until bt_enable(BT_MIDI) (from loop()). Phones and computers connect to the FM-1
 * (it shows up as a BLE MIDI device), or it connects to one itself (a controller, another FM-1): ble_scan() (15 s of
 * looking), then ble_device() / ble_connect(). One link at a time, no pairing. MIDI from it comes in through midi_read
 * (MIDI_BLE), and midi_send goes out over it too. bt_enable(0) switches it off (the link ends, advertising stops) */
enum { BT_AUDIO = 1,
       BT_MIDI = 2 };
enum { BLE_OFF,
       BLE_IDLE,
       BLE_ADVERTISING,
       BLE_SCANNING,
       BLE_CONNECTING,
       BLE_DISCOVERING,
       BLE_CONNECTED,
       BLE_READY,
       BLE_DISCONNECTING };
typedef struct {
  uint8_t ready;                          /* the radio has started */
  uint8_t audio_connected, audio_playing; /* (foma's "mvave" platform only) */
  uint8_t ble_role, ble_state;            /* BLE_* (BLE_READY: MIDI flows) */
  uint8_t ble_count, ble_error;
} bt_status_t;
int bt_enable(int features); /* BT_MIDI, 0 off */
void bt_status(bt_status_t *s);
int ble_central(int on);                                           /* 1: you mean to connect out (bt_status's ble_role) */
int ble_scan(void);                                                /* 15 s of looking for BLE MIDI devices */
int ble_device(int i, char name[25], int *rssi);                   /* 0: device i of the scan (rssi: rough, larger is nearer) */
int ble_device_addr(int i, uint8_t addr[6], int *random);          /* 0: device i's address (least significant octet first) */
int ble_find(const uint8_t addr[6], int random, const char *name); /* the scan's index of that device (by address, else
                                                                    * by name when name is not empty), -1: not seen */
int ble_connect(int i);
int ble_disconnect(void); /* leave the device we connected to (a computer connected to us stays) */
int ble_forget(void);
const int32_t *bt_audio_in(void);
#endif

#if FOMA_USB_AUDIO
/* ---- audio from a computer or tablet over USB (usb_audio): the FM-1 is a 44.1 kHz stereo output it can pick.
 * In audio(): this block's frames, L R L R ..., +-32767 (process it, record it, add it to out), or 0 when nothing
 * plays. The platform doesn't play it itself */
const int32_t *audio_in(void);
#endif

/* ---- settings: up to SETTINGS_MAX bytes that survive power-off (six 4 KiB flash sectors, less a header). Saving stalls the sound for
 * ~50 ms a sector:
 * save when nothing plays, never in a loop (flash wears out) */
#define SETTINGS_MAX 24564u
int settings_load(void *p, uint32_t n); /* 0: loaded; else p is untouched */
int settings_save(const void *p, uint32_t n);

/* ---- sharing: a helper on USB (fm1buddy) keeps what the app gives it on its SD card and brings it back later, as one
 * block of up to SHARE_MAX bytes (the settings, say). The app supplies these two; without them there's nothing to share.
 * Both are called between passes of loop(). See platform/src/share.c for how they travel
 *   share_get(&n)    what to keep: the bytes, and how many
 *   share_put(p, n)  take these back (share_get's, maybe from an older version of the app): SHARE_OK or why not */
#define SHARE_MAX SETTINGS_MAX
enum { SHARE_OK,
       SHARE_BUSY,       /* not now (it's playing) */
       SHARE_BAD,        /* not something it knows */
       SHARE_INCOMPLETE, /* (the platform's: not all of it came, or it came wrong) */
       SHARE_FAILED };   /* taken, but saving it didn't work */
const void *share_get(uint32_t *n);
int share_put(const void *p, uint32_t n);

/* ---- the store: flash a helper fills with what's too big for the settings (fomajam: its samples), as block 1 of
 * sharing. The app reads it as memory (the audio too: it's in the flash the code runs from). FM-1 and the emulator:
 * STORE_MAX is 264 KiB; SMK-37: 92 KiB. Rewriting it stalls the sound (~50 ms a 4 KiB sector)
 *   store_data(&n)  what's in it, as the helper wrote it (and checked): 0 (n 0) when nothing is
 * The app may supply these two:
 *   store_begin()   it's about to be rewritten: stop reading it. SHARE_OK, or SHARE_BUSY (not now: it's playing)
 *   store_done()    it was (store_data has what's new, or nothing if it didn't finish) */
#if FOMA_SMK37
#define STORE_MAX (92u * 1024u)
#else
#define STORE_MAX (264u * 1024u)
#endif
const uint8_t *store_data(uint32_t *n);
int store_begin(void);
void store_done(void);

/* ---- SysEx for the app: Yamaha's (F0 43 ... F7: DX7 voices and banks), in over USB. The next whole message, up to
 * SYSEX_MAX bytes with its F0 and F7, or 0. Take it, then sysex_done(): the next one can come in after that */
#define SYSEX_MAX 4104u
const uint8_t *sysex_read(uint32_t *n);
void sysex_done(void);

/* ---- helpers for sound without floats */
/* a full cycle over 2^32 -> -32767..32767: a refined parabola, ~0.1 %. (Always inline: a call a sample costs more than it) */
static inline __attribute__((always_inline)) int32_t sine(uint32_t phase) {
  int32_t x = (int32_t)phase >> 16, ax = x < 0 ? -x : x, y, ay;
  y = (x * (32768 - ax)) >> 13; /* 4x(1-|x|), Q15 */
  ay = y < 0 ? -y : y;
  y += ((((y * ay) >> 15) - y) * 7373) >> 15; /* + 0.225 (y|y| - y) */
  y = y < 32767 ? y : 32767;
  return y > -32767 ? y : -32767;
}
uint32_t note_inc(int note);           /* phase step per frame of a MIDI note (0..127) at SAMPLE_RATE */
uint32_t random32(void);               /* xorshift */
void format_int(char *buf, int32_t v); /* decimal, buf of 12 */
void print(const char *s);             /* to the emulator's console (nothing on the FM-1) */

/* code (HOT) and constants (HOT_DATA) kept in RAM, not in flash behind its small cache: for what audio() runs all the
 * time. 21 KiB in all */
#if defined(__wasm__) || defined(FOMA_HOST)
#define HOT
#define HOT_DATA
#else
#define HOT __attribute__((section(".hot_text")))
#define HOT_DATA __attribute__((section(".hot_data")))
#endif

/* before a short loop that runs for every sample: four turns written out, as the chip's jumps cost more than its sums */
#define UNROLL _Pragma("clang loop unroll_count(4)")

/* yours if you like: a word ./fm1 flash --load shows next to how long audio() takes */
uint32_t app_stat(void);

/* between writing what audio() (an interrupt) reads and the flag that says it's there: the compiler keeps their order */
#define compiler_barrier() __asm__ volatile("" :: \
                                                : "memory")

/* big buffers (delay lines, samples): RAM is 96 KiB, the pool ~200 KiB more
 *   static int16_t delay[48000] POOL; */
#if defined(__wasm__) || defined(FOMA_HOST) /* (a test on a computer) */
#define POOL
#else
#define POOL __attribute__((section(".pool"), aligned(4))) /* aligned: word access into a byte buffer */
#endif

#endif
