// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const assert = require('assert');
const { spawn } = require('child_process');
const { mkdtemp, rm, writeFile } = require('fs/promises');
const { createServer } = require('http');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

function delay(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function waitUntil(check, { timeoutMs = 15000, intervalMs = 50, label }) {
  const deadline = Date.now() + timeoutMs;
  let lastError;
  while (Date.now() < deadline) {
    try {
      const value = await check();
      if (value) {
        return value;
      }
    } catch (error) {
      lastError = error;
    }
    await delay(intervalMs);
  }
  throw new Error(
    `timed out waiting for ${label}${
      lastError ? `: ${lastError.message || lastError}` : ''
    }`
  );
}

async function runChildScript(packageRoot, scriptSource) {
  return new Promise((resolve, reject) => {
    const child = spawn(process.execPath, ['-e', scriptSource], {
      cwd: packageRoot,
      stdio: ['ignore', 'pipe', 'pipe'],
    });
    let stdout = '';
    let stderr = '';
    const timer = setTimeout(() => {
      child.kill('SIGKILL');
      reject(
        new Error(
          `child script timed out\nstdout:\n${stdout}\nstderr:\n${stderr}`
        )
      );
    }, 30000);
    child.stdout.on('data', (chunk) => {
      stdout += chunk.toString();
    });
    child.stderr.on('data', (chunk) => {
      stderr += chunk.toString();
    });
    child.on('error', (error) => {
      clearTimeout(timer);
      reject(error);
    });
    child.on('close', (code, signal) => {
      clearTimeout(timer);
      if (signal !== null || code !== 0) {
        reject(
          new Error(
            `child script exited with code=${code} signal=${signal}\nstdout:\n${stdout}\nstderr:\n${stderr}`
          )
        );
        return;
      }
      resolve({ stdout, stderr });
    });
  });
}

async function testUninstalledState(packageRoot) {
  const entry = path.join(packageRoot, 'dist', 'index.js');
  await runChildScript(
    packageRoot,
    `
    const assert = require('assert');
    const { LynxHostScript } = require(${JSON.stringify(entry)});
    (async () => {
      assert.strictEqual(LynxHostScript.isInstalled(), false);
      await assert.rejects(
        () => LynxHostScript.evaluate('1 + 1'),
        /HSR runtime is not connected/
      );
      await assert.rejects(
        () => LynxHostScript.loadScript('globalThis.x = 1;'),
        /HSR runtime is not connected/
      );
      await assert.rejects(
        () => LynxHostScript.evaluate('1', { thread: 'invalid' }),
        /unsupported Host Script thread/
      );
    })().catch((err) => {
      console.error(err);
      process.exit(1);
    });
    `
  );
}

async function testTemplateRedirect({
  view,
  LynxHostScript,
  fetchBuffer,
  templateUrl,
  errors,
}) {
  const template = await fetchBuffer(templateUrl);
  let redirectedLoads = 0;
  let failedResponse;
  const server = createServer((request, response) => {
    if (request.url === '/template') {
      redirectedLoads++;
      response.end(template);
    } else if (request.url === '/empty') {
      response.end();
    } else {
      failedResponse = response;
    }
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const baseUrl = `http://127.0.0.1:${server.address().port}`;
  const redirectFrom = 'node-lynx://redirect-template';
  const redirectTo = async (path) => {
    const destination = `${baseUrl}${path}`;
    await LynxHostScript.evaluate(
      `globalThis.__redirect = ${JSON.stringify({
        viewId: view.viewId,
        from: redirectFrom,
        to: destination,
      })}; void 0;`,
      { thread: 'ui' }
    );
    return destination;
  };

  try {
    const url = await redirectTo('/template');
    await view.loadTemplate(Buffer.from('replaced by interceptor'), {
      url: redirectFrom,
      initialData: { count: 3 },
      globalProps: { hsrMode: 'redirected' },
      readOnly: true,
      enableRecycleTemplateBundle: true,
    });
    await view.waitForFrame();
    assert.strictEqual(redirectedLoads, 1);
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).url`,
        { thread: 'ui' }
      ),
      url
    );

    await redirectTo('/empty');
    await assert.rejects(
      view.loadTemplate(template, { url: redirectFrom }),
      /empty or invalid template response/
    );

    await redirectTo('/missing');
    const rejected = assert.rejects(
      view.loadTemplate(template, { url: redirectFrom }),
      /Failed to fetch template .*missing.*404/
    );
    try {
      await waitUntil(() => failedResponse, {
        label: 'pending replacement download',
      });
      await view.loadTemplate(template, { url: templateUrl });
    } finally {
      failedResponse?.writeHead(404).end();
      await rejected;
    }
    await waitUntil(
      () =>
        errors.some(
          (error) => error.includes('/missing') && error.includes('404')
        ),
      { label: 'view error for failed replacement download' }
    );
  } finally {
    server.closeAllConnections();
    await new Promise((resolve) => server.close(resolve));
  }
}

async function testProgrammaticRuntime({
  packageRoot,
  templateUrl,
  bindsCount,
}) {
  const { HeadlessLynxView, LynxHostScript } = require(path.join(
    packageRoot,
    'dist',
    'index.js'
  ));
  const { fetchBuffer } = require(path.join(
    packageRoot,
    'dist',
    'headless-lynx-view.js'
  ));

  const tempDir = await mkdtemp(path.join(os.tmpdir(), 'node-lynx-hsr-'));
  try {
    const fixtureFile = path.join(tempDir, 'sample.txt');
    const scriptFile = path.join(tempDir, 'remote_script.js');
    await writeFile(fixtureFile, 'hello-hsr-resource', 'utf8');
    await writeFile(
      scriptFile,
      'globalThis.__loadedFromUrl = "file-url-ok";',
      'utf8'
    );

    // Install WITHOUT calling LynxEnv.init() to prove headless HSR works
    // independently of DevTool (including resources.readText and threads).
    LynxHostScript.install({ resourceRoot: tempDir });
    assert.strictEqual(LynxHostScript.isInstalled(), true);
    // Repeated install is idempotent.
    LynxHostScript.install({ resourceRoot: tempDir });
    assert.strictEqual(LynxHostScript.isInstalled(), true);

    // 1. All 3 domains (bts, mts, ui): loadScript + evaluate + return types.
    for (const thread of ['bts', 'mts', 'ui']) {
      await LynxHostScript.loadScript(
        `globalThis.__domainTag = ${JSON.stringify(thread)};`,
        { thread, url: `host-script://${thread}-init.js` }
      );
      const tag = await LynxHostScript.evaluate('globalThis.__domainTag', {
        thread,
      });
      assert.strictEqual(tag, thread);

      const obj = await LynxHostScript.evaluate(
        '({ ok: true, count: 3, domain: hsrFramework.domain })',
        { thread }
      );
      assert.deepStrictEqual(obj, { ok: true, count: 3, domain: thread });

      const nilVal = await LynxHostScript.evaluate('null', { thread });
      assert.strictEqual(nilVal, null);

      const undefVal = await LynxHostScript.evaluate('undefined', { thread });
      assert.strictEqual(undefVal, undefined);
    }

    // 2. Domain replacement + failed reload preserves previous realm.
    await LynxHostScript.loadScriptFromUrl(pathToFileURL(scriptFile).href, {
      thread: 'bts',
    });
    assert.strictEqual(
      await LynxHostScript.evaluate('globalThis.__loadedFromUrl', {
        thread: 'bts',
      }),
      'file-url-ok'
    );
    await assert.rejects(
      () =>
        LynxHostScript.loadScript('throw new Error("boom-reload");', {
          thread: 'bts',
          url: 'host-script://bad-reload.js',
        }),
      /boom-reload/
    );
    assert.strictEqual(
      await LynxHostScript.evaluate('globalThis.__loadedFromUrl', {
        thread: 'bts',
      }),
      'file-url-ok'
    );

    // 3. Cross-domain thread scheduling (bts -> ui and bts -> mts).
    await LynxHostScript.evaluate(
      `
      globalThis.__crossResult = null;
      runOnUIThread(() => ({ uiDomain: hsrFramework.domain }))
        .then((res) => { globalThis.__crossResult = res; });
      void 0;
      `,
      { thread: 'bts' }
    );
    const crossResult = await waitUntil(
      () =>
        LynxHostScript.evaluate('globalThis.__crossResult', {
          thread: 'bts',
          debug: true,
        }),
      { label: 'cross-thread runOnUIThread result' }
    );
    assert.deepStrictEqual(crossResult, { uiDomain: 'ui' });

    // 4. Local resources.readText / readBytes + path-traversal protection.
    await LynxHostScript.evaluate(
      `
      globalThis.__resText = null;
      globalThis.__resBytesLen = null;
      globalThis.__resErr = null;
      resources.readText('sample.txt').then((t) => { globalThis.__resText = t; });
      resources.readBytes('sample.txt').then((b) => { globalThis.__resBytesLen = b.byteLength; });
      resources.readText('../outside.txt').catch((e) => { globalThis.__resErr = e.code || String(e); });
      void 0;
      `,
      { thread: 'ui' }
    );
    await waitUntil(
      () =>
        LynxHostScript.evaluate(
          'Boolean(globalThis.__resText && globalThis.__resBytesLen && globalThis.__resErr)',
          { thread: 'ui', debug: true }
        ),
      { label: 'resources.readText/readBytes results' }
    );
    assert.strictEqual(
      await LynxHostScript.evaluate('globalThis.__resText', { thread: 'ui' }),
      'hello-hsr-resource'
    );
    assert.strictEqual(
      await LynxHostScript.evaluate('globalThis.__resBytesLen', {
        thread: 'ui',
      }),
      Buffer.byteLength('hello-hsr-resource')
    );
    assert.ok(
      await LynxHostScript.evaluate('globalThis.__resErr', { thread: 'ui' })
    );

    // 5. UI-domain View lifecycle, registry, interception, and commands.
    await LynxHostScript.loadScript(
      `
      globalThis.__createdIds = [];
      globalThis.__lifecycle = [];
      globalThis.__loadEvents = [];
      globalThis.__metaEvents = [];
      globalThis.__viewportEvents = [];

      interceptor.on('view.created', (view) => {
        globalThis.__createdIds.push(view.viewId);
        view
          .on('loadSuccess', () => globalThis.__lifecycle.push(['loadSuccess', view.viewId]))
          .on('firstScreen', () => globalThis.__lifecycle.push(['firstScreen', view.viewId]))
          .on('dataUpdated', () => globalThis.__lifecycle.push(['dataUpdated', view.viewId]))
          .on('destroyed', () => globalThis.__lifecycle.push(['destroyed', view.viewId]));
      });

      interceptor.on('view.loadTemplate', (event, chain) => {
        globalThis.__loadEvents.push({
          viewId: event.viewId,
          origin: event.origin,
          url: event.request.url,
          kind: event.request.source && event.request.source.kind,
        });
        const redirect = globalThis.__redirect;
        if (redirect?.viewId === event.viewId &&
            event.request.source.kind === 'bytes' &&
            [redirect.from, redirect.to].includes(event.request.url)) {
          return chain.finalize({ url: redirect.to, source: { kind: 'url' } });
        }
        return chain.proceed();
      });

      interceptor.on('view.updateMetaData', (event, chain) => {
        globalThis.__metaEvents.push({
          viewId: event.viewId,
          origin: event.origin,
          hasUpdateData: Boolean(event.request.updateData),
          hasGlobalProps: Boolean(event.request.globalProps),
        });
        if (!event.request.updateData && event.request.globalProps?.locale === 'en-US') {
          return chain.finalize({ globalProps: { locale: 'zh-CN' } });
        }
        return chain.proceed();
      });

      interceptor.on('view.updateViewport', (event, chain) => {
        globalThis.__viewportEvents.push({
          viewId: event.viewId,
          origin: event.origin,
          width: event.request.width,
          height: event.request.height,
        });
        return chain.proceed();
      });
      `,
      { thread: 'ui', url: 'host-script://ui-hooks.js' }
    );

    // 6. BTS-domain JSB module resolution + call mocking (multi-view check).
    await LynxHostScript.loadScript(
      `
      globalThis.__jsbCalls = [];
      interceptor.on('jsb.resolveModule', (event, chain) => {
        if (event.module === 'NodeHsrReporter') {
          return chain.mock({ methods: ['report'] });
        }
        if (event.module === 'NodeHsrMockModule' && event.viewId === globalThis.__mockViewId) {
          return chain.mock({ methods: ['echo'] });
        }
        return chain.proceed();
      });
      interceptor.on('jsb.call', (event, chain) => {
        if (event.module === 'NodeHsrReporter' && event.method === 'report') {
          globalThis.__jsbCalls.push({
            viewId: event.viewId,
            module: event.module,
            method: event.method,
            arg0: event.args && event.args[0],
          });
          return chain.mock({ returnValue: null });
        }
        if (event.module === 'NodeHsrMockModule' && event.method === 'echo') {
          return chain.mock({ returnValue: 'mocked ' + event.args[0] });
        }
        return chain.proceed();
      });
      `,
      { thread: 'bts', url: 'host-script://jsb-hooks.js' }
    );

    const errors = [];
    const viewOptions = {
      width: 390,
      height: 844,
      devicePixelRatio: 2,
      timeoutMs: 30000,
      groupName: 'host-script-review',
      onErrorOccurred: (_level, _code, message) => errors.push(message),
    };
    const view1 = new HeadlessLynxView(viewOptions);
    const firstId = view1.viewId;
    let view2;
    try {
      assert.strictEqual(typeof view1.viewId, 'string');
      assert.ok(view1.viewId.length > 0, 'view1.viewId must be non-empty');

      await view1.loadTemplateFromUrl(templateUrl, {
        initialData: { count: 0 },
        globalProps: { hsrMode: 'test' },
      });
      await view1.waitForFrame();

      const listedIds = await LynxHostScript.evaluate(
        'lynxViews.list().map((v) => v.viewId)',
        { thread: 'ui' }
      );
      assert.ok(listedIds.includes(view1.viewId));

      const viewUrl = await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view1.viewId)}).url`,
        { thread: 'ui' }
      );
      assert.strictEqual(viewUrl, templateUrl);

      const loadEvents = await LynxHostScript.evaluate(
        'globalThis.__loadEvents',
        { thread: 'ui' }
      );
      assert.ok(
        loadEvents.some(
          (e) =>
            e.viewId === view1.viewId &&
            e.origin === 'host' &&
            e.url === templateUrl
        ),
        `expected host loadTemplate event for view ${
          view1.viewId
        }, got ${JSON.stringify(loadEvents)}`
      );

      view1.updateGlobalProps({ locale: 'en-US' });
      await waitUntil(
        async () => {
          view1.evaluateScript(
            'node-lynx://hsr-global-props.js',
            [
              '(() => {',
              '  globalThis.__hsrFirstAppId = currentAppId;',
              '  const app = multiApps[currentAppId];',
              '  app.NativeModules.NodeHsrReporter.report(app.lynx.__globalProps.locale);',
              '})();',
            ].join('\n')
          );
          const calls = await LynxHostScript.evaluate('globalThis.__jsbCalls', {
            thread: 'bts',
            debug: true,
          });
          return calls.some((c) => c.viewId === firstId && c.arg0 === 'zh-CN');
        },
        { label: 'patched global props in the page BTS runtime' }
      );

      // Host updateData -> observed with origin 'host'.
      view1.updateData({ count: 1 });
      await waitUntil(
        async () => {
          const events = await LynxHostScript.evaluate(
            'globalThis.__metaEvents',
            { thread: 'ui', debug: true }
          );
          return events.some(
            (e) => e.viewId === view1.viewId && e.origin === 'host'
          );
        },
        { label: 'host updateMetaData interception' }
      );

      // Host-script commands -> updateMetaData, sendGlobalEvent, updateViewport.
      const commandResults = await LynxHostScript.evaluate(
        `(() => {
          const v = lynxViews.get(${JSON.stringify(view1.viewId)});
          const EXACTLY = 0x40000000;
          return [
            v.updateMetaData({ updateData: { count: 2 }, globalProps: { fromHsr: true } }),
            v.sendGlobalEvent('hsrTestEvent', { ok: true }),
            v.updateViewport({ width: EXACTLY | 320, height: EXACTLY | 640, needLayout: true }),
          ];
        })()`,
        { thread: 'ui' }
      );
      assert.deepStrictEqual(commandResults, [true, true, true]);

      await waitUntil(
        async () => {
          const metaEvents = await LynxHostScript.evaluate(
            'globalThis.__metaEvents',
            { thread: 'ui', debug: true }
          );
          const vpEvents = await LynxHostScript.evaluate(
            'globalThis.__viewportEvents',
            { thread: 'ui', debug: true }
          );
          return (
            metaEvents.some(
              (e) => e.viewId === view1.viewId && e.origin === 'host-script'
            ) &&
            vpEvents.some(
              (e) => e.viewId === view1.viewId && e.origin === 'host-script'
            )
          );
        },
        { label: 'host-script updateMetaData/updateViewport interception' }
      );

      const screenshot = await view1.screenshot({ settleMs: 0 });
      assert.strictEqual(screenshot.readUInt32BE(16), 320);
      assert.strictEqual(screenshot.readUInt32BE(20), 640);

      // Only templates that bind count must emit a dataUpdated callback.
      // Submitting an update to an unrelated field need not change the page.
      await waitUntil(
        async () => {
          const lc = await LynxHostScript.evaluate('globalThis.__lifecycle', {
            thread: 'ui',
            debug: true,
          });
          const names = lc
            .filter((entry) => entry[1] === view1.viewId)
            .map((entry) => entry[0]);
          return (
            names.includes('loadSuccess') &&
            names.includes('firstScreen') &&
            (!bindsCount || names.includes('dataUpdated'))
          );
        },
        { label: 'view1 lifecycle events' }
      );

      // Multi-view BTS JSB interception check (also guards QuickJS memory scope).
      view2 = new HeadlessLynxView(viewOptions);
      // The Host Script command reaches the native fetcher from the UI queue.
      const accepted = await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view2.viewId)})` +
          `.loadURL(${JSON.stringify(templateUrl)})`,
        { thread: 'ui' }
      );
      assert.strictEqual(accepted, true);
      await waitUntil(
        async () => {
          const events = await LynxHostScript.evaluate(
            'globalThis.__loadEvents',
            { thread: 'ui' }
          );
          return events.some(
            (e) =>
              e.viewId === view2.viewId &&
              e.origin === 'host-script' &&
              e.url === templateUrl &&
              e.kind === 'url'
          );
        },
        { label: 'Host Script URL load interception' }
      );
      await view2.waitForFrame();

      // The group shares a BTS global scope. Use the first page's saved app ID
      // after the second load makes its app the current one.
      await LynxHostScript.evaluate(
        `globalThis.__mockViewId = ${JSON.stringify(firstId)}; void 0;`,
        { thread: 'bts' }
      );
      view1.evaluateScript(
        'node-lynx://hsr-jsb-1.js',
        [
          '(() => {',
          '  const modules = multiApps[globalThis.__hsrFirstAppId].NativeModules;',
          "  modules.NodeHsrReporter.report(modules.NodeHsrMockModule.echo('v1'));",
          '})();',
        ].join('\n')
      );
      view2.evaluateScript(
        'node-lynx://hsr-jsb-2.js',
        [
          '(() => {',
          '  const modules = multiApps[currentAppId].NativeModules;',
          '  modules.NodeHsrReporter.report(typeof modules.NodeHsrMockModule?.echo);',
          '})();',
        ].join('\n')
      );

      const jsbCalls = await waitUntil(
        async () => {
          const calls = await LynxHostScript.evaluate('globalThis.__jsbCalls', {
            thread: 'bts',
            debug: true,
          });
          return calls.some((c) => c.viewId === view2.viewId) &&
            calls.some((c) => c.viewId === firstId && c.arg0 === 'mocked v1')
            ? calls
            : null;
        },
        { label: 'multi-view BTS jsb.call interception' }
      );
      assert.ok(
        jsbCalls.some((c) => c.viewId === view2.viewId && c.arg0 === 'undefined'),
        `unexpected view2 scoped JSB mock in ${JSON.stringify(jsbCalls)}`
      );

      await testTemplateRedirect({
        view: view2,
        LynxHostScript,
        fetchBuffer,
        templateUrl,
        errors,
      });
    } finally {
      view2?.destroy();
      view1.destroy();
    }

    // Destroyed view is unregistered and emits destroyed lifecycle event.
    await waitUntil(
      async () => {
        const present = await LynxHostScript.evaluate(
          `Boolean(lynxViews.get(${JSON.stringify(firstId)}))`,
          { thread: 'ui', debug: true }
        );
        const lc = await LynxHostScript.evaluate('globalThis.__lifecycle', {
          thread: 'ui',
          debug: true,
        });
        return (
          !present &&
          lc.some((entry) => entry[0] === 'destroyed' && entry[1] === firstId)
        );
      },
      { label: 'view1 destroy cleanup' }
    );
  } finally {
    await rm(tempDir, { recursive: true, force: true });
  }
}

async function runHostScriptRuntimeTests({ packageRoot, templateUrl }) {
  const countFixture = process.env.NODE_LYNX_HSR_COUNT_TEMPLATE;
  await testUninstalledState(packageRoot);
  await testProgrammaticRuntime({
    packageRoot,
    templateUrl: countFixture
      ? pathToFileURL(path.resolve(countFixture)).href
      : templateUrl,
    bindsCount: Boolean(countFixture),
  });
}

module.exports = { runHostScriptRuntimeTests };
