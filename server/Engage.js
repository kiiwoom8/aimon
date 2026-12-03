/* Engagement on the server (docs/SERVER.md "Focus, achievements and the first-run tour"): focus sessions with a streak,
 * achievements, and the done-state of the first-run tour. Shares Apps Script's one global scope with Code.js and Pvp.js
 * (rateLimit_, koreaDay_, commit_, entry_); the Node tests load every server file in one context.
 *
 * Nothing here trusts a client. A device or the page says "focus start" and later "focus done" and nothing else: the
 * server keeps its own start time per device (`focus` document, `starts`), checks that the session's length has really
 * passed, decides the exp (capped per Korean day), the streak and the coins of an achievement. No call carries an amount.
 * Leaving early is no failure: a stopped or forgotten start just stays unused and is pruned; nothing is lost or counted.
 *
 * Documents (written by this server only, SERVER_DOCS_):
 *   focus {starts: {device: {at, len}}, days: {"yyyy-mm-dd": {min, exp, n}}, streak, best, last, total, mins}
 *   achv  {list: {id: earnedAtMs}, pending: [id]}   pending = earned but not yet shown on a device (achvSeen)
 *   tour  {web: ms, hint: ms}                        the first-run tour and the first-summon hint card, once per account
 */

var ENGAGE_ = {
  FOCUS_LENS: [15, 25, 50],      // minutes; the account's pet setting `focus` (default 25)
  FOCUS_DEFAULT: 25,
  FOCUS_SLACK_MS: 3000,          // a device's clock and network: done is accepted this much before the length has passed
  FOCUS_EXP_PER_MIN: 0.4,        // pet exp per focused minute (25 minutes = 10 exp); the screen's own 1 exp a minute is separate
  FOCUS_EXP_DAY: 60,             // the most focus exp one Korean day gives (150 minutes)
  START_KEEP_MS: 3 * 3600000,    // an unused start is forgotten after this long
  DAYS_KEEP: 14,                 // days kept in `focus` (the streak is a number of its own)
  TOUR: { web: 1, hint: 1 },
  ACHV_SYNC_MS: 60000            // the read-time check of achievements runs at most this often per account (cache)
};

/* Every user-facing string of this file (ko, en, ja in I18n.js, ids 'eng.<key>'). */
var ENGAGE_TEXT_ = (function (o) {   // reads I18n.js's table in the request's language
  ['focusNone', 'focusEarly', 'focusDone', 'focusExp', 'focusCap', 'focusStreak', 'focusLen', 'tourWhich', 'achvTitle'].forEach(function (k) { Object.defineProperty(o, k, { enumerable: true, get: function () { return T_('eng.' + k); } }); });
  return o;
})({});   // the table is in I18n.js

function engageT_(key, vars) {
  var s = ENGAGE_TEXT_[key] || '';
  Object.keys(vars || {}).forEach(function (k) { s = s.split('{' + k + '}').join(String(vars[k])); });
  return s;
}

/* ---------------------------------------------------------------- the pet setting: focus length */

function focusLenValue_(v) {
  var n = Number(v);
  if (String(v).trim() !== '' && ENGAGE_.FOCUS_LENS.indexOf(n) >= 0) return n;
  throw new Error('invalid_argument: ' + ENGAGE_TEXT_.focusLen);
}

/* ---------------------------------------------------------------- focus */

function focusDoc_(aid) {
  var v = docValue_(aid, 'focus') || {}, out = { starts: {}, days: {}, streak: 0, best: 0, last: '', total: 0, mins: 0 };
  if (v.starts && typeof v.starts === 'object')
    Object.keys(v.starts).forEach(function (k) {
      var s = v.starts[k];
      if (s && Number(s.at) > 0 && ENGAGE_.FOCUS_LENS.indexOf(Number(s.len)) >= 0) out.starts[k] = { at: Number(s.at), len: Number(s.len) };
    });
  if (v.days && typeof v.days === 'object')
    Object.keys(v.days).forEach(function (k) {
      if (/^\d{4}-\d{2}-\d{2}$/.test(k) && v.days[k]) out.days[k] = { min: Math.max(0, Math.floor(Number(v.days[k].min) || 0)),
        exp: Math.max(0, Math.floor(Number(v.days[k].exp) || 0)), n: Math.max(0, Math.floor(Number(v.days[k].n) || 0)) };
    });
  ['streak', 'best', 'total', 'mins'].forEach(function (k) { out[k] = Math.max(0, Math.floor(Number(v[k]) || 0)); });
  out.last = /^\d{4}-\d{2}-\d{2}$/.test(String(v.last || '')) ? String(v.last) : '';
  return out;
}

/* the streak as it stands now: it counts while the last finished day is today or yesterday, else it is over (shown as 0,
   never as a loss) */
function focusStreakNow_(f, now) {
  if (f.last && (f.last === koreaDay_(now) || f.last === koreaDay_(now - 86400000))) return f.streak;
  return 0;
}

function focusPrune_(f, now) {
  Object.keys(f.starts).forEach(function (k) { if (now - f.starts[k].at > ENGAGE_.START_KEEP_MS) delete f.starts[k]; });
  var keys = Object.keys(f.days).sort();
  while (keys.length > ENGAGE_.DAYS_KEEP) delete f.days[keys.shift()];
}

function focusStore_(f) {
  return { starts: f.starts, days: f.days, streak: f.streak, best: f.best, last: f.last, total: f.total, mins: f.mins };
}

/* what the web page and the devices show of focus */
function focusView_(aid, now) {
  var f = focusDoc_(aid), today = f.days[koreaDay_(now)] || { min: 0, exp: 0, n: 0 };
  return { len: petSettings_(aid).focus, lens: ENGAGE_.FOCUS_LENS, streak: focusStreakNow_(f, now), best: f.best, total: f.total,
    todayMin: today.min, todayN: today.n, todayExp: today.exp, expDay: ENGAGE_.FOCUS_EXP_DAY, mins: f.mins };
}

/* a session starts: the server notes the time and the length (the account's setting) for this device */
function focusStart_(aid, by) {
  rateLimit_('focus', aid, by);
  return locked_(function () {
    var now = Date.now(), f = focusDoc_(aid), len = petSettings_(aid).focus;
    focusPrune_(f, now);
    f.starts[String(by)] = { at: now, len: len };
    commit_(aid, null, [], { focus: focusStore_(f) }, by);
    return { started: true, len: len, at: now, now: now };
  });
}

/* the user leaves the session early: nothing is awarded, nothing is counted against anyone */
function focusStop_(aid, by) {
  return locked_(function () {
    var f = focusDoc_(aid), had = !!f.starts[String(by)];
    if (had) {
      delete f.starts[String(by)];
      commit_(aid, null, [], { focus: focusStore_(f) }, by);
    }
    return { stopped: had };
  });
}

/* the device says the session is over: valid only when the server's own start for this device is at least the session's
   length old. Awards exp to the active pet (capped per Korean day) and keeps the streak. */
function focusDone_(aid, by) {
  rateLimit_('focus', aid, by);
  var res = locked_(function () {
    var now = Date.now(), f = focusDoc_(aid);
    focusPrune_(f, now);   // a start older than START_KEEP_MS is forgotten: a session is finished in its own time
    var st = f.starts[String(by)];
    if (!st) throw new Error('not_found: ' + ENGAGE_TEXT_.focusNone);
    if (now - st.at < st.len * 60000 - ENGAGE_.FOCUS_SLACK_MS) throw new Error('invalid_argument: ' + ENGAGE_TEXT_.focusEarly);
    delete f.starts[String(by)];
    focusPrune_(f, now);
    var day = koreaDay_(now), d = f.days[day] || { min: 0, exp: 0, n: 0 };
    var want = Math.floor(st.len * ENGAGE_.FOCUS_EXP_PER_MIN), gain = Math.max(0, Math.min(want, ENGAGE_.FOCUS_EXP_DAY - d.exp));
    d.min += st.len; d.exp += gain; d.n += 1;
    f.days[day] = d;
    if (f.last !== day) {
      f.streak = f.last === koreaDay_(now - 86400000) ? f.streak + 1 : 1;
      f.last = day;
    }
    f.best = Math.max(f.best, f.streak);
    f.total += 1; f.mins += st.len;
    var docs = { focus: focusStore_(f) };
    if (gain > 0) {
      var doc = aimonsOf_(aid), p = findPet_(doc, doc.active);
      if (p) { p.bank = (Number(p.bank) || 0) + gain; docs.aimons = doc; }
    }
    commit_(aid, null, [], docs, by);
    return { min: st.len, exp: gain, capped: gain < want, streak: f.streak, best: f.best, todayMin: d.min, todayExp: d.exp, total: f.total };
  });
  var fresh = achvSync_(aid, true);
  res.text = engageT_('focusDone', { min: res.min }) + (res.exp ? engageT_('focusExp', { exp: res.exp }) : '') +
    (res.capped ? engageT_('focusCap') : '') + (res.streak >= 2 ? engageT_('focusStreak', { n: res.streak }) : '');
  res.achv = fresh;
  return res;
}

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
  { id: 'focus1', icon: 'timer', name: '첫 집중', desc: '집중 시간을 한 번 마쳤어요', coins: 5, test: function (c) { return c.focus.total >= 1; } },
  { id: 'focus10', icon: 'self_improvement', name: '집중 10번', desc: '집중 시간을 10번 마쳤어요', coins: 10, test: function (c) { return c.focus.total >= 10; } },
  { id: 'streak3', icon: 'local_fire_department', name: '3일 연속 집중', desc: '3일 연속으로 집중했어요', coins: 10, test: function (c) { return c.focus.best >= 3; } },
  { id: 'streak7', icon: 'whatshot', name: '7일 연속 집중', desc: '7일 연속으로 집중했어요', coins: 20, test: function (c) { return c.focus.best >= 7; } },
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
  var f = focusDoc_(aid);
  return { pets: pets, level: level_(presExp).level, meals: meals, back: back, pvp: pvpDoc_(aid), wallet: walletOf_(aid),
    focus: { total: f.total, best: f.best }, mods: modules_(aid), pcs: pcs, phones: phones };
}

function achvDoc_(aid) {
  var v = docValue_(aid, 'achv') || {}, out = { list: {}, pending: [] };
  if (v.list && typeof v.list === 'object') Object.keys(v.list).forEach(function (k) { if (Number(v.list[k]) > 0) out.list[k] = Number(v.list[k]); });
  if (Array.isArray(v.pending)) out.pending = v.pending.filter(function (id) { return !!out.list[id]; }).slice(0, 40);
  return out;
}

/* Earns every achievement whose test now holds and that is not earned yet; writes them with the coins in one commit.
   Called after a battle, a meal, a focus session and a module change (force), and from status / renew at most once a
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
  return { focus: focusView_(aid, now), tour: tourOf_(aid), achv: achvView_(aid) };
}
