// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics, SafeMap } from './intrinsics.js';
import { ErrorCode, MAX_TIMER_DELAY_MS } from './protocol.js';

export interface HostScriptNativeModuleCallOptions {
  binary?: ArrayBuffer;
}

export interface HostScriptNativeModuleWaitOptions {
  timeoutMs?: number;
  filter?: (payload: unknown, eventName: string) => boolean;
}

export interface HostScriptNativeModuleSubscription {
  dispose(): void;
}

export interface HostScriptNativeModuleProxy {
  readonly name: string;
  call(
    method: string,
    params?: unknown,
    options?: HostScriptNativeModuleCallOptions
  ): Promise<unknown>;
  callSync(method: string, params?: unknown): unknown;
  on(
    eventName: string,
    listener: (payload: unknown, eventName: string, moduleName: string) => void
  ): HostScriptNativeModuleSubscription;
  waitForEvent(
    eventName: string,
    options?: HostScriptNativeModuleWaitOptions
  ): Promise<unknown>;
}

export interface HostScriptNativeModulesController {
  handleEvent: (payloadJson: string) => void;
  teardown: () => void;
}

export interface HostScriptNativeModuleBackend {
  list(): string[];
  has(moduleName: string): boolean;
  callSync(paramsJson: string): string;
  call(
    moduleName: string,
    method: string,
    paramsJson: string,
    binary: ArrayBuffer | undefined,
    callback: (error: string | null, result?: unknown) => void
  ): void;
  setListening(listening: boolean): void;
  setTimer(delayMs: number, callback: () => void): number;
  clearTimer(timerId: number): void;
  reportError(err: unknown): void;
}

interface ListenerRegistration {
  callback: Function;
}

interface ModuleListeners {
  events: SafeMap<string, ListenerRegistration[]>;
  count: number;
}

export function installHostScriptNativeModulesWithBackend(
  backend: HostScriptNativeModuleBackend,
  intrinsics: Intrinsics
): HostScriptNativeModulesController {
  let active = true;
  let totalListeners = 0;

  const knownErrorCodes = intrinsics.createSafeSet<string>();
  knownErrorCodes.add(ErrorCode.InvalidArgument);
  knownErrorCodes.add(ErrorCode.InvalidState);
  knownErrorCodes.add(ErrorCode.UnsupportedCommand);
  knownErrorCodes.add(ErrorCode.PlatformError);
  knownErrorCodes.add(ErrorCode.Timeout);

  const parsePlatformError = (
    raw: string
  ): { code: string; message: string } => {
    let colonIdx = -1;
    for (let i = 0; i < raw.length; i++) {
      if (raw[i] === ':') {
        colonIdx = i;
        break;
      }
    }
    if (colonIdx > 0) {
      let prefix = '';
      for (let i = 0; i < colonIdx; i++) prefix += raw[i];
      if (knownErrorCodes.has(prefix)) {
        let start = colonIdx + 1;
        while (start < raw.length && raw[start] === ' ') start++;
        let rest = '';
        for (let i = start; i < raw.length; i++) rest += raw[i];
        return { code: prefix, message: rest || prefix };
      }
    }
    if (knownErrorCodes.has(raw)) {
      return { code: raw, message: raw };
    }
    return {
      code: ErrorCode.PlatformError,
      message: raw || intrinsics.String(ErrorCode.PlatformError),
    };
  };

  const listenersByModule = intrinsics.createSafeMap<string, ModuleListeners>();
  const pendingWaiters = intrinsics.createSafeSet<() => void>();

  function throwArg(message: string): never {
    throw intrinsics.makeError(ErrorCode.InvalidArgument, message, true);
  }

  function throwState(message: string): never {
    throw intrinsics.makeError(ErrorCode.InvalidState, message, false);
  }

  const requireNonEmptyString = (val: unknown, label: string): string => {
    if (typeof val !== 'string' || val.length === 0) {
      throwArg(label + ' must be a non-empty string');
    }
    return val;
  };

  const encodeCallParams = (
    moduleName: string,
    method: string,
    params: unknown
  ): string => {
    const envelope: Record<string, unknown> = {
      module: moduleName,
      method,
    };
    if (params !== undefined) {
      envelope.params = params;
    }
    try {
      const encoded = intrinsics.JSONStringify(envelope);
      if (typeof encoded !== 'string') {
        throwArg('Native module params must be JSON-serializable');
      }
      return encoded;
    } catch (err) {
      if (err instanceof intrinsics.TypeError) throw err;
      throwArg('Native module params must be JSON-serializable');
    }
  };

  const parseBinaryOption = (
    options: unknown
  ): { ok: true; binary?: ArrayBuffer } | { ok: false; message: string } => {
    if (options === undefined) return { ok: true };
    if (!intrinsics.isPlainObject(options)) {
      return { ok: false, message: 'Call options must be a plain object' };
    }
    const binary = options.binary;
    if (binary === undefined) return { ok: true };
    const len = intrinsics.getArrayBufferByteLength(binary);
    if (len === null || len < 0 || len > 0x7fffffff) {
      return { ok: false, message: 'options.binary must be an ArrayBuffer' };
    }
    return { ok: true, binary: binary as ArrayBuffer };
  };

  const addListener = (
    moduleName: string,
    eventName: string,
    listener: Function
  ): HostScriptNativeModuleSubscription => {
    if (!active) {
      throwState('Host Script runtime is no longer active');
    }
    let moduleListeners = listenersByModule.get(moduleName);
    if (!moduleListeners) {
      moduleListeners = {
        events: intrinsics.createSafeMap<string, ListenerRegistration[]>(),
        count: 0,
      };
      listenersByModule.set(moduleName, moduleListeners);
    }
    let list = moduleListeners.events.get(eventName);
    if (!list) {
      list = [];
      moduleListeners.events.set(eventName, list);
    }
    const registration = { callback: listener };
    list.push(registration);
    moduleListeners.count++;
    totalListeners++;
    if (totalListeners === 1) {
      backend.setListening(true);
    }

    let disposed = false;
    return {
      dispose(): void {
        if (disposed || !active) return;
        disposed = true;
        const moduleListeners = listenersByModule.get(moduleName);
        if (!moduleListeners) return;
        const current = moduleListeners.events.get(eventName);
        if (!current) return;
        for (let i = 0; i < current.length; i++) {
          if (current[i] !== registration) continue;
          current.splice(i, 1);
          if (current.length === 0) {
            moduleListeners.events.delete(eventName);
          }
          if (--moduleListeners.count === 0) {
            listenersByModule.delete(moduleName);
          }
          if (--totalListeners === 0) {
            backend.setListening(false);
          }
          return;
        }
      },
    };
  };

  const call = (
    moduleName: unknown,
    method: unknown,
    params?: unknown,
    options?: unknown
  ): Promise<unknown> => {
    return new intrinsics.Promise<unknown>((resolve, reject) => {
      if (!active) {
        reject(
          intrinsics.makeError(
            ErrorCode.InvalidState,
            'Host Script runtime is no longer active'
          )
        );
        return;
      }
      let mod: string;
      let meth: string;
      let paramsJson: string;
      try {
        mod = requireNonEmptyString(moduleName, 'moduleName');
        meth = requireNonEmptyString(method, 'method');
        paramsJson = encodeCallParams(mod, meth, params);
      } catch (err) {
        reject(err);
        return;
      }
      const parsedOpts = parseBinaryOption(options);
      if (!parsedOpts.ok) {
        reject(
          intrinsics.makeError(
            ErrorCode.InvalidArgument,
            parsedOpts.message,
            true
          )
        );
        return;
      }
      backend.call(mod, meth, paramsJson, parsedOpts.binary, (error, raw) => {
        if (error !== null && error !== undefined) {
          const parsedErr = parsePlatformError(intrinsics.String(error));
          reject(intrinsics.makeError(parsedErr.code, parsedErr.message));
          return;
        }
        if (!intrinsics.isPlainObject(raw)) {
          resolve(raw);
          return;
        }
        const resultJson =
          typeof raw.resultJson === 'string' ? raw.resultJson : '';
        const hasBinary =
          intrinsics.getArrayBufferByteLength(raw.binary) !== null;
        if (!resultJson) {
          resolve(hasBinary ? raw.binary : undefined);
          return;
        }
        let decoded: unknown;
        try {
          decoded = intrinsics.JSONParse(resultJson);
        } catch {
          reject(
            intrinsics.makeError(
              ErrorCode.PlatformError,
              'Native module returned invalid JSON result'
            )
          );
          return;
        }
        if (hasBinary) {
          resolve({ data: decoded, binary: raw.binary });
        } else {
          resolve(decoded);
        }
      });
    });
  };

  const callSync = (
    moduleName: unknown,
    method: unknown,
    params?: unknown
  ): unknown => {
    if (!active) {
      throwState('Host Script runtime is no longer active');
    }
    const mod = requireNonEmptyString(moduleName, 'moduleName');
    const meth = requireNonEmptyString(method, 'method');
    const paramsJson = encodeCallParams(mod, meth, params);
    const resultJson = backend.callSync(paramsJson);
    let response: unknown;
    try {
      response = intrinsics.JSONParse(resultJson);
    } catch {
      throw intrinsics.makeError(
        ErrorCode.PlatformError,
        'Native module returned invalid JSON result'
      );
    }
    if (!intrinsics.isPlainObject(response)) {
      return response;
    }
    if (response.ok === false) {
      const code =
        typeof response.code === 'string' && response.code
          ? response.code
          : ErrorCode.PlatformError;
      const message =
        typeof response.message === 'string' && response.message
          ? response.message
          : code;
      throw intrinsics.makeError(code, message);
    }
    return response.result;
  };

  const on = (
    moduleName: unknown,
    eventName: unknown,
    listener: unknown
  ): HostScriptNativeModuleSubscription => {
    const mod = requireNonEmptyString(moduleName, 'moduleName');
    const evt = requireNonEmptyString(eventName, 'eventName');
    if (typeof listener !== 'function') {
      throwArg('listener must be a function');
    }
    return addListener(mod, evt, listener as Function);
  };

  const waitForEvent = (
    moduleName: unknown,
    eventName: unknown,
    options?: unknown
  ): Promise<unknown> => {
    return new intrinsics.Promise<unknown>((resolve, reject) => {
      if (!active) {
        reject(
          intrinsics.makeError(
            ErrorCode.InvalidState,
            'Host Script runtime is no longer active'
          )
        );
        return;
      }
      let mod: string;
      let evt: string;
      try {
        mod = requireNonEmptyString(moduleName, 'moduleName');
        evt = requireNonEmptyString(eventName, 'eventName');
      } catch (err) {
        reject(err);
        return;
      }

      let timeoutMs: number | undefined;
      let filter:
        | ((payload: unknown, matchedEvent: string) => boolean)
        | null = null;
      if (options !== undefined) {
        if (!intrinsics.isPlainObject(options)) {
          reject(
            intrinsics.makeError(
              ErrorCode.InvalidArgument,
              'waitForEvent options must be a plain object',
              true
            )
          );
          return;
        }
        const delay = options.timeoutMs;
        if (delay !== undefined) {
          if (
            typeof delay !== 'number' ||
            !intrinsics.NumberIsFinite(delay) ||
            delay < 0 ||
            delay > MAX_TIMER_DELAY_MS
          ) {
            reject(
              intrinsics.makeError(
                ErrorCode.InvalidArgument,
                'timeoutMs must be between 0 and ' + MAX_TIMER_DELAY_MS,
                true
              )
            );
            return;
          }
          timeoutMs = delay;
        }
        const predicate = options.filter;
        if (predicate !== undefined) {
          if (typeof predicate !== 'function') {
            reject(
              intrinsics.makeError(
                ErrorCode.InvalidArgument,
                'filter must be a function',
                true
              )
            );
            return;
          }
          filter = predicate as (
            payload: unknown,
            matchedEvent: string
          ) => boolean;
        }
      }

      let settled = false;
      let timerId = 0;
      let sub: HostScriptNativeModuleSubscription | null = null;

      const cancelOnTeardown = (): void => {
        if (settled) return;
        settled = true;
        timerId = 0;
        sub = null;
        reject(
          intrinsics.makeError(
            ErrorCode.InvalidState,
            'Host Script runtime is no longer active'
          )
        );
      };

      const finish = (): void => {
        pendingWaiters.delete(cancelOnTeardown);
        if (timerId !== 0) {
          backend.clearTimer(timerId);
          timerId = 0;
        }
        if (sub) {
          sub.dispose();
          sub = null;
        }
      };

      sub = addListener(
        mod,
        evt,
        (payload: unknown, matchedEvent: string): void => {
          if (settled) return;
          if (filter) {
            let matched = false;
            try {
              matched = Boolean(
                intrinsics.callFn(filter, undefined, payload, matchedEvent)
              );
            } catch (err) {
              settled = true;
              finish();
              reject(err);
              return;
            }
            if (!matched) return;
          }
          settled = true;
          finish();
          resolve(payload);
        }
      );

      pendingWaiters.add(cancelOnTeardown);

      if (timeoutMs !== undefined) {
        timerId = backend.setTimer(timeoutMs, () => {
          if (settled) return;
          settled = true;
          timerId = 0;
          finish();
          reject(
            intrinsics.makeError(
              ErrorCode.Timeout,
              'Timed out waiting for native module event ' + mod + '.' + evt
            )
          );
        });
      }
    });
  };

  const get = (moduleName: unknown): HostScriptNativeModuleProxy => {
    const mod = requireNonEmptyString(moduleName, 'moduleName');
    return intrinsics.ObjectFreeze({
      name: mod,
      call(
        method: string,
        params?: unknown,
        options?: HostScriptNativeModuleCallOptions
      ): Promise<unknown> {
        return call(mod, method, params, options);
      },
      callSync(method: string, params?: unknown): unknown {
        return callSync(mod, method, params);
      },
      on(
        eventName: string,
        listener: (
          payload: unknown,
          eventName: string,
          moduleName: string
        ) => void
      ): HostScriptNativeModuleSubscription {
        return on(mod, eventName, listener);
      },
      waitForEvent(
        eventName: string,
        options?: HostScriptNativeModuleWaitOptions
      ): Promise<unknown> {
        return waitForEvent(mod, eventName, options);
      },
    });
  };

  const api = intrinsics.ObjectFreeze({
    list(): string[] {
      if (!active) return [];
      return backend.list();
    },
    has(moduleName: unknown): boolean {
      const mod = requireNonEmptyString(moduleName, 'moduleName');
      if (!active) return false;
      return backend.has(mod);
    },
    call,
    callSync,
    on,
    waitForEvent,
    get,
  });

  const snapshot = (
    list: ListenerRegistration[] | undefined
  ): ListenerRegistration[] | undefined => list && intrinsics.ArraySlice(list);

  const dispatchBucket = (
    listeners: ListenerRegistration[] | undefined,
    payload: unknown,
    eventName: string,
    moduleName: string
  ): void => {
    if (!listeners) return;
    for (let i = 0; i < listeners.length; i++) {
      if (!active) return;
      try {
        intrinsics.callFn(
          listeners[i].callback,
          undefined,
          payload,
          eventName,
          moduleName
        );
      } catch (err) {
        backend.reportError(err);
      }
    }
  };

  const globalObj = globalThis as Record<string, unknown>;
  globalObj.hostScriptNativeModules = api;

  return {
    handleEvent(payloadJson: string): void {
      if (!active) return;
      let data: unknown;
      try {
        data = intrinsics.JSONParse(payloadJson);
      } catch {
        return;
      }
      if (!intrinsics.isPlainObject(data)) return;
      const mod = typeof data.module === 'string' ? data.module : '';
      const evt = typeof data.event === 'string' ? data.event : '';
      if (!mod || !evt) return;
      const payload = data.payload;
      const modMap = listenersByModule.get(mod)?.events;
      const anyModMap =
        mod !== '*' ? listenersByModule.get('*')?.events : undefined;
      const exact = snapshot(modMap?.get(evt));
      const anyEvent = evt !== '*' ? snapshot(modMap?.get('*')) : undefined;
      const anyModule = snapshot(anyModMap?.get(evt));
      const anyModuleAnyEvent =
        evt !== '*' ? snapshot(anyModMap?.get('*')) : undefined;
      dispatchBucket(exact, payload, evt, mod);
      dispatchBucket(anyEvent, payload, evt, mod);
      dispatchBucket(anyModule, payload, evt, mod);
      dispatchBucket(anyModuleAnyEvent, payload, evt, mod);
    },
    teardown(): void {
      active = false;
      totalListeners = 0;
      listenersByModule.clear();
      const waiters: (() => void)[] = [];
      pendingWaiters.forEach((cancel) => waiters.push(cancel));
      pendingWaiters.clear();
      for (let i = 0; i < waiters.length; i++) {
        try {
          waiters[i]();
        } catch {
          // Ignore errors during teardown.
        }
      }
      if (globalObj.hostScriptNativeModules === api) {
        delete globalObj.hostScriptNativeModules;
      }
    },
  };
}
