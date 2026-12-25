# FOMASEQ

A sequencer, sampler and synthesizer for the M-VAVE FM-1 (and SMK-37): 12 tracks on a timeline, SFZ instruments made
from your own samples, a DX7, ten more synth engines, drum machines, and effects busses with routing. Made with
[foma](https://github.com/konsumer/foma), and a more complete relative of
[fomajam](https://github.com/konsumer/fomajam).

Try it in the browser, load sounds into it, and install it from Chrome or Edge:
<https://konsumer.js.org/fomaseq/>

> The chip's time is limited: the demo song, with all its effects, takes about 70 % of it. When the notes that start
> would take more than there is, released and older ones are faded out first. `./fm1 flash --load` shows how busy a
> connected FM-1 is.

## What is in it

- **Timeline.** Clips (loops of notes and automation) are placed on 12 tracks, as long as you like; each place can be
  transposed or start later in its clip. 63 clips, 192 places, 2480 notes, a loop region, swing. Knobs turned while
  it records become automation.
- **Sampler.** Plays SFZ instruments, up to 20 voices. There are no samples in the firmware: you load yours.
- **DX7.** Six operators, all 32 algorithms, 12 voices. Reads standard SysEx: banks of 32 and single voices, from a file
  in the bank or sent to it over MIDI, and single parameter changes. Every parameter can be edited on it.
- **Synths.** ANALOG, LOFI, TRIO, WHEEL, NOISE, PHASE, VOICE, PHYS, STRING and SUPERSAW.
- **Drums.** The modeled 808, 909, SDS and CR78, on General MIDI notes.
- **MIDI out** tracks, with four controllers each.
- **Busses.** Four, and the master, with two effects each: delay, reverb, chorus, flanger, phaser, filter, drive, crush,
  EQ, compressor, ducking, tremolo and ring modulation. Each track has a send to every bus, or goes to one; each bus
  goes to the master or another bus, with sends of its own.

## On the FM-1

| Button        | What it does                                                                                         |
| ------------- | ---------------------------------------------------------------------------------------------------- |
| SEQ           | the timeline; again: the notes of the clip under the cursor                                          |
| EDIT          | the track's sound                                                                                    |
| HOME          | scope, then mix, then MIDI in                                                                        |
| FX            | the busses (SELECT picks one)                                                                        |
| GLO           | the song: tempo, MIDI, look, a new song                                                              |
| SEL           | the next set of knobs on the page                                                                    |
| PLAY REC SAVE | play (from the cursor on the timeline), record, keep the song (once it is stopped)                   |
| LFO           | timeline: the clip once more after this one; clip: twice as long                                     |
| ARP           | timeline: make this place a clip of its own; clip: notes to the grid; sound: the DX7's next operator |
| ENV           | timeline and clip: delete; elsewhere: all sound off                                                  |

SELECT picks the track, PRESETS its sound, ALGORITHM the tempo (or a DX7's algorithm). The bar at the bottom always
shows what KNOB1-4 do. The keys play the track; on the mix page they mute and solo.

## Your own sounds

The page's **Manager** tab shows what is on the FM-1, and changes it: read it, add, rename, move, listen to or remove
instruments and DX7 voices, and write it back. It adds SFZ instruments (folders or .zip, with .wav, .flac, .ogg or .mp3
samples), folders of samples, DX7 `.syx` files, and fomajam's kits. A folder of files named after drum voices (`bd.wav`, `sd.wav`, ...) becomes a drum kit, one with notes in the names (`piano-C4.wav`) is spread over
the keys, any other is one sample to a key. To make or edit SFZ files, there is
[sfzmaker](https://konsumer.js.org/sfzmaker/).

There is room for **264 KiB** (92 KiB on the SMK-37), in 4 bits a sample: about 24 seconds at 22 kHz. A library that is
bigger gets a lower sample rate, then shorter samples. Large multisampled instruments will not sound as they do on a
computer.

It all comes out again, too: an instrument as a .zip with its `.sfz` and `samples/`, DX7 voices as `.syx` (one, or banks
of 32), or everything in one .zip. DX7 voices are kept in the bank (up to 128) or in the song's cartridge (32, which take
no room from the samples). **Back up the FM-1** saves its song and bank as they are, to restore later.

Without a browser:

```sh
cc -O2 -Ibank bank/cli.c -o build/fsbank
build/fsbank fomaseq-kits.bin piano.sfz drums.sfz rom1a.syx
```

### SFZ

Played: key and velocity zones, round robin, random, keyswitches, release, first and legato triggers, `group` and
`off_by`, polyphony, all loop modes (and `loop_crossfade`), `offset`, `end`, `delay`, `count`, `direction`, both filters
(all the SFZ 1 types, 4 and 6 poles, shelves and peak), three EQ bands, the amplitude, filter and pitch envelopes and
LFOs, crossfades by key, velocity and controller, velocity curves, controllers, bend and aftertouch on nearly all of
it, `<control>`, `<master>`, `#define`, `#include` and the `*sine`, `*saw`, `*square`, `*triangle` and `*noise` generators.

Not played: SFZ 2's own envelopes (`eg1_...`), more than one of its LFOs on each of pitch, filter and volume, `<curve>`,
`<effect>`, and ARIA's extended controllers (above 127). The Manager tab lists every opcode it left out.

## Songs, and other gear

The **Songs** tab saves and loads setups (the song and its bank), writes the timeline as a MIDI file, and makes a
timeline from one. [fm1buddy](https://github.com/konsumer/fm1buddy) can save and load the same setups without a computer
(`fomaseq.bin`, `fomaseq-kits.bin`, or a `kits/` folder), and send `.syx` files.

The converter (`bank/fsbank.c`, used as [bank/make.h](bank/make.h) says) is one C file that needs no library and no file
system, so that other devices can make banks too. The bank's format is in [bank/fsbank.h](bank/fsbank.h).

## Develop

Only Docker is needed:

```sh
./fm1 dev          # http://localhost:8000: the emulator, the installer, the rescue; rebuilds when you save
./fm1 build        # build/fomaseq-VERSION.fwsc
sh test/run.sh     # the tests (after a build): a C compiler, python3 and node
```

`src/engine.c` mixes and keeps time, `src/seq.c` is the timeline, `src/sampler.c`, `dx7.c`, `synths.c` and `drums.c` the
machines, `src/fx.c` the effects, `src/params.c` everything a knob can turn, `src/main.c` the screen. What they can call is
in [platform/fm1.h](platform/fm1.h). Name, version and package identity: [firmware.json](firmware.json). The rules of the
chip (no floats, keep `audio()` short, ...) are in
[foma's README](https://github.com/konsumer/foma#the-rules-of-the-chip).

Every push to `main` publishes the page to GitHub Pages (Settings → Pages → Source: GitHub Actions); a tag (`v0.2`) also
makes a release with the `.fwsc` files.

Installing firmware is at your own risk. If the FM-1 does not start, hold OCT- while switching it on (the USB rescue),
then install from the page.

## License

GPL-3.0-only. Credits and third-party parts: [LICENSING.md](LICENSING.md).
