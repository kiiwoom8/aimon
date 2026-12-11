import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const BACKUP = 'cd'.repeat(32), SECRET = 'ab'.repeat(32);
const FILES = ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'];
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { assert.ok(Buffer.byteLength(v) < 9000, 'a property over 9 KB: ' + k); data.set(k, v); },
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
function account(name, email, devs = ['pc', 'android']) {
  const id = sha(name).slice(0, 16), d = {};
  for (const k of devs) d[k + ':' + name] = { kind: k === 'pc' ? 'pc' : 'android', name: k, c: 1, s: 1 };
  env.write_('a:' + id, { email, c: 2, devs: d });
  props.setProperty(env.googleKey_(email), id);
  const me = k => ({ account: id, device: k + ':' + name, kind: k === 'pc' ? 'pc' : 'android', name: k, email });
  return { aid: id, pc: me('pc'), phone: me('android'), token: env.newWebSession_(id), email };
}
const dev = (me, fn, ...a) => { fresh(); return J(API[fn](me, ...a)); };
const web = (acc, fn, ...a) => { fresh(); return J(WEB[fn](acc.token, a)); };
const sign = (...lines) => createHmac('sha256', SECRET).update(lines.join('\n')).digest('hex');
const grant = (email, days, note = 'test') => {
  const ts = String(clock);
  fresh();
  return J(API.plusGrant(null, email, days, note, ts, sign('plus', email, String(days), note, ts)));
};
const DAY = 86400000, MB = 1048576;

const kim = account('kim', 'kim@example.com'), mia = account('mia', 'mia@example.com'), owner = account('owner', 'owner@example.com');
const slotsOf = n => { const m = {}; for (let i = 1; i <= n; i++) m[i] = '가 ' + i + ' | https://example.com/' + i; return m; };

/* ---- nobody has Plus; the limits are the free ones ---- */
let st = web(kim, 'status');
eq(st.plus.on, false); eq(st.plus.until, 0); eq(st.plus.paidOpen, false, 'no purchase while payments are off');
eq([st.plus.slots, st.plus.parcelMB], [30, 50]); eq([st.plus.plus.slots, st.plus.plus.parcelMB], [60, 1024]);
eq(env.limits_(kim.aid).parcelBytes, 50 * MB);

/* ---- the signed grant ---- */
let g = grant('kim@example.com', 30);
eq(g.until, clock + 30 * DAY, '30 days from now');
st = web(kim, 'status');
eq(st.plus.on, true); eq(st.plus.until, g.until); eq([st.plus.slots, st.plus.parcelMB], [60, 1024]);
eq(grant('kim@example.com', 10).until, g.until + 10 * DAY, 'a grant adds to what is left');
refuses(() => API.plusGrant(null, 'kim@example.com', 5, 'x', String(clock), 'f'.repeat(64)), /could not be verified/, 'a bad signature');
{
  const ts = String(clock), sig = sign('plus', 'kim@example.com', '5', 'once', ts);
  fresh(); API.plusGrant(null, 'kim@example.com', 5, 'once', ts, sig);
  refuses(() => { fresh(); API.plusGrant(null, 'kim@example.com', 5, 'once', ts, sig); }, /already used/, 'a signature once');
  refuses(() => { fresh(); API.plusGrant(null, 'kim@example.com', 6, 'once', ts, sig); }, /could not be verified/, 'days are signed');
  refuses(() => { fresh(); API.plusGrant(null, 'kim@example.com', 5, 'old', String(clock - 600000), sign('plus', 'kim@example.com', '5', 'old', String(clock - 600000))); }, /could not be verified/, 'an old timestamp');
}
refuses(() => grant('nobody@example.com', 5), /no Aimon account/, 'an unknown address');
refuses(() => grant('kim@example.com', -1), /0~3650/, 'negative days');
refuses(() => grant('kim@example.com', 4000), /0~3650/, 'too many days');
eq(web(mia, 'status').plus.on, false, 'another account is untouched');
ok(!('plusGrant' in env.WEB_), 'the signed grant is not a web call');
// a client cannot write the document, and it reaches devices through wait
refuses(() => dev(kim.pc, 'put', 'plus', { until: clock + 9e12 }), /server only/, 'put plus');
ok('plus' in API.wait(kim.pc, 0, 0).docs, 'a device hears of Plus through wait');

/* ---- parcels: 50 MB, or 1 GB with Plus, the allowed size signed into the ticket ---- */
cache.set('l:' + mia.phone.device, String(clock)); cache.set('l:' + kim.phone.device, String(clock));
{
  const big = 600 * MB;
  const s = dev(kim.pc, 'parcelSend', kim.phone.device, 'movie.mp4', big, 'video/mp4');
  const q = new URL(s.up).searchParams;
  eq(q.get('m'), String(1024 * MB), 'a Plus ticket names the allowed size');
  eq(q.get('s'), createHmac('sha256', BACKUP).update('parcel-up\n' + s.id + '\n' + big + '\n' + q.get('e') + '\nmax\n' + 1024 * MB).digest('hex'), 'the size is signed with the rest');
  eq(s.max, 1024 * MB);
  refuses(() => dev(kim.pc, 'parcelSend', kim.phone.device, 'x', 1024 * MB + 1, ''), /1GB/, 'over 1 GB, even for Plus');
  eq(dev(kim.pc, 'parcelSend', kim.phone.device, 'x', 1024 * MB, '').max, 1024 * MB, '1 GB exactly');
  // a file within 50 MB carries no `m`: the ticket is the old one
  const small = dev(kim.pc, 'parcelSend', kim.phone.device, 'a', 1000, '');
  const sq = new URL(small.up).searchParams;
  ok(!sq.has('m'), 'a small file has the old ticket');
  eq(sq.get('s'), createHmac('sha256', BACKUP).update('parcel-up\n' + small.id + '\n1000\n' + sq.get('e')).digest('hex'));
  // an account without Plus
  const t = dev(mia.pc, 'parcelSend', mia.phone.device, 'b', 50 * MB, '');
  ok(!new URL(t.up).searchParams.has('m')); eq(t.max, 50 * MB);
  refuses(() => dev(mia.pc, 'parcelSend', mia.phone.device, 'b', 50 * MB + 1, ''), /50MB/, 'a free account stops at 50 MB');
}

/* ---- shortcuts: 30, or 60 with Plus (the web editor); devices leave 31-60 alone ---- */
{
  const set = (acc, n, base) => web(acc, 'setSlots', slotsOf(n), base);
  refuses(() => set(mia, 31), /1~30번/, 'a free account may not fill slot 31');
  let r = set(mia, 30); ok(r.stored, '30 fit');
  r = set(kim, 60); ok(r.stored, '60 fit for Plus'); eq(Object.keys(r.value.slots).length, 60);
  refuses(() => set(kim, 61), /1~60번/, 'not 61');
  // a device (v 3, knows 30) writes the document: 31-60 stay
  const cur = dev(kim.pc, 'get', 'slots');
  const sub = { slots: slotsOf(30), updated: 1, by: 'pc', v: 3 };
  sub.slots[5] = '고침 | https://example.com/changed';
  r = dev(kim.pc, 'put', 'slots', sub, cur.seq);
  ok(r.stored, 'the device wrote');
  eq(Object.keys(r.value.slots).length, 60, '31-60 survived the device write');
  eq(r.value.slots[5], '고침 | https://example.com/changed', 'its own change is kept');
  eq(r.value.slots[45], '가 45 | https://example.com/45');
  // an old build (no v) cannot erase them either, and cannot write above 30
  r = dev(kim.pc, 'put', 'slots', { slots: { 1: 'a | https://a.example/', 40: 'x | https://x.example/' }, updated: 2, by: 'old' });
  eq(r.value.slots[40], '가 40 | https://example.com/40', 'an old build neither erases nor changes 31-60');
  eq(r.value.slots[12], '가 12 | https://example.com/12', 'and 10-30 stay as before');
  // when Plus lapses, what is stored stays, but the editor is held to 30 again
  env.commit_(kim.aid, null, [], { plus: { until: clock - 1 } }, 'test');
  eq(web(kim, 'status').plus.on, false, 'Plus lapsed');
  eq(Object.keys(web(kim, 'slots').value.slots).length, 52, 'stored slots are never dropped (the old build had written 1-9 only)');
  refuses(() => set(kim, 60), /1~30번/, 'the editor is held to 30 again');
  ok(set(kim, 30).stored, '30 are fine');
  grant('kim@example.com', 5);
  // a writer that knows 60 (v 4) is the truth for them
  const c2 = dev(kim.pc, 'get', 'slots');
  r = web(kim, 'setSlots', slotsOf(45), c2.seq);
  ok(r.stored);
  r = dev(kim.pc, 'put', 'slots', { slots: slotsOf(40), updated: 3, by: 'new', v: 4 });
  eq(Object.keys(r.value.slots).length, 40, 'v 4 writes the whole list');
}

/* ---- the admin ---- */
{
  refuses(() => web(kim, 'adminPlus', '', 10), /관리자만/, 'only the admin');
  let r = web(owner, 'adminPlus', '', 7);
  eq(r.self, true); eq(r.until, clock + 7 * DAY);
  r = web(owner, 'adminPlus', 'mia@example.com', 3);
  eq(r.self, false); eq(r.until, clock + 3 * DAY);
  eq(web(mia, 'status').plus.on, true, 'the admin gave mia Plus');
  r = web(owner, 'adminPlus', 'mia@example.com', 0);
  eq(r.until, 0); eq(web(mia, 'status').plus.on, false, '0 days ends it');
  refuses(() => web(owner, 'adminPlus', 'ghost@example.com', 3), /no Aimon account/, 'an unknown address');
  refuses(() => web(owner, 'adminPlus', 'mia@example.com', -5), /0~3650/, 'days out of range');
}

/* ---- the paid path is closed with the paid coins ---- */
refuses(() => env.plusPaid_({ provider: 'toss', order: 'o1', account: kim.aid, pack: 'plus-30', krw: 3000 }), /열리지 않았|not available/, 'no paid Plus while A.PAID_ON is off');
eq(vm.runInContext('A.PAID_ON', env), false);
// even with payments on, a pack without a price is refused (the prices are set when payments open)
vm.runInContext('A.PAID_ON = true', env);
refuses(() => env.plusPaid_({ provider: 'toss', order: 'o1', account: kim.aid, pack: 'plus-30', krw: 3000 }), /pack price/, 'no price, no sale');
vm.runInContext('PLUS_.PACKS["plus-30"].krw = 3000', env);
{
  const before = env.plusUntil_(kim.aid);
  const r = env.plusPaid_({ provider: 'toss', order: 'o1', account: kim.aid, pack: 'plus-30', krw: 3000 });
  eq(r.until, before + 30 * DAY);
  ok(env.plusPaid_({ provider: 'toss', order: 'o1', account: kim.aid, pack: 'plus-30', krw: 3000 }).repeat, 'an order is booked once');
  eq(env.plusUntil_(kim.aid), before + 30 * DAY);
  refuses(() => env.plusPaid_({ provider: 'toss', order: 'o2', account: kim.aid, pack: 'plus-30', krw: 1 }), /pack price/, 'the wrong amount');
}
vm.runInContext('A.PAID_ON = false', env);

/* ---- Plus never touches PvP or coins ---- */
{
  const src = ['Battle', 'Pvp'].map(f => readFileSync(new URL('../server/' + f + '.js', import.meta.url), 'utf8')).join('\n');
  ok(!/plusOn_|plusUntil_|plusView_|limits_|LIMITS_/.test(src), 'Battle.js and Pvp.js do not read Plus');
  const wallet = readFileSync(new URL('../server/Code.js', import.meta.url), 'utf8');
  const shop = wallet.slice(wallet.indexOf('function walletOf_'), wallet.indexOf('function points_'));
  ok(!/plusOn_|limits_|plusUntil_/.test(shop), 'the wallet and the shop do not read Plus');
}

console.log('plus test: ' + checks + ' checks passed');
