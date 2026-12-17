'use strict';

const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const core = require('../src/core.cjs');

function captureStdout(t) {
  const chunks = [];
  const original = process.stdout.write;
  process.stdout.write = (chunk, ...args) => {
    chunks.push(String(chunk));
    return true;
  };
  t.after(() => { process.stdout.write = original; });
  return chunks;
}

function restoreEnv(t, names) {
  const previous = Object.fromEntries(names.map(name => [name, process.env[name]]));
  t.after(() => {
    for (const [name, value] of Object.entries(previous)) {
      if (value === undefined) delete process.env[name];
      else process.env[name] = value;
    }
  });
}

test('getInput trims values, preserves raw values, and enforces required inputs', t => {
  restoreEnv(t, ['INPUT_TEST_VALUE']);
  process.env.INPUT_TEST_VALUE = '  value  ';
  assert.equal(core.getInput('test value'), 'value');
  assert.equal(core.getInput('test value', { trimWhitespace: false }), '  value  ');
  delete process.env.INPUT_TEST_VALUE;
  assert.equal(core.getInput('test value'), '');
  assert.throws(() => core.getInput('test value', { required: true }));
});

test('setOutput writes file-command records with multiline values', t => {
  restoreEnv(t, ['GITHUB_OUTPUT']);
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'atime-core-'));
  const outputFile = path.join(directory, 'output');
  fs.writeFileSync(outputFile, '');
  process.env.GITHUB_OUTPUT = outputFile;
  t.after(() => fs.rmSync(directory, { recursive: true, force: true }));
  core.setOutput('should-run', 'false');
  core.setOutput('multiline', 'line1\nline2');
  const content = fs.readFileSync(outputFile, 'utf8');
  const lines = content.split(/\r?\n/);
  const outputs = {};
  for (let index = 0; index < lines.length;) {
    const match = /^(.*?)<<(.+)$/.exec(lines[index++]);
    if (!match) continue;
    const [, name, delimiter] = match;
    const values = [];
    while (index < lines.length && lines[index] !== delimiter) values.push(lines[index++]);
    index++;
    outputs[name] = values.join('\n');
  }
  assert.equal(outputs['should-run'], 'false');
  assert.equal(outputs.multiline, 'line1\nline2');
});

test('logging commands escape command data', t => {
  const chunks = captureStdout(t);
  core.setSecret('token\nvalue%');
  core.info('hello');
  core.warning('warn');
  assert.deepEqual(chunks, [
    '::add-mask::token%0Avalue%25' + os.EOL,
    'hello' + os.EOL,
    '::warning::warn' + os.EOL,
  ]);
});

test('getIDToken requests the audience with bearer auth and rejects invalid responses', async t => {
  restoreEnv(t, ['ACTIONS_ID_TOKEN_REQUEST_URL', 'ACTIONS_ID_TOKEN_REQUEST_TOKEN']);
  const stdout = captureStdout(t);
  let request;
  let mode = 'ok';
  const server = http.createServer((req, res) => {
    request = { url: req.url, authorization: req.headers.authorization };
    res.setHeader('Content-Type', 'application/json');
    if (mode === 'invalid') {
      res.end(JSON.stringify({}));
      return;
    }
    res.end(JSON.stringify({ value: 'oidc-token' }));
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  t.after(() => { server.closeAllConnections(); server.close(); });
  process.env.ACTIONS_ID_TOKEN_REQUEST_URL = `http://127.0.0.1:${server.address().port}/token?existing=value`;
  process.env.ACTIONS_ID_TOKEN_REQUEST_TOKEN = 'request-token';
  const token = await core.getIDToken('atime-audience');
  assert.equal(token, 'oidc-token');
  assert.equal(request.authorization, 'Bearer request-token');
  const params = new URL(request.url, 'http://127.0.0.1').searchParams;
  assert.equal(params.get('existing'), 'value');
  assert.equal(params.get('audience'), 'atime-audience');
  assert.deepEqual(stdout.filter(line => line.startsWith('::add-mask::')),
    ['::add-mask::oidc-token' + os.EOL]);
  mode = 'invalid';
  await assert.rejects(core.getIDToken('atime-audience'));
  process.env.ACTIONS_ID_TOKEN_REQUEST_URL = 'http://example.com/token';
  await assert.rejects(core.getIDToken('atime-audience'));
  delete process.env.ACTIONS_ID_TOKEN_REQUEST_TOKEN;
  await assert.rejects(core.getIDToken('atime-audience'));
});
