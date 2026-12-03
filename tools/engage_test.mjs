// Offline test of server/Engage.js (docs/SERVER.md "Focus, achievements and the first-run tour"): focus sessions the server
// times itself (a start of its own per device, the length must have passed, exp capped per Korean day, a streak of
// consecutive Korean days, leaving early costs nothing), achievements computed from the server's own data and paid
// through the ledger once, and the tour's done mark kept per account. Loads every server file in one context, like
// the other offline tests. In-memory storage and a fake clock; no live server is touched.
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

// ---------------------------------------------------------------- 1. defaults and the setting
{
  const a = account(), s = st(a);
  eq(s.engage.focus.len, 25, 'default length');
  eq([s.engage.focus.streak, s.engage.focus.todayMin, s.engage.focus.total], [0, 0, 0], 'nothing focused yet');
  eq(s.engage.tour, { web: 0, hint: 0 }, 'tour not done');
  ok(s.engage.achv.list.length >= 15, 'about fifteen achievements');
  for (const x of s.engage.achv.list) ok(x.id && x.name && x.desc && x.icon && x.coins > 0, 'achievement ' + x.id + ' is complete');
  eq(new Set(s.engage.achv.list.map(x => x.id)).size, s.engage.achv.list.length, 'ids are unique');
  for (const v of [15, 25, 50]) eq(web(a, 'setPet', { focus: v }).petSettings.focus, v, 'length ' + v);
  for (const v of [0, 10, 30, 60, '', 'abc', 25.5, null]) fails(() => env.WEB_.setPet(a.token, [{ focus: v }]), /invalid_argument/, 'length ' + v);
  eq(st(a).petSettings.focus, 50, 'a refusal changed nothing');
  web(a, 'setPet', { focus: 25 });
  // a device may put the pet document with its own keys: the length stays valid or defaults
  env.API_.put(a.me, 'pet', { roam: 1, play: 1, focus: 99 });
  eq(st(a).petSettings.focus, 25, 'an out-of-range stored length reads as the default');
  // a PC from before 집중 puts the pet document without `focus`: the length the page set stays
  web(a, 'setPet', { focus: 50 });
  env.API_.put(a.me, 'pet', { roam: 0, play: 1, smooth: 1, react: 1, animate: -1, shift_tap: 1, sound: 0, accent: 0, tsize: 0, by: 'PC' });
  eq(st(a).petSettings.focus, 50, 'an old PC did not wipe the length');
  env.API_.put(a.me, 'pet', { roam: 0, focus: 15, by: 'PC' });
  eq(st(a).petSettings.focus, 15, 'a PC that knows the key sets it');
  web(a, 'setPet', { focus: 25 });
}

// ---------------------------------------------------------------- 2. a focus session, the server's own clock
{
  const a = account();
  fails(() => env.API_.focusDone(a.me), /not_found/, 'done without a start');
  const r = API(a, 'focusStart');
  eq([r.started, r.len], [true, 25], 'start');
  fails(() => env.API_.focusDone(a.me), /invalid_argument/, 'done at once');
  clock.t += 24 * MIN;
  fails(() => env.API_.focusDone(a.me), /invalid_argument/, 'done after 24 minutes of a 25-minute session');
  fails(() => env.API_.focusDone(a.phone), /not_found/, 'another device has no start of its own');
  clock.t += 1 * MIN;
  const exp0 = bank(a);
  const d = API(a, 'focusDone', 999999, { exp: 5000 });   // anything a client sends along is ignored
  eq([d.min, d.exp, d.streak, d.todayMin], [25, 10, 1, 25], 'a finished session');
  ok(/25분/.test(d.text) && /\+10/.test(d.text), 'the note text');
  eq(bank(a) - exp0, 10, 'exp went to the active pet');
  fails(() => env.API_.focusDone(a.me), /not_found/, 'a start is used once');
  // the length is the one at the start: changing the setting later does not shorten a running session
  API(a, 'focusStart');
  web(a, 'setPet', { focus: 15 });
  clock.t += 16 * MIN;
  fails(() => env.API_.focusDone(a.me), /invalid_argument/, 'the 25 minutes at the start count');
  clock.t += 10 * MIN;
  eq(API(a, 'focusDone').min, 25);
  // leaving early: stop costs nothing, and nothing is awarded
  web(a, 'setPet', { focus: 25 });
  const before = st(a).engage.focus;
  API(a, 'focusStart');
  eq(API(a, 'focusStop'), { stopped: true });
  eq(API(a, 'focusStop'), { stopped: false });
  const after = st(a).engage.focus;
  eq([after.streak, after.total, after.todayMin], [before.streak, before.total, before.todayMin], 'stopping early changed no count');
  fails(() => env.API_.focusDone(a.me), /not_found/, 'a stopped start cannot finish');
  // the page is a device of its own: 'web'
  web(a, 'focusStart');
  clock.t += 25 * MIN;
  const w = web(a, 'focusDone');
  eq(w.min, 25, 'the page finishes its own session');
  ok(w.status && w.status.engage.focus.todayN === 3, 'the answer carries the status');
  // cap per Korean day: 60 exp; three sessions gave 30
  for (let i = 0; i < 3; i++) { API(a, 'focusStart'); clock.t += 25 * MIN; API(a, 'focusDone'); }
  eq(st(a).engage.focus.todayExp, 60, 'exp is capped per Korean day');
  API(a, 'focusStart'); clock.t += 25 * MIN;
  const c = API(a, 'focusDone');
  eq([c.exp, c.capped], [0, true], 'over the cap the session still counts but gives no exp');
  eq(st(a).engage.focus.todayMin, 175, 'minutes still count');
  // rate limit: starts are limited per minute
  clock.t += 5 * MIN;
  let busy = 0;
  for (let i = 0; i < 9; i++) { try { env.API_.focusStart(a.me); } catch (e) { if (/busy/.test(e.message)) busy++; } }
  ok(busy >= 3, 'focusStart is rate limited');
  // a stale start is forgotten
  clock.t += 4 * 3600e3;
  fails(() => env.API_.focusDone(a.me), /not_found/, 'a forgotten start');
}

// ---------------------------------------------------------------- 3. the streak: consecutive Korean days
{
  const a = account();
  const session = () => { API(a, 'focusStart'); clock.t += 25 * MIN; return API(a, 'focusDone'); };
  clock.t = Date.UTC(2026, 11, 10, 14, 30, 0);   // 23:30 Korea time on the 10th
  eq(session().streak, 1, 'day 1');   // ends 23:55 on the 10th
  clock.t = Date.UTC(2026, 11, 10, 14, 50, 0);   // 23:50: this session ends on the 11th (00:15 Korea time)
  eq(session().streak, 2, 'a session ending after midnight is the next Korean day');
  eq(session().streak, 2, 'a second session the same day keeps it');
  eq(st(a).engage.focus.streak, 2);
  clock.t += DAY;   // the 12th: yesterday had a session
  eq(st(a).engage.focus.streak, 2, 'still alive the day after');
  eq(session().streak, 3, 'day 3');
  ok(has(a, 'streak3').at > 0, 'achievement 3-day streak');
  ok(!has(a, 'streak7').at, 'not the 7-day one');
  clock.t += 2 * DAY;   // the 14th, nothing on the 13th
  eq(st(a).engage.focus.streak, 0, 'a missed day ends the streak (shown as 0, no message)');
  eq(st(a).engage.focus.best, 3, 'the best stays');
  eq(session().streak, 1, 'starts again at 1');
  eq(st(a).engage.focus.best, 3);
  for (let i = 0; i < 6; i++) { clock.t += DAY; session(); }
  ok(has(a, 'streak7').at > 0, 'achievement 7-day streak');
}

// ---------------------------------------------------------------- 4. achievements: computed, paid once, shown once
{
  clock.t = Date.UTC(2026, 11, 4, 3, 0, 0);
  const a = account();
  let s = st(a);
  ok(has(a, 'devices2').at > 0, 'a PC and a phone on one account');
  ok(!has(a, 'focus1').at && !has(a, 'battle1').at && !has(a, 'meal1').at, 'nothing else yet');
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
  // focus
  API(a, 'focusStart'); clock.t += 25 * MIN; const d = API(a, 'focusDone');
  eq(d.achv, ['focus1'], 'the answer names what was just earned');
  ok(env.walletOf_(a.aid).coins === coins0 + env.ACHV_.find(x => x.id === 'focus1').coins, 'focus1 coins');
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
  for (const path of ['focus', 'achv', 'tour']) fails(() => env.API_.put(a.me, path, { total: 99 }), /server only/, 'put ' + path);
}

// ---------------------------------------------------------------- 6. an account of its own is not touched by another
{
  const a = account(), b = account();
  API(a, 'focusStart'); clock.t += 25 * MIN;
  fails(() => env.API_.focusDone(b.me), /not_found/, 'another account has no start');
  API(a, 'focusDone');
  eq(st(b).engage.focus.total, 0, 'the other account has no sessions');
  ok(!has(b, 'focus1').at, 'nor the achievement');
}

console.log('engage test: ' + checks + ' checks passed');
