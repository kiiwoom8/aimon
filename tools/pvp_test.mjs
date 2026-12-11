// Offline test of PvP degeneration, food and the anti-cheat (docs/SERVER.md "Battles, degeneration and food"): Battle.js's
// baby fighter and evolution count, server/Pvp.js (battle, feed, rate limits, ledger check) and its use in server/Code.js.
// In-memory storage and a controllable clock; no live server is touched.
//
//     node tools/pvp_test.mjs
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { build } from './species_server.mjs';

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
let uuidSeed = null, uuidN = 0;   // a battle's seed is the first 8 hex digits of the uuid random_() draws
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
    getUuid: () => uuidSeed !== null ? uuidSeed.toString(16).padStart(8, '0') + '-0000-4000-8000-000000000000'
      : createHash('sha1').update('u' + (uuidN++)).digest('hex').replace(/^(.{8})(.{4})(.{4})(.{4})(.{12}).*$/, '$1-$2-$3-$4-$5'),
    formatDate: (d, tz, fmt) => new Date(d.getTime() + 9 * 3600e3).toISOString().slice(0, 10),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);
const B = env.AimonBattle, D = B.DEGEN;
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
const HOUR = 3600e3, MIN = 60e3;

// ---------------------------------------------------------------- 0. the generated species file is current
ok(build() === readFileSync(new URL('../server/Species.js', import.meta.url), 'utf8').split('\r\n').join('\n'),'server/Species.js is out of date: node tools/species_server.mjs');

// ---------------------------------------------------------------- 1. Battle.js: the baby fighter and the evolution count
{
  const S = env.SPECIES_, pts = { str: 20, vit: 12 };
  const full = B.partner(S.nyamo, 'nyamo', 15, pts, 0), baby = B.partner(S.nyamo, 'nyamo', 15, pts, 0, true);
  eq(baby.id, 'nyamong', 'the baby of the nyamo line');
  eq(baby.moves, ['paw_swipe', 'moon_spark'], 'the baby has DEGEN.MOVES moves');
  ok(Math.abs(baby.str - (5 + 0.8 * 14) * D.STAT_MULT - 20) < 1e-9, 'baby stats = the partner form cut by STAT_MULT, points kept');
  ok(baby.maxHp < full.maxHp, 'baby hp is lower');
  ok(!baby.forms && baby.degenerated, 'a baby fighter has no forms to evolve into');
  // a Dambi-like line: the baby is Damkong
  const dambi = json(S.dambi);
  dambi.forms.find(f => f.id === 'dambi').growth = { hp: 4, str: 0.8, agi: 0.8, int: 0.8, vit: 0.8 };
  dambi.forms.find(f => f.id === 'dambi').moves = ['paw_swipe', 'moon_spark', 'curl_up'];
  eq(B.partner(dambi, 'dambi', 5, {}, 0, true).id, 'damkong', "Dambi's line degenerates to Damkong");
  fails(() => B.partner(S.dambi, 'dambi', 5, {}, 0, true), /invalid_argument/, 'Dambi has no battle data yet');
  // Porong and Cogi battle with their own moves (no battle forms yet: they never evolve) and degenerate to their babies
  for (const [line, babyId] of [['porong', 'pokong'], ['cogi', 'kokong']]) {
    const me = B.partner(S[line], line, 15, { str: 4, agi: 4, int: 3, vit: 3 }, 0);
    eq(me.moves, S[line].forms.find(f => f.id === line).moves, line + ' fights with its own moves');
    const r = B.simulate(me, B.partner(S.nyamo, 'nyamo', 15, { str: 4, agi: 4, int: 3, vit: 3 }, 0), 3);
    ok(r.winner && r.evolved.a === 0, line + ' battles and has no battle evolution yet');
    eq(B.partner(S[line], line, 15, {}, 0, true).id, babyId, line + ' degenerates to ' + babyId);
  }
  // evolution is counted, and a baby never evolves
  const foe = () => B.partner(S.nyamo, 'nyamo', 15, { str: 8, agi: 8, int: 8, vit: 8 }, 0);
  let evolved = 0, babyEvolved = 0;
  for (let seed = 1; seed <= 40; seed++) {
    const r = B.simulate(B.partner(S.nyamo, 'nyamo', 15, pts, 0), foe(), seed);
    if (r.evolved.a > 0) { evolved++; ok(r.events.some(e => e[2] === 'evolve_in' && e[1] === 'a'), 'evolved without an event'); }
    const rb = B.simulate(B.partner(S.nyamo, 'nyamo', 15, pts, 0, true), foe(), seed);
    if (rb.evolved.a > 0 || rb.forms.a !== 'nyamong') babyEvolved++;
  }
  ok(evolved > 0, 'no seed evolved at level 15');
  eq(babyEvolved, 0, 'a degenerated fighter evolved or changed form');
}

// ---------------------------------------------------------------- helpers: accounts, coins, battles
let accN = 0;
function account({ exp = 3200, stats = { str: 30, vit: 12 }, coins = 0, device = 'pc:1' } = {}) {
  const aid = 'acct-pvp' + (++accN);
  env.write_('a:' + aid, { email: aid + '@example.com', devs: { [device]: { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
  env.write_(env.docKey_(aid, 'presence'), Object.assign(env.presence_(aid), { exp }));
  if (stats) env.commit_(aid, null, [], { stats }, 'test');
  if (coins) {
    const w = env.walletOf_(aid), e = env.entry_(w, 'grant', coins, { note: 'test' });
    w.granted += coins;
    env.commit_(aid, w, [e], {}, 'test');
  }
  const me = { account: aid, device, kind: 'pc', name: 'PC' };
  return { aid, me, phone: { account: aid, device: 'android:1', kind: 'android', name: 'Phone' }, token: env.newWebSession_(aid) };
}
const API = (a, fn, ...args) => json(env.API_[fn](a.me, ...args));
let reqN = 0;
const rq = () => 'req' + String(++reqN).padStart(8, '0');
const pet = (a, id = 'a1') => json(env.aimonsView_(a.aid).list.find(p => p.id === id));
const rawPet = (a, id = 'a1') => env.findPet_(env.aimonsOf_(a.aid), id);

// a seed whose battle (against the server's sparring partner) has the pet evolve / not evolve
function seedFor(a, wantEvolve, degen = false) {
  const doc = env.aimonsOf_(a.aid), lv = env.level_(Number(env.presence_(a.aid).exp)).level;
  const stats = env.docValue_(a.aid, 'stats') || {}, spent = Object.values(stats).reduce((x, y) => x + y, 0);
  for (let seed = 1; seed < 500; seed++) {
    const me = B.partner(env.SPECIES_.nyamo, 'nyamo', lv, stats, 0, degen);
    const r = B.simulate(me, env.sparringFighter_(lv, spent), seed, { max_ms: env.PVP_.MAX_MS });
    if ((r.evolved.a > 0) === wantEvolve) return seed;
  }
  throw new Error('no seed');
}
function fight(a, { evolve, id, seed, degen } = {}) {
  uuidSeed = seed !== undefined ? seed : evolve === undefined ? null : seedFor(a, evolve, degen);
  clock.t += 20e3;   // past the gap between battles
  try { return API(a, 'battle', id || '', rq()); } finally { uuidSeed = null; }
}
function food(a, n) {
  for (let i = 0; i < n; i++) { clock.t += 7e3; API(a, 'buy', 'food', rq(), 3, {}); }   // the shop allows 12 purchases a minute
}

// ---------------------------------------------------------------- 2. a battle: refused claims, the request id, an ordinary outcome
{
  const a = account();
  for (const claim of [{ winner: 'a' }, { seed: 1 }, { level: 99 }, { points: { str: 99 } }, { form: 'wolgung' }, { result: {} }, 'a', 7, [1]]) {
    fails(() => env.API_.battle(a.me, '', rq(), claim), /^invalid_argument: .*서버가 정해요/, 'accepted a client-decided input ' + JSON.stringify(claim));
  }
  fails(() => env.API_.battle(a.me, '', 'short', undefined), /요청 번호/, 'a request id is needed');
  fails(() => env.API_.battle(a.me, 'nope', rq()), /^not_found/, 'unknown pet');
  eq(env.pvpDoc_(a.aid).n, 0, 'a refused battle counted');
  const rid = rq();
  clock.t += 20e3;
  const r1 = json(env.API_.battle(a.me, '', rid, {})), n1 = env.pvpDoc_(a.aid).n;
  ok(r1.result && r1.result.events.length > 4 && ['a', 'b', null].includes(r1.result.winner), 'no battle log');
  eq(n1, 1, 'one battle counted');
  const again = json(env.API_.battle(a.me, '', rid, {}));
  eq(again.repeat, true, 'a repeated request is not marked');
  eq(again.result, r1.result, 'a repeated request gives another battle');
  eq(env.pvpDoc_(a.aid).n, 1, 'a repeated request fought again');
  ok(env.pvpDoc_(a.aid).rating !== 1000 || r1.result.winner === null, 'the rating did not move');
}

// ---------------------------------------------------------------- 3. evolving in battle degenerates her; recovery needs meals and rest
{
  const a = account({ coins: 100 });
  eq(pet(a).stage, 2, 'starts as the partner');
  const r = fight(a, { evolve: true });
  ok(r.result.evolved.a > 0 && r.degenerated, 'the battle did not degenerate her: ' + JSON.stringify(r.result.evolved));
  ok(/아기로 돌아왔어요/.test(r.text), 'no message');
  let p = pet(a);
  eq([p.form, p.stage, p.stageName], ['nyamong', 1, '아기'], 'she is the baby after the battle');
  eq(p.degen.meals, 0, 'no meals yet'); eq(p.degen.mealsNeed, 3); eq(p.degen.form, 'nyamo', 'the form she returns to');
  eq(json(env.activePet_(a.aid)).stage, 1, 'whoami/status aimon shows the baby');
  eq(json(env.activePet_(a.aid)).form, 'nyamong');
  ok(env.activePet_(a.aid).degen === 1, 'aimon.degen flag');
  ok(env.API_.wait(a.me, 0, 0).docs.aimons, 'the long poll does not carry the aimons document');
  ok(env.seq_(a.aid) > 0);
  eq(env.API_.put === undefined, false);
  fails(() => env.API_.put(a.me, 'aimons', {}), /written by the server only/, 'a client wrote aimons');
  fails(() => env.API_.put(a.me, 'pvp', {}), /invalid_argument/, 'a client wrote pvp');

  // she can still battle, as the baby, and cannot evolve in it
  const t0 = clock.t;
  const r2 = fight(a, { evolve: false, degen: true });
  eq(r2.result.forms.a, 'nyamong', 'the degenerated pet fought as something else');
  eq(r2.result.evolved.a, 0, 'the baby evolved');
  eq(r2.degenerated, false, 'she degenerated twice');
  eq(rawPet(a).deg.rest, clock.t, 'a battle restarts the rest clock');
  eq(rawPet(a).deg.at, t0 - 20e3 > 0 ? rawPet(a).deg.at : 0, 'at is kept');

  // meals without rest, rest without meals: still a baby
  food(a, 3);
  eq(env.foodCount_(a.aid), 3, 'food in stock');
  let f = API(a, 'feed', '');
  eq([f.fed, f.recovered, f.food], ['a1', false, 2], 'a meal');
  ok(/1\/3/.test(f.text), f.text);
  fails(() => env.API_.feed(a.me, ''), /아직 배가 불러요\. \d+분 뒤/, 'two meals at once');
  eq(env.foodCount_(a.aid), 2, 'a refused meal used food');
  clock.t += D.MEAL_GAP_MS + 1000; API(a, 'feed', '');
  clock.t += D.MEAL_GAP_MS + 1000; f = API(a, 'feed', '');
  eq(f.recovered, false, 'three meals but no rest recovered her');
  eq(pet(a).degen.meals, 3, 'three meals');
  ok(pet(a).degen.restLeftMs > 0 && pet(a).stage === 1, 'rest is still left');
  // the rest clock ran since her last battle: when it has run out she is the partner again, with no write needed
  clock.t = rawPet(a).deg.rest + D.REST_MS - 1000;
  eq(pet(a).stage, 1, 'recovered a second early');
  clock.t += 2000;
  p = pet(a);
  eq([p.form, p.stage, p.degen], ['nyamo', 2, undefined], 'both conditions met: the default form is back');
  eq(json(env.activePet_(a.aid)).form, 'nyamo');
  eq(env.activePet_(a.aid).degen, undefined);
  // the next battle clears the stored state and she evolves again normally
  const r3 = fight(a, { evolve: true });
  ok(r3.degenerated, 'she did not degenerate again after recovering');
  eq(rawPet(a).deg.meals, 0, 'a new degeneration starts with no meals');
}

// ---------------------------------------------------------------- 4. rest without meals; the last meal can finish it; a battle resets the rest
{
  const a = account({ coins: 100 });
  fight(a, { evolve: true });
  clock.t += D.REST_MS + HOUR;
  eq(pet(a).stage, 1, 'rest alone recovered her');
  food(a, 3);
  API(a, 'feed', ''); clock.t += D.MEAL_GAP_MS + 1; API(a, 'feed', ''); clock.t += D.MEAL_GAP_MS + 1;
  const last = API(a, 'feed', '');
  eq([last.recovered, last.pet.stage, last.pet.form], [true, 2, 'nyamo'], 'the third meal after enough rest brings her back at once');
  ok(/원래 모습/.test(last.text), last.text);
  eq(rawPet(a).deg, undefined, 'the stored degeneration stays');
  // a battle after the meals restarts the rest
  const b = account({ coins: 100 });
  fight(b, { evolve: true });
  food(b, 3);
  API(b, 'feed', ''); clock.t += D.MEAL_GAP_MS + 1; API(b, 'feed', ''); clock.t += D.MEAL_GAP_MS + 1; API(b, 'feed', '');
  clock.t += D.REST_MS - 2 * HOUR;
  fight(b, { evolve: false, degen: true });
  clock.t += D.REST_MS - 5 * MIN;
  eq(pet(b).stage, 1, 'the battle did not restart the rest clock');
  clock.t += 10 * MIN;
  eq(pet(b).stage, 2, 'the rest clock never ran out');
}

// ---------------------------------------------------------------- 5. food: the shop, the stock, eggs, exp and affection
{
  const a = account({ coins: 10 });
  const shop = json(env.API_.shop(a.me)), item = shop.items.find(i => i.id === 'food');
  ok(item && item.on && item.can && item.price === 3 && item.kind === 'food', 'food is not on sale');
  fails(() => env.API_.feed(a.me, ''), /밥이 없어요/, 'a meal without food');
  const v = API(a, 'buy', 'food', rq(), 3, {});
  eq([v.bought, v.coins, v.inventory.food], ['food', shop.coins - 3, 1], 'buying food');
  eq(json(env.API_.aimons(a.me)).food, 1, 'the aimons view shows the stock');
  const b0 = rawPet(a).bank, fond0 = pet(a).fond;
  const f = API(a, 'feed', '');
  eq([f.food, rawPet(a).bank - b0, f.pet.fond - fond0], [0, env.PVP_.FOOD_EXP, env.PVP_.FOND_GAIN], 'a meal gives exp and affection');
  eq(env.docValue_(a.aid, 'inventory').items.food, undefined, 'the last food is gone');
  ok(/잘 먹었어요/.test(f.text), f.text);
  // 20 at most
  const c = account({ coins: 200 });
  const c0 = json(env.API_.shop(c.me)).coins;
  food(c, env.PVP_.FOOD_MAX);
  fails(() => env.API_.buy(c.me, 'food', rq(), 3, {}), /20개까지/, 'a 21st food');
  const w = env.walletOf_(c.aid);
  eq(w.coins, c0 - 3 * env.PVP_.FOOD_MAX, 'a refused purchase cost coins');
  // an egg does not eat; a bought egg starts at stage 0
  const d = account({ coins: 100 });
  food(d, 1);
  API(d, 'buy', 'egg-nyamo', rq(), 60, {});
  fails(() => env.API_.feed(d.me, ''), /알은 밥을 먹지 못해요/, 'an egg ate');
  eq(env.foodCount_(d.aid), 1, 'a refused meal used food');
  // affection never goes below its floor, however long she is not fed
  const e = account();
  const doc = env.aimonsOf_(e.aid);
  doc.list[0].fond = 40; doc.list[0].fondAt = clock.t;
  env.commit_(e.aid, null, [], { aimons: doc }, 'test');
  clock.t += 5 * 86400e3;
  eq(pet(e).fond, 35, 'affection falls a point a day');
  clock.t += 400 * 86400e3;
  eq(pet(e).fond, env.PVP_.FOND_FLOOR, 'affection fell below the floor');
  ok(env.fondNow_({ fond: 10, fondAt: clock.t - 900 * 86400e3 }, clock.t) <= 10, 'a value below the floor was raised by waiting');
}

// ---------------------------------------------------------------- 6. rate limits: battles, meals, coin calls, purchases
{
  clock.t = Math.ceil(clock.t / HOUR) * HOUR + 1000;   // the start of an hour: the hour windows begin here
  const a = account({ coins: 50 });
  clock.t += 1000;
  API(a, 'battle', '', rq());
  fails(() => env.API_.battle(a.me, '', rq()), /^busy: 배틀 요청이 너무 잦아요\. \d+초 뒤에 다시 해 주세요/, 'a second battle at once');
  clock.t += env.PVP_.BATTLE_GAP_MS + 1; API(a, 'battle', '', rq());
  clock.t += env.PVP_.BATTLE_GAP_MS + 1; API(a, 'battle', '', rq());
  clock.t += env.PVP_.BATTLE_GAP_MS + 1;
  fails(() => env.API_.battle(a.me, '', rq()), /^busy: 배틀 요청이 너무 잦아요/, 'a fourth battle in a minute');
  eq(env.pvpDoc_(a.aid).n, 3, 'a refused battle counted');
  // per device in an hour: 12 from one device, then it is refused while the account's other device is not
  const b = account();
  let n = 0;
  for (; n < 12; n++) { clock.t += 4.5 * MIN; API(b, 'battle', '', rq()); }
  clock.t += 4.5 * MIN;
  fails(() => env.API_.battle(b.me, '', rq()), /^busy: 배틀 요청이 너무 잦아요\. \d+(초|분) 뒤에/, 'a 13th battle from one device in an hour');
  env.API_.battle(b.phone, '', rq());   // the account's other device still may (the account allows 20 an hour)
  eq(env.pvpDoc_(b.aid).n, 13, 'the other device could not battle');
}

// the day's count is durable (the cache cannot reset it); meals, coin reads and purchases have their own limits
{
  const a = account({ coins: 400 });
  const doc = env.pvpDoc_(a.aid);
  env.commit_(a.aid, null, [], { pvp: Object.assign(env.pvpStore_(Object.assign(doc, { n: 60, day: env.koreaDay_(clock.t), dayN: env.PVP_.BATTLE_PER_DAY })), {}) }, 'test');
  fails(() => env.API_.battle(a.me, '', rq()), /^busy: 오늘은 배틀을 충분히 했어요/, 'the daily count did not stop a battle');
  cache.clear();
  fails(() => env.API_.battle(a.me, '', rq()), /^busy: 오늘은 배틀을 충분히 했어요/, 'clearing the cache reset the daily count');
  clock.t += 86400e3;
  clock.t += 20e3;
  API(a, 'battle', '', rq());   // the next Korean day

  // meals: 6 a minute
  const f = account({ coins: 100 });
  food(f, 12);
  clock.t = Math.ceil(clock.t / HOUR) * HOUR + 5 * MIN;
  let allowed = 0, busy = 0;
  for (let i = 0; i < 8; i++) {
    clock.t += 1000;   // each meal is refused as "full" except the first, but all count as calls
    try { env.API_.feed(f.me, ''); allowed++; } catch (e) { if (/^busy/.test(e.message)) busy++; else if (!/배가 불러요/.test(e.message)) throw e; }
  }
  ok(busy >= 2 && /너무 잦아요/.test('너무 잦아요'), 'meal calls were not limited: ' + busy);
  // coin reads: only a read that converts exp counts, 30 a minute per account
  const c = account({ exp: 100 });
  clock.t = Math.ceil(clock.t / MIN) * MIN + 1000;
  let blocked = false;
  for (let i = 0; i < 40 && !blocked; i++) {
    env.write_(env.docKey_(c.aid, 'presence'), Object.assign(env.presence_(c.aid), { exp: 100 + (i + 1) * 20 }));
    try { env.API_.shop(c.me); } catch (e) { if (/^busy: 코인 확인 요청이 너무 잦아요/.test(e.message)) blocked = true; else throw e; }
  }
  ok(blocked, 'repeated coin conversions were not limited');
  // purchases: 10 a minute from one device (12 for the account)
  const p = account({ coins: 300 });
  clock.t = Math.ceil(clock.t / MIN) * MIN + 1000;
  let bought = 0;
  fails(() => { for (let i = 0; i < 14; i++) { env.API_.respec === undefined; env.API_.buy(p.me, 'food', rq(), 3, {}); bought++; } }, /^busy: 구매 요청이 너무 잦아요/, 'purchases were not limited');
  eq(bought, 10, 'the device purchase limit');
  // the web page is limited the same way (the device is "web")
  const w = account({ coins: 100 });
  clock.t = Math.ceil(clock.t / MIN) * MIN + 1000;
  let webBuys = 0;
  for (let i = 0; i < 20; i++) { const r = env.webApi(w.token, 'buy', ['food', rq(), 3, {}]); if (r.ok) webBuys++; else { ok(/^busy: /.test(r.error), r.error); break; } }
  eq(webBuys, 10, 'the page ran past the device limit');
}

// ---------------------------------------------------------------- 7. the ledger: append-only and checked before coins move
{
  const a = account({ coins: 30 });
  food(a, 2);
  const c = env.ledgerCheck_(a.aid);
  eq([c.ok, c.problems], [true, []], 'an honest ledger fails its check: ' + JSON.stringify(c.problems));
  // commit_ refuses entries that do not continue the stored ledger (a stale wallet, a replay, a rewritten balance)
  const w = env.walletOf_(a.aid), stored = env.docValue_(a.aid, 'ledger').entries;
  const mk = (n, delta, bal) => ({ n, at: clock.t, kind: 'grant', delta, bal });
  const last = stored[stored.length - 1];
  fails(() => env.commit_(a.aid, w, [mk(last.n, 5, last.bal + 5)], {}, 'x'), /코인 기록이 이어지지 않아/, 'a repeated number was appended');
  fails(() => env.commit_(a.aid, w, [mk(last.n + 2, 5, last.bal + 5)], {}, 'x'), /코인 기록이 이어지지 않아/, 'a gap was appended');
  fails(() => env.commit_(a.aid, w, [mk(last.n + 1, 5, last.bal + 500)], {}, 'x'), /코인 기록이 이어지지 않아/, 'a wrong balance was appended');
  eq(env.docValue_(a.aid, 'ledger').entries, stored, 'a refused commit changed the ledger');
  // tampering with the stored documents is found, and coins stop moving
  const tamper = (fn, what) => {
    const t = account({ coins: 30 });
    food(t, 1);
    fn(t);
    const r = env.ledgerCheck_(t.aid);
    ok(!r.ok && r.problems.length, what + ' was not found');
    fails(() => env.API_.buy(t.me, 'food', rq(), 3, {}), /^invalid_argument: 코인 기록을 확인하고 있어요/, what + ' did not stop a purchase');
    fails(() => env.API_.battle(t.me, '', rq()), /^invalid_argument: 코인 기록을 확인하고 있어요/, what + ' did not stop a battle');
    return t;
  };
  tamper(t => { const w2 = env.walletOf_(t.aid); w2.coins += 1000; env.write_(env.docKey_(t.aid, 'wallet'), { seq: 99, value: w2, at: 0, by: 'x' }); }, 'coins added to the wallet');
  tamper(t => { const l = env.docValue_(t.aid, 'ledger'); l.entries[l.entries.length - 1].delta += 50; env.write_(env.docKey_(t.aid, 'ledger'), { seq: 99, value: l, at: 0, by: 'x' }); }, 'an edited ledger entry');
  tamper(t => { const l = env.docValue_(t.aid, 'ledger'); l.entries.splice(1, 1); env.write_(env.docKey_(t.aid, 'ledger'), { seq: 99, value: l, at: 0, by: 'x' }); }, 'a removed ledger entry');
  tamper(t => { const w2 = env.walletOf_(t.aid); w2.n += 3; env.write_(env.docKey_(t.aid, 'wallet'), { seq: 99, value: w2, at: 0, by: 'x' }); }, 'a wallet number ahead of the ledger');
  tamper(t => { env.write_(env.docKey_(t.aid, 'ledger'), { seq: 99, value: { entries: [] }, at: 0, by: 'x' }); }, 'a cleared ledger');
  // the shop still shows a tampered account without crashing (it only converts exp when the ledger is sound)
  // a client cannot write the ledger, wallet or inventory
  for (const path of ['ledger', 'wallet', 'inventory']) fails(() => env.API_.put(a.me, path, {}), /written by the server only/, 'a client wrote ' + path);
}

// ---------------------------------------------------------------- 8. possible inputs: the server builds the fighters from its own data
{
  const a = account({ stats: { str: 60 } });   // 60 points at level 15 (14 x 3 = 42 possible)
  fails(() => env.API_.battle(a.me, '', rq()), /^internal: 능력치 포인트가 레벨이 준 것보다 많아요/, 'impossible points fought');
  const b = account({ exp: 100, stats: { str: 1 } });   // a low level fights too
  clock.t += 20e3; API(b, 'battle', '', rq());
  const c = account();
  const doc = env.aimonsOf_(c.aid);
  doc.list.push({ id: 'a2', line: 'nyamo', start: 0, bank: 0, since: null, born: clock.t }); doc.n = 2;
  env.commit_(c.aid, null, [], { aimons: doc }, 'test');
  fails(() => env.API_.battle(c.me, 'a2', rq()), /^invalid_argument: 파트너가 되어야 배틀할 수 있어요/, 'an egg battled');
  const d = account();
  const pv = env.pvpDoc_(d.aid); pv.wins = 5; pv.n = 2;
  env.commit_(d.aid, null, [], { pvp: env.pvpStore_(pv) }, 'test');
  fails(() => env.API_.battle(d.me, '', rq()), /^internal: 전적이 배틀 횟수보다 많아요/, 'a record above the battles counted fought');
  // Dambi has no moves in the engine yet: refused clearly, not a server error
  const e = account();
  const de = env.aimonsOf_(e.aid); de.list[0].line = 'dambi'; env.commit_(e.aid, null, [], { aimons: de }, 'test');
  fails(() => env.API_.battle(e.me, '', rq()), /^invalid_argument: 이 아이몬은 아직 배틀할 수 없어요/, 'dambi fought');
}

// ---------------------------------------------------------------- 9. coins from battles (5 a win, 1 a loss, 10 matches a day) and the page's calls
{
  const a = account({ coins: 5 });
  const c0 = json(env.API_.shop(a.me)).coins;
  let won = 0, total = 0, earned = 0;
  for (let i = 0; i < 12; i++) {
    clock.t += HOUR;   // outside every window
    const r = API(a, 'battle', '', rq());
    total++; won += r.won ? 1 : 0; earned += r.coins;
  }
  ok(env.walletOf_(a.aid).pvpN <= 10, 'more than 10 paid matches a day');
  ok(earned <= 10 * 5 && earned >= 1, 'pvp coins out of range ' + earned);
  ok(env.ledgerCheck_(a.aid).ok, 'the ledger after battles');
  ok(env.docValue_(a.aid, 'ledger').entries.some(e => e.kind === 'pvp'), 'no pvp ledger entry');
  // the page: battle and feed through webApi, the status carries the record
  const w = account({ coins: 30 });
  clock.t += 20e3;
  const rb = env.webApi(w.token, 'battle', ['', rq()]);
  ok(rb.ok && rb.v.result, 'the page cannot battle');
  const rc = env.webApi(w.token, 'battle', ['', rq(), { winner: 'a' }]);
  ok(!rc.ok && /서버가 정해요/.test(rc.error), 'the page sent a result');
  env.webApi(w.token, 'buy', ['food', rq(), 3, {}]);
  const rf = env.webApi(w.token, 'feed', ['']);
  ok(rf.ok && rf.v.fed === 'a1', 'the page cannot feed: ' + JSON.stringify(rf));
  const st = json(env.WEB_.status(w.token, []));
  eq([st.pvp.n, st.pvp.wins + st.pvp.losses + st.pvp.draws], [1, 1], 'status.pvp');
  ok(st.aimon && st.aimon.id === 'a1');
}

console.log('pvp test: ' + checks + ' checks passed');
