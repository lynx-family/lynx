// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxUIRendererProtocol.h>

// Keep in sync with native PlatformEventBehavior.
typedef NS_OPTIONS(NSUInteger, LynxPlatformEventBehavior) {
  LynxPlatformEventBehaviorNone = 0,
  LynxPlatformEventBehaviorIgnoreFocus = 1 << 0,
  LynxPlatformEventBehaviorEventThrough = 1 << 1,
  LynxPlatformEventBehaviorBlockNativeEvent = 1 << 2,
  LynxPlatformEventBehaviorEnableSimultaneousTouch = 1 << 3,
  LynxPlatformEventBehaviorHasConsumeSlideEvent = 1 << 4,
  LynxPlatformEventBehaviorRawInputExclusive = 1 << 5,
};

NS_ASSUME_NONNULL_BEGIN

@interface LynxUIRenderer : NSObject <LynxUIRendererProtocol>

- (BOOL)DispatchPlatformInputEvent:(NSArray*)iEventData withData:(NSArray*)fEventData;
- (nullable LynxUI*)platformTouchTarget;
- (nullable LynxUI*)platformTouchTargetForRoot:(NSInteger)rootSign;
- (BOOL)isRawInputEnabled;
- (void)notifyInputRootStateChanged:(NSInteger)rootSign
                           attached:(BOOL)attached
                            focused:(BOOL)focused;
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
- (NSArray<NSNumber*>*)GetCachedConsumeSlideEventAngles;
- (NSArray<NSNumber*>*)GetCachedConsumeSlideEventAnglesForRoot:(NSInteger)rootSign;

@end

NS_ASSUME_NONNULL_END
