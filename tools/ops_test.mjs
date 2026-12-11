// Offline test of server/Ops.js (docs/SERVER.md "Operations") against the real server code, run in memory as in
// pet_settings_test.mjs: the signed backup dump and restore (round trip, replay and forgery refused, one account's
// keys only), the VM's status, the opt-in reports (refused while off, size cap, 30-day expiry, per-hour limit, the
// admin view), the account export (no credentials) and deletion (typed phrase, every key of the account gone, the
// other accounts untouched). No live server is touched.
//
//     node tools/ops_test.mjs
import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const SECRET = 'ab'.repeat(32), BACKUP = 'cd'.repeat(32);
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => data.set(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
const sha = text => createHash('sha256').update(text, 'utf8').digest('hex');
const env = vm.createContext({
  ADMIN_HASHES: [sha('owner@example.com')], LOGIN_SECRET: SECRET, BACKUP_SECRET: BACKUP, CONTACT_EMAIL: 'owner@example.com',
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
    computeHmacSha256Signature: (text, key) => [...createHmac('sha256', key).update(text).digest()],
    getUuid: () => randomUUID(), sleep() {}
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);

let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(JSON.parse(JSON.stringify(a)), b, msg); checks++; };
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const refuses = (fn, re, msg) => { assert.throws(fn, e => re.test(String(e.message)), msg); checks++; };
const sign = (...lines) => createHmac('sha256', BACKUP).update(lines.join('\n')).digest('hex');
const now = () => Date.now();

function makeAccount(name, email, deviceCount = 1) {
  const aid = sha(name).slice(0, 16), devs = {}, keys = [];
  for (let i = 0; i < deviceCount; i++) {
    const key = 'ak1.' + sha(name + i), id = 'pc:' + name + i;
    devs[id] = { kind: 'pc', name: 'PC ' + i, k: sha(key), c: 1, s: 2 };
    env.write_('d:' + sha(key), { a: aid, id });
    keys.push({ key, id });
  }
  env.write_('a:' + aid, { email, c: 5, devs, relay: 'ee'.repeat(32) });
  props.setProperty(env.googleKey_(email), aid);
  env.write_(env.docKey_(aid, 'slots'), { seq: 3, value: { slots: { 1: 'a | b' } }, at: 1, by: 'x' });
  env.write_(env.docKey_(aid, 'wallet'), { seq: 4, value: { coins: 12, n: 2 }, at: 1, by: 'server' });
  env.write_(env.docKey_(aid, 'ledger'), { seq: 4, value: { entries: [{ n: 1, delta: 12 }] }, at: 1, by: 'server' });
  env.write_(env.docKey_(aid, 'aimons'), { seq: 4, value: { active: 'a1', list: [{ id: 'a1', line: 'nyamo' }] }, at: 1, by: 'server' });
  props.setProperty('q:' + aid, '7');
  return { aid, keys };
}
const A1 = makeAccount('alice', 'alice@example.com', 2), A2 = makeAccount('bobby', 'bob@example.com');
const owner = makeAccount('owner', 'owner@example.com');
const meOf = (acc, i = 0) => ({ account: acc.aid, device: acc.keys[i].id, kind: 'pc', name: 'PC ' + i, email: '' });
const tokenOf = acc => env.newWebSession_(acc.aid);
const web = (tok, fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](tok, args)));
const tA = tokenOf(A1), tO = tokenOf(owner);

// ---- backup dump: signed, once, everything but sessions
let ts = now();
const dump = env.API_.backupDump(null, ts, sign('backup', String(ts)));
ok(dump.props['o:' + A1.aid + ':ledger'] && dump.props['a:' + A1.aid] && dump.props['d:' + sha(A1.keys[0].key)], 'dump lacks documents');
ok(!Object.keys(dump.props).some(k => k.startsWith('w:')), 'a web session is in the dump');
eq(dump.accounts, 3, 'account count');
refuses(() => env.API_.backupDump(null, ts, sign('backup', String(ts))), /already used/, 'replayed request accepted');
ts = now(); refuses(() => env.API_.backupDump(null, ts, 'f'.repeat(64)), /auth:/, 'forged signature accepted');
ts = now() - 600000; refuses(() => env.API_.backupDump(null, ts, sign('backup', String(ts))), /auth:/, 'old request accepted');

// ---- export: no credentials, every document
const ex = web(tA, 'exportData');
eq(ex.account.email, 'alice@example.com'); eq(ex.devices.length, 2);
ok(ex.documents.ledger.value.entries.length === 1 && ex.documents.wallet.value.coins === 12 && ex.documents.aimons, 'export lacks documents');
const text = JSON.stringify(ex);
ok(!text.includes(sha(A1.keys[0].key)) && !text.includes('ee'.repeat(32)) && !text.includes('bob@example.com'), 'credentials or another account in the export');

// ---- reports: refused while off, then on
refuses(() => env.API_.report(meOf(A1), 'crash', '1.1.0', 'boom'), /reports are off/, 'a report while off');
eq(web(tA, 'status').reports, { on: 0, asked: 0 });
eq(web(tA, 'setReports', 1).reports, { on: 1, asked: 1 });
refuses(() => env.API_.put(meOf(A1), 'reports', { on: 1 }), /server only/, 'a device wrote the reports setting');
const r = env.API_.report(meOf(A1), 'crash', '1.1.0', 'exception C0000005 at Aimon.exe+0x1234');
eq(r.kept, 1);
refuses(() => env.API_.report(meOf(A1), 'weird', '1', 'x'), /crash or perf/, 'a bad kind');
refuses(() => env.API_.report(meOf(A2), 'start', '1.1.0', ''), /reports are off/, 'a start while off');
// size cap: long texts are cut and the record stays under the cap, oldest first out
for (let i = 0; i < 4; i++) env.API_.report(meOf(A1, 1), 'perf', '1.1.0', ('p95=21ms ' + i + ' ').repeat(300));
const rec = JSON.parse(props.getProperty('r:' + A1.aid + ':pc-alice1'));
ok(JSON.stringify(rec).length <= 4200, 'record over the cap: ' + JSON.stringify(rec).length);
ok(rec.items.every(i => i.text.length <= 900), 'item over the cap');
// per hour limit
let limited = 0;
for (let i = 0; i < 20; i++) { try { env.API_.report(meOf(A1, 1), 'perf', '1', 'x'); } catch (e) { if (/busy:/.test(e.message)) limited++; } }
ok(limited > 0, 'no per-hour limit');
// expiry: the purge removes records whose items are all old
const old = JSON.parse(props.getProperty('r:' + A1.aid + ':pc-alice0'));
old.items[0].at = now() - 31 * 86400000;
Object.values(old.b || {}).forEach(e => { e[2] = now() - 31 * 86400000; });   // the build counters of a crash expire too
props.setProperty('r:' + A1.aid + ':pc-alice0', JSON.stringify(old));
cache.delete('rp:purge'); env.reportsPurge_(true);
ok(!props.getProperty('r:' + A1.aid + ':pc-alice0'), 'an expired report stayed');

// ---- the admin view: owner only
env.API_.report(meOf(A1), 'crash', '1.1.0', 'again');
refuses(() => env.WEB_.adminOps(tA, []), /auth:/, 'a non-admin saw the admin view');
const view = web(tO, 'adminOps');
ok(view.reports.length >= 1 && view.reports[0].items[0].text, 'admin sees no reports');
eq(view.contact, 'owner@example.com'); eq(view.ops, null);
ok(!JSON.stringify(view).includes('alice@example.com'), 'an address in the admin view');

// ---- crash-free sessions per build (the admin view's table; the clients send `start` once per program start)
{
  const C = makeAccount('carol', 'carol@example.com', 3);
  web(tokenOf(C), 'setReports', 1);
  const pc = i => meOf(C, i), phone = n => ({ account: C.aid, device: 'android:ph' + n, kind: 'android', name: 'Phone ' + n });
  const rep = (me, kind, build, text = '') => env.API_.report(me, kind, build, text);
  rep(pc(0), 'start', '1.1.0+2000'); rep(pc(0), 'start', '1.1.0+2000'); rep(pc(1), 'start', '1.1.0+2000');
  rep(pc(1), 'crash', '1.1.0+2000', 'exception C0000005 at Aimon.exe+0x1');
  rep(pc(2), 'start', '1.1.0+1000'); rep(pc(2), 'crash', '1.1.0', 'a build from before the start reports');
  rep(phone(1), 'start', '1.10'); rep(phone(2), 'start', '1.10'); rep(phone(2), 'crash', '1.10', 'java.lang.Foo in main');
  rep(phone(1), 'start', '1.9');
  const startOnly = JSON.parse(props.getProperty('r:' + C.aid + ':' + env.devPath_('pc:carol0')));
  eq(startOnly.items, [], 'a start left an item');
  eq(startOnly.b['1.1.0+2000'].slice(0, 2), [2, 0], 'a device counts its own sessions');
  let b = web(tO, 'adminOps').builds;
  eq(b.pc.slice(0, 2), [{ build: '1.1.0+2000', devices: 2, sessions: 3, crashes: 1, free: 66.7 },
                        { build: '1.1.0+1000', devices: 1, sessions: 1, crashes: 0, free: 100 }], 'pc rows');
  ok(b.pc[2].build === '1.1.0' && b.pc[2].sessions === 0 && b.pc[2].crashes >= 1 && b.pc[2].free === null, 'a build with no sessions has no percentage');
  eq(b.android, [{ build: '1.10', devices: 2, sessions: 2, crashes: 1, free: 50 }, { build: '1.9', devices: 1, sessions: 1, crashes: 0, free: 100 }], 'phone rows: 1.10 above 1.9');
  const v = web(tO, 'adminOps');
  ok(!v.reports.some(r => r.device === 'pc:carol0'), 'a start-only device is listed with reports');
  ok(!JSON.stringify(v.builds).includes(C.aid.slice(0, 6)) && !JSON.stringify(v.builds).includes('carol'), 'an account or device in the table');
  refuses(() => env.WEB_.adminOps(tA, []), /auth:/, 'a non-admin saw the table');
  // 12 builds on one device are kept, the table shows the newest 10 per platform
  for (let i = 0; i < 12; i++) rep(phone(3), 'start', 'b' + (100 + i));
  b = web(tO, 'adminOps').builds;
  eq(b.android.length, 10, 'ten builds at most');
  eq(b.android[0].build, 'b111', 'newest first');
  ok(Object.keys(JSON.parse(props.getProperty('r:' + C.aid + ':' + env.devPath_('android:ph3'))).b).length === 12, 'a device keeps 12 builds');
  // 30 days: old counters go with the purge
  const k = 'r:' + C.aid + ':' + env.devPath_('android:ph1'), rec1 = JSON.parse(props.getProperty(k));
  rec1.b['1.9'][2] = now() - 31 * 86400000;
  props.setProperty(k, JSON.stringify(rec1));
  cache.delete('rp:purge'); env.reportsPurge_(true);
  ok(!JSON.parse(props.getProperty(k)).b['1.9'] && JSON.parse(props.getProperty(k)).b['1.10'], 'an old build counter stayed or a new one went');
  ok(!web(tO, 'adminOps').builds.android.some(r => r.build === '1.9'), 'an expired build in the table');
}

// ---- status from the VM
ts = now(); const st = JSON.stringify({ checks: { api: { ok: true } } });
env.API_.opsStatus(null, ts, st, sign('status', String(ts), sha(st)));
eq(web(tO, 'adminOps').ops.status, { checks: { api: { ok: true } } });
ts = now(); refuses(() => env.API_.opsStatus(null, ts, st + ' ', sign('status', String(ts), sha(st))), /auth:/, 'a changed status accepted');

// ---- deleting an account
refuses(() => env.WEB_.deleteAccount(tA, ['delete']), /invalid_argument/, 'wrong phrase');
ok(props.getProperty('a:' + A1.aid), 'the wrong phrase deleted the account');
eq(web(tA, 'deleteAccount', '계정 삭제').deleted, true);
const left = [...data.keys()].filter(k => k.includes(A1.aid) || k === env.googleKey_('alice@example.com') || k.startsWith('d:' + sha(A1.keys[0].key)));
eq(left, [], 'keys of the deleted account remain');
ok(![...data.keys()].some(k => k.startsWith('w:') && JSON.parse(data.get(k)).a === A1.aid), 'a session of the deleted account stayed');
eq(env.device_(A1.keys[0].key), null, 'a device key still works');
refuses(() => env.WEB_.status(tA), /auth:/, 'the web session still works');
ok(props.getProperty('a:' + A2.aid) && props.getProperty('o:' + A2.aid + ':ledger'), 'another account lost data');

// ---- restore: back from the dump, one account's keys only
const bodyText = JSON.stringify(dump.props);   // the whole dump: only the account's own keys may land
ts = now();
refuses(() => env.API_.backupRestore(null, ts, A1.aid, bodyText, 'f'.repeat(64)), /auth:/, 'a forged restore');
props.deleteProperty('o:' + A2.aid + ':wallet');
ts = now();
const rs = env.API_.backupRestore(null, ts, A1.aid, bodyText, sign('restore', String(ts), A1.aid, sha(bodyText)));
ok(rs.restored >= 8 && rs.skipped > 0, 'restore counts ' + JSON.stringify(rs));
ok(!props.getProperty('o:' + A2.aid + ':wallet'), 'a restore of one account wrote another account');
ok(props.getProperty('a:' + A1.aid) && env.device_(A1.keys[0].key), 'the restored account does not work');
eq(env.WEB_.status(tokenOf(A1)).email, 'alice@example.com');
ts = now(); refuses(() => env.API_.backupRestore(null, ts, 'zz', bodyText, sign('restore', String(ts), 'zz', sha(bodyText))), /not an account id/, 'a bad account id');

console.log('ops_test: ' + checks + ' checks passed');
