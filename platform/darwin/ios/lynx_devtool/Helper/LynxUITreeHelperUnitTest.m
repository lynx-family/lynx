// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxRootUI.h>
#import <Lynx/LynxUIContext.h>
#import <LynxDevtool/LynxUITreeHelper.h>
#import <OCMock/OCMock.h>
#import <XCTest/XCTest.h>

extern NSString* const ScreenshotModeLynxView;
extern NSString* const ScreenshotModeFullScreen;

@interface LynxUITreeTestTextField : UITextField
@property(nonatomic, readonly) NSString* unexpectedProperty;
@property(nonatomic, assign) BOOL getterCalled;
@property(nonatomic, assign) NSUInteger valueForKeyCallCount;
@end

@implementation LynxUITreeTestTextField
- (id)valueForKey:(NSString*)key {
  _valueForKeyCallCount++;
  return [super valueForKey:key];
}

- (NSString*)unexpectedProperty {
  self.getterCalled = YES;
  return @"unexpected";
}
@end

@interface LynxUITreeHelperUnitTest : XCTestCase

@end

@implementation LynxUITreeHelperUnitTest {
  LynxUITreeHelper* _uiTreeHelper;
  LynxUIOwner* _uiOwner;
  LynxUIContext* _uiContext;
}

- (void)setUp {
  // Put setup code here. This method is called before the invocation of each test method in the
  // class.
  _uiTreeHelper = [[LynxUITreeHelper alloc] init];
  _uiTreeHelper = OCMPartialMock(_uiTreeHelper);
  _uiOwner = OCMClassMock([LynxUIOwner class]);
  _uiContext = OCMClassMock([LynxUIContext class]);
  [_uiTreeHelper attachLynxUIOwner:_uiOwner];
}

- (void)tearDown {
  _uiTreeHelper = nil;
  _uiOwner = nil;
  _uiContext = nil;
}

- (void)testGetUINodeInfoAvoidsKVCAndUnknownTextFieldGetters {
  LynxUITreeTestTextField* field = [[LynxUITreeTestTextField alloc] init];
  field.tag = 42;
  LynxUI* ui = [[LynxUI alloc] initWithView:field];
  OCMStub([_uiOwner findUIBySign:1]).andReturn(ui);

  field.valueForKeyCallCount = 0;
  NSString* json = [_uiTreeHelper getUINodeInfo:1];
  XCTAssertEqual(field.valueForKeyCallCount, 0u);
  NSData* data = [json dataUsingEncoding:NSUTF8StringEncoding];
  NSDictionary* info = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  XCTAssertFalse(field.getterCalled);
  XCTAssertEqualObjects(info[@"view"][@"name"], NSStringFromClass(field.class));
  NSDictionary* props = info[@"view"][@"readonlyProps"];
  XCTAssertEqualObjects(props[@"tag"], @"42");
  XCTAssertNil(props[@"unexpectedProperty"]);
  XCTAssertNil(props[@"text"]);
  XCTAssertNotNil(info[@"editableProps"][@"frame"]);
  XCTAssertNotNil(info[@"layers"][@"CALayer"]);
}

- (void)testGetRectToWindowFallbackToRootViewWhenRootUIRectIsEmpty {
  UIView* rootView = [[UIView alloc] initWithFrame:CGRectMake(10, 20, 100, 200)];
  OCMStub([_uiOwner getRootSign]).andReturn(1);
  OCMStub([_uiOwner findUIBySign:1]).andReturn(nil);
  OCMStub([_uiOwner uiContext]).andReturn(_uiContext);
  OCMStub([_uiContext rootView]).andReturn(rootView);

  CGRect rect = [_uiTreeHelper getRectToWindow];
  CGFloat scale = UIScreen.mainScreen.scale;

  XCTAssertEqualWithAccuracy(rect.size.width, 100 * scale, 0.001);
  XCTAssertEqualWithAccuracy(rect.size.height, 200 * scale, 0.001);
}

@end
