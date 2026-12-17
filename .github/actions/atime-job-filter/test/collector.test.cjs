'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { zstdCompressSync } = require('node:zlib');
const collector = require('../src/collector.cjs');
const { ActionError } = require('../src/action.cjs');

const settle = (ms = 700) => new Promise(resolve => setTimeout(resolve, ms));

function workspace(t) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'atime-collector-'));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const ws = path.join(root, 'workspace');
  fs.mkdirSync(ws);
  return { root, ws, state: path.join(root, 'state', 'snapshot.json.zst') };
}

test('exclude globs and default directories follow path matching rules', () => {
  const patterns = collector.compileExcludes(['.git', '.atime-job-filter', 'excluded/**', '*.log', 'build/[a-c]?.txt']);
  assert.equal(collector.excluded('excluded/ignored.txt', patterns), true);
  assert.equal(collector.excluded('excluded/sub/deep.txt', patterns), true);
  assert.equal(collector.excluded('other/excluded/file.txt', patterns), false);
  assert.equal(collector.excluded('.git/config', patterns), true);
  assert.equal(collector.excluded('nested/.git/config', patterns), true);
  assert.equal(collector.excluded('.atime-job-filter/state', patterns), true);
  assert.equal(collector.excluded('top.log', patterns), true);
  assert.equal(collector.excluded('dir/top.log', patterns), false);
  assert.equal(collector.excluded('build/a1.txt', patterns), true);
  assert.equal(collector.excluded('build/d1.txt', patterns), false);
  assert.equal(collector.excluded('read.txt', patterns), false);
  assert.equal(collector.excluded('anything', []), false);
  assert.throws(() => collector.validateExcludes(['/absolute']), error => error.code === 'INVALID_INPUT');
  assert.throws(() => collector.validateExcludes(['../escape']), error => error.code === 'INVALID_INPUT');
  assert.throws(() => collector.validateExcludes(['[unclosed']), error => error.code === 'INVALID_INPUT');
});

test('Linux and macOS mount parsing select the longest mount and atime mode', () => {
  const linux = [
    '1 0 8:1 / / rw,relatime shared:1 - ext4 /dev/sda1 rw',
    '2 1 0:2 / /workspace rw,noatime shared:2 - overlay /dev/sdb1 rw,lowerdir=/x',
    '3 2 0:3 / /workspace/repo/sub rw,strictatime shared:3 - tmpfs tmpfs rw',
  ].join('\n');
  assert.equal(collector.parseLinuxMountInfo(linux, '/workspace/repo').filesystem, 'overlay');
  assert.equal(collector.parseLinuxMountInfo(linux, '/workspace/repo').atime_mode, 'noatime');
  assert.equal(collector.parseLinuxMountInfo(linux, '/workspace/repo/sub/file').atime_mode, 'strictatime');
  assert.equal(collector.parseLinuxMountInfo(linux, '/other').atime_mode, 'relatime');
  assert.equal(collector.linuxAtimeMode('rw'), 'relatime');
  assert.equal(collector.unescapeMountField('a\\040b'), 'a b');
  const darwin = [
    '/dev/disk1 on / (apfs, sealed, local, journaled)',
    '/dev/disk2 on /System/Volumes/Data (apfs, local, noatime, journaled)',
    '/dev/disk3 on /Volumes/Strict (apfs, local, strictatime)',
  ].join('\n');
  assert.equal(collector.parseDarwinMountText(darwin, '/tmp/work').filesystem, 'apfs');
  assert.equal(collector.parseDarwinMountText(darwin, '/tmp/work').atime_mode, 'default');
  assert.equal(collector.parseDarwinMountText(darwin, '/System/Volumes/Data/repo').atime_mode, 'noatime');
  assert.equal(collector.parseDarwinMountText(darwin, '/Volumes/Strict/repo').atime_mode, 'strictatime');
});

test('platform support rejects disabled, unknown and unsupported atime modes', () => {
  const base = { os: 'linux', arch: 'amd64', filesystem: 'ext4', atime_mode: 'relatime' };
  assert.equal(collector.evaluateDoctor(base).supported, true);
  assert.equal(collector.evaluateDoctor({ ...base, atime_mode: 'noatime' }).reason_code, 'ATIME_DISABLED');
  assert.equal(collector.evaluateDoctor({ ...base, atime_mode: 'unknown' }).reason_code, 'ATIME_MODE_UNKNOWN');
  assert.equal(collector.evaluateDoctor({ ...base, os: 'windows' }).reason_code, 'UNSUPPORTED_PLATFORM');
  assert.equal(collector.evaluateDoctor({ ...base, os: 'darwin', filesystem: 'apfs', atime_mode: 'default' }).supported, true);
});

test('snapshot excludes symlinks and default directories, preserves mtime and collect infers exact reads', async t => {
  const { ws, state } = workspace(t);
  const outside = path.join(path.dirname(ws), 'outside');
  fs.mkdirSync(path.join(ws, 'excluded'));
  fs.mkdirSync(path.join(ws, '.git'));
  fs.mkdirSync(outside);
  fs.writeFileSync(path.join(ws, 'config.yml'), 'job: x\n');
  fs.writeFileSync(path.join(ws, 'read.txt'), 'read\n');
  fs.writeFileSync(path.join(ws, 'unread.txt'), 'unread\n');
  fs.writeFileSync(path.join(ws, 'excluded', 'ignored.txt'), 'ignored\n');
  fs.writeFileSync(path.join(ws, '.git', 'config'), 'git internal\n');
  fs.writeFileSync(path.join(outside, 'secret.txt'), 'outside\n');
  fs.symlinkSync(path.join(ws, 'read.txt'), path.join(ws, 'link.txt'));
  fs.symlinkSync(outside, path.join(ws, 'linked-dir'));
  await settle();
  const before = fs.lstatSync(path.join(ws, 'read.txt'), { bigint: true });
  const snapshot = collector.createSnapshot({
    workspace: ws, stateFile: state, excludes: ['excluded/**'], resetAtime: true,
  });
  assert.equal(snapshot.complete, true);
  assert.deepEqual(snapshot.files.map(entry => entry.path), ['config.yml', 'read.txt', 'unread.txt']);
  assert.equal(snapshot.files_scanned, 3);
  assert.equal(snapshot.files_reset, 3);
  assert.equal(snapshot.reset_failures, 0);
  assert.equal(fs.statSync(state).mode & 0o777, 0o600);
  const after = fs.lstatSync(path.join(ws, 'read.txt'), { bigint: true });
  assert.equal(after.mtimeNs, before.mtimeNs);
  assert.equal(after.atimeNs < before.atimeNs, true);
  fs.readFileSync(path.join(ws, 'read.txt'));
  const collected = collector.collect({ workspace: ws, stateFile: state });
  assert.equal(collected.complete, true);
  assert.deepEqual(collected.accessed, ['read.txt']);
  assert.equal(collected.filesScanned, 3);
  fs.unlinkSync(path.join(ws, 'unread.txt'));
  const missing = collector.collect({ workspace: ws, stateFile: state });
  assert.equal(missing.complete, true);
  assert.deepEqual(missing.accessed, ['read.txt', 'unread.txt']);
  const configPath = path.join(ws, 'config.yml');
  fs.utimesSync(configPath, new Date(0), fs.statSync(configPath).mtime);
  const backward = collector.collect({ workspace: ws, stateFile: state });
  assert.equal(backward.complete, false);
  assert.deepEqual(backward.accessed, []);
  assert.ok(backward.diagnostics.includes('ATIME_MOVED_BACKWARD'));
});

test('snapshot without reset is incomplete on loose-atime filesystems', t => {
  const { ws, state } = workspace(t);
  fs.writeFileSync(path.join(ws, 'a.txt'), 'a');
  const snapshot = collector.createSnapshot({ workspace: ws, stateFile: state, resetAtime: false });
  if (['relatime', 'default'].includes(snapshot.platform.atime_mode)) {
    assert.equal(snapshot.complete, false);
    assert.ok(snapshot.diagnostics.includes('ATIME_RESET_REQUIRED'));
  } else {
    assert.equal(snapshot.complete, true);
  }
});

test('collector rejects unsupported backslash names and snapshots that escape through directory symlinks', async t => {
  if (process.platform !== 'win32') {
    const { ws, state } = workspace(t);
    fs.writeFileSync(path.join(ws, 'bad\\name.txt'), 'a');
    const snapshot = collector.createSnapshot({ workspace: ws, stateFile: state, resetAtime: true });
    assert.equal(snapshot.complete, false);
    assert.ok(snapshot.diagnostics.includes('UNSUPPORTED_PATH'));
  }
  const { root, ws, state } = workspace(t);
  fs.mkdirSync(path.join(ws, 'dir'));
  fs.writeFileSync(path.join(ws, 'dir', 'a.txt'), 'a');
  await settle();
  const snapshot = collector.createSnapshot({ workspace: ws, stateFile: state, resetAtime: true });
  assert.equal(snapshot.complete, true);
  const outside = path.join(root, 'outside');
  fs.mkdirSync(outside);
  fs.writeFileSync(path.join(outside, 'a.txt'), 'outside');
  fs.rmSync(path.join(ws, 'dir'), { recursive: true, force: true });
  fs.symlinkSync(outside, path.join(ws, 'dir'));
  const collected = collector.collect({ workspace: ws, stateFile: state });
  assert.equal(collected.complete, false);
  assert.deepEqual(collected.accessed, []);
  assert.ok(collected.diagnostics.includes('STAT_FAILED'));
});

test('collector rejects snapshots with inconsistent fields or oversized atime values', t => {
  const { ws, state } = workspace(t);
  fs.writeFileSync(path.join(ws, 'a.txt'), 'a');
  const snapshot = collector.createSnapshot({ workspace: ws, stateFile: state, resetAtime: true });
  const mutations = [
    data => { data.capability.supported = 'true'; },
    data => { data.files_scanned = data.files.length + 1; },
    data => { data.files_reset = 0; },
    data => { data.files[0].atime_ns = '9'.repeat(40); },
    data => { data.diagnostics = [null]; },
  ];
  for (const mutate of mutations) {
    const copy = structuredClone(snapshot);
    mutate(copy);
    fs.writeFileSync(state, zstdCompressSync(Buffer.from(JSON.stringify(copy))), { mode: 0o600 });
    assert.throws(() => collector.collect({ workspace: ws, stateFile: state }),
      error => error instanceof ActionError && error.code === 'SNAPSHOT_INVALID');
  }
});

test('reset failures are explicit and hard-linked files make the snapshot incomplete', t => {
  const { ws, state } = workspace(t);
  const original = path.join(ws, 'source.txt');
  fs.writeFileSync(original, 'hard link fixture\n');
  fs.linkSync(original, path.join(ws, 'linked.txt'));
  const snapshot = collector.createSnapshot({
    workspace: ws, stateFile: state, resetAtime: true,
  });
  assert.equal(snapshot.complete, false);
  assert.equal(snapshot.files_scanned, 2);
  assert.equal(snapshot.reset_failures, 2);
  assert.equal(snapshot.files_reset, 0);
  assert.deepEqual(snapshot.files, []);
  assert.ok(snapshot.diagnostics.includes('ATIME_RESET_FAILED'));
  assert.ok(snapshot.diagnostics.includes('ATIME_RESET_HARDLINK'));
  assert.ok(snapshot.failure_samples.some(sample => sample.startsWith('ATIME_RESET_HARDLINK:')));
});

test('collector enforces max files and reports incomplete snapshots', t => {
  assert.equal(collector.DEFAULT_MAX_FILES, 2_000_000);
  const { ws, state } = workspace(t);
  for (const name of ['a.txt', 'b.txt', 'c.txt']) fs.writeFileSync(path.join(ws, name), name);
  const snapshot = collector.createSnapshot({
    workspace: ws, stateFile: state, resetAtime: false, maxFiles: 2,
  });
  assert.equal(snapshot.complete, false);
  assert.equal(snapshot.files_scanned, 2);
  assert.equal(snapshot.files.length, 2);
  assert.ok(snapshot.diagnostics.includes('MAX_FILES_EXCEEDED'));
});

test('collector rejects invalid input and detects platform mismatch or corrupt state', t => {
  const { ws, state } = workspace(t);
  fs.writeFileSync(path.join(ws, 'a.txt'), 'a');
  assert.throws(() => collector.createSnapshot({
    workspace: ws, stateFile: state, excludes: ['../outside'],
  }), error => error.code === 'INVALID_INPUT');
  assert.throws(() => collector.createSnapshot({
    workspace: path.join(ws, 'missing'), stateFile: state,
  }), error => error.code === 'INVALID_WORKSPACE');
  const snapshot = collector.createSnapshot({
    workspace: ws, stateFile: state, resetAtime: false,
  });
  snapshot.platform.filesystem = 'bogus-fs';
  snapshot.capability.platform.filesystem = 'bogus-fs';
  fs.writeFileSync(state, zstdCompressSync(Buffer.from(JSON.stringify(snapshot))), { mode: 0o600 });
  const mismatch = collector.collect({ workspace: ws, stateFile: state });
  assert.equal(mismatch.complete, false);
  assert.deepEqual(mismatch.accessed, []);
  assert.ok(mismatch.diagnostics.includes('PLATFORM_MISMATCH'));
  fs.writeFileSync(state, 'not zstd', { mode: 0o600 });
  assert.throws(() => collector.collect({ workspace: ws, stateFile: state }),
    error => error instanceof ActionError && error.code === 'SNAPSHOT_INVALID');
});
