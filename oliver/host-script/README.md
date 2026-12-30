# Lynx Host Script (`@lynx-js/host-script`)

`@lynx-js/host-script` is the JavaScript and TypeScript SDK for **Lynx Host Script Runtime (HSR)** — one of Lynx's programmable, AI-facing debugging and inspection interfaces. It exposes `interceptor`, `lynxViews`, `resources`, `hsrFramework`, `runOnMainThread`, `runOnBackgroundThread`, and `runOnUIThread` for process-level BTS, MTS, and UI control contexts. Scripts obtain `LynxView` proxies from `interceptor`
events and can save them for later use.
Importing the package does not initialize a runtime. Native capabilities are
looked up when called; importing types or bundling an entry also works outside
Android.

## Process HSR entry

Bundle the entry as a plain script (for example, an esbuild IIFE). With the
Android HSR addon installed and DevTool enabled, the global CDP session `-1`
accepts `HSR.loadScript`.

```json
{
  "thread": "ui",
  "source": { "type": "url", "url": "https://example.com/host.js" }
}
```

Inline source uses `{ "type": "inline", "script": "..." }`. `thread` is
`bts`, `mts`, or `ui`, defaulting to `bts`. `HSR.loadScript` replaces only the
selected context, including its globals and subscriptions, while preserving
other contexts and live Views. Its completion means synchronous entry execution
finished; it does not await asynchronous work started by the entry.
`HSR.evaluate` takes `{ "thread": "ui", "expression": "..." }` and evaluates
in the existing context. Source/expression payloads must be valid UTF-8 and at
most 16 MiB. Its result must be synchronous and JSON serializable
(or `undefined`); a Promise/thenable result fails.

For a script loaded into **UI**, register before the load/update to intercept:

```ts
import { interceptor } from '@lynx-js/host-script';

const load = interceptor.on('view.loadTemplate', ({ request }, chain) => {
  if (!request.url.startsWith('https://example.com/')) return chain.finalize();
  return chain.finalize({
    initialData: { ...request.initialData, debug: true },
  });
});

const update = interceptor.on('view.updateMetaData', ({ request }, chain) => {
  if (!request.updateData) return chain.finalize();
  return chain.finalize({ updateData: { ...request.updateData, debug: true } });
});

// Call load.dispose() / update.dispose() when these handlers are no longer needed.
```

### Threads and global declarations

`runOnMainThread` targets **MTS**, `runOnBackgroundThread` targets **BTS**, and
`runOnUIThread` targets **UI**. These are process control contexts, separate from
the page's JS/MTS contexts. Each helper takes an ordinary synchronous function
with no arguments, or JavaScript source text, plus an optional nonempty source
URL. It returns a Promise for the result. Async/generator functions and
Promise/thenable results are unsupported.

Same-context functions execute immediately and retain their closure and result
identity. Cross-context functions are converted to source and evaluated in the
target: imports, closures, bound functions, and native handles do not transfer.
Source text always evaluates in the target context. Cross-context/source results
follow JSON serialization semantics; `undefined` is preserved separately. For
example, a `Date` resolves as its ISO string, a `Map` as `{}`, and `NaN` as
`null`, while function, symbol, and BigInt results reject. The TypeScript
runner rejects function, symbol, BigInt, Promise, and generator results, but
cannot see JSON conversion of nested values. Bound functions type-check but
cannot cross contexts because their source is not available.

For functions that cross contexts, use native globals inside the function. Opt
in to their types with a type-only import so bundlers do not rename imported
bindings in the function's source:

```ts
import type {} from '@lynx-js/host-script/globals';
import { runOnUIThread } from '@lynx-js/host-script';

runOnUIThread(() => {
  globalThis.interceptor.on('view.updateMetaData', ({ request }, chain) => {
    if (!request.updateData) return chain.finalize();
    return chain.finalize({
      updateData: { ...request.updateData, debug: true },
    });
  });
  return globalThis.__hostScriptThread.thread; // 'ui'
}).then((thread) => {
  // Registration has completed in that context.
});
```

The optional `@lynx-js/host-script/globals` entry declares `interceptor`,
`__hostScriptThread` (including its readonly `thread` identity and three runners),
and the three global `runOn*Thread` functions. It installs no runtime values.
Keep cross-context functions self-contained and use a modern bundle target
(ES2020 or newer) so transpiler helpers do not introduce captured variables.
Keep subscriptions in their owning context; they cannot be returned across
contexts because `dispose` is a function. Source strings are another way to
refer directly to target globals.

Package thread helpers reject with `UNSUPPORTED` when the capability is absent;
`interceptor.on` throws `UNSUPPORTED`. Once available, native validation and
errors pass through. Native thread rejections carry `INVALID_ARGUMENT`,
`INVALID_STATE`, or `PLATFORM_ERROR`; a native runner that throws instead of
returning a Promise (for example, after its runtime was detached) rejects with
`INVALID_STATE` and the original error as `cause`; interceptor registration errors are native
Error/TypeError values and do not guarantee a `HostScriptError.code`.

### Interceptor contract

| Event                 | Context      | Snapshot / decision                                                           |
| --------------------- | ------------ | ----------------------------------------------------------------------------- |
| `view.created`        | BTS, MTS, UI | Newly created `LynxView` proxy; return value ignored                     |
| `view.create`         | UI           | `{ viewURL, request }` builder configuration; `chain.finalize(patch?)`         |
| `view.loadTemplate`   | UI           | `{ viewId, origin, request }`; `chain.finalize(patch?)`                        |
| `view.updateMetaData` | UI           | `{ viewId, origin, request }`; `chain.finalize(patch?)`                        |
| `view.updateViewport` | UI           | `{ viewId, request }` viewport; `chain.finalize(patch?)`                       |
| `jsb.call`            | BTS          | Module call and argument snapshot; `finalize(patch?)` or `mock(payload?)`      |
| `jsb.result`          | BTS          | Module call identity and `value`; `finalize({ value }?)`                       |
| `jsb.callback`        | BTS          | Module call identity, `argumentIndex`, and `args`; `finalize({ args }?)`       |
| `jsb.resolveModule`   | BTS          | Missing module lookup; `mock({ methods })` exposes replay methods        |
| `resource.fetch`      | UI           | `{ viewId, viewURL, request, resourceType }`; `finalize` or `mock({ bytes })` |

Register a decision with `interceptor.on(event, handler, options?)` or a
notification with `interceptor.observe(event, observer, options?)`. Both use
one ordered list per event and context.

Use `{ priority: 'high' }` (-1) before default handlers and
`{ priority: 'low' }` (1) after them. Omitting priority is equivalent to
`'normal'` (0). Any finite number is valid. For example, -0.5 runs between
high and normal. Lower values run first. Ties keep registration order.
Unknown options and invalid priorities throw `TypeError`.

```ts
// On BTS, record the original and effective arguments for the same call.
const inputs: unknown[] = [];
const effective: unknown[] = [];
interceptor.observe('jsb.call', (event) => inputs.push(event.args), { priority: 'high' });
interceptor.on('jsb.call', (event, chain) => {
  if (event.module !== 'LynxTextInfoModule' || event.method !== 'getTextInfo') {
    return chain.next();
  }
  return chain.next({ args: ['sample', event.args[1]] });
});
interceptor.observe('jsb.call', (event) => effective.push(event.args), { priority: 'low' });
```

An observer receives `(event, lynxView)` without a decision chain. It sees a
snapshot at its position. HSR ignores the return value, isolates exceptions
and never waits for a returned Promise. While the runtime is active, it reports
rejected Promises from observers and `view.created` handlers just like
synchronous exceptions. Later observers see the applied
changes after `finalize(patch?)` or the original request after `mock()`.
Observing a call does not synthesize a result or callback event.

Return `chain.next(patch?)` to merge an optional patch into the accumulated
patch, refresh the working event
for downstream handlers (retaining binary `source.bytes` on `view.loadTemplate`
and merging `lynxViewConfig` entries on `view.create`), and continue to the next
handler. `finalize(patch?)` merges any final patch with upstream patches and
skips later decision handlers. Existing scripts can still use the deprecated
`proceed(patch?)` alias. `mock()` discards request patches and skips
later decisions. If every handler returns `next(patch?)`, the accumulated patch (if
any) is committed at the end of the chain. `jsb.callback` also accepts a Promise
that resolves to `next(patch?)` or `finalize(patch?)`. Disposed handlers are
skipped, and handlers added during a dispatch or while
waiting participate in the next event. `view.created` also accepts multiple
handlers per context and notifies active subscribers in priority order with
error isolation. Every subscription supports idempotent `dispose()`.

Decision handlers receive `(event, chain, lynxView)`. The third argument is the
event View's proxy, or `null` for a render without an operable platform View.
Mutating the snapshot alone does not change the operation. Throws, unsupported
Promise returns, invalid patches, and reentrant decisions leave the original
operation unchanged.

Decision events expose a read-only `viewURL` snapshot, or an empty string when
unavailable. For `view.loadTemplate`, it comes directly from `request.url`.
Other events use the View's current load URL, committed after any interceptor
patch. Reloading the same View updates that value; replacing its native shell
preserves it, and destroying the View clears it.

`view.loadTemplate` runs before fetching the template. Its request contains
`url`, `source: { kind, size? }`, and optional `initialData`/`globalProps`.
Source kinds are `url`, `bytes`, `buffer`, and `bundle`; the original bytes and
native handles are not exposed. A patch can change the URL, replace the source
with `{ kind: 'url' }` or `{ kind: 'bytes', bytes: arrayBuffer }`, and replace
data fragments. Byte replacements require a nonempty **ArrayBuffer**, not a
typed-array view. The original source descriptor may be passed back unchanged;
new buffer/bundle descriptors are not supported. Changing `url` alone retains
the source, so redirecting a binary/bundle load to a URL also needs
`source: { kind: 'url' }`. SSR and hydrate loads bypass this hook.

`view.updateMetaData` runs before caches, global-props merging, DevTool
notifications, and engine updates consume the data. It accepts `updateData`
and/or `globalProps` patches. For both View decisions, an omitted field preserves
the original and `null` removes that fragment; explicit `undefined` is treated
as omission. `chain.finalize(undefined)` equals `chain.finalize()`, and the same
applies to `chain.mock(undefined)`, undefined optional `jsb.call` mock fields
(`returnValue: undefined`, `callbacks: undefined`), and undefined patch fields, except that
`jsb.result` can replace its value with `undefined`. Objects replace the entire fragment rather than shallow-merging
it. Existing processor/read-only state is retained for non-null replacements.
Unsupported fields invalidate the whole patch; native code applies valid
replacements together. A host's `LynxView.updateGlobalProps` or
`setGlobalProps` call is delivered as `view.updateMetaData` with only
`globalProps`, and applies the resulting `globalProps`.

`view.create` runs on UI before a `LynxView` reads its builder, so the event
has no `viewId` and the proxy is `null`. The request is the effective builder
configuration: `threadStrategy` (0 `ALL_ON_UI` through 3 `MULTI_THREADS`),
`enableJSRuntime`, `enableAirStrictMode`, `enableMTSModule`, `fontScale`,
`forceDarkAllowed`, and, when set, `presetMeasuredSpec`, `screenSize`,
`density` and `lynxViewConfig`. The read-only `deviceScreenSize` is the real
screen size in pixels. A patch may change those configurable fields;
`lynxViewConfig` entries merge into the builder's configuration.
`presetMeasuredSpec` contains both `width` and `height` as Android MeasureSpec
int32 values, including mode bits (for example `0x400002d0` means exactly 720
pixels). The patch applies to a copy, including separate runtime options and
configuration maps, so the host's builder and other Views it builds are
unchanged. A View constructed off the UI thread reports a coverage gap and
keeps its configuration.

`view.updateViewport` runs on `LynxView.updateViewport` and `LynxView.onMeasure`
before the viewport is submitted. Its request is `{ width, height }` using the
same Android MeasureSpec encoding; a patch changes either dimension. Return a
stable MeasureSpec from `view.updateViewport` when locking measure dimensions to
avoid repeated relayout passes.

`resource.fetch` runs on Android UI when a View fetches a lazy bundle (dynamic
component), frame bundle, or external JavaScript (such as a Common Chunk).
`event.resourceType` is `lazyBundle`, `frame`, or `externalJs`. The request
remains `{ url }`. `chain.finalize({ url })` changes the URL
without changing the resource type. `chain.mock({ bytes })` supplies a nonempty
**ArrayBuffer** through the normal response path for that type: lazy and frame
bundles keep their template verification rules, and external JS receives source
bytes. Asynchronous requests and requests issued off the UI thread resume on
the loader's I/O executor after the handler returns; only synchronous UI callers
continue inline.

When the host and extension factories miss, `jsb.resolveModule` receives
`module`, `viewId`, and `viewURL`. A resolver can expose a non-empty list of
methods with `chain.mock({ methods })`. Calls to these methods carry
`event.missingModule === true` across `jsb.call`, `jsb.result`, and
`jsb.callback`, and require a Mock result in `jsb.call`.
Disposing the resolver revokes its replay methods.

JSB call, result, and callback snapshots contain `module`, `method`,
`viewId`, and `invocationId` strings.
`jsb.call` also contains `args`, `callbackIndices`, and `opaqueIndices`.
Callbacks appear as `{ callback: index }` and non-copyable values as
`{ opaque: index }`; a patched argument list must keep its length and preserve
those slots. Results/callback arguments that cannot be copied are not dispatched.
Interceptor data supports plain acyclic objects, arrays, numbers (including
`NaN`, `Infinity`, `-Infinity`, and signed zero), strings, booleans, null,
undefined, and ArrayBuffer. Native validation still
applies to values accepted by TypeScript's structural types.

`jsb.call` may return `chain.finalize({ context })` or `chain.next({ context })`,
with or without an `args` patch. The copied data appears as `event.context` in
the same invocation's `jsb.result` and `jsb.callback` events, including
mocked invocations and callbacks delayed by a Promise.
It is owned by the invocation and its callbacks, so no global `invocationId` map
is needed. It is not passed to Native or page JS. Omitted/undefined context stays
absent; null is preserved. Each event gets a fresh copy: mutating it does not
update later events. Context uses the same copyable data types listed above.

`chain.finalize({ method: 'queryV2', args, context })` can redirect a call to
another registered method of the same module. The target must accept the supplied
arguments and callback positions; an unknown target fails before Native execution.
The first call handler sees the original method. Later handlers see any
redirect from `chain.next({ method })`. If a handler returns `chain.mock()`,
`method` and `args` changes are discarded (so result and callbacks use the
original method) while any `context` set by an earlier `chain.next({ context })`
is preserved.
Otherwise, result and callback events and invocation records use the selected
method.

`mock.callbacks` accepts descriptors or Promises of descriptors; the mock decision
and `returnValue` remain synchronous. Only actual Promises are supported, not
arbitrary thenable objects or a Promise nested in a descriptor's `args`. For delayed
callbacks, the opt-in `/globals` types include native `setTimeout`/`clearTimeout`.

For example, in BTS:

```ts
import { interceptor } from '@lynx-js/host-script';

interceptor.on('jsb.call', (event, chain) => {
  if (event.module !== 'ExampleModule' || event.method !== 'getValue') {
    return chain.finalize();
  }
  return chain.mock({
    returnValue: null,
    callbacks: event.callbackIndices.map((argumentIndex) => ({
      argumentIndex,
      args: [{ value: 42 }],
    })),
  });
});
```

A mock bypasses the native method while still flowing through `jsb.result` and
`jsb.callback` handlers in priority order with `event.mocked === true`.
Each handler sees the current return value or callback arguments, including
changes from earlier `chain.next(patch)` calls in that stage. A failed result
or callback hook preserves the original mock output. Pure observers should
return `chain.next()` synchronously. Async `jsb.callback` promises follow the
same cancellation rules as native callbacks on `dispose()`, script reload,
and View destruction.
Each listed callback index must refer to a registered callback and may occur
once; delivery happens in a later JS task. Omitted `returnValue` yields
`undefined`, and unlisted callbacks are released. Every event and proxy uses the
same engine `viewId`, so it can join creation, load/update and JSB events.

## Local resources

Android process HSR contexts (BTS/MTS/UI) expose async `resources.readText(path)`
and `resources.readBytes(path)`. Paths are relative to `getExternalFilesDir(null)/hsr`;
files are limited to 128 MiB. Text must be UTF-8; bytes are returned as `ArrayBuffer`.

```ts
const plan = JSON.parse(await resources.readText('recorder-1/plan.json'));
const template = await resources.readBytes('recorder-1/templates/main.bin');
```

Preload files before installing synchronous interceptors and opening the page.
`HSR.loadScript` does not await async setup; poll a script-defined readiness flag.
These APIs only read files; they do not add dynamic-resource interception.

## Acceptance and completion

`available` reports whether the View is still alive. All page operations return a synchronous boolean. `true` means that the platform
accepted the request for execution; it does not mean the page finished loading
or rendering. `false` means the request was not accepted, for example because
the View was destroyed or its context was replaced. Invalid arguments
and serialization failures throw synchronously with code `INVALID_ARGUMENT`.
Use lifecycle events for page results and asynchronous errors. Do not use
`await lynxView.loadURL(...)` as a page completion signal.

## Page API

- `loadURL(url, { data?, globalProps? }?)` loads a URL.
- `loadTemplate({ template, url, initialData?, globalProps?, processor?, readOnly? })`
  loads a non-empty ArrayBuffer. URL-only loads use `loadURL`.
- `loadSSR({ data, url, initialData? })` and `hydrateSSR(...)` retain their existing
  binary input and options.
- `updateMetaData({ updateData?, globalProps? })` requires at least one field;
  supplied fields contain plain `LynxTemplateData` objects. Omitted fields are not
  updated. `LynxUpdateMeta` is an optional constructor for this structure.
- `updateMetaData({ globalProps })` updates global props without changing page data.
- `reloadTemplate({ data?, globalProps? }?)` retains the existing reload behavior.
- `sendGlobalEvent(name, ...args)` forwards positional arguments. For example,
  `sendGlobalEvent('event', { value: 1 }, [2], '[]')` delivers three arguments;
  the final string is not parsed as JSON.
- `updateViewport({ width, height, needLayout? })` updates the View's viewport
  using Android MeasureSpec int32 values; `needLayout` defaults to `true`.

`LynxTemplateData` is a type alias for `Record<string, unknown>`, shared by loading,
metadata updates, global props, and reloading. Pass plain objects directly;
there is no constructor or `toObject()` method. Objects must be JSON serializable.
Data is serialized at the time of each API call, so later mutations do not change
an already submitted request. JSON strings remain private to the native adapter.

## Events and lifetime

`on(event, listener)` and `off(event, listener)` return the proxy for chaining.
`off` removes the last matching registration and is safe after View loss.
Registration requires an available View. The supported events are
`loadSuccess`, `firstScreen`, `pageUpdate`, `dataUpdated`, `error`, and
`destroyed`. Error listeners receive `(code, message)`; other events have no
arguments. Listeners run in the context that registered them.

Destroying the View invalidates every proxy of it. Replacing a context releases
its listeners and suppresses queued or late callbacks. Host Script never owns or
creates the platform View.

## Alignment and migration

URL loading, global props, variadic events, and chainable subscriptions follow
the Lynxtron API shape. Metadata updates accept plain objects instead of
Lynxtron's `LynxTemplateData` instances. Host Script does not add a cache for
updates issued before the first page load: calls require an available View and
are queued to the platform UI thread immediately. Platform SDK behavior still applies.
File loading, pre-decoded template bundles, and desktop window APIs are outside
this package's scope.

Replace `updateData(data)` with `updateMetaData({ updateData: data })`,
URL-only `loadTemplate({ url })` with `loadURL(url)`, and
`sendGlobalEvent(name, params)` with `sendGlobalEvent(name, ...params)` when
`params` is an array of positional arguments. Replace unsubscribe functions
returned from `on` with explicit `off(event, listener)` calls. Scripts that used
`defineHostScript` save the proxy from `view.created` instead; it has no `ready`
promise because the View is already available.

## Process LynxView proxies

Android process HSR contexts expose a global `interceptor`.
`view.created` hands each context a `LynxView` proxy that it can
save and use later, in any BTS, MTS or UI context:

```js
const views = new Map();
interceptor.on('view.created', (lynxView) => {
  views.set(lynxView.viewId, lynxView);
  lynxView.on('destroyed', () => views.delete(lynxView.viewId));
});

interceptor.on('view.updateMetaData', (event, chain, lynxView) => {
  // Skip this script's own updates to avoid feedback loops.
  if (event.origin === 'host') {
    lynxView?.sendGlobalEvent('hostUpdated', event.request.updateData ?? {});
  }
  return chain.finalize();
});
```

`view.created` only notifies for Views created after registration; existing
Views are not replayed and can be queried synchronously via `lynxViews`.
Multiple `view.created` registrations are notified in priority order, and
an exception in one handler does not block later handlers. Return values are
ignored and cannot delay or modify View creation. Use the UI `view.create`
decision to patch the builder before the View is constructed.

Process contexts expose a synchronous `lynxViews` global with `list()`,
`get(viewId)`, and `getByDebugRouterSessionId(debugRouterSessionId)` returning
the same context-cached `LynxView` proxy objects.

Process contexts also expose a persistent `hsrFramework` global backed by the
domain's long-lived Framework Realm, which survives `HSR.loadScript`
replacements while each Tool context's `globalThis` starts clean:

- `hsrFramework.views`: persistent View ledger for the current domain (retains up
  to 256 lifecycle entries per View and up to 1024 recently-destroyed Views, plus
  each View's `lastError` and `lifecycleCount`):
  - `count()` returns `{ live, destroyed }` without copying View records.
  - `list({ includeDestroyed?, includeLifecycle?, limit? })` returns lightweight
    View summaries (`includeLifecycle: false` by default, `includeDestroyed: false`
    by default) in ascending `seq` order; pass `limit` to take only the latest N Views.
  - `get(viewId, { includeLifecycle?, lifecycleLimit? })` and
    `getByDebugRouterSessionId(sessionId, { includeLifecycle?, lifecycleLimit? })`
    look up one live or retained destroyed View (`includeLifecycle: true` by default;
    pass `lifecycleLimit` to slice only the latest K lifecycle entries).

```js
const { live, destroyed } = hsrFramework.views.count();
const recent = hsrFramework.views.list({ includeDestroyed: true, limit: 20 });
const detail = recent[0]
  ? hsrFramework.views.get(recent[0].viewId, { lifecycleLimit: 16 })
  : null;
```

A context keeps one proxy per live View, so the same object arrives in every
event of that View; other contexts have their own objects with the same
`viewId`. `url` is the URL of the most recently committed load (after any
`view.loadTemplate` patch) and may be empty. Proxies do not keep Views alive.
After destruction `available` is false, operations return false, `on` throws
`INVALID_STATE`, and `destroyed` fires once. Invalid arguments throw
`INVALID_ARGUMENT`.

To send page CDP commands to a View, read its live `debugRouterSessionId`, or
resolve the proxy directly via `lynxViews.getByDebugRouterSessionId(sessionId)`.
The property is `null` before DevTool attaches and after it detaches or the
View is destroyed. Keep the View proxy and read the property when issuing the
command, including when multiple Views load the same URL.

`loadURL`, `loadTemplate`, `loadSSR`, `hydrateSSR`, `updateMetaData`,
`reloadTemplate`, `sendGlobalEvent` and `updateViewport` return whether the request was accepted.
They are always queued to the UI thread and run after the current call returns,
including when called from inside a UI decision, so the current decision is
applied first. Calls from BTS/MTS run concurrently with those contexts. Each
operation passes through the matching interceptor as a new operation: loads and
updates it starts report `origin: 'host-script'`, while everything the page does
afterwards, and host work triggered while the command runs, reports `'host'`.
Use `chain.finalize(patch)` to change the current operation instead. Replacing a
context with `HSR.loadScript` cancels its queued operations and releases its
proxies and listeners; the new script registers again to get the Views.

## Platform support matrix

HSR is packaged as an optional runtime module so default production builds stay
unaffected until a host explicitly opts in:

| Platform | Module / Artifact | Status | Entrypoint & Notes |
| --- | --- | --- | --- |
| Android | `org.lynxsdk.lynx:lynx-host-script` (`platform/android/lynx_host_script`) | Available | Call `com.lynx.hsr.LynxHostScriptRuntime.install()` on the UI thread after `LynxEnv.init(...)` and before creating target Views; run scripts via global CDP session `-1` (`HSR.loadScript` / `HSR.evaluate`) or `com.lynx.hsr.LynxHostScript`. Pass `-Penable_android_host_script=true` to include Android HSR instrumentation tests. |
| iOS | `LynxHostScriptRuntime` (`platform/darwin/ios/lynx/host_script`) | Available (core runtime & Podspec) | Generate via `python3 tools/ios_tools/generate_podspec_scripts_by_gn.py --root . --target //platform/darwin/ios/lynx:lynx_host_script_podspec` (or `--enable-host-script`), call `[LynxHostScript install]` on the main thread after configuring `LynxEnv`, and run scripts with `[LynxHostScript loadScript:...]` or `[LynxHostScript evaluate:...]`. |
| HarmonyOS | — | Planned | Shared C++ core in `core/shell/host_script` is platform-neutral; HarmonyOS platform bindings are not wired yet. |
| Desktop (macOS / Windows / Linux Embedder) | — | Planned | Shared C++ core builds on desktop hosts (including native unit tests); embedder platform hooks are not wired yet. |

- **Architecture & Runtime Overview**: see `core/shell/host_script/README.md`.
- **AI Agent Skill & Global CDP Reference**: see
  `ai/skills/lynx-host-script-runtime/SKILL.md` for standalone `.d.ts` typings,
  validation rules, error codes, and the `HSR.*` global CDP protocol guide.

## Package verification

Run `pnpm --dir oliver/host-script test:package` from the `lynx/` root. It
builds and packs `@lynx-js/host-script`, installs the tarball into an isolated
temporary consumer, and verifies standard Node ESM imports, package exports,
`LynxUpdateMeta` construction, process API forwarding and missing/replaced
capabilities, and strict `NodeNext` / `node10` type consumption for both
exports and opt-in `/globals` declarations.
