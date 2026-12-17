'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { payloadFor, idempotencyKey, normalizeOS, normalizeArch } = require('../src/action.cjs');

test('PR head and merge bind checkout to the event; run ID and ref retain GitHub semantics', t => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'atime-context-test-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const eventPath = path.join(root, 'event.json');
  const repo = { full_name: 'acme/repo' };
  const event = { number: 5, pull_request: {
    head: { sha: 'b'.repeat(40), repo }, base: { ref: 'develop', repo },
  } };
  fs.writeFileSync(eventPath, JSON.stringify(event));
  const env = { GITHUB_REPOSITORY: 'acme/repo', GITHUB_RUN_ID: '123', GITHUB_RUN_ATTEMPT: '2',
    GITHUB_EVENT_NAME: 'pull_request', GITHUB_REF: 'refs/pull/5/merge',
    GITHUB_SHA: 'c'.repeat(40), GITHUB_EVENT_PATH: eventPath };
  const make = (sha, checkout, target = '') => payloadFor(env, 'test:linux', sha, 'approved', target, checkout);
  const head = make(event.pull_request.head.sha, 'head');
  assert.equal(head.run_id, '123');
  assert.equal(head.branch, env.GITHUB_REF);
  assert.equal(head.target_branch, 'develop');
  assert.equal(make(event.pull_request.head.sha, 'head', 'develop').target_branch, 'develop');
  assert.throws(() => make(event.pull_request.head.sha, 'head', 'other'));
  assert.equal(make(env.GITHUB_SHA, 'merge').revision, env.GITHUB_SHA);
  assert.throws(() => make(env.GITHUB_SHA, 'head'));
  assert.throws(() => make(event.pull_request.head.sha, 'merge'));
  assert.throws(() => make('a'.repeat(40), 'sha'));
  event.pull_request.head.repo = { full_name: 'fork/repo' };
  fs.writeFileSync(eventPath, JSON.stringify(event));
  assert.equal(make('b'.repeat(40), 'head').repository, 'acme/repo');
  assert.equal(make(env.GITHUB_SHA, 'merge').repository, 'acme/repo');
  event.pull_request.base.repo = { full_name: 'other/repo' };
  fs.writeFileSync(eventPath, JSON.stringify(event));
  assert.throws(() => make('b'.repeat(40), 'head'));
});

test('custom comparison target is independent of the source ref; keys isolate attempts and phases', () => {
  const env = { GITHUB_REPOSITORY: 'acme/repo', GITHUB_RUN_ID: '123', GITHUB_RUN_ATTEMPT: '1',
    GITHUB_EVENT_NAME: 'push', GITHUB_REF: 'refs/heads/custom-develop@123', GITHUB_SHA: 'a'.repeat(40) };
  const identity = payloadFor(env, 'test:linux', env.GITHUB_SHA, 'approved', 'develop');
  assert.equal(identity.branch, 'refs/heads/custom-develop@123');
  assert.equal(identity.target_branch, 'develop');
  assert.equal(identity.platform.os, normalizeOS());
  assert.equal(identity.platform.arch, normalizeArch());
  assert.deepEqual(identity.collector, { name: 'atime', version: '1.0.0', schema_version: 2 });
  const key = (attempt, command) => idempotencyKey('project', identity, attempt, command);
  assert.equal(key('1', 'check'), key('1', 'check'));
  assert.notEqual(key('1', 'check'), key('2', 'check'));
  assert.notEqual(key('1', 'check'), key('1', 'collect'));
  assert.throws(() => payloadFor({ ...env, GITHUB_EVENT_NAME: 'pull_request_target' },
    'test:linux', env.GITHUB_SHA, 'approved', 'develop'));
});
