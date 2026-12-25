// The page's side against the emulator's firmware (build/web, so after ./fm1 build): sharing, the converter, songs and
// MIDI files. node test/share.mjs [--shots DIR]: also the screens, as .ppm
import { readFile, writeFile, mkdir } from 'node:fs/promises'
import { info, readBlock, writeBlock, SONG, SAMPLES } from '../web/fm1share.js'
import { make, find, describe, folderSfz, wav } from '../web/fsbank.js'
import { readSong, songMidi, readMidi, midiSong, trackNotes, SIZE } from '../web/fm1song.js'

const root = new URL('../', import.meta.url)
const wasm = await readFile(new URL('build/web/firmware.wasm', root))
const conv = await readFile(new URL('build/web/fsbank.wasm', root))
let [good, bad] = [0, 0]
const check = (ok, what) => {
  if (ok) good++
  else {
    bad++
    console.log(`FAIL ${what}`)
  }
}

export async function boot() {
  const { instance } = await WebAssembly.instantiate(wasm, { env: new Proxy({}, { get: () => () => 0 }) })
  const ex = instance.exports
  ex.web_master(700)
  ex.web_boot()
  const fm1 = {
    ex,
    peak: 0,
    q: [],
    run(ms) {
      for (let i = 0; i < (ms * 44.1) / 128; i++) {
        ex.web_render(128)
        for (const v of new Float32Array(ex.memory.buffer, ex.web_out_l(), 128)) this.peak = Math.max(this.peak, Math.abs(v))
        const k = ex.web_sysex_out_len()
        if (k) {
          this.q.push(Array.from(new Uint8Array(ex.memory.buffer, ex.web_sysex_out(), k)))
          ex.web_sysex_out_clear()
        }
        while (ex.web_midi_out() >= 0);
      }
    },
    tap(b) {
      ex.web_buttons(1 << b)
      this.run(60)
      ex.web_buttons(0)
      this.run(60)
    },
    // fm1share.js's link
    send(bytes) {
      new Uint8Array(ex.memory.buffer, ex.web_sysex_buf(), bytes.length).set(bytes)
      ex.web_sysex_in(bytes.length)
      return true
    },
    drain() {
      this.q.length = 0
    },
    async read(ms) {
      for (let t = 0; t < ms && !this.q.length; t += 3) this.run(3)
      return this.q.shift() || null
    },
    log() {
      const m = new Uint8Array(ex.memory.buffer, ex.web_log())
      return new TextDecoder().decode(m.slice(0, m.indexOf(0)))
    },
    async shot(path) {
      const fb = new Uint16Array(ex.memory.buffer, ex.web_fb(), 240 * 240)
      const out = Buffer.alloc(240 * 240 * 3)
      fb.forEach((v, i) => {
        const c = ((v & 255) << 8) | (v >> 8)
        out[3 * i] = (c >> 11) << 3
        out[3 * i + 1] = ((c >> 5) & 63) << 2
        out[3 * i + 2] = (c & 31) << 3
      })
      await writeFile(path, Buffer.concat([Buffer.from('P6 240 240 255\n'), out]))
    }
  }
  fm1.run(1500)
  return fm1
}

const sine = (hz, seconds, rate = 44100) => {
  const n = seconds * rate
  const b = Buffer.alloc(44 + n * 2)
  b.write('RIFF', 0)
  b.writeUInt32LE(36 + n * 2, 4)
  b.write('WAVEfmt ', 8)
  b.writeUInt32LE(16, 16)
  b.writeUInt16LE(1, 20)
  b.writeUInt16LE(1, 22)
  b.writeUInt32LE(rate, 24)
  b.writeUInt32LE(rate * 2, 28)
  b.writeUInt16LE(2, 32)
  b.writeUInt16LE(16, 34)
  b.write('data', 36)
  b.writeUInt32LE(n * 2, 40)
  for (let i = 0; i < n; i++) b.writeInt16LE(Math.round(16000 * Math.sin((2 * Math.PI * hz * i) / rate)), 44 + 2 * i)
  return b
}

const fm1 = await boot()
const i = await info(fm1)
check(i && i.name === 'FOMASEQ' && i.size === SIZE, `it says what it is: ${JSON.stringify(i)}`)
const song = await readBlock(fm1, SONG)
const s = readSong(song)
check(s.places.length > 0 && s.bpm > 40, 'the first song reads')

// the timeline out as MIDI, and in again: the same notes
const mid = songMidi(song)
const m = readMidi(mid)
const want = Array.from({ length: 12 }, (_, t) => trackNotes(s, t)).flat().length
const has = m.parts.reduce((n, p) => n + p.notes.length, 0)
check(want > 50 && Math.abs(has - want) <= want * 0.02, `the MIDI file has ${has} notes of ${want}`)
check(Math.abs(m.bpm - s.bpm) < 0.1, `its tempo ${m.bpm}, ${s.bpm}`)
const again = midiSong(song, mid)
check(again.left === 0 && again.notes === has, `back in: ${again.notes} of ${has}, ${again.left} left`)
await writeBlock(fm1, SONG, again.song)
const now = readSong(await readBlock(fm1, SONG))
check(Array.from({ length: 12 }, (_, t) => trackNotes(now, t)).flat().length === has, 'the firmware took it')

// a song that is not one: refused, the old one stays
const broken = song.slice()
broken[24] = 0xff
broken[25] = 0xff
let refused = ''
await writeBlock(fm1, SONG, broken).catch((e) => (refused = e.code))
check(refused === 'bad' || refused === 'failed', `a broken song: ${refused || 'taken'}`)

// a library: SFZ in folders with the same names inside, a kit, a multisample, DX7 voices
const syx = Buffer.concat([Buffer.from([0xf0, 0x43, 0, 9, 0x20, 0]), Buffer.alloc(4096, 0), Buffer.from([0, 0xf7])])
for (let v = 0; v < 32; v++) syx.write(`VOICE ${String(v + 1).padStart(2, '0')}  `, 6 + 128 * v + 118, 'latin1')
const files = new Map(
  Object.entries({
    'lib/one/one.sfz': '<region> sample=s/a.wav pitch_keycenter=69 #x\n#include "more.txt"\n',
    'lib/one/more.txt': '<region> sample=s\\B.wav key=20\n',
    'lib/one/s/a.wav': sine(440, 1),
    'lib/one/s/b.wav': sine(220, 0.5),
    'lib/two/two.sfz': '<region> sample=s/a.wav pitch_keycenter=69',
    'lib/two/s/a.wav': sine(880, 1),
    'drums/bd.wav': sine(60, 0.3),
    'drums/ch.wav': sine(6000, 0.1),
    'drums/oh.wav': sine(5000, 0.3),
    'multi/x-C3.wav': sine(130.8, 0.5),
    'multi/x-C4.wav': sine(261.6, 0.5),
    'dx/bank.syx': syx
  }).map(([k, v]) => [k, new Blob([v])])
)
const found = find(files)
check(found.map((f) => `${f.kind}:${f.name}`).join() === 'sfz:one,sfz:two,folder:drums,folder:multi,syx:bank.syx', `found: ${found.map((f) => `${f.kind}:${f.name}`)}`)
check(/lokey=55 hikey=127/.test(folderSfz(['x-C3.wav', 'x-C4.wav']).text), 'notes in the names spread over the keys')
check(folderSfz(['1.wav', '2.wav']).text.includes('key=42'), 'others: one to a key')
check(wav(new Uint8Array(sine(440, 1))).frames === 44100, 'a .wav reads')
const made = await make(files, found, { wasm: conv })
const d = describe(made.bank)
check(d && d.insts.map((k) => k.name).join() === 'ONE,TWO,DRUMS,MULTI' && d.voices.length === 32 && d.voices[31] === 'VOICE 32', `the bank: ${JSON.stringify(d)}`)
check(d.samples === 8, `${d.samples} samples: the same name in two folders is two`)
check(made.bank.length <= 264 * 1024, `${made.bank.length} bytes`)
await writeBlock(fm1, SAMPLES, made.bank)
const back = await readBlock(fm1, SAMPLES)
check(Buffer.compare(Buffer.from(back), Buffer.from(made.bank)) === 0, 'the bank is in the store')

console.log(`share: ${good} ok, ${bad} failed`)
if (fm1.log()) console.log(`its log: ${fm1.log()}`)
const at = process.argv.indexOf('--shots')
if (at > 0) {
  const dir = process.argv[at + 1]
  await mkdir(dir, { recursive: true })
  const f = await boot()
  // what is pressed and turned before each: a button by its name, a knob as [encoder, steps]
  const B = { FX: 2, SEL: 3, ENV: 4, LFO: 5, EDIT: 6, GLO: 7, HOME: 8, SAVE: 9, ARP: 10, SEQ: 11, PLAY: 12, REC: 13 }
  await writeBlock(f, SAMPLES, made.bank)
  await f.shot(`${dir}/00-start.ppm`)
  const tour = [['HOME'], ['FX'], ['GLO'], ['SEQ'], ['SEQ'], ['EDIT'], [[0, 2], 'EDIT'], [[1, 1]], [[1, 1]], [[1, 3]], [[0, 1]], [[1, 1]], [[1, 1]]]
  let n = 1
  for (const steps of tour) {
    for (const what of steps) {
      if (typeof what === 'string') f.tap(B[what])
      else for (let k = 0; k < Math.abs(what[1]); k++) (f.ex.web_encoder(what[0], Math.sign(what[1])), f.run(40))
    }
    f.run(150)
    await f.shot(`${dir}/${String(n++).padStart(2, '0')}-${steps.join('_').replace(/[^\w-]/g, '.')}.ppm`)
  }
  f.peak = 0
  f.tap(8)
  f.tap(12)
  f.run(4000)
  await f.shot(`${dir}/${n}-playing.ppm`)
  console.log(`playing: peak ${f.peak.toFixed(2)}`)
}
process.exit(bad ? 1 : 0)
