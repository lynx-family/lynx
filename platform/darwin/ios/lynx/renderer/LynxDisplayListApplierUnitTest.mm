// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxBackgroundUtils.h>
#import <Lynx/LynxDisplayListApplier+Internal.h>
#import <Lynx/LynxImageManager.h>
#import <Lynx/LynxRenderer+Internal.h>
#import <Lynx/LynxRenderer.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxRendererHost.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxServiceTextProtocol.h>
#import <Lynx/LynxTextLayer.h>
#import <Lynx/LynxTextRenderManager.h>
#import <Lynx/UIView+Lynx.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#include "core/public/platform_renderer_type.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "gfx/public/display_list.h"

using namespace lynx::tasm;

@interface LynxImageManager (LynxDisplayListApplierUnitTest)
- (void)updatePaintInfo:(const ImagePaintInfo &)paintInfo;
- (void)applyImage:(UIImage *)image withType:(LynxImageRequestType)type;
@end

@interface LynxTextraTestDisplayListApplier : LynxDisplayListApplier
@end

@implementation LynxTextraTestDisplayListApplier
- (BOOL)isTextServiceModeOn {
  return YES;
}
@end

namespace {
constexpr int32_t kViewType = static_cast<int32_t>(PlatformRendererType::kView);

void AppendBegin(DisplayList &list, int32_t id, int32_t type, float x, float y, float w, float h) {
  DisplayListItem item;
  item.type = DisplayListOpType::kBegin;
  item.payload.begin.id = id;
  item.payload.begin.type = type;
  item.payload.begin.x = x;
  item.payload.begin.y = y;
  item.payload.begin.w = w;
  item.payload.begin.h = h;
  list.AppendItem(item);
}

void AppendEnd(DisplayList &list) {
  DisplayListItem item;
  item.type = DisplayListOpType::kEnd;
  list.AppendItem(item);
}

void AppendFill(DisplayList &list, uint32_t color, int32_t clip_index) {
  DisplayListItem item;
  item.type = DisplayListOpType::kFill;
  item.payload.fill.color = color;
  item.payload.fill.clip_index = clip_index;
  list.AppendItem(item);
}

void AppendBoxShadow(DisplayList &list, int32_t shadowIndex, int32_t clipIndex, bool inset,
                     float blur = 10.f) {
  DisplayListItem item;
  item.type = DisplayListOpType::kBoxShadow;
  item.payload.box_shadow.shadow_box_index = shadowIndex;
  item.payload.box_shadow.clip_box_index = clipIndex;
  item.payload.box_shadow.color = 0x80FF00FF;
  item.payload.box_shadow.blur_radius = blur;
  item.payload.box_shadow.clip_mode = inset ? 1 : 0;
  list.AppendItem(item);
}

void AppendDrawView(DisplayList &list, int32_t view_id, float offset_x = 0.0f,
                    float offset_y = 0.0f) {
  DisplayListItem item;
  item.type = DisplayListOpType::kDrawView;
  item.payload.draw_view.view_id = view_id;
  item.payload.draw_view.offset_x = offset_x;
  item.payload.draw_view.offset_y = offset_y;
  list.AppendItem(item);
}

void AppendRecordBox(DisplayList &list, float x, float y, float w, float h, bool has_radii = false,
                     const float *radii = nullptr) {
  DisplayListItem item;
  item.type = DisplayListOpType::kRecordBox;
  item.payload.record_box.x = x;
  item.payload.record_box.y = y;
  item.payload.record_box.w = w;
  item.payload.record_box.h = h;
  if (has_radii && radii != nullptr) {
    item.payload.record_box.has_radii = 1;
    for (int i = 0; i < 8; i++) {
      item.payload.record_box.radii[i] = radii[i];
    }
  } else {
    item.payload.record_box.has_radii = 0;
  }
  list.AppendItem(item);
}

void AppendText(DisplayList &list, int32_t text_id, int32_t box_index) {
  DisplayListItem item;
  item.type = DisplayListOpType::kText;
  item.payload.text.text_id = text_id;
  item.payload.text.box_index = box_index;
  list.AppendItem(item);
}

void AppendImage(DisplayList &list, int32_t image_id, int32_t box_index) {
  DisplayListItem item;
  item.type = DisplayListOpType::kImage;
  item.payload.image.image_id = image_id;
  item.payload.image.box_index = box_index;
  list.AppendItem(item);
}

void AppendBorder(DisplayList &list, int32_t out_index, int32_t inner_index,
                  const uint32_t *colors = nullptr, const int32_t *styles = nullptr) {
  DisplayListItem item{};
  item.type = DisplayListOpType::kBorder;
  item.payload.border.out_index = out_index;
  item.payload.border.inner_index = inner_index;
  for (int i = 0; i < 4; i++) {
    item.payload.border.colors[i] = colors == nullptr ? 0xFF000000 : colors[i];
    item.payload.border.styles[i] = styles == nullptr ? 0 : styles[i];
  }
  list.AppendItem(item);
}

void AppendClipRect(DisplayList &list, float x, float y, float w, float h, bool has_radii = false,
                    const float *radii = nullptr) {
  DisplayListItem item;
  item.type = DisplayListOpType::kClipRect;
  item.payload.clip_rect.x = x;
  item.payload.clip_rect.y = y;
  item.payload.clip_rect.w = w;
  item.payload.clip_rect.h = h;
  if (has_radii && radii != nullptr) {
    item.payload.clip_rect.has_radii = 1;
    for (int i = 0; i < 8; i++) {
      item.payload.clip_rect.radii[i] = radii[i];
    }
  } else {
    item.payload.clip_rect.has_radii = 0;
  }
  list.AppendItem(item);
}

}  // namespace

// Define a mock view class that implements the protocol
@interface LynxMockView : UIView <LynxRendererHost>
@property(nonatomic, strong) LynxRenderer *renderer;
@end

@implementation LynxMockView

@synthesize rendererContext = _rendererContext;

- (instancetype)initWithRendererContext:(LynxRendererContext *)context {
  self = [super init];
  return self;
}

- (void)setRenderer:(LynxRenderer *)renderer {
  _renderer = renderer;
}

- (LynxRenderer *)createRendererWithSign:(int32_t)sign andContext:(LynxRendererContext *)context {
  self.renderer = [[LynxRenderer alloc] initWithRenderHost:self andSign:sign andContext:context];
  return self.renderer;
}

- (UIView *)view {
  return self;
}

@end

// Scrollable host mock: UIScrollView shifts its layer's bounds origin while scrolling.
@interface LynxMockScrollView : UIScrollView <LynxRendererHost>
@property(nonatomic, strong) LynxRenderer *renderer;
@end

@implementation LynxMockScrollView

@synthesize rendererContext = _rendererContext;

- (instancetype)initWithRendererContext:(LynxRendererContext *)context {
  self = [super init];
  return self;
}

- (void)setRenderer:(LynxRenderer *)renderer {
  _renderer = renderer;
}

- (LynxRenderer *)createRendererWithSign:(int32_t)sign andContext:(LynxRendererContext *)context {
  self.renderer = [[LynxRenderer alloc] initWithRenderHost:self andSign:sign andContext:context];
  return self.renderer;
}

- (UIView *)view {
  return self;
}

@end

@interface LynxCountingRenderer : LynxRenderer
@property(nonatomic, assign) NSInteger setFrameCount;
@end

@implementation LynxCountingRenderer

- (void)onSetFrame:(CGRect)frame {
  self.setFrameCount++;
}

@end

@interface LynxCountingTextRenderer : LynxTextRenderer
@property(nonatomic, assign) NSInteger drawCount;
@end

@implementation LynxCountingTextRenderer
- (void)drawRect:(CGRect)rect padding:(UIEdgeInsets)padding border:(UIEdgeInsets)border {
  self.drawCount++;
  [[UIColor blackColor] setFill];
  UIRectFill(rect);
}
@end

@interface LynxTextraContentReuseUnitTest : XCTestCase
@end

@implementation LynxTextraContentReuseUnitTest {
  LynxMockView *_host;
  LynxRendererContext *_context;
  LynxDisplayListApplier *_applier;
  id _services;
  id _textService;
  NSInteger _drawCount;
  NSMutableArray<NSValue *> *_destroyedPages;
  int _page;
  int _replacementPage;
  int _updatedPage;
}

- (void)setUp {
  [super setUp];
  _drawCount = 0;
  _destroyedPages = [NSMutableArray new];
  _textService = OCMProtocolMock(@protocol(LynxServiceTextProtocol));
  _services = OCMClassMock([LynxServices class]);
  OCMStub(ClassMethod([_services getInstanceWithProtocol:@protocol(LynxServiceTextProtocol)]))
      .andReturn(_textService);
  __weak typeof(self) weakSelf = self;
  OCMStub([_textService drawPage:[OCMArg anyPointer] OnContext:(CGContextRef)[OCMArg anyPointer]])
      .andDo(^(NSInvocation *invocation) {
        typeof(self) self = weakSelf;
        if (!self) return;
        CGContextRef ctx;
        [invocation getArgument:&ctx atIndex:3];
        self->_drawCount++;
        CGContextSetRGBFillColor(ctx, 0, 0, 0, 1);
        CGContextFillRect(ctx, CGRectMake(0, 0, 100, 100));
      });
  OCMStub([_textService destroyPage:[OCMArg anyPointer]]).andDo(^(NSInvocation *invocation) {
    typeof(self) self = weakSelf;
    if (!self) return;
    void *page;
    [invocation getArgument:&page atIndex:2];
    [self->_destroyedPages addObject:[NSValue valueWithPointer:page]];
  });
  _host = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  _context = [LynxRendererContext new];
  _applier = [[LynxTextraTestDisplayListApplier alloc] initWithView:_host andContext:_context];
}

- (void)tearDown {
  [_applier reset];
  _applier = nil;
  _context = nil;
  [_services stopMocking];
  [_textService stopMocking];
  [super tearDown];
}

- (void)applyTextAtX:(float)x width:(float)width {
  DisplayList list;
  AppendRecordBox(list, x, 0, width, 20);
  AppendText(list, 1, 0);
  [_applier applyDisplayList:&list];
}

- (void)testUnchangedTextReusesBackingButSizeAndBackingLossRedraw {
  [_context updateTextBundle:1 withBundle:&_page];
  [self applyTextAtX:0 width:40];
  CALayer *layer = _host.layer.sublayers.firstObject;
  [layer display];
  XCTAssertNotNil(layer.contents);
  id contents = layer.contents;
  XCTAssertEqual(_drawCount, 1);

  [self applyTextAtX:0 width:40];
  XCTAssertEqual(_host.layer.sublayers.firstObject, layer);
  XCTAssertEqual(layer.contents, contents);
  XCTAssertFalse(layer.needsDisplay);
  [self applyTextAtX:10 width:40];
  XCTAssertEqual(layer.frame.origin.x, 10);
  XCTAssertFalse(layer.needsDisplay);
  XCTAssertEqual(layer.animationKeys.count, 0u);

  [self applyTextAtX:10 width:60];
  XCTAssertEqual(_host.layer.sublayers.firstObject, layer);
  XCTAssertTrue(layer.needsDisplay);
  [layer display];
  XCTAssertEqual(_drawCount, 2);
  layer.contents = nil;
  [self applyTextAtX:10 width:60];
  XCTAssertTrue(layer.needsDisplay);
  [layer display];
  XCTAssertEqual(_drawCount, 3);
  XCTAssertEqual(layer.animationKeys.count, 0u);
}

- (void)testInvalidTextBoxDropsBackingAndValidBoxRestoresText {
  [_context updateTextBundle:1 withBundle:&_page];
  for (int32_t invalidIndex : {-1, 1}) {
    [self applyTextAtX:0 width:40];
    CALayer *previous = _host.layer.sublayers.firstObject;
    [previous display];
    XCTAssertNotNil(previous.contents);
    DisplayList invalid;
    AppendRecordBox(invalid, 0, 0, 40, 20);
    AppendText(invalid, 1, invalidIndex);
    [_applier applyDisplayList:&invalid];
    XCTAssertNil(previous.superlayer);
    XCTAssertEqual(_host.layer.sublayers.count, 0u);
    [self applyTextAtX:0 width:40];
    XCTAssertNotEqual(_host.layer.sublayers.firstObject, previous);
    XCTAssertTrue(_host.layer.sublayers.firstObject.needsDisplay);
  }
}

- (void)testRepeatedPagePublicationReusesBackingButRecycledAddressDoesNot {
  [_context updateTextBundle:1 withBundle:&_page];
  [self applyTextAtX:0 width:40];
  CALayer *first = _host.layer.sublayers.firstObject;
  [first display];

  // Layout republishes the existing Page when only a sibling has changed.
  [_context updateTextBundle:1 withBundle:&_page];
  [self applyTextAtX:0 width:40];
  CALayer *updated = _host.layer.sublayers.firstObject;
  XCTAssertEqual(updated, first);
  XCTAssertFalse(updated.needsDisplay);
  XCTAssertEqual(_drawCount, 1);
  XCTAssertEqual(_destroyedPages.count, 0u);

  // Reusing a destroyed page's address must also create a fresh cache identity.
  [_context destroyTextBundle:1];
  [_context updateTextBundle:1 withBundle:&_page];
  [self applyTextAtX:0 width:40];
  XCTAssertNotEqual(_host.layer.sublayers.firstObject, updated);
  XCTAssertTrue(_host.layer.sublayers.firstObject.needsDisplay);
  XCTAssertEqual(_destroyedPages.count, 1u);
}

- (void)testReplacementAndNullBundleKeepPageOwnershipInContext {
  [_context updateTextBundle:1 withBundle:&_page];
  [self applyTextAtX:0 width:40];
  CALayer *oldLayer = _host.layer.sublayers.firstObject;
  [oldLayer display];
  [_context updateTextBundle:1 withBundle:&_replacementPage];
  XCTAssertEqualObjects(_destroyedPages, (@[ [NSValue valueWithPointer:&_page] ]));
  [self applyTextAtX:0 width:40];
  XCTAssertNotEqual(_host.layer.sublayers.firstObject, oldLayer);
  XCTAssertTrue(_host.layer.sublayers.firstObject.needsDisplay);

  [_context updateTextBundle:1 withBundle:nullptr];
  XCTAssertEqual([_context getTextBundle:1], nullptr);
  [self applyTextAtX:0 width:40];
  XCTAssertEqual(_host.layer.sublayers.count, 0u);
  XCTAssertEqualObjects(
      _destroyedPages,
      (@[ [NSValue valueWithPointer:&_page], [NSValue valueWithPointer:&_replacementPage] ]));
  [_context destroyTextBundle:1];
  XCTAssertEqual(_destroyedPages.count, 2u);
}

- (void)testRemovedTextAndResetReleaseCachedLayers {
  [_context updateTextBundle:1 withBundle:&_page];
  __weak CALayer *removedLayer;
  @autoreleasepool {
    [self applyTextAtX:0 width:40];
    removedLayer = _host.layer.sublayers.firstObject;
    [removedLayer display];
    DisplayList empty;
    [_applier applyDisplayList:&empty];
    [CATransaction flush];
  }
  XCTAssertNil(removedLayer);
  XCTAssertEqual(_destroyedPages.count, 0u);
  @autoreleasepool {
    [self applyTextAtX:0 width:40];
    removedLayer = _host.layer.sublayers.firstObject;
    XCTAssertNotNil(removedLayer);
    [_applier reset];
    [CATransaction flush];
  }
  XCTAssertNil(removedLayer);
  XCTAssertEqual([_context getTextBundle:1], &_page);
  [_context destroyTextBundle:1];
  XCTAssertEqual(_destroyedPages.count, 1u);
}

- (void)testChangedSiblingRedrawsAndReorderingPreservesUnchangedBacking {
  [_context updateTextBundle:1 withBundle:&_page];
  [_context updateTextBundle:2 withBundle:&_replacementPage];
  auto makeList = [](bool reversed) {
    DisplayList list;
    AppendRecordBox(list, 0, 0, 40, 20);
    AppendText(list, reversed ? 2 : 1, 0);
    AppendText(list, reversed ? 1 : 2, 0);
    return list;
  };
  auto list = makeList(false);
  [_applier applyDisplayList:&list];
  CALayer *unchanged = _host.layer.sublayers[0];
  CALayer *changed = _host.layer.sublayers[1];
  [unchanged display];
  [changed display];
  [_context updateTextBundle:2 withBundle:&_updatedPage];
  auto reordered = makeList(true);
  [_applier applyDisplayList:&reordered];
  XCTAssertEqual(_host.layer.sublayers[1], unchanged);
  XCTAssertFalse(unchanged.needsDisplay);
  XCTAssertNotEqual(_host.layer.sublayers[0], changed);
  XCTAssertTrue(_host.layer.sublayers[0].needsDisplay);
  [_host.layer.sublayers[0] display];
  XCTAssertEqual(_drawCount, 3);
}

@end

@interface LynxDisplayListApplierUnitTest : XCTestCase
@end

@implementation LynxDisplayListApplierUnitTest

- (void)setUp {
}

- (void)tearDown {
}

- (void)testBoxShadowCollapsedInsetAndReset {
  for (CGSize size : {CGSizeMake(0, 20), CGSizeMake(60, 0), CGSizeZero}) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:nil];
    DisplayList list;
    const float radii[] = {8, 8, 8, 8, 8, 8, 8, 8};
    AppendRecordBox(list, 10, 10, 60, 20, true, radii);
    AppendRecordBox(list, 15, 15, size.width, size.height);
    AppendBoxShadow(list, 1, 0, true);
    [applier applyDisplayList:&list];
    XCTAssertEqual(view.layer.sublayers.count, 1u);
    CAShapeLayer *fill = (CAShapeLayer *)view.layer.sublayers.firstObject.sublayers.firstObject;
    XCTAssertTrue([fill isKindOfClass:[CAShapeLayer class]]);
    XCTAssertTrue(CGRectEqualToRect(fill.frame, CGRectMake(10, 10, 60, 20)));
    XCTAssertEqualWithAccuracy(CGColorGetAlpha(fill.fillColor), 128.f / 255.f, 0.001f);
    XCTAssertTrue(CGPathContainsPoint(fill.path, nullptr, CGPointMake(30, 10), false));
    XCTAssertFalse(CGPathContainsPoint(fill.path, nullptr, CGPointZero, false));
    XCTAssertEqual(fill.shadowOpacity, 0.f);

    DisplayList empty;
    [applier applyDisplayList:&empty];
    XCTAssertEqual(view.layer.sublayers.count, 0u);
  }
}

- (void)testBoxShadowInsetAndOutsetPaths {
  for (bool inset : {false, true}) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:nil];
    DisplayList list;
    AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
    AppendBegin(list, 2, kViewType, 7, 9, 60, 20);
    AppendRecordBox(list, 10, 10, 60, 20);
    AppendRecordBox(list, 15, 15, 50, 10);
    AppendBoxShadow(list, 1, 0, inset);
    AppendEnd(list);
    AppendEnd(list);
    [applier applyDisplayList:&list];
    CALayer *shadow = view.layer.sublayers.firstObject.sublayers.firstObject;
    XCTAssertNotNil(shadow);
    XCTAssertTrue(CGRectEqualToRect(shadow.frame, CGRectMake(17, 19, 60, 20)));
    XCTAssertTrue(CGSizeEqualToSize(shadow.shadowOffset, CGSizeZero));
    XCTAssertEqual(shadow.shadowRadius, 5.f);
    XCTAssertEqualWithAccuracy(CGColorGetAlpha(shadow.shadowColor), 128.f / 255.f, 0.001f);
    XCTAssertEqual(CGPathContainsPoint(shadow.shadowPath, nullptr, CGPointMake(30, 10), false),
                   !inset);
    XCTAssertEqual(CGPathContainsPoint(shadow.shadowPath, nullptr, CGPointMake(1, 1), false),
                   inset);
    CAShapeLayer *mask = (CAShapeLayer *)shadow.mask;
    CGPoint center = CGPointMake(30 - mask.frame.origin.x, 10 - mask.frame.origin.y);
    XCTAssertEqual(CGPathContainsPoint(mask.path, nullptr, center, !inset), inset);
  }
}

- (void)testBoxShadowHostDecorationSurvivesClipAndUpdates {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
  [parent addSubview:view];
  [view createRendererWithSign:1 andContext:nil];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 0, 0, 100, 80);
  AppendRecordBox(list, -5, -5, 110, 90);
  AppendBoxShadow(list, 1, 0, false);
  AppendBoxShadow(list, 1, 0, false, 0);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];
  XCTAssertEqual(parent.layer.sublayers.count, 3u);
  XCTAssertEqual(parent.layer.sublayers.lastObject, view.layer);
  CALayer *first = parent.layer.sublayers[0];
  XCTAssertTrue(CGRectEqualToRect(first.frame, view.frame));
  XCTAssertEqual(first.sublayers.firstObject.shadowRadius, 5.f);
  XCTAssertEqual(parent.layer.sublayers[1].sublayers.firstObject.shadowRadius, 0.f);
  view.layer.masksToBounds = YES;
  XCTAssertEqual(first.superlayer, parent.layer);
  [applier applyDisplayList:&list];
  XCTAssertNil(first.superlayer);
  XCTAssertEqual(parent.layer.sublayers.count, 3u);
}

- (void)testBoxShadowHostDecorationKeepsViewportCoordinatesAfterScrolling {
  for (int mode = 0; mode < 3; ++mode) {
    UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
    LynxMockScrollView *view =
        [[LynxMockScrollView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
    view.contentSize = CGSizeMake(200, 400);
    [parent addSubview:view];
    [view createRendererWithSign:1 andContext:nil];
    LynxRenderer *renderer = view.renderer;
    DisplayList list;
    AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
    AppendRecordBox(list, 2, 3, 96, 74);
    AppendRecordBox(list, 5, 6, mode == 2 ? 0 : 90, 68);
    AppendBoxShadow(list, 1, 0, mode != 0);
    AppendEnd(list);
    [renderer updateDisplayList:&list];
    CALayer *container = parent.layer.sublayers.firstObject;
    CALayer *drawing = container.sublayers.firstObject;
    CGRect initialRect = [drawing convertRect:drawing.bounds toLayer:parent.layer];

    // UIScrollView represents contentOffset through its bounds origin.
    view.contentOffset = CGPointMake(7, 40);
    SubtreeProperty opacity;
    opacity.type = DisplayListSubtreePropertyOpType::kOpacity;
    opacity.data.opacity = 0.8f;
    [renderer applySubtreeProperties:&opacity count:1];
    XCTAssertTrue(CGPointEqualToPoint(container.bounds.origin, CGPointZero));
    XCTAssertEqualWithAccuracy(container.opacity, 0.8f, 0.001f);
    XCTAssertTrue(
        CGRectEqualToRect([drawing convertRect:drawing.bounds toLayer:parent.layer], initialRect));

    [renderer updateDisplayList:&list];
    XCTAssertNil(container.superlayer);
    container = parent.layer.sublayers.firstObject;
    drawing = container.sublayers.firstObject;
    XCTAssertEqual(parent.layer.sublayers.count, 2u);
    XCTAssertTrue(CGPointEqualToPoint(container.bounds.origin, CGPointZero));
    XCTAssertEqualWithAccuracy(container.opacity, 0.8f, 0.001f);
    XCTAssertTrue(
        CGRectEqualToRect([drawing convertRect:drawing.bounds toLayer:parent.layer], initialRect));
  }
}

- (void)testInitWithView {
  id mockView = OCMProtocolMock(@protocol(LynxRendererHost));
  id mockContext = OCMClassMock([LynxRendererContext class]);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:mockView
                                                                      andContext:mockContext];
  XCTAssertNotNil(applier);
}

- (void)testApplyDisplayListWithNullInputs {
  id mockView = OCMProtocolMock(@protocol(LynxRendererHost));
  id mockContext = OCMClassMock([LynxRendererContext class]);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:mockView
                                                                      andContext:mockContext];

  [applier applyDisplayList:nullptr];
  // Should not crash

  LynxDisplayListApplier *nullViewApplier =
      [[LynxDisplayListApplier alloc] initWithView:nil andContext:mockContext];
  DisplayList list;
  [nullViewApplier applyDisplayList:&list];
  // Should not crash
}

- (void)testProcessContentOperations {
  // Setup Mock View and Layer
  // We use LynxMockView to ensure it responds to 'renderer' (from protocol) and
  // 'layer'/'subviews' (from UIView)
  id mockUIView = OCMClassMock([LynxMockView class]);
  id mockLayer = OCMClassMock([CALayer class]);
  id mockRenderer = OCMClassMock([LynxRenderer class]);
  id mockContext = OCMClassMock([LynxRendererContext class]);

  // Stub properties
  [[[mockUIView stub] andReturn:mockLayer] layer];
  [[[mockUIView stub] andReturn:mockRenderer] renderer];

  // Stub subviews for kDrawView
  id mockSubView = OCMClassMock([UIView class]);
  id mockSubLayer = OCMClassMock([CALayer class]);
  [[[mockSubView stub] andReturn:mockSubLayer] layer];
  [[[mockUIView stub] andReturn:@[ mockSubView ]] subviews];

  // Stub Renderer Sign
  // [[_view renderer] sign]
  [OCMStub([(LynxRenderer *)mockRenderer sign]) andReturnValue:OCMOCK_VALUE((int32_t)1)];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:mockUIView
                                                                      andContext:mockContext];

  // Construct DisplayList
  DisplayList list;

  // 1. kBegin
  // int_count=2 (sign and type), float_count=4 (x, y, w, h)
  // Logic: if (sign_arg != renderer_sign) -> record_offset = true
  // Renderer sign is 1. We pass 2. 2 != 1 -> true.
  // Offsets updated by x, y.
  AppendBegin(list, 2, kViewType, 10.0f, 20.0f, 100.0f, 100.0f);

  // 2. kRecordBox
  AppendRecordBox(list, 0.0f, 0.0f, 50.0f, 50.0f);

  // 3. kFill
  // argb = 0xFF0000FF (Red=0, Green=0, Blue=255, Alpha=1.0)
  AppendFill(list, 0xFF0000FF, 0);

  // Expectation: A layer should be added at the bottom of the host layer tree.
  [[mockLayer expect] insertSublayer:[OCMArg any] atIndex:0];

  // 4. kDrawView
  // Should update _refLayer to mockSubView.layer
  AppendDrawView(list, 123, 10.0f, 20.0f);

  // 5. Another kRecordBox and kFill to test _refLayer logic
  // This time _refLayer should be mockSubView.layer
  AppendRecordBox(list, 5.0f, 5.0f, 10.0f, 10.0f);
  AppendFill(list, 0xFF00FF00, 1);

  // Expectation: insertSublayer:newLayer above:mockSubLayer
  [[mockLayer expect] insertSublayer:[OCMArg any] above:mockSubLayer];

  // 6. kEnd
  AppendEnd(list);

  [applier applyDisplayList:&list];

  [mockLayer verify];
}

- (void)testProcessContentOperationsWithTODOs {
  id mockUIView = OCMClassMock([LynxMockView class]);
  id mockContext = OCMClassMock([LynxRendererContext class]);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:mockUIView
                                                                      andContext:mockContext];

  DisplayList list;
  // kText, kImage, kBorder should be handled gracefully
  AppendText(list, 0, 0);
  AppendImage(list, 0, 0);
  AppendBorder(list, 0, 0);

  [applier applyDisplayList:&list];
  // Verify no crash
}

- (void)testDrawViewUpdatesOnlyChangedOffsetWithoutReapplyingCurrentOffset {
  LynxMockView *host = [[LynxMockView alloc] initWithRendererContext:nil];
  [host createRendererWithSign:1 andContext:nil];
  LynxMockView *child = [[LynxMockView alloc] initWithRendererContext:nil];
  child.frame = CGRectMake(1.0f, 2.0f, 12.0f, 13.0f);
  LynxCountingRenderer *childRenderer = [[LynxCountingRenderer alloc] initWithRenderHost:child
                                                                                 andSign:2
                                                                              andContext:nil];
  child.renderer = childRenderer;
  [host addSubview:child];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendBegin(list, 3, kViewType, 10.0f, 20.0f, 50.0f, 50.0f);
  AppendDrawView(list, 2, 15.0f, 26.0f);
  AppendEnd(list);
  AppendEnd(list);

  [applier applyDisplayList:&list];
  [applier applyDisplayList:&list];

  XCTAssertTrue(CGRectEqualToRect(child.frame, CGRectMake(15.0f, 26.0f, 12.0f, 13.0f)));
  XCTAssertEqual(childRenderer.setFrameCount, 1);
}

- (void)testDrawViewUsesTopLeftAnchorForTransformedChild {
  LynxMockView *host = [[LynxMockView alloc] initWithRendererContext:nil];
  [host createRendererWithSign:1 andContext:nil];
  LynxMockView *child = [[LynxMockView alloc] initWithRendererContext:nil];
  child.frame = CGRectMake(1.0f, 2.0f, 12.0f, 13.0f);
  child.layer.anchorPoint = CGPointMake(0.5f, 0.5f);
  child.layer.transform = CATransform3DMakeScale(2.0f, 2.0f, 1.0f);
  LynxCountingRenderer *childRenderer = [[LynxCountingRenderer alloc] initWithRenderHost:child
                                                                                 andSign:2
                                                                              andContext:nil];
  child.renderer = childRenderer;
  [host addSubview:child];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendDrawView(list, 2, 15.0f, 26.0f);
  AppendEnd(list);

  [applier applyDisplayList:&list];
  [applier applyDisplayList:&list];

  XCTAssertTrue(CGPointEqualToPoint(child.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(child.layer.position, CGPointMake(15.0f, 26.0f)));
  XCTAssertTrue(CGSizeEqualToSize(child.layer.bounds.size, CGSizeMake(12.0f, 13.0f)));
  XCTAssertEqual(childRenderer.setFrameCount, 1);
}

- (void)testDrawViewUpdatesLegacyViewOffset {
  LynxMockView *host = [[LynxMockView alloc] initWithRendererContext:nil];
  [host createRendererWithSign:1 andContext:nil];
  UIView *child = [[UIView alloc] initWithFrame:CGRectMake(1.0f, 2.0f, 12.0f, 13.0f)];
  child.lynxSign = @2;
  [host addSubview:child];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendDrawView(list, 2, 15.0f, 26.0f);
  AppendEnd(list);

  [applier applyDisplayList:&list];
  [applier applyDisplayList:&list];

  XCTAssertTrue(CGRectEqualToRect(child.frame, CGRectMake(15.0f, 26.0f, 12.0f, 13.0f)));
}

- (void)testDrawViewPreservesAnchorForTransformedLegacyView {
  LynxMockView *host = [[LynxMockView alloc] initWithRendererContext:nil];
  [host createRendererWithSign:1 andContext:nil];
  UIView *child = [[UIView alloc] initWithFrame:CGRectMake(1.0f, 2.0f, 12.0f, 13.0f)];
  child.lynxSign = @2;
  child.layer.anchorPoint = CGPointMake(0.5f, 0.5f);
  child.layer.transform = CATransform3DMakeScale(2.0f, 2.0f, 1.0f);
  [host addSubview:child];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendDrawView(list, 2, 15.0f, 26.0f);
  AppendEnd(list);

  [applier applyDisplayList:&list];
  [applier applyDisplayList:&list];

  XCTAssertTrue(CGPointEqualToPoint(child.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGPointEqualToPoint(child.layer.position, CGPointMake(21.0f, 32.5f)));
  XCTAssertTrue(CGSizeEqualToSize(child.layer.bounds.size, CGSizeMake(12.0f, 13.0f)));
}

- (void)testNestedTextContentOffsetAlignsTextLayerWithInlineView {
  LynxMockView *host = [[LynxMockView alloc] initWithRendererContext:nil];
  [host createRendererWithSign:1 andContext:nil];
  LynxMockView *inlineView = [[LynxMockView alloc] initWithRendererContext:nil];
  inlineView.frame = CGRectMake(0.0f, 0.0f, 58.0f, 16.0f);
  [inlineView createRendererWithSign:2 andContext:nil];
  [host addSubview:inlineView];

  id mockTextRenderer = OCMClassMock([LynxTextRenderer class]);
  id mockTextRenderManager = OCMClassMock([LynxTextRenderManager class]);
  OCMStub([mockTextRenderManager takeTextRender:1]).andReturn(mockTextRenderer);
  id mockContext = OCMClassMock([LynxRendererContext class]);
  OCMStub([mockContext textRenderManager]).andReturn(mockTextRenderManager);

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:mockContext];
  DisplayList list;
  AppendBegin(list, 1, static_cast<int32_t>(PlatformRendererType::kText), 12.0f, 14.0f, 200.0f,
              40.0f);
  AppendBegin(list, 1, static_cast<int32_t>(PlatformRendererType::kText), 8.0f, 6.0f, 184.0f,
              28.0f);
  AppendRecordBox(list, 0.0f, 0.0f, 184.0f, 28.0f);
  AppendText(list, 1, 0);
  AppendEnd(list);
  AppendDrawView(list, 2, 8.0f, 6.0f);
  AppendEnd(list);

  [applier applyDisplayList:&list];

  CALayer *textLayer = host.layer.sublayers.firstObject;
  XCTAssertNotNil(textLayer);
  XCTAssertTrue(CGRectEqualToRect(textLayer.frame, CGRectMake(8.0f, 6.0f, 184.0f, 28.0f)));
  XCTAssertTrue(CGRectEqualToRect(inlineView.frame, CGRectMake(8.0f, 6.0f, 58.0f, 16.0f)));
}

- (void)testProcessContentOperationsWithUnknownOp {
  id mockUIView = OCMClassMock([LynxMockView class]);
  id mockContext = OCMClassMock([LynxRendererContext class]);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:mockUIView
                                                                      andContext:mockContext];

  DisplayList list;
  // Add an unknown operation type to hit the default case
  // Assuming 9999 is not a valid op type
  DisplayListItem item;
  item.type = static_cast<DisplayListOpType>(9999);
  list.AppendItem(item);

  [applier applyDisplayList:&list];
  // Verify no crash
}

- (void)testProcessContentOperationsWithLinearGradientKeepsFollowingOpsAligned {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendRecordBox(list, 10.0f, 12.0f, 80.0f, 60.0f);

  lynx::base::Vector<uint32_t> colors;
  colors.push_back(0xFFFF0000);
  colors.push_back(0xFF0000FF);
  lynx::base::Vector<float> stops;
  stops.push_back(0.0f);
  stops.push_back(1.0f);
  list.AddLinearGradient(90.0f, colors, stops, 0, 1, 1, 1);

  AppendRecordBox(list, 5.0f, 6.0f, 10.0f, 12.0f);
  AppendFill(list, 0xFF00FF00, 2);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 2u);
  CALayer *gradientLayer = view.layer.sublayers[0];
  CALayer *fillLayer = view.layer.sublayers[1];

  XCTAssertEqualWithAccuracy(gradientLayer.frame.origin.x, 10.0f, 0.001f);
  XCTAssertEqualWithAccuracy(gradientLayer.frame.origin.y, 12.0f, 0.001f);
  XCTAssertEqualWithAccuracy(gradientLayer.frame.size.width, 80.0f, 0.001f);
  XCTAssertEqualWithAccuracy(gradientLayer.frame.size.height, 60.0f, 0.001f);
  XCTAssertFalse([gradientLayer isKindOfClass:[CAReplicatorLayer class]]);
  XCTAssertTrue(gradientLayer.masksToBounds);
  XCTAssertTrue([gradientLayer.sublayers.firstObject isKindOfClass:[CAGradientLayer class]]);

  XCTAssertTrue(CGRectEqualToRect(fillLayer.frame, CGRectMake(5, 6, 10, 12)));
}

- (void)testProcessContentOperationsWithLinearGradientInvalidIndexKeepsFollowingOpsAligned {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);

  lynx::base::Vector<uint32_t> colors;
  colors.push_back(0xFFFF0000);
  colors.push_back(0xFF0000FF);
  lynx::base::Vector<float> stops;
  stops.push_back(0.0f);
  stops.push_back(1.0f);
  list.AddLinearGradient(90.0f, colors, stops, 0, 99, 1, 1);

  AppendRecordBox(list, 5.0f, 6.0f, 10.0f, 12.0f);
  AppendFill(list, 0xFF00FF00, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *fillLayer = view.layer.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(fillLayer.frame, CGRectMake(5, 6, 10, 12)));
}

- (void)testGradientRingMaskUsesLocalCoordinatesAndDoesNotSurviveReplacement {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];
  DisplayList list;
  const float outer[] = {8, 8, 12, 12, 16, 16, 4, 4};
  const float inner[] = {4, 4, 8, 8, 12, 12, 0, 0};
  AppendRecordBox(list, 10, 12, 80, 60, true, outer);
  AppendRecordBox(list, 14, 16, 72, 52, true, inner);
  list.AddLinearGradient(90, {0x80ff0000, 0x800000ff}, {0, 1}, 0, 0, 1, 1, 1);
  [applier applyDisplayList:&list];
  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *gradient = view.layer.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(gradient.frame, CGRectMake(10, 12, 80, 60)));
  CAShapeLayer *mask = (CAShapeLayer *)gradient.mask;
  XCTAssertTrue([mask isKindOfClass:CAShapeLayer.class]);
  XCTAssertEqualObjects(mask.fillRule, kCAFillRuleEvenOdd);
  XCTAssertFalse(CGPathContainsPoint(mask.path, nullptr, CGPointMake(40, 30), true));
  XCTAssertTrue(CGPathContainsPoint(mask.path, nullptr, CGPointMake(40, 2), true));
  XCTAssertFalse(CGPathContainsPoint(mask.path, nullptr, CGPointMake(0, 0), true));

  DisplayList replacement;
  AppendRecordBox(replacement, 10, 12, 80, 60);
  replacement.AddLinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, 0, 0, 1, 1);
  [applier applyDisplayList:&replacement];
  XCTAssertNil(gradient.superlayer);
  XCTAssertEqual(view.layer.sublayers.count, 1u);
  XCTAssertNil(view.layer.sublayers.firstObject.mask);
}

- (void)testForegroundAfterNativeChildStaysAboveContentAndResetsForDecorationOnlyList {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  UIView *child = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
  child.lynxSign = @2;
  [host addSubview:child];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 0, 0, 100, 80);
  AppendRecordBox(list, 4, 4, 92, 72);
  AppendFill(list, 0xff0000ff, 0);
  AppendDrawView(list, 2);
  list.AddLinearGradient(90, {0x80ff0000, 0x800000ff}, {0, 1}, 0, 0, 1, 1, 1);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  XCTAssertEqual(parent.layer.sublayers.count, 2u);
  XCTAssertEqual(parent.layer.sublayers.lastObject, host.layer);
  XCTAssertEqual(host.layer.sublayers.count, 2u);
  XCTAssertEqual(host.layer.sublayers.firstObject, child.layer);
  XCTAssertNotNil(host.layer.sublayers.lastObject.mask);

  DisplayList decorations;
  AppendBegin(decorations, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(decorations, 0, 0, 100, 80);
  decorations.AddLinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, 0, 0, 1, 1);
  AppendEnd(decorations);
  [applier applyDisplayList:&decorations];
  XCTAssertEqual(host.layer.sublayers.count, 1u);
  XCTAssertEqual(host.layer.sublayers.firstObject, child.layer);
  XCTAssertEqual(parent.layer.sublayers.count, 2u);
  XCTAssertEqual(parent.layer.sublayers.lastObject, host.layer);
}

- (void)testForegroundFollowsFlattenedChildFill {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:parent.bounds];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 0, 0, 100, 80);
  AppendBegin(list, 2, kViewType, 0, 0, 100, 80);
  AppendFill(list, 0xff00ff00, 0);
  AppendEnd(list);
  list.AddLinearGradient(90, {0x80ff0000, 0x800000ff}, {0, 1}, 0, 0, 1, 1);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  XCTAssertEqual(parent.layer.sublayers.count, 1u);
  XCTAssertEqual(host.layer.sublayers.count, 2u);
  XCTAssertTrue(CGColorEqualToColor(host.layer.sublayers.firstObject.backgroundColor,
                                    UIColor.greenColor.CGColor));
  XCTAssertTrue([host.layer.sublayers.lastObject isKindOfClass:CAGradientLayer.class]);
}

- (void)testProcessContentOperationsWithLinearGradientRoundedClipAppliesMask {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  float radii[] = {4.0f, 4.0f, 8.0f, 8.0f, 12.0f, 12.0f, 16.0f, 16.0f};
  AppendRecordBox(list, 10.0f, 12.0f, 80.0f, 60.0f, true, radii);

  lynx::base::Vector<uint32_t> colors;
  colors.push_back(0xFFFF0000);
  colors.push_back(0xFF0000FF);
  lynx::base::Vector<float> stops;
  stops.push_back(0.0f);
  stops.push_back(1.0f);
  list.AddLinearGradient(90.0f, colors, stops, 0, 1, 1, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *gradientLayer = view.layer.sublayers.firstObject;
  XCTAssertNotNil(gradientLayer.mask);
  XCTAssertTrue([gradientLayer.mask isKindOfClass:[CAShapeLayer class]]);
  XCTAssertTrue(((CAShapeLayer *)gradientLayer.mask).path != nil);
}

- (void)testConicGradientUsesTileCoordinatesAndClipsSeparately {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 80)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];
  DisplayList list;
  AppendRecordBox(list, 0, 0, 120, 60);
  float radii[] = {4, 4, 8, 8, 12, 12, 16, 16};
  AppendRecordBox(list, 10, 12, 80, 40, true, radii);
  list.AddConicGradient(30, 45, 90, {0xffff0000, 0xff0000ff}, {0, 1}, 0, 1,
                        LynxBackgroundRepeatNoRepeat, LynxBackgroundRepeatNoRepeat);
  [applier applyDisplayList:&list];

  CALayer *clip = view.layer.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(clip.frame, CGRectMake(10, 12, 80, 40)));
  XCTAssertFalse([clip isKindOfClass:[CAReplicatorLayer class]]);
  XCTAssertNotNil(clip.mask);
  CAGradientLayer *paint = (CAGradientLayer *)clip.sublayers.firstObject;
  XCTAssertTrue([paint isKindOfClass:[CAGradientLayer class]]);
  if (@available(iOS 12.0, *)) {
    XCTAssertEqualObjects(paint.type, kCAGradientLayerConic);
  }
  XCTAssertEqualWithAccuracy(paint.startPoint.x, 0.25, 0.001);
  XCTAssertEqualWithAccuracy(paint.startPoint.y, 0.75, 0.001);
  XCTAssertGreaterThan(paint.endPoint.x, paint.startPoint.x);
  XCTAssertEqualWithAccuracy(paint.endPoint.y, paint.startPoint.y, 0.001);
}

- (void)testProcessContentOperationsWithRadialGradient {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  float radii[] = {4.0f, 4.0f, 8.0f, 8.0f, 12.0f, 12.0f, 16.0f, 16.0f};
  AppendRecordBox(list, 10.0f, 12.0f, 80.0f, 60.0f, true, radii);
  lynx::base::Vector<uint32_t> colors{0xFFFF0000, 0xFF0000FF};
  lynx::base::Vector<float> stops{0.0f, 1.0f};
  list.AddRadialGradient(50.0f, 50.0f, 70.0f, 70.0f, colors, stops, 0, 1, 1, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *gradientLayer = view.layer.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(gradientLayer.frame, CGRectMake(10, 12, 80, 60)));
  XCTAssertFalse([gradientLayer isKindOfClass:[CAReplicatorLayer class]]);
  XCTAssertNotNil(gradientLayer.mask);
  CAGradientLayer *radialLayer = (CAGradientLayer *)gradientLayer.sublayers.firstObject;
  XCTAssertTrue([radialLayer isKindOfClass:[CAGradientLayer class]]);
  XCTAssertEqualObjects(radialLayer.type, kCAGradientLayerRadial);
}

- (void)testProcessContentOperationsWithZeroRadiusRadialGradient {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  lynx::base::Vector<uint32_t> colors{0xFFFF0000, 0xFF0000FF};
  lynx::base::Vector<float> stops{0.0f, 1.0f};
  list.AddRadialGradient(0.0f, 50.0f, 0.0f, 50.0f, colors, stops, 0, 1, 1, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CAGradientLayer *radialLayer = (CAGradientLayer *)view.layer.sublayers.firstObject;
  XCTAssertTrue([radialLayer isKindOfClass:[CAGradientLayer class]]);
  XCTAssertEqual(radialLayer.sublayers.count, 0u);
  XCTAssertEqualObjects(radialLayer.type, kCAGradientLayerRadial);
}

- (void)testGradientRepeatDirectionsCreateMinimalReplicatorLayers {
  for (int gradientKind : {0, 1, 2}) {
    for (BOOL repeatX : {NO, YES}) {
      for (BOOL repeatY : {NO, YES}) {
        LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
        LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                            andContext:nil];
        DisplayList list;
        AppendRecordBox(list, 5.0f, 6.0f, 20.0f, 16.0f);
        AppendRecordBox(list, 2.0f, 3.0f, 80.0f, 64.0f);
        lynx::base::Vector<uint32_t> colors{0xFFFF0000, 0xFF0000FF};
        lynx::base::Vector<float> stops{0.0f, 1.0f};
        const int32_t rx = repeatX ? LynxBackgroundRepeatRepeat : LynxBackgroundRepeatNoRepeat;
        const int32_t ry = repeatY ? LynxBackgroundRepeatRepeat : LynxBackgroundRepeatNoRepeat;
        if (gradientKind == 1) {
          list.AddRadialGradient(10.0f, 8.0f, 10.0f, 8.0f, colors, stops, 0, 1, rx, ry);
        } else if (gradientKind == 2) {
          list.AddConicGradient(10.0f, 8.0f, 90.0f, colors, stops, 0, 1, rx, ry);
        } else {
          list.AddLinearGradient(90.0f, colors, stops, 0, 1, rx, ry);
        }
        [applier applyDisplayList:&list];

        XCTAssertEqual(view.layer.sublayers.count, 1u);
        CALayer *root = view.layer.sublayers.firstObject;
        XCTAssertTrue(CGRectEqualToRect(root.frame, CGRectMake(2, 3, 80, 64)));
        XCTAssertTrue(root.masksToBounds);

        CAGradientLayer *paint = nil;
        if (repeatX && repeatY) {
          XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
          CAReplicatorLayer *vertical = (CAReplicatorLayer *)root;
          XCTAssertEqual(vertical.instanceCount, 5);
          XCTAssertEqualWithAccuracy(vertical.instanceTransform.m42, 16.0, 0.001);
          CAReplicatorLayer *horizontal = (CAReplicatorLayer *)vertical.sublayers.firstObject;
          XCTAssertTrue([horizontal isKindOfClass:[CAReplicatorLayer class]]);
          XCTAssertEqual(horizontal.instanceCount, 5);
          XCTAssertEqualWithAccuracy(horizontal.instanceTransform.m41, 20.0, 0.001);
          paint = (CAGradientLayer *)horizontal.sublayers.firstObject;
        } else if (repeatX) {
          XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
          CAReplicatorLayer *horizontal = (CAReplicatorLayer *)root;
          XCTAssertEqual(horizontal.instanceCount, 5);
          XCTAssertEqualWithAccuracy(horizontal.instanceTransform.m41, 20.0, 0.001);
          paint = (CAGradientLayer *)horizontal.sublayers.firstObject;
        } else if (repeatY) {
          XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
          CAReplicatorLayer *vertical = (CAReplicatorLayer *)root;
          XCTAssertEqual(vertical.instanceCount, 5);
          XCTAssertEqualWithAccuracy(vertical.instanceTransform.m42, 16.0, 0.001);
          paint = (CAGradientLayer *)vertical.sublayers.firstObject;
        } else {
          XCTAssertFalse([root isKindOfClass:[CAReplicatorLayer class]]);
          XCTAssertFalse([root isKindOfClass:[CAGradientLayer class]]);
          paint = (CAGradientLayer *)root.sublayers.firstObject;
        }

        XCTAssertTrue([paint isKindOfClass:[CAGradientLayer class]]);
        XCTAssertEqual(paint.sublayers.count, 0u);
        XCTAssertEqual(paint.colors.count, 2u);
        if (gradientKind == 1) {
          XCTAssertEqualObjects(paint.type, kCAGradientLayerRadial);
        } else if (gradientKind == 2) {
          if (@available(iOS 12.0, *)) {
            XCTAssertEqualObjects(paint.type, kCAGradientLayerConic);
          }
        } else {
          XCTAssertEqualObjects(paint.type, kCAGradientLayerAxial);
        }
        XCTAssertEqualWithAccuracy(paint.frame.origin.x, repeatX ? -17.0 : 3.0, 0.001);
        XCTAssertEqualWithAccuracy(paint.frame.origin.y, repeatY ? -13.0 : 3.0, 0.001);
        XCTAssertEqualWithAccuracy(paint.frame.size.width, 20.0, 0.001);
        XCTAssertEqualWithAccuracy(paint.frame.size.height, 16.0, 0.001);
      }
    }
  }
}

- (void)testGradientDefaultRepeatCoveringClipBoxSkipsReplicatorLayers {
  for (BOOL isRadial : {NO, YES}) {
    // 1. originBox == clipBox with CSS default repeat: single CAGradientLayer, 0 replicators.
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 120, 80)];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:nil];
    DisplayList list;
    AppendRecordBox(list, 10.0f, 12.0f, 100.0f, 60.0f);
    lynx::base::Vector<uint32_t> colors{0xFFFF0000, 0xFF00FF00, 0xFF0000FF};
    lynx::base::Vector<float> stops{0.2f, 0.1f, 1.0f};
    if (isRadial) {
      list.AddRadialGradient(50.0f, 30.0f, 50.0f, 30.0f, colors, stops, 0, 0,
                             LynxBackgroundRepeatRepeat, LynxBackgroundRepeatRepeat);
    } else {
      list.AddLinearGradient(45.0f, colors, stops, 0, 0, LynxBackgroundRepeatRepeat,
                             LynxBackgroundRepeatRepeat);
    }
    [applier applyDisplayList:&list];

    XCTAssertEqual(view.layer.sublayers.count, 1u);
    CAGradientLayer *paint = (CAGradientLayer *)view.layer.sublayers.firstObject;
    XCTAssertTrue([paint isKindOfClass:[CAGradientLayer class]]);
    XCTAssertEqual(paint.sublayers.count, 0u);
    XCTAssertTrue(CGRectEqualToRect(paint.frame, CGRectMake(10, 12, 100, 60)));
    XCTAssertEqual(paint.colors.count, 3u);
    XCTAssertEqual(paint.locations.count, 3u);
    XCTAssertEqualWithAccuracy(paint.locations[0].doubleValue, 0.2, 0.001);
    XCTAssertEqualWithAccuracy(paint.locations[1].doubleValue, 0.2, 0.001);
    XCTAssertEqualWithAccuracy(paint.locations[2].doubleValue, 1.0, 0.001);
    if (!isRadial) {
      // 45 deg on 100x60: halfDx = 10/17, halfDy = -6/17.
      XCTAssertEqualWithAccuracy(paint.startPoint.x, 0.5 - 10.0 / 17.0, 0.001);
      XCTAssertEqualWithAccuracy(paint.startPoint.y, 0.5 + 6.0 / 17.0, 0.001);
      XCTAssertEqualWithAccuracy(paint.endPoint.x, 0.5 + 10.0 / 17.0, 0.001);
      XCTAssertEqualWithAccuracy(paint.endPoint.y, 0.5 - 6.0 / 17.0, 0.001);
    } else {
      XCTAssertEqualWithAccuracy(paint.startPoint.x, 0.5, 0.001);
      XCTAssertEqualWithAccuracy(paint.startPoint.y, 0.5, 0.001);
      XCTAssertEqualWithAccuracy(paint.endPoint.x, 1.0, 0.001);
      XCTAssertEqualWithAccuracy(paint.endPoint.y, 1.0, 0.001);
    }

    // 2. originBox strictly larger than and covering clipBox with default repeat: plain clip
    // layer + CAGradientLayer, 0 replicators.
    DisplayList oversized;
    AppendRecordBox(oversized, 0.0f, 0.0f, 100.0f, 80.0f);
    AppendRecordBox(oversized, 10.0f, 12.0f, 80.0f, 50.0f);
    if (isRadial) {
      oversized.AddRadialGradient(50.0f, 40.0f, 50.0f, 40.0f, colors, stops, 0, 1,
                                  LynxBackgroundRepeatRepeat, LynxBackgroundRepeatRepeat);
    } else {
      oversized.AddLinearGradient(90.0f, colors, stops, 0, 1, LynxBackgroundRepeatRepeat,
                                  LynxBackgroundRepeatRepeat);
    }
    [applier applyDisplayList:&oversized];

    XCTAssertEqual(view.layer.sublayers.count, 1u);
    CALayer *clip = view.layer.sublayers.firstObject;
    XCTAssertFalse([clip isKindOfClass:[CAReplicatorLayer class]]);
    XCTAssertTrue(clip.masksToBounds);
    XCTAssertTrue(CGRectEqualToRect(clip.frame, CGRectMake(10, 12, 80, 50)));
    CAGradientLayer *childPaint = (CAGradientLayer *)clip.sublayers.firstObject;
    XCTAssertTrue([childPaint isKindOfClass:[CAGradientLayer class]]);
    XCTAssertTrue(CGRectEqualToRect(childPaint.frame, CGRectMake(-10, -12, 100, 80)));
  }
}

- (void)testProcessContentOperationsWithClipRectPartial {
  // Clip rect not equal to view bounds, should use mask
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];

  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendClipRect(list, 10.0f, 10.0f, 50.0f, 50.0f);

  [applier applyDisplayList:&list];

  XCTAssertTrue([view.layer.mask isKindOfClass:[CAShapeLayer class]]);
  CAShapeLayer *maskLayer = (CAShapeLayer *)view.layer.mask;
  XCTAssertTrue(CGRectEqualToRect(maskLayer.frame, view.bounds));
  XCTAssertTrue(
      CGRectEqualToRect(CGPathGetBoundingBox(maskLayer.path), CGRectMake(10, 10, 50, 50)));
  XCTAssertFalse(view.layer.masksToBounds);
}

- (void)testProcessContentOperationsWithClipRectFullView {
  // Clip rect equal to view bounds, should set cornerRadius and masksToBounds
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendClipRect(list, 0.0f, 0.0f, 100.0f, 100.0f);

  [applier applyDisplayList:&list];

  XCTAssertTrue(view.layer.masksToBounds);
}

- (void)testProcessContentOperationsWithClipRectRoundedFullView {
  // Rounded clip rect equal to view bounds, should set cornerRadius
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {10.0f, 10.0f, 10.0f, 10.0f, 10.0f, 10.0f, 10.0f, 10.0f};
  AppendClipRect(list, 0.0f, 0.0f, 100.0f, 100.0f, true, radii);

  [applier applyDisplayList:&list];

  XCTAssertEqualWithAccuracy(view.layer.cornerRadius, 10.0f, 0.001f);
  XCTAssertTrue(view.layer.masksToBounds);
}

- (void)testScopedClipContainsCSSBackgroundAndChildButNotEarlierShadow {
  for (bool gradient : {false, true}) {
    UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
    LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
    [host createRendererWithSign:1 andContext:nil];
    [parent addSubview:host];
    UIView *child = [[UIView alloc] initWithFrame:host.bounds];
    child.lynxSign = @2;
    [host addSubview:child];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                        andContext:nil];
    DisplayList list;
    AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
    AppendRecordBox(list, 0, 0, 100, 80);
    AppendRecordBox(list, -5, -5, 110, 90);
    AppendBoxShadow(list, 1, 0, false);
    const float radii[] = {12, 12, 12, 12, 12, 12, 12, 12};
    AppendClipRect(list, 0, 0, 100, 80, true, radii);
    // CSS paint has a rectangular box: the preceding clip alone supplies its rounded shape.
    if (gradient) {
      list.AddLinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, 0, 0,
                             LynxBackgroundRepeatNoRepeat, LynxBackgroundRepeatNoRepeat);
    } else {
      AppendFill(list, 0xffff0000, 0);
    }
    AppendDrawView(list, 2);
    AppendEnd(list);
    [applier applyDisplayList:&list];
    host.alpha = 0.5;
    [applier syncHostDecorationLayers];

    XCTAssertEqual(parent.layer.sublayers.count, 2u);
    XCTAssertEqual(parent.layer.sublayers.lastObject, host.layer);
    CALayer *shadow = parent.layer.sublayers.firstObject;
    XCTAssertEqual(shadow.superlayer, parent.layer);
    XCTAssertNil(shadow.mask);
    XCTAssertFalse(shadow.masksToBounds);
    XCTAssertEqual(shadow.sublayers.firstObject.shadowRadius, 5.f);
    XCTAssertEqualWithAccuracy(shadow.opacity, 0.5, 0.001);
    XCTAssertTrue(CGRectEqualToRect(shadow.frame, host.frame));

    XCTAssertEqual(host.layer.sublayers.count, 2u);
    CALayer *background = host.layer.sublayers.firstObject;
    XCTAssertEqual(background.superlayer, host.layer);
    XCTAssertEqual(host.layer.sublayers.lastObject, child.layer);
    XCTAssertTrue(CGRectEqualToRect(background.frame, host.bounds));
    XCTAssertEqual(background.opacity, 1.f);  // Host opacity applies once, through ancestry.
    XCTAssertNil(background.mask);
    XCTAssertEqual(background.cornerRadius, 0.f);
    XCTAssertNil(host.layer.mask);
    XCTAssertTrue(host.layer.masksToBounds);
    XCTAssertEqual(host.layer.cornerRadius, 12.f);
    if (gradient) {
      CAGradientLayer *paint = (CAGradientLayer *)background;
      XCTAssertTrue([paint isKindOfClass:CAGradientLayer.class]);
      XCTAssertEqual(paint.sublayers.count, 0u);
      XCTAssertEqual(paint.colors.count, 2u);
    } else {
      XCTAssertTrue(CGColorEqualToColor(background.backgroundColor, UIColor.redColor.CGColor));
    }
    [applier reset];
    XCTAssertNil(background.superlayer);
    XCTAssertNil(shadow.superlayer);
    XCTAssertEqualObjects(host.layer.sublayers, (@[ child.layer ]));
    XCTAssertEqual(host.layer.cornerRadius, 0.f);
    XCTAssertFalse(host.layer.masksToBounds);
  }
}

- (void)testScopedClipCSSBackgroundMaskUpdatesAndLegacyDecorationPlacementReturns {
  for (bool gradient : {false, true}) {
    UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
    LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
    [host createRendererWithSign:1 andContext:nil];
    [parent addSubview:host];
    UIView *child = [[UIView alloc] initWithFrame:host.bounds];
    child.lynxSign = @2;
    [host addSubview:child];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                        andContext:nil];
    auto appendBackground = [gradient](DisplayList &list) {
      if (gradient) {
        list.AddLinearGradient(90, {0xffff0000, 0xff0000ff}, {0, 1}, 0, 0,
                               LynxBackgroundRepeatNoRepeat, LynxBackgroundRepeatNoRepeat);
      } else {
        AppendFill(list, 0xffff0000, 0);
      }
    };
    CALayer *background = nil;
    CAShapeLayer *mask = nil;
    for (CGFloat width : {100.f, 120.f}) {
      host.frame = CGRectMake(20, 30, width, 80);
      DisplayList list;
      AppendBegin(list, 1, kViewType, 0, 0, width, 80);
      const float radii[] = {12, 12, 8, 8, 4, 4, 16, 16};
      AppendClipRect(list, 5, 7, width - 10, 66, true, radii);
      AppendRecordBox(list, 0, 0, width, 80);
      appendBackground(list);
      AppendDrawView(list, 2);
      AppendEnd(list);
      [applier applyDisplayList:&list];
      [applier syncHostDecorationLayers];
      XCTAssertNil(background.superlayer);
      XCTAssertNotEqual(host.layer.mask, mask);
      background = host.layer.sublayers.firstObject;
      mask = (CAShapeLayer *)host.layer.mask;
      XCTAssertTrue([mask isKindOfClass:CAShapeLayer.class]);
      XCTAssertTrue(CGRectEqualToRect(mask.frame, host.bounds));
      XCTAssertTrue(
          CGRectEqualToRect(CGPathGetBoundingBox(mask.path), CGRectMake(5, 7, width - 10, 66)));
      XCTAssertTrue(CGPathContainsPoint(mask.path, nullptr, CGPointMake(50, 40), false));
      XCTAssertFalse(CGPathContainsPoint(mask.path, nullptr, CGPointMake(6, 8), false));
      XCTAssertFalse(CGPathContainsPoint(mask.path, nullptr, CGPointMake(1, 40), false));
      XCTAssertEqualObjects(parent.layer.sublayers, (@[ host.layer ]));
      XCTAssertEqualObjects(host.layer.sublayers, (@[ background, child.layer ]));
      XCTAssertEqual(background.superlayer, host.layer);
      XCTAssertTrue(CGRectEqualToRect(background.frame, host.bounds));
    }

    // Legacy CSS lists paint decorations before their content clip, not after it.
    DisplayList legacy;
    AppendBegin(legacy, 1, kViewType, 0, 0, 120, 80);
    AppendRecordBox(legacy, 0, 0, 120, 80);
    appendBackground(legacy);
    AppendClipRect(legacy, 0, 0, 120, 80);
    AppendDrawView(legacy, 2);
    AppendEnd(legacy);
    [applier applyDisplayList:&legacy];
    [applier syncHostDecorationLayers];
    XCTAssertNil(background.superlayer);
    XCTAssertNil(host.layer.mask);
    XCTAssertEqual(host.layer.cornerRadius, 0.f);
    XCTAssertTrue(host.layer.masksToBounds);
    XCTAssertEqualObjects(host.layer.sublayers, (@[ child.layer ]));
    XCTAssertEqual(parent.layer.sublayers.count, 2u);
    XCTAssertEqual(parent.layer.sublayers.lastObject, host.layer);
    CALayer *decoration = parent.layer.sublayers.firstObject;
    XCTAssertEqual(decoration.superlayer, parent.layer);
    XCTAssertNil(decoration.mask);
    XCTAssertTrue(CGRectEqualToRect(decoration.frame, host.frame));

    DisplayList empty;
    [applier applyDisplayList:&empty];
    XCTAssertNil(decoration.superlayer);
    XCTAssertEqualObjects(parent.layer.sublayers, (@[ host.layer ]));
    XCTAssertEqualObjects(host.layer.sublayers, (@[ child.layer ]));
    XCTAssertNil(host.layer.mask);
    XCTAssertEqual(host.layer.cornerRadius, 0.f);
    XCTAssertFalse(host.layer.masksToBounds);
  }
}

- (void)testClipRectUniformRadiusInsetOnScrollViewPreservesPreciseMask {
  // A border-inset clip must retain its exact geometry so scroll-view content does not
  // cover the host decoration layer's rounded border corners.
  LynxMockScrollView *view = [[LynxMockScrollView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f};
  AppendClipRect(list, 2.0f, 2.0f, 96.0f, 96.0f, true, radii);

  [applier applyDisplayList:&list];

  XCTAssertEqualWithAccuracy(view.layer.cornerRadius, 0.0f, 0.001f);
  XCTAssertFalse(view.layer.masksToBounds);
  XCTAssertTrue([view.layer.mask isKindOfClass:[CAShapeLayer class]]);
  CAShapeLayer *mask = (CAShapeLayer *)view.layer.mask;
  XCTAssertTrue(CGRectEqualToRect(mask.frame, view.layer.bounds));
  XCTAssertTrue(CGRectEqualToRect(CGPathGetBoundingBox(mask.path), CGRectMake(2, 2, 96, 96)));
}

- (void)testClipRectUniformRadiusInsetOnPlainViewUsesMask {
  // Non-scrollable hosts keep the precise border-inset clip via a mask.
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f, 8.0f};
  AppendClipRect(list, 2.0f, 2.0f, 96.0f, 96.0f, true, radii);

  [applier applyDisplayList:&list];

  XCTAssertEqualWithAccuracy(view.layer.cornerRadius, 0.0f, 0.001f);
  XCTAssertFalse(view.layer.masksToBounds);
  XCTAssertTrue([view.layer.mask isKindOfClass:[CAShapeLayer class]]);
}

- (void)testClipRectNonUniformRadiusOnScrolledScrollViewPinsMaskToViewport {
  // Non-uniform radii still need a CAShapeLayer mask on scrollable hosts. When the
  // display list is applied while the view is already scrolled, the mask frame must
  // cover the current viewport (bounds), not the unscrolled origin.
  LynxMockScrollView *view = [[LynxMockScrollView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  view.contentSize = CGSizeMake(100, 1000);
  view.contentOffset = CGPointMake(0, 100);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {8.0f, 8.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  AppendClipRect(list, 0.0f, 0.0f, 100.0f, 100.0f, true, radii);

  [applier applyDisplayList:&list];

  XCTAssertTrue([view.layer.mask isKindOfClass:[CAShapeLayer class]]);
  XCTAssertTrue(CGRectEqualToRect(view.layer.mask.frame, view.layer.bounds));
  XCTAssertEqualWithAccuracy(view.layer.mask.frame.origin.y, 100.0f, 0.001f);
}

- (void)testCustomFillRetainsBoundsAfterHostPropertyUpdate {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 5, 7, 40, 16);
  AppendFill(list, 0x80FF0000, 0);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  host.alpha = 0.5;
  host.bounds = CGRectMake(0, 20, 100, 80);
  [applier syncHostDecorationLayers];
  CALayer *container = parent.layer.sublayers.firstObject;
  CALayer *fill = container.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(fill.frame, CGRectMake(5, 7, 40, 16)));
  XCTAssertTrue(CGRectEqualToRect([fill convertRect:fill.bounds toLayer:parent.layer],
                                  CGRectMake(25, 37, 40, 16)));
  XCTAssertEqualWithAccuracy(container.opacity, 0.5, 0.001);
}

- (void)testInterleavedGradientsAndFillsKeepCommandOrder {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 0, 0, 100, 80);
  list.AddLinearGradient(180, {0xFFFF0000, 0xFF0000FF}, {0, 1}, 0, 0, LynxBackgroundRepeatNoRepeat,
                         LynxBackgroundRepeatNoRepeat);
  AppendFill(list, 0xFF00FF00, 0);
  list.AddLinearGradient(180, {0x80FFFFFF, 0x80000000}, {0, 1}, 0, 0, LynxBackgroundRepeatNoRepeat,
                         LynxBackgroundRepeatNoRepeat);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];
  NSArray<CALayer *> *layers = parent.layer.sublayers;
  XCTAssertEqual(layers.count, 4u);
  XCTAssertEqual(layers.lastObject, host.layer);
  XCTAssertEqual(layers[0].sublayers.count, 1u);
  XCTAssertTrue(CGColorEqualToColor(layers[1].backgroundColor, UIColor.greenColor.CGColor));
  XCTAssertEqual(layers[2].sublayers.count, 1u);
  host.bounds = CGRectMake(7, 40, 100, 80);
  host.alpha = 0.5;
  [applier syncHostDecorationLayers];
  for (NSNumber *index in @[ @0, @2 ]) {
    CALayer *group = layers[index.unsignedIntegerValue];
    XCTAssertTrue(CGRectEqualToRect(group.bounds, CGRectMake(0, 0, 100, 80)));
    XCTAssertEqualWithAccuracy(group.opacity, 0.5, 0.001);
  }
  [applier reset];
  XCTAssertEqual(parent.layer.sublayers.count, 1u);
}

- (void)testHostBackgroundsShareContainerBelowBorderAndPreserveClip {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 80)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  id context = OCMClassMock([LynxRendererContext class]);
  id manager = OCMClassMock([LynxImageManager class]);
  OCMStub([context imageManagerForID:123]).andReturn(manager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 80);
  AppendRecordBox(list, 0, 0, 100, 80);
  AppendRecordBox(list, 10, 10, 80, 60);
  AppendRecordBox(list, 2, 3, 96, 74);
  AppendFill(list, 0xFFFFFFFF, 0);
  DisplayListItem item{};
  item.type = DisplayListOpType::kBackgroundImage;
  item.payload.background_image.image_id = 123;
  item.payload.background_image.clip_index = 2;
  item.payload.background_image.tiling_index = 0;
  item.payload.background_image.repeat_x = LynxBackgroundRepeatNoRepeat;
  item.payload.background_image.repeat_y = LynxBackgroundRepeatNoRepeat;
  list.AppendItem(item);
  list.AddLinearGradient(90, {0xFFFF0000, 0xFF0000FF}, {0, 1}, 0, 1, LynxBackgroundRepeatNoRepeat,
                         LynxBackgroundRepeatNoRepeat);
  list.AddRadialGradient(50, 40, 50, 40, {0xFFFFFFFF, 0xFF000000}, {0, 1}, 0, 2,
                         LynxBackgroundRepeatNoRepeat, LynxBackgroundRepeatNoRepeat);
  AppendBorder(list, 0, 1);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];

  NSArray<CALayer *> *layers = parent.layer.sublayers;
  XCTAssertEqual(layers.count, 4u);
  XCTAssertEqual(layers.lastObject, host.layer);
  CALayer *background = layers[1];
  XCTAssertTrue(CGRectEqualToRect(background.frame, host.frame));
  XCTAssertEqual(background.sublayers.count, 3u);
  XCTAssertTrue(CGRectEqualToRect(background.sublayers[1].frame, CGRectMake(10, 10, 80, 60)));
  XCTAssertTrue(CGRectEqualToRect(background.sublayers[2].frame, CGRectMake(2, 3, 96, 74)));
  CALayer *clip = background.sublayers.firstObject;
  XCTAssertFalse([clip isKindOfClass:CAReplicatorLayer.class]);
  XCTAssertTrue(CGRectEqualToRect(clip.frame, CGRectMake(2, 3, 96, 74)));
  XCTAssertTrue(clip.masksToBounds);
  XCTAssertEqual(clip.sublayers.count, 1u);
  XCTAssertEqual(host.layer.sublayers.count, 0u);

  // Simulate scrolling followed by an opacity update on the host.
  host.bounds = CGRectMake(7, 40, 100, 80);
  host.alpha = 0.8;
  [applier syncHostDecorationLayers];
  XCTAssertTrue(CGRectEqualToRect(background.bounds, CGRectMake(0, 0, 100, 80)));
  XCTAssertTrue(CGRectEqualToRect([clip convertRect:clip.bounds toLayer:parent.layer],
                                  CGRectMake(22, 33, 96, 74)));
  XCTAssertEqualWithAccuracy(background.opacity, 0.8, 0.001);

  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];
  XCTAssertNil(background.superlayer);
  XCTAssertEqual(parent.layer.sublayers.count, 4u);
  XCTAssertEqual(parent.layer.sublayers[1].sublayers.count, 3u);
  CALayer *repaintedBackground = parent.layer.sublayers[1];
  CALayer *repaintedClip = repaintedBackground.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(repaintedBackground.bounds, CGRectMake(0, 0, 100, 80)));
  XCTAssertTrue(CGRectEqualToRect([repaintedClip convertRect:repaintedClip.bounds
                                                     toLayer:parent.layer],
                                  CGRectMake(22, 33, 96, 74)));

  [applier reset];
  XCTAssertEqual(parent.layer.sublayers.count, 1u);
  XCTAssertNil(background.superlayer);
}

- (void)testBackgroundImageRepeatDirectionsAndReset {
  for (BOOL repeatX : {NO, YES}) {
    for (BOOL repeatY : {NO, YES}) {
      LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
      view.contentScaleFactor = 2;
      id context = OCMClassMock([LynxRendererContext class]);
      id manager = OCMClassMock([LynxImageManager class]);
      OCMStub([context imageManagerForID:123]).andReturn(manager);
      __block CALayer *target = nil;
      OCMStub([manager setLayerTarget:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
        __unsafe_unretained CALayer *imageLayer;
        [invocation getArgument:&imageLayer atIndex:2];
        target = imageLayer;
      });
      LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                          andContext:context];
      DisplayList list;
      float radii[] = {6, 6, 6, 6, 6, 6, 6, 6};
      AppendRecordBox(list, 2.25f, 3.25f, 88, 64, true, radii);
      AppendRecordBox(list, 10.3f, -3.7f, 15.3f, 11.7f);
      DisplayListItem item{};
      item.type = DisplayListOpType::kBackgroundImage;
      item.payload.background_image.image_id = 123;
      item.payload.background_image.clip_index = 0;
      item.payload.background_image.tiling_index = 1;
      item.payload.background_image.repeat_x =
          repeatX ? LynxBackgroundRepeatRepeat : LynxBackgroundRepeatNoRepeat;
      item.payload.background_image.repeat_y =
          repeatY ? LynxBackgroundRepeatRepeat : LynxBackgroundRepeatNoRepeat;
      list.AppendItem(item);
      [applier applyDisplayList:&list];

      CALayer *root = view.layer.sublayers.firstObject;
      XCTAssertNotNil(target);
      XCTAssertTrue(CGRectEqualToRect(root.frame, CGRectMake(2.25, 3.25, 88, 64)));
      XCTAssertTrue(root.masksToBounds);
      XCTAssertEqualWithAccuracy(root.cornerRadius, 6, 0.001);
      XCTAssertEqualWithAccuracy(target.frame.size.width, repeatX ? 15.5 : 15.3, 0.001);
      XCTAssertEqualWithAccuracy(target.frame.size.height, repeatY ? 11.5 : 11.7, 0.001);
      XCTAssertEqualWithAccuracy(target.frame.origin.x, repeatX ? -7.25 : 8.05, 0.001);
      XCTAssertEqualWithAccuracy(target.frame.origin.y, repeatY ? -6.75 : -6.95, 0.001);
      if (repeatX && repeatY) {
        XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
        CAReplicatorLayer *vertical = (CAReplicatorLayer *)root;
        CAReplicatorLayer *horizontal = (CAReplicatorLayer *)vertical.sublayers.firstObject;
        XCTAssertTrue([horizontal isKindOfClass:[CAReplicatorLayer class]]);
        XCTAssertEqual(horizontal.sublayers.firstObject, target);
        XCTAssertEqual(horizontal.instanceCount, 7);
        XCTAssertEqual(vertical.instanceCount, 7);
        XCTAssertEqualWithAccuracy(horizontal.instanceTransform.m41, 15.5, 0.001);
        XCTAssertEqualWithAccuracy(vertical.instanceTransform.m42, 11.5, 0.001);
      } else if (repeatX) {
        XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
        CAReplicatorLayer *horizontal = (CAReplicatorLayer *)root;
        XCTAssertEqual(horizontal.sublayers.firstObject, target);
        XCTAssertEqual(horizontal.instanceCount, 7);
        XCTAssertEqualWithAccuracy(horizontal.instanceTransform.m41, 15.5, 0.001);
      } else if (repeatY) {
        XCTAssertTrue([root isKindOfClass:[CAReplicatorLayer class]]);
        CAReplicatorLayer *vertical = (CAReplicatorLayer *)root;
        XCTAssertEqual(vertical.sublayers.firstObject, target);
        XCTAssertEqual(vertical.instanceCount, 7);
        XCTAssertEqualWithAccuracy(vertical.instanceTransform.m42, 11.5, 0.001);
      } else {
        XCTAssertFalse([root isKindOfClass:[CAReplicatorLayer class]]);
        XCTAssertEqual(root.sublayers.firstObject, target);
      }

      [applier applyDisplayList:&list];
      XCTAssertNil(root.superlayer);
      XCTAssertEqual(view.layer.sublayers.count, 1u);
      [applier reset];
      XCTAssertEqual(view.layer.sublayers.count, 0u);
    }
  }
}

- (void)testBackgroundImageNoRepeatMatchingClipBoxUsesSingleLayer {
  for (int32_t repeatMode : {LynxBackgroundRepeatNoRepeat, LynxBackgroundRepeatRepeat}) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
    id context = OCMClassMock([LynxRendererContext class]);
    id manager = OCMClassMock([LynxImageManager class]);
    OCMStub([context imageManagerForID:123]).andReturn(manager);
    __block CALayer *target = nil;
    OCMStub([manager setLayerTarget:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
      __unsafe_unretained CALayer *imageLayer;
      [invocation getArgument:&imageLayer atIndex:2];
      target = imageLayer;
    });
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:context];
    DisplayList list;
    float radii[] = {6, 6, 6, 6, 6, 6, 6, 6};
    AppendRecordBox(list, 4.0f, 6.0f, 80.0f, 50.0f, true, radii);
    DisplayListItem item{};
    item.type = DisplayListOpType::kBackgroundImage;
    item.payload.background_image.image_id = 123;
    item.payload.background_image.clip_index = 0;
    item.payload.background_image.tiling_index = 0;
    item.payload.background_image.repeat_x = repeatMode;
    item.payload.background_image.repeat_y = repeatMode;
    list.AppendItem(item);

    [applier applyDisplayList:&list];

    XCTAssertEqual(view.layer.sublayers.count, 1u);
    CALayer *root = view.layer.sublayers.firstObject;
    XCTAssertEqual(root, target);
    XCTAssertFalse([root isKindOfClass:[CAReplicatorLayer class]]);
    XCTAssertEqual(root.sublayers.count, 0u);
    XCTAssertTrue(CGRectEqualToRect(root.frame, CGRectMake(4, 6, 80, 50)));
    XCTAssertEqualWithAccuracy(root.cornerRadius, 6, 0.001);
    XCTAssertTrue(root.masksToBounds);
  }
}

- (void)testBackgroundImageRepeatPreservesPixelAlignmentAtFractionalOrigin {
  const CGFloat scale = 2.0;
  const size_t stripeHeightPx = 16;
  auto makeStripeImage = ^CGImageRef(size_t widthPx) {
    std::vector<uint8_t> pixels(widthPx * stripeHeightPx * 4, 255);
    for (size_t y = 0; y < stripeHeightPx; ++y) {
      for (size_t x = 0; x < widthPx; ++x) {
        const uint8_t value = (x % 2 == 0) ? 0 : 255;
        const size_t idx = (y * widthPx + x) * 4;
        pixels[idx + 0] = value;
        pixels[idx + 1] = value;
        pixels[idx + 2] = value;
        pixels[idx + 3] = 255;
      }
    }
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(pixels.data(), widthPx, stripeHeightPx, 8, widthPx * 4,
                                             cs, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    return image;
  };

  auto verifyCase = ^(float originX, float tilingWidth, float clipWidth, BOOL expectReplicator) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 60, 20)];
    view.contentScaleFactor = scale;
    view.layer.contentsScale = scale;
    id context = OCMClassMock([LynxRendererContext class]);
    id manager = OCMClassMock([LynxImageManager class]);
    OCMStub([context imageManagerForID:123]).andReturn(manager);
    CGImageRef stripeImage = makeStripeImage(static_cast<size_t>(round(tilingWidth * scale)));
    __block CALayer *target = nil;
    OCMStub([manager setLayerTarget:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
      __unsafe_unretained CALayer *imageLayer;
      [invocation getArgument:&imageLayer atIndex:2];
      target = imageLayer;
      imageLayer.contents = (__bridge id)stripeImage;
      imageLayer.contentsScale = scale;
    });

    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:context];
    DisplayList list;
    AppendRecordBox(list, originX, 0.0f, tilingWidth, 8.0f);
    AppendRecordBox(list, originX, 0.0f, clipWidth, 8.0f);
    DisplayListItem item{};
    item.type = DisplayListOpType::kBackgroundImage;
    item.payload.background_image.image_id = 123;
    item.payload.background_image.tiling_index = 0;
    item.payload.background_image.clip_index = 1;
    item.payload.background_image.repeat_x = LynxBackgroundRepeatRepeat;
    item.payload.background_image.repeat_y = LynxBackgroundRepeatNoRepeat;
    list.AppendItem(item);

    [applier applyDisplayList:&list];

    XCTAssertEqual(view.layer.sublayers.count, 1u);
    CALayer *root = view.layer.sublayers.firstObject;
    XCTAssertEqual([root isKindOfClass:[CAReplicatorLayer class]], expectReplicator);
    XCTAssertNotNil(target);

    // Render into a top-left-origin @2x bitmap context and verify the interior stripe row stays
    // pure black/white with no fractional-pixel blur.
    const size_t canvasW = 120;
    const size_t canvasH = 40;
    std::vector<uint8_t> canvas(canvasW * canvasH * 4, 128);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(canvas.data(), canvasW, canvasH, 8, canvasW * 4, cs,
                                             kCGImageAlphaPremultipliedLast);
    CGContextTranslateCTM(ctx, 0, canvasH);
    CGContextScaleCTM(ctx, scale, -scale);
    [view.layer renderInContext:ctx];
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    CGImageRelease(stripeImage);

    // Sample 72 interior pixels well inside [originX, originX + clipWidth] at y = 4pt (row 8px).
    const size_t row = 8;
    const size_t startPx = static_cast<size_t>(ceil(originX * scale)) + 2;
    for (size_t i = 0; i < 72; ++i) {
      const size_t px = startPx + i;
      const uint8_t r = canvas[(row * canvasW + px) * 4];
      const uint8_t expected = (px % 2 == 0) ? 0 : 255;
      XCTAssertEqual(r, expected, @"pixel %zu blurred (got %u, expected %u) for originX=%.2f", px,
                     r, expected, originX);
    }
    if (!expectReplicator && tilingWidth == clipWidth) {
      XCTAssertEqual(root, target);
    }
  };

  // 1. Fractional origin (6.24pt @2x -> 12.48px) with tile == clip (40pt): aligned tile snaps to
  //    pixel 12 (x = -0.24pt), leaving 0.24pt on the right, so 2 tiles (1 replicator) are required
  //    and edges remain crisp.
  verifyCase(6.24f, 40.0f, 40.0f, YES);
  // 2. Fractional origin (6.24pt @2x) with wider tile (40.5pt) covering 40pt clip after snapping:
  //    1 aligned tile suffices -> 0 replicators, crisp pixel-aligned stripes.
  verifyCase(6.24f, 40.5f, 40.0f, NO);
  // 3. Pixel-aligned origin (6.0pt @2x -> 12.0px) with tile == clip (40pt):
  //    1 aligned tile suffices -> 0 replicators (direct imageLayer root), crisp stripes.
  verifyCase(6.0f, 40.0f, 40.0f, NO);
}

- (void)testBackgroundImageAutoSizeOnLoad {
  for (BackgroundSizeMode sizeMode :
       {BackgroundSizeMode::kAutoWidth, BackgroundSizeMode::kAutoHeight,
        BackgroundSizeMode::kAutoBoth}) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 80)];
    view.contentScaleFactor = 2;
    id context = OCMClassMock([LynxRendererContext class]);
    LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
    OCMStub([context imageManagerForID:123]).andReturn(manager);
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:context];
    DisplayList list;
    AppendRecordBox(list, 0, 0, 100, 80);
    DisplayListItem item{};
    item.type = DisplayListOpType::kBackgroundImage;
    item.payload.background_image.image_id = 123;
    item.payload.background_image.size_mode = sizeMode;
    item.payload.background_image.position_x = 0.5;
    item.payload.background_image.position_y = 0.5;
    item.payload.background_image.repeat_x = LynxBackgroundRepeatRepeat;
    item.payload.background_image.repeat_y = LynxBackgroundRepeatRepeat;
    list.AppendItem(item);
    [applier applyDisplayList:&list];
    XCTAssertTrue(view.layer.sublayers.firstObject.hidden);
    UIGraphicsBeginImageContextWithOptions(CGSizeMake(40, 20), NO, 2);
    UIImage *image = UIGraphicsGetImageFromCurrentImageContext();
    UIGraphicsEndImageContext();
    NSMutableDictionary *images = [manager valueForKey:@"images"];
    images[@(LynxImageRequestSrc)] = image;
    [manager applyImage:image withType:LynxImageRequestSrc];
    CAReplicatorLayer *vertical = (CAReplicatorLayer *)view.layer.sublayers.firstObject;
    CAReplicatorLayer *horizontal = (CAReplicatorLayer *)vertical.sublayers.firstObject;
    CALayer *target = horizontal.sublayers.firstObject;
    XCTAssertFalse(vertical.hidden);
    CGFloat width = sizeMode == BackgroundSizeMode::kAutoWidth
                        ? 160
                        : (sizeMode == BackgroundSizeMode::kAutoHeight ? 100 : 40);
    CGFloat height = sizeMode == BackgroundSizeMode::kAutoWidth
                         ? 80
                         : (sizeMode == BackgroundSizeMode::kAutoHeight ? 50 : 20);
    XCTAssertEqualWithAccuracy(target.frame.size.width, width, 0.001);
    XCTAssertEqualWithAccuracy(target.frame.size.height, height, 0.001);
    if (sizeMode == BackgroundSizeMode::kAutoBoth) {
      XCTAssertEqualWithAccuracy(target.frame.origin.x, -10, 0.001);
      XCTAssertEqualWithAccuracy(target.frame.origin.y, -10, 0.001);
      XCTAssertEqual(horizontal.instanceCount, 3);
      XCTAssertEqual(vertical.instanceCount, 5);
    }
    [applier reset];
    [manager applyImage:image withType:LynxImageRequestSrc];
    XCTAssertEqual(view.layer.sublayers.count, 0u);
    // Rebinding a new target must immediately apply the cached intrinsic size.
    [applier applyDisplayList:&list];
    CALayer *cachedTarget =
        view.layer.sublayers.firstObject.sublayers.firstObject.sublayers.firstObject;
    XCTAssertEqualWithAccuracy(cachedTarget.frame.size.width, width, 0.001);
    XCTAssertEqualWithAccuracy(cachedTarget.frame.size.height, height, 0.001);
    [applier reset];
  }
}

- (void)testBackgroundImageFitSizeOnLoadAndImageReplacement {
  struct TestCase {
    BackgroundSizeMode mode;
    CGRect landscapeFrame;
    CGRect portraitFrame;
  };
  const TestCase cases[] = {
      {BackgroundSizeMode::kCover, CGRectMake(-22, 17, 160, 80), CGRectMake(8, -43, 100, 200)},
      {BackgroundSizeMode::kContain, CGRectMake(8, 32, 100, 50), CGRectMake(38, 17, 40, 80)},
  };
  for (const auto &test : cases) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 140, 120)];
    view.contentScaleFactor = 3;
    id context = OCMClassMock([LynxRendererContext class]);
    LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
    OCMStub([context imageManagerForID:123]).andReturn(manager);
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:context];
    DisplayList list;
    AppendRecordBox(list, 10, 20, 100, 80);
    float radii[] = {6, 6, 6, 6, 6, 6, 6, 6};
    AppendRecordBox(list, 2, 3, 140, 120, true, radii);
    DisplayListItem item{};
    item.type = DisplayListOpType::kBackgroundImage;
    item.payload.background_image.image_id = 123;
    item.payload.background_image.tiling_index = 0;
    item.payload.background_image.clip_index = 1;
    item.payload.background_image.size_mode = test.mode;
    item.payload.background_image.position_x = 0.5;
    item.payload.background_image.position_y = 0.5;
    item.payload.background_image.repeat_x = LynxBackgroundRepeatNoRepeat;
    item.payload.background_image.repeat_y = LynxBackgroundRepeatNoRepeat;
    list.AppendItem(item);
    [applier applyDisplayList:&list];
    CALayer *container = view.layer.sublayers.firstObject;
    XCTAssertFalse([container isKindOfClass:[CAReplicatorLayer class]]);
    CALayer *target = container.sublayers.firstObject;
    XCTAssertTrue(container.hidden);

    const CGSize imageSizes[] = {CGSizeMake(40, 20), CGSizeMake(20, 40)};
    const CGRect frames[] = {test.landscapeFrame, test.portraitFrame};
    for (size_t index = 0; index < 2; ++index) {
      UIGraphicsBeginImageContextWithOptions(imageSizes[index], NO, 2);
      UIImage *image = UIGraphicsGetImageFromCurrentImageContext();
      UIGraphicsEndImageContext();
      NSMutableDictionary *images = [manager valueForKey:@"images"];
      images[@(LynxImageRequestSrc)] = image;
      // Completion updates the existing layers without applying another display list.
      [manager applyImage:image withType:LynxImageRequestSrc];
      XCTAssertEqual(view.layer.sublayers.firstObject, container);
      XCTAssertFalse(container.hidden);
      XCTAssertTrue(CGRectEqualToRect(container.frame, CGRectMake(2, 3, 140, 120)));
      XCTAssertTrue(container.masksToBounds);
      XCTAssertEqualWithAccuracy(container.cornerRadius, 6, 0.001);
      XCTAssertTrue(CGRectEqualToRect(target.frame, frames[index]));
    }

    [manager applyImage:nil withType:LynxImageRequestSrc];
    XCTAssertTrue(container.hidden);
    [applier reset];
    [applier applyDisplayList:&list];
    CALayer *cachedTarget = view.layer.sublayers.firstObject.sublayers.firstObject;
    XCTAssertFalse(view.layer.sublayers.firstObject.hidden);
    XCTAssertTrue(CGRectEqualToRect(cachedTarget.frame, test.portraitFrame));
    [applier reset];
  }
}

- (void)testBackgroundImageContainRepeatUsesResolvedTile {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 120, 100)];
  view.contentScaleFactor = 3;
  id context = OCMClassMock([LynxRendererContext class]);
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  OCMStub([context imageManagerForID:123]).andReturn(manager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:context];
  DisplayList list;
  AppendRecordBox(list, 10, 20, 100, 80);
  AppendRecordBox(list, 0, 0, 120, 100);
  DisplayListItem item{};
  item.type = DisplayListOpType::kBackgroundImage;
  item.payload.background_image.image_id = 123;
  item.payload.background_image.clip_index = 1;
  item.payload.background_image.size_mode = BackgroundSizeMode::kContain;
  item.payload.background_image.position_x = 0.5;
  item.payload.background_image.position_y = 0.5;
  item.payload.background_image.repeat_x = LynxBackgroundRepeatRepeat;
  item.payload.background_image.repeat_y = LynxBackgroundRepeatRepeat;
  list.AppendItem(item);
  [applier applyDisplayList:&list];
  UIGraphicsBeginImageContextWithOptions(CGSizeMake(40, 20), NO, 2);
  UIImage *image = UIGraphicsGetImageFromCurrentImageContext();
  UIGraphicsEndImageContext();
  [manager applyImage:image withType:LynxImageRequestSrc];
  CAReplicatorLayer *vertical = (CAReplicatorLayer *)view.layer.sublayers.firstObject;
  CAReplicatorLayer *horizontal = (CAReplicatorLayer *)vertical.sublayers.firstObject;
  CALayer *target = horizontal.sublayers.firstObject;
  XCTAssertTrue(CGRectEqualToRect(target.frame, CGRectMake(-90, -15, 100, 50)));
  XCTAssertEqualWithAccuracy(horizontal.instanceTransform.m41, 100, 0.001);
  XCTAssertEqualWithAccuracy(vertical.instanceTransform.m42, 50, 0.001);
  XCTAssertEqual(horizontal.instanceCount, 3);
  XCTAssertEqual(vertical.instanceCount, 3);
}

- (void)testImageAppliesRoundedContentBox {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {6.0f, 6.0f, 6.0f, 6.0f, 6.0f, 6.0f, 6.0f, 6.0f};
  AppendRecordBox(list, 10.0f, 12.0f, 40.0f, 50.0f, true, radii);
  AppendImage(list, 123, 0);

  [applier applyDisplayList:&list];

  UIImageView *imageView = (UIImageView *)view.subviews.firstObject;
  XCTAssertNotNil(imageView);
  XCTAssertTrue(CGRectEqualToRect(imageView.frame, CGRectMake(10.0f, 12.0f, 40.0f, 50.0f)));
  XCTAssertEqualWithAccuracy(imageView.layer.cornerRadius, 6.0f, 0.001f);
  XCTAssertTrue(imageView.layer.masksToBounds);
}

- (void)testImageAppliesNonUniformRoundedContentBox {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  float radii[] = {2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f};
  AppendRecordBox(list, 10.0f, 12.0f, 40.0f, 50.0f, true, radii);
  AppendImage(list, 123, 0);

  [applier applyDisplayList:&list];

  UIImageView *imageView = (UIImageView *)view.subviews.firstObject;
  XCTAssertNotNil(imageView);
  XCTAssertEqualWithAccuracy(imageView.layer.cornerRadius, 0.0f, 0.001f);
  XCTAssertFalse(imageView.layer.masksToBounds);
  XCTAssertNotNil(imageView.layer.mask);
  XCTAssertTrue([imageView.layer.mask isKindOfClass:[CAShapeLayer class]]);
  XCTAssertTrue(((CAShapeLayer *)imageView.layer.mask).path != NULL);
}

- (void)testImageManagerAppliesFitModeToTarget {
  NSDictionary<NSNumber *, NSNumber *> *expectations = @{
    @(static_cast<int32_t>(ImageFitMode::kScaleToFill)) : @(UIViewContentModeScaleToFill),
    @(static_cast<int32_t>(ImageFitMode::kAspectFit)) : @(UIViewContentModeScaleAspectFit),
    @(static_cast<int32_t>(ImageFitMode::kAspectFill)) : @(UIViewContentModeScaleAspectFill),
    @(static_cast<int32_t>(ImageFitMode::kCenter)) : @(UIViewContentModeCenter),
  };

  LynxImageManager *imageManager = [[LynxImageManager alloc] initWithContext:nil];
  UIImageView *imageView = [UIImageView new];
  for (NSNumber *mode in expectations) {
    ImagePaintInfo paintInfo;
    paintInfo.mode = static_cast<ImageFitMode>(mode.intValue);
    [imageManager updatePaintInfo:paintInfo];
    [imageManager setTarget:imageView];
    XCTAssertEqual(imageView.contentMode,
                   static_cast<UIViewContentMode>(expectations[mode].integerValue));
  }

  LynxImageManager *defaultManager = [[LynxImageManager alloc] initWithContext:nil];
  UIImageView *defaultView = [UIImageView new];
  [defaultManager setTarget:defaultView];
  XCTAssertEqual(defaultView.contentMode, UIViewContentModeScaleToFill);

  LynxImageManager *invalidManager = [[LynxImageManager alloc] initWithContext:nil];
  ImagePaintInfo invalidPaintInfo;
  invalidPaintInfo.mode = static_cast<ImageFitMode>(-1);
  [invalidManager updatePaintInfo:invalidPaintInfo];
  UIImageView *invalidView = [UIImageView new];
  [invalidManager setTarget:invalidView];
  XCTAssertEqual(invalidView.contentMode, UIViewContentModeScaleToFill);
}

- (void)testCustomSolidBorderKeepsGeometryAfterHostSynchronization {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 60)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  AppendBegin(list, 1, kViewType, 0, 0, 100, 60);
  AppendRecordBox(list, 10, 12, 40, 20);
  AppendRecordBox(list, 12, 14, 36, 16);
  AppendBorder(list, 0, 1);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];

  CALayer *decoration = parent.layer.sublayers.firstObject;
  CALayer *border = decoration.sublayers.firstObject ?: decoration;
  XCTAssertEqualWithAccuracy(border.borderWidth, 2, 0.001);
  XCTAssertTrue(CGRectEqualToRect(border.frame, CGRectMake(10, 12, 40, 20)));
  XCTAssertTrue(CGRectEqualToRect([border convertRect:border.bounds toLayer:parent.layer],
                                  CGRectMake(30, 42, 40, 20)));

  host.frame = CGRectMake(40, 50, 120, 80);
  host.bounds = CGRectMake(7, 9, 120, 80);
  host.alpha = 0.5;
  [applier syncHostDecorationLayers];
  XCTAssertTrue(CGRectEqualToRect(border.frame, CGRectMake(10, 12, 40, 20)));
  XCTAssertTrue(CGRectEqualToRect([border convertRect:border.bounds toLayer:parent.layer],
                                  CGRectMake(50, 62, 40, 20)));
  XCTAssertEqualWithAccuracy(decoration.opacity, 0.5, 0.001);
}

- (void)testFullSizeCSSSolidBorderKeepsDirectLayerFastPath {
  UIView *parent = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 200, 200)];
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(20, 30, 100, 60)];
  [host createRendererWithSign:1 andContext:nil];
  [parent addSubview:host];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:nil];
  DisplayList list;
  const float outerRadii[8] = {12, 12, 12, 12, 12, 12, 12, 12};
  const float innerRadii[8] = {10, 10, 10, 10, 10, 10, 10, 10};
  AppendBegin(list, 1, kViewType, 0, 0, 100, 60);
  AppendRecordBox(list, 0, 0, 100, 60, true, outerRadii);
  AppendRecordBox(list, 2, 2, 96, 56, true, innerRadii);
  AppendBorder(list, 0, 1);
  AppendEnd(list);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];

  XCTAssertEqual(parent.layer.sublayers.count, 2u);
  CALayer *border = parent.layer.sublayers.firstObject;
  XCTAssertFalse([border isKindOfClass:CAShapeLayer.class]);
  XCTAssertEqual(border.sublayers.count, 0u);
  XCTAssertEqualWithAccuracy(border.borderWidth, 2, 0.001);
  XCTAssertEqualWithAccuracy(border.cornerRadius, 12, 0.001);
  XCTAssertTrue(CGRectEqualToRect(border.frame, host.frame));

  host.bounds = CGRectMake(7, 9, 120, 80);
  host.alpha = 0.5;
  [applier syncHostDecorationLayers];
  XCTAssertEqual(parent.layer.sublayers.count, 2u);
  XCTAssertEqual(border.sublayers.count, 0u);
  XCTAssertTrue(CGRectEqualToRect(border.bounds, host.layer.bounds));
  XCTAssertTrue(CGPointEqualToPoint(border.position, host.layer.position));
  XCTAssertEqualWithAccuracy(border.opacity, 0.5, 0.001);
  [applier applyDisplayList:&list];
  [applier syncHostDecorationLayers];
  border = parent.layer.sublayers.firstObject;
  XCTAssertEqual(parent.layer.sublayers.count, 2u);
  XCTAssertEqual(border.sublayers.count, 0u);
  XCTAssertEqualWithAccuracy(border.borderWidth, 2, 0.001);
  XCTAssertTrue(CGRectEqualToRect(border.bounds, host.layer.bounds));
}

- (void)testProcessContentOperationsWithBorder {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendRecordBox(list, 5.0f, 5.0f, 90.0f, 90.0f);
  AppendBorder(list, 0, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *borderLayer = view.layer.sublayers.firstObject;
  XCTAssertFalse([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertEqualWithAccuracy(borderLayer.borderWidth, 5.0, 0.001);
  XCTAssertTrue(CGColorEqualToColor(borderLayer.borderColor,
                                    [UIColor colorWithRed:0 green:0 blue:0 alpha:1].CGColor));
  XCTAssertNil(borderLayer.contents);
}

- (void)testBorderWithInvalidOuterDimensionsDoesNotCreateLayer {
  struct InvalidSize {
    float width;
    float height;
  };
  const InvalidSize invalidSizes[] = {
      {0.0f, 100.0f}, {100.0f, 0.0f}, {-1.0f, 100.0f}, {100.0f, -1.0f}};

  for (const InvalidSize &size : invalidSizes) {
    LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
    LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                        andContext:nil];

    DisplayList list;
    AppendRecordBox(list, 0.0f, 0.0f, size.width, size.height);
    AppendRecordBox(list, 0.0f, 0.0f, size.width, size.height);
    AppendBorder(list, 0, 1);

    [applier applyDisplayList:&list];

    XCTAssertEqual(view.layer.sublayers.count, 0u, @"width=%f height=%f", size.width, size.height);
  }
}

- (void)testSolidBorderWithNonUniformGeometryUsesShapeLayer {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  const float outerRadii[8] = {12.0f, 12.0f, 8.0f, 8.0f, 4.0f, 4.0f, 0.0f, 0.0f};
  const float innerRadii[8] = {10.0f, 10.0f, 6.0f, 6.0f, 2.0f, 2.0f, 0.0f, 0.0f};
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f, true, outerRadii);
  AppendRecordBox(list, 1.0f, 2.0f, 96.0f, 95.0f, true, innerRadii);
  AppendBorder(list, 0, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CAShapeLayer *borderLayer = (CAShapeLayer *)view.layer.sublayers.firstObject;
  XCTAssertTrue([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertEqualObjects(borderLayer.fillRule, kCAFillRuleEvenOdd);
  XCTAssertTrue(borderLayer.path != NULL);
  XCTAssertTrue(CGColorEqualToColor(borderLayer.fillColor,
                                    [UIColor colorWithRed:0 green:0 blue:0 alpha:1].CGColor));
  XCTAssertNil(borderLayer.contents);
}

- (void)testSolidBorderWithCompatibleUniformRadiusUsesLayerBorder {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  const float outerRadii[8] = {12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f};
  const float innerRadii[8] = {7.0f, 7.0f, 7.0f, 7.0f, 7.0f, 7.0f, 7.0f, 7.0f};
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f, true, outerRadii);
  AppendRecordBox(list, 5.0f, 5.0f, 90.0f, 90.0f, true, innerRadii);
  AppendBorder(list, 0, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *borderLayer = view.layer.sublayers.firstObject;
  XCTAssertFalse([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertEqualWithAccuracy(borderLayer.cornerRadius, 12.0, 0.001);
  XCTAssertEqualWithAccuracy(borderLayer.borderWidth, 5.0, 0.001);
  XCTAssertNil(borderLayer.contents);
}

- (void)testFractionalUniformBorderAndRadiusUsesLayerBorder {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  const float borderWidth = 0.1f;
  const float outerRadius = 10.1f;
  const float innerRadius = outerRadius - borderWidth;
  const float innerSize = 100.0f - borderWidth - borderWidth;
  const float outerRadii[8] = {outerRadius, outerRadius, outerRadius, outerRadius,
                               outerRadius, outerRadius, outerRadius, outerRadius};
  const float innerRadii[8] = {innerRadius, innerRadius, innerRadius, innerRadius,
                               innerRadius, innerRadius, innerRadius, innerRadius};
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f, true, outerRadii);
  AppendRecordBox(list, borderWidth, borderWidth, innerSize, innerSize, true, innerRadii);
  AppendBorder(list, 0, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *borderLayer = view.layer.sublayers.firstObject;
  XCTAssertFalse([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertEqualWithAccuracy(borderLayer.cornerRadius, outerRadius, 0.001);
  XCTAssertEqualWithAccuracy(borderLayer.borderWidth, borderWidth, 0.001);
  XCTAssertNil(borderLayer.contents);
}

- (void)testSolidBorderWithMismatchedInnerRadiusUsesShapeLayer {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  const float outerRadii[8] = {12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f};
  const float innerRadii[8] = {2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f};
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f, true, outerRadii);
  AppendRecordBox(list, 5.0f, 5.0f, 90.0f, 90.0f, true, innerRadii);
  AppendBorder(list, 0, 1);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *borderLayer = view.layer.sublayers.firstObject;
  XCTAssertTrue([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertNil(borderLayer.contents);
}

- (void)testNonUniformBorderColorsFallBackToRasterImage {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  const uint32_t colors[4] = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFF000000};
  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendRecordBox(list, 5.0f, 5.0f, 90.0f, 90.0f);
  AppendBorder(list, 0, 1, colors);

  [applier applyDisplayList:&list];

  XCTAssertEqual(view.layer.sublayers.count, 1u);
  CALayer *borderLayer = view.layer.sublayers.firstObject;
  XCTAssertFalse([borderLayer isKindOfClass:[CAShapeLayer class]]);
  XCTAssertNotNil(borderLayer.contents);
}

- (void)testProcessContentOperationsWithText {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendText(list, 0, 0);

  [applier applyDisplayList:&list];
  // Verify no crash
  XCTAssertTrue(true);
}

- (void)testProcessContentOperationsWithImage {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list;
  AppendRecordBox(list, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendImage(list, 0, 0);

  [applier applyDisplayList:&list];
  // Verify no crash
  XCTAssertTrue(true);
}

- (void)testResetClearsState {
  LynxMockView *view = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:view
                                                                      andContext:nil];

  DisplayList list1;
  AppendRecordBox(list1, 0.0f, 0.0f, 100.0f, 100.0f);
  AppendFill(list1, 0xFF0000FF, 0);
  [applier applyDisplayList:&list1];

  XCTAssertEqual(view.layer.sublayers.count, 1u);

  [applier reset];

  DisplayList list2;
  AppendFill(list2, 0xFF00FF00, 0);
  [applier applyDisplayList:&list2];

  // After reset, the old layers should be removed and new ones added
  XCTAssertEqual(view.layer.sublayers.count, 1u);
}

- (void)testUnchangedTextReusesBackingButResizesAndReplacementsRedraw {
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxCountingTextRenderer *renderer = [LynxCountingTextRenderer new];
  __block LynxCountingTextRenderer *currentRenderer = renderer;
  id textManager = OCMClassMock([LynxTextRenderManager class]);
  OCMStub([textManager takeTextRender:1]).andDo(^(NSInvocation *invocation) {
    [invocation setReturnValue:&currentRenderer];
  });
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context textRenderManager]).andReturn(textManager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  auto makeList = [](float x, float width) {
    DisplayList list;
    AppendBegin(list, 7, kViewType, 0, 0, 100, 100);
    AppendRecordBox(list, x, 0, width, 20);
    AppendText(list, 1, 0);
    AppendEnd(list);
    return list;
  };
  auto list = makeList(0, 40);
  [applier applyDisplayList:&list];
  CALayer *layer = host.layer.sublayers.firstObject;
  [layer display];
  XCTAssertNotNil(layer.contents);
  id contents = layer.contents;
  XCTAssertEqual(renderer.drawCount, 1);

  [applier applyDisplayList:&list];
  XCTAssertEqual(host.layer.sublayers.firstObject, layer);
  XCTAssertEqual(layer.contents, contents);
  XCTAssertFalse(layer.needsDisplay);

  auto moved = makeList(10, 40);
  [applier applyDisplayList:&moved];
  XCTAssertEqual(host.layer.sublayers.firstObject, layer);
  XCTAssertEqual(layer.frame.origin.x, 10);
  XCTAssertFalse(layer.needsDisplay);
  XCTAssertEqual(layer.animationKeys.count, 0u);

  auto resized = makeList(10, 60);
  [applier applyDisplayList:&resized];
  XCTAssertEqual(host.layer.sublayers.firstObject, layer);
  XCTAssertTrue(layer.needsDisplay);
  [layer display];
  XCTAssertEqual(renderer.drawCount, 2);
  XCTAssertEqual(layer.animationKeys.count, 0u);

  layer.contents = nil;
  [applier applyDisplayList:&resized];
  XCTAssertTrue(layer.needsDisplay);
  [layer display];
  XCTAssertEqual(renderer.drawCount, 3);

  currentRenderer = [LynxCountingTextRenderer new];
  [applier applyDisplayList:&resized];
  CALayer *replacement = host.layer.sublayers.firstObject;
  XCTAssertNotEqual(replacement, layer);
  [replacement display];
  XCTAssertEqual(currentRenderer.drawCount, 1);
  [applier reset];
  XCTAssertEqual(host.layer.sublayers.count, 0u);
  [applier applyDisplayList:&resized];
  XCTAssertNotEqual(host.layer.sublayers.firstObject, replacement);
}

- (void)testInvalidTextKitBoxDropsBackingAndValidBoxRestoresText {
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  LynxCountingTextRenderer *renderer = [LynxCountingTextRenderer new];
  id textManager = OCMClassMock([LynxTextRenderManager class]);
  OCMStub([textManager takeTextRender:1]).andReturn(renderer);
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context textRenderManager]).andReturn(textManager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  DisplayList valid;
  AppendRecordBox(valid, 0, 0, 40, 20);
  AppendText(valid, 1, 0);
  for (int32_t invalidIndex : {-1, 1}) {
    [applier applyDisplayList:&valid];
    CALayer *previous = host.layer.sublayers.firstObject;
    [previous display];
    XCTAssertNotNil(previous.contents);
    DisplayList invalid;
    AppendRecordBox(invalid, 0, 0, 40, 20);
    AppendText(invalid, 1, invalidIndex);
    [applier applyDisplayList:&invalid];
    XCTAssertNil(previous.superlayer);
    XCTAssertEqual(host.layer.sublayers.count, 0u);
    [applier applyDisplayList:&valid];
    XCTAssertNotEqual(host.layer.sublayers.firstObject, previous);
    XCTAssertTrue(host.layer.sublayers.firstObject.needsDisplay);
  }
}

- (void)testImageReuseSurvivesNativeChildRebuildAndPreservesOrder {
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  UIView *child = [UIView new];
  child.lynxSign = @9;
  [host addSubview:child];
  id manager = OCMClassMock([LynxImageManager class]);
  __block NSInteger targetCount = 0;
  __block UIImageView *target = nil;
  OCMStub([manager setTarget:[OCMArg any]]).andDo(^(NSInvocation *invocation) {
    __unsafe_unretained UIImageView *view;
    [invocation getArgument:&view atIndex:2];
    target = view;
    targetCount++;
  });
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context imageManagerForID:1]).andReturn(manager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  auto makeList = [](bool before, bool rounded) {
    DisplayList list;
    AppendBegin(list, 7, kViewType, 0, 0, 100, 100);
    const float radii[] = {4, 4, 4, 4, 4, 4, 4, 4};
    AppendRecordBox(list, 0, 0, 40, 40, rounded, radii);
    if (before) AppendDrawView(list, 9);
    AppendImage(list, 1, 0);
    if (!before) AppendDrawView(list, 9);
    AppendEnd(list);
    return list;
  };
  auto first = makeList(false, true);
  [applier applyDisplayList:&first];
  UIImageView *imageView = target;
  XCTAssertEqual(targetCount, 1);
  XCTAssertEqual(host.subviews.firstObject, imageView);
  XCTAssertEqual(imageView.layer.cornerRadius, 4);

  [applier onRebuildSubRenderers];
  XCTAssertNil(imageView.superview);
  XCTAssertEqualObjects(host.subviews, (@[ child ]));
  auto reordered = makeList(true, false);
  [applier applyDisplayList:&reordered];
  XCTAssertEqual(host.subviews.lastObject, imageView);
  XCTAssertEqual(targetCount, 2);
  XCTAssertEqual(imageView.layer.cornerRadius, 0);
  XCTAssertNil(imageView.layer.mask);
  XCTAssertTrue(imageView.clipsToBounds);

  // Preserve already displayed contents. Real loader completion is covered by
  // LynxEmbeddedImageLoadingUnitTest.
  UIImage *loaded = [UIImage new];
  target.image = loaded;
  XCTAssertEqual(imageView.image, loaded);
  [applier applyDisplayList:&reordered];
  XCTAssertEqual(imageView.image, loaded);
  XCTAssertEqual(targetCount, 3);

  DisplayList empty;
  [applier applyDisplayList:&empty];
  XCTAssertNil(imageView.superview);
  [applier applyDisplayList:&first];
  XCTAssertNotEqual(target, imageView);
  XCTAssertEqual(targetCount, 4);
}

- (void)testRetainedImagesReorderAroundNativeImageViewAndDrawingLayer {
  LynxMockView *host = [[LynxMockView alloc] initWithFrame:CGRectMake(0, 0, 100, 100)];
  UIImageView *child = [[UIImageView alloc] initWithFrame:CGRectMake(0, 0, 10, 10)];
  child.lynxSign = @9;
  [host addSubview:child];
  LynxImageManager *firstManager = [[LynxImageManager alloc] initWithContext:nil];
  LynxImageManager *secondManager = [[LynxImageManager alloc] initWithContext:nil];
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context imageManagerForID:1]).andReturn(firstManager);
  OCMStub([context imageManagerForID:2]).andReturn(secondManager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  auto makeList = [](int32_t first, int32_t last) {
    DisplayList list;
    AppendRecordBox(list, 0, 0, 40, 40);
    AppendImage(list, first, 0);
    AppendFill(list, 0xFF00FF00, 0);
    AppendDrawView(list, 9, 7, 9);
    if (last != 0) AppendImage(list, last, 0);
    return list;
  };
  auto initial = makeList(1, 2);
  [applier applyDisplayList:&initial];
  UIView *first = host.subviews.firstObject;
  UIView *second = host.subviews.lastObject;
  auto reordered = makeList(2, 1);
  for (int i = 0; i < 2; ++i) {
    [applier applyDisplayList:&reordered];
    XCTAssertEqualObjects(host.subviews, (@[ second, child, first ]));
    NSArray<CALayer *> *layers = host.layer.sublayers;
    XCTAssertEqual(layers.count, 4u);
    XCTAssertEqual(layers[0], second.layer);
    XCTAssertEqual(layers[2], child.layer);
    XCTAssertEqual(layers[3], first.layer);
    XCTAssertTrue(CGPointEqualToPoint(child.frame.origin, CGPointMake(7, 9)));
  }
  auto removed = makeList(2, 0);
  [applier applyDisplayList:&removed];
  XCTAssertNil(first.superview);
  XCTAssertEqualObjects(host.subviews, (@[ second, child ]));
  [applier reset];
  XCTAssertEqualObjects(host.subviews, (@[ child ]));
  XCTAssertEqualObjects(host.layer.sublayers, (@[ child.layer ]));
}

- (void)testRemovedImageIsNotRetainedByReuseCache {
  LynxMockView *host = [LynxMockView new];
  LynxImageManager *manager = [[LynxImageManager alloc] initWithContext:nil];
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context imageManagerForID:1]).andReturn(manager);
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  __weak UIView *removedView;
  @autoreleasepool {
    DisplayList list;
    AppendRecordBox(list, 0, 0, 40, 40);
    AppendImage(list, 1, 0);
    [applier applyDisplayList:&list];
    removedView = host.subviews.firstObject;
    XCTAssertNotNil(removedView);
    DisplayList empty;
    [applier applyDisplayList:&empty];
  }
  XCTAssertNil(removedView);
}

- (void)testReplacementImageManagerDoesNotReusePreviousTarget {
  LynxMockView *host = [LynxMockView new];
  id firstManager = OCMClassMock([LynxImageManager class]);
  id secondManager = OCMClassMock([LynxImageManager class]);
  __block id currentManager = firstManager;
  id context = OCMClassMock([LynxRendererContext class]);
  OCMStub([context imageManagerForID:1]).andDo(^(NSInvocation *invocation) {
    [invocation setReturnValue:&currentManager];
  });
  LynxDisplayListApplier *applier = [[LynxDisplayListApplier alloc] initWithView:host
                                                                      andContext:context];
  DisplayList list;
  AppendRecordBox(list, 0, 0, 40, 40);
  AppendImage(list, 1, 0);
  [applier applyDisplayList:&list];
  UIView *first = host.subviews.firstObject;
  currentManager = secondManager;
  [applier applyDisplayList:&list];
  XCTAssertNotEqual(host.subviews.firstObject, first);
  OCMVerify([secondManager setTarget:[OCMArg any]]);
  XCTAssertNil(first.superview);
}

@end
