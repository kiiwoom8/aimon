/* Community species ideas and the nickname shown on them (docs/SERVER.md "Species ideas").
 *
 * One scope with Code.js, Pvp.js and Ops.js. Friends, visits, gifts and friend notes were removed (Kim 2026-12-04:
 * "remove ... friends system ... which is unneeded"); the device calls they used answer empty in Code.js for old builds.
 * Documents written here, by the server only (SERVER_DOCS_, `put` refuses it):
 *   social  {nick, sub: [ms]}   the nickname on this account's ideas and the times of its recent submissions. Accounts
 *           from before the removal may still hold friend fields (friends, blocked, inv, ...): never read, dropped the next
 *           time the document is written, and `get` and `wait` never hand the document out (those fields name accounts).
 * Properties outside the documents: `sg:<id>` a community idea; `si:<hash>` an invite code of the removed friends (each
 * expires within 48 hours; socialSync_ deletes expired ones).
 * Images of ideas live on the VM (web/social.py); this file only signs short tickets for it and lists what is live.
 *
 * Every user-facing sentence of this file is in SOCIAL_TEXT_ (one table, for a later translation). */

var SOCIAL_ = {
  NICK_MIN: 2, NICK_MAX: 12,
  IDEA_NAME: 24, IDEA_DESC: 300, IDEA_TEMPER: 40, IDEA_IMAGES: 3, IDEA_IMAGE_BYTES: 1048576,
  IDEA_PER_WEEK: 3, IDEA_LIVE_MAX: 120, IDEA_PENDING_PER_ACCOUNT: 6, IDEA_REPORTS: 3, IDEA_REASON: 120,
  IDEA_READY_MS: 3600000,                // an idea whose images were never confirmed is dropped after an hour
  UP_TTL: 20 * 60000, IMG_TTL: 3600000, EXPORT_IMG_TTL: 86400000
};

/* the table is in I18n.js (ids 'soc.<key>'): the Korean text, English and Japanese */
var SOCIAL_TEXT_ = (function (o) {   // reads I18n.js's table in the request's language
  ['nickBad', 'ideaText', 'ideaImages', 'ideaWeek', 'ideaPending', 'ideaFull', 'ideaGone', 'ideaOwn', 'ideaVerdict', 'ideaReason', 'adminOnly', 'monthNotApproved'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('soc.' + k); } }); });
  return o;
})({});

function socialErr_(kind, key) { return new Error(kind + ': ' + SOCIAL_TEXT_[key]); }

/* ---------------------------------------------------------------- the nickname */

/* the account's own `social` document: only the fields this file still uses */
function socialOf_(aid) {
  var v = docValue_(aid, 'social') || {};
  return { nick: String(v.nick || ''), sub: Array.isArray(v.sub) ? v.sub : [] };
}

function socialSave_(aid, soc, by) {
  commit_(aid, null, [], { social: { nick: soc.nick, sub: soc.sub } }, by || 'social');
}

function socialNick_(raw) {
  var s = String(raw === undefined || raw === null ? '' : raw);
  if (/[\u0000-\u001f\u007f-\u009f‪-‮⁦-⁩@]/.test(s)) throw socialErr_('invalid_argument', 'nickBad');
  s = s.trim().replace(/\s+/g, ' ');
  var n = Array.from(s).length;
  if (n < SOCIAL_.NICK_MIN || n > SOCIAL_.NICK_MAX) throw socialErr_('invalid_argument', 'nickBad');
  return s;
}

/* the name shown on this account's ideas; answers the ideas view (ideaList_) */
function setNick_(aid, by, nick) {
  rateLimit_('socialset', aid, by);
  nick = socialNick_(nick);
  locked_(function () {
    var soc = socialOf_(aid);
    if (soc.nick === nick) return;
    soc.nick = nick;
    socialSave_(aid, soc, by);
  });
  return ideaList_(aid);
}

/* ---------------------------------------------------------------- community species ideas */

function ideaText_(s, max, optional) {
  s = String(s === undefined || s === null ? '' : s);
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f‪-‮⁦-⁩]/.test(s)) throw socialErr_('invalid_argument', 'ideaText');
  s = s.trim();
  var n = Array.from(s).length;
  if ((!s && !optional) || n > max) throw socialErr_('invalid_argument', 'ideaText');
  return s;
}

function ideaKey_(id) { return 'sg:' + id; }
function ideaId_(id) {
  if (typeof id !== 'string' || !/^[0-9a-f]{16}$/.test(id)) throw socialErr_('invalid_argument', 'ideaGone');
  return id;
}

/* the live ideas, {id: record}, in one read of the store */
function ideasAll_() {
  var all = props_().getProperties(), out = {};
  Object.keys(all).forEach(function (k) {
    if (k.indexOf('sg:') !== 0) return;
    try { out[k.slice(3)] = JSON.parse(all[k]); } catch (e) {}
  });
  return out;
}

function upSig_(id, i, exp) { return opsHmac_('idea-up\n' + id + '\n' + i + '\n' + exp); }
function imgSig_(id, i, exp) { return opsHmac_('idea-img\n' + id + '\n' + i + '\n' + exp); }
function imgUrl_(id, i, ttl) {
  var exp = Date.now() + ttl;
  try { return '/social/img/' + id + '/' + i + '?e=' + exp + '&s=' + imgSig_(id, i, exp); } catch (e) { return ''; }   // no BACKUP_SECRET: no pictures
}

/* drops ideas whose images were never confirmed (the upload was abandoned) */
function ideasPurge_(all) {
  var now = Date.now();
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready && now - Number(r.at) > SOCIAL_.IDEA_READY_MS) { props_().deleteProperty(ideaKey_(id)); delete all[id]; }
  });
}

/* step 1 of a submission: the text is checked here, the images go to the VM with the returned tickets */
function ideaCreate_(aid, by, draft) {
  rateLimit_('idea', aid, by);
  if (!draft || typeof draft !== 'object') throw socialErr_('invalid_argument', 'ideaText');
  var name = ideaText_(draft.name, SOCIAL_.IDEA_NAME), desc = ideaText_(draft.desc, SOCIAL_.IDEA_DESC),
      temper = ideaText_(draft.temper, SOCIAL_.IDEA_TEMPER, true), count = Math.floor(Number(draft.images) || 0);
  if (count < 0 || count > SOCIAL_.IDEA_IMAGES) throw socialErr_('invalid_argument', 'ideaImages');
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid), all = ideasAll_();
    ideasPurge_(all);
    soc.sub = soc.sub.filter(function (t) { return now - Number(t) < 7 * 86400000; });
    if (soc.sub.length >= SOCIAL_.IDEA_PER_WEEK) throw socialErr_('busy', 'ideaWeek');
    var ids = Object.keys(all), pending = 0;
    ids.forEach(function (id) { if (all[id].by === aid && all[id].st === 'pending') pending++; });
    if (pending >= SOCIAL_.IDEA_PENDING_PER_ACCOUNT) throw socialErr_('busy', 'ideaPending');
    if (ids.length >= SOCIAL_.IDEA_LIVE_MAX) throw socialErr_('busy', 'ideaFull');
    var id;
    do { id = random_().slice(0, 16); } while (all[id]);
    write_(ideaKey_(id), { id: id, by: aid, nick: soc.nick || '', name: name, desc: desc, temper: temper, n: count,
      st: 'pending', ready: false, at: now, rep: [] });
    soc.sub.push(now);
    socialSave_(aid, soc, by);
    var exp = now + SOCIAL_.UP_TTL, uploads = [];
    for (var i = 0; i < count; i++) uploads.push({ i: i, e: exp, s: upSig_(id, i, exp) });
    return { id: id, uploads: uploads, maxBytes: SOCIAL_.IDEA_IMAGE_BYTES };
  });
}

/* step 2: the page says how many images the VM took; the idea then waits for the admin */
function ideaFinish_(aid, id, count) {
  id = ideaId_(id);
  count = Math.floor(Number(count) || 0);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.by !== aid) throw socialErr_('not_found', 'ideaGone');
    if (!r.ready) {
      r.n = Math.max(0, Math.min(r.n, count));
      r.ready = true;
      write_(ideaKey_(id), r);
    }
    return ideaList_(aid);
  });
}

/* 이달의 아이디어 (idea of the month): the admin marks one approved idea per Korea month; the pick is the property `sgm:<yyyy-mm>`
   (an idea id). Everyone sees the month's pick in the ideas view; the admin also gets an English brief to paste into ChatGPT. */
function ideaMonthKey_(now) { return 'sgm:' + koreaDay_(now).slice(0, 7); }

/* the month's idea record while it is still shown (approved and not hidden by reports), else null */
function ideaMonthRec_(now) {
  var id = props_().getProperty(ideaMonthKey_(now)), r = id ? read_(ideaKey_(id)) : null;
  return r && r.ready && r.st === 'approved' && r.rep.length < SOCIAL_.IDEA_REPORTS ? r : null;
}

function ideaMonthView_(aid, now) {
  var r = ideaMonthRec_(now);
  return { ym: koreaDay_(now).slice(0, 7), idea: r ? ideaPub_(r, aid) : null };
}

/* the brief for the image tool, in English (the art rules of CLAUDE.md and docs/SPECIES.md): the admin pastes it into ChatGPT
   together with the ruler sheet and the two style references; credit is the submitter's nickname for species.json `credit` */
function ideaBrief_(r) {
  var imgs = [];
  for (var i = 0; i < r.n; i++) imgs.push(imgUrl_(r.id, i, SOCIAL_.EXPORT_IMG_TTL));
  var lines = ['Aimon species brief: the idea of ' + koreaDay_(Date.now()).slice(0, 7),
    '',
    'Name: ' + r.name,
    'Description: ' + r.desc,
    'Temper: ' + (r.temper || '(none given)'),
    'Reference pictures from the player (' + imgs.length + '): ' + (imgs.length ? imgs.join(' ') : '(none)'),
    '',
    'Art rules:',
    '- An original design: not based on the character, name or evolution line of any existing franchise. Use the pictures above only as references for the idea.',
    '- Draw it on the ruler sheet made by tools/aimon_sheet_canvas.py (attach that sheet): the ruler sets one head size in every drawing.',
    '- Style references: Nyamo and Dambi (attach their reference images): same line weight, colouring, proportions and face language.',
    '- Do not draw it in code or SVG; the drawings come from the image tool only.',
    '',
    'Credit: ' + (r.nick || '(anonymous: no credit line)') + ' (species.json "credit")'];
  return { text: lines.join('\n'), credit: r.nick || '', id: r.id, name: r.name };
}

/* admin: mark an approved idea as the month's idea (id '' = take the mark back); answers the admin view */
function ideaMonth_(aid, id) {
  if (!isAdmin_(aid)) throw socialErr_('auth', 'adminOnly');
  id = String(id || '');
  return locked_(function () {
    var key = ideaMonthKey_(Date.now());
    if (!id) props_().deleteProperty(key);
    else {
      id = ideaId_(id);
      var r = read_(ideaKey_(id));
      if (!r || !r.ready) throw socialErr_('not_found', 'ideaGone');
      if (r.st !== 'approved' || r.rep.length >= SOCIAL_.IDEA_REPORTS) throw socialErr_('invalid_argument', 'monthNotApproved');
      props_().setProperty(key, id);
    }
    return ideaAdmin_(aid);
  });
}

function ideaPub_(r, me, ttl) {
  var imgs = [];
  for (var i = 0; i < r.n; i++) imgs.push(imgUrl_(r.id, i, ttl || SOCIAL_.IMG_TTL));
  return { id: r.id, nick: r.nick || T_('soc.anon'), name: r.name, desc: r.desc, temper: r.temper, imgs: imgs, at: r.at,
    mine: r.by === me, reported: r.rep.indexOf(repHash_(me)) >= 0 };
}

function repHash_(aid) { return hash_('idearep\n' + aid).slice(0, 10); }

function ideaList_(aid) {
  var all = ideasAll_(), now = Date.now(), soc = socialOf_(aid), pub = [], mine = [];
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready) return;
    if (r.st === 'approved' && r.rep.length < SOCIAL_.IDEA_REPORTS) pub.push(ideaPub_(r, aid));
    if (r.by === aid) {
      var m = ideaPub_(r, aid);
      m.st = r.st; m.reason = (r.rev && r.rev.reason) || ''; m.hidden = r.st === 'approved' && r.rep.length >= SOCIAL_.IDEA_REPORTS;
      mine.push(m);
    }
  });
  pub.sort(function (a, b) { return b.at - a.at; });
  mine.sort(function (a, b) { return b.at - a.at; });
  var recent = soc.sub.filter(function (t) { return now - Number(t) < 7 * 86400000; });
  var month = ideaMonthView_(aid, now);
  pub.forEach(function (o) { o.pick = !!month.idea && o.id === month.idea.id; });
  return { now: now, month: month, pub: pub, mine: mine, week: SOCIAL_.IDEA_PER_WEEK, used: recent.length,
    nextAt: recent.length >= SOCIAL_.IDEA_PER_WEEK ? Math.min.apply(null, recent) + 7 * 86400000 : 0,
    imageMax: SOCIAL_.IDEA_IMAGE_BYTES, nick: soc.nick };
}

function ideaReport_(aid, by, id) {
  rateLimit_('ideareport', aid, by);
  id = ideaId_(id);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.st !== 'approved') throw socialErr_('not_found', 'ideaGone');
    if (r.by === aid) throw socialErr_('invalid_argument', 'ideaOwn');
    var h = repHash_(aid);
    if (r.rep.indexOf(h) < 0) { r.rep.push(h); write_(ideaKey_(id), r); }   // distinct accounts only
    return ideaList_(aid);
  });
}

function ideaDelete_(aid, id) {
  id = ideaId_(id);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.by !== aid) throw socialErr_('not_found', 'ideaGone');
    props_().deleteProperty(ideaKey_(id));   // the VM drops the images at its next sync
    return ideaList_(aid);
  });
}

function ideaAdmin_(aid) {
  if (!isAdmin_(aid)) throw socialErr_('auth', 'adminOnly');
  var all = ideasAll_(), out = [];
  ideasPurge_(all);
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready) return;
    var o = ideaPub_(r, aid);
    o.st = r.st; o.reports = r.rep.length; o.hidden = r.st === 'approved' && r.rep.length >= SOCIAL_.IDEA_REPORTS;
    o.reason = (r.rev && r.rev.reason) || '';
    out.push(o);
  });
  out.sort(function (a, b) { return b.at - a.at; });
  var now = Date.now(), pick = ideaMonthRec_(now), month = ideaMonthView_(aid, now);
  out.forEach(function (o) { o.pick = !!pick && o.id === pick.id; });
  if (pick) month.brief = ideaBrief_(pick);
  return { now: now, month: month, ideas: out };
}

function ideaReview_(aid, id, verdict, reason) {
  if (!isAdmin_(aid)) throw socialErr_('auth', 'adminOnly');
  id = ideaId_(id);
  verdict = String(verdict || '');
  if (['approve', 'reject', 'restore', 'delete'].indexOf(verdict) < 0) throw socialErr_('invalid_argument', 'ideaVerdict');
  if (verdict === 'reject') {
    reason = String(reason || '').trim();
    if (!reason) throw socialErr_('invalid_argument', 'ideaReason');
    reason = ideaText_(reason, SOCIAL_.IDEA_REASON);
  } else reason = '';
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r) throw socialErr_('not_found', 'ideaGone');
    if (verdict === 'delete') props_().deleteProperty(ideaKey_(id));
    else {
      if (verdict === 'approve') { r.st = 'approved'; r.rev = { at: Date.now() }; r.rep = []; }
      else if (verdict === 'reject') { r.st = 'rejected'; r.rev = { at: Date.now(), reason: reason }; }
      else r.rep = [];   // restore: a hidden idea is shown again
      write_(ideaKey_(id), r);
    }
    return ideaAdmin_(aid);
  });
}

/* the VM asks which idea ids are live, so it can delete the images of removed ones (signed, once) */
function socialSync_(ts, sig) {
  opsVerify_(['socialsync', String(ts)], ts, sig);
  var all = ideasAll_(), p = props_(), props = p.getProperties(), now = Date.now();
  ideasPurge_(all);
  Object.keys(props).forEach(function (k) {   // the removed friends' invite codes, once expired (48 hours at most)
    if (k.indexOf('si:') !== 0) return;
    try { if (!(Number(JSON.parse(props[k]).exp) > now)) p.deleteProperty(k); } catch (e) { p.deleteProperty(k); }
  });
  return { now: now, ids: Object.keys(all) };
}

/* the nickname for the data export (the raw `social` document may still name other accounts, so the export leaves it out) */
function socialExport_(aid) {
  return { nick: socialOf_(aid).nick };
}

/* an account's own ideas for the data export, with image links good for a day */
function socialIdeasExport_(aid) {
  var all = ideasAll_(), out = [];
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (r.by !== aid) return;
    var p = ideaPub_(r, aid, SOCIAL_.EXPORT_IMG_TTL);
    out.push({ id: r.id, name: r.name, desc: r.desc, temper: r.temper, status: r.st, reason: (r.rev && r.rev.reason) || '',
      submitted: r.at, images: p.imgs.map(function (u) { return u; }), reports: r.rep.length });
  });
  return out;
}

/* when an account goes (deletion, or its last device leaving): its ideas and invite codes go, and every account whose
   `social` document from before the friends' removal still names it (friends, blocked) is rewritten to nick and sub. One
   read of the store; runs inside the caller's lock; the images follow at the VM's next sync. */
function socialPurge_(aid) {
  var p = props_(), all = p.getProperties();
  Object.keys(all).forEach(function (k) {
    try {
      if (k.indexOf('si:') === 0 && JSON.parse(all[k]).a === aid) p.deleteProperty(k);
      else if (k.indexOf('sg:') === 0 && JSON.parse(all[k]).by === aid) p.deleteProperty(k);
      else if (k.indexOf('o:') === 0 && /:social$/.test(k) && k !== docKey_(aid, 'social') && all[k].indexOf('"' + aid + '"') >= 0) {
        var other = k.slice(2, -':social'.length);
        if (read_('a:' + other)) socialSave_(other, socialOf_(other), 'social');
      }
    } catch (e) {}
  });
}
