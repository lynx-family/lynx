---
name: lynx-host-script-runtime
description: Reference for Lynx Host Script Runtime (HSR), Lynx's programmable AI-facing debugging and inspection interface, covering script APIs, TypeScript declarations (.d.ts), validation rules, Android/iOS module entrypoints, and global CDP (session -1) HSR.* schemas. Use when writing or checking HSR scripts with interceptor, lynxViews, LynxView, resources, runOnUIThread/runOnBackgroundThread/runOnMainThread, HSR.loadScript/HSR.evaluate, or HSR error codes.
---

# Lynx Host Script Runtime (HSR) - AI Debugging & Script API Reference

Foundational **Host Script API, CDP Protocol & Typings** reference for Lynx's programmable AI-facing debugging interface (`oliver/host-script`, `js_libraries/host-script-core`, `core/shell/host_script`, `platform/android/lynx_host_script`, `platform/darwin/ios/lynx/host_script`):

- **Typings & JSDoc (`.d.ts`)**: [references/typings/hsr-runtime.d.ts](references/typings/hsr-runtime.d.ts)
- **Function Semantics, CDP Entry & Error Codes**: [references/api-guide.md](references/api-guide.md)
- **Global CDP Protocol (`HSR.*`) & Native Integration**: [references/cdp-protocol.md](references/cdp-protocol.md)

> **Scope**: Public script APIs, signatures, validation contracts, global CDP (`session -1`) schemas, platform module entrypoints (`org.lynxsdk.lynx:lynx-host-script` on Android, `LynxHostScriptRuntime` on iOS), and error codes.

> **Type Declarations (`TS2403` Guard)**:
> - **Bundled TypeScript**: import from `@lynx-js/host-script` + `import type {} from '@lynx-js/host-script/globals'`. **Never** also include `references/typings/hsr-runtime.d.ts` in the same `tsconfig` (duplicate `unique symbol` / `declare global` triggers `TS2403`). Note: `oliver/host-script/src/globals.ts` omits global `var resources`; import `{ resources }` from `@lynx-js/host-script` when bundling (raw JS uses `globalThis.resources`).
> - **Zero-build raw JS (`// @ts-check`) / standalone lookup**: use [references/typings/hsr-runtime.d.ts](references/typings/hsr-runtime.d.ts) alone.

## Global APIs (`ui`, `bts`, `mts`)

Each process context (`ui`, `bts`, `mts`) runs on its own native thread, separate from page VMs, and outlives individual `LynxView` instances. `HSR.loadScript` starts a fresh `globalThis` for the target thread only and keeps the previous script active if synchronous entry throws.

| Global | Purpose |
| :--- | :--- |
| `interceptor` | `on(event, handler, options?)` and `observe(event, observer, options?)` return disposable subscriptions |
| `lynxViews` | Sync live View lookup: `list()`, `get(viewId)`, `getByDebugRouterSessionId(sid)` |
| `resources` | Async file reader under `getExternalFilesDir(null)/hsr` (`readText`, `readBytes`, max 128 MiB) |
| `runOnUIThread` / `runOnBackgroundThread` / `runOnMainThread` | Sync execution on `ui` / `bts` / `mts` (returns `Promise`) |
| `__hostScriptThread` | `{ readonly thread, runOnMainThread, runOnBackgroundThread, runOnUIThread }` |
| `setTimeout` / `clearTimeout` | Context-owned one-shot timers (`0..2147483647` ms, auto-cancelled on reload/detach) |

## Interceptor Events

| Event | Thread | Signature & Actions |
| :--- | :--- | :--- |
| `view.created` | `ui`, `bts`, `mts` | `(lynxView) => void` (notification only, **no replay**; pair with `lynxViews`) |
| `view.create` | `ui` | `(event, chain, null)` -> `finalize(patch?)` \| `next(patch?)` |
| `view.loadTemplate` | `ui` | `(event, chain, lynxView \| null)` -> `finalize(patch?)` \| `next(patch?)` |
| `view.updateMetaData` | `ui` | `(event, chain, lynxView \| null)` -> `finalize(patch?)` \| `next(patch?)` |
| `view.updateViewport` | `ui` | `(event, chain, lynxView \| null)` -> `finalize(patch?)` \| `next(patch?)` |
| `resource.fetch` | `ui` | `(event, chain, lynxView \| null)` -> `finalize({ url })` \| `mock({ bytes })` \| `next(patch?)` |
| `jsb.call` | `bts` | `(event, chain, lynxView \| null)` -> `finalize({ method?, args?, context? })` \| `mock({ returnValue?, callbacks? })` \| `next(patch?)` |
| `jsb.resolveModule` | `bts` | `(event, chain, lynxView \| null)` -> `finalize()` \| `mock({ methods })` \| `next()` |
| `jsb.result` | `bts` | `(event, chain, lynxView \| null)` -> `finalize({ value })` \| `next(patch?)` |
| `jsb.callback` | `bts` | `(event, chain, lynxView \| null)` -> sync or `Promise` of `finalize({ args })` \| `next(patch?)` |

## Core Contracts

- Use `interceptor.observe` to read a snapshot even after a decision. Its callback receives `(event, lynxView)` without a chain. For `view.created`, both APIs pass only the View. Query `lynxViews` for existing Views.
- Both APIs accept `{ priority }` as the optional third argument. Lower values run first: `'high'` (-1), `'normal'` (default 0), `'low'` (1), or any finite number. Ties preserve registration order. Unknown options throw `TypeError`.
- `chain.next(patch?)` forwards the updated snapshot in priority order. Later writes replace fields, except `view.create.lynxViewConfig` entries merge by key. The chain applies pending changes once at the end.
- `chain.finalize(patch?)` applies the combined patch and skips later decision handlers. Later observers still run. The deprecated `chain.proceed()` alias remains available. A valid `mock()` discards pending request changes (`method`/`args`, while keeping `jsb.call` `context`). Invalid decisions restore the original operation, and a failed result or callback hook preserves the original output (including a mock).
- **`runOn*Thread` string overload**: Evaluates as a top-level script, not a function body; never write a top-level `return` (`SyntaxError`).
- **Whole-fragment data & pre-decoded bundles**: `initialData`/`updateData`/`globalProps` replace the entire fragment (no shallow merge); changing `url` alone in `view.loadTemplate` keeps `source.kind === 'bundle'` unless `source: { kind: 'bytes', bytes }` or `{ kind: 'url' }` is passed.
- **Fresh `globalThis` & serial `HSR.loadScript`**: Each `HSR.loadScript` resets `globalThis` (do not read pre-set `globalThis.__*` into top-level `const`) and shares one global load slot across threads (concurrent loads fail with `HSR_LOAD_IN_PROGRESS`).
