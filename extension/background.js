// background.js - the sign-in. The popup opens the Aimon web page in a tab and marks a sign-in as pending; the page signs
// in by itself (its own Google button) and keeps its session in its own localStorage. While a sign-in is pending and
// a tab of the page finishes loading, this worker reads the page's session token from that tab (chrome.scripting, host
// permission for the page only) into the extension's private storage and closes the tab. No other site is touched,
// nothing is sent to any page, and the token never leaves the extension except in calls to the Aimon API.
import { PAGE, PAGE_TOKEN_KEY, TOKEN_RE } from './config.mjs';
import { getToken, setToken } from './api.mjs';

const PENDING_MS = 15 * 60 * 1000;
let probing = new Set();

async function pending() {
  try { const v = (await chrome.storage.session.get('pending')).pending; return Number(v) > Date.now(); } catch (e) { return false; }
}

async function readToken(tabId) {
  try {
    const r = await chrome.scripting.executeScript({ target: { tabId }, args: [PAGE_TOKEN_KEY],
      func: (key) => { try { return localStorage.getItem(key); } catch (e) { return null; } } });
    const v = r && r[0] && r[0].result;
    return TOKEN_RE.test(v || '') ? v : '';
  } catch (e) { return ''; }
}

// the page needs a moment after its Google round trip (#g=...) to call the server and store the session
async function probe(tabId) {
  if (probing.has(tabId)) return;
  probing.add(tabId);
  try {
    for (let i = 0; i < 25 && await pending(); ++i) {
      const t = await readToken(tabId);
      if (t) {
        await setToken(t);
        await chrome.storage.session.remove('pending');
        try { await chrome.tabs.remove(tabId); } catch (e) { /* already closed */ }
        return;
      }
      await new Promise((r) => setTimeout(r, 1000));
    }
  } finally { probing.delete(tabId); }
}

chrome.tabs.onUpdated.addListener((tabId, change, tab) => {
  if (change.status !== 'complete' || !tab.url || !tab.url.startsWith(PAGE)) return;
  pending().then((p) => { if (p) probe(tabId); });
});

chrome.runtime.onMessage.addListener((msg, sender, reply) => {
  if (!sender || sender.id !== chrome.runtime.id) return false;
  if (msg && msg.t === 'login') {
    (async () => {
      await chrome.storage.session.set({ pending: Date.now() + PENDING_MS });
      const tab = await chrome.tabs.create({ url: PAGE });
      reply({ ok: true, tab: tab.id });
    })();
    return true;   // answered asynchronously
  }
  if (msg && msg.t === 'logout') { getToken().then(() => setToken('')).then(() => reply({ ok: true })); return true; }
  return false;
});
