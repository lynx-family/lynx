// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_
#define CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_

#include <jni.h>

#include <memory>

#include "core/resource/lynx_resource_handle.h"

namespace lynx {
namespace shell {

// Atomically acquires ownership. The Java reference keeps the native holder
// alive; invalidation only releases the holder's snapshot ownership.
std::shared_ptr<pub::LynxResourceHandle> GetResourceHandleFromJavaObject(
    JNIEnv* env, jobject java_handle);

}  // namespace shell
}  // namespace lynx

#endif  // CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_
