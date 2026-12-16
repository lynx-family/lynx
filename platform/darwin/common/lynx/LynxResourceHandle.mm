// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Lynx/LynxResourceHandle.h>

#include <memory>
#include <string>
#include <utility>

#import "LynxResourceHandle+Internal.h"

namespace {

lynx::pub::LynxResourceHandle::CreateResult CreateFileResourceHandle(NSString* filePath) {
  const char* utf8Path = filePath.UTF8String;
  return lynx::pub::LynxResourceHandle::CreateFile(utf8Path == nullptr ? "" : utf8Path);
}

}  // namespace

@implementation LynxResourceHandle {
  std::shared_ptr<lynx::pub::LynxResourceHandle> _resourceHandle;
}

- (nullable instancetype)initWithFilePath:(NSString*)filePath {
  auto result = CreateFileResourceHandle(filePath);
  if (!result.has_value()) {
    return nil;
  }

  if (self = [super init]) {
    _filePath = [filePath copy];
    _resourceHandle = std::move(result.value());
  }
  return self;
}

- (nullable NSData*)readAllBytes {
  auto handle = [self rawResourceHandle];
  if (handle == nullptr) {
    return nil;
  }

  auto result = handle->GetData();
  if (!result.has_value() || result.value() == nullptr) {
    return nil;
  }
  const auto& bytes = *result.value();
  if (bytes.empty()) {
    return [NSData data];
  }
  return [NSData dataWithBytes:bytes.data() length:bytes.size()];
}

- (NSInteger)size {
  auto handle = [self rawResourceHandle];
  return handle == nullptr ? -1 : static_cast<NSInteger>(handle->Size());
}

- (BOOL)isValid {
  return std::atomic_load(&_resourceHandle) != nullptr;
}

- (void)invalidate {
  std::atomic_store(&_resourceHandle, std::shared_ptr<lynx::pub::LynxResourceHandle>{});
}

- (std::shared_ptr<lynx::pub::LynxResourceHandle>)rawResourceHandle {
  return std::atomic_load(&_resourceHandle);
}

- (std::shared_ptr<const std::vector<uint8_t>>)snapshotWithErrorMessage:
    (NSString* _Nullable* _Nullable)errorMessage {
  auto setError = [&](NSString* message) {
    if (errorMessage != nullptr) {
      *errorMessage = message;
    }
  };
  auto handle = [self rawResourceHandle];
  if (handle == nullptr) {
    setError([NSString
        stringWithFormat:@"Cannot read from an invalidated resource handle: %@", _filePath]);
    return nullptr;
  }
  auto result = handle->GetData();
  if (!result.has_value() || result.value() == nullptr) {
    setError([NSString stringWithFormat:@"Failed to read resource: %@", _filePath]);
    return nullptr;
  }
  if (result.value()->empty()) {
    setError(@"Cannot read from an empty resource");
    return nullptr;
  }
  return std::move(result.value());
}

+ (nullable NSData*)dataWithSnapshot:(std::shared_ptr<const std::vector<uint8_t>>)snapshot {
  if (!snapshot) {
    return nil;
  }
  if (snapshot->empty()) {
    return [NSData data];
  }
  return [[NSData alloc] initWithBytesNoCopy:const_cast<uint8_t*>(snapshot->data())
                                      length:snapshot->size()
                                 deallocator:^(__unused void* bytes, __unused NSUInteger length) {
                                   (void)snapshot;
                                 }];
}

@end
