/* PvP on the server (docs/SPECIES.md 4.3 and 6, docs/SERVER.md "Battles, degeneration and food"): the battle call, the
 * degeneration rule, meals, and the anti-cheat that guards battles and coins. Shares Apps Script's one global scope
 * with Code.js and Battle.js (AimonBattle) and Species.js (SPECIES_); Node tests load all four in one context.
 *
 * Nothing here trusts a client: a battle takes a pet id and a request id and nothing else. The server builds both
 * fighters from its own documents (pet, exp, stat points, record), draws the seed itself, runs AimonBattle.simulate
 * and writes the outcome. A call that carries a result, a seed, a level, points or a form is refused.
 *
 * Degeneration (Kim 2026-12-04; numbers: AimonBattle.DEGEN): a pet that evolved in a battle above her own form is
 * "degenerated" after it, win or lose: she shows (and fights) as her line's baby until she has eaten DEGEN.MEALS meals
 * and rested DEGEN.REST_MS without a battle. The state is `deg` on the owned pet in the `aimons` document:
 * {at, rest, meals, fedAt}; it is read lazily (degenOf_), so recovery needs no timer: the shown form is the natural
 * one again as soon as both conditions hold, on every device's next read. */

var PVP_ = {
  // rate limits (rateLimit_): per kind a list of windows; acct / dev = the most calls one account / one device may make
  // in that window (a fixed window in the script cache). battle also keeps a durable gap and a day count in `pvp`.
  LIMITS: {
    battle: { label: '배틀', windows: [{ ms: 60000, acct: 3, dev: 3 }, { ms: 3600000, acct: 20, dev: 12 }] },
    feed:   { label: '밥 주기', windows: [{ ms: 60000, acct: 6, dev: 6 }, { ms: 3600000, acct: 30, dev: 20 }] },
    coins:  { label: '코인 확인', windows: [{ ms: 60000, acct: 30, dev: 20 }] },
    buy:    { label: '구매', windows: [{ ms: 60000, acct: 12, dev: 10 }, { ms: 3600000, acct: 120, dev: 80 }] },
    focus:  { label: '집중', windows: [{ ms: 60000, acct: 6, dev: 6 }, { ms: 3600000, acct: 40, dev: 30 }] },
    tour:   { label: '안내', windows: [{ ms: 60000, acct: 12, dev: 10 }] },
    // friends, visits, gifts and ideas (Social.js); the daily and weekly caps there are durable, these are bursts
    social:       { label: '친구 정보', windows: [{ ms: 60000, acct: 30, dev: 12 }] },
    socialset:    { label: '닉네임 바꾸기', windows: [{ ms: 3600000, acct: 10, dev: 10 }] },
    friendinvite: { label: '친구 초대', windows: [{ ms: 60000, acct: 6, dev: 6 }, { ms: 3600000, acct: 30, dev: 30 }] },
    friendjoin:   { label: '초대 코드 입력', windows: [{ ms: 60000, acct: 6, dev: 6 }, { ms: 3600000, acct: 20, dev: 20 }] },
    visit:        { label: '놀러 보내기', windows: [{ ms: 60000, acct: 3, dev: 3 }, { ms: 3600000, acct: 12, dev: 12 }] },
    wave:         { label: '손 흔들기', windows: [{ ms: 60000, acct: 6, dev: 6 }, { ms: 3600000, acct: 30, dev: 30 }] },
    gift:         { label: '선물', windows: [{ ms: 60000, acct: 3, dev: 3 }, { ms: 3600000, acct: 12, dev: 12 }] },
    idea:         { label: '아이디어 내기', windows: [{ ms: 3600000, acct: 6, dev: 6 }] },
    ideareport:   { label: '신고', windows: [{ ms: 3600000, acct: 10, dev: 10 }] },
    parcel:       { label: '파일 보내기', windows: [{ ms: 60000, acct: 10, dev: 6 }, { ms: 3600000, acct: 60, dev: 40 }] }
  },
  BATTLE_GAP_MS: 15000,        // the least time between two battle starts of one account (kept in the pvp document)
  BATTLE_PER_DAY: 60,          // battles one account may start a day (Korea time), coins or not
  MAX_MS: 45000,               // docs/SPECIES.md 6: a battle log must fit one 8,000-character document
  BOT_RATING: 1000, BOT_PER_LEVEL: 10,   // the sparring partner's rating = BOT_RATING + BOT_PER_LEVEL x level
  REQS_KEEP: 10,
  FOOD_MAX: 20,                // meals one account may keep
  FOOD_EXP: 5,                 // a meal adds this much to the pet's own exp
  FOND_START: 50, FOND_GAIN: 5, FOND_MAX: 100, FOND_FLOOR: 30   // affection: +FOND_GAIN a meal, -1 a day, never below the floor, never nags
};

/* ---------------------------------------------------------------- degeneration */

function degenRecovered_(deg, now) {
  var D = AimonBattle.DEGEN;
  return (Number(deg.meals) || 0) >= D.MEALS && now - (Number(deg.rest) || 0) >= D.REST_MS;
}

/* the pet's degeneration while it lasts, else null (not degenerated, or both conditions are met) */
function degenOf_(p, now) {
  return p && p.deg && !degenRecovered_(p.deg, now) ? p.deg : null;
}

/* removes the degeneration of every recovered pet of doc (in place); true when something changed */
function degenClean_(doc, now) {
  var changed = false;
  doc.list.forEach(function (p) { if (p.deg && degenRecovered_(p.deg, now)) { delete p.deg; p.back = (Number(p.back) || 0) + 1; changed = true; } });
  return changed;
}

/* what the web page shows of a degeneration: the meals and the rest so far */
function degenView_(deg, now) {
  var D = AimonBattle.DEGEN, meals = Math.min(D.MEALS, Number(deg.meals) || 0);
  var rested = Math.max(0, Math.min(D.REST_MS, now - (Number(deg.rest) || 0)));
  return { meals: meals, mealsNeed: D.MEALS, restMs: rested, restNeedMs: D.REST_MS, restLeftMs: D.REST_MS - rested, at: Number(deg.at) || 0 };
}

/* a battle's end for a pet that went through `evolved` battle evolutions: degenerate her, or restart the rest clock of
   one that already is (she fought as the baby). Returns true when she became degenerated just now. */
function degenAfter_(p, evolved, now) {
  if (p.deg && !degenRecovered_(p.deg, now)) { p.deg.rest = now; return false; }
  if (p.deg) p.back = (Number(p.back) || 0) + 1;   // she had recovered by time before this battle (achievement 'back')
  delete p.deg;
  if (evolved > 0) { p.deg = { at: now, rest: now, meals: 0, fedAt: 0 }; return true; }
  return false;
}

/* ---------------------------------------------------------------- affection and meals */

function fondNow_(p, now) {
  var v = p.fond === undefined ? PVP_.FOND_START : Number(p.fond) || 0, at = Number(p.fondAt) || 0;
  if (!at) return Math.max(PVP_.FOND_FLOOR, Math.min(PVP_.FOND_MAX, v));
  var days = Math.max(0, Math.floor((now - at) / 86400000));
  return Math.max(Math.min(v, PVP_.FOND_FLOOR), Math.min(PVP_.FOND_MAX, v - days));   // never below the floor (or below where it already was)
}

function foodCount_(aid) { return Math.max(0, Math.floor(Number(((docValue_(aid, 'inventory') || {}).items || {}).food) || 0)); }

/* one meal for pet `petId` (the active one when empty): costs one food of the account's stock, counts toward the
   recovery of a degenerated pet, adds PVP_.FOOD_EXP to its own exp and a little affection */
function feedPet_(aid, by, petId) {
  rateLimit_('feed', aid, by);
  return locked_(function () {
    var now = Date.now(), doc = aimonsOf_(aid), p = findPet_(doc, petId || doc.active), presExp = Number(presence_(aid).exp) || 0;
    if (!p) throw new Error('not_found: 그런 아이몬이 없어요');
    if (petStage_(p, petExp_(p, presExp)) === 0) throw new Error('invalid_argument: 알은 밥을 먹지 못해요. 부화하면 주세요');
    var D = AimonBattle.DEGEN, left = (Number(p.fedAt) || 0) + D.MEAL_GAP_MS - now;
    if (left > 0) throw new Error('invalid_argument: 아직 배가 불러요. ' + Math.ceil(left / 60000) + '분 뒤에 다시 주세요');
    var stock = foodCount_(aid);
    if (stock < 1) throw new Error('invalid_argument: 밥이 없어요. 상점에서 밥을 사 오세요');
    degenClean_(doc, now);
    var deg = degenOf_(p, now), wasDegen = !!deg, recovered = false;
    p.fedAt = now;
    p.meals = (Number(p.meals) || 0) + 1;
    p.bank = (Number(p.bank) || 0) + PVP_.FOOD_EXP;
    p.fond = Math.min(PVP_.FOND_MAX, fondNow_(p, now) + PVP_.FOND_GAIN);
    p.fondAt = now;
    if (deg) {
      deg.meals = (Number(deg.meals) || 0) + 1;
      deg.fedAt = now;
      if (degenRecovered_(deg, now)) { delete p.deg; p.back = (Number(p.back) || 0) + 1; recovered = true; }
    }
    var items = ((docValue_(aid, 'inventory') || {}).items) || {};
    items.food = stock - 1;
    if (!items.food) delete items.food;
    commit_(aid, null, [], { aimons: doc, inventory: { items: items } }, by);
    var view = aimonsView_(aid), pv = null;
    view.list.forEach(function (x) { if (x.id === p.id) pv = x; });
    var text = recovered ? T_('feed.recovered')
      : wasDegen ? T_('feed.meals', { n: Math.min(D.MEALS, deg.meals), m: D.MEALS }) : T_('feed.ok');
    return { fed: p.id, text: text, recovered: recovered, food: items.food || 0, pet: pv, aimons: view };
  });
}

/* ---------------------------------------------------------------- rate limits */

/* the account and the device each stay under PVP_.LIMITS[kind]; a refusal says how long to wait. The counters live in
   the script cache (fixed windows), so they are best effort; battle adds durable limits in battle_. */
function rateLimit_(kind, aid, device) {
  var spec = PVP_.LIMITS[kind], dev = String(device || 'web').replace(/[^0-9A-Za-z:_-]/g, '').slice(0, 40);
  var counters = [], i;
  for (i = 0; i < spec.windows.length; i++) {
    var w = spec.windows[i], ca = count_(kind + ':a:' + aid, w.ms), cd = count_(kind + ':d:' + aid + ':' + dev, w.ms);
    if (ca.n >= w.acct || cd.n >= w.dev) {
      var wait = w.ms - (Date.now() % w.ms), secs = Math.ceil(wait / 1000);
      throw new Error('busy: ' + (secs > 90 ? T_('e.rateMin', { label: T_('rate.' + kind), n: Math.ceil(secs / 60) })
        : T_('e.rateSec', { label: T_('rate.' + kind), n: secs })));
    }
    counters.push(ca, cd);
  }
  counters.forEach(function (c) { c.add(); });
}

/* ---------------------------------------------------------------- ledger check */

/* The coin ledger is append-only: numbered 1, 2, 3 ... per account, each balance the one before plus its change, the last
   one the wallet's. Returns {ok, problems: [text]}; the kept entries are the last A.LEDGER_KEEP, so only a chain inside
   them can be checked (a missing older number is a trimmed one). */
function ledgerCheck_(aid) {
  var w = walletOf_(aid), list = (docValue_(aid, 'ledger') || {}).entries || [], problems = [], prev = null;
  list.forEach(function (e) {
    if (!e || Math.floor(e.n) !== e.n || e.n < 1 || !isFinite(e.delta) || !isFinite(e.bal)) { problems.push('entry ' + (e && e.n) + ' is not valid'); return; }
    if (prev) {
      if (e.n !== prev.n + 1) problems.push('entry ' + e.n + ' follows ' + prev.n);
      else if (e.bal !== prev.bal + e.delta) problems.push('entry ' + e.n + ' balance ' + e.bal + ' is not ' + prev.bal + ' + ' + e.delta);
    } else if (e.bal - e.delta < 0) problems.push('entry ' + e.n + ' starts below 0');
    if (e.bal < 0) problems.push('entry ' + e.n + ' is below 0');
    prev = e;
  });
  if (prev) {
    if (prev.n !== w.n) problems.push('the wallet is at ' + w.n + ' but the ledger ends at ' + prev.n);
    if (prev.bal !== w.coins) problems.push('the wallet holds ' + w.coins + ' but the ledger ends at ' + prev.bal);
  } else if (w.n || w.coins) problems.push('the wallet has coins but no ledger');
  if (w.coins < 0 || w.paid < 0 || w.paid > w.coins) problems.push('the wallet is out of range');
  return { ok: !problems.length, problems: problems };
}

/* throws the player-facing error when the ledger does not check out (called before coins change hands) */
function ledgerGuard_(aid) {
  var c = ledgerCheck_(aid);
  if (!c.ok) throw new Error('invalid_argument: 코인 기록을 확인하고 있어요. 지금은 코인이 오가는 일을 잠시 멈췄어요');
  return c;
}

/* commit_'s check that new entries continue the stored ledger without touching it: numbers follow, balances chain */
function ledgerAppendOk_(stored, added) {
  var prev = stored.length ? stored[stored.length - 1] : null, i;
  for (i = 0; i < added.length; i++) {
    var e = added[i];
    if (prev && (e.n !== prev.n + 1 || e.bal !== prev.bal + e.delta)) return false;
    if (!prev && e.bal - e.delta < 0) return false;
    prev = e;
  }
  return true;
}

/* ---------------------------------------------------------------- battle */

/* what a client may send with a battle: nothing but the pet and a request id. Anything else is a claim the server
   would have to believe, so it is refused. */
function claimsRefused_(claims) {
  if (claims === undefined || claims === null || claims === '') return;
  if (typeof claims !== 'object' || Object.keys(claims).length)
    throw new Error('invalid_argument: 배틀의 결과와 능력치는 서버가 정해요. 아이몬만 골라 주세요');
}

function pvpDoc_(aid) {
  var v = docValue_(aid, 'pvp') || {};
  return {
    rating: Number(v.rating) || 1000, wins: Math.max(0, Math.floor(Number(v.wins) || 0)), losses: Math.max(0, Math.floor(Number(v.losses) || 0)),
    draws: Math.max(0, Math.floor(Number(v.draws) || 0)), n: Math.max(0, Math.floor(Number(v.n) || 0)),
    day: String(v.day || ''), dayN: Math.max(0, Math.floor(Number(v.dayN) || 0)), at: Number(v.at) || 0,
    reqs: Array.isArray(v.reqs) ? v.reqs.slice(-PVP_.REQS_KEEP) : [], last: v.last || null
  };
}

function koreaDay_(now) { return new Date(Number(now) + 9 * 3600000).toISOString().slice(0, 10); }   // Korea has no daylight saving: UTC+9

/* The fighter's inputs from the server's own data, checked for possibility: a hatched partner (or a degenerated
   one), a level the exp reaches, stat points within what the levels gave, a record that fits the battles counted. */
function battleInputs_(aid, doc, p, pv, now) {
  var presExp = Number(presence_(aid).exp) || 0, own = petExp_(p, presExp), nat = petStage_(p, own);
  var deg = degenOf_(p, now);
  if (nat < 2) throw new Error('invalid_argument: 파트너가 되어야 배틀할 수 있어요 (아기는 레벨 ' + A.AIMON_EVO + '에 자라요)');
  var L = SPECIES_[p.line], form = stageForm_(p.line, nat);
  if (!L || !form) throw new Error('invalid_argument: 이 아이몬은 아직 배틀할 수 없어요');
  var lv = level_(presExp).level, stats = docValue_(aid, 'stats') || {}, pts = {}, spent = 0;
  Object.keys(A.STATS).forEach(function (k) {
    var n = Number(stats[k]) || 0;
    if (n < 0 || Math.floor(n) !== n) throw new Error('internal: 능력치가 올바르지 않아요');
    pts[k] = n; spent += n;
  });
  if (spent > (lv - 1) * A.POINTS_PER_LEVEL) throw new Error('internal: 능력치 포인트가 레벨이 준 것보다 많아요');
  if (pv.wins + pv.losses + pv.draws > pv.n) throw new Error('internal: 전적이 배틀 횟수보다 많아요');
  var fighter;
  try { fighter = AimonBattle.partner(L, form.id, lv, pts, pv.wins, !!deg); }
  catch (e) { throw new Error('invalid_argument: 이 아이몬은 아직 배틀할 수 없어요'); }
  return { fighter: fighter, line: p.line, form: form.id, level: lv, points: pts, wins: pv.wins, degen: !!deg, spent: spent };
}

/* the sparring partner of the same level: a nyamo with the same number of points spread evenly. Real opponents come
   with matchmaking (docs/SPECIES.md 6, not built); the same call will take a second fighter from another account. */
function sparringFighter_(level, spent) {
  var base = Math.floor(spent / 4), extra = spent - base * 4, pts = { str: base, agi: base, int: base, vit: base };
  pts.str += extra;
  return AimonBattle.partner(SPECIES_.nyamo, 'nyamo', level, pts, 0, false);
}

/* A PvP battle for pet `petId` (the active one when empty) against a sparring partner. req: a request id the client
   makes for each battle it starts (8-64 of A-Z a-z 0-9 _ -); a repeated one is answered from the stored battle, never
   fought again. claims: must be empty (see claimsRefused_). Answers {result, won, rating, ratingDelta, coins, degenerated,
   text, pet, pvp}; `result` is AimonBattle.simulate's log for the replay. */
function battle_(aid, by, petId, req, claims) {
  claimsRefused_(claims);
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw new Error('invalid_argument: 배틀에는 요청 번호가 필요해요 (영문·숫자 8~64자)');
  return locked_(function () {
    var now = Date.now(), pv = pvpDoc_(aid);
    if (pv.last && pv.last.req === req) return battleAnswer_(aid, pv.last, true);
    if (pv.reqs.indexOf(req) >= 0) return { repeat: true, text: T_('battle.repeat'), pvp: pvpView_(pv) };
    var gap = pv.at + PVP_.BATTLE_GAP_MS - now;   // the durable gap first: it needs no cache and a refusal uses no window slot
    if (gap > 0) throw new Error('busy: 배틀 요청이 너무 잦아요. ' + Math.ceil(gap / 1000) + '초 뒤에 다시 해 주세요');
    rateLimit_('battle', aid, by);
    var day = koreaDay_(now);
    if (pv.day !== day) { pv.day = day; pv.dayN = 0; }
    if (pv.dayN >= PVP_.BATTLE_PER_DAY) throw new Error('busy: 오늘은 배틀을 충분히 했어요 (하루 ' + PVP_.BATTLE_PER_DAY + '번까지). 내일 다시 해요');
    ledgerGuard_(aid);
    var doc = aimonsOf_(aid), p = findPet_(doc, petId || doc.active);
    if (!p) throw new Error('not_found: 그런 아이몬이 없어요');
    degenClean_(doc, now);
    var inp = battleInputs_(aid, doc, p, pv, now);
    var foe = sparringFighter_(inp.level, inp.spent);
    var seed = parseInt(random_().slice(0, 8), 16) >>> 0;
    var result = AimonBattle.simulate(inp.fighter, foe, seed, { max_ms: PVP_.MAX_MS });
    var rec = { req: req, at: now, seed: seed, pet: p.id, line: inp.line, form: inp.form, level: inp.level, points: inp.points,
      wins: inp.wins, degen: inp.degen, foeLevel: inp.level, foeSpent: inp.spent };
    // the outcome
    var won = result.winner === 'a', score = result.winner === 'a' ? 1 : (result.winner === 'b' ? 0 : 0.5);
    var botRating = PVP_.BOT_RATING + PVP_.BOT_PER_LEVEL * inp.level, before = pv.rating;
    pv.rating = AimonBattle.rating(pv.rating, botRating, score).a;
    if (won) pv.wins++; else if (result.winner === 'b') pv.losses++; else pv.draws++;
    pv.n++; pv.dayN++; pv.at = now;
    pv.reqs.push(req);
    while (pv.reqs.length > PVP_.REQS_KEEP) pv.reqs.shift();
    var w = walletOf_(aid), entries = [], coins = pvpCoins_(w, won, entries);
    var became = degenAfter_(p, Number(result.evolved && result.evolved.a) || 0, now);
    rec.won = won; rec.rating = pv.rating; rec.ratingDelta = pv.rating - before; rec.coins = coins; rec.became = became;
    rec.winner = result.winner; rec.ms = result.ms; rec.forms = result.forms; rec.evolved = result.evolved;
    pv.last = rec;
    commit_(aid, coins ? w : null, entries, { aimons: doc, pvp: pvpStore_(pv) }, by);
    return battleAnswer_(aid, rec, false, result);
  });
}

function pvpStore_(pv) {
  return { rating: pv.rating, wins: pv.wins, losses: pv.losses, draws: pv.draws, n: pv.n, day: pv.day, dayN: pv.dayN, at: pv.at,
    reqs: pv.reqs, last: pv.last };
}

function pvpView_(pv) {
  return { rating: pv.rating, wins: pv.wins, losses: pv.losses, draws: pv.draws, n: pv.n };
}

/* the answer for a stored battle; a repeat re-runs it from its stored inputs and seed (the engine is deterministic) */
function battleAnswer_(aid, rec, repeat, result) {
  if (!result) {
    var L = SPECIES_[rec.line], f = AimonBattle.partner(L, rec.form, rec.level, rec.points, rec.wins, rec.degen);
    result = AimonBattle.simulate(f, sparringFighter_(rec.foeLevel, rec.foeSpent), rec.seed, { max_ms: PVP_.MAX_MS });
  }
  var view = aimonsView_(aid), pet = null;
  view.list.forEach(function (x) { if (x.id === rec.pet) pet = x; });
  var text = rec.won ? T_('battle.won') : (rec.winner === 'b' ? T_('battle.lost') : T_('battle.draw'));
  if (rec.became) text += T_('battle.became');
  var ans = { result: result, won: !!rec.won, rating: rec.rating, ratingDelta: rec.ratingDelta, coins: rec.coins,
    degenerated: !!rec.became, text: text, pet: pet, pvp: pvpView_(pvpDoc_(aid)) };
  if (repeat) ans.repeat = true;
  return ans;
}
