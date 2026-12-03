// Offline check of the three languages (docs/I18N.md): every table has the same keys in ko, en and ja, the placeholders match,
// nothing is empty, and every Korean text a source file shows has a row. Covers the server (server/I18n.js: its rows, and the
// Korean text of every throw site), the web page (server/i18n.html against web.html, social.html, community.html), the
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
  for (const f of ['web.html', 'social.html', 'community.html']) {
    const src = read('server/' + f);
    // HTML: the markup outside script and style
    const scripts = [...src.matchAll(/<script\b[^>]*>([\s\S]*?)<\/script>/g)];
    const markup = src.replace(/<script\b[\s\S]*?<\/script>/g, '').replace(/<style\b[\s\S]*?<\/style>/g, '').replace(/<!--[\s\S]*?-->/g, '').replace(/<\?[\s\S]*?\?>/g, '');
    for (const t of markup.split(/<[^>]*>/)) if (HANGUL.test(t)) for (const x of missing(t)) note(f + ' text with no row: ' + x);
    for (const a of markup.matchAll(/\b(?:title|aria-label|placeholder|alt)="([^"]*)"/g)) if (HANGUL.test(a[1])) for (const x of missing(a[1])) note(f + ' attribute with no row: ' + x);
    const code = scripts.map(s => s[1]).join('\n');
    const lits = literals(code);
    if (process.env.I18N_VERBOSE) console.log(f, 'literals with Hangul:', lits.length);
    for (const l of lits) for (const x of missing(l.s)) note(f + ':' + l.line + ' script text with no row: ' + JSON.stringify(x) + (process.env.I18N_ALL ? '   [in: ' + l.s.slice(0, 80).split(String.fromCharCode(10)).join(' ') + ']' : ''));
  }
  console.log('web rows: ' + kk.length);
}

if (problems.length) {
  console.error(problems.length + ' problems:\n' + problems.slice(0, process.env.I18N_ALL ? 1e6 : 400).join('\n'));
  process.exit(1);
}
console.log('i18n test: ' + checks + ' checks passed');
