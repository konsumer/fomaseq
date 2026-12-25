// The emulator's firmware (build/web/firmware.wasm) without a page: buttons, time, SysEx (fm1share.js's link), the screen
import { readFile, writeFile } from 'node:fs/promises'

const wasm = await readFile(new URL('../build/web/firmware.wasm', import.meta.url))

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
