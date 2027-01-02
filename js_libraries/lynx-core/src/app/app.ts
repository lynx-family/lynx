// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import {
  AppProxyParams,
  BundleInitReturnObj,
  EnvKey,
  LifeEvent,
  loadCardParams,
  NativeApp,
  requireParamObj,
  StandaloneRuntimeGlobals,
} from './interface';
import { AMDFactory, AMDModule } from '../common';
import {
  Reporter,
  BaseError,
  InternalRuntimeError,
  LynxErrorLevel,
  UserRuntimeError,
} from '../modules/report';
import { ContextProxyType, Lynx, NativeLynxProxy } from '../lynx';
import EventEmitter, { AopManager, BeforePublishEvent } from '../modules/event';
import {
  ExposureManager,
  IntersectionObserverManager,
  NativeLynxUIModule,
  NativeModule,
  TextInfo,
  TextInfoManager,
  TextMetrics,
} from '../modules/nativeModules';
import {
  APP_SERVICE_NAME,
  DEFAULT_ENTRY,
  SOURCE_MAP_RELEASE_ERROR_NAME,
} from '../common';
import nativeGlobal, {
  PageGlobal,
  resolvePageGlobal,
} from '../common/nativeGlobal';
import {
  CreateIntersectionObserverFunc,
  LynxClearTimeout,
  LynxSetTimeout,
  MessageEvent,
} from '@lynx-js/types';
import Performance from '../modules/performance';
import { reportError } from '../modules/report';
import LynxJSBI from '../common/jsbi';
import { CachedFunctionProxy } from '../util/cachedFunctionProxy';
import { getPromiseMaybePolyfill } from '../util/setup-promise';
import { createReadableStreamClass, Request, Response } from '../modules/fetch';
import { MessageEventType } from '../lynx';
import { TraceEventDef } from '../util/TraceEventDef';
import { ModuleCacheMonitor } from './moduleCacheMonitor';

export abstract class BaseApp<
  NativeAppProxy extends NativeApp = NativeApp,
  LynxImpl extends Lynx = Lynx
> {
  _nativeApp: NativeAppProxy;
  nativeAppId: string;
  _params: loadCardParams;
  private static moduleCacheMonitor: ModuleCacheMonitor | undefined;
  private moduleCacheMonitor: ModuleCacheMonitor | undefined;
  // globalThis of this page's realm; what native and the page bundle write to.
  pageGlobal: PageGlobal;
  lynx: LynxImpl;
  modules: Record<string, Record<string, AMDModule>>;
  sharedConsole: typeof nativeConsole;
  dynamicComponentExports: object;
  loadedDynamicComponentsSet: Set<string>;
  resolvedPromise: Promise<void>;

  Reporter: Reporter;
  _lazyCallableModules: Map<string, unknown>;
  GlobalEventEmitter: EventEmitter;
  NativeModules: NativeModule;
  LynxUIMethodModule: NativeLynxUIModule;
  LynxTestModule: object;
  LynxResourceModule: object;
  LynxAccessibilityModule: object;
  LynxSetModule: object;

  _apiList: Record<string, unknown>;
  _intersectionObserverManager: IntersectionObserverManager;
  _exposureManager: ExposureManager;
  _textInfoManager: TextInfoManager;
  _aopManager: AopManager;
  beforePublishEvent: BeforePublishEvent;

  performance: Performance;

  setTimeout: LynxSetTimeout;
  setInterval: LynxSetTimeout;
  clearInterval: (intervalId: number) => void;
  clearTimeout: (timeoutId: number) => void;
  requestAnimationFrame: (callback: () => void) => number;
  cancelAnimationFrame: (animationId: number) => void;

  _ReadableStreamClass: ReturnType<typeof createReadableStreamClass>;

  dataTypeSet = new Set([
    'string',
    'number',
    'array',
    'object',
    'boolean',
    'null',
    'function',
  ]);

  /**
   * Internal Event Listener
   * @private
   */
  private contextProxyTypeToMethod: {};
  private removeInternalEventListenersCallbacks: (() => void)[] = [];

  constructor(
    options: AppProxyParams<NativeAppProxy>,
    otherApp?: BaseApp /** StandaloneApp **/
  ) {
    this.initBase(options);
    this.initWithReusedApp(options, otherApp);
    this.addInternalEventListeners();

    // Use the current page globalThis injected by native to reach runtime hooks.
    const notifyRuntimeReady = this.pageGlobal[
      'notifyRuntimeReadyOnRT' + this.nativeAppId
    ];
    notifyRuntimeReady && notifyRuntimeReady(this.lynx);
  }

  private initWithReusedApp(
    options: AppProxyParams<NativeAppProxy>,
    otherApp?: BaseApp
  ) {
    if (otherApp) {
      this._nativeApp = otherApp.nativeApp as NativeAppProxy;
      this.sharedConsole = otherApp.sharedConsole;
      this.dynamicComponentExports = otherApp.dynamicComponentExports;
      this.loadedDynamicComponentsSet = otherApp.loadedDynamicComponentsSet;
      this._apiList = otherApp._apiList;
      this._intersectionObserverManager = otherApp._intersectionObserverManager;
      this._exposureManager = otherApp._exposureManager;
      this._textInfoManager = otherApp._textInfoManager;
      otherApp.GlobalEventEmitter.setCallLynxSetModule(
        this.__internal__callLynxSetModule.bind(this)
      );
      this.GlobalEventEmitter = otherApp.GlobalEventEmitter;
      this._aopManager = otherApp._aopManager;
      this.performance = otherApp.performance;
      this.modules = otherApp.modules;
      this._lazyCallableModules = otherApp._lazyCallableModules;
      otherApp.lynx.rebind(() => this);
      this.lynx = otherApp.lynx as LynxImpl;
      otherApp.Reporter.rebind(() => this);
      this.Reporter = otherApp.Reporter;
      this.setTimeout = otherApp.setTimeout;
      this.setInterval = otherApp.setInterval;
      this.clearInterval = otherApp.clearInterval;
      this.clearTimeout = otherApp.clearTimeout;
      this.requestAnimationFrame = otherApp.requestAnimationFrame;
      this.cancelAnimationFrame = otherApp.cancelAnimationFrame;
      this.NativeModules = otherApp.NativeModules;
      this.resolvedPromise = otherApp.resolvedPromise;
      // fetch api related
      this._ReadableStreamClass = otherApp._ReadableStreamClass;
    } else {
      const { lynx } = options;

      // Reuse from the standalone runtime for global APIs that depend on the
      // LynxView lifecycle.
      const standalone = this._$setupStandaloneRuntime();
      if (standalone) {
        this.setTimeout = standalone.setTimeout;
        this.setInterval = standalone.setInterval;
        this.clearInterval = standalone.clearInterval;
        this.clearTimeout = standalone.clearTimeout;
        this.requestAnimationFrame = standalone.requestAnimationFrame;
        this.cancelAnimationFrame = standalone.cancelAnimationFrame;
        this.NativeModules = standalone.NativeModules;
      } else {
        this.setTimeout = this.nativeApp.setTimeout;
        this.setInterval = this.nativeApp.setInterval;
        this.clearInterval = this.nativeApp.clearInterval;
        this.clearTimeout = this.nativeApp.clearTimeout;
        this.requestAnimationFrame = (callback: () => void) =>
          this._nativeApp.requestAnimationFrame(callback);
        this.cancelAnimationFrame = (animationId: number) =>
          this._nativeApp.cancelAnimationFrame(animationId);
      }

      this.modules = {};
      this._apiList = {};
      this._textInfoManager = new TextInfoManager(this.NativeModules);
      this.setupGetTextInfoApi();
      this._lazyCallableModules = new Map();
      this._nativeApp = CachedFunctionProxy.create<NativeAppProxy>(
        this._nativeApp
      );
      this.sharedConsole = this.pageGlobal.nativeConsole;
      this.dynamicComponentExports = {};
      this.loadedDynamicComponentsSet = new Set();

      this.Reporter = new Reporter(
        () => this,
        () => this.nativeApp
      );

      // init eventEmitter
      this.GlobalEventEmitter = new EventEmitter(
        this.__internal__callLynxSetModule.bind(this)
      );
      this._intersectionObserverManager = new IntersectionObserverManager(
        this.NativeModules
      );

      this._exposureManager = new ExposureManager(this.NativeModules);
      this.setupExposureApi();
      this._aopManager = new AopManager();
      this.beforePublishEvent = this._aopManager._beforePublishEvent;

      this.performance = new Performance(
        this.GlobalEventEmitter,
        this.nativeApp
      );

      const promiseCtor = this.setupPromise(
        this.setTimeout,
        this.clearTimeout,
        lynx
      );

      this.lynx = this.createLynx(lynx, promiseCtor);
      this.setupJSModule();
      this.setupIntersectionApi();
      this.setupFetchAPI(promiseCtor);
    }
  }

  protected initBase(options: AppProxyParams<NativeAppProxy>) {
    const { nativeApp, params } = options;

    // init id & loadCardParam
    this.nativeAppId = nativeApp.id;
    this._params = params;
    this._nativeApp = nativeApp;
    if (
      params.pageConfigSubset?.enableModuleCacheMonitor &&
      nativeApp.reportModuleCache
    ) {
      this.moduleCacheMonitor = BaseApp.moduleCacheMonitor ??= new ModuleCacheMonitor();
    }
    // Must be resolved before anything may touch a page-realm global.
    this.pageGlobal = resolvePageGlobal(params);

    // init native NativeModules
    this.NativeModules = nativeApp.nativeModuleProxy;
    this.LynxUIMethodModule = nativeApp.nativeModuleProxy.LynxUIMethodModule;
    this.LynxTestModule = nativeApp.nativeModuleProxy.LynxTestModule;
    this.LynxResourceModule = nativeApp.nativeModuleProxy.LynxResourceModule;
    this.LynxAccessibilityModule =
      nativeApp.nativeModuleProxy.LynxAccessibilityModule;
    this.LynxSetModule = nativeApp.nativeModuleProxy.LynxSetModule;
  }

  static kDefaultSourceMapURL = 'default';
  static kGetSourceMapReleaseErrorName = SOURCE_MAP_RELEASE_ERROR_NAME;
  /**
   * legacy sourcemap release use url default
   * used for backward compatibility
   *
   * new template should use setSourceMapRelease
   */
  set __sourcemap__release__(release: string) {
    let error = new Error();
    error.name = 'LynxGetSourceMapReleaseError';
    error.message = release;
    error.stack = `at <anonymous> (${BaseApp.kDefaultSourceMapURL}:1:1)`;
    this.setSourceMapRelease(error);
  }

  /**
   * Set sourcemap release with a newly thrown error
   * @param {Error} error
   * The error thrown from the file that wants to set sourcemap release.
   * The top frame of `error.stack` **must be** the filename.
   * The `error.name` **must be** `'LynxGetSourceMapReleaseError'`.
   * The `error.message` **must be** the sourcemap release.
   *
   * @example
   * (function () {
   *   try {
   *     throw new Error(sourcemapRelease);
   *   } catch (e) {
   *     e.name = 'LynxGetSourceMapReleaseError';
   *     tt.setSourceMapRelease(e);
   *   }
   * })()
   */
  setSourceMapRelease = (error: Error) => {
    this.Reporter.setSourceMapRelease(error);
  };

  getSourceMapRelease = (url: string): string => {
    return this.Reporter.getSourceMapRelease(url);
  };

  destroy() {
    this.__removeInternalEventListeners();
    this._nativeApp = null;
    this._params = null;
    this._lazyCallableModules = null;
    this.GlobalEventEmitter = null;
  }

  registerModule(name: string, module: object): void {
    this._lazyCallableModules[name] = module;
  }

  getJSModule<Module = unknown>(name: string): Module {
    return this._lazyCallableModules[name];
  }

  setupJSModule() {
    this.registerModule('GlobalEventEmitter', this.GlobalEventEmitter);
    this.registerModule('Reporter', this.Reporter);
  }

  setupFetchAPI(Promise: PromiseConstructor) {
    this._ReadableStreamClass = createReadableStreamClass(Promise);
    const pageGlobal = this.pageGlobal;
    if (!pageGlobal.Request) {
      pageGlobal.Request = Request;
    }
    if (!pageGlobal.Response) {
      pageGlobal.Response = Response;
    }
    if (!pageGlobal.ReadableStream) {
      if (this.params?.currentGlobalThis) {
        pageGlobal.ReadableStream = this._ReadableStreamClass;
        return;
      }
      // Legacy shared contexts lazily bind Promise to avoid retaining an app.
      let fixedPromise: PromiseConstructor | undefined;
      pageGlobal.ReadableStream = createReadableStreamClass({
        getPromise: () => {
          if (fixedPromise) {
            return fixedPromise;
          }
          const app = Object.values(nativeGlobal.multiApps)[0] as
            | BaseApp
            | undefined;
          if (!app?.lynx?.Promise) {
            throw new Error('ReadableStream Promise is unavailable');
          }
          fixedPromise = app.lynx.Promise;
          return fixedPromise;
        },
      });
    }
  }

  private __internal__callLynxSetModule(functionName: string, payload: any[]) {
    const nativeFunction = this.LynxSetModule[functionName];
    if (nativeFunction) {
      Function.prototype.apply.call(nativeFunction, undefined, payload);
    }
  }

  get nativeApp(): NativeAppProxy {
    return this._nativeApp;
  }

  set nativeApp(nativeApp: NativeAppProxy) {
    this._nativeApp = nativeApp;
  }

  /**
   * Re-evaluate this card's entry using its existing native loading context.
   * The framework must retire its previous lifetime before calling this method.
   * Module result caches are cleared; compiled factories remain reusable.
   * @param updateData - Data passed to the new card's reload initialization.
   * @param options - Options received from the native reload callback.
   * @returns Whether the new card loaded successfully.
   */
  reloadCard(updateData?: object, options?: Record<string, unknown>): boolean {
    this.__removeInternalEventListeners();
    const cache = this.lynx.requireModule.cache;
    for (const path of Object.keys(cache)) {
      delete cache[path];
    }
    this.lynx.loadScript.cache = {};
    return nativeGlobal.loadCard(
      this.nativeApp,
      {
        ...this.params,
        updateData,
        processorName: options?.processorName as loadCardParams['processorName'],
        isReload: true,
      },
      this.lynx.getNativeLynx()
    );
  }

  get params(): loadCardParams {
    return this._params;
  }

  set apiList(api: object) {
    this._apiList = { ...this._apiList, ...api };
  }

  setupIntersectionApi() {
    let self = this;
    this._apiList['createIntersectionObserver'] = function (
      component: { componentId: string } & { [key: string]: any },
      options?: {
        thresholds?: [];
        initialRatio?: number;
        observeAll?: boolean;
      }
    ) {
      const { componentId = '' } = component;
      return self._intersectionObserverManager.createIntersectionObserver(
        componentId,
        options
      );
    };
    this.lynx['createIntersectionObserver'] = this._apiList[
      'createIntersectionObserver'
    ] as CreateIntersectionObserverFunc;
  }

  onIntersectionObserverEvent(
    observerId: number,
    callbackId: number,
    data: Record<any, any>
  ): void {
    const observer = this._intersectionObserverManager.getObserver(observerId);
    if (observer) {
      observer.invokeCallback(callbackId, data);
    }
  }

  setupGetTextInfoApi = (): void => {
    this._apiList['getTextInfo'] = (
      text: String,
      options?: TextInfo
    ): TextMetrics => {
      return this._textInfoManager.getTextInfo(text, options);
    };
  };

  setupExposureApi = (): void => {
    this._apiList['resumeExposure'] = (): void => {
      this._exposureManager.resumeExposure();
    };
    this._apiList['stopExposure'] = (options?: {
      sendEvent?: boolean;
    }): void => {
      this._exposureManager.stopExposure(
        options ? options : { sendEvent: true }
      );
    };
    this._apiList['setObserverFrameRate'] = (options?: {
      forPageRect?: number;
      forExposureCheck?: number;
    }): void => {
      this._exposureManager.setObserverFrameRate(
        options ? options : { forPageRect: 20, forExposureCheck: 20 }
      );
    };
  };

  reportError(error: Error) {
    return this.lynx.reportError(error);
  }

  handleError(
    error: BaseError,
    originError?: Error,
    errorLevel?: LynxErrorLevel
  ) {
    reportError(error, this.nativeApp, {
      originError,
      getSourceMapRelease: this.getSourceMapRelease,
      errorLevel: errorLevel,
    });
  }

  handleUserError(
    error?: Error,
    outerCause?: unknown,
    errorLevel?: LynxErrorLevel,
    prefix?: string
  ): void {
    let { message, name, stack, cause } = error || {};
    if (!message) {
      // If there is no error message in error, means that it is not an error-like object.
      // We construct a new Error using JSON.stringify
      ({ message, name, stack } = new Error(JSON.stringify(error)));
    }
    cause = cause ?? outerCause;
    const userError = new UserRuntimeError(
      prefix ? `${prefix} ${name}: ${message}` : `${name}: ${message}`,
      stack
    );
    userError.cause = cause;
    this.handleError(userError, error, errorLevel);
  }

  /**
   * @internal
   */
  handleInternalError(error?: Error, cause?: unknown): void {
    let { message, name, stack } = error || {};
    if (!message) {
      // If there is no error message in error, means that it is not an error-like object.
      // We construct a new Error using JSON.stringify
      ({ message, name, stack } = new Error(JSON.stringify(error)));
    }
    const internalError = new InternalRuntimeError(
      `${name}: ${message}`,
      stack
    );
    internalError.cause = cause;
    this.handleError(internalError, error);
  }

  /**
   * Get a external env with boolean value.
   * The same as `base::LynxEnv::GetInstance().GetBoolEnv`
   *
   * @param {EnvKey} key The {@link EnvKey}, should be placed in `lynx_env.h`
   */
  getBoolEnv(key: EnvKey): boolean {
    const env = this.nativeApp.getEnv(key);
    return env?.toLowerCase() === 'true';
  }

  /**
   * @internal
   * @static
   * The LynxGroup level cache for requireModule , {@link registerModule}
   */
  static _$factoryCache: Record<
    string,
    <T>(injected: { tt: BaseApp }) => T
  > = {};

  /**
   * @internal
   * @static
   * The LynxGroup level cache for evaluated module exports, keyed like
   * {@link _$factoryCache}. Only populated when `enableLynxGroupModuleSharing`
   * is on.
   */
  static _$sharedModules: Record<string, unknown> = {};

  /**
   * @internal
   * @static
   * The LynxGroup level cache for loadScript
   */
  static _$loadScriptCache: Record<string, BundleInitReturnObj | Function> = {};

  /** Keep cache deletion and generation accounting together. */
  clearFactoryCache(path: string) {
    delete BaseApp._$factoryCache[path];
    this.moduleCacheMonitor?.remove(0, path);
  }

  /**
   * @internal
   * Execute the loaded JS module ,  Called by {@link requireModule} & {@link requireModuleAsync}
   * @throws {UserRuntimeError} when loading or evaluating failed
   * @throws {Error} when executing failed
   */
  private _$executeInit<T>(
    exports: ReturnType<NativeApp['loadScript']>,
    {
      path,
      entryName,
      shouldCacheFactory = true,
      cacheKey,
      factoryCacheHit = false,
    }: {
      path: string;
      entryName?: string;
      shouldCacheFactory?: boolean;
      cacheKey?: string;
      factoryCacheHit?: boolean;
    }
  ): T {
    let factory: <T>(injected: { tt: BaseApp }) => T;
    const pageGlobal = this.pageGlobal;
    if (exports && exports.init) {
      // app-service.js and common-chunk.js with new format will have init function
      factory = exports.init.bind(exports);
    } else if (pageGlobal.initBundle) {
      // common-chunk.js with old format will set global.initBundle during
      // loadScript. loadScript evaluates the bundle on the PAGE runtime, so
      // `initBundle` always lands on the page realm - never on the realm corejs
      // itself was evaluated in.
      factory = pageGlobal.initBundle.bind(pageGlobal.initBundle);
      delete pageGlobal.initBundle; // should delete initBundle after used
    } else {
      // no factory function found, probably loadScript failed.
      // TODO(wangqingyu): do not throw this when `nativeApp.loadScript` support exceptions
      throw new UserRuntimeError(
        `load failed. path:${path},entryName:${entryName}`
      );
    }
    try {
      this.lynx.performance.profileStart(TraceEventDef.EXECUTE_LOADED_SCRIPT, {
        args: { path },
      });
      const ret = factory<T>({ tt: this });

      // Here means that no error occurred when executing.
      // Only then we cache the factory.
      if (shouldCacheFactory && path !== APP_SERVICE_NAME) {
        // Binding a cached factory again does not create a new entry.
        if (!factoryCacheHit) {
          this.moduleCacheMonitor?.insert(0, path, this.nativeApp);
        }
        BaseApp._$factoryCache[path] = factory;
        if (this._$shouldShareModules() && !isTemplateScript(path)) {
          BaseApp._$sharedModules[path] = ret;
        }
      }
      this.addLoadScriptCache(cacheKey, exports);

      return ret;
    } finally {
      this.lynx.performance.profileEnd();
    }
  }

  /**
   * @internal
   * Used to load the json module. Called by {@link requireModule} & {@link requireModuleAsync}
   * @param content
   * @param path
   * @private
   */
  private _$executeJSON<T>(
    content: ReturnType<NativeApp['readScript']>,
    { path }: { path: string; entryName?: string }
  ): T {
    const ret = JSON.parse(content);
    const init = () => ret;
    this.moduleCacheMonitor?.insert(0, path, this.nativeApp);
    BaseApp._$factoryCache[path] = init;
    return ret;
  }

  requireModule<T>(
    path: string,
    entryName?: string,
    options?: { timeout: number }
  ): T {
    if (this._$shouldShareModules() && path in BaseApp._$sharedModules) {
      return BaseApp._$sharedModules[path] as T;
    }

    const init = BaseApp._$factoryCache[path];
    if (this.shouldUseModuleCache() && init) {
      // cache hit
      this.moduleCacheMonitor?.hit(0, path, this.nativeApp);
      return this._$executeInit<T>(
        { init },
        {
          path,
          entryName,
          factoryCacheHit: true,
        }
      );
    }

    // cache miss
    if (path.split('?')[0].endsWith('.json')) {
      const content = this.nativeApp.readScript(path, {
        dynamicComponentEntry: entryName ?? DEFAULT_ENTRY,
        ...options,
      });
      return this._$executeJSON(content, { path, entryName });
    }
    const cacheKey = this.getLoadScriptCacheKey(
      path,
      entryName,
      this.params.srcName
    );
    const cache = tryGetLoadScriptCache(cacheKey);
    if (cache) {
      // cache hit
      this.moduleCacheMonitor?.hit(1, cacheKey, this.nativeApp);
      return this._$executeInit<T>(cache as BundleInitReturnObj, {
        path,
        entryName,
      });
    } else {
      const exports = this.nativeApp.loadScript(path, entryName, options);
      return this._$executeInit<T>(exports, { path, entryName, cacheKey });
    }
  }

  requireModuleAsync<T>(
    path: string,
    callback: (error?: Error, exports?: T) => void
  ): void {
    if (this._$shouldShareModules() && path in BaseApp._$sharedModules) {
      callback(null, BaseApp._$sharedModules[path] as T);
      return;
    }

    const init = BaseApp._$factoryCache[path];
    if (this.shouldUseModuleCache() && init) {
      // cache hit
      this.moduleCacheMonitor?.hit(0, path, this.nativeApp);
      callback(
        null,
        this._$executeInit<T>({ init }, { path, factoryCacheHit: true })
      );
      return;
    }
    // cache miss
    if (path.split('?')[0].endsWith('.json')) {
      try {
        const content = this.nativeApp.readScript(path);
        const ret = this._$executeJSON<T>(content, { path });
        callback(null, ret);
      } catch (e) {
        callback(e);
      }
      return;
    }

    // get cache first
    const cacheKey = this.getLoadScriptCacheKey(
      path,
      undefined,
      this.params.srcName
    );
    const cache = tryGetLoadScriptCache(cacheKey);
    if (cache) {
      // cache hit
      this.moduleCacheMonitor?.hit(1, cacheKey, this.nativeApp);
      try {
        return callback(
          null,
          this._$executeInit(cache as BundleInitReturnObj, { path })
        );
      } catch (e) {
        callback(e);
      }
    }
    // Create an error here to make sure the stack contains
    // lynx.requireModuleAsync and it's caller.
    const error = new Error();
    this.nativeApp.loadScriptAsync(path, (message, exports): void => {
      if (message) {
        error.message = message;
        // Only override error.message so that we could privide stack with
        // lynx.requireModuleAsync and it's caller.
        return callback(error);
      }

      try {
        return callback(null, this._$executeInit(exports, { path, cacheKey }));
      } catch (e) {
        return callback(e);
      }
    });
  }

  require(path: string, params?: requireParamObj) {
    const that = this;
    if (typeof path !== 'string') {
      throw new Error('require args must be a string');
    }
    const entryName =
      params && params.dynamicComponentEntry
        ? params.dynamicComponentEntry
        : DEFAULT_ENTRY;
    if (!that.modules[entryName]) {
      that.modules[entryName] = {};
    }
    let module = that.modules[entryName][path];
    if (!module) {
      try {
        // eslint-disable-next-line @typescript-eslint/no-unused-vars
        const tt = that;
        const jsContent = that._nativeApp.readScript(path, {
          dynamicComponentEntry: entryName,
        });
        // eslint-disable-next-line no-eval
        eval(jsContent);
        module = that.modules[entryName][path];
      } catch (e) {
        this.handleError(
          new UserRuntimeError(
            `eval user: ${that._nativeApp.id} error: ${e.message}`,
            e.stack
          ),
          e
        );
      }

      if (!that.modules[entryName][path]) {
        throw new Error(
          `module ${path} in ${entryName} is not defined in card: ${that._nativeApp.id}`
        );
      }
    }

    if (!module.hasRun) {
      const { factory } = module;
      const _module = {
        exports: {},
      };
      let res;

      module.hasRun = true;
      module.exports = _module.exports;
      if (typeof factory === 'function') {
        const inRequireCopy = inRequire.call(that, path);
        const tt = that;
        res = factory(
          inRequireCopy,
          _module,
          _module.exports,
          that.Card.bind(tt),
          that.setTimeout,
          that.setInterval,
          that.clearInterval,
          that.clearTimeout,
          that.NativeModules,
          that._apiList,
          that.sharedConsole,
          that.Component.bind(tt),
          params?.ReactLynx,
          that.nativeAppId,
          that.Behavior.bind(tt),
          LynxJSBI,
          that.lynx,
          undefined, // window
          undefined, // document
          undefined, // frames
          undefined, // self
          undefined, // location
          undefined, // navigator
          undefined, // localStorage
          undefined, // history
          undefined, // Caches
          undefined, // screen
          undefined, // alert
          undefined, // confirm
          undefined, // prompt
          that.lynx.fetch, // fetch
          undefined, // XMLHttpRequest
          undefined, // WebSocket
          undefined, // webkit
          undefined, // Reporter
          undefined, // print
          undefined, // global
          that.requestAnimationFrame,
          that.cancelAnimationFrame
        );
        module.exports = _module.exports || res;
      }
    }
    return module.exports;
  }

  define(path: string, factory: AMDFactory, entryName?: string) {
    entryName = entryName ? entryName : DEFAULT_ENTRY;
    if (!this.modules[entryName]) {
      this.modules[entryName] = {};
    }
    this.modules[entryName][path] = {
      hasRun: false,
      factory: factory.bind(this),
    };
  }

  loadScript<T>(
    url: string,
    options?: { bundleName?: string; useModuleWrapper?: boolean }
  ): T {
    const { bundleName = DEFAULT_ENTRY, useModuleWrapper = false } =
      options || {};
    const cacheKey = this.getLoadScriptCacheKey(
      url,
      bundleName,
      this.params.srcName,
      true
    );
    let exports: BundleInitReturnObj | object = tryGetLoadScriptCache(cacheKey);
    if (this.shouldUseModuleCache() && exports) {
      this.moduleCacheMonitor?.hit(1, cacheKey, this.nativeApp);
    }
    if (!this.shouldUseModuleCache() || !exports) {
      let maybeExports = this.lynx.getNativeLynx().loadScript(url, options);
      if (maybeExports && typeof (maybeExports as any).init === 'function') {
        exports = maybeExports as BundleInitReturnObj;
      } else if (
        useModuleWrapper &&
        maybeExports &&
        typeof maybeExports === 'function'
      ) {
        exports = maybeExports;
      } else {
        return maybeExports as T;
      }
    }

    if (useModuleWrapper) {
      const result = this.executeModule<T>(exports as Function, url);
      this.addLoadScriptCache(cacheKey, exports as Function);
      return result;
    } else {
      return this._$executeInit<T>(exports as BundleInitReturnObj, {
        path: url,
        entryName: options?.bundleName,
        shouldCacheFactory: false,
        cacheKey: cacheKey,
      });
    }
  }

  /** @internal Executes a module factory with the current app bindings. */
  executeModule<T>(factory: Function, url: string): T {
    const module = { exports: {} };
    const args = [
      inRequire.call(this, url),
      module,
      module.exports,
      this.setTimeout,
      this.setInterval,
      this.clearInterval,
      this.clearTimeout,
      this.NativeModules,
      this.sharedConsole,
      this.nativeAppId,
      LynxJSBI,
      this.lynx,
      this.requestAnimationFrame,
      this.cancelAnimationFrame,
      this.lynx.fetch,
    ];
    factory.apply(module.exports, args);
    return module.exports as T;
  }

  /**
   * Call By Native js_app
   * @internal
   * @param module
   * @param method
   * @param args
   */
  callFunction(module: string, method: string, args?: unknown[]): void {
    try {
      const moduleMethods = this.getJSModule(module);
      if (typeof moduleMethods[method] === 'function') {
        moduleMethods[method].apply(moduleMethods, args);
      }
    } catch (e) {
      this.handleUserError(e, { by: `${module}.${method}` });
    }
  }

  /**
   * Call By Native js_app
   * @internal
   * @param {never} _ Used for backward compatiblity, DO NOT USE.
   * @param {Error} error the Error object emit by native.
   */
  onAppError(_: never, error: Error): void {
    this.handleInternalError(error);
  }

  saveDynamicComponentExports(componentUrl, moduleExports) {
    this.dynamicComponentExports[componentUrl] = moduleExports;
  }

  getDynamicComponentExports(componentUrl) {
    return this.dynamicComponentExports[componentUrl];
  }

  Component(...args: unknown[]): void {}

  Card(...args: unknown[]): void {}

  Behavior?(...args: unknown[]): void {}

  /**
   * @param setTimeout
   */
  wrapReport(setTimeout: Function, desc: string) {
    const that = this;

    function wrapReport(fn: Function) {
      return function wrapReportInner(...args: any[]) {
        try {
          return fn.apply(this, args);
        } catch (e) {
          that.handleUserError(e, { by: desc });
        }
      };
    }

    return function WrapTimeout(fn: Function, ...args: any[]) {
      return Function.prototype.apply.call(setTimeout, undefined, [
        wrapReport(fn),
        ...args,
      ]);
    };
  }

  setupPromise(
    setTimeout: LynxSetTimeout,
    clearTimeout: LynxClearTimeout,
    lynx: NativeLynxProxy
  ) {
    const nativeAppId = this.nativeAppId;
    const pageGlobal = this.pageGlobal;
    const onUnhandled = (_id: number, reason: Error) => {
      try {
        if (reason) {
          if (!reason.stack) {
            reason = new Error(JSON.stringify(reason));
          }
          reason.name = 'unhandled rejection';

          const app = pageGlobal.multiApps[nativeAppId] as BaseApp | undefined;
          if (app) {
            app.handleUserError(reason);
          }
        }
      } catch (err) {
        // just ignore
      }
    };

    const PromiseConstructor = getPromiseMaybePolyfill(
      setTimeout,
      onUnhandled,
      clearTimeout,
      lynx.queueMicrotask,
      this._params?.pageConfigSubset?.enableMicrotaskPromisePolyfill ?? false
    );
    this.resolvedPromise = PromiseConstructor.resolve();
    return PromiseConstructor;
  }

  protected addInternalEventListener(
    contextProxyType: ContextProxyType,
    type: string,
    listener: (event: MessageEvent) => void
  ) {
    this.contextProxyTypeToMethod[contextProxyType]().addEventListener(
      type,
      listener
    );
    this.removeInternalEventListenersCallbacks.push(() => {
      this.contextProxyTypeToMethod[contextProxyType]().removeEventListener(
        type,
        listener
      );
    });
  }

  protected addInternalEventListeners() {
    if (!this.contextProxyTypeToMethod) {
      this.contextProxyTypeToMethod = {
        [ContextProxyType.CoreContext]: () => this.lynx.getCoreContext(),
        [ContextProxyType.DevTool]: () => this.lynx.getDevtool(),
        [ContextProxyType.JSContext]: () => this.lynx.getJSContext(),
        [ContextProxyType.UIContext]: () => this.lynx.getUIContext(),
        [ContextProxyType.Native]: () => this.lynx.getNative(),
        [ContextProxyType.Engine]: () => this.lynx.getEngine(),
      };
    }

    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_NATIVE_APP_READY,
      () => {
        this.onNativeAppReady();
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.NOTIFY_GLOBAL_PROPS_UPDATED,
      (event: MessageEvent) => {
        this.updateGlobalProps(event.data);
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_LIFECYCLE_EVENT,
      (event: MessageEvent) => {
        this.OnLifecycleEvent(event.data);
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_APP_FIRST_SCREEN,
      () => {
        this.onAppFirstScreen();
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_DYNAMIC_JS_SOURCE_PREPARED,
      (event: MessageEvent) => {
        nativeGlobal.loadDynamicComponent(this, event.data);
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_APP_ENTER_FOREGROUND,
      () => {
        this.onAppEnterForeground();
      }
    );
    this.addInternalEventListener(
      ContextProxyType.CoreContext,
      MessageEventType.ON_APP_ENTER_BACKGROUND,
      () => {
        this.onAppEnterBackground();
      }
    );
  }

  private __removeInternalEventListeners = () => {
    this.removeInternalEventListenersCallbacks.forEach((f) => {
      f();
    });
  };

  private getLoadScriptCacheKey(
    path: string,
    entryName?: string,
    templateUrl?: string,
    ignoreConfig: boolean = false
  ): string | undefined {
    if (
      !templateUrl ||
      !this.shouldUseModuleCache() ||
      (!this.params?.pageConfigSubset?.enableReuseLoadScriptExports &&
        !ignoreConfig)
    ) {
      return undefined;
    }
    let cacheKey = (entryName ? entryName : DEFAULT_ENTRY) + path;
    if (isTemplateScript(path)) {
      cacheKey = templateUrl + cacheKey;
    }
    return cacheKey;
  }

  private addLoadScriptCache(
    cacheKey: string | undefined,
    exports: BundleInitReturnObj | undefined | Function
  ) {
    if (!cacheKey || !exports) return;
    if (BaseApp._$loadScriptCache[cacheKey] !== exports) {
      this.moduleCacheMonitor?.insert(1, cacheKey, this.nativeApp);
    }
    BaseApp._$loadScriptCache[cacheKey] = exports;
  }

  /**
   * Whether this App is the standalone runtime of its JS context: a
   * background runtime not attached to any LynxView, which outlives every
   * card. {@link StandaloneApp} overrides this.
   */
  protected _$isStandaloneApp(): boolean {
    return false;
  }

  /**
   * Publishes the standalone runtime's global APIs on the JS context, or picks
   * up the ones already published. Returns undefined when this card does not
   * share modules.
   *
   * @throws {InternalRuntimeError} when this card shares modules but the host
   * created no standalone runtime.
   */
  private _$setupStandaloneRuntime(): StandaloneRuntimeGlobals | undefined {
    if (this._$isStandaloneApp()) {
      return (nativeGlobal._$standaloneRuntime = {
        setTimeout: this.nativeApp.setTimeout,
        clearTimeout: this.nativeApp.clearTimeout,
        setInterval: this.nativeApp.setInterval,
        clearInterval: this.nativeApp.clearInterval,
        requestAnimationFrame: (callback: () => void) =>
          this.nativeApp.requestAnimationFrame(callback),
        cancelAnimationFrame: (animationId: number) =>
          this.nativeApp.cancelAnimationFrame(animationId),
        NativeModules: this.nativeApp.nativeModuleProxy,
      });
    }
    if (!this._$shouldShareModules()) {
      return undefined;
    }
    const standalone = nativeGlobal._$standaloneRuntime;
    if (!standalone) {
      throw new InternalRuntimeError(
        'enableLynxGroupModuleSharing needs a standalone runtime in the ' +
          'LynxGroup, but the host created none'
      );
    }
    return standalone;
  }

  private shouldUseModuleCache(): boolean {
    return NODE_ENV !== 'development' && !this.isModuleCacheDisabled();
  }

  /**
   * Whether module exports are shared across the cards of this JS context.
   * Cards that leave the page config off neither read nor write the shared
   * cache, so mixing opted-in and opted-out cards in one group keeps the
   * opted-out ones on their own module instances.
   */
  private _$shouldShareModules(): boolean {
    // The standalone app is the context's own runtime rather than a card, so
    // the modules it loads are the ones cards are meant to share.
    return (
      this._$isStandaloneApp() ||
      Boolean(this.params.pageConfigSubset?.enableLynxGroupModuleSharing)
    );
  }

  private isModuleCacheDisabled(): boolean {
    // Installed by native on the page context, so it must be read off the page
    // realm rather than through a bare global reference (which would resolve
    // against the realm corejs was evaluated in).
    return this.pageGlobal.__lynxDisableModuleCache === true;
  }

  /**
   *  override by subclass
   * @param newData
   */
  updateGlobalProps(newData: object): void {}

  /**
   *  override by subclass
   * @param newData
   */
  OnLifecycleEvent(
    args: [
      string,
      LifeEvent | LifeEvent[],
      {
        props?: Record<string, unknown>;
        initData?: Record<string, unknown>;
        dataset?: Record<string, string>;
        id?: string;
        className?: string;
        parentId?: string;
        path?: string;
        entryName?: string;
        /**
         * additional arguments like forceFlush for SSR can be put here
         */
        [key: string]: unknown;
      }
    ]
  ): void {}

  /**
   *  override by subclass
   * @param newData
   */
  onNativeAppReady(): void {}

  /**
   *  override by subclass
   * @param newData
   */
  onAppFirstScreen(): void {}

  /**
   *  override by subclass
   * @param newData
   */
  onAppEnterBackground(): void {}

  /**
   *  override by subclass
   * @param newData
   */
  onAppEnterForeground(): void {}

  abstract createLynx(
    nativeLynx: NativeLynxProxy,
    promiseCtor: PromiseConstructor
  ): LynxImpl;
}

function pathProcess(path: string): string {
  const match = path.match(/(.*)\/([^/]+)?$/);
  return match?.[1] ? match[1] : './';
}

function inRequire(path: string): Function {
  const that = this;
  const pwd = pathProcess(path);

  return function (path) {
    const t = [];
    const r = `${pwd}/${path}`.split('/');
    const i = r.length;

    if (typeof path !== 'string') {
      throw new Error('require args must be a string');
    }
    for (let o = 0; o < i; ++o) {
      const a = r[o];
      if (a !== '' && a !== '.') {
        if (a === '..') {
          if (t.length === 0) {
            throw new Error(
              `can't find module ${path} in app: ${that._nativeApp.id}`
            );
          }
          t.pop();
        } else {
          o + 1 < i && r[o + 1] === '..' ? o++ : t.push(a);
        }
      }
    }
    let c = t.join('/');
    /* eslint-disable no-return-assign */
    /* eslint-disable no-sequences */
    return c.endsWith('.js') || (c += '.js'), that.require(c);
  };
}

function isTemplateScript(path: string): boolean {
  return (
    path === APP_SERVICE_NAME ||
    path.startsWith('/') ||
    path.startsWith('lynx_assets')
  );
}

function tryGetLoadScriptCache(
  cacheKey: string | undefined
): BundleInitReturnObj | undefined | Function {
  if (!cacheKey) {
    return undefined;
  }
  return BaseApp._$loadScriptCache[cacheKey];
}
