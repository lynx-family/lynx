// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import ts from 'typescript';

import { buildPropertyExpressions, loadEngineCssProperties, SCALAR_TYPE_PROBES } from './fixtures.mjs';

const PACKAGE_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');

export function localTypesPaths(typesDir = resolve(PACKAGE_ROOT, 'types')) {
  const manifest = JSON.parse(readFileSync(resolve(PACKAGE_ROOT, 'package.json'), 'utf8'));
  const paths = {};
  for (const [subpath, target] of Object.entries(manifest.exports)) {
    if (target && typeof target === 'object' && target.types) {
      const relWithinTypes = target.types.replace(/^\.\/types\//, '');
      paths[manifest.name + subpath.slice(1)] = [resolve(typesDir, relWithinTypes)];
    }
  }
  assert(paths['@lynx-js/types'], 'Missing @lynx-js/types root export');
  return paths;
}

export const CONSUMER_COMPILER_OPTIONS = {
  noEmit: true,
  strict: true,
  isolatedModules: true,
  verbatimModuleSyntax: true,
  esModuleInterop: true,
  skipLibCheck: true,
  types: [],
  target: ts.ScriptTarget.ES2022,
  module: ts.ModuleKind.ESNext,
  moduleResolution: ts.ModuleResolutionKind.Bundler,
  jsx: ts.JsxEmit.ReactJSX,
  jsxImportSource: '@lynx-js/react',
};

export function createConsumerProgram(source, extraOptions = {}) {
  const virtualFile = resolve(PACKAGE_ROOT, '__virtual_consumer__.tsx');
  const defaultPaths = localTypesPaths();
  const mergedPaths = {
    ...defaultPaths,
    ...extraOptions.paths,
  };
  const options = {
    ...CONSUMER_COMPILER_OPTIONS,
    ...extraOptions,
    paths: mergedPaths,
  };
  const host = ts.createCompilerHost(options);
  const originalReadFile = host.readFile.bind(host);
  const originalFileExists = host.fileExists.bind(host);

  host.readFile = (fileName) => {
    if (resolve(fileName) === virtualFile) {
      return source;
    }
    return originalReadFile(fileName);
  };
  host.fileExists = (fileName) => {
    if (resolve(fileName) === virtualFile) {
      return true;
    }
    return originalFileExists(fileName);
  };

  const program = ts.createProgram([virtualFile], options, host);
  const sourceFile = program.getSourceFile(virtualFile);
  const expectedTypesEntry = mergedPaths['@lynx-js/types'][0];
  assert(sourceFile, 'Virtual consumer source file was not loaded');
  assert(program.getSourceFile(expectedTypesEntry), `Expected @lynx-js/types entry (${expectedTypesEntry}) to be loaded into consumer program`);
  return {
    program,
    sourceFile,
    checker: program.getTypeChecker(),
  };
}

function formatExpandedPropertyType(checker, type) {
  if (type.isUnion()) {
    const parts = type.types.map((member) => checker.typeToString(member, undefined, ts.TypeFormatFlags.NoTruncation));
    return [...new Set(parts)].sort().join(' | ');
  }
  return checker.typeToString(type, undefined, ts.TypeFormatFlags.NoTruncation);
}

function compareStrings(a, b) {
  if (a < b) return -1;
  if (a > b) return 1;
  return 0;
}

export function extractCssDeclarations(extraOptions) {
  const source = [
    'import "@lynx-js/react";',
    'import type * as Lynx from "@lynx-js/types";',
    'export type TargetStyle = Lynx.CSSProperties;',
    'export type TargetShorthands = Lynx.CSSPropertiesWithShorthands;',
    'export type TargetLonghands = Lynx.CSSPropertiesWithLonghands;',
  ].join('\n');

  const { program, sourceFile, checker } = createConsumerProgram(source, extraOptions);
  const diagnostics = ts.getPreEmitDiagnostics(program, sourceFile);
  assert.equal(diagnostics.length, 0, diagnostics.map((d) => ts.flattenDiagnosticMessageText(d.messageText, ' ')).join('\n'));

  const moduleSymbol = checker.getSymbolAtLocation(sourceFile);
  assert(moduleSymbol, 'Failed to inspect virtual module symbol');
  const exportsList = checker.getExportsOfModule(moduleSymbol);
  const getExportType = (exportName) => {
    const sym = exportsList.find((s) => s.name === exportName);
    assert(sym, `${exportName} export missing`);
    return checker.getDeclaredTypeOfSymbol(sym);
  };

  const styleType = getExportType('TargetStyle');
  const shorthandsType = getExportType('TargetShorthands');
  const longhandsType = getExportType('TargetLonghands');

  const shorthandSet = new Set(
    checker
      .getPropertiesOfType(shorthandsType)
      .filter((prop) => !prop.name.startsWith('__@'))
      .map((prop) => prop.name)
  );
  const longhandSet = new Set(
    checker
      .getPropertiesOfType(longhandsType)
      .filter((prop) => !prop.name.startsWith('__@'))
      .map((prop) => prop.name)
  );

  const properties = checker
    .getPropertiesOfType(styleType)
    .filter((prop) => !prop.name.startsWith('__@'))
    .sort((a, b) => compareStrings(a.name, b.name));

  const indexSignatures = checker
    .getIndexInfosOfType(styleType)
    .map((info) => {
      const keyType = formatExpandedPropertyType(checker, info.keyType);
      const valueType = formatExpandedPropertyType(checker, info.type);
      const prefix = info.isReadonly ? 'readonly ' : '';
      return `[index:${prefix}${keyType}] ${valueType}`;
    })
    .sort((a, b) => compareStrings(a, b));
  const lines = [
    ...(indexSignatures.length > 0 ? indexSignatures : ['[index] none']),
    `[properties:count] ${properties.length}`,
    `[shorthands:count] ${shorthandSet.size}`,
    `[longhands:count] ${longhandSet.size}`,
    '',
  ];

  const propertyNames = [];
  for (const prop of properties) {
    propertyNames.push(prop.name);
    const isOptional = (prop.flags & ts.SymbolFlags.Optional) !== 0;
    const propType = checker.getTypeOfSymbolAtLocation(prop, sourceFile);
    const formatted = formatExpandedPropertyType(checker, propType);
    const tags = [];
    if (shorthandSet.has(prop.name)) tags.push('shorthand');
    if (longhandSet.has(prop.name)) tags.push('longhand');
    const tagSuffix = tags.length > 0 ? ` [${tags.join('+')}]` : '';
    lines.push(`${prop.name}${isOptional ? '?' : ''}${tagSuffix}: ${formatted}`);
  }

  return {
    propertyNames,
    shorthandCount: shorthandSet.size,
    longhandCount: longhandSet.size,
    snapshotText: `${lines.join('\n')}\n`,
  };
}

const VIRTUAL_HEADER = [
  'import "@lynx-js/react";',
  'import type { ComponentProps } from "@lynx-js/react";',
  'import type { JSX } from "@lynx-js/react/jsx-runtime";',
  'import type * as Lynx from "@lynx-js/types";',
  'type Style = Lynx.CSSProperties;',
  'type Value<K extends PropertyKey> = K extends keyof Style ? Style[K] : never;',
  'declare const num: number;',
  'declare const str: string;',
  'declare const flag: boolean;',
  'declare const mtEl: Lynx.MainThread.Element;',
  'function __runAllProbes() {',
  '',
].join('\n');

const VIRTUAL_FOOTER = '}\n';

function findProbeIndex(spans, offset) {
  let low = 0;
  let high = spans.length - 1;
  while (low <= high) {
    const mid = (low + high) >>> 1;
    const span = spans[mid];
    if (!span) break;
    if (offset < span.start) {
      high = mid - 1;
    } else if (offset >= span.end) {
      low = mid + 1;
    } else {
      return span.index;
    }
  }
  return -1;
}

export function compileProbes(probes, extraOptions) {
  const chunks = [VIRTUAL_HEADER];
  const spans = [];
  let cursor = VIRTUAL_HEADER.length;

  for (const [index, probe] of probes.entries()) {
    const wrapped = `{\n${probe.code}\n}\n`;
    const start = cursor;
    const end = cursor + wrapped.length;
    spans.push({ index, start, end });
    chunks.push(wrapped);
    cursor = end;
  }
  chunks.push(VIRTUAL_FOOTER);

  const fullSource = chunks.join('');
  const { program, sourceFile } = createConsumerProgram(fullSource, extraOptions);

  const syntactic = program.getSyntacticDiagnostics(sourceFile);
  assert.equal(syntactic.length, 0, syntactic.map((d) => `TS${d.code}: ${ts.flattenDiagnosticMessageText(d.messageText, ' ')}`).join('\n'));

  const codesByProbe = new Map();
  for (const diagnostic of ts.getPreEmitDiagnostics(program)) {
    const message = `TS${diagnostic.code}: ${ts.flattenDiagnosticMessageText(diagnostic.messageText, ' ')}`;
    if (diagnostic.file !== sourceFile || diagnostic.start === undefined) {
      throw new Error(`Unexpected global diagnostic: ${message}`);
    }
    if ([2304, 2307, 2503, 2875].includes(diagnostic.code)) {
      throw new Error(`Broken consumer environment diagnostic: ${message}`);
    }
    const probeIndex = findProbeIndex(spans, diagnostic.start);
    if (probeIndex === -1) {
      throw new Error(`Diagnostic outside probe spans: ${message}`);
    }
    let set = codesByProbe.get(probeIndex);
    if (!set) {
      set = new Set();
      codesByProbe.set(probeIndex, set);
    }
    set.add(`TS${diagnostic.code}`);
  }

  const result = new Map();
  for (const [probeIndex, codes] of codesByProbe) {
    result.set(probeIndex, [...codes].sort().join('+'));
  }
  return result;
}

export const USAGE_PATTERNS = ['inline', 'typed', 'var', 'const', 'spread'];

function buildPatternCode(pattern, propKey, valueExpr) {
  const field = JSON.stringify(propKey);
  const sibling = propKey === 'width' ? 'height' : 'width';
  const pair = `${field}: ${valueExpr}`;
  switch (pattern) {
    case 'inline': {
      return `<view style={{ ${pair} }} />;`;
    }
    case 'typed': {
      return `const s: Style = { ${pair} }; <text style={s} />;`;
    }
    case 'var': {
      return `const styles = { card: { ${sibling}: 100, ${pair} } }; <view style={styles.card} />;`;
    }
    case 'const': {
      return `const s = { ${sibling}: 100, ${pair} } as const; <view style={s} />;`;
    }
    case 'spread': {
      return `const part = { ${pair} }; <view style={{ ${sibling}: 100, ...part }} />;`;
    }
    default: {
      throw new Error(`Unknown usage pattern: ${String(pattern)}`);
    }
  }
}

function formatPatternOutcome(outcomes) {
  const values = USAGE_PATTERNS.map((p) => outcomes[p]);
  const unique = [...new Set(values)];
  if (unique.length === 1) {
    const only = unique[0] ?? 'ok';
    return only === 'ok' ? 'ALL_OK' : `ALL_ERR(${only})`;
  }
  const okList = USAGE_PATTERNS.filter((p) => outcomes[p] === 'ok');
  const errList = USAGE_PATTERNS.filter((p) => outcomes[p] !== 'ok').map((p) => `${p}:${outcomes[p]}`);
  if (okList.length === 0) {
    return errList.join(', ');
  }
  return `ok(${okList.join(',')}) | err(${errList.join(', ')})`;
}

export function runCssUsageMatrix(declaredPropertyNames, subsetFilter, extraOptions) {
  const engineProperties = loadEngineCssProperties();
  const engineMap = new Map();
  for (const prop of engineProperties) {
    engineMap.set(prop.camel, prop);
  }

  const unionKeys = [...new Set([...engineMap.keys(), ...declaredPropertyNames])]
    .filter((key) => (subsetFilter ? subsetFilter.has(key) : true))
    .sort((a, b) => compareStrings(a, b));

  const probes = [];
  const plan = [];
  const declaredSet = new Set(declaredPropertyNames);

  for (const propKey of unionKeys) {
    const engineProp = engineMap.get(propKey);
    const expressions = buildPropertyExpressions(engineProp);
    const jsxEntries = [];
    for (const expr of expressions) {
      const startIndex = probes.length;
      for (const pattern of USAGE_PATTERNS) {
        probes.push({
          id: `${propKey}:${expr}:${pattern}`,
          code: buildPatternCode(pattern, propKey, expr),
        });
      }
      jsxEntries.push({ expr, startIndex });
    }

    const field = JSON.stringify(propKey);
    const scalarEntries = [];
    for (const scalarExpr of SCALAR_TYPE_PROBES) {
      const probeIndex = probes.length;
      probes.push({
        id: `${propKey}:scalar:${scalarExpr}`,
        code: `const v: Value<${field}> = ${scalarExpr}; void v;`,
      });
      scalarEntries.push({ expr: scalarExpr, probeIndex });
    }

    plan.push({
      propKey,
      inEngine: engineProp !== undefined,
      inDeclared: declaredSet.has(propKey),
      jsxEntries,
      scalarEntries,
    });
  }

  const errors = compileProbes(probes, extraOptions);

  const lines = [
    '# ReactLynx CSS Consumer Usage Matrix',
    `# Properties: ${unionKeys.length} (engine: ${engineMap.size}, declared: ${declaredPropertyNames.length}), Probes: ${probes.length}`,
    '',
  ];

  for (const item of plan) {
    let sourceTag = 'types-only';
    if (item.inEngine && item.inDeclared) {
      sourceTag = 'engine+types';
    } else if (item.inEngine) {
      sourceTag = 'engine-only';
    }
    lines.push(`[${item.propKey}] (${sourceTag})`);

    const scalarSummary = item.scalarEntries.map((s) => `${s.expr}:${errors.get(s.probeIndex) ?? 'ok'}`).join(', ');
    lines.push(`  [types] ${scalarSummary}`);

    const grouped = new Map();
    for (const entry of item.jsxEntries) {
      const outcomes = {
        inline: errors.get(entry.startIndex) ?? 'ok',
        typed: errors.get(entry.startIndex + 1) ?? 'ok',
        var: errors.get(entry.startIndex + 2) ?? 'ok',
        const: errors.get(entry.startIndex + 3) ?? 'ok',
        spread: errors.get(entry.startIndex + 4) ?? 'ok',
      };
      const outcomeStr = formatPatternOutcome(outcomes);
      let list = grouped.get(outcomeStr);
      if (!list) {
        list = [];
        grouped.set(outcomeStr, list);
      }
      list.push(entry.expr);
    }

    for (const [outcomeStr, exprs] of grouped) {
      lines.push(`  ${exprs.join(', ')} => ${outcomeStr}`);
    }
    lines.push('');
  }

  return {
    allProperties: unionKeys,
    enginePropertyCount: engineMap.size,
    declaredPropertyCount: declaredPropertyNames.length,
    totalProbes: probes.length,
    snapshotText: `${lines.join('\n').trimEnd()}\n`,
  };
}

export function runScenarioSuite(scenarios) {
  const probes = scenarios.map((s) => ({
    id: `${s.category}:${s.name}`,
    code: s.code,
  }));
  const defaultErrors = compileProbes(probes);

  const strictOptionalProps = [
    ['width', '100'],
    ['display', '"flex"'],
    ['overflow', '"hidden"'],
    ['alignItems', '"center"'],
    ['flexDirection', '"row"'],
    ['linearOrientation', '"vertical"'],
    ['opacity', '0.5'],
    ['color', '"#333"'],
    ['transform', '"scale(1)"'],
    ['transitionProperty', '"opacity"'],
  ];

  const strictProbes = strictOptionalProps.map(([prop, val]) => ({
    id: `exactOptionalPropertyTypes:${prop}`,
    code: `<view style={{ ${JSON.stringify(prop)}: flag ? ${val} : undefined }} />;`,
  }));
  const strictErrors = compileProbes(strictProbes, {
    exactOptionalPropertyTypes: true,
  });

  const byCategory = new Map();
  for (const [index, scenario] of scenarios.entries()) {
    const status = defaultErrors.get(index) ?? 'ok';
    let list = byCategory.get(scenario.category);
    if (!list) {
      list = [];
      byCategory.set(scenario.category, list);
    }
    list.push(`  ${scenario.name} => ${status}`);
  }

  const strictLines = strictOptionalProps.map(([prop], index) => `  ${prop} (flag ? val : undefined) => ${strictErrors.get(index) ?? 'ok'}`);
  byCategory.set('exact-optional-property-types', strictLines);

  const lines = ['# ReactLynx Real-World CSS Scenarios', ''];
  for (const [category, entries] of byCategory) {
    lines.push(`[${category}]`);
    lines.push(...entries);
    lines.push('');
  }
  return `${lines.join('\n').trimEnd()}\n`;
}
