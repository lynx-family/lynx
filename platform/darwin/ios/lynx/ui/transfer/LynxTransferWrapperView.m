// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxTransferWrapperView.h>

#import <Lynx/LynxContext.h>
#import <Lynx/LynxEvent.h>
#import <Lynx/LynxEventHandler+Internal.h>
#import <Lynx/LynxEventHandler.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxTouchHandler+Internal.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxView+Internal.h>

#import "LynxUITransfer.h"

@interface LynxUITransfer (LynxTransferWrapperView)

- (void)syncHostConstraintsFromWrapper:(LynxTransferWrapperView*)wrapperView;
- (CGSize)transferContentSize;
- (void)dispatchIntrinsicContentSizeChange;
- (nullable LynxView*)lynxView;

@property(nonatomic, strong, readonly, nullable) LynxEventHandler* transferEventHandler;

@end

@interface LynxTransferWrapperView ()

@property(nonatomic, weak, readonly) LynxUITransfer* transfer;
@property(nonatomic, assign) CGSize measuredContentSize;
@property(nonatomic, assign) BOOL hasLayoutConstraints;
@property(nonatomic, assign) BOOL platformEventRootActive;
@property(nonatomic, assign) CGSize platformEventRootSize;

@end

@implementation LynxTransferWrapperView

- (instancetype)initWithTransfer:(LynxUITransfer*)transfer {
  self = [super initWithFrame:CGRectZero];
  if (self) {
    _transfer = transfer;
    self.translatesAutoresizingMaskIntoConstraints = YES;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  }
  return self;
}

- (void)layoutSubviews {
  [super layoutSubviews];
  if (self.enableAutoLayout && !CGSizeEqualToSize(self.bounds.size, CGSizeZero)) {
    self.layoutWidthMode = LynxViewSizeModeExact;
    self.layoutHeightMode = LynxViewSizeModeExact;
    self.preferredLayoutWidth = self.bounds.size.width;
    self.preferredLayoutHeight = self.bounds.size.height;
    [self triggerLayout];
  }
  [self updatePlatformEventRoot];
}

- (void)setLayoutWidthMode:(LynxViewSizeMode)mode {
  _layoutWidthMode = mode;
  self.hasLayoutConstraints = YES;
}

- (void)setLayoutHeightMode:(LynxViewSizeMode)mode {
  _layoutHeightMode = mode;
  self.hasLayoutConstraints = YES;
}

- (void)didMoveToSuperview {
  [super didMoveToSuperview];
  // Seed the initial viewport from a nonzero host frame, as LynxView does at setup.
  // Later explicit modes survive frame assignment and reparenting.
  if (!self.hasLayoutConstraints && self.superview != nil && self.superview != self.transfer.view &&
      !CGSizeEqualToSize(self.bounds.size, CGSizeZero)) {
    self.layoutWidthMode = LynxViewSizeModeExact;
    self.layoutHeightMode = LynxViewSizeModeExact;
    self.preferredLayoutWidth = self.bounds.size.width;
    self.preferredLayoutHeight = self.bounds.size.height;
    [self triggerLayout];
  }
  [self updatePlatformEventRoot];
}

- (void)didMoveToWindow {
  [super didMoveToWindow];
  [self updatePlatformEventRoot];
}

- (void)updatePlatformEventRoot {
  LynxUITransfer* transfer = self.transfer;
  if (!transfer.context.lynxContext.isFragmentLayerRenderOn) {
    return;
  }
  LynxTemplateRender* render = [transfer lynxView].templateRender;
  BOOL active = render != nil && self.window != nil && self.superview != transfer.view;
  if (active && !self.platformEventRootActive) {
    self.clipsToBounds = YES;
  }
  CGSize size = self.bounds.size;
  if (active &&
      (!self.platformEventRootActive || !CGSizeEqualToSize(size, self.platformEventRootSize))) {
    self.platformEventRootSize = size;
    [render SetPlatformEventRootSize:transfer.sign size:size];
  }
  if (self.platformEventRootActive != active) {
    self.platformEventRootActive = active;
    [render SetPlatformEventRootActive:transfer.sign active:active];
  }
}

- (void)triggerLayout {
  self.hasLayoutConstraints = YES;
  [self.transfer syncHostConstraintsFromWrapper:self];
}

- (CGSize)intrinsicContentSize {
  return self.measuredContentSize;
}

// Called from the existing Lynx layout/operation completion hooks, after child frames update.
- (void)layoutDidFinished {
  CGSize size = [self.transfer transferContentSize];
  if (self.layoutWidthMode == LynxViewSizeModeExact) {
    size.width = self.preferredLayoutWidth;
  } else if (self.layoutWidthMode == LynxViewSizeModeMax) {
    size.width = MIN(size.width, self.preferredMaxLayoutWidth);
  }
  if (self.layoutHeightMode == LynxViewSizeModeExact) {
    size.height = self.preferredLayoutHeight;
  } else if (self.layoutHeightMode == LynxViewSizeModeMax) {
    size.height = MIN(size.height, self.preferredMaxLayoutHeight);
  }
  if (!CGSizeEqualToSize(size, self.measuredContentSize)) {
    self.measuredContentSize = size;
    [self.transfer dispatchIntrinsicContentSizeChange];
  }
}

- (UIView*)hitTest:(CGPoint)point withEvent:(UIEvent*)event {
  if (!self.isUserInteractionEnabled || self.isHidden || self.alpha <= 0.01) {
    return nil;
  }

  LynxEventHandler* eventHandler = self.transfer.transferEventHandler;
  if (self.transfer.context.lynxContext.isFragmentLayerRenderOn) {
    UIView* view = [super hitTest:point withEvent:event];
    if (view == nil || !self.platformEventRootActive) {
      return view;
    }
    LynxTouchHandler* touchHandler = eventHandler.touchRecognizer;
    LynxPlatformEventBehavior behavior = touchHandler.platformEventBehavior;
    if (!touchHandler.hasActivePlatformTouches) {
      LynxTemplateRender* render = [self.transfer lynxView].templateRender;
      behavior = [render HitTestAndCachePlatformEventBehavior:self.transfer.sign point:point];
      touchHandler.platformEventBehavior = behavior;
      [eventHandler
          updatePlatformConsumeSlideEventAngles:(behavior &
                                                 LynxPlatformEventBehaviorHasConsumeSlideEvent)
                                                    ? [render GetCachedConsumeSlideEventAngles]
                                                    : nil];
    }
    if ((behavior & LynxPlatformEventBehaviorRawInputExclusive) != 0) {
      return self;
    }
    [eventHandler handleFocusOnView:view
                      withContainer:self
                           andPoint:point
                           andEvent:event
                        ignoreFocus:(behavior & LynxPlatformEventBehaviorIgnoreFocus) != 0];
    return (behavior & LynxPlatformEventBehaviorEventThrough) != 0 ? nil : view;
  }

  // use the EventHandler of UITransfer to find the LynxUI which response to this event
  id<LynxEventTarget> touchTarget = [eventHandler hitTest:point withEvent:event];
  CGPoint targetPoint = point;
  UIView* view = nil;
  if (touchTarget == self.transfer) {
    view = [super hitTest:point withEvent:event];
  } else if (touchTarget.view) {
    targetPoint = [self convertPoint:point toView:touchTarget.view];
    // The UIView of touchTarget may have children, so we need to find the final hitted view with
    // the UIView.
    view = [touchTarget.view hitTest:targetPoint withEvent:event] ?: touchTarget.view;
  }
  if (view == nil) {
    view = [super hitTest:point withEvent:event];
  }

  [eventHandler handleFocus:touchTarget
                     onView:view
              withContainer:self
                   andPoint:point
                   andEvent:event];
  return [touchTarget eventThrough:targetPoint] ? nil : view;
}

@end
