/* 달력 (the calendar of 메모), docs/SERVER.md "달력".
 *
 * `cal` {items, reqs, tz}: the account's events, shown in the 달력 tab beside 할 일 and 메모 on the PC, the phone and
 * the web page. Server-only (`put` refuses it, `get` answers with a pointer to `calList`, `wait` and `status` carry only its seq:
 * a calendar of 5,000 events must not be downloaded by every device at every change). Every change is calAdd / calSet / calDel with
 * a request id (a repeat is answered, never done twice), validated here; merged per event.
 *
 * Event {id e+8hex, title <= 200, day 'YYYY-MM-DD' (the account's wall clock, `tz`), t 'HH:MM' or '' (all day), mins (a timed
 * event's length), endDay (an all-day event's last day, '' = one day), rep '' | day | week | month | year (every 1), until (the last
 * day of a repeat), ex (days left out of a repeat), note <= 2000, color 0-11, rem (minutes before; -1 none), upd (ms of the last edit),
 * rev (document seq of the last edit)}.
 *
 * The calendar is Aimon's own (2026-12-14): the sync with Google Calendar was removed, since its sensitive scope needs a domain of ours
 * that Google verifies and the host is a sslip.io name. What a stored document or an old build still carries of it (`sync`, `gone`, `g`,
 * an event's `gid`, `etag`, `ro`...) is read past and left out at the next write; an event that came from Google stays, as an Aimon event. */

var CAL_ = {
  MAX: 5000, TITLE: 200, NOTE: 2000, BYTES: 3 * 1024 * 1024, REQ_KEEP: 30, RANGE: 400, OCC: 3000, REM_MAX: 40320, EX_MAX: 100,
  MINS_MAX: 10080, SPAN_MAX: 366, PAST_DAYS: 5 * 366, FUTURE_DAYS: 10 * 366, FIRES: 20, DEF_MINS: 60, DEF_REM: 10,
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
    upd: Number(it.upd) || 0, rev: Number(it.rev) || 0 };
  if (o.t) o.endDay = ''; else o.mins = 0;
  return o;
}

function calDoc_(aid) {
  var v = docValue_(aid, 'cal') || {}, items = [];
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) { var o = calItem_(it); if (o) items.push(o); });
  return { items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [], tz: alarmTz_(v.tz) || '' };
}

/* writes the document; `touched` (an event) gets the new seq as its `rev` */
function calSave_(aid, doc, by, now, touched) {
  var value = { items: doc.items, reqs: doc.reqs, tz: doc.tz };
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
    if (new Date(t).getUTCMonth() === m) put(Math.round(t / 86400000));   // a day the month lacks (the 31st) is skipped
  }
  return out;
}

function calOcc_(it, n, tz) {
  var n0 = calN_(it.day), span = calSpan_(it);
  return { id: it.id, day: calKey_(n), t: it.t, mins: it.mins, endDay: span ? calKey_(n + span) : '', title: it.title, color: it.color, rem: it.rem,
    rep: it.rep, until: it.until, base: it.day, first: n === n0 };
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
  return { now: now, seq: calSeq_(aid), tz: tz, from: calKey_(a), to: calKey_(b), cut: cut, max: CAL_.MAX, n: doc.items.length, items: items, notes: notes, fires: calFires_(doc, now) };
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
    color: it.color, rem: it.rem };
}

/* one change: op 'add' {title, day, t, mins, endDay, rep, until, note, color, rem, id?, tz?}, 'set' {id, ...same}, 'del' {id: id or ids, day?: only that day of a repeat},
   'sync' {tz?} (an old build's Google switch: its mode is ignored, its zone kept); the answer {seq, now, id, item} (the view is asked for with calList) */
function calDo_(aid, by, req, op, a) {
  req = calReq_(req);
  a = a && typeof a === 'object' ? a : {};
  rateLimit_('cal', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = calDoc_(aid), item = null, i, id = '', out;
    if (doc.reqs.indexOf(req) >= 0) return { seq: calSeq_(aid), now: now, repeat: true, id: /^e[0-9a-f]{8}$/.test(String(a.id || '')) ? a.id : '' };
    if (!doc.tz) doc.tz = alarmTz_(a.tz);   // the first device that writes names the account's zone; the wall clock of every event is read in it
    var tz = calTz_(doc);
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
        if (!item.rep) { doc.items.splice(doc.items.indexOf(item), 1); item = null; }
        else if (isNaN(calN_(a.day))) throw calErr_('invalid_argument', 'day');
        else if (calStarts_(item, calN_(a.day), calN_(a.day)).length) {
          if (calN_(a.day) === calN_(item.day)) {   // the first day goes: the repeat starts at its next day
            var nx = calStarts_(item, calN_(a.day) + 1, calN_(a.day) + 800)[0];
            if (nx === undefined) { doc.items.splice(doc.items.indexOf(item), 1); item = null; }
            else { item.day = calKey_(nx); item.upd = now; }
          } else {
            if (item.ex.length >= CAL_.EX_MAX) throw calErr_('busy', 'ex');
            item.ex.push(a.day); item.upd = now;
          }
        }
      } else {
        doc.items = doc.items.filter(function (x) { if (!gone[x.id]) return true; hit++; return false; });
        if (!hit) throw calErr_('not_found', 'none');
      }
    } else if (op === 'set') {
      var want = String(a.id || '');
      doc.items.forEach(function (x) { if (x.id === want) item = x; });
      if (!item) throw calErr_('not_found', 'none');
      var p = {};
      ['title', 'day', 't', 'mins', 'endDay', 'rep', 'until', 'note', 'color', 'rem'].forEach(function (k) { if (a[k] !== undefined) p[k] = a[k]; });
      calApply_(item, p, now, tz, false);
      item.upd = Math.max(now, item.upd + 1);
    } else if (op === 'sync') {
      var wantTz = alarmTz_(a.tz);
      if (wantTz && wantTz !== doc.tz) doc.tz = wantTz;
    } else throw calErr_('invalid_argument', 'patch');
    doc.reqs.push(req);
    while (doc.reqs.length > CAL_.REQ_KEEP) doc.reqs.shift();
    var n = calSave_(aid, doc, by, now, item);
    out = { seq: n, now: now, id: item ? item.id : id };
    if (item) out.item = calPub_(item);
    return out;
  });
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
