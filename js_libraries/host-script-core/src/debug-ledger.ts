// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics } from './intrinsics.js';
import {
  DispatchStatus,
  InterceptKind,
  InterceptKindNames,
} from './protocol.js';
import type { DispatchOutcome, HostScriptDomain } from './protocol.js';

export type HsrDebugScriptOp =
  | 'loadScript'
  | 'evaluate'
  | 'runOnThread'
  | 'bootstrap';

export type HsrDebugStepAction =
  | 'next'
  | 'proceed'
  | 'mock'
  | 'observe'
  | 'async_wait'
  | 'throw'
  | 'invalid';
export type HsrDebugFinalOutcome =
  | 'original'
  | 'patched'
  | 'proceeded'
  | 'mocked'
  | 'fallback_on_error'
  | 'cancelled';

export interface HsrDebugScriptEntry {
  entryId: number;
  op: HsrDebugScriptOp;
  namespace: string;
  toolId: number;
  prevToolId: number;
  committed: boolean;
  status: 'running' | 'ok' | 'failed';
  error: string | null;
  timestamp: number;
  durationMs: number;
  url: string;
  sourceLength: number;
  sourcePreview: string;
}

export interface HsrDebugInterceptorEntry {
  handlerId: number;
  namespace: string;
  event: string;
  priority: number;
  orderIndex: number;
  observe: boolean;
  toolId: number;
  sourceEntryId: number | null;
  name: string;
  registeredAt: number;
}

export interface HsrDebugTraceStep {
  handlerId: number;
  namespace: string;
  sourceEntryId: number | null;
  priority: number;
  name: string;
  action: HsrDebugStepAction;
  durationMs: number;
  patchPreview?: unknown;
  mockPreview?: unknown;
  error?: string;
}

export interface HsrDebugTraceEntry {
  traceId: number;
  timestamp: number;
  durationMs: number;
  event: string;
  viewId: string;
  viewURL: string;
  invocationId: string | null;
  module: string | null;
  method: string | null;
  toolId: number;
  inputPreview: unknown;
  steps: HsrDebugTraceStep[];
  finalOutcome: HsrDebugFinalOutcome;
  finalOutputPreview?: unknown;
  error: string | null;
}

export interface TraceHandlerRef {
  id: number;
  namespace: string;
  sourceEntryId: number | null;
  priority: number;
  name: string;
}

export type DecisionResult =
  | { type: 'next'; patch?: unknown }
  | { type: 'outcome'; outcome: DispatchOutcome | undefined; patch?: unknown };

export interface TraceDraft {
  trace: HsrDebugTraceEntry;
  startTime: number;
  pendingStepIndex: number;
  finalized: boolean;
}

export interface DebugLedgerDeps {
  domain: HostScriptDomain;
  getActiveToolId: (
    preferredToolId?: number,
    explicitNamespace?: string
  ) => number;
  getActiveInterceptors: (
    event?: string,
    namespace?: string
  ) => HsrDebugInterceptorEntry[];
  isTracingEnabled: () => boolean;
}

interface StoredScript {
  entry: HsrDebugScriptEntry;
  fullSource: string;
}

const MAX_SCRIPTS = 1000;
const MAX_TRACES = 10000;
const MAX_SOURCE_PREVIEW = 200;
const DEFAULT_TRACE_LIMIT = 200;
const MAX_PREVIEW_DEPTH = 56;
const INVALID_DECISION_ERR = 'Invalid interceptor decision';

const str = (v: unknown) => (typeof v === 'string' ? v : undefined);
const num = (v: unknown) => (typeof v === 'number' ? v : 0);

function safePreview(val: unknown, intrinsics: Intrinsics): unknown {
  const seen = intrinsics.createSafeSet<object>();
  const visit = (node: unknown, depth: number): unknown => {
    const t = typeof node;
    if (node === null || t === 'boolean' || t === 'string') return node;
    if (t === 'number') {
      return intrinsics.NumberIsFinite(node)
        ? node
        : '[' + intrinsics.String(node) + ']';
    }
    if (t !== 'object') return '[' + t + ']';
    const obj = node as object;
    if (seen.has(obj)) return '[Circular]';
    if (depth >= MAX_PREVIEW_DEPTH) return '[MaxDepth]';
    const abLen = intrinsics.getArrayBufferByteLength(node);
    if (abLen !== null || intrinsics.ArrayBufferIsView(node)) {
      return {
        kind: 'bytes',
        byteLength: abLen ?? (node as ArrayBufferView).byteLength,
      };
    }
    seen.add(obj);
    try {
      if (intrinsics.ArrayIsArray(node)) {
        const arr: unknown[] = [];
        for (let i = 0; i < node.length; i++)
          arr.push(visit(node[i], depth + 1));
        return arr;
      }
      if (!intrinsics.isPlainObject(node)) return '[Object]';
      const keys = intrinsics.ObjectKeys(node);
      const out = intrinsics.ObjectCreate(null) as Record<string, unknown>;
      for (let i = 0; i < keys.length; i++)
        out[keys[i]] = visit(node[keys[i]], depth + 1);
      return out;
    } finally {
      seen.delete(obj);
    }
  };
  return visit(val, 0);
}

const passiveOutputOf = (kind: number, event: Record<string, unknown>) =>
  kind === InterceptKind.JsbResult
    ? { value: event.value }
    : kind === InterceptKind.JsbCallback
    ? { args: event.args }
    : undefined;

function inputPreviewOf(
  kind: number,
  event: Record<string, unknown>,
  target: Record<string, unknown>
): unknown {
  const { module, method, args, value, argumentIndex, resourceType } = event;
  if (kind === InterceptKind.JsbCall) return { module, method, args };
  if (kind === InterceptKind.JsbResult) return { module, method, value };
  if (kind === InterceptKind.JsbCallback)
    return { module, method, argumentIndex, args };
  if (kind === InterceptKind.JsbResolveModule) return { module };
  if (kind === InterceptKind.ResourceFetch)
    return { resourceType, request: target };
  return target;
}

export function createDebugLedger(
  deps: DebugLedgerDeps,
  intrinsics: Intrinsics
) {
  let nextScriptId = 1;
  let nextTraceId = 1;
  let scriptsDropped = 0;
  let tracesDropped = 0;

  const scripts: StoredScript[] = [];
  const activeFrames: StoredScript[] = [];
  const traces: HsrDebugTraceEntry[] = [];
  const scriptOps = new intrinsics.Set<string>([
    'loadScript',
    'evaluate',
    'runOnThread',
    'bootstrap',
  ]);

  const nonNegInt = (v: unknown) =>
    typeof v === 'number' &&
    intrinsics.NumberIsFinite(v) &&
    intrinsics.MathFloor(v) === v &&
    v >= 0
      ? v
      : undefined;

  const preview = (val: unknown) => safePreview(val, intrinsics);

  const recordStep = (
    draft: TraceDraft | null,
    entry: TraceHandlerRef,
    action: HsrDebugStepAction,
    durationMs: number,
    error?: string
  ): HsrDebugTraceStep | undefined => {
    if (!draft) return undefined;
    const step: HsrDebugTraceStep = {
      handlerId: entry.id,
      namespace: entry.namespace,
      sourceEntryId: entry.sourceEntryId,
      priority: entry.priority,
      name: entry.name,
      action,
      durationMs,
    };
    if (error !== undefined) step.error = error;
    draft.trace.steps.push(step);
    return step;
  };

  const finalizeTrace = (
    draft: TraceDraft | null,
    outcome: HsrDebugFinalOutcome,
    outputRaw?: unknown,
    error?: string | null
  ): void => {
    if (!draft || draft.finalized) return;
    draft.finalized = true;
    const t = draft.trace;
    t.durationMs = Math.max(0, intrinsics.DateNow() - draft.startTime);
    t.finalOutcome = outcome;
    t.error = error || null;
    if (outputRaw !== undefined) t.finalOutputPreview = preview(outputRaw);
    t.traceId = nextTraceId++;
    traces.push(t);
    if (traces.length > MAX_TRACES) {
      traces.shift();
      tracesDropped++;
    }
  };

  return {
    currentEntryId(toolId: number): number | null {
      for (let i = activeFrames.length - 1; i >= 0; i--) {
        if (activeFrames[i].entry.toolId === toolId)
          return activeFrames[i].entry.entryId;
      }
      return null;
    },

    createTraceDraft(
      kind: number,
      event: Record<string, unknown>,
      target: Record<string, unknown>,
      viewId: string,
      viewURL: string,
      toolId: number
    ): TraceDraft {
      const now = intrinsics.DateNow();
      return {
        trace: {
          traceId: 0,
          timestamp: now,
          durationMs: 0,
          event: InterceptKindNames[kind] || 'unknown',
          viewId,
          viewURL,
          invocationId: str(event.invocationId) || null,
          module: str(event.module) ?? null,
          method: str(event.method) ?? null,
          toolId,
          inputPreview: preview(inputPreviewOf(kind, event, target)),
          steps: [],
          finalOutcome: 'original',
          error: null,
        },
        startTime: now,
        pendingStepIndex: -1,
        finalized: false,
      };
    },

    recordPassive(
      kind: number,
      event: Record<string, unknown>,
      target: Record<string, unknown>,
      viewId: string,
      viewURL: string,
      toolId: number
    ): void {
      const draft = this.createTraceDraft(
        kind,
        event,
        target,
        viewId,
        viewURL,
        toolId
      );
      finalizeTrace(draft, 'original', passiveOutputOf(kind, event));
    },

    finalizeTrace,
    recordStep,

    recordAsyncWait(
      draft: TraceDraft | null,
      entry: TraceHandlerRef,
      dur: number
    ): void {
      if (!draft) return;
      draft.pendingStepIndex = draft.trace.steps.length;
      recordStep(draft, entry, 'async_wait', dur);
    },

    settlePendingStep(
      draft: TraceDraft | null,
      dur: number,
      ok: boolean,
      invalid: boolean,
      errRaw: unknown,
      evaluated: DecisionResult
    ): void {
      if (!draft) return;
      const step = draft.trace.steps[draft.pendingStepIndex];
      if (!step) return;
      step.durationMs = dur;
      if (!ok || invalid) {
        step.action = !ok ? 'throw' : 'invalid';
        step.error =
          (!ok && str(errRaw)) ||
          (!ok
            ? 'Async interceptor promise rejected'
            : 'Invalid async interceptor decision');
        return;
      }
      const isOutcome = evaluated.type === 'outcome';
      const out = isOutcome ? evaluated.outcome : undefined;
      if (out?.status === DispatchStatus.Failed) {
        step.action = 'invalid';
        step.error = out.message || INVALID_DECISION_ERR;
      } else if (out?.status === DispatchStatus.Mock) {
        step.action = 'mock';
        step.mockPreview = preview(out.payload);
      } else {
        step.action = isOutcome ? 'proceed' : 'next';
        if (evaluated.patch !== undefined)
          step.patchPreview = preview(evaluated.patch);
      }
    },

    recordDecisionStep(
      draft: TraceDraft | null,
      entry: TraceHandlerRef,
      dur: number,
      evaluated: DecisionResult
    ): void {
      if (!draft) return;
      const isOutcome = evaluated.type === 'outcome';
      const out = isOutcome ? evaluated.outcome : undefined;
      if (out?.status === DispatchStatus.Failed) {
        const err = out.message || INVALID_DECISION_ERR;
        recordStep(draft, entry, 'invalid', dur, err);
        return;
      }
      const act: HsrDebugStepAction =
        out?.status === DispatchStatus.Mock
          ? 'mock'
          : isOutcome
          ? 'proceed'
          : 'next';
      const step = recordStep(draft, entry, act, dur)!;
      if (act === 'mock') step.mockPreview = preview(out!.payload);
      else if (evaluated.patch !== undefined)
        step.patchPreview = preview(evaluated.patch);
    },

    finalizeChain(
      draft: TraceDraft | null,
      kind: number,
      event: Record<string, unknown>,
      mergedPatch: Record<string, unknown>,
      decision?: DecisionResult
    ): void {
      if (!draft) return;
      const hasPatch = intrinsics.ObjectKeys(mergedPatch).length > 0;
      const isOutcome = decision?.type === 'outcome';
      const out = isOutcome ? decision.outcome : undefined;
      if (out?.status === DispatchStatus.Failed) {
        const pendingErr =
          draft.pendingStepIndex >= 0
            ? draft.trace.steps[draft.pendingStepIndex]?.error
            : undefined;
        const err = out.message || pendingErr || INVALID_DECISION_ERR;
        finalizeTrace(draft, 'fallback_on_error', undefined, err);
      } else if (out?.status === DispatchStatus.Mock) {
        finalizeTrace(draft, 'mocked', out.payload);
      } else {
        const outcome = hasPatch
          ? 'patched'
          : isOutcome
          ? 'proceeded'
          : 'original';
        const output = hasPatch ? mergedPatch : passiveOutputOf(kind, event);
        finalizeTrace(draft, outcome, output);
      }
    },
    beginScript(payload: Record<string, unknown>): void {
      const rawOp = str(payload.op);
      const op: HsrDebugScriptOp =
        rawOp && scriptOps.has(rawOp)
          ? (rawOp as HsrDebugScriptOp)
          : 'evaluate';
      const source = str(payload.source) ?? '';
      const compact = source.replace(/\s+/g, ' ').trim();
      const ns = payload.namespace === 'agent-lynx' ? 'agent-lynx' : 'default';
      const record: StoredScript = {
        entry: {
          entryId: nextScriptId++,
          op,
          namespace: ns,
          toolId: num(payload.toolId),
          prevToolId: num(payload.prevToolId),
          committed: op === 'evaluate' || op === 'runOnThread',
          status: 'running',
          error: null,
          timestamp: intrinsics.DateNow(),
          durationMs: 0,
          url: str(payload.url) ?? '',
          sourceLength: source.length,
          sourcePreview:
            compact.length <= MAX_SOURCE_PREVIEW
              ? compact
              : compact.slice(0, MAX_SOURCE_PREVIEW) + '...',
        },
        fullSource: source,
      };
      scripts.push(record);
      activeFrames.push(record);
    },

    endScript(payload: Record<string, unknown>): void {
      const toolId = num(payload.toolId);
      let idx = activeFrames.length;
      while (--idx >= 0 && activeFrames[idx].entry.toolId !== toolId) {}
      if (idx < 0) return;
      const [record] = activeFrames.splice(idx, 1);
      const entry = record.entry;
      entry.status = payload.status === 'failed' ? 'failed' : 'ok';
      entry.committed = Boolean(payload.committed);
      entry.error = str(payload.error) || null;
      entry.durationMs = Math.max(0, intrinsics.DateNow() - entry.timestamp);
      while (scripts.length > MAX_SCRIPTS) {
        scripts.shift();
        scriptsDropped++;
      }
    },

    inspect(
      kind: string,
      options: Record<string, unknown>,
      entryIdRaw?: unknown,
      callerToolId?: number
    ): Record<string, unknown> {
      if (kind === 'scriptSource') {
        const entryId = num(entryIdRaw);
        const rec = scripts.find((r) => r.entry.entryId === entryId);
        return rec
          ? {
              found: true,
              entryId,
              op: rec.entry.op,
              namespace: rec.entry.namespace,
              url: rec.entry.url,
              toolId: rec.entry.toolId,
              sourceLength: rec.entry.sourceLength,
              source: rec.fullSource,
            }
          : { found: false, entryId };
      }

      if (kind === 'interceptors') {
        const ns = str(options.namespace);
        const items = deps.getActiveInterceptors(str(options.event), ns);
        return {
          domain: deps.domain,
          activeToolId: deps.getActiveToolId(callerToolId, ns),
          total: items.length,
          items,
        };
      }

      if (kind === 'traces') {
        const viewId = str(options.viewId);
        const invocationId = str(options.invocationId);
        const ev = str(options.event);
        const onlyErrors = options.onlyErrors === true;
        const afterTraceId = nonNegInt(options.afterTraceId);
        const limit = Math.min(
          nonNegInt(options.limit) ?? DEFAULT_TRACE_LIMIT,
          MAX_TRACES
        );
        const matched = traces.filter(
          (t) =>
            (afterTraceId === undefined || t.traceId > afterTraceId) &&
            (viewId === undefined || t.viewId === viewId) &&
            (invocationId === undefined || t.invocationId === invocationId) &&
            (ev === undefined || t.event === ev) &&
            (!onlyErrors ||
              t.finalOutcome === 'fallback_on_error' ||
              t.finalOutcome === 'cancelled' ||
              t.steps.some((s) => s.error !== undefined))
        );
        const items =
          limit === 0
            ? []
            : afterTraceId !== undefined
            ? matched.slice(0, limit)
            : matched.slice(-limit);
        const hasMore =
          afterTraceId !== undefined && matched.length > items.length;
        const latestId = traces.length
          ? traces[traces.length - 1].traceId
          : nextTraceId - 1;
        const oldestId = traces.length ? traces[0].traceId : nextTraceId;
        return {
          domain: deps.domain,
          activeToolId: deps.getActiveToolId(callerToolId),
          tracing: deps.isTracingEnabled(),
          total: traces.length,
          dropped: tracesDropped,
          cursor: hasMore
            ? items.length
              ? items[items.length - 1].traceId
              : afterTraceId!
            : latestId,
          hasMore,
          missed: afterTraceId !== undefined && oldestId > afterTraceId + 1,
          items,
        };
      }

      const ns = str(options.namespace);
      const op = str(options.op);
      const status = str(options.status);
      const limit = Math.min(
        nonNegInt(options.limit) ?? MAX_SCRIPTS,
        MAX_SCRIPTS
      );
      const matched = scripts
        .filter(
          ({ entry: e }) =>
            (op === undefined || e.op === op) &&
            (status === undefined || e.status === status) &&
            (ns === undefined || e.namespace === ns)
        )
        .map(({ entry: e }) => ({ ...e }));
      return {
        domain: deps.domain,
        activeToolId: deps.getActiveToolId(callerToolId, ns),
        total: scripts.length,
        dropped: scriptsDropped,
        items: limit === 0 ? [] : matched.slice(-limit),
      };
    },

    clear(): void {
      scripts.length = 0;
      activeFrames.length = 0;
      traces.length = 0;
      scriptsDropped = 0;
      tracesDropped = 0;
    },
  };
}
