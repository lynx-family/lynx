// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import {
  createChainCache,
  hasRequest,
  validateOnArgs,
} from './interceptor-rules.js';
import { installHostScriptNativeModulesWithBackend } from './host-script-native-modules.js';
import type { Intrinsics } from './intrinsics.js';
import { createLynxViewsWithBackend } from './lynx-views.js';
import type { LynxViewsController } from './lynx-views.js';
import {
  ErrorCode,
  FrameworkMethod,
  InterceptKind,
  ToolOp,
} from './protocol.js';
import type {
  BootstrapConfig,
  BootstrapExports,
  FrameworkErrorEnvelope,
  ToolPort,
} from './protocol.js';
import { installResourcesWithBackend } from './resources.js';
import { installThreadsWithBackend } from './threads.js';

export function bootstrapTool(
  port: ToolPort,
  config: BootstrapConfig,
  intrinsics: Intrinsics
): BootstrapExports {
  const getChain = createChainCache(intrinsics);
  let active = true;
  let nextAsyncId = 1;
  let nextTimerId = 1;
  let nextPromiseId = 1;

  const localHandlers = intrinsics.createSafeMap<number, Function>();
  const localTimers = intrinsics.createSafeMap<number, () => void>();
  const localAsyncCallbacks = intrinsics.createSafeMap<
    number,
    (error: string | null, result?: unknown) => void
  >();
  const localPromises = intrinsics.createSafeMap<number, Promise<unknown>>();
  const cleanupTasks: (() => void)[] = [];

  const isErrEnvelope = (val: unknown): val is FrameworkErrorEnvelope => {
    if (!intrinsics.isPlainObject(val)) return false;
    const err = val.__hsrErr;
    return (
      intrinsics.isPlainObject(err) &&
      typeof err.code === 'string' &&
      typeof err.message === 'string'
    );
  };

  const callFramework = (method: string, payload?: unknown): unknown => {
    if (!active) {
      throw intrinsics.makeError(
        ErrorCode.InvalidState,
        'Host Script runtime is no longer active'
      );
    }
    const reply = port.call(method, payload);
    if (isErrEnvelope(reply)) {
      throw intrinsics.makeError(
        reply.__hsrErr.code,
        reply.__hsrErr.message,
        Boolean(reply.__hsrErr.typeError)
      );
    }
    return reply;
  };

  let views: LynxViewsController | null = null;
  const hostScriptNativeModules = installHostScriptNativeModulesWithBackend(
    {
      list: () => {
        const raw = callFramework(FrameworkMethod.HostScriptNativeModulesList);
        if (!intrinsics.ArrayIsArray(raw)) return [];
        const out: string[] = [];
        for (let i = 0; i < raw.length; i++) {
          out.push(intrinsics.String(raw[i]));
        }
        return out;
      },
      has: (moduleName) =>
        Boolean(
          callFramework(FrameworkMethod.HostScriptNativeModulesHas, {
            module: moduleName,
          })
        ),
      callSync: (paramsJson) =>
        callFramework(FrameworkMethod.HostScriptNativeModulesCallSync, {
          paramsJson,
        }) as string,
      call: (_moduleName, _method, paramsJson, binary, cb) => {
        const cbId = nextAsyncId++;
        localAsyncCallbacks.set(cbId, cb);
        try {
          const reqPayload: Record<string, unknown> = {
            paramsJson,
            cbId,
          };
          if (binary !== undefined) reqPayload.binary = binary;
          callFramework(
            FrameworkMethod.HostScriptNativeModulesCall,
            reqPayload
          );
        } catch {
          localAsyncCallbacks.delete(cbId);
          cb(ErrorCode.InvalidState);
        }
      },
      setListening: (listening) => {
        try {
          callFramework(FrameworkMethod.HostScriptNativeModulesSetListening, {
            listening,
          });
        } catch {
          // Ignore when detached.
        }
      },
      setTimer: (delayMs, cb) => {
        const timerId = nextTimerId++;
        localTimers.set(timerId, cb);
        try {
          const id = callFramework(FrameworkMethod.TimerSet, {
            delayMs,
            timerId,
          });
          return typeof id === 'number' ? id : 0;
        } catch {
          localTimers.delete(timerId);
          return 0;
        }
      },
      clearTimer: (timerId) => {
        localTimers.delete(timerId);
        try {
          callFramework(FrameworkMethod.TimerClear, { timerId });
        } catch {
          // Ignore when detached.
        }
      },
      reportError: (err) => {
        let message = 'Native module event listener error';
        try {
          message = intrinsics.String(err);
        } catch {
          // Keep fallback.
        }
        try {
          callFramework(FrameworkMethod.HostScriptNativeModulesReportError, {
            message,
          });
        } catch {
          // Ignore when detached.
        }
      },
    },
    intrinsics
  );
  cleanupTasks.push(hostScriptNativeModules.teardown);

  if (config.enableViews) {
    views = createLynxViewsWithBackend(
      {
        listViewIds: () => {
          const raw = callFramework(FrameworkMethod.ViewsListIds);
          if (!intrinsics.ArrayIsArray(raw)) return [];
          const out: string[] = [];
          for (let i = 0; i < raw.length; i++) {
            out.push(intrinsics.String(raw[i]));
          }
          return out;
        },
        getGeneration: (viewId) => {
          const gen = callFramework(FrameworkMethod.ViewsGeneration, {
            viewId,
          });
          return typeof gen === 'number' && gen > 0 ? gen : 0;
        },
        isAvailable: (viewId, generation) =>
          Boolean(
            callFramework(FrameworkMethod.ViewsAvailable, {
              viewId,
              generation,
            })
          ),
        queryUrl: (viewId, generation) => {
          const url = callFramework(FrameworkMethod.ViewsUrl, {
            viewId,
            generation,
          });
          return typeof url === 'string' ? url : '';
        },
        querySessionId: (viewId, generation) => {
          const sid = callFramework(FrameworkMethod.ViewsSessionId, {
            viewId,
            generation,
          });
          return typeof sid === 'number' ? sid : null;
        },
        findBySessionId: (sessionId) => {
          const id = callFramework(FrameworkMethod.ViewsFindBySession, {
            sessionId,
          });
          return typeof id === 'string' ? id : null;
        },
        dispatchCommand: (viewId, generation, op, paramsJson, binary) => {
          const payload: Record<string, unknown> = {
            viewId,
            generation,
            op,
            paramsJson,
          };
          if (binary !== undefined) payload.binary = binary;
          return Boolean(callFramework(FrameworkMethod.ViewsCommand, payload));
        },
        reportError: (err) => {
          let message = 'LynxView event listener error';
          try {
            message = intrinsics.String(err);
          } catch {
            // Keep fallback.
          }
          try {
            callFramework(FrameworkMethod.ViewsReportError, { message });
          } catch {
            // Ignore when detached.
          }
        },
        onProxyCreated: (viewId, generation) => {
          try {
            callFramework(FrameworkMethod.ViewsWatch, { viewId, generation });
          } catch {
            // Ignore when detached.
          }
        },
        onListenerChanged: (viewId, generation, listening) => {
          try {
            callFramework(FrameworkMethod.ViewsSetListening, {
              viewId,
              generation,
              listening,
            });
          } catch {
            // Ignore when detached.
          }
        },
      },
      intrinsics
    );
    cleanupTasks.push(views.teardown);
  }

  if (config.enableResources) {
    const res = installResourcesWithBackend(
      {
        read: (path, asText, cb) => {
          const cbId = nextAsyncId++;
          localAsyncCallbacks.set(cbId, cb);
          try {
            callFramework(FrameworkMethod.ResourcesRead, {
              path,
              asText,
              cbId,
            });
          } catch {
            localAsyncCallbacks.delete(cbId);
            cb(ErrorCode.InvalidState);
          }
        },
      },
      intrinsics
    );
    cleanupTasks.push(res.teardown);
  }

  if (config.enableThreads) {
    const threads = installThreadsWithBackend(
      {
        isEnabled: () => Boolean(callFramework(FrameworkMethod.RuntimeEnabled)),
        evalRemote: (domain, source, url, cb) => {
          const cbId = nextAsyncId++;
          localAsyncCallbacks.set(cbId, cb);
          try {
            callFramework(FrameworkMethod.ThreadEval, {
              domain,
              source,
              url,
              cbId,
            });
          } catch {
            localAsyncCallbacks.delete(cbId);
            cb(ErrorCode.InvalidState);
          }
        },
        setTimer: (delayMs, cb) => {
          const timerId = nextTimerId++;
          localTimers.set(timerId, cb);
          try {
            const id = callFramework(FrameworkMethod.TimerSet, {
              delayMs,
              timerId,
            });
            return typeof id === 'number' ? id : 0;
          } catch {
            localTimers.delete(timerId);
            return 0;
          }
        },
        clearTimer: (timerId) => {
          localTimers.delete(timerId);
          try {
            callFramework(FrameworkMethod.TimerClear, { timerId });
          } catch {
            // Ignore when detached.
          }
        },
      },
      intrinsics,
      config.domain
    );
    cleanupTasks.push(threads.teardown);
  }

  const globalObj = globalThis as Record<string, unknown>;

  if (config.enableInterceptor) {
    const register = (args: unknown[], observe: boolean) => {
      if (!active) {
        throw new intrinsics.Error('Interceptor is no longer active');
      }
      const { name, fn, priority } = validateOnArgs(intrinsics, args);
      let handlerName = '';
      try {
        const desc = intrinsics.ObjectGetOwnPropertyDescriptor(fn, 'name');
        if (desc && typeof desc.value === 'string') handlerName = desc.value;
      } catch {
        // Ignore proxy/accessor errors when reading diagnostic handler name.
      }
      const handlerId = callFramework(FrameworkMethod.InterceptorRegister, {
        name,
        priority,
        observe,
        handlerName,
      }) as number;
      localHandlers.set(handlerId, fn);
      let disposed = false;
      return {
        dispose(): void {
          if (disposed || !active) return;
          disposed = true;
          localHandlers.delete(handlerId);
          try {
            callFramework(FrameworkMethod.InterceptorDispose, { handlerId });
          } catch {
            // Ignore when detached.
          }
        },
      };
    };
    const interceptorApi = {
      on: (...args: unknown[]) => register(args, false),
      observe: (...args: unknown[]) => register(args, true),
    };
    globalObj.interceptor = interceptorApi;
    cleanupTasks.push(() => {
      if (globalObj.interceptor === interceptorApi) {
        delete globalObj.interceptor;
      }
    });
  }

  // Public Framework Realm facade: persistent Views ledger.
  const hsrFrameworkApi = intrinsics.ObjectFreeze({
    domain: config.domain,
    views: intrinsics.ObjectFreeze({
      list(options?: Record<string, unknown>) {
        return callFramework(FrameworkMethod.FrameworkViewsList, { options });
      },
      get(viewId: string, options?: Record<string, unknown>) {
        return callFramework(FrameworkMethod.FrameworkViewsGet, {
          viewId,
          options,
        });
      },
      getByDebugRouterSessionId(
        sessionId: number,
        options?: Record<string, unknown>
      ) {
        return callFramework(FrameworkMethod.FrameworkViewsGetBySession, {
          sessionId,
          options,
        });
      },
      count() {
        return callFramework(FrameworkMethod.FrameworkViewsCount);
      },
    }),
    debug: intrinsics.ObjectFreeze({
      scripts: (options?: Record<string, unknown>) =>
        callFramework(FrameworkMethod.FrameworkDebugInspect, {
          kind: 'scripts',
          options,
        }),
      scriptSource: (entryId: number) =>
        callFramework(FrameworkMethod.FrameworkDebugInspect, {
          kind: 'scriptSource',
          entryId,
        }),
      interceptors: (options?: Record<string, unknown>) =>
        callFramework(FrameworkMethod.FrameworkDebugInspect, {
          kind: 'interceptors',
          options,
        }),
      traces: (options?: Record<string, unknown>) =>
        callFramework(FrameworkMethod.FrameworkDebugInspect, {
          kind: 'traces',
          options,
        }),
      setTracing: (enabled: boolean) =>
        callFramework(FrameworkMethod.FrameworkDebugSetTracing, { enabled }),
    }),
  });
  globalObj.hsrFramework = hsrFrameworkApi;
  cleanupTasks.push(() => {
    if (globalObj.hsrFramework === hsrFrameworkApi) {
      delete globalObj.hsrFramework;
    }
  });

  const bridgeMockPromises = (returned: unknown): unknown => {
    if (
      !intrinsics.isPlainObject(returned) ||
      !intrinsics.HasOwn(returned, 'action') ||
      returned.action !== 'mock' ||
      !intrinsics.HasOwn(returned, 'payload')
    ) {
      return returned;
    }
    const payload = returned.payload;
    if (!intrinsics.isPlainObject(payload)) return returned;
    const keys = intrinsics.ObjectKeys(payload);
    let hasCallbacks = false;
    for (let i = 0; i < keys.length; i++) {
      if (keys[i] === 'callbacks') {
        hasCallbacks = true;
        break;
      }
    }
    if (!hasCallbacks) return returned;
    const cbs = payload.callbacks;
    if (!intrinsics.ArrayIsArray(cbs)) return returned;
    let hasPromise = false;
    for (let i = 0; i < cbs.length; i++) {
      if (intrinsics.isPromise(cbs[i])) {
        hasPromise = true;
        break;
      }
    }
    if (!hasPromise) return returned;
    const mapped = new intrinsics.Array(cbs.length);
    for (let i = 0; i < cbs.length; i++) {
      if (intrinsics.isPromise(cbs[i])) {
        const promiseId = nextPromiseId++;
        localPromises.set(promiseId, cbs[i] as Promise<unknown>);
        mapped[i] = { __hsrPromiseId: promiseId };
      } else {
        mapped[i] = cbs[i];
      }
    }
    const nextPayload: Record<string, unknown> = {};
    for (let i = 0; i < keys.length; i++) {
      const k = keys[i];
      nextPayload[k] = k === 'callbacks' ? mapped : payload[k];
    }
    return { action: 'mock', payload: nextPayload };
  };

  const reportNotificationRejection = (result: unknown, kind: number): void => {
    if (!intrinsics.isPromise(result)) return;
    intrinsics.promiseThen(result, undefined, (reason) => {
      if (!active) return;
      let message = 'Interceptor notification rejected';
      try {
        message = intrinsics.String(reason) || message;
      } catch {
        // Keep fallback for errors that cannot be converted to a string.
      }
      try {
        callFramework(FrameworkMethod.InterceptorReportError, {
          kind,
          message,
        });
      } catch {
        // Ignore when detached.
      }
    });
  };

  port.setHandler((op: string, payload: Record<string, unknown>): unknown => {
    if (!active) return undefined;

    if (op === ToolOp.InterceptorCall) {
      const handlerId =
        typeof payload.handlerId === 'number' ? payload.handlerId : 0;
      const fn = localHandlers.get(handlerId);
      if (!fn) return { action: 'next', payload: {} };
      const kind = typeof payload.kind === 'number' ? payload.kind : 0;
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const viewUrl =
        typeof payload.viewUrl === 'string' ? payload.viewUrl : '';
      const event = (intrinsics.isPlainObject(payload.event)
        ? payload.event
        : {}) as Record<string, unknown>;
      if (hasRequest(kind)) event.request = payload.request;
      intrinsics.ObjectDefineProperty(event, 'viewURL', {
        value: viewUrl,
        enumerable: true,
        writable: false,
        configurable: false,
      });
      const proxy = views && viewId ? views.getProxy(viewId) : null;
      if (payload.observe) {
        // Never serialize an observer's return value or arm a pending decision.
        reportNotificationRejection(fn(event, proxy), kind);
        return undefined;
      }
      const returned = fn(event, getChain(kind), proxy);
      if (
        kind === InterceptKind.JsbCallback &&
        intrinsics.isPromise(returned)
      ) {
        const promiseId = nextPromiseId++;
        localPromises.set(promiseId, returned);
        return { __hsrAsyncCallback: promiseId };
      }
      if (intrinsics.isPromise(returned)) {
        return { __hsrInvalid: true };
      }
      if (kind === InterceptKind.JsbCall) {
        return bridgeMockPromises(returned);
      }
      return returned;
    }

    if (op === ToolOp.InterceptorViewCreated) {
      const handlerId =
        typeof payload.handlerId === 'number' ? payload.handlerId : 0;
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation =
        typeof payload.generation === 'number' && payload.generation > 0
          ? payload.generation
          : undefined;
      const fn = localHandlers.get(handlerId);
      if (!fn || !views || !viewId) return undefined;
      const proxy = views.getProxy(viewId, generation);
      if (!proxy) return undefined;
      reportNotificationRejection(fn(proxy), InterceptKind.ViewCreated);
      return undefined;
    }

    if (op === ToolOp.InterceptorArmPromise) {
      const pendingId =
        typeof payload.pendingId === 'number' ? payload.pendingId : 0;
      const promiseIds = intrinsics.ArrayIsArray(payload.promiseIds)
        ? (payload.promiseIds as number[])
        : [];
      for (let i = 0; i < promiseIds.length; i++) {
        const promiseId = promiseIds[i];
        const promise = localPromises.get(promiseId);
        localPromises.delete(promiseId);
        if (!promise) {
          try {
            callFramework(FrameworkMethod.InterceptorSettlePromise, {
              pendingId,
              promiseId,
              ok: false,
            });
          } catch {
            // Ignore when detached.
          }
          continue;
        }
        const onFulfilled = (value: unknown): void => {
          if (!active) return;
          if (intrinsics.isPromise(value)) {
            try {
              callFramework(FrameworkMethod.InterceptorSettlePromise, {
                pendingId,
                promiseId,
                ok: true,
                invalid: true,
              });
            } catch {
              // Ignore when detached.
            }
            return;
          }
          try {
            callFramework(FrameworkMethod.InterceptorSettlePromise, {
              pendingId,
              promiseId,
              ok: true,
              value,
            });
          } catch {
            try {
              callFramework(FrameworkMethod.InterceptorSettlePromise, {
                pendingId,
                promiseId,
                ok: true,
                invalid: true,
              });
            } catch {
              // Ignore when detached.
            }
          }
        };
        const onRejected = (reason?: unknown): void => {
          if (!active) return;
          let error = '';
          try {
            error =
              reason instanceof intrinsics.Error && reason.message
                ? intrinsics.String(reason.message)
                : reason !== undefined
                ? intrinsics.String(reason)
                : '';
          } catch {
            // Keep fallback.
          }
          try {
            callFramework(FrameworkMethod.InterceptorSettlePromise, {
              pendingId,
              promiseId,
              ok: false,
              error,
            });
          } catch {
            // Ignore when detached.
          }
        };
        try {
          intrinsics.promiseThen(promise, onFulfilled, onRejected);
        } catch {
          onRejected();
        }
      }
      return undefined;
    }

    if (op === ToolOp.InterceptorDropPromises) {
      const promiseIds = intrinsics.ArrayIsArray(payload.promiseIds)
        ? (payload.promiseIds as number[])
        : [];
      for (let i = 0; i < promiseIds.length; i++) {
        localPromises.delete(promiseIds[i]);
      }
      return undefined;
    }

    if (op === ToolOp.ViewLifecycle || op === ToolOp.ViewDestroyed) {
      if (views) views.handleEvent(op, payload);
      return undefined;
    }

    if (op === ToolOp.HostScriptNativeModulesEvent) {
      if (typeof payload.payloadJson === 'string') {
        hostScriptNativeModules.handleEvent(payload.payloadJson);
      }
      return undefined;
    }

    if (op === ToolOp.TimerFire) {
      const timerId = typeof payload.timerId === 'number' ? payload.timerId : 0;
      const cb = localTimers.get(timerId);
      localTimers.delete(timerId);
      if (cb) cb();
      return undefined;
    }

    if (op === ToolOp.AsyncResolve) {
      const cbId = typeof payload.cbId === 'number' ? payload.cbId : 0;
      const cb = localAsyncCallbacks.get(cbId);
      localAsyncCallbacks.delete(cbId);
      if (cb) {
        const err = typeof payload.error === 'string' ? payload.error : null;
        cb(err, payload.result);
      }
      return undefined;
    }

    return undefined;
  });

  return {
    teardown() {
      if (!active) return;
      active = false;
      port.setHandler(null);
      localHandlers.clear();
      localTimers.clear();
      localPromises.clear();
      localAsyncCallbacks.forEach((cb) => {
        try {
          cb(ErrorCode.InvalidState);
        } catch {
          // Ignore errors during teardown.
        }
      });
      localAsyncCallbacks.clear();
      for (let i = cleanupTasks.length - 1; i >= 0; i--) {
        cleanupTasks[i]();
      }
    },
  };
}
