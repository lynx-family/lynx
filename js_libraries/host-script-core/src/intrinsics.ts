// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export interface SafeMap<K, V> {
  get(key: K): V | undefined;
  set(key: K, value: V): void;
  has(key: K): boolean;
  delete(key: K): boolean;
  clear(): void;
  forEach(cb: (value: V, key: K) => void): void;
}

export interface SafeSet<T> {
  add(value: T): void;
  has(value: T): boolean;
  delete(value: T): boolean;
  clear(): void;
  forEach(cb: (value: T) => void): void;
}

export interface Intrinsics {
  Object: ObjectConstructor;
  ObjectCreate: typeof Object.create;
  ObjectDefineProperty: typeof Object.defineProperty;
  ObjectFreeze: typeof Object.freeze;
  ObjectGetOwnPropertyDescriptor: typeof Object.getOwnPropertyDescriptor;
  ObjectGetPrototypeOf: typeof Object.getPrototypeOf;
  ObjectIs: typeof Object.is;
  ObjectKeys: typeof Object.keys;
  ObjectPrototype: object;
  HasOwn: (obj: object, key: string) => boolean;
  ObjectToString: (val: unknown) => string;
  Array: ArrayConstructor;
  ArrayIsArray: typeof Array.isArray;
  ArraySlice: <T>(arr: readonly T[]) => T[];
  FunctionPrototype: object;
  FunctionToString: (fn: Function) => string;
  callFn: <T = unknown>(
    fn: Function,
    thisArg: unknown,
    ...args: unknown[]
  ) => T;
  Promise: PromiseConstructor;
  PromiseThen: Promise<unknown>['then'];
  promiseThen: (
    promise: Promise<unknown>,
    onFulfilled?: (value: unknown) => unknown,
    onRejected?: (reason: unknown) => unknown
  ) => Promise<unknown>;
  JSONStringify: typeof JSON.stringify;
  JSONParse: typeof JSON.parse;
  Error: ErrorConstructor;
  TypeError: TypeErrorConstructor;
  Number: NumberConstructor;
  NumberIsFinite: typeof Number.isFinite;
  MathFloor: typeof Math.floor;
  DateNow: () => number;
  String: StringConstructor;
  Map: MapConstructor;
  Set: SetConstructor;
  ArrayBuffer: ArrayBufferConstructor;
  ArrayBufferIsView: typeof ArrayBuffer.isView;
  Uint8Array: Uint8ArrayConstructor;
  getArrayBufferByteLength: (val: unknown) => number | null;
  isPlainObject: (val: unknown) => val is Record<string, unknown>;
  isPromise: (val: unknown) => val is Promise<unknown>;
  makeError: (code: string, message: string, typeError?: boolean) => Error;
  createSafeMap: <K, V>() => SafeMap<K, V>;
  createSafeSet: <T>() => SafeSet<T>;
  cloneValue: (val: unknown) => unknown;
  deepEqual: (a: unknown, b: unknown) => boolean;
}

export function captureIntrinsics(): Intrinsics {
  const Obj = Object;
  const ObjectCreate = Obj.create;
  const ObjectDefineProperty = Obj.defineProperty;
  const ObjectFreeze = Obj.freeze;
  const ObjectGetOwnPropertyDescriptor = Obj.getOwnPropertyDescriptor;
  const ObjectGetPrototypeOf = Obj.getPrototypeOf;
  const ObjectIs = Obj.is;
  const ObjectKeys = Obj.keys;
  const ObjectPrototype = Obj.prototype;
  const hasOwnRaw = ObjectPrototype.hasOwnProperty;
  const toStringRaw = ObjectPrototype.toString;
  const ArrayCtor = Array;
  const ArrayIsArray = ArrayCtor.isArray;
  const sliceRaw = ArrayCtor.prototype.slice;
  const FunctionPrototype = Function.prototype;
  const fnBind = FunctionPrototype.bind;
  const fnCall = FunctionPrototype.call;
  const uncurry = <F extends (...args: never[]) => unknown>(fn: F) =>
    fnBind.call(fnCall, fn) as (
      thisArg: unknown,
      ...args: Parameters<F>
    ) => ReturnType<F>;
  const callFn = fnBind.call(fnCall, fnCall) as <T = unknown>(
    fn: Function,
    thisArg: unknown,
    ...args: unknown[]
  ) => T;
  const fnToStringRaw = FunctionPrototype.toString;
  const PromiseCtor = Promise;
  const PromiseThen = PromiseCtor.prototype.then;
  const promiseThen = uncurry(PromiseThen) as (
    promise: Promise<unknown>,
    onFulfilled?: (value: unknown) => unknown,
    onRejected?: (reason: unknown) => unknown
  ) => Promise<unknown>;
  const JSONStringify = JSON.stringify;
  const JSONParse = JSON.parse;
  const ErrorCtor = Error;
  const TypeErrorCtor = TypeError;
  const NumberCtor = Number;
  const NumberIsFinite = Number.isFinite;
  const MathFloor = Math.floor;
  const DateNow = fnBind.call(Date.now, Date) as () => number;
  const StringCtor = String;
  const MapCtor = Map;
  const mapGet = uncurry(MapCtor.prototype.get);
  const mapSet = uncurry(MapCtor.prototype.set);
  const mapHas = uncurry(MapCtor.prototype.has);
  const mapDelete = uncurry(MapCtor.prototype.delete);
  const mapClear = uncurry(MapCtor.prototype.clear);
  const mapForEach = uncurry(MapCtor.prototype.forEach);
  const SetCtor = Set;
  const setAdd = uncurry(SetCtor.prototype.add);
  const setHas = uncurry(SetCtor.prototype.has);
  const setDelete = uncurry(SetCtor.prototype.delete);
  const setClear = uncurry(SetCtor.prototype.clear);
  const setForEach = uncurry(SetCtor.prototype.forEach);
  const ArrayBufferCtor = ArrayBuffer;
  const ArrayBufferIsView = ArrayBufferCtor.isView;
  const Uint8ArrayCtor = Uint8Array;
  const uint8Set = uncurry(Uint8ArrayCtor.prototype.set);
  const byteLengthGetter = Obj.getOwnPropertyDescriptor(
    ArrayBufferCtor.prototype,
    'byteLength'
  )?.get;
  const byteLengthOf = byteLengthGetter ? uncurry(byteLengthGetter) : null;

  const HasOwn = uncurry(hasOwnRaw) as (obj: object, key: string) => boolean;
  const ObjectToString = uncurry(toStringRaw) as (val: unknown) => string;
  const ArraySlice = uncurry(sliceRaw) as <T>(arr: readonly T[]) => T[];
  const FunctionToString = uncurry(fnToStringRaw) as (fn: Function) => string;

  const getArrayBufferByteLength = (val: unknown): number | null => {
    if (val === null || typeof val !== 'object' || !byteLengthOf) {
      return null;
    }
    try {
      return byteLengthOf(val) as number;
    } catch {
      return null;
    }
  };

  const isPlainObject = (val: unknown): val is Record<string, unknown> => {
    if (val === null || typeof val !== 'object' || ArrayIsArray(val)) {
      return false;
    }
    try {
      const proto = ObjectGetPrototypeOf(val);
      return proto === ObjectPrototype || proto === null;
    } catch {
      return false;
    }
  };

  const isPromise = (val: unknown): val is Promise<unknown> => {
    if (val === null || typeof val !== 'object') return false;
    try {
      return (
        val instanceof PromiseCtor || ObjectToString(val) === '[object Promise]'
      );
    } catch {
      return false;
    }
  };

  const makeError = (
    code: string,
    message: string,
    typeError = false
  ): Error => {
    const err = typeError ? new TypeErrorCtor(message) : new ErrorCtor(message);
    ObjectDefineProperty(err, 'code', {
      value: code,
      writable: true,
      enumerable: true,
      configurable: true,
    });
    return err;
  };

  const createSafeMap = <K, V>(): SafeMap<K, V> => {
    const inner = new MapCtor<K, V>();
    return {
      get: (k) => mapGet(inner, k) as V | undefined,
      set: (k, v) => {
        mapSet(inner, k, v);
      },
      has: (k) => mapHas(inner, k) as boolean,
      delete: (k) => mapDelete(inner, k) as boolean,
      clear: () => {
        mapClear(inner);
      },
      forEach: (cb) => {
        mapForEach(inner, cb);
      },
    };
  };

  const createSafeSet = <T>(): SafeSet<T> => {
    const inner = new SetCtor<T>();
    return {
      add: (v) => {
        setAdd(inner, v);
      },
      has: (v) => setHas(inner, v) as boolean,
      delete: (v) => setDelete(inner, v) as boolean,
      clear: () => {
        setClear(inner);
      },
      forEach: (cb) => {
        setForEach(inner, cb);
      },
    };
  };

  const cloneValue = (val: unknown): unknown => {
    if (val === null || typeof val !== 'object') return val;
    const len = getArrayBufferByteLength(val);
    if (len !== null) {
      const copy = new ArrayBufferCtor(len);
      if (len > 0) {
        uint8Set(
          new Uint8ArrayCtor(copy),
          new Uint8ArrayCtor(val as ArrayBuffer)
        );
      }
      return copy;
    }
    if (ArrayIsArray(val)) {
      const out = new ArrayCtor(val.length);
      for (let i = 0; i < val.length; i++) {
        out[i] = cloneValue(val[i]);
      }
      return out;
    }
    const record = val as Record<string, unknown>;
    const keys = ObjectKeys(record);
    const out: Record<string, unknown> = {};
    for (let i = 0; i < keys.length; i++) {
      const k = keys[i];
      out[k] = cloneValue(record[k]);
    }
    return out;
  };

  const deepEqual = (a: unknown, b: unknown): boolean => {
    if (ObjectIs(a, b)) return true;
    if (
      a === null ||
      b === null ||
      typeof a !== 'object' ||
      typeof b !== 'object'
    ) {
      // Match C++ lepus::Value::operator== where +0 == -0.
      return typeof a === 'number' && typeof b === 'number' && a === b;
    }
    const lenA = getArrayBufferByteLength(a);
    const lenB = getArrayBufferByteLength(b);
    if (lenA !== null || lenB !== null) {
      if (lenA !== lenB || lenA === null) return false;
      const viewA = new Uint8ArrayCtor(a as ArrayBuffer);
      const viewB = new Uint8ArrayCtor(b as ArrayBuffer);
      for (let i = 0; i < lenA; i++) {
        if (viewA[i] !== viewB[i]) return false;
      }
      return true;
    }
    if (ArrayIsArray(a) || ArrayIsArray(b)) {
      if (!ArrayIsArray(a) || !ArrayIsArray(b) || a.length !== b.length) {
        return false;
      }
      for (let i = 0; i < a.length; i++) {
        if (!deepEqual(a[i], b[i])) return false;
      }
      return true;
    }
    if (!isPlainObject(a) || !isPlainObject(b)) return false;
    const keysA = ObjectKeys(a);
    const keysB = ObjectKeys(b);
    if (keysA.length !== keysB.length) return false;
    for (let i = 0; i < keysA.length; i++) {
      const k = keysA[i];
      if (!HasOwn(b, k) || !deepEqual(a[k], b[k])) return false;
    }
    return true;
  };

  return {
    Object: Obj,
    ObjectCreate,
    ObjectDefineProperty,
    ObjectFreeze,
    ObjectGetOwnPropertyDescriptor,
    ObjectGetPrototypeOf,
    ObjectIs,
    ObjectKeys,
    ObjectPrototype,
    HasOwn,
    ObjectToString,
    Array: ArrayCtor,
    ArrayIsArray,
    ArraySlice,
    FunctionPrototype,
    FunctionToString,
    callFn,
    Promise: PromiseCtor,
    PromiseThen,
    promiseThen,
    JSONStringify,
    JSONParse,
    Error: ErrorCtor,
    TypeError: TypeErrorCtor,
    Number: NumberCtor,
    NumberIsFinite,
    MathFloor,
    DateNow,
    String: StringCtor,
    Map: MapCtor,
    Set: SetCtor,
    ArrayBuffer: ArrayBufferCtor,
    ArrayBufferIsView,
    Uint8Array: Uint8ArrayCtor,
    getArrayBufferByteLength,
    isPlainObject,
    isPromise,
    makeError,
    createSafeMap,
    createSafeSet,
    cloneValue,
    deepEqual,
  };
}
