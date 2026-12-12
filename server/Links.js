/* 바로가기 (shortcuts), docs/SERVER.md "바로가기".
 *
 * Server-only documents (SERVER_DOCS_), changed by calls that carry a request id like noteDo_ (a repeat is answered, never done twice):
 *   links:0 .. links:f   {items: [item]}: the shortcuts, in the bucket of the first hex digit of the id (item.id = 'l' + 8 hex)
 *   linkmeta             {folders: [{id 'f' + 6 hex, name, p: parent folder id or ''}], reqs, slotmap: {"3": id} (the k-th web link in `linksOrder_`, built again at every change), mig}; every change
 *                        writes it, so its seq is the list's change number (`linksSeq_`, status `linksSeq`)
 *   linkuse              {id: [uses, last, rev]} (no bump: a click never wakes the other devices)
 *   licon:<id>           {png: base64 of a 64 px PNG <= 12 KB, at}
 * item {id, label <= 200, kind web | app | pc, target <= 4096, fold, ord, pin, icon, rev, del, at, by}
 *   web: an http(s) address (or `claude`), on every device; app: an Android package name, only the phone adds it and shows it;
 *   pc: a local program path or shell:AppsFolder id, no arguments, no UNC, only a PC adds it and shows it. `ord` is a number
 *   (a move puts a note between its neighbours); `rev` is the change number that last wrote the item, `del` the time it went to
 *   the trash (30 days; its tombstone is what tells the other devices); `icon` is the rev of the icon (0 none); `by` the device
 *   that added it (a PC that did not add a program asks once before it runs it).
 * No limit on the count; the guard is the size of a bucket (LINKS_.BUCKET_BYTES, 1 MB) and of the account (LINKS_.ACCOUNT_BYTES, 8 MB).
 * `wait` and `status` carry only the seq of these documents (Code.js WAIT_SEQ_ONLY_): a client asks `links {since}`.
 *
 * Migration: the first call builds the links from the `slots` document (1-60, pins, uses) once. `slots` is then a derived view of
 * the first 30 web links (`linksDerive_`) that builds from before this (PC, phone, extension) go on reading and writing: their
 * `put` is a per-key diff against the view (`linksFromSlotsPut_`); what it removes goes to the trash. */

var LINKS_ = {
  LABEL: 200, TARGET: 4096, FOLDER: 60, FOLDERS: 300, ADD_MAX: 500, ICON_IDS: 60, ICON_B64: 12288,
  BUCKET_BYTES: 1000000, ACCOUNT_BYTES: 8000000,   // a bucket document, and the buckets + linkuse + linkmeta together (the VM's store allows 1 MiB a value); checked before writing
  ICON_MAX: 400,
  TRASH_MS: 30 * 86400000, REQ_KEEP: 40, SLOT_MAX: 30, SLOT_CHARS: 8600, SLOT_LABEL: 79, SLOT_TARGET: 2047, SLOT_BYTES: 8900, PAGE_BYTES: 600000
};

var LINKS_BUCKETS_ = '0123456789abcdef'.split('');

function linkErr_(kind, key, vars) { return new Error(kind + ': ' + T_('links.' + key, vars)); }
function linksBytes_(v) { return Utilities.newBlob(typeof v === 'string' ? v : JSON.stringify(v)).getBytes().length; }

/* the change number of the shortcut list (every change writes `linkmeta`); the web page and the devices reload when it moves */
function linksSeq_(aid) { var d = read_(docKey_(aid, 'linkmeta')); return d ? Number(d.seq) || 0 : 0; }

/* ------------------------------------------------------------------ validation */

function linkText_(raw, max, key) {
  var s = String(raw === undefined || raw === null ? '' : raw).replace(/[\u0000-\u001f\u007f-\u009f‪-‮⁦-⁩]/g, ' ').replace(/\s+/g, ' ').trim();
  if (Array.from(s).length > max) throw linkErr_('invalid_argument', key, { c: max });
  return s;
}

/* the target of `kind`, or an invalid_argument error. `src` is who writes it: pc, android or web */
function linkTarget_(kind, raw, src) {
  var t = String(raw === undefined || raw === null ? '' : raw).trim();
  if (!t || t.length > LINKS_.TARGET) throw linkErr_('invalid_argument', 'target', { c: LINKS_.TARGET });
  if (kind === 'web') {
    if (/^claude$/i.test(t)) return 'claude';
    if (!/^https?:\/\/[^\s"\\\x00-\x20]+$/i.test(t)) throw linkErr_('invalid_argument', 'web');
    return t;
  }
  if (kind === 'app') {
    if (src !== 'android') throw linkErr_('invalid_argument', 'perm');
    if (!/^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+)+$/.test(t) || t.length > 255) throw linkErr_('invalid_argument', 'app');
    return t;
  }
  if (kind === 'pc') {
    if (src !== 'pc') throw linkErr_('invalid_argument', 'perm');
    // a local path or an installed app's shell id: no arguments, no UNC, no characters a file name cannot hold
    if (!(/^[A-Za-z]:\\[^"<>|*?\x00-\x1f]+$/.test(t) || /^shell:AppsFolder\\[A-Za-z0-9._!-]+$/.test(t)) || /\\\\/.test(t.slice(2)))
      throw linkErr_('invalid_argument', 'pc');
    return t;
  }
  throw linkErr_('invalid_argument', 'kind');
}

function linkLabel_(raw, kind, target) {
  var s = linkText_(raw, LINKS_.LABEL, 'label');
  if (s) return s;
  if (kind === 'web') { var m = /^https?:\/\/([^\/?#:]+)/i.exec(target); if (m) return m[1].replace(/^www\./i, '').slice(0, LINKS_.LABEL); }
  if (kind === 'pc') return target.replace(/^.*\\/, '').replace(/\.[A-Za-z0-9]{1,5}$/, '').slice(0, LINKS_.LABEL) || target.slice(0, LINKS_.LABEL);
  return target.slice(0, LINKS_.LABEL);
}

function linksReq_(raw) {
  var req = String(raw || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw linkErr_('invalid_argument', 'req');
  return req;
}

/* ------------------------------------------------------------------ the documents */

function linksMeta_(aid) {
  var d = read_(docKey_(aid, 'linkmeta')), v = d && d.value && typeof d.value === 'object' ? d.value : {};
  var folders = [];
  (Array.isArray(v.folders) ? v.folders : []).forEach(function (f) {
    if (f && /^f[0-9a-f]{6}$/.test(String(f.id)) && typeof f.name === 'string') folders.push({ id: f.id, name: f.name, p: /^f[0-9a-f]{6}$/.test(String(f.p)) ? f.p : '' });
  });
  return { seq: d ? Number(d.seq) || 0 : 0, exists: !!d, folders: folders, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [],
    slotmap: v.slotmap && typeof v.slotmap === 'object' && !Array.isArray(v.slotmap) ? v.slotmap : {},
    sizes: v.sizes && typeof v.sizes === 'object' && !Array.isArray(v.sizes) ? v.sizes : {}, purgeSeq: Number(v.purgeSeq) || 0 };
}

function linkClean_(it) {
  if (!it || !/^l[0-9a-f]{8}$/.test(String(it.id)) || typeof it.label !== 'string' || typeof it.target !== 'string') return null;
  return { id: it.id, label: it.label, kind: it.kind === 'app' || it.kind === 'pc' ? it.kind : 'web', target: it.target,
    fold: /^f[0-9a-f]{6}$/.test(String(it.fold)) ? it.fold : '', ord: isFinite(Number(it.ord)) ? Number(it.ord) : 0, pin: Number(it.pin) ? 1 : 0,
    icon: Number(it.icon) || 0, rev: Number(it.rev) || 0, del: Number(it.del) || 0, at: Number(it.at) || 0, by: String(it.by || '') };
}

/* a transaction on the account's shortcuts: buckets are read when first needed and written together at the end */
function linksTx_(aid) {
  var st = { aid: aid, meta: linksMeta_(aid), buckets: {}, dirty: {}, n: 0, changed: {}, folderChange: false, gone: [], writes: {}, dels: [] };
  st.bucket = function (d) {
    if (!st.buckets[d]) {
      var doc = read_(docKey_(aid, 'links:' + d)), v = doc && doc.value, list = [];
      (v && Array.isArray(v.items) ? v.items : []).forEach(function (it) { var c = linkClean_(it); if (c) list.push(c); });
      st.buckets[d] = { seq: doc ? Number(doc.seq) || 0 : 0, items: list };
    }
    return st.buckets[d];
  };
  st.all = function () { var out = []; LINKS_BUCKETS_.forEach(function (d) { st.bucket(d).items.forEach(function (it) { out.push(it); }); }); return out; };
  st.find = function (id) { id = String(id || ''); if (!/^l[0-9a-f]{8}$/.test(id)) return null; var l = st.bucket(id.charAt(1)).items; for (var i = 0; i < l.length; i++) if (l[i].id === id) return l[i]; return null; };
  st.rev = function () { if (!st.n) st.n = bump_(aid); return st.n; };
  st.touch = function (it) { it.rev = st.rev(); st.dirty[it.id.charAt(1)] = 1; st.changed[it.id] = it; };
  st.add = function (it) { st.bucket(it.id.charAt(1)).items.push(it); st.touch(it); };
  return st;
}

/* the ord that puts an item last in folder `fold` (live items only) */
function linksLastOrd_(items, fold) {
  var m = 0;
  items.forEach(function (it) { if (!it.del && it.fold === fold && it.ord > m) m = it.ord; });
  return Math.floor(m) + 1;
}

function linksFolderOk_(meta, id) { id = String(id || ''); if (!id) return ''; for (var i = 0; i < meta.folders.length; i++) if (meta.folders[i].id === id) return id; throw linkErr_('not_found', 'folder'); }

function linksNewId_(st) {
  var id;
  do { id = 'l' + random_().slice(0, 8); } while (st.find(id));
  return id;
}

/* ------------------------------------------------------------------ the old `slots` document */

function linkSlotParse_(raw) {
  if (typeof raw !== 'string') return null;
  var bar = raw.indexOf('|');
  if (bar < 0) return null;
  var label = raw.slice(0, bar).trim(), target = raw.slice(bar + 1).trim();
  if (!label || !target) return null;
  if (!/^claude$/i.test(target) && !/^https?:\/\/[^\s"\\\x00-\x20]+$/i.test(target)) return null;
  return { label: label.slice(0, LINKS_.LABEL), target: /^claude$/i.test(target) ? 'claude' : target };
}

function linksSlotsDoc_(aid) {
  var d = read_(docKey_(aid, 'slots')), v = d && d.value && typeof d.value === 'object' ? d.value : {};
  return { seq: d ? Number(d.seq) || 0 : 0, slots: v.slots && typeof v.slots === 'object' && !Array.isArray(v.slots) ? v.slots : {},
    meta: v.meta && typeof v.meta === 'object' && !Array.isArray(v.meta) ? v.meta : {}, doc: d };
}

/* the first call of an account: its links from `slots` (kept as it was), once. Inside the lock. */
function linksEnsure_(st) {
  if (st.meta.exists) return;
  var sd = linksSlotsDoc_(st.aid), now = Date.now(), uses = {};
  Object.keys(sd.slots).map(Number).filter(function (k) { return k >= 1 && k <= 60; }).sort(function (a, b) { return a - b; }).forEach(function (k) {
    var p = linkSlotParse_(sd.slots[String(k)]);
    if (!p) return;
    var m = sd.meta[String(k)], id = linksNewId_(st), it = { id: id, label: p.label, kind: 'web', target: p.target, fold: '', ord: k,
      pin: Array.isArray(m) && Number(m[0]) ? 1 : 0, icon: 0, rev: 0, del: 0, at: now, by: 'slots' };
    st.add(it);
    st.meta.slotmap[String(k)] = id;
    if (Array.isArray(m) && Number(m[1]) > 0) uses[id] = [Math.min(9999, Math.floor(Number(m[1]))), 0, it.rev];
  });
  st.migUses = uses;
  st.meta.exists = true;
  st.rev();
}

/* THE order of the shortcuts (the same on the web page, the phone and the PC; docs/SERVER.md "바로가기"): pinned first, then the folder's rank
   (root 0, then the folders in pre-order of the tree, siblings in the `folders` array order: never a name compare), then `ord`, then the id
   (a plain compare of ASCII). The number a row shows is its place in the list a device shows, counted again at every draw. */
function linksFolderRank_(folders) {
  var kids = {}, rank = { '': 0 }, n = 0, ids = {};
  (folders || []).forEach(function (f) { ids[f.id] = 1; });
  (folders || []).forEach(function (f) { var p = f.p && ids[f.p] ? f.p : ''; (kids[p] = kids[p] || []).push(f.id); });
  (function walk(p) { (kids[p] || []).forEach(function (id) { if (rank[id] === undefined) { rank[id] = ++n; walk(id); } }); })('');
  return rank;
}

function linksOrder_(items, folders) {
  var rank = linksFolderRank_(folders), r = function (it) { return rank[it.fold || ''] || 0; };
  return items.slice().sort(function (a, b) {
    return (b.pin ? 1 : 0) - (a.pin ? 1 : 0) || r(a) - r(b) || a.ord - b.ord || (a.id < b.id ? -1 : a.id > b.id ? 1 : 0);
  });
}

/* what old builds read in `slots`: the first LINKS_.SLOT_MAX web links in that order, slot k = the k-th that fits within what an old build can hold
   (no slot is kept for a link any more: a delete, a pin or a move renumbers, so the slots are the places in the list) */
function linksDerive_(st) {
  var items = linksOrder_(st.all().filter(function (it) { return !it.del && it.kind === 'web' && linkSlotFits_(it); }), st.meta.folders), map = {};
  items.slice(0, LINKS_.SLOT_MAX).forEach(function (it, i) { map[String(i + 1)] = it.id; });
  st.meta.slotmap = map;
  return map;
}

/* the line of a link in the `slots` view */
function linkSlotLine_(it) { return it.label.replace(/[|\r\n]/g, ' ').slice(0, LINKS_.SLOT_LABEL).trim() + ' | ' + it.target; }

function linkSlotFits_(it) { return it.target.length <= LINKS_.SLOT_TARGET; }

/* the `slots` value of the derived view, trimmed to what the document may hold */
function linksSlotsValue_(st, uses) {
  var byId = {}, slots = {}, meta = {}, size = 80;
  st.all().forEach(function (it) { byId[it.id] = it; });
  Object.keys(st.meta.slotmap).map(Number).sort(function (a, b) { return a - b; }).forEach(function (n) {
    var it = byId[st.meta.slotmap[String(n)]];
    if (!it) return;
    var line = linkSlotLine_(it);
    if (size + line.length + 12 > LINKS_.SLOT_CHARS) { delete st.meta.slotmap[String(n)]; return; }
    var u = uses[it.id] ? Number(uses[it.id][0]) || 0 : 0, was = size;
    slots[String(n)] = line;
    if (it.pin || u) meta[String(n)] = [it.pin, Math.min(9999, u)];
    // the document as it will be stored, in bytes (a Korean character is 3): the link that does not fit stays out of the view
    var v1 = { slots: slots, updated: Date.now(), by: 'links', v: 3 };
    if (Object.keys(meta).length) v1.meta = meta;
    if (linksBytes_(JSON.stringify({ seq: st.n, value: v1, at: Date.now(), by: 'links' })) > LINKS_.SLOT_BYTES) {
      delete slots[String(n)]; delete meta[String(n)]; delete st.meta.slotmap[String(n)]; return;
    }
    size = was + line.length + 12;
  });
  var v = { slots: slots, updated: Date.now(), by: 'links', v: 3 };
  if (Object.keys(meta).length) v.meta = meta;
  return v;
}

function linksUseDoc_(aid) {
  var d = read_(docKey_(aid, 'linkuse')), v = d && d.value && typeof d.value === 'object' && !Array.isArray(d.value) ? d.value : {};
  return { seq: d ? Number(d.seq) || 0 : 0, uses: v };
}

/* writes everything a transaction changed in ONE setProperties call (the buckets, `linkuse`, `linkmeta`, the icons, the change number `q:`): a
   refused change leaves nothing behind. Each bucket is within LINKS_.BUCKET_BYTES and the account within LINKS_.ACCOUNT_BYTES, checked before
   anything is written. The derived `slots` is written with it unless `quiet` (an old build's put: the caller writes `slots` itself). Inside the lock. */
function linksSave_(st, by, req, quiet) {
  var now = Date.now(), d, slotsNow = null, batch = {}, sizes = st.meta.sizes, total = 0, text = {};
  if (!st.n) return null;   // nothing changed
  LINKS_BUCKETS_.forEach(function (x) {
    if (!st.buckets[x] || !st.dirty[x]) return;
    var b = st.buckets[x], keep = [];
    b.items.forEach(function (it) {
      if (!it.del || now - it.del < LINKS_.TRASH_MS || (st.changed[it.id] && st.changed[it.id].rev === st.n)) keep.push(it);
      else { st.gone.push(it.id); if (it.icon) st.dels.push(docKey_(st.aid, 'licon:' + it.id)); }   // the trash is emptied after 30 days
    });
    b.items = keep;
  });
  if (st.gone.length) st.meta.purgeSeq = st.n;   // an item left for good (a purge or the 30-day prune): a device that last read before it cannot hear of it in a delta, so it reads the whole list (links: full)
  var useDoc = linksUseDoc_(st.aid), uses = useDoc.uses;
  if (st.migUses) { Object.keys(st.migUses).forEach(function (id) { uses[id] = st.migUses[id]; }); }
  st.gone.forEach(function (id) { delete uses[id]; });
  if (req) { st.meta.reqs.push(req); while (st.meta.reqs.length > LINKS_.REQ_KEEP) st.meta.reqs.shift(); }
  for (d in st.dirty) {
    text[d] = JSON.stringify({ seq: st.n, value: { items: st.buckets[d].items }, at: now, by: by });
    sizes[d] = linksBytes_(text[d]);
    if (sizes[d] > LINKS_.BUCKET_BYTES) { delete PENDING_[st.aid]; throw linkErr_('busy', 'bytes'); }   // a refused change leaves not even a new change number
  }
  linksDerive_(st);
  slotsNow = linksSlotsValue_(st, uses);
  var useText = JSON.stringify({ seq: st.n, value: uses, at: now, by: by });
  var metaText = JSON.stringify({ seq: st.n, value: { folders: st.meta.folders, reqs: st.meta.reqs, slotmap: st.meta.slotmap, sizes: sizes, purgeSeq: st.meta.purgeSeq || 0, mig: 1 }, at: now, by: by });
  LINKS_BUCKETS_.forEach(function (x) { total += Number(sizes[x]) || 0; });
  if (total + linksBytes_(useText) + linksBytes_(metaText) > LINKS_.ACCOUNT_BYTES) { delete PENDING_[st.aid]; throw linkErr_('busy', 'bytes'); }   // before anything is written
  for (d in st.dirty) batch[docKey_(st.aid, 'links:' + d)] = text[d];
  if (st.migUses || st.gone.length) batch[docKey_(st.aid, 'linkuse')] = useText;
  batch[docKey_(st.aid, 'linkmeta')] = metaText;
  Object.keys(st.writes).forEach(function (k) { batch[k] = st.writes[k]; });
  if (st.legacy) {   // an old build's put: its own stamp on the document, written with the rest (one seq, one batch)
    if (st.legacy.by !== undefined) slotsNow.by = st.legacy.by;
    if (st.legacy.updated !== undefined) slotsNow.updated = st.legacy.updated;
    batch[docKey_(st.aid, 'slots')] = JSON.stringify({ seq: st.n, value: slotsNow, at: now, by: st.legacy.dev });
  } else if (!quiet) {
    var cur = linksSlotsDoc_(st.aid);
    if (JSON.stringify({ s: cur.slots, m: cur.meta }) !== JSON.stringify({ s: slotsNow.slots, m: slotsNow.meta || {} }))
      batch[docKey_(st.aid, 'slots')] = JSON.stringify({ seq: st.n, value: slotsNow, at: now, by: 'links' });
  }
  batch['q:' + st.aid] = String(st.n);
  props_().setProperties(batch);
  delete PENDING_[st.aid];   // st.n is past any number bumped earlier in this lock, and the documents are written (as commit_)
  cache_().put('q:' + st.aid, String(st.n), 21600);
  st.dels.forEach(function (k) { props_().deleteProperty(k); });   // the icons of what is gone: an orphan left by a failure here is harmless
  st.meta.seq = st.n;
  return slotsNow;
}

/* ------------------------------------------------------------------ views */

function linkOut_(it) { return { id: it.id, label: it.label, kind: it.kind, target: it.target, fold: it.fold, ord: it.ord, pin: it.pin, icon: it.icon, rev: it.rev, del: it.del, at: it.at, by: it.by }; }

/* `links {since, trash, after, limit}`: with since 0 every live item, else what changed after it (a deleted item as its tombstone); trash 1: the deleted
   ones. The items come in id order, at most `limit` (default 1,500, up to 3,000) after the id `after`; `next` is the id to ask after for the rest ('' when
   this was the last page). Every page of a read carries the same seq: when it differs from the first page's, the read starts again. */
function linksView_(aid, since, trash, after, limit) {
  var st = linksTx_(aid);
  if (!st.meta.exists) locked_(function () { st = linksTx_(aid); linksEnsure_(st); linksSave_(st, 'server', '', true); });   // quiet: `slots` stays as it was until a change
  since = Math.floor(Number(since)) || 0;
  var now = Date.now(), full = since <= 0 || since > st.meta.seq || since < (st.meta.purgeSeq || 0), out = [], total = 0, ud = linksUseDoc_(aid), uses = {}, seen = {}, next = '';
  after = /^l[0-9a-f]{0,8}$/.test(String(after || '')) ? String(after || '') : '';
  limit = Math.max(1, Math.min(3000, Math.floor(Number(limit)) || 1500));
  LINKS_BUCKETS_.forEach(function (d) {
    var b = st.bucket(d);
    if (!full && !trash && b.seq <= since) return;
    b.items.forEach(function (it) {
      if (!it.del) total++;
      if (trash) { if (it.del && now - it.del < LINKS_.TRASH_MS) out.push(linkOut_(it)); return; }
      if (full ? !it.del : it.rev > since) out.push(it);
    });
  });
  out.sort(function (x, y) { return x.id < y.id ? -1 : x.id > y.id ? 1 : 0; });
  if (after) out = out.filter(function (it) { return it.id > after; });
  if (out.length > limit) { out = out.slice(0, limit); next = out[out.length - 1].id; }
  var bytes = 0, k;   // a page is also bounded in bytes (a PC's WinINet reads 1 MiB): 1,500 long addresses are several pages
  for (k = 0; k < out.length; k++) {
    bytes += linksBytes_(JSON.stringify(linkOut_(out[k]))) + 1;
    if (bytes > LINKS_.PAGE_BYTES && k > 0) { out = out.slice(0, k); next = out[k - 1].id; break; }
  }
  out = out.map(function (it) { seen[it.id] = 1; return linkOut_(it); });
  // the counts of the page's items (a click does not move the seq: a device sees the others' counts at its next full load)
  Object.keys(ud.uses).forEach(function (id) { var u = ud.uses[id]; if (seen[id]) uses[id] = [Number(u[0]) || 0, Number(u[1]) || 0]; });
  return { seq: st.meta.seq, now: now, full: full, trash: !!trash, items: out, folders: st.meta.folders, uses: uses, total: total, next: next, slots: st.meta.slotmap };
}

/* the answer of a change: what it wrote, and the folders */
function linksDelta_(st, extra) {
  var items = Object.keys(st.changed).map(function (id) { return linkOut_(st.changed[id]); }), more = false;
  if (items.length > 20 && linksBytes_(JSON.stringify(items)) > LINKS_.PAGE_BYTES) { items = []; more = true; }   // a long reply (a whole folder renumbered): the client reads the delta in pages
  var out = { seq: st.meta.seq, now: Date.now(), items: items, folders: st.meta.folders };
  if (more) out.more = true;
  if (extra) Object.keys(extra).forEach(function (k) { out[k] = extra[k]; });
  return out;
}

/* ------------------------------------------------------------------ changes */

/* one change: op add {items}, set {id, patch}, del {ids, purge}, move {ids, fold, after}, folder {op, id, name, p, after}, used {id}, icon {id, png}.
   `src` is pc, android or web (what it may add), `by` the device id */
function linkDo_(aid, src, by, req, op, a) {
  a = a && typeof a === 'object' ? a : {};
  if (op === 'used') return linkUsed_(aid, by, a.id);
  req = linksReq_(req);
  rateLimit_('links', aid, by);
  return locked_(function () {
    var st = linksTx_(aid), now = Date.now(), i, extra = null;
    linksEnsure_(st);
    var seen = linksReqSeen_(st.meta.reqs, req);
    if (seen !== null) {   // a lost answer asked again: nothing is done twice, and a folder it made is named again
      var again = linksDelta_(st, seen ? { folder: seen } : null);
      again.items = []; again.repeat = true;
      return again;
    }
    if (op === 'add') extra = linkAdd_(st, src, by, a.items, now);
    else if (op === 'set') (linkIds_(a.id).length ? linkIds_(a.id) : (function () { throw linkErr_('not_found', 'none'); })()).forEach(function (id) { linkSet_(st, src, id, a.patch); });   // one id or a list (the same patch for each: pin, fold, restore)
    else if (op === 'del') extra = linkDel_(st, a.ids, !!a.purge, now);
    else if (op === 'move') linkMove_(st, a.ids, a.fold, a.after, a.before);
    else if (op === 'folder') extra = linkFolder_(st, a);
    else if (op === 'icon') linkIconSet_(st, a.id, a.png);
    else throw linkErr_('invalid_argument', 'patch');
    if (!st.n) st.rev();   // a request that changed nothing still records its id
    linksSave_(st, by, req + (extra && extra.folder ? '|' + extra.folder : ''), false);   // a folder made by this request is kept with its id
    return linksDelta_(st, extra);
  });
}

function linkAdd_(st, src, by, list, now) {
  if (!Array.isArray(list) || !list.length || list.length > LINKS_.ADD_MAX) throw linkErr_('invalid_argument', 'add', { n: LINKS_.ADD_MAX });
  var all = st.all(), last = {}, ids = [], dups = 0, i;
  list.forEach(function (raw) {
    raw = raw && typeof raw === 'object' ? raw : {};
    var kind = raw.kind === 'app' || raw.kind === 'pc' ? raw.kind : 'web', target = linkTarget_(kind, raw.target, src);
    var label = linkLabel_(raw.label, kind, target), fold = linksFolderOk_(st.meta, raw.fold);
    var mine = /^l[0-9a-f]{8}$/.test(String(raw.id || '')) ? String(raw.id) : '';
    var have = mine ? st.find(mine) : null;
    if (!have) for (i = 0; i < all.length; i++) if (!all[i].del && all[i].kind === kind && all[i].target === target && all[i].fold === fold) { have = all[i]; break; }
    if (have) { if (have.del) { have.del = 0; st.touch(have); } dups++; ids.push(have.id); return; }
    if (last[fold] === undefined) last[fold] = linksLastOrd_(all, fold);
    var it = { id: mine || linksNewId_(st), label: label, kind: kind, target: target, fold: fold, ord: last[fold]++, pin: Number(raw.pin) ? 1 : 0, icon: 0,
      rev: 0, del: 0, at: now, by: String(by || '').slice(0, 40) };
    all.push(it);
    st.add(it);
    ids.push(it.id);
  });
  return { ids: ids, dups: dups };
}

function linkSet_(st, src, id, p) {
  var it = st.find(id), any = false;
  if (!it) throw linkErr_('not_found', 'none');
  p = p && typeof p === 'object' ? p : {};
  if (p.label !== undefined) { it.label = linkLabel_(p.label, it.kind, it.target); any = true; }
  if (p.target !== undefined) { it.target = linkTarget_(it.kind, p.target, src); any = true; }
  if (p.fold !== undefined) { it.fold = linksFolderOk_(st.meta, p.fold); it.ord = linksLastOrd_(st.all(), it.fold); any = true; }
  if (p.pin !== undefined) { it.pin = Number(p.pin) ? 1 : 0; any = true; }
  if (p.del !== undefined && !Number(p.del)) { it.del = 0; any = true; }   // out of the trash
  if (!any) throw linkErr_('invalid_argument', 'patch');
  st.touch(it);
}

function linkIds_(raw) {
  var ids = Array.isArray(raw) ? raw : [raw];
  return ids.slice(0, 2000).map(String).filter(function (id) { return /^l[0-9a-f]{8}$/.test(id); });
}

/* null: this request id was not seen; else the folder id it made ('' when none) */
function linksReqSeen_(reqs, req) {
  var i, e;
  for (i = 0; i < reqs.length; i++) {
    e = String(reqs[i]);
    if (e === req) return '';
    if (e.indexOf(req + '|') === 0) return e.slice(req.length + 1);
  }
  return null;
}

function linkDel_(st, raw, purge, now) {
  var ids = linkIds_(raw), n = 0;
  ids.forEach(function (id) {
    var it = st.find(id);
    if (!it) return;
    if (purge && !it.del) { it.del = now; st.touch(it); n++; return; }   // a live one goes to the trash first: its tombstone is how the other devices hear of it
    if (purge) {   // gone for good, with its icon
      var l = st.bucket(id.charAt(1)).items;
      l.splice(l.indexOf(it), 1);
      st.dirty[id.charAt(1)] = 1;
      st.gone.push(id);
      st.dels.push(docKey_(st.aid, 'licon:' + id));
      n++;
      return;
    }
    if (it.del) return;
    it.del = now;
    st.touch(it);
    n++;
  });
  if (!n) throw linkErr_('not_found', 'none');
  if (purge) st.rev();
  return { n: n };
}

/* moves `ids` into folder `fold`, in front of item `before`, or right after item `after` ('' = first, undefined / null = last); `before` wins.
   The new ord lies between the two neighbours in the folder's ord order, so inside a (pin, folder) group the rows land where the client put them. */
function linkMove_(st, raw, fold, after, before) {
  var ids = linkIds_(raw), moved = [], seen = {}, all = st.all();
  ids.forEach(function (id) { var it = st.find(id); if (it && !it.del && !seen[id]) { seen[id] = 1; moved.push(it); } });
  if (!moved.length) throw linkErr_('not_found', 'none');
  fold = linksFolderOk_(st.meta, fold);
  var sib = all.filter(function (it) { return !it.del && it.fold === fold && !seen[it.id]; }).sort(function (a, b) { return a.ord - b.ord || (a.id < b.id ? -1 : a.id > b.id ? 1 : 0); }), at = sib.length;
  if (before !== undefined && before !== null && String(before)) {
    var bi = -1;
    for (var j = 0; j < sib.length; j++) if (sib[j].id === String(before)) bi = j;
    if (bi < 0) { if (seen[String(before)]) return; throw linkErr_('not_found', 'none'); }   // in front of itself: nothing to do
    at = bi;
  } else if (after !== undefined && after !== null) {
    at = 0;
    if (String(after)) for (var i = 0; i < sib.length; i++) if (sib[i].id === String(after)) at = i + 1;
  }
  moved.sort(function (a, b) { return ids.indexOf(a.id) - ids.indexOf(b.id); });
  var lo = at > 0 ? sib[at - 1].ord : null, hi = at < sib.length ? sib[at].ord : null, m = moved.length;
  var from = lo === null ? (hi === null ? 0 : hi - m - 1) : lo, to = hi === null ? from + m + 1 : hi;
  if ((to - from) / (m + 1) < 1e-6) {   // no room between the neighbours: number the whole folder again
    var order = sib.slice(0, at).concat(moved, sib.slice(at));
    order.forEach(function (it, n) { it.fold = fold; it.ord = n + 1; st.touch(it); });
    return;
  }
  moved.forEach(function (it, n) { it.fold = fold; it.ord = from + (to - from) * (n + 1) / (m + 1); st.touch(it); });
}

/* folders: op add {name, p}, rename {id, name}, del {id} (its shortcuts and folders go up one level), move {id, p} */
function linkFolder_(st, a) {
  var meta = st.meta, op = String(a.op || ''), f = null, i;
  var find = function (id) { for (var j = 0; j < meta.folders.length; j++) if (meta.folders[j].id === id) return meta.folders[j]; return null; };
  var name = function () { var s = linkText_(a.name, LINKS_.FOLDER, 'folderName'); if (!s) throw linkErr_('invalid_argument', 'folderName', { c: LINKS_.FOLDER }); return s; };
  if (op === 'add') {
    if (meta.folders.length >= LINKS_.FOLDERS) throw linkErr_('busy', 'folders', { n: LINKS_.FOLDERS });
    var id;
    do { id = 'f' + random_().slice(0, 6); } while (find(id));
    var p = linksFolderOk_(meta, a.p);
    f = { id: id, name: name(), p: p };
    meta.folders.push(f);
  } else {
    f = find(String(a.id || ''));
    if (!f) throw linkErr_('not_found', 'folder');
    if (op === 'rename') f.name = name();
    else if (op === 'move') {
      var np = linksFolderOk_(meta, a.p), up = np;
      while (up) { if (up === f.id) throw linkErr_('invalid_argument', 'folderLoop'); var u = find(up); up = u ? u.p : ''; }
      f.p = np;
    } else if (op === 'del') {
      meta.folders.splice(meta.folders.indexOf(f), 1);
      meta.folders.forEach(function (x) { if (x.p === f.id) x.p = f.p; });
      var next = linksLastOrd_(st.all().filter(function (it) { return it.fold !== f.id; }), f.p);
      st.all().filter(function (it) { return it.fold === f.id && !it.del; }).sort(function (x, y) { return x.ord - y.ord; })
        .forEach(function (it) { it.fold = f.p; it.ord = next++; st.touch(it); });
      st.all().forEach(function (it) { if (it.fold === f.id) { it.fold = f.p; st.touch(it); } });
    } else throw linkErr_('invalid_argument', 'patch');
  }
  st.rev();
  return { folder: f.id };
}

function linkIconSet_(st, id, png) {
  var it = st.find(id);
  if (!it || it.del) throw linkErr_('not_found', 'none');
  png = String(png || '');
  if (!png || png.length > LINKS_.ICON_B64 || !/^iVBORw0KGgo[A-Za-z0-9+\/]*={0,2}$/.test(png)) throw linkErr_('invalid_argument', 'icon');
  if (!it.icon && st.all().filter(function (x) { return x.icon && !x.del; }).length >= LINKS_.ICON_MAX) throw linkErr_('busy', 'icons', { c: LINKS_.ICON_MAX });
  var n = st.rev();
  st.writes[docKey_(st.aid, 'licon:' + it.id)] = JSON.stringify({ seq: n, value: { png: png, at: Date.now() }, at: Date.now(), by: 'icon' });
  it.icon = n;
  st.touch(it);
}

/* a click: counted without bumping the account (no device wakes for it) */
function linkUsed_(aid, by, id) {
  id = String(id || '');
  if (!/^l[0-9a-f]{8}$/.test(id)) throw linkErr_('invalid_argument', 'patch');
  rateLimit_('links', aid, by);
  return locked_(function () {
    var meta = linksMeta_(aid), ud = linksUseDoc_(aid), now = Date.now();
    if (!meta.exists) throw linkErr_('not_found', 'none');
    var u = ud.uses[id] || [0, 0, 0];
    ud.uses[id] = [Math.min(9999, (Number(u[0]) || 0) + 1), now, Number(u[2]) || 0];
    write_(docKey_(aid, 'linkuse'), { seq: meta.seq, value: ud.uses, at: now, by: String(by || '') });
    return { id: id, uses: ud.uses[id][0] };
  });
}

/* the icons of `ids` (PNG as base64): {icons: {id: png}} */
function linkIcons_(aid, ids) {
  var out = {};
  linkIds_(ids).slice(0, LINKS_.ICON_IDS).forEach(function (id) { var d = read_(docKey_(aid, 'licon:' + id)); if (d && d.value && d.value.png) out[id] = d.value.png; });
  return { icons: out };
}

/* ------------------------------------------------------------------ builds from before this: the `slots` document */

/* An old build (or the old page) PUT `slots`: `val` is its whole document, `cur` the stored one (the view it read). The difference
   per key is applied to the links: a key that was filled and is now empty goes to the trash, a changed line edits its link, a new
   one adds a web link in that slot. Returns the `slots` value to store: the derived view of the links. Inside the lock. */
/* an old build's write of `slots`: the diff on the shortcut list. `blind`: it had no base number (it never saw the document it replaces), so what it does
   not name stays and nothing is deleted (an explicit empty value needs the base number too, 연우 board #147). Returns {value, seq}: seq > 0 when the links changed and `slots` is already written in the same
   batch as them at that number (the caller must not write it again), else 0 and the caller writes `value`. Inside the lock. */
function linksFromSlotsPut_(aid, by, cur, val, blind) {
  var st = linksTx_(aid), now = Date.now(), vs = val && val.slots && typeof val.slots === 'object' ? val.slots : {}, vm = val && val.meta && typeof val.meta === 'object' ? val.meta : {};
  if (!st.meta.exists) {   // the migration reads the stored `slots`, which is still `cur`
    linksEnsure_(st);
  }
  var os = cur && cur.value && cur.value.slots && typeof cur.value.slots === 'object' ? cur.value.slots : {}, om = cur && cur.value && cur.value.meta ? cur.value.meta : {};
  var keys = {}, uses = linksUseDoc_(aid).uses, usesChanged = false, lines = null;
  Object.keys(os).concat(Object.keys(vs)).forEach(function (k) { if (/^[1-9][0-9]?$/.test(k) && Number(k) <= 60) keys[k] = 1; });
  Object.keys(keys).forEach(function (k) {
    var addNew = function () {
      var n = { id: linksNewId_(st), label: p.label, kind: 'web', target: p.target, fold: '', ord: linksLastOrd_(st.all(), ''), pin: 0, icon: 0, rev: 0, del: 0, at: now, by: String(by || '').slice(0, 40) };   // a slot that was empty is after the last one (slots are places, not names)
      st.add(n);
      st.meta.slotmap[k] = n.id;
      return n;
    };
    if (blind && (vs[k] === undefined || (typeof vs[k] === 'string' && !vs[k].trim()))) return;   // a write that never saw the document deletes nothing, named empty or not
    var before = typeof os[k] === 'string' ? os[k] : '', after = typeof vs[k] === 'string' ? vs[k] : '';
    var id = st.meta.slotmap[k], it = id ? st.find(id) : null, p;
    if (before !== after) {
      if (!after.trim()) { if (it && !it.del) { it.del = now; st.touch(it); } delete st.meta.slotmap[k]; return; }
      p = linkSlotParse_(after);
      if (!p) return;
      var same = null;
      if (blind) {   // a write that never saw the list: its slot numbers may be from before a renumbering, so a line that is a live link already is that link, not an edit of the one in slot k
        if (!lines) { lines = {}; st.all().forEach(function (x) { if (!x.del && x.kind === 'web') lines[linkSlotLine_(x)] = x; }); }
        same = lines[after.trim()] || null;
      }
      if (same) it = same;   // no edit: its pin and use count (below) go to that link
      else if (it && !it.del && it.kind === 'web') { it.label = p.label; it.target = p.target; st.touch(it); }
      else it = addNew();
    }
    if (!it || it.del) return;
    var a = Array.isArray(vm[k]) ? vm[k] : [0, 0], b = Array.isArray(om[k]) ? om[k] : [0, 0], pin = Number(a[0]) ? 1 : 0;
    if (pin !== (Number(b[0]) ? 1 : 0) && pin !== it.pin) { it.pin = pin; st.touch(it); }
    var u = Math.min(9999, Math.floor(Number(a[1])) || 0), have = uses[it.id] ? Number(uses[it.id][0]) || 0 : 0;
    if (u > have) { uses[it.id] = [u, uses[it.id] ? uses[it.id][1] : 0, st.rev()]; usesChanged = true; }
  });
  if (usesChanged) st.migUses = uses;
  var out;
  if (!st.n) {   // nothing in the links changed: the view as it is, written by the caller
    linksDerive_(st); out = linksSlotsValue_(st, uses);
    if (val && val.by !== undefined) out.by = val.by;   // the writer's own stamp stays on the document
    if (val && val.updated !== undefined) out.updated = val.updated;
    return { value: out, seq: 0 };
  }
  st.legacy = { by: val && val.by, updated: val && val.updated, dev: String(by || '') };
  out = linksSave_(st, by, '', true);
  return { value: out, seq: st.n };
}
