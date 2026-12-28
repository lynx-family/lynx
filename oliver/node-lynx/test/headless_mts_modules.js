// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('node:assert/strict');
const { setTimeout: delay } = require('node:timers/promises');
const { HeadlessLynxView, LynxEnv } = require(
  process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js'
);

// Encode the fixture with the same template format as the addon.
async function encode(encoder) {
  const { buffer } = await encoder.getEncodeMode('wasm')({
    compilerOptions: {
      enableFiberArch: true, useLepusNG: true, targetSdkVersion: '2.8',
      bundleModuleMode: 'ReturnByFunction', qjsCheck: false,
    },
    sourceContent: { dsl: 'tt', appType: 'card', config: { enableFiberArch: true } },
    entryId: 'main',
    css: { cssMap: { 0: [] }, cssSource: { 0: 'empty.css' } },
    lepusCode: {
      root: `
        function processData(data) { return data; }
        function renderPage() {
          const page = __CreatePage("page", 0);
          __AppendElement(page, __CreateView(0));
          __FlushElementTree(page);
          const host = lynx.module("Host");
          const main = lynx.module("Main");
          host.invoke("record", "mts", [lynx.module("Background") == null,
            host.invoke("echo", { data: [1, false, null, "snowman-\u2603"] })]);
          const order = [];
          const direct = main.invoke("both", value => order.push(value));
          order.push(direct);
          const status = main.invoke("later", value => {
            order.push(value);
            host.invoke("record", "order", order);
          });
          order.push(status);
          const pending = main.invoke("retain", value => host.invoke("record", "retained", value));
          host.invoke("record", "sync", {
            values: [host.invoke("echo", false), host.invoke("echo", 0), host.invoke("echo", "")],
            isNull: host.invoke("echo", null) === null,
            isUndefined: host.invoke("noResult") === undefined,
            promiseIsUndefined: pending === undefined,
          });
        }
        function updatePage() {}
        function removeComponents() {}
        function updateGlobalProps() {}
      `,
    },
    manifest: {
      '/app-service.js': `({ init: function({ tt }) {
        tt.Card({ data: {} });
        const m = tt.NativeModules;
        m.Host.record("bts", [m.Main == null, m.Background.read(), m.Host.echo(42)]);
      } })`,
    },
  });
  return buffer;
}

async function testView(buffer, enableJSRuntime) {
  const replies = new Map();
  const retained = [];
  const errors = [];
  class Host {
    constructor() { this.replies = replies; }
    record(key, value) { this.replies.set(key, value); }
    echo(value) { return value; }
    noResult() {}
  }
  const view = new HeadlessLynxView({
    enableJSRuntime,
    nativeModules: {
      Host: new Host(),
      Main: {
        both(done) {
          done('inline');
          done('duplicate');
          return 'direct';
        },
        later(done) {
          setTimeout(() => done('later'), 10);
          return 'scheduled';
        },
        retain(done) {
          retained.push(done);
          return Promise.resolve('ignored');
        },
      },
      Background: { read() { return 'background'; } },
    },
    modules: {
      Main: { threads: ['mts'] },
      Background: { threads: ['bts'] },
    },
    onErrorOccurred: (_level, _code, message) => errors.push(message),
  });
  try {
    await view.loadTemplate(buffer, { url: 'https://node-lynx.test/modules.bundle' });
    for (let pass = 0; pass < 2; pass++) {
      if (pass) {
        replies.clear();
        const reload = await view.invokeCDPFromSDK(JSON.stringify({ id: 1, method: 'Page.reload' }));
        assert.equal(JSON.parse(reload).error, undefined);
      }
      for (let i = 0; i < 250 && (!replies.has('order') ||
          (enableJSRuntime && !replies.has('bts'))); i++) await delay(20);
      assert.deepEqual(errors, []);
      assert.deepEqual(replies.get('mts'), [true, { data: [1, false, null, 'snowman-\u2603'] }]);
      assert.deepEqual(replies.get('sync'), {
        values: [false, 0, ''],
        isNull: true,
        isUndefined: true,
        promiseIsUndefined: true,
      });
      assert.equal(replies.has('retained'), false);
      assert.deepEqual(replies.get('order'), ['inline', 'direct', 'scheduled', 'later']);
      assert.deepEqual(replies.get('bts'), enableJSRuntime ? [true, 'background', 42] : undefined);
      assert.equal(retained.length, pass + 1);
      if (pass) {
        retained[0]('stale');
        assert.equal(replies.has('retained'), false);
        retained[1]('fresh');
        assert.equal(replies.get('retained'), 'fresh');
      }
    }
  } finally {
    view.destroy();
  }
}

async function testDestroyDuringInvoke(buffer) {
  let calls = 0;
  const view = new HeadlessLynxView({
    enableJSRuntime: false,
    nativeModules: {
      Host: {
        echo() { calls++; view.destroy(); },
        record() { calls++; },
        noResult() { calls++; },
      },
      Main: { both() {}, later() {}, retain() {} },
    },
  });
  try {
    await view.loadTemplate(buffer).catch(error => assert.match(error.message, /destroyed/));
    await delay(20);
    assert.equal(calls, 1);
    assert.throws(() => view.captureFrame(), /destroyed/);
  } finally {
    view.destroy();
  }
}

async function main() {
  LynxEnv.init({ enableDevtool: true });
  const buffer = await encode(require(process.env.TASM_MODULE || '@lynx-js/tasm'));
  await testView(buffer, true);
  await testView(buffer, false);
  await testDestroyDuringInvoke(buffer);
  console.log('Headless MTS native module tests passed.');
}

main().catch(error => {
  console.error(error);
  process.exitCode = 1;
});
