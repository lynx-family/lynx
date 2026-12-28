// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('node:assert/strict');
const path = require('node:path');
const ts = require('typescript');

const pkg = require('../package.json');
assert.equal(path.normalize(pkg.types), path.normalize(pkg.exports['.'].types), 'Conflicting package entries');
const entry = path.resolve(__dirname, '..', pkg.types);
const target = path.resolve(__dirname, '../types/element-api.d.ts');
const program = ts.createProgram([entry], {
  strict: true,
  noEmit: true,
  types: [],
  lib: ['lib.es2017.d.ts'],
  moduleResolution: ts.ModuleResolutionKind.NodeJs,
});
for (const diagnostic of ts.getPreEmitDiagnostics(program)) {
  throw new Error(ts.flattenDiagnosticMessageText(diagnostic.messageText, '\n'));
}
const source = program.getSourceFile(target);
assert(source, 'The package entry must load element-api.d.ts');
const start = source.text.indexOf('// BEGIN generated Fiber declarations');
const end = source.text.indexOf('// END generated Fiber declarations');
assert(start >= 0 && end > start, 'Missing generated declarations');
const external = new Set([
  '__SetStaticStyle', '__CreateGestureDetector', '__GeneratePipelineOptions',
  '__OnPipelineStart', '__BindPipelineIDWithTimingFlag', '__MarkTiming', '__AddTimingListener',
]);

// Follow the actual package entry, including referenced files and merged globals.
const seen = new Set();
for (const file of program.getSourceFiles()) {
  if (program.isSourceFileDefaultLibrary(file)) continue;
  const visit = node => {
    if (ts.isFunctionDeclaration(node) && node.name) {
      const name = node.name.text;
      if (file === source && node.getStart() > start && node.end <= end) {
        assert(!external.has(name), 'Unreviewed alias for ' + name);
        seen.add(name);
      } else {
        assert(external.delete(name), file.fileName + ': unexpected declaration ' + name);
      }
    }
    ts.forEachChild(node, visit);
  };
  visit(file);
}
assert.deepEqual([...external], [], 'Missing non-Fiber globals');
assert(seen.size > 0, 'No generated signatures');
console.log('TypeScript package entry verified:', seen.size, 'Fiber globals');
