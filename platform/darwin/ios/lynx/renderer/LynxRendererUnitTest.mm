// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxComponentRegistry.h>
#import <Lynx/LynxContainerView.h>
#import <Lynx/LynxDisplayListApplier+Internal.h>
#import <Lynx/LynxRenderer+Internal.h>
#import <Lynx/LynxRenderer.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxRendererHost.h>
#import <Lynx/LynxUIComponent.h>
#import <Lynx/LynxUIOwner.h>
#import <Lynx/LynxUIView.h>
#import <Lynx/LynxView.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>
#import <malloc/malloc.h>
#include <objc/runtime.h>
#include <utility>
#import "../ui/list/container/LynxListItemHelper.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_context_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_darwin.h"
#include "gfx/geometry/matrix44.h"
#include "gfx/public/display_list.h"

@interface LynxRenderer (Testing)
- (void)ensureLynxDisplayListApplier;
@end

@interface LynxRendererUnitTest : XCTestCase
@end

@interface LynxScopedRendererHost : LynxContainerView
@end

@implementation LynxScopedRendererHost
@end

@interface LynxGeometryCountingRenderer : LynxRenderer
@property(nonatomic, assign) NSInteger syncHostDecorationLayersCount;
@end

@implementation LynxGeometryCountingRenderer

- (void)syncHostDecorationLayers {
  self.syncHostDecorationLayersCount += 1;
  [super syncHostDecorationLayers];
}

@end

@interface LynxGeometryCountingHostView : LynxContainerView
@property(nonatomic, assign) NSInteger setFrameCount;
@property(nonatomic, assign) NSInteger setNeedsDisplayCount;
@property(nonatomic, strong) LynxGeometryCountingRenderer* countingRenderer;
@end

@implementation LynxGeometryCountingHostView

- (LynxRenderer*)createRendererWithSign:(int32_t)sign andContext:(LynxRendererContext*)context {
  self.countingRenderer = [[LynxGeometryCountingRenderer alloc] initWithRenderHost:self
                                                                           andSign:sign
                                                                        andContext:context];
  return self.countingRenderer;
}

- (void)setFrame:(CGRect)frame {
  self.setFrameCount += 1;
  [super setFrame:frame];
}

- (void)setNeedsDisplay {
  self.setNeedsDisplayCount += 1;
  [super setNeedsDisplay];
}

@end

@implementation LynxRendererUnitTest

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testPublishedStateUsesWeakRendererAndIndependentFields {
  using namespace lynx::tasm;
  PlatformRendererContextDarwin context(nil, nil, nil);
  LynxRenderer* hostRenderer;
  {
    PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kView);
    hostRenderer = renderer.GetUIView().renderer;
    [hostRenderer publishLayoutPosition:CGPointMake(10, 80)];
    [hostRenderer publishScrollOffset:CGPointMake(0, 120)];
    [hostRenderer publishStickyOffset:CGPointMake(0, 40)];
    [hostRenderer publishSiblingOrder:3];
    [hostRenderer publishIsOnTree:YES];
    const auto* state = renderer.GetPlatformState();
    XCTAssertEqual((*state->layout_position)[1], 80);
    XCTAssertEqual((*state->scroll_offset)[1], 120);
    XCTAssertEqual(state->sticky_offset[1], 40);
    XCTAssertEqual(state->sibling_order.value(), 3);
    [hostRenderer publishStickyOffset:CGPointZero];
    XCTAssertEqual(state->sticky_offset[1], 0);
    XCTAssertEqual((*state->scroll_offset)[1], 120);
    [hostRenderer publishIsOnTree:NO];
    XCTAssertFalse(state->layout_position.has_value());
    XCTAssertFalse(state->scroll_offset.has_value());
    XCTAssertFalse(state->sibling_order.has_value());
    XCTAssertFalse(state->is_on_tree.value());
  }
  // A retained Objective-C renderer must tolerate destruction of its C++ counterpart.
  [hostRenderer publishScrollOffset:CGPointMake(0, 200)];
  [hostRenderer publishStickyOffset:CGPointMake(0, 20)];
  [hostRenderer publishIsOnTree:YES];
}

- (void)testListItemStateTracksStickyResetAndReattachment {
  using namespace lynx::tasm;
  PlatformRendererContextDarwin context(nil, nil, nil);
  PlatformRendererDarwin first(&context, 13, PlatformRendererType::kView);
  PlatformRendererDarwin second(&context, 14, PlatformRendererType::kView);
  UIScrollView* scrollView = [UIScrollView new];
  id owner = OCMProtocolMock(@protocol(LynxListItemHelperOwner));
  OCMStub([owner scrollViewForListItemHelper]).andReturn(scrollView);
  LynxListItemHelper* helper = [[LynxListItemHelper alloc] initWithOwner:owner];
  LynxUIComponent* firstItem = [[LynxUIComponent alloc] initWithView:first.GetUIView()];
  LynxUIComponent* secondItem = [[LynxUIComponent alloc] initWithView:second.GetUIView()];
  firstItem.frame = CGRectMake(0, 80, 100, 40);
  secondItem.frame = CGRectMake(0, 120, 100, 40);
  NSArray* children = @[ firstItem, secondItem ];
  [helper attachCUIComponent:firstItem
             orderedChildren:children
             stickyStartItem:nil
               stickyEndItem:nil];
  // Appending must not republish an existing item's rank.
  id firstHost = OCMPartialMock(first.GetUIView().renderer);
  [[firstHost reject] publishSiblingOrder:0];
  [helper attachCUIComponent:secondItem
             orderedChildren:children
             stickyStartItem:nil
               stickyEndItem:nil];
  XCTAssertEqual(second.GetPlatformState()->sibling_order.value(), 1);
  [firstHost stopMocking];
  first.GetUIView().layer.transform = CATransform3DMakeTranslation(12, 0, 0);
  [LynxListItemHelper applyLayoutForComponent:firstItem frame:CGRectMake(0, 120, 100, 40)];
  [LynxListItemHelper bringComponentToFront:firstItem inScrollView:scrollView];
  XCTAssertEqual((*first.GetPlatformState()->layout_position)[1], 80);
  XCTAssertEqual(first.GetPlatformState()->sticky_offset[1], 40);
  XCTAssertEqual((*first.GetPlatformState()->layout_position)[0], 0);
  XCTAssertEqual(first.GetUIView().layer.transform.m41, 12);
  XCTAssertGreaterThan(first.GetPlatformState()->sibling_order.value(),
                       second.GetPlatformState()->sibling_order.value());
  [LynxListItemHelper applyLayoutForComponent:firstItem frame:firstItem.frame];
  [helper attachCUIComponent:firstItem
             orderedChildren:children
             stickyStartItem:nil
               stickyEndItem:nil];
  XCTAssertEqual(first.GetPlatformState()->sticky_offset[1], 0);
  XCTAssertLessThan(first.GetPlatformState()->sibling_order.value(),
                    second.GetPlatformState()->sibling_order.value());
  first.GetUIView().layer.zPosition = 2;
  [helper attachCUIComponent:firstItem
             orderedChildren:children
             stickyStartItem:nil
               stickyEndItem:nil];
  XCTAssertGreaterThan(first.GetPlatformState()->sibling_order.value(),
                       second.GetPlatformState()->sibling_order.value());
  [helper detachCUIComponent:firstItem];
  XCTAssertFalse(first.GetPlatformState()->is_on_tree.value());
  XCTAssertFalse(first.GetPlatformState()->layout_position.has_value());
  XCTAssertFalse(first.GetPlatformState()->sibling_order.has_value());
  firstItem.frame = CGRectMake(0, 240, 100, 40);
  // Appending below the existing maximum Z must rebuild the ranks.
  first.GetUIView().layer.zPosition = -1;
  [helper attachCUIComponent:firstItem
             orderedChildren:@[ secondItem, firstItem ]
             stickyStartItem:nil
               stickyEndItem:nil];
  XCTAssertEqual(first.GetPlatformState()->sibling_order.value(), 0);
  XCTAssertEqual(second.GetPlatformState()->sibling_order.value(), 1);
  XCTAssertTrue(first.GetPlatformState()->is_on_tree.value());
  XCTAssertEqual((*first.GetPlatformState()->layout_position)[1], 240);
  XCTAssertEqual(first.GetPlatformState()->sticky_offset[1], 0);
}

- (void)testUpdateDisplayList {
  LynxContainerView* host = [[LynxContainerView alloc] init];
  id context = OCMClassMock([LynxRendererContext class]);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:host
                                                            andSign:1
                                                         andContext:context];

  id mockApplier = OCMClassMock([LynxDisplayListApplier class]);
  OCMStub([mockApplier alloc]).andReturn(mockApplier);
  OCMStub([mockApplier initWithView:host andContext:context]).andReturn(mockApplier);

  lynx::tasm::DisplayList list;
  [[mockApplier expect] applyDisplayList:&list];
  [[mockApplier expect] syncHostDecorationLayers];

  [renderer updateDisplayList:&list];

  XCTAssertEqual([renderer getDisplayList], &list);
  [mockApplier verify];
  [mockApplier stopMocking];
}

- (void)testEnsureLynxDisplayListApplier {
  LynxContainerView* host = [[LynxContainerView alloc] init];
  id context = OCMClassMock([LynxRendererContext class]);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:host
                                                            andSign:1
                                                         andContext:context];

  id mockApplier = OCMClassMock([LynxDisplayListApplier class]);
  OCMStub([mockApplier alloc]).andReturn(mockApplier);

  // Verify initWithView:andContext: is called with the host and context
  (void)[[[mockApplier expect] andReturn:mockApplier] initWithView:host andContext:context];

  [renderer ensureLynxDisplayListApplier];

  [mockApplier verify];
  [mockApplier stopMocking];
}

- (void)testDetachHostDecorationLayers {
  LynxContainerView* host = [[LynxContainerView alloc] init];
  id context = OCMClassMock([LynxRendererContext class]);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:host
                                                            andSign:1
                                                         andContext:context];

  id mockApplier = OCMClassMock([LynxDisplayListApplier class]);
  OCMStub([mockApplier alloc]).andReturn(mockApplier);
  OCMStub([mockApplier initWithView:host andContext:context]).andReturn(mockApplier);
  [renderer ensureLynxDisplayListApplier];

  [[mockApplier expect] detachHostDecorationLayers];
  [renderer detachHostDecorationLayers];

  [mockApplier verify];
  [mockApplier stopMocking];
}

- (void)testReattachHostDecorationLayers {
  LynxContainerView* host = [[LynxContainerView alloc] init];
  id context = OCMClassMock([LynxRendererContext class]);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:host
                                                            andSign:1
                                                         andContext:context];

  id mockApplier = OCMClassMock([LynxDisplayListApplier class]);
  OCMStub([mockApplier alloc]).andReturn(mockApplier);
  OCMStub([mockApplier initWithView:host andContext:context]).andReturn(mockApplier);
  [renderer ensureLynxDisplayListApplier];

  [[mockApplier expect] reattachHostDecorationLayers];
  [[mockApplier expect] syncHostDecorationLayers];
  [renderer reattachHostDecorationLayers];

  [mockApplier verify];
  [mockApplier stopMocking];
}

- (void)testApplySubtreePropertiesSyncsHostDecorationLayersOnce {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];
  id context = OCMClassMock([LynxRendererContext class]);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:context];

  id mockApplier = OCMClassMock([LynxDisplayListApplier class]);
  OCMStub([mockApplier alloc]).andReturn(mockApplier);
  OCMStub([mockApplier initWithView:hostView andContext:context]).andReturn(mockApplier);
  [renderer ensureLynxDisplayListApplier];

  lynx::tasm::SubtreeProperty props[2];

  props[0].type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  float* transform = props[0].data.transform;
  float transformMatrix[16] = {
      1.0f, 0.0f, 0.0f, 0.0f, 0.0f,  1.0f,  0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f, 20.0f, 30.0f, 0.0f, 1.0f,
  };
  memcpy(transform, transformMatrix, sizeof(transformMatrix));

  props[1].type = lynx::tasm::DisplayListSubtreePropertyOpType::kOpacity;
  props[1].data.opacity = 0.5f;

  [[mockApplier expect] syncHostDecorationLayers];
  [renderer applySubtreeProperties:props count:2];

  XCTAssertEqual(hostView.alpha, 0.5f);
  XCTAssertEqual(hostView.layer.transform.m41, 20.0f);
  XCTAssertEqual(hostView.layer.transform.m42, 30.0f);

  [mockApplier verify];
  [mockApplier stopMocking];
}

- (void)testGetSign {
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:nil andSign:1 andContext:nil];
  XCTAssertEqual([renderer sign], 1);
}

#pragma mark - SubtreeProperties Tests

- (void)testApplyTransformIdentity {
  CGRect layoutFrame = CGRectMake(10.0f, 20.0f, 120.0f, 80.0f);
  LynxContainerView* hostView = [[LynxContainerView alloc] initWithFrame:layoutFrame];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  hostView.layer.anchorPoint = CGPointZero;
  hostView.layer.position = layoutFrame.origin;
  hostView.layer.transform = CATransform3DMakeScale(1.25f, 1.25f, 1.0f);

  // Identity matrix (column-major)
  float identity[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,  // Column 0
      0.0f, 1.0f, 0.0f, 0.0f,  // Column 1
      0.0f, 0.0f, 1.0f, 0.0f,  // Column 2
      0.0f, 0.0f, 0.0f, 1.0f   // Column 3
  };

  [renderer applyTransform:identity];

  // Verify transform was applied
  CATransform3D expected = CATransform3DIdentity;
  XCTAssertTrue(CATransform3DEqualToTransform(hostView.layer.transform, expected));
  XCTAssertTrue(CGPointEqualToPoint(hostView.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(hostView.frame, layoutFrame));
}

- (void)testApplyTransformTranslation {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Translation matrix: translateX=100, translateY=50
  float translate[16] = {
      1.0f,   0.0f,  0.0f, 0.0f,  // Column 0
      0.0f,   1.0f,  0.0f, 0.0f,  // Column 1
      0.0f,   0.0f,  1.0f, 0.0f,  // Column 2
      100.0f, 50.0f, 0.0f, 1.0f   // Column 3 (m03, m13, m23, m33)
  };

  [renderer applyTransform:translate];

  // Verify translation was applied (CATransform3D uses row-vector: translation in m41/m42/m43)
  CATransform3D transform = hostView.layer.transform;
  XCTAssertEqual(transform.m41, 100.0f);  // translateX
  XCTAssertEqual(transform.m42, 50.0f);   // translateY
  XCTAssertEqual(transform.m43, 0.0f);    // translateZ
}

- (void)testPlatformRendererDarwinInsertsChildRelativeToNativeSibling {
  lynx::tasm::PlatformRendererContextDarwin context(nil);
  auto parent = fml::MakeRefCounted<lynx::tasm::PlatformRendererDarwin>(
      &context, 10, PlatformRendererType::kView);
  auto first = fml::MakeRefCounted<lynx::tasm::PlatformRendererDarwin>(&context, 21,
                                                                       PlatformRendererType::kView);
  auto second = fml::MakeRefCounted<lynx::tasm::PlatformRendererDarwin>(
      &context, 24, PlatformRendererType::kView);
  auto third = fml::MakeRefCounted<lynx::tasm::PlatformRendererDarwin>(&context, 31,
                                                                       PlatformRendererType::kView);
  auto inserted = fml::MakeRefCounted<lynx::tasm::PlatformRendererDarwin>(
      &context, 38, PlatformRendererType::kView);

  parent->AddChild(first);
  parent->AddChild(second);
  parent->AddChild(third);

  UIView<LynxRendererHost>* parentView = parent->GetUIView();
  UIView<LynxRendererHost>* firstView = first->GetUIView();
  UIView<LynxRendererHost>* secondView = second->GetUIView();
  UIView<LynxRendererHost>* thirdView = third->GetUIView();
  UIView<LynxRendererHost>* insertedView = inserted->GetUIView();
  XCTAssertEqualObjects(parentView.subviews, (@[ firstView, secondView, thirdView ]));

  // Fragment display-list drawing interleaves non-view layers with native child
  // view layers. The renderer child index must not be used as a raw layer index.
  [parentView.layer insertSublayer:[CALayer layer] atIndex:0];
  [parentView.layer insertSublayer:[CALayer layer] atIndex:1];

  parent->AddChild(inserted, 2);

  XCTAssertEqualObjects(parentView.subviews, (@[ firstView, secondView, insertedView, thirdView ]));
  XCTAssertLessThan([parentView.layer.sublayers indexOfObject:insertedView.layer],
                    [parentView.layer.sublayers indexOfObject:thirdView.layer]);
}

- (void)testPlatformRendererDarwinUsesScopedRendererHostRegistry {
  NSString* tagName = @"scoped-renderer-host-for-platform-renderer-test";
  LynxComponentScopeRegistry* registry = [LynxComponentScopeRegistry new];
  [registry registerRendererHost:LynxScopedRendererHost.class withName:tagName];
  lynx::tasm::PlatformRendererContextDarwin context(nil, nil, registry);

  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, lynx::base::String(tagName.UTF8String));

  XCTAssertTrue([renderer.GetUIView() isKindOfClass:LynxScopedRendererHost.class]);
}

- (void)testPlatformRendererDarwinUsesTopLeftAnchorForTransformedLayout {
  lynx::tasm::PlatformRendererContextDarwin context(nil);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kView);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertNotNil(view);

  float rotate[16] = {
      0.70710677f, 0.70710677f, 0.0f, 0.0f, -0.70710677f, 0.70710677f, 0.0f, 0.0f,
      0.0f,        0.0f,        1.0f, 0.0f, 60.0f,        -24.852814f, 0.0f, 1.0f,
  };
  [[view renderer] applyTransform:rotate];

  lynx::tasm::DisplayList list;
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kView);
  begin.payload.begin.x = 135.0f;
  begin.payload.begin.y = 45.0f;
  begin.payload.begin.w = 120.0f;
  begin.payload.begin.h = 120.0f;
  list.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  list.AppendItem(end);
  renderer.OnUpdateDisplayList(std::move(list));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointMake(135.0f, 45.0f)));
  XCTAssertTrue(CGRectEqualToRect(view.bounds, CGRectMake(0.0f, 0.0f, 120.0f, 120.0f)));
  XCTAssertEqualWithAccuracy(view.layer.transform.m11, 0.70710677f, 0.001f);
  XCTAssertEqualWithAccuracy(view.layer.transform.m12, 0.70710677f, 0.001f);
  XCTAssertEqualWithAccuracy(view.layer.transform.m21, -0.70710677f, 0.001f);
  XCTAssertEqualWithAccuracy(view.layer.transform.m22, 0.70710677f, 0.001f);
  XCTAssertEqualWithAccuracy(view.layer.transform.m41, 60.0f, 0.001f);
  XCTAssertEqualWithAccuracy(view.layer.transform.m42, -24.852814f, 0.001f);
}

- (void)testCompatibleRendererRetainsDisplayListTransformAfterLayout {
  using namespace lynx::tasm;
  LynxComponentScopeRegistry* registry = [LynxComponentScopeRegistry new];
  [registry registerUI:LynxUIView.class withName:@"view"];
  LynxUIOwner* owner =
      [[LynxUIOwner alloc] initWithContainerView:nil
                               componentRegistry:registry
                                   screenMetrics:nil
                                    errorHandler:nil
                                        uiConfig:nil
                                    embeddedMode:LynxEmbeddedModeFragmentLayerRender];
  PlatformRendererContextDarwin context(nil, owner, registry);
  PlatformRendererInitConfig config;
  config.is_direct_child_of_compatible_component = true;
  PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kView, nullptr, config);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertNotNil([owner findUIBySign:13]);
  XCTAssertTrue(view == [owner findUIBySign:13].view);

  // A layout change invokes the real LynxUI background manager. It must not
  // overwrite either a new display-list matrix or the last retained matrix.
  for (int pass = 0; pass < 3; ++pass) {
    DisplayListBuilder builder;
    builder.Begin(13, PlatformRendererType::kView, 10, 20, 60 + pass * 30, 28);
    builder.End();
    if (pass == 0) {
      lynx::gfx::Matrix44 transform;
      transform.preTranslate(30, 12, 0);
      builder.Transform(transform);
    }
    renderer.UpdateDisplayList(builder.Build());
    XCTAssertEqualWithAccuracy(view.layer.transform.m41, 30, 0.001);
    XCTAssertEqualWithAccuracy(view.layer.transform.m42, 12, 0.001);
    XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
    XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointMake(10, 20)));
    XCTAssertEqualWithAccuracy(view.bounds.size.width, 60 + pass * 30, 0.001);
  }

  // Explicitly clearing the transform must still restore ordinary geometry.
  DisplayListBuilder reset;
  reset.Transform(lynx::gfx::Matrix44());
  renderer.UpdateDisplayList(reset.Build());
  XCTAssertTrue(CATransform3DIsIdentity(view.layer.transform));
  XCTAssertTrue(CGRectEqualToRect(view.frame, CGRectMake(10, 20, 120, 28)));
}

- (void)testPlatformRendererDarwinKeepsCenterAnchorForUntransformedPage {
  CGRect pageFrame = CGRectMake(40.0f, 80.0f, 390.0f, 844.0f);
  LynxView* pageHost = [[LynxView alloc] initWithoutRender];
  lynx::tasm::PlatformRendererContextDarwin context((UIView<LUIBodyView>*)pageHost);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kPage);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertTrue(view == (UIView<LynxRendererHost>*)pageHost);

  // Simulate the native parent positioning the page after renderer creation.
  pageHost.frame = pageFrame;

  lynx::tasm::DisplayList list;
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kPage);
  begin.payload.begin.w = static_cast<float>(pageFrame.size.width);
  begin.payload.begin.h = static_cast<float>(pageFrame.size.height);
  list.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  list.AppendItem(end);
  renderer.UpdateDisplayList(std::move(list));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(view.frame, pageFrame));

  // Simulate the host layout system reasserting the LynxView center. A top-left
  // anchor here would move the page origin to the center of the screen.
  view.center = CGPointMake(CGRectGetMidX(pageFrame), CGRectGetMidY(pageFrame));
  XCTAssertTrue(CGRectEqualToRect(view.frame, pageFrame));
}

- (void)testPlatformRendererDarwinKeepsTopLeftAnchorForSubtreeOnlyTransformUpdate {
  lynx::tasm::PlatformRendererContextDarwin context(nil);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kView);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertNotNil(view);

  lynx::tasm::DisplayList initialList;
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kView);
  begin.payload.begin.x = 135.0f;
  begin.payload.begin.y = 45.0f;
  begin.payload.begin.w = 120.0f;
  begin.payload.begin.h = 120.0f;
  initialList.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  initialList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(initialList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointMake(195.0f, 105.0f)));

  float rotate[16] = {
      0.70710677f, 0.70710677f, 0.0f, 0.0f, -0.70710677f, 0.70710677f, 0.0f, 0.0f,
      0.0f,        0.0f,        1.0f, 0.0f, 60.0f,        -24.852814f, 0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, rotate, sizeof(rotate));
  lynx::tasm::DisplayList subtreeOnlyList;
  subtreeOnlyList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(subtreeOnlyList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointMake(135.0f, 45.0f)));
  CGPoint transformedCenter = CGPointApplyAffineTransform(
      CGPointMake(60.0f, 60.0f), CATransform3DGetAffineTransform(view.layer.transform));
  XCTAssertEqualWithAccuracy(transformedCenter.x, 60.0f, 0.001f);
  XCTAssertEqualWithAccuracy(transformedCenter.y, 60.0f, 0.001f);
}

- (void)testPlatformRendererDarwinPreservesPageOriginForFullTransformUpdate {
  LynxView* pageHost = [[LynxView alloc] initWithoutRender];
  pageHost.frame = CGRectMake(40.0f, 80.0f, 120.0f, 120.0f);
  lynx::tasm::PlatformRendererContextDarwin context((UIView<LUIBodyView>*)pageHost);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kPage);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertTrue(view == (UIView<LynxRendererHost>*)pageHost);

  float rotate[16] = {
      0.70710677f, 0.70710677f, 0.0f, 0.0f, -0.70710677f, 0.70710677f, 0.0f, 0.0f,
      0.0f,        0.0f,        1.0f, 0.0f, 60.0f,        -24.852814f, 0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, rotate, sizeof(rotate));

  lynx::tasm::DisplayList list;
  list.AddSubtreeProperty(transform);
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kPage);
  begin.payload.begin.w = 120.0f;
  begin.payload.begin.h = 120.0f;
  list.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  list.AppendItem(end);
  renderer.UpdateDisplayList(std::move(list));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointMake(40.0f, 80.0f)));
}

- (void)testPlatformRendererDarwinPreservesPageOriginMovedBySetFrameAfterTransform {
  LynxView* pageHost = [[LynxView alloc] initWithoutRender];
  CGRect pageFrame = CGRectMake(40.0f, 80.0f, 120.0f, 120.0f);
  pageHost.frame = pageFrame;
  lynx::tasm::PlatformRendererContextDarwin context((UIView<LUIBodyView>*)pageHost);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kPage);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertTrue(view == (UIView<LynxRendererHost>*)pageHost);

  float rotate[16] = {
      0.70710677f, 0.70710677f, 0.0f, 0.0f, -0.70710677f, 0.70710677f, 0.0f, 0.0f,
      0.0f,        0.0f,        1.0f, 0.0f, 60.0f,        -24.852814f, 0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, rotate, sizeof(rotate));

  lynx::tasm::DisplayList initialList;
  initialList.AddSubtreeProperty(transform);
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kPage);
  begin.payload.begin.w = 120.0f;
  begin.payload.begin.h = 120.0f;
  initialList.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  initialList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(initialList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, pageFrame.origin));

  // The parent-provided frame is authoritative even after the Page is transformed.
  CGRect movedFrame = CGRectMake(70.0f, 110.0f, 120.0f, 120.0f);
  pageHost.frame = movedFrame;

  lynx::tasm::DisplayList subtreeList;
  subtreeList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(subtreeList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, movedFrame.origin));

  lynx::tasm::DisplayList fullList;
  fullList.AddSubtreeProperty(transform);
  fullList.AppendItem(begin);
  fullList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(fullList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, movedFrame.origin));
}

- (void)testPlatformRendererDarwinPreservesCenteredPageOriginAfterTransformUpdate {
  CGRect pageFrame = CGRectMake(40.0f, 80.0f, 120.0f, 120.0f);
  LynxView* pageHost = [[LynxView alloc] initWithoutRender];
  pageHost.frame = pageFrame;
  lynx::tasm::PlatformRendererContextDarwin context((UIView<LUIBodyView>*)pageHost);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kPage);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertTrue(view == (UIView<LynxRendererHost>*)pageHost);

  float scale[16] = {
      1.25f, 0.0f, 0.0f, 0.0f, 0.0f, 1.25f, 0.0f, 0.0f,
      0.0f,  0.0f, 1.0f, 0.0f, 0.0f, 0.0f,  0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, scale, sizeof(scale));

  lynx::tasm::DisplayList initialList;
  initialList.AddSubtreeProperty(transform);
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kPage);
  begin.payload.begin.w = 120.0f;
  begin.payload.begin.h = 120.0f;
  initialList.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  initialList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(initialList));

  CGRect movedFrame = CGRectMake(70.0f, 110.0f, 120.0f, 120.0f);
  pageHost.center = CGPointMake(CGRectGetMidX(movedFrame), CGRectGetMidY(movedFrame));

  lynx::tasm::DisplayList subtreeList;
  subtreeList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(subtreeList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, movedFrame.origin));

  lynx::tasm::DisplayList fullList;
  fullList.AddSubtreeProperty(transform);
  fullList.AppendItem(begin);
  fullList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(fullList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, movedFrame.origin));
}

- (void)testPlatformRendererDarwinRestoresPageGeometryWhenTransformBecomesIdentity {
  CGRect pageFrame = CGRectMake(40.0f, 80.0f, 120.0f, 120.0f);
  LynxView* pageHost = [[LynxView alloc] initWithoutRender];
  pageHost.frame = pageFrame;
  lynx::tasm::PlatformRendererContextDarwin context((UIView<LUIBodyView>*)pageHost);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, PlatformRendererType::kPage);
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertTrue(view == (UIView<LynxRendererHost>*)pageHost);

  float rotate[16] = {
      0.70710677f, 0.70710677f, 0.0f, 0.0f, -0.70710677f, 0.70710677f, 0.0f, 0.0f,
      0.0f,        0.0f,        1.0f, 0.0f, 60.0f,        -24.852814f, 0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, rotate, sizeof(rotate));
  lynx::tasm::DisplayList transformList;
  transformList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(transformList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, pageFrame.origin));

  float identity[16] = {
      1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
  };
  memcpy(transform.data.transform, identity, sizeof(identity));
  lynx::tasm::DisplayList identityList;
  identityList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(identityList));

  XCTAssertTrue(CATransform3DIsIdentity(view.layer.transform));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(view.frame, pageFrame));

  // Reasserting the parent-assigned center must keep the page at its layout frame.
  view.center = CGPointMake(CGRectGetMidX(pageFrame), CGRectGetMidY(pageFrame));
  XCTAssertTrue(CGRectEqualToRect(view.frame, pageFrame));
}

- (void)testPlatformRendererDarwinRestoresOverlayOriginForSubtreeOnlyTransformUpdate {
  lynx::tasm::PlatformRendererContextDarwin context(nil);
  lynx::tasm::PlatformRendererDarwin renderer(&context, 13, lynx::base::String("overlay"));
  UIView<LynxRendererHost>* view = renderer.GetUIView();
  XCTAssertNotNil(view);

  lynx::tasm::DisplayList initialList;
  lynx::tasm::DisplayListItem begin{};
  begin.type = lynx::tasm::DisplayListOpType::kBegin;
  begin.payload.begin.id = 13;
  begin.payload.begin.type = static_cast<int32_t>(PlatformRendererType::kUnknown);
  initialList.AppendItem(begin);
  lynx::tasm::DisplayListItem end{};
  end.type = lynx::tasm::DisplayListOpType::kEnd;
  initialList.AppendItem(end);
  renderer.UpdateDisplayList(std::move(initialList));

  XCTAssertGreaterThan(view.bounds.size.width, 0.0f);
  XCTAssertGreaterThan(view.bounds.size.height, 0.0f);
  view.layer.anchorPoint = CGPointMake(0.5f, 0.5f);
  view.layer.position = CGPointZero;

  float scale[16] = {
      1.25f, 0.0f, 0.0f, 0.0f, 0.0f, 1.25f, 0.0f, 0.0f,
      0.0f,  0.0f, 1.0f, 0.0f, 0.0f, 0.0f,  0.0f, 1.0f,
  };
  lynx::tasm::SubtreeProperty transform{};
  transform.type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  memcpy(transform.data.transform, scale, sizeof(scale));
  lynx::tasm::DisplayList subtreeOnlyList;
  subtreeOnlyList.AddSubtreeProperty(transform);
  renderer.UpdateDisplayList(std::move(subtreeOnlyList));

  XCTAssertTrue(CGPointEqualToPoint(view.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(view.layer.position, CGPointZero));
}

- (void)testApplyNonIdentityTransformRestoresTopLeftAnchorForRendererHost {
  LynxContainerView* hostView =
      [[LynxContainerView alloc] initWithFrame:CGRectMake(10.0f, 20.0f, 120.0f, 80.0f)];
  hostView.layer.anchorPoint = CGPointMake(0.25f, 0.75f);
  hostView.layer.position = CGPointMake(40.0f, 80.0f);
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  float scale[16] = {
      1.25f, 0.0f, 0.0f, 0.0f, 0.0f, 1.25f, 0.0f, 0.0f,
      0.0f,  0.0f, 1.0f, 0.0f, 0.0f, 0.0f,  0.0f, 1.0f,
  };
  [renderer applyTransform:scale];

  XCTAssertTrue(CGPointEqualToPoint(hostView.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(hostView.layer.position, CGPointMake(10.0f, 20.0f)));
}

- (void)testApplyTransformScale {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Scale matrix: scaleX=2, scaleY=3
  float scale[16] = {
      2.0f, 0.0f, 0.0f, 0.0f,  // Column 0: m00=2
      0.0f, 3.0f, 0.0f, 0.0f,  // Column 1: m11=3
      0.0f, 0.0f, 1.0f, 0.0f,  // Column 2
      0.0f, 0.0f, 0.0f, 1.0f   // Column 3
  };

  [renderer applyTransform:scale];

  // Verify scale was applied
  CATransform3D transform = hostView.layer.transform;
  XCTAssertEqual(transform.m11, 2.0f);  // scaleX
  XCTAssertEqual(transform.m22, 3.0f);  // scaleY
}

- (void)testApplyOpacityNormal {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Test 0.5
  [renderer applyOpacity:0.5f];
  XCTAssertEqual(hostView.alpha, 0.5f);

  // Test 0
  [renderer applyOpacity:0.0f];
  XCTAssertEqual(hostView.alpha, 0.0f);

  // Test 1
  [renderer applyOpacity:1.0f];
  XCTAssertEqual(hostView.alpha, 1.0f);
}

- (void)testApplyOpacityClamping {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Greater than 1 should be clamped to 1
  [renderer applyOpacity:1.5f];
  XCTAssertEqual(hostView.alpha, 1.0f);

  // Less than 0 should be clamped to 0
  [renderer applyOpacity:-0.5f];
  XCTAssertEqual(hostView.alpha, 0.0f);
}

- (void)testApplyFilterReset {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];
  hostView.layer.filters = @[];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];
  lynx::tasm::SubtreeProperty prop = {};
  prop.type = lynx::tasm::DisplayListSubtreePropertyOpType::kFilter;
  prop.data.filter.type = LynxFilterTypeNone;
  prop.data.filter.amount = 0.0f;
  [renderer applySubtreeProperties:&prop count:1];

  XCTAssertNil(hostView.layer.filters);
}

- (void)testApplySubtreePropertiesBoth {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Create two properties
  lynx::tasm::SubtreeProperty props[2];

  // Property 1: Transform
  props[0].type = lynx::tasm::DisplayListSubtreePropertyOpType::kTransform;
  float* m = props[0].data.transform;
  // Identity matrix with translation
  memset(m, 0, sizeof(float) * 16);
  m[0] = m[5] = m[10] = m[15] = 1.0f;
  m[12] = 100.0f;  // translateX

  // Property 2: Opacity
  props[1].type = lynx::tasm::DisplayListSubtreePropertyOpType::kOpacity;
  props[1].data.opacity = 0.8f;

  [renderer applySubtreeProperties:props count:2];

  // Verify both were applied (translation now in m41)
  XCTAssertEqual(hostView.layer.transform.m41, 100.0f);
  XCTAssertEqual(hostView.alpha, 0.8f);
}

- (void)testApplySubtreePropertiesEmpty {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Empty array - should not crash
  [renderer applySubtreeProperties:nullptr count:0];

  // If we get here, test passed
  XCTAssertTrue(YES);
}

- (void)testApplySubtreePropertiesNullHost {
  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:nil andSign:1 andContext:nil];

  lynx::tasm::SubtreeProperty props[1];
  props[0].type = lynx::tasm::DisplayListSubtreePropertyOpType::kOpacity;
  props[0].data.opacity = 0.5f;

  // Should not crash with nil host
  [renderer applySubtreeProperties:props count:1];

  XCTAssertTrue(YES);
}

- (void)testApplyTransformNullMatrix {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // nil matrix - should not crash
  [renderer applyTransform:nullptr];

  XCTAssertTrue(YES);
}

- (void)testApplyTransformRotation {
  LynxContainerView* hostView = [[LynxContainerView alloc] init];

  LynxRenderer* renderer = [[LynxRenderer alloc] initWithRenderHost:hostView
                                                            andSign:1
                                                         andContext:nil];

  // Rotation matrix: 90 degrees around Z axis (column-major, C++ column-vector convention)
  // M = [ cos -sin   0   0 ]
  //     [ sin  cos   0   0 ]
  //     [   0    0   1   0 ]
  //     [   0    0   0   1 ]
  // Column 0 = [cos, sin, 0, 0], Column 1 = [-sin, cos, 0, 0]
  float cos90 = 0.0f;
  float sin90 = 1.0f;
  float rotation[16] = {
      cos90,  sin90, 0.0f, 0.0f,  // Column 0: m00, m10, m20, m30
      -sin90, cos90, 0.0f, 0.0f,  // Column 1: m01, m11, m21, m31
      0.0f,   0.0f,  1.0f, 0.0f,  // Column 2: m02, m12, m22, m32
      0.0f,   0.0f,  0.0f, 1.0f   // Column 3: m03, m13, m23, m33
  };

  [renderer applyTransform:rotation];

  // After transpose for CATransform3D (row-vector convention):
  // Row 0 = [cos, sin, 0, 0], Row 1 = [-sin, cos, 0, 0]
  CATransform3D transform = hostView.layer.transform;
  XCTAssertEqualWithAccuracy(transform.m11, cos90, 0.001f);   // m11 = cos
  XCTAssertEqualWithAccuracy(transform.m12, sin90, 0.001f);   // m12 = sin (from col 0 row 1)
  XCTAssertEqualWithAccuracy(transform.m21, -sin90, 0.001f);  // m21 = -sin (from col 1 row 0)
  XCTAssertEqualWithAccuracy(transform.m22, cos90, 0.001f);   // m22 = cos
}

- (void)testUntransformedChildDrawViewKeepsCenterAnchorAndSkipsRedundantWrites {
  using namespace lynx::tasm;
  NSString* tagName = @"geometry-counting-host-for-renderer-test";
  LynxComponentScopeRegistry* registry = [LynxComponentScopeRegistry new];
  [registry registerRendererHost:LynxGeometryCountingHostView.class withName:tagName];
  PlatformRendererContextDarwin context(nil, nil, registry);

  auto parent =
      fml::MakeRefCounted<PlatformRendererDarwin>(&context, 1, PlatformRendererType::kView);
  auto child = fml::MakeRefCounted<PlatformRendererDarwin>(&context, 2,
                                                           lynx::base::String(tagName.UTF8String));
  parent->AddChild(child);

  LynxGeometryCountingHostView* childView = (LynxGeometryCountingHostView*)child->GetUIView();
  XCTAssertTrue([childView isKindOfClass:LynxGeometryCountingHostView.class]);
  childView.setFrameCount = 0;
  childView.setNeedsDisplayCount = 0;
  childView.countingRenderer.syncHostDecorationLayersCount = 0;

  DisplayListBuilder childBuilder;
  childBuilder.Begin(2, PlatformRendererType::kView, 15.0f, 26.0f, 40.0f, 30.0f);
  childBuilder.End();
  child->UpdateDisplayList(childBuilder.Build());

  XCTAssertTrue(CGPointEqualToPoint(childView.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(childView.frame, CGRectMake(15.0f, 26.0f, 40.0f, 30.0f)));
  XCTAssertEqual(childView.setFrameCount, 1);
  XCTAssertEqual(childView.setNeedsDisplayCount, 1);

  DisplayListBuilder parentBuilder;
  parentBuilder.Begin(1, PlatformRendererType::kView, 0.0f, 0.0f, 200.0f, 200.0f);
  parentBuilder.DrawView(2, 15.0f, 26.0f);
  parentBuilder.End();
  parent->UpdateDisplayList(parentBuilder.Build());

  XCTAssertTrue(CGPointEqualToPoint(childView.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(childView.frame, CGRectMake(15.0f, 26.0f, 40.0f, 30.0f)));
  XCTAssertEqual(childView.setFrameCount, 1);
  XCTAssertEqual(childView.countingRenderer.syncHostDecorationLayersCount, 0);

  // Re-applying the same display list must not call setFrame: again and must
  // still call setNeedsDisplay only once.
  DisplayListBuilder childRepeatBuilder;
  childRepeatBuilder.Begin(2, PlatformRendererType::kView, 15.0f, 26.0f, 40.0f, 30.0f);
  childRepeatBuilder.End();
  child->UpdateDisplayList(childRepeatBuilder.Build());

  XCTAssertEqual(childView.setFrameCount, 1);
  XCTAssertEqual(childView.setNeedsDisplayCount, 2);

  // When DrawView moves the child to a new offset, keep center anchor and update frame once.
  DisplayListBuilder parentMoveBuilder;
  parentMoveBuilder.Begin(1, PlatformRendererType::kView, 0.0f, 0.0f, 200.0f, 200.0f);
  parentMoveBuilder.DrawView(2, 22.0f, 33.0f);
  parentMoveBuilder.End();
  parent->UpdateDisplayList(parentMoveBuilder.Build());

  XCTAssertTrue(CGPointEqualToPoint(childView.layer.anchorPoint, CGPointMake(0.5f, 0.5f)));
  XCTAssertTrue(CGRectEqualToRect(childView.frame, CGRectMake(22.0f, 33.0f, 40.0f, 30.0f)));
  XCTAssertEqual(childView.setFrameCount, 2);
  XCTAssertEqual(childView.countingRenderer.syncHostDecorationLayersCount, 1);
}

- (void)testFullDisplayListWithTransformAppliesFinalGeometryAndSyncsDecorationsOnce {
  using namespace lynx::tasm;
  NSString* tagName = @"geometry-counting-transform-host-test";
  LynxComponentScopeRegistry* registry = [LynxComponentScopeRegistry new];
  [registry registerRendererHost:LynxGeometryCountingHostView.class withName:tagName];
  PlatformRendererContextDarwin context(nil, nil, registry);

  PlatformRendererDarwin renderer(&context, 13, lynx::base::String(tagName.UTF8String));
  LynxGeometryCountingHostView* hostView = (LynxGeometryCountingHostView*)renderer.GetUIView();
  XCTAssertTrue([hostView isKindOfClass:LynxGeometryCountingHostView.class]);
  hostView.setFrameCount = 0;
  hostView.setNeedsDisplayCount = 0;
  hostView.countingRenderer.syncHostDecorationLayersCount = 0;

  DisplayListBuilder builder;
  lynx::gfx::Matrix44 transform;
  transform.preTranslate(20.0f, 30.0f, 0.0f);
  builder.Transform(transform);
  builder.Opacity(0.5f);
  builder.Begin(13, PlatformRendererType::kView, 135.0f, 45.0f, 120.0f, 80.0f);
  builder.End();
  renderer.UpdateDisplayList(builder.Build());

  XCTAssertTrue(CGPointEqualToPoint(hostView.layer.anchorPoint, CGPointZero));
  XCTAssertTrue(CGPointEqualToPoint(hostView.layer.position, CGPointMake(135.0f, 45.0f)));
  XCTAssertTrue(CGRectEqualToRect(hostView.bounds, CGRectMake(0.0f, 0.0f, 120.0f, 80.0f)));
  XCTAssertEqualWithAccuracy(hostView.layer.transform.m41, 20.0f, 0.001f);
  XCTAssertEqualWithAccuracy(hostView.layer.transform.m42, 30.0f, 0.001f);
  XCTAssertEqualWithAccuracy(hostView.alpha, 0.5f, 0.001f);
  XCTAssertEqual(hostView.setFrameCount, 0);
  XCTAssertEqual(hostView.setNeedsDisplayCount, 1);
  // Only the final updateDisplayList sync runs (via applier), not an extra early
  // syncHostDecorationLayers from OnUpdateSubtreeProperties.
  XCTAssertEqual(hostView.countingRenderer.syncHostDecorationLayersCount, 0);
}

@end
