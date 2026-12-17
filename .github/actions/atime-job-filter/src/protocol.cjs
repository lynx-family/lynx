'use strict';

const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { ActionError } = require('./errors.cjs');

const COLLECTOR = Object.freeze({ name: 'atime', version: '1.0.0', schema_version: 2 });

function normalizeOS(value = process.platform) {
  return value === 'win32' ? 'windows' : value;
}

function normalizeArch(value = process.arch) {
  if (value === 'x64') return 'amd64';
  if (value === 'ia32') return '386';
  return value;
}

function requireValue(value, pattern = /^[A-Za-z0-9_.:/@-]{1,256}$/) {
  if (typeof value !== 'string' || !pattern.test(value)) throw new ActionError('INVALID_CONTEXT');
  return value;
}

function serverBase(server) {
  if (typeof server !== 'string') throw new ActionError('INVALID_SERVER');
  let url;
  try { url = new URL(server); } catch { throw new ActionError('INVALID_SERVER'); }
  if (url.username || url.password || url.search || url.hash ||
      (url.protocol !== 'https:' && !(url.protocol === 'http:' && url.hostname === '127.0.0.1'))) {
    throw new ActionError('INVALID_SERVER');
  }
  const pathname = url.pathname.replace(/\/+$/, '');
  return `${url.protocol}//${url.host}${pathname}`;
}

function projectURL(server, project, resource) {
  requireValue(project, /^[A-Za-z0-9_-]{1,128}$/);
  if (!['evaluations', 'access-records'].includes(resource)) throw new ActionError('INVALID_SERVER');
  return new URL(`${serverBase(server)}/api/v1/projects/${project}/${resource}`);
}

function evaluationURL(server, project) {
  return projectURL(server, project, 'evaluations');
}

function actionSourceInputs() {
  const root = __dirname;
  const names = fs.readdirSync(root)
    .filter(name => /\.(?:cjs|mjs)$/.test(name))
    .sort();
  if (!names.length) throw new ActionError('INVALID_CONFIG');
  return names.map(name => {
    const abs = path.join(root, name);
    const stat = fs.lstatSync(abs);
    if (!stat.isFile() || stat.size > 16 * 1024 * 1024) throw new ActionError('INVALID_CONFIG');
    return { rel: `@action/src/${name}`, abs };
  });
}

function configRevision(workspace, files, includeActionSource = false) {
  try {
    const root = fs.realpathSync(workspace);
    const seen = new Set();
    const workspaceInputs = files.map(name => {
      const abs = path.resolve(root, name);
      const relative = path.relative(root, abs);
      const rel = relative.split(path.sep).join('/');
      if (!rel || rel === '..' || rel.startsWith('../') || path.isAbsolute(relative) || seen.has(rel)) {
        throw new ActionError('INVALID_CONFIG');
      }
      const real = fs.realpathSync(abs);
      const realRel = path.relative(root, real);
      if (path.isAbsolute(realRel) || realRel === '..' || realRel.startsWith(`..${path.sep}`)) {
        throw new ActionError('INVALID_CONFIG');
      }
      seen.add(rel);
      return { rel, abs };
    });
    if (!workspaceInputs.length) throw new ActionError('INVALID_CONFIG');
    const inputs = (includeActionSource ? [...workspaceInputs, ...actionSourceInputs()] : workspaceInputs)
      .sort((a, b) => Buffer.compare(Buffer.from(a.rel), Buffer.from(b.rel)));
    const hash = crypto.createHash('sha256');
    for (const { rel, abs } of inputs) {
      const fd = fs.openSync(abs, 'r');
      try {
        const before = fs.fstatSync(fd);
        if (!before.isFile() || before.size > 16 * 1024 * 1024) throw new ActionError('INVALID_CONFIG');
        const bytes = fs.readFileSync(fd);
        const after = fs.fstatSync(fd);
        if (bytes.length !== before.size || before.size !== after.size || before.mtimeMs !== after.mtimeMs) {
          throw new ActionError('INVALID_CONFIG');
        }
        for (const value of [Buffer.from(rel), bytes]) {
          const size = Buffer.alloc(8);
          size.writeBigUInt64BE(BigInt(value.length));
          hash.update(size).update(value);
        }
      } finally { fs.closeSync(fd); }
    }
    return `sha256:${hash.digest('hex')}`;
  } catch (error) {
    if (error instanceof ActionError) throw error;
    throw new ActionError('INVALID_CONFIG');
  }
}

function payloadFor(env, jobKey, revision, digest, targetBranch, checkout = 'sha') {
  requireValue(env.GITHUB_REPOSITORY, /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/);
  requireValue(env.GITHUB_RUN_ID, /^[1-9]\d*$/);
  requireValue(env.GITHUB_RUN_ATTEMPT, /^\d+$/);
  requireValue(revision, /^[a-f0-9]{40}$/);
  if (!['sha', 'head', 'merge'].includes(checkout)) throw new ActionError('INVALID_CHECKOUT');
  let expected = env.GITHUB_SHA;
  if (env.GITHUB_EVENT_NAME === 'pull_request') {
    requireValue(env.GITHUB_REF, /^refs\/pull\/[1-9]\d*\/merge$/);
    let event;
    try {
      const stat = fs.statSync(env.GITHUB_EVENT_PATH);
      if (!stat.isFile() || stat.size > 4 * 1024 * 1024) throw new Error('event');
      event = JSON.parse(fs.readFileSync(env.GITHUB_EVENT_PATH, 'utf8'));
    } catch { throw new ActionError('INVALID_CONTEXT'); }
    const pr = event?.pull_request;
    if (env.GITHUB_REF !== `refs/pull/${event?.number}/merge` ||
        pr?.base?.repo?.full_name !== env.GITHUB_REPOSITORY ||
        !/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(pr?.head?.repo?.full_name || '')) {
      throw new ActionError('INVALID_CONTEXT');
    }
    if (targetBranch && targetBranch !== pr.base.ref) throw new ActionError('INVALID_CONTEXT');
    targetBranch = pr.base.ref;
    if (checkout === 'head') expected = pr.head.sha;
  } else {
    if (!['push', 'workflow_dispatch'].includes(env.GITHUB_EVENT_NAME)) throw new ActionError('UNSUPPORTED_EVENT');
    requireValue(env.GITHUB_REF, /^refs\/heads\/[A-Za-z0-9_.\/@-]+$/);
    if (checkout !== 'sha') throw new ActionError('INVALID_CHECKOUT');
    targetBranch ||= env.GITHUB_REF.slice('refs/heads/'.length);
  }
  requireValue(expected, /^[a-f0-9]{40}$/);
  if (revision !== expected) throw new ActionError('CHECKOUT_MISMATCH');
  return {
    repository: env.GITHUB_REPOSITORY,
    job_key: requireValue(jobKey),
    run_id: env.GITHUB_RUN_ID,
    revision,
    branch: env.GITHUB_REF,
    target_branch: requireValue(targetBranch),
    config_revision: digest,
    platform: { os: normalizeOS(), arch: normalizeArch() },
    collector: { ...COLLECTOR },
  };
}

function idempotencyKey(project, identity, attempt, command, scope = '') {
  return `sha256:${crypto.createHash('sha256').update(JSON.stringify([
    project, identity.repository, identity.job_key, identity.run_id, attempt,
    identity.revision, identity.branch, identity.target_branch, identity.config_revision, command, scope,
  ])).digest('hex')}`;
}

function validateEvaluation(body, payload) {
  const e = body?.evaluation;
  if (!e || typeof e !== 'object' || typeof body.replayed !== 'boolean' ||
      typeof e.id !== 'string' || !/^[A-Za-z0-9_-]{1,128}$/.test(e.id) ||
      !['RUN', 'SKIP'].includes(e.decision) || !['RUN', 'SKIP'].includes(e.would_be_decision) ||
      typeof e.enforced !== 'boolean' || typeof e.fail_open !== 'boolean' ||
      !['SHADOW', 'ENFORCE'].includes(e.policy_mode) ||
      typeof e.reason_code !== 'string' || !/^[A-Z0-9_]{1,64}$/.test(e.reason_code)) {
    throw new ActionError('INVALID_RESPONSE');
  }
  for (const key of ['repository', 'job_key', 'run_id', 'revision', 'branch', 'target_branch', 'config_revision']) {
    if (e[key] !== payload[key]) throw new ActionError('RESPONSE_CONTEXT_MISMATCH');
  }
  if (e.decision === 'SKIP' &&
      (e.would_be_decision !== 'SKIP' || !e.enforced || e.fail_open || e.policy_mode !== 'ENFORCE')) {
    throw new ActionError('INCONSISTENT_SKIP');
  }
  if ((e.fail_open && e.decision !== 'RUN') ||
      (e.decision === 'RUN' && e.enforced) ||
      (e.policy_mode === 'SHADOW' && (e.decision !== 'RUN' || e.enforced))) {
    throw new ActionError('INVALID_RESPONSE');
  }
  return e;
}

function validateAccessRecord(body, payload) {
  const record = body?.record;
  if (!body || typeof body !== 'object' || typeof body.replayed !== 'boolean' ||
      !record || typeof record !== 'object' ||
      typeof record.id !== 'string' || !/^[A-Za-z0-9_-]{1,128}$/.test(record.id) ||
      !['READY', 'INCOMPLETE', 'EXPIRED', 'DELETING'].includes(record.status) ||
      !Number.isSafeInteger(record.file_count) || record.file_count < 0) {
    throw new ActionError('INVALID_RESPONSE');
  }
  const expected = payload.complete ? 'READY' : 'INCOMPLETE';
  if (record.status !== expected &&
      !(body.replayed && (record.status === 'EXPIRED' || record.status === 'DELETING'))) {
    throw new ActionError('INVALID_RESPONSE');
  }
  return record;
}

module.exports = {
  COLLECTOR,
  normalizeOS,
  normalizeArch,
  requireValue,
  serverBase,
  projectURL,
  evaluationURL,
  configRevision,
  payloadFor,
  idempotencyKey,
  validateEvaluation,
  validateAccessRecord,
};
