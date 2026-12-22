// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics } from './intrinsics.js';
import { isCanonicalViewId } from './lynx-views.js';
import { InterceptKind, InterceptKindNames } from './protocol.js';
import type { HostScriptDomain } from './protocol.js';

export function isJsbKind(kind: number): boolean {
  return (
    kind === InterceptKind.JsbResolveModule ||
    kind === InterceptKind.JsbCall ||
    kind === InterceptKind.JsbResult ||
    kind === InterceptKind.JsbCallback
  );
}

export function supportsNext(kind: number): boolean {
  return kind !== InterceptKind.ViewCreated;
}

export function accepts(domain: HostScriptDomain, kind: number): boolean {
  if (kind === InterceptKind.ViewCreated) return true;
  if (domain === 'ui') {
    return (
      kind === InterceptKind.ViewCreate ||
      kind === InterceptKind.ViewLoadTemplate ||
      kind === InterceptKind.ViewUpdateMetaData ||
      kind === InterceptKind.ViewUpdateViewport ||
      kind === InterceptKind.ResourceFetch
    );
  }
  if (domain === 'bts') {
    return isJsbKind(kind);
  }
  return false;
}

export function hasRequest(kind: number): boolean {
  return (
    kind === InterceptKind.ViewCreate ||
    kind === InterceptKind.ViewLoadTemplate ||
    kind === InterceptKind.ViewUpdateMetaData ||
    kind === InterceptKind.ViewUpdateViewport ||
    kind === InterceptKind.ResourceFetch
  );
}

export function findKind(name: string): number {
  for (let i = 0; i < InterceptKindNames.length; i++) {
    if (InterceptKindNames[i] === name) return i;
  }
  return -1;
}

// Pure decision builders live independently of provider lifetime so saved
// references (e.g. `const p = chain.proceed`) outlive Uninstall().
export function makeProceed(
  payload?: unknown
): { action: string; payload: unknown } {
  return { action: 'proceed', payload: payload === undefined ? {} : payload };
}

export function makeMock(
  payload?: unknown
): { action: string; payload: unknown } {
  return { action: 'mock', payload: payload === undefined ? {} : payload };
}

export function makeNext(
  payload?: unknown
): { action: string; payload: unknown } {
  return { action: 'next', payload: payload === undefined ? {} : payload };
}

export function createChainCache(
  intrinsics: Intrinsics
): (kind: number) => Record<string, unknown> {
  const withNext = intrinsics.ObjectFreeze({
    proceed: makeProceed,
    mock: makeMock,
    next: makeNext,
  });
  const withoutNext = intrinsics.ObjectFreeze({
    proceed: makeProceed,
    mock: makeMock,
  });
  return (kind: number): Record<string, unknown> =>
    supportsNext(kind) ? withNext : withoutNext;
}

export function validateOnArgs(
  intrinsics: Intrinsics,
  args: unknown[]
): {
  name: string;
  fn: Function;
  priority: number;
  viewId?: string;
  nodeId?: number;
} {
  const name = args[0];
  const fn = args[1];
  const options = args[2];
  if (
    args.length < 2 ||
    args.length > 3 ||
    typeof name !== 'string' ||
    typeof fn !== 'function' ||
    (options !== undefined && !intrinsics.isPlainObject(options))
  ) {
    throw new intrinsics.TypeError(
      'Expected an event name, callback and optional options object'
    );
  }
  let priority = 0;
  let viewId: string | undefined;
  let nodeId: number | undefined;
  if (options !== undefined) {
    const keys = intrinsics.ObjectKeys(options);
    let value: unknown;
    for (let i = 0; i < keys.length; i++) {
      const key = keys[i];
      if (key === 'priority') {
        value = options.priority;
      } else if (name === 'uitree' && key === 'viewId') {
        const id = options.viewId;
        if (
          id !== undefined &&
          (typeof id !== 'string' || !isCanonicalViewId(id) || +id > 2147483647)
        ) {
          throw new intrinsics.TypeError('Expected a canonical View id');
        }
        viewId = id;
      } else if (name === 'uitree' && key === 'nodeId') {
        const id = options.nodeId;
        if (
          id !== undefined &&
          (typeof id !== 'number' || id < 0 || (id | 0) !== id)
        ) {
          throw new intrinsics.TypeError('Expected a non-negative node id');
        }
        nodeId = id;
      } else {
        throw new intrinsics.TypeError('Unknown interceptor option');
      }
    }
    if (nodeId !== undefined && viewId === undefined) {
      throw new intrinsics.TypeError('A node id requires a View id');
    }
    if (value === 'high') priority = -1;
    else if (value === 'low') priority = 1;
    else if (typeof value === 'number' && intrinsics.NumberIsFinite(value))
      priority = value;
    else if (value !== undefined && value !== 'normal') {
      throw new intrinsics.TypeError(
        'Expected priority to be high, normal, low or a finite number'
      );
    }
  }
  return { name, fn, priority, viewId, nodeId };
}

export interface InterceptorValidator {
  applyPatch(
    kind: number,
    patch: unknown,
    target: Record<string, unknown>,
    mergedPatch: Record<string, unknown>,
    origSource?: unknown
  ): boolean;
  validResourceMock(mock: unknown): boolean;
  validModuleMock(mock: unknown): boolean;
  validMockCallback(cb: unknown, indices: unknown, seen: Set<number>): boolean;
  validCallMock<T>(
    mock: unknown,
    event: Record<string, unknown>,
    extractAsync: (item: unknown) => T | null
  ): {
    cleaned: Record<string, unknown>;
    asyncItems: T[];
    seen: Set<number>;
  } | null;
}

export function createInterceptorValidator(
  intrinsics: Intrinsics
): InterceptorValidator {
  const mergeConfig = (
    base: unknown,
    patch: Record<string, unknown>
  ): Record<string, unknown> => {
    const out = intrinsics.ObjectCreate(null) as Record<string, unknown>;
    for (const src of [base, patch]) {
      if (intrinsics.isPlainObject(src)) {
        for (const k of intrinsics.ObjectKeys(src)) out[k] = src[k];
      }
    }
    return out;
  };

  const isData = (val: unknown): boolean =>
    val === null || intrinsics.isPlainObject(val);

  const isInteger = (val: unknown, min: number, max: number): boolean => {
    return (
      typeof val === 'number' &&
      intrinsics.NumberIsFinite(val) &&
      val >= min &&
      val <= max &&
      intrinsics.MathFloor(val) === val
    );
  };

  const isPositive = (val: unknown): boolean => {
    return typeof val === 'number' && intrinsics.NumberIsFinite(val) && val > 0;
  };

  const isMeasureSpec = (val: unknown): boolean => {
    if (!isInteger(val, -2147483648, 2147483647)) return false;
    return ((val as number) | 0) >>> 30 !== 3;
  };

  const validSize = (val: unknown, measureSpec: boolean): boolean => {
    if (!intrinsics.isPlainObject(val)) return false;
    if (intrinsics.ObjectKeys(val).length !== 2) return false;
    return measureSpec
      ? isMeasureSpec(val.width) && isMeasureSpec(val.height)
      : isInteger(val.width, 1, 2147483647) &&
          isInteger(val.height, 1, 2147483647);
  };

  const validStringRecord = (val: unknown): boolean => {
    if (!intrinsics.isPlainObject(val)) return false;
    const keys = intrinsics.ObjectKeys(val);
    for (let i = 0; i < keys.length; i++) {
      if (typeof val[keys[i]] !== 'string') return false;
    }
    return true;
  };

  const validCreateField = (
    key: string,
    val: unknown,
    original: Record<string, unknown>
  ): boolean => {
    if (key === 'threadStrategy') return isInteger(val, 0, 3);
    if (
      key === 'enableJSRuntime' ||
      key === 'enableAirStrictMode' ||
      key === 'enableMTSModule' ||
      key === 'forceDarkAllowed'
    ) {
      return typeof val === 'boolean';
    }
    if (key === 'presetMeasuredSpec') return validSize(val, true);
    if (key === 'screenSize') return validSize(val, false);
    if (key === 'density' || key === 'fontScale') return isPositive(val);
    if (key === 'lynxViewConfig') return validStringRecord(val);
    if (key === 'deviceScreenSize')
      return intrinsics.deepEqual(val, original[key]);
    return false;
  };

  const validPatchField = (
    kind: number,
    key: string,
    val: unknown,
    target: Record<string, unknown>,
    origSource: unknown
  ): boolean => {
    switch (kind) {
      case InterceptKind.ViewLoadTemplate:
        if (key === 'url') return typeof val === 'string' && val.length > 0;
        if (key === 'initialData' || key === 'globalProps') return isData(val);
        if (key === 'source' && intrinsics.isPlainObject(val)) {
          const tag = val.kind;
          if (typeof tag !== 'string') return false;
          const keys = intrinsics.ObjectKeys(val);
          const bytesLen = intrinsics.getArrayBufferByteLength(val.bytes);
          return (
            (tag === 'url' && keys.length === 1) ||
            (tag === 'bytes' &&
              keys.length === 2 &&
              bytesLen !== null &&
              bytesLen > 0) ||
            intrinsics.deepEqual(val, target.source) ||
            intrinsics.deepEqual(val, origSource)
          );
        }
        return false;
      case InterceptKind.ViewUpdateMetaData:
        return (key === 'updateData' || key === 'globalProps') && isData(val);
      case InterceptKind.JsbCall: {
        if (key === 'context') return true;
        if (key === 'method') return typeof val === 'string' && val.length > 0;
        const origArgs = target.args;
        if (
          key !== 'args' ||
          !intrinsics.ArrayIsArray(val) ||
          !intrinsics.ArrayIsArray(origArgs) ||
          val.length !== origArgs.length
        ) {
          return false;
        }
        for (const field of ['callbackIndices', 'opaqueIndices']) {
          const indices = target[field];
          if (!intrinsics.ArrayIsArray(indices)) continue;
          for (let i = 0; i < indices.length; i++) {
            const idx = indices[i] as number;
            if (!intrinsics.deepEqual(val[idx], origArgs[idx])) return false;
          }
        }
        return true;
      }
      case InterceptKind.JsbResult:
        return key === 'value';
      case InterceptKind.JsbCallback:
        return key === 'args' && intrinsics.ArrayIsArray(val);
      case InterceptKind.ViewCreate:
        return validCreateField(key, val, target);
      case InterceptKind.ViewUpdateViewport:
        return (key === 'width' || key === 'height') && isMeasureSpec(val);
      case InterceptKind.ResourceFetch:
        return key === 'url' && typeof val === 'string' && val.length > 0;
      default:
        return false;
    }
  };

  const applyPatch = (
    kind: number,
    patch: unknown,
    target: Record<string, unknown>,
    mergedPatch: Record<string, unknown>,
    origSource?: unknown
  ): boolean => {
    if (!intrinsics.isPlainObject(patch)) return false;
    const keys: string[] = [];
    for (const k of intrinsics.ObjectKeys(patch)) {
      const v = patch[k];
      if (kind !== InterceptKind.JsbResult && v === undefined) continue;
      if (!validPatchField(kind, k, v, target, origSource)) return false;
      keys.push(k);
    }
    for (const k of keys) {
      const v = patch[k];
      if (kind === InterceptKind.ViewLoadTemplate && k === 'source') {
        const size = intrinsics.getArrayBufferByteLength(
          (v as Record<string, unknown>).bytes
        );
        if (size !== null) {
          mergedPatch.source = v;
          target.source = { kind: 'bytes', size };
        } else if (
          !intrinsics.deepEqual(v, target.source) ||
          !intrinsics.HasOwn(mergedPatch, 'source')
        ) {
          mergedPatch.source = target.source = v;
        }
      } else if (kind === InterceptKind.ViewCreate && k === 'lynxViewConfig') {
        const cfg = v as Record<string, unknown>;
        mergedPatch.lynxViewConfig = mergeConfig(
          mergedPatch.lynxViewConfig,
          cfg
        );
        target.lynxViewConfig = mergeConfig(target.lynxViewConfig, cfg);
      } else {
        mergedPatch[k] = target[k] = v;
      }
    }
    return true;
  };

  const validResourceMock = (mock: unknown): boolean => {
    if (!intrinsics.isPlainObject(mock)) return false;
    if (intrinsics.ObjectKeys(mock).length !== 1) return false;
    const len = intrinsics.getArrayBufferByteLength(mock.bytes);
    return len !== null && len > 0;
  };

  const validModuleMock = (mock: unknown): boolean => {
    if (!intrinsics.isPlainObject(mock)) return false;
    if (intrinsics.ObjectKeys(mock).length !== 1) return false;
    const methods = mock.methods;
    if (!intrinsics.ArrayIsArray(methods) || methods.length === 0) return false;
    for (let i = 0; i < methods.length; i++) {
      if (
        typeof methods[i] !== 'string' ||
        (methods[i] as string).length === 0
      ) {
        return false;
      }
    }
    return true;
  };

  const validMockCallback = (
    cb: unknown,
    indices: unknown,
    seen: Set<number>
  ): boolean => {
    if (!intrinsics.isPlainObject(cb)) return false;
    if (
      intrinsics.ObjectKeys(cb).length !== 2 ||
      !intrinsics.ArrayIsArray(cb.args)
    ) {
      return false;
    }
    if (!intrinsics.ArrayIsArray(indices)) return false;
    let found = false;
    for (let j = 0; j < indices.length; j++) {
      if (intrinsics.deepEqual(cb.argumentIndex, indices[j])) {
        found = true;
        break;
      }
    }
    if (!found) return false;
    const idx = cb.argumentIndex as number;
    if (seen.has(idx)) return false;
    seen.add(idx);
    return true;
  };

  const validCallMock = <T>(
    mock: unknown,
    event: Record<string, unknown>,
    extractAsync: (item: unknown) => T | null
  ): {
    cleaned: Record<string, unknown>;
    asyncItems: T[];
    seen: Set<number>;
  } | null => {
    if (!intrinsics.isPlainObject(mock)) return null;
    const keys = intrinsics.ObjectKeys(mock);
    for (let i = 0; i < keys.length; i++) {
      if (keys[i] !== 'returnValue' && keys[i] !== 'callbacks') return null;
    }
    const cleaned: Record<string, unknown> = {};
    if (intrinsics.HasOwn(mock, 'returnValue')) {
      const returnValue = mock.returnValue;
      if (returnValue !== undefined) cleaned.returnValue = returnValue;
    }
    const asyncItems: T[] = [];
    const seen = new intrinsics.Set<number>();
    const cbs = intrinsics.HasOwn(mock, 'callbacks')
      ? mock.callbacks
      : undefined;
    if (cbs !== undefined) {
      if (!intrinsics.ArrayIsArray(cbs)) return null;
      const immediate: unknown[] = [];
      for (let i = 0; i < cbs.length; i++) {
        const item = cbs[i];
        const asyncItem = extractAsync(item);
        if (asyncItem !== null) {
          asyncItems.push(asyncItem);
        } else {
          if (!validMockCallback(item, event.callbackIndices, seen))
            return null;
          immediate.push(item);
        }
      }
      cleaned.callbacks = immediate;
    }
    return { cleaned, asyncItems, seen };
  };

  return {
    applyPatch,
    validResourceMock,
    validModuleMock,
    validMockCallback,
    validCallMock,
  };
}
