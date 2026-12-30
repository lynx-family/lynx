// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/DevToolLogLevel.h>
#import <Lynx/LynxCustomGestureRecognizer.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxEventHandler+Internal.h>
#import <Lynx/LynxGestureHandlerTrigger.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxRootUI.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxTouchHandler+Internal.h>
#import <Lynx/LynxTouchHandler.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <Lynx/LynxUIKitAPIAdapter.h>
#import <Lynx/LynxUnitUtils.h>
#import <Lynx/LynxView+Internal.h>
#import <Lynx/LynxView.h>
#import <Lynx/LynxViewInternal.h>
#import <Lynx/LynxWeakProxy.h>
#import <Lynx/UIView+Lynx.h>
#import "LynxGestureArenaManager.h"
#import "LynxUIOwner+Private.h"
#import "LynxUnifiedGestureArena.h"

#include <stdint.h>

@interface LynxTouchHandler (CurrentTargetTouchPosition)
- (NSDictionary<NSNumber*, NSValue*>*)currentTargetPointMapForTarget:(id<LynxEventTarget>)target
                                                           pagePoint:(CGPoint)pagePoint
                                                           eventName:(NSString*)eventName;
@end

static const int64_t kCurrentLynxPageOnlyEventID = INT64_MIN;

static BOOL ShouldDispatchTouchEventInCurrentLynxPageOnly(LynxUI* rootUI) {
  id pageRootUI = rootUI.context.rootUI;
  return rootUI != nil && pageRootUI != nil && rootUI != pageRootUI;
}

static BOOL LynxGestureMatchesPanInterceptClasses(UIGestureRecognizer* gesture, Class gestureClass,
                                                  Class viewClass, BOOL hasViewTag,
                                                  NSInteger viewTag) {
  if (gesture == nil || gesture.view == nil || gestureClass == Nil || viewClass == Nil) {
    return NO;
  }
  return [gesture isKindOfClass:gestureClass] && [gesture.view isKindOfClass:viewClass] &&
         hasViewTag && gesture.view.tag == viewTag;
}

@interface LynxUI (PanInterceptClass)

- (Class)iosPanInterceptViewClass;
- (Class)iosPanInterceptGestureClass;
- (NSInteger)iosPanInterceptViewTag;
- (BOOL)hasIosPanInterceptViewTag;

@end

#pragma mark - LynxEventHandler
@interface LynxEventHandler ()

@property(nonatomic, readwrite) BOOL gestureRecognized;
@property(nonatomic, assign) BOOL dispatchTouchEventInCurrentLynxPageOnly;

- (BOOL)isSystemBackGesture:(UIGestureRecognizer*)gesture;
- (BOOL)shouldInterceptSystemBackGesture:(UIGestureRecognizer*)gesture
                           withDirection:(enum LynxPanInterceptDirection)direction
                       andInterceptScope:(enum LynxPanInterceptScope)scope;
- (BOOL)hasActivePlatformGesture;

@end

#pragma mark - CustomGestureRecognizerDelegate
@interface CustomGestureRecognizerDelegate : NSObject <UIGestureRecognizerDelegate>

- (instancetype)initWithEventHandler:(LynxEventHandler*)eventHandler;

@property(weak) LynxEventHandler* eventHandler;

@end

@implementation CustomGestureRecognizerDelegate

- (instancetype)initWithEventHandler:(LynxEventHandler*)eventHandler {
  self = [super init];
  if (self) {
    self.eventHandler = eventHandler;
  }
  return self;
}

@end

#pragma mark - TapGestureRecognizerDelegate
@interface TapGestureRecognizerDelegate : CustomGestureRecognizerDelegate

@end

@implementation TapGestureRecognizerDelegate

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldRequireFailureOfGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
  return self.eventHandler.longPressRecognizer == otherGestureRecognizer;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldRecognizeSimultaneouslyWithGestureRecognizer:
        (UIGestureRecognizer*)otherGestureRecognizer {
  BOOL res = NO;
  if ([otherGestureRecognizer.view isDescendantOfView:self.eventHandler.rootView]) {
    if ([otherGestureRecognizer.view isKindOfClass:[UIScrollView class]] &&
        (((UIScrollView*)otherGestureRecognizer.view).isDragging) &&
        otherGestureRecognizer.state == UIGestureRecognizerStateChanged) {
      [self.eventHandler onGestureRecognizedByEventTarget:self.eventHandler.touchTarget];
    } else if (otherGestureRecognizer.view.lynxEnableTapGestureSimultaneously) {
      res = YES;
    }
  } else if (self.eventHandler.enableSimultaneousTap) {
    res = YES;
  }
  if (!res && otherGestureRecognizer.view != self.eventHandler.rootView &&
      otherGestureRecognizer.state != UIGestureRecognizerStateFailed &&
      otherGestureRecognizer.state != UIGestureRecognizerStateCancelled) {
    if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
      [self.eventHandler.touchRecognizer
          showMessageOnConsole:
              [NSString stringWithFormat:@"LynxEventHandler: tap failed due to [gesture] %@ %@ %ld",
                                         NSStringFromClass([otherGestureRecognizer.view class]),
                                         NSStringFromClass([otherGestureRecognizer class]),
                                         otherGestureRecognizer.state]
                     withLevel:DevToolLogLevelWarning];
    }
    _LogW(@"LynxEventHandler: tap failed due to [gesture] %@ %@ %ld",
          NSStringFromClass([otherGestureRecognizer.view class]),
          NSStringFromClass([otherGestureRecognizer class]), otherGestureRecognizer.state);
  }
  return res;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
       shouldReceiveTouch:(UITouch*)touch {
  UIView* scrollableView = nil;

  if ([touch.view isKindOfClass:[UICollectionViewCell class]] ||
      [touch.view isKindOfClass:[UITableViewCell class]]) {
    scrollableView = touch.view.superview;
  } else if ([touch.view.superview isKindOfClass:[UICollectionViewCell class]] ||
             [touch.view.superview isKindOfClass:[UITableViewCell class]]) {
    scrollableView = touch.view.superview.superview;
  } else if ([touch.view isKindOfClass:[UICollectionView class]] ||
             [touch.view isKindOfClass:[UITableView class]]) {
    scrollableView = touch.view;
  }

  BOOL res = YES;
  if ([scrollableView isKindOfClass:[UICollectionView class]]) {
    res = !((UICollectionView*)scrollableView).isDecelerating;
  } else if ([scrollableView isKindOfClass:[UITableView class]]) {
    res = !((UITableView*)scrollableView).isDecelerating;
  }
  if (!res) {
    if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
      [self.eventHandler.touchRecognizer
          showMessageOnConsole:
              [NSString
                  stringWithFormat:@"LynxEventHandler: tap failed due to [view] %@ is decelerating",
                                   NSStringFromClass([scrollableView class])]
                     withLevel:DevToolLogLevelWarning];
    }
    _LogW(@"LynxEventHandler: tap failed due to [view] %@ is decelerating",
          NSStringFromClass([scrollableView class]));
    [self.eventHandler onGestureRecognizedByEventTarget:self.eventHandler.touchTarget];
  }
  return res;
}

@end

#pragma mark - LynxCustomPlatformGestureRecognizerDelegate
@interface LynxCustomPlatformGestureRecognizerDelegate : CustomGestureRecognizerDelegate

@property(nonatomic, readonly) NSMutableDictionary<NSString*, LynxWeakProxy*>* innerGestures;
@property(nonatomic, assign) BOOL platformGestureActive;

- (void)recordOtherGesture:(UIGestureRecognizer*)otherGestureRecognizer;
- (void)clearOtherGestures;
- (void)failOtherGestures;

@end

@implementation LynxCustomPlatformGestureRecognizerDelegate

- (instancetype)initWithEventHandler:(LynxEventHandler*)eventHandler {
  self = [super initWithEventHandler:eventHandler];
  if (self) {
    _innerGestures = [[NSMutableDictionary alloc] init];
  }
  return self;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldRecognizeSimultaneouslyWithGestureRecognizer:
        (UIGestureRecognizer*)otherGestureRecognizer {
  if ([gestureRecognizer.view isEqual:otherGestureRecognizer.view]) {
    return YES;
  }
  [self recordOtherGesture:otherGestureRecognizer];
  return !self.platformGestureActive;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldBeRequiredToFailByGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
  if ([gestureRecognizer.view isEqual:otherGestureRecognizer.view]) {
    return NO;
  } else {
    [self recordOtherGesture:otherGestureRecognizer];
  }
  return self.platformGestureActive;
}

- (NSArray<LynxWeakProxy*>*)otherGestures {
  return [_innerGestures allValues];
}

- (void)recordOtherGesture:(UIGestureRecognizer*)otherGestureRecognizer {
  [_innerGestures setValue:[LynxWeakProxy proxyWithTarget:otherGestureRecognizer]
                    forKey:[@(otherGestureRecognizer.hash) stringValue]];
}

- (void)clearOtherGestures {
  [_innerGestures removeAllObjects];
}

- (void)failOtherGestures {
  [[self otherGestures] enumerateObjectsUsingBlock:^(LynxWeakProxy* _Nonnull obj, NSUInteger idx,
                                                     BOOL* _Nonnull stop) {
    UIGestureRecognizer* otherGesture = (UIGestureRecognizer*)obj.target;
    if (otherGesture == nil ||
        [otherGesture.view isEqual:self.eventHandler.customPlatformGesture.view]) {
      return;
    }
    otherGesture.state = UIGestureRecognizerStateFailed;
  }];
}

@end

#pragma mark - LongPressGestureRecognizerDelegate
@interface LongPressGestureRecognizerDelegate : CustomGestureRecognizerDelegate

@property(nonatomic, readwrite) BOOL disableLongpressAfterScroll;

@end

@implementation LongPressGestureRecognizerDelegate

- (instancetype)initWithEventHandler:(LynxEventHandler*)eventHandler {
  self = [super initWithEventHandler:eventHandler];
  if (self) {
    self.disableLongpressAfterScroll = NO;
  }
  return self;
}

// Return NO, indicating that there is no otherGestureRecognizer that would cause gestureRecognizer
// to begin execution only after otherGestureRecognizer fails.
- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldRequireFailureOfGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
  // If this flag is true, long press gesture will not be recognized after triggering scrolling.
  if (self.disableLongpressAfterScroll) {
    if ([otherGestureRecognizer isKindOfClass:UIPanGestureRecognizer.class] &&
        [otherGestureRecognizer.view isKindOfClass:UIScrollView.class]) {
      if (((UIScrollView*)otherGestureRecognizer.view).isDecelerating) {
        return YES;
      }
    }
  }
  return NO;
}

// Return YES to allow gestureRecognizer and otherGestureRecognizer to be triggered simultaneously.
- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
    shouldRecognizeSimultaneouslyWithGestureRecognizer:
        (UIGestureRecognizer*)otherGestureRecognizer {
  if (otherGestureRecognizer.state == UIGestureRecognizerStateBegan &&
      ![otherGestureRecognizer.view isDescendantOfView:self.eventHandler.rootView]) {
    self.eventHandler.gestureRecognized = YES;
  }
  return YES;
}

@end

#pragma mark - PanGestureRecognizerDelegate
@interface PanGestureRecognizerDelegate : CustomGestureRecognizerDelegate

@property(nonatomic, readonly) NSArray<LynxWeakProxy*>* gestures;

@end

@implementation PanGestureRecognizerDelegate {
  NSMutableDictionary<NSString*, LynxWeakProxy*>* _innerGestures;
}

- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer*)gestureRecognizer {
  // Gesture recognition is triggered only if a node in the event response chain has a valid
  // consume-slide-event set.
  if ([self.eventHandler hasConsumeSlideEvent]) {
    return YES;
  }
  return NO;
}

- (instancetype)initWithEventHandler:(LynxEventHandler*)eventHandler {
  self = [super initWithEventHandler:eventHandler];
  if (self) {
    _innerGestures = [[NSMutableDictionary alloc] init];
  }
  return self;
}

- (NSArray<LynxWeakProxy*>*)gestures {
  return [_innerGestures allValues];
}

// Return YES to allow gestureRecognizer to begin execution only after otherGestureRecognizer fails.
- (BOOL)gestureRecognizer:(UIPanGestureRecognizer*)gestureRecognizer
    shouldRequireFailureOfGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
  return NO;
}

// Return YES to allow otherGestureRecognizer to begin execution only after gestureRecognizer fails.
- (BOOL)gestureRecognizer:(UIPanGestureRecognizer*)gestureRecognizer
    shouldBeRequiredToFailByGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
  if (![gestureRecognizer.view isEqual:otherGestureRecognizer.view]) {
    [_innerGestures setValue:[LynxWeakProxy proxyWithTarget:otherGestureRecognizer]
                      forKey:[@(otherGestureRecognizer.hash) stringValue]];
    return YES;
  }
  return NO;
}

// Return YES to allow gestureRecognizer and otherGestureRecognizer to be recognized simultaneously.
- (BOOL)gestureRecognizer:(UIPanGestureRecognizer*)gestureRecognizer
    shouldRecognizeSimultaneouslyWithGestureRecognizer:
        (UIGestureRecognizer*)otherGestureRecognizer {
  if ([gestureRecognizer.view isEqual:otherGestureRecognizer.view]) {
    return YES;
  }
  if (gestureRecognizer.state == UIGestureRecognizerStatePossible ||
      gestureRecognizer.state == UIGestureRecognizerStateBegan) {
    return YES;
  }
  return NO;
}

@end

#pragma mark - LynxEventHandler
static const NSInteger kLynxFragmentLayerDefaultRootSign = 10;

@implementation LynxEventHandler {
  __weak LynxUIOwner* _uiOwner;
  __weak LynxUI* _rootUI;
  __weak id<LynxEventTarget> _touchTarget;
  __weak id<LynxEventTarget> _firstPanInterceptDirectionTarget;
  __weak UIView* _touchEventSource;
  __weak UIView* _touchEventPayloadRootView;
  CGPoint _longPressPoint;
  CustomGestureRecognizerDelegate* _tapDelegate;
  LongPressGestureRecognizerDelegate* _longPressDelegate;
  LynxCustomPlatformGestureRecognizerDelegate* _customPlatformDelegate;
  LynxCustomGestureRecognizer* _customPlatformGesture;
  UIPanGestureRecognizer* _panGestureRecognizer;
  PanGestureRecognizerDelegate* _panGestureDelegate;
  NSArray<NSNumber*>* _platformConsumeSlideEventAngles;
  float range_;
  NSMutableSet* _set;
  NSMutableSet* _setOfPropsChanged;
  BOOL _isFragmentLayerRendererOn;
  BOOL _enablePlatformGesture;
  BOOL _rawInputEnabled;
  BOOL _eventGesturesRemoved;
}

- (void)dealloc {
  _touchRecognizer.target = nil;
  _touchRecognizer.preTarget = nil;
  _touchRecognizer.gestureArenaManager = nil;
  if ([NSThread isMainThread] && _customPlatformGesture && _rootView) {
    _customPlatformGesture.delegate = nil;
    [_rootView removeGestureRecognizer:_customPlatformGesture];
    _customPlatformGesture = nil;
    _customPlatformDelegate = nil;
  }
}

- (UIView*)touchEventSource {
  return _touchEventSource;
}

- (void)setTouchEventSource:(UIView*)sourceView payloadRootView:(UIView*)rootView {
  _touchEventSource = sourceView;
  _touchEventPayloadRootView = rootView;
}

- (void)syncConfigWith:(LynxEventHandler*)eventHandler {
  if (eventHandler == nil || eventHandler == self) {
    return;
  }

  [self setRawInputEnabled:eventHandler->_rawInputEnabled];
  [self setEnableViewReceiveTouch:eventHandler.tapRecognizer != nil &&
                                  !eventHandler.tapRecognizer.cancelsTouchesInView];
  [self setEnableSimultaneousTap:eventHandler.enableSimultaneousTap];
  [self
      setDisableLongpressAfterScroll:eventHandler->_longPressDelegate.disableLongpressAfterScroll];
  range_ = eventHandler->range_;
  self.touchRecognizer.tapSlop = eventHandler.touchRecognizer.tapSlop;
  [self setLongPressDuration:(int32_t)(((UILongPressGestureRecognizer*)
                                            eventHandler.longPressRecognizer)
                                               .minimumPressDuration *
                                           1000.0 +
                                       0.5)];
  [self setEnablePlatformGesture:eventHandler.customPlatformGesture != nil];
  [self.touchRecognizer syncConfigWith:eventHandler.touchRecognizer];
}

- (CGPoint)pagePointFromTouchEventSourcePoint:(CGPoint)point {
  UIView* sourceView = _touchEventSource;
  UIView* payloadRootView = _touchEventPayloadRootView ?: _rootView;
  if (sourceView == nil) {
    return point;
  }
  if (payloadRootView == nil || payloadRootView == sourceView) {
    return point;
  }
  return [sourceView convertPoint:point toView:payloadRootView];
}

- (CGPoint)viewPointFromPagePoint:(CGPoint)point target:(id<LynxEventTarget>)target {
  UIView* sourceView = _touchEventSource;
  UIView* payloadRootView = _touchEventPayloadRootView ?: _rootView;
  CGPoint sourcePoint = point;
  if (payloadRootView != nil && sourceView != nil) {
    sourcePoint = [payloadRootView convertPoint:point toView:sourceView];
  }
  return [self viewPointFromTouchEventSourcePoint:sourcePoint target:target pagePoint:point];
}

- (CGPoint)viewPointFromTouchEventSourcePoint:(CGPoint)point
                                       target:(id<LynxEventTarget>)target
                                    pagePoint:(CGPoint)pagePoint {
  UIView* targetView = target.view;
  UIView* sourceView = _touchEventSource;
  if (target == _rootUI && sourceView != nil) {
    return point;
  }
  if (targetView == nil || sourceView == nil) {
    return pagePoint;
  }
  return [sourceView convertPoint:point toView:targetView];
}

- (CGPoint)pagePointFromTouch:(UITouch*)touch {
  UIView* sourceView = _touchEventSource;
  return [self pagePointFromTouchEventSourcePoint:[touch locationInView:sourceView]];
}

- (CGPoint)viewPointFromTouch:(UITouch*)touch target:(id<LynxEventTarget>)target {
  UIView* sourceView = _touchEventSource;
  CGPoint point = [touch locationInView:sourceView];
  CGPoint pagePoint = [self pagePointFromTouchEventSourcePoint:point];
  return [self viewPointFromTouchEventSourcePoint:point target:target pagePoint:pagePoint];
}

- (CGPoint)pagePointFromGestureRecognizer:(UIGestureRecognizer*)sender {
  UIView* sourceView = _touchEventSource;
  return [self pagePointFromTouchEventSourcePoint:[sender locationInView:sourceView]];
}

- (CGPoint)viewPointFromGestureRecognizer:(UIGestureRecognizer*)sender
                                   target:(id<LynxEventTarget>)target {
  UIView* sourceView = _touchEventSource;
  CGPoint point = [sender locationInView:sourceView];
  CGPoint pagePoint = [self pagePointFromTouchEventSourcePoint:point];
  return [self viewPointFromTouchEventSourcePoint:point target:target pagePoint:pagePoint];
}

- (instancetype)initWithRootView:(UIView*)rootView {
  return [self initWithRootView:rootView andFlag:NO];
}

- (instancetype)initWithRootView:(UIView*)rootView andFlag:(BOOL)isFragmentLayerRenderOn {
  return [self initWithRootView:rootView withRootUI:nil andFlag:isFragmentLayerRenderOn];
}

- (instancetype)initWithRootView:(UIView*)rootView withRootUI:(nullable LynxUI*)rootUI {
  return [self initWithRootView:rootView withRootUI:rootUI andFlag:NO];
}

- (instancetype)initWithRootView:(UIView*)rootView
                      withRootUI:(LynxUI*)rootUI
                         andFlag:(BOOL)isFragmentLayerRenderOn {
  self = [super init];
  if (self) {
    _rootView = rootView;
    _rootUI = rootUI;
    _dispatchTouchEventInCurrentLynxPageOnly =
        ShouldDispatchTouchEventInCurrentLynxPageOnly(rootUI);
    _touchRecognizer = [[LynxTouchHandler alloc] initWithEventHandler:self];
    [_rootView addGestureRecognizer:_touchRecognizer];
    _isFragmentLayerRendererOn = isFragmentLayerRenderOn;

    _longPressRecognizer =
        [[UILongPressGestureRecognizer alloc] initWithTarget:self
                                                      action:@selector(dispatchLongPressEvent:)];
    _longPressDelegate = [[LongPressGestureRecognizerDelegate alloc] initWithEventHandler:self];
    _longPressRecognizer.delegate = _longPressDelegate;
    _longPressRecognizer.cancelsTouchesInView = YES;
    [_rootView addGestureRecognizer:_longPressRecognizer];

    _tapRecognizer = [[UITapGestureRecognizer alloc] initWithTarget:self
                                                             action:@selector(dispatchTapEvent:)];
    _tapDelegate = [[TapGestureRecognizerDelegate alloc] initWithEventHandler:self];
    _tapRecognizer.delegate = _tapDelegate;
    _tapRecognizer.cancelsTouchesInView = YES;
    [_rootView addGestureRecognizer:_tapRecognizer];

    if (!_isFragmentLayerRendererOn) {
      [_touchRecognizer setupVelocityTracker:_rootView];
    }

    // Defaul value is nil. If LynxUI has consume-slide-event prop, init _panGestureRecognizer and
    // _panGestureDelegate.
    _panGestureRecognizer = nil;
    _panGestureDelegate = nil;

    // Default value is nil. if enablePlatformGesture config is true, init gesture and delegate
    _customPlatformGesture = nil;
    _customPlatformDelegate = nil;

    _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);
    range_ = 50;
    _enablePlatformGesture = NO;
    self.gestureRecognized = NO;
    _set = [NSMutableSet set];
    _setOfPropsChanged = [NSMutableSet set];
  }
  return self;
}

- (void)attachContainerView:(UIView*)rootView {
  _rootView = rootView;
  if (_eventGesturesRemoved) {
    return;
  }
  [_rootView addGestureRecognizer:_touchRecognizer];
  if (!_rawInputEnabled) {
    [_rootView addGestureRecognizer:_longPressRecognizer];
    [_rootView addGestureRecognizer:_tapRecognizer];
  }
  if (!_isFragmentLayerRendererOn) {
    if (_customPlatformGesture != nil) {
      [_rootView addGestureRecognizer:_customPlatformGesture];
    }
  }
  if (!_rawInputEnabled && _panGestureRecognizer != nil) {
    [_rootView addGestureRecognizer:_panGestureRecognizer];
  }
}

- (void)setRawInputEnabled:(BOOL)enabled {
  void (^work)(void) = ^{
    if (self->_rawInputEnabled == enabled) {
      return;
    }
    self->_rawInputEnabled = enabled;
    if (enabled) {
      [self->_rootView removeGestureRecognizer:self->_longPressRecognizer];
      [self->_rootView removeGestureRecognizer:self->_tapRecognizer];
      if (self->_panGestureRecognizer != nil) {
        [self->_rootView removeGestureRecognizer:self->_panGestureRecognizer];
      }
    } else {
      [self->_rootView addGestureRecognizer:self->_longPressRecognizer];
      [self->_rootView addGestureRecognizer:self->_tapRecognizer];
      if (self->_panGestureRecognizer != nil) {
        [self->_rootView addGestureRecognizer:self->_panGestureRecognizer];
      }
    }
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_async(dispatch_get_main_queue(), work);
  }
}

- (void)removeEventGestures {
  _eventGesturesRemoved = YES;
  [_rootView removeGestureRecognizer:_touchRecognizer];
  [_rootView removeGestureRecognizer:_longPressRecognizer];
  [_rootView removeGestureRecognizer:_tapRecognizer];
  if (!_isFragmentLayerRendererOn) {
    if (_customPlatformGesture != nil) {
      [_rootView removeGestureRecognizer:_customPlatformGesture];
    }
  }
  if (_panGestureRecognizer != nil) {
    [_rootView removeGestureRecognizer:_panGestureRecognizer];
  }
}

- (LynxEventHandler*)parentEventHandler {
  LynxUI* rootUI = _rootUI ?: (LynxUI*)_uiOwner.rootUI;
  return ((LynxUI*)rootUI.parentLynxPageUI).context.eventHandler;
}

- (LynxEventHandler*)childEventHandler {
  LynxRootUI* childLynxPage =
      _touchTarget.childrenLynxPageUI[[NSString stringWithFormat:@"%p", _touchTarget]];
  if ([childLynxPage.view respondsToSelector:@selector(isChildLynxPage)] &&
      childLynxPage.view.isChildLynxPage) {
    return childLynxPage.context.eventHandler;
  }
  return nil;
}

- (LynxCustomEvent*)generateGestureEvent:(UIGestureRecognizer*)sender
                                withName:(NSString*)name
                                      ui:(id<LynxEventTarget>)ui {
  CGPoint pagePoint = [sender locationInView:_rootView];
  if (_touchEventSource != nil) {
    pagePoint = [self pagePointFromGestureRecognizer:sender];
  }
  NSDictionary* detail = @{
    @"x" : [NSNumber numberWithFloat:pagePoint.x],
    @"y" : [NSNumber numberWithFloat:pagePoint.y]
  };
  LynxCustomEvent* gestureEventInfo = [[LynxDetailEvent alloc] initWithName:name
                                                                 targetSign:ui.signature
                                                                     detail:detail];
  return gestureEventInfo;
}

- (BOOL)touchUI:(id<LynxEventTarget>)ui isDescendantOfUI:(id<LynxEventTarget>)pre {
  if (_touchTarget.signature == pre.signature) {
    return YES;
  }
  BOOL res = NO;
  if (ui == nil || pre == nil) {
    return res;
  }
  id<LynxEventTarget> parent = ui;
  while (parent != nil && parent != parent.parentTarget) {
    if (parent == pre) {
      res = YES;
      break;
    }
    parent = parent.parentTarget;
  }
  return res;
}

- (void)handlePlatformGesture:(UIGestureRecognizer*)sender {
  NSString* stateString = @"Unknown";
  switch (sender.state) {
    case UIGestureRecognizerStatePossible:
      stateString = @"Possible";
      break;
    case UIGestureRecognizerStateBegan:
      stateString = @"Began";
      break;
    case UIGestureRecognizerStateChanged:
      stateString = @"Changed";
      break;
    case UIGestureRecognizerStateEnded:
      stateString = @"Ended";
      break;
    case UIGestureRecognizerStateCancelled:
      stateString = @"Cancelled";
      break;
    case UIGestureRecognizerStateFailed:
      stateString = @"Failed";
      break;
    default:
      break;
  }
  _LogI(@"Lynxview LynxEventHandler handlePlatformGesture %p: state=%@", self.rootView,
        stateString);
}

- (void)dispatchTapEvent:(UITapGestureRecognizer*)sender {
  _LogI(@"Lynxview LynxEventHandler dispatchTapEvent %p: ", self.rootView);

  if (_isFragmentLayerRendererOn) {
    if (sender.state == UIGestureRecognizerStateRecognized) {
      LynxTemplateRender* templateRender = ((LynxView*)_uiOwner.uiContext.rootView).templateRender;
      [templateRender DispatchPlatformTap:YES forRoot:self.eventRootSign];
    }
    return;
  }

  // For the tap event, it only support single finger.
  if ([_touchRecognizer isEnableAndGetMultiTouch]) {
    return;
  }

  CGPoint clientPoint = [sender locationInView:nil];
  CGPoint pagePoint = [sender locationInView:_rootView];
  CGPoint hitTestPoint = pagePoint;
  if (_touchEventSource != nil) {
    pagePoint = [self pagePointFromGestureRecognizer:sender];
    hitTestPoint = [sender locationInView:_touchEventSource];
  }
  NSInteger slideTargetSign = [self canRespondTapOrClickEvent:_touchTarget];
  NSInteger propsTargetSign = [self canRespondTapOrClickWhenUISlideByProps:_touchTarget];
  BOOL touchInSideLynx = [self touchUI:[self hitTestInner:hitTestPoint withEvent:nil]
                      isDescendantOfUI:_touchRecognizer.preTarget];
  if (slideTargetSign == -1 && propsTargetSign == -1 && touchInSideLynx) {
    CGPoint viewPoint = pagePoint;
    if ([self.touchRecognizer.preTarget isKindOfClass:[LynxUI class]]) {
      LynxUI* ui = (LynxUI*)self.touchRecognizer.preTarget;
      viewPoint = [sender locationInView:ui.view];
    }
    if (_touchEventSource != nil) {
      viewPoint = [self viewPointFromGestureRecognizer:sender
                                                target:self.touchRecognizer.preTarget];
    }
    LynxTouchEvent* event =
        [[LynxTouchEvent alloc] initWithName:LynxEventTap
                                   targetTag:_touchRecognizer.preTarget.signature
                                 clientPoint:clientPoint
                                   pagePoint:pagePoint
                                   viewPoint:viewPoint];
    event.currentTargetPointMap =
        [_touchRecognizer currentTargetPointMapForTarget:_touchRecognizer.preTarget
                                               pagePoint:pagePoint
                                               eventName:LynxEventTap];
    event.eventTarget = _touchRecognizer.preTarget;
    event.timestamp = [[NSDate date] timeIntervalSince1970];
    [self markDispatchInCurrentLynxPageOnlyIfNeeded:event];
    if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
      [_touchRecognizer
          showMessageOnConsole:[NSString
                                   stringWithFormat:@"LynxEventHandler: fire tap for target %ld",
                                                    _touchRecognizer.preTarget.signature]
                     withLevel:DevToolLogLevelInfo];
    }
    [_eventEmitter dispatchTouchEvent:event];

    LynxRootUI* childLynxPage =
        _touchTarget.childrenLynxPageUI[[NSString stringWithFormat:@"%p", _touchTarget]];
    if ([childLynxPage.view respondsToSelector:@selector(isChildLynxPage)] &&
        childLynxPage.view.isChildLynxPage) {
      [childLynxPage.context.eventHandler dispatchTapEvent:sender];
    }
  } else {
    if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
      [_touchRecognizer
          showMessageOnConsole:[NSString stringWithFormat:@"LynxEventHandler: tap failed due to "
                                                          @"[outside] %d [slide] %ld [props] %ld",
                                                          !touchInSideLynx, slideTargetSign,
                                                          propsTargetSign]
                     withLevel:DevToolLogLevelWarning];
    }
    _LogW(@"LynxEventHandler: tap failed due to [outside] %d [slide] %ld [props] %ld",
          !touchInSideLynx, slideTargetSign, propsTargetSign);
  }
}

- (void)updateLongPressPointForMove:(CGPoint)point {
  if (_longPressPoint.x != -FLT_MAX &&
      (fabs(point.x - _longPressPoint.x) > range_ || fabs(point.y - _longPressPoint.y) > range_)) {
    _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);
  }
}

- (void)dispatchLongPressEvent:(UILongPressGestureRecognizer*)sender {
  _LogI(@"Lynxview LynxEventHandler dispatchLongPressEvent %p: ", self.rootView);

  if (_isFragmentLayerRendererOn) {
    LynxTemplateRender* templateRender = ((LynxView*)_uiOwner.uiContext.rootView).templateRender;
    if (sender.state == UIGestureRecognizerStateBegan) {
      _longPressPoint = [sender locationInView:_rootView];
      [templateRender DispatchPlatformLongPressForRoot:self.eventRootSign];
    } else if (sender.state == UIGestureRecognizerStateChanged) {
      [self updateLongPressPointForMove:[sender locationInView:_rootView]];
    } else if (sender.state == UIGestureRecognizerStateEnded) {
      BOOL allowTap = _longPressPoint.x != -FLT_MAX;
      _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);
      [templateRender DispatchPlatformTap:allowTap forRoot:self.eventRootSign];
    } else if (sender.state == UIGestureRecognizerStateCancelled ||
               sender.state == UIGestureRecognizerStateFailed) {
      _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);
    }
    return;
  }

  // For the longpress event, it only support single finger.
  if (_touchTarget == nil || [_touchRecognizer isEnableAndGetMultiTouch]) {
    return;
  }
  // TODO(hexionghui): change other touch event's client position in 3.5.
  CGPoint clientPoint = [sender locationInView:[LynxUIKitAPIAdapter getKeyWindow]];
  CGPoint pagePoint = [sender locationInView:_rootView];
  CGPoint viewPoint = pagePoint;
  if ([self.touchRecognizer.preTarget isKindOfClass:[LynxUI class]]) {
    LynxUI* ui = (LynxUI*)self.touchRecognizer.preTarget;
    viewPoint = [sender locationInView:ui.view];
  }
  CGPoint hitTestPoint = pagePoint;
  if (_touchEventSource != nil) {
    clientPoint = [sender locationInView:nil];
    pagePoint = [self pagePointFromGestureRecognizer:sender];
    hitTestPoint = [sender locationInView:_touchEventSource];
    viewPoint = [self viewPointFromGestureRecognizer:sender target:self.touchRecognizer.preTarget];
  }

  if (sender.state == UIGestureRecognizerStateBegan) {
    LynxTouchEvent* event = [[LynxTouchEvent alloc] initWithName:LynxEventLongPress
                                                       targetTag:_touchTarget.signature
                                                     clientPoint:clientPoint
                                                       pagePoint:pagePoint
                                                       viewPoint:viewPoint];
    event.currentTargetPointMap =
        [_touchRecognizer currentTargetPointMapForTarget:_touchTarget
                                               pagePoint:pagePoint
                                               eventName:LynxEventLongPress];
    event.eventTarget = _touchTarget;
    event.timestamp = [[NSDate date] timeIntervalSince1970];
    [self markDispatchInCurrentLynxPageOnlyIfNeeded:event];
    if (![_eventEmitter dispatchTouchEvent:event]) {
      _longPressPoint = pagePoint;
      self.gestureRecognized = NO;
      [self resetEventEnv];
    }
    if ([_rootView isKindOfClass:[LynxView class]]) {
      [((LynxView*)_rootView) onLongPress];
    }
    _touchRecognizer.tapSlop = range_;
  } else if (sender.state == UIGestureRecognizerStateChanged) {
    [self updateLongPressPointForMove:pagePoint];
  } else if (sender.state == UIGestureRecognizerStateEnded) {
    NSInteger slideTargetSign = [self canRespondTapOrClickEvent:_touchTarget];
    NSInteger propsTargetSign = [self canRespondTapOrClickWhenUISlideByProps:_touchTarget];
    BOOL touchInThreshold = _longPressPoint.x != -FLT_MAX && _longPressPoint.y != -FLT_MAX;
    BOOL touchInSideLynx = [self touchUI:[self hitTestInner:hitTestPoint withEvent:nil]
                        isDescendantOfUI:_touchRecognizer.preTarget];
    if (touchInThreshold && slideTargetSign == -1 && propsTargetSign == -1 && touchInSideLynx) {
      LynxTouchEvent* event =
          [[LynxTouchEvent alloc] initWithName:LynxEventTap
                                     targetTag:_touchRecognizer.preTarget.signature
                                   clientPoint:clientPoint
                                     pagePoint:pagePoint
                                     viewPoint:viewPoint];
      event.currentTargetPointMap =
          [_touchRecognizer currentTargetPointMapForTarget:_touchRecognizer.preTarget
                                                 pagePoint:pagePoint
                                                 eventName:LynxEventTap];
      event.eventTarget = _touchRecognizer.preTarget;
      event.timestamp = [[NSDate date] timeIntervalSince1970];
      [self markDispatchInCurrentLynxPageOnlyIfNeeded:event];
      if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
        [_touchRecognizer
            showMessageOnConsole:[NSString
                                     stringWithFormat:@"LynxEventHandler: fire tap for target %ld",
                                                      _touchRecognizer.preTarget.signature]
                       withLevel:DevToolLogLevelInfo];
      }
      [_eventEmitter dispatchTouchEvent:event];
      _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);

      LynxRootUI* childLynxPage =
          _touchTarget.childrenLynxPageUI[[NSString stringWithFormat:@"%p", _touchTarget]];
      if ([childLynxPage.view respondsToSelector:@selector(isChildLynxPage)] &&
          childLynxPage.view.isChildLynxPage) {
        [childLynxPage.context.eventHandler dispatchLongPressEvent:sender];
      }
    } else {
      if ([LynxEnv.sharedInstance highlightTouchEnabled]) {
        [_touchRecognizer
            showMessageOnConsole:[NSString stringWithFormat:@"LynxEventHandler: tap failed due to "
                                                            @"[move] %d [slide] %ld [props] %ld",
                                                            !touchInThreshold, slideTargetSign,
                                                            propsTargetSign]
                       withLevel:DevToolLogLevelWarning];
      }
      _LogW(@"LynxEventHandler: tap failed due to [move] %d [slide] %ld [props] %ld",
            !touchInThreshold, slideTargetSign, propsTargetSign);
    }
  } else if (sender.state == UIGestureRecognizerStateCancelled ||
             sender.state == UIGestureRecognizerStateFailed) {
    _longPressPoint = CGPointMake(-FLT_MAX, -FLT_MAX);
    self.gestureRecognized = NO;
    [self resetEventEnv];
  }
}

// Install the pan recognizer only when consume-slide-event is present. In
// FragmentLayerRenderer mode, the page renderer calls this before the first
// touch; the legacy path calls it when an eligible LynxUI becomes ready.
- (void)needCheckConsumeSlideEvent {
  if (_eventGesturesRemoved) {
    [[self parentEventHandler] needCheckConsumeSlideEvent];
  }
  if (_panGestureRecognizer && _panGestureDelegate) {
    return;
  }

  // Init gesture
  _panGestureRecognizer =
      [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(dispatchPanEvent:)];
  // Init delegate
  _panGestureDelegate = [[PanGestureRecognizerDelegate alloc] initWithEventHandler:self];
  _panGestureRecognizer.delegate = _panGestureDelegate;
  _panGestureRecognizer.cancelsTouchesInView = self.tapRecognizer.cancelsTouchesInView;
  if (!_eventGesturesRemoved) {
    [_rootView addGestureRecognizer:_panGestureRecognizer];
  }
}

- (void)updatePlatformConsumeSlideEventAngles:(NSArray<NSNumber*>*)angles {
  if (!_isFragmentLayerRendererOn) {
    return;
  }
  _platformConsumeSlideEventAngles = [angles copy];
  if (_platformConsumeSlideEventAngles.count >= 2) {
    [self needCheckConsumeSlideEvent];
  }
}

- (BOOL)hasConsumeSlideEvent {
  if ([[self childEventHandler] hasConsumeSlideEvent]) {
    return YES;
  }
  if (_isFragmentLayerRendererOn) {
    return _platformConsumeSlideEventAngles.count >= 2;
  }
  id<LynxEventTarget> target = _touchTarget;
  BOOL res = NO;
  while (target != nil) {
    if ([target isKindOfClass:[LynxUI class]]) {
      LynxUI* ui = (LynxUI*)target;
      if ([ui hasConsumeSlideEvent]) {
        res = YES;
        break;
      }
    }
    if (_touchEventSource != nil && target == _rootUI) {
      break;
    }
    target = target.parentTarget;
  }
  return res;
}

- (void)setEnablePlatformGesture:(BOOL)enablePlatformGesture {
  _enablePlatformGesture = enablePlatformGesture;
  if (enablePlatformGesture) {
    [self setUpPlatformGesture];
  } else {
    [self removePlatformGesture];
  }
}

- (void)setUpPlatformGesture {
  if (_isFragmentLayerRendererOn) {
    return;
  }
  if (!_eventGesturesRemoved && _customPlatformGesture && _customPlatformDelegate) {
    return;
  }
  void (^work)(void) = ^{
    if (self->_eventGesturesRemoved) {
      [[self parentEventHandler] setUpPlatformGesture];
    }
    if (self->_customPlatformGesture && self->_customPlatformDelegate) {
      return;
    }
    self->_customPlatformGesture =
        [[LynxCustomGestureRecognizer alloc] initWithTarget:self
                                                     action:@selector(handlePlatformGesture:)];
    self->_customPlatformDelegate =
        [[LynxCustomPlatformGestureRecognizerDelegate alloc] initWithEventHandler:self];
    self->_customPlatformGesture.delegate = self->_customPlatformDelegate;
    self->_customPlatformGesture.cancelsTouchesInView = YES;
    if (!self->_eventGesturesRemoved) {
      [self->_rootView addGestureRecognizer:self->_customPlatformGesture];
    }
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_async(dispatch_get_main_queue(), work);
  }
}

- (void)removePlatformGesture {
  if (_isFragmentLayerRendererOn) {
    return;
  }
  if (!_customPlatformGesture && !_customPlatformDelegate) {
    return;
  }
  void (^work)(void) = ^{
    if (!self->_customPlatformGesture && !self->_customPlatformDelegate) {
      return;
    }
    self->_customPlatformGesture.delegate = nil;
    [self->_rootView removeGestureRecognizer:self->_customPlatformGesture];
    self->_customPlatformGesture = nil;
    self->_customPlatformDelegate = nil;
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_async(dispatch_get_main_queue(), work);
  }
}

- (BOOL)consumeSlideEvents:(CGFloat)angle {
  if ([[self childEventHandler] consumeSlideEvents:angle]) {
    return YES;
  }
  if (_isFragmentLayerRendererOn) {
    for (NSUInteger i = 0; i + 1 < _platformConsumeSlideEventAngles.count; i += 2) {
      if (angle >= _platformConsumeSlideEventAngles[i].doubleValue &&
          angle <= _platformConsumeSlideEventAngles[i + 1].doubleValue) {
        return YES;
      }
    }
    return NO;
  }
  id<LynxEventTarget> target = _touchTarget;
  while (target != nil && target != target.parentTarget) {
    if ([target consumeSlideEvent:angle]) {
      return YES;
    }
    if (_touchEventSource != nil && target == _rootUI) {
      break;
    }
    target = target.parentTarget;
  }
  return NO;
}

- (void)dispatchPanEvent:(UIPanGestureRecognizer*)sender {
  // Calculate the distance and angle of finger movement.
  CGFloat distanceX = [sender translationInView:sender.view].x;
  CGFloat distanceY = [sender translationInView:sender.view].y;

  // To avoid the dead zone in angle calculation during the initial stage of finger movement, when
  // distanceX and distanceY are small, return true first to make LynxView consume the event. When
  // the finger moves beyond a certain threshold, calculate the angle to determine whether to
  // consume the slide event.
  CGFloat threshold = 10;
  if (fabs(distanceX) <= threshold && fabs(distanceY) <= threshold) {
    return;
  }

  // Use atan2(y, x) * 180 / PI to calculate the angle.
  CGFloat semicircleAngle = 180;
  CGFloat angle = atan2(distanceY, distanceX) * semicircleAngle / M_PI;
  if ([self consumeSlideEvents:angle]) {
    _LogI(@"LynxEventHandler: consumeSlideEvent angle %f", angle);
    [((PanGestureRecognizerDelegate*)sender.delegate).gestures
        enumerateObjectsUsingBlock:^(LynxWeakProxy* _Nonnull obj, NSUInteger idx,
                                     BOOL* _Nonnull stop) {
          ((UIGestureRecognizer*)obj).state = UIGestureRecognizerStateFailed;
        }];
    return;
  }
  sender.state = UIGestureRecognizerStateFailed;
}

- (void)updateUiOwner:(LynxUIOwner*)owner eventEmitter:(LynxEventEmitter*)eventEmitter {
  _uiOwner = owner;
  _eventEmitter = eventEmitter;
  _touchRecognizer.unifiedGestureArena = owner.unifiedGestureArena;
}

- (NSInteger)setGestureArenaManagerAndGetIndex:(nullable LynxGestureArenaManager*)manager {
  _gestureArenaManager = manager;
  NSInteger i = [_touchRecognizer setGestureArenaManagerAndGetIndex:manager];
  return i;
}

- (void)removeGestureArenaManager:(NSInteger)index {
  _gestureArenaManager = nil;
  [_touchRecognizer removeGestureArenaManager:index];
}

- (void)markDispatchInCurrentLynxPageOnlyIfNeeded:(LynxTouchEvent*)event {
  if (self.dispatchTouchEventInCurrentLynxPageOnly) {
    event.eventID = kCurrentLynxPageOnlyEventID;
  }
}

// should be called when touch target has been found, will not change _touchTarget
- (id<LynxEventTarget>)hitTestInner:(CGPoint)point withEvent:(UIEvent*)event {
  if (_rootUI == nil) {
    _rootUI = (LynxUI*)_uiOwner.rootUI;
  }
  return [_rootUI hitTest:point withEvent:event];
}

// should be called when looking for the target for the first time, touchTarget will be recorded
- (id<LynxEventTarget>)hitTest:(CGPoint)point withEvent:(UIEvent*)event {
  if (_rootUI == nil) {
    _rootUI = (LynxUI*)_uiOwner.rootUI;
  }
  _touchTarget = [self hitTestInner:point withEvent:event];

  LynxRootUI* childLynxPage =
      _touchTarget.childrenLynxPageUI[[NSString stringWithFormat:@"%p", _touchTarget]];
  if ([childLynxPage.view respondsToSelector:@selector(isChildLynxPage)] &&
      childLynxPage.view.isChildLynxPage) {
    CGPoint transPoint = [_rootUI.view convertPoint:point toView:((LynxUI*)_touchTarget).view];
    [childLynxPage.context.eventHandler hitTest:transPoint withEvent:event];
  }

  return _touchTarget;
}

- (void)startInterceptPanGestures:(enum LynxPanInterceptDirection)direction {
  if (_eventGesturesRemoved) {
    return;
  }
  _firstPanInterceptDirectionTarget = [self getFirstPanInterceptDirectionTarget:direction];
  if ([self getPanInterceptScope:_firstPanInterceptDirectionTarget] != kLynxPanInterceptScopeNone) {
    // There is no need to activate PlatformGesture here, because simply changing the state of the
    // corresponding Gesture to failed is sufficient to intercept gestures. Moreover, activating
    // PlatformGesture may cause other unrelated gestures to fail.
    [self interceptPanGestures:_customPlatformDelegate.otherGestures
           withPlatformGesture:_customPlatformGesture];
  }
}

- (id<LynxEventTarget>)getFirstPanInterceptDirectionTarget:
    (enum LynxPanInterceptDirection)direction {
  if (kLynxPanInterceptDirectionNone == direction) {
    return nil;
  }
  id<LynxEventTarget> childTarget =
      [[self childEventHandler] getFirstPanInterceptDirectionTarget:direction];
  if (childTarget != nil) {
    return childTarget;
  }
  id<LynxEventTarget> target = _touchTarget;
  while (target && target.parentTarget != target) {
    if (target.panInterceptDirection == direction && [target isKindOfClass:[LynxUI class]]) {
      return target;
    }
    target = target.parentTarget;
  }
  return nil;
}

- (enum LynxPanInterceptScope)getPanInterceptScope:(id<LynxEventTarget>)target {
  if (target == nil) {
    return kLynxPanInterceptScopeNone;
  }
  return target.panInterceptScope;
}

- (void)interceptPanGestures:(NSArray<LynxWeakProxy*>*)otherGestures
         withPlatformGesture:(UIGestureRecognizer*)platformGesture {
  [otherGestures enumerateObjectsUsingBlock:^(LynxWeakProxy* _Nonnull obj, NSUInteger idx,
                                              BOOL* _Nonnull stop) {
    UIGestureRecognizer* otherGesture = (UIGestureRecognizer*)obj.target;
    if (otherGesture == nil) {
      return;
    }
    enum LynxPanInterceptScope scope =
        [self getPanInterceptScope:_firstPanInterceptDirectionTarget];
    enum LynxPanInterceptDirection direction =
        _firstPanInterceptDirectionTarget.panInterceptDirection;
    LynxUI* panInterceptTarget = (LynxUI*)_firstPanInterceptDirectionTarget;
    BOOL shouldInterceptByScope = [self shouldInterceptPanGesture:otherGesture.view
                                                         withView:panInterceptTarget.view
                                                andInterceptScope:scope];
    BOOL shouldInterceptPanGesture = shouldInterceptByScope && [self isPanGesture:otherGesture
                                                                    withDirection:direction];
    BOOL shouldInterceptSystemBackGesture =
        shouldInterceptByScope && [self shouldInterceptSystemBackGesture:otherGesture
                                                           withDirection:direction
                                                       andInterceptScope:scope];
    BOOL shouldInterceptConfiguredGesture =
        shouldInterceptByScope && LynxGestureMatchesPanInterceptClasses(
                                      otherGesture, panInterceptTarget.iosPanInterceptGestureClass,
                                      panInterceptTarget.iosPanInterceptViewClass,
                                      panInterceptTarget.hasIosPanInterceptViewTag,
                                      panInterceptTarget.iosPanInterceptViewTag);
    if (shouldInterceptPanGesture || shouldInterceptSystemBackGesture ||
        shouldInterceptConfiguredGesture) {
      otherGesture.state = UIGestureRecognizerStateFailed;
    }
  }];
}

- (BOOL)isSystemBackGesture:(UIGestureRecognizer*)gesture {
  UIResponder* responder = gesture.view;
  while (responder) {
    UINavigationController* navigationController = nil;
    if ([responder isKindOfClass:[UINavigationController class]]) {
      navigationController = (UINavigationController*)responder;
    } else if ([responder isKindOfClass:[UIViewController class]]) {
      navigationController = ((UIViewController*)responder).navigationController;
    }
    if (navigationController.interactivePopGestureRecognizer == gesture) {
      return YES;
    }
    responder = responder.nextResponder;
  }
  return NO;
}

- (BOOL)shouldInterceptSystemBackGesture:(UIGestureRecognizer*)gesture
                           withDirection:(enum LynxPanInterceptDirection)direction
                       andInterceptScope:(enum LynxPanInterceptScope)scope {
  if (direction != kLynxPanInterceptDirectionHorizontal) {
    return NO;
  }
  BOOL shouldInterceptAncestors = scope == kLynxPanInterceptScopeAncestors ||
                                  scope == kLynxPanInterceptScopeSelfAndAncestors ||
                                  scope == kLynxPanInterceptScopeAll;
  if (!shouldInterceptAncestors) {
    return NO;
  }
  return [self isSystemBackGesture:gesture];
}

- (BOOL)shouldInterceptPanGesture:(UIView*)other
                         withView:(UIView*)view
                andInterceptScope:(enum LynxPanInterceptScope)scope {
  if (view == nil || other == nil) {
    return NO;
  }
  switch (scope) {
    case kLynxPanInterceptScopeAll: {
      return YES;
    }
    case kLynxPanInterceptScopeSelf: {
      if ([view isEqual:other]) {
        return YES;
      }
      return NO;
    }
    case kLynxPanInterceptScopeSelfAndAncestors:
    case kLynxPanInterceptScopeSelfAndDescendants: {
      if ([view isEqual:other]) {
        return YES;
      }
      if (scope == kLynxPanInterceptScopeSelfAndAncestors) {
        return [view isDescendantOfView:other];
      }
      if (scope == kLynxPanInterceptScopeSelfAndDescendants) {
        return [other isDescendantOfView:view];
      }
      return NO;
    }
    case kLynxPanInterceptScopeAncestors: {
      return [view isDescendantOfView:other];
    }
    case kLynxPanInterceptScopeDescendants: {
      return [other isDescendantOfView:view];
    }
    default:
      break;
  }
  return false;
}

- (BOOL)isPanGesture:(UIGestureRecognizer*)gesture
       withDirection:(enum LynxPanInterceptDirection)direction {
  if ([gesture isKindOfClass:[UIPanGestureRecognizer class]] &&
      [gesture.view isKindOfClass:[UIScrollView class]]) {
    UIScrollView* scrollView = (UIScrollView*)gesture.view;
    switch (direction) {
      case kLynxPanInterceptDirectionHorizontal: {
        CGFloat viewportWidth = scrollView.bounds.size.width;
        CGFloat contentWidth = scrollView.contentSize.width;
        return contentWidth > viewportWidth;
      }
      case kLynxPanInterceptDirectionVertical: {
        CGFloat viewportHeight = scrollView.bounds.size.height;
        CGFloat contentHeight = scrollView.contentSize.height;
        return contentHeight > viewportHeight;
      }
      default:
        break;
    }
  }
  return NO;
}

// TODO(hexionghui): Delete this, use onGestureRecognizedByEventTarget instead.
- (void)onGestureRecognized {
  self.gestureRecognized = YES;
  if (_touchRecognizer != nil) {
    [_touchRecognizer onGestureRecognized];
  }
}

- (void)onPlatformGestureStatusChanged:(LynxGestureHandlerState)status {
  if (!_enablePlatformGesture || !self.customPlatformGesture) {
    return;
  }
  void (^work)(void) = ^{
    switch (status) {
      case LynxGestureHandlerStateBegin:
        [self->_customPlatformDelegate clearOtherGestures];
        self->_customPlatformDelegate.platformGestureActive = [self hasActivePlatformGesture];
        [self.customPlatformGesture beginGesture];
        break;
      case LynxGestureHandlerStateActive:
        self->_customPlatformDelegate.platformGestureActive = YES;
        [self.customPlatformGesture changeGesture];
        [self->_customPlatformDelegate failOtherGestures];
        break;
      case LynxGestureHandlerStateFail:
      case LynxGestureHandlerStateEnd:
      case LynxGestureHandlerStateCancel:
        if ([self hasActivePlatformGesture]) {
          break;
        }
        self->_customPlatformDelegate.platformGestureActive = NO;
        if (self.customPlatformGesture.state == UIGestureRecognizerStateChanged) {
          [self.customPlatformGesture endGesture];
        } else {
          [self.customPlatformGesture failGesture];
        }
        break;
      default:
        break;
    }
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_async(dispatch_get_main_queue(), work);
  }
}

- (BOOL)hasActivePlatformGesture {
  if (_uiOwner.uiContext.enableUnifiedGestureHandler) {
    return [_uiOwner.unifiedGestureArena hasActiveGesture];
  }
  return [self.gestureArenaManager hasActivePlatformGesture];
}

- (void)onGestureRecognizedByEventTarget:(id<LynxEventTarget>)ui {
  if (_set != nil) {
    [_set addObject:@(ui.signature)];
  }
}

- (void)onPropsChangedByEventTarget:(id<LynxEventTarget>)ui {
  if (_setOfPropsChanged != nil) {
    [_setOfPropsChanged addObject:@(ui.signature)];
  }
}

- (void)resetEventEnv {
  [_set removeAllObjects];
  [_setOfPropsChanged removeAllObjects];
}

- (NSInteger)checkCanRespondTapOrClick:(id<LynxEventTarget>)ui withSet:(NSSet*)set {
  if (ui == nil) {
    return 0;
  }
  if (set == nil || [set count] == 0) {
    return -1;
  }
  NSInteger res = -1;
  id<LynxEventTarget> parent = ui;
  while (parent != nil && parent.parentTarget != parent) {
    if ([set containsObject:@(parent.signature)]) {
      res = parent.signature;
      break;
    }
    parent = parent.parentTarget;
  }
  return res;
}

// Specify whether the tap/click event can be triggered when the ui slides.
// At this time, the ui slide is triggered by a gesture.
- (NSInteger)canRespondTapOrClickEvent:(id<LynxEventTarget>)ui {
  return [self checkCanRespondTapOrClick:ui withSet:_set];
}

// Specify whether the tap/click event can be triggered when the ui slides.
// At this time, the ui slide is triggered by the front-end modifying the
// animation or layout attributes.
- (NSInteger)canRespondTapOrClickWhenUISlideByProps:(id<LynxEventTarget>)ui {
  return [self checkCanRespondTapOrClick:ui withSet:_setOfPropsChanged];
}

- (id<LynxEventTarget>)touchTarget {
  return _touchTarget;
}

- (void)setEnableViewReceiveTouch:(BOOL)enable {
  if (enable && !_isFragmentLayerRendererOn) {
    _tapRecognizer.cancelsTouchesInView = NO;
    _longPressRecognizer.cancelsTouchesInView = NO;
    _panGestureRecognizer.cancelsTouchesInView = NO;
    if (_panGestureRecognizer != nil) {
      _panGestureRecognizer.cancelsTouchesInView = NO;
    }
  }
}

- (void)setDisableLongpressAfterScroll:(bool)value {
  _longPressDelegate.disableLongpressAfterScroll = value;
}

// issue: #7022, In some scenarios, users want the LynxTap gesture and the outer tap gesture to be
// triggered at the same time. So add the enableSimultaneousTap configuration. When
// enableSimultaneousTap is set, LynxTap gestures and outer tap gestures can be triggered at the
// same time.
- (void)setEnableSimultaneousTap:(BOOL)enable {
  _enableSimultaneousTap = enable;
}

- (void)setTapSlop:(NSString*)tapSlop {
  range_ = [LynxUnitUtils toPtFromUnitValue:tapSlop
                               rootFontSize:0
                                curFontSize:0
                                  rootWidth:0
                                 rootHeight:0
                              withDefaultPt:0];
}

- (void)setLongPressDuration:(int32_t)value {
  // If long press duration < 0, do not set this negative value.
  if (value < 0) {
    return;
  }
  NSTimeInterval duration = value / 1000.0;
  ((UILongPressGestureRecognizer*)_longPressRecognizer).minimumPressDuration = duration;
}

- (LynxUIOwner*)uiOwner {
  return _uiOwner;
}

- (NSInteger)eventRootSign {
  if (_rootUI == nil) {
    if (_dispatchTouchEventInCurrentLynxPageOnly) {
      return -1;
    }
    _rootUI = (LynxUI*)_uiOwner.rootUI;
  }
  return _rootUI != nil ? _rootUI.sign : kLynxFragmentLayerDefaultRootSign;
}

// TODO(songshourui.null): opt me
// In TCProject's UITextView case, when user chose "SelectAll" or "Select", the keyboard
// will be dismissed. Since in some cases, UITextEffectsWindow hitest function is not
// called by iOS, and LynxView hittest function will be called such that
// [self endEditing:true] will be called. To workaround this bad case, when
// LynxView hittest function is called, call this tapOnUICalloutBarButton function to
// determine whether to dismiss the keyboard.
- (BOOL)tapOnUICalloutBarButton:(UIView*)container
                      withPoint:(CGPoint)point
                       andEvent:(UIEvent*)event {
  NSArray<UIWindow*>* windows = [LynxUIKitAPIAdapter getWindows];
  BOOL res = NO;
  if (windows == nil || [windows count] == 0) {
    return res;
  }
  for (UIWindow* window in windows) {
    NSString* windowName = NSStringFromClass([window class]);
    if (window != nil && windowName != nil && windowName.length == 19 &&
        [windowName hasPrefix:@"UITextEff"] && [windowName hasSuffix:@"ectsWindow"] &&
        ![window isEqual:container.window]) {
      CGPoint newPoint = [window convertPoint:point fromView:container];
      UIView* target = [window hitTest:newPoint withEvent:event];
      NSString* targetName = NSStringFromClass([target class]);
      if (target != nil && targetName != nil && targetName.length == 18 &&
          [targetName hasPrefix:@"UICallo"] && [targetName hasSuffix:@"utBarButton"]) {
        res = YES;
        break;
      } else if (target != nil && targetName != nil && targetName.length == 11 &&
                 [targetName hasPrefix:@"UISta"] && [targetName hasSuffix:@"ckView"]) {
        res = YES;
        break;
      } else if (target != nil && targetName != nil && targetName.length == 26 &&
                 [targetName hasPrefix:@"_UIVisualEff"] &&
                 [targetName hasSuffix:@"ectContentView"]) {
        res = YES;
        break;
      }
    }
  }
  return res;
}

- (BOOL)needEndEditing:(UIView*)view {
  if ([view isKindOfClass:[UITextField class]] || [view isKindOfClass:[UITextView class]]) {
    return NO;
  }

  // In UITextView case, when user chose "SelectAll", the view hierarchy will be like this:
  // UITextRangeView -> UITextSelectionView -> _UITextContainerView -> LynxTextView
  // However, UITextRangeView is a private class which is not accessible, so we can only
  // use [[[superview]superview]superview] as judge condition to avoid keyboard being folded
  // so that user can adjust cursor positions.
  if ([[[[view superview] superview] superview] isKindOfClass:[UITextView class]]) {
    return NO;
  }

  // In iOS16 & UITextField has the same issue mentioned before, the view hierarchy will be like
  // this: UITextRangeView -> UITextSelectionView -> _UITextLayoutView -> UIFieldEditor ->
  // LynxTextField so use [[[[superview] superview] superview] superview] to handle this
  // situation.
  if (@available(iOS 16.0, *)) {
    if ([[[[[view superview] superview] superview] superview] isKindOfClass:[UITextField class]]) {
      return NO;
    }
  }

  if (self.customizedEndEditingStrategy) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wundeclared-selector"
    // TODO: Migrate to foucsd-ui logic like we do on Android
    BOOL holdKeyboard =
        [self.focusedInputTarget respondsToSelector:@selector(enableHoldKeyboard)] &&
        [self.focusedInputTarget performSelector:@selector(enableHoldKeyboard)];
#pragma clang diagnostic pop

    if ([self.focusedInputTarget.view isFirstResponder] && holdKeyboard) {
      return NO;
    }
  }

  return YES;
}

- (void)handleFocus:(id<LynxEventTarget>)target
             onView:(UIView*)view
      withContainer:(UIView*)container
           andPoint:(CGPoint)point
           andEvent:(UIEvent*)event {
  [self handleFocusOnView:view
            withContainer:container
                 andPoint:point
                 andEvent:event
              ignoreFocus:[target ignoreFocus]];
}

- (void)handleFocusOnView:(UIView*)view
            withContainer:(UIView*)container
                 andPoint:(CGPoint)point
                 andEvent:(UIEvent*)event
              ignoreFocus:(BOOL)ignoreFocus {
  // VoiceOver probes the view hierarchy without a touch event. These probes
  // must not enqueue endEditing on a text field that just became first responder.
  if (event == nil && UIAccessibilityIsVoiceOverRunning()) {
    return;
  }

  if ([self needEndEditing:view] &&
      ![[[[view superview] superview] superview] isKindOfClass:[UITextView class]] &&
      !ignoreFocus && ![self tapOnUICalloutBarButton:container withPoint:point andEvent:event]) {
    // To free our touch handler from being blocked, dispatch endEditing asynchronously.
    // TODO(hexionghui): Use resignFirstResponder and becomeFirstResponder to replace endEditing.
    __weak UIView* weakView = container;
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakView endEditing:true];
    });
  }
}

@end
