// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import {
  copyFileSync,
  mkdtempSync,
  mkdirSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const packageDir = fileURLToPath(new URL('../', import.meta.url));
const temporaryDir = mkdtempSync(join(tmpdir(), 'host-script-package-'));
const consumerDir = join(temporaryDir, 'consumer');
// Do not inherit module-resolution overrides from the calling shell.
const env = {
  ...process.env,
  NODE_OPTIONS: '',
  NODE_PATH: '',
  npm_config_cache: join(temporaryDir, 'npm-cache'),
};
const run = (command, args, cwd = consumerDir) => {
  const result = spawnSync(command, args, { cwd, env, encoding: 'utf8' });
  assert.ifError(result.error);
  assert.equal(
    result.status,
    0,
    `${command} failed:\n${result.stdout}\n${result.stderr}`
  );
  return result.stdout;
};

try {
  const [archive] = JSON.parse(
    run(
      'npm',
      [
        'pack',
        '--ignore-scripts',
        '--json',
        '--pack-destination',
        temporaryDir,
      ],
      packageDir
    )
  );
  assert.ok(archive.files.some(({ path }) => path === 'dist/index.js'));
  assert.ok(archive.files.some(({ path }) => path === 'dist/index.d.ts'));
  assert.ok(archive.files.some(({ path }) => path === 'README.md'));
  assert.ok(archive.files.some(({ path }) => path === 'LICENSE'));
  assert.ok(
    archive.files.every(
      ({ path }) => !path.startsWith('src/') && !path.startsWith('test/')
    )
  );
  mkdirSync(consumerDir);
  writeFileSync(
    join(consumerDir, 'package.json'),
    JSON.stringify({ private: true, type: 'module' })
  );
  run('npm', [
    'install',
    '--offline',
    '--ignore-scripts',
    '--no-audit',
    '--no-fund',
    '--package-lock=false',
    join(temporaryDir, archive.filename),
  ]);
  for (const name of [
    'consumer.mjs',
    'consumer.mts',
    'process-consumer.mjs',
    'globals-consumer.mts',
  ]) {
    copyFileSync(new URL(name, import.meta.url), join(consumerDir, name));
  }
  run(process.execPath, ['consumer.mjs']);
  run(process.execPath, ['process-consumer.mjs']);
  const require = createRequire(import.meta.url);
  const tsc = [
    require.resolve('typescript/bin/tsc'),
    '--noEmit',
    '--strict',
    '--skipLibCheck',
    'false',
    '--target',
    'ES2020',
  ];
  const nodeNext = [
    ...tsc,
    '--module',
    'NodeNext',
    '--moduleResolution',
    'NodeNext',
  ];
  run(process.execPath, [...nodeNext, 'consumer.mts']);
  run(process.execPath, [...nodeNext, 'globals-consumer.mts']);
  run(process.execPath, [
    ...nodeNext,
    '--exactOptionalPropertyTypes',
    'consumer.mts',
  ]);
  // Legacy resolution ignores exports; typesVersions maps the globals subpath.
  run(process.execPath, [
    ...tsc,
    '--module',
    'ESNext',
    '--moduleResolution',
    'node10',
    'globals-consumer.mts',
  ]);
  console.log(
    'PASS: packed package contents, standard ESM import, runtime smoke, and strict NodeNext/node10 consumers'
  );
} finally {
  rmSync(temporaryDir, { recursive: true, force: true });
}
