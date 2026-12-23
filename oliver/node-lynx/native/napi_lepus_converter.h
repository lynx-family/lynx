// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef OLIVER_NODE_LYNX_NATIVE_NAPI_LEPUS_CONVERTER_H_
#define OLIVER_NODE_LYNX_NATIVE_NAPI_LEPUS_CONVERTER_H_

#include <node_api.h>

#include <string>

#include "base/include/value/base_value.h"

namespace lynx::node {

// Clears a pending JS exception. Returns false when there is none.
bool TakePendingException(napi_env env, napi_value* out = nullptr);
bool NapiIsType(napi_env env, napi_value value, napi_valuetype expected);
bool ReadUtf8String(napi_env env, napi_value value, std::string* out);
std::string ExtractErrorMessage(napi_env env, napi_value value,
                                const char* fallback);
// Clears any pending exception and describes the failure.
std::string ConsumeNapiError(napi_env env, napi_status status,
                             const char* fallback = nullptr);

// On failure these return false and describe the problem in `err`.
bool ConvertNapiToLepus(napi_env env, napi_value value, lepus::Value* out,
                        std::string* err);
bool ConvertLepusToNapi(napi_env env, const lepus::Value& value,
                        napi_value* out, std::string* err);

}  // namespace lynx::node

#endif  // OLIVER_NODE_LYNX_NATIVE_NAPI_LEPUS_CONVERTER_H_
