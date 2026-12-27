/* 알람 (alarms and timers), docs/SERVER.md "알람".
 *
 * `alarms` {tz, items, reqs, off}: the account's alarms. Server-only (`put` refuses it): every change goes through alarmAdd /
 * alarmSet / alarmDel / alarmDone, each with a request id (a repeat is answered, never done twice). This file is the only
 * place that works out WHEN an alarm rings (repeat days, time zone, holidays, a skipped day, 다시 알림): a device gets `fires`,
 * absolute times in ms, and only rings them.
 * Item: {id, kind 'alarm'|'timer', label, on, t 'HH:MM', days (bit 0 Monday .. bit 6 Sunday, 0 = once), at (once / timer: ms),
 *   mins (timer), dev, rise, hol, snz, skips (the fires left out one by one, 오늘만 끄기; a document from before 2026-12-27 has one, `skip`), since (nothing at or before it rings), ack + act (the last
 *   fire answered and how), org (the fire a chain of 다시 알림 began with), snooze, autos, rev (document seq of the last edit),
 *   pf + pu (the repeating alarm's own pause, 기간 정해 끄기: nothing rings from pf until pu, then it rings again by itself),
 *   guard (잠결 끄기 방지, alarms only: always hard 2, no 다시 알림, a stop is followed by an awake check, edits that silence it ask the
 *   sums within 8 h of a ring), chk (1..3 while a check is pending; `snooze` is then when it rings again), actw + actby (when and
 *   on which device the last answer was pressed)}
 * off [{from, until, w, ps [{p, u}]}]: 오늘 끄기 (alarmOff), the account's one switch: no alarm (timers ring) rings from `from` until `until`, the
 *   next local 0:00 when it was set (or 0:00 of the day `to`), so it ends by itself with no write; 다시 켜기 sets `until` to that moment.
 *   A window stays an hour past its end (ALARMS_.LATE_MS, as long as a fire is listed late), so a ring it left out never comes back late.
 *   `ps` are its presses (at most ALARMS_.PRESSES): a guard alarm's fire x is left out only by a press with p + 8 h < x < u.
 * Every quiet change (skipNext, pauseTo, alarmOff) counts from when it was pressed (`w`, an offline phone sends it later): a ring between the
 *   press and its arrival is left out, or rings, as the phone that was pressed has it; what was pressed last wins.
 * `fires` always lists the rings after a quiet window too: a phone that is offline when a pause ends still rings. */

var ALARMS_ = {
  MAX: 30, LABEL: 60, TEXT: 200, FIRES: 16, REQ_KEEP: 30, LATE_MS: 3600000, AUTOS: 3,
  MIN_MINS: 1 / 12, MAX_MINS: 7 * 1440, FUTURE_MS: 2 * 366 * 86400000, TZ: 'Asia/Seoul',
  QUIET_DAYS: 92,
  LOCK_MS: 8 * 3600000, CHECKS: 3, CHECK_MS: 7 * 60000, ASK_MS: 125000, PRESSES: 8, SAME_MS: 10000,
  RANK: { auto: 1, missed: 1, snooze: 2, stop: 3, awake: 3 }
};

/* Public holidays of Korea, 우주항공청 공고 제2026-0078호 "2027년 월력요항" (2026-06-29). A day outside the table rings. */
var ALARM_HOLIDAYS_ = (function (o) {
  ('2026-12-25 2027-01-01 2027-02-06 2027-02-07 2027-02-08 2027-02-09 2027-03-01 2027-05-01 2027-05-03 2027-05-05 2027-05-13 ' +
   '2027-06-06 2027-07-17 2027-07-19 2027-08-15 2027-08-16 2027-09-14 2027-09-15 2027-09-16 2027-10-03 2027-10-04 2027-10-09 ' +
   '2027-10-11 2027-12-25 2027-12-27').split(' ').forEach(function (d) { o[d] = 1; });
  return o;
})({});

function alarmErr_(kind, key) { return new Error(kind + ': ' + T_('alarms.' + key, { n: ALARMS_.MAX, c: ALARMS_.LABEL })); }

/* ------------------------------------------------------------------ local time */

var ALARM_TZ_FMT_ = {};
function alarmFmt_(tz) {
  if (!ALARM_TZ_FMT_[tz]) ALARM_TZ_FMT_[tz] = new Intl.DateTimeFormat('en-US', { timeZone: tz, hourCycle: 'h23', year: 'numeric', month: 'numeric',
    day: 'numeric', hour: 'numeric', minute: 'numeric', second: 'numeric' });
  return ALARM_TZ_FMT_[tz];
}

/* a client's zone if it is a real place's, else '' (a browser that hides its zone says UTC: that must not move every alarm) */
function alarmTz_(tz) {
  tz = String(tz || '');
  if (tz.length > 40 || !/^[A-Z][A-Za-z_]+\/[A-Za-z0-9_+\-\/]+$/.test(tz) || /^Etc\//.test(tz)) return '';
  try { alarmFmt_(tz); return tz; } catch (e) { return ''; }
}

function alarmParts_(ms, tz) {
  var p = {};
  alarmFmt_(tz).formatToParts(ms).forEach(function (x) { p[x.type] = Number(x.value); });
  return { y: p.year, m: p.month, d: p.day, h: p.hour, i: p.minute, s: p.second };
}

/* local date and time -> ms (a day past the month's end rolls over) */
function alarmMs_(y, m, d, h, i, tz) {
  var want = Date.UTC(y, m - 1, d, h, i, 0), t = want, n;
  for (n = 0; n < 3; n++) {
    var p = alarmParts_(t, tz), diff = want - Date.UTC(p.y, p.m - 1, p.d, p.h, p.i, p.s);
    if (!diff) break;
    t += diff;
  }
  return t;
}

/* the date `n` days after the local date of `ms`: {y, m, d, dow (0 Monday), key 'YYYY-MM-DD'} */
function alarmDay_(ms, n, tz) { return alarmDayOf_(alarmParts_(ms, tz), n); }
function alarmDayOf_(p, n) {
  var u = new Date(Date.UTC(p.y, p.m - 1, p.d + n));
  return { y: u.getUTCFullYear(), m: u.getUTCMonth() + 1, d: u.getUTCDate(), dow: (u.getUTCDay() + 6) % 7, key: u.toISOString().slice(0, 10) };
}

function alarmTime_(t) { var m = /^([01]\d|2[0-3]):([0-5]\d)$/.exec(String(t)); return m ? { h: Number(m[1]), i: Number(m[2]) } : null; }
function alarmHM_(h, i) { return ('0' + h).slice(-2) + ':' + ('0' + i).slice(-2); }

/* the next time the clock shows `t`, after `now` */
function alarmNext_(t, now, tz) {
  var c = alarmTime_(t), n, day, ms;
  for (n = 0; n < 3; n++) { day = alarmDay_(now, n, tz); ms = alarmMs_(day.y, day.m, day.d, c.h, c.i, tz); if (ms > now) return ms; }
  return ms;
}

/* 0:00 of the day `to` ('YYYY-MM-DD', the first day it rings again): 0 when that day is here already (a press sent late), an error when it
   is no date or more than ALARMS_.QUIET_DAYS ahead */
function alarmUntil_(to, now, tz) {
  var m = /^(\d{4})-(\d\d)-(\d\d)$/.exec(String(to)), u = m && new Date(Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3])));
  if (!u || u.toISOString().slice(0, 10) !== m[0] || m[0] > alarmDay_(now, ALARMS_.QUIET_DAYS, tz).key) throw alarmErr_('invalid_argument', 'patch');
  return m[0] > alarmDay_(now, 0, tz).key ? alarmMs_(Number(m[1]), Number(m[2]), Number(m[3]), 0, 0, tz) : 0;
}

/* whether a quiet window leaves the fire at ms out: 오늘 끄기 (`off`) or the alarm's own pause; timers always ring */
function alarmOffAt_(it, ms, off) {
  if (it.kind !== 'alarm') return false;
  if (ms >= it.pf && ms < it.pu) return true;
  if (!off || (it.chk && ms === it.snooze)) return false;   // a pending awake check is never left out
  return off.some(function (w) {
    // 오늘 끄기 pressed within 8 h of a guard alarm's ring does not silence it
    return it.guard ? w.ps.some(function (q) { return ms > q.p + ALARMS_.LOCK_MS && ms < q.u; }) : ms >= w.from && ms < w.until;
  });
}

/* the times an item rings, ascending: the next ALARMS_.FIRES and the unanswered ones of the last hour */
function alarmFires_(it, now, tz, off) {
  if (!it.on) return [];
  var out = [], floor = Math.max(it.ack, now - ALARMS_.LATE_MS - 1), n, day, ms, c, p;
  if (it.snooze > floor) out.push(it.snooze);
  floor = Math.max(floor, it.since);
  if (it.kind === 'timer' || !it.days) { if (it.at > floor) out.push(it.at); }
  else {
    c = alarmTime_(it.t); p = alarmParts_(floor, tz);
    for (n = 0; n < 400 && out.length < ALARMS_.FIRES; n++) {
      day = alarmDayOf_(p, n);
      if (!(it.days >> day.dow & 1) || (it.hol && ALARM_HOLIDAYS_[day.key])) continue;
      ms = alarmMs_(day.y, day.m, day.d, c.h, c.i, tz);
      if (ms > floor && it.skips.indexOf(ms) < 0 && !alarmOffAt_(it, ms, off)) out.push(ms);   // here, not after: a long pause must not use up the list
    }
  }
  return out.sort(function (a, b) { return a - b; }).filter(function (x, k, l) { return (!k || x !== l[k - 1]) && !alarmOffAt_(it, x, off); });
}

/* The latest unanswered hard fire. Existing rings use this identity without a time limit;
   a device decides separately whether an old fire is too late to start. */
function alarmLive_(it, now, tz, off) {
  if (!it.on || !it.hard) return 0;
  var floor = Math.max(it.ack, it.since), live = 0, n, day, ms, c;
  if (it.snooze > floor && it.snooze <= now && !alarmOffAt_(it, it.snooze, off)) live = it.snooze;
  if (it.kind === 'timer' || !it.days) {
    if (it.at > floor && it.at <= now && !alarmOffAt_(it, it.at, off)) live = Math.max(live, it.at);
  } else {
    c = alarmTime_(it.t);
    for (n = 0; n < 400; n++) {
      day = alarmDay_(now, -n, tz);
      if (!(it.days >> day.dow & 1) || (it.hol && ALARM_HOLIDAYS_[day.key])) continue;
      ms = alarmMs_(day.y, day.m, day.d, c.h, c.i, tz);
      if (ms <= floor) break;
      if (ms <= now && it.skips.indexOf(ms) < 0 && !alarmOffAt_(it, ms, off)) { live = Math.max(live, ms); break; }
    }
  }
  return live;
}

/* the next regular times of an alarm, whatever is skipped or quiet (`it`'s own pause and `off` count only when `off` is given) */
function alarmBase_(it, now, tz, off) {
  return alarmFires_({ on: 1, kind: 'alarm', days: it.days, at: it.at, t: it.t, hol: it.hol, ack: now, since: now, snooze: 0, skips: [],
    guard: it.guard, pf: off ? it.pf : 0, pu: off ? it.pu : 0 }, now, tz, off);
}
function alarmRegular_(it, now, tz, off) { return alarmBase_(it, now, tz, off)[0] || 0; }

/* the ms the alarm's own pause ends, 0 when it is not paused */
function alarmPaused_(it, now) { return it.pf <= now && it.pu > now ? it.pu : 0; }

/* when a quiet change was pressed: `w` (sent late by an offline phone), never after now */
function alarmPressed_(w, now) { w = Math.floor(Number(w)); return w > 0 && w < now ? w : now; }

/* the fires left out one by one, ascending (at most ALARMS_.FIRES: alarmDo_); one that is behind `since` or an answer is out by itself */
function alarmSkips_(it, list) {
  it.skips = list.filter(function (x, k) { return x > it.since && x > it.ack && list.indexOf(x) === k; }).sort(function (a, b) { return a - b; });
}

/* whether 오늘만 끄기 may leave the fire at ms out: the next one not left out yet, or the next one that is not quiet anyway */
function alarmSkippable_(it, ms, pressed, tz, off) {
  return [alarmBase_(it, pressed, tz), alarmBase_(it, pressed, tz, off)].some(function (l) {
    return ms === l.filter(function (x) { return it.skips.indexOf(x) < 0; })[0];
  });
}

/* 기간 정해 끄기 from the press until `until`, 0 = 다시 켜기. The rings a pause left out stay out: its window is kept, or `since` holds them.
   A ring left out one by one (`skips`) stays out through a pause, and through its 되돌리기. */
function alarmPause_(it, until, pressed) {
  if (it.pu && it.pu <= pressed) { it.since = Math.max(it.since, it.pu); it.pf = it.pu = 0; }
  if (!until) { if (it.pu) it.pu = Math.max(pressed, it.pf); return; }
  if (!it.pu) it.pf = pressed;
  it.pu = until;
}

/* ------------------------------------------------------------------ the document */

function alarmsDoc_(aid) {
  var v = docValue_(aid, 'alarms') || {}, items = [];
  (Array.isArray(v.items) ? v.items : []).forEach(function (it) {
    if (!it || !/^a[0-9a-f]{8}$/.test(String(it.id)) || !alarmTime_(it.t)) return;
    ['on', 'days', 'at', 'mins', 'rise', 'hol', 'snz', 'since', 'ack', 'org', 'snooze', 'autos', 'rev', 'pf', 'pu', 'guard', 'chk', 'actw'].forEach(function (k) { it[k] = Number(it[k]) || 0; });
    it.hard = Number(it.hard) || 0; it.pre = it.pre === undefined ? 30 : Number(it.pre);
    it.skips = (Array.isArray(it.skips) ? it.skips : [it.skip]).map(Number).filter(function (x) { return x > 0; });
    delete it.skip;
    it.label = String(it.label || ''); it.act = String(it.act || ''); it.actby = String(it.actby || '');
    items.push(it);
  });
  var off = (Array.isArray(v.off) ? v.off : []).map(function (w) {
    var o = { from: Number(w && w.from) || 0, until: Number(w && w.until) || 0, w: Number(w && (w.w || w.from)) || 0 };
    o.ps = (w && Array.isArray(w.ps) ? w.ps : [{ p: o.from, u: o.until }]).map(function (q) { return { p: Number(q && q.p) || 0, u: Number(q && q.u) || 0 }; });
    return o;
  })
    .filter(function (w) { return w.until > w.from; });
  return { tz: alarmTz_(v.tz) || ALARMS_.TZ, items: items, reqs: Array.isArray(v.reqs) ? v.reqs.map(String) : [], off: off };
}

/* the settled list: a one-time alarm whose hour of being late is over is off, such a timer goes (nobody was there to ring it) */
function alarmSettle_(items, now) {
  var old = now - ALARMS_.LATE_MS;
  return items.filter(function (it) {
    if (!it.on || it.hard || (it.kind === 'alarm' && it.days) || it.at >= old || it.snooze >= old) return true;
    it.on = 0; it.snooze = 0;
    return it.kind !== 'timer';
  });
}

function alarmsView_(aid) {
  var d = read_(docKey_(aid, 'alarms')), doc = alarmsDoc_(aid), now = Date.now(), acct = read_('a:' + aid) || { devs: {} }, phone = 0, armed = 0;
  Object.keys(acct.devs).forEach(function (id) {
    if (acct.devs[id].kind !== 'android') return;
    phone = 1;
    var m = read_(docKey_(aid, 'm-' + devPath_(id)));
    armed = Math.max(armed, (m && m.value && Number(m.value.alarmSeq)) || 0);
  });
  var offUntil = alarmOffUntil_(doc.off, now);
  var items = alarmSettle_(doc.items, now).map(function (it) {
    var paused = alarmPaused_(it, now), skips = it.skips.filter(function (x) { return x > now; }), row = { id: it.id, kind: it.kind, label: it.label, on: it.on, t: it.t, days: it.days, at: it.at, mins: it.mins, dev: it.dev, rise: it.rise,
      hol: it.hol, snz: it.snz, hard: it.hard, pre: it.pre, skip: skips[0] || 0, skips: skips, since: it.since, ack: it.ack, snooze: it.snooze, autos: it.autos, rev: it.rev,
      guard: it.guard, chk: it.chk, act: it.act, actw: it.actw, actby: it.actby,
      tone: it.tone || null, fires: alarmFires_(it, now, doc.tz, doc.off), live: alarmLive_(it, now, doc.tz, doc.off), pause: paused };
    if (it.on && it.kind === 'alarm' && (paused || offUntil)) row.base = alarmBase_(it, now, doc.tz);   // its rings without the quiet windows: 다시 켜기 works offline
    return row;
  });
  return { now: now, seq: d ? Number(d.seq) || 0 : 0, tz: doc.tz, max: ALARMS_.MAX, phone: phone, armed: armed,
    off: offUntil, ps: doc.off.reduce(function (l, w) { return l.concat(w.ps.filter(function (q) { return q.u > now; })); }, []), items: items };   // ps: the presses, for a phone offline (guard)
}

/* The phones' alarm trails (AlarmTrace.java; docs/SERVER.md "알람"): the end of each phone's file as it last sent it, replaced whole,
   for tools/alarm_trace.py on the account's PC. It changes no list and wakes no `wait`. Steps and times only: a line that is not one
   (an alarm's name, say) is not kept. Under `at:`, out of the documents (`o:`), the reports (`r:`) and the backup. */
var TRAIL_MAX_ = 7200;   // characters; with its tabs escaped still under a property's 9,000 bytes
var TRAIL_LINE_ = /^\d{13}\t[0-9: -]{19}\tphone\t[a-z_]{1,12}\t[A-Za-z0-9_-]{1,24}\t\d{1,13}\t[A-Za-z0-9_=.: -]{1,96}$/;
function trailKey_(aid, device) { return 'at:' + aid + ':' + devPath_(device); }

function trailPut_(me, a) {
  if (me.kind !== 'android') throw new Error('invalid_argument: a phone sends its trail');
  if (!a || typeof a.text !== 'string' || a.text.length > 4 * TRAIL_MAX_) throw new Error('invalid_argument: text');
  rateLimit_('trail', me.account, me.device);
  var rows = a.text.split('\n').filter(function (r) { return TRAIL_LINE_.test(r); }), n = 0, i = rows.length;
  while (i > 0 && n + rows[i - 1].length + 1 <= TRAIL_MAX_) n += rows[--i].length + 1;   // the newest whole lines
  rows = rows.slice(i);
  write_(trailKey_(me.account, me.device), { at: Date.now(), text: rows.map(function (r) { return r + '\n'; }).join('') });
  return { kept: rows.length };
}

/* {at, text}: all the phones' lines, `phone:<device>` when there are several, and a `synced` line with each one's last sending.
   `since` (the `at` it has): the text only when something newer came */
function trailGet_(aid, a) {
  var acct = read_('a:' + aid) || { devs: {} }, at = 0;
  var got = Object.keys(acct.devs).filter(function (id) { return acct.devs[id].kind === 'android'; }).map(function (id) {
    var d = read_(trailKey_(aid, id));
    return d && { id: id, at: Number(d.at) || 0, text: String(d.text || '') };
  }).filter(Boolean);
  got.forEach(function (d) { at = Math.max(at, d.at); });
  if (a && Number(a.since) === at) return { at: at };
  return { at: at, text: got.map(function (d) {
    var src = got.length > 1 ? 'phone:' + d.id.replace(/^android:/, '').replace(/[^A-Za-z0-9_-]/g, '').slice(0, 6) : 'phone';
    return d.text.replace(/\tphone\t/g, '\t' + src + '\t') + d.at + '\t-\t' + src + '\tsynced\t-\t0\t-\n';
  }).join('') };
}

function alarmsSeq_(aid) { var d = read_(docKey_(aid, 'alarms')); return d ? Number(d.seq) || 0 : 0; }

function alarmInt_(v, lo, hi) {
  var n = typeof v === 'boolean' ? Number(v) : v === '' || v === null ? NaN : Math.floor(Number(v));
  if (!(n >= lo && n <= hi)) throw alarmErr_('invalid_argument', 'patch');
  return n;
}

function alarmLabel_(v) {
  var s = String(v === undefined || v === null ? '' : v).replace(/[\u0000-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/g, ' ').replace(/\s+/g, ' ').trim();
  if (Array.from(s).length > ALARMS_.LABEL) throw alarmErr_('invalid_argument', 'label');
  return s;
}

/* Account-private tone metadata: a pending upload is not a usable tone until its signed receipt is checked. */
function toneDoc_(aid) {
  var d = read_('tone:' + aid) || {};
  return { list: Array.isArray(d.list) ? d.list : [], pending: Array.isArray(d.pending) ? d.pending : [] };
}
function toneAccount_(aid) { return hash_('tone-account\n' + aid); }
function toneKey_(key) {
  if (typeof key !== 'string' || !/^[0-9a-f]{64}$/.test(key)) throw new Error('invalid_argument: invalid tone key');
  return key;
}
function toneList_(aid) { return toneDoc_(aid).list.slice().sort(function (a, b) { return b.at - a.at; }); }
function toneBegin_(aid, a) {
  parcelSetup_(); a = a || {};
  var k = toneKey_(a.k), n = parcelName_(String(a.n || '')), size = Number(a.size), now = Date.now();   // a name another device saves as it is: normalized, not refused
  if (!/\.(mp3|m4a|aac|wav|flac)$/i.test(n) ||
      !Number.isSafeInteger(size) || size < 1 || size > 40 * 1024 * 1024)
    throw new Error('invalid_argument: unsupported tone name or size');
  return locked_(function () {
    var d = toneDoc_(aid), existing = d.list.filter(function (x) { return x.k === k; })[0];
    if (existing && existing.gc) throw new Error('busy: tone cleanup in progress');
    if (existing) return { have: true };
    d.pending = d.pending.filter(function (x) { return x.exp > now && x.k !== k; });
    if (d.list.length + d.pending.length >= 30) throw new Error('busy: too many tones');
    var exp = now + 1800000, account = toneAccount_(aid);
    d.pending.push({ k: k, n: n, size: size, exp: exp });
    write_('tone:' + aid, d);
    var ticket = opsHmac_('tone-up\n' + account + '\n' + k + '\n' + size + '\n' + exp);
    return { url: PARCEL_.VM + '/parcel/tone-up/' + account + '/' + k + '?n=' + size + '&e=' + exp + '&s=' + ticket, exp: exp };
  });
}
function toneFinish_(aid, a) {
  a = a || {}; var k = toneKey_(a.k), r = String(a.r || ''), now = Date.now();
  return locked_(function () {
    var d = toneDoc_(aid), item = d.list.filter(function (x) { return x.k === k; })[0];
    if (item) return item;
    var p = d.pending.filter(function (x) { return x.k === k && x.exp > now; })[0];
    if (!p || !/^[0-9a-f]{64}$/.test(r) || r !== opsHmac_('tone-ok\n' + toneAccount_(aid) + '\n' + k + '\n' + p.size + '\n' + p.exp))
      throw new Error('invalid_argument: invalid tone receipt');
    item = { k: k, n: p.n, size: p.size, at: now, unusedAt: now };
    d.pending = d.pending.filter(function (x) { return x.k !== k; });
    d.list.push(item); write_('tone:' + aid, d); return item;
  });
}
function toneGet_(aid, a) {
  var k = toneKey_(a && a.k), item = toneDoc_(aid).list.filter(function (x) { return x.k === k; })[0];
  if (!item) throw new Error('not_found: no such tone');
  if (item.gc) throw new Error('busy: tone cleanup in progress');
  var account = toneAccount_(aid), exp = Date.now() + 3600000;
  var sig = opsHmac_('tone-get\n' + account + '\n' + k + '\n' + exp);
  return { url: PARCEL_.VM + '/parcel/tone/' + account + '/' + k + '?e=' + exp + '&s=' + sig, exp: exp, n: item.n, size: item.size };
}

/* The VM alone calls these. A gc-marked tone cannot be newly attached while the delete is in flight. */
function toneGcPlan_() {
  var now = Date.now(), out = [];
  props_().getKeys().filter(function (k) { return k.indexOf('tone:') === 0; }).forEach(function (name) {
    var aid = name.slice(5), d = toneDoc_(aid), used = {}, changed = false;
    alarmsDoc_(aid).items.forEach(function (x) { if (x.tone && x.tone.k) used[x.tone.k] = 1; });
    d.list.forEach(function (x) {
      if (used[x.k]) { if (x.unusedAt) { x.unusedAt = 0; changed = true; } return; }
      if (!x.unusedAt) { x.unusedAt = now; changed = true; return; }
      if (!x.gc && now - x.unusedAt < 30 * 86400000) return;
      if (!x.gc) changed = true;
      x.gc = 1;
      var account = toneAccount_(aid), exp = now + 3600000;
      var sig = opsHmac_('tone-del\n' + account + '\n' + x.k + '\n' + exp);
      out.push({ aid: aid, k: x.k, path: '/parcel/tone-del/' + account + '/' + x.k + '?e=' + exp + '&s=' + sig });
    });
    if (changed) write_(name, d);   // the daily run writes only what it changed
  });
  return out;
}
function toneGcApply_(aid, k) {
  return locked_(function () {
    var d = toneDoc_(aid), used = alarmsDoc_(aid).items.some(function (x) { return x.tone && x.tone.k === k; });
    if (used) return false;
    var before = d.list.length;
    d.list = d.list.filter(function (x) { return x.k !== k || !x.gc; });
    if (before !== d.list.length) write_('tone:' + aid, d);
    return before !== d.list.length;
  });
}

function alarmTone_(tone) {
  if (tone === null) return null;
  if (!tone || typeof tone !== 'object' || Array.isArray(tone) ||
      typeof tone.k !== 'string' || !/^[0-9a-f]{64}$/.test(tone.k) || typeof tone.n !== 'string' ||
      !Number.isSafeInteger(tone.s) || !Number.isSafeInteger(tone.e) ||
      tone.s < 0 || tone.e <= tone.s || tone.e - tone.s > 180000)
    throw alarmErr_('invalid_argument', 'patch');
  // the stored name is the normalized one (the same as alarmToneList shows), so the extension is checked on it
  var n = parcelName_(tone.n);
  if (!/\.(mp3|m4a|aac|wav|flac)$/i.test(n)) throw alarmErr_('invalid_argument', 'patch');
  return { k: tone.k, n: n, s: tone.s, e: tone.e };
}

/* lays the fields of `p` (a new alarm or a patch) over `it`; a change of when it rings starts it afresh, so no past time rings */
function alarmApply_(it, p, now, tz, aid, pressed) {
  pressed = pressed || now;
  var any = false, when = false, k, c;
  if (p.label !== undefined) { it.label = alarmLabel_(p.label); any = true; }
  if (p.tone !== undefined) {
    var t = alarmTone_(p.tone);
    if (t && !toneDoc_(aid).list.some(function (x) { return x.k === t.k && !x.gc; })) throw new Error('not_found: no such tone');
    it.tone = t; any = true;
  }
  if (p.dev !== undefined) {
    if (['auto', 'phone', 'pc', 'all'].indexOf(p.dev) < 0) throw alarmErr_('invalid_argument', 'patch');
    it.dev = p.dev; any = true;
  }
  if (p.hard !== undefined) { it.hard = alarmInt_(p.hard, 0, 2); any = true; }
  if (p.guard !== undefined) {
    k = alarmInt_(p.guard, 0, 1);
    if (k && it.kind === 'timer') throw alarmErr_('invalid_argument', 'patch');
    it.guard = k; any = true;
    if (k) it.hard = 2;   // so a build that does not know `guard` still asks its sums
  } else if (it.guard && it.hard < 2) it.guard = 0;
  if (!it.guard && it.chk) {   // the awake check goes with the option; the ring it followed was stopped already
    it.chk = it.snooze = 0;
    if (it.kind === 'alarm' && !it.days) it.on = 0;
  }
  if (p.pre !== undefined) {
    k = Number(p.pre);
    if ([0, 15, 30, 60, 120].indexOf(k) < 0) throw alarmErr_('invalid_argument', 'patch');
    it.pre = k; any = true;
  }
  if (p.rise !== undefined) { it.rise = alarmInt_(p.rise, 0, 1); any = true; }
  if (p.snz !== undefined) { it.snz = alarmInt_(p.snz, 5, 30); any = true; }
  if (it.kind === 'timer') {
    if (p.mins !== undefined) {
      k = Number(p.mins);
      if (!(k >= ALARMS_.MIN_MINS && k <= ALARMS_.MAX_MINS)) throw alarmErr_('invalid_argument', 'patch');
      it.mins = k; it.on = 1; when = true;
    }
    if (p.on !== undefined) { it.on = alarmInt_(p.on, 0, 1); when = true; }   // on = starts again with its length
    if (when && it.on) {
      it.at = now + Math.round(it.mins * 60000);
      c = alarmParts_(it.at, tz);
      it.t = alarmHM_(c.h, c.i);
    }
  } else {
    var moved = false, wasOn = it.on;
    if (p.t !== undefined) {
      if (!alarmTime_(p.t)) throw alarmErr_('invalid_argument', 'patch');
      it.t = String(p.t); moved = true;
    }
    if (p.days !== undefined) { it.days = alarmInt_(p.days, 0, 127); moved = true; }
    if (p.hol !== undefined) {
      k = alarmInt_(p.hol, 0, 1);
      if (it.hol && !k) it.since = now;   // a holiday's ring does not come late
      it.hol = k; any = true;
      if (k) alarmSkips_(it, it.skips.filter(function (x) { return !ALARM_HOLIDAYS_[alarmDay_(x, 0, tz).key]; }));   // a ring left out one by one stays out
    }
    if (p.on !== undefined) { it.on = alarmInt_(p.on, 0, 1); any = true; }
    if (p.at && !it.days) {
      k = Number(p.at);
      if (!(k > now && k < now + ALARMS_.FUTURE_MS)) throw alarmErr_('invalid_argument', 'past');
      it.at = Math.floor(k / 60000) * 60000;
      c = alarmParts_(it.at, tz);
      it.t = alarmHM_(c.h, c.i);
      moved = true;
    } else if (!it.days && (moved || (it.on && !wasOn && it.at <= pressed))) it.at = alarmNext_(it.t, moved ? now : pressed, tz);
    if (it.days) it.at = 0;
    when = moved || it.on !== wasOn;
  }
  if (when) { it.since = moved ? now : pressed; it.ack = it.snooze = it.org = it.autos = it.pf = it.pu = it.chk = it.actw = 0; it.skips = []; it.act = it.actby = ''; }
  if (p.skipNext !== undefined && it.kind === 'alarm') {
    k = alarmInt_(p.skipNext, 0, 1);
    if (it.days) {   // alarmDo_ checked skipAt; 되돌리기 (0) takes back that one, or all still ahead when it was pressed
      c = p.skipAt !== undefined ? Number(p.skipAt) : k ? alarmRegular_(it, pressed, tz) : 0;
      alarmSkips_(it, k ? it.skips.concat(c || []) : it.skips.filter(function (x) { return x <= pressed || (c && x !== c); }));
    } else if (k) { it.on = 0; it.snooze = it.chk = 0; }
    else if (it.at > pressed) it.on = 1;
    any = true;
  }
  if (p.pauseTo !== undefined) {   // alarmDo_ made it ms (0 = 다시 켜기)
    if (it.kind !== 'alarm' || !it.days || !it.on) throw alarmErr_('invalid_argument', 'patch');
    alarmPause_(it, p.pauseTo, pressed); any = true;
  }
  if (!any && !when) throw alarmErr_('invalid_argument', 'patch');
}

/* how a fire ended on a device. The higher act wins for one fire (a stop after another device's 다시 알림 stops that too); an
   older or weaker answer changes nothing. `w` = when it was pressed (an answer kept offline), so both sides work out one
   다시 알림 time; `mins` = the length picked at the ring (1-60, else the alarm's snz). Returns whether anything changed.
   A guard alarm takes no 다시 알림; its stop sets `snooze` 7 minutes on and `chk`, and `awake` (pressed from 2 minutes before that)
   ends it, up to ALARMS_.CHECKS rounds. */
function alarmDone_(doc, it, at, act, w, now, mins, by) {
  if (it.chk && Math.abs(at - it.snooze) <= ALARMS_.SAME_MS) at = it.snooze;   // the pending check, as a phone's clock has it
  if (!ALARMS_.RANK[act] || !(at > 0) || (at > now + 60000 && at !== it.snooze)) throw alarmErr_('invalid_argument', 'patch');
  if (it.hard && (act === 'auto' || act === 'missed')) return false;
  var pressed = alarmPressed_(w, now);
  if (it.guard && act === 'snooze') return false;
  if (act === 'awake' && !(it.chk > 0 && at === it.snooze && pressed >= at - ALARMS_.ASK_MS && pressed < at)) return false;
  if (it.chk && act === 'stop' && it.snooze > at) return false;   // a replayed stop of an earlier ring leaves the check pending
  var live = alarmLive_(it, now, doc.tz, doc.off);
  if (live && at < live) return false;
  var chain = !it.chk && act === 'stop' && at === it.org && it.snooze > 0;   // the stop of the fire the pending 다시 알림 comes from
  if (!chain && (at <= it.since || at < it.ack || (at === it.ack && ALARMS_.RANK[act] <= (ALARMS_.RANK[it.act] || 0)))) return false;
  // a ring that is not the check's own starts the rounds afresh
  var rounds = act === 'stop' && at === it.snooze ? it.chk : 0;
  if (at !== it.ack && at !== it.snooze && !chain) { it.org = at; it.autos = 0; }
  it.ack = Math.max(it.ack, at);
  it.act = act; it.actw = pressed; it.actby = String(by || '');
  it.snooze = it.chk = 0;
  if (it.guard && act === 'stop' && rounds < ALARMS_.CHECKS) {
    it.autos = 0; it.chk = rounds + 1; it.on = 1;
    it.snooze = Math.max(pressed, at) + ALARMS_.CHECK_MS;
    return true;
  }
  if (act === 'auto') it.autos++;
  if (act === 'snooze' || (act === 'auto' && it.autos <= ALARMS_.AUTOS)) {
    if (act === 'snooze') it.autos = 0;
    it.snooze = Math.max(Number(w) > 0 ? Math.min(Number(w), now) : now, at) +
      (act === 'snooze' && mins >= 1 && mins <= 60 ? Math.floor(mins) : it.snz) * 60000;
    it.on = 1;
    return true;
  }
  it.autos = 0;
  if (it.kind === 'timer') doc.items.splice(doc.items.indexOf(it), 1);
  else if (!it.days) it.on = 0;
  return true;
}

/* 오늘 끄기 (on 1): no alarm rings from now until `until`, the next 0:00 or 0:00 of a later day. 다시 켜기 (on 0) ends the window now; the
   rings it left out stay out (the window is kept an hour), a ring after it is untouched by a later 오늘 끄기 (a hard alarm rings on). */
function alarmOffUntil_(off, now) {
  var until = 0;
  off.forEach(function (w) { if (w.from <= now && w.until > now) until = Math.max(until, w.until); });
  return until;
}
/* `until` is 0:00 in the pressing device's zone; the zone is not stored, so 오늘 끄기 on a trip never moves the account's alarms.
   `pressed`: the last press wins, so 다시 켜기 or 오늘 끄기 that arrives after a later press changes nothing ('late'). `least`: an 오늘 끄기
   that names no day never shortens a longer window. Returns whether anything changed. */
function alarmOffSet_(doc, on, pressed, until, least) {
  var live = null;
  doc.off.forEach(function (w) { if (w.until > pressed && (!live || w.w > live.w)) live = w; });
  if (live && live.w > pressed) return 'late';
  if (!on) {
    if (!live) return false;
    live.until = Math.max(pressed, live.from); live.w = pressed;
    alarmOffCap_(live, live.until);
    return true;
  }
  if (live) {
    if (live.until === until || (least && live.until > until)) return false;
    if (until > live.until) {   // longer is a press of its own; the oldest but one goes (a ring it alone left out then rings)
      live.ps.push({ p: pressed, u: until });
      if (live.ps.length > ALARMS_.PRESSES) live.ps.splice(1, 1);
    } else alarmOffCap_(live, until);
    live.until = until; live.w = pressed;   // set again, for longer or shorter
    return true;
  }
  doc.off.push({ from: pressed, until: until, w: pressed, ps: [{ p: pressed, u: until }] });
  return true;
}
function alarmOffCap_(w, until) { w.ps.forEach(function (q) { q.u = Math.min(q.u, until); }); }

/* A window an hour over is dropped (no fire that old is listed late); `since` then holds what it left out, so a hard alarm's
   unanswered-fire search (alarmLive_, no time limit) never finds a ring the window kept silent. At most 8 windows. */
function alarmOffTidy_(doc, now) {
  var keep = [], held = doc.items.some(function (x) { return x.guard && alarmLive_(x, now, doc.tz, doc.off) > 0; });   // `since` would end that ring
  doc.off.forEach(function (w, k) {
    if (held || (w.until > now - ALARMS_.LATE_MS && k >= doc.off.length - 8)) { keep.push(w); return; }
    doc.items.forEach(function (x) { if (x.kind === 'alarm' && x.since < w.until) x.since = w.until; });
  });
  doc.off = keep;
}

/* 잠결 끄기 방지: whether a guard alarm is within 8 h of a ring (or ringing, or a check is pending) at `when` */
function alarmLocked_(it, when, tz, off) {
  if (!it.guard || !it.on) return false;
  if (it.snooze > it.ack || alarmLive_(it, when, tz, off)) return true;
  return alarmFires_(it, when, tz, off).some(function (x) { return x <= when + ALARMS_.LOCK_MS; });
}
function alarmAnyLocked_(aid) {
  var doc = alarmsDoc_(aid), now = Date.now();
  return doc.items.some(function (x) { return alarmLocked_(x, now, doc.tz, doc.off); });
}

/* a patch of a locked alarm without the fields that only repeat what is stored (an editor sends them all; `t` alone would start
   the alarm afresh), and whether what is left can silence or move a ring */
function alarmUnchanged_(it, patch) {
  var out = Object.assign({}, patch);
  ['t', 'days', 'dev', 'hard', 'hol', 'guard'].forEach(function (k) {
    if (out[k] !== undefined && String(out[k]) === String(it[k])) delete out[k];
  });
  if (out.at && (it.days || Math.floor(Number(out.at) / 60000) * 60000 === it.at)) delete out.at;
  return out;
}
function alarmSilences_(it, patch) {
  return ['t', 'days', 'at', 'dev', 'hard', 'hol'].some(function (k) { return patch[k] !== undefined; }) ||
    (patch.on !== undefined && !Number(patch.on)) || (patch.guard !== undefined && !Number(patch.guard)) ||
    Number(patch.skipNext) === 1 || (patch.pauseTo !== undefined && patch.pauseTo !== '');
}

/* one change, op 'add' | 'set' | 'del' | 'done' | 'off'; the answer is the view */
function alarmDo_(aid, by, op, a) {
  a = a && typeof a === 'object' ? a : {};
  var req = String(a.req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw alarmErr_('invalid_argument', 'req');
  rateLimit_('alarm', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = alarmsDoc_(aid), it = null, view;
    if (doc.reqs.indexOf(req) >= 0) { view = alarmsView_(aid); view.repeat = true; return view; }
    doc.items = alarmSettle_(doc.items, now);
    var patch = op === 'set' && a.patch && typeof a.patch === 'object' ? a.patch : {}, zone = alarmTz_(a.tz) || doc.tz, until,
      pressed = alarmPressed_(a.w, now), quiet = op === 'set' && !Object.keys(patch).some(function (k) { return ['on', 'skipNext', 'skipAt', 'pauseTo'].indexOf(k) < 0; });
    var stale = function () { view = alarmsView_(aid); view.stored = false; view.reason = 'stale'; return view; };
    // a skip, a pause or the switch is no edit of when it rings: on a trip it never moves the account's zone
    // nor does anything while a 잠결 끄기 방지 alarm is locked: its ring would move with the zone (a set of that alarm with the sums still may)
    var held = doc.items.some(function (x) { return alarmLocked_(x, pressed, doc.tz, doc.off); });
    if (!held && (op === 'add' || (op === 'set' && !quiet))) doc.tz = zone;
    if (op === 'off') {
      if ([0, 1].indexOf(a.on) < 0) throw alarmErr_('invalid_argument', 'patch');
      until = a.on ? alarmUntil_(a.to === undefined ? alarmDay_(pressed, 1, zone).key : a.to, pressed, zone) : 0;
      if (a.on && !until) return stale();
      until = alarmOffSet_(doc, a.on, pressed, until, a.to === undefined);
      if (until !== true) return until ? stale() : alarmsView_(aid);
    } else if (op === 'add') {
      if (doc.items.length >= ALARMS_.MAX) throw alarmErr_('busy', 'full');
      var p = a.alarm && typeof a.alarm === 'object' ? a.alarm : alarmParse_(a.text, now, doc.tz), timer = p.kind === 'timer', q = {}, id;
      if (timer ? p.mins === undefined : !p.t && !p.at) throw alarmErr_('invalid_argument', 'patch');
      do id = 'a' + random_().slice(0, 8); while (doc.items.some(function (x) { return x.id === id; }));
      it = { id: id, kind: timer ? 'timer' : 'alarm', label: '', on: 1, t: '00:00', days: 0, at: 0, mins: 0, dev: 'auto', rise: 1, hol: 0, snz: 5,
        hard: 0, pre: 30, guard: 0, chk: 0, actw: 0, actby: '', since: now, ack: 0, act: '', org: 0, snooze: 0, autos: 0, rev: 0, skips: [], pf: 0, pu: 0 };
      ['t', 'days', 'at', 'mins', 'label', 'dev', 'rise', 'hol', 'snz', 'hard', 'pre', 'tone', 'guard'].forEach(function (k) { if (p[k] !== undefined && p[k] !== null) q[k] = p[k]; });
      alarmApply_(it, q, now, doc.tz, aid);
      doc.items.push(it);
    } else {
      doc.items.forEach(function (x) { if (x.id === String(a.id || '')) it = x; });
      if (!it && op === 'done') return alarmsView_(aid);   // deleted meanwhile: there is nothing left to stop
      if (!it) throw alarmErr_('not_found', 'none');
      var refused = function (why) { view = alarmsView_(aid); view.stored = false; view.reason = why; return view; };
      // a stop asks the sums (mission 1), or a guard alarm's 30 s 비상 해제 (2); a guard alarm has no 다시 알림, and a phone that does not know
      // that rings on when it is told 'mission'
      if (op === 'done' && it.hard === 2 && a.act === 'stop' && a.mission !== 1 && !(it.guard && a.mission === 2)) return refused('mission');
      if (op === 'done' && it.guard && a.act === 'snooze') return refused('mission');
      if (op !== 'done' && a.mission !== 1 && alarmLocked_(it, pressed, doc.tz, doc.off)) {
        if (op === 'del') return refused('guard');
        patch = alarmUnchanged_(it, patch);
        if (alarmSilences_(it, patch)) return refused('guard');
        if (!Object.keys(patch).length) return alarmsView_(aid);
      }
      if (held && op === 'set' && !quiet && a.mission === 1 && alarmLocked_(it, pressed, doc.tz, doc.off)) doc.tz = zone;
      if (op === 'del') doc.items.splice(doc.items.indexOf(it), 1);
      else if (op === 'set') {
        if (quiet && pressed < now && it.since > pressed) return stale();   // edited after it was pressed
        if (patch.skipAt !== undefined) {   // the ring the user saw
          var seen = Number(patch.skipAt);
          if (!Number.isSafeInteger(seen) || seen <= pressed || it.kind !== 'alarm') return stale();
          if (patch.skipNext === 1) {
            if (it.days ? it.skips.indexOf(seen) >= 0 : !it.on && it.at === seen) return alarmsView_(aid);   // it is out already
            if (!it.on || (it.days ? !alarmSkippable_(it, seen, pressed, doc.tz, doc.off) : it.at !== seen)) return stale();
          }
        }
        if (patch.skipNext === 1 && it.skips.filter(function (x) { return x > pressed; }).length >= ALARMS_.FIRES) return stale();   // more is a pause
        if (patch.skipNext === 0 && it.kind === 'alarm' && !it.days && !it.on && it.at <= pressed) return stale();   // its time went by: 되돌리기 never sets another day
        if (patch.pauseTo !== undefined) {
          until = patch.pauseTo === '' ? 0 : alarmUntil_(patch.pauseTo, pressed, zone);
          if (patch.pauseTo !== '' && !until) return stale();
          patch = Object.assign({}, patch, { pauseTo: until });
        }
        alarmApply_(it, patch, now, quiet && !it.days ? zone : doc.tz, aid, pressed);   // a past one-time alarm switched on: the next time where the user is
        if (it.chk && a.mission === 1 && (patch.pauseTo || (patch.skipNext === 1 && it.days))) it.chk = it.snooze = 0;   // silenced with the sums: no check is left
      }
      else if (!alarmDone_(doc, it, Math.floor(Number(a.at)), String(a.act || ''), a.w, now, Number(a.mins), by)) return a.act === 'awake' ? refused('stale') : alarmsView_(aid);   // a 깼어요 that did not count: that phone rings the check after all
    }
    var n = bump_(aid);
    if (op === 'add' || op === 'set') it.rev = n;
    doc.reqs.push(req);
    while (doc.reqs.length > ALARMS_.REQ_KEEP) doc.reqs.shift();
    alarmOffTidy_(doc, now);
    write_(docKey_(aid, 'alarms'), { seq: n, value: { tz: doc.tz, items: doc.items, reqs: doc.reqs, off: doc.off }, at: now, by: by });
    var tones = toneDoc_(aid), referenced = {};
    doc.items.forEach(function (x) { if (x.tone && x.tone.k) referenced[x.tone.k] = 1; });
    tones.list.forEach(function (x) { if (referenced[x.k]) x.unusedAt = 0; else if (!x.unusedAt) x.unusedAt = now; });
    if (tones.list.length) write_('tone:' + aid, tones);
    view = alarmsView_(aid);
    if (op === 'add') view.id = it.id;
    return view;
  });
}

/* Shared stopwatch and world-clock state. Each patch changes only the supplied fields. */
function clockView_(aid) {
  var d = read_(docKey_(aid, 'clock')), v = d && d.value || {};
  return { seq: d ? Number(d.seq) || 0 : 0, now: Date.now(), cities: v.cities || [],
    sw: v.sw || { on: 0, start: 0, acc: 0, laps: [] }, swrev: Number(v.swrev) || 0 };
}

function clockSet_(aid, by, a) {
  a = a && typeof a === 'object' ? a : {};
  var req = String(a.req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw alarmErr_('invalid_argument', 'req');
  rateLimit_('alarm', aid, by);
  return locked_(function () {
    var d = read_(docKey_(aid, 'clock')), v = d && d.value || {}, out, sw, num;
    v.reqs = Array.isArray(v.reqs) ? v.reqs : [];
    if (v.reqs.indexOf(req) >= 0) { out = clockView_(aid); out.repeat = true; return out; }
    if (a.cities === undefined && a.sw === undefined) throw alarmErr_('invalid_argument', 'patch');
    if (a.sw !== undefined && (!Number.isSafeInteger(a.baseSwRev) || a.baseSwRev < 0 || a.baseSwRev !== (Number(v.swrev) || 0))) { out = clockView_(aid); out.stored = false; return out; }
    if (a.cities !== undefined) {
      if (!Array.isArray(a.cities) || a.cities.length > 20) throw alarmErr_('invalid_argument', 'patch');
      v.cities = a.cities.map(function (tz) {
        if (tz === 'UTC') return tz;
        tz = alarmTz_(tz); if (!tz) throw alarmErr_('invalid_argument', 'patch'); return tz;
      });
      if (v.cities.some(function (tz, i) { return v.cities.indexOf(tz) !== i; })) throw alarmErr_('invalid_argument', 'patch');
    }
    if (a.sw !== undefined) {
      sw = a.sw;
      if (!sw || typeof sw !== 'object' || !Array.isArray(sw.laps) || sw.laps.length > 99 || [0, 1].indexOf(sw.on) < 0)
        throw alarmErr_('invalid_argument', 'patch');
      function millis(x) { num = Number(x); if (!Number.isSafeInteger(num) || num < 0) throw alarmErr_('invalid_argument', 'patch'); return num; }
      v.sw = { on: sw.on, start: millis(sw.start), acc: millis(sw.acc), laps: sw.laps.map(millis) };
      v.swrev = (Number(v.swrev) || 0) + 1;
    }
    v.reqs.push(req); while (v.reqs.length > ALARMS_.REQ_KEEP) v.reqs.shift();
    write_(docKey_(aid, 'clock'), { seq: bump_(aid), value: v, at: Date.now(), by: by });
    out = clockView_(aid); out.stored = true; return out;
  });
}

/* what plain words mean, nothing written: {now, kind, t, days, at, mins, label, hol, next: the first ring} */
function alarmPreview_(aid, a) {
  a = a && typeof a === 'object' ? a : {};
  var now = Date.now(), tz = alarmTz_(a.tz) || alarmsDoc_(aid).tz, p = alarmParse_(a.text, now, tz);
  p.next = p.kind === 'timer' ? now + Math.round(p.mins * 60000) : p.days ? alarmRegular_(p, now, tz) : p.at;
  p.now = now;
  return p;
}

/* ------------------------------------------------------------------ plain words (Korean, English, Japanese) */

var ALARM_KO_N_ = { '한': 1, '두': 2, '세': 3, '네': 4, '다섯': 5, '여섯': 6, '일곱': 7, '여덟': 8, '아홉': 9, '열': 10, '열한': 11, '열두': 12 };
var ALARM_MONTHS_ = ['jan', 'feb', 'mar', 'apr', 'may', 'jun', 'jul', 'aug', 'sep', 'oct', 'nov', 'dec'];
var ALARM_EN_DAYS_ = ['mon', 'tue', 'wed', 'thu', 'fri', 'sat', 'sun'];
var ALARM_MARK_ = { '오전': 'am', '새벽': 'am', '아침': 'am', '午前': 'am', '朝': 'am', '오후': 'pm', '저녁': 'pm', '午後': 'pm', '夕方': 'pm',
  '밤': 'night', '夜': 'night', '낮': 'noon', '점심': 'noon', '昼': 'noon' };

/* "오십" -> 50 */
function alarmSino_(s) {
  var d = '일이삼사오육칠팔구', m = /^([일이삼사오육칠팔구]?)(십?)([일이삼사오육칠팔구]?)$/.exec(s);
  if (!m) return 0;
  return m[2] ? (m[1] ? d.indexOf(m[1]) + 1 : 1) * 10 + (m[3] ? d.indexOf(m[3]) + 1 : 0) : m[3] ? 0 : d.indexOf(m[1]) + 1;
}

/* the text being read: take(re) cuts the first match out and returns it */
function alarmWords_(text) {
  var w = { s: ' ' + String(text === undefined || text === null ? '' : text).normalize('NFKC').replace(/\s+/g, ' ').trim() + ' ' };
  w.take = function (re) {
    var m = re.exec(w.s);
    if (m) w.s = w.s.slice(0, m.index) + ' ' + w.s.slice(m.index + m[0].length);
    return m;
  };
  return w;
}

/* a clock time in the text: {h, i, mark: am | pm | night | noon | '' (not said), literal: no half of the day to guess} or null */
function alarmClock_(w) {
  var KO = '(?:(오전|오후|아침|새벽|저녁|밤|낮|점심)\\s*(?:에\\s*)?)?', JA = '(午前|午後|朝|夜|夕方|昼)?\\s*の?\\s*', KOEND = '(?:에는|에|쯤|까지)?', m, h;
  function at(hh, i, mark, literal) { hh = Number(hh); i = Number(i) || 0; return hh <= 24 && i < 60 ? { h: hh, i: i, mark: mark || '', literal: !!literal } : null; }
  if ((m = w.take(new RegExp(KO + '(?:(?<!\\d)([01]?\\d|2[0-4])|(?<![가-힣])(열한|열두|한|두|세|네|다섯|여섯|일곱|여덟|아홉|열))\\s*시\\s*([0-5]?\\d)\\s*분\\s*전(?:에)?(?![가-힣])'))) ||
      (m = w.take(new RegExp(JA + '(?<!\\d)([01]?\\d|2[0-4])()\\s*時\\s*([0-5]?\\d)\\s*分前に?')))) {   // "3시 15분 전": before the hour
    h = Number(m[2] || ALARM_KO_N_[m[3]]);
    return Number(m[4]) ? at((h + 23) % 24 || (h === 1 ? 12 : 0), 60 - Number(m[4]), h === 12 ? ({ am: 'pm', pm: 'am' })[ALARM_MARK_[m[1]]] || ALARM_MARK_[m[1]] : ALARM_MARK_[m[1]]) : at(h, 0, ALARM_MARK_[m[1]]);
  }
  if (w.take(/(정오|\bnoon\b|\bmidday\b|正午)(에|に)?/i)) return at(12, 0, '', true);
  if (w.take(/(자정|\bmidnight\b|真夜中)(에|に)?/i)) return at(0, 0, '', true);
  if ((m = w.take(new RegExp(KO + '(?<!\\d)([01]?\\d|2[0-4])\\s*시(?!간)\\s*(?:(반)|([0-5]?\\d)\\s*분)?' + KOEND)))) return at(m[2], m[3] ? 30 : m[4], ALARM_MARK_[m[1]]);
  if ((m = w.take(new RegExp(KO + '(?<![가-힣])(열한|열두|한|두|세|네|다섯|여섯|일곱|여덟|아홉|열)\\s*시(?!간)\\s*(?:(반)|([0-5]?\\d)\\s*분)?' + KOEND + '(?![가-힣])')))) return at(ALARM_KO_N_[m[2]], m[3] ? 30 : m[4], ALARM_MARK_[m[1]]);
  if ((m = w.take(new RegExp(JA + '(?<!\\d)([01]?\\d|2[0-4])\\s*時(?!間)\\s*(?:(半)|([0-5]?\\d)\\s*分)?に?')))) return at(m[2], m[3] ? 30 : m[4], ALARM_MARK_[m[1]]);
  if ((m = w.take(/(?:\bat\s+)?\b(half past|quarter past|quarter to)\s+(1[0-2]|[1-9])\b(?:\s*([ap])\.?m\b\.?)?/i))) {
    h = Number(m[2]) - (/to$/i.test(m[1]) ? 1 : 0);
    return at(h || 12, /to$/i.test(m[1]) ? 45 : /half/i.test(m[1]) ? 30 : 15, m[3] ? m[3].toLowerCase() + 'm' : '');
  }
  if ((m = w.take(/(?:\bat\s+|@\s*)?(?<![\d:.\/-])(1[0-2]|0?[1-9])(?::([0-5]\d))?\s*([ap])\.?m\b\.?/i))) return at(m[1], m[2], m[3].toLowerCase() + 'm');
  if ((m = w.take(new RegExp('(?:\\bat\\s+|@\\s*)?' + KO + JA + '(?<![\\d:/.-])([01]?\\d|2[0-4]):([0-5]\\d)(?::[0-5]\\d)?(?![\\d:])(?:に)?' + KOEND)))) return at(m[3], m[4], ALARM_MARK_[m[1] || m[2]], /^0/.test(m[3]));
  if ((m = w.take(/(?:\bat\s+|@\s*|\btonight\s+(?=\d+ $))(2[0-3]|1\d|\d)(?![\d:])\b(?!\s*(?:m|min|h|hr|s|sec|분|시간|초)\b)/i))) return at(m[1], 0, /tonight/i.test(m[0]) ? 'night' : '');
  return null;
}

/* a length of time in the text, in minutes, or 0 */
function alarmLength_(w) {
  var secs = 0, m, after = '\\s*(?:뒤에|뒤|후에|후|있다가|이따가|동안|後に|後)?';
  if (w.take(new RegExp('(?<![가-힣])반\\s*시간' + after)) || w.take(/\b(?:in\s+)?half an hour\b(?:\s+later)?/i)) secs += 1800;
  if ((m = w.take(new RegExp('(\\d+(?:\\.\\d+)?)\\s*(?:시간|時間)\\s*(반|半)?' + after)))) secs += Number(m[1]) * 3600 + (m[2] ? 1800 : 0);
  else if ((m = w.take(new RegExp('(?<![가-힣])(한|두|세|네|다섯|여섯|일곱|여덟|아홉|열)\\s*시간\\s*(반)?' + after)))) secs += ALARM_KO_N_[m[1]] * 3600 + (m[2] ? 1800 : 0);
  else if ((m = w.take(/\b(?:in\s+)?(\d+(?:\.\d+)?)\s*h(?:ours?|rs?)?(?=\d|\b)(?:\s+(?:later|from now))?/i))) secs += Number(m[1]) * 3600;
  else if (w.take(/\b(?:in\s+)?an hour\b(?:\s+(?:later|from now))?/i)) secs += 3600;
  if ((m = w.take(new RegExp('(?<![\\d.])(\\d+(?:\\.\\d+)?)\\s*(?:분|分)(?:짜리|間)?' + after)))) secs += Number(m[1]) * 60;
  else if ((m = w.take(/(?<![가-힣])([일이삼사오육칠팔구]?십[일이삼사오육칠팔구]?|[일이삼사오육칠팔구])\s*분\s*(?:뒤에|뒤|후에|후|있다가|동안|(?=타이머))/)) && alarmSino_(m[1])) secs += alarmSino_(m[1]) * 60;
  else if ((m = w.take(/(?:\b(?:in|and)\s+)?(?<![\d.])(\d+(?:\.\d+)?)\s*m(?:in(?:ute)?s?)?\b(?:\s+(?:later|from now))?/i))) secs += Number(m[1]) * 60;
  else if (w.take(/\b(?:in\s+)?a minute\b/i)) secs += 60;
  if ((m = w.take(new RegExp('(?<![\\d.])(\\d+)\\s*(?:초|秒)(?:間)?' + after)))) secs += Number(m[1]);
  else if ((m = w.take(/(?:\b(?:in|and)\s+)?(?<![\d.])(\d+)\s*s(?:ec(?:ond)?s?)?\b(?:\s+(?:later|from now))?/i))) secs += Number(m[1]);
  return secs / 60;
}

/* a date in the text: {y, m, d, year: the year was said} or null */
function alarmDate_(w, now, tz) {
  var here = alarmDay_(now, 0, tz), m;
  if (w.take(/\bday after tomorrow\b|내일\s*모레|모레|明後日|あさって/i)) return alarmDay_(now, 2, tz);
  if (w.take(/글피|しあさって/)) return alarmDay_(now, 3, tz);
  if (w.take(/\b(?:tomorrow|tmrw|tmr)\b|내일|明日|あした/i)) return alarmDay_(now, 1, tz);
  if ((m = w.take(/(\d+)\s*[일日]\s*(?:뒤에|뒤|후에|후|後に|後)|\bin (\d+) days?\b/i))) return alarmDay_(now, Math.min(700, Number(m[1] || m[2])), tz);
  if ((m = w.take(/(20\d\d)\s*[-.\/년年]\s*(1[0-2]|0?[1-9])\s*[-.\/월月]\s*(3[01]|[12]\d|0?[1-9])\s*[일日]?(?:에|に)?/))) return { y: Number(m[1]), m: Number(m[2]), d: Number(m[3]), year: true };
  if ((m = w.take(/(1[0-2]|0?[1-9])\s*[월月]\s*(3[01]|[12]\d|0?[1-9])\s*[일日](?:에|に)?/)) || (m = w.take(/(?<![\d\/])(1[0-2]|0?[1-9])\/(3[01]|[12]\d|0?[1-9])(?![\d\/])/)))
    return { y: here.y, m: Number(m[1]), d: Number(m[2]) };
  if ((m = w.take(/\b(jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*\.?\s+(3[01]|[12]\d|0?[1-9])(?:st|nd|rd|th)?\b/i))) return { y: here.y, m: ALARM_MONTHS_.indexOf(m[1].toLowerCase()) + 1, d: Number(m[2]) };
  if ((m = w.take(/\b(3[01]|[12]\d|0?[1-9])(?:st|nd|rd|th)?\s+(?:of\s+)?(jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*\b/i))) return { y: here.y, m: ALARM_MONTHS_.indexOf(m[2].toLowerCase()) + 1, d: Number(m[1]) };
  return null;
}

/* weekdays in the text: {rep: day bits of a repeat, 0 = none, single: one weekday (0 Monday), -1 = none, week: 1 = next week's} */
function alarmDays_(w) {
  var KD = '월화수목금토일', JD = '月火水木金土日', bits = 0, n = 0, single = -1, every = false, week = 0, m, i;
  function day(x) { if (!(bits >> x & 1)) n++; bits |= 1 << x; single = x; }
  function all(str, names) { str.split('').forEach(function (c) { if (names.indexOf(c) >= 0) day(names.indexOf(c)); }); }
  function rising(str) { var l = str.replace(/[^가-힣]/g, ''); return l !== '금일' && l.split('').every(function (c, k) { return !k || KD.indexOf(c) > KD.indexOf(l[k - 1]); }); }
  function range(a, b) { for (i = a; ; i = (i + 1) % 7) { day(i); if (i === b) break; } every = true; }
  if (w.take(/매일|날마다|\bevery ?day\b|\beach day\b|\bdaily\b|毎日/i)) return { rep: 127 };
  if (w.take(/(?:매주\s*)?(?:평일|주중)(?:마다|에는|에|엔)?|\b(?:every\s+|on\s+)?(?:weekdays?|workdays?)\b|平日/i)) return { rep: 31 };
  if (w.take(/(?:매주\s*)?주말(?:마다|에는|에|엔)?|\b(?:every\s+|on\s+)?weekends?\b|週末/i)) return { rep: 96 };
  if (w.take(/다음\s*주|来週|\bnext week\b/i)) week = 1; else w.take(/이번\s*주|今週|\bthis week\b/i);
  if (w.take(/매주|毎週/)) every = true;
  if ((m = w.take(/(?<=[\s,])([월화수목금토일])(?:요일)?\s*(?:[~-]|부터)\s*([월화수목금토일])(?:요일)?(?:까지)?(?:마다|에는|에)?(?=[\s,])/))) range(KD.indexOf(m[1]), KD.indexOf(m[2]));
  else if ((m = w.take(/\b(mon|tue|wed|thu|fri|sat|sun)[a-z]*\s*(?:-|~|to|through)\s*(mon|tue|wed|thu|fri|sat|sun)[a-z]*\b/i))) range(ALARM_EN_DAYS_.indexOf(m[1].toLowerCase()), ALARM_EN_DAYS_.indexOf(m[2].toLowerCase()));
  else if ((m = w.take(/([月火水木金土日])(?:曜日?)?\s*(?:[~-]|から)\s*([月火水木金土日])(?:曜日?)?(?:まで)?(?=\s)/))) range(JD.indexOf(m[1]), JD.indexOf(m[2]));
  else {
    while ((m = w.take(/(?<=[\s,])([월화수목금토일](?:[\s,·\/]*[월화수목금토일])*)\s*요일(마다|에는|에|엔|은|날)?(?![가-힣])/))) { all(m[1], KD); if (m[2] === '마다') every = true; }
    if (!n && (m = /\s([월화수목금토일](?:[,·\/ ]*[월화수목금토일])+)(?:마다|에는|에)?(?=\s)/.exec(w.s)) && rising(m[1])) {   // 월수금, not 토목 ("civil works") or 금일 ("today")
      w.s = w.s.slice(0, m.index) + ' ' + w.s.slice(m.index + m[0].length);
      all(m[1], KD);
      every = true;
    }
    if (!n && every && (m = w.take(/(?<=\s)([월화수목금토일])(?=\s)/))) all(m[1], KD);
    while ((m = w.take(/([月火水木金土日](?:[・,、\s]*[月火水木金土日])*)曜日?に?/))) all(m[1], JD);
    if (!n && (m = w.take(every ? /(?<=\s)([月火水木金土日]+)(?=\s|の)/ : /(?<=\s)([月火水木金土日](?:[・,、]*[月火水木金土日])+)(?=\s|の)/))) all(m[1], JD);
    while ((m = w.take(/\b(?:(every|each)\s+)?(?:on\s+|this\s+|next\s+|and\s+)?(mon(?:day)?|tue(?:s(?:day)?)?|wed(?:nesday)?|thu(?:r(?:s(?:day)?)?)?|fri(?:day)?|sat(?:urday)?|sun(?:day)?)(s)?\b[,&]?/i))) {
      day(ALARM_EN_DAYS_.indexOf(m[2].slice(0, 3).toLowerCase()));
      if (m[1] || (m[3] && /day$/i.test(m[2]))) every = true;
    }
  }
  return { rep: n > 1 || (n && every) ? bits : 0, single: n ? single : -1, week: week };
}

/* text -> {kind, t, days, at, mins, label, hol}; throws when it holds no time */
function alarmParse_(text, now, tz) {
  var w = alarmWords_(text), out = { kind: 'alarm', days: 0, at: 0, label: '', hol: 0 }, m, i;
  if (w.s.length < 3 || w.s.length > ALARMS_.TEXT + 2) throw alarmErr_('invalid_argument', 'text');
  if (w.take(/(국경일|공휴일|휴일)\s*(은|는|엔|에는|에|을)?\s*(빼고|제외하고|제외|말고|쉬고|쉼)/) ||
      w.take(/\b(?:except|excluding|without|skip|skipping|but not|not on)\s+(?:on\s+)?(?:public\s+)?holidays?\b/i) ||
      w.take(/(祝日|休日)(は|を|以外)?\s*(除く|除いて|なし|抜き|以外|休み)/)) out.hol = 1;

  // what an alarm cannot do (every few hours, monthly, "10 minutes ago") is refused, never taken for something else
  if (/(시간|분|초)\s*(?:마다|간격)|매월|매달|매년|\bevery\s+\d+\s*(?:h|m|s)|\bevery (?:hour|minute|month|year)|毎月|毎年|(時間|分)(ごと|おき)/i.test(w.s)) throw alarmErr_('invalid_argument', 'text');

  var clock = alarmClock_(w);
  if (!clock) {   // no clock: a length of time is a timer
    out.mins = alarmLength_(w);
    if (out.mins && /(?:^|\s)(?:전에?|前に?|ago|before)(?=\s)/i.test(w.s)) throw alarmErr_('invalid_argument', 'text');
    if (out.mins) {
      if (out.mins < ALARMS_.MIN_MINS || out.mins > ALARMS_.MAX_MINS) throw alarmErr_('invalid_argument', 'text');
      out.kind = 'timer'; out.hol = 0; out.label = alarmRest_(w.s);
      return out;
    }
    delete out.mins;
    m = /^ (2[0-3]|1\d|\d) $/.exec(w.s);   // "7"
    if (!m) throw alarmErr_('invalid_argument', 'text');
    w.s = ' ';
    clock = { h: Number(m[1]), i: 0, mark: '', literal: false };
  }

  var tonight = !!w.take(/\btonight\b|오늘\s*밤|今夜/i), today = tonight || !!w.take(/\btoday\b|오늘|今日/i);
  /* the half of the day said away from the clock ("7시 저녁 약"): 오전 / 오후 go, the other words stay in the label */
  if (!clock.mark && !clock.literal && clock.h >= 1 && clock.h <= 12) {
    if (tonight) clock.mark = 'night';
    else if ((m = w.take(/(오전|오후|午前|午後)/))) clock.mark = ALARM_MARK_[m[1]];
    else if (w.take(/\bin the morning\b/i)) clock.mark = 'am';
    else if (w.take(/\bin the (?:afternoon|evening)\b|\bat night\b/i)) clock.mark = 'pm';
    else if ((m = /(아침|새벽|저녁|밤|朝|夜|夕方)(?=\s|약|밥|식사|운동)|\b(morning|evening|dinner)\b/i.exec(w.s))) clock.mark = m[1] ? ALARM_MARK_[m[1]] : /morning/i.test(m[2]) ? 'am' : 'pm';
  }

  var date = today ? null : alarmDate_(w, now, tz), days = alarmDays_(w);
  w.take(/\bevery\b|\s마다(?=\s)/i);

  var h = clock.h, mk = clock.mark, both = false, plus = 0;   // plus: 밤 12시 is the next day's 0:00
  if (h === 24) { h = 0; plus = 1; }
  else if (mk === 'am') h = h % 12 + (h > 12 ? 12 : 0);
  else if (mk === 'pm') h = h < 12 ? h + 12 : h;
  else if (mk === 'noon') h = h >= 1 && h <= 6 ? h + 12 : h;
  else if (mk === 'night') { if (h === 12 || h === 0) { h = 0; plus = 1; } else if (h >= 5 && h < 12) h += 12; }
  else both = !clock.literal && h >= 1 && h <= 12;
  var guess = both ? (h >= 5 && h <= 12 ? h : h + 12) : h;   // 5-11 is the morning, 12 and 1-4 the afternoon

  if (days.rep) { out.days = days.rep; out.t = alarmHM_(guess, clock.i); }
  else {
    var here = alarmDay_(now, 0, tz), at = 0, on = function (d, hh, n) { return alarmMs_(d.y, d.m, d.d + n, hh, clock.i, tz); };
    if (date) {
      var real = new Date(Date.UTC(date.y, date.m - 1, date.d));
      at = on(date, guess, plus);
      if (!date.key && !date.year && at <= now) { date.y++; real = new Date(Date.UTC(date.y, date.m - 1, date.d)); at = on(date, guess, plus); }
      if (real.getUTCDate() !== date.d) throw alarmErr_('invalid_argument', 'text');   // 2월 30일
      if (at <= now) throw alarmErr_('invalid_argument', 'past');
      if (at > now + ALARMS_.FUTURE_MS) throw alarmErr_('invalid_argument', 'text');
    } else if (days.single >= 0) {
      i = days.week ? 7 - here.dow + days.single : (days.single - here.dow + 7) % 7;
      at = on(here, guess, i + plus);
      if (at <= now) at = on(here, guess, i + plus + 7);
    } else {   // today, or the next time the clock shows it; with the half not said, whichever comes first
      for (i = 0; i < 3 && !at; i++) (both ? [h % 12, h % 12 + 12] : [h]).forEach(function (x) { var t = on(here, x, i); if (!at && t > now) at = t; });
    }
    out.at = at;
    m = alarmParts_(at, tz);
    out.t = alarmHM_(m.h, m.i);
    out.hol = 0;
  }
  out.label = alarmRest_(w.s);
  return out;
}

/* the words left over, without the ones that only ask for an alarm */
function alarmRest_(s) {
  var edge = /^(?:[\s,.:;·~!\-]+|(?:at|on|for|in|to|and|set|please|an?|the)\s+(?=\S)|(?:에는|에|쯤|に|の|で)\s)|(?:[\s,.:;·~\-]+|(?:^|\s)(?:at|on|for|in|and|set|에|に|の|で))$/i, was;
  s = s.replace(/\b(?:remind me to|remind me|wake me up|wake me|alarm|timer)\b/ig, ' ')
    .replace(/(?:알람|타이머)\s*(?:을|를|좀)?\s*(?:맞춰\s*줘|설정\s*해\s*줘|켜\s*줘|해\s*줘)?|깨워\s*줘|알려\s*줘|アラーム|タイマー|起こして/g, ' ').replace(/\s+/g, ' ').trim();
  do { was = s; s = s.replace(edge, '').trim(); } while (s !== was);
  return Array.from(s).slice(0, ALARMS_.LABEL).join('');
}
