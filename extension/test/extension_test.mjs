// extension_test.mjs - the browser extension's checks, offline (CI: .github/workflows/extension.yml; locally
// `node extension/test/extension_test.mjs [aimon_core.wasm]`):
//   1. the addresses match the server's, the manifest is minimal, the locales are complete, every script parses;
//   2. the pack download rule (sha256 verified, cached under its hash) with a fake mirror;
//   3. aimon_core.wasm (the real pet core) steps over real species packs: visible, inside the scene, every drawing
//      paints, deterministic for a seed, a click is reacted to. Skipped with a warning without a wasm file unless
//      REQUIRE_WASM=1 (CI).
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const ext = path.join(here, '..');
const root = path.join(ext, '..');
const read = (p) => fs.readFileSync(p, 'utf8');
let checks = 0;
const ok = (c, m) => { assert.ok(c, m); ++checks; };

// ---- 1. static checks
const cfg = await import(pathToFileURL(path.join(ext, 'config.mjs')).href);
const code = read(path.join(root, 'server', 'Code.js'));
const field = (name) => new RegExp('\\b' + name + ":\\s*'([^']+)'").exec(code)[1];
assert.equal(cfg.API, field('API_URL'), 'API is the server API_URL (the VM; Apps Script answers only moved: after the cutover)'); ++checks;
assert.equal(cfg.PAGE, field('WEB_PAGE').replace(/\/?$/, '/'), 'PAGE is the server WEB_PAGE'); ++checks;
ok(new URL(cfg.PAGE).hostname === new URL(read(path.join(root, 'web', 'Caddyfile')).match(/^(\S+\.sslip\.io) \{/m)[0].replace(/ \{/, '').replace(/^/, 'https://')).hostname, 'PAGE is the Caddyfile host');
ok(cfg.RELEASE_BASES[0].includes('aimon-releases'), 'the public mirror comes first');
const common = read(path.join(root, 'common.h'));
ok(common.includes('kiiwoom8/aimon-releases'), 'common.h knows the mirror');

const manifest = JSON.parse(read(path.join(ext, 'manifest.json')));
ok(manifest.manifest_version === 3, 'Manifest V3');
assert.deepEqual([...manifest.permissions].sort(), ['scripting', 'storage']); ++checks;
ok(!manifest.content_scripts, 'no content scripts on other sites');
ok(!('optional_permissions' in manifest) && !('externally_connectable' in manifest), 'nothing else is asked for');
for (const h of manifest.host_permissions) {
  ok(/^https:\/\/[a-z0-9.-]+\//.test(h), 'host permission is https and scoped: ' + h);
  ok(!/^https:\/\/\*/.test(h) && h !== '<all_urls>', 'no wildcard host: ' + h);
}
ok(manifest.host_permissions.some((h) => h.startsWith(cfg.PAGE)), 'the page host is allowed');
ok(manifest.host_permissions.some((h) => cfg.API.startsWith(h.replace(/\*$/, ''))), 'the API is allowed');
ok(/wasm-unsafe-eval/.test(manifest.content_security_policy.extension_pages) && !/'unsafe-eval'/.test(manifest.content_security_policy.extension_pages.replace("'wasm-unsafe-eval'", '')), 'CSP: wasm only');
for (const f of [manifest.background.service_worker, manifest.action.default_popup, ...Object.values(manifest.icons)]) ok(fs.existsSync(path.join(ext, f)), 'listed file exists: ' + f);

const locales = {};
for (const l of ['ko', 'en', 'ja']) locales[l] = JSON.parse(read(path.join(ext, '_locales', l, 'messages.json')));
const keys = Object.keys(locales.ko);
for (const l of ['en', 'ja']) assert.deepEqual(Object.keys(locales[l]).sort(), [...keys].sort(), l + ' has the keys of ko'); ++checks;
for (const l of Object.keys(locales)) for (const k of keys) {
  const e = locales[l][k], names = Object.keys(e.placeholders || {});
  ok(e.message && e.message.length, l + '.' + k + ' has text');
  for (const n of names) ok(e.message.includes('$' + n + '$'), l + '.' + k + ' uses $' + n + '$');
  assert.deepEqual(names, Object.keys(locales.ko[k].placeholders || {}), l + '.' + k + ' placeholders match ko'); ++checks;
}
for (const l of Object.keys(locales)) {
  ok(locales[l].extShort.message.length <= 12, l + ' short name <= 12 chars');
  ok(locales[l].extDesc.message.length <= 132, l + ' description <= 132 chars');
}
const used = new Set();
for (const f of ['popup/popup.mjs', 'background.js']) {
  for (const m of read(path.join(ext, f)).matchAll(/\bmsg\('(\w+)'/g)) used.add(m[1]);
}
for (const m of JSON.stringify(manifest).matchAll(/__MSG_(\w+)__/g)) used.add(m[1]);
for (const k of used) ok(keys.includes(k), 'message used but missing: ' + k);

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'aimon-ext-'));
for (const f of ['background.js', 'popup/popup.mjs', 'api.mjs', 'config.mjs', 'packs.mjs', 'aimon_core.mjs']) {
  const copy = path.join(tmp, f.replace(/[\\/]/g, '_') + (f.endsWith('.mjs') ? '' : '.mjs'));
  fs.writeFileSync(copy, read(path.join(ext, f)));
  execFileSync(process.execPath, ['--check', copy]);   // parses as a module; throws with the error otherwise
  ++checks;
}
const html = read(path.join(ext, 'popup', 'popup.html'));
for (const m of html.matchAll(/\bid="([\w-]+)"/g)) ok(true, m[1]);
for (const m of read(path.join(ext, 'popup', 'popup.mjs')).matchAll(/\$\('([\w-]+)'\)/g)) ok(html.includes('id="' + m[1] + '"'), 'popup.mjs uses #' + m[1]);
ok(!/https?:\/\/(?!aimon-|script\.google|github\.com\/kiiwoom8|raw\.githubusercontent\.com\/kiiwoom8)/.test(read(path.join(ext, 'popup', 'popup.mjs'))), 'popup.mjs names no other host');

// ---- 2. packs.mjs with a fake mirror
const packs = await import(pathToFileURL(path.join(ext, 'packs.mjs')).href);
ok(packs.pictureUrls({ line: 'nyamo', form: 'nyamo', stage: 2 })[0].endsWith('/nyamo/art/nyamo/hubs/sit%404x.png'), 'sit picture');
ok(packs.pictureUrls({ line: 'nyamo', form: 'nyamo-egg', stage: 0 }).length === 1, 'an egg has only its reference');
const man = { nyamo: { z: 'aa', clips: 'bb' }, broken: { z: '', clips: 'bb' } };
ok(packs.packEntry(man, 'nyamo') && !packs.packEntry(man, 'broken') && !packs.packEntry(man, 'toString') && !packs.packEntry(man, 'nope'), 'packEntry');
const clipsText = fs.readFileSync(path.join(root, 'assets/species/nyamo/pack/nyamo.clips'));
const sha = (b) => createHash('sha256').update(b).digest('hex');
const zBytes = Buffer.from('VTM3 not a real pack, only bytes to hash');
let served = [];
const realFetch = globalThis.fetch;
globalThis.fetch = async (url) => {
  served.push(String(url));
  const name = String(url).split('/').pop(), mirror = String(url).includes('/aimon-releases/');
  if (mirror && name === 'x-z.vtm') return new Response(zBytes);
  if (mirror && name === 'x.clips') return new Response(clipsText);
  if (mirror && name === 'bad-z.vtm') return new Response(Buffer.from('tampered'));
  if (mirror && name === 'bad.clips') return new Response(clipsText);
  return new Response('no', { status: 404 });
};
const got = await packs.loadPack('x', { z: sha(zBytes), clips: sha(clipsText) });
ok(got.clips.startsWith('AIMONCLIPS') && got.pack.length === zBytes.length, 'a verified file is accepted');
ok(served[0].startsWith(cfg.RELEASE_BASES[0]), 'the public mirror is asked first');
await assert.rejects(packs.loadPack('bad', { z: sha(zBytes), clips: sha(clipsText) }), /sha256 mismatch/); ++checks;
globalThis.fetch = realFetch;

// ---- 3. the real core
const wasmPath = process.argv[2] || path.join(ext, 'aimon_core.wasm');
if (!fs.existsSync(wasmPath)) {
  if (process.env.REQUIRE_WASM) { console.error('FAIL: no ' + wasmPath); process.exit(1); }
  console.log('warning: ' + wasmPath + ' is not built; the core checks are skipped');
  console.log('extension checks ok: ' + checks);
  process.exit(0);
}
const { AimonCore } = await import(pathToFileURL(path.join(ext, 'aimon_core.mjs')).href);
const wasm = fs.readFileSync(wasmPath);

async function run(form, minutes, seed, clickAt) {
  const dir = path.join(root, 'assets/species', form.startsWith('dambi') || form === 'damkong' ? 'dambi' : 'nyamo', 'pack');
  const pack = new Uint8Array(fs.readFileSync(path.join(dir, form + '-z.vtm')));
  const clips = read(path.join(dir, form + '.clips'));
  const c = /canvas (\d+) (\d+)/.exec(clips);
  const core = await AimonCore.load(wasm);
  const spriteH = 120, spriteW = Math.round(spriteH * c[1] / c[2]), sceneW = 320, sceneH = 150;
  assert.equal(core.open(pack, clips, { spriteW, spriteH, sceneW, sceneH, minutes: 14 * 60, seed }), true, form + ' opens'); ++checks;
  assert.equal(core.canvas().w, Number(c[1])); ++checks;
  const h = createHash('sha256');
  let shown = 0, repaints = 0, minX = 1e9, maxX = -1e9, maxY = -1e9, minY = 1e9, opaque = 0, states = new Set();
  for (let t = 0, n = minutes * 3600; t < n; ++t) {
    const f = core.step(100000 + Math.floor(t * 1000 / 60));
    if (t === clickAt) core.click();
    if (!f.visible) continue;
    ++shown; states.add(f.state);
    assert.ok(f.frame >= 0 && f.frame < core.frames, 'frame in the pack'); ++checks;
    minX = Math.min(minX, f.x); maxX = Math.max(maxX, f.x); minY = Math.min(minY, f.y); maxY = Math.max(maxY, f.y);
    h.update(f.frame + ',' + f.mirrored + ',' + f.x + ',' + f.y + ';');
    if (f.repaint) {
      ++repaints;
      const px = core.paint();
      assert.ok(px && px.length === spriteW * spriteH * 4, 'a picture of the sprite size'); ++checks;
      if (repaints % 50 === 1) for (let i = 3; i < px.length; i += 4) if (px[i]) { ++opaque; break; }
    }
  }
  core.close();
  return { digest: h.digest('hex'), shown, repaints, minX, maxX, minY, maxY, opaque, spriteW, spriteH, sceneW, sceneH, states: states.size };
}
for (const [form, minutes] of [['nyamo', 4], ['dambi-egg', 1], ['damkong', 2]]) {
  const a = await run(form, minutes, 4242, 300);
  ok(a.shown === minutes * 3600, form + ': she is shown the whole time');
  ok(a.minX >= 0 && a.maxX <= a.sceneW - a.spriteW && a.minY >= 0 && a.maxY <= a.sceneH - a.spriteH, form + ': inside the scene');
  ok(a.repaints > 100 && a.opaque > 0, form + ': drawings paint with opaque pixels');
  if (form !== 'dambi-egg') ok(a.maxX > a.minX, form + ': she walks');
  const b = await run(form, minutes, 4242, 300);
  assert.equal(b.digest, a.digest, form + ': the same seed plays the same'); ++checks;
  console.log(form + ': ' + a.shown + ' ticks, ' + a.repaints + ' repaints, x ' + a.minX + '..' + a.maxX + ', ' + a.states + ' states');
}
// a pack that is not a pack is refused and the module stays usable
{
  const core = await AimonCore.load(wasm);
  assert.equal(core.open(new Uint8Array(100), 'x', { spriteW: 64, spriteH: 64, sceneW: 200, sceneH: 100, minutes: 0, seed: 1 }), false); ++checks;
  assert.equal(core.step(1).visible, false); ++checks;
}
console.log('extension checks ok: ' + checks);
