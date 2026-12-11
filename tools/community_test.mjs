// Runs the Apps Script entry point against in-memory storage. No accounts or live releases are touched.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const data = new Map(), cache = new Map();
let locked = false, failNextWrite = false;
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => props.setProperties({ [k]: v }),
  setProperties(batch) {
    if (failNextWrite) { failNextWrite = false; throw Error('test write failure'); }
    for (const v of Object.values(batch)) assert.ok(Buffer.byteLength(v) < 9000);
    for (const [k, v] of Object.entries(batch)) data.set(k, v);
  },
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()]
};
const env = vm.createContext({
  PropertiesService: { getScriptProperties: () => props },
  LockService: { getScriptLock: () => ({
    tryLock() { assert.equal(locked, false); return locked = true; },
    releaseLock() { assert.equal(locked, true); locked = false; }
  }) },
  CacheService: { getScriptCache: () => ({
    get: k => cache.get(k) ?? null, put: (k, v) => cache.set(k, v), remove: k => cache.delete(k),   // webApi reads the `moved` flag through the cache
    getAll: keys => Object.fromEntries(keys.filter(k => cache.has(k)).map(k => [k, cache.get(k)])),
    putAll: values => Object.entries(values).forEach(([k, v]) => cache.set(k, v))
  }) },
  Utilities: {
    DigestAlgorithm: { SHA_256: 'sha256' }, Charset: { UTF_8: 'utf8' },
    computeDigest: (algo, text) => [...createHash(algo).update(text).digest()],
    newBlob: text => ({ getBytes: () => Buffer.from(text) })
  }
});
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);

function session(account, email, ch) {
  const token = 'ws1.' + ch.repeat(64);
  env.write_('a:' + account, { email, devs: { secretPhone: { name: 'PRIVATE DEVICE' } } });
  env.write_('w:' + env.hash_(token), { a: account, x: Date.now() + 60000 });
  return token;
}
const author = session('private-author', 'kim@example.com', 'a');
const reader = session('private-reader', 'reader@example.com', 'b');
const unsigned = session('private-unsigned', '', 'c');
const id = '1'.repeat(32);
const draft = { id, baseVersion: 0, name: '집중 도구', description: '한 번의 쓰기 연습', alias: '키위',
  actions: [{ label: 'Read', url: 'https://example.com/articles#one' },
    { type: 'counter', label: '문단' }, { type: 'timer', label: '쓰기', seconds: 1200 }] };
function ok(who, fn, ...args) {
  const response = env.webApi(who, fn, args);
  assert.equal(response.ok, true, response.error);
  return JSON.parse(JSON.stringify(response.v));
}
function rejects(who, fn, args, reason) {
  const r = env.webApi(who, fn, args);
  assert.equal(r.ok, false, fn);
  assert.match(r.error, reason);
}
const list = who => ok(who, 'communityList');
let request = 0;
const rid = () => (++request).toString(16).padStart(32, '0');
for (const fn of ['communityList','communityPublish','communityInstall','communityRemove','communityAct']) {
  rejects(null, fn, [], /^auth:/); rejects(unsigned, fn, [], /^auth:/);
}
assert.deepEqual(list(author), { modules: [], installed: [] });
const pub = ok(author, 'communityPublish', draft);
assert.equal(pub.modules[0].mine, true);
assert.equal(pub.modules[0].version, 1);
assert.equal(pub.modules[0].actions[0].type, 'link');
assert.deepEqual(ok(author, 'communityPublish', draft), pub);
const directory = list(reader);
assert.equal(directory.modules[0].mine, false);
assert.doesNotMatch(JSON.stringify(directory), /example\.com"|PRIVATE DEVICE|private-author|private-reader|secretPhone|ws1\.|@/);
rejects(reader, 'communityPublish', [{ ...draft, baseVersion: 1 }], /^invalid_argument:/);
rejects(author, 'communityPublish', [{ ...draft, name: 'stale', baseVersion: 0 }], /^invalid_argument:/);
const install = (who, version) => ok(who, 'communityInstall', id, version);
const act = (index, op, receipt = rid(), version = 1) => ok(reader, 'communityAct', id, version, index, op, receipt);
assert.deepEqual(install(reader, 1).installed[0].state, [null, 0, 0]);
assert.equal(list(author).modules[0].installs, 1);
const req = rid();
assert.equal(act(1, 'increment', req).installed[0].state[1], 1);
assert.equal(act(1, 'increment', req).installed[0].state[1], 1);
assert.equal(act(1, 'decrement').installed[0].state[1], 0);
assert.equal(act(1, 'decrement').installed[0].state[1], 0);
act(1, 'increment');
const deadline = act(2, 'start').installed[0].state[2];
assert.ok(Math.abs(deadline - Date.now() - 1200000) < 1000);
assert.equal(act(2, 'reset').installed[0].state[2], 0);
assert.deepEqual(list(author).installed, []);
rejects(author, 'communityAct', [id, 1, 1, 'increment', rid()], /^invalid_argument:/);
rejects(reader, 'communityAct', [id, 1, 2, 'increment', rid()], /^invalid_argument:/);
rejects(reader, 'communityAct', [id, 1, 0, 'reset', rid()], /^invalid_argument:/);
rejects(reader, 'communityAct', [id, 1, -1, 'reset', rid()], /^invalid_argument:/);
rejects(reader, 'communityAct', [id, 1, 2, 'reset', null], /^invalid_argument:/);
const next = { ...draft, baseVersion: 1, name: '집중 도구 2',
  actions: [draft.actions[1], { type: 'timer', label: '새 타이머', seconds: 10 }] };
failNextWrite = true;
rejects(author, 'communityPublish', [next], /^internal:/);
assert.equal(list(reader).modules[0].version, 1);
assert.equal(locked, false);
assert.equal(ok(author, 'communityPublish', next).modules[0].version, 2);
assert.equal(list(reader).installed[0].name, draft.name);
assert.equal(list(reader).installed[0].version, 1);
assert.equal(install(reader, 1).installed[0].state[1], 1);
rejects(author, 'communityInstall', [id, 1], /^invalid_argument:/);
assert.deepEqual(install(reader, 2).installed[0].state, [1, 0]);
rejects(reader, 'communityAct', [id, 1, 1, 'increment', rid()], /^invalid_argument:/);
assert.equal(act(0, 'reset', rid(), 2).installed[0].state[0], 0);
assert.equal(list(author).modules[0].installs, 1);   // an update is not a second install
assert.deepEqual(ok(reader, 'communityRemove', id).installed, []);
assert.deepEqual(ok(reader, 'communityRemove', id).installed, []);
assert.equal(list(author).modules[0].installs, 0);
assert.deepEqual(install(reader, 2).installed[0].state, [0, 0]);
assert.equal(list(author).modules[0].installs, 1);

// Writer-only updates survive account recreation after the last device leaves.
const sameAuthor = session('new-account', 'kim@example.com', 'd');
assert.equal(list(sameAuthor).modules[0].mine, true);
assert.equal(ok(sameAuthor, 'communityPublish', { ...next, baseVersion: 2 }).modules[0].version, 3);
for (const url of ['http://example.com','javascript:alert(1)','https://example.com@other.com',
  'https://example.com:8000','https://example.com\\@other.com','https://localhost','https://example.com/\na',
  'https://127.0.0.1', 'https://example.com%2f@other.com'])
  rejects(author, 'communityPublish', [{ ...next, baseVersion: 3, actions: [{ label: 'x', url }] }], /^invalid_argument:/);
for (const bad of [{ id: '__proto__' }, { alias: 'person@example.com' }, { name: '  ' },
  { actions: [] }, { actions: [{ type: 'script', label: 'x' }] },
  { actions: [{ type: 'timer', label: 'x', seconds: 0 }] }, { actions: Array(7).fill(draft.actions[0]) }])
  rejects(author, 'communityPublish', [{ ...draft, ...bad }], /^invalid_argument:/);
env.COMMUNITY_.perAuthor = 1;
rejects(author, 'communityPublish', [{ ...draft, id: '2'.repeat(32) }], /^busy:/);
env.COMMUNITY_.authorBytes = 1;
rejects(author, 'communityPublish', [{ ...next, baseVersion: 3 }], /^busy:/);
env.COMMUNITY_.catalogBytes = 1;
rejects(reader, 'communityPublish', [{ ...draft, id: '3'.repeat(32) }], /^busy:/);
env.COMMUNITY_.installed = 0;
rejects(author, 'communityInstall', [id, 3], /^busy:/);
assert.equal(list(reader).modules[0].version, 3);
console.log('PASS  community auth, public fields, immutable releases, retries, pins, widget sync, install counts, ownership and limits');
