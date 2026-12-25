# Licensing

FOMASEQ is licensed under GPL-3.0-only (see `LICENSE`), like Felucca, SLOOP and Dinghy, which it builds on. Anyone who
receives a firmware built from this project is also entitled to its source code.

## Who wrote what

| Files                                                                                                                                                                                                       | Author                                                                                                                                                                                                                                                                                                                                                |
| ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `platform/hal/`, `platform/loader/`, `platform/src/`, `platform/crt0.S`, `platform/app.ld`, `tools/fm1pkg_make.py`, `tools/lz4blk.py`, `web/fm1ota.js`, `web/fm1pkg.js`, the FM-1 parts of `tools/build.py` | Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments ([Felucca](https://github.com/hugelton/Felucca)), including the changes made by [SLOOP](https://github.com/isod89/sloop-fm1) (isod89), as carried by [Dinghy](https://github.com/zvenson/dinghy) (zvenson) and [X0X](https://github.com/charlesvestal/fm1-x0x) (Charles Vestal) |
| `platform/fm1.c`                                                                                                                                                                                            | Based on Dinghy's `platform.c` (zvenson), adapted to `fm1.h`                                                                                                                                                                                                                                                                                          |
| `platform/fm1.h`, `platform/common.c`, `platform/clock.c`, `platform/web.c`, `web/` (the page and the emulator), `fm1`                                                                                      | [foma](https://github.com/konsumer/foma)                                                                                                                                                                                                                                                                                                              |
| `src/`, `bank/`, `tools/drums.py`, `tools/tables.py`, `tools/dx7_tables.py`, `test/`, `firmware.json`, and FOMASEQ's changes to the files above                                                        | FOMASEQ's authors, much of it from [fomajam](https://github.com/konsumer/fomajam)                                                                                                                                                                                                                                                                                                                                     |

`platform/bigscreen.h` (Big Screen) is [foma](https://github.com/konsumer/foma)'s `bigscreen/bigscreen.h`, MIT (the notice
is in the file).

The SMK-37 board support (`platform/hal/smk_input.h` and the `FOMA_SMK37` parts of `platform/`, the SMK-37
layout in `tools/fm1pkg_make.py`) is ported from the Felucca SMK-37 layer, Copyright (C) 2026 M. Geisler
([genkigenki](https://github.com/genkigenki/Felucca/tree/smk37), GPL-3.0-only), with the hardware map of the
[fm1-to-smk37](https://github.com/genkigenki/fm1-to-smk37) kit.

The modeled drum machines (`tools/drums.py`, the `src/drums.h` it generates, and `src/drums.c`) are ported from
trommelsynthesizer in [poketrack](https://github.com/konsumer/poketrack) (zlib license), by the same author.

## Synth engines

The synth engines in `vendor/` come from [Felucca](https://github.com/hugelton/Felucca), Copyright (C) 2026 Leo
Kuroshita (@kurogedelic), Hügelton Instruments. `src/synths.c` hosts them. See `vendor/README.md` for the exact
versions.

- **From Felucca-Engines (MIT, `vendor/felucca-engines/LICENSE`):** ANALOG, LOFI, TRIO, WHEEL and NOISE, plus `dsp.c`,
  the engine interface and the table generator.
- **From Felucca (GPL-3.0-only):** PHASE, VOICE and PHYS. PHYS includes `phys_dsp.c` (from DaisySP) and `phys_symp.c`
  (from Rings), both MIT; their licenses are in `vendor/felucca/MIT-DaisySP.txt` and `vendor/felucca/MIT-Rings.txt`.

The DX7 (`src/dx7.c`, and `tools/dx7_tables.py`, which makes its tables) is derived from msfa, the
[music synthesizer for Android](https://github.com/google/music-synthesizer-for-android), Copyright 2012 Google Inc.,
Apache-2.0 (`LICENSES/Apache-2.0.txt`): its envelopes, algorithms and scaling, rewritten in integer C for this chip and
changed (44.1 kHz, blocks of 32 frames, amplitude modulation, the feedback rings of algorithms 4 and 6, quick controls).
The voices in `tools/dx7_tables.py` were written for FOMASEQ; none are Yamaha's.

STRING (`src/eng_string.h`) and SUPERSAW (`src/eng_supersaw.h`) are fomajam's. SUPERSAW's detune and mix curves
follow Adam Szabo's published measurements of the Roland JP-8000 ("How to Emulate the Super Saw", 2010).

The USB audio from a computer in `platform/src/usb.c` (`FOMA_USB_AUDIO`) is ported from
[felucca-bsp](https://github.com/hugelton/felucca-bsp) (commit 5758857, MPL-2.0, by Leo Kuroshita), whose license lets
it be used under GPL-3.0; this version uses integer math.

The reverb in `src/fx.c` uses the delay lengths and structure of Jezar's Freeverb, which is public domain.

Bluetooth MIDI ([foma](https://github.com/konsumer/foma)'s; the files are here, but none of FOMASEQ's packages use them):

- `platform/ble/`: Henri David's (hdavid) BLE stack from [Optimist](https://github.com/w0ts/optimist), as
  [fm1-base](https://github.com/charlesvestal/fm1-base) (Charles Vestal) carries it in `bt/ble` (commit 4039a8b).
  Its files are `GPL-3.0-only OR MPL-2.0` ([w0ts/optimist#55](https://github.com/w0ts/optimist/issues/55)), used here
  under GPL-3.0-only.
- `platform/hal/fm1_ble.h`, `fm1_ble_rf.h`: the radio drivers, Optimist's, from
  [felucca-bsp](https://github.com/hugelton/felucca-bsp) (commit b0b2428), `GPL-3.0-only OR MPL-2.0`. The flash's
  unique-ID read (`fl_uid_ram` in `platform/hal/fm1_flash.h`) is felucca-bsp's too (MPL-2.0).
- `platform/hal/ble_rf_tables_v15.h` (the radio's start-up writes, recorded from M-VAVE's stock V15 firmware: JieLi's
  and M-VAVE's) and `platform/hal/fm1_rf_cal.h` (JieLi's radio calibration, rewritten in C by Charles Vestal), from
  felucca-bsp (b0b2428): Apache-2.0 (`LICENSES/Apache-2.0.txt`, which a package built with them ships). Their headers say
  where they come from and what changed.
- `platform/bt.c` (the glue) is foma's; the radio's constant trims in it are fm1-base's.

## Third-party material

| What                                                                                      | License     | Where                                           |
| ----------------------------------------------------------------------------------------- | ----------- | ----------------------------------------------- |
| Terminus font (ter-u16n), rendered into `platform/gen/felucca_font.h`                     | SIL OFL 1.1 | `platform/gen/Terminus-LICENSE.txt`             |
| `platform/sdk/uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin` from JieLi's AC79NN_SDK_V1.2.1 | Apache-2.0  | <https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK> |
| JieLi's toolchain, downloaded into the Docker image                                       | JieLi's     | <https://pkgman.jieliapp.com/s/linux-toolchain> |

## Trademarks

"M-VAVE" and "FM-1" belong to their owners; "Felucca" and "Hügelton Instruments" belong to Hügelton Instruments. This
project is not made or endorsed by them.
