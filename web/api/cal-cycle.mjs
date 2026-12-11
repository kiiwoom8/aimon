// The sync cycle of the calendar tab with Google Calendar (docs/SERVER.md "달력"; server/Cal.js decides every rule).
// For each account whose calendar syncs with Google (`calSyncAccounts_`): `calSyncPlan_` says what to send, the agenda
// service (web/agenda.py, POST /agenda/gcal, on this host) does the Google I/O, `calSyncApply_` takes the answer in.
// It runs every 5 minutes for all of them and ~5 seconds after a change to one account's calendar (so an edit reaches
// Google at once and a repeated edit goes out as one call). One account is never synced twice at the same moment;
// what the cycle itself writes to the document does not start another round. Nothing here decides who wins.
import http from 'node:http';

const DEFAULTS = { every: 300000, debounce: 5000, timeout: 60000, rounds: 6, agenda: 'http://127.0.0.1:8788' };

/** POST the plan to the agenda service -> the answer for calSyncApply_ ({ok:false, err:'lapsed'|'error'} on a failure) */
export function postAgenda(base, plan, timeout) {
  return new Promise(resolve => {
    const body = JSON.stringify({ ch: plan.ch, tok: plan.tok, min: plan.min, ops: plan.ops, get: plan.get });
    let u; try { u = new URL(base + '/agenda/gcal'); } catch (e) { resolve({ ok: false, err: 'error' }); return; }
    const req = http.request({ hostname: u.hostname, port: u.port, path: u.pathname, method: 'POST', timeout,
      headers: { 'Content-Type': 'text/plain;charset=utf-8', 'Content-Length': Buffer.byteLength(body) } }, res => {
      const parts = []; res.on('data', c => parts.push(c));
      res.on('end', () => {
        let d = null; try { d = JSON.parse(Buffer.concat(parts).toString('utf8')); } catch (e) { /* not JSON */ }
        if (res.statusCode === 200 && d && d.ok) resolve(d);
        else if (res.statusCode === 401) resolve({ ok: false, err: 'lapsed' });   // not connected, or Google took the grant back
        else resolve({ ok: false, err: 'error' });
      });
    });
    req.on('timeout', () => req.destroy());
    req.on('error', () => resolve({ ok: false, err: 'error' }));
    req.end(body);
  });
}

export function createCalCycle({ ctx, store, post, enabled = () => true, log = () => {}, ...opt }) {
  const o = { ...DEFAULTS, ...opt };
  const send = post || (plan => postAgenda(o.agenda, plan, o.timeout));
  const busy = new Set(), again = new Set(), timers = new Map();
  let applying = false, stopped = false, tick = null;

  /** one account, until nothing more is waiting (a plan holds at most 40 ops) */
  async function sync(aid) {
    if (stopped || !enabled()) return;
    if (busy.has(aid)) { again.add(aid); return; }
    busy.add(aid);
    try {
      for (let i = 0; i < o.rounds && !stopped; i++) {
        const plan = ctx.calSyncPlan_(aid);
        if (!plan || !plan.ch) return;
        const res = await send(plan);
        applying = true;
        try {
          ctx.calSyncApply_(aid, { ...res, min: res.min || plan.min, plan: plan.ops.filter(x => x.op === 'put').map(x => ({ ref: x.ref, upd: x.upd })) });
        } finally { applying = false; store.sync(); }
        if (!res.ok || !(plan.more || (res.more))) break;
      }
    } catch (e) { log('calendar sync failed', aid, e && e.message || e); }
    finally {
      busy.delete(aid);
      if (again.delete(aid)) poke(aid);
    }
  }

  /** a change to this account's calendar: sync it soon (many changes in a row, one call) */
  function poke(aid) {
    if (stopped || timers.has(aid)) return;
    const t = setTimeout(() => { timers.delete(aid); sync(aid); }, o.debounce);
    t.unref?.(); timers.set(aid, t);
  }

  /** the store's change hook: key `o:<aid>:cal` */
  function changed(key) {
    if (applying || !enabled()) return;
    const m = /^o:([^:]+):cal$/.exec(key);
    if (m) poke(m[1]);
  }

  async function all() {
    let ids = []; try { ids = ctx.calSyncAccounts_(); } catch (e) { log('calendar accounts failed', e && e.message || e); }
    for (const aid of ids) await sync(aid);
  }

  function start() {
    tick = setInterval(() => { all(); }, o.every); tick.unref?.();
    return api;
  }
  function stop() {
    stopped = true; if (tick) clearInterval(tick);
    for (const t of timers.values()) clearTimeout(t);
    timers.clear();
  }
  const api = { start, stop, changed, poke, sync, all };
  return api;
}
