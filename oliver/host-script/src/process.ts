// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type {
  HostScriptInterceptor,
  HostScriptThreadBindings,
  HostScriptThreadRunner,
} from './process-types.js';
import type {
  HostScriptError,
  HostScriptErrorCode,
  HsrFramework,
  HsrFrameworkDebug,
  HsrFrameworkViewGetOptions,
  HsrFrameworkViewListOptions,
  HsrFrameworkViews,
  LynxViews,
} from './types.js';

// Resolve capabilities on invocation: importing the package does not require a
// process runtime and does not retain an old runtime's bindings.
const globals = globalThis as typeof globalThis & {
  interceptor?: HostScriptInterceptor;
  lynxViews?: LynxViews;
  hsrFramework?: HsrFramework;
  __hostScriptThread?: HostScriptThreadBindings;
};

function hostScriptError(
  code: HostScriptErrorCode,
  message: string
): HostScriptError {
  return Object.defineProperty(new Error(message), 'code', {
    value: code,
    enumerable: true,
  }) as HostScriptError;
}

function nativeInterceptor(
  method: keyof HostScriptInterceptor
): HostScriptInterceptor {
  const api = globals.interceptor;
  if (!api || typeof api[method] !== 'function') {
    throw hostScriptError(
      'UNSUPPORTED',
      'Host Script interceptor is unavailable'
    );
  }
  return api;
}

export const interceptor = /* @__PURE__ */ Object.freeze<HostScriptInterceptor>(
  {
    on(event, handler, ...options) {
      return nativeInterceptor('on').on(event, handler, ...options);
    },
    observe(event, observer, ...options) {
      return nativeInterceptor('observe').observe(event, observer, ...options);
    },
  }
);

function nativeLynxViews(): LynxViews {
  const api = globals.lynxViews;
  if (
    !api ||
    typeof api.list !== 'function' ||
    typeof api.get !== 'function' ||
    typeof api.getByDebugRouterSessionId !== 'function'
  ) {
    throw hostScriptError(
      'UNSUPPORTED',
      'Host Script lynxViews is unavailable'
    );
  }
  return api;
}

export const lynxViews = /* @__PURE__ */ Object.freeze<LynxViews>({
  list() {
    return nativeLynxViews().list();
  },
  get(viewId) {
    return nativeLynxViews().get(viewId);
  },
  getByDebugRouterSessionId(debugRouterSessionId) {
    return nativeLynxViews().getByDebugRouterSessionId(debugRouterSessionId);
  },
});

function nativeHsrFramework(): HsrFramework {
  const api = globals.hsrFramework;
  if (!api || !api.views) {
    throw hostScriptError(
      'UNSUPPORTED',
      'Host Script hsrFramework is unavailable'
    );
  }
  return api;
}

function nativeHsrFrameworkDebug<K extends keyof HsrFrameworkDebug>(
  method: K
): HsrFrameworkDebug {
  const api = nativeHsrFramework().debug;
  if (!api || typeof api[method] !== 'function') {
    throw hostScriptError(
      'UNSUPPORTED',
      `Host Script hsrFramework.debug.${method} is unavailable`
    );
  }
  return api;
}

export const hsrFramework = /* @__PURE__ */ Object.freeze<HsrFramework>({
  get domain() {
    return nativeHsrFramework().domain;
  },
  views: /* @__PURE__ */ Object.freeze({
    list(options?: HsrFrameworkViewListOptions) {
      return nativeHsrFramework().views.list(options);
    },
    get(viewId: string, options?: HsrFrameworkViewGetOptions) {
      return nativeHsrFramework().views.get(viewId, options);
    },
    getByDebugRouterSessionId(
      debugRouterSessionId: number,
      options?: HsrFrameworkViewGetOptions
    ) {
      return nativeHsrFramework().views.getByDebugRouterSessionId(
        debugRouterSessionId,
        options
      );
    },
    count() {
      return nativeHsrFramework().views.count();
    },
  } as HsrFrameworkViews),
  debug: /* @__PURE__ */ Object.freeze({
    scripts: (options) => nativeHsrFrameworkDebug('scripts').scripts(options),
    scriptSource: (entryId) =>
      nativeHsrFrameworkDebug('scriptSource').scriptSource(entryId),
    interceptors: (options) =>
      nativeHsrFrameworkDebug('interceptors').interceptors(options),
    traces: (options) => {
      const result = nativeHsrFrameworkDebug('traces').traces(options);
      if (
        !result ||
        typeof result !== 'object' ||
        typeof result.tracing !== 'boolean' ||
        typeof result.cursor !== 'number' ||
        typeof result.hasMore !== 'boolean' ||
        typeof result.missed !== 'boolean'
      ) {
        throw hostScriptError(
          'UNSUPPORTED',
          'Host Script hsrFramework.debug.traces cursor/tracing API is unavailable'
        );
      }
      return result;
    },
    setTracing: (enabled) =>
      nativeHsrFrameworkDebug('setTracing').setTracing(enabled),
  } as HsrFrameworkDebug),
});

function threadRunner(
  method: 'runOnMainThread' | 'runOnBackgroundThread' | 'runOnUIThread'
): HostScriptThreadRunner {
  // Keep invocation synchronous so same-context functions keep native timing.
  // Admission errors, including an absent runtime, reject the returned Promise.
  return ((task: string | (() => unknown), sourceURL?: string) => {
    try {
      const bridge = globals.__hostScriptThread;
      if (!bridge || typeof bridge[method] !== 'function') {
        throw hostScriptError(
          'UNSUPPORTED',
          'Host Script thread API is unavailable'
        );
      }
      // The overloads describe callers; native validates the actual task kind.
      const run = bridge[method] as (
        task: string | (() => unknown),
        sourceURL?: string
      ) => Promise<unknown>;
      return run.call(bridge, task, sourceURL);
    } catch (error) {
      // Native throws only when it cannot create a Promise, for example after
      // its runtime was detached; give those failures the documented code.
      if (
        error instanceof Error &&
        typeof (error as { code?: unknown }).code === 'string'
      ) {
        return Promise.reject(error);
      }
      const failure = hostScriptError(
        'INVALID_STATE',
        error instanceof Error ? error.message : String(error)
      );
      return Promise.reject(
        Object.defineProperty(failure, 'cause', { value: error })
      );
    }
  }) as HostScriptThreadRunner;
}

/** Runs in the process MTS context, not Android's UI thread. */
export const runOnMainThread = /* @__PURE__ */ threadRunner('runOnMainThread');
export const runOnBackgroundThread = /* @__PURE__ */ threadRunner(
  'runOnBackgroundThread'
);
export const runOnUIThread = /* @__PURE__ */ threadRunner('runOnUIThread');
