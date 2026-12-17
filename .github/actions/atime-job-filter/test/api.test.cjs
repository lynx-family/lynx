'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const zlib = require('node:zlib');
const api = require('../src/api.cjs');
const { ActionError } = require('../src/action.cjs');

async function serverFor(t, handler) {
  const requests = [];
  const server = http.createServer(async (req, res) => {
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const raw = Buffer.concat(chunks);
    let payload;
    try {
      const bytes = req.headers['content-encoding'] === 'zstd' ? zlib.zstdDecompressSync(raw) : raw;
      payload = JSON.parse(bytes.toString('utf8'));
    } catch { payload = null; }
    requests.push({ headers: req.headers, raw, payload });
    handler(req, res, payload);
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  t.after(() => { server.closeAllConnections(); server.close(); });
  return { url: `http://127.0.0.1:${server.address().port}`, requests };
}

function settlesWithin(promise, milliseconds = 1500) {
  let timer;
  return Promise.race([
    promise,
    new Promise((_, reject) => { timer = setTimeout(() => reject(new Error('operation did not settle')), milliseconds); }),
  ]).finally(() => clearTimeout(timer));
}

test('API sends auth, idempotency and zstd headers and validates JSON responses', async t => {
  const { url, requests } = await serverFor(t, (req, res, payload) => {
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8' });
    if (String(req.url).endsWith('/access-records')) {
      res.end(JSON.stringify({ record: { id: 'record_1', status: payload.complete ? 'READY' : 'INCOMPLETE', file_count: payload.files?.length || 0 }, replayed: false }));
    } else {
      res.end(JSON.stringify({ evaluation: { id: 'eval_1' }, replayed: false }));
    }
  });
  const evaluation = await api.createEvaluation({
    server: url, project: 'project', token: 'token-value', payload: { repository: 'acme/repo' },
    idempotencyKey: `sha256:${'a'.repeat(64)}`, timeoutMs: 1000,
  });
  assert.equal(evaluation.evaluation.id, 'eval_1');
  assert.equal(requests[0].headers.authorization, 'Bearer token-value');
  assert.equal(requests[0].headers['content-type'], 'application/json');
  assert.equal(requests[0].headers.accept, 'application/json');
  assert.equal(requests[0].headers['idempotency-key'], `sha256:${'a'.repeat(64)}`);
  const record = await api.createAccessRecord({
    server: url, project: 'project', token: 'token-value',
    payload: { complete: true, files: ['read.txt'], collector: { name: 'atime', version: '1.0.0', schema_version: 2 } },
    idempotencyKey: `sha256:${'b'.repeat(64)}`, timeoutMs: 1000,
  });
  assert.equal(record.record.status, 'READY');
  assert.equal(requests[1].headers['content-encoding'], 'zstd');
  assert.deepEqual(requests[1].payload.files, ['read.txt']);
});

test('API rejects an unreadable CA file before connecting', async () => {
  const error = await settlesWithin(api.createEvaluation({
    server: 'https://example.com', project: 'project', token: 'secret-token',
    payload: { repository: 'acme/repo' }, idempotencyKey: `sha256:${'a'.repeat(64)}`,
    timeoutMs: 1000, caFile: '/nonexistent/ca.pem',
  }).then(() => null, caught => caught));
  assert.ok(error instanceof ActionError);
  assert.equal(error.code, 'INVALID_INPUT');
});

test('API maps HTTP, redirect, malformed, oversized, timeout and upgrade failures to bounded codes', async t => {
  const scenarios = [
    {
      name: '409', handler: (_req, res) => { res.writeHead(409, { 'Content-Type': 'application/json' }); res.end('{"error":"conflict"}'); },
      code: 'REQUEST_CONFLICT',
    },
    {
      name: '500', handler: (_req, res) => { res.writeHead(500, { 'Content-Type': 'text/plain' }); res.end('sensitive-backend-text'); },
      code: 'HTTP_500',
    },
    {
      name: 'redirect', handler: (_req, res) => { res.writeHead(302, { Location: '/other' }); res.end(); },
      code: 'HTTP_302',
    },
    {
      name: 'content-type', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'text/plain' }); res.end('{}'); },
      code: 'INVALID_RESPONSE',
    },
    {
      name: 'content-type-suffix', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'application/jsonp' }); res.end('{}'); },
      code: 'INVALID_RESPONSE',
    },
    {
      name: 'content-type-prefix', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'text/application/json' }); res.end('{}'); },
      code: 'INVALID_RESPONSE',
    },
    {
      name: 'bad-json', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'application/json' }); res.end('{bad'); },
      code: 'INVALID_RESPONSE',
    },
    {
      name: 'oversized', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'application/json' }); res.end(JSON.stringify({ data: 'x'.repeat(70 * 1024) })); },
      code: 'INVALID_RESPONSE',
    },
    {
      name: 'timeout', handler: () => {}, code: 'REQUEST_TIMEOUT', timeoutMs: 100,
    },
    {
      name: 'unfinished', handler: (_req, res) => { res.writeHead(200, { 'Content-Type': 'application/json' }); res.write('{"partial":'); }, code: 'REQUEST_TIMEOUT', timeoutMs: 100,
    },
    {
      name: 'upgrade', handler: (_req, res) => { res.writeHead(101, { Connection: 'Upgrade', Upgrade: 'fixture' }); res.end(); },
      code: 'INVALID_RESPONSE',
    },
  ];
  for (const scenario of scenarios) {
    await t.test(scenario.name, async t => {
      const { url } = await serverFor(t, scenario.handler);
      const error = await settlesWithin(api.createEvaluation({
        server: url, project: 'project', token: 'secret-token', payload: { repository: 'acme/repo' },
        idempotencyKey: `sha256:${'a'.repeat(64)}`, timeoutMs: scenario.timeoutMs || 1000,
      }).then(() => null, caught => caught));
      assert.ok(error instanceof ActionError, scenario.name);
      assert.equal(error.code, scenario.code);
      assert.ok(!String(error.message).includes('sensitive'));
      assert.ok(!String(error.message).includes('secret-token'));
    });
  }
});
