// Offline test of server/Social.js (docs/SERVER.md "Friends, visits, gifts and ideas") against the real server code, run
// in memory like ops_test.mjs, with every server file loaded: nicknames, one-time invites (48 h), friends, remove and
// block, visits (3 a day, 10 minutes, wave back), gifts of food (3 a day, the cap, the inventory, never coins), species
// ideas (3 a week, review, reports hide after 3 accounts, delete), privacy (no address or account id reaches another
// account), export and deletion. No live server is touched.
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
for (const file of ['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Engage', 'Social', 'Parcel', 'I18n'])
  vm.runInContext(readFileSync(new URL('../server/' + file + '.js', import.meta.url), 'utf8'), env);
const loaded = readdirSync(new URL('../server/', import.meta.url)).filter(f => f.endsWith('.js')).map(f => f.slice(0, -3));
for (const f of loaded) assert.ok(['Battle', 'Species', 'Code', 'Pvp', 'Community', 'Ops', 'Engage', 'Social', 'Parcel', 'I18n'].includes(f), 'server/' + f + '.js is not loaded by this test');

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

// ---- nickname: 2-12 characters, no @ (an address must not leak through it)
webErr(kim, 'friendInvite', /먼저 친구들에게 보일 닉네임/);
webErr(kim, 'setNick', /닉네임은 2~12자/, 'a');
webErr(kim, 'setNick', /닉네임은 2~12자/, 'kim@example.com');
webErr(kim, 'setNick', /닉네임은 2~12자/, 'x'.repeat(13));
webErr(kim, 'setNick', /닉네임은 2~12자/, 'a\nb');
eq(web(kim, 'setNick', '  키위   새 ').nick, '키위 새');
web(kim, 'setNick', '키위');
web(mia, 'setNick', '미아'); web(zed, 'setNick', '제드'); web(egg, 'setNick', '알이');

// ---- invites: one time, 48 hours, at most three, never your own
const inv = web(kim, 'friendInvite');
ok(/^[A-Z2-9]{4}-[A-Z2-9]{4}-[A-Z2-9]{4}$/.test(inv.code), 'code format ' + inv.code);
eq(inv.exp - clock, 48 * 3600000, 'invite lives 48 h');
webErr(kim, 'friendJoin', /내 초대 코드/, inv.code);
webErr(mia, 'friendJoin', /초대 코드가 없거나 만료/, 'AAAA-BBBB-CCCC');
webErr(mia, 'friendJoin', /초대 코드가 없거나 만료/, 'short');
const joined = web(mia, 'friendJoin', inv.code.toLowerCase().replace(/-/g, ' '));
eq(joined.joined, true); eq(joined.friends.length, 1); eq(joined.friends[0].nick, '키위');
webErr(zed, 'friendJoin', /초대 코드가 없거나 만료/, inv.code);   // one time
ok(!props.getProperty(env.codeKey_(inv.code.replace(/-/g, ''))), 'a used invite stayed');
eq(web(kim, 'friends').friends.map(f => f.nick), ['미아'], 'friendship is mutual');
// expiry
const old = web(kim, 'friendInvite');
later(48 * 3600000 + 1000);
webErr(zed, 'friendJoin', /초대 코드가 없거나 만료/, old.code);
// three at a time
web(kim, 'friendInvite'); web(kim, 'friendInvite'); web(kim, 'friendInvite');
webErr(kim, 'friendInvite', /3개까지/);
later(48 * 3600000 + 1000);   // they expire; a new one works and the old properties are cleaned
ok(web(kim, 'friendInvite').code, 'a new invite after expiry');
ok(![...data.keys()].some(k => k.startsWith('si:') && JSON.parse(data.get(k)).exp < clock), 'an expired invite property stayed');

// ---- privacy: what another account sees
const seen = JSON.stringify(web(mia, 'friends'));
ok(!seen.includes('kim@example.com') && !seen.includes(kim.aid) && !seen.includes(kim.key), 'address, account id or key leaked: ' + seen);
const f0 = web(mia, 'friends').friends[0];
ok(/^[0-9a-f]{16}$/.test(f0.fid) && f0.fid !== kim.aid, 'fid is opaque');
ok(f0.fid !== web(zed, 'friends').friends[0]?.fid, 'fid differs per viewer');
ok(f0.pet && f0.pet.name && f0.pet.level >= 1 && f0.pet.formName !== undefined, 'friend shows pet name, form, level');
eq(typeof f0.online, 'boolean');
refuses(() => env.API_.get(me(kim), 'social'), /names other accounts/, 'get social');
for (const d of ['social', 'inbox']) refuses(() => env.API_.put(me(kim), d, { friends: [{ a: zed.aid }] }), /server only/, 'put ' + d);
const w = env.API_.wait(me(kim), 0, 0);
ok(!('social' in w.docs), 'wait handed out social');

// ---- visits: 3 a day, 10 minutes, one at a time per friend, never an egg
const mFid = web(kim, 'friends').friends[0].fid;
const v1 = web(kim, 'visitSend', mFid);
eq(v1.sent.until - clock, 10 * 60000);
eq(v1.visitsLeft, 2);
const inbox = J(env.API_.socialInbox(me(mia)));
eq(inbox.visits.length, 1);
const vis = inbox.visits[0];
eq([vis.nick, vis.stage >= 1, vis.until - vis.at], ['키위', true, 600000]);
ok(vis.pet && vis.line && vis.form, 'visit carries pet name, line, form');
ok(!JSON.stringify(inbox).includes(kim.aid) && !JSON.stringify(inbox).includes('kim@'), 'visit leaks the sender');
webErr(kim, 'visitSend', /아직 그 친구네에서 놀고/, mFid);
// wave back: a note for the visitor, once
const waved = J(env.API_.socialWave(me(mia), vis.id));
eq(waved.waved, true);
refuses(() => env.API_.socialWave(me(mia), vis.id), /이미 인사했어요/, 'second wave');
const kn = J(env.API_.socialInbox(me(kim))).notes;
eq(kn.map(n => n.kind), ['friend', 'wave']);   // the friend note from the invite, then the wave
ok(kn[1].text.includes('미아') && kn[1].text.includes('손을 흔들었어요'), 'wave note ' + JSON.stringify(kn));
eq(web(kim, 'noteAck', kn[1].id).notes.map(n => n.kind), ['friend']);
eq(web(kim, 'noteAck', kn[0].id).notes, []);
// expires after 10 minutes
later(10 * 60000 + 1);
eq(J(env.API_.socialInbox(me(mia))).visits.length, 0, 'visit expired');
web(kim, 'visitSend', mFid);
later(10 * 60000 + 1);
web(kim, 'visitSend', mFid);
later(10 * 60000 + 1);
webErr(kim, 'visitSend', /하루 3번|너무 잦아요/, mFid);
// a new Korea day resets the count
later(24 * 3600000);
ok(web(kim, 'visitSend', mFid).sent, 'visits reset the next day');
webErr(kim, 'visitSend', /그런 친구는 없어요/, 'f'.repeat(16));
webErr(egg, 'visitSend', /그런 친구는 없어요/, mFid);
// an egg cannot visit
const ei = web(egg, 'friendInvite'); web(zed, 'friendJoin', ei.code);
webErr(egg, 'visitSend', /알은 놀러 갈 수 없어요/, web(egg, 'friends').friends[0].fid);

// ---- gifts: food only, 3 a day, within the cap, request ids, no coins
const kimCoins = coins(kim), miaCoins = coins(mia);
const g1 = web(kim, 'giftSend', mFid, 1, 'gift-request-0001');
eq([g1.gave, g1.giftsLeft, food(kim), food(mia)], [1, 2, 9, 20]);
const again = web(kim, 'giftSend', mFid, 1, 'gift-request-0001');
eq([again.repeat, food(kim), food(mia)], [true, 9, 20], 'a retried request is the same gift');
webErr(kim, 'giftSend', /밥 창고가 가득/, mFid, 1, 'gift-request-0002');   // mia has 20 = the cap
eq(food(kim), 9, 'a refused gift took food');
webErr(kim, 'giftSend', /1~3개/, mFid, 4, 'gift-request-0003');
webErr(kim, 'giftSend', /1~3개/, mFid, 0, 'gift-request-0003');
webErr(kim, 'giftSend', /요청 번호/, mFid, 1, 'x');
webErr(kim, 'giftSend', /그런 친구는 없어요/, 'f'.repeat(16), 1, 'gift-request-0004');
// mia eats, so there is room again; the day's total is 3
env.commit_(mia.aid, null, [], { inventory: { items: { food: 5 } } }, 'test');
ok(web(kim, 'giftSend', mFid, 2, 'gift-request-0005').gave === 2, 'second gift');
webErr(kim, 'giftSend', /하루 3개/, mFid, 1, 'gift-request-0006');
eq([food(kim), food(mia)], [7, 7]);
// the cap trims a gift to what fits and the sender pays only that
env.commit_(mia.aid, null, [], { inventory: { items: { food: 19 } } }, 'test');
later(24 * 3600000);
const g3 = web(kim, 'giftSend', mFid, 3, 'gift-request-0007');
eq([g3.gave, food(kim), food(mia)], [1, 6, 20], 'a gift is cut to the cap');
// the note card and the log
const notes = J(env.API_.socialInbox(me(mia))).notes.filter(n => n.kind === 'gift');
ok(notes.length >= 1 && notes[notes.length - 1].text.includes('키위') && notes[notes.length - 1].n === 1, 'gift note');
eq([coins(kim), coins(mia)], [kimCoins, miaCoins], 'a gift moved coins');
eq(env.docValue_(kim.aid, 'ledger').entries.length, 1, 'the coin ledger changed');
ok(env.docValue_(kim.aid, 'social').log.some(l => l.k === 'gift-out') && env.docValue_(mia.aid, 'social').log.some(l => l.k === 'gift-in'), 'item log');
// no coin function between accounts exists
ok(!Object.keys(env.WEB_).some(k => /coin|transfer|pay/i.test(k) && /gift|send|friend/i.test(k)), 'a coin transfer function');

// ---- remove and block
const zFid = web(zed, 'friends').friends.length;   // zed is friends with egg only
eq(zFid, 1);
const eFid = web(egg, 'friends').friends[0].fid;
eq(web(egg, 'friendRemove', eFid).friends, []);
eq(web(zed, 'friends').friends, [], 'removal is mutual');
webErr(egg, 'friendRemove', /그런 친구는 없어요/, eFid);
// block: the friend is removed, cannot be invited again, and the block is not revealed
const z2 = web(mia, 'friendInvite'); web(zed, 'friendJoin', z2.code);
const zFid2 = web(mia, 'friends').friends.find(f => f.nick === '제드').fid;
const bl = web(mia, 'friendBlock', zFid2);
eq(bl.blocked.map(b => b.nick), ['제드']);
ok(!bl.friends.some(f => f.nick === '제드'), 'a blocked friend stayed');
const z3 = web(zed, 'friendInvite');
webErr(mia, 'friendJoin', /초대 코드가 없거나 만료/, z3.code);   // blocked: looks like a dead code
const m4 = web(mia, 'friendInvite');
webErr(zed, 'friendJoin', /초대 코드가 없거나 만료/, m4.code);    // they cannot join the blocker either
eq(web(mia, 'friendUnblock', bl.blocked[0].fid).blocked, []);
ok(web(zed, 'friendJoin', m4.code).joined, 'after unblock');
// friends cap
{
  const big = makeAccount('big', 'big@example.com'); web(big, 'setNick', '큰손');
  for (let i = 0; i < 20; i++) {
    const a = makeAccount('f' + i, 'f' + i + '@example.com'); web(a, 'setNick', '친구' + i);
    web(a, 'friendJoin', web(big, 'friendInvite').code);
    // invites are limited to three unused ones, each is used at once
  }
  const last = makeAccount('last', 'last@example.com'); web(last, 'setNick', '끝점');
  webErr(last, 'friendJoin', /상대방의 친구가 가득/, web(big, 'friendInvite').code);
  const l2 = makeAccount('last2', 'last2@example.com'); web(l2, 'setNick', '끝둘이');
  webErr(big, 'friendJoin', /20명까지/, web(l2, 'friendInvite').code);
}

// ---- rate limits (bursts)
{
  const spam = makeAccount('spam', 'spam@example.com'); web(spam, 'setNick', '스팸');
  let limited = 0;
  bursts = true; fresh0();
  for (let i = 0; i < 12; i++) { try { env.WEB_.friendJoin(spam.token, ['ABCD-EFGH-JKMN']); } catch (e) { if (/busy:/.test(e.message)) limited++; } }
  ok(limited > 0, 'friendJoin is not rate limited');
  // the same for visits and gifts: a burst is refused even while the daily caps allow it
  const hFid = web(mia, 'friends').friends[0].fid;
  let v = 0, g = 0;
  for (let i = 0; i < 8; i++) {
    try { env.WEB_.visitSend(mia.token, [hFid]); } catch (e) { if (/잦아요/.test(e.message)) v++; }
    try { env.WEB_.giftSend(mia.token, [hFid, 1, 'burst-gift-' + i + 'xxxx']); } catch (e) { if (/잦아요/.test(e.message)) g++; }
  }
  ok(v > 0 && g > 0, 'visit or gift burst not limited: ' + v + ' ' + g);
  bursts = false;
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
ok(!ex.documents.social && !ex.documents.inbox && ex.social && ex.social.nick && ex.documents.inventory, 'export social summary');
eq(ex.ideas.length >= 1, true);
ok(ex.ideas.every(i => i.images.every(u => /^\/social\/img\//.test(u))), 'export image links');
const exText = JSON.stringify(web(mia, 'exportData'));
ok(!exText.includes('kim@example.com') && !exText.includes(kim.key), 'export leaks another account');
const before = web(mia, 'friends').friends.length;
ok(before >= 1, 'mia has friends');
web(kim, 'friendInvite');
webErr(kim, 'deleteAccount', /정확히 입력/, 'x');
web(kim, 'deleteAccount', '계정 삭제');
ok(![...data.keys()].some(k => k.includes(kim.aid)), 'a key of the deleted account stayed');
ok(![...data.keys()].some(k => k.startsWith('si:') && JSON.parse(data.get(k)).a === kim.aid), 'an invite stayed');
ok(![...data.keys()].some(k => k.startsWith('sg:') && JSON.parse(data.get(k)).by === kim.aid), 'an idea stayed');
eq(web(mia, 'friends').friends.length, before - 1, 'the deleted friend left the list');
eq(web(mia, 'ideaList').pub, [], "a deleted account's idea is public");
ok(JSON.stringify(env.docValue_(mia.aid, 'social')).includes(kim.aid) === false, "the friend's list still names the deleted account");
// account removal through the last device leaving cleans too
{
  const q = makeAccount('quit', 'quit@example.com'); web(q, 'setNick', '떠남');
  web(mia, 'friendJoin', web(q, 'friendInvite').code);
  const n = web(mia, 'friends').friends.length;
  env.API_.forget(me(q), '');
  eq(web(mia, 'friends').friends.length, n - 1, 'forget of the last device');
}

console.log('social_test: ' + checks + ' checks passed');
