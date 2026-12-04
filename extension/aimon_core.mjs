// aimon_core.mjs - the pet core (tailmon_core.c, built to aimon_core.wasm by wasm/build.sh) for a page or Node.
// The module is standalone (no JS glue): every import it declares (WASI, memory-growth notice) gets a stub, the core
// does no I/O.
//
//   const core = await AimonCore.load(wasmBytes);
//   core.open(packBytes, clipsText, {spriteW, spriteH, sceneW, sceneH, minutes, seed})   // false when refused
//   core.step(nowMs) -> {visible, opacity, x, y, frame, mirrored, state, repaint}
//   core.paint() -> Uint8ClampedArray RGBA (straight alpha, spriteW * spriteH * 4) or null
//   core.click(), core.close()

export class AimonCore {
  static async load(bytes) {
    const mod = await WebAssembly.compile(bytes);
    const imports = {};
    for (const i of WebAssembly.Module.imports(mod)) {
      if (i.kind !== 'function') throw new Error('unexpected import ' + i.module + '.' + i.name + ' (' + i.kind + ')');
      (imports[i.module] = imports[i.module] || {})[i.name] = () => 0;
    }
    const instance = await WebAssembly.instantiate(mod, imports);
    if (instance.exports._initialize) instance.exports._initialize();
    return new AimonCore(instance.exports);
  }

  constructor(x) {
    this.x = x;
    this.w = 0;
    this.h = 0;
    this.opened = false;
  }

  get heap() { return new Uint8Array(this.x.memory.buffer); }   // re-read: the memory grows

  // `pack` is the form's <form>-z.vtm, `clips` its <form>.clips text. A refused pack frees itself.
  open(pack, clips, o) {
    const x = this.x, enc = new TextEncoder().encode(clips);
    const p = x.aw_alloc(pack.length), c = x.aw_alloc(enc.length + 1);
    if (!p || !c) { if (p) x.aw_free(p); if (c) x.aw_free(c); return false; }
    this.heap.set(pack, p);
    this.heap.set(enc, c);
    this.heap[c + enc.length] = 0;
    const ok = x.aw_open(p, pack.length, c, enc.length, o.spriteW, o.spriteH, o.sceneW, o.sceneH, o.minutes | 0,
      (o.seed >>> 0) || 4242);
    x.aw_free(c);
    this.opened = !!ok;
    this.w = o.spriteW;
    this.h = o.spriteH;
    return this.opened;
  }

  get frames() { return this.x.aw_get(12); }
  canvas() { return { w: this.x.aw_get(10), h: this.x.aw_get(11) }; }

  step(now) {
    const x = this.x, visible = this.opened ? x.aw_step(now >>> 0) : 0;
    return { visible: !!visible, opacity: x.aw_get(1), x: x.aw_get(2), y: x.aw_get(3), frame: x.aw_get(4),
      mirrored: !!x.aw_get(5), state: x.aw_get(6), repaint: !!x.aw_get(7) };
  }

  // the last step's drawing: the core paints premultiplied BGRA words; ImageData wants straight RGBA bytes
  paint() {
    const ptr = this.x.aw_paint();
    if (!ptr) return null;
    const n = this.w * this.h, src = new Uint8Array(this.x.memory.buffer, ptr, n * 4), out = new Uint8ClampedArray(n * 4);
    for (let i = 0; i < n * 4; i += 4) {
      const a = src[i + 3];
      if (!a) continue;
      const k = 255 / a;
      out[i] = Math.min(255, src[i + 2] * k + 0.5);
      out[i + 1] = Math.min(255, src[i + 1] * k + 0.5);
      out[i + 2] = Math.min(255, src[i] * k + 0.5);
      out[i + 3] = a;
    }
    return out;
  }

  click() { this.x.aw_click(); }
  close() { this.x.aw_close(); this.opened = false; }
}
