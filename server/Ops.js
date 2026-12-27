/* Operations and the account (docs/SERVER.md "Operations"): backups for the Oracle VM, the VM's health status, opt-in
 * crash and performance reports, and an account's data export and deletion.
 *
 * Backup, restore and status are signed with BACKUP_SECRET (server/secret.js, never in git; the VM keeps the same
 * secret in /etc/aimon/backup-secret). It is a secret of its own, not the sign-in secret: the VM can read and restore
 * documents but cannot grant coins or sign anyone in. Reports are the only thing a device writes here, and only while
 * the account's `reports` document says on.
 */

var OPS_ = {
  SIG_TTL: 300000,          // a signed request is good for 5 minutes, once
  STATUS_MAX: 6000,         // the VM's status text (one Script Property holds 9 KB)
  RESTORE_MAX: 450000,      // the properties of one account in a restore
  REPORT_ITEM: 900,         // one report's text
  REPORT_DOC: 4200,         // everything kept for one device (one property)
  REPORT_DAYS: 30,          // reports expire after 30 days
  REPORT_DEVICES: 150,      // devices that may hold reports at once (Script Properties are shared with everything)
  REPORT_PER_HOUR: 12,      // reports one device may send per hour
  REPORT_BUILDS: 12,        // builds one device keeps counters for (sessions and crashes per build, 30 days)
  STATS_BUILDS: 10,         // builds per platform in the admin view's crash-free table
  LOAD_MAX: 600000,         // the whole store in a propsLoad (Script Properties hold 500 KB)
  BACKUP_PREFIXES: ['a:', 'o:', 'g:', 'd:', 'q:', 'pc:', 'pay:', 'cm:', 'si:', 'sg:']   // not web sessions (w:), reports (r:), status
};

function opsSecret_() {
  if (typeof BACKUP_SECRET === 'undefined' || !/^[0-9a-f]{64}$/.test(String(BACKUP_SECRET)))
    throw new Error('not_found: backups are not set up on this server');
  return String(BACKUP_SECRET);
}

function opsHmac_(text) {
  return Utilities.computeHmacSha256Signature(text, opsSecret_())
    .map(function (b) { return ('0' + (b & 255).toString(16)).slice(-2); }).join('');
}

/* verifies `sig` = HMAC(secret, lines) for a request made at `ts`, once */
function opsVerify_(lines, ts, sig) {
  var t = Number(ts) || 0;
  if (Math.abs(Date.now() - t) > OPS_.SIG_TTL || !sameHex_(String(sig || ''), opsHmac_(lines.join('\n'))))
    throw new Error('auth: the request could not be verified');
  var k = 'os:' + String(sig);
  if (cache_().get(k)) throw new Error('invalid_argument: this request was already used');
  cache_().put(k, '1', Math.ceil(OPS_.SIG_TTL / 1000) * 2);
}

function opsDigest_(text) { return hash_(String(text)); }

/* ------------------------------------------------------------------ backup and restore (for the VM) */

/* every account document, the coin ledger and the records around them: {v, at, count, props: {key: stored text}} */
function backupDump_() {
  var all = props_().getProperties(), out = {}, n = 0, accounts = 0;
  Object.keys(all).forEach(function (k) {
    for (var i = 0; i < OPS_.BACKUP_PREFIXES.length; i++) {
      if (k.indexOf(OPS_.BACKUP_PREFIXES[i]) === 0) {
        out[k] = all[k]; n++;
        if (k.indexOf('a:') === 0) accounts++;
        return;
      }
    }
  });
  return { v: 1, at: Date.now(), count: n, accounts: accounts, props: out };
}

/* the keys of a backup that belong to account `aid` */
function restoreKeyOk_(aid, key, raw) {
  if (key === 'a:' + aid || key === 'q:' + aid || key === 'pc:' + aid || key.indexOf('o:' + aid + ':') === 0) return true;
  if (key.indexOf('g:') === 0) return String(raw) === aid;
  if (key.indexOf('d:') === 0) { try { return JSON.parse(raw).a === aid; } catch (e) { return false; } }
  return false;
}

/* writes the backed-up properties of one account back; `propsJson` is the exact text the signature covers */
function backupRestore_(aid, propsJson) {
  if (!/^[0-9a-f]{16}$/.test(aid)) throw new Error('invalid_argument: not an account id');
  var props = JSON.parse(propsJson), batch = {}, n = 0, skipped = 0;
  if (!props || typeof props !== 'object') throw new Error('invalid_argument: no properties');
  Object.keys(props).forEach(function (k) {
    if (typeof props[k] !== 'string' || props[k].length > 9000 || !restoreKeyOk_(aid, k, props[k])) { skipped++; return; }
    batch[k] = props[k]; n++;
  });
  if (!n) throw new Error('invalid_argument: nothing of account ' + aid + ' in this backup');
  locked_(function () {
    props_().setProperties(batch);
    var q = Number(batch['q:' + aid]) || 0, now = Math.max(q, seq_(aid)) + 1;   // devices must hear the restore
    props_().setProperty('q:' + aid, String(now));
    cache_().put('q:' + aid, String(now), 21600);
  });
  return { restored: n, skipped: skipped, account: aid };
}

/* ------------------------------------------------------------------ the move to the VM (tools/api_cutover.py) */

/* The address this server moved to (Script Property `moved`, '' = not moved). Every call but the signed operations
   (MOVED_OK_ in Code.js) answers `moved: <address>`; clients show it kindly and try again. Read through the cache: one
   cache read per call, the property once a minute. */
function movedTo_() {
  var c = cache_(), v = c.get('mv');
  if (v === null || v === undefined) { v = props_().getProperty('moved') || '-'; c.put('mv', v, 60); }
  return v === '-' ? '' : String(v);
}

function movedSet_(url) {
  url = String(url || '');
  if (url && !/^https?:\/\/[A-Za-z0-9._~:\/?#%&=+-]{4,200}$/.test(url)) throw new Error('invalid_argument: not an address');
  locked_(function () {
    if (url) props_().setProperty('moved', url); else props_().deleteProperty('moved');
    cache_().put('mv', url || '-', 60);
  });
  return { moved: url };
}

/* every property but the freeze flag: {v, at, count, props}; web sessions, reports and the status text come along (the
   backup leaves them out, a move must not log everyone out) */
function propsDump_() {
  var all = props_().getProperties(), out = {}, n = 0;
  Object.keys(all).forEach(function (k) { if (k !== 'moved') { out[k] = all[k]; n++; } });
  return { v: 1, at: Date.now(), count: n, props: out };
}

/* replaces every property but `moved` with the dump's; only on a frozen server (nothing writes meanwhile), in one write */
function propsLoad_(propsJson) {
  if (!movedTo_()) throw new Error('invalid_argument: freeze this server first (moved)');
  var props = JSON.parse(propsJson), batch = {}, n = 0;
  if (!props || typeof props !== 'object' || Array.isArray(props)) throw new Error('invalid_argument: no properties');
  Object.keys(props).forEach(function (k) {
    if (k === 'moved') return;
    if (typeof props[k] !== 'string') throw new Error('invalid_argument: ' + k + ' is not text');
    batch[k] = props[k]; n++;
  });
  var keep = props_().getProperty('moved');
  if (keep) batch.moved = keep;
  locked_(function () { props_().setProperties(batch, true); });
  return { loaded: n };
}

/* ------------------------------------------------------------------ the VM's status (for the admin view) */

function opsStatusPut_(text) {
  text = String(text || '');
  if (text.length > OPS_.STATUS_MAX) throw new Error('invalid_argument: status too long');
  JSON.parse(text);
  props_().setProperty('ops:status', JSON.stringify({ at: Date.now(), text: text }));
  return { stored: true };
}

function opsStatusGet_() {
  var s = read_('ops:status');
  if (!s) return null;
  var v = null;
  try { v = JSON.parse(s.text); } catch (e) {}
  return { at: s.at, status: v };
}

/* ------------------------------------------------------------------ opt-in reports */

/* the account's `reports` document {on, asked}: written by the web page only */
function reportsOn_(aid) {
  var d = read_(docKey_(aid, 'reports'));
  return !!(d && d.value && Number(d.value.on) === 1);
}

function reportsState_(aid) {
  var d = read_(docKey_(aid, 'reports')), v = (d && d.value) || {};
  return { on: Number(v.on) === 1 ? 1 : 0, asked: Number(v.asked) === 1 ? 1 : 0 };
}

function reportKey_(aid, device) { return 'r:' + aid + ':' + devPath_(device); }

function reportClean_(s, max) {
  return String(s == null ? '' : s).replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f]/g, ' ').slice(0, max);
}

/* drops the expired items and per-build counters of a record; null when nothing is left. `b` is {build: [sessions,
   crashes, last time]}: what the admin view's crash-free table counts (kind `start` is one session, `crash` one crash) */
function reportTrim_(rec, now) {
  var cut = now - OPS_.REPORT_DAYS * 86400000;
  rec.items = (rec.items || []).filter(function (it) { return it.at >= cut; });
  var b = rec.b || {}, keys = Object.keys(b).filter(function (k) { return Array.isArray(b[k]) && b[k][2] >= cut; });
  keys.sort(function (x, y) { return b[y][2] - b[x][2]; });
  rec.b = {};
  keys.slice(0, OPS_.REPORT_BUILDS).forEach(function (k) { rec.b[k] = b[k]; });
  if (!keys.length) delete rec.b;
  while (rec.items.length && JSON.stringify(rec).length > OPS_.REPORT_DOC) rec.items.shift();
  return rec.items.length || rec.b ? rec : null;
}

/* one session (field 0) or crash (field 1) of `build` on this device's record */
function reportBump_(rec, build, field, now) {
  var k = reportClean_(build, 24) || '?', e = (rec.b = rec.b || {})[k] || [0, 0, now];
  e[field]++;
  e[2] = now;
  rec.b[k] = e;
}

/* the crash-free table: for each platform the last STATS_BUILDS builds (by the number a build name ends in: the PC's
   commit time, the phone's 1.N) with the devices that reported them, their sessions and crashes, and the share of
   sessions that did not crash. `recs` are the stored records. A build whose devices sent no session count has
   sessions 0 and no percentage (builds from before the start reports only send crashes). */
function reportBuildStats_(recs, cut) {
  var by = { pc: {}, android: {} };
  recs.forEach(function (rec) {
    var plat = by[rec.kind];
    if (!plat || !rec.b) return;
    Object.keys(rec.b).forEach(function (k) {
      var e = rec.b[k];
      if (!Array.isArray(e) || e[2] < cut) return;
      var s = plat[k] || (plat[k] = { build: k, devices: 0, sessions: 0, crashes: 0, at: 0 });
      s.devices++; s.sessions += e[0]; s.crashes += e[1]; s.at = Math.max(s.at, e[2]);
    });
  });
  var out = {};
  Object.keys(by).forEach(function (p) {
    var rows = Object.keys(by[p]).map(function (k) {
      var s = by[p][k], m = /(\d+)$/.exec(s.build);
      s.order = m ? Number(m[1]) : 0;
      s.free = s.sessions > 0 ? Math.round(Math.max(0, s.sessions - s.crashes) * 1000 / s.sessions) / 10 : null;
      return s;
    });
    rows.sort(function (x, y) { return y.order - x.order || y.at - x.at; });
    out[p] = rows.slice(0, OPS_.STATS_BUILDS).map(function (s) {
      return { build: s.build, devices: s.devices, sessions: s.sessions, crashes: s.crashes, free: s.free };
    });
  });
  return out;
}

/* removes every expired report (at most once an hour, from the write path and the admin view) */
function reportsPurge_(force) {
  var c = cache_();
  if (!force && c.get('rp:purge')) return;
  c.put('rp:purge', '1', 3600);
  var p = props_(), all = p.getProperties(), now = Date.now();
  Object.keys(all).forEach(function (k) {
    if (k.indexOf('r:') !== 0) return;
    var rec = null;
    try { rec = reportTrim_(JSON.parse(all[k]), now); } catch (e) {}
    if (!rec) p.deleteProperty(k); else if (JSON.stringify(rec) !== all[k]) p.setProperty(k, JSON.stringify(rec));
  });
}

/* a device's report: {t: 'crash' | 'perf' | 'start', build, text}; refused unless the account turned reports on. `start`
   (a program start, no text) only counts a session of the build; `crash` also counts a crash (the build that sends it). */
function reportAdd_(me, t, build, text) {
  if (!reportsOn_(me.account)) throw new Error('invalid_argument: reports are off for this account');
  if (t !== 'crash' && t !== 'perf' && t !== 'start') throw new Error('invalid_argument: report kind is crash or perf (or start)');
  var rl = count_('rp:' + me.device, 3600000);
  if (rl.n >= OPS_.REPORT_PER_HOUR) throw new Error('busy: too many reports from this device, try later');
  rl.add();
  var now = Date.now(), key = reportKey_(me.account, me.device);
  return locked_(function () {
    var rec = read_(key);
    if (!rec) {
      var n = 0, ks = props_().getKeys();
      for (var i = 0; i < ks.length; i++) if (ks[i].indexOf('r:') === 0) n++;
      if (n >= OPS_.REPORT_DEVICES) { reportsPurge_(true); }
    }
    rec = rec || { device: me.device, kind: me.kind, name: me.name, items: [] };
    rec.name = me.name; rec.kind = me.kind;
    if (t === 'start') reportBump_(rec, build, 0, now);
    else {
      if (t === 'crash') reportBump_(rec, build, 1, now);
      rec.items.push({ at: now, t: t, build: reportClean_(build, 24), text: reportClean_(text, OPS_.REPORT_ITEM) });
    }
    rec = reportTrim_(rec, now);
    if (!rec) throw new Error('invalid_argument: report too large');
    write_(key, rec);
    reportsPurge_(false);
    return { stored: true, kept: rec.items.length };
  });
}

/* the admin view: the VM's status and every device's reports (accounts shown by a short id, not an address) */
function adminOpsView_(aid) {
  if (!isAdmin_(aid)) throw new Error('auth: 관리자만 볼 수 있어요');
  reportsPurge_(false);
  var all = props_().getProperties(), reports = [], recs = [], now = Date.now(), cut = now - OPS_.REPORT_DAYS * 86400000;
  Object.keys(all).forEach(function (k) {
    if (k.indexOf('r:') !== 0) return;
    var rec; try { rec = JSON.parse(all[k]); } catch (e) { return; }
    recs.push(rec);
    var items = (rec.items || []).filter(function (it) { return it.at >= cut; });
    if (items.length) reports.push({ account: k.split(':')[1].slice(0, 6), device: rec.device, kind: rec.kind, name: rec.name, items: items });
  });
  reports.sort(function (a, b) { return b.items[b.items.length - 1].at - a.items[a.items.length - 1].at; });
  var accounts = 0, ks = Object.keys(all);
  ks.forEach(function (k) { if (k.indexOf('a:') === 0) accounts++; });
  var contact = (typeof CONTACT_EMAIL === 'undefined') ? '' : String(CONTACT_EMAIL);
  return { ops: opsStatusGet_(), reports: reports, builds: reportBuildStats_(recs, cut), accounts: accounts, properties: ks.length, contact: contact, now: now };
}

/* ------------------------------------------------------------------ export and deletion of an account */

/* everything the server keeps for the account, as one object (the web page offers it as a JSON file) */
function accountExport_(aid) {
  var all = props_().getProperties(), acct = JSON.parse(all['a:' + aid] || 'null');
  if (!acct) throw new Error('not_found: no such account');
  var prefix = docKey_(aid, ''), docs = {}, reports = [];
  Object.keys(all).forEach(function (k) {
    if (k.indexOf(prefix) === 0) { try { docs[k.slice(prefix.length)] = JSON.parse(all[k]); } catch (e) {} }
    else if (k.indexOf('r:' + aid + ':') === 0) { try { reports.push(JSON.parse(all[k])); } catch (e) {} }
  });
  delete docs.social; delete docs.inbox;   // from before the friends' removal they may name other accounts: `social` below is the nickname
  var sessions = 0, now = Date.now();
  Object.keys(all).forEach(function (k) {
    if (k.indexOf('w:') !== 0) return;
    try { var s = JSON.parse(all[k]); if (s.a === aid && s.x > now) sessions++; } catch (e) {}
  });
  return {
    format: 'aimon-account-export', version: 1, exportedAt: now,
    account: { id: aid, email: acct.email || '', created: acct.c || 0 },
    devices: Object.keys(acct.devs).map(function (id) {
      var d = acct.devs[id];
      return { device: id, kind: d.kind, name: d.name, created: d.c || 0, seen: d.s || 0 };
    }),
    documents: docs,
    reports: reports,
    social: socialExport_(aid),
    ideas: socialIdeasExport_(aid),
    webSessions: sessions,
    notes: ['Device keys and the relay channel secret are credentials and are not included; the server stores only a hash of each key.',
            'Documents are stored as {seq, value, at, by}; `value` is what the app wrote.']
  };
}

/* deletes the account and everything of it; `confirm` must be the typed phrase. The paid-payment records (`pay:`) are
   not tied to an address and stay (legal retention, docs/SERVER.md "Paid coins"); published community modules are
   public content and stay. */
var DELETE_PHRASE_ = '계정 삭제';

function accountDelete_(aid, confirm) {
  /* the phrase of any language is accepted (the page shows the one of its own language); the error names the account's */
  var typed = String(confirm || '').trim();
  if (typed !== DELETE_PHRASE_ && typed !== MSG_.en['phrase.delete'] && typed !== MSG_.ja['phrase.delete'])
    throw new Error('invalid_argument: ' + T_('e.deletePhrase', { phrase: T_('phrase.delete') }));
  return locked_(function () {
    var p = props_(), acct = read_('a:' + aid);
    if (!acct) throw new Error('not_found: no such account');
    var all = p.getProperties(), gone = 0;
    var drop = {};
    socialPurge_(aid);   // its ideas and invite codes, and old friends' links to it (Social.js)
    all = p.getProperties();
    Object.keys(acct.devs).forEach(function (id) { drop['d:' + acct.devs[id].k] = 1; });
    Object.keys(all).forEach(function (k) {
      if (k === 'a:' + aid || k === 'q:' + aid || k === 'pc:' + aid || k.indexOf('o:' + aid + ':') === 0 ||
          k.indexOf('r:' + aid + ':') === 0 || k.indexOf('at:' + aid + ':') === 0) drop[k] = 1;
      else if (k.indexOf('d:') === 0) { try { if (JSON.parse(all[k]).a === aid) drop[k] = 1; } catch (e) {} }
      else if (k.indexOf('w:') === 0) { try { if (JSON.parse(all[k]).a === aid) drop[k] = 1; } catch (e) {} }
    });
    if (acct.email && all[googleKey_(acct.email)] === aid) drop[googleKey_(acct.email)] = 1;
    Object.keys(drop).forEach(function (k) { if (all[k] !== undefined || k === 'a:' + aid) { p.deleteProperty(k); gone++; } });
    delete PENDING_[aid];
    cache_().remove('q:' + aid);
    return { deleted: true, removed: gone };
  });
}
