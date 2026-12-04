// Apps Script's services for the server files (server/*.js) on the VM (docs/SERVER.md "The API on the VM"): the same
// files the offline tests load, run in a node:vm context with these shims. PropertiesService is the durable Store,
// CacheService a TTL map, LockService a no-op (the host runs one server call at a time), Utilities the few functions the
// server calls. Utilities.sleep throws (and is counted): the host never lets a server call wait (it runs the long
// polls' loops with a wait of 0 and waits itself, aimon-api.mjs). Node standard library only.
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import vm from 'node:vm';

const ORDER = ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'I18n'];

/** the server files of `dir`, in the order the offline tests load them (unknown ones after, by name); never secret.js */
export function serverFiles(dir) {
  const have = readdirSync(dir).filter(f => f.endsWith('.js') && f !== 'secret.js').map(f => f.slice(0, -3));
  return [...ORDER.filter(f => have.includes(f)), ...have.filter(f => !ORDER.includes(f)).sort()].map(f => f + '.js');
}

export class TtlCache {
  constructor(onKey) { this.m = new Map(); this.onKey = onKey || (() => {}); this.max = 100000; }
  _live(k) { const e = this.m.get(k); if (!e) return null; if (e.exp <= Date.now()) { this.m.delete(k); return null; } return e; }
  get(k) { const e = this._live(k); return e ? e.v : null; }
  put(k, v, ttl) {
    v = String(v);
    if (v.length > 100000) throw new Error('Argument too large: value');
    if (this.m.size >= this.max) this.sweep(true);
    this.m.set(k, { v, exp: Date.now() + 1000 * Math.min(Math.max(Number(ttl) || 600, 1), 21600) });
    this.onKey(k);
  }
  remove(k) { this.m.delete(k); this.onKey(k); }
  sweep(force) {
    const now = Date.now();
    for (const [k, e] of this.m) if (e.exp <= now) this.m.delete(k);
    if (force && this.m.size >= this.max) for (const k of [...this.m.keys()].slice(0, this.max >> 2)) this.m.delete(k);
  }
  get size() { return this.m.size; }
}

const pad = n => String(n).padStart(2, '0');
function formatDate(d, zone, fmt) {
  const p = {};
  for (const x of new Intl.DateTimeFormat('en-GB', { timeZone: zone, hourCycle: 'h23', year: 'numeric', month: '2-digit',
    day: '2-digit', hour: '2-digit', minute: '2-digit', second: '2-digit' }).formatToParts(d)) p[x.type] = x.value;
  return String(fmt).replace(/yyyy|MM|dd|HH|mm|ss/g, t => ({ yyyy: p.year, MM: p.month, dd: p.day, HH: p.hour, mm: p.minute, ss: p.second })[t]);
}

const bytes = (text) => Buffer.isBuffer(text) ? text : Array.isArray(text) ? Buffer.from(text.map(b => b & 255)) : Buffer.from(String(text), 'utf8');
const signed = buf => [...buf].map(b => (b > 127 ? b - 256 : b));   // Apps Script returns signed bytes

/**
 * Builds the context and loads the files. `store` is a Store; `secretCode` the text of secret.js (LOGIN_SECRET,
 * ADMIN_HASHES, BACKUP_SECRET, CONTACT_EMAIL); `onKey(k)` hears every cache key put or removed (the host wakes waits).
 */
export function createGasEnv({ store, serverDir, secretCode, cache, onKey, sleep = 'throw' }) {
  cache = cache || new TtlCache(onKey);
  const stats = { sleeps: 0 };
  const props = {
    getProperty: k => store.get(String(k)),
    setProperty: (k, v) => store.set(String(k), v),
    setProperties: (batch, deleteAll) => store.setMany(batch, !!deleteAll),
    deleteProperty: k => { store.del(String(k)); },
    deleteAllProperties: () => store.clear(),
    getKeys: () => store.keys(),
    getProperties: () => store.all()
  };
  const output = text => ({
    text: String(text), mime: null,
    setMimeType(m) { this.mime = m; return this; }, getContent() { return this.text; }, getMimeType() { return this.mime; }
  });
  const ctx = vm.createContext({
    PropertiesService: { getScriptProperties: () => props },
    LockService: { getScriptLock: () => ({ tryLock: () => true, releaseLock() {}, waitLock() {}, hasLock: () => true }) },
    CacheService: { getScriptCache: () => ({
      get: k => cache.get(k), put: (k, v, t) => cache.put(k, v, t), remove: k => cache.remove(k),
      getAll: keys => Object.fromEntries(keys.filter(k => cache.get(k) !== null).map(k => [k, cache.get(k)])),
      putAll: (values, t) => Object.entries(values).forEach(([k, v]) => cache.put(k, v, t)),
      removeAll: keys => keys.forEach(k => cache.remove(k))
    }) },
    Utilities: {
      DigestAlgorithm: { SHA_256: 'sha256' }, Charset: { UTF_8: 'utf8' },
      computeDigest: (algo, data) => signed(createHash(algo).update(bytes(data)).digest()),
      computeHmacSha256Signature: (data, key) => signed(createHmac('sha256', bytes(key)).update(bytes(data)).digest()),
      formatDate,
      newBlob: data => ({ getBytes: () => signed(bytes(data)) }),
      getUuid: () => randomUUID(),
      base64Encode: data => bytes(data).toString('base64'),
      base64Decode: s => signed(Buffer.from(String(s), 'base64')),
      // a server call must not wait here: it would block every device. The host runs the long polls' loops with a wait of 0
      // (aimon-api.mjs); a new loop with Utilities.sleep fails loudly instead of freezing the process. `block` (the offline
      // reference in tools/api_vm_test.mjs, one call at a time) sleeps for real.
      sleep: ms => {
        stats.sleeps++;
        if (sleep === 'block') { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, Math.max(0, Number(ms) || 0)); return; }
        throw new Error('internal: Utilities.sleep on the VM host: wait in aimon-api.mjs instead');
      }
    },
    ContentService: { MimeType: { TEXT: 'text/plain', JSON: 'application/json' }, createTextOutput: output },
    HtmlService: {
      XFrameOptionsMode: { DEFAULT: 'DEFAULT' },
      createTemplateFromFile: () => { throw new Error('not_found: the page is served by the web host'); }
    }
  });
  if (secretCode) vm.runInContext(secretCode, ctx, { filename: 'secret.js' });
  for (const f of serverFiles(serverDir)) vm.runInContext(readFileSync(join(serverDir, f), 'utf8'), ctx, { filename: f });
  return { ctx, cache, props, stats };
}
