// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics, SafeMap } from './intrinsics.js';
import { ErrorCode, ToolOp } from './protocol.js';

export interface LynxViewProxy {
  readonly viewId: string;
  readonly debugRouterSessionId: number | null;
  readonly url: string;
  readonly available: boolean;
  loadURL(url: string, options?: Record<string, unknown>): boolean;
  loadTemplate(options: Record<string, unknown>): boolean;
  loadSSR(options: Record<string, unknown>): boolean;
  hydrateSSR(options: Record<string, unknown>): boolean;
  updateMetaData(meta: Record<string, unknown>): boolean;
  reloadTemplate(options?: Record<string, unknown>): boolean;
  sendGlobalEvent(name: string, ...params: unknown[]): boolean;
  updateViewport(options: Record<string, unknown>): boolean;
  on(event: string, listener: Function): LynxViewProxy;
  off(event: string, listener: Function): LynxViewProxy;
}

export interface LynxViewsController {
  getProxy: (viewId: string, generation?: number) => LynxViewProxy | null;
  handleEvent: (type: string, payload: Record<string, unknown>) => void;
  teardown: () => void;
}

export interface ViewBackend {
  listViewIds(): string[];
  getGeneration(viewId: string): number;
  isAvailable(viewId: string, generation: number): boolean;
  queryUrl(viewId: string, generation: number): string;
  querySessionId(viewId: string, generation: number): number | null;
  findBySessionId(sessionId: number): string | null;
  dispatchCommand(
    viewId: string,
    generation: number,
    op: string,
    paramsJson: string,
    binary?: ArrayBuffer
  ): boolean;
  reportError(err: unknown): void;
  onProxyCreated?(viewId: string, generation: number): void;
  onListenerChanged?(
    viewId: string,
    generation: number,
    hasListeners: boolean
  ): void;
}

export function isCanonicalViewId(val: string): boolean {
  if (val.length === 0) return false;
  if (val.length > 1 && val[0] === '0') return false;
  for (let i = 0; i < val.length; i++) {
    const ch = val[i];
    if (ch < '0' || ch > '9') return false;
  }
  return true;
}

export function parseSessionId(
  raw: unknown,
  intrinsics: Intrinsics
): number | null {
  if (typeof raw !== 'string' || !raw) return null;
  try {
    const decoded = intrinsics.JSONParse(raw);
    return typeof decoded === 'number' &&
      intrinsics.NumberIsFinite(decoded) &&
      intrinsics.MathFloor(decoded) === decoded &&
      decoded > 0
      ? decoded
      : null;
  } catch {
    return null;
  }
}

export function parseJsonString(raw: unknown, intrinsics: Intrinsics): string {
  if (typeof raw !== 'string' || !raw) return '';
  try {
    const decoded = intrinsics.JSONParse(raw);
    return typeof decoded === 'string' ? decoded : '';
  } catch {
    return '';
  }
}

export function createLynxViewsWithBackend(
  backend: ViewBackend,
  intrinsics: Intrinsics
): LynxViewsController {
  const knownEvents = intrinsics.createSafeSet<string>();
  knownEvents.add('loadSuccess');
  knownEvents.add('firstScreen');
  knownEvents.add('pageUpdate');
  knownEvents.add('dataUpdated');
  knownEvents.add('error');
  knownEvents.add('destroyed');
  interface ViewEntry {
    viewId: string;
    generation: number;
    proxy: LynxViewProxy;
    listeners: SafeMap<string, Function[]>;
  }

  let active = true;
  const views = intrinsics.createSafeMap<string, ViewEntry>();
  const bindingKey = (viewId: string, generation: number): string =>
    viewId + '#' + generation;

  function throwArg(message: string): never {
    throw intrinsics.makeError(ErrorCode.InvalidArgument, message, true);
  }

  function throwState(message: string): never {
    throw intrinsics.makeError(ErrorCode.InvalidState, message, false);
  }

  const isRecord = (val: unknown): val is Record<string, unknown> => {
    return (
      val !== null && typeof val === 'object' && !intrinsics.ArrayIsArray(val)
    );
  };

  const serializeData = (val: unknown, isArray: boolean): string | null => {
    if (val === undefined && !isArray) return '';
    if (isArray ? !intrinsics.ArrayIsArray(val) : !isRecord(val)) return null;
    try {
      const encoded = intrinsics.JSONStringify(val);
      return typeof encoded === 'string' ? encoded : null;
    } catch {
      return null;
    }
  };

  const dataError = (): never =>
    throwArg('Page data must be a JSON-serializable object');

  const readNonEmptyString = (val: unknown): string => {
    return typeof val === 'string' ? val : '';
  };

  const readNonEmptyBytes = (val: unknown): ArrayBuffer | null => {
    const len = intrinsics.getArrayBufferByteLength(val);
    if (len === null || len === 0 || len > 0x7fffffff) return null;
    return val as ArrayBuffer;
  };

  const readMeasureSpec = (val: unknown): number | null => {
    if (typeof val !== 'number') return null;
    if (
      !intrinsics.NumberIsFinite(val) ||
      intrinsics.MathFloor(val) !== val ||
      val < -2147483648 ||
      val > 2147483647
    ) {
      return null;
    }
    const spec = val | 0;
    if (spec >>> 30 === 3) return null;
    return spec;
  };

  const readOptions = (
    args: unknown[],
    index: number
  ): Record<string, unknown> | null => {
    if (index >= args.length || args[index] === undefined) return {};
    if (!isRecord(args[index])) return null;
    return args[index] as Record<string, unknown>;
  };

  const dispatchViewCommand = (
    viewId: string,
    generation: number,
    op: string,
    params: Record<string, unknown>,
    binary?: ArrayBuffer
  ): boolean => {
    if (!active) return false;
    return backend.dispatchCommand(
      viewId,
      generation,
      op,
      intrinsics.JSONStringify(params),
      binary
    );
  };

  const countListeners = (entry: ViewEntry): number => {
    let total = 0;
    entry.listeners.forEach((list) => {
      total += list.length;
    });
    return total;
  };

  const createProxy = (viewId: string, generation: number): LynxViewProxy => {
    const key = bindingKey(viewId, generation);
    const loadSsr = (args: unknown[], hydrate: boolean): boolean => {
      if (args.length !== 1 || !isRecord(args[0])) {
        throwArg(
          hydrate
            ? 'hydrateSSR expects non-empty data and URL'
            : 'loadSSR expects non-empty data and URL'
        );
      }
      const options = args[0] as Record<string, unknown>;
      const bytes = readNonEmptyBytes(options.data);
      const url = readNonEmptyString(options.url);
      if (!bytes || !url) {
        throwArg(
          hydrate
            ? 'hydrateSSR expects non-empty data and URL'
            : 'loadSSR expects non-empty data and URL'
        );
      }
      const initialDataJson = serializeData(options.initialData, false);
      if (initialDataJson === null) dataError();
      const params: Record<string, unknown> = { url };
      if (initialDataJson) params.initialData = initialDataJson;
      return dispatchViewCommand(
        viewId,
        generation,
        hydrate ? 'hydrateSSR' : 'loadSSR',
        params,
        bytes
      );
    };

    const proxy: Record<string, unknown> = {
      viewId,
      loadURL(...args: unknown[]): boolean {
        const url = args.length >= 1 ? readNonEmptyString(args[0]) : '';
        const options = args.length <= 2 ? readOptions(args, 1) : null;
        if (args.length < 1 || args.length > 2 || !url || !options) {
          throwArg('loadURL expects a non-empty URL and optional options');
        }
        const dataJson = serializeData(options.data, false);
        const propsJson = serializeData(options.globalProps, false);
        if (dataJson === null || propsJson === null) dataError();
        const params: Record<string, unknown> = { url, hasTemplate: false };
        if (dataJson) params.initialData = dataJson;
        if (propsJson) params.globalProps = propsJson;
        return dispatchViewCommand(viewId, generation, 'loadTemplate', params);
      },
      loadTemplate(...args: unknown[]): boolean {
        if (args.length !== 1 || !isRecord(args[0])) {
          throwArg(
            'loadTemplate expects a non-empty template ArrayBuffer and URL'
          );
        }
        const options = args[0] as Record<string, unknown>;
        const bytes = readNonEmptyBytes(options.template);
        const url = readNonEmptyString(options.url);
        if (!bytes || !url) {
          throwArg(
            'loadTemplate expects a non-empty template ArrayBuffer and URL'
          );
        }
        const processor = options.processor;
        const readOnly = options.readOnly;
        if (
          (processor !== undefined && typeof processor !== 'string') ||
          (readOnly !== undefined && typeof readOnly !== 'boolean')
        ) {
          throwArg('processor must be a string and readOnly a boolean');
        }
        const dataJson = serializeData(options.initialData, false);
        const propsJson = serializeData(options.globalProps, false);
        if (dataJson === null || propsJson === null) dataError();
        const params: Record<string, unknown> = {
          url,
          hasTemplate: true,
          readOnly: readOnly === true,
        };
        if (typeof processor === 'string' && processor)
          params.processor = processor;
        if (dataJson) params.initialData = dataJson;
        if (propsJson) params.globalProps = propsJson;
        return dispatchViewCommand(
          viewId,
          generation,
          'loadTemplate',
          params,
          bytes
        );
      },
      loadSSR(...args: unknown[]): boolean {
        return loadSsr(args, false);
      },
      hydrateSSR(...args: unknown[]): boolean {
        return loadSsr(args, true);
      },
      updateMetaData(...args: unknown[]): boolean {
        if (args.length !== 1 || !isRecord(args[0])) {
          throwArg('Provide updateData or globalProps');
        }
        const meta = args[0] as Record<string, unknown>;
        const hasData = meta.updateData !== undefined;
        const hasGlobalProps = meta.globalProps !== undefined;
        if (!hasData && !hasGlobalProps) {
          throwArg('Provide updateData or globalProps');
        }
        const dataJson = serializeData(meta.updateData, false);
        const propsJson = serializeData(meta.globalProps, false);
        if (dataJson === null || propsJson === null) dataError();
        const params: Record<string, unknown> = { hasData, hasGlobalProps };
        if (hasData) params.updateData = dataJson;
        if (hasGlobalProps) params.globalProps = propsJson;
        return dispatchViewCommand(
          viewId,
          generation,
          'updateMetaData',
          params
        );
      },
      reloadTemplate(...args: unknown[]): boolean {
        const options = args.length <= 1 ? readOptions(args, 0) : null;
        if (args.length > 1 || !options) {
          throwArg('reloadTemplate expects optional options');
        }
        const dataJson = serializeData(options.data, false);
        const propsJson = serializeData(options.globalProps, false);
        if (dataJson === null || propsJson === null) dataError();
        const params: Record<string, unknown> = { data: dataJson || '{}' };
        if (propsJson) params.globalProps = propsJson;
        return dispatchViewCommand(
          viewId,
          generation,
          'reloadTemplate',
          params
        );
      },
      sendGlobalEvent(...args: unknown[]): boolean {
        const name = args.length >= 1 ? readNonEmptyString(args[0]) : '';
        if (args.length < 1 || !name) {
          throwArg('sendGlobalEvent expects a non-empty event name');
        }
        const rawParams: unknown[] = [];
        for (let i = 1; i < args.length; i++) {
          rawParams.push(args[i]);
        }
        const paramsJson = serializeData(rawParams, true);
        if (paramsJson === null) {
          throwArg('Event params must be a JSON-serializable array');
        }
        return dispatchViewCommand(viewId, generation, 'sendGlobalEvent', {
          name,
          params: paramsJson,
        });
      },
      updateViewport(...args: unknown[]): boolean {
        if (args.length !== 1 || !isRecord(args[0])) {
          throwArg(
            'updateViewport expects an object with width and height MeasureSpecs'
          );
        }
        const options = args[0] as Record<string, unknown>;
        const width = readMeasureSpec(options.width);
        const height = readMeasureSpec(options.height);
        const needLayout = options.needLayout;
        if (
          width === null ||
          height === null ||
          (needLayout !== undefined && typeof needLayout !== 'boolean')
        ) {
          throwArg(
            'updateViewport expects valid width and height MeasureSpecs and an optional boolean needLayout'
          );
        }
        return dispatchViewCommand(viewId, generation, 'updateViewport', {
          width,
          height,
          needLayout: needLayout === undefined ? true : needLayout,
        });
      },
      on(...args: unknown[]): unknown {
        if (
          args.length !== 2 ||
          typeof args[0] !== 'string' ||
          typeof args[1] !== 'function'
        ) {
          throwArg('on expects an event name and listener');
        }
        const eventName = args[0] as string;
        if (!knownEvents.has(eventName)) {
          throwArg('Unknown LynxView event');
        }
        const entry = views.get(key);
        if (!active || !entry || !backend.isAvailable(viewId, generation)) {
          throwState('The LynxView is not available');
        }
        const hadListeners = countListeners(entry) > 0;
        let list = entry.listeners.get(eventName);
        if (!list) {
          list = [];
          entry.listeners.set(eventName, list);
        }
        list.push(args[1] as Function);
        if (!hadListeners && backend.onListenerChanged) {
          backend.onListenerChanged(viewId, generation, true);
        }
        return proxy;
      },
      off(...args: unknown[]): unknown {
        if (
          args.length !== 2 ||
          typeof args[0] !== 'string' ||
          typeof args[1] !== 'function'
        ) {
          throwArg('off expects an event name and listener');
        }
        const eventName = args[0] as string;
        if (!knownEvents.has(eventName)) {
          throwArg('Unknown LynxView event');
        }
        if (!active) return proxy;
        const entry = views.get(key);
        if (!entry) return proxy;
        const list = entry.listeners.get(eventName);
        if (!list) return proxy;
        for (let i = list.length - 1; i >= 0; i--) {
          if (list[i] === args[1]) {
            list.splice(i, 1);
            break;
          }
        }
        if (countListeners(entry) === 0 && backend.onListenerChanged) {
          backend.onListenerChanged(viewId, generation, false);
        }
        return proxy;
      },
    };

    intrinsics.ObjectDefineProperty(proxy, 'debugRouterSessionId', {
      enumerable: true,
      get(): number | null {
        return active ? backend.querySessionId(viewId, generation) : null;
      },
    });

    intrinsics.ObjectDefineProperty(proxy, 'url', {
      enumerable: true,
      get(): string {
        return active ? backend.queryUrl(viewId, generation) : '';
      },
    });

    intrinsics.ObjectDefineProperty(proxy, 'available', {
      enumerable: true,
      get(): boolean {
        return active && backend.isAvailable(viewId, generation);
      },
    });

    intrinsics.ObjectFreeze(proxy);
    return (proxy as unknown) as LynxViewProxy;
  };

  const getProxy = (
    viewId: string,
    expectedGeneration?: number
  ): LynxViewProxy | null => {
    if (!active) {
      return null;
    }
    const generation =
      expectedGeneration !== undefined
        ? expectedGeneration > 0 &&
          backend.isAvailable(viewId, expectedGeneration)
          ? expectedGeneration
          : 0
        : backend.getGeneration(viewId);
    if (generation <= 0) {
      return null;
    }
    const key = bindingKey(viewId, generation);
    const existing = views.get(key);
    if (existing) return existing.proxy;
    const proxy = createProxy(viewId, generation);
    views.set(key, {
      viewId,
      generation,
      proxy,
      listeners: intrinsics.createSafeMap(),
    });
    if (backend.onProxyCreated) {
      backend.onProxyCreated(viewId, generation);
    }
    return proxy;
  };

  const emit = (
    key: string,
    name: string,
    code: number,
    message: string
  ): void => {
    const entry = views.get(key);
    if (!entry) return;
    const list = entry.listeners.get(name);
    if (!list || list.length === 0) return;
    const snapshot = intrinsics.ArraySlice(list);
    for (let i = 0; i < snapshot.length; i++) {
      if (!active) return;
      try {
        if (name === 'error') {
          intrinsics.callFn(snapshot[i], entry.proxy, code, message);
        } else {
          intrinsics.callFn(snapshot[i], entry.proxy);
        }
      } catch (err) {
        backend.reportError(err);
      }
    }
  };

  const viewsApi = intrinsics.ObjectFreeze({
    list(): LynxViewProxy[] {
      if (!active) return [];
      const ids = backend.listViewIds();
      const out: LynxViewProxy[] = [];
      for (let i = 0; i < ids.length; i++) {
        const proxy = getProxy(ids[i]);
        if (proxy) out.push(proxy);
      }
      return out;
    },
    get(...args: unknown[]): LynxViewProxy | null {
      if (args.length !== 1 || typeof args[0] !== 'string') {
        throwArg('lynxViews.get expects a viewId string');
      }
      if (!active) return null;
      const viewId = args[0] as string;
      if (!isCanonicalViewId(viewId)) return null;
      return getProxy(viewId);
    },
    getByDebugRouterSessionId(...args: unknown[]): LynxViewProxy | null {
      if (
        args.length !== 1 ||
        typeof args[0] !== 'number' ||
        !intrinsics.NumberIsFinite(args[0]) ||
        intrinsics.MathFloor(args[0]) !== args[0]
      ) {
        throwArg(
          'lynxViews.getByDebugRouterSessionId expects an integer session ID'
        );
      }
      const sessionId = args[0] as number;
      if (!active || sessionId <= 0) return null;
      const viewId = backend.findBySessionId(sessionId);
      return viewId ? getProxy(viewId) : null;
    },
  });

  const globalObj = globalThis as Record<string, unknown>;
  globalObj.lynxViews = viewsApi;

  return {
    getProxy,
    handleEvent(type: string, payload: Record<string, unknown>): void {
      if (!active) return;
      const viewId = typeof payload.viewId === 'string' ? payload.viewId : '';
      const generation =
        typeof payload.generation === 'number' && payload.generation > 0
          ? payload.generation
          : 0;
      if (!viewId || generation <= 0) return;
      const key = bindingKey(viewId, generation);
      if (type === ToolOp.ViewLifecycle) {
        emit(
          key,
          typeof payload.name === 'string' ? payload.name : '',
          typeof payload.code === 'number' ? payload.code : 0,
          typeof payload.message === 'string' ? payload.message : ''
        );
      } else if (type === ToolOp.ViewDestroyed) {
        if (!views.has(key)) return;
        emit(key, 'destroyed', 0, '');
        if (active) views.delete(key);
      }
    },
    teardown(): void {
      active = false;
      views.clear();
      if (globalObj.lynxViews === viewsApi) {
        delete globalObj.lynxViews;
      }
    },
  };
}
