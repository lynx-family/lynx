// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LUIBodyView.h>
#import <Lynx/LynxContainerView.h>
#import <Lynx/LynxContext.h>
#import <Lynx/LynxDisplayListApplier+Internal.h>
#import <Lynx/LynxImageLoader.h>
#import <Lynx/LynxImageManager.h>
#import <Lynx/LynxMeasureDelegate.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxServiceImageProtocol.h>
#import <Lynx/LynxTextRenderManager.h>
#import <Lynx/LynxUIContext+Internal.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIImage.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#include "base/include/value/table.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "gfx/public/display_list.h"

namespace {
lynx::tasm::DisplayList ImageReuseDisplayList(int32_t key) {
  lynx::tasm::DisplayList list;
  lynx::tasm::DisplayListItem box{};
  box.type = lynx::tasm::DisplayListOpType::kRecordBox;
  box.payload.record_box.w = 100;
  box.payload.record_box.h = 80;
  list.AppendItem(box);
  lynx::tasm::DisplayListItem image{};
  image.type = lynx::tasm::DisplayListOpType::kImage;
  image.payload.image.image_id = key;
  list.AppendItem(image);
  return list;
}
}  // namespace

@interface LynxImageManager (ImageLoadingTest)
- (void)sendCustomEvent:(NSString *)name withParams:(NSDictionary *)params;
@end

@interface LynxRendererContext (ImageLoadingTest)
- (LynxImageManager *)imageManagerForSign:(int32_t)sign;
@end

@interface LynxRendererContextUnitTest : XCTestCase
@end

@implementation LynxRendererContextUnitTest

- (void)testProperties {
  LynxRendererContext *context = [[LynxRendererContext alloc] init];

  // Test bodyView property
  id mockBodyView = OCMProtocolMock(@protocol(LUIBodyView));
  context.bodyView = mockBodyView;
  XCTAssertEqual(context.bodyView, mockBodyView);

  // Test textRenderManager property
  id mockTextRenderManager = OCMClassMock([LynxTextRenderManager class]);
  context.textRenderManager = mockTextRenderManager;
  XCTAssertEqual(context.textRenderManager, mockTextRenderManager);
}

@end

@interface LynxEmbeddedImageLoadingUnitTest : XCTestCase
@end

@implementation LynxEmbeddedImageLoadingUnitTest {
  id _loader;
  NSMutableArray<LynxImageLoadOptions *> *_requests;
  NSMutableArray<LynxURL *> *_requestURLs;
  NSMutableArray<NSNumber *> *_cancelled;
  NSMutableArray<NSNumber *> *_requestThreads;
  LynxRendererContext *_context;
  BOOL _completeSynchronously;
  dispatch_block_t _beforeLoaderReturns;
}

- (void)setUp {
  [super setUp];
  _requests = [NSMutableArray new];
  _requestURLs = [NSMutableArray new];
  _cancelled = [NSMutableArray new];
  _requestThreads = [NSMutableArray new];
  _context = [LynxRendererContext new];
  _loader = OCMClassMock([LynxImageLoader class]);
  OCMStub(ClassMethod([_loader sharedInstance])).andReturn(_loader);
  __weak typeof(self) weakSelf = self;
  OCMStub([_loader loadImageWithOptions:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    typeof(self) self = weakSelf;
    __unsafe_unretained LynxImageLoadOptions *options = nil;
    [invocation getArgument:&options atIndex:2];
    NSUInteger index = self->_requests.count;
    [self->_requests addObject:options];
    [self->_requestThreads addObject:@(NSThread.isMainThread)];
    // imageURL is an assign property; deferred mock callbacks must retain it.
    [self->_requestURLs addObject:options.imageURL];
    if (self->_completeSynchronously) {
      options.completed([UIImage new], nil, options.imageURL.url);
    }
    if (self->_beforeLoaderReturns) {
      self->_beforeLoaderReturns();
    }
    NSMutableArray<NSNumber *> *cancelled = self->_cancelled;
    dispatch_block_t cancel = ^{
      XCTAssertTrue(NSThread.isMainThread);
      [cancelled addObject:@(index)];
      // Some fetchers complete even while cancellation is in progress.
      options.completed([UIImage new], nil, options.imageURL.url);
    };
    [invocation retainArguments];
    [invocation setReturnValue:&cancel];
  });
}

- (void)tearDown {
  _beforeLoaderReturns = nil;
  _context = nil;
  [_loader stopMocking];
  [super tearDown];
}

- (void)runOnBackgroundThread:(dispatch_block_t)block {
  // dispatch_sync may execute inline. Keep the main queue blocked until the
  // background work finishes so queued image results cannot apply prematurely.
  XCTAssertTrue(NSThread.isMainThread);
  dispatch_semaphore_t finished = dispatch_semaphore_create(0);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
    XCTAssertFalse(NSThread.isMainThread);
    block();
    dispatch_semaphore_signal(finished);
  });
  XCTAssertEqual(
      dispatch_semaphore_wait(finished, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)), 0);
}

- (LynxURL *)url:(NSString *)url type:(LynxImageRequestType)type {
  LynxURL *result = [LynxURL new];
  result.url = [NSURL URLWithString:url];
  result.type = type;
  result.imageSize = CGSizeMake(100, 80);
  return result;
}

- (void)createImage:(int32_t)key background:(BOOL)background {
  lynx::tasm::ImagePaintInfo info;
  [self createImage:key size:CGSizeMake(100, 80) paintInfo:info background:background];
}

- (void)createImage:(int32_t)key
               size:(CGSize)size
          paintInfo:(const lynx::tasm::ImagePaintInfo &)info
         background:(BOOL)background {
  LynxURL *source = [self url:@"https://example.com/image.gif" type:LynxImageRequestSrc];
  LynxURL *placeholder = [self url:@"https://example.com/placeholder.png"
                              type:LynxImageRequestPlaceholder];
  source.imageSize = placeholder.imageSize = size;
  lynx::tasm::ImagePaintInfo paintInfo = info;
  paintInfo.is_background = background;
  [_context createImageManager:7
                 withSourceURL:source
             andPlaceholderURL:placeholder
                     paintInfo:paintInfo
                     eventMask:3
                      imageKey:key];
}

- (void)testImageUpdatesKeepManagerAndReloadOnlyRequestChanges {
  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  UIImageView *view = [UIImageView new];
  [manager setTarget:view];
  LynxURL *source = [self url:@"https://example.com/next.png" type:LynxImageRequestSrc];
  LynxURL *placeholder = [self url:@"https://example.com/placeholder.png"
                              type:LynxImageRequestPlaceholder];
  lynx::tasm::ImagePaintInfo info;
  [manager updateSourceURL:source placeholderURL:placeholder paintInfo:info changes:0];
  XCTAssertEqual([_context imageManagerForID:1], manager);
  XCTAssertEqual(_requests.count, 3u);
  UIImage *image = [UIImage new];
  _requests.lastObject.completed(image, nil, source.url);
  XCTAssertEqual(view.image, image);

  info.mode = lynx::tasm::ImageFitMode::kAspectFit;
  [manager updateSourceURL:source
            placeholderURL:placeholder
                 paintInfo:info
                   changes:lynx::tasm::ImagePaintInfo::kModeChanged];
  XCTAssertEqual(_requests.count, 3u);
  XCTAssertEqual(view.contentMode, UIViewContentModeScaleAspectFit);

  info.blur_radius = "8px";
  [manager updateSourceURL:source
            placeholderURL:placeholder
                 paintInfo:info
                   changes:lynx::tasm::ImagePaintInfo::kBlurRadiusChanged];
  XCTAssertEqual(_requests.count, 5u);
  XCTAssertEqual([_context imageManagerForID:1], manager);
}

- (void)testBlurUpdateWithoutPlaceholderSkipsPlaceholderRequest {
  lynx::tasm::ImagePaintInfo info;
  LynxURL *source = [self url:@"https://example.com/image.png" type:LynxImageRequestSrc];
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  [manager updatePaintInfo:info];
  [manager requestImage:source withType:LynxImageRequestSrc];
  id managerMock = OCMPartialMock(manager);
  OCMReject([managerMock requestImage:[OCMArg any] withType:LynxImageRequestPlaceholder]);
  info.blur_radius = "8px";
  [manager updateSourceURL:source
            placeholderURL:nil
                 paintInfo:info
                   changes:lynx::tasm::ImagePaintInfo::kBlurRadiusChanged];
  XCTAssertEqual(_requests.count, 2u);
  [managerMock stopMocking];
}

- (void)testRemovingPlaceholderStillRejectsItsPendingResult {
  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  UIImageView *view = [UIImageView new];
  [manager setTarget:view];
  LynxImageLoadOptions *pending = _requests[1];
  lynx::tasm::ImagePaintInfo info;
  [manager updateSourceURL:nil
            placeholderURL:nil
                 paintInfo:info
                   changes:lynx::tasm::ImagePaintInfo::kPlaceholderChanged];
  XCTAssertEqual(_cancelled.count, 2u);
  pending.completed([UIImage new], nil, pending.imageURL.url);
  XCTAssertNil(view.image);
  XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
}

- (void)testClearingReusedSourceRejectsPendingResult {
  lynx::tasm::ImagePaintInfo info;
  LynxURL *source = [self url:@"https://example.com/image.png" type:LynxImageRequestSrc];
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  [manager updatePaintInfo:info];
  UIImageView *view = [UIImageView new];
  [manager setTarget:view];
  [manager requestImage:source withType:LynxImageRequestSrc];
  LynxImageLoadOptions *pending = _requests.lastObject;
  [manager updateSourceURL:nil placeholderURL:nil paintInfo:info changes:0];
  pending.completed([UIImage new], nil, source.url);
  XCTAssertNil(view.image);
  XCTAssertEqual(_requests.count, 1u);
}

- (void)testResizeReuseExcludesEveryCustomFetcher {
  LynxUIContext *uiContext =
      [[LynxUIContext alloc] initWithScreenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  LynxContext *lynxContext = [LynxContext new];
  uiContext.lynxContext = lynxContext;
  _context.uiContext = uiContext;
  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  XCTAssertTrue([manager canReuseOnResize]);
  id fetcher = OCMProtocolMock(@protocol(LynxImageFetcher));
  uiContext.imageFetcher = fetcher;
  XCTAssertFalse([manager canReuseOnResize]);
  uiContext.imageFetcher = nil;
  uiContext.mediaResourceFetcher = OCMProtocolMock(@protocol(LynxMediaResourceFetcher));
  XCTAssertFalse([manager canReuseOnResize]);
  lynxContext.hasCustomMediaFetcher = YES;
  XCTAssertNil(uiContext.mediaResourceFetcher);
  XCTAssertFalse([manager canReuseOnResize]);
  lynxContext.hasCustomMediaFetcher = NO;
  uiContext.mediaResourceFetcher = nil;
  XCTAssertTrue([manager canReuseOnResize]);
  [_context destroyImage:1];
  XCTAssertFalse([manager canReuseOnResize]);
}

- (void)testResizeRetriesFailedRequestsButReusesPendingAndSuccessfulRequests {
  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  XCTAssertTrue([manager canReuseOnResize]);
  _requests[0].completed([UIImage new], nil, _requests[0].imageURL.url);
  XCTAssertTrue([manager canReuseOnResize]);
  [self runOnBackgroundThread:^{
    self->_requests[1].completed(nil, [NSError errorWithDomain:@"test" code:1 userInfo:nil],
                                 self -> _requests[1].imageURL.url);
  }];
  XCTAssertFalse([manager canReuseOnResize]);
}

- (void)testImageStreamsFramesAndBackgroundPreloadsFrames {
  [self createImage:1 background:NO];
  [self createImage:2 background:YES];
  XCTAssertEqual(_requests.count, 4u);
  XCTAssertEqualObjects(_requests[0].contextInfo[LynxImagePreloadAllFrames], @NO);
  XCTAssertEqualObjects(_requests[1].contextInfo[LynxImagePreloadAllFrames], @NO);
  XCTAssertEqualObjects(_requests[2].contextInfo[LynxImagePreloadAllFrames], @YES);
  XCTAssertEqualObjects(_requests[3].contextInfo[LynxImagePreloadAllFrames], @YES);
  XCTAssertEqual(_cancelled.count, 0u);
  XCTAssertEqual([_context imageManagerForSign:7], [_context imageManagerForID:1]);
  [self createImage:3 background:NO];
  XCTAssertEqual(_cancelled.count, 2u);
  XCTAssertFalse([_cancelled containsObject:@2]);
  XCTAssertFalse([_cancelled containsObject:@3]);
  XCTAssertNotNil([_context imageManagerForID:2]);
}

- (void)testZeroSizeWaitsForLayoutButSingleDimensionCanLoad {
  lynx::tasm::ImagePaintInfo info;
  [self createImage:1 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 0u);
  [self createImage:2 size:CGSizeMake(100, 80) paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 2u);
  [self createImage:3 size:CGSizeMake(0, 80) paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 4u);
  info.auto_size = true;
  [self createImage:4 size:CGSizeMake(100, 0) paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 6u);
  [self createImage:5 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 6u);
  [self createImage:6 size:CGSizeZero paintInfo:info background:YES];
  XCTAssertEqual(_requests.count, 8u);
}

- (void)testPrefetchSizeAndAutoSizeBoundaries {
  LynxScreenMetrics *metrics = [[LynxScreenMetrics alloc] initWithScreenSize:CGSizeMake(390, 844)
                                                                       scale:2];
  _context.uiContext = [[LynxUIContext alloc] initWithScreenMetrics:metrics];
  lynx::tasm::ImagePaintInfo info;
  info.prefetch_width = "120px";
  info.prefetch_height = "80px";
  [self createImage:1 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 2u);
  XCTAssertTrue(CGSizeEqualToSize(_requests[0].targetSize, CGSizeMake(120, 80)));
  XCTAssertTrue(CGSizeEqualToSize(_requests[1].targetSize, CGSizeMake(120, 80)));
  [self createImage:2 size:CGSizeMake(100, 60) paintInfo:info background:NO];
  XCTAssertTrue(CGSizeEqualToSize(_requests[2].targetSize, CGSizeMake(100, 60)));
  info.auto_size = true;
  [self createImage:3 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 4u);
  info.auto_size = false;
  info.prefetch_width = "";
  [self createImage:4 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 6u);
  info.prefetch_height = "-1px";
  [self createImage:5 size:CGSizeZero paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 6u);
}

- (void)testQueuedAutoSizeLayoutIgnoresReplacedRequest {
  LynxUIContext *uiContext =
      [[LynxUIContext alloc] initWithScreenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  _context.uiContext = uiContext;
  id contextMock = OCMPartialMock(uiContext);
  NSMutableArray<void (^)(LynxShadowNode *)> *tasks = [NSMutableArray new];
  OCMStub([contextMock findShadowNodeAndRunTask:7 task:[OCMArg any]])
      .andDo(^(NSInvocation *invocation) {
        __unsafe_unretained void (^task)(LynxShadowNode *) = nil;
        [invocation getArgument:&task atIndex:3];
        [tasks addObject:[task copy]];
      });
  lynx::tasm::ImagePaintInfo info;
  info.auto_size = true;
  info.prefetch_width = "120px";
  info.prefetch_height = "80px";
  [self createImage:1 size:CGSizeMake(100, 0) paintInfo:info background:NO];
  // Keep the old manager alive so rejection depends on its generation.
  LynxImageManager *oldManager = [_context imageManagerForID:1];
  UIImage *image = OCMClassMock(UIImage.class);
  OCMStub([image size]).andReturn(CGSizeMake(600, 400));
  _requests[0].completed(image, nil, _requests[0].imageURL.url);
  [self runOnBackgroundThread:^{
    [self createImage:2 size:CGSizeMake(100, 0) paintInfo:info background:NO];
  }];
  _requests[2].completed(image, nil, _requests[2].imageURL.url);
  XCTAssertEqual(tasks.count, 2u);
  XCTAssertTrue(CGSizeEqualToSize(_requests[2].targetSize, CGSizeMake(120, 80)));
  LynxImageShadowNode *node = [[LynxImageShadowNode alloc] initWithSign:7 tagName:@"image"];
  id nodeMock = OCMPartialMock(node);
  OCMReject([nodeMock setImageSize:CGSizeMake(600, 400)]);
  tasks[0](node);
  [nodeMock stopMocking];
  nodeMock = OCMPartialMock(node);
  OCMExpect([nodeMock setNeedsLayout]);
  tasks[1](node);
  OCMVerifyAll(nodeMock);
  CGSize measured = [(id<LynxMeasureDelegate>)node measureNode:node
                                                     withWidth:100
                                                     widthMode:LynxMeasureModeDefinite
                                                        height:0
                                                    heightMode:LynxMeasureModeIndefinite];
  XCTAssertEqualWithAccuracy(measured.height, 100.0 * 400.0 / 600.0, 0.001);
  XCTAssertNotNil(oldManager);
  [nodeMock stopMocking];
  [(id)image stopMocking];
  [contextMock stopMocking];
}

- (void)testFadeInOnlyAppliesOnceToSource {
  lynx::tasm::ImagePaintInfo info;
  info.enable_fade_in = true;
  [self createImage:1 size:CGSizeMake(100, 80) paintInfo:info background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  UIImageView *view = [UIImageView new];
  [manager setTarget:view];
  // Offscreen layers need not retain animations. Observe the submission instead.
  id layer = OCMPartialMock(view.layer);
  NSString *key = @"LynxImageFadeAnimation";
  _requests[1].completed([UIImage new], nil, _requests[1].imageURL.url);
  OCMVerify(never(), [layer addAnimation:[OCMArg any] forKey:key]);
  _requests[0].completed([UIImage new], nil, _requests[0].imageURL.url);
  [manager setTarget:nil];
  [manager setTarget:view];
  id fade = [OCMArg checkWithBlock:^BOOL(CATransition *animation) {
    return [animation.type isEqualToString:kCATransitionFade] && animation.duration == 0.3;
  }];
  OCMVerify(times(1), [layer addAnimation:fade forKey:key]);
  [layer stopMocking];
}

- (void)testFadeInBeforeTargetBindingHonorsCacheAndDefault {
  for (int i = 0; i < 3; ++i) {
    lynx::tasm::ImagePaintInfo info;
    info.enable_fade_in = i != 0;
    [self createImage:i + 1 size:CGSizeMake(100, 80) paintInfo:info background:NO];
    LynxImageLoadOptions *source = _requests[2 * i];
    source.imageURL.fromMemoryCache = i == 2;
    source.completed([UIImage new], nil, source.imageURL.url);
    UIImageView *view = [UIImageView new];
    id layer = OCMPartialMock(view.layer);
    [[_context imageManagerForID:i + 1] setTarget:view];
    OCMVerify(times(i == 1 ? 1 : 0), [layer addAnimation:[OCMArg any]
                                                  forKey:@"LynxImageFadeAnimation"]);
    [layer stopMocking];
  }
}

- (void)testDecodeRegionOnlyAppliesToSource {
  lynx::tasm::ImagePaintInfo info;
  info.region_to_decode = {{2, 3}, {20, 30}};
  [self createImage:1 size:CGSizeMake(100, 80) paintInfo:info background:NO];
  XCTAssertEqual(_requests.count, 2u);
  XCTAssertNil(_requests[1].contextInfo[LynxImageRegionToDecode]);
  XCTAssertEqualObjects(_requests[0].contextInfo[LynxImageRegionToDecode],
                        [NSValue valueWithCGRect:CGRectMake(2, 3, 20, 30)]);

  LynxImageManager *manager = [_context imageManagerForID:1];
  [manager updateSourceURL:[self url:@"https://example.com/image.gif" type:LynxImageRequestSrc]
            placeholderURL:[self url:@"https://example.com/placeholder.png"
                                type:LynxImageRequestPlaceholder]
                 paintInfo:lynx::tasm::ImagePaintInfo {}
                   changes:lynx::tasm::ImagePaintInfo::kRegionToDecodeChanged];
  XCTAssertEqual(_requests.count, 3u);
  XCTAssertNil(_requests.lastObject.contextInfo[LynxImageRegionToDecode]);

  [self createImage:2 size:CGSizeMake(100, 80) paintInfo:info background:YES];
  XCTAssertNil(_requests[3].contextInfo[LynxImageRegionToDecode]);
}

- (void)testExplicitRequestOptionsPreserveDefaultsAndBackgrounds {
  _context.uiContext =
      [[LynxUIContext alloc] initWithScreenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  [self createImage:1 background:NO];
  XCTAssertNil(_requests[0].contextInfo[LynxImageFetcherContextKeyDownsampling]);
  XCTAssertNil(_requests[0].contextInfo[LynxImageRequestPriority]);
  XCTAssertNil(_requests[0].contextInfo[LynxImageEnableSR]);
  lynx::tasm::ImagePaintInfo info;
  info.downsampling = true;
  info.request_priority = "high";
  info.super_resolution_scale = 1.5f;
  auto customInfo = lynx::lepus::Dictionary::Create();
  customInfo->SetValue("scene", lynx::lepus::Value("cover"));
  info.additional_custom_info = lynx::lepus::Value(customInfo);
  [self createImage:2 size:CGSizeMake(100, 80) paintInfo:info background:NO];
  for (LynxImageLoadOptions *request in @[ _requests[2], _requests[3] ]) {
    XCTAssertEqualObjects(request.contextInfo[LynxImageFetcherContextKeyDownsampling], @YES);
    XCTAssertNil(request.contextInfo[LynxImageFixNewImageDownsampling]);
    XCTAssertEqualObjects(request.contextInfo[LynxImageEnableSR], @YES);
    XCTAssertEqualObjects(request.contextInfo[LynxImageSRScale], @1.5);
  }
  XCTAssertEqualObjects(_requests[2].contextInfo[LynxImageRequestPriority], @"high");
  XCTAssertEqualObjects(_requests[2].contextInfo[LynxImageAdditionalCustomInfo],
                        @{@"scene" : @"cover"});
  XCTAssertEqualObjects(_requests[3].contextInfo[LynxImageAdditionalCustomInfo],
                        @{@"scene" : @"cover"});
  XCTAssertFalse([[_context imageManagerForID:2] canReuseOnResize]);
  info.request_priority = "low";
  info.additional_custom_info = lynx::lepus::Value();
  [self createImage:3 size:CGSizeMake(100, 80) paintInfo:info background:NO];
  XCTAssertEqualObjects(_requests[4].contextInfo[LynxImageRequestPriority], @"low");
  XCTAssertEqualObjects(_requests[4].contextInfo[LynxImageAdditionalCustomInfo], [NSNull null]);
  info.auto_size = true;
  [self createImage:4 size:CGSizeMake(100, 0) paintInfo:info background:NO];
  XCTAssertNil(_requests[6].contextInfo[LynxImageFetcherContextKeyDownsampling]);
  [self createImage:5 size:CGSizeMake(100, 80) paintInfo:info background:YES];
  XCTAssertNil(_requests[8].contextInfo[LynxImageFetcherContextKeyDownsampling]);
  XCTAssertNil(_requests[8].contextInfo[LynxImageRequestPriority]);
  XCTAssertNil(_requests[8].contextInfo[LynxImageEnableSR]);
  XCTAssertNil(_requests[8].contextInfo[LynxImageSRScale]);
  XCTAssertNil(_requests[8].contextInfo[LynxImageAdditionalCustomInfo]);
  XCTAssertEqualObjects(_requests[8].contextInfo[LynxImagePreloadAllFrames], @YES);
}

- (void)testPlaceholderWithoutSourceDoesNotEmitSourceLoad {
  lynx::tasm::ImagePaintInfo info;
  [_context createImageManager:7
                 withSourceURL:nil
             andPlaceholderURL:[self url:@"https://example.com/placeholder.png"
                                    type:LynxImageRequestPlaceholder]
                     paintInfo:info
                     eventMask:3
                      imageKey:1];
  XCTAssertEqual(_requests.count, 1u);
  LynxImageManager *manager = [_context imageManagerForID:1];
  id managerMock = OCMPartialMock(manager);
  OCMReject([managerMock sendCustomEvent:[OCMArg any] withParams:[OCMArg any]]);
  UIImageView *view = [UIImageView new];
  [manager setTarget:view];
  UIImage *placeholder = [UIImage new];
  _requests[0].completed(placeholder, nil, _requests[0].imageURL.url);
  XCTAssertEqual(view.image, placeholder);
  [managerMock stopMocking];
}

- (void)testFetcherSelectionUsesTheConfiguredLoader {
  // Keep the real loader routing and mock only its two destinations.
  [_loader stopMocking];
  _loader = OCMClassMock([LynxImageLoader class]);
  id service = OCMProtocolMock(@protocol(LynxServiceImageProtocol));
  OCMStub(ClassMethod([_loader imageService])).andReturn(service);
  NSMutableArray<LynxImageLoadOptions *> *serviceRequests = [NSMutableArray new];
  OCMStub([service loadImageWithOptions:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    __unsafe_unretained LynxImageLoadOptions *options = nil;
    [invocation getArgument:&options atIndex:2];
    [serviceRequests addObject:options];
  });
  id fetcher = OCMProtocolMock(@protocol(LynxImageFetcher));
  NSMutableArray<NSDictionary *> *customRequests = [NSMutableArray new];
  OCMStub([fetcher loadImageWithURL:[OCMArg any]
                         processors:[OCMArg any]
                               size:CGSizeMake(100, 80)
                        contextInfo:[OCMArg any]
                         completion:[OCMArg any]])
      .andDo(^(NSInvocation *invocation) {
        __unsafe_unretained NSDictionary *contextInfo = nil;
        [invocation getArgument:&contextInfo atIndex:5];
        [customRequests addObject:contextInfo];
      });
  LynxUIContext *uiContext =
      [[LynxUIContext alloc] initWithScreenMetrics:[LynxScreenMetrics getDefaultLynxScreenMetrics]];
  LynxContext *lynxContext = [LynxContext new];
  uiContext.lynxContext = lynxContext;
  _context.uiContext = uiContext;
  id mediaFetcher = OCMProtocolMock(@protocol(LynxMediaResourceFetcher));
  // legacy, media, hidden media, forced service, expect service, fetchUIImage, skip redirection
  const bool cases[][7] = {{true, false, false, false, false, true, false},
                           {true, true, false, false, true, false, false},
                           {true, true, false, false, true, true, false},
                           {true, true, false, false, true, false, true},
                           {true, true, false, false, true, true, true},
                           {true, true, true, false, false, true, false},
                           {true, true, true, true, true, true, false},
                           {false, false, false, false, true, true, false}};
  int32_t key = 1;
  for (NSNumber *background in @[ @NO, @YES ]) {
    for (const auto &test : cases) {
      [serviceRequests removeAllObjects];
      [customRequests removeAllObjects];
      uiContext.imageFetcher = test[0] ? fetcher : nil;
      uiContext.mediaResourceFetcher = test[1] ? mediaFetcher : nil;
      lynxContext.hasCustomMediaFetcher = test[2];
      [uiContext setTrailUseNewImage:test[3]];
      uiContext.enableFetchUIImage = test[5];
      lynx::tasm::ImagePaintInfo info;
      info.skip_redirection = test[6];
      [self createImage:key++
                   size:CGSizeMake(100, 80)
              paintInfo:info
             background:background.boolValue];
      XCTAssertEqual(serviceRequests.count, test[4] ? 2u : 0u);
      XCTAssertEqual(customRequests.count, test[4] ? 0u : 2u);
      NSDictionary *options = test[4] ? serviceRequests[0].contextInfo : customRequests[0];
      BOOL generic = test[1] && !test[2];
      for (LynxImageLoadOptions *request in serviceRequests) {
        LynxURL *url = request.imageURL;
        if (generic) {
          XCTAssertEqualObjects(request.contextInfo[LynxImageEnableFetchUIImage], @(test[5]));
        }
        if (generic && (test[5] || !test[6])) {
          XCTAssertEqualObjects(url.request.url, url.url.absoluteString);
          XCTAssertEqual(url.request.type, LynxResourceTypeImage);
        } else {
          XCTAssertNil(url.request);
        }
      }
      if (!generic) {
        XCTAssertNil(options[LynxImageEnableFetchUIImage]);
      }
      XCTAssertEqualObjects(options[LynxEnableGenericFetcher], @(generic));
      XCTAssertEqualObjects(options[LynxShouldUseImageService], @(test[4]));
      XCTAssertEqualObjects(options[LynxImageSkipRedirection], @(test[6]));
      XCTAssertEqualObjects(options[LynxImagePreloadAllFrames], background);
    }
  }
}

- (void)testReplacementCancelsBothRequestsAndIgnoresLateCallbacks {
  [self createImage:1 background:NO];
  LynxImageManager *oldManager = [_context imageManagerForID:1];
  id oldManagerMock = OCMPartialMock(oldManager);
  OCMReject([oldManagerMock sendCustomEvent:[OCMArg any] withParams:[OCMArg any]]);
  UIImageView *view = [UIImageView new];
  [oldManager setTarget:view];
  [self createImage:2 background:NO];
  XCTAssertEqual(_cancelled.count, 2u);
  XCTAssertNil(view.image);
  UIImage *stale = [UIImage new];
  _requests[0].completed(stale, nil, _requests[0].imageURL.url);
  _requests[1].completed(stale, nil, _requests[1].imageURL.url);
  _requests[0].completed(nil, [NSError errorWithDomain:@"test" code:1 userInfo:nil],
                         _requests[0].imageURL.url);
  XCTAssertEqual([[oldManager valueForKey:@"images"] count], 0u);

  LynxImageManager *current = [_context imageManagerForID:2];
  [current setTarget:view];
  UIImage *fresh = [UIImage new];
  _requests[2].completed(fresh, nil, _requests[2].imageURL.url);
  XCTAssertEqual(view.image, fresh);
  [_context destroyImage:1];
  XCTAssertEqual([_context imageManagerForSign:7], current);
  XCTAssertEqual(_cancelled.count, 2u);
  [oldManagerMock stopMocking];
}

- (void)testSameManagerRejectsSupersededRequestIncludingEmptySource {
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  LynxURL *url = [self url:@"https://example.com/image.png" type:LynxImageRequestSrc];
  [manager requestImage:url withType:LynxImageRequestSrc];
  [manager requestImage:url withType:LynxImageRequestSrc];
  XCTAssertEqual(_cancelled.count, 1u);
  _requests[0].completed([UIImage new], nil, url.url);
  XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
  [manager requestImage:nil withType:LynxImageRequestSrc];
  _requests[1].completed([UIImage new], nil, url.url);
  XCTAssertEqual(_cancelled.count, 2u);
  XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
}

- (void)testAnimatedModeUpdatePreservesCallbacksAndTargetRebinding {
  UIImageView *view = [UIImageView new];
  id service = OCMProtocolMock(@protocol(LynxServiceImageProtocol));
  OCMStub(ClassMethod([_loader imageService])).andReturn(service);
  OCMStub([service imageView]).andReturn(view);
  OCMStub([service isAnimatedImage:[OCMArg any]]).andReturn(YES);
  OCMStub([service checkImageType:[OCMArg any]]).andReturn(YES);
  __block NSUInteger registrations = 0;
  __block dispatch_block_t currentLoopCallback = nil;
  OCMStub([service registerAnimatedImageCallback:[OCMArg any]
                                   startCallback:[OCMArg any]
                             currentLoopCallback:[OCMArg any]
                               finalLoopCallback:[OCMArg any]])
      .andDo(^(NSInvocation *invocation) {
        __unsafe_unretained UIImageView *target = nil;
        __unsafe_unretained dispatch_block_t start = nil;
        __unsafe_unretained dispatch_block_t loop = nil;
        [invocation getArgument:&target atIndex:2];
        [invocation getArgument:&start atIndex:3];
        [invocation getArgument:&loop atIndex:4];
        XCTAssertNotNil(target.image);
        ++registrations;
        currentLoopCallback = [loop copy];
        // Model the SDWebImage service reporting an existing player at registration.
        if (start) start();
      });

  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  const NSInteger startPlayEvent = 1 << 2;
  const NSInteger currentLoopEvent = 1 << 3;
  const NSInteger eventMask = startPlayEvent | currentLoopEvent;
  [manager setEventMask:eventMask];
  NSMutableArray<NSString *> *events = [NSMutableArray new];
  id managerSpy = OCMPartialMock(manager);
  OCMStub([managerSpy sendCustomEvent:[OCMArg any] withParams:[OCMArg any]])
      .andDo(^(NSInvocation *invocation) {
        __unsafe_unretained NSString *name = nil;
        [invocation getArgument:&name atIndex:2];
        [events addObject:name];
      });
  LynxContainerView *host = [[LynxContainerView alloc] initWithRendererContext:_context];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:_context];
  auto list = ImageReuseDisplayList(1);
  [applier applyDisplayList:&list];
  UIImage *loaded = [UIImage new];
  _requests[0].completed(loaded, nil, _requests[0].imageURL.url);
  XCTAssertEqual(view.image, loaded);
  XCTAssertEqualObjects(events, (@[ @"startplay" ]));

  lynx::tasm::ImagePaintInfo info;
  info.mode = lynx::tasm::ImageFitMode::kAspectFit;
  [manager setEventMask:eventMask];
  [manager updateSourceURL:_requests[0].imageURL
            placeholderURL:_requests[1].imageURL
                 paintInfo:info
                   changes:lynx::tasm::ImagePaintInfo::kModeChanged];
  [applier applyDisplayList:&list];
  XCTAssertEqual(host.subviews.firstObject, view);
  XCTAssertEqual(view.contentMode, UIViewContentModeScaleAspectFit);
  XCTAssertEqual(view.image, loaded);
  XCTAssertEqual(_requests.count, 2u);
  XCTAssertEqual(registrations, 1u);
  XCTAssertEqualObjects(events, (@[ @"startplay" ]));

  // The callback installed at image load remains active after the mode update.
  XCTAssertNotNil(currentLoopCallback);
  if (currentLoopCallback) currentLoopCallback();
  XCTAssertEqualObjects(events, (@[ @"startplay", @"currentloopcomplete" ]));
  [applier applyDisplayList:&list];
  XCTAssertEqual(registrations, 1u);

  // A new target must still receive the cached image and animation callbacks.
  UIImageView *newTarget = [UIImageView new];
  [manager setTarget:newTarget];
  XCTAssertEqual(newTarget.image, loaded);
  XCTAssertEqual(newTarget.contentMode, UIViewContentModeScaleAspectFit);
  XCTAssertEqual(_requests.count, 2u);
  XCTAssertEqual(registrations, 2u);
  XCTAssertEqualObjects(events, (@[ @"startplay", @"currentloopcomplete", @"startplay" ]));
  [managerSpy stopMocking];
}

- (void)testApplierReuseRestoresActualTargetAfterDelayedCompletion {
  [self createImage:1 background:NO];
  LynxContainerView *hostA = [[LynxContainerView alloc] initWithRendererContext:_context];
  LynxContainerView *hostB = [[LynxContainerView alloc] initWithRendererContext:_context];
  LynxDisplayListApplier *applierA = [[LynxDisplayListApplier alloc] initWithView:hostA
                                                                       andContext:_context];
  LynxDisplayListApplier *applierB = [[LynxDisplayListApplier alloc] initWithView:hostB
                                                                       andContext:_context];
  auto list = ImageReuseDisplayList(1);
  [applierA applyDisplayList:&list];
  UIImageView *viewA = (UIImageView *)hostA.subviews.firstObject;
  [applierB applyDisplayList:&list];
  UIImageView *viewB = (UIImageView *)hostB.subviews.firstObject;
  UIImage *loaded = [UIImage new];
  _requests[0].completed(loaded, nil, _requests[0].imageURL.url);
  XCTAssertNil(viewA.image);
  XCTAssertEqual(viewB.image, loaded);

  [applierA applyDisplayList:&list];
  XCTAssertEqual(hostA.subviews.firstObject, viewA);
  XCTAssertEqual(viewA.image, loaded);
  id viewSpy = OCMPartialMock(viewA);
  OCMReject([viewSpy setImage:[OCMArg any]]);
  OCMReject([viewSpy removeFromSuperview]);
  OCMReject([viewSpy setFrame:CGRectMake(0, 0, 100, 80)]);
  [applierA applyDisplayList:&list];
  OCMVerifyAll(viewSpy);
  [viewSpy stopMocking];

  [applierA reset];
  XCTAssertNil(viewA.superview);
  [applierA applyDisplayList:&list];
  UIImageView *replacement = (UIImageView *)hostA.subviews.firstObject;
  XCTAssertNotEqual(replacement, viewA);
  XCTAssertEqual(replacement.image, loaded);
}

- (void)testCompletionAfterApplierResetUsesNewTargetAndIgnoresCancellation {
  [self createImage:1 background:NO];
  LynxContainerView *host = [[LynxContainerView alloc] initWithRendererContext:_context];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:_context];
  auto list = ImageReuseDisplayList(1);
  [applier applyDisplayList:&list];
  UIImageView *oldView = (UIImageView *)host.subviews.firstObject;
  [applier reset];
  [applier applyDisplayList:&list];
  UIImageView *currentView = (UIImageView *)host.subviews.firstObject;
  UIImage *loaded = [UIImage new];
  _requests[0].completed(loaded, nil, _requests[0].imageURL.url);
  XCTAssertNil(oldView.image);
  XCTAssertEqual(currentView.image, loaded);

  [_context destroyImage:1];
  _requests[0].completed([UIImage new], nil, _requests[0].imageURL.url);
  XCTAssertEqual(currentView.image, loaded);
  // The source completed already; only the pending placeholder is cancelled.
  XCTAssertEqualObjects(_cancelled, (@[ @1 ]));
}

- (void)testQueuedBackgroundCompletionIsIgnoredAfterDestroy {
  [self createImage:1 background:NO];
  LynxImageManager *manager = [_context imageManagerForID:1];
  [self runOnBackgroundThread:^{
    self->_requests[0].completed([UIImage new], nil, self -> _requests[0].imageURL.url);
  }];
  [_context destroyImage:1];
  XCTestExpectation *finished = [self expectationWithDescription:@"queued completion"];
  dispatch_async(dispatch_get_main_queue(), ^{
    XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
    [finished fulfill];
  });
  [self waitForExpectations:@[ finished ] timeout:5];
}

- (void)testAcceptedResultFinishesBeforeBackgroundReplacementCleanup {
  [self createImage:1 background:NO];
  LynxImageManager *oldManager = [_context imageManagerForID:1];
  UIImageView *oldView = [UIImageView new];
  [oldManager setTarget:oldView];
  id service = OCMProtocolMock(@protocol(LynxServiceImageProtocol));
  OCMStub(ClassMethod([_loader imageService])).andReturn(service);
  __block BOOL replaced = NO;
  __weak typeof(self) weakSelf = self;
  OCMStub([service isAnimatedImage:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    typeof(self) self = weakSelf;
    if (!replaced) {
      replaced = YES;
      // applyImage has passed the main-thread generation check. Replacing from
      // another thread must not deadlock or redirect the accepted result.
      [self runOnBackgroundThread:^{
        [self createImage:2 background:NO];
      }];
    }
  });
  UIImage *oldImage = [UIImage new];
  _requests[0].completed(oldImage, nil, _requests[0].imageURL.url);
  XCTAssertTrue(replaced);
  XCTAssertEqual(oldView.image, oldImage);
  XCTAssertEqual(_cancelled.count, 0u);
  UIImageView *newView = [UIImageView new];
  [[_context imageManagerForID:2] setTarget:newView];
  UIImage *newImage = [UIImage new];
  _requests[2].completed(newImage, nil, _requests[2].imageURL.url);
  XCTestExpectation *finished = [self expectationWithDescription:@"replacement cleanup"];
  dispatch_async(dispatch_get_main_queue(), ^{
    XCTAssertEqual(self->_cancelled.count, 1u);
    self->_requests[0].completed([UIImage new], nil, self -> _requests[0].imageURL.url);
    XCTAssertEqual(oldView.image, oldImage);
    XCTAssertEqual(newView.image, newImage);
    [finished fulfill];
  });
  [self waitForExpectations:@[ finished ] timeout:5];
}

- (void)testPendingCompletionDoesNotRetainManager {
  __weak LynxImageManager *weakManager;
  @autoreleasepool {
    LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
    weakManager = manager;
    [manager requestImage:[self url:@"https://example.com/image.png" type:LynxImageRequestSrc]
                 withType:LynxImageRequestSrc];
  }
  XCTAssertNil(weakManager);
  XCTAssertEqual(_cancelled.count, 1u);
  _requests[0].completed([UIImage new], nil, _requests[0].imageURL.url);
}

- (void)testBackgroundSynchronousCompletionDoesNotLeaveCancellationBlock {
  _completeSynchronously = YES;
  __block LynxImageManager *manager;
  [self runOnBackgroundThread:^{
    [self createImage:1 background:NO];
    manager = [self->_context imageManagerForID:1];
  }];
  [_context destroyImage:1];
  XCTAssertEqual(_cancelled.count, 0u);
  XCTestExpectation *finished = [self expectationWithDescription:@"stale synchronous completion"];
  dispatch_async(dispatch_get_main_queue(), ^{
    XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
    [finished fulfill];
  });
  [self waitForExpectations:@[ finished ] timeout:5];
}

- (void)testDestroyBeforeBackgroundLoaderReturnsCancelsReturnedRequest {
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  dispatch_semaphore_t destroyed = dispatch_semaphore_create(0);
  XCTestExpectation *finished = [self expectationWithDescription:@"loader returned after reset"];
  _beforeLoaderReturns = ^{
    dispatch_async(dispatch_get_main_queue(), ^{
      [manager reset];
      dispatch_semaphore_signal(destroyed);
    });
    XCTAssertEqual(
        dispatch_semaphore_wait(destroyed, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)), 0);
  };
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
    [manager requestImage:[self url:@"https://example.com/image.png" type:LynxImageRequestSrc]
                 withType:LynxImageRequestSrc];
    dispatch_async(dispatch_get_main_queue(), ^{
      XCTAssertEqual(self->_cancelled.count, 1u);
      XCTAssertEqual([[manager valueForKey:@"images"] count], 0u);
      [finished fulfill];
    });
  });
  [self waitForExpectations:@[ finished ] timeout:5];
}

- (void)testElementThreadDestructionCancelsOnMainThread {
  XCTestExpectation *finished = [self expectationWithDescription:@"image lifecycle"];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
    [self createImage:1 background:NO];
    [self->_context destroyImage:1];
    dispatch_async(dispatch_get_main_queue(), ^{
      XCTAssertEqual(self->_requests.count, 2u);
      XCTAssertEqualObjects(self->_requestThreads, (@[ @NO, @NO ]));
      XCTAssertEqual(self->_cancelled.count, 2u);
      XCTAssertNil([self->_context imageManagerForID:1]);
      [finished fulfill];
    });
  });
  [self waitForExpectations:@[ finished ] timeout:5];
}

@end
