// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxComponentRegistry.h>
#import <Lynx/LynxPropsProcessor.h>
#import <Lynx/LynxRootUI.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxUI+Internal.h>
#import <Lynx/LynxView.h>
#import <ServalSVG/SrSVG.h>
#import <XElement/LynxUISVG.h>

#import "LynxSVGScreenScaleUtils.h"

static NSString *_Nullable LynxSVGColorFromCSSValue(id _Nullable value) {
  if (![value isKindOfClass:NSNumber.class]) {
    return nil;
  }

  uint32_t argb = [value unsignedIntValue];
  return [NSString stringWithFormat:@"rgba(%u,%u,%u,%.6f)", (argb >> 16) & 0xFF, (argb >> 8) & 0xFF,
                                    argb & 0xFF, ((argb >> 24) & 0xFF) / 255.0];
}

static NSString *LynxSVGImageCacheKey(NSString *href, CGSize devSize) {
  return [NSString stringWithFormat:@"%@|%.3fx%.3f", href, devSize.width, devSize.height];
}

static UIImage *LynxSVGLoadImage(NSString *href, CGSize devSize,
                                 LynxThreadSafeDictionary *imageHolder,
                                 id<LynxMediaResourceFetcher> mediaFetcher,
                                 void (^invalidateBlock)(void)) {
  if (href.length == 0 || imageHolder == nil || mediaFetcher == nil) {
    return nil;
  }
  NSString *key = LynxSVGImageCacheKey(href, devSize);
  UIImage *image = imageHolder[key];
  if (image == nil) {
    [imageHolder setObject:NSNull.null forKey:key];
    [mediaFetcher fetchUIImage:[[LynxResourceRequest alloc] initWithUrl:href]
                    onComplete:^(UIImage *_Nullable uiImage, NSError *_Nullable error) {
                      if (uiImage) {
                        [imageHolder setObject:uiImage forKey:key];
                        if (invalidateBlock != nil) {
                          invalidateBlock();
                        }
                      }
                    }];
  }
  if ((NSNull *)image == NSNull.null) {
    return nil;
  }
  return image;
}

@interface LynxUISVG ()
@property(nonatomic, strong) SrSVG *srSvg;
@property(nonatomic, copy, nullable) NSString *cssColor;
@property(nonatomic, copy, nullable) NSString *currentColor;
@property(nonatomic, assign) BOOL hasCurrentColor;
@end

@implementation LynxUISVG

- (void)invalidateViewOnMainThread {
  if ([NSThread isMainThread]) {
    [self.view invalidate];
  } else {
    dispatch_async(dispatch_get_main_queue(), ^{
      [self.view invalidate];
    });
  }
}

- (LynxSVGView *)createView {
  LynxSVGView *view = [[LynxSVGView alloc] initWithFrame:CGRectZero ui:self];
  self.srSvg = [[SrSVG alloc] init];
  view.clipsToBounds = YES;
  [view setTranslatesAutoresizingMaskIntoConstraints:YES];
  return view;
}

LYNX_PROP_SETTER("src", setSrc, NSString *) {
  if ([value isKindOfClass:[NSString class]]) {
    if (value.length != 0 || _src != nil) {
      // src is not empty or src is changed to empty
      _src = value;
      [self.view invalidate];
    }
  }
}

LYNX_PROP_SETTER("content", setContent, NSString *) {
  if ([value isKindOfClass:[NSString class]]) {
    if (value.length != 0 || _content != nil) {
      // content is not empty or content is changed to empty
      _content = value;
      [self.view invalidate];
    }
  }
}

LYNX_PROP_SETTER("current-color", setColor, NSString *) {
  BOOL nextHasCurrentColor = !requestReset;
  NSString *nextColor = nil;
  if (nextHasCurrentColor && [value isKindOfClass:[NSString class]]) {
    NSString *trimmedColor = [(NSString *)value
        stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    nextColor = trimmedColor.length != 0 ? trimmedColor : nil;
  }
  if (nextHasCurrentColor == self.hasCurrentColor &&
      ((nextColor == nil && self.currentColor == nil) ||
       [nextColor isEqualToString:self.currentColor])) {
    return;
  }
  self.hasCurrentColor = nextHasCurrentColor;
  self.currentColor = nextColor;
  [self updateResolvedColor];
}

LYNX_PROP_SETTER("color", setCSSColor, id) {
  NSString *nextColor = requestReset ? nil : LynxSVGColorFromCSSValue(value);
  if ((nextColor == nil && self.cssColor == nil) || [nextColor isEqualToString:self.cssColor]) {
    return;
  }
  self.cssColor = nextColor;
  [self updateResolvedColor];
}

- (void)updateResolvedColor {
  // An explicit current-color, including an empty value, suppresses the CSS fallback.
  NSString *nextColor = self.hasCurrentColor ? self.currentColor : self.cssColor;
  if ((nextColor == nil && _color == nil) || [nextColor isEqualToString:_color]) {
    return;
  }
  _color = [nextColor copy];
  [self invalidateViewOnMainThread];
}

// Call on main thread;
- (void)applyImage:(UIImage *)image {
  if (image == nil || ![NSThread isMainThread]) {
    return;
  }
  [self.view setImage:image];
  static NSString *LynxImageEventLoad = @"load";
  if ([self.eventSet valueForKey:LynxImageEventLoad]) {
    NSDictionary *detail = @{
      @"height" : [NSNumber numberWithFloat:image.size.height],
      @"width" : [NSNumber numberWithFloat:image.size.width]
    };
    [self.context.eventEmitter
        dispatchCustomEvent:[[LynxDetailEvent alloc] initWithName:LynxImageEventLoad
                                                       targetSign:self.sign
                                                           detail:detail]];
  }
}

- (LynxUIMeaningfulContentStatus)meaningfulContentStatus {
  if (self.view.image) {
    return kLynxUIMeaningfulContentStatusPresented;
  }
  return kLynxUIMeaningfulContentStatusPending;
}

- (UIImage *)loadImageFromHref:(NSString *)href withSize:(CGSize)devSize {
  if (self.imageHolder == nil) {
    self.imageHolder = [LynxThreadSafeDictionary new];
  }
  __weak typeof(self) weakSelf = self;
  void (^invalidateBlock)(void) = ^{
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf.view invalidate];
    });
  };
  return LynxSVGLoadImage(href, devSize, self.imageHolder, self.context.mediaResourceFetcher,
                           invalidateBlock);
}

- (UIImage *)processSVGData:(NSData *)data withSize:(CGSize)devSize {
  if (data == nil || data.length == 0) {
    return nil;
  }
  if (self.imageHolder == nil) {
    self.imageHolder = [LynxThreadSafeDictionary new];
  }
  SrSVG *srSvg = self.srSvg;
  NSString *color = self.color;
  LynxThreadSafeDictionary *imageHolder = self.imageHolder;
  id<LynxMediaResourceFetcher> mediaFetcher = self.context.mediaResourceFetcher;
  __weak typeof(self) weakSelf = self;
  void (^invalidateBlock)(void) = ^{
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf.view invalidate];
    });
  };
  return [srSvg getSrSvgDrawImageWithData:data
                                   andSize:devSize
                                  andColor:color
                               andCallback:^UIImage *_Nullable(NSString *_Nullable href) {
                                 return LynxSVGLoadImage(href, devSize, imageHolder, mediaFetcher,
                                                          invalidateBlock);
                               }];
}

- (void)updateLayoutIfNeed {
  LynxSVGView *imageView = self.view;
  // Image inside could be blurry due to the screen resolution after scaling.
  const CGFloat scale = LynxSVGResolveScreenScale(self.context.screenMetrics);
  CGSize devSize = imageView.frame.size;
  devSize.width *= scale;
  devSize.height *= scale;
  if (!(devSize.width > 0 && devSize.height > 0) || !isfinite(devSize.width) ||
      !isfinite(devSize.height)) {
    // Clear the dirty mark before return.
    [self.view setImage:nil];
    return;
  }

  if (self.imageHolder == nil) {
    self.imageHolder = [LynxThreadSafeDictionary new];
  }
  SrSVG *srSvg = self.srSvg;
  NSString *color = self.color;
  LynxThreadSafeDictionary *imageHolder = self.imageHolder;
  id<LynxMediaResourceFetcher> mediaFetcher = self.context.mediaResourceFetcher;
  __weak typeof(self) weakSelf = self;
  void (^invalidateBlock)(void) = ^{
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf.view invalidate];
    });
  };
  UIImage *_Nullable (^processBlock)(NSData *) = ^UIImage *_Nullable(NSData *svgData) {
    return [srSvg getSrSvgDrawImageWithData:svgData
                                     andSize:devSize
                                    andColor:color
                                 andCallback:^UIImage *_Nullable(NSString *_Nullable href) {
                                   return LynxSVGLoadImage(href, devSize, imageHolder,
                                                           mediaFetcher, invalidateBlock);
                                 }];
  };

  if (_src) {
    if ([_src length] == 0) {
      [imageView setImage:nil];
      return;
    }
    NSURL *fileUrl = nil;
    NSURL *baseUrl = nil;
    if ([_src hasPrefix:@"./"]) {
      if ([self.context.rootView isKindOfClass:[LynxView class]]) {
        baseUrl = [NSURL URLWithString:[(LynxView *)self.context.rootView url]];
      }
      fileUrl = [NSURL URLWithString:[_src substringFromIndex:2]];
    } else {
      fileUrl = [NSURL URLWithString:_src];
    }
    if (!fileUrl) {
      LynxError *lynxError = [LynxError lynxErrorWithCode:ECLynxResourceImagePicSource
                                                  message:@"SVG cannot parse this src"
                                            fixSuggestion:@"Please check the validity of the src"
                                                    level:LynxErrorLevelError
                                               customInfo:@{@"src" : _src}];
      [self.context reportError:lynxError];
      return;
    }

    void (^completionBlock)(NSData *_Nullable svgData, NSError *_Nullable error) =
        ^(NSData *_Nullable svgData, NSError *_Nullable error) {
          if (!svgData) {
            return;
          }
          dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) {
              return;
            }
            [strongSelf
                displayComplexBackgroundAsynchronouslyWithDisplay:^UIImage *() {
                  return processBlock(svgData);
                }
                completion:^(UIImage *_Nonnull image) {
                  __strong typeof(weakSelf) innerStrongSelf = weakSelf;
                  [innerStrongSelf applyImage:image];
                }];
          });
        };

    [self fetchSVGResource:_src complete:completionBlock];

  } else if (_content) {
    if ([_content length] == 0) {
      [imageView setImage:nil];
      return;
    }
    NSData *svgData = [[_content stringByReplacingOccurrencesOfString:@"&quot;" withString:@"\""]
        dataUsingEncoding:NSUTF8StringEncoding];
    [self displayComplexBackgroundAsynchronouslyWithDisplay:^UIImage *() {
      return processBlock(svgData);
    }
        completion:^(UIImage *_Nonnull image) {
          __strong typeof(weakSelf) innerStrongSelf = weakSelf;
          [innerStrongSelf applyImage:image];
        }];
  } else {
    [self.view setImage:nil];
  }
}

- (void)lynx_refreshScreenScale {
  if (![NSThread isMainThread]) {
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf lynx_refreshScreenScale];
    });
    return;
  }
  self.imageHolder = [LynxThreadSafeDictionary new];
  [self invalidateViewOnMainThread];
}

- (void)fetchSVGResource:(NSString *)src
                complete:(LynxGenericResourceCompletionBlock _Nonnull)callback {
  LynxResourceRequest *request = [[LynxResourceRequest alloc] initWithUrl:src
                                                                     type:LynxResourceTypeSVG];
  [self.context.genericResourceFetcher fetchResource:request onComplete:callback];
}

- (void)fetchSVGImage:(NSString *_Nonnull)url
             withSize:(CGSize)devSize
             complete:(LynxMediaResourceCompletionBlock _Nonnull)callback {
  (void)devSize;
  [self.context.mediaResourceFetcher fetchUIImage:[[LynxResourceRequest alloc] initWithUrl:url]
                                       onComplete:callback];
}

- (void)layoutDidFinished {
  [super layoutDidFinished];
  [self invalidateViewOnMainThread];
}

@end
