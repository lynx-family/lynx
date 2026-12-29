// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { HeadlessLynxView, LynxEnv } = require(
  process.env.NODE_LYNX_TEST_PACKAGE || '../dist/index.js'
);

const width = 96;
const rowHeight = 64;

function hasFont(char) {
  const charset = char.codePointAt(0).toString(16);
  const result = spawnSync('fc-list', [`:charset=${charset}`, 'family']);
  return result.status === 0 && result.stdout.length > 0;
}

async function encode(chars) {
  const encoder = require(process.env.TASM_MODULE || '@lynx-js/tasm');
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
          const chars = ${JSON.stringify(chars)};
          for (let i = 0; i < chars.length; i++) {
            const text = __CreateText(0);
            __SetInlineStyles(text, "position:absolute;top:" + i * ${rowHeight} + "px;font-size:32px;");
            __SetAttribute(text, "text", "A" + chars[i]);
            __AppendElement(page, text);
          }
          __FlushElementTree(page);
        }
        function updatePage() {}
        function removeComponents() {}
        function updateGlobalProps() {}
      `,
    },
    manifest: { '/app-service.js': '({ init: function({ tt }) { tt.Card({ data: {} }); } })' },
  });
  return buffer;
}

async function main() {
  // Chinese, Japanese, Korean, and emoji.
  const samples = ['\u4e2d', '\u3042', '\ud55c', '\u{1f680}'].filter(hasFont);
  if (!samples.length) {
    console.log('Skipping text fallback test. Install fc-list and CJK or emoji fonts.');
    return;
  }
  // The private-use character provides a missing-glyph reference for this host.
  const chars = ['\u{10fffd}', ...samples];
  const template = await encode(chars);
  LynxEnv.init();
  const view = new HeadlessLynxView({
    width,
    height: chars.length * rowHeight,
    devicePixelRatio: 1,
    enableJSRuntime: false,
  });
  try {
    await view.loadTemplate(template);
    await view.waitForFrame();
    const frame = view.captureFrame();
    const rowBytes = frame.width * rowHeight * 4;
    const row = (i) => frame.data.subarray(i * rowBytes, (i + 1) * rowBytes);
    const missing = row(0);
    samples.forEach((char, i) => {
      assert(!row(i + 1).equals(missing), `Missing fallback glyph for ${char}`);
    });
    console.log('Headless text fallback passed for', samples.join(' '));
  } finally {
    view.destroy();
  }
}

main().catch(error => {
  console.error(error);
  process.exitCode = 1;
});
