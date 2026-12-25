// SPDX-License-Identifier: GPL-3.0-only
// A fomaseq song (src/song.h song_t: what fm1share.js reads as block 0) and Standard MIDI Files: the whole timeline out
// as one file, for a DAW, and a MIDI file in, as clips on the timeline of a song whose sounds stay.
export const VERSION = 1
export const SIZE = 23574
export const TRACKS = 12
export const CLIPS = 64 // (0 is none)
export const PLACES = 192
export const EVENTS = 2480
export const PPQ = 96
const AT = { bpm10: 4, swing: 6, loop: 16, beats: 17, mute: 12, solo: 14, events: 24, places: 26, track: 36, clip: 2550, place: 3062, event: 4598 }
const TRACK_SIZE = 202
const TRACK_DATA = 46 // a DX7 track's voice, a sampler track's instrument's name
const [M_SAMPLER, M_DX7] = [0, 1]
const [CART_ON, CARTRIDGE] = [28, 19478]
const [M_808, M_CR78, M_MIDI] = [12, 15, 16]
export const isDrums = (m) => m >= M_808 && m <= M_CR78

const view = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength)

export function readSong(b) {
  if (b.length !== SIZE || b[0] !== VERSION) throw new Error('not a fomaseq song this knows')
  const d = view(b)
  const list = (n, f) => Array.from({ length: n }, (_, i) => f(i))
  const event = list(d.getUint16(AT.events, true), (i) => {
    const o = AT.event + 6 * i
    return { at: d.getUint16(o, true), note: b[o + 2], vel: b[o + 3], len: d.getUint16(o + 4, true) }
  })
  return {
    bpm: d.getUint16(AT.bpm10, true) / 10,
    beats: b[AT.beats],
    machines: list(TRACKS, (t) => b[AT.track + TRACK_SIZE * t]),
    clips: list(CLIPS, (c) => {
      const o = AT.clip + 8 * c
      const first = d.getUint16(o, true)
      return { len: d.getUint16(o + 4, true), events: event.slice(first, first + d.getUint16(o + 2, true)) }
    }),
    places: list(d.getUint16(AT.places, true), (i) => {
      const o = AT.place + 8 * i
      return { at: d.getUint16(o, true), len: d.getUint16(o + 2, true), clip: b[o + 4], track: b[o + 5], semi: d.getInt8(o + 6), offset: b[o + 7] }
    })
  }
}

// ---------------------------------------------------------------- what in it the manager changes
// the DX7 cartridge: its 32 voices (128 bytes each), none when no bank came yet
export const cartridge = (b) => (b[CART_ON] ? Array.from({ length: 32 }, (_, i) => b.slice(CARTRIDGE + 128 * i, CARTRIDGE + 128 * (i + 1))) : [])
export function withCartridge(b, voices) {
  const out = b.slice()
  out[CART_ON] = voices.length ? 1 : 0
  out.fill(0, CARTRIDGE, CARTRIDGE + 4096)
  voices.slice(0, 32).forEach((v, i) => out.set(v, CARTRIDGE + 128 * i))
  return out
}
// the voices its DX7 tracks have (155 bytes): [{ track, voice }]
export const dx7Tracks = (b) =>
  Array.from({ length: TRACKS }, (_, t) => AT.track + TRACK_SIZE * t)
    .map((o, track) => ({ track, dx: b[o] === M_DX7, voice: b.slice(o + TRACK_DATA, o + TRACK_DATA + 155) }))
    .filter((t) => t.dx)
// the instruments its sampler tracks look for, renamed: names is a Map of old -> new
export function renameInsts(b, names) {
  const out = b.slice()
  for (let t = 0; t < TRACKS; t++) {
    const o = AT.track + TRACK_SIZE * t
    const name = String.fromCharCode(...b.subarray(o + TRACK_DATA, o + TRACK_DATA + 12)).replace(/\0.*$/, '')
    if (b[o] !== M_SAMPLER || !names.has(name)) continue
    out.fill(0, o + TRACK_DATA, o + TRACK_DATA + 12)
    ;[...names.get(name)].slice(0, 11).forEach((c, i) => (out[o + TRACK_DATA + i] = c.charCodeAt(0)))
  }
  return out
}

// ---------------------------------------------------------------- out
const vlq = (v) => {
  const out = [v & 0x7f]
  while ((v >>= 7)) out.unshift((v & 0x7f) | 0x80)
  return out
}
const chars = (s) => [...s].map((c) => c.charCodeAt(0))
const u32 = (v) => [(v >>> 24) & 255, (v >>> 16) & 255, (v >>> 8) & 255, v & 255]
const chunk = (id, data) => [...chars(id), ...u32(data.length), ...data]
function mtrk(events) {
  events.sort((a, b) => a.at - b.at || a.order - b.order)
  const out = []
  let now = 0
  for (const e of events) {
    out.push(...vlq(e.at - now), ...e.data)
    now = e.at
  }
  return chunk('MTrk', [...out, 0, 0xff, 0x2f, 0])
}

// what a track plays, its clips' rounds written out: [{ at, note, vel, len }], ticks
export function trackNotes(song, t) {
  const out = []
  for (const p of song.places) {
    const clip = song.clips[p.clip]
    if (p.track !== t || !clip.len) continue
    const end = (p.at + p.len) * PPQ
    for (let round = (p.at - (p.offset % clip.len)) * PPQ; round < end; round += clip.len * PPQ) {
      for (const e of clip.events) {
        const at = round + e.at
        const note = isDrums(song.machines[t]) ? e.note : e.note + p.semi
        if (e.note < 128 && note >= 0 && note < 128 && e.at < clip.len * PPQ && at >= p.at * PPQ && at < end) out.push({ at, note, vel: e.vel, len: Math.max(1, Math.min(e.len, end - at)) })
      }
    }
  }
  return out.sort((a, b) => a.at - b.at || a.note - b.note)
}

// the song as a Standard MIDI File (type 1): a track for each of its tracks, drum machines on channel 10. (Swing and
// automation are left out)
export function songMidi(bytes) {
  const song = readSong(bytes)
  const us = Math.round(60000000 / song.bpm)
  const tracks = []
  for (let t = 0; t < TRACKS; t++) {
    const notes = trackNotes(song, t)
    if (!notes.length) continue
    const ch = isDrums(song.machines[t]) ? 9 : t < 9 ? t : t + 1
    const name = `Track ${t + 1}`
    tracks.push(
      mtrk([
        { at: 0, order: 0, data: [0xff, 3, name.length, ...chars(name)] },
        ...notes.flatMap((n) => [
          { at: n.at, order: 2, data: [0x90 | ch, n.note, n.vel || 1] },
          { at: n.at + n.len, order: 1, data: [0x80 | ch, n.note, 0] }
        ])
      ])
    )
  }
  const head = mtrk([
    { at: 0, order: 0, data: [0xff, 0x51, 3, (us >> 16) & 255, (us >> 8) & 255, us & 255] },
    { at: 0, order: 0, data: [0xff, 0x58, 4, song.beats, 2, 24, 8] }
  ])
  return new Uint8Array([...chunk('MThd', [0, 1, 0, tracks.length + 1, 0, PPQ]), ...head, ...tracks.flat()])
}

// ---------------------------------------------------------------- in
// a MIDI file: { bpm, beats, parts: [{ ch, name, notes: [{ at, note, vel, len }] }] }, ticks of PPQ
export function readMidi(b) {
  const d = view(b)
  const tag = (o) => String.fromCharCode(...b.subarray(o, o + 4))
  if (b.length < 22 || tag(0) !== 'MThd') throw new Error('not a MIDI file')
  const division = d.getUint16(12)
  if (division & 0x8000) throw new Error('a MIDI file in frames, not beats')
  const scale = (t) => Math.round((t * PPQ) / division)
  const out = { bpm: 120, beats: 4, parts: [] }
  let tempo = false
  let meter = false
  for (let o = 8 + d.getUint32(4); o + 8 <= b.length;) {
    const end = Math.min(b.length, o + 8 + d.getUint32(o + 4))
    if (tag(o) === 'MTrk') {
      const parts = new Map()
      const on = new Map()
      let [p, now, status, name] = [o + 8, 0, 0, '']
      const num = () => {
        let v = 0
        let c
        do {
          c = b[p++]
          v = v * 128 + (c & 127)
        } while (c & 128 && p < end)
        return v
      }
      while (p < end) {
        now += num()
        if (b[p] & 0x80) status = b[p++]
        if (status === 0xff) {
          const kind = b[p++]
          const n = num()
          if (kind === 3 && !name) name = new TextDecoder().decode(b.subarray(p, p + n))
          if (kind === 0x51 && n === 3 && !tempo) {
            out.bpm = 60000000 / ((b[p] << 16) | (b[p + 1] << 8) | b[p + 2])
            tempo = true
          }
          if (kind === 0x58 && n >= 2 && !meter) {
            out.beats = Math.max(1, Math.min(16, Math.round((b[p] * 4) / 2 ** b[p + 1])))
            meter = true
          }
          p += n
        } else if (status >= 0xf0) p += num()
        else {
          const [kind, ch, d1] = [status >> 4, status & 15, b[p++]]
          const d2 = kind === 12 || kind === 13 ? 0 : b[p++]
          if (kind !== 9 && kind !== 8) continue
          const key = ch * 128 + d1
          const was = on.get(key)
          if (was) {
            was.len = Math.max(1, scale(now) - was.at)
            on.delete(key)
          }
          if (kind === 9 && d2) {
            const e = { at: scale(now), note: d1, vel: d2, len: 12 }
            if (!parts.has(ch)) parts.set(ch, [])
            parts.get(ch).push(e)
            on.set(key, e)
          }
        }
      }
      for (const [ch, notes] of parts) out.parts.push({ ch, name, notes })
    }
    o = end
  }
  if (!out.parts.length) throw new Error('no notes in it')
  return out
}

// base (a song) with a MIDI file's notes as its timeline: its sounds, effects and settings stay. The parts go to its
// tracks in their order, channel 10 to its drum machines; what repeats becomes one clip, placed again.
// -> { song, notes, left: notes there was no room for, parts, tracks }
export function midiSong(base, midi) {
  const was = readSong(base)
  const m = readMidi(midi)
  const free = was.machines.map((k, t) => ({ t, drums: isDrums(k), out: k === M_MIDI }))
  const take = (drums) => {
    let i = free.findIndex((f) => f.drums === drums && !f.out)
    if (i < 0 && !drums) i = free.findIndex((f) => !f.drums)
    if (i < 0) i = 0
    return free.length ? free.splice(i, 1)[0].t : -1
  }
  const parts = m.parts.map((p) => ({ ...p, track: take(p.ch === 9) }))
  const total = m.parts.reduce((n, p) => n + p.notes.length, 0)
  let best = null
  for (let bars = 1; bars * m.beats <= 255; bars *= 2) {
    const len = bars * m.beats
    const clips = []
    const known = new Map()
    const places = []
    let [events, notes] = [0, 0]
    // in the order of the time: when there's too much, its end is what's missing
    const pieces = parts
      .filter((p) => p.track >= 0)
      .flatMap((p) => {
        const cut = new Map()
        for (const n of p.notes) {
          const k = Math.floor(n.at / (len * PPQ))
          if (!cut.has(k)) cut.set(k, [])
          cut.get(k).push({ ...n, at: n.at - k * len * PPQ, len: Math.min(n.len, 65535) })
        }
        return [...cut].map(([k, ev]) => ({ k, track: p.track, ev: ev.sort((a, b) => a.at - b.at || a.note - b.note) }))
      })
      .sort((a, b) => a.k - b.k || a.track - b.track)
    for (const s of pieces) {
      const key = s.ev.map((e) => `${e.at},${e.note},${e.vel},${e.len}`).join(' ')
      let c = known.get(key)
      if (c === undefined && (clips.length >= CLIPS - 1 || events + s.ev.length > EVENTS)) continue
      const before = places.findLast((p) => p.track === s.track)
      const goesOn = c !== undefined && before && before.clip === c && before.at + before.len === s.k * len
      if ((!goesOn && places.length >= PLACES) || s.k * len > 60000) continue
      if (c === undefined) {
        clips.push(s.ev)
        events += s.ev.length
        c = clips.length
        known.set(key, c)
      }
      if (goesOn) before.len += len
      else places.push({ at: s.k * len, len, clip: c, track: s.track })
      notes += s.ev.length
    }
    if (!best || notes > best.notes || (notes === best.notes && events < best.events)) best = { len, clips, places, events, notes }
  }
  const song = base.slice()
  const d = view(song)
  song.fill(0, AT.clip, AT.event + EVENTS * 6)
  d.setUint16(AT.bpm10, Math.round(Math.max(200, Math.min(3000, m.bpm * 10))), true)
  d.setUint16(AT.swing, 0, true)
  d.setUint16(AT.mute, 0, true)
  d.setUint16(AT.solo, 0, true)
  song[AT.loop] = 0
  song[AT.beats] = m.beats
  d.setUint16(AT.events, best.events, true)
  d.setUint16(AT.places, best.places.length, true)
  let first = 0
  for (let c = 1; c < CLIPS; c++) {
    const ev = best.clips[c - 1] || []
    const o = AT.clip + 8 * c
    d.setUint16(o, first, true)
    d.setUint16(o + 2, ev.length, true)
    d.setUint16(o + 4, ev.length ? best.len : 0, true)
    for (const e of ev) {
      const at = AT.event + 6 * first++
      d.setUint16(at, e.at, true)
      song[at + 2] = e.note
      song[at + 3] = e.vel
      d.setUint16(at + 4, e.len, true)
    }
  }
  best.places.forEach((p, i) => {
    const o = AT.place + 8 * i
    d.setUint16(o, p.at, true)
    d.setUint16(o + 2, p.len, true)
    song[o + 4] = p.clip
    song[o + 5] = p.track
  })
  return { song, notes: best.notes, left: total - best.notes, parts: m.parts.length, tracks: new Set(best.places.map((p) => p.track)).size }
}
