// api.mjs - the web page's API from the extension: POST {fn: 'web', args: [session token, fn, args, language]} as
// text/plain (docs/SERVER.md "The web page"), answered {ok, v} or {ok: false, error: "kind: text"}.
import { API, PAGE, TOKEN_RE } from './config.mjs';

export class ApiError extends Error {
  constructor(text) {
    super(String(text).replace(/^[a-z_]+:\s*/, ''));
    this.kind = (/^([a-z_]+):/.exec(text) || [])[1] || 'internal';
  }
  get auth() { return this.kind === 'auth'; }
}

export function language() {
  try { const l = (chrome.i18n.getUILanguage() || '').slice(0, 2); return l === 'en' || l === 'ja' ? l : 'ko'; } catch (e) { return 'ko'; }
}

export async function call(token, fn, args) {
  if (!TOKEN_RE.test(String(token || ''))) throw new ApiError('auth: not signed in');
  const ctl = new AbortController(), stop = setTimeout(() => ctl.abort(), 45000);
  try {
    const r = await fetch(API, { method: 'POST', headers: { 'Content-Type': 'text/plain;charset=utf-8' }, credentials: 'omit',
      body: JSON.stringify({ fn: 'web', args: [token, fn, args || [], language()] }), signal: ctl.signal });
    if (!r.ok) throw new ApiError('internal: HTTP ' + r.status);
    const v = await r.json();
    if (!v || !v.ok) throw new ApiError((v && v.error) || 'internal: no answer');
    return v.v;
  } finally { clearTimeout(stop); }
}

// once the server agreed to a summon the page also tells the devices through the relay (web/relay.py), so the device
// that shows her walks her off now; failures are silent (every device hears the server's long poll anyway)
export async function relaySummon(status, to) {
  try {
    if (!status || !/^[0-9a-f]{64}$/.test(status.relay || '')) return;
    const m = { t: 'summon', to, by: 'web', k: Math.random().toString(16).slice(2) + Date.now().toString(16),
      seq: (status.presence && status.presence.seq) || 0 };
    await fetch(PAGE + 'relay/send', { method: 'POST', headers: { 'Content-Type': 'text/plain;charset=utf-8' },
      credentials: 'omit', keepalive: true, body: JSON.stringify({ ch: status.relay, m }) });
  } catch (e) { /* silent */ }
}

export async function summon(token, device) {
  const s = await call(token, 'summon', [device]);
  await relaySummon(s, device);
  return s;
}

export async function loadAccount(token) {
  const [status, aimons] = await Promise.all([call(token, 'status'), call(token, 'aimons')]);
  const pet = (aimons.list || []).find((p) => p.id === aimons.active) || null;
  return { status, aimons, pet };
}

export async function getToken() {
  try { const v = (await chrome.storage.local.get('token')).token; return TOKEN_RE.test(v || '') ? v : ''; } catch (e) { return ''; }
}
export async function setToken(v) {
  if (v) await chrome.storage.local.set({ token: v }); else await chrome.storage.local.remove('token');
}
