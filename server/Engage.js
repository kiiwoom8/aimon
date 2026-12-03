/* Engagement on the server (docs/SERVER.md "Achievements and the first-run tour"): achievements and the done-state of
 * the first-run tour. Shares Apps Script's one global scope with Code.js and Pvp.js
 * (rateLimit_, koreaDay_, commit_, entry_); the Node tests load every server file in one context.
 *
 * Nothing here trusts a client: the server decides the coins of an achievement; no call carries an amount. An id stored
 * for an achievement that no longer exists (the four 집중 ones, removed 2026-12-04) is skipped wherever the list is read.
 *
 * Documents (written by this server only, SERVER_DOCS_):
 *   achv  {list: {id: earnedAtMs}, pending: [id]}   pending = earned but not yet shown on a device (achvSeen)
 *   tour  {web: ms, hint: ms}                        the first-run tour and the first-summon hint card, once per account
 */

var ENGAGE_ = {
  TOUR: { web: 1, hint: 1 },
  ACHV_SYNC_MS: 60000            // the read-time check of achievements runs at most this often per account (cache)
};

/* Every user-facing string of this file (ko, en, ja in I18n.js, ids 'eng.<key>'). */
var ENGAGE_TEXT_ = (function (o) {   // reads I18n.js's table in the request's language
  ['tourWhich', 'achvTitle'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('eng.' + k); } }); });
  return o;
})({});   // the table is in I18n.js

/* ---------------------------------------------------------------- the first-run tour */

function tourOf_(aid) {
  var v = docValue_(aid, 'tour') || {};
  return { web: Number(v.web) || 0, hint: Number(v.hint) || 0 };
}

/* which = 'web' (the page's tab tour) or 'hint' (the card beside her on a device's first summon): once per account */
function tourDone_(aid, by, which) {
  which = String(which || '');
  if (!ENGAGE_.TOUR[which]) throw new Error('invalid_argument: ' + ENGAGE_TEXT_.tourWhich);
  rateLimit_('tour', aid, by);
  return locked_(function () {
    var t = tourOf_(aid);
    if (!t[which]) { t[which] = Date.now(); commit_(aid, null, [], { tour: t }, by); }
    return t;
  });
}

/* ---------------------------------------------------------------- achievements */

/* Computed from data the server already keeps; `test` gets the context from achvContext_. coins go through the ledger. */
var ACHV_ = [
  { id: 'hatch', icon: 'egg', name: '첫 부화', desc: '알이 깨어났어요', coins: 5,
    test: function (c) { return c.pets.some(function (p) { return Number(p.start) === 0 && p.stage >= 1; }); } },
  { id: 'evolve', icon: 'upgrade', name: '첫 진화', desc: '아기가 파트너로 자랐어요', coins: 10,
    test: function (c) { return c.pets.some(function (p) { return Number(p.start) <= 1 && p.stage >= 2; }); } },
  { id: 'level5', icon: 'trending_up', name: 'Lv. 5', desc: '레벨 5에 이르렀어요', coins: 5, test: function (c) { return c.level >= 5; } },
  { id: 'level10', icon: 'military_tech', name: 'Lv. 10', desc: '레벨 10에 이르렀어요', coins: 10, test: function (c) { return c.level >= 10; } },
  { id: 'battle1', icon: 'swords', name: '첫 배틀', desc: '처음 배틀을 했어요', coins: 5, test: function (c) { return c.pvp.n >= 1; } },
  { id: 'win1', icon: 'emoji_events', name: '첫 승리', desc: '처음 배틀에서 이겼어요', coins: 5, test: function (c) { return c.pvp.wins >= 1; } },
  { id: 'battle10', icon: 'swords', name: '배틀 10번', desc: '배틀을 10번 했어요', coins: 10, test: function (c) { return c.pvp.n >= 10; } },
  { id: 'battle50', icon: 'shield', name: '배틀 50번', desc: '배틀을 50번 했어요', coins: 20, test: function (c) { return c.pvp.n >= 50; } },
  { id: 'meal1', icon: 'restaurant', name: '첫 식사', desc: '처음 밥을 먹였어요', coins: 5, test: function (c) { return c.meals >= 1; } },
  { id: 'meal30', icon: 'lunch_dining', name: '식사 30번', desc: '밥을 30번 먹였어요', coins: 15, test: function (c) { return c.meals >= 30; } },
  { id: 'back', icon: 'healing', name: '기운을 되찾았어요', desc: '힘을 다 써서 아기가 된 뒤 원래 모습으로 돌아왔어요', coins: 10, test: function (c) { return c.back; } },
  { id: 'module', icon: 'extension', name: '첫 모듈', desc: '일정 알림이나 날씨 기분을 켰어요', coins: 5, test: function (c) { return !!(c.mods.calendar || c.mods.weather); } },
  { id: 'shop1', icon: 'storefront', name: '첫 구매', desc: '상점에서 처음 물건을 샀어요', coins: 5, test: function (c) { return c.wallet.bought >= 1; } },
  { id: 'devices2', icon: 'devices', name: '두 기기', desc: 'PC와 폰을 한 계정으로 이었어요', coins: 5, test: function (c) { return c.pcs >= 1 && c.phones >= 1; } }
];

function achvContext_(aid, now) {
  var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0, acct = read_('a:' + aid) || { devs: {} };
  var pets = [], meals = 0, back = false, bestLevel = 1;
  doc.list.forEach(function (p) {
    var own = petExp_(p, presExp);
    pets.push({ start: p.start, stage: petStage_(p, own) });
    meals += Math.max(0, Math.floor(Number(p.meals) || 0));
    if (Number(p.back) > 0 || (p.deg && degenRecovered_(p.deg, now))) back = true;
  });
  var pcs = 0, phones = 0;
  Object.keys(acct.devs || {}).forEach(function (id) { if (acct.devs[id].kind === 'pc') pcs++; else if (acct.devs[id].kind === 'android') phones++; });
  return { pets: pets, level: level_(presExp).level, meals: meals, back: back, pvp: pvpDoc_(aid), wallet: walletOf_(aid),
    mods: modules_(aid), pcs: pcs, phones: phones };
}

function achvDoc_(aid) {
  var v = docValue_(aid, 'achv') || {}, out = { list: {}, pending: [] };
  if (v.list && typeof v.list === 'object') Object.keys(v.list).forEach(function (k) { if (Number(v.list[k]) > 0) out.list[k] = Number(v.list[k]); });
  if (Array.isArray(v.pending)) out.pending = v.pending.filter(function (id) { return !!out.list[id] && ACHV_.some(function (a) { return a.id === id; }); }).slice(0, 40);
  return out;
}

/* Earns every achievement whose test now holds and that is not earned yet; writes them with the coins in one commit.
   Called after a battle, a meal and a module change (force), and from status / renew at most once a
   minute per account (the cache). Never called under the script lock. Returns the ids earned just now. */
function achvSync_(aid, force) {
  try {
    if (!force && cache_().get('ac:' + aid)) return [];
    cache_().put('ac:' + aid, '1', Math.ceil(ENGAGE_.ACHV_SYNC_MS / 1000));
    return locked_(function () {
      var now = Date.now(), doc = achvDoc_(aid), ctx = achvContext_(aid, now), fresh = [];
      ACHV_.forEach(function (a) { if (!doc.list[a.id] && a.test(ctx)) fresh.push(a); });
      if (!fresh.length) return [];
      var w = walletOf_(aid), entries = [];
      fresh.forEach(function (a) {
        doc.list[a.id] = now;
        doc.pending.push(a.id);
        w.earned += a.coins;
        entries.push(entry_(w, 'achv', a.coins, { note: a.id }));
      });
      ledgerGuard_(aid);
      commit_(aid, w, entries, { achv: doc }, 'server');
      return fresh.map(function (a) { return a.id; });
    });
  } catch (e) {
    return [];   // an achievement never blocks the call it rides on (a busy server is tried again at the next check)
  }
}

/* the list the page shows: every achievement with its time (0 = not yet), and the ones not shown on a device yet */
function achvView_(aid) {
  var doc = achvDoc_(aid);
  return { list: ACHV_.map(function (a) {
    return { id: a.id, icon: a.icon, name: T_('achv.' + a.id + '.name'), desc: T_('achv.' + a.id + '.desc'), coins: a.coins, at: doc.list[a.id] || 0 };
  }), pending: doc.pending.slice(), title: ENGAGE_TEXT_.achvTitle };
}

/* what a device shows as a note card: up to 3 earned achievements no device has shown yet, with their texts (the device
   then calls achvSeen with the ids; the first device to ask shows them) */
function achvPending_(aid) {
  var doc = achvDoc_(aid), items = [];
  doc.pending.forEach(function (id) {
    ACHV_.forEach(function (a) { if (a.id === id && items.length < 3) items.push({ id: a.id, name: T_('achv.' + a.id + '.name'), desc: T_('achv.' + a.id + '.desc'), coins: a.coins }); });
  });
  return { items: items, more: Math.max(0, doc.pending.length - items.length) };
}

/* a device showed the note card for these ids: they are no longer pending (the first id when none is given) */
function achvSeen_(aid, by, ids) {
  rateLimit_('tour', aid, by);
  return locked_(function () {
    var doc = achvDoc_(aid), list = Array.isArray(ids) ? ids.map(String) : [], before = doc.pending.length;
    doc.pending = doc.pending.filter(function (id) { return list.indexOf(id) < 0; });
    if (doc.pending.length !== before) commit_(aid, null, [], { achv: doc }, by);
    return { pending: doc.pending };
  });
}

/* what status shows of all of this */
function engageView_(aid, now) {
  return { tour: tourOf_(aid), achv: achvView_(aid) };
}
