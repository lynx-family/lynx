// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { createDebugLedger } from './debug-ledger.js';
import type {
  DecisionResult,
  HsrDebugInterceptorEntry,
  TraceDraft,
} from './debug-ledger.js';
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
  RealmEvalMode,
  ToolOp,
} from './protocol.js';
import type {
  BootstrapConfig,
  BootstrapExports,
  ControlRequest,
  ControlResult,
  DispatchOutcome,
  FrameworkErrorEnvelope,
  HsrFrameworkViewCounts,
  HsrFrameworkViewLifecycleEntry,
  HsrFrameworkViewRecord,
  HsrFrameworkViewSummary,
  HsrNativeBridge,
  RealmOpResult,
} from './protocol.js';

// Per-View retained lifecycle cap and recently-destroyed View buffer cap.
const MAX_VIEW_LIFECYCLE = 256;
const MAX_DESTROYED_VIEWS = 1024;
const DEFAULT_NAMESPACE = 'default';
const AGENT_LYNX_NAMESPACE = 'agent-lynx';

const normalizeNamespace = (raw: unknown): string =>
  raw === AGENT_LYNX_NAMESPACE ? AGENT_LYNX_NAMESPACE : DEFAULT_NAMESPACE;

interface HandlerLink {
  next?: FrameworkHandlerEntry;
}

interface FrameworkHandlerEntry extends HandlerLink {
  priority: number;
  observe: boolean;
  id: number;
  toolId: number;
  namespace: string;
  kind: number;
  active: boolean;
  tokenId: number;
  sourceEntryId: number | null;
  name: string;
  registeredAt: number;
}

interface ToolTimerRecord {
  nativeId: number;
  cancelled: boolean;
}

interface StagedHandlerRecord {
  entry: FrameworkHandlerEntry;
  disposed: boolean;
}

interface ToolRecord {
  toolId: number;
  namespace: string;
  commitGen: number;
  staged: boolean;
  alive: boolean;
  stagedHandlers: StagedHandlerRecord[];
  stagedTasks: (() => void)[];
  timers: Map<number, ToolTimerRecord>;
  watchedViews: Set<string>;
  listeningViews: Set<string>;
  listeningHostScriptNativeModules: boolean;
}

interface PendingCallbackState {
  mode: 'callback';
  toolId: number;
  handlerId: number;
  cursor: FrameworkHandlerEntry;
  original?: Record<string, unknown>;
  lastHandlerId: number;
  callGen: number;
  event: Record<string, unknown>;
  mergedPatch: Record<string, unknown>;
  viewId: string;
  viewUrl: string;
  promiseId: number;
  traceDraft: TraceDraft | null;
  stepStartTime: number;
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
  let latestActiveToolId = 0;
  let nextHandlerId = 1;
  let nextAsyncId = 1;
  let nextViewSeq = 1;

  const tools = new intrinsics.Map<number, ToolRecord>();
  const activeToolsByNamespace = new intrinsics.Map<string, number>();
  const domainHandlersByKind: HandlerLink[] = [];
  const unarmed = new intrinsics.Map<number, PendingState>();
  const armed = new intrinsics.Map<number, PendingState>();
  const activeKinds: boolean[] = [];
  for (let i = 0; i < InterceptKindNames.length; i++) {
    domainHandlersByKind.push({});
    activeKinds.push(false);
  }

  const isToolActive = (tool: ToolRecord | undefined): tool is ToolRecord =>
    Boolean(
      tool &&
        tool.alive &&
        !tool.staged &&
        activeToolsByNamespace.get(tool.namespace) === tool.toolId
    );

  const isToolEligible = (tool: ToolRecord | undefined, gen = 0): boolean =>
    isToolActive(tool) && (gen === 0 || tool.commitGen <= gen);

  const forEachActiveTool = (fn: (tool: ToolRecord) => void): void => {
    const ids: number[] = [];
    activeToolsByNamespace.forEach((tid) => ids.push(tid));
    for (let i = 0; i < ids.length; i++) {
      const t = tools.get(ids[i]);
      if (isToolActive(t)) fn(t);
    }
  };

  const hasEligibleTool = (gen = 0): boolean => {
    let ok = false;
    activeToolsByNamespace.forEach((tid) => {
      if (isToolEligible(tools.get(tid), gen)) ok = true;
    });
    return ok;
  };

  const resolveActiveToolId = (
    preferredToolId?: number,
    explicitNamespace?: string,
    gen = 0
  ): number => {
    if (explicitNamespace !== undefined) {
      const tid = activeToolsByNamespace.get(explicitNamespace) ?? 0;
      return isToolEligible(tools.get(tid), gen) ? tid : 0;
    }
    if (preferredToolId !== undefined) {
      const pref = tools.get(preferredToolId);
      if (isToolEligible(pref, gen)) return pref!.toolId;
    }
    for (const tid of [
      latestActiveToolId,
      activeToolsByNamespace.get(DEFAULT_NAMESPACE) ?? 0,
      activeToolsByNamespace.get(AGENT_LYNX_NAMESPACE) ?? 0,
    ]) {
      if (isToolEligible(tools.get(tid), gen)) return tid;
    }
    return 0;
  };

  // Persistent process-level state living in the Framework Realm:
  // Unified View ledger (live + bounded recently-destroyed ring buffer).
  const liveViews = new intrinsics.Map<string, HsrFrameworkViewRecord>();
  const liveViewGenerations = new intrinsics.Map<string, number>();
  const destroyedViews: HsrFrameworkViewRecord[] = [];
  const destroyedById = new intrinsics.Map<string, HsrFrameworkViewRecord>();

  const readGeneration = (val: unknown): number =>
    typeof val === 'number' &&
    intrinsics.NumberIsFinite(val) &&
    intrinsics.MathFloor(val) === val &&
    val > 0
      ? val
      : 0;

  const bindingKey = (viewId: string, generation: number): string =>
    viewId + '#' + generation;

  const queryViewGeneration = (viewId: string): number =>
    readGeneration(bridge.query(BridgeQuery.ViewGeneration, { viewId }));

  const viewQueryParams = (
    viewId: string,
    generation = 0
  ): Record<string, unknown> =>
    generation > 0 ? { viewId, generation } : { viewId };

  const errReply = (
    code: string,
    message: string,
    typeError = false
  ): FrameworkErrorEnvelope => ({
    __hsrErr: { code, message, typeError },
  });

  const queryViewUrl = (viewId: string, generation = 0): string =>
    parseJsonString(
      bridge.query(BridgeQuery.ViewUrl, viewQueryParams(viewId, generation)),
      intrinsics
    );

  const queryViewSessionId = (viewId: string, generation = 0): number | null =>
    parseSessionId(
      bridge.query(
        BridgeQuery.ViewDebugRouterSessionId,
        viewQueryParams(viewId, generation)
      ),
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
    refreshSession = false,
    expectedGeneration = 0
  ): HsrFrameworkViewRecord => {
    let rec = liveViews.get(viewId);
    const generation =
      expectedGeneration > 0 ? expectedGeneration : queryViewGeneration(viewId);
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
      if (generation > 0) {
        liveViewGenerations.set(viewId, generation);
      }
      return rec;
    }
    if (generation > 0) {
      const prev = liveViewGenerations.get(viewId) ?? 0;
      if (generation > prev) {
        liveViewGenerations.set(viewId, generation);
      }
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

  const getActiveInterceptors = (
    eventFilter?: string,
    namespaceFilter?: string
  ): HsrDebugInterceptorEntry[] => {
    const out: HsrDebugInterceptorEntry[] = [];
    for (let k = 0; k < InterceptKindNames.length; k++) {
      const eventName = InterceptKindNames[k];
      if (eventFilter !== undefined && eventName !== eventFilter) continue;
      let orderIndex = 0;
      for (let e = domainHandlersByKind[k].next; e; e = e.next) {
        if (!e.active || !isToolActive(tools.get(e.toolId))) continue;
        const currentOrder = orderIndex++;
        if (namespaceFilter !== undefined && e.namespace !== namespaceFilter) {
          continue;
        }
        out.push({
          handlerId: e.id,
          namespace: e.namespace,
          event: eventName,
          priority: e.priority,
          orderIndex: currentOrder,
          observe: e.observe,
          toolId: e.toolId,
          sourceEntryId: e.sourceEntryId,
          name: e.name,
          registeredAt: e.registeredAt,
        });
      }
    }
    return out;
  };

  const isTracingEnabled = (): boolean =>
    Boolean(bridge.query(BridgeQuery.DebugTracingEnabled));

  const ledger = createDebugLedger(
    {
      domain,
      getActiveToolId: resolveActiveToolId,
      getActiveInterceptors,
      isTracingEnabled,
    },
    intrinsics
  );

  const cancelPendingTrace = (
    state: PendingState | undefined,
    reason: string
  ): void => {
    if (state && state.mode === 'callback') {
      if (isTracingEnabled()) {
        ledger.finalizeTrace(state.traceDraft, 'cancelled', undefined, reason);
      } else {
        state.traceDraft = null;
      }
    }
  };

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

  const recordDestroyedView = (viewId: string, generation = 0): void => {
    const now = intrinsics.DateNow();
    const currentGen = liveViewGenerations.get(viewId) ?? 0;
    let rec: HsrFrameworkViewRecord | undefined;
    if (generation === 0 || currentGen === 0 || currentGen === generation) {
      rec = liveViews.get(viewId);
      if (rec) {
        liveViews.delete(viewId);
        liveViewGenerations.delete(viewId);
      }
    }
    if (!rec) {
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
    if (!config.enableInterceptor) return;
    let desired = false;
    for (let e = domainHandlersByKind[kind].next; e; e = e.next) {
      if (e.active && isToolActive(tools.get(e.toolId))) {
        desired = true;
        break;
      }
    }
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

  const insertDomainHandler = (entry: FrameworkHandlerEntry): void => {
    // Insert after existing peers so equal priorities keep registration order.
    let link = domainHandlersByKind[entry.kind];
    while (link.next && link.next.priority <= entry.priority) {
      link = link.next;
    }
    entry.next = link.next;
    link.next = entry;
  };

  const findDomainHandlerLink = (
    toolId: number,
    id: number
  ): HandlerLink | undefined => {
    for (const head of domainHandlersByKind) {
      let link = head;
      while (link.next) {
        if (link.next.id === id && link.next.toolId === toolId) return link;
        link = link.next;
      }
    }
    return undefined;
  };

  const isHandlerRegistered = (toolId: number, handlerId: number): boolean =>
    Boolean(
      isToolActive(tools.get(toolId)) &&
        findDomainHandlerLink(toolId, handlerId)
    );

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
  ): DecisionResult => {
    if (!intrinsics.isPlainObject(returned) || returned.__hsrInvalid === true) {
      return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
    }
    const action = returned.action;
    if (typeof action !== 'string') {
      return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
    }
    const payload = returned.payload;
    if (
      action === 'finalize' ||
      action === 'proceed' ||
      (action === 'next' && supportsNext(kind))
    ) {
      if (!validator.applyPatch(kind, payload, target, mergedPatch, origSource))
        return { type: 'outcome', outcome: { status: DispatchStatus.Failed } };
      const patch =
        intrinsics.isPlainObject(payload) &&
        intrinsics.ObjectKeys(payload).length > 0
          ? payload
          : undefined;
      return action === 'next'
        ? { type: 'next', patch }
        : { type: 'outcome', outcome: toProceed(mergedPatch), patch };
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
          toolId: entry.toolId,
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
      if (
        entry.active &&
        entry.id <= state.lastHandlerId &&
        entry.observe &&
        isToolEligible(tools.get(entry.toolId), state.callGen)
      ) {
        return true;
      }
    }
    return false;
  };

  const recordPassiveEvent = (
    kind: number,
    event: Record<string, unknown>,
    target: Record<string, unknown>,
    viewId: string,
    viewUrl: string,
    callGen = 0
  ): void => {
    if (!isTracingEnabled()) return;
    ledger.recordPassive(
      kind,
      event,
      target,
      viewId,
      viewUrl,
      resolveActiveToolId(undefined, undefined, callGen)
    );
  };

  const dispatchChain = (
    kind: number,
    event: Record<string, unknown>,
    mergedPatch: Record<string, unknown>,
    viewId: string,
    viewUrl: string,
    callGen = 0,
    resume?: PendingCallbackState,
    decision?: ReturnType<typeof evaluateDecision>
  ): DispatchOutcome | undefined => {
    if (!active) return undefined;
    const splitRequest = hasRequest(kind);
    const target = (splitRequest ? event.request : event) as Record<
      string,
      unknown
    >;
    const tracing = !resume && isTracingEnabled();
    if (!resume) {
      if (!hasEligibleTool(callGen) || !domainHandlersByKind[kind].next) {
        recordPassiveEvent(kind, event, target, viewId, viewUrl, callGen);
        return undefined;
      }
    }
    if (!hasEligibleTool(callGen)) return undefined;
    const start = resume?.cursor ?? domainHandlersByKind[kind];
    if (!start) return toProceed(mergedPatch);
    // A higher registration ID can precede an older node. Ignore new entries
    // without stopping the walk, including when resuming after a Promise.
    const windowEnd = resume?.lastHandlerId ?? nextHandlerId - 1;
    const origSource =
      kind === InterceptKind.ViewLoadTemplate ? target.source : undefined;

    if (resume && !isTracingEnabled()) resume.traceDraft = null;
    let draft: TraceDraft | null = resume ? resume.traceDraft : null;
    let original = resume?.original;
    for (let entry = start.next; entry; entry = entry.next) {
      if (!active) {
        ledger.finalizeTrace(draft, 'cancelled', undefined, 'Tool replaced');
        return undefined;
      }
      if (!entry.active || entry.id > windowEnd) continue;
      const entryTool = tools.get(entry.toolId);
      if (!entryTool || !isToolEligible(entryTool, callGen)) continue;

      if (decision?.type === 'outcome' && !entry.observe) continue;
      if (!draft && tracing) {
        draft = ledger.createTraceDraft(
          kind,
          event,
          target,
          viewId,
          viewUrl,
          entryTool.toolId
        );
      }
      const discarded =
        decision?.type === 'outcome' &&
        decision.outcome?.status !== DispatchStatus.Proceed;
      const current = discarded && original ? original : event;
      const stepStart = intrinsics.DateNow();
      // Keep request fields at the same snapshot depth as decision payload
      // fields. The tool restores event.request after crossing the bridge.
      const reply = invokeTool(entryTool.toolId, ToolOp.InterceptorCall, {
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
      const stepDur = Math.max(0, intrinsics.DateNow() - stepStart);
      if (reply.detached) {
        if (!hasEligibleTool(callGen)) {
          ledger.finalizeTrace(draft, 'cancelled', undefined, 'Tool detached');
          return undefined;
        }
        continue;
      }
      if (entry.observe) {
        if (!reply.ok) {
          const msg =
            reply.message ||
            (reply.invalid
              ? 'Failed to copy interceptor observer event'
              : 'Interceptor observer failed');
          ledger.recordStep(draft, entry, 'throw', stepDur, msg);
          bridge.dispatch(BridgeOp.InterceptorReportError, {
            kind,
            message: msg,
          });
        } else {
          ledger.recordStep(draft, entry, 'observe', stepDur);
        }
        continue;
      }
      if (!reply.ok) {
        const msg = reply.message || 'Invalid synchronous interceptor decision';
        const act = reply.threw ? 'throw' : 'invalid';
        ledger.recordStep(draft, entry, act, stepDur, msg);
        decision = {
          type: 'outcome',
          outcome: { status: DispatchStatus.Failed, message: msg },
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
          dropToolPromises(entryTool.toolId, [returned.__hsrAsyncCallback]);
          ledger.recordStep(
            draft,
            entry,
            'invalid',
            stepDur,
            'Async callback unsupported'
          );
          decision = {
            type: 'outcome',
            outcome: { status: DispatchStatus.Failed },
          };
          continue;
        }
        ledger.recordAsyncWait(draft, entry, stepDur);
        const asyncId = nextAsyncId++;
        unarmed.set(asyncId, {
          mode: 'callback',
          toolId: entryTool.toolId,
          handlerId: entry.id,
          cursor: entry,
          original,
          lastHandlerId: windowEnd,
          callGen,
          event,
          mergedPatch,
          viewId,
          viewUrl,
          promiseId: returned.__hsrAsyncCallback,
          traceDraft: draft,
          stepStartTime: stepStart,
        });
        return {
          status: DispatchStatus.Pending,
          asyncId,
          handlerId: entry.id,
          toolId: entryTool.toolId,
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
      ledger.recordDecisionStep(draft, entry, stepDur, decision);
    }
    if (!draft && tracing) {
      recordPassiveEvent(kind, event, target, viewId, viewUrl, callGen);
    } else if (draft && isTracingEnabled()) {
      ledger.finalizeChain(draft, kind, event, mergedPatch, decision);
    }
    return decision?.type === 'outcome'
      ? decision.outcome
      : toProceed(mergedPatch);
  };

  const notifyViewCreated = (viewId: string, generation: number): void => {
    if (!active) return;
    const head = domainHandlersByKind[InterceptKind.ViewCreated];
    const windowEnd = nextHandlerId - 1;
    for (let entry = head.next; entry; entry = entry.next) {
      if (!active) return;
      if (!entry.active || entry.id > windowEnd) continue;
      const entryTool = tools.get(entry.toolId);
      if (!isToolActive(entryTool)) continue;
      if (
        !bridge.query(
          BridgeQuery.ViewAvailable,
          viewQueryParams(viewId, generation)
        )
      ) {
        return;
      }
      const reply = invokeTool(
        entryTool.toolId,
        ToolOp.InterceptorViewCreated,
        {
          handlerId: entry.id,
          viewId,
          generation,
        }
      );
      if (!reply.ok && reply.threw) {
        bridge.dispatch(BridgeOp.InterceptorReportError, {
          kind: InterceptKind.ViewCreated,
          message: reply.message || 'view.created handler failed',
        });
      }
    }
  };

  const removeDomainHandlerEntry = (
    link: HandlerLink,
    syncKind = true
  ): void => {
    const entry = link.next;
    if (!entry) return;
    // An in-flight dispatch can still be positioned on the removed entry.
    link.next = entry.next;
    entry.active = false;
    if (entry.tokenId !== 0) {
      bridge.dispatch(BridgeOp.InterceptorRevokeToken, {
        tokenId: entry.tokenId,
      });
      entry.tokenId = 0;
    }
    bridge.dispatch(BridgeOp.InterceptorCancelHandlerPending, {
      handlerId: entry.id,
    });
    if (syncKind) {
      syncKindActive(entry.kind);
    }
  };

  const deactivateTool = (toolId: number): void => {
    const tool = tools.get(toolId);
    if (!tool) return;
    tool.alive = false;
    tool.stagedHandlers.length = 0;
    tool.stagedTasks.length = 0;
    tool.watchedViews.clear();
    tool.listeningViews.clear();
    tool.listeningHostScriptNativeModules = false;

    // Cancel all native timers owned by this Tool.
    tool.timers.forEach((t) => {
      t.cancelled = true;
      if (t.nativeId !== 0) {
        bridge.dispatch(BridgeOp.TimerClear, { id: t.nativeId });
        t.nativeId = 0;
      }
    });
    tool.timers.clear();

    // Remove only this Tool's handlers from the shared domain handler lists.
    for (const head of domainHandlersByKind) {
      let link = head;
      while (link.next) {
        if (link.next.toolId === toolId) {
          removeDomainHandlerEntry(link, false);
        } else {
          link = link.next;
        }
      }
    }

    // Drop any pending records belonging to this Tool.
    const dropPendingIds: number[] = [];
    armed.forEach((state, pid) => {
      if (state.toolId === toolId) dropPendingIds.push(pid);
    });
    for (let i = 0; i < dropPendingIds.length; i++) {
      cancelPendingTrace(armed.get(dropPendingIds[i]), 'Tool deactivated');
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
      cancelPendingTrace(unarmed.get(dropUnarmedIds[i]), 'Tool deactivated');
      unarmed.delete(dropUnarmedIds[i]);
    }
    if (activeToolsByNamespace.get(tool.namespace) === toolId) {
      activeToolsByNamespace.delete(tool.namespace);
    }
    if (latestActiveToolId === toolId) {
      latestActiveToolId = 0;
      latestActiveToolId = resolveActiveToolId();
    }
    syncAllKinds();
  };

  const makeToolRecord = (toolId: number, namespace: string): ToolRecord => ({
    toolId,
    namespace,
    commitGen: 0,
    staged: true,
    alive: true,
    stagedHandlers: [],
    stagedTasks: [],
    timers: new intrinsics.Map(),
    watchedViews: new intrinsics.Set(),
    listeningViews: new intrinsics.Set(),
    listeningHostScriptNativeModules: false,
  });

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
    viewUrl: string,
    passiveOnly = false,
    callGen?: number
  ): DispatchOutcome | undefined => {
    if (!active) return undefined;
    if (viewId && viewUrl) {
      const rec = liveViews.get(viewId);
      if (rec) rec.url = viewUrl;
    }
    const gen = typeof callGen === 'number' && callGen > 0 ? callGen : 0;
    if (passiveOnly) {
      const target = (hasRequest(kind) ? event.request : event) as Record<
        string,
        unknown
      >;
      recordPassiveEvent(kind, event, target, viewId, viewUrl, gen);
      return undefined;
    }
    dispatching = true;
    try {
      return dispatchChain(kind, event, {}, viewId, viewUrl, gen);
    } finally {
      dispatching = false;
    }
  };

  const onEvent = (type: string, payload: Record<string, unknown>): void => {
    if (!active) return;
    if (type === BridgeEvent.ToolAttach) {
      const toolId = typeof payload.toolId === 'number' ? payload.toolId : 0;
      if (toolId > 0) {
        tools.set(
          toolId,
          makeToolRecord(toolId, normalizeNamespace(payload.namespace))
        );
      }
      return;
    }
    if (type === BridgeEvent.ToolCommit) {
      const toolId = typeof payload.toolId === 'number' ? payload.toolId : 0;
      const tool = tools.get(toolId);
      if (!tool || !tool.alive) return;
      const prevToolId = activeToolsByNamespace.get(tool.namespace) ?? 0;
      if (prevToolId !== 0 && prevToolId !== toolId) {
        deactivateTool(prevToolId);
      }
      activeToolsByNamespace.set(tool.namespace, toolId);
      latestActiveToolId = toolId;
      tool.commitGen =
        typeof payload.generation === 'number' ? payload.generation : 0;
      tool.staged = false;
      const stagedHandlers = intrinsics.ArraySlice(tool.stagedHandlers);
      tool.stagedHandlers.length = 0;
      for (let i = 0; i < stagedHandlers.length; i++) {
        const rec = stagedHandlers[i];
        if (!rec.disposed && rec.entry.active) {
          insertDomainHandler(rec.entry);
        }
      }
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
    if (type === BridgeEvent.ScriptBegin) {
      ledger.beginScript(payload);
      return;
    }
    if (type === BridgeEvent.ScriptEnd) {
      ledger.endScript(payload);
      return;
    }
    if (type === BridgeEvent.ViewCreated) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      if (!viewId) return;
      ensureLiveView(viewId, false, generation);
      notifyViewCreated(viewId, generation);
      return;
    }
    if (type === BridgeEvent.ViewLifecycle) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      if (!viewId) return;
      const name = typeof payload.name === 'string' ? payload.name : '';
      const code = typeof payload.code === 'number' ? payload.code : 0;
      const message =
        typeof payload.message === 'string' ? payload.message : '';
      const currentGen = liveViewGenerations.get(viewId) ?? 0;
      if (generation === 0 || currentGen === 0 || currentGen <= generation) {
        const rec = ensureLiveView(viewId, false, generation);
        pushLifecycle(rec, {
          name,
          code,
          message,
          timestamp: intrinsics.DateNow(),
        });
      }
      if (generation === 0) return;
      const key = bindingKey(viewId, generation);
      forEachActiveTool((tool) => {
        if (tool.listeningViews.has(key)) {
          invokeTool(tool.toolId, ToolOp.ViewLifecycle, {
            viewId,
            generation,
            name,
            code,
            message,
          });
        }
      });
      return;
    }
    if (type === BridgeEvent.ViewDestroyed) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      if (!viewId) return;
      recordDestroyedView(viewId, generation);
      if (generation === 0) return;
      const key = bindingKey(viewId, generation);
      forEachActiveTool((tool) => {
        if (tool.watchedViews.has(key)) {
          tool.watchedViews.delete(key);
          tool.listeningViews.delete(key);
          invokeTool(tool.toolId, ToolOp.ViewDestroyed, {
            viewId,
            generation,
          });
        }
      });
      return;
    }
    if (
      type ===
      BridgeEvent.PlatformPrefix + ToolOp.HostScriptNativeModulesEvent
    ) {
      const rawJson =
        typeof payload.payloadJson === 'string' ? payload.payloadJson : '';
      if (rawJson) {
        forEachActiveTool((t) => {
          if (t.listeningHostScriptNativeModules) {
            invokeTool(t.toolId, ToolOp.HostScriptNativeModulesEvent, {
              payloadJson: rawJson,
            });
          }
        });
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
        cancelPendingTrace(state, 'Handler disposed');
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
        cancelPendingTrace(state, 'Arm failed');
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
        cancelPendingTrace(state, 'Pending callback cancelled');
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
        cancelPendingTrace(state, 'Unarmed callback dropped');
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
          {
            domain: targetDomain,
            source,
            url,
            toolId,
            namespace: tool.namespace,
          },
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
    if (method === FrameworkMethod.ViewsGeneration) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      return queryViewGeneration(viewId);
    }
    if (method === FrameworkMethod.ViewsAvailable) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      return Boolean(
        bridge.query(
          BridgeQuery.ViewAvailable,
          viewQueryParams(viewId, generation)
        )
      );
    }
    if (method === FrameworkMethod.ViewsUrl) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      const url = queryViewUrl(viewId, generation);
      const rec = liveViews.get(viewId);
      const currentGen = liveViewGenerations.get(viewId) ?? 0;
      if (rec && url && (generation === 0 || currentGen === generation)) {
        rec.url = url;
      }
      return url;
    }
    if (method === FrameworkMethod.ViewsSessionId) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      const sid = queryViewSessionId(viewId, generation);
      const rec = liveViews.get(viewId);
      const currentGen = liveViewGenerations.get(viewId) ?? 0;
      if (
        rec &&
        sid !== null &&
        (generation === 0 || currentGen === generation)
      ) {
        rec.debugRouterSessionId = sid;
      }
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
      const generation = readGeneration(payload.generation);
      const op = typeof payload.op === 'string' ? payload.op : '';
      const paramsJson =
        typeof payload.paramsJson === 'string' ? payload.paramsJson : '{}';
      const binary = payload.binary;
      if (
        !bridge.query(
          BridgeQuery.ViewAvailable,
          viewQueryParams(viewId, generation)
        )
      ) {
        return false;
      }
      const send = (): boolean => {
        const cmdPayload: Record<string, unknown> = {
          viewId,
          paramsJson,
          toolId,
        };
        if (generation > 0) cmdPayload.generation = generation;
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
      const generation = readGeneration(payload.generation);
      if (viewId && generation > 0) {
        tool.watchedViews.add(bindingKey(viewId, generation));
      }
      return undefined;
    }
    if (method === FrameworkMethod.ViewsSetListening) {
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation = readGeneration(payload.generation);
      if (viewId && generation > 0) {
        const key = bindingKey(viewId, generation);
        if (payload.listening) tool.listeningViews.add(key);
        else tool.listeningViews.delete(key);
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
      if (!accepts(domain, kind)) {
        return errReply(
          ErrorCode.InvalidArgument,
          'Interceptor event is not supported on this execution domain: ' +
            name,
          true
        );
      }
      const entry: FrameworkHandlerEntry = {
        id: nextHandlerId++,
        observe: payload.observe === true,
        priority: typeof payload.priority === 'number' ? payload.priority : 0,
        toolId,
        namespace: tool.namespace,
        kind,
        active: true,
        tokenId: 0,
        sourceEntryId: ledger.currentEntryId(toolId),
        name:
          typeof payload.handlerName === 'string' ? payload.handlerName : '',
        registeredAt: intrinsics.DateNow(),
      };
      if (tool.staged) {
        tool.stagedHandlers.push({ entry, disposed: false });
      } else if (isToolActive(tool)) {
        insertDomainHandler(entry);
        syncKindActive(kind);
      } else {
        entry.active = false;
      }
      return entry.id;
    }
    if (method === FrameworkMethod.InterceptorDispose) {
      const handlerId =
        typeof payload.handlerId === 'number' ? payload.handlerId : 0;
      if (tool.staged) {
        for (let i = 0; i < tool.stagedHandlers.length; i++) {
          if (tool.stagedHandlers[i].entry.id === handlerId) {
            tool.stagedHandlers[i].disposed = true;
            tool.stagedHandlers[i].entry.active = false;
            break;
          }
        }
        return undefined;
      }
      const link = findDomainHandlerLink(toolId, handlerId);
      if (link) removeDomainHandlerEntry(link);
      return undefined;
    }
    if (method === FrameworkMethod.InterceptorReportError) {
      bridge.dispatch(BridgeOp.InterceptorReportError, payload);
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
        if (!isTracingEnabled()) state.traceDraft = null;
        const draft = state.traceDraft;
        const dur = Math.max(0, intrinsics.DateNow() - state.stepStartTime);
        const evaluated = evaluateDecision(
          ok && !invalid ? value : undefined,
          InterceptKind.JsbCallback,
          state.event,
          state.mergedPatch,
          state.cursor,
          state.event
        );
        ledger.settlePendingStep(
          draft,
          dur,
          ok,
          invalid,
          payload.error,
          evaluated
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
            ledger.finalizeTrace(
              draft,
              'fallback_on_error',
              undefined,
              'Reentrant interceptor dispatch is not supported'
            );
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
              state.callGen,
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
              cancelPendingTrace(dropped, 'Cancelled during resume');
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
                cancelPendingTrace(nextState, 'Handler disposed');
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
                toolId: nextState.toolId,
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
                cancelPendingTrace(nextState, 'Arm failed');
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
        if (isTracingEnabled()) {
          ledger.finalizeChain(
            draft,
            InterceptKind.JsbCallback,
            state.event,
            state.mergedPatch,
            evaluated
          );
        }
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
    if (method === FrameworkMethod.FrameworkDebugInspect) {
      return ledger.inspect(
        typeof payload.kind === 'string' ? payload.kind : 'scripts',
        intrinsics.isPlainObject(payload.options) ? payload.options : {},
        payload.entryId,
        toolId
      );
    }
    if (method === FrameworkMethod.FrameworkDebugSetTracing) {
      if (typeof payload.enabled !== 'boolean') {
        return errReply(
          ErrorCode.InvalidArgument,
          'Expected a boolean enabled flag',
          true
        );
      }
      const enabled = payload.enabled;
      runOrStage(tool, () => {
        bridge.dispatch(BridgeOp.DebugSetTracing, { enabled });
      });
      return enabled;
    }

    // --- Host Script native modules (over generic platform.* channel) ---
    if (method === FrameworkMethod.HostScriptNativeModulesList) {
      const raw = bridge.query(BridgeQuery.PlatformPrefix + method);
      if (typeof raw !== 'string' || !raw) return [];
      try {
        const parsed = intrinsics.JSONParse(raw);
        if (!intrinsics.ArrayIsArray(parsed)) return [];
        const out: string[] = [];
        for (let i = 0; i < parsed.length; i++) {
          if (typeof parsed[i] === 'string') out.push(parsed[i]);
        }
        return out;
      } catch {
        return [];
      }
    }
    if (method === FrameworkMethod.HostScriptNativeModulesHas) {
      const mod = typeof payload.module === 'string' ? payload.module : '';
      if (!mod) return false;
      const raw = bridge.query(BridgeQuery.PlatformPrefix + method, {
        paramsJson: intrinsics.JSONStringify({ module: mod }),
      });
      if (typeof raw !== 'string' || !raw) return false;
      try {
        return intrinsics.JSONParse(raw) === true;
      } catch {
        return false;
      }
    }
    if (method === FrameworkMethod.HostScriptNativeModulesCallSync) {
      if (tool.staged) {
        return errReply(
          ErrorCode.InvalidState,
          'Synchronous host module calls require an active tool'
        );
      }
      const paramsJson =
        typeof payload.paramsJson === 'string' ? payload.paramsJson : '{}';
      const raw = bridge.query(BridgeQuery.PlatformPrefix + method, {
        paramsJson,
      });
      if (typeof raw !== 'string' || !raw) {
        return errReply(
          ErrorCode.UnsupportedCommand,
          'Native module synchronous call is unavailable'
        );
      }
      return raw;
    }
    if (method === FrameworkMethod.HostScriptNativeModulesCall) {
      const paramsJson =
        typeof payload.paramsJson === 'string' ? payload.paramsJson : '{}';
      const binary = payload.binary;
      const cbId = typeof payload.cbId === 'number' ? payload.cbId : 0;
      runOrStage(tool, () => {
        const cmdPayload: Record<string, unknown> = {
          paramsJson,
          toolId,
        };
        if (binary !== undefined) cmdPayload.binary = binary;
        bridge.dispatch(
          BridgeOp.PlatformPrefix + method,
          cmdPayload,
          (error, result) => {
            if (!active || !tool.alive) return;
            invokeTool(toolId, ToolOp.AsyncResolve, { cbId, error, result });
          }
        );
      });
      return undefined;
    }
    if (method === FrameworkMethod.HostScriptNativeModulesSetListening) {
      tool.listeningHostScriptNativeModules = Boolean(payload.listening);
      return undefined;
    }
    if (method === FrameworkMethod.HostScriptNativeModulesReportError) {
      const message =
        typeof payload.message === 'string'
          ? payload.message
          : 'Native module event listener error';
      bridge.dispatch(BridgeOp.ViewsReportError, { message });
      return undefined;
    }

    return errReply(
      ErrorCode.InvalidArgument,
      'Unknown framework operation ' + method,
      true
    );
  };

  const dispatchRealm = (
    op: string,
    payload: Record<string, unknown>
  ): RealmOpResult =>
    (bridge.dispatch(op, payload) as RealmOpResult | undefined) ?? {
      ok: false,
      toolId: 0,
      error: ErrorCode.InvalidState,
    };

  const replaceRealm = (
    ns: string,
    id: number,
    source: string,
    url: string,
    bootstrap?: string
  ): ControlResult => {
    const prev = activeToolsByNamespace.get(ns) ?? 0;
    const created = dispatchRealm(BridgeOp.RealmCreate, {
      toolId: id,
      namespace: ns,
    });
    if (!created.ok) return created;
    const tid = created.toolId;
    let scriptOpen = false;
    const abort = (res: RealmOpResult): ControlResult => {
      if (!res.shutdown) {
        dispatchRealm(BridgeOp.RealmDestroy, { toolId: tid });
        if (scriptOpen && active) {
          ledger.endScript({
            toolId: tid,
            committed: false,
            status: 'failed',
            error: res.error ?? '',
          });
        }
      }
      return res;
    };
    if (bootstrap) {
      ledger.beginScript({
        op: 'bootstrap',
        namespace: ns,
        toolId: tid,
        prevToolId: prev,
        url: 'host-script-bootstrap.js',
        source: bootstrap,
      });
      scriptOpen = true;
      const boot = dispatchRealm(BridgeOp.RealmEval, {
        toolId: tid,
        source: bootstrap,
        url: 'host-script-bootstrap.js',
        mode: RealmEvalMode.Synchronous,
      });
      if (!boot.ok) return abort(boot);
      if (url) {
        if (active) {
          ledger.endScript({
            toolId: tid,
            committed: false,
            status: 'ok',
            error: '',
          });
        }
        scriptOpen = false;
      }
    }
    if (url) {
      ledger.beginScript({
        op: 'loadScript',
        namespace: ns,
        toolId: tid,
        prevToolId: prev,
        url,
        source,
      });
      scriptOpen = true;
      const loaded = dispatchRealm(BridgeOp.RealmEval, {
        toolId: tid,
        source,
        url,
        mode: RealmEvalMode.Ignored,
      });
      if (!loaded.ok) return abort(loaded);
    }
    const committed = dispatchRealm(BridgeOp.RealmCommit, {
      toolId: tid,
      prevToolId: prev,
      namespace: ns,
    });
    if (!committed.ok) return abort(committed);
    if (scriptOpen && active) {
      ledger.endScript({
        toolId: tid,
        committed: true,
        status: 'ok',
        error: '',
      });
    }
    if (prev && prev !== tid) {
      dispatchRealm(BridgeOp.RealmDestroy, { toolId: prev });
    }
    return { ok: true, toolId: tid };
  };

  const ensureRealm = (ns: string, bootstrap?: string): ControlResult => {
    const cur = activeToolsByNamespace.get(ns) ?? 0;
    return isToolActive(tools.get(cur))
      ? { ok: true, toolId: cur }
      : replaceRealm(ns, 0, '', '', bootstrap);
  };

  const onControl = (req: ControlRequest): ControlResult => {
    if (!active) return { ok: false, error: ErrorCode.InvalidState };
    const ns = normalizeNamespace(req.namespace);
    if (req.op === 'ensure') return ensureRealm(ns, req.bootstrap);
    if (req.op === 'replace') {
      return replaceRealm(ns, req.id, req.source, req.url, req.bootstrap);
    }
    if (req.op === 'evaluate' || req.op === 'runOnThread') {
      let cur = activeToolsByNamespace.get(ns) ?? 0;
      const activeCur = isToolActive(tools.get(cur)) ? cur : 0;
      if (req.id) {
        if (activeCur !== req.id) {
          return {
            ok: false,
            toolId: activeCur,
            error: ErrorCode.TargetRuntimeDetached,
          };
        }
        cur = activeCur;
      } else {
        const ensured = ensureRealm(ns, req.bootstrap);
        if (!ensured.ok) return ensured;
        cur = ensured.toolId ?? 0;
      }
      ledger.beginScript({
        op: req.op,
        namespace: ns,
        toolId: cur,
        prevToolId: cur,
        url: req.url,
        source: req.source,
      });
      const evaluated = dispatchRealm(BridgeOp.RealmEval, {
        toolId: cur,
        source: req.source,
        url: req.url,
        mode: RealmEvalMode.JSON,
      });
      if (active && !evaluated.shutdown) {
        ledger.endScript({
          toolId: cur,
          committed: true,
          status: evaluated.ok ? 'ok' : 'failed',
          error: evaluated.error ?? '',
        });
      }
      return evaluated;
    }
    return { ok: false, error: ErrorCode.InvalidArgument };
  };

  bridge.setCallbacks(onIntercept, onEvent, onToolCall, onControl);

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
      activeToolsByNamespace.clear();
      unarmed.clear();
      armed.clear();
      liveViews.clear();
      liveViewGenerations.clear();
      destroyedViews.length = 0;
      destroyedById.clear();
      ledger.clear();
    },
  };
}
