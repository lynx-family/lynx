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
  template,
  templateUrl,
  errors,
}) {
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

async function testTemplateFetchResponse({
  HeadlessLynxView,
  LynxHostScript,
  defaultResourceFetcher,
  template,
}) {
  const from = 'node-lynx://custom-template';
  const to = 'https://example.test/custom-template';
  const missing = 'https://example.test/missing-template';
  const bytes = new Uint8Array(template.length + 2);
  bytes.set(template, 1);
  const errors = [];
  const view = new HeadlessLynxView({
    resourceFetcher(url, type, callback) {
      if (url === to) {
        callback(null, bytes.subarray(1, -1));
      } else if (url === missing) {
        callback('404 from custom fetcher', null);
      } else {
        defaultResourceFetcher(url, type, callback);
      }
    },
    onErrorOccurred: (_level, _code, message) => errors.push(message),
  });
  try {
    await LynxHostScript.evaluate(
      `globalThis.__redirect = ${JSON.stringify({
        viewId: view.viewId,
        from,
        to,
      })}; void 0;`,
      { thread: 'ui' }
    );
    await view.loadTemplate(Buffer.from('replaced by interceptor'), {
      url: from,
    });
    await view.waitForFrame();

    const countLoads = () =>
      LynxHostScript.evaluate(
        `globalThis.__lifecycle.filter(([name, id]) => name === 'loadSuccess' &&
          id === ${JSON.stringify(view.viewId)}).length`,
        { thread: 'ui' }
      );
    const loadsBeforeReload = await waitUntil(countLoads, {
      label: 'custom template load',
    });
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).reloadTemplate()`,
        { thread: 'ui' }
      ),
      true
    );
    await waitUntil(async () => (await countLoads()) > loadsBeforeReload, {
      label: 'Host Script template reload',
    });
    await view.waitForFrame();

    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).loadURL(${JSON.stringify(
          missing
        )})`,
        { thread: 'ui' }
      ),
      true
    );
    await waitUntil(
      () =>
        errors.some((message) => message.includes('404 from custom fetcher')),
      { label: 'string error from the Host Script URL fetcher' }
    );
  } finally {
    view.destroy();
  }
}

async function testNativeModuleViewAndAsyncCallback({
  HeadlessLynxView,
  LynxHostScript,
  template,
  templateUrl,
}) {
  const view = new HeadlessLynxView({
    width: 160,
    height: 240,
    devicePixelRatio: 1,
    timeoutMs: 30000,
    nativeModules: {
      HostAsyncMod: {
        ping(value, cb) {
          setTimeout(() => cb(`host:${value}`), 10);
        },
      },
    },
  });
  try {
    assert.strictEqual(typeof view.viewId, 'string');
    assert.ok(view.viewId.length > 0);
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `Boolean(lynxViews.get(${JSON.stringify(view.viewId)}))`,
        { thread: 'ui' }
      ),
      true
    );

    await LynxHostScript.evaluate(
      `
      globalThis.__asyncCbSub = interceptor.on('jsb.callback', async (event, chain) => {
        if (event.module === 'HostAsyncMod' && event.method === 'ping') {
          await Promise.resolve();
          return chain.finalize({ args: ['patched:' + event.args[0]] });
        }
        return chain.proceed();
      });
      void 0;
      `,
      { thread: 'bts' }
    );

    await view.loadTemplate(template, { url: templateUrl });
    await view.waitForFrame();

    // Update viewport on a HostModuleView (nativeModules-backed) via HSR.
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)})` +
          '.updateViewport({ width: 0x40000000 | 200, height: 0x40000000 | 300, needLayout: true })',
        { thread: 'ui' }
      ),
      true
    );
    await waitUntil(
      () => {
        const frame = view.captureFrame();
        return frame.width === 200 && frame.height === 300;
      },
      { label: 'HostModuleView viewport resize via HSR' }
    );

    view.evaluateScript(
      'node-lynx://hsr-async-cb.js',
      [
        '(() => {',
        '  const modules = multiApps[currentAppId].NativeModules;',
        "  modules.HostAsyncMod.ping('ok', (value) => modules.NodeHsrReporter.report(value));",
        '})();',
      ].join('\n')
    );
    await waitUntil(
      async () => {
        const calls = await LynxHostScript.evaluate('globalThis.__jsbCalls', {
          thread: 'bts',
          debug: true,
        });
        return calls.some(
          (c) => c.viewId === view.viewId && c.arg0 === 'patched:host:ok'
        );
      },
      { label: 'async jsb.callback Promise interception on HostModuleView' }
    );
  } finally {
    await LynxHostScript.evaluate(
      'globalThis.__asyncCbSub?.dispose(); delete globalThis.__asyncCbSub; void 0;',
      { thread: 'bts' }
    ).catch(() => {});
    view.destroy();
  }
}

async function testLegacyAddonTemplateTimeout(packageRoot) {
  const helper = path.join(packageRoot, 'dist', 'headless-lynx-view.js');
  await runChildScript(
    packageRoot,
    `
    const assert = require('assert');
    const { loadTemplateWithTimeout } = require(${JSON.stringify(helper)});
    (async () => {
      const legacyAddon = {
        _loadTemplate() {
          return new Promise(() => {});
        },
      };
      await assert.rejects(
        () => loadTemplateWithTimeout(legacyAddon, Buffer.from('x'), { url: 'legacy://a' }, 30),
        /loadTemplate timed out after 30ms/
      );

      const throwingCancelAddon = {
        _loadTemplate() {
          return new Promise(() => {});
        },
        _cancelTemplateFetch() {
          throw new Error('cancel boom');
        },
      };
      await assert.rejects(
        () => loadTemplateWithTimeout(throwingCancelAddon, Buffer.from('x'), { url: 'legacy://b' }, 30),
        /loadTemplate timed out after 30ms/
      );
    })().catch((err) => {
      console.error(err);
      process.exit(1);
    });
    `
  );
}

async function testStuckScriptsTimeoutAndExit(packageRoot) {
  const entry = path.join(packageRoot, 'dist', 'index.js');
  // Child script does NOT call process.exit() on success: if timeout fails to
  // Unref() the dispatcher or fails to interrupt BTS/MTS, runChildScript hangs.
  await runChildScript(
    packageRoot,
    `
    const assert = require('assert');
    const { LynxHostScript } = require(${JSON.stringify(entry)});
    (async () => {
      LynxHostScript.install();
      await LynxHostScript.loadScript('globalThis.keep = "v1";', { thread: 'bts' });

      await assert.rejects(
        () => LynxHostScript.loadScript('while (true) {}', { thread: 'bts', timeoutMs: 80 }),
        /LynxHostScript\\.loadScript timed out after 80ms/
      );
      // Interrupted load must release load_ so subsequent loadScript/evaluate succeed.
      assert.strictEqual(
        await LynxHostScript.evaluate('globalThis.keep', { thread: 'bts', timeoutMs: 2000 }),
        'v1'
      );
      await LynxHostScript.loadScript('globalThis.keep = "v2";', { thread: 'bts', timeoutMs: 2000 });
      assert.strictEqual(
        await LynxHostScript.evaluate('globalThis.keep', { thread: 'bts', timeoutMs: 2000 }),
        'v2'
      );

      await assert.rejects(
        () => LynxHostScript.evaluate('while (true) {}', { thread: 'mts', timeoutMs: 80 }),
        /LynxHostScript\\.evaluate timed out after 80ms/
      );
      assert.strictEqual(
        await LynxHostScript.evaluate('40 + 2', { thread: 'mts', timeoutMs: 2000 }),
        42
      );
    })().catch((err) => {
      console.error(err);
      process.exit(1);
    });
    `
  );
}

async function testLoadScriptFromUrlTimeoutAbortsHttp(packageRoot) {
  const entry = path.join(packageRoot, 'dist', 'index.js');
  let closedCount = 0;
  const server = createServer((request, response) => {
    if (request.url === '/redirect') {
      response.writeHead(302, { Location: '/partial' });
      response.end();
      return;
    }
    response.writeHead(200, { 'Content-Type': 'application/javascript' });
    response.write('globalThis.__partial = ');
    response.on('close', () => {
      closedCount++;
    });
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const redirectUrl = `http://127.0.0.1:${server.address().port}/redirect`;
  try {
    // Test both fetch and http.get fallback paths; child exits naturally only
    // when the timed-out HTTP request is aborted and its socket closed.
    for (const disableFetch of [false, true]) {
      await runChildScript(
        packageRoot,
        `
        const assert = require('assert');
        ${disableFetch ? 'globalThis.fetch = undefined;' : ''}
        const { LynxHostScript } = require(${JSON.stringify(entry)});
        (async () => {
          LynxHostScript.install();
          await assert.rejects(
            () => LynxHostScript.loadScriptFromUrl(${JSON.stringify(
              redirectUrl
            )}, { timeoutMs: 80 }),
            /download .* timed out after 80ms/
          );
        })().catch((err) => {
          console.error(err);
          process.exit(1);
        });
        `
      );
    }
    await waitUntil(() => closedCount >= 2, {
      label: 'aborted HTTP connections closed on server',
    });
  } finally {
    server.closeAllConnections();
    await new Promise((resolve) => server.close(resolve));
  }
}

async function testSupersededRedirectAndConcurrentLoads({
  HeadlessLynxView,
  LynxHostScript,
  defaultResourceFetcher,
  template,
  templateUrl,
}) {
  const fromA = 'node-lynx://superseded-a';
  const toA = 'https://example.test/superseded-a';
  let completeA;
  const view = new HeadlessLynxView({
    timeoutMs: 10000,
    resourceFetcher(url, type, callback) {
      if (url === toA) {
        completeA = callback;
      } else {
        defaultResourceFetcher(url, type, callback);
      }
    },
  });
  try {
    await LynxHostScript.evaluate(
      `globalThis.__redirect = ${JSON.stringify({
        viewId: view.viewId,
        from: fromA,
        to: toA,
      })}; void 0;`,
      { thread: 'ui' }
    );
    const loadA = assert.rejects(
      view.loadTemplate(Buffer.from('placeholder'), { url: fromA }),
      /superseded by a newer load/
    );
    await waitUntil(() => typeof completeA === 'function', {
      label: 'pending redirected download A',
    });

    // Load B directly and wait until it succeeds before A finishes downloading.
    await view.loadTemplate(template, { url: templateUrl });
    await view.waitForFrame();
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).url`,
        { thread: 'ui' }
      ),
      templateUrl
    );

    // Completing A's download before its timeout must not overwrite page B.
    completeA(null, template);
    await loadA;
    await delay(100);
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).url`,
        { thread: 'ui' }
      ),
      templateUrl
    );

    // Two overlapping direct submissions settle independently in order.
    const url1 = `${templateUrl}#first`;
    const url2 = `${templateUrl}#second`;
    const [firstRes, secondRes] = await Promise.all([
      view.loadTemplate(template, { url: url1 }),
      view.loadTemplate(template, { url: url2 }),
    ]);
    assert.strictEqual(firstRes, undefined);
    assert.strictEqual(secondRes, undefined);
    await view.waitForFrame();
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).url`,
        { thread: 'ui' }
      ),
      url2
    );
  } finally {
    view.destroy();
  }
}

async function testExpiredTemplateRedirect({
  HeadlessLynxView,
  LynxHostScript,
  defaultResourceFetcher,
  template,
  templateUrl,
}) {
  const from = 'node-lynx://slow-template';
  const to = 'https://example.test/slow-template';
  let completeRedirect;
  const view = new HeadlessLynxView({
    timeoutMs: 1000,
    resourceFetcher(url, type, callback) {
      if (url === to) {
        completeRedirect = callback;
      } else {
        defaultResourceFetcher(url, type, callback);
      }
    },
  });
  try {
    await LynxHostScript.evaluate(
      `globalThis.__redirect = ${JSON.stringify({
        viewId: view.viewId,
        from,
        to,
      })}; void 0;`,
      { thread: 'ui' }
    );
    await assert.rejects(
      view.loadTemplate(template, { url: from }),
      /loadTemplate timed out/
    );
    assert.strictEqual(typeof completeRedirect, 'function');
    await view.loadTemplate(template, { url: templateUrl });
    await view.waitForFrame(10000);
    completeRedirect(null, template);
    assert.strictEqual(
      await LynxHostScript.evaluate(
        `lynxViews.get(${JSON.stringify(view.viewId)}).url`,
        { thread: 'ui' }
      ),
      templateUrl
    );
  } finally {
    view.destroy();
  }
}

async function testExpiredScriptLoads(LynxHostScript, tempDir) {
  const slowScript = `
    const deadline = Date.now() + 500;
    while (Date.now() < deadline) {}
    globalThis.__jsbCalls = 'expired replacement';
  `;
  const scriptFile = path.join(tempDir, 'slow_script.js');
  await writeFile(scriptFile, slowScript, 'utf8');
  const options = { thread: 'bts', timeoutMs: 200 };
  const readActiveScript = () =>
    waitUntil(
      async () => ({
        calls: await LynxHostScript.evaluate('globalThis.__jsbCalls', {
          thread: 'bts',
          debug: true,
        }),
      }),
      { label: 'active BTS script after timeout' }
    );

  await assert.rejects(
    LynxHostScript.loadScript(slowScript, options),
    /LynxHostScript\.loadScript timed out/
  );
  assert.deepStrictEqual((await readActiveScript()).calls, []);

  await assert.rejects(
    LynxHostScript.loadScriptFromUrl(pathToFileURL(scriptFile).href, options),
    /LynxHostScript\.loadScriptFromUrl timed out/
  );
  assert.deepStrictEqual((await readActiveScript()).calls, []);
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
  const { defaultResourceFetcher, fetchBuffer } = require(path.join(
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
          return chain.mock({ methods: ['echo', 'echoAsync'] });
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
        if (event.module === 'NodeHsrMockModule' && event.method === 'echoAsync') {
          return chain.mock({
            callbacks: [Promise.resolve({ argumentIndex: 0, args: ['mocked async'] })],
          });
        }
        return chain.proceed();
      });
      `,
      { thread: 'bts', url: 'host-script://jsb-hooks.js' }
    );
    await testExpiredScriptLoads(LynxHostScript, tempDir);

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
      view2 = new HeadlessLynxView({ ...viewOptions, devicePixelRatio: 1.2 });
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
      assert.strictEqual(
        await LynxHostScript.evaluate(
          `lynxViews.get(${JSON.stringify(view2.viewId)})` +
            '.updateViewport({ width: 0x40000000 | 120, height: 0x40000000 | 640, needLayout: true })',
          { thread: 'ui' }
        ),
        true
      );
      await waitUntil(
        async () => {
          const events = await LynxHostScript.evaluate(
            'globalThis.__viewportEvents',
            { thread: 'ui', debug: true }
          );
          return events.some((event) => event.viewId === view2.viewId);
        },
        { label: 'Host Script viewport update at fractional DPR' }
      );
      const fractionalDprScreenshot = await view2.screenshot({ settleMs: 0 });
      assert.strictEqual(fractionalDprScreenshot.readUInt32BE(16), 120);
      assert.strictEqual(fractionalDprScreenshot.readUInt32BE(20), 640);
      const frame = await view2.screenshot({ settleMs: 0, withMetadata: true });
      assert.strictEqual(frame.width, 120);
      assert.strictEqual(frame.height, 640);
      assert.strictEqual(frame.devicePixelRatio, 1.2);
      assert.ok(Math.abs(frame.layoutSize.width * 1.2 - 120) < 0.001);
      assert.ok(Math.abs(frame.layoutSize.height * 1.2 - 640) < 0.001);

      // A non-EXACTLY width must leave the software surface width intact.
      assert.strictEqual(
        await LynxHostScript.evaluate(
          `lynxViews.get(${JSON.stringify(view2.viewId)})` +
            '.updateViewport({ width: 0x80000000 | 140, height: 0x40000000 | 600, needLayout: true })',
          { thread: 'ui' }
        ),
        true
      );
      await waitUntil(() => view2.captureFrame().height === 600, {
        label: 'frame after the mixed-mode viewport update',
      });
      const mixedModeScreenshot = await view2.screenshot({ settleMs: 0 });
      assert.strictEqual(mixedModeScreenshot.readUInt32BE(16), 120);
      assert.strictEqual(mixedModeScreenshot.readUInt32BE(20), 600);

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
          '  modules.NodeHsrMockModule.echoAsync((value) => modules.NodeHsrReporter.report(value));',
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
            calls.some((c) => c.viewId === firstId && c.arg0 === 'mocked v1') &&
            calls.some((c) => c.viewId === firstId && c.arg0 === 'mocked async')
            ? calls
            : null;
        },
        { label: 'multi-view BTS jsb.call interception' }
      );
      assert.ok(
        jsbCalls.some(
          (c) => c.viewId === view2.viewId && c.arg0 === 'undefined'
        ),
        `unexpected view2 scoped JSB mock in ${JSON.stringify(jsbCalls)}`
      );

      const template = await fetchBuffer(templateUrl);
      await testTemplateRedirect({
        view: view2,
        LynxHostScript,
        template,
        templateUrl,
        errors,
      });
      await testTemplateFetchResponse({
        HeadlessLynxView,
        LynxHostScript,
        defaultResourceFetcher,
        template,
      });
      await testNativeModuleViewAndAsyncCallback({
        HeadlessLynxView,
        LynxHostScript,
        template,
        templateUrl,
      });
      await testSupersededRedirectAndConcurrentLoads({
        HeadlessLynxView,
        LynxHostScript,
        defaultResourceFetcher,
        template,
        templateUrl,
      });
      await testExpiredTemplateRedirect({
        HeadlessLynxView,
        LynxHostScript,
        defaultResourceFetcher,
        template,
        templateUrl,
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
  await testLegacyAddonTemplateTimeout(packageRoot);
  await testStuckScriptsTimeoutAndExit(packageRoot);
  await testLoadScriptFromUrlTimeoutAbortsHttp(packageRoot);
  await testProgrammaticRuntime({
    packageRoot,
    templateUrl: countFixture
      ? pathToFileURL(path.resolve(countFixture)).href
      : templateUrl,
    bindsCount: Boolean(countFixture),
  });
}

module.exports = { runHostScriptRuntimeTests };
