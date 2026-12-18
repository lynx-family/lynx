// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export type HostScriptDomain = 'bts' | 'mts' | 'ui';
export type BootstrapMode = 'framework' | 'tool';

export const InterceptKind = {
  ViewCreated: 0,
  ViewLoadTemplate: 1,
  ViewUpdateMetaData: 2,
  JsbCall: 3,
  JsbResult: 4,
  JsbCallback: 5,
  ViewCreate: 6,
  ViewUpdateViewport: 7,
  ResourceFetch: 8,
  JsbResolveModule: 9,
} as const;

export type InterceptKindValue = typeof InterceptKind[keyof typeof InterceptKind];

export const InterceptKindNames: readonly string[] = [
  'view.created',
  'view.loadTemplate',
  'view.updateMetaData',
  'jsb.call',
  'jsb.result',
  'jsb.callback',
  'view.create',
  'view.updateViewport',
  'resource.fetch',
  'jsb.resolveModule',
];

export const DispatchStatus = {
  Proceed: 0,
  Mock: 1,
  Pending: 2,
  Failed: 3,
} as const;

export const ErrorCode = {
  InvalidArgument: 'INVALID_ARGUMENT',
  InvalidState: 'INVALID_STATE',
  UnsupportedCommand: 'UNSUPPORTED_COMMAND',
  PlatformError: 'PLATFORM_ERROR',
  Timeout: 'TIMEOUT',
  HsrDebugDisabled: 'HSR_DEBUG_DISABLED',
  AsyncResultUnsupported: 'ASYNC_RESULT_UNSUPPORTED',
  JavaScriptCallFailed: 'JAVASCRIPT_CALL_FAILED',
  TargetRuntimeDetached: 'TARGET_RUNTIME_DETACHED',
} as const;

export const RealmEvalMode = {
  JSON: 0,
  Synchronous: 1,
  Ignored: 2,
} as const;

export const BridgeQuery = {
  RuntimeEnabled: 'runtime.enabled',
  RuntimeViews: 'runtime.views',
  ViewGeneration: 'view.generation',
  ViewAvailable: 'view.available',
  ViewUrl: 'view.url',
  ViewDebugRouterSessionId: 'view.debugRouterSessionId',
  DebugTracingEnabled: 'debug.tracingEnabled',
  PlatformPrefix: 'platform.',
} as const;

export const BridgeOp = {
  RuntimePost: 'runtime.post',
  ToolInvoke: 'tool.invoke',
  RealmCreate: 'realm.create',
  RealmEval: 'realm.eval',
  RealmCommit: 'realm.commit',
  RealmDestroy: 'realm.destroy',
  ViewPrefix: 'view.',
  PlatformPrefix: 'platform.',
  ViewsReportError: 'views.reportError',
  InterceptorSetActive: 'interceptor.setActive',
  InterceptorSetDispatching: 'interceptor.setDispatching',
  InterceptorCreateToken: 'interceptor.createToken',
  InterceptorRevokeToken: 'interceptor.revokeToken',
  InterceptorCompletePending: 'interceptor.completePending',
  InterceptorCancelPending: 'interceptor.cancelPending',
  InterceptorCancelHandlerPending: 'interceptor.cancelHandlerPending',
  InterceptorRebindPending: 'interceptor.rebindPending',
  InterceptorReportError: 'interceptor.reportError',
  ThreadEval: 'thread.eval',
  TimerSet: 'timer.set',
  TimerClear: 'timer.clear',
  ResourcesRead: 'resources.read',
  DebugSetTracing: 'debug.setTracing',
} as const;

export const BridgeEvent = {
  ToolAttach: 'tool.attach',
  ToolCommit: 'tool.commit',
  ToolDetach: 'tool.detach',
  ScriptBegin: 'script.begin',
  ScriptEnd: 'script.end',
  ViewCreated: 'view.created',
  ViewLifecycle: 'view.lifecycle',
  ViewDestroyed: 'view.destroyed',
  PlatformPrefix: 'platform.',
  InterceptorArmPending: 'interceptor.armPending',
  InterceptorDropPending: 'interceptor.dropPending',
  InterceptorDropUnarmed: 'interceptor.dropUnarmed',
} as const;

export const MAX_TIMER_DELAY_MS = 2147483647;

export const FrameworkMethod = {
  RuntimeEnabled: 'runtime.enabled',
  ThreadEval: 'thread.eval',
  TimerSet: 'timer.set',
  TimerClear: 'timer.clear',
  ResourcesRead: 'resources.read',
  ViewsListIds: 'views.listIds',
  ViewsGeneration: 'views.generation',
  ViewsAvailable: 'views.available',
  ViewsUrl: 'views.url',
  ViewsSessionId: 'views.sessionId',
  ViewsFindBySession: 'views.findBySession',
  ViewsCommand: 'views.command',
  ViewsWatch: 'views.watch',
  ViewsSetListening: 'views.setListening',
  ViewsReportError: 'views.reportError',
  InterceptorRegister: 'interceptor.register',
  InterceptorDispose: 'interceptor.dispose',
  InterceptorReportError: 'interceptor.reportError',
  InterceptorSettlePromise: 'interceptor.settlePromise',
  FrameworkViewsList: 'framework.views.list',
  FrameworkViewsGet: 'framework.views.get',
  FrameworkViewsGetBySession: 'framework.views.getBySession',
  FrameworkViewsCount: 'framework.views.count',
  FrameworkDebugInspect: 'framework.debug.inspect',
  FrameworkDebugSetTracing: 'framework.debug.setTracing',
  HostScriptNativeModulesList: 'hostScriptNativeModules.list',
  HostScriptNativeModulesHas: 'hostScriptNativeModules.has',
  HostScriptNativeModulesCallSync: 'hostScriptNativeModules.callSync',
  HostScriptNativeModulesCall: 'hostScriptNativeModules.call',
  HostScriptNativeModulesSetListening: 'hostScriptNativeModules.setListening',
  HostScriptNativeModulesReportError: 'hostScriptNativeModules.reportError',
} as const;

export const ToolOp = {
  InterceptorCall: 'interceptor.call',
  InterceptorViewCreated: 'interceptor.viewCreated',
  InterceptorArmPromise: 'interceptor.armPromise',
  InterceptorDropPromises: 'interceptor.dropPromises',
  ViewLifecycle: 'view.lifecycle',
  ViewDestroyed: 'view.destroyed',
  HostScriptNativeModulesEvent: 'hostScriptNativeModules.event',
  TimerFire: 'timer.fire',
  AsyncResolve: 'async.resolve',
} as const;

export interface DispatchOutcome {
  status: number;
  payload?: unknown;
  patch?: Record<string, unknown>;
  tokenId?: number;
  asyncId?: number;
  handlerId?: number;
  toolId?: number;
  message?: string;
}

export interface ControlRequest {
  op: string;
  id: number;
  source: string;
  url: string;
  namespace?: string;
  bootstrap?: string;
}

export interface ControlResult {
  ok: boolean;
  toolId?: number;
  shutdown?: boolean;
  error?: string;
}

export interface RealmOpResult extends ControlResult {
  toolId: number;
}

export interface HsrNativeBridge {
  query(key: string, params?: Record<string, unknown>): unknown;
  dispatch(op: 'runtime.post', callback: () => void): unknown;
  dispatch(
    op: string,
    payload?: Record<string, unknown>,
    callback?: (error: string | null, result?: unknown) => void
  ): unknown;
  setCallbacks(
    onIntercept:
      | ((
          kind: number,
          event: Record<string, unknown>,
          viewId: string,
          viewUrl: string,
          passiveOnly?: boolean,
          callGen?: number
        ) => DispatchOutcome | undefined)
      | null,
    onEvent: ((type: string, payload: Record<string, unknown>) => void) | null,
    onToolCall?:
      | ((toolId: number, method: string, payload: unknown) => unknown)
      | null,
    onControl?: ((req: ControlRequest) => ControlResult) | null
  ): void;
}

export interface ToolPort {
  call(method: string, payload?: unknown): unknown;
  setHandler(
    handler: ((op: string, payload: Record<string, unknown>) => unknown) | null
  ): void;
}

export interface FrameworkErrorEnvelope {
  __hsrErr: {
    code: string;
    message: string;
    typeError?: boolean;
  };
}

export interface HsrFrameworkViewLifecycleEntry {
  name: string;
  code: number;
  message: string;
  timestamp: number;
}

export interface HsrFrameworkViewError {
  code: number;
  message: string;
  timestamp: number;
}

export interface HsrFrameworkViewSummary {
  viewId: string;
  available: boolean;
  url: string;
  debugRouterSessionId: number | null;
  seq: number;
  createdAt: number;
  destroyedAt: number | null;
  lifecycleCount: number;
  lastError: HsrFrameworkViewError | null;
}

export interface HsrFrameworkViewRecord extends HsrFrameworkViewSummary {
  lifecycle: HsrFrameworkViewLifecycleEntry[];
}

export interface HsrFrameworkViewCounts {
  live: number;
  destroyed: number;
}

export interface BootstrapConfig {
  mode: BootstrapMode;
  domain: HostScriptDomain;
  enableInterceptor?: boolean;
  enableViews?: boolean;
  enableThreads?: boolean;
  enableResources?: boolean;
}

export interface BootstrapExports {
  teardown: () => void;
}
