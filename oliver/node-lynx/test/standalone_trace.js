// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('node:assert/strict');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

// Use a free loopback port so a DebugRouter started by the renderer itself
// cannot go unnoticed just because the public CDP method rejects a call.
async function bindAndRelease(port) {
  const server = net.createServer();
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(port, '127.0.0.1', resolve);
  });
  const bound = server.address().port;
  await new Promise((resolve) => server.close(resolve));
  return bound;
}

function testTraceCli(dir, template) {
  const cli = path.join(
    path.dirname(require.resolve(process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js')),
    'cli.js'
  );
  const bundle = path.join(dir, 'test.bundle');
  const trace = path.join(dir, 'traces', 'render.pftrace');
  const png = path.join(dir, 'render.png');
  fs.writeFileSync(bundle, template);
  const result = spawnSync(process.execPath, [
    cli, 'render', bundle, '--no-debug-router', '--trace', trace, '--output', png,
  ], { encoding: 'utf8', timeout: 60000 });
  assert.equal(result.status, 0, result.stderr || String(result.error));
  assert.ok(fs.readFileSync(png).subarray(1, 4).equals(Buffer.from('PNG')));
  const data = fs.readFileSync(trace);
  for (const event of ['TRACE_BEGIN', 'LynxEngine::LoadTemplate', 'TRACE_END']) {
    assert.ok(data.includes(event), 'Missing CLI trace event ' + event);
  }
}

async function run(mode) {
  const port = await bindAndRelease(0);
  process.env.LYNX_DEBUG_ROUTER_PORT = String(port);
  const { HeadlessLynxView, LynxEnv, fetchBuffer } = require(
    process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js'
  );
  const debug = mode === 'debug' || mode === 'both';
  const trace = mode === 'trace' || mode === 'both';
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'node-lynx-trace-'));
  try {
    if (mode === 'debug' || mode === 'trace') {
      LynxEnv.setAppInfo(['App'], ['Preview']);
      await bindAndRelease(port);
    }
    if (mode === 'both') {
      assert.equal(LynxEnv.connectDevtools('invalid'), false);
      LynxEnv.clearOpenCardCallback();
      LynxEnv.clearClosePageCallback();
      await bindAndRelease(port);
    }
    if (mode === 'default') LynxEnv.init();
    if (mode === 'trace') LynxEnv.init({ enableTrace: true });
    if (mode === 'debug') LynxEnv.init({ enableDevtool: true });
    if (mode === 'both') LynxEnv.init({ enableDevtool: true, enableTrace: true });
    if (mode !== 'implicit') LynxEnv.setAppInfo(['App'], ['Test']);

    const filePath = path.join(dir, 'render.pftrace');
    if (!trace) {
      await assert.rejects(LynxEnv.startTrace({ filePath }), /enableTrace/);
      assert.equal(fs.existsSync(filePath), false);
    } else {
      await assert.rejects(LynxEnv.stopTrace(), /No active trace/);
      await assert.rejects(LynxEnv.startTrace({ filePath: '' }), /filePath/);
      await assert.rejects(LynxEnv.startTrace({ filePath: dir }), /Failed to start/);
    }

    const { getHelloWorldTemplateUrl } = require('./helpers/remote-templates.js');
    const template = await fetchBuffer(getHelloWorldTemplateUrl());
    if (mode === 'trace') testTraceCli(dir, template);
    for (let i = 0; i < (trace ? 2 : 1); ++i) {
      if (trace) {
        await LynxEnv.startTrace({ filePath });
        await assert.rejects(LynxEnv.startTrace({ filePath }), /already running/);
      }
      const view = new HeadlessLynxView({});
      try {
        if (mode === 'implicit') {
          assert.throws(() => LynxEnv.init({ enableDevtool: true }), /enableDevtool/);
        }
        await view.loadTemplate(template, { url: 'example' });
        const response = view.invokeCDPFromSDK(
          JSON.stringify({ id: 1, method: 'Lynx.getVersion' })
        );
        if (debug) {
          assert.ok(JSON.parse(await response).result);
        } else {
          await assert.rejects(response, /DevTools are disabled/);
          assert.equal(LynxEnv.connectDevtools('invalid'), false);
          await bindAndRelease(port);
        }
      } finally {
        view.destroy();
        if (trace) await LynxEnv.stopTrace();
      }
      if (trace) {
        const data = fs.readFileSync(filePath);
        for (const event of ['TRACE_BEGIN', 'LynxEngine::LoadTemplate', 'TRACE_END']) {
          assert.ok(data.includes(event), 'Missing trace event ' + event);
        }
        fs.unlinkSync(filePath);
      }
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

if (process.argv[2]) {
  run(process.argv[2]).catch((error) => {
    console.error(error);
    process.exitCode = 1;
  });
} else {
  // DevTools startup is process-wide. Test each combination in a fresh process.
  for (const mode of ['implicit', 'default', 'trace', 'debug', 'both']) {
    const child = spawnSync(process.execPath, [__filename, mode], {
      stdio: 'inherit', timeout: 60000,
    });
    assert.equal(child.status, 0, mode + ': ' + (child.error || child.signal));
    console.log('Trace mode passed: ' + mode);
  }
}
