// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import {
  accepts,
  createInterceptorValidator,
  findKind,
  hasRequest,
  supportsNext,
} from './interceptor-rules.js';
import type { Intrinsics } from './intrinsics.js';
import {
  isCanonicalViewId,
  parseJsonString,
  parseSessionId,
} from './lynx-views.js';
import {
  BridgeEvent,
  BridgeOp,
  BridgeQuery,
  DispatchStatus,
  ErrorCode,
  FrameworkMethod,
  InterceptKind,
  InterceptKindNames,
  ToolOp,
} from './protocol.js';
import type {
  BootstrapConfig,
  BootstrapExports,
  DispatchOutcome,
  FrameworkErrorEnvelope,
  HsrFrameworkViewCounts,
  HsrFrameworkViewLifecycleEntry,
  HsrFrameworkViewRecord,
  HsrFrameworkViewSummary,
  HsrNativeBridge,
} from './protocol.js';

// Per-View retained lifecycle cap and recently-destroyed View buffer cap.
const MAX_VIEW_LIFECYCLE = 256;
const MAX_DESTROYED_VIEWS = 1024;

interface HandlerLink {
  next?: FrameworkHandlerEntry;
}

interface FrameworkHandlerEntry extends HandlerLink {
  priority: number;
  observe: boolean;
  id: number;
  toolId: number;
  kind: number;
  active: boolean;
  tokenId: number;
  viewId?: string;
  nodeId?: number;
}

interface TreeRead {
  record: HsrFrameworkViewRecord;
  listeners: Set<FrameworkHandlerEntry>;
  refresh: boolean;
}

interface ToolTimerRecord {
  nativeId: number;
  cancelled: boolean;
}

interface ToolRecord {
  toolId: number;
  staged: boolean;
  alive: boolean;
  handlersByKind: HandlerLink[];
  stagedTasks: (() => void)[];
  timers: Map<number, ToolTimerRecord>;
  watchedViews: Set<string>;
  listeningViews: Set<string>;
  treeReads: Map<string, TreeRead>;
}

interface PendingCallbackState {
  mode: 'callback';
  toolId: number;
  handlerId: number;
  cursor: FrameworkHandlerEntry;
  original?: Record<string, unknown>;
  lastHandlerId: number;
  event: Record<string, unknown>;
  mergedPatch: Record<string, unknown>;
  viewId: string;
  viewUrl: string;
  promiseId: number;
}

interface PendingMockState {
  mode: 'mock';
  toolId: number;
  handlerId: number;
  event: Record<string, unknown>;
  promiseIds: number[];
  remaining: number;
  deliveredIndices: Set<number>;
}

type PendingState = PendingCallbackState | PendingMockState;

interface ToolInvokeReply {
  ok: boolean;
  detached?: boolean;
  threw?: boolean;
  invalid?: boolean;
  message?: string;
  value?: unknown;
}

export function bootstrapFramework(
  bridge: HsrNativeBridge,
  config: BootstrapConfig,
  intrinsics: Intrinsics
): BootstrapExports {
  const validator = createInterceptorValidator(intrinsics);
  const domain = config.domain;
  let active = true;
  let dispatching = false;
  let activeToolId = 0;
  let nextHandlerId = 1;
  let nextAsyncId = 1;
  let nextViewSeq = 1;

  const tools = new intrinsics.Map<number, ToolRecord>();
  const unarmed = new intrinsics.Map<number, PendingState>();
  const armed = new intrinsics.Map<number, PendingState>();
  const activeKinds: boolean[] = [];
  for (let i = 0; i < InterceptKindNames.length; i++) {
    activeKinds.push(false);
  }

  // Persistent process-level state living in the Framework Realm:
  // Unified View ledger (live + bounded recently-destroyed ring buffer).
  const liveViews = new intrinsics.Map<string, HsrFrameworkViewRecord>();
  const destroyedViews: HsrFrameworkViewRecord[] = [];
  const destroyedById = new intrinsics.Map<string, HsrFrameworkViewRecord>();

  const errReply = (
    code: string,
    message: string,
    typeError = false
  ): FrameworkErrorEnvelope => ({
    __hsrErr: { code, message, typeError },
  });

  const queryViewUrl = (viewId: string): string =>
    parseJsonString(bridge.query(BridgeQuery.ViewUrl, { viewId }), intrinsics);

  const queryViewSessionId = (viewId: string): number | null =>
    parseSessionId(
      bridge.query(BridgeQuery.ViewDebugRouterSessionId, { viewId }),
      intrinsics
    );

  const queryLiveIds = (): string[] => {
    const raw = bridge.query(BridgeQuery.RuntimeViews);
    if (!intrinsics.ArrayIsArray(raw)) return [];
    const out: string[] = [];
    for (let i = 0; i < raw.length; i++) {
      out.push(intrinsics.String(raw[i]));
    }
    return out;
  };

  const ensureLiveView = (
    viewId: string,
    refreshSession = false
  ): HsrFrameworkViewRecord => {
    let rec = liveViews.get(viewId);
    if (!rec) {
      const sid = refreshSession ? queryViewSessionId(viewId) : null;
      const available =
        !refreshSession ||
        sid !== null ||
        Boolean(bridge.query(BridgeQuery.ViewAvailable, { viewId }));
      rec = {
        viewId,
        available,
        url: queryViewUrl(viewId),
        debugRouterSessionId: sid,
        seq: nextViewSeq++,
        createdAt: intrinsics.DateNow(),
        destroyedAt: null,
        lifecycleCount: 0,
        lifecycle: [],
        lastError: null,
      };
      liveViews.set(viewId, rec);
      return rec;
    }
    const url = queryViewUrl(viewId);
    if (url) rec.url = url;
    if (refreshSession) {
      const sid = queryViewSessionId(viewId);
      if (sid !== null) {
        rec.debugRouterSessionId = sid;
        rec.available = true;
      } else if (bridge.query(BridgeQuery.ViewAvailable, { viewId })) {
        rec.debugRouterSessionId = null;
        rec.available = true;
      } else {
        rec.available = false;
      }
    } else {
      rec.available = true;
    }
    return rec;
  };

  const refreshLiveViewsFromRegistry = (refreshSession = true): void => {
    if (!config.enableViews) return;
    const ids = queryLiveIds();
    const seen = new intrinsics.Set<string>();
    for (let i = 0; i < ids.length; i++) {
      const id = ids[i];
      seen.add(id);
      ensureLiveView(id, refreshSession);
    }
    liveViews.forEach((rec, id) => {
      if (!seen.has(id)) {
        rec.available = false;
      }
    });
  };

  if (config.enableViews) {
    refreshLiveViewsFromRegistry(false);
  }

  const projectView = (
    rec: HsrFrameworkViewRecord,
    includeLifecycle: boolean,
    lifecycleLimit?: number
  ): HsrFrameworkViewSummary | HsrFrameworkViewRecord => {
    const lifecycleCount = rec.lifecycle.length;
    if (!includeLifecycle) {
      return {
        viewId: rec.viewId,
        available: rec.available,
        url: rec.url,
        debugRouterSessionId: rec.debugRouterSessionId,
        seq: rec.seq,
        createdAt: rec.createdAt,
        destroyedAt: rec.destroyedAt,
        lifecycleCount,
        lastError: rec.lastError,
      };
    }
    let lifecycle = rec.lifecycle;
    if (lifecycleLimit !== undefined) {
      if (lifecycleLimit === 0) {
        lifecycle = [];
      } else if (lifecycle.length > lifecycleLimit) {
        const sliced: HsrFrameworkViewLifecycleEntry[] = [];
        for (
          let i = lifecycle.length - lifecycleLimit;
          i < lifecycle.length;
          i++
        ) {
          sliced.push(lifecycle[i]);
        }
        lifecycle = sliced;
      }
    }
    return {
      viewId: rec.viewId,
      available: rec.available,
      url: rec.url,
      debugRouterSessionId: rec.debugRouterSessionId,
      seq: rec.seq,
      createdAt: rec.createdAt,
      destroyedAt: rec.destroyedAt,
      lifecycleCount,
      lastError: rec.lastError,
      lifecycle,
    };
  };

  const parseNonNegativeInt = (val: unknown): number | null => {
    if (
      typeof val !== 'number' ||
      !intrinsics.NumberIsFinite(val) ||
      intrinsics.MathFloor(val) !== val ||
      val < 0
    ) {
      return null;
    }
    return val;
  };

  const parseViewGetOptions = (
    options: unknown,
    methodName: string
  ):
    | { ok: true; includeLifecycle: boolean; lifecycleLimit?: number }
    | { ok: false; err: FrameworkErrorEnvelope } => {
    let includeLifecycle = true;
    let lifecycleLimit: number | undefined;
    if (options !== undefined) {
      if (!intrinsics.isPlainObject(options)) {
        return {
          ok: false,
          err: errReply(
            ErrorCode.InvalidArgument,
            methodName + ' options must be a plain object',
            true
          ),
        };
      }
      if (options.includeLifecycle !== undefined) {
        if (typeof options.includeLifecycle !== 'boolean') {
          return {
            ok: false,
            err: errReply(
              ErrorCode.InvalidArgument,
              'includeLifecycle must be a boolean',
              true
            ),
          };
        }
        includeLifecycle = options.includeLifecycle;
      }
      if (options.lifecycleLimit !== undefined) {
        const parsed = parseNonNegativeInt(options.lifecycleLimit);
        if (parsed === null) {
          return {
            ok: false,
            err: errReply(
              ErrorCode.InvalidArgument,
              'lifecycleLimit must be a non-negative integer',
              true
            ),
          };
        }
        lifecycleLimit = parsed;
      }
    }
    return { ok: true, includeLifecycle, lifecycleLimit };
  };

  const pushLifecycle = (
    rec: HsrFrameworkViewRecord,
    entry: HsrFrameworkViewLifecycleEntry
  ): void => {
    rec.lifecycle.push(entry);
    if (rec.lifecycle.length > MAX_VIEW_LIFECYCLE) {
      rec.lifecycle.shift();
    }
    rec.lifecycleCount = rec.lifecycle.length;
    if (entry.name === 'error') {
      rec.lastError = {
        code: entry.code,
        message: entry.message,
        timestamp: entry.timestamp,
      };
    }
  };

  const recordDestroyedView = (viewId: string): void => {
    const now = intrinsics.DateNow();
    let rec = liveViews.get(viewId);
    if (rec) {
      liveViews.delete(viewId);
    } else {
      rec = {
        viewId,
        available: false,
        url: '',
        debugRouterSessionId: null,
        seq: nextViewSeq++,
        createdAt: now,
        destroyedAt: now,
        lifecycleCount: 0,
        lifecycle: [],
        lastError: null,
      };
    }
    rec.available = false;
    rec.destroyedAt = now;
    pushLifecycle(rec, {
      name: 'destroyed',
      code: 0,
      message: '',
      timestamp: now,
    });
    destroyedViews.push(rec);
    destroyedById.set(rec.viewId, rec);
    if (destroyedViews.length > MAX_DESTROYED_VIEWS) {
      const evicted = destroyedViews.shift();
      if (evicted && destroyedById.get(evicted.viewId) === evicted) {
        destroyedById.delete(evicted.viewId);
      }
    }
  };

  const invokeTool = (
    toolId: number,
    op: string,
    payload: Record<string, unknown>
  ): ToolInvokeReply => {
    const raw = bridge.dispatch(BridgeOp.ToolInvoke, {
      toolId,
      op,
      payload,
    }) as ToolInvokeReply | undefined;
    return raw ?? { ok: false, detached: true };
  };

  const syncKindActive = (kind: number): void => {
    if (!config.enableInterceptor || kind === InterceptKind.UITree) return;
    const activeTool = tools.get(activeToolId);
    const desired = Boolean(
      activeTool &&
        activeTool.alive &&
        !activeTool.staged &&
        activeTool.handlersByKind[kind].next
    );
    if (activeKinds[kind] !== desired) {
      activeKinds[kind] = desired;
      bridge.dispatch(BridgeOp.InterceptorSetActive, { kind, active: desired });
    }
  };

  const syncAllKinds = (): void => {
    for (let k = 0; k < InterceptKindNames.length; k++) {
      syncKindActive(k);
    }
  };

  const dropToolPromises = (toolId: number, promiseIds: number[]): void => {
    if (promiseIds.length === 0) return;
    invokeTool(toolId, ToolOp.InterceptorDropPromises, { promiseIds });
  };

  const extractPromiseId = (item: unknown): number | null => {
    if (
      intrinsics.isPlainObject(item) &&
      intrinsics.ObjectKeys(item).length === 1 &&
      typeof item.__hsrPromiseId === 'number' &&
      item.__hsrPromiseId > 0
    ) {
      return item.__hsrPromiseId;
    }
    return null;
  };

  const collectEmbeddedPromiseIds = (val: unknown): number[] => {
    const ids: number[] = [];
    if (!intrinsics.isPlainObject(val)) return ids;
    const payload = val.payload;
    if (!intrinsics.isPlainObject(payload)) return ids;
    const cbs = payload.callbacks;
    if (!intrinsics.ArrayIsArray(cbs)) return ids;
    for (let i = 0; i < cbs.length; i++) {
      const pid = extractPromiseId(cbs[i]);
      if (pid !== null) ids.push(pid);
    }
    return ids;
  };

  const findHandlerLink = (
    tool: ToolRecord,
    id: number
  ): HandlerLink | undefined => {
    for (const head of tool.handlersByKind) {
      let link = head;
      while (link.next) {
        if (link.next.id === id) return link;
        link = link.next;
      }
    }
    return undefined;
  };

  const isHandlerRegistered = (toolId: number, handlerId: number): boolean => {
    const tool = tools.get(toolId);
    return !!(
      tool?.alive &&
      !tool.staged &&
      toolId === activeToolId &&
      findHandlerLink(tool, handlerId)
    );
  };

  const toProceed = (
    patch: Record<string, unknown>
  ): DispatchOutcome | undefined =>
    intrinsics.ObjectKeys(patch).length
      ? { status: DispatchStatus.Proceed, payload: patch }
      : undefined;

  const evaluateDecision = (
    returned: unknown,
    kind: number,
    target: Record<string, unknown>,
    mergedPatch: Record<string, unknown>,
    entry: FrameworkHandlerEntry,
    fullEvent: Record<string, unknown>,
    origSource?: unknown
  ):
    | { type: 'next' }
    | { type: 'outcome'; outcome: DispatchOutcome | undefined } => {
    if (!intrinsics.isPlainObject(returned) || returned.__hsrInvalid === true) {
      return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
    }
    const action = returned.action;
    if (typeof action !== 'string') {
      return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
    }
    const payload = returned.payload;
    if (action === 'proceed' || (action === 'next' && supportsNext(kind))) {
      if (!validator.applyPatch(kind, payload, target, mergedPatch, origSource))
        return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
      return action === 'next'
        ? { type: 'next' }
        : { type: 'outcome', outcome: toProceed(mergedPatch) };
    }
    if (action === 'mock') {
      if (kind === InterceptKind.JsbCall) {
        const parsed = validator.validCallMock<number>(
          payload,
          target,
          extractPromiseId
        );
        if (!parsed) {
          dropToolPromises(entry.toolId, collectEmbeddedPromiseIds(returned));
          return {
            type: 'outcome',
            outcome: { status: DispatchStatus.Failed },
          };
        }
        let asyncId = 0;
        if (parsed.asyncItems.length > 0) {
          asyncId = nextAsyncId++;
          unarmed.set(asyncId, {
            mode: 'mock',
            toolId: entry.toolId,
            handlerId: entry.id,
            event: fullEvent,
            promiseIds: parsed.asyncItems,
            remaining: parsed.asyncItems.length,
            deliveredIndices: parsed.seen,
          });
        }
        const outcome: DispatchOutcome = {
          status: DispatchStatus.Mock,
          payload: parsed.cleaned,
          asyncId,
          handlerId: entry.id,
        };
        // Keep invocation context from earlier chain.next({ context }) while
        // discarding method/args request changes.
        if (intrinsics.HasOwn(mergedPatch, 'context')) {
          outcome.patch = { context: mergedPatch.context };
        }
        return { type: 'outcome', outcome };
      }
      if (kind === InterceptKind.ResourceFetch) {
        if (!validator.validResourceMock(payload)) {
          return {
            type: 'outcome',
            outcome: { status: DispatchStatus.Failed },
          };
        }
        return {
          type: 'outcome',
          outcome: { status: DispatchStatus.Mock, payload },
        };
      }
      if (kind === InterceptKind.JsbResolveModule) {
        if (!validator.validModuleMock(payload)) {
          return {
            type: 'outcome',
            outcome: { status: DispatchStatus.Failed },
          };
        }
        if (!active || !entry.active) {
          return { type: 'outcome', outcome: undefined };
        }
        if (entry.tokenId === 0) {
          entry.tokenId = bridge.dispatch(
            BridgeOp.InterceptorCreateToken
          ) as number;
        }
        return {
          type: 'outcome',
          outcome: {
            status: DispatchStatus.Mock,
            payload,
            tokenId: entry.tokenId,
          },
        };
      }
      return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
    }
    return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
  };

  const hasPendingObserver = (state: PendingCallbackState): boolean => {
    for (let entry = state.cursor.next; entry; entry = entry.next) {
      if (entry.active && entry.id <= state.lastHandlerId && entry.observe)
        return true;
    }
    return false;
  };

  const dispatchChain = (
    kind: number,
    event: Record<string, unknown>,
    mergedPatch: Record<string, unknown>,
    viewId: string,
    viewUrl: string,
    resume?: PendingCallbackState,
    decision?: ReturnType<typeof evaluateDecision>
  ): DispatchOutcome | undefined => {
    if (!active) return undefined;
    const tool = tools.get(activeToolId);
    if (!tool || !tool.alive || tool.staged) return undefined;
    const start = resume?.cursor ?? tool.handlersByKind[kind];
    if (!start) return toProceed(mergedPatch);
    // A higher registration ID can precede an older node. Ignore new entries
    // without stopping the walk, including when resuming after a Promise.
    const windowEnd = resume?.lastHandlerId ?? nextHandlerId - 1;
    const splitRequest = hasRequest(kind);
    const target = (splitRequest ? event.request : event) as Record<
      string,
      unknown
    >;
    const origSource =
      kind === InterceptKind.ViewLoadTemplate ? target.source : undefined;

    let original = resume?.original;
    for (let entry = start.next; entry; entry = entry.next) {
      if (!active || !tool.alive || tool.toolId !== activeToolId) {
        return undefined;
      }
      if (!entry.active || entry.id > windowEnd) continue;

      if (decision?.type === 'outcome' && !entry.observe) continue;
      const discarded =
        decision?.type === 'outcome' &&
        decision.outcome?.status !== DispatchStatus.Proceed;
      const current = discarded && original ? original : event;
      // Keep request fields at the same snapshot depth as decision payload
      // fields. The tool restores event.request after crossing the bridge.
      const reply = invokeTool(tool.toolId, ToolOp.InterceptorCall, {
        handlerId: entry.id,
        kind,
        event: splitRequest ? { ...current, request: undefined } : current,
        request: splitRequest ? current.request : undefined,
        viewId,
        viewUrl:
          !discarded &&
          kind === InterceptKind.ViewLoadTemplate &&
          typeof target.url === 'string'
            ? target.url
            : viewUrl,
        observe: entry.observe,
      });
      if (reply.detached) return undefined;
      if (entry.observe) {
        if (!reply.ok) {
          bridge.dispatch(BridgeOp.InterceptorReportError, {
            kind,
            message:
              reply.message ||
              (reply.invalid
                ? 'Failed to copy interceptor observer event'
                : 'Interceptor observer failed'),
          });
        }
        continue;
      }
      if (!reply.ok) {
        decision = {
          type: 'outcome',
          outcome: {
            status: DispatchStatus.Failed,
            message:
              reply.message || 'Invalid synchronous interceptor decision',
          },
        };
        continue;
      }
      const returned = reply.value;
      // applyPatch changes the working event in place. Keep the original
      // for observers after a mock or failure, including after a Promise.
      if (!original && entry.next) {
        original = splitRequest
          ? { ...event, request: { ...target } }
          : { ...event };
      }
      if (
        intrinsics.isPlainObject(returned) &&
        typeof returned.__hsrAsyncCallback === 'number'
      ) {
        if (kind !== InterceptKind.JsbCallback) {
          dropToolPromises(tool.toolId, [returned.__hsrAsyncCallback]);
          decision = {
            type: 'outcome',
            outcome: { status: DispatchStatus.Failed },
          };
          continue;
        }
        const asyncId = nextAsyncId++;
        unarmed.set(asyncId, {
          mode: 'callback',
          toolId: tool.toolId,
          handlerId: entry.id,
          cursor: entry,
          original,
          lastHandlerId: windowEnd,
          event,
          mergedPatch,
          viewId,
          viewUrl,
          promiseId: returned.__hsrAsyncCallback,
        });
        return {
          status: DispatchStatus.Pending,
          asyncId,
          handlerId: entry.id,
        };
      }
      decision = evaluateDecision(
        returned,
        kind,
        target,
        mergedPatch,
        entry,
        event,
        origSource
      );
    }
    return decision?.type === 'outcome'
      ? decision.outcome
      : toProceed(mergedPatch);
  };

  const notifyToolCreated = (tool: ToolRecord, viewId: string): void => {
    if (!active || !tool.alive || tool.staged || tool.toolId !== activeToolId) {
      return;
    }
    const head = tool.handlersByKind[InterceptKind.ViewCreated];
    const windowEnd = nextHandlerId - 1;
    for (let entry = head.next; entry; entry = entry.next) {
      if (!active || !tool.alive || tool.toolId !== activeToolId) return;
      if (!entry.active || entry.id > windowEnd) continue;
      if (!bridge.query(BridgeQuery.ViewAvailable, { viewId })) return;
      const reply = invokeTool(tool.toolId, ToolOp.InterceptorViewCreated, {
        handlerId: entry.id,
        viewId,
      });
      if (!reply.ok && reply.threw) {
        bridge.dispatch(BridgeOp.InterceptorReportError, {
          kind: InterceptKind.ViewCreated,
          message: reply.message || 'view.created handler failed',
        });
      }
    }
  };

  // Share a UI read for the same Tool, View and node. Decode the result
  // separately for each observer, outside the cross-Realm object copier.
  const readTree = (
    tool: ToolRecord,
    viewId: string,
    nodeId?: number,
    initial?: FrameworkHandlerEntry
  ): void => {
    const head = tool.handlersByKind[InterceptKind.UITree];
    const listeners = new intrinsics.Set<FrameworkHandlerEntry>();
    for (let entry = head.next; entry; entry = entry.next) {
      if (initial && entry !== initial) continue;
      if (entry.viewId !== undefined && entry.viewId !== viewId) continue;
      if (entry.nodeId === nodeId) listeners.add(entry);
    }
    if (!listeners.size) return;
    const key = viewId + ':' + nodeId;
    const record = liveViews.get(viewId) ?? ensureLiveView(viewId);
    const pending = tool.treeReads.get(key);
    if (pending && pending.record === record) {
      if (initial) pending.listeners.add(initial);
      else pending.refresh = true;
      return;
    }
    const read = { record, listeners, refresh: false };
    tool.treeReads.set(key, read);
    const finish = (error: string | null, result?: unknown) => {
      if (!active || !tool.alive || tool.treeReads.get(key) !== read) return;
      tool.treeReads.delete(key);
      if (liveViews.get(viewId) !== record || error === ErrorCode.InvalidState)
        return;
      // Honor priority, disposal and the original registration window.
      for (let entry = head.next; entry; entry = entry.next) {
        if (!tool.alive) return;
        if (!entry.active || !listeners.has(entry)) continue;
        const reply = invokeTool(tool.toolId, ToolOp.InterceptorCall, {
          handlerId: entry.id,
          kind: entry.kind,
          observe: true,
          viewId,
          viewUrl: record.url,
          event: result,
          error,
        });
        if (!reply.ok && !reply.detached) {
          bridge.dispatch(BridgeOp.ViewsReportError, {
            message: reply.message || 'UI tree observer failed',
          });
        }
      }
      if (tool.alive && read.refresh) readTree(tool, viewId, nodeId);
    };
    if (
      !bridge.dispatch(
        BridgeOp.ViewPrefix + 'capture',
        { viewId, kind: 'uitree', nodeId, toolId: tool.toolId },
        finish
      )
    ) {
      tool.treeReads.delete(key);
    }
  };

  const removeHandlerEntry = (tool: ToolRecord, link: HandlerLink): void => {
    const entry = link.next;
    if (!entry) return;
    // An in-flight dispatch can still be positioned on the removed entry.
    link.next = entry.next;
    entry.active = false;
    if (entry.kind === InterceptKind.UITree) return;
    if (entry.tokenId !== 0) {
      bridge.dispatch(BridgeOp.InterceptorRevokeToken, {
        tokenId: entry.tokenId,
      });
      entry.tokenId = 0;
    }
    bridge.dispatch(BridgeOp.InterceptorCancelHandlerPending, {
      handlerId: entry.id,
    });
    if (!tool.staged && tool.toolId === activeToolId) {
      syncKindActive(entry.kind);
    }
  };

  const deactivateTool = (toolId: number): void => {
    const tool = tools.get(toolId);
    if (!tool) return;
    tool.alive = false;
    tool.stagedTasks.length = 0;
    tool.watchedViews.clear();
    tool.listeningViews.clear();
    tool.treeReads.clear();

    // Cancel all native timers owned by this Tool.
    tool.timers.forEach((t) => {
      t.cancelled = true;
      if (t.nativeId !== 0) {
        bridge.dispatch(BridgeOp.TimerClear, { id: t.nativeId });
        t.nativeId = 0;
      }
    });
    tool.timers.clear();

    // Remove all handlers, revoke tokens, and cancel pending interceptors.
    for (const head of tool.handlersByKind) {
      while (head.next) removeHandlerEntry(tool, head);
    }

    // Drop any pending records belonging to this Tool.
    const dropPendingIds: number[] = [];
    armed.forEach((state, pid) => {
      if (state.toolId === toolId) dropPendingIds.push(pid);
    });
    for (let i = 0; i < dropPendingIds.length; i++) {
      armed.delete(dropPendingIds[i]);
      bridge.dispatch(BridgeOp.InterceptorCancelPending, {
        pendingId: dropPendingIds[i],
      });
    }
    const dropUnarmedIds: number[] = [];
    unarmed.forEach((state, aid) => {
      if (state.toolId === toolId) dropUnarmedIds.push(aid);
    });
    for (let i = 0; i < dropUnarmedIds.length; i++) {
      unarmed.delete(dropUnarmedIds[i]);
    }
    if (activeToolId === toolId) {
      activeToolId = 0;
    }
    syncAllKinds();
  };

  const makeToolRecord = (toolId: number): ToolRecord => {
    const handlersByKind: HandlerLink[] = [];
    for (let i = 0; i < InterceptKindNames.length; i++) {
      handlersByKind.push({});
    }
    return {
      toolId,
      staged: true,
      alive: true,
      handlersByKind,
      stagedTasks: [],
      timers: new intrinsics.Map(),
      watchedViews: new intrinsics.Set(),
      listeningViews: new intrinsics.Set(),
      treeReads: new intrinsics.Map(),
    };
  };

  const runOrStage = (tool: ToolRecord, fn: () => void): void => {
    if (tool.staged) {
      tool.stagedTasks.push(fn);
    } else {
      fn();
    }
  };

  const onIntercept = (
    kind: number,
    event: Record<string, unknown>,
    viewId: string,
    viewUrl: string
  ): DispatchOutcome | undefined => {
    if (!active) return undefined;
    if (viewId && viewUrl) {
      const rec = liveViews.get(viewId);
      if (rec) rec.url = viewUrl;
    }
    dispatching = true;
    try {
      return dispatchChain(kind, event, {}, viewId, viewUrl);
    } finally {
      dispatching = false;
    }
  };

  const onEvent = (type: string, payload: Record<string, unknown>): void => {
    if (!active) return;
    if (type === BridgeEvent.ToolAttach) {
      const toolId = typeof payload.toolId === 'number' ? payload.toolId : 0;
      if (toolId > 0) {
        tools.set(toolId, makeToolRecord(toolId));
      }
      return;
    }
    if (type === BridgeEvent.ToolCommit) {
      const toolId = typeof payload.toolId === 'number' ? payload.toolId : 0;
      const tool = tools.get(toolId);
      if (!tool || !tool.alive) return;
      if (activeToolId !== 0 && activeToolId !== toolId) {
        deactivateTool(activeToolId);
      }
      activeToolId = toolId;
      tool.staged = false;
      syncAllKinds();
      const tasks = intrinsics.ArraySlice(tool.stagedTasks);
      tool.stagedTasks.length = 0;
      for (let i = 0; i < tasks.length; i++) {
        if (!active || !tool.alive) break;
        tasks[i]();
      }
      return;
    }
    if (type === BridgeEvent.ToolDetach) {
      const toolId = typeof payload.toolId === 'number' ? payload.toolId : 0;
      deactivateTool(toolId);
      tools.delete(toolId);
      return;
    }
    if (type === BridgeEvent.ViewCreated) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      if (!viewId) return;
      ensureLiveView(viewId);
      const activeTool = tools.get(activeToolId);
      if (activeTool) {
        notifyToolCreated(activeTool, viewId);
      }
      return;
    }
    if (type === BridgeEvent.ViewLifecycle) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      if (!viewId) return;
      const name = typeof payload.name === 'string' ? payload.name : '';
      const code = typeof payload.code === 'number' ? payload.code : 0;
      const message =
        typeof payload.message === 'string' ? payload.message : '';
      const rec = ensureLiveView(viewId);
      pushLifecycle(rec, {
        name,
        code,
        message,
        timestamp: intrinsics.DateNow(),
      });
      const activeTool = tools.get(activeToolId);
      if (!activeTool || !activeTool.alive || activeTool.staged) return;
      const tree = activeTool.handlersByKind[InterceptKind.UITree];
      if ((name === 'firstScreen' || name === 'pageUpdate') && tree.next) {
        const nodes = new intrinsics.Set<number | undefined>();
        for (
          let entry: FrameworkHandlerEntry | undefined = tree.next;
          entry;
          entry = entry.next
        ) {
          if (entry.viewId === undefined || entry.viewId === viewId)
            nodes.add(entry.nodeId);
        }
        nodes.forEach((nodeId) => readTree(activeTool, viewId, nodeId));
      }
      if (activeTool.listeningViews.has(viewId)) {
        invokeTool(activeTool.toolId, ToolOp.ViewLifecycle, {
          viewId,
          name,
          code,
          message,
        });
      }
      return;
    }
    if (type === BridgeEvent.ViewDestroyed) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      if (!viewId) return;
      recordDestroyedView(viewId);
      const activeTool = tools.get(activeToolId);
      if (activeTool && activeTool.alive && !activeTool.staged) {
        if (activeTool.watchedViews.has(viewId)) {
          activeTool.watchedViews.delete(viewId);
          activeTool.listeningViews.delete(viewId);
          invokeTool(activeTool.toolId, ToolOp.ViewDestroyed, { viewId });
        }
      }
      return;
    }
    if (type === BridgeEvent.InterceptorArmPending) {
      const asyncId = typeof payload.asyncId === 'number' ? payload.asyncId : 0;
      const pendingId =
        typeof payload.pendingId === 'number' ? payload.pendingId : 0;
      const state = unarmed.get(asyncId);
      unarmed.delete(asyncId);
      if (!state || !pendingId) {
        if (pendingId) {
          bridge.dispatch(BridgeOp.InterceptorCancelPending, { pendingId });
        }
        return;
      }
      if (!isHandlerRegistered(state.toolId, state.handlerId)) {
        dropToolPromises(
          state.toolId,
          state.mode === 'callback' ? [state.promiseId] : state.promiseIds
        );
        bridge.dispatch(BridgeOp.InterceptorCancelPending, { pendingId });
        return;
      }
      armed.set(pendingId, state);
      const promiseIds =
        state.mode === 'callback' ? [state.promiseId] : state.promiseIds;
      const reply = invokeTool(state.toolId, ToolOp.InterceptorArmPromise, {
        pendingId,
        promiseIds,
      });
      if (!reply.ok) {
        armed.delete(pendingId);
        bridge.dispatch(BridgeOp.InterceptorCancelPending, { pendingId });
      }
      return;
    }
    if (type === BridgeEvent.InterceptorDropPending) {
      const pendingId =
        typeof payload.pendingId === 'number' ? payload.pendingId : 0;
      const state = armed.get(pendingId);
      if (state) {
        armed.delete(pendingId);
        dropToolPromises(
          state.toolId,
          state.mode === 'callback' ? [state.promiseId] : state.promiseIds
        );
      }
      return;
    }
    if (type === BridgeEvent.InterceptorDropUnarmed) {
      const asyncId = typeof payload.asyncId === 'number' ? payload.asyncId : 0;
      const state = unarmed.get(asyncId);
      if (state) {
        unarmed.delete(asyncId);
        dropToolPromises(
          state.toolId,
          state.mode === 'callback' ? [state.promiseId] : state.promiseIds
        );
      }
    }
  };

  const onToolCall = (
    toolId: number,
    method: string,
    rawPayload: unknown
  ): unknown => {
    const tool = tools.get(toolId);
    if (!active || !tool || !tool.alive) {
      return errReply(
        ErrorCode.InvalidState,
        'Host Script runtime is no longer active'
      );
    }
    const payload = intrinsics.isPlainObject(rawPayload) ? rawPayload : {};

    // --- Runtime & Threading ---
    if (method === FrameworkMethod.RuntimeEnabled) {
      return Boolean(bridge.query(BridgeQuery.RuntimeEnabled));
    }
    if (method === FrameworkMethod.ThreadEval) {
      const targetDomain =
        typeof payload.domain === 'string' ? payload.domain : '';
      const source = typeof payload.source === 'string' ? payload.source : '';
      const url = typeof payload.url === 'string' ? payload.url : '';
      const cbId = typeof payload.cbId === 'number' ? payload.cbId : 0;
      runOrStage(tool, () => {
        bridge.dispatch(
          BridgeOp.ThreadEval,
          { domain: targetDomain, source, url, toolId },
          (error, result) => {
            if (!active || !tool.alive) return;
            invokeTool(toolId, ToolOp.AsyncResolve, { cbId, error, result });
          }
        );
      });
      return undefined;
    }
    if (method === FrameworkMethod.TimerSet) {
      const delayMs = typeof payload.delayMs === 'number' ? payload.delayMs : 0;
      const localId = typeof payload.timerId === 'number' ? payload.timerId : 0;
      if (localId <= 0) return 0;
      const rec: ToolTimerRecord = { nativeId: 0, cancelled: false };
      tool.timers.set(localId, rec);
      const start = (): number => {
        if (!active || !tool.alive || rec.cancelled) {
          tool.timers.delete(localId);
          return 0;
        }
        const nativeId = bridge.dispatch(BridgeOp.TimerSet, { delayMs }, () => {
          tool.timers.delete(localId);
          if (!active || !tool.alive || rec.cancelled) return;
          invokeTool(toolId, ToolOp.TimerFire, { timerId: localId });
        });
        rec.nativeId = typeof nativeId === 'number' ? nativeId : 0;
        if (rec.nativeId === 0) {
          tool.timers.delete(localId);
          return 0;
        }
        return localId;
      };
      if (tool.staged) {
        tool.stagedTasks.push(() => {
          start();
        });
        return localId;
      }
      return start();
    }
    if (method === FrameworkMethod.TimerClear) {
      const localId = typeof payload.timerId === 'number' ? payload.timerId : 0;
      const rec = tool.timers.get(localId);
      if (rec) {
        rec.cancelled = true;
        if (rec.nativeId !== 0) {
          bridge.dispatch(BridgeOp.TimerClear, { id: rec.nativeId });
          rec.nativeId = 0;
        }
        tool.timers.delete(localId);
      }
      return undefined;
    }

    // --- Resources ---
    if (method === FrameworkMethod.ResourcesRead) {
      const path = typeof payload.path === 'string' ? payload.path : '';
      const asText = Boolean(payload.asText);
      const cbId = typeof payload.cbId === 'number' ? payload.cbId : 0;
      runOrStage(tool, () => {
        bridge.dispatch(
          BridgeOp.ResourcesRead,
          { path, asText, toolId },
          (error, result) => {
            if (!active || !tool.alive) return;
            invokeTool(toolId, ToolOp.AsyncResolve, { cbId, error, result });
          }
        );
      });
      return undefined;
    }

    // --- LynxViews backend ---
    if (method === FrameworkMethod.ViewsListIds) {
      return queryLiveIds();
    }
    if (method === FrameworkMethod.ViewsAvailable) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      return Boolean(bridge.query(BridgeQuery.ViewAvailable, { viewId }));
    }
    if (method === FrameworkMethod.ViewsUrl) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const url = queryViewUrl(viewId);
      const rec = liveViews.get(viewId);
      if (rec && url) rec.url = url;
      return url;
    }
    if (method === FrameworkMethod.ViewsSessionId) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const sid = queryViewSessionId(viewId);
      const rec = liveViews.get(viewId);
      if (rec && sid !== null) rec.debugRouterSessionId = sid;
      return sid;
    }
    if (method === FrameworkMethod.ViewsFindBySession) {
      const sessionId =
        typeof payload.sessionId === 'number' ? payload.sessionId : 0;
      if (sessionId <= 0) return null;
      const ids = queryLiveIds();
      for (let i = 0; i < ids.length; i++) {
        const sid = queryViewSessionId(ids[i]);
        const rec = liveViews.get(ids[i]);
        if (rec && sid !== null) rec.debugRouterSessionId = sid;
        if (sid === sessionId) return ids[i];
      }
      return null;
    }
    if (method === FrameworkMethod.ViewsCommand) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const op = typeof payload.op === 'string' ? payload.op : '';
      const paramsJson =
        typeof payload.paramsJson === 'string' ? payload.paramsJson : '{}';
      const binary = payload.binary;
      if (!bridge.query(BridgeQuery.ViewAvailable, { viewId })) return false;
      const send = (): boolean => {
        const cmdPayload: Record<string, unknown> = {
          viewId,
          paramsJson,
          toolId,
        };
        if (binary !== undefined) cmdPayload.binary = binary;
        return Boolean(bridge.dispatch(BridgeOp.ViewPrefix + op, cmdPayload));
      };
      if (tool.staged) {
        tool.stagedTasks.push(() => {
          send();
        });
        return true;
      }
      return send();
    }
    if (method === FrameworkMethod.ViewsWatch) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      if (viewId) tool.watchedViews.add(viewId);
      return undefined;
    }
    if (method === FrameworkMethod.ViewsSetListening) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      if (viewId) {
        if (payload.listening) tool.listeningViews.add(viewId);
        else tool.listeningViews.delete(viewId);
      }
      return undefined;
    }
    if (method === FrameworkMethod.ViewsReportError) {
      const message =
        typeof payload.message === 'string'
          ? payload.message
          : 'LynxView event listener error';
      bridge.dispatch(BridgeOp.ViewsReportError, { message });
      return undefined;
    }

    // --- Interceptor backend ---
    if (method === FrameworkMethod.InterceptorRegister) {
      const name = typeof payload.name === 'string' ? payload.name : '';
      const kind = findKind(name);
      if (kind < 0) {
        return errReply(
          ErrorCode.InvalidArgument,
          'Unknown interceptor event: ' + name,
          true
        );
      }
      const tree = kind === InterceptKind.UITree;
      if (tree && payload.observe !== true) {
        return errReply(
          ErrorCode.InvalidArgument,
          'uitree only supports observe()',
          true
        );
      }
      if (tree ? !config.enableViews : !accepts(domain, kind)) {
        return errReply(
          ErrorCode.InvalidArgument,
          'Interceptor event is not supported on this execution domain: ' +
            name,
          true
        );
      }
      const viewId =
        typeof payload.viewId === 'string' ? payload.viewId : undefined;
      if (
        tree &&
        viewId !== undefined &&
        !bridge.query(BridgeQuery.ViewAvailable, { viewId })
      ) {
        return errReply(ErrorCode.InvalidState, 'View is unavailable');
      }
      const entry: FrameworkHandlerEntry = {
        id: nextHandlerId++,
        viewId,
        nodeId: typeof payload.nodeId === 'number' ? payload.nodeId : undefined,
        observe: payload.observe === true,
        priority: typeof payload.priority === 'number' ? payload.priority : 0,
        toolId,
        kind,
        active: true,
        tokenId: 0,
      };
      // Insert after existing peers so equal priorities keep registration order.
      let link = tool.handlersByKind[kind];
      while (link.next && link.next.priority <= entry.priority)
        link = link.next;
      entry.next = link.next;
      link.next = entry;
      if (tree) {
        runOrStage(tool, () => {
          if (!entry.active) return;
          const ids = viewId === undefined ? queryLiveIds() : [viewId];
          for (const id of ids) readTree(tool, id, entry.nodeId, entry);
        });
      } else if (!tool.staged && toolId === activeToolId) {
        syncKindActive(kind);
      }
      return entry.id;
    }
    if (method === FrameworkMethod.InterceptorDispose) {
      const handlerId =
        typeof payload.handlerId === 'number' ? payload.handlerId : 0;
      const link = findHandlerLink(tool, handlerId);
      if (link) removeHandlerEntry(tool, link);
      return undefined;
    }
    if (method === FrameworkMethod.InterceptorReportError) {
      bridge.dispatch(
        payload.kind === InterceptKind.UITree
          ? BridgeOp.ViewsReportError
          : BridgeOp.InterceptorReportError,
        payload
      );
      return undefined;
    }
    if (method === FrameworkMethod.InterceptorSettlePromise) {
      const pendingId =
        typeof payload.pendingId === 'number' ? payload.pendingId : 0;
      const state = armed.get(pendingId);
      if (!state || state.toolId !== toolId) return undefined;
      const ok = Boolean(payload.ok);
      const invalid = Boolean(payload.invalid);
      const value = payload.value;

      if (state.mode === 'callback') {
        const evaluated = evaluateDecision(
          ok && !invalid ? value : undefined,
          InterceptKind.JsbCallback,
          state.event,
          state.mergedPatch,
          state.cursor,
          state.event
        );
        const notifyObservers =
          evaluated.type === 'outcome' && hasPendingObserver(state);
        if (notifyObservers && dispatching) {
          bridge.dispatch(BridgeOp.InterceptorReportError, {
            kind: InterceptKind.JsbCallback,
            message: 'Skipped observers during reentrant callback settlement',
          });
        }
        if (evaluated.type === 'next' || (notifyObservers && !dispatching)) {
          if (dispatching) {
            armed.delete(pendingId);
            bridge.dispatch(BridgeOp.InterceptorCompletePending, {
              pendingId,
              final: true,
              outcome: {
                status: DispatchStatus.Failed,
                message: 'Reentrant interceptor dispatch is not supported',
              },
            });
            return undefined;
          }
          bridge.dispatch(BridgeOp.InterceptorRebindPending, {
            pendingId,
            handlerId: 0,
          });
          dispatching = true;
          bridge.dispatch(BridgeOp.InterceptorSetDispatching, { active: true });
          let resumed: DispatchOutcome | undefined;
          try {
            resumed = dispatchChain(
              InterceptKind.JsbCallback,
              state.event,
              state.mergedPatch,
              state.viewId,
              state.viewUrl,
              state,
              evaluated
            );
          } finally {
            dispatching = false;
            bridge.dispatch(BridgeOp.InterceptorSetDispatching, {
              active: false,
            });
          }
          if (!armed.has(pendingId)) {
            if (
              resumed &&
              resumed.status === DispatchStatus.Pending &&
              resumed.asyncId
            ) {
              const dropped = unarmed.get(resumed.asyncId);
              unarmed.delete(resumed.asyncId);
              if (dropped) {
                dropToolPromises(
                  dropped.toolId,
                  dropped.mode === 'callback'
                    ? [dropped.promiseId]
                    : dropped.promiseIds
                );
              }
            }
            return undefined;
          }
          if (
            resumed &&
            resumed.status === DispatchStatus.Pending &&
            resumed.asyncId
          ) {
            const nextState = unarmed.get(resumed.asyncId);
            unarmed.delete(resumed.asyncId);
            if (nextState && nextState.mode === 'callback') {
              if (!isHandlerRegistered(nextState.toolId, nextState.handlerId)) {
                dropToolPromises(nextState.toolId, [nextState.promiseId]);
                armed.delete(pendingId);
                bridge.dispatch(BridgeOp.InterceptorCancelPending, {
                  pendingId,
                });
                return undefined;
              }
              armed.set(pendingId, nextState);
              bridge.dispatch(BridgeOp.InterceptorRebindPending, {
                pendingId,
                handlerId: nextState.handlerId,
              });
              const armReply = invokeTool(
                nextState.toolId,
                ToolOp.InterceptorArmPromise,
                {
                  pendingId,
                  promiseIds: [nextState.promiseId],
                }
              );
              if (!armReply.ok) {
                armed.delete(pendingId);
                bridge.dispatch(BridgeOp.InterceptorCancelPending, {
                  pendingId,
                });
              }
              return undefined;
            }
          }
          armed.delete(pendingId);
          bridge.dispatch(BridgeOp.InterceptorCompletePending, {
            pendingId,
            final: true,
            outcome: resumed ?? { status: DispatchStatus.Proceed },
          });
          return undefined;
        }
        armed.delete(pendingId);
        bridge.dispatch(BridgeOp.InterceptorCompletePending, {
          pendingId,
          final: true,
          outcome: evaluated.outcome ?? { status: DispatchStatus.Proceed },
        });
        return undefined;
      }

      // Mock async callback settlement.
      const isFinal = --state.remaining <= 0;
      if (isFinal) armed.delete(pendingId);
      const valid =
        ok &&
        !invalid &&
        validator.validMockCallback(
          value,
          state.event.callbackIndices,
          state.deliveredIndices
        );
      bridge.dispatch(BridgeOp.InterceptorCompletePending, {
        pendingId,
        final: isFinal,
        outcome: valid
          ? { status: DispatchStatus.Mock, payload: { callbacks: [value] } }
          : { status: DispatchStatus.Failed },
      });
      return undefined;
    }

    // --- Public hsrFramework.views ---
    if (method === FrameworkMethod.FrameworkViewsList) {
      const options = payload.options;
      let includeDestroyed = false;
      let includeLifecycle = false;
      let limit: number | undefined;
      if (options !== undefined) {
        if (!intrinsics.isPlainObject(options)) {
          return errReply(
            ErrorCode.InvalidArgument,
            'hsrFramework.views.list options must be a plain object',
            true
          );
        }
        if (
          options.includeDestroyed !== undefined &&
          typeof options.includeDestroyed !== 'boolean'
        ) {
          return errReply(
            ErrorCode.InvalidArgument,
            'includeDestroyed must be a boolean',
            true
          );
        }
        if (
          options.includeLifecycle !== undefined &&
          typeof options.includeLifecycle !== 'boolean'
        ) {
          return errReply(
            ErrorCode.InvalidArgument,
            'includeLifecycle must be a boolean',
            true
          );
        }
        if (options.limit !== undefined) {
          const parsed = parseNonNegativeInt(options.limit);
          if (parsed === null) {
            return errReply(
              ErrorCode.InvalidArgument,
              'limit must be a non-negative integer',
              true
            );
          }
          limit = parsed;
        }
        includeDestroyed = options.includeDestroyed === true;
        includeLifecycle = options.includeLifecycle === true;
      }
      if (limit === 0) return [];
      refreshLiveViewsFromRegistry(true);
      const matched: HsrFrameworkViewRecord[] = [];
      liveViews.forEach((rec) => {
        if (rec.available || includeDestroyed) {
          matched.push(rec);
        }
      });
      if (includeDestroyed) {
        for (let i = 0; i < destroyedViews.length; i++) {
          matched.push(destroyedViews[i]);
        }
      }
      matched.sort((a, b) => a.seq - b.seq);
      const start =
        limit !== undefined && matched.length > limit
          ? matched.length - limit
          : 0;
      const out: (HsrFrameworkViewSummary | HsrFrameworkViewRecord)[] = [];
      for (let i = start; i < matched.length; i++) {
        out.push(projectView(matched[i], includeLifecycle));
      }
      return out;
    }
    if (method === FrameworkMethod.FrameworkViewsGet) {
      const viewId = payload.viewId;
      if (typeof viewId !== 'string') {
        return errReply(
          ErrorCode.InvalidArgument,
          'hsrFramework.views.get expects a viewId string',
          true
        );
      }
      const parsedOptions = parseViewGetOptions(
        payload.options,
        'hsrFramework.views.get'
      );
      if (!parsedOptions.ok) return parsedOptions.err;
      if (!isCanonicalViewId(viewId)) return null;
      if (
        config.enableViews &&
        bridge.query(BridgeQuery.ViewAvailable, { viewId })
      ) {
        const rec = ensureLiveView(viewId, true);
        return projectView(
          rec,
          parsedOptions.includeLifecycle,
          parsedOptions.lifecycleLimit
        );
      }
      const archived = destroyedById.get(viewId);
      if (archived) {
        return projectView(
          archived,
          parsedOptions.includeLifecycle,
          parsedOptions.lifecycleLimit
        );
      }
      const stale = liveViews.get(viewId);
      if (stale) {
        stale.available = false;
        return projectView(
          stale,
          parsedOptions.includeLifecycle,
          parsedOptions.lifecycleLimit
        );
      }
      return null;
    }
    if (method === FrameworkMethod.FrameworkViewsGetBySession) {
      const sessionId = payload.sessionId;
      if (
        typeof sessionId !== 'number' ||
        !intrinsics.NumberIsFinite(sessionId) ||
        intrinsics.MathFloor(sessionId) !== sessionId
      ) {
        return errReply(
          ErrorCode.InvalidArgument,
          'hsrFramework.views.getByDebugRouterSessionId expects an integer session ID',
          true
        );
      }
      const parsedOptions = parseViewGetOptions(
        payload.options,
        'hsrFramework.views.getByDebugRouterSessionId'
      );
      if (!parsedOptions.ok) return parsedOptions.err;
      if (sessionId <= 0) return null;
      refreshLiveViewsFromRegistry(true);
      let found: HsrFrameworkViewRecord | null = null;
      let pendingDestroyed: HsrFrameworkViewRecord | null = null;
      liveViews.forEach((rec) => {
        if (rec.debugRouterSessionId !== sessionId) return;
        if (rec.available && !found) {
          found = rec;
        } else if (!rec.available) {
          pendingDestroyed = rec;
        }
      });
      if (found) {
        return projectView(
          found,
          parsedOptions.includeLifecycle,
          parsedOptions.lifecycleLimit
        );
      }
      if (pendingDestroyed) {
        return projectView(
          pendingDestroyed,
          parsedOptions.includeLifecycle,
          parsedOptions.lifecycleLimit
        );
      }
      for (let i = destroyedViews.length - 1; i >= 0; i--) {
        if (destroyedViews[i].debugRouterSessionId === sessionId) {
          return projectView(
            destroyedViews[i],
            parsedOptions.includeLifecycle,
            parsedOptions.lifecycleLimit
          );
        }
      }
      return null;
    }
    if (method === FrameworkMethod.FrameworkViewsCount) {
      refreshLiveViewsFromRegistry(false);
      let live = 0;
      let pendingDestroyed = 0;
      liveViews.forEach((rec) => {
        if (rec.available) live++;
        else pendingDestroyed++;
      });
      const counts: HsrFrameworkViewCounts = {
        live,
        destroyed: destroyedViews.length + pendingDestroyed,
      };
      return counts;
    }

    return errReply(
      ErrorCode.InvalidArgument,
      'Unknown framework operation ' + method,
      true
    );
  };

  bridge.setCallbacks(onIntercept, onEvent, onToolCall);

  return {
    teardown() {
      if (!active) return;
      active = false;
      const toolIds: number[] = [];
      tools.forEach((_, id) => toolIds.push(id));
      for (let i = 0; i < toolIds.length; i++) {
        deactivateTool(toolIds[i]);
      }
      tools.clear();
      unarmed.clear();
      armed.clear();
      liveViews.clear();
      destroyedViews.length = 0;
      destroyedById.clear();
    },
  };
}
