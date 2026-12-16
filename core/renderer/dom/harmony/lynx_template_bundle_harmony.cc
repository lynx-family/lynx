// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/harmony/lynx_template_bundle_harmony.h"

#include <js_native_api.h>
#include <js_native_api_types.h>

#include <cstring>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/platform/harmony/napi_util.h"
#include "base/include/value/base_value.h"
#include "base/include/value/byte_array.h"
#include "core/base/harmony/napi_convert_helper.h"
#include "core/runtime/js/bytecode/js_cache_manager_facade.h"
#include "core/shell/harmony/platform_call_back_harmony.h"
#include "core/template_bundle/lynx_template_bundle.h"

namespace lynx {

namespace harmony {
namespace {

LynxTemplateBundleHarmony* WrapBundleToNapi(napi_env env,
                                            napi_value js_object) {
  static napi_finalize finalize_cb = [](napi_env env, void* finalize_data,
                                        void* finalize_hint) {
    delete static_cast<LynxTemplateBundleHarmony*>(finalize_data);
  };
  auto* bundle = new LynxTemplateBundleHarmony();
  auto status = napi_wrap(env, js_object, static_cast<void*>(bundle),
                          finalize_cb, nullptr, nullptr);
  if (status != napi_ok) {
    LOGE("fail to wrap bundle to napi object " << status);
    delete bundle;
    return nullptr;
  }
  return bundle;
}

bool ShouldPredecodeExternalStyleSheets(napi_env env, size_t argc,
                                        const napi_value* args) {
  bool enabled = false;
  return argc > 1 && napi_get_value_bool(env, args[1], &enabled) == napi_ok &&
         enabled;
}

}  // namespace

struct AsyncParseTemplateContext {
  fml::WeakPtr<LynxTemplateBundleHarmony> weak_bundle;
  std::string error_msg{};
  bool decode_success = false;
  bool predecode_external_style_sheets = false;
  tasm::LynxTemplateBundle bundle_result;
  napi_async_work async_work = nullptr;
  napi_deferred deferred = nullptr;
  std::vector<uint8_t> template_buffer;
};

void LynxTemplateBundleHarmony::SetBundle(tasm::LynxTemplateBundle bundle) {
  bundle_ = std::make_unique<tasm::LynxTemplateBundle>(std::move(bundle));
}

napi_value LynxTemplateBundleHarmony::CreateFromNative(
    napi_env env, const tasm::LynxTemplateBundle& bundle) {
  napi_value js_bundle = nullptr;
  auto status = napi_create_object(env, &js_bundle);
  if (status != napi_ok || js_bundle == nullptr) {
    LOGE("create native TemplateBundle object failed " << status);
    return nullptr;
  }

  auto* bundle_harmony = WrapBundleToNapi(env, js_bundle);
  if (!bundle_harmony) {
    return nullptr;
  }
  bundle_harmony->SetBundle(bundle);
  return js_bundle;
}

napi_value LynxTemplateBundleHarmony::Init(napi_env env, napi_value exports) {
#define DECLARE_NAPI_STATIC_FUNCTION(name, func) \
  {(name), nullptr, (func), nullptr, nullptr, nullptr, napi_default, nullptr}

  napi_property_descriptor properties[] = {
      DECLARE_NAPI_STATIC_FUNCTION("nativeParseTemplate", ParseTemplate),
      DECLARE_NAPI_STATIC_FUNCTION("nativeAsyncParseTemplate",
                                   AsyncParseTemplate),
      DECLARE_NAPI_STATIC_FUNCTION("nativeIsValid", GetIsValid),
      DECLARE_NAPI_STATIC_FUNCTION("nativeGetExtraInfo", GetExtraInfo),
      DECLARE_NAPI_STATIC_FUNCTION("nativeGetContainsElementTree",
                                   GetContainsElementTree),
      DECLARE_NAPI_STATIC_FUNCTION("nativeGetCustomSection", GetCustomSection),
      DECLARE_NAPI_STATIC_FUNCTION("nativeInitWithOption", InitWithOption),
      DECLARE_NAPI_STATIC_FUNCTION("nativePostJsCacheGenerationTask",
                                   PostJsCacheGenerationTask),
      DECLARE_NAPI_STATIC_FUNCTION("nativePreload", Preload),
  };
#undef DECLARE_NAPI_FUNCTION
  constexpr size_t size = std::size(properties);
  napi_value cons;
  napi_status status =
      napi_define_class(env, "TemplateBundle", NAPI_AUTO_LENGTH, New, nullptr,
                        size, properties, &cons);
  if (status != napi_ok) {
    LOGE("fail to define TemplateBundle class " << status);
    return nullptr;
  }

  status = napi_set_named_property(env, exports, "TemplateBundle", cons);
  if (status != napi_ok) {
    LOGE("fail to set TemplateBundle property " << status);
    return nullptr;
  }

  return exports;
}

napi_value LynxTemplateBundleHarmony::New(napi_env env,
                                          napi_callback_info info) {
  napi_value js_this;
  auto status =
      napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("get callback info failed " << status);
    return nullptr;
  }

  if (!WrapBundleToNapi(env, js_this)) {
    return nullptr;
  }
  return js_this;
}

napi_value LynxTemplateBundleHarmony::GetIsValid(napi_env env,
                                                 napi_callback_info info) {
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);

  LynxTemplateBundleHarmony* bundle = nullptr;
  if (status == napi_ok) {
    status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  }

  napi_value result = nullptr;
  napi_get_boolean(env,
                   status == napi_ok && bundle != nullptr && bundle->IsValid(),
                   &result);
  return result;
}

napi_value LynxTemplateBundleHarmony::ParseTemplate(napi_env env,
                                                    napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {};
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  std::vector<uint8_t> template_buffer = {};
  bool result =
      base::NapiUtil::ConvertToArrayBuffer(env, args[0], template_buffer);
  if (!result) {
    return nullptr;
  }

  napi_value error_value = nullptr;
  lynx::tasm::LynxTemplateBundle template_bundle;
  std::string error = template_bundle.FromBinaryGreedy(
      std::move(template_buffer), "", false, std::nullopt,
      ShouldPredecodeExternalStyleSheets(env, argc, args));
  if (!error.empty()) {
    status = napi_create_string_utf8(env, error.c_str(), error.length(),
                                     &error_value);
    return error_value;
  }

  template_bundle.EnsureMTSRuntimePool();
  bundle->SetBundle(std::move(template_bundle));
  napi_create_string_utf8(env, "", 0, &error_value);

  return error_value;
}

napi_value LynxTemplateBundleHarmony::AsyncParseTemplate(
    napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {};
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  std::vector<uint8_t> template_buffer = {};
  bool result =
      base::NapiUtil::ConvertToArrayBuffer(env, args[0], template_buffer);
  if (!result) {
    return nullptr;
  }

  return bundle->AsyncParseTemplate(
      env, template_buffer,
      ShouldPredecodeExternalStyleSheets(env, argc, args));
}

napi_value LynxTemplateBundleHarmony::AsyncParseTemplate(
    napi_env env, std::vector<uint8_t>& template_buffer,
    bool predecode_external_style_sheets) {
  napi_deferred deferred = nullptr;
  napi_value promise = nullptr;
  auto status = napi_create_promise(env, &deferred, &promise);
  if (status != napi_ok) {
    LOGE("fail to create promise " << status);
    return nullptr;
  }

  napi_value work_name;
  napi_create_string_utf8(env, "LynxTemplateBundleHarmony::AsyncParseTemplate",
                          NAPI_AUTO_LENGTH, &work_name);

  AsyncParseTemplateContext* context = new AsyncParseTemplateContext();
  context->deferred = deferred;
  context->weak_bundle = weak_factory_.GetWeakPtr();
  context->template_buffer = std::move(template_buffer);
  context->predecode_external_style_sheets = predecode_external_style_sheets;

  auto excute_task = [](napi_env env, void* data) {
    AsyncParseTemplateContext* context =
        static_cast<AsyncParseTemplateContext*>(data);
    if (context) {
      lynx::tasm::LynxTemplateBundle template_bundle;
      context->error_msg = template_bundle.FromBinaryGreedy(
          std::move(context->template_buffer), "", false, std::nullopt,
          context->predecode_external_style_sheets);
      context->decode_success = context->error_msg.empty();
      if (context->decode_success) {
        template_bundle.EnsureMTSRuntimePool();
        context->bundle_result = std::move(template_bundle);
      }
    }
  };
  auto complete_task = [](napi_env env, napi_status status, void* data) {
    AsyncParseTemplateContext* context =
        static_cast<AsyncParseTemplateContext*>(data);
    if (context) {
      if (context->decode_success && context->weak_bundle) {
        context->weak_bundle->SetBundle(std::move(context->bundle_result));
      }
      napi_value error_value = nullptr;
      if (context->error_msg.empty()) {
        napi_create_string_utf8(env, "", 0, &error_value);
      } else {
        napi_create_string_utf8(env, context->error_msg.c_str(),
                                context->error_msg.length(), &error_value);
      }
      napi_resolve_deferred(env, context->deferred, error_value);

      napi_async_work async_work = context->async_work;
      napi_delete_async_work(env, async_work);
      delete context;
    }
  };

  status = napi_create_async_work(
      env, nullptr, work_name, std::move(excute_task), std::move(complete_task),
      context, &context->async_work);
  if (status != napi_ok) {
    LOGE("fail to create async work " << status);
    delete context;
    return nullptr;
  }

  status = napi_queue_async_work(env, context->async_work);
  if (status != napi_ok) {
    LOGE("fail to queue async work " << status);
    napi_delete_async_work(env, context->async_work);
    delete context;
    return nullptr;
  }

  return promise;
}

napi_value LynxTemplateBundleHarmony::GetExtraInfo(napi_env env,
                                                   napi_callback_info info) {
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  return bundle->GetExtraInfo(env);
}

napi_value LynxTemplateBundleHarmony::GetExtraInfo(napi_env env) {
  if (!bundle_) {
    return nullptr;
  }
  lynx::lepus::Value extra_info = bundle_->GetExtraInfo();
  napi_value result = base::NapiConvertHelper::CreateNapiValue(env, extra_info);
  return result;
}

napi_value LynxTemplateBundleHarmony::GetContainsElementTree(
    napi_env env, napi_callback_info info) {
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  return bundle->GetContainsElementTree(env);
}

napi_value LynxTemplateBundleHarmony::GetContainsElementTree(napi_env env) {
  bool result = bundle_ && bundle_->GetContainsElementTree();
  napi_value result_value = nullptr;
  auto status = napi_get_boolean(env, result, &result_value);
  if (status != napi_ok) {
    LOGE("fail to get boolean " << status);
  }
  return result_value;
}

napi_value LynxTemplateBundleHarmony::GetCustomSection(
    napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok || argc < 1) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok || bundle == nullptr) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  return bundle->GetCustomSection(
      env, base::NapiUtil::ConvertToString(env, args[0]));
}

napi_value LynxTemplateBundleHarmony::GetCustomSection(napi_env env,
                                                       const std::string& key) {
  if (!bundle_ || key.empty()) {
    return nullptr;
  }

  lepus::Value section = bundle_->GetCustomSection(key);
  const void* data = nullptr;
  size_t length = 0;
  if (section.IsString()) {
    const std::string& value = section.StdString();
    data = value.data();
    length = value.size();
  } else if (section.IsByteArray()) {
    auto value = section.ByteArray();
    if (!value) {
      return nullptr;
    }
    data = value->GetPtr();
    length = value->GetLength();
  } else {
    return nullptr;
  }
  if (length > 0 && data == nullptr) {
    return nullptr;
  }

  void* result_data = nullptr;
  napi_value result = nullptr;
  napi_status status =
      napi_create_arraybuffer(env, length, &result_data, &result);
  if (status != napi_ok) {
    LOGE("fail to create custom section array buffer " << status);
    return nullptr;
  }
  if (length > 0) {
    std::memcpy(result_data, data, length);
  }
  return result;
}

napi_value LynxTemplateBundleHarmony::InitWithOption(napi_env env,
                                                     napi_callback_info info) {
  size_t argc = 2;
  napi_value args[argc];
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  int32_t count = 0;
  status = napi_get_value_int32(env, args[0], &count);
  if (status != napi_ok) {
    LOGE("fail to get int32 value " << status);
    return nullptr;
  }

  bool enable = false;
  status = napi_get_value_bool(env, args[1], &enable);
  if (status != napi_ok) {
    LOGE("fail to get bool value " << status);
    return nullptr;
  }
  return bundle->InitWithOption(env, count, enable);
}

napi_value LynxTemplateBundleHarmony::InitWithOption(napi_env env,
                                                     int32_t count,
                                                     bool enable) {
  if (!bundle_) {
    return nullptr;
  }
  bundle_->PrepareLepusContextByConfigs(count);
  bundle_->SetEnableVMAutoGenerate(enable);
  return nullptr;
}

napi_value LynxTemplateBundleHarmony::PostJsCacheGenerationTask(
    napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[argc];
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok) {
    LOGE("fail to get callback info " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  std::string bytecode_source_url =
      base::NapiUtil::ConvertToString(env, args[0]);
  if (bytecode_source_url.empty()) {
    return nullptr;
  }

  bool use_v8 = false;
  status = napi_get_value_bool(env, args[1], &use_v8);
  if (status != napi_ok) {
    LOGE("fail to get bool value " << status);
    return nullptr;
  }
  return bundle->PostJsCacheGenerationTask(env, bytecode_source_url, use_v8);
}

napi_value LynxTemplateBundleHarmony::Preload(napi_env env,
                                              napi_callback_info info) {
  size_t argc = 3;
  napi_value args[argc];
  napi_value js_this = nullptr;
  napi_status status =
      napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
  if (status != napi_ok || argc < 3) {
    LOGE("fail to get preload arguments " << status);
    return nullptr;
  }

  LynxTemplateBundleHarmony* bundle = nullptr;
  status = napi_unwrap(env, js_this, reinterpret_cast<void**>(&bundle));
  if (status != napi_ok || bundle == nullptr) {
    LOGE("fail to unwrap bundle from js_this " << status);
    return nullptr;
  }

  std::vector<uint8_t> bytecode;
  if (!base::NapiUtil::ConvertToArrayBuffer(env, args[1], bytecode)) {
    return nullptr;
  }
  return bundle->Preload(env, base::NapiUtil::ConvertToString(env, args[0]),
                         std::move(bytecode), args[2]);
}

napi_value LynxTemplateBundleHarmony::Preload(napi_env env, std::string url,
                                              std::vector<uint8_t> bytecode,
                                              napi_value callback) {
  napi_value result = nullptr;
  if (!bundle_ || url.empty() || bytecode.empty()) {
    napi_get_boolean(env, false, &result);
    return result;
  }

  auto platform_callback =
      std::make_unique<shell::PlatformCallBackHarmony>(env, callback);
  bool accepted =
      bundle_->Preload(std::move(url), std::move(bytecode),
                       [callback = std::move(platform_callback)]() mutable {
                         callback->InvokeWithValue(lepus::Value(true));
                       });
  napi_get_boolean(env, accepted, &result);
  return result;
}

napi_value LynxTemplateBundleHarmony::PostJsCacheGenerationTask(
    napi_env env, std::string bytecode_source_url, bool use_v8) {
  if (!bundle_) {
    return nullptr;
  }
  lynx::runtime::js::cache::JsCacheManagerFacade::PostCacheGenerationTask(
      *bundle_, bytecode_source_url,
      use_v8 ? lynx::runtime::js::JSRuntimeType::v8
             : lynx::runtime::js::JSRuntimeType::quickjs);
  return nullptr;
}

}  // namespace harmony
}  // namespace lynx
