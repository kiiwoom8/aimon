// Offline simulation of the relay's client rules (docs/SERVER.md "Relay", tailmon_presence.c, TailmonService.java)
// against the real server code (server/Code.js, run in memory as in presence_test.mjs): two devices, a web page,
// random latencies, lost and late relay messages, failed and lost server calls, parking, and windows with no network
// (the clients' offline rule: nothing is drawn without the server's word, a shown holder hides 3 s into a loss, no
// summon while offline). The devices mirror the shipped clients: a device draws her ONLY on a server document that
// says owner = me, clear, not parked, ownAt > 0 and a valid lease (no showAhead, a relay `gone` never draws: it only
// makes the holder leave early and triggers a wake claim for a parked holder). The rule under test is the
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
const HOLD = 15000, MARGIN = 30000;
// latencies [min, max] ms: the VM (measured: ~45 ms round trip, a call 60-200 ms, long-poll push 20-100 ms, relay 20-100 ms);
// APPS=1 uses Apps Script's (a call 1200-1700 ms, push 200-900 ms, relay 40-300 ms)
const LAT = process.env.APPS ? { call: [1200, 1700], push: [200, 900], relay: [40, 300] } : { call: [60, 200], push: [20, 100], relay: [20, 100] };
const ownAt_ = d => d.ownAt === undefined ? Number(d.credAt) || 0 : Number(d.ownAt) || 0;   // server/Code.js ownAt_

function mkRng(seed) { let s = seed >>> 0; return () => (s = (Math.imul(s, 1664525) + 1013904223) >>> 0) / 2 ** 32; }

function run(seed, relayWorks, clean = false, scen = null) {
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
    if (!relayWorks || (devs[from] && devs[from].offline)) return '';
    m = { ...m, by: from, k, at: T };
    if (!clean && rnd() < 0.1) return k;               // lost
    const delay = !clean && rnd() < 0.1 ? between(2000, 8000) : between(...LAT.relay);
    for (const d of Object.values(devs)) if (d.id !== from) at(delay, () => { if (!d.offline) d.onRelay(m); });
    return k;
  }

  // ---- a server call: lat/2 to the server, lat back; may be lost before or after the server did it
  function call(d, fn, args, done) {
    const lat = between(...LAT.call), mode = clean || T < 20000 ? 1 : rnd();   // the start is reliable: she is first the PC's
    if (d.offline) { at(lat, () => done(null)); return; }                          // no network: nothing leaves, nothing comes back
    if (mode < 0.07) { at(lat, () => done(null)); return; }                       // lost: the server never saw it
    at(lat / 2, () => {
      let doc = null;
      try { doc = server(d.id, fn, ...args); } catch (e) { doc = null; }          // refused
      if (doc) pushToAll(doc);
      if (mode < 0.12) { at(lat / 2, () => done(null)); return; }                 // done, answer lost
      const sentAt = T - lat / 2;
      at(lat / 2, () => done(d.offline ? null : doc, sentAt));
    });
  }
  function pushToAll(doc) {   // each device's long poll hears the change ~0.2-0.9 s later (Apps Script wait)
    for (const d of Object.values(devs)) { const sentAt = T; at(between(...LAT.push), () => { if (!d.offline) d.apply(doc, 'get', sentAt); }); }
  }

  class Device {
    constructor(id) {
      this.id = id; this.shown = false; this.owner = false; this.parked = false; this.seq = 0; this.docNow = 0;
      this.knownDev = ''; this.knownFree = false; this.offline = false; this.renewedSeq = -1;
      this.holdUntil = 0; this.holdTo = ''; this.validUntil = 0; this.releaseDue = false;
      this.got = false; this.seen = new Set(); this.sumK = ''; this.holdRe = ''; this.renewBusy = false; this.hasDoc = false;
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
      if (doc.now < this.docNow) return;
      this.docNow = doc.now; this.got = true; this.hasDoc = true;
      if (ownerMe) { this.knownDev = doc.from && !doc.clear ? doc.from : ''; this.knownFree = false; }
      else { this.knownDev = doc.owner || ''; this.knownFree = free; }
      this.seq = doc.seq;
      this.releaseDue = fromMe && !doc.released && !ownerMe;
      if (ownerMe) {
        this.owner = true;
        if (doc.parked) { this.parked = true; return; }
        if (this.parked) return;   // a dark copy stays hidden until this device is in use again (wakeUp)
        const left = doc.lease - doc.now - MARGIN;
        if (left > 0) this.validUntil = sentAt + left;
        // she shows only on the server's own grant: clear, not parked, ownAt > 0, lease valid. Handed over and never
        // taken (ownAt 0): renew first, once per seq, and show on the answer
        if (doc.clear && T < this.validUntil && !this.shown && !this.holdActive()) {
          if (ownAt_(doc) > 0) this.show();
          else if (this.renewedSeq !== doc.seq) {
            this.renewedSeq = doc.seq;
            this.send('renew', [doc.seq, '', 0], d => { if (!d) this.renewedSeq = -1; });
          }
        }
        return;
      }
      this.owner = false; this.parked = false; this.holdUntil = 0;
      if (this.shown) this.hide();
      this.releaseIfDue();
      // in use (always, in this model): a free pet (nobody's, parked, lapsed) is claimed now; she shows on the answer
      if (free && inUse === this.id && !this.holdActive() && !this.offline) this.send('claim', [doc.parked ? 'wake' : 'lease', '']);
    }
    wakeUp() {   // this device is in use again: a dark parked copy is hidden at once and claimed first (shown on the answer)
      if (!this.parked || this.offline) return;
      this.parked = false; this.hide(); this.validUntil = 0;
      this.send('claim', ['wake', '']);
    }
    goOffline() {
      this.offline = true;
      at(3000, () => { if (this.offline && this.shown) this.hide(); });   // the holder walks off 3 s into the loss (the lease and doc stay)
    }
    goOnline() {
      this.offline = false;
      this.get();
      if (this.owner && !this.parked && !this.shown) this.send('renew', [this.seq, '', 0]);   // the reconnect renews her back
    }

    onRelay(m) {
      if (m.t === 'update') { this.updates = (this.updates || 0) + 1; return; }   // the release watcher's broadcast: no `by`, no `k`; only an update check, never presence
      if (!this.got || m.by === this.id || T - m.at > 30000) return;
      const id = m.by + '/' + m.k; if (this.seen.has(id)) return; this.seen.add(id);
      if (m.t === 'summon') {
        if (!this.owner || !this.shown || !m.to || m.to === this.id || m.seq < this.seq) return;
        this.holdUntil = T + HOLD; this.holdTo = m.to; this.holdRe = m.k;
        this.hide(); relay(this.id, { t: 'gone', to: m.to, re: m.k, seq: this.seq });
        at(HOLD + 300, () => { if (this.holdUntil && !this.holdActive()) this.get(); });
      } else if (m.t === 'gone') {
        const fromKnown = this.knownDev && this.knownDev === m.by, freeKnown = !this.owner && this.knownFree;
        if (this.shown || m.seq < this.seq - (this.owner ? 1 : 0) || !(fromKnown || freeKnown)) return;
        // claim only: a parked holder's gone makes this device claim her, and she shows on the claim's answer; a gone
        // addressed to this device draws nothing (only the server's clear does)
        if (m.parked) {
          if (this.owner || inUse !== this.id) return;
          this.send('claim', ['wake', '']);
        }
      } else if (m.t === 'cancel') {
        if (this.holdUntil && (m.re ? m.re === this.holdRe : m.to === this.holdTo)) { this.holdUntil = 0; if (this.owner && !this.parked) this.send('renew', [this.seq, '', 0]); }
      }
    }
    get() { call(this, 'presence', [], (d, s) => { if (d) this.apply(d, 'get', s); }); }
    summonHere() {                       // the tray / orb: target-initiated
      if (this.offline) return;   // no summon without a network
      if (this.dark) { inUse = this.id; this.wakeUp(); return; }
      if (this.shown) return;
      inUse = this.id;
      this.holdUntil = 0;
      this.sumK = relay(this.id, { t: 'summon', to: this.id, seq: this.seq });
      call(this, 'summon', [this.id], d => {
        if (d) { this.apply(d, 'answer', T); return; }
        relay(this.id, { t: 'cancel', to: this.id, re: this.sumK, seq: this.seq });
      });
    }
    park() {
      if (!(this.owner && !this.parked && this.shown)) return;
      inUse = this.id === 'pc:1' ? 'android:1' : 'pc:1';   // the user goes to the other device
      this.parked = true; this.validUntil = 0;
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
      if (this.shown && !this.dark && (!this.owner || T >= this.validUntil)) this.hide();
      if (this.holdUntil && !this.holdActive()) this.get();
      if (!this.owner && this.shown === false && this.hasDoc) this.releaseIfDue();
    }
  }
  const devs = { 'pc:1': new Device('pc:1'), 'android:1': new Device('android:1') };

  // ---- the run: the PC holds her, then random summons (by a device or by the web page), parks, and quiet
  const pc = devs['pc:1'], ph = devs['android:1'];
  pc.get();
  at(500, () => ph.get());
  const quiet = 60000, events = clean || scen ? 0 : 14;
  let when = 20000;
  if (clean && !scen) at(20000, () => ph.summonHere());
  // deterministic overlapping transfer (scen = { gap, swap }): A shows her, B summons her, then A summons her back `gap` ms
  // later, while the server still waits for A's release; the visible count is checked after every event
  // grant check (scen.inject): while the PC shows her the phone is fed a document that names it owner but is no grant:
  // never drawn (not clear / ownAt 0 / parked); ownAt 0 renews once for that seq and still draws nothing before the answer
  if (scen && scen.inject) at(20000, () => {
    assert.ok(pc.shown, 'inject: the PC does not show her');
    const base = J(env.API_.presence(me['pc:1']));
    const doc = { ...base, owner: 'android:1', kind: 'android', seq: base.seq + 1, now: base.now + 1, ownAt: 1, parked: false, clear: true, from: 'pc:1' };
    Object.assign(doc, scen.inject.doc);
    ph.apply(doc, 'get', T);
    assert.ok(!ph.shown, 'inject ' + scen.inject.name + ': the phone drew her without the server\'s grant');
    if (scen.inject.renews) assert.equal(ph.renewedSeq, doc.seq, 'inject ' + scen.inject.name + ': no renew for the ownAt 0 grant');
    else assert.equal(ph.renewedSeq, -1, 'inject ' + scen.inject.name + ': renewed though it is no clear grant');
    ph.apply({ ...doc, now: doc.now + 1 }, 'get', T);   // the same seq again: still nothing drawn, still one renew
    assert.ok(!ph.shown, 'inject ' + scen.inject.name + ': drawn on the second document');
  });
  if (scen && !scen.inject) {
    const [A, B] = scen.swap ? [ph, pc] : [pc, ph];
    if (scen.swap) at(20000, () => ph.summonHere());   // first settle her on the phone, so A is the phone
    const t0 = scen.swap ? 45000 : 20000;
    let go = false;   // a lossy seed may not have settled her on A: then there is no overlap to test (the clean run always has)
    at(t0, () => { go = A.shown; if (clean) assert.ok(go, 'scenario: A does not show her before the overlap'); if (go) B.summonHere(); });
    at(t0 + scen.gap, () => { if (go) A.summonHere(); });
    when = t0 + scen.gap;
  }
  if (scen && scen.inject) when = 20000;
  for (let i = 0; i < events; i++) {
    when += between(8000, 50000);
    const kind = rnd(), tgt = rnd() < 0.5 ? pc : ph;
    if (kind < 0.45) at(when - T, () => tgt.summonHere());
    else if (kind < 0.75) at(when - T, () => {   // the web page: the server first, then the relay
      const lat = between(...LAT.call);
      inUse = tgt.id; tgt.wakeUp();
      at(lat / 2, () => {
        let doc = null;
        try { doc = server(tgt === pc ? 'android:1' : 'pc:1', 'summon', tgt.id); } catch (e) { doc = null; }   // the web page is no device: another device is the caller, so ownAt stays 0 until tgt itself asks
        if (doc) pushToAll(doc);
        at(lat / 2, () => { if (doc) relay('web', { t: 'summon', to: tgt.id, seq: doc.seq }); });
      });
    });
    else at(when - T, () => { for (const d of [pc, ph]) d.park(); });
  }
  // no-network windows (not in the hand-over timing run): a device loses its network for 6-25 s, a few times, all over before the quiet minute
  if (!clean) for (let i = 0, n = Math.floor(between(1, 4)); i < n; i++) {
    const d = rnd() < 0.5 ? pc : ph, start = between(25000, Math.max(30000, when - 30000)), len = between(6000, 25000);
    if (d.offlineUntil && start < d.offlineUntil) continue;
    d.offlineUntil = start + len;
    at(start, () => d.goOffline());
    at(start + len, () => d.goOnline());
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
    if (process.env.TRACE && String(process.env.TRACE) === String(seed)) console.log(Math.round(T), Object.values(devs).map(d => d.id + ':' + (d.shown ? 'SHOWN' : '-') + (d.owner ? 'o' : '') + (d.parked ? 'p' : '')).join(' '), JSON.stringify(J(env.API_.presence(me['pc:1']))).slice(0, 0), e.fn.toString().slice(0, 70).replace(/\s+/g, ' '));
    const visible = Object.values(devs).filter(d => d.shown && !d.dark);
    if (visible.length > 1) { violations++; assert.fail('seed ' + seed + (relayWorks ? '' : ' (no relay)') + ': on two screens at ' + T + ' ms'); }
  }
  // liveness: a quiet minute after the last event, the server's owner (not parked) shows her and the other does not
  const doc = J(env.API_.presence(me['pc:1']));
  const owner = devs[doc.owner];
  if (owner && !doc.parked && !owner.parked) assert.ok(owner.shown, 'seed ' + seed + ': the owner ' + doc.owner + ' does not show her after a quiet minute');
  for (const d of Object.values(devs)) if (d.id !== doc.owner) assert.ok(!d.shown || d.dark, 'seed ' + seed + ': ' + d.id + ' still shows her');
  return clean && !scen ? (showedAt['android:1'] || 0) - 20000 : violations;
}

// hand-over speed: one summon of the phone's, no losses, the PC showing her
function timing(relayWorks) {
  let total = 0;
  for (let seed = 1; seed <= 40; seed++) total += run(seed, relayWorks, true);
  return Math.round(total / 40);
}

const runs = Number(process.argv[2]) || 300;
let failed = 0;
// the overlapping transfer, every gap from a double tap to past the release hold, PC-first and phone-first, clean and with losses
for (const gap of [0, 20, 50, 80, 120, 160, 200, 260, 350, 500, 800, 1200, 1600, 2000, 2600, 3500, 5000, 8000, 12000, 15500, 20000])
  for (const swap of [false, true]) for (const relayWorks of [true, false]) for (const clean of [true, false]) for (let seed = 1; seed <= (clean ? 1 : 12); seed++) {
    try { run(seed, relayWorks, clean, { gap, swap }); } catch (e) { failed++; console.log('FAIL overlap gap ' + gap + (swap ? ' swap' : '') + (relayWorks ? '' : ' no-relay') + (clean ? ' clean' : ' seed ' + seed) + ': ' + e.message.split('\n')[0]); if (failed > 40) process.exit(1); }
  }
for (let seed = Number(process.env.SEED) || 1; seed <= (process.env.SEED ? Number(process.env.SEED) : runs); seed++) {
  for (const relayWorks of process.env.ONLY ? [process.env.ONLY === 'relay'] : [true, false]) {
    try { run(seed, relayWorks); } catch (e) { failed++; console.log('FAIL', e.message.split('\n')[0]); if (failed > 40) process.exit(1); }
  }
}
for (const inject of [{ name: 'ownAt 0', doc: { ownAt: 0, clear: true }, renews: true }, { name: 'not clear', doc: { ownAt: 5, clear: false } },
                      { name: 'parked', doc: { ownAt: 5, clear: true, parked: true } }, { name: 'ownAt 0, not clear', doc: { ownAt: 0, clear: false } }])
  for (const relayWorks of [true, false]) {
    try { run(1, relayWorks, true, { inject }); } catch (e) { failed++; console.log('FAIL ' + e.message.split('\n')[0]); }
  }
console.log('overlapping transfers: 21 gaps x 2 directions x (relay, no relay) x (clean, 12 lossy seeds), never on two screens');
console.log('rules simulation: ' + runs + ' seeds x (relay, no relay)' + (failed ? ', ' + failed + ' FAILED' : ', never on two screens, the owner shows her after a quiet minute'));
console.log('typical hand-over, model: about ' + timing(true) + ' ms with the relay, about ' + timing(false) + ' ms through the server alone');
process.exit(failed ? 1 : 0);
