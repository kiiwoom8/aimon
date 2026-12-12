import assert from 'node:assert/strict';
import http from 'node:http';
import { createToneCycle } from '../web/api/tone-cycle.mjs';

const received = [], applied = [];
const server = http.createServer((req, res) => {
  received.push([req.method, req.url]);
  res.statusCode = req.url === '/ok' ? 200 : 500;
  res.end();
});
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
let syncs = 0;
const cycle = createToneCycle({
  base: 'http://127.0.0.1:' + server.address().port,
  ctx: { toneGcPlan_: () => [{ aid: 'a', k: 'one', path: '/ok' }, { aid: 'b', k: 'two', path: '/fail' }],
    toneGcApply_: (aid, k) => applied.push([aid, k]) },
  store: { sync: () => syncs++ }
});
try {
  await cycle.run();
  assert.deepEqual(received, [['POST', '/ok'], ['POST', '/fail']]);
  assert.deepEqual(applied, [['a', 'one']]);
  assert.equal(syncs, 2);
  cycle.stop();
  await cycle.run();
  assert.equal(received.length, 2);
  console.log('tone cleanup cycle: passed');
} finally { await new Promise(resolve => server.close(resolve)); }
