// SPDX-License-Identifier: GPL-3.0-only
// The Manager tab: what the FM-1 (or the emulator, or a file) has, listed, to add to, rename, move, remove, listen to and
// keep as files; then written back. The work is in fslib.js (a bank taken apart), fsbank.js (files into a bank) and
// fm1song.js (the song's part: the cartridge). Nothing changes on the FM-1 until it's written.
import { info, readBlock, writeBlock, SONG, SAMPLES } from './fm1share.js'
import { find, make, unzip, STORE_MAX } from './fsbank.js'
import * as L from './fslib.js'
import { cartridge, withCartridge, dx7Tracks, renameInsts, songMidi, SIZE as SONG_SIZE } from './fm1song.js'

const $ = (id) => document.getElementById(id)
const kib = (n) => `${(n / 1024).toFixed(n < 10240 ? 1 : 0)} KiB`
const count = (n, what) => `${n} ${what}${n === 1 ? '' : 's'}`
const WHERE = { fm1: 'the FM-1', emu: 'the emulator' }

function el(tag, props = {}, ...kids) {
  const e = Object.assign(document.createElement(tag), props)
  e.append(...kids)
  return e
}

// job(fn, target, say): fn(link) with a link to the target, its errors said; busy(): one is running; files(): what a
// setup's files are called; whole(): what is backed up and restored (the FM-1, or with ?emu the emulator)
export function manager({ job, busy, download, whole, files: names }) {
  let lib = L.empty()
  let cart = [] // the cartridge's voices: 32, or none
  let song = null // the song that was read with it
  let from = null // where it was read: 'fm1', 'emu' or a file's name
  let max = STORE_MAX
  let [bankChanged, cartChanged] = [false, false]
  let working = false
  const changed = () => bankChanged || cartChanged

  function status(t, pct) {
    $('manprogress').hidden = false
    $('manstatus').textContent = t
    if (pct !== undefined) $('manbar').value = pct
  }
  const progress = (t) => (d, all) => status(t, (100 * d) / all)

  // a button that asks "Sure?" first, when it would lose something
  function sure(b, ask, fn) {
    const label = b.textContent
    let timer = 0
    const reset = () => {
      clearTimeout(timer)
      timer = 0
      b.textContent = label
    }
    b.addEventListener('click', () => {
      const q = !timer && ask()
      if (q) {
        b.textContent = q
        timer = setTimeout(reset, 5000)
        return
      }
      reset()
      fn()
    })
  }

  // work on this page only (files, zips): one at a time, its errors said
  async function local(fn) {
    working = true
    buttons()
    try {
      await fn()
    } catch (e) {
      status(`Error: ${e.message}`)
    }
    working = false
    buttons()
  }

  // ---------------------------------------------------------------- listen
  let audio = null
  let playing = []
  function stop() {
    for (const s of playing) s.stop()
    playing = []
  }
  function listen(samples, seconds) {
    stop()
    audio = audio || new AudioContext()
    audio.resume()
    samples.forEach((s, i) => {
      const x = L.pcm(s)
      const rate = s.rate / 256
      const buf = audio.createBuffer(1, x.length, Math.max(3000, rate))
      buf.getChannelData(0).set(Float32Array.from(x, (v) => v / 32768))
      const src = audio.createBufferSource()
      const gain = audio.createGain()
      const at = audio.currentTime + 0.02 + i * seconds
      const end = at + (samples.length > 1 ? seconds : 3)
      src.buffer = buf
      src.loop = s.loop1 > 0
      src.loopStart = s.loop0 / buf.sampleRate
      src.loopEnd = s.loop1 / buf.sampleRate
      gain.gain.setValueAtTime(1, end - 0.05)
      gain.gain.linearRampToValueAtTime(0, end)
      src.connect(gain).connect(audio.destination)
      src.start(at)
      src.stop(end)
      playing.push(src)
    })
  }
  function listenInst(inst) {
    const with_ = inst.regions.filter((r) => r.sample)
    if (inst.kit) return listen([...new Set(with_.map((r) => r.sample))].slice(0, 12), 0.3)
    // the one nearest to the middle of the keyboard, played loud
    const far = (r) => Math.max(r.lokey - 60, 60 - r.hikey, 0) + (r.lovel <= 100 && r.hivel >= 100 ? 0 : 0.5)
    const r = with_.reduce((a, b) => (far(b) < far(a) ? b : a), with_[0])
    if (r) listen([r.sample], 3)
  }

  // ---------------------------------------------------------------- the lists
  const act = (label, title, fn, off = false) => {
    const b = el('button', { textContent: label, title, disabled: off })
    b.setAttribute('aria-label', title)
    b.addEventListener('click', fn)
    return b
  }
  const swap = (list, i, k) => ([list[i], list[k]] = [list[k], list[i]])

  // up and down of item i of list; what was clicked keeps the focus, on the item where it went
  function moves(ul, list, i, done) {
    const go = (k, which) => () => {
      swap(list, i, k)
      done()
      const b = $(ul).children[k].querySelectorAll('.move button')
      ;(b[which].disabled ? b[1 - which] : b[which]).focus()
    }
    return el('span', { className: 'move' }, act('↑', 'Move up', go(i - 1, 0), i === 0), act('↓', 'Move down', go(i + 1, 1), i === list.length - 1))
  }

  function regionList(inst) {
    const ul = el('ul', { className: 'regions' })
    inst.regions.forEach((r, n) => {
      if (r.lokey > r.hikey && !r.sample) return
      const keys = r.lokey > r.hikey ? 'a controller' : r.lokey === r.hikey ? L.noteName(r.lokey) : `${L.noteName(r.lokey)} – ${L.noteName(r.hikey)}`
      const s = r.sample
      const what = s ? `${(s.len / (s.rate / 256)).toFixed(2)} s, ${(s.rate / 256000).toFixed(1)} kHz${s.loop1 ? ', loops' : ''}` : 'a generated wave'
      const li = el('li', {}, el('span', {}, `${r.label ? `${r.label} · ` : ''}${keys}`, el('span', { className: 'dim', textContent: ` velocity ${r.lovel}–${r.hivel} · ${what}` })))
      if (s) {
        li.append(
          act('▶', 'Listen', () => listen([s], 3)),
          act('.wav', 'Save this sample', () => download(`${inst.name} ${n + 1}.wav`, L.sampleWav(s)))
        )
      }
      ul.append(li)
    })
    return ul
  }

  function instRow(inst, i) {
    const name = el('input', { value: inst.name, maxLength: 11, className: 'name', ariaLabel: `Name of instrument ${i + 1}` })
    name.addEventListener('change', () => {
      inst.name = L.cleanName(
        name.value,
        lib.insts.filter((o) => o !== inst).map((o) => o.name)
      )
      bankChanged = true
      render()
    })
    const more = el('details', {}, el('summary', { className: 'dim', textContent: `${inst.kit ? 'kit, ' : ''}${count(inst.regions.length, 'region')}, ${kib(L.instSize(inst))}` }))
    more.addEventListener('toggle', () => more.open && more.children.length < 2 && more.append(regionList(inst)))
    return el(
      'li',
      {},
      el('span', { className: 'num dim', textContent: i + 1 }),
      el('div', { className: 'what' }, name, more),
      el(
        'span',
        { className: 'acts' },
        act('▶', `Listen to ${inst.name}`, () => listenInst(inst)),
        moves('maninsts', lib.insts, i, () => {
          bankChanged = true
          render()
        }),
        act('SFZ', `Save ${inst.name} as a .zip: its .sfz and its samples`, () => download(`${inst.name}.zip`, L.zip(L.sfzFiles(inst)))),
        act('Remove', `Remove ${inst.name}`, () => {
          lib.insts.splice(i, 1)
          bankChanged = true
          render()
        })
      )
    )
  }

  function voiceRow(list, i, ul, done) {
    const v = list[i]
    const name = el('input', { value: L.voiceName(v), maxLength: 10, className: 'name', ariaLabel: `Name of voice ${i + 1}` })
    name.addEventListener('change', () => {
      list[i] = L.renameVoice(v, name.value)
      done()
    })
    const acts = el(
      'span',
      { className: 'acts' },
      moves(ul, list, i, done),
      act('.syx', `Save ${L.voiceName(v)} as a voice's SysEx`, () => download(`${L.voiceName(v).replace(/[^\w -]/g, '_') || 'voice'}.syx`, L.syxVoice(v)))
    )
    if (list === cart) {
      acts.append(
        act('Copy', `Copy ${L.voiceName(v)} to the presets`, () => {
          addVoices([v])
          render()
        })
      )
    } else {
      acts.append(
        act('Remove', `Remove ${L.voiceName(v)}`, () => {
          list.splice(i, 1)
          done()
        })
      )
    }
    return el('li', {}, el('span', { className: 'num dim', textContent: i + 1 }), el('div', { className: 'what' }, name), acts)
  }

  // voices to the presets: how many did not fit
  function addVoices(voices) {
    const room = Math.max(0, L.VOICES_MAX - lib.voices.length)
    lib.voices.push(...voices.slice(0, room))
    if (voices.length) bankChanged = true
    return Math.max(0, voices.length - room)
  }

  function render() {
    const used = L.size(lib)
    $('manfrom').textContent = from ? `From ${WHERE[from] || from}${changed() ? ', changed here and not written yet' : ''}.` : changed() ? 'Not written yet.' : 'Nothing read yet: read what is on the FM-1, or start with files.'
    $('manroom').max = max
    $('manroom').value = used
    $('manused').textContent = `${kib(used)} of ${max / 1024} KiB${used > max ? ': too much, remove something' : `, ${kib(max - used)} left`}`
    $('manused').classList.toggle('over', used > max)
    const fill = (ul, rows, none) => $(ul).replaceChildren(...(rows.length ? rows : [el('li', { className: 'dim', textContent: none })]))
    fill('maninsts', lib.insts.map(instRow), 'No instruments.')
    const voices = () => {
      bankChanged = true
      render()
    }
    const cartVoices = () => {
      cartChanged = true
      render()
    }
    fill(
      'manvoices',
      lib.voices.map((_, i) => voiceRow(lib.voices, i, 'manvoices', voices)),
      'No voices of your own (the built-in ones are always there).'
    )
    fill(
      'mancart',
      cart.map((_, i) => voiceRow(cart, i, 'mancart', cartVoices)),
      'Empty.'
    )
    $('mancartbox').querySelector('summary').textContent = cart.length ? `32 voices: ${cart.slice(0, 4).map(L.voiceName).join(', ')} ...` : 'Empty'
    buttons()
  }

  function buttons() {
    const b = busy() || working
    for (const id of ['manreadfm1', 'manreademu', 'manbackup']) $(id).disabled = b
    for (const id of ['manwritefm1', 'manwriteemu']) $(id).disabled = b || L.size(lib) > max || !(from || changed())
    $('manwrite').hidden = !(from || changed())
    $('manwhat').textContent = changed() ? 'Only on this page so far. To play it:' : 'To put this on another one:'
    for (const id of ['manwritefm1', 'manwriteemu']) $(id).classList.toggle('primary', changed())
    $('manbank').disabled = $('manall').disabled = b || !(lib.insts.length + lib.voices.length + cart.length)
    $('manadd').disabled = b || !chosen().length
    $('mancartfile').disabled = b
    $('manvoicessave').disabled = b || !lib.voices.length
    $('manvoicesclear').disabled = b || !lib.voices.length
    $('mantracks').disabled = b || !song || !dx7Tracks(song).length
    $('mancartsave').disabled = $('mancartclear').disabled = b || !cart.length
    $('mancartfill').disabled = b || !lib.voices.length
    $('manrestore').disabled = b || !backup
  }

  // ---------------------------------------------------------------- read and write
  // the names songs know the instruments by, to tell which were renamed
  const remember = () => lib.insts.forEach((i) => (i.was = i.name))
  function take(bank, songBytes, where, room = STORE_MAX) {
    const got = bank && bank.length ? L.open(bank) : L.empty()
    if (!got) throw new Error('its bank is not one this page knows')
    lib = got
    remember()
    song = songBytes && songBytes.length === SONG_SIZE ? songBytes : null
    cart = song ? cartridge(song) : []
    from = where
    max = room
    bankChanged = cartChanged = false
    render()
  }

  async function readAll(link) {
    const i = await info(link, SONG)
    if (!i) throw Object.assign(new Error('none'), { code: 'none' })
    const k = await info(link, SAMPLES)
    const s = await readBlock(link, SONG, progress('Reading its song'))
    const b = k && k.size ? await readBlock(link, SAMPLES, progress('Reading its bank')) : null
    return { song: s, bank: b, max: k ? k.max : STORE_MAX }
  }
  const lose = () => (changed() ? 'Sure? Your changes here are lost' : null)
  const read = (target) => () =>
    job(
      async (link) => {
        const r = await readAll(link)
        take(r.bank, r.song, target, r.max)
        status(`Read: ${count(lib.insts.length, 'instrument')}, ${count(lib.voices.length + cart.length, 'DX7 voice')}.`, 100)
      },
      target,
      status
    )
  sure($('manreadfm1'), lose, read('fm1'))
  sure($('manreademu'), lose, read('emu'))

  const write = (target) => () =>
    job(
      async (link) => {
        const k = await info(link, SAMPLES)
        if (!k) throw Object.assign(new Error('none'), { code: 'none' })
        if (bankChanged || from !== target) {
          const bank = L.build(lib)
          if (bank.length > k.max) throw Object.assign(new Error('big'), { code: 'big' })
          await writeBlock(link, SAMPLES, bank, progress('Writing the bank'))
        }
        // the song on it, with the cartridge and the new names put in: nothing else of it changes
        const renamed = new Map(lib.insts.filter((i) => i.was && i.was !== i.name).map((i) => [i.was, i.name]))
        if (cartChanged || renamed.size) {
          let s = renameInsts(await readBlock(link, SONG, progress('Reading its song')), renamed)
          if (cartChanged) s = withCartridge(s, cart)
          await writeBlock(link, SONG, s, progress('Writing the song'))
          song = s
        }
        remember()
        from = target
        max = k.max
        bankChanged = cartChanged = false
        render()
        status(`Written to ${WHERE[target]}: choose SAMPLER or DX7 on a track, and the sound with PRESETS.`, 100)
      },
      target,
      status
    )
  const replaces = (target) => () => (from === target ? `Sure? It changes ${WHERE[target]}` : `Sure? It replaces all the samples on ${WHERE[target]}`)
  sure($('manwritefm1'), replaces('fm1'), write('fm1'))
  sure($('manwriteemu'), replaces('emu'), write('emu'))
  $('manbank').addEventListener('click', () => download(names().bank, L.build(lib)))

  // all of it as files: instruments as SFZ, voices as SysEx, the timeline as MIDI
  $('manall').addEventListener('click', () =>
    local(async () => {
      const out = lib.insts.flatMap((i) => L.sfzFiles(i))
      if (lib.voices.length) out.push(['dx7/presets.syx', L.syxBanks(lib.voices)])
      if (cart.length) out.push(['dx7/cartridge.syx', L.syxBanks(cart)])
      if (song) out.push(['song.mid', songMidi(song)])
      download(`${names().app}-files.zip`, L.zip(out))
    })
  )

  // ---------------------------------------------------------------- add
  const added = new Map() // path -> File
  const off = new Set() // what is not ticked
  // (a song has the same ending as a bank)
  const found = () => find(added).filter((f) => !(f.kind === 'bank' && added.get(f.path).size === SONG_SIZE))
  const chosen = () => found().filter((f) => !off.has(f.path))
  const KIND = { sfz: 'SFZ', folder: 'samples', syx: 'DX7', bank: 'bank' }
  function addList() {
    $('manfiles').replaceChildren(
      ...found().map((f) => {
        const box = el('input', { type: 'checkbox', checked: !off.has(f.path) })
        box.addEventListener('change', () => {
          if (box.checked) off.delete(f.path)
          else off.add(f.path)
          buttons()
        })
        return el('li', {}, el('label', {}, box, ` ${f.name}`, el('span', { className: 'dim', textContent: ` ${KIND[f.kind]} · ${f.path}` })))
      })
    )
    $('manaddbox').hidden = !added.size
    if (added.size && !found().length) status('Nothing in there it can use: SFZ, samples, .syx or a bank.')
    buttons()
  }
  const addFiles = (list) =>
    local(async () => {
      for (const [path, file] of list) {
        if (!/\.zip$/i.test(path)) {
          added.set(path, file)
          continue
        }
        status(`Opening ${path}`)
        try {
          for (const [p, f] of await unzip(file)) added.set(`${path.replace(/\.zip$/i, '')}/${p}`, f)
          $('manprogress').hidden = true
        } catch (e) {
          status(`${path}: ${e.message}`)
        }
      }
      addList()
    })
  for (const id of ['manfolder', 'manpick']) {
    $(id).addEventListener('change', async (e) => {
      await addFiles([...e.target.files].map((f) => [f.webkitRelativePath || f.name, f]))
      e.target.value = ''
    })
  }
  // dropped folders come as entries: walked through
  async function entryFiles(entry, at = '') {
    if (entry.isFile) return [[at + entry.name, await new Promise((ok, no) => entry.file(ok, no))]]
    const reader = entry.createReader()
    const out = []
    for (;;) {
      const some = await new Promise((ok, no) => reader.readEntries(ok, no))
      if (!some.length) return out
      for (const e of some) out.push(...(await entryFiles(e, `${at}${entry.name}/`)))
    }
  }
  const drop = $('mandrop')
  drop.addEventListener('dragover', (e) => {
    e.preventDefault()
    drop.classList.add('over')
  })
  drop.addEventListener('dragleave', () => drop.classList.remove('over'))
  drop.addEventListener('drop', async (e) => {
    e.preventDefault()
    drop.classList.remove('over')
    const entries = [...e.dataTransfer.items].map((i) => i.webkitGetAsEntry()).filter(Boolean)
    const list = []
    for (const entry of entries) list.push(...(await entryFiles(entry)))
    await addFiles(list)
  })
  const clearAdded = () => {
    added.clear()
    off.clear()
    addList()
  }
  $('manclear').addEventListener('click', clearAdded)

  // banks as they are, the rest converted into the room that's left
  $('manadd').addEventListener('click', () =>
    local(async () => {
      const list = chosen()
      const more = L.empty()
      const log = []
      for (const f of list.filter((f) => f.kind === 'bank')) {
        const got = L.open(new Uint8Array(await added.get(f.path).arrayBuffer()))
        if (!got) log.push(`${f.name}: not a bank`)
        else {
          more.insts.push(...got.insts)
          more.voices.push(...got.voices)
        }
      }
      const rest = list.filter((f) => f.kind !== 'bank')
      let how = ''
      if (rest.length) {
        const left = max - L.size({ insts: [...lib.insts, ...more.insts], voices: [...lib.voices, ...more.voices] }) + 24
        const capacity = Math.min(left, Number($('manlimit').value) * 1024 || left)
        if (capacity < 1024) throw new Error('there is no room left: remove something first')
        const m = await make(added, rest, { capacity, rate: Number($('manrate').value), stereo: $('manstereo').checked, onProgress: progress('Converting') })
        const got = L.open(m.bank)
        // (an .sfz alone, without its samples, has nothing to play)
        const silent = got.insts.filter((i) => !i.regions.length)
        for (const i of silent) log.unshift(`${i.name}: not added, none of its samples are here. Choose its folder, or a .zip with the .sfz and the samples.`)
        got.insts = got.insts.filter((i) => i.regions.length)
        more.insts.push(...got.insts)
        more.voices.push(...got.voices)
        log.push(...m.log)
        if (got.insts.length) how = ` At ${(m.rate / 1000).toFixed(1)} kHz${m.cuts ? `, ${m.cuts} samples made shorter to fit` : ''}.`
      }
      for (const i of more.insts) {
        i.name = L.cleanName(
          i.name,
          lib.insts.map((o) => o.name)
        )
        lib.insts.push(i)
      }
      if (more.insts.length) bankChanged = true
      const voices = more.voices.filter((v) => !L.isInit(v))
      const lost = addVoices(voices)
      if (lost) log.push(`${lost} DX7 voices left out: there is room for ${L.VOICES_MAX}`)
      $('manlogbox').hidden = !log.length
      $('manlogbox').open = log.some((l) => /^missing: |not added|not a bank|can't read/.test(l))
      $('manlog').textContent = log.join('\n')
      clearAdded()
      render()
      if (!more.insts.length && !voices.length) return status(`Nothing was added. ${log[0] || ''}`)
      status(`Added ${count(more.insts.length, 'instrument')} and ${count(voices.length - lost, 'DX7 voice')}.${how}`, 100)
    })
  )

  // ---------------------------------------------------------------- DX7
  $('manvoicessave').addEventListener('click', () => download('dx7-presets.syx', L.syxBanks(lib.voices)))
  sure(
    $('manvoicesclear'),
    () => 'Sure? All of them',
    () => {
      lib.voices = []
      bankChanged = true
      render()
    }
  )
  $('mantracks').addEventListener('click', () => {
    const t = dx7Tracks(song)
    const lost = addVoices(t.map((x) => L.packVoice(x.voice)))
    render()
    status(lost ? 'There is no room for more voices.' : `Copied from track${t.length === 1 ? '' : 's'} ${t.map((x) => x.track + 1).join(', ')}.`, 100)
  })
  const setCart = (voices) => {
    cart = voices
    cartChanged = true
    render()
  }
  $('mancartfile').addEventListener('change', (e) => {
    const f = e.target.files[0]
    e.target.value = ''
    if (!f) return
    local(async () => {
      const m = await make(new Map([[f.name, f]]), [{ kind: 'syx', name: f.name, path: f.name }])
      const got = L.open(m.bank).voices
      if (!got.length) throw new Error(`${f.name}: no DX7 voices in it`)
      setCart(L.fill32(got))
      status(`The cartridge is ${f.name}${got.length > 32 ? ' (its first 32 voices)' : ''}. Write it when you are done.`, 100)
    })
  })
  $('mancartsave').addEventListener('click', () => download('dx7-cartridge.syx', L.syxBanks(cart)))
  $('mancartfill').addEventListener('click', () => setCart(L.fill32(lib.voices.slice(0, 32))))
  $('mancartclear').addEventListener('click', () => setCart([]))

  // ---------------------------------------------------------------- the whole FM-1
  let backup = null
  $('manbackup').addEventListener('click', () =>
    job(
      async (link) => {
        const r = await readAll(link)
        const n = names()
        const now = new Date()
        const day = [now.getFullYear(), now.getMonth() + 1, now.getDate()].map((v) => String(v).padStart(2, '0')).join('-')
        download(`${n.app}-backup-${day}.zip`, L.zip([[n.song, r.song], ...(r.bank ? [[n.bank, r.bank]] : [])]))
        status(`Saved: its song${r.bank ? ` and its bank (${kib(r.bank.length)})` : ', it has no bank'}.`, 100)
      },
      whole(),
      status
    )
  )
  $('manbackupfile').addEventListener('change', async (e) => {
    const f = e.target.files[0]
    backup = null
    $('manbackupinfo').textContent = ''
    if (f) {
      try {
        const got = { song: null, bank: null }
        for (const [p, b] of await unzip(f)) {
          const bytes = new Uint8Array(await b.arrayBuffer())
          if (p.endsWith(names().bank) && L.open(bytes)) got.bank = bytes
          else if (p.endsWith(names().song) && bytes.length === SONG_SIZE) got.song = bytes
        }
        if (!got.song && !got.bank) throw new Error('no song or bank in it')
        backup = got
        $('manbackupinfo').textContent = [got.song && 'the song', got.bank ? `the bank (${kib(got.bank.length)})` : 'no bank: the one on it stays'].filter(Boolean).join(', ')
      } catch (err) {
        $('manbackupinfo').textContent = `Not a backup: ${err.message}`
      }
    }
    buttons()
  })
  sure(
    $('manrestore'),
    () => `Sure? It replaces what is on ${WHERE[whole()]}`,
    () =>
      job(
        async (link) => {
          if (backup.bank) await writeBlock(link, SAMPLES, backup.bank, progress('Writing the bank'))
          if (backup.song) await writeBlock(link, SONG, backup.song, progress('Writing the song'))
          // what is listed here is not what it has now
          if (changed()) from = null
          else {
            const r = await readAll(link)
            take(r.bank, r.song, whole(), r.max)
          }
          render()
          status('Restored.', 100)
        },
        whole(),
        status
      )
  )

  addEventListener('beforeunload', (e) => {
    if (changed()) e.preventDefault()
  })
  render()
  return { buttons }
}
