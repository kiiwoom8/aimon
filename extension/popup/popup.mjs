// popup.mjs - the toolbar popup: the account's active Aimon, animated (the pet core as WebAssembly on a canvas, from
// her species pack on the public mirror), her name, level and EXP, 소환 and 메뉴. Signed out, it offers 로그인.
import { PAGE } from '../config.mjs';
import { ApiError, call, getToken, loadAccount, setToken, summon } from '../api.mjs';
import { AimonCore } from '../aimon_core.mjs';
import { loadPack, manifest, packEntry, pictureUrls } from '../packs.mjs';

const $ = (id) => document.getElementById(id);
const msg = (key, ...subs) => { try { return chrome.i18n.getMessage(key, subs.map(String)) || key; } catch (e) { return key; } };
const SCENE_W = 320, SCENE_H = 150, SPRITE_H = 120;

let token = '', account = null, gen = 0, anim = null, shownForm = '', timer = null;

function note(text, bad) { const n = $('note'); n.textContent = text || ''; n.style.color = bad ? 'var(--acc)' : ''; }
function show(view) { $('out').hidden = view !== 'out'; $('in').hidden = view !== 'in'; $('logout').hidden = view !== 'in'; }

function stopAnim() {
  if (anim) { anim.stop = true; try { anim.core.close(); } catch (e) { /* closed */ } }
  anim = null;
}

function showStill(pet) {
  const img = $('still'), urls = pictureUrls(pet);
  $('scene').hidden = true;
  let i = 0;
  img.onerror = () => { if (++i < urls.length) img.src = urls[i]; else img.hidden = true; };
  if (urls.length) { img.src = urls[0]; img.hidden = false; } else img.hidden = true;
}

async function showAnimation(pet) {
  const mine = ++gen;
  stopAnim();
  shownForm = pet.form;
  showStill(pet);   // her picture while the pack comes (the first time it is 8-18 MB), and for a form that has none
  let entry = null;
  try { entry = packEntry(await manifest(), pet.form); } catch (e) { note(msg('packFail')); return; }
  if (!entry) return;
  try {
    const [wasm, { pack, clips }] = await Promise.all([
      fetch(chrome.runtime.getURL('aimon_core.wasm')).then((r) => r.arrayBuffer()), loadPack(pet.form, entry)]);
    if (mine !== gen) return;
    const dpr = Math.min(2, window.devicePixelRatio || 1), c = /canvas (\d+) (\d+)/.exec(clips);
    if (!c) throw new Error('no canvas size in the clip table');
    const spriteH = Math.round(SPRITE_H * dpr), spriteW = Math.round(spriteH * Number(c[1]) / Number(c[2]));
    const core = await AimonCore.load(wasm);
    const now = new Date();
    if (!core.open(pack, clips, { spriteW, spriteH, sceneW: SCENE_W * dpr, sceneH: SCENE_H * dpr,
        minutes: now.getHours() * 60 + now.getMinutes(), seed: (Date.now() & 0xffffff) | 1 })) throw new Error('the pack was refused');
    if (mine !== gen) { core.close(); return; }
    const canvas = $('scene'), ctx = canvas.getContext('2d');
    canvas.width = SCENE_W * dpr; canvas.height = SCENE_H * dpr;
    const sprite = document.createElement('canvas');
    sprite.width = spriteW; sprite.height = spriteH;
    const sctx = sprite.getContext('2d');
    anim = { core, stop: false };
    const me = anim;
    canvas.onclick = () => core.click();
    canvas.hidden = false; $('still').hidden = true;
    const tick = (t) => {
      if (me.stop) return;
      const f = core.step(t);
      if (f.repaint) { const px = core.paint(); if (px) sctx.putImageData(new ImageData(px, spriteW, spriteH), 0, 0); }
      ctx.clearRect(0, 0, canvas.width, canvas.height);
      if (f.visible && f.opacity > 0) { ctx.globalAlpha = f.opacity / 255; ctx.drawImage(sprite, f.x, f.y); ctx.globalAlpha = 1; }
      requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  } catch (e) {
    if (mine === gen) { note(msg('packFail')); showStill(pet); }
  }
}

function where(s) {
  const p = s.presence || {}, d = (s.devices || []).find((x) => x.device === p.owner);
  if (!p.owner || !d) return msg('whereNone');
  return msg(p.shown ? 'whereAt' : 'whereLast', d.name);
}

function render() {
  const { status: s, pet } = account;
  show('in');
  if (!pet) { $('name').textContent = ''; $('level').textContent = ''; return; }
  const name = pet.displayName || pet.formName || pet.lineName || '';
  $('name').textContent = name;
  $('scene').setAttribute('aria-label', name);
  if (pet.stage === 0) {
    $('level').textContent = msg('egg');
    $('exp').textContent = msg('hatchLeft', pet.hatchLeft == null ? '?' : pet.hatchLeft);
    $('fill').style.width = '0%'; $('bar').hidden = true;
  } else {
    const into = Number(pet.into) || 0, need = Math.max(1, Number(pet.need) || 1);
    $('bar').hidden = false;
    $('level').textContent = msg('level', pet.level);
    $('exp').textContent = msg('exp', into, need);
    $('fill').style.width = Math.min(100, Math.round(into * 100 / need)) + '%';
    $('bar').setAttribute('aria-valuemax', String(need));
    $('bar').setAttribute('aria-valuenow', String(into));
    $('bar').setAttribute('aria-label', msg('exp', into, need));
  }
  $('where').textContent = where(s);
  const owner = (s.presence || {}).owner;
  const targets = (s.devices || []).filter((d) => d.online !== false && d.device !== owner);
  const sel = $('device'), keep = sel.value;
  sel.textContent = '';
  targets.forEach((d) => { const o = document.createElement('option'); o.value = d.device; o.textContent = d.name; sel.appendChild(o); });
  if (targets.some((d) => d.device === keep)) sel.value = keep;
  sel.hidden = targets.length < 2;
  $('summon').disabled = !targets.length;
  $('summon').title = targets.length ? '' : msg('noDevice');
  if (!(s.devices || []).length) note(msg('noDevices'));
  if (pet.form && pet.form !== shownForm) showAnimation(pet);
}

async function refresh() {
  try {
    account = await loadAccount(token);
    render();
  } catch (e) {
    if (e instanceof ApiError && e.auth) { await signOut(true); return; }
    note(e instanceof ApiError ? e.message : msg('offline'), true);
  }
}

async function signOut(expired) {
  clearInterval(timer); timer = null;
  stopAnim(); gen++; shownForm = '';
  token = ''; account = null;
  await setToken('');
  show('out');
  note(expired ? msg('expired') : '');
}

async function start() {
  $('brand').textContent = msg('extName');
  $('out-text').textContent = msg('signInText');
  $('login').textContent = msg('signIn');
  $('logout').textContent = msg('signOut');
  $('summon').textContent = msg('summon');
  $('menu').textContent = msg('menu');
  $('device-label').textContent = msg('summonTo');
  document.documentElement.lang = msg('@@ui_locale').slice(0, 2) || 'ko';
  $('menu').onclick = () => chrome.tabs.create({ url: PAGE });
  $('logout').onclick = () => signOut(false);
  $('login').onclick = async () => {
    $('login').disabled = true;
    await chrome.runtime.sendMessage({ t: 'login' });
    $('out-wait').textContent = msg('signInWait');
    $('out-wait').hidden = false;
    window.close();
  };
  $('summon').onclick = async () => {
    const targets = (account.status.devices || []).filter((d) => d.online !== false && d.device !== (account.status.presence || {}).owner);
    const to = $('device').hidden ? (targets[0] && targets[0].device) : $('device').value;
    if (!to) return;
    $('summon').disabled = true; note(msg('summoning'));
    try {
      const s = await summon(token, to);
      account.status = s;
      render();
      note(msg('summoned'));
    } catch (e) {
      note(e instanceof ApiError ? e.message : msg('offline'), true);
      $('summon').disabled = false;
    }
  };
  token = await getToken();
  if (!token) { show('out'); return; }
  show('in');
  $('name').textContent = msg('loading');
  await refresh();
  timer = setInterval(refresh, 15000);
}

start();
