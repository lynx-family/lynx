// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <exception>
#include <string>
#include <utility>
#include <vector>

#include "core/template_bundle/template_codec/binary_encoder/encoder.h"
#include "core/template_bundle/template_codec/public/tasm_codec.h"
#include "napi.h"
#include "third_party/aes/aes.h"

namespace {

// Hands the encoded bytes to JS without an extra copy where the runtime
// allows external buffers; otherwise falls back to a single copy.
Napi::Buffer<uint8_t> TakeBuffer(Napi::Env env, std::vector<uint8_t>&& bytes) {
  if (bytes.empty()) {
    return Napi::Buffer<uint8_t>::New(env, 0);
  }
  auto* owned = new std::vector<uint8_t>(std::move(bytes));
  return Napi::Buffer<uint8_t>::NewOrCopy(
      env, owned->data(), owned->size(),
      [owned](Napi::Env, uint8_t*) { delete owned; });
}

Napi::Object MakeEncodeResultObject(Napi::Env env,
                                    lynx::tasm::codec::EncodeResult&& res) {
  Napi::Object obj = Napi::Object::New(env);
  obj.Set("status", res.status);
  obj.Set("buffer", TakeBuffer(env, std::move(res.buffer)));
  obj.Set("lepus_code", res.lepus_code);
  obj.Set("lepus_debug", res.lepus_debug);
  obj.Set("error_msg", res.error_msg);
  obj.Set("section_size", res.section_size);
  obj.Set("css_diagnostics", res.css_diagnostics);
  obj.Set("trace", res.trace);
  return obj;
}

// Runs Encode on the libuv thread pool and settles a Promise on the JS thread.
// Encode state is per-call (id generators are thread_local), so several
// workers may run concurrently.
class EncodeAsyncWorker : public Napi::AsyncWorker {
 public:
  EncodeAsyncWorker(Napi::Env env, std::string options, bool enable_trace)
      : Napi::AsyncWorker(env, "lynx_tasm_encode"),
        deferred_(Napi::Promise::Deferred::New(env)),
        options_(std::move(options)),
        enable_trace_(enable_trace) {}

  Napi::Promise Promise() const { return deferred_.Promise(); }

 protected:
  void Execute() override {
    try {
      result_ = lynx::tasm::codec::Encode(options_, enable_trace_);
    } catch (const std::exception& e) {
      SetError(std::string("encode error: ") + e.what());
    } catch (...) {
      SetError("encode error: unknown native exception");
    }
    // Release the (potentially large) input as soon as possible.
    std::string().swap(options_);
  }

  void OnOK() override {
    deferred_.Resolve(MakeEncodeResultObject(Env(), std::move(result_)));
  }

  void OnError(const Napi::Error& error) override {
    deferred_.Reject(error.Value());
  }

 private:
  Napi::Promise::Deferred deferred_;
  std::string options_;
  bool enable_trace_;
  lynx::tasm::codec::EncodeResult result_;
};

}  // namespace

class TASMAddon : public Napi::Addon<TASMAddon> {
 public:
  TASMAddon(Napi::Env env, Napi::Object exports) {
    // In the constructor we declare the functions the add-on makes available
    // to JavaScript.
    DefineAddon(
        exports,
        {
            InstanceMethod("decode", &TASMAddon::DecodeNapi, napi_enumerable),
            InstanceMethod("encode", &TASMAddon::EncodeNapi, napi_enumerable),
            InstanceMethod("encodeAsync", &TASMAddon::EncodeAsyncNapi,
                           napi_enumerable),
            InstanceMethod("qjsCheck", &TASMAddon::quickjsCheckNapi,
                           napi_enumerable),
            InstanceMethod("encode_ssr", &TASMAddon::EncodeSSRNapi,
                           napi_enumerable),
            InstanceMethod("encrypt", &TASMAddon::EncryptNapi, napi_enumerable),
            InstanceMethod("decrypt", &TASMAddon::DecryptNapi, napi_enumerable),
        });
  }

 private:
  Napi::Value DecryptNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    std::string options = info[0].As<Napi::String>();
    std::string res = AES().DecryptECB(options);
    return Napi::String::New(env, res);
  }

  // Validates (options, enableTrace?) arguments. Returns false and throws a
  // pending JS exception on failure.
  static bool ReadEncodeArgs(const Napi::CallbackInfo& info,
                             std::string* options, bool* enable_trace) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsString()) {
      Napi::TypeError::New(env, "options must be a JSON string")
          .ThrowAsJavaScriptException();
      return false;
    }
    *options = info[0].As<Napi::String>();
    *enable_trace = false;
    if (info.Length() > 1 && !info[1].IsUndefined()) {
      if (!info[1].IsBoolean()) {
        Napi::TypeError::New(env, "enableTrace must be a boolean")
            .ThrowAsJavaScriptException();
        return false;
      }
      *enable_trace = info[1].As<Napi::Boolean>().Value();
    }
    return true;
  }

  Napi::Value EncodeNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    std::string options;
    bool enable_trace = false;
    if (!ReadEncodeArgs(info, &options, &enable_trace)) {
      return env.Null();
    }
    return MakeEncodeResultObject(
        env, lynx::tasm::codec::Encode(options, enable_trace));
  }

  Napi::Value EncodeAsyncNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    std::string options;
    bool enable_trace = false;
    if (!ReadEncodeArgs(info, &options, &enable_trace)) {
      return env.Null();
    }
    auto* worker = new EncodeAsyncWorker(env, std::move(options), enable_trace);
    Napi::Promise promise = worker->Promise();
    worker->Queue();  // Deletes itself after OnOK/OnError.
    return promise;
  }

  Napi::Value quickjsCheckNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    std::string options = info[0].As<Napi::String>();
    auto res = lynx::tasm::quickjsCheck(options.c_str());
    return Napi::String::New(env, res);
  }

  Napi::Value EncodeSSRNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    napi_status status;
    uint8_t* buffer_ptr;
    size_t buffer_length;
    Napi::Object obj = Napi::Object::New(env);
    status = napi_get_buffer_info(
        env, info[0], reinterpret_cast<void**>(&buffer_ptr), &buffer_length);
    if (status != napi_ok) {
      obj.Set("status",
              static_cast<int32_t>(lynx::tasm::EncodeSSRError::ERR_BUF));
      obj.Set("error_msg", "Not Valid Buffer");
      return obj;
    }
    std::string data = info[1].As<Napi::String>();
    auto res = lynx::tasm::encode_ssr(buffer_ptr, buffer_length, data);
    Napi::Buffer<uint8_t> buffer =
        Napi::Buffer<uint8_t>::New(env, res.buffer.size());
    auto bufferData = buffer.Data();
    for (size_t i = 0; i < res.buffer.size(); i++) {
      bufferData[i] = static_cast<uint8_t>(res.buffer[i]);
    }
    obj.Set("status", res.status);
    obj.Set("buffer", buffer);
    obj.Set("error_msg", res.error_msg);
    return obj;
  }

  Napi::Value EncryptNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    std::string options = info[0].As<Napi::String>();
    std::string res = AES().EncryptECB(options);
    return Napi::String::New(env, res);
  }

  Napi::Value DecodeNapi(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    napi_status status;
    uint8_t* buffer_ptr;
    size_t buffer_length;
    Napi::Object obj = Napi::Object::New(env);
    status = napi_get_buffer_info(
        env, info[0], reinterpret_cast<void**>(&buffer_ptr), &buffer_length);
    if (status != napi_ok) {
      obj.Set("status", -1);
      obj.Set("error_msg", "Invalid Buffer!");
      return obj;
    }
    auto res = lynx::tasm::codec::Decode(buffer_ptr, buffer_length);
    if (res.status == 0) {
      obj.Set("status", 0);
      obj.Set("result", std::move(res.result));
      return obj;
    } else {
      obj.Set("status", -1);
      obj.Set("error_msg", res.error_msg);
      return obj;
    }
  }
};

// The macro announces that instances of the class `TASMAddon` will be
// created for each instance of the add-on that must be loaded into Node.js.
NAPI_MODULE_INIT() {
  return Napi::RegisterModule(env, exports, &TASMAddon::Init);
}
