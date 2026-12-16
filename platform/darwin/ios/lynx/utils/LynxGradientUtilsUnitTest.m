// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxCSSType.h>
#import <Lynx/LynxGradient.h>
#import <Lynx/LynxGradientUtils.h>
#import <XCTest/XCTest.h>

@interface LynxGradientUtilsUnitTest : XCTestCase

@end

@implementation LynxGradientUtilsUnitTest

- (void)setUp {
}

- (void)tearDown {
  // Put teardown code here. This method is called after the invocation of each test method in the
  // class.
}

- (void)testParseLinearGradient {
  NSString* gradientDef = @"linear-gradient(to right, red 25%, blue 75%)";
  struct LynxLengthContext context = (struct LynxLengthContext){100.f, .font_scale_sp_only = true};
  NSArray* array = [LynxGradientUtils getGradientArrayFromString:gradientDef
                                               withLengthContext:context];
  // [type, gradient_data]
  XCTAssertEqual(2, [array count]);
  XCTAssertEqual(LynxBackgroundImageLinearGradient, [[array objectAtIndex:0] intValue]);
  XCTAssertTrue([[array objectAtIndex:1] isKindOfClass:[NSArray class]]);
  // [direction degree, color array, position array, direction type]
  NSArray* gradientArray = [array objectAtIndex:1];
  XCTAssertEqual(4, [gradientArray count]);
  XCTAssertEqual([[gradientArray objectAtIndex:3] intValue], LynxLinearGradientDirectionToRight);
  XCTAssertTrue([[gradientArray objectAtIndex:1] isKindOfClass:[NSArray class]]);
  NSArray* colorArray = [gradientArray objectAtIndex:1];
  NSArray* expectedColor = @[ @0xffff0000, @0xff0000ff ];
  XCTAssertTrue([colorArray isEqualToArray:expectedColor]);
  XCTAssertTrue([[gradientArray objectAtIndex:2] isKindOfClass:[NSArray class]]);
  NSArray* positionArray = [gradientArray objectAtIndex:2];
  NSArray* expectedPosition = @[ @25, @75 ];
  XCTAssertTrue([positionArray isEqualToArray:expectedPosition]);
}

- (void)testParseRadialGradient {
  NSString* gradientDef = @"radial-gradient(ellipse 10px 5px at top, red, transparent)";
  struct LynxLengthContext context =
      (struct LynxLengthContext){100.f, .layouts_unit_per_px = 1,
                                 .physical_pixels_per_layout_unit = 1, .font_scale_sp_only = true};
  NSArray* array = [LynxGradientUtils getGradientArrayFromString:gradientDef
                                               withLengthContext:context];
  XCTAssertNotEqual(0, [array count]);
  // [type, gradient_data]
  XCTAssertEqual(LynxBackgroundImageRadialGradient, [[array objectAtIndex:0] intValue]);
  XCTAssertTrue([[array objectAtIndex:1] isKindOfClass:[NSArray class]]);
  NSArray* gradientArray = [array objectAtIndex:1];
  // [shape array, color array, position array]
  XCTAssertTrue([[gradientArray objectAtIndex:0] isKindOfClass:[NSArray class]]);
  NSArray* shapeArray = [gradientArray objectAtIndex:0];
  /**
     0 - shape
     1 - shape size type
     2 - posXVal
     3 - posXType
     4 - posYVal
     5 - posYType
     6 - sizeX pattern
     7 - sizeX val
     8 - sizeY pattern
     9 - sizeY val
     10 - computed sizeX val
     11 - computed sizeX unit
     12 - computed sizeY val
     13 - computed sizeY unit
   */
  NSArray* expectedShape = @[
    @(LynxRadialGradientShapeEllipse), @(LynxRadialGradientSizeLength),
    @(-LynxBackgroundPositionCenter), @(LynxBackgroundPositionCenter),
    @(-LynxBackgroundPositionTop), @(LynxBackgroundPositionTop), @5 /*PX*/, @10, @5, @5, @10, @0,
    @5, @0
  ];
  XCTAssertTrue([shapeArray isEqualToArray:expectedShape]);

  NSArray* expectedColor = @[ @0xffff0000, @0x00000000 ];
  NSArray* colorArray = [gradientArray objectAtIndex:1];
  XCTAssertTrue([colorArray isEqualToArray:expectedColor]);
  NSArray* positionArray = [gradientArray objectAtIndex:2];
  XCTAssertEqual([positionArray count], 0);
}

- (void)testInvalid {
  NSString* gradientDef = @"unknown-gradient(ellipse 10px 5px )";
  struct LynxLengthContext context =
      (struct LynxLengthContext){100.f, .layouts_unit_per_px = 1,
                                 .physical_pixels_per_layout_unit = 1, .font_scale_sp_only = true};
  NSArray* array = [LynxGradientUtils getGradientArrayFromString:gradientDef
                                               withLengthContext:context];
  XCTAssertNil(array);
}

- (void)assertColor:(UIColor*)color
                  r:(CGFloat)expectedR
                  g:(CGFloat)expectedG
                  b:(CGFloat)expectedB
                  a:(CGFloat)expectedA {
  CGFloat r = 0, g = 0, b = 0, a = 0;
  XCTAssertTrue([color getRed:&r green:&g blue:&b alpha:&a]);
  XCTAssertEqualWithAccuracy(r, expectedR, 1e-3);
  XCTAssertEqualWithAccuracy(g, expectedG, 1e-3);
  XCTAssertEqualWithAccuracy(b, expectedB, 1e-3);
  XCTAssertEqualWithAccuracy(a, expectedA, 1e-3);
}

- (void)testGradientPreservesUnmodifiedColorsAndClampsDescendingStops {
  LynxGradient* gradient =
      [[LynxGradient alloc] initWithColors:@[ @0x804080c0, @0xff00ff00, @0xff0000ff ]
                                     stops:@[ @30, @20, @100 ]];
  XCTAssertEqual(gradient.colors.count, 3u);
  [self assertColor:gradient.colors[0] r:64 / 255.0 g:128 / 255.0 b:192 / 255.0 a:128 / 255.0];
  XCTAssertEqual(gradient.positionCount, 3u);
  XCTAssertEqual(gradient.positions[0], (CGFloat)0.3);
  XCTAssertEqual(gradient.positions[1], gradient.positions[0]);
  XCTAssertEqual(gradient.positions[2], (CGFloat)1.0);
}

- (void)testGradientTransparentStopAtHardEdge {
  LynxGradient* gradient =
      [[LynxGradient alloc] initWithColors:@[ @0xffff0000, @0x00000000, @0xff0000ff ]
                                     stops:@[ @25, @25, @100 ]];
  XCTAssertEqual(gradient.colors.count, 3u);
  [self assertColor:gradient.colors[1] r:0.0 g:0.0 b:1.0 a:0.0];
  XCTAssertEqual(gradient.positionCount, 3u);
  XCTAssertEqual(gradient.positions[0], gradient.positions[1]);
  XCTAssertEqual(gradient.positions[1], (CGFloat)0.25);
}

- (void)testGradientTransparentStopNormalization {
  // linear-gradient(red, transparent) -> transparent inherits red RGB
  LynxGradient* redToTransparent =
      [[LynxGradient alloc] initWithColors:@[ @0xffff0000, @0x00000000 ] stops:@[]];
  XCTAssertEqual(redToTransparent.colors.count, 2u);
  XCTAssertEqual(redToTransparent.positionCount, 0u);
  XCTAssertTrue(redToTransparent.positions == nil);
  [self assertColor:redToTransparent.colors[0] r:1.0 g:0.0 b:0.0 a:1.0];
  [self assertColor:redToTransparent.colors[1] r:1.0 g:0.0 b:0.0 a:0.0];

  // linear-gradient(transparent, blue) -> transparent inherits blue RGB
  LynxGradient* transparentToBlue =
      [[LynxGradient alloc] initWithColors:@[ @0x00000000, @0xff0000ff ] stops:@[]];
  XCTAssertEqual(transparentToBlue.colors.count, 2u);
  XCTAssertEqual(transparentToBlue.positionCount, 0u);
  [self assertColor:transparentToBlue.colors[0] r:0.0 g:0.0 b:1.0 a:0.0];
  [self assertColor:transparentToBlue.colors[1] r:0.0 g:0.0 b:1.0 a:1.0];

  // linear-gradient(red, transparent, blue) -> split middle transparent stop
  LynxGradient* redTransparentBlue =
      [[LynxGradient alloc] initWithColors:@[ @0xffff0000, @0x00000000, @0xff0000ff ] stops:@[]];
  XCTAssertEqual(redTransparentBlue.colors.count, 4u);
  XCTAssertEqual(redTransparentBlue.positionCount, 4u);
  XCTAssertTrue(redTransparentBlue.positions != nil);
  [self assertColor:redTransparentBlue.colors[0] r:1.0 g:0.0 b:0.0 a:1.0];
  [self assertColor:redTransparentBlue.colors[1] r:1.0 g:0.0 b:0.0 a:0.0];
  [self assertColor:redTransparentBlue.colors[2] r:0.0 g:0.0 b:1.0 a:0.0];
  [self assertColor:redTransparentBlue.colors[3] r:0.0 g:0.0 b:1.0 a:1.0];
  XCTAssertEqualWithAccuracy(redTransparentBlue.positions[0], 0.0, 1e-5);
  XCTAssertEqualWithAccuracy(redTransparentBlue.positions[1], 0.5, 1e-5);
  XCTAssertEqualWithAccuracy(redTransparentBlue.positions[2], 0.5, 1e-5);
  XCTAssertEqualWithAccuracy(redTransparentBlue.positions[3], 1.0, 1e-5);

  // linear-gradient(red, transparent, red) -> same RGB neighbors, no split
  LynxGradient* redTransparentRed =
      [[LynxGradient alloc] initWithColors:@[ @0xffff0000, @0x00000000, @0xffff0000 ] stops:@[]];
  XCTAssertEqual(redTransparentRed.colors.count, 3u);
  XCTAssertEqual(redTransparentRed.positionCount, 0u);
  [self assertColor:redTransparentRed.colors[1] r:1.0 g:0.0 b:0.0 a:0.0];

  // Consecutive transparent stops with explicit positions
  LynxGradient* consecutive =
      [[LynxGradient alloc] initWithColors:@[ @0xffff0000, @0x00000000, @0x00000000, @0xff0000ff ]
                                     stops:@[ @0, @30, @70, @100 ]];
  XCTAssertEqual(consecutive.colors.count, 4u);
  XCTAssertEqual(consecutive.positionCount, 4u);
  [self assertColor:consecutive.colors[1] r:1.0 g:0.0 b:0.0 a:0.0];
  [self assertColor:consecutive.colors[2] r:0.0 g:0.0 b:1.0 a:0.0];
  XCTAssertEqualWithAccuracy(consecutive.positions[1], 0.3, 1e-5);
  XCTAssertEqualWithAccuracy(consecutive.positions[2], 0.7, 1e-5);
}

@end
