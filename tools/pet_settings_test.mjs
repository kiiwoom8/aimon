// Offline test of the web page's pet settings in server/Code.js (docs/SERVER.md "pet" and the web API): `status`
// carries `petSettings` with the defaults, `setPet` writes only the keys it is given into the `pet` document (a PC's
// own keys stay), checks each value, and bumps the account so every device's long poll hears it. In-memory storage;
// no live server is touched.
//
//     node tools/pet_settings_test.mjs
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => data.set(k, v)),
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
for (const file of ['Code', 'Community'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);

const account = 'acct-pet';
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const token = env.newWebSession_(account);
const web = (fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](token, args)));
const page = (fn, ...args) => env.webApi(token, fn, args);   // the page's own entry: {ok, v} or {ok: false, error}
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };

// no document yet: the defaults
eq(web('status').petSettings, { size: 3, roam: 1, play: 1 }, 'defaults');

// a PC wrote its switches (zsync.c put): the page shows roam/play from it, size still the default
env.API_.put(me, 'pet', { roam: 0, play: 1, smooth: 1, react: 1, animate: -1, shift_tap: 1, by: 'PC' });
eq(web('status').petSettings, { size: 3, roam: 0, play: 1 }, 'from the PC document');

// setPet size: only that key changes, the PC's keys stay, the account is bumped (devices hear it)
const seqBefore = env.seq_(account);
let s = web('setPet', { size: 5 });
eq(s.petSettings.size, 5, 'size set');
const doc = env.read_(env.docKey_(account, 'pet'));
eq(doc.value.size, 5); eq(doc.value.smooth, 1); eq(doc.value.animate, -1); eq(doc.value.roam, 0); eq(doc.value.by, 'web');
ok(env.seq_(account) > seqBefore, 'the account was not bumped');
ok(doc.seq > 0, 'the document has no seq');

// roam and play from the page
s = web('setPet', { roam: 1, play: 0 });
eq(s.petSettings, { size: 5, roam: 1, play: 0 });

// bad values and keys are refused and change nothing
for (const bad of [{ size: 0 }, { size: 6 }, { size: 'big' }, { roam: 2 }, { smooth: 0 }, {}]) {
  const r = page('setPet', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}
eq(web('status').petSettings, { size: 5, roam: 1, play: 0 }, 'a refusal changed something');

// a device's long poll sees the document with size
const w = env.API_.wait(me, 0, 0);
eq(w.docs.pet.value.size, 5, 'wait does not carry size');

console.log('pet settings test: ' + checks + ' checks passed');
