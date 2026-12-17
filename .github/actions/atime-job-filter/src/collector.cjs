'use strict';

const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { execFileSync } = require('node:child_process');
const { zstdCompressSync, zstdDecompressSync } = require('node:zlib');
const { ActionError } = require('./errors.cjs');
const { normalizeOS, normalizeArch } = require('./protocol.cjs');

const SNAPSHOT_SCHEMA_VERSION = 2;
const DEFAULT_MAX_FILES = 2_000_000;
const DEFAULT_EXCLUDES = Object.freeze(['.git', '.atime-job-filter']);
const MAX_SNAPSHOT_BYTES = 512 * 1024 * 1024;
const RESET_BASELINE_SECONDS = 946684800; // 2000-01-01T00:00:00Z
const RESET_CHUNK_SIZE = 500;

function trustedExecutable(candidates) {
  for (const candidate of candidates) {
    try {
      const link = fs.lstatSync(candidate);
      if (link.uid !== 0) continue;
      const resolved = link.isSymbolicLink() ? fs.realpathSync(candidate) : candidate;
      const stat = fs.statSync(resolved);
      if (stat.isFile() && (stat.mode & 0o111) !== 0 && stat.uid === 0) return resolved;
    } catch {}
  }
  return '';
}

function appendDiagnostic(items, code) {
  if (!items.includes(code)) items.push(code);
  return items;
}

function canonicalWorkspace(workspace) {
  if (typeof workspace !== 'string' || !workspace.trim()) throw new ActionError('INVALID_WORKSPACE');
  try {
    const resolved = fs.realpathSync(path.resolve(workspace));
    if (!fs.statSync(resolved).isDirectory()) throw new Error('not a directory');
    return resolved;
  } catch {
    throw new ActionError('INVALID_WORKSPACE');
  }
}

function mergeExcludes(defaults, additional) {
  const seen = new Set();
  const result = [];
  for (const item of [...defaults, ...additional]) {
    const value = String(item).trim().replaceAll('\\', '/').replace(/^\/+|\/+$/g, '');
    if (value === '' || value === '.') continue;
    if (seen.has(value)) continue;
    seen.add(value);
    result.push(value);
  }
  return result.sort();
}

function parseGlob(pattern) {
  const tokens = [];
  let i = 0;
  while (i < pattern.length) {
    const ch = pattern[i];
    if (ch === '*') {
      if (!tokens.length || tokens[tokens.length - 1].type !== 'star') tokens.push({ type: 'star' });
      i++;
    } else if (ch === '?') {
      tokens.push({ type: 'any' });
      i++;
    } else if (ch === '\\') {
      if (i + 1 >= pattern.length) throw new ActionError('INVALID_INPUT');
      tokens.push({ type: 'literal', value: pattern[i + 1] });
      i += 2;
    } else if (ch === '[') {
      i++;
      let negated = false;
      if (pattern[i] === '^' || pattern[i] === '!') {
        negated = true;
        i++;
      }
      const ranges = [];
      let closed = false;
      let first = true;
      while (i < pattern.length) {
        if (pattern[i] === ']' && !first) {
          closed = true;
          i++;
          break;
        }
        first = false;
        let start;
        if (pattern[i] === '\\') {
          if (i + 1 >= pattern.length) throw new ActionError('INVALID_INPUT');
          start = pattern[i + 1];
          i += 2;
        } else {
          start = pattern[i++];
        }
        if (pattern[i] === '-' && i + 1 < pattern.length && pattern[i + 1] !== ']') {
          i++;
          let end;
          if (pattern[i] === '\\') {
            if (i + 1 >= pattern.length) throw new ActionError('INVALID_INPUT');
            end = pattern[i + 1];
            i += 2;
          } else {
            end = pattern[i++];
          }
          if (end < start) throw new ActionError('INVALID_INPUT');
          ranges.push([start, end]);
        } else {
          ranges.push([start, start]);
        }
      }
      if (!closed || !ranges.length) throw new ActionError('INVALID_INPUT');
      tokens.push({ type: 'class', negated, ranges });
    } else {
      tokens.push({ type: 'literal', value: ch });
      i++;
    }
  }
  return tokens;
}

function matchGlob(tokens, name) {
  const memo = new Map();
  const visit = (ti, ni) => {
    const key = `${ti}:${ni}`;
    if (memo.has(key)) return memo.get(key);
    let matched = false;
    if (ti === tokens.length) {
      matched = ni === name.length;
    } else {
      const token = tokens[ti];
      if (token.type === 'star') {
        if (visit(ti + 1, ni)) matched = true;
        else if (ni < name.length && name[ni] !== '/') matched = visit(ti, ni + 1);
      } else if (ni < name.length) {
        const ch = name[ni];
        if (token.type === 'literal') matched = ch === token.value && visit(ti + 1, ni + 1);
        else if (token.type === 'any') matched = ch !== '/' && visit(ti + 1, ni + 1);
        else if (token.type === 'class' && ch !== '/') {
          let hit = token.ranges.some(([start, end]) => ch >= start && ch <= end);
          if (token.negated) hit = !hit;
          if (hit) matched = visit(ti + 1, ni + 1);
        }
      }
    }
    memo.set(key, matched);
    return matched;
  };
  return visit(0, 0);
}

function validateExcludes(patterns) {
  if (!Array.isArray(patterns)) throw new ActionError('INVALID_INPUT');
  for (const original of patterns) {
    if (typeof original !== 'string') throw new ActionError('INVALID_INPUT');
    const normalized = original.trim().replaceAll('\\', '/');
    const pattern = normalized.replace(/^\/+|\/+$/g, '');
    if (pattern === '' || pattern === '.' || normalized.startsWith('/') ||
        path.posix.isAbsolute(pattern) || path.win32.isAbsolute(original) || /^[A-Za-z]:/.test(original) ||
        pattern === '..' || pattern.startsWith('../')) {
      throw new ActionError('INVALID_INPUT');
    }
    parseGlob(pattern);
  }
}

function compileExcludes(patterns) {
  validateExcludes(patterns);
  return patterns.map(original => {
    const pattern = original.trim().replaceAll('\\', '/').replace(/^\/+|\/+$/g, '');
    return { pattern, tokens: parseGlob(pattern) };
  }).filter(item => item.pattern !== '' && item.pattern !== '.');
}

function defaultDirectoryExcluded(rel, pattern) {
  if (pattern !== '.git' && pattern !== '.atime-job-filter') return false;
  return rel.split('/').includes(pattern);
}

function excluded(relInput, patterns) {
  const rel = String(relInput).replaceAll('\\', '/').replace(/^\/+|\/+$/g, '');
  const compiled = patterns.length && typeof patterns[0] === 'object' && patterns[0].tokens
    ? patterns : compileExcludes(patterns);
  for (const { pattern, tokens } of compiled) {
    if (defaultDirectoryExcluded(rel, pattern)) return true;
    if (rel === pattern || rel.startsWith(`${pattern}/`)) return true;
    if (matchGlob(tokens, rel)) return true;
    const parts = rel.split('/');
    for (let i = 1; i < parts.length; i++) {
      if (matchGlob(tokens, parts.slice(0, i).join('/'))) return true;
    }
  }
  return false;
}

function unescapeMountField(value) {
  return String(value)
    .replaceAll('\\040', ' ')
    .replaceAll('\\011', '\t')
    .replaceAll('\\012', '\n')
    .replaceAll('\\134', '\\');
}

function pathWithin(target, mountPoint) {
  const cleanTarget = path.resolve(target);
  const cleanMount = path.resolve(mountPoint);
  if (cleanMount === path.parse(cleanMount).root) return true;
  return cleanTarget === cleanMount || cleanTarget.startsWith(`${cleanMount}${path.sep}`);
}

function linuxAtimeMode(options) {
  const set = new Set(String(options).split(','));
  for (const candidate of ['noatime', 'strictatime', 'relatime']) {
    if (set.has(candidate)) return candidate;
  }
  return 'relatime';
}

function parseLinuxMountInfo(text, workspace) {
  const platform = {
    os: 'linux', arch: normalizeArch(), filesystem: 'unknown', atime_mode: 'unknown',
  };
  let bestMount = '';
  for (const line of text.split('\n')) {
    if (!line) continue;
    const fields = line.trim().split(/\s+/);
    const separator = fields.indexOf('-');
    if (separator < 0 || fields.length <= separator + 3 || fields.length < 6) continue;
    const mountPoint = unescapeMountField(fields[4]);
    if (!pathWithin(workspace, mountPoint) || mountPoint.length < bestMount.length) continue;
    bestMount = mountPoint;
    platform.filesystem = fields[separator + 1];
    platform.atime_mode = linuxAtimeMode(`${fields[5]},${fields[separator + 3]}`);
  }
  return platform;
}

function parseDarwinMountText(text, workspace, filesystem = 'unknown') {
  const platform = {
    os: 'darwin', arch: normalizeArch(), filesystem, atime_mode: 'unknown',
  };
  let bestMount = '';
  for (const line of text.split('\n')) {
    const on = line.indexOf(' on ');
    const optionsStart = line.lastIndexOf(' (');
    if (on < 0 || optionsStart <= on + 4 || !line.endsWith(')')) continue;
    const mountPoint = line.slice(on + 4, optionsStart);
    if (!pathWithin(workspace, mountPoint) || mountPoint.length < bestMount.length) continue;
    bestMount = mountPoint;
    const options = line.slice(optionsStart + 2, -1).split(',').map(item => item.trim());
    if (options[0]) platform.filesystem = options[0];
    platform.atime_mode = 'default';
    for (const value of options) {
      if (value === 'noatime') platform.atime_mode = 'noatime';
      else if (value === 'strictatime') platform.atime_mode = 'strictatime';
    }
  }
  return platform;
}

function detectPlatform(workspace) {
  const os = normalizeOS();
  const arch = normalizeArch();
  const platform = { os, arch, filesystem: 'unknown', atime_mode: 'unknown' };
  if (os === 'linux') {
    try {
      const detected = parseLinuxMountInfo(fs.readFileSync('/proc/self/mountinfo', 'utf8'), workspace);
      platform.filesystem = detected.filesystem;
      platform.atime_mode = detected.atime_mode;
    } catch {}
  } else if (os === 'darwin') {
    try {
      const mountPath = trustedExecutable(['/sbin/mount', '/usr/sbin/mount', '/bin/mount', '/usr/bin/mount']);
      if (mountPath) {
        const output = execFileSync(mountPath, {
          encoding: 'utf8', timeout: 1000, stdio: ['ignore', 'pipe', 'ignore'],
        });
        const detected = parseDarwinMountText(output, workspace);
        platform.filesystem = detected.filesystem;
        platform.atime_mode = detected.atime_mode;
      }
    } catch {}
  }
  return platform;
}

function evaluateDoctor(platform) {
  const result = {
    supported: false, fail_open: true, reason_code: 'UNSUPPORTED_PLATFORM',
    platform: { ...platform },
  };
  if (platform.os !== 'linux' && platform.os !== 'darwin') return result;
  if (platform.atime_mode === 'noatime') {
    result.reason_code = 'ATIME_DISABLED';
    return result;
  }
  if ((platform.os === 'linux' && !['relatime', 'strictatime'].includes(platform.atime_mode)) ||
      (platform.os === 'darwin' && !['default', 'strictatime'].includes(platform.atime_mode))) {
    result.reason_code = 'ATIME_MODE_UNKNOWN';
    return result;
  }
  result.supported = true;
  result.fail_open = false;
  result.reason_code = 'SUPPORTED';
  return result;
}

function doctor({ workspace, excludes = [] }) {
  validateExcludes(excludes);
  const resolved = canonicalWorkspace(workspace);
  return evaluateDoctor(detectPlatform(resolved));
}

function runTouch(fullPaths, platform, touchPath) {
  if (!fullPaths.length) return true;
  if (!touchPath) return false;
  let args;
  if (platform.os === 'linux') args = ['-a', '-d', `@${RESET_BASELINE_SECONDS}`];
  else if (platform.os === 'darwin') args = ['-a', '-t', '200001010000.00'];
  else return false;
  try {
    execFileSync(touchPath, [...args, ...fullPaths], {
      stdio: ['ignore', 'ignore', 'ignore'], timeout: 60_000,
    });
    return true;
  } catch {
    return false;
  }
}

function applyAtimeReset(candidates, startedAtNs, platform, workspace) {
  const result = {
    files: [], reset: 0, failures: 0, complete: true, diagnostics: [], failure_samples: [],
  };
  const fail = (code, rel) => {
    result.failures++;
    result.complete = false;
    appendDiagnostic(result.diagnostics, 'ATIME_RESET_FAILED');
    if (code && code !== 'ATIME_RESET_FAILED') appendDiagnostic(result.diagnostics, code);
    if (result.failure_samples.length < 5) {
      const location = String(rel || '').slice(0, 240);
      const reason = code || 'ATIME_RESET_FAILED';
      result.failure_samples.push(location ? `${reason}:${location}` : reason);
    }
  };
  const touchPath = trustedExecutable(['/usr/bin/touch', '/bin/touch']);
  if (!touchPath) {
    result.failures = candidates.length;
    result.complete = false;
    appendDiagnostic(result.diagnostics, 'ATIME_RESET_FAILED');
    appendDiagnostic(result.diagnostics, 'ATIME_RESET_TOUCH_UNAVAILABLE');
    return result;
  }
  const pending = [];
  for (const candidate of candidates) {
    if (!candidate.info.isFile()) {
      fail('ATIME_RESET_NOT_REGULAR', candidate.rel);
      continue;
    }
    if (candidate.info.nlink !== 1n) {
      fail('ATIME_RESET_HARDLINK', candidate.rel);
      continue;
    }
    if (!pathWithin(candidate.full, workspace)) {
      fail('ATIME_RESET_PATH', candidate.rel);
      continue;
    }
    let current;
    try {
      if (fs.realpathSync(candidate.full) !== candidate.full) throw new Error('path changed');
      current = fs.lstatSync(candidate.full, { bigint: true });
    } catch {
      fail('ATIME_RESET_CHANGED', candidate.rel);
      continue;
    }
    if (!current.isFile()) {
      fail('ATIME_RESET_NOT_REGULAR', candidate.rel);
      continue;
    }
    if (current.nlink !== 1n) {
      fail('ATIME_RESET_HARDLINK', candidate.rel);
      continue;
    }
    if (current.dev !== candidate.info.dev || current.ino !== candidate.info.ino ||
        current.size !== candidate.info.size || current.mtimeNs !== candidate.info.mtimeNs) {
      fail('ATIME_RESET_CHANGED', candidate.rel);
      continue;
    }
    pending.push(candidate);
  }
  for (let offset = 0; offset < pending.length; offset += RESET_CHUNK_SIZE) {
    const chunk = pending.slice(offset, offset + RESET_CHUNK_SIZE);
    if (!runTouch(chunk.map(item => item.full), platform, touchPath)) {
      for (const item of chunk) item.touched = runTouch([item.full], platform, touchPath);
    } else {
      for (const item of chunk) item.touched = true;
    }
    for (const item of chunk) {
      if (!item.touched) {
        fail('ATIME_RESET_WRITE_FAILED', item.rel);
        continue;
      }
      try {
        if (fs.realpathSync(item.full) !== item.full) throw new Error('path changed');
        const after = fs.lstatSync(item.full, { bigint: true });
        let failureCode = '';
        if (!after.isFile()) failureCode = 'ATIME_RESET_NOT_REGULAR';
        else if (after.nlink !== 1n) failureCode = 'ATIME_RESET_HARDLINK';
        else if (after.dev !== item.info.dev || after.ino !== item.info.ino ||
                 after.size !== item.info.size) failureCode = 'ATIME_RESET_CHANGED';
        else if (after.mtimeNs !== item.info.mtimeNs) failureCode = 'ATIME_RESET_MTIME_CHANGED';
        else if (typeof after.atimeNs !== 'bigint' || after.atimeNs >= startedAtNs ||
                 after.atimeNs > startedAtNs - 24n * 3600n * 1000000000n) {
          failureCode = 'ATIME_RESET_VERIFY_FAILED';
        }
        if (failureCode) {
          fail(failureCode, item.rel);
          continue;
        }
        result.reset++;
        result.files.push({ path: item.rel, atime_ns: after.atimeNs.toString() });
      } catch {
        fail('ATIME_RESET_VERIFY_FAILED', item.rel);
      }
    }
  }
  return result;
}

function walkWorkspace(workspace, excludes, maxFiles) {
  const compiled = compileExcludes(excludes);
  const candidates = [];
  const diagnostics = [];
  const samples = [];
  let complete = true;
  let scanned = 0;
  let stopped = false;
  const note = (code, rel) => {
    appendDiagnostic(diagnostics, code);
    if (samples.length < 5) {
      const location = String(rel || '').slice(0, 240);
      samples.push(location ? `${code}:${location}` : code);
    }
  };
  const visit = (dir, dirRel) => {
    if (stopped) return;
    let entries;
    try {
      const dirInfo = fs.lstatSync(dir);
      if (dirInfo.isSymbolicLink() || !dirInfo.isDirectory() || fs.realpathSync(dir) !== dir) {
        throw new Error('directory changed');
      }
      entries = fs.readdirSync(dir, { withFileTypes: true });
    } catch {
      complete = false;
      note('SCAN_ERROR', dirRel);
      return;
    }
    entries.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
    for (const entry of entries) {
      if (stopped) return;
      const rel = dirRel ? `${dirRel}/${entry.name}` : entry.name;
      if (entry.name.includes('\\')) {
        complete = false;
        note('UNSUPPORTED_PATH', rel);
        continue;
      }
      if (excluded(rel, compiled)) continue;
      const full = path.join(dir, entry.name);
      let isSymlink = entry.isSymbolicLink();
      let isDir = entry.isDirectory();
      let isFile = entry.isFile();
      if (isSymlink) continue;
      if (!isDir && !isFile) {
        try {
          const stat = fs.lstatSync(full);
          isSymlink = stat.isSymbolicLink();
          isDir = stat.isDirectory();
          isFile = stat.isFile();
        } catch {
          complete = false;
          note('STAT_FAILED', rel);
          continue;
        }
        if (isSymlink) continue;
      }
      if (isDir) {
        visit(full, rel);
        continue;
      }
      if (!isFile) continue;
      if (scanned >= maxFiles) {
        complete = false;
        note('MAX_FILES_EXCEEDED', rel);
        stopped = true;
        return;
      }
      let info;
      try {
        info = fs.lstatSync(full, { bigint: true });
      } catch {
        complete = false;
        note('STAT_FAILED', rel);
        continue;
      }
      if (!info.isFile() || info.isSymbolicLink()) continue;
      try {
        if (fs.realpathSync(full) !== full) {
          complete = false;
          note('STAT_FAILED', rel);
          continue;
        }
      } catch {
        complete = false;
        note('STAT_FAILED', rel);
        continue;
      }
      scanned++;
      candidates.push({ rel, full, info });
    }
  };
  visit(workspace, '');
  return { candidates, scanned, complete, diagnostics, scan_samples: samples };
}

function writeSnapshot(filename, snapshot) {
  const directory = path.dirname(filename);
  try {
    fs.mkdirSync(directory, { recursive: true, mode: 0o700 });
  } catch {
    throw new ActionError('SNAPSHOT_WRITE_FAILED');
  }
  const temporary = path.join(directory,
    `.snapshot-${process.pid}-${crypto.randomBytes(4).toString('hex')}.tmp`);
  try {
    const encoded = zstdCompressSync(Buffer.from(`${JSON.stringify(snapshot)}\n`, 'utf8'));
    fs.writeFileSync(temporary, encoded, { mode: 0o600, flag: 'wx' });
    fs.chmodSync(temporary, 0o600);
    fs.renameSync(temporary, filename);
    fs.chmodSync(filename, 0o600);
  } catch {
    try { fs.rmSync(temporary, { force: true }); } catch {}
    throw new ActionError('SNAPSHOT_WRITE_FAILED');
  }
}

function createSnapshot({ workspace, stateFile, excludes = [], maxFiles = DEFAULT_MAX_FILES, resetAtime = false }) {
  validateExcludes(excludes);
  const resolved = canonicalWorkspace(workspace);
  if (typeof stateFile !== 'string' || !stateFile) throw new ActionError('SNAPSHOT_WRITE_FAILED');
  const absoluteState = path.resolve(stateFile);
  let mergedExcludes = mergeExcludes(DEFAULT_EXCLUDES, excludes);
  const relativeState = path.relative(resolved, absoluteState).split(path.sep).join('/');
  if (relativeState && relativeState !== '.' && relativeState !== '..' &&
      !relativeState.startsWith('../') && !path.isAbsolute(relativeState)) {
    mergedExcludes = mergeExcludes(mergedExcludes, [relativeState]);
  }
  const platform = detectPlatform(resolved);
  const capability = evaluateDoctor(platform);
  const startedAt = new Date();
  const startedAtNs = BigInt(startedAt.getTime()) * 1000000n;
  const limit = Number.isSafeInteger(maxFiles) && maxFiles > 0 ? maxFiles : DEFAULT_MAX_FILES;
  let scanned = 0;
  let complete = true;
  let files = [];
  let filesReset = 0;
  let resetFailures = 0;
  const diagnostics = [];
  let scanSamples = [];
  let failureSamples = [];
  if (!resetAtime || capability.supported) {
    const walked = walkWorkspace(resolved, mergedExcludes, limit);
    scanned = walked.scanned;
    complete = walked.complete;
    scanSamples = walked.scan_samples;
    for (const code of walked.diagnostics) appendDiagnostic(diagnostics, code);
    if (resetAtime) {
      const applied = applyAtimeReset(walked.candidates, startedAtNs, platform, resolved);
      files = applied.files;
      filesReset = applied.reset;
      resetFailures = applied.failures;
      failureSamples = applied.failure_samples;
      if (!applied.complete) complete = false;
      for (const code of applied.diagnostics) appendDiagnostic(diagnostics, code);
    } else {
      if (['relatime', 'default'].includes(platform.atime_mode)) {
        complete = false;
        appendDiagnostic(diagnostics, 'ATIME_RESET_REQUIRED');
      }
      for (const candidate of walked.candidates) {
        if (typeof candidate.info.atimeNs !== 'bigint') {
          complete = false;
          appendDiagnostic(diagnostics, 'ATIME_UNAVAILABLE');
          continue;
        }
        files.push({ path: candidate.rel, atime_ns: candidate.info.atimeNs.toString() });
      }
    }
  } else {
    complete = false;
  }
  if (!capability.supported) {
    appendDiagnostic(diagnostics, capability.reason_code || 'PLATFORM_UNAVAILABLE');
  }
  files.sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
  diagnostics.sort();
  const snapshot = {
    schema_version: SNAPSHOT_SCHEMA_VERSION,
    snapshot_id: crypto.randomUUID(),
    workspace: resolved,
    platform,
    capability: {
      supported: capability.supported,
      fail_open: capability.fail_open,
      reason_code: capability.reason_code,
      platform: { ...capability.platform },
    },
    excludes: mergedExcludes,
    max_files: limit,
    started_at: startedAt.toISOString(),
    finished_at: new Date().toISOString(),
    complete: complete && capability.supported,
    files_scanned: scanned,
    reset_atime: Boolean(resetAtime),
    files_reset: filesReset,
    reset_failures: resetFailures,
    diagnostics,
    files,
  };
  writeSnapshot(absoluteState, snapshot);
  if (failureSamples.length) {
    Object.defineProperty(snapshot, 'failure_samples', { value: failureSamples, enumerable: false });
  }
  if (scanSamples.length) {
    Object.defineProperty(snapshot, 'scan_samples', { value: scanSamples, enumerable: false });
  }
  return snapshot;
}

function validRelativePath(value) {
  if (typeof value !== 'string' || !value || value === '.' || value.includes('\\') ||
      path.posix.isAbsolute(value) || value === '..' || value.startsWith('../') ||
      path.posix.normalize(value) !== value) return false;
  return value.split('/').every(part => part !== '' && part !== '.' && part !== '..');
}

function validPlatform(value) {
  return value && typeof value === 'object' &&
    ['os', 'arch', 'filesystem', 'atime_mode'].every(key => typeof value[key] === 'string' && value[key]);
}

function samePlatform(left, right) {
  return validPlatform(left) && validPlatform(right) &&
    ['os', 'arch', 'filesystem', 'atime_mode'].every(key => left[key] === right[key]);
}

function parseSnapshotAtime(value) {
  let text;
  if (typeof value === 'string') {
    if (!/^\d{1,30}$/.test(value)) return null;
    text = value;
  } else if (Number.isSafeInteger(value) && value >= 0) {
    text = String(value);
  } else {
    return null;
  }
  try { BigInt(text); } catch { return null; }
  return text;
}

function readSnapshot(filename) {
  let raw;
  try { raw = fs.readFileSync(filename); } catch { throw new ActionError('SNAPSHOT_INVALID'); }
  let decoded;
  try { decoded = zstdDecompressSync(raw, { maxOutputLength: MAX_SNAPSHOT_BYTES }); }
  catch { throw new ActionError('SNAPSHOT_INVALID'); }
  let data;
  try { data = JSON.parse(decoded.toString('utf8')); } catch { throw new ActionError('SNAPSHOT_INVALID'); }
  const boundedText = value => typeof value === 'string' && value.length > 0 && value.length <= 128;
  const validDiagnostic = code => typeof code === 'string' && code.length > 0 && code.length <= 64;
  if (!data || typeof data !== 'object' || data.schema_version !== SNAPSHOT_SCHEMA_VERSION ||
      !boundedText(data.snapshot_id) ||
      typeof data.workspace !== 'string' || !path.isAbsolute(data.workspace) ||
      path.resolve(data.workspace) !== data.workspace ||
      !validPlatform(data.platform) ||
      !data.capability || typeof data.capability !== 'object' ||
      typeof data.capability.supported !== 'boolean' ||
      typeof data.capability.fail_open !== 'boolean' ||
      !boundedText(data.capability.reason_code) ||
      !samePlatform(data.capability.platform, data.platform) ||
      !Array.isArray(data.excludes) || !Array.isArray(data.diagnostics) || !Array.isArray(data.files) ||
      !Number.isSafeInteger(data.max_files) || data.max_files <= 0 ||
      typeof data.started_at !== 'string' || !Number.isFinite(Date.parse(data.started_at)) ||
      typeof data.finished_at !== 'string' || !Number.isFinite(Date.parse(data.finished_at)) ||
      Date.parse(data.finished_at) < Date.parse(data.started_at) ||
      typeof data.complete !== 'boolean' ||
      !Number.isSafeInteger(data.files_scanned) || data.files_scanned < 0 ||
      data.files_scanned > data.max_files ||
      data.files.length > data.files_scanned ||
      typeof data.reset_atime !== 'boolean' ||
      !Number.isSafeInteger(data.files_reset) || data.files_reset < 0 ||
      !Number.isSafeInteger(data.reset_failures) || data.reset_failures < 0 ||
      data.diagnostics.some(code => !validDiagnostic(code))) {
    throw new ActionError('SNAPSHOT_INVALID');
  }
  try { validateExcludes(data.excludes); } catch { throw new ActionError('SNAPSHOT_INVALID'); }
  const files = [];
  const seen = new Set();
  for (const entry of data.files) {
    if (!entry || typeof entry !== 'object' || !validRelativePath(entry.path) || seen.has(entry.path)) {
      throw new ActionError('SNAPSHOT_INVALID');
    }
    const atimeText = parseSnapshotAtime(entry.atime_ns);
    if (atimeText === null) throw new ActionError('SNAPSHOT_INVALID');
    seen.add(entry.path);
    files.push({ path: entry.path, atime_ns: atimeText });
  }
  if (data.reset_atime) {
    if (data.files_reset !== files.length ||
        data.files_reset + data.reset_failures !== data.files_scanned) {
      throw new ActionError('SNAPSHOT_INVALID');
    }
  } else if (data.files_reset !== 0 || data.reset_failures !== 0) {
    throw new ActionError('SNAPSHOT_INVALID');
  }
  if (data.complete) {
    if (!data.capability.supported || files.length !== data.files_scanned ||
        (!data.reset_atime && ['relatime', 'default'].includes(data.platform.atime_mode))) {
      throw new ActionError('SNAPSHOT_INVALID');
    }
  }
  if (data.reset_atime && data.complete) {
    const startedNs = BigInt(Date.parse(data.started_at)) * 1000000n;
    if (data.reset_failures !== 0) throw new ActionError('SNAPSHOT_INVALID');
    for (const entry of files) {
      if (BigInt(entry.atime_ns) > startedNs - 24n * 3600n * 1000000000n) {
        throw new ActionError('SNAPSHOT_INVALID');
      }
    }
  }
  return {
    ...data,
    platform: { ...data.platform },
    capability: {
      supported: data.capability.supported,
      fail_open: data.capability.fail_open,
      reason_code: data.capability.reason_code,
      platform: { ...data.capability.platform },
    },
    excludes: [...data.excludes],
    diagnostics: [...data.diagnostics],
    files,
  };
}

function capabilityDiagnostic(reason) {
  return typeof reason === 'string' && /^[A-Z0-9_]{1,64}$/.test(reason)
    ? reason : 'PLATFORM_UNAVAILABLE';
}

function collect({ workspace, stateFile }) {
  const snapshot = readSnapshot(stateFile);
  const resolved = canonicalWorkspace(workspace);
  const result = {
    snapshot,
    complete: snapshot.complete,
    filesScanned: 0,
    accessed: [],
    diagnostics: [...snapshot.diagnostics],
    finishedAt: new Date().toISOString(),
  };
  const finish = () => {
    result.finishedAt = new Date().toISOString();
    if (!result.complete) result.accessed = [];
    result.accessed.sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
    result.diagnostics.sort();
    return result;
  };
  if (resolved !== snapshot.workspace) {
    result.complete = false;
    appendDiagnostic(result.diagnostics, 'WORKSPACE_MISMATCH');
    return finish();
  }
  let capability;
  try {
    capability = evaluateDoctor(detectPlatform(resolved));
  } catch {
    capability = { supported: false, reason_code: 'PLATFORM_UNAVAILABLE', platform: null };
  }
  if (!capability.supported) {
    result.complete = false;
    appendDiagnostic(result.diagnostics, capabilityDiagnostic(capability.reason_code));
    return finish();
  }
  const current = capability.platform;
  if (!samePlatform(current, snapshot.platform)) {
    result.complete = false;
    appendDiagnostic(result.diagnostics, 'PLATFORM_MISMATCH');
    return finish();
  }
  const compiled = compileExcludes(mergeExcludes(DEFAULT_EXCLUDES, snapshot.excludes));
  for (const entry of snapshot.files) {
    if (excluded(entry.path, compiled)) continue;
    const filename = path.join(resolved, ...entry.path.split('/'));
    let info;
    try {
      const parent = path.dirname(filename);
      if (fs.realpathSync(parent) !== parent) {
        result.complete = false;
        appendDiagnostic(result.diagnostics, 'STAT_FAILED');
        continue;
      }
      info = fs.lstatSync(filename, { bigint: true });
    } catch (error) {
      if (error?.code === 'ENOENT' || error?.code === 'ENOTDIR') {
        result.accessed.push(entry.path);
        continue;
      }
      result.complete = false;
      appendDiagnostic(result.diagnostics, 'STAT_FAILED');
      continue;
    }
    if (!info.isFile()) {
      result.accessed.push(entry.path);
      continue;
    }
    result.filesScanned++;
    if (typeof info.atimeNs !== 'bigint') {
      result.complete = false;
      appendDiagnostic(result.diagnostics, 'ATIME_UNAVAILABLE');
      continue;
    }
    const baseline = BigInt(entry.atime_ns);
    if (info.atimeNs < baseline) {
      result.complete = false;
      appendDiagnostic(result.diagnostics, 'ATIME_MOVED_BACKWARD');
      continue;
    }
    if (info.atimeNs > baseline) result.accessed.push(entry.path);
  }
  return finish();
}

module.exports = {
  SNAPSHOT_SCHEMA_VERSION,
  DEFAULT_MAX_FILES,
  DEFAULT_EXCLUDES,
  canonicalWorkspace,
  mergeExcludes,
  validateExcludes,
  compileExcludes,
  excluded,
  linuxAtimeMode,
  unescapeMountField,
  pathWithin,
  parseLinuxMountInfo,
  parseDarwinMountText,
  detectPlatform,
  evaluateDoctor,
  doctor,
  createSnapshot,
  readSnapshot,
  collect,
};
