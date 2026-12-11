// The durable Script Properties of the API on the VM (docs/SERVER.md "The API on the VM"): a Map in memory, a log of
// every write (one JSON line per call: {"s": {key: value}, "d": [keys], "r": 1}, "r" = replace everything first) and a
// snapshot the log is folded into. Node standard library only. Memory-only when `dir` is null (the offline tests).
//
// Durability: a line is written (write(2)) when the server code writes; `sync()` fsyncs once, and the host calls it
// after every server call, before the answer leaves, so an answered write is on disk. Recovery = snapshot, then the log
// replayed; a torn last line (a crash in the middle of a write) is ignored and cut off. The log is folded into the
// snapshot (temp file + fsync + rename, then the log is emptied) when it grows past `compactBytes`, at start and at
// shutdown; a crash between the rename and the emptying is harmless: the writes are absolute, so replaying the whole log
// over the new snapshot gives the same state.
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';

export const VALUE_MAX = 9216;   // Apps Script: 9 KB per value (the 500 KB total is not kept here)
// The exceptions: an account's `alarms` document (30 alarms with Korean names, server/Alarms.js) and its `notes` (메모 holds long-term notes of up to 1,000 characters, server/Notes.js
// NOTES_.BYTES). A document over 9 KB cannot go back to Apps Script (tools/api_cutover.py back).
export const NOTES_VALUE_MAX = 256 * 1024;
// Also large, server-only documents (team cmxix7sf0, 2026-12-11): `clock` (world clock, stopwatch), the shortcut buckets `links:0`..`links:f`
// with `linkmeta` and `linkuse` (server/Links.js) and `cal` (server/Cal.js, up to 5,000 events). An icon (`licon:<id>`, 64 px PNG as base64) is small.
export const CAL_VALUE_MAX = 4 * 1024 * 1024;   // CAL_.BYTES (server/Cal.js) is 3 MB; the stored value wraps it with seq, at and by
export const ICON_VALUE_MAX = 20 * 1024;
export const LINKS_VALUE_MAX = 1024 * 1024;   // a shortcut bucket (an account: 16 of them, 8 MB together, server/Links.js LINKS_.ACCOUNT_BYTES), `linkmeta`, `linkuse`
export const valueMax = k => (/:(notes|notesarc|alarms|clock)$/.test(k) ? NOTES_VALUE_MAX : /:(links:[0-9a-f]|linkmeta|linkuse)$/.test(k) ? LINKS_VALUE_MAX : /:cal$/.test(k) ? CAL_VALUE_MAX
  : /:licon:l[0-9a-f]{8}$/.test(k) ? ICON_VALUE_MAX : VALUE_MAX);

export class Store {
  constructor(dir, opts = {}) {
    this.map = new Map();
    this.dir = dir || null;
    this.compactBytes = opts.compactBytes ?? 8 * 1024 * 1024;
    this.onChange = opts.onChange || (() => {});   // (key) for every key written or deleted
    this.fd = null; this.logBytes = 0; this.dirty = false; this.lines = 0; this.torn = 0; this.compactions = 0;
    if (this.dir) this._open();
  }

  get snapshotFile() { return path.join(this.dir, 'snapshot.json'); }
  get logFile() { return path.join(this.dir, 'log.jsonl'); }

  _open() {
    fs.mkdirSync(this.dir, { recursive: true, mode: 0o700 });
    try { fs.unlinkSync(this.snapshotFile + '.tmp'); } catch (e) { /* none */ }
    if (fs.existsSync(this.snapshotFile)) {
      const snap = JSON.parse(fs.readFileSync(this.snapshotFile, 'utf8'));   // atomic by rename: a bad one stops the start
      for (const [k, v] of Object.entries(snap.props || {})) this.map.set(k, v);
    }
    let buf = Buffer.alloc(0);
    try { buf = fs.readFileSync(this.logFile); } catch (e) { if (e.code !== 'ENOENT') throw e; }
    const lines = [];   // [start, end) of every non-blank line
    for (let pos = 0; pos < buf.length;) {
      let nl = buf.indexOf(10, pos);
      if (nl < 0) nl = buf.length;
      if (buf.toString('utf8', pos, nl).trim()) lines.push([pos, nl]);
      pos = nl + 1;
    }
    let keep = 0;   // bytes of the log that stay
    for (let i = 0; i < lines.length; i++) {
      const [s0, e0] = lines[i];
      let op = null;
      try { op = JSON.parse(buf.toString('utf8', s0, e0)); } catch (e) { /* torn or corrupt */ }
      if (!op || typeof op !== 'object') {
        if (i === lines.length - 1) { this.torn++; break; }   // a crash in the middle of the last write
        throw new Error('the log ' + this.logFile + ' is corrupt before its end (byte ' + s0 + '): not starting');
      }
      this._apply(op, false);
      this.lines++;
      keep = e0 + 1;
    }
    const kept = Buffer.concat([buf.subarray(0, Math.min(keep, buf.length)), keep > buf.length ? Buffer.from([10]) : Buffer.alloc(0)]);
    if (!kept.equals(buf)) fs.writeFileSync(this.logFile, kept, { mode: 0o600 });
    const good = kept.length;
    this.logBytes = good;
    this.fd = fs.openSync(this.logFile, 'a', 0o600);
    if (this.logBytes > 0 && this.logBytes >= this.compactBytes / 4) this.compact();
  }

  _apply(op, notify) {
    const changed = [];
    if (op.r) { for (const k of this.map.keys()) changed.push(k); this.map.clear(); }
    if (op.s) for (const [k, v] of Object.entries(op.s)) { this.map.set(k, v); changed.push(k); }
    if (op.d) for (const k of op.d) { this.map.delete(k); changed.push(k); }
    if (notify) for (const k of changed) this.onChange(k);
  }

  _commit(op) {
    this._apply(op, true);
    if (this.fd === null) return;
    const line = JSON.stringify(op) + '\n';
    fs.writeSync(this.fd, line);
    this.logBytes += Buffer.byteLength(line); this.lines++; this.dirty = true;
  }

  get(k) { const v = this.map.get(k); return v === undefined ? null : v; }
  keys() { return [...this.map.keys()]; }
  all() { return Object.fromEntries(this.map); }
  get size() { return this.map.size; }

  static check(k, v) {
    if (typeof k !== 'string' || !k) throw new Error('Argument cannot be null: key');
    if (Buffer.byteLength(v) > valueMax(k)) throw new Error('Argument too large: value');
  }

  set(k, v) { v = String(v); Store.check(k, v); this._commit({ s: { [k]: v } }); }
  /** one log line: a batch is atomic; replaceAll drops every other key (setProperties(batch, true)) */
  setMany(obj, replaceAll = false) {
    const s = {};
    for (const [k, v] of Object.entries(obj)) { s[k] = String(v); Store.check(k, s[k]); }
    this._commit(replaceAll ? { r: 1, s } : { s });
  }
  del(k) { if (this.map.has(k)) this._commit({ d: [k] }); }
  clear() { this._commit({ r: 1 }); }

  /** fsync what was written since the last call; compacts a long log */
  sync() {
    if (this.fd === null) return;
    if (this.dirty) { fs.fsyncSync(this.fd); this.dirty = false; }
    if (this.logBytes >= this.compactBytes) this.compact();
  }

  compact() {
    if (this.fd === null) return;
    const tmp = this.snapshotFile + '.tmp';
    const out = fs.openSync(tmp, 'w', 0o600);
    try { fs.writeSync(out, JSON.stringify({ v: 1, at: Date.now(), props: this.all() })); fs.fsyncSync(out); } finally { fs.closeSync(out); }
    fs.renameSync(tmp, this.snapshotFile);
    try { const d = fs.openSync(this.dir, 'r'); try { fs.fsyncSync(d); } finally { fs.closeSync(d); } } catch (e) { /* not on Windows */ }
    fs.closeSync(this.fd);
    this.fd = fs.openSync(this.logFile, 'w', 0o600);
    fs.fsyncSync(this.fd);
    this.logBytes = 0; this.lines = 0; this.dirty = false; this.compactions++;
  }

  /** shutdown: everything into the snapshot, files closed */
  close() {
    if (this.fd === null) return;
    this.sync();
    this.compact();
    fs.closeSync(this.fd); this.fd = null;
  }

  /** sha-256 over the sorted (by UTF-8 bytes) "key NUL value LF" lines; tools/api_cutover.py computes the same */
  digest() {
    const h = createHash('sha256');
    const keys = [...this.map.keys()].sort((a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)));
    for (const k of keys) h.update(k + '\0' + this.map.get(k) + '\n');
    return h.digest('hex');
  }
}
