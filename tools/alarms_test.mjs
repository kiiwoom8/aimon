import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const BACKUP = 'cd'.repeat(32), SECRET = 'ab'.repeat(32);
const FILES = ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'];
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { assert.ok(Buffer.byteLength(v) < (/:(notes|notedraft|alarms)$/.test(k) ? 256 * 1024 : 9000), 'a property over its limit: ' + k); data.set(k, v); },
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

const MIN = 60000, HOUR = 60 * MIN, DAY = 24 * HOUR;
const kst = (y, m, d, h = 0, i = 0) => RealDate.UTC(y, m - 1, d, h - 9, i);   // a Seoul clock time
setNow(kst(2026, 12, 11, 14, 30));   // a Friday
const kim = account('kim', 'kim@example.com', ['pc', 'android']);
const mia = account('mia', 'mia@example.com');

/* ======================================================================== plain words */
const said = (text, tz) => dev(kim.pc, 'alarmParse', { text, tz });
const when = (text, ms, label = '') => { const p = said(text); eq([p.kind, p.days, p.at, p.next, p.label], ['alarm', 0, ms, ms, label], text); };
const timer = (text, mins, label = '') => { const p = said(text); eq([p.kind, p.mins, p.label], ['timer', mins, label], text); };
const rep = (text, days, t, label = '', hol = 0) => { const p = said(text); eq([p.kind, p.days, p.t, p.label, p.hol], ['alarm', days, t, label, hol], text); };
const WD = { mon: 1, tue: 2, wed: 4, thu: 8, fri: 16, sat: 32, sun: 64 };
timer('20분 뒤 라면', 20, '라면'); timer('25m', 25); timer('in 1h 30m tea', 90, 'tea'); timer('1시간 반 뒤', 90); timer('한시간 뒤 빨래', 60, '빨래');
timer('90초', 1.5); timer('십분 뒤', 10); timer('10분 타이머', 10); timer('20分後 ラーメン', 20, 'ラーメン'); timer('1h30m', 90);
when('7시 반', kst(2026, 12, 11, 19, 30)); when('오후 3:30', kst(2026, 12, 11, 15, 30)); when('7:30pm', kst(2026, 12, 11, 19, 30));
when('정오', kst(2026, 12, 12, 12)); when('자정', kst(2026, 12, 12)); when('밤 12시', kst(2026, 12, 12)); when('오늘 밤 1시', kst(2026, 12, 12, 1));
when('내일 7시 반 기상', kst(2026, 12, 12, 7, 30), '기상'); when('모레 오후 2시 치과', kst(2026, 12, 13, 14), '치과');
when('금요일 3시 회의', kst(2026, 12, 11, 15), '회의'); when('금요일 2시 회의', kst(2026, 12, 18, 14), '회의'); when('다음주 월요일 9시', kst(2026, 12, 14, 9));
when('12월 25일 10시', kst(2026, 12, 25, 10)); when('12/25 8:00', kst(2026, 12, 25, 8)); when('11월 11일 11:11', kst(2027, 11, 11, 11, 11));
when('tomorrow 9 am call mom', kst(2026, 12, 12, 9), 'call mom'); when('friday 6pm', kst(2026, 12, 11, 18)); when('wake me up at 6:45 tomorrow', kst(2026, 12, 12, 6, 45));
when('7시 저녁 약', kst(2026, 12, 11, 19), '저녁 약'); when('토목 공사 3시', kst(2026, 12, 11, 15), '토목 공사'); when('set an alarm for 8am', kst(2026, 12, 12, 8));
when('7', kst(2026, 12, 11, 19)); when('07:30', kst(2026, 12, 12, 7, 30)); when('明日7時半 起床', kst(2026, 12, 12, 7, 30), '起床');
when('3시 15분 전 회의', kst(2026, 12, 11, 14, 45), '회의'); when('6시 10분 전', kst(2026, 12, 11, 17, 50)); when('오후 1시 5분 전', kst(2026, 12, 12, 12, 55)); when('오후 12시 10분 전', kst(2026, 12, 12, 11, 50)); when('내일 오전 열시 10분 전', kst(2026, 12, 12, 9, 50));
rep('매일 7시 기상', 127, '07:00', '기상'); rep('평일 오전 8시 공휴일 빼고 출근', 31, '08:00', '출근', 1); rep('주말 9시', 96, '09:00');
rep('월수금 저녁 8시 운동', WD.mon | WD.wed | WD.fri, '20:00', '운동'); rep('every mon wed 7am gym', WD.mon | WD.wed, '07:00', 'gym');
rep('weekdays 8:15 except holidays', 31, '08:15', '', 1); rep('월~금 6:30', 31, '06:30'); rep('매주 화요일 오후 4시', WD.tue, '16:00'); rep('매일 3시', 127, '15:00');
for (const bad of ['', '   ', '회의', '2월 30일 7시', '25:99', '0분 뒤', '10분 전', '2시간마다', '30분마다 물', '매월 1일 9시', 'every 2 hours', 'x'.repeat(300)]) refuses(() => said(bad), /invalid_argument: .*20분 뒤/, 'understood ' + bad);
refuses(() => said('2020-01-01 7시'), /invalid_argument/);
// the phrase is read on the account's clock; a zone-hiding browser (UTC) moves nothing
eq(said('7pm', 'America/New_York').at, RealDate.UTC(2026, 11, 12, 0), 'New York');
eq(said('7pm', 'Etc/UTC').at, kst(2026, 12, 11, 19)); eq(said('7pm', 'UTC').at, kst(2026, 12, 11, 19)); eq(said('7pm', 'No/Where').at, kst(2026, 12, 11, 19));
const two = said('7시');
eq(two.now, clock);
eq(dev(kim.pc, 'alarms').items, [], 'reading words writes nothing');

/* ======================================================================== add, change, delete */
let v = dev(kim.pc, 'alarms');
eq([v.seq, v.tz, v.phone, v.armed, v.max, v.now], [0, 'Asia/Seoul', 1, 0, 30, clock]);
const add = (who, a) => { const x = dev(who, 'alarmAdd', { req: req(), ...a }); return [x.items.find(i => i.id === x.id), x]; };
const set = (id, patch, who = kim.pc) => dev(who, 'alarmSet', { req: req(), id, patch }).items.find(i => i.id === id);
const done = (id, at, act, who = kim.pc, w) => dev(who, 'alarmDone', { req: req(), id, at, act, w }).items.find(i => i.id === id);
const del = id => dev(kim.pc, 'alarmDel', { req: req(), id });
const get = id => dev(kim.pc, 'alarms').items.find(i => i.id === id);

// Custom tone metadata round-trips on both surfaces and rejects invalid selections.
{
  const tone = { k: 'a'.repeat(64), n: 'wake.flac', s: 1200, e: 181200 };
  const begin = dev(kim.pc, 'alarmToneBegin', { k: tone.k, n: tone.n, size: 123 });
  ok(begin.url.includes('/parcel/tone-up/'), 'upload URL');
  refuses(() => dev(kim.pc, 'alarmToneFinish', { k: tone.k, r: '0'.repeat(64) }), /invalid_argument/, 'bad receipt');
  refuses(() => dev(mia.pc, 'alarmToneGet', { k: tone.k }), /not_found/, 'other account cannot get tone');
  const receipt = createHmac('sha256', BACKUP).update('tone-ok\n' + env.toneAccount_(kim.aid) + '\n' + tone.k + '\n123\n' + begin.exp).digest('hex');
  dev(kim.pc, 'alarmToneFinish', { k: tone.k, r: receipt });
  ok(dev(kim.pc, 'alarmToneGet', { k: tone.k }).url.includes('/parcel/tone/'), 'download URL');
  eq(dev(kim.pc, 'alarmToneBegin', { k: tone.k, n: tone.n, size: 123 }).have, true, 'deduplicated upload');
  const [item] = add(kim.pc, { alarm: { t: '07:00', tone } });
  eq(item.tone, tone, 'custom tone on add');
  eq(web(kim, 'alarms').items.find(i => i.id === item.id).tone, tone, 'web sees custom tone');
  for (const bad of [{ ...tone, e: 181201 }, { ...tone, s: -1 }, { ...tone, e: 1200 },
    { ...tone, n: 'wake.ogg' }, { ...tone, k: 'bad' }])
    refuses(() => set(item.id, { tone: bad }), /invalid_argument/, 'invalid tone');
  ok(!set(item.id, { tone: { ...tone, n: '../wake.wav' } }).tone.n.includes('/'), 'a path-like name is stored with no separator');
  eq(set(item.id, { tone: null }).tone, null, 'clear custom tone');
  dev(kim.pc, 'alarmDel', { req: req(), id: item.id });
  const beforeGc = clock;
  later(29 * DAY);
  ok(!env.toneGcPlan_().some(x => x.k === tone.k), 'unused tone kept for 30 days');
  later(2 * DAY);
  const plan = env.toneGcPlan_();
  ok(plan.some(x => x.k === tone.k), 'unused tone scheduled for cleanup');
  refuses(() => add(kim.pc, { alarm: { t: '07:00', tone } }), /not_found/, 'cannot attach tone during cleanup');
  ok(env.toneGcApply_(kim.aid, tone.k), 'completed cleanup removes metadata');
  dev(kim.pc, 'alarmToneBegin', { k: tone.k, n: tone.n, size: 123 });
  refuses(() => dev(kim.pc, 'alarmToneFinish', { k: tone.k, r: receipt }), /invalid_argument/, 'old receipt cannot be replayed');
  setNow(beforeGc);
}

// Names another device saves as they are (over 120 characters, a ':' in a title) are normalized, not refused: Begin, Finish
// and an alarm all take the name, and the alarm and the list show the same stored name.
{
  const long = 'Artist - Album - 01 - Title (feat. X) [Remastered] ' + 'x'.repeat(100) + '.flac';
  const colon = 'Mix: Live 2.mp3';
  for (const [k, raw] of [['c'.repeat(64), long], ['d'.repeat(64), colon]]) {
    const begin = dev(kim.pc, 'alarmToneBegin', { k, n: raw, size: 123 });
    ok(begin.url.includes('/parcel/tone-up/'), 'upload of a name another device sends: ' + raw.slice(0, 20));
    const r = createHmac('sha256', BACKUP).update('tone-ok\n' + env.toneAccount_(kim.aid) + '\n' + k + '\n123\n' + begin.exp).digest('hex');
    dev(kim.pc, 'alarmToneFinish', { k, r });
    const stored = dev(kim.pc, 'alarmToneList', {}).find(x => x.k === k);
    ok(stored && stored.n.length <= 120 && !stored.n.includes(':') && stored.n.endsWith(raw.slice(-5)), 'stored name is normalized: ' + (stored && stored.n));
    const [item] = add(kim.pc, { alarm: { t: '08:00', tone: { k, n: raw, s: 0, e: 1000 } } });
    eq(item.tone, { k, n: stored.n, s: 0, e: 1000 }, 'alarm stores the same normalized name');
    dev(kim.pc, 'alarmDel', { req: req(), id: item.id });
  }
}


const r1 = req();
v = dev(kim.phone, 'alarmAdd', { req: r1, text: '내일 7시 기상' });
const id1 = v.id;
ok(/^a[0-9a-f]{8}$/.test(id1), 'an id');
eq([v.items[0].fires, v.items[0].rise, v.items[0].hol, v.items[0].snz, v.items[0].dev, v.items[0].on], [[kst(2026, 12, 12, 7)], 1, 0, 5, 'auto', 1]);
eq(v.items[0].rev, v.seq, 'the add is the revision');
v = dev(kim.phone, 'alarmAdd', { req: r1, text: '내일 7시 기상' });
ok(v.repeat && v.items.length === 1, 'a repeated request id adds nothing');
eq(web(kim, 'alarms').items.length, 1, 'the page sees it'); eq(web(kim, 'status').alarmsSeq, v.seq);
eq(web(kim, 'alarmSet', { req: req(), id: id1, patch: { label: '일어나기' } }).items[0].label, '일어나기');
eq(dev(mia.pc, 'alarms').items, [], "another account's stay apart");
refuses(() => dev(mia.pc, 'alarmSet', { req: req(), id: id1, patch: { on: 0 } }), /not_found/);
refuses(() => dev(kim.pc, 'put', 'alarms', { items: [] }), /invalid|permission|denied|server/i, 'put writes alarms');
refuses(() => WEB.alarms('nope', []), /./, 'no session');
for (const a of [undefined, null, {}, { req: 'x' }, { req: 'a b c d e f' }]) refuses(() => dev(kim.pc, 'alarmAdd', a), /invalid_argument/);
for (const alarm of [{}, { kind: 'timer' }, { kind: 'timer', mins: 0 }, { kind: 'timer', mins: 1e9 }, { t: '25:00' }, { t: '7:00' }, { at: clock - 1 }, { at: clock + 1000 * DAY },
  { t: '07:00', days: 128 }, { t: '07:00', days: 'x' }, { t: '07:00', dev: 'tv' }, { t: '07:00', snz: 31 }, { t: '07:00', rise: 2 }, { t: '07:00', label: 'x'.repeat(61) }])
  refuses(() => add(kim.pc, { alarm }), /invalid_argument/, JSON.stringify(alarm));
for (const patch of [{}, null, { nope: 1 }, { t: 'x' }, { days: -1 }, { at: 5 }]) refuses(() => set(id1, patch), /invalid_argument/, JSON.stringify(patch));
eq(get(id1).fires, [kst(2026, 12, 12, 7)], 'a refused change left it');
del(id1);
eq(dev(kim.pc, 'alarms').items, []);
// full
for (let i = 0; i < 30; i++) add(kim.pc, { alarm: { t: '07:00', days: 127, label: '가'.repeat(60) } });
refuses(() => add(kim.pc, { text: '8시' }), /busy: .*30/);
v = dev(kim.pc, 'alarms');
eq(v.items.length, 30); eq(v.items[0].fires.length, 16);
for (const i of v.items) del(i.id);

/* ======================================================================== the times it rings */
let [a] = add(kim.pc, { alarm: { t: '08:00', days: 31 } });
eq(a.fires.slice(0, 3), [kst(2026, 12, 14, 8), kst(2026, 12, 15, 8), kst(2026, 12, 16, 8)], 'weekdays');
eq(set(a.id, { skipNext: 1 }).fires[0], kst(2026, 12, 15, 8)); eq(get(a.id).skip, kst(2026, 12, 14, 8));
eq(set(a.id, { skipNext: 0 }).fires[0], kst(2026, 12, 14, 8), 'the skip taken back');
set(a.id, { skipNext: 1 });
eq([set(a.id, { t: '09:00' }).skip, get(a.id).fires[0]], [0, kst(2026, 12, 14, 9)], 'a new time clears the skip');
set(a.id, { skipNext: 1 }); eq(set(a.id, { days: 127 }).skip, 0, 'new days clear it');
set(a.id, { skipNext: 1 }); eq(set(a.id, { hol: 1 }).skip, kst(2026, 12, 12, 9), 'the holiday switch keeps it');
eq(set(a.id, { label: 'x' }).skip, kst(2026, 12, 12, 9), 'a label keeps it');
eq(set(a.id, { on: 0 }).fires, []);
del(a.id);
[a] = add(kim.pc, { alarm: { t: '08:00', days: 127, hol: 1 } });
ok(!get(a.id).fires.includes(kst(2026, 12, 25, 8)) && get(a.id).fires.includes(kst(2026, 12, 26, 8)), 'Christmas is left out');
const FIXED = now => { setNow(now); return get(a.id).fires; };
for (const [y, m, d] of [[2027, 2, 9], [2027, 5, 3], [2027, 7, 19], [2027, 8, 16], [2027, 10, 4], [2027, 12, 27]]) {
  eq(FIXED(kst(y, m, d, 1))[0], kst(y, m, d, 8) + DAY, 'a substitute holiday ' + m + '/' + d);
}
eq(FIXED(kst(2028, 1, 1, 1))[0], kst(2028, 1, 1, 8), 'a year with no table rings');
eq(set(a.id, { hol: 0 }).fires[0], kst(2028, 1, 1, 8));
del(a.id);
// taking a skip or the holidays' rest back does not ring the time that was left out
for (const [first, back] of [[{ skipNext: 1 }, { skipNext: 0 }], [{ skipNext: 1 }, { skipNext: 1 }], [{ skipNext: 1 }, { hol: 1 }], [{ hol: 1 }, { hol: 0 }]]) {
  setNow(kst(2027, 5, 5, 7, 50));   // a holiday
  [a] = add(kim.pc, { alarm: { t: '08:00', days: 127 } });
  set(a.id, first);
  setNow(kst(2027, 5, 5, 8, 5));
  ok(set(a.id, back).fires[0] > clock, JSON.stringify(back) + ' rang the past');
  del(a.id);
}
// summer time: 7:00 stays 7:00 on the clock
setNow(RealDate.UTC(2027, 2, 13, 18));   // the day before New York's clocks go forward
v = dev(kim.pc, 'alarmAdd', { req: req(), tz: 'America/New_York', alarm: { t: '07:00', days: 127 } });
eq(v.items[0].fires.slice(0, 2), [RealDate.UTC(2027, 2, 14, 11), RealDate.UTC(2027, 2, 15, 11)], 'EDT'); eq(v.tz, 'America/New_York');
setNow(RealDate.UTC(2027, 2, 12, 18));
dev(kim.pc, 'alarmSet', { req: req(), id: v.id, tz: 'Asia/Seoul', patch: { t: '07:00' } });
del(v.id);

/* ======================================================================== ringing: stop, again, late */
setNow(kst(2026, 12, 14, 7, 59));
[a] = add(kim.pc, { alarm: { t: '08:00', label: '출근' } });
const eight = kst(2026, 12, 14, 8);
eq(a.fires, [eight]);
setNow(eight + 30 * MIN); eq(get(a.id).fires, [eight], 'half an hour late it is still there');
setNow(eight + 61 * MIN); eq([get(a.id).fires, get(a.id).on], [[], 0], 'over an hour late it is off');
eq(set(a.id, { on: 1 }).at, eight + DAY, 'on again = the next time of t');
setNow(eight + DAY - 2 * HOUR); eq(set(a.id, { t: '06:30' }).at, kst(2026, 12, 15, 6, 30), 'a new t = its next time');
eq(set(a.id, { t: '05:00' }).at, kst(2026, 12, 16, 5), 'a past t = tomorrow');
eq(set(a.id, { at: kst(2026, 12, 20, 9, 15) }).t, '09:15', 'at sets t');
eq(set(a.id, { days: 31 }).at, 0); eq(set(a.id, { days: 0, t: '08:00' }).at, eight + DAY);
// an edit just after the ring does not ring the past
del(a.id);

// stop
setNow(eight - MIN);
[a] = add(kim.pc, { alarm: { t: '08:00' } });
setNow(eight + 5000);
eq(done(a.id, eight, 'stop').on, 0, 'a stopped one-time alarm is off');
eq(done(a.id, eight, 'snooze', kim.phone).snooze, 0, 'a snooze after the stop is nothing');
del(a.id);
// repeating: the stop answers that fire alone
setNow(eight - MIN);
[a] = add(kim.pc, { alarm: { t: '08:00', days: 127, snz: 10 } });
setNow(eight + 5000);
eq([done(a.id, eight, 'stop').on, get(a.id).fires[0]], [1, eight + DAY]);
let seq = dev(kim.pc, 'alarms').seq;
done(a.id, eight, 'auto'); done(a.id, eight, 'missed'); done(a.id, eight, 'stop');
eq(dev(kim.pc, 'alarms').seq, seq, 'lower and equal answers write nothing');
// snooze, then stop of the original on another device clears the pending one
setNow(eight + DAY + 5000);
let s = done(a.id, eight + DAY, 'snooze');
eq([s.snooze, s.fires[0]], [eight + DAY + 5000 + 10 * MIN, eight + DAY + 5000 + 10 * MIN]);
eq(done(a.id, eight + DAY, 'auto', kim.phone).snooze, s.snooze, 'auto after a snooze is nothing');
eq(done(a.id, eight + DAY, 'stop', kim.phone).snooze, 0, 'stop beats the other device\'s snooze');
eq(get(a.id).fires[0], eight + 2 * DAY);
// auto, then snooze by hand moves it; the chain's origin still stops it later
setNow(eight + 2 * DAY + 3 * MIN);
s = done(a.id, eight + 2 * DAY, 'auto');
eq([s.autos, s.snooze], [1, clock + 10 * MIN], 'auto snoozes');
later(MIN);
s = done(a.id, eight + 2 * DAY, 'snooze', kim.phone);
eq([s.autos, s.snooze], [0, clock + 10 * MIN], 'a hand beats auto');
setNow(s.snooze + 1000);
const s2 = done(a.id, s.snooze, 'snooze');
eq(s2.snooze, clock + 10 * MIN, 'again');
eq(done(a.id, eight + 2 * DAY, 'stop', kim.phone).snooze, 0, 'the first ring\'s stop ends the chain');
// the snooze can be stopped before it rings again
setNow(eight + 3 * DAY + 1000);
s = done(a.id, eight + 3 * DAY, 'snooze');
eq([done(a.id, s.snooze, 'stop').snooze, get(a.id).fires[0]], [0, eight + 4 * DAY], 'stopped ahead');
// auto at most three times, then missed
setNow(eight + 4 * DAY + 3 * MIN);
let at = eight + 4 * DAY;
for (let i = 1; i <= 3; i++) { s = done(a.id, at, 'auto'); eq([s.autos, s.snooze > clock], [i, true]); at = s.snooze; setNow(at + 3 * MIN); }
s = done(a.id, at, 'auto');
eq([s.snooze, s.fires[0]], [0, eight + 5 * DAY], 'the fourth auto gives up');
// missed ends it
setNow(eight + 5 * DAY + 20 * MIN);
eq(done(a.id, eight + 5 * DAY, 'missed').snooze, 0); eq(get(a.id).fires[0], eight + 6 * DAY);
eq(done(a.id, eight + 5 * DAY, 'snooze').snooze, clock + 10 * MIN, 'a hand beats missed');
// an answer kept offline: both sides work out one snooze time
done(a.id, eight + 5 * DAY, 'stop');
setNow(eight + 6 * DAY + 5 * MIN);
eq(done(a.id, eight + 6 * DAY, 'snooze', kim.pc, eight + 6 * DAY + 2000).snooze, eight + 6 * DAY + 2000 + 10 * MIN);
eq(done(a.id, eight + 6 * DAY - DAY, 'stop').snooze > 0, true, 'a late answer about yesterday changes nothing');
for (const [t, act] of [[0, 'stop'], [NaN, 'stop'], [clock + HOUR, 'stop'], [eight + 6 * DAY, 'nope']]) refuses(() => done(a.id, t, act), /invalid_argument/);
eq(dev(kim.pc, 'alarmDone', { req: req(), id: 'a00000000', at: clock, act: 'stop' }).items.length, 1, 'a deleted alarm: the view');
// a change starts it afresh: the pending snooze is gone, nothing past rings
eq(set(a.id, { t: '08:01' }).snooze, 0); eq(get(a.id).fires[0], eight + 7 * DAY + MIN);
eq(set(a.id, { days: 0 }).on, 1);
del(a.id);
// a one-time alarm: the snooze keeps it on, the stop turns it off; stop after another device's auto
setNow(eight - MIN);
[a] = add(kim.pc, { alarm: { t: '08:00' } });
setNow(eight + 3 * MIN);
eq([done(a.id, eight, 'auto').on, get(a.id).fires.length], [1, 1]);
eq([done(a.id, eight, 'stop', kim.phone).on, get(a.id).fires], [0, []], 'off');
del(a.id);

/* ---- timers */
setNow(eight);
[a] = add(kim.phone, { text: '20분 뒤 라면' });
eq([a.kind, a.fires, a.label], ['timer', [eight + 20 * MIN], '라면']);
later(5 * MIN);
eq(set(a.id, { on: 0 }).fires, []); eq(set(a.id, { on: 1 }).fires, [clock + 20 * MIN], 'on = again with its length');
eq(set(a.id, { mins: 3 }).fires, [clock + 3 * MIN]);
later(3 * MIN + 1000);
const ring = get(a.id).fires[0];
done(a.id, ring, 'snooze'); eq(get(a.id).fires, [clock + 5 * MIN]);
done(a.id, ring, 'stop'); ok(!get(a.id), 'a stopped timer is gone');
[a] = add(kim.phone, { text: '1분' });
later(62 * MIN); ok(!get(a.id), 'a timer nobody heard goes');

/* ---- whose phone knows it */
[a, v] = add(kim.pc, { text: '내일 7시' });
eq(v.armed, 0);
dev(kim.phone, 'put', 'm-android-kim', { alarmSeq: v.seq, kind: 'android', items: [] });
v = dev(kim.pc, 'alarms');
ok(v.armed >= v.items.find(i => i.id === a.id).rev, 'the phone has armed it');
set(a.id, { t: '06:00' });
v = dev(kim.pc, 'alarms');
ok(v.armed < v.items.find(i => i.id === a.id).rev, 'an edit the phone has not seen');
eq(dev(mia.pc, 'alarms').phone, 0, 'no phone');

/* Hard and advance-notice settings survive edits by older clients. */
const hardAccount = account('hard-settings', 'hard@example.com');
let hv = dev(hardAccount.pc, 'alarmAdd', { req: req(), alarm: { t: '07:30', hard: 2, pre: 15 } });
const hid = hv.id;
eq([hv.items[0].hard, hv.items[0].pre], [2, 15], 'new alarm settings');
hv = dev(hardAccount.pc, 'alarmSet', { req: req(), id: hid, patch: { label: 'older client' } });
eq([hv.items[0].hard, hv.items[0].pre], [2, 15], 'unrelated edit keeps settings');
refuses(() => dev(hardAccount.pc, 'alarmSet', { req: req(), id: hid, patch: { pre: 10 } }), /invalid_argument/, 'invalid advance notice');
refuses(() => dev(hardAccount.pc, 'alarmSet', { req: req(), id: hid, patch: { hard: 3 } }), /invalid_argument/, 'invalid hard mode');
hv = dev(hardAccount.pc, 'alarmAdd', { req: req(), alarm: { t: '08:30' } });
const defaults = hv.items.find(i => i.id === hv.id);
eq([defaults.hard, defaults.pre], [0, 30], 'default alarm settings');

/* A hard fire stays live until answered; stale answers cannot silence the next one. */
const hardLiveAccount = account('hard-live', 'hard-live@example.com');
setNow(kst(2026, 12, 11, 14, 0));
const hvAdd = dev(hardLiveAccount.pc, 'alarmAdd', { req: req(), alarm: { t: '14:01', hard: 1 } });
const hLiveId = hvAdd.id, hFire = hvAdd.items[0].fires[0];
setNow(hFire + 61 * MIN);
let hItem = dev(hardLiveAccount.phone, 'alarms').items.find(i => i.id === hLiveId);
eq([hItem.on, hItem.live], [1, hFire], 'hard one-time fire remains live after an hour');
dev(hardLiveAccount.phone, 'alarmDone', { req: req(), id: hLiveId, at: hFire, act: 'auto' });
dev(hardLiveAccount.phone, 'alarmDone', { req: req(), id: hLiveId, at: hFire, act: 'missed' });
hItem = dev(hardLiveAccount.pc, 'alarms').items.find(i => i.id === hLiveId);
eq([hItem.on, hItem.live, hItem.snooze], [1, hFire, 0], 'old auto and local missed cannot end a hard ring');

dev(hardLiveAccount.pc, 'alarmDone', { req: req(), id: hLiveId, at: hFire, act: 'stop' });
hItem = dev(hardLiveAccount.phone, 'alarms').items.find(i => i.id === hLiveId);
eq([hItem.on, hItem.live], [0, 0], 'stop ends hard fire on another device');
setNow(kst(2026, 12, 11, 14, 0));
const repAdd = dev(hardLiveAccount.pc, 'alarmAdd', { req: req(), alarm: { t: '14:01', days: 127, hard: 2 } });
const repId = repAdd.id, firstFire = repAdd.items.find(i => i.id === repId).fires[0];
setNow(firstFire + DAY + MIN);
hItem = dev(hardLiveAccount.phone, 'alarms').items.find(i => i.id === repId);
eq(hItem.live, firstFire + DAY, 'latest repeating fire takes over');
dev(hardLiveAccount.pc, 'alarmDone', { req: req(), id: repId, at: firstFire, act: 'stop' });
hItem = dev(hardLiveAccount.phone, 'alarms').items.find(i => i.id === repId);
eq(hItem.live, firstFire + DAY, 'stale stop cannot end newer fire');
let mission = dev(hardLiveAccount.pc, 'alarmDone', { req: req(), id: repId, at: firstFire + DAY, act: 'stop' });
eq([mission.stored, mission.reason, mission.items.find(i => i.id === repId).live], [false, 'mission', firstFire + DAY], 'mission stop must be confirmed');
mission = dev(hardLiveAccount.pc, 'alarmDone', { req: req(), id: repId, at: firstFire + DAY, act: 'stop', mission: 1 });
eq(mission.items.find(i => i.id === repId).live, 0, 'confirmed mission ends hard fire');


/* Clock updates are idempotent, shared across clients and patch only named fields. */
const cAccount = account('clock', 'clock@example.com');
const cReq = req();
let cv = dev(cAccount.pc, 'clockSet', { req: cReq, cities: ['Asia/Seoul', 'UTC'] });
eq(cv.cities, ['Asia/Seoul', 'UTC'], 'world clock cities');
eq(web(cAccount, 'clock').cities, cv.cities, 'web sees cities');
cv = dev(cAccount.phone, 'clockSet', { req: req(), baseSwRev: 0, sw: { on: 1, start: clock, acc: 1234, laps: [1234] } });
eq([cv.cities, cv.sw.on, cv.sw.acc], [['Asia/Seoul', 'UTC'], 1, 1234], 'stopwatch preserves cities');
const conflict = dev(cAccount.pc, 'clockSet', { req: req(), baseSwRev: 0, sw: { on: 1, start: clock, acc: 0, laps: [2000] } });
eq([conflict.stored, conflict.swrev, conflict.sw.laps], [false, 1, [1234]], 'stale stopwatch write cannot erase another lap');
const missingBase = dev(cAccount.pc, 'clockSet', { req: req(), sw: { on: 0, start: 0, acc: 0, laps: [] } });
eq([missingBase.stored, missingBase.sw.laps], [false, [1234]], 'missing stopwatch revision cannot overwrite');
const cSeq = cv.seq;
cv = dev(cAccount.pc, 'clockSet', { req: cReq, cities: [] });
eq([cv.repeat, cv.seq, cv.cities], [true, cSeq, ['Asia/Seoul', 'UTC']], 'retry does not overwrite');
refuses(() => dev(cAccount.pc, 'clockSet', { req: req(), cities: ['Invalid/Place'] }), /invalid_argument/, 'invalid time zone');
refuses(() => dev(cAccount.pc, 'clockSet', { req: req(), baseSwRev: 1, sw: { on: 1, start: -1, acc: 0, laps: [] } }), /invalid_argument/, 'invalid stopwatch');
refuses(() => dev(cAccount.pc, 'clockSet', { req: req(), cities: Array(21).fill('UTC') }), /invalid_argument/, 'city limit');
refuses(() => dev(cAccount.pc, 'clockSet', { req: req(), baseSwRev: 1, sw: { on: 0, start: 0, acc: 0, laps: Array(100).fill(0) } }), /invalid_argument/, 'lap limit');
let skip = dev(hardAccount.pc, 'alarmSet', { req: req(), id: hid, patch: { skipNext: 1 } });
eq(skip.items.find(i => i.id === hid).on, 0, 'skipping a one-time alarm turns it off');

/* A stale reminder cannot skip tomorrow's occurrence. */
const reminderAccount = account('reminder', 'reminder@example.com');
setNow(kst(2026, 12, 11, 14, 0));
let rem = dev(reminderAccount.pc, 'alarmAdd', { req: req(), alarm: { t: '14:01', days: 127 } });
const reminderId = rem.id, intendedFire = rem.items[0].fires[0];
setNow(intendedFire + 2 * MIN);
rem = dev(reminderAccount.pc, 'alarmSet', { req: req(), id: reminderId, patch: { skipNext: 1, skipAt: intendedFire } });
eq([rem.stored, rem.reason, rem.items[0].skip], [false, 'stale', 0], 'late reminder does not skip tomorrow');
const nextFire = rem.items[0].fires.find(f => f > clock);
rem = dev(reminderAccount.pc, 'alarmSet', { req: req(), id: reminderId, patch: { skipNext: 1, skipAt: nextFire } });
eq(rem.items[0].skip, nextFire, 'current reminder skips its intended fire');

/* ======================================================================== 오늘 끄기 (alarmOff) */
const offAcc = account('offday', 'offday@example.com', ['pc', 'android']);
const off = (on, acc = offAcc, tz) => dev(acc.pc, 'alarmOff', { req: req(), on, tz });
const addA = alarm => dev(offAcc.pc, 'alarmAdd', { req: req(), alarm });
const item = (v, id) => v.items.find(i => i.id === id);
setNow(kst(2026, 12, 14, 6, 0));   // a Monday
const daily = addA({ t: '07:00', days: 127 }).id, night = addA({ t: '22:00', days: 127 }).id, once = addA({ at: kst(2026, 12, 14, 21) }).id;
const tm = addA({ kind: 'timer', mins: 30 }).id, hard = addA({ t: '06:30', days: 127, hard: 1 }).id, mon = addA({ t: '06:30', days: 1, hard: 1 }).id;
let ov = off(1);
eq(ov.off, kst(2026, 12, 15), 'off until the next 0:00 in Seoul');
eq(item(ov, daily).fires[0], kst(2026, 12, 15, 7), 'today\'s 7:00 left out');
eq(item(ov, night).fires[0], kst(2026, 12, 15, 22), 'tonight\'s 22:00 left out');
eq(item(ov, once).fires, [], 'a one-time alarm today is left out');
eq(item(ov, tm).fires, [kst(2026, 12, 14, 6, 30)], 'a timer still rings');
eq([item(ov, hard).fires[0], item(ov, hard).live], [kst(2026, 12, 15, 6, 30), 0], 'a hard alarm is left out too');
eq([item(ov, mon).fires[0], item(ov, mon).live], [kst(2026, 12, 21, 6, 30), 0], 'a Monday-only hard alarm waits a week');
const offSeq = ov.seq;
eq(off(1).seq, offSeq, 'off again: nothing written');
const offReq = req();
dev(offAcc.pc, 'alarmOff', { req: offReq, on: 0 });
eq(dev(offAcc.pc, 'alarmOff', { req: offReq, on: 0 }).repeat, true, 'a repeated request is answered, not done twice');
ov = off(1);
for (const bad of [undefined, 2, '1', true]) refuses(() => dev(offAcc.pc, 'alarmOff', { req: req(), on: bad }), /invalid_argument/, 'on ' + bad);
eq(web(offAcc, 'alarmOff', { req: req(), on: 1 }).off, kst(2026, 12, 15), 'the web page sets it too');
eq(dev(offAcc.phone, 'alarms').off, kst(2026, 12, 15), 'every device reads it');
// 다시 켜기 after a left-out ring: that ring stays out (no late 7:00), the rest of today rings
setNow(kst(2026, 12, 14, 7, 20));
ov = off(0);
eq(ov.off, 0, 'on again');
eq(item(ov, daily).fires[0], kst(2026, 12, 15, 7), 'the left-out 7:00 does not come back late');
eq([item(ov, hard).live, item(ov, hard).fires[0]], [0, kst(2026, 12, 15, 6, 30)], 'nor the hard 6:30');
eq(item(ov, night).fires[0], kst(2026, 12, 14, 22), 'tonight rings again');
eq(item(ov, once).fires, [kst(2026, 12, 14, 21)], 'the one-time alarm too');
eq(off(0).seq, ov.seq, 'on twice: nothing written');
// a ring between 다시 켜기 and a new 오늘 끄기 is untouched (a hard alarm that rang meanwhile rings on)
const h2 = addA({ t: '07:25', days: 127, hard: 1 }).id;
setNow(kst(2026, 12, 14, 7, 26));
ov = off(1);
eq([item(ov, h2).live, item(ov, h2).fires[0]], [kst(2026, 12, 14, 7, 25), kst(2026, 12, 14, 7, 25)], 'the hard 7:25 rings on');
eq(item(ov, daily).fires[0], kst(2026, 12, 15, 7), 'the first window still holds 7:00');
eq(item(ov, night).fires[0], kst(2026, 12, 15, 22), 'off again');
dev(offAcc.pc, 'alarmDone', { req: req(), id: h2, at: kst(2026, 12, 14, 7, 25), act: 'stop', mission: 1 });
// 0:00: the window ends by itself, no write
setNow(kst(2026, 12, 15, 0, 0));
ov = dev(offAcc.pc, 'alarms');
eq([ov.off, item(ov, daily).fires[0], item(ov, night).fires[0]], [0, kst(2026, 12, 15, 7), kst(2026, 12, 15, 22)], '0:00 ends it');
// two days on, a write drops the windows; `since` keeps what they left out (no hard 6:30 of 12-14 as a live fire)
setNow(kst(2026, 12, 16, 6, 0));
dev(offAcc.pc, 'alarmSet', { req: req(), id: night, patch: { label: 'x' } });
eq(env.read_(env.docKey_(offAcc.aid, 'alarms')).value.off, [], 'old windows dropped');
ov = dev(offAcc.pc, 'alarms');
eq([item(ov, hard).live, item(ov, mon).live], [kst(2026, 12, 15, 6, 30), 0], 'no live fire from a dropped window: since holds it');
// the zone of the call decides 0:00
const ny = account('offny', 'offny@example.com');
setNow(RealDate.UTC(2026, 11, 14, 15, 0));   // 10:00 in New York
dev(ny.pc, 'alarmAdd', { req: req(), alarm: { t: '11:00', days: 127 }, tz: 'America/New_York' });
eq(off(1, ny, 'America/New_York').off, RealDate.UTC(2026, 11, 15, 5, 0), 'New York\'s 0:00');
// a device on a trip (Seoul, where it is 0:00 of 12-15): its own next 0:00 ends it, and the account's zone (every alarm's time) stays
off(0, ny, 'America/New_York');
ov = off(1, ny, 'Asia/Seoul');
eq([ov.off, ov.tz, item(ov, ov.items[0].id).fires[0]], [RealDate.UTC(2026, 11, 15, 15, 0), 'America/New_York',
  RealDate.UTC(2026, 11, 15, 16, 0)], 'Seoul\'s 0:00, the zone kept, 11:00 New York still the time');

/* ======================================================================== 기간 정해 끄기 (pauseTo), several days of 오늘 끄기 (to), 다시 알림 length (mins) */
const pauseAcc = account('pause', 'pause@example.com', ['pc', 'android']);
const pSet = (id, patch, tz) => dev(pauseAcc.pc, 'alarmSet', { req: req(), id, patch, tz });
const pOff = a => dev(pauseAcc.pc, 'alarmOff', Object.assign({ req: req() }, a));
const pAdd = alarm => dev(pauseAcc.pc, 'alarmAdd', { req: req(), alarm }).id;
setNow(kst(2026, 11, 2, 6, 0));   // a Monday, no holiday near
const p7 = pAdd({ t: '07:00', days: 127 }), p8 = pAdd({ t: '08:00', days: 127 }), pHard = pAdd({ t: '06:30', days: 127, hard: 1 }), pOnce = pAdd({ at: kst(2026, 11, 3, 9) });
let pv = pSet(p7, { pauseTo: '2026-11-05' });
eq([item(pv, p7).pause, item(pv, p7).fires[0], item(pv, p7).fires.length], [kst(2026, 11, 5), kst(2026, 11, 5, 7), 16], 'three days off: it rings on the day named');
eq(item(pv, p7).base.slice(0, 2), [kst(2026, 11, 2, 7), kst(2026, 11, 3, 7)], 'the rings it holds back are listed apart');
eq([item(pv, p8).pause, item(pv, p8).fires[0], item(pv, p8).base === undefined], [0, kst(2026, 11, 2, 8), true], 'the other alarm is untouched');
pv = pSet(p7, { pauseTo: '2026-12-31' });
eq([item(pv, p7).fires[0], item(pv, p7).fires.length], [kst(2026, 12, 31, 7), 16], 'longer than the 16 listed rings: the rings after it are still listed');
pv = pSet(p7, { pauseTo: '' });
eq([item(pv, p7).pause, item(pv, p7).fires[0]], [0, kst(2026, 11, 2, 7)], '다시 켜기: today rings again');
for (const bad of ['2026-11-31', 'x', 5, '2027-02-03', null]) refuses(() => pSet(p7, { pauseTo: bad }), /invalid_argument/, 'pauseTo ' + bad);
refuses(() => pSet(pOnce, { pauseTo: '2026-11-05' }), /invalid_argument/, 'a one-time alarm is switched off instead');
pv = pSet(p7, { pauseTo: '2026-11-02' });
eq([pv.stored, pv.reason, item(pv, p7).pause], [false, 'stale', 0], 'a pause sent after its end changes nothing');
// a pause ended after a ring it held back: that ring never comes back late, a hard one never goes live
pSet(p7, { pauseTo: '2026-11-03' }); pSet(pHard, { pauseTo: '2026-11-03' });
setNow(kst(2026, 11, 2, 7, 10));
pSet(p7, { pauseTo: '' }); pv = pSet(pHard, { pauseTo: '' });
eq([item(pv, p7).fires[0], item(pv, pHard).fires[0], item(pv, pHard).live], [kst(2026, 11, 3, 7), kst(2026, 11, 3, 6, 30), 0], 'left out stays left out');
pSet(pHard, { pauseTo: '2026-11-04' });
setNow(kst(2026, 11, 4, 0, 0));
pv = dev(pauseAcc.pc, 'alarms');
eq([item(pv, pHard).pause, item(pv, pHard).live, item(pv, pHard).fires[0]], [0, 0, kst(2026, 11, 4, 6, 30)], '0:00 of the day named ends it with no write');
setNow(kst(2026, 11, 4, 6, 31));
eq(item(dev(pauseAcc.pc, 'alarms'), pHard).live, kst(2026, 11, 4, 6, 30), 'and it rings that morning');
dev(pauseAcc.pc, 'alarmDone', { req: req(), id: pHard, at: kst(2026, 11, 4, 6, 30), act: 'stop' });
// a ring left out one by one stays out through a pause; an edit of the time or a switch on ends a pause
setNow(kst(2026, 11, 4, 12, 0));
pSet(p7, { skipNext: 1, skipAt: kst(2026, 11, 5, 7) });
pSet(p7, { pauseTo: '2026-11-08' });
pv = pSet(p7, { pauseTo: '' });
eq([item(pv, p7).skip, item(pv, p7).fires[0]], [kst(2026, 11, 5, 7), kst(2026, 11, 6, 7)], '다시 켜기 of the pause: the skipped ring stays out');
eq(item(pSet(p7, { skipNext: 0 }), p7).fires[0], kst(2026, 11, 5, 7), 'until its own 되돌리기');
pSet(p7, { pauseTo: '2026-11-08' });
eq([item(pSet(p7, { t: '07:10' }), p7).pause, item(dev(pauseAcc.pc, 'alarms'), p7).fires[0]], [0, kst(2026, 11, 5, 7, 10)], 'a new time ends the pause');
pSet(p7, { t: '07:00' });
// a pause pressed on a trip counts the presser's days and moves no alarm
pv = pSet(p7, { pauseTo: '2026-11-06' }, 'America/New_York');
eq([pv.tz, item(pv, p7).pause], ['Asia/Seoul', RealDate.UTC(2026, 10, 6, 5, 0)], 'New York\'s 0:00, the zone kept');
pSet(p7, { pauseTo: '' });
// all alarms off for days
pv = pOff({ on: 1, to: '2026-11-08' });
eq([pv.off, item(pv, p8).fires[0], item(pv, p8).fires.length, item(pv, p8).base[0]], [kst(2026, 11, 8), kst(2026, 11, 8, 8), 16, kst(2026, 11, 5, 8)], 'off until the 8th');
pv = pOff({ on: 1, to: '2026-11-06' });
eq(pv.off, kst(2026, 11, 6), 'set again, shorter');
pv = pSet(p8, { skipNext: 1, skipAt: kst(2026, 11, 6, 8) });
eq([pv.stored !== false, item(pv, p8).skip, item(pv, p8).fires[0]], [true, kst(2026, 11, 6, 8), kst(2026, 11, 7, 8)], 'the first ring after it can be skipped');
eq(pOff({ on: 0, w: kst(2026, 11, 4, 11) }).off, kst(2026, 11, 6), '다시 켜기 pressed before the window began (sent late) leaves it');
pv = pOff({ on: 0, w: kst(2026, 11, 4, 12) });
eq([pv.off, item(pv, p8).fires[0]], [0, kst(2026, 11, 5, 8)], 'back on');
eq([pOff({ on: 1, to: '2026-11-04' }).reason, dev(pauseAcc.pc, 'alarms').off], ['stale', 0], 'an 오늘 끄기 sent a day late turns nothing off');
for (const bad of ['', '2027-06-01', 7]) refuses(() => pOff({ on: 1, to: bad }), /invalid_argument/, 'to ' + bad);
// the snooze length picked at the ring
const mAt = kst(2026, 11, 5, 8);
setNow(mAt + MIN);
const snoozed = mins => dev(pauseAcc.pc, 'alarmDone', { req: req(), id: p8, at: mAt, act: 'snooze', mins, w: clock });
eq(item(snoozed(15), p8).snooze, mAt + 16 * MIN, '15 minutes');
dev(pauseAcc.pc, 'alarmDone', { req: req(), id: p8, at: mAt + 16 * MIN, act: 'stop' });
eq(item(dev(pauseAcc.pc, 'alarms'), p8).fires[0], kst(2026, 11, 6, 8) === item(dev(pauseAcc.pc, 'alarms'), p8).skip ? kst(2026, 11, 7, 8) : kst(2026, 11, 6, 8), 'a stopped 다시 알림 leaves the next day');
eq(item(pSet(p8, { pre: 120 }), p8).pre, 120, 'a notice two hours ahead');
// the next day never goes missing: after every quiet change, undone, each daily alarm rings on every coming day
for (const [doIt, undo] of [[{ skipNext: 1 }, { skipNext: 0 }], [{ pauseTo: '2026-11-20' }, { pauseTo: '' }]]) {
  pSet(p7, doIt); pv = pSet(p7, undo);
  eq(item(pv, p7).fires.slice(0, 5), [6, 7, 8, 9, 10].map(d => kst(2026, 11, d, 7)), 'undo ' + JSON.stringify(undo));
}

/* ------------------------------------------------ pressed offline, sent later (`w`): it counts from the press, the last press wins */
const lateAcc = account('late', 'late@example.com', ['pc', 'android']);
const lSet = (id, patch, w, tz) => dev(lateAcc.phone, 'alarmSet', { req: req(), id, patch, w, tz });
const lOff = a => dev(lateAcc.phone, 'alarmOff', Object.assign({ req: req() }, a));
const lAdd = alarm => dev(lateAcc.phone, 'alarmAdd', { req: req(), alarm }).id;
const lView = () => dev(lateAcc.phone, 'alarms');
const fires = (v, id, n = 3) => item(v, id).fires.slice(0, n);
setNow(kst(2026, 11, 9, 6, 50));   // a Monday
const l7 = lAdd({ t: '07:00', days: 127 }), lHard = lAdd({ t: '07:01', days: 127, hard: 1 });
let t0 = clock;
later(5000);
lOff({ on: 1, to: '2026-11-16', w: t0 });
let lv = lOff({ on: 0, w: t0 + 2000 });
eq([lv.off, fires(lv, l7, 1)], [0, [kst(2026, 11, 9, 7)]], '오늘 끄기 and its 되돌리기, both 5 s late: back on');
lv = lOff({ on: 1, to: '2026-11-16', w: t0 + 1000 });
eq([lv.off, lv.stored, lv.reason], [0, false, 'stale'], 'an 오늘 끄기 pressed before that 되돌리기 is over');
// off at 6:50, the phone has a network again at 7:03: 7:00 is not late, a hard one is not live
t0 = clock; setNow(kst(2026, 11, 9, 7, 3));
eq([fires(lView(), l7, 1), item(lView(), lHard).live], [[kst(2026, 11, 9, 7)], kst(2026, 11, 9, 7, 1)], 'unanswered until the press arrives');
lv = lOff({ on: 1, w: t0 });
eq([lv.off, fires(lv, l7, 1), item(lv, lHard).live], [kst(2026, 11, 10), [kst(2026, 11, 10, 7)], 0], 'all off before 7:00 holds 7:00 back');
lv = lOff({ on: 0 });
eq([lv.off, fires(lv, l7, 1), item(lv, lHard).live], [0, [kst(2026, 11, 10, 7)], 0], 'back on after it: the rings it left out stay out');
// the same three ways for one alarm: a skip, a pause, a day-old pause
setNow(kst(2026, 11, 10, 7, 3)); t0 = kst(2026, 11, 10, 6, 50);
lv = lSet(l7, { skipNext: 1, skipAt: kst(2026, 11, 10, 7) }, t0);
eq([lv.stored !== false, fires(lv, l7, 1), item(lv, l7).skip], [true, [kst(2026, 11, 11, 7)], 0], '오늘만 끄기 sent after the ring');
lv = lSet(lHard, { pauseTo: '2026-11-12' }, t0);
eq([item(lv, lHard).live, fires(lv, lHard, 1)], [0, [kst(2026, 11, 12, 7, 1)]], 'a pause sent after the ring');
lv = lSet(lHard, { pauseTo: '' }, t0 + MIN);
eq([item(lv, lHard).live, item(lv, lHard).pause], [kst(2026, 11, 10, 7, 1), 0], 'its 다시 켜기 pressed before the ring: the phone rings, so it does here');
setNow(kst(2026, 11, 13, 12, 0));
lv = lSet(lHard, { pauseTo: '2026-11-12' }, t0 + 2 * MIN);
eq([lv.stored !== false, item(lv, lHard).pause, item(lv, lHard).live], [true, 0, kst(2026, 11, 13, 7, 1)], 'a pause sent after its end holds back only its own days');
dev(lateAcc.phone, 'alarmDone', { req: req(), id: lHard, at: kst(2026, 11, 13, 7, 1), act: 'stop' });
// an edit made elsewhere after the press wins
lSet(l7, { t: '07:05' }); later(MIN);
lv = lSet(l7, { pauseTo: '2026-11-20' }, clock - 2 * MIN);
eq([lv.stored, lv.reason, item(lv, l7).pause], [false, 'stale', 0], 'a pause pressed before the time was changed');
// one ring after another left out, each 되돌리기 its own
const d = n => kst(2026, 11, n, 7, 5);
lv = lSet(l7, { skipNext: 1, skipAt: d(14) }); lv = lSet(l7, { skipNext: 1, skipAt: d(15) });
eq([fires(lv, l7, 1), item(lv, l7).skip, item(lv, l7).skips], [[d(16)], d(14), [d(14), d(15)]], 'two rings left out');
eq(lSet(l7, { skipNext: 1, skipAt: d(17) }).reason, 'stale', 'not the one after the next');
eq(lSet(l7, { skipNext: 1, skipAt: d(15) }).stored !== false, true, 'left out already: no complaint');
eq(fires(lSet(l7, { skipNext: 0, skipAt: d(15) }), l7), [d(15), d(16), d(17)], '되돌리기 of the second');
lSet(l7, { skipNext: 1, skipAt: d(15) });
eq(fires(lSet(l7, { skipNext: 0 }), l7), [d(14), d(15), d(16)], '되돌리기 with no time takes all back');
// all off through the 15th, then the ring after it: back on brings the days before it back
lOff({ on: 1, to: '2026-11-15' }); lSet(l7, { skipNext: 1, skipAt: d(15) });
eq(fires(lOff({ on: 0 }), l7), [d(14), d(16), d(17)], 'only the ring named is out');
lSet(l7, { skipNext: 0 });
// a document from before the list
const oldDoc = env.read_(env.docKey_(lateAcc.aid, 'alarms'));
oldDoc.value.items.forEach(x => { if (x.id === l7) { delete x.skips; x.skip = d(14); } });
env.write_(env.docKey_(lateAcc.aid, 'alarms'), oldDoc);
eq([item(lView(), l7).skip, fires(lView(), l7, 1)], [d(14), [d(15)]], 'a skip stored by the server before this one');
lSet(l7, { skipNext: 0 });
// more than the list holds is a pause, and refusing it changes nothing
for (let n = 14; n < 30; n++) lv = lSet(l7, { skipNext: 1, skipAt: d(n) });
eq([item(lv, l7).skips.length, fires(lv, l7, 1)], [16, [d(30)]], 'sixteen rings left out, the next one still set');
lv = lSet(l7, { skipNext: 1, skipAt: d(30) });
eq([lv.reason, item(lv, l7).skips.length, fires(lv, l7, 1)], ['stale', 16, [d(30)]], 'not a seventeenth');
lSet(l7, { skipNext: 0 });
// a one-time alarm: off and back, late or on a trip
const lOnce = lAdd({ at: kst(2026, 11, 13, 13) });
t0 = clock; setNow(kst(2026, 11, 13, 14, 30));
lSet(lOnce, { skipNext: 1, skipAt: kst(2026, 11, 13, 13) }, t0); lv = lSet(lOnce, { skipNext: 0 }, t0 + 1000);
eq(fires(lView(), lOnce), [], 'off and back, both sent after its time: never tomorrow');
eq(item(lView(), lOnce).on, 0, 'and it is over');
const lTrip = lAdd({ at: kst(2026, 11, 14, 9) });
lSet(lTrip, { skipNext: 1, skipAt: kst(2026, 11, 14, 9) }, undefined, 'America/New_York');
lv = lSet(lTrip, { skipNext: 0 }, undefined, 'America/New_York');
eq([lv.tz, fires(lv, lTrip), fires(lv, l7, 1)], ['Asia/Seoul', [kst(2026, 11, 14, 9)], [d(14)]], '되돌리기 of a one-time alarm on a trip moves nothing');
lSet(l7, { on: 0 }, undefined, 'America/New_York'); lv = lSet(l7, { on: 1 }, undefined, 'America/New_York');
eq([lv.tz, fires(lv, l7, 1)], ['Asia/Seoul', [d(14)]], 'nor does the switch');
// the switch itself, pressed offline
const lNow = lAdd({ at: kst(2026, 11, 13, 15) });
lSet(lNow, { on: 0 });
t0 = clock; setNow(kst(2026, 11, 13, 15, 3));
lv = lSet(lNow, { on: 1 }, t0);
eq([item(lv, lNow).at, fires(lv, lNow)], [kst(2026, 11, 13, 15), [kst(2026, 11, 13, 15)]], 'switched on before its time, sent after it: it rang here, the answer is still to come');
eq(lSet(lNow, { on: 0 }, t0 - MIN).reason, 'stale', 'an off pressed before that on changes nothing');
eq(item(lSet(lNow, { on: 0 }), lNow).fires, [], 'off');
// an 오늘 끄기 that names no day (an older build) never shortens a longer one
lOff({ on: 1, to: '2026-11-20' });
eq([lOff({ on: 1 }).off, lOff({ on: 1, to: '2026-11-15' }).off], [kst(2026, 11, 20), kst(2026, 11, 15)], 'only a named day shortens it');

/* ======================================================================== midnight, zones, edges (the 30-row checklist: rows 6, 8, 13, 30) */
const mAcc = account('midnight', 'midnight@example.com', ['pc', 'android']);
const mSet = (id, patch, tz) => dev(mAcc.pc, 'alarmSet', { req: req(), id, patch, tz });
const mOff = a => dev(mAcc.pc, 'alarmOff', Object.assign({ req: req() }, a));
const mAdd = (alarm, tz) => dev(mAcc.pc, 'alarmAdd', { req: req(), alarm, tz }).id;
const mView = () => dev(mAcc.pc, 'alarms');
setNow(kst(2026, 12, 14, 23, 50));   // Monday, ten minutes to midnight in Seoul
const m0010 = mAdd({ t: '00:10', days: 127 }), m2355 = mAdd({ t: '23:55', days: 127 }), m0000 = mAdd({ t: '00:00', days: 127 });
let mv = mOff({ on: 1 });
eq(mv.off, kst(2026, 12, 15), 'off with no date ends at the next 0:00');
eq([item(mv, m2355).fires[0], item(mv, m2355).fires.length], [kst(2026, 12, 15, 23, 55), 16], 'tonight\'s 23:55 is left out, the one after rings');
eq(item(mv, m0010).fires[0], kst(2026, 12, 15, 0, 10), 'the 00:10 after midnight is not in the window');
eq(item(mv, m0000).fires[0], kst(2026, 12, 15, 0, 0), 'a 0:00 alarm rings at the moment the window ends');
setNow(kst(2026, 12, 15, 0, 5));   // the window is over at 0:00: nothing else changed
eq(mView().off, 0, 'the window ends by itself at 0:00');
// a ring kept by a window and a pause that ends later: turning the all-off back on leaves the pause
setNow(kst(2026, 12, 15, 6, 0));
mv = mOff({ on: 1, to: '2026-12-20' });
mv = mSet(m0010, { pauseTo: '2026-12-22' });
eq(item(mv, m0010).fires[0], kst(2026, 12, 22, 0, 10), 'a pause to the 22nd holds the 00:10 rings too');
mv = mOff({ on: 0 });
eq([mv.off, item(mv, m2355).fires[0], item(mv, m0010).pause], [0, kst(2026, 12, 15, 23, 55), kst(2026, 12, 22)], '다시 켜기 of all alarms leaves a pause of one alarm');
mSet(m0010, { pauseTo: '' }); mSet(m2355, { pauseTo: '' });
// a pause to tomorrow holds only today's ring; a pause to a day already here changes nothing
setNow(kst(2026, 12, 15, 8, 0));
mv = mSet(m2355, { pauseTo: '2026-12-16' });
eq([item(mv, m2355).fires[0], item(mv, m2355).pause], [kst(2026, 12, 16, 23, 55), kst(2026, 12, 16)], 'a pause to tomorrow: the first ring after 0:00 tomorrow');
mSet(m2355, { pauseTo: '' });
// the 92-day limit counts from today's date (2026-12-15 + 92 = 2027-03-17)
mv = mSet(m2355, { pauseTo: '2027-03-17' });
eq(item(mv, m2355).pause, RealDate.UTC(2027, 2, 17, 0, 0) - 9 * 3600000, '92 days ahead is allowed');
refuses(() => mSet(m2355, { pauseTo: '2027-03-18' }), /invalid_argument/, '93 days ahead is refused');
refuses(() => mOff({ on: 1, to: '2027-03-18' }), /invalid_argument/, 'the all-off limit is the same');
mv = mSet(m2355, { pauseTo: '' });
eq([item(mv, m2355).fires.length, new Set(item(mv, m2355).fires).size], [16, 16], 'taking a pause back: 16 rings, none twice');
// time zones: a pause named in New York counts New York's 0:00 across both DST changes (rings stay at their wall-clock time)
const nyAcc = account('nydst', 'nydst@example.com', ['pc', 'android']);
const nyDev = (fn, a) => dev(nyAcc.pc, fn, Object.assign({ req: req(), tz: 'America/New_York' }, a));
setNow(RealDate.UTC(2026, 10, 1, 12, 0));   // 2026-11-01 08:00 in New York (DST ends at 02:00 that day)
const nyDaily = dev(nyAcc.pc, 'alarmAdd', { req: req(), tz: 'America/New_York', alarm: { t: '07:00', days: 127 } }).id;
let nv = nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '2026-11-02' } });
eq(item(nv, nyDaily).pause, RealDate.UTC(2026, 10, 2, 5), 'after fall back, New York 0:00 is UTC-5');
nv = nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '2026-11-03' } });
eq(item(nv, nyDaily).fires[0], RealDate.UTC(2026, 10, 3, 12), 'the 7:00 after the pause is in EST (12:00Z)');
nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '' } });
setNow(RealDate.UTC(2027, 2, 13, 12, 0));   // 2027-03-13 07:00 in New York (EST)
nv = nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '2027-03-14' } });
eq(item(nv, nyDaily).pause, RealDate.UTC(2027, 2, 14, 5), 'the 14th starts with EST: 0:00 is 05:00Z');
nv = nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '2027-03-15' } });
eq([item(nv, nyDaily).pause, item(nv, nyDaily).fires[0]], [RealDate.UTC(2027, 2, 15, 4), RealDate.UTC(2027, 2, 15, 11)], 'the 15th is EDT: 0:00 is 04:00Z, the 7:00 is 11:00Z');
nyDev('alarmSet', { id: nyDaily, patch: { pauseTo: '' } });
// all alarms off on a trip: 0:00 of the device's own zone, the alarms keep the zone they were made in
nv = dev(nyAcc.pc, 'alarmOff', { req: req(), on: 1, tz: 'Asia/Tokyo' });   // 2027-03-13 21:00 in Tokyo
eq([nv.tz, nv.off], ['America/New_York', RealDate.UTC(2027, 2, 13, 15, 0)], 'Tokyo\'s 0:00 of the 14th; the alarms\' zone is kept');

/* ======================================================================== 잠결 끄기 방지 (guard) */
{
  const g = account('guard', 'guard@example.com', ['pc', 'android']);
  const gdo = (fn, a) => dev(g.phone, fn, { req: req(), ...a });
  const gitem = (view, id) => view.items.find(i => i.id === id);
  const gget = id => gitem(dev(g.pc, 'alarms'), id);
  const gadd = alarm => gdo('alarmAdd', { alarm }).id;
  const gset = (id, patch, more) => gdo('alarmSet', { id, patch, ...more });
  const gdone = (id, at, act, more) => gdo('alarmDone', { id, at, act, ...more });
  const goff = a => gdo('alarmOff', a);
  setNow(kst(2026, 12, 20, 20, 0));   // Sunday evening
  const w = gadd({ t: '07:00', days: 127, guard: 1 });
  eq([gget(w).guard, gget(w).hard, gget(w).chk], [1, 2, 0], 'guard forces hard 2');
  const plain = gadd({ t: '09:00', days: 127, hard: 1 });
  eq([gget(plain).guard, gget(plain).chk, gget(plain).actw, gget(plain).actby], [0, 0, 0, ''], 'an alarm without guard reads 0');
  refuses(() => gadd({ kind: 'timer', mins: 5, guard: 1 }), /invalid_argument/, 'no guard for a timer');

  // the lock starts 8 h before a ring
  ok(gset(w, { label: 'work', tone: null }).stored === undefined, 'free before the lock');
  ok(gset(w, { t: '07:00' }).stored === undefined);
  setNow(kst(2026, 12, 20, 23, 30));
  for (const patch of [{ on: 0 }, { skipNext: 1 }, { pauseTo: '2026-12-25' }, { t: '07:30' }, { days: 1 }, { dev: 'pc' }, { hard: 1 }, { hard: 0 }, { hol: 1 }, { guard: 0 }])
    eq(gset(w, patch).reason, 'guard', 'locked: ' + JSON.stringify(patch));
  eq(gdo('alarmDel', { id: w }).reason, 'guard', 'locked: delete');
  eq([gget(w).on, gget(w).t, gget(w).hard, gget(w).guard], [1, '07:00', 2, 1], 'nothing changed');
  let gv = gset(w, { label: 'work 2', snz: 10, pre: 15, rise: 0, t: '07:00', days: 127, hard: 2, dev: 'auto', hol: 0, guard: 1, on: 1 });
  eq([gv.stored ?? null, gitem(gv, w).label, gitem(gv, w).snz], [null, 'work 2', 10], 'an editor that sends everything unchanged may still rename');
  ok(gset(w, { skipNext: 0 }).stored === undefined, 'taking a skip back is free');
  for (const patch of [{ skipNext: 1 }, { pauseTo: '2026-12-25' }]) {   // silenced with the sums: turning it on again never needs them
    gset(w, patch, { mission: 1 });
    eq(gget(w).fires[0] === kst(2026, 12, 21, 7), false);
    ok(gset(w, patch.skipNext ? { skipNext: 0 } : { pauseTo: '' }).stored === undefined);
    eq(gget(w).fires[0], kst(2026, 12, 21, 7), 'back on without the sums: ' + JSON.stringify(patch));
  }
  gset(w, { on: 0 }, { mission: 1 });
  ok(gset(w, { on: 1 }).stored === undefined);
  eq([gget(w).on, gget(w).fires[0]], [1, kst(2026, 12, 21, 7)], 'switched on without the sums');
  ok(gset(plain, { on: 0 }).stored === undefined, 'other alarms stay free');
  gset(plain, { on: 1 });

  // another zone does not move a locked ring
  const before = gget(w).fires[0];
  gset(w, { label: 'trip' }, { tz: 'America/New_York' });
  gset(plain, { label: 'trip' }, { tz: 'America/New_York' });
  const trip = gdo('alarmAdd', { alarm: { t: '12:00' }, tz: 'America/New_York' }).id;
  eq([gget(w).fires[0], dev(g.pc, 'alarms').tz], [before, 'Asia/Seoul'], 'the zone stays while a guard alarm is locked');
  gdo('alarmDel', { id: trip });

  // no 다시 알림, the stop needs the sums or 비상 해제, and starts an awake check
  const at1 = kst(2026, 12, 21, 7);
  setNow(at1 + MIN);
  eq(gdone(w, at1, 'snooze').reason, 'mission', 'no snooze (an old phone rings on)');
  eq(gdone(w, at1, 'stop').reason, 'mission', 'a stop without the sums');
  eq([gget(w).live, gget(w).chk], [at1, 0]);
  gv = gdone(w, at1, 'stop', { mission: 1 });
  const s1 = clock + 7 * MIN;
  eq([gitem(gv, w).chk, gitem(gv, w).snooze, gitem(gv, w).on, gitem(gv, w).live], [1, s1, 1, 0], 'the check is pending');
  eq([gitem(gv, w).act, gitem(gv, w).actw, gitem(gv, w).actby], ['stop', clock, g.phone.device], 'who answered and when');
  eq(gitem(gv, w).fires[0], s1, 'it rings again unless answered');
  eq(gset(w, { on: 0 }).reason, 'guard', 'still locked during the check');
  later(MIN);
  gv = dev(g.pc, 'alarmDone', { req: req(), id: w, at: at1, act: 'stop', mission: 1 });
  eq([gitem(gv, w).chk, gitem(gv, w).snooze], [1, s1], 'a second device stopping the same ring keeps the check');
  gv = gdone(w, s1, 'awake');
  eq([gv.stored, gv.reason, gget(w).chk], [false, 'stale', 1], 'awake too early is refused');
  setNow(s1 - 2 * MIN);
  gv = gdone(w, s1 + 3000, 'awake');   // the phone's time of the check, seconds off
  eq([gitem(gv, w).chk, gitem(gv, w).snooze, gitem(gv, w).act, gitem(gv, w).fires[0]], [0, 0, 'awake', at1 + DAY], 'awake ends it');

  // unanswered: it rings again, three checks at most
  const at2 = at1 + DAY;
  setNow(at2);
  gdone(w, at2, 'stop', { mission: 2 });
  eq(gget(w).chk, 1, '비상 해제 stops too, and is still checked');
  let ring = gget(w).snooze;
  for (const round of [2, 3, 0]) {
    setNow(ring);
    eq(gget(w).live, ring, 'the check ring goes: ' + round);
    gdone(w, ring, 'awake');
    eq(gget(w).chk > 0, true, 'awake after the ring began is too late');
    gdone(w, ring, 'stop', { mission: 1 });
    eq(gget(w).chk, round, 'round ' + round);
    ring = gget(w).snooze;
  }
  eq([ring, gget(w).fires[0]], [0, at2 + DAY], 'after the third check it is finished');
  gdone(w, at2, 'stop', { mission: 1 });
  eq([gget(w).chk, gget(w).snooze], [0, 0], 'a replayed stop brings no check back');

  // a ring answered offline keeps the press time
  const at3 = at2 + DAY;
  setNow(at3 + 5 * MIN);
  gdone(w, at3, 'stop', { mission: 1, w: at3 + MIN });
  eq(gget(w).snooze, at3 + 8 * MIN, '7 minutes from the press');
  setNow(at3 + 12 * MIN);   // the phone has a network again
  gdone(w, at3 + 8 * MIN, 'awake', { w: at3 + 7 * MIN });
  eq(gget(w).chk, 0, 'an awake kept offline counts by its press');
  // a check left unanswered for a day: the next day's ring starts again at 1
  const at4 = at3 + DAY;
  setNow(at4); gdone(w, at4, 'stop', { mission: 1 });
  setNow(at4 + DAY); gdone(w, at4 + DAY, 'stop', { mission: 1 });
  eq(gget(w).chk, 1, 'a new ring is round 1');
  setNow(gget(w).snooze - MIN); gdone(w, gget(w).snooze, 'awake');

  // the sums unlock an edit, and turning guard off drops a pending check
  setNow(at4 + 2 * DAY);
  gdone(w, at4 + 2 * DAY, 'stop', { mission: 1 });
  gv = gset(w, { hard: 1 }, { mission: 1 });
  eq([gitem(gv, w).guard, gitem(gv, w).hard, gitem(gv, w).chk, gitem(gv, w).snooze], [0, 1, 0, 0], 'hard below 2 turns guard off');
  ok(gdone(w, at4 + 2 * DAY, 'snooze').reason === undefined);

  // a pause or a skip taken with the sums during a check ends the check
  for (const [i, patch] of [{ pauseTo: '2027-01-02' }, { skipNext: 1 }].entries()) {
    const day = kst(2026, 12, 28 + 7 * i, 7);
    const id = gadd({ t: '07:00', days: 127, guard: 1 });
    setNow(day);
    gdone(id, day, 'stop', { mission: 1 });
    gset(id, patch, { mission: 1 });
    eq([gget(id).chk, gget(id).snooze], [0, 0], 'no check left: ' + JSON.stringify(patch));
    later(2 * HOUR);
    ok(gdo('alarmDel', { id }).stored === undefined, 'and not locked');
  }

  // a one-time alarm stays on until the check is over
  setNow(kst(2027, 1, 3, 6, 0));
  const once = gadd({ t: '07:00', guard: 1 });
  setNow(kst(2027, 1, 3, 7, 0));
  gdone(once, clock, 'stop', { mission: 1 });
  eq([gget(once).on, gget(once).chk], [1, 1]);
  setNow(gget(once).snooze - MIN);
  gdone(once, gget(once).snooze, 'awake');
  eq([gget(once).on, gget(once).chk, gget(once).fires], [0, 0, []], 'then off');
  ok(gdo('alarmDel', { id: once }).stored === undefined, 'and free again');

  // 오늘 끄기 pressed within 8 h of a ring leaves a guard alarm ringing
  gdo('alarmDel', { id: w }, {});
  const h = gadd({ t: '07:00', days: 127, guard: 1 });
  setNow(kst(2027, 1, 9, 23, 30));
  const morning = kst(2027, 1, 10, 7);
  gv = goff({ on: 1, to: '2027-01-12' });
  eq(gitem(gv, h).fires[0], morning, 'pressed 7.5 h before: it rings');
  eq(gitem(gv, h).fires[1], kst(2027, 1, 12, 7), 'the one after is left out');
  eq(gitem(gv, plain).fires[0], kst(2027, 1, 12, 9), 'the other alarms are all off');
  // pressed again, longer: the first press still counts for what it covered
  later(5 * HOUR);
  gv = goff({ on: 1, to: '2027-01-14' });
  eq(gv.ps, [{ p: kst(2027, 1, 9, 23, 30), u: kst(2027, 1, 12, 0) }, { p: clock, u: kst(2027, 1, 14, 0) }], 'the presses are in the view');
  eq(gitem(gv, h).fires.slice(0, 2), [morning, kst(2027, 1, 14, 7)], 'extended at 4:30: today still rings');
  // the unanswered ring outlives the window's tidying
  setNow(morning + MIN);
  gv = goff({ on: 0 });
  eq(gitem(gv, h).fires[0], morning, '다시 켜기 keeps it');
  setNow(morning + 3 * HOUR);
  gset(plain, { label: 'x' });
  eq(gget(h).live, morning, 'a write hours later keeps the guard ring live');
  gdone(h, morning, 'stop', { mission: 1 });
  setNow(gget(h).snooze - MIN);
  goff({ on: 1 });
  eq(gget(h).chk, 1, '오늘 끄기 does not end a pending check');
  eq(gget(h).fires[0], gget(h).snooze);
  gdone(h, gget(h).snooze, 'awake');
  goff({ on: 0 });

  // 알람 module off is refused while a guard alarm is locked
  setNow(kst(2027, 1, 20, 23, 0));
  refuses(() => web(g, 'setModules', { alarm: 0 }), /busy: .*(잠결|sleep-proof)/i, 'web');
  let pv = dev(g.pc, 'put', 'modules', { alarm: 0, vim: 0 });
  eq([pv.stored, pv.reason, pv.value.alarm, pv.value.vim], [true, 'guard', 1, 0], 'a device put keeps it on');
  web(g, 'setModules', { vim: 1 });
  setNow(kst(2027, 1, 21, 7, 0));
  gdone(h, clock, 'stop', { mission: 1 });
  setNow(gget(h).snooze - MIN);
  gdone(h, gget(h).snooze, 'awake');
  setNow(kst(2027, 1, 21, 12, 0));   // 19 h before the next ring
  web(g, 'setModules', { alarm: 0 });
  eq(dev(g.pc, 'get', 'modules').value.alarm, 0, 'unlocked: it goes off');
}

{   // the phones' alarm trails: the end of each phone's file, for the account's PC
  const t = account('trail', 'trail@example.com', ['pc', 'android', 'android2']), two = { ...t.phone, device: 'android2:trail' };
  const row = (ms, step, d = '-') => [ms, '2027-01-21 07:00:00', 'phone', step, 'a1', clock, d].join('\t') + '\n';
  eq(dev(t.pc, 'alarmTrail'), { at: 0, text: '' }, 'no phone sent anything');
  const seq = J(env.read_('q:' + t.aid)), text = row(clock, 'armed', 'exact=1') + row(clock + 5, 'end', 'act=stop');
  eq(dev(t.phone, 'alarmTrailPut', { text: text + row(clock, 'sound', '기상') + 'torn\t1\n' + row(clock, 'sound', 'x').replace('phone', 'aimon') }), { kept: 2 }, 'only a phone\'s steps stay');
  const got = dev(t.pc, 'alarmTrail', { since: 0 });
  eq(got, { at: clock, text: text + clock + '\t-\tphone\tsynced\t-\t0\t-\n' }, 'the PC reads it, with when it came');
  eq(dev(t.pc, 'alarmTrail', { since: got.at }), { at: got.at }, 'nothing new: no text');
  eq(J(env.read_('q:' + t.aid)), seq, 'it wakes no wait');
  later(1000);
  dev(two, 'alarmTrailPut', { text: row(clock, 'boot') });
  const both = dev(t.pc, 'alarmTrail', { since: got.at });
  ok(both.at === clock && /\tphone:trail\t/.test(both.text) && both.text.split('\n').length === 6, 'two phones, each with its own name');
  let long = '';
  for (let i = 0; i < 300; i++) long += row(clock + i, 'sound', 'ok=1');
  const n = dev(t.phone, 'alarmTrailPut', { text: long }).kept;
  ok(n > 50 && n < 300 && dev(t.pc, 'alarmTrail').text.includes(row(clock + 299, 'sound', 'ok=1').slice(0, 13)), 'the newest lines that fit');
  refuses(() => dev(t.pc, 'alarmTrailPut', { text }), /invalid_argument/, 'a PC has its own file');
  refuses(() => dev(t.phone, 'alarmTrailPut', { text: 'x'.repeat(40000) }), /invalid_argument/, 'too long');
  refuses(() => dev(t.phone, 'alarmTrailPut', {}), /invalid_argument/, 'no text');
  eq(dev(kim.pc, 'alarmTrail').text, '', 'another account sees none of it');
  fresh();
  let kept = 0;
  refuses(() => { for (; kept < 50; kept++) API.alarmTrailPut(t.phone, { text }); }, /busy/, 'a limit');
  eq(kept, 10, 'ten a minute for a phone');
  ok(env.AUTHED_.alarmTrailPut && env.AUTHED_.alarmTrail, 'doPost lets them in');
  const keys = () => [...data.keys()].filter(k => k.startsWith('at:' + t.aid + ':')).length;
  eq(keys(), 2, 'one key a phone');
  env.dropDevice_(t.aid, two.device);
  eq(keys(), 1, 'a phone taken off the account takes its trail along');
  env.accountDelete_(t.aid, env.DELETE_PHRASE_);
  eq(keys(), 0, 'and so does a deleted account');
}

console.log('alarms test: ' + checks + ' checks passed');
