// Offline test of the 바로가기 slots in server/Code.js (docs/SERVER.md "slots"): thirty slots, a `put` from a build
// that knows only nine (no `v`) keeps the stored 10-30, a writer with `v: 2` is the truth, the web page's `slots` /
// `setSlots` (validation, the 8,000-character limit, baseSeq, the account is bumped so every device's long poll hears
// it). In-memory storage; no live server is touched.
//
//     node tools/shortcuts_test.mjs
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => data.set(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
const env = vm.createContext({
  ADMIN_HASHES: [],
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
    getUuid: () => randomUUID(),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }), sleep() {}
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);


const account = 'acct-slots';
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const token = env.newWebSession_(account);
const web = (fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](token, args)));
const page = (fn, ...args) => env.webApi(token, fn, args);
const api = (fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](me, ...args)));
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const refused = (r, re, msg) => { ok(!r.ok && re.test(r.error), msg + ': ' + JSON.stringify(r)); };

// nothing yet
eq(web('slots'), { seq: 0, value: null }, 'empty');
eq(web('status').slotsSeq, 0, 'status slotsSeq');

// the page writes thirty slots
const all = {};
for (let i = 1; i <= 30; i++) all[i] = `Site ${i} | https://example.com/${i}`;
let r = web('setSlots', all, 0);
ok(r.stored && r.seq > 0, 'stored');
eq(r.value.v, 3); eq(r.value.by, 'web'); eq(Object.keys(r.value.slots).length, 30, 'thirty slots');
eq(web('slots').value.slots['30'], 'Site 30 | https://example.com/30');
eq(web('status').slotsSeq, r.seq, 'status carries the change number');

// an old build (no v) puts keys 1-9 only: 10-30 stay, 1-9 follow the writer, cleared 1-9 stay cleared
const old = { slots: { 1: 'One | https://one.example/', 2: 'Two | https://two.example/' }, updated: 5, by: 'old PC' };
let p = api('put', 'slots', old, r.seq);
ok(p.stored, 'old put stored');
const kept = web('slots').value;
// (2026-12-12) slots are places in the list now: the links of 3-9 went to the trash and the ones from 10 up moved to 3.. without a gap
eq(Object.keys(kept.slots).sort((a, b) => a - b), Array.from({ length: 23 }, (_, i) => String(i + 1)), 'old put kept the links of 10-30, took 1-2, and the list has no gap');
eq(kept.slots['1'], 'One | https://one.example/'); eq(kept.slots['3'], 'Site 10 | https://example.com/10'); eq(kept.slots['8'], 'Site 15 | https://example.com/15');
eq(kept.by, 'old PC', 'the old writer is recorded');
// an old put that names 10-30 itself (cannot happen, but) keeps what it wrote
p = api('put', 'slots', { slots: { 12: 'Mine | https://mine.example/' } });
eq(web('slots').value.slots['12'], 'Mine | https://mine.example/', 'a key the writer sent wins (it edits the link that is in that place)');
eq(web('slots').value.slots['3'], 'Site 10 | https://example.com/10', 'and the others stay where they were');

// a v2 writer is the truth: cleared stays cleared
p = api('put', 'slots', { slots: { 1: 'One | https://one.example/' }, v: 2 }, web('slots').seq);
eq(Object.keys(web('slots').value.slots), ['1'], 'v 2 with the base number it read replaces the list (a write without one keeps what it does not name: links_test)');
// no stored document: an old put is stored as it is
for (const k of [...data.keys()]) if (k.startsWith(env.docKey_(account, ''))) data.delete(k);   // a fresh account: no document, no shortcut list
p = api('put', 'slots', { slots: { 3: 'Three | https://three.example/' } });
eq(Object.keys(web('slots').value.slots), ['1'], 'a lone link is the first place (slots are places in the list)');
// the old put cannot push the merged document past the size limit
web('setSlots', all, web('slots').seq);
const fat = {};
for (let i = 1; i <= 9; i++) fat[i] = 'X' + i + ' | https://example.com/' + 'a'.repeat(850);
// (2026-12-11) the shortcuts live in server/Links.js; `slots` is the view old builds read, trimmed to what fits (the store's 9 KB), never an error
api('put', 'slots', { slots: fat });
ok(JSON.stringify(web('slots').value).length < 9000, 'the view of the links is within the store limit');
ok(web('links', 0).total >= 30, 'what did not fit the view is still a shortcut');

// a fresh account for the rest: links that did not fit the view of the fat put would take the slots the next steps free
for (const k of [...data.keys()]) if (k.startsWith(env.docKey_(account, ''))) data.delete(k);
// setSlots validation
const base = () => web('slots').seq;
for (const [bad, re] of [
  [{ 31: 'A | https://a.example/' }, /1~30/], [{ 0: 'A | https://a.example/' }, /1~30/], [{ x: 'A | https://a.example/' }, /1~30/],
  [{ 1: 'no bar' }, /이름 \| 주소/], [{ 1: ' | https://a.example/' }, /이름/], [{ 1: 'A | ' }, /주소/],
  [{ 1: 'A'.repeat(80) + ' | https://a.example/' }, /79자/], [{ 1: 'A | https://a.example/' + 'b'.repeat(2040) }, /2,047/],
  [{ 1: 'A | ftp://a.example/' }, /웹 주소/], [{ 1: 'A | https://a b.example/' }, /웹 주소/], [{ 1: 'A | C:\\Windows\\notepad.exe' }, /웹 주소/],
  [{ 1: 5 }, /올바르지/]]) {
  refused(page('setSlots', bad, base()), /^invalid_argument:/, 'accepted ' + JSON.stringify(bad).slice(0, 60));
  ok(re.test(page('setSlots', bad, base()).error), 'message of ' + JSON.stringify(bad).slice(0, 40));
}
refused(page('setSlots', null, base()), /^invalid_argument:/, 'null');
// the longest allowed label and target, claude, a label with spaces trimmed, empty entries dropped
r = web('setSlots', { 1: 'L'.repeat(79) + ' | https://a.example/' + 'b'.repeat(40), 2: '  Claude  |  claude ', 3: '', 4: ' | ', 5: null }, base());
ok(r.stored); eq(Object.keys(r.value.slots), ['1', '2']); eq(r.value.slots['2'], 'Claude | claude');
// the whole document value works too
r = web('setSlots', { slots: { 7: 'Seven | https://seven.example/' } }, base());
eq(Object.keys(r.value.slots), ['1'], 'one link is place 1: slots are places in the list, not names');
// 8,000 characters
const wide = {};
for (let i = 1; i <= 30; i++) wide[i] = 'N' + i + ' | https://example.com/' + 'a'.repeat(300);
const tooBig = web('setSlots', wide, base());   // no refusal any more: what does not fit the view stays a shortcut (server/Links.js)
ok(tooBig.stored && JSON.stringify(tooBig.value).length < 9000, 'the view stays within the store limit');
ok(web('links', 0).total === 30, 'all thirty are shortcuts');
// 30 average slots fit
const avg = {};
for (let i = 1; i <= 30; i++) avg[i] = '사이트 ' + i + ' | https://www.example.com/path/to/page?id=' + i + '&x=' + 'y'.repeat(100);
ok(web('setSlots', avg, base()).stored, 'thirty average slots');

// baseSeq: a stale write is not stored and answers the current document
const stale = base() - 1;
r = web('setSlots', { 1: 'Late | https://late.example/' }, stale);
eq(r.stored, false); eq(r.seq, base()); ok(r.value && r.value.slots['1'].startsWith('사이트'), 'the current document came back');
ok(web('setSlots', { 1: 'Fresh | https://fresh.example/' }, base()).stored, 'a current baseSeq stores');
ok(web('setSlots', { 2: 'No base | https://nobase.example/' }).stored, 'without baseSeq stores');

// every device hears it through wait
const seq0 = env.seq_(account);
web('setSlots', { 1: 'Heard | https://heard.example/' }, base());
ok(env.seq_(account) > seq0, 'the account was not bumped');
const w = env.API_.wait(me, seq0, 0);
ok(w.docs.slots && w.docs.slots.value.slots['1'] === 'Heard | https://heard.example/' && w.docs.slots.by === 'web', 'wait did not carry it');
// a clear all
r = web('setSlots', {}, base());
eq(r.value.slots, {}, 'cleared');

// pins and use counts (2026-12-04, `v: 3`): the page writes them with the slots; a writer before v 3 keeps them
r = web('setSlots', { 1: 'A | https://a.example/', 2: 'B | https://b.example/', 3: 'C | https://c.example/' }, base(),
        { 2: [1, 5], 3: [0, 12], 9: [1, 1], 1: [0, 0] });
ok(r.stored, 'meta stored');
// (2026-12-12) slots are places in the canonical order: the pinned B is first, so the view is B, A, C and the meta follows the places
eq(r.value.meta, { 1: [1, 5], 3: [0, 12] }, 'meta keeps only the slots that exist and are not default, by place');
eq(r.value.slots['1'], 'B | https://b.example/', 'the pinned one is the first place');
p = api('put', 'slots', { slots: r.value.slots, updated: 9, by: 'old PC', v: 2 }, base());
eq(web('slots').value.meta, { 1: [1, 5], 3: [0, 12] }, 'a v 2 writer left the meta as it was');
p = api('put', 'slots', { slots: { 1: 'B | https://b.example/' }, updated: 10, by: 'new PC', v: 3, meta: { 1: [1, 2] } }, base());
eq(web('slots').value.meta, { 1: [1, 5] }, 'a v 3 writer is the truth (a use count only grows)');
r = web('setSlots', { 1: 'B | https://b.example/' }, base());
eq(r.value.meta, { 1: [1, 5] }, 'a page without meta keeps it');
r = web('setSlots', { 1: 'B | https://b.example/' }, base(), {});
ok(!r.value.meta || r.value.meta['1'][0] === 0, 'an empty meta unpins (a use count only grows: it is kept)');

console.log(`shortcuts_test: ${checks} checks passed`);
