// packs.mjs - a form's animation pack from the public release mirror, the way the phone does it
// (android/.../AimonPacks.java, docs/SPECIES.md 8): packs.json lists every form's sha256; <form>-z.vtm and
// <form>.clips are verified against it. Cache Storage keeps a verified pack under its hash, so a pack of 8-18 MB
// is downloaded once.
import { RELEASE_BASES, PICTURE_BASE } from './config.mjs';

const CACHE = 'aimon-packs-1';
const MAX_BYTES = 96 * 1024 * 1024;

async function fetchBytes(name, max) {
  let last = null;
  for (const base of RELEASE_BASES) {
    try {
      const r = await fetch(base + name, { redirect: 'follow' });
      if (!r.ok) throw new Error('HTTP ' + r.status + ' for ' + name);
      const b = new Uint8Array(await r.arrayBuffer());
      if (b.length > max) throw new Error(name + ' is too large');
      return b;
    } catch (e) { last = e; }
  }
  throw last;
}

export async function sha256Hex(bytes) {
  const d = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  return Array.from(d, (v) => v.toString(16).padStart(2, '0')).join('');
}

async function cacheOpen() { try { return typeof caches === 'undefined' ? null : await caches.open(CACHE); } catch (e) { return null; } }

export async function manifest() {
  const cache = await cacheOpen(), key = 'https://aimon.invalid/packs.json';
  try {
    const b = await fetchBytes('packs.json', 2 * 1024 * 1024);
    const m = JSON.parse(new TextDecoder().decode(b));
    if (cache) await cache.put(key, new Response(b)).catch(() => {});
    return m;
  } catch (e) {
    const hit = cache && await cache.match(key);
    if (hit) return JSON.parse(await hit.text());
    throw e;
  }
}

// the pack of exactly this form, or null (an egg or form without a pack shows its picture instead)
export function packEntry(man, form) {
  const e = man && Object.prototype.hasOwnProperty.call(man, form) ? man[form] : null;
  return e && e.z && e.clips ? e : null;
}

async function verified(name, sha, max) {
  const cache = await cacheOpen(), key = 'https://aimon.invalid/pack/' + name + '/' + sha;
  const hit = cache && await cache.match(key);
  if (hit) return new Uint8Array(await hit.arrayBuffer());
  const b = await fetchBytes(name, max);
  if ((await sha256Hex(b)).toLowerCase() !== String(sha).toLowerCase()) throw new Error(name + ' sha256 mismatch');
  if (cache) {
    await cache.put(key, new Response(b)).catch(() => {});
    for (const k of await cache.keys()) {   // an older version of this file goes
      const u = k.url;
      if (u.startsWith('https://aimon.invalid/pack/' + name + '/') && u !== key) await cache.delete(k);
    }
  }
  return b;
}

export async function loadPack(form, entry) {
  const [pack, clips] = await Promise.all([verified(form + '-z.vtm', entry.z, MAX_BYTES), verified(form + '.clips', entry.clips, 1 << 20)]);
  return { pack, clips: new TextDecoder().decode(clips) };
}

// the picture the web page shows: the sit pose, else the reference (an egg has no sit pose)
export function pictureUrls(pet) {
  if (!pet || !pet.line || !pet.form) return [];
  const base = PICTURE_BASE + encodeURIComponent(pet.line) + '/art/' + encodeURIComponent(pet.form);
  const urls = [];
  if (pet.stage !== 0) urls.push(base + '/hubs/sit%404x.png');
  urls.push(base + '/reference%404x.png');
  return urls;
}
