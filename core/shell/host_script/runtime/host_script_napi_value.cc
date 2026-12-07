// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_napi_value.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"

namespace lynx::shell {
namespace {

bool ResolveObjectIntrinsics(Napi::Env env,
                             const NapiValueIntrinsics* intrinsics,
                             Napi::Function* get_proto_out,
                             Napi::Value* object_proto_out,
                             Napi::Function* object_keys_out) {
  if (intrinsics && intrinsics->IsValid()) {
    *get_proto_out = intrinsics->get_prototype_of.Value();
    *object_proto_out = intrinsics->object_prototype.Value();
    *object_keys_out = intrinsics->object_keys.Value();
    return !get_proto_out->IsEmpty() && !object_proto_out->IsEmpty() &&
           !object_keys_out->IsEmpty();
  }
  auto global = env.Global();
  if (global.IsEmpty() || env.IsExceptionPending()) return false;
  auto ctor_val = global.Get("Object");
  if (env.IsExceptionPending() || ctor_val.IsEmpty() || !ctor_val.IsObject())
    return false;
  auto ctor = ctor_val.As<Napi::Object>();
  auto get_proto = ctor.Get("getPrototypeOf");
  if (env.IsExceptionPending() || get_proto.IsEmpty() ||
      !get_proto.IsFunction())
    return false;
  auto proto = ctor.Get("prototype");
  if (env.IsExceptionPending() || proto.IsEmpty() || !proto.IsObject())
    return false;
  auto keys_fn = ctor.Get("keys");
  if (env.IsExceptionPending() || keys_fn.IsEmpty() || !keys_fn.IsFunction())
    return false;
  *get_proto_out = get_proto.As<Napi::Function>();
  *object_proto_out = proto;
  *object_keys_out = keys_fn.As<Napi::Function>();
  return true;
}

std::optional<lepus::Value> Snapshot(Napi::Value input,
                                     std::vector<Napi::Value>& parents,
                                     const NapiValueIntrinsics* intrinsics) {
  if (input.IsEmpty()) return std::nullopt;
  auto env = input.Env();
  if (!env || env.IsExceptionPending() || parents.size() >= 64)
    return std::nullopt;
  if (input.IsUndefined()) {
    lepus::Value value;
    value.SetUndefined();
    return value;
  }
  if (input.IsNull()) return lepus::Value();
  if (input.IsBoolean()) return lepus::Value(input.As<Napi::Boolean>().Value());
  if (input.IsNumber())
    return lepus::Value(input.As<Napi::Number>().DoubleValue());
  if (input.IsString()) {
    auto text = input.As<Napi::String>().Utf8Value();
    return env.IsExceptionPending()
               ? std::nullopt
               : std::optional<lepus::Value>(std::move(text));
  }
  if (input.IsArrayBuffer()) {
    auto buffer = input.As<Napi::ArrayBuffer>();
    auto length = buffer.ByteLength();
    if (env.IsExceptionPending()) return std::nullopt;
    auto bytes = std::make_unique<uint8_t[]>(length);
    if (length > 0) {
      void* data = buffer.Data();
      if (!data || env.IsExceptionPending()) return std::nullopt;
      memcpy(bytes.get(), data, length);
    }
    return lepus::Value(lepus::ByteArray::Create(std::move(bytes), length));
  }
  if (!input.IsObject() || input.IsFunction() || input.IsPromise())
    return std::nullopt;
  for (auto parent : parents)
    if (input.StrictEquals(parent)) return std::nullopt;

  auto object = input.As<Napi::Object>();
  const bool is_array = input.IsArray();
  Napi::Array keys(env, nullptr);
  if (!is_array) {
    // Only plain records (including null-prototype records) are supported.
    // Enumerate via Object.keys so prototype properties (V8) and Symbol keys
    // (QuickJS) are never included.
    Napi::Function get_proto;
    Napi::Value object_proto;
    Napi::Function object_keys;
    if (!ResolveObjectIntrinsics(env, intrinsics, &get_proto, &object_proto,
                                 &object_keys))
      return std::nullopt;
    auto prototype = get_proto.Call({object});
    if (env.IsExceptionPending() || prototype.IsEmpty()) return std::nullopt;
    if (!prototype.IsNull() && !prototype.StrictEquals(object_proto))
      return std::nullopt;
    auto keys_val = object_keys.Call({object});
    if (env.IsExceptionPending() || keys_val.IsEmpty() || !keys_val.IsArray())
      return std::nullopt;
    keys = keys_val.As<Napi::Array>();
  }
  uint32_t length = is_array ? input.As<Napi::Array>().Length() : keys.Length();
  if (env.IsExceptionPending()) return std::nullopt;
  lepus::Value result = is_array ? lepus::Value(lepus::CArray::Create())
                                 : lepus::Value(lepus::Dictionary::Create());
  parents.push_back(input);
  for (uint32_t i = 0; i < length; ++i) {
    std::string key;
    Napi::Value child_val;
    if (is_array) {
      child_val = object.Get(i);
    } else {
      auto key_val = keys.Get(i);
      if (env.IsExceptionPending() || key_val.IsEmpty()) return std::nullopt;
      auto key_str = key_val.ToString();
      if (env.IsExceptionPending() || key_str.IsEmpty()) return std::nullopt;
      key = key_str.Utf8Value();
      if (env.IsExceptionPending()) return std::nullopt;
      child_val = object.Get(key.c_str());
    }
    if (env.IsExceptionPending() || child_val.IsEmpty()) return std::nullopt;
    auto child = Snapshot(child_val, parents, intrinsics);
    if (!child) return std::nullopt;
    if (is_array)
      result.Array()->push_back(std::move(*child));
    else
      result.SetProperty(std::move(key), std::move(*child));
  }
  parents.pop_back();
  return env.IsExceptionPending() ? std::nullopt
                                  : std::optional<lepus::Value>(result);
}

// Writable | enumerable | configurable (Node-API default JS property flags)
// without naming the C enum directly so USE_PRIMJS_NAPI builds need no macro.
struct DefaultJsPropertyAttributes {
  template <typename Attr>
  constexpr operator Attr() const {
    return static_cast<Attr>((1 << 0) | (1 << 1) | (1 << 2));
  }
};

}  // namespace

NapiValueIntrinsics NapiValueIntrinsics::Capture(Napi::Env env) {
  NapiValueIntrinsics out;
  if (!env) return out;
  auto global = env.Global();
  if (global.IsEmpty() || env.IsExceptionPending()) {
    if (env.IsExceptionPending()) env.GetAndClearPendingException();
    return out;
  }
  auto ctor_val = global.Get("Object");
  if (env.IsExceptionPending() || ctor_val.IsEmpty() || !ctor_val.IsObject()) {
    if (env.IsExceptionPending()) env.GetAndClearPendingException();
    return out;
  }
  auto ctor = ctor_val.As<Napi::Object>();
  auto get_proto = ctor.Get("getPrototypeOf");
  auto proto = ctor.Get("prototype");
  auto keys_fn = ctor.Get("keys");
  if (env.IsExceptionPending() || get_proto.IsEmpty() ||
      !get_proto.IsFunction() || proto.IsEmpty() || !proto.IsObject() ||
      keys_fn.IsEmpty() || !keys_fn.IsFunction()) {
    if (env.IsExceptionPending()) env.GetAndClearPendingException();
    return out;
  }
  out.get_prototype_of = Napi::Persistent(get_proto.As<Napi::Function>());
  out.object_prototype = Napi::Persistent(proto.As<Napi::Object>());
  out.object_keys = Napi::Persistent(keys_fn.As<Napi::Function>());
  return out;
}

void NapiValueIntrinsics::Reset() {
  get_prototype_of.Reset();
  object_prototype.Reset();
  object_keys.Reset();
}

std::optional<lepus::Value> SnapshotNapiValue(
    Napi::Value input, const NapiValueIntrinsics* intrinsics) {
  std::vector<Napi::Value> parents;
  return Snapshot(input, parents, intrinsics);
}

Napi::Value RestoreNapiValue(Napi::Env env, const lepus::Value& value) {
  if (!env) return Napi::Value();
  if (env.IsExceptionPending()) return env.Undefined();
  if (value.IsUndefined()) return env.Undefined();
  if (value.IsNil()) return env.Null();
  if (value.IsBool()) return Napi::Boolean::New(env, value.Bool());
  if (value.IsNumber()) return Napi::Number::New(env, value.Number());
  if (value.IsString()) return Napi::String::New(env, value.StdString());
  if (value.IsByteArray()) {
    auto bytes = value.ByteArray();
    if (!bytes) return env.Null();
    const size_t length = bytes->GetLength();
    auto result = Napi::ArrayBuffer::New(env, length);
    if (env.IsExceptionPending() || result.IsEmpty()) return env.Undefined();
    if (length > 0) {
      auto* dst = result.Data();
      auto* src = bytes->GetPtr();
      if (!dst || !src) return env.Undefined();
      memcpy(dst, src, length);
    }
    return result;
  }
  if (value.IsArray()) {
    const int length = value.GetLength();
    auto result = Napi::Array::New(env, length);
    if (env.IsExceptionPending() || result.IsEmpty()) return env.Undefined();
    for (int i = 0; i < length; ++i) {
      auto item =
          RestoreNapiValue(env, value.GetProperty(static_cast<uint32_t>(i)));
      if (env.IsExceptionPending() || item.IsEmpty()) return env.Undefined();
      result.Set(i, item);
      if (env.IsExceptionPending()) return env.Undefined();
    }
    return result;
  }
  auto result = Napi::Object::New(env);
  if (env.IsExceptionPending() || result.IsEmpty()) return env.Undefined();
  if (value.IsTable()) {
    for (const auto& item : *value.Table()) {
      auto key = Napi::String::New(env, item.first.str());
      if (env.IsExceptionPending() || key.IsEmpty()) return env.Undefined();
      auto prop = RestoreNapiValue(env, item.second);
      if (env.IsExceptionPending() || prop.IsEmpty()) return env.Undefined();
      auto defined = result.DefineProperty(Napi::PropertyDescriptor::Value(
          key, prop, DefaultJsPropertyAttributes{}));
      if (env.IsExceptionPending() || defined.IsNothing()) {
        return env.Undefined();
      }
    }
  }
  return result;
}

}  // namespace lynx::shell
