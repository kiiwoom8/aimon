// Offline simulation of the relay's client rules (docs/SERVER.md "Relay", tailmon_presence.c, TailmonService.java)
// against the real server code (server/Code.js, run in memory as in presence_test.mjs): two devices, a web page,
// random latencies, lost and late relay messages, failed and lost server calls, parking. The rule under test is the
// owner's: she is NEVER on two screens. After every event at most one device shows her (a parked device on its dark
// screen does not count, as in the clients); after a quiet minute exactly the server's owner shows her, and a relay
// that works makes the hand-over faster than the server alone.
//
//     node tools/relay_rules_test.mjs [runs]       (SEED=n runs one seed, ONLY=relay|norelay one mode, TRACE=n prints its events)
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const data = new Map(), cache = new Map();
let clock = 1_800_000_000_000;
const props = {
  getProperty: k => data.get(k) ?? null, setProperty: (k, v) => { data.set(k, v); },
  setProperties: b => Object.entries(b).forEach(([k, v]) => data.set(k, v)), deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()]
};
class FakeDate extends Date { static now() { return clock; } }
const env = vm.createContext({
  Date: FakeDate,
  PropertiesService: { getScriptProperties: () => props },
  LockService: { getScriptLock: () => ({ tryLock: () => true, releaseLock() {} }) },
  CacheService: { getScriptCache: () => ({
    get: k => cache.get(k) ?? null, put: (k, v) => cache.set(k, v), remove: k => cache.delete(k),
    getAll: keys => Object.fromEntries(keys.filter(k => cache.has(k)).map(k => [k, cache.get(k)])),
    putAll: values => Object.entries(values).forEach(([k, v]) => cache.set(k, v))
  }) },
  Utilities: {
    DigestAlgorithm: { SHA_256: 'sha256' }, Charset: { UTF_8: 'utf8' },
    computeDigest: (algo, text) => [...createHash(algo).update(text).digest()],
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {},
    getUuid: () => crypto.randomUUID()
  },
  crypto: globalThis.crypto
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);
const J = x => JSON.parse(JSON.stringify(x));
const BASE = 1_800_000_000_000;
const HOLD = 15000, PENDING = 10000, MARGIN = 30000;

function mkRng(seed) { let s = seed >>> 0; return () => (s = (Math.imul(s, 1664525) + 1013904223) >>> 0) / 2 ** 32; }

function run(seed, relayWorks, clean = false) {
  data.clear(); cache.clear(); clock = BASE;
  const account = 'acct-sim';
  env.write_('a:' + account, { email: 'k@example.com', devs: {
    'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
  const rnd = mkRng(seed), between = (a, b) => a + (b - a) * rnd();
  const me = { 'pc:1': { account, device: 'pc:1', kind: 'pc', name: 'PC' },
               'android:1': { account, device: 'android:1', kind: 'android', name: 'Phone' } };
  const queue = []; let T = 0, nq = 0;
  const at = (dt, fn) => { queue.push({ t: T + Math.max(0, dt), n: nq++, fn }); };
  const server = (dev, fn, ...args) => {   // both devices run (a summon to a device that is off is refused)
    clock = BASE + T; cache.set('l:pc:1', String(clock)); cache.set('l:android:1', String(clock));
    return J(env.API_[fn](me[dev], ...args));
  };
  const showedAt = {};
  let inUse = 'pc:1';   // the user is at one device at a time: only that one takes a free pet

  // ---- the relay: a few ms to a few hundred; sometimes lost or late
  function relay(from, m) {
    const k = Math.random().toString(16).slice(2);
    if (!relayWorks) return '';
    m = { ...m, by: from, k, at: T };
    if (!clean && rnd() < 0.1) return k;               // lost
    const delay = !clean && rnd() < 0.1 ? between(2000, 8000) : between(40, 300);
    for (const d of Object.values(devs)) if (d.id !== from) at(delay, () => d.onRelay(m));
    return k;
  }

  // ---- a server call: lat/2 to the server, lat back; may be lost before or after the server did it
  function call(d, fn, args, done) {
    const lat = between(1200, 1700), mode = clean || T < 20000 ? 1 : rnd();   // the start is reliable: she is first the PC's
    if (mode < 0.07) { at(lat, () => done(null)); return; }                       // lost: the server never saw it
    at(lat / 2, () => {
      let doc = null;
      try { doc = server(d.id, fn, ...args); } catch (e) { doc = null; }          // refused
      if (doc) pushToAll(doc);
      if (mode < 0.12) { at(lat / 2, () => done(null)); return; }                 // done, answer lost
      const sentAt = T - lat / 2;
      at(lat / 2, () => done(doc, sentAt));
    });
  }
  function pushToAll(doc) {   // each device's long poll hears the change ~0.2-0.9 s later (Apps Script wait)
    for (const d of Object.values(devs)) { const sentAt = T; at(between(200, 900), () => d.apply(doc, 'get', sentAt)); }
  }

  class Device {
    constructor(id) {
      this.id = id; this.shown = false; this.owner = false; this.parked = false; this.seq = 0; this.docNow = 0;
      this.knownDev = ''; this.knownFree = false; this.prov = false; this.provBase = 0; this.provFrom = '';
      this.pendingUntil = 0; this.holdUntil = 0; this.holdTo = ''; this.validUntil = 0; this.releaseDue = false;
      this.got = false; this.seen = new Set(); this.cancelled = new Set(); this.sumK = ''; this.holdRe = ''; this.renewBusy = false; this.hasDoc = false;
    }
    get dark() { return this.parked && this.owner; }
    show() { if (!this.shown) { this.shown = true; showedAt[this.id] = T; } }
    hide() { this.shown = false; }
    holdActive() { if (!this.holdUntil) return false; if (T >= this.holdUntil) { this.holdUntil = 0; return false; } return true; }
    releaseIfDue() { if (this.releaseDue && !this.shown) { this.releaseDue = false; call(this, 'release', [], d => { if (d) this.apply(d, 'answer', T); else this.releaseDue = true; }); } }
    send(fn, args, done) { call(this, fn, args, (d, sentAt) => { if (d) this.apply(d, 'answer', sentAt); if (done) done(d); }); }

    apply(doc, kind, sentAt) {
      const ownerMe = doc.owner === this.id, fromMe = doc.from === this.id;
      const free = !doc.owner || doc.parked || doc.lease <= doc.now;
      const pending = T < this.pendingUntil;
      if (doc.now < this.docNow) return;
      if (this.prov && T >= this.pendingUntil) this.prov = false;
      if (this.prov && kind === 'get' && !ownerMe && (doc.seq < this.provBase || (doc.seq === this.provBase && !free))) return;
      this.docNow = doc.now; this.got = true; this.hasDoc = true;
      if (ownerMe) { this.knownDev = doc.from && !doc.clear ? doc.from : ''; this.knownFree = false; }
      else { this.knownDev = doc.owner || ''; this.knownFree = free; }
      this.seq = doc.seq;
      this.releaseDue = fromMe && !doc.released && !ownerMe;
      if (ownerMe) {
        this.owner = true;
        if (doc.parked || this.parked) {
          if (doc.parked || kind !== 'claim') { this.parked = true; return; }
          this.parked = false;
        }
        const left = doc.lease - doc.now - MARGIN;
        if (left > 0) this.validUntil = sentAt + left;
        if (this.prov && doc.seq > this.provBase) {
          if (doc.clear) this.prov = false;
          else if (this.shown && doc.from && doc.from !== this.provFrom) { this.prov = false; this.pendingUntil = T; this.hide(); return; }
        }
        if (doc.clear && T < this.validUntil && !this.shown && !this.holdActive()) this.show();
        return;
      }
      this.owner = false; this.parked = false; this.holdUntil = 0;
      if (this.shown && !(pending && free)) { this.prov = false; this.pendingUntil = T; this.hide(); }
      this.releaseIfDue();
      if (pending && free) return;
      // in use (always, in this model): a free pet (nobody's, parked, lapsed) is taken now, shown ahead of the claim
      if (free && inUse === this.id && !this.holdActive()) { this.showAhead(); this.send('claim', [doc.parked ? 'wake' : 'lease', '']); }
    }
    showAhead() { this.pendingUntil = T + PENDING; if (!this.shown) this.show(); }

    onRelay(m) {
      if (m.t === 'update') { this.updates = (this.updates || 0) + 1; return; }   // the release watcher's broadcast: no `by`, no `k`; only an update check, never presence
      if (!this.got || m.by === this.id || T - m.at > 30000) return;
      const id = m.by + '/' + m.k; if (this.seen.has(id)) return; this.seen.add(id);
      if (m.t === 'summon') {
        if (!this.owner || !this.shown || !m.to || m.to === this.id || m.seq < this.seq) return;
        this.holdUntil = T + HOLD; this.holdTo = m.to; this.holdRe = m.k; this.pendingUntil = T; this.prov = false;
        this.hide(); relay(this.id, { t: 'gone', to: m.to, re: m.k, seq: this.seq });
        at(HOLD + 300, () => { if (this.holdUntil && !this.holdActive()) this.get(); });
      } else if (m.t === 'gone') {
        const fromKnown = this.knownDev && this.knownDev === m.by, freeKnown = !this.owner && this.knownFree;
        if (this.shown || m.seq < this.seq - (this.owner ? 1 : 0) || !(fromKnown || freeKnown)) return;
        if (m.parked) {
          if (this.owner || inUse !== this.id) return;
          this.relayShow(m.by); this.send('claim', ['wake', '']);
        } else if (m.to === this.id && !this.cancelled.has(m.re)) this.relayShow(m.by);
      } else if (m.t === 'cancel') {
        if (this.holdUntil && (m.re ? m.re === this.holdRe : m.to === this.holdTo)) { this.holdUntil = 0; if (this.owner && !this.parked) this.send('renew', [this.seq, '', 0]); }
      }
    }
    relayShow(from) {
      if (this.shown) return;
      this.prov = true; this.provBase = this.seq; this.provFrom = from; this.pendingUntil = T + PENDING; this.holdUntil = 0; this.show();
    }
    get() { call(this, 'presence', [], (d, s) => { if (d) this.apply(d, 'get', s); }); }
    summonHere() {                       // the tray / orb: target-initiated
      if (this.shown) return;
      inUse = this.id;
      this.holdUntil = 0;
      this.sumK = relay(this.id, { t: 'summon', to: this.id, seq: this.seq });
      call(this, 'summon', [this.id], d => {
        if (d) { this.apply(d, 'answer', T); return; }
        this.cancelled.add(this.sumK);
        relay(this.id, { t: 'cancel', to: this.id, re: this.sumK, seq: this.seq });
        if (this.prov && !this.owner && this.shown) { this.prov = false; this.pendingUntil = T; this.hide(); }
      });
    }
    park() {
      if (!(this.owner && !this.parked && this.shown)) return;
      inUse = this.id === 'pc:1' ? 'android:1' : 'pc:1';   // the user goes to the other device
      this.parked = true; this.validUntil = 0; this.pendingUntil = T;
      this.send('park', ['', 0]);
      relay(this.id, { t: 'gone', parked: true, seq: this.seq });
    }
    tick() {   // the 3 s timer: renew, fail closed
      // every 30 s, early when the confirmed time runs short; a lost renew is tried again after 5 s (as the clients do)
      if (this.owner && !this.parked && !this.renewBusy && (this.lastRenew === undefined || T - this.lastRenew >= 30000 ||
          (this.validUntil - T < 20000 && T - this.lastRenew >= 5000))) {
        this.renewBusy = true; this.lastRenew = T;
        this.send('renew', [this.seq, '', 0], d => { this.renewBusy = false; if (!d) this.lastRenew = T - 25000; });
      }
      if (this.shown && T >= this.pendingUntil && !this.dark && (!this.owner || T >= this.validUntil)) { this.prov = false; this.hide(); }
      if (this.holdUntil && !this.holdActive()) this.get();
      if (!this.owner && this.shown === false && this.hasDoc) this.releaseIfDue();
    }
  }
  const devs = { 'pc:1': new Device('pc:1'), 'android:1': new Device('android:1') };

  // ---- the run: the PC holds her, then random summons (by a device or by the web page), parks, and quiet
  const pc = devs['pc:1'], ph = devs['android:1'];
  pc.get();
  at(500, () => ph.get());
  const quiet = 60000, events = clean ? 0 : 14;
  let when = 20000;
  if (clean) at(20000, () => ph.summonHere());
  for (let i = 0; i < events; i++) {
    when += between(8000, 50000);
    const kind = rnd(), tgt = rnd() < 0.5 ? pc : ph;
    if (kind < 0.45) at(when - T, () => tgt.summonHere());
    else if (kind < 0.75) at(when - T, () => {   // the web page: the server first, then the relay
      const lat = between(1200, 1700);
      inUse = tgt.id;
      at(lat / 2, () => {
        let doc = null;
        try { doc = server(tgt.id, 'summon', tgt.id); } catch (e) { doc = null; }
        if (doc) pushToAll(doc);
        at(lat / 2, () => { if (doc) relay('web', { t: 'summon', to: tgt.id, seq: doc.seq }); });
      });
    });
    else at(when - T, () => { for (const d of [pc, ph]) d.park(); });
  }
  // the release watcher (web/relay.py) broadcasts {t: 'update'} to every live channel now and then: it must change nothing here
  for (let i = 0; i < 6; i++) at(between(5000, when), () => { for (const d of Object.values(devs)) d.onRelay({ t: 'update', os: i % 2 ? 'pc' : 'android', v: i + 1, at: T }); });
  const end = when + quiet;
  for (let g = 30000; g < end - 15000; g += 30000) for (const d of [pc, ph]) at(g, () => d.get());
  for (let t = 3000; t < end + 20000; t += 3000) at(t, () => { for (const d of Object.values(devs)) d.tick(); });
  // run the queue (events were scheduled relative to T = 0)
  let violations = 0;
  while (queue.length) {
    queue.sort((a, b) => a.t - b.t || a.n - b.n);
    const e = queue.shift(); T = e.t; e.fn();
    if (process.env.TRACE && String(process.env.TRACE) === String(seed)) console.log(Math.round(T), Object.values(devs).map(d => d.id + ':' + (d.shown ? 'SHOWN' : '-') + (d.owner ? 'o' : '') + (d.parked ? 'p' : '') + (d.prov ? 'v' : '')).join(' '), JSON.stringify(J(env.API_.presence(me['pc:1']))).slice(0, 0), e.fn.toString().slice(0, 70).replace(/\s+/g, ' '));
    const visible = Object.values(devs).filter(d => d.shown && !d.dark);
    if (visible.length > 1) { violations++; assert.fail('seed ' + seed + (relayWorks ? '' : ' (no relay)') + ': on two screens at ' + T + ' ms'); }
  }
  // liveness: a quiet minute after the last event, the server's owner (not parked) shows her and the other does not
  const doc = J(env.API_.presence(me['pc:1']));
  const owner = devs[doc.owner];
  if (owner && !doc.parked && !owner.parked) assert.ok(owner.shown, 'seed ' + seed + ': the owner ' + doc.owner + ' does not show her after a quiet minute');
  for (const d of Object.values(devs)) if (d.id !== doc.owner) assert.ok(!d.shown || d.dark, 'seed ' + seed + ': ' + d.id + ' still shows her');
  return clean ? (showedAt['android:1'] || 0) - 20000 : violations;
}

// hand-over speed: one summon of the phone's, no losses, the PC showing her
function timing(relayWorks) {
  let total = 0;
  for (let seed = 1; seed <= 40; seed++) total += run(seed, relayWorks, true);
  return Math.round(total / 40);
}

const runs = Number(process.argv[2]) || 300;
let failed = 0;
for (let seed = Number(process.env.SEED) || 1; seed <= (process.env.SEED ? Number(process.env.SEED) : runs); seed++) {
  for (const relayWorks of process.env.ONLY ? [process.env.ONLY === 'relay'] : [true, false]) {
    try { run(seed, relayWorks); } catch (e) { failed++; console.log('FAIL', e.message.split('\n')[0]); if (failed > 40) process.exit(1); }
  }
}
console.log('rules simulation: ' + runs + ' seeds x (relay, no relay)' + (failed ? ', ' + failed + ' FAILED' : ', never on two screens, the owner shows her after a quiet minute'));
console.log('typical hand-over, model: about ' + timing(true) + ' ms with the relay, about ' + timing(false) + ' ms through the server alone');
process.exit(failed ? 1 : 0);
