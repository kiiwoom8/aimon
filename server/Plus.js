/* 아이몬 플러스: the entitlement plumbing, with payments off (docs/SERVER.md "아이몬 플러스").
 *
 * One server-only document `plus` ({until: ms}); an account is Plus while `until` is in the future. Nothing is sold yet:
 * the admin grants time (a signed `plusGrant`, or the web page's admin call `adminPlus`), and a paid path exists only as
 * plusPaid_, which refuses while A.PAID_ON is false, as paidCredit_ does for coins. Plus never touches PvP or coins.
 *
 * LIMITS_ is the one table of what Plus changes; every limit of the server reads it through limits_(aid):
 *   parcelBytes  the largest file one parcel may carry (Parcel.js signs it into the upload ticket; web/parcel.py and the
 *                Caddy route accept more than 50 MB only for a ticket that says so)
 *   parcelDayBytes  the bytes of parcels one Korea day may send (1 GB, 2 GB with Plus; the VM's own store holds 2 GB in all)
 *   slots        바로가기 slots the web page's editor may fill (setSlots; `put` keeps what is stored)
 *   recMinutes   the screen recorder's length per recording in minutes, 0 = no limit. No recorder has a limit today, so
 *                Plus has nothing to double: the field is here for the day one is set (then Plus is twice the free value).
 * `plus` is a server document (SERVER_DOCS_): `put` refuses it, devices hear of it through `wait` like the wallet. */

var PLUS_ = {
  MAX_DAYS: 3650,          // one grant, in days
  GRANT_TTL: 300000,
  PACKS: { 'plus-30': { days: 30, krw: null } }   // prices set when payments open
};

var LIMITS_ = {
  free: { parcelBytes: 50 * 1024 * 1024, parcelDayBytes: 1024 * 1024 * 1024, slots: 30, recMinutes: 0 },
  plus: { parcelBytes: 1024 * 1024 * 1024, parcelDayBytes: 2 * 1024 * 1024 * 1024, slots: 60, recMinutes: 0 }
};

function plusUntil_(aid) {
  var v = docValue_(aid, 'plus'), u = v && typeof v === 'object' ? Number(v.until) : 0;
  return u > 0 && isFinite(u) ? u : 0;
}

function plusOn_(aid, now) { return plusUntil_(aid) > (now === undefined ? Date.now() : Number(now)); }

/* the limits that apply to this account now (a copy) */
function limits_(aid, now) {
  var src = plusOn_(aid, now) ? LIMITS_.plus : LIMITS_.free, out = {};
  Object.keys(src).forEach(function (k) { out[k] = src[k]; });
  return out;
}

/* what the web page and `status` show */
function plusView_(aid) {
  var now = Date.now(), until = plusUntil_(aid), on = until > now, lim = limits_(aid, now);
  return { on: on, until: on ? until : 0, paidOpen: A.PAID_ON, slots: lim.slots, parcelMB: Math.round(lim.parcelBytes / 1048576),
    free: { slots: LIMITS_.free.slots, parcelMB: Math.round(LIMITS_.free.parcelBytes / 1048576) },
    plus: { slots: LIMITS_.plus.slots, parcelMB: Math.round(LIMITS_.plus.parcelBytes / 1048576) } };
}

/* days > 0 adds time after what is left; 0 ends it now. Answers the new `until` (0 = not Plus). */
function plusSet_(aid, days, by) {
  days = Math.trunc(Number(days));
  if (!isFinite(days) || days < 0 || days > PLUS_.MAX_DAYS) throw new Error('invalid_argument: ' + T_('plus.days', { n: PLUS_.MAX_DAYS }));
  return locked_(function () {
    var now = Date.now(), until = days ? Math.max(now, plusUntil_(aid)) + days * 86400000 : 0;
    commit_(aid, null, [], { plus: { until: until } }, by || 'plus');
    return until;
  });
}

/* the owner's signed grant (support, tests, a gift): HMAC-SHA256 of the lines plus, address, days, note, ts under the
   sign-in secret, as `grant` does for coins; each signature once */
function plusGrant_(email, days, note, ts, sig) {
  email = String(email || '').trim().toLowerCase();
  var d = Math.trunc(Number(days)), raw = String(note || '');
  if (!/^[^@\s]+@[^@\s]+$/.test(email) || Math.abs(Date.now() - Number(ts)) > PLUS_.GRANT_TTL ||
      !sameHex_(String(sig || ''), hmacHex_(['plus', email, String(d), raw, String(ts)].join('\n'))))
    throw new Error('auth: the grant could not be verified');
  if (cache_().get('pg:' + sig)) throw new Error('invalid_argument: this grant was already used');
  cache_().put('pg:' + sig, '1', Math.ceil(PLUS_.GRANT_TTL / 1000) * 2);
  var aid = props_().getProperty(googleKey_(email));
  if (!aid || !read_('a:' + aid)) throw new Error('not_found: no Aimon account for that address');
  return { until: plusSet_(aid, d, 'grant') };
}

/* the admin's own call from the web page: the address of an account (empty = this one) and days (0 = end) */
function adminPlus_(aid, email, days) {
  if (!isAdmin_(aid)) throw new Error('auth: ' + T_('e.adminDo'));
  email = String(email || '').trim().toLowerCase();
  var target = aid;
  if (email) {
    target = props_().getProperty(googleKey_(email));
    if (!/^[^@\s]+@[^@\s]+$/.test(email) || !target || !read_('a:' + target)) throw new Error('not_found: no Aimon account for that address');
  }
  return { until: plusSet_(target, days, 'admin'), self: target === aid };
}

/* paid Plus: off with the paid coins (A.PAID_ON). r: a payment the provider confirmed {provider, order, account, pack, krw};
   books it once per (provider, order) like paidCredit_ */
function plusPaid_(r) {
  if (!A.PAID_ON) throw new Error('not_found: ' + T_('e.paidOff'));
  var pack = PLUS_.PACKS[r && r.pack];
  if (!pack || !pack.krw || Number(r.krw) !== pack.krw) throw new Error('invalid_argument: the paid amount is not the pack price');
  if (!read_('a:' + r.account)) throw new Error('not_found: that account is gone; refund the payment');
  var key = 'pay:' + hash_(String(r.provider) + '\n' + String(r.order));
  if (props_().getProperty(key)) return { repeat: true };
  var until = plusSet_(r.account, pack.days, 'paid');
  props_().setProperty(key, 'plus');
  return { until: until };
}
