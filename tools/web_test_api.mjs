// The real server code (web/api/aimon-api.mjs) on a free port of this machine with a throwaway account in a temp folder,
// for a browser test (tools/modules_web_test.py): prints one line {url, code, key}, where code signs a page in (#c=<code>),
// and runs until its input closes. Never a live service.
import { createHash, createHmac } from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { startApi, CFG } from '../web/api/aimon-api.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const LOGIN = 'ab'.repeat(32), EMAIL = 'test@example.com';
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'aimon-web-test-'));
const secret = path.join(tmp, 'api-secret.js'), modeFile = path.join(tmp, 'mode');
fs.writeFileSync(secret, `var LOGIN_SECRET = '${LOGIN}';\nvar ADMIN_HASHES = ['${createHash('sha256').update('owner@example.com').digest('hex')}'];\n` +
  `var BACKUP_SECRET = '${'cd'.repeat(32)}';\nvar CONTACT_EMAIL = 'owner@example.com';\n`);
fs.writeFileSync(modeFile, 'local\n');
const api = await startApi({ ...CFG, port: 0, upstream: 'http://127.0.0.1:1/exec', data: path.join(tmp, 'data'), secret, modeFile, serverDir: path.join(ROOT, 'server') });
const url = `http://127.0.0.1:${api.port}/api`;
const call = async (fn, args = [], t) => {
  const r = await fetch(url, { method: 'POST', body: JSON.stringify({ fn, args, ...(t ? { t } : {}) }) });
  const o = await r.json();
  if (!o.ok) throw new Error(fn + ': ' + o.error);
  return o.v;
};
const st = await call('loginStart', ['pc', 'TEST-PC']), ts = String(Date.now());
await call('loginDone', [st.nonce, EMAIL, ts, createHmac('sha256', LOGIN).update(`${st.nonce}\n${EMAIL}\n${ts}`).digest('hex')]);
const pc = await call('loginPoll', [st.nonce, 2000]);
console.log(JSON.stringify({ url, code: (await call('webCode', [], pc.key)).code, key: pc.key }));
process.stdin.resume();
process.stdin.on('end', async () => { await api.stop(); fs.rmSync(tmp, { recursive: true, force: true }); process.exit(0); });
