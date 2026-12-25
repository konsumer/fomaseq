// SPDX-License-Identifier: GPL-3.0-only
// fomajam's sample bank ("FJB1", also what fm1buddy makes from a setup's kits/ folder), which fomaseq plays too: what is
// in one, and its samples back out of it as .wav files. (New banks are made by fsbank.js.)
//
//   "FJB1", kits (1 byte, up to 4), entries (1 byte), 0
//   kits x 12 bytes: name (8, A-Z 0-9, 0 after), first entry, entries (up to 27), 1 if a drum kit, 0
//   entries x 20 bytes: name (8), offset u32 (from the bank's start), len u32 (samples), rate u16 (Hz),
//     idx0 (the IMA step index it starts at), its voice in a drum kit (an index in VOICES)
//   the samples: IMA ADPCM, 4 bits each, the first in the low nibble

const MAX_KITS = 4
export const FIRST_KEY = 41 // one sample a key: from the FM-1's first (an octave down)
export const VOICES = ['BD', 'BD2', 'SD', 'SD2', 'RS', 'CP', 'LT', 'MT', 'HT', 'CH', 'OH', 'CY', 'RD', 'CB', 'CB2', 'TB', 'LC', 'MC', 'HC', 'TI', 'MA', 'CL']
export const GM = [36, 35, 38, 40, 37, 39, 41, 45, 48, 42, 46, 49, 51, 56, 68, 54, 64, 61, 60, 65, 69, 75] // their General MIDI notes

// prettier-ignore
const STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
  107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876,
  963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
  5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
  29794, 32767]
const INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]
const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v)

// a bank's kits: [{ name, drum, samples: [{ name, seconds }] }], or null if it isn't one
export function describe(b) {
  if (b.length < 8 || String.fromCharCode(...b.subarray(0, 4)) !== 'FJB1' || b[4] > MAX_KITS) return null
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const text = (o) => String.fromCharCode(...b.subarray(o, o + 8)).replace(/\0.*$/, '')
  const base = 8 + 12 * b[4]
  if (base + 20 * b[5] > b.length) return null
  const out = []
  for (let i = 0; i < b[4]; i++) {
    const o = 8 + 12 * i
    const samples = []
    for (let k = 0; k < b[o + 9]; k++) {
      const e = base + 20 * (b[o + 8] + k)
      samples.push({ name: b[o + 10] ? VOICES[b[e + 19]] : text(e), seconds: d.getUint32(e + 12, true) / d.getUint16(e + 16, true) })
    }
    out.push({ name: text(o), drum: !!b[o + 10], samples })
  }
  return out
}

// a sample's ADPCM back to 16-bit (as the firmware plays it)
export function decode(data, len, idx, pred = 0) {
  const out = new Int16Array(len)
  for (let n = 0; n < len; n++) {
    const code = (data[n >> 1] >> ((n & 1) << 2)) & 15
    const step = STEP[idx]
    let diff = step >> 3
    if (code & 4) diff += step
    if (code & 2) diff += step >> 1
    if (code & 1) diff += step >> 2
    pred = clamp(code & 8 ? pred - diff : pred + diff, -32768, 32767)
    idx = clamp(idx + INDEX[code & 7], 0, 88)
    out[n] = pred
  }
  return out
}

// 16-bit mono samples at rate as a .wav; with a root key, its smpl chunk too (and the loop, from loop0 to before loop1)
export function wavFile(x, rate, { root = -1, loop0 = 0, loop1 = 0 } = {}) {
  const smpl = root < 0 ? 0 : loop1 ? 60 : 36
  const b = new Uint8Array(44 + x.length * 2 + (smpl && 8 + smpl))
  const d = new DataView(b.buffer)
  b.set(text4('RIFF'), 0)
  d.setUint32(4, b.length - 8, true)
  b.set(text4('WAVE'), 8)
  b.set(text4('fmt '), 12)
  d.setUint32(16, 16, true)
  d.setUint16(20, 1, true)
  d.setUint16(22, 1, true)
  d.setUint32(24, rate, true)
  d.setUint32(28, rate * 2, true)
  d.setUint16(32, 2, true)
  d.setUint16(34, 16, true)
  b.set(text4('data'), 36)
  d.setUint32(40, x.length * 2, true)
  x.forEach((v, i) => d.setInt16(44 + 2 * i, v, true))
  if (smpl) {
    const at = 44 + x.length * 2
    b.set(text4('smpl'), at)
    d.setUint32(at + 4, smpl, true)
    d.setUint32(at + 16, Math.round(1e9 / rate), true)
    d.setUint32(at + 20, root, true)
    if (loop1) {
      d.setUint32(at + 36, 1, true)
      d.setUint32(at + 52, loop0, true)
      d.setUint32(at + 56, loop1 - 1, true)
    }
  }
  return b
}
const text4 = (s) => [...s].map((c) => c.charCodeAt(0))

// a bank's kits as folders of .wav files, as kit() takes them back: [{ name, files: [{ name, bytes }] }] (a drum kit's
// named after its voices, bd.wav; the others numbered in their order, 01-kick.wav)
export function unpack(b) {
  const kits = describe(b)
  if (!kits) throw new Error('not a kits file')
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength)
  const base = 8 + 12 * b[4]
  return kits.map((k, i) => {
    const o = 8 + 12 * i
    const files = []
    for (let s = 0; s < b[o + 9]; s++) {
      const e = base + 20 * (b[o + 8] + s)
      const off = d.getUint32(e + 8, true)
      const len = d.getUint32(e + 12, true)
      const x = decode(b.subarray(off, off + (len + 1) / 2), len, b[e + 18])
      const name = k.drum ? `${VOICES[b[e + 19]].toLowerCase()}.wav` : `${String(s + 1).padStart(2, '0')}-${k.samples[s].name.toLowerCase()}.wav`
      files.push({ name, bytes: wavFile(x, d.getUint16(e + 16, true)) })
    }
    return { name: k.name, files }
  })
}
