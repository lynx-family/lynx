#!/usr/bin/env node
// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore evals

/**
 * Automated verification harness for `ai/skills/lynx-host-script-runtime`.
 *
 * Suites:
 *   1. Structure, relative links, frontmatter, and forbidden internal-concept gate
 *   2. Strict TypeScript check (`tsc --noEmit`) on `hsr-runtime.d.ts` + `typecheck_fixture.ts`
 *   3. TypeScript AST-level parity against `oliver/host-script/src/*` (exports + interface members)
 *   4. Live `js_libraries/host-script-core/src/interceptor-rules.ts` validator checks
 *   5. Live error-code sync (`host_script_constants.h` + `global_devtool_hsr_android.cc`)
 *   6. Trigger & behavior eval schema and boundary coverage checks
 */

import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const SKILL_DIR = path.resolve(__dirname, '..');
const REPO_ROOT = path.resolve(SKILL_DIR, '../../..');

const INTENTIONALLY_OMITTED_OLIVER_EXPORTS = new Set([
  'hsrFramework',
  'HsrFramework',
  'HsrFrameworkViews',
  'HsrFrameworkViewSummary',
  'HsrFrameworkViewRecord',
  'HsrFrameworkViewLifecycleEntry',
  'HsrFrameworkViewError',
  'HsrFrameworkViewCounts',
  'HsrFrameworkViewListOptions',
  'HsrFrameworkViewGetOptions',
  'HsrFrameworkDebug',
  'HsrDebugScriptOp',
  'HsrDebugScriptEntry',
  'HsrDebugScriptSource',
  'HsrDebugInterceptorEntry',
  'HsrDebugTraceStep',
  'HsrDebugTraceEntry',
]);

const INTENTIONALLY_OMITTED_CPP_ERRORS = new Set([
  'FRAMEWORK_INITIALIZATION_FAILED',
]);

const results = [];
function runSuite(name, fn) {
  const start = Date.now();
  try {
    const detail = fn();
    results.push({
      name,
      ok: true,
      ms: Date.now() - start,
      detail: detail || '',
    });
    console.log(`[PASS] ${name}${detail ? ` - ${detail}` : ''}`);
  } catch (err) {
    results.push({
      name,
      ok: false,
      ms: Date.now() - start,
      detail: err instanceof Error ? err.message : String(err),
    });
    console.error(
      `[FAIL] ${name} - ${err instanceof Error ? err.stack : String(err)}`
    );
  }
}

function walkFiles(dir, predicate) {
  const out = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) {
      out.push(...walkFiles(full, predicate));
    } else if (!predicate || predicate(full)) {
      out.push(full);
    }
  }
  return out;
}

function findTscBin() {
  if (process.env.TSC_BIN && fs.existsSync(process.env.TSC_BIN)) {
    return path.resolve(process.env.TSC_BIN);
  }
  for (const pkgJson of [
    path.join(REPO_ROOT, 'oliver/host-script/package.json'),
    path.join(REPO_ROOT, 'package.json'),
    path.join(REPO_ROOT, '../oliver/host-script/package.json'),
    path.join(REPO_ROOT, '../package.json'),
  ]) {
    if (!fs.existsSync(pkgJson)) continue;
    const req = createRequire(pkgJson);
    try {
      return req.resolve('typescript/bin/tsc');
    } catch (err) {
      if (err.code !== 'MODULE_NOT_FOUND') throw err;
    }
  }
  try {
    const found = execFileSync('which', ['tsc'], { encoding: 'utf8' }).trim();
    if (found) return found;
  } catch {
    // Fall through.
  }
  return null;
}

function loadTypescriptModule(tscBin) {
  if (!tscBin) return null;
  return createRequire(fs.realpathSync(tscBin))('typescript');
}

// =============================================================================
// Suite 1: Structure, links, frontmatter, and zero forbidden internal concepts
// =============================================================================
runSuite('Suite 1: Structure, links, frontmatter & scope hygiene', () => {
  const requiredFiles = [
    'SKILL.md',
    'OWNERS',
    'references/typings/hsr-runtime.d.ts',
    'references/api-guide.md',
    'references/cdp-protocol.md',
    'evals/trigger-evals.json',
    'evals/behavior-evals.json',
    'evals/typecheck_fixture.ts',
    'evals/run_evals.mjs',
  ];
  for (const rel of requiredFiles) {
    assert.ok(
      fs.existsSync(path.join(SKILL_DIR, rel)),
      `Missing required file: ${rel}`
    );
  }

  const allFiles = walkFiles(SKILL_DIR)
    .map((f) => path.relative(SKILL_DIR, f))
    .sort();
  assert.deepEqual(
    allFiles,
    [...requiredFiles].sort(),
    `Unexpected files in skill dir: ${allFiles.join(', ')}`
  );

  const skillMd = fs.readFileSync(path.join(SKILL_DIR, 'SKILL.md'), 'utf8');
  const fmMatch = skillMd.match(/^---\n([\s\S]*?)\n---\n/);
  assert.ok(fmMatch, 'SKILL.md missing YAML frontmatter');
  assert.match(fmMatch[1], /^name:\s*lynx-host-script-runtime\s*$/m);
  const descMatch = fmMatch[1].match(/^description:\s*(.+)$/m);
  assert.ok(
    descMatch && descMatch[1].length >= 120 && descMatch[1].length <= 550,
    'Invalid description length'
  );

  const mdFiles = [
    path.join(SKILL_DIR, 'SKILL.md'),
    ...walkFiles(path.join(SKILL_DIR, 'references'), (f) => f.endsWith('.md')),
  ];
  let linkCount = 0;
  for (const mdFile of mdFiles) {
    const content = fs.readFileSync(mdFile, 'utf8');
    const regex = /\[[^\]]+\]\(([^)]+)\)/g;
    let m;
    while ((m = regex.exec(content)) !== null) {
      const target = m[1].trim();
      if (/^(https?:|mailto:|#)/.test(target)) continue;
      const cleanPath = target.split('#')[0];
      if (!cleanPath) continue;
      const resolved = path.resolve(path.dirname(mdFile), cleanPath);
      assert.ok(
        fs.existsSync(resolved),
        `Broken link in ${path.relative(SKILL_DIR, mdFile)}: ${target}`
      );
      linkCount++;
    }
  }

  const userFacingFiles = [
    path.join(SKILL_DIR, 'SKILL.md'),
    ...walkFiles(path.join(SKILL_DIR, 'references')),
  ];
  const forbiddenPatterns = [
    {
      label: 'framework concept',
      re: /\bframework\b|hsrFramework|HsrFramework/i,
    },
    { label: 'realm architecture jargon', re: /\b(Framework|Tool)\s+Realm\b/i },
    { label: 'unexposed Java SPI', re: /HostScriptPlatformHooks/ },
    { label: 'temporary branch name', re: /p\/[^/]+\/hsr-thin-binding/ },
  ];
  for (const f of userFacingFiles) {
    const text = fs.readFileSync(f, 'utf8');
    for (const { label, re } of forbiddenPatterns) {
      const m = text.match(re);
      assert.equal(
        m,
        null,
        `Forbidden ${label} found in ${path.relative(SKILL_DIR, f)}: "${
          m ? m[0] : ''
        }"`
      );
    }
  }

  for (const rel of allFiles) {
    const text = fs.readFileSync(path.join(SKILL_DIR, rel), 'utf8');
    assert.doesNotMatch(
      text,
      /[^\x00-\x7f]/,
      `Non-ASCII character found in ${rel} (English/ASCII only required for compliance)`
    );
  }

  return `${requiredFiles.length} exact files (pure ASCII), ${linkCount} relative links verified, 0 forbidden leaks`;
});

// =============================================================================
// Suite 2: Strict TypeScript check on hsr-runtime.d.ts + typecheck_fixture.ts
// =============================================================================
runSuite('Suite 2: Strict tsc --noEmit on hsr-runtime.d.ts + fixture', () => {
  const tscBin = findTscBin();
  assert.ok(tscBin, 'tsc binary not found; set TSC_BIN or install typescript');
  const { version } = loadTypescriptModule(tscBin);
  assert.equal(
    execFileSync(tscBin, ['--version'], { encoding: 'utf8' }).trim(),
    `Version ${version}`,
    'tsc and the compiler API must use the same TypeScript version'
  );

  execFileSync(
    tscBin,
    [
      '--noEmit',
      '--strict',
      '--target',
      'ES2022',
      '--module',
      'ESNext',
      '--moduleResolution',
      'Bundler',
      '--skipLibCheck',
      path.join(SKILL_DIR, 'evals/typecheck_fixture.ts'),
    ],
    { cwd: SKILL_DIR, stdio: 'inherit' }
  );

  return `TypeScript ${version} passed with --strict`;
});

// =============================================================================
// Suite 3: TypeScript AST-level parity against oliver/host-script/src/*
// =============================================================================
runSuite('Suite 3: AST-level oliver/host-script API & member parity', () => {
  const oliverSrc = path.join(REPO_ROOT, 'oliver/host-script/src');
  assert.ok(fs.existsSync(oliverSrc), `Missing ${oliverSrc}`);

  const ts = loadTypescriptModule(findTscBin());
  assert.ok(ts, 'Unable to load typescript module from TSC_BIN');

  const parseDecls = (filePath) => {
    const src = ts.createSourceFile(
      filePath,
      fs.readFileSync(filePath, 'utf8'),
      ts.ScriptTarget.ES2022,
      true
    );
    const exports = new Set();
    const interfaces = new Map();
    const hasExport = (node) =>
      Boolean(
        node.modifiers?.some((m) => m.kind === ts.SyntaxKind.ExportKeyword)
      );

    for (const stmt of src.statements) {
      if (!hasExport(stmt)) continue;
      if (ts.isInterfaceDeclaration(stmt)) {
        const name = stmt.name.text;
        exports.add(name);
        const members = [];
        for (const mem of stmt.members) {
          if (ts.isPropertySignature(mem) || ts.isMethodSignature(mem)) {
            const key = mem.name.getText(src).replace(/^['"]|['"]$/g, '');
            const opt = mem.questionToken ? '?' : '';
            members.push(`${key}${opt}`);
          }
        }
        interfaces.set(name, members.sort());
      } else if (
        ts.isTypeAliasDeclaration(stmt) ||
        ts.isClassDeclaration(stmt)
      ) {
        if (stmt.name) exports.add(stmt.name.text);
      }
    }
    return { exports, interfaces };
  };

  const oliverExports = new Set();
  const oliverInterfaces = new Map();
  for (const f of ['types.ts', 'data.ts', 'process-types.ts', 'resources.ts']) {
    const parsed = parseDecls(path.join(oliverSrc, f));
    for (const name of parsed.exports) {
      if (!INTENTIONALLY_OMITTED_OLIVER_EXPORTS.has(name))
        oliverExports.add(name);
    }
    for (const [k, v] of parsed.interfaces) {
      if (!INTENTIONALLY_OMITTED_OLIVER_EXPORTS.has(k))
        oliverInterfaces.set(k, v);
    }
  }

  const dtsPath = path.join(SKILL_DIR, 'references/typings/hsr-runtime.d.ts');
  const dtsParsed = parseDecls(dtsPath);
  const dtsText = fs.readFileSync(dtsPath, 'utf8');
  const oliverIndex = fs.readFileSync(path.join(oliverSrc, 'index.ts'), 'utf8');

  // 1. Exported declaration names
  const missingExports = [...oliverExports].filter(
    (n) => !dtsParsed.exports.has(n)
  );
  assert.deepEqual(
    missingExports,
    [],
    `Missing oliver exports in .d.ts: ${missingExports.join(', ')}`
  );

  // 2. AST member-level parity for every shared interface
  let totalMembers = 0;
  for (const [iface, expectedMembers] of oliverInterfaces) {
    const actualMembers = dtsParsed.interfaces.get(iface);
    assert.ok(actualMembers, `Interface ${iface} missing in hsr-runtime.d.ts`);
    assert.deepEqual(
      actualMembers,
      expectedMembers,
      `Member mismatch in interface ${iface}: expected [${expectedMembers.join(
        ', '
      )}], got [${actualMembers.join(', ')}]`
    );
    totalMembers += expectedMembers.length;
  }

  // 3. Global bindings
  const expectedGlobals = [
    'interceptor',
    'lynxViews',
    'resources',
    'runOnMainThread',
    'runOnBackgroundThread',
    'runOnUIThread',
  ];
  for (const g of expectedGlobals) {
    assert.ok(
      oliverIndex.includes(g),
      `Expected ${g} in oliver/host-script/src/index.ts`
    );
    assert.match(
      dtsText,
      new RegExp(`var\\s+${g}\\s*:`),
      `Missing global var ${g} in hsr-runtime.d.ts`
    );
  }
  assert.match(dtsText, /export declare class LynxUpdateMeta\b/);

  // 4. Ensure internal symbols stay omitted
  const leaked = [...INTENTIONALLY_OMITTED_OLIVER_EXPORTS].filter((n) =>
    dtsParsed.exports.has(n)
  );
  assert.deepEqual(
    leaked,
    [],
    `Internal exports leaked into hsr-runtime.d.ts: ${leaked.join(', ')}`
  );

  return `${oliverExports.size} decls, ${oliverInterfaces.size} interfaces (${totalMembers} members AST-matched), ${expectedGlobals.length} globals`;
});

// =============================================================================
// Suite 4: Live interceptor-rules.ts validator checks
// =============================================================================
runSuite(
  'Suite 4: Real host-script-core interceptor-rules.ts validation',
  () => {
    const rulesPath = path.join(
      REPO_ROOT,
      'js_libraries/host-script-core/src/interceptor-rules.ts'
    );
    const protoPath = path.join(
      REPO_ROOT,
      'js_libraries/host-script-core/src/protocol.ts'
    );
    assert.ok(fs.existsSync(rulesPath), `Missing ${rulesPath}`);

    const ts = loadTypescriptModule(findTscBin());
    assert.ok(ts, 'Unable to load typescript compiler module from TSC_BIN');

    const transpile = (filePath) =>
      ts.transpileModule(fs.readFileSync(filePath, 'utf8'), {
        compilerOptions: {
          module: ts.ModuleKind.CommonJS,
          target: ts.ScriptTarget.ES2022,
        },
      }).outputText;

    const protoMod = { exports: {} };
    vm.runInNewContext(transpile(protoPath), {
      module: protoMod,
      exports: protoMod.exports,
    });

    const rulesMod = { exports: {} };
    vm.runInNewContext(transpile(rulesPath), {
      module: rulesMod,
      exports: rulesMod.exports,
      require: (id) => {
        if (id.includes('protocol')) return protoMod.exports;
        throw new Error(`Unexpected require: ${id}`);
      },
    });

    const { InterceptKind } = protoMod.exports;
    const {
      createInterceptorValidator,
      validateOnArgs,
      accepts,
      supportsNext,
    } = rulesMod.exports;

    // Capture the production intrinsics in the same realm as the test values.
    const intrinsicsPath = path.join(path.dirname(rulesPath), 'intrinsics.ts');
    const intrinsicsExports = {};
    vm.compileFunction(transpile(intrinsicsPath), ['exports'], {
      filename: intrinsicsPath,
    })(intrinsicsExports);
    const intrinsics = intrinsicsExports.captureIntrinsics();

    assert.throws(
      () =>
        validateOnArgs(intrinsics, [
          'view.created',
          () => {},
          { replay: false },
        ]),
      TypeError
    );
    assert.doesNotThrow(() =>
      validateOnArgs(intrinsics, ['view.created', () => {}])
    );

    assert.equal(accepts('ui', InterceptKind.ViewLoadTemplate), true);
    assert.equal(accepts('bts', InterceptKind.ViewLoadTemplate), false);
    assert.equal(accepts('bts', InterceptKind.JsbCall), true);
    assert.equal(accepts('ui', InterceptKind.ResourceFetch), true);
    assert.equal(accepts('mts', InterceptKind.ViewCreated), true);
    assert.equal(supportsNext(InterceptKind.ViewCreated), false);
    for (const kind of [
      InterceptKind.ViewCreate,
      InterceptKind.ViewLoadTemplate,
      InterceptKind.ViewUpdateMetaData,
      InterceptKind.ViewUpdateViewport,
      InterceptKind.ResourceFetch,
      InterceptKind.JsbCall,
      InterceptKind.JsbResolveModule,
      InterceptKind.JsbResult,
      InterceptKind.JsbCallback,
    ]) {
      assert.equal(
        supportsNext(kind),
        true,
        `Expected supportsNext=true for kind ${kind}`
      );
    }

    const validator = createInterceptorValidator(intrinsics);
    const okBuf = new ArrayBuffer(8);
    assert.ok(
      validator.applyPatch(
        InterceptKind.ViewLoadTemplate,
        {
          url: 'hsr://a.js',
          source: { kind: 'bytes', bytes: okBuf },
          initialData: null,
        },
        { source: { kind: 'bundle' } },
        {}
      )
    );
    assert.equal(
      validator.applyPatch(
        InterceptKind.ViewLoadTemplate,
        { source: { kind: 'bytes', bytes: new Uint8Array(8) } },
        { source: { kind: 'bundle' } },
        {}
      ),
      false
    );
    assert.ok(
      validator.applyPatch(
        InterceptKind.ViewUpdateViewport,
        { width: 0x40000000 | 720 | 0 },
        {},
        {}
      )
    );
    assert.equal(
      validator.applyPatch(
        InterceptKind.ViewUpdateViewport,
        { width: 0xc0000000 | 720 | 0 },
        {},
        {}
      ),
      false
    );
    assert.equal(validator.validResourceMock({ bytes: okBuf }), true);
    const otherRealmBuffer = vm.runInNewContext('new ArrayBuffer(8)');
    assert.equal(
      validator.validResourceMock({ bytes: otherRealmBuffer }),
      true
    );
    for (const bytes of [
      new Uint8Array(okBuf),
      new DataView(okBuf),
      new SharedArrayBuffer(8),
    ]) {
      assert.equal(validator.validResourceMock({ bytes }), false);
    }
    assert.equal(
      validator.validResourceMock({ bytes: new ArrayBuffer(0) }),
      false
    );
    assert.ok(
      validator.applyPatch(
        InterceptKind.ResourceFetch,
        { url: 'https://example.com/a.js' },
        {},
        {}
      )
    );

    const jsbOrig = {
      args: ['x', { callback: 1 }],
      callbackIndices: [1],
      opaqueIndices: [],
    };
    assert.ok(
      validator.applyPatch(
        InterceptKind.JsbCall,
        { args: ['y', { callback: 1 }], context: { k: 1 } },
        jsbOrig,
        {}
      )
    );
    assert.equal(
      validator.applyPatch(
        InterceptKind.JsbCall,
        { args: ['y', { callback: 99 }] },
        jsbOrig,
        {}
      ),
      false
    );
    assert.equal(validator.validModuleMock({ methods: ['call'] }), true);
    assert.equal(validator.validModuleMock({ methods: [] }), false);
    const resPatch = {};
    assert.ok(
      validator.applyPatch(
        InterceptKind.JsbResult,
        { value: undefined },
        {},
        resPatch
      )
    );
    assert.ok(
      Object.prototype.hasOwnProperty.call(resPatch, 'value') &&
        resPatch.value === undefined
    );

    return '10 event rules + MeasureSpec + ArrayBuffer + JSB slot & undefined verified';
  }
);

// =============================================================================
// Suite 5: Live C++ runtime & CDP error-code sync
// =============================================================================
runSuite(
  'Suite 5: Live error-code sync (host_script_constants.h + CDP Android)',
  () => {
    const constantsPath = path.join(
      REPO_ROOT,
      'core/shell/host_script/runtime/host_script_constants.h'
    );
    const cdpAndroidPath = path.join(
      REPO_ROOT,
      'devtool/lynx_devtool/agent/android/global_devtool_hsr_android.cc'
    );
    const stubPath = path.join(
      REPO_ROOT,
      'core/shell/host_script/runtime/process_runtime_init_stub.cc'
    );
    assert.ok(fs.existsSync(constantsPath), `Missing ${constantsPath}`);
    assert.ok(fs.existsSync(cdpAndroidPath), `Missing ${cdpAndroidPath}`);

    const dtsText = fs.readFileSync(
      path.join(SKILL_DIR, 'references/typings/hsr-runtime.d.ts'),
      'utf8'
    );
    const docText = fs.readFileSync(
      path.join(SKILL_DIR, 'references/api-guide.md'),
      'utf8'
    );

    const constText = fs.readFileSync(constantsPath, 'utf8');
    const cppCodes = [];
    for (const m of constText.matchAll(
      /kHostScriptErr[A-Za-z0-9_]+\[\]\s*=\s*"([A-Z0-9_]+)"/g
    )) {
      if (!INTENTIONALLY_OMITTED_CPP_ERRORS.has(m[1])) cppCodes.push(m[1]);
    }
    assert.ok(
      cppCodes.length >= 25,
      `Expected >=25 C++ runtime error codes, found ${cppCodes.length}`
    );
    for (const code of cppCodes) {
      assert.ok(
        dtsText.includes(`'${code}'`),
        `Runtime error code ${code} missing in hsr-runtime.d.ts`
      );
      assert.ok(
        docText.includes(`\`${code}\``),
        `Runtime error code ${code} missing in api-guide.md`
      );
    }

    const cdpText =
      fs.readFileSync(cdpAndroidPath, 'utf8') +
      '\n' +
      fs.readFileSync(stubPath, 'utf8');
    const expectedCdpCodes = [
      'HSR_DEBUG_LIBRARY_REQUIRED',
      'HSR_DEBUG_DISABLED',
      'HSR_LOAD_IN_PROGRESS',
      'HSR_SOURCE_LOAD_TIMEOUT',
      'HSR_SOURCE_LOAD_FAILED',
      'INVALID_SCRIPT_URL',
      'HSR_LOAD_FAILED',
      'INVALID_SCRIPT_SOURCE',
    ];
    for (const code of expectedCdpCodes) {
      assert.ok(
        cdpText.includes(`"${code}"`),
        `Expected ${code} in Android CDP/stub source`
      );
      assert.ok(
        dtsText.includes(`'${code}'`),
        `CDP error code ${code} missing in hsr-runtime.d.ts`
      );
      assert.ok(
        docText.includes(`\`${code}\``),
        `CDP error code ${code} missing in api-guide.md`
      );
    }

    assert.ok(
      cdpText.includes('request.source.empty() ? "void 0;"'),
      'Expected empty expression -> void 0; in CDP source'
    );
    assert.ok(
      docText.includes('void 0;'),
      'api-guide.md should document empty expression -> void 0;'
    );

    return `${cppCodes.length} runtime codes + ${expectedCdpCodes.length} CDP codes in sync`;
  }
);

// =============================================================================
// Suite 6: Trigger & behavior eval schema and coverage checks
// =============================================================================
runSuite(
  'Suite 6: Trigger & behavior eval schema and boundary coverage',
  () => {
    const triggerData = JSON.parse(
      fs.readFileSync(path.join(SKILL_DIR, 'evals/trigger-evals.json'), 'utf8')
    );
    const behaviorData = JSON.parse(
      fs.readFileSync(path.join(SKILL_DIR, 'evals/behavior-evals.json'), 'utf8')
    );

    assert.equal(triggerData.skill, 'lynx-host-script-runtime');
    assert.ok(
      Array.isArray(triggerData.cases) && triggerData.cases.length >= 16
    );

    const pos = triggerData.cases.filter((c) => c.should_trigger === true);
    const neg = triggerData.cases.filter((c) => c.should_trigger === false);
    assert.ok(
      pos.length >= 10,
      `Expected >=10 positive triggers, got ${pos.length}`
    );
    assert.ok(
      neg.length >= 6,
      `Expected >=6 negative triggers, got ${neg.length}`
    );

    const ids = new Set();
    for (const c of triggerData.cases) {
      assert.ok(!ids.has(c.id), `Duplicate trigger id: ${c.id}`);
      ids.add(c.id);
      assert.ok(typeof c.query === 'string' && c.query.length >= 15);
      assert.doesNotMatch(
        c.query,
        /hsrFramework|Framework Realm|HostScriptPlatformHooks/i
      );
    }

    const naturalNoHsr = pos.filter((c) => !/\bHSR\b/i.test(c.query));
    assert.ok(
      naturalNoHsr.length >= 2,
      'Expected >=2 positive trigger queries without literal HSR acronym'
    );

    assert.equal(behaviorData.skill, 'lynx-host-script-runtime');
    assert.ok(
      Array.isArray(behaviorData.cases) && behaviorData.cases.length >= 8
    );
    const bIds = new Set();
    for (const b of behaviorData.cases) {
      assert.ok(!bIds.has(b.id), `Duplicate behavior id: ${b.id}`);
      bIds.add(b.id);
      assert.ok(Array.isArray(b.must_include) && b.must_include.length >= 2);
      assert.ok(
        Array.isArray(b.must_not_include) && b.must_not_include.length >= 1
      );
    }

    return `${pos.length} pos + ${neg.length} neg triggers (${naturalNoHsr.length} without HSR acronym), ${behaviorData.cases.length} behavior rubrics`;
  }
);

const failed = results.filter((r) => !r.ok);
console.log(
  `\nSummary: ${results.length - failed.length}/${
    results.length
  } suites passed.`
);
if (failed.length > 0) {
  process.exit(1);
}
