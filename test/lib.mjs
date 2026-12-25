// The manager's side of a bank (web/fslib.js), without a page: taken apart and put together, out as SFZ in a .zip and in
// again, DX7 voices, and the song's part in it. After ./fm1 build. node test/lib.mjs
import { readFile } from 'node:fs/promises'
import { make, find, unzip, describe, wav } from '../web/fsbank.js'
import * as L from '../web/fslib.js'
import { wavFile } from '../web/fm1bank.js'
import { readBlock, writeBlock, SONG, SAMPLES } from '../web/fm1share.js'
import { cartridge, withCartridge, renameInsts, dx7Tracks } from '../web/fm1song.js'
import { boot } from './web.mjs'

const conv = await readFile(new URL('../build/web/fsbank.wasm', import.meta.url))
let [good, bad] = [0, 0]
const check = (ok, what) => {
  if (ok) good++
  else {
    bad++
    console.log(`FAIL ${what}`)
  }
}
const same = (a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)) === 0
const tone = (hz, n, rate = 22050, more) =>
  wavFile(
    Int16Array.from({ length: n }, (_, i) => 12000 * Math.sin((2 * Math.PI * hz * i) / rate)),
    rate,
    more
  )
const bankOf = async (files) => {
  const m = new Map(files.map(([p, b]) => [p, new Blob([b])]))
  return make(m, find(m), { wasm: conv })
}

// every opcode the converter knows, by what bank/fsbank.c calls them
const c = await readFile(new URL('../bank/fsbank.c', import.meta.url), 'utf8')
const table = (name) => [...c.match(new RegExp(`\\} ${name}\\[\\] = \\{([\\s\\S]*?)\\};`))[1].matchAll(/\{"(\w+)", (?:"(\w+)")?/g)].map((m) => [m[1], m[2]])
const ALIAS = ['pitch', 'gain', 'fil_gain', 'fil2_gain', 'bendup', 'benddown', 'width', 'position', 'pitch_keycenter']
const plain = table('OPS').filter(([n]) => !ALIAS.includes(n))
const value = (n, i) => (/eq._freq|cutoff/.test(n) ? 300 + 37 * i : /keycenter/.test(n) ? 40 + (i % 40) : /polyphony|count/.test(n) ? 3 : /offset/.test(n) ? 40 : 1.5 + (i % 5) / 2)
const conds = table('CONDS').map(([n], i) => [n, /^sw/.test(n) ? 24 + (i % 4) : i + 1])
const regions = [
  plain.map(([n], i) => `${n}=${value(n, i)}`),
  plain.filter(([n]) => !/keycenter|polyphony|count/.test(n)).map(([n], i) => `${n}_oncc${[1, 74, 128, 129, 130, 131][i % 6]}=${/^eq._freq/.test(n) ? 120 : 2 + (i % 7)}`),
  conds.map(([n, v]) => `${n}=${v}`),
  ['locc7=3', 'hicc7=90', 'on_locc64=64', 'on_hicc64=127', 'lorand=0.25', 'hirand=0.5', 'lobend=-400', 'hibend=4000', 'group=5', 'off_by=-3', 'amp_velcurve_64=0.3', 'amp_velcurve_127=1', 'transpose=-3', 'tune=20'],
  ['xfin_lokey=30', 'xfin_hikey=40', 'xfout_lovel=70', 'xfout_hivel=90', 'xfin_locc1=5', 'xfin_hicc1=80', 'xfout_locc2=9', 'xfout_hicc2=99', 'xf_keycurve=gain', 'xf_cccurve=gain', 'ampeg_release=60', 'ampeg_vel2attack=0.5', 'lovel=20', 'hivel=99'],
  ...table('WORDS')
    .filter(([, w]) => !/_sv|peq/.test(w))
    .map(([n, w]) => [`${n}=${w}`, `fil2_type=${n === 'fil_type' ? w : 'lpf_2p'}`])
]
const sfz = '<control> set_cc1=64 set_cc74=100\n<global> sw_lokey=24 sw_hikey=27 sw_default=25\n' + regions.map((r, i) => `<region> sample=${i % 3 === 2 ? '*saw' : `s/${i % 2 ? 'loop' : 'long'}.wav`} lokey=${i} hikey=${i + 20} pitch_keycenter=${i % 2 ? 'sample' : 50}\n${r.join('\n')}\n`).join('') + '<region> sample=s/tiny.wav lokey=-1 hikey=-1 on_locc20=1 on_hicc20=127\n'
const first = await bankOf([
  ['all/all of it.sfz', sfz],
  ['all/s/long.wav', tone(220, 9000)],
  ['all/s/loop.wav', tone(440, 5000, 22050, { root: 69, loop0: 100, loop1: 4900 })],
  ['all/s/tiny.wav', tone(880, 700)],
  ['kit/bd.wav', tone(60, 3000)],
  ['kit/ch.wav', tone(5000, 800)],
  ['kit/oh.wav', tone(4000, 3000)]
])
check(!first.log.some((l) => /not played/.test(l)), `the converter knows all of these: ${first.log}`)
const lib = L.open(first.bank)
check(lib && lib.insts.map((i) => i.name).join() === 'ALL OF IT,KIT' && lib.insts[1].kit === 1, 'a bank opens')
check(L.size(lib) === first.bank.length, `${L.size(lib)} bytes of ${first.bank.length}`)
check(same(L.build(lib), first.bank), 'apart and together: the same bytes')
check(L.instSize(lib.insts[0]) + L.instSize(lib.insts[1]) + 24 === first.bank.length, "the instruments' sizes add up")

// out as a .zip, and in again
const out = lib.insts.flatMap((i) => L.sfzFiles(i))
const zipped = await unzip(new Blob([L.zip(out)]))
check(zipped.length === out.length && (await Promise.all(zipped.map(async ([p, b], i) => p === out[i][0] && same(await b.arrayBuffer(), out[i][1])))).every(Boolean), 'the .zip reads')
check(out[0][0] === 'ALL OF IT/ALL OF IT.sfz' && out.some(([p]) => p.startsWith('KIT/samples/')), `its files: ${out.map((f) => f[0])}`)
const again = await bankOf(await Promise.all(zipped.map(async ([p, b]) => [p, new Uint8Array(await b.arrayBuffer())])))
check(!again.log.length, `nothing left out: ${again.log}`)
const lib2 = L.open(again.bank)
const text = (r) => `${r.lokey}..${r.hikey} ${r.lovel}..${r.hivel} ${r.sample ? [r.sample.len, r.sample.rate, r.sample.loop0, r.sample.loop1, r.sample.center] : r.gen} ${[...r.ops].map((o) => o.join(':')).sort()}`
check(lib2.insts.length === 2 && lib2.insts.every((i, k) => i.name === lib.insts[k].name && i.kit === lib.insts[k].kit && i.sw === lib.insts[k].sw && i.swLo === lib.insts[k].swLo && i.swHi === lib.insts[k].swHi), 'the same instruments')
lib.insts.forEach((i, k) => {
  check(i.regions.length === lib2.insts[k].regions.length, `${i.name}: ${lib2.insts[k].regions.length} regions of ${i.regions.length}`)
  i.regions.forEach((r, n) => {
    const [a, b] = [text(r), lib2.insts[k].regions[n] ? text(lib2.insts[k].regions[n]) : '']
    check(a === b, `${i.name} region ${n}\n  was ${a}\n  is  ${b}`)
    if (!r.sample || !lib2.insts[k].regions[n]?.sample) return
    const [x, y] = [L.pcm(r.sample), L.pcm(lib2.insts[k].regions[n].sample)]
    const off = Math.sqrt(x.reduce((e, v, j) => e + (v - y[j]) ** 2, 0) / x.length)
    check(off < 300, `${i.name} region ${n}: its sample is ${off.toFixed(0)} off`)
  })
})
const w = wav(L.sampleWav(lib.insts[0].regions[1].sample))
check(w.root === 69 && w.loop0 === 100 && w.loop1 === 4900 && w.rate === 22050, `a looped .wav: ${JSON.stringify(w)}`)

// fewer, moved, renamed, joined
const some = { insts: [{ ...lib.insts[1], name: L.cleanName('kit', ['KIT']) }], voices: [L.INIT_VOICE] }
const small = L.build(some)
check(small.length < first.bank.length && describe(small).insts[0].name === 'KIT 2' && describe(small).samples === 3, 'one instrument alone: its samples only')
check(L.cleanName('a very long name indeed') === 'A VERY LONG' && L.cleanName('--') === 'SOUND' && L.cleanName('Abcdefghijkl', ['ABCDEFGHIJK']) === 'ABCDEFGHI 2', 'names')

// a kit cut out of one long file: each slice is kept alone, from its own start
const slices = 16
const long = Int16Array.from({ length: slices * 40000 }, (_, i) => (i % 40000 < 9000 ? 12000 * Math.sin((2 * Math.PI * (200 + 100 * Math.floor(i / 40000)) * i) / 44100) : 0))
const sliced = await bankOf([
  ['cut/cut.sfz', Array.from({ length: slices }, (_, i) => `<region> sample=long.wav key=${60 + i} offset=${i * 40000} end=${i * 40000 + 39999} loop_mode=one_shot\n`).join('')],
  ['cut/long.wav', wavFile(long, 44100)]
])
const cutLib = L.open(sliced.bank)
const cutRegions = cutLib.insts[0].regions
check(sliced.rate > 22050 && sliced.cuts === 0 && cutRegions.length === slices, `slices: ${sliced.rate} Hz, ${sliced.cuts} cut short`)
cutRegions.forEach((r, i) => {
  const x = L.pcm(r.sample)
  const n = Math.round(((9000 / 44100) * r.sample.rate) / 256)
  let turns = 0
  for (let k = 1; k < n; k++) if (x[k - 1] < 0 && x[k] >= 0) turns++
  const hz = turns / (9000 / 44100)
  check(Math.abs(hz - (200 + 100 * i)) < 12 && !r.ops.some((o) => o[0] === 19 && o[2]), `slice ${i + 1} is ${hz.toFixed(0)} Hz, from its start`)
})
// two regions of one sample: from the first of their offsets, the other further in; a loop stays where it was
const two = L.open(
  (
    await bankOf([
      ['two/two.sfz', '<region> sample=t.wav key=60 offset=4000\n<region> sample=t.wav key=61 offset=5000\n<region> sample=l.wav key=62 offset=3000\n<region> sample=t.wav key=63 offset=4000 offset_oncc1=-100 end=8000\n'],
      ['two/t.wav', tone(440, 9000)],
      ['two/l.wav', tone(440, 9000, 22050, { root: 69, loop0: 2000, loop1: 8000 })]
    ])
  ).bank
).insts[0].regions
const offs = two.map((r) => (r.ops.find((o) => o[0] === 19 && o[1] === 255) || [0, 0, 0])[2])
check(two[0].sample === two[1].sample && two[0].sample.len === 5000 && offs.join() === '0,250,250,1000', `offsets into one sample: ${two[0].sample.len}, ${offs}`)
check(two[2].sample.len === 6000 && two[2].sample.loop0 === 0 && two[2].sample.loop1 === 6000, `a loop before the offset: ${two[2].sample.len}, ${two[2].sample.loop0}`)
check(two[3].sample.len === 8001, 'what a controller takes back is kept')

// fomajam's kits
const kits = new Uint8Array(8 + 12 + 40 + 100)
kits.set(Buffer.from('FJB1'))
kits.set([1, 2], 4)
kits.set(Buffer.from('OLD'), 8)
kits.set([0, 2, 1], 16)
;[
  [60, 100, 0],
  [110, 100, 10]
].forEach(([at, len, v], i) => {
  const d = new DataView(kits.buffer, 20 + 20 * i)
  d.setUint32(8, at, true)
  d.setUint32(12, len, true)
  d.setUint16(16, 16000, true)
  kits[20 + 20 * i + 19] = v
})
const old = L.open(kits)
check(old && old.insts[0].name === 'OLD' && old.insts[0].regions.map((r) => r.lokey).join() === '36,46' && describe(L.build(old)).samples === 2, "fomajam's kits open")
check(L.open(new Uint8Array(100)) === null && L.open(first.bank.slice(0, 5000)) === null, 'what is no bank does not')

// DX7
const any = Array.from({ length: 40 }, (_, n) =>
  L.renameVoice(
    L.INIT_VOICE.map((v, i) => (i === 110 ? n % 32 : i % 17 === 14 ? (n * 7) % 100 : v)),
    `TEST ${n}`
  )
)
check(
  any.every((v) => same(L.packVoice(L.unpackVoice(v)), v)),
  'voices unpack and pack'
)
const banks = L.syxBanks(any)
check(banks.length === 2 * 4104 && L.syxVoice(any[0]).length === 163, 'their files have the right sizes')
const dx = L.open(
  (
    await bankOf([
      ['a.syx', banks],
      ['b.syx', L.syxVoice(any[7])]
    ])
  ).bank
)
check(dx.voices.length === 65 && any.every((v, i) => same(v, dx.voices[i])) && same(dx.voices[64], any[7]) && L.isInit(dx.voices[40]), 'and read back the same')
check(L.voiceName(dx.voices[39]) === 'TEST 39', 'with their names')

// on the firmware: the bank, the cartridge, a renamed instrument its track still finds
const fm1 = await boot()
await writeBlock(fm1, SAMPLES, L.build({ insts: lib.insts, voices: any }))
let song = await readBlock(fm1, SONG)
song[36] = 0 // track 1 a sampler
song.fill(0, 36 + 46, 36 + 58)
song.set(Buffer.from('KIT'), 36 + 46)
song = withCartridge(song, L.fill32(any))
await writeBlock(fm1, SONG, song)
const kept = await readBlock(fm1, SONG)
check(cartridge(kept).length === 32 && same(cartridge(kept)[5], any[5]), 'the firmware keeps the cartridge')
check(kept[36 + 1] === 1, 'and the track has the second instrument')
const lib3 = { insts: [{ ...lib.insts[1], name: 'DRUMS' }, lib.insts[0]], voices: [] }
await writeBlock(fm1, SAMPLES, L.build(lib3))
await writeBlock(fm1, SONG, withCartridge(renameInsts(kept, new Map([['KIT', 'DRUMS']])), []))
const moved = await readBlock(fm1, SONG)
check(moved[36 + 1] === 0 && Buffer.from(moved.slice(82, 87)).toString() === 'DRUMS', 'renamed and moved, the track follows')
check(!cartridge(moved).length, 'the cartridge is out')
check(
  dx7Tracks(kept).every((t) => /^[ -~]+$/.test(L.voiceName(L.packVoice(t.voice)))),
  "its DX7 tracks' voices"
)
await writeBlock(fm1, SAMPLES, L.build(L.empty()))
check(describe(await readBlock(fm1, SAMPLES)).insts.length === 0, 'an empty bank')

console.log(`lib: ${good} ok, ${bad} failed`)
process.exit(bad ? 1 : 0)
