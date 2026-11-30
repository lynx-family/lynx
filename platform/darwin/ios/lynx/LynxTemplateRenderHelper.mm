// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxTemplateRenderHelper.h>

#import <Lynx/LynxAccessibilityModule.h>
#import <Lynx/LynxBaseConfigurator+Internal.h>
#import <Lynx/LynxConfig+Internal.h>
#import <Lynx/LynxContext+Internal.h>
#import <Lynx/LynxContext+Private.h>
#import <Lynx/LynxEngine.h>
#import <Lynx/LynxEngineProxy+Native.h>
#import <Lynx/LynxEngineProxy.h>
#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxEventReporter.h>
#import <Lynx/LynxExposureModule.h>
#import <Lynx/LynxFSPTracer.h>
#import <Lynx/LynxFetchModule.h>
#import <Lynx/LynxGroup+Internal.h>
#import <Lynx/LynxHttpStreamingDelegate.h>
#import <Lynx/LynxIntersectionObserverModule.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxPerformanceController+Native.h>
#import <Lynx/LynxProviderRegistry.h>
#import <Lynx/LynxResourceModule.h>
#import <Lynx/LynxScreenMetrics.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxServiceExtensionProtocol.h>
#import <Lynx/LynxSetModule.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxTemplateData+Converter.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxTemplateRender+Protected.h>
#import <Lynx/LynxTextInfoModule.h>
#import <Lynx/LynxUILayoutTick.h>
#import <Lynx/LynxUIMethodModule.h>
#import <Lynx/LynxUIRenderer.h>
#import <Lynx/LynxViewBuilder+Internal.h>
#import <Lynx/PaintingContextProxy.h>
#import "LynxLogContext+Internal.h"
#import "LynxTraceEventDef.h"

#include "base/include/lynx_actor.h"
#include "core/base/darwin/lynx_env_darwin.h"
#include "core/public/lynx_extension_delegate.h"
#include "core/public/page_options.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/renderer/lynx_global_pool.h"
#include "core/renderer/ui_wrapper/painting/ios/painting_context_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/painting_context_darwin_utils.h"
#include "core/resource/lynx_resource_loader_darwin.h"
#include "core/runtime/js/bindings/modules/ios/common_module_creator.h"
#include "core/runtime/js/bindings/modules/ios/shared_module_creator.h"
#include "core/services/performance/darwin/performance_controller_darwin.h"
#include "core/shell/event_tracker_proxy_impl.h"
#include "core/shell/ios/js_proxy_darwin.h"
#include "core/shell/ios/lynx_engine_proxy_darwin.h"
#include "core/shell/ios/native_facade_darwin.h"
#include "core/shell/ios/tasm_platform_invoker_darwin.h"
#include "core/shell/lynx_engine.h"
#include "core/shell/lynx_shell_builder.h"
#include "core/shell/perf_controller_proxy_impl.h"
#include "core/shell/runtime/common/module_delegate_impl.h"

@interface LynxBackgroundRuntime (LogContextInternal)
- (const lynx::base::LogContext*)runtimeCreationLogContext;
@end

@protocol LynxFirstTimeoutScaleProvider <NSObject>
- (BOOL)getFirstTimeoutScaleTargetDelayMs:(int32_t*)targetDelayMs factor:(double*)factor;
@end

namespace {

void RegisterAnimaXPreloadModule(lynx::runtime::js::ModuleFactoryDarwin* factory,
                                 bool shared_modules) {
  // Register only in the selected factory, not in a LynxConfig that may also
  // serve pages using the other factory type. This creates no module or host.
  Class module_class = NSClassFromString(shared_modules ? @"LynxAnimaXSharedPreloadInitModule"
                                                        : @"LynxAnimaXPreloadInitModule");
  if (module_class) factory->registerModule(module_class);
}

bool HasNativePaintingCtxPlatformRef(lynx::tasm::PaintingCtxPlatformImpl* painting_context) {
  if (painting_context == nullptr) {
    return false;
  }
  const auto& platform_ref = painting_context->GetPlatformRef();
  return platform_ref != nullptr && platform_ref->IsNativePaintingCtxPlatformRef();
}

NSMutableDictionary<NSString*, id>* GetSharedBuiltInModuleWrappers() {
  static NSMutableDictionary<NSString*, id>* wrappers;
  static dispatch_once_t once_token;
  dispatch_once(&once_token, ^{
    auto factory = std::make_unique<lynx::runtime::js::ModuleFactoryDarwin>();
    factory->registerModule(LynxIntersectionObserverModule.class, nil, true);
    factory->registerModule(LynxUIMethodModule.class, nil, true);
    factory->registerModule(LynxTextInfoModule.class, nil, true);
    factory->registerModule(LynxResourceModule.class, nil, true);
    factory->registerModule(LynxAccessibilityModule.class, nil, true);
    factory->registerModule(LynxExposureModule.class, nil, true);
    factory->registerModule(LynxSetModule.class, nil, true);
    wrappers = [factory->moduleWrappers() mutableCopy];
  });
  return wrappers;
}

}  // namespace

@interface LynxUIRenderer (PaintingContextInternal)
- (void)setPaintingContextPlatformImpl:(lynx::tasm::PaintingCtxPlatformImpl*)platformImpl;
- (void)setLynxEngineActorForPlatformContextRef:
    (const std::shared_ptr<lynx::shell::LynxActor<lynx::shell::LynxEngine>>&)engineActor;
@end

@interface LynxPerformanceController (EmbeddedTimingClient)
- (void)setEmbeddedTimingClient:(nullable id<TemplateRenderCallbackProtocol>)client;
@end

@implementation LynxTemplateRender (Helper)

- (void)setUpShadowNodeOwner {
  // FIXME(huangweiwu): fix layout tick both android.
  if (!_uilayoutTick) {
    _uilayoutTick = [[LynxUILayoutTick alloc] initWithRoot:_containerView];
  }
  if (!_isEngineInitFromReusePool) {
    // Layout-in-element can create platform shadow nodes on parallel workers even with AllOnUI.
    BOOL needsThreadSafeNodeHolder =
        _threadStrategyForRendering != LynxThreadStrategyForRenderAllOnUI ||
        (_embeddedMode & (LynxEmbeddedModeLayoutInElement | LynxEmbeddedModeFragmentLayerRender)) !=
            0;
    _shadowNodeOwner = [[LynxShadowNodeOwner alloc] initWithUIOwner:[_lynxUIRenderer uiOwner]
                                                         layoutTick:_uilayoutTick
                                                      isAsyncLayout:needsThreadSafeNodeHolder];
  } else {
    [_shadowNodeOwner setLayoutTick:_uilayoutTick];
  }
}

- (void)setUpUIDelegate {
  if (!_isEngineInitFromReusePool) {
    [_lynxUIRenderer setupUIDelegate:_shadowNodeOwner];
  }
}

- (void)setUpLynxShellWithLastInstanceId:(int32_t)lastInstanceId {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TEMPLATE_RENDER_SETUP_SHELL);

  // Env
  lynx::tasm::LynxEnvDarwin::initNativeUIThread();
  LynxScreenMetrics* screenMetrics = [_lynxUIRenderer getScreenMetrics];
  auto lynx_env_config = lynx::tasm::LynxEnvConfig(
      screenMetrics.screenSize.width, screenMetrics.screenSize.height, 1.f, screenMetrics.scale);

  // Resource Loader
  id<LynxTemplateResourceFetcher> templateResourceFetcher =
      [_lynxUIRenderer templateResourceFetcher];
  id<LynxGenericResourceFetcher> genericResourceFetcher = [_lynxUIRenderer genericResourceFetcher];
  auto loader = std::make_shared<lynx::tasm::LazyBundleLoader>(
      std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(
          nil, _fetcher, templateResourceFetcher, genericResourceFetcher));

  // Main Thread Modules
  std::unique_ptr<lynx::pub::LynxNativeModuleManager> mts_native_module_manager = nullptr;
  if (_enableMTSModule) {
    auto mts_module_factory = [self setUpMainThreadModuleFactory];
    mts_native_module_manager = std::make_unique<lynx::pub::LynxNativeModuleManager>();
    mts_native_module_manager->SetPlatformModuleFactory(mts_module_factory);
  }

  // Build shell
  auto ui_delegate = reinterpret_cast<lynx::tasm::UIDelegate*>([_lynxUIRenderer uiDelegate]);
  std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context;
  if (!_isEngineInitFromReusePool) {
    painting_context = ui_delegate->CreatePaintingContext();
    if ([_lynxUIRenderer needPaintingContextProxy]) {
      _paintingContextProxy =
          [[PaintingContextProxy alloc] initWithPaintingContext:painting_context.get()];
      [_shadowNodeOwner setDelegate:_paintingContextProxy];
    }
    _performanceController =
        [[LynxPerformanceController alloc] initWithObserver:[self getLifecycleDispatcher]];
    lynx::tasm::PaintingContextDarwinUtils::SetPerformanceController(
        painting_context->GetPlatformRef().get(), _performanceController);
    _context.perfController = _performanceController;
    if ((_embeddedMode & LynxEmbeddedModeBase) != 0) {
      [_performanceController setEmbeddedTimingClient:self];
      [_performanceController setEmbeddedModeEnabled:YES];
    }
  }

  BOOL should_set_platform_context = [_lynxUIRenderer isKindOfClass:[LynxUIRenderer class]] &&
                                     HasNativePaintingCtxPlatformRef(painting_context.get());
  if (should_set_platform_context) {
    // Platform event forwarding currently depends on NativePaintingCtxPlatformRef.
    // Limit injection to this path to avoid changing other painting context behavior.
    [(LynxUIRenderer*)_lynxUIRenderer setPaintingContextPlatformImpl:painting_context.get()];
  }

  shell_.reset(
      lynx::shell::LynxShellBuilder()
          .SetNativeFacade(std::make_unique<lynx::shell::NativeFacadeDarwin>(self))
          .SetPaintingContextPlatformImpl(std::move(painting_context))
          .SetLynxEnvConfig(lynx_env_config)
          .SetVSyncMonitorPlatformImpl([_builder vsyncMonitorPlatformImpl])
          .SetEnableElementManagerVsyncMonitor(true)
          .SetEnableLayoutOnly(_enableLayoutOnly)
          .SetEnableNativeList(ui_delegate->EnableNativeList())
          .SetWhiteBoard(_runtimeOptions.group ? _runtimeOptions.group.whiteBoard : nullptr)
          .SetLazyBundleLoader(loader)
          .SetNativeModuleManager(std::move(mts_native_module_manager))
          .SetEnableUnifiedPipeline(_enableUnifiedPipeline)
          .SetTasmLocale(std::string([[[LynxEnv sharedInstance] locale] UTF8String]))
          .SetEnablePreUpdateData(_enablePreUpdateData)
          .SetLayoutContextPlatformImpl(
              _isEngineInitFromReusePool ? nullptr : ui_delegate->CreateLayoutContext())
          .SetStrategy(
              static_cast<lynx::base::ThreadStrategyForRendering>(_threadStrategyForRendering))
          .SetPropBundleCreator(ui_delegate->CreatePropBundleCreator())
          .SetRuntimeActor(_runtime ? _runtime.runtimeActor : nullptr)
          .SetRuntimeCreationContext(_runtime ? [_runtime runtimeCreationLogContext] : nullptr)
          .SetPerfControllerActor(_runtime ? _runtime.perfControllerActor : nullptr)
          .SetPerformanceControllerPlatform(
              _performanceController
                  ? std::make_unique<lynx::tasm::performance::PerformanceControllerDarwin>(
                        _performanceController)
                  : nullptr)
          .SetShellOption([self setUpShellOption])
          .SetTasmPlatformInvoker(std::make_unique<lynx::shell::TasmPlatformInvokerDarwin>(self))
          .SetUseInvokeUIMethodFunction(_lynxUIRenderer.useInvokeUIMethodFunction)
          .SetLynxEngineWrapper(_lynxEngine ? [_lynxEngine getEngineNative] : nullptr)
          .build());

  shell_->SetPlatformUIDelegate(*ui_delegate);

  [_performanceController setInstanceId:shell_->GetInstanceId()];

  [_lynxEngineProxy setNativeEngineProxy:std::make_shared<lynx::shell::LynxEngineProxyDarwin>(
                                             shell_->GetEngineActor())];

  if (_context.isFragmentLayerRenderOn && should_set_platform_context) {
    [(LynxUIRenderer*)_lynxUIRenderer
        setLynxEngineActorForPlatformContextRef:shell_->GetEngineActor()];
  }

  [_devTool onTemplateAssemblerCreated:(intptr_t)shell_.get()];

  // Runtime
  std::shared_ptr<lynx::shell::JSProxyDarwin> js_proxy;
  if (_lynxViewGroup.logicExecutor == nil) {
    [self setUpLynxContextWithLastInstanceId:lastInstanceId];
    BOOL use_shared_module_factory =
        _lynxViewGroup != nil && _lynxViewGroup.enableSharedModule && _lynxViewGroup.config != nil;
    // The shared-module path owns a separate factory lifecycle and historically returns before
    // per-view MTS wrappers are copied. Keep that behavior unchanged in this optimization.
    if (_enableMTSModule && _config && !use_shared_module_factory) {
      [self setUpMTSUserModules];
    }
    std::shared_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager;
    if (_enableJSRuntime || _enableLepusModule || _runtime) {
      native_module_manager = [self setUpModuleManager];
    }
    if (_enableJSRuntime) {
      [self setUpRuntimeWithModuleManager:native_module_manager];
      const auto& actor = shell_->GetRuntimeActor();
      auto runtime_instance_id = actor ? actor->GetInstanceId() : 0;
      js_proxy = lynx::shell::JSProxyDarwin::Create(actor, self, runtime_instance_id,
                                                    [_runtimeOptions groupThreadName]);
      [_context setJSProxy:js_proxy];
    }
  }

  auto perf_proxy =
      std::make_shared<lynx::shell::PerfControllerProxyImpl>(shell_->GetPerfControllerActor());
  auto event_tracker_proxy = std::make_shared<lynx::shell::EventTrackerProxyImpl>();
  auto layout_proxy = std::make_shared<lynx::shell::LynxLayoutProxyImpl>(shell_->GetLayoutActor());
  ui_delegate->OnLynxCreate(shell_->GetListEngineProxy(), [_lynxEngineProxy nativeProxy],
                            std::move(js_proxy), std::move(layout_proxy), std::move(perf_proxy),
                            std::move(event_tracker_proxy), nullptr, nullptr, nullptr,
                            shell_->GetInstanceId(), _embeddedMode);

  // reset ui flush flag
  [self setNeedPendingUIOperation:_needPendingUIOperation];

  // FIXME
  shell_->SetFontScale(_fontScale);
  if (_colorScheme != LynxColorSchemeLight) {
    shell_->UpdateColorScheme(static_cast<int>(_colorScheme), true);
  }

  if (!_builder.disableMTSPoolWarmup) {
    // Thread pool
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
      lynx::tasm::LynxGlobalPool::GetInstance().PreparePool();
    });
  }
}

- (void)setUpEventHandler {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TEMPLATE_RENDER_SETUP_EVENT_HANDLER);
  __weak typeof(self) weakSelf = self;
  [_lynxUIRenderer
      setupEventHandler:_lynxEngineProxy
               shellPtr:reinterpret_cast<int64_t>(shell_.get())
                  block:^BOOL(LynxEvent* event) {
                    __strong typeof(weakSelf) strongSelf = weakSelf;
                    if (strongSelf && strongSelf->_performanceController) {
                      LynxFSPTracer* fsp = [strongSelf->_performanceController fspTracer];
                      /// stop fsp by user interaction.
                      if ([fsp enable] &&
                          (event.eventType == kTouchEvent || event.eventType == kMouseEVent ||
                           event.eventType == kKeyboardEvent)) {
                        [fsp stopByUserInteraction];
                      }
                    }
                    return [strongSelf onLynxEvent:event];
                  }];
}

- (void)setUpRuntimeWithModuleManager:
    (const std::shared_ptr<lynx::pub::LynxNativeModuleManager>&)native_module_manager {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TEMPLATE_RENDER_SETUP_RUNTIME);
  // Attach runtime
  if (_runtime) {
    shell_->AttachRuntime();
    [self setUpExtensionModules];
    return;
  }

  // Resource loader
  id<LynxTemplateResourceFetcher> templateResourceFetcher =
      [_lynxUIRenderer templateResourceFetcher];
  id<LynxGenericResourceFetcher> genericResourceFetcher = [_lynxUIRenderer genericResourceFetcher];
  auto resource_loader = std::make_shared<lynx::shell::LynxResourceLoaderDarwin>(
      _providerRegistry, _fetcher, templateResourceFetcher, genericResourceFetcher);

  auto on_runtime_actor_created = [&native_module_manager](auto& actor) {
    std::shared_ptr<lynx::runtime::js::ModuleDelegate> module_delegate =
        std::make_shared<lynx::shell::ModuleDelegateImpl>(actor);
    native_module_manager->SetModuleDelegate(module_delegate);
  };

  // Init Runtime
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TEMPLATE_RENDER_INIT_RUNTIME);
  // Opt in to the new "shared Isolate/VM + per-page isolated Context" scheme when the group
  // requests it. Only meaningful for shared groups; RuntimeManager ignores the flag for the
  // single ("-1") group.
  bool enableNewShareGroup = _group != nil && [_group enableNewShareGroup];
  auto runtime_flags = lynx::shell::CalcRuntimeFlags(
      false, _runtimeOptions.backgroundJsRuntimeType == LynxBackgroundJsRuntimeTypeQuickjs,
      _enablePendingJSTaskOnLayout, _runtimeOptions.enableBytecode, enableNewShareGroup);
  shell_->InitRuntime([[LynxGroup groupNameForLynxGroupOrDefault:_group] UTF8String],
                      resource_loader, native_module_manager, std::move(on_runtime_actor_created),
                      [_runtimeOptions preloadJSPath], runtime_flags,
                      [_runtimeOptions bytecodeUrlString], [_builder vsyncMonitorPlatformImpl]);
  [self setUpExtensionModules];
}

- (void)setUpExtensionModules {
  if (!_enableJSRuntime) {
    return;
  }
  NSDictionary* modules = _context.extentionModules;
  for (NSString* key in modules) {
    id<LynxExtensionModule> instance = modules[key];
    auto* extension_delegate =
        reinterpret_cast<lynx::pub::LynxExtensionDelegate*>([instance getExtensionDelegate]);
    extension_delegate->SetRuntimeActor(shell_->GetRuntimeActor());
    [instance setUp];
  }
}

- (void)setUpLynxContextWithLastInstanceId:(int32_t)lastInstanceId {
  _context.instanceId = shell_->GetInstanceId();
  auto layout_proxy =
      std::make_shared<lynx::shell::LynxLayoutProxyDarwin>(shell_->GetLayoutActor());
  [_context setLayoutProxy:layout_proxy];
  [LynxEventReporter moveExtraParams:lastInstanceId toInstanceId:_context.instanceId];
  [LynxEventReporter updateGenericInfo:@(_threadStrategyForRendering)
                                   key:kPropThreadMode
                            instanceId:_context.instanceId];
  [self updateGenericInfoURL:_url];
  // TODO(chenyouhui): Move this function call to a more appropriate place.
  [LynxService(LynxServiceExtensionProtocol) onLynxViewSetup:_context
                                                       group:_runtimeOptions.group
                                                      config:_config];
}

- (std::shared_ptr<lynx::runtime::js::ModuleFactoryDarwin>)setUpMainThreadModuleFactory {
  std::shared_ptr<lynx::runtime::js::ModuleFactoryDarwin> module_factory =
      std::make_shared<lynx::runtime::js::ModuleFactoryDarwin>();
  // setup user global modules
  LynxConfig* globalConfig = [LynxEnv sharedInstance].config;
  if (_config != globalConfig && globalConfig) {
    module_factory->parent = globalConfig.moduleFactoryPtr;
  }
  // bind common module creator
  std::shared_ptr<lynx::runtime::js::LynxContextFinderDarwin> context_finder =
      std::make_shared<lynx::runtime::js::CommonLynxContextFinderDarwin>();
  NSString* url = [_context getLynxView].url;
  context_finder->RegisterContext("", _context, lynx::base::SafeStringConvert([url UTF8String]));

  std::unique_ptr<lynx::runtime::js::ModuleCreatorDarwin> module_creator =
      std::make_unique<lynx::runtime::js::CommonModuleCreator>();
  module_creator->SetContextFinder(context_finder);

  module_factory->Bind(std::move(module_creator));
  module_factory->lynxModuleExtraData_ = _lynxModuleExtraData;

  if (_extra == nil) {
    _extra = [[NSMutableDictionary alloc] init];
  }
  [_extra addEntriesFromDictionary:[module_factory->extraWrappers() copy]];
  // setup lynx internal modules
  [self setUpBuiltModuleWithFactory:module_factory.get()];
  main_thread_module_factory_ = module_factory;
  return module_factory;
}

- (void)setUpMTSUserModules {
  auto main_thread_module_factory = main_thread_module_factory_.lock();
  if (main_thread_module_factory) {
    main_thread_module_factory->addWrappers([_builder getModuleWrapper]);
  }
}

- (std::shared_ptr<lynx::pub::LynxNativeModuleManager>)setUpModuleManager {
  std::shared_ptr<lynx::runtime::js::ModuleFactoryDarwin> module_factory;
  // TODO(zhangqun.29):Merge with the initialization of the Common Module
  if (_lynxViewGroup != nullptr && _lynxViewGroup.enableSharedModule &&
      _lynxViewGroup.config != nil) {
    if (_lynxViewGroup.config.getSharedModuleFactoryPtr != nullptr) {
      module_factory = [_lynxViewGroup.config getSharedModuleFactoryPtr];
      module_factory_ = module_factory;
      std::shared_ptr<lynx::runtime::js::LynxContextFinderDarwin> context_finder =
          module_factory->CurrentContextFinder();
      if (context_finder) {
        NSString* url = [_context getLynxView].url;
        context_finder->RegisterContext(std::to_string(_context.instanceId), _context,
                                        lynx::base::SafeStringConvert([url UTF8String]));
      }
    } else {
      auto init_module_factory = _lynxViewGroup.config.moduleFactoryPtr;
      // Init module factory
      module_factory = std::make_shared<lynx::runtime::js::ModuleFactoryDarwin>();
      std::unique_ptr<lynx::runtime::js::ModuleCreatorDarwin> module_creator =
          std::make_unique<lynx::runtime::js::SharedModuleCreator>();
      module_factory->Bind(std::move(module_creator));
      module_factory->addWrappers(init_module_factory->moduleWrappers());
      RegisterAnimaXPreloadModule(module_factory.get(), true);
      module_factory_ = module_factory;
      LynxConfig* globalConfig = [LynxEnv sharedInstance].config;
      if (_config != globalConfig && globalConfig) {
        module_factory->parent = globalConfig.moduleFactoryPtr;
      }
      // Init context finder
      std::shared_ptr<lynx::runtime::js::LynxContextFinderDarwin> context_finder =
          std::make_shared<lynx::runtime::js::SharedLynxContextFinderDarwin>();
      NSString* url = [_context getLynxView].url;
      context_finder->RegisterContext(std::to_string(_context.instanceId), _context,
                                      lynx::base::SafeStringConvert([url UTF8String]));
      module_factory->SetContextFinder(context_finder);
      module_factory->lynxModuleExtraData_ = _lynxModuleExtraData;
      // Init extra data
      if (_extra == nil) {
        _extra = [[NSMutableDictionary alloc] init];
      }
      [_extra addEntriesFromDictionary:[module_factory->extraWrappers() copy]];
      // Set modulefactory shared ptr to lynxviewgroup config
      [_lynxViewGroup.config setSharedModuleFactoryPtr:module_factory];
    }
    if (!_enableJSRuntime) {
      return nullptr;
    }
    // Create NativeModuleManager related to platform call, JSModuleManager
    // related to JS FFI (JSI, NAPI, Lepus) in BTSRuntime
    std::shared_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager =
        std::make_shared<lynx::pub::LynxNativeModuleManager>();
    native_module_manager->SetPlatformModuleFactory(module_factory);
    native_module_manager->SetContextID(_context.instanceId);
    auto ui_delegate = reinterpret_cast<lynx::tasm::UIDelegate*>([_lynxUIRenderer uiDelegate]);
    native_module_manager->SetModuleFactory(ui_delegate->GetCustomModuleFactory());

    return native_module_manager;
  }

  if (_runtime) {
    module_factory = [_runtime moduleFactoryPtr].lock();
    if (module_factory) {
      // Merge NativeModules
      module_factory->addModuleParamWrapperIfAbsent(_config.moduleFactoryPtr->getModuleClasses());
    } else {
      _LogE(@"RuntimeStandalone's module_manager shouldn't be null!");
    }
  }
  if (!module_factory) {
    module_factory = std::make_shared<lynx::runtime::js::ModuleFactoryDarwin>();
    std::unique_ptr<lynx::runtime::js::ModuleCreatorDarwin> module_creator =
        std::make_unique<lynx::runtime::js::CommonModuleCreator>();
    module_factory->Bind(std::move(module_creator));
    if (_config) {
      TRACE_EVENT(LYNX_TRACE_CATEGORY, MODULE_MANAGER_ADD_WRAPPERS);
      module_factory->addWrappers([_builder getModuleWrapper]);
    }
  }
  RegisterAnimaXPreloadModule(module_factory.get(), false);
  module_factory_ = module_factory;

  LynxConfig* globalConfig = [LynxEnv sharedInstance].config;
  if (_config != globalConfig && globalConfig) {
    module_factory->parent = globalConfig.moduleFactoryPtr;
  }

  std::shared_ptr<lynx::runtime::js::LynxContextFinderDarwin> context_finder =
      std::make_shared<lynx::runtime::js::CommonLynxContextFinderDarwin>();
  NSString* url = [_context getLynxView].url;
  context_finder->RegisterContext("", _context, lynx::base::SafeStringConvert([url UTF8String]));
  module_factory->SetContextFinder(context_finder);

  module_factory->lynxModuleExtraData_ = _lynxModuleExtraData;

  // register auth module blocks
  for (LynxMethodBlock methodAuth in _config.moduleFactoryPtr->methodAuthWrappers()) {
    module_factory->registerMethodAuth(methodAuth);
  }

  // register piper session info block
  for (LynxMethodSessionBlock methodSessionBlock in _config.moduleFactoryPtr
           ->methodSessionWrappers()) {
    module_factory->registerMethodSession(methodSessionBlock);
  }

  if (_extra == nil) {
    _extra = [[NSMutableDictionary alloc] init];
  }
  [_extra addEntriesFromDictionary:[module_factory->extraWrappers() copy]];

  [self setUpBuiltModuleWithFactory:module_factory.get()];
  if (_enableLepusModule) {
    [self setUpLepusModulesWithFactory:module_factory.get()];
  }

  if (!_enableJSRuntime) {
    return nullptr;
  }
  // Create NativeModuleManager related to platform call, JSModuleManager
  // related to JS FFI (JSI, NAPI, Lepus) in BTSRuntime
  std::shared_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager =
      std::make_shared<lynx::pub::LynxNativeModuleManager>();
  native_module_manager->SetPlatformModuleFactory(module_factory);
  auto ui_delegate = reinterpret_cast<lynx::tasm::UIDelegate*>([_lynxUIRenderer uiDelegate]);
  native_module_manager->SetModuleFactory(ui_delegate->GetCustomModuleFactory());

  return native_module_manager;
}

- (void)setUpLepusModulesWithFactory:(lynx::runtime::js::ModuleFactoryDarwin*)module_factory {
  self.lepusModulesClasses = [NSMutableDictionary new];
  if (module_factory->parent) {
    [self.lepusModulesClasses addEntriesFromDictionary:module_factory->parent->modulesClasses_];
  }
  [self.lepusModulesClasses addEntriesFromDictionary:module_factory->modulesClasses_];
}

- (void)setUpBuiltModuleWithFactory:(lynx::runtime::js::ModuleFactoryDarwin*)module_factory {
  // The parameterless built-in wrappers are immutable metadata. Share them across factories so
  // subsequent LynxView creation does not repeatedly allocate the same wrappers. Modules with
  // per-view state must still be registered on each factory.
  module_factory->addWrappers(GetSharedBuiltInModuleWrappers());
  LynxFetchModuleEventSender* eventSender = [[LynxFetchModuleEventSender alloc] init];
  eventSender.eventSender = _context;
  module_factory->registerModule(LynxFetchModule.class, eventSender, true);
  [_devTool registerModule:self];
}

- (lynx::shell::ShellOption)setUpShellOption {
  lynx::shell::ShellOption option;
  option.view_id_ = static_cast<lynx::base::LynxEntityId>(self.logContext.viewId);
  option.enable_js_ = self.enableJSRuntime;
  option.enable_js_group_thread_ = _enableJSGroupThread;
  if (_enableJSGroupThread) {
    option.js_group_thread_name_ = [_runtimeOptions groupThreadName];
  }
  option.enable_multi_tasm_thread_ =
      _enableMultiAsyncThread ||
      [[LynxEnv sharedInstance] boolFromExternalEnv:LynxEnvEnableMultiTASMThread defaultValue:NO];
  option.enable_multi_layout_thread_ =
      _enableMultiAsyncThread ||
      [[LynxEnv sharedInstance] boolFromExternalEnv:LynxEnvEnableMultiLayoutThread defaultValue:NO];
  option.enable_async_hydration_ = _enableAsyncHydration;
  option.enable_vsync_aligned_msg_loop_ = _enableVSyncAlignedMessageLoop;
  if (_runtime) {
    option.instance_id_ = _runtime.runtimeActor->GetInstanceId();
  }
  option.page_options_.SetInstanceID(option.instance_id_);
  option.page_options_.SetEmbeddedMode(static_cast<lynx::tasm::EmbeddedMode>(_embeddedMode));
  option.page_options_.SetHasLogicExecutor(_lynxViewGroup.logicExecutor != nil);
  option.page_options_.SetDebuggable(_debuggable);
  // Experimental first-timeout scaling; scheduled to be removed on 2026-10-30.
  if ([_lynxUIRenderer respondsToSelector:@selector(getFirstTimeoutScaleTargetDelayMs:factor:)]) {
    int32_t target_delay_ms = 0;
    double factor = 0.0;
    if ([(id<LynxFirstTimeoutScaleProvider>)_lynxUIRenderer
            getFirstTimeoutScaleTargetDelayMs:&target_delay_ms
                                       factor:&factor]) {
      option.page_options_.SetFirstTimeoutScale(target_delay_ms, factor);
    }
  }
  return option;
}

#pragma mark-- Setup

- (void)setUpWithBuilder:(LynxViewBuilder*)builder screenSize:(CGSize)screenSize {
  /// UIRenderer
  [self setUpUIRendererWithBuilder:builder screenSize:screenSize];

  if ([_lynxUIRenderer respondsToSelector:@selector(updateScreenMetrics:)]) {
    LynxScreenMetrics* screenMetrics =
        [[LynxScreenMetrics alloc] initWithScreenSize:builder.screenSize scale:builder.screenScale];
    [_lynxUIRenderer updateScreenMetrics:screenMetrics];
  }
  if (_isEngineInitFromReusePool &&
      [_lynxUIRenderer respondsToSelector:@selector(updateViewportMetrics:)]) {
    [_lynxUIRenderer updateViewportMetrics:nil];
  }

  /// LynxShell
  [self setUpLynxShellWithLastInstanceId:kUnknownInstanceId];

  /// Event
  [self setUpEventHandler];
}

- (void)setUpUIRendererWithBuilder:(LynxViewBuilder*)builder screenSize:(CGSize)screenSize {
  _context = [[LynxContext alloc] initWithContainerView:_containerView];
  _context.hasLynxViewGroup = builder.lynxViewGroup != nil;
  _context.engineProxy = _lynxEngineProxy;
  _context.enableJSRuntime = _enableJSRuntime;
  [_context setEmbeddedMode:_embeddedMode];
  [self setUpResourceProviderWithBuilder:builder];
  _lynxUIRenderer = [builder.uiRendererCreator createUIRendererWithContext:_context
                                                             containerView:_containerView
                                                                   builder:builder
                                                          providerRegistry:_providerRegistry];
  [_devTool attachLynxUIOwner:[_lynxUIRenderer uiOwner]];

  [self setUpShadowNodeOwner];
  [self setUpUIDelegate];
}

- (void)setUpResourceProviderWithBuilder:(LynxViewBuilder*)builder {
  LynxProviderRegistry* registry = [[LynxProviderRegistry alloc] init];
  NSDictionary* providers = [LynxEnv sharedInstance].resoureProviders;
  for (NSString* globalKey in providers) {
    [registry addLynxResourceProvider:globalKey provider:providers[globalKey]];
  }
  providers = [builder getLynxResourceProviders];
  for (NSString* key in providers) {
    [registry addLynxResourceProvider:key provider:providers[key]];
  }
  _providerRegistry = registry;
}

#pragma mark-- Reset

- (void)reset:(int32_t)lastInstanceId {
  [self setUpShadowNodeOwner];
  [self setUpUIDelegate];
  [self setUpLynxShellWithLastInstanceId:lastInstanceId];
  [self setUpEventHandler];
}

@end
