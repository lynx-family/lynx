// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { LynxView } from './types.js';

export type HostScriptThread = 'bts' | 'mts' | 'ui';

/** Results native code rejects: async values, generators, and values that
 * JSON cannot encode across contexts. */
type HostScriptUnsupportedResult =
  | PromiseLike<unknown>
  | Generator<unknown, unknown, unknown>
  | ((...args: never[]) => unknown)
  | symbol
  | bigint;

/** Functions must be ordinary, synchronous, and unbound. Cross-context calls
 * copy source, not closures; their results are copied through JSON, so for
 * example a Date resolves as its ISO string there. */
export interface HostScriptThreadRunner {
  <T>(
    task: () => T extends HostScriptUnsupportedResult ? never : T,
    sourceURL?: string
  ): Promise<T>;
  (source: string, sourceURL?: string): Promise<unknown>;
}

export interface HostScriptThreadBindings {
  readonly thread: HostScriptThread;
  readonly runOnMainThread: HostScriptThreadRunner;
  readonly runOnBackgroundThread: HostScriptThreadRunner;
  readonly runOnUIThread: HostScriptThreadRunner;
}

/** Copyable interceptor data; numbers must be finite and objects acyclic/plain. */
export type HostScriptValue =
  | undefined
  | null
  | boolean
  | number
  | string
  | ArrayBuffer
  | HostScriptValue[]
  | { [key: string]: HostScriptValue };

/** A copyable record, such as page data or global props. */
export type HostScriptData = { [key: string]: HostScriptValue };

export interface HostScriptSubscription {
  /** Idempotent; releases this handler in its owning context. */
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

/** Whether a Host Script `LynxView` command started the operation. Use it to
 * skip a script's own operations; work that a page then starts is "host". */
export type HostScriptOperationOrigin = 'host' | 'host-script';

declare const originalTemplateSource: unique symbol;

/** Describes the original source without exposing its bytes or native handle. */
export interface HostScriptTemplateSource {
  readonly kind: 'url' | 'bytes' | 'buffer' | 'bundle';
  /** Present for nonempty byte arrays and buffers. */
  readonly size?: number;
  /** Type-only brand: a patch can pass back the original, not construct one. */
  readonly [originalTemplateSource]: true;
}

/** A URL/nonempty ArrayBuffer replacement, or the original descriptor
 * unchanged. New buffer/bundle descriptors cannot create native sources. */
export type HostScriptTemplateSourcePatch =
  | { kind: 'url'; bytes?: never; size?: never }
  | { kind: 'bytes'; bytes: ArrayBuffer; size?: never }
  | HostScriptTemplateSource;

export interface HostScriptLoadTemplateRequest {
  readonly url: string;
  readonly source: HostScriptTemplateSource;
  readonly initialData?: HostScriptData | null;
  readonly globalProps?: HostScriptData | null;
}

export interface HostScriptLoadTemplateEvent {
  /** Engine View identity, shared with JSB events. */
  readonly viewId: string;
  /** Snapshot of this load's request.url. Empty when unavailable. */
  readonly viewURL: string;
  readonly origin: HostScriptOperationOrigin;
  readonly request: HostScriptLoadTemplateRequest;
}

export interface HostScriptLoadTemplatePatch {
  url?: string;
  source?: HostScriptTemplateSourcePatch;
  /** Omission (or undefined) preserves the fragment; null removes it. */
  initialData?: HostScriptData | null;
  globalProps?: HostScriptData | null;
}

export interface HostScriptUpdateMetaDataPatch {
  /** Omission (or undefined) preserves the fragment; null removes it. */
  updateData?: HostScriptData | null;
  globalProps?: HostScriptData | null;
}

export interface HostScriptUpdateMetaDataEvent {
  readonly viewId: string;
  /** Snapshot of the View's current load URL. Empty when unavailable. */
  readonly viewURL: string;
  readonly origin: HostScriptOperationOrigin;
  readonly request: Readonly<HostScriptUpdateMetaDataPatch>;
}

export interface HostScriptJsbEvent {
  readonly viewId: string;
  /** Snapshot of the View's current load URL. Empty when unavailable. */
  readonly viewURL: string;
  readonly invocationId: string;
  readonly module: string;
  readonly method: string;
  /** Set when replay supplies the module after the real registry lookup misses. */
  readonly missingModule?: true;
  /** Snapshot supplied by jsb.call; present on this call's result/callbacks. */
  readonly context?: HostScriptValue;
}

export interface HostScriptJsbCallEvent extends HostScriptJsbEvent {
  /** Callback/opaque slots contain { callback: index } / { opaque: index }. */
  readonly args: HostScriptValue[];
  readonly callbackIndices: number[];
  readonly opaqueIndices: number[];
}

export interface HostScriptJsbCallPatch {
  /** Redirect to an existing method of the same module; args must be compatible. */
  method?: string;
  /** Preserve argument count and all callback/opaque placeholders. */
  args?: HostScriptValue[];
  /** Copyable per-call data, released with the invocation and its callbacks. */
  context?: HostScriptValue;
}

export interface HostScriptJsbMockCallback {
  argumentIndex: number;
  args: HostScriptValue[];
}

export interface HostScriptJsbMockPayload {
  returnValue?: HostScriptValue;
  /** Each registered callback index may be delivered at most once, async. */
  callbacks?:
    | (HostScriptJsbMockCallback | Promise<HostScriptJsbMockCallback>)[]
    | undefined;
}

export interface HostScriptJsbMock {
  readonly action: 'mock';
  readonly payload: HostScriptJsbMockPayload;
}

export interface HostScriptJsbCallChain
  extends HostScriptDecisionChain<HostScriptJsbCallPatch> {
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
  /** Expose these methods until the resolver is disposed. Handle calls in jsb.call. */
  mock(
    payload: HostScriptResolveModuleMock['payload']
  ): HostScriptResolveModuleMock;
}

export interface HostScriptJsbResultEvent extends HostScriptJsbEvent {
  /** Set when jsb.call answered this invocation via chain.mock(). */
  readonly mocked?: true;
  readonly value: HostScriptValue;
}

export interface HostScriptJsbResultPatch {
  value?: HostScriptValue;
}

export interface HostScriptJsbCallbackEvent extends HostScriptJsbEvent {
  /** Set when jsb.call answered this invocation via chain.mock(). */
  readonly mocked?: true;
  readonly argumentIndex: number;
  readonly args: HostScriptValue[];
}

export interface HostScriptJsbCallbackPatch {
  args?: HostScriptValue[];
}

/** Android MeasureSpec int32 values, including the size and mode bits. */
export interface HostScriptViewport {
  readonly width: number;
  readonly height: number;
}

/** Omitted dimensions keep their original MeasureSpec. */
export type HostScriptViewportPatch = Partial<
  Record<'width' | 'height', number>
>;

export interface HostScriptSize {
  readonly width: number;
  readonly height: number;
}

/** The effective builder configuration of a View about to be constructed. */
export interface HostScriptCreateRequest {
  /** 0 ALL_ON_UI, 1 MOST_ON_TASM, 2 PART_ON_LAYOUT, 3 MULTI_THREADS. */
  readonly threadStrategy: 0 | 1 | 2 | 3;
  readonly enableJSRuntime: boolean;
  readonly enableAirStrictMode: boolean;
  readonly enableMTSModule: boolean;
  /** Present when the builder presets a measure spec. */
  readonly presetMeasuredSpec?: HostScriptViewport;
  /** Present when the builder overrides the screen size. */
  readonly screenSize?: HostScriptSize;
  /** Present when the builder overrides the density. */
  readonly density?: number;
  readonly fontScale: number;
  readonly forceDarkAllowed: boolean;
  readonly lynxViewConfig?: Readonly<Record<string, string>>;
  /** The real screen size of the device; read-only. */
  readonly deviceScreenSize?: HostScriptSize;
}

/** Applies to a copy of the builder; the host's builder is never changed. */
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
  /** Merged into the builder's configuration. */
  lynxViewConfig?: Record<string, string>;
  /** Accepted only unchanged, so a spread request is a valid patch. */
  deviceScreenSize?: HostScriptSize;
}

export interface HostScriptCreateEvent {
  /** Empty: the View has no identity before construction. */
  readonly viewURL: string;
  readonly request: HostScriptCreateRequest;
}

export interface HostScriptUpdateViewportEvent {
  readonly viewId: string;
  /** Snapshot of the View's current load URL. Empty when unavailable. */
  readonly viewURL: string;
  readonly request: HostScriptViewport;
}

export interface HostScriptResourceFetchRequest {
  readonly url: string;
}

export type HostScriptResourceFetchType = 'lazyBundle' | 'frame' | 'externalJs';

export interface HostScriptResourceFetchEvent {
  readonly viewId: string;
  /** Snapshot of the View's current load URL. Empty when unavailable. */
  readonly viewURL: string;
  readonly request: HostScriptResourceFetchRequest;
  readonly resourceType: HostScriptResourceFetchType;
}

export interface HostScriptResourceFetchPatch {
  /** Fetch this URL instead. */
  url?: string;
}

export interface HostScriptResourceFetchMockPayload {
  /** Nonempty template or script bytes answering the fetch without loading it. */
  bytes: ArrayBuffer;
}

export interface HostScriptResourceFetchMock {
  readonly action: 'mock';
  readonly payload: HostScriptResourceFetchMockPayload;
}

export interface HostScriptResourceFetchChain
  extends HostScriptDecisionChain<HostScriptResourceFetchPatch> {
  mock(
    payload: HostScriptResourceFetchMockPayload
  ): HostScriptResourceFetchMock;
}

/** Decision handlers receive the event's View proxy, or null when the event
 * comes from a render without an operable platform View. */
export interface HostScriptInterceptorHandlerMap {
  /** Notifies for Views created after registration; use `lynxViews` for
   * existing Views. Errors are isolated per subscriber. */
  'view.created': (lynxView: LynxView) => void;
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
  'jsb.call': (
    event: HostScriptJsbCallEvent,
    chain: HostScriptJsbCallChain,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptJsbCallPatch> | HostScriptJsbMock;
  /** Runs when both host and extension module lookups miss on BTS. */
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
  /** Before a View reads its builder; the proxy is always null. */
  'view.create': (
    event: HostScriptCreateEvent,
    chain: HostScriptDecisionChain<HostScriptCreatePatch>,
    lynxView: null
  ) => HostScriptPatchDecision<HostScriptCreatePatch>;
  'view.updateViewport': (
    event: HostScriptUpdateViewportEvent,
    chain: HostScriptDecisionChain<HostScriptViewportPatch>,
    lynxView: LynxView | null
  ) => HostScriptPatchDecision<HostScriptViewportPatch>;
  /** Runs on Android UI for lazy bundle, frame, or external JS requests. */
  'resource.fetch': (
    event: HostScriptResourceFetchEvent,
    chain: HostScriptResourceFetchChain,
    lynxView: LynxView | null
  ) =>
    | HostScriptPatchDecision<HostScriptResourceFetchPatch>
    | HostScriptResourceFetchMock;
}

export type HostScriptObserver<
  K extends keyof HostScriptInterceptorHandlerMap
> = [K] extends ['view.created']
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
