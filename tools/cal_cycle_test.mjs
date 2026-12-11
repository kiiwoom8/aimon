// The calendar's Google sync cycle on the API host (web/api/cal-cycle.mjs): the real host over a temporary store, and a
// stand-in for web/agenda.py's POST /agenda/gcal that records every call and answers what a test says.
// The rules of what is sent and who wins are server/Cal.js's and tested in tools/cal_test.mjs; this checks the glue:
// a change goes out soon and as one call, nothing runs twice at once, the cycle's own writes start no new round,
// a refusal of the grant shows 다시 연결, `aimon` mode makes no call, and a stopped host stops its timers.
//   node tools/cal_cycle_test.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { createHash, createHmac } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { startApi, CFG } from '../web/api/aimon-api.mjs';
import { postAgenda } from '../web/api/cal-cycle.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const LOGIN = 'ab'.repeat(32), BACKUP = 'cd'.repeat(32);
const sha = t => createHash('sha256').update(t, 'utf8').digest('hex');
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'aimon-cal-cycle-'));
const secretFile = path.join(tmp, 'api-secret.js');
fs.writeFileSync(secretFile, `var LOGIN_SECRET = '${LOGIN}';\nvar ADMIN_HASHES = ['${sha('owner@example.com')}'];\nvar BACKUP_SECRET = '${BACKUP}';\nvar CONTACT_EMAIL = 'owner@example.com';\n`);
const modeFile = path.join(tmp, 'mode'); fs.writeFileSync(modeFile, 'local\n');
const sleep = ms => new Promise(r => setTimeout(r, ms));
let checks = 0;
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };

// ---- the stand-in agenda service
const seen = [];                       // every body it got
const mode = { answer: null, hold: null, status: 200, live: 0, maxLive: 0 };
const stub = http.createServer((req, res) => {
  const parts = []; req.on('data', c => parts.push(c));
  req.on('end', async () => {
    const body = JSON.parse(Buffer.concat(parts).toString('utf8'));
    seen.push(body); mode.live++; mode.maxLive = Math.max(mode.maxLive, mode.live);
    if (mode.hold) await mode.hold;
    mode.live--;
    const out = mode.status === 200 ? JSON.stringify(mode.answer ? mode.answer(body) : { ok: true, tok: 't1', reset: false, items: [], results: [] })
      : JSON.stringify({ ok: false, error: 'not_connected: x' });
    res.writeHead(mode.status, { 'Content-Type': 'application/json' }); res.end(out);
  });
});
await new Promise(r => stub.listen(0, '127.0.0.1', r));
const agenda = 'http://127.0.0.1:' + stub.address().port;

const api = await startApi({ ...CFG, port: 0, upstream: 'http://127.0.0.1:1/exec', data: path.join(tmp, 'data'), secret: secretFile,
  serverDir: path.join(ROOT, 'server'), modeFile, agenda, calEvery: 60000, calDebounce: 500, calCycle: true });
const url = 'http://127.0.0.1:' + api.port + '/api';
const call = async (fn, args = [], key) => {
  const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'text/plain;charset=utf-8' }, body: JSON.stringify({ fn, args, ...(key ? { t: key } : {}) }) });
  return JSON.parse(await r.text());
};
const need = async (fn, args, key) => { const o = await call(fn, args, key); assert.ok(o.ok, fn + ': ' + o.error); return o.v; };
const hmac = (key, t) => createHmac('sha256', key).update(t).digest('hex');
const st = await need('loginStart', ['pc', 'TEST-PC']);
const ts = String(Date.now());
await need('loginDone', [st.nonce, 'kim@example.com', ts, hmac(LOGIN, `${st.nonce}\nkim@example.com\n${ts}`)]);
const key = (await need('loginPoll', [st.nonce, 2000])).key;
let rn = 0; const rid = () => 'req' + String(++rn).padStart(8, '0');
const day = n => new Date(Date.now() + n * 86400000 + 9 * 3600000).toISOString().slice(0, 10);
const view = () => need('calList', [day(-1), day(30)], key);
const waitFor = async (f, ms = 4000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await f()) return true; await sleep(30); } return false; };

try {
  // 1. `aimon` mode (the default) calls nobody, however much changes
  await need('calAdd', [rid(), { title: 'local only', day: day(1), tz: 'Asia/Seoul' }], key);
  await sleep(500);
  eq(seen.length, 0, 'aimon mode: no call to the agenda service');

  // 2. switching to Google syncs at once: the local event is pushed, Google's own comes in
  mode.answer = body => ({ ok: true, tok: 't1', reset: false, items: [{ id: 'remoteevent1', status: 'confirmed', etag: '"r1"', updated: '2026-12-11T09:00:00.000Z',
    summary: 'From Google', start: { date: day(3) }, end: { date: day(4) } },
    ...body.ops.filter(o => o.op === 'put').map(o => ({ id: o.id, status: 'confirmed', etag: '"e1"', updated: '2026-12-11T09:00:01.000Z', summary: o.body.summary, start: o.body.start, end: o.body.end }))],   // the full list holds what was just pushed
    results: body.ops.map(o => ({ ref: o.ref, kind: o.op, status: 200, etag: '"e1"', updated: '2026-12-11T09:00:01.000Z' })) });
  await need('calSync', [rid(), 'google', 'Asia/Seoul'], key);
  ok(await waitFor(() => seen.length >= 1), 'switching to google reaches the agenda service soon');
  ok(/^[0-9a-f]{64}$/.test(seen[0].ch), 'the call carries the account\'s relay channel');
  eq(seen[0].ops.length, 1, 'the local event is pushed');
  const local = (await view()).items.find(i => i.title === 'local only');
  eq(seen[0].ops[0].id, 'am' + local.id, 'with a Google id made from ours');
  eq(seen[0].ops[0].op, 'put', 'as a put');
  ok(await waitFor(async () => (await view()).g.state === 'ok'), 'the answer was applied: the state is ok');
  const v = await view();
  ok(v.items.some(i => i.title === 'From Google'), 'Google\'s event is in the calendar');
  eq(v.g.pending, 0, 'nothing is waiting any more');

  // 3. the cycle's own writes started no new round: the count stays still for longer than the debounce
  const n = seen.length; await sleep(1000);
  eq(seen.length, n, 'applying an answer does not start another round');

  // 4. a burst of edits is one call
  mode.answer = body => ({ ok: true, tok: 't2', reset: false, items: [], results: body.ops.map(o => ({ ref: o.ref, kind: o.op, status: 200, etag: '"e2"', updated: '2026-12-11T09:01:00.000Z' })) });
  const before = seen.length;
  for (let i = 0; i < 5; i++) await need('calAdd', [rid(), { title: 'burst ' + i, day: day(2), tz: 'Asia/Seoul' }], key);
  ok(await waitFor(() => seen.length > before), 'an edit goes out soon');
  await sleep(500);
  eq(seen.length - before, 1, 'five quick edits are one call');
  eq(seen[seen.length - 1].ops.length, 5, 'carrying all five');

  // 5. never two calls for one account at the same moment
  let release; mode.hold = new Promise(r => { release = r; });
  mode.maxLive = 0;
  const b2 = seen.length;
  await need('calAdd', [rid(), { title: 'slow 1', day: day(2), tz: 'Asia/Seoul' }], key);
  ok(await waitFor(() => seen.length > b2), 'a slow call is under way');
  await need('calAdd', [rid(), { title: 'slow 2', day: day(2), tz: 'Asia/Seoul' }], key);
  await sleep(500);
  eq(seen.length, b2 + 1, 'a change during a call waits for it');
  mode.hold = null; release();
  ok(await waitFor(() => seen.length === b2 + 2), 'and goes out right after');
  eq(mode.maxLive, 1, 'never two at once');
  eq(seen[seen.length - 1].ops.map(o => o.body.summary), ['slow 2'], 'carrying only what the first call did not');
  await sleep(400);

  // 6. a grant Google took back: 다시 연결 (lapsed), nothing lost, and it recovers by itself
  mode.status = 401;
  await need('calAdd', [rid(), { title: 'while lapsed', day: day(2), tz: 'Asia/Seoul' }], key);
  ok(await waitFor(async () => (await view()).g.state === 'lapsed'), 'a 401 shows as lapsed');
  ok((await view()).items.some(i => i.title === 'while lapsed'), 'and the event is kept');
  mode.status = 200; mode.answer = body => ({ ok: true, tok: 't3', reset: false, items: [], results: body.ops.map(o => ({ ref: o.ref, kind: o.op, status: 200, etag: '"e3"', updated: '2026-12-11T09:02:00.000Z' })) });
  await api.cal.all();   // the 5-minute cycle's tick
  ok((await view()).g.state === 'ok', 'the cycle retries and recovers');
  eq((await view()).g.pending, 0, 'what waited went out');

  // 7. an error that is not the grant is `error`, not lapsed
  mode.status = 500;
  await need('calAdd', [rid(), { title: 'during error', day: day(2), tz: 'Asia/Seoul' }], key);
  ok(await waitFor(async () => (await view()).g.state === 'error'), 'a 500 shows as error');
  mode.status = 200;
  await api.cal.all();
  ok((await view()).g.state === 'ok', 'and clears when Google answers again');

  // 8. back to aimon: no more calls
  await need('calSync', [rid(), 'aimon', 'Asia/Seoul'], key);
  await sleep(300);
  const b3 = seen.length;
  await need('calAdd', [rid(), { title: 'after', day: day(2), tz: 'Asia/Seoul' }], key);
  await sleep(1000);
  await api.cal.all();
  eq(seen.length, b3, 'back in aimon mode the host calls nobody, not even on its cycle');

  // 9. postAgenda: the real HTTP call and its failure kinds
  mode.answer = null; mode.status = 200;
  const plan = { ch: 'a'.repeat(64), tok: '', min: day(-365), ops: [], get: [] };
  eq((await postAgenda(agenda, plan, 2000)).ok, true, 'postAgenda returns the service\'s answer');
  mode.status = 401; eq(await postAgenda(agenda, plan, 2000), { ok: false, err: 'lapsed' }, '401 is lapsed');
  mode.status = 503; eq(await postAgenda(agenda, plan, 2000), { ok: false, err: 'error' }, '503 is an error');
  eq(await postAgenda('http://127.0.0.1:1', plan, 500), { ok: false, err: 'error' }, 'a service that is down is an error');
  mode.status = 200;
} finally {
  await api.stop(); stub.close(); stub.closeAllConnections?.();
  fs.rmSync(tmp, { recursive: true, force: true });
}
console.log('cal cycle test: ' + checks + ' checks passed');
