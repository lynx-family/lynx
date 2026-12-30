'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const crypto = require('node:crypto');
const http = require('node:http');
const { zstdDecompressSync } = require('node:zlib');
const { runAction } = require('../src/action.cjs');
const realCollector = require('../src/collector.cjs');

const settle = (ms = 700) => new Promise(resolve => setTimeout(resolve, ms));

async function makeServer(t, state = {}) {
  const requests = [];
  let uploads = 0;
  const server = http.createServer(async (req, res) => {
    if (req.method === 'GET') {
      requests.push({ request: req });
      res.writeHead(state.readStatus || 200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify(state.record || {}));
      return;
    }
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    let bytes = Buffer.concat(chunks);
    if (req.headers['content-encoding'] === 'zstd') {
      bytes = zstdDecompressSync(bytes, { maxOutputLength: 32 * 1024 * 1024 });
    }
    let payload;
    try { payload = JSON.parse(bytes.toString('utf8')); }
    catch { res.writeHead(400, { 'Content-Type': 'application/json' }); res.end('{"error":"invalid"}'); return; }
    const upload = String(req.url).endsWith('/access-records');
    requests.push({ request: req, payload, upload });
    if (upload) {
      uploads++;
      if (state.uploadStatus && state.uploadStatus !== 200) {
        res.writeHead(state.uploadStatus, { 'Content-Type': 'application/json' });
        res.end('{"error":"upload"}');
        return;
      }
      const record = {
        id: `record_${uploads}`,
        status: payload.complete ? 'READY' : 'INCOMPLETE',
        file_count: payload.files?.length || 0,
        created_at: new Date().toISOString(),
      };
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ record, replayed: false }));
      return;
    }
    if (state.evaluationStatus && state.evaluationStatus !== 200) {
      res.writeHead(state.evaluationStatus, { 'Content-Type': 'application/json' });
      res.end('{"error":"evaluation"}');
      return;
    }
    const skip = state.decision === 'SKIP';
    const evaluation = {
      ...payload,
      id: `eval_${requests.length}`,
      decision_revision: payload.revision,
      decision: skip ? 'SKIP' : 'RUN',
      would_be_decision: skip ? 'SKIP' : 'RUN',
      enforced: skip,
      fail_open: false,
      policy_mode: 'ENFORCE',
      non_intersecting_record_id: state.recordId,
      reason_code: skip ? 'MOCK_NO_INTERSECTION' : 'MOCK_CHANGED_FILES',
    };
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ evaluation, replayed: false }));
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  t.after(() => { server.closeAllConnections(); server.close(); });
  return { server, requests, url: `http://127.0.0.1:${server.address().port}` };
}

async function fixture(t, { inputs = {}, env = {}, state = {}, collectorOverride } = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'atime-phases-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const workspace = path.join(root, 'workspace');
  const runner = path.join(root, 'runner');
  fs.mkdirSync(workspace);
  fs.mkdirSync(path.join(workspace, 'excluded'));
  fs.mkdirSync(runner);
  fs.writeFileSync(path.join(workspace, 'config.yml'), 'job: fixture\n');
  fs.writeFileSync(path.join(workspace, 'read.txt'), 'read dependency\n');
  fs.writeFileSync(path.join(workspace, 'unread.txt'), 'unused dependency\n');
  fs.writeFileSync(path.join(workspace, 'excluded', 'ignored.txt'), 'excluded dependency\n');
  await settle();
  const server = await makeServer(t, state);
  const baseEnv = {
    GITHUB_WORKSPACE: workspace, RUNNER_TEMP: runner, GITHUB_JOB: 'build',
    GITHUB_REPOSITORY: 'acme/repo', GITHUB_RUN_ID: '123', GITHUB_RUN_ATTEMPT: '1',
    GITHUB_SHA: 'a'.repeat(40), GITHUB_REF: 'refs/heads/main', GITHUB_EVENT_NAME: 'push',
    ...env,
  };
  const baseInputs = {
    server: server.url, project: 'project', audience: 'atime',
    'job-key': 'build:linux', 'config-files': 'config.yml', workspace,
    exclude: 'excluded/**', 'reset-atime': 'true', enforce: 'true', ...inputs,
  };
  let oidcCalls = 0;
  let failOidc = false;
  const logs = [];
  const secrets = [];
  const run = (options = {}, overrides = {}) => runAction({
    collector: collectorOverride || realCollector,
    env: { ...baseEnv, ...overrides },
    readHead: () => 'a'.repeat(40),
    core: {
      getInput: key => options[key] || '',
      setOutput() {},
      setSecret: value => secrets.push(value),
      getIDToken: async () => {
        oidcCalls++;
        if (failOidc) throw new Error('private-fixture-token-error');
        return 'private-fixture-token';
      },
      info: line => logs.push(line),
      warning: line => logs.push(line),
    },
  });
  return {
    root, workspace, runner, server, requests: server.requests, env: baseEnv,
    inputs: baseInputs, run, logs, secrets, oidcCalls: () => oidcCalls,
    failNextOidc: () => { failOidc = true; },
  };
}

test('enforced skip exposes verified historical run metadata for artifact reuse', async t => {
  const recordId = '12345678-1234-1234-1234-123456789012';
  const revision = 'b'.repeat(40);
  const state = {
    decision: 'SKIP',
    recordId,
    record: {
      id: recordId, status: 'READY', complete: true, repository: 'acme/repo',
      run_id: '88', job_key: 'build:linux', revision, config_revision: '',
      github: { repository_id: '10', run_id: '88', run_attempt: '2', revision, checkout_sha: revision },
    },
  };
  const f = await fixture(t, {
    state,
    env: { GITHUB_REPOSITORY_ID: '10' },
    inputs: { 'reuse-artifact': 'true', 'timeout-ms': '30000' },
  });
  const checked = await f.run(f.inputs);
  state.record.config_revision = checked['config-revision'];
  const lookup = t.mock.method(require('../src/api.cjs'), 'getAccessRecord');
  const skipped = await f.run(f.inputs);
  assert.equal(lookup.mock.calls[0].arguments[0].timeoutMs, 30000);
  assert.equal(skipped['should-run'], 'false');
  assert.equal(skipped['decision'], 'SKIP');
  assert.equal(skipped['enforced'], 'true');
  assert.equal(skipped['matched-run-id'], '88');
  assert.equal(skipped['matched-run-attempt'], '2');
  assert.equal(skipped['matched-checkout-sha'], revision);
  assert.equal(skipped['context-path'], '');
  assert.equal(f.requests.at(-1).request.url, '/api/v1/projects/project/access-records/' + recordId);

  state.readStatus = 404;
  const missingRecord = await f.run(f.inputs);
  assert.equal(missingRecord['should-run'], 'true');
  assert.equal(missingRecord['decision'], 'RUN');
  assert.equal(missingRecord['fail-open'], 'true');
  assert.equal(missingRecord['reason-code'], 'MATCHED_RUN_UNAVAILABLE');
  assert.equal(missingRecord['matched-run-id'], '');
  assert.ok(missingRecord['context-path']);

  state.readStatus = 200;
  const noReuse = await f.run({ ...f.inputs, 'reuse-artifact': 'false' });
  assert.equal(noReuse['should-run'], 'false');
  assert.equal(noReuse['matched-run-id'], '');
  assert.equal(noReuse['context-path'], '');
});

test('default check, local snapshot and collect inherit v3 context without implicit snapshot or OIDC', async t => {
  const f = await fixture(t);
  const checked = await f.run(f.inputs);
  assert.equal(checked['should-run'], 'true');
  assert.equal(checked.complete, 'false');
  assert.ok(checked['context-path']);
  const directory = path.dirname(checked['context-path']);
  assert.equal(fs.statSync(directory).mode & 0o777, 0o700);
  assert.equal(fs.statSync(checked['context-path']).mode & 0o777, 0o600);
  const checkedContext = JSON.parse(fs.readFileSync(checked['context-path'], 'utf8'));
  assert.equal(checkedContext.timeoutMs, '5000');
  assert.equal(fs.existsSync(path.join(directory, 'snapshot.json.zst')), false);
  assert.equal(f.requests.length, 1);
  assert.equal(f.requests[0].request.headers.authorization, 'Bearer private-fixture-token');
  assert.match(f.requests[0].request.headers['idempotency-key'], /^sha256:[a-f0-9]{64}$/);
  assert.deepEqual(f.requests[0].payload.collector, { name: 'atime', version: '1.0.0', schema_version: 2 });
  assert.equal(f.requests[0].payload.platform.arch, process.arch === 'x64' ? 'amd64' : process.arch);
  const earlyCollect = await f.run({ phase: 'collect', 'context-path': checked['context-path'] });
  assert.equal(earlyCollect['reason-code'], 'CONTEXT_MISMATCH');
  assert.equal(earlyCollect.uploaded, 'false');
  assert.equal(f.oidcCalls(), 1);
  const snapshotted = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  assert.equal(snapshotted.complete, 'true', snapshotted['reason-code']);
  assert.equal(snapshotted['reason-code'], 'SNAPSHOT_READY');
  assert.equal(f.oidcCalls(), 1);
  assert.notEqual(snapshotted['context-path'], checked['context-path']);
  const snapshotPath = path.join(path.dirname(snapshotted['context-path']), 'snapshot.json.zst');
  assert.equal(fs.statSync(snapshotPath).mode & 0o777, 0o600);
  const snapshot = JSON.parse(zstdDecompressSync(fs.readFileSync(snapshotPath), { maxOutputLength: 1024 * 1024 }));
  assert.deepEqual(snapshot.files.map(entry => entry.path), ['config.yml', 'read.txt', 'unread.txt']);
  assert.equal(snapshot.files_scanned, 3);
  assert.equal(snapshot.files_reset, 3);
  assert.equal(snapshot.reset_failures, 0);
  fs.readFileSync(path.join(f.workspace, 'read.txt'));
  fs.readFileSync(path.join(f.workspace, 'excluded', 'ignored.txt'));
  const collected = await f.run({ phase: 'collect', 'context-path': snapshotted['context-path'] });
  assert.equal(collected.uploaded, 'true', collected['reason-code']);
  assert.equal(collected.complete, 'true');
  assert.equal(collected['files-accessed'], '1');
  assert.equal(collected['fail-open'], 'false');
  assert.equal(collected['reason-code'], 'COLLECTED');
  assert.equal(collected['record-id'], 'record_1');
  assert.equal(f.oidcCalls(), 2);
  const uploadRequest = f.requests.find(entry => entry.upload);
  assert.ok(uploadRequest);
  assert.equal(uploadRequest.request.headers['content-encoding'], 'zstd');
  assert.equal(uploadRequest.payload.repository, 'acme/repo');
  assert.equal(uploadRequest.payload.collector.name, 'atime');
  assert.equal(uploadRequest.payload.collector.version, '1.0.0');
  assert.equal(uploadRequest.payload.collector.schema_version, 2);
  assert.deepEqual(uploadRequest.payload.files, ['read.txt']);
  assert.equal(uploadRequest.payload.config_revision, checked['config-revision']);
  assert.equal('diagnostics' in uploadRequest.payload, false);
  assert.ok(!JSON.stringify(f.logs).includes('private-fixture-token'));
  assert.ok(!fs.readFileSync(snapshotted['context-path'], 'utf8').includes('private-fixture-token'));
  assert.deepEqual(f.secrets, ['private-fixture-token', 'private-fixture-token']);
});

test('custom refs with @ preserve caller identity across all phases', async t => {
  const f = await fixture(t, {
    env: { GITHUB_REPOSITORY: 'example/repo', GITHUB_REF: 'refs/heads/custom-develop@123' },
  });
  const checked = await f.run({ ...f.inputs, 'target-branch': 'develop' });
  assert.equal(checked['fail-open'], 'false');
  assert.notEqual(checked['context-path'], '');
  const saved = JSON.parse(fs.readFileSync(checked['context-path'], 'utf8'));
  assert.equal(saved.identity.repository, 'example/repo');
  assert.equal(saved.identity.branch, 'refs/heads/custom-develop@123');
  assert.equal(saved.identity.target_branch, 'develop');
  const snapshotted = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  assert.equal(snapshotted.complete, 'true');
  fs.readFileSync(path.join(f.workspace, 'read.txt'));
  const collected = await f.run({ phase: 'collect', 'context-path': snapshotted['context-path'] });
  assert.equal(collected.uploaded, 'true');
  assert.deepEqual(collected['files-accessed'], '1');
  assert.equal(f.oidcCalls(), 2);
});

test('explicit config-files comparison is order-insensitive', async t => {
  const f = await fixture(t);
  const checked = await f.run({ ...f.inputs, 'config-files': 'config.yml\nread.txt' });
  assert.notEqual(checked['context-path'], '');
  const wrong = await f.run({
    phase: 'snapshot', 'context-path': checked['context-path'], 'config-files': 'config.yml',
  });
  assert.equal(wrong['reason-code'], 'CONTEXT_MISMATCH');
  const snapshotted = await f.run({
    phase: 'snapshot', 'context-path': checked['context-path'], 'config-files': 'read.txt\nconfig.yml',
  });
  assert.equal(snapshotted['reason-code'], 'SNAPSHOT_READY', snapshotted['reason-code']);
});

test('changed configuration or unsupported filesystem prevents snapshot but preserves check RUN', async t => {
  const changed = await fixture(t);
  const changedCheck = await changed.run(changed.inputs);
  const wrongFiles = await changed.run({
    phase: 'snapshot', 'context-path': changedCheck['context-path'], 'config-files': 'other.yml',
  });
  assert.equal(wrongFiles['reason-code'], 'CONTEXT_MISMATCH');
  assert.equal(wrongFiles['context-path'], '');
  fs.writeFileSync(path.join(changed.workspace, 'config.yml'), 'changed');
  const changedSnapshot = await changed.run({ phase: 'snapshot', 'context-path': changedCheck['context-path'] });
  assert.equal(changedSnapshot['context-path'], '');
  assert.equal(changedSnapshot.complete, 'false');
  assert.equal(changedSnapshot['reason-code'], 'CONFIG_MISMATCH');
  assert.equal(changedCheck['should-run'], 'true');
  assert.equal(changed.oidcCalls(), 1);
  assert.equal(fs.existsSync(changedCheck['context-path']), true);

  const unsupported = await fixture(t, {
    collectorOverride: {
      ...realCollector,
      detectPlatform: () => ({ os: 'linux', arch: 'amd64', filesystem: 'ext4', atime_mode: 'noatime' }),
    },
  });
  const unsupportedCheck = await unsupported.run(unsupported.inputs);
  const unsupportedSnapshot = await unsupported.run({
    phase: 'snapshot', 'context-path': unsupportedCheck['context-path'],
  });
  assert.equal(unsupportedSnapshot['context-path'], '');
  assert.equal(unsupportedSnapshot.complete, 'false');
  assert.equal(unsupportedSnapshot['reason-code'], 'ATIME_UNSUPPORTED');
  assert.equal(unsupported.oidcCalls(), 1);
  assert.equal(fs.existsSync(unsupportedCheck['context-path']), true);
});

test('collect rejects old stages, changed run/job/inputs and tampered state before OIDC or upload', async t => {
  const f = await fixture(t);
  const checked = await f.run(f.inputs);
  const snapshot = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  const filename = snapshot['context-path'];
  const original = fs.readFileSync(filename);
  for (const field of ['version', 'stage', 'createdAt', 'githubJob', 'runAttempt', 'snapshotHash']) {
    const context = JSON.parse(original);
    context[field] = field === 'version' ? 2 : field === 'createdAt' ? Date.now() + 60000 : 'changed';
    fs.writeFileSync(filename, JSON.stringify(context));
    const result = await f.run({ phase: 'collect', 'context-path': filename });
    assert.equal(result.uploaded, 'false', field);
    assert.equal(result['fail-open'], 'true', field);
  }
  fs.writeFileSync(filename, original);
  for (const input of ['project', 'audience', 'job-key', 'checkout', 'target-branch', 'config-files']) {
    const result = await f.run({ phase: 'collect', 'context-path': filename, [input]: 'changed' });
    assert.equal(result.uploaded, 'false', input);
    assert.equal(result['reason-code'], 'CONTEXT_MISMATCH', input);
  }
  assert.equal((await f.run({ phase: 'collect', 'context-path': filename }, { GITHUB_JOB: 'other' })).uploaded, 'false');
  assert.equal((await f.run({ phase: 'collect', 'context-path': filename }, { GITHUB_RUN_ATTEMPT: '2' })).uploaded, 'false');
  fs.chmodSync(filename, 0o644);
  assert.equal((await f.run({ phase: 'collect', 'context-path': filename })).uploaded, 'false');
  assert.equal(f.requests.filter(entry => entry.upload).length, 0);
  assert.equal(f.requests.length, 1);
  assert.equal(f.oidcCalls(), 1);
});

test('removed prepare phase and invalid inputs fail open without protocol fallback or OIDC', async t => {
  const f = await fixture(t);
  const cases = [
    { inputs: { ...f.inputs, phase: 'prepare' }, reason: 'UNSUPPORTED_PHASE' },
    { inputs: { ...f.inputs, enforce: 'yes' }, reason: 'INVALID_INPUT' },
    { inputs: { ...f.inputs, 'timeout-ms': 'NaN' }, reason: 'INVALID_INPUT' },
    { inputs: { ...f.inputs, 'config-files': '../outside' }, reason: 'INVALID_CONFIG' },
    { inputs: { ...f.inputs, server: 'http://example.org' }, reason: 'INVALID_SERVER' },
  ];
  for (const item of cases) {
    const result = await f.run(item.inputs);
    assert.equal(result['should-run'], 'true');
    assert.equal(result['context-path'], '');
    assert.equal(result['fail-open'], 'true');
    assert.equal(result['reason-code'], item.reason);
  }
  assert.equal(f.oidcCalls(), 0);
  assert.equal(f.requests.length, 0);
});

test('collect OIDC failure preserves completed collection outputs', async t => {
  const f = await fixture(t);
  const checked = await f.run(f.inputs);
  const snapshot = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  fs.readFileSync(path.join(f.workspace, 'read.txt'));
  f.failNextOidc();
  const collected = await f.run({ phase: 'collect', 'context-path': snapshot['context-path'] });
  assert.equal(collected['reason-code'], 'OIDC_UNAVAILABLE');
  assert.equal(collected.uploaded, 'false');
  assert.equal(collected['fail-open'], 'true');
  assert.equal(collected.complete, 'true');
  assert.ok(Number(collected['files-accessed']) >= 1);
  assert.ok(!JSON.stringify(f.logs).includes('private-fixture-token-error'));
});

test('business configuration changes after snapshot do not block collection', async t => {
  const f = await fixture(t);
  const checked = await f.run(f.inputs);
  const snapshot = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  assert.equal(snapshot.complete, 'true', snapshot['reason-code']);
  fs.writeFileSync(path.join(f.workspace, 'config.yml'), 'business generated contents\n');
  const collected = await f.run({ phase: 'collect', 'context-path': snapshot['context-path'] });
  assert.equal(collected.uploaded, 'true', collected['reason-code']);
  assert.equal(collected.complete, 'true');
});

test('evaluation HTTP failure still creates check context so history upload can proceed', async t => {
  const f = await fixture(t, { state: { evaluationStatus: 500 } });
  const checked = await f.run(f.inputs);
  assert.equal(checked['should-run'], 'true');
  assert.equal(checked['fail-open'], 'true');
  assert.equal(checked['reason-code'], 'HTTP_500');
  assert.notEqual(checked['context-path'], '');
  const snapshotted = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  assert.equal(snapshotted.complete, 'true');
  fs.readFileSync(path.join(f.workspace, 'read.txt'));
  const collected = await f.run({ phase: 'collect', 'context-path': snapshotted['context-path'] });
  assert.equal(collected.uploaded, 'true', collected['reason-code']);
  assert.equal(collected.complete, 'true');
  assert.equal(collected['files-accessed'], '1');
  assert.equal(f.requests.filter(entry => entry.upload).length, 1);
});

test('repeated snapshot fails without replacing check context; missing or corrupt state fails collect open', async t => {
  const f = await fixture(t);
  const checked = await f.run(f.inputs);
  const snapshot = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  const repeated = await f.run({ phase: 'snapshot', 'context-path': checked['context-path'] });
  assert.equal(repeated.complete, 'false');
  assert.equal(repeated['context-path'], '');
  assert.equal(repeated['reason-code'], 'SNAPSHOT_EXISTS');
  assert.equal(fs.existsSync(checked['context-path']), true);
  const contextPath = snapshot['context-path'];
  const statePath = path.join(path.dirname(contextPath), 'snapshot.json.zst');
  fs.unlinkSync(statePath);
  const missing = await f.run({ phase: 'collect', 'context-path': contextPath });
  assert.equal(missing.uploaded, 'false');
  assert.equal(missing['fail-open'], 'true');
  fs.writeFileSync(statePath, 'corrupt', { mode: 0o600 });
  const context = JSON.parse(fs.readFileSync(contextPath, 'utf8'));
  context.snapshotHash = crypto.createHash('sha256').update('corrupt').digest('hex');
  fs.writeFileSync(contextPath, JSON.stringify(context), { mode: 0o600 });
  const corrupt = await f.run({ phase: 'collect', 'context-path': contextPath });
  assert.equal(corrupt.uploaded, 'false');
  assert.equal(corrupt['fail-open'], 'true');
  assert.equal(corrupt['reason-code'], 'SNAPSHOT_INVALID');
  assert.equal(f.requests.filter(entry => entry.upload).length, 0);
});
