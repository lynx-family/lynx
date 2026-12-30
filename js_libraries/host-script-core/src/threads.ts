// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics } from './intrinsics.js';
import { ErrorCode, MAX_TIMER_DELAY_MS } from './protocol.js';
import type { HostScriptDomain } from './protocol.js';

const INVOKE_SYNC_SOURCE =
  '((Error, String) => function(fn) {\n' +
  '  try {\n' +
  '    const value = fn();\n' +
  "    if (value != null && typeof value.then === 'function')\n" +
  "      throw new Error('" +
  ErrorCode.AsyncResultUnsupported +
  "');\n" +
  '    return [true, value];\n' +
  '  } catch (error) { return [false, String(error)]; }\n' +
  '})(Error, String)';

export interface ThreadBackend {
  isEnabled(): boolean;
  evalRemote(
    domain: HostScriptDomain,
    source: string,
    url: string,
    callback: (error: string | null, result?: unknown) => void
  ): void;
  setTimer(delayMs: number, callback: () => void): number;
  clearTimer(id: number): void;
}

export function installThreadsWithBackend(
  backend: ThreadBackend,
  intrinsics: Intrinsics,
  currentDomain: HostScriptDomain
): { teardown: () => void } {
  let active = true;

  const defineProp = (
    target: object,
    name: string,
    value: unknown,
    mutable: boolean
  ): void => {
    intrinsics.ObjectDefineProperty(target, name, {
      value,
      writable: mutable,
      enumerable: true,
      configurable: mutable,
    });
  };

  const makeRunner = (targetDomain: HostScriptDomain) => {
    return function runOnDomain(...args: unknown[]): Promise<unknown> {
      if (!active) {
        throw new intrinsics.Error('The Host Script runtime was detached');
      }
      return new intrinsics.Promise((resolve, reject) => {
        const rejectWith = (code: string, message: string): void => {
          reject(intrinsics.makeError(code, message));
        };

        if (
          args.length < 1 ||
          args.length > 2 ||
          (typeof args[0] !== 'string' && typeof args[0] !== 'function') ||
          (args.length === 2 &&
            args[1] !== undefined &&
            typeof args[1] !== 'string')
        ) {
          rejectWith(
            ErrorCode.InvalidArgument,
            'Thread execution expects a function or source and optional source URL'
          );
          return;
        }
        const url =
          args.length < 2 || args[1] === undefined
            ? 'host-script://' + targetDomain
            : (args[1] as string);
        if (!url) {
          rejectWith(ErrorCode.InvalidArgument, 'Source URL must be non-empty');
          return;
        }
        if (!backend.isEnabled()) {
          rejectWith(ErrorCode.InvalidState, ErrorCode.HsrDebugDisabled);
          return;
        }

        let source: string;
        if (typeof args[0] === 'string') {
          source = args[0];
        } else {
          const fn = args[0] as Function;
          let proto: unknown;
          try {
            proto = intrinsics.ObjectGetPrototypeOf(fn);
          } catch (err) {
            rejectWith(
              ErrorCode.PlatformError,
              intrinsics.String(err) || ErrorCode.JavaScriptCallFailed
            );
            return;
          }
          if (proto !== intrinsics.FunctionPrototype) {
            rejectWith(
              ErrorCode.PlatformError,
              'Thread functions must be ordinary synchronous functions'
            );
            return;
          }
          if (targetDomain === currentDomain) {
            try {
              const value = fn();
              if (
                value != null &&
                typeof (value as { then?: unknown }).then === 'function'
              ) {
                rejectWith(
                  ErrorCode.PlatformError,
                  'Error: ' + ErrorCode.AsyncResultUnsupported
                );
                return;
              }
              if (active) resolve(value);
            } catch (err) {
              const msg =
                intrinsics.String(err) || ErrorCode.JavaScriptCallFailed;
              rejectWith(ErrorCode.PlatformError, msg);
            }
            return;
          }
          let fnText: string;
          try {
            fnText = intrinsics.FunctionToString(fn);
          } catch (err) {
            rejectWith(
              ErrorCode.PlatformError,
              intrinsics.String(err) || 'Cannot read function source'
            );
            return;
          }
          source =
            '"use strict";((Error)=>{const result=' +
            INVOKE_SYNC_SOURCE +
            '(' +
            fnText +
            '\n);if(!result[0])throw new Error(result[1]);return result[1];})(Error)';
        }

        backend.evalRemote(targetDomain, source, url, (error, rawResult) => {
          if (error) {
            const code =
              error === ErrorCode.InvalidState
                ? ErrorCode.InvalidState
                : ErrorCode.PlatformError;
            const message =
              error === ErrorCode.InvalidState
                ? 'The Host Script runtime was detached'
                : error;
            rejectWith(code, message);
            return;
          }
          const res = rawResult as
            | { hasValue?: boolean; valueJson?: string }
            | undefined;
          if (!res || !res.hasValue) {
            resolve(undefined);
            return;
          }
          try {
            resolve(intrinsics.JSONParse(res.valueJson ?? ''));
          } catch {
            rejectWith(ErrorCode.PlatformError, 'Cannot decode thread result');
          }
        });
      });
    };
  };

  const runOnMainThread = makeRunner('mts');
  const runOnBackgroundThread = makeRunner('bts');
  const runOnUIThread = makeRunner('ui');

  const threadTarget: Record<string, unknown> = {};
  defineProp(threadTarget, 'thread', currentDomain, false);
  defineProp(threadTarget, 'runOnMainThread', runOnMainThread, true);
  defineProp(
    threadTarget,
    'runOnBackgroundThread',
    runOnBackgroundThread,
    true
  );
  defineProp(threadTarget, 'runOnUIThread', runOnUIThread, true);

  defineProp(globalThis, 'runOnMainThread', runOnMainThread, true);
  defineProp(globalThis, 'runOnBackgroundThread', runOnBackgroundThread, true);
  defineProp(globalThis, 'runOnUIThread', runOnUIThread, true);
  defineProp(globalThis, '__hostScriptThread', threadTarget, true);

  const setTimeoutFn = function setTimeout(
    ...args: unknown[]
  ): number | undefined {
    if (!active) return undefined;
    if (args.length === 0 || typeof args[0] !== 'function') {
      throw new intrinsics.Error('setTimeout expects a function');
    }
    const cb = args[0] as Function;
    let delay = args.length > 1 && typeof args[1] === 'number' ? args[1] : 0;
    if (!intrinsics.NumberIsFinite(delay) || delay < 0) delay = 0;
    if (delay > MAX_TIMER_DELAY_MS) delay = MAX_TIMER_DELAY_MS;
    const extraArgs: unknown[] = [];
    for (let i = 2; i < args.length; i++) {
      extraArgs.push(args[i]);
    }
    return backend.setTimer(delay, () => {
      if (!active) return;
      cb(...extraArgs);
    });
  };

  const clearTimeoutFn = function clearTimeout(...args: unknown[]): void {
    if (!active || args.length === 0 || typeof args[0] !== 'number') return;
    const id = args[0];
    if (intrinsics.NumberIsFinite(id) && id > 0 && id <= 0xffffffff) {
      backend.clearTimer(id >>> 0);
    }
  };

  defineProp(globalThis, 'setTimeout', setTimeoutFn, true);
  defineProp(globalThis, 'clearTimeout', clearTimeoutFn, true);

  return {
    teardown() {
      active = false;
    },
  };
}
