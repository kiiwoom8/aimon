// Offline test of the presence handoff in server/Code.js (docs/SERVER.md "Presence"): park and wake, the fast switch
// between a PC that sleeps and a phone that wakes (Kim 2026-12-02). Runs the Apps Script code against in-memory
// storage; no account or live server is touched.
//
//     node tools/presence_test.mjs
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const data = new Map(), cache = new Map();
let clock = 1_800_000_000_000;
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => data.set(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()]
};
class FakeDate extends Date { static now() { return clock; } }
const env = vm.createContext({
  Date: FakeDate,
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
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}, getUuid: () => randomUUID()
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);

const account = 'acct-test';
env.write_('a:' + account, { email: 'kim@example.com', devs: {
  'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
const pc = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const phone = { account, device: 'android:1', kind: 'android', name: 'Phone' };
const api = (me, fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](me, ...args)));
const tick = ms => { clock += ms; };

// The PC takes her and shows her.
let d = api(pc, 'claim', 'first', '');
assert.equal(d.owner, 'pc:1'); assert.equal(d.clear, true); assert.equal(d.parked, false);
tick(10_000); api(pc, 'renew', d.seq, '{"x":1}', 10_000);

// The phone's screen turns on while the PC is in use: `wake` must not take her.
d = api(phone, 'claim', 'wake', '');
assert.equal(d.owner, 'pc:1', 'wake took her from a PC with a live lease');

// The PC goes to sleep: it parks her. The phone's screen turns on: she is the phone's at once, clear.
tick(5_000);
d = api(pc, 'park', '{"x":2}', 5_000);
assert.equal(d.parked, true); assert.ok(d.lease <= d.now);
tick(800);
d = api(phone, 'claim', 'wake', '');
assert.equal(d.owner, 'android:1'); assert.equal(d.clear, true, 'the phone had to wait for a parked PC');
assert.equal(d.parked, false); assert.deepEqual(d.state, { x: 2 }, 'the parked state did not carry over');
// a renew from the parked PC is refused; the phone keeps her
d = api(pc, 'renew', d.seq, '', 0);
assert.equal(d.owner, 'android:1');

// The phone screen turns off: it parks; the PC wakes and claims (resume): hers at once, clear.
tick(30_000);
d = api(phone, 'park', '{"x":3}', 30_000);
assert.equal(d.parked, true);
assert.equal(api(phone, 'renew', d.seq, '', 0).parked, true, 'a renew un-parked her');
tick(500);
d = api(pc, 'claim', 'input', '');
assert.equal(d.owner, 'pc:1'); assert.equal(d.clear, true);

// The holder that parked her takes her back by claiming again (PC unlock while nobody else claimed).
d = api(pc, 'park', '', 0);
assert.equal(d.parked, true);
tick(60_000);
d = api(pc, 'claim', 'unlock', '');
assert.equal(d.owner, 'pc:1'); assert.equal(d.parked, false); assert.ok(d.lease > d.now);

// Without a park (a PC that slept before its park got out), an unlock claim still waits for its lease, as before.
tick(1_000); api(pc, 'renew', d.seq, '', 1_000);
d = api(phone, 'claim', 'wake', '');
assert.equal(d.owner, 'pc:1');
d = api(phone, 'claim', 'unlock', '');
assert.equal(d.owner, 'android:1'); assert.equal(d.clear, false); assert.equal(d.from, 'pc:1');
tick(66_000);
assert.equal(api(phone, 'presence').clear, true, 'the lapsed PC lease never cleared');
console.log('PASS  presence: park hands her on at once, wake never takes her from a live holder, parked renews refused');

// The relay channel (docs/SERVER.md "Relay"): one random secret per account, made on first use, the same on every
// device (`whoami`) and on the web page's `status`, with the presence seq the page puts in its relay summon.
const who1 = api(pc, 'whoami'), who2 = api(phone, 'whoami');
assert.match(who1.relay, /^[0-9a-f]{64}$/);
assert.equal(who2.relay, who1.relay, 'the devices of one account share the relay channel');
assert.equal(api(pc, 'whoami').relay, who1.relay, 'the channel changed between calls');
const st = JSON.parse(JSON.stringify(env.status_(account)));
assert.equal(st.relay, who1.relay);
assert.equal(typeof st.presence.seq, 'number'); assert.equal(st.presence.seq, api(pc, 'presence').seq);
env.write_('a:other', { email: 'o@example.com', devs: { 'pc:9': { kind: 'pc', name: 'PC' } } });
assert.notEqual(env.relaySecret_('other'), who1.relay, 'two accounts share a relay channel');
console.log('PASS  relay: a 64-hex channel per account, shared by its devices and the web status, status carries the presence seq');
