// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LUIErrorHandling.h>
#import <Lynx/LynxContext+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxError.h>
#import <Lynx/LynxEventHandler.h>
#import <Lynx/LynxGlobalObserver.h>
#import <Lynx/LynxRenderer.h>
#import <Lynx/LynxRendererHost.h>
#import <Lynx/LynxResourceServiceFetcher.h>
#import <Lynx/LynxRootUI.h>
#import <Lynx/LynxScrollFluency.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxServiceDevToolProtocol.h>
#import <Lynx/LynxShadowNode.h>
#import <Lynx/LynxShadowNodeOwner.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxUIRendererProtocol.h>
#import <Lynx/LynxUI.h>
#import <Lynx/LynxUIReportInfoDelegate.h>
#import <Lynx/LynxView+Internal.h>
#import "LynxTouchHandler+Internal.h"
#import "LynxUIExposure+Internal.h"
#import "LynxUIIntersectionObserver.h"

#import "../utils/LynxScreenScaleUtils.h"

static void LynxInvokeVoidSelector(id target, SEL selector) {
  if (target == nil || ![target respondsToSelector:selector]) {
    return;
  }
  void (*function)(id, SEL) = (void (*)(id, SEL))[target methodForSelector:selector];
  if (function != NULL) {
    function(target, selector);
  }
}

static void LynxRefreshRendererHostsInView(UIView* view) {
  if (view == nil) {
    return;
  }
  if ([view conformsToProtocol:@protocol(LynxRendererHost)]) {
    LynxRenderer* renderer = ((UIView<LynxRendererHost>*)view).renderer;
    LynxInvokeVoidSelector(renderer, @selector(lynx_refreshScreenScale));
  }
  for (UIView* subview in view.subviews) {
    LynxRefreshRendererHostsInView(subview);
  }
}

static void LynxRefreshUIScreenScale(LynxUI* ui) {
  if (ui == nil) {
    return;
  }
  LynxInvokeVoidSelector(ui, @selector(lynx_refreshScreenScale));
  if (ui.backgroundManager != nil) {
    [ui.backgroundManager applyEffect];
  }
  for (LynxUI* child in ui.children) {
    LynxRefreshUIScreenScale(child);
  }
}

@implementation LynxUIContext {
  BOOL _isDev;
  BOOL _hasSelectedGestureHandlerImplementation;
}

- (instancetype)initWithScreenMetrics:(LynxScreenMetrics*)screenMetrics {
  if (self = [super init]) {
    _screenMetrics = screenMetrics;
    _isDev = [LynxService(LynxServiceDevToolProtocol) inspectorOwnerClass] ? YES : NO;
    // Be in charge of notifying exposure detection can be executed when the UI has changed.
    _observer = [[LynxGlobalObserver alloc] init];
    _uiExposure = [[LynxUIExposure alloc] initWithObserver:_observer];
    _fluencyInnerListener = [[LynxScrollFluency alloc] init];
    _defaultAutoResumeAnimation = [LynxEnv.sharedInstance getAutoResumeAnimation];
    _defaultEnableNewTransformOrigin = [LynxEnv.sharedInstance getEnableNewTransformOrigin];
    if ([LynxResourceServiceFetcher ensureLynxService]) {
      _resourceServiceFetcher = [[LynxResourceServiceFetcher alloc] init];
    }
    _enableTextNonContiguousLayout = YES;
    _enableImageDownsampling = NO;
    _enableNewImage = YES;
    _trailUseNewImage = NO;
    _logBoxImageSizeWarningThreshold = -1;
  }
  return self;
}

- (void)updateScreenMetrics:(LynxScreenMetrics*)screenMetrics {
  const CGFloat oldScale = LynxResolveScreenScale(_screenMetrics);
  _screenMetrics = screenMetrics;
  const CGFloat newScale = LynxResolveScreenScale(_screenMetrics);
  if (fabs(newScale - oldScale) <= 1e-6) {
    return;
  }
  LynxRefreshUIScreenScale(self.rootUI);
  UIView* rootView = self.rootView;
  if (rootView == nil) {
    rootView = self.rootUI.view;
  }
  LynxRefreshRendererHostsInView(rootView);
}

- (void)updateViewportMetrics:(nullable LynxViewportMetrics*)viewportMetrics {
  _viewportMetrics = viewportMetrics;
}

- (void)updateScreenSize:(CGSize)screenSize {
  _screenMetrics = [[LynxScreenMetrics alloc] initWithScreenSize:screenSize
                                                           scale:_screenMetrics.scale];
}

- (void)onGestureRecognized {
  if (self.eventHandler != nil) {
    [self.eventHandler onGestureRecognized];
  }
}

- (void)onGestureRecognizedByUI:(LynxUI*)ui {
  if (self.eventHandler != nil) {
    [self.eventHandler onGestureRecognizedByEventTarget:ui];
  }
}

- (void)onPlatformGestureStatusChanged:(LynxGestureHandlerState)status {
  if (self.eventHandler != nil) {
    [self.eventHandler onPlatformGestureStatusChanged:status];
  }
}

- (void)onPropsChangedByUI:(LynxUI*)ui {
  if (self.eventHandler != nil) {
    [self.eventHandler onPropsChangedByEventTarget:ui];
  }
}

- (BOOL)isTouchMoving {
  return [self.eventHandler.touchRecognizer isTouchMoving];
}

// deprecated: use didReceiveResourceError:withSource:type: instead
- (void)didReceiveResourceError:(NSError*)error {
  if (_errorHandler && [_errorHandler respondsToSelector:@selector(didReceiveResourceError:)]) {
    [_errorHandler didReceiveResourceError:error];
  }
}

- (void)didReceiveResourceError:(LynxError*)error
                     withSource:(NSString*)resourceUrl
                           type:(NSString*)type {
  [_errorHandler didReceiveResourceError:error withSource:resourceUrl type:type];
}

- (void)reportLynxError:(LynxError*)error {
  [_errorHandler reportLynxError:error];
}

/// Deprecated: use reportLynxError instead
- (void)reportError:(NSError*)error {
  [_errorHandler reportError:error];
}

- (void)didReceiveException:(NSException*)exception
                withMessage:(NSString*)message
                      forUI:(LynxUI*)ui {
  // stack message
  NSArray<NSString*>* stacks = exception.callStackSymbols;
  NSMutableString* stackInfo = [NSMutableString string];
  // save the first 20 lines of information on the stack
  for (NSUInteger i = 0; i < MIN(stacks.count, (NSUInteger)20); ++i) {
    [stackInfo appendFormat:@"%@\n", stacks[i]];
  }
  NSMutableDictionary* userInfo = [[NSMutableDictionary alloc] init];
  [userInfo setValue:message forKey:LynxErrorUserInfoKeyMessage];
  [userInfo setValue:stackInfo forKey:LynxErrorUserInfoKeyStackInfo];
  // custom info
  if ([ui conformsToProtocol:@protocol(LynxUIReportInfoDelegate)]) {
    if ([ui respondsToSelector:@selector(reportUserInfoOnError)]) {
      [userInfo setValue:[(id<LynxUIReportInfoDelegate>)ui reportUserInfoOnError]
                  forKey:LynxErrorUserInfoKeyCustomInfo];
    }
  }
  LynxError* error = [LynxError lynxErrorWithCode:ECLynxExceptionPlatform userInfo:userInfo];
  [self didReceiveResourceError:error];
}

- (NSNumber*)getLynxRuntimeId {
  UIView* rootView = [self rootView];
  if (rootView != nil && [rootView respondsToSelector:@selector(getLynxRuntimeId)]) {
    return [rootView performSelector:@selector(getLynxRuntimeId)];
  }
  return nil;
}

- (nullable id<LynxResourceFetcher>)getGenericResourceFetcher {
  if (_resourceFetcher != nil &&
      [_resourceFetcher respondsToSelector:@selector
                        (requestAsyncWithResourceRequest:type:lynxResourceLoadCompletedBlock:)] &&
      [_resourceFetcher respondsToSelector:@selector(requestSyncWithResourceRequest:type:)]) {
    return _resourceFetcher;
  }
  return _resourceServiceFetcher;
}

/**
 * This is a temporary workaround to disable the new fetcher mechanism
 * (GenericFetcher/MediaFetcher/TemplateFetcher) when a custom fetcher is present, because the
 * container has not yet been adapted to support custom fetchers for these new types.
 * TODO: This logic should be removed once the container is updated to handle custom fetchers
 * correctly.
 */
- (id<LynxGenericResourceFetcher>)genericResourceFetcher {
  if (self.lynxContext.hasCustomGenericFetcher) {
    return nil;
  }
  return _genericResourceFetcher;
}

- (id<LynxMediaResourceFetcher>)mediaResourceFetcher {
  if (self.lynxContext.hasCustomMediaFetcher) {
    return nil;
  }
  return _mediaResourceFetcher;
}

- (id<LynxTemplateResourceFetcher>)templateResourceFetcher {
  if (self.lynxContext.hasCustomTemplateFetcher) {
    return nil;
  }
  return _templateResourceFetcher;
}

- (BOOL)isDev {
  return _isDev && [[LynxEnv sharedInstance] automationEnabled];
}

- (void)addUIToExposedMap:(LynxUI*)ui {
  [self addUIToExposedMap:ui withUniqueIdentifier:nil extraData:nil useOptions:nil];
}

- (void)addUIToExposedMap:(LynxUI*)ui
     withUniqueIdentifier:(NSString*)uniqueID
                extraData:(NSDictionary*)data
               useOptions:(NSDictionary*)options {
  // Since the exposure node using the custom event method can also set the exposure-related
  // properties, we choose to check whether the node is bound to the relevant event here to avoid
  // modifying it in multiple places.
  if (!uniqueID &&
      ([ui.eventSet objectForKey:@"uiappear"] || [ui.eventSet objectForKey:@"uidisappear"])) {
    [_uiExposure addLynxUI:ui
        withUniqueIdentifier:[NSString stringWithFormat:@"%ld", (long)ui.sign]
                   extraData:data
                  useOptions:@{@"sendCustom" : @YES}];
  }

  // Native components can call this interface to reuse the exposure capability.
  [_uiExposure addLynxUI:ui withUniqueIdentifier:uniqueID extraData:data useOptions:options];
}

- (void)removeUIFromExposedMap:(LynxUI*)ui {
  [self removeUIFromExposedMap:ui withUniqueIdentifier:nil];
}

- (void)removeUIFromExposedMap:(LynxUI*)ui withUniqueIdentifier:(NSString*)uniqueID {
  // Since the exposure node using the custom event method can also set the exposure-related
  // properties, we choose to check whether the node is bound to the relevant event here to avoid
  // modifying it in multiple places.
  if (!uniqueID &&
      ([ui.eventSet objectForKey:@"uiappear"] || [ui.eventSet objectForKey:@"uidisappear"])) {
    [_uiExposure removeLynxUI:ui
         withUniqueIdentifier:[NSString stringWithFormat:@"%ld", (long)ui.sign]];
  }

  // Native components can call this interface to reuse the exposure capability.
  [_uiExposure removeLynxUI:ui withUniqueIdentifier:uniqueID];
}

- (LynxUIIntersectionObserverManager*)intersectionManager {
  // TODO(hexionghui): move intersectionObserver into LynxUI Lib. To enable intersection observer
  // can work out of Lynx Template Context.
  return [_rootUI.lynxView.templateRender.lynxUIRenderer getLynxUIIntersectionObserverManager];
}

- (void)removeUIFromIntersectionManager:(LynxUI*)ui {
  [[self intersectionManager] removeAttachedIntersectionObserver:ui];
}

- (void)stopExposure:(NSDictionary*)options {
  __weak typeof(self) weakSelf = self;
  [self runOnUIThreadSafely:^{
    __strong typeof(weakSelf) strongSelf = weakSelf;
    if (strongSelf) {
      [strongSelf.uiExposure stopExposure:options];
    }
  }];
}

- (void)resumeExposure {
  __weak typeof(self) weakSelf = self;
  [self runOnUIThreadSafely:^{
    __strong typeof(weakSelf) strongSelf = weakSelf;
    if (strongSelf) {
      [strongSelf.uiExposure resumeExposure];
    }
  }];
}

- (void)runOnUIThreadSafely:(dispatch_block_t)block {
  if ([NSThread isMainThread]) {
    block();
  } else {
    dispatch_async(dispatch_get_main_queue(), block);
  }
}

#pragma mark - Page configs

- (void)setUIConfig:(id<LUIConfig>)config {
  [self setDefaultOverflowVisible:config.defaultOverflowVisible];
  [self setEnableTextRefactor:config.enableTextRefactor];
  [self setEnableTextOverflow:config.enableTextOverflow];
  [self setEnableNewClipMode:config.enableNewClipMode];
  [self setDefaultImplicitAnimation:config.globalImplicit];
  [self setEnableA11yIDMutationObserver:config.enableA11yIDMutationObserver];
  [self setEnableEventThrough:config.enableEventThrough];
  [self setEnableEventThroughInheritFromPage:config.enableEventThroughInheritFromPage];
  [self setEnableBackgroundShapeLayer:config.enableBackgroundShapeLayer];
  [self setEnableExposureUIMargin:config.enableExposureUIMargin];
  [self setEnableTextLanguageAlignment:config.enableTextLanguageAlignment];
  [self setEnableXTextLayoutReused:config.enableXTextLayoutReused];
  [self setEnableFiberArch:config.enableFiberArch];
  [self setEnableNewGesture:config.enableNewGesture];
  [self setCSSAlignWithLegacyW3c:config.CSSAlignWithLegacyW3C];
  [self setTargetSdkVersion:config.targetSdkVersion];

  self.imageMonitorEnabled = config.imageMonitorEnabled;
  self.devtoolEnabled = config.devtoolEnabled;
  self.fixNewImageDownSampling = config.fixNewImageDownSampling;
  // If EnableLynxFluency is configured, Lynx will determine whether to enable fluency
  // metics based on this probability when creating a LynxView.
  [self.fluencyInnerListener setPageConfigProbability:config.fluencyPageConfigProbability];

  [self setEnableTextLayerRender:config.enableTextLayerRenderer];

  [self setEnableTextNonContiguousLayout:config.enableTextNonContiguousLayout];
  [self setEnableImageDownsampling:config.enableImageDownsampling];
  [self setEnableNewImage:config.enableNewImage];
  [self setTrailUseNewImage:config.trailUseNewImage];
  [self setLogBoxImageSizeWarningThreshold:config.logBoxImageSizeWarningThreshold];
  [self setEnableTextLayoutCache:config.enableTextLayoutCache];
  [self setEnableTextGradientOpt:config.enableTextGradientOpt];
  [self setEnableExposureWhenReload:config.enableExposureWhenReload];
  [self setEnableNewSticky:config.enableNewSticky];
  [self setEnableiOSAnimationLayerForExposure:config.enableiOSAnimationLayerForExposure];
}

- (void)setEnableUnifiedGestureHandler:(BOOL)enable {
  // Keep one implementation per page until its view tree is reset.
  if (_hasSelectedGestureHandlerImplementation) {
    return;
  }
  _enableUnifiedGestureHandler = enable;
  _hasSelectedGestureHandlerImplementation = YES;
}

- (void)resetGestureHandlerImplementationSelection {
  _hasSelectedGestureHandlerImplementation = NO;
}

- (BOOL)isUsingUnifiedGestureHandler {
  return self.eventHandler.touchRecognizer.unifiedGestureArena != nil;
}

- (void)setDefaultOverflowVisible:(BOOL)enable {
  _defaultOverflowVisible = enable;
}

- (void)setEnableTextNonContiguousLayout:(BOOL)enable {
  _enableTextNonContiguousLayout = enable;
}

- (void)setEnableTextLayerRender:(BOOL)enable {
  _enableTextLayerRender = enable;
}

- (void)setEnableTextLayoutCache:(BOOL)enable {
  _enableTextLayoutCache = enable;
}

- (void)setEnableTextGradientOpt:(BOOL)enableTextGradientOpt {
  _enableTextGradientOpt = enableTextGradientOpt;
}

- (void)setDefaultImplicitAnimation:(BOOL)enable {
  _defaultImplicitAnimation = enable;
}

- (void)setEnableTextRefactor:(BOOL)enable {
  _enableTextRefactor = enable;
}

- (void)setEnableTextOverflow:(BOOL)enable {
  _enableTextOverflow = enable;
}

- (void)setEnableNewClipMode:(BOOL)enable {
  _enableNewClipMode = enable;
}

- (void)setEnableA11yIDMutationObserver:(BOOL)enable {
  _enableA11yIDMutationObserver = enable;
}

- (void)setEnableEventThrough:(BOOL)enable {
  _enableEventThrough = enable;
}

- (void)setEnableEventThroughInheritFromPage:(BOOL)enable {
  _enableEventThroughInheritFromPage = enable;
}

- (void)setEnableBackgroundShapeLayer:(BOOL)enable {
  _enableBackgroundShapeLayer = enable;
}

- (void)setEnableFiberArch:(BOOL)enable {
  _enableFiberArch = enable;
}

- (void)setEnableExposureUIMargin:(BOOL)enable {
  _enableExposureUIMargin = enable;
}

- (void)setEnableNewGesture:(BOOL)enable {
  _enableNewGesture = enable;
}

- (void)setEnableTextLanguageAlignment:(BOOL)enable {
  _enableTextLanguageAlignment = enable;
}

- (void)setEnableXTextLayoutReused:(BOOL)enableXTextLayoutReused {
  _enableXTextLayoutReused = enableXTextLayoutReused;
}

- (void)setCSSAlignWithLegacyW3c:(BOOL)algin {
  _cssAlignWithLegacyW3c = algin;
}

- (void)setTargetSdkVersion:(NSString*)version {
  _targetSdkVersion = version;
}

- (void)setEnableImageDownsampling:(BOOL)enable {
  _enableImageDownsampling = enable;
}

- (void)setEnableNewImage:(BOOL)enable {
  _enableNewImage = enable;
}

- (void)setTrailUseNewImage:(BOOL)enable {
  _trailUseNewImage = enable;
}

- (void)setLogBoxImageSizeWarningThreshold:(NSInteger)threshold {
  _logBoxImageSizeWarningThreshold = threshold;
}

- (void)setEnableExposureWhenReload:(BOOL)enable {
  _enableExposureWhenReload = enable;
}

- (void)setEnableNewSticky:(BOOL)enable {
  _enableNewSticky = enable;
}

- (void)setEnableiOSAnimationLayerForExposure:(BOOL)enable {
  _enableiOSAnimationLayerForExposure = enable;
}

- (int32_t)instanceId {
  return self.rootView.instanceId;
}

- (void)findShadowNodeAndRunTask:(NSInteger)sign task:(void (^)(LynxShadowNode*))task {
  __weak __typeof(self) weakSelf = self;
  [self.lynxContext runOnLayoutThread:^{
    __strong __typeof(weakSelf) strongSelf = weakSelf;
    if (strongSelf) {
      LynxShadowNode* node = [strongSelf.nodeOwner nodeWithSign:sign];
      if (node) {
        task(node);
      }
    }
  }];
}

@end
