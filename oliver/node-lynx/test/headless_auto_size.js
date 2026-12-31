// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('node:assert/strict');
const { HeadlessLynxView, LynxTemplateRenderer } = require(
  process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js'
);
const encoder = require(process.env.TASM_MODULE || '@lynx-js/tasm');

async function encode(height, wrap = false) {
  const pageStyle = wrap ? 'display:flex;flex-direction:row;flex-wrap:wrap;' : '';
  const widthStyle = wrap ? 'width:160px;' : '';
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
        let page, body;
        function renderPage() {
          page = __CreatePage("page", 0);
          __SetInlineStyles(page, "${pageStyle}");
          body = __CreateView(0);
          const footer = __CreateView(0);
          __SetInlineStyles(body, "${widthStyle}height:${height - 37}px;flex-shrink:0;background-color:#ff0000;");
          __SetInlineStyles(footer, "${widthStyle}height:37px;flex-shrink:0;background-color:#00ff00;");
          __AppendElement(page, body);
          __AppendElement(page, footer);
          __FlushElementTree(page);
          lynx.module("Stats").invoke("render");
        }
        function updatePage(data) {
          __SetInlineStyles(body, "height:" + data.height + "px;flex-shrink:0;background-color:" + data.color + ";");
          __FlushElementTree(page);
        }
        function removeComponents() {}
        function updateGlobalProps() {}
      `,
    },
    manifest: { '/app-service.js': '({init:function({tt}){tt.Card({data:{}});}})' },
  });
  return buffer;
}

async function check(View, contentHeight, options, expected, dpr) {
  const template = await encode(contentHeight);
  const width = options.width ?? 320;
  let renders = 0;
  const view = new View({
    width,
    ...options,
    devicePixelRatio: dpr,
    enableJSRuntime: false,
    nativeModules: { Stats: { render() { renders++; } } },
  });
  try {
    if (View === HeadlessLynxView) await view.loadTemplate(template);
    else view.loadTemplate('height.bundle', template);
    await view.waitForFrame();
    const frame = view.captureFrame();
    assert.deepEqual([frame.width, frame.height], [width * dpr, expected * dpr]);
    const bottom = expected === contentHeight ? [0, 255, 0, 255] : [255, 0, 0, 255];
    assert.deepEqual([...frame.data.subarray(-4)], bottom);
    const result = await view.screenshot({ withMetadata: true, settleMs: 0 });
    assert.deepEqual(result.layoutSize, { width, height: expected });
    assert.equal(result.devicePixelRatio, dpr);
    assert.equal(result.width, frame.width);
    assert.equal(result.height, frame.height);
    assert.equal(result.data.readUInt32BE(16), result.width);
    assert.equal(result.data.readUInt32BE(20), result.height);
    assert.ok(Buffer.isBuffer(await view.screenshot({ settleMs: 0 })));
    if (options.height === 'auto' && options.maxHeight === undefined) {
      // Updating the content must invalidate a cached frame even when the
      // layout size is unchanged. No timer or second template load is needed.
      for (const [height, color] of [[48, '#0000ff'], [48, '#ff0000'], [907, '#0000ff']]) {
        view.updateData({ height, color });
        assert.throws(() => view.captureFrame(), /no frame has been rendered/);
        await view.waitForFrame();
        const next = view.captureFrame();
        assert.equal(next.height, (height + 37) * dpr);
        assert.equal(next.data.readUIntBE(0, 3), parseInt(color.slice(1), 16));
        assert.deepEqual([...next.data.subarray(-4)], [0, 255, 0, 255]);
      }
    }
    assert.equal(renders, 1);
  } finally {
    view.destroy();
  }
}

async function checkWrapping() {
  // Two 160px items must wrap when measured at 250px. Cropping a 320px
  // surface would leave the height at 60px and lose the second row.
  const template = await encode(97, true);
  for (const [maxWidth, width, height] of [[undefined, 320, 60], [400, 320, 60], [250, 250, 97]]) {
    const view = new HeadlessLynxView({
      width: 'auto', height: 'auto', maxWidth, devicePixelRatio: 2,
      enableJSRuntime: false, nativeModules: { Stats: { render() {} } },
    });
    try {
      await view.loadTemplate(template);
      const result = await view.screenshot({ withMetadata: true, settleMs: 0 });
      assert.deepEqual(result.layoutSize, { width, height });
      assert.equal(result.data.readUInt32BE(16), width * 2);
      assert.equal(result.data.readUInt32BE(20), height * 2);
      if (maxWidth === 250) {
        const frame = view.captureFrame();
        const lastRow = (frame.height - 1) * frame.width * 4;
        assert.deepEqual([...frame.data.subarray(lastRow, lastRow + 4)], [0, 255, 0, 255]);
      }
    } finally {
      view.destroy();
    }
  }
}

async function main() {
  await checkWrapping();
  await check(HeadlessLynxView, 700, { height: 150 }, 150, 2);
  await check(HeadlessLynxView, 700, { height: 'auto' }, 700, 2);
  await check(HeadlessLynxView, 85, { height: 'auto' }, 85, 1);
  await check(LynxTemplateRenderer, 700, { height: 'auto', maxHeight: 150 }, 150, 2);
  await check(LynxTemplateRenderer, 85, { height: 'auto', maxHeight: 150 }, 85, 2);
  // At DPR 4 the default 844px reference height would exceed the pixel budget.
  await check(HeadlessLynxView, 85, { width: 2560, height: 'auto', maxHeight: 200 }, 85, 4);
  console.log('Headless auto size tests passed.');
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
