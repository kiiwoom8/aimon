/* 메모 (notes and todos) and 오늘의 기록 (the day log), docs/SERVER.md "메모" and "오늘의 기록".
 *
 * `notes` {items: [{id, text, due, done, seen, at}], reqs: [request ids]}: short notes the account's devices and the web
 * page share. Server-only (`put` refuses it); every change goes through noteAdd / noteSet / noteDel (device) or the same
 * names on the web page, each with a request id (a repeat is answered, never done twice) and validated here: text 1-200
 * characters, `due` a time in ms or 0, at most 50 items and at most NOTES_.BYTES of JSON (one Script Property holds 9 KB;
 * Korean text is 3 bytes a character, so 50 long notes do not fit and the 51st is refused with its own message). Merged
 * per item: an operation names one item, so a change of one device never overwrites another note changed elsewhere.
 * `seen` is when a device showed the note's card (the first one to show it tells the others); a new `due` clears it.
 *
 * `days` {d: {"2026-12-04": {ms, meals, battles, wins, parcels, exp}}}: what the pet did per Korea day, the last 14 days,
 * server-only and never delivered through `wait` (seq 0), written where those things already happen (dayAdd_):
 * ms she was shown on a lit screen (the time renew credits), meals, battles and wins, parcels taken by their receiver,
 * exp gained. The web page shows the last 7. No badges, no rewards. */

var NOTES_ = {
  MAX: 50, TEXT: 200, BYTES: 8500, REQ_KEEP: 20,
  DONE_KEEP_MS: 3 * 86400000,         // a done note is dropped this long after it was ticked
  DUE_PAST_MS: 400 * 86400000, DUE_FUTURE_MS: 5 * 365 * 86400000,
  DAYS_KEEP: 14, DAYS_SHOW: 7
};

var NOTES_TEXT_ = (function (o) {
  ['text', 'full', 'bytes', 'none', 'req', 'due', 'patch'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('notes.' + k, { n: NOTES_.MAX, c: NOTES_.TEXT }); } }); });
  return o;
})({});

function noteErr_(kind, key) { return new Error(kind + ': ' + NOTES_TEXT_[key]); }

function noteText_(raw) {
  var s = String(raw === undefined || raw === null ? '' : raw);
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/.test(s)) throw noteErr_('invalid_argument', 'text');
  s = s.replace(/\r\n?/g, '\n').trim();
  var n = Array.from(s).length;
  if (!s || n > NOTES_.TEXT) throw noteErr_('invalid_argument', 'text');
  return s;
}

function noteDue_(raw, now) {
  if (raw === undefined || raw === null || raw === '' || raw === 0 || raw === '0') return 0;
  var t = Math.trunc(Number(raw));
  if (!isFinite(t) || t < 0 || t < now - NOTES_.DUE_PAST_MS || t > now + NOTES_.DUE_FUTURE_MS) throw noteErr_('invalid_argument', 'due');
  return t;
}

/* the stored notes, malformed items dropped */
function notesDoc_(aid) {
  var v = docValue_(aid, 'notes') || {}, items = [];
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) {
    if (it && /^n[0-9a-f]{8}$/.test(String(it.id)) && typeof it.text === 'string')
      items.push({ id: it.id, text: it.text, due: Number(it.due) || 0, done: Number(it.done) || 0, seen: Number(it.seen) || 0, at: Number(it.at) || 0 });
  });
  return { items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [] };
}

/* what a client sees: open notes by time (no time last), then done ones, newest first */
function notesView_(aid) {
  var d = read_(docKey_(aid, 'notes')), doc = notesDoc_(aid), now = Date.now();
  var open = doc.items.filter(function (i) { return !i.done; }), done = doc.items.filter(function (i) { return i.done; });
  open.sort(function (a, b) { return (a.due || 9e15) - (b.due || 9e15) || a.at - b.at; });
  done.sort(function (a, b) { return b.done - a.done; });
  return { now: now, seq: d ? Number(d.seq) || 0 : 0, max: NOTES_.MAX, items: open.concat(done) };
}

function notesBytes_(value) { return Utilities.newBlob(JSON.stringify(value)).getBytes().length; }

/* one change: op 'add' {text, due}, 'set' {id, text?, due?, done?, seen?}, 'del' {id}; the answer is the view */
function noteDo_(aid, by, req, op, a) {
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw noteErr_('invalid_argument', 'req');
  a = a && typeof a === 'object' ? a : {};
  rateLimit_('note', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = notesDoc_(aid), item = null, i;
    if (doc.reqs.indexOf(req) >= 0) { var rep = notesView_(aid); rep.repeat = true; return rep; }
    // a done note goes three days after it was ticked, so the list never fills with them
    doc.items = doc.items.filter(function (it) { return !it.done || now - it.done < NOTES_.DONE_KEEP_MS; });
    if (op === 'add') {
      var text = noteText_(a.text), due = noteDue_(a.due, now);
      if (doc.items.length >= NOTES_.MAX) throw noteErr_('busy', 'full');
      var id;
      do { id = 'n' + random_().slice(0, 8); } while (doc.items.some(function (x) { return x.id === id; }));
      doc.items.push({ id: id, text: text, due: due, done: 0, seen: 0, at: now });
    } else {
      var want = String(a.id || '');
      for (i = 0; i < doc.items.length; i++) if (doc.items[i].id === want) item = doc.items[i];
      if (!item) throw noteErr_('not_found', 'none');
      if (op === 'del') doc.items.splice(doc.items.indexOf(item), 1);
      else if (op === 'set') {
        var any = false;
        if (a.text !== undefined) { item.text = noteText_(a.text); any = true; }
        if (a.due !== undefined) { item.due = noteDue_(a.due, now); item.seen = 0; any = true; }
        if (a.done !== undefined) { item.done = Number(a.done) && a.done !== '0' ? now : 0; any = true; }
        if (a.seen !== undefined) { if (Number(a.seen) && a.seen !== '0') item.seen = now; any = true; }
        if (!any) throw noteErr_('invalid_argument', 'patch');
      } else throw noteErr_('invalid_argument', 'patch');
    }
    doc.reqs.push(req);
    while (doc.reqs.length > NOTES_.REQ_KEEP) doc.reqs.shift();
    if (notesBytes_({ items: doc.items, reqs: doc.reqs }) > NOTES_.BYTES) throw noteErr_('busy', 'bytes');
    var n = bump_(aid);
    write_(docKey_(aid, 'notes'), { seq: n, value: { items: doc.items, reqs: doc.reqs }, at: now, by: by });
    return notesView_(aid);
  });
}

/* ------------------------------------------------------------------ the day log */

function daysDoc_(aid) {
  var v = docValue_(aid, 'days');
  return v && typeof v === 'object' && v.d && typeof v.d === 'object' && !Array.isArray(v.d) ? v : { d: {} };
}

/* adds to today's (Korea) record: delta {ms, meals, battles, wins, parcels, exp}. Runs under the caller's lock. One
   property write, no change number and no cache write: nothing waits for this document (seq 0), so a renew that credits time
   costs one more small write and wakes nobody. */
function dayAdd_(aid, delta) {
  var doc = daysDoc_(aid), day = koreaDay_(Date.now()), rec = doc.d[day] || {}, any = false;
  ['ms', 'meals', 'battles', 'wins', 'parcels', 'exp'].forEach(function (k) {
    var x = Math.trunc(Number(delta[k]) || 0);
    if (x > 0) { rec[k] = (Number(rec[k]) || 0) + x; any = true; }
  });
  if (!any) return;
  doc.d[day] = rec;
  var keys = Object.keys(doc.d).sort();
  while (keys.length > NOTES_.DAYS_KEEP) delete doc.d[keys.shift()];
  write_(docKey_(aid, 'days'), { seq: 0, value: { d: doc.d }, at: Date.now(), by: 'server' });
}

/* the last 7 Korea days, oldest first, zeros for a quiet day; minutes are whole */
function daysView_(aid) {
  var doc = daysDoc_(aid), now = Date.now(), out = [];
  for (var i = NOTES_.DAYS_SHOW - 1; i >= 0; i--) {
    var day = koreaDay_(now - i * 86400000), r = doc.d[day] || {};
    out.push({ day: day, min: Math.floor((Number(r.ms) || 0) / 60000), meals: Number(r.meals) || 0, battles: Number(r.battles) || 0,
      wins: Number(r.wins) || 0, parcels: Number(r.parcels) || 0, exp: Number(r.exp) || 0 });
  }
  return out;
}
