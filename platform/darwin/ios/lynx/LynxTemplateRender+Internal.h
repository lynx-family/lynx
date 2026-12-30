// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxRuntimeLifecycleListener.h>
#import <Lynx/LynxTemplateRender.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxUIRenderer.h>

NS_ASSUME_NONNULL_BEGIN

@class LynxEvent;
@class LynxError;
@class LynxEngineProxy;
@class LynxGestureArenaManager;
@class LynxPerformanceController;
@class LynxShadowNodeOwner;

@protocol LynxUIRendererProtocol;

@interface LynxTemplateRender ()

@property(nonatomic, assign, readonly) BOOL templateLoaded;
- (void)dispatchTransferEvent:(NSString *)type data:(NSDictionary *)data;

/**
 * used by FrameView
 */
- (instancetype)initWithBuilderBlock:(void (^_Nullable)(NS_NOESCAPE LynxViewBuilder *_Nonnull))block
                       containerView:(UIView<LUIBodyView> *_Nullable)containerView;

- (NSInteger)logBoxImageSizeWarningThreshold;

- (void)didMoveToWindow:(BOOL)windowIsNil;

- (void)runOnTasmThread:(dispatch_block_t)task;
- (BOOL)onLynxEvent:(LynxEvent *)event;
/**
 * Dispatch error to LynxTemplateRender
 */
- (void)onErrorOccurred:(LynxError *)error;
/// Generated in the LynxShell, id of template instance.
/// instanceId is a value greater than or equal to 0, the initial value is -1.
- (int32_t)instanceId;

- (LynxGestureArenaManager *)getGestureArenaManager;

- (LynxEngineProxy *)getEngineProxy;

- (void *_Nullable)lynxShellHandle;

- (void)markDirty;

- (id<LynxUIRendererProtocol>)lynxUIRenderer;

- (LynxShadowNodeOwner *)shadowNodeOwner;

- (LynxUIOwner *)uiOwner;

- (LynxPerformanceController *)performanceController;

- (void)updateGenericInfoURL:(NSString *)url;

- (void)setAttachLynxPageUICallback:(attachLynxPageUI)callback;

/**
 * updateFrame for setUp and FrameView
 */
- (void)updateFrame:(CGRect)frame;

- (LynxViewBuilderBlock)getLynxViewBuilderBlock;

- (void)detachLynxEngine;

- (BOOL)DispatchPlatformInputEvent:(NSArray *)iEventData withData:(NSArray *)fEventData;

- (void)DispatchPlatformLongPress;
- (void)DispatchPlatformLongPressForRoot:(NSInteger)rootSign;

- (void)DispatchPlatformTap;
- (void)DispatchPlatformTap:(BOOL)allowTap;
- (void)DispatchPlatformTap:(BOOL)allowTap forRoot:(NSInteger)rootSign;

- (void)SetPlatformEventRootActive:(NSInteger)rootSign active:(BOOL)active;

- (void)SetPlatformEventRootOffset:(NSInteger)rootSign
                           offsetX:(CGFloat)offsetX
                           offsetY:(CGFloat)offsetY;

- (void)SetPlatformEventRootSize:(NSInteger)rootSign size:(CGSize)size;

- (LynxPlatformEventBehavior)HitTestAndCachePlatformEventBehavior:(NSInteger)rootSign
                                                            point:(CGPoint)point;

- (NSArray<NSNumber *> *)GetCachedConsumeSlideEventAngles;
- (NSArray<NSNumber *> *)GetCachedConsumeSlideEventAnglesForRoot:(NSInteger)rootSign;

// Used by LynxView to forward snapshot requests to the native shell.
+ (void)takeHeapSnapshot:(nonnull NSString *)outputFile
                callback:(void (^_Nullable)(NSString *_Nullable error))callback
                    type:(nonnull NSString *)type
                lynxView:(LynxView *)lynxView;

+ (void)takeBtsResidualHeapSnapshot:(nonnull NSString *)outputFile
                           callback:(void (^_Nullable)(NSString *_Nullable error))callback
                         instanceId:(int32_t)instanceId;

@end

NS_ASSUME_NONNULL_END
