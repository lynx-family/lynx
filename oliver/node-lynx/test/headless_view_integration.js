// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('assert');
const { findNode, invokeCDPFromSDK, nodeLocalName } = require('./helpers/dom');

const BASE_URL = 'https://node-lynx.test';
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function makeOffsetUint8(payload) {
  const buf = Buffer.concat([Buffer.from([0xaa, 0xbb]), payload, Buffer.from([0xcc])]);
  return new Uint8Array(buf.buffer, buf.byteOffset + 2, payload.length);
}

function makeInvalidValue(kind) {
  if (kind === 'circular') {
    const obj = { a: 1 };
    obj.self = obj;
    return obj;
  }
  return { get boom() { throw new Error(`${kind}-boom`); } };
}

async function waitUntil(predicate, label, timeoutMs = 10000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const value = predicate();
    if (value) return value;
    await delay(20);
  }
  throw new Error(`timed out waiting for ${label}`);
}

async function testAutoSize(HeadlessLynxView, template, url, options) {
  const { width, height, maxWidth, maxHeight, devicePixelRatio } = options;
  const view = new HeadlessLynxView(options);
  const pixels = (dimension, content) =>
    Math.max(1, (dimension === 'auto' ? content : dimension) * devicePixelRatio);
  async function checkSize(contentWidth, contentHeight) {
    const expected = [
      pixels(width, Math.min(contentWidth, maxWidth ?? Infinity)),
      pixels(height, Math.min(contentHeight, maxHeight ?? Infinity)),
    ];
    const png = await view.screenshot({ settleMs: 0 });
    assert.deepStrictEqual([png.readUInt32BE(16), png.readUInt32BE(20)], expected);
    const frame = view.captureFrame();
    assert.deepStrictEqual([frame.width, frame.height], expected);
    assert.strictEqual(frame.data.length, frame.width * frame.height * 4);
    return frame;
  }
  try {
    try {
      await view.loadTemplate(template, { url });
      await view.waitForFrame();
    } catch (error) {
      if (width !== 'auto' || !/no intrinsic width/.test(error.message)) throw error;
      await assert.rejects(() => view.screenshot(), /set a numeric width/);
    }
    await invokeCDPFromSDK(view, 'DOM.enable', { useCompression: false });
    const { root } = await invokeCDPFromSDK(view, 'DOM.getDocument', { depth: -1 });
    const page = findNode(root, (node) => nodeLocalName(node) === 'page', 'missing page');
    const setStyle = (node, style) => invokeCDPFromSDK(view, 'DOM.setAttributesAsText', {
      nodeId: node.nodeId, name: 'style', text: `style="${style}"`,
    });
    const [content, ...siblings] = page.children;
    for (const sibling of siblings) await setStyle(sibling, 'display: none;');
    for (const child of content.children || []) await setStyle(child, 'display: none;');
    // The Hello World background is a rotated, rounded view with an inset
    // shadow. Make the test rectangle fill its corners on both templates.
    const rectangle = 'position: relative; top: 0; left: 0; margin: 0; padding: 0; ' +
      'flex-shrink: 0; transform: none; border-radius: 0; box-shadow: none; ' +
      'background-image: none;';
    const setRectangle = (contentWidth, contentHeight, color = '#19ab23') => {
      const cssWidth = width === 'auto' ? `${contentWidth}px` : '100%';
      const cssHeight = height === 'auto' ? `${contentHeight}px` : '100%';
      return setStyle(
        content,
        `${rectangle} width: ${cssWidth}; height: ${cssHeight}; background-color: ${color};`
      );
    };
    for (const [contentWidth, contentHeight] of [[502, 510], [122, 128]]) {
      await setRectangle(contentWidth, contentHeight);
      const frame = await checkSize(contentWidth, contentHeight);
      assert.deepStrictEqual([...frame.data.subarray(-4)], [25, 171, 35, 255]);
    }
    // The last submitted frame stays readable during a same-size repaint.
    // Once the wait completes, even the bottom-right pixel must be blue.
    await setRectangle(122, 128, '#0000ff');
    const repaint = view.waitForFrame();
    const submitted = view.captureFrame();
    assert.deepStrictEqual(
      [submitted.width, submitted.height],
      [pixels(width, 122), pixels(height, 128)]
    );
    await repaint;
    const updated = view.captureFrame();
    assert.deepStrictEqual([...updated.data.subarray(-4)], [0, 0, 255, 255]);

    // Issue the second change without waiting for the first presentation.
    // A late red frame must not satisfy the wait for green.
    await setRectangle(122, 128, '#ff0000');
    const red = view.waitForFrame();
    await setRectangle(122, 128, '#19ab23');
    const green = view.waitForFrame();
    await Promise.all([red, green]);
    assert.deepStrictEqual([...view.captureFrame().data.subarray(-4)], [25, 171, 35, 255]);

    await setRectangle(200000, 50000);
    if (maxWidth && maxHeight) {
      await checkSize(200000, 50000);
    } else {
      await assert.rejects(() => view.screenshot({ settleMs: 0 }), /33,554,432/);
    }
    await setStyle(content, 'display: none;');
    await checkSize(0, 0);
  } finally {
    view.destroy();
  }
}

async function runHeadlessViewIntegrationTests(pkg, templateUrl) {
  const { HeadlessLynxView, LynxEnv, LynxResourceType, fetchBuffer } = pkg;
  const unhandled = [];
  const onUnhandled = (reason) => unhandled.push(reason);
  process.on('unhandledRejection', onUnhandled);

  let view;
  try {
    LynxEnv.init({ enableDevtool: true });
    LynxEnv.setAppInfo(['App', 'AppVersion'], ['LynxPlayground', '0.0.2']);
    const templateBuf = await fetchBuffer(templateUrl);
    assert(Buffer.isBuffer(templateBuf) && templateBuf.length > 0);
    for (const options of [
      { width: 390, height: 'auto', devicePixelRatio: 2 },
      { width: 'auto', height: 240, devicePixelRatio: 1 },
      { width: 'auto', height: 'auto', devicePixelRatio: 1.5 },
      { width: 'auto', height: 'auto', maxWidth: 300, maxHeight: 200, devicePixelRatio: 2 },
    ]) {
      await testAutoSize(HeadlessLynxView, templateBuf, templateUrl, options);
    }

    const errors = [];
    const events = [];
    const results = new Map();
    const fetched = [];
    const virtualTemplateUrl = `${BASE_URL}/app/main.lynx.bundle`;
    const routes = {
      [virtualTemplateUrl]: [null, makeOffsetUint8(templateBuf)],
      [`${BASE_URL}/sub/buf.js`]: [null, Buffer.from("globalThis.__customFetched = 'from-buf';")],
      [`${BASE_URL}/sub/u8.js`]: [null, makeOffsetUint8(Buffer.from('from-u8'))],
      [`${BASE_URL}/sub/ab.js`]: [null, Uint8Array.from(Buffer.from('from-ab')).buffer],
      [`${BASE_URL}/sub/empty.js`]: [null, Buffer.alloc(0)],
      [`${BASE_URL}/sub/err.js`]: [new Error('custom-fetch-denied'), null],
    };

    let evalSeq = 0;
    let destroyMs = -1;

    const evalInBts = async (name, body) => {
      const id = `${name}-${++evalSeq}`;
      view.evaluateScript(
        `node-lynx://integration/${id}.js`,
        `(function () {
          var app = multiApps[currentAppId];
          try {
            var res = (function (NativeModules, GlobalEventEmitter, nativeApp) { ${body} })(
              app.NativeModules, app.GlobalEventEmitter, app.nativeApp);
            app.NativeModules.Bridge.done(${JSON.stringify(id)}, true, res === undefined ? null : res);
          } catch (err) {
            app.NativeModules.Bridge.done(${JSON.stringify(id)}, false, err && err.stack ? String(err) + '\\n' + err.stack : String(err));
          }
        })();`
      );
      const entry = await waitUntil(() => results.get(id), `BTS ${id}`, 15000);
      results.delete(id);
      if (!entry.ok) throw new Error(`BTS (${id}): ${entry.value}`);
      return entry.value;
    };

    const Bridge = {
      done: (id, ok, value) => { results.set(id, { ok, value }); },
      emit: (name, args) => { events.push({ name, args }); },
      ping: (tag) => `pong:${tag}`,
      echoPayload() {
        return {
          str: 'hello', num: 42.5, flag: true, nil: null, undef: undefined,
          big: 9007199254740993n, nested: { list: [1, 'two', false] },
          buf: Buffer.from([0x00, 0x7f, 0x80, 0xff]),
          u8: makeOffsetUint8(Buffer.from([10, 20, 30])),
          ab: Uint8Array.from([5, 6, 7]).buffer,
          empty: Buffer.alloc(0),
        };
      },
      echoBinary(buf) {
        assert(Buffer.isBuffer(buf), `expected Buffer, got ${Object.prototype.toString.call(buf)}`);
        return buf;
      },
      syncFail(kind) {
        if (kind === 'throw') throw new Error('sync-js-boom');
        return makeInvalidValue(kind);
      },
      asyncOk(label, callback) {
        setTimeout(() => callback({ label, bin: Buffer.from([7, 8, 9]) }), 15);
      },
      asyncBad(kind, callback) {
        setTimeout(() => callback(makeInvalidValue(kind)), 10);
      },
      async rejectPromise(message, waitMs) {
        await delay(waitMs);
        throw new Error(message);
      },
      destroyInFlight() {
        const startedAt = Date.now();
        view.destroy();
        destroyMs = Date.now() - startedAt;
      },
    };

    view = new HeadlessLynxView({
      width: 390, height: 844, devicePixelRatio: 2, timeoutMs: 30000,
      nativeModules: { Bridge },
      resourceFetcher(url, type, callback) {
        fetched.push({ url, type });
        const [fetchError, data] = routes[url] || [new Error(`unexpected url: ${url}`), null];
        callback(fetchError, data);
      },
      onErrorOccurred: (_level, code, message) => errors.push({ code, message }),
    });

    await view.loadTemplateFromUrl(virtualTemplateUrl);
    await view.waitForFrame();
    assert.strictEqual(fetched.find((item) => item.url === virtualTemplateUrl)?.type, LynxResourceType.Template);

    // 1. Sync values, binaries + round-trip echo, custom resourceFetcher, GlobalEventEmitter
    const happy = await evalInBts('happy-path', `
      var toBytes = function (val) {
        if (!(val instanceof ArrayBuffer)) throw new Error('expected ArrayBuffer');
        return Array.from(new Uint8Array(val));
      };
      GlobalEventEmitter.addListener('onTestEvent', function () {
        NativeModules.Bridge.emit('onTestEvent', Array.prototype.slice.call(arguments));
      });
      var payload = NativeModules.Bridge.echoPayload();
      nativeApp.loadScript('${BASE_URL}/sub/buf.js', '__Card__', { timeout: 5000 });
      return {
        vals: [payload.str, payload.num, payload.flag, payload.nil === null, payload.undef === undefined, String(payload.big), payload.nested.list[1]],
        bins: [
          toBytes(payload.buf), toBytes(payload.u8), toBytes(payload.ab), toBytes(payload.empty),
          toBytes(NativeModules.Bridge.echoBinary(new Uint8Array([0xde, 0xad, 0xbe, 0xef]).buffer)),
          toBytes(NativeModules.Bridge.echoBinary(new ArrayBuffer(0))),
        ],
        fetch: [
          globalThis.__customFetched, nativeApp.readScript('${BASE_URL}/sub/u8.js'),
          nativeApp.readScript('${BASE_URL}/sub/ab.js'), nativeApp.readScript('${BASE_URL}/sub/empty.js'),
        ],
      };
    `);
    assert.deepStrictEqual(happy, {
      vals: ['hello', 42.5, true, true, true, '9007199254740993', 'two'],
      bins: [[0, 127, 128, 255], [10, 20, 30], [5, 6, 7], [], [0xde, 0xad, 0xbe, 0xef], []],
      fetch: ['from-buf', 'from-u8', 'from-ab', ''],
    });

    // 2. sendGlobalEvent + resourceFetcher error path
    view.sendGlobalEvent('onTestEvent', [{ theme: 'dark' }, 42]);
    const globalEvent = await waitUntil(() => events.find((e) => e.name === 'onTestEvent'), 'global event');
    assert.deepStrictEqual(globalEvent.args, [{ theme: 'dark' }, 42]);
    assert.deepStrictEqual(errors, []);
    const fetchErr = await evalInBts(
      'fetch-err',
      `try { return { isUndefined: nativeApp.readScript('${BASE_URL}/sub/err.js') === undefined }; } catch (e) { return { error: String(e && e.message || e) }; }`
    );
    if ('error' in fetchErr) {
      assert.match(fetchErr.error, /custom-fetch-denied/);
    } else {
      assert.strictEqual(fetchErr.isUndefined, true);
    }
    await waitUntil(() => errors.find((err) => err.message.includes('custom-fetch-denied')), 'fetch error');
    for (const url of Object.keys(routes).filter((key) => key !== virtualTemplateUrl)) {
      assert.strictEqual(fetched.find((item) => item.url === url)?.type, LynxResourceType.ExternalJSSource);
    }

    // 3. captureFrame: full frame, cropped pixel match, invalid crop rejection
    await view.flushFrame(100);
    const full = view.captureFrame();
    assert.strictEqual(full.width, 780);
    assert.strictEqual(full.height, 1688);
    assert(Buffer.isBuffer(full.data) && full.data.length === 780 * 1688 * 4 && full.data.some(Boolean));
    const crop = { x: 12, y: 24, width: 64, height: 48 };
    const cropped = view.captureFrame({ crop });
    assert.strictEqual(cropped.width, crop.width);
    assert.strictEqual(cropped.height, crop.height);
    for (let row = 0; row < crop.height; row += 1) {
      const srcOffset = (crop.y + row) * full.width * 4 + crop.x * 4;
      const dstOffset = row * crop.width * 4;
      assert(cropped.data.subarray(dstOffset, dstOffset + crop.width * 4).equals(full.data.subarray(srcOffset, srcOffset + crop.width * 4)));
    }
    assert.throws(() => view.captureFrame({ crop: { x: 775, y: 0, width: 10, height: 10 } }), /invalid crop rect/);

    // 4. Sync errors (JS throw, throwing getter, circular ref) + recovery
    for (const [kind, pattern] of [['throw', /sync-js-boom/], ['getter', /getter-boom/], ['circular', /circular|cycle/i]]) {
      errors.length = 0;
      const syncErr = await evalInBts(
        `sync-${kind}`,
        `try { return { isUndefined: NativeModules.Bridge.syncFail(${JSON.stringify(kind)}) === undefined }; } catch (e) { return { error: String(e && e.message || e) }; }`
      );
      if ('error' in syncErr) {
        assert.match(syncErr.error, pattern);
      } else {
        assert.strictEqual(syncErr.isUndefined, true);
        await waitUntil(() => errors.find((err) => pattern.test(err.message)), `sync ${kind}`);
      }
    }
    assert.strictEqual(await evalInBts('recover', "return NativeModules.Bridge.ping('ok');"), 'pong:ok');

    // 5. Async callback (normal + 90107 conversion errors) & rejected Promise (99900)
    await evalInBts(
      'async-ok',
      "NativeModules.Bridge.asyncOk('async-ok', function (p) { NativeModules.Bridge.emit('asyncOk', [p.label, p.bin instanceof ArrayBuffer, Array.from(new Uint8Array(p.bin))]); });"
    );
    const asyncEvent = await waitUntil(() => events.find((e) => e.name === 'asyncOk'), 'asyncOk');
    assert.deepStrictEqual(asyncEvent.args, ['async-ok', true, [7, 8, 9]]);
    for (const [kind, pattern] of [['circular', /circular|cycle/i], ['cb-getter', /cb-getter-boom/]]) {
      errors.length = 0;
      await evalInBts(`async-bad-${kind}`, `NativeModules.Bridge.asyncBad(${JSON.stringify(kind)}, function () {});`);
      await waitUntil(
        () => errors.find((err) => err.code === 90107 && err.message.includes('NativeModule: Bridge.asyncBad:') && pattern.test(err.message)),
        `asyncBad ${kind}`
      );
    }
    errors.length = 0;
    assert.strictEqual(await evalInBts('reject-promise', "return NativeModules.Bridge.rejectPromise('async-promise-rejected', 10) === undefined;"), true);
    await waitUntil(() => errors.find((err) => err.code === 99900 && err.message.includes('async-promise-rejected')), 'rejected promise');

    // 6. Repeated synchronous calls on the initial runtime.
    const count = await evalInBts('sync-loop', `
      for (var i = 0; i < 100; i++) {
        if (NativeModules.Bridge.ping(i) !== 'pong:' + i) break;
      }
      return i;
    `);
    assert.strictEqual(count, 100);

    // 7. Destroy wakes in-flight nativeModule call (< 5s) & post-destroy stale Promise rejection is swallowed
    view.evaluateScript(
      'node-lynx://integration/destroy.js',
      "var bridge = multiApps[currentAppId].NativeModules.Bridge; bridge.rejectPromise('post-destroy-reject', 50); bridge.destroyInFlight();"
    );
    await waitUntil(() => destroyMs >= 0, 'destroyInFlight');
    await delay(120);
    assert(destroyMs < 5000, `destroy took ${destroyMs}ms`);
    assert.strictEqual(unhandled.length, 0, `unexpected unhandledRejection: ${unhandled.join('; ')}`);
    console.log('headless view real-addon integration tests passed.');
  } finally {
    view?.destroy();
    process.off('unhandledRejection', onUnhandled);
  }
}

if (require.main === module) {
  const pkg = require('../dist/index.js');
  const { getHelloWorldTemplateUrl } = require('./helpers/remote-templates.js');
  runHeadlessViewIntegrationTests(pkg, getHelloWorldTemplateUrl()).catch((error) => {
    console.error(error instanceof Error ? error.stack || error.message : String(error));
    process.exit(1);
  });
}

module.exports = { runHeadlessViewIntegrationTests };
