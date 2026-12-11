// Offline check of the three languages (docs/I18N.md) and that every web page script parses: every table has the same keys in ko, en and ja, the placeholders match,
// nothing is empty, and every Korean text a source file shows has a row. Covers the server (server/I18n.js: its rows, and the
// Korean text of every throw site), the web page (server/i18n.html against web.html, social.html, community.html, notes.html, alarms.html), the
// Windows app (aimon_text.c against the C sources) and the phone (res/values*/strings.xml and the table in code).
//
//     node tools/i18n_test.mjs
import assert from 'node:assert/strict';
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import vm from 'node:vm';

const root = new URL('../', import.meta.url);
const read = p => readFileSync(new URL(p, root), 'utf8').replace(/\r\n/g, '\n');
const HANGUL = /[가-힣]/;
let checks = 0;
const ok = (c, msg) => { if (!c) throw new assert.AssertionError({ message: msg }); checks++; };
const holes = s => (String(s).match(/\{[A-Za-z0-9_]+\}/g) || []).sort().join(',');
const problems = [];
const note = m => problems.push(m);

/* ---------------------------------------------------------------- server */
{
  const env = vm.createContext({});
  const src = ['I18n'].map(f => read('server/' + f + '.js')).join('\n');
  vm.runInContext(src + '\nthis.__t = { MSG_ROWS_, MSG_, T_, trKo_, trErr_, setLangNow: l => { LANG_NOW_ = l; } };', env);
  const { MSG_ROWS_, MSG_ } = env.__t;
  const ids = new Set();
  for (const r of MSG_ROWS_) {
    ok(r.length === 4, 'server row ' + r[0] + ' has ' + r.length + ' cells');
    ok(!ids.has(r[0]), 'server id twice: ' + r[0]); ids.add(r[0]);
    for (let i = 1; i < 4; i++) ok(typeof r[i] === 'string' && r[i].length > 0, 'server ' + r[0] + ': empty ' + ['', 'ko', 'en', 'ja'][i]);
    ok(HANGUL.test(r[1]) || !/[a-z]/i.test(r[1]) || ['achv.level5.name', 'achv.level10.name'].includes(r[0]) || r[1] === 'PvP', 'server ' + r[0] + ': ko is not Korean');
    ok(!HANGUL.test(r[2]), 'server ' + r[0] + ': en holds Hangul');
    ok(holes(r[1]) === holes(r[2]) && holes(r[1]) === holes(r[3]), 'server ' + r[0] + ': placeholders differ: ' + holes(r[1]) + ' | ' + holes(r[2]) + ' | ' + holes(r[3]));
  }
  for (const l of ['ko', 'en', 'ja']) ok(Object.keys(MSG_[l]).length === MSG_ROWS_.length, 'server table ' + l + ' size');
  // every name the server shows from a table of Code.js has its rows (Tor_ keeps the Korean one until it does)
  {
    const code = read('server/Code.js');
    const lines = code.slice(code.indexOf('var LINES_ = {'), code.indexOf('var AIMON_STAGE_NAMES_'));
    for (const m of lines.matchAll(/^\s*([a-z]+): \{ name:/gm)) ok(MSG_.ko['line.' + m[1]] !== undefined, 'server: line ' + m[1] + ' has no line.' + m[1] + ' row');
    for (const m of lines.matchAll(/\bid: '([^']+)'/g)) ok(MSG_.ko['form.' + m[1]] !== undefined, 'server: form ' + m[1] + ' has no form.' + m[1] + ' row');
    const catAt = code.indexOf('var CATALOG_ = {'), cat = code.slice(catAt, code.indexOf('\n};', catAt));
    for (const item of cat.split(/\{ id: '/).slice(1)) {
      const id = item.slice(0, item.indexOf("'"));
      for (const k of ['name', 'desc'].concat(/\bsoon: '/.test(item) ? ['soon'] : [])) ok(MSG_.ko['shop.' + id + '.' + k] !== undefined, 'server: shop item ' + id + ' has no shop.' + id + '.' + k + ' row');
    }
  }
  // a Korean throw text turns into the same text in the account's language, and stays itself in Korean
  const T = env.__t;
  T.setLangNow('en');
  ok(T.trErr_('invalid_argument: 이름은 1~12자로 지어 주세요') === 'invalid_argument: Names are 1 to 12 characters long', 'trErr_ en');
  ok(T.trErr_('invalid_argument: 코인이 모자라요 (60 코인 필요, 지금 5 코인)') === 'invalid_argument: Not enough coins (60 needed, you have 5)', 'trErr_ params');
  ok(T.trErr_('internal: offline: 내 PC이(가) 지금 꺼져 있어요. 그 PC에서 아이몬을 켜 주세요') === 'internal: offline: 내 PC is off right now. Start Aimon on that PC', 'trErr_ prefix');
  ok(T.trErr_('auth: no device key') === 'auth: no device key', 'English texts stay');
  T.setLangNow('ja');
  ok(T.trErr_('busy: 이 말은 없어요') === 'busy: 이 말은 없어요', 'unknown Korean stays');
  T.setLangNow('ko');
  ok(T.trErr_('invalid_argument: 이름은 1~12자로 지어 주세요') === 'invalid_argument: 이름은 1~12자로 지어 주세요', 'Korean is untouched');
  // every Korean text of a throw site of the server has a template (the pieces of a text built from parts count together)
  const pieces = MSG_ROWS_.filter(r => /^(e|soc|eng|phrase)\./.test(r[0])).flatMap(r => r[1].split(/\{[A-Za-z0-9_]+\}/));
  const spoken = new Set(MSG_ROWS_.map(r => r[1]));
  for (const f of readdirSync(new URL('server/', root)).filter(f => f.endsWith('.js') && !['I18n.js', 'Species.js', 'secret.js'].includes(f))) {
    const lines = read('server/' + f).split('\n');
    lines.forEach((line, i) => {
      if (!/throw new Error\(/.test(line) && !/return '[^']*[가-힣]/.test(line)) return;
      if (/^\s*(\/\/|\*|\/\*)/.test(line)) return;
      for (const m of line.matchAll(/'((?:[^'\\]|\\.)*)'/g)) {
        const s = m[1];
        if (!HANGUL.test(s)) continue;
        const t = s.replace(/^[a-z_]+: (?:[a-z_]+: )?/, '').trim();
        if (!t) continue;
        if (!pieces.some(p => p.includes(t)) && !spoken.has(t)) note('server/' + f + ':' + (i + 1) + ' Korean text with no row: ' + s);
      }
    });
  }
  console.log('server rows: ' + MSG_ROWS_.length);
}

/* ---------------------------------------------------------------- the web page */
{
  const tables = {};
  const html = read('server/i18n.html');
  const m = /var I18N = (\{[\s\S]*?\n\});/.exec(html);
  ok(m, 'server/i18n.html has no I18N table');
  const I18N = vm.runInNewContext('(' + m[1] + ')');
  const en = I18N.en, ja = I18N.ja;
  const kk = Object.keys(en), jk = Object.keys(ja);
  for (const k of kk) if (!(k in ja)) note('web ja lacks: ' + k);
  for (const k of jk) if (!(k in en)) note('web en lacks: ' + k);
  for (const k of kk) {
    ok(HANGUL.test(k) || /^[A-Za-z]/.test(k), 'web key is not Korean: ' + k);
    ok(k === k.replace(/\s+/g, ' ').trim() || /^[ ]|[ ]$/.test(k), 'web key not normalised: ' + JSON.stringify(k));
    if (!en[k] || (ja[k] !== undefined && !ja[k])) note('web empty translation: ' + k);
    if (ja[k] !== undefined && holes(k) !== holes(en[k])) note('web en placeholders differ: ' + k);
    if (ja[k] !== undefined && holes(k) !== holes(ja[k])) note('web ja placeholders differ: ' + k);
    if (HANGUL.test(en[k] || '') && k !== '한국어') note('web en holds Hangul: ' + k);
  }
  const keys = new Set(kk.map(k => k.replace(/\s+/g, ' ').trim()));
  const norm = s => s.replace(/&[a-z#0-9]+;/g, ' ').replace(/\s+/g, ' ').trim();
  // the Korean pieces of a text that have no row: the whole text, else its attribute values and the text between tags
  const missing = s => {
    const n = norm(s);
    if (!HANGUL.test(n) || keys.has(n)) return [];
    const out = [];
    for (const a of n.matchAll(/(?:title|aria-label|placeholder|alt)="([^"]*)"?/g)) if (HANGUL.test(a[1]) && !keys.has(norm(a[1]))) out.push(norm(a[1]));
    const rest = n.replace(/(?:title|aria-label|placeholder|alt)="[^"]*"?/g, ' ').replace(/^[^<>]*>/, ' ');
    for (const p of rest.split(/<[^>]*>/).map(norm)) if (HANGUL.test(p) && !keys.has(p)) out.push(p);
    return out;
  };
  // JS string literals (comments and regular expressions skipped)
  function literals(code) {
    const out = []; let i = 0, line = 1, prev = '';
    const regexOk = () => /[(,=:\[!&|?{};+\-*%<>~^]$/.test(prev) || prev === '' || /\b(return|typeof|case|in|of)$/.test(prev);
    while (i < code.length) {
      const c = code[i];
      if (c === '\n') { line++; i++; continue; }
      if (c === '/' && code[i + 1] === '/') { while (i < code.length && code[i] !== '\n') i++; continue; }
      if (c === '/' && code[i + 1] === '*') { const j = code.indexOf('*/', i + 2); for (let k = i; k < j; k++) if (code[k] === '\n') line++; i = j + 2; continue; }
      if (c === "'" || c === '"' || c === '`') {
        let j = i + 1, s = '';
        while (j < code.length && code[j] !== c) { if (code[j] === '\\') { s += code[j + 1]; j += 2; continue; } if (code[j] === '\n') line++; s += code[j]; j++; }
        if (HANGUL.test(s)) out.push({ s, line });
        prev = 'x'; i = j + 1; continue;
      }
      if (c === '/' && regexOk()) {
        let j = i + 1, inCls = false;
        while (j < code.length && (code[j] !== '/' || inCls) && code[j] !== '\n') { if (code[j] === '\\') j++; else if (code[j] === '[') inCls = true; else if (code[j] === ']') inCls = false; j++; }
        i = j + 1; prev = 'x'; continue;
      }
      if (!/\s/.test(c)) prev = (prev + c).slice(-8);
      i++;
    }
    return out;
  }
  for (const f of ['web.html', 'social.html', 'community.html', 'notes.html', 'alarms.html']) {
    const src = read('server/' + f);
    // HTML: the markup outside script and style
    const scripts = [...src.matchAll(/<script\b[^>]*>([\s\S]*?)<\/script>/g)];
    const markup = src.replace(/<script\b[\s\S]*?<\/script>/g, '').replace(/<style\b[\s\S]*?<\/style>/g, '').replace(/<!--[\s\S]*?-->/g, '').replace(/<\?[\s\S]*?\?>/g, '');
    for (const t of markup.split(/<[^>]*>/)) if (HANGUL.test(t)) for (const x of missing(t)) note(f + ' text with no row: ' + x);
    for (const a of markup.matchAll(/\b(?:title|aria-label|placeholder|alt)="([^"]*)"/g)) if (HANGUL.test(a[1])) for (const x of missing(a[1])) note(f + ' attribute with no row: ' + x);
    const code = scripts.map(s => s[1]).join('\n');
    // every script of the page parses (2026-12-07: a scripted edit left a raw line break in a string and the whole 메모 script died)
    scripts.forEach((s, n) => { checks++; try { new Function(s[1].replace(/<\?[\s\S]*?\?>/g, '0')); } catch (e) { note(f + ' script ' + (n + 1) + ' does not parse: ' + e.message); } });
    const lits = literals(code);
    if (process.env.I18N_VERBOSE) console.log(f, 'literals with Hangul:', lits.length);
    for (const l of lits) for (const x of missing(l.s)) note(f + ':' + l.line + ' script text with no row: ' + JSON.stringify(x) + (process.env.I18N_ALL ? '   [in: ' + l.s.slice(0, 80).split(String.fromCharCode(10)).join(' ') + ']' : ''));
  }
  console.log('web rows: ' + kk.length);
}

// ---- the PC: aimon_text.c ---------------------------------------------------------------------------------------
{
  const text = read('aimon_text.c'), head = read('aimon_text.h');
  const unesc = x => x.replace(/\\(.)/g, (m, c) => c === 'n' ? '\n' : c === 't' ? '\t' : c);
  const rowRe = /\/\* (T_[A-Z0-9_]+) \*\/ \{\{L"((?:[^"\\]|\\.)*)",\s*L"((?:[^"\\]|\\.)*)",\s*L"((?:[^"\\]|\\.)*)"\}\},/g;
  const spec = x => (x.match(/%[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|I64|I32|z)?[sdiuxXcp]|%%/g) || []).sort().join(' ');
  const rows = [...text.matchAll(rowRe)].map(m => ({ id: m[1], t: [unesc(m[2]), unesc(m[3]), unesc(m[4])] }));
  const enumIds = [...head.matchAll(/^\s+(T_[A-Z0-9_]+),$/gm)].map(m => m[1]).filter(x => x !== 'T__COUNT');
  checks++;
  if (rows.length !== enumIds.length || rows.some((r, i) => r.id !== enumIds[i])) note('PC: aimon_text.c rows and the TextId enum differ (' + rows.length + ' rows, ' + enumIds.length + ' ids)');
  const srcFiles = readdirSync(new URL('.', root)).filter(f => /\.c$/.test(f) && f !== 'aimon_text.c').map(f => [f, read(f)]);
  for (const r of rows) {
    checks++;
    for (let i = 0; i < 3; i++) if (!r.t[i]) note('PC ' + r.id + ': empty ' + ['ko', 'en', 'ja'][i]);
    if (spec(r.t[0]) !== spec(r.t[1]) || spec(r.t[0]) !== spec(r.t[2])) note('PC ' + r.id + ': printf parts differ: ' + spec(r.t[0]) + ' | ' + spec(r.t[1]) + ' | ' + spec(r.t[2]));
    if (!HANGUL.test(r.t[0]) && r.t[0] !== r.t[1]) note('PC ' + r.id + ': an English source text must equal en');
    if (HANGUL.test(r.t[1])) note('PC ' + r.id + ': Hangul in the English text');
    if (HANGUL.test(r.t[2])) note('PC ' + r.id + ': Hangul in the Japanese text');
    if (!/[぀-ヿ一-鿿]/.test(r.t[2])) note('PC ' + r.id + ': the Japanese text has no Japanese');
    if (!srcFiles.some(([, c]) => new RegExp('\\b' + r.id + '\\b').test(c))) note('PC ' + r.id + ': used nowhere');
  }
  // every Korean text a PC source shows goes through TX(): what is left is the help window's English rows (the allowed counts)
  const allowed = { 'tray.c': 3 };
  for (const [f, c] of srcFiles) {
    let n = 0;
    for (const line of c.split('\n')) {
      const code = line.replace(/\/\/.*$/, '');
      for (const m of code.matchAll(/L?"((?:[^"\\]|\\.)*)"/g)) if (HANGUL.test(m[1])) n++;
    }
    checks++;
    if (n !== (allowed[f] || 0)) note('PC ' + f + ': ' + n + ' string literal(s) with Hangul, expected ' + (allowed[f] || 0) + ' (use TX(id))');
  }
  console.log('PC rows: ' + rows.length);
}

// ---- the phone: Tx.java and res/values* -------------------------------------------------------------------------
{
  const dir = 'android/app/src/main/';
  const jdir = new URL(dir + 'java/com/kiiwoom8/aimon/', root);
  const text = read(dir + 'java/com/kiiwoom8/aimon/Tx.java');
  const unesc = x => x.replace(/\\(.)/g, (m, c) => c === 'n' ? '\n' : c);
  const rowRe = /\{"([A-Z0-9_]+)",\s*"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\},/g;
  const spec = x => (x.match(/%[-+ #0]*\d*(?:\.\d+)?[sdx]|%%/g) || []).sort().join(' ');
  const rows = [...text.matchAll(rowRe)].map(m => ({ id: m[1], t: [unesc(m[2]), unesc(m[3]), unesc(m[4])] }));
  const ids = new Set(rows.map(r => r.id));
  checks++;
  if (ids.size !== rows.length) note('phone: duplicate ids in Tx.java');
  const javas = readdirSync(jdir).filter(f => /\.java$/.test(f) && f !== 'Tx.java').map(f => [f, read(dir + 'java/com/kiiwoom8/aimon/' + f)]);
  const used = new Set();
  for (const [f, c] of javas) for (const m of c.matchAll(/\bTx\.t\("([A-Z0-9_]+)"/g)) { used.add(m[1]); checks++; if (!ids.has(m[1])) note('phone ' + f + ': Tx.t("' + m[1] + '") has no row'); }
  for (const r of rows) {
    checks++;
    for (let i = 0; i < 3; i++) if (!r.t[i]) note('phone ' + r.id + ': empty ' + ['ko', 'en', 'ja'][i]);
    if (spec(r.t[0]) !== spec(r.t[1]) || spec(r.t[0]) !== spec(r.t[2])) note('phone ' + r.id + ': format parts differ: ' + spec(r.t[0]) + ' | ' + spec(r.t[1]) + ' | ' + spec(r.t[2]));
    if (HANGUL.test(r.t[1])) note('phone ' + r.id + ': Hangul in the English text');
    if (HANGUL.test(r.t[2])) note('phone ' + r.id + ': Hangul in the Japanese text');
    if (!/[぀-ヿ一-鿿]/.test(r.t[2])) note('phone ' + r.id + ': the Japanese text has no Japanese');
    if (!used.has(r.id)) note('phone ' + r.id + ': used nowhere');
  }
  // no Korean left in the code outside comments (the allowed: none)
  for (const [f, c] of javas) {
    let n = 0;
    for (const line of c.replace(/\/\*[\s\S]*?\*\//g, '').split('\n')) {
      const code = line.replace(/(^|[^:])\/\/.*$/, '$1');
      for (const m of code.matchAll(/"((?:[^"\\]|\\.)*)"/g)) if (HANGUL.test(m[1])) n++;
    }
    checks++;
    if (n) note('phone ' + f + ': ' + n + ' string literal(s) with Hangul (use Tx.t)');
  }
  // the resource strings: the same names in values (ko), values-en and values-ja
  const names = p => [...read(dir + 'res/' + p + '/strings.xml').matchAll(/<string name="([a-z_]+)"(?![^>]*translatable="false")[^>]*>([^<]*)</g)].map(m => [m[1], m[2]]);
  const en = names('values'), ko = names('values-ko'), ja = names('values-ja');
  const trans = en.filter(([n]) => !/^(api_url|web_url)$/.test(n));
  checks++;
  for (const [n, v] of trans) {
    const k = ko.find(x => x[0] === n), j = ja.find(x => x[0] === n);
    if (HANGUL.test(v)) note('phone res: Hangul in values (English) ' + n);
    if (!k) note('phone res: ' + n + ' missing in values-ko');
    else if (!HANGUL.test(k[1])) note('phone res: ' + n + ' in values-ko should be Korean');
    if (!j) note('phone res: ' + n + ' missing in values-ja');
    else if (HANGUL.test(j[1]) || !/[぀-ヿ一-鿿]/.test(j[1])) note('phone res: ' + n + ' in values-ja should be Japanese');
  }
  for (const [n] of [...ko, ...ja]) if (!en.some(x => x[0] === n)) note('phone res: ' + n + ' only in a translation');
  if (read(dir + 'res/layout/aimon_home_widget.xml').replace(/<!--[\s\S]*?-->/g, '').match(/android:text="[^"@][^"]*[가-힣]/)) note('phone res: Korean text left in the widget layout');
  console.log('phone rows: ' + rows.length);
}

if (problems.length) {
  console.error(problems.length + ' problems:\n' + problems.slice(0, process.env.I18N_ALL ? 1e6 : 400).join('\n'));
  process.exit(1);
}
console.log('i18n test: ' + checks + ' checks passed');
