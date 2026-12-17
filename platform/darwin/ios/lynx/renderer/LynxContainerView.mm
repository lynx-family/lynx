// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxContainerView.h>
#import <Lynx/LynxRenderer+Internal.h>
#import <Lynx/LynxRenderer.h>

@implementation LynxContainerView
@synthesize renderer = _renderer;
@synthesize rendererContext = _rendererContext;

- (instancetype)initWithRendererContext:(LynxRendererContext*)context {
  self = [super init];
  if (self) {
    self.rendererContext = context;
  }
  return self;
}

- (LynxRenderer*)createRendererWithSign:(int32_t)sign andContext:(LynxRendererContext*)context {
  return [[LynxRenderer alloc] initWithRenderHost:self andSign:sign andContext:context];
}

#if LYNX_ENABLE_WEB_POSITIONING
- (UIView*)hitTest:(CGPoint)point withEvent:(UIEvent*)event {
  UIView* hit = [super hitTest:point withEvent:event];
  if (![hit isKindOfClass:LynxContainerView.class]) return hit;

  // UIKit only delivers pans to ancestors of the hit view. Paint order can
  // place a plain host beside its scroller. Leave native controls alone.
  UIView* scroll = [_renderer projectedScrollView];
  if (!scroll || !scroll.superview || scroll.window != self.window) return hit;
  CGPoint inScroll = [self convertPoint:point toView:scroll];
  if (scroll.hidden || !scroll.userInteractionEnabled || scroll.alpha < 0.01 ||
      ![scroll pointInside:inScroll withEvent:event]) {
    return nil;
  }
  return scroll;
}
#endif  // LYNX_ENABLE_WEB_POSITIONING

- (UIView*)view {
  return self;
}

@end
