// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { cpSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { describe, expect, test } from 'vitest';

import { extractCssDeclarations, localTypesPaths, runCssUsageMatrix, runScenarioSuite } from './compiler.mjs';
import { buildRealWorldScenarios, loadEngineCssProperties } from './fixtures.mjs';

const PACKAGE_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');

describe('ReactLynx CSS consumer type compatibility', () => {
  const declarations = extractCssDeclarations();

  test('matches expanded CSSProperties declaration snapshot', async () => {
    expect(declarations.propertyNames.length).toBeGreaterThan(800);
    expect(declarations.shorthandCount).toBeGreaterThan(0);
    expect(declarations.longhandCount).toBeGreaterThan(0);
    await expect(declarations.snapshotText).toMatchFileSnapshot('./__snapshots__/css-declarations.snap');
  });

  test('covers 100% of engine and declared CSS properties across consumer usage patterns', async () => {
    const engineProperties = loadEngineCssProperties();
    const expectedUnion = new Set([...engineProperties.map((p) => p.camel), ...declarations.propertyNames]);

    const matrix = runCssUsageMatrix(declarations.propertyNames);
    expect(matrix.allProperties.length).toBe(expectedUnion.size);

    await expect(matrix.snapshotText).toMatchFileSnapshot('./__snapshots__/css-usage.snap');
  });

  test('matches real-world ReactLynx CSS scenarios and strict compiler options snapshot', async () => {
    const scenarios = buildRealWorldScenarios();
    const report = runScenarioSuite(scenarios);
    await expect(report).toMatchFileSnapshot('./__snapshots__/css-scenarios.snap');
  });

  test('detects property removal, variable-breaking narrowing, numeric loss, and index-signature widening', () => {
    const subset = new Set(['display', 'flexShrink', 'overflow', 'width']);
    const baselineUsage = runCssUsageMatrix(declarations.propertyNames, subset);
    const dir = mkdtempSync(join(tmpdir(), 'lynx-types-css-mutant-'));

    try {
      symlinkSync(resolve(PACKAGE_ROOT, 'node_modules'), join(dir, 'node_modules'), process.platform === 'win32' ? 'junction' : 'dir');
      const copiedTypesDir = join(dir, 'types');
      cpSync(resolve(PACKAGE_ROOT, 'types'), copiedTypesDir, { recursive: true });
      const originalCssTypePath = join(copiedTypesDir, 'common/original-csstype.d.ts');
      const targetCssTypePath = join(copiedTypesDir, 'common/csstype.d.ts');
      writeFileSync(originalCssTypePath, readFileSync(targetCssTypePath, 'utf8'));

      // Mutant 1: mutate generated common/csstype.d.ts (used by both Lynx.CSSProperties and StandardProps.style)
      writeFileSync(
        targetCssTypePath,
        [
          'import type * as Original from "./original-csstype";',
          'export type { CSSPropertiesWithLonghands, CSSPropertiesWithShorthands, Modify } from "./original-csstype";',
          'export type CSSProperties = Omit<Original.CSSProperties, "display" | "overflow" | "flexShrink"> & {',
          '  // Narrowing overflow by dropping (string & {}) breaks unannotated style variables and spreads',
          '  overflow?: "hidden" | "visible";',
          '  // Dropping numeric support from unitless flexShrink breaks numeric style props',
          '  flexShrink?: "initial" | "inherit";',
          '};',
        ].join('\n')
      );

      const mutantOptions = {
        paths: localTypesPaths(copiedTypesDir),
      };

      const mutatedDecl = extractCssDeclarations(mutantOptions);
      const mutatedUsage = runCssUsageMatrix(mutatedDecl.propertyNames, subset, mutantOptions);

      // 1. Property removal is caught in declaration snapshot
      expect(mutatedDecl.propertyNames).not.toContain('display');
      expect(mutatedDecl.snapshotText).not.toBe(declarations.snapshotText);

      // 2. Narrowing `overflow` drops `str:ok` and breaks unannotated variable & spread patterns on <view style={...} />
      expect(baselineUsage.snapshotText).toContain('[overflow] (engine+types)\n  [types] num:TS2322, str:ok,');
      expect(mutatedUsage.snapshotText).toContain('[overflow] (engine+types)\n  [types] num:TS2322, str:TS2322,');
      expect(mutatedUsage.snapshotText).toContain('"hidden", "visible" => ok(inline,typed,const) | err(var:TS2322, spread:TS2322)');

      // 3. Dropping number from `flexShrink` flips `num:ok` to `num:TS2322` and breaks numeric JSX props
      expect(baselineUsage.snapshotText).toContain('[flexShrink] (engine+types)\n  [types] num:ok,');
      expect(mutatedUsage.snapshotText).toContain('[flexShrink] (engine+types)\n  [types] num:TS2322,');

      // Mutant 2: adding string or template-literal index signatures is caught in declarations
      writeFileSync(
        targetCssTypePath,
        [
          'import type * as Original from "./original-csstype";',
          'export type { CSSPropertiesWithLonghands, CSSPropertiesWithShorthands, Modify } from "./original-csstype";',
          'export type CSSProperties = Original.CSSProperties & {',
          '  [key: string]: unknown;',
          '  [key: `--${string}`]: string | number | undefined;',
          '};',
        ].join('\n')
      );
      const widenedDecl = extractCssDeclarations(mutantOptions);
      expect(widenedDecl.snapshotText).toContain('[index:string] unknown');
      expect(widenedDecl.snapshotText).toContain('[index:`--${string}`] number | string | undefined');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
