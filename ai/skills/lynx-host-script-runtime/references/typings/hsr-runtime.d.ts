// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/**
 * Lynx Host Script Runtime (HSR) Standalone TypeScript Declarations.
 *
 * Covers user-facing HSR script globals, `oliver/host-script` types,
 * global CDP (`session -1`) schemas, and script/CDP error codes.
 *
 * TS2403 Guard:
 * - Bundled TS projects: import from `@lynx-js/host-script` and
 *   `import type {} from '@lynx-js/host-script/globals'` (import `{ resources }`
 *   explicitly since `globals.ts` omits `var resources`). Do NOT also include this
 *   file in the same `tsconfig`.
 * - Zero-build raw JS (`// @ts-check`) / standalone lookup: use this file alone.
 */

// 1. Contexts, Error Codes, and Copyable Values

/** Process-level HSR execution context (`'bts'` is default for CDP methods). */
export type HostScriptThread = 'bts' | 'mts' | 'ui';

/** Error codes on `HostScriptError.code` thrown by JS script bindings. */
export type HostScriptErrorCode =
  | 'INVALID_ARGUMENT'
  | 'INVALID_STATE'
  | 'UNSUPPORTED'
  | 'PLATFORM_ERROR';

export interface HostScriptError extends Error {
  readonly code: HostScriptErrorCode;
}

/** CDP entry error codes (`global_devtool_hsr_android.cc` and debug stub). */
export type HsrCdpErrorCode =
  | 'HSR_DEBUG_LIBRARY_REQUIRED'
  | 'HSR_DEBUG_DISABLED'
  | 'HSR_LOAD_IN_PROGRESS'
  | 'HSR_SOURCE_LOAD_TIMEOUT'
  | 'HSR_SOURCE_LOAD_FAILED'
  | 'INVALID_SCRIPT_URL'
  | 'HSR_LOAD_FAILED'
  | 'INVALID_SCRIPT_SOURCE';

/** Runtime and resource error codes (`host_script_constants.h`). */
export type HostScriptRuntimeErrorCode =
  | 'INVALID_ARGUMENT'
  | 'INVALID_STATE'
  | 'UNSUPPORTED_COMMAND'
  | 'HSR_DEBUG_DISABLED'
  | 'INVALID_DOMAIN'
  | 'INVALID_SCRIPT_SOURCE'
  | 'RUNTIME_SHUTDOWN'
  | 'RUNTIME_NOT_RUNNING'
  | 'RUNTIME_NOT_READY'
  | 'RUNTIME_LOADING'
  | 'RUNTIME_ALLOCATION_FAILED'
  | 'RUNTIME_BINDINGS_ATTACH_FAILED'
  | 'RUNTIME_BINDINGS_ACTIVATION_FAILED'
  | 'HOST_SCRIPT_THREAD_BINDINGS_ATTACH_FAILED'
  | 'SOURCE_RUNTIME_DETACHED'
  | 'TARGET_RUNTIME_DETACHED'
  | 'REENTRANT_EVALUATION'
  | 'ASYNC_RESULT_UNSUPPORTED'
  | 'RESULT_NOT_JSON_SERIALIZABLE'
  | 'JAVASCRIPT_CALL_FAILED'
  | 'RESOURCE_PLATFORM_UNSUPPORTED'
  | 'RESOURCE_ROOT_UNAVAILABLE'
  | 'RESOURCE_NOT_FOUND'
  | 'RESOURCE_READ_FAILED'
  | 'RESOURCE_TOO_LARGE'
  | 'INVALID_UTF8';

/** Result types rejected by `runOn*Thread` and `HSR.evaluate`. */
export type HostScriptUnsupportedResult =
  | PromiseLike<unknown>
  | Generator<unknown, unknown, unknown>
  | ((...args: never[]) => unknown)
  | symbol
  | bigint;

// ES2022 types are structural. Views expose a backing buffer, and
// SharedArrayBuffer declares an instance species that ArrayBuffer lacks.
type HostScriptArrayBuffer = ArrayBuffer & {
  readonly buffer?: never;
  readonly [Symbol.species]?: never;
};

/** Copyable plain/acyclic interceptor data (TypedArrays, functions, symbols, BigInts, Promises rejected). */
export type HostScriptValue =
  | undefined
  | null
  | boolean
  | number
  | string
  | HostScriptArrayBuffer
  | HostScriptValue[]
  | { [key: string]: HostScriptValue };

/** Copyable record used for `initialData`, `updateData`, and `globalProps` in interceptors. */
export type HostScriptData = { [key: string]: HostScriptValue };

/** JSON-serializable plain object serialized synchronously on `LynxView` method invocation. */
export type LynxTemplateData = Record<string, unknown>;

/** Shape accepted by `LynxUpdateMeta` constructor; runtime requires at least one field in `updateMetaData`. */
export interface LynxUpdateMetaInit {
  updateData?: LynxTemplateData;
  globalProps?: LynxTemplateData;
}

/** At-least-one-field input accepted by `LynxView.updateMetaData` (plain object or `LynxUpdateMeta`). */
export type LynxUpdateMetaInput =
  | LynxUpdateMeta
  | { readonly updateData: LynxTemplateData; readonly globalProps?: LynxTemplateData }
  | { readonly updateData?: LynxTemplateData; readonly globalProps: LynxTemplateData };

declare const lynxUpdateMetaBrand: unique symbol;

/** Optional wrapper class exported by `@lynx-js/host-script` (not a native global in raw JS). */
export declare class LynxUpdateMeta {
  /** Type-only brand preventing empty `{}` objects from bypassing `LynxUpdateMetaInput`. */
  readonly [lynxUpdateMetaBrand]: true;
  updateData?: LynxTemplateData;
  globalProps?: LynxTemplateData;
  constructor(init?: LynxUpdateMetaInit);
}

// 2. Cross-Thread Execution (`runOn*Thread`)

/**
 * Runs synchronous code on a target HSR context (`ui`, `bts`, or `mts`).
 *
 * - Function overload: ordinary, sync, unbound function. Cross-context calls serialize via
 *   `Function.prototype.toString()` (no closures/imports/handles) and copy results through JSON
 *   (preserving `undefined` separately).
 * - Source overload: evaluates as a **top-level script** (never write top-level `return`).
 *
 * @example
 * ```ts
 * await runOnUIThread('globalThis.__ok = true; globalThis.__hostScriptThread.thread;');
 * const ids = await runOnUIThread(() => globalThis.lynxViews.list().map((v) => v.viewId));
 * ```
 */
export interface HostScriptThreadRunner {
  <T>(
    task: () => T extends HostScriptUnsupportedResult ? never : T,
    sourceURL?: string
  ): Promise<T>;
  (source: string, sourceURL?: string): Promise<unknown>;
}

/** Exposed on `globalThis.__hostScriptThread`. Note: `runOnMainThread` targets MTS, not Android UI. */
export interface HostScriptThreadBindings {
  readonly thread: HostScriptThread;
  readonly runOnMainThread: HostScriptThreadRunner;
  readonly runOnBackgroundThread: HostScriptThreadRunner;
  readonly runOnUIThread: HostScriptThreadRunner;
}

// 3. Local HSR Resources (128 MiB limit)

/** Async file reader rooted at Android `Context.getExternalFilesDir(null)/hsr` (relative paths only, max 128 MiB). */
export interface HostScriptResources {
  /** Reads UTF-8 text; rejects with `INVALID_ARGUMENT`, `INVALID_STATE`, `RESOURCE_*`, or `INVALID_UTF8`. */
  readText(path: string): Promise<string>;
  /** Reads binary bytes as `ArrayBuffer`; rejects with `INVALID_ARGUMENT`, `INVALID_STATE`, or `RESOURCE_*`. */
  readBytes(path: string): Promise<ArrayBuffer>;
}

// 4. LynxView Proxy & Synchronous `lynxViews`

export interface LynxLoadOptions {
  readonly data?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
}

export interface LynxViewTemplateOptions {
  /** Non-empty `ArrayBuffer` (1..0x7fffffff bytes; not a TypedArray). */
  readonly template: HostScriptArrayBuffer;
  readonly url: string;
  readonly initialData?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
  readonly processor?: string;
  readonly readOnly?: boolean;
}

export interface LynxSsrOptions {
  /** Non-empty `ArrayBuffer` SSR payload. */
  readonly data: HostScriptArrayBuffer;
  readonly url: string;
  readonly initialData?: LynxTemplateData;
}

export interface LynxReloadTemplateOptions {
  readonly data?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
}

/** Signed int32 Android `MeasureSpec` values (mode bits `0`/`1`/`2` only; mode `3` invalid). */
export interface LynxUpdateViewportOptions {
  readonly width: number;
  readonly height: number;
  /** Defaults to `true`. */
  readonly needLayout?: boolean;
}

export interface LynxViewEventMap {
  loadSuccess: () => void;
  firstScreen: () => void;
  pageUpdate: () => void;
  dataUpdated: () => void;
  error: (code: number, message: string) => void;
  destroyed: () => void;
}

/**
 * Frozen, non-owning per-context cached proxy for one live `LynxView`.
 * Page methods return sync `boolean` (UI-thread queue acceptance, NOT completion) and throw
 * `INVALID_ARGUMENT` on bad args. `loadURL`/`loadTemplate`/`updateMetaData` emit `origin: 'host-script'`.
 */
export interface LynxView {
  readonly viewId: string;
  readonly debugRouterSessionId: number | null;
  readonly url: string;
  readonly available: boolean;
  loadURL(url: string, options?: LynxLoadOptions): boolean;
  loadTemplate(options: LynxViewTemplateOptions): boolean;
  /** Bypasses `view.loadTemplate`. */
  loadSSR(options: LynxSsrOptions): boolean;
  /** Bypasses `view.loadTemplate`. */
  hydrateSSR(options: LynxSsrOptions): boolean;
  /** Requires at least one of `updateData` or `globalProps`. */
  updateMetaData(meta: LynxUpdateMetaInput): boolean;
  /** Bypasses `view.loadTemplate`. */
  reloadTemplate(options?: LynxReloadTemplateOptions): boolean;
  /** Variadic JSON-serializable positional args (strings are not auto-parsed as JSON). */
  sendGlobalEvent(name: string, ...args: unknown[]): boolean;
  updateViewport(options: LynxUpdateViewportOptions): boolean;
  /** Requires `available === true` (throws `INVALID_STATE` otherwise). Returns `this`. */
  on<K extends keyof LynxViewEventMap>(event: K, listener: LynxViewEventMap[K]): this;
  /** Removes last matching registration; safe after destruction. Returns `this`. */
  off<K extends keyof LynxViewEventMap>(event: K, listener: LynxViewEventMap[K]): this;
}

/** Synchronous lookup of live operable `LynxView` proxies (`globalThis.lynxViews`). */
export interface LynxViews {
  /** Live Views in ascending `viewId` creation order. */
  list(): LynxView[];
  /** Canonical decimal `viewId` string; throws `INVALID_ARGUMENT` if non-string. */
  get(viewId: string): LynxView | null;
  /** Positive integer DebugRouter session ID; throws `INVALID_ARGUMENT` if non-integer. */
  getByDebugRouterSessionId(debugRouterSessionId: number): LynxView | null;
}

// 5. Interceptor Chains, Events, Patches, and Mocks

export interface HostScriptSubscription {
  /** Idempotent: unregisters handler, revokes `jsb.resolveModule` methods, cancels pending async callbacks. */
  dispose(): void;
}

export interface HostScriptFinalize<Patch> {
  readonly action: 'finalize';
  readonly payload: Patch;
}

export interface HostScriptProceed<Patch> {
  readonly action: 'proceed';
  readonly payload: Patch;
}

export interface HostScriptProceedChain<Patch> {
  /** @deprecated Use finalize() to finish the chain. */
  proceed(patch?: Patch): HostScriptProceed<Patch>;
}

export interface HostScriptNext<Patch = Record<string, never>> {
  readonly action: 'next';
  readonly payload: Patch;
}

type HostScriptPatchDecision<Patch> =
  | HostScriptNext<Patch>
  | HostScriptFinalize<Patch>
  | HostScriptProceed<Patch>;

export interface HostScriptDecisionChain<Patch>
  extends HostScriptProceedChain<Patch> {
  /** Forward the patch in priority order. The chain applies pending changes at the end. */
  next(patch?: Patch): HostScriptNext<Patch>;
  /** Apply this patch and skip later decision handlers. */
  finalize(patch?: Patch): HostScriptFinalize<Patch>;
}

export type HostScriptOperationOrigin = 'host' | 'host-script';

declare const originalTemplateSource: unique symbol;

/** Read-only original template source descriptor (bytes/handles never exposed). */
export interface HostScriptTemplateSource {
  readonly kind: 'url' | 'bytes' | 'buffer' | 'bundle';
  readonly size?: number;
  readonly [originalTemplateSource]: true;
}

/** Valid `view.loadTemplate` source patch: `{ kind: 'url' }`, `{ kind: 'bytes', bytes }`, or original descriptor. */
export type HostScriptTemplateSourcePatch =
  | { kind: 'url'; bytes?: never; size?: never }
  | { kind: 'bytes'; bytes: HostScriptArrayBuffer; size?: never }
  | HostScriptTemplateSource;

export interface HostScriptLoadTemplateRequest {
  readonly url: string;
  readonly source: HostScriptTemplateSource;
  readonly initialData?: HostScriptData | null;
  readonly globalProps?: HostScriptData | null;
}

export interface HostScriptLoadTemplateEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly origin: HostScriptOperationOrigin;
  readonly request: HostScriptLoadTemplateRequest;
}

/** Whole-fragment replacement for `initialData`/`globalProps` (`null` removes; omitted/`undefined` preserves). */
export interface HostScriptLoadTemplatePatch {
  url?: string;
  source?: HostScriptTemplateSourcePatch;
  initialData?: HostScriptData | null;
  globalProps?: HostScriptData | null;
}

/** Whole-fragment replacement for `updateData`/`globalProps` (`null` removes; omitted/`undefined` preserves). */
export interface HostScriptUpdateMetaDataPatch {
  updateData?: HostScriptData | null;
  globalProps?: HostScriptData | null;
}

export interface HostScriptUpdateMetaDataEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly origin: HostScriptOperationOrigin;
  readonly request: Readonly<HostScriptUpdateMetaDataPatch>;
}

/** Signed int32 Android `MeasureSpec` pair. */
export interface HostScriptViewport {
  readonly width: number;
  readonly height: number;
}

export type HostScriptViewportPatch = Partial<Record<'width' | 'height', number>>;

export interface HostScriptSize {
  readonly width: number;
  readonly height: number;
}

export interface HostScriptCreateRequest {
  /** 0 ALL_ON_UI, 1 MOST_ON_TASM, 2 PART_ON_LAYOUT, 3 MULTI_THREADS. */
  readonly threadStrategy: 0 | 1 | 2 | 3;
  readonly enableJSRuntime: boolean;
  readonly enableAirStrictMode: boolean;
  readonly enableMTSModule: boolean;
  readonly presetMeasuredSpec?: HostScriptViewport;
  readonly screenSize?: HostScriptSize;
  /** Undefined unless the host builder explicitly overrode density. */
  readonly density?: number;
  readonly fontScale: number;
  readonly forceDarkAllowed: boolean;
  readonly lynxViewConfig?: Readonly<Record<string, string>>;
  readonly deviceScreenSize?: HostScriptSize;
}

/** Applied to a copy of the builder; `lynxViewConfig` merges; `deviceScreenSize` accepted only unchanged. */
export interface HostScriptCreatePatch {
  threadStrategy?: 0 | 1 | 2 | 3;
  enableJSRuntime?: boolean;
  enableAirStrictMode?: boolean;
  enableMTSModule?: boolean;
  presetMeasuredSpec?: HostScriptViewport;
  screenSize?: { width: number; height: number };
  density?: number;
  fontScale?: number;
  forceDarkAllowed?: boolean;
  lynxViewConfig?: Record<string, string>;
  deviceScreenSize?: HostScriptSize;
}

export interface HostScriptCreateEvent {
  readonly viewURL: string;
  readonly request: HostScriptCreateRequest;
}

export interface HostScriptUpdateViewportEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly request: HostScriptViewport;
}

export interface HostScriptResourceFetchRequest {
  readonly url: string;
}

export type HostScriptResourceFetchType = 'lazyBundle' | 'frame' | 'externalJs';

export interface HostScriptResourceFetchEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly request: HostScriptResourceFetchRequest;
  readonly resourceType: HostScriptResourceFetchType;
}

export interface HostScriptResourceFetchPatch {
  url?: string;
}

export interface HostScriptResourceFetchMockPayload {
  /** Non-empty `ArrayBuffer` (strictly 1 key). */
  bytes: HostScriptArrayBuffer;
}

export interface HostScriptResourceFetchMock {
  readonly action: 'mock';
  readonly payload: HostScriptResourceFetchMockPayload;
}

export interface HostScriptResourceFetchChain
  extends HostScriptDecisionChain<HostScriptResourceFetchPatch> {
  mock(payload: HostScriptResourceFetchMockPayload): HostScriptResourceFetchMock;
}

export interface HostScriptJsbEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly invocationId: string;
  readonly module: string;
  readonly method: string;
  /** `true` for modules exposed via `jsb.resolveModule` (must be answered with `chain.mock` in `jsb.call`). */
  readonly missingModule?: true;
  readonly context?: HostScriptValue;
}

export interface HostScriptJsbCallEvent extends HostScriptJsbEvent {
  readonly args: HostScriptValue[];
  readonly callbackIndices: number[];
  readonly opaqueIndices: number[];
}

/** `args` must preserve length and every `{ callback: i }` / `{ opaque: i }` placeholder. */
export interface HostScriptJsbCallPatch {
  method?: string;
  args?: HostScriptValue[];
  context?: HostScriptValue;
}

/** Strictly 2 keys; `argumentIndex` must be in `event.callbackIndices` and used at most once. */
export interface HostScriptJsbMockCallback {
  argumentIndex: number;
  args: HostScriptValue[];
}

/** Strictly `returnValue` and/or `callbacks` (descriptors or real `Promise`s); explicit `undefined` equals omission. */
export interface HostScriptJsbMockPayload {
  returnValue?: HostScriptValue;
  callbacks?:
    | (HostScriptJsbMockCallback | Promise<HostScriptJsbMockCallback>)[]
    | undefined;
}

export interface HostScriptJsbMock {
  readonly action: 'mock';
  readonly payload: HostScriptJsbMockPayload;
}

export interface HostScriptJsbCallChain extends HostScriptDecisionChain<HostScriptJsbCallPatch> {
  mock(payload?: HostScriptJsbMockPayload): HostScriptJsbMock;
}

export interface HostScriptResolveModuleEvent {
  readonly viewId: string;
  readonly viewURL: string;
  readonly module: string;
}

export interface HostScriptResolveModuleMock {
  readonly action: 'mock';
  readonly payload: { readonly methods: readonly string[] };
}

export interface HostScriptResolveModuleChain
  extends HostScriptDecisionChain<Record<string, never>> {
  mock(payload: HostScriptResolveModuleMock['payload']): HostScriptResolveModuleMock;
}

export interface HostScriptJsbResultEvent extends HostScriptJsbEvent {
  /** `true` when `jsb.call` answered this invocation via `chain.mock()`. */
  readonly mocked?: true;
  readonly value: HostScriptValue;
}

/** Explicit `{ value: undefined }` replaces return value with `undefined`. */
export interface HostScriptJsbResultPatch {
  value?: HostScriptValue;
}

export interface HostScriptJsbCallbackEvent extends HostScriptJsbEvent {
  /** `true` when `jsb.call` answered this invocation via `chain.mock()`. */
  readonly mocked?: true;
  readonly argumentIndex: number;
  readonly args: HostScriptValue[];
}

export interface HostScriptJsbCallbackPatch {
  args?: HostScriptValue[];
}

export interface HostScriptInterceptorHandlerMap {
  'view.created': (lynxView: LynxView) => void;
  'view.create': (
    event: HostScriptCreateEvent,
    chain: HostScriptDecisionChain<HostScriptCreatePatch>,
    lynxView: null
  ) => HostScriptPatchDecision<HostScriptCreatePatch>;
  'view.loadTemplate': (
    event: HostScriptLoadTemplateEvent,
    chain: HostScriptDecisionChain<HostScriptLoadTemplatePatch>,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptLoadTemplatePatch>;
  'view.updateMetaData': (
    event: HostScriptUpdateMetaDataEvent,
    chain: HostScriptDecisionChain<HostScriptUpdateMetaDataPatch>,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptUpdateMetaDataPatch>;
  'view.updateViewport': (
    event: HostScriptUpdateViewportEvent,
    chain: HostScriptDecisionChain<HostScriptViewportPatch>,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptViewportPatch>;
  'resource.fetch': (
    event: HostScriptResourceFetchEvent,
    chain: HostScriptResourceFetchChain,
    lynxView: LynxView | null
  ) =>
    | HostScriptPatchDecision<HostScriptResourceFetchPatch>
    | HostScriptResourceFetchMock;
  'jsb.call': (
    event: HostScriptJsbCallEvent,
    chain: HostScriptJsbCallChain,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptJsbCallPatch> | HostScriptJsbMock;
  'jsb.resolveModule': (
    event: HostScriptResolveModuleEvent,
    chain: HostScriptResolveModuleChain,
    lynxView: LynxView | null
  ) =>
    | HostScriptPatchDecision<Record<string, never>>
    | HostScriptResolveModuleMock;
  'jsb.result': (
    event: HostScriptJsbResultEvent,
    chain: HostScriptDecisionChain<HostScriptJsbResultPatch>,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptJsbResultPatch>;
  'jsb.callback': (
    event: HostScriptJsbCallbackEvent,
    chain: HostScriptDecisionChain<HostScriptJsbCallbackPatch>,
    lynxView: LynxView | null
  ) =>
    | HostScriptPatchDecision<HostScriptJsbCallbackPatch>
    | Promise<HostScriptPatchDecision<HostScriptJsbCallbackPatch>>;
}

export type HostScriptObserver<K extends keyof HostScriptInterceptorHandlerMap> =
  [K] extends ['view.created']
    ? (lynxView: LynxView) => void
    : (
        event: Parameters<HostScriptInterceptorHandlerMap[K]>[0],
        lynxView: Parameters<HostScriptInterceptorHandlerMap[K]>[2]
      ) => void;

export interface HostScriptInterceptorOptions {
  /** high = -1, normal (default) = 0, low = 1. Fractions are allowed. */
  readonly priority?: 'high' | 'normal' | 'low' | number;
}

export interface HostScriptInterceptor {
  /** JSB runs on BTS, View and resource decisions on UI, view.created on any domain.
   * Priorities run in ascending order: high (-1), normal (default 0), low (1)
   * or any finite number. Ties preserve registration order.
   * next(patch?) continues the chain. finalize() and mock() skip later decisions. */
  on<K extends keyof HostScriptInterceptorHandlerMap>(
    event: K,
    handler: HostScriptInterceptorHandlerMap[K],
    options?: HostScriptInterceptorOptions
  ): HostScriptSubscription;
  /** Observe on the same domain and in the same order as on(), even after a decision.
   * Lower finite values run first: high (-1), normal (default 0), low (1).
   * No chain is supplied. The return value is ignored and never awaited. */
  observe<K extends keyof HostScriptInterceptorHandlerMap>(
    event: K,
    observer: HostScriptObserver<K>,
    options?: HostScriptInterceptorOptions
  ): HostScriptSubscription;
}

// 6. Global CDP Wire Types (`session -1`)

export type HsrCdpScriptSource =
  | { readonly type: 'inline'; readonly script: string }
  | { readonly type: 'url'; readonly url: string };

/** `HSR.loadScript` params (max 16 MiB UTF-8; default `thread: 'bts'`; serial across threads). */
export interface HsrCdpLoadScriptParams {
  readonly thread?: HostScriptThread;
  readonly source: HsrCdpScriptSource;
}

/** `HSR.evaluate` params (max 16 MiB UTF-8; `""` evaluates as `void 0;` -> `undefined`). */
export interface HsrCdpEvaluateParams {
  readonly thread?: HostScriptThread;
  readonly expression: string;
}

export type HsrCdpEvaluateResult =
  | { readonly valueType: 'undefined' }
  | { readonly valueType: 'json'; readonly value: unknown };

/** Unsolicited push on global session `-1` (`HSR.messageReceived`). */
export interface HsrCdpMessageReceivedEvent {
  readonly message: string;
}

// 7. Native Process Globals

declare global {
  var interceptor: HostScriptInterceptor;
  var lynxViews: LynxViews;
  var resources: HostScriptResources;
  var __hostScriptThread: HostScriptThreadBindings;
  var runOnMainThread: HostScriptThreadRunner;
  var runOnBackgroundThread: HostScriptThreadRunner;
  var runOnUIThread: HostScriptThreadRunner;
  /** Context-owned one-shot timer (`0..2147483647` ms; returns `undefined` if detached). */
  function setTimeout<Args extends unknown[]>(
    callback: (...args: Args) => void,
    delay?: number,
    ...args: Args
  ): number;
  function clearTimeout(id: number): void;
}
