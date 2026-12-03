/* Friends, visits, gifts and community species ideas (docs/SERVER.md "Friends, visits, gifts and ideas").
 *
 * One scope with Code.js, Pvp.js and Ops.js. The server decides everything that crosses accounts: a client names a
 * friend by an opaque `fid` (never an account id or address) and never sends an amount. Documents written here, by the
 * server only (SERVER_DOCS_, `put` refuses them):
 *   social  {nick, friends: [{a, at}], blocked: [{a, nick}], inv: [[hash, exp]], vday, vn, gday, gn, sub: [ms], reqs, log}
 *           the account's own side of every relation; `get` and `wait` never hand it out (it names other accounts)
 *   inbox   {visits: [{id, fid, nick, pet, line, form, stage, level, at, until, wave}], notes: [{id, kind, nick, text, at}]}
 *           what other accounts left for this one: a visiting pet, a gift note, a wave; the devices read it (socialInbox)
 * Properties outside the documents: `si:<hash(code)>` one-time invite {a, exp}; `sg:<id>` a community idea.
 * Another account never sees an email address: friends see a nickname the user picked, their pet's name, form and
 * level. No coin ever moves between accounts (anti-laundering): a gift is food from one inventory to another.
 * Images of ideas live on the VM (web/social.py); this file only signs short tickets for it and lists what is live.
 *
 * Every user-facing sentence of this file is in SOCIAL_TEXT_ (one table, for a later translation). */

var SOCIAL_ = {
  NICK_MIN: 2, NICK_MAX: 12,
  FRIENDS_MAX: 20, BLOCKED_MAX: 30,
  INVITE_TTL: 48 * 3600000, INVITES_MAX: 3,
  VISIT_MS: 10 * 60000, VISITS_PER_DAY: 3, VISITS_IN_MAX: 6,
  GIFT_PER_DAY: 3,                       // food items a day, over all friends
  NOTES_MAX: 8, NOTE_TTL: 7 * 86400000,
  LOG_MAX: 8, REQS_MAX: 10,
  IDEA_NAME: 24, IDEA_DESC: 300, IDEA_TEMPER: 40, IDEA_IMAGES: 3, IDEA_IMAGE_BYTES: 1048576,
  IDEA_PER_WEEK: 3, IDEA_LIVE_MAX: 120, IDEA_PENDING_PER_ACCOUNT: 6, IDEA_REPORTS: 3, IDEA_REASON: 120,
  IDEA_READY_MS: 3600000,                // an idea whose images were never confirmed is dropped after an hour
  UP_TTL: 20 * 60000, IMG_TTL: 3600000, EXPORT_IMG_TTL: 86400000,
  SYNC_TTL: 300000,
  CODE_ALPHABET: 'ABCDEFGHJKMNPQRSTVWXYZ23456789'
};

var SOCIAL_TEXT_ = {
  nickNeeded: '먼저 친구들에게 보일 닉네임을 정해 주세요',
  nickBad: '닉네임은 2~12자로 지어 주세요. @와 줄바꿈은 쓸 수 없어요',
  nickSaved: '닉네임을 바꿨어요',
  inviteLimit: '초대 코드는 한 번에 3개까지 만들 수 있어요. 쓰지 않은 코드가 만료되면 다시 만들어요',
  inviteGone: '초대 코드가 없거나 만료됐어요',
  inviteSelf: '내 초대 코드예요. 친구에게 보내 주세요',
  friendsFull: '친구는 20명까지 사귈 수 있어요',
  friendsFullOther: '상대방의 친구가 가득 찼어요',
  alreadyFriends: '이미 친구예요',
  noFriend: '그런 친구는 없어요',
  blockedMax: '차단 목록이 가득 찼어요',
  joined: '친구가 됐어요',
  joinedNote: '님이 친구가 됐어요',
  visitEgg: '알은 놀러 갈 수 없어요. 부화하면 보내 주세요',
  visitDay: '오늘은 놀러 보낼 수 있는 횟수를 다 썼어요 (하루 3번)',
  visitThere: '아직 그 친구네에서 놀고 있어요',
  visitBusy: '친구네가 지금 북적여요. 조금 있다가 다시 보내 주세요',
  visitSent: '놀러 보냈어요. 10분 동안 놀다 와요',
  waveNone: '이미 끝난 방문이에요',
  waveDone: '이미 인사했어요',
  waveNote: '이(가) 손을 흔들었어요',
  giftNeedReq: '선물에는 요청 번호가 필요해요',
  giftCount: '밥은 한 번에 1~3개를 보낼 수 있어요',
  giftDay: '오늘은 밥을 더 보낼 수 없어요 (하루 3개)',
  giftNone: '보낼 밥이 없어요. 상점에서 밥을 사 오세요',
  giftFull: '받는 친구의 밥 창고가 가득해요',
  giftSent: '밥을 보냈어요',
  giftNote: '이(가) 밥을 보냈어요',
  ideaText: '이름, 설명, 성격의 글자 수나 문자를 확인하세요',
  ideaImages: '그림은 3장까지 올릴 수 있어요',
  ideaWeek: '아이디어는 일주일에 3개까지 낼 수 있어요',
  ideaPending: '검토를 기다리는 아이디어가 너무 많아요. 결과가 나온 뒤에 내 주세요',
  ideaFull: '지금은 아이디어를 더 받을 수 없어요',
  ideaGone: '그런 아이디어는 없어요',
  ideaOwn: '내 아이디어에는 신고할 수 없어요',
  ideaReported: '신고했어요. 여러 명이 신고하면 목록에서 숨겨져요',
  ideaVerdict: '승인, 거절, 복구, 삭제 중 하나여야 해요',
  ideaReason: '거절하는 이유를 적어 주세요',
  adminOnly: '관리자만 할 수 있어요'
};

function socialErr_(kind, key) { return new Error(kind + ': ' + SOCIAL_TEXT_[key]); }

/* ---------------------------------------------------------------- helpers */

function socialToday_() { return koreaDay_(Date.now()); }

/* the account's own `social` document with every field present (never written until something changes) */
function socialOf_(aid, keepDays) {
  var v = docValue_(aid, 'social') || {};
  var s = {
    nick: String(v.nick || ''),
    friends: Array.isArray(v.friends) ? v.friends : [],
    blocked: Array.isArray(v.blocked) ? v.blocked : [],
    inv: Array.isArray(v.inv) ? v.inv : [],
    vday: String(v.vday || ''), vn: Math.floor(Number(v.vn) || 0),
    gday: String(v.gday || ''), gn: Math.floor(Number(v.gn) || 0),
    sub: Array.isArray(v.sub) ? v.sub : [],
    reqs: Array.isArray(v.reqs) ? v.reqs : [],
    log: Array.isArray(v.log) ? v.log : []
  };
  if (keepDays) return s;   // the purge does not need the day counters
  var today = socialToday_();
  if (s.vday !== today) { s.vday = today; s.vn = 0; }
  if (s.gday !== today) { s.gday = today; s.gn = 0; }
  return s;
}

function inboxOf_(aid, now) {
  var v = docValue_(aid, 'inbox') || {};
  return {
    visits: (Array.isArray(v.visits) ? v.visits : []).filter(function (x) { return Number(x.until) > now; }),
    notes: (Array.isArray(v.notes) ? v.notes : []).filter(function (x) { return Number(x.at) > now - SOCIAL_.NOTE_TTL; })
  };
}

/* the friend's id as `viewer` sees it: opaque, different for each viewer, never an account id */
function fid_(viewer, other) { return hash_('fid\n' + viewer + '\n' + other).slice(0, 16); }

function friendOf_(soc, viewer, fid) {
  fid = String(fid || '');
  for (var i = 0; i < soc.friends.length; i++) if (fid_(viewer, soc.friends[i].a) === fid) return soc.friends[i];
  return null;
}

function socialNick_(raw) {
  var s = String(raw === undefined || raw === null ? '' : raw);
  if (/[\u0000-\u001f\u007f-\u009f‪-‮⁦-⁩@]/.test(s)) throw socialErr_('invalid_argument', 'nickBad');
  s = s.trim().replace(/\s+/g, ' ');
  var n = Array.from(s).length;
  if (n < SOCIAL_.NICK_MIN || n > SOCIAL_.NICK_MAX) throw socialErr_('invalid_argument', 'nickBad');
  return s;
}

/* what a friend sees of a pet: its name, form and level (and the picture's line / form / stage) */
function pubPet_(aid) {
  var doc = aimonsOf_(aid), presExp = Number(presence_(aid).exp) || 0, p = null;
  doc.list.forEach(function (x) { if (x.id === doc.active) p = x; });
  if (!p) return null;
  var v = petView_(p, presExp, Date.now());
  return { name: v.displayName, line: v.line, form: v.form, formName: v.formName, stage: v.stage, level: v.level };
}

function anyOnline_(aid, now) {
  var acct = read_('a:' + aid);
  if (!acct) return false;
  return Object.keys(acct.devs).some(function (id) { return online_(id, now); });
}

function socialSave_(aid, soc, inbox, by) {
  var docs = {};
  if (soc) {
    soc.log = soc.log.slice(-SOCIAL_.LOG_MAX);
    soc.reqs = soc.reqs.slice(-SOCIAL_.REQS_MAX);
    docs.social = soc;
  }
  if (inbox) {
    inbox.visits = inbox.visits.slice(-SOCIAL_.VISITS_IN_MAX);
    inbox.notes = inbox.notes.slice(-SOCIAL_.NOTES_MAX);
    docs.inbox = inbox;
  }
  commit_(aid, null, [], docs, by || 'social');
}

function addNote_(inbox, kind, nick, text, extra) {
  var n = { id: random_().slice(0, 12), kind: kind, nick: nick, text: text, at: Date.now() };
  Object.keys(extra || {}).forEach(function (k) { n[k] = extra[k]; });
  inbox.notes.push(n);
}

/* ---------------------------------------------------------------- the friends view */

function friendsView_(aid) {
  var now = Date.now(), soc = socialOf_(aid), inbox = inboxOf_(aid, now), friends = [];
  soc.friends.forEach(function (f) {
    if (!read_('a:' + f.a)) return;   // an account that was deleted
    var theirs = socialOf_(f.a);
    friends.push({ fid: fid_(aid, f.a), nick: theirs.nick || '친구', pet: pubPet_(f.a), online: anyOnline_(f.a, now), since: f.at });
  });
  var items = ((docValue_(aid, 'inventory') || {}).items) || {};
  var left = function (n, max) { return Math.max(0, max - n); };
  return {
    now: now, nick: soc.nick, max: SOCIAL_.FRIENDS_MAX, friends: friends,
    blocked: soc.blocked.map(function (b) { return { fid: fid_(aid, b.a), nick: b.nick || '' }; }),
    invites: soc.inv.filter(function (x) { return Number(x[1]) > now; }).map(function (x) { return { exp: x[1] }; }),
    visitsLeft: left(soc.vn, SOCIAL_.VISITS_PER_DAY), visitMs: SOCIAL_.VISIT_MS,
    giftsLeft: left(soc.gn, SOCIAL_.GIFT_PER_DAY), food: foodCount_(aid), foodMax: PVP_.FOOD_MAX,
    pet: pubPet_(aid), visits: inbox.visits, notes: inbox.notes
  };
}

/* the devices' light read: what the PC and the phone show beside the pet */
function socialInbox_(aid, by) {
  rateLimit_('social', aid, by);
  var now = Date.now(), inbox = inboxOf_(aid, now);
  return { now: now, visits: inbox.visits, notes: inbox.notes };
}

/* ---------------------------------------------------------------- nickname and invites */

function setNick_(aid, by, nick) {
  rateLimit_('socialset', aid, by);
  nick = socialNick_(nick);
  locked_(function () {
    var soc = socialOf_(aid);
    if (soc.nick === nick) return;
    soc.nick = nick;
    socialSave_(aid, soc, null, by);
  });
  return friendsView_(aid);
}

function newCode_() {
  var s = '', al = SOCIAL_.CODE_ALPHABET, r = random_();
  for (var i = 0; i < 12; i++) s += al.charAt(parseInt(r.substr(i * 2, 2), 16) % al.length);
  return s;
}

function codeNorm_(raw) { return String(raw || '').toUpperCase().replace(/[^A-Z0-9]/g, ''); }
function codeKey_(code) { return 'si:' + hash_('invite\n' + code); }
function codeShow_(code) { return code.replace(/(.{4})(?=.)/g, '$1-'); }

/* a one-time invite code (valid 48 hours, once); at most 3 unused ones at a time */
function inviteNew_(aid, by) {
  rateLimit_('friendinvite', aid, by);
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid);
    if (!soc.nick) throw socialErr_('invalid_argument', 'nickNeeded');
    soc.inv = soc.inv.filter(function (x) {
      var live = Number(x[1]) > now && read_(x[0]);
      if (!live) props_().deleteProperty(x[0]);
      return live;
    });
    if (soc.inv.length >= SOCIAL_.INVITES_MAX) throw socialErr_('busy', 'inviteLimit');
    var code = newCode_(), key = codeKey_(code), exp = now + SOCIAL_.INVITE_TTL;
    write_(key, { a: aid, exp: exp });
    soc.inv.push([key, exp]);
    socialSave_(aid, soc, null, by);
    return { code: codeShow_(code), exp: exp, view: friendsView_(aid) };
  });
}

function friendJoin_(aid, by, rawCode) {
  rateLimit_('friendjoin', aid, by);
  var code = codeNorm_(rawCode);
  if (code.length !== 12) throw socialErr_('invalid_argument', 'inviteGone');
  return locked_(function () {
    var now = Date.now(), key = codeKey_(code), inv = read_(key), mine = socialOf_(aid);
    if (!mine.nick) throw socialErr_('invalid_argument', 'nickNeeded');
    if (!inv || Number(inv.exp) <= now || !read_('a:' + inv.a)) throw socialErr_('invalid_argument', 'inviteGone');
    var other = inv.a;
    if (other === aid) throw socialErr_('invalid_argument', 'inviteSelf');
    var theirs = socialOf_(other), blocks = function (s, a) { return s.blocked.some(function (b) { return b.a === a; }); };
    // a block is never revealed: the code just looks gone
    if (blocks(mine, other) || blocks(theirs, aid)) throw socialErr_('invalid_argument', 'inviteGone');
    var had = mine.friends.some(function (f) { return f.a === other; });
    if (!had) {
      if (mine.friends.length >= SOCIAL_.FRIENDS_MAX) throw socialErr_('invalid_argument', 'friendsFull');
      if (theirs.friends.length >= SOCIAL_.FRIENDS_MAX) throw socialErr_('invalid_argument', 'friendsFullOther');
      mine.friends.push({ a: other, at: now });
      if (!theirs.friends.some(function (f) { return f.a === aid; })) theirs.friends.push({ a: aid, at: now });
    }
    theirs.inv = theirs.inv.filter(function (x) { return x[0] !== key; });
    props_().deleteProperty(key);   // one time
    var tin = inboxOf_(other, now);
    if (!had) addNote_(tin, 'friend', mine.nick, mine.nick + SOCIAL_TEXT_.joinedNote);
    socialSave_(aid, mine, null, by);
    socialSave_(other, theirs, tin, by);
    var v = friendsView_(aid);
    v.joined = !had;
    return v;
  });
}

/* removes the friendship on both sides (and the visits between them) */
function dropFriend_(aid, other, by, now) {
  var mine = socialOf_(aid), theirs = socialOf_(other);
  mine.friends = mine.friends.filter(function (f) { return f.a !== other; });
  theirs.friends = theirs.friends.filter(function (f) { return f.a !== aid; });
  var mi = inboxOf_(aid, now), ti = inboxOf_(other, now);
  mi.visits = mi.visits.filter(function (x) { return x.fid !== fid_(aid, other); });
  ti.visits = ti.visits.filter(function (x) { return x.fid !== fid_(other, aid); });
  return { mine: mine, theirs: theirs, mi: mi, ti: ti };
}

function friendRemove_(aid, by, fid, block) {
  rateLimit_('friendinvite', aid, by);
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid), f = friendOf_(soc, aid, fid);
    if (!f) throw socialErr_('not_found', 'noFriend');
    var r = dropFriend_(aid, f.a, by, now);
    if (block) {
      if (r.mine.blocked.length >= SOCIAL_.BLOCKED_MAX) throw socialErr_('busy', 'blockedMax');
      r.mine.blocked.push({ a: f.a, nick: socialOf_(f.a).nick || '' });
    }
    socialSave_(aid, r.mine, r.mi, by);
    if (read_('a:' + f.a)) socialSave_(f.a, r.theirs, r.ti, by);
    return friendsView_(aid);
  });
}

function friendUnblock_(aid, by, fid) {
  rateLimit_('friendinvite', aid, by);
  return locked_(function () {
    var soc = socialOf_(aid), n = soc.blocked.length;
    soc.blocked = soc.blocked.filter(function (b) { return fid_(aid, b.a) !== String(fid || ''); });
    if (soc.blocked.length !== n) socialSave_(aid, soc, null, by);
    return friendsView_(aid);
  });
}

/* ---------------------------------------------------------------- visits */

/* sends the active Aimon to a friend for 10 minutes: the friend's devices show a card with her name, form and level */
function visitSend_(aid, by, fid) {
  rateLimit_('visit', aid, by);
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid), f = friendOf_(soc, aid, fid);
    if (!f || !read_('a:' + f.a)) throw socialErr_('not_found', 'noFriend');
    var pet = pubPet_(aid);
    if (!pet || pet.stage === 0) throw socialErr_('invalid_argument', 'visitEgg');
    if (soc.vn >= SOCIAL_.VISITS_PER_DAY) throw socialErr_('busy', 'visitDay');
    var theirs = inboxOf_(f.a, now), mineFid = fid_(f.a, aid);
    if (theirs.visits.some(function (x) { return x.fid === mineFid; })) throw socialErr_('busy', 'visitThere');
    if (theirs.visits.length >= SOCIAL_.VISITS_IN_MAX) throw socialErr_('busy', 'visitBusy');
    theirs.visits.push({ id: random_().slice(0, 12), fid: mineFid, nick: soc.nick || '친구', pet: pet.name, line: pet.line,
      form: pet.form, stage: pet.stage, level: pet.level, at: now, until: now + SOCIAL_.VISIT_MS, wave: 0 });
    soc.vn += 1;
    socialSave_(aid, soc, null, by);
    socialSave_(f.a, null, theirs, by);
    var v = friendsView_(aid);
    v.sent = { until: now + SOCIAL_.VISIT_MS };
    return v;
  });
}

/* the host waves back at a visiting pet: its owner gets a note */
function visitWave_(aid, by, visitId) {
  rateLimit_('wave', aid, by);
  return locked_(function () {
    var now = Date.now(), inbox = inboxOf_(aid, now), vis = null, soc = socialOf_(aid);
    inbox.visits.forEach(function (x) { if (x.id === String(visitId || '')) vis = x; });
    if (!vis) throw socialErr_('not_found', 'waveNone');
    if (vis.wave) throw socialErr_('busy', 'waveDone');
    vis.wave = 1;
    var f = friendOf_(soc, aid, vis.fid);   // the visitor must still be a friend
    if (f && read_('a:' + f.a)) {
      var ti = inboxOf_(f.a, now);
      addNote_(ti, 'wave', soc.nick || '친구', (soc.nick || '친구') + SOCIAL_TEXT_.waveNote);
      socialSave_(f.a, null, ti, by);
    }
    socialSave_(aid, null, inbox, by);
    return { waved: true, visits: inbox.visits, notes: inbox.notes, now: now };
  });
}

/* a note card seen and closed */
function noteAck_(aid, by, id) {
  rateLimit_('social', aid, by);
  return locked_(function () {
    var now = Date.now(), inbox = inboxOf_(aid, now), n = inbox.notes.length;
    inbox.notes = inbox.notes.filter(function (x) { return x.id !== String(id || ''); });
    if (inbox.notes.length !== n) socialSave_(aid, null, inbox, by);
    return { visits: inbox.visits, notes: inbox.notes, now: now };
  });
}

/* ---------------------------------------------------------------- gifts of food */

/* 1-3 food from my stock to a friend's, within their cap; never coins. A request id makes a retry the same gift. */
function giftSend_(aid, by, fid, n, req) {
  rateLimit_('gift', aid, by);
  req = String(req || '');
  if (!/^[0-9A-Za-z_-]{8,64}$/.test(req)) throw socialErr_('invalid_argument', 'giftNeedReq');
  n = Math.floor(Number(n));
  if (!(n >= 1 && n <= SOCIAL_.GIFT_PER_DAY)) throw socialErr_('invalid_argument', 'giftCount');
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid), f = friendOf_(soc, aid, fid);
    if (soc.reqs.indexOf(req) >= 0) { var again = friendsView_(aid); again.repeat = true; return again; }
    if (!f || !read_('a:' + f.a)) throw socialErr_('not_found', 'noFriend');
    if (soc.gn + n > SOCIAL_.GIFT_PER_DAY) throw socialErr_('busy', 'giftDay');
    var stock = foodCount_(aid);
    if (stock < n) throw socialErr_('invalid_argument', 'giftNone');
    var theirStock = foodCount_(f.a), room = PVP_.FOOD_MAX - theirStock, give = Math.min(n, room);
    if (give < 1) throw socialErr_('invalid_argument', 'giftFull');
    // the sender pays first, the friend is credited second: a failure between loses food, never makes it
    var mine = ((docValue_(aid, 'inventory') || {}).items) || {};
    mine.food = stock - give;
    if (!mine.food) delete mine.food;
    soc.gn += give;
    soc.reqs.push(req);
    soc.log.push({ at: now, k: 'gift-out', n: give });
    soc.reqs = soc.reqs.slice(-SOCIAL_.REQS_MAX);
    soc.log = soc.log.slice(-SOCIAL_.LOG_MAX);
    commit_(aid, null, [], { inventory: { items: mine }, social: soc }, by);
    var theirItems = ((docValue_(f.a, 'inventory') || {}).items) || {}, theirSoc = socialOf_(f.a), ti = inboxOf_(f.a, now);
    theirItems.food = theirStock + give;
    theirSoc.log.push({ at: now, k: 'gift-in', n: give });
    theirSoc.log = theirSoc.log.slice(-SOCIAL_.LOG_MAX);
    addNote_(ti, 'gift', soc.nick || '친구', (soc.nick || '친구') + SOCIAL_TEXT_.giftNote + ' (' + give + '개)', { n: give });
    ti.visits = ti.visits.slice(-SOCIAL_.VISITS_IN_MAX);
    ti.notes = ti.notes.slice(-SOCIAL_.NOTES_MAX);
    commit_(f.a, null, [], { inventory: { items: theirItems }, social: theirSoc, inbox: ti }, by);
    var v = friendsView_(aid);
    v.gave = give;
    return v;
  });
}

/* ---------------------------------------------------------------- community species ideas */

function ideaText_(s, max, optional) {
  s = String(s === undefined || s === null ? '' : s);
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f‪-‮⁦-⁩]/.test(s)) throw socialErr_('invalid_argument', 'ideaText');
  s = s.trim();
  var n = Array.from(s).length;
  if ((!s && !optional) || n > max) throw socialErr_('invalid_argument', 'ideaText');
  return s;
}

function ideaKey_(id) { return 'sg:' + id; }
function ideaId_(id) {
  if (typeof id !== 'string' || !/^[0-9a-f]{16}$/.test(id)) throw socialErr_('invalid_argument', 'ideaGone');
  return id;
}

/* the live ideas, {id: record}, in one read of the store */
function ideasAll_() {
  var all = props_().getProperties(), out = {};
  Object.keys(all).forEach(function (k) {
    if (k.indexOf('sg:') !== 0) return;
    try { out[k.slice(3)] = JSON.parse(all[k]); } catch (e) {}
  });
  return out;
}

function upSig_(id, i, exp) { return opsHmac_('idea-up\n' + id + '\n' + i + '\n' + exp); }
function imgSig_(id, i, exp) { return opsHmac_('idea-img\n' + id + '\n' + i + '\n' + exp); }
function imgUrl_(id, i, ttl) {
  var exp = Date.now() + ttl;
  try { return '/social/img/' + id + '/' + i + '?e=' + exp + '&s=' + imgSig_(id, i, exp); } catch (e) { return ''; }   // no BACKUP_SECRET: no pictures
}

/* drops ideas whose images were never confirmed (the upload was abandoned) */
function ideasPurge_(all) {
  var now = Date.now();
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready && now - Number(r.at) > SOCIAL_.IDEA_READY_MS) { props_().deleteProperty(ideaKey_(id)); delete all[id]; }
  });
}

/* step 1 of a submission: the text is checked here, the images go to the VM with the returned tickets */
function ideaCreate_(aid, by, draft) {
  rateLimit_('idea', aid, by);
  if (!draft || typeof draft !== 'object') throw socialErr_('invalid_argument', 'ideaText');
  var name = ideaText_(draft.name, SOCIAL_.IDEA_NAME), desc = ideaText_(draft.desc, SOCIAL_.IDEA_DESC),
      temper = ideaText_(draft.temper, SOCIAL_.IDEA_TEMPER, true), count = Math.floor(Number(draft.images) || 0);
  if (count < 0 || count > SOCIAL_.IDEA_IMAGES) throw socialErr_('invalid_argument', 'ideaImages');
  return locked_(function () {
    var now = Date.now(), soc = socialOf_(aid), all = ideasAll_();
    ideasPurge_(all);
    soc.sub = soc.sub.filter(function (t) { return now - Number(t) < 7 * 86400000; });
    if (soc.sub.length >= SOCIAL_.IDEA_PER_WEEK) throw socialErr_('busy', 'ideaWeek');
    var ids = Object.keys(all), pending = 0;
    ids.forEach(function (id) { if (all[id].by === aid && all[id].st === 'pending') pending++; });
    if (pending >= SOCIAL_.IDEA_PENDING_PER_ACCOUNT) throw socialErr_('busy', 'ideaPending');
    if (ids.length >= SOCIAL_.IDEA_LIVE_MAX) throw socialErr_('busy', 'ideaFull');
    var id;
    do { id = random_().slice(0, 16); } while (all[id]);
    write_(ideaKey_(id), { id: id, by: aid, nick: soc.nick || '', name: name, desc: desc, temper: temper, n: count,
      st: 'pending', ready: false, at: now, rep: [] });
    soc.sub.push(now);
    socialSave_(aid, soc, null, by);
    var exp = now + SOCIAL_.UP_TTL, uploads = [];
    for (var i = 0; i < count; i++) uploads.push({ i: i, e: exp, s: upSig_(id, i, exp) });
    return { id: id, uploads: uploads, maxBytes: SOCIAL_.IDEA_IMAGE_BYTES };
  });
}

/* step 2: the page says how many images the VM took; the idea then waits for the admin */
function ideaFinish_(aid, id, count) {
  id = ideaId_(id);
  count = Math.floor(Number(count) || 0);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.by !== aid) throw socialErr_('not_found', 'ideaGone');
    if (!r.ready) {
      r.n = Math.max(0, Math.min(r.n, count));
      r.ready = true;
      write_(ideaKey_(id), r);
    }
    return ideaList_(aid);
  });
}

function ideaPub_(r, me, ttl) {
  var imgs = [];
  for (var i = 0; i < r.n; i++) imgs.push(imgUrl_(r.id, i, ttl || SOCIAL_.IMG_TTL));
  return { id: r.id, nick: r.nick || '익명', name: r.name, desc: r.desc, temper: r.temper, imgs: imgs, at: r.at,
    mine: r.by === me, reported: r.rep.indexOf(repHash_(me)) >= 0 };
}

function repHash_(aid) { return hash_('idearep\n' + aid).slice(0, 10); }

function ideaList_(aid) {
  var all = ideasAll_(), now = Date.now(), soc = socialOf_(aid), pub = [], mine = [];
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready) return;
    if (r.st === 'approved' && r.rep.length < SOCIAL_.IDEA_REPORTS) pub.push(ideaPub_(r, aid));
    if (r.by === aid) {
      var m = ideaPub_(r, aid);
      m.st = r.st; m.reason = (r.rev && r.rev.reason) || ''; m.hidden = r.st === 'approved' && r.rep.length >= SOCIAL_.IDEA_REPORTS;
      mine.push(m);
    }
  });
  pub.sort(function (a, b) { return b.at - a.at; });
  mine.sort(function (a, b) { return b.at - a.at; });
  var recent = soc.sub.filter(function (t) { return now - Number(t) < 7 * 86400000; });
  return { now: now, pub: pub, mine: mine, week: SOCIAL_.IDEA_PER_WEEK, used: recent.length,
    nextAt: recent.length >= SOCIAL_.IDEA_PER_WEEK ? Math.min.apply(null, recent) + 7 * 86400000 : 0,
    imageMax: SOCIAL_.IDEA_IMAGE_BYTES, nick: soc.nick };
}

function ideaReport_(aid, by, id) {
  rateLimit_('ideareport', aid, by);
  id = ideaId_(id);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.st !== 'approved') throw socialErr_('not_found', 'ideaGone');
    if (r.by === aid) throw socialErr_('invalid_argument', 'ideaOwn');
    var h = repHash_(aid);
    if (r.rep.indexOf(h) < 0) { r.rep.push(h); write_(ideaKey_(id), r); }   // distinct accounts only
    return ideaList_(aid);
  });
}

function ideaDelete_(aid, id) {
  id = ideaId_(id);
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r || r.by !== aid) throw socialErr_('not_found', 'ideaGone');
    props_().deleteProperty(ideaKey_(id));   // the VM drops the images at its next sync
    return ideaList_(aid);
  });
}

function ideaAdmin_(aid) {
  if (!isAdmin_(aid)) throw socialErr_('auth', 'adminOnly');
  var all = ideasAll_(), out = [];
  ideasPurge_(all);
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (!r.ready) return;
    var o = ideaPub_(r, aid);
    o.st = r.st; o.reports = r.rep.length; o.hidden = r.st === 'approved' && r.rep.length >= SOCIAL_.IDEA_REPORTS;
    o.reason = (r.rev && r.rev.reason) || '';
    out.push(o);
  });
  out.sort(function (a, b) { return b.at - a.at; });
  return { now: Date.now(), ideas: out };
}

function ideaReview_(aid, id, verdict, reason) {
  if (!isAdmin_(aid)) throw socialErr_('auth', 'adminOnly');
  id = ideaId_(id);
  verdict = String(verdict || '');
  if (['approve', 'reject', 'restore', 'delete'].indexOf(verdict) < 0) throw socialErr_('invalid_argument', 'ideaVerdict');
  if (verdict === 'reject') {
    reason = String(reason || '').trim();
    if (!reason) throw socialErr_('invalid_argument', 'ideaReason');
    reason = ideaText_(reason, SOCIAL_.IDEA_REASON);
  } else reason = '';
  return locked_(function () {
    var r = read_(ideaKey_(id));
    if (!r) throw socialErr_('not_found', 'ideaGone');
    if (verdict === 'delete') props_().deleteProperty(ideaKey_(id));
    else {
      if (verdict === 'approve') { r.st = 'approved'; r.rev = { at: Date.now() }; r.rep = []; }
      else if (verdict === 'reject') { r.st = 'rejected'; r.rev = { at: Date.now(), reason: reason }; }
      else r.rep = [];   // restore: a hidden idea is shown again
      write_(ideaKey_(id), r);
    }
    return ideaAdmin_(aid);
  });
}

/* the VM asks which idea ids are live, so it can delete the images of removed ones (signed, once) */
function socialSync_(ts, sig) {
  opsVerify_(['socialsync', String(ts)], ts, sig);
  var all = ideasAll_();
  ideasPurge_(all);
  return { now: Date.now(), ids: Object.keys(all) };
}

/* the friends side of the data export: what this account gave and what its friends see of it. The raw `social` and `inbox`
   documents name other accounts, so the export leaves them out and lists only nicknames and counts. */
function socialExport_(aid) {
  var soc = socialOf_(aid, true), v = friendsView_(aid), inbox = inboxOf_(aid, Date.now());
  return { nick: soc.nick, friends: (v.friends || []).map(function (f) { return { nick: f.nick, pet: f.pet ? f.pet.name : '', since: f.since }; }),
    blocked: soc.blocked.length, openInvites: soc.inv.length, notes: inbox.notes.map(function (n) { return { text: n.text, at: n.at }; }) };
}

/* an account's own ideas for the data export, with image links good for a day */
function socialIdeasExport_(aid) {
  var all = ideasAll_(), out = [];
  Object.keys(all).forEach(function (id) {
    var r = all[id];
    if (r.by !== aid) return;
    var p = ideaPub_(r, aid, SOCIAL_.EXPORT_IMG_TTL);
    out.push({ id: r.id, name: r.name, desc: r.desc, temper: r.temper, status: r.st, reason: (r.rev && r.rev.reason) || '',
      submitted: r.at, images: p.imgs.map(function (u) { return u; }), reports: r.rep.length });
  });
  return out;
}

/* when an account goes (deletion, or its last device leaving): out of its friends' lists, its invites and its ideas gone.
   Runs inside the caller's lock; the images follow at the VM's next sync. */
function socialPurge_(aid) {
  var soc = socialOf_(aid, true), p = props_(), all = p.getProperties(), now = Date.now();
  soc.friends.forEach(function (f) {
    if (!read_('a:' + f.a)) return;
    var theirs = socialOf_(f.a, true), ti = inboxOf_(f.a, now);
    theirs.friends = theirs.friends.filter(function (x) { return x.a !== aid; });
    theirs.blocked = theirs.blocked.filter(function (x) { return x.a !== aid; });
    ti.visits = ti.visits.filter(function (x) { return x.fid !== fid_(f.a, aid); });
    socialSave_(f.a, theirs, ti, 'social');
  });
  Object.keys(all).forEach(function (k) {
    try {
      if (k.indexOf('si:') === 0 && JSON.parse(all[k]).a === aid) p.deleteProperty(k);
      else if (k.indexOf('sg:') === 0 && JSON.parse(all[k]).by === aid) p.deleteProperty(k);
    } catch (e) {}
  });
}
