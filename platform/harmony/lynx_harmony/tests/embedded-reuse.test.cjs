// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Run with node --test platform/harmony/lynx_harmony/tests/embedded-reuse.test.cjs
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const { test } = require('node:test');
const vm = require('node:vm');
const ts = require('typescript');

const read = name => readFileSync(path.join(__dirname, '../src/main/ets/tasm', name + '.ets'), 'utf8');
function compile(source, dependencies = {}) {
  const result = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2021 },
    reportDiagnostics: true,
  });
  assert.equal(result.diagnostics.length, 0);
  const exports = {};
  vm.runInNewContext(result.outputText, { exports, require: name => dependencies[name] });
  return exports;
}

// Only the reuse entry point is needed from the ArkUI struct.
const reuse = read('LynxView').match(/^  aboutToReuse\([^]*?^  }/m)[0];
const { View } = compile(`
  import { requestsCanvasGroup, resolveCanvasGroupID } from '../jsbridge/CanvasGroup';
  const TraceEvent = { beginSection() {}, endSection() {} };
  const TraceCategory = {}, TraceEventDef = {}, LLog = { d() {} }, TAG = '';
  export class View { ${reuse} }
`, { '../jsbridge/CanvasGroup': compile(read('../jsbridge/CanvasGroup')) });
const metadata = compile(read('MetaData'));
const { MetaData, TemplateData, LynxUpdateMeta, LynxUpdateMode } = metadata;
const { LynxContext } = compile(read('LynxContext'), {
  './MetaData': metadata,
  './behavior/LynxScreenMetrics': { LynxScreenMetrics: class {} },
});
const { EmbeddedView } = compile(read('LynxViewGroup'), {
  './MetaData': metadata,
  './LynxBackgroundRuntime': { LynxBackgroundRuntime: class {} },
  '../jsbridge/LynxModule': { LynxModule: class {} },
});

function loadAfterChange(change) {
  const events = [];
  const context = new LynxContext();
  const executor = {
    ready: true,
    bind: () => 1,
    call: (id, method, data) => events.push(`${method}:${data.card}:${id}`),
    sendGlobalEvent: (id, name) => events.push(`${name}:${id}`),
  };
  const embeddedView = new EmbeddedView(executor, {}, context);
  const renderer = { embeddedView };
  const view = Object.assign(new View(), {
    url: 'template', lynxViewGroup: { executor }, templateLoaded: false, backgroundRuntimeOptions: {},
    templateRenderer: renderer, metaData: new MetaData(new TemplateData({ card: 'A' })),
  });
  context.setLynxView(view);
  context.setRenderer(renderer);
  embeddedView.sendGlobalEvent('before', []);
  change(view, context);
  embeddedView.sendGlobalEvent('after', []);
  embeddedView.load(view.url, view.metaData);
  embeddedView.onFirstScreen();
  return events;
}

test('reusing the same group and URL before load drops the previous card events', () => {
  const events = loadAfterChange(view => view.aboutToReuse({
    url: view.url, lynxViewGroup: view.lynxViewGroup, metaData: new MetaData(new TemplateData({ card: 'B' })),
  }));
  assert.deepEqual(events, ['onLoad:B:1', 'after:1']);
});

for (const mode of ['RESET', 'RELOAD', 'UPDATE']) {
  test(`updateMetaData before load preserves early events only for UPDATE (${mode})`, () => {
    const update = mode === 'UPDATE';
    const events = loadAfterChange((view, context) => {
      const patch = new TemplateData(update ? { quantity: 2 } : { card: 'B' });
      context.updateMetaData(new LynxUpdateMeta(patch, undefined, LynxUpdateMode[mode]));
    });
    assert.deepEqual(events, update ? ['onLoad:A:1', 'before:1', 'after:1'] : ['onLoad:B:1', 'after:1']);
  });
}
