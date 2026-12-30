'use strict';

const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { execFileSync } = require('node:child_process');
const { ActionError } = require('./errors.cjs');
const {
  COLLECTOR,
  configRevision,
  evaluationURL,
  serverBase,
  payloadFor,
  idempotencyKey,
  validateEvaluation,
  validateAccessRecord,
} = require('./protocol.cjs');
const defaultCollector = require('./collector.cjs');
const defaultApi = require('./api.cjs');

const MAX_SNAPSHOT_BYTES = 512 * 1024 * 1024;

const digest = filename => crypto.createHash('sha256').update(fs.readFileSync(filename)).digest('hex');

const inside = (root, filename) => {
  const relative = path.relative(root, filename);
  return relative !== '' && relative !== '..' &&
    !relative.startsWith(`..${path.sep}`) && !path.isAbsolute(relative);
};

function privateFile(filename, root, limit) {
  const stat = fs.lstatSync(filename);
  if (!inside(root, filename) || stat.isSymbolicLink() || !stat.isFile() ||
      (stat.mode & 0o077) !== 0 || stat.size > limit || fs.realpathSync(filename) !== filename) {
    throw new ActionError('INVALID_STATE');
  }
}

function privateDirectory(directory, root) {
  const stat = fs.lstatSync(directory);
  if (!inside(root, directory) || stat.isSymbolicLink() || !stat.isDirectory() ||
      (stat.mode & 0o077) !== 0 || fs.realpathSync(directory) !== directory) {
    throw new ActionError('INVALID_STATE');
  }
}

function errorCode(error, fallback) {
  return error instanceof ActionError && /^[A-Z][A-Z0-9_]{1,63}$/.test(error.code || '')
    ? error.code : fallback;
}

function matchedHistoricalRun(record, recordId, identity, env) {
  const gh = record?.github;
  if (!record || record.id !== recordId || record.repository !== identity.repository ||
      record.job_key !== identity.job_key || record.config_revision !== identity.config_revision ||
      record.status !== 'READY' || record.complete !== true) return null;
  if (env.GITHUB_REPOSITORY_ID && gh?.repository_id !== env.GITHUB_REPOSITORY_ID) return null;
  if (typeof gh?.run_id !== 'string' || !/^[1-9]\d*$/.test(gh.run_id) || gh.run_id !== record.run_id) return null;
  if (typeof gh?.run_attempt !== 'string' || !/^[1-9]\d*$/.test(gh.run_attempt)) return null;
  if (typeof gh?.checkout_sha !== 'string' || !/^[a-f0-9]{40}$/.test(gh.checkout_sha) ||
      gh.checkout_sha !== record.revision || gh.revision !== record.revision) return null;
  return { runId: gh.run_id, runAttempt: gh.run_attempt, checkoutSha: gh.checkout_sha };
}

function boolInput(value, fallback) {
  const resolved = value || fallback;
  if (!['true', 'false'].includes(resolved)) throw new ActionError('INVALID_INPUT');
  return resolved;
}

async function getToken(core, audience) {
  let token;
  try {
    token = await core.getIDToken(audience);
    if (typeof token !== 'string' || !token || token.length > 4096) throw new ActionError('OIDC_UNAVAILABLE');
  } catch (error) {
    if (error instanceof ActionError) throw error;
    throw new ActionError('OIDC_UNAVAILABLE');
  }
  core.setSecret(token);
  return token;
}

async function runAction({
  core, env = process.env, readHead, api = defaultApi, collector = defaultCollector,
} = {}) {
  let phase = 'check';
  const outputs = {
    'should-run': 'true', decision: 'RUN', 'would-be-decision': 'RUN',
    enforced: 'false', 'fail-open': 'true', 'reason-code': 'CHECK_FAILED',
    'evaluation-id': '', 'config-revision': '', 'context-path': '',
    'matched-run-id': '', 'matched-run-attempt': '', 'matched-checkout-sha': '',
    uploaded: 'false', complete: 'false', 'files-accessed': '0', 'record-id': '',
  };
  const set = values => {
    Object.assign(outputs, values);
    for (const [key, value] of Object.entries(values)) core.setOutput(key, value);
  };
  let stage = 'INVALID_INPUT';
  let ownedDirectory;
  try {
    phase = core.getInput('phase') || 'check';
    outputs['reason-code'] = `${phase.toUpperCase()}_FAILED`;
    set(outputs);
    if (!['check', 'snapshot', 'collect'].includes(phase)) throw new ActionError('UNSUPPORTED_PHASE');
    const runnerTemp = fs.realpathSync(env.RUNNER_TEMP);
    if (!/^[A-Za-z0-9_-]{1,256}$/.test(env.GITHUB_JOB || '')) throw new ActionError('INVALID_CONTEXT');
    let context;
    let directory;
    let contextPath;
    if (phase !== 'check') {
      stage = 'INVALID_STATE';
      if (!core.getInput('context-path')) throw new ActionError('INVALID_STATE');
      contextPath = path.resolve(core.getInput('context-path'));
      privateFile(contextPath, runnerTemp, 64 * 1024);
      directory = path.dirname(contextPath);
      privateDirectory(directory, runnerTemp);
      context = JSON.parse(fs.readFileSync(contextPath, 'utf8'));
      const expectedStage = phase === 'snapshot' ? 'checked' : 'snapshotted';
      const expectedName = phase === 'snapshot' ? 'context-check.json' : 'context-snapshot.json';
      if (context.version !== 3 || context.stage !== expectedStage ||
          path.basename(contextPath) !== expectedName ||
          context.runAttempt !== env.GITHUB_RUN_ATTEMPT ||
          context.githubJob !== env.GITHUB_JOB ||
          context.decision?.['should-run'] !== 'true' ||
          !Number.isFinite(context.createdAt) || context.createdAt > Date.now() ||
          Date.now() - context.createdAt > 24 * 60 * 60 * 1000) {
        throw new ActionError('CONTEXT_MISMATCH');
      }
    }
    const workspace = fs.realpathSync(core.getInput('workspace') || context?.workspace || env.GITHUB_WORKSPACE);
    const githubWorkspace = fs.realpathSync(env.GITHUB_WORKSPACE);
    if (inside(workspace, runnerTemp) || workspace === runnerTemp) throw new ActionError('INVALID_STATE');
    if (context && (context.workspace !== workspace || context.githubWorkspace !== githubWorkspace)) {
      throw new ActionError('CONTEXT_MISMATCH');
    }
    const head = (readHead || (() => {
      try {
        return execFileSync('git', ['rev-parse', 'HEAD'], {
          cwd: workspace, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], timeout: 5000,
        }).trim();
      } catch {
        throw new ActionError('INVALID_CONTEXT');
      }
    }))();
    const inherited = (input, field, fallback = '') => {
      const value = core.getInput(input);
      if (context && value && value !== context[field]) throw new ActionError('CONTEXT_MISMATCH');
      return context ? context[field] : value || fallback;
    };
    const project = inherited('project', 'project');
    const audience = inherited('audience', 'audience');
    const checkout = inherited('checkout', 'checkout', 'sha');
    const jobKey = inherited('job-key', 'jobKey');
    const targetBranch = inherited('target-branch', 'targetBranch');
    const serverInput = core.getInput('server');
    const url = evaluationURL(serverInput || context?.server, project);
    const server = serverBase(serverInput || context?.server);
    if (context && server !== context.server) throw new ActionError('CONTEXT_MISMATCH');
    if (typeof audience !== 'string' || !/^[A-Za-z0-9_.:/@-]{1,256}$/.test(audience)) {
      throw new ActionError('INVALID_INPUT');
    }
    const timeoutText = core.getInput('timeout-ms') || (context?.timeoutMs !== undefined
      ? String(context.timeoutMs) : '5000');
    if (!/^\d+$/.test(timeoutText) || Number(timeoutText) < 100 || Number(timeoutText) > 30000) {
      throw new ActionError('INVALID_INPUT');
    }
    const timeout = Number(timeoutText);
    const caInput = core.getInput('ca-file');
    let caFile;
    try {
      caFile = caInput ? fs.realpathSync(caInput) : context?.caFile || '';
    } catch {
      throw new ActionError('INVALID_INPUT');
    }
    if (context && caFile !== context.caFile) throw new ActionError('CONTEXT_MISMATCH');
    const configFilesInput = core.getInput('config-files');
    if (context && configFilesInput) {
      const explicit = configFilesInput.split('\n').map(s => s.trim()).filter(Boolean);
      const expected = Array.isArray(context.configFiles) ? [...context.configFiles].sort() : null;
      if (!expected || explicit.length !== expected.length ||
          [...explicit].sort().some((value, index) => value !== expected[index])) {
        throw new ActionError('CONTEXT_MISMATCH');
      }
    }
    const configFiles = context
      ? context.configFiles
      : configFilesInput.split('\n').map(s => s.trim()).filter(Boolean);
    stage = 'INVALID_CONFIG';
    const revision = phase === 'collect'
      ? context.identity?.config_revision
      : configRevision(workspace, configFiles, true);
    if (typeof revision !== 'string') throw new ActionError('CONTEXT_MISMATCH');
    if (context && revision !== context.identity?.config_revision) throw new ActionError('CONFIG_MISMATCH');
    stage = 'INVALID_CONTEXT';
    const identity = payloadFor(env, jobKey, head, revision, targetBranch, checkout);
    if (context && ['repository', 'job_key', 'run_id', 'revision', 'branch', 'target_branch', 'config_revision']
      .some(key => identity[key] !== context.identity?.[key])) {
      throw new ActionError('CONTEXT_MISMATCH');
    }
    set({ 'config-revision': revision });
    const stateFile = directory && path.join(directory, 'snapshot.json.zst');

    if (phase === 'collect') {
      stage = 'INVALID_STATE';
      privateFile(stateFile, runnerTemp, MAX_SNAPSHOT_BYTES);
      if (digest(stateFile) !== context.snapshotHash) throw new ActionError('SNAPSHOT_HASH_MISMATCH');
      stage = 'COLLECT_FAILED';
      const collection = collector.collect({ workspace, stateFile });
      const snapshot = collection.snapshot;
      const recordPayload = {
        repository: context.identity.repository,
        job_key: context.identity.job_key,
        run_id: context.identity.run_id,
        revision: context.identity.revision,
        branch: context.identity.branch,
        target_branch: context.identity.target_branch,
        config_revision: context.identity.config_revision,
        platform: snapshot.platform,
        collector: { ...COLLECTOR },
        started_at: snapshot.started_at,
        finished_at: collection.finishedAt,
        complete: collection.complete,
        ...(collection.complete ? { files: collection.accessed } : {}),
        ...(collection.diagnostics.length ? { diagnostics: collection.diagnostics } : {}),
      };
      const base = {
        complete: String(collection.complete),
        'files-accessed': String(collection.accessed.length),
      };
      set(base);
      stage = 'OIDC_UNAVAILABLE';
      const token = await getToken(core, audience);
      stage = 'COLLECT_FAILED';
      try {
        const response = await api.createAccessRecord({
          server, project, token, payload: recordPayload,
          idempotencyKey: idempotencyKey(project, identity, env.GITHUB_RUN_ATTEMPT, 'collect', context.snapshotHash),
          timeoutMs: timeout, caFile,
        });
        const record = validateAccessRecord(response, recordPayload);
        set({
          ...base,
          uploaded: 'true',
          'record-id': record.id,
          'fail-open': String(!collection.complete),
          'reason-code': collection.complete ? 'COLLECTED' : 'INCOMPLETE_RECORD',
          'context-path': contextPath,
        });
      } catch (error) {
        const code = errorCode(error, 'COLLECT_FAILED');
        set({
          ...base,
          uploaded: 'false',
          'record-id': '',
          'fail-open': 'true',
          'reason-code': code,
          'context-path': contextPath,
        });
        core.info(`Atime collect: ${code}.`);
        return outputs;
      }
    } else if (phase === 'snapshot') {
      const reset = boolInput(core.getInput('reset-atime'), context.resetAtime);
      const excludesInput = core.getInput('exclude');
      const excludes = excludesInput
        ? excludesInput.split('\n').map(s => s.trim()).filter(Boolean)
        : context.excludes;
      if (!Array.isArray(excludes)) throw new ActionError('CONTEXT_MISMATCH');
      if (fs.existsSync(stateFile) || fs.existsSync(path.join(directory, 'context-snapshot.json'))) {
        throw new ActionError('SNAPSHOT_EXISTS');
      }
      stage = 'SNAPSHOT_FAILED';
      try {
        const capability = collector.evaluateDoctor(collector.detectPlatform(workspace));
        if (!capability.supported) throw new ActionError('ATIME_UNSUPPORTED');
        const snapshot = collector.createSnapshot({
          workspace, stateFile, excludes, resetAtime: reset === 'true',
        });
        if (!snapshot.complete || snapshot.reset_failures !== 0 ||
            snapshot.reset_atime !== (reset === 'true')) {
          try {
            const details = {
              diagnostics: snapshot.diagnostics,
              platform: snapshot.platform,
              capability: {
                supported: snapshot.capability.supported,
                reason_code: snapshot.capability.reason_code,
              },
              files_scanned: snapshot.files_scanned,
              files_reset: snapshot.files_reset,
              reset_failures: snapshot.reset_failures,
            };
            if (snapshot.failure_samples?.length) details.failure_samples = snapshot.failure_samples;
            if (snapshot.scan_samples?.length) details.scan_samples = snapshot.scan_samples;
            core.info(`Atime snapshot diagnostics: ${JSON.stringify(details)}.`);
          } catch {}
          throw new ActionError('SNAPSHOT_INCOMPLETE');
        }
        privateFile(stateFile, runnerTemp, MAX_SNAPSHOT_BYTES);
        contextPath = path.join(directory, 'context-snapshot.json');
        fs.writeFileSync(contextPath, JSON.stringify({
          ...context, stage: 'snapshotted', snapshotHash: digest(stateFile),
        }), { mode: 0o600, flag: 'wx' });
      } catch (error) {
        try { fs.rmSync(stateFile, { force: true }); } catch {}
        try { fs.rmSync(path.join(directory, 'context-snapshot.json'), { force: true }); } catch {}
        throw error;
      }
      set({
        ...context.decision,
        'reason-code': 'SNAPSHOT_READY',
        'context-path': contextPath,
        complete: 'true',
      });
    } else {
      const enforce = boolInput(core.getInput('enforce'), 'false');
      const reuseArtifact = boolInput(core.getInput('reuse-artifact'), 'false');
      const reset = boolInput(core.getInput('reset-atime'), 'true');
      stage = 'OIDC_UNAVAILABLE';
      const token = await getToken(core, audience);
      stage = 'CHECK_FAILED';
      let evaluation;
      let evaluationError;
      try {
        const response = await api.createEvaluation({
          server, project, token, payload: identity,
          idempotencyKey: idempotencyKey(project, identity, env.GITHUB_RUN_ATTEMPT, 'check'),
          timeoutMs: timeout, caFile,
        });
        evaluation = validateEvaluation(response, identity);
      } catch (error) {
        evaluationError = errorCode(error, 'REQUEST_FAILED');
      }
      let skip = enforce === 'true' && evaluation?.decision === 'SKIP';
      let fallbackReason = '';
      if (skip && reuseArtifact === 'true') {
        const recordId = evaluation.non_intersecting_record_id;
        let matchedRun = null;
        if (typeof recordId === 'string' && recordId) {
          try {
            const record = await api.getAccessRecord({
              server, project, token, recordId, timeoutMs: Math.min(timeout, 3000), caFile,
            });
            matchedRun = matchedHistoricalRun(record, recordId, identity, env);
          } catch {}
        }
        if (!matchedRun) {
          skip = false;
          fallbackReason = 'MATCHED_RUN_UNAVAILABLE';
        } else {
          set({
            'matched-run-id': matchedRun.runId,
            'matched-run-attempt': matchedRun.runAttempt,
            'matched-checkout-sha': matchedRun.checkoutSha,
          });
        }
        if (fallbackReason) core.info(`Atime check: ${fallbackReason}; running normally.`);
      }
      const decision = {
        'should-run': String(!skip),
        decision: skip ? 'SKIP' : 'RUN',
        'would-be-decision': evaluation ? evaluation.would_be_decision : 'RUN',
        enforced: String(skip),
        'fail-open': evaluation ? String(evaluation.fail_open || Boolean(fallbackReason)) : 'true',
        'evaluation-id': evaluation ? evaluation.id : '',
        'reason-code': fallbackReason || (evaluation && evaluation.decision === 'SKIP' && !skip
          ? 'LOCAL_ENFORCEMENT_DISABLED'
          : (evaluation ? evaluation.reason_code : evaluationError)),
      };
      set(decision);
      if (evaluation && !evaluation.fail_open) {
        const mode = evaluation.policy_mode.toLowerCase();
        const outcome = skip ? 'skipping remaining steps' : 'running normally';
        core.info(`Atime check: mode: ${mode}, local-enforce: ${enforce}, suggests: ${evaluation.would_be_decision} (${evaluation.reason_code}); ${outcome}.`);
      } else {
        const reason = evaluation ? evaluation.reason_code : evaluationError;
        core.info(`Atime check: fail-open (${reason}); running normally.`);
      }
      if (skip) return outputs;
      directory = fs.mkdtempSync(path.join(runnerTemp, 'atime-context-'));
      ownedDirectory = directory;
      fs.chmodSync(directory, 0o700);
      contextPath = path.join(directory, 'context-check.json');
      const excludes = core.getInput('exclude').split('\n').map(s => s.trim()).filter(Boolean);
      fs.writeFileSync(contextPath, JSON.stringify({
        version: 3, stage: 'checked', createdAt: Date.now(),
        workspace, githubWorkspace, server, project, audience, caFile,
        githubJob: env.GITHUB_JOB, runAttempt: env.GITHUB_RUN_ATTEMPT,
        checkout, jobKey, targetBranch, identity, configFiles, excludes, resetAtime: reset,
        timeoutMs: timeoutText, decision,
      }), { mode: 0o600, flag: 'wx' });
      set({ 'context-path': contextPath });
    }
    if (phase !== 'check') core.info(`Atime ${phase}: ${outputs['reason-code']}.`);
    return outputs;
  } catch (error) {
    if (ownedDirectory) {
      try { fs.rmSync(ownedDirectory, { recursive: true, force: true }); } catch {}
    }
    const reason = errorCode(error, stage);
    set({
      'should-run': 'true', decision: 'RUN', enforced: 'false',
      'reason-code': reason, 'fail-open': 'true', 'context-path': '',
    });
    try {
      core.warning(phase === 'check'
        ? `Atime check: fail-open (${reason}); running normally.`
        : `Atime ${phase} failed open (${reason}).`);
    } catch {}
    return outputs;
  }
}

module.exports = { runAction };
