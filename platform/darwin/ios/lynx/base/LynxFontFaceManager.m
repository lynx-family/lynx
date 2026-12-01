// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#import <CommonCrypto/CommonDigest.h>
#import <CoreText/CTFont.h>
#import <CoreText/CTFontDescriptor.h>
#import <CoreText/CTFontManager.h>
#import <Lynx/LUIBodyView.h>
#import <Lynx/LynxContext.h>
#import <Lynx/LynxEnv+Internal.h>
#import <Lynx/LynxEnv.h>
#import <Lynx/LynxFontFaceManager.h>
#import <Lynx/LynxLog.h>
#import <Lynx/LynxResourceResponseDataInfoProtocol.h>
#import <Lynx/LynxServiceResourceRequestParameters.h>
#import <Lynx/LynxSubErrorCode.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxTraceEvent.h>
#import <Lynx/LynxTraceEventWrapper.h>
#import <Lynx/LynxView+Internal.h>
#import "LynxFontCascade.h"
#import "LynxTraceEventDef.h"

// CoreText preserves custom attributes on cascade entries when a UIFont is resized or rebuilt.
static NSString *const kLynxExplicitFallbackCount = @"LynxExplicitFallbackCount";

typedef struct _LynxInnerFontInfo {
  BOOL isSystemFont, isBold, isItalic, isFontWeightBoldMatched, isItalicMatched;
} LynxInnerFontInfo;

@implementation LynxFontSrcItem
@end

@implementation LynxFontFace {
  NSString *_familyName;
  NSArray *_srcArray;
}

- (NSString *)getKey {
  return _familyName;
}

- (instancetype)initWithFamilyName:(NSString *)familyName
                            andSrc:(NSString *)src
                   withLynxContext:(LynxContext *)context {
  if (self = [super init]) {
    _familyName = familyName;
    _srcArray = [LynxFontFace parseSrc:src withLynxContext:context];
    if ([_familyName length] && [_srcArray count]) {
      return self;
    }
  }
  return nil;
}

+ (void)reportSrcFormatError:(NSString *)errorMessage withLynxContext:(LynxContext *)context {
  LynxError *error = [LynxError lynxErrorWithCode:ECLynxResourceFontSrcFormatError
                                          message:errorMessage];
  [context.getLynxView reportError:error];
}

+ (NSArray *)parseSrc:(NSString *)src withLynxContext:(LynxContext *)context {
  if (src == nil) {
    [self reportSrcFormatError:@"Fontface src is empty" withLynxContext:context];
    return nil;
  }

  static NSString *const srcFormatError = @"Src format error";
  NSArray *srcArr = [src componentsSeparatedByString:@","];
  if (![srcArr count]) {
    [self reportSrcFormatError:[NSString stringWithFormat:@"%@:src is %@", srcFormatError, src]
               withLynxContext:context];
    return nil;
  }

  NSMutableCharacterSet *trimmingSet = [[NSCharacterSet whitespaceCharacterSet] mutableCopy];
  [trimmingSet addCharactersInString:@"\"'"];

  NSMutableArray *retArr = nil;

  NSString *curStr = nil;
  for (NSString *cur in srcArr) {
    if (cur == nil) {
      continue;
    }
    if (curStr == nil) {
      curStr = cur;
    } else {
      curStr = [curStr stringByAppendingFormat:@",%@", cur];
    }
    NSRange rangeEnd = [curStr rangeOfString:@")"];
    if (rangeEnd.location == NSNotFound) {
      continue;
    }

    BOOL isLocal = false;
    NSRange rangeStart = [curStr rangeOfString:@"url("];
    if (rangeStart.location == NSNotFound || rangeStart.location > rangeEnd.location) {
      rangeStart = [curStr rangeOfString:@"local("];
      if (rangeStart.location == NSNotFound || rangeStart.location > rangeEnd.location) {
        curStr = nil;
        [self reportSrcFormatError:[NSString stringWithFormat:@"%@,src:%@", srcFormatError, src]
                   withLynxContext:context];
        continue;
      } else {
        isLocal = true;
      }
    }

    NSRange valRange;
    valRange.location = rangeStart.location + rangeStart.length;
    valRange.length = rangeEnd.location - valRange.location;

    curStr = [[curStr substringWithRange:valRange] stringByTrimmingCharactersInSet:trimmingSet];
    if (![curStr length]) {
      curStr = nil;
      [self reportSrcFormatError:[NSString stringWithFormat:@"%@,src:%@", srcFormatError, src]
                 withLynxContext:context];
      continue;
    }

    if (retArr == nil) {
      retArr = [NSMutableArray new];
    }

    LynxFontSrcItem *item = [LynxFontSrcItem new];
    item.src = curStr;
    curStr = nil;
    if (isLocal) {
      item.type = LynxFontSrcLocal;
    } else {
      item.type = LynxFontSrcUrl;
    }
    [retArr addObject:item];
  }

  return retArr;
}

- (NSUInteger)srcCount {
  return [_srcArray count];
}

- (LynxFontSrcItem *)srcAtIndex:(NSUInteger)index {
  return [_srcArray objectAtIndex:index];
}

@end

@implementation LynxFontFaceContext {
  NSMutableDictionary *_dic;
}

- (void)addFontFace:(LynxFontFace *)fontFace {
  if (fontFace == nil) return;

  if (_dic == nil) {
    _dic = [NSMutableDictionary new];
  }
  NSString *key = [fontFace getKey];
  BOOL existed = (_dic[key] != nil);
  [_dic setObject:fontFace forKey:key];
  LLogInfo(@"addFontFace font-family=%@ existed=%d", key, existed ? 1 : 0);
}

- (LynxFontFace *)getFontFaceWithFamilyName:(NSString *)familyName {
  if (familyName == nil || _dic == nil) return nil;

  return [_dic valueForKey:familyName];
}

@end

@implementation LynxAliasFontInfo
- (bool)isEmpty {
  return self.font == nil && self.name == nil;
}
@end

@implementation LynxFontFaceManager {
  NSMutableDictionary<NSString *, id> *_registedFontMap;
  NSMutableDictionary<NSString *, LynxAliasFontInfo *> *_registedAliasFontMap;
  NSMutableDictionary<NSString *, NSArray<NSString *> *> *_cachedFontNamesForFamilyName;
}

static NSString *const kLynxPreferredCJKCascadeFamilyHans = @"PingFang SC";
static NSString *const kLynxPreferredCJKCascadeFamilyHant = @"PingFang TC";
static NSString *const kLynxPreferredCJKCascadeFamilyHK = @"PingFang HK";
static NSString *const kLynxPreferredCJKCascadeFamilyJA = @"Hiragino Sans";
static NSString *const kLynxPreferredCJKCascadeFamilyKO = @"Apple SD Gothic Neo";
static NSString *const kLynxPreferredEmojiFontName = @".AppleColorEmojiUI";
static NSUInteger const kLynxCascadeFontCacheCountLimit = 128;

+ (LynxFontFaceManager *)sharedManager {
  static LynxFontFaceManager *sharedManager;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    sharedManager = [[LynxFontFaceManager alloc] init];
  });

  return sharedManager;
}

- (instancetype)init {
  if (self = [super init]) {
    _registedFontMap = [NSMutableDictionary new];
    _registedAliasFontMap = [NSMutableDictionary new];
    _cachedFontNamesForFamilyName = [NSMutableDictionary new];
  }
  return self;
}

- (void)registerFont:(UIFont *)font forName:(NSString *)name {
  if ([name length] == 0) {
    return;
  }

  @synchronized(_registedAliasFontMap) {
    LynxAliasFontInfo *info = [_registedAliasFontMap objectForKey:name];
    if (info == nil) {
      if (font != nil) {
        info = [LynxAliasFontInfo new];
        info.font = font;
        [_registedAliasFontMap setObject:info forKey:name];
      }
    } else {
      info.font = font;
      if ([info isEmpty]) {
        [_registedAliasFontMap removeObjectForKey:name];
      }
    }
  }
}

- (void)registerFamilyName:(NSString *)fontFamilyName withAliasName:(NSString *)aliasName {
  if ([aliasName length] == 0) {
    return;
  }

  @synchronized(_registedAliasFontMap) {
    LynxAliasFontInfo *info = [_registedAliasFontMap objectForKey:aliasName];
    if (info == nil) {
      if (fontFamilyName != nil) {
        info = [LynxAliasFontInfo new];
        info.name = fontFamilyName;
        [_registedAliasFontMap setObject:info forKey:aliasName];
      }
    } else {
      info.name = fontFamilyName;
      if ([info isEmpty]) {
        [_registedAliasFontMap removeObjectForKey:aliasName];
      }
    }
  }
}

- (BOOL)isFont:(UIFont *)font matchFontStyle:(LynxFontStyleType)fontStyle {
  NSDictionary *traits = [font.fontDescriptor objectForKey:UIFontDescriptorTraitsAttribute];
  UIFontDescriptorSymbolicTraits symbolicTraits = [traits[UIFontSymbolicTrait] unsignedIntValue];
  int isItalic = fontStyle != LynxFontStyleNormal;
  return (symbolicTraits & UIFontDescriptorTraitItalic) == isItalic;
}

- (CGFloat)fontWeightOfFont:(UIFont *)font {
  static NSArray *fontNames;
  static NSArray *fontWeights;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    fontNames = @[
      @"normal", @"ultralight", @"thin", @"light", @"regular", @"medium", @"semibold", @"demibold",
      @"extrabold", @"bold", @"heavy", @"black"
    ];
    fontWeights = @[
      @(UIFontWeightRegular), @(UIFontWeightUltraLight), @(UIFontWeightThin), @(UIFontWeightLight),
      @(UIFontWeightRegular), @(UIFontWeightMedium), @(UIFontWeightSemibold),
      @(UIFontWeightSemibold), @(UIFontWeightHeavy), @(UIFontWeightBold), @(UIFontWeightHeavy),
      @(UIFontWeightBlack)
    ];
  });

  for (NSUInteger i = 0; i < fontNames.count; i++) {
    if ([font.fontName.lowercaseString hasSuffix:fontNames[i]]) {
      return [fontWeights[i] doubleValue];
    }
  }

  NSDictionary *traits = [font.fontDescriptor objectForKey:UIFontDescriptorTraitsAttribute];
  return [traits[UIFontWeightTrait] doubleValue];
}

- (BOOL)isFont:(UIFont *)font matchFontWeight:(CGFloat)targetFontWeight {
  return [self fontWeightOfFont:font] == targetFontWeight;
}

- (NSArray<NSString *> *)getFontNamesForFamilyName:(NSString *)familyName {
  @synchronized(_cachedFontNamesForFamilyName) {
    id cached = [_cachedFontNamesForFamilyName objectForKey:familyName];
    if (cached == nil) {
      cached = [UIFont fontNamesForFamilyName:familyName];
      if (cached) {
        [_cachedFontNamesForFamilyName setObject:cached forKey:familyName];
      } else {
        cached = @[];
      }
    }
    return cached;
  }
}

- (UIFont *)findFontWithSize:(CGFloat)fontSize
                      weight:(CGFloat)fontWeight
                       style:(LynxFontStyleType)fontStyle
              fontFamilyName:(NSString *)fontFamilyName
                    fontInfo:(LynxInnerFontInfo *)info {
  UIFont *font = nil;
  NSArray<NSString *> *fontNamesOfFamilyName = [self getFontNamesForFamilyName:fontFamilyName];
  if (fontNamesOfFamilyName.count == 0) {
    // Find with given font name when there no font family for it
    font = [UIFont fontWithName:fontFamilyName size:fontSize];
    if (font) {
      info->isFontWeightBoldMatched = [self isFont:font matchFontWeight:fontWeight];
      info->isItalicMatched = [self isFont:font matchFontStyle:fontStyle];
    }
  } else {
    // Get all font names with the same prefix font family name
    NSMutableArray *fontNames = [NSMutableArray new];
    [fontNames addObjectsFromArray:fontNamesOfFamilyName];
    if (![fontFamilyName containsString:@" light"]) {
      [fontNames addObjectsFromArray:[self getFontNamesForFamilyName:
                                               [fontFamilyName stringByAppendingString:@" light"]]];
    }
    if (![fontFamilyName containsString:@" medium"]) {
      [fontNames
          addObjectsFromArray:
              [self getFontNamesForFamilyName:[fontFamilyName stringByAppendingString:@" medium"]]];
    }

    // Find appropriate font in font family with same font style and closet font weight
    CGFloat closestWeight = INFINITY;
    for (NSString *name in fontNames) {
      UIFont *maybeTargetFont = [UIFont fontWithName:name size:fontSize];
      CGFloat maybeTargetFontWeight = [self fontWeightOfFont:maybeTargetFont];
      if ([self isFont:maybeTargetFont matchFontStyle:fontStyle] &&
          ABS(maybeTargetFontWeight - fontWeight) < ABS(closestWeight - fontWeight)) {
        font = maybeTargetFont;
        closestWeight = maybeTargetFontWeight;
        info->isItalicMatched = YES;
        if (closestWeight > UIFontWeightMedium && info->isBold) {
          info->isFontWeightBoldMatched = YES;
        }
      }
    }

    // If still not find appropriate font, we should return the first font in family
    if (!font) {
      font = [UIFont fontWithName:fontNames[0] size:fontSize];
    }
  }
  return font;
}

- (UIFont *)fontByAddingPreferredCascadeListIfNeeded:(UIFont *)font {
  if (font == nil || [font.fontName hasPrefix:@"."] || [font.familyName hasPrefix:@"PingFang"] ||
      [font.fontName isEqualToString:kLynxPreferredEmojiFontName]) {
    return font;
  }

  UIFontDescriptor *fontDescriptor = font.fontDescriptor;
  NSDictionary<UIFontDescriptorAttributeName, id> *fontAttributes = fontDescriptor.fontAttributes;
  if (fontAttributes[(__bridge UIFontDescriptorAttributeName)kCTFontCascadeListAttribute] != nil) {
    return font;
  }
  static NSCache<UIFont *, UIFont *> *cascadeFontCache = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    cascadeFontCache = [[NSCache alloc] init];
    cascadeFontCache.countLimit = kLynxCascadeFontCacheCountLimit;
  });
  // Use UIFont directly as the hot-path cache key to avoid extra key construction work.
  UIFont *cachedFont = [cascadeFontCache objectForKey:font];
  if (cachedFont != nil) {
    return cachedFont;
  }

  NSArray<NSString *> *preferredFallbackFamilies =
      [self preferredFallbackFamilyCandidatesForCurrentLocale];
  NSMutableArray<UIFontDescriptor *> *cascadeList = [NSMutableArray arrayWithCapacity:2];
  NSDictionary *originalTraits = fontAttributes[UIFontDescriptorTraitsAttribute];
  NSValue *originalMatrix = fontAttributes[UIFontDescriptorMatrixAttribute];
  // Attach an explicit fallback chain for custom fonts so missing glyph resolution is
  // more deterministic and less dependent on the default multi-threaded system fallback path.
  for (NSString *preferredFallbackFamily in preferredFallbackFamilies) {
    if (preferredFallbackFamily.length == 0 ||
        [font.familyName isEqualToString:preferredFallbackFamily]) {
      continue;
    }
    NSMutableDictionary<UIFontDescriptorAttributeName, id> *cjkAttributes =
        [NSMutableDictionary dictionaryWithObject:preferredFallbackFamily
                                           forKey:UIFontDescriptorFamilyAttribute];
    if (originalTraits.count > 0) {
      cjkAttributes[UIFontDescriptorTraitsAttribute] = originalTraits;
    }
    if (originalMatrix != nil) {
      cjkAttributes[UIFontDescriptorMatrixAttribute] = originalMatrix;
    }
    [cascadeList addObject:[UIFontDescriptor fontDescriptorWithFontAttributes:cjkAttributes]];
  }

  if (![font.fontName isEqualToString:kLynxPreferredEmojiFontName]) {
    [cascadeList addObject:[UIFontDescriptor fontDescriptorWithFontAttributes:@{
                   UIFontDescriptorNameAttribute : kLynxPreferredEmojiFontName
                 }]];
  }

  if (cascadeList.count == 0) {
    [cascadeFontCache setObject:font forKey:font];
    return font;
  }

  NSMutableDictionary<UIFontDescriptorAttributeName, id> *attributes = [fontAttributes mutableCopy];
  attributes[(__bridge UIFontDescriptorAttributeName)kCTFontCascadeListAttribute] = cascadeList;
  UIFontDescriptor *descriptor = [fontDescriptor fontDescriptorByAddingAttributes:attributes];
  UIFont *fontWithCascade = [UIFont fontWithDescriptor:descriptor size:font.pointSize];
  UIFont *resultFont = fontWithCascade ?: font;
  [cascadeFontCache setObject:resultFont forKey:font];
  return resultFont;
}

- (NSArray<NSString *> *)availableFontFamilyNamesFromCandidates:(NSArray<NSString *> *)candidates {
  NSMutableArray<NSString *> *availableCandidates = [NSMutableArray array];
  NSMutableSet<NSString *> *seenCandidates = [NSMutableSet set];
  for (NSString *candidate in candidates) {
    if (candidate.length == 0 || [seenCandidates containsObject:candidate]) {
      continue;
    }
    if ([self getFontNamesForFamilyName:candidate].count > 0) {
      [availableCandidates addObject:candidate];
      [seenCandidates addObject:candidate];
    }
  }
  return availableCandidates;
}

- (NSArray<NSString *> *)preferredFallbackFamilyCandidatesForLocale:(nullable NSString *)locale {
  NSString *normalizedLocale = locale.lowercaseString;
  NSArray<NSString *> *candidates = nil;
  if (normalizedLocale.length == 0) {
    candidates = @[ kLynxPreferredCJKCascadeFamilyHans ];
  } else if ([normalizedLocale hasPrefix:@"ja"]) {
    candidates = @[ kLynxPreferredCJKCascadeFamilyJA ];
  } else if ([normalizedLocale hasPrefix:@"ko"]) {
    candidates = @[ kLynxPreferredCJKCascadeFamilyKO ];
  } else if ([normalizedLocale hasPrefix:@"zh"]) {
    if ([normalizedLocale hasPrefix:@"zh-hk"] || [normalizedLocale hasPrefix:@"zh-mo"]) {
      candidates = @[ kLynxPreferredCJKCascadeFamilyHK ];
    } else if ([normalizedLocale containsString:@"hant"] || [normalizedLocale hasPrefix:@"zh-tw"]) {
      candidates = @[ kLynxPreferredCJKCascadeFamilyHant ];
    } else {
      candidates = @[ kLynxPreferredCJKCascadeFamilyHans ];
    }
  } else {
    candidates = @[ kLynxPreferredCJKCascadeFamilyHans ];
  }

  return [self availableFontFamilyNamesFromCandidates:candidates];
}

- (NSArray<NSString *> *)preferredFallbackFamilyCandidatesForCurrentLocale {
  static NSArray<NSString *> *finalFallbackCandidates = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    CFTimeInterval startTime = CFAbsoluteTimeGetCurrent();
    NSString *envLocale = LynxEnv.sharedInstance.locale ?: @"";
    NSArray<NSString *> *preferredLanguages = NSLocale.preferredLanguages ?: @[];
    NSMutableArray<NSString *> *localeCandidates = [NSMutableArray array];
    if (envLocale.length > 0) {
      [localeCandidates addObject:envLocale];
    }
    for (NSString *preferredLanguage in preferredLanguages) {
      if (preferredLanguage.length > 0) {
        [localeCandidates addObject:preferredLanguage];
      }
    }

    for (NSString *localeCandidate in localeCandidates) {
      NSArray<NSString *> *candidates =
          [self preferredFallbackFamilyCandidatesForLocale:localeCandidate];
      if (candidates.count > 0) {
        finalFallbackCandidates = candidates;
        LLogInfo(@"preferredFallbackFamilyCandidatesForCurrentLocale init envLocale=%@ families=%@ "
                 @"cost=%.3fms",
                 envLocale, [finalFallbackCandidates componentsJoinedByString:@","],
                 (CFAbsoluteTimeGetCurrent() - startTime) * 1000.0);
        return;
      }
    }

    finalFallbackCandidates =
        [self availableFontFamilyNamesFromCandidates:@[ kLynxPreferredCJKCascadeFamilyHans ]];
    LLogInfo(@"preferredFallbackFamilyCandidatesForCurrentLocale init envLocale=%@ families=%@ "
             @"cost=%.3fms",
             envLocale, [finalFallbackCandidates componentsJoinedByString:@","],
             (CFAbsoluteTimeGetCurrent() - startTime) * 1000.0);
  });

  return finalFallbackCandidates;
}

- (void)prewarmFontCascadeIfNeeded {
  // Pay the one-time locale fallback resolution cost before the first real custom font measure.
  (void)[self preferredFallbackFamilyCandidatesForCurrentLocale];
}

- (nullable NSString *)cachedKey:(nullable NSString *)key {
  if (key == nil) {
    key = @"";
  } else if (![key hasPrefix:@"data:"]) {
    return key;
  }
  const char *str = key.UTF8String;
  unsigned char r[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(str, (CC_LONG)strlen(str), r);

  NSMutableString *hash = [NSMutableString stringWithString:@"SHA256_"];
  for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++) {
    [hash appendFormat:@"%02x", r[i]];
  }

  return hash;
}

- (void)onRequestErrorClearCache:(NSString *)cacheKey {
  @synchronized(_registedFontMap) {
    id cached = [_registedFontMap objectForKey:cacheKey];
    if (cached != nil && ![cached isKindOfClass:[NSString class]]) {
      [_registedFontMap removeObjectForKey:cacheKey];
    }
  }
}

- (bool)onRequestStartForItem:(LynxFontSrcItem *)item
                        cache:(NSString *)cacheKey
             fontFaceObserver:(id<LynxFontFaceObserver>)fontFaceObserver
              didRequestAsync:(BOOL *)didRequestAsync {
  @synchronized(_registedFontMap) {
    id cached = [_registedFontMap objectForKey:cacheKey];
    if ([cached isKindOfClass:[NSString class]]) {
      // Registration may finish after the caller's initial cache lookup.
      item.dataFontName = cached;
      return false;
    }
    // Starting or joining a load schedules a notification even if the fetcher completes inline.
    if (didRequestAsync != NULL) {
      *didRequestAsync = YES;
    }
    if ([cached isKindOfClass:[NSMutableSet class]]) {
      // is requesting for items
      NSMutableSet *itemSet = cached;
      if (fontFaceObserver != nil) {
        // only add into the existing notify array
        for (LynxFontSrcItem *cur in itemSet) {
          [cur.notifierArray addPointer:(__bridge void *_Nullable)(fontFaceObserver)];
        }
      }
      [itemSet addObject:item];
      // do not request again
      return false;
    }
    NSMutableSet *newSet = [NSMutableSet new];
    if (item.notifierArray == nil) {
      item.notifierArray = [NSPointerArray weakObjectsPointerArray];
    }
    if (fontFaceObserver != nil) {
      [item.notifierArray addPointer:(__bridge void *_Nullable)(fontFaceObserver)];
    }
    [newSet addObject:item];
    [_registedFontMap setValue:newSet forKey:cacheKey];
    return true;
  }
}

- (NSString *)registerFontWithData:(NSData *)data
                      withCacheKey:(NSString *)cacheKey
                          lynxView:(UIView<LUIBodyView> *)lynxView {
  [UIFont familyNames];  // This prevents a known crash in CGDataProviderCreateWithCFData 😓
  CGDataProviderRef fontDataProvider = CGDataProviderCreateWithCFData((CFDataRef)data);
  CGFontRef newFont = CGFontCreateWithDataProvider(fontDataProvider);
  NSString *newFontName = (__bridge_transfer NSString *)CGFontCopyPostScriptName(newFont);
  CGDataProviderRelease(fontDataProvider);
  CFErrorRef error;
  bool regResult = CTFontManagerRegisterGraphicsFont(newFont, &error);
  LLogInfo(@"font Name: %@ register lynx: %@, font src: %@", newFontName, lynxView.url, cacheKey);
  if (!regResult) {
    // Fix __bridge retain error and cause memory leak
    // https://stackoverflow.com/questions/14352494/bridged-cast-bridge-transfer-vs-bridge-with-synthesized-setter/28495303
    NSError *nsError = (__bridge_transfer NSError *)error;
    if (nsError.code == kCTFontManagerErrorAlreadyRegistered) {
      regResult = true;
      LLogError(
          @"font %@, register error: kCTFontManagerErrorAlreadyRegistered lynx: %@, font src: %@",
          newFontName, lynxView.url, cacheKey);

      LynxError *lynxError = [LynxError lynxErrorWithCode:ECLynxResourceFontRegisterFailed
                                                  message:@"Font already registered"
                                            fixSuggestion:LynxErrorSuggestionRefOfficialSite
                                                    level:LynxErrorLevelWarn
                                               customInfo:nil
                                             isLogBoxOnly:YES];

      [lynxError addCustomInfo:newFontName forKey:@"font_name"];
      [self reportResourceError:lynxError withLynxView:lynxView resourceUrl:cacheKey];
    } else {
      if (@available(iOS 14.0, *)) {
        regResult = nsError.code == kCTFontManagerErrorDuplicatedName;
      }
      CFStringRef errorDescription = CFErrorCopyDescription(error);
      LLogError(@"font register error: %@ lynxview: %@, font src: %@", errorDescription,
                lynxView.url, cacheKey);

      LynxError *lynxError =
          [LynxError lynxErrorWithCode:ECLynxResourceFontRegisterFailed
                               message:[NSString stringWithFormat:@"Font registration failed: %@",
                                                                  errorDescription]
                         fixSuggestion:LynxErrorSuggestionRefOfficialSite
                                 level:LynxErrorLevelWarn
                            customInfo:nil
                          isLogBoxOnly:regResult];
      [lynxError addCustomInfo:newFontName forKey:@"font_name"];
      [self reportResourceError:lynxError withLynxView:lynxView resourceUrl:cacheKey];
      CFRelease(errorDescription);
    }
  }
  CGFontRelease(newFont);
  if (regResult) {
    @synchronized(_registedFontMap) {
      id cachedVal = [_registedFontMap valueForKey:cacheKey];
      if ([cachedVal isKindOfClass:[NSMutableSet class]]) {
        for (LynxFontSrcItem *item in cachedVal) {
          item.dataFontName = newFontName;
          // do not used again
          item.src = nil;
        }
      }
      [_registedFontMap setValue:newFontName forKey:cacheKey];
      return newFontName;
    }
  } else {
    [self onRequestErrorClearCache:cacheKey];
    return nil;
  }
}

- (void)handleFontData:(NSData *)data
              withItem:(LynxFontSrcItem *)item
              lynxView:(UIView<LUIBodyView> *)rootView
          withCacheKey:(NSString *)cacheKey {
  if ([data length] > 0) {
    item.dataFontName = [self registerFontWithData:data withCacheKey:cacheKey lynxView:rootView];
  } else {
    [self onRequestErrorClearCache:cacheKey];
  }
}

- (void)handleGenericResourceFetcherFontData:(NSData *)data
                                   withError:(NSError *)error
                                    withItem:(LynxFontSrcItem *)item
                                    lynxView:(UIView<LUIBodyView> *)rootView
                                withCacheKey:(NSString *)cacheKey {
  if ([data length] > 0) {
    item.dataFontName = [self registerFontWithData:data withCacheKey:cacheKey lynxView:rootView];
  } else {
    [self onRequestErrorClearCache:cacheKey];
  }
}

- (void)notifyFontFaceObserverWithItem:(LynxFontSrcItem *)item
                   lynxFontFaceContext:(LynxFontFaceContext *)fontFaceContext {
  __weak typeof(fontFaceContext) weakFontFaceContext = fontFaceContext;
  dispatch_async(dispatch_get_main_queue(), ^{
    if (item.notifierArray != nil && item.dataFontName != nil && weakFontFaceContext) {
      [item.notifierArray compact];
      NSArray<id<LynxFontFaceObserver>> *allObjects = item.notifierArray.allObjects;
      for (id<LynxFontFaceObserver> cur in allObjects) {
        [cur onFontFaceLoad];
      }
    }
    item.notifierArray = nil;
  });
}

- (void)requestFontfaceItem:(LynxFontSrcItem *)item
            fontFaceContext:(LynxFontFaceContext *)fontFaceContext
           fontFaceObserver:(id<LynxFontFaceObserver>)fontFaceObserver
                   cacheKey:(NSString *)cacheKey
            didRequestAsync:(BOOL *)didRequestAsync {
  __weak typeof(self) weakSelf = self;
  __weak typeof(fontFaceContext) weakFontFaceContext = fontFaceContext;
  __weak typeof(fontFaceObserver) weakFontFaceObserver = fontFaceObserver;
  NSString *urlStr = item.src;
  if ([urlStr hasPrefix:@"data:"]) {
    NSRange range = [urlStr rangeOfString:@";base64," options:0 range:NSMakeRange(0, 100)];
    if (range.location != NSNotFound) {
      if ([self onRequestStartForItem:item
                                cache:cacheKey
                     fontFaceObserver:fontFaceObserver
                      didRequestAsync:didRequestAsync]) {
        // decode base64
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
          NSData *decodedData = [[NSData alloc]
              initWithBase64EncodedString:[urlStr substringFromIndex:range.location + range.length]
                                  options:0];
          [weakSelf handleFontData:decodedData
                          withItem:item
                          lynxView:weakFontFaceContext.rootView
                      withCacheKey:cacheKey];
          if (decodedData == nil || decodedData.length == 0) {
            LynxError *error = [LynxError lynxErrorWithCode:ECLynxResourceFontBase64ParsingError
                                                    message:@"Error when parsing base64 resource"];
            [self reportResourceError:error
                         withLynxView:weakFontFaceContext.rootView
                          resourceUrl:urlStr];
          }
          // TODO(zhouzhuangzhuang):only notify observer when register success.
          [weakSelf notifyFontFaceObserverWithItem:item lynxFontFaceContext:weakFontFaceContext];
        });
      }
      return;
    }
  }
  // try fetch resource by genericResourceFetcher, if failed, try provider and fetcher.
  id<LynxGenericResourceFetcher> genericResourceFetcher =
      fontFaceContext.genericResourceServiceFetcher;
  if (urlStr != nil && genericResourceFetcher != nil &&
      [genericResourceFetcher respondsToSelector:@selector(fetchResource:onComplete:)]) {
    if ([self onRequestStartForItem:item
                              cache:cacheKey
                   fontFaceObserver:fontFaceObserver
                    didRequestAsync:didRequestAsync]) {
      LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER,
                         FONT_FACE_MANAGER_REQUEST_WITH_GENERIC_FETCHER);
      LynxResourceRequest *request = [[LynxResourceRequest alloc] initWithUrl:urlStr
                                                                         type:LynxResourceTypeFont];
      [genericResourceFetcher
          fetchResource:request
             onComplete:^(NSData *_Nullable data, NSError *_Nullable error) {
               [weakSelf handleGenericResourceFetcherFontData:data
                                                    withError:error
                                                     withItem:item
                                                     lynxView:weakFontFaceContext.rootView
                                                 withCacheKey:cacheKey];
               if (error) {
                 NSString *errMessage = [NSString
                     stringWithFormat:@"Load font with genericResourceFetcher Failed:%@", error];
                 LynxError *error = [LynxError lynxErrorWithCode:ECLynxResourceFontResourceLoadError
                                                         message:errMessage];
                 [self reportResourceError:error
                              withLynxView:weakFontFaceContext.rootView
                               resourceUrl:urlStr];

                 // TODO(zhouzhuangzhuang):there is no need to continue requesting resources.
                 LLogWarn(@"request Fontface with generic Lynx resource fetcher failed, try "
                          @"request Fontface with font provider and fetcher, font src: %@",
                          urlStr);
                 [weakSelf requestFontfaceByFontProviderWithItem:item
                                                 fontFaceContext:weakFontFaceContext
                                                fontFaceObserver:weakFontFaceObserver
                                                        cacheKey:cacheKey
                                                 didRequestAsync:NULL];
               } else {
                 [weakSelf notifyFontFaceObserverWithItem:item
                                      lynxFontFaceContext:weakFontFaceContext];
               }
             }];
      LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)
      return;
    } else {
      return;
    }
  }

  LLogWarn(
      @"generic Lynx resource fetcher is not available, try provider and fetcher, font src: %@",
      urlStr);
  [self requestFontfaceByFontProviderWithItem:item
                              fontFaceContext:fontFaceContext
                             fontFaceObserver:fontFaceObserver
                                     cacheKey:cacheKey
                              didRequestAsync:didRequestAsync];
}

- (void)requestFontfaceByFontProviderWithItem:(LynxFontSrcItem *)item
                              fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                             fontFaceObserver:(id<LynxFontFaceObserver>)fontFaceObserver
                                     cacheKey:(NSString *)cacheKey
                              didRequestAsync:(BOOL *)didRequestAsync {
  __weak typeof(self) weakSelf = self;
  __weak typeof(fontFaceContext) weakFontFaceContext = fontFaceContext;
  id<LynxResourceProvider> fontResProvider = fontFaceContext.resourceProvider;
  NSString *urlStr = item.src;
  if (fontResProvider != nil && urlStr != nil) {
    if (![self onRequestStartForItem:item
                               cache:cacheKey
                    fontFaceObserver:fontFaceObserver
                     didRequestAsync:didRequestAsync]) {
      return;
    }
    LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER, FONT_FACE_MANAGER_REQUEST_BY_FONT_PROVIDER);
    LynxResourceRequest *request = [[LynxResourceRequest alloc] initWithUrl:urlStr];
    [fontResProvider
           request:request
        onComplete:^(LynxResourceResponse *_Nonnull response) {
          NSData *data = response.data;
          [weakSelf handleFontData:data
                          withItem:item
                          lynxView:weakFontFaceContext.rootView
                      withCacheKey:cacheKey];
          if (data == nil || data.length == 0) {
            NSString *reasonPrefix = @"Load font with resourceProvider Failed";
            NSString *errMessage = reasonPrefix;
            if (response.error != nil) {
              errMessage = [NSString stringWithFormat:@"%@: %@", reasonPrefix, response.error];
            }
            LynxError *error = [LynxError lynxErrorWithCode:ECLynxResourceFontResourceLoadError
                                                    message:errMessage];
            [self reportResourceError:error
                         withLynxView:weakFontFaceContext.rootView
                          resourceUrl:item.src];
          }

          [weakSelf notifyFontFaceObserverWithItem:item lynxFontFaceContext:weakFontFaceContext];
        }];
    LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)
    return;
  }

  id<LynxResourceFetcher> fetcher = fontFaceContext.resourceFetcher;
  if (fetcher != nil &&
      [fetcher respondsToSelector:@selector(loadResourceWithURL:type:completion:)] &&
      urlStr != nil) {
    NSURL *url = [[NSURL alloc] initWithString:urlStr];
    if ([self onRequestStartForItem:item
                              cache:cacheKey
                   fontFaceObserver:fontFaceObserver
                    didRequestAsync:didRequestAsync]) {
      LYNX_TRACE_SECTION(LYNX_TRACE_CATEGORY_WRAPPER,
                         FONT_FACE_MANAGER_REQUEST_BY_RESOURCE_PROVIDER);
      [fetcher loadResourceWithURL:url
                              type:LynxFetchResFontFace
                        completion:^(BOOL isSyncCallback, NSData *_Nullable data,
                                     NSError *_Nullable error, NSURL *_Nullable resURL) {
                          [weakSelf handleFontData:data
                                          withItem:item
                                          lynxView:weakFontFaceContext.rootView
                                      withCacheKey:cacheKey];
                          if (data == nil || data.length == 0) {
                            NSString *reasonPrefix = @"Load font with resourceFetcher Failed";
                            NSString *errMessage = reasonPrefix;
                            if (error != nil) {
                              errMessage =
                                  [NSString stringWithFormat:@"%@: %@", reasonPrefix, error];
                            }
                            LynxError *error =
                                [LynxError lynxErrorWithCode:ECLynxResourceFontResourceLoadError
                                                     message:errMessage];
                            [self reportResourceError:error
                                         withLynxView:weakFontFaceContext.rootView
                                          resourceUrl:item.src];
                          }
                          [weakSelf notifyFontFaceObserverWithItem:item
                                               lynxFontFaceContext:weakFontFaceContext];
                        }];
      LYNX_TRACE_END_SECTION(LYNX_TRACE_CATEGORY_WRAPPER)
    }
  } else if (didRequestAsync != NULL && item.dataFontName == nil) {
    // Preserve the pending result for an unresolved URL without a resource loader.
    *didRequestAsync = YES;
  }
}

- (UIFont *)generateUIFontWithSize:(CGFloat)fontSize
                            weight:(CGFloat)fontWeight
                             style:(LynxFontStyleType)fontStyle
                    fontFamilyName:(NSString *)fontFamilyName
                   fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                  fontFaceObserver:(id<LynxFontFaceObserver>)fontFaceObserver
                   didRequestAsync:(BOOL *)didRequestAsync
                          fontInfo:(LynxInnerFontInfo *)info {
  UIFont *font = nil;
  if (fontFaceContext != nil) {
    LynxFontFace *fontFace = [fontFaceContext getFontFaceWithFamilyName:fontFamilyName];
    NSUInteger count = [fontFace srcCount];
    for (NSUInteger i = 0; i < count; ++i) {
      LynxFontSrcItem *item = [fontFace srcAtIndex:i];
      NSString *urlStr = item.src;
      if (item.type == LynxFontSrcLocal) {
        // replace with local font family names
        font = [self findFontWithSize:fontSize
                               weight:fontWeight
                                style:fontStyle
                       fontFamilyName:urlStr
                             fontInfo:info];
      } else if (item.type == LynxFontSrcUrl) {
        if (item.dataFontName == nil) {
          NSString *cacheKey = [self cachedKey:urlStr];
          @synchronized(_registedFontMap) {
            id cacheVal = [_registedFontMap objectForKey:cacheKey];
            if (cacheVal != nil && [cacheVal isKindOfClass:[NSString class]]) {
              item.dataFontName = cacheVal;
            }
          }

          if (item.dataFontName == nil) {
            [self requestFontfaceItem:item
                      fontFaceContext:fontFaceContext
                     fontFaceObserver:fontFaceObserver
                             cacheKey:cacheKey
                      didRequestAsync:didRequestAsync];
          }
        }
        if (item.dataFontName != nil) {
          // match better than [UIFont fontWithName:]
          font =
              [UIFont fontWithDescriptor:[UIFontDescriptor fontDescriptorWithName:item.dataFontName
                                                                             size:fontSize]
                                    size:fontSize];
          info->isFontWeightBoldMatched = [self isFont:font matchFontWeight:fontWeight];
          info->isItalicMatched = [self isFont:font matchFontStyle:fontStyle];
        }
      }
    }
  }

  if (font != nil) {
    return font;
  }

  // find alias settings
  UIFont *fontByAlias = nil;
  NSString *fontFamilyNameByAlias = nil;
  if (fontFaceContext.builderRegistedAliasFontMap &&
      [fontFaceContext.builderRegistedAliasFontMap objectForKey:fontFamilyName]) {
    LynxAliasFontInfo *aliasInfo =
        [fontFaceContext.builderRegistedAliasFontMap objectForKey:fontFamilyName];
    if (aliasInfo != nil) {
      fontByAlias = aliasInfo.font;
      fontFamilyNameByAlias = aliasInfo.name;
    }
  } else {
    @synchronized(_registedAliasFontMap) {
      LynxAliasFontInfo *aliasInfo = [_registedAliasFontMap objectForKey:fontFamilyName];
      if (aliasInfo != nil) {
        fontByAlias = aliasInfo.font;
        fontFamilyNameByAlias = aliasInfo.name;
      }
    }
  }

  if (fontByAlias != nil) {
    // get alias font
    font = [fontByAlias fontWithSize:fontSize];
    if (font != nil) {
      info->isFontWeightBoldMatched = [self isFont:font matchFontWeight:fontWeight];
      info->isItalicMatched = [self isFont:font matchFontStyle:fontStyle];
    }
  }

  if (font == nil) {
    // find font by fontFamilyName
    font = [self findFontWithSize:fontSize
                           weight:fontWeight
                            style:fontStyle
                   fontFamilyName:fontFamilyName
                         fontInfo:info];
  }

  if (font == nil && fontFamilyNameByAlias != nil) {
    // find font by aliasName if exists
    font = [self findFontWithSize:fontSize
                           weight:fontWeight
                            style:fontStyle
                   fontFamilyName:fontFamilyNameByAlias
                         fontInfo:info];
  }
  return font;
}

- (UIFont *)fontWithCascade:(NSArray<UIFont *> *)fonts {
  static NSCache<NSArray<UIFont *> *, UIFont *> *cascadeFontCache;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    cascadeFontCache = [NSCache new];
    cascadeFontCache.countLimit = kLynxCascadeFontCacheCountLimit;
  });
  UIFont *cachedFont = [cascadeFontCache objectForKey:fonts];
  if (cachedFont != nil) return cachedFont;

  UIFont *font = fonts.firstObject;
  NSMutableArray<UIFontDescriptor *> *cascadeList =
      [NSMutableArray arrayWithCapacity:fonts.count - 1];
  CGAffineTransform primaryMatrix = CTFontGetMatrix((__bridge CTFontRef)font);
  BOOL hasMixedMatrices = NO;
  for (NSUInteger i = 1; i < fonts.count; ++i) {
    UIFont *fallbackFont = fonts[i];
    [cascadeList addObject:fallbackFont.fontDescriptor];
    hasMixedMatrices =
        hasMixedMatrices || !CGAffineTransformEqualToTransform(
                                primaryMatrix, CTFontGetMatrix((__bridge CTFontRef)fallbackFont));
  }
  // Only the CSS prefix belongs to this list. The inherited tail keeps its own settings.
  NSMutableDictionary *metadata =
      [NSMutableDictionary dictionaryWithObject:@(cascadeList.count)
                                         forKey:kLynxExplicitFallbackCount];
  if (hasMixedMatrices) {
    NSMutableDictionary *matrices = [NSMutableDictionary dictionary];
    // For aliases of the same face the first CSS candidate takes precedence.
    for (NSUInteger i = fonts.count - 1; i > 0; --i) {
      UIFont *candidate = fonts[i];
      matrices[candidate.fontName] =
          [NSValue valueWithCGAffineTransform:CTFontGetMatrix((__bridge CTFontRef)candidate)];
    }
    metadata[LYNX_FALLBACK_FONT_MATRICES_KEY] = matrices;
  }
  cascadeList[0] = [cascadeList[0] fontDescriptorByAddingAttributes:metadata];
  // CSS candidates take precedence over any cascade supplied with the primary font.
  NSArray *existingCascade = [font.fontDescriptor
      objectForKey:(__bridge UIFontDescriptorAttributeName)kCTFontCascadeListAttribute];
  if (existingCascade != nil) [cascadeList addObjectsFromArray:existingCascade];
  UIFontDescriptor *descriptor = [font.fontDescriptor fontDescriptorByAddingAttributes:@{
    (__bridge UIFontDescriptorAttributeName)kCTFontCascadeListAttribute : cascadeList
  }];
  UIFont *result = [UIFont fontWithDescriptor:descriptor size:font.pointSize];
  [cascadeFontCache setObject:result forKey:fonts];
  return result;
}

- (UIFont *)fontByApplyingTraits:(LynxInnerFontInfo)info toFont:(UIFont *)font {
  // Make sure italic and bold are applied to font
  BOOL forceApplyBold = !info.isFontWeightBoldMatched && info.isBold;
  BOOL forceApplyItalic = !info.isItalicMatched && info.isItalic;
  if (forceApplyItalic || forceApplyBold) {
    UIFontDescriptor *fontDescriptor = [font fontDescriptor];
    NSMutableDictionary<UIFontDescriptorAttributeName, id> *attributes = [NSMutableDictionary new];
    if (forceApplyItalic) {
      // A hack way to set italic, the proper way is to use font with italic (but italic for chinese
      // is not work on most case). Custom font always handle the italic with ttf or otf but if
      // there are no avaiable font for italic, we will still use this hack way to apply italic for
      // font.
      CGAffineTransform matrix =
          CGAffineTransformMake(1, 0, tanf(15 * (CGFloat)M_PI / 180), 1, 0, 0);
      [attributes setObject:[NSValue valueWithCGAffineTransform:matrix]
                     forKey:UIFontDescriptorMatrixAttribute];
    }
    if (forceApplyBold) {
      UIFontDescriptorSymbolicTraits symbolicTraits = fontDescriptor.symbolicTraits;
      symbolicTraits |= UIFontDescriptorTraitBold;
      [attributes setObject:@{UIFontSymbolicTrait : @(symbolicTraits)}
                     forKey:UIFontDescriptorTraitsAttribute];
    }
    if (!info.isSystemFont) {
      // Font name need to reset here or system font will be apply
      [attributes setObject:font.fontName forKey:UIFontDescriptorNameAttribute];
    }
    fontDescriptor = [fontDescriptor fontDescriptorByAddingAttributes:attributes];
    font = [UIFont fontWithDescriptor:fontDescriptor size:font.pointSize];
  }

  return font;
}

- (UIFont *)generateFontWithSize:(CGFloat)fontSize
                          weight:(CGFloat)fontWeight
                           style:(LynxFontStyleType)fontStyle
                  fontFamilyName:(NSString *)fontFamilyName
                 fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                fontFaceObserver:(id<LynxFontFaceObserver>)observer {
  return [self generateFontWithSize:fontSize
                             weight:fontWeight
                              style:fontStyle
                     fontFamilyName:fontFamilyName
                    fontFaceContext:fontFaceContext
                   fontFaceObserver:observer
                    didRequestAsync:nil];
}

- (UIFont *)generateFontWithSize:(CGFloat)fontSize
                          weight:(CGFloat)fontWeight
                           style:(LynxFontStyleType)fontStyle
                  fontFamilyName:(NSString *)fontFamilyName
                 fontFaceContext:(LynxFontFaceContext *)fontFaceContext
                fontFaceObserver:(id<LynxFontFaceObserver>)observer
                 didRequestAsync:(BOOL *)didRequestAsync {
  static NSString *defaultFontFamilyName;
  static NSCharacterSet *familyTrimmingSet;
  static NSCache *systemFontCache;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    defaultFontFamilyName = [UIFont systemFontOfSize:14].familyName;
    NSMutableCharacterSet *trimmingSet = [[NSCharacterSet whitespaceCharacterSet] mutableCopy];
    [trimmingSet addCharactersInString:@"\"'"];
    familyTrimmingSet = trimmingSet;
    systemFontCache = [NSCache new];
  });

  BOOL enableFontFamilyCascade = fontFaceContext.enableTextFontFamilyCascade &&
                                 [LynxEnv.sharedInstance enableTextFontFamilyCascade];
  NSArray<NSString *> *families = [fontFamilyName componentsSeparatedByString:@","];
  LynxInnerFontInfo info = {.isSystemFont = families.count == 0,
                            .isBold = fontWeight > UIFontWeightMedium,
                            .isItalic = fontStyle != LynxFontStyleNormal};
  UIFont *font = nil;
  NSMutableArray<UIFont *> *fonts = nil;
  for (NSString *family in families) {
    NSString *name = [family stringByTrimmingCharactersInSet:familyTrimmingSet];
    if (!name.length) continue;
    LynxInnerFontInfo candidateInfo = info;
    candidateInfo.isSystemFont = [name isEqualToString:defaultFontFamilyName];
    UIFont *candidate = [self generateUIFontWithSize:fontSize
                                              weight:fontWeight
                                               style:fontStyle
                                      fontFamilyName:name
                                     fontFaceContext:fontFaceContext
                                    fontFaceObserver:observer
                                     didRequestAsync:didRequestAsync
                                            fontInfo:&candidateInfo];
    if (!candidate) continue;
    candidate = [self fontByApplyingTraits:candidateInfo toFont:candidate];
    if (!font) {
      font = candidate;
      info.isSystemFont = candidateInfo.isSystemFont;
      if (!enableFontFamilyCascade) break;
    } else {
      if (!fonts) fonts = [NSMutableArray arrayWithObject:font];
      [fonts addObject:candidate];
    }
  }

  // If font family is default font or font still not find with given name, we should generate a
  // system font
  if (font == nil) {
    // System font
    NSString *cacheKey = [[NSString alloc] initWithFormat:@"%.1f/%.2f", fontSize, fontWeight];
    font = [systemFontCache objectForKey:cacheKey];
    if (!font) {
      if (@available(iOS 8.2, *)) {
        font = [UIFont systemFontOfSize:fontSize weight:fontWeight];
      } else if (fontWeight >= UIFontWeightBold) {
        font = [UIFont boldSystemFontOfSize:fontSize];
      } else if (fontWeight >= UIFontWeightMedium) {
        font = [UIFont fontWithName:@"HelveticaNeue-Medium" size:fontSize];
      } else if (fontWeight <= UIFontWeightLight) {
        font = [UIFont fontWithName:@"HelveticaNeue-Light" size:fontSize];
      } else {
        font = [UIFont systemFontOfSize:fontSize];
      }

      [systemFontCache setObject:font forKey:cacheKey];
    }

    // System font have api to handle bold
    info.isFontWeightBoldMatched = YES;
    font = [self fontByApplyingTraits:info toFont:font];
  } else if (fonts) {
    font = [self fontWithCascade:fonts];
  }

  if (!info.isSystemFont && [LynxEnv.sharedInstance enableTextFontCascadeOpt]) {
    font = [self fontByAddingPreferredCascadeListIfNeeded:font];
  }

  return font;
}

- (bool)addFontAliasForFamilyName:(NSString *)name {
  return false;
}

- (void)reportResourceError:(LynxError *)error
               withLynxView:(UIView<LUIBodyView> *)lynxView
                resourceUrl:(NSString *)resourceUrl {
  [error addCustomInfo:@"font" forKey:LynxErrorKeyResourceType];
  [error addCustomInfo:resourceUrl forKey:LynxErrorKeyResourceUrl];
  [lynxView reportLynxError:error];
}

- (UIFont *)getRegisteredUIFont:(NSString *)familyName fontSize:(CGFloat)fontSize {
  // try to get the registered font-face
  UIFont *fontByAlias = nil;
  /* cSpell:disable */
  @synchronized(_registedAliasFontMap) {
    LynxAliasFontInfo *aliasInfo = [_registedAliasFontMap objectForKey:familyName];
    if (aliasInfo != nil) {
      fontByAlias = aliasInfo.font;
    }
  }
  /* cSpell:enable  */

  if (fontByAlias != nil) {
    // get registered font
    fontByAlias = [fontByAlias fontWithSize:fontSize];
  }

  return fontByAlias;
}

+ (UIFont *)generateFontWithBaseFont:(UIFont *)baseFont
               fontVariationSettings:(NSArray *)fontVariationSettings
                 fontFeatureSettings:(NSArray *)fontFeatureSettings
                   fontOpticalSizing:(BOOL)fontOpticalSizing {
  if (!fontVariationSettings && !fontFeatureSettings && !fontOpticalSizing) {
    return baseFont;
  }

  NSMutableDictionary *fontAttributes = [NSMutableDictionary dictionary];
  if (fontFeatureSettings != nil) {
    fontAttributes[(__bridge NSString *)kCTFontFeatureSettingsAttribute] =
        [self getFontFeatureAttribute:fontFeatureSettings];
  }
  if (fontVariationSettings != nil || fontOpticalSizing) {
    fontAttributes[(__bridge NSString *)kCTFontVariationAttribute] =
        [self getFontVariationAttribute:fontVariationSettings
                      fontOpticalSizing:fontOpticalSizing
                               fontSize:baseFont.pointSize];
  }

  NSString *cascadeKey = (__bridge NSString *)kCTFontCascadeListAttribute;
  NSArray<UIFontDescriptor *> *cascade = [baseFont.fontDescriptor objectForKey:cascadeKey];
  NSUInteger count =
      [[cascade.firstObject objectForKey:kLynxExplicitFallbackCount] unsignedIntegerValue];
  if (count && count <= cascade.count) {
    NSMutableArray *styled = [cascade mutableCopy];
    for (NSUInteger i = 0; i < count; ++i) {
      styled[i] = [cascade[i] fontDescriptorByAddingAttributes:fontAttributes];
    }
    fontAttributes[cascadeKey] = styled;
  }

  // Keep the original system font descriptor, traits and fallback cascade.
  UIFontDescriptor *newDesc =
      [baseFont.fontDescriptor fontDescriptorByAddingAttributes:fontAttributes];
  UIFont *newFont = [UIFont fontWithDescriptor:newDesc size:baseFont.pointSize];

  return newFont;
}

+ (NSDictionary *)getFontVariationAttribute:(NSArray *)fontVariationSettings
                          fontOpticalSizing:(BOOL)fontOpticalSizing
                                   fontSize:(CGFloat)fontSize {
  NSMutableDictionary *fontVariationDic = [NSMutableDictionary new];
  if (fontVariationSettings) {
    for (NSUInteger i = 0; i < fontVariationSettings.count / 2; i++) {
      CGFloat value = [fontVariationSettings[2 * i + 1] floatValue];

      NSString *tag = [fontVariationSettings[2 * i] stringValue];
      uint32_t tagKey = [self ConvertOpenTypeTagToInt:tag];
      fontVariationDic[@(tagKey)] = @(value);
    }
  }
  if (fontOpticalSizing) {
    static uint32_t opticalSizeKey = 1869640570;
    fontVariationDic[@(opticalSizeKey)] = @(fontSize);
  }

  return fontVariationDic;
}

+ (uint32_t)ConvertOpenTypeTagToInt:(NSString *)s {
  const char *cStr = s.UTF8String;
  return ((uint32_t)cStr[0] << 24) | ((uint32_t)cStr[1] << 16) | ((uint32_t)cStr[2] << 8) |
         ((uint32_t)cStr[3] << 0);
}

+ (NSArray *)getFontFeatureAttribute:(NSArray *)fontFeatureSettings {
  NSMutableArray *attributes = [NSMutableArray new];
  for (NSUInteger i = 0; i + 1 < fontFeatureSettings.count; i += 2) {
    id tag = fontFeatureSettings[i];
    id featureValue = fontFeatureSettings[i + 1];
    if (![tag isKindOfClass:NSString.class] || [tag length] != 4 ||
        ![featureValue isKindOfClass:NSNumber.class] || [featureValue integerValue] < 0) {
      continue;
    }
    NSInteger value = [featureValue integerValue];
    [attributes addObject:@{
      (__bridge NSString *)kCTFontOpenTypeFeatureTag : tag,
      (__bridge NSString *)kCTFontOpenTypeFeatureValue : @(value),
    }];
  }
  return attributes;
}

@end
