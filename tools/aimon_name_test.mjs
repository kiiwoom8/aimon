// Offline test of pet naming in server/Code.js (docs/SERVER.md "Aimons" and "Shop"): a name at an egg purchase, at an
// admin add, the free first naming, and the 이름 변경권 (rename) item. In-memory storage; no live server is touched.
//
//     node tools/aimon_name_test.mjs
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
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
const email = 'kim@example.com';
const env = vm.createContext({
  Date: FakeDate,
  ADMIN_HASHES: [createHash('sha256').update(email).digest('hex')],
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
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);

const account = 'acct-name';
env.write_('a:' + account, { email, devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const api = (fn, ...args) => { for (const k of [...cache.keys()]) if (k.startsWith('rl:')) cache.delete(k); return JSON.parse(JSON.stringify(env.API_[fn](me, ...args))); };   // the rate limits are tested in pvp_test.mjs
const fails = (fn, re, ...args) => { for (const k of [...cache.keys()]) if (k.startsWith('rl:')) cache.delete(k); assert.throws(() => env.API_[fn](me, ...args), re); };
let checks = 0;
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const eq = (a, b, msg) => { assert.equal(a, b, msg); checks++; };

const w = env.walletOf_(account);
const entry = env.entry_(w, "grant", 200, { note: "test" });   // a balance needs its ledger entry (the ledger check)
w.granted += 200;
env.commit_(account, w, [entry], {}, "test");
const coins = () => api('shop').coins;
const item = (v, id) => v.items.find(i => i.id === id);
let n = 0;
const req = () => 'req-name-' + (++n) + '-xxxxxxxx';

// default pet: Nyamo, unnamed
let v = api('aimons');
eq(v.list.length, 1); eq(v.list[0].displayName, '냐모'); eq(v.list[0].name, '');

// shop listing: rename can be bought with coins and a pet; no opts needed
v = api('shop');
eq(item(v, 'rename').can, true, 'rename not listed as buyable'); eq(item(v, 'rename').price, 20); eq(v.catalog, 6);

// an egg bought with a name
let r = req();
v = api('buy', 'egg-dambi', r, 60, { name: '  마루   콩 ' });
eq(v.bought, 'egg-dambi'); eq(v.coins, 140);
v = api('aimons');
let egg = v.list.find(p => p.id === v.active);
eq(egg.line, 'dambi'); eq(egg.name, '마루 콩'); eq(egg.displayName, '마루 콩');
ok(env.aimonsOf_(account).list.find(p => p.id === v.active).named === true, 'named flag missing');
eq(env.activePet_(account).name, '마루 콩');

// the same request id answers repeat, no charge, even with a bad name now
v = api('buy', 'egg-dambi', r, 60, { name: 'x'.repeat(40) });
eq(v.repeat, true); eq(coins(), 140);

// invalid names refuse the whole purchase before any charge
fails('buy', /invalid_argument: 이름은 1~12자/, 'egg-nyamo', req(), 60, { name: '가나다라마바사아자차카타파' });
fails('buy', /invalid_argument: 이름은 1~12자/, 'egg-nyamo', req(), 60, { name: 'ab\u0007c' });
eq(coins(), 140); eq(api('aimons').list.length, 2);
// an empty name is just unnamed; 12 code points (emoji) are fine
v = api('buy', 'egg-nyamo', req(), 60, { name: '   ' });
eq(v.coins, 80);
let p3 = api('aimons').list.find(p => p.id === api('aimons').active);
eq(p3.name, ''); eq(p3.displayName, '냐모 알');
eq(env.activePet_(account).name, '냐모 알');

// admin add with a name
v = api('adminAdd', 'dambi', 'dambi', '<b>담비</b>');
let added = v.list.find(p => p.id === v.active);
eq(added.name, '<b>담비</b>'); eq(added.form, 'dambi');
fails('adminAdd', /invalid_argument: 이름은 1~12자/, 'dambi', '', 'y'.repeat(13));

// free first naming works once
const unnamed = v.list.find(p => p.id !== added.id && !p.name);
v = api('name', unnamed.id, '  첫째 ');
eq(v.list.find(p => p.id === unnamed.id).name, '첫째');
fails('name', /이름 변경권/, unnamed.id, '둘째');
fails('name', /not_found/, 'a99', '이름');
fails('name', /invalid_argument: 이름은 1~12자/, v.list[0].id, '');

// the rename item: charges 20 and renames
const target = v.list[0].id;
const before = coins();
v = api('buy', 'rename', req(), 20, { pet: target, name: '새이름' });
eq(v.coins, before - 20); eq(api('aimons').list.find(p => p.id === target).name, '새이름');
// same name: refused, no charge
fails('buy', /지금 이름과 같아요/, 'rename', req(), 20, { pet: target, name: '새이름' });
eq(coins(), before - 20);
// not an owned pet, no pet, bad name
fails('buy', /그런 아이몬이 없어요/, 'rename', req(), 20, { pet: 'a999', name: '아무개' });
fails('buy', /바꿀 아이몬을 골라/, 'rename', req(), 20, { name: '아무개' });
fails('buy', /invalid_argument: 이름은 1~12자/, 'rename', req(), 20, { pet: target, name: '' });
eq(coins(), before - 20);
// a rename of a never-named pet by purchase also marks it named
const other = api('aimons').list.find(p => !p.name && p.id !== target);
if (other) { api('buy', 'rename', req(), 20, { pet: other.id, name: '다른이' }); fails('name', /이름 변경권/, other.id, '또'); }
// rename repeat
r = req();
const c0 = coins();
api('buy', 'rename', r, 20, { pet: target, name: '반복' });
v = api('buy', 'rename', r, 20, { pet: target, name: '반복' });
eq(v.repeat, true); eq(coins(), c0 - 20);

console.log('aimon name test: ' + checks + ' checks passed');
