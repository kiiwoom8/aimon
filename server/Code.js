/* Aimon server (kiiwoom8/aimon, docs/SERVER.md).
 *
 * The devices of one owner share one pet. A device registers once (no sign-in) and gets a device key; more devices
 * join the same account with a 6-digit code an existing device shows. Per account the server keeps:
 *   presence  which device holds the pet (one at a time) and the core's state blob handed between devices
 *   slots     the 바로가기 shortcut slots {slots: {"1": "label | target", ...}, updated, by}
 *   other small documents a client stores with put (<= 8,000 characters of JSON each)
 * Every write bumps the account's change number, so a device long-polling `wait` hears of it within ~0.5 s.
 *
 * Transport: POST {"fn": name, "args": [...], "t": device key} -> {"ok": true, "v": result} or
 * {"ok": false, "error": "kind: text"}. Error kinds: auth (key unknown or missing: register or pair again),
 * invalid_argument, not_found, busy (rate limits; try later), internal.
 * Storage: Script Properties (500 KB in all, 9 KB per value) and the script cache. Good for the owner and a few
 * hundred accounts; the formal service moves to a scalable host with this same protocol (docs/ROADMAP.md).
 */

var A = {
  VERSION: 1,
  LEASE: 180000,            // a holder renews every 60 s; another device may take an expired pet
  STATE_MAX: 4096,          // the core's state JSON (tailmon_core.h TM_STATE_MAX)
  DOC_MAX: 8000,            // one stored document, as JSON text
  WAIT_MAX: 25000,
  WAIT_STEP: 400,
  PAIR_TTL: 600000,         // a pairing code lives 10 minutes and is used once
  PAIR_FAILS: 30,           // wrong codes allowed per 10 minutes, all accounts together
  REGISTER_PER_MIN: 30,     // new accounts per minute, all callers together
  NAME_MAX: 60,
  SEEN_EVERY: 600000,       // a device's "seen" time is written at most this often
  REASONS: { input: 1, unlock: 1, send: 1, lease: 1, first: 1, start: 1 },
  KINDS: { pc: 1, android: 1 }
};

/* ------------------------------------------------------------------ transport */

function doGet() {
  return ContentService.createTextOutput('Aimon server ' + A.VERSION).setMimeType(ContentService.MimeType.TEXT);
}

var PUBLIC_ = { hello: 1, register: 1, pairJoin: 1 };
var AUTHED_ = { whoami: 1, rename: 1, pairCode: 1, forget: 1, get: 1, put: 1, wait: 1,
                claim: 1, send: 1, renew: 1, presence: 1 };

function doPost(e) {
  var out;
  try {
    var body = JSON.parse((e && e.postData && e.postData.contents) || '{}');
    var fn = String(body.fn || ''), args = Array.isArray(body.args) ? body.args : [];
    if (!PUBLIC_[fn] && !AUTHED_[fn]) throw new Error('not_found: no function ' + fn);
    var me = body.t ? device_(String(body.t)) : null;
    if (AUTHED_[fn] && !me) throw new Error(body.t ? 'auth: this device is not known; pair it again' : 'auth: no device key');
    out = { ok: true, v: API_[fn].apply(null, [me].concat(args)) };
  } catch (err) {
    var msg = String(err && err.message || err);
    if (!/^(auth|invalid_argument|not_found|busy|internal):/.test(msg)) msg = 'internal: ' + msg;
    out = { ok: false, error: msg };
  }
  return ContentService.createTextOutput(JSON.stringify(out)).setMimeType(ContentService.MimeType.JSON);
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
  var me = { account: d.a, device: d.id, kind: acct.devs[d.id].kind, name: acct.devs[d.id].name };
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
    return;
  }
  write_('a:' + aid, acct);
  var pres = read_('o:' + aid + ':presence');
  if (pres && pres.owner === id) {   // a departed holder frees the pet at once
    pres.owner = null; pres.lease = 0; pres.seq = (Number(pres.seq) || 0) + 1; pres.reason = 'lease';
    write_('o:' + aid + ':presence', pres);
  }
  bump_(aid);
}

/* fixed-window counters in the cache, for the rate limits */
function count_(name, windowMs) {
  var k = 'rl:' + name + ':' + Math.floor(Date.now() / windowMs), c = cache_();
  return { n: Number(c.get(k)) || 0, add: function () { c.put(k, String((Number(c.get(k)) || 0) + 1), Math.ceil(windowMs / 1000) + 60); } };
}

/* ------------------------------------------------------------------ documents */

function docKey_(aid, path) { return 'o:' + aid + ':' + path; }

function checkPath_(path) {
  if (!/^[a-z][a-z0-9_-]{0,31}$/.test(String(path || ''))) throw new Error('invalid_argument: path is 1-32 of a-z 0-9 _ -');
  return String(path);
}

/* the presence document as stored, or the empty one */
function presence_(aid) {
  return read_(docKey_(aid, 'presence')) || { ver: 1, owner: null, kind: null, name: '', seq: 0, at: 0, lease: 0, reason: null,
    lastPc: null, lastPcName: '', lastAndroid: null, lastAndroidName: '', state: null };
}

function presenceOut_(doc, now) {
  var o = JSON.parse(JSON.stringify(doc));
  o.now = now;
  return o;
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

  /* a new account with this one device */
  register: function (me, kind, name) {
    var rl = count_('register', 60000);
    if (rl.n >= A.REGISTER_PER_MIN) throw new Error('busy: too many new devices right now, try again in a minute');
    rl.add();
    return locked_(function () {
      var aid; do { aid = random_().slice(0, 16); } while (props_().getProperty('a:' + aid));
      var acct = { c: Date.now(), devs: {} }, d = newDevice_(acct, String(kind), name);
      write_('a:' + aid, acct);
      write_('d:' + acct.devs[d.id].k, { a: aid, id: d.id });
      bump_(aid);
      return { key: d.key, account: aid, device: d.id, name: acct.devs[d.id].name };
    });
  },

  /* this device joins the account whose device shows `code`; a device in another account leaves it */
  pairJoin: function (me, code, kind, name) {
    code = String(code || '').replace(/\D/g, '');
    var fails = count_('pairfail', A.PAIR_TTL);
    if (fails.n >= A.PAIR_FAILS) throw new Error('busy: too many wrong codes, try again in 10 minutes');
    return locked_(function () {
      var p = code.length === 6 ? read_('pair:' + code) : null;
      if (!p || p.exp < Date.now() || !read_('a:' + p.a)) { fails.add(); throw new Error('not_found: that code is wrong or expired'); }
      props_().deleteProperty('pair:' + code);
      props_().deleteProperty('pc:' + p.a);
      if (me && me.account === p.a) return { key: null, account: me.account, device: me.device, name: me.name, already: true };
      if (me) dropDevice_(me.account, me.device);
      var acct = read_('a:' + p.a), d = newDevice_(acct, String(kind || (me && me.kind) || ''), name || (me && me.name));
      write_('a:' + p.a, acct);
      write_('d:' + acct.devs[d.id].k, { a: p.a, id: d.id });
      bump_(p.a);
      return { key: d.key, account: p.a, device: d.id, name: acct.devs[d.id].name };
    });
  },

  /* a 6-digit code another device enters to join this account (10 minutes, once); a new one replaces the old */
  pairCode: function (me) {
    return locked_(function () {
      var old = props_().getProperty('pc:' + me.account);
      if (old) props_().deleteProperty('pair:' + old);
      var code, tries = 0;
      do {
        code = String(parseInt(random_().slice(0, 8), 16) % 1000000);
        while (code.length < 6) code = '0' + code;
      } while (props_().getProperty('pair:' + code) && ++tries < 20);
      var exp = Date.now() + A.PAIR_TTL;
      write_('pair:' + code, { a: me.account, exp: exp, by: me.device });
      props_().setProperty('pc:' + me.account, code);
      return { code: code, expires: exp, now: Date.now() };
    });
  },

  whoami: function (me) {
    var acct = read_('a:' + me.account);
    return { account: me.account, device: me.device, kind: me.kind, name: me.name, now: Date.now(),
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

  /* ---- presence: the pet lives on one device at a time (protocol from z's tailmon/presence, 2026-11-30) ---- */

  /* this device takes the pet (last caller wins) */
  claim: function (me, reason, stateJson) {
    var st = state_(stateJson);
    reason = A.REASONS[reason] ? String(reason) : 'input';
    return presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device) { d.seq = (Number(d.seq) || 0) + 1; d.reason = d.owner ? reason : 'first'; d.at = now; }
      d.owner = me.device; d.kind = me.kind; d.name = me.name; d.lease = now + A.LEASE;
      if (me.kind === 'pc') { d.lastPc = me.device; d.lastPcName = me.name; } else { d.lastAndroid = me.device; d.lastAndroidName = me.name; }
      if (st.set) d.state = st.value;
      return d;
    });
  },

  /* the holder sends the pet to the last device of `toKind` that held it; nothing changes without one */
  send: function (me, toKind, stateJson) {
    if (!A.KINDS[toKind]) throw new Error('invalid_argument: toKind is pc or android');
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      var to = toKind === 'pc' ? d.lastPc : d.lastAndroid;
      if (d.owner !== me.device || !to || to === me.device) return null;
      var acct = read_('a:' + me.account);
      if (!acct.devs[to]) return null;   // that device left the account
      d.owner = to; d.kind = toKind; d.name = acct.devs[to].name;
      d.seq = (Number(d.seq) || 0) + 1; d.reason = 'send'; d.at = now; d.lease = now + A.LEASE;
      if (st.set) d.state = st.value;
      return d;
    });
  },

  /* the holder keeps the pet: a new lease and the current state; refused for anyone else or a stale seq */
  renew: function (me, seq, stateJson) {
    var st = state_(stateJson);
    return presenceWrite_(me, function (d, now) {
      if (d.owner !== me.device || Number(seq) !== Number(d.seq)) return null;
      d.lease = now + A.LEASE;
      if (st.set) d.state = st.value;
      return d;
    });
  },

  presence: function (me) { return presenceOut_(presence_(me.account), Date.now()); }
};
