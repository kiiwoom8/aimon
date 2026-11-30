// Tests for server/Battle.js. Run: node tools/battle_test.mjs  (exit 0 = all pass)
import { createRequire } from 'node:module';
import { readFileSync, existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const require = createRequire(import.meta.url);
const B = require('../server/Battle.js');
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

// Data files may sit in this checkout or (while uncommitted) in the main one.
function dataFile(rel) {
  let dir = root;
  for (let i = 0; i < 6; i++) {
    const p = path.join(dir, rel);
    if (existsSync(p)) return p;
    dir = path.dirname(dir);
  }
  throw new Error('missing ' + rel);
}
const species = JSON.parse(readFileSync(dataFile('assets/species/_template/species.json'), 'utf8'));
const clips = JSON.parse(readFileSync(dataFile('assets/species/clips.json'), 'utf8'));
const battleClips = {};
for (const c of clips.clips) if (c.category === 'battle') battleClips[c.id] = c;
const form = Object.fromEntries(species.forms.map(f => [f.id, f]));

let failed = 0;
function check(name, ok, info) {
  console.log((ok ? 'PASS ' : 'FAIL ') + name + (info ? '  ' + info : ''));
  if (!ok) failed++;
}
const pct = x => (100 * x).toFixed(1) + '%';

// 1. Determinism
{
  const a = B.fighter(form.cragmaw, 12, { str: 5 }), b = B.fighter(form.shardwing, 12, { agi: 5 });
  let ok = true;
  for (let s = 1; s <= 20; s++) {
    if (JSON.stringify(B.simulate(a, b, s)) !== JSON.stringify(B.simulate(a, b, s))) ok = false;
  }
  check('1 determinism (20 seeds)', ok);
}

// 2. Different seeds give different logs
{
  const a = B.fighter(form.cragmaw, 12), b = B.fighter(form.shardwing, 12);
  const set = new Set();
  for (let s = 1; s <= 20; s++) set.add(JSON.stringify(B.simulate(a, b, s).events));
  check('2 distinct logs >= 18 of 20', set.size >= 18, set.size + ' distinct');
}

// 3. Fairness of a mirror match
{
  let aw = 0, draws = 0;
  const N = 2000;
  for (const id of ['pebblet', 'cragmaw', 'shardwing']) {
    aw = 0; draws = 0;
    const f = B.fighter(form[id], 15, { str: 6, agi: 6, int: 6, vit: 6 });
    for (let s = 1; s <= N; s++) {
      const swap = s % 2 === 0;
      const r = swap ? B.simulate(f, f, s) : B.simulate(f, f, s);
      if (r.winner === null) draws++; else if (r.winner === 'a') aw++;
    }
    const rate = aw / N, dr = draws / N;
    check('3 fairness mirror ' + id, rate >= 0.45 && rate <= 0.55 && dr < 0.05,
      'a wins ' + pct(rate) + ', draws ' + pct(dr));
  }
}

// 4. Level matters
{
  let w = 0;
  const hi = B.fighter(form.cragmaw, 20), lo = B.fighter(form.cragmaw, 10);
  for (let s = 1; s <= 1000; s++) {
    const r = s % 2 ? B.simulate(hi, lo, s) : B.simulate(lo, hi, s);
    if (r.winner === (s % 2 ? 'a' : 'b')) w++;
  }
  check('4 level 20 beats level 10 >= 85%', w / 1000 >= 0.85, pct(w / 1000));
}

// 5. Stat allocation matters but is not absolute
{
  let w = 0;
  const foc = B.fighter(form.cragmaw, 15, { str: 42 });
  const even = B.fighter(form.cragmaw, 15, { str: 10, agi: 11, int: 10, vit: 11 });
  for (let s = 1; s <= 1000; s++) {
    const r = s % 2 ? B.simulate(foc, even, s) : B.simulate(even, foc, s);
    if (r.winner === (s % 2 ? 'a' : 'b')) w++;
  }
  check('5 str-focus beats even spread 50..80%', w / 1000 >= 0.5 && w / 1000 <= 0.8, pct(w / 1000));
}

// 6. Sanity of every match
{
  let ok = true, why = '';
  const ids = Object.keys(form);
  for (const x of ids) for (const y of ids) {
    const a = B.fighter(form[x], 15, { str: 5, vit: 3 }), b = B.fighter(form[y], 14, { agi: 4, int: 4 });
    for (let s = 1; s <= 100; s++) {
      const r = B.simulate(a, b, s);
      if (r.ms > 91000) { ok = false; why = 'ms ' + r.ms; }
      for (const side of ['a', 'b']) {
        const [h, m] = r.hp[side];
        if (h < 0 || h > m) { ok = false; why = 'hp ' + h + '/' + m; }
      }
      let last = -1;
      for (const e of r.events) {
        if (!battleClips[e[2]]) { ok = false; why = 'clip ' + e[2]; }
        if (e[0] < last) { ok = false; why = 'unsorted'; }
        last = e[0];
      }
    }
  }
  for (const m of Object.values(B.MOVES)) {
    const c = battleClips[m.clip];
    if (!c) { ok = false; why = 'move clip ' + m.id; continue; }
    if (m.windup_ms < c.ms[0] || m.windup_ms > c.ms[1] || m.windup_ms < 66) { ok = false; why = 'windup ' + m.id; }
    if (!(m.accuracy > 0 && m.accuracy <= 1)) { ok = false; why = 'accuracy ' + m.id; }
  }
  check('6 matches end, hp in range, clips valid, windups inside clip range', ok, why);
}

// 7. Result size. A forced 90 s stall (two huge-hp fighters) needs ~45 chars per event
// and ~230 events, so it cannot fit 6000 characters: it is reported, and the server
// should cap max_ms (60 s ~ 6.7k). What is asserted: every natural match (<= 50 s)
// fits, and a stall capped at 40 s fits.
{
  let worst = 0;
  for (const x of Object.keys(form)) {
    const f = B.fighter(form[x], 15, { str: 5, vit: 5 });
    for (let s = 1; s <= 300; s++) worst = Math.max(worst, JSON.stringify(B.simulate(f, f, s)).length);
  }
  check('7 natural matches < 6000 chars', worst < 6000, 'worst ' + worst + ' chars');
  const tank = B.fighter(form.cragmaw, 15, { vit: 4000 });
  const r90 = B.simulate(tank, tank, 7);
  const r40 = B.simulate(tank, tank, 7, { max_ms: 40000 });
  const l90 = JSON.stringify(r90).length, l40 = JSON.stringify(r40).length;
  check('7 stalled 40 s match < 6000 chars', l40 < 6000 && r40.ms >= 40000, l40 + ' chars');
  console.log('  info: forced 90 s stall = ' + l90 + ' chars, ' + r90.events.length + ' events (over 6000; cap max_ms server-side)');
}

// 8. Elo
{
  const r = B.rating(1000, 1000, 1);
  check('8 rating(1000,1000,1) = 1016/984', r.a === 1016 && r.b === 984, JSON.stringify(r));
}

// 9. Validation
{
  const thr = fn => { try { fn(); return false; } catch (e) { return /^invalid_argument/.test(e.message); } };
  check('9 level 0 throws', thr(() => B.fighter(form.cragmaw, 0)));
  check('9 negative points throws', thr(() => B.fighter(form.cragmaw, 5, { str: -1 })));
  check('9 form without base/growth throws', thr(() => B.fighter({ moves: ['tackle'] }, 5)));
  check('9 form without damaging move throws', thr(() => B.fighter({ base: form.cragmaw.base, growth: form.cragmaw.growth, moves: ['harden'] }, 5)));
}

// 10. Branch matrix (informational)
{
  const ids = Object.keys(form);
  console.log('10 win rate of row vs column, level 15, 200 seeds (row is side a half the time)');
  console.log('            ' + ids.map(i => i.padStart(10)).join(''));
  for (const x of ids) {
    let line = x.padEnd(12);
    for (const y of ids) {
      const fa = B.fighter(form[x], 15), fb = B.fighter(form[y], 15);
      let w = 0, d = 0;
      for (let s = 1; s <= 200; s++) {
        const swap = s % 2 === 0;
        const r = swap ? B.simulate(fb, fa, s) : B.simulate(fa, fb, s);
        if (r.winner === null) d++;
        else if (r.winner === (swap ? 'b' : 'a')) w++;
      }
      line += pct((w + d / 2) / 200).padStart(10);
    }
    console.log(line);
  }
}

console.log(failed ? failed + ' check(s) FAILED' : 'all checks passed');
process.exit(failed ? 1 : 0);
