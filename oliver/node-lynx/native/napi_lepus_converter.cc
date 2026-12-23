// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/napi_lepus_converter.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "core/base/js_constants.h"

namespace lynx::node {

namespace {

constexpr size_t kMaxDepth = 100;

struct ScopedHandleScope {
  napi_env env;
  napi_handle_scope scope = nullptr;
  napi_status status;
  explicit ScopedHandleScope(napi_env e)
      : env(e), status(napi_open_handle_scope(e, &scope)) {}
  ~ScopedHandleScope() {
    if (status == napi_ok && scope) napi_close_handle_scope(env, scope);
  }
};

bool Fail(std::string* err, std::string message) {
  if (err) *err = std::move(message);
  return false;
}

}  // namespace

bool TakePendingException(napi_env env, napi_value* out) {
  bool pending = false;
  if (!env || napi_is_exception_pending(env, &pending) != napi_ok || !pending) {
    return false;
  }
  napi_value ignored = nullptr;
  napi_get_and_clear_last_exception(env, out ? out : &ignored);
  return true;
}

bool NapiIsType(napi_env env, napi_value value, napi_valuetype expected) {
  napi_valuetype actual = napi_undefined;
  return env && value && napi_typeof(env, value, &actual) == napi_ok &&
         actual == expected;
}

bool ReadUtf8String(napi_env env, napi_value value, std::string* out) {
  size_t length = 0;
  if (!NapiIsType(env, value, napi_string) ||
      napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok) {
    return false;
  }
  std::string buffer(length + 1, '\0');
  if (length > 0 &&
      napi_get_value_string_utf8(env, value, buffer.data(), buffer.size(),
                                 &length) != napi_ok) {
    return false;
  }
  buffer.resize(length);
  *out = std::move(buffer);
  return true;
}

std::string ExtractErrorMessage(napi_env env, napi_value value,
                                const char* fallback) {
  if (!env || !value) return fallback;
  std::string message;
  napi_value prop = nullptr;
  if (NapiIsType(env, value, napi_object) &&
      napi_get_named_property(env, value, "message", &prop) == napi_ok &&
      ReadUtf8String(env, prop, &message) && !message.empty()) {
    return message;
  }
  TakePendingException(env);
  if (napi_coerce_to_string(env, value, &prop) == napi_ok &&
      ReadUtf8String(env, prop, &message) && !message.empty()) {
    return message;
  }
  TakePendingException(env);
  return fallback;
}

std::string ConsumeNapiError(napi_env env, napi_status status,
                             const char* fallback) {
  napi_value exception = nullptr;
  if (TakePendingException(env, &exception)) {
    return ExtractErrorMessage(env, exception,
                               fallback ? fallback : "N-API exception");
  }
  return fallback ? fallback
                  : "N-API error " + std::to_string(static_cast<int>(status));
}

namespace {

#define CHECK_NAPI(call)                                  \
  do {                                                    \
    if (napi_status status_ = (call); status_ != napi_ok) \
      return Fail(err, ConsumeNapiError(env, status_));   \
  } while (0)

bool ConvertNapiToLepusImpl(napi_env env, napi_value value, lepus::Value* out,
                            std::string* err, size_t depth) {
  if (!value) return Fail(err, "Invalid null N-API value");
  napi_valuetype type = napi_undefined;
  CHECK_NAPI(napi_typeof(env, value, &type));
  if (type != napi_object) {
    if (type == napi_null) {
      out->SetNil();
    } else if (type == napi_boolean) {
      bool flag = false;
      CHECK_NAPI(napi_get_value_bool(env, value, &flag));
      *out = lepus::Value(flag);
    } else if (type == napi_number) {
      double num = 0.0;
      CHECK_NAPI(napi_get_value_double(env, value, &num));
      *out = lepus::Value(num);
    } else if (type == napi_bigint) {
      int64_t signed_val = 0;
      uint64_t unsigned_val = 0;
      bool lossless = false;
      CHECK_NAPI(
          napi_get_value_bigint_int64(env, value, &signed_val, &lossless));
      if (lossless) {
        *out = lepus::Value(signed_val);
      } else {
        CHECK_NAPI(
            napi_get_value_bigint_uint64(env, value, &unsigned_val, &lossless));
        if (!lossless) return Fail(err, "BigInt value exceeds 64-bit range");
        *out = lepus::Value(unsigned_val);
      }
    } else if (type == napi_string) {
      std::string text;
      if (!ReadUtf8String(env, value, &text)) {
        return Fail(err, ConsumeNapiError(env, napi_generic_failure));
      }
      *out = lepus::Value(std::move(text));
    } else {
      out->SetUndefined();
    }
    return true;
  }

  // napi_is_buffer accepts every ArrayBufferView, not only Buffer.
  bool is_view = false;
  bool is_array_buffer = false;
  CHECK_NAPI(napi_is_buffer(env, value, &is_view));
  CHECK_NAPI(napi_is_arraybuffer(env, value, &is_array_buffer));
  if (is_view || is_array_buffer) {
    void* data = nullptr;
    size_t length = 0;
    CHECK_NAPI(is_view ? napi_get_buffer_info(env, value, &data, &length)
                       : napi_get_arraybuffer_info(env, value, &data, &length));
    auto copy = std::make_unique<uint8_t[]>(length);
    if (length > 0) std::memcpy(copy.get(), data, length);
    *out = lepus::Value(lepus::ByteArray::Create(std::move(copy), length));
    return true;
  }
  if (depth >= kMaxDepth) {
    return Fail(err, "Circular reference or nesting deeper than 100 levels");
  }

  bool is_array = false;
  CHECK_NAPI(napi_is_array(env, value, &is_array));
  if (is_array) {
    uint32_t length = 0;
    CHECK_NAPI(napi_get_array_length(env, value, &length));
    auto array = lepus::CArray::Create();
    for (uint32_t i = 0; i < length; ++i) {
      ScopedHandleScope scope(env);
      CHECK_NAPI(scope.status);
      napi_value item = nullptr;
      lepus::Value elem;
      CHECK_NAPI(napi_get_element(env, value, i, &item));
      if (!ConvertNapiToLepusImpl(env, item, &elem, err, depth + 1)) {
        return false;
      }
      array->push_back(std::move(elem));
    }
    *out = lepus::Value(std::move(array));
    return true;
  }

  napi_value keys = nullptr;
  uint32_t count = 0;
  CHECK_NAPI(napi_get_all_property_names(
      env, value, napi_key_own_only,
      static_cast<napi_key_filter>(napi_key_enumerable | napi_key_skip_symbols),
      napi_key_numbers_to_strings, &keys));
  CHECK_NAPI(napi_get_array_length(env, keys, &count));
  auto dict = lepus::Dictionary::Create();
  for (uint32_t i = 0; i < count; ++i) {
    ScopedHandleScope scope(env);
    CHECK_NAPI(scope.status);
    napi_value key_val = nullptr;
    napi_value prop_val = nullptr;
    std::string key;
    lepus::Value converted;
    CHECK_NAPI(napi_get_element(env, keys, i, &key_val));
    if (!ReadUtf8String(env, key_val, &key)) {
      return Fail(err, ConsumeNapiError(env, napi_string_expected));
    }
    CHECK_NAPI(napi_get_property(env, value, key_val, &prop_val));
    if (!ConvertNapiToLepusImpl(env, prop_val, &converted, err, depth + 1)) {
      return false;
    }
    dict->SetValue(base::String(std::move(key)), std::move(converted));
  }
  *out = lepus::Value(std::move(dict));
  return true;
}

bool ConvertLepusToNapiImpl(napi_env env, const lepus::Value& value,
                            napi_value* out, std::string* err, size_t depth) {
  *out = nullptr;
  napi_value result = nullptr;
  if (value.IsByteArray()) {
    const auto bytes = value.ByteArray();
    const size_t length = bytes ? bytes->GetLength() : 0;
    const uint8_t* ptr = bytes ? bytes->GetPtr() : nullptr;
    void* dst = nullptr;
    if (length > 0 && !ptr) return Fail(err, "ByteArray has null data");
    CHECK_NAPI(length == 0
                   ? napi_create_buffer(env, 0, &dst, &result)
                   : napi_create_buffer_copy(env, length, ptr, &dst, &result));
    *out = result;
    return result != nullptr;
  }
  if (value.IsArray() || value.IsTable()) {
    if (depth >= kMaxDepth) return Fail(err, "Maximum nesting depth exceeded");
    if (value.IsArray()) {
      const auto array = value.Array();
      const size_t length = array ? array->size() : 0;
      CHECK_NAPI(napi_create_array_with_length(env, length, &result));
      for (size_t i = 0; i < length; ++i) {
        ScopedHandleScope scope(env);
        CHECK_NAPI(scope.status);
        napi_value elem = nullptr;
        if (!ConvertLepusToNapiImpl(env, array->get(i), &elem, err,
                                    depth + 1)) {
          return false;
        }
        CHECK_NAPI(
            napi_set_element(env, result, static_cast<uint32_t>(i), elem));
      }
    } else {
      const auto dict = value.Table();
      CHECK_NAPI(napi_create_object(env, &result));
      if (dict) {
        for (const auto& entry : *dict) {
          ScopedHandleScope scope(env);
          CHECK_NAPI(scope.status);
          const auto& key_str = entry.first.str();
          napi_value key_val = nullptr;
          napi_value prop_val = nullptr;
          CHECK_NAPI(napi_create_string_utf8(env, key_str.data(),
                                             key_str.size(), &key_val));
          if (!ConvertLepusToNapiImpl(env, entry.second, &prop_val, err,
                                      depth + 1)) {
            return false;
          }
          CHECK_NAPI(napi_set_property(env, result, key_val, prop_val));
        }
      }
    }
    *out = result;
    return true;
  }

  napi_status status = napi_ok;
  if (value.IsNil()) {
    status = napi_get_null(env, &result);
  } else if (value.IsBool()) {
    status = napi_get_boolean(env, value.Bool(), &result);
  } else if (value.IsNaN()) {
    status = napi_create_double(env, std::numeric_limits<double>::quiet_NaN(),
                                &result);
  } else if (value.IsInt64()) {
    const int64_t num = value.Int64();
    status = (num < runtime::js::kMinJavaScriptNumber ||
              num > runtime::js::kMaxJavaScriptNumber)
                 ? napi_create_bigint_int64(env, num, &result)
                 : napi_create_int64(env, num, &result);
  } else if (value.IsUInt64()) {
    const uint64_t num = value.UInt64();
    status = num > static_cast<uint64_t>(runtime::js::kMaxJavaScriptNumber)
                 ? napi_create_bigint_uint64(env, num, &result)
                 : napi_create_int64(env, static_cast<int64_t>(num), &result);
  } else if (value.IsNumber()) {
    status = napi_create_double(env, value.Number(), &result);
  } else if (value.IsString()) {
    const std::string_view text = value.StringView();
    status = napi_create_string_utf8(env, text.data(), text.size(), &result);
  } else {
    status = napi_get_undefined(env, &result);
  }
  CHECK_NAPI(status);
  *out = result;
  return result != nullptr;
}

#undef CHECK_NAPI

}  // namespace

bool ConvertNapiToLepus(napi_env env, napi_value value, lepus::Value* out,
                        std::string* err) {
  if (ConvertNapiToLepusImpl(env, value, out, err, 0)) return true;
  out->SetUndefined();
  TakePendingException(env);
  return false;
}

bool ConvertLepusToNapi(napi_env env, const lepus::Value& value,
                        napi_value* out, std::string* err) {
  return ConvertLepusToNapiImpl(env, value, out, err, 0);
}

}  // namespace lynx::node
