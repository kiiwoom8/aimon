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
 * (오늘의 기록, the day log of `days`, was removed: an old `days` document is left as it is and nothing reads it.)
 *
 * Keep's own features (2026-12-12, feat 2): an item also has `pin` (0|1: pinned notes are first in their list) and `c` (0..11, the
 * colour; Keep's twelve), both stored only when not 0 and always present in the view. A pin change renumbers the list, so a
 * client that only knows `ord` shows the same order, and a drag never changes `pin` (the sort puts pinned first, so the move
 * is clamped inside the note's own group). The archive is its own document `notesarc` {items: [{id, text, k, c, at, arc}]},
 * the latest archived first, at most NOTES_.ARC notes and NOTES_.ARC_BYTES of JSON: noteSet {id, arc: 1} moves a note there
 * (its pin, time and tick dropped), {id, arc: 0} on an archived id brings it back, last in its list; noteDel takes ids of
 * both; noteArc reads the archive. `notes` keeps the archive's count (`arc`) so a view never reads the archive itself.
 * noteImport (a Keep Takeout copied by the web page, lots of NOTES_.IMPORT) adds notes under ids the client made from a hash,
 * so a second import adds nothing. The view says `feat: 2`: a client shows the new features only when it does, because the
 * server may go live days after the apps. */

var NOTES_ = {
  // a note of either list: 10000 characters (a to-do was 200 until 2026-12-08, Kim: "remove 200 char limit"); far past any note,
  // so the real bound is BYTES, the whole document, which answers with its own message (notes.bytes)
  MAX: 50, TEXT: 10000, MEMO_TEXT: 10000, BYTES: 200000, REQ_KEEP: 20,
  ARC: 300, ARC_BYTES: 240000, IMPORT: 100, IMPORT_SLACK: 2000, COLORS: 12, FEAT: 2,
  DONE_KEEP_MS: 3 * 86400000,         // a done note is dropped this long after it was ticked
  DUE_PAST_MS: 400 * 86400000, DUE_FUTURE_MS: 5 * 365 * 86400000
};

var NOTES_TEXT_ = (function (o) {
  ['text', 'full', 'bytes', 'none', 'req', 'due', 'patch', 'arcfull', 'arcbytes'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('notes.' + k, { n: NOTES_.MAX, c: NOTES_.TEXT, a: NOTES_.ARC }); } }); });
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

/* the colour 0..11 (Keep's twelve); a value outside it is a refused change (a stored one is 0) */
function noteColor_(raw) {
  var c = Number(raw);
  if (raw === undefined || raw === null || raw === '' || !isFinite(c) || c !== Math.trunc(c) || c < 0 || c >= NOTES_.COLORS) throw noteErr_('invalid_argument', 'patch');
  return c;
}
function noteColorOr0_(raw) { try { return noteColor_(raw); } catch (e) { return 0; } }

/* a flag sent as 1 or true ('0', 0, false and anything else is 0) */
function noteFlag_(raw) { return raw === true || Number(raw) ? 1 : 0; }

/* the stored notes, malformed items dropped */
function notesDoc_(aid) {
  var v = docValue_(aid, 'notes') || {}, items = [];
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) {
    if (it && /^n[0-9a-f]{8}$/.test(String(it.id)) && typeof it.text === 'string')
      items.push({ id: it.id, text: it.text, due: Number(it.due) || 0, done: Number(it.done) || 0, seen: Number(it.seen) || 0,
        at: Number(it.at) || 0, ord: Number(it.ord) > 0 ? Number(it.ord) : 0, k: noteKind_(it.k), pin: noteFlag_(it.pin), c: noteColorOr0_(it.c) });
  });
  return { items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [], arc: Math.max(0, Math.trunc(Number(v.arc)) || 0) };
}

/* what is stored: `pin` and `c` only when not 0 */
function notesValue_(doc) {
  return { items: doc.items.map(function (it) {
    var o = {}; Object.keys(it).forEach(function (k) { if ((k !== 'pin' && k !== 'c') || it[k]) o[k] = it[k]; });
    return o;
  }), reqs: doc.reqs, arc: doc.arc || 0 };
}

/* the archive (`notesarc`), the latest archived first, malformed items dropped */
function notesArcDoc_(aid) {
  var v = docValue_(aid, 'notesarc') || {}, items = [];
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) {
    if (it && /^n[0-9a-f]{8}$/.test(String(it.id)) && typeof it.text === 'string')
      items.push({ id: it.id, text: it.text, k: noteKind_(it.k), c: noteColorOr0_(it.c), at: Number(it.at) || 0, arc: Number(it.arc) || 0 });
  });
  return { items: items };
}

function notesArcView_(aid) {
  var d = read_(docKey_(aid, 'notesarc')), n = read_(docKey_(aid, 'notes'));
  return { now: Date.now(), seq: n ? Number(n.seq) || 0 : 0, max: NOTES_.ARC, items: notesArcDoc_(aid).items };
}

/* the open notes of a list in the user's order: pinned first, then by ord; one without (written before the order existed) after them, by its
   time (none last), then as it came */
function noteOpen_(items, k) {
  return items.filter(function (i) { return !i.done && i.k === k; }).sort(function (a, b) {
    var x = a.ord > 0 ? a.ord : 9e15, y = b.ord > 0 ? b.ord : 9e15;
    return (b.pin || 0) - (a.pin || 0) || x - y || (a.due || 9e15) - (b.due || 9e15) || a.at - b.at;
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
    draft: noteDraftGet_(aid), feat: NOTES_.FEAT, arc: doc.arc };
}

function notesBytes_(value) { return Utilities.newBlob(JSON.stringify(value)).getBytes().length; }

/* one change: op 'add' {text, due, id?, k?, pin?, c?}, 'set' {id, text?, due?, done?, seen?, after?, k?, pin?, c?, arc?}, 'del' {id: one id or a
   list, of notes and of archived ones}, 'import' {list: up to NOTES_.IMPORT of {id, text, k, pin, c, arc, at}}; the answer is the view (an import's
   also has {added, archived, skipped, left}: placed in a list, placed in the archive (asked for, or because the list was full), already
   there or not a note, and not placed because the archive is full or the notes' room is used up) */
function noteDo_(aid, by, req, op, a) {
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw noteErr_('invalid_argument', 'req');
  a = a && typeof a === 'object' ? a : {};
  rateLimit_('note', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = notesDoc_(aid), item = null, i, added = '', arcDoc = null, arcChanged = false, counts = null;
    var arcOf = function () { return arcDoc || (arcDoc = notesArcDoc_(aid)); };
    // an add may name its id (`a.id`, n + 8 hex): a device that wrote the note offline already shows it under that id and may
    // have queued a tick or an edit of it; an add whose id is already there is that add again, however many requests later
    var mine = op === 'add' && /^n[0-9a-f]{8}$/.test(String(a.id || '')) ? String(a.id) : '';
    if (doc.reqs.indexOf(req) >= 0) { var rep = notesView_(aid); rep.repeat = true; if (mine) rep.id = mine; return rep; }
    if (mine && doc.items.some(function (x) { return x.id === mine; })) { var again = notesView_(aid); again.repeat = true; again.id = mine; return again; }
    // a done note goes three days after it was ticked, so the list never fills with them
    doc.items = doc.items.filter(function (it) { return !it.done || now - it.done < NOTES_.DONE_KEEP_MS; });
    if (op === 'add') {
      var k = noteKind_(a.k), text = noteText_(a.text, k), due = k ? 0 : noteDue_(a.due, now);
      var pin = noteFlag_(a.pin), color = a.c === undefined || a.c === null ? 0 : noteColor_(a.c);
      if (doc.items.filter(function (x) { return x.k === k; }).length >= NOTES_.MAX) throw noteErr_('busy', 'full');
      var id = mine;
      while (!id || doc.items.some(function (x) { return x.id === id; }) || arcOf().items.some(function (x) { return x.id === id; })) id = 'n' + random_().slice(0, 8);
      noteRenumber_(doc.items, k);
      doc.items.push({ id: id, text: text, due: due, done: 0, seen: 0, at: now, ord: noteOpen_(doc.items, k).length + 1, k: k, pin: pin, c: color });   // last in its list
      if (pin) noteRenumber_(doc.items, k);   // last among the pinned
      added = id;
    } else if (op === 'import') {
      counts = noteImportList_(doc, arcOf(), a.list, now);
      arcChanged = counts.archived > 0;
      if (!counts.added && !counts.archived) { var none = notesView_(aid); none.added = 0; none.archived = 0; none.skipped = counts.skipped; none.left = counts.left; return none; }
    } else if (op === 'del') {   // one id, or several in one change (the web page's 완료 모두 지우기): one request, one rate count
      var gone = {}, ids = Array.isArray(a.id) ? a.id.slice(0, NOTES_.MAX * 2) : [a.id];
      ids.forEach(function (x) { gone[String(x)] = 1; });
      var left = doc.items.filter(function (x) { return !gone[x.id]; }), found = left.length !== doc.items.length;
      if (!found || ids.some(function (x) { return !doc.items.some(function (y) { return y.id === String(x); }); })) {   // some id is not an open note: the archive may have it
        var keep = arcOf().items.filter(function (x) { return !gone[x.id]; });
        if (keep.length !== arcDoc.items.length) { found = true; arcDoc.items = keep; arcChanged = true; }
      }
      if (!found) throw noteErr_('not_found', 'none');
      doc.items = left;
    } else {
      var want = String(a.id || '');
      for (i = 0; i < doc.items.length; i++) if (doc.items[i].id === want) item = doc.items[i];
      var wantArc = op === 'set' && a.arc !== undefined ? noteFlag_(a.arc) : -1;
      if (wantArc === 0 && !item) {   // an archived note back: last in its list, as it was (its pin, time and tick were dropped when it left)
        var old = null;
        arcOf().items.forEach(function (x) { if (x.id === want) old = x; });
        if (!old) throw noteErr_('not_found', 'none');
        if (doc.items.filter(function (x) { return x.k === old.k; }).length >= NOTES_.MAX) throw noteErr_('busy', 'full');
        arcDoc.items = arcDoc.items.filter(function (x) { return x !== old; });
        arcChanged = true;
        noteRenumber_(doc.items, old.k);
        doc.items.push({ id: old.id, text: old.text, due: 0, done: 0, seen: 0, at: old.at || now, ord: noteOpen_(doc.items, old.k).length + 1, k: old.k, pin: 0, c: old.c });
      } else if (!item) throw noteErr_('not_found', 'none');
      else if (wantArc === 1) {   // to the archive, first there; pin, time and tick are dropped
        arcOf().items.unshift({ id: item.id, text: item.text, k: item.k, c: item.c, at: item.at || now, arc: now });
        arcChanged = true;
        doc.items.splice(doc.items.indexOf(item), 1);
        noteRenumber_(doc.items, item.k);
      } else if (wantArc === 0) {   // not archived: nothing to bring back
        throw noteErr_('invalid_argument', 'patch');
      } else if (op === 'set') {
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
          if (item.pin) noteRenumber_(doc.items, to);   // a pinned note goes last among the pinned of the other list
          any = true;
        }
        if (a.due !== undefined) { if (!item.k) { item.due = noteDue_(a.due, now); item.seen = 0; } any = true; }
        if (a.done !== undefined) { if (!item.k) item.done = Number(a.done) && a.done !== '0' ? now : 0; any = true; }
        if (a.seen !== undefined) { if (Number(a.seen) && a.seen !== '0') item.seen = now; any = true; }
        if (a.c !== undefined) { item.c = noteColor_(a.c); any = true; }
        if (a.pin !== undefined) {   // pinned ones are first; the list is renumbered so a client that only knows `ord` shows the same
          var want1 = noteFlag_(a.pin);
          if (want1 !== item.pin) { item.pin = want1; if (!item.done) { item.ord = want1 ? 9e15 : 0.5; noteRenumber_(doc.items, item.k); } }   // pin: last among the pinned; unpin: FIRST among the unpinned (like Keep: a pin pressed by mistake and taken back loses no place)
          any = true;
        }
        if (a.after !== undefined) {   // the user's order: right after the note `after` names ('' = first); one gone elsewhere: no move
          var after = String(a.after || ''), list = noteOpen_(doc.items, item.k).filter(function (x) { return x !== item; }), at = 0;
          if (after) for (at = -1, i = 0; i < list.length; i++) if (list[i].id === after) at = i + 1;
          if (!item.done && at >= 0) {
            list.splice(at, 0, item);
            list.forEach(function (x, n) { x.ord = n + 1; });
            noteRenumber_(doc.items, item.k);   // a drag never changes `pin`: the sort puts a pinned note back among the pinned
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
    if (arcChanged) {
      if (arcDoc.items.length > NOTES_.ARC) throw noteErr_('busy', 'arcfull');
      if (notesBytes_({ items: arcDoc.items }) > NOTES_.ARC_BYTES) throw noteErr_('busy', 'arcbytes');
      doc.arc = arcDoc.items.length;
    }
    var value = notesValue_(doc);
    if (notesBytes_({ items: value.items, reqs: value.reqs }) > NOTES_.BYTES) throw noteErr_('busy', 'bytes');
    var n = bump_(aid);
    if (arcChanged) write_(docKey_(aid, 'notesarc'), { seq: n, value: { items: arcDoc.items }, at: now, by: by });   // first: a crash between the two leaves a note in both, never in neither
    write_(docKey_(aid, 'notes'), { seq: n, value: value, at: now, by: by });
    var view = notesView_(aid);
    if (added) view.id = added;
    if (counts) { view.added = counts.added; view.archived = counts.archived; view.skipped = counts.skipped; view.left = counts.left; }
    return view;
  });
}

/* the notes of one import lot placed in `doc` (the open lists) and `arc` (the archive): a note already there under its id, or one
   that is no note (no text), is skipped; a list that holds NOTES_.MAX sends the rest to the archive; the archive full, or the
   room of the open notes used up with the archive full, leaves the note out (`left`). The archive stays latest-first by its time. */
function noteImportList_(doc, arc, list, now) {
  var counts = { added: 0, archived: 0, skipped: 0, left: 0 };
  if (!Array.isArray(list) || !list.length || list.length > NOTES_.IMPORT) throw noteErr_('invalid_argument', 'patch');
  var have = {}, openBytes = notesBytes_({ items: notesValue_(doc).items, reqs: doc.reqs }), arcBytes = notesBytes_({ items: arc.items }), lists = {};
  doc.items.forEach(function (x) { have[x.id] = 1; });
  arc.items.forEach(function (x) { have[x.id] = 1; });
  list.forEach(function (x) {
    x = x && typeof x === 'object' ? x : {};
    var id = String(x.id || ''), k = noteKind_(x.k), text;
    if (!/^n[0-9a-f]{8}$/.test(id) || have[id]) { counts.skipped++; return; }
    try {
      text = String(x.text === undefined || x.text === null ? '' : x.text).replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/g, '');
      text = noteText_(Array.from(text.replace(/\r\n?/g, '\n').trim()).slice(0, NOTES_.TEXT).join(''), k);
    } catch (e) { counts.skipped++; return; }
    have[id] = 1;
    var t = Math.trunc(Number(x.at)), at = isFinite(t) && t > 0 && t <= now ? t : now, c = noteColorOr0_(x.c);
    var toArc = noteFlag_(x.arc) === 1;
    var openItem = { id: id, text: text, due: 0, done: 0, seen: 0, at: at, ord: 0, k: k, pin: noteFlag_(x.pin), c: c };
    var size = notesBytes_(openItem) + 1;
    if (!toArc) {
      lists[k] = lists[k] === undefined ? doc.items.filter(function (y) { return y.k === k; }).length : lists[k];
      if (lists[k] >= NOTES_.MAX || openBytes + size > NOTES_.BYTES - NOTES_.IMPORT_SLACK) toArc = true;
    }
    if (toArc) {
      var arcItem = { id: id, text: text, k: k, c: c, at: at, arc: at };
      var asize = notesBytes_(arcItem) + 1;
      if (arc.items.length >= NOTES_.ARC || arcBytes + asize > NOTES_.ARC_BYTES - NOTES_.IMPORT_SLACK) { counts.left++; return; }
      arc.items.push(arcItem); arcBytes += asize; counts.archived++;
    } else {
      openItem.ord = 9e15;   // after the open ones; renumbered below
      doc.items.push(openItem); lists[k]++; openBytes += size; counts.added++;
    }
  });
  noteRenumber_(doc.items, 0);
  noteRenumber_(doc.items, 1);
  arc.items.sort(function (p, q) { return q.arc - p.arc; });   // the latest first (a stable sort keeps the lot's order among equals)
  return counts;
}
