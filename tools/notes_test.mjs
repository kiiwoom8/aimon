import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const BACKUP = 'cd'.repeat(32), SECRET = 'ab'.repeat(32);
const FILES = ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'];
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { assert.ok(Buffer.byteLength(v) < (/:(notes|notedraft)$/.test(k) ? 256 * 1024 : 9000), 'a property over its limit: ' + k); data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => props.setProperty(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
const sha = text => createHash('sha256').update(text, 'utf8').digest('hex');
const env = vm.createContext({
  ADMIN_HASHES: [sha('owner@example.com')], LOGIN_SECRET: SECRET, BACKUP_SECRET: BACKUP,
  PropertiesService: { getScriptProperties: () => props },
  LockService: { getScriptLock: () => ({ tryLock: () => true, waitLock() {}, releaseLock() {} }) },
  CacheService: { getScriptCache: () => ({
    get: k => cache.get(k) ?? null, put: (k, v) => cache.set(k, String(v)), remove: k => cache.delete(k),
    getAll: keys => Object.fromEntries(keys.filter(k => cache.has(k)).map(k => [k, cache.get(k)])),
    putAll: values => Object.entries(values).forEach(([k, v]) => cache.set(k, String(v)))
  }) },
  Utilities: {
    DigestAlgorithm: { SHA_256: 'sha256' }, Charset: { UTF_8: 'utf8' },
    computeDigest: (algo, text) => [...createHash(algo).update(text).digest()],
    computeHmacSha256Signature: (text, key) => [...createHmac('sha256', key).update(text).digest()],
    formatDate: (d, zone, fmt) => new Date(d.getTime() + 9 * 3600000).toISOString().slice(0, 10),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }),
    getUuid: () => randomUUID(), sleep() {}
  }
});
for (const file of FILES) vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);
for (const f of readdirSync(new URL('../server/', import.meta.url)).filter(f => f.endsWith('.js')).map(f => f.slice(0, -3)))
  assert.ok(FILES.includes(f), 'server/' + f + '.js is not loaded by this test');

let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(JSON.parse(JSON.stringify(a)), b, msg); checks++; };
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const refuses = (fn, re, msg) => { assert.throws(fn, e => re.test(String(e.message)), msg); checks++; };
const clearLimits = () => { for (const k of [...cache.keys()]) if (k.startsWith('rl:') || k.includes(':a:') || k.includes(':d:')) cache.delete(k); };

const RealDate = Date;
vm.runInContext('Date = class extends Date { constructor(...a) { super(...(a.length ? a : [globalThis.__now])); } static now() { return globalThis.__now; } }', env);
let clock = RealDate.now();
const setNow = t => { env.__now = t; clock = t; };
setNow(clock);
const later = ms => setNow(clock + ms);


const API = env.API_, WEB = env.WEB_;
const J = v => JSON.parse(JSON.stringify(v));
const fresh = () => { for (const k of [...cache.keys()]) if (k.startsWith('rl:') || k.includes(':a:') || k.includes(':d:')) cache.delete(k); };
function account(name, email, devs = ['pc']) {
  const id = sha(name).slice(0, 16), d = {};
  for (const k of devs) d[k + ':' + name] = { kind: k === 'pc' ? 'pc' : 'android', name: k, c: 1, s: 1 };
  env.write_('a:' + id, { email, c: 2, devs: d });
  props.setProperty(env.googleKey_(email), id);
  const me = k => ({ account: id, device: k + ':' + name, kind: k === 'pc' ? 'pc' : 'android', name: k, email });
  return { aid: id, pc: me('pc'), phone: me('android'), token: env.newWebSession_(id), email };
}
const dev = (me, fn, ...a) => { fresh(); return J(API[fn](me, ...a)); };
const web = (acc, fn, ...a) => { fresh(); return J(WEB[fn](acc.token, a)); };
let rq = 0;
const req = () => 'req' + String(++rq).padStart(8, '0');

const kim = account('kim', 'kim@example.com', ['pc', 'android']);
const mia = account('mia', 'mia@example.com');

/* ======================================================================== 메모 */
let v = dev(kim.pc, 'notes');
eq(v.items, [], 'no notes yet'); eq(v.max, 50);
const due = clock + 3600000;
v = dev(kim.pc, 'noteAdd', req(), '  우유 사기  ', due);
eq(v.items.length, 1); eq(v.items[0].text, '우유 사기', 'trimmed'); eq(v.items[0].due, due); eq(v.items[0].done, 0);
ok(/^n[0-9a-f]{8}$/.test(v.items[0].id), 'an id');
const id1 = v.items[0].id;
// a repeat of a request id is answered and not done twice
const r2 = req();
v = dev(kim.phone, 'noteAdd', r2, '약 먹기', 0);
eq(v.items.length, 2);
v = dev(kim.phone, 'noteAdd', r2, '약 먹기', 0);
ok(v.repeat && v.items.length === 2, 'a repeated request id adds nothing');
// both devices and the web page see the same list: open by time (no time last)
eq(web(kim, 'notes').items.map(i => i.text), ['우유 사기', '약 먹기']);
eq(dev(kim.pc, 'get', 'notes').value.items.length, 2, 'a device reads the document with get');
ok(web(kim, 'status').notesSeq > 0, 'status carries notesSeq');
// an offline note names its own id: the answer carries it, and the same id under a new request id is that add again
v = dev(kim.pc, 'noteAdd', req(), '오프라인 메모', 0, 'n0ff11e0a');
eq(v.id, 'n0ff11e0a', 'the answer names the added id'); ok(v.items.some(i => i.id === 'n0ff11e0a'), 'stored under the named id');
v = dev(kim.phone, 'noteAdd', req(), '오프라인 메모', 0, 'n0ff11e0a');
ok(v.repeat && v.id === 'n0ff11e0a' && v.items.length === 3, 'a known id is a repeat, whatever the request id');
v = dev(kim.pc, 'noteAdd', req(), '아이디 없음', 0, 'bogus');
ok(/^n[0-9a-f]{8}$/.test(v.id) && v.id !== 'bogus' && v.items.length === 4, 'a malformed id is ignored');
v = dev(kim.pc, 'noteDel', req(), v.id);
v = web(kim, 'noteAdd', req(), '웹 메모', 0, 'n0ff11e0b');
eq(v.id, 'n0ff11e0b', 'the web page may name an id too');
v = dev(kim.pc, 'noteDel', req(), 'n0ff11e0b');
v = dev(kim.pc, 'noteDel', req(), 'n0ff11e0a');
eq(v.items.length, 2);
ok(v.id === undefined, 'only an add names an id');
// validation
refuses(() => dev(kim.pc, 'noteAdd', req(), '', 0), /1~10000자/, 'empty text');
refuses(() => dev(kim.pc, 'noteAdd', req(), '가'.repeat(10001), 0), /1~10000자/, 'text over 10000');
refuses(() => dev(kim.pc, 'noteAdd', req(), 'a\u0007b', 0), /1~10000자/, 'control character');
refuses(() => dev(kim.pc, 'noteAdd', 'x', 'a', 0), /요청 번호/, 'request id too short');
refuses(() => dev(kim.pc, 'noteAdd', req(), 'a', 'soon'), /시간이 올바르지/, 'due not a number');
refuses(() => dev(kim.pc, 'noteAdd', req(), 'a', clock + 6 * 365 * 86400000), /시간이 올바르지/, 'due too far');
v = dev(kim.pc, 'noteAdd', req(), '가'.repeat(10000), 0); ok(v.items.length === 3, 'a to-do of 10000 characters fits (no 200 cap)');
eq(v.text, 10000, 'the view says the to-do limit');
v = dev(kim.pc, 'noteDel', req(), v.items.find(i => i.text.length === 10000).id);
eq(v.items.length, 2);
// the whole document is the real bound: long notes fill it, the next one is refused with its own words and nothing changes
{
  const big = [];
  for (let n = 0; n < 6; n++) big.push(dev(kim.pc, 'noteAdd', req(), String(n) + '가'.repeat(9999), 0, undefined, n % 2).id);
  const before = JSON.stringify(dev(kim.pc, 'notes').items);
  refuses(() => dev(kim.pc, 'noteAdd', req(), '7' + '가'.repeat(9999), 0), /공간이 가득/, 'a note past the document cap');
  eq(JSON.stringify(dev(kim.pc, 'notes').items), before, 'the refused note changed nothing');
  for (const id of big) v = dev(kim.pc, 'noteDel', req(), id);
  eq(v.items.length, 2);
}
// merged per item: the phone ticks one note off while the PC changes the other
const ra = req(), rb = req();
v = dev(kim.phone, 'noteSet', ra, id1, { done: 1 });
const id2 = v.items.find(i => i.text === '약 먹기').id;
v = dev(kim.pc, 'noteSet', rb, id2, { text: '약 먹기 (식후)', due: due + 60000 });
eq(v.items.find(i => i.id === id1).done > 0, true, 'the phone tick survived the PC edit');
eq(v.items.find(i => i.id === id2).text, '약 먹기 (식후)');
eq(v.items.map(i => i.id), [id2, id1], 'open notes first, done ones last');
// seen: the first device to show the card tells the others; a new time clears it
v = dev(kim.pc, 'noteSet', req(), id2, { seen: 1 });
ok(v.items.find(i => i.id === id2).seen > 0, 'seen is set');
v = dev(kim.phone, 'noteSet', req(), id2, { due: due + 120000 });
eq(v.items.find(i => i.id === id2).seen, 0, 'a new time clears seen');
v = dev(kim.phone, 'noteSet', req(), id1, { done: 0 });
eq(v.items.find(i => i.id === id1).done, 0, 'unticked');
refuses(() => dev(kim.pc, 'noteSet', req(), id1, {}), /바꿀 내용이 없어요/, 'an empty patch');
refuses(() => dev(kim.pc, 'noteSet', req(), 'n00000000', { done: 1 }), /찾지 못했어요/, 'an unknown note');
refuses(() => dev(kim.pc, 'noteDel', req(), 'bogus'), /찾지 못했어요/, 'a bad id');
// accounts are separate
eq(dev(mia.pc, 'notes').items, [], 'another account sees none of them');
refuses(() => dev(mia.pc, 'noteSet', req(), id1, { done: 1 }), /찾지 못했어요/, 'another account cannot change them');
// put refuses the server documents
for (const d of ['notes', 'days', 'plus']) refuses(() => dev(kim.pc, 'put', d, { items: [] }), /server only/, 'put ' + d);
// wait hears of notes, never of days (the removed day log's old documents)
{
  const w = API.wait(kim.pc, 0, 0);
  ok('notes' in w.docs, 'wait delivers notes');
  ok(!('days' in w.docs), 'wait never delivers days');
}
// a done note is dropped three days after it was ticked; 50 at most
v = dev(kim.pc, 'noteSet', req(), id1, { done: 1 });
later(3 * 86400000 + 1000);
v = dev(kim.pc, 'noteAdd', req(), '새 메모', 0);
ok(!v.items.some(i => i.id === id1), 'a done note goes after three days');
for (const i of v.items) dev(kim.pc, 'noteDel', req(), i.id);
for (let i = 0; i < 50; i++) dev(kim.pc, 'noteAdd', req(), 'n' + i, 0);
eq(dev(kim.pc, 'notes').items.length, 50);
refuses(() => dev(kim.pc, 'noteAdd', req(), 'one more', 0), /50개까지/, 'a 51st note');
// both lists full of the longest Korean text fit the notes document (the VM store allows it 256 KB)
for (const i of dev(kim.pc, 'notes').items) dev(kim.pc, 'noteDel', req(), i.id);
{
  for (let n = 0; n < 50; n++) dev(kim.pc, 'noteAdd', req(), String(n % 10) + '가'.repeat(199), 0);
  for (let n = 0; n < 50; n++) dev(kim.pc, 'noteAdd', req(), String(n % 10) + '나'.repeat(999), 0, undefined, 1);
  const all = dev(kim.pc, 'notes').items;
  ok(all.length === 100 && all.filter(i => i.k === 1).length === 50, '50 to-dos and 50 memos of full length');
  refuses(() => dev(kim.pc, 'noteAdd', req(), 'one more', 0, undefined, 1), /50개까지/, 'a 51st memo');
  ok(Buffer.byteLength(data.get(env.docKey_(kim.aid, 'notes'))) < 200000, 'under NOTES_.BYTES');
  for (const i of all) dev(kim.pc, 'noteDel', req(), i.id);
}
// 메모 (k 1): long-term notes, a list of their own; and the user's order in each list
{
  let w = dev(kim.pc, 'noteAdd', req(), '할 일 A', 0); const a = w.id;
  w = dev(kim.pc, 'noteAdd', req(), '할 일 B', clock + 7200000); const b = w.id;
  w = dev(kim.pc, 'noteAdd', req(), '할 일 C', clock + 3600000); const c = w.id;
  eq(w.items.filter(i => i.k === 0).map(i => i.id), [a, b, c], 'a new note goes last, whatever its time');
  w = dev(kim.phone, 'noteAdd', req(), '긴 메모 '.repeat(100).trim(), clock + 3600000, undefined, 1); const m1 = w.id;
  const memo = w.items.find(i => i.id === m1);
  ok(memo.k === 1 && memo.due === 0 && memo.text.length > 200, 'a memo: longer text, no time');
  refuses(() => dev(kim.pc, 'noteAdd', req(), 'x'.repeat(10001), 0, undefined, 1), /1~10000자/, 'a memo over 10000');
  refuses(() => dev(kim.pc, 'noteAdd', req(), 'x'.repeat(10001), 0), /1~10000자/, 'a to-do over 10000');
  w = dev(kim.pc, 'noteAdd', req(), '메모 2', 0, undefined, 1); const m2 = w.id;
  eq(w.items.map(i => i.id), [a, b, c, m1, m2], 'to-dos in order, then memos in order');
  w = dev(kim.pc, 'noteSet', req(), c, { after: '' });
  eq(w.items.filter(i => i.k === 0).map(i => i.id), [c, a, b], 'moved to the top');
  w = dev(kim.phone, 'noteSet', req(), c, { after: a });
  eq(w.items.filter(i => i.k === 0).map(i => i.id), [a, c, b], 'moved after a');
  eq(w.items.filter(i => i.k === 0).map(i => i.ord), [1, 2, 3], 'numbered 1..n');
  w = dev(kim.pc, 'noteSet', req(), m2, { after: '' });
  eq(w.items.filter(i => i.k === 1).map(i => i.id), [m2, m1], 'memos have their own order');
  w = dev(kim.pc, 'noteSet', req(), b, { after: 'n12345678' });
  eq(w.items.filter(i => i.k === 0).map(i => i.id), [a, c, b], 'after a note gone elsewhere: no move');
  w = dev(kim.pc, 'noteSet', req(), m1, { done: 1 });
  ok(!w.items.find(i => i.id === m1).done, 'a memo is never ticked');
  w = dev(kim.pc, 'noteSet', req(), b, { k: 1 });
  ok(w.items.find(i => i.id === b).k === 1 && w.items.find(i => i.id === b).due === 0, 'a to-do becomes a memo, its time gone');
  eq(w.items.filter(i => i.k === 1).map(i => i.id), [m2, m1, b], 'last in the memos');
  w = dev(kim.pc, 'noteAdd', req(), '길'.repeat(300), 0, undefined, 1); const long = w.id;
  w = dev(kim.pc, 'noteSet', req(), long, { k: 0 });
  ok(w.items.find(i => i.id === long).k === 0 && w.items.find(i => i.id === long).text.length === 300, 'a 300-character memo becomes a to-do as it is');
  refuses(() => dev(kim.pc, 'noteSet', req(), long, { text: '길'.repeat(10001) }), /1~10000자/, 'a to-do over 10000 characters is refused');
  w = dev(kim.pc, 'noteSet', req(), long, { k: 1, text: '짧게' });
  ok(w.items.find(i => i.id === long).k === 1 && w.items.find(i => i.id === long).text === '짧게', 'text and list in one change');
  dev(kim.pc, 'noteDel', req(), long);
  w = dev(kim.pc, 'noteSet', req(), a, { done: 1 });
  w = dev(kim.pc, 'noteSet', req(), a, { done: 0 });
  eq(w.items.filter(i => i.k === 0).map(i => i.id), [a, c], 'a reopened note keeps its place');
  for (const i of w.items) dev(kim.pc, 'noteDel', req(), i.id);
}
// several notes in one delete (the web page's 완료 모두 지우기): one request however many, unknown ids skipped
{
  let w;
  for (let n = 0; n < 40; n++) w = web(kim, 'noteAdd', req(), '끝낸 일 ' + n, 0);
  const ids = w.items.map(i => i.id);
  for (const id of ids.slice(0, 35)) w = dev(kim.pc, 'noteSet', req(), id, { done: 1 });
  w = web(kim, 'noteAdd', req(), '메모장', 0, undefined, 1);
  const r = req(), gone = ids.slice(0, 35).concat(['n12345678', 'bogus', 7]);
  w = web(kim, 'noteDel', r, gone);
  eq(w.items.map(i => i.text), ['끝낸 일 35', '끝낸 일 36', '끝낸 일 37', '끝낸 일 38', '끝낸 일 39', '메모장'], 'the 35 done ones went in one change');
  ok(web(kim, 'noteDel', r, gone).repeat, 'the same request again changes nothing');
  refuses(() => web(kim, 'noteDel', req(), ['n12345678']), /찾지 못했어요/, 'a list naming no note');
  w = dev(kim.pc, 'noteDel', req(), w.items.map(i => i.id));
  eq(w.items, [], 'a device may name a list too');
}
// the burst limit
{
  let hit = false;
  for (let i = 0; i < 60 && !hit; i++) { try { API.noteAdd(kim.pc, req(), 'b', 0); } catch (e) { hit = /busy:/.test(e.message); } }
  ok(hit, 'the note rate limit');
  fresh();
  for (const i of dev(kim.pc, 'notes').items) dev(kim.pc, 'noteDel', req(), i.id);
}
// web calls and the export
{
  const w = web(kim, 'noteAdd', req(), '웹에서 쓴 메모', due);
  eq(w.items[0].text, '웹에서 쓴 메모');
  web(kim, 'noteSet', req(), w.items[0].id, { done: 1 });
  eq(web(kim, 'notes').items[0].done > 0, true);
  ok(J(env.accountExport_(kim.aid)).documents.notes, 'the data export carries the notes');
  web(kim, 'noteDel', req(), w.items[0].id);
}

/* ======================================================================== 오늘의 기록 is gone */
// the day log was removed: lit time, a meal, a battle and a taken parcel write no `days` document, status has no `days`
const lee = account('lee', 'lee@example.com', ['pc', 'android']);
{
  fresh();
  let p = J(API.claim(lee.pc, 'input', ''));
  cache.set('l:' + lee.pc.device, String(clock));
  later(60000);
  p = dev(lee.pc, 'renew', p.seq, '', 60000);
  eq(env.presence_(lee.aid).exp, 1, 'the lit minute is still credited');
  env.write_(env.docKey_(lee.aid, 'aimons'), { seq: 1, value: { active: 'a1', n: 1, list: [{ id: 'a1', line: 'nyamo', start: 2, bank: 0, since: 0, born: 1 }] }, at: 1, by: 'x' });
  env.write_(env.docKey_(lee.aid, 'inventory'), { seq: 1, value: { items: { food: 3 } }, at: 1, by: 'server' });
  env.write_(env.docKey_(lee.aid, 'wallet'), { seq: 1, value: { coins: 5, n: 1, expPaid: 0, paid: 0, earned: 0, spent: 0, granted: 0, bought: 0, reqs: [] }, at: 1, by: 'server' });
  env.write_(env.docKey_(lee.aid, 'ledger'), { seq: 1, value: { entries: [{ n: 1, at: 1, kind: 'grant', delta: 5, bal: 5 }] }, at: 1, by: 'server' });
  ok(dev(lee.pc, 'feed', '').fed, 'fed');
  dev(lee.pc, 'battle', '', req(), []);
  cache.set('l:' + lee.phone.device, String(clock));
  const s = dev(lee.pc, 'parcelSend', lee.phone.device, 'a.txt', 10, 'text/plain');
  dev(lee.pc, 'parcelReady', s.id, false, '', 0);
  eq(dev(lee.phone, 'parcelGot', s.id).got, true, 'the parcel is taken');
  ok(data.get(env.docKey_(lee.aid, 'days')) === undefined, 'no days document is written');
  ok(!('days' in web(lee, 'status')), 'status has no days');
  ok(typeof env.dayAdd_ === 'undefined', 'dayAdd_ is gone');
}

/* ======================================================================== 오프라인 경험치 (server side of #22) */
{
  const x = account('offline', 'off@example.com');
  fresh();
  let p = J(API.claim(x.pc, 'input', ''));
  cache.set('l:' + x.pc.device, String(clock));
  const exp0 = () => env.presence_(x.aid).exp;
  // the device was offline for two hours: its first renew reports 24 hours it kept; only the real elapsed time is credited
  later(2 * 3600000);
  p = dev(x.pc, 'renew', p.seq, '', 24 * 3600000);
  eq(exp0(), 120, 'two hours elapsed: 120 exp, not 1440');
  // a second renew straight after with the same claim credits nothing more
  later(30000);
  p = dev(x.pc, 'renew', p.seq, '', 24 * 3600000);
  eq(exp0(), 120, '30 s later: still 120 (the remainder is below one minute)');
  later(30000);
  p = dev(x.pc, 'renew', p.seq, '', 24 * 3600000);
  eq(exp0(), 121, 'a full minute later: 121');
  // never more than one exp a minute over any run of renews, whatever is claimed
  const start = clock, e0 = exp0();
  for (let i = 0; i < 40; i++) { later(7000); p = dev(x.pc, 'renew', p.seq, '', 3600000); }
  ok(exp0() - e0 <= Math.ceil((clock - start) / 60000), 'at most one exp a minute: ' + (exp0() - e0) + ' in ' + (clock - start) / 1000 + ' s');
  // kept time that is honest (what really was shown) is credited in full, in pieces
  const y = account('honest', 'honest@example.com');
  let q = J(API.claim(y.pc, 'input', '')); cache.set('l:' + y.pc.device, String(clock));
  later(50000); q = dev(y.pc, 'renew', q.seq, '', 50000);   // this report is lost on the way (the device keeps the 50 s) ...
  later(40000); q = dev(y.pc, 'renew', q.seq, '', 90000);   // ... and sends 90 s with the next one
  eq(env.presence_(y.aid).exp, 1, '90 s of kept time over 90 s of real time = 1 exp and 30 s left');
  eq(env.presence_(y.aid).expMs, 30000, 'the remainder is kept');
}

/* ======================================================================== 확률형 아이템 */
{
  /* the rule (게임산업진흥에 관한 법률 제33조 제2항): an item whose effect is decided by chance shows its odds */
  const RANDOM_CALL = /random_\(|Math\.random|getRandomValues|\brandom\b\s*[:=(]/;
  function oddsProblems(catalog, effects) {
    const out = [];
    for (const it of catalog.items) {
      const fx = effects[it.id] || {};
      const src = String(fx.check || '') + String(fx.apply || '');
      const chance = it.random === true || RANDOM_CALL.test(src);
      if (it.odds === undefined) { if (chance) out.push(it.id + ': decided by chance but has no odds'); continue; }
      if (!Array.isArray(it.odds) || !it.odds.length) { out.push(it.id + ': odds is not a list'); continue; }
      let sum = 0;
      for (const o of it.odds) {
        if (!o || typeof o.label !== 'string' || !o.label.trim()) out.push(it.id + ': an odds row without a label');
        else if (!(Number(o.pct) > 0)) out.push(it.id + ': ' + o.label + ' has no probability');
        else sum += Number(o.pct);
      }
      if (Math.abs(sum - 100) > 0.0001) out.push(it.id + ': the odds add up to ' + sum + ', not 100');
    }
    return out;
  }
  const CATALOG = vm.runInContext('CATALOG_', env), EFFECTS = vm.runInContext('EFFECTS_', env);
  eq(oddsProblems(CATALOG, EFFECTS), [], 'every item decided by chance has odds that add up to 100');
  // the checker itself catches what it must
  const bad = { items: [{ id: 'gacha', random: true }, { id: 'gacha2' }, { id: 'ok', random: true, odds: [{ label: 'a', pct: 60 }, { label: 'b', pct: 40 }] },
    { id: 'sum', odds: [{ label: 'a', pct: 60 }, { label: 'b', pct: 30 }] }, { id: 'lbl', odds: [{ label: '', pct: 100 }] }] };
  const fx = { gacha2: { apply: function (aid, docs) { docs.x = random_().slice(0, 2); } } };
  const probs = oddsProblems(bad, fx);
  ok(probs.some(p => /^gacha: .*no odds/.test(p)), 'a random flag without odds is caught');
  ok(probs.some(p => /^gacha2: .*no odds/.test(p)), 'a random call without odds is caught');
  ok(probs.some(p => /^sum: .*add up to 90/.test(p)), 'odds that do not add up are caught');
  ok(probs.some(p => /^lbl: .*label/.test(p)), 'an empty label is caught');
  ok(!probs.some(p => /^ok:/.test(p)), 'a correct table passes');
  // the shop view carries an item's odds, in the account's language where a row exists, else the Korean text
  const saved = CATALOG.items.slice();
  CATALOG.items.push({ id: 'box', name: '상자', price: 10, kind: 'instant', on: false, soon: '준비 중', desc: '무작위', random: true,
    odds: [{ label: '흔함', pct: 90 }, { label: '귀함', pct: 10 }] });
  const shop = J(API.shop(kim.pc));
  const box = shop.items.find(i => i.id === 'box');
  eq(box.odds, [{ label: '흔함', pct: 90 }, { label: '귀함', pct: 10 }], 'the shop view carries the odds');
  ok(shop.items.filter(i => i.id !== 'box').every(i => i.odds === undefined), 'items without chance carry no odds');
  CATALOG.items.length = 0; saved.forEach(i => CATALOG.items.push(i));
}

/* ---- 쓰던 글: one draft per account, last write wins, never bumps seq, cleared by the add of the same text ---- */
{
  const seq0 = dev(kim.pc, 'notes').seq;
  eq(dev(kim.phone, 'notes').draft, null, 'no draft at first');
  let r = dev(kim.pc, 'noteDraft', 0, 'half a thought');
  eq([r.draft.k, r.draft.text, r.draft.by], [0, 'half a thought', 'pc:kim'], 'a draft is kept with its device');
  let w = dev(kim.phone, 'notes');
  eq(w.draft.text, 'half a thought', 'another device sees it in the view');
  eq(w.seq, seq0, 'a draft does not bump seq: no device reloads its list for it');
  eq(web(kim, 'notes').draft.text, 'half a thought', 'the web page sees it');
  r = dev(kim.phone, 'noteDraft', 1, 'later, from the phone\r\nsecond line');
  eq([r.draft.k, r.draft.text, r.draft.by], [1, 'later, from the phone\nsecond line', 'android:kim'], 'last write wins, line breaks as \\n');
  eq(web(kim, 'noteDraft', 0, 'from the web').draft.by, 'web', 'the web page writes it too');
  refuses(() => dev(kim.pc, 'noteDraft', 0, 'x'.repeat(10001)), /invalid_argument/, 'a draft over the note limit is refused');
  eq(dev(kim.pc, 'noteDraft', 0, '   ').draft, null, 'blank text clears it');
  eq(dev(kim.pc, 'noteDraft', 0, '').draft, null, 'clearing nothing is fine');
  eq(dev(kim.pc, 'notes').seq, seq0, 'still no seq change');
  // sending the same text clears it; another text leaves it
  dev(kim.pc, 'noteDraft', 0, 'buy stamps');
  dev(kim.phone, 'noteAdd', req(), 'something else', 0);
  eq(dev(kim.pc, 'notes').draft.text, 'buy stamps', 'a different note leaves the draft');
  dev(kim.phone, 'noteAdd', req(), '  buy stamps ', 0);
  eq(dev(kim.pc, 'notes').draft, null, 'the note that was the draft clears it');
  // sent a moment after typing: the draft on the account is only the start of what was sent, by the same device
  dev(kim.pc, 'noteDraft', 0, 'call the den');
  dev(kim.pc, 'noteAdd', req(), 'call the dentist at nine', 0);
  eq(dev(kim.phone, 'notes').draft, null, 'a start of the note, from the device that sent it, is cleared with it');
  dev(kim.pc, 'noteDraft', 0, 'call the vet');
  dev(kim.phone, 'noteAdd', req(), 'call the dentist again', 0);
  eq(dev(kim.pc, 'notes').draft.text, 'call the vet', 'another device\'s unrelated draft stays');
  dev(kim.pc, 'noteDraft', 0, '');
  // an account's draft is its own
  eq(dev(mia.pc, 'notes').draft, null, 'another account sees none');
  dev(kim.pc, 'noteDraft', 1, 'private');
  eq(dev(mia.pc, 'notes').draft, null, 'and still none');
  refuses(() => dev(mia.pc, 'put', 'notedraft', { value: 1 }), /./, 'put refuses the document');
  dev(kim.pc, 'noteDraft', 0, '');
}

console.log('notes test: ' + checks + ' checks passed');
