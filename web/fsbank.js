// SPDX-License-Identifier: GPL-3.0-only
// What the FM-1's store takes, made from files: SFZ instruments with their samples, folders of samples, DX7 .syx banks.
// The work is done by bank/fsbank.c (fsbank.wasm); here files are found, read and decoded.
import { describe as describeKits, VOICES } from './fm1bank.js'

export const STORE_MAX = 264 * 1024 // (an SMK-37 says less: fm1share.js info().max)
const AUDIO = /\.(wav|flac|ogg|oga|mp3|m4a|opus)$/i
const GM = [36, 35, 38, 40, 37, 39, 41, 45, 48, 42, 46, 49, 51, 56, 68, 54, 64, 61, 60, 65, 69, 75] // of VOICES
const FIRST_KEY = 41 // one sample a key: from the FM-1's first (an octave down)

const baseName = (p) => p.replace(/^.*\//, '')
const dirName = (p) => p.slice(0, p.length - baseName(p).length)
const natural = (a, b) => a.localeCompare(b, undefined, { numeric: true })

// ---------------------------------------------------------------- files: a Map of path -> Blob
// a .zip's files (stored or deflated), as [path, Blob]
export async function unzip(blob) {
  const b = new Uint8Array(await blob.arrayBuffer())
  const d = new DataView(b.buffer)
  let e = b.length - 22
  while (e >= 0 && d.getUint32(e, true) !== 0x06054b50) e--
  if (e < 0) throw new Error('not a .zip')
  const out = []
  for (let i = d.getUint16(e + 10, true), at = d.getUint32(e + 16, true); i > 0 && d.getUint32(at, true) === 0x02014b50; i--) {
    const [method, size, n, x, c, from] = [d.getUint16(at + 10, true), d.getUint32(at + 20, true), d.getUint16(at + 28, true), d.getUint16(at + 30, true), d.getUint16(at + 32, true), d.getUint32(at + 42, true)]
    const name = new TextDecoder().decode(b.subarray(at + 46, at + 46 + n))
    const start = from + 30 + d.getUint16(from + 26, true) + d.getUint16(from + 28, true)
    const data = b.subarray(start, start + size)
    if (!name.endsWith('/')) {
      if (method === 0) out.push([name, new Blob([data])])
      else if (method === 8) out.push([name, await new Response(new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'))).blob()])
      else throw new Error(`${name}: a kind of .zip it can't read`)
    }
    at += 46 + n + x + c
  }
  return out
}

// what can be made from them: [{ kind: 'sfz' | 'folder' | 'syx' | 'bank', name, path }]
export function find(files) {
  const paths = [...files.keys()].filter((p) => !/(^|\/)(\.|__MACOSX)/.test(p)).sort(natural)
  const sfz = paths.filter((p) => /\.sfz$/i.test(p))
  const out = sfz.map((path) => ({ kind: 'sfz', name: baseName(path).replace(/\.sfz$/i, ''), path }))
  const near = (dir) => sfz.some((p) => dir.startsWith(dirName(p)) || dirName(p).startsWith(dir))
  for (const dir of new Set(paths.filter((p) => AUDIO.test(p)).map(dirName))) if (!near(dir)) out.push({ kind: 'folder', name: baseName(dir.slice(0, -1)) || 'SAMPLES', path: dir })
  for (const path of paths) {
    if (/\.syx$/i.test(path)) out.push({ kind: 'syx', name: baseName(path), path })
    if (/\.bin$/i.test(path)) out.push({ kind: 'bank', name: baseName(path), path })
  }
  return out
}

// the instrument a folder of samples is, as SFZ: files named after drum voices (bd.wav, sd.wav ...) a drum kit on the
// General MIDI notes, files with notes in their names (piano-C4.wav) spread over the keys, others one to a key
export function folderSfz(names) {
  names = names.filter((n) => AUDIO.test(n)).sort(natural)
  const stem = (n) => n.replace(/\.[^.]*$/, '')
  if (names.every((n) => VOICES.includes(stem(n).toUpperCase()))) {
    const region = (n) => {
      const v = stem(n).toUpperCase()
      return `<region> sample=${n}\nkey=${GM[VOICES.indexOf(v)]}${v === 'CH' ? ' group=1' : v === 'OH' ? ' group=2 off_by=1' : ''}\n`
    }
    return { kit: 1, text: '<global> loop_mode=one_shot\n' + names.map(region).join('') }
  }
  const SEMI = { c: 0, d: 2, e: 4, f: 5, g: 7, a: 9, b: 11 }
  const notes = names.map((n) => {
    const m = stem(n).match(/(?:^|[^a-z])([a-g])([#sb]?)(-?\d)(?![0-9])(?:$|[^a-z])/i)
    return m ? SEMI[m[1].toLowerCase()] + (m[2] ? (/b/i.test(m[2]) ? -1 : 1) : 0) + 12 * (Number(m[3]) + 1) : -1
  })
  if (names.length > 1 && !notes.includes(-1) && new Set(notes).size === names.length) {
    const z = names.map((n, i) => ({ n, at: notes[i] })).sort((a, b) => a.at - b.at)
    return { kit: 0, text: z.map((s, i) => `<region> sample=${s.n}\npitch_keycenter=${s.at} lokey=${i ? ((z[i - 1].at + s.at) >> 1) + 1 : 0} hikey=${i + 1 < z.length ? (s.at + z[i + 1].at) >> 1 : 127}\n`).join('') }
  }
  if (names.length === 1) return { kit: 0, text: `<region> sample=${names[0]}\npitch_keycenter=sample\n` }
  return {
    kit: 1,
    text:
      '<global> loop_mode=one_shot\n' +
      names
        .slice(0, 128 - FIRST_KEY)
        .map((n, i) => `<region> sample=${n}\nkey=${FIRST_KEY + i}\n`)
        .join('')
  }
}

// ---------------------------------------------------------------- sound files
// a .wav: { rate, channels, frames, loop0, loop1, root, pcm() } (its loop and root key from its smpl chunk)
export function wav(b) {
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const tag = (o) => String.fromCharCode(b[o], b[o + 1], b[o + 2], b[o + 3])
  if (b.length < 44 || tag(0) !== 'RIFF' || tag(8) !== 'WAVE') return null
  const w = { rate: 0, channels: 1, frames: 0, loop0: 0, loop1: 0, root: -1 }
  let kind = 0
  let size = 0
  let step = 0
  let data = 0
  let all = 1
  for (let o = 12; o + 8 <= b.length;) {
    const at = o + 8
    const n = Math.min(d.getUint32(o + 4, true), b.length - at)
    if (tag(o) === 'fmt ') {
      kind = d.getUint16(at, true)
      if (kind === 0xfffe && n >= 26) kind = d.getUint16(at + 24, true)
      all = d.getUint16(at + 2, true)
      w.rate = d.getUint32(at + 4, true)
      size = d.getUint16(at + 14, true) / 8
      step = all * size
    } else if (tag(o) === 'data') {
      data = at
      w.frames = step ? Math.floor(n / step) : 0
    } else if (tag(o) === 'smpl' && n >= 36) {
      w.root = d.getUint32(at + 12, true) & 127
      if (d.getUint32(at + 28, true) && n >= 60) {
        w.loop0 = d.getUint32(at + 44, true)
        w.loop1 = d.getUint32(at + 48, true) + 1
      }
    }
    o = at + n + (n & 1)
  }
  if (!w.frames || !(kind === 1 || kind === 3) || ![1, 2, 3, 4, 8].includes(size)) return null
  w.channels = Math.min(all, 2)
  w.pcm = () => {
    const out = new Float32Array(w.frames * w.channels)
    for (let i = 0; i < w.frames; i++) {
      for (let c = 0; c < w.channels; c++) {
        const p = data + i * step + c * size
        out[i * w.channels + c] = kind === 3 ? (size === 8 ? d.getFloat64(p, true) : d.getFloat32(p, true)) : size === 1 ? (b[p] - 128) / 128 : size === 2 ? d.getInt16(p, true) / 32768 : size === 3 ? ((d.getInt16(p + 1, true) << 8) | b[p]) / 8388608 : d.getInt32(p, true) / 2147483648
      }
    }
    return out
  }
  return w
}

// the others, by the browser: at their own rate, so that loop points in the SFZ still fit
async function decoded(b) {
  const tag = String.fromCharCode(...b.subarray(0, 4))
  let rate = 44100
  if (tag === 'fLaC') rate = (b[18] << 12) | (b[19] << 4) | (b[20] >> 4)
  else if (tag === 'OggS' && b[29] === 0x76)
    rate = b[40] | (b[41] << 8) | (b[42] << 16) // (01 "vorbis" ...)
  else if (tag === 'OggS') rate = 48000
  if (typeof OfflineAudioContext === 'undefined') return null
  const a = await new OfflineAudioContext(1, 1, rate).decodeAudioData(b.slice().buffer)
  const channels = Math.min(2, a.numberOfChannels)
  return {
    rate: a.sampleRate,
    channels,
    frames: a.length,
    loop0: 0,
    loop1: 0,
    root: -1,
    pcm: () => {
      const out = new Float32Array(a.length * channels)
      for (let c = 0; c < channels; c++) a.getChannelData(c).forEach((v, i) => (out[i * channels + c] = v))
      return out
    }
  }
}

// ---------------------------------------------------------------- the converter
let compiled = null
async function converter(wasm) {
  if (!compiled) compiled = await WebAssembly.compile(wasm || (await (await fetch('fsbank.wasm')).arrayBuffer()))
  const ex = (await WebAssembly.instantiate(compiled, {})).exports
  if (!ex.start()) throw new Error('not enough memory')
  const put = (bytes) => {
    const at = ex.io(bytes.byteLength)
    if (!at) throw new Error('not enough memory')
    new Uint8Array(ex.memory.buffer, at, bytes.byteLength).set(new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength))
  }
  const str = (p) => {
    const m = new Uint8Array(ex.memory.buffer)
    let e = p
    while (m[e]) e++
    return new TextDecoder().decode(m.subarray(p, e))
  }
  return { ex, put, str }
}

// "a/b/../c", whatever case its files have, from Map files
function resolver(files) {
  const lower = new Map([...files.keys()].map((p) => [p.toLowerCase(), p]))
  return (path) => {
    const parts = []
    for (const p of path.replace(/\\/g, '/').split('/')) {
      if (p === '..') parts.pop()
      else if (p !== '.' && p) parts.push(p)
    }
    return lower.get(parts.join('/').toLowerCase())
  }
}

// chosen: some of find()'s. -> { bank, rate, cuts, log }
export async function make(files, chosen, { capacity = STORE_MAX, rate = 32000, stereo = false, wasm = null, onProgress = () => {} } = {}) {
  const at = resolver(files)
  const { ex, put, str } = await converter(wasm)
  const enc = new TextEncoder()
  const notes = []
  const bytes = async (path) => new Uint8Array(await files.get(path).arrayBuffer())
  const text = async (path, main, deep = 0) => {
    // its #includes: from where the instrument is, or else from where the file is
    let out = ''
    for (const line of new TextDecoder().decode(await bytes(path)).split(/\r?\n|\r/)) {
      const m = line.match(/^\s*#include\s+"([^"]+)"/)
      const inc = m && deep < 8 && (at(dirName(main) + m[1]) || at(dirName(path) + m[1]))
      if (m && !inc) notes.push(`missing: ${m[1]}`)
      out += m ? (inc ? await text(inc, main, deep + 1) : '') : line + '\n'
    }
    return out
  }
  for (const c of chosen) {
    if (c.kind === 'syx') {
      const b = await bytes(c.path)
      put(b)
      if (!ex.syx(b.length)) notes.push(`${c.name}: no DX7 voices in it`)
      continue
    }
    const made = c.kind === 'sfz' ? { kit: 0, text: await text(c.path, c.path) } : folderSfz([...files.keys()].filter((p) => dirName(p) === c.path).map(baseName))
    const [n, d, t] = [c.name, dirName(c.path), made.text].map((s) => enc.encode(s))
    const all = new Uint8Array(n.length + d.length + t.length + 3)
    all.set(n)
    all.set(d, n.length + 1)
    all.set(t, n.length + d.length + 2)
    put(all)
    if (ex.sfz(n.length, d.length, t.length, made.kit) < 0) throw new Error(`${c.name}: too much for one bank`)
  }
  // each file twice: what it is, then (when it's known how they fit) its sound. One at a time: libraries are big
  const count = ex.samples()
  let last = null
  const sound = async (i) => {
    const path = str(ex.path(i))
    if (last && last.path === path) return last.s
    const file = at(path)
    let s = null
    if (file) {
      const b = await bytes(file)
      try {
        s = wav(b) || (await decoded(b))
      } catch {}
      if (!s) notes.push(`can't read: ${path}`)
    }
    last = { path, s }
    return s
  }
  for (let i = 0; i < count; i++) {
    const s = await sound(i)
    if (s) ex.info(i, s.rate, s.channels, s.frames, s.loop0, s.loop1, s.root)
    onProgress(i, count * 2)
  }
  const got = ex.plan(capacity, rate, stereo ? 1 : 0)
  if (!got) throw new Error(`it does not fit: ${str(ex.log()).trim() || 'choose fewer instruments'}`)
  const total = ex.samples()
  for (let i = 0; i < total; i++) {
    const s = await sound(i)
    if (s) {
      put(s.pcm())
      ex.pcm(i)
    }
    onProgress(total + i, total * 2)
  }
  const p = ex.finish()
  if (!p) throw new Error(`no bank made: ${str(ex.log()).trim()}`)
  const log = [...new Set([...notes, ...str(ex.log()).split('\n').filter(Boolean)])]
  return { bank: new Uint8Array(ex.memory.buffer, p, ex.size()).slice(), rate: got, cuts: ex.cuts(), log }
}

// what's in a bank, ours or fomajam's: { insts: [{ name, kit, regions }], samples, voices: [name] }, or null
export function describe(b) {
  const kits = describeKits(b)
  if (kits) return { insts: kits.map((k) => ({ name: k.name, kit: true, regions: k.samples.length })), samples: kits.reduce((n, k) => n + k.samples.length, 0), voices: [] }
  if (b.length < 24 || String.fromCharCode(...b.subarray(0, 4)) !== 'FSB1') return null
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const name = (o, n) => String.fromCharCode(...b.subarray(o, o + n)).replace(/\0.*$/, '')
  const [insts, regions, samples, voices, ops] = [d.getUint16(8, true), d.getUint16(10, true), d.getUint16(12, true), d.getUint16(14, true), d.getUint32(16, true)]
  const v = 24 + insts * 20 + regions * 12 + ops * 4 + samples * 32
  return {
    insts: Array.from({ length: insts }, (_, i) => ({ name: name(24 + 20 * i, 12), kit: !!b[24 + 20 * i + 16], regions: d.getUint16(24 + 20 * i + 14, true) })),
    samples,
    voices: Array.from({ length: voices }, (_, i) => name(v + 128 * i + 118, 10).trim())
  }
}
