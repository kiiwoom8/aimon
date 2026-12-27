/* Aimon server (kiiwoom8/aimon, docs/SERVER.md).
 *
 * The devices of one owner share one pet. An account is a Google account and nothing else (since 2026-11-30: no
 * unsigned accounts, no pairing codes): a device signs in through the sign-in web app (server-login/, runs as the
 * Google user and signs the address for this server) and gets a device key. Per account the server keeps:
 *   presence  which device holds the pet (one at a time, handed over only after the last holder let her go), the
 *             core's state blob handed between devices, and the pet's exp (1 per 60 s the holder reports her on a lit
 *             screen)
 *   slots     the 바로가기 shortcut slots {slots: {"1": "label | target", ... "30"}, meta: {"3": [pin, uses]}, updated,
 *             by, v: 3}; a writer without v >= 2 knows only 1-9, so put keeps the stored 10-30, one without v >= 3
 *             keeps the stored meta (slotsKeep_)
 *   stats     points spent on the pet's stats; pvp the PvP record (the web page, web.html)
 *   wallet, ledger, inventory  the shop's coins, every change of them, and kept items: written by this server only
 *             (section "shop"); catalog is the shop's price list, the same for everyone (CATALOG_)
 *   m-<dev>   each device's menu (the PC tray menu, the phone's switches) for the web page; c-<dev> a command for it
 *   other small documents a client stores with put (<= 8,000 characters of JSON each)
 * Every write bumps the account's change number, so a device long-polling `wait` hears of it within ~0.5 s.
 *
 * Transport: POST {"fn": name, "args": [...], "t": device key} -> {"ok": true, "v": result} or
 * {"ok": false, "error": "kind: text"}. Error kinds: auth (key unknown or missing: sign in again), login (the device's
 * account is not a Google account yet: sign in), invalid_argument, not_found, busy (rate limits; try later), internal.
 * The web page talks to webApi with a web session token: on its own host (web/, the Oracle VM) through POST
 * {fn: 'web'}, on the old Apps Script page (GET, HtmlService) through google.script.run.
 * Storage: Script Properties (500 KB in all, 9 KB per value) and the script cache. Good for the owner and a few
 * hundred accounts; the formal service moves to a scalable host with this same protocol (docs/ROADMAP.md).
 */

var A = {
  VERSION: 2,
  LEASE: 90000,             // a holder renews every 30 s and hides by itself 60 s after its last confirmed renew
  SHOWN_MAX: 65000,         // so it may be on a screen at most this long after its own last claim or renew (+5 s slack)
  ONLINE_MS: 90000,         // a running device calls the server (`wait`) at least every 25 s; silent longer = off
  STATE_MAX: 4096,          // the core's state JSON (tailmon_core.h TM_STATE_MAX)
  DOC_MAX: 8000,            // one stored document, as JSON text
  SLOTS_MAX: 30,            // 바로가기 slots ("1".."30"; nine until 2026-12-03, `v: 2` marks a writer that knows 30)
  WAIT_MAX: 25000,
  WAIT_STEP: 150,           // wait's check of the change number (cache only): 400 until 2026-12-03, a hand-over is heard sooner
  LOGIN_STEP: 800,          // loginPoll's check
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
  COIN_EXP: 10,             // 1 coin per 10 exp: 6 coins an hour on a lit screen, converted when the shop is read
  LEDGER_KEEP: 30,          // ledger entries kept per account (Script Properties; numbered, so a gap shows)
  REQ_KEEP: 20,             // purchase request ids remembered per account: a repeated id is answered, not charged
  AIMON_MAX: 8,             // Aimons one account may own (eggs in the shop, admin)
  AIMON_HATCH: 30,          // own exp an egg needs to hatch (30 lit minutes, docs/SPECIES.md 3)
  AIMON_EVO: 5,             // level at which the baby becomes the partner (docs/SPECIES.md 3)
  GRANT_MAX: 100000,        // coins or exp in one signed grant (support, compensation, tests)
  GRANT_TTL: 300000,
  PAID_ON: false,           // paid coins: off until the payment provider and the legal steps are done (docs/SPECIES.md 9)
  // Google sign-in (docs/SERVER.md "Google sign-in"): with GOOGLE_CLIENT_ID (Google Cloud project aimon-516716, Web client
  // "aimon web"; a public value) the sign-in page is web/login.html on the VM (WEB_PAGE + 'login.html') and the VM host checks
  // Google's ID token (web/api/aimon-api.mjs loginToken / webToken); '' = the old Apps Script page LOGIN_URL (server-login/)
  GOOGLE_CLIENT_ID: '1006533935048-j5s1he79r9i9s9qnnoacm9tfb4gp70rj.apps.googleusercontent.com',
  LOGIN_URL: 'https://script.google.com/macros/s/AKfycbytKLFDVf8lfg4mc7qAu3tL1iOmQvhRdsbRYBREpnzQ49c4QyjrSDIiNywo9SsYWzMg/exec',
  WEB_URL: 'https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec',
  // the web page's own address since 2026-12-03 (web/, the Oracle VM; docs/SERVER.md "The web page"): webCode gives
  // it as `web` beside the old Apps Script `url`, which clients from before that day still open
  WEB_PAGE: 'https://aimon-132-145-120-208.sslip.io/',
  // the API's address on the VM (web/api/aimon-api.mjs, docs/SERVER.md "The API on the VM"): the clients' address since
  // the move off Apps Script; the web page's window.AIMON_API (tools/build_web.py)
  API_URL: 'https://aimon-132-145-120-208.sslip.io/api',
  REASONS: { input: 1, unlock: 1, send: 1, lease: 1, first: 1, start: 1, login: 1, summon: 1, wake: 1 },
  KINDS: { pc: 1, android: 1 }
};

/* ------------------------------------------------------------------ transport */

function doGet(e) {
  var p = (e && e.parameter) || {}, text;
  var mv = movedTo_();
  if (mv && !p.hello) return ContentService.createTextOutput('moved: ' + mv).setMimeType(ContentService.MimeType.TEXT);
  if (p.ln) {   // the sign-in page's fallback link (a plain navigation instead of its fetch); `hl` is its language
    setLang_(null, p.hl);
    try { API_.loginDone(null, p.ln, p.e, p.ts, p.s); text = T_('login.done'); }
    catch (err) { text = T_('login.fail', { msg: String(err && err.message || err) }); }
    return ContentService.createTextOutput(text).setMimeType(ContentService.MimeType.TEXT);
  }
  if (p.hello) return ContentService.createTextOutput('Aimon server ' + A.VERSION).setMimeType(ContentService.MimeType.TEXT);
  // The web page: the pet's status, stats and PvP, where she is, and every device's menu (web.html).
  var t = HtmlService.createTemplateFromFile('web');
  t.loginUrl = loginUrl_();
  return t.evaluate().setTitle('아이몬').addMetaTag('viewport', 'width=device-width, initial-scale=1')
    .setXFrameOptionsMode(HtmlService.XFrameOptionsMode.DEFAULT);
}

var PUBLIC_ = { hello: 1, loginStart: 1, loginDone: 1, loginPoll: 1, grant: 1, plusGrant: 1,   // grant: signed with the secret
                backupDump: 1, backupRestore: 1, opsStatus: 1, socialSync: 1,   // signed with BACKUP_SECRET (Ops.js): the VM's backups
                propsDump: 1, propsLoad: 1, moved: 1 };   // and the move to the VM (Ops.js "the move"): freeze, full dump, load
var MOVED_OK_ = { backupDump: 1, backupRestore: 1, opsStatus: 1, propsDump: 1, propsLoad: 1, moved: 1 };   // the only calls a moved server still answers
// Every API_ function a device calls must be listed here, or doPost refuses it (`not_found`) before it runs: `park`
// (2026-12-02) never was until 2026-12-08, so no park reached the server, and `dismiss` came without it (미나미's review);
// tools/presence_test.mjs now checks every name the PC and the phone send.
var AUTHED_ = { whoami: 1, rename: 1, forget: 1, get: 1, put: 1, wait: 1, claim: 1, send: 1, renew: 1, presence: 1,
                release: 1, summon: 1, park: 1, dismiss: 1, bubbleMove: 1, bubbleKey: 1, webCode: 1, shop: 1, buy: 1, allocate: 1,
                aimons: 1, select: 1, name: 1, adminSet: 1, adminAdd: 1, report: 1, feed: 1, battle: 1,
                tourDone: 1, achvSeen: 1, achvPending: 1,
                socialInbox: 1, socialWave: 1, socialAck: 1,
                parcelSend: 1, parcelReady: 1, parcelCancel: 1, parcelInbox: 1, parcelGet: 1, parcelGot: 1, parcelUnbag: 1,
                notes: 1, noteAdd: 1, noteSet: 1, noteDel: 1, noteDraft: 1, noteArc: 1, noteImport: 1,
                 links: 1, linkAdd: 1, linkSet: 1, linkDel: 1, linkMove: 1, linkFolder: 1, linkUsed: 1, linkIcon: 1, linkIcons: 1,
                 alarms: 1, alarmAdd: 1, alarmParse: 1, alarmSet: 1, alarmDel: 1, alarmDone: 1, alarmOff: 1, alarmToneBegin: 1, alarmToneFinish: 1, alarmToneGet: 1, alarmToneList: 1, alarmTrailPut: 1, alarmTrail: 1, clock: 1, clockSet: 1,
                 calList: 1, calOne: 1, calAdd: 1, calSet: 1, calDel: 1, calParse: 1, calSync: 1 };
/* documents `wait` reports by seq only (a big list, asked for with `since` through its own call; an old client would download all of it at every change) */
var WAIT_SEQ_ONLY_ = /^(links:[0-9a-f]|linkmeta|linkuse|cal|notesarc)$/;
var UNSIGNED_OK_ = { whoami: 1, forget: 1 };   // a device of an account without a Google address may only do these
var GONE_ = { register: 1, pairJoin: 1, pairCode: 1 };

function doPost(e) {
  var out;
  try {
    var body = JSON.parse((e && e.postData && e.postData.contents) || '{}');
    var fn = String(body.fn || ''), args = Array.isArray(body.args) ? body.args : [];
    var mv = movedTo_();   // frozen for the move to the VM: everything but the signed operations answers `moved`
    if (mv && !MOVED_OK_[fn]) {
      return ContentService.createTextOutput(JSON.stringify({ ok: false, error: 'moved: ' + mv })).setMimeType(ContentService.MimeType.JSON);
    }
    setLang_(null, body.l);   // the client's language hint; the account's own choice replaces it once the device is known
    // the web page served from its own host (web/, no google.script.run there): {fn: 'web', args: [session token,
    // web function, its args]} -> webApi's answer as it is; the token in the body is the only credential
    if (fn === 'web') {
      return ContentService.createTextOutput(JSON.stringify(webApi(args[0] == null ? null : String(args[0]), String(args[1] || ''), args[2], args[3])))
        .setMimeType(ContentService.MimeType.JSON);
    }
    if (GONE_[fn]) throw new Error('login: Aimon uses Google sign-in only; sign in with Google');
    if (!PUBLIC_[fn] && !AUTHED_[fn]) throw new Error('not_found: no function ' + fn);
    var me = body.t ? device_(String(body.t)) : null;
    if (AUTHED_[fn] && !me) throw new Error(body.t ? 'auth: this device is not known; sign in again' : 'auth: no device key');
    if (me) setLang_(me.account, body.l);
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
  return trErr_(msg);   // I18n.js: the Korean text in the account's language; the kind prefix never changes
}

/* ------------------------------------------------------------------ storage helpers */

function props_() { return PropertiesService.getScriptProperties(); }
function cache_() { return CacheService.getScriptCache(); }
function read_(k) { var s = props_().getProperty(k); return s ? JSON.parse(s) : null; }
function write_(k, v) { if (v === null) props_().deleteProperty(k); else props_().setProperty(k, JSON.stringify(v)); }

function locked_(fn) {
  var lock = LockService.getScriptLock();
  if (!lock.tryLock(20000)) throw new Error('busy: the server is busy, try again');
  LOCKED_++;
  try { return fn(); } finally {
    LOCKED_--;
    try { if (!LOCKED_) publish_(); } finally { lock.releaseLock(); }
  }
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
  try { cache_().put('l:' + d.id, String(now), 600); } catch (e) {}   // online_: every call, in the cache only
  if (now - (acct.devs[d.id].s || 0) > A.SEEN_EVERY) {   // "seen", rarely
    try { locked_(function () { var a = read_('a:' + d.a); if (a && a.devs[d.id]) { a.devs[d.id].s = now; write_('a:' + d.a, a); } }); } catch (e) {}
  }
  return me;
}

/* account change number: properties are the truth, the cache lets `wait` poll cheaply */
/* The account's change number. bump_ hands out the next one at once, but it is published (the property and the long
   poll's cache signal) only when the script lock is let go, after every document written under it: a wait that wakes
   on a number always finds that number's documents. Until 2026-12-03 bump_ published first and its callers wrote the
   document after; a wait that woke in between answered without the document and then waited past it, so that device
   never got it (server_test "wait wakes on the other device's write", once `wait` checked every 150 ms). */
var PENDING_ = {}, LOCKED_ = 0;
function seq_(aid) { return PENDING_[aid] || Number(props_().getProperty('q:' + aid)) || 0; }
function bump_(aid) {
  var n = seq_(aid) + 1;
  PENDING_[aid] = n;
  if (!LOCKED_) publish_();
  return n;
}
function publish_() {
  var p = props_(), pending = PENDING_;
  PENDING_ = {};
  Object.keys(pending).forEach(function (aid) {
    if (!p.getProperty('a:' + aid)) return;   // the account went in the same lock
    p.setProperty('q:' + aid, String(pending[aid]));
    cache_().put('q:' + aid, String(pending[aid]), 21600);
  });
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
  props_().deleteProperty(reportKey_(aid, id));
  props_().deleteProperty(trailKey_(aid, id));
  delete acct.devs[id];
  if (!Object.keys(acct.devs).length) {   // the last device left: the account and its documents go
    var p = props_();
    socialPurge_(aid);
    p.getKeys().forEach(function (k) {
      if (k === 'a:' + aid || k === 'q:' + aid || k === 'pc:' + aid || k.indexOf('o:' + aid + ':') === 0 || k.indexOf('r:' + aid + ':') === 0 || k.indexOf('at:' + aid + ':') === 0) p.deleteProperty(k);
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

// Call under the script lock after verifying Google's signed address. A web-only account starts with no devices.
function accountForGoogle_(email, previous) {
  var key = googleKey_(email), p = props_(), aid = p.getProperty(key);
  if (aid && read_('a:' + aid)) return aid;
  var acct = previous && read_('a:' + previous);
  if (acct && !acct.email) {
    aid = previous;   // Keep a legacy unsigned device's pet on its first sign-in.
  } else {
    do { aid = random_().slice(0, 16); } while (p.getProperty('a:' + aid));
    acct = { c: Date.now(), devs: {} };
  }
  acct.email = email;
  var records = {};
  records['a:' + aid] = JSON.stringify(acct);
  records[key] = aid;
  p.setProperties(records);
  bump_(aid);
  return aid;
}

function sameHex_(a, b) {   // constant time for equal lengths
  if (typeof a !== 'string' || typeof b !== 'string' || a.length !== b.length) return false;
  var d = 0;
  for (var i = 0; i < a.length; i++) d |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return d === 0;
}

/* the Google sign-in page the clients open (loginStart's url, the web page's 로그인 link): the VM's own page once
   A.GOOGLE_CLIENT_ID is set, else the Apps Script page */
function loginUrl_() {
  return A.GOOGLE_CLIENT_ID ? A.WEB_PAGE + 'login.html' : A.LOGIN_URL;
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
    from: null, fromLease: 0, released: false, parked: false };
}

/* the device called the server lately, so it runs and can take her (a phone with its screen off does not call) */
function online_(id, now) { return now - (Number(cache_().get('l:' + id)) || 0) < A.ONLINE_MS; }

/* when the owner last took or kept her itself (claim, renew); 0 = handed to it and not taken yet. Older documents
   have no ownAt: credAt, the last renew */
function ownAt_(d) { return d.ownAt === undefined ? Number(d.credAt) || 0 : Number(d.ownAt) || 0; }

/* The owner may show her only when the device that showed her before let her go: it released her after walking
   off, or its lease ran out (a holder hides by itself before its lease ends, so then it is gone too). */
function clear_(d, now) { return !d.from || d.from === d.owner || !!d.released || now >= (Number(d.fromLease) || 0); }

function presenceOut_(doc, now) {
  var o = JSON.parse(JSON.stringify(doc));
  o.now = now;
  o.clear = !!o.owner && clear_(o, now);
  // 소환 해제 (`away`, API_.dismiss): stored with no owner. A build from before `away` reads a document with no owner (or a
  // lapsed or parked one) as free and claims her, and every refused claim answers at once, so it claimed in a loop while
  // in use (미나미's review). The answers name the pseudo-owner `away`, never a device id, with a live lease: every build
  // reads that as "on another device", shows its summon icon and claims nothing by itself; a build that knows `away`
  // reads the flag first. The stored document and the web status keep owner null.
  if (o.away) { o.owner = 'away'; o.kind = null; o.name = ''; o.lease = now + A.LEASE; o.parked = false; o.clear = false; }
  return o;
}

/* Hands the pet (presence document d, changed in place) to device `to` of the account. The device that may be on a
   screen now - the owner if it was clear, else the one it was still waiting for - becomes `from`, and `to` waits
   until that one releases her or its lease ends. Nothing changes when `to` already holds her. */
function handTo_(d, now, acct, to, reason) {
  if (d.owner === to) return false;
  // The owner can be on a screen only until SHOWN_MAX after its own last claim or renew (it hides by itself then,
  // fail closed). One that never took her - summoned while it was off - was never on one: nobody waits for it, else
  // she stayed off every screen for the rest of its lease (Kim 2026-12-02: "aimon goes off screen and never return").
  var held = !!d.owner, live = held && Number(d.lease) > now;
  var shownUntil = Math.min(Number(d.lease) || 0, ownAt_(d) + A.SHOWN_MAX);
  if (live && shownUntil > now && clear_(d, now)) { d.from = d.owner; d.fromLease = shownUntil; }
  else if (!live || clear_(d, now)) { d.from = null; d.fromLease = 0; }
  // else: the owner never showed her; `from` (still on a screen) stays the one to wait for
  d.released = false;
  d.parked = false;
  delete d.away;     // a 소환 ends 소환 해제 (API_.dismiss)
  delete d.parcel;   // a parcel rides one hand-over only (Parcel.js parcelReady_ sets it after this); `bag` stays, she wears it wherever she goes
  var dev = acct.devs[to];
  d.owner = to; d.kind = dev.kind; d.name = dev.name;
  d.seq = (Number(d.seq) || 0) + 1; d.reason = held ? reason : 'first'; d.at = now; d.credAt = now;
  d.lease = now + A.LEASE;
  d.ownAt = 0;   // presenceWrite_ sets it when `to` itself asked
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
    if (doc.owner === me.device) doc.ownAt = now;   // the holder itself took or kept her: it may show her now
    write_(docKey_(me.account, 'presence'), doc);
    bump_(me.account);
    return presenceOut_(doc, now);
  });
}

/* ------------------------------------------------------------------ API */

var API_ = {
  hello: function () { return { server: 'aimon', version: A.VERSION, now: Date.now() }; },

  /* ---- operations (Ops.js): the VM's signed backup, restore and status; a device's opt-in report ---- */
  backupDump: function (me, ts, sig) { opsVerify_(['backup', String(ts)], ts, sig); return backupDump_(); },
  backupRestore: function (me, ts, aid, propsJson, sig) {
    aid = String(aid || ''); propsJson = String(propsJson || '');
    if (propsJson.length > OPS_.RESTORE_MAX) throw new Error('invalid_argument: too large');
    opsVerify_(['restore', String(ts), aid, opsDigest_(propsJson)], ts, sig);
    return backupRestore_(aid, propsJson);
  },
  opsStatus: function (me, ts, text, sig) {
    text = String(text || '');
    opsVerify_(['status', String(ts), opsDigest_(text)], ts, sig);
    return opsStatusPut_(text);
  },
  /* the move to the VM (Ops.js "the move"), signed with BACKUP_SECRET */
  moved: function (me, ts, url, sig) {
    url = String(url || '');
    opsVerify_(['moved', String(ts), url], ts, sig);
    return movedSet_(url);
  },
  propsDump: function (me, ts, sig) { opsVerify_(['propsDump', String(ts)], ts, sig); return propsDump_(); },
  propsLoad: function (me, ts, propsJson, sig) {
    propsJson = String(propsJson || '');
    if (propsJson.length > OPS_.LOAD_MAX) throw new Error('invalid_argument: too large');
    opsVerify_(['propsLoad', String(ts), opsDigest_(propsJson)], ts, sig);
    return propsLoad_(propsJson);
  },
  report: function (me, t, build, text) { return reportAdd_(me, String(t || ''), build, text); },
  socialSync: function (me, ts, sig) { return socialSync_(ts, sig); },

  /* ---- removed features (friends, achievements, the first-run tour; 2026-12-04): answers that show nothing, only for
     PC and phone builds from before (they poll these). Clients since then never call them. ---- */
  socialInbox: function (me) { return { now: Date.now(), visits: [], notes: [] }; },
  socialWave: function (me, id) { return { waved: false, visits: [], notes: [], now: Date.now() }; },
  socialAck: function (me, id) { return { visits: [], notes: [], now: Date.now() }; },
  tourDone: function (me, which) { return { web: 1, hint: 1 }; },
  achvPending: function (me) { return { items: [], more: 0 }; },
  achvSeen: function (me, ids) { return { pending: [] }; },

  /* ---- parcels (Parcel.js): a file to another device of the account, carried by the pet (docs/SERVER.md "Parcels") ---- */
  parcelSend: function (me, to, name, size, mime) { return parcelSend_(me, to, name, size, mime); },
  parcelReady: function (me, id, carry, stateJson, shownMs) { return parcelReady_(me, id, !!carry, stateJson, shownMs); },
  parcelCancel: function (me, id) { return parcelCancel_(me, id); },
  parcelInbox: function (me, opt) { return parcelInbox_(me, opt); },
  parcelUnbag: function (me) { return parcelUnbag_(me); },
  parcelGet: function (me, id) { return parcelGet_(me, id); },
  parcelGot: function (me, id) { return parcelGot_(me, id); },

  /* ---- 바로가기 (Links.js): the shortcut list; every change names a request id ---- */
  links: function (me, since, trash, after, limit) { return linksView_(me.account, since, trash, after, limit); },
  linkAdd: function (me, req, items) { return linkDo_(me.account, me.kind, me.device, req, 'add', { items: items }); },
  linkSet: function (me, req, id, patch) { return linkDo_(me.account, me.kind, me.device, req, 'set', { id: id, patch: patch }); },
  linkDel: function (me, req, ids, purge) { return linkDo_(me.account, me.kind, me.device, req, 'del', { ids: ids, purge: purge }); },
  linkMove: function (me, req, ids, fold, after, before) { return linkDo_(me.account, me.kind, me.device, req, 'move', { ids: ids, fold: fold, after: after, before: before }); },
  linkFolder: function (me, req, a) { return linkDo_(me.account, me.kind, me.device, req, 'folder', a); },
  linkUsed: function (me, id) { return linkDo_(me.account, me.kind, me.device, '', 'used', { id: id }); },
  linkIcon: function (me, req, id, png) { return linkDo_(me.account, me.kind, me.device, req, 'icon', { id: id, png: png }); },
  linkIcons: function (me, ids) { return linkIcons_(me.account, ids); },

  /* ---- 메모 (Notes.js): the account's notes; every change names a request id ---- */
  notes: function (me) { return notesView_(me.account); },
  noteAdd: function (me, req, text, due, id, k, pin, c) { return noteDo_(me.account, me.device, req, 'add', { text: text, due: due, id: id, k: k, pin: pin, c: c }); },
  noteSet: function (me, req, id, patch) { patch = patch && typeof patch === 'object' ? patch : {}; patch.id = id; return noteDo_(me.account, me.device, req, 'set', patch); },
  noteDel: function (me, req, id) { return noteDo_(me.account, me.device, req, 'del', { id: id }); },
  noteArc: function (me) { return notesArcView_(me.account); },
  noteImport: function (me, req, list) { return noteDo_(me.account, me.device, req, 'import', { list: list }); },

  /* ---- 달력 (Cal.js): the account's events; every change names a request id; `wait` carries only the seq ---- */
  calList: function (me, from, to) { return calView_(me.account, from, to); },
  calOne: function (me, id) { return calOne_(me.account, id); },
  calAdd: function (me, req, ev) { return calDo_(me.account, me.device, req, 'add', ev); },
  calSet: function (me, req, id, patch) { patch = patch && typeof patch === 'object' ? patch : {}; patch.id = id; return calDo_(me.account, me.device, req, 'set', patch); },
  calDel: function (me, req, id, day) { return calDo_(me.account, me.device, req, 'del', { id: id, day: day }); },
  calParse: function (me, text, tz, base) { return calParse_(me.account, { text: text, tz: tz, base: base }); },
  calSync: function (me, req, mode, tz) { return calDo_(me.account, me.device, req, 'sync', { tz: tz }); },   // only an old build calls it (its Google switch): the mode is ignored
  /* ---- 알람 (Alarms.js): every change is one object with a request id ---- */
  clock: function (me) { return clockView_(me.account); },
  clockSet: function (me, a) { return clockSet_(me.account, me.device, a); },
  alarms: function (me) { return alarmsView_(me.account); },
  alarmParse: function (me, a) { return alarmPreview_(me.account, a); },
  alarmToneBegin: function (me, a) { return toneBegin_(me.account, a); },
  alarmToneFinish: function (me, a) { return toneFinish_(me.account, a); },
  alarmToneGet: function (me, a) { return toneGet_(me.account, a); },
  alarmToneList: function (me) { return toneList_(me.account); },
  alarmTrailPut: function (me, a) { return trailPut_(me, a); },
  alarmTrail: function (me, a) { return trailGet_(me.account, a); },
  alarmAdd: function (me, a) { return alarmDo_(me.account, me.device, 'add', a); },
  alarmSet: function (me, a) { return alarmDo_(me.account, me.device, 'set', a); },
  alarmDel: function (me, a) { return alarmDo_(me.account, me.device, 'del', a); },
  alarmDone: function (me, a) { return alarmDo_(me.account, me.device, 'done', a); },
  alarmOff: function (me, a) { return alarmDo_(me.account, me.device, 'off', a); },
  noteDraft: function (me, k, text) { return noteDraftSet_(me.account, me.device, k, text); },

  /* ---- 아이몬 플러스 (Plus.js): time granted by the owner, signed like `grant` ---- */
  plusGrant: function (me, email, days, note, ts, sig) { return plusGrant_(email, days, note, ts, sig); },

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
      url: loginUrl_() + '?n=' + nonce + '&k=' + kind + '&d=' + encodeURIComponent(name) + '&hl=' + LANG_NOW_ };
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
      var aid = accountForGoogle_(email, L.f);
      L.st = 1; L.a = aid; L.e = email;
      loginPut_(nonce, L);
      return { email: email };
    });
  },

  /* the device that started the sign-in waits (<= 25 s per call) for it; then it gets a key in that account */
  loginPoll: function (me, nonce, ms) {
    var end = Date.now() + Math.max(0, Math.min(Number(ms) || 0, A.WAIT_MAX));
    var L = loginGet_(nonce);
    while (L && L.st !== 1 && Date.now() + A.LOGIN_STEP <= end) { Utilities.sleep(A.LOGIN_STEP); L = loginGet_(nonce); }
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
      email: acct.email || '', exp: Number(pres.exp) || 0, coins: coinsNow_(me.account), aimon: activePet_(me.account),
      relay: relaySecret_(me.account),
      devices: Object.keys(acct.devs).map(function (id) {
        var d = acct.devs[id], m = read_(docKey_(me.account, 'm-' + devPath_(id))), b = m && m.value && m.value.bat;
        /* online: the device called lately (a phone with its screen off does not); bat: its battery {p, c} when it published one (module 폰 배터리) */
        return { device: id, kind: d.kind, name: d.name, seen: d.s || 0, me: id === me.device, online: online_(id, Date.now()),
          bat: b && typeof b === 'object' ? { p: Number(b.p) || 0, c: b.c ? 1 : 0 } : null };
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
    if (path === 'catalog') return { seq: CATALOG_.ver, value: catalogLocal_(), at: 0, by: 'server' };
    if (path === 'social') throw new Error('invalid_argument: social names other accounts');
    if (path === 'cal') throw new Error('invalid_argument: the calendar is read with calList');
    var d = read_(docKey_(me.account, path));
    return d ? { seq: d.seq, value: d.value, at: d.at, by: d.by } : { seq: 0, value: null };
  },

  /* stores a document (null deletes it); with baseSeq only if nobody wrote it since, else stored: false and the
     current one */
  put: function (me, path, value, baseSeq) {
    path = checkPath_(path);
    if (path === 'presence') throw new Error('invalid_argument: presence changes through claim / send / renew');
    if (path === 'stats' || path === 'pvp') throw new Error('invalid_argument: stats and pvp change through allocate and the shop');
    if (SERVER_DOCS_[path]) throw new Error('invalid_argument: ' + path + ' is written by the server only (shop, buy)');
    var text = JSON.stringify(value === undefined ? null : value);
    if (text.length > A.DOC_MAX) throw new Error('invalid_argument: a document is at most 8,000 characters');
    return locked_(function () {
      var cur = read_(docKey_(me.account, path));
      if (baseSeq !== undefined && baseSeq !== null && Number(baseSeq) !== Number(cur ? cur.seq : 0))
        return { stored: false, seq: cur ? cur.seq : 0, value: cur ? cur.value : null, at: cur ? cur.at : 0, by: cur ? cur.by : null };
      var val = JSON.parse(text);
      if (path === 'slots') {   // a build from before 30 slots writes 1-9 only: it must not wipe 10-30; the shortcuts live in Links.js, `slots` is their view for the builds that do not know that
        val = slotsKeepHigh_(cur, slotsKeep_(cur, val), limits_(me.account).slots);
        var lk = linksFromSlotsPut_(me.account, me.device, cur, val, baseSeq === undefined || baseSeq === null);
        val = lk.value;
        if (lk.seq) return { stored: true, seq: lk.seq, value: val, at: Date.now(), by: me.device };   // written with the links, one seq
      }
      if (path === 'pet') val = petKeep_(cur, val, me.account);   // a PC from before a key was added writes the document without it: the stored value stays
      if (path === 'modules') val = modulesKeep_(cur, val);   // a build from before 일정 알림 / 날씨 기분 must not wipe their keys
      /* 알람 off would silence a locked 잠결 끄기 방지 alarm: the switch stays on, the rest is stored (not `stored: false`, which a device
         answers by sending the same again at once) */
      var guarded = path === 'modules' && val && val.alarm === 0 && !(cur && cur.value && cur.value.alarm === 0) && alarmAnyLocked_(me.account);
      if (guarded) val.alarm = 1;
      var n = bump_(me.account);
      var doc = { seq: n, value: val, at: Date.now(), by: me.device };
      write_(docKey_(me.account, path), doc);
      var out = { stored: true, seq: n, value: doc.value, at: doc.at, by: doc.by };
      if (guarded) out.reason = 'guard';
      return out;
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
      if (k.indexOf(prefix) !== 0 || k === prefix + 'presence' || k === prefix + 'social') return;
      var name = k.slice(prefix.length);
      if (/^licon:/.test(name)) return;   // an icon is fetched by `linkIcons`, never pushed
      var head = /^\{"seq":(\d+)[,}]/.exec(all[k]);   // every document is written {seq, value, at, by}: the number is read from the start of the text, a large one is not parsed
      if (head && Number(head[1]) <= since) return;
      if (head && WAIT_SEQ_ONLY_.test(name)) { docs[name] = { seq: Number(head[1]) }; return; }
      var d = JSON.parse(all[k]);
      if (d.seq > since) docs[name] = WAIT_SEQ_ONLY_.test(name) ? { seq: d.seq } : { seq: d.seq, value: d.value, at: d.at, by: d.by };   // links*, cal, clock: only that they moved; the client asks with `since`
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
      // 소환 해제 (`away`, API_.dismiss): no device takes her by itself, whatever the reason; only `summon` does
      if (d.away) return null;
      var acct = read_('a:' + me.account);
      // `wake` (a phone screen turning on) takes her only from nobody: no owner, a parked one or a lapsed lease
      // (Kim 2026-12-02: "as soon as the pc goes sleep and i turn on the mobile screen, aimon transfers")
      if (reason === 'wake' && d.owner && d.owner !== me.device && !d.parked && Number(d.lease) > now) return null;
      if (!handTo_(d, now, acct, me.device, reason)) { d.lease = now + A.LEASE; d.parked = false; }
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
      if (to !== me.device && !online_(to, now)) throw new Error('offline: ' + acct.devs[to].name + ' is not running now');
      return handTo_(d, now, acct, to, 'summon') ? d : null;
    });
  },

  /* the holder is going away (PC sleep, lock or display off; phone screen off): it hid her and gives up its lease
     now, so the next device that wakes takes her at once instead of waiting up to a minute for the lease to run out.
     She stays this device's (owner) until another claims her; claiming again here takes the lease back. */
  park: function (me, stateJson, shownMs) {
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device) return null;
      credit_(d, shownMs, now);
      if (st.set) d.state = st.value;
      d.lease = now;
      d.parked = true;
      return d;
    });
  },

  /* 소환 해제 (Kim 2026-12-08: "add option for desummoning aimon. when desummon, summoning icon appears just like when
     aimon move to another device"): the device showing her sends her away. Nobody holds her (`owner` null, `away` true)
     and no device takes her by itself (`claim` answers the document unchanged while `away`), so every device of the
     account shows its summon icon until a 소환 (`summon`, device or web page; handTo_ ends `away`) brings her to one.
     Only the holder may: she is on its screen, and it reports her state and lit time as a park does. */
  dismiss: function (me, stateJson, shownMs) {
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device) return null;
      credit_(d, shownMs, now);
      if (st.set) d.state = st.value;
      d.owner = null; d.kind = null; d.name = '';
      d.seq = (Number(d.seq) || 0) + 1; d.reason = 'dismiss'; d.at = now;
      d.lease = 0; d.parked = false; d.ownAt = 0;
      d.from = null; d.fromLease = 0; d.released = false;   // the holder hides her as it asks: nobody is waited for
      d.away = true;
      delete d.parcel;
      return d;
    });
  },

  /* A bubble button dragged to another place on a PC or a phone (2026-12-08; Kim: "let users can change button position
     using drag, just like shortcuts except quit aimon and aimon menu"): button `id` goes just before button `ref` (just
     after it with `after`), in the layout as it is stored now, so a 말풍선 구성 change made meanwhile on the web page or
     another device stays; hidden buttons, letters and the quick row are kept. 아이몬 메뉴 and 아이몬 종료 are not buttons
     of the layout (always the last two). Answers {bubble: the layout text}; the change reaches every device as any `pet`
     change does. */
  bubbleMove: function (me, id, ref, after) {
    var ids = BUBBLE_ITEMS_.filter(function (x) { return x !== 'quick'; });
    id = String(id || ''); ref = String(ref || '');
    if (ids.indexOf(id) < 0 || ids.indexOf(ref) < 0 || id === ref) throw new Error('invalid_argument: bad bubble move');
    return locked_(function () {
      var cur = read_(docKey_(me.account, 'pet')), val = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
      var was = typeof val.bubble === 'string' ? val.bubble : '', st = bubbleParse_(was);
      st.order.splice(st.order.indexOf(id), 1);
      st.order.splice(st.order.indexOf(ref) + (after ? 1 : 0), 0, id);
      var text = bubbleLayout_(bubbleText_(st));
      if (text !== was) {
        val.bubble = text;
        val.by = me.device;
        write_(docKey_(me.account, 'pet'), { seq: bump_(me.account), value: val, at: Date.now(), by: me.device });
      }
      return { bubble: text };
    });
  },

  /* A bubble button's letter set in the bubble itself on a PC (2026-12-12; Kim: "i want to set shortcut of a button in
     bubble chat directly, along with editing through aimon menu"): button `id` (a button of BUBBLE_ITEMS_ other than
     `quick`, or `web` = 아이몬 메뉴) gets the letter `key` (one lowercase a-z; '' takes its letter away) in the layout as it
     is stored now, the same store 말풍선 구성 on the web page edits; a letter another button had goes to this one (a letter
     belongs to one button), the order, hidden buttons and the quick row stay. 아이몬 종료 has no letter. Answers
     {bubble: the layout text} like bubbleMove. */
  bubbleKey: function (me, id, key) {
    var ids = BUBBLE_ITEMS_.filter(function (x) { return x !== 'quick'; }).concat(['web']);
    id = String(id || ''); key = String(key == null ? '' : key);
    if (ids.indexOf(id) < 0 || (key !== '' && !/^[a-z]$/.test(key))) throw new Error('invalid_argument: bad bubble key');
    return locked_(function () {
      var cur = read_(docKey_(me.account, 'pet')), val = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
      var was = typeof val.bubble === 'string' ? val.bubble : '', st = bubbleParse_(was);
      if (key) Object.keys(st.keys).forEach(function (k) { if (st.keys[k] === key) delete st.keys[k]; });
      if (key) st.keys[id] = key; else delete st.keys[id];
      var text = bubbleLayout_(bubbleText_(st));
      if (text !== was) {
        val.bubble = text;
        val.by = me.device;
        write_(docKey_(me.account, 'pet'), { seq: bump_(me.account), value: val, at: Date.now(), by: me.device });
      }
      return { bubble: text };
    });
  },

  /* the device that showed her before (`from`) hid her on its screen: the new holder may show her now */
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
      if (d.owner !== me.device) return null;
      var acct = read_('a:' + me.account);
      // the last one of that kind if it runs, else another of that kind that runs (a PC that left or a second copy
      // of a PC took her into nowhere), else the last one as before (a phone with its screen off takes her on wake)
      var running = Object.keys(acct.devs).filter(function (id) {
        return id !== me.device && acct.devs[id].kind === toKind && online_(id, now);
      });
      if (running.length && running.indexOf(to) < 0) to = running[0];
      if (!to || to === me.device) return null;
      if (!acct.devs[to]) return null;   // that device left the account
      credit_(d, shownMs, now);
      handTo_(d, now, acct, to, 'send');
      if (st.set) d.state = st.value;
      return d;
    });
  },

  /* a one-time code (2 minutes) that opens the web page signed in to this account: <page>#c=<code>; `web` = the page
     on its own host (clients since 2026-12-03 open it), `url` = the old Apps Script page (older clients only accept it) */
  webCode: function (me) {
    var code = random_();
    cache_().put('wc:' + hash_(code), JSON.stringify({ a: me.account, d: me.device }), Math.ceil(A.WEB_CODE_TTL / 1000));
    return { code: code, url: A.WEB_URL + '#c=' + code, web: A.WEB_PAGE + '#c=' + code, expires: Date.now() + A.WEB_CODE_TTL };
  },

  /* the holder keeps the pet: a new lease and the current state; refused for anyone else or a stale seq */
  /* shownMs: how long the holder showed her on a lit screen since its last report; credited up to the time that
     really passed, so exp is at most 1 per minute whatever a client sends */
  renew: function (me, seq, stateJson, shownMs) {
    var st = state_(stateJson);
    var out = presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device || Number(seq) !== Number(d.seq) || d.parked) return null;
      credit_(d, shownMs, now);
      d.lease = now + A.LEASE;
      if (st.set) d.state = st.value;
      return d;
    });
    return out;
  },

  presence: function (me) { return presenceOut_(presence_(me.account), Date.now()); },

  /* ---- the shop (section "shop" below): read it, buy, and spend stat points ---- */

  shop: function (me) { return shop_(me.account, me.device); },

  /* item id, request id (8-64 of A-Z a-z 0-9 _ -, new for every purchase the user starts; a repeat is answered
     with `repeat` and not charged again), price the user saw (refused when it changed), opts {name} for an egg or
     {pet, name} for the rename item */
  buy: function (me, item, req, price, opts) { return buy_(me.account, me.device, item, req, price, opts); },

  allocate: function (me, stat, n) { allocate_(me.account, stat, n, me.device); return points_(me.account); },

  /* the Aimons this account owns, the active one, and (admin) each line's forms */
  aimons: function (me) { return aimonsView_(me.account); },

  /* switch the active pet; returns the aimons view */
  select: function (me, id) { return selectAimon_(me.account, id, me.device); },

  /* the first name of a pet that was never named (free); a later change is the shop's rename item */
  name: function (me, id, name) { return nameAimon_(me.account, id, name, me.device); },

  /* a meal (costs one 밥 of the account's stock; counts toward a degenerated pet's recovery); id = a pet, empty = the
     active one; answers {fed, text, recovered, food, pet, aimons} */
  feed: function (me, id) { return feedPet_(me.account, me.device, id); },

  /* a PvP battle for pet id (empty = the active one) against a sparring partner, decided only on the server
     (server/Pvp.js battle_, server/Battle.js); req = a new request id per battle (8-64 of A-Z a-z 0-9 _ -), a repeat
     is answered from the stored battle; claims must be empty. Answers {result, won, rating, ratingDelta, coins,
     degenerated, text, pet, pvp} */
  battle: function (me, id, req, claims) { return battle_(me.account, me.device, id, req, claims); },

  /* admin: set (or with null/'' clear) a pet's fixed form */
  adminSet: function (me, id, form) { return adminSet_(me.account, id, form, me.device); },

  /* admin: add a pet of a line with a fixed form (or an egg), make it active, free; optional name */
  adminAdd: function (me, line, form, name) { return adminAdd_(me.account, line, form, me.device, name); },

  /* support and tests: coins (may be negative, never below 0) and exp for the account of `email`, signed by the
     owner with the sign-in secret: HMAC-SHA256(secret, the lines grant, email, coins, exp, note, ts) */
  grant: function (me, email, coins, exp, note, ts, sig) { return grant_(email, coins, exp, note, ts, sig); }
};

/* ------------------------------------------------------------------ shop
 *
 * Coins are a soft currency that only this server writes (docs/SERVER.md "Shop", docs/SPECIES.md 9).
 *   earned   1 coin per A.COIN_EXP exp the pet earned on a lit screen (6 an hour). Converted when the account's shop
 *            is read or something is bought: one `play` ledger entry per visit, not one a minute. Existing exp counts
 *            (a new wallet starts at exp 0). PvP results add PVP_COINS_ once matches exist (pvpCoins_).
 *   spent    buy: the item's checks, the price and the effect are decided and written together under the script
 *            lock, in one setProperties call (commit_); a refused purchase writes nothing.
 *   granted  grant: signed by the owner (support, compensation, tests).
 *   paid     off (A.PAID_ON); paidCredit_ is the one place a verified payment would add coins.
 * Every change is a numbered ledger entry {n, at, kind, delta, bal, ...}; the account keeps the last A.LEDGER_KEEP
 * (Script Properties are small; the formal service keeps all of them). Clients and the web page only ask: put
 * refuses wallet, ledger, inventory and catalog, and stats change only through allocate and the shop. */

/* achv, tour and inbox belonged to the removed achievements, tour and friends (2026-12-04): no client writes them */
var SERVER_DOCS_ = { wallet: 1, ledger: 1, inventory: 1, catalog: 1, aimons: 1, reports: 1, achv: 1, tour: 1, social: 1, inbox: 1, parcels: 1,
                     notes: 1, notedraft: 1, notesarc: 1, alarms: 1, days: 1, plus: 1,
                     'links:0': 1, 'links:1': 1, 'links:2': 1, 'links:3': 1, 'links:4': 1, 'links:5': 1, 'links:6': 1, 'links:7': 1, 'links:8': 1, 'links:9': 1,
                     'links:a': 1, 'links:b': 1, 'links:c': 1, 'links:d': 1, 'links:e': 1, 'links:f': 1, linkmeta: 1, linkuse: 1, cal: 1, clock: 1 };   // links*, linkmeta, linkuse, cal, clock: server-only (Links.js, Cal.js, the clock) and never sent by `wait` with their value (WAIT_SEQ_ONLY_); notes: noteAdd / noteSet / noteDel (Notes.js); plus: the server only; days: the removed 오늘의 기록

/* The Aimons a player owns (docs/SPECIES.md 3, 4.1): a starter Nyamo for every account plus pets bought as eggs in the
   shop, and the admin's own additions. Data lives in assets/species/<line>/species.json; this table is only the
   stages 0-2 the screen uses (form ids are global). */
var LINES_ = {
  nyamo: { name: '냐모', stages: [{ id: 'nyamo-egg', name: '냐모 알' }, { id: 'nyamong', name: '냐몽' }, { id: 'nyamo', name: '냐모' }] },
  dambi: { name: '담비', stages: [{ id: 'dambi-egg', name: '담비 알' }, { id: 'damkong', name: '담콩' }, { id: 'dambi', name: '담비' }] },
  porong: { name: '포롱', stages: [{ id: 'porong-egg', name: '포롱 알' }, { id: 'pokong', name: '포콩' }, { id: 'porong', name: '포롱' }] },
  cogi: { name: '코기', stages: [{ id: 'cogi-egg', name: '코기 알' }, { id: 'kokong', name: '코콩' }, { id: 'cogi', name: '코기' }] }
};
var AIMON_STAGE_NAMES_ = ['알', '아기', '파트너'];

/* The price list. It lives in this file so a price change is a reviewed commit, deployed with the server; `get
   catalog` and `shop` serve it. kind: instant (the effect happens at purchase, EFFECTS_) or timed (planned: kept in
   the inventory until `hours` pass). on: false = shown as coming, never sold. */
var CATALOG_ = {
  ver: 6,   // 6: the bubble themes (theme-*) next to the eggs of Porong and Cogi
  currency: '코인',
  items: [
    { id: 'respec', name: '능력치 초기화', price: 30, kind: 'instant', on: true,
      desc: '나눠 준 능력치 포인트를 모두 돌려받아요. 처음부터 다시 나눌 수 있어요.' },
    { id: 'rename', name: '이름 변경권', price: 20, kind: 'instant', on: true, needs: 'pet-name',
      desc: '아이몬 한 마리의 이름을 바꿔요. 산 즉시 바로 적용돼요.' },
    { id: 'egg-dambi', name: '담비 알', price: 60, kind: 'egg', line: 'dambi', on: true,
      desc: '새 아이몬 담비를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 담비로 자라요.' },
    { id: 'egg-nyamo', name: '냐모 알', price: 60, kind: 'egg', line: 'nyamo', on: true,
      desc: '새 아이몬 냐모를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 냐모로 자라요.' },
    // Porong and Cogi (2026-12-04): listed, on sale once the partner's pack ships (assets/species/packs.list); until
    // then a bought egg would show Nyamo, the fallback for a line with no pack (docs/SPECIES.md 8).
    { id: 'egg-porong', name: '포롱 알', price: 60, kind: 'egg', line: 'porong', on: false, soon: '그림이 완성되면 판매해요',
      desc: '새 아이몬 포롱을 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 포롱으로 자라요.' },
    { id: 'egg-cogi', name: '코기 알', price: 60, kind: 'egg', line: 'cogi', on: false, soon: '그림이 완성되면 판매해요',
      desc: '새 아이몬 코기를 알부터 키워요. 30분 화면에 켜 두면 부화하고, 레벨 5에 코기로 자라요.' },
    // Food (2026-12-04): kept in the inventory (inventory.items.food), eaten through `feed` (server/Pvp.js feedPet_).
    { id: 'food', name: '밥', price: 3, kind: 'food', on: true,
      desc: '아이몬에게 밥을 한 번 줘요. 조금 자라고 친해져요. 배틀에서 큰 진화로 아기가 됐다면 밥 3번과 4시간 휴식이면 원래대로 돌아와요. 20개까지 가질 수 있어요.' },
    // Bubble themes (colours only, no art; THEMES_): kept for good as items['theme-<id>'] = 1 in the inventory; the chosen
    // one is the pet setting `theme` (petValue_). 기본 is free and always owned.
    { id: 'theme-night', name: '말풍선 테마: 밤하늘', price: 40, kind: 'theme', theme: 'night', on: true,
      desc: '말풍선과 카드가 깊은 남색 밤하늘 빛이 돼요. 산 뒤 설정에서 골라요.' },
    { id: 'theme-sakura', name: '말풍선 테마: 벚꽃', price: 40, kind: 'theme', theme: 'sakura', on: true,
      desc: '말풍선과 카드가 연분홍 벚꽃 빛이 돼요. 산 뒤 설정에서 골라요.' },
    { id: 'theme-mint', name: '말풍선 테마: 민트', price: 30, kind: 'theme', theme: 'mint', on: true,
      desc: '말풍선과 카드가 시원한 민트 빛이 돼요. 산 뒤 설정에서 골라요.' },
    { id: 'theme-mono', name: '말풍선 테마: 모노', price: 30, kind: 'theme', theme: 'mono', on: true,
      desc: '말풍선과 카드가 흑백 모노톤이 돼요. 산 뒤 설정에서 골라요.' },
    // Kim 2026-12-01: an item that keeps a battle form (evo3+) on the screen. Design: docs/SPECIES.md 4.2 and 9 (the
    // server keeps display {form, until} in the pet's state; battle forms then need their life clips).
    { id: 'battle-form', name: '배틀 모습 유지', price: null, kind: 'timed', hours: 24, on: false,
      desc: '배틀에서 진화한 모습(3단계 이상)을 24시간 동안 화면에 보여 줘요.', soon: '배틀이 열리면 판매해요' }
  ]
};

/* 확률형 아이템 (Korean law: 게임산업진흥에 관한 법률 제33조 제2항, 시행령 제19조의2, in force 2024-03-22): every paid item whose
   kind or effect is decided by chance must show the probability of each outcome. An item like that carries `odds`, a list of
   {label, pct} whose pct add up to 100; the shop page shows it as a table under the item (docs/SERVER.md "Shop"). No item is
   random today (an egg's line is fixed). tools/notes_test.mjs fails when an item with a random effect (a `random: true` flag, or
   a random call in its check or apply) has no odds, or odds that do not add up. */

/* what an item checks (a reason it cannot be bought now, or '') and does (documents to write). An instant item applies
   at purchase; an egg (kind 'egg') adds a new pet in the `aimons` document and makes it active. */
var EFFECTS_ = {
  respec: {
    check: function (aid, opts) { return statSpent_(docValue_(aid, 'stats')) > 0 ? '' : '되돌릴 능력치가 없어요'; },
    apply: function (aid, docs, opts) { docs.stats = { str: 0, agi: 0, int: 0, vit: 0 }; }
  },
  /* opts undefined = the shop listing (only: is there a pet); a purchase passes {pet, name} */
  rename: {
    check: function (aid, opts) {
      var doc = aimonsOf_(aid);
      if (opts === undefined || opts === null) return doc.list.length ? '' : '아이몬이 없어요';
      var p = findPet_(doc, opts.pet);
      if (!opts.pet) return '바꿀 아이몬을 골라 주세요';
      if (!p) return '그런 아이몬이 없어요';
      var nm;
      try { nm = petName_(opts.name); } catch (e) { return String(e.message).replace(/^invalid_argument: /, ''); }
      if (nm === petDisplay_(aid, p)) return '지금 이름과 같아요';
      return '';
    },
    apply: function (aid, docs, opts) {
      var doc = aimonsOf_(aid), p = findPet_(doc, opts.pet);
      p.name = petName_(opts.name);
      p.named = true;
      docs.aimons = doc;
    }
  },
  /* food goes to the stock; the meal itself is feedPet_ */
  food: {
    check: function (aid, opts) { return foodCount_(aid) >= PVP_.FOOD_MAX ? '밥은 ' + PVP_.FOOD_MAX + '개까지 가질 수 있어요' : ''; },
    apply: function (aid, docs, opts) {
      var items = JSON.parse(JSON.stringify(((docValue_(aid, 'inventory') || {}).items) || {}));
      items.food = foodCount_(aid) + 1;
      docs.inventory = { items: items };
    }
  },
  'egg-nyamo': eggEffect_('nyamo'),
  'egg-dambi': eggEffect_('dambi'),
  'theme-night': themeEffect_('night'),
  'theme-sakura': themeEffect_('sakura'),
  'theme-mint': themeEffect_('mint'),
  'theme-mono': themeEffect_('mono'),
  'egg-porong': eggEffect_('porong'),
  'egg-cogi': eggEffect_('cogi')
};

/* a bubble theme goes into the inventory for good (items['theme-<id>'] = 1); buying it twice is refused */
function themeEffect_(id) {
  return {
    check: function (aid, opts) { return themeOwned_(aid, id) ? '이미 가지고 있는 테마예요' : ''; },
    apply: function (aid, docs, opts) {
      var items = JSON.parse(JSON.stringify(((docValue_(aid, 'inventory') || {}).items) || {}));
      items['theme-' + id] = 1;
      docs.inventory = { items: items };
    }
  };
}

/* the bubble themes (colours only; PC secretary.c, phone PetBubble.java, web page): 기본 is free, the rest are bought */
var THEMES_ = ['default', 'night', 'sakura', 'mint', 'mono'];

function themeOwned_(aid, id) {
  return id === 'default' || (THEMES_.indexOf(id) > 0 && Number((((docValue_(aid, 'inventory') || {}).items) || {})['theme-' + id]) === 1);
}

/* a shop egg: add a stage-0 pet of `line`, make it active (docs/SPECIES.md 3, 4.1) */
function eggEffect_(line) {
  return {
    check: function (aid, opts) {
      if (aimonsOf_(aid).list.length >= A.AIMON_MAX) return '아이몬은 최대 ' + A.AIMON_MAX + '마리까지 키울 수 있어요';
      if (opts && opts.name !== undefined && opts.name !== null && String(opts.name).trim() !== '') {
        try { petName_(opts.name); } catch (e) { return String(e.message).replace(/^invalid_argument: /, ''); }
      }
      return '';
    },
    apply: function (aid, docs, opts) {
      var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0;
      var p = { id: 'a' + (Number(doc.n) + 1), line: line, start: 0, bank: 0, since: null, born: Date.now() };
      if (opts && opts.name !== undefined && opts.name !== null && String(opts.name).trim() !== '') { p.name = petName_(opts.name); p.named = true; }
      doc.n = Number(doc.n) + 1;
      doc.list.push(p);
      setActive_(doc, p.id, presExp);
      docs.aimons = doc;
    }
  };
}

var PVP_COINS_ = { win: 5, loss: 1, daily: 10 };   // per match, for at most `daily` matches a day (Korea time)

function docValue_(aid, path) { var d = read_(docKey_(aid, path)); return d ? d.value : null; }

/* the price list in the request's language (the table above stays the Korean source) */
function catalogLocal_() {
  var c = JSON.parse(JSON.stringify(CATALOG_));
  c.currency = T_('shop.currency');
  c.items.forEach(function (it) {
    it.name = Tor_('shop.' + it.id + '.name', it.name);
    it.desc = Tor_('shop.' + it.id + '.desc', it.desc);
    if (it.soon) it.soon = Tor_('shop.' + it.id + '.soon', it.soon);
    if (it.odds) it.odds = it.odds.map(function (o, i) { return { label: Tor_('shop.' + it.id + '.odds.' + i, o.label), pct: o.pct }; });
  });
  return c;
}

function catalogItem_(id) {
  for (var i = 0; i < CATALOG_.items.length; i++) if (CATALOG_.items[i].id === id) return CATALOG_.items[i];
  return null;
}

/* the stat names in the request's language ({str, agi, int, vit}) */
function statNames_() {
  var o = {};
  Object.keys(A.STATS).forEach(function (k) { o[k] = T_('stat.' + k); });
  return o;
}

function statSpent_(v) {
  var s = 0;
  Object.keys(A.STATS).forEach(function (k) { s += Math.max(0, Number(v && v[k]) || 0); });
  return s;
}

/* ---- the Aimons a player owns (docs/SPECIES.md 3, 4.1) ----
 * The `aimons` document {active, n, list: [{id, line, start, bank, since, born, fixed}]}: every pet the account has, one
 * active. `start` = the stage it began at (a bought egg is 0), `bank` = exp earned while it was active before, `since` =
 * presence exp when it became active (null while not active), `fixed` = a form id the admin set (then the stage is that
 * form's). An account without a document has one Nyamo at stage 2 with exp = the account's presence exp, so every
 * existing account keeps its pet. The default is never written until something changes. */

/* the stored document, or the default one (never written) */
function aimonsOf_(aid) {
  var doc = docValue_(aid, 'aimons');
  if (doc && Array.isArray(doc.list) && doc.list.length) return doc;
  var acct = read_('a:' + aid);
  return { active: 'a1', n: 1, list: [{ id: 'a1', line: 'nyamo', start: 2, bank: 0, since: 0, born: (acct && acct.c) || Date.now() }] };
}

/* a pet's name: 1-12 characters (code points), one space between words, no control characters */
function petName_(s) {
  s = String(s === undefined || s === null ? '' : s);
  if (/[\u0000-\u001f\u007f-\u009f]/.test(s)) throw new Error('invalid_argument: 이름은 1~12자로 지어 주세요');
  s = s.trim().replace(/\s+/g, ' ');
  var n = Array.from(s).length;
  if (n < 1 || n > 12) throw new Error('invalid_argument: 이름은 1~12자로 지어 주세요');
  return s;
}

function findPet_(doc, id) {
  var found = null;
  doc.list.forEach(function (x) { if (x.id === String(id || '')) found = x; });
  return found;
}

/* the name the pet is shown by: its own name, else its current form's, else its line's */
function petDisplay_(aid, p) {
  return petView_(p, Number(presence_(aid).exp) || 0, Date.now()).displayName;
}

/* names in the request's language (the table above has the Korean ones; I18n.js the rest) */
function lineName_(line) { var L = LINES_[String(line || '')]; return L ? Tor_('line.' + line, L.name) : String(line || ''); }
function formName_(f) { return Tor_('form.' + f.id, f.name || f.id); }

function lineOf_(line) { return LINES_[String(line || '')] || null; }

/* a form of a line's stages 0-2, or null */
function stageForm_(line, stage) {
  var L = lineOf_(line);
  return L && L.stages[stage] ? L.stages[stage] : null;
}

/* which stage a form id is, in its line's stages 0-2 (-1 if not there) */
function formStage_(line, form) {
  var L = lineOf_(line);
  if (!L) return -1;
  for (var i = 0; i < L.stages.length; i++) if (L.stages[i].id === form) return i;
  return -1;
}

/* the pet's own exp: its bank plus the presence exp it earned while active */
function petExp_(p, presExp) {
  var active = p.since !== null && p.since !== undefined;
  return (Number(p.bank) || 0) + (active ? Math.max(0, (Number(presExp) || 0) - (Number(p.since) || 0)) : 0);
}

/* the pet's stage: the admin's fixed form's stage if set, else the one its own exp reached (docs/SPECIES.md 3) */
function petStage_(p, ownExp) {
  if (p.fixed) {
    var fs = formStage_(p.line, p.fixed);
    if (fs >= 0) return fs;
  }
  var start = Number(p.start) || 0;
  var s = 0;
  if (ownExp >= A.AIMON_HATCH) s = 1;
  if (ownExp >= A.AIMON_HATCH && level_(ownExp).level >= A.AIMON_EVO) s = 2;
  return Math.max(start, s);
}

/* 배고픔 (mood only: never exp, stats, PvP or evolution): 24 hours without a meal; she was last fed at fedAt (feedPet_),
   before her first meal she counts from her birth. An egg does not eat. */
var HUNGER_MS_ = 24 * 3600 * 1000;
function hungryNow_(p, stage, now) {
  if (stage === 0) return false;
  var last = Number(p.fedAt) || Number(p.born) || 0;
  return !!last && now - last >= HUNGER_MS_;
}

/* one pet as the view shows it (an egg also carries its minutes left to hatch) */
function petView_(p, presExp, now) {
  var own = petExp_(p, presExp), nat = petStage_(p, own), lv = level_(own);
  // a degenerated partner shows her line's baby (server/Pvp.js) until she has eaten and rested
  var deg = nat >= 2 ? degenOf_(p, now) : null, stage = deg ? 1 : nat, form = stageForm_(p.line, stage);
  var o = {
    id: p.id, line: p.line, lineName: lineName_(p.line),
    form: form ? form.id : '', formName: form ? formName_(form) : '', stage: stage, stageName: AIMON_STAGE_NAMES_[stage] ? T_('stage.' + stage) : '',
    exp: own, level: lv.level, into: lv.into, need: lv.need, name: p.name || ''
  };
  o.displayName = o.name || o.formName || o.lineName;
  if (stage === 0) o.hatchLeft = Math.max(0, Math.ceil((A.AIMON_HATCH - own)));
  if (deg) {
    var nf = stageForm_(p.line, nat);
    o.degen = degenView_(deg, now);
    o.degen.form = nf ? nf.id : '';
    o.degen.formName = nf ? formName_(nf) : '';
  }
  o.fond = fondNow_(p, now);
  o.canFeedAt = (Number(p.fedAt) || 0) + AimonBattle.DEGEN.MEAL_GAP_MS;
  o.fedAt = Number(p.fedAt) || 0;
  o.hungry = hungryNow_(p, stage, now);
  o.meals = Number(p.meals) || 0;
  if (p.fixed) o.fixed = p.fixed;
  var sp = SPECIES_[p.line];
  if (sp && sp.credit) o.credit = String(sp.credit);   // species.json `credit`: the nickname of the player whose idea it was
  return o;
}

/* the whole `aimons` view {active, admin, max, list, lines?}; `lines` (admin only) lists each line's stages 0-2 */
function aimonsView_(aid) {
  var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0, now = Date.now(), admin = isAdmin_(aid);
  var out = { active: doc.active, admin: admin, max: A.AIMON_MAX, food: foodCount_(aid), foodMax: PVP_.FOOD_MAX,
    mealGapMs: AimonBattle.DEGEN.MEAL_GAP_MS, now: now, list: doc.list.map(function (p) { return petView_(p, presExp, now); }) };
  if (admin) {
    out.lines = {};
    Object.keys(LINES_).forEach(function (line) {
      var L = LINES_[line];
      out.lines[line] = { name: lineName_(line), forms: L.stages.map(function (f, i) { return { id: f.id, name: formName_(f), stage: i }; }) };
    });
  }
  return out;
}

/* makes p the active pet of doc (changed in place at the account's presence exp): the old one banks its exp */
function setActive_(doc, id, presExp) {
  if (doc.active === id) return;
  doc.list.forEach(function (p) {
    if (p.id === doc.active) {
      p.bank = petExp_(p, presExp);
      p.since = null;
    }
  });
  var next = null;
  doc.list.forEach(function (p) { if (p.id === id) next = p; });
  if (!next) return;
  next.since = presExp;
  doc.active = id;
}

/* the active pet's short form ({id, line, form, stage, level, name = its display name}) for whoami and status, or null */
function activePet_(aid) {
  var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0, p = null;
  doc.list.forEach(function (x) { if (x.id === doc.active) p = x; });
  if (!p) return null;
  var v = petView_(p, presExp, Date.now());
  var out = { id: v.id, line: v.line, form: v.form, stage: v.stage, level: v.level, name: v.displayName, exp: v.exp, into: v.into, need: v.need };
  if (v.hungry && petSettings_(aid).hungry === 1) out.hungry = 1;   // 배고픔 is on and she has not eaten for 24 hours: devices show the mood
  if (v.degen) out.degen = 1;   // a baby again until she has eaten and rested (clients may ignore it)
  return out;
}

function isAdmin_(aid) {
  if (typeof ADMIN_HASHES === 'undefined' || !ADMIN_HASHES || !ADMIN_HASHES.length) return false;
  var acct = read_('a:' + aid), email = String((acct && acct.email) || '').trim().toLowerCase();
  return !!email && ADMIN_HASHES.indexOf(hash_(email)) >= 0;
}

/* switches the active pet to `id` (returns the view) */
function selectAimon_(aid, id, by) {
  id = String(id || '');
  return locked_(function () {
    var doc = aimonsOf_(aid), found = false, presExp = Number(presence_(aid).exp) || 0;
    doc.list.forEach(function (p) { if (p.id === id) found = true; });
    if (!found) throw new Error('not_found: 그런 아이몬이 없어요');
    if (doc.active !== id) {
      setActive_(doc, id, presExp);
      commit_(aid, null, [], { aimons: doc }, by);
    }
    return aimonsView_(aid);
  });
}

/* the free first name of a pet that was never named (a later change is the shop's rename item) */
function nameAimon_(aid, id, name, by) {
  id = String(id || '');
  var nm = petName_(name);
  return locked_(function () {
    var doc = aimonsOf_(aid), p = findPet_(doc, id);
    if (!p) throw new Error('not_found: 그런 아이몬이 없어요');
    if (p.name || p.named) throw new Error('invalid_argument: 이름을 바꾸려면 상점의 이름 변경권이 필요해요');
    p.name = nm;
    p.named = true;
    commit_(aid, null, [], { aimons: doc }, by);
    return aimonsView_(aid);
  });
}

/* admin only: set (or clear, with null/'') the fixed form of pet `id`; it must be a stage 0-2 form of its line */
function adminSet_(aid, id, form, by) {
  if (!isAdmin_(aid)) throw new Error('auth: 관리자만 할 수 있어요');
  id = String(id || '');
  form = form === null || form === undefined ? '' : String(form);
  return locked_(function () {
    var doc = aimonsOf_(aid), p = null;
    doc.list.forEach(function (x) { if (x.id === id) p = x; });
    if (!p) throw new Error('not_found: 그런 아이몬이 없어요');
    if (form) {
      if (formStage_(p.line, form) < 0) throw new Error('invalid_argument: 이 아이몬의 모습이 아니에요');
      p.fixed = form;
    } else {
      delete p.fixed;
    }
    commit_(aid, null, [], { aimons: doc }, by);
    return aimonsView_(aid);
  });
}

/* admin only: add a pet of any line, `fixed` = form (or start 0 when empty), make it active, free */
function adminAdd_(aid, line, form, by, name) {
  if (!isAdmin_(aid)) throw new Error('auth: 관리자만 할 수 있어요');
  line = String(line || '');
  name = name === null || name === undefined || String(name).trim() === '' ? '' : petName_(name);
  form = form === null || form === undefined ? '' : String(form);
  if (!lineOf_(line)) throw new Error('invalid_argument: 그런 아이몬 계열이 없어요');
  if (form && formStage_(line, form) < 0) throw new Error('invalid_argument: 그 계열의 모습이 아니에요');
  return locked_(function () {
    var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0, now = Date.now();
    if (doc.list.length >= A.AIMON_MAX) throw new Error('invalid_argument: 아이몬은 최대 ' + A.AIMON_MAX + '마리까지 키울 수 있어요');
    var p = { id: 'a' + (Number(doc.n) + 1), line: line, start: form ? formStage_(line, form) : 0, bank: 0, since: null, born: now };
    if (form) p.fixed = form;
    if (name) { p.name = name; p.named = true; }
    doc.n = Number(doc.n) + 1;
    doc.list.push(p);
    setActive_(doc, p.id, presExp);
    commit_(aid, null, [], { aimons: doc }, by);
    return aimonsView_(aid);
  });
}

/* the account's wallet as stored, with every field (reqs: [request id, item, ledger n] of recent purchases) */
function walletOf_(aid) {
  var w = { coins: 0, paid: 0, n: 0, expPaid: 0, earned: 0, spent: 0, granted: 0, bought: 0, pvpDay: '', pvpN: 0, reqs: [] };
  var v = docValue_(aid, 'wallet') || {};
  Object.keys(w).forEach(function (k) { if (v[k] !== undefined && v[k] !== null) w[k] = v[k]; });
  return w;
}

function playCoins_(w, exp) { return Math.max(0, Math.floor(((Number(exp) || 0) - w.expPaid) / A.COIN_EXP)); }

/* the balance with the play coins not converted yet (no write): whoami and the web page's status */
function coinsNow_(aid) { var w = walletOf_(aid); return w.coins + playCoins_(w, presence_(aid).exp); }

/* a ledger entry: the balance changes by delta now; numbered after the wallet's last one */
function entry_(w, kind, delta, extra) {
  w.coins += delta;
  w.n += 1;
  var e = { n: w.n, at: Date.now(), kind: kind, delta: delta, bal: w.coins };
  Object.keys(extra || {}).forEach(function (k) { if (extra[k] !== undefined && extra[k] !== '') e[k] = extra[k]; });
  return e;
}

/* Under the script lock: writes the wallet (w, null = unchanged), its new ledger entries and the other changed
   documents of the account ({path: value}; presence is stored as it is) in one setProperties call with one new change
   number, so a device's long poll hears of all of them together. */
function commit_(aid, w, entries, docs, by) {
  var now = Date.now(), n = seq_(aid) + 1, batch = {};
  if (entries.length) {
    var stored = (docValue_(aid, 'ledger') || {}).entries || [];
    if (!ledgerAppendOk_(stored, entries)) throw new Error('internal: 코인 기록이 이어지지 않아 저장하지 않았어요');   // append-only
    var list = stored.concat(entries);
    while (list.length > A.LEDGER_KEEP) list.shift();
    docs.ledger = { entries: list };
  }
  if (w) docs.wallet = w;
  Object.keys(docs).forEach(function (p) {
    batch[docKey_(aid, p)] = JSON.stringify(p === 'presence' ? docs[p] : { seq: n, value: docs[p], at: now, by: by });
  });
  batch['q:' + aid] = String(n);
  props_().setProperties(batch);
  delete PENDING_[aid];   // n is past any number bumped earlier in this lock, and the documents are written
  cache_().put('q:' + aid, String(n), 21600);
  return n;
}

/* converts the exp earned since the last visit into coins (wallet w, changed in place) */
function settle_(aid, w, entries) {
  var gain = playCoins_(w, presence_(aid).exp);
  if (!gain) return false;
  var from = w.expPaid;
  w.expPaid += gain * A.COIN_EXP;
  w.earned += gain;
  entries.push(entry_(w, 'play', gain, { note: 'EXP ' + from + '-' + w.expPaid }));
  return true;
}

/* why item `it` cannot be bought now with `coins`, or '' */
function blocked_(aid, it, coins, opts) {
  if (!it.on) return it.soon ? Tor_('shop.' + it.id + '.soon', it.soon) : '아직 팔지 않는 상품이에요';
  var fx = EFFECTS_[it.id], why = fx && fx.check ? fx.check(aid, opts) : '';
  if (why) return why;
  if (coins < it.price) return '코인이 모자라요 (' + it.price + ' 코인 필요, 지금 ' + coins + ' 코인)';
  return '';
}

/* what the shop shows: balance, items with whether each can be bought, the inventory and the last 10 ledger entries */
function shopView_(aid, w) {
  var exp = Number(presence_(aid).exp) || 0, coins = w.coins + playCoins_(w, exp);
  var ledger = (docValue_(aid, 'ledger') || {}).entries || [];
  return {
    now: Date.now(), currency: T_('shop.currency'), catalog: CATALOG_.ver, coins: coins, paid: w.paid,
    coinExp: A.COIN_EXP, nextCoin: A.COIN_EXP - (Math.max(0, exp - w.expPaid) % A.COIN_EXP), paidOpen: A.PAID_ON,
    items: catalogLocal_().items.map(function (loc) {
      var it = catalogItem_(loc.id), o = loc;
      o.why = trKo_(blocked_(aid, it, coins));
      o.can = !o.why;
      return o;
    }),
    inventory: (docValue_(aid, 'inventory') || {}).items || {},
    ledger: ledger.slice(-10).reverse()
  };
}

function shop_(aid, by) {
  var w = walletOf_(aid);
  if (playCoins_(w, presence_(aid).exp) > 0) {
    rateLimit_('coins', aid, by);
    w = locked_(function () {
      ledgerGuard_(aid);
      var x = walletOf_(aid), entries = [];
      if (settle_(aid, x, entries)) commit_(aid, x, entries, {}, by);
      return x;
    });
  }
  return shopView_(aid, w);
}

function buy_(aid, by, itemId, req, price, opts) {
  opts = opts && typeof opts === 'object' ? opts : {};
  itemId = String(itemId || '');
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw new Error('invalid_argument: a purchase needs a request id (8-64 of A-Z a-z 0-9 _ -)');
  var it = catalogItem_(itemId);
  if (!it) throw new Error('not_found: 그런 상품은 없어요');
  rateLimit_('buy', aid, by);
  return locked_(function () {
    ledgerGuard_(aid);
    var w = walletOf_(aid), entries = [], docs = {}, view;
    for (var i = 0; i < w.reqs.length; i++) {
      if (w.reqs[i][0] !== req) continue;   // the same purchase sent again (a double click, a retried request)
      view = shopView_(aid, w);
      view.repeat = true; view.bought = w.reqs[i][1]; view.n = w.reqs[i][2];
      return view;
    }
    if (it.on && price !== undefined && price !== null && price !== '' && Number(price) !== it.price)
      throw new Error('invalid_argument: 가격이 바뀌었어요 (지금 ' + it.price + ' 코인). 다시 확인하세요');
    var why = blocked_(aid, it, w.coins + playCoins_(w, presence_(aid).exp), opts);
    if (why) throw new Error('invalid_argument: ' + why);
    if ((it.kind !== 'instant' && it.kind !== 'egg' && it.kind !== 'food' && it.kind !== 'theme') || !EFFECTS_[it.id]) throw new Error('internal: ' + it.id + ' cannot be delivered yet');
    settle_(aid, w, entries);
    var fromPaid = Math.max(0, it.price - (w.coins - w.paid));   // free coins go first; paid ones stay refundable
    w.paid -= fromPaid;
    w.spent += it.price;
    var e = entry_(w, 'buy', -it.price, { item: it.id, req: req, paid: fromPaid || undefined });
    entries.push(e);
    EFFECTS_[it.id].apply(aid, docs, opts);
    w.reqs.push([req, it.id, e.n]);
    while (w.reqs.length > A.REQ_KEEP) w.reqs.shift();
    commit_(aid, w, entries, docs, by);
    view = shopView_(aid, w);
    view.bought = it.id; view.n = e.n;
    return view;
  });
}

/* PvP income, for the match function when matches exist (docs/SPECIES.md 6): call it under the lock with the
   wallet being changed; the caller commits. Returns the coins added. */
function pvpCoins_(w, won, entries) {
  var day = Utilities.formatDate(new Date(), 'Asia/Seoul', 'yyyy-MM-dd');
  if (w.pvpDay !== day) { w.pvpDay = day; w.pvpN = 0; }
  if (w.pvpN >= PVP_COINS_.daily) return 0;
  var c = won ? PVP_COINS_.win : PVP_COINS_.loss;
  w.pvpN += 1;
  w.earned += c;
  entries.push(entry_(w, 'pvp', c, { note: won ? 'win' : 'loss' }));
  return c;
}

function grant_(email, coins, exp, note, ts, sig) {
  email = String(email || '').trim().toLowerCase();
  var c = Math.trunc(Number(coins) || 0), x = Math.trunc(Number(exp) || 0), raw = String(note || '');
  if (!/^[^@\s]+@[^@\s]+$/.test(email) || Math.abs(Date.now() - Number(ts)) > A.GRANT_TTL ||
      !sameHex_(String(sig || ''), hmacHex_(['grant', email, String(c), String(x), raw, String(ts)].join('\n'))))
    throw new Error('auth: the grant could not be verified');
  if (Math.abs(c) > A.GRANT_MAX || x < 0 || x > A.GRANT_MAX || (!c && !x)) throw new Error('invalid_argument: grant 1-100000 coins or exp');
  if (cache_().get('gr:' + sig)) throw new Error('invalid_argument: this grant was already used');
  cache_().put('gr:' + sig, '1', Math.ceil(A.GRANT_TTL / 1000) * 2);
  var aid = props_().getProperty(googleKey_(email));
  if (!aid || !read_('a:' + aid)) throw new Error('not_found: no Aimon account for that address');
  return locked_(function () {
    var w = walletOf_(aid), entries = [], docs = {}, pres = presence_(aid);
    if (x) { pres.exp = (Number(pres.exp) || 0) + x; docs.presence = pres; }
    if (c) {
      if (w.coins + c < 0) throw new Error('invalid_argument: the balance would go below 0');
      w.granted += c;
      entries.push(entry_(w, 'grant', c, { note: cleanName_(raw, 'grant') }));
    }
    commit_(aid, c ? w : null, entries, docs, 'grant');
    return { coins: w.coins + playCoins_(w, pres.exp), exp: Number(pres.exp) || 0 };
  });
}

/* ---- paid coins: OFF (A.PAID_ON false). Before it opens, docs/SPECIES.md 9: the payment provider contract,
 * business registration and the mail-order report, withdrawal and refund terms shown at purchase, the game rating,
 * probability disclosure for any random item, and a store that keeps payment records for 5 years.
 * Flow then: the web page (never the app: no card data ever passes through Aimon) asks for an order (an order id the
 * server makes, bound to the account and one of PAID_PACKS_); the provider's own checkout takes the payment and
 * returns to the page with its payment key; the server confirms that payment with the provider's API using the
 * provider secret (a Script Property, never in git), checks that the confirmed amount is the pack's price, and then
 * paidCredit_ books the coins once per order. Confirming needs Apps Script's URL fetch service and its
 * script.external_request scope: the owner authorises it once in the Apps Script editor before that deployment, or
 * every call fails. Apps Script infers scopes from the source text, comments included: never name a service this
 * script does not use yet, not even here (2026-12-01: naming the fetch service in this comment locked every visitor
 * out with "access denied" until the line went). */
var PAID_PACKS_ = { 'coins-100': { coins: 100, krw: null }, 'coins-550': { coins: 550, krw: null } };   // prices at launch

/* r: a payment the provider confirmed {provider, order, account, pack, krw}; credits once per (provider, order) */
function paidCredit_(r) {
  if (!A.PAID_ON) throw new Error('not_found: 유료 코인은 아직 열리지 않았어요');
  var pack = PAID_PACKS_[r && r.pack];
  if (!pack || !pack.krw || Number(r.krw) !== pack.krw) throw new Error('invalid_argument: the paid amount is not the pack price');
  if (!read_('a:' + r.account)) throw new Error('not_found: that account is gone; refund the payment');
  return locked_(function () {
    var key = 'pay:' + hash_(String(r.provider) + '\n' + String(r.order)), done = props_().getProperty(key);
    if (done) return { repeat: true, n: Number(done) };
    var w = walletOf_(r.account);
    w.paid += pack.coins;
    w.bought += pack.coins;
    var e = entry_(w, 'paid', pack.coins, { item: r.pack, note: String(r.provider) + ' ' + String(r.order).slice(0, 64), krw: pack.krw });
    commit_(r.account, w, [e], {}, 'paid');
    props_().setProperty(key, String(e.n));
    return { n: e.n, coins: w.coins };
  });
}

/* level, points left and the allocated stats */
function points_(aid) {
  var lv = level_(Number(presence_(aid).exp) || 0), v = docValue_(aid, 'stats') || {}, stats = {};
  Object.keys(A.STATS).forEach(function (k) { stats[k] = Math.max(0, Number(v[k]) || 0); });
  return { level: lv.level, stats: stats, points: Math.max(0, (lv.level - 1) * A.POINTS_PER_LEVEL - statSpent_(stats)) };
}

/* spends n stat points on one stat (the web page's +1, a device's allocate) */
function allocate_(aid, stat, n, by) {
  stat = String(stat || '');
  n = Math.floor(Number(n) || 1);
  if (!A.STATS[stat] || n < 1 || n > 100) throw new Error('invalid_argument: 그런 능력치는 없어요');
  locked_(function () {
    if (points_(aid).points < n) throw new Error('invalid_argument: 남은 포인트가 없어요');
    var v = docValue_(aid, 'stats') || {};
    v[stat] = (Number(v[stat]) || 0) + n;
    write_(docKey_(aid, 'stats'), { seq: bump_(aid), value: v, at: Date.now(), by: by });
  });
}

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

/* ------------------------------------------------------------------ slots */

/* The 바로가기 document `slots` ({slots: {"1": "label | target", ... "30"}, updated, by, v: 2}). Builds from before
   2026-12-03 know nine slots and PUT the whole value with keys 1-9 only; a value without `v` >= 2 therefore takes the
   stored keys 10-30 along, or an old PC's sync would wipe them. A writer that knows 30 slots (the PC since then, the
   phone's Share, the web page's setSlots) writes `v: 2` and its keys are the truth: a cleared slot stays cleared. */
function slotsKeep_(cur, val) {
  if (!val || typeof val !== 'object' || Array.isArray(val) || Number(val.v) >= 3) return val;
  var curv = cur && cur.value && typeof cur.value === 'object' ? cur.value : null;
  var old = curv && curv.slots && typeof curv.slots === 'object' ? curv.slots : null;
  /* `v: 3` (2026-12-04) marks a writer that also knows `meta` (pins and use counts, below); an older one must not wipe it */
  if (!val.meta && curv && curv.meta && typeof curv.meta === 'object' && !Array.isArray(curv.meta)) {
    var kept = {};
    Object.keys(val).forEach(function (k) { kept[k] = val[k]; });
    kept.meta = curv.meta;
    val = kept;
  }
  if (Number(val.v) >= 2 || !old) return val;
  var slots = val.slots && typeof val.slots === 'object' && !Array.isArray(val.slots) ? val.slots : {}, out = {};
  Object.keys(val).forEach(function (k) { out[k] = val[k]; });
  out.slots = {};
  Object.keys(slots).forEach(function (k) { out.slots[k] = slots[k]; });
  for (var i = 10; i <= A.SLOTS_MAX; i++) {
    var k = String(i);
    if (typeof old[k] === 'string' && old[k] && !Object.prototype.hasOwnProperty.call(out.slots, k)) out.slots[k] = old[k];
  }
  return out;
}

/* Plus (Plus.js) lets the web page fill slots 31-60. The PCs and phones know 1-30 only: their `put` of the document leaves
   the stored 31-60 alone (a writer with `v: 4` would know them), and a key above what the account's limit allows is dropped.
   Slots kept from before a lapse of Plus stay stored; only the page's editor is limited. */
function slotsKeepHigh_(cur, val, max) {
  if (!val || typeof val !== 'object' || Array.isArray(val)) return val;
  var curv = cur && cur.value && typeof cur.value === 'object' ? cur.value : null;
  var old = curv && curv.slots && typeof curv.slots === 'object' ? curv.slots : {}, slots = val.slots && typeof val.slots === 'object' && !Array.isArray(val.slots) ? val.slots : null;
  if (!slots) return val;
  var out = {}, k;
  Object.keys(val).forEach(function (x) { out[x] = val[x]; });
  out.slots = {};
  Object.keys(slots).forEach(function (x) { if (!(Number(x) > 30 && (Number(val.v) < 4 || !(Number(x) <= max)))) out.slots[x] = slots[x]; });
  if (!(Number(val.v) >= 4)) for (k = 31; k <= 60; k++) if (typeof old[String(k)] === 'string' && old[String(k)]) out.slots[String(k)] = old[String(k)];
  return out;
}

/* "label | target" for slot `n` as the PCs and phones read it, or an invalid_argument error; '' = empty */
function slotLine_(n, raw) {
  if (raw === null || raw === undefined || raw === '') return '';
  if (typeof raw !== 'string') throw new Error('invalid_argument: ' + n + '번 바로가기가 올바르지 않아요');
  var bar = raw.indexOf('|');
  if (bar < 0) throw new Error('invalid_argument: ' + n + '번 바로가기는 "이름 | 주소" 모양이어야 해요');
  var label = raw.slice(0, bar).trim(), target = raw.slice(bar + 1).trim();
  if (!label && !target) return '';
  if (!label) throw new Error('invalid_argument: ' + n + '번 바로가기의 이름을 적어 주세요');
  if (!target) throw new Error('invalid_argument: ' + n + '번 바로가기의 주소를 적어 주세요');
  if (label.length > 79 || /[|\r\n]/.test(label)) throw new Error('invalid_argument: ' + n + '번 이름은 79자까지, | 없이 적어 주세요');
  if (target.length > 2047) throw new Error('invalid_argument: ' + n + '번 주소는 2,047자까지예요');
  /* what the PC accepts (config.c secretary_shortcut_valid): the Claude app, or an http(s) address without spaces,
     quotes or backslashes */
  if (!/^claude$/i.test(target) && !/^https?:\/\/[^\s"\\\x00-\x20]+$/i.test(target))
    throw new Error('invalid_argument: ' + n + '번 주소는 https:// 로 시작하는 웹 주소(또는 claude)여야 해요');
  return label + ' | ' + target;
}

/* `meta` of the slots document (2026-12-04, `v: 3`): {"3": [pin, uses]} for the slots that are pinned (1) or were used
   (uses 1-9999); the bubbles list pinned shortcuts first, then the most used. Keyed by the slot's number, so a writer that
   renumbers the list (the web page) writes the slots and their meta in one document. Only slots that exist are kept. */
function metaClean_(meta, slots) {
  var out = {};
  if (!meta || typeof meta !== 'object' || Array.isArray(meta)) return out;
  Object.keys(meta).forEach(function (k) {
    if (!/^[1-9][0-9]?$/.test(k) || Number(k) > 60 || !slots[k]) return;
    var m = meta[k], pin = Array.isArray(m) && (m[0] === 1 || m[0] === true || m[0] === '1') ? 1 : 0;
    var uses = Array.isArray(m) ? Math.max(0, Math.min(9999, Math.floor(Number(m[1])) || 0)) : 0;
    if (pin || uses) out[k] = [pin, uses];
  });
  return out;
}

/* a clean `slots` map from the page's {"1": "label | target"} (or a whole document value with a `slots` map) */
function slotsClean_(value, max) {
  max = max || A.SLOTS_MAX;
  var map = value && typeof value === 'object' && value.slots && typeof value.slots === 'object' ? value.slots : value;
  if (!map || typeof map !== 'object' || Array.isArray(map)) throw new Error('invalid_argument: 바로가기 목록이 올바르지 않아요');
  var out = {};
  Object.keys(map).forEach(function (k) {
    if (!/^[1-9][0-9]?$/.test(k) || Number(k) > max) throw new Error('invalid_argument: 바로가기는 1~' + max + '번까지예요');
    var line = slotLine_(k, map[k]);
    if (line) out[k] = line;
  });
  return out;
}

/* ------------------------------------------------------------------ modules */

/* Aimon's modules (docs/SERVER.md "Modules"): the account document `modules`, which every PC merges per key into
   [modules] of its settings file. The web page changes one key at a time through setModules. */
var MODULE_DEFAULTS_ = { vim: 1, lock: 1, record: 1, record_hotkey: 'Ctrl+Alt+R', record_mode: 'ask', record_audio: 1,
  record_fps: 30, record_cursor: 1,
  /* 날씨 기분 (web/agenda.py serves its data; off until switched on): weather_city = the city the user typed (no automatic location),
     weather_line = the weather in the bubble's header */
  weather: 0, weather_city: '', weather_line: 1,
  /* PC <-> phone tools carried by the relay and the parcels (docs/SERVER.md "Handoff"; all off until switched on): notif = 알림 보기,
     find = 폰 찾기, battery = 폰 배터리, snap = 화면 보내기 (snap_hotkey). 클립보드 보내기 is no module since 2026-12-14 (Kim: "remove
     send clipboard from modules tab because it belongs to send a file"): always on inside 파일 보내기, its settings clip_hotkey and
     clip_link (링크는 바로 열기) stay; `clip` is read as 1 always (no value is accepted, `moduleGone_`), so a build from before that
     still finds it on */
  clip: 1, clip_hotkey: 'none', clip_link: 1, notif: 0, find: 0, battery: 0, snap: 0, snap_hotkey: 'Alt+Shift+S',
  /* 바로가기 추천 (PC only, aimon_notes.c; default on): a card, at most one a week, offers a shortcut for an app used on 5 of the last 7 days */
  shortcut_tips: 1,
  /* 메모, 바로가기, 알람 (Kim 2026-12-11): off only hides them; `notes`, `slots` and `alarms` are never changed by the switch.
     alarm_wake (PC): an alarm wakes the PC from sleep */
  note: 1, shortcuts: 1, alarm: 1, alarm_wake: 0, alarm_slide: 1,
  /* the 달력 tab of 메모 (server/Cal.js; default on): off hides only the tab, `cal` is never changed by the switch */
  note_cal: 1,
  /* 캡처, the snipping tool of the 화면 녹화 module (the `record` switch covers it): snip_hotkey (PC), snip_mode = the mode the tool opens in
     (rect | free | window | screen; the phone has no window and opens it as screen), snip_save = also save a file (the clipboard always) */
  snip_hotkey: 'Ctrl+Alt+S', snip_mode: 'rect', snip_save: 1,
  /* the recording's voice (Kim 2026-12-12; README "Screen recording"): record_mic = the microphone goes into the recording (PC and phone;
     the device's own microphone is never synced), record_mic_gain = its gain in dB (-12..24), record_audio_kbps = the AAC bit rate
     (the PC's encoder stops at 192), record_tracks = mix (one sound track) | split (the device's sound and the microphone apart),
     record_mic_ns = noise suppression (the phone only) */
  record_mic: 1, record_mic_gain: 0, record_audio_kbps: 192, record_tracks: 'mix', record_mic_ns: 0 };
var RECORD_MODES_ = { ask: 1, screen: 1, window: 1, aimon: 1, audio: 1 };
var RECORD_TRACKS_ = { mix: 1, split: 1 };
var RECORD_KBPS_ = { 96: 1, 128: 1, 192: 1, 256: 1, 320: 1 };
var SNIP_MODES_ = { rect: 1, free: 1, window: 1, screen: 1 };

/* a clean value for module key k, or an invalid_argument error */
function moduleValue_(k, v) {
  if (k === 'vim' || k === 'lock' || k === 'record' || k === 'record_audio' || k === 'record_cursor' ||
      k === 'weather' || k === 'weather_line' || k === 'clip_link' || k === 'notif' || k === 'find' ||
      k === 'battery' || k === 'snap' || k === 'shortcut_tips' || k === 'note' || k === 'shortcuts' || k === 'alarm' || k === 'alarm_wake' || k === 'alarm_slide' || k === 'note_cal' || k === 'snip_save' ||
      k === 'record_mic' || k === 'record_mic_ns') {
    if (v === true || v === 1 || v === '1') return 1;
    if (v === false || v === 0 || v === '0') return 0;
  } else if (k === 'record_fps') {
    var n = Math.floor(Number(v));
    if (n >= 10 && n <= 60) return n;
  } else if (k === 'record_mic_gain') {
    var gain = Math.round(Number(v));
    if (isFinite(gain) && gain >= -12 && gain <= 24) return gain;
  } else if (k === 'record_audio_kbps') {
    if (RECORD_KBPS_[String(Math.floor(Number(v)))] === 1) return Math.floor(Number(v));
  } else if (k === 'record_tracks') {
    if (RECORD_TRACKS_[String(v)] === 1) return String(v);
  } else if (k === 'weather_city') {
    /* one line of 0-40 characters (empty = none); the city is sent to Open-Meteo by the agenda service */
    var city = String(v === null || v === undefined ? '' : v).replace(/\s+/g, ' ').trim();
    if (city.length <= 40 && !/[\u0000-\u001f\u007f<>]/.test(city)) return city;
  } else if (k === 'record_mode') {
    if (RECORD_MODES_[String(v)]) return String(v);
  } else if (k === 'snip_mode') {
    if (SNIP_MODES_[String(v)] === 1) return String(v);
  } else if (k === 'record_hotkey' || k === 'clip_hotkey' || k === 'snap_hotkey' || k === 'snip_hotkey') {
    var t = String(v || '').trim();
    if (t === 'none') return t;
    /* Ctrl, Alt or Win must be in it: a bare key or Shift + key would take that letter away from typing */
    var m = /^((?:(?:Ctrl|Alt|Shift|Win)\+){1,4})([^+\s]{1,12})$/.exec(t);
    if (m && /Ctrl|Alt|Win/.test(m[1]) && t.length <= 40) return t;
  } else {
    throw new Error('invalid_argument: unknown module setting ' + k);
  }
  throw new Error('invalid_argument: bad value for ' + k);
}

function moduleGone_(k) { return /^calendar(_|$)/.test(k) || k === 'clip'; }   // 일정 알림's keys and the clip switch: gone, a write that carries them is no error

/* A device's `put` of `modules` (the PC's merge writes the whole document): a build from before a key was added
   leaves it out, so the stored one stays; the city is set by the web page only (setModules checks it), a device's
   value never replaces it. The keys of 일정 알림 (`calendar*`) are gone since 2026-12-14 (Google Calendar), and so is the `clip`
   switch (클립보드 보내기 is part of 파일 보내기): a build that still writes them is dropped quietly. */
function modulesKeep_(cur, val) {
  var old = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
  if (!val || typeof val !== 'object' || Array.isArray(val)) return val;
  ['weather', 'weather_line', 'clip_hotkey', 'clip_link', 'notif', 'find', 'battery', 'snap',
    'snap_hotkey', 'shortcut_tips', 'note', 'shortcuts', 'alarm', 'alarm_wake', 'alarm_slide', 'note_cal', 'snip_hotkey', 'snip_mode', 'snip_save',
    'record_mic', 'record_mic_gain', 'record_audio_kbps', 'record_tracks', 'record_mic_ns'].forEach(function (k) {
    if (val[k] === undefined && old[k] !== undefined) val[k] = old[k];
  });
  if (old.weather_city !== undefined) val.weather_city = old.weather_city; else delete val.weather_city;
  Object.keys(val).forEach(function (k) { if (moduleGone_(k)) delete val[k]; });
  return val;
}

/* the account's modules with the defaults filled in */
function modules_(aid) {
  var d = read_(docKey_(aid, 'modules')), v = (d && d.value && typeof d.value === 'object') ? d.value : {}, out = {};
  Object.keys(MODULE_DEFAULTS_).forEach(function (k) {
    try { out[k] = v[k] === undefined ? MODULE_DEFAULTS_[k] : moduleValue_(k, v[k]); } catch (e) { out[k] = MODULE_DEFAULTS_[k]; }
  });
  out.at = d ? d.at : 0;
  out.by = d ? d.by : '';
  return out;
}

/* ------------------------------------------------------------------ pet settings */

/* The account document `pet` (docs/SERVER.md): the pet's switches every device merges per key (PC zsync.c, phone
   TailmonService). The web page changes roam and play through setPet; the other keys (smooth, react, animate,
   shift_tap) stay the PCs'. Her size is not here: each PC and phone keeps its own (Kim 2026-12-03: "set aimon's size
   change into the device's setting, rather than whole"); a PC's menu document carries it (`size: {now, cmd}`) and the
   page's 설정 → 이 PC runs its 크기 item, the phone's page sets it through the app. */
var PET_DEFAULTS_ = { roam: 1, play: 1, sound: 0, accent: 0, tsize: 0, lang: '', hidefs: 1, dodge: 1, aware: 1, night: 1, hungry: 0, theme: 'default', bubble: '' };

/* The bubble's layout (`bubble`, Kim 2026-12-05: "let user edit aimon's bubble chat except aimon menu and quit aimon"): what
   the bubble beside her shows and in what order, the same on every PC and phone. Text: the items in order, comma-separated,
   a hidden one written with a leading '-'; '' = the default (all of them, in BUBBLE_ITEMS_'s order). The buttons are
   page (이 페이지 추가, PC), edit (바로가기 편집), screen (다음 화면, PC), record (화면 녹화), feed (밥 주기), file (파일 보내기),
   clip (클립보드 보내기), find (폰 찾기, PC), note (메모) and dismiss (소환 해제, 2026-12-08; a build from before it skips the
   word); quick is the quick settings row (자유 이동, 놀이, 크기), whose
   place in the text does not matter. 아이몬 메뉴 and 아이몬 종료 are never in it: they are always the last two buttons. An
   item the text leaves out shows after the listed ones, in this order (an item added later appears by itself). Only the
   web page sets it (setPet); a PC mirrors it into [secretary] bubble and never writes it back (petKeep_ keeps it). A button
   can carry a key (2026-12-06, Kim: "let me set shortcuts (a,b,c...) to buttons"): `note:m`, one lowercase letter a-z, a letter
   at most once, never on quick; on a PC typing it in the open bubble (as its first key) presses the button, the phone keeps it
   and ignores it. 아이몬 메뉴 can carry a key too (2026-12-08, Kim: "allow me to set shortcut for aimon menu button either ...
   leave quit aimon as it is"): `web:k`, only with its letter and never hidden; its place in the text does not matter (the
   button stays second to last), and a build from before it skips the word. 아이몬 종료 never has one. The parsers:
   secretary.c bubble_layout, PetBubble.layoutOrder, web.html bbParse. */
var BUBBLE_ITEMS_ = ['page', 'edit', 'screen', 'record', 'feed', 'file', 'find', 'note', 'alarm', 'dismiss', 'quick'];
/* `clip` (클립보드 보내기) left the bubble on 2026-12-12 (the item is in 파일 보내기 now): a layout an older client still sends or
   stores may name it; it is accepted and dropped, never kept. */
var BUBBLE_RETIRED_ = ['clip'];
function bubbleLayout_(v) {
  var s = String(v == null ? '' : v).trim(), seen = {}, keys = {};
  if (s === '') return '';
  if (s.length > 200) throw new Error('invalid_argument: bad value for bubble');
  return s.split(',').map(function (w) {
    var tok = w.trim(), id = tok.charAt(0) === '-' ? tok.slice(1) : tok, at = id.indexOf(':'), key = '';
    if (at >= 0) { key = id.slice(at + 1); id = id.slice(0, at); }
    if (BUBBLE_RETIRED_.indexOf(id) >= 0) return '';
    var web = id === 'web' && tok.charAt(0) !== '-' && at >= 0;   /* 아이몬 메뉴's letter: never hidden, never without its letter */
    if ((!web && BUBBLE_ITEMS_.indexOf(id) < 0) || seen[id]) throw new Error('invalid_argument: bad value for bubble');
    if (at >= 0 && (id === 'quick' || !/^[a-z]$/.test(key) || keys[key])) throw new Error('invalid_argument: bad value for bubble');
    seen[id] = true;
    if (key) keys[key] = true;
    return tok;
  }).filter(function (tok) { return tok !== ''; }).join(',');
}   // a PC from before 2026-12-04 may still send `focus` (the removed 집중 length): petKeep_ drops it

/* The layout text as web.html bbParse reads it: {order: every button of BUBBLE_ITEMS_ (quick aside) in its order, off:
   {id: true} hidden, keys: {id: letter} (web = 아이몬 메뉴's), quick: the quick settings row shows}. bubbleText_ writes it
   back as bbText does ('' for the default). */
function bubbleParse_(text) {
  var ids = BUBBLE_ITEMS_.filter(function (x) { return x !== 'quick'; });
  var st = { order: [], off: {}, keys: {}, quick: true }, quickSeen = false, used = {};
  String(text == null ? '' : text).split(',').forEach(function (w) {
    var tok = w.trim(), minus = tok.charAt(0) === '-', id = (minus ? tok.slice(1) : tok).trim().toLowerCase(), key = '', at = id.indexOf(':');
    if (at >= 0) { key = id.slice(at + 1); id = id.slice(0, at); }
    if (id === 'quick') { if (!quickSeen) st.quick = !minus; quickSeen = true; return; }
    if (id === 'web') { if (!minus && !st.keys.web && /^[a-z]$/.test(key) && !used[key]) { st.keys.web = key; used[key] = true; } return; }
    if (ids.indexOf(id) < 0 || st.order.indexOf(id) >= 0) return;
    st.order.push(id);
    if (minus) st.off[id] = true;
    if (/^[a-z]$/.test(key) && !used[key]) { st.keys[id] = key; used[key] = true; }
  });
  ids.forEach(function (id) { if (st.order.indexOf(id) < 0) st.order.push(id); });
  return st;
}
function bubbleText_(st) {
  var ids = BUBBLE_ITEMS_.filter(function (x) { return x !== 'quick'; });
  if (st.quick && !Object.keys(st.off).length && !Object.keys(st.keys).length && st.order.join(',') === ids.join(',')) return '';
  return st.order.map(function (id) { return (st.off[id] ? '-' : '') + id + (st.keys[id] ? ':' + st.keys[id] : ''); })
    .concat(st.quick ? [] : ['-quick']).concat(st.keys.web ? ['web:' + st.keys.web] : []).join(',');
}

function petValue_(k, v) {
  if (k === 'roam' || k === 'play' || k === 'sound' || k === 'hidefs' || k === 'dodge' || k === 'aware' || k === 'night' || k === 'hungry') {
    if (v === true || v === 1 || v === '1') return 1;
    if (v === false || v === 0 || v === '0') return 0;
  } else if (k === 'accent' || k === 'tsize') {   /* the bubble's accent colour 0-5 and text size 0-2 (100 / 115 / 130 %) */
    var n = Math.floor(Number(v));
    if (n >= 0 && n <= (k === 'accent' ? 5 : 2) && String(v).trim() !== '') return n;
  } else if (k === 'theme') {   /* the bubble theme (THEMES_); a PC or phone that never heard of it sends nothing */
    if (THEMES_.indexOf(String(v)) >= 0) return String(v);
  } else if (k === 'bubble') {   /* the bubble's layout (BUBBLE_ITEMS_): text, '' = the default */
    if (typeof v === 'string') return bubbleLayout_(v);
  } else if (k === 'lang') {   /* the account's language (ko, en, ja); '' = not chosen: every client uses its own system language */
    if (v === '' || v === null) return '';
    if (langOk_(String(v))) return String(v);
  } else {
    throw new Error('invalid_argument: unknown pet setting ' + k);
  }
  throw new Error('invalid_argument: bad value for ' + k);
}

/* A device's `put` of `pet` (every PC writes the whole document): a build that does not know a key leaves it out, so the
   stored value stays (lang); one that still sends the removed `focus` key (집중 length) is dropped from the document. */
function petKeep_(cur, val, aid) {
  var old = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
  if (!val || typeof val !== 'object' || Array.isArray(val)) return val;
  delete val.focus;   // the 집중 length, removed 2026-12-04: an older PC may still write it; nothing reads it
  if (val.lang === undefined && old.lang !== undefined) val.lang = old.lang;   /* a build from before the language leaves it out */
  /* the keys of 2026-12-04 (hidefs, dodge, aware, night, hungry, theme): an older build leaves them out, the stored value stays;
     so does `bubble` (2026-12-05), which only the web page writes: a PC never sends it, a phone sends back the copy it read */
  ['hidefs', 'dodge', 'aware', 'night', 'hungry', 'theme', 'bubble'].forEach(function (k) {
    if (val[k] === undefined && old[k] !== undefined) val[k] = old[k];
    else if (val[k] !== undefined) { try { val[k] = petValue_(k, val[k]); } catch (e) { if (old[k] !== undefined) val[k] = old[k]; else delete val[k]; } }
  });
  /* a theme that is not bought (a hand-edited vim.ini) does not stick: the stored one (or 기본) stays */
  if (val.theme !== undefined && aid && !themeOwned_(aid, val.theme)) val.theme = old.theme !== undefined && themeOwned_(aid, old.theme) ? old.theme : 'default';
  return val;
}

/* the web page's pet settings with the defaults filled in */
function petSettings_(aid) {
  var d = read_(docKey_(aid, 'pet')), v = (d && d.value && typeof d.value === 'object') ? d.value : {}, out = {};
  Object.keys(PET_DEFAULTS_).forEach(function (k) {
    try { out[k] = v[k] === undefined || v[k] === null ? PET_DEFAULTS_[k] : petValue_(k, v[k]); } catch (e) { out[k] = PET_DEFAULTS_[k]; }
  });
  return out;
}

/* the change number of the account's slots document (the web page reloads its list when it moves) */
function slotsSeq_(aid) { var d = read_(docKey_(aid, 'slots')); return d ? Number(d.seq) || 0 : 0; }

/* The account's relay channel (docs/SERVER.md "Relay"): 64 random hex digits made on first use, kept in the account record.
   web/relay.py knows nothing of accounts: the string is the bearer secret of the account's fast lane between its devices,
   so only a signed-in device (`whoami`) and a web session (`status`) are given it. A lost one costs nothing: every
   device falls back to this server's own long poll. */
function relaySecret_(aid) {
  var acct = read_('a:' + aid);
  if (acct && /^[0-9a-f]{64}$/.test(acct.relay || '')) return acct.relay;
  return locked_(function () {
    var a = read_('a:' + aid);
    if (!a) return '';
    if (!/^[0-9a-f]{64}$/.test(a.relay || '')) { a.relay = random_(); write_('a:' + aid, a); }
    return a.relay;
  });
}

function status_(aid) {
  var seq = seq_(aid);   // first: a change while this status is put together makes the page's poll answer at once
  var now = Date.now(), acct = read_('a:' + aid), pres = presence_(aid), exp = Number(pres.exp) || 0, lv = level_(exp);
  var st = read_(docKey_(aid, 'stats')), sv = (st && st.value) || {}, stats = {}, spent = 0;
  Object.keys(A.STATS).forEach(function (k) { stats[k] = Math.max(0, Number(sv[k]) || 0); spent += stats[k]; });
  var pvp = read_(docKey_(aid, 'pvp')), pv = (pvp && pvp.value) || {};
  var devices = Object.keys(acct.devs).map(function (id) {
    var d = acct.devs[id], m = read_(docKey_(aid, 'm-' + devPath_(id)));
    return { device: id, kind: d.kind, name: d.name, seen: Math.max(d.s || 0, m ? m.at : 0), menu: m ? m.value : null,
      online: online_(id, now) };
  });
  return {
    seq: seq,   // the account's change number: the page's poll waits for the next one
    now: now, email: acct.email || '', pet: T_('pet.aimon'), exp: exp, level: lv.level, into: lv.into, need: lv.need,
    coins: coinsNow_(aid), coinExp: A.COIN_EXP,
    stats: stats, statNames: statNames_(), points: Math.max(0, (lv.level - 1) * A.POINTS_PER_LEVEL - spent),
    power: lv.level * 10 + stats.str * 3 + stats.agi * 2 + stats.int * 2 + stats.vit * 3,
    pvp: { open: false, rating: Number(pv.rating) || 1000, wins: Number(pv.wins) || 0, losses: Number(pv.losses) || 0,
      draws: Number(pv.draws) || 0, n: Number(pv.n) || 0 },
    presence: { owner: pres.owner, name: pres.name || '', kind: pres.kind || '', shown: !!pres.owner && clear_(pres, now) &&
      Number(pres.lease) > now, parked: !!pres.parked, away: !!pres.away, seq: Number(pres.seq) || 0 },
    relay: relaySecret_(aid),
    modules: modules_(aid),
    petSettings: petSettings_(aid),
    themesOwned: THEMES_.filter(function (id) { return themeOwned_(aid, id); }),   // the page's 말풍선 테마 picker enables these
    slotsSeq: slotsSeq_(aid),
    notesSeq: notesView_(aid).seq,
    linksSeq: linksSeq_(aid),
    calSeq: calSeq_(aid),
    alarmsSeq: alarmsSeq_(aid),
    plus: plusView_(aid),
    reports: reportsState_(aid),
    aimon: activePet_(aid),
    devices: devices
  };
}

var WEB_ = {
  /* a device's one-time code -> a session; `here` = the device that asked for the code (the page runs on it: 설정 →
     이 PC shows that PC's build and update state, 내 기기 marks it) */
  code: function (token, a) {
    var k = 'wc:' + hash_(String(a[0] || '')), s = cache_().get(k);
    if (!s) throw new Error('auth: 이 링크는 만료됐어요. 아이몬 앱에서 다시 여세요');
    cache_().remove(k);
    var c = JSON.parse(s);
    if (!read_('a:' + c.a)) throw new Error('auth: 이 계정은 없어요');
    return { token: newWebSession_(c.a), status: status_(c.a), here: String(c.d || '') };
  },

  /* the sign-in page's signed address -> a session */
  google: function (token, a) {
    var email = String(a[0] || '').trim().toLowerCase(), ts = String(a[1] || ''), sig = String(a[2] || '');
    if (!/^[^@\s]+@[^@\s]+$/.test(email) || !isFinite(Number(ts)) || Math.abs(Date.now() - Number(ts)) > A.WEB_SIGN_TTL ||
        !sameHex_(sig, hmacHex_('web\n' + email + '\n' + ts)))
      throw new Error('auth: 로그인을 확인하지 못했어요. 다시 로그인하세요');
    var aid = locked_(function () {
      if (cache_().get('wg:' + sig)) throw new Error('auth: 이 로그인 링크는 이미 쓰였어요. 다시 로그인하세요');
      cache_().put('wg:' + sig, '1', 900);
      return accountForGoogle_(email, null);
    });
    return { token: newWebSession_(aid), status: status_(aid) };
  },

  status: function (token) { return status_(webSession_(token).a); },

  /* the page's long poll (docs/SERVER.md "The web page"): {seq, changed} with the account's change number; `changed` when it
     differs from a[0], the number the page's last status carried. Answered at once here; the VM host
     (web/api/aimon-api.mjs) holds a call with changed false and a wait a[1] > 0 until the number moves or the wait ends, so
     the page hears a change of any device at once instead of asking for the whole status every 5 s. */
  poll: function (token, a) {
    var n = seq_(webSession_(token).a);
    return { seq: n, changed: n !== Math.floor(Number(a[0])) };
  },

  /* species ideas and the nickname shown on them (Social.js) */
  setNick: function (token, a) { return setNick_(webSession_(token).a, 'web', a[0]); },
  ideaList: function (token) { return ideaList_(webSession_(token).a); },
  ideaCreate: function (token, a) { return ideaCreate_(webSession_(token).a, 'web', a[0]); },
  ideaFinish: function (token, a) { return ideaFinish_(webSession_(token).a, a[0], a[1]); },
  ideaReport: function (token, a) { return ideaReport_(webSession_(token).a, 'web', a[0]); },
  ideaDelete: function (token, a) { return ideaDelete_(webSession_(token).a, a[0]); },
  ideaAdmin: function (token) { return ideaAdmin_(webSession_(token).a); },
  ideaReview: function (token, a) { return ideaReview_(webSession_(token).a, a[0], a[1], a[2]); },
  ideaMonth: function (token, a) { return ideaMonth_(webSession_(token).a, a[0]); },

  communityList: function (token) { return communityView_(communityIdentity_(token)); },
  communityPublish: function (token, a) { return communityPublish_(communityIdentity_(token), a[0]); },
  communityInstall: function (token, a) { return communityInstall_(communityIdentity_(token), a[0], a[1]); },
  communityRemove: function (token, a) { return communityRemove_(communityIdentity_(token), a[0]); },
  communityAct: function (token, a) {
    return communityAct_(communityIdentity_(token), a[0], a[1], a[2], a[3], a[4]);
  },

  logout: function (token) {
    webSession_(token);
    props_().deleteProperty('w:' + hash_(String(token)));
    return {};
  },

  /* spends n stat points on one stat */
  allocate: function (token, a) {
    var s = webSession_(token);
    allocate_(s.a, a[0], a[1], 'web');
    return status_(s.a);
  },

  /* the shop: balance, items, inventory, recent coin history (converts the play coins earned since the last visit) */
  shop: function (token) { return shop_(webSession_(token).a, 'web'); },

  /* item, request id, the price shown; answers the shop after the purchase (`repeat` for a request already done) */
  buy: function (token, a) { return buy_(webSession_(token).a, 'web', a[0], a[1], a[2], a[3]); },

  /* a meal (pet id, empty = the active one) */
  feed: function (token, a) { return feedPet_(webSession_(token).a, 'web', a[0]); },

  /* a PvP battle (pet id, request id): see API_.battle */
  battle: function (token, a) { return battle_(webSession_(token).a, 'web', a[0], a[1], a[2]); },

  /* the Aimons this account owns, the active one, and (admin) each line's forms */
  aimons: function (token) { return aimonsView_(webSession_(token).a); },

  /* switch the active pet */
  select: function (token, a) { return selectAimon_(webSession_(token).a, a[0], 'web'); },

  /* a pet's free first name (id, name) */
  name: function (token, a) { return nameAimon_(webSession_(token).a, a[0], a[1], 'web'); },

  /* admin: set (or clear) a pet's fixed form */
  adminSet: function (token, a) { return adminSet_(webSession_(token).a, a[0], a[1], 'web'); },

  /* admin: add a pet of a line with a fixed form (or an egg) */
  adminAdd: function (token, a) { return adminAdd_(webSession_(token).a, a[0], a[1], 'web', a[2]); },

  /* brings the pet to one device of the account */
  summon: function (token, a) {
    var s = webSession_(token), to = String(a[0] || '');
    locked_(function () {
      var acct = read_('a:' + s.a), now = Date.now(), d = presence_(s.a);
      if (!acct.devs[to]) throw new Error('not_found: 이 계정에 그 기기가 없어요');
      if (!online_(to, now))
        throw new Error('offline: ' + acct.devs[to].name + '이(가) 지금 꺼져 있어요. ' +
                        (acct.devs[to].kind === 'android' ? '폰 화면을 켜면 그쪽으로 와요' : '그 PC에서 아이몬을 켜 주세요'));
      if (handTo_(d, now, acct, to, 'summon')) { write_(docKey_(s.a, 'presence'), d); bump_(s.a); }
    });
    return status_(s.a);
  },

  /* changes module settings (an object of keys from MODULE_DEFAULTS_); every PC of the account follows */
  setModules: function (token, a) {
    var s = webSession_(token), patch = a[0], clean = {};
    if (!patch || typeof patch !== 'object' || !Object.keys(patch).length) throw new Error('invalid_argument: nothing to change');
    Object.keys(patch).forEach(function (k) {
      if (moduleGone_(k)) return;   // an old web page or build may still send them
      if (!Object.prototype.hasOwnProperty.call(MODULE_DEFAULTS_, k)) throw new Error('invalid_argument: unknown module setting ' + k);
      clean[k] = moduleValue_(k, patch[k]);
    });
    if (!Object.keys(clean).length) return status_(s.a);
    locked_(function () {
      var cur = read_(docKey_(s.a, 'modules')), val = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
      if (clean.alarm === 0 && val.alarm !== 0 && alarmAnyLocked_(s.a)) throw alarmErr_('busy', 'guard');
      /* only the keys changed here: a key no device wrote yet stays each PC's own until it syncs */
      Object.keys(clean).forEach(function (k) { val[k] = clean[k]; });
      val.by = 'web';
      var n = bump_(s.a);
      write_(docKey_(s.a, 'modules'), { seq: n, value: val, at: Date.now(), by: 'web' });
    });
    return status_(s.a);
  },

  /* changes pet settings (roam, play, sound, accent, tsize, hidefs, dodge, aware, night, hungry, theme, bubble; PET_DEFAULTS_); every PC and phone of the account follows within seconds.
     Only the keys sent change: the PCs' own keys in the document stay as they are. */
  setPet: function (token, a) {
    var s = webSession_(token), patch = a[0], clean = {};
    if (!patch || typeof patch !== 'object' || !Object.keys(patch).length) throw new Error('invalid_argument: nothing to change');
    Object.keys(patch).forEach(function (k) {
      if (!Object.prototype.hasOwnProperty.call(PET_DEFAULTS_, k)) throw new Error('invalid_argument: unknown pet setting ' + k);
      clean[k] = petValue_(k, patch[k]);
    });
    if (clean.theme !== undefined && !themeOwned_(s.a, clean.theme)) throw new Error('invalid_argument: 아직 사지 않은 테마예요. 상점에서 먼저 사 주세요');
    locked_(function () {
      var cur = read_(docKey_(s.a, 'pet')), val = (cur && cur.value && typeof cur.value === 'object') ? cur.value : {};
      Object.keys(clean).forEach(function (k) { val[k] = clean[k]; });
      val.by = 'web';
      var n = bump_(s.a);
      write_(docKey_(s.a, 'pet'), { seq: n, value: val, at: Date.now(), by: 'web' });
    });
    return status_(s.a);
  },

  /* the opt-in crash and performance reports (document `reports`, Ops.js): on = 0/1, asked = the page asked once */
  setReports: function (token, a) {
    var s = webSession_(token), on = Number(a[0]) === 1 ? 1 : 0;
    locked_(function () {
      var n = bump_(s.a);
      write_(docKey_(s.a, 'reports'), { seq: n, value: { on: on, asked: 1 }, at: Date.now(), by: 'web' });
    });
    return status_(s.a);
  },

  /* the page asked once and the user closed it without choosing: keeps reports off, does not ask again */
  reportsAsked: function (token) {
    var s = webSession_(token), cur = reportsState_(s.a);
    if (cur.asked) return status_(s.a);
    locked_(function () {
      var n = bump_(s.a);
      write_(docKey_(s.a, 'reports'), { seq: n, value: { on: cur.on, asked: 1 }, at: Date.now(), by: 'web' });
    });
    return status_(s.a);
  },

  /* 내 데이터 받기: everything the server keeps for the account */
  exportData: function (token) { return accountExport_(webSession_(token).a); },

  /* 계정 삭제: the typed phrase, then the account, its documents, devices and sessions go */
  deleteAccount: function (token, a) { return accountDelete_(webSession_(token).a, a[0]); },

  /* admin only: the VM's status and the reports (docs/SERVER.md "Operations") */
  adminOps: function (token) { return adminOpsView_(webSession_(token).a); },

  /* the 바로가기 document for the page's editor: {seq, value: {slots, updated, by, v} | null} */
  slots: function (token) {
    var d = read_(docKey_(webSession_(token).a, 'slots'));
    return { seq: d ? Number(d.seq) || 0 : 0, value: d && d.value && typeof d.value === 'object' ? d.value : null };
  },

  /* writes the whole list: a = [slots map {"1": "label | target", ...}, baseSeq]. Only when nobody wrote the document
     since baseSeq (else stored: false and the current document, like put); every device hears it through `wait`. */
  setSlots: function (token, a) {
    var s = webSession_(token), max = limits_(s.a).slots, slots = slotsClean_(a[0], max), base = a[1];
    var value = { slots: slots, updated: Date.now(), by: 'web', v: 3 };
    if (a[2] !== undefined && a[2] !== null) {
      var meta = metaClean_(a[2], slots);
      if (Object.keys(meta).length) value.meta = meta;
    } else {   /* a caller without meta (an older page) keeps the stored one */
      var had = read_(docKey_(s.a, 'slots')), hv = had && had.value && typeof had.value === 'object' ? had.value : null;
      if (hv && hv.meta && typeof hv.meta === 'object') value.meta = metaClean_(hv.meta, slots);
    }
    return locked_(function () {
      var cur = read_(docKey_(s.a, 'slots'));
      if (base !== undefined && base !== null && Number(base) !== Number(cur ? cur.seq : 0))
        return { stored: false, seq: cur ? Number(cur.seq) || 0 : 0, value: cur && cur.value ? cur.value : null };
      var lk = linksFromSlotsPut_(s.a, 'web', cur, value, base === undefined || base === null);   // the old editor of the numbered slots: a diff on the shortcut list
      value = lk.value;
      if (lk.seq) return { stored: true, seq: lk.seq, value: value };
      var n = bump_(s.a);
      write_(docKey_(s.a, 'slots'), { seq: n, value: value, at: Date.now(), by: 'web' });
      return { stored: true, seq: n, value: value };
    });
  },

  /* 바로가기 (Links.js) */
  links: function (token, a) { return linksView_(webSession_(token).a, a[0], a[1], a[2], a[3]); },
  linkAdd: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', a[0], 'add', { items: a[1] }); },
  linkSet: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', a[0], 'set', { id: a[1], patch: a[2] }); },
  linkDel: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', a[0], 'del', { ids: a[1], purge: a[2] }); },
  linkMove: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', a[0], 'move', { ids: a[1], fold: a[2], after: a[3], before: a[4] }); },
  linkFolder: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', a[0], 'folder', a[1]); },
  linkUsed: function (token, a) { return linkDo_(webSession_(token).a, 'web', 'web', '', 'used', { id: a[0] }); },
  linkIcons: function (token, a) { return linkIcons_(webSession_(token).a, a[0]); },

  /* 메모 (Notes.js) and 아이몬 플러스 (Plus.js) */
  notes: function (token) { return notesView_(webSession_(token).a); },
  noteAdd: function (token, a) { return noteDo_(webSession_(token).a, 'web', a[0], 'add', { text: a[1], due: a[2], id: a[3], k: a[4], pin: a[5], c: a[6] }); },
  noteSet: function (token, a) { var p = a[2] && typeof a[2] === 'object' ? a[2] : {}; p.id = a[1]; return noteDo_(webSession_(token).a, 'web', a[0], 'set', p); },
  noteDel: function (token, a) { return noteDo_(webSession_(token).a, 'web', a[0], 'del', { id: a[1] }); },
  noteArc: function (token) { return notesArcView_(webSession_(token).a); },
  noteImport: function (token, a) { return noteDo_(webSession_(token).a, 'web', a[0], 'import', { list: a[1] }); },
  calList: function (token, a) { return calView_(webSession_(token).a, a[0], a[1]); },
  calOne: function (token, a) { return calOne_(webSession_(token).a, a[0]); },
  calAdd: function (token, a) { return calDo_(webSession_(token).a, 'web', a[0], 'add', a[1]); },
  calSet: function (token, a) { var p = a[2] && typeof a[2] === 'object' ? a[2] : {}; p.id = a[1]; return calDo_(webSession_(token).a, 'web', a[0], 'set', p); },
  calDel: function (token, a) { return calDo_(webSession_(token).a, 'web', a[0], 'del', { id: a[1], day: a[2] }); },
  calParse: function (token, a) { return calParse_(webSession_(token).a, { text: a[0], tz: a[1], base: a[2] }); },
  calSync: function (token, a) { return calDo_(webSession_(token).a, 'web', a[0], 'sync', { tz: a[2] }); },
  noteDraft: function (token, a) { return noteDraftSet_(webSession_(token).a, 'web', a[0], a[1]); },
  clock: function (token) { return clockView_(webSession_(token).a); },
  clockSet: function (token, a) { return clockSet_(webSession_(token).a, 'web', a[0]); },
  alarms: function (token) { return alarmsView_(webSession_(token).a); },
  alarmParse: function (token, a) { return alarmPreview_(webSession_(token).a, a[0]); },
  alarmToneBegin: function (token, a) { return toneBegin_(webSession_(token).a, a[0]); },
  alarmToneFinish: function (token, a) { return toneFinish_(webSession_(token).a, a[0]); },
  alarmToneGet: function (token, a) { return toneGet_(webSession_(token).a, a[0]); },
  alarmToneList: function (token) { return toneList_(webSession_(token).a); },
  alarmAdd: function (token, a) { return alarmDo_(webSession_(token).a, 'web', 'add', a[0]); },
  alarmSet: function (token, a) { return alarmDo_(webSession_(token).a, 'web', 'set', a[0]); },
  alarmDel: function (token, a) { return alarmDo_(webSession_(token).a, 'web', 'del', a[0]); },
  alarmDone: function (token, a) { return alarmDo_(webSession_(token).a, 'web', 'done', a[0]); },
  alarmOff: function (token, a) { return alarmDo_(webSession_(token).a, 'web', 'off', a[0]); },
  adminPlus: function (token, a) { return adminPlus_(webSession_(token).a, a[0], a[1]); },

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
function webApi(token, fn, args, langHint) {
  try {
    var mv = movedTo_();   // the old Apps Script page calls this directly (google.script.run), not through doPost
    if (mv) return { ok: false, error: 'moved: ' + mv };
    var ws = /^ws1\.[0-9a-f]{64}$/.test(String(token || '')) ? read_('w:' + hash_(String(token))) : null;
    setLang_(ws && ws.x >= Date.now() ? ws.a : null, langHint);
    if (!Object.prototype.hasOwnProperty.call(WEB_, fn)) throw new Error('not_found: no function ' + fn);
    return { ok: true, v: WEB_[fn](token, Array.isArray(args) ? args : []) };
  } catch (err) {
    return { ok: false, error: errText_(err) };
  }
}
