// Offline test of server/Parcel.js (docs/SERVER.md "Parcels") against the real server code, run in memory like
// social_test.mjs with every server file loaded: a file from one device to another of the same account, the signed VM
// tickets, the pet carried to a running receiver (presence `parcel`, reason parcel, cleared by the next hand-over), a
// receiver that is not running (the parcel waits, she stays), limits (size, a day's count, the rate limit), who may do
// what, file names, the `parcels` document (server only, heard through `wait`), expiry. No live server is touched.
//
//     node tools/parcel_test.mjs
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
  ADMIN_HASHES: [], LOGIN_SECRET: SECRET, BACKUP_SECRET: BACKUP,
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

/* one account, a PC and a phone; `online` marks a device as running (it called the server lately) */
const aid = sha('parcel-acct').slice(0, 16);
const pc = { account: aid, device: 'pc:one', kind: 'pc', name: '책상 PC', email: 'kim@example.com' };
const phone = { account: aid, device: 'android:two', kind: 'android', name: '갤럭시', email: 'kim@example.com' };
const other = { account: sha('other').slice(0, 16), device: 'pc:x', kind: 'pc', name: 'X', email: 'x@example.com' };
env.write_('a:' + aid, { email: pc.email, c: 2, devs: { [pc.device]: { kind: 'pc', name: pc.name, c: 1, s: 1 }, [phone.device]: { kind: 'android', name: phone.name, c: 1, s: 1 } } });
env.write_('a:' + other.account, { email: other.email, c: 1, devs: { [other.device]: { kind: 'pc', name: 'X', c: 1, s: 1 } } });
const online = (dev, on = true) => { if (on) cache.set('l:' + dev.device, String(clock)); else cache.delete('l:' + dev.device); };
const API = env.API_;
const call = (me, fn, ...args) => { clearLimits(); return JSON.parse(JSON.stringify(API[fn](me, ...args))); };
const hmac = text => createHmac('sha256', BACKUP).update(text).digest('hex');

/* ---- the sender names the receiver and the file: a signed upload address ---- */
online(pc); online(phone);
call(pc, 'claim', 'input', '{"mood":1}');
let s = call(pc, 'parcelSend', phone.device, '고양이 사진.jpg', 123456, 'image/jpeg');
ok(/^[0-9a-f]{16}$/.test(s.id), 'an id of 16 hex');
const up = new URL(s.up);
eq(up.origin + up.pathname, 'https://aimon-132-145-120-208.sslip.io/parcel/up/' + s.id, 'the VM upload address');
eq(up.searchParams.get('n'), '123456', 'the size is bound into the ticket');
eq(up.searchParams.get('s'), hmac('parcel-up\n' + s.id + '\n123456\n' + up.searchParams.get('e')), 'the upload ticket is HMAC(BACKUP_SECRET)');
ok(Number(up.searchParams.get('e')) - clock === 30 * 60000, 'the upload ticket lasts 30 minutes');
eq(call(phone, 'parcelInbox').list, [], 'nothing for the receiver before ready');
refuses(() => call(phone, 'parcelGet', s.id), /invalid_argument: .*올리는 중/, 'no download before ready');
refuses(() => call(phone, 'parcelReady', s.id, true), /invalid_argument: .*보낸 파일이 아니에요/, 'only the sender says ready');

/* ---- ready, carried: the pet goes to the running receiver with the parcel's id ---- */
let pres = call(pc, 'parcelReady', s.id, true, '{"mood":2}', 5000);
eq(pres.delivery, 'moved', 'she carries it');
eq([pres.owner, pres.reason, pres.parcel], [phone.device, 'parcel', s.id], 'the receiver holds her, with the parcel');
eq(pres.state, { mood: 2 }, 'the sender\'s core state goes with her');
eq(pres.from, pc.device, 'the sender may still show her: the receiver waits for its release (never on two screens)');
ok(!pres.clear, 'not clear until the sender lets her go');
let inbox = call(phone, 'parcelInbox');
eq(inbox.list.map(p => [p.id, p.name, p.size, p.mime, p.fromName, p.st]), [[s.id, '고양이 사진.jpg', 123456, 'image/jpeg', '책상 PC', 'ready']], 'the receiver\'s inbox');
eq(call(pc, 'parcelInbox').list, [], 'the sender\'s inbox stays empty');
const w = call(phone, 'wait', 0, 0);
ok(w.docs.parcels && w.docs.parcels.value.list.some(p => p.id === s.id), 'wait carries the parcels document');
refuses(() => call(phone, 'put', 'parcels', { list: [] }), /written by the server only/, 'put refuses parcels');
let g = call(phone, 'parcelGet', s.id);
const gu = new URL(g.url);
eq(gu.pathname, '/parcel/get/' + s.id, 'the download address');
eq(gu.searchParams.get('s'), hmac('parcel-get\n' + s.id + '\n' + gu.searchParams.get('e')), 'the download ticket');
ok(g.exp - clock === 60 * 60000, 'a download link lasts an hour');
eq([g.name, g.size, g.from], ['고양이 사진.jpg', 123456, '책상 PC'], 'what the receiver saves');
refuses(() => call(pc, 'parcelGet', s.id), /이 기기로 온 파일이 아니에요/, 'only the receiver downloads');
eq(call(phone, 'parcelGot', s.id), { got: true }, 'taken');
eq(call(phone, 'parcelInbox').list, [], 'a taken parcel leaves the inbox');
refuses(() => call(phone, 'parcelGet', s.id), /not_found/, 'and cannot be downloaded again');
eq(call(phone, 'parcelGot', s.id), { got: true }, 'a second got is harmless');

/* ---- the next hand-over has no parcel ---- */
call(pc, 'release');
pres = call(phone, 'claim', 'input');
pres = call(phone, 'send', 'pc', null, 0);
eq([pres.owner, pres.reason, pres.parcel], [pc.device, 'send', null], 'a later hand-over carries no parcel');

/* ---- the receiver is not running: the parcel waits, she stays ---- */
call(phone, 'release');
call(pc, 'claim', 'input');
online(phone, false);
s = call(pc, 'parcelSend', phone.device, 'notes.txt', 10, 'text/plain');
pres = call(pc, 'parcelReady', s.id, true);
eq([pres.delivery, pres.owner, pres.parcel], ['offline', pc.device, null], 'offline receiver: she stays');
eq(call(phone, 'parcelInbox').list.map(p => p.id), [s.id], 'the parcel waits in its inbox');
eq(call(pc, 'parcelReady', s.id, true).delivery, 'offline', 'ready twice is harmless');

/* ---- not carried (the sender does not hold her, or asked not to) ---- */
online(phone);
s = call(pc, 'parcelSend', phone.device, 'a.png', 1, 'image/png');
pres = call(pc, 'parcelReady', s.id, false);
eq([pres.delivery, pres.owner], ['kept', pc.device], 'not carried: she stays');
s = call(phone, 'parcelSend', pc.device, 'b.png', 1, 'image/png');
pres = call(phone, 'parcelReady', s.id, true);
eq([pres.delivery, pres.owner], ['kept', pc.device], 'a sender that does not hold her cannot move her');
eq(call(pc, 'parcelInbox').list.map(p => p.name), ['b.png'], 'the PC gets the phone\'s file');

/* ---- cancel: an upload that failed ---- */
s = call(pc, 'parcelSend', phone.device, 'c.bin', 5);
refuses(() => call(phone, 'parcelCancel', s.id), /보낸 파일이 아니에요/, 'only the sender cancels');
eq(call(pc, 'parcelCancel', s.id), { cancelled: true }, 'cancelled');
eq(call(pc, 'parcelCancel', s.id), { cancelled: false }, 'twice: nothing to cancel');
refuses(() => call(pc, 'parcelReady', s.id, true), /not_found/, 'a cancelled parcel is gone');

/* ---- what may be sent, and to whom ---- */
refuses(() => call(pc, 'parcelSend', pc.device, 'x', 1), /invalid_argument: .*이 기기로는/, 'not to itself');
refuses(() => call(pc, 'parcelSend', other.device, 'x', 1), /not_found: .*기기를 찾지/, 'not to another account\'s device');
refuses(() => call(pc, 'parcelSend', phone.device, 'x', 0), /빈 파일/, 'not an empty file');
refuses(() => call(pc, 'parcelSend', phone.device, 'x', 50 * 1024 * 1024 + 1), /50MB/, 'at most 50 MB');
ok(call(pc, 'parcelSend', phone.device, 'x', 50 * 1024 * 1024).id, '50 MB exactly is fine');
const names = [['../../etc/passwd', '_.._etc_passwd'], ['a<b>:"c|d?*.txt', 'a_b___c_d__.txt'], ['  .hidden. ', 'hidden'],
  ['CON.txt', '_CON.txt'], ['', 'file'], ['x'.repeat(200) + '.jpeg', 'x'.repeat(115) + '.jpeg'], ['사진\u0007.jpg', '사진_.jpg']];
for (const [given, want] of names) eq(env.parcelName_(given), want, 'file name ' + JSON.stringify(given));
eq(env.parcelMime_('Image/PNG'), 'image/png', 'a mime type is kept, lower case');
eq(env.parcelMime_('text/html; charset=utf-8'), 'application/octet-stream', 'anything else is a plain download');

/* ---- a day's limit and the document's size ---- */
for (let i = 0; i < 60; i++) {
  try { call(pc, 'parcelSend', phone.device, 'n' + i, 1); }
  catch (e) { ok(/busy: .*오늘은/.test(e.message), 'the day\'s count stops it: ' + e.message); break; }
}
const doc = JSON.parse(data.get(env.docKey_(aid, 'parcels'))).value;
ok(doc.list.length <= 12, 'at most 12 parcels in the document');
ok(doc.list.filter(p => p.st === 'ready').length >= 1, 'a waiting parcel is kept while uploads come and go');
later(24 * 3600000 + 1000);
online(pc); online(phone);
eq(call(phone, 'parcelInbox').list, [], 'a parcel lives a day');
ok(call(pc, 'parcelSend', phone.device, 'next day', 1).id, 'a new Korea day sends again');

/* ---- the rate limit (cache counters, not cleared here) ---- */
let busy = false;
for (let i = 0; i < 12 && !busy; i++) {
  try { API.parcelSend(pc, phone.device, 'r' + i, 1); } catch (e) { busy = /busy:/.test(e.message); }
}
ok(busy, 'the per-minute rate limit');

/* ---- the bag: the file goes where she is summoned (2026-12-10) ---- */
later(2 * 24 * 3600000);
{
  const tab = { account: aid, device: 'android:three', kind: 'android', name: '탭', email: pc.email };
  const a = env.read_('a:' + aid);
  a.devs[tab.device] = { kind: 'android', name: tab.name, c: 1, s: 1 };
  env.write_('a:' + aid, a);
  const bag = () => Number(env.presence_(aid).bag) || 0;
  const list = me => call(me, 'parcelInbox').list.map(p => p.name);
  const put = (me, name) => call(me, 'parcelSend', 'bag', name, 5, 'text/plain').id;
  online(pc); online(phone); online(tab);
  call(phone, 'summon');
  eq(bag(), 0, 'no bag to begin with');
  const one = put(phone, 'one.txt'), two = put(phone, 'two.txt');
  eq(bag(), 2, 'both files are in the bag while they upload');
  ok(call(tab, 'wait', 0, 0).presence.bag === 2, 'every device hears of the bag');
  let p = call(phone, 'parcelReady', one, true, '{}', 1000);
  eq([p.delivery, p.owner, p.bag], ['bag', phone.device, 2], 'ready: she stays here, the bag on, even when asked to carry');
  eq([list(phone), list(pc), list(tab)], [[], [], []], 'no device lists a bagged file before a summon');
  refuses(() => call(pc, 'parcelGet', one), /이 기기로 온 파일이 아니에요/, 'nor downloads it');
  call(phone, 'dismiss');
  eq([bag(), list(pc)], [2, []], 'sent away: the bag stays with her');
  p = call(pc, 'summon');
  eq([p.owner, p.bag], [pc.device, 2], 'summoned to the PC, still wearing it');
  eq(list(pc), ['one.txt'], 'the PC may fetch what is uploaded');
  call(phone, 'parcelReady', two, true);
  eq(list(pc), ['one.txt', 'two.txt'], 'an upload that ends after the summon arrives too');
  eq(call(pc, 'parcelInbox').list[0].bag, 1, 'marked as from the bag');
  call(pc, 'park');
  eq(bag(), 2, 'a park keeps the bag');
  p = call(tab, 'summon');
  eq([p.bag, list(pc), list(tab)], [2, [], ['one.txt', 'two.txt']], 'taken on to a third device: that one fetches');
  refuses(() => call(pc, 'parcelGet', one), /이 기기로 온 파일이 아니에요/, 'the second cannot any more');
  ok(call(tab, 'parcelGet', one).url.includes('/parcel/get/' + one), 'a download link for the holder');
  eq(call(tab, 'parcelGot', one), { got: true }, 'got');
  eq(bag(), 1, 'one file left: the bag stays on');
  eq(call(pc, 'parcelGot', two), { got: true }, 'a device that saved it before she moved on may still say so');
  eq([bag(), 'bag' in env.presence_(aid)], [0, false], 'all got: the bag comes off');
  refuses(() => call(phone, 'parcelGot', one), /이 기기로 온 파일이 아니에요/, 'the sender cannot take its own file');

  let x = put(phone, 'fail.txt');
  eq(call(phone, 'parcelCancel', x), { cancelled: true }, 'an upload that failed');
  eq(bag(), 0, 'leaves the bag');
  x = put(pc, 'crash.txt');
  eq(call(phone, 'parcelInbox', { fresh: 1 }).bag, 1, 'another device starting leaves this one\'s upload');
  const again = call(pc, 'parcelInbox', { fresh: 1 });
  eq([again.bag, again.dropped], [0, 1], 'the device itself starting again drops it, and says how many');
  eq(call(pc, 'parcelInbox', { fresh: 1 }).dropped, 0, 'once');
  x = put(pc, 'ready.txt');
  call(pc, 'parcelReady', x, false);
  eq(call(pc, 'parcelInbox', { fresh: 1 }).bag, 1, 'but never a file that is uploaded');
  x = put(pc, 'mid-upload.txt');
  eq([call(tab, 'parcelUnbag'), bag()], [{ dropped: 2 }, 0], 'any device empties the bag');
  refuses(() => call(pc, 'parcelReady', x, false), /not_found/, 'an upload that ends after that is refused');
  eq(call(tab, 'parcelUnbag'), { dropped: 0 }, 'an empty bag: nothing to drop');
  const direct = call(pc, 'parcelSend', phone.device, 'direct.txt', 5).id;
  call(pc, 'parcelReady', direct, false);
  for (let i = 0; i < 11; i++) put(pc, 'f' + i);
  refuses(() => put(pc, 'too many'), /invalid_argument: .*가득/, 'a full bag refuses the next file');
  refuses(() => call(pc, 'parcelSend', phone.device, 'x', 5), /invalid_argument: .*가득/, 'and drops nothing for a direct one');
  eq([bag(), list(phone)], [11, ['direct.txt']], 'nothing was dropped');
  ok(Buffer.byteLength(data.get(env.docKey_(aid, 'parcels'))) < 9000, 'the document fits one property');
  later(3600000 + 1000);
  eq(call(pc, 'parcelInbox').bag, 0, 'uploads nobody finished in an hour are gone');
  eq(bag(), 0, 'and the bag comes off');
  x = put(pc, 'old.txt');
  call(pc, 'parcelReady', x, false);
  later(24 * 3600000 + 1000);
  eq([call(tab, 'parcelInbox').bag, bag()], [0, 0], 'a file nobody took in a day empties the bag');
  const alone = env.read_('a:' + other.account);
  ok(alone, 'an account with one device');
  refuses(() => call(other, 'parcelSend', 'bag', 'x', 1), /not_found: .*기기를 찾지/, 'has nobody to carry it to');
  ok(env.AUTHED_.parcelUnbag, 'parcelUnbag is reachable');
}

/* ---- no BACKUP_SECRET: a clear error, not a broken link ---- */
vm.runInContext('BACKUP_SECRET = undefined', env);
refuses(() => call(pc, 'parcelSend', phone.device, 'z', 1), /not_found: .*준비되지/, 'without the VM secret');

console.log('parcel test: ' + checks + ' checks passed');
