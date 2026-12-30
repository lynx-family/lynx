// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { LynxTemplateData, LynxUpdateMeta } from './data.js';

export type HostScriptErrorCode =
  | 'INVALID_ARGUMENT'
  | 'INVALID_STATE'
  | 'UNSUPPORTED'
  | 'PLATFORM_ERROR';

export interface HostScriptError extends Error {
  readonly code: HostScriptErrorCode;
}

export interface LynxLoadOptions {
  readonly data?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
}

export interface LynxViewTemplateOptions {
  readonly template: ArrayBuffer;
  readonly url: string;
  readonly initialData?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
  readonly processor?: string;
  readonly readOnly?: boolean;
}

export interface LynxSsrOptions {
  readonly data: ArrayBuffer;
  readonly url: string;
  readonly initialData?: LynxTemplateData;
}

export interface LynxReloadTemplateOptions {
  readonly data?: LynxTemplateData;
  readonly globalProps?: LynxTemplateData;
}

/** Android MeasureSpec int32 values, including the size and mode bits. */
export interface LynxUpdateViewportOptions {
  readonly width: number;
  readonly height: number;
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
 * A non-owning proxy for one platform-created View, obtained from `interceptor`.
 * A context caches one proxy per live View; save it and use it later. Every
 * operation is queued to the UI thread and runs after the current call returns.
 */
export interface LynxView {
  /** The engine View identity, shared by every interceptor event. */
  readonly viewId: string;
  /** The current DebugRouter session ID, or null when this View has none. */
  readonly debugRouterSessionId: number | null;
  /** The URL of the most recently committed load; may be empty. */
  readonly url: string;
  /** False once the View is destroyed; operations then return false. */
  readonly available: boolean;
  /** Returns whether the request was accepted. Observe events for page results. */
  loadURL(url: string, options?: LynxLoadOptions): boolean;
  loadTemplate(options: LynxViewTemplateOptions): boolean;
  loadSSR(options: LynxSsrOptions): boolean;
  hydrateSSR(options: LynxSsrOptions): boolean;
  updateMetaData(meta: LynxUpdateMeta): boolean;
  reloadTemplate(options?: LynxReloadTemplateOptions): boolean;
  sendGlobalEvent(name: string, ...args: unknown[]): boolean;
  updateViewport(options: LynxUpdateViewportOptions): boolean;
  /** Requires an available View. Returns this proxy for chaining. */
  on<K extends keyof LynxViewEventMap>(
    event: K,
    listener: LynxViewEventMap[K]
  ): this;
  /** Removes the last matching registration; safe after View destruction. */
  off<K extends keyof LynxViewEventMap>(
    event: K,
    listener: LynxViewEventMap[K]
  ): this;
}

/**
 * Synchronous lookup of live operable platform Views in the current Host Script
 * context. Returns the same per-context cached proxy objects delivered to
 * `interceptor` callbacks.
 */
export interface LynxViews {
  /** Live operable Views in creation order (`viewId` ascending). */
  list(): LynxView[];
  /** Looks up a live View by its canonical decimal `viewId` string. */
  get(viewId: string): LynxView | null;
  /**
   * Looks up the first live View currently bound to the given positive
   * DebugRouter session ID, or null when none matches.
   */
  getByDebugRouterSessionId(debugRouterSessionId: number): LynxView | null;
}

export interface HsrFrameworkViewLifecycleEntry {
  readonly name: string;
  readonly code: number;
  readonly message: string;
  readonly timestamp: number;
}

/** Most recent error reported for a View. */
export interface HsrFrameworkViewError {
  readonly code: number;
  readonly message: string;
  readonly timestamp: number;
}

/**
 * Lightweight View snapshot returned by `hsrFramework.views.list()` by default
 * (without cloning the `lifecycle` array).
 */
export interface HsrFrameworkViewSummary {
  readonly viewId: string;
  readonly available: boolean;
  readonly url: string;
  readonly debugRouterSessionId: number | null;
  readonly seq: number;
  readonly createdAt: number;
  readonly destroyedAt: number | null;
  /** Number of retained lifecycle entries for this View (up to 256). */
  readonly lifecycleCount: number;
  readonly lastError: HsrFrameworkViewError | null;
}

/** Full View snapshot including retained lifecycle entries (up to 256). */
export interface HsrFrameworkViewRecord extends HsrFrameworkViewSummary {
  readonly lifecycle: HsrFrameworkViewLifecycleEntry[];
}

/** Counts of currently live and retained recently-destroyed Views (up to 1024). */
export interface HsrFrameworkViewCounts {
  readonly live: number;
  readonly destroyed: number;
}

/** Options for `hsrFramework.views.list()`. */
export interface HsrFrameworkViewListOptions {
  /** Include retained recently-destroyed Views (up to 1024). Defaults to `false`. */
  readonly includeDestroyed?: boolean;
  /** Include each View's `lifecycle` array. Defaults to `false` to keep list queries lightweight. */
  readonly includeLifecycle?: boolean;
  /** Return only the latest N matching Views (still ordered by `seq` ascending). */
  readonly limit?: number;
}

/** Options for single-View queries (`get` and `getByDebugRouterSessionId`). */
export interface HsrFrameworkViewGetOptions {
  /** Include the View's `lifecycle` array. Defaults to `true`. */
  readonly includeLifecycle?: boolean;
  /** When `includeLifecycle` is enabled, return only the latest K lifecycle entries. */
  readonly lifecycleLimit?: number;
}

/**
 * Persistent View ledger owned by the domain's Framework Realm.
 * Keeps up to 256 lifecycle entries per View and up to 1024 recently-destroyed Views.
 */
export interface HsrFrameworkViews {
  /** Lists Views in ascending `seq` order. Returns lightweight summaries unless `includeLifecycle: true`. */
  list(
    options: HsrFrameworkViewListOptions & { readonly includeLifecycle: true }
  ): HsrFrameworkViewRecord[];
  list(
    options?: HsrFrameworkViewListOptions & {
      readonly includeLifecycle?: false;
    }
  ): HsrFrameworkViewSummary[];
  list(
    options?: HsrFrameworkViewListOptions
  ): (HsrFrameworkViewSummary | HsrFrameworkViewRecord)[];
  /** Looks up one live or retained destroyed View by `viewId` (includes `lifecycle` by default). */
  get(
    viewId: string,
    options: HsrFrameworkViewGetOptions & { readonly includeLifecycle: false }
  ): HsrFrameworkViewSummary | null;
  get(
    viewId: string,
    options?: HsrFrameworkViewGetOptions & { readonly includeLifecycle?: true }
  ): HsrFrameworkViewRecord | null;
  get(
    viewId: string,
    options?: HsrFrameworkViewGetOptions
  ): HsrFrameworkViewSummary | HsrFrameworkViewRecord | null;
  /** Looks up one live or retained destroyed View by positive DebugRouter session ID. */
  getByDebugRouterSessionId(
    debugRouterSessionId: number,
    options: HsrFrameworkViewGetOptions & { readonly includeLifecycle: false }
  ): HsrFrameworkViewSummary | null;
  getByDebugRouterSessionId(
    debugRouterSessionId: number,
    options?: HsrFrameworkViewGetOptions & { readonly includeLifecycle?: true }
  ): HsrFrameworkViewRecord | null;
  getByDebugRouterSessionId(
    debugRouterSessionId: number,
    options?: HsrFrameworkViewGetOptions
  ): HsrFrameworkViewSummary | HsrFrameworkViewRecord | null;
  /** Returns counts of live and retained destroyed Views without copying View records. */
  count(): HsrFrameworkViewCounts;
}

export type HsrDebugScriptOp =
  | 'loadScript'
  | 'evaluate'
  | 'runOnThread'
  | 'bootstrap';

export interface HsrDebugScriptEntry {
  readonly entryId: number;
  readonly op: HsrDebugScriptOp;
  readonly toolId: number;
  readonly prevToolId: number;
  readonly committed: boolean;
  readonly status: 'running' | 'ok' | 'failed';
  readonly error: string | null;
  readonly timestamp: number;
  readonly durationMs: number;
  readonly url: string;
  readonly sourceLength: number;
  readonly sourcePreview: string;
}

export interface HsrDebugInterceptorEntry {
  readonly handlerId: number;
  readonly event: string;
  readonly priority: number;
  readonly orderIndex: number;
  readonly observe: boolean;
  readonly toolId: number;
  readonly sourceEntryId: number | null;
  readonly name: string;
  readonly registeredAt: number;
}

export interface HsrDebugTraceStep {
  readonly handlerId: number;
  readonly sourceEntryId: number | null;
  readonly priority: number;
  readonly name: string;
  readonly action:
    | 'next'
    | 'proceed'
    | 'mock'
    | 'observe'
    | 'async_wait'
    | 'throw'
    | 'invalid';
  readonly durationMs: number;
  readonly patchPreview?: unknown;
  readonly mockPreview?: unknown;
  readonly error?: string;
}

export interface HsrDebugTraceEntry {
  readonly traceId: number;
  readonly timestamp: number;
  readonly durationMs: number;
  readonly event: string;
  readonly viewId: string;
  readonly viewURL: string;
  readonly invocationId: string | null;
  readonly module: string | null;
  readonly method: string | null;
  readonly toolId: number;
  readonly inputPreview: unknown;
  readonly steps: HsrDebugTraceStep[];
  readonly finalOutcome:
    | 'original'
    | 'patched'
    | 'proceeded'
    | 'mocked'
    | 'fallback_on_error'
    | 'cancelled';
  readonly finalOutputPreview?: unknown;
  readonly error: string | null;
}

export interface HsrDebugScriptSource {
  readonly found: boolean;
  readonly entryId: number;
  readonly op?: HsrDebugScriptOp;
  readonly url?: string;
  readonly toolId?: number;
  readonly sourceLength?: number;
  readonly source?: string | null;
}

export interface HsrFrameworkDebug {
  scripts(options?: {
    readonly op?: HsrDebugScriptOp;
    readonly status?: 'running' | 'ok' | 'failed';
    readonly limit?: number;
  }): {
    readonly domain: 'bts' | 'mts' | 'ui';
    readonly activeToolId: number;
    readonly total: number;
    readonly dropped: number;
    readonly items: HsrDebugScriptEntry[];
  };
  scriptSource(entryId: number): HsrDebugScriptSource;
  interceptors(options?: {
    readonly event?: string;
  }): {
    readonly domain: 'bts' | 'mts' | 'ui';
    readonly activeToolId: number;
    readonly total: number;
    readonly items: HsrDebugInterceptorEntry[];
  };
  traces(options?: {
    readonly viewId?: string;
    readonly invocationId?: string;
    readonly event?: string;
    readonly onlyErrors?: boolean;
    readonly afterTraceId?: number;
    readonly limit?: number;
  }): {
    readonly domain: 'bts' | 'mts' | 'ui';
    readonly activeToolId: number;
    readonly tracing: boolean;
    readonly total: number;
    readonly dropped: number;
    readonly cursor: number;
    readonly hasMore: boolean;
    readonly missed: boolean;
    readonly items: HsrDebugTraceEntry[];
  };
  setTracing(enabled: boolean): boolean;
}

/**
 * Persistent Framework Realm API that survives `HSR.loadScript` replacements
 * while keeping each Tool context's `globalThis` isolated and clean.
 */
export interface HsrFramework {
  readonly domain: 'bts' | 'mts' | 'ui';
  readonly views: HsrFrameworkViews;
  readonly debug: HsrFrameworkDebug;
}
