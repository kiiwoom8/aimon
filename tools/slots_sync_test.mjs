// Offline test of how a PC sync deletes a shortcut (HISTORY 339): its put of `slots` must carry the seq of the get it merged,
// or the server treats it as blind and deletes nothing (server/Links.js linksFromSlotsPut_) and the shortcut comes back.
//
//     node tools/slots_sync_test.mjs
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { Store } from '../web/api/store.mjs';

const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { Store.check(k, String(v)); data.set(k, v); },   // the VM's own size rule per key
  setProperties: batch => { Object.entries(batch).forEach(([k, v]) => Store.check(k, String(v))); Object.entries(batch).forEach(([k, v]) => data.set(k, v)); },   // atomic: a refused value writes none
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
const env = vm.createContext({
  ADMIN_HASHES: [],
  PropertiesService: { getScriptProperties: () => props },
  LockService: { getScriptLock: () => ({ tryLock: () => true, releaseLock() {} }) },
  CacheService: { getScriptCache: () => ({
    get: k => cache.get(k) ?? null, put: (k, v) => cache.set(k, v), remove: k => cache.delete(k),
    getAll: keys => Object.fromEntries(keys.filter(k => cache.has(k)).map(k => [k, cache.get(k)])),
    putAll: values => Object.entries(values).forEach(([k, v]) => cache.set(k, v))
  }) },
  Utilities: {
    DigestAlgorithm: { SHA_256: 'sha256' }, Charset: { UTF_8: 'utf8' },
    computeDigest: (algo, text) => [...createHash(algo).update(text).digest()],
    getUuid: () => randomUUID(),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);


const account = 'acct-links';
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const token = env.newWebSession_(account);
const web = (fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](token, args)));
const page = (fn, ...args) => env.webApi(token, fn, args);
const api = (fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](me, ...args)));
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const phone = { account, device: 'android:1', kind: 'android', name: 'Phone' };
const apiAs = (who, fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](who, ...args)));
const pc = (fn, ...args) => apiAs(me, fn, ...args);
const ph = (fn, ...args) => apiAs(phone, fn, ...args);
const err = (f) => { try { f(); } catch (e) { return String(e.message); } return null; };
let rq = 0;
const req = () => 'req-' + String(++rq).padStart(8, '0');
const dev = (who) => who === phone ? ph : pc;
const readDoc = (name) => env.read_(env.docKey_(account, name));


const base = {};
for (let i = 1; i <= 5; i++) base[i] = `Site ${i} | https://example.com/${i}`;
base[3] = '특이점이온다 | https://singularity.example/';
env.write_(env.docKey_(account, 'slots'), { seq: env.bump_(account), value: { slots: base, updated: 1, by: 'web', v: 3 }, at: 1, by: 'web' });
const got = () => pc('get', 'slots');
const keep = (v, drop) => { const s = { ...v.slots }; delete s[drop]; return { slots: s, updated: 2, by: 'PC', v: 3 }; };
const names = () => Object.values(readDoc('slots').value.slots).map(l => l.split(' |')[0]);
const find = (v) => Object.keys(v.slots).find(x => v.slots[x].startsWith('특이점이온다'));

// the old PC: no base number. The deletion is ignored and the next sync takes the shortcut back
let g = got();
pc('put', 'slots', keep(g.value, find(g.value)));
ok(names().includes('특이점이온다'), 'a put without the base number deletes nothing (why the PC must send it)');

// the PC since HISTORY 339: the seq of its get goes with the put
g = got();
let r = pc('put', 'slots', keep(g.value, find(g.value)), g.seq);
ok(r.stored === true, 'stored with the base number');
ok(!names().includes('특이점이온다'), 'the shortcut is deleted');
eq(names().length, 4, 'and the others stay');

// a second device wrote meanwhile: the PC's put is refused and nothing of it is kept
g = got();
ph('put', 'slots', { slots: { ...g.value.slots, 9: 'Phone new | https://phone.example/' }, updated: 3, by: 'Phone', v: 3 }, g.seq);
r = pc('put', 'slots', keep(g.value, Object.keys(g.value.slots)[0]), g.seq);
ok(r.stored === false, 'a stale base number is refused');
ok(names().includes('Phone new') && names().length === 5, 'the phone shortcut and the rest are untouched');

// pet (HISTORY 340): the web page turns a switch on after the PC's get; the PC's put with that get's seq is refused, the switch stays
g = pc('get', 'pet');
ph('put', 'pet', { ...(g.value || {}), roam: 1, by: 'Phone' }, g.seq);
r = pc('put', 'pet', { ...(g.value || {}), roam: 0, by: 'PC' }, g.seq);
ok(r.stored === false && readDoc('pet').value.roam === 1, 'a PC pet put with a stale base number keeps the switch another device set');

// the PC's worker sends it (the client half of the fix)
const c = readFileSync(new URL('../zsync.c', import.meta.url), 'utf8');
ok(/buf_str\(body, base_seq\)/.test(c) && (c.match(/base_seq_of\(v, base_seq/g) || []).length === 3 && (c.match(/put_tail\(&body, base_seq\)/g) || []).length === 3,
   'zsync.c puts slots, pet and modules with the seq of their get (HISTORY 339, 340)');
ok((c.match(/put_stale\(v\)/g) || []).length === 3 && /j->retry = TRUE/.test(c), 'zsync.c merges again on stored:false for all three, never overwrites');
console.log(`slots_sync_test: ${checks} checks passed`);
