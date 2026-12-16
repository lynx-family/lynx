// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/template_bundle/lynxml/lynxml_bundle_observer.h"

#include <memory>
#include <utility>

#include "core/renderer/tasm/config.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/template_bundle/lynx_template_bundle.h"
#include "core/template_bundle/lynxml/lynxml_style_parser.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_config_decoder.h"

namespace lynx {
namespace tasm {
namespace {

constexpr char kEngineVersionAttributeName[] = "engine-version";
constexpr char kConfigAttributeName[] = "config";
constexpr char kThreadAttributeName[] = "thread";
constexpr char kMainThreadValue[] = "main";
constexpr char kBackgroundThreadValue[] = "background";
constexpr char kStyleBlockDescription[] = "<style>";
constexpr char kMainThreadScriptBlockDescription[] = "<script thread=\"main\">";
constexpr char kBackgroundThreadScriptBlockDescription[] =
    "<script thread=\"background\">";

std::string RepeatedBlockError(const char* description) {
  return "unsupported LynxML feature: multiple '" + std::string(description) +
         "' blocks are not supported";
}

}  // namespace

void LynxMLBundleObserver::OnDocumentStart(
    std::vector<lynxml::Attribute> attributes) {
  std::string engine_version;
  std::string page_config = "{}";
  for (auto& attr : attributes) {
    if (attr.name == kEngineVersionAttributeName) {
      engine_version = std::move(attr.value);
    } else if (attr.name == kConfigAttributeName) {
      page_config = std::move(attr.value);
    }
  }
  bundle_.is_lepusng_binary_ = true;
  bundle_.context_type_ = runtime::ContextType::LepusNGContextType;
  bundle_.target_sdk_version_ =
      engine_version.empty() ? Config::GetCurrentLynxVersion() : engine_version;
  bundle_.app_type_ = APP_TYPE_CARD;
  bundle_.enable_css_parser_ = false;
  bundle_.enable_css_variable_ = true;

  bundle_.compile_options_.target_sdk_version_ = bundle_.target_sdk_version_;
  bundle_.compile_options_.enable_lepus_ng_ = true;
  bundle_.compile_options_.enable_fiber_arch_ = true;
  bundle_.compile_options_.arch_option_ = FIBER_ARCH;
  bundle_.compile_options_.front_end_dsl_ = FRON_END_DSL_REACT;
  bundle_.compile_options_.context_type_ = CONTEXT_TYPE_LEPUS_NG;
  bundle_.compile_options_.enable_css_selector_ = true;
  bundle_.compile_options_.enable_css_invalidation_ = true;

  bundle_.page_configs_ = std::make_shared<PageConfig>();
  LynxBinaryConfigDecoder decoder(
      bundle_.compile_options_, bundle_.target_sdk_version_,
      bundle_.is_lepusng_binary_, bundle_.enable_css_parser_);
  if (!decoder.DecodePageConfig(page_config, bundle_.page_configs_)) {
    error_ = "invalid LynxML: 'config' must be a JSON object";
    return;
  }

  // Keep the page settings consistent with the compile options.
  bundle_.page_configs_->SetTargetSDKVersion(bundle_.target_sdk_version_);
  bundle_.page_configs_->SetEnableStandardCSSSelector(
      bundle_.compile_options_.enable_css_selector_);
  bundle_.page_configs_->SetEnableEventHandleRefactor(true);
  bundle_.page_configs_->SetEnableCSSInvalidation(
      bundle_.compile_options_.enable_css_invalidation_);
  bundle_.page_configs_->SetEnableFiberArch(true);
  bundle_.page_configs_->SetDSL(PackageInstanceDSL::REACT_NODIFF);
  bundle_.page_configs_->SetBundleModuleMode(
      PackageInstanceBundleModuleMode::RETURN_BY_FUNCTION_MODE);
}

void LynxMLBundleObserver::OnSourceBlock(lynxml::SourceBlock block) {
  if (!error_.empty()) {
    return;
  }
  if (block.type == lynxml::SourceBlockType::kStyle) {
    AddStyle(block);
    return;
  }
  std::string_view thread;
  for (const auto& attr : block.attributes) {
    if (attr.name != kThreadAttributeName) {
      error_ =
          "unsupported LynxML feature: unsupported '<script>' attribute '" +
          attr.name + "'";
      return;
    }
    thread = attr.value;
  }
  if (thread == kMainThreadValue) {
    AddMainScript(std::move(block.source));
  } else if (thread == kBackgroundThreadValue) {
    AddBackgroundScript(std::move(block.source));
  } else if (thread.empty()) {
    error_ =
        "invalid LynxML: '<script>' requires a 'thread' attribute with value "
        "'main' or 'background'";
  } else {
    error_ =
        "invalid LynxML: '<script>' attribute 'thread' must be 'main' or "
        "'background'";
  }
}

void LynxMLBundleObserver::AddMainScript(std::string source) {
  if (has_main_) {
    error_ = RepeatedBlockError(kMainThreadScriptBlockDescription);
    return;
  }
  has_main_ = true;
  if (source.empty()) {
    bundle_.context_bundle_.reset();
    return;
  }
  auto context = std::make_shared<lepus::QuickContextBundle>();
  context->SetSource(std::move(source));
  bundle_.context_bundle_ = std::move(context);
}

void LynxMLBundleObserver::AddBackgroundScript(std::string source) {
  if (has_background_) {
    error_ = RepeatedBlockError(kBackgroundThreadScriptBlockDescription);
    return;
  }
  has_background_ = true;
  int offset = runtime::js::AddAppServiceWrapForJsContent(source);
  bundle_.js_bundle_.AddJsContent(
      runtime::kAppServiceJSName,
      runtime::js::JsContent(std::move(source),
                             runtime::js::JsContent::Type::SOURCE, offset));
}

void LynxMLBundleObserver::AddStyle(const lynxml::SourceBlock& block) {
  if (!block.attributes.empty()) {
    error_ =
        "unsupported LynxML feature: '<style>' attributes are not supported";
    return;
  }
  if (has_style_) {
    error_ = RepeatedBlockError(kStyleBlockDescription);
    return;
  }
  has_style_ = true;
  AddStyleFragment(block.source);
}

void LynxMLBundleObserver::AddStyleFragment(const std::string& source) {
  auto result = ParseLynxMLStyle(source, bundle_.compile_options_);
  if (!result.success) {
    error_ = std::move(result.error);
  } else if (result.fragment) {
    bundle_.css_style_manager_->AddSharedCSSFragment(
        std::move(result.fragment));
  }
}

void LynxMLBundleObserver::OnDocumentEnd() {
  if (!error_.empty()) {
    return;
  }
  if (!has_main_ || !bundle_.context_bundle_) {
    error_ = "mainThreadScript must not be empty";
    return;
  }
  if (!has_style_) {
    // ReplaceStyleSheets needs a base fragment even when the page has no CSS.
    AddStyleFragment("");
  }
  if (!has_background_) {
    AddBackgroundScript({});
  }
}

void LynxMLBundleObserver::OnError(lynxml::ParseError error) {
  if (error_.empty()) {
    error_ = error.ToString();
  }
}
}  // namespace tasm
}  // namespace lynx
