# @lynx-js/node-lynx

Run Lynx bundles in Node.js for screenshots, visible macOS preview windows,
DebugRouter OpenCard sessions, and test automation.

```bash
npm i @lynx-js/node-lynx
```

The package loads the native addon from a matching optional platform package,
such as `@lynx-js/node-lynx-darwin-arm64`, or from a local `build/` /
`platform/` directory during development.

On Linux, the native addon statically links Fontconfig and uses the host's
font configuration and installed fonts for fallback. For example, on Debian
or Ubuntu, run `apt-get install fontconfig-config fonts-noto-cjk fonts-noto-color-emoji`
for CJK text and emoji.

Building the Linux addon from source uses Skity's `skity_fontconfig_build`
target. Install pkg-config and Meson 1.6.1 or newer in the build environment
(`python3 -m pip install 'meson==1.8.3'`). Run
`tools/env.sh pnpm --filter @lynx-js/node-lynx run build` from the repository
root to build the addon and stage its ICU data and Fontconfig license.

## CLI

Use the CLI for one-off screenshots, quick template validation, and preview
sessions.

```bash
node-lynx --help
```

Capture a headless screenshot and exit:

```bash
node-lynx render \
  "https://lynxjs.org/lynx-examples/gallery/dist/GalleryComplete.lynx.bundle" \
  --width 268 \
  --height 469 \
  --dpr 2 \
  --output ./gallery.png \
  --timeout 30000 \
  --screenshot-delay 500 \
  --trace ./render.pftrace \
  --no-debug-router
```

Open a visible macOS preview window:

```bash
node-lynx preview \
  "https://lynxjs.org/lynx-examples/gallery/dist/GalleryComplete.lynx.bundle" \
  --width 268 \
  --height 469 \
  --dpr 2
```

Wait for DebugRouter OpenCard without an initial template:

```bash
node-lynx render
node-lynx preview
```

Rules:

- `render` captures a headless screenshot.
- `preview` is macOS-only and opens a visible AppKit window.
- `--template <path>` loads a local Lynx bundle.
- `--url <url>` loads a remote `http://` or `https://` Lynx bundle URL.
- A positional input starting with `http://` or `https://` is treated as a
  remote URL.
- `--width` and `--height` are CSS pixel viewport values. They default to `390`
  and `844`.
- `--dpr` or `--device-pixel-ratio` defaults to `2`; the PNG pixel size is
  `width * dpr` by `height * dpr`.
- `--output` defaults to `screenshot.png` and parent directories are created
  recursively.
- `--trace <path>` records a Perfetto trace from view creation through the
  screenshot (`render`) or first frame (`preview`). It requires an initial
  template. The CLI creates parent directories and replaces an existing trace.
  Recording stops before waiting for DebugRouter or window closure.
- `--timeout <ms>` is the maximum wait for bundle download, template load, CDP
  calls, and first-frame submission. It defaults to `10000`.
- `--screenshot-delay <ms>` waits after first-frame submission and before
  capture. It defaults to `100` and can be `0`.
- DebugRouter is enabled by default. Use `--no-debug-router` for one-shot
  screenshot commands that should exit immediately after writing the PNG.
- Without `--no-debug-router`, `render` with an initial template writes the PNG
  and then waits for `SIGINT` or `SIGTERM` so DebugRouter stays available.
- Without an initial template, `render` and `preview` wait for DebugRouter
  OpenCard. `--no-debug-router` requires an initial template input.
- DebugRouter listens on port `8901`, which may be reachable from other hosts.
  By default OpenCard only loads public `http://` or `https://` URLs and
  re-checks every redirect. Pass `--allow-any-open-card-source` to also load
  local files and loopback or private hosts, such as a local dev server, only
  on a trusted network.
- Use `--debug-router-schema <schema>` to connect DebugRouter with an explicit
  schema.
- Use `--log-level error` to hide verbose, debug, info, and warning Lynx logs,
  or `--log-level silent` to hide all Lynx logger output. When omitted, Lynx
  keeps its default level.
- Prefer passing a real template URL when the bundle uses URL-relative
  resources.

## Headless API

Use `HeadlessLynxView` for programmatic screenshots, repeated captures, global
props, CDP inspection, and automation.

```js
const fs = require('fs/promises');
const { HeadlessLynxView } = require('@lynx-js/node-lynx');

async function main() {
  const view = new HeadlessLynxView({
    width: 268,
    height: 469,
    devicePixelRatio: 2,
    timeoutMs: 30000,
  });

  try {
    await view.loadTemplateFromUrl(
      'https://lynxjs.org/lynx-examples/gallery/dist/GalleryComplete.lynx.bundle',
      {
        initialData: { source: 'node-lynx' },
        globalProps: { theme: 'light' },
      }
    );
    await fs.writeFile('./gallery.png', await view.screenshot({ settleMs: 500 }));
  } finally {
    view.destroy();
  }
}

main().catch((error) => {
  console.error(error);
  process.exit(1);
});
```

For local buffers, pass a URL so relative resource resolution has context:

```js
const fs = require('fs/promises');
const path = require('path');
const { pathToFileURL } = require('url');
const { HeadlessLynxView } = require('@lynx-js/node-lynx');

async function main() {
  const templatePath = path.resolve('./dist/main/template.js');
  const view = new HeadlessLynxView({ width: 390, height: 844 });

  try {
    await view.loadTemplate(await fs.readFile(templatePath), {
      url: pathToFileURL(templatePath).toString(),
    });
    await fs.writeFile('./local.png', await view.screenshot({ settleMs: 500 }));
  } finally {
    view.destroy();
  }
}

main().catch((error) => {
  console.error(error);
  process.exit(1);
});
```

For bundles that synchronously load local JavaScript, pass `resourceRootPaths`
to search those directories before falling back to the asynchronous resource
fetcher. Views created with the same non-empty `groupName` share a BTS runtime.

Useful APIs:

- `loadTemplateFromUrl(url, options)` downloads and loads a remote template.
- `loadTemplate(buffer, options)` loads a local template buffer.
- `updateData(data, options)` updates template data after load.
- `updateGlobalProps(globalProps)` updates global props after load.
- `invokeCDPFromSDK(cdpMessage)` invokes a CDP method with a JSON string.
- `evaluateScript(url, script)` schedules JavaScript in the view's BTS runtime;
  evaluation failures are reported to `onErrorOccurred`.
- `waitForFrame()` waits until a frame has been submitted.
- `screenshot({ settleMs })` returns a PNG buffer.
- `destroy()` releases the native view. Always call it in a `finally` block.

### DevTools and Perfetto tracing

Both options default to `false`, including when you omit `LynxEnv.init()`.
Before creating a view, call `LynxEnv.init({ enableDevtool: true })` for
CDP, DebugRouter or OpenCard. The preview CLI opts in unless passed `--no-debug-router`.
The first initialization or view fixes the DevTools policy for the process.
Calling `setAppInfo()` before initialization leaves the policy unset. If you
enable DevTools, those values take precedence over the default app info.

To record without DevTools, enable tracing and select the recording interval:

```js
const { LynxEnv, HeadlessLynxView } = require('@lynx-js/node-lynx');

LynxEnv.init({ enableTrace: true });

async function recordRender(template, filePath) {
  await LynxEnv.startTrace({ filePath });
  try {
    const view = new HeadlessLynxView({});
    try {
      await view.loadTemplate(template, { url: 'example' });
    } finally {
      view.destroy();
    }
  } finally {
    await LynxEnv.stopTrace();
  }
}
```

The output directory must exist. Starting a recording replaces the file.
Await each call. Only one recording can run per process and it includes all
views. Stop it from the same Node.js environment before starting another.
After `stopTrace()` resolves, open the file in Perfetto. To record while
debugging, set both options to `true` and avoid concurrent CDP tracing.

Lynx logging is process-wide. Set the minimum level before creating a view:

```js
const { LynxEnv } = require('@lynx-js/node-lynx');

LynxEnv.setLogLevel('error');
```

### Host native modules

Pass objects in `nativeModules` to expose their methods to both enabled
runtimes. Use `modules` to restrict individual objects. Setting
`enableJSRuntime: false` disables BTS and leaves MTS available.

```js
const view = new HeadlessLynxView({
  nativeModules: {
    DeviceInfo: { getModel() { return 'Test device'; } },
    RenderInfo: {
      read(done) {
        setTimeout(() => done('finished'), 10);
        return 'scheduled';
      },
    },
    Storage: { get(key) { return cache.get(key); } },
  },
  modules: {
    RenderInfo: { threads: ['mts'] },
    Storage: { threads: ['bts'] },
  },
});
```

On MTS, call the same host objects with `lynx.module(name).invoke(method, ...args)`.

```js
const model = lynx.module('DeviceInfo').invoke('getModel'); // 'Test device'
```

Plain return values are available immediately, including `false`, `0`,
an empty string, and `null`. A method with no return value produces
`undefined`. A method can also accept callbacks.

For example, `lynx.module('RenderInfo').invoke('read', done)` returns
`'scheduled'` synchronously. The host explicitly calls `done('finished')`
later. Calling a callback inline runs it before the method returns.
Callbacks are one-shot and independent of the return value. A returned
Promise yields `undefined` synchronously and does not trigger callbacks.

On BTS, use `NativeModules.DeviceInfo.getModel()` as before. DevTools
reload reuses the host objects and discards callbacks from the old page.
Set `TASM_MODULE` to the absolute path of a compatible template encoder
when running the test script to include the dual-runtime integration test.

## Windowed Preview

`WindowedLynxView` is macOS-only and creates a visible AppKit window.

```js
const fs = require('fs/promises');
const { WindowedLynxView } = require('@lynx-js/node-lynx');

async function main() {
  const view = new WindowedLynxView({
    width: 268,
    height: 469,
    devicePixelRatio: 2,
    title: 'Node Lynx Preview',
  });

  try {
    await view.loadTemplateFromUrl(
      'https://lynxjs.org/lynx-examples/gallery/dist/GalleryComplete.lynx.bundle'
    );
    await view.waitForFrame();
    await fs.writeFile('./windowed.png', await view.screenshot({ settleMs: 500 }));
    await view.waitUntilClosed();
  } finally {
    view.destroy();
  }
}

main().catch((error) => {
  console.error(error);
  process.exit(1);
});
```

`click(x, y)` takes CSS pixel coordinates. `typeText(text)` commits UTF-8 text
into the focused Lynx input. `pressKey(key)` supports `Backspace`, `Delete`,
`Enter`, `ArrowLeft`, `ArrowRight`, `ArrowUp`, and `ArrowDown`.

## DebugRouter OpenCard

Use OpenCard managers when the page should be opened by DebugRouter instead of
an initial CLI/API template load.

```js
const {
  HeadlessOpenCardManager,
  WindowedOpenCardManager,
  LynxEnv,
} = require('@lynx-js/node-lynx');

LynxEnv.init({ enableDevtool: true });
LynxEnv.setAppInfo(['App', 'AppVersion'], ['LynxPlayground', '0.0.2']);

const OpenCardManager =
  process.platform === 'darwin' ? WindowedOpenCardManager : HeadlessOpenCardManager;

const openCards = new OpenCardManager({
  view: { width: 268, height: 469, devicePixelRatio: 2, timeoutMs: 30000 },
  onCardLoaded(card) {
    console.log(`opened ${card.url}`);
  },
  onCardError(error, card) {
    console.error(`failed ${card.url}: ${error.message}`);
  },
});

openCards.install();

process.once('SIGINT', () => {
  openCards.dispose();
  process.exit(0);
});
```

`install()` registers a global OpenCard callback. Call `dispose()` when the
session ends so the callback and any current card are cleaned up.

By default `install()` only opens public `http://` or `https://` URLs and
re-checks every redirect, because any peer that can reach DebugRouter can send
OpenCard. Pass `allowAnySource: true` to also open local files and loopback or
private hosts. `open(url)` is not restricted.

## Host Script Runtime

Use `LynxHostScript` on the Node main thread when a test needs to observe
multiple views or run a host script before a page exists. Install it before
creating headless or windowed views. The first installation fixes the optional
resource root for the life of the process. Installation does not start a
debug server or register a global CDP script handler.

```js
const { HeadlessLynxView, LynxHostScript } = require('@lynx-js/node-lynx');

async function inspect() {
  LynxHostScript.install();
  await LynxHostScript.loadScript('globalThis.created = []; interceptor.on("view.created", v => created.push(v.viewId));', { thread: 'ui' });
  const view = new HeadlessLynxView({ width: 390, height: 844 });
  try {
    return await LynxHostScript.evaluate('lynxViews.list().map(v => v.viewId)', { thread: 'ui' });
  } finally {
    view.destroy();
  }
}
```

- `isInstalled()` reports whether the host has opted in. Before installation,
  `loadScript()` and `evaluate()` reject.
- `loadScript(source, { thread, url, timeoutMs })` replaces the tool script in
  one domain. The other domains and the last successful script on failure are
  preserved. Use `loadScriptFromUrl(url, options)` for a host-selected script.
  An expired load cannot replace the active script. Synchronous UI code can
  run past the deadline and delay delivery of the timeout.
- `evaluate(expression, { thread, url, debug, timeoutMs })` returns a Promise
  for the decoded JSON value or `undefined`. Threads are `bts` (default),
  `mts` and `ui`. The Node event loop delivers timeouts. Synchronous UI
  scripts block that loop and can run past `timeoutMs`.
- With Host Script installed before creating views, views sharing a
  `groupName` keep their shared JS context on the process BTS thread so its
  JSB interceptors can run synchronously.
- `view.viewId` is the live view's string key in `lynxViews`.
  Pass `{ resourceRoot: directory }` to `install()` to enable relative fixture
  reads with `resources.readText` and `resources.readBytes`.

## Fit a screenshot to the page

Both `HeadlessLynxView` and `LynxTemplateRenderer` measure each axis independently.
Omitting a dimension keeps its existing fixed default.

| Width option | Layout constraint | Equivalent height option |
| --- | --- | --- |
| `width: 320` | Fixed at 320 logical pixels | `height: 320` |
| `width: 'auto'` | Use the intrinsic page size | `height: 'auto'` |
| `width: 'auto', maxWidth: 320` | Measure with an upper bound of 320 logical pixels | `height: 'auto', maxHeight: 320` |

A limit requires `'auto'` on the same axis. Limits apply during layout, so a
width limit can cause text to wrap and change the measured height. For a long
page, keep the width fixed and let the height follow the content.

```js
const { HeadlessLynxView } = require('@lynx-js/node-lynx');
const view = new HeadlessLynxView({
  width: 320,
  height: 'auto',
  maxHeight: 1200,
  devicePixelRatio: 2,
});
try {
  await view.loadTemplate(template);
  const { data, width, height, layoutSize } =
    await view.screenshot({ withMetadata: true });
  // A 320 x 700 logical page produces a 640 x 1400 PNG in data.
} finally {
  view.destroy();
}
```

`screenshot()` returns a PNG Buffer. With metadata, `width` and `height` are
the PNG dimensions in physical pixels, `layoutSize` is the logical size from
the same frame and `devicePixelRatio` is the configured scale. Use
`await view.waitForFrame()` before `view.captureFrame()` for raw RGBA pixels.
The view resizes its drawing surface without reloading the template.

An automatic axis uses a reference screen dimension of 390 for width or 844
for height. If the page has no intrinsic size on that axis, specify a numeric
dimension. Empty axes use one physical pixel. Auto-sized frames are limited
to 33,554,432 physical pixels (128 MiB of RGBA data). Fixed-size scrolling
containers can still clip content, and virtualized items outside the layout
are excluded.

## Screenshot Timing

`waitForFrame()` means a frame was submitted; it does not guarantee every image
resource has decoded or repainted. For image-heavy screenshot checks, pass
`screenshot({ settleMs })`, use CLI `--screenshot-delay`, or wait for a
page-level ready signal before capturing.

For a checked RGBA frame, use `const { frame, ready, reason } = await view.waitForFrame({ settleMs: 100 })`.
Check `ready` for layout, visible bitmap images and presentation. SVG, backgrounds and future updates are excluded.

| API | CLI | Behavior |
| --- | --- | --- |
| `timingFlag` | `--timing-flag` | Defaults to Actual FMP. Use `data_ready` for content marked with `__lynx_timing_flag="data_ready"`. |
| `timingPolicy` | `--timing-policy` | `auto` observes the mark, `required` waits for it, `ignore` skips it. Defaults to `required` with an explicit flag and `auto` otherwise. |
| `settleMs` | `--settle-ms` | Changed pixels, size or a non-ignored mark restart the window (100 ms by default, 0 disables). Overrides `--screenshot-delay`. |
| `timeoutMs` | `--timeout` | Defaults to the configured view timeout or 3000 ms. The CLI option also sets the load timeout. |
| `signal` | SIGINT or SIGTERM | Stop waiting and capture the latest frame. |

Marks belong to the current load, including those received before the call. Reload rejects pending waits.
Abort, timeout or image failure returns an available frame with `ready: false` and diagnostics in `pending` and `failed`.
Without a frame, abort and timeout reject with `AbortError` and `TimeoutError`.

`node-lynx render page.bundle --timing-policy auto --timing timing.json --no-debug-router`
saves the PNG and the view's `getAllTimingInfo()` snapshot in milliseconds, which can span loads.
The CLI writes partial frames with diagnostics on stderr and exits with code 1.

## Development

From the repository root:

```bash
pnpm --filter @lynx-js/node-lynx exec tsc --noEmit
pnpm --filter @lynx-js/node-lynx run test
pnpm --filter @lynx-js/node-lynx run test:gallery
```

On macOS, `node test/windowed_lifecycle.js` from the package directory checks
rendering during close, direct destruction, pending waiters, and repeated
destruction across 36 windows in three child processes. Set
`NODE_LYNX_WINDOWED_LIFECYCLE_ITERATIONS` to increase the windows per child.
Synthetic mouse and keyboard input is opt-in because it requires access to
desktop input services. Set `NODE_LYNX_WINDOWED_INPUT_TESTS=1` to include it in
the lifecycle test on a desktop session.
