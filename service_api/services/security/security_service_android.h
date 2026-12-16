// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef SERVICE_API_SERVICES_SECURITY_SECURITY_SERVICE_ANDROID_H_
#define SERVICE_API_SERVICES_SECURITY_SECURITY_SERVICE_ANDROID_H_

#include <jni.h>

namespace lynx::service::security_service {

// Borrowed context for one synchronous VerifyTASM call. The selected Java
// service, rather than a process-wide singleton, owns the host policy.
struct AndroidVerificationContext {
  JNIEnv* env;
  // Null when only a native verifier is registered; signature verification
  // still runs.
  jobject service;
  jobject target;
};

}  // namespace lynx::service::security_service

#endif  // SERVICE_API_SERVICES_SECURITY_SECURITY_SERVICE_ANDROID_H_
