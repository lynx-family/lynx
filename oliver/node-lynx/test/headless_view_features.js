// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');

async function main() {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'node-lynx-mock-'));
  const mockPath = path.join(tmpDir, 'mock_binding.js');
  fs.writeFileSync(
    mockPath,
    `const state = {
      ctorArgs: [],
      frame: { width: 4, height: 4, data: Buffer.from(Array.from({ length: 64 }, (_, i) => i + 1)) },
    };
    class HeadlessLynxViewNative {
      constructor(...args) { state.ctorArgs.push(args); }
      async _loadTemplate() {}
      _updateData() {}
      _updateGlobalProps() {}
      async _invokeCDPFromSDK() { return '{}'; }
      _evaluateScript() {}
      _sendGlobalEvent() {}
      _sendTouchEvent() {}
      _setErrorHandler() {}
      async _waitForFrame() {}
      _forceFrame() {}
      _captureFrame() { return state.frame; }
      _destroy() {}
    }
    module.exports = {
      __state: state, HeadlessLynxViewNative, initGlobalEnv() {},
      LynxEnv: {
        connectDevtools() { return true; }, setAppInfo() {}, setClosePageCallback() {},
        setDevtoolSwitch() {}, setLogLevel() {}, setOpenCardCallback() {},
      },
    };`,
    'utf8'
  );

  const prevOverride = process.env.LYNX_NODE_LYNX_NATIVE_ADDON_PATH;
  process.env.LYNX_NODE_LYNX_NATIVE_ADDON_PATH = mockPath;
  try {
    const {
      HeadlessLynxView,
      LynxTemplateRenderer,
    } = require('../dist/index.js');
    const mock = require(mockPath);

    const resourceFetcher = (_url, _type, cb) => cb(null, Buffer.alloc(0));
    class Base {
      inherited() {}
    }
    class Bridge extends Base {
      constructor() {
        super();
        this.value = 1;
        this.own = () => {};
      }
      get boom() {
        throw new Error('getter must not break construction');
      }
      method() {}
    }
    const nativeModules = { Bridge: new Bridge(), Empty: {}, Invalid: null };

    // 1. Options reach the native constructor from both entry points, and only
    // callable methods are listed.
    const view = new HeadlessLynxView({ resourceFetcher, nativeModules });
    const renderer = new LynxTemplateRenderer({
      resourceFetcher,
      nativeModules,
    });
    assert.strictEqual(mock.__state.ctorArgs.length, 2);
    for (const args of mock.__state.ctorArgs) {
      assert.strictEqual(args[4], resourceFetcher);
      assert.strictEqual(args[8], nativeModules);
      assert.deepStrictEqual(args[10], args[9]);
      assert.deepStrictEqual(args[9], [
        ['Bridge', 'own', 'method', 'inherited'],
      ]);
    }

    const scoped = new LynxTemplateRenderer({
      nativeModules: { M: { read() {} }, B: { read() {} }, Both: { read() {} } },
      modules: { M: { threads: ['mts'] }, B: { threads: ['bts'] } },
    });
    const args = mock.__state.ctorArgs[2];
    assert.deepStrictEqual(args[9], [['B', 'read'], ['Both', 'read']]);
    assert.deepStrictEqual(args[10], [['M', 'read'], ['Both', 'read']]);
    scoped.destroy();
    const noBts = new LynxTemplateRenderer({ nativeModules, enableJSRuntime: false });
    assert.strictEqual(mock.__state.ctorArgs[3][7], false);
    assert.deepStrictEqual(mock.__state.ctorArgs[3][9], []);
    assert.deepStrictEqual(mock.__state.ctorArgs[3][10], mock.__state.ctorArgs[0][9]);
    noBts.destroy();
    for (const threads of [[], ['other'], 'mts', null]) {
      assert.throws(() => new HeadlessLynxView({
        nativeModules, modules: { Bridge: { threads } },
      }), /Module threads/);
    }

    // 2. Invalid input is rejected before reaching native code.
    await assert.rejects(
      () => view.loadTemplateFromUrl('https://example.com/empty'),
      /empty resource/
    );
    assert.throws(() => view.sendGlobalEvent('', []));
    await assert.rejects(() => view.screenshot({ settleMs: -1 }), /settleMs/);

    // 3. captureFrame validates the native frame, with and without a crop.
    const crop = { x: 1, y: 1, width: 2, height: 1 };
    assert.deepStrictEqual(
      Array.from(renderer.captureFrame({ crop }).data),
      [21, 22, 23, 24, 25, 26, 27, 28]
    );
    mock.__state.frame = { width: 4, height: 4, data: Buffer.alloc(16) };
    assert.throws(() => view.captureFrame(), /invalid frame size/);
    assert.throws(() => view.captureFrame({ crop }), /invalid frame size/);

    renderer.destroy();
    view.destroy();
    console.log('headless view features tests passed.');
  } finally {
    if (prevOverride === undefined) {
      delete process.env.LYNX_NODE_LYNX_NATIVE_ADDON_PATH;
    } else {
      process.env.LYNX_NODE_LYNX_NATIVE_ADDON_PATH = prevOverride;
    }
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

main().catch((err) => {
  console.error(err instanceof Error ? err.stack || err.message : String(err));
  process.exit(1);
});
