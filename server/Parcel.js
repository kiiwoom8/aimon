/* Parcels: a file from one device of an account to another, carried by the pet (docs/SERVER.md "Parcels"; Kim
 * 2026-12-04: "aimon is synced with any device. using this feature, i want to implement file transfer module (for ex
 * load up an image to nyamo then send to wanted device, then nyamo delivers that to the device with bag on her").
 *
 * The bytes never pass through Apps Script: they go to the VM (web/parcel.py, Caddy /parcel/*) with tickets signed here
 * with BACKUP_SECRET (Ops.js opsHmac_, as the social pictures). This file keeps who sent what to whom in the account's
 * `parcels` document (server only: `put` refuses it; devices hear of it through `wait` and read it with parcelInbox) and,
 * when the sender holds the pet, hands her to the receiving device with the parcel's id in the presence document, so the
 * receiver shows her arriving with the bag (`presence.parcel`).
 *
 *   parcelSend(to, name, size, mime)            -> {id, up, exp, max}   the sender; `up` = the VM upload address
 *   parcelReady(id, carry, stateJson, shownMs)  -> the presence document (+ `delivery`: moved | offline | kept)
 *   parcelCancel(id)                            -> {cancelled}          the sender, before ready (the upload failed)
 *   parcelInbox()                               -> {now, list: [...]}   ready parcels for this device
 *   parcelGet(id)                               -> {id, url, name, size, mime, from, exp}   a download link (1 hour)
 *   parcelGot(id)                               -> {got}                the receiver saved it
 *   parcelUnbag()                               -> {dropped}            every file in the bag is dropped
 *
 * The bag (2026-12-10; Kim: "when i let aimon bag a file, then on pc i summon the aimon still wearing the bag, then the aimon
 * put the bag down then file transfer succeeds"): parcelSend('bag', ...) puts a file into the pet's bag instead of naming a
 * device (`bag: 1, to: ''`). presence.bag is the number of files in it (uploading or ready), written only by bagSync_ after
 * every change of the document; she wears the bag on whichever device holds her while it is above 0. Only the device that
 * holds her, and that did not bag the file, lists and downloads it; once every file is got the bag comes off.
 *
 * Limits: 50 MB a file (1 GB with 아이몬 플러스, Plus.js: the ticket then carries `m`), 40 parcels and 1 GB a Korea day per account, a parcel lives 24 hours, rate limit `parcel`.
 */

var PARCEL_ = {
  MAX_BYTES: 50 * 1024 * 1024,     // one file: web/parcel.py MAX_FILE and the Caddy route's max_size agree
  TTL: 24 * 3600000,               // not taken within a day: gone (the VM's sweep deletes the file then too)
  UP_TTL: 30 * 60000,              // the upload ticket
  GET_TTL: 60 * 60000,             // a download link
  UP_STALE: 60 * 60000,            // an upload never confirmed (parcelReady) is dropped after this
  GOT_KEEP: 60 * 60000,            // a taken parcel stays listed this long (the sender's devices see "도착했어요")
  KEEP: 12,                        // entries in the document (it lives in one Script Property)
  DAY_COUNT: 40,
  DAY_BYTES: 1024 * 1024 * 1024,
  NAME_MAX: 120,
  VM: 'https://aimon-132-145-120-208.sslip.io'   // the web page's host (A.WEB_PAGE), where web/parcel.py runs
};

var PARCEL_TEXT_ = {
  device: '보낼 기기를 찾지 못했어요',
  self: '이 기기로는 보낼 수 없어요',
  size: '파일은 50MB까지 보낼 수 있어요',
  sizePlus: '파일은 1GB까지 보낼 수 있어요',
  empty: '빈 파일은 보낼 수 없어요',
  day: '오늘은 파일을 더 보낼 수 없어요. 내일 다시 보내 주세요',
  none: '그 파일을 찾지 못했어요',
  notYours: '이 기기가 보낸 파일이 아니에요',
  notForYou: '이 기기로 온 파일이 아니에요',
  full: '가방이 가득 찼어요. 받을 기기에서 소환해 먼저 꺼내 주세요',
  notReady: '아직 올리는 중인 파일이에요',
  setup: '파일 보내기가 아직 준비되지 않았어요'
};

/* the account's parcels document, purged: expired ones, stale uploads and old taken ones go */
function parcelsOf_(aid, now) {
  var v = docValue_(aid, 'parcels') || {};
  var list = Array.isArray(v.list) ? v.list : [];
  list = list.filter(function (p) {
    if (!p || !p.id) return false;
    if (now >= Number(p.exp)) return false;
    if (p.st === 'up' && now - Number(p.at) > PARCEL_.UP_STALE) return false;
    if (p.st === 'got' && now - Number(p.got) > PARCEL_.GOT_KEEP) return false;
    return true;
  });
  return { list: list, day: String(v.day || ''), dayN: Number(v.dayN) || 0, dayBytes: Number(v.dayBytes) || 0 };
}

function parcelsSave_(aid, doc, by) {
  var n = bump_(aid);
  write_(docKey_(aid, 'parcels'), { seq: n, value: doc, at: Date.now(), by: by });
  bagSync_(aid, doc);
}

/* a file name another device can save as it is: no path, no characters Windows or Android refuse, at most NAME_MAX */
function parcelName_(name) {
  var s = String(name == null ? '' : name).replace(/[\u0000-\u001f\u007f<>:"\/\\|?*]/g, '_').replace(/^[\s.]+|[\s.]+$/g, '');
  if (s.length > PARCEL_.NAME_MAX) {
    var dot = s.lastIndexOf('.'), ext = dot > 0 && s.length - dot <= 12 ? s.slice(dot) : '';
    s = s.slice(0, PARCEL_.NAME_MAX - ext.length) + ext;
  }
  if (/^(con|prn|aux|nul|com\d|lpt\d)(\..*)?$/i.test(s)) s = '_' + s;
  return s || 'file';
}

function parcelMime_(mime) {
  var m = String(mime || '').trim().toLowerCase();
  return /^[a-z0-9.+-]{1,40}\/[a-z0-9.+-]{1,60}$/.test(m) ? m : 'application/octet-stream';
}

function parcelFind_(doc, id) {
  for (var i = 0; i < doc.list.length; i++) if (doc.list[i].id === String(id || '')) return doc.list[i];
  return null;
}

/* a file still in the bag: uploading, or ready and not got yet */
function bagged_(p) { return !!p.bag && (p.st === 'up' || p.st === 'ready'); }

/* inside the lock, after every change of the document: presence.bag = the files in the bag (absent = none) */
function bagSync_(aid, doc) {
  var n = doc.list.filter(bagged_).length, d = presence_(aid);
  if ((Number(d.bag) || 0) === n) return;
  if (n) d.bag = n; else delete d.bag;
  write_(docKey_(aid, 'presence'), d);
  bump_(aid);
}

/* what a device sees of one parcel */
function parcelView_(p) {
  return { id: p.id, from: p.from, fromName: p.fromName, fromKind: p.fromKind, to: p.to, toName: p.toName, name: p.name,
    size: p.size, mime: p.mime, at: p.at, exp: p.exp, st: p.st, bag: p.bag ? 1 : 0 };
}

function parcelUpSig_(id, n, exp, max) { return opsHmac_('parcel-up\n' + id + '\n' + n + '\n' + exp + (max ? '\nmax\n' + max : '')); }
function parcelGetSig_(id, exp) { return opsHmac_('parcel-get\n' + id + '\n' + exp); }

function parcelSetup_() {
  try { opsSecret_(); } catch (e) { throw new Error('not_found: ' + PARCEL_TEXT_.setup); }
}

/* step 1: the sender names the receiving device and the file; the bytes go to `up` (POST, exactly `size` bytes) */
function parcelSend_(me, to, name, size, mime) {
  parcelSetup_();
  rateLimit_('parcel', me.account, me.device);
  to = String(to || '');
  size = Math.floor(Number(size) || 0);
  if (size <= 0) throw new Error('invalid_argument: ' + PARCEL_TEXT_.empty);
  var bag = to === 'bag';   // into the pet's bag: the device she is summoned to next takes it
  var lim = limits_(me.account).parcelBytes;   // 50 MB, or 1 GB with 아이몬 플러스 (Plus.js)
  if (size > lim) throw new Error('invalid_argument: ' + (lim > PARCEL_.MAX_BYTES ? PARCEL_TEXT_.sizePlus : PARCEL_TEXT_.size));
  if (to === me.device) throw new Error('invalid_argument: ' + PARCEL_TEXT_.self);
  return locked_(function () {
    var now = Date.now(), acct = read_('a:' + me.account);
    if (!acct || (bag ? Object.keys(acct.devs).length < 2 : !acct.devs[to])) throw new Error('not_found: ' + PARCEL_TEXT_.device);
    var doc = parcelsOf_(me.account, now), day = koreaDay_(now);
    if (doc.day !== day) { doc.day = day; doc.dayN = 0; doc.dayBytes = 0; }
    if (doc.dayN >= PARCEL_.DAY_COUNT || doc.dayBytes + size > limits_(me.account, now).parcelDayBytes) throw new Error('busy: ' + PARCEL_TEXT_.day);
    // at most KEEP: a taken one goes first, then an upload for one device; a file in the bag or waiting is never dropped
    while (doc.list.length >= PARCEL_.KEEP) {
      var drop = -1, i;
      for (i = 0; i < doc.list.length && drop < 0; i++) if (doc.list[i].st === 'got') drop = i;
      for (i = 0; i < doc.list.length && drop < 0; i++) if (doc.list[i].st !== 'ready' && !doc.list[i].bag) drop = i;
      if (drop < 0) throw new Error('invalid_argument: ' + PARCEL_TEXT_.full);
      doc.list.splice(drop, 1);
    }
    var id;
    do { id = random_().slice(0, 16); } while (parcelFind_(doc, id));
    var from = acct.devs[me.device] || { kind: me.kind, name: me.name }, dest = bag ? null : acct.devs[to];
    var entry = { id: id, from: me.device, fromName: from.name || '', fromKind: from.kind || '', to: bag ? '' : to, toName: dest ? dest.name || '' : '',
      name: parcelName_(name), size: size, mime: parcelMime_(mime), at: now, exp: now + PARCEL_.TTL, st: 'up' };
    if (bag) entry.bag = 1;
    doc.list.push(entry);
    doc.dayN++;
    doc.dayBytes += size;
    parcelsSave_(me.account, doc, me.device);
    var exp = now + PARCEL_.UP_TTL;
    // a file over 50 MB carries the allowed size (`m`) in its ticket, signed with the rest: web/parcel.py takes that size
    // as the file's limit, and a ticket without `m` keeps the 50 MB one (an old ticket is checked as before)
    var big = size > PARCEL_.MAX_BYTES;
    return { id: id, up: PARCEL_.VM + '/parcel/up/' + id + '?n=' + size + '&e=' + exp + (big ? '&m=' + lim : '') + '&s=' + parcelUpSig_(id, size, exp, big ? lim : 0),
      exp: exp, max: lim };
  });
}

/* step 2: the bytes are on the VM. The receiver may take it now. carry (the sender holds the pet and wants her to carry
   it): she is handed to the receiving device with the parcel's id when it runs (online_, as summon), so its screen shows
   her arriving with the bag. Answers the presence document with `delivery`: moved (she goes), offline (the receiver is
   not running: the parcel waits for it, she stays) or kept (not carried). */
function parcelReady_(me, id, carry, stateJson, shownMs) {
  var st = state_(stateJson), delivery = 'kept';
  var out = presenceWrite_(me, function (d, now) {
    var doc = parcelsOf_(me.account, now), p = parcelFind_(doc, id);
    if (!p) throw new Error('not_found: ' + PARCEL_TEXT_.none);
    if (p.from !== me.device) throw new Error('invalid_argument: ' + PARCEL_TEXT_.notYours);
    if (p.st === 'up') { p.st = 'ready'; p.ready = now; parcelsSave_(me.account, doc, me.device); }
    if (p.bag) { delivery = 'bag'; return null; }   // she stays; a 소환 takes the file along
    if (p.st !== 'ready' || !carry || d.owner !== me.device || d.parked) return null;   // null: presence unchanged
    var acct = read_('a:' + me.account);
    if (!acct.devs[p.to]) return null;
    if (!online_(p.to, now)) { delivery = 'offline'; return null; }
    credit_(d, shownMs, now);
    if (!handTo_(d, now, acct, p.to, 'parcel')) return null;
    d.parcel = p.id;
    var bag = presence_(me.account).bag;   // the save above may have emptied the bag (expiry)
    if (bag) d.bag = bag; else delete d.bag;
    if (st.set) d.state = st.value;
    delivery = 'moved';
    return d;
  });
  out.delivery = delivery;
  return out;
}

function parcelCancel_(me, id) {
  return locked_(function () {
    var now = Date.now(), doc = parcelsOf_(me.account, now), p = parcelFind_(doc, id);
    if (!p) return { cancelled: false };
    if (p.from !== me.device) throw new Error('invalid_argument: ' + PARCEL_TEXT_.notYours);
    if (p.st !== 'up') return { cancelled: false };
    doc.list.splice(doc.list.indexOf(p), 1);
    doc.dayN = Math.max(0, doc.dayN - 1);
    doc.dayBytes = Math.max(0, doc.dayBytes - p.size);
    parcelsSave_(me.account, doc, me.device);
    return { cancelled: true };
  });
}

/* the files this device may fetch now: those sent to it and, while it holds the pet, those another device put in her bag.
   `bag`: how many files she carries. fresh (a client's first call after its start): its own bag uploads a crash left
   unfinished go (`dropped`: how many, the client says so). An expiry that emptied the bag is written here, so the bag comes off. */
function parcelInbox_(me, opt) {
  var fresh = !!(opt && opt.fresh), now = Date.now(), doc = parcelsOf_(me.account, now), d = presence_(me.account), dropped = 0;
  var dead = function (p) { return fresh && p.bag && p.st === 'up' && p.from === me.device; };
  if (doc.list.some(dead) || doc.list.filter(bagged_).length !== (Number(d.bag) || 0)) {
    locked_(function () {
      doc = parcelsOf_(me.account, now);
      dropped = doc.list.filter(dead).length;
      doc.list = doc.list.filter(function (p) { return !dead(p); });
      parcelsSave_(me.account, doc, me.device);
      d = presence_(me.account);
    });
  }
  return { now: now, dropped: dropped, bag: doc.list.filter(bagged_).length, list: doc.list.filter(function (p) {
    return p.st === 'ready' && (p.bag ? d.owner === me.device && p.from !== me.device : p.to === me.device);
  }).map(parcelView_) };
}

/* the owner empties the bag: files still uploading answer not_found at parcelReady, the VM's sweep deletes the bytes */
function parcelUnbag_(me) {
  return locked_(function () {
    var doc = parcelsOf_(me.account, Date.now()), n = doc.list.length;
    doc.list = doc.list.filter(function (p) { return !bagged_(p); });
    if (doc.list.length !== n) parcelsSave_(me.account, doc, me.device);
    else bagSync_(me.account, doc);
    return { dropped: n - doc.list.length };
  });
}

function parcelGet_(me, id) {
  parcelSetup_();
  var now = Date.now(), doc = parcelsOf_(me.account, now), p = parcelFind_(doc, id);
  if (!p || p.st === 'got') throw new Error('not_found: ' + PARCEL_TEXT_.none);
  if (p.bag ? p.from === me.device || presence_(me.account).owner !== me.device : p.to !== me.device)
    throw new Error('invalid_argument: ' + PARCEL_TEXT_.notForYou);
  if (p.st !== 'ready') throw new Error('invalid_argument: ' + PARCEL_TEXT_.notReady);
  var exp = Math.min(now + PARCEL_.GET_TTL, Number(p.exp));
  return { id: p.id, url: PARCEL_.VM + '/parcel/get/' + p.id + '?e=' + exp + '&s=' + parcelGetSig_(p.id, exp),
    name: p.name, size: p.size, mime: p.mime, from: p.fromName, exp: exp };
}

function parcelGot_(me, id) {
  return locked_(function () {
    var now = Date.now(), doc = parcelsOf_(me.account, now), p = parcelFind_(doc, id);
    if (!p) return { got: false };
    if (p.bag ? p.from === me.device : p.to !== me.device) throw new Error('invalid_argument: ' + PARCEL_TEXT_.notForYou);
    if (p.st === 'got') return { got: true };
    p.st = 'got';
    p.got = now;
    parcelsSave_(me.account, doc, me.device);
    return { got: true };
  });
}
