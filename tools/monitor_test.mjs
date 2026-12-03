// monitor_test.mjs - the alert logic of server-monitor/Code.js (step_), offline: a state change mails once, a short
// failure does not, flapping is rate-limited, an unknown probe never alerts, a late mail still reports the final state.
import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';

const ctx = vm.createContext({ console });
vm.runInContext(fs.readFileSync(new URL('../server-monitor/Code.js', import.meta.url), 'utf8'), ctx);
const { step_, mailText_, CFG } = ctx;
const cfg = Object.assign({}, CFG);
const MIN = 60000;
const all = (o) => Object.assign({ api: true, web: true, relay: true, backup: true }, o);

let s = null, t = 1e12, mails = 0;
function run(p, dt = 5 * MIN) {
  t += dt;
  const r = step_(s, all(p), t, cfg);
  s = r.state;
  if (r.mail) mails++;
  return r.mail;
}

assert.equal(run({}), null, 'all up: nothing');
assert.equal(run({ api: false }), null, 'one failed run is not an outage');
let m = run({ api: false });
assert.equal(JSON.stringify(m.changes), JSON.stringify([{ name: 'api', to: 'down' }]), 'second failed run: one mail');
assert.equal(run({ api: false }), null, 'still down: no repeat');
assert.equal(run({ api: false }, 60 * MIN), null, 'still down an hour later: still no repeat');
m = run({});
assert.equal(JSON.stringify(m.changes), JSON.stringify([{ name: 'api', to: 'up' }]), 'recovered: one mail (the gap has passed)');
assert.equal(run({}), null);

// unknown (null) never alerts and never recovers
s = null; mails = 0;
for (let i = 0; i < 6; i++) assert.equal(run({ backup: null }), null);
// flapping: a mail at most every 30 minutes; the late mail names the state at that time
s = null; mails = 0;
run({}); run({ relay: false }); m = run({ relay: false });
assert.ok(m && m.changes[0].to === 'down');
run({}, 5 * MIN);                       // up again 5 min later: change waits for the gap
assert.equal(mails, 1);
for (let i = 0; i < 4; i++) run({}, 5 * MIN);
assert.equal(mails, 1, 'inside the gap');
m = run({}, 10 * MIN);
assert.equal(JSON.stringify(m.changes), JSON.stringify([{ name: 'relay', to: 'up' }]), 'the recovery is mailed once the gap is over');
// a daily cap
s = null; mails = 0; t += 2 * 86400000;
for (let i = 0; i < 40; i++) { run({ web: false }, 31 * MIN); run({ web: false }, 31 * MIN); run({}, 31 * MIN); }
assert.ok(mails <= cfg.MAX_MAILS_PER_DAY * 3, 'mails stay capped per day: ' + mails);
// the text
const txt = mailText_([{ name: 'backup', to: 'down' }], cfg, { c: { backup: { down: true } } });
assert.match(txt.subject, /백업 중단/);
assert.match(txt.body, /status\.html/);
console.log('monitor ok, mails', mails);
