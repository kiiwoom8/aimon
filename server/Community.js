/* A release is immutable. The directory points to the newest version, and each account pins a version.
   Only these three declarative actions run in the web client. All helpers are private to Apps Script. */
var COMMUNITY_ = { modules: 150, perAuthor: 12, installed: 24, releaseBytes: 8000,
  catalogBytes: 160 * 1024, authorBytes: 32 * 1024, receipts: 24 };

function communityId_(id) {
  if (typeof id !== 'string' || !/^[a-f0-9]{32}$/.test(id)) throw new Error('invalid_argument: 모듈 ID가 올바르지 않아요');
  return id;
}

function communityText_(value, max) {
  if (typeof value !== 'string' || !value.trim() || value.trim().length > max ||
      /[\u0000-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/.test(value))
    throw new Error('invalid_argument: 입력한 글자 수나 문자를 확인하세요');
  return value.trim();
}

function communityAction_(action) {
  if (!action || typeof action !== 'object') throw new Error('invalid_argument: 동작이 올바르지 않아요');
  var type = action.type === undefined ? 'link' : action.type, label = communityText_(action.label, 32);
  if (type === 'counter') return { type: type, label: label };
  if (type === 'timer' && Number.isInteger(action.seconds) && action.seconds >= 1 && action.seconds <= 86400)
    return { type: type, label: label, seconds: action.seconds };
  if (type === 'link') {
    var url = communityText_(action.url, 300);
    // Require an unambiguous DNS authority. Reject escaped separators, embedded credentials and whitespace.
    var host = /^https:\/\/([^/?#]+)(?:[/?#]|$)/i.exec(url);
    if (host && !/[\s\\<>"']/.test(url) && host[1].length <= 253 &&
        /^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z](?:[a-z0-9-]{0,61}[a-z0-9])?$/i.test(host[1]))
      return { type: type, label: label, url: url };
  }
  throw new Error('invalid_argument: 동작 종류, 시간 또는 HTTPS 링크를 확인하세요');
}

function communityManifest_(draft) {
  if (!draft || !Array.isArray(draft.actions) || draft.actions.length < 1 || draft.actions.length > 6)
    throw new Error('invalid_argument: 동작은 1~6개 필요해요');
  var alias = communityText_(draft.alias, 24);
  if (!/^[\p{L}\p{M}\p{N} _-]+$/u.test(alias)) throw new Error('invalid_argument: 공개 이름은 글자, 숫자, 공백, 밑줄, 붙임표로 입력하세요');
  return { name: communityText_(draft.name, 48), description: communityText_(draft.description, 240),
    alias: alias, actions: draft.actions.map(communityAction_) };
}

function communityIdentity_(token) {
  var aid = webSession_(token).a, account = read_('a:' + aid);
  if (!account || !account.email) throw new Error('auth: Google 계정으로 로그인하세요');
  return { aid: aid, author: hash_('community-author\n' + account.email.trim().toLowerCase()) };
}

function communityDirectory_() { return read_('cm:directory') || { latest: {}, bytes: 0 }; }
function communityKey_(id, version) { return 'cm:r:' + id + ':' + version; }
// Colons inside the account document path are reserved from device get/put; account deletion removes it.
function communityLibraryKey_(aid) { return docKey_(aid, 'web:community'); }
// How many accounts have each module installed (the catalog's 인기순); counts only, never who.
function communityInstalls_() { return read_('cm:installs') || {}; }
function communityCount_(id, delta) {
  var counts = communityInstalls_();
  counts[id] = Math.max(0, (Number(counts[id]) || 0) + delta);
  if (!counts[id]) delete counts[id];
  write_('cm:installs', counts);
}
function communityLibrary_(aid) { return read_(communityLibraryKey_(aid)) || { pins: {}, receipts: [] }; }

function communityView_(user) {
  var directory = communityDirectory_(), lib = communityLibrary_(user.aid), keys = {}, installs = communityInstalls_();
  Object.keys(directory.latest).forEach(function (id) { keys[communityKey_(id, directory.latest[id])] = true; });
  Object.keys(lib.pins).forEach(function (id) { keys[communityKey_(id, lib.pins[id].version)] = true; });
  var names = Object.keys(keys), cache = cache_(), stored = names.length ? cache.getAll(names) : {}, missing = {};
  names.forEach(function (k) {
    if (!stored[k]) { stored[k] = props_().getProperty(k); if (stored[k]) missing[k] = stored[k]; }
  });
  if (Object.keys(missing).length) cache.putAll(missing, 600);
  function release(id, version) {
    var r = JSON.parse(stored[communityKey_(id, version)]), m = r.manifest;
    return { id: id, version: version, name: m.name, description: m.description, alias: m.alias,
      publishedAt: r.at, actions: m.actions, mine: r.author === user.author, installs: Number(installs[id]) || 0 };
  }
  function newest(a, b) { return b.publishedAt - a.publishedAt || a.id.localeCompare(b.id); }
  return {
    modules: Object.keys(directory.latest).map(function (id) { return release(id, directory.latest[id]); }).sort(newest),
    installed: Object.keys(lib.pins).map(function (id) {
      var pin = lib.pins[id], r = release(id, pin.version);
      r.state = pin.state;
      return r;
    }).sort(newest)
  };
}

function communityPublish_(user, draft) {
  var manifest = communityManifest_(draft), id = communityId_(draft.id), base = draft.baseVersion;
  if (!Number.isSafeInteger(base) || base < 0) throw new Error('invalid_argument: 버전을 확인하세요');
  locked_(function () {
    var dir = communityDirectory_(), latest = dir.latest[id] || 0;
    if (latest) {
      var current = read_(communityKey_(id, latest));
      if (current.author !== user.author) throw new Error('invalid_argument: 만든 사람만 새 버전을 배포할 수 있어요');
      if (latest === base + 1 && JSON.stringify(current.manifest) === JSON.stringify(manifest)) return;
    }
    if (latest !== base) throw new Error('invalid_argument: 버전이 바뀌었어요. 새로 고침 후 다시 시도하세요');
    var authorKey = 'cm:a:' + user.author, author = read_(authorKey) || { count: 0, bytes: 0 };
    if (!latest && (Object.keys(dir.latest).length >= COMMUNITY_.modules || author.count >= COMMUNITY_.perAuthor))
      throw new Error('busy: 배포할 수 있는 모듈 수를 초과했어요');
    var record = JSON.stringify({ author: user.author, at: Date.now(), manifest: manifest });
    var key = communityKey_(id, latest + 1), bytes = Utilities.newBlob(record).getBytes().length + key.length;
    if (bytes > COMMUNITY_.releaseBytes) throw new Error('invalid_argument: 동작과 설명의 길이를 줄여주세요');
    if (dir.bytes + bytes > COMMUNITY_.catalogBytes || author.bytes + bytes > COMMUNITY_.authorBytes)
      throw new Error('busy: 모듈 배포 저장 공간이 가득 찼어요');
    dir.latest[id] = latest + 1; dir.bytes += bytes;
    if (!latest) author.count++;
    author.bytes += bytes;
    var batch = {};
    batch[key] = record;
    batch[authorKey] = JSON.stringify(author);
    batch['cm:directory'] = JSON.stringify(dir);
    props_().setProperties(batch);
  });
  return communityView_(user);
}

function communityInstall_(user, id, version) {
  communityId_(id);
  if (!Number.isInteger(version) || version < 1) throw new Error('invalid_argument: 설치할 버전을 확인하세요');
  locked_(function () {
    var lib = communityLibrary_(user.aid), pin = lib.pins[id];
    if (pin && pin.version === version) return;
    if (!pin && Object.keys(lib.pins).length >= COMMUNITY_.installed) throw new Error('busy: 설치한 모듈이 너무 많아요');
    if (communityDirectory_().latest[id] !== version) throw new Error('invalid_argument: 최신 버전을 다시 확인하세요');
    var r = read_(communityKey_(id, version));
    // Preserve matching widgets on an update, even when their author reorders them.
    var old = pin ? read_(communityKey_(id, pin.version)).manifest.actions.slice() : [];
    var state = r.manifest.actions.map(function (action) {
      if (action.type === 'link') return null;
      for (var j = 0; j < old.length; j++) {
        if (old[j] && old[j].type === action.type && old[j].label === action.label) {
          old[j] = null;
          return pin.state[j];
        }
      }
      return 0;
    });
    lib.pins[id] = { version: version, state: state };
    write_(communityLibraryKey_(user.aid), lib);
    if (!pin) communityCount_(id, 1);
  });
  return communityView_(user);
}

function communityRemove_(user, id) {
  communityId_(id);
  locked_(function () {
    var lib = communityLibrary_(user.aid);
    if (lib.pins[id]) { delete lib.pins[id]; write_(communityLibraryKey_(user.aid), lib); communityCount_(id, -1); }
  });
  return communityView_(user);
}

function communityAct_(user, id, version, index, op, requestId) {
  communityId_(id); communityId_(requestId);
  locked_(function () {
    var lib = communityLibrary_(user.aid), pin = lib.pins[id];
    if (!pin || pin.version !== version || !Number.isInteger(index) || index < 0 || index >= pin.state.length)
      throw new Error('invalid_argument: 설치한 모듈의 동작을 다시 확인하세요');
    if (lib.receipts.indexOf(requestId) !== -1) return;
    var action = read_(communityKey_(id, version)).manifest.actions[index], value = pin.state[index];
    if (op === 'reset' && (action.type === 'counter' || action.type === 'timer')) value = 0;
    else if (action.type === 'counter' && op === 'increment') value = Math.min(999999, value + 1);
    else if (action.type === 'counter' && op === 'decrement') value = Math.max(0, value - 1);
    else if (action.type === 'timer' && op === 'start') value = Date.now() + action.seconds * 1000;
    else throw new Error('invalid_argument: 이 동작을 실행할 수 없어요');
    pin.state[index] = value;
    lib.receipts = lib.receipts.concat([requestId]).slice(-COMMUNITY_.receipts);
    write_(communityLibraryKey_(user.aid), lib);
  });
  return communityView_(user);
}
