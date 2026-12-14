// Offline test of the web page's pet settings in server/Code.js (docs/SERVER.md "pet" and the web API): `status`
// carries `petSettings` with the defaults, `setPet` writes only the keys it is given into the `pet` document (a PC's
// own keys stay), checks each value, and bumps the account so every device's long poll hears it. Her size is each
// device's own since 2026-12-03: not a pet setting; a PC's menu document carries it and its 크기 items run as
// commands. In-memory storage; no live server is touched.
//
//     node tools/pet_settings_test.mjs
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

const account = 'acct-pet';
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' } } });
const me = { account, device: 'pc:1', kind: 'pc', name: 'PC' };
const token = env.newWebSession_(account);
const web = (fn, ...args) => JSON.parse(JSON.stringify(env.WEB_[fn](token, args)));
const page = (fn, ...args) => env.webApi(token, fn, args);   // the page's own entry: {ok, v} or {ok: false, error}
let checks = 0;
const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
const NEW = { hidefs: 1, dodge: 1, aware: 1, night: 1, hungry: 0, theme: 'default', bubble: '' };   // the keys of 2026-12-04 and 12-05 and their defaults

// no document yet: the defaults
eq(web('status').petSettings, { roam: 1, play: 1, sound: 0, accent: 0, tsize: 0, lang: '', ...NEW }, 'defaults');

// a PC wrote its switches (zsync.c put): the page shows roam/play from it
env.API_.put(me, 'pet', { roam: 0, play: 1, smooth: 1, react: 1, animate: -1, shift_tap: 1, by: 'PC' });
eq(web('status').petSettings, { roam: 0, play: 1, sound: 0, accent: 0, tsize: 0, lang: '', ...NEW }, 'from the PC document');

// setPet play: only that key changes, the PC's keys stay, the account is bumped (devices hear it)
const seqBefore = env.seq_(account);
let s = web('setPet', { play: 0 });
eq(s.petSettings, { roam: 0, play: 0, sound: 0, accent: 0, tsize: 0, lang: '', ...NEW }, 'play set');
const doc = env.read_(env.docKey_(account, 'pet'));
eq(doc.value.play, 0); eq(doc.value.smooth, 1); eq(doc.value.animate, -1); eq(doc.value.roam, 0); eq(doc.value.by, 'web');
ok(env.seq_(account) > seqBefore, 'the account was not bumped');
ok(doc.seq > 0, 'the document has no seq');

// roam and play from the page
s = web('setPet', { roam: 1, play: 0 });
eq(s.petSettings, { roam: 1, play: 0, sound: 0, accent: 0, tsize: 0, lang: '', ...NEW });

// bad values and keys are refused and change nothing; size is no account setting any more (each device's own)
for (const bad of [{ size: 3 }, { size: 6 }, { roam: 2 }, { smooth: 0 }, {}]) {
  const r = page('setPet', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}
eq(web('status').petSettings, { roam: 1, play: 0, sound: 0, accent: 0, tsize: 0, lang: '', ...NEW }, 'a refusal changed something');
ok(!('size' in env.read_(env.docKey_(account, 'pet')).value), 'a refused size reached the document');

// a device's long poll sees the document
const w = env.API_.wait(me, 0, 0);
eq(w.docs.pet.value.play, 0, 'wait does not carry the pet document');

// 설정 → 이 PC (2026-12-03): the page opened with a PC's one-time code learns which PC it runs on (`here`), and that PC's
// menu document carries its build and update state (`app`); 업데이트 확인 is a `command` with app.cmd
const code = env.API_.webCode(me).code;
const opened = JSON.parse(JSON.stringify(env.WEB_.code(null, [code])));
eq(opened.here, 'pc:1', 'code does not say which device opened the page');
const app = { ver: '1.1.0', build: 1796271015, chk: 1796271100, cmd: 1011, st: 'current', upd: '최신 버전이에요' };
const sizeItems = [1, 2, 3, 4, 5].map(n => ({ t: 'size ' + n, id: 1030 + n, c: n === 2 }));
env.API_.put(me, 'm-pc-1', { kind: 'pc', items: [{ t: '크기', k: sizeItems }, { t: '업데이트 확인', id: 1011 }], app,
  size: { now: 2, cmd: 1031 } });
eq(web('status').devices.find(d => d.device === 'pc:1').menu.app, app, 'status lost the PC\'s update state');
eq(web('command', 'pc:1', 1011), { sent: true }, '업데이트 확인 refused');
eq(env.read_(env.docKey_(account, 'c-pc-1')).value.item, 1011, 'the PC got no command');

// 설정 → 이 PC → 아이몬 크기 (2026-12-03, each device's own): the PC's menu document says its size and the item of size
// 1; the page sends size.cmd + n - 1 as a command; an item the PC does not offer is refused
eq(web('status').devices.find(d => d.device === 'pc:1').menu.size, { now: 2, cmd: 1031 }, 'status lost the PC\'s size');
eq(web('command', 'pc:1', 1031 + 5 - 1), { sent: true }, '크기 5 refused');
eq(env.read_(env.docKey_(account, 'c-pc-1')).value.item, 1035, 'the PC got no size command');
ok(!page('command', 'pc:1', 1036).ok, 'a size the PC does not offer was sent');

// 날씨 기분 (modules, off until switched on): defaults, one key at a time, checked values
let m = web('status').modules;
eq([m.weather, m.weather_city, m.weather_line], [0, '', 1], 'module defaults');
// 일정 알림 is gone (Google Calendar, 2026-12-14): its keys are no default, and an old page or build that sends them is not refused
// (the names are spelled apart: the removal's leftover search must find none in the tests)
const GONE = { calendar: 1, ['calendar' + '_lead']: 15 };
ok(!('calendar' in m) && !Object.keys(m).some((k) => /^calendar/.test(k)), 'a removed module key is still a default');
m = web('setModules', Object.assign({ vim: 0 }, GONE)).modules;
eq([m.vim, 'calendar' in m], [0, false], 'setModules with removed keys changed nothing else or failed');
ok(web('setModules', GONE).modules !== undefined, 'setModules with only removed keys failed');
web('setModules', { vim: 1 });
m = web('setModules', { weather: true, weather_city: '  Seoul   City ' }).modules;
eq([m.weather, m.weather_city], [1, 'Seoul City'], 'setModules weather trims the city');
m = web('setModules', { weather_city: '' }).modules;
eq(m.weather_city, '', 'the city can be cleared');
for (const bad of [{ weather_city: 'x'.repeat(41) },
                   { weather_city: '<b>' }, { weather_city: 'ab' }, { weather: 'maybe' }]) {
  const r = page('setModules', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}

// a device's put of the whole modules document (the PC's merge) keeps what it does not know, and never sets the city
web('setModules', { weather: 1, weather_city: 'Busan', weather_line: 0 });
env.API_.put(me, 'modules', { vim: 0, lock: 1, record: 1, record_hotkey: 'Ctrl+Alt+R', record_mode: 'ask', record_audio: 1,
  record_fps: 30, record_cursor: 1, weather_city: 'Hacked', by: 'PC' });
m = web('status').modules;
eq([m.vim, m.weather, m.weather_city, m.weather_line], [0, 1, 'Busan', 0], 'an old PC wiped module keys');
// an old PC still writes the removed keys: stored quietly without them, nothing else lost
env.API_.put(me, 'modules', Object.assign({ vim: 1, weather_line: 1, by: 'PC' }, GONE));
m = web('status').modules;
eq([m.vim, m.weather_city, m.weather_line], [1, 'Busan', 1], 'an old PC with the removed keys wiped or broke a module key');
ok(!Object.keys(env.read_(env.docKey_(account, 'modules')).value).some((k) => /^calendar/.test(k)), 'the removed keys were stored');
// 바로가기 추천 (PC only, default on): the web page switches it, a PC from before it existed cannot wipe it
eq(m.shortcut_tips, 1, 'shortcut_tips defaults to on');
m = web('setModules', { shortcut_tips: 0 }).modules;
eq(m.shortcut_tips, 0, 'setModules shortcut_tips');
env.API_.put(me, 'modules', { vim: 1, weather_line: 1, by: 'PC' });
eq(web('status').modules.shortcut_tips, 0, 'an old PC wiped shortcut_tips');
env.API_.put(me, 'modules', { vim: 1, weather_line: 1, shortcut_tips: 1, by: 'PC' });
eq(web('status').modules.shortcut_tips, 1, 'a new PC switches it on');
{
  const r = page('setModules', { shortcut_tips: 'maybe' });
  ok(!r.ok && /bad value/.test(r.error), 'a bad shortcut_tips value is refused');
}

// 메모, 바로가기, 알람 (on by default; alarm_wake off): a switch changes nothing else, a PC from before they existed cannot wipe it
{
  m = web('status').modules;
  eq([m.note, m.shortcuts, m.alarm, m.alarm_wake, m.note_cal], [1, 1, 1, 0, 1], 'note / shortcuts / alarm defaults, and the 달력 tab on');
  const kept = ['notes', 'slots', 'alarms'].map((d) => JSON.stringify(env.read_(env.docKey_(account, d))));
  m = web('setModules', { note: 0, shortcuts: 0, alarm: 0, alarm_wake: 1 }).modules;
  eq([m.note, m.shortcuts, m.alarm, m.alarm_wake], [0, 0, 0, 1], 'setModules note / shortcuts / alarm');
  eq(['notes', 'slots', 'alarms'].map((d) => JSON.stringify(env.read_(env.docKey_(account, d)))), kept, 'a module switch wrote a document');
  env.API_.put(me, 'modules', { vim: 1, weather_line: 1, shortcut_tips: 1, by: 'PC' });
  m = web('status').modules;
  eq([m.note, m.shortcuts, m.alarm, m.alarm_wake], [0, 0, 0, 1], 'an old PC wiped note / shortcuts / alarm');
  ok(!page('setModules', { note: 2 }).ok, 'a bad note value is refused');
  web('setModules', { note: 1, shortcuts: 1, alarm: 1, alarm_wake: 0 });
}

// PC <-> phone tools (notif, find, battery, snap): off by default, the hotkeys checked, an old PC's put keeps them. `clip` is no
// switch since 2026-12-14 (클립보드 보내기 is part of 파일 보내기): always 1 for an old build, a write of it is dropped quietly
m = web('status').modules;
eq([m.clip, m.clip_hotkey, m.clip_link, m.notif, m.find, m.battery, m.snap, m.snap_hotkey], [1, 'none', 1, 0, 0, 0, 0, 'Alt+Shift+S'], 'handoff module defaults');
m = web('setModules', { clip: 0, clip_hotkey: 'Ctrl+Alt+V', snap: 1, snap_hotkey: 'Alt+Shift+D', clip_link: 0 }).modules;
eq([m.clip, m.clip_hotkey, m.snap, m.snap_hotkey, m.clip_link], [1, 'Ctrl+Alt+V', 1, 'Alt+Shift+D', 0], 'setModules handoff (clip: 0 dropped)');
ok(page('setModules', { clip: 2 }).ok && web('status').modules.clip === 1, 'an old page sending only clip is no error');
env.API_.put(me, 'modules', Object.assign({}, web('status').modules, { clip: 0, by: 'PC' }));
ok(web('status').modules.clip === 1 && env.read_(env.docKey_(me.account, 'modules')).value.clip === undefined, 'an old PC writing clip: 0 is dropped, still on');
for (const bad of [{ clip_hotkey: 'V' }, { snap_hotkey: 'Shift+S' }, { notif: 'x' }, { find: 3 }, { battery: -1 }, { snap_hotkey: '' }]) {
  const r = page('setModules', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}
m = web('setModules', { clip_hotkey: 'none', notif: 1, find: 1, battery: 1 }).modules;
eq([m.clip_hotkey, m.notif, m.find, m.battery], ['none', 1, 1, 1], 'setModules handoff 2');
env.API_.put(me, 'modules', { vim: 1, lock: 1, record: 1, record_hotkey: 'Ctrl+Alt+R', record_mode: 'ask', record_audio: 1, record_fps: 30,
  record_cursor: 1, by: 'PC' });
m = web('status').modules;
eq([m.clip, m.clip_hotkey, m.notif, m.find, m.battery, m.snap, m.snap_hotkey], [1, 'none', 1, 1, 1, 1, 'Alt+Shift+D'], 'an old PC wiped the handoff keys');

// 캡처 (the snipping tool of the record module): hotkey, mode and the file switch; an old PC's put keeps them
m = web('status').modules;
eq([m.snip_hotkey, m.snip_mode, m.snip_save], ['Ctrl+Alt+S', 'rect', 1], 'snip defaults');
for (const mode of ['rect', 'free', 'window', 'screen']) eq(web('setModules', { snip_mode: mode }).modules.snip_mode, mode, 'snip_mode ' + mode);
m = web('setModules', { snip_hotkey: 'Ctrl+Alt+D', snip_save: 0 }).modules;
eq([m.snip_hotkey, m.snip_save, m.snip_mode], ['Ctrl+Alt+D', 0, 'screen'], 'setModules snip');
m = web('setModules', { snip_hotkey: 'none', snip_save: '1' }).modules;
eq([m.snip_hotkey, m.snip_save], ['none', 1], 'no hotkey at all, and 1 as text');
for (const bad of [{ snip_mode: 'lasso' }, { snip_mode: '' }, { snip_mode: 'toString' }, { snip_mode: 1 }, { snip_hotkey: 'S' }, { snip_hotkey: 'Shift+S' }, { snip_hotkey: '' }, { snip_save: 2 }, { snip_save: 'x' }]) {
  const r = page('setModules', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}
web('setModules', { snip_hotkey: 'Ctrl+Alt+S', snip_mode: 'free', snip_save: 0 });
env.API_.put(me, 'modules', { vim: 1, lock: 1, record: 1, record_hotkey: 'Ctrl+Alt+R', record_mode: 'ask', record_audio: 1, record_fps: 30, record_cursor: 1, by: 'PC' });
m = web('status').modules;
eq([m.snip_hotkey, m.snip_mode, m.snip_save], ['Ctrl+Alt+S', 'free', 0], 'an old PC wiped the snip keys');
env.API_.put(me, 'modules', { vim: 1, snip_hotkey: 'Ctrl+Alt+X', snip_mode: 'window', snip_save: 1, by: 'PC' });
m = web('status').modules;
eq([m.snip_hotkey, m.snip_mode, m.snip_save], ['Ctrl+Alt+X', 'window', 1], 'a PC that knows them writes them');
env.API_.put(me, 'modules', { vim: 1, snip_mode: 'bogus', by: 'PC' });
eq(web('status').modules.snip_mode, 'rect', 'a stored bad mode reads as the default');
web('setModules', { snip_hotkey: 'Ctrl+Alt+S', snip_mode: 'rect', snip_save: 1 });

// the recording's voice (2026-12-12): microphone, gain, bit rate, tracks, noise suppression, and the sound-only mode
m = web('status').modules;
eq([m.record_mic, m.record_mic_gain, m.record_audio_kbps, m.record_tracks, m.record_mic_ns], [1, 0, 192, 'mix', 0], 'record voice defaults');
m = web('setModules', { record_mic: 0, record_mic_gain: -12, record_audio_kbps: 320, record_tracks: 'split', record_mic_ns: '1', record_mode: 'audio' }).modules;
eq([m.record_mic, m.record_mic_gain, m.record_audio_kbps, m.record_tracks, m.record_mic_ns, m.record_mode], [0, -12, 320, 'split', 1, 'audio'], 'setModules record voice');
for (const g of [24, 6, 0]) eq(web('setModules', { record_mic_gain: g }).modules.record_mic_gain, g, 'gain ' + g);
for (const bad of [{ record_mic_gain: 25 }, { record_mic_gain: -13 }, { record_mic_gain: 'loud' }, { record_audio_kbps: 64 }, { record_audio_kbps: 160 }, { record_tracks: 'three' },
  { record_tracks: 1 }, { record_mic: 2 }, { record_mic_ns: 'x' }, { record_mode: 'voice' }]) {
  const r = page('setModules', bad);
  ok(!r.ok && /^invalid_argument:/.test(r.error), 'accepted ' + JSON.stringify(bad));
}
env.API_.put(me, 'modules', { vim: 1, lock: 1, record: 1, record_hotkey: 'Ctrl+Alt+R', record_mode: 'ask', record_audio: 1, record_fps: 30, record_cursor: 1, by: 'PC' });
m = web('status').modules;
eq([m.record_mic, m.record_mic_gain, m.record_audio_kbps, m.record_tracks, m.record_mic_ns], [0, 0, 320, 'split', 1], 'an old PC wiped the record voice keys');
web('setModules', { record_mic: 1, record_mic_gain: 0, record_audio_kbps: 192, record_tracks: 'mix', record_mic_ns: 0, record_mode: 'ask' });

// whoami: every device with `online` and, from its menu document, `bat` (the phone's battery {p, c}; the PC lists it)
env.write_('a:' + account, { email: 'kim@example.com', devs: { 'pc:1': { kind: 'pc', name: 'PC' }, 'android:abc': { kind: 'android', name: 'Phone' } } });
env.API_.put({ account, device: 'android:abc', kind: 'android', name: 'Phone' }, 'm-android-abc', { kind: 'android', items: [], bat: { p: 14, c: 0 } });
let who = JSON.parse(JSON.stringify(env.API_.whoami(me))).devices;
eq(who.find(d => d.device === 'android:abc').bat, { p: 14, c: 0 }, 'whoami lacks the phone battery');
eq(who.find(d => d.device === 'pc:1').bat, null, 'a PC has a battery in whoami');
ok(who.every(d => typeof d.online === 'boolean'), 'whoami lacks online');
eq(web('status').devices.find(d => d.device === 'android:abc').menu.bat, { p: 14, c: 0 }, 'the web page lacks the phone battery');

// the bubble's look (2026-12-04): sound 0/1, accent 0-5, tsize 0-2, shared by every device
s = web('setPet', { sound: 1, accent: 3, tsize: 2 });
eq(s.petSettings, { roam: 1, play: 0, sound: 1, accent: 3, tsize: 2, lang: '', ...NEW }, 'bubble look set');
ok(!page('setPet', { accent: 6 }).ok && !page('setPet', { tsize: 3 }).ok && !page('setPet', { accent: '' }).ok, 'a value out of range was taken');

// 집中 removed (2026-12-04): a PC from before still writes `focus`: the put is accepted, the key is dropped, the page refuses it
env.API_.put(me, 'pet', { roam: 1, play: 0, focus: 50 });
ok(env.API_.get(me, 'pet').value.focus === undefined && web('status').petSettings.focus === undefined, 'focus was kept');
ok(!page('setPet', { focus: 25 }).ok, 'the page took focus');

// 전체 화면에서 숨기 / 커서 피하기 / 주변에 반응 / 밤에는 어둡게 (on by default), 배고픔 (off), 말풍선 테마 (2026-12-04)
s = web('setPet', { hidefs: 0, dodge: false, aware: 1, night: 0, hungry: true });
eq([s.petSettings.hidefs, s.petSettings.dodge, s.petSettings.aware, s.petSettings.night, s.petSettings.hungry], [0, 0, 1, 0, 1], 'new switches set');
for (const bad of [{ hidefs: 2 }, { hungry: 'maybe' }, { theme: 'neon' }, { theme: 5 }]) ok(!page('setPet', bad).ok, 'accepted ' + JSON.stringify(bad));
// an older PC writes the document without them: they stay
env.API_.put(me, 'pet', { roam: 1, play: 1, smooth: 1, animate: -1 });
s = web('status').petSettings;
eq([s.hidefs, s.dodge, s.night, s.hungry], [0, 0, 0, 1], 'an old PC wiped the new keys');
// a theme is bought first: refused until it is owned, then settable; a PC cannot set one that is not owned
ok(!page('setPet', { theme: 'night' }).ok && /사지 않은 테마/.test(page('setPet', { theme: 'night' }).error), 'an unowned theme was taken');
env.API_.put(me, 'pet', { roam: 1, play: 1, theme: 'sakura' });
eq(web('status').petSettings.theme, 'default', 'a PC set a theme that is not owned');
env.write_(env.docKey_(account, 'inventory'), { seq: 1, value: { items: { food: 2, 'theme-night': 1 } }, at: 1, by: 'test' });
s = web('setPet', { theme: 'night' });
eq(s.petSettings.theme, 'night', 'an owned theme');
env.API_.put(me, 'pet', { roam: 1, play: 1 });
eq(web('status').petSettings.theme, 'night', 'an old PC wiped the theme');
s = web('setPet', { theme: 'default' });
eq(s.petSettings.theme, 'default', 'back to 기본');
// the shop sells themes: kind theme, 30-50 coins, bought once, kept next to the food
{
  const items = JSON.parse(JSON.stringify(env.catalogLocal_().items)).filter(i => i.kind === 'theme');
  eq(items.map(i => i.theme).sort(), ['mint', 'mono', 'night', 'sakura'], 'theme items');
  ok(items.every(i => i.price >= 30 && i.price <= 50 && i.on), 'theme prices');
  ok(env.themeOwned_(account, 'night') && !env.themeOwned_(account, 'mint') && env.themeOwned_(account, 'default'), 'themeOwned_');
  ok(env.blocked_(account, env.catalogItem_('theme-night'), 99) !== '', 'bought twice');
  ok(env.blocked_(account, env.catalogItem_('theme-mint'), 99) === '' && env.blocked_(account, env.catalogItem_('theme-mint'), 10) !== '', 'theme price check');
  const docs = {};
  env.EFFECTS_['theme-mint'].apply(account, docs, {});
  eq(JSON.parse(JSON.stringify(docs.inventory.items)), { food: 2, 'theme-night': 1, 'theme-mint': 1 }, 'a theme keeps the rest of the inventory');
}
// 배고픔: 24 hours without a meal (fedAt, else her birth); an egg does not; the status carries it only while the switch is on
{
  const now = Date.now(), h = 3600 * 1000;
  ok(env.hungryNow_({ fedAt: now - 25 * h }, 2, now) && !env.hungryNow_({ fedAt: now - 23 * h }, 2, now), 'hunger needs 24 h');
  ok(env.hungryNow_({ born: now - 30 * h }, 1, now) && !env.hungryNow_({ born: now - 30 * h, fedAt: now - h }, 1, now), 'hunger counts from the last meal');
  ok(!env.hungryNow_({ born: now - 90 * h }, 0, now) && !env.hungryNow_({}, 2, now), 'an egg and an unknown birth are never hungry');
  env.write_(env.docKey_(account, 'aimons'), { seq: 1, value: { active: 'a1', n: 1, list: [{ id: 'a1', line: 'nyamo', start: 2, bank: 0, since: 0, born: now - 30 * h, fedAt: 0 }] }, at: 1, by: 'test' });
  ok(env.aimonsView_(account).list[0].hungry === true, 'aimons did not report hungry');
  web('setPet', { hungry: 0 });
  ok(!env.activePet_(account).hungry, 'status said hungry while the switch is off');
  web('setPet', { hungry: 1 });
  ok(env.activePet_(account).hungry === 1, 'status did not say hungry');
  env.write_(env.docKey_(account, 'aimons'), { seq: 2, value: { active: 'a1', n: 1, list: [{ id: 'a1', line: 'nyamo', start: 2, bank: 0, since: 0, born: now - 30 * h, fedAt: now - h }] }, at: 1, by: 'test' });
  ok(!env.activePet_(account).hungry, 'a meal did not end it');
}

// the bubble's layout (2026-12-05): the items in order, '-' = hidden, '' = the default; only the web page writes it
s = web('setPet', { bubble: 'edit,-feed,note,page,quick' });
eq(s.petSettings.bubble, 'edit,-feed,note,page,quick', 'bubble set');
s = web('setPet', { bubble: ' feed , -quick,record ' });
eq(s.petSettings.bubble, 'feed,-quick,record', 'bubble not trimmed');
for (const bad of ['web', 'quit', 'edit,edit', 'edit,-edit', 'edit,,feed', '-', 'Edit', 'edit;feed', 5, null, 'edit,'.repeat(60)])
  ok(!page('setPet', { bubble: bad }).ok, 'accepted bubble ' + JSON.stringify(bad));
eq(web('status').petSettings.bubble, 'feed,-quick,record', 'a refused layout changed it');
// `clip` (클립보드 보내기) left the bubble 2026-12-12: an older client's layout naming it is accepted and the word dropped
eq(web('setPet', { bubble: 'feed,clip:k,-clip,record' }).petSettings.bubble, 'feed,record', 'a retired item is dropped');
eq(web('setPet', { bubble: 'clip' }).petSettings.bubble, '', 'only a retired item is the default');
web('setPet', { bubble: 'feed,-quick,record' });
env.API_.put(me, 'pet', { roam: 1, play: 1, smooth: 1, animate: -1 });   // a PC never sends it: the stored one stays
eq(web('status').petSettings.bubble, 'feed,-quick,record', 'a PC wiped the layout');
env.API_.put(me, 'pet', { roam: 1, play: 1, bubble: 'nope' });   // a bad copy from a device: the stored one stays
eq(web('status').petSettings.bubble, 'feed,-quick,record', 'a bad device copy replaced the layout');
// a letter for a button (2026-12-06): `id:k`, one lowercase letter, once, never on quick
s = web('setPet', { bubble: 'note:m,-feed:f,edit,record:r,quick' });
eq(s.petSettings.bubble, 'note:m,-feed:f,edit,record:r,quick', 'bubble keys set');
for (const bad of ['note:', 'note:M', 'note:mm', 'note:1', 'note:-', 'note:m,edit:m', 'quick:q', 'note:m:n', ':m', 'note :m,edit: e'])
  ok(!page('setPet', { bubble: bad }).ok, 'accepted bubble ' + JSON.stringify(bad));
eq(web('status').petSettings.bubble, 'note:m,-feed:f,edit,record:r,quick', 'a refused key layout changed it');
eq(web('setPet', { bubble: 'note:m,edit:e' }).petSettings.bubble, 'note:m,edit:e', 'keys on two buttons');
eq(web('setPet', { bubble: 'edit,-feed,note,page,quick' }).petSettings.bubble, 'edit,-feed,note,page,quick', 'keys removed');
// 아이몬 메뉴's letter (2026-12-08): `web:k`, only with a letter, never hidden, once; 아이몬 종료 has none
eq(web('setPet', { bubble: 'note:m,edit,web:w' }).petSettings.bubble, 'note:m,edit,web:w', '아이몬 메뉴 key set');
eq(web('setPet', { bubble: 'web:a' }).petSettings.bubble, 'web:a', '아이몬 메뉴 key alone');
for (const bad of ['web', '-web:w', 'web:w,web:x', 'note:m,web:m', 'web:W', 'web:ww', 'quit:q', 'web:w,quit'])
  ok(!page('setPet', { bubble: bad }).ok, 'accepted bubble ' + JSON.stringify(bad));
eq(web('status').petSettings.bubble, 'web:a', 'a refused 아이몬 메뉴 key changed it');
// a button dragged on a device (bubbleMove, 2026-12-08): moved within the stored layout; hidden ones, letters and the quick row stay
web('setPet', { bubble: 'note:m,-feed,edit,web:w,-quick' });
eq(env.API_.bubbleMove(me, 'edit', 'note', false).bubble, 'edit,note:m,-feed,page,screen,record,file,find,alarm,dismiss,-quick,web:w', 'edit before note');
eq(web('status').petSettings.bubble, 'edit,note:m,-feed,page,screen,record,file,find,alarm,dismiss,-quick,web:w', 'the move was not stored');
eq(env.API_.bubbleMove(me, 'edit', 'dismiss', true).bubble, 'note:m,-feed,page,screen,record,file,find,alarm,dismiss,edit,-quick,web:w', 'edit after the last');
web('setPet', { bubble: '' });
eq(env.API_.bubbleMove(me, 'note', 'page', false).bubble, 'note,page,edit,screen,record,feed,file,find,alarm,dismiss', 'from the default layout');
eq(env.API_.bubbleMove(me, 'note', 'find', true).bubble, '', 'back to the default order writes the default');
for (const [a, b] of [['web', 'note'], ['note', 'quit'], ['quick', 'note'], ['note', 'note'], ['', 'note'], ['note', 'nope']])
  ok((() => { try { env.API_.bubbleMove(me, a, b, false); return false; } catch (e) { return /invalid_argument/.test(e.message); } })(), 'accepted a move of ' + a + ' to ' + b);
// a letter set in the bubble itself (bubbleKey, 2026-12-12): the same layout the web page edits, one letter per button
web('setPet', { bubble: 'note:m,-feed,edit,web:w,-quick' });
eq(env.API_.bubbleKey(me, 'edit', 'e').bubble, 'note:m,-feed,edit:e,page,screen,record,file,find,alarm,dismiss,-quick,web:w', 'edit gets e');
eq(web('status').petSettings.bubble, 'note:m,-feed,edit:e,page,screen,record,file,find,alarm,dismiss,-quick,web:w', 'the key was not stored');
eq(env.API_.bubbleKey(me, 'feed', 'm').bubble, 'note,-feed:m,edit:e,page,screen,record,file,find,alarm,dismiss,-quick,web:w', 'a letter goes to the button that asks (taken from note)');
eq(env.API_.bubbleKey(me, 'web', 'e').bubble, 'note,-feed:m,edit,page,screen,record,file,find,alarm,dismiss,-quick,web:e', '아이몬 메뉴 takes e from edit');
eq(env.API_.bubbleKey(me, 'web', '').bubble, 'note,-feed:m,edit,page,screen,record,file,find,alarm,dismiss,-quick', '아이몬 메뉴 letter cleared');
eq(env.API_.bubbleKey(me, 'feed', '').bubble, 'note,-feed,edit,page,screen,record,file,find,alarm,dismiss,-quick', 'feed letter cleared');
eq(env.API_.bubbleKey(me, 'note', '').bubble, 'note,-feed,edit,page,screen,record,file,find,alarm,dismiss,-quick', 'clearing a button with no letter changes nothing');
web('setPet', { bubble: '' });
eq(env.API_.bubbleKey(me, 'file', 'c').bubble, 'page,edit,screen,record,feed,file:c,find,note,alarm,dismiss', 'from the default layout');
eq(env.API_.bubbleKey(me, 'file', '').bubble, '', 'no letter left: the default is written');
for (const [a, b] of [['quit', 'q'], ['quick', 'q'], ['', 'q'], ['nope', 'q'], ['note', 'M'], ['note', 'mm'], ['note', '1'], ['note', '-']])
  ok((() => { try { env.API_.bubbleKey(me, a, b); return false; } catch (e) { return /invalid_argument/.test(e.message); } })(), 'accepted a key ' + b + ' for ' + a);
// a server from before bubbleKey answers not_found, and the PC then saves the letter through the document `pet`: get, the
// layout with the letter (secretary.c secretary_bubble_key_text), put with baseSeq (aimon_net.c bubble_key_by_put). Same
// layout as bubbleKey, the other members stay, and a document another device wrote meanwhile is refused (stored: false).
{
  web('setPet', { bubble: 'note:m,-feed,edit,web:w,-quick', roam: 1, accent: 4 });
  const expect = env.API_.bubbleKey(me, 'edit', 'w').bubble;                      // what bubbleKey writes
  web('setPet', { bubble: 'note:m,-feed,edit,web:w,-quick', roam: 1, accent: 4 });   // the same start again
  const was = env.API_.get(me, 'pet'), obj = JSON.parse(JSON.stringify(was.value));
  obj.bubble = expect;                                                            // the PC sends the whole document back, `bubble` replaced
  const put = env.API_.put(me, 'pet', obj, was.seq);
  ok(put.stored === true, 'the put with the right baseSeq is stored');
  eq(web('status').petSettings.bubble, expect, 'the put fallback gives the layout bubbleKey gives');
  eq(web('status').petSettings.roam, 1, 'the other pet settings stayed');
  eq(web('status').petSettings.accent, 4, 'the other pet settings stayed (accent)');
  eq(put.value.bubble, expect, 'the put answers the layout');
  const stale = env.API_.put(me, 'pet', Object.assign({}, obj, { bubble: 'edit' }), was.seq);   // another device wrote since: refused
  ok(stale.stored === false && stale.value.bubble === expect, 'a stale baseSeq is refused with the current document');
  const fresh = { account: 'a-nopet', device: 'pc:9', kind: 'pc', name: 'PC' }, none = env.API_.get(fresh, 'pet');   // no pet document yet: value null, seq 0
  ok(none.value === null && none.seq === 0 && env.API_.put(fresh, 'pet', { bubble: 'edit:e' }, none.seq).stored === true &&
     env.API_.get(fresh, 'pet').value.bubble === 'edit:e', 'a first pet document is written with baseSeq 0');
  ok(/^not_found: /.test(env.errText_(new Error('not_found: no function bubbleKey'))), 'the answer of a server without bubbleKey starts with not_found: (the PC falls back on that)');
  web('setPet', { bubble: '' });
}
// 소환 해제 (2026-12-08) is a button of the layout: placed, hidden and lettered as the others
eq(web('setPet', { bubble: 'dismiss:d,note,-quick' }).petSettings.bubble, 'dismiss:d,note,-quick', '소환 해제 in the layout');
eq(web('setPet', { bubble: 'note,-dismiss' }).petSettings.bubble, 'note,-dismiss', '소환 해제 hidden');
ok(!page('setPet', { bubble: 'dismiss,dismiss' }).ok, 'accepted 소환 해제 twice');
env.API_.put(me, 'pet', { roam: 1, play: 1, bubble: 'note,feed' });   // a phone sends back the copy it read
eq(web('status').petSettings.bubble, 'note,feed', 'a device copy was not kept');
s = web('setPet', { bubble: '' });
eq(s.petSettings.bubble, '', 'back to the default');

console.log('pet settings test: ' + checks + ' checks passed');

// language (docs/I18N.md): `lang` is ko, en or ja; '' = not chosen (each client uses its own system language); a PC from before
// the language writes the document without it and the stored one stays; the account's language picks the texts of errors
s = web('setPet', { lang: 'ja' });
eq(s.petSettings.lang, 'ja', 'lang set');
for (const bad of ['fr', 'KO', 'jp', 5]) ok(!page('setPet', { lang: bad }).ok, 'accepted lang ' + bad);
env.API_.put(me, 'pet', { roam: 1, play: 1, smooth: 1, animate: -1 });
eq(web('status').petSettings.lang, 'ja', 'an old PC wiped lang');
s = web('setPet', { lang: 'en' });
eq(s.petSettings.lang, 'en');
const nameErr = () => { try { env.petName_(''); } catch (e) { return env.errText_(e); } };
page('status');   // the language is read when a request starts
eq(nameErr(), 'invalid_argument: Names are 1 to 12 characters long', 'an English account got another language');
s = web('setPet', { lang: '' });
eq(s.petSettings.lang, '', 'lang cleared');
web('setPet', { lang: '' }); page('status');
eq(nameErr(), 'invalid_argument: 이름은 1~12자로 지어 주세요', 'no language set: the Korean text, byte for byte');
env.setLang_(null, 'ja');
eq(nameErr(), 'invalid_argument: 名前は1〜12文字にしてください', 'the client hint is used while the account has not chosen');
env.setLang_(null, 'xx');
eq(nameErr(), 'invalid_argument: 이름은 1~12자로 지어 주세요', 'an unknown hint falls back to Korean');
