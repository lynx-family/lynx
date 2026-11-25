// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxTransferredView.h>
#import <UIKit/UIKit.h>

@protocol LynxTransferListener;
@class LynxTransferWrapperView;

NS_ASSUME_NONNULL_BEGIN

@interface LynxTransferManager : NSObject

- (LynxTransferredView*)loadTransfer:(NSString*)componentName
                        initialProps:(NSDictionary*)props
                              client:(nullable id<LynxTransferClient>)client
                            dispatch:(void (^)(NSString*, NSDictionary*))dispatch;

- (void)registerTransferListener:(id<LynxTransferListener>)listener;
- (void)unregisterTransferListener:(id<LynxTransferListener>)listener;
- (void)dispatchTransferCreate:(NSString*)transferId
                          view:(UIView*)view
                       dataset:(NSDictionary*)dataset;
- (void)dispatchTransferDatasetUpdate:(UIView*)view dataset:(NSDictionary*)dataset;
- (void)dispatchTransferIntrinsicContentSizeChange:(LynxTransferWrapperView*)view;
- (void)dispatchTransferRemove:(NSString*)transferId view:(UIView*)view;
- (void)clearTransferredViews;
- (void)clearTransfers;

@end

NS_ASSUME_NONNULL_END
