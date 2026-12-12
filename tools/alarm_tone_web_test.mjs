// Offline check of the alarm-tone editor in server/alarms.html (docs/SERVER.md "Alarm tones"): the time fields, the
// handles' limits, the choice saved with the alarm, and the upload order (alarmToneBegin, one raw POST, alarmToneFinish
// with the receipt; {have:true} sends nothing). The page's own tone section runs in a sandbox with a stubbed DOM, call,
// fetch, crypto and audio; the browser itself is not driven here.
//
//     node tools/alarm_tone_web_test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

const src = readFileSync(new URL('../server/alarms.html', import.meta.url), 'utf8').replace(/\r\n/g, '\n');
const from = src.indexOf('/* 알람 음악 (docs');
const to = src.indexOf('function alBusy(on)');
assert.ok(from > 0 && to > from, 'the tone section is in alarms.html');
const section = src.slice(from, to);

let checks = 0;
const K = 'aa'.repeat(32);   // the digest the stub gives
const ok = (c, msg) => { assert.ok(c, msg); checks++; };
const flush = async () => { for (let i = 0; i < 20; i++) await new Promise(r => setTimeout(r, 0)); };

function sandbox(opts = {}) {
  const els = {};
  const $ = id => els[id] || (els[id] = { value: '', textContent: '', innerHTML: '', disabled: false, max: 0 });
  const calls = [], fetches = [];
  const decoded = { duration: 2.5, getChannelData: () => Float32Array.from([0, 0.5, -1, 0.25, 0, 0.1, 0.2, 0.3]) };
  const ctx = vm.createContext({
    setTimeout, Promise, Float32Array, Uint8Array, Math, Number, String, Array, isFinite, isNaN, console,
    $, t: s => s, esc: s => String(s), al2: n => ('0' + n).slice(-2),
    document: { querySelector: () => ({ disabled: false }) },
    getComputedStyle: () => ({ getPropertyValue: () => '' }),
    requestAnimationFrame: () => 0, cancelAnimationFrame: () => {},
    window: { AudioContext: class { decodeAudioData() { return opts.decodeFails ? Promise.reject(new Error('bad')) : Promise.resolve(decoded); } } },
    crypto: { subtle: { digest: async () => new Uint8Array(32).fill(0xaa).buffer } },
    call: (fn, args, done, refused) => {
      calls.push({ fn, arg: args[0] });
      const r = opts.replies && opts.replies[fn];
      if (r === undefined) return done([]);
      return done(r);
    },
    fetch: async (url, init) => {
      fetches.push({ url, init });
      if (opts.postOk === false) return { ok: false, status: 500 };
      return { ok: true, status: 200, json: async () => ({ ok: true, bytes: 1000, r: 'cd'.repeat(32) }) };
    },
  });
  vm.runInContext(section + '\nthis.__st = alToneState;', ctx);
  return { ctx, els, calls, fetches, run: code => vm.runInContext(code, ctx) };
}

// 1. time fields: m:ss.d both ways; a bare seconds value is read too; bad text is refused
{
  const s = sandbox();
  assert.deepEqual([...s.run('[alToneFmt(0), alToneFmt(12500), alToneFmt(65300)]')], ['0:00.0', '0:12.5', '1:05.3']);
  assert.deepEqual([...s.run('[alToneParse("0:00.0"), alToneParse("1:05.3"), alToneParse("12.5"), alToneParse("0:12.5")]')], [0, 65300, 12500, 12500]);
  ok(Number.isNaN(s.run('alToneParse("abc")')) && Number.isNaN(s.run('alToneParse("1:75")')), 'bad time text is refused');
  ok(true, 'time fields round-trip');
}

// 2. handles: the start and end never cross, and a part is capped at 180 s
{
  const s = sandbox();
  s.run('__st.buf = {}; __st.dur = 200000; __st.cur = { k: "aa", n: "a.mp3", s: 0, e: 0 }; __st.s = 0; __st.e = 0;');
  s.run('alToneSet("e", 190000)');
  ok(s.run('__st.s') === 10000 && s.run('__st.e') === 190000, 'an end at 190 s pulls the start to 10 s so the part is 180 s');
  s.run('alToneSet("s", 0)');
  ok(s.run('__st.s') === 0 && s.run('__st.e') === 180000, 'a start at 0 caps the end at 180 s');
  s.run('alToneSet("s", 170000)');
  ok(s.run('__st.s') === 170000 && s.run('__st.e') === 180000, 'a start moved near the end keeps its end');
  s.run('alToneSet("s", 999999)');
  ok(s.run('__st.s') === 179900 && s.run('__st.e') === 180000, 'a start past the end stops 100 ms before it');
}

// 3. what the alarm saves
{
  const s = sandbox();
  s.run('__st.cur = null;');
  ok(s.run('alToneSelection()') === null, '기본 소리 saves no tone');
  s.run('__st.buf = {}; __st.dur = 200000; __st.cur = { k: "aa", n: "a.mp3" }; __st.s = 1000; __st.e = 182000;');
  ok(s.run('alToneSelection()') === false && s.els.alToneStatus.textContent === '한 번에 최대 3분까지 울려요.', 'a part over 180 s is refused with the reason');
  s.run('__st.s = 5000; __st.e = 4000;');
  ok(s.run('alToneSelection()') === false && s.els.alToneStatus.textContent === '시작은 끝보다 앞이어야 해요.', 'a start after the end is refused with the reason');
  s.run('__st.s = 1000.4; __st.e = 6000.6;');
  const pick = s.run('alToneSelection()');
  ok(pick.k === 'aa' && pick.n === 'a.mp3' && pick.s === 1000 && pick.e === 6001, 'the saved tone is {k,n,s,e} in whole ms');
}

// 4. a file of the wrong type is refused before anything is sent
{
  const s = sandbox();
  s.run('alToneFile({ name: "song.ogg", size: 10, arrayBuffer: async () => new ArrayBuffer(10) })');
  await flush();
  ok(s.calls.length === 0 && s.fetches.length === 0, 'a .ogg is not sent');
  ok(s.els.alToneStatus.textContent === '이 파일은 읽을 수 없어요. mp3, m4a, aac, wav, flac 파일을 골라 주세요.', 'the reason is shown');
}

// 5. a new file: Begin, one raw POST of the same file, Finish with the receipt, then the list
{
  const s = sandbox({ replies: {
    alarmToneBegin: { url: 'https://vm/parcel/tone-up/x/aa?n=1000&e=1&s=z', exp: 1 },
    alarmToneFinish: { k: K },
    alarmToneList: [{ k: K, n: 'song.mp3', size: 1000, at: 1 }],
  } });
  const file = { name: 'song.mp3', size: 1000, arrayBuffer: async () => new ArrayBuffer(1000) };
  s.ctx.__file = file;
  s.run('alToneFile(__file)');
  await flush();
  const order = s.calls.map(c => c.fn).join(',');
  ok(order === 'alarmToneBegin,alarmToneFinish,alarmToneList', 'Begin, then Finish, then the list: ' + order);
  ok(s.calls[0].arg.k === K && s.calls[0].arg.n === 'song.mp3' && s.calls[0].arg.size === 1000, 'Begin names k, n and size');
  ok(s.fetches.length === 1 && s.fetches[0].init.method === 'POST' && s.fetches[0].init.body === file, 'the file goes once, as the raw body');
  ok(s.calls[1].arg.k === K && s.calls[1].arg.r === 'cd'.repeat(32), 'Finish carries the receipt r');
  ok(s.run('__st.busy') === false && s.run('__st.cur.k') === K, 'the uploaded tone is the one chosen');
  ok(s.run('__st.s') === 0 && s.run('__st.e') === 2500, 'the default part is the start of the file, up to 180 s');
  ok(s.els.alToneStatus.textContent === '음악을 올렸어요.', 'the upload says it is done');
}

// 6. the account already has the bytes: no POST, no Finish
{
  const s = sandbox({ replies: { alarmToneBegin: { have: true }, alarmToneList: [] } });
  s.ctx.__file = { name: 'song.m4a', size: 1000, arrayBuffer: async () => new ArrayBuffer(1000) };
  s.run('alToneFile(__file)');
  await flush();
  ok(s.calls.map(c => c.fn).join(',') === 'alarmToneBegin,alarmToneList' && s.fetches.length === 0, 'have:true sends nothing and needs no Finish');
}

// 7. a failed POST chooses nothing and says so; the save is not blocked after it
{
  const s = sandbox({ postOk: false, replies: { alarmToneBegin: { url: 'https://vm/x' } } });
  s.ctx.__file = { name: 'song.wav', size: 1000, arrayBuffer: async () => new ArrayBuffer(1000) };
  s.run('alToneFile(__file)');
  await flush();
  ok(s.run('__st.cur') === null && s.run('__st.busy') === false, 'a failed upload chooses nothing and frees the save');
  ok(s.els.alToneStatus.textContent === '음악을 올리지 못했어요. 다시 골라 주세요.', 'the failure is shown');
  ok(s.calls.map(c => c.fn).join(',') === 'alarmToneBegin', 'no Finish after a failed POST');
}

console.log('alarm tone web test: ' + checks + ' checks passed');
