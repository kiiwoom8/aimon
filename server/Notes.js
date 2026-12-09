/* 메모 (notes and todos), docs/SERVER.md "메모".
 *
 * `notes` {items: [{id, text, due, done, seen, at, ord, k}], reqs: [request ids]}: the notes the account's devices and the
 * web page share, in two lists (`k`): 0 할 일 (a to-do: 1-10000 characters, a time if wanted, ticked off when done) and 1 메모
 * (a long-term note: 1-10000 characters, no time, never ticked). Each list is in the user's own order (`ord`: 1..n among its
 * open notes; a new note goes last, noteSet {after: id} moves one, '' to the top; a note from before the order existed takes
 * its place by time, then as it came); done to-dos follow, the latest first.
 * Server-only (`put` refuses it); every change goes through noteAdd / noteSet / noteDel (device) or the same
 * names on the web page, each with a request id (a repeat is answered, never done twice) and validated here: the text,
 * `due` a time in ms or 0, at most 50 notes in each list and at most NOTES_.BYTES of JSON (the VM's store; the 9 KB of a
 * Script Property no longer applies). Merged
 * per item: an operation names one item, so a change of one device never overwrites another note changed elsewhere.
 * `seen` is when a device showed the note's card (the first one to show it tells the others); a new `due` clears it.
 * (오늘의 기록, the day log of `days`, was removed: an old `days` document is left as it is and nothing reads it.) */

var NOTES_ = {
  // a note of either list: 10000 characters (a to-do was 200 until 2026-12-08, Kim: "remove 200 char limit"); far past any note,
  // so the real bound is BYTES, the whole document, which answers with its own message (notes.bytes)
  MAX: 50, TEXT: 10000, MEMO_TEXT: 10000, BYTES: 200000, REQ_KEEP: 20,
  DONE_KEEP_MS: 3 * 86400000,         // a done note is dropped this long after it was ticked
  DUE_PAST_MS: 400 * 86400000, DUE_FUTURE_MS: 5 * 365 * 86400000
};

var NOTES_TEXT_ = (function (o) {
  ['text', 'full', 'bytes', 'none', 'req', 'due', 'patch'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('notes.' + k, { n: NOTES_.MAX, c: NOTES_.TEXT }); } }); });
  return o;
})({});

function noteErr_(kind, key) { return new Error(kind + ': ' + NOTES_TEXT_[key]); }

/* 0 할 일, 1 메모 (long-term) */
function noteKind_(raw) { return Number(raw) === 1 ? 1 : 0; }

function noteText_(raw, kind) {
  var max = kind === 1 ? NOTES_.MEMO_TEXT : NOTES_.TEXT;
  var bad = function () { return new Error('invalid_argument: ' + T_('notes.text', { n: NOTES_.MAX, c: max })); };
  var s = String(raw === undefined || raw === null ? '' : raw);
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/.test(s)) throw bad();
  s = s.replace(/\r\n?/g, '\n').trim();
  var n = Array.from(s).length;
  if (!s || n > max) throw bad();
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
      items.push({ id: it.id, text: it.text, due: Number(it.due) || 0, done: Number(it.done) || 0, seen: Number(it.seen) || 0,
        at: Number(it.at) || 0, ord: Number(it.ord) > 0 ? Number(it.ord) : 0, k: noteKind_(it.k) });
  });
  return { items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [] };
}

/* the open notes of a list in the user's order: by ord; one without (written before the order existed) after them, by its
   time (none last), then as it came */
function noteOpen_(items, k) {
  return items.filter(function (i) { return !i.done && i.k === k; }).sort(function (a, b) {
    var x = a.ord > 0 ? a.ord : 9e15, y = b.ord > 0 ? b.ord : 9e15;
    return x - y || (a.due || 9e15) - (b.due || 9e15) || a.at - b.at;
  });
}

/* the open notes of a list numbered 1..n in that order */
function noteRenumber_(items, k) { noteOpen_(items, k).forEach(function (it, i) { it.ord = i + 1; }); }

/* 쓰던 글 (Kim 2026-12-10: "auto save typing contents", and 아윤: the owner switches devices very often): the text typed in a
   composer and not sent, kept per account so another device shows it in its own field. ONE draft, the one typed last
   ({k: 0 할 일 / 1 메모, text, at, by}; last write wins). It lives in its own document (`notedraft`), not in `notes`, so a
   pause in typing never bumps `seq` and no device reloads its list for it. The view carries it (`draft`, or null). A device
   keeps what it last pushed or showed (`synced`) and takes the account's draft into its field only while the field still
   holds that, so text typed here is never overwritten; noteAdd clears a draft that is the text just added; an empty text
   clears it. noteAdd clears a draft that is the text just added, or a start of it written by the same device (a note sent within
   the 500 ms before its last words were pushed). */
function noteDraftGet_(aid) {
  var v = docValue_(aid, 'notedraft');
  return v && typeof v.text === 'string' && v.text ? { k: noteKind_(v.k), text: v.text, at: Number(v.at) || 0, by: String(v.by || '') } : null;
}

function noteDraftSet_(aid, by, k, text) {
  text = typeof text === 'string' ? text.replace(/\r\n?/g, '\n') : '';
  if (text.length > NOTES_.TEXT) throw noteErr_('invalid_argument', 'text');
  if (!text.trim()) text = '';
  rateLimit_('draft', aid, by);
  return locked_(function () {
    var now = Date.now(), old = noteDraftGet_(aid), kind = noteKind_(k);
    if (!old && !text) return { draft: null, now: now };
    if (old && old.text === text && old.k === kind) return { draft: old, now: now };   // nothing new
    write_(docKey_(aid, 'notedraft'), text ? { value: { k: kind, text: text, at: now, by: String(by || '') }, at: now } : { value: null, at: now });
    return { draft: noteDraftGet_(aid), now: now };
  });
}

/* what a client sees: the open 할 일 in the user's order, the open 메모 in theirs, then done ones, the latest first */
function notesView_(aid) {
  var d = read_(docKey_(aid, 'notes')), doc = notesDoc_(aid), now = Date.now();
  var open = noteOpen_(doc.items, 0).concat(noteOpen_(doc.items, 1)), done = doc.items.filter(function (i) { return i.done; });
  done.sort(function (a, b) { return b.done - a.done; });
  return { now: now, seq: d ? Number(d.seq) || 0 : 0, max: NOTES_.MAX, text: NOTES_.TEXT, memoText: NOTES_.MEMO_TEXT, items: open.concat(done),
    draft: noteDraftGet_(aid) };
}

function notesBytes_(value) { return Utilities.newBlob(JSON.stringify(value)).getBytes().length; }

/* one change: op 'add' {text, due, id?, k?}, 'set' {id, text?, due?, done?, seen?, after?, k?}, 'del' {id: one id or a list}; the answer is
   the view */
function noteDo_(aid, by, req, op, a) {
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw noteErr_('invalid_argument', 'req');
  a = a && typeof a === 'object' ? a : {};
  rateLimit_('note', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = notesDoc_(aid), item = null, i, added = '';
    // an add may name its id (`a.id`, n + 8 hex): a device that wrote the note offline already shows it under that id and may
    // have queued a tick or an edit of it; an add whose id is already there is that add again, however many requests later
    var mine = op === 'add' && /^n[0-9a-f]{8}$/.test(String(a.id || '')) ? String(a.id) : '';
    if (doc.reqs.indexOf(req) >= 0) { var rep = notesView_(aid); rep.repeat = true; if (mine) rep.id = mine; return rep; }
    if (mine && doc.items.some(function (x) { return x.id === mine; })) { var again = notesView_(aid); again.repeat = true; again.id = mine; return again; }
    // a done note goes three days after it was ticked, so the list never fills with them
    doc.items = doc.items.filter(function (it) { return !it.done || now - it.done < NOTES_.DONE_KEEP_MS; });
    if (op === 'add') {
      var k = noteKind_(a.k), text = noteText_(a.text, k), due = k ? 0 : noteDue_(a.due, now);
      if (doc.items.filter(function (x) { return x.k === k; }).length >= NOTES_.MAX) throw noteErr_('busy', 'full');
      var id = mine;
      while (!id || doc.items.some(function (x) { return x.id === id; })) id = 'n' + random_().slice(0, 8);
      noteRenumber_(doc.items, k);
      doc.items.push({ id: id, text: text, due: due, done: 0, seen: 0, at: now, ord: noteOpen_(doc.items, k).length + 1, k: k });   // last in its list
      added = id;
    } else if (op === 'del' && Array.isArray(a.id)) {   // several in one change (the web page's 완료 모두 지우기): one request, one rate count
      var gone = {};
      a.id.slice(0, NOTES_.MAX * 2).forEach(function (x) { gone[String(x)] = 1; });
      var left = doc.items.filter(function (x) { return !gone[x.id]; });
      if (left.length === doc.items.length) throw noteErr_('not_found', 'none');
      doc.items = left;
    } else {
      var want = String(a.id || '');
      for (i = 0; i < doc.items.length; i++) if (doc.items[i].id === want) item = doc.items[i];
      if (!item) throw noteErr_('not_found', 'none');
      if (op === 'del') doc.items.splice(doc.items.indexOf(item), 1);
      else if (op === 'set') {
        var any = false, kind = a.k !== undefined ? noteKind_(a.k) : item.k;
        if (a.text !== undefined) { item.text = noteText_(a.text, kind); any = true; }   // checked against the list it ends in
        if (kind !== item.k) {   // to the other list, last there (a 메모 has no time and no tick; the text fits the list it ends in)
          var to = kind;
          if (doc.items.filter(function (x) { return x.k === to; }).length >= NOTES_.MAX) throw noteErr_('busy', 'full');
          if (!to) noteText_(item.text, 0);
          noteRenumber_(doc.items, to);
          item.ord = noteOpen_(doc.items, to).length + 1;
          item.k = to;
          item.done = 0;
          if (to === 1) { item.due = 0; item.seen = 0; }
          noteRenumber_(doc.items, 1 - to);
          any = true;
        }
        if (a.due !== undefined) { if (!item.k) { item.due = noteDue_(a.due, now); item.seen = 0; } any = true; }
        if (a.done !== undefined) { if (!item.k) item.done = Number(a.done) && a.done !== '0' ? now : 0; any = true; }
        if (a.seen !== undefined) { if (Number(a.seen) && a.seen !== '0') item.seen = now; any = true; }
        if (a.after !== undefined) {   // the user's order: right after the note `after` names ('' = first); one gone elsewhere: no move
          var after = String(a.after || ''), list = noteOpen_(doc.items, item.k).filter(function (x) { return x !== item; }), at = 0;
          if (after) for (at = -1, i = 0; i < list.length; i++) if (list[i].id === after) at = i + 1;
          if (!item.done && at >= 0) {
            list.splice(at, 0, item);
            list.forEach(function (x, n) { x.ord = n + 1; });
          }
          any = true;
        }
        if (!any) throw noteErr_('invalid_argument', 'patch');
      } else throw noteErr_('invalid_argument', 'patch');
    }
    if (added) {   // the draft that was just sent is done with: the same text, or what this device had pushed of it before the send
      var dr = noteDraftGet_(aid), sentText = doc.items[doc.items.length - 1].text;
      if (dr && (dr.text.trim() === sentText || (dr.by === String(by || '') && sentText.indexOf(dr.text.trim()) === 0)))
        write_(docKey_(aid, 'notedraft'), { value: null, at: now });
    }
    doc.reqs.push(req);
    while (doc.reqs.length > NOTES_.REQ_KEEP) doc.reqs.shift();
    if (notesBytes_({ items: doc.items, reqs: doc.reqs }) > NOTES_.BYTES) throw noteErr_('busy', 'bytes');
    var n = bump_(aid);
    write_(docKey_(aid, 'notes'), { seq: n, value: { items: doc.items, reqs: doc.reqs }, at: now, by: by });
    var view = notesView_(aid);
    if (added) view.id = added;
    return view;
  });
}
