/**
 * Aimon battle engine (PvP base). Deterministic and server-authoritative:
 * the same fighters and seed always give the same JSON result.
 * Runs in Google Apps Script (V8, one shared global scope) and in Node 18+.
 * Formulas and constants are documented in docs/SPECIES.md.
 */
var AimonBattle = (function () {
  'use strict';

  var VERSION = 1;

  // Clip ranges (ms) copied from assets/species/clips.json; the event log may
  // only name these clips. Every move's windup_ms must lie inside its clip's range.
  var CLIP_MS = {
    attack_light: [400, 750], attack_heavy: [700, 1300], skill: [800, 1600],
    guard: [300, 600], hit_light: [180, 350], hit_heavy: [350, 700],
    faint: [700, 1400], victory: [900, 1800], battle_enter: [400, 800],
    battle_idle: [800, 1400]
  };
  var VICTORY_DELAY_MS = 600;
  var MAX_EVENTS = 2000;    // hard cap against runaway loops
  // Tuned constants (see docs/SPECIES.md). The first draft used 2 / 1 / 4; with those a
  // balanced build beat every focused build and vit won outright.
  var DEF_WEIGHT = 1.5;      // damage = A / (A + DEF_WEIGHT * D)
  var AGI_SPEED = 0.5;       // interval = 1600 * 100 / (100 + AGI_SPEED * agi)
  var HP_PER_VIT = 0.25;     // max hp per vit point (docs/SPECIES.md)

  // kind: physical/special deal damage; guard makes the user take x effect.mult
  // for effect.ms; buff multiplies effect.stat for effect.ms. The cooldown starts
  // at the action start; windup_ms = action start -> impact frame (docs/SPECIES.md).
  var MOVES = {
    tackle:      { id: 'tackle',      name: { ko: '몸통박치기', en: 'Tackle' },        kind: 'physical', power: 5,  accuracy: 0.95, cooldown_ms: 1500, clip: 'attack_light', windup_ms: 450 },
    pebble_toss: { id: 'pebble_toss', name: { ko: '조약돌 던지기', en: 'Pebble Toss' }, kind: 'special',  power: 8,  accuracy: 0.95, cooldown_ms: 2200, clip: 'attack_light', windup_ms: 500 },
    rock_slam:   { id: 'rock_slam',   name: { ko: '바위 내려치기', en: 'Rock Slam' },   kind: 'physical', power: 11, accuracy: 0.85, cooldown_ms: 5000, clip: 'attack_heavy', windup_ms: 800 },
    quake_stomp: { id: 'quake_stomp', name: { ko: '지진 발구르기', en: 'Quake Stomp' }, kind: 'physical', power: 9,  accuracy: 0.9,  cooldown_ms: 4000, clip: 'skill',        windup_ms: 1000 },
    prism_dart:  { id: 'prism_dart',  name: { ko: '프리즘 다트', en: 'Prism Dart' },   kind: 'special',  power: 14, accuracy: 0.9,  cooldown_ms: 3500, clip: 'skill',        windup_ms: 900 },
    harden:      { id: 'harden',      name: { ko: '단단해지기', en: 'Harden' },        kind: 'guard',    power: 0,  accuracy: 1,    cooldown_ms: 7000, clip: 'guard',        windup_ms: 300, effect: { stat: 'vit', mult: 0.5, ms: 2500 } },
    glint_veil:  { id: 'glint_veil',  name: { ko: '반짝 장막', en: 'Glint Veil' },     kind: 'buff',     power: 0,  accuracy: 1,    cooldown_ms: 9000, clip: 'skill',        windup_ms: 800, effect: { stat: 'agi', mult: 1.5, ms: 4000 } }
  };

  function bad(msg) { throw new Error('invalid_argument: ' + msg); }

  function isNum(x) { return typeof x === 'number' && isFinite(x); }

  function isDamaging(m) { return m.kind === 'physical' || m.kind === 'special'; }

  // --- fighter -----------------------------------------------------------
  // s = base.s + growth.s * (level - 1) + points.s ; maxHp adds HP_PER_VIT per vit point.
  function fighter(form, level, points) {
    if (!form || typeof form !== 'object') bad('form');
    var base = form.base, growth = form.growth, k, i;
    if (!base || typeof base !== 'object') bad('form.base');
    if (!growth || typeof growth !== 'object') bad('form.growth');
    var keys = ['hp', 'str', 'agi', 'int', 'vit'];
    for (i = 0; i < keys.length; i++) {
      if (!isNum(base[keys[i]]) || base[keys[i]] < 0) bad('form.base.' + keys[i]);
      if (!isNum(growth[keys[i]]) || growth[keys[i]] < 0) bad('form.growth.' + keys[i]);
    }
    if (!isNum(level) || Math.floor(level) !== level || level < 1) bad('level');
    var stats = ['str', 'agi', 'int', 'vit'];
    var src = points == null ? {} : points;
    if (typeof src !== 'object') bad('points');
    var p = {};
    for (i = 0; i < stats.length; i++) {
      k = stats[i];
      var v = src[k] == null ? 0 : src[k];
      if (!isNum(v) || v < 0 || Math.floor(v) !== v) bad('points.' + k);
      p[k] = v;
    }
    if (!form.moves || !form.moves.length) bad('form.moves');
    var moves = [], hasDamage = false;
    for (i = 0; i < form.moves.length; i++) {
      var m = MOVES[form.moves[i]];
      if (!m) bad('move ' + form.moves[i]);
      moves.push(m.id);
      if (isDamaging(m)) hasDamage = true;
    }
    if (!hasDamage) bad('form has no physical or special move');
    var f = { id: String(form.id || ''), level: level, moves: moves };
    for (i = 0; i < stats.length; i++) {
      k = stats[i];
      f[k] = base[k] + growth[k] * (level - 1) + p[k];
    }
    f.maxHp = Math.round(base.hp + growth.hp * (level - 1) + HP_PER_VIT * p.vit);
    return f;
  }

  // --- PRNG --------------------------------------------------------------
  function mulberry32(seed) {
    var a = seed >>> 0;
    return function () {
      a = (a + 0x6D2B79F5) >>> 0;
      var t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  function clamp(x, lo, hi) { return x < lo ? lo : (x > hi ? hi : x); }

  // Each fighter acts every interval_ms (docs/SPECIES.md).
  function intervalMs(agi) {
    return clamp(Math.round(1600 * 100 / (100 + AGI_SPEED * agi)), 500, 1600);
  }

  // A stat with its buff applied while the buff lasts (st.buffs: stat -> {mult, until}).
  function stat(st, name, now) {
    var v = st.f[name], b = st.buffs[name];
    return b && now < b.until ? v * b.mult : v;
  }

  function attackStat(st, move, now) {
    return move.kind === 'special' ? stat(st, 'int', now) : stat(st, 'str', now);
  }
  function defenceStat(st, move, now) {
    return move.kind === 'special'
      ? (stat(st, 'vit', now) + stat(st, 'int', now)) / 2
      : stat(st, 'vit', now);
  }

  function expectedDamage(atk, def, move, now) {
    var A = attackStat(atk, move, now), D = defenceStat(def, move, now);
    return move.power * move.accuracy * A / (A + DEF_WEIGHT * D) * (1 + atk.f.level / 10);
  }

  // Deterministic move policy. Draws are taken in a fixed order: one for the
  // guard check (hp < 30 %, guard ready and not already active), then one per
  // ready buff that is not active.
  function chooseMove(st, foe, now, rng) {
    var ready = [], i, m;
    for (i = 0; i < st.f.moves.length; i++) {
      m = MOVES[st.f.moves[i]];
      if (st.cd[m.id] <= now) ready.push(m);
    }
    var guard = null;
    for (i = 0; i < ready.length; i++) if (ready[i].kind === 'guard') { guard = ready[i]; break; }
    if (guard && st.hp < 0.3 * st.f.maxHp && !(st.guardUntil > now)) {
      if (rng() < 0.4) return guard;
    }
    for (i = 0; i < ready.length; i++) {
      m = ready[i];
      if (m.kind === 'buff') {
        var b = st.buffs[m.effect.stat];
        if (!(b && now < b.until) && rng() < 0.3) return m;
      }
    }
    var best = null, bestVal = -1;
    for (i = 0; i < ready.length; i++) {
      m = ready[i];
      if (!isDamaging(m)) continue;
      var e = expectedDamage(st, foe, m, now);
      if (e > bestVal) { bestVal = e; best = m; }
    }
    if (best) return best;
    // Nothing ready: the damaging move that comes off cooldown first.
    var low = null;
    for (i = 0; i < st.f.moves.length; i++) {
      m = MOVES[st.f.moves[i]];
      if (!isDamaging(m)) continue;
      if (!low || st.cd[m.id] < st.cd[low.id]) low = m;
    }
    return low;
  }

  // --- simulation --------------------------------------------------------
  function simulate(a, b, seed, options) {
    if (!a || !b || !a.moves || !b.moves) bad('fighter');
    if (!isNum(seed) || seed < 0 || Math.floor(seed) !== seed || seed > 4294967295) bad('seed');
    var maxMs = options && isNum(options.max_ms) ? options.max_ms : 90000;
    var rng = mulberry32(seed);
    var sides = {
      a: { side: 'a', f: a, hp: a.maxHp, cd: {}, buffs: {}, guardUntil: 0, next: 0 },
      b: { side: 'b', f: b, hp: b.maxHp, cd: {}, buffs: {}, guardUntil: 0, next: 0 }
    };
    var i, j, order = ['a', 'b'];
    for (i = 0; i < 2; i++) {
      var s = sides[order[i]];
      for (j = 0; j < s.f.moves.length; j++) s.cd[s.f.moves[j]] = 0;
      s.interval = intervalMs(s.f.agi);
      s.next = Math.round(s.interval * (0.5 + 0.5 * rng()));
    }
    var events = [];
    function emit(t, who, clip, move, target, dmg, flags) {
      var e = [t, who, clip, move, target, dmg, flags || ''];
      events.push(e);
      return e;
    }
    emit(0, 'a', 'battle_enter', null, null, null, '');
    emit(0, 'b', 'battle_enter', null, null, null, '');

    var impacts = []; // pending impact frames {t, who, move, act}
    var end = null, winner = null;

    function other(w) { return w === 'a' ? 'b' : 'a'; }

    function resolveImpact(im) {
      var atk = sides[im.who], def = sides[other(im.who)], mv = im.move, t = im.t;
      if (mv.kind === 'guard') { atk.guardUntil = t + mv.effect.ms; return; }
      if (mv.kind === 'buff') {
        atk.buffs[mv.effect.stat] = { mult: mv.effect.mult, until: t + mv.effect.ms };
        return;
      }
      // Fixed draw order per impact: hit, crit, variance (all drawn even on a miss).
      var rHit = rng(), rCrit = rng(), rVar = rng();
      var defAgi = stat(def, 'agi', t), atkAgi = stat(atk, 'agi', t);
      var hitCh = mv.accuracy - Math.min(0.15, defAgi / (defAgi + 400));
      if (rHit >= hitCh) { im.act[6] = 'm'; return; }
      var crit = rCrit < Math.min(0.25, 0.05 + atkAgi / (atkAgi + 200));
      var A = attackStat(atk, mv, t), D = defenceStat(def, mv, t);
      var guarded = def.guardUntil > t;
      var dmg = Math.max(1, Math.round(
        mv.power * A / (A + DEF_WEIGHT * D) * (1 + atk.f.level / 10) * (0.9 + 0.2 * rVar) *
        (crit ? 1.5 : 1) * (guarded ? 0.5 : 1)));
      dmg = Math.min(dmg, def.hp);
      def.hp -= dmg;
      // Hit reaction: actor = the one hit.
      emit(t, def.side, dmg >= 0.2 * def.f.maxHp ? 'hit_heavy' : 'hit_light', null, null, dmg,
        (crit ? 'c' : '') + (guarded ? 'g' : ''));
      if (def.hp <= 0) {
        emit(t, def.side, 'faint', null, null, null, '');
        emit(t + VICTORY_DELAY_MS, atk.side, 'victory', null, null, null, '');
        end = t + VICTORY_DELAY_MS;
        winner = atk.side;
      }
    }

    while (end === null && events.length < MAX_EVENTS) {
      // Next thing to happen: earliest pending impact or action start. Ties:
      // impacts first, then the higher-agi fighter, then a.
      var nextT = Infinity, kind = '', pick = null, pi = -1;
      for (i = 0; i < impacts.length; i++) {
        if (impacts[i].t < nextT) { nextT = impacts[i].t; kind = 'impact'; pick = impacts[i]; pi = i; }
      }
      var first = sides.a.f.agi >= sides.b.f.agi ? 'a' : 'b';
      var ord = [first, other(first)];
      for (i = 0; i < 2; i++) {
        if (sides[ord[i]].next < nextT) { nextT = sides[ord[i]].next; kind = 'act'; pick = sides[ord[i]]; }
      }
      if (nextT > maxMs) break;
      if (kind === 'impact') {
        impacts.splice(pi, 1);
        resolveImpact(pick);
        continue;
      }
      var st = pick, foe = sides[other(st.side)], now = nextT;
      var mv = chooseMove(st, foe, now, rng);
      st.cd[mv.id] = now + mv.cooldown_ms;
      st.next = now + st.interval;
      var act = emit(now, st.side, mv.clip, mv.id, isDamaging(mv) ? foe.side : null, null, '');
      impacts.push({ t: now + mv.windup_ms, who: st.side, move: mv, act: act });
    }

    if (end === null) {
      // Time out: the higher hp fraction wins; an exact tie is a draw.
      end = maxMs;
      var fa = sides.a.hp / a.maxHp, fb = sides.b.hp / b.maxHp;
      winner = fa > fb ? 'a' : (fb > fa ? 'b' : null);
      if (winner) emit(end, winner, 'victory', null, null, null, '');
    }

    // Stable sort by time; emit order already puts a before b at equal times.
    var idx = events.map(function (e, n) { return [e, n]; });
    idx.sort(function (x, y) { return x[0][0] - y[0][0] || x[1] - y[1]; });
    return {
      v: VERSION, seed: seed >>> 0, winner: winner, ms: end,
      hp: { a: [sides.a.hp, a.maxHp], b: [sides.b.hp, b.maxHp] },
      events: idx.map(function (x) { return x[0]; })
    };
  }

  // Elo rating update; scoreA 1 / 0.5 / 0 (docs/SPECIES.md).
  function rating(ra, rb, scoreA, k) {
    var K = k == null ? 32 : k;
    var ea = 1 / (1 + Math.pow(10, (rb - ra) / 400));
    return {
      a: Math.round(ra + K * (scoreA - ea)),
      b: Math.round(rb + K * ((1 - scoreA) - (1 - ea)))
    };
  }

  return { VERSION: VERSION, MOVES: MOVES, CLIP_MS: CLIP_MS, fighter: fighter, simulate: simulate, rating: rating };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = AimonBattle;
