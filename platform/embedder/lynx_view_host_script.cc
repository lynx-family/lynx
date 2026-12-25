// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/lynx_view_host_script.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "core/renderer/data/template_data.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/shell/host_script/lynx_view/lynx_view_ref_proxy.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_module_interceptor.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "platform/embedder/lynx_template_data_priv.h"
#include "platform/embedder/lynx_view_priv.h"
#include "third_party/rapidjson/document.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace embedder {
namespace {

using shell::InterceptKind;
using shell::Interceptor;
using shell::LynxViewRegistry;

constexpr int32_t kMeasureSpecSizeMask = 0x3fffffff;
constexpr double kMaxSafeJsInteger = 9007199254740991.0;

BASE_STATIC_STRING_DECL(kUpdateData, "updateData");
BASE_STATIC_STRING_DECL(kGlobalProps, "globalProps");
BASE_STATIC_STRING_DECL(kKind, "kind");
BASE_STATIC_STRING_DECL(kSize, "size");
BASE_STATIC_STRING_DECL(kSource, "source");
BASE_STATIC_STRING_DECL(kInitialData, "initialData");
BASE_STATIC_STRING_DECL(kOrigin, "origin");
BASE_STATIC_STRING_DECL(kWidth, "width");
BASE_STATIC_STRING_DECL(kHeight, "height");
BASE_STATIC_STRING_DECL(kThreadStrategy, "threadStrategy");
BASE_STATIC_STRING_DECL(kEnableJSRuntime, "enableJSRuntime");
BASE_STATIC_STRING_DECL(kPresetMeasuredSpec, "presetMeasuredSpec");
BASE_STATIC_STRING_DECL(kScreenSize, "screenSize");
BASE_STATIC_STRING_DECL(kDensity, "density");
BASE_STATIC_STRING_DECL(kFontScale, "fontScale");

// Tracks the View currently executing a Host Script command on the UI thread.
// Only the first load or metadata update on that View consumes "host-script";
// nested host operations keep origin "host".
thread_local base::LynxEntityId g_script_command_view =
    base::kUnavailableLynxEntityId;

class ScopedScriptOrigin {
 public:
  ScopedScriptOrigin(base::LynxEntityId view_id, bool marks_origin)
      : previous_(g_script_command_view) {
    g_script_command_view =
        marks_origin ? view_id : base::kUnavailableLynxEntityId;
  }
  ~ScopedScriptOrigin() { g_script_command_view = previous_; }

 private:
  base::LynxEntityId previous_;
};

bool ConsumeScriptOrigin(base::LynxEntityId view_id) {
  if (view_id == base::kUnavailableLynxEntityId ||
      g_script_command_view != view_id) {
    return false;
  }
  g_script_command_view = base::kUnavailableLynxEntityId;
  return true;
}

std::string EncodeJsonString(const std::string& value) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
  return {buffer.GetString(), buffer.GetSize()};
}

lepus::Value NormalizeSafeIntegers(const lepus::Value& value) {
  if (value.IsNumber() && !value.IsInt64() && !value.IsUInt64() &&
      !value.IsInt32() && !value.IsUInt32()) {
    const double number = value.Number();
    if (std::isfinite(number) && std::floor(number) == number &&
        number >= -kMaxSafeJsInteger && number <= kMaxSafeJsInteger &&
        !(number == 0.0 && std::signbit(number))) {
      return lepus::Value(static_cast<int64_t>(number));
    }
    return value;
  }
  if (value.IsArray() && value.Array()) {
    auto arr = lepus::CArray::Create();
    for (size_t i = 0; i < value.Array()->size(); ++i) {
      arr->emplace_back(NormalizeSafeIntegers(value.Array()->get(i)));
    }
    return lepus::Value(std::move(arr));
  }
  if (value.IsTable() && value.Table()) {
    auto dict = lepus::Dictionary::Create();
    for (const auto& [k, v] : *value.Table()) {
      dict->SetValue(k, NormalizeSafeIntegers(v));
    }
    return lepus::Value(std::move(dict));
  }
  return value;
}

lepus::Value DispatchViewEvent(
    InterceptKind kind, lepus::Value request,
    std::optional<base::LynxEntityId> view_id = std::nullopt,
    std::optional<bool> from_script = std::nullopt) {
  auto provider = Interceptor::Current({kind}, Interceptor::Domain::kUI);
  if (!provider) {
    return lepus::Value();
  }
  const auto kViewId = BASE_STATIC_STRING(shell::kHostScriptKeyViewId);
  const auto kRequest = BASE_STATIC_STRING(shell::kHostScriptKeyRequest);
  lepus::Value event(lepus::Dictionary::Create());
  if (view_id) {
    event.SetProperty(kViewId, lepus::Value(std::to_string(*view_id)));
  }
  if (from_script) {
    event.SetProperty(kOrigin,
                      lepus::Value(*from_script ? "host-script" : "host"));
  }
  event.SetProperty(kRequest, std::move(request));
  auto result = provider->Dispatch(kind, event);
  return result.failed ? lepus::Value() : std::move(result.patch);
}

void CommitViewUrl(base::LynxEntityId view_id, const std::string& url) {
  if (view_id == base::kUnavailableLynxEntityId) {
    return;
  }
  Interceptor::UpdateViewUrl(view_id, url);
  LynxViewRegistry::GetInstance().SetProperty(view_id, shell::kHostScriptKeyUrl,
                                              EncodeJsonString(url));
}

std::shared_ptr<tasm::TemplateData> CreateTemplateDataFromJson(
    const std::string& json, const std::string& processor = {},
    bool read_only = false) {
  if (json.empty()) {
    return nullptr;
  }
  auto parsed = lepus::jsonValueTolepusValue(json.c_str());
  if (!parsed.IsTable()) {
    return nullptr;
  }
  return std::make_shared<tasm::TemplateData>(parsed, read_only, processor);
}

std::shared_ptr<tasm::TemplateData> CreatePatchedTemplateData(
    const lepus::Value& value,
    const std::shared_ptr<tasm::TemplateData>& original) {
  if (value.IsNil() || value.IsUndefined()) {
    return nullptr;
  }
  if (!value.IsTable()) {
    return original;
  }
  const bool read_only = original ? original->IsReadOnly() : false;
  const std::string processor =
      original ? original->PreprocessorName() : std::string{};
  return std::make_shared<tasm::TemplateData>(NormalizeSafeIntegers(value),
                                              read_only, processor);
}

std::optional<std::string> ReadJsonObjectOrString(
    const rapidjson::Value& params, const char* key) {
  auto it = params.FindMember(key);
  if (it == params.MemberEnd() || it->value.IsNull()) {
    return std::nullopt;
  }
  if (it->value.IsString()) {
    return std::string(it->value.GetString(), it->value.GetStringLength());
  }
  if (it->value.IsObject()) {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    it->value.Accept(writer);
    return std::string(buffer.GetString(), buffer.GetSize());
  }
  return std::nullopt;
}

std::string ReadStringOrEmpty(const rapidjson::Value& params, const char* key) {
  auto it = params.FindMember(key);
  if (it == params.MemberEnd() || !it->value.IsString()) {
    return {};
  }
  return std::string(it->value.GetString(), it->value.GetStringLength());
}

bool ReadBoolOrDefault(const rapidjson::Value& params, const char* key,
                       bool fallback) {
  auto it = params.FindMember(key);
  if (it == params.MemberEnd() || !it->value.IsBool()) {
    return fallback;
  }
  return it->value.GetBool();
}

int32_t ReadInt32OrDefault(const rapidjson::Value& params, const char* key,
                           int32_t fallback) {
  auto it = params.FindMember(key);
  if (it == params.MemberEnd() || !it->value.IsInt()) {
    return fallback;
  }
  return it->value.GetInt();
}

class EmbedderLynxViewRefProxy final : public shell::LynxViewRefProxy {
 public:
  EmbedderLynxViewRefProxy(lynx_view_t* view, base::LynxEntityId view_id)
      : view_(view), view_id_(view_id) {}

  bool DispatchCommand(const std::string& op, shell::ViewCommandPayload payload,
                       CommandCallback callback) override {
    lynx_view_t* view = nullptr;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      view = view_;
    }
    if (!view || !view->lynx_template_renderer) {
      return false;
    }

    rapidjson::Document params;
    const std::string raw =
        payload.params_json.empty() ? "{}" : payload.params_json;
    params.Parse(raw.data(), raw.size());
    if (params.HasParseError() || !params.IsObject()) {
      LynxViewRegistry::GetInstance().NotifyLifecycle(
          view_id_, "error", -1, "Invalid Host Script View command JSON");
      return false;
    }

    bool dispatched = false;
    if (op == "loadTemplate") {
      dispatched = DispatchLoadTemplate(view, params, payload.binary);
    } else if (op == "updateMetaData") {
      dispatched = DispatchUpdateMetaData(view, params);
    } else if (op == "reloadTemplate") {
      dispatched = DispatchReloadTemplate(view, params);
    } else if (op == "sendGlobalEvent") {
      dispatched = DispatchSendGlobalEvent(view, params);
    } else if (op == "updateViewport") {
      dispatched = DispatchUpdateViewport(view, params);
    }

    if (dispatched && callback) {
      callback(std::nullopt, std::nullopt);
    }
    return dispatched;
  }

  std::optional<std::string> Query(const std::string& key) const override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!view_ || !view_->lynx_template_renderer) {
      return std::nullopt;
    }
    if (key == "debugRouterSessionId") {
      const int32_t session_id =
          view_->lynx_template_renderer->GetDevtoolSessionId();
      return session_id > 0 ? std::to_string(session_id) : "null";
    }
    if (key == shell::kHostScriptKeyUrl) {
      std::string url = Interceptor::ViewUrl(view_id_);
      if (url.empty()) {
        url = view_->lynx_template_renderer->GetDevtoolTemplateUrl();
      }
      return EncodeJsonString(url);
    }
    return std::nullopt;
  }

  void Invalidate() override {
    std::lock_guard<std::mutex> lock(mutex_);
    view_ = nullptr;
  }

 private:
  bool DispatchLoadTemplate(lynx_view_t* view, const rapidjson::Value& params,
                            const std::vector<uint8_t>& binary) {
    const std::string url = ReadStringOrEmpty(params, "url");
    if (url.empty() && binary.empty()) {
      return false;
    }
    ScopedScriptOrigin origin(view_id_, true);
    lynx_load_meta_t meta;
    meta.url = url;
    if (!binary.empty()) {
      meta.binary_data.data = const_cast<uint8_t*>(binary.data());
      meta.binary_data.length = binary.size();
    }
    if (auto data_json = ReadJsonObjectOrString(params, "initialData")) {
      meta.initial_data = CreateTemplateDataFromJson(
          *data_json, ReadStringOrEmpty(params, "processor"),
          ReadBoolOrDefault(params, "readOnly", false));
    }
    if (auto props_json = ReadJsonObjectOrString(params, "globalProps")) {
      meta.global_props = CreateTemplateDataFromJson(*props_json);
    }
    lynx_view_load_template(view, &meta);
    return true;
  }

  bool DispatchUpdateMetaData(lynx_view_t* view,
                              const rapidjson::Value& params) {
    ScopedScriptOrigin origin(view_id_, true);
    lynx_update_meta_t meta;
    if (auto data_json = ReadJsonObjectOrString(params, "updateData")) {
      meta.update_data = CreateTemplateDataFromJson(*data_json);
    }
    if (auto props_json = ReadJsonObjectOrString(params, "globalProps")) {
      meta.global_props = CreateTemplateDataFromJson(*props_json);
    }
    lynx_view_update_data(view, &meta);
    return true;
  }

  bool DispatchReloadTemplate(lynx_view_t* view,
                              const rapidjson::Value& params) {
    ScopedScriptOrigin origin(view_id_, false);
    lynx_template_data_t data_handle;
    auto data_json = ReadJsonObjectOrString(params, "data");
    data_handle.template_data = CreateTemplateDataFromJson(
        data_json && !data_json->empty() ? *data_json : "{}");
    if (!data_handle.template_data) {
      data_handle.template_data = std::make_shared<tasm::TemplateData>(
          lepus::Value(lepus::Dictionary::Create()), false);
    }

    lynx_template_data_t props_handle;
    bool has_props = false;
    if (auto props_json = ReadJsonObjectOrString(params, "globalProps");
        props_json && !props_json->empty()) {
      props_handle.template_data = CreateTemplateDataFromJson(*props_json);
      has_props = props_handle.template_data != nullptr;
    }
    lynx_view_reload_template(view, &data_handle,
                              has_props ? &props_handle : nullptr);
    return true;
  }

  bool DispatchSendGlobalEvent(lynx_view_t* view,
                               const rapidjson::Value& params) {
    const std::string name = ReadStringOrEmpty(params, "name");
    if (name.empty()) {
      return false;
    }
    std::string array_json;
    auto it = params.FindMember("params");
    if (it != params.MemberEnd()) {
      if (it->value.IsString()) {
        array_json.assign(it->value.GetString(), it->value.GetStringLength());
      } else if (it->value.IsArray()) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        it->value.Accept(writer);
        array_json.assign(buffer.GetString(), buffer.GetSize());
      }
    }
    if (array_json.empty()) {
      return false;
    }
    ScopedScriptOrigin origin(view_id_, false);
    lynx_view_send_global_event(view, name.c_str(), array_json.c_str());
    return true;
  }

  bool DispatchUpdateViewport(lynx_view_t* view,
                              const rapidjson::Value& params) {
    const int32_t width_spec = ReadInt32OrDefault(params, "width", 0);
    const int32_t height_spec = ReadInt32OrDefault(params, "height", 0);
    const bool need_layout = ReadBoolOrDefault(params, "needLayout", true);

    float width = 0.f;
    int32_t width_mode = 1;
    float height = 0.f;
    int32_t height_mode = 1;
    UnpackEmbedderHostScriptMeasureSpec(width_spec, &width, &width_mode);
    UnpackEmbedderHostScriptMeasureSpec(height_spec, &height, &height_mode);

    ScopedScriptOrigin origin(view_id_, false);
    BeforeEmbedderHostScriptUpdateViewport(view, &width, &width_mode, &height,
                                           &height_mode);
    view->lynx_template_renderer->UpdateViewport(width, width_mode, height,
                                                 height_mode, need_layout);
    if (need_layout && view->lynx_ui_renderer) {
      view->lynx_ui_renderer->SetFrame(0.f, 0.f, width, height);
    }
    return true;
  }

  mutable std::mutex mutex_;
  lynx_view_t* view_;
  const base::LynxEntityId view_id_;
};

}  // namespace

int32_t PackEmbedderHostScriptMeasureSpec(float size, int32_t mode) {
  int32_t clamped_size = 0;
  if (std::isfinite(size) && size > 0.f) {
    const long rounded = std::lround(size);
    clamped_size = static_cast<int32_t>(
        std::min<long>(rounded, static_cast<long>(kMeasureSpecSizeMask)));
  }
  const uint32_t normalized_mode =
      (mode >= 0 && mode <= 2) ? static_cast<uint32_t>(mode) : 1u;
  return static_cast<int32_t>((normalized_mode << 30) |
                              static_cast<uint32_t>(clamped_size));
}

void UnpackEmbedderHostScriptMeasureSpec(int32_t spec, float* size,
                                         int32_t* mode) {
  const uint32_t raw = static_cast<uint32_t>(spec);
  const uint32_t parsed_mode = raw >> 30;
  if (mode) {
    *mode = parsed_mode <= 2 ? static_cast<int32_t>(parsed_mode) : 1;
  }
  if (size) {
    *size =
        static_cast<float>(raw & static_cast<uint32_t>(kMeasureSpecSizeMask));
  }
}

void RegisterEmbedderHostScriptModuleInterceptor() {
  shell::HostScriptModuleInterceptor::Register();
}

HostScriptCreateOptions BeforeEmbedderHostScriptViewCreate(
    const lynx_view_builder_t& builder) {
  HostScriptCreateOptions out;
  out.builder = builder;
  out.builder.background_runtime = nullptr;
  if (!Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kCreate},
                            Interceptor::Domain::kUI)) {
    return out;
  }

  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty(kThreadStrategy, lepus::Value(0));
  request.SetProperty(kEnableJSRuntime,
                      lepus::Value(builder.enable_js_runtime));
  if (builder.has_initial_viewport) {
    lepus::Value specs(lepus::Dictionary::Create());
    specs.SetProperty(kWidth, lepus::Value(PackEmbedderHostScriptMeasureSpec(
                                  builder.frame.width, 1)));
    specs.SetProperty(kHeight, lepus::Value(PackEmbedderHostScriptMeasureSpec(
                                   builder.frame.height, 1)));
    request.SetProperty(kPresetMeasuredSpec, std::move(specs));
  }
  if (builder.screen_size.width >= 1.f && builder.screen_size.height >= 1.f) {
    lepus::Value screen(lepus::Dictionary::Create());
    screen.SetProperty(kWidth, lepus::Value(static_cast<int32_t>(
                                   std::lround(builder.screen_size.width))));
    screen.SetProperty(kHeight, lepus::Value(static_cast<int32_t>(
                                    std::lround(builder.screen_size.height))));
    request.SetProperty(kScreenSize, std::move(screen));
  }
  if (builder.screen_size.pixel_ratio > 0.f) {
    request.SetProperty(
        kDensity,
        lepus::Value(static_cast<double>(builder.screen_size.pixel_ratio)));
  }
  if (builder.font_scale > 0.f) {
    request.SetProperty(kFontScale,
                        lepus::Value(static_cast<double>(builder.font_scale)));
  }

  auto patch = DispatchViewEvent(InterceptKind::kCreate, std::move(request));
  if (!patch.IsTable()) {
    return out;
  }

  if (auto strategy = patch.GetProperty(kThreadStrategy); strategy.IsNumber()) {
    const int mode = static_cast<int>(strategy.Number());
    if (mode >= 0 && mode <= 3) {
      out.thread_mode = mode;
    }
  }
  if (auto enable_js = patch.GetProperty(kEnableJSRuntime);
      enable_js.IsBool()) {
    out.builder.enable_js_runtime = enable_js.Bool();
  }
  if (auto specs = patch.GetProperty(kPresetMeasuredSpec); specs.IsTable()) {
    auto w = specs.GetProperty(kWidth);
    auto h = specs.GetProperty(kHeight);
    if (w.IsNumber() && h.IsNumber()) {
      out.builder.has_initial_viewport = true;
      UnpackEmbedderHostScriptMeasureSpec(static_cast<int32_t>(w.Number()),
                                          &out.builder.frame.width,
                                          &out.initial_width_mode);
      UnpackEmbedderHostScriptMeasureSpec(static_cast<int32_t>(h.Number()),
                                          &out.builder.frame.height,
                                          &out.initial_height_mode);
    }
  }
  if (auto screen = patch.GetProperty(kScreenSize); screen.IsTable()) {
    auto w = screen.GetProperty(kWidth);
    auto h = screen.GetProperty(kHeight);
    if (w.IsNumber() && h.IsNumber()) {
      out.builder.screen_size.width = static_cast<float>(w.Number());
      out.builder.screen_size.height = static_cast<float>(h.Number());
    }
  }
  if (auto density = patch.GetProperty(kDensity);
      density.IsNumber() && density.Number() > 0.0) {
    out.builder.screen_size.pixel_ratio = static_cast<float>(density.Number());
  }
  if (auto font_scale = patch.GetProperty(kFontScale);
      font_scale.IsNumber() && font_scale.Number() > 0.0) {
    out.builder.font_scale = static_cast<float>(font_scale.Number());
  }
  return out;
}

void RegisterEmbedderHostScriptView(lynx_view_t* view) {
  if (!view || !view->lynx_template_renderer) {
    return;
  }
  const auto view_id = view->lynx_template_renderer->GetViewId();
  if (view_id == base::kUnavailableLynxEntityId) {
    return;
  }
  LynxViewRegistry::GetInstance().Register(
      view_id, std::make_shared<EmbedderLynxViewRefProxy>(view, view_id),
      {{shell::kHostScriptKeyUrl, EncodeJsonString("")}});
}

void UnregisterEmbedderHostScriptView(lynx_view_t* view) {
  if (!view || !view->lynx_template_renderer) {
    return;
  }
  const auto view_id = view->lynx_template_renderer->GetViewId();
  if (view_id == base::kUnavailableLynxEntityId) {
    return;
  }
  Interceptor::ClearViewUrl(view_id);
  LynxViewRegistry::GetInstance().Unregister(view_id);
}

void NotifyEmbedderHostScriptViewLifecycle(lynx_view_t* view,
                                           const char* event_name, int32_t code,
                                           const std::string& message) {
  if (!view || !view->lynx_template_renderer || !event_name) {
    return;
  }
  const auto view_id = view->lynx_template_renderer->GetViewId();
  if (view_id == base::kUnavailableLynxEntityId) {
    return;
  }
  LynxViewRegistry::GetInstance().NotifyLifecycle(view_id, event_name, code,
                                                  message);
}

HostScriptLoadMeta BeforeEmbedderHostScriptLoadTemplate(
    lynx_view_t* view, const lynx_load_meta_t& meta) {
  const auto view_id = (view && view->lynx_template_renderer)
                           ? view->lynx_template_renderer->GetViewId()
                           : base::kUnavailableLynxEntityId;
  const bool from_script = ConsumeScriptOrigin(view_id);

  HostScriptLoadMeta out;
  out.meta.url = meta.url;
  out.meta.template_bundle = meta.template_bundle;
  out.meta.initial_data = meta.initial_data;
  out.meta.global_props = meta.global_props;
  if (meta.binary_data.data && meta.binary_data.length > 0) {
    out.meta.binary_data.data = meta.binary_data.data;
    out.meta.binary_data.length = meta.binary_data.length;
  }

  if (!Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kLoadTemplate},
                            Interceptor::Domain::kUI)) {
    CommitViewUrl(view_id, out.meta.url);
    return out;
  }

  const auto kUrl = BASE_STATIC_STRING(shell::kHostScriptKeyUrl);
  const auto kBytes = BASE_STATIC_STRING(shell::kHostScriptKeyBytes);

  lepus::Value original_source(lepus::Dictionary::Create());
  if (meta.template_bundle) {
    original_source.SetProperty(kKind, lepus::Value("bundle"));
  } else if (meta.binary_data.data && meta.binary_data.length > 0) {
    original_source.SetProperty(kKind, lepus::Value("bytes"));
    original_source.SetProperty(
        kSize, lepus::Value(static_cast<int64_t>(meta.binary_data.length)));
  } else {
    original_source.SetProperty(kKind, lepus::Value("url"));
  }

  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty(kUrl, lepus::Value(meta.url));
  request.SetProperty(kSource, original_source);
  if (meta.initial_data) {
    request.SetProperty(kInitialData, meta.initial_data->GetValue());
  }
  if (meta.global_props) {
    request.SetProperty(kGlobalProps, meta.global_props->GetValue());
  }

  auto patch = DispatchViewEvent(InterceptKind::kLoadTemplate,
                                 std::move(request), view_id, from_script);
  if (patch.IsTable()) {
    const auto& table = *patch.Table();
    if (auto it = table.find(kUrl);
        it != table.end() && it->second.IsString()) {
      out.meta.url = it->second.StdString();
    }
    if (auto it = table.find(kSource); it != table.end() &&
                                       it->second.IsTable() &&
                                       !(it->second == original_source)) {
      auto kind = it->second.GetProperty(kKind);
      if (kind.IsString()) {
        if (kind.StdString() == "url") {
          out.meta.template_bundle.reset();
          out.meta.binary_data = {};
        } else if (kind.StdString() == "bytes") {
          auto bytes = it->second.GetProperty(kBytes);
          if (bytes.IsByteArray() && bytes.ByteArray() &&
              bytes.ByteArray()->GetLength() > 0) {
            auto arr = bytes.ByteArray();
            out.meta.template_bundle.reset();
            out.owned_binary.assign(arr->GetPtr(),
                                    arr->GetPtr() + arr->GetLength());
            out.meta.binary_data.data = out.owned_binary.data();
            out.meta.binary_data.length = out.owned_binary.size();
            out.meta.binary_data.dtor = nullptr;
          }
        }
      }
    }
    if (auto it = table.find(kInitialData); it != table.end()) {
      out.meta.initial_data =
          CreatePatchedTemplateData(it->second, meta.initial_data);
    }
    if (auto it = table.find(kGlobalProps); it != table.end()) {
      out.meta.global_props = CreatePatchedTemplateData(it->second, nullptr);
    }
  }

  CommitViewUrl(view_id, out.meta.url);
  return out;
}

lynx_update_meta_t BeforeEmbedderHostScriptUpdateMetaData(
    lynx_view_t* view, const lynx_update_meta_t& meta) {
  const auto view_id = (view && view->lynx_template_renderer)
                           ? view->lynx_template_renderer->GetViewId()
                           : base::kUnavailableLynxEntityId;
  const bool from_script = ConsumeScriptOrigin(view_id);

  lynx_update_meta_t resolved;
  resolved.update_data = meta.update_data;
  resolved.global_props = meta.global_props;
  if (!Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kUpdateMetaData},
                            Interceptor::Domain::kUI)) {
    return resolved;
  }

  lepus::Value request(lepus::Dictionary::Create());
  if (meta.update_data) {
    request.SetProperty(kUpdateData, meta.update_data->GetValue());
  }
  if (meta.global_props) {
    request.SetProperty(kGlobalProps, meta.global_props->GetValue());
  }

  auto patch = DispatchViewEvent(InterceptKind::kUpdateMetaData,
                                 std::move(request), view_id, from_script);
  if (!patch.IsTable()) {
    return resolved;
  }

  const auto& table = *patch.Table();
  if (auto it = table.find(kUpdateData); it != table.end()) {
    resolved.update_data =
        CreatePatchedTemplateData(it->second, meta.update_data);
  }
  if (auto it = table.find(kGlobalProps); it != table.end()) {
    resolved.global_props = CreatePatchedTemplateData(it->second, nullptr);
  }
  return resolved;
}

void BeforeEmbedderHostScriptUpdateViewport(lynx_view_t* view, float* width,
                                            int32_t* width_mode, float* height,
                                            int32_t* height_mode) {
  if (!view || !view->lynx_template_renderer || !width || !width_mode ||
      !height || !height_mode) {
    return;
  }
  if (!Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kUpdateViewport},
                            Interceptor::Domain::kUI)) {
    return;
  }
  const auto view_id = view->lynx_template_renderer->GetViewId();
  const int32_t width_spec =
      PackEmbedderHostScriptMeasureSpec(*width, *width_mode);
  const int32_t height_spec =
      PackEmbedderHostScriptMeasureSpec(*height, *height_mode);

  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty(kWidth, lepus::Value(width_spec));
  request.SetProperty(kHeight, lepus::Value(height_spec));

  auto patch = DispatchViewEvent(InterceptKind::kUpdateViewport,
                                 std::move(request), view_id);
  if (!patch.IsTable()) {
    return;
  }
  if (auto next_w = patch.GetProperty(kWidth); next_w.IsNumber()) {
    UnpackEmbedderHostScriptMeasureSpec(static_cast<int32_t>(next_w.Number()),
                                        width, width_mode);
  }
  if (auto next_h = patch.GetProperty(kHeight); next_h.IsNumber()) {
    UnpackEmbedderHostScriptMeasureSpec(static_cast<int32_t>(next_h.Number()),
                                        height, height_mode);
  }
}

}  // namespace embedder
}  // namespace lynx
