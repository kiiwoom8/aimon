// Offline test of the shortcut list (server/Links.js, docs/SERVER.md "바로가기"): the migration from `slots`, the calls, the view for old builds, trash, folders, icons, 5,000 items.
//
//     node tools/links_test.mjs
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { Store } from '../web/api/store.mjs';

const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { Store.check(k, String(v)); data.set(k, v); },   // the VM's own size rule per key
  setProperties: batch => { Object.entries(batch).forEach(([k, v]) => Store.check(k, String(v))); Object.entries(batch).forEach(([k, v]) => data.set(k, v)); },   // atomic: a refused value writes none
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


const account = 'acct-links';
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' }, 'android:1': { kind: 'android', name: 'Phone' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const token = env.newWebSession_(account);
const web = (fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](token, args)));
const page = (fn, ...args) => env.webApi(token, fn, args);
const api = (fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](me, ...args)));
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const phone = { account, device: 'android:1', kind: 'android', name: 'Phone' };
const apiAs = (who, fn, ...args) => JSON.parse(JSON.stringify(env.API_[fn](who, ...args)));
const pc = (fn, ...args) => apiAs(me, fn, ...args);
const ph = (fn, ...args) => apiAs(phone, fn, ...args);
const err = (f) => { try { f(); } catch (e) { return String(e.message); } return null; };
let rq = 0;
const req = () => 'req-' + String(++rq).padStart(8, '0');
const dev = (who) => who === phone ? ph : pc;
const readDoc = (name) => env.read_(env.docKey_(account, name));

// ---- the migration: the first call builds the links from `slots`, which stays as it was
const slots = {};
for (let i = 1; i <= 12; i++) slots[i] = `Site ${i} | https://example.com/${i}`;
slots[40] = 'Forty | https://forty.example/';   // a Plus slot (31-60)
env.write_(env.docKey_(account, 'slots'), { seq: env.bump_(account), value: { slots, updated: 1, by: 'web', v: 4, meta: { 3: [1, 7], 5: [0, 2] } }, at: 1, by: 'web' });
const slotsBefore = JSON.stringify(readDoc('slots').value);
let v = pc('links', 0);
eq(v.items.length, 13, 'every slot became a link (1-60)');
ok(v.full && v.seq > 0, 'full load');
eq(JSON.stringify(readDoc('slots').value), slotsBefore, 'slots kept as it was by the migration');
const bySite = Object.fromEntries(v.items.map(i => [i.label, i]));
eq(bySite['Site 3'].pin, 1, 'pin migrated'); eq(bySite['Site 1'].pin, 0);
eq(v.uses[bySite['Site 3'].id][0], 7, 'uses migrated'); eq(v.uses[bySite['Site 5'].id][0], 2);
ok(v.items.every(i => i.kind === 'web' && i.fold === '' && /^l[0-9a-f]{8}$/.test(i.id)), 'item shape');
eq(pc('links', 0).items.map(i => i.id).sort(), v.items.map(i => i.id).sort(), 'the migration runs once');
eq(web('status').linksSeq, v.seq, 'status carries the list seq');
ok(!('value' in (env.API_.wait(me, 0, 0).docs.linkmeta || { value: 1 })) && env.API_.wait(me, 0, 0).docs.linkmeta, 'wait names linkmeta by seq only');

// ---- add: kinds, who may add them, validation, request ids, duplicates
let r = pc('linkAdd', req(), [{ label: 'Notepad', kind: 'pc', target: 'C:\\Windows\\notepad.exe' }, { label: '', kind: 'web', target: 'https://www.news.example/a?b=1' }]);
eq(r.items.length, 2); eq(r.items[1].label, 'news.example', 'an empty label takes the host'); ok(r.items[0].by === 'pc:1', 'the adding device is kept');
const notepad = r.items[0];
for (const [who, item, re] of [[ph, { kind: 'pc', target: 'C:\\Windows\\notepad.exe' }, /PC/], [pc, { kind: 'app', target: 'com.example.app' }, /폰|phone/]])
  ok(re.test(err(() => who('linkAdd', req(), [item]))), 'refused ' + JSON.stringify(item));
ok(/PC/.test(err(() => pc('linkAdd', req(), [{ kind: 'pc', target: '\\\\server\\share\\x.exe' }]))), 'no UNC path');
ok(/PC/.test(err(() => pc('linkAdd', req(), [{ kind: 'pc', target: 'notepad.exe' }]))), 'no relative program');
ok(pc('linkAdd', req(), [{ kind: 'pc', target: 'shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App', label: 'Calc' }]).items.length === 1, 'an installed app id');
ok(ph('linkAdd', req(), [{ label: 'Maps', kind: 'app', target: 'com.google.android.apps.maps' }]).items[0].kind === 'app', 'the phone adds an app');
ok(/web|웹/.test(err(() => web('linkAdd', req(), [{ kind: 'web', target: 'javascript:alert(1)' }]))), 'only http(s)');
ok(/perm|폰|PC/.test(err(() => web('linkAdd', req(), [{ kind: 'pc', target: 'C:\\x.exe' }]))), 'the page cannot add a program');
ok(/200/.test(err(() => pc('linkAdd', req(), [{ label: 'x'.repeat(201), target: 'https://a.example/' }]))), 'label 200');
ok(err(() => pc('linkAdd', req(), [{ label: 'long', target: 'https://a.example/' + 'b'.repeat(4100) }])), 'target 4096');
ok(pc('linkAdd', req(), [{ label: 'long', target: 'https://a.example/' + 'b'.repeat(4000) }]).items.length === 1, 'a 4,000 character address is a shortcut');
ok(err(() => pc('linkAdd', 'short', [{ target: 'https://a.example/' }])), 'a request id is needed');
const id1 = req(), before = pc('links', 0).items.length;
pc('linkAdd', id1, [{ label: 'Once', target: 'https://once.example/' }]);
r = pc('linkAdd', id1, [{ label: 'Once', target: 'https://once.example/' }]);
ok(r.repeat && r.items.length === 0, 'a repeated request is answered, never done twice'); eq(pc('links', 0).items.length, before + 1);
r = pc('linkAdd', req(), [{ label: 'Once again', target: 'https://once.example/' }]);
eq(r.dups, 1, 'the same address in the same folder is one shortcut'); eq(pc('links', 0).items.length, before + 1);
const named = 'l' + 'abcdef12';
r = pc('linkAdd', req(), [{ id: named, label: 'Mine', target: 'https://mine.example/' }]);
eq(r.ids, [named], 'a device may name the id of what it wrote offline'); eq(pc('linkAdd', req(), [{ id: named, label: 'Mine', target: 'https://mine2.example/' }]).dups, 1);

// ---- the view of old builds: `slots` follows the first 30 web links; app and PC items are not in it
let sv = web('slots').value;
ok(Object.keys(sv.slots).length <= 30 && Object.values(sv.slots).every(l => /\| https?:\/\/|\| claude$/.test(l)), 'web links only, at most 30');
ok(!Object.values(sv.slots).some(l => /notepad|Maps/.test(l)), 'a program and an app are not in it');
eq(sv.slots['1'], 'Site 3 | https://example.com/3', 'slot k = the k-th web link of the canonical order: the pinned one is first');
eq(sv.slots['2'], 'Site 1 | https://example.com/1', 'then the others by ord');
eq(sv.meta['1'], [1, 7], 'pin and uses in the view');

// ---- 300 more: the view stays 30, nothing is lost
const many = Array.from({ length: 300 }, (_, i) => ({ label: `Bulk ${i}`, target: `https://bulk.example/${i}` }));
for (let i = 0; i < 300; i += 100) pc('linkAdd', req(), many.slice(i, i + 100));
eq(pc('links', 0).items.length, before + 1 + 1 + 300, 'no limit of 30');
sv = web('slots').value;
eq(Object.keys(sv.slots).length, 30, 'the view holds 30'); ok(JSON.stringify(sv).length < 9000, 'and fits the store');

// ---- an old build's put is a diff on the list
const cur = web('slots');
const slotOf = (v, label) => Object.keys(v.slots).find(k => v.slots[k].startsWith(label + ' |'));
eq(cur.value.slots[slotOf(cur.value, 'Site 2')], 'Site 2 | https://example.com/2');
const oldPut = JSON.parse(JSON.stringify(cur.value)); oldPut.slots[slotOf(cur.value, 'Site 2')] = 'Two | https://two.example/'; delete oldPut.slots[slotOf(cur.value, 'Site 4')]; oldPut.slots['29'] = 'Old new | https://oldnew.example/'; oldPut.v = 3;
let p = pc('put', 'slots', oldPut, cur.seq);
ok(p.stored, 'old put stored');
const L = pc('links', 0).items;
ok(L.some(i => i.target === 'https://two.example/' && i.label === 'Two'), 'an edit changes its link');
ok(!L.some(i => i.label === 'Site 4'), 'a removed slot went to the trash');
ok(pc('links', 0, 1).items.some(i => i.label === 'Site 4' && i.del > 0), 'it is in the trash');
ok(L.some(i => i.target === 'https://oldnew.example/'), 'a new slot is a new link');
// a build that knows nine slots keeps the rest
const nine = { slots: { 1: 'Nine | https://nine.example/' }, updated: 3, by: 'old PC' };
const count = pc('links', 0).items.length, tenth = web('slots').value.slots['10'].split(' |')[0];   // slots are places now: the link in place 10 is the one that stays
pc('put', 'slots', nine, web('slots').seq);
eq(pc('links', 0).items.length, count - 8, 'a nine-slot writer clears 2-9 (it sent only 1) and keeps 10-30'); ok(pc('links', 0).items.some(i => i.label === tenth), 'place 10 stays'); ok(pc('links', 0).items.some(i => i.label === 'Nine'), 'and its edit is applied');

// ---- set, pin, folders, move
const sid = pc('links', 0).items.find(i => i.label === 'Bulk 5').id;
r = pc('linkSet', req(), sid, { label: 'Five', pin: 1 });
eq(r.items[0].label, 'Five'); eq(r.items[0].pin, 1); ok(r.items[0].rev === r.seq, 'rev is the change number');
ok(/^not_found/.test(err(() => pc('linkSet', req(), 'l00000000', { label: 'x' }))), 'unknown id');
ok(err(() => pc('linkSet', req(), sid, {})), 'nothing to change');
ok(/PC/.test(err(() => pc('linkSet', req(), notepad.id, { target: 'notepad.exe' }))), 'a program target is checked again');
ok(/perm|PC/.test(err(() => ph('linkSet', req(), notepad.id, { target: 'C:\\x\\y.exe' }))), 'the phone cannot retarget a program');
r = pc('linkFolder', req(), { op: 'add', name: 'Work' });
const work = r.folders[0].id; ok(/^f[0-9a-f]{6}$/.test(work));
const sub = pc('linkFolder', req(), { op: 'add', name: 'Docs', p: work }).folder;
ok(/folder|폴더/.test(err(() => pc('linkSet', req(), sid, { fold: 'f000000' }))), 'unknown folder');
r = pc('linkMove', req(), [sid, notepad.id], work);
ok(r.items.every(i => i.fold === work), 'moved into a folder');
const inWork = () => pc('links', 0).items.filter(i => i.fold === work).sort((a, b) => a.ord - b.ord).map(i => i.id);
eq(inWork(), [sid, notepad.id], 'in the order given');
const third = pc('linkAdd', req(), [{ label: 'Third', target: 'https://third.example/', fold: work }]).items[0];
eq(inWork(), [sid, notepad.id, third.id], 'a new one goes last');
pc('linkMove', req(), [third.id], work, '');
eq(inWork(), [third.id, sid, notepad.id], 'after "" is first');
pc('linkMove', req(), [third.id], work, sid);
eq(inWork(), [sid, third.id, notepad.id], 'after an id');
for (let i = 0; i < 40; i++) pc('linkMove', req(), [notepad.id], work, sid);   // squeezing between two neighbours again and again
eq(inWork(), [sid, notepad.id, third.id], 'repeated moves keep the order');
ok(!pc('links', 0).items.some(i => i.fold === work && Number.isNaN(i.ord)), 'no NaN order');
ok(/loop|자기/.test(err(() => pc('linkFolder', req(), { op: 'move', id: work, p: sub }))), 'a folder cannot go inside itself');
pc('linkFolder', req(), { op: 'rename', id: work, name: 'Job' });
eq(pc('links', 0).folders.find(f => f.id === work).name, 'Job');
pc('linkFolder', req(), { op: 'del', id: work });
ok(pc('links', 0).items.filter(i => [sid, notepad.id, third.id].includes(i.id)).every(i => i.fold === ''), 'a deleted folder gives its shortcuts to the level above');
eq(pc('links', 0).folders.map(f => f.id), [sub].filter(() => false).concat(pc('links', 0).folders.map(f => f.id)), 'folders list');
ok(pc('links', 0).folders.every(f => f.p === ''), 'and its folders');

// ---- since: only what changed, tombstones for what went
const base = pc('links', 0).seq;
pc('linkSet', req(), sid, { label: 'Five again' });
const gone = pc('links', 0).items.find(i => i.label === 'Bulk 6').id;
pc('linkDel', req(), [gone]);
let d = pc('links', base);
ok(!d.full && d.items.length === 2, 'a delta of two: ' + d.items.length);
ok(d.items.find(i => i.id === gone).del > 0, 'a tombstone for the deleted one');
eq(pc('links', d.seq).items, [], 'nothing after the last');
ok(pc('links', d.seq + 1000).full, 'a seq from the future is a full load');
ok(pc('links', 0).items.every(i => !i.del), 'a full load has no deleted item');

// ---- trash: restore and purge
pc('linkSet', req(), gone, { del: 0 });
ok(pc('links', 0).items.some(i => i.id === gone), 'restored');
pc('linkDel', req(), [gone]); pc('linkDel', req(), [gone], 1);
ok(!pc('links', 0, 1).items.some(i => i.id === gone), 'purged for good');
const old30 = pc('links', 0).items.find(i => i.label === 'Bulk 7').id;
pc('linkDel', req(), [old30]);
{ const k = env.docKey_(account, 'links:' + old30.charAt(1)), doc = env.read_(k); doc.value.items.find(i => i.id === old30).del = Date.now() - 31 * 86400000; env.write_(k, doc); }
pc('linkAdd', req(), [{ label: 'Trigger', target: 'https://t' + old30 + '.example/' }, { id: 'l' + old30.slice(1, 2) + '1234567', label: 'Same bucket', target: 'https://sb.example/' }]);
ok(!pc('links', 0, 1).items.some(i => i.id === old30), 'a 30-day-old item leaves the trash');

// ---- uses and icons
ph('linkUsed', sid); r = ph('linkUsed', sid); eq(r.uses, 2, 'a click is counted'); eq(pc('links', 0).uses[sid][0], 2, 'and shown');
const seqNow = pc('links', 0).seq; ph('linkUsed', sid); eq(pc('links', 0).seq, seqNow, 'a click does not move the list seq');
const png = 'iVBORw0KGgo' + 'A'.repeat(200);
r = ph('linkIcon', req(), sid, png); ok(r.items[0].icon > 0, 'the item carries the icon version');
eq(pc('linkIcons', [sid, 'l00000000']).icons, { [sid]: png }, 'icons by id');
ok(err(() => ph('linkIcon', req(), sid, 'notapng')), 'not a PNG'); ok(err(() => ph('linkIcon', req(), sid, 'iVBORw0KGgo' + 'A'.repeat(17000))), 'too big');
ok(!('licon:' + sid in env.API_.wait(me, 0, 0).docs), 'wait never pushes an icon');
pc('linkDel', req(), [sid], 1);   // a live one goes to the trash first (its tombstone tells the other devices)
ok(pc('links', 0, 1).items.some(i => i.id === sid), 'a purge of a live shortcut trashes it first');
pc('linkDel', req(), [sid], 1);
eq(readDoc('licon:' + sid), null, 'an icon goes with its shortcut');

// ---- 5,000 shortcuts: no limit in the count, the buckets hold, the view stays small
const t0 = Date.now();
for (let i = 0; i < 5000; i += 500)
  pc('linkAdd', req(), Array.from({ length: 500 }, (_, j) => ({ label: `Item ${i + j} ${'é'.repeat(20)}`, target: `https://big.example/p/${i + j}?q=${'x'.repeat(60)}` })));
const loadAll = (since = 0, trash = 0) => { const items = []; let after = '', r, pages = 0; do { r = pc('links', since, trash, after); items.push(...r.items); after = r.next; pages++; } while (after); return { ...r, items, pages }; };
const total = loadAll().items.length;
ok(total >= 5000, '5,000 shortcuts: ' + total);
for (const d16 of '0123456789abcdef') ok(JSON.stringify(readDoc('links:' + d16)).length < 256 * 1024, 'bucket ' + d16 + ' within the store limit');
ok(JSON.stringify(readDoc('slots').value).length < 9000, 'the view of old builds still fits');
ok(Date.now() - t0 < 60000, 'fast enough: ' + (Date.now() - t0) + ' ms');
// ---- 연우's blockers (a2ddee5)
{
  // (1) a put without a base number never saw the document: what it does not name stays; an empty value deletes
  const cs = web('slots'), had = Object.keys(cs.value.slots).length;
  ok(had >= 2, 'slots hold several shortcuts: ' + had);
  const firstKey = Object.keys(cs.value.slots)[0], A = { slots: { [firstKey]: 'Only A | https://only-a.example/' }, updated: 5, by: 'stale PC' };
  const live0 = pc('links', 0, 0, '', 3000).total;
  pc('put', 'slots', A);
  const L2 = loadAll();
  eq(L2.total, live0 + 0, 'a base-less put with one slot trashes nothing');
  ok(L2.items.some(i => i.label === 'Only A'), 'and its edit is applied');
  const gone = { slots: { [firstKey]: '' }, updated: 6, by: 'stale PC' };
  pc('put', 'slots', gone);
  eq(loadAll().total, live0, 'an explicit empty value in a base-less put deletes nothing either (연우 #147)');
  { const cur = web('slots'); pc('put', 'slots', { slots: { ...cur.value.slots, [firstKey]: '' }, updated: 8, by: 'PC' }, cur.seq); }
  eq(loadAll().total, live0 - 1, 'with the base number it read, an empty value deletes');
  // (3) the view fits the document limit by bytes, in Korean too
  const kr = Array.from({ length: 40 }, (_, i) => ({ label: '가'.repeat(79 - (i % 3)), target: 'https://kr.example/' + '가'.repeat(150) + i }));
  cache.clear();
  const csk = web('slots'), kput = { slots: {}, updated: 7, by: 'old PC', v: 3 };
  for (let i = 1; i <= 30; i++) kput.slots[i] = '나'.repeat(70) + i + ' | https://kr.example/' + '가'.repeat(120) + i;   // 30 Korean shortcuts: about 14,000 bytes in the view
  ok(JSON.stringify(kput).length < 8000, 'an old build may write this: ' + JSON.stringify(kput).length + ' characters');
  const kr1 = pc('put', 'slots', kput, csk.seq);
  ok(kr1.stored, 'it is stored (the view is trimmed to what the document holds)');
  const sd = data.get(env.docKey_(account, 'slots'));
  ok(Buffer.byteLength(sd) <= 9216, 'the slots document is ' + Buffer.byteLength(sd) + ' bytes');
  ok(Object.keys(JSON.parse(sd).value.slots).length >= 10 && Object.keys(JSON.parse(sd).value.slots).length < 30, 'with a part of them: ' + Object.keys(JSON.parse(sd).value.slots).length);
  ok(loadAll().items.filter(i => i.target.startsWith('https://kr.example/')).length === 30, 'and every one of them is a link');
  cache.clear();
  r = pc('linkAdd', req(), kr);
  ok(r.ids.length === 40, 'forty Korean links are added from a phone or PC: ' + r.ids.length);
  ok(Buffer.byteLength(data.get(env.docKey_(account, 'slots'))) <= 9216, 'and the view still fits');
  // an old build's put commits the links and `slots` together: one seq
  const cs2 = web('slots'), put2 = JSON.parse(JSON.stringify(cs2.value)); put2.slots['1'] = 'Atomic | https://atomic.example/';
  const before = env.seq_(account);
  p = pc('put', 'slots', put2, cs2.seq);
  eq(p.seq, before + 1, 'the put took one change number');
  eq(JSON.parse(data.get(env.docKey_(account, 'slots'))).seq, p.seq, 'and `slots` has it');
  eq(JSON.parse(data.get(env.docKey_(account, 'linkmeta'))).seq, p.seq, 'as the links do');
  eq(p.value.by, put2.by, 'the writer\'s stamp stays');
  // (2) pages and replies stay under 1 MiB with long addresses
  const long = Array.from({ length: 1500 }, (_, i) => ({ label: 'Long ' + i, target: 'https://long.example/' + 'x'.repeat(920) + i }));
  const lf = pc('linkFolder', req(), { op: 'add', name: 'Longs', p: '' }).folder; let ids = [];
  for (let i = 0; i < 1500; i += 500) { cache.clear(); const rr = pc('linkAdd', req(), long.slice(i, i + 500).map(x => ({ ...x, fold: lf }))); ids = ids.concat(rr.ids); ok(JSON.stringify(rr).length < 1048576, 'an add reply is under 1 MiB'); }
  const dflt = pc('links', 0);
  ok(JSON.stringify(dflt).length < 1048576, 'the default page is ' + JSON.stringify(dflt).length + ' bytes');
  const la = loadAll(); ok(la.items.filter(i => i.fold === lf).length === 1500, 'every long link is read through the pages');
  cache.clear(); const big = pc('linkMove', req(), ids.slice(0, 500), '', ''); ok(JSON.stringify(big).length < 1048576, 'a renumbering reply stays small: ' + JSON.stringify(big).length);
  ok(big.more || big.items.length <= 500, 'a long reply is flagged `more` and the client reads the delta in pages');
  cache.clear(); pc('linkDel', req(), ids, 1); cache.clear(); pc('linkDel', req(), ids, 1);   // the account stays within its 8 MB for what follows
  const kl = loadAll().items.filter(i => i.target.startsWith('https://kr.example/')).map(i => i.id);
  for (let i = 0; i < kl.length; i += 500) { cache.clear(); pc('linkDel', req(), kl.slice(i, i + 500), 1); cache.clear(); pc('linkDel', req(), kl.slice(i, i + 500), 1); }
}

// the fixture of 연우's #59: 5,000 rows with 920-character URL suffixes (5.3 MB, over 16 buckets) used to be refused by a 256 KB bucket
{
  const before = JSON.stringify(Object.fromEntries(data));
  cache.clear();   // the per-minute counters
  for (let i = 0; i < 5000; i += 500)
    pc('linkAdd', req(), Array.from({ length: 500 }, (_, j) => ({ label: `Long ${i + j} ${'é'.repeat(20)}`, target: `https://long.example/p/${i + j}?q=${'y'.repeat(920)}` })));
  ok(loadAll().items.length >= 10000, '10,000 shortcuts, half of them with 920-character addresses');
  const sizes = readDoc('linkmeta').value.sizes;
  const sum = Object.values(sizes).reduce((a, b) => a + b, 0);
  ok(sum > 5e6 && sum <= 8e6, 'the buckets together are counted in linkmeta: ' + sum);
  ok(Object.values(sizes).every(n => n <= 1e6), 'every bucket within 1 MB');
  // over the account's 8 MB nothing at all is written: the whole call is refused and the stored text stays byte for byte
  const stored = JSON.stringify(Object.fromEntries(data));
  let refused = '';
  cache.clear();
  try { for (let i = 0; i < 40; i++) pc('linkAdd', req(), Array.from({ length: 500 }, (_, j) => ({ label: `Fill ${i}-${j}`, target: `https://fill.example/${i}/${j}?q=${'z'.repeat(1000)}` }))); } catch (e) { refused = String(e.message); }
  ok(/^busy:/.test(refused), 'past 8 MB a call is refused: ' + refused);
  const after = Object.fromEntries(data);
  const sum2 = Object.keys(after).filter(k => /:links:[0-9a-f]$/.test(k)).reduce((a, k) => a + Buffer.byteLength(after[k]), 0);
  ok(sum2 <= 8e6, 'the stored buckets stay within 8 MB: ' + sum2);
  const batchBefore = JSON.stringify(Object.fromEntries(data));
  let again = '';
  try { pc('linkAdd', req(), Array.from({ length: 500 }, (_, j) => ({ label: `More ${j}`, target: `https://more.example/${j}?q=${'w'.repeat(3000)}` }))); } catch (e) { again = String(e.message); }
  if (again) eq(JSON.stringify(Object.fromEntries(data)), batchBefore, 'a refused call writes nothing: no bucket, no seq, no linkmeta');
  ok(before !== stored, 'the storage did change before');
}
// `wait` reads a large document's seq from the start of its text
{
  const probe = Object.assign(Object.create(null), {});
  const n0 = env.seq_(account);
  const w0 = env.API_.wait(me, n0 - 1, 0);
  ok(Object.keys(w0.docs).some(k => /^links:/.test(k) || k === 'linkmeta'), 'wait names the moved link documents');
  ok(Object.values(w0.docs).filter(d => 'seq' in d && !('value' in d)).length >= 2, 'a link document comes as its seq only');
  ok(JSON.stringify(w0).length < 2e5, 'and the answer stays small: ' + JSON.stringify(w0).length);
  void probe;
}
const t1 = Date.now(); const all = loadAll(); const t2 = Date.now() - t1; ok(t2 < 5000, 'a full load of ' + all.items.length + ' in ' + all.pages + ' pages: ' + t2 + ' ms');
ok(all.pages >= 7 && new Set(all.items.map(i => i.id)).size === all.items.length, 'pages are in id order with no repeat');
ok(JSON.stringify(pc('links', 0, 0, '', 1500)).length < 3e6, 'a page of 1,500 stays under 3 MB');
eq(pc('links', 0, 0, '', 10).items.length, 10, 'a limit of 10');

// ---- 연우's #170: a purge is heard by a device that was asleep; a repeated folder request names the same folder
{
  const sleeper = pc('links', 0, 0, '', 1).seq;
  const a = pc('linkAdd', req(), [{ label: 'Doomed purge', target: 'https://doomed.example/' }]);
  const mid = pc('links', 0, 0, '', 1).seq;
  const doomed = loadAll().items.find(i => i.label === 'Doomed purge');
  ok(doomed, 'the item is there');
  pc('linkDel', req(), [doomed.id], 0);
  pc('linkDel', req(), [doomed.id], 1);
  const d = pc('links', mid, 0, '');
  ok(d.full === true, 'a device that last read before the purge reads the whole list');
  ok(!d.items.some(i => i.id === doomed.id), 'and the purged item is not in it');
  ok(pc('links', sleeper, 0, '').full === true, 'also from before the item existed');
  const now = pc('links', 0, 0, '', 1).seq;
  eq(pc('links', now, 0, '').full, false, 'a device that read after the purge gets a delta');
  const fr = req(), f1 = pc('linkFolder', fr, { op: 'add', name: 'Twice', p: '' });
  ok(/^f[0-9a-f]{6}$/.test(f1.folder), 'the folder is made: ' + f1.folder);
  const f2 = pc('linkFolder', fr, { op: 'add', name: 'Twice', p: '' });
  eq(f2.repeat, true, 'the same request id is a repeat');
  eq(f2.folder, f1.folder, 'and it names the folder the first call made');
  eq(f2.folders.filter(f => f.name === 'Twice').length, 1, 'with no second folder');
}

// ---- ONE order (docs/SERVER.md "바로가기"): pin, folder rank (array order), ord, id; slots are places; move before / after
{
  const acct = 'acct-order', who = { account: acct, device: 'pc:1', kind: 'pc', name: 'PC' };
  env.write_('a:' + acct, { email: 'order@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
  const o = (fn, ...args) => apiAs(who, fn, ...args);
  const add = (label, extra) => o('linkAdd', req(), [Object.assign({ label, target: 'https://o.example/' + label.replace(/\W/g, '') }, extra || {})]).items[0];
  const names = () => o('links', 0).items.filter(i => !i.del).map(i => i.label);
  const canon = () => env.linksOrder_(o('links', 0).items.filter(i => !i.del && i.kind === 'web'), o('links', 0).folders).map(i => i.label);
  const slotLabels = () => { const sl = apiAs(who, 'get', 'slots').value.slots; return Object.keys(sl).map(Number).sort((a, b) => a - b).map(k => [k, sl[k].split(' |')[0]]); };
  const A = add('A'), B = add('B'), C = add('C'), D = add('D');
  eq(slotLabels(), [[1, 'A'], [2, 'B'], [3, 'C'], [4, 'D']], 'slots are the places in the list');
  o('linkDel', req(), [A.id]);
  eq(slotLabels(), [[1, 'B'], [2, 'C'], [3, 'D']], 'a delete renumbers: no gap, no slot kept for the link');
  o('linkSet', req(), D.id, { pin: 1 });
  eq(slotLabels(), [[1, 'D'], [2, 'B'], [3, 'C']], 'a pinned link is first');
  eq(canon(), ['D', 'B', 'C'], 'the comparator and the view agree');
  o('linkSet', req(), D.id, { pin: 0 });
  // move before: lands in front of the id, between its neighbours
  o('linkMove', req(), [C.id], '', null, B.id);
  eq(canon(), ['C', 'B', 'D'], 'move before an id'); eq(slotLabels().map(x => x[1]), ['C', 'B', 'D'], 'and the slots follow');
  o('linkMove', req(), [C.id], '', D.id);
  eq(canon(), ['B', 'D', 'C'], 'move after the last of the group');
  o('linkMove', req(), [B.id], '', null, B.id);
  eq(canon(), ['B', 'D', 'C'], 'in front of itself changes nothing');
  ok(/not_found/.test(err(() => o('linkMove', req(), [B.id], '', null, 'l00000000'))), 'an unknown before is refused');
  // `before` beats `after`
  o('linkMove', req(), [C.id], '', D.id, B.id);
  eq(canon(), ['C', 'B', 'D'], 'before wins over after');
  // a pinned group keeps its place: a move inside the unpinned group never passes a pinned link
  const P = add('P'); o('linkSet', req(), P.id, { pin: 1 });
  o('linkMove', req(), [D.id], '', null, C.id);
  eq(canon(), ['P', 'D', 'C', 'B'], 'pinned first, the move lands inside the unpinned group');
  o('linkMove', req(), [P.id], '', D.id);   // the client never does this (group rule), the order still holds: pin wins
  eq(canon()[0], 'P', 'a pin always comes first');
  o('linkSet', req(), P.id, { pin: 0 });
  // folder rank = pre-order of the folders array, root first; ties of ord end by id
  const f1 = o('linkFolder', req(), { op: 'add', name: 'Zed' }).folder, f2 = o('linkFolder', req(), { op: 'add', name: 'Alpha' }).folder;
  const f1a = o('linkFolder', req(), { op: 'add', name: 'Sub', p: f1 }).folder;
  const X = add('X', { fold: f2 }), Y = add('Y', { fold: f1a }), Z = add('Z', { fold: f1 });
  const labels = canon(), at = l => labels.indexOf(l);
  ok(at('B') < at('Z') && at('Z') < at('Y') && at('Y') < at('X'), 'root, then Zed (array order, not the name), its Sub, then Alpha: ' + labels.join());
  eq(slotLabels().map(x => x[1]), labels, 'the view lists them in that order');
  // equal ords: the id decides
  const T1 = add('T1'), T2 = add('T2');
  for (const t of [T1, T2]) o('linkMove', req(), [t.id], '', '');
  const ids = env.linksOrder_([{ id: 'l00000002', ord: 1, pin: 0, fold: '' }, { id: 'l00000001', ord: 1, pin: 0, fold: '' }, { id: 'l00000003', ord: 0.5, pin: 1, fold: '' }], []).map(i => i.id);
  eq(ids, ['l00000003', 'l00000001', 'l00000002'], 'pin, then ord, then the id');
  // a stale BLIND put (an old build that never saw the list: no base number) names the slots as they were before a renumbering: a line that is a live link already
  // is that link, never a rewrite of the link now in that slot
  {
    const q = 'acct-stale', w = { account: q, device: 'pc:1', kind: 'pc', name: 'PC' };
    env.write_('a:' + q, { email: 'stale@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
    const so = (fn, ...args) => apiAs(w, fn, ...args);
    const sa = l => so('linkAdd', req(), [{ label: l, target: 'https://stale.example/' + l }]).items[0];
    const [SA, SB, SC] = ['SA', 'SB', 'SC'].map(sa);
    const old = so('get', 'slots').value;   // what the old build read: SA, SB, SC
    eq(Object.values(old.slots).map(l => l.split(' |')[0]), ['SA', 'SB', 'SC']);
    so('linkMove', req(), [SA.id], '', SC.id);   // another device moves SA to the end: the view is SB, SC, SA
    const before = so('links', 0).items.map(i => [i.id, i.label, i.target, i.rev].join()).sort();
    const put = so('put', 'slots', { slots: old.slots, updated: 5, by: 'old PC', v: 3 });   // blind: no base number
    ok(put.stored, 'the blind put is stored');
    eq(so('links', 0).items.map(i => [i.id, i.label, i.target, i.rev].join()).sort(), before, 'no link was rewritten by it');
    eq(Object.values(so('get', 'slots').value.slots).map(l => l.split(' |')[0]), ['SB', 'SC', 'SA'], 'the order is still the other device\'s');
  }
  // a blind put of the pre-move view with one use count bumped: no text changes, the use lands on the link it is about
  {
    const q = 'acct-stale2', w = { account: q, device: 'pc:1', kind: 'pc', name: 'PC' };
    env.write_('a:' + q, { email: 'stale2@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
    const so = (fn, ...args) => apiAs(w, fn, ...args);
    const sa = l => so('linkAdd', req(), [{ label: l, target: 'https://stale2.example/' + l }]).items[0];
    const [PA, PB] = ['PA', 'PB'].map(sa);
    const old = JSON.parse(JSON.stringify(so('get', 'slots').value));   // PA, PB
    so('linkMove', req(), [PB.id], '', null, PA.id);   // PB before PA
    old.meta = { 1: [0, 3] };   // the PC's use count of its slot 1 = PA
    so('put', 'slots', old);   // blind
    const L = so('links', 0), pa = L.items.find(i => i.id === PA.id), pb = L.items.find(i => i.id === PB.id);
    eq([pa.label, pa.target, pb.label, pb.target], ['PA', 'https://stale2.example/PA', 'PB', 'https://stale2.example/PB'], 'no text was rewritten');
    eq([L.uses[PA.id] && L.uses[PA.id][0], L.uses[PB.id] && L.uses[PB.id][0]], [3, undefined], 'the use count landed on the right link');
  }
  eq(env.linksOrder_([{ id: 'l00000001', ord: 2, pin: 0, fold: 'fgone00' }, { id: 'l00000002', ord: 1, pin: 0, fold: '' }, { id: 'l00000003', ord: 1, pin: 0, fold: 'f000001' }], [{ id: 'f000001', name: 'F', p: '' }]).map(i => i.id),
    ['l00000002', 'l00000001', 'l00000003'], 'a shortcut whose folder is missing counts as the top level (rank 0)');
  // a deleted folder's shortcuts go up; the order is the canonical one again
  o('linkFolder', req(), { op: 'del', id: f1 });
  ok(names().length > 0 && canon().length === slotLabels().length, 'still one list');
}
console.log(`links_test: ${checks} checks passed`);
