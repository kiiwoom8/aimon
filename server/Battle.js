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
    battle_idle: [800, 1400], evolve_out: [800, 1600], evolve_in: [800, 1600]
  };
  var VICTORY_DELAY_MS = 600;
  // Battle evolution (docs/SPECIES.md 4): the gauge fills from damage dealt (relative to the target's max hp)
  // and taken (relative to its own); full = 100. The clock pauses for evolve_out + evolve_in.
  var GAUGE_DEAL = 130, GAUGE_TAKE = 170, GAUGE_FULL = 100;
  var EVOLVE_OUT_MS = 800, EVOLVE_IN_MS = 800, EVOLVE_HEAL = 0.1;
  // Degeneration (Kim 2026-12-04: "when aimon performs huge evolution during battle for power up, it consumes aimon's
  // power so it returns to baby just like digimon. after degeneration, after enough eating and rest return to the
  // default form"). Every number of the rule is here and nowhere else; the server (server/Pvp.js) keeps the state.
  //   STAT_MULT    a degenerated Aimon fights as the baby: her partner form's base and growth hp and stats x this
  //   MOVES        and only the first MOVES moves of that form
  //   MEALS        meals eaten since the degeneration that recovery needs
  //   REST_MS      real time without a battle since the degeneration (a battle restarts it) that recovery needs
  //   MEAL_GAP_MS  a meal counts only this long after the last one (so three meals are three real meals)
  var DEGEN = { STAT_MULT: 0.5, MOVES: 2, MEALS: 3, REST_MS: 4 * 3600 * 1000, MEAL_GAP_MS: 20 * 60 * 1000 };
  var STATS = ['str', 'agi', 'int', 'vit'];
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
    tackle:      { id: 'tackle',      name: { ko: '몸통박치기', en: 'Tackle', ja: 'たいあたり' },        kind: 'physical', power: 5,  accuracy: 0.95, cooldown_ms: 1500, clip: 'attack_light', windup_ms: 450 },
    pebble_toss: { id: 'pebble_toss', name: { ko: '조약돌 던지기', en: 'Pebble Toss', ja: 'こいしなげ' }, kind: 'special',  power: 8,  accuracy: 0.95, cooldown_ms: 2200, clip: 'attack_light', windup_ms: 500 },
    rock_slam:   { id: 'rock_slam',   name: { ko: '바위 내려치기', en: 'Rock Slam', ja: 'いわたたき' },   kind: 'physical', power: 11, accuracy: 0.85, cooldown_ms: 5000, clip: 'attack_heavy', windup_ms: 800 },
    quake_stomp: { id: 'quake_stomp', name: { ko: '지진 발구르기', en: 'Quake Stomp', ja: 'じしんふみ' }, kind: 'physical', power: 9,  accuracy: 0.9,  cooldown_ms: 4000, clip: 'skill',        windup_ms: 1000 },
    prism_dart:  { id: 'prism_dart',  name: { ko: '프리즘 다트', en: 'Prism Dart', ja: 'プリズムダート' },   kind: 'special',  power: 14, accuracy: 0.9,  cooldown_ms: 3500, clip: 'skill',        windup_ms: 900 },
    harden:      { id: 'harden',      name: { ko: '단단해지기', en: 'Harden', ja: 'かたくなる' },        kind: 'guard',    power: 0,  accuracy: 1,    cooldown_ms: 7000, clip: 'guard',        windup_ms: 300, effect: { stat: 'vit', mult: 0.5, ms: 2500 } },
    glint_veil:  { id: 'glint_veil',  name: { ko: '반짝 장막', en: 'Glint Veil', ja: 'きらめくベール' },     kind: 'buff',     power: 0,  accuracy: 1,    cooldown_ms: 9000, clip: 'skill',        windup_ms: 800, effect: { stat: 'agi', mult: 1.5, ms: 4000 } },

    // The Nyamo line (assets/species/nyamo): moon-kitten moves. Dalmaru's branch hits physically, Byeolnyang's
    // with int; stage 3-4 moves are stronger but slower (longer cooldowns). Special powers tuned 2026-12-01 so the
    // two branches of every stage win 44-58 % against each other (even points, 2,000 seeds; docs/SPECIES.md 7).
    paw_swipe:       { id: 'paw_swipe',       name: { ko: '앞발 휘두르기', en: 'Paw Swipe', ja: 'まえあしひっかき' },       kind: 'physical', power: 5,  accuracy: 0.95, cooldown_ms: 1500, clip: 'attack_light', windup_ms: 450 },
    moon_spark:      { id: 'moon_spark',      name: { ko: '달빛 불꽃', en: 'Moon Spark', ja: 'ムーンスパーク' },          kind: 'special',  power: 9,  accuracy: 0.95, cooldown_ms: 2200, clip: 'attack_light', windup_ms: 500 },
    curl_up:         { id: 'curl_up',         name: { ko: '동그랗게 말기', en: 'Curl Up', ja: 'まるくなる' },         kind: 'guard',    power: 0,  accuracy: 1,    cooldown_ms: 7000, clip: 'guard',        windup_ms: 300, effect: { stat: 'vit', mult: 0.5, ms: 2500 } },
    crescent_claw:   { id: 'crescent_claw',   name: { ko: '초승달 할퀴기', en: 'Crescent Claw', ja: 'クレセントクロー' },   kind: 'physical', power: 11, accuracy: 0.85, cooldown_ms: 5000, clip: 'attack_heavy', windup_ms: 800 },
    ridge_charge:    { id: 'ridge_charge',    name: { ko: '능선 돌진', en: 'Ridge Charge', ja: 'りょうせんとっしん' },        kind: 'physical', power: 9,  accuracy: 0.9,  cooldown_ms: 4000, clip: 'skill',        windup_ms: 1000 },
    star_flicker:    { id: 'star_flicker',    name: { ko: '별빛 깜빡임', en: 'Star Flicker', ja: 'スターフリッカー' },      kind: 'special',  power: 15, accuracy: 0.9,  cooldown_ms: 3500, clip: 'skill',        windup_ms: 900 },
    dusk_step:       { id: 'dusk_step',       name: { ko: '황혼 걸음', en: 'Dusk Step', ja: 'たそがれステップ' },           kind: 'buff',     power: 0,  accuracy: 1,    cooldown_ms: 9000, clip: 'skill',        windup_ms: 800, effect: { stat: 'agi', mult: 1.5, ms: 4000 } },
    moonstone_slam:  { id: 'moonstone_slam',  name: { ko: '월장석 내려찍기', en: 'Moonstone Slam', ja: 'ムーンストーンスラム' }, kind: 'physical', power: 15, accuracy: 0.85, cooldown_ms: 6000, clip: 'attack_heavy', windup_ms: 900 },
    comet_tail:      { id: 'comet_tail',      name: { ko: '혜성 꼬리', en: 'Comet Tail', ja: 'コメットテール' },          kind: 'special',  power: 18, accuracy: 0.85, cooldown_ms: 6000, clip: 'attack_heavy', windup_ms: 850 },
    full_moon_quake: { id: 'full_moon_quake', name: { ko: '보름달 진동', en: 'Full Moon Quake', ja: 'まんげつしんどう' },   kind: 'physical', power: 20, accuracy: 0.85, cooldown_ms: 8000, clip: 'skill',        windup_ms: 1200 },
    starfall:        { id: 'starfall',        name: { ko: '별똥비', en: 'Starfall', ja: 'ながれぼしのあめ' },               kind: 'special',  power: 24, accuracy: 0.85, cooldown_ms: 8000, clip: 'skill',        windup_ms: 1200 },

    // The Porong line (assets/species/porong, a fairy mouse) and the Cogi line (assets/species/cogi, a wind-up tin
    // puppy): their partners' three moves have the numbers of Nyamo's (light physical, light special, guard), so the
    // lines differ only by their stats (docs/SPECIES.md 7).
    petal_flick:     { id: 'petal_flick',     name: { ko: '꽃잎 튕기기', en: 'Petal Flick', ja: 'はなびらはじき' },          kind: 'physical', power: 5,  accuracy: 0.95, cooldown_ms: 1500, clip: 'attack_light', windup_ms: 450 },
    rainbow_dust:    { id: 'rainbow_dust',    name: { ko: '무지개 가루', en: 'Rainbow Dust', ja: 'にじのりんぷん' },         kind: 'special',  power: 9,  accuracy: 0.95, cooldown_ms: 2200, clip: 'attack_light', windup_ms: 500 },
    wing_veil:       { id: 'wing_veil',       name: { ko: '날개 감싸기', en: 'Wing Veil', ja: 'はねのベール' },             kind: 'guard',    power: 0,  accuracy: 1,    cooldown_ms: 7000, clip: 'guard',        windup_ms: 300, effect: { stat: 'vit', mult: 0.5, ms: 2500 } },
    bolt_bump:       { id: 'bolt_bump',       name: { ko: '볼트 박치기', en: 'Bolt Bump', ja: 'ボルトずつき' },             kind: 'physical', power: 5,  accuracy: 0.95, cooldown_ms: 1500, clip: 'attack_light', windup_ms: 450 },
    gear_toss:       { id: 'gear_toss',       name: { ko: '톱니 던지기', en: 'Gear Toss', ja: 'はぐるまなげ' },             kind: 'special',  power: 9,  accuracy: 0.95, cooldown_ms: 2200, clip: 'attack_light', windup_ms: 500 },
    tin_guard:       { id: 'tin_guard',       name: { ko: '양철 방패', en: 'Tin Guard', ja: 'ブリキのたて' },               kind: 'guard',    power: 0,  accuracy: 1,    cooldown_ms: 7000, clip: 'guard',        windup_ms: 300, effect: { stat: 'vit', mult: 0.5, ms: 2500 } }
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
    var f = { id: String(form.id || ''), level: level, moves: moves, points: p, stage: form.stage | 0 };
    for (i = 0; i < stats.length; i++) {
      k = stats[i];
      f[k] = base[k] + growth[k] * (level - 1) + p[k];
    }
    f.maxHp = Math.round(base.hp + growth.hp * (level - 1) + HP_PER_VIT * p.vit);
    return f;
  }

  // --- partner: the screen form plus its line, so it can evolve in battle ------
  // The largest allocated stat; ties go to the earlier of str, agi, int, vit; null with no points.
  function dominant(points) {
    var best = null, i;
    for (i = 0; i < STATS.length; i++) {
      if ((points[STATS[i]] || 0) > (best ? points[best] : 0)) best = STATS[i];
    }
    return best;
  }

  // Battle evolutions use only what a battle knows: level, points, wins (docs/SPECIES.md 4).
  function ruleMatches(rule, f) {
    var k;
    if (f.level < rule.level) return false;
    if (rule.dominant && dominant(f.points) !== rule.dominant) return false;
    if (rule.min_points) for (k in rule.min_points) if ((f.points[k] || 0) < rule.min_points[k]) return false;
    if (rule.min_wins && f.wins < rule.min_wins) return false;
    if (rule.time_of_day || rule.min_minutes || rule.min_days) return false;
    return true;
  }

  // The form this fighter evolves into now, or null: the first matching rule decides.
  function nextForm(f) {
    if (!f.forms) return null;
    var rules = f.forms[f.id].evolves || [], i;
    for (i = 0; i < rules.length; i++) {
      if (!ruleMatches(rules[i], f)) continue;
      var to = f.forms[rules[i].to];
      return to && to.stage === f.stage + 1 && to.stage >= 3 ? to : null;
    }
    return null;
  }

  // The baby a degenerated Aimon fights as: her line's stage-1 form (id, stage 1) with her stage-2 partner form's stats
  // and moves cut down by DEGEN (a baby has no stats of its own in species.json).
  function babyForm(line, form) {
    var baby = null, i, k, base = {}, growth = {};
    for (i = 0; i < line.forms.length; i++) if ((line.forms[i].stage | 0) === 1) { baby = line.forms[i]; break; }
    if (!baby) bad('line has no baby form');
    if (!form || !form.base || !form.growth || !form.moves) bad('form');
    var keys = ['hp', 'str', 'agi', 'int', 'vit'];
    for (i = 0; i < keys.length; i++) {
      k = keys[i];
      base[k] = form.base[k] * DEGEN.STAT_MULT;
      growth[k] = form.growth[k] * DEGEN.STAT_MULT;
    }
    var moves = form.moves.slice(0, DEGEN.MOVES), dmg = false;
    for (i = 0; i < moves.length; i++) if (MOVES[moves[i]] && isDamaging(MOVES[moves[i]])) dmg = true;
    if (!dmg) moves = [form.moves.filter(function (m) { return MOVES[m] && isDamaging(MOVES[m]); })[0]];
    return { id: baby.id, stage: 1, base: base, growth: growth, moves: moves };
  }

  // line: a species.json object; formId: the form on screen (stage >= 2, normally the stage-2 partner).
  // degenerated: she fights as the baby of her line with the cut-down stats and cannot evolve in this battle.
  function partner(line, formId, level, points, wins, degenerated) {
    if (!line || !line.forms || !line.forms.length) bad('line');
    var forms = {}, i;
    for (i = 0; i < line.forms.length; i++) forms[line.forms[i].id] = line.forms[i];
    var form = forms[formId];
    if (!form) bad('form ' + formId);
    if ((form.stage | 0) < 2) bad('only a stage-2 form or later battles');
    if (wins != null && (!isNum(wins) || wins < 0)) bad('wins');
    if (degenerated) {
      var b = fighter(babyForm(line, form), level, points);
      b.wins = wins | 0;
      b.degenerated = true;
      return b;   // no forms: nextForm() is null, she cannot evolve
    }
    var f = fighter(form, level, points);
    f.forms = forms;
    f.wins = wins | 0;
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
      a: { side: 'a', f: a, hp: a.maxHp, cd: {}, buffs: {}, guardUntil: 0, next: 0, gauge: 0, evolved: 0 },
      b: { side: 'b', f: b, hp: b.maxHp, cd: {}, buffs: {}, guardUntil: 0, next: 0, gauge: 0, evolved: 0 }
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
      atk.gauge += GAUGE_DEAL * dmg / def.f.maxHp;
      def.gauge += GAUGE_TAKE * dmg / def.f.maxHp;
      // Hit reaction: actor = the one hit.
      emit(t, def.side, dmg >= 0.2 * def.f.maxHp ? 'hit_heavy' : 'hit_light', null, null, dmg,
        (crit ? 'c' : '') + (guarded ? 'g' : ''));
      if (def.hp <= 0) {
        emit(t, def.side, 'faint', null, null, null, '');
        emit(t + VICTORY_DELAY_MS, atk.side, 'victory', null, null, null, '');
        end = t + VICTORY_DELAY_MS;
        winner = atk.side;
        return;
      }
      if (sides.a.gauge >= GAUGE_FULL) evolve(sides.a, t);
      if (sides.b.gauge >= GAUGE_FULL) evolve(sides.b, t);
    }

    // Evolve in battle: evolve_out, evolve_in (the new form id in the move slot), then the new form's stats,
    // moves and speed, the hp fraction kept plus EVOLVE_HEAL. The clock pauses for both: every later action,
    // impact, cooldown and effect moves by the pause; the evolving fighter's own attack in flight is dropped.
    function evolve(st, t) {
      var to = nextForm(st.f);
      if (!to) { st.gauge = GAUGE_FULL; return; }
      var pause = EVOLVE_OUT_MS + EVOLVE_IN_MS, foe = sides[other(st.side)], k, n;
      emit(t, st.side, 'evolve_out', st.f.id, null, null, '');
      emit(t + EVOLVE_OUT_MS, st.side, 'evolve_in', to.id, null, null, '');
      st.evolved++;
      var nf = fighter(to, st.f.level, st.f.points);
      nf.forms = st.f.forms;
      nf.wins = st.f.wins;
      var frac = st.hp / st.f.maxHp;
      st.f = nf;
      st.hp = Math.min(nf.maxHp, Math.round((frac + EVOLVE_HEAL) * nf.maxHp));
      st.cd = {};
      for (n = 0; n < nf.moves.length; n++) st.cd[nf.moves[n]] = 0;
      st.buffs = {};
      st.guardUntil = 0;
      st.gauge = 0;
      st.interval = intervalMs(nf.agi);
      st.next = t + pause + Math.round(st.interval / 2);
      foe.next = Math.max(foe.next, t) + pause;
      for (k in foe.cd) if (foe.cd[k] > t) foe.cd[k] += pause;
      for (k in foe.buffs) if (foe.buffs[k].until > t) foe.buffs[k].until += pause;
      if (foe.guardUntil > t) foe.guardUntil += pause;
      for (n = impacts.length - 1; n >= 0; n--) {
        if (impacts[n].who === st.side) impacts.splice(n, 1);
        else if (impacts[n].t >= t) impacts[n].t += pause;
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
      var fa = sides.a.hp / sides.a.f.maxHp, fb = sides.b.hp / sides.b.f.maxHp;
      winner = fa > fb ? 'a' : (fb > fa ? 'b' : null);
      if (winner) emit(end, winner, 'victory', null, null, null, '');
    }

    // Stable sort by time; emit order already puts a before b at equal times.
    var idx = events.map(function (e, n) { return [e, n]; });
    idx.sort(function (x, y) { return x[0][0] - y[0][0] || x[1] - y[1]; });
    return {
      v: VERSION, seed: seed >>> 0, winner: winner, ms: end,
      hp: { a: [sides.a.hp, sides.a.f.maxHp], b: [sides.b.hp, sides.b.f.maxHp] },
      forms: { a: sides.a.f.id, b: sides.b.f.id },
      evolved: { a: sides.a.evolved, b: sides.b.evolved },   // battle evolutions each side went through (the degeneration rule)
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

  return { VERSION: VERSION, MOVES: MOVES, CLIP_MS: CLIP_MS, DEGEN: DEGEN, fighter: fighter, partner: partner,
           babyForm: babyForm, dominant: dominant,
           simulate: simulate, rating: rating };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = AimonBattle;
