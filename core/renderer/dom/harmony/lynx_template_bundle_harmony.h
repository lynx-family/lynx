// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_HARMONY_LYNX_TEMPLATE_BUNDLE_HARMONY_H_
#define CORE_RENDERER_DOM_HARMONY_LYNX_TEMPLATE_BUNDLE_HARMONY_H_

#include <node_api.h>

#include <memory>
#include <string>
#include <vector>

#include "core/template_bundle/lynx_template_bundle.h"

namespace lynx {

namespace harmony {
class LynxTemplateBundleHarmony {
 public:
  LynxTemplateBundleHarmony() : bundle_(nullptr), weak_factory_(this){};
  ~LynxTemplateBundleHarmony() = default;

  bool IsValid() const { return bundle_ != nullptr; }
  tasm::LynxTemplateBundle& GetBundle() { return *bundle_; };
  void SetBundle(tasm::LynxTemplateBundle bundle);

  static napi_value Init(napi_env env, napi_value exports);
  static napi_value New(napi_env env, napi_callback_info info);
  static napi_value ParseTemplate(napi_env env, napi_callback_info info);
  static napi_value AsyncParseTemplate(napi_env env, napi_callback_info info);
  static napi_value GetIsValid(napi_env env, napi_callback_info info);
  static napi_value GetExtraInfo(napi_env env, napi_callback_info info);
  static napi_value GetContainsElementTree(napi_env env,
                                           napi_callback_info info);
  static napi_value GetCustomSection(napi_env env, napi_callback_info info);
  static napi_value InitWithOption(napi_env env, napi_callback_info info);
  static napi_value PostJsCacheGenerationTask(napi_env env,
                                              napi_callback_info info);
  static napi_value Preload(napi_env env, napi_callback_info info);
  static napi_value CreateFromNative(napi_env env,
                                     const tasm::LynxTemplateBundle& bundle);

  napi_value AsyncParseTemplate(napi_env env,
                                std::vector<uint8_t>& template_buffer,
                                bool predecode_external_style_sheets);
  napi_value GetExtraInfo(napi_env env);
  napi_value GetContainsElementTree(napi_env env);
  napi_value GetCustomSection(napi_env env, const std::string& key);
  napi_value InitWithOption(napi_env env, int32_t count, bool enable);
  napi_value PostJsCacheGenerationTask(napi_env env,
                                       std::string bytecode_source_url,
                                       bool use_v8);
  napi_value Preload(napi_env env, std::string url,
                     std::vector<uint8_t> bytecode, napi_value callback);

 private:
  std::unique_ptr<tasm::LynxTemplateBundle> bundle_;
  fml::WeakPtrFactory<LynxTemplateBundleHarmony> weak_factory_;
};
}  // namespace harmony
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_HARMONY_LYNX_TEMPLATE_BUNDLE_HARMONY_H_
