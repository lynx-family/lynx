// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_NAPI_VALUE_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_NAPI_VALUE_H_

#include <optional>

#include "base/include/value/base_value.h"
#include "third_party/binding/napi/shim/shim_napi.h"

namespace lynx::shell {

// Trusted built-in handles captured when a realm boots, before tool code runs.
struct NapiValueIntrinsics {
  Napi::FunctionReference get_prototype_of;
  Napi::ObjectReference object_prototype;
  Napi::FunctionReference object_keys;

  static NapiValueIntrinsics Capture(Napi::Env env);
  void Reset();
  bool IsValid() const {
    return !get_prototype_of.IsEmpty() && !object_prototype.IsEmpty() &&
           !object_keys.IsEmpty();
  }
};

// Copies data between VMs without sharing JS references. Rejects executable,
// cyclic, deep (>64) and exotic objects instead of silently serializing them.
std::optional<lepus::Value> SnapshotNapiValue(
    Napi::Value input, const NapiValueIntrinsics* intrinsics = nullptr);

Napi::Value RestoreNapiValue(Napi::Env env, const lepus::Value& value);

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_NAPI_VALUE_H_
