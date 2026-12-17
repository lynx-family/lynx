'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { configRevision, evaluationURL, validateAccessRecord, ActionError, runAction } = require('../src/action.cjs');
const sha = 'a'.repeat(40);

function harness(t, { inputs = {}, env = {}, response, fetcher, oidcError } = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'atime-action-'));
  const workspace = path.join(root, 'workspace');
  const runner = path.join(root, 'runner');
  fs.mkdirSync(workspace);
  fs.mkdirSync(runner);
  fs.writeFileSync(path.join(workspace, 'config.yml'), 'jobs:\n  build: {}\n');
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const outputs = {};
  const logs = [];
  let calls = 0;
  let oidcCalls = 0;
  const options = {
    phase: 'check', server: 'http://127.0.0.1:12345', project: 'atime-sandbox',
    audience: 'atime-job-filter:pilot', 'job-key': 'build:linux', 'config-files': 'config.yml',
    'target-branch': 'main', enforce: 'true', 'timeout-ms': '5000', ...inputs,
  };
  const core = {
    getInput: key => options[key] ?? '', setOutput: (key, value) => { outputs[key] = value; },
    getIDToken: async audience => {
      oidcCalls++;
      assert.equal(outputs['should-run'], 'true');
      assert.equal(audience, options.audience);
      if (oidcError) throw new Error('secret-token-sensitive-exception');
      return 'secret.jwt.value';
    },
    setSecret: value => assert.equal(value, 'secret.jwt.value'),
    info: value => logs.push(value), warning: value => logs.push(value),
  };
  return {
    workspace, outputs, logs, calls: () => calls, oidcCalls: () => oidcCalls,
    run: () => runAction({
      core, readHead: () => sha,
      env: {
        GITHUB_WORKSPACE: workspace, RUNNER_TEMP: runner, GITHUB_JOB: 'build',
        GITHUB_REPOSITORY: 'example/atime-job-filter-action',
        GITHUB_RUN_ID: '123', GITHUB_RUN_ATTEMPT: '2', GITHUB_SHA: sha,
        GITHUB_REF: 'refs/heads/main', GITHUB_EVENT_NAME: 'workflow_dispatch', ...env,
      },
      api: {
        createEvaluation: async request => {
          calls++;
          assert.equal(request.token, 'secret.jwt.value');
          assert.equal(request.server, 'http://127.0.0.1:12345');
          assert.equal(request.project, 'atime-sandbox');
          assert.match(request.idempotencyKey, /^sha256:[a-f0-9]{64}$/);
          assert.equal(request.payload.collector.name, 'atime');
          assert.equal(request.payload.collector.schema_version, 2);
          if (fetcher) return fetcher(request);
          return {
            evaluation: { ...request.payload, id: 'mock_1', decision: 'RUN', would_be_decision: 'RUN',
              enforced: false, fail_open: false, policy_mode: 'ENFORCE', reason_code: 'MOCK_RUN', ...response },
            replayed: false,
          };
        },
        createAccessRecord: async () => { throw new Error('unexpected upload'); },
      },
    }),
  };
}
test('RUN executes; enforced SKIP skips only with caller opt-in; shadow executes', async t => {
  for (const item of [
    { response: {}, expected: 'true',
      log: 'Atime check: mode: enforce, local-enforce: true, suggests: RUN (MOCK_RUN); running normally.' },
    { response: { decision: 'SKIP', would_be_decision: 'SKIP', enforced: true }, expected: 'false',
      log: 'Atime check: mode: enforce, local-enforce: true, suggests: SKIP (MOCK_RUN); skipping remaining steps.' },
    { response: { decision: 'SKIP', would_be_decision: 'SKIP', enforced: true }, enforce: 'false', expected: 'true',
      log: 'Atime check: mode: enforce, local-enforce: false, suggests: SKIP (MOCK_RUN); running normally.' },
    { response: { would_be_decision: 'SKIP', policy_mode: 'SHADOW' }, expected: 'true',
      log: 'Atime check: mode: shadow, local-enforce: true, suggests: SKIP (MOCK_RUN); running normally.' },
  ]) {
    const h = harness(t, { response: item.response, inputs: { enforce: item.enforce ?? 'true' } });
    await h.run();
    assert.equal(h.outputs['should-run'], item.expected);
    assert.equal(h.outputs['fail-open'], 'false');
    assert.equal(h.outputs['context-path'] === '', item.expected === 'false');
    assert.deepEqual(h.logs, [item.log]);
  }
});
test('fail-open check logs reason and normal execution', async t => {
  const h = harness(t, { response: { fail_open: true, would_be_decision: 'SKIP', reason_code: 'SERVICE_FAIL' } });
  await h.run();
  assert.equal(h.outputs['should-run'], 'true');
  assert.equal(h.outputs['fail-open'], 'true');
  assert.deepEqual(h.logs, ['Atime check: fail-open (SERVICE_FAIL); running normally.']);
});
test('inconsistent or mismatched response fails open, executes and keeps history collection possible', async t => {
  for (const response of [
    { decision: 'SKIP', would_be_decision: 'SKIP', enforced: true, fail_open: true },
    { decision: 'SKIP', would_be_decision: 'SKIP', enforced: false },
    { revision: 'b'.repeat(40) }, { repository: 'attacker/repo' },
    { config_revision: 'sha256:bad' }, { run_id: 'other' },
    { decision: 'skip' }, { reason_code: 'secret\nvalue' },
    { decision: 'RUN', enforced: true },
    { id: ['mock_1'] }, { reason_code: ['VALID'] },
  ]) {
    const h = harness(t, { response });
    await h.run();
    assert.equal(h.outputs['should-run'], 'true');
    assert.equal(h.outputs['fail-open'], 'true');
    assert.notEqual(h.outputs['context-path'], '');
    assert.ok(!h.logs.join('').includes('secret\nvalue'));
  }
});
test('HTTP errors and OIDC failure execute without leaking text', async t => {
  const cases = [
    { fetcher: async () => { throw new ActionError('HTTP_500'); }, reason: 'HTTP_500' },
    { fetcher: async () => ({ bad: true }), reason: 'INVALID_RESPONSE' },
    { fetcher: async () => { throw new ActionError('INVALID_RESPONSE'); }, reason: 'INVALID_RESPONSE' },
    { fetcher: async () => { throw new ActionError('REQUEST_TIMEOUT'); }, inputs: { 'timeout-ms': '100' }, reason: 'REQUEST_TIMEOUT' },
    { oidcError: true, reason: 'OIDC_UNAVAILABLE' },
  ];
  for (const item of cases) {
    const h = harness(t, item);
    await h.run();
    assert.equal(h.outputs['should-run'], 'true');
    assert.equal(h.outputs['reason-code'], item.reason);
    assert.equal(h.outputs['context-path'] === '', item.oidcError === true);
    assert.deepEqual(h.logs, [`Atime check: fail-open (${item.reason}); running normally.`]);
    assert.ok(!/secret|sensitive/.test(h.logs.join('')));
  }
});
test('mismatched checkout, missing PR event data and unsafe inputs never fetch', async t => {
  for (const item of [
    { env: { GITHUB_SHA: 'b'.repeat(40) } },
    { env: { GITHUB_EVENT_NAME: 'pull_request', GITHUB_REF: 'refs/pull/1/merge' } },
    { inputs: { enforce: 'yes' } }, { inputs: { 'timeout-ms': 'NaN' } },
    { inputs: { 'config-files': '../outside' } },
  ]) {
    const h = harness(t, item);
    await h.run();
    assert.equal(h.outputs['should-run'], 'true');
    assert.equal(h.calls(), 0);
    assert.equal(h.oidcCalls(), 0);
  }
});
test('config hash matches length-prefix format, ignores input order, rejects escapes and duplicates', t => {
  const h = harness(t);
  fs.writeFileSync(path.join(h.workspace, 'b'), 'B');
  fs.writeFileSync(path.join(h.workspace, 'a'), 'A');
  const digest = configRevision(h.workspace, ['b', 'a']);
  assert.equal(digest, configRevision(h.workspace, ['a', 'b']));
  assert.equal(configRevision(h.workspace, ['a']), 'sha256:df23fc0441aede8c56735137bd80cd5cd13327c934970a5a2c1ff3f578a00d6e');
  assert.throws(() => configRevision(h.workspace, ['a', './a']));
  assert.throws(() => configRevision(h.workspace, ['../outside']));
  fs.symlinkSync('/etc/hosts', path.join(h.workspace, 'escape'));
  assert.throws(() => configRevision(h.workspace, ['escape']));
  fs.writeFileSync(path.join(h.workspace, 'a'), 'changed');
  assert.notEqual(digest, configRevision(h.workspace, ['a', 'b']));
});
test('server forbids insecure remote endpoints, credentials and query strings', () => {
  for (const server of ['http://localhost', 'http://example.org', 'https://user:pass@example.org', 'https://example.org?token=x']) {
    assert.throws(() => evaluationURL(server, 'project'));
  }
  assert.equal(evaluationURL('https://example.org/base/', 'project').pathname, '/base/api/v1/projects/project/evaluations');
});
test('access record replay accepts expired or deleting records for complete or incomplete payloads', () => {
  for (const complete of [true, false]) {
    const payload = { complete, ...(complete ? { files: ['a.txt'] } : {}) };
    const expected = complete ? 'READY' : 'INCOMPLETE';
    const record = status => ({ id: 'record_1', status, file_count: complete ? 1 : 0 });
    assert.equal(validateAccessRecord({ record: record(expected), replayed: false }, payload).status, expected);
    for (const status of ['EXPIRED', 'DELETING']) {
      assert.equal(validateAccessRecord({ record: record(status), replayed: true }, payload).status, status);
      assert.throws(() => validateAccessRecord({ record: record(status), replayed: false }, payload));
    }
  }
});
