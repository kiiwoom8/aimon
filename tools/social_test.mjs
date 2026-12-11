// Offline test of server/Social.js (docs/SERVER.md "Species ideas") against the real server code, run in memory like
// ops_test.mjs, with every server file loaded: the nickname, species ideas (3 a week, review, reports hide after 3
// accounts, delete), privacy (no address or account id reaches another account), export and deletion, and what is left
// of the removed friends: no web call, empty answers for old devices, old friend links dropped. No live server is touched.
//
//     node tools/social_test.mjs
import assert from 'node:assert/strict';
import { createHash, createHmac, randomUUID } from 'node:crypto';
import { readFileSync, readdirSync } from 'node:fs';
import vm from 'node:vm';

const BACKUP = 'cd'.repeat(32), SECRET = 'ab'.repeat(32);
const data = new Map(), cache = new Map();
const props = {
  getProperty: k => data.get(k) ?? null,
  setProperty: (k, v) => { assert.ok(Buffer.byteLength(v) < 9000, 'a property over 9 KB: ' + k); data.set(k, v); },
  setProperties: batch => Object.entries(batch).forEach(([k, v]) => props.setProperty(k, v)),
  deleteProperty: k => data.delete(k),
  getKeys: () => [...data.keys()],
  getProperties: () => Object.fromEntries(data)
};
const sha = text => createHash('sha256').update(text, 'utf8').digest('hex');
const env = vm.createContext({
  ADMIN_HASHES: [sha('owner@example.com')], LOGIN_SECRET: SECRET, BACKUP_SECRET: BACKUP,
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
    computeHmacSha256Signature: (text, key) => [...createHmac('sha256', key).update(text).digest()],
    // Asia/Seoul is UTC+9 all year
    formatDate: (d, zone, fmt) => new Date(d.getTime() + 9 * 3600000).toISOString().slice(0, 10),
    newBlob: text => ({ getBytes: () => Buffer.from(text) }),
    getUuid: () => randomUUID(), sleep() {}
  }
});
// every server file, the way Apps Script loads them (one scope)
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);
const loaded = readdirSync(new URL('../server/', import.meta.url)).filter(f => f.endsWith('.js')).map(f => f.slice(0, -3));
for (const f of loaded) assert.ok(['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Social', 'Parcel', 'Notes', 'Alarms', 'Links', 'Cal', 'Plus', 'I18n'].includes(f), 'server/' + f + '.js is not loaded by this test');

let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(JSON.parse(JSON.stringify(a)), b, msg); checks++; };
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const refuses = (fn, re, msg) => { assert.throws(fn, e => re.test(String(e.message)), msg); checks++; };
const fresh0 = () => { for (const k of [...cache.keys()]) if (k.startsWith('rl:')) cache.delete(k); };
const J = v => JSON.parse(JSON.stringify(v));

let clock = Date.now();
const RealDate = Date;
vm.runInContext('Date = ' + 'class extends Date { constructor(...a) { super(...(a.length ? a : [globalThis.__now])); } static now() { return globalThis.__now; } }', env);
const setNow = t => { env.__now = t; clock = t; };
setNow(RealDate.now());
const later = ms => setNow(clock + ms);

function makeAccount(name, email, opts = {}) {
  const aid = sha(name).slice(0, 16), key = 'ak1.' + sha(name + 'k'), id = 'pc:' + name;
  env.write_('a:' + aid, { email, c: 5, devs: { [id]: { kind: 'pc', name: 'PC', k: sha(key), c: 1, s: 2 } }, relay: 'ee'.repeat(32) });
  env.write_('d:' + sha(key), { a: aid, id });
  props.setProperty(env.googleKey_(email), aid);
  props.setProperty('q:' + aid, '7');
  if (opts.egg) env.write_(env.docKey_(aid, 'aimons'), { seq: 1, value: { active: 'a1', n: 1, list: [{ id: 'a1', line: 'nyamo', start: 0, bank: 0, since: 0, born: 1 }] }, at: 1, by: 'x' });
  if (opts.food) env.write_(env.docKey_(aid, 'inventory'), { seq: 1, value: { items: { food: opts.food } }, at: 1, by: 'server' });
  env.write_(env.docKey_(aid, 'wallet'), { seq: 1, value: { coins: 50, n: 1, expPaid: 0 }, at: 1, by: 'server' });
  env.write_(env.docKey_(aid, 'ledger'), { seq: 1, value: { entries: [{ n: 1, at: 1, kind: 'grant', delta: 50, bal: 50 }] }, at: 1, by: 'server' });
  return { aid, key, id, token: env.newWebSession_(aid), email };
}
// the burst limits (cache counters) are cleared before each call, except in the one test of them
let bursts = false;
const fresh = () => { if (!bursts) for (const k of [...cache.keys()]) if (k.startsWith('rl:')) cache.delete(k); };
const web = (acc, fn, ...args) => { fresh(); return J(env.WEB_[fn](acc.token, args)); };
const webErr = (acc, fn, re, ...args) => { fresh(); refuses(() => env.WEB_[fn](acc.token, args), re, fn + ' should be refused'); };
const me = acc => ({ account: acc.aid, device: acc.id, kind: 'pc', name: 'PC', email: acc.email });
const food = acc => ((env.docValue_(acc.aid, 'inventory') || {}).items || {}).food || 0;
const coins = acc => env.walletOf_(acc.aid).coins;

const kim = makeAccount('kim', 'kim@example.com', { food: 10 }), mia = makeAccount('mia', 'mia@example.com', { food: 19 });
const zed = makeAccount('zed', 'zed@example.com'), owner = makeAccount('owner', 'owner@example.com');
const egg = makeAccount('egg', 'egg@example.com', { egg: true });

// ---- nickname: 2-12 characters, no @ (an address must not leak through it); it answers the ideas view
webErr(kim, 'setNick', /닉네임은 2~12자/, 'a');
webErr(kim, 'setNick', /닉네임은 2~12자/, 'kim@example.com');
webErr(kim, 'setNick', /닉네임은 2~12자/, 'x'.repeat(13));
webErr(kim, 'setNick', /닉네임은 2~12자/, 'a\nb');
const nv = web(kim, 'setNick', '  키위   새 ');
eq(nv.nick, '키위 새'); ok(Array.isArray(nv.pub) && Array.isArray(nv.mine), 'setNick answers the ideas view');
web(kim, 'setNick', '키위');
web(mia, 'setNick', '미아'); web(zed, 'setNick', '제드'); web(egg, 'setNick', '알이');

// ---- the friends, the tour and the achievements are gone (2026-12-04)
for (const fn of ['friends', 'friendInvite', 'friendJoin', 'friendRemove', 'friendBlock', 'friendUnblock', 'visitSend', 'visitWave',
  'noteAck', 'giftSend', 'tourDone', 'achvSeen'])
  ok(!(fn in env.WEB_), 'web call ' + fn + ' is still there');
for (const fn of ['friendsView_', 'inviteNew_', 'friendJoin_', 'visitSend_', 'giftSend_', 'achvSync_', 'tourDone_', 'engageView_'])
  ok(typeof env[fn] === 'undefined', fn + ' is still defined');
// old PC and phone builds still poll these: they answer with nothing to show
eq(J(env.API_.socialInbox(me(kim))).visits, []); eq(J(env.API_.socialInbox(me(kim))).notes, []);
eq(J(env.API_.socialAck(me(kim), 'x')).notes, []);
eq(J(env.API_.socialWave(me(kim), 'x')).waved, false);
eq(J(env.API_.achvPending(me(kim))), { items: [], more: 0 });
eq(J(env.API_.achvSeen(me(kim), ['hatch'])), { pending: [] });
eq(J(env.API_.tourDone(me(kim), 'hint')), { web: 1, hint: 1 });
ok(!('engage' in web(kim, 'status')), 'status still has engage');
// a battle and a meal no longer write achievements
ok(!env.docValue_(kim.aid, 'achv'), 'an achv document was written');

// ---- privacy of the social document
refuses(() => env.API_.get(me(kim), 'social'), /names other accounts/, 'get social');
for (const d of ['social', 'inbox', 'achv', 'tour']) refuses(() => env.API_.put(me(kim), d, { friends: [{ a: zed.aid }] }), /server only/, 'put ' + d);
const w = env.API_.wait(me(kim), 0, 0);
ok(!('social' in w.docs), 'wait handed out social');

// ---- an account from before the removal: its friend fields are dropped at the next write
env.commit_(mia.aid, null, [], { social: { nick: '미아', friends: [{ a: kim.aid, at: 1 }, { a: zed.aid, at: 1 }], blocked: [], inv: [['si:x', 1]], vday: '', vn: 2, gday: '', gn: 1, sub: [], reqs: ['r'], log: [{ k: 'gift-in' }] } }, 'test');
env.commit_(zed.aid, null, [], { social: { nick: '제드', friends: [{ a: kim.aid, at: 1 }, { a: mia.aid, at: 1 }], sub: [] } }, 'test');
env.commit_(kim.aid, null, [], { social: { nick: '키위', friends: [{ a: mia.aid, at: 1 }, { a: zed.aid, at: 1 }], sub: [] } }, 'test');
web(mia, 'setNick', '미아야');
eq(Object.keys(env.docValue_(mia.aid, 'social')).sort(), ['nick', 'sub'], 'old friend fields stayed after a write');
// an expired invite code of the removed friends is deleted at the VM's next sync; a live one waits for its expiry
env.write_('si:dead', { a: zed.aid, exp: clock - 1 }); env.write_('si:live', { a: zed.aid, exp: clock + 3600000 });
{
  const ts0 = clock - 5;
  env.API_.socialSync(null, ts0, createHmac('sha256', BACKUP).update('socialsync\n' + ts0).digest('hex'));
  ok(!props.getProperty('si:dead') && props.getProperty('si:live'), 'expired invite codes after a sync');
}

// ---- ideas
const mk = (n = 0) => ({ name: '구름이', desc: '구름을 닮은 포근한 친구', temper: '느긋해요', images: n });
webErr(kim, 'ideaCreate', /글자 수나 문자/, { ...mk(), name: '' });
webErr(kim, 'ideaCreate', /글자 수나 문자/, { ...mk(), desc: 'x'.repeat(301) });
webErr(kim, 'ideaCreate', /3장까지/, mk(4));
const c1 = web(kim, 'ideaCreate', mk(2));
eq(c1.uploads.length, 2); eq(c1.maxBytes, 1048576);
ok(/^[0-9a-f]{16}$/.test(c1.id), 'idea id');
// the ticket is a signature the VM can check with the shared secret
const up = c1.uploads[1];
eq(up.s, createHmac('sha256', BACKUP).update(['idea-up', c1.id, 1, up.e].join('\n')).digest('hex'));
ok(up.e - clock <= 20 * 60000, 'upload ticket lives 20 min');
// private until approved: not in the public list, not even for its author's "public" side, and not before finish
eq(web(zed, 'ideaList').pub, []);
eq(web(kim, 'ideaList').mine, [], 'an unfinished idea is listed');
const fin = web(kim, 'ideaFinish', c1.id, 2);
eq(fin.mine.length, 1); eq(fin.mine[0].st, 'pending'); eq(fin.mine[0].imgs.length, 2);
eq(web(zed, 'ideaList').pub, [], 'a pending idea is public');
webErr(zed, 'ideaFinish', /그런 아이디어는 없어요/, c1.id, 1);
// images of a private idea: only signed links, exactly for the owner and the admin
ok(/^\/social\/img\/[0-9a-f]{16}\/0\?e=\d+&s=[0-9a-f]{64}$/.test(fin.mine[0].imgs[0]), 'image link ' + fin.mine[0].imgs[0]);
// admin only
webErr(kim, 'ideaAdmin', /관리자만/);
webErr(kim, 'ideaReview', /관리자만/, c1.id, 'approve');
const adm = web(owner, 'ideaAdmin');
eq(adm.ideas.length, 1); eq(adm.ideas[0].st, 'pending');
ok(!JSON.stringify(adm).includes('kim@example.com') && !JSON.stringify(adm).includes(kim.aid), 'the admin view shows an address or account id');
webErr(owner, 'ideaReview', /거절하는 이유/, c1.id, 'reject', '');
webErr(owner, 'ideaReview', /승인, 거절/, c1.id, 'burn');
eq(web(owner, 'ideaReview', c1.id, 'reject', '이미 있는 모습이에요').ideas[0].st, 'rejected');
eq(web(kim, 'ideaList').mine[0].reason, '이미 있는 모습이에요');
eq(web(zed, 'ideaList').pub, [], 'a rejected idea is public');
web(owner, 'ideaReview', c1.id, 'approve');
const pub = web(zed, 'ideaList').pub;
eq(pub.length, 1); eq(pub[0].nick, '키위'); eq(pub[0].mine, false);
ok(!JSON.stringify(pub).includes(kim.aid) && !JSON.stringify(pub).includes('kim@'), 'the public list names the author');
// reports: not your own, distinct accounts, hidden at 3
webErr(kim, 'ideaReport', /내 아이디어/, c1.id);
const r1 = web(zed, 'ideaReport', c1.id); eq(r1.pub[0].reported, true);
web(zed, 'ideaReport', c1.id); web(zed, 'ideaReport', c1.id);
eq(web(mia, 'ideaList').pub.length, 1, 'one account reported three times');
web(mia, 'ideaReport', c1.id);
eq(web(egg, 'ideaList').pub.length, 1, 'two accounts');
web(egg, 'ideaReport', c1.id);
eq(web(egg, 'ideaList').pub, [], 'three distinct accounts hide it');
eq(web(kim, 'ideaList').mine[0].hidden, true);
eq(web(owner, 'ideaAdmin').ideas[0].reports, 3);
eq(web(owner, 'ideaAdmin').ideas[0].hidden, true);
web(owner, 'ideaReview', c1.id, 'restore');
eq(web(egg, 'ideaList').pub.length, 1, 'restore shows it again');
// 이달의 아이디어: the admin marks one approved idea per Korea month; everyone sees it; the admin gets the brief for ChatGPT
{
  eq(web(zed, 'ideaList').month.idea, null, 'no pick yet'); eq(web(zed, 'ideaList').month.ym, env.koreaDay_(clock).slice(0, 7));
  ok(!('ideaMonth' in env.API_), 'the pick is a web call');
  webErr(kim, 'ideaMonth', /관리자만/, c1.id);
  webErr(owner, 'ideaMonth', /그런 아이디어는 없어요/, 'f'.repeat(16));
  const pend = web(zed, 'ideaCreate', mk(0)); web(zed, 'ideaFinish', pend.id, 0);
  webErr(owner, 'ideaMonth', /승인된 아이디어만/, pend.id);
  const am = web(owner, 'ideaMonth', c1.id);
  eq(am.month.idea.id, c1.id); eq(am.ideas.find(i => i.id === c1.id).pick, true); eq(am.ideas.find(i => i.id === pend.id).pick, false);
  eq(web(zed, 'ideaList').month.idea.name, '구름이', 'everyone sees the pick of the month');
  eq(web(zed, 'ideaList').pub[0].pick, true, 'and it is marked in the list');
  ok(!('brief' in web(zed, 'ideaList').month), 'the brief is for the admin only');
  const br = am.month.brief;
  eq(br.credit, '키위', 'the submitter nickname is the credit'); eq(br.name, '구름이');
  for (const need of ['Name: 구름이', 'Description: 구름을 닮은 포근한 친구', 'Temper: 느긋해요', 'Reference pictures from the player (2)', '/social/img/' + c1.id + '/1?e=',
    'original design', 'aimon_sheet_canvas.py', 'Nyamo and Dambi', 'Credit: 키위'])
    ok(br.text.includes(need), 'the brief has: ' + need);
  ok(!br.text.includes('kim@') && !br.text.includes(kim.aid), 'the brief names no address or account id');
  // one pick per month: marking another replaces it
  web(owner, 'ideaReview', pend.id, 'approve');
  eq(web(owner, 'ideaMonth', pend.id).month.idea.id, pend.id, 'a second mark replaces the first');
  eq(web(zed, 'ideaList').pub.filter(i => i.pick).length, 1, 'only one pick');
  // a reported (hidden) pick is not shown; taking the mark back clears it; a new month starts empty
  web(owner, 'ideaMonth', c1.id);
  for (const a of [zed, mia, egg]) web(a, 'ideaReport', c1.id);
  eq(web(zed, 'ideaList').month.idea, null, 'a hidden idea is not the pick');
  web(owner, 'ideaReview', c1.id, 'restore');
  eq(web(zed, 'ideaList').month.idea.id, c1.id, 'restored: the pick is back');
  eq(web(owner, 'ideaMonth', '').month.idea, null, 'taking the mark back');
  web(owner, 'ideaMonth', c1.id);
  ok(env.ideaMonthKey_(clock) !== env.ideaMonthKey_(clock + 32 * 86400000), 'the key is the Korea month');
  eq(env.ideaMonthRec_(clock + 32 * 86400000), null, 'a new month has no pick');
  web(zed, 'ideaDelete', pend.id);
}
// weekly limit: 3 per account, deleting does not give one back; 7 days later it frees
const c2 = web(kim, 'ideaCreate', mk(0)); web(kim, 'ideaFinish', c2.id, 0);
const c3 = web(kim, 'ideaCreate', mk(1));
webErr(kim, 'ideaCreate', /일주일에 3개/, mk(0));
web(kim, 'ideaDelete', c3.id);
webErr(kim, 'ideaCreate', /일주일에 3개/, mk(0));
eq(web(kim, 'ideaList').used, 3);
webErr(zed, 'ideaDelete', /그런 아이디어는 없어요/, c2.id);   // someone else's
later(7 * 86400000 + 1000);
ok(web(kim, 'ideaCreate', mk(0)).id, 'a new week');
// an abandoned upload is dropped; the VM syncs the live ids
later(2 * 3600000);
const ts = clock, sync = J(env.API_.socialSync(null, ts, createHmac('sha256', BACKUP).update('socialsync\n' + ts).digest('hex')));
ok(sync.ids.includes(c1.id) && !sync.ids.includes(c3.id), 'sync lists live ids only');
refuses(() => env.API_.socialSync(null, ts, createHmac('sha256', BACKUP).update('socialsync\n' + ts).digest('hex')), /already used/, 'a replayed sync');
refuses(() => env.API_.socialSync(null, clock, 'f'.repeat(64)), /auth:/, 'a forged sync');
// pending limit per account
{
  const p = makeAccount('pend', 'pend@example.com'); web(p, 'setNick', '대기');
  for (let i = 0; i < 3; i++) web(p, 'ideaFinish', web(p, 'ideaCreate', mk(0)).id, 0);
  eq(web(p, 'ideaList').mine.length, 3);
}

// ---- export and deletion cover everything, other accounts keep working
const ex = web(kim, 'exportData');
ok(!ex.documents.social && !ex.documents.inbox && ex.social && ex.social.nick === '키위' && ex.documents.inventory, 'export social summary');
eq(Object.keys(ex.social), ['nick'], 'export names friends');
eq(ex.ideas.length >= 1, true);
ok(ex.ideas.every(i => i.images.every(u => /^\/social\/img\//.test(u))), 'export image links');
const exText = JSON.stringify(web(mia, 'exportData'));
ok(!exText.includes('kim@example.com') && !exText.includes(kim.key) && !exText.includes(kim.aid), 'export leaks another account');
env.write_('si:kim', { a: kim.aid, exp: clock + 3600000 });
webErr(kim, 'deleteAccount', /정확히 입력/, 'x');
web(kim, 'deleteAccount', '계정 삭제');
ok(![...data.keys()].some(k => k.includes(kim.aid)), 'a key of the deleted account stayed');
ok(![...data.keys()].some(k => k.startsWith('si:') && JSON.parse(data.get(k)).a === kim.aid), 'an invite stayed');
ok(![...data.keys()].some(k => k.startsWith('sg:') && JSON.parse(data.get(k)).by === kim.aid), 'an idea stayed');
eq(web(mia, 'ideaList').pub, [], "a deleted account's idea is public");
ok(!JSON.stringify(env.docValue_(zed.aid, 'social')).includes(kim.aid), "an old friend's document still names the deleted account");
eq(env.docValue_(zed.aid, 'social').nick, '제드', 'the old friend kept the nickname');
// account removal through the last device leaving cleans too
{
  const q = makeAccount('quit', 'quit@example.com'); web(q, 'setNick', '떠남');
  env.commit_(q.aid, null, [], { social: { nick: '떠남', friends: [{ a: mia.aid, at: 1 }], sub: [] } }, 'test');
  env.commit_(mia.aid, null, [], { social: { nick: '미아야', friends: [{ a: q.aid, at: 1 }], sub: [] } }, 'test');
  env.API_.forget(me(q), '');
  ok(!JSON.stringify(env.docValue_(mia.aid, 'social')).includes(q.aid), 'forget of the last device left the old link');
}

console.log('social_test: ' + checks + ' checks passed');
