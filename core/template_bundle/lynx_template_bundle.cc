// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/template_bundle/lynx_template_bundle.h"

#include <algorithm>

#include "base/include/log/logging.h"
#include "base/include/timer/time_utils.h"
#include "base/include/value/byte_array.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/simple_styling/style_object.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/binary_input_stream.h"
#include "core/runtime/lepus/bindings/style/runtime_css_reader.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/template_bundle/lynxml/lynxml_source_observer.h"
#include "core/template_bundle/lynxml/lynxml_style_parser.h"
#include "core/template_bundle/template_codec/binary_decoder/element_binary_reader.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_lazy_reader_delegate.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_reader.h"
#include "core/template_bundle/template_codec/binary_decoder/template_binary_reader.h"

namespace lynx {
namespace tasm {

std::string LynxTemplateBundle::FromBinary(std::vector<uint8_t> binary,
                                           bool is_card,
                                           const std::string &template_url) {
  return FromBinary(
      std::make_shared<const std::vector<uint8_t>>(std::move(binary)), is_card,
      template_url);
}

std::string LynxTemplateBundle::FromBinary(
    std::shared_ptr<const std::vector<uint8_t>> binary, bool is_card,
    const std::string &template_url) {
  if (binary == nullptr) {
    return "Cannot decode template from a null binary";
  }
  auto input_stream =
      std::make_unique<lepus::ByteArrayInputStream>(std::move(binary));
  auto reader =
      std::make_unique<TemplateBinaryReader>(std::move(input_stream), this);
  reader->SetIsCardType(is_card);
  if (!reader->Decode()) {
    return reader->error_message_;
  }

  url_ = template_url;
  lazy_reader_ =
      std::shared_ptr<LynxBinaryLazyReaderDelegate>(std::move(reader));
  return "";
}

std::string LynxTemplateBundle::FromBinaryGreedy(
    std::vector<uint8_t> binary, const std::string &template_url,
    bool skip_css_decode, std::optional<bool> is_card,
    bool predecode_external_style_sheets) {
  return FromBinaryGreedy(
      std::make_shared<const std::vector<uint8_t>>(std::move(binary)),
      template_url, skip_css_decode, is_card, {},
      predecode_external_style_sheets);
}

std::string LynxTemplateBundle::FromBinaryGreedy(
    std::shared_ptr<const std::vector<uint8_t>> binary,
    const std::string &template_url, bool skip_css_decode,
    std::optional<bool> is_card, const TemplateVerification &verification,
    bool predecode_external_style_sheets) {
  if (binary == nullptr) {
    return "Cannot decode template from a null binary";
  }
  if (verification.enabled) {
    auto *service =
        service::get_service<service::security_service::LynxSecurityService>();
    if (!service) {
      return "Native security service is unavailable";
    }
    auto result =
        service->VerifyTASM(binary->data(), binary->size(), template_url,
                            verification.type, verification.platform_target);
    if (!result.verified) {
      return result.error_message.empty() ? "Template verification failed"
                                          : result.error_message;
    }
  }
  auto reader = LynxBinaryReader::CreateLynxBinaryReader(
      std::move(binary), predecode_external_style_sheets);
  if (is_card.has_value()) {
    reader.SetIsCardType(*is_card);
  }
  reader.SetSkipCSSDecode(skip_css_decode);
  if (!reader.Decode()) {
    return reader.error_message_;
  }
  *this = reader.GetTemplateBundle();
  url_ = template_url;
  return "";
}

std::unique_ptr<SharedCSSFragment> LynxTemplateBundle::DecodeRuntimeStyleSheet(
    const lepus::Value &source, bool inline_variables) const {
  auto options = GetCompileOptions();
  // The template header does not store these page configuration fields.
  if (page_configs_) {
    options.enable_parse_int_flex_ = page_configs_->GetEnableParseIntFlex();
    options.enable_flex_basis_zero_percent_ =
        page_configs_->GetEnableFlexBasisZeroPercent();
    options.enable_grid_placement_shorthands_ =
        page_configs_->GetEnableGridPlacementShorthands();
    options.enable_css_rule_ = page_configs_->GetEnableCSSRule();
  }
  auto bytes = source.ByteArray();
  if (!bytes.get() || !bytes->GetPtr() || bytes->GetLength() == 0) {
    return nullptr;
  }
  auto stream = std::make_unique<lepus::ByteArrayInputStream>(
      bytes->GetPtr(), bytes->GetLength());
  RuntimeCSSReader reader(std::move(stream), options, inline_variables);
  auto fragment = std::make_unique<SharedCSSFragment>();
  if (!reader.DecodeCSSFragment(fragment.get(), bytes->GetLength())) {
    return nullptr;
  }
  return fragment;
}

void LynxTemplateBundle::PredecodeRuntimeStyleSheets() {
  // The consuming page chooses the variable mode, not the external bundle.
  for (auto &entry : *runtime_style_sheets_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, "RuntimeCSS.Predecode", "section",
                entry.first);
    auto &sheet = entry.second;
    sheet.fragment = DecodeRuntimeStyleSheet(sheet.source, true);
    sheet.available = sheet.fragment != nullptr;
  }
}

std::unique_ptr<SharedCSSFragment> LynxTemplateBundle::LoadRuntimeStyleSheet(
    const std::string &key, const lepus::Value &source,
    bool inline_variables) const {
  // Inline mode only affects decoding when the sheet supports CSS variables.
  if (runtime_style_sheets_ &&
      (inline_variables ||
       !RuntimeCSSReader::EnableCssVariable(compile_options_))) {
    auto it = runtime_style_sheets_->find(key);
    if (it != runtime_style_sheets_->end()) {
      auto &sheet = it->second;
      auto bytes = source.ByteArray();
      if (bytes.get() && bytes.get() == sheet.source.ByteArray().get() &&
          bytes->GetPtr() && bytes->GetLength() != 0 &&
          sheet.available.exchange(false)) {
        TRACE_EVENT(LYNX_TRACE_CATEGORY, "RuntimeCSS.CacheHit", "section", key);
        return std::move(sheet.fragment);
      }
    }
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY, "RuntimeCSS.DecodeOnDemand", "section", key);
  return DecodeRuntimeStyleSheet(source, inline_variables);
}

std::string LynxTemplateBundle::BuildFromLynxMLSources(
    const std::string &main_thread_script,
    const std::string &background_thread_script, const std::string &style,
    const std::string &engine_version) {
  if (main_thread_script.empty()) {
    return "mainThreadScript must not be empty";
  }

  is_lepusng_binary_ = true;
  context_type_ = runtime::ContextType::LepusNGContextType;
  target_sdk_version_ =
      engine_version.empty() ? Config::GetCurrentLynxVersion() : engine_version;
  app_type_ = APP_TYPE_CARD;
  enable_css_parser_ = false;
  enable_css_variable_ = true;

  compile_options_.target_sdk_version_ = target_sdk_version_;
  compile_options_.enable_lepus_ng_ = true;
  compile_options_.enable_fiber_arch_ = true;
  compile_options_.arch_option_ = FIBER_ARCH;
  compile_options_.front_end_dsl_ = FRON_END_DSL_REACT;
  compile_options_.context_type_ = CONTEXT_TYPE_LEPUS_NG;
  compile_options_.enable_css_selector_ = true;
  compile_options_.enable_css_invalidation_ = true;

  auto style_result = ParseLynxMLStyle(style, compile_options_);
  if (!style_result.success) {
    return style_result.error;
  }
  if (style_result.fragment) {
    css_style_manager_->AddSharedCSSFragment(std::move(style_result.fragment));
  }

  page_configs_ = std::make_shared<PageConfig>();
  page_configs_->SetTargetSDKVersion(target_sdk_version_);
  page_configs_->SetEnableStandardCSSSelector(
      compile_options_.enable_css_selector_);
  page_configs_->SetEnableEventHandleRefactor(true);
  page_configs_->SetEnableCSSInvalidation(
      compile_options_.enable_css_invalidation_);
  page_configs_->SetEnableFiberArch(true);
  page_configs_->SetDSL(PackageInstanceDSL::REACT_NODIFF);
  page_configs_->SetBundleModuleMode(
      PackageInstanceBundleModuleMode::RETURN_BY_FUNCTION_MODE);

  auto context_bundle = std::make_shared<lepus::QuickContextBundle>();
  context_bundle->SetSource(main_thread_script);
  context_bundle_ = std::move(context_bundle);

  std::string wrapped_background_thread_script = background_thread_script;
  runtime::js::AddAppServiceWrapForJsContent(wrapped_background_thread_script);
  js_bundle_.AddJsContent(
      runtime::kAppServiceJSName,
      runtime::js::JsContent(std::move(wrapped_background_thread_script),
                             runtime::js::JsContent::Type::SOURCE));

  return "";
}

std::string LynxTemplateBundle::FromLynxML(const std::string &source,
                                           const std::string &template_url) {
  decode_start_timestamp_ = base::CurrentSystemTimeMicroseconds();
  decode_end_timestamp_ = 0;

  auto parse_result = lynxml::ParseLynxMLSources(source);
  if (!parse_result.error.empty()) {
    return std::move(parse_result.error);
  }

  const auto &sources = parse_result.sources;
  std::string error = BuildFromLynxMLSources(
      sources.main_thread_script, sources.background_thread_script,
      sources.style, sources.engine_version);
  if (!error.empty()) {
    return error;
  }

  url_ = template_url;
  decode_end_timestamp_ = base::CurrentSystemTimeMicroseconds();
  return "";
}

std::optional<std::shared_ptr<runtime::ContextBundle>>
LepusChunkManager::GetLepusChunk(const std::string &chunk_key) {
  std::lock_guard<std::mutex> g_lock(lepus_chunk_mutex_);
  decoded_lepus_chunks_.emplace(chunk_key);
  auto iter = lepus_chunk_map_.find(chunk_key);
  if (iter != lepus_chunk_map_.end()) {
    return iter->second;
  } else {
    return std::nullopt;
  }
}

bool LepusChunkManager::IsLepusChunkDecoded(const std::string &chunk_path) {
  std::lock_guard<std::mutex> g_lock(lepus_chunk_mutex_);
  if (decoded_lepus_chunks_.find(chunk_path) != decoded_lepus_chunks_.end()) {
    return true;
  }
  return false;
}

void LepusChunkManager::AddLepusChunk(
    const std::string &chunk_key,
    std::shared_ptr<runtime::ContextBundle> bundle) {
  std::lock_guard<std::mutex> g_lock(lepus_chunk_mutex_);
  lepus_chunk_map_.emplace(chunk_key, std::move(bundle));
}

lepus::Value LynxTemplateBundle::GetExtraInfo() {
  if (page_configs_) {
    return page_configs_->GetExtraInfo();
  }
  return lepus::Value();
}

void LynxTemplateBundle::EnsureMTSRuntimePool() {
  if (mts_runtime_pool_) {
    return;
  }
  // Contexts cannot be pre-created in following case:
  // will reuse context (dynamic component && no-diff)
  if (ShouldReuseLepusContext()) {
    return;
  }

  // RTSNative bypasses bundle-level context pool preparation.
  if (context_type_ == runtime::ContextType::RTSNativeContextType) {
    return;
  }

  const bool disable_tracing_gc =
      page_configs_ && page_configs_->GetDisableQuickTracingGC();

  mts_runtime_pool_ = shell::MTSRuntimePool::Create(
      context_type_, url_, disable_tracing_gc, context_bundle_,
      compile_options_, page_configs_.get());
  mts_runtime_pool_->SetDevToolPool(devtool_pool_);
}

bool LynxTemplateBundle::PrepareLepusContextByConfigs(int32_t count) {
  if (count > 0) {
    return PrepareLepusContext(count);
  }
  if (!page_configs_ || !page_configs_->GetEnableUseContextPool()) {
    return false;
  }
  constexpr int32_t kLocalQuickContextPoolSize = 1;
  return PrepareLepusContext(kLocalQuickContextPoolSize);
}

bool LynxTemplateBundle::PrepareLepusContext(int32_t count) {
  // RTS VMs are bound to the thread that creates them. The local context pool
  // is filled on a concurrent thread, so a pooled RTS VM cannot be consumed on
  // the engine thread until RTS supports an explicit thread handoff.
  if (context_type_ == runtime::ContextType::RTSContextType ||
      context_type_ == runtime::ContextType::RTSNativeContextType ||
      count <= 0) {
    return false;
  }

  EnsureMTSRuntimePool();
  if (!mts_runtime_pool_) {
    return false;
  }

  // a maximum of 20 contexts can be created in a single task
  constexpr int32_t kOnePatchMaxSize = 20;
  mts_runtime_pool_->FillPool(std::min(kOnePatchMaxSize, count));

  force_use_context_pool_ = true;
  return true;
}

bool LynxTemplateBundle::Preload(std::string url, std::vector<uint8_t> bytecode,
                                 base::MoveOnlyClosure<> callback) {
  if (!mts_runtime_pool_) {
    LOGE("TemplateBundle preload failed");
    return false;
  }
  return mts_runtime_pool_->Preload(std::move(url), std::move(bytecode),
                                    std::move(callback));
}

void LynxTemplateBundle::SetEnableVMAutoGenerate(bool enable) {
  if (mts_runtime_pool_) {
    mts_runtime_pool_->SetEnableAutoGenerate(enable);
  }
}

void LynxTemplateBundle::AddCustomSection(const std::string &key,
                                          const lepus::Value &value) {
  if (!custom_sections_.IsTable()) {
    custom_sections_ = lepus::Value{lepus::Dictionary::Create()};
  }
  custom_sections_.SetProperty(key, value);
}

lepus::Value LynxTemplateBundle::GetCustomSection(const std::string &key) {
  return custom_sections_.GetProperty(key);
}

bool LynxTemplateBundle::ShouldReuseLepusContext() const {
  // the lepus context of dynamic component in FiberArch should reuse the
  // context in card
  return !IsCard() && compile_options_.enable_fiber_arch_;
}

void LynxTemplateBundle::EnsureParseTaskScheduler() {
  if (task_schedular_ == nullptr) {
    task_schedular_ = std::make_shared<ParallelParseTaskScheduler>();
  }
}

void LynxTemplateBundle::GreedyConstructElements() {
  EnsureParseTaskScheduler();
  for (const auto &pair : element_template_infos_) {
    task_schedular_->ConstructElement(pair.first, pair.second, true);
  }
}

std::optional<Elements> LynxTemplateBundle::TryGetElements(
    const std::string &key) {
  if (task_schedular_ == nullptr) {
    return std::nullopt;
  }
  return task_schedular_->TryGetElements(key, element_template_infos_[key]);
}

const ElementTemplateInfo &LynxTemplateBundle::GetElementTemplateInfo(
    const std::string &key) {
  {
    std::lock_guard<std::mutex> guard(element_template_info_mutex_.mutex_);
    auto iter = element_template_infos_.find(key);
    if (iter != element_template_infos_.end()) {
      return *iter->second;
    }
  }

  // Binary decode can be expensive, so keep the cache mutex scoped to map
  // access and check the cache again before publishing the decoded result.
  auto info = std::make_shared<ElementTemplateInfo>();
  if (lazy_reader_) {
    if (auto decoded_info =
            lazy_reader_->DecodeElementTemplateInRender(key, string_list_)) {
      info = std::move(decoded_info);
    }
  }

  std::lock_guard<std::mutex> guard(element_template_info_mutex_.mutex_);
  auto iter = element_template_infos_.find(key);
  if (iter != element_template_infos_.end()) {
    return *iter->second;
  }
  auto res = element_template_infos_.emplace(key, std::move(info));
  return *res.first->second;
}

const std::shared_ptr<ParsedStyles> &LynxTemplateBundle::GetParsedStyles(
    const std::string &key) {
  auto iter = parsed_styles_map_.find(key);
  if (iter != parsed_styles_map_.end()) {
    return iter->second;
  }
  if (lazy_reader_) {
    auto res = parsed_styles_map_.emplace(
        key, lazy_reader_->GetParsedStylesInRender(key));
    return res.first->second;
  }
  auto res = parsed_styles_map_.emplace(key, std::make_shared<ParsedStyles>());
  return res.first->second;
}

static void StyleObjectArrayDeleter(style::StyleObject **obj) {
  for (auto **p = obj; *p != nullptr; p++) {
    (*p)->Release();
  }
  delete[] obj;
}

std::shared_ptr<style::StyleObject *> &LynxTemplateBundle::InitStyleObjectList(
    size_t size) {
  if (style_object_list_) {
    return style_object_list_;
  }
  style::StyleObject **style_object_array = new style::StyleObject *[size + 1];
  style_object_list_ = std::shared_ptr<style::StyleObject *>(
      style_object_array, StyleObjectArrayDeleter);
  style_object_array[size] = nullptr;
  return style_object_list_;
}

std::shared_ptr<CSSKeyframesTokenMap> &LynxTemplateBundle::InitKeyframesMap(
    size_t size) {
  if (keyframes_) {
    return keyframes_;
  }
  keyframes_ = std::make_shared<CSSKeyframesTokenMap>();
  keyframes_->reserve(size);
  return keyframes_;
}

CSSFontFaceRuleMap &LynxTemplateBundle::InitFontFacesMap(size_t size) {
  if (!font_face_rules_.empty()) {
    return font_face_rules_;
  }
  font_face_rules_.reserve(size);
  return font_face_rules_;
}

std::optional<std::shared_ptr<runtime::ContextBundle>>
LynxTemplateBundle::GetLepusChunk(const std::string &chunk_key) {
  auto chunk = lepus_chunk_manager_->GetLepusChunk(chunk_key);
  if (!chunk && lazy_reader_) {
    lazy_reader_->DecodeContextBundleInRender(chunk_key);
    chunk = lepus_chunk_manager_->GetLepusChunk(chunk_key);
  }
  return chunk;
}

bool LynxTemplateBundle::DecodeCSSFragmentById(int32_t fragment_id) {
  return lazy_reader_ &&
         lazy_reader_->DecodeCSSFragmentByIdInRender(fragment_id);
}

std::unique_ptr<LynxBinaryRecyclerDelegate>
LynxTemplateBundle::CreateRecycler() {
  return lazy_reader_ ? lazy_reader_->CreateRecycler() : nullptr;
}

}  // namespace tasm
}  // namespace lynx
