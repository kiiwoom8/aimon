// Offline test of server/Engage.js (docs/SERVER.md "Achievements and the first-run tour"): achievements computed from the
// server's own data and paid through the ledger once, the tour's done mark kept per account, and the removed 집중
// (focus sessions, 2026-12-04): its calls are gone, its stored traces are ignored. Loads every server file in one
// context, like the other offline tests. In-memory storage and a fake clock; no live server is touched.
//
//     node tools/engage_test.mjs
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const clock = { t: Date.UTC(2026, 11, 4, 3, 0, 0) };   // 2026-12-04 12:00 Korea time
class FakeDate extends Date {
  constructor(...a) { if (a.length) super(...a); else super(clock.t); }
  static now() { return clock.t; }
}
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => data.set(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
let uuidN = 0;
const env = vm.createContext({
  Date: FakeDate, ADMIN_HASHES: [],
  ContentService: { MimeType: { JSON: 'json' }, createTextOutput: text => ({ setMimeType() { return this; }, getContent: () => text }) },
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
    getUuid: () => createHash('sha1').update('e' + (uuidN++)).digest('hex').replace(/^(.{8})(.{4})(.{4})(.{4})(.{12}).*$/, '$1-$2-$3-$4-$5'),
    formatDate: (d, tz, fmt) => new Date(d.getTime() + 9 * 3600e3).toISOString().slice(0, 10),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}
  }
});
// every server file, in one scope (appsscript.json is not code)
const files = readdirSync(new URL('../server/', import.meta.url)).filter(f => f.endsWith('.js') && f !== 'secret.js');
assert.ok(files.includes('Engage.js'), 'server/Engage.js is missing');
for (const f of files) vm.runInContext(readFileSync(new URL('../server/' + f, import.meta.url), 'utf8'), env);

const json = x => x === undefined ? undefined : JSON.parse(JSON.stringify(x));
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(json(a), json(b), msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const fails = (fn, re, msg) => {
  let err = null;
  try { fn(); } catch (e) { err = e; }
  assert.ok(err && re.test(String(err.message)), (msg || '') + ' expected /' + re + '/ got ' + (err && err.message));
  checks++;
};
const MIN = 60e3, DAY = 86400e3;

let n = 0;
function account() {
  const aid = 'acct-eng' + (++n);
  env.write_('a:' + aid, { email: aid + '@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
  const me = { account: aid, device: 'pc:1', kind: 'pc', name: 'PC' }, phone = { account: aid, device: 'android:1', kind: 'android', name: 'Phone' };
  return { aid, me, phone, token: env.newWebSession_(aid) };
}
const API = (a, fn, ...args) => json(env.API_[fn](a.me, ...args));
const web = (a, fn, ...args) => json(env.WEB_[fn](a.token, args));
const st = a => web(a, 'status');
const has = (a, id) => st(a).engage.achv.list.find(x => x.id === id);
const bank = a => env.petExp_(env.findPet_(env.aimonsOf_(a.aid), 'a1'), 0);

// ---------------------------------------------------------------- 1. defaults, and what was removed with 집중
{
  const a = account(), s = st(a);
  ok(s.engage.focus === undefined, 'no focus in the status');
  eq(Object.keys(s.engage).sort(), ['achv', 'tour'], 'the engagement view');
  eq(s.engage.tour, { web: 0, hint: 0 }, 'tour not done');
  eq(s.engage.achv.list.length, 14, 'fourteen achievements');
  for (const x of s.engage.achv.list) ok(x.id && x.name && x.desc && x.icon && x.coins > 0, 'achievement ' + x.id + ' is complete');
  for (const id of ['focus1', 'focus10', 'streak3', 'streak7']) ok(!has(a, id), id + ' is gone');
  eq(new Set(s.engage.achv.list.map(x => x.id)).size, s.engage.achv.list.length, 'ids are unique');
  // old clients still call the removed functions: a normal error answer, never a crash
  for (const fn of ['focusStart', 'focusStop', 'focusDone']) {
    ok(!(fn in env.API_) && !(fn in env.WEB_), fn + ' is gone from both APIs');
    const r = JSON.parse(env.doPost({ postData: { contents: JSON.stringify({ fn, args: [], t: 'nope' }) } }).getContent());
    ok(r.ok === false && /^not_found:/.test(r.error), fn + ' answers not_found');
    const w = env.webApi(a.token, fn, []);
    ok(w.ok === false && typeof w.error === 'string', 'the page API refuses ' + fn);
  }
  ok(!('focus' in env.petSettings_(a.aid)), 'focus is no pet setting');
  ok(!env.webApi(a.token, 'setPet', [{ focus: 25 }]).ok, 'the page refuses the focus setting');
  // a PC from before puts the pet document with `focus`: accepted, the key dropped
  env.API_.put(a.me, 'pet', { roam: 0, play: 1, focus: 50, by: 'PC' });
  eq(env.API_.get(a.me, 'pet').value.focus, undefined, 'focus not kept');
  eq(st(a).petSettings.roam, 0, 'the rest of the document stays');
  // `focus` is no server document any more: a client may keep one of its own, the account's achievements are untouched
  eq(env.API_.put(a.me, 'focus', { total: 1 }).stored, true, 'an old focus document is just a client document');
  eq(st(a).engage.achv.list.filter(x => x.at > 0).map(x => x.id), ['devices2'], 'and earns nothing');
}

// ---------------------------------------------------------------- 4. achievements: computed, paid once, shown once
{
  clock.t = Date.UTC(2026, 11, 4, 3, 0, 0);
  const a = account();
  let s = st(a);
  ok(has(a, 'devices2').at > 0, 'a PC and a phone on one account');
  ok(!has(a, 'battle1').at && !has(a, 'meal1').at, 'nothing else yet');
  const coins0 = env.walletOf_(a.aid).coins;
  eq(coins0, env.ACHV_.find(x => x.id === 'devices2').coins, 'the coins went through the wallet');
  eq(env.ledgerCheck_(a.aid).ok, true, 'the ledger chains');
  eq(s.engage.achv.pending, ['devices2'], 'earned and not yet shown on a device');
  // a device asks what to show, shows it and says so
  const pend = API(a, 'achvPending');
  eq(pend.items.map(x => x.id), ['devices2'], 'the card to show');
  ok(pend.items[0].name && pend.items[0].coins > 0, 'with its text');
  eq(API(a, 'achvSeen', ['devices2']).pending, [], 'shown');
  eq(API(a, 'achvPending').items, [], 'nothing left to show');
  eq(st(a).engage.achv.pending, [], 'no longer pending');
  // paid once
  for (let i = 0; i < 3; i++) { cache.clear(); st(a); }
  eq(env.walletOf_(a.aid).coins, coins0, 'not paid twice');
  // an account document from before 2026-12-04 still holds a removed 집중 achievement: skipped silently everywhere
  {
    const raw = env.docValue_(a.aid, 'achv');
    raw.list.focus1 = clock.t; raw.list.streak7 = clock.t; raw.pending.push('focus1', 'streak7');
    env.commit_(a.aid, null, [], { achv: raw }, 'test');
    eq(API(a, 'achvPending'), { items: [], more: 0 }, 'a removed achievement is not shown');
    eq(st(a).engage.achv.pending, [], 'not pending');
    ok(!has(a, 'focus1') && !has(a, 'streak7'), 'not in the list');
    eq(API(a, 'achvSeen', ['focus1']).pending, [], 'seen without an error');
    eq(env.walletOf_(a.aid).coins, coins0, 'no coins for it');
  }
  // a battle and a meal
  env.commit_(a.aid, null, [], { stats: { str: 30, vit: 12 } }, 'test');
  env.write_(env.docKey_(a.aid, 'presence'), Object.assign(env.presence_(a.aid), { exp: 3200 }));
  clock.t += 20 * MIN;
  const b = API(a, 'battle', 'a1', 'engage-req-0001');
  ok(b.result, 'battle ran');
  ok(has(a, 'battle1').at > 0, 'first battle');
  eq(!!has(a, 'win1').at, b.won, 'first win only when won');
  ok(has(a, 'level5').at > 0, 'level 5 from exp');
  // meals
  const w = env.walletOf_(a.aid), inv = { items: { food: 40 } };
  env.commit_(a.aid, null, [], { inventory: inv }, 'test');
  ok(!has(a, 'meal1').at, 'no meal yet');
  API(a, 'feed', 'a1');
  ok(has(a, 'meal1').at > 0, 'first meal');
  // module: calendar on
  ok(!has(a, 'module').at, 'no module yet');
  web(a, 'setModules', { weather: 1 });
  ok(has(a, 'module').at > 0, 'a module switched on');
  // shop
  ok(!has(a, 'shop1').at, 'nothing bought');
  const w2 = env.walletOf_(a.aid); w2.bought = 1; env.commit_(a.aid, w2, [], {}, 'test');
  cache.clear(); st(a);
  ok(has(a, 'shop1').at > 0, 'a purchase');
  // a degeneration that ended
  const doc = env.aimonsOf_(a.aid), p = doc.list[0];
  ok(!has(a, 'back').at, 'not back yet');
  p.back = 1; env.commit_(a.aid, null, [], { aimons: doc }, 'test');
  cache.clear(); st(a);
  ok(has(a, 'back').at > 0, 'back from degeneration');
  eq(env.ledgerCheck_(a.aid).ok, true, 'the ledger still chains after every award');
  // egg -> hatch -> evolve
  const doc2 = env.aimonsOf_(a.aid);
  doc2.list.push({ id: 'a2', line: 'nyamo', start: 0, bank: 0, since: null, born: clock.t });
  doc2.n = 2; env.commit_(a.aid, null, [], { aimons: doc2 }, 'test');
  cache.clear(); st(a);
  ok(!has(a, 'hatch').at, 'an egg is not a hatch');
  doc2.list[1].bank = 40; env.commit_(a.aid, null, [], { aimons: doc2 }, 'test');
  cache.clear(); st(a);
  ok(has(a, 'hatch').at > 0, 'the egg hatched');
  ok(!has(a, 'evolve').at, 'a baby has not evolved');
  doc2.list[1].bank = 3200; env.commit_(a.aid, null, [], { aimons: doc2 }, 'test');
  cache.clear(); st(a);
  ok(has(a, 'evolve').at > 0, 'the baby became the partner');
  // the list the page gets: earned ones carry a time
  const earned = st(a).engage.achv.list.filter(x => x.at > 0).length;
  ok(earned >= 10, 'many earned: ' + earned);
  // the throttle: a status within the minute does not re-run the check (force does)
  cache.clear(); st(a);
  const seq = env.seq_(a.aid);
  for (let i = 0; i < 5; i++) st(a);
  eq(env.seq_(a.aid), seq, 'a read with nothing new writes nothing');
}

// ---------------------------------------------------------------- 5. the first-run tour: once per account
{
  const a = account();
  eq(st(a).engage.tour, { web: 0, hint: 0 });
  let s = web(a, 'tourDone', 'web');
  ok(s.engage.tour.web > 0 && s.engage.tour.hint === 0, 'the page tour is done');
  const first = s.engage.tour.web;
  clock.t += 5 * MIN;
  eq(web(a, 'tourDone', 'web').engage.tour.web, first, 'the first time stays');
  const t = API(a, 'tourDone', 'hint');
  ok(t.hint > 0 && t.web === first, 'a device marks the hint card');
  eq(env.API_.get(a.phone, 'tour').value.hint, t.hint, 'the other device reads it through get');
  fails(() => env.API_.tourDone(a.me, 'other'), /invalid_argument/, 'an unknown tour');
  fails(() => env.API_.tourDone(a.me, ''), /invalid_argument/, 'an empty tour');
  eq(st(a).engage.tour.hint, t.hint, 'the hint stays done');
  // clients cannot write these documents
  for (const path of ['achv', 'tour']) fails(() => env.API_.put(a.me, path, { total: 99 }), /server only/, 'put ' + path);
}

console.log('engage test: ' + checks + ' checks passed');
