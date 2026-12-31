// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const { test } = require('node:test');
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const entry = require.resolve(process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js');
const { encodeRgbaPng, HeadlessLynxView, LynxTemplateRenderer } = require(entry);
const encoder = require(process.env.TASM_MODULE || '@lynx-js/tasm');

async function template(marked, src = '') {
  const { buffer } = await encoder.getEncodeMode('wasm')({
    compilerOptions: {
      enableFiberArch: true, useLepusNG: true, targetSdkVersion: '2.8',
      bundleModuleMode: 'ReturnByFunction', qjsCheck: false,
    },
    sourceContent: { dsl: 'tt', appType: 'card', config: { enableFiberArch: true } },
    entryId: 'main',
    css: { cssMap: { 0: [] }, cssSource: { 0: 'empty.css' } },
    lepusCode: { root: `
        function processData(data) { return data; }
        var page, body;
        function renderPage() {
          page = __CreatePage("page", 0);
          body = ${src ? "__CreateImage(0)" : "__CreateView(0)"};
          __SetInlineStyles(body, "width:64px;height:64px;background-color:#ff0000;");
          if (${marked}) __SetAttribute(body, "__lynx_timing_flag", "__lynx_timing_actual_fmp");
          if (${!!src}) __SetAttribute(body, "src", "${src}");
          __AppendElement(page, body);
          __FlushElementTree(page);
        }
        function updatePage(data) {
          if (data.flag) __SetAttribute(body, "__lynx_timing_flag", data.flag);
          if (data.src) __SetAttribute(body, "src", data.src);
          __SetInlineStyles(body, "width:64px;height:64px;background-color:#0000ff;");
          __FlushElementTree(page);
        }
        function removeComponents() {}
        function updateGlobalProps() {}
    ` },
    manifest: { '/app-service.js': '({init:function({tt}){tt.Card({data:{}});}})' },
  });
  return buffer;
}

const options = { width: 64, height: 64, enableJSRuntime: false };
const required = { timingPolicy: 'required', timeoutMs: 1500 };

test('wait policies, cancellation and reload', async t => {
  const view = new HeadlessLynxView(options);
  t.after(() => view.destroy());
  const wait = view.waitForFrame.bind(view);
  await assert.rejects(wait({ timeoutMs: 5 }), { name: 'TimeoutError' });
  await assert.rejects(wait({ signal: AbortSignal.abort() }), { name: 'AbortError' });
  await assert.rejects(wait({ timingFlag: '  ' }), TypeError);

  const plain = await template(false);
  await view.loadTemplate(plain);
  assert.equal(await wait(1500), undefined);
  const fallback = await wait({ settleMs: 30 });
  assert.ok(fallback.reason === 'settled' && !fallback.actualFmpObserved);
  assert.equal((await wait({ timingPolicy: 'ignore', settleMs: 0 })).reason, 'rendered');

  // Simulate a presentation between the deadline check and capture.
  const raw = view.native._frameStatus.bind(view.native);
  const status = flag => JSON.parse(raw(flag));
  Object.defineProperty(view.native, '_frameStatus', { configurable: true,
    value: flag => JSON.stringify({ ...status(flag), frameId: 0 }),
  });
  const missing = await wait({ ...required, timeoutMs: 50 });
  delete view.native._frameStatus;
  assert.ok(!missing.ready && missing.frameId > 0 && missing.reason === 'timeout');
  assert.ok(missing.pending.includes('actualFmp'));

  const cancel = new AbortController();
  const partial = wait({ ...required, signal: cancel.signal });
  const marked = wait(required);
  cancel.abort();
  const aborted = await partial;
  assert.ok(!aborted.ready && aborted.reason === 'aborted' && aborted.pending.includes('actualFmp'));
  assert.equal(aborted.frame.data.readUInt32BE(), 0xff0000ff);
  assert.equal((await wait({ signal: cancel.signal })).reason, 'aborted');
  view.updateData({ flag: '__lynx_timing_actual_fmp' });
  const result = await marked;
  assert.ok(result.reason === 'actualFmp' && result.frameId > fallback.frameId);
  assert.equal(result.frame.data.readUInt32BE(), 0x0000ffff);
  assert.ok((await wait({ timeoutMs: 20, settleMs: 100 })).pending.includes('settle'));
  const before = status('');
  view.updateData({ color: 'blue' });
  assert.ok((await wait(required)).frameId > before.frameId);
  assert.equal(status('').visualId, before.visualId);

  const custom = { timingFlag: 'data_ready', settleMs: 0 };
  const absent = await wait({ ...custom, timeoutMs: 30 });
  assert.ok(absent.actualFmpObserved && absent.pending.includes('timingFlag'));
  assert.ok((await wait({ ...custom, timingPolicy: 'auto' })).ready);
  const watching = wait(custom);
  view.updateData({ flag: custom.timingFlag });
  assert.equal((await watching).reason, 'timingFlag');
  assert.ok((await wait(custom)).timingFlagObserved);

  const superseded = assert.rejects(wait({ ...required, timingFlag: 'missing' }), /superseded/);
  await view.loadTemplate(plain);
  await superseded;
  view.updateData({ color: 'blue' });
  const reset = await wait({ ...custom, timingPolicy: 'ignore' });
  assert.ok(reset.ready && !reset.actualFmpObserved && !reset.timingFlagObserved);
  assert.equal(reset.frame.data.readUInt32BE(), 0x0000ffff);
  const pending = assert.rejects(wait(required), /destroyed/);
  view.destroy();
  await pending;
});

test('renderer and CLI report timing and save partial frames', async t => {
  const cwd = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'ready-'));
  t.after(() => fs.rmSync(cwd, { recursive: true, force: true }));
  const view = new LynxTemplateRenderer({ ...options, height: 'auto' });
  t.after(() => view.destroy());
  const marked = await template(true);
  view.loadTemplate('marked.bundle', marked);
  const result = await view.waitForFrame(required);
  assert.ok(result.ready && result.actualFmpObserved);
  assert.deepEqual(result.layoutSize, { width: 64, height: 64 });
  assert.ok(view.getAllTimingInfo().update_timings.__lynx_timing_actual_fmp.draw_end > 0);

  fs.writeFileSync(path.join(cwd, 'marked.bundle'), marked);
  const render = (...args) => require('node:child_process').spawnSync(process.execPath, [
    path.join(path.dirname(entry), 'cli.js'), 'render', 'marked.bundle', '--no-debug-router', ...args,
  ], { cwd, timeout: 10000, encoding: 'utf8' });
  assert.equal(render('--timing-policy=required', '--timing', 'timing.json').status, 0);
  assert.ok(JSON.parse(fs.readFileSync(path.join(cwd, 'timing.json'))).metrics.lynx_actual_fmp >= 0);
  assert.ok(fs.existsSync(path.join(cwd, 'screenshot.png')));
  const partial = render('--timing-flag=missing', '--settle-ms=0', '--timeout=600', '--output=partial.png');
  assert.equal(partial.status, 1);
  assert.match(partial.stderr, /"reason":"timeout"/);
  assert.ok(fs.existsSync(path.join(cwd, 'partial.png')));
});

test('visible images block even after FMP and recover after a failed source', async t => {
  let finish;
  const view = new HeadlessLynxView({
    ...options, resourceFetcher(url, type, callback) { finish = callback; },
  });
  t.after(() => view.destroy());
  await view.loadTemplate(await template(true, 'https://example.invalid/error.png'));
  await view.waitForFrame();
  const held = await view.waitForFrame({ ...required, timeoutMs: 100 });
  assert.ok(held.reason === 'timeout' && held.actualFmpObserved);
  assert.ok(held.pending.some(key => key.startsWith('image#')));
  const failed = view.waitForFrame(required);
  finish(new Error('image unavailable'));
  const error = await failed;
  assert.ok(!error.ready && error.reason === 'resourceError');
  assert.match(error.failed[0], /^image#/);
  view.updateData({ src: 'https://example.invalid/retry.png' });
  const retry = await view.waitForFrame({ ...required, timeoutMs: 100 });
  assert.ok(retry.reason === 'timeout' && !retry.failed.length);
  const ready = view.waitForFrame(required);
  finish(null, encodeRgbaPng(1, 1, Buffer.from([0, 255, 0, 255])));
  const result = await ready;
  assert.ok(result.ready);
  assert.equal(result.frame.data.readUInt32BE(), 0x00ff00ff);
});
