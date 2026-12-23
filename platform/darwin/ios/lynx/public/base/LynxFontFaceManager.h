// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Foundation/Foundation.h>
#import <Lynx/LUIBodyView.h>
#import <Lynx/LynxContext.h>
#import <Lynx/LynxError.h>
#import <Lynx/LynxGenericResourceFetcher.h>
#import <Lynx/LynxResourceFetcher.h>
#import <Lynx/LynxResourceProvider.h>
#import <Lynx/LynxTextStyle.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSUInteger, LynxFontSrcType) {
  LynxFontSrcLocal = 0,
  LynxFontSrcUrl,
};

@interface LynxFontSrcItem : NSObject
@property(nonatomic, assign) LynxFontSrcType type;
@property(atomic, strong, nullable) NSString *src;
@property(atomic, strong, nullable) NSString *dataFontName;
@property(nonatomic, strong, nullable) NSPointerArray *notifierArray;
@end

@interface LynxAliasFontInfo : NSObject
@property(nonatomic, strong) UIFont *font;
@property(nonatomic, strong) NSString *name;
- (bool)isEmpty;
@end

@interface LynxFontFace : NSObject
- (instancetype)initWithFamilyName:(NSString *)familyName
                            andSrc:(NSString *)src
                   withLynxContext:(LynxContext *)context;
- (NSUInteger)srcCount;
- (LynxFontSrcItem *)srcAtIndex:(NSUInteger)index;
@end

@protocol LynxFontFaceObserver <NSObject>
@optional
- (void)onFontFaceLoad;

@end
@interface LynxFontFaceContext : NSObject
@property(nonatomic, weak) id<LynxResourceFetcher> resourceFetcher;
@property(nonatomic, weak) id<LynxResourceProvider> resourceProvider;
@property(nonatomic, weak) id<LynxGenericResourceFetcher> genericResourceServiceFetcher;
@property(nonatomic, weak) UIView<LUIBodyView> *rootView;
@property(nonatomic, weak) NSDictionary *builderRegistedAliasFontMap;
- (void)addFontFace:(LynxFontFace *)fontFace;
- (nullable LynxFontFace *)getFontFaceWithFamilyName:(NSString *)familyName;
@end

@interface LynxFontFaceManager : NSObject
+ (LynxFontFaceManager *)sharedManager;
- (UIFont *)generateFontWithSize:(CGFloat)fontSize
                          weight:(CGFloat)fontWeight
                           style:(LynxFontStyleType)fontStyle
                  fontFamilyName:(NSString *)fontFamilyName
                 fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                fontFaceObserver:(id<LynxFontFaceObserver>)observer;
- (UIFont *)generateFontWithSize:(CGFloat)fontSize
                          weight:(CGFloat)fontWeight
                           style:(LynxFontStyleType)fontStyle
                  fontFamilyName:(NSString *)fontFamilyName
                 fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                fontFaceObserver:(id<LynxFontFaceObserver>)observer
                 didRequestAsync:(nullable BOOL *)didRequestAsync;
- (void)registerFont:(UIFont *)font forName:(NSString *)name;
- (void)registerFamilyName:(NSString *)fontFamilyName withAliasName:(NSString *)aliasName;
- (UIFont *)getRegisteredUIFont:(NSString *)familyName fontSize:(CGFloat)fontSize;
/// Variation settings alternate four-character printable ASCII NSString tags and finite NSNumber
/// values. Invalid pairs are ignored; automatic optical sizing overrides an explicit optical size.
+ (UIFont *)generateFontWithBaseFont:(UIFont *)baseFont
               fontVariationSettings:(NSArray *)fontVariationSettings
                 fontFeatureSettings:(NSArray *)fontFeatureSettings
                   fontOpticalSizing:(BOOL)fontOpticalSizing;
@end
NS_ASSUME_NONNULL_END
