// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import lynx from 'liblynx.so';
import { EmbeddedView } from './LynxViewGroup';
import { LynxError } from './LynxError';
import { LynxErrorLevel, LynxSubErrorCode } from './gen/LynxSubErrorCode';
import { LynxViewClient } from './LynxViewClient';
import { LynxExtraTiming } from './performance/timing/LynxExtraTiming';
import { LynxResourceProvider } from '../provider/LynxResourceProvider';
import { EmbeddedMode, LynxView, ThreadStrategyForRendering } from './LynxView';
import { LynxBackgroundRuntimeOptions } from '../jsbridge/LynxBackgroundRuntimeOptions';
import { LynxEnv } from './LynxEnv';
import { resolveCanvasGroupID } from '../jsbridge/CanvasGroup';
import { TemplateBundle } from './TemplateBundle';
import { TemplateData } from './MetaData';
import { SessionStorageCallback } from './SessionStorage';
import { LynxDevTool } from '../devtool_wrapper/LynxDevTool';
import { PerformanceController } from './performance/PerformanceController';
import { convertModuleArgs, LynxModuleManager, SendableLynxModuleManager } from '../jsbridge/LynxModuleManager';
import { LynxLepusModule } from '../lepus/LynxLepusModule';
import { LLog } from '../base/LLog';
import { LynxElement, LynxElementCallback, LynxElementOwner } from './LynxElement';
import { LynxLogContext } from './LynxLogContext';
import { LynxViewInsets } from './LynxViewInsets';
import { LynxContext } from './LynxContext';
import { LynxHostScriptViewHooks } from './LynxHostScriptViewHooks';

const TAG = 'LynxTemplateRenderer';


export class LynxTemplateRenderer extends lynx.LynxTemplateRenderer {
  private logContext: LynxLogContext;
  private clients: LynxViewClient[];
  private url?: string;
  private perfController?: PerformanceController;
  private providers: (LynxResourceProvider | undefined)[];
  private isHostRenderer: boolean;
  private enableJSRuntime: boolean;
  private shouldSendEventToMainThreadEnabled: boolean = true;
  private readonly threadMode: ThreadStrategyForRendering;
  private backgroundRuntimeOptions: LynxBackgroundRuntimeOptions;
  canvasGroupID?: string;
  private lynxView?: LynxView;
  private lynxDevTool?: LynxDevTool;
  private moduleManager: LynxModuleManager;
  private sendableModuleManager: SendableLynxModuleManager;
  private readonly enableMultiAsyncThread: boolean;
  private readonly embeddedMode: EmbeddedMode;
  private readonly debuggable: boolean;
  private enablePendingJsTask: boolean = false;
  private hasDestroyed = false;
  embeddedView?: EmbeddedView;
  private displayInfo = LynxEnv.getDisplayInfo().clone();
  private currentInsets = new LynxViewInsets();

  constructor(viewId: number, clients: LynxViewClient[], providers: (LynxResourceProvider | undefined)[],
    isHostRenderer: boolean,
    threadMode: ThreadStrategyForRendering,
    backgroundRuntimeOptions: LynxBackgroundRuntimeOptions,
    lynxView: LynxView,
    enableJSRuntime: boolean,
    moduleManager: LynxModuleManager,
    sendableModuleManager: SendableLynxModuleManager,
    enableMultiAsyncThread?: boolean,
    enablePendingJsTask?: boolean,
    screenSize?: Size,
    embeddedMode: EmbeddedMode = EmbeddedMode.UNSET,
    debuggable: boolean = false) {
    super();
    this.logContext = LynxLogContext.forView(viewId);
    this.clients = clients;
    this.providers = providers;
    this.isHostRenderer = isHostRenderer;
    this.enableJSRuntime = enableJSRuntime;
    this.threadMode = threadMode;
    this.backgroundRuntimeOptions = new LynxBackgroundRuntimeOptions(backgroundRuntimeOptions);
    this.nativeAttach(LynxEnv.getDensity());
    this.lynxView = lynxView;
    this.moduleManager = moduleManager;
    this.sendableModuleManager = sendableModuleManager;
    this.enableMultiAsyncThread = enableMultiAsyncThread ?? true;
    this.enablePendingJsTask = enablePendingJsTask ?? false;
    this.embeddedMode = embeddedMode;
    this.debuggable = debuggable;
    if (screenSize) {
      LLog.i(TAG, `screen size, w: ${screenSize.width}, h: ${screenSize.height}`);
      this.displayInfo.updateDisplayInfo(screenSize.width, screenSize.height);
    } else {
      LLog.i(TAG, `display info, w: ${this.displayInfo.screenWidth}, h: ${this.displayInfo.screenHeight}`);
    }
  }

  reset(uiDelegate: number[], perfController: PerformanceController, lynxContext?: LynxContext,
    canvasGroupRequested: boolean = false) {
    this.perfController = perfController;
    this.embeddedView?.detach();
    this.embeddedView = this.lynxView?.lynxViewGroup && lynxContext ?
      new EmbeddedView(this.lynxView.lynxViewGroup.executor, this.moduleManager, lynxContext) : undefined;
    const group = this.backgroundRuntimeOptions.lynxGroup;
    const whiteBoard = group?.getWhiteBoard();
    this.canvasGroupID = resolveCanvasGroupID(group, canvasGroupRequested, !!this.lynxView?.backgroundRuntime);
    if (this.canvasGroupID) {
      LLog.i(TAG, 'Using Canvas group ' + this.canvasGroupID);
    }
    const nativePerfController =
      (this.embeddedMode & EmbeddedMode.EMBEDDED_MODE_BASE) > 0
        ? undefined
        : this.perfController.native;
    this.nativeReset(uiDelegate, this.providers, this.displayInfo.screenWidth, this.displayInfo.screenHeight,
      this.isHostRenderer, nativePerfController, this.threadMode,
      this.canvasGroupID ?? this.backgroundRuntimeOptions.getGroupID(),
      this.backgroundRuntimeOptions.getJSGroupThreadName(),
      this.backgroundRuntimeOptions.useQuickJSEngine(),
      this.backgroundRuntimeOptions.enableJSGroupThread(),
      this.backgroundRuntimeOptions.getPreloadJSPath(),
      this.backgroundRuntimeOptions.enableBytecode, this.backgroundRuntimeOptions.bytecodeSourceUrl,
      this.enableJSRuntime,
      convertModuleArgs(this.moduleManager),
      convertModuleArgs(this.sendableModuleManager), this.lynxView?.backgroundRuntime, whiteBoard,
      this.enableMultiAsyncThread, this.logContext.viewId, this.embeddedMode,
      this.backgroundRuntimeOptions.enableNewShareGroup(),
      this.enablePendingJsTask, this.debuggable, lynxContext, !!this.embeddedView);
  }

  override startLynxRuntime(): void {
    // Once LynxView starts its LynxRuntime, user expects that LynxRuntime is
    // always running. Reload/load operations shouldn't enable PendingJsTask.
    this.enablePendingJsTask = false;
    super.startLynxRuntime();
  }

  getLogContext(): LynxLogContext {
    return this.logContext;
  }

  onLogContextUpdated(viewId: number, engineId: number, runtimeId: number): void {
    this.logContext = new LynxLogContext(viewId, engineId, runtimeId);
  }

  aboutToDisappear() {
    if (this.lynxView) {
      this.lynxDevTool?.destroy(this.lynxView);
    }
    this.embeddedView?.detach();
    this.embeddedView = undefined;
    this.nativeDetach();
    this.hasDestroyed = true;
    this.clients.forEach(client => client.onDestroy());
    this.lynxView = undefined;
  }

  // Called by native, EmbedderEngineClient
  onLoaded(url: string) {
    this.url = url;
    this.embeddedView?.onTemplateLoaded(this.embeddedMode);
    this.clients.forEach(client => client.onLoadSuccess(url));
    LynxHostScriptViewHooks.notifyLifecycle(this.logContext.viewId, 'loadSuccess');
    if (this.lynxView) {
      this.lynxDevTool?.onLoaded(this.lynxView);
    }
    this.lynxView?.logBox?.onLoaded(url);
  }

  onReloadTemplate() {
    this.lynxView?.prepareForLoadTemplate();
    this.lynxView?.loadTemplate();
  }

  onRuntimeReady() {
    this.clients.forEach(client => client.onRuntimeReady());
  }

  onDataUpdated() {
    this.clients.forEach(client => client.onDataUpdated());
    LynxHostScriptViewHooks.notifyLifecycle(this.logContext.viewId, 'dataUpdated');
  }

  onUpdateDataWithoutChange() {
    this.clients.forEach(client => client.onUpdateDataWithoutChange());
    LynxHostScriptViewHooks.notifyLifecycle(this.logContext.viewId, 'dataUpdated');
  }

  onPageChanged(isFirstScreen: boolean) {
    if (isFirstScreen) {
      this.embeddedView?.onFirstScreen();
      this.clients.forEach(client => client.onFirstScreen());
      LynxHostScriptViewHooks.notifyLifecycle(this.logContext.viewId, 'firstScreen');
    } else {
      this.clients.forEach(client => client.onPageUpdate());
      LynxHostScriptViewHooks.notifyLifecycle(this.logContext.viewId, 'pageUpdate');
    }
  }

  onShouldSendEventToMainThreadChanged(enable: boolean) {
    this.shouldSendEventToMainThreadEnabled = enable;
  }

  override shouldSendEventToMainThread(): boolean {
    return !this.hasDestroyed && this.shouldSendEventToMainThreadEnabled;
  }

  onLynxEvent(event: Record<string, Object>): void {
    const method = event['method'];
    if (typeof method === 'string' && method.length > 0) {
      this.embeddedView?.onEvent(method, event['args']);
    }
  }

  sendGlobalEvent(name: string, params: Object[]) {
    if (this.hasDestroyed) {
      return;
    }
    this.embeddedView?.sendGlobalEvent(name, params);
    if (this.enableJSRuntime) {
      this.callJSFunction('GlobalEventEmitter', 'emit', [name, params]);
    }
    // Submit BTS before preparing the direct MTS event.
    if (!this.hasDestroyed && !this.shouldSendEventToMainThread()) {
      this.sendGlobalEventToMTS(name, params);
    }
  }

  onFirstLoadPerfReady(perf: Record<number, number>, perfTiming: Record<number, string>) {
  }

  onUpdatePerfReady(perf: Record<number, number>, perfTiming: Record<number, string>) {
  }

  onErrorOccurred(level: string, errorCode: number, message: string, suggestion: string,
    customInfo: Record<string, string>, logboxOnly: boolean, rootCause: string = '') {
    let err = new LynxError(LynxErrorLevel[level], errorCode, message, suggestion, LynxError.NATIVE_ERROR,
      customInfo ?? ({} as Record<string, string>));
    err.setRootCause(rootCause);
    this.dispatchError(err, logboxOnly);
  }

  private dispatchError(error: LynxError, logboxOnly: boolean) {
    error.setTemplateUrl(this.url);
    this.lynxView?.logBox?.reportError(error);
    if (logboxOnly) {
      return;
    }
    LynxHostScriptViewHooks.notifyLifecycle(
      this.logContext.viewId, 'error', error.getErrorCode(), error.getSummaryMessage());
    this.clients.forEach(client => {
      client.onReceivedError(error);
    });
  }

  getDevTool() {
    return this.lynxDevTool;
  }

  prepareDevTool(embedderProxy: number[]) {
    const runtimeDevTool = this.lynxView?.backgroundRuntime?.getDevTool?.();
    if (runtimeDevTool) {
      this.lynxDevTool = runtimeDevTool;
      this.lynxDevTool.attachProxy(embedderProxy);
      return;
    }
    if (!this.lynxDevTool) {
      this.lynxDevTool = new LynxDevTool(embedderProxy, this.debuggable);
    }
  }

  //TODO(zhengyuwei.123): Optimize this implementation to use ModuleFactory instead of moduleManager.
  initNativeSetModule(moduleManager: number[]) {
    if (this.lynxDevTool) {
      this.lynxDevTool.initDevToolSetModule(moduleManager);
    }
  }

  onThemeUpdatedByJs(theme: Record<string, string>) {
  }

  createTemplateBundle(): TemplateBundle {
    return new TemplateBundle(0);
  }

  onTemplateBundleReady(bundle: TemplateBundle, errMsg: string) {
    bundle.setErrMsg(errMsg);
    this.embeddedView?.onBundleReady(bundle);

    this.clients.forEach(client => {
      client.onTemplateBundleReady(bundle);
    })
  }

  setTiming(timestamp: number, timingKey: string, pipelineID: string = '') {
    this.perfController?.setTiming(timestamp, timingKey, pipelineID);
  }

  markTiming(timingKey: string, pipelineID: string = '') {
    this.perfController?.markTiming(timingKey, pipelineID);
  }

  setExtraTiming(extraTiming: LynxExtraTiming) {
    this.perfController?.setExtraTiming(extraTiming);
  }

  initScreenMetrics() {
    super.updateScreenMetrics(this.displayInfo.screenWidth, this.displayInfo.screenHeight, LynxEnv.getDensity());
  }

  setWindowInfo(windowId: number, windowLeft: number, windowTop: number): void {
    this.nativeSetWindowInfo(windowId, windowLeft, windowTop);
  }

  override updateScreenMetrics(width: number, height: number) {
    LLog.i(TAG, `updateScreenMetrics, w: ${width}, h: ${height}`);
    if (width != this.displayInfo.screenWidth || height != this.displayInfo.screenHeight) {
      this.displayInfo.updateDisplayInfo(width, height);
      super.updateScreenMetrics(width, height, LynxEnv.getDensity());
    }
  }

  updateViewInsets(update: LynxViewInsets): void {
    if (this.hasDestroyed || update.isEmpty()) return;
    this.updateInsetsSnapshot(this.currentInsets.merge(update));
  }

  /** @internal Installs the complete snapshot, including empty state during engine reuse. */
  updateInsetsSnapshot(insets: LynxViewInsets): void {
    if (this.hasDestroyed) return;
    this.currentInsets = insets.copy();
    // TODO(insets): submit currentInsets to native and publish __InsetsChanged
    // once the native bridge lands.
  }

  setEnableBytecode(enable: boolean, sourceUrl: string) {
    if (enable === this.backgroundRuntimeOptions.enableBytecode &&
      sourceUrl === this.backgroundRuntimeOptions.bytecodeSourceUrl) {
      return;
    }
    this.backgroundRuntimeOptions.enableBytecode = enable;
    this.backgroundRuntimeOptions.bytecodeSourceUrl = sourceUrl;
    this.nativeSetEnableBytecode(enable, sourceUrl);
  }

  getAllJsSource(): Record<string, string> {
    return this.nativeGetAllJsSource();
  }

  takeHeapSnapshot(outputFile: string, callback: (error?: string) => void,
    type: 'mts' | 'bts_page' | 'bts_vm'): void {
    this.nativeTakeHeapSnapshot(outputFile, callback, type);
  }

  getAllJsSourceAsync(callback: (source: Record<string, string>) => void): void {
    this.nativeGetAllJsSourceAsync((source: Record<string, string>) => {
      callback(source ?? {});
    });
  }

  isDestroyed(): boolean {
    return this.hasDestroyed;
  }

  public registerLazyBundle(url: string, bundle: TemplateBundle): boolean {
    let errorMessage: string | undefined;
    let rootCause: string | undefined;
    if (!url) {
      errorMessage = 'url is empty';
    } else if (!bundle) {
      errorMessage = 'bundle is null';
    } else if (!bundle.isValid()) {
      errorMessage = 'bundle is invalid';
      rootCause = bundle.getErrorMessage();
    } else if (this.isDestroyed()) {
      return false;
    } else if (!super.registerLazyBundle(url, bundle)) {
      errorMessage = 'input bundle is not from a valid template bundle.';
    }

    if (!errorMessage) {
      return true;
    }

    const customInfo: Record<string, Object> = { 'component_url': url };
    if (rootCause) {
      customInfo['root_cause'] = rootCause;
    }
    this.dispatchError(LynxError.createLynxError(
      LynxSubErrorCode.E_LAZY_BUNDLE_LOAD_BAD_BUNDLE,
      errorMessage,
      customInfo), false);
    return false;
  }

  setPlatformConfig(config: string) {
    this.nativeSetPlatformConfig(config);
  }

  getLynxElementRoot(callback?: LynxElementCallback<LynxElement | null>): void {
    if (!callback) {
      return;
    }
    new LynxElementOwner(this).getRoot(callback);
  }

  setSessionStorageItem(key: string, value: TemplateData): void {
    if (!key || !value) {
      return;
    }
    this.nativeSetSessionStorageItem(key, value.getDataForNative());
  }

  getSessionStorageItem(key: string, callback: SessionStorageCallback) {
    if (!key || !callback) {
      return;
    }
    this.nativeGetSessionStorageItem(key, callback);
  }

  subscribeSessionStorage(key: string, callback: SessionStorageCallback): number {
    if (!key || !callback) {
      return -1;
    }
    return this.nativeSubscribeSessionStorage(key, callback);
  }

  unsubscribeSessionStorage(key: string, listenerId: number) {
    if (!key || listenerId < 0) {
      return;
    }
    this.nativeUnsubscribeSessionStorage(key, listenerId);
  }

  triggerLepusMethod(name: string, args: Record<string, Object>): Object | undefined {
    return LynxLepusModule.triggerLepusBridge(name, args, this, this.moduleManager);
  }

  triggerLepusMethodAsync(name: string, args: Record<string, Object>) {
    LynxLepusModule.triggerLepusBridgeAsync(name, args, this, this.moduleManager);
  }

  override invokeLepusCallback(id: number, entryName: string, args: Object) {
    if (this.hasDestroyed) {
      return;
    }
    super.invokeLepusCallback(id, entryName, args);
  }
}
