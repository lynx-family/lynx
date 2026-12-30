# HSR Script API Guide, CDP Entry & Error Codes

Concise semantics and validation rules matching [typings/hsr-runtime.d.ts](typings/hsr-runtime.d.ts), [cdp-protocol.md](cdp-protocol.md), `oliver/host-script`, `js_libraries/host-script-core`, and `global_devtool_hsr_android.cc`.

## Table of Contents

- [1. Typings & Imports](#1-typings--imports)
- [2. Threads, Timers & Resources](#2-threads-timers--resources)
- [3. Interceptor Rules](#3-interceptor-rules)
- [4. Live Views](#4-live-views)
- [5. Global CDP Entry (`session -1`)](#5-global-cdp-entry-session--1)
- [6. Error Codes](#6-error-codes)

---

## 1. Typings & Imports

- **Bundled TypeScript**: `import { interceptor, lynxViews, resources, runOnUIThread } from '@lynx-js/host-script'` + `import type {} from '@lynx-js/host-script/globals'`. Never also include `typings/hsr-runtime.d.ts` (`TS2403`). `globals.ts` omits `var resources`, so import `resources` explicitly when bundling.
- **Zero-build raw JS (`// @ts-check`)**: reference `typings/hsr-runtime.d.ts` alone and read native globals directly (`globalThis.resources`, `interceptor`, `lynxViews`). `LynxUpdateMeta` is package-only; pass plain `{ updateData?, globalProps? }` in raw JS.
- **Fresh `globalThis` per reload**: `HSR.loadScript` starts a clean `globalThis`. Never copy pre-set `globalThis.__*` into top-level `const` bindings expecting them to persist across loads.

---

## 2. Threads, Timers & Resources

- **`runOnUIThread` (`ui`) / `runOnBackgroundThread` (`bts`) / `runOnMainThread` (`mts`, NOT Android UI)**:
  - **Function overload**: must be an ordinary, sync, unbound function. Same-context runs inline preserving closures; cross-context uses `Function.prototype.toString()` (no closures, imports, or handles transfer) and JSON-copies results (`undefined` preserved separately; `Date` -> ISO string, `Map` -> `{}`, `NaN`/`Infinity` -> `null`; functions/symbols/BigInts/Promises reject).
  - **Source string overload**: runs as a **top-level script**, not a function body; never write top-level `return` (`SyntaxError`):
    ```js
    await runOnUIThread('globalThis.__ok = true; globalThis.__hostScriptThread.thread;');
    ```
- **`setTimeout` / `clearTimeout`**: one-shot, context-owned timers (`0..2147483647` ms, auto-cancelled on reload/detach).
- **`resources.readText(path)` / `resources.readBytes(path)`**: async reads relative to Android `Context.getExternalFilesDir(null)/hsr`, max **128 MiB**, rejecting absolute paths, `..`, symlinks, and invalid UTF-8 (`readText`). Preload before synchronous decision hooks need the bytes.

---

## 3. Interceptor Rules

- `interceptor.on(event, handler, options?)` and `interceptor.observe(event, observer, options?)` share the event's domain and order. Use `{ priority: 'high' }` before normal handlers and `{ priority: 'low' }` after them. The presets map to -1, 0 (default `'normal'`) and 1. Any finite number is allowed, including -0.5. Lower values run first. Ties preserve registration order. Invalid priorities, unknown options, unknown events and wrong threads throw `TypeError`.
- `observe` receives `(event, lynxView)` without a chain, or just `(lynxView)` for `view.created`. Its return value is ignored and never awaited. It observes a snapshot at its priority, including any committed patch. For a mocked call it sees the request, with no synthetic result event.
- `chain.next(patch?)` forwards the updated snapshot in priority order (use `next()` for `jsb.resolveModule`). Later writes replace fields, except `view.create.lynxViewConfig` entries merge by key. The chain applies pending changes once at the end.
- `chain.finalize(patch?)` applies the combined patch and skips later decision handlers. Later observers still run. The deprecated `chain.proceed()` alias remains available. A valid `mock()` discards pending request changes (`method`/`args`, while preserving `jsb.call` `context`). Invalid decisions restore the original operation. On a mocked call, a failed result or callback handler leaves the mock output intact.
- **Copyable `HostScriptValue`**: `undefined`, `null`, `boolean`, `number`, `string`, `ArrayBuffer`, and plain acyclic objects/arrays. Binary inputs require an actual `ArrayBuffer`. For a `Uint8Array` or its subarray, `Uint8Array.from(bytes).buffer` copies exactly the selected bytes. `resources.readBytes()` already returns an `ArrayBuffer`. The bundled package declares these inputs as plain `ArrayBuffer`, so TypeScript 5.8 with ES2022 can accept a view that the runtime rejects.
- **Android `MeasureSpec` int32**: `UNSPECIFIED = (0x00000000 | px) | 0`, `EXACTLY = (0x40000000 | px) | 0`, `AT_MOST = (0x80000000 | px) | 0`; mode `3` (`0xC0000000`) is invalid.

### View & Resource Events (`ui`, except `view.created` on all 3 threads)

| Event | Key Semantics & Validation |
| :--- | :--- |
| `view.created` | `(lynxView) => void`. Fires only for Views created **after** registration (no replay; query `lynxViews` before and immediately after subscribing). Error-isolated across multiple handlers. |
| `view.create` | `(event, chain, null)`. Patches a **copy** of `LynxViewBuilder`. `event.request.density` is `undefined` unless the builder overrode density. `lynxViewConfig` entries merge; `deviceScreenSize` is read-only (accepted only unchanged). Skipped for off-UI-thread construction. |
| `view.loadTemplate` | `request`: `{ url, source: { kind: 'url'\|'bytes'\|'buffer'\|'bundle', size? }, initialData?, globalProps? }`. Changing `url` alone retains `source` (pre-decoded `bundle` needs `source: { kind: 'bytes', bytes }` or `{ kind: 'url' }`). `initialData`/`globalProps` replace the **whole** fragment (`null` removes; omitted/`undefined` preserves). Bypassed by `loadSSR`/`hydrateSSR`/`reloadTemplate`. |
| `view.updateMetaData` | Captures `updateMetaData`, `updateData`, `updateGlobalProps`, `setGlobalProps`. Whole-fragment replacement (manually merge nested keys to preserve host fields). Check `event.origin === 'host'` to prevent self-loops. Bypassed by `resetData`. |
| `view.updateViewport` | Fires on explicit `updateViewport` and `onMeasure`. `patch: { width?, height? }` MeasureSpecs (return a stable value across repeat measure passes). |
| `resource.fetch` | `event.resourceType`: `'lazyBundle' \| 'frame' \| 'externalJs'`. `chain.finalize({ url })` redirects keeping type; `chain.mock({ bytes })` takes non-empty `ArrayBuffer` (1 key). Images/fonts/assets/bytecode are outside this hook. |

### JSB Events (`bts`)

| Event | Key Semantics & Validation |
| :--- | :--- |
| `jsb.call` | `finalize({ method?, args?, context? })`: `method` redirects within the same module; `args` must preserve exact length and every `{ callback: i }` / `{ opaque: i }` slot; `context` flows to this call's `jsb.result`/`jsb.callback` (fresh copy, never exposed to native/page). `mock({ returnValue?, callbacks? })`: strictly those 2 keys (explicit `undefined` equals omission; `callbacks: null` and unknown keys are rejected); bypasses native while still flowing through `jsb.result`/`jsb.callback` with `mocked: true`; `callbacks` entries are `{ argumentIndex, args }` (2 keys, valid unique index) or real `Promise`s thereof. |
| `jsb.resolveModule` | Runs when host + extension lookups miss. `mock({ methods })` (non-empty `string[]`) exposes methods until `dispose()`; calls carry `missingModule: true` across `jsb.call`, `jsb.result`, and `jsb.callback`, and require `chain.mock(...)` in `jsb.call`. |
| `jsb.result` | Runs for copyable sync native returns and `jsb.call` mocks (`event.mocked === true` when mocked). `finalize({ value })`: explicit `{ value: undefined }` replaces return value with `undefined`. |
| `jsb.callback` | Runs for copyable native and mocked callback args (`event.mocked === true` when mocked). Only decision hook accepting a direct `Promise<finalize \| next>` (pure observers should return `chain.next()` synchronously; cancelling a pending async callback via `dispose()`/reload releases it). |

---

## 4. Live Views

- **`lynxViews`**: `list()` (ascending `viewId`), `get(viewId)` (canonical decimal string), `getByDebugRouterSessionId(sid)` (positive integer). Returns the same per-context cached `LynxView` proxy identity (`===`) passed to decision hooks.
- **`LynxView` properties**: `viewId`, `debugRouterSessionId` (`number | null`), `url`, `available`.
- **`LynxView` commands** (sync `boolean` = queued to UI thread, NOT completion; throws `INVALID_ARGUMENT` on bad args; `false` when unavailable):
  - `loadURL(url, { data?, globalProps? }?)`, `loadTemplate({ template, url, initialData?, globalProps?, processor?, readOnly? })`
  - `loadSSR({ data, url, initialData? })`, `hydrateSSR({ data, url, initialData? })`, `reloadTemplate({ data?, globalProps? }?)`
  - `updateMetaData({ updateData?, globalProps? })` (requires at least one field), `updateViewport({ width, height, needLayout? })` (`needLayout` defaults to `true`)
  - `sendGlobalEvent(name, ...args)` (variadic JSON-serializable positional args; strings are not JSON-parsed)
- **Lifecycle**: `on(event, fn)` / `off(event, fn)` (chainable; `on` throws `INVALID_STATE` if unavailable; `off` removes last match safely). Events: `'loadSuccess'`, `'firstScreen'`, `'pageUpdate'`, `'dataUpdated'`, `'error'` (`(code, message) => void`), `'destroyed'`.

---

## 5. Global CDP Entry (`session -1`)

- **`HSR.loadScript`** (`{ thread?, source: { type: 'inline', script } | { type: 'url', url } }`):
  - Default `thread: 'bts'`; empty inline `""` unloads; URL fetch times out after 30s; entry failure rolls back and keeps previous script.
  - **Single global `PendingLoad` slot** (`global_devtool_hsr_android.cc`): call `HSR.loadScript` **serially** across threads (concurrent loads fail with `HSR_LOAD_IN_PROGRESS`).
  - Engine limit **16 MiB** UTF-8 (on Linux CLI, single-arg `MAX_ARG_STRLEN` is `128 KiB` `E2BIG`; use URL source or programmatic connector for large payloads).
- **`HSR.evaluate`** (`{ thread?, expression }`): max **16 MiB**; returns `{ valueType: 'json', value }` or `{ valueType: 'undefined' }`. Empty `""` rewrites to `"void 0;"` returning `undefined` (not `INVALID_SCRIPT_SOURCE`). Rejects Promises and non-JSON values.
- **`HSR.messageReceived`** (`{ message }`): unsolicited session `-1` server push (no `enable`, no replay).
- **Non-DevTool Android Java entry**: `com.lynx.hsr.LynxHostScript.loadScript(source, url, thread, callback)` / `evaluate(...)`.

---

## 6. Error Codes

- **JS Bindings (`HostScriptError.code`)**: `INVALID_ARGUMENT`, `INVALID_STATE`, `UNSUPPORTED`, `PLATFORM_ERROR`.
- **CDP Entry & Transport**: `-32000: HSR runtime is not connected` (`liblynx_hsr.so` not attached), `HSR_DEBUG_LIBRARY_REQUIRED` (`liblynx_debug.so` missing), `HSR_DEBUG_DISABLED`, `HSR_LOAD_IN_PROGRESS`, `INVALID_SCRIPT_URL`, `HSR_SOURCE_LOAD_TIMEOUT`, `HSR_SOURCE_LOAD_FAILED`, `HSR_LOAD_FAILED`, `INVALID_SCRIPT_SOURCE`.
- **Runtime & Threads (`host_script_constants.h`)**: `INVALID_DOMAIN`, `UNSUPPORTED_COMMAND`, `RUNTIME_LOADING`, `RUNTIME_NOT_RUNNING`, `RUNTIME_NOT_READY`, `RUNTIME_SHUTDOWN`, `RUNTIME_ALLOCATION_FAILED`, `RUNTIME_BINDINGS_ATTACH_FAILED`, `RUNTIME_BINDINGS_ACTIVATION_FAILED`, `HOST_SCRIPT_THREAD_BINDINGS_ATTACH_FAILED`, `SOURCE_RUNTIME_DETACHED`, `TARGET_RUNTIME_DETACHED`, `REENTRANT_EVALUATION`, `ASYNC_RESULT_UNSUPPORTED`, `RESULT_NOT_JSON_SERIALIZABLE`, `JAVASCRIPT_CALL_FAILED`.
- **Resources**: `RESOURCE_PLATFORM_UNSUPPORTED`, `RESOURCE_ROOT_UNAVAILABLE`, `RESOURCE_NOT_FOUND`, `RESOURCE_READ_FAILED`, `RESOURCE_TOO_LARGE` (> 128 MiB), `INVALID_UTF8`.
