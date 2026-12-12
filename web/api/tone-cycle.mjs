// Daily retained-tone cleanup. Network I/O stays outside the synchronous server context.
import http from 'node:http';

export function createToneCycle({ ctx, store, base = 'http://127.0.0.1:8790', every = 86400000,
  enabled = () => true, log = () => {} }) {
  let timer = null, busy = false, stopped = false;
  const remove = entry => new Promise(resolve => {
    let url;
    try { url = new URL(entry.path, base); } catch (_) { resolve(false); return; }
    const req = http.request(url, { method: 'POST', timeout: 10000, headers: { 'Content-Length': '0' } }, res => {
      res.resume(); res.on('end', () => resolve(res.statusCode === 200));
    });
    req.on('timeout', () => req.destroy());
    req.on('error', () => resolve(false));
    req.end();
  });
  async function run() {
    if (busy || stopped || !enabled()) return;
    busy = true;
    try {
      const plan = ctx.toneGcPlan_();
      store.sync();
      for (const entry of plan) {
        if (stopped || !enabled()) break;
        if (await remove(entry)) { ctx.toneGcApply_(entry.aid, entry.k); store.sync(); }
      }
    } catch (e) { log('tone cleanup failed', e && e.message || e); }
    finally { busy = false; }
  }
  function start() { timer = setInterval(run, every); timer.unref?.(); return api; }
  function stop() { stopped = true; if (timer) clearInterval(timer); }
  const api = { start, stop, run };
  return api;
}
