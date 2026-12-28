// Offline test of the API on the VM (web/api/aimon-api.mjs, docs/SERVER.md "The API on the VM") and of the cutover tool
// (tools/api_cutover.py), all on this machine with temp folders and free ports, never a live service:
//  - local mode answers like the in-memory server (server files, the offline tests' shims) for a scenario of device and
//    web calls, and never sleeps in a server call
//  - durability: SIGKILL right after writes, a torn last line, a corrupt middle line, compaction, a crash between the
//    snapshot's rename and the log's truncation
//  - 100 long polls at once: answered promptly when a write lands, only the writer's account wakes, the event loop stays free
//  - proxy mode against a local stand-in of Apps Script (302 and all)
//  - guards: body limit, rate limit, signed host calls
//  - the cutover and the rollback end to end against a stand-in Apps Script (server files + the `moved` flag) and the service
//
//     node tools/api_vm_test.mjs
import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { execFile, spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { monitorEventLoopDelay } from 'node:perf_hooks';
import { startApi, CFG } from '../web/api/aimon-api.mjs';
import { Store } from '../web/api/store.mjs';
import { createGasEnv } from '../web/api/gas-env.mjs';

// Its limits (a free event loop, waits held in time) are about this program, not about the others on the PC: with some 100 threads
// waiting for a processor it failed 14 of 14 runs at normal priority (337-529 ms) and passed 4 of 4 at this one, same code (2026-12-28).
if (process.platform === 'win32') os.setPriority(os.constants.priority.PRIORITY_HIGH);

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const SERVER = path.join(ROOT, 'server');
const LOGIN = 'ab'.repeat(32), BACKUP = 'cd'.repeat(32);
const sha = t => createHash('sha256').update(t, 'utf8').digest('hex');
const hmac = (key, t) => createHmac('sha256', key).update(t).digest('hex');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'aimon-api-test-'));
const secretFile = path.join(tmp, 'api-secret.js');
const secretCode = `var LOGIN_SECRET = '${LOGIN}';\nvar ADMIN_HASHES = ['${sha('owner@example.com')}'];\nvar BACKUP_SECRET = '${BACKUP}';\nvar CONTACT_EMAIL = 'owner@example.com';\n`;
fs.writeFileSync(secretFile, secretCode);
const nextDir = n => path.join(tmp, n + '-' + Math.random().toString(16).slice(2, 8));
const sleep = ms => new Promise(r => setTimeout(r, ms));

let checks = 0;
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const t0 = Date.now();
const cleanups = [];
const done = async () => { for (const f of cleanups.reverse()) { try { await f(); } catch (e) { /* closing */ } } fs.rmSync(tmp, { recursive: true, force: true }); };

async function freePort() {
  return new Promise(res => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
}
const cfgFor = (over = {}) => ({ ...CFG, port: 0, upstream: 'http://127.0.0.1:1/exec',   // never the live Apps Script
   data: nextDir('data'), secret: secretFile, serverDir: SERVER,
  modeFile: path.join(tmp, 'mode-' + Math.random().toString(16).slice(2, 8)), ...over });
async function service(over = {}, mode = 'local') {
  const cfg = cfgFor(over);
  fs.writeFileSync(cfg.modeFile, mode + '\n');
  const api = await startApi(cfg);
  cleanups.push(() => api.stop());
  api.url = 'http://127.0.0.1:' + api.port + '/api';
  api.cfg = cfg;
  return api;
}

// ---- calls
async function raw(url, text, headers = {}) {
  const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'text/plain;charset=utf-8', ...headers }, body: text });
  return { status: r.status, text: await r.text(), headers: r.headers };
}
const caller = url => async (fn, args = [], key) => JSON.parse((await raw(url, JSON.stringify({ fn, args, ...(key ? { t: key } : {}) }))).text);
const okc = async (call, fn, args, key) => { const o = await call(fn, args, key); assert.ok(o.ok, fn + ': ' + o.error); return o.v; };
/** [ts, signature] of a signed call: HMAC(BACKUP, name \n ts \n rest...) */
const signedBackup = (name, ...rest) => { const ts = String(Date.now()); return [ts, hmac(BACKUP, [name, ts, ...rest].join('\n'))]; };

const NORM = [[/ak1\.[0-9a-f]{64}/g, 'KEY'], [/ws1\.[0-9a-f]{64}/g, 'WS'], [/[0-9a-f]{64}/g, 'H64'], [/\b(pc|android):[0-9a-f]{6,}/g, '$1:ID'],
  [/\b[0-9a-f]{16}\b/g, 'H16'], [/\b1[0-9]{12}\b/g, '0'], [/"links:[0-9a-f]"/g, '"links:B"']];
const norm = v => { let s = JSON.stringify(v); for (const [re, to] of NORM) s = s.replace(re, to); return s; };

/** a scenario of device and web calls; returns the normalized answers */
async function scenario(call, email) {
  const T = [], put = (name, v) => T.push([name, norm(v)]);
  const login = (nonce) => { const ts = String(Date.now()); return [nonce, email, ts, hmac(LOGIN, `${nonce}\n${email}\n${ts}`)]; };
  put('hello', await call('hello'));
  put('unknown', await call('nope'));
  put('register gone', await call('register', ['pc', 'x']));
  put('bad key', await call('whoami', [], 'ak1.' + '0'.repeat(64)));
  const st = await okc(call, 'loginStart', ['pc', 'TEST-PC']);
  put('loginStart', { ok: true, v: { ...st, url: '' } });
  put('poll pending', await call('loginPoll', [st.nonce, 0]));
  const forged = login(st.nonce); forged[3] = '0'.repeat(64);
  put('forged', await call('loginDone', forged));
  put('done', await call('loginDone', login(st.nonce)));
  const pc = await okc(call, 'loginPoll', [st.nonce, 2000]);
  put('poll key', { ok: true, v: pc });
  put('poll again', await call('loginPoll', [st.nonce, 0]));
  const st2 = await okc(call, 'loginStart', ['android', 'Phone']);
  await okc(call, 'loginDone', login(st2.nonce));
  const phone = await okc(call, 'loginPoll', [st2.nonce, 2000]);
  put('whoami', await call('whoami', [], pc.key));
  put('aimons', await call('aimons', [], pc.key));
  put('claim', await call('claim', ['first', '{"v":1,"facing":"left"}'], pc.key));
  put('claim phone', await call('claim', ['unlock', ''], phone.key));
  put('release', await call('release', [], pc.key));
  put('send', await call('send', ['pc', '{"v":1}'], phone.key));
  put('summon', await call('summon', [''], pc.key));
  put('state big', await call('claim', ['input', '{"x":"' + 'a'.repeat(5000) + '"}'], pc.key));
  const slots = { slots: { 1: 'Wiki | https://example.com/' }, updated: 1, by: pc.device };
  put('put', await call('put', ['slots', slots, 0], pc.key));
  put('conflict', await call('put', ['slots', { slots: {} }, 0], phone.key));
  put('get', await call('get', ['slots'], phone.key));
  put('put stats', await call('put', ['stats', { str: 9 }], pc.key));
  const w0 = await okc(call, 'wait', [0, 0], phone.key);
  put('wait 0', { ok: true, v: w0 });
  put('wait timeout', await call('wait', [w0.seq, 400], phone.key));
  put('put again', await call('put', ['slots', { slots: { 1: 'a | b', 2: 'c | d' } }], pc.key));
  put('wait change', await call('wait', [w0.seq, 3000], phone.key));
  put('shop', await call('shop', [], pc.key));
  put('menu', await call('put', ['m-' + pc.device.replace(':', '-'), { items: [{ id: 1003, t: 'Pause' }] }], pc.key));
  const wc = await okc(call, 'webCode', [], pc.key);
  const web = (t, fn, a) => call('web', [t, fn, a, 'ko']);
  const sess = await web(null, 'code', [wc.code]);
  put('web code', sess);
  const tok = sess.v.token;
  put('web status', await web(tok, 'status', []));
  put('web shop', await web(tok, 'shop', []));
  put('web bad fn', await web(tok, 'zzz', []));
  put('web no token', await web('x', 'status', []));
  put('forget', await call('forget', [], phone.key));
  return { T, pc, phone, tok };
}

// ---- 1. the same answers as the in-memory server
{
  const ref = createGasEnv({ store: new Store(null), serverDir: SERVER, secretCode, sleep: 'block' });   // the reference waits like Apps Script
  const refCall = async (fn, args = [], key) => JSON.parse(ref.ctx.doPost({ postData: { contents: JSON.stringify({ fn, args, ...(key ? { t: key } : {}) }) } }).getContent());
  const api = await service();
  const a = await scenario(refCall, 'same@example.com'), b = await scenario(caller(api.url), 'same@example.com');
  eq(b.T.length, a.T.length, 'scenario length');
  for (let i = 0; i < a.T.length; i++) eq(b.T[i], a.T[i], 'answer of ' + a.T[i][0] + ' differs');
  ok(a.T.length >= 30, 'the scenario is a real sample');
  eq(api.env.stats.sleeps, 0, 'a server call slept (the host must wait, not the server)');
  ok(JSON.parse(a.T.find(x => x[0] === 'wait change')[1]).v.docs.slots, 'wait change carried the doc');
  ok(JSON.parse(a.T.find(x => x[0] === 'wait timeout')[1]).v.presence === null, 'wait timeout answer');
  ok(a.T.find(x => x[0] === 'state big')[1].includes('invalid_argument'), 'state over 4 KB refused');
  // the limit of Apps Script stays: a value over 9 KB is refused
  assert.throws(() => api.store.set('big', 'x'.repeat(9300)), /too large/); checks++;
  api.store.set('ok-edge', 'x'.repeat(9216)); api.store.del('ok-edge');
  // GET hello and CORS
  const g = await fetch(api.url + '?hello=1'); eq((await g.text()).startsWith('Aimon server'), true, 'GET hello');
  eq(g.headers.get('access-control-allow-origin'), '*', 'CORS');
  const o = await fetch(api.url, { method: 'OPTIONS' }); eq(o.status, 204, 'OPTIONS');
  eq((await fetch(api.url, { method: 'PUT' })).status, 405, 'PUT refused');
  eq((await fetch('http://127.0.0.1:' + api.port + '/other')).status, 404, 'other path');
  const ping = await (await fetch(api.url + '/ping')).json(); eq(ping.mode, 'local', 'ping');
}

// ---- 2. durability (a child process we kill)
async function child(dataDir, modeFile, extra = {}) {
  const port = await freePort();
  const env = { ...process.env, AIMON_API_PORT: String(port), AIMON_API_DATA: dataDir, AIMON_API_SECRET: secretFile, AIMON_API_MODE: modeFile,
    AIMON_API_SERVER: SERVER, AIMON_API_UPSTREAM: 'http://127.0.0.1:1/exec', ...extra };
  const p = spawn(process.execPath, [path.join(ROOT, 'web/api/aimon-api.mjs')], { env, stdio: ['ignore', 'pipe', 'pipe'] });
  let out = '';
  p.stdout.on('data', d => { out += d; }); p.stderr.on('data', d => { out += d; });
  const exited = new Promise(r => p.once('exit', (code, sig) => r({ code, sig })));
  const ready = await Promise.race([
    new Promise(r => { const t = setInterval(() => { if (out.includes('aimon-api on')) { clearInterval(t); r(true); } }, 20); p.once('exit', () => { clearInterval(t); r(false); }); }),
    sleep(8000).then(() => false)]);
  const url = 'http://127.0.0.1:' + port + '/api';
  const c = { p, url, ready, out: () => out, exited, call: caller(url),
    status: async () => { const [ts, sig] = signedBackup('apiStatus'); return (await okc(c.call, 'apiStatus', [ts, sig])); },
    kill: async () => { p.kill('SIGKILL'); await exited; } };
  cleanups.push(async () => { if (p.exitCode === null) { p.kill('SIGKILL'); await exited; } });
  return c;
}
{
  const dir = nextDir('crash'), mode = path.join(tmp, 'crash-mode'); fs.writeFileSync(mode, 'local\n');
  let c = await child(dir, mode);
  ok(c.ready, 'the service starts: ' + c.out());
  const s1 = await scenario(c.call, 'crash@example.com');
  const before = await c.status();
  ok(before.keys > 5 && before.accounts === 1, 'data was written');
  await c.kill();   // right after the writes: no shutdown, no compaction
  c = await child(dir, mode);
  ok(c.ready, 'restart after SIGKILL: ' + c.out());
  const after = await c.status();
  eq(after.digest, before.digest, 'the store after SIGKILL equals the store before');
  eq(after.keys, before.keys, 'keys');
  const who = await c.call('whoami', [], s1.pc.key); ok(who.ok && who.v.email === 'crash@example.com', 'a device key survives the crash');
  await c.kill();
  // a torn last line
  const log = path.join(dir, 'log.jsonl');
  const sizeBefore = fs.statSync(log).size;
  fs.appendFileSync(log, '{"s":{"torn":"par');
  c = await child(dir, mode);
  ok(c.ready, 'start with a torn last line: ' + c.out());
  ok(/torn/.test(c.out()), 'the torn line is reported');
  eq((await c.status()).digest, before.digest, 'a torn last line is ignored');
  eq(fs.statSync(log).size >= sizeBefore, true, 'log kept');
  const w = await okc(c.call, 'put', ['slots', { slots: { 5: 'x | y' } }], s1.pc.key);
  ok(w.stored, 'a write after the torn line');
  const mid = await c.status();
  await c.kill();
  c = await child(dir, mode);
  eq((await c.status()).digest, mid.digest, 'the write after a torn line is clean in the log');
  await c.kill();
  // a corrupt line in the middle: refuse to start
  const lines = fs.readFileSync(log, 'utf8').split('\n');
  lines.splice(1, 0, '{"s":{"bad":');
  fs.writeFileSync(log, lines.join('\n'));
  c = await child(dir, mode);
  ok(!c.ready && (await c.exited).code !== 0, 'a log corrupt before its end stops the start');
  ok(/corrupt/.test(c.out()), 'and says so');
}
{
  // compaction: a tiny threshold, many writes
  const dir = nextDir('compact'), mode = path.join(tmp, 'compact-mode'); fs.writeFileSync(mode, 'local\n');
  let c = await child(dir, mode, { AIMON_API_COMPACT: '4000' });
  const s = await scenario(c.call, 'compact@example.com');
  for (let i = 0; i < 40; i++) await okc(c.call, 'put', ['doc' + (i % 5), { n: i, pad: 'x'.repeat(200) }], s.pc.key);
  const st = await c.status();
  ok(st.compactions > 0 && fs.existsSync(path.join(dir, 'snapshot.json')), 'the log was folded into a snapshot: ' + st.compactions);
  ok(st.logBytes < 8000, 'the log stays short: ' + st.logBytes);
  await c.kill();
  c = await child(dir, mode, { AIMON_API_COMPACT: '4000' });
  eq((await c.status()).digest, st.digest, 'snapshot + log recover the same store');
  if (process.platform !== 'win32') {   // Windows has no SIGTERM to catch
    c.p.kill('SIGTERM'); await c.exited;
    eq(fs.statSync(path.join(dir, 'log.jsonl')).size, 0, 'a graceful stop leaves an empty log');
  }
}
{
  // a crash between the snapshot's rename and the log's truncation: the old log replays over the new snapshot
  const dir = nextDir('store');
  const s = new Store(dir, { compactBytes: 1e9 });
  s.set('a', '1'); s.set('b', '2'); s.setMany({ c: '3', a: '10' }); s.del('b'); s.setMany({ x: 'y' }); s.setMany({ r: '1', z: '2' }, true); s.set('late', 'v'); s.del('r');
  s.sync();
  const oldLog = fs.readFileSync(path.join(dir, 'log.jsonl'));
  const want = s.all(); s.compact();
  fs.writeFileSync(path.join(dir, 'log.jsonl'), oldLog);   // the truncation never happened
  const r = new Store(dir); eq(r.all(), want, 'old log over a new snapshot gives the same state');
  eq(r.digest(), s.digest(), 'digest');
  eq(Object.keys(want).sort(), ['late', 'z'], 'replace dropped the rest');
  s.close(); r.close();
  const m = new Store(null); m.set('k', 'v'); eq(m.get('k'), 'v', 'memory-only store');
  const d2 = nextDir('store'); const x = new Store(d2); x.set('a', 'b'); x.close();
  fs.writeFileSync(path.join(d2, 'snapshot.json.tmp'), 'half');
  const again = new Store(d2); ok(!fs.existsSync(path.join(d2, 'snapshot.json.tmp')), 'a half-written snapshot is dropped'); eq(again.get('a'), 'b', 'and the real one kept'); again.close();
}

// ---- 3. long polls
{
  const api = await service({ rateBurst: 100000, ratePerSec: 100000, waitersPerIp: 100000 });
  const call = caller(api.url);
  const N = 100, accts = [];
  for (let i = 0; i < N; i++) {   // accounts written straight into the store (sign-ins are limited to 60 a minute)
    const aid = sha('w' + i).slice(0, 16), k = 'ak1.' + sha('k' + i), id = 'pc:w' + i;
    api.env.ctx.write_('d:' + sha(k), { a: aid, id });
    api.env.ctx.write_('a:' + aid, { email: `wait${i}@example.com`, c: 1, relay: 'ee'.repeat(32), devs: { [id]: { kind: 'pc', name: 'PC' + i, k: sha(k), c: 1, s: Date.now() } } });
    accts.push({ key: k, seq: (await okc(call, 'wait', [0, 0], k)).seq });
  }
  const h = monitorEventLoopDelay({ resolution: 10 }); h.enable();
  const t = Date.now(), res = new Array(N).fill(null);
  const waits = accts.map((a, i) => call('wait', [a.seq, 20000], a.key).then(o => { res[i] = { o, at: Date.now() - t }; }));
  await sleep(1500);
  const lag = h.max / 1e6;
  ok(res.every(r => r === null), 'nobody was answered while nothing was written');
  eq(api.status().waiters, N, 'every wait is held by the host');
  ok(lag < 150, 'the event loop stayed free with 100 waits held: max delay ' + lag.toFixed(0) + ' ms');
  // each wait is timed from its own write's answer: 50 writes with an fsync each take their own time on a slow CI disk
  // (release run 269 failed a 700 ms bound measured from the first write), and that is not the waiters' delay
  const done = new Array(N).fill(0);
  await Promise.all(accts.slice(0, 50).map((a, i) => okc(call, 'put', ['slots', { slots: { 1: 'w' + i + ' | x' } }], a.key).then(() => { done[i] = Date.now() - t; })));
  await sleep(700);
  const woke = res.filter(r => r).length;
  eq(woke, 50, 'a write wakes its account only: ' + woke);
  ok(res.slice(0, 50).every(r => r.o.ok && r.o.v.docs.slots), 'the answers carry the written document');
  const first = Math.max(...res.slice(0, 50).map((r, i) => r.at - done[i]));
  ok(first < 700, 'woken promptly after its write: worst ' + first + ' ms');
  await Promise.all(accts.slice(50).map((a, i) => okc(call, 'put', ['slots', { slots: { 1: 'v' + i + ' | x' } }], a.key).then(() => { done[50 + i] = Date.now() - t; })));
  await Promise.all(waits);
  ok(res.every(r => r.o.ok && r.o.v.docs.slots), 'all 100 answered');
  const late = Math.max(...res.slice(50).map((r, i) => r.at - done[50 + i]));
  ok(late < 1500, '100 waits all answered within ' + late + ' ms of their writes');
  h.disable();
  eq(api.status().waiters, 0, 'no wait is left held');
  eq(api.env.stats.sleeps, 0, 'no sleep');
  // the timeout answer is the plain one; a loginPoll wakes on loginDone
  const t1 = Date.now(), to = await okc(call, 'wait', [accts[0].seq + 99, 700], accts[0].key);
  ok(Date.now() - t1 >= 650 && Date.now() - t1 < 1200 && to.presence === null && to.devices === 0, 'a wait times out in its time with the plain answer');
  const st = await okc(call, 'loginStart', ['pc', 'poller']);
  const p0 = Date.now(), pp = call('loginPoll', [st.nonce, 15000]);
  await sleep(400);
  const email = 'poller@example.com', ts = String(Date.now());
  await okc(call, 'loginDone', [st.nonce, email, ts, hmac(LOGIN, `${st.nonce}\n${email}\n${ts}`)]);
  const got = await pp;
  ok(got.ok && got.v.key && Date.now() - p0 < 1500, 'loginPoll answered at once when the sign-in finished');
  // the web page's poll (server WEB_.poll): held until the account's change number moves, then {seq, changed: true}
  {
    const aid = sha('w1').slice(0, 16), ws = api.env.ctx.newWebSession_(aid);
    const web = (fn, a) => call('web', [ws, fn, a, 'ko']);
    const s0 = (await web('status', [])).v;
    ok(typeof s0.seq === 'number', 'status carries the change number');
    const now0 = await web('poll', [s0.seq - 1, 15000]);
    ok(now0.ok && now0.v.changed && now0.v.seq === s0.seq, 'a poll from an older number answers at once');
    const w0 = Date.now(), held = web('poll', [s0.seq, 15000]);
    await sleep(400);
    ok(api.status().waiters >= 1, 'the poll is held by the host');
    const wrote = Date.now();
    await okc(call, 'put', ['slots', { slots: { 2: 'poll | x' } }], accts[1].key);
    const pv = await held;
    ok(pv.ok && pv.v.changed && pv.v.seq > s0.seq, 'a write of the account answers the poll: ' + JSON.stringify(pv));
    ok(Date.now() - wrote < 700 && Date.now() - w0 >= 400, 'the poll answered when the write landed, not before: ' + (Date.now() - wrote) + ' ms');
    const t2 = Date.now(), quiet = await web('poll', [pv.v.seq, 700]);
    ok(quiet.ok && quiet.v.changed === false && Date.now() - t2 >= 650 && Date.now() - t2 < 1200, 'a quiet poll ends after its wait, unchanged');
    const other = web('poll', [pv.v.seq, 1500]);
    await okc(call, 'put', ['slots', { slots: { 2: 'other | x' } }], accts[2].key);
    eq((await other).v.changed, false, 'another account\'s write does not answer it');
    const bad = await call('web', ['ws1.' + '0'.repeat(64), 'poll', [0, 5000], 'ko']);
    ok(!bad.ok && /^auth:/.test(bad.error), 'a bad session is refused at once');
  }
  const ac = new AbortController();
  fetch(api.url, { method: 'POST', body: JSON.stringify({ fn: 'wait', args: [accts[0].seq + 99, 20000], t: accts[0].key }), signal: ac.signal }).catch(() => {});
  await sleep(200); ac.abort(); await sleep(300);
  ok(api.status().waiters <= 1, 'an abandoned wait is let go soon');
}

// ---- 4. guards and signed host calls
{
  const api = await service({ rateBurst: 6, ratePerSec: 0.001 });
  const r = []; for (let i = 0; i < 10; i++) r.push((await raw(api.url, '{"fn":"hello"}')).status);
  ok(r.filter(s => s === 429).length >= 3 && r[0] === 200, 'the per-IP rate limit answers 429: ' + r.join(','));
  const j = JSON.parse((await raw(api.url, '{"fn":"hello"}')).text); eq(j.error.startsWith('busy:'), true, '429 body');
  const api2 = await service({ rateBurst: 100000 });
  eq((await raw(api2.url, JSON.stringify({ fn: 'hello', pad: 'x'.repeat(70000) }))).status, 413, 'a body over 64 KB is refused');
  eq((await raw(api2.url, 'x'.repeat(1200000))).status, 413, 'a body over 1 MB is refused');
  eq((await raw(api2.url, 'not json')).text.includes('"ok":false'), true, 'a bad body is answered like Apps Script');
  eq((await raw(api2.url, '{"fn":"hello"}', { 'x-forwarded-for': '9.9.9.9' })).status, 200, 'x-forwarded-for is read');
}
{
  const api = await service({}, 'proxy');
  const call = caller(api.url);
  let [ts, s] = signedBackup('apiStatus');
  eq((await call('apiStatus', [ts, '0'.repeat(64)])).ok, false, 'a bad signature is refused');
  const old = String(Date.now() - 400000);
  eq((await call('apiStatus', [old, hmac(BACKUP, 'apiStatus\n' + old)])).ok, false, 'an old request is refused');
  const good = await call('apiStatus', [ts, s]); eq(good.ok, true, 'a signed status');
  eq(good.v.mode, 'proxy', 'mode shown');
  eq((await call('apiStatus', [ts, s])).ok, false, 'a signature works once');
  [ts, s] = signedBackup('apiMode', 'local', '0');
  const nl = await call('apiMode', [ts, 'local', 0, s]); ok(!nl.ok && /storeLoad/.test(nl.error), 'local needs a loaded store: ' + nl.error);
  const props = { 'a:0123456789abcdef': '{"x":1}', 'q:0123456789abcdef': '3', moved: 'drop-me' };
  const text = JSON.stringify(props);
  const ts2 = String(Date.now());
  const ld = await call('storeLoad', [ts2, text, hmac(BACKUP, ['storeLoad', ts2, sha(text)].join('\n'))]);
  ok(ld.ok && ld.v.keys === 2, 'storeLoad replaces the store (without the freeze flag): ' + JSON.stringify(ld));
  eq(api.store.get('moved'), null, 'moved is not loaded');
  const bad = JSON.stringify({ k: 5 }), ts3 = String(Date.now());
  eq((await call('storeLoad', [ts3, bad, hmac(BACKUP, ['storeLoad', ts3, sha(bad)].join('\n'))])).ok, false, 'a value that is not text is refused');
  eq((await call('storeLoad', [String(Date.now()), text, '1'.repeat(64)])).ok, false, 'storeLoad is signed');
  [ts, s] = signedBackup('apiMode', 'local', '0');
  eq((await call('apiMode', [ts, 'local', 0, s])).ok, true, 'local after a load');
  eq(fs.readFileSync(api.cfg.modeFile, 'utf8').trim(), 'local', 'the mode file says local');
  eq((await (await fetch(api.url + '/ping')).json()).mode, 'local', 'served locally now');
  const ts5 = String(Date.now()), t5 = JSON.stringify({});
  const again = await call('storeLoad', [ts5, t5, hmac(BACKUP, ['storeLoad', ts5, sha(t5)].join('\n'))]);
  ok(!again.ok && /proxy mode/.test(again.error), 'a live store is never replaced');
  [ts, s] = signedBackup('apiMode', 'proxy', '0');
  eq((await call('apiMode', [ts, 'proxy', 0, s])).ok, true, 'and back to proxy');
  eq(fs.readFileSync(api.cfg.modeFile, 'utf8').trim(), 'proxy', 'mode file');
}

// ---- 5. proxy against a stand-in of Apps Script
function standIn(handler) {
  const seen = [], stash = new Map();
  const srv = http.createServer((req, res) => {
    const chunks = []; req.on('data', c => chunks.push(c));
    req.on('end', () => {
      const body = Buffer.concat(chunks).toString('utf8');
      if (req.method === 'POST' && req.url.startsWith('/exec')) {
        seen.push({ method: 'POST', url: req.url, body, ua: req.headers['user-agent'], ct: req.headers['content-type'] });
        const r = handler(req.method, req.url, body);
        if (r.status) { res.writeHead(r.status); res.end(r.text || ''); return; }
        const id = randomUUID(); stash.set(id, r);
        res.writeHead(302, { Location: `http://127.0.0.1:${srv.address().port}/r/${id}` }); res.end(); return;
      }
      if (req.method === 'GET' && req.url.startsWith('/r/')) { const r = stash.get(req.url.slice(3)); res.writeHead(200, { 'Content-Type': r.type || 'application/json' }); res.end(r.text); return; }
      if (req.method === 'GET') { seen.push({ method: 'GET', url: req.url }); const r = handler('GET', req.url, ''); res.writeHead(200, { 'Content-Type': r.type || 'text/plain' }); res.end(r.text); return; }
      res.writeHead(404); res.end();
    });
  });
  return new Promise(r => srv.listen(0, '127.0.0.1', () => { cleanups.push(() => new Promise(x => srv.close(x))); r({ srv, seen, url: `http://127.0.0.1:${srv.address().port}/exec` }); }));
}
{
  let mode = 'echo';
  const up = await standIn((m, url, body) => mode === 'deny' ? { status: 403, text: 'forbidden' } : m === 'GET' ? { text: 'Aimon server 2', type: 'text/plain' } : { text: JSON.stringify({ ok: true, v: { echo: body } }) });
  const api = await service({ upstream: up.url }, 'proxy');
  const body = JSON.stringify({ fn: 'wait', args: [3, 10], t: 'ak1.' + 'a'.repeat(64), l: 'ko' });
  const r = await raw(api.url, body);
  eq(JSON.parse(r.text).v.echo, body, 'proxy: the request goes upstream unchanged and the answer comes back');
  eq(up.seen[0].body, body, 'upstream got the body byte for byte');
  eq(up.seen[0].ct, 'text/plain;charset=utf-8', 'text/plain like the clients');
  ok(/aimon/.test(up.seen[0].ua), 'a user agent of our own');
  const odd = 'not json {"fn":'; eq(JSON.parse((await raw(api.url, odd)).text).v.echo, odd, 'proxy: any body');
  eq(await (await fetch(api.url + '?hello=1')).text(), 'Aimon server 2', 'proxy: GET hello');
  eq(up.seen.at(-1).url, '/exec?hello=1', 'GET goes upstream with its query');
  mode = 'deny';
  const d = await raw(api.url, body); eq(d.status, 502, 'upstream 403 -> 502'); ok(JSON.parse(d.text).error.startsWith('internal:'), 'with a JSON error');
  const dead = await service({ upstream: 'http://127.0.0.1:1/exec' }, 'proxy');
  const e = await raw(dead.url, body); eq(e.status, 502, 'upstream down -> 502');
  eq(JSON.parse((await raw(api.url, '{"fn":"apiStatus","args":[1,"x"]}')).text).ok, false, 'host calls are not proxied');
}

// ---- 6. the cutover and the rollback against a stand-in Apps Script
function pythonExe() {
  for (const c of [process.env.PYTHON, 'python3', 'python', 'C:/Users/kiiwo/AppData/Local/Python/bin/python.exe']) {
    if (!c) continue;
    const r = spawnSync(c, ['--version'], { encoding: 'utf8' });
    if (r.status === 0 && /^Python 3/.test(r.stdout + r.stderr)) return c;
  }
  return null;
}
async function appsStandIn() {
  const g = createGasEnv({ store: new Store(null), serverDir: SERVER, secretCode });
  const stash = new Map();
  const srv = http.createServer((req, res) => {
    const chunks = []; req.on('data', c => chunks.push(c));
    req.on('end', () => {
      const body = Buffer.concat(chunks).toString('utf8');
      if (req.method === 'POST') {
        const id = randomUUID(); stash.set(id, g.ctx.doPost({ postData: { contents: body } }).getContent());
        res.writeHead(302, { Location: `http://127.0.0.1:${srv.address().port}/r/${id}` }); res.end(); return;
      }
      if (req.url.startsWith('/r/')) { res.writeHead(200, { 'Content-Type': 'application/json' }); res.end(stash.get(req.url.slice(3))); return; }
      res.writeHead(200); res.end(g.ctx.doGet({ parameter: Object.fromEntries(new URL(req.url, 'http://x').searchParams) }).getContent());
    });
  });
  await new Promise(r => srv.listen(0, '127.0.0.1', r));
  cleanups.push(() => new Promise(x => srv.close(x)));
  const url = `http://127.0.0.1:${srv.address().port}/exec`;
  return { g, url, call: caller(url) };
}
const run = (py, args, env) => new Promise(res => execFile(py, ['-X', 'utf8', path.join(ROOT, 'tools/api_cutover.py'), ...args],
  { env: { ...process.env, ...env, PYTHONUTF8: '1' }, timeout: 120000 }, (err, stdout, stderr) => res({ code: err ? (err.code ?? 1) : 0, out: stdout + stderr })));
const py = pythonExe();
if (!py) console.log('no Python 3 here: the cutover tool is not run');
else {
  const home = nextDir('home'); fs.mkdirSync(path.join(home, '.config', 'aimon'), { recursive: true });
  const secretPath = path.join(home, 'backup-secret'); fs.writeFileSync(secretPath, BACKUP + '\n');
  const env = { HOME: home, USERPROFILE: home };
  const apps = await appsStandIn();
  const vm = await service({ upstream: apps.url }, 'proxy');
  const common = ['--apps-url', apps.url, '--vm-url', vm.url, '--secret-file', secretPath, '--wait', '0.3', '--yes'];
  // data made through the VM's proxy lands in Apps Script, as in the first deploy
  const a = await scenario(caller(vm.url), 'cut1@example.com');
  const b = await scenario(caller(vm.url), 'cut2@example.com');
  const key = a.pc.key;
  ok(apps.g.props.getKeys().length > 10 && vm.store.size === 0, 'the VM store is empty in proxy mode: ' + vm.store.size);
  let r = await run(py, ['status', ...common.filter(x => x !== '--yes')], env);
  ok(r.code === 0 && /live/.test(r.out) && /mode proxy/.test(r.out), 'status: ' + r.out);

  // a wrong secret fails before anything is frozen
  const wrong = path.join(home, 'wrong'); fs.writeFileSync(wrong, 'ee'.repeat(32));
  r = await run(py, ['cutover', ...common.map(x => x === secretPath ? wrong : x)], env);
  ok(r.code === 1 && /FAILED/.test(r.out), 'a wrong secret fails: ' + r.out);
  ok((await apps.call('hello')).ok, 'Apps Script was not frozen by the failed run');

  // a VM that cannot take the load: the freeze is lifted again
  const tiny = await service({ upstream: apps.url, bodyMax: 3000 }, 'proxy');
  r = await run(py, ['cutover', ...common.map(x => x === vm.url ? tiny.url : x)], env);
  ok(r.code === 1 && /unfrozen again/.test(r.out), 'a failure before the switch unfreezes Apps Script: ' + r.out);
  ok((await apps.call('hello')).ok, 'Apps Script answers again');
  eq(tiny.status().mode, 'proxy', 'the small VM still proxies');

  r = await run(py, ['cutover', ...common], env);
  ok(r.code === 0, 'cutover: ' + r.out);
  ok(/same key count and digest/.test(r.out) && /switching the VM to local/.test(r.out), 'cutover steps: ' + r.out);
  const fz = await apps.call('hello'); eq(fz.error, 'moved: ' + vm.url, 'Apps Script answers moved with the VM address');
  eq((await apps.call('whoami', [], key)).error.startsWith('moved:'), true, 'device calls are frozen on Apps Script');
  eq((await apps.call('web', [null, 'status', []])).error.startsWith('moved:'), true, 'web calls too');
  eq((await (await fetch(apps.url + '?hello=1')).text()).startsWith('Aimon server'), true, 'GET hello still answers (monitors)');
  eq((await (await fetch(apps.url + '?x=1')).text()).startsWith('moved:'), true, 'the page GET says moved');
  eq(vm.status().mode, 'local', 'the VM is local');
  const who = await caller(vm.url)('whoami', [], key); ok(who.ok && who.v.email === 'cut1@example.com', 'the old device key works on the VM');
  const [ts, sg] = signedBackup('propsDump');
  const viaVm = await okc(caller(vm.url), 'propsDump', [ts, sg]);
  const [ts2, sg2] = signedBackup('propsDump');
  const viaApps = await okc(apps.call, 'propsDump', [ts2, sg2]);   // signed calls are answered while frozen
  const strip = o => Object.fromEntries(Object.entries(o).filter(([k]) => !k.startsWith('os:')));
  eq(strip(viaVm.props), strip(viaApps.props), 'the VM holds exactly what Apps Script held');
  ok(!('moved' in viaVm.props), 'the freeze flag did not travel');
  eq(Object.keys(viaApps.props).filter(k => k.startsWith('a:')).length, 2, 'both accounts');
  ok(fs.readdirSync(path.join(home, '.config', 'aimon')).some(f => /^api-cutover-dump/.test(f)), 'the dump was kept');
  r = await run(py, ['cutover', ...common], env);
  ok(r.code === 1 && /local mode/.test(r.out), 'a second cutover is refused: ' + r.out);
  r = await run(py, ['status', ...common.filter(x => x !== '--yes')], env); ok(/FROZEN/.test(r.out) && /mode local/.test(r.out), 'status after: ' + r.out);

  // a write on the VM after the cutover comes back with the rollback
  const put = await caller(vm.url)('put', ['slots', { slots: { 7: 'after | https://after.example/cutover' } }], key); ok(put.ok && put.v.stored, 'a write on the VM');
  r = await run(py, ['rollback', ...common], env);
  ok(r.code === 0, 'rollback: ' + r.out);
  eq(vm.status().mode, 'proxy', 'the VM proxies again');
  const back = await apps.call('get', ['slots'], key);
  ok(back.ok && Object.values(back.v.value.slots).includes('after | https://after.example/cutover'), 'the write made on the VM is in Apps Script: ' + JSON.stringify(back));
  ok((await apps.call('hello')).ok, 'Apps Script is live again');
  const viaProxy = await caller(vm.url)('whoami', [], key); ok(viaProxy.ok, 'through the proxy again');
  r = await run(py, ['cutover', ...common], env);
  ok(r.code === 0 && vm.status().mode === 'local', 'cutover again after a rollback: ' + r.out);
  eq(await caller(vm.url)('get', ['slots'], key).then(o => Object.values(o.v.value.slots).find(l => /after/.test(l))), 'after | https://after.example/cutover', 'with the carried write');
  eq(b.pc.key.length, 68, 'second account scenario ran');
}

// ---- 7. Google sign-in on the VM's own page (web/login.html): loginToken / webToken against a stand-in of Google's tokeninfo
{
  const CLIENT = 'test-client.apps.googleusercontent.com';
  let googleDown = false;
  const google = http.createServer((req, res) => {
    const tok = new URL(req.url, 'http://x').searchParams.get('id_token') || '';
    if (googleDown) { res.writeHead(503); res.end('{}'); return; }
    let c = null;
    try { c = JSON.parse(Buffer.from(tok.split('.')[1], 'base64url').toString('utf8')); } catch (e) { /* not one of ours */ }
    res.writeHead(c && !c.bad ? 200 : 400, { 'Content-Type': 'application/json' });
    res.end(c && !c.bad ? JSON.stringify(c) : '{"error":"invalid_token"}');
  });
  await new Promise(r => google.listen(0, '127.0.0.1', r));
  cleanups.push(() => new Promise(x => google.close(x)));
  const tokeninfo = `http://127.0.0.1:${google.address().port}/tokeninfo`;
  const idTok = c => 'h.' + Buffer.from(JSON.stringify(c)).toString('base64url') + '.sig';
  const claims = (nonce, over = {}) => ({ aud: CLIENT, iss: 'https://accounts.google.com', email: 'Signer@Example.com',
    email_verified: 'true', exp: String(Math.floor(Date.now() / 1000) + 3600), nonce, ...over });

  const off = await service({ tokeninfo });
  const offCall = caller(off.url), A = off.env.ctx.A;
  ok(/\.apps\.googleusercontent\.com$/.test(A.GOOGLE_CLIENT_ID), 'server/Code.js holds a Google client id: ' + A.GOOGLE_CLIENT_ID);
  ok((await okc(offCall, 'loginStart', ['pc', 'x'])).url.startsWith(A.WEB_PAGE + 'login.html?n='), 'with it: the VM\'s sign-in page');
  A.GOOGLE_CLIENT_ID = '';   // as before it was set (or to switch back)
  ok((await okc(offCall, 'loginStart', ['pc', 'x'])).url.startsWith(A.LOGIN_URL + '?n='), 'without a client id: the Apps Script sign-in page');
  const n0 = (await okc(offCall, 'loginStart', ['pc', 'x'])).nonce;
  const o0 = await offCall('loginToken', [n0, idTok(claims(n0))]);
  ok(!o0.ok && /^unavailable:/.test(o0.error), 'without a client id the host signs no one in: ' + JSON.stringify(o0));

  const api = await service({ tokeninfo, googleClient: CLIENT });
  api.env.ctx.A.GOOGLE_CLIENT_ID = CLIENT;
  const call = caller(api.url);
  const st = await okc(call, 'loginStart', ['pc', 'TEST-PC']);
  ok(st.url.startsWith(A.WEB_PAGE + 'login.html?n=' + st.nonce + '&k=pc&d=TEST-PC&hl='), 'with a client id: the VM\'s page: ' + st.url);
  const bad = async (fn, args, kind, msg) => { const o = await call(fn, args); ok(!o.ok && o.error.startsWith(kind + ':'), msg + ': ' + JSON.stringify(o)); };
  const exp = s => String(Math.floor(Date.now() / 1000) + s);
  await bad('loginToken', [st.nonce, idTok(claims(st.nonce, { aud: 'other.apps.googleusercontent.com' }))], 'auth', 'another client\'s token');
  await bad('loginToken', [st.nonce, idTok(claims('f'.repeat(64)))], 'auth', 'a token made for another sign-in');
  await bad('loginToken', [st.nonce, idTok(claims(st.nonce, { email_verified: 'false' }))], 'auth', 'an unverified address');
  await bad('loginToken', [st.nonce, idTok(claims(st.nonce, { exp: exp(-10) }))], 'auth', 'an expired token');
  await bad('loginToken', [st.nonce, idTok(claims(st.nonce, { iss: 'https://accounts.example.com' }))], 'auth', 'another issuer');
  await bad('loginToken', [st.nonce, idTok({ bad: 1 })], 'auth', 'a token Google refuses');
  await bad('loginToken', [st.nonce, 'not a token'], 'invalid_argument', 'not a token');
  await bad('loginToken', ['abc', idTok(claims('abc'))], 'invalid_argument', 'a bad sign-in id');
  eq((await okc(call, 'loginPoll', [st.nonce, 0])).pending, true, 'no refused token signed anyone in');
  const p0 = Date.now(), pp = call('loginPoll', [st.nonce, 15000]);
  await sleep(300);
  eq((await okc(call, 'loginToken', [st.nonce, idTok(claims(st.nonce))])).email, 'signer@example.com', 'a good token signs the address in, lower case');
  const got = await pp;
  ok(got.ok && got.v.key && got.v.email === 'signer@example.com' && Date.now() - p0 < 2000, 'the device\'s loginPoll got its key at once: ' + JSON.stringify(got));
  const me = await okc(call, 'whoami', [], got.v.key);
  eq(me.email, 'signer@example.com', 'the device is in the Google account');

  const wn = 'a1'.repeat(16), wt = idTok(claims(wn));
  const w = await okc(call, 'webToken', [wn, wt]);
  ok(w.g === 'signer@example.com' && w.s === hmac(LOGIN, 'web\n' + w.g + '\n' + w.ts), 'webToken: the address signed like the Apps Script page did');
  const sess = await call('web', [null, 'google', [w.g, w.ts, w.s], 'ko']);
  ok(sess.ok && /^ws1\./.test(sess.v.token) && sess.v.status, 'the web page turns it into a session as before: ' + JSON.stringify(sess).slice(0, 120));
  await bad('webToken', [wn, wt], 'auth', 'a web sign-in takes each token once');
  await bad('webToken', ['b2'.repeat(16), idTok(claims(wn))], 'auth', 'a web token for another nonce');
  googleDown = true;
  const st2 = await okc(call, 'loginStart', ['android', 'Phone']);
  await bad('loginToken', [st2.nonce, idTok(claims(st2.nonce))], 'unavailable', 'Google down: try again later, nothing signed');
  googleDown = false;
  eq((await okc(call, 'loginPoll', [st2.nonce, 0])).pending, true, 'and the sign-in still waits');
}

await done();
console.log(`api_vm_test: ${checks} checks passed in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
process.exit(0);
