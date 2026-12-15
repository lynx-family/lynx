// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxTransitionAnimationManager.h>

NS_ASSUME_NONNULL_BEGIN

/** @cond */
typedef struct {
  NSTimeInterval currentTime;
  float rotation[3];
  uint8_t rotationAxes;
  BOOL started;
  BOOL captureTimeline;
  BOOL keepPlatformEffect;
} LynxTransitionTimingSnapshot;

@interface LynxTransitionAnimationManager ()
- (nullable CAAnimationGroup*)orderedTransformFrom:(nullable NSArray*)from;
- (void)performTransitionAnimationsWithAnimation:(nullable CAAnimationGroup*)ordered
                          transformWithoutRotate:(CATransform3D)newTransformWithoutRotate
                        transformWithoutRotateXY:(CATransform3D)newTransformWithoutRotateXY
                                        rotation:(LynxAnimationTransformRotation*)newRotation
                                        callback:(CompletionBlock)block
    __attribute__((objc_direct));
- (void)removeLegacyTransformTransition;
- (nullable id)stopPlatformTransition:(uint64_t)animationID
                           generation:(uint32_t)generation
                               cancel:(BOOL)cancel
                             snapshot:(LynxTransitionTimingSnapshot* _Nullable)snapshot
    __attribute__((objc_direct));
// Endpoints are numbers for opacity and arrays of LynxTransformRaw for transform.
- (void)applyPlatformTransition:(LynxAnimationInfo*)info
                           from:(id)from
                             to:(id)to
                    animationID:(uint64_t)animationID
                     generation:(uint32_t)generation
                      didFinish:(void (^_Nullable)(void))didFinish __attribute__((objc_direct));
@end
/** @endcond */

NS_ASSUME_NONNULL_END
