// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_
#define CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_

#include <jni.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/resource/lynx_resource_handle.h"

namespace lynx {
namespace shell {

// Atomically acquires ownership. The Java reference keeps the native holder
// alive; invalidation only releases the holder's snapshot ownership.
std::shared_ptr<pub::LynxResourceHandle> GetResourceHandleFromJavaObject(
    JNIEnv* env, jobject java_handle);

// Resolves a non-empty immutable snapshot from a Java LynxResourceHandle.
// Returns nullptr on JNI exception or invalid/unreadable/empty handles,
// writing a diagnostic message to |error| when non-null and no JNI exception
// is pending.
std::shared_ptr<const std::vector<uint8_t>> ResolveResourceHandleSnapshot(
    JNIEnv* env, jobject java_handle, std::string* error);

// Verifies a retained template snapshot via the native security service or the
// legacy Java service fallback. |verify_start| and |verify_end| are optional
// microsecond timestamps. Returns false on verification failure or pending JNI
// exception, writing a diagnostic message to |error_message| when non-null and
// no JNI exception is pending.
bool VerifyResourceHandleTemplate(
    JNIEnv* env, const std::shared_ptr<const std::vector<uint8_t>>& snapshot,
    jstring j_url, const std::string& utf8_url, jobject target, jobject service,
    jboolean native_verification, uint64_t* verify_start, uint64_t* verify_end,
    std::string* error_message);

}  // namespace shell
}  // namespace lynx

#endif  // CORE_RESOURCE_LYNX_RESOURCE_HANDLE_ANDROID_H_
