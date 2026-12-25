// SPDX-License-Identifier: GPL-3.0-only
// A bank (bank/fsbank.h) taken apart, so what's in it can be renamed, moved, removed, joined with another's and put
// together again, its samples as they are; and out of it again as the files it was made from: SFZ instruments with their
// samples, DX7 SysEx.
//
//   lib = { insts: [{ name, kit, sw, swLo, swHi, regions: [{ lokey, hikey, lovel, hivel, sample, gen, label, ops: [[id, src, val]] }] }],
//           voices: [128 bytes as a DX7 bank has them] }
//   sample: { data, keys, len, rate (Q8), loop0, loop1, fmt, idx0, pred0, loopIdx, loopPred, center }, the same object where
//   regions share one; null with a generator (gen: its number)
import { describe as describeKits, decode, wavFile, VOICES, GM, FIRST_KEY } from './fm1bank.js'

const [HEAD, INST, REGION, OP, SAMPLE, VOICE] = [24, 20, 12, 4, 32, 128]
const NAME = 12
const GEN = 0xfff0
const PCM16 = 1
export const VOICES_MAX = 128

const ascii = (b) => String.fromCharCode(...b).replace(/\0.*$/, '')
const pad4 = (n) => (n + 3) & ~3
const dataBytes = (s) => pad4(s.data.length) + (s.keys ? s.keys.length : 0)

// ---------------------------------------------------------------- apart, and together
export const empty = () => ({ insts: [], voices: [] })

// a bank's bytes (ours, or fomajam's kits) as a lib, or null if they aren't one
export function open(b) {
  if (b.length >= 8 && ascii(b.subarray(0, 4)) === 'FJB1') return openKits(b)
  if (b.length < HEAD || ascii(b.subarray(0, 4)) !== 'FSB1') return null
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const size = d.getUint32(4, true)
  const [insts, regions, samples, voices, ops] = [d.getUint16(8, true), d.getUint16(10, true), d.getUint16(12, true), d.getUint16(14, true), d.getUint32(16, true)]
  const reAt = HEAD + insts * INST
  const opAt = reAt + regions * REGION
  const smAt = opAt + ops * OP
  const voAt = smAt + samples * SAMPLE
  if (size > b.length || voAt + voices * VOICE > size) return null
  const smp = Array.from({ length: samples }, (_, i) => {
    const o = smAt + SAMPLE * i
    const s = { len: d.getUint32(o + 4, true), rate: d.getUint32(o + 8, true), loop0: d.getUint32(o + 12, true), loop1: d.getUint32(o + 16, true), fmt: b[o + 24], idx0: b[o + 25], pred0: d.getInt16(o + 26, true), loopIdx: b[o + 28], center: b[o + 29], loopPred: d.getInt16(o + 30, true) }
    const at = d.getUint32(o, true)
    const keys = d.getUint32(o + 20, true)
    s.data = b.slice(at, at + (s.fmt === PCM16 ? s.len * 2 : (s.len + 1) >> 1))
    s.keys = keys ? b.slice(keys, keys + (Math.floor(s.len / 1024) + 1) * 4) : null
    return s
  })
  const region = (i) => {
    const o = reAt + REGION * i
    const n = d.getUint16(o + 4, true)
    const first = d.getUint32(o + 8, true)
    const list = Array.from({ length: d.getUint16(o + 6, true) }, (_, k) => {
      const p = opAt + OP * (first + k)
      return [b[p], b[p + 1], d.getInt16(p + 2, true)]
    })
    return { lokey: b[o], hikey: b[o + 1], lovel: b[o + 2], hivel: b[o + 3], sample: n < GEN ? smp[n] || null : null, gen: n < GEN ? 0 : n - GEN, label: '', ops: list }
  }
  return {
    insts: Array.from({ length: insts }, (_, i) => {
      const o = HEAD + INST * i
      const first = d.getUint16(o + 12, true)
      return { name: ascii(b.subarray(o, o + NAME)), kit: b[o + 16], sw: b[o + 17], swLo: b[o + 18], swHi: b[o + 19], regions: Array.from({ length: d.getUint16(o + 14, true) }, (_, k) => region(first + k)) }
    }),
    voices: Array.from({ length: voices }, (_, i) => b.slice(voAt + VOICE * i, voAt + VOICE * (i + 1)))
  }
}

// fomajam's kits, as the firmware takes them (src/bank.c open_kits)
function openKits(b) {
  const kits = describeKits(b)
  if (!kits) return null
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const base = 8 + 12 * b[4]
  const insts = kits.map((k, i) => {
    const first = b[8 + 12 * i + 8]
    const regions = k.samples.map((s, n) => {
      const e = base + 20 * (first + n)
      const v = b[e + 19]
      const drum = k.drum && v < VOICES.length
      const len = d.getUint32(e + 12, true) & ~1
      const at = d.getUint32(e + 8, true)
      const key = drum ? GM[v] : Math.min(127, FIRST_KEY + n)
      const hat = drum && VOICES[v] === 'CH' ? [[ID.GROUP, SET, 1]] : drum && VOICES[v] === 'OH' ? [[ID.OFF_BY, SET, 1]] : []
      const ops = [[ID.LOOP, SET, 1], [ID.KEYTRACK, SET, 0], ...hat]
      const sample = { data: b.slice(at, at + len / 2), keys: null, len, rate: d.getUint16(e + 16, true) << 8, loop0: 0, loop1: 0, fmt: 0, idx0: b[e + 18], pred0: 0, loopIdx: 0, center: 60, loopPred: 0 }
      return { lokey: key, hikey: key, lovel: 0, hivel: 127, sample, gen: 0, label: s.name, ops }
    })
    return { name: cleanName(k.name), kit: 1, sw: 0xff, swLo: 1, swHi: 0, regions }
  })
  return { insts, voices: [] }
}

const samplesOf = (insts) => [...new Set(insts.flatMap((i) => i.regions.map((r) => r.sample)).filter(Boolean))]

// how many bytes it makes as a bank
export function size(lib) {
  let n = HEAD + lib.voices.length * VOICE + lib.insts.length * INST
  for (const i of lib.insts) for (const r of i.regions) n += REGION + OP * r.ops.length
  for (const s of samplesOf(lib.insts)) n += SAMPLE + dataBytes(s)
  return n
}
// and one instrument of it, alone
export const instSize = (inst) => size({ insts: [inst], voices: [] }) - HEAD

export function build(lib) {
  const b = new Uint8Array(size(lib))
  const d = new DataView(b.buffer)
  const samples = samplesOf(lib.insts)
  const number = new Map(samples.map((s, i) => [s, i]))
  const regions = lib.insts.flatMap((i) => i.regions)
  const ops = regions.reduce((n, r) => n + r.ops.length, 0)
  b.set([0x46, 0x53, 0x42, 0x31])
  d.setUint32(4, b.length, true)
  ;[lib.insts.length, regions.length, samples.length, lib.voices.length].forEach((v, i) => d.setUint16(8 + 2 * i, v, true))
  d.setUint32(16, ops, true)
  let o = HEAD
  let first = 0
  for (const i of lib.insts) {
    ;[...i.name].slice(0, NAME - 1).forEach((c, k) => (b[o + k] = c.charCodeAt(0)))
    d.setUint16(o + 12, first, true)
    d.setUint16(o + 14, i.regions.length, true)
    b.set([i.kit, i.sw, i.swLo, i.swHi], o + 16)
    first += i.regions.length
    o += INST
  }
  first = 0
  for (const r of regions) {
    b.set([r.lokey, r.hikey, r.lovel, r.hivel], o)
    d.setUint16(o + 4, r.sample ? number.get(r.sample) : GEN + r.gen, true)
    d.setUint16(o + 6, r.ops.length, true)
    d.setUint32(o + 8, first, true)
    first += r.ops.length
    o += REGION
  }
  for (const [id, src, val] of regions.flatMap((r) => r.ops)) {
    b.set([id, src], o)
    d.setInt16(o + 2, val, true)
    o += OP
  }
  let at = o + samples.length * SAMPLE + lib.voices.length * VOICE
  for (const s of samples) {
    b.set(s.data, at)
    const keys = s.keys ? at + pad4(s.data.length) : 0
    if (keys) b.set(s.keys, keys)
    ;[at, s.len, s.rate, s.loop0, s.loop1, keys].forEach((v, i) => d.setUint32(o + 4 * i, v, true))
    b.set([s.fmt, s.idx0], o + 24)
    d.setInt16(o + 26, s.pred0, true)
    b.set([s.loopIdx, s.center], o + 28)
    d.setInt16(o + 30, s.loopPred, true)
    at += dataBytes(s)
    o += SAMPLE
  }
  for (const v of lib.voices) {
    b.set(v, o)
    o += VOICE
  }
  return b
}

// a name as the screen has it (A-Z 0-9 and space, 11 of them), and not one of others: songs find their instrument by it
export function cleanName(name, others = []) {
  const s =
    name
      .toUpperCase()
      .replace(/[^A-Z0-9]+/g, ' ')
      .trim()
      .slice(0, NAME - 1)
      .trim() || 'SOUND'
  let out = s
  for (let n = 2; others.includes(out); n++) out = `${s.slice(0, NAME - 2 - String(n).length).trim()} ${n}`
  return out
}

// ---------------------------------------------------------------- an instrument as SFZ
const SET = 255
const ID = { LOOP: 21, KEYTRACK: 1, GROUP: 83, OFF_BY: 84 }
const HZ0 = 8.17579891564 // MIDI note 0
const num = (v, digits = 4) => String(Number(v.toFixed(digits)))
const seconds = (v) => (v <= 16383 ? v : 16383 + (v - 16383) * 10) / 1000

// opcode names by id, and how their values are kept (OPS in bank/fsbank.c): [name, unit]
const OPS = []
const ops = (id, ...list) => list.forEach((o, i) => (OPS[id + i] = o))
const eg = (n, depth) => ['start %', 'delay s', 'attack s', 'hold s', 'decay s', 'sustain %', 'release s', depth].map((w) => `${n}_${w}`)
const lfo = (n, unit) => ['delay s', 'fade s', 'freq c', `depth ${unit}`].map((w) => `${n}_${w}`)
ops(0, 'pitch_keycenter 1', 'pitch_keytrack 1', 'tune 1', 'pitch_veltrack 1', 'pitch_random 1', 'bend_up 1', 'bend_down 1')
ops(7, 'volume c', 'amplitude %', 'pan %', 'width %', 'position %', 'amp_keytrack c', 'amp_keycenter 1', 'amp_veltrack %', 'amp_random c', 'rt_decay c', 'effect1 %', 'effect2 %')
ops(19, 'offset o', 'offset_random o', null, 'count 1', 'delay s', 'delay_random s', 'sync_beats c', 'sync_offset c')
ops(27, null, 'cutoff h', 'resonance %', 'fil_keytrack 1', 'fil_keycenter 1', 'fil_veltrack 1', 'fil_random 1', null, 'cutoff2 h', 'resonance2 %')
ops(37, ...eg('ampeg', 'depth 1'), ...eg('fileg', 'depth 1'), ...eg('pitcheg', 'depth 1'))
ops(61, ...lfo('amplfo', 'c'), ...lfo('fillfo', '1'), ...lfo('pitchlfo', '1'))
ops(73, ...[1, 2, 3].flatMap((n) => [`eq${n}_freq e`, `eq${n}_bw c`, `eq${n}_gain c`]))
ops(86, 'off_time s', 'polyphony 1', 'note_polyphony 1')
ops(100, ...['key', 'vel'].flatMap((k) => ['in_lo', 'in_hi', 'out_lo', 'out_hi'].map((w) => `xf${w}${k} 1`)))
ops(128, null, 'seq_length 1', 'seq_position 1', 'lorand q', 'hirand q', null, null, 'lobend b', 'hibend b', 'lochanaft 1', 'hichanaft 1', null, null, 'lobpm %', 'hibpm %', 'sw_last 1', 'sw_down 1', 'sw_up 1', 'sw_previous 1')
const FILTERS = ['none', 'lpf_1p', 'hpf_1p', 'lpf_2p', 'hpf_2p', 'bpf_2p', 'brf_2p', 'lpf_4p', 'hpf_4p', 'lpf_6p', 'hpf_6p', 'pkf_2p', 'bpf_1p', 'brf_1p', 'apf_1p', 'lsh', 'hsh']
const WORDS = {
  21: ['loop_mode', ['no_loop', 'one_shot', 'loop_continuous', 'loop_sustain']],
  27: ['fil_type', FILTERS],
  34: ['fil2_type', FILTERS],
  85: ['off_mode', ['fast', 'normal', 'time']],
  89: ['sustain_sw', ['off', 'on']],
  128: ['trigger', ['attack', 'release', 'first', 'legato', 'release_key']],
  147: ['sw_vel', ['current', 'previous']]
}
const OF_CC = { 108: 'xfin_locc', 109: 'xfin_hicc', 110: 'xfout_locc', 111: 'xfout_hicc', 133: 'locc', 134: 'hicc', 148: 'on_locc', 149: 'on_hicc' }
const [XF_CURVE, VELCURVE, SET_CC, TUNE] = [112, 113, 150, 2]
const GENERATORS = ['*silence', '*sine', '*saw', '*square', '*triangle', '*noise']

function opText([id, src, val], r) {
  if (OF_CC[id]) return [`${OF_CC[id]}${src}=${val}`]
  if (WORDS[id]) return WORDS[id][1][val] ? [`${WORDS[id][0]}=${WORDS[id][1][val]}`] : []
  if (id === ID.GROUP) return [`group=${val}`]
  if (id === ID.OFF_BY) return [`off_by=${val}`]
  if (id === XF_CURVE) return ['key', 'vel', 'cc'].map((w, i) => `xf_${w}curve=${val & (1 << i) ? 'gain' : 'power'}`)
  if (id === VELCURVE) return [`amp_velcurve_${src}=${num(val / 32767, 6)}`]
  if (!OPS[id]) return []
  const [name, unit] = OPS[id].split(' ')
  const mod = src !== SET
  if (id === TUNE && !mod && Math.abs(val) >= 100) {
    const semi = Math.trunc(val / 100)
    return [`transpose=${semi}`, `tune=${val - 100 * semi}`]
  }
  const hz = (cents) => Number(num(HZ0 * 2 ** (cents / 1200), 5))
  let v = val
  if (unit === '%') v = val / 10
  else if (unit === 'c') v = val / 100
  else if (unit === 's') v = mod ? val / 1000 : seconds(val)
  else if (unit === 'o' || unit === 'b') v = val * 4
  else if (unit === 'q') v = val / 32767
  else if (unit === 'h' && !mod) v = hz(val)
  else if (unit === 'e') {
    // (a controller moves an EQ's frequency in Hz, from where the region has it)
    const own = r.ops.find((o) => o[0] === id && o[1] === SET)
    const base = own ? hz(own[2]) : [50, 500, 5000][(id - 73) / 3]
    v = mod ? base * 2 ** (val / 1200) - base : hz(val)
  }
  return [`${name}${mod ? `_oncc${src}` : ''}=${num(v, 6)}`]
}

const NOTES = ['c', 'cs', 'd', 'ds', 'e', 'f', 'fs', 'g', 'gs', 'a', 'as', 'b']
export const noteName = (n) => `${NOTES[n % 12]}${Math.floor(n / 12) - 1}`
export const centerOf = (r) => (r.ops.find((o) => o[0] === 0 && o[1] === SET) || [0, 0, 60])[2]

// a sample as 16 bits, and as a .wav with its loop and root key in it
export const pcm = (s) => (s.fmt === PCM16 ? Int16Array.from({ length: s.len }, (_, i) => new DataView(s.data.buffer, s.data.byteOffset).getInt16(2 * i, true)) : decode(s.data, s.len, s.idx0, s.pred0))
export const sampleWav = (s) => wavFile(pcm(s), Math.round(s.rate / 256), { root: s.center, loop0: s.loop0, loop1: s.loop1 })

// what is said of all the regions once, at the top: [[path, bytes]], the .sfz and samples/*.wav, in a folder of its name
export function sfzFiles(inst) {
  const dir = inst.name
  const files = []
  const names = new Map()
  const lines = []
  const control = []
  for (const r of inst.regions) {
    const setCc = r.ops.filter((o) => o[0] === SET_CC)
    for (const [, cc, val] of setCc) control.push(`set_cc${cc}=${val}`)
    // (what holds the controllers' starts, and what the converter left empty, plays nothing)
    if (setCc.length || (r.lokey > r.hikey && !r.ops.length)) continue
    if (r.sample && !names.has(r.sample)) {
      const what = (r.label || noteName(r.lokey > r.hikey ? 60 : inst.kit ? r.lokey : centerOf(r))).toLowerCase().replace(/[^a-z0-9]+/g, '-')
      const name = `${String(names.size + 1).padStart(3, '0')}-${what}.wav`
      names.set(r.sample, name)
      files.push([`${dir}/samples/${name}`, sampleWav(r.sample)])
    }
    const keys = r.lokey > r.hikey ? ['lokey=-1', 'hikey=-1'] : [`lokey=${r.lokey}`, `hikey=${r.hikey}`]
    const vel = [r.lovel !== 1 && `lovel=${r.lovel}`, r.hivel !== 127 && `hivel=${r.hivel}`].filter(Boolean)
    lines.push({ sample: `sample=${r.sample ? `samples/${names.get(r.sample)}` : GENERATORS[r.gen] || GENERATORS[0]}`, own: [...keys, ...vel, ...r.ops.flatMap((o) => opText(o, r))] })
  }
  const all = lines.length > 1 ? lines[0].own.filter((t) => lines.every((l) => l.own.includes(t))) : []
  const global = [...all, ...(inst.sw < 128 ? [`sw_default=${inst.sw}`] : []), ...(inst.swLo <= inst.swHi ? [`sw_lokey=${inst.swLo}`, `sw_hikey=${inst.swHi}`] : [])]
  const text = [`// ${inst.name}`, ...(inst.kit ? ['// fomaseq: kit'] : []), ...(control.length ? ['<control>', ...control] : []), ...(global.length ? ['<global>', ...global] : []), ...lines.flatMap((l) => ['', `<region> ${l.sample}`, l.own.filter((t) => !all.includes(t)).join(' ')])].join('\n')
  return [[`${dir}/${inst.name}.sfz`, new TextEncoder().encode(text + '\n')], ...files]
}

// ---------------------------------------------------------------- a .zip (stored: samples hardly get smaller)
const CRC = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1
  return n
})
const crc32 = (b) => {
  let c = ~0
  for (let i = 0; i < b.length; i++) c = CRC[(c ^ b[i]) & 255] ^ (c >>> 8)
  return ~c >>> 0
}
export function zip(files) {
  const now = new Date()
  const time = (now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1)
  const date = ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate()
  const list = files.map(([path, data]) => ({ name: new TextEncoder().encode(path), data, crc: crc32(data) }))
  const out = new Uint8Array(list.reduce((n, f) => n + 76 + 2 * f.name.length + f.data.length, 22))
  const d = new DataView(out.buffer)
  let o = 0
  // what the header in front of a file and the one in the list at the end have in common
  const common = (at, f) => {
    ;[20, 0x800, 0, time, date].forEach((v, i) => d.setUint16(at + 2 * i, v, true))
    ;[f.crc, f.data.length, f.data.length].forEach((v, i) => d.setUint32(at + 10 + 4 * i, v, true))
    d.setUint16(at + 22, f.name.length, true)
  }
  for (const f of list) {
    f.at = o
    d.setUint32(o, 0x04034b50, true)
    common(o + 4, f)
    out.set(f.name, o + 30)
    out.set(f.data, o + 30 + f.name.length)
    o += 30 + f.name.length + f.data.length
  }
  const start = o
  for (const f of list) {
    d.setUint32(o, 0x02014b50, true)
    d.setUint16(o + 4, 20, true)
    common(o + 6, f)
    d.setUint32(o + 42, f.at, true)
    out.set(f.name, o + 46)
    o += 46 + f.name.length
  }
  d.setUint32(o, 0x06054b50, true)
  d.setUint16(o + 8, list.length, true)
  d.setUint16(o + 10, list.length, true)
  d.setUint32(o + 12, o - start, true)
  d.setUint32(o + 16, start, true)
  return out
}

// ---------------------------------------------------------------- DX7 voices
// 155 bytes, as a single voice's SysEx has them, to the 128 a bank has, and back
export function packVoice(v) {
  const m = new Uint8Array(VOICE)
  for (let o = 0; o < 6; o++) {
    const p = v.subarray(21 * o)
    m.set(p.subarray(0, 11), 17 * o)
    m.set([p[11] | (p[12] << 2), p[13] | (p[20] << 3), p[14] | (p[15] << 2), p[16], p[17] | (p[18] << 1), p[19]], 17 * o + 11)
  }
  m.set(v.subarray(126, 135), 102)
  m[111] = v[135] | (v[136] << 3)
  m.set(v.subarray(137, 141), 112)
  m[116] = v[141] | (v[142] << 1) | (v[143] << 4)
  m.set(v.subarray(144, 155), 117)
  return m.map((x) => x & 127)
}
export function unpackVoice(m) {
  const v = new Uint8Array(155)
  for (let o = 0; o < 6; o++) {
    const p = m.subarray(17 * o)
    v.set(p.subarray(0, 11), 21 * o)
    v.set([p[11] & 3, (p[11] >> 2) & 3, p[12] & 7, p[13] & 3, (p[13] >> 2) & 7, p[14], p[15] & 1, (p[15] >> 1) & 31, p[16], (p[12] >> 3) & 15], 21 * o + 11)
  }
  v.set(m.subarray(102, 111), 126)
  v.set([m[111] & 7, (m[111] >> 3) & 1], 135)
  v.set(m.subarray(112, 116), 137)
  v.set([m[116] & 1, (m[116] >> 1) & 7, (m[116] >> 4) & 7], 141)
  v.set(m.subarray(117, 128), 144)
  return v
}
export const voiceName = (v) => String.fromCharCode(...v.subarray(118, 128).map((c) => (c < 32 || c > 126 ? 32 : c))).trimEnd()
export function renameVoice(v, name) {
  const out = v.slice()
  const s = name.replace(/[^ -~]/g, ' ').padEnd(10)
  for (let i = 0; i < 10; i++) out[118 + i] = s.charCodeAt(i)
  return out
}
export const INIT_VOICE = (() => {
  const v = new Uint8Array(155)
  for (let o = 0; o < 6; o++) {
    v.set([99, 99, 99, 99, 99, 99, 99, 0, 39], 21 * o)
    v.set([o === 5 ? 99 : 0, 0, 1, 0, 7], 21 * o + 16)
  }
  v.set([99, 99, 99, 99, 50, 50, 50, 50, 0, 0, 1, 35, 0, 0, 0, 1, 0, 3, 24], 126)
  return renameVoice(packVoice(v), 'INIT VOICE')
})()
export const isInit = (v) => v.every((x, i) => x === INIT_VOICE[i])

const sum = (b) => -b.reduce((n, x) => n + x, 0) & 127
export const syxVoice = (v) => {
  const d = unpackVoice(v)
  return Uint8Array.from([0xf0, 0x43, 0, 0, 1, 0x1b, ...d, sum(d), 0xf7])
}
export const fill32 = (voices) => Array.from({ length: 32 }, (_, i) => voices[i] || INIT_VOICE)
// banks of 32, the last one filled up: one after the other in one file, as DX7 programs read them
export function syxBanks(voices) {
  const out = []
  for (let i = 0; i < voices.length; i += 32) {
    const d = fill32(voices.slice(i, i + 32)).flatMap((v) => [...v])
    out.push(0xf0, 0x43, 0, 9, 0x20, 0, ...d, sum(d), 0xf7)
  }
  return Uint8Array.from(out)
}
