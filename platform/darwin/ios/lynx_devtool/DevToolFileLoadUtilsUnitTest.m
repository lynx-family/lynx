// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <BaseDevtool/DevToolFileLoadUtils.h>
#import <XCTest/XCTest.h>

static NSString *const kResourceBundle = @"DevToolFileLoadUtilsTestResources";

@interface DevToolFileLoadUtilsUnitTest : XCTestCase
@property(nonatomic, strong) NSURL *containerURL;
@end

@implementation DevToolFileLoadUtilsUnitTest

- (void)setUp {
  [super setUp];
  NSString *directory =
      [NSTemporaryDirectory() stringByAppendingPathComponent:[NSUUID UUID].UUIDString];
  self.containerURL = [NSURL fileURLWithPath:directory isDirectory:YES];
  [self createDirectory:@""];
}

- (void)tearDown {
  [[NSFileManager defaultManager] removeItemAtURL:self.containerURL error:nil];
  [super tearDown];
}

- (void)createDirectory:(NSString *)path {
  NSError *error = nil;
  XCTAssertTrue([[NSFileManager defaultManager]
                           createDirectoryAtURL:[self.containerURL URLByAppendingPathComponent:path]
                    withIntermediateDirectories:YES
                                     attributes:nil
                                          error:&error],
                @"%@", error);
}

- (NSString *)foundPath {
  NSURL *url =
      [DevToolFileLoadUtils URLForResourceBundle:kResourceBundle
                                 containerBundle:[NSBundle bundleWithURL:self.containerURL]];
  return url.URLByResolvingSymlinksInPath.path;
}

- (NSString *)expectedPath:(NSString *)path {
  return [self.containerURL URLByAppendingPathComponent:path].URLByResolvingSymlinksInPath.path;
}

- (void)testFindsBundleInContainer {
  NSString *path = [kResourceBundle stringByAppendingString:@".bundle"];
  [self createDirectory:path];
  XCTAssertEqualObjects([self foundPath], [self expectedPath:path]);
}

- (void)testFindsBundleNestedInSwiftPackageBundle {
  NSString *path =
      [NSString stringWithFormat:@"Lynx_LynxPackageSupport.bundle/%@.bundle", kResourceBundle];
  [self createDirectory:path];
  XCTAssertEqualObjects([self foundPath], [self expectedPath:path]);
}

- (void)testPrefersBundleInContainerOverSwiftPackageBundle {
  NSString *path = [kResourceBundle stringByAppendingString:@".bundle"];
  [self createDirectory:path];
  [self createDirectory:[@"Lynx_LynxPackageSupport.bundle" stringByAppendingPathComponent:path]];
  XCTAssertEqualObjects([self foundPath], [self expectedPath:path]);
}

- (void)testReturnsNilWhenBundleIsMissing {
  XCTAssertNil([self foundPath]);
}

@end
