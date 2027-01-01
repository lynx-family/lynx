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
      forcedFrames: 0,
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
      _forceFrame() { state.forcedFrames++; }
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
      width: 'auto',
      height: 'auto',
      maxWidth: 500,
      maxHeight: 300,
    });
    assert.strictEqual(mock.__state.ctorArgs.length, 2);
    assert.deepStrictEqual(mock.__state.ctorArgs[0].slice(1, 3), [390, 844]);
    assert.deepStrictEqual(mock.__state.ctorArgs[1].slice(1, 3), ['auto', 'auto']);
    assert.deepStrictEqual(mock.__state.ctorArgs[1].slice(11), [500, 300, false]);
    await renderer.screenshot({ settleMs: 0 });
    assert.strictEqual(mock.__state.forcedFrames, 0);
    await view.screenshot({ settleMs: 0 });
    assert.strictEqual(mock.__state.forcedFrames, 1);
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

    // A bounded initial surface can fit even when the reference screen cannot.
    const tall = { width: 'auto', height: 6000, devicePixelRatio: 4 };
    new HeadlessLynxView({ ...tall, maxWidth: 200 }).destroy();
    assert.throws(() => new HeadlessLynxView({ ...tall, maxWidth: 380 }), /initial screen/);

    // 2. Invalid input is rejected before reaching native code.
    const constructorCalls = mock.__state.ctorArgs.length;
    assert.throws(() => new HeadlessLynxView({ width: '100%' }), /width/);
    assert.throws(() => new HeadlessLynxView({ height: Infinity }), /height/);
    assert.throws(() => new HeadlessLynxView({ devicePixelRatio: 'auto' }), /devicePixelRatio/);
    assert.throws(() => new HeadlessLynxView({ width: 320, maxWidth: 200 }), /maxWidth/);
    assert.throws(() => new LynxTemplateRenderer({ maxHeight: 480 }), /maxHeight/);
    assert.throws(() => new HeadlessLynxView({ width: 'auto', height: 1e10 }), /initial screen/);
    for (const limit of [0, -1, NaN, Infinity, '100%']) {
      assert.throws(() => new HeadlessLynxView({ width: 'auto', maxWidth: limit }), /maxWidth/);
      assert.throws(() => new HeadlessLynxView({ height: 'auto', maxHeight: limit }), /maxHeight/);
    }
    assert.strictEqual(mock.__state.ctorArgs.length, constructorCalls);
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
    // Plain screenshots must honor captureFrame overrides.
    class CroppedView extends HeadlessLynxView {
      captureFrame() { return super.captureFrame({ crop }); }
    }
    const cropped = new CroppedView({ width: 4, height: 4, devicePixelRatio: 1 });
    const png = await cropped.screenshot({ settleMs: 0 });
    assert.deepStrictEqual([png.readUInt32BE(16), png.readUInt32BE(20)], [2, 1]);
    cropped.destroy();

    mock.__state.frame = { width: 4, height: 4, data: Buffer.alloc(16) };
    assert.throws(() => view.captureFrame(), /invalid frame size/);
    assert.throws(() => view.captureFrame({ crop }), /invalid frame size/);

    renderer.destroy();
    view.destroy();

    assert.throws(() => new HeadlessLynxView({ enableCanvas: true }), /does not support Canvas/);
    mock.supportsCanvas = true;
    new HeadlessLynxView().destroy();
    assert.strictEqual(mock.__state.ctorArgs.at(-1)[13], true);
    new HeadlessLynxView({ enableJSRuntime: false }).destroy();
    assert.strictEqual(mock.__state.ctorArgs.at(-1)[13], false);
    new LynxTemplateRenderer({ enableCanvas: false }).destroy();
    assert.strictEqual(mock.__state.ctorArgs.at(-1)[13], false);
    assert.throws(() => new HeadlessLynxView({ enableCanvas: 'false' }), /must be a boolean/);
    assert.throws(() => new HeadlessLynxView({
      enableCanvas: true, enableJSRuntime: false,
    }), /requires enableJSRuntime/);
    assert.throws(() => new HeadlessLynxView({
      enableCanvas: true, nativeModules: { CanvasNativeModule: {} },
    }), /CanvasNativeModule is reserved/);
    const canvas = new LynxTemplateRenderer();
    assert.strictEqual(mock.__state.ctorArgs.at(-1)[13], true);
    canvas.destroy();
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
