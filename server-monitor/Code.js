/* Aimon monitor (docs/SERVER.md "Status page and alerts"): a time-driven Apps Script that probes the public pieces every
 * few minutes and emails the admin when one of them goes down or comes back, through Apps Script's own MailApp (no
 * new service). A separate project (server-monitor/, like server-login/), because UrlFetchApp, MailApp and ScriptApp
 * need OAuth scopes that the API project (server/) deliberately does not have: adding them there would make its
 * deployed web app ask the owner for consent again. It is not a web app and holds no account data.
 *
 * Probes (all public, nothing signed in):
 *   api     GET <API>?hello=1 answers "Aimon server <n>"
 *   web     GET <WEB> answers 200 with the page
 *   relay   GET <WEB>relay/ping answers {"ok":true}
 *   backup  GET <WEB>status.json (written by the VM's health check, docs/SERVER.md): its backup.last (unix seconds) is
 *           not older than BACKUP_MAX_AGE_S; a missing or unreadable file is "unknown", never an alert
 * A probe is DOWN after FAILS_TO_DOWN failed runs in a row and UP again after one good run. Mail is sent when the
 * stable state differs from the last mailed one (so only on a state change), at most one mail per MAIL_GAP_MS and
 * MAX_MAILS_PER_DAY a day; a change that waits for the gap goes out in the next run that is allowed.
 *
 * Setup once (by the owner, who is the admin): create the project (`clasp create --type standalone`, put the script id
 * in server-monitor/.clasp.json), `clasp push`, open it in the Apps Script editor, run `setupMonitor` and approve the
 * scopes (external requests, send mail, triggers). `testMail` sends one test mail. The mail goes to the Script
 * Property ADMIN_EMAIL, else to the account that owns the script.
 */

var CFG = {
  API: 'https://aimon-132-145-120-208.sslip.io/api',   // the VM's API (web/api/aimon-api.mjs); GET ?hello=1 is answered in both modes
  WEB: 'https://aimon-132-145-120-208.sslip.io/',
  EVERY_MIN: 5,
  FAILS_TO_DOWN: 2,
  MAIL_GAP_MS: 30 * 60000,
  MAX_MAILS_PER_DAY: 12,
  BACKUP_MAX_AGE_S: 36 * 3600,
  NAMES: { api: 'API', web: '웹 페이지', relay: '릴레이', backup: '백업', synthetic: 'API·릴레이 왕복' }
};

/* ------------------------------------------------------------------ pure logic (tools/monitor_test.mjs) */

/* probes: {api: true|false|null, ...} (null = unknown, left as it was). state: {c: {name: {fails, down}}, notified:
   {name: 'up'|'down'}, mails: [ms...]}. Returns {state, mail: null | {changes: [{name, to}]}}. */
function step_(state, probes, now, cfg) {
  var s = JSON.parse(JSON.stringify(state || {}));
  s.c = s.c || {}; s.notified = s.notified || {}; s.mails = (s.mails || []).filter(function (t) { return now - t < 86400000; });
  Object.keys(probes).forEach(function (name) {
    var up = probes[name], c = s.c[name] || (s.c[name] = { fails: 0, down: false });
    if (up === null) return;
    if (up) { c.fails = 0; c.down = false; }
    else { c.fails++; if (c.fails >= cfg.FAILS_TO_DOWN) c.down = true; }
  });
  var changes = [];
  Object.keys(s.c).forEach(function (name) {
    var now_ = s.c[name].down ? 'down' : 'up', was = s.notified[name] || 'up';
    if (now_ !== was) changes.push({ name: name, to: now_ });
  });
  var last = s.mails.length ? s.mails[s.mails.length - 1] : 0;
  if (!changes.length || now - last < cfg.MAIL_GAP_MS || s.mails.length >= cfg.MAX_MAILS_PER_DAY) return { state: s, mail: null };
  changes.forEach(function (ch) { s.notified[ch.name] = ch.to; });
  s.mails.push(now);
  return { state: s, mail: { changes: changes } };
}

function mailText_(changes, cfg, state) {
  var lines = changes.map(function (ch) { return (ch.to === 'down' ? 'DOWN  ' : 'UP    ') + (cfg.NAMES[ch.name] || ch.name); });
  var down = Object.keys(state.c).filter(function (n) { return state.c[n].down; }).map(function (n) { return cfg.NAMES[n] || n; });
  return {
    subject: '[Aimon] ' + (down.length ? down.join(', ') + ' 중단' : '모두 정상'),
    body: lines.join('\n') + '\n\n지금 중단: ' + (down.join(', ') || '없음') + '\n상태 페이지: ' + cfg.WEB + 'status.html\n' +
      '(Apps Script server-monitor, ' + cfg.EVERY_MIN + '분마다 확인. 같은 상태는 다시 알리지 않아요.)'
  };
}

/* ------------------------------------------------------------------ probes */

function fetch_(url) {
  try { return UrlFetchApp.fetch(url, { muteHttpExceptions: true, followRedirects: true, validateHttpsCertificates: true }); }
  catch (e) { return null; }
}

function probes_() {
  var out = {}, r;
  r = fetch_(CFG.API + '?hello=1');
  out.api = !!r && r.getResponseCode() === 200 && /^Aimon server/.test(r.getContentText());
  r = fetch_(CFG.WEB);
  out.web = !!r && r.getResponseCode() === 200 && r.getContentText().length > 1000;
  r = fetch_(CFG.WEB + 'relay/ping');
  out.relay = !!r && r.getResponseCode() === 200 && /"ok"\s*:\s*true/.test(r.getContentText());
  out.backup = null;   // unknown unless the VM wrote status.json
  out.synthetic = null;
  r = fetch_(CFG.WEB + 'status.json');
  if (r && r.getResponseCode() === 200) {
    try {
      var j = JSON.parse(r.getContentText());
      if (j && j.backup && Number(j.backup.last) > 0) out.backup = (Date.now() / 1000 - Number(j.backup.last)) <= CFG.BACKUP_MAX_AGE_S && j.backup.ok !== false;
      if (j && j.probes) out.synthetic = j.probes.ok !== false;   // the VM's synthetic API and relay round trips (web/aimon-ops.py)
    } catch (e) { /* unreadable: unknown */ }
  }
  return out;
}

/* ------------------------------------------------------------------ entry points */

function check() {
  var props = PropertiesService.getScriptProperties();
  var lock = LockService.getScriptLock();
  if (!lock.tryLock(30000)) return;
  try {
    var state = JSON.parse(props.getProperty('mon') || '{}');
    var res = step_(state, probes_(), Date.now(), CFG);
    if (res.mail) {
      var m = mailText_(res.mail.changes, CFG, res.state);
      MailApp.sendEmail(props.getProperty('ADMIN_EMAIL') || Session.getEffectiveUser().getEmail(), m.subject, m.body);
    }
    props.setProperty('mon', JSON.stringify(res.state));
  } finally { lock.releaseLock(); }
}

function setupMonitor() {
  ScriptApp.getProjectTriggers().forEach(function (t) { if (t.getHandlerFunction() === 'check') ScriptApp.deleteTrigger(t); });
  ScriptApp.newTrigger('check').timeBased().everyMinutes(CFG.EVERY_MIN).create();
  check();
}

function testMail() {
  var to = PropertiesService.getScriptProperties().getProperty('ADMIN_EMAIL') || Session.getEffectiveUser().getEmail();
  MailApp.sendEmail(to, '[Aimon] 테스트', '아이몬 모니터가 메일을 보낼 수 있어요.\n' + CFG.WEB + 'status.html');
}
