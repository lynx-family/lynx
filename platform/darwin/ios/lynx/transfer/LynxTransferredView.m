// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "LynxTransferredView+Internal.h"

#import <Lynx/LynxLog.h>

static NSString* const kLynxTransferCreateCommand = @"__CreateTransfer";
static NSString* const kLynxTransferUpdateCommand = @"__UpdateTransfer";
static NSString* const kLynxTransferReloadCommand = @"__ReloadTransfer";
static NSString* const kLynxTransferDestroyCommand = @"__DestroyTransfer";

@interface LynxTransferredView ()

@property(nonatomic, copy, nullable) dispatch_block_t unregisterCard;
@property(nonatomic, copy) NSString* transferId;
@property(nonatomic, copy, nullable) void (^dispatchCommand)(NSString*, NSDictionary*);
@property(nonatomic, weak, nullable) id<LynxTransferClient> client;
@property(nonatomic, strong, nullable) UIView* content;
@property(nonatomic, copy, nullable) NSDictionary* pendingProps;
@property(nonatomic, assign) BOOL created;
@property(nonatomic, assign) BOOL boundOnce;
@property(nonatomic, assign) BOOL drewOnce;
@property(nonatomic, assign) BOOL firstScreenScheduled;

@end

@implementation LynxTransferredView

#pragma mark - Initialization

- (instancetype)initWithId:(NSString*)transferId
                    client:(nullable id<LynxTransferClient>)client
                  dispatch:(void (^)(NSString*, NSDictionary*))dispatch
                unregister:(nullable dispatch_block_t)unregisterCard {
  self = [super initWithFrame:CGRectZero];
  if (self) {
    _transferId = [transferId copy];
    _client = client;
    _dispatchCommand = [dispatch copy];
    _unregisterCard = [unregisterCard copy];
  }
  return self;
}

#pragma mark - Public

- (void)updateProps:(NSDictionary*)props {
  [self dispatchProps:props type:kLynxTransferUpdateCommand];
}

- (void)reload:(NSDictionary*)props {
  [self dispatchProps:props type:kLynxTransferReloadCommand];
}

- (void)clearForDestroy {
  NSAssert(NSThread.isMainThread, @"Transfer requires the main thread");
  [self dispose:LynxTransferReleaseReasonExplicitRelease];
}

#pragma mark - Internal

- (void)startComponent:(NSString*)componentName initialProps:(NSDictionary*)props {
  @try {
    id<LynxTransferClient> client = _client;
    if ([client respondsToSelector:@selector(onLoadStart:)]) {
      [client onLoadStart:self];
    }
    if (_dispatchCommand != nil) {
      _created = YES;
      _dispatchCommand(kLynxTransferCreateCommand, @{
        @"transferId" : _transferId,
        @"componentName" : componentName,
        @"initialProps" : _pendingProps ?: props,
      });
      _pendingProps = nil;
    }
  } @catch (NSException* exception) {
    [self dispose:LynxTransferReleaseReasonLoadFailed];
    @throw;
  }
}

- (void)bindContent:(nullable UIView*)content {
  if (_dispatchCommand == nil && content != nil) {
    return;
  }
  if (_content == content) {
    return;
  }
  [_content removeFromSuperview];
  _content = content;
  [self invalidateIntrinsicContentSize];
  if (content == nil) {
    return;
  }
  content.frame = self.bounds;
  content.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  [self addSubview:content];
  if (!_boundOnce) {
    _boundOnce = YES;
    id<LynxTransferClient> client = _client;
    if ([client respondsToSelector:@selector(onLoadSuccess:)]) {
      [client onLoadSuccess:self];
    }
  }
  [self scheduleFirstScreenIfNeeded];
}

- (void)detachContent:(UIView*)content {
  if (_content == content) {
    [self bindContent:nil];
  }
}

- (void)dispose:(LynxTransferReleaseReason)reason {
  if (_dispatchCommand == nil) {
    return;
  }
  void (^dispatch)(NSString*, NSDictionary*) = _dispatchCommand;
  _dispatchCommand = nil;
  dispatch_block_t unregister = _unregisterCard;
  _unregisterCard = nil;
  if (unregister != nil) {
    unregister();
  }
  _pendingProps = nil;
  [self bindContent:nil];
  id<LynxTransferClient> client = _client;
  _client = nil;
  @try {
    if ([client respondsToSelector:@selector(onReleased:reason:)]) {
      [client onReleased:self reason:reason];
    }
  } @finally {
    if (_created && reason == LynxTransferReleaseReasonExplicitRelease) {
      dispatch(kLynxTransferDestroyCommand, @{@"transferId" : _transferId});
    }
  }
}

#pragma mark - UIView

- (CGSize)intrinsicContentSize {
  return _content != nil ? _content.intrinsicContentSize : [super intrinsicContentSize];
}

- (CGSize)sizeThatFits:(CGSize)size {
  if (_content != nil) {
    CGSize contentSize = _content.intrinsicContentSize;
    if (contentSize.width != UIViewNoIntrinsicMetric &&
        contentSize.height != UIViewNoIntrinsicMetric) {
      return contentSize;
    }
    return [_content sizeThatFits:size];
  }
  return [super sizeThatFits:size];
}

- (void)didMoveToWindow {
  [super didMoveToWindow];
  [self scheduleFirstScreenIfNeeded];
}

- (void)layoutSubviews {
  [super layoutSubviews];
  [self scheduleFirstScreenIfNeeded];
}

#pragma mark - Private

- (void)dispatchProps:(NSDictionary*)props type:(NSString*)type {
  NSAssert(NSThread.isMainThread, @"Transfer requires the main thread");
  if (_dispatchCommand == nil) {
    _LogW(@"Ignoring %@ for released transfer %@", type, _transferId);
  } else if (!_created) {
    _pendingProps = [props copy];
  } else {
    _dispatchCommand(type, @{@"transferId" : _transferId, @"props" : props});
  }
}

- (void)scheduleFirstScreenIfNeeded {
  if (_drewOnce || _firstScreenScheduled || self.window == nil || _content.superview != self ||
      CGRectIsEmpty(self.bounds)) {
    return;
  }
  _firstScreenScheduled = YES;
  __weak typeof(self) weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    __strong typeof(weakSelf) strongSelf = weakSelf;
    if (strongSelf == nil) {
      return;
    }
    strongSelf->_firstScreenScheduled = NO;
    if (strongSelf->_drewOnce || strongSelf.window == nil ||
        strongSelf->_content.superview != strongSelf || CGRectIsEmpty(strongSelf.bounds)) {
      return;
    }
    strongSelf->_drewOnce = YES;
    id<LynxTransferClient> client = strongSelf->_client;
    if ([client respondsToSelector:@selector(onFirstScreen:)]) {
      [client onFirstScreen:strongSelf];
    }
  });
}

@end
