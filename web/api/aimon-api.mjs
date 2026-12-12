#!/usr/bin/env node
// The Aimon API on the Oracle VM (docs/SERVER.md "The API on the VM"): POST /api answers exactly like the Apps Script web
// app (server/Code.js doPost), from the same server files run in a node:vm context (gas-env.mjs) over a durable store
// (store.mjs). Node 18 standard library only; listens on 127.0.0.1:8791, Caddy forwards /api to it.
//
// Two modes, read from /etc/aimon/api-mode on every start and changed by a signed `apiMode` call:
//   proxy  every request is forwarded unchanged to the Apps Script web app and its answer returned (the first deploy:
//          clients can move to this address before any data moves)
//   local  every request is served from the store
// Anything the file does not say plainly is `proxy` (never `local` by accident).
//
// Long polls (`wait`, `loginPoll`, and the web page's `poll`: {fn: 'web', args: [token, 'poll', [seq, ms]]}): Apps Script sleeps in a loop. Here the server call runs with a wait of 0 (it answers
// the "nothing yet" way at once) and the host waits for the store or the cache to change for that account (or for
// the timeout), then asks again: the same answers, no thread blocked, thousands of devices can wait at once.
//
// Host-level signed calls (HMAC-SHA-256 with BACKUP_SECRET, like server/Ops.js, answered in both modes):
//   apiStatus [ts, sig]            {mode, keys, accounts, digest, loaded, ...}
//   storeLoad [ts, propsJson, sig] replaces the whole store (proxy mode only); the cutover's step "load"
//   apiMode   [ts, mode, force, sig]  switches the mode (to local only after a storeLoad, or with force)
// signature lines: 'apiStatus\nts', 'storeLoad\nts\nsha256(propsJson)', 'apiMode\nts\nmode\nforce'.
//
// Google sign-in on the VM's own page (web/login.html, docs/SERVER.md "Google sign-in"; on once server/Code.js
// A.GOOGLE_CLIENT_ID is set): the page sends Google's ID token, the host asks Google's tokeninfo whether it is ours
// (aud = the client, issuer Google, a verified address, not expired, nonce = the sign-in's) and signs the address with
// LOGIN_SECRET the way the Apps Script page did, so the server takes it as before:
//   loginToken [nonce, idToken]  a device's sign-in (loginStart's nonce) -> the server's loginDone, its answer
//   webToken   [nonce, idToken]  the web page's sign-in (a nonce of the page) -> {g, ts, s} for the page's #g=&ts=&s=
//                                (each ID token once)
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { createHash, createHmac, timingSafeEqual } from 'node:crypto';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { Store } from './store.mjs';
import { createGasEnv } from './gas-env.mjs';
import { createCalCycle } from './cal-cycle.mjs';
import { createToneCycle } from './tone-cycle.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const E = process.env;
export const CFG = {
  port: Number(E.AIMON_API_PORT || 8791),
  host: E.AIMON_API_HOST || '127.0.0.1',
  data: E.AIMON_API_DATA || '/var/lib/aimon-api',
  secret: E.AIMON_API_SECRET || '/etc/aimon/api-secret.js',
  modeFile: E.AIMON_API_MODE || '/etc/aimon/api-mode',
  serverDir: E.AIMON_API_SERVER || path.join(HERE, '..', 'server'),
  upstream: E.AIMON_API_UPSTREAM || 'https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec',
  tokeninfo: E.AIMON_TOKENINFO || 'https://oauth2.googleapis.com/tokeninfo',   // Google's ID token check (tests: a stand-in)
  googleClient: E.AIMON_GOOGLE_CLIENT || '',   // tests only: else server/Code.js A.GOOGLE_CLIENT_ID
  bodyMax: Number(E.AIMON_API_BODY_MAX || 1000000),
  smallMax: 65536,                  // every call but storeLoad / propsLoad
  rateBurst: Number(E.AIMON_API_BURST || 150),
  ratePerSec: Number(E.AIMON_API_RATE || 40),
  waitersMax: 20000, waitersPerIp: 400,
  compactBytes: Number(E.AIMON_API_COMPACT || 8 * 1024 * 1024),
  agenda: E.AIMON_AGENDA_URL || 'http://127.0.0.1:8788',   // web/agenda.py: the calendar tab's Google sync (cal-cycle.mjs)
  calEvery: Number(E.AIMON_CAL_EVERY || 300000), calDebounce: Number(E.AIMON_CAL_DEBOUNCE || 5000),
  toneCycle: E.AIMON_TONE_CYCLE !== '0',
  toneParcel: E.AIMON_TONE_PARCEL || 'http://127.0.0.1:8790',
  calCycle: E.AIMON_CAL_CYCLE !== '0'
};
const SIG_TTL = 300000;

const log = (...a) => console.log(new Date().toISOString(), ...a);

function readMode(file) {
  try { return fs.readFileSync(file, 'utf8').trim() === 'local' ? 'local' : 'proxy'; } catch (e) { return 'proxy'; }
}
function writeMode(file, m) {
  const fd = fs.openSync(file, 'w', 0o644);   // in place: a few bytes; a torn file reads as `proxy`, the safe mode
  try { fs.writeSync(fd, m + '\n'); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
}

// ---- the wait hub: who waits for which cache / store key
class Hub {
  constructor() { this.m = new Map(); this.n = 0; }
  /** resolves true on notify(key), false on the timeout or cancel(); the entry is gone either way */
  wait(key, ms, ip) {
    return new Promise(resolve => {
      const e = { ip, done: false };
      const finish = v => { if (e.done) return; e.done = true; clearTimeout(e.timer); const s = this.m.get(key); if (s) { s.delete(e); if (!s.size) this.m.delete(key); } this.n--; resolve(v); };
      e.finish = finish; e.timer = setTimeout(() => finish(false), Math.max(1, ms));
      if (!this.m.has(key)) this.m.set(key, new Set());
      this.m.get(key).add(e); this.n++;
    });
  }
  notify(key) { const s = this.m.get(key); if (s) for (const e of [...s]) setImmediate(() => e.finish(true)); }
  all() { for (const s of [...this.m.values()]) for (const e of [...s]) e.finish(false); }
  perIp(ip) { let n = 0; for (const s of this.m.values()) for (const e of s) if (e.ip === ip) n++; return n; }
}

export function startApi(cfg = CFG) {
  const hub = new Hub();
  let cal = null;   // the calendar's Google sync cycle, below
  const wake = k => { if (k.startsWith('q:') || k.startsWith('ln:')) hub.notify(k); else if (cal && k.endsWith(':cal')) cal.changed(k); };
  const store = new Store(cfg.data, { compactBytes: cfg.compactBytes, onChange: wake });
  let secretCode = '';
  try { secretCode = fs.readFileSync(cfg.secret, 'utf8'); } catch (e) { throw new Error('no secret file ' + cfg.secret); }
  const g = createGasEnv({ store, serverDir: cfg.serverDir, secretCode, onKey: wake });
  const ctx = g.ctx;
  const gv = expr => vm.runInContext(expr, ctx);
  const BACKUP = gv("typeof BACKUP_SECRET === 'undefined' ? '' : String(BACKUP_SECRET)");
  const LOGIN = gv("typeof LOGIN_SECRET === 'undefined' ? '' : String(LOGIN_SECRET)");
  const clientId = () => String(cfg.googleClient || gv("A.GOOGLE_CLIENT_ID || ''"));   // read per call, as loginUrl_() does
  const WAIT_MAX = Number(gv('A.WAIT_MAX')), VERSION = gv('A.VERSION'), WEB_PAGE = gv('A.WEB_PAGE');
  let mode = readMode(cfg.modeFile), draining = false;
  const used = new Map();   // signature -> expiry, one use each
  if (cfg.calCycle) cal = createCalCycle({ ctx, store, agenda: cfg.agenda, every: cfg.calEvery, debounce: cfg.calDebounce, enabled: () => mode === 'local' && !draining, log }).start();
  const tones = cfg.toneCycle ? createToneCycle({ ctx, store, base: cfg.toneParcel, enabled: () => mode === 'local' && !draining, log }).start() : null;
  const t0 = Date.now();
  const counts = { calls: 0, waits: 0, proxied: 0, limited: 0 };
  const loadedFile = path.join(cfg.data, 'loaded.json');

  // ---- one server call, then the fsync that makes its writes durable before the answer leaves
  function runLocal(text) {
    try { return ctx.doPost({ postData: { contents: text } }).getContent(); }
    finally { store.sync(); }
  }

  // ---- signed host calls
  function verify(lines, ts, sig) {
    const t = Number(ts) || 0, now = Date.now();
    for (const [k, x] of used) if (x < now) used.delete(k);
    if (!BACKUP || Math.abs(now - t) > SIG_TTL) return false;
    const want = createHmac('sha256', BACKUP).update(lines.join('\n')).digest();
    let got; try { got = Buffer.from(String(sig || ''), 'hex'); } catch (e) { return false; }
    if (got.length !== want.length || !timingSafeEqual(got, want)) return false;
    if (used.has(String(sig))) return false;
    used.set(String(sig), now + SIG_TTL * 2);
    return true;
  }
  const answer = (o) => JSON.stringify(o);
  const fail = (kind, msg) => answer({ ok: false, error: kind + ': ' + msg });
  function status() {
    let loaded = null; try { loaded = JSON.parse(fs.readFileSync(loadedFile, 'utf8')); } catch (e) { /* never */ }
    let accounts = 0; for (const k of store.map.keys()) if (k.startsWith('a:')) accounts++;
    return { mode, version: VERSION, keys: store.size, accounts, digest: store.digest(), loaded, logBytes: store.logBytes,
      compactions: store.compactions, waiters: hub.n, uptime: Math.round((Date.now() - t0) / 1000), now: Date.now(), ...counts };
  }
  function hostFn(fn, args) {
    if (fn === 'apiStatus') {
      if (!verify(['apiStatus', String(args[0])], args[0], args[1])) return fail('auth', 'the request could not be verified');
      return answer({ ok: true, v: status() });
    }
    if (fn === 'storeLoad') {
      const json = String(args[1] || '');
      if (!verify(['storeLoad', String(args[0]), createHash('sha256').update(json).digest('hex')], args[0], args[2])) return fail('auth', 'the request could not be verified');
      if (mode !== 'proxy') return fail('invalid_argument', 'storeLoad only in proxy mode (a live store is never replaced)');
      let props;
      try { props = JSON.parse(json); } catch (e) { return fail('invalid_argument', 'not JSON'); }
      if (!props || typeof props !== 'object' || Array.isArray(props)) return fail('invalid_argument', 'no properties');
      for (const [k, v] of Object.entries(props)) if (typeof v !== 'string') return fail('invalid_argument', 'a value of ' + k + ' is not text');
      delete props.moved;   // the freeze flag belongs to the server it was set on
      try { store.setMany(props, true); store.sync(); } catch (e) { return fail('invalid_argument', String(e.message)); }
      store.compact();
      g.cache.m.clear();   // nothing cached (the freeze flag, change numbers) may outlive the store it was read from
      const info = { at: Date.now(), keys: store.size, digest: store.digest() };
      fs.writeFileSync(loadedFile, JSON.stringify(info), { mode: 0o600 });
      return answer({ ok: true, v: info });
    }
    if (fn === 'apiMode') {
      const m = String(args[1]), force = String(args[2] ? 1 : 0);
      if (!verify(['apiMode', String(args[0]), m, force], args[0], args[3])) return fail('auth', 'the request could not be verified');
      if (m !== 'local' && m !== 'proxy') return fail('invalid_argument', 'mode is local or proxy');
      if (m === 'local' && !fs.existsSync(loadedFile) && force !== '1') return fail('invalid_argument', 'no storeLoad was done: the store is empty (force to serve it anyway)');
      writeMode(cfg.modeFile, m); mode = m;
      log('mode ->', m);
      return answer({ ok: true, v: { mode } });
    }
    return null;
  }

  // ---- Google sign-in (web/login.html): Google's ID token in, the signed address the server already takes out
  const tokensUsed = new Map();   // sha256(ID token) -> its expiry: a web sign-in takes each token once
  async function idToken(token, nonce) {
    const CLIENT_ID = clientId();
    if (!CLIENT_ID || !LOGIN) throw new Error('unavailable: Google sign-in is not set up on this server');
    token = String(token || '');
    if (token.length > 4096 || !/^[\w-]+\.[\w-]+\.[\w-]+$/.test(token)) throw new Error('invalid_argument: not a Google ID token');
    let r, t;
    try {
      r = await fetch(cfg.tokeninfo + '?id_token=' + encodeURIComponent(token), { signal: AbortSignal.timeout(10000), headers: { 'User-Agent': 'aimon-api' } });
      t = await r.json();
    } catch (e) { throw new Error('unavailable: Google did not answer; try again'); }
    if (r.status >= 500) throw new Error('unavailable: Google did not answer; try again');
    if (!t || typeof t !== 'object') t = {};
    const email = String(t && t.email || '').trim().toLowerCase();
    if (r.status !== 200 || t.aud !== CLIENT_ID || !/^(https:\/\/)?accounts\.google\.com$/.test(String(t.iss)) ||
        !(t.email_verified === true || t.email_verified === 'true') || !(Number(t.exp) * 1000 > Date.now()) ||
        String(t.nonce || '') !== nonce || !/^[^@\s]+@[^@\s]+$/.test(email))
      throw new Error('auth: the Google sign-in could not be verified; sign in again');
    return { email, exp: Number(t.exp) * 1000 };
  }
  async function googleFn(fn, args) {
    const nonce = String(args[0] || ''), web = fn === 'webToken';
    if (!(web ? /^[0-9a-f]{32,64}$/ : /^[0-9a-f]{64}$/).test(nonce)) return fail('invalid_argument', 'bad sign-in id');
    let who;
    try { who = await idToken(args[1], nonce); } catch (e) { return answer({ ok: false, error: String(e.message) }); }
    const ts = String(Date.now()), sign = text => createHmac('sha256', LOGIN).update(text, 'utf8').digest('hex');
    if (web) {
      const h = createHash('sha256').update(String(args[1])).digest('hex'), now = Date.now();
      for (const [k, x] of tokensUsed) if (x < now) tokensUsed.delete(k);
      if (tokensUsed.has(h)) return fail('auth', 'this Google sign-in was already used; sign in again');
      tokensUsed.set(h, who.exp);
      return answer({ ok: true, v: { g: who.email, ts, s: sign('web\n' + who.email + '\n' + ts) } });
    }
    const text = JSON.stringify({ fn: 'loginDone', args: [nonce, who.email, ts, sign(nonce + '\n' + who.email + '\n' + ts)] });
    if (mode === 'proxy') return (await forward('POST', '', text)).text;
    return runLocal(text);
  }

  // ---- long polls
  // the web page's poll: {fn: 'web', args: [token, 'poll', [seq, ms], lang]} (server/Code.js WEB_.poll)
  const webPoll = body => body && body.fn === 'web' && Array.isArray(body.args) && body.args[1] === 'poll' && Array.isArray(body.args[2]);
  async function longPoll(body, text, ip, closed) {
    const fn = body.fn, args = Array.isArray(body.args) ? body.args : [], web = webPoll(body);
    const ms = Math.max(0, Math.min(Number(web ? args[2][1] : args[1]) || 0, WAIT_MAX));
    const deadline = Date.now() + ms;
    let zero = text;
    if (ms > 0 && web) { const a = args.slice(); a[2] = [args[2][0], 0]; zero = JSON.stringify({ ...body, args: a }); }
    else if (ms > 0) { const a = args.slice(); while (a.length < 2) a.push(null); a[1] = 0; zero = JSON.stringify({ ...body, args: a }); }
    counts.waits++;
    let key = null;
    for (;;) {
      const res = runLocal(zero);
      let again = false;
      try {
        const o = JSON.parse(res);
        if (o.ok) again = web ? o.v.changed === false
          : fn === 'wait' ? (o.v.presence === null && o.v.devices === 0 && !Object.keys(o.v.docs).length) : o.v.pending === true;
      } catch (e) { /* answer as it is */ }
      const left = deadline - Date.now();
      if (!again || left <= 0 || draining || closed()) return res;
      if (!key) {
        if (web) { let s = null; try { s = ctx.webSession_(String(args[0])); } catch (e) { return res; } key = 'q:' + s.a; }
        else if (fn === 'wait') { const me = ctx.device_(String(body.t)); if (!me) return res; key = 'q:' + me.account; }
        else key = 'ln:' + ctx.hash_(String(args[0]));
      }
      if (hub.n >= cfg.waitersMax || hub.perIp(ip) >= cfg.waitersPerIp) return res;
      await hub.wait(key, Math.min(left, 10000), ip);   // woken by a write, a cache signal, or the 10 s safety re-check
    }
  }

  // ---- proxy
  async function forward(method, search, text) {
    counts.proxied++;
    try {
      const r = await fetch(cfg.upstream + search, { method, redirect: 'follow', signal: AbortSignal.timeout(60000),
        headers: { 'User-Agent': 'aimon-api-proxy', ...(method === 'POST' ? { 'Content-Type': 'text/plain;charset=utf-8' } : {}) },
        body: method === 'POST' ? text : undefined });
      const t = await r.text();
      if (!r.ok) return { status: 502, text: fail('internal', 'the upstream answered HTTP ' + r.status), type: 'application/json' };
      return { status: 200, text: t, type: r.headers.get('content-type') || 'application/json' };
    } catch (e) {
      return { status: 502, text: fail('internal', 'the upstream did not answer'), type: 'application/json' };
    }
  }

  // ---- HTTP
  const buckets = new Map();
  function allow(ip) {
    const now = Date.now();
    let b = buckets.get(ip);
    if (!b) { b = { n: cfg.rateBurst, t: now }; buckets.set(ip, b); }
    b.n = Math.min(cfg.rateBurst, b.n + (now - b.t) / 1000 * cfg.ratePerSec); b.t = now;
    if (b.n < 1) return false;
    b.n -= 1; return true;
  }
  const sweeper = setInterval(() => {
    const now = Date.now();
    for (const [ip, b] of buckets) if (now - b.t > 60000) buckets.delete(ip);
    g.cache.sweep();
  }, 30000);
  sweeper.unref();
  // a long-lived store trims its own old records (reports etc.) the way Apps Script's hourly purge does, in the calls

  const CORS = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Methods': 'POST, GET, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type', 'Access-Control-Max-Age': '86400', 'Cache-Control': 'no-store' };
  function send(res, status, text, type) {
    if (res.writableEnded || res.destroyed) return;
    res.writeHead(status, { 'Content-Type': type || 'application/json; charset=utf-8', ...CORS });
    res.end(text);
  }
  function clientIp(req) {
    const x = String(req.headers['x-forwarded-for'] || '').split(',').pop().trim();
    return x || req.socket.remoteAddress || '?';
  }

  const server = http.createServer((req, res) => {
    const ip = clientIp(req);
    const url = new URL(req.url, 'http://x');
    let closed = false;
    res.on('close', () => { closed = true; });
    const route = url.pathname === '/api' || url.pathname === '/api/' || url.pathname === '/';
    if (req.method === 'OPTIONS') { res.writeHead(204, CORS); res.end(); return; }
    if (url.pathname === '/api/ping') { send(res, 200, answer({ ok: true, mode, now: Date.now() })); return; }
    if (!route) { send(res, 404, fail('not_found', 'no such path')); return; }
    if (!allow(ip)) { counts.limited++; send(res, 429, fail('busy', 'too many requests, try again soon')); return; }
    if (req.method === 'GET') {
      (async () => {
        if (mode === 'proxy') { const r = await forward('GET', url.search, ''); send(res, r.status, r.text, r.type); return; }
        const p = Object.fromEntries(url.searchParams);
        if (p.hello) { send(res, 200, 'Aimon server ' + VERSION, 'text/plain; charset=utf-8'); return; }
        if (p.ln) {
          try { send(res, 200, ctx.doGet({ parameter: p }).getContent(), 'text/plain; charset=utf-8'); } finally { store.sync(); }
          return;
        }
        res.writeHead(302, { Location: WEB_PAGE, ...CORS }); res.end();
      })().catch(e => { log('GET failed', e && e.stack || e); send(res, 500, fail('internal', 'server error')); });
      return;
    }
    if (req.method !== 'POST') { send(res, 405, fail('invalid_argument', 'POST only')); return; }
    const chunks = []; let size = 0, over = false;
    req.on('data', c => { size += c.length; if (size > cfg.bodyMax) {   // answer at once, keep draining a while (a client still uploading would see a reset, not the 413)
        if (!over) { over = true; res.shouldKeepAlive = false; send(res, 413, fail('invalid_argument', 'request too large')); }
        if (size > cfg.bodyMax * 4) req.destroy();
      } else if (!over) chunks.push(c); });
    req.on('error', () => {});
    req.on('end', () => {
      if (over) return;
      (async () => {
        const text = Buffer.concat(chunks).toString('utf8');
        let body = null;
        try { body = JSON.parse(text); } catch (e) { /* the server answers the error */ }
        const fn = body && typeof body === 'object' ? String(body.fn || '') : '';
        if (size > cfg.smallMax && fn !== 'storeLoad' && fn !== 'propsLoad') { send(res, 413, fail('invalid_argument', 'request too large')); return; }
        counts.calls++;
        if (body && /^(apiStatus|storeLoad|apiMode)$/.test(fn)) {
          const out = hostFn(fn, Array.isArray(body.args) ? body.args : []);
          send(res, 200, out, 'application/json; charset=utf-8'); return;
        }
        if (body && (fn === 'loginToken' || fn === 'webToken')) { send(res, 200, await googleFn(fn, Array.isArray(body.args) ? body.args : [])); return; }
        if (mode === 'proxy') { const r = await forward('POST', '', text); send(res, r.status, r.text, r.type); return; }
        if (body && (fn === 'wait' || fn === 'loginPoll' || webPoll(body))) { send(res, 200, await longPoll(body, text, ip, () => closed)); return; }
        send(res, 200, runLocal(text));
      })().catch(e => { log('POST failed', e && e.stack || e); send(res, 500, fail('internal', 'server error')); });
    });
  });
  server.keepAliveTimeout = 65000;     // longer than Caddy's idle time for upstream connections
  server.headersTimeout = 20000;
  server.requestTimeout = 30000;       // receiving a request; the answer of a long poll may take longer
  server.maxRequestsPerSocket = 0;

  async function stop() {
    draining = true;
    server.close();
    hub.all();   // every waiting device gets its answer now
    await new Promise(r => setTimeout(r, 300));
    server.closeAllConnections?.();
    clearInterval(sweeper);
    if (cal) cal.stop();
    if (tones) tones.stop();
    store.close();
  }
  return new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(cfg.port, cfg.host, () => {
      log('aimon-api on', cfg.host + ':' + server.address().port, 'mode', mode, 'keys', store.size, store.torn ? '(torn last log line ignored)' : '');
      resolve({ server, store, stop, status, port: server.address().port, env: g, cal });
    });
  });
}

if (process.argv[1] && fileURLToPath(import.meta.url) === path.resolve(process.argv[1])) {
  startApi().then(api => {
    let stopping = false;
    const bye = async sig => { if (stopping) return; stopping = true; log('stopping on', sig); await api.stop(); process.exit(0); };
    process.on('SIGTERM', () => bye('SIGTERM')); process.on('SIGINT', () => bye('SIGINT'));
  }).catch(e => { console.error('aimon-api:', e && e.message || e); process.exit(1); });
}
