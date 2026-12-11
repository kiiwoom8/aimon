/* 달력 (the calendar of 메모), docs/SERVER.md "달력".
 *
 * `cal` {items, reqs, tz, sync, gone, g}: the account's events, shown in the 달력 tab beside 할 일 and 메모 on the PC, the phone and
 * the web page. Server-only (`put` refuses it, `get` answers with a pointer to `calList`, `wait` and `status` carry only its seq:
 * a calendar of 5,000 events must not be downloaded by every device at every change). Every change is calAdd / calSet / calDel with
 * a request id (a repeat is answered, never done twice), validated here; merged per event.
 *
 * Event {id e+8hex, title <= 200, day 'YYYY-MM-DD' (the account's wall clock, `tz`), t 'HH:MM' or '' (all day), mins (a timed
 * event's length), endDay (an all-day event's last day, '' = one day), rep '' | day | week | month | year (every 1), until (the last
 * day of a repeat), ex (days left out of a repeat), note <= 2000, color 0-11 (Google's colorId), rem (minutes before; -1 none),
 * ro (1: read-only, came from Google in a shape this calendar cannot write back), upd (ms of the last edit), rev (document seq of the last
 * edit), gid (the Google event id), etag, gsync (the `upd` Google has), gup (Google's `updated`), gh (what this copy held of
 * title / note / reminder when Google last agreed: {t, n (hashes), r}; a push leaves out what still equals it, so a colour change never
 * cuts a long description or drops reminders this calendar cannot show)}.
 *
 * Google sync (`sync` 'google'; default 'aimon' works with nothing connected). This file decides every rule; web/agenda.py only
 * speaks to Google (`/agenda/gcal`) and the API host runs the cycle (web/api/cal-cycle.mjs): calSyncPlan_ says what to push,
 * calSyncApply_ takes what came back. Rules (PLAN.md section 4, 연우's #13): an event of ours gets the Google id 'am' + its id, so a
 * retry never doubles; every write carries If-Match (the event's etag) and PATCHes, so what Aimon does not hold (guests, links)
 * stays; the newer edit wins; a delete wins only over an unchanged event; a 410 (the sync token is gone) replaces only the remote
 * snapshot, never a local event or the outbox; going back to 'aimon' deletes nothing on Google; a lapsed grant is `g.err` 'lapsed'
 * and loses nothing. A repeat Aimon cannot write back (count, interval, several weekdays, exceptions) arrives `ro`: shown, never pushed. */

var CAL_ = {
  MAX: 5000, TITLE: 200, NOTE: 2000, BYTES: 3 * 1024 * 1024, REQ_KEEP: 30, RANGE: 400, OCC: 3000, REM_MAX: 40320, EX_MAX: 100,
  MINS_MAX: 10080, SPAN_MAX: 366, PAST_DAYS: 5 * 366, FUTURE_DAYS: 10 * 366, OPS: 40, GONE_MAX: 500, FIRES: 20, DEF_MINS: 60, DEF_REM: 10,
  PARSE: 300, PAIRS: 4000, LIST_BYTES: 600000, NOTES_BYTES: 200000, REPS: { '': 1, day: 1, week: 1, month: 1, year: 1 }
};

function calErr_(kind, key) { return new Error(kind + ': ' + T_('cal.' + key, { n: CAL_.MAX, c: CAL_.TITLE, m: CAL_.NOTE })); }

/* ------------------------------------------------------------------ days and times */

function calN_(key) {
  var m = /^(\d{4})-(\d\d)-(\d\d)$/.exec(String(key));
  if (!m) return NaN;
  var t = Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3]));
  return new Date(t).toISOString().slice(0, 10) === key ? Math.round(t / 86400000) : NaN;
}
function calKey_(n) { return new Date(n * 86400000).toISOString().slice(0, 10); }
function calToday_(now, tz) { var p = alarmParts_(now, tz); return Math.round(Date.UTC(p.y, p.m - 1, p.d) / 86400000); }
function calHM_(t) { var m = /^([01]\d|2[0-3]):([0-5]\d)$/.exec(String(t)); return m ? { h: Number(m[1]), i: Number(m[2]) } : null; }
/* the ms of a day's clock time in the account's zone ('' = the day's start) */
function calMs_(key, t, tz) {
  var d = /^(\d{4})-(\d\d)-(\d\d)$/.exec(key), c = calHM_(t) || { h: 0, i: 0 };
  return alarmMs_(Number(d[1]), Number(d[2]), Number(d[3]), c.h, c.i, tz);
}
function calInt_(v, lo, hi, bad) {
  var n = Number(v);
  if (v === '' || v === null || typeof v === 'boolean' || !isFinite(n) || Math.floor(n) !== n || n < lo || n > hi) throw calErr_('invalid_argument', bad);
  return n;
}

/* ------------------------------------------------------------------ the document */

var CAL_ID_RE_ = /^e[0-9a-f]{8}$/;

function calItem_(it) {
  if (!it || !CAL_ID_RE_.test(String(it.id)) || typeof it.title !== 'string' || isNaN(calN_(it.day))) return null;
  var o = { id: it.id, title: it.title, day: it.day, t: calHM_(it.t) ? it.t : '', mins: Math.max(0, Math.min(CAL_.MINS_MAX, Number(it.mins) || 0)),
    endDay: !isNaN(calN_(it.endDay)) && calN_(it.endDay) > calN_(it.day) ? it.endDay : '', rep: CAL_.REPS[it.rep] ? String(it.rep || '') : '',
    until: !isNaN(calN_(it.until)) ? it.until : '', ex: Array.isArray(it.ex) ? it.ex.filter(function (x) { return !isNaN(calN_(x)); }).slice(0, CAL_.EX_MAX) : [],
    note: String(it.note || ''), color: Math.max(0, Math.min(11, Number(it.color) || 0)), rem: Number.isFinite(Number(it.rem)) ? Math.max(-1, Math.min(CAL_.REM_MAX, Math.floor(Number(it.rem)))) : -1,
    ro: Number(it.ro) ? 1 : 0, upd: Number(it.upd) || 0, rev: Number(it.rev) || 0, gid: String(it.gid || ''), etag: String(it.etag || ''),
    gsync: Number(it.gsync) || 0, gup: Number(it.gup) || 0, nc: Number(it.nc) ? 1 : 0,
    gh: it.gh && typeof it.gh === 'object' && typeof it.gh.t === 'string' && typeof it.gh.n === 'string' && Number.isFinite(Number(it.gh.r)) ? { t: it.gh.t, n: it.gh.n, r: Number(it.gh.r) } : null };
  if (o.t) o.endDay = ''; else o.mins = 0;
  return o;
}

function calDoc_(aid) {
  var v = docValue_(aid, 'cal') || {}, items = [], g = v.g && typeof v.g === 'object' ? v.g : {};
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) { var o = calItem_(it); if (o) items.push(o); });
  return { items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [], tz: alarmTz_(v.tz) || '', sync: v.sync === 'google' ? 'google' : 'aimon',
    gone: (Array.isArray(v.gone) ? v.gone : []).filter(function (x) { return x && /^[a-v0-9]{5,100}$/.test(String(x.gid)); })
      .map(function (x) { return { gid: String(x.gid), etag: String(x.etag || ''), at: Number(x.at) || 0, ins: x.ins ? 1 : 0 }; }).slice(0, CAL_.GONE_MAX),
    g: { tok: String(g.tok || ''), last: Number(g.last) || 0, err: String(g.err || ''), bad: Number(g.bad) || 0 } };
}

/* writes the document; `touched` (an event) gets the new seq as its `rev` */
function calSave_(aid, doc, by, now, touched) {
  var value = { items: doc.items, reqs: doc.reqs, tz: doc.tz, sync: doc.sync, gone: doc.gone, g: doc.g };
  if (Utilities.newBlob(JSON.stringify(value)).getBytes().length > CAL_.BYTES) throw calErr_('busy', 'bytes');
  var n = bump_(aid);
  if (touched) touched.rev = n;
  write_(docKey_(aid, 'cal'), { seq: n, value: value, at: now, by: by });   // `value` holds the same objects: the rev is in it
  return n;
}

function calSeq_(aid) { var d = read_(docKey_(aid, 'cal')); return d ? Number(d.seq) || 0 : 0; }
function calTz_(doc) { return doc.tz || ALARMS_.TZ; }

/* ------------------------------------------------------------------ repeats */

function calSpan_(it) {
  if (it.t) { var c = calHM_(it.t); return Math.floor((c.h * 60 + c.i + Math.max(it.mins, 1) - 1) / 1440); }
  return it.endDay ? calN_(it.endDay) - calN_(it.day) : 0;
}

/* the days an event starts on within [from, to] (day numbers), repeats expanded */
function calStarts_(it, from, to) {
  var n0 = calN_(it.day), span = calSpan_(it), out = [], until = it.until ? calN_(it.until) : 1e9, ex = {};
  it.ex.forEach(function (x) { ex[x] = 1; });
  function put(n) { if (n >= from - span && n <= to && n <= until && !ex[calKey_(n)] && out.length < CAL_.OCC) out.push(n); }
  if (!it.rep) { put(n0); return out; }
  if (it.rep === 'day' || it.rep === 'week') {
    var step = it.rep === 'day' ? 1 : 7, k = Math.max(0, Math.ceil((from - span - n0) / step));
    for (var n = n0 + k * step; n <= to && n <= until && out.length < CAL_.OCC; n += step) put(n);
    return out;
  }
  var b = new Date(n0 * 86400000), by = b.getUTCFullYear(), bm = b.getUTCMonth(), bd = b.getUTCDate();
  var f = new Date((from - span) * 86400000), months = (f.getUTCFullYear() - by) * 12 + f.getUTCMonth() - bm - 1, mstep = it.rep === 'year' ? 12 : 1;
  months = Math.max(0, Math.floor(months / mstep) * mstep);
  for (; out.length < CAL_.OCC; months += mstep) {
    var y = by + Math.floor((bm + months) / 12), m = (bm + months) % 12, t = Date.UTC(y, m, bd);
    if (t / 86400000 > to || t / 86400000 > until) break;
    if (new Date(t).getUTCMonth() === m) put(Math.round(t / 86400000));   // a day the month lacks (the 31st) is skipped, as Google does
  }
  return out;
}

function calOcc_(it, n, tz) {
  var n0 = calN_(it.day), span = calSpan_(it);
  return { id: it.id, day: calKey_(n), t: it.t, mins: it.mins, endDay: span ? calKey_(n + span) : '', title: it.title, color: it.color, rem: it.rem,
    rep: it.rep, until: it.until, ro: it.ro, base: it.day, first: n === n0, gid: it.gid ? 1 : 0 };
}

/* ------------------------------------------------------------------ validation */

function calText_(raw, max, required) {
  var s = String(raw === undefined || raw === null ? '' : raw);
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f‪-‮⁦-⁩]/.test(s)) throw calErr_('invalid_argument', 'text');
  s = s.replace(/\r\n?/g, '\n').trim();
  if ((required && !s) || Array.from(s).length > max) throw calErr_('invalid_argument', max === CAL_.TITLE ? 'text' : 'note');
  return s.replace(/\n/g, max === CAL_.TITLE ? ' ' : '\n');
}

function calDay_(raw, now, tz) {
  var n = calN_(raw), today = calToday_(now, tz);
  if (isNaN(n) || n < today - CAL_.PAST_DAYS || n > today + CAL_.FUTURE_DAYS) throw calErr_('invalid_argument', 'day');
  return n;
}

/* fields of an add or a set -> the item (checked as a whole at the end) */
function calApply_(it, p, now, tz, adding) {
  var any = false;
  if (p.title !== undefined) { it.title = calText_(p.title, CAL_.TITLE, true); any = true; }
  else if (adding) throw calErr_('invalid_argument', 'text');
  if (p.day !== undefined) { calDay_(p.day, now, tz); it.day = String(p.day); any = true; }
  if (p.t !== undefined) {
    if (p.t === '' || p.t === null) { it.t = ''; it.mins = 0; }
    else {
      if (!calHM_(p.t)) throw calErr_('invalid_argument', 'time');
      if (!it.t && p.mins === undefined) it.mins = CAL_.DEF_MINS;
      it.t = String(p.t);
    }
    any = true;
  }
  if (p.mins !== undefined) { if (it.t) it.mins = calInt_(p.mins, 0, CAL_.MINS_MAX, 'time'); any = true; }
  if (p.endDay !== undefined) { it.endDay = p.endDay === '' || p.endDay === null ? '' : String(p.endDay); any = true; }
  if (p.rep !== undefined) { if (!CAL_.REPS[p.rep || '']) throw calErr_('invalid_argument', 'rep'); it.rep = String(p.rep || ''); any = true; }
  if (p.until !== undefined) { it.until = p.until === '' || p.until === null ? '' : String(p.until); any = true; }
  if (p.note !== undefined) { it.note = calText_(p.note, CAL_.NOTE, false); any = true; }
  if (p.color !== undefined) { it.color = calInt_(p.color, 0, 11, 'patch'); any = true; }
  if (p.rem !== undefined) { it.rem = calInt_(p.rem, -1, CAL_.REM_MAX, 'patch'); any = true; }
  else if (adding) it.rem = it.t ? CAL_.DEF_REM : -1;
  if (!any) throw calErr_('invalid_argument', 'patch');
  // the whole event must agree with itself
  if (isNaN(calN_(it.day))) throw calErr_('invalid_argument', 'day');
  if (it.t) it.endDay = '';
  else it.mins = 0;
  if (it.endDay) {
    var span = calN_(it.endDay) - calN_(it.day);
    if (isNaN(span) || span < 1 || span >= CAL_.SPAN_MAX) it.endDay = '';
  }
  if (it.until) {
    if (isNaN(calN_(it.until)) || calN_(it.until) < calN_(it.day)) throw calErr_('invalid_argument', 'rep');
    if (!it.rep) it.until = '';
  }
  if (!it.rep) { it.until = ''; it.ex = []; }
  return it;
}

/* ------------------------------------------------------------------ calls */

function calReq_(req) {
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw calErr_('invalid_argument', 'req');
  return req;
}

function calGoogle_(doc) {
  var g = doc.g;
  return { mode: doc.sync, state: doc.sync !== 'google' ? 'off' : g.err === 'lapsed' ? 'lapsed' : g.err ? 'error' : g.last ? 'ok' : 'wait', last: g.last, bad: g.bad,
    pending: doc.sync === 'google' ? doc.items.filter(function (i) { return !i.ro && i.upd > i.gsync; }).length + doc.gone.length : 0 };
}

/* the upcoming reminders: the next events of the next three days that ask for one, soonest first */
function calFires_(doc, now) {
  var tz = calTz_(doc), today = calToday_(now, tz), out = [];
  doc.items.forEach(function (it) {
    if (it.rem < 0) return;
    calStarts_(it, today - 1, today + 3 + Math.ceil(it.rem / 1440)).forEach(function (n) {   // a reminder days ahead (up to a week) is due long before its start is 3 days away
      var start = calMs_(calKey_(n), it.t, tz), at = start - it.rem * 60000;
      /* 시작할 때 (rem 0) is due at the start itself, so an event stays 10 minutes past it; a reminder an hour late is no reminder */
      if (start > now - 600000 && at > now - 3600000 && at < now + 3 * 86400000) out.push({ id: it.id, day: calKey_(n), t: it.t, at: at, start: start, rem: it.rem, title: it.title });
    });
  });
  out.sort(function (a, b) { return a.at - b.at; });
  return out.slice(0, CAL_.FIRES);
}

/* the events starting in [from, to] (day keys; up to CAL_.RANGE days), repeats expanded, by day and time */
function calView_(aid, from, to) {
  var doc = calDoc_(aid), now = Date.now(), tz = calTz_(doc), a, b;
  a = from === undefined || from === null || from === '' ? calToday_(now, tz) : calN_(from);
  b = to === undefined || to === null || to === '' ? a + 41 : calN_(to);
  if (isNaN(a) || isNaN(b) || b < a || b - a >= CAL_.RANGE) throw calErr_('invalid_argument', 'range');
  // the answer is bounded: a range with too many occurrences is cut at a whole day (`cut`: the first day not listed; ask again from it), and the notes
  // (up to 2000 characters each) come once per event in `notes` (by id), never in every row; `nn` on a row: this event has a note that did not fit
  var pairs, bb = b, cut = '';
  for (;;) {
    pairs = [];
    doc.items.forEach(function (it) { if (pairs.length <= CAL_.PAIRS) calStarts_(it, a, bb).forEach(function (n) { pairs.push([n, it]); }); });
    if (pairs.length <= CAL_.PAIRS || bb === a) break;
    bb = a + Math.floor((bb - a) / 2);
  }
  if (bb < b) cut = calKey_(bb + 1);
  pairs.sort(function (x, y) { return x[0] - y[0] || (x[1].t === y[1].t ? (x[1].title < y[1].title ? -1 : 1) : !x[1].t ? -1 : !y[1].t ? 1 : x[1].t < y[1].t ? -1 : 1); });
  var items = [], bytes = 0, notes = {}, nbytes = 0;
  for (var pi = 0; pi < pairs.length; pi++) {
    var occ = calOcc_(pairs[pi][1], pairs[pi][0], tz), sz = JSON.stringify(occ).length + 1;
    if (bytes + sz > CAL_.LIST_BYTES && items.length) {   // whole days only: what is listed of this day goes too
      while (items.length && items[items.length - 1].day === occ.day) items.pop();
      if (items.length || !cut) cut = occ.day;
      break;
    }
    bytes += sz; items.push(occ);
  }
  var noteOf = {};
  doc.items.forEach(function (it) { if (it.note) noteOf[it.id] = it.note; });
  items.forEach(function (o) {
    var nt = noteOf[o.id];
    if (!nt) return;
    if (notes[o.id] === undefined && nbytes + nt.length * 3 <= CAL_.NOTES_BYTES) { notes[o.id] = nt; nbytes += nt.length * 3; }
    if (notes[o.id] === undefined) o.nn = 1;
  });
  return { now: now, seq: calSeq_(aid), tz: tz, from: calKey_(a), to: calKey_(b), cut: cut, max: CAL_.MAX, n: doc.items.length, items: items, notes: notes, fires: calFires_(doc, now),
    g: calGoogle_(doc), sync: doc.sync };
}

/* the one event, as stored (the editor opens it) */
function calOne_(aid, id) {
  var doc = calDoc_(aid), it = null;
  doc.items.forEach(function (x) { if (x.id === String(id || '')) it = x; });
  if (!it) throw calErr_('not_found', 'none');
  return { seq: calSeq_(aid), item: calPub_(it) };
}

function calPub_(it) {
  return { id: it.id, title: it.title, day: it.day, t: it.t, mins: it.mins, endDay: it.endDay, rep: it.rep, until: it.until, ex: it.ex, note: it.note,
    color: it.color, rem: it.rem, ro: it.ro, gid: it.gid ? 1 : 0, nc: it.nc ? 1 : 0 };
}

/* one change: op 'add' {title, day, t, mins, endDay, rep, until, note, color, rem, id?, tz?}, 'set' {id, ...same}, 'del' {id: id or ids, day?: only that day of a repeat},
   'sync' {mode: 'aimon' | 'google', tz?}; the answer {seq, now, id, item} (a sync also {g, n}: the state and the number of events that go to Google) (the view is asked for with calList) */
function calDo_(aid, by, req, op, a) {
  req = calReq_(req);
  a = a && typeof a === 'object' ? a : {};
  rateLimit_('cal', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = calDoc_(aid), item = null, i, id = '', out;
    if (doc.reqs.indexOf(req) >= 0) return { seq: calSeq_(aid), now: now, repeat: true, id: /^e[0-9a-f]{8}$/.test(String(a.id || '')) ? a.id : '' };
    if (!doc.tz) doc.tz = alarmTz_(a.tz);   // the first device that writes names the account's zone; the wall clock of every event is read in it
    var tz = calTz_(doc), google = doc.sync === 'google';
    if (op === 'add') {
      var mine = CAL_ID_RE_.test(String(a.id || '')) ? String(a.id) : '';
      if (mine && doc.items.some(function (x) { return x.id === mine; })) return { seq: calSeq_(aid), now: now, repeat: true, id: mine };   // the same add again, later
      if (doc.items.length >= CAL_.MAX) throw calErr_('busy', 'full');
      id = mine;
      while (!id || doc.items.some(function (x) { return x.id === id; })) id = 'e' + random_().slice(0, 8);
      item = calItem_({ id: id, title: 'x', day: '2000-01-01' });
      item.day = '';
      calApply_(item, a, now, tz, true);
      item.upd = now;
      doc.items.push(item);
    } else if (op === 'del') {
      var ids = Array.isArray(a.id) ? a.id.slice(0, 500).map(String) : [String(a.id || '')], gone = {}, hit = 0;
      ids.forEach(function (x) { gone[x] = 1; });
      if (a.day !== undefined && a.day !== '' && ids.length === 1) {   // one day of a repeat
        doc.items.forEach(function (x) { if (x.id === ids[0]) item = x; });
        if (!item) throw calErr_('not_found', 'none');
        if (!item.rep) { doc.items.splice(doc.items.indexOf(item), 1); calGone_(doc, item, now); item = null; }
        else if (isNaN(calN_(a.day))) throw calErr_('invalid_argument', 'day');
        else if (calStarts_(item, calN_(a.day), calN_(a.day)).length) {
          if (calN_(a.day) === calN_(item.day)) {   // the first day goes: the repeat starts at its next day
            var nx = calStarts_(item, calN_(a.day) + 1, calN_(a.day) + 800)[0];
            if (nx === undefined) { doc.items.splice(doc.items.indexOf(item), 1); calGone_(doc, item, now); item = null; }
            else { item.day = calKey_(nx); item.upd = now; }
          } else {
            if (item.ex.length >= CAL_.EX_MAX) throw calErr_('busy', 'ex');
            item.ex.push(a.day); item.upd = now;
          }
        }
      } else {
        doc.items = doc.items.filter(function (x) { if (!gone[x.id]) return true; hit++; calGone_(doc, x, now); return false; });
        if (!hit) throw calErr_('not_found', 'none');
      }
    } else if (op === 'set') {
      var want = String(a.id || '');
      doc.items.forEach(function (x) { if (x.id === want) item = x; });
      if (!item) throw calErr_('not_found', 'none');
      if (item.ro) throw calErr_('invalid_argument', 'ro');
      var p = {};
      ['title', 'day', 't', 'mins', 'endDay', 'rep', 'until', 'note', 'color', 'rem'].forEach(function (k) { if (a[k] !== undefined) p[k] = a[k]; });
      if (item.nc && p.note !== undefined && String(p.note) !== item.note) throw calErr_('invalid_argument', 'note_cut');
      calApply_(item, p, now, tz, false);
      item.upd = Math.max(now, item.upd + 1);   // every revision is a larger number: what a sync sent is told apart from an edit made meanwhile
    } else if (op === 'sync') {
      var mode = a.mode === 'google' ? 'google' : a.mode === 'aimon' ? 'aimon' : '';
      var wantTz = alarmTz_(a.tz);
      if (!mode && !wantTz) throw calErr_('invalid_argument', 'patch');
      if (wantTz && wantTz !== doc.tz) doc.tz = wantTz;
      if (mode && mode !== doc.sync) {
        doc.sync = mode;
        doc.g = { tok: '', last: 0, err: '', bad: 0 };
        if (mode === 'google') doc.items.forEach(function (x) { if (!x.ro && (!x.gid || x.upd > x.gsync)) x.gsync = 0; });   // what Google has not seen goes up (merged by id); an event that was in step and unedited stays as it is, so its copy on Google is not rewritten from our shorter one
        else doc.gone = [];   // nothing is deleted on Google by switching back
      } else if (mode === 'google') doc.g = { tok: '', last: 0, err: '', bad: 0 };   // asking again after 다시 연결: a clean pull
    } else throw calErr_('invalid_argument', 'patch');
    doc.reqs.push(req);
    while (doc.reqs.length > CAL_.REQ_KEEP) doc.reqs.shift();
    var n = calSave_(aid, doc, by, now, item);
    out = { seq: n, now: now, id: item ? item.id : id };
    if (item) out.item = calPub_(item);
    if (op === 'sync') { out.g = calGoogle_(doc); out.n = doc.items.filter(function (x) { return !x.ro; }).length; }   // n: the events that go to Google (the page says it)
    return out;
  });
}

/* a deleted event that Google holds goes to the outbox while the sync is on */
function calGone_(doc, it, now) {
  if (doc.sync !== 'google') return;
  // no gid: an insert may be in flight (or its answer lost): the tombstone `ins` waits for what Google holds under the deterministic id,
  // takes its etag, and only then deletes (a delete always carries If-Match); nothing found = nothing to delete
  var gid = calGid_(it), t = it.gid ? { gid: gid, etag: it.etag, at: now } : { gid: gid, etag: '', at: now, ins: 1 };
  doc.gone = doc.gone.filter(function (x) { return x.gid !== gid; });
  doc.gone.push(t);
  while (doc.gone.length > CAL_.GONE_MAX) doc.gone.shift();
}

/* ------------------------------------------------------------------ one line */

var CAL_WORDS_ = { rep: [[/매일|날마다|\bevery ?day\b|\bdaily\b|毎日/i, 'day'], [/매주|\bevery week\b|\bweekly\b|毎週/i, 'week'], [/매월|매달|\bevery month\b|\bmonthly\b|毎月/i, 'month'],
  [/매년|\bevery year\b|\byearly\b|\bannual(?:ly)?\b|毎年/i, 'year']] };

/* "내일 7시 반 기상", "12월 25일 가족 모임", "매주 월요일 10시 스탠드업 1시간" -> {title, day, t, mins, rep}; a time makes it a timed event, no time an all-day one.
   `base` (YYYY-MM-DD, optional): the day used when the line names none (the day open in the tab); "오늘" still means today */
function calParse_(aid, a) {
  a = a && typeof a === 'object' ? a : {};
  var doc = calDoc_(aid), now = Date.now(), tz = alarmTz_(a.tz) || calTz_(doc), text = String(a.text === undefined || a.text === null ? '' : a.text);
  if (Array.from(text).length > CAL_.PARSE) throw calErr_('invalid_argument', 'parse');
  var w = alarmWords_(text), out = { title: '', day: '', t: '', mins: 0, rep: '', now: now }, i, m;
  if (w.s.trim().length < 1) throw calErr_('invalid_argument', 'parse');
  for (i = 0; i < CAL_WORDS_.rep.length; i++) if (w.take(CAL_WORDS_.rep[i][0])) { out.rep = CAL_WORDS_.rep[i][1]; break; }
  var clock = alarmClock_(w), len = clock ? alarmLength_(w) : 0;
  var tonight = !!w.take(/\btonight\b|오늘\s*밤|今夜/i), today = tonight || !!w.take(/\btoday\b|오늘|今日/i);
  if (clock && !clock.mark && !clock.literal && clock.h >= 1 && clock.h <= 12) {
    if (tonight) clock.mark = 'night';
    else if ((m = w.take(/(오전|오후|午前|午後)/))) clock.mark = ALARM_MARK_[m[1]];
    else if (w.take(/\bin the morning\b/i)) clock.mark = 'am';
    else if (w.take(/\bin the (?:afternoon|evening)\b|\bat night\b/i)) clock.mark = 'pm';
    else if ((m = /(아침|새벽|저녁|밤|朝|夜|夕方)(?=\s|약|밥|식사|운동)|\b(morning|evening|dinner)\b/i.exec(w.s))) clock.mark = m[1] ? ALARM_MARK_[m[1]] : /morning/i.test(m[2]) ? 'am' : 'pm';
  }
  var date = today ? null : alarmDate_(w, now, tz), days = alarmDays_(w), here = alarmDay_(now, 0, tz), n = calN_(here.key), plus = 0;
  if (clock) {
    var h = clock.h, mk = clock.mark;
    if (h === 24) { h = 0; plus = 1; }
    else if (mk === 'am') h = h % 12 + (h > 12 ? 12 : 0);
    else if (mk === 'pm') h = h < 12 ? h + 12 : h;
    else if (mk === 'noon') h = h >= 1 && h <= 6 ? h + 12 : h;
    else if (mk === 'night') { if (h === 12 || h === 0) { h = 0; plus = 1; } else if (h >= 5 && h < 12) h += 12; }
    else if (!clock.literal && h >= 1 && h <= 6) h += 12;   // a meeting "at 3" is the afternoon, "at 9" the morning
    out.t = alarmHM_(h, clock.i);
    out.mins = len ? Math.max(1, Math.min(CAL_.MINS_MAX, Math.round(len))) : CAL_.DEF_MINS;
  }
  if (date) {
    var dn = Math.round(Date.UTC(date.y, date.m - 1, date.d) / 86400000);
    if (new Date(dn * 86400000).getUTCDate() !== date.d) throw calErr_('invalid_argument', 'parse');
    if (!date.year && !date.key && dn < n - 90) dn = Math.round(Date.UTC(date.y + 1, date.m - 1, date.d) / 86400000);
    n = dn;
  } else if (days.single >= 0 || days.rep) {
    var first = days.single;
    if (days.rep) for (i = 0; i < 7; i++) if (days.rep >> i & 1) { first = i; break; }
    var k = days.week ? 7 - here.dow + first : (first - here.dow + 7) % 7;
    n += k;
    if (days.rep && !out.rep) out.rep = days.rep === 127 ? 'day' : 'week';
  } else if (!today && /^\d{4}-\d\d-\d\d$/.test(String(a.base || '')) && !isNaN(calN_(a.base))) n = calN_(a.base);   // no day named: the day the user has open
  if (days.rep === 127 && !out.rep) out.rep = 'day';
  n += plus;
  out.day = calKey_(n);
  if (isNaN(calN_(out.day))) throw calErr_('invalid_argument', 'parse');
  out.title = calRest_(w.s);
  if (!out.title) throw calErr_('invalid_argument', 'parse');
  return out;
}

function calRest_(s) {
  var edge = /^(?:[\s,.:;·~!\-]+|(?:at|on|for|in|to|and|an?|the)\s+(?=\S)|(?:에는|에|쯤|に|の|で)\s)|(?:[\s,.:;·~\-]+|(?:^|\s)(?:at|on|for|in|and|에|に|の|で))$/i, was;
  s = s.replace(/\s+/g, ' ').trim();
  do { was = s; s = s.replace(edge, '').trim(); } while (s !== was);
  return Array.from(s).slice(0, CAL_.TITLE).join('');
}

/* ------------------------------------------------------------------ Google: what to push */

function calCompact_(key) { return key.replace(/-/g, ''); }
function calGid_(it) { return it.gid || 'am' + it.id; }

/* an event's wall clock plus minutes, as 'YYYY-MM-DDTHH:MM:00' (no zone: Google reads it in `timeZone`) */
function calWallEnd_(day, t, mins) {
  var d = /^(\d{4})-(\d\d)-(\d\d)$/.exec(day), c = calHM_(t);
  return new Date(Date.UTC(Number(d[1]), Number(d[2]) - 1, Number(d[3]), c.h, c.i) + mins * 60000).toISOString().slice(0, 19);
}

function calHash_(s) {
  var h = 5381, i;
  s = String(s);
  for (i = 0; i < s.length; i++) h = ((h * 33) ^ s.charCodeAt(i)) >>> 0;
  return h.toString(36) + '.' + s.length;
}

/* what this copy holds of the three fields Google can hold more of than we show (a title or note we cut, reminders of other kinds) */
function calGh_(it) { return { t: calHash_(it.title), n: calHash_(it.note), r: it.rem }; }

/* a PATCH carries a title, note or reminder only when it differs from what Google last agreed on (it.gh); a new event, or one whose gh is
   unknown, carries all three */
function calGBody_(it, tz) {
  var g = it.gid && it.etag && it.gh ? it.gh : null;
  var b = { status: 'confirmed', extendedProperties: { private: { aimon: it.id } } };
  if (!g || g.t !== calHash_(it.title)) b.summary = it.title;
  if (!g || g.n !== calHash_(it.note)) b.description = it.note;
  if (it.t) {
    b.start = { dateTime: it.day + 'T' + it.t + ':00', timeZone: tz };
    b.end = { dateTime: calWallEnd_(it.day, it.t, it.mins), timeZone: tz };
  } else {
    b.start = { date: it.day };
    b.end = { date: calKey_(calN_(it.endDay || it.day) + 1) };
  }
  if (it.rep) {
    var rule = 'RRULE:FREQ=' + ({ day: 'DAILY', week: 'WEEKLY', month: 'MONTHLY', year: 'YEARLY' })[it.rep];
    if (it.until) {
      if (it.t) { var u = new Date(calMs_(it.until, '23:59', tz)).toISOString(); rule += ';UNTIL=' + u.slice(0, 19).replace(/[-:]/g, '') + 'Z'; }
      else rule += ';UNTIL=' + calCompact_(it.until);
    }
    b.recurrence = [rule];
    if (it.ex.length) b.recurrence.push(it.t ? 'EXDATE;TZID=' + tz + ':' + it.ex.map(function (x) { return calCompact_(x) + 'T' + it.t.replace(':', '') + '00'; }).join(',')
      : 'EXDATE;VALUE=DATE:' + it.ex.map(calCompact_).join(','));
  } else b.recurrence = [];
  b.colorId = it.color ? String(it.color) : null;
  if (!g || g.r !== it.rem) b.reminders = { useDefault: false, overrides: it.rem >= 0 ? [{ method: 'popup', minutes: it.rem }] : [] };
  return b;
}

/* what the host sends Google next: {aid, ch (the relay channel), tz, tok, min, ops, more} or null when this account does not sync.
   ops: {op: 'put', id, etag, ref (our id), upd, body} | {op: 'del', id, etag, ref: the gid} */
function calSyncPlan_(aid) {
  var doc = calDoc_(aid);
  if (doc.sync !== 'google') return null;
  var tz = calTz_(doc), ops = [], more = false, now = Date.now(), get = [];
  doc.gone.forEach(function (x) {
    if (!x.etag) { if (get.length < CAL_.OPS) get.push(x.gid); else more = true; return; }   // no etag yet (unconfirmed insert, or a 412): fetch it, never delete blind
    if (ops.length < CAL_.OPS) ops.push({ op: 'del', id: x.gid, etag: x.etag, ref: x.gid }); else more = true;
  });
  doc.items.forEach(function (it) {
    if (it.ro || it.upd <= it.gsync) return;
    if (it.gid && !it.etag) { if (get.length < CAL_.OPS) get.push(it.gid); return; }   // Google refused its etag (412): fetch it, the newer edit wins, then push
    if (ops.length >= CAL_.OPS) { more = true; return; }
    ops.push({ op: 'put', id: calGid_(it), etag: it.etag, ref: it.id, upd: it.upd, body: calGBody_(it, tz) });
  });
  return { aid: aid, ch: relaySecret_(aid), tz: tz, tok: doc.g.tok, min: calKey_(calToday_(now, tz) - 365), ops: ops, get: get, more: more };
}

/* the accounts the host's cycle visits */
function calSyncAccounts_() {
  var out = [], all = props_().getProperties();
  Object.keys(all).forEach(function (k) {
    var m = /^o:([^:]+):cal$/.exec(k);
    if (!m) return;
    try { var v = JSON.parse(all[k]).value; if (v && v.sync === 'google') out.push(m[1]); } catch (e) { /* a broken document is not synced */ }
  });
  return out;
}

/* ------------------------------------------------------------------ Google: what came back */

function calGms_(s) { var t = Date.parse(String(s || '')); return isNaN(t) ? 0 : t; }

/* an RRULE line -> {rep, until, simple}; simple only when this calendar writes the same repeat back */
function calRule_(lines, start, tz) {
  var rule = null, extra = false;
  (lines || []).forEach(function (l) {
    l = String(l);
    if (/^RRULE:/i.test(l)) { if (rule) extra = true; rule = l.slice(6); } else if (!/^EXDATE/i.test(l)) extra = true;
  });
  if (!rule) return { rep: '', until: '', simple: !extra };
  var kv = {};
  rule.split(';').forEach(function (p) { var i = p.indexOf('='); if (i > 0) kv[p.slice(0, i).toUpperCase()] = p.slice(i + 1); });
  var rep = { DAILY: 'day', WEEKLY: 'week', MONTHLY: 'month', YEARLY: 'year' }[kv.FREQ] || '', simple = !!rep && !extra;
  Object.keys(kv).forEach(function (k) {
    if (k === 'FREQ' || k === 'UNTIL' || k === 'WKST') return;
    if (k === 'INTERVAL' && kv[k] === '1') return;
    if (k === 'BYDAY' && rep === 'week' && start.dow !== undefined && kv[k] === ['MO', 'TU', 'WE', 'TH', 'FR', 'SA', 'SU'][start.dow]) return;
    if (k === 'BYMONTHDAY' && rep === 'month' && Number(kv[k]) === start.d) return;
    simple = false;
  });
  var until = '';
  if (kv.UNTIL) {
    var u = /^(\d{4})(\d\d)(\d\d)(?:T(\d\d)(\d\d)(\d\d)Z?)?$/.exec(kv.UNTIL);
    if (!u) simple = false;
    else if (u[4] === undefined) until = u[1] + '-' + u[2] + '-' + u[3];
    else { var p = alarmParts_(Date.UTC(Number(u[1]), Number(u[2]) - 1, Number(u[3]), Number(u[4]), Number(u[5]), Number(u[6])), tz); until = calKey_(Math.round(Date.UTC(p.y, p.m - 1, p.d) / 86400000)); }
  }
  return { rep: rep, until: until, simple: simple };
}

function calExdates_(lines) {
  var out = [];
  (lines || []).forEach(function (l) {
    l = String(l);
    if (!/^EXDATE/i.test(l)) return;
    l.slice(l.indexOf(':') + 1).split(',').forEach(function (v) { var m = /^(\d{4})(\d\d)(\d\d)/.exec(v.trim()); if (m) out.push(m[1] + '-' + m[2] + '-' + m[3]); });
  });
  return out;
}

/* a Google event resource -> an event's fields, or null (not an event this calendar can show) */
function calFromG_(r, tz) {
  var st = r.start || {}, en = r.end || {}, f = { title: String(r.summary || '').replace(/\s+/g, ' ').trim() || T_('cal.untitled'), note: String(r.description || '') };
  if (typeof st.date === 'string') {
    var a = calN_(st.date), z = typeof en.date === 'string' ? calN_(en.date) : a + 1;
    if (isNaN(a)) return null;
    f.day = st.date; f.t = ''; f.mins = 0; f.endDay = !isNaN(z) && z - 1 > a && z - 1 - a < CAL_.SPAN_MAX ? calKey_(z - 1) : '';
  } else if (typeof st.dateTime === 'string') {
    var s0 = calGms_(st.dateTime), e0 = typeof en.dateTime === 'string' ? calGms_(en.dateTime) : s0;
    if (!s0) return null;
    var p = alarmParts_(s0, tz);
    f.day = p.y + '-' + ('0' + p.m).slice(-2) + '-' + ('0' + p.d).slice(-2); f.t = alarmHM_(p.h, p.i);
    f.mins = Math.max(0, Math.min(CAL_.MINS_MAX, Math.round((e0 - s0) / 60000))); f.endDay = '';
  } else return null;
  f.title = Array.from(f.title).slice(0, CAL_.TITLE).join('');
  var noteChars = Array.from(f.note.replace(/\r\n?/g, '\n'));
  f.nc = noteChars.length > CAL_.NOTE ? 1 : 0;   // the note on Google is longer than we hold: it is shown, not edited here
  f.note = noteChars.slice(0, CAL_.NOTE).join('');
  var wd = alarmDay_(calMs_(f.day, f.t || '12:00', tz), 0, tz), rule = calRule_(r.recurrence, { d: Number(f.day.slice(8)), dow: wd.dow }, tz);
  f.rep = rule.simple ? rule.rep : ''; f.until = rule.simple ? rule.until : ''; f.ex = rule.simple ? calExdates_(r.recurrence).slice(0, CAL_.EX_MAX) : [];
  f.ro = rule.simple && !r.recurringEventId ? 0 : 1;
  var cid = Number(r.colorId); f.color = cid >= 1 && cid <= 11 ? cid : 0;
  var rm = r.reminders || {};
  f.rem = rm.useDefault ? CAL_.DEF_REM : Array.isArray(rm.overrides) && rm.overrides.length ? Math.max(0, Math.min(CAL_.REM_MAX, Number(rm.overrides[0].minutes) || 0)) : -1;
  return f;
}

/* the answer of the host's /agenda/gcal call:
   {ok, err ('lapsed' | 'error' | ''), reset (the sync token was refused: the items are a full list), tok (the next sync token), results: [{ref, kind, status, etag, updated}],
    items: [Google event resources], plan (the ops that were sent: {ref, upd} per put)}
   Changes only what the answer decides; a local event or an unsent change is never dropped for a failed or partial answer. */
function calSyncApply_(aid, res) {
  res = res && typeof res === 'object' ? res : {};
  return locked_(function () {
    var now = Date.now(), doc = calDoc_(aid), changed = false, tz = calTz_(doc), by = {}, gids = {}, extra = [], i;
    if (doc.sync !== 'google') return { applied: false };
    if (!res.ok) {
      var err = res.err === 'lapsed' ? 'lapsed' : 'error';
      if (doc.g.err !== err) { doc.g.err = err; calSave_(aid, doc, 'sync', now); }
      return { applied: false, err: err };
    }
    doc.items.forEach(function (x) { by[x.id] = x; if (x.gid) gids[x.gid] = x; });
    var plan = {}, goneBy = {};
    doc.gone.forEach(function (x) { goneBy[x.gid] = x; });
    if (!res.min) res.min = calKey_(calToday_(now, tz) - 365);   // the window the host listed (the cycle sends the plan's own)
    (Array.isArray(res.plan) ? res.plan : []).forEach(function (p) { if (p && p.ref) plan[String(p.ref)] = Number(p.upd) || 0; });
    // 1. what the pushes did
    (Array.isArray(res.results) ? res.results : []).forEach(function (r) {
      if (!r || !r.ref) return;
      var status = Number(r.status) || 0, it = by[String(r.ref)];
      if (r.kind === 'del') {
        var tb = goneBy[String(r.ref)];
        if ((status === 412 || status === 428) && tb) { tb.etag = ''; changed = true; return; }   // changed on Google since: fetch it; the newer of the two edits wins (below)
        if (status === 200 || status === 204 || status === 404 || status === 410 || status === 403 || status === 400) {
          doc.gone = doc.gone.filter(function (x) { return x.gid !== String(r.ref); });
          if (status === 403 || status === 400) doc.g.bad++;
          changed = true;
        }
        return;
      }
      if (!it) {
        var ti = goneBy['am' + String(r.ref)];
        if (ti && ti.ins && status === 200) { ti.etag = String(r.etag || ''); ti.ins = 0; changed = true; }   // the insert landed after the local delete: now it can be deleted
        return;
      }
      if (status === 409 && r.cur && typeof r.cur === 'object' && typeof r.cur.id === 'string') {   // the id is taken (an earlier try whose answer was lost, or a cancelled one): reconcile as a pull
        it.etag = ''; it.gid = calGid_(it); extra.push(r.cur); changed = true;   // the pull below decides: the etag comes from the newer side
      } else if (status === 200) {
        it.gid = calGid_(it); it.etag = String(r.etag || ''); it.gsync = plan[it.id] || it.upd; it.gup = calGms_(r.updated) || it.gup; changed = true;
        if (!plan[it.id] || plan[it.id] === it.upd) it.gh = calGh_(it);   // not edited since the push: Google holds exactly this
      } else if (status === 412) { it.etag = ''; changed = true; }   // somebody changed it on Google: the pull below decides, the newer edit wins
      else if (status === 403 || status === 400) { it.gsync = plan[it.id] || it.upd; doc.g.bad++; changed = true; }   // Google refuses (a guest's event): the change stays local
    });
    // 2. what Google holds now: masters first, then exceptions of a repeat
    var seen = {}, list = (Array.isArray(res.items) ? res.items : []).concat(extra);
    list = list.filter(function (r) { return r && typeof r.id === 'string' && !r.recurringEventId; }).concat(list.filter(function (r) { return r && typeof r.id === 'string' && r.recurringEventId; }));
    list.forEach(function (r) {
      var gid = String(r.id), it = gids[gid] || (/^am(e[0-9a-f]{8})$/.test(gid) ? by[gid.slice(2)] : null), tomb = goneBy[gid];
      seen[gid] = 1;
      if (tomb && !it) {   // an event deleted here, still on Google
        if (r.status === 'cancelled') { doc.gone = doc.gone.filter(function (x) { return x !== tomb; }); delete goneBy[gid]; changed = true; return; }   // already gone there
        var rup = calGms_(r.updated);
        if (!tomb.ins && tomb.etag && String(r.etag || '') === tomb.etag) return;                        // unchanged since we last saw it: the delete goes on
        if (!tomb.ins && rup > tomb.at) { doc.gone = doc.gone.filter(function (x) { return x !== tomb; }); delete goneBy[gid]; changed = true; }   // edited on Google after our delete: the newer edit wins, it comes back below
        else { tomb.etag = String(r.etag || ''); tomb.ins = 0; changed = true; return; }                   // our delete is the newer one (or the event is our own unconfirmed insert): delete with the etag just seen
      }
      if (it && !it.gid) { it.gid = gid; gids[gid] = it; }
      var dirty = it && !it.ro && it.upd > it.gsync;
      if (r.status === 'cancelled') {
        if (r.recurringEventId) {   // one day of a repeat left out on Google
          var mst = gids[String(r.recurringEventId)];
          var od = r.originalStartTime && (r.originalStartTime.date || String(r.originalStartTime.dateTime || '').slice(0, 10));
          if (mst && od && !isNaN(calN_(od)) && mst.ex.indexOf(od) < 0 && mst.ex.length < CAL_.EX_MAX) { mst.ex.push(od); if (mst.rep) mst.ro = 1; changed = true; }
          if (it) { doc.items.splice(doc.items.indexOf(it), 1); changed = true; }
          return;
        }
        if (!it) return;
        if (dirty) { it.gid = gid; it.etag = String(r.etag || ''); it.gh = null; changed = true; }   // changed here since: the edit wins, it goes up again (an update with status confirmed: an insert of a cancelled id is a 409)
        else { doc.items.splice(doc.items.indexOf(it), 1); delete gids[gid]; changed = true; }
        return;
      }
      var f = calFromG_(r, tz);
      if (!f) return;
      var up = calGms_(r.updated), same = it && it.etag && it.etag === String(r.etag || '');
      if (r.recurringEventId) {   // an exception of a repeat: shown on its own; its master keeps its pattern, and stops being written back
        var master = gids[String(r.recurringEventId)];
        if (master && master.rep) { master.ro = 1; changed = true; }
      }
      if (it) {
        if (same) return;   // Google holds the etag we hold (our own write's echo, or nothing new): a local edit made since stays pending and goes up with it
        if (dirty && up <= it.upd) {   // ours is newer: keep our edits, push with the fresh etag; a title, note or reminder we did not touch takes Google's newer one
          it.etag = String(r.etag || it.etag);
          if (it.gh) {
            var g0 = it.gh, tu = g0.t === calHash_(it.title), nu = g0.n === calHash_(it.note), ru = g0.r === it.rem;
            if (tu && f.title !== it.title) { it.title = f.title; g0.t = calHash_(f.title); }
            if (nu && f.note !== it.note) { it.note = f.note; it.nc = f.nc; g0.n = calHash_(f.note); }
            if (ru && f.rem !== it.rem) { it.rem = f.rem; g0.r = f.rem; }
          }
          changed = true; return;
        }
        Object.keys(f).forEach(function (k) { it[k] = f[k]; });
        it.etag = String(r.etag || ''); it.gup = up; it.upd = up || now; it.gsync = it.upd; it.gh = calGh_(it); changed = true;
      } else {
        if (doc.items.length >= CAL_.MAX) { doc.g.bad++; changed = true; return; }
        var id = '';
        while (!id || by[id]) id = 'e' + random_().slice(0, 8);
        var ni = calItem_({ id: id, title: f.title, day: f.day });
        Object.keys(f).forEach(function (k) { ni[k] = f[k]; });
        ni.gid = gid; ni.etag = String(r.etag || ''); ni.gup = up; ni.upd = up || now; ni.gsync = ni.upd;
        if (!ni.t) ni.mins = 0;
        ni.gh = calGh_(ni);
        doc.items.push(ni); by[id] = ni; gids[gid] = ni; changed = true;
      }
    });
    var miss = {};
    (Array.isArray(res.missing) ? res.missing : []).forEach(function (m) { miss[String(m)] = 1; });
    doc.gone = doc.gone.filter(function (x) { return x.etag || !miss[x.gid]; });   // a tombstone with no etag that Google reported not found (404 / 410): nothing to delete; one it did not answer for (a page limit, a failed call) stays
    // 3. a full list (the first pull, or after a 410): an event of ours Google no longer has, inside the window it listed, was deleted there
    if (res.reset || !doc.g.tok) {
      var minN = calN_(res.min || '');
      doc.items.slice().forEach(function (it) {
        if (!it.gid || seen[it.gid] || isNaN(minN)) return;
        if (calN_(it.day) < minN && !(it.rep && (!it.until || calN_(it.until) >= minN))) return;   // older than what was listed
        if (it.upd > it.gsync) { it.gid = ''; it.etag = ''; it.gsync = 0; it.gh = null; }   // changed here: it goes up again, whole
        else doc.items.splice(doc.items.indexOf(it), 1);                      // unchanged here: the delete wins
        changed = true;
      });
    }
    if (typeof res.tok === 'string' && res.tok && res.tok !== doc.g.tok) { doc.g.tok = res.tok; changed = true; }
    else if (res.reset && !res.tok) { doc.g.tok = ''; changed = true; }
    doc.g.last = now; doc.g.err = '';
    calSave_(aid, doc, 'sync', now);
    return { applied: true, changed: changed, more: !!res.more };
  });
}
