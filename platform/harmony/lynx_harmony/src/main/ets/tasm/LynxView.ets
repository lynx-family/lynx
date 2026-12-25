// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import lynx from 'liblynx.so';
import { BusinessError } from '@ohos.base';
import { LLog } from '../base/LLog';
import { LynxTemplateRenderer } from './LynxTemplateRenderer';
import { LynxModuleManager, SendableLynxModuleManager } from '../jsbridge/LynxModuleManager';
import { HarmonyUIRenderer } from './behavior/HarmonyUIRenderer';
import { LynxContext } from './LynxContext';
import { LynxResourceRequest, LynxResourceType } from '../provider/LynxResourceRequest';
import { LynxEnv } from './LynxEnv';
import { MetaData, TemplateData } from './MetaData';
import { BehaviorRegistryMap } from './behavior/Behavior';
import { ModuleClassWrapper, SendableModuleClassWrapper } from '../jsbridge/LynxModule';
import { LynxPipelineInfo, LynxPipelineOrigin, LynxViewClient } from './LynxViewClient';
import { CAPIView } from './behavior/CAPIView';
import { LynxError } from './LynxError';
import { LynxSubErrorCode } from './gen/LynxSubErrorCode';
import { BuilderNode, curves, FrameNode, NodeController, Size, UIContext, window } from '@kit.ArkUI';
import { TraceCategory, TraceEvent } from '../base/TraceEvent';
import { TraceEventDef } from '../base/TraceEventDef';
import { PerformanceController } from './performance/PerformanceController';
import { TimingOption } from './performance/timing/TimingOption';
import { TimingConstants } from './performance/timing/TimingConstants';
import { LynxExtraTiming } from './performance/timing/LynxExtraTiming';
import { LynxUIRenderer } from './LynxUIRenderer';
import { LynxGenericResourceFetcher } from '../provider/LynxGenericResourceFetcher';
import { LynxMediaResourceFetcher } from '../provider/LynxMediaResourceFetcher';
import { LynxTemplateResourceFetcher, TemplateProviderResult } from '../provider/LynxTemplateResourceFetcher';
import { LynxEventReporter } from './eventreport/LynxEventReporter';
import { LynxFetchModule } from '../jsbridge/network/LynxFetchModule';
import { LynxResourceModule } from '../jsbridge/LynxResourceModule';
import { LynxAccessibilityModule } from '../jsbridge/LynxAccessibilityModule';
import { LynxViewGroup } from './LynxViewGroup';
import { LynxBackgroundRuntimeOptions } from '../jsbridge/LynxBackgroundRuntimeOptions';
import { requestsCanvasGroup, resolveCanvasGroupID } from '../jsbridge/CanvasGroup';
import { LynxInfoReporterHelper, LynxTemplateType } from './eventreport/LynxInfoReporterHelper';
import { TemplateBundle } from './TemplateBundle';
import { LynxLoadOption } from './LynxLoadOption';
import { LynxServiceCenter, LynxServiceType } from './service/LynxServiceCenter';
import { ILynxSecurityService, LynxTasmType, SecurityResult } from './service/ILynxSecurityService';
import { LynxSetModule } from '../jsbridge/LynxSetModule';
import { ILynxExtensionService } from './service/ILynxExtensionService';
import { LynxUIRendererCreator } from './LynxUIRendererCreator';
import { url } from '@kit.ArkTS';
import { ILynxTrailService, LynxBackgroundRuntime, LynxResourceLoadInfo } from '../Index';
import { ILogBox } from '../devtool_wrapper/ILogBox';
import { LynxDevTool } from '../devtool_wrapper/LynxDevTool';
import { ILynxDevToolService } from './service/ILynxDevToolService';
import { LynxImageConfig } from './image/LynxImageConfig';
import { registerGlobalLynxModules } from '../library/LynxLibraryRegistry';
import { LynxViewInsets } from './LynxViewInsets';
import { LynxHostScriptViewHooks } from './LynxHostScriptViewHooks';

export enum MeasureMode {
  INDEFINITE = 0,
  DEFINITE = 1,
  AT_MOST = 2
}

export enum ThreadStrategyForRendering {
  ALL_ON_UI = 0,
  MOST_ON_TASM = 1,
}

/**
 * Experimental options for embedded rendering scenarios. Options can be
 * combined with bitwise OR.
 */
export enum EmbeddedMode {
  UNSET = 0,
  // Use lightweight timing and disable standard event reporting.
  EMBEDDED_MODE_BASE = 1 << 0,
  ENGINE_POOL = 1 << 1,
  LAYOUT_IN_ELEMENT = 1 << 2,
  FRAGMENT_LAYER_RENDER = 1 << 3,
  USE_TEXT_SERVICE = 1 << 4,
  // Enable image URL redirection by default in Fragment Layer Render.
  ENABLE_IMAGE_REDIRECTION = 1 << 5,
  EMBEDDED_MODE_ALL = EMBEDDED_MODE_BASE | ENGINE_POOL | LAYOUT_IN_ELEMENT,
}

/**
 * Preferred color scheme for media query evaluation (prefers-color-scheme).
 */
export enum ColorScheme {
  LIGHT = 0,
  DARK = 1,
}

const TAG = 'LynxView';
const DEFAULT_KEYBOARD_AVOID_ANIMATION_DURATION = 300;
const KEYBOARD_ANIMATION_CURVE_PARAM_SIZE = 4;

export interface LynxViewBuilder {
  /** Initial inset categories in screen coordinates, in vp. */
  insets?: LynxViewInsets;
  genericResourceFetcher?: LynxGenericResourceFetcher;
  mediaResourceFetcher?: LynxMediaResourceFetcher;
  templateResourceFetcher?: LynxTemplateResourceFetcher;
  modules?: Map<string, ModuleClassWrapper>;
  sendableModules?: Map<string, SendableModuleClassWrapper>;
  behaviors?: BehaviorRegistryMap;
  screenSize?: Size;
  uiRendererCreator?: LynxUIRendererCreator;
  backgroundRuntime?: LynxBackgroundRuntime;
  platformConfig?: string;
  clients?: LynxViewClient[];
  fitContentWidth?: boolean;
  fitContentHeight?: boolean;
  experimentalFixFitContent?: boolean;
  skipOffTreeViewportUpdate?: boolean;
  onCreate?: (context: LynxContext) => void;
  onReuse?: (context: LynxContext) => boolean;
  beforeLoadTemplate?: (context: LynxContext) => void;
  threadMode?: ThreadStrategyForRendering;
  backgroundRuntimeOptions?: LynxBackgroundRuntimeOptions;
  enableAirStrictMode?: boolean;
  lynxImageConfig?: LynxImageConfig;
  fontScale?: number;
  colorScheme?: ColorScheme;
  enableMultiAsyncThread?: boolean;
  embeddedMode?: EmbeddedMode;
  lynxViewGroup?: LynxViewGroup;
  /**
   * Defers Lynx JS runtime initialization until LynxContext.startLynxRuntime() is called.
   */
  enablePendingJsTask?: boolean;
  /**
   * Enables page-level debugging for this LynxView. It takes effect only when
   * LynxEnv.isLynxDebugEnabled() is true. When DevTool is not globally enabled,
   * only the CDP domains activated by DevToolSettings are available.
   */
  debuggable?: boolean;
}

@Builder
function buildLynxView(params: ESObject) {
  CAPIView({
    renderer: params.renderer as HarmonyUIRenderer
  })
    .width('100%')
    .height(params.fitContentHeight ? 'auto' : '100%')
    .id((params.renderer as HarmonyUIRenderer).uiOwner.getId())
    .accessibilityLevel('no')
}

export abstract class LynxNodeController extends NodeController {
  renderer?: LynxUIRenderer;
  fitContentHeight?: boolean;
  builderNode: BuilderNode<[ESObject]> | undefined | null;

  updateNode(renderer: LynxUIRenderer, fitContentHeight: boolean) {
    this.dispose();
    this.renderer = renderer;
    this.fitContentHeight = fitContentHeight;
    this.rebuild();
  }

  dispose() {
    this.renderer = undefined;
    this.builderNode?.dispose();
    this.builderNode = undefined;
  }
}

/**
 * CAPINodeController is used to build CAPIView for LynxView.
 * Use BuilderNode to create dynamically.
 */
class CAPINodeController extends LynxNodeController {
  override makeNode(uiContext: UIContext): FrameNode | null {
    if (!this.renderer) {
      return null;
    }
    if (!this.builderNode) {
      this.builderNode = new BuilderNode<[ESObject]>(uiContext);
      this.builderNode.build(wrapBuilder<[ESObject]>(buildLynxView), {
        fitContentHeight: this.fitContentHeight,
        renderer: this.renderer,
      });
    }
    return this.builderNode.getFrameNode();
  }
}

@Component
export struct LynxView {
  insets?: LynxViewInsets;
  private currentInsets?: LynxViewInsets;

  private getInsetsSnapshot(): LynxViewInsets {
    if (this.currentInsets === undefined) {
      this.currentInsets = this.insets?.copy() ?? new LynxViewInsets();
    }
    return this.currentInsets;
  }

  updateInsets(update: LynxViewInsets): void {
    if (update.isEmpty()) return;
    this.currentInsets = this.getInsetsSnapshot().merge(update);
    this.templateRenderer?.updateInsetsSnapshot(this.currentInsets);
  }
  private readonly viewId: number = lynx.generateViewId();
  genericResourceFetcher?: LynxGenericResourceFetcher;
  mediaResourceFetcher?: LynxMediaResourceFetcher;
  templateResourceFetcher?: LynxTemplateResourceFetcher;
  modules: Map<string, ModuleClassWrapper> = new Map();
  sendableModules: Map<string, SendableModuleClassWrapper> = new Map();
  metaData: MetaData = new MetaData();
  behaviors: BehaviorRegistryMap = new Map();
  url: string = '';
  screenSize?: Size;
  buffer?: ArrayBuffer;
  templateBundle?: TemplateBundle;
  loadOption?: LynxLoadOption;
  uiRendererCreator?: LynxUIRendererCreator;
  backgroundRuntime?: LynxBackgroundRuntime;
  @StorageLink('lynxWindowStage') windowStage: window.WindowStage | undefined = undefined;
  /**
   * URL for LynxView, which will be parsed by ILynxTrailService in building LynxView.
   */
  uri?: url.URL;
  /**
   * Platform config to change page config on ets
   */
  platformConfig?: string;
  logBox: ILogBox | null = null;
  private nodeController?: LynxNodeController;
  clients: LynxViewClient[] = [];
  @Prop fitContentWidth: boolean = false;
  @Prop fitContentHeight: boolean = false;
  //TODO(chengjunnan): This is an issue with OpenHarmony.
  // We have introduced an experimental switch as a temporary workaround for the abnormal layout problem in the waterfall flow scenario.
  // This switch will be removed once OpenHarmony is fixed. Please avoid using it unnecessarily.
  experimentalFixFitContent?: boolean = false;
  // TODO(yangguangzhao): Skip viewport update when the node is off the main tree. 
  // Disabled by default because the underlying API requires a higher SDK version and may break existing behavior.
  // Remove this switch and enable unconditionally once verified stable in production.
  skipOffTreeViewportUpdate?: boolean = false;
  private perfController?: PerformanceController;
  private uiRenderer?: LynxUIRenderer;
  private templateRenderer?: LynxTemplateRenderer;
  private canvasGroupRequested: boolean = false;
  private context: LynxContext = new LynxContext();
  private moduleManager: LynxModuleManager = new LynxModuleManager(this.context);
  private sendableModuleManager: SendableLynxModuleManager = new SendableLynxModuleManager();
  private currentWindow?: window.Window;
  private windowEventCallback?: (type: window.WindowEventType) => void;
  private enableLogBox: boolean = false;
  private keyboardHeightChangeCallback?: (height: number) => void;
  private keyboardWillShowCallback?: (keyboardInfo: window.KeyboardInfo) => void;
  private keyboardWillHideCallback?: (keyboardInfo: window.KeyboardInfo) => void;
  private pendingKeyboardAnimationOption?: AnimateParam;
  private activeKeyboardAnimationOption?: AnimateParam;
  private loadingID: number = 0;
  private fontScale: number = 1.0;
  private colorScheme: ColorScheme = ColorScheme.LIGHT;
  private enableMultiAsyncThread: boolean = true;
  private enablePendingJsTask: boolean = false;
  onCreate: (context: LynxContext) => void = ((context: LynxContext) => {
  });
  onReuse: (context: LynxContext) => boolean = ((context: LynxContext) => {
    return true;
  });
  beforeLoadTemplate: (context: LynxContext) => void = ((context: LynxContext) => {
  });
  @State rootSize: Size = { width: 0, height: 0 };
  @State translateY: number = 0;
  templateLoaded: boolean = false;
  private measuredSize: Size = { width: 0, height: 0 };
  private hasAppeared: boolean = false;
  threadMode: ThreadStrategyForRendering = ThreadStrategyForRendering.ALL_ON_UI;
  embeddedMode: EmbeddedMode = EmbeddedMode.UNSET;
  lynxViewGroup?: LynxViewGroup;
  debuggable: boolean = false;
  backgroundRuntimeOptions: LynxBackgroundRuntimeOptions = new LynxBackgroundRuntimeOptions();
  enableAirStrictMode? = false;
  lynxImageConfig?: LynxImageConfig;

  initWithBuilder(builder: LynxViewBuilder) {
    this.insets = builder.insets?.copy();
    this.currentInsets = this.insets?.copy();
    this.genericResourceFetcher = builder.genericResourceFetcher;
    this.mediaResourceFetcher = builder.mediaResourceFetcher;
    this.templateResourceFetcher = builder.templateResourceFetcher;
    this.modules = builder.modules ?? new Map();
    this.sendableModules = builder.sendableModules ?? new Map();
    this.behaviors = builder.behaviors ?? new Map();
    this.screenSize = builder.screenSize;
    this.uiRendererCreator = builder.uiRendererCreator;
    this.backgroundRuntime = builder.backgroundRuntime;
    this.platformConfig = builder.platformConfig;
    this.clients = builder.clients ?? [];
    this.fitContentWidth = builder.fitContentWidth ?? false;
    this.fitContentHeight = builder.fitContentHeight ?? false;
    this.experimentalFixFitContent = builder.experimentalFixFitContent ?? false;
    this.skipOffTreeViewportUpdate = builder.skipOffTreeViewportUpdate ?? false;
    if (builder.onCreate !== undefined) {
      this.onCreate = builder.onCreate;
    }
    if (builder.onReuse !== undefined) {
      this.onReuse = builder.onReuse;
    }
    this.beforeLoadTemplate = builder.beforeLoadTemplate ?? ((context: LynxContext) => {
    });
    this.threadMode = builder.threadMode ?? ThreadStrategyForRendering.ALL_ON_UI;
    this.embeddedMode = builder.embeddedMode ?? EmbeddedMode.UNSET;
    this.lynxViewGroup = builder.lynxViewGroup;
    this.debuggable = builder.debuggable ?? false;
    this.backgroundRuntimeOptions = new LynxBackgroundRuntimeOptions(builder.backgroundRuntimeOptions);
    this.enableAirStrictMode = builder.enableAirStrictMode ?? false;
    this.lynxImageConfig = builder.lynxImageConfig;
    this.fontScale = builder.fontScale ?? 1.0;
    this.colorScheme = builder.colorScheme ?? ColorScheme.LIGHT;
    this.enableMultiAsyncThread = builder.enableMultiAsyncThread ?? true;
    this.enablePendingJsTask = builder.enablePendingJsTask ?? false;
    if (this.hasAppeared) {
      LynxServiceCenter.getService<ILynxTrailService>(LynxServiceType.Trail)?.parseLynxView(this);
      this.reInitTemplateRenderer(this.hasLoadSource());
    }
  }

  /**
   * Creates a LynxViewBuilder populated with the current LynxView configuration.
   */
  getLynxViewBuilder(): LynxViewBuilder {
    return {
      insets: this.getInsetsSnapshot().copy(),
      genericResourceFetcher: this.genericResourceFetcher,
      mediaResourceFetcher: this.mediaResourceFetcher,
      templateResourceFetcher: this.templateResourceFetcher,
      modules: this.modules,
      sendableModules: this.sendableModules,
      behaviors: this.behaviors,
      screenSize: this.screenSize,
      uiRendererCreator: this.uiRendererCreator,
      backgroundRuntime: this.backgroundRuntime,
      platformConfig: this.platformConfig,
      clients: this.clients,
      fitContentWidth: this.fitContentWidth,
      fitContentHeight: this.fitContentHeight,
      experimentalFixFitContent: this.experimentalFixFitContent,
      skipOffTreeViewportUpdate: this.skipOffTreeViewportUpdate,
      onCreate: this.onCreate,
      onReuse: this.onReuse,
      beforeLoadTemplate: this.beforeLoadTemplate,
      threadMode: this.threadMode,
      embeddedMode: this.embeddedMode,
      lynxViewGroup: this.lynxViewGroup,
      backgroundRuntimeOptions: this.backgroundRuntimeOptions,
      enableAirStrictMode: this.enableAirStrictMode,
      lynxImageConfig: this.lynxImageConfig,
      fontScale: this.fontScale,
      colorScheme: this.colorScheme,
      enableMultiAsyncThread: this.enableMultiAsyncThread,
      enablePendingJsTask: this.enablePendingJsTask,
      debuggable: this.debuggable,
    };
  }

  // The shared runtime has no per-view actor for extension modules.
  private usesViewRuntime(): boolean {
    return !this.enableAirStrictMode && !this.lynxViewGroup;
  }

  private hasLoadSource(): boolean {
    return !!this.url || !!this.buffer || !!this.templateBundle;
  }

  ensureTemplateRendererAndLoadTemplate() {
    if (!!this.templateRenderer && !this.templateLoaded) {
      this.loadPreparedTemplate();
    } else {
      this.reInitTemplateRenderer();
    }
  }

  private loadPreparedTemplate() {
    this.loadingID++;
    this.updateUrl(this.url);
    this.beforeLoadTemplate(this.context);
    this.loadTemplate();
  }

  reInitTemplateRenderer(shouldLoadTemplate: boolean = true) {
    if (shouldLoadTemplate) {
      this.updateUrl(this.url);
    }
    if (this.perfController) {
      LLog.d(TAG, 'Destroy perfController before re-init template renderer');
      this.perfController.destroy()
      this.perfController = undefined;
    }
    if (this.uiRenderer) {
      LLog.d(TAG, 'Destroy uiRenderer before re-init template renderer');
      this.uiRenderer.aboutToDisappear();
      this.uiRenderer = undefined;
    }
    if (this.templateRenderer) {
      LLog.d(TAG, 'Destroy templateRender before re-init template renderer, url: ' + this.url);
      this.templateRenderer.aboutToDisappear();
    }
    const initStartTiming = new Date().getTime();
    if (this.lynxViewGroup) {
      this.embeddedMode = this.lynxViewGroup.embeddedMode;
      this.backgroundRuntime = undefined;
    }
    if (this.backgroundRuntime) {
      this.backgroundRuntime.moduleFactory.setContext(this.context);
      this.moduleManager = this.backgroundRuntime.moduleFactory;
      this.backgroundRuntimeOptions.merge(this.backgroundRuntime.runtimeOptions);
      this.genericResourceFetcher = this.genericResourceFetcher ?? this.backgroundRuntime.genericResourceFetcher;
      this.mediaResourceFetcher = this.mediaResourceFetcher ?? this.backgroundRuntime.mediaResourceFetcher;
      this.templateResourceFetcher = this.templateResourceFetcher ?? this.backgroundRuntime.templateResourceFetcher;
    } else {
      registerGlobalLynxModules(this.moduleManager);
    }

    this.modules.forEach((v, k) => {
      this.moduleManager.registerModule(k, v);
    });
    this.sendableModules.forEach((v, k) => {
      this.sendableModuleManager.registerModule(k, v);
    });
    const devtoolService = LynxServiceCenter.getService<ILynxDevToolService>(LynxServiceType.DevTool)
    devtoolService?.registerWebSocketModule(this.moduleManager);
    this.moduleManager.registerModule('LynxFetchModule', { moduleClass: LynxFetchModule });
    this.moduleManager.registerModule('LynxSetModule', { moduleClass: LynxSetModule });
    this.moduleManager.registerModule('LynxResourceModule', { moduleClass: LynxResourceModule });
    this.moduleManager.registerModule('LynxAccessibilityModule', { moduleClass: LynxAccessibilityModule });

    this.context.setGenericResourceFetcher(this.genericResourceFetcher);
    this.context.setMediaResourceFetcher(this.mediaResourceFetcher);

    let providers = [this.genericResourceFetcher, this.mediaResourceFetcher, this.templateResourceFetcher];

    this.templateRenderer =
      new LynxTemplateRenderer(this.viewId, this.clients, providers, !this.uiRendererCreator,
        this.uiRendererCreator ? ThreadStrategyForRendering.ALL_ON_UI : this.threadMode,
        this.backgroundRuntimeOptions, this, this.usesViewRuntime(),
        this.moduleManager, this.sendableModuleManager, this.enableMultiAsyncThread, this.enablePendingJsTask,
        this.screenSize, this.embeddedMode, this.debuggable);

    this.templateLoaded = false;
    this.loadingID++;

    this.prepareForLoadTemplate();
    const initEndTiming = new Date().getTime();
    this.templateRenderer.setTiming(initStartTiming * 1000, TimingConstants.CREATE_LYNX_START);
    this.templateRenderer.setTiming(initEndTiming * 1000, TimingConstants.CREATE_LYNX_END);
    if (shouldLoadTemplate) {
      this.beforeLoadTemplate(this.context);
      this.loadTemplate();
    }
  }

  onEnterForeground() {
    this.uiRenderer?.onEnterForeground();
    this.templateRenderer?.onEnterForeground();
  }

  onEnterBackground() {
    this.uiRenderer?.onEnterBackground();
    this.templateRenderer?.onEnterBackground();
  }

  /**
   * @apidoc
   * @brief Pause setTimeout, setInterval, microtasks, requestAnimationFrame and animation vsync of
   * the current `LynxView`, without triggering lifecycle events. Timers which become due while
   * paused run after `resume()`.
   */
  pause() {
    LLog.i(TAG, 'pause, url: ' + this.url);
    this.templateRenderer?.pause();
  }

  /**
   * @apidoc
   * @brief Resume the timers, microtasks, requestAnimationFrame and animation vsync paused by
   * `pause()`.
   */
  resume() {
    LLog.i(TAG, 'resume, url: ' + this.url);
    this.templateRenderer?.resume();
  }

  startLynxRuntime(): void {
    if (!this.templateRenderer || this.templateRenderer.isDestroyed()) {
      return;
    }
    this.enablePendingJsTask = false;
    this.templateRenderer.startLynxRuntime();
  }

  prepareForLoadTemplate() {
    if (this.perfController) {
      this.perfController.destroy()
    }
    if (this.uiRenderer) {
      this.uiRenderer.aboutToDisappear();
    }

    let providers = [this.genericResourceFetcher, this.mediaResourceFetcher, this.templateResourceFetcher];
    this.perfController = new PerformanceController();
    this.perfController.setEmbeddedModeEnabled(this.isEmbeddedBaseModeOn());
    if (this.uiRendererCreator) {
      this.uiRenderer =
        this.uiRendererCreator.createUIRenderer(this.context,
          this.rootSize, providers, this.behaviors) as LynxUIRenderer;
    } else {
      this.uiRenderer =
        new HarmonyUIRenderer(this.context, this.rootSize,
          this.behaviors, this.getUIContext(), this.perfController);
    }
    let uiDelegate = this.uiRenderer.getUIDelegate();
    const usesViewRuntime = this.usesViewRuntime();
    if (usesViewRuntime) {
      LynxServiceCenter.getService<ILynxExtensionService>(LynxServiceType.Extension)
        ?.onLynxViewSetup(this.context, uiDelegate, !this.uiRendererCreator);
    }
    this.perfController.setPerformanceObserver(this.clients);

    if (!this.templateRenderer) {
      return;
    }
    this.templateRenderer.reset(uiDelegate, this.perfController, this.context, this.canvasGroupRequested);
    // reset creates the native shell and its instance ID.
    this.updateGenericInfoURL(this.url);
    if (this.platformConfig) {
      this.templateRenderer.setPlatformConfig(this.platformConfig);
    }

    this.uiRenderer.updateRefreshRate(LynxEnv.getDisplayInfo().refreshRate);
    this.context.setRenderer(this.templateRenderer);
    if (this.fontScale != 1.0) {
      this.context.updateFontScale(this.fontScale);
    }
    if (this.colorScheme != ColorScheme.LIGHT) {
      this.context.updateColorScheme(this.colorScheme);
    }

    this.nodeController?.updateNode(this.uiRenderer, this.fitContentHeight && !!this.experimentalFixFitContent);
    if (usesViewRuntime) {
      this.setupExtensionModules();
    }
    this.templateRenderer.initScreenMetrics();
    // reset() may attach a fresh or reused engine; always apply the current complete snapshot.
    this.templateRenderer.updateInsetsSnapshot(this.getInsetsSnapshot());
    this.syncWindowInfoToNative(this.currentWindow);
  }

  private syncWindowInfoToNative(win: window.Window | undefined): void {
    if (!win || !this.templateRenderer) {
      return;
    }
    const properties = win.getWindowProperties();
    this.templateRenderer.setWindowInfo(
      properties.id,
      Math.round(properties.windowRect.left),
      Math.round(properties.windowRect.top));
  }

  getCurrentWindow(): Promise<window.Window> {
    if (this.currentWindow !== undefined) {
      return Promise.resolve(this.currentWindow);
    }
    return this.windowStage ? this.windowStage.getMainWindow() : window.getLastWindow(getContext(this));
  }

  aboutToAppear() {
    TraceEvent.beginSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_CREATE);
    this.hasAppeared = true;
    this.canvasGroupRequested = requestsCanvasGroup(this.uri);
    this.currentWindow = undefined;
    LynxServiceCenter.getService<ILynxTrailService>(LynxServiceType.Trail)?.parseLynxView(this);
    this.nodeController =
      this.uiRendererCreator ? this.uiRendererCreator.createNodeController() : new CAPINodeController()
    this.setupLogBox();
    this.context.setLynxView(this);
    this.context.setViewId(this.viewId);
    LynxHostScriptViewHooks.registerView(this.context, this.viewId, this.url);
    if (this.hasLoadSource()) {
      this.reInitTemplateRenderer(true);
    }
    if (this.onCreate) {
      this.onCreate(this.context)
    }
    this.getCurrentWindow().then((win) => {
      if (!this.hasAppeared) {
        return;
      }
      this.currentWindow = win;
      this.syncWindowInfoToNative(win);
      this.windowEventCallback = (type: window.WindowEventType) => {
        if (type === window.WindowEventType.WINDOW_ACTIVE) {
          this.context.getUIOwner()?.onWindowFocusChanged(true);
        } else if (type === window.WindowEventType.WINDOW_INACTIVE ||
                   type === window.WindowEventType.WINDOW_HIDDEN ||
                   type === window.WindowEventType.WINDOW_DESTROYED) {
          this.context.getUIOwner()?.onWindowFocusChanged(false);
        }
      };
      win.on('windowEvent', this.windowEventCallback);
      this.keyboardHeightChangeCallback = (height: number) => {
        const keyBoardHeight = Math.floor(px2vp(height));
        this.sendGlobalEvent('keyboardstatuschanged', [height !== 0 ? 'on' : 'off', keyBoardHeight, keyBoardHeight]);
        this.activeKeyboardAnimationOption =
          this.pendingKeyboardAnimationOption ?? this.getDefaultKeyboardAnimationOption();
        this.pendingKeyboardAnimationOption = undefined;
        try {
          this.uiRenderer?.keyboardStatusChanged(height !== 0 ? keyBoardHeight + 1 : 0)
        } finally {
          this.activeKeyboardAnimationOption = undefined;
        }
      };
      this.currentWindow.on('keyboardHeightChange', this.keyboardHeightChangeCallback);
      this.keyboardWillShowCallback = (keyboardInfo: window.KeyboardInfo) => {
        this.pendingKeyboardAnimationOption = this.getKeyboardAnimationOption(keyboardInfo);
      };
      this.keyboardWillHideCallback = (keyboardInfo: window.KeyboardInfo) => {
        this.pendingKeyboardAnimationOption = this.getKeyboardAnimationOption(keyboardInfo);
      };
      try {
        this.currentWindow.on('keyboardWillShow', this.keyboardWillShowCallback);
      } catch (e) {
        this.keyboardWillShowCallback = undefined;
        LLog.d(TAG, `Failed to add the keyboardWillShow listener. Code: ${e.code}, message: ${e.message}`);
      }
      try {
        this.currentWindow.on('keyboardWillHide', this.keyboardWillHideCallback);
      } catch (e) {
        this.keyboardWillHideCallback = undefined;
        LLog.d(TAG, `Failed to add the keyboardWillHide listener. Code: ${e.code}, message: ${e.message}`);
      }
      this.uiRenderer?.setAvoidKeyboardListener((translateY: number, isKeyboardTransition: boolean) => {
        const animationOption =
          isKeyboardTransition
            ? this.activeKeyboardAnimationOption ?? this.getDefaultKeyboardAnimationOption()
            : this.getDefaultKeyboardAnimationOption();
        this.getUIContext()?.animateTo(animationOption, () => {
          this.translateY = translateY;
        })
      })
    }).catch((err: BusinessError) => {
      LLog.e(TAG, `Failed to getLastWindow. Code: ${err.code}, message: ${err.message}`);
    });

    TraceEvent.endSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_CREATE);
  }

  aboutToDisappear() {
    LLog.d(TAG, 'aboutToDisappear.')
    this.hasAppeared = false;
    if (this.windowEventCallback !== undefined) {
      try {
        this.currentWindow?.off('windowEvent', this.windowEventCallback);
      } catch (e) {
        LLog.e(TAG, `Failed to remove the windowEvent listener. Code: ${e.code}, message: ${e.message}`);
      }
      this.windowEventCallback = undefined;
    }
    this.perfController?.destroy();
    this.perfController = undefined;
    this.uiRenderer?.aboutToDisappear();
    this.uiRenderer = undefined;
    this.templateRenderer?.aboutToDisappear();
    this.templateRenderer = undefined;
    this.nodeController?.dispose();
    this.nodeController = undefined;
    this.disposeLogBox();
    try {
      this.currentWindow?.off('keyboardHeightChange', this.keyboardHeightChangeCallback);
    } catch (e) {
      LLog.e(TAG, `Failed to remove the keyboardHeightChange listener. Code: ${e.code}, message: ${e.message}`);
    }
    try {
      if (this.keyboardWillShowCallback !== undefined) {
        this.currentWindow?.off('keyboardWillShow', this.keyboardWillShowCallback);
      }
    } catch (e) {
      LLog.e(TAG, `Failed to remove the keyboardWillShow listener. Code: ${e.code}, message: ${e.message}`);
    }
    try {
      if (this.keyboardWillHideCallback !== undefined) {
        this.currentWindow?.off('keyboardWillHide', this.keyboardWillHideCallback);
      }
    } catch (e) {
      LLog.e(TAG, `Failed to remove the keyboardWillHide listener. Code: ${e.code}, message: ${e.message}`);
    }
    this.keyboardHeightChangeCallback = undefined;
    this.keyboardWillShowCallback = undefined;
    this.keyboardWillHideCallback = undefined;
    this.pendingKeyboardAnimationOption = undefined;
    this.activeKeyboardAnimationOption = undefined;
    this.destroyExtensionModule();
    LynxHostScriptViewHooks.unregisterView(this.viewId);
    this.context.aboutToDisappear();
  }

  private destroyExtensionModule(): void {
    if (this.usesViewRuntime()) {
      LynxServiceCenter.getService<ILynxExtensionService>(LynxServiceType.Extension)?.onLynxViewDestroy(this.context);
      this.context.setExtensionModule(undefined);
    }
  }

  private getDefaultKeyboardAnimationOption(): AnimateParam {
    return {
      duration: DEFAULT_KEYBOARD_AVOID_ANIMATION_DURATION,
      curve: Curve.EaseOut,
    };
  }

  private getKeyboardAnimationOption(keyboardInfo: window.KeyboardInfo): AnimateParam {
    if (keyboardInfo.animated === false) {
      return {
        duration: 0,
        curve: Curve.Linear,
      };
    }
    if (keyboardInfo.config === undefined) {
      return this.getDefaultKeyboardAnimationOption();
    }
    return {
      duration: keyboardInfo.config.duration ?? DEFAULT_KEYBOARD_AVOID_ANIMATION_DURATION,
      curve: this.getKeyboardAnimationCurve(keyboardInfo.config),
    };
  }

  private getKeyboardAnimationCurve(config: window.WindowAnimationConfig): Curve | ICurve {
    if (config.param !== undefined && config.param.length === KEYBOARD_ANIMATION_CURVE_PARAM_SIZE) {
      if (config.curve === window.WindowAnimationCurve.INTERPOLATION_SPRING) {
        return curves.interpolatingSpring(config.param[0], config.param[1], config.param[2], config.param[3]);
      }
      return curves.cubicBezierCurve(config.param[0], config.param[1], config.param[2], config.param[3]);
    }
    if (config.curve === window.WindowAnimationCurve.LINEAR) {
      return Curve.Linear;
    }
    return Curve.EaseOut;
  }

  private setupLogBox() {
    this.enableLogBox = LynxEnv.isLynxDebugEnabled() && LynxEnv.isLogBoxEnabled();
    if (!this.enableLogBox) {
      return;
    }
    this.logBox = LynxDevTool.createLogBox((_msg: string) => {
    }, (callback: (source: Record<string, string>) => void): void => {
      if (this.templateRenderer && !this.templateRenderer.isDestroyed()) {
        this.templateRenderer.getAllJsSourceAsync(callback);
      } else {
        callback({});
      }
    });
    if (this.logBox) {
      LynxDevTool.registerLogBox(this.logBox, this.getUIContext());
    }
  }

  private disposeLogBox() {
    if (this.logBox) {
      LynxDevTool.unregisterLogBox(this.logBox);
    }
    this.logBox = null;
    this.enableLogBox = false;
  }

  aboutToReuse(params: Record<string, ESObject>): void {
    TraceEvent.beginSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_REUSE);
    LLog.d(TAG, 'aboutToReuse');
    let couldReuse = true;
    if (this.lynxViewGroup !== params.lynxViewGroup) {
      this.destroyExtensionModule();
      this.lynxViewGroup = params.lynxViewGroup;
      this.embeddedMode = params.embeddedMode ?? EmbeddedMode.UNSET;
      this.backgroundRuntime = params.backgroundRuntime;
      this.moduleManager = new LynxModuleManager(this.context);
      couldReuse = false;
    }
    if (params.url !== undefined && this.url != params.url) {
      LLog.d(TAG, `can not reuse due to different url, old(${this.url}) new(${params.url})`);
      this.url = params.url;
      this.buffer = params.buffer;
      this.templateBundle = params.templateBundle;
      couldReuse = false;
    }
    if (params.buffer !== undefined && this.buffer != params.buffer) {
      LLog.d(TAG, 'can not reuse due to different buffer.');
      this.url = params.url;
      this.buffer = params.buffer;
      this.templateBundle = params.templateBundle;
      couldReuse = false;
    }
    if (params.templateBundle !== undefined && this.templateBundle != params.templateBundle) {
      LLog.d(TAG, 'can not reuse due to different templateBundle.');
      this.url = params.url;
      this.buffer = params.buffer;
      this.templateBundle = params.templateBundle;
      couldReuse = false;
    }
    if (params.uiRendererCreator !== undefined && this.uiRendererCreator != params.uiRendererCreator) {
      LLog.d(TAG, `can not reuse due to different renderer mode`);
      this.uiRendererCreator = params.uiRendererCreator;
      couldReuse = false;
    }
    if (params.enableAirStrictMode !== undefined && this.enableAirStrictMode !== params.enableAirStrictMode) {
      LLog.d(TAG,
        `can not reuse due to different enableAirStrictMode, old(${this.enableAirStrictMode}) new(${params.enableAirStrictMode})`);
      this.enableAirStrictMode = params.enableAirStrictMode;
      couldReuse = false;
    }
    if (params.enablePendingJsTask !== undefined &&
      this.enablePendingJsTask !== params.enablePendingJsTask) {
      LLog.d(TAG,
        `can not reuse due to different enablePendingJsTask, old(${this.enablePendingJsTask}) new(${params.enablePendingJsTask})`);
      this.enablePendingJsTask = params.enablePendingJsTask;
      couldReuse = false;
    }
    if (params.genericResourceFetcher !== undefined && this.genericResourceFetcher != params.genericResourceFetcher) {
      this.genericResourceFetcher = params.genericResourceFetcher;
    }
    if (params.mediaResourceFetcher !== undefined && this.mediaResourceFetcher != params.mediaResourceFetcher) {
      this.mediaResourceFetcher = params.mediaResourceFetcher;
    }
    if (params.templateResourceFetcher !== undefined &&
      this.templateResourceFetcher != params.templateResourceFetcher) {
      this.templateResourceFetcher = params.templateResourceFetcher;
    }
    if (params.modules !== undefined && this.modules != params.modules) {
      this.modules = params.modules;
    }
    if (params.behaviors !== undefined && this.behaviors != params.behaviors) {
      this.behaviors = params.behaviors;
    }
    if (params.clients !== undefined && this.clients != params.clients) {
      this.clients = params.clients;
    }
    if (params.fitContentWidth !== undefined && this.fitContentWidth != params.fitContentWidth) {
      this.fitContentWidth = params.fitContentWidth;
    }
    if (params.fitContentHeight !== undefined && this.fitContentHeight != params.fitContentHeight) {
      this.fitContentHeight = params.fitContentHeight;
    }
    if (params.onCreate !== undefined && this.onCreate != params.onCreate) {
      this.onCreate = params.onCreate;
    }
    if (params.backgroundRuntimeOptions !== undefined &&
      this.backgroundRuntimeOptions != params.backgroundRuntimeOptions) {
      this.backgroundRuntimeOptions = params.backgroundRuntimeOptions;
    }
    if (params.onReuse !== undefined && this.onReuse != params.onReuse) {
      this.onReuse = params.onReuse;
    }
    // Keep the public URI used by the trail service unchanged.
    this.canvasGroupRequested = requestsCanvasGroup(params.uri);
    if (couldReuse && this.templateRenderer) {
      const nextCanvasGroupID = resolveCanvasGroupID(this.backgroundRuntimeOptions.lynxGroup,
        this.canvasGroupRequested, !!this.backgroundRuntime);
      couldReuse = this.templateRenderer.canvasGroupID === nextCanvasGroupID;
    }
    if (params.metaData !== undefined && this.metaData != params.metaData) {
      this.metaData = params.metaData;
      if (couldReuse && this.templateLoaded) {
        // metaData changed, try to reload.
        LLog.d(TAG, 'reloadTemplate');
        if (this.onReuse(this.context)) {
          this.reload();
        }
      } else if (couldReuse) {
        this.templateRenderer?.embeddedView?.clearPendingEvents();
      }
    }
    if (params.fontScale !== undefined && this.fontScale != params.fontScale) {
      this.fontScale = params.fontScale;
      couldReuse = false;
    }
    if (params.colorScheme !== undefined && this.colorScheme != params.colorScheme) {
      this.colorScheme = params.colorScheme;
      couldReuse = false;
    }
    if (!couldReuse) {
      LLog.d(TAG, 'can not reuse, so we recreate LynxTemplateRenderer');
      this.reInitTemplateRenderer(this.hasLoadSource());
    }
    TraceEvent.endSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_REUSE);
  }

  aboutToRecycle(): void {
    LLog.d(TAG, 'aboutToRecycle');
  }

  sendGlobalEvent(name: string, params: Object[]) {
    if (!this.templateRenderer) {
      return;
    }
    if (this.templateRenderer.shouldSendEventToMainThread()) {
      this.templateRenderer.triggerEventBus(name, params);
    }
    this.templateRenderer.sendGlobalEvent(name, params);
  }

  private reportLynxError(error: LynxError) {
    LynxHostScriptViewHooks.notifyLifecycle(
      this.viewId, 'error', error.getErrorCode(), error.getSummaryMessage());
    this.clients.forEach(client => client.onReceivedError(error));
    this.logBox?.reportError(error);
  }

  private updateViewport(width: number, height: number) {
    if (this.skipOffTreeViewportUpdate) {
      const frameNode: FrameNode | null = this.getUIContext().getFrameNodeByUniqueId(this.getUniqueId());
      // Access dynamically because Lynx still supports compile SDKs that predate this API 23 method.
      if (frameNode && typeof frameNode['isOnMainTree'] === 'function' && !frameNode['isOnMainTree']()) {
        return;
      }
    }

    LLog.d(TAG, `update view port width: ${width}, height: ${height}`);
    this.templateRenderer?.updateViewport(width,
      this.fitContentWidth ? MeasureMode.INDEFINITE : MeasureMode.DEFINITE,
      height, this.fitContentHeight ? MeasureMode.INDEFINITE : MeasureMode.DEFINITE);
    this.uiRenderer?.updateViewport(width, height);
  }

  override onMeasureSize(selfLayoutInfo: GeometryInfo, children: Measurable[], constraint: ConstraintSizeOptions) {
    if (!this.templateRenderer) {
      return selfLayoutInfo;
    }

    let childResult = children[0]?.measure(constraint);
    let result = selfLayoutInfo;

    if (childResult && result.height !== childResult.height && childResult.height !== 0) {
      result.height = childResult.height;
    }
    if (childResult && result.width !== childResult.width && childResult.width !== 0) {
      result.width = childResult.width;
    }
    // trigger native layout here, and rootSize will updated.
    this.updateViewport(result.width, result.height);
    if (this.fitContentWidth) {
      result.width = this.rootSize.width;
    }
    if (this.fitContentHeight) {
      result.height = this.rootSize.height;
    }
    return result;
  }

  override onPlaceChildren(selfLayoutInfo: GeometryInfo, children: Layoutable[],
    constraint: ConstraintSizeOptions): void {
    if (children.length > 0) {
      children[0].layout({ x: 0, y: 0 })
    }
  }

  reload() {
    if (!this.templateRenderer) {
      LLog.e(TAG, 'reload failed, templateRenderer does not exist.');
      return;
    }
    this.updateUrl(this.url);
    TraceEvent.beginSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_RELOAD);
    let timingOption: TimingOption = new TimingOption(TimingConstants.RELOAD_BUNDLE_FROM_NATIVE);
    let nowStartTimestamp = Date.now();
    timingOption.setTiming(TimingConstants.PIPELINE_START, nowStartTimestamp);
    timingOption.setTiming(TimingConstants.RELOAD_BUNDLE_START, nowStartTimestamp);
    this.onPageStarted(LynxPipelineOrigin.LynxReload);
    timingOption.setTiming(TimingConstants.FFI_START, Date.now());
    this.templateRenderer.embeddedView?.update(this.metaData.templateData ?? new TemplateData(), true);
    this.templateRenderer.reloadTemplate(this.metaData.templateData?.processor,
      this.metaData.templateData?.getDataForNative(),
      this.metaData.templateData?.readOnly,
      this.metaData.globalProps?.getDataForNative(), timingOption.toRecord());
    TraceEvent.endSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_RELOAD);
  }

  private isEmbeddedBaseModeOn(): boolean {
    return (this.embeddedMode & EmbeddedMode.EMBEDDED_MODE_BASE) > 0;
  }

  private updateUrl(url: string) {
    this.url = url;
    LynxHostScriptViewHooks.updateViewUrl(this.viewId, url);
    if (!this.isEmbeddedBaseModeOn()) {
      LynxInfoReporterHelper.reportLynxTemplateEvent(LynxTemplateType.PAGE, url);
    }
    this.updateGenericInfoURL(url);
  }

  private updateGenericInfoURL(url: string) {
    if (!this.templateRenderer || this.isEmbeddedBaseModeOn()) {
      return;
    }
    LynxEventReporter.updateGenericInfo(LynxEventReporter.PROP_NAME_URL, url,
      this.templateRenderer.getInstanceId());
  }

  private onPageStarted(pipelineOrigin: LynxPipelineOrigin) {
    if (!this.templateRenderer) {
      return;
    }
    const instanceId = this.isEmbeddedBaseModeOn() ? undefined : this.templateRenderer.getInstanceId();
    let pipelineInfo = new LynxPipelineInfo(this.url);
    pipelineInfo.addPipelineOrigin(pipelineOrigin);
    this.clients.forEach(client => client.onPageStarted(this.context, pipelineInfo));
    if (instanceId !== undefined) {
      LynxEventReporter.onEvent(LynxEventReporter.LYNX_SDK_OPEN_PAGE_EVENT, instanceId);
    }
  }

  loadTemplate() {
    if (!this.templateRenderer) {
      LLog.e(TAG, 'loadTemplate skipped, templateRenderer does not exist.');
      return;
    }
    let timingOption: TimingOption = new TimingOption(TimingConstants.LOAD_BUNDLE);
    let loadBundleStartTimestamp = Date.now();
    if (this.isEmbeddedBaseModeOn()) {
      this.perfController?.markTiming(TimingConstants.LOAD_BUNDLE_START, '');
    }
    timingOption.setTiming(TimingConstants.PIPELINE_START, loadBundleStartTimestamp);
    timingOption.setTiming(TimingConstants.LOAD_BUNDLE_START, loadBundleStartTimestamp);
    if (this.templateBundle) {
      LLog.i(TAG, `start loadTemplate(capi=${!this.uiRendererCreator}) with bundle`);
      this.loadTemplateInternal(timingOption, this.templateBundle, undefined);
      return;
    }

    if (this.buffer) {
      LLog.i(TAG, `start loadTemplate(capi=${!this.uiRendererCreator}}) with buffer`);
      this.verifyAndLoad(timingOption, this.buffer);
      return;
    }

    let templateProvider = this.templateResourceFetcher;
    if (!templateProvider) {
      LLog.e(TAG, 'loadTemplate without template provider: ' + this.url);
      let error = LynxError.createLynxError(
        LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE,
        "LoadTemplate without template provider");
      error.setTemplateUrl(this.url);
      this.reportLynxError(error);
      return;
    }

    let requestUrl = this.url;
    let req = new LynxResourceRequest(requestUrl, LynxResourceType.LYNX_RESOURCE_TYPE_TEMPLATE);
    LLog.i(TAG, `start loadTemplate(capi=${!this.uiRendererCreator}}): ${requestUrl}`);
    let blockLoadingID = this.loadingID;
    this.perfController?.markTiming(LynxExtraTiming.PREPARE_TEMPLATE_START, '');
    templateProvider.fetchTemplate(req, (err: BusinessError, res: TemplateProviderResult) => {
      // If the url has been changed, ignore this response.
      // It will happen in case of reused LynxView.
      if (blockLoadingID !== this.loadingID) {
        LLog.e(TAG,
          'template fetcher callback will not be executed because the loading ID is not consistent with LynxView instance.')
        return;
      }
      if (requestUrl != this.url) {
        LLog.w(TAG, 'url dismissed, maybe changed, ignore this response.');
        return;
      }
      this.perfController?.markTiming(LynxExtraTiming.PREPARE_TEMPLATE_END, '');
      if (err) {
        const errorString = 'loadTemplate error: ' + JSON.stringify(err);
        LLog.e(TAG, errorString);
        let lynxError = LynxError.createLynxError(
          LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE,
          errorString);
        lynxError.setTemplateUrl(requestUrl);
        this.reportLynxError(lynxError);
        return;
      }
      if (res.bundle) {
        this.loadTemplateInternal(timingOption, res.bundle, undefined);
        return;
      }
      if (res.binary == undefined) {
        const errorMsg = 'loadTemplate error: empty binary.';
        LLog.e(TAG, errorMsg);
        let lynxError = LynxError.createLynxError(
          LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_RESPONSE,
          errorMsg);
        lynxError.setTemplateUrl(this.url);
        this.reportLynxError(lynxError);
        return;
      }
      this.verifyAndLoad(timingOption, res.binary);
    });
  }

  private verifyAndLoad(timingOption: TimingOption, buffer: ArrayBuffer) {
    timingOption.setTiming(TimingConstants.VERIFY_TASM_START, Date.now())
    let securityService = LynxServiceCenter.getService<ILynxSecurityService>(LynxServiceType.Security);
    let result: SecurityResult = { verified: true };
    if (securityService != undefined) {
      result = securityService.verifyTASM(buffer, this.url, LynxTasmType.TYPE_TEMPLATE, this.context);
    }
    timingOption.setTiming(TimingConstants.VERIFY_TASM_END, Date.now())

    if (result.verified) {
      this.loadTemplateInternal(timingOption, undefined, buffer);
    } else {
      LLog.e(TAG, `verify template failed, errMsg: ${result?.errMsg}`);
      let error = LynxError.createLynxError(
        LynxSubErrorCode.E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE,
        "Signature check failed for template binary");
      error.setTemplateUrl(this.url);
      this.reportLynxError(error);
    }
  }

  private loadTemplateInternal(timingOption: TimingOption, bundle?: TemplateBundle, buffer?: ArrayBuffer) {
    if (!this.templateRenderer) {
      return;
    }
    if (bundle && !bundle.isValid()) {
      const bundleErrorMessage = bundle.getErrorMessage();
      const errorMsg = bundleErrorMessage.length > 0
        ? 'loadTemplate error: ' + bundleErrorMessage
        : 'loadTemplate error: invalid TemplateBundle.';
      LLog.e(TAG, errorMsg);
      let lynxError = LynxError.createLynxError(
        LynxSubErrorCode.E_APP_BUNDLE_LOAD_BAD_BUNDLE,
        errorMsg);
      lynxError.setTemplateUrl(this.url);
      this.reportLynxError(lynxError);
      return;
    }
    TraceEvent.beginSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_LOAD);
    this.onPageStarted(LynxPipelineOrigin.LynxFirstScreen);
    this.templateRenderer.embeddedView?.load(this.url, this.metaData, bundle);
    if (this.metaData.globalProps !== undefined) {
      this.templateRenderer.updateGlobalProps(this.metaData.globalProps.getDataForNative());
    }

    if (bundle) {
      timingOption.setTiming(TimingConstants.FFI_START, Date.now())
      this.templateRenderer.loadTemplateBundle(this.url, bundle,
        this.metaData.templateData?.processor,
        this.metaData.templateData?.getDataForNative(),
        this.metaData.templateData?.readOnly, this.loadOption?.isEnableDumpElement(),
        timingOption.toRecord())
    } else if (buffer) {
      timingOption.setTiming(TimingConstants.FFI_START, Date.now())
      const needsLogicBundle = this.lynxViewGroup !== undefined && !this.lynxViewGroup.executor.ready;
      this.templateRenderer.loadTemplate(this.url, buffer,
        this.metaData.templateData?.processor,
        this.metaData.templateData?.getDataForNative(),
        this.metaData.templateData?.readOnly, needsLogicBundle || this.loadOption?.isEnableRecycleTemplateBundle(),
        timingOption.toRecord());
    }
    TraceEvent.endSection(TraceCategory.Lynx, TraceEventDef.LYNX_VIEW_LOAD);
    this.templateLoaded = true;

    if (this.measuredSize.width > 0) {
      // The onMeasureSize may be ignored in reuse case if fitContentHeight and rootSize not changed,
      // so we try to call updateViewport here.

      this.updateViewport(this.measuredSize.width, this.measuredSize.height);
    }
  }

  build() {
    Stack() {
      NodeContainer(this.nodeController).accessibilityLevel('no')
    }
    .width(this.fitContentWidth ? this.rootSize.width : '100%')
    .height(this.fitContentHeight
      ? (!this.uiRendererCreator && this.experimentalFixFitContent ? 'auto' : this.rootSize.height)
      : '100%')
    .accessibilityLevel('no')
    // Add 'key' property to locate LynxView during UI automation.
    .key('lynxview')
    .translate({ y: this.translateY })
    .onAreaChange((oldValue: Area, newValue: Area) => {
      const width = newValue.width as number;
      const height = newValue.height as number;
      if (this.measuredSize.width === width && this.measuredSize.height === height) {
        // onAreaChange can be triggered by both size and position changes.
        // If the measured size hasn't changed, skip the update to avoid unnecessary layout calculations.
        return;
      }
      this.measuredSize.width = width;
      this.measuredSize.height = height;
      this.uiRenderer?.requestLayout();
    })
  }

  setEnableBytecode(enable: boolean, sourceUrl: string) {
    if (!this.templateRenderer) {
      return;
    }
    this.templateRenderer.setEnableBytecode(enable, sourceUrl);
  }

  setupExtensionModules() {
    let module = this.context.getExtensionModule();
    if (module == undefined || !this.templateRenderer) {
      return;
    }
    this.templateRenderer.setupExtensionDelegate(module.getExtensionDelegatePtr());
    module.setup();
    module.onTemplateLoad(this.url); // no other timing to set, may various with other platform
  }

  /**
   * Captures a QuickJS heap snapshot asynchronously. Capture triggers GC, clears
   * retained console messages, summarizes diagnostics and includes source locations.
   * @param outputFile Absolute destination path. The parent directory must exist;
   * existing file content is replaced.
   * @param callback Called on the ArkTS thread with undefined on success or an error message.
   * @param type "mts" captures the main MTS VM; "bts_page" captures the page's tracked
   * slot in a shared BTS VM, or the whole VM if not shared; "bts_vm" captures the
   * whole BTS VM. Shared page captures require previously enabled slot tracking.
   * Unsupported engines fail.
   */
  public takeHeapSnapshot(outputFile: string, callback: (error?: string) => void,
    type: 'mts' | 'bts_page' | 'bts_vm'): void {
    if (!this.templateRenderer || this.templateRenderer.isDestroyed()) {
      Promise.resolve().then(() => callback('LynxView unavailable'));
      return;
    }
    this.templateRenderer.takeHeapSnapshot(outputFile, callback, type);
  }

  /**
   * Captures allocations remaining in a destroyed page's QuickJS BTS memory slot.
   * Requires previously enabled slot tracking and a surviving shared VM. Capture
   * triggers GC and clears console messages; diagnostics and locations are included.
   * @param outputFile Absolute destination path. The parent directory must exist;
   * existing file content is replaced.
   * @param callback Called on the ArkTS thread with undefined on success or an error message.
   * @param instanceId The instance ID saved before destroying the LynxView.
   */
  public static takeBtsResidualHeapSnapshot(outputFile: string,
    callback: (error?: string) => void, instanceId: number): void {
    lynx.takeBtsResidualHeapSnapshot(outputFile, callback, instanceId);
  }
}
