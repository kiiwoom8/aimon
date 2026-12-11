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

/* a Google Calendar that speaks what web/agenda.py /agenda/gcal speaks: etags, If-Match, sync tokens, a cancelled event kept */
function makeGoogle() {
  const ev = new Map(); let ver = 0, tokenFloor = 0; const log = [];
  const stamp = () => { ver++; return { etag: '"e' + ver + '"', updated: new Date(clock).toISOString(), _v: ver }; };
  const g = {
    ev, log,
    edit(id, body) { const e = ev.get(id) || { id }; Object.assign(e, body, stamp()); ev.set(id, e); return e; },
    remove(id) { const e = ev.get(id); Object.assign(e, { status: 'cancelled' }, stamp()); },
    expire() { tokenFloor = ver + 1; },   // every token issued so far answers 410
    exec(plan, opts = {}) {
      const results = [];
      for (const op of plan.ops) {
        const e = ev.get(op.id);
        if (op.op === 'del') {
          if (!e || e.status === 'cancelled') results.push({ ref: op.ref, kind: 'del', status: 404 });
          else if (op.etag && e.etag !== op.etag) results.push({ ref: op.ref, kind: 'del', status: 412 });
          else { g.remove(op.id); results.push({ ref: op.ref, kind: 'del', status: 204 }); }
          log.push('del ' + op.id);
        } else {
          if (op.etag && (!e || e.etag !== op.etag)) { results.push({ ref: op.ref, kind: 'put', status: e ? 412 : 404 }); log.push('412 ' + op.id); continue; }
          if (opts.refuse) { results.push({ ref: op.ref, kind: 'put', status: 403 }); continue; }
          const r = g.edit(op.id, { ...op.body, status: 'confirmed' });
          results.push({ ref: op.ref, kind: 'put', status: 200, etag: r.etag, updated: r.updated });
          log.push('put ' + op.id + (op.etag ? ' if-match' : ' new'));
          if (opts.lose) results.pop();   // the answer never arrived
        }
      }
      let items = [], reset = false, tok = '';
      const sinceV = plan.tok ? Number((/^t(\d+)$/.exec(plan.tok) || [])[1]) : -1;
      if (plan.tok && (isNaN(sinceV) || sinceV < tokenFloor)) { reset = true; items = [...ev.values()].filter(e => e.status !== 'cancelled'); }
      else if (!plan.tok) items = [...ev.values()].filter(e => e.status !== 'cancelled');
      else items = [...ev.values()].filter(e => e._v > sinceV);
      const missing = [];
      for (const id of plan.get || []) { if (ev.has(id)) { if (!items.includes(ev.get(id))) items.push(ev.get(id)); } else missing.push(id); }
      tok = 't' + ver;
      return { ok: true, reset, tok, items: J(items), results, missing, plan: plan.ops.filter(o => o.op === 'put').map(o => ({ ref: o.ref, upd: o.upd })), min: plan.min };
    }
  };
  return g;
}
const cycle = (acc, g, opts) => { const plan = J(env.calSyncPlan_(acc.aid)); const res = g.exec(plan, opts); return { plan, out: J(env.calSyncApply_(acc.aid, res)) }; };
const sync = (me, mode) => dev(me, 'calSync', req(), mode, TZ);
const SEOUL = '+09:00';
const gdt = (n, hm, plus = 0) => dayKey(n) + 'T' + hm + ':00' + SEOUL;

/* ======================================================================== 일정 */
let v = list(kim.pc);
eq(v.items, [], 'no events yet'); eq(v.max, 5000); eq(v.g.mode, 'aimon'); eq(v.g.state, 'off');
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

/* ======================================================================== Google sync */
{
  const zoe = account('zoe', 'zoe@example.com', ['pc', 'android']);
  const G = makeGoogle();
  const mine = (t, day, extra = {}) => dev(zoe.pc, 'calAdd', req(), { title: t, day, tz: TZ, ...extra });
  const local = () => doc(zoe).items;
  const byTitle = t => local().find(i => i.title === t);
  eq(env.calSyncPlan_(zoe.aid), null, 'a calendar that is not synced has no plan');
  const aOne = mine('아침 회의', dayKey(2), { t: '09:00', mins: 30, rem: 15, color: 3, note: '3층' });
  const aDay = mine('휴가', dayKey(4), { endDay: dayKey(6) });
  const aRep = mine('주간 보고', dayKey(1), { t: '10:00', rep: 'week', until: dayKey(60) });
  dev(zoe.pc, 'calDel', req(), aRep.id, dayKey(8));

  // 1. switching on: everything goes up with its own Google id, If-Match absent on a first insert
  let s = sync(zoe.pc, 'google'); eq(s.g.mode, 'google'); eq(s.g.state, 'wait'); eq(s.g.pending, 3); eq(s.n, 3, 'the answer says how many events go to Google (the page tells the user)');
  let c = cycle(zoe, G);
  eq(c.plan.ops.length, 3); ok(c.plan.ops.every(o => o.op === 'put' && !o.etag && o.id === 'am' + o.ref), 'a Google id made from ours');
  const one = c.plan.ops.find(o => o.ref === aOne.id).body;
  eq([one.summary, one.description, one.start.dateTime, one.end.dateTime, one.start.timeZone, one.colorId, one.reminders.overrides[0].minutes],
    ['아침 회의', '3층', dayKey(2) + 'T09:00:00', dayKey(2) + 'T09:30:00', TZ, '3', 15], 'the event as Google reads it');
  const dayBody = c.plan.ops.find(o => o.ref === aDay.id).body;
  eq([dayBody.start.date, dayBody.end.date], [dayKey(4), dayKey(7)], 'an all-day event ends the day after its last day');
  const repBody = c.plan.ops.find(o => o.ref === aRep.id).body;
  ok(/^RRULE:FREQ=WEEKLY;UNTIL=\d{8}T\d{6}Z$/.test(repBody.recurrence[0]), 'a timed repeat ends in UTC: ' + repBody.recurrence[0]);
  eq(repBody.recurrence[1], 'EXDATE;TZID=' + TZ + ':' + dayKey(8).replace(/-/g, '') + 'T100000', 'a left-out day');
  ok(c.out.applied && local().every(i => i.gid === 'am' + i.id && i.etag && i.gsync === i.upd), 'every event now knows its Google id and etag');
  eq(list(zoe.pc).g.state, 'ok'); eq(list(zoe.pc).g.pending, 0);
  eq(env.calSyncPlan_(zoe.aid).ops.length, 0, 'nothing left to send');

  // 2. a retry whose answer was lost does not double: the same id goes again, Google updates in place
  later(1000);
  dev(zoe.phone, 'calSet', req(), aOne.id, { title: '아침 회의 (변경)' });
  c = cycle(zoe, G, { lose: true });
  eq(G.ev.size, 3, 'still three events on Google'); ok(local().find(i => i.id === aOne.id).gsync < local().find(i => i.id === aOne.id).upd, 'the lost answer left it unsent');
  c = cycle(zoe, G);
  eq(G.ev.size, 3, 'a retry never doubles'); eq(G.ev.get('am' + aOne.id).summary, '아침 회의 (변경)');
  eq(local().find(i => i.id === aOne.id).etag, G.ev.get('am' + aOne.id).etag, 'and it holds the new etag');

  // 3. a remote edit comes down; remote creates an event; a guest event keeps its guests when we edit it
  later(60000);
  G.edit('am' + aDay.id, { summary: '휴가 (구글에서)' });
  G.edit('gnew1', { summary: '구글에서 만든 일정', start: { dateTime: gdt(5, '14:00') }, end: { dateTime: gdt(5, '15:30') }, reminders: { useDefault: true }, colorId: '7', attendees: [{ email: 'x@y.z' }] });
  c = cycle(zoe, G);
  eq(byTitle('휴가 (구글에서)').endDay, dayKey(6), 'the remote edit changed the title only');
  const gn = byTitle('구글에서 만든 일정');
  eq([gn.day, gn.t, gn.mins, gn.rem, gn.color, gn.gid], [dayKey(5), '14:00', 90, 10, 7, 'gnew1'], 'an event made on Google, read in the account\'s zone');
  later(1000);
  dev(zoe.pc, 'calSet', req(), gn.id, { title: '구글 일정 (아이몬에서)' });
  c = cycle(zoe, G);
  eq(G.ev.get('gnew1').summary, '구글 일정 (아이몬에서)'); eq(G.ev.get('gnew1').attendees, [{ email: 'x@y.z' }], 'a PATCH: what Aimon does not hold stays on Google');
  ok(G.log.includes('put gnew1 if-match'), 'every write carries If-Match');

  // 4. both sides edit between cycles: the newer edit wins, in both directions (If-Match refuses the stale push)
  later(5000);
  dev(zoe.pc, 'calSet', req(), aOne.id, { note: '내가 먼저' });          // local at T
  later(5000);
  G.edit('am' + aOne.id, { description: '구글이 나중' });                // remote at T+5s, newer
  c = cycle(zoe, G);
  eq(c.plan.ops.length, 1, 'the stale push went out'); eq(c.out.applied, true);
  eq(local().find(i => i.id === aOne.id).note, '구글이 나중', 'the remote edit was newer: it wins');
  eq(G.ev.get('am' + aOne.id).description, '구글이 나중');
  later(5000);
  G.edit('am' + aOne.id, { description: '구글 먼저' });                  // remote at T
  later(5000);
  dev(zoe.pc, 'calSet', req(), aOne.id, { note: '내가 나중' });          // local newer
  c = cycle(zoe, G);                                                    // push refused (412) ...
  ok(G.log.includes('412 am' + aOne.id), 'the stale etag was refused');
  c = cycle(zoe, G);                                                    // ... then fetched and pushed
  eq(G.ev.get('am' + aOne.id).description, '내가 나중', 'the local edit was newer: it wins, with a fresh etag');
  eq(env.calSyncPlan_(zoe.aid).ops.length, 0);

  // 5. deletes: a delete wins only over an unchanged event
  later(5000);
  G.remove('am' + aDay.id);                                              // deleted on Google, unchanged here
  G.remove('gnew1'); later(1000);
  dev(zoe.pc, 'calSet', req(), gn.id, { note: '지워졌지만 내가 고침' });   // changed here: it must survive
  c = cycle(zoe, G);
  ok(!local().some(i => i.id === aDay.id), 'an unchanged event deleted on Google goes here too');
  ok(local().some(i => i.id === gn.id), 'one changed here stays');
  c = cycle(zoe, G);
  eq(G.ev.get('gnew1').status, 'confirmed', 'and goes up again, an update that restores the cancelled event'); eq(G.ev.get('gnew1').description, '지워졌지만 내가 고침');
  later(1000);
  dev(zoe.phone, 'calDel', req(), aOne.id);                              // deleted here: goes to Google
  eq(list(zoe.pc).g.pending, 1, 'the delete waits in the outbox');
  c = cycle(zoe, G);
  eq(G.ev.get('am' + aOne.id).status, 'cancelled', 'a local delete reached Google'); eq(doc(zoe).gone, [], 'the outbox is empty');

  // 6. the sync token is refused (410): only the remote snapshot is rebuilt; local events and unsent edits stay
  later(1000);
  dev(zoe.pc, 'calSet', req(), aRep.id, { title: '주간 보고 (오프라인에서)' });
  const mineOnly = mine('로컬 전용', dayKey(9));
  G.expire();
  G.edit('gnew2', { summary: '리셋 뒤에 보이는 일정', start: { date: dayKey(12) }, end: { date: dayKey(13) } });
  c = cycle(zoe, G);
  ok(c.plan.tok, 'there was a token'); eq(c.out.applied, true);
  ok(byTitle('로컬 전용') && byTitle('주간 보고 (오프라인에서)') && byTitle('리셋 뒤에 보이는 일정'), 'the reset kept the local events and the unsent edit, and took the remote one');
  c = cycle(zoe, G);
  eq(G.ev.get('am' + aRep.id).summary, '주간 보고 (오프라인에서)'); ok(G.ev.get('am' + mineOnly.id), 'the outbox went up after the reset');
  // a full listing that lacks an unchanged event of ours: Google deleted it while we were not looking
  G.expire(); G.remove('am' + mineOnly.id); G.edit('gtouch', { summary: 'x', start: { date: dayKey(20) }, end: { date: dayKey(21) } });
  const sentinel = JSON.stringify(local().map(i => i.title).sort());
  c = cycle(zoe, G); ok(!byTitle('로컬 전용'), 'after a reset an unchanged event Google lacks is deleted here'); ok(byTitle('x'));

  // 7. complex repeats arrive read-only and are never written back
  G.edit('grep', { summary: '격주 모임', start: { dateTime: gdt(3, '19:00') }, end: { dateTime: gdt(3, '20:00') }, recurrence: ['RRULE:FREQ=WEEKLY;INTERVAL=2;COUNT=6'] });
  G.edit('gwk', { summary: '매주 같은 요일', start: { dateTime: gdt(3, '18:00') }, end: { dateTime: gdt(3, '19:00') }, recurrence: ['RRULE:FREQ=WEEKLY;BYDAY=' + ['SU', 'MO', 'TU', 'WE', 'TH', 'FR', 'SA'][new Date(dayKey(3) + 'T00:00:00Z').getUTCDay()], 'EXDATE;TZID=' + TZ + ':' + dayKey(10).replace(/-/g, '') + 'T180000'] });
  c = cycle(zoe, G);
  const cx = byTitle('격주 모임'), wk = byTitle('매주 같은 요일');
  eq([cx.ro, cx.rep], [1, ''], 'INTERVAL / COUNT: read-only, first day only'); eq([wk.ro, wk.rep, wk.ex], [0, 'week', [dayKey(10)]], 'a plain weekly repeat is ours, with its left-out day');
  refuses(() => dev(zoe.pc, 'calSet', req(), cx.id, { title: 'x' }), /구글 캘린더에서 고쳐/, 'a read-only event cannot be edited here');
  // an exception of a repeat: the master stops being written back, the instance is shown
  G.edit('gwk_20261215', { summary: '이날만 다름', recurringEventId: 'gwk', originalStartTime: { dateTime: gdt(10, '18:00') }, start: { dateTime: gdt(10, '20:00') }, end: { dateTime: gdt(10, '21:00') } });
  c = cycle(zoe, G);
  eq(byTitle('매주 같은 요일').ro, 1, 'a repeat with an exception on Google is no longer pushed'); ok(byTitle('이날만 다름').ro === 1);
  eq(c.plan.ops.length, 0);

  // 8. a refused write (a guest's event) stays local and is counted; a lapsed grant keeps everything and says so
  later(1000);
  dev(zoe.pc, 'calSet', req(), byTitle('로컬 전용') ? byTitle('로컬 전용').id : mine('또 하나', dayKey(14)).id, { note: 'n' });
  c = cycle(zoe, G, { refuse: true }); ok(doc(zoe).g.bad > 0, 'a refusal is counted'); eq(env.calSyncPlan_(zoe.aid).ops.length, 0, 'and not retried forever');
  const before = JSON.stringify(doc(zoe).items);
  env.calSyncApply_(zoe.aid, { ok: false, err: 'lapsed' });
  eq(list(zoe.pc).g.state, 'lapsed', '다시 연결'); eq(JSON.stringify(doc(zoe).items), before, 'a lapsed grant loses nothing');
  env.calSyncApply_(zoe.aid, { ok: false, err: 'error' }); eq(list(zoe.pc).g.state, 'error');
  c = cycle(zoe, G); eq(list(zoe.pc).g.state, 'ok', 'the next good cycle clears it');

  // 9. back to the calendar of Aimon alone: nothing is deleted on Google, no plan, edits stay local
  const gBefore = [...G.ev.values()].filter(e => e.status !== 'cancelled').length;
  s = sync(zoe.pc, 'aimon'); eq(s.g.state, 'off');
  eq(env.calSyncPlan_(zoe.aid), null, 'no plan'); eq(doc(zoe).gone, []);
  dev(zoe.pc, 'calDel', req(), byTitle('휴가 (구글에서)') ? byTitle('휴가 (구글에서)').id : byTitle('또 하나').id);
  eq([...G.ev.values()].filter(e => e.status !== 'cancelled').length, gBefore, 'Google lost nothing');
  eq(doc(zoe).gone, [], 'a delete while off is not queued');
  env.calSyncApply_(zoe.aid, { ok: true, items: [], tok: 'x' });   // a late answer of an old cycle changes nothing
  eq(doc(zoe).g.last, 0, 'a late answer after switching off is ignored');
  ok(!env.calSyncAccounts_().includes(zoe.aid), 'the host does not visit it');
  sync(zoe.pc, 'google'); ok(env.calSyncAccounts_().includes(zoe.aid), 'and visits it again once on');
  // 10. 5,000 events: the cap, and the host still answers a month
  sync(zoe.pc, 'aimon');
}

/* ======================================================================== Google sync: races (연우's fixtures) */
{
  const eve = account('eve', 'eve@example.com', ['pc']);
  const G = makeGoogle();
  const local = () => doc(eve).items, gone = () => doc(eve).gone;
  const mine = (t, day, extra = {}) => dev(eve.pc, 'calAdd', req(), { title: t, day, tz: TZ, ...extra });
  const byTitle = t => local().find(i => i.title === t);
  sync(eve.pc, 'google'); cycle(eve, G);

  // 1. deleted here while the first insert is in flight: no copy under a new id, and the delete reaches Google with the etag the insert returned
  later(1000);
  const f1 = mine('날아가는 중', dayKey(2), { t: '09:00' });
  let plan = J(env.calSyncPlan_(eve.aid)), res = G.exec(plan);          // the insert lands on Google ...
  dev(eve.pc, 'calDel', req(), f1.id);                                  // ... and the event is deleted here before the answer arrives
  eq(gone().map(x => [x.gid, x.etag, x.ins]), [['am' + f1.id, '', 1]], 'a tombstone for the deterministic id, with no etag yet');
  env.calSyncApply_(eve.aid, res);
  ok(!byTitle('날아가는 중'), 'the answer does not bring the deleted event back under a new id');
  eq(gone().map(x => [x.gid, x.etag, x.ins]), [['am' + f1.id, G.ev.get('am' + f1.id).etag, 0]], 'the tombstone took the etag the insert returned');
  let c = cycle(eve, G);
  eq(c.plan.ops.map(o => [o.op, !!o.etag]), [['del', true]], 'the delete carries If-Match'); eq(G.ev.get('am' + f1.id).status, 'cancelled', 'and lands'); eq(gone(), []);
  // an insert that never went out: one look, then nothing is left to delete
  const f2 = mine('보내기 전에 지움', dayKey(2)); dev(eve.pc, 'calDel', req(), f2.id);
  c = cycle(eve, G);
  eq(c.plan.ops, [], 'nothing is deleted blind'); eq(c.plan.get, ['am' + f2.id], 'the host looks for it first'); eq(gone(), [], 'and finding nothing, forgets it'); ok(!G.ev.has('am' + f2.id));
  // the same, but the answer of the insert is lost and only the list shows the event
  const f3 = mine('답을 잃음', dayKey(2));
  plan = J(env.calSyncPlan_(eve.aid)); res = G.exec(plan, { lose: true });
  dev(eve.pc, 'calDel', req(), f3.id); env.calSyncApply_(eve.aid, res);
  ok(!byTitle('답을 잃음'), 'a lost answer: the listed event is matched to the tombstone, not imported'); c = cycle(eve, G); eq(G.ev.get('am' + f3.id).status, 'cancelled');

  // 2. a delete that gets a 412: the newer of the two edits wins, and the tombstone is retired either way
  later(1000);
  const f4 = mine('원격이 먼저', dayKey(3), { t: '10:00' }); cycle(eve, G);
  later(5000); G.edit('am' + f4.id, { summary: '원격 수정(먼저)' });        // edited on Google ...
  later(5000); dev(eve.pc, 'calDel', req(), f4.id);                       // ... then deleted here: the delete is newer
  c = cycle(eve, G);
  eq(c.plan.ops.map(o => o.op), ['del'], 'the stale delete went out'); ok(G.log.includes('del am' + f4.id));
  ok(!byTitle('원격 수정(먼저)'), 'the newer delete wins: nothing comes back');
  c = cycle(eve, G); eq(G.ev.get('am' + f4.id).status, 'cancelled', 'and goes through with the fresh etag'); eq(gone(), []);
  c = cycle(eve, G); eq(c.plan.ops, [], 'nothing is retried afterwards');
  const f5 = mine('지운 뒤 원격 수정', dayKey(3), { t: '11:00' }); cycle(eve, G);
  later(5000); dev(eve.pc, 'calDel', req(), f5.id);                       // deleted here ...
  later(5000); G.edit('am' + f5.id, { summary: '원격이 나중' });            // ... then edited on Google: the edit is newer
  c = cycle(eve, G);
  ok(byTitle('원격이 나중'), 'the newer remote edit comes back'); eq(gone(), [], 'and the tombstone is retired');
  const n5 = G.log.length; c = cycle(eve, G); c = cycle(eve, G);
  eq(G.log.slice(n5), [], 'the stale delete is not retried'); eq(G.ev.get('am' + f5.id).status, 'confirmed');
  // a host that is asked for a delete without an etag refuses it (agenda_test); the plan never asks
  ok(!JSON.stringify(c.plan).includes('"op":"del","id":"am' + f5.id), 'no blind delete in a plan');

  // 3. the host's answer without `min` (the real one) still lets a full list drop what Google no longer has
  later(1000);
  const f6 = mine('구글에서 지워짐', dayKey(4)); cycle(eve, G);
  G.expire(); G.remove('am' + f6.id);
  plan = J(env.calSyncPlan_(eve.aid)); res = G.exec(plan); delete res.min;
  env.calSyncApply_(eve.aid, res);
  ok(!byTitle('구글에서 지워짐'), 'a full list without min still drops the event Google lacks');

  // 4. an insert that meets an existing id (a lost answer, or a cancelled one) is reconciled, never overwritten blindly
  later(1000);
  const f7 = mine('이미 있음', dayKey(5), { note: '로컬' });
  later(5000); G.edit('am' + f7.id, { summary: '이미 있음', description: '구글이 나중', start: { date: dayKey(5) }, end: { date: dayKey(6) } });   // a newer edit made it to Google, our answer was lost
  plan = J(env.calSyncPlan_(eve.aid));
  env.calSyncApply_(eve.aid, { ok: true, tok: 'tx', reset: false, min: plan.min, items: [], plan: plan.ops.map(o => ({ ref: o.ref, upd: o.upd })),
    results: plan.ops.map(o => ({ ref: o.ref, kind: 'put', status: 409, cur: J(G.ev.get(o.id)) })) });
  eq(byTitle('이미 있음').note, '구글이 나중', 'the newer Google edit wins over the retried insert');
  const f8 = mine('이미 있음 2', dayKey(5), { note: '로컬이 나중' });
  G.edit('am' + f8.id, { summary: '이미 있음 2', description: '구글(먼저)', start: { date: dayKey(5) }, end: { date: dayKey(6) } }); later(5000);
  dev(eve.pc, 'calSet', req(), f8.id, { note: '로컬이 나중' });
  plan = J(env.calSyncPlan_(eve.aid));
  env.calSyncApply_(eve.aid, { ok: true, tok: 'ty', reset: false, min: plan.min, items: [], plan: plan.ops.map(o => ({ ref: o.ref, upd: o.upd })),
    results: plan.ops.filter(o => o.id === 'am' + f8.id).map(o => ({ ref: o.ref, kind: 'put', status: 409, cur: J(G.ev.get(o.id)) })) });
  eq(byTitle('이미 있음 2').note, '로컬이 나중', 'a newer local edit is kept ...');
  c = cycle(eve, G);
  ok(c.plan.ops.some(o => o.id === 'am' + f8.id && o.etag), '... and goes up as an update with the etag Google handed back'); eq(G.ev.get('am' + f8.id).description, '로컬이 나중');
  // 5. an echo of our own write does not undo an edit made meanwhile (the plan went out, the phone edited, then Google finished writing the old plan)
  later(1000);
  const f9 = mine('원래 제목', dayKey(6), { t: '08:00' }); cycle(eve, G);
  later(5000); dev(eve.pc, 'calSet', req(), f9.id, { title: '원래 제목 (수정 1)' });
  plan = J(env.calSyncPlan_(eve.aid));                                    // goes out with the first edit ...
  later(3000); dev(eve.pc, 'calSet', req(), f9.id, { title: '폰에서 다시 고침' });   // ... the phone edits again at T+3 s
  later(7000); res = G.exec(plan);                                        // Google finishes the old plan at T+10 s
  env.calSyncApply_(eve.aid, res);
  eq(byTitle('폰에서 다시 고침') && byTitle('폰에서 다시 고침').id, f9.id, 'the echo of our own write does not replace the newer local edit');
  eq(list(eve.pc).g.pending, 1, 'it is still waiting to go up');
  c = cycle(eve, G); eq(G.ev.get('am' + f9.id).summary, '폰에서 다시 고침', 'and goes up with the etag the echo carried'); eq(list(eve.pc).g.pending, 0);
  // two edits in the same millisecond are still two revisions
  later(0); const f10 = mine('같은 순간', dayKey(6)); cycle(eve, G);
  plan = J(env.calSyncPlan_(eve.aid)); dev(eve.pc, 'calSet', req(), f10.id, { note: 'a' }); res = G.exec(plan); dev(eve.pc, 'calSet', req(), f10.id, { note: 'b' });
  env.calSyncApply_(eve.aid, res);
  c = cycle(eve, G); c = cycle(eve, G); eq(G.ev.get('am' + f10.id).description, 'b', 'a second edit in the same millisecond is a new revision, not the one that was sent');

  // 6. 41 tombstones waiting to be looked up: only what Google reported missing is forgotten, the rest wait for the next round
  later(1000);
  for (let i = 0; i < 41; i++) { const x = mine('지움 ' + i, dayKey(7)); dev(eve.pc, 'calDel', req(), x.id); }
  eq(gone().length, 41, '41 tombstones');
  c = cycle(eve, G);
  eq(c.plan.get.length, 40, 'one round looks up 40'); eq(gone().length, 1, 'and the 41st is still there');
  c = cycle(eve, G); eq(c.plan.get.length, 1); eq(gone(), [], 'the next round took it');
  // a lookup that fails does not make the calendar forget
  const x2 = mine('조회 실패', dayKey(7)); dev(eve.pc, 'calDel', req(), x2.id);
  plan = J(env.calSyncPlan_(eve.aid)); res = G.exec(plan); delete res.missing; res.items = [];
  env.calSyncApply_(eve.aid, res); eq(gone().length, 1, 'no "not found" answer: the tombstone stays');
  c = cycle(eve, G); eq(gone(), []);
  sync(eve.pc, 'aimon');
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

/* ======================================================================== Google keeps what this calendar cannot show (연우's #259) */
{
  const lea = account('lea', 'lea@example.com', ['pc', 'android']);
  const G = makeGoogle();
  const local = () => doc(lea).items;
  const LONG = '가'.repeat(3400), LONGT = 'T'.repeat(260);
  G.edit('gA', { summary: '긴 설명', description: LONG, start: { dateTime: gdt(2, '09:00'), timeZone: TZ }, end: { dateTime: gdt(2, '10:00'), timeZone: TZ },
    reminders: { useDefault: false, overrides: [{ method: 'popup', minutes: 10 }, { method: 'email', minutes: 1440 }] } });
  G.edit('gB', { summary: '기본 알림', description: 'short', start: { dateTime: gdt(3, '09:00'), timeZone: TZ }, end: { dateTime: gdt(3, '10:00'), timeZone: TZ }, reminders: { useDefault: true } });
  G.edit('gC', { summary: LONGT, start: { date: dayKey(4) }, end: { date: dayKey(5) }, reminders: { useDefault: true } });
  G.edit('gD', { summary: '구글에서 지울 일정', start: { date: dayKey(5) }, end: { date: dayKey(6) }, reminders: { useDefault: false } });
  G.edit('gE', { summary: '메모 일정', description: '원래 메모', start: { date: dayKey(7) }, end: { date: dayKey(8) }, reminders: { useDefault: false } });
  sync(lea.pc, 'google');
  let c = cycle(lea, G);
  eq(c.plan.ops.length, 0, 'a first pull sends nothing');
  const at = t => local().find(i => i.title.startsWith(t));
  eq(at('긴 설명').note.length, 2000, 'we show 2,000 characters of the note'); eq(at('T').title.length, 200); eq(at('기본').rem, 10, 'the default reminder shows as 10 minutes');
  const gA = () => G.ev.get('gA'), gB = () => G.ev.get('gB'), gC = () => G.ev.get('gC');
  const body = id => J(env.calSyncPlan_(lea.aid)).ops.find(o => o.id === id).body;

  // a. a change of colour alone never cuts the note, the title or the reminders
  later(1000);
  dev(lea.pc, 'calSet', req(), at('긴 설명').id, { color: 5 });
  dev(lea.pc, 'calSet', req(), at('기본').id, { color: 6 });
  dev(lea.pc, 'calSet', req(), at('T').id, { color: 7 });
  let b = body('gA');
  ok(!('description' in b) && !('summary' in b) && !('reminders' in b), 'a colour change carries no note, title or reminders: ' + Object.keys(b));
  eq(b.colorId, '5');
  c = cycle(lea, G);
  eq(c.plan.ops.length, 3, 'three patches went up');
  eq(gA().description, LONG, 'the 3,400-character note is whole on Google'); eq(gA().reminders.overrides.map(r => r.method + r.minutes), ['popup10', 'email1440'], 'both reminders stay');
  eq(gA().colorId, '5'); eq(gB().reminders, { useDefault: true }, 'the default reminders stay the default'); eq(gC().summary, LONGT, 'the long title is whole');
  eq(gC().colorId, '7');
  eq(env.calSyncPlan_(lea.aid).ops.length, 0, 'and nothing is left to send');

  // a note cut to our 2,000 characters is read-only here (연우's #301 item 3); everything else of the event is not
  eq([at('긴 설명').nc, at('기본').nc], [1, 0], 'only the cut note is marked');
  refuses(() => dev(lea.pc, 'calSet', req(), at('긴 설명').id, { note: 'x' + at('긴 설명').note }), /2000/, 'its note is refused');
  eq(dev(lea.pc, 'calOne', at('긴 설명').id).item.nc, 1, 'the editor is told');
  dev(lea.pc, 'calSet', req(), at('긴 설명').id, { note: at('긴 설명').note, rem: 10 });   // the same note again is no change

  // both sides edited: ours is newer, so our edit goes up and Google's newer note and title stay (and show here)
  const gE = () => G.ev.get('gE'), eid = at('메모').id, byId = x => local().find(i => i.id === x);
  later(1000);
  G.edit('gE', { description: '구글에서 고친 메모', summary: '구글에서 고친 제목' });
  later(1000);
  dev(lea.pc, 'calSet', req(), at('메모').id, { color: 9, rem: 20 });
  cycle(lea, G); cycle(lea, G);
  const ge = byId(eid);
  eq([ge.title, ge.note, ge.rem, ge.color], ['구글에서 고친 제목', '구글에서 고친 메모', 20, 9], 'our copy shows what Google holds, with our edit on top');
  eq([gE().summary, gE().description, gE().colorId, gE().reminders.overrides[0].minutes], ['구글에서 고친 제목', '구글에서 고친 메모', '9', 20], 'and Google got only our edit');
  later(1000);
  G.edit('gE', { summary: '메모 일정', description: '원래 메모' });
  cycle(lea, G);
  eq([byId(eid).title, byId(eid).note], ['메모 일정', '원래 메모'], 'an edit made on Google alone comes here as before');

  // a field we did change goes, the others stay
  later(1000);
  dev(lea.pc, 'calSet', req(), at('긴 설명').id, { title: '긴 설명 (고침)' });
  b = body('gA');
  ok(b.summary === '긴 설명 (고침)' && !('description' in b) && !('reminders' in b), 'a title change carries the title only: ' + Object.keys(b));
  cycle(lea, G);
  eq(gA().description, LONG); eq(gA().summary, '긴 설명 (고침)');
  later(1000);
  dev(lea.pc, 'calSet', req(), at('긴 설명').id, { rem: 30 });
  b = body('gA'); ok('reminders' in b && !('description' in b), 'a reminder change carries the reminders: ' + Object.keys(b));
  cycle(lea, G);
  eq(gA().reminders, { useDefault: false, overrides: [{ method: 'popup', minutes: 30 }] }, 'we write our one reminder when the user changed it');
  later(1000);
  dev(lea.pc, 'calSet', req(), at('메모').id, { note: '짧게' });
  b = body('gE'); ok(b.description === '짧게' && !('reminders' in b), 'a note the user wrote goes whole');
  cycle(lea, G); eq(G.ev.get('gE').description, '짧게'); eq(gA().description, LONG);

  // b. switching Google off and on again with no edit rewrites nothing and does not bring a deleted event back
  later(1000);
  const before = JSON.stringify([...G.ev.values()].map(e => [e.id, e.summary, e.description, e.reminders, e.colorId, e.etag]));
  later(1000); G.remove('gD');   // gone on Google while sync is off
  sync(lea.pc, 'aimon');
  dev(lea.pc, 'calAdd', req(), { title: '꺼진 동안 만든 일정', day: dayKey(6), tz: TZ });
  later(1000);
  dev(lea.pc, 'calSet', req(), at('기본').id, { color: 2 });
  sync(lea.pc, 'google');
  const pl = J(env.calSyncPlan_(lea.aid));
  eq(pl.ops.map(o => o.id).sort(), ['am' + at('꺼진').id, 'gB'].sort(), 'only the new and the edited event go up');
  const nb = pl.ops.find(o => o.id === 'gB').body; ok(!('description' in nb) && !('reminders' in nb) && nb.colorId === '2', 'the edited one carries its change only');
  c = cycle(lea, G);
  ok(!local().some(i => i.title === '구글에서 지울 일정'), 'an event deleted on Google while sync was off is dropped here, not made again');
  ok(!G.ev.has('amgD') && G.ev.get('gD').status === 'cancelled', 'and Google did not get it back');
  eq(gA().description, LONG); eq(gC().summary, LONGT);
  eq(G.ev.get('gB').description, 'short'); eq(G.ev.get('gB').reminders, { useDefault: true });
  ok(before.length > 0, 'a record of Google before');
  // switching with nothing edited sends no op at all
  later(1000); cycle(lea, G);
  sync(lea.pc, 'aimon'); sync(lea.pc, 'google');
  eq(J(env.calSyncPlan_(lea.aid)).ops.length, 0, 'off and on with no edit: nothing to send');
  c = cycle(lea, G); eq(c.plan.ops.length, 0);
  eq(gA().description, LONG); eq(gC().summary, LONGT);

  // an event deleted on Google and edited here comes back whole (the old values are not trusted)
  later(1000);
  G.remove('gB');
  dev(lea.pc, 'calSet', req(), at('기본').id, { color: 4 });
  cycle(lea, G); cycle(lea, G);
  ok(G.ev.get('gB').status === 'confirmed' && G.ev.get('gB').description === 'short', 'revived with the note it had: ' + JSON.stringify(G.ev.get('gB')));
}

/* ======================================================================== many events */
{
  const bob = account('bob', 'bob@example.com');
  const items = [];
  for (let i = 0; i < 5000; i++) items.push({ id: 'e' + i.toString(16).padStart(8, '0'), title: '일정 ' + i, day: env.calKey_(env.calToday_(clock, TZ) + (i % 400)), t: i % 3 ? '09:00' : '', mins: 30, rem: -1, upd: 1 });
  env.write_(env.docKey_(bob.aid, 'cal'), { seq: 1, value: { items, reqs: [], tz: TZ, sync: 'aimon', gone: [], g: {} }, at: 1, by: 'x' });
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
