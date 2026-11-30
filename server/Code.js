/* Aimon server (kiiwoom8/aimon, docs/SERVER.md).
 *
 * The devices of one owner share one pet. An account is a Google account and nothing else (since 2026-11-30: no
 * unsigned accounts, no pairing codes): a device signs in through the sign-in web app (server-login/, runs as the
 * Google user and signs the address for this server) and gets a device key. Per account the server keeps:
 *   presence  which device holds the pet (one at a time, handed over only after the last holder let her go), the
 *             core's state blob handed between devices, and the pet's exp (1 per 60 s the holder reports her on a lit
 *             screen)
 *   slots     the 바로가기 shortcut slots {slots: {"1": "label | target", ...}, updated, by}
 *   stats     points spent on the pet's stats; pvp the PvP record (the web page, web.html)
 *   m-<dev>   each device's menu (the PC tray menu, the phone's switches) for the web page; c-<dev> a command for it
 *   other small documents a client stores with put (<= 8,000 characters of JSON each)
 * Every write bumps the account's change number, so a device long-polling `wait` hears of it within ~0.5 s.
 *
 * Transport: POST {"fn": name, "args": [...], "t": device key} -> {"ok": true, "v": result} or
 * {"ok": false, "error": "kind: text"}. Error kinds: auth (key unknown or missing: sign in again), login (the device's
 * account is not a Google account yet: sign in), invalid_argument, not_found, busy (rate limits; try later), internal.
 * The web page (GET, HtmlService) talks to webApi through google.script.run with a web session token.
 * Storage: Script Properties (500 KB in all, 9 KB per value) and the script cache. Good for the owner and a few
 * hundred accounts; the formal service moves to a scalable host with this same protocol (docs/ROADMAP.md).
 */

var A = {
  VERSION: 2,
  LEASE: 90000,             // a holder renews every 30 s and hides by itself 60 s after its last confirmed renew
  STATE_MAX: 4096,          // the core's state JSON (tailmon_core.h TM_STATE_MAX)
  DOC_MAX: 8000,            // one stored document, as JSON text
  WAIT_MAX: 25000,
  WAIT_STEP: 400,
  NAME_MAX: 60,
  WEB_CODE_TTL: 120000,     // a device's one-time code that opens the web page signed in
  WEB_SESSION: 30 * 86400000,
  WEB_SIGN_TTL: 300000,     // the sign-in page's signature for the web page
  POINTS_PER_LEVEL: 3,
  STATS: { str: '힘', agi: '민첩', int: '지능', vit: '체력' },
  SEEN_EVERY: 600000,       // a device's "seen" time is written at most this often
  LOGIN_TTL: 900000,        // a sign-in started on a device must finish within 15 minutes
  LOGIN_PER_MIN: 60,        // sign-ins started per minute, all callers together
  EXP_MS: 60000,            // 1 exp per minute on screen
  LOGIN_URL: 'https://script.google.com/macros/s/AKfycbytKLFDVf8lfg4mc7qAu3tL1iOmQvhRdsbRYBREpnzQ49c4QyjrSDIiNywo9SsYWzMg/exec',
  WEB_URL: 'https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec',
  REASONS: { input: 1, unlock: 1, send: 1, lease: 1, first: 1, start: 1, login: 1, summon: 1 },
  KINDS: { pc: 1, android: 1 }
};

/* ------------------------------------------------------------------ transport */

function doGet(e) {
  var p = (e && e.parameter) || {}, text;
  if (p.ln) {   // the sign-in page's fallback link (a plain navigation instead of its fetch)
    try { API_.loginDone(null, p.ln, p.e, p.ts, p.s); text = '로그인됐어요. 이 창을 닫고 Aimon으로 돌아가세요.'; }
    catch (err) { text = '로그인하지 못했어요: ' + String(err && err.message || err); }
    return ContentService.createTextOutput(text).setMimeType(ContentService.MimeType.TEXT);
  }
  if (p.hello) return ContentService.createTextOutput('Aimon server ' + A.VERSION).setMimeType(ContentService.MimeType.TEXT);
  // The web page: the pet's status, stats and PvP, where she is, and every device's menu (web.html).
  var t = HtmlService.createTemplateFromFile('web');
  t.loginUrl = A.LOGIN_URL;
  return t.evaluate().setTitle('Aimon').addMetaTag('viewport', 'width=device-width, initial-scale=1')
    .setXFrameOptionsMode(HtmlService.XFrameOptionsMode.DEFAULT);
}

var PUBLIC_ = { hello: 1, loginStart: 1, loginDone: 1, loginPoll: 1 };
var AUTHED_ = { whoami: 1, rename: 1, forget: 1, get: 1, put: 1, wait: 1, claim: 1, send: 1, renew: 1, presence: 1,
                release: 1, summon: 1, webCode: 1 };
var UNSIGNED_OK_ = { whoami: 1, forget: 1 };   // a device of an account without a Google address may only do these
var GONE_ = { register: 1, pairJoin: 1, pairCode: 1 };

function doPost(e) {
  var out;
  try {
    var body = JSON.parse((e && e.postData && e.postData.contents) || '{}');
    var fn = String(body.fn || ''), args = Array.isArray(body.args) ? body.args : [];
    if (GONE_[fn]) throw new Error('login: Aimon uses Google sign-in only; sign in with Google');
    if (!PUBLIC_[fn] && !AUTHED_[fn]) throw new Error('not_found: no function ' + fn);
    var me = body.t ? device_(String(body.t)) : null;
    if (AUTHED_[fn] && !me) throw new Error(body.t ? 'auth: this device is not known; sign in again' : 'auth: no device key');
    if (AUTHED_[fn] && !me.email && !UNSIGNED_OK_[fn]) throw new Error('login: sign in with Google first');
    out = { ok: true, v: API_[fn].apply(null, [me].concat(args)) };
  } catch (err) {
    out = { ok: false, error: errText_(err) };
  }
  return ContentService.createTextOutput(JSON.stringify(out)).setMimeType(ContentService.MimeType.JSON);
}

function errText_(err) {
  var msg = String(err && err.message || err);
  if (!/^(auth|login|invalid_argument|not_found|busy|internal):/.test(msg)) msg = 'internal: ' + msg;
  return msg;
}

/* ------------------------------------------------------------------ storage helpers */

function props_() { return PropertiesService.getScriptProperties(); }
function cache_() { return CacheService.getScriptCache(); }
function read_(k) { var s = props_().getProperty(k); return s ? JSON.parse(s) : null; }
function write_(k, v) { if (v === null) props_().deleteProperty(k); else props_().setProperty(k, JSON.stringify(v)); }

function locked_(fn) {
  var lock = LockService.getScriptLock();
  if (!lock.tryLock(20000)) throw new Error('busy: the server is busy, try again');
  try { return fn(); } finally { lock.releaseLock(); }
}

function hash_(s) {
  return Utilities.computeDigest(Utilities.DigestAlgorithm.SHA_256, s, Utilities.Charset.UTF_8)
    .map(function (b) { return ('0' + (b & 255).toString(16)).slice(-2); }).join('');
}

/* 64 random hex digits from the platform's random UUIDs (version nibbles removed) */
function random_() {
  var s = '';
  while (s.length < 64) s += Utilities.getUuid().replace(/-/g, '').replace(/^(.{12}).(.{3}).(.*)$/, '$1$2$3');
  return s.slice(0, 64);
}

function cleanName_(name, fallback) {
  var s = String(name || '').replace(/[\u0000-\u001f\u007f]/g, ' ').replace(/\s+/g, ' ').trim().slice(0, A.NAME_MAX);
  return s || fallback;
}

/* the device behind a key, or null: {account, device, kind, name} */
function device_(key) {
  if (!/^ak1\.[0-9a-f]{64}$/.test(key)) return null;
  var d = read_('d:' + hash_(key));
  if (!d) return null;
  var acct = read_('a:' + d.a);
  if (!acct || !acct.devs[d.id]) return null;
  var me = { account: d.a, device: d.id, kind: acct.devs[d.id].kind, name: acct.devs[d.id].name, email: acct.email || '' };
  var now = Date.now();
  if (now - (acct.devs[d.id].s || 0) > A.SEEN_EVERY) {   // "seen", rarely
    try { locked_(function () { var a = read_('a:' + d.a); if (a && a.devs[d.id]) { a.devs[d.id].s = now; write_('a:' + d.a, a); } }); } catch (e) {}
  }
  return me;
}

/* account change number: properties are the truth, the cache lets `wait` poll cheaply */
function seq_(aid) { return Number(props_().getProperty('q:' + aid)) || 0; }
function bump_(aid) {
  var n = seq_(aid) + 1;
  props_().setProperty('q:' + aid, String(n));
  cache_().put('q:' + aid, String(n), 21600);
  return n;
}

function newDevice_(acct, kind, name) {
  if (!A.KINDS[kind]) throw new Error('invalid_argument: kind is pc or android');
  var id, key = 'ak1.' + random_();
  do { id = kind + ':' + random_().slice(0, 12); } while (acct.devs[id]);
  acct.devs[id] = { kind: kind, name: cleanName_(name, kind === 'pc' ? 'PC' : 'Android'), k: hash_(key), c: Date.now(), s: Date.now() };
  return { id: id, key: key };
}

function dropDevice_(aid, id) {
  var acct = read_('a:' + aid);
  if (!acct || !acct.devs[id]) return;
  props_().deleteProperty('d:' + acct.devs[id].k);
  delete acct.devs[id];
  if (!Object.keys(acct.devs).length) {   // the last device left: the account and its documents go
    var p = props_();
    p.getKeys().forEach(function (k) {
      if (k === 'a:' + aid || k === 'q:' + aid || k === 'pc:' + aid || k.indexOf('o:' + aid + ':') === 0) p.deleteProperty(k);
    });
    if (acct.email && p.getProperty(googleKey_(acct.email)) === aid) p.deleteProperty(googleKey_(acct.email));
    return;
  }
  write_('a:' + aid, acct);
  var pres = read_('o:' + aid + ':presence');
  if (pres && (pres.owner === id || pres.from === id)) {   // a departed device frees the pet at once
    if (pres.owner === id) { pres.owner = null; pres.lease = 0; pres.seq = (Number(pres.seq) || 0) + 1; pres.reason = 'lease'; }
    if (pres.from === id) pres.released = true;
    write_('o:' + aid + ':presence', pres);
  }
  bump_(aid);
}

/* fixed-window counters in the cache, for the rate limits */
function count_(name, windowMs) {
  var k = 'rl:' + name + ':' + Math.floor(Date.now() / windowMs), c = cache_();
  return { n: Number(c.get(k)) || 0, add: function () { c.put(k, String((Number(c.get(k)) || 0) + 1), Math.ceil(windowMs / 1000) + 60); } };
}

/* ------------------------------------------------------------------ Google accounts */

function googleKey_(email) { return 'g:' + hash_(String(email).trim().toLowerCase()); }

function sameHex_(a, b) {   // constant time for equal lengths
  if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
  var d = 0;
  for (var i = 0; i < a.length; i++) d |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return d === 0;
}

function hmacHex_(text) {
  return Utilities.computeHmacSha256Signature(text, LOGIN_SECRET)
    .map(function (b) { return ('0' + (b & 255).toString(16)).slice(-2); }).join('');
}

function loginGet_(nonce) {
  if (!/^[0-9a-f]{64}$/.test(String(nonce || ''))) throw new Error('invalid_argument: bad sign-in id');
  var s = cache_().get('ln:' + hash_(String(nonce)));
  return s ? JSON.parse(s) : null;
}
function loginPut_(nonce, v) { cache_().put('ln:' + hash_(String(nonce)), JSON.stringify(v), Math.ceil(A.LOGIN_TTL / 1000)); }

/* moves this device into account `aid` (it gets a new key); when its old account was an unsigned one and this was
   its last device, that account's exp and shortcuts come along */
function moveDevice_(me, aid, kind, name) {
  var acct = read_('a:' + aid);
  if (!acct) throw new Error('not_found: that account is gone');
  if (me) {
    var old = read_('a:' + me.account);
    if (old && !old.email && Object.keys(old.devs).length === 1) {
      var op = read_(docKey_(me.account, 'presence')), np = presence_(aid);
      if (op && op.exp) {
        np.exp = (Number(np.exp) || 0) + (Number(op.exp) || 0);
        if (!np.state && op.state) np.state = op.state;
        write_(docKey_(aid, 'presence'), np);
      }
      var os = read_(docKey_(me.account, 'slots'));
      if (os && !read_(docKey_(aid, 'slots'))) write_(docKey_(aid, 'slots'), { seq: bump_(aid), value: os.value, at: Date.now(), by: os.by });
    }
    dropDevice_(me.account, me.device);
    acct = read_('a:' + aid);
  }
  var d = newDevice_(acct, String(kind || (me && me.kind) || ''), name || (me && me.name));
  write_('a:' + aid, acct);
  write_('d:' + acct.devs[d.id].k, { a: aid, id: d.id });
  bump_(aid);
  return { key: d.key, account: aid, device: d.id, name: acct.devs[d.id].name, email: acct.email || '' };
}

/* adds the holder's on-screen time to the pet's exp (presence document d, changed in place) */
function credit_(d, shownMs, now) {
  var since = Number(d.credAt) || Number(d.at) || now;
  var ms = Math.max(0, Math.min(Number(shownMs) || 0, now - since));
  d.credAt = now;
  d.expMs = (Number(d.expMs) || 0) + ms;
  d.exp = (Number(d.exp) || 0) + Math.floor(d.expMs / A.EXP_MS);
  d.expMs = d.expMs % A.EXP_MS;
}

/* ------------------------------------------------------------------ documents */

function docKey_(aid, path) { return 'o:' + aid + ':' + path; }

function checkPath_(path) {
  if (!/^[a-z][a-z0-9_-]{0,31}$/.test(String(path || ''))) throw new Error('invalid_argument: path is 1-32 of a-z 0-9 _ -');
  return String(path);
}

/* the presence document as stored, or the empty one */
function presence_(aid) {
  return read_(docKey_(aid, 'presence')) || { ver: 2, owner: null, kind: null, name: '', seq: 0, at: 0, lease: 0, reason: null,
    lastPc: null, lastPcName: '', lastAndroid: null, lastAndroidName: '', state: null, exp: 0, expMs: 0, credAt: 0,
    from: null, fromLease: 0, released: false };
}

/* The owner may show her only when the device that showed her before let her go: it released her after walking
   off, or its lease ran out (a holder hides by itself before its lease ends, so then it is gone too). */
function clear_(d, now) { return !d.from || d.from === d.owner || !!d.released || now >= (Number(d.fromLease) || 0); }

function presenceOut_(doc, now) {
  var o = JSON.parse(JSON.stringify(doc));
  o.now = now;
  o.clear = !!o.owner && clear_(o, now);
  return o;
}

/* Hands the pet (presence document d, changed in place) to device `to` of the account. The device that may be on a
   screen now - the owner if it was clear, else the one it was still waiting for - becomes `from`, and `to` waits
   until that one releases her or its lease ends. Nothing changes when `to` already holds her. */
function handTo_(d, now, acct, to, reason) {
  if (d.owner === to) return false;
  var held = !!d.owner, live = held && Number(d.lease) > now;
  if (live && clear_(d, now)) { d.from = d.owner; d.fromLease = Number(d.lease); }
  else if (!live || clear_(d, now)) { d.from = null; d.fromLease = 0; }
  // else: the owner never showed her; `from` (still on a screen) stays the one to wait for
  d.released = false;
  var dev = acct.devs[to];
  d.owner = to; d.kind = dev.kind; d.name = dev.name;
  d.seq = (Number(d.seq) || 0) + 1; d.reason = held ? reason : 'first'; d.at = now; d.credAt = now;
  d.lease = now + A.LEASE;
  if (dev.kind === 'pc') { d.lastPc = to; d.lastPcName = dev.name; } else { d.lastAndroid = to; d.lastAndroidName = dev.name; }
  return true;
}

/* levels: from level L to L+1 takes 30 x L exp (30 minutes on screen at level 1); every level gives stat points */
function level_(exp) {
  var L = 1;
  while (15 * (L + 1) * L <= exp && L < 999) L++;
  var base = 15 * L * (L - 1), next = 15 * (L + 1) * L;
  return { level: L, into: exp - base, need: next - base };
}

function state_(s) {
  if (s === undefined || s === null || s === '') return { set: false };
  var v = s;
  if (typeof s === 'string' && /^\s*[\[{]/.test(s)) { try { v = JSON.parse(s); } catch (e) { v = s; } }
  if (JSON.stringify(v).length > A.STATE_MAX) throw new Error('invalid_argument: state is over 4 KB');
  return { set: true, value: v };
}

/* change(copy of the presence document, now) -> the new document, or null to leave it */
function presenceWrite_(me, change) {
  return locked_(function () {
    var now = Date.now(), cur = presence_(me.account);
    var doc = change(JSON.parse(JSON.stringify(cur)), now);
    if (!doc) return presenceOut_(cur, now);
    write_(docKey_(me.account, 'presence'), doc);
    bump_(me.account);
    return presenceOut_(doc, now);
  });
}

/* ------------------------------------------------------------------ API */

var API_ = {
  hello: function () { return { server: 'aimon', version: A.VERSION, now: Date.now() }; },

  /* ---- Google sign-in: loginStart -> the device opens `url` in a browser -> the sign-in page (running as the
     Google user) signs the address -> loginDone -> the device's loginPoll gets its key for that Google account ---- */

  loginStart: function (me, kind, name) {
    var rl = count_('login', 60000);
    if (rl.n >= A.LOGIN_PER_MIN) throw new Error('busy: too many sign-ins right now, try again in a minute');
    rl.add();
    kind = String(kind || (me && me.kind) || '');
    if (!A.KINDS[kind]) throw new Error('invalid_argument: kind is pc or android');
    name = cleanName_(name || (me && me.name), kind === 'pc' ? 'PC' : 'Android');
    var nonce = random_(), now = Date.now();
    loginPut_(nonce, { k: kind, n: name, f: me ? me.account : null, st: 0, exp: now + A.LOGIN_TTL });
    return { nonce: nonce, expires: now + A.LOGIN_TTL, now: now,
      url: A.LOGIN_URL + '?n=' + nonce + '&k=' + kind + '&d=' + encodeURIComponent(name) };
  },

  /* from the sign-in page: the signed Google address for a started sign-in */
  loginDone: function (me, nonce, email, ts, sig) {
    email = String(email || '').trim().toLowerCase();
    var t = Number(ts) || 0, now = Date.now();
    if (!/^[^@\s]+@[^@\s]+$/.test(email) || Math.abs(now - t) > A.LOGIN_TTL ||
        !sameHex_(String(sig || ''), hmacHex_(String(nonce) + '\n' + email + '\n' + String(ts))))
      throw new Error('auth: the sign-in could not be verified; start it again in Aimon');
    return locked_(function () {
      var L = loginGet_(nonce);
      if (!L || L.exp < now) throw new Error('not_found: this sign-in expired; start it again in Aimon');
      if (L.st === 1) { if (L.e === email) return { email: email }; throw new Error('invalid_argument: this sign-in is already used'); }
      var aid = props_().getProperty(googleKey_(email));
      if (aid && !read_('a:' + aid)) aid = null;
      if (!aid) {
        var from = L.f ? read_('a:' + L.f) : null;
        if (from && !from.email) {   // the first sign-in of this address keeps the device's unsigned account
          aid = L.f; from.email = email; write_('a:' + aid, from);
        } else {
          do { aid = random_().slice(0, 16); } while (props_().getProperty('a:' + aid));
          write_('a:' + aid, { c: now, devs: {}, email: email });
        }
        props_().setProperty(googleKey_(email), aid);
        bump_(aid);
      }
      L.st = 1; L.a = aid; L.e = email;
      loginPut_(nonce, L);
      return { email: email };
    });
  },

  /* the device that started the sign-in waits (<= 25 s per call) for it; then it gets a key in that account */
  loginPoll: function (me, nonce, ms) {
    var end = Date.now() + Math.max(0, Math.min(Number(ms) || 0, A.WAIT_MAX));
    var L = loginGet_(nonce);
    while (L && L.st !== 1 && Date.now() + A.WAIT_STEP * 2 <= end) { Utilities.sleep(A.WAIT_STEP * 2); L = loginGet_(nonce); }
    if (!L || L.exp < Date.now()) throw new Error('not_found: this sign-in expired; start it again');
    if (L.st !== 1) return { pending: true, now: Date.now() };
    return locked_(function () {
      var L2 = loginGet_(nonce);
      if (!L2 || L2.st !== 1) throw new Error('not_found: this sign-in was already used');
      cache_().remove('ln:' + hash_(String(nonce)));
      if (me && me.account === L2.a)
        return { key: null, already: true, account: me.account, device: me.device, name: me.name, email: L2.e };
      return moveDevice_(me, L2.a, L2.k, L2.n);
    });
  },

  whoami: function (me) {
    var acct = read_('a:' + me.account);
    var pres = presence_(me.account);
    return { account: me.account, device: me.device, kind: me.kind, name: me.name, now: Date.now(),
      email: acct.email || '', exp: Number(pres.exp) || 0,
      devices: Object.keys(acct.devs).map(function (id) {
        var d = acct.devs[id];
        return { device: id, kind: d.kind, name: d.name, seen: d.s || 0, me: id === me.device };
      }) };
  },

  rename: function (me, name) {
    return locked_(function () {
      var acct = read_('a:' + me.account);
      acct.devs[me.device].name = cleanName_(name, acct.devs[me.device].name);
      write_('a:' + me.account, acct);
      bump_(me.account);
      return { name: acct.devs[me.device].name };
    });
  },

  /* removes a device of this account (itself when `device` is empty); its key stops working */
  forget: function (me, device) {
    var id = String(device || me.device);
    return locked_(function () {
      var acct = read_('a:' + me.account);
      if (!acct.devs[id]) throw new Error('not_found: no such device in this account');
      dropDevice_(me.account, id);
      return { forgotten: id };
    });
  },

  get: function (me, path) {
    path = checkPath_(path);
    if (path === 'presence') return { seq: seq_(me.account), value: presenceOut_(presence_(me.account), Date.now()) };
    var d = read_(docKey_(me.account, path));
    return d ? { seq: d.seq, value: d.value, at: d.at, by: d.by } : { seq: 0, value: null };
  },

  /* stores a document (null deletes it); with baseSeq only if nobody wrote it since, else stored: false and the
     current one */
  put: function (me, path, value, baseSeq) {
    path = checkPath_(path);
    if (path === 'presence') throw new Error('invalid_argument: presence changes through claim / send / renew');
    if (path === 'stats' || path === 'pvp') throw new Error('invalid_argument: stats and pvp change on the web page');
    var text = JSON.stringify(value === undefined ? null : value);
    if (text.length > A.DOC_MAX) throw new Error('invalid_argument: a document is at most 8,000 characters');
    return locked_(function () {
      var cur = read_(docKey_(me.account, path));
      if (baseSeq !== undefined && baseSeq !== null && Number(baseSeq) !== Number(cur ? cur.seq : 0))
        return { stored: false, seq: cur ? cur.seq : 0, value: cur ? cur.value : null, at: cur ? cur.at : 0, by: cur ? cur.by : null };
      var n = bump_(me.account);
      var doc = { seq: n, value: JSON.parse(text), at: Date.now(), by: me.device };
      write_(docKey_(me.account, path), doc);
      return { stored: true, seq: n, value: doc.value, at: doc.at, by: doc.by };
    });
  },

  /* waits up to `ms` (<= 25 s) for a change after `since`; returns {seq, presence, docs: {path: doc}, devices} with
     every document changed after `since` (all of them for since = 0); presence null when nothing changed */
  wait: function (me, since, ms) {
    since = Number(since) || 0;
    var end = Date.now() + Math.max(0, Math.min(Number(ms) || 0, A.WAIT_MAX));
    var n = seq_(me.account);
    while (n <= since && Date.now() + A.WAIT_STEP <= end) {
      Utilities.sleep(A.WAIT_STEP);
      n = Math.max(n, Number(cache_().get('q:' + me.account)) || 0);
    }
    if (n <= since) return { seq: n, presence: null, docs: {}, devices: 0 };
    var docs = {}, prefix = docKey_(me.account, ''), all = props_().getProperties();
    Object.keys(all).forEach(function (k) {
      if (k.indexOf(prefix) !== 0 || k === prefix + 'presence') return;
      var d = JSON.parse(all[k]);
      if (d.seq > since) docs[k.slice(prefix.length)] = { seq: d.seq, value: d.value, at: d.at, by: d.by };
    });
    var acct = all['a:' + me.account] ? JSON.parse(all['a:' + me.account]) : { devs: {} };
    var pres = all[prefix + 'presence'] ? JSON.parse(all[prefix + 'presence']) : presence_(me.account);
    return { seq: Math.max(n, Number(all['q:' + me.account]) || 0), presence: presenceOut_(pres, Date.now()), docs: docs,
      devices: Object.keys(acct.devs).length };
  },

  /* ---- presence: the pet lives on one device at a time, and never on two screens: a new holder shows her only
     once the last one let her go (`clear`; see handTo_ and docs/SERVER.md "Presence") ---- */

  /* this device takes the pet (last caller wins; it shows her when the presence says `clear`) */
  claim: function (me, reason, stateJson) {
    var st = state_(stateJson);
    reason = A.REASONS[reason] ? String(reason) : 'input';
    return presenceWrite_(me, function (d, now) {
      var acct = read_('a:' + me.account);
      if (!handTo_(d, now, acct, me.device, reason)) d.lease = now + A.LEASE;
      if (st.set) d.state = st.value;
      return d;
    });
  },

  /* brings the pet to `device` of this account (empty = this device): the app's and the tray's 소환 */
  summon: function (me, device) {
    var to = String(device || me.device);
    return presenceWrite_(me, function (d, now) {
      var acct = read_('a:' + me.account);
      if (!acct.devs[to]) throw new Error('not_found: no such device in this account');
      return handTo_(d, now, acct, to, 'summon') ? d : null;
    });
  },

  /* the device that showed her before (`from`) walked her off its screen: the new holder may show her now */
  release: function (me) {
    return presenceWrite_(me, function (d) {
      if (d.from !== me.device || d.released) return null;
      d.released = true;
      return d;
    });
  },

  /* the holder sends the pet to the last device of `toKind` that held it; nothing changes without one */
  send: function (me, toKind, stateJson, shownMs) {
    if (!A.KINDS[toKind]) throw new Error('invalid_argument: toKind is pc or android');
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      var to = toKind === 'pc' ? d.lastPc : d.lastAndroid;
      if (d.owner !== me.device || !to || to === me.device) return null;
      var acct = read_('a:' + me.account);
      if (!acct.devs[to]) return null;   // that device left the account
      credit_(d, shownMs, now);
      handTo_(d, now, acct, to, 'send');
      if (st.set) d.state = st.value;
      return d;
    });
  },

  /* a one-time code (2 minutes) that opens the web page signed in to this account: <page>#c=<code> */
  webCode: function (me) {
    var code = random_();
    cache_().put('wc:' + hash_(code), JSON.stringify({ a: me.account, d: me.device }), Math.ceil(A.WEB_CODE_TTL / 1000));
    return { code: code, url: A.WEB_URL + '#c=' + code, expires: Date.now() + A.WEB_CODE_TTL };
  },

  /* the holder keeps the pet: a new lease and the current state; refused for anyone else or a stale seq */
  /* shownMs: how long the holder showed her on a lit screen since its last report; credited up to the time that
     really passed, so exp is at most 1 per minute whatever a client sends */
  renew: function (me, seq, stateJson, shownMs) {
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device || Number(seq) !== Number(d.seq)) return null;
      credit_(d, shownMs, now);
      d.lease = now + A.LEASE;
      if (st.set) d.state = st.value;
      return d;
    });
  },

  presence: function (me) { return presenceOut_(presence_(me.account), Date.now()); }
};

/* ------------------------------------------------------------------ the web page (web.html via google.script.run)
 *
 * Sign-in: a device asks webCode and opens <page>#c=<code> (the PC in an app window, the phone in its 웹 tab), or a
 * browser goes through the sign-in page with ?w=1, which signs "web \n address \n time" and links back with
 * #g=<address>&ts=<time>&s=<signature>. Either becomes a web session token (30 days) the page keeps in its storage. */

function devPath_(id) { return String(id).replace(':', '-'); }

function webSession_(token) {
  token = String(token || '');
  var s = /^ws1\.[0-9a-f]{64}$/.test(token) ? read_('w:' + hash_(token)) : null;
  if (!s || s.x < Date.now() || !read_('a:' + s.a)) throw new Error('auth: 다시 로그인하세요');
  return s;
}

function newWebSession_(aid) {
  return locked_(function () {
    var token = 'ws1.' + random_(), now = Date.now(), p = props_();
    p.getKeys().forEach(function (k) {   // expired sessions go when a new one starts
      if (k.indexOf('w:') !== 0) return;
      try { var s = JSON.parse(p.getProperty(k)); if (!s || s.x < now) p.deleteProperty(k); } catch (e) { p.deleteProperty(k); }
    });
    write_('w:' + hash_(token), { a: aid, x: now + A.WEB_SESSION, c: now });
    return token;
  });
}

/* the menu item `id` exists in a published menu and is enabled */
function menuHas_(items, id) {
  for (var i = 0; items && i < items.length; i++) {
    var it = items[i];
    if (it && it.k && menuHas_(it.k, id)) return true;
    if (it && !it.s && !it.k && Number(it.id) === id && !it.d) return true;
  }
  return false;
}

function status_(aid) {
  var now = Date.now(), acct = read_('a:' + aid), pres = presence_(aid), exp = Number(pres.exp) || 0, lv = level_(exp);
  var st = read_(docKey_(aid, 'stats')), sv = (st && st.value) || {}, stats = {}, spent = 0;
  Object.keys(A.STATS).forEach(function (k) { stats[k] = Math.max(0, Number(sv[k]) || 0); spent += stats[k]; });
  var pvp = read_(docKey_(aid, 'pvp')), pv = (pvp && pvp.value) || {};
  var devices = Object.keys(acct.devs).map(function (id) {
    var d = acct.devs[id], m = read_(docKey_(aid, 'm-' + devPath_(id)));
    return { device: id, kind: d.kind, name: d.name, seen: Math.max(d.s || 0, m ? m.at : 0), menu: m ? m.value : null };
  });
  return {
    now: now, email: acct.email || '', pet: 'Tailmon', exp: exp, level: lv.level, into: lv.into, need: lv.need,
    stats: stats, statNames: A.STATS, points: Math.max(0, (lv.level - 1) * A.POINTS_PER_LEVEL - spent),
    power: lv.level * 10 + stats.str * 3 + stats.agi * 2 + stats.int * 2 + stats.vit * 3,
    pvp: { open: false, rating: Number(pv.rating) || 1000, wins: Number(pv.wins) || 0, losses: Number(pv.losses) || 0 },
    presence: { owner: pres.owner, name: pres.name || '', kind: pres.kind || '', shown: !!pres.owner && clear_(pres, now) &&
      Number(pres.lease) > now },
    devices: devices
  };
}

var WEB_ = {
  /* a device's one-time code -> a session */
  code: function (token, a) {
    var k = 'wc:' + hash_(String(a[0] || '')), s = cache_().get(k);
    if (!s) throw new Error('auth: 이 링크는 만료됐어요. Aimon 앱에서 다시 여세요');
    cache_().remove(k);
    var c = JSON.parse(s);
    if (!read_('a:' + c.a)) throw new Error('auth: 이 계정은 없어요');
    return { token: newWebSession_(c.a), status: status_(c.a) };
  },

  /* the sign-in page's signed address -> a session */
  google: function (token, a) {
    var email = String(a[0] || '').trim().toLowerCase(), ts = String(a[1] || ''), sig = String(a[2] || '');
    if (!/^[^@\s]+@[^@\s]+$/.test(email) || Math.abs(Date.now() - Number(ts)) > A.WEB_SIGN_TTL ||
        !sameHex_(sig, hmacHex_('web\n' + email + '\n' + ts)))
      throw new Error('auth: 로그인을 확인하지 못했어요. 다시 로그인하세요');
    if (cache_().get('wg:' + sig)) throw new Error('auth: 이 로그인 링크는 이미 쓰였어요. 다시 로그인하세요');
    cache_().put('wg:' + sig, '1', 900);
    var aid = props_().getProperty(googleKey_(email));
    if (!aid || !read_('a:' + aid))
      throw new Error('not_found: ' + email + ' 계정의 Aimon이 아직 없어요. PC나 폰의 Aimon에서 이 계정으로 먼저 로그인하세요');
    return { token: newWebSession_(aid), status: status_(aid) };
  },

  status: function (token) { return status_(webSession_(token).a); },

  logout: function (token) {
    webSession_(token);
    props_().deleteProperty('w:' + hash_(String(token)));
    return {};
  },

  /* spends n stat points on one stat */
  allocate: function (token, a) {
    var s = webSession_(token), stat = String(a[0] || ''), n = Math.floor(Number(a[1]) || 1);
    if (!A.STATS[stat] || n < 1 || n > 100) throw new Error('invalid_argument: 그런 능력치는 없어요');
    locked_(function () {
      var lv = level_(Number(presence_(s.a).exp) || 0), cur = read_(docKey_(s.a, 'stats')), v = (cur && cur.value) || {}, spent = 0;
      Object.keys(A.STATS).forEach(function (k) { spent += Math.max(0, Number(v[k]) || 0); });
      if ((lv.level - 1) * A.POINTS_PER_LEVEL - spent < n) throw new Error('invalid_argument: 남은 포인트가 없어요');
      v[stat] = (Number(v[stat]) || 0) + n;
      write_(docKey_(s.a, 'stats'), { seq: bump_(s.a), value: v, at: Date.now(), by: 'web' });
    });
    return status_(s.a);
  },

  /* brings the pet to one device of the account */
  summon: function (token, a) {
    var s = webSession_(token), to = String(a[0] || '');
    locked_(function () {
      var acct = read_('a:' + s.a), now = Date.now(), d = presence_(s.a);
      if (!acct.devs[to]) throw new Error('not_found: 이 계정에 그 기기가 없어요');
      if (handTo_(d, now, acct, to, 'summon')) { write_(docKey_(s.a, 'presence'), d); bump_(s.a); }
    });
    return status_(s.a);
  },

  /* runs item `id` of a device's published menu on that device (it long-polls and finds c-<device>) */
  command: function (token, a) {
    var s = webSession_(token), dev = String(a[0] || ''), id = Math.floor(Number(a[1]));
    locked_(function () {
      var acct = read_('a:' + s.a), m = read_(docKey_(s.a, 'm-' + devPath_(dev)));
      if (!acct.devs[dev]) throw new Error('not_found: 이 계정에 그 기기가 없어요');
      if (!m || !m.value || !menuHas_(m.value.items, id)) throw new Error('invalid_argument: 지금은 그 메뉴를 쓸 수 없어요');
      var n = bump_(s.a);
      write_(docKey_(s.a, 'c-' + devPath_(dev)), { seq: n, value: { item: id, at: Date.now(), n: random_().slice(0, 12) }, at: Date.now(), by: 'web' });
    });
    return { sent: true };
  }
};

/* google.script.run entry: {ok, v} or {ok: false, error} like the device API */
function webApi(token, fn, args) {
  try {
    if (!Object.prototype.hasOwnProperty.call(WEB_, fn)) throw new Error('not_found: no function ' + fn);
    return { ok: true, v: WEB_[fn](token, Array.isArray(args) ? args : []) };
  } catch (err) {
    return { ok: false, error: errText_(err) };
  }
}
