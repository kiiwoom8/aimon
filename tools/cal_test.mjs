import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const BACKUP = 'cd'.repeat(32), SECRET = 'ab'.repeat(32);
const FILES = ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'];
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { assert.ok(Buffer.byteLength(v) < (/:cal$/.test(k) ? 4 * 1024 * 1024 : /:(notes|notedraft)$/.test(k) ? 256 * 1024 : 9000), 'a property over its limit: ' + k); data.set(k, v); },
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

/* ======================================================================== helpers */
const TZ = 'Asia/Seoul';
const today = () => env.calToday_(clock, TZ);
const dayKey = n => env.calKey_(today() + n);
const list = (me, a = 0, b = 40) => dev(me, 'calList', dayKey(a), dayKey(b));
const webList = (acc, a = 0, b = 40) => web(acc, 'calList', dayKey(a), dayKey(b));
const add = (me, ev, rid = req()) => dev(me, 'calAdd', rid, ev);
const doc = acc => J(env.calDoc_(acc.aid));
const titles = v => v.items.map(i => i.title);

/* ======================================================================== 일정 */
let v = list(kim.pc);
eq(v.items, [], 'no events yet'); eq(v.max, 5000); ok(v.g === undefined && v.sync === undefined, 'the answer has no Google state');
let a = add(kim.pc, { title: '  치과  ', day: dayKey(1), t: '15:30', mins: 45, note: '스케일링', tz: TZ });
ok(/^e[0-9a-f]{8}$/.test(a.id), 'an id'); eq(a.item.title, '치과', 'trimmed'); eq(a.item.mins, 45); eq(a.item.rem, 10, 'a timed event reminds 10 minutes before by default');
v = list(kim.pc);
eq(v.items.length, 1); eq(v.items[0].day, dayKey(1)); eq(v.items[0].t, '15:30'); eq(v.tz, TZ);
// all day: no time, endDay a span, reminder off by default
a = add(kim.phone, { title: '여행', day: dayKey(3), endDay: dayKey(5) });
eq(a.item.t, ''); eq(a.item.mins, 0); eq(a.item.rem, -1); eq(a.item.endDay, dayKey(5));
v = list(kim.pc);
eq(titles(v), ['치과', '여행']); eq(v.items[1].endDay, dayKey(5));
// a repeated request id is answered and nothing is added twice; an offline add names its id
const rr = req(); add(kim.pc, { title: '한 번만', day: dayKey(2) }, rr);
a = add(kim.pc, { title: '한 번만', day: dayKey(2) }, rr); ok(a.repeat, 'the same request id again'); eq(list(kim.pc).items.length, 3);
a = add(kim.pc, { title: '오프라인', day: dayKey(2), id: 'e0ff11e0a' }); eq(a.id, 'e0ff11e0a');
a = add(kim.phone, { title: '오프라인', day: dayKey(2), id: 'e0ff11e0a' }); ok(a.repeat && a.id === 'e0ff11e0a', 'a known id is that add again');
eq(list(kim.pc).items.length, 4);
a = add(kim.pc, { title: '엉터리 아이디', day: dayKey(2), id: 'bogus' }); ok(/^e[0-9a-f]{8}$/.test(a.id) && a.id !== 'bogus', 'a malformed id is ignored');
dev(kim.pc, 'calDel', req(), a.id); dev(kim.pc, 'calDel', req(), 'e0ff11e0a');
// both devices and the web page read the same events
eq(titles(webList(kim)), titles(list(kim.phone)));
ok(web(kim, 'status').calSeq > 0, 'status carries calSeq');
refuses(() => dev(kim.pc, 'get', 'cal'), /calList/, 'get does not hand out the calendar');
refuses(() => dev(kim.pc, 'put', 'cal', { items: [] }), /server only/, 'put refuses it');
{   // wait carries the seq, never the events
  fresh();
  const w = J(env.API_.wait(kim.pc, 0, 0));
  ok(w.docs.cal && w.docs.cal.seq > 0 && w.docs.cal.value === undefined && Object.keys(w.docs.cal).length === 1, 'wait: only {seq} for the calendar');
}
// validation
refuses(() => add(kim.pc, { title: '', day: dayKey(1) }), /1~200자/, 'empty title');
refuses(() => add(kim.pc, { title: '가'.repeat(201), day: dayKey(1) }), /1~200자/, 'title over 200');
refuses(() => add(kim.pc, { title: 'a\u0007b', day: dayKey(1) }), /1~200자/, 'control character');
refuses(() => add(kim.pc, { title: 'x' }), /날짜/, 'a day is required');
refuses(() => add(kim.pc, { title: 'x', day: '2026-02-30' }), /날짜/, 'a day that does not exist');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(11 * 366) }), /날짜/, 'past ten years ahead');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(1), t: '25:00' }), /시간/, 'a bad time');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(1), t: '10:00', mins: 20000 }), /시간/, 'too long');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(1), rep: 'hour' }), /반복/, 'a bad repeat');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(5), rep: 'week', until: dayKey(1) }), /반복/, 'until before the start');
refuses(() => add(kim.pc, { title: 'x', day: dayKey(1), note: '가'.repeat(2001) }), /2000자/, 'note over 2000');
refuses(() => dev(kim.pc, 'calAdd', 'x', { title: 'a', day: dayKey(1) }), /요청 번호/, 'request id too short');
refuses(() => dev(kim.pc, 'calSet', req(), 'e00000000', { title: 'x' }), /찾지 못했어요/, 'an unknown event');
refuses(() => dev(kim.pc, 'calList', '2026-13-01', '2026-13-05'), /기간/, 'a bad range');
refuses(() => dev(kim.pc, 'calList', dayKey(0), dayKey(500)), /기간/, 'a range over 400 days');
a = add(kim.pc, { title: '메모', day: dayKey(1), note: '가'.repeat(2000) }); eq(a.item.note.length, 2000, 'a 2000-character note fits');
dev(kim.pc, 'calDel', req(), a.id);
// edit in place: merged per event, the other keeps its value
const tooth = list(kim.pc).items.find(i => i.title === '치과').id, trip = list(kim.pc).items.find(i => i.title === '여행').id;
dev(kim.phone, 'calSet', req(), tooth, { t: '16:00', title: '치과 예약' });
dev(kim.pc, 'calSet', req(), trip, { endDay: dayKey(6), color: 4, rem: 60 });
v = list(kim.pc);
eq(v.items.find(i => i.id === tooth).t, '16:00'); eq(v.items.find(i => i.id === tooth).mins, 45, 'mins stays');
eq(v.items.find(i => i.id === trip).endDay, dayKey(6)); eq(v.items.find(i => i.id === trip).color, 4);
refuses(() => dev(kim.pc, 'calSet', req(), tooth, {}), /바꿀 내용/, 'nothing to change');
dev(kim.pc, 'calSet', req(), tooth, { t: '' }); eq(list(kim.pc).items.find(i => i.id === tooth).t, '', 'a timed event becomes all day');
dev(kim.pc, 'calSet', req(), tooth, { t: '09:00' }); eq(list(kim.pc).items.find(i => i.id === tooth).mins, 60, 'and back, with the default length');
// another account sees nothing
eq(list(mia.pc).items, [], 'another account has its own calendar');
refuses(() => dev(mia.pc, 'calSet', req(), tooth, { title: 'x' }), /찾지 못했어요/, 'and cannot change ours');

/* ======================================================================== repeats */
const rep0 = dev(kim.pc, 'calAdd', req(), { title: '운동', day: dayKey(0), t: '07:00', rep: 'week' }).id;
let occ = list(kim.pc, 0, 28).items.filter(i => i.id === rep0).map(i => i.day);
eq(occ, [dayKey(0), dayKey(7), dayKey(14), dayKey(21), dayKey(28)], 'weekly');
occ = list(kim.pc, 8, 20).items.filter(i => i.id === rep0).map(i => i.day); eq(occ, [dayKey(14)], 'a window far from the start');
dev(kim.pc, 'calDel', req(), rep0, dayKey(7));
occ = list(kim.pc, 0, 28).items.filter(i => i.id === rep0).map(i => i.day); eq(occ, [dayKey(0), dayKey(14), dayKey(21), dayKey(28)], 'one day left out');
dev(kim.pc, 'calDel', req(), rep0, dayKey(0));
eq(doc(kim).items.find(i => i.id === rep0).day, dayKey(14), 'the first day goes: the repeat starts at its next day');
dev(kim.pc, 'calSet', req(), rep0, { until: dayKey(21) });
occ = list(kim.pc, 0, 60).items.filter(i => i.id === rep0).map(i => i.day); eq(occ, [dayKey(14), dayKey(21)], 'until');
dev(kim.pc, 'calDel', req(), rep0);
eq(list(kim.pc, 0, 60).items.some(i => i.id === rep0), false, 'the whole repeat deleted');
const dd = dev(kim.pc, 'calAdd', req(), { title: '매일 약', day: dayKey(0), rep: 'day' }).id;
eq(list(kim.pc, 0, 9).items.filter(i => i.id === dd).length, 10, 'daily');
dev(kim.pc, 'calDel', req(), dd);
{   // months and years: the 31st is skipped in a short month, Feb 29 in a plain year (as Google does)
  const m31 = dev(kim.pc, 'calAdd', req(), { title: '월말', day: '2027-01-31', rep: 'month' }).id;
  const o = dev(kim.pc, 'calList', '2027-01-01', '2027-06-30').items.filter(i => i.id === m31).map(i => i.day);
  eq(o, ['2027-01-31', '2027-03-31', '2027-05-31'], 'the 31st: months without it are skipped');
  const y = dev(kim.pc, 'calAdd', req(), { title: '윤일', day: '2028-02-29', rep: 'year' }).id;
  eq(dev(kim.pc, 'calList', '2028-01-01', '2028-12-31').items.filter(i => i.id === y).map(i => i.day), ['2028-02-29'], 'Feb 29 in a leap year');
  eq(dev(kim.pc, 'calList', '2029-01-01', '2029-12-31').items.filter(i => i.id === y).length, 0, 'and not in a plain year');
  dev(kim.pc, 'calDel', req(), m31); dev(kim.pc, 'calDel', req(), y);
  // a long event across midnight shows up the day before it ends
  const nt = dev(kim.pc, 'calAdd', req(), { title: '야간', day: dayKey(10), t: '23:00', mins: 180 }).id;
  const ov = list(kim.pc, 11, 12).items.find(i => i.id === nt);
  eq(ov && ov.endDay, dayKey(11), 'a timed event past midnight reports its last day'); dev(kim.pc, 'calDel', req(), nt);
}
// the upcoming reminders: events within 3 days that ask for one
{
  const f = dev(kim.pc, 'calAdd', req(), { title: '곧', day: dayKey(0), t: '23:59', rem: 30 }).id;
  v = list(kim.pc);
  const fr = v.fires.find(x => x.id === f);
  ok(fr && fr.rem === 30 && fr.at === fr.start - 30 * 60000, 'a reminder fire: start minus 30 minutes');
  dev(kim.pc, 'calSet', req(), f, { rem: -1 }); ok(!list(kim.pc).fires.some(x => x.id === f), 'no reminder, no fire');
  dev(kim.pc, 'calDel', req(), f);
  // a reminder of days: the start is 6 days away, the reminder (5 days before) is due in a day, so it is listed now; one due in 5 days is not
  const far = dev(kim.pc, 'calAdd', req(), { title: '멀리', day: dayKey(6), t: '23:59', rem: 7200 }).id;
  const wk = dev(kim.pc, 'calAdd', req(), { title: '주간', day: dayKey(9), t: '23:59', rem: 10080 }).id;
  const nf = dev(kim.pc, 'calAdd', req(), { title: '아직', day: dayKey(9), t: '23:59', rem: 1440 }).id;
  v = list(kim.pc);
  const ff = v.fires.find(x => x.id === far), fw = v.fires.find(x => x.id === wk);
  ok(ff && ff.at === ff.start - 7200 * 60000, 'a reminder 5 days before a start 6 days away is a fire');
  ok(fw && fw.at === fw.start - 10080 * 60000, 'a week-long reminder is found too');
  ok(!v.fires.some(x => x.id === nf), 'a reminder due after 3 days is not listed yet');
  [far, wk, nf].forEach(i => dev(kim.pc, 'calDel', req(), i));
  // 시작할 때: the reminder is due at the start itself, so it is still listed a minute later, and not 11 minutes later
  const z = dev(kim.pc, 'calAdd', req(), { title: '시작', day: dayKey(0), t: '23:59', rem: 0 }).id;
  const zs = list(kim.pc).fires.find(x => x.id === z).start;
  setNow(zs + 60000); ok(list(kim.pc).fires.some(x => x.id === z), 'a reminder at the start is listed just after it');
  setNow(zs + 11 * 60000); ok(!list(kim.pc).fires.some(x => x.id === z), 'and not 11 minutes after it');
  dev(kim.pc, 'calDel', req(), z);
}

/* ======================================================================== one line */
setNow(Date.parse('2026-12-11T01:00:00Z'));   // Fri 2026-12-11 10:00 in Seoul
const P = t => dev(kim.pc, 'calParse', t, TZ);
eq([P('내일 7시 반 기상').day, P('내일 7시 반 기상').t, P('내일 7시 반 기상').title], ['2026-12-12', '07:30', '기상']);
eq([P('내일 오후 3시 치과 1시간').t, P('내일 오후 3시 치과 1시간').mins, P('내일 오후 3시 치과 1시간').title], ['15:00', 60, '치과']);
eq([P('내일 3시 미팅 30분').t, P('내일 3시 미팅 30분').mins], ['15:00', 30]);
eq([P('12월 25일 가족 모임').day, P('12월 25일 가족 모임').t, P('12월 25일 가족 모임').title], ['2026-12-25', '', '가족 모임']);
eq([P('1월 3일 시험').day], ['2027-01-03'], 'a date far past means next year');
eq([P('매주 월요일 10시 스탠드업').day, P('매주 월요일 10시 스탠드업').rep, P('매주 월요일 10시 스탠드업').t], ['2026-12-14', 'week', '10:00']);
eq([P('매일 아침 9시 약').rep, P('매일 아침 9시 약').t], ['day', '09:00']);
eq([P('다음 주 수요일 점심').day], ['2026-12-16'], 'next week\'s Wednesday');
eq([P('tomorrow 5pm call mom').day, P('tomorrow 5pm call mom').t, P('tomorrow 5pm call mom').title], ['2026-12-12', '17:00', 'call mom']);
eq([P('치과 예약').day, P('치과 예약').t], ['2026-12-11', ''], 'no date and no time: all day today');
eq(dev(kim.pc, 'calParse', '치과 3시', TZ, '2026-12-20').day, '2026-12-20', 'no day named: the base day');
eq(dev(kim.pc, 'calParse', '내일 치과', TZ, '2026-12-20').day, '2026-12-12', 'a named day beats the base');
eq(dev(kim.pc, 'calParse', '오늘 치과', TZ, '2026-12-20').day, '2026-12-11', 'today means today');
eq(dev(kim.pc, 'calParse', '치과', TZ, 'garbage').day, '2026-12-11', 'a bad base is ignored');
refuses(() => P('   '), /알아듣지/, 'empty'); refuses(() => P('2월 30일 시험'), /알아듣지/, 'a date that does not exist');
setNow(Date.now());

/* ======================================================================== Google sync is gone (2026-12-14) */
{
  // a calendar stored while Google sync existed: its events read as ordinary ones, and the next write leaves no Google field behind
  const gil = account('gil', 'gil@example.com', ['pc', 'phone']);
  const old = (id, title, extra) => Object.assign({ id, title, day: dayKey(1), t: '10:00', mins: 30, rem: 10, upd: 5 }, extra);
  env.write_(env.docKey_(gil.aid, 'cal'), { seq: 1, value: { items: [
    old('e00000001', '구글에서 온 일정', { gid: 'g1', etag: '"x"', gsync: 5, gup: 1, ro: 1, nc: 1 }), old('e00000002', '그냥 일정', { gid: 'am1', etag: '"y"' })],
    reqs: [], tz: TZ, sync: 'google', gone: [{ id: 'e00000003', gid: 'am3', etag: '"z"', ins: 0 }], g: { state: 'ok', last: 1 } }, at: 1, by: 'x' });
  let gv = list(gil.pc);
  eq(gv.items.map(i => i.title), ['구글에서 온 일정', '그냥 일정'], 'a stored Google calendar still reads');
  ok(gv.g === undefined && gv.sync === undefined && gv.items.every(i => i.ro === undefined && i.gid === undefined && i.nc === undefined), 'and shows no Google state');
  dev(gil.phone, 'calSet', req(), 'e00000001', { title: '고쳤어요', note: '여기서 고쳐요' });
  eq(list(gil.pc).items.map(i => i.title), ['고쳤어요', '그냥 일정'], 'an event that came from Google is an ordinary one: it can be edited');
  const d = doc(gil);
  eq(Object.keys(d).sort(), ['items', 'reqs', 'tz'], 'the write dropped sync / gone / g');
  ok(d.items.every(i => i.gid === undefined && i.etag === undefined && i.ro === undefined), 'and the events\' Google fields');
  // an old build's calSync (its Google switch): no error, no sync, only its zone is kept
  let r = dev(gil.pc, 'calSync', req(), 'google', 'Asia/Tokyo');
  ok(r && r.g === undefined && r.sync === undefined && r.n === undefined, 'calSync google answers, with no sync');
  eq(doc(gil).tz, 'Asia/Tokyo', 'its zone is kept');
  eq(Object.keys(doc(gil)).sort(), ['items', 'reqs', 'tz'], 'and no Google state came back');
  r = web(gil, 'calSync', req(), 'aimon', TZ);
  ok(r && r.g === undefined, 'calSync aimon answers too');
  eq(list(gil.pc).items.length, 2, 'no event was touched');
}

/* ======================================================================== the list is bounded */
{
  const kay = account('kay', 'kay@example.com', ['pc']);
  const M = (t, extra = {}) => dev(kay.pc, 'calAdd', req(), { title: t, day: dayKey(0), tz: TZ, rep: 'day', ...extra });
  for (let i = 0; i < 13; i++) M('긴 메모 ' + i, { note: '가'.repeat(2000), t: '09:' + String(10 + i) });
  let v6 = dev(kay.pc, 'calList', dayKey(0), dayKey(41));
  ok(JSON.stringify(v6).length < 1048576, '13 daily events with 2,000-character notes fit the 1 MiB a client reads: ' + JSON.stringify(v6).length);
  eq(v6.items.length, 546, 'every occurrence is there'); eq(v6.cut, '', 'nothing cut'); eq(Object.keys(v6.notes).length, 13, 'the notes come once per event');
  ok(v6.items.every(i => i.note === undefined && !i.nn), 'and not in every row');
  eq(v6.notes[v6.items[0].id].length, 2000);
  for (let i = 0; i < 100; i++) M('많은 일정 ' + i, { note: '나'.repeat(2000), t: '10:' + String(i % 60).padStart(2, '0') });
  v6 = dev(kay.pc, 'calList', dayKey(0), dayKey(41));
  ok(JSON.stringify(v6).length < 1048576, 'a range with far too much is still under 1 MiB: ' + JSON.stringify(v6).length);
  ok(v6.cut > dayKey(0) && v6.cut <= dayKey(41), 'it says where it was cut: ' + v6.cut);
  ok(v6.items.every(i => i.day < v6.cut), 'only whole days before the cut are listed');
  ok(v6.items.some(i => i.nn), 'an event whose note did not fit is marked'); ok(Object.keys(v6.notes).length < 113);
  const nxt = dev(kay.pc, 'calList', v6.cut, dayKey(41));
  ok(nxt.items.length > 0 && nxt.items[0].day === v6.cut, 'asking again from the cut continues');
}

/* ======================================================================== many events */
{
  const bob = account('bob', 'bob@example.com');
  const items = [];
  for (let i = 0; i < 5000; i++) items.push({ id: 'e' + i.toString(16).padStart(8, '0'), title: '일정 ' + i, day: env.calKey_(env.calToday_(clock, TZ) + (i % 400)), t: i % 3 ? '09:00' : '', mins: 30, rem: -1, upd: 1 });
  env.write_(env.docKey_(bob.aid, 'cal'), { seq: 1, value: { items, reqs: [], tz: TZ }, at: 1, by: 'x' });
  const t0 = RealDate.now();
  const v5 = dev(bob.pc, 'calList', dayKey(0), dayKey(30));
  ok(v5.items.length > 300 && v5.n === 5000, 'a month out of 5,000 events');
  ok(RealDate.now() - t0 < 1500, 'a month of 5,000 events lists fast: ' + (RealDate.now() - t0) + ' ms');
  refuses(() => dev(bob.pc, 'calAdd', req(), { title: '6000번째', day: dayKey(1) }), /5000개/, 'the 5,001st event is refused');
  eq(dev(bob.pc, 'calList', dayKey(0), dayKey(30)).n, 5000, 'and nothing changed');
  dev(bob.pc, 'calDel', req(), items.slice(0, 100).map(i => i.id));
  eq(dev(bob.pc, 'calList', dayKey(0), dayKey(1)).n, 4900, 'a hundred deleted in one call');
  ok(!/"items"/.test(JSON.stringify(J(env.API_.wait(bob.pc, 0, 0)).docs.cal)), 'wait still carries no events');
}

console.log('cal test: ' + checks + ' checks passed');
