// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/node_lynx_host_script.h"

#include <cmath>
#include <mutex>
#include <optional>
#include <utility>

#include "base/include/string/string_utils.h"
#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/base_value.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/shell/host_script/lynx_view/lynx_view_ref_proxy.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/host_script_interceptor_bindings.h"
#include "core/shell/host_script/runtime/host_script_module_interceptor.h"
#include "core/shell/host_script/runtime/host_script_platform_registry.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "core/shell/host_script/runtime/process_runtime.h"
#include "third_party/rapidjson/document.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace node {
namespace {

using lynx::shell::HostScriptInterceptorBindings;
using lynx::shell::HostScriptModuleInterceptor;
using lynx::shell::HostScriptPlatformRegistry;
using lynx::shell::InterceptKind;
using lynx::shell::Interceptor;
using lynx::shell::LynxViewRefProxy;
using lynx::shell::LynxViewRegistry;
using lynx::shell::ProcessRuntime;
using lynx::shell::ViewCommandPayload;
using Domain = ProcessRuntime::Domain;

BASE_STATIC_STRING_DECL(kUpdateData, "updateData");
BASE_STATIC_STRING_DECL(kGlobalProps, "globalProps");
const auto kViewId = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyViewId);
const auto kRequest = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyRequest);
const auto kUrl = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyUrl);
const auto kBytes = BASE_STATIC_STRING(lynx::shell::kHostScriptKeyBytes);
BASE_STATIC_STRING_DECL(kKind, "kind");
BASE_STATIC_STRING_DECL(kSize, "size");
BASE_STATIC_STRING_DECL(kSource, "source");
BASE_STATIC_STRING_DECL(kInitialData, "initialData");
BASE_STATIC_STRING_DECL(kOrigin, "origin");
BASE_STATIC_STRING_DECL(kWidth, "width");
BASE_STATIC_STRING_DECL(kHeight, "height");

struct ControllerState {
  // Accessed only on the Node main thread.
  std::string resource_root;

  // Accessed only on the UI thread (Node.js main thread).
  bool initialized = false;
};

ControllerState& State() {
  static auto* state = new ControllerState();
  return *state;
}

std::string EncodeJsonString(const std::string& value) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
  return {buffer.GetString(), buffer.GetSize()};
}

void WriteLepusJson(rapidjson::Writer<rapidjson::StringBuffer>& writer,
                    const lepus::Value& value) {
  if (value.IsNil() || value.IsUndefined()) {
    writer.Null();
  } else if (value.IsBool()) {
    writer.Bool(value.Bool());
  } else if (value.IsInt64()) {
    writer.Int64(value.Int64());
  } else if (value.IsUInt64()) {
    writer.Uint64(value.UInt64());
  } else if (value.IsInt32()) {
    writer.Int(value.Int32());
  } else if (value.IsUInt32()) {
    writer.Uint(value.UInt32());
  } else if (value.IsNumber()) {
    double number = value.Number();
    if (std::isfinite(number) && std::floor(number) == number &&
        number >= -9007199254740991.0 && number <= 9007199254740991.0 &&
        !(number == 0.0 && std::signbit(number))) {
      writer.Int64(static_cast<int64_t>(number));
    } else if (std::isfinite(number)) {
      writer.Double(number);
    } else {
      writer.Null();
    }
  } else if (value.IsString()) {
    auto text = value.StdString();
    writer.String(text.data(), static_cast<rapidjson::SizeType>(text.size()));
  } else if (value.IsArray()) {
    writer.StartArray();
    for (size_t i = 0; i < value.Array()->size(); ++i) {
      WriteLepusJson(writer, value.Array()->get(i));
    }
    writer.EndArray();
  } else if (value.IsTable()) {
    writer.StartObject();
    for (const auto& [key, item] : *value.Table()) {
      writer.Key(key.c_str(), static_cast<rapidjson::SizeType>(key.length()));
      WriteLepusJson(writer, item);
    }
    writer.EndObject();
  } else {
    writer.Null();
  }
}

std::string SerializeLepusJson(const lepus::Value& value) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  WriteLepusJson(writer, value);
  return {buffer.GetString(), buffer.GetSize()};
}

std::optional<Domain> ToDomain(HostScriptThread thread) {
  switch (thread) {
    case HostScriptThread::kBTS:
      return Domain::kBTS;
    case HostScriptThread::kMTS:
      return Domain::kMTS;
    case HostScriptThread::kUI:
      return Domain::kUI;
  }
  return std::nullopt;
}

// Runs on the UI thread. Lazily initializes ProcessRuntime and registries.
bool PrepareOnUIThread() {
  if (!ProcessRuntime::IsInstalled()) {
    return false;
  }
  auto& state = State();
  if (state.initialized) {
    return true;
  }
  const auto& resource_root = state.resource_root;
  base::TaskRunnerManufactor runners(base::MOST_ON_TASM, false, false);
  state.initialized = ProcessRuntime::GetInstance().Initialize(
      {runners.GetJSTaskRunner(), runners.GetTASMTaskRunner(),
       runners.GetUITaskRunner()},
      {},
      HostScriptInterceptorBindings::CreateFactory(
          resource_root, &NodeHostScript::IsInstalled),
      {}, ProcessRuntime::InitializationMode::kLazy);
  if (state.initialized) {
    LynxViewRegistry::GetInstance().SetUIRunner(runners.GetUITaskRunner());
    HostScriptPlatformRegistry::GetInstance().SetUIRunner(
        runners.GetUITaskRunner());
  }
  return state.initialized;
}

class NodeLynxViewProxy final : public LynxViewRefProxy {
 public:
  explicit NodeLynxViewProxy(std::shared_ptr<NodeHostScriptViewTarget> target)
      : target_(std::move(target)) {}

  bool DispatchCommand(const std::string& op, ViewCommandPayload payload,
                       CommandCallback callback) override {
    std::shared_ptr<NodeHostScriptViewTarget> target;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      target = target_;
    }
    if (!target) {
      return false;
    }

    rapidjson::Document params;
    params.Parse(payload.params_json.c_str(), payload.params_json.size());
    if (params.HasParseError() || !params.IsObject()) {
      return false;
    }
    auto read_str = [&](const char* key) -> std::string {
      auto it = params.FindMember(key);
      if (it != params.MemberEnd() && it->value.IsString()) {
        return std::string(it->value.GetString(), it->value.GetStringLength());
      }
      return {};
    };
    auto read_bool = [&](const char* key, bool fallback = false) -> bool {
      auto it = params.FindMember(key);
      return (it != params.MemberEnd() && it->value.IsBool())
                 ? it->value.GetBool()
                 : fallback;
    };

    if (op == "updateMetaData") {
      std::string update_data = read_str("updateData");
      std::string global_props = read_str("globalProps");
      if (update_data.empty() && global_props.empty()) {
        return false;
      }
      target->UpdateMetaDataFromHostScript(std::move(update_data),
                                           std::move(global_props));
    } else if (op == "sendGlobalEvent") {
      std::string name = read_str("name");
      std::string event_params = read_str("params");
      if (name.empty() || event_params.empty()) {
        return false;
      }
      target->SendGlobalEventFromHostScript(std::move(name),
                                            std::move(event_params));
    } else if (op == "reloadTemplate") {
      std::string data = read_str("data");
      std::string global_props = read_str("globalProps");
      target->ReloadTemplateFromHostScript(std::move(data),
                                           std::move(global_props));
    } else if (op == "loadTemplate") {
      std::string url = read_str("url");
      if (url.empty()) {
        return false;
      }
      std::string initial_data = read_str("initialData");
      std::string global_props = read_str("globalProps");
      if (read_bool("hasTemplate")) {
        if (payload.binary.empty()) {
          return false;
        }
        std::string processor = read_str("processor");
        bool read_only = read_bool("readOnly", false);
        target->LoadTemplateFromHostScript(
            std::move(url), std::move(payload.binary), std::move(initial_data),
            std::move(global_props), std::move(processor), read_only);
      } else {
        target->LoadUrlFromHostScript(std::move(url), std::move(initial_data),
                                      std::move(global_props));
      }
    } else if (op == "updateViewport") {
      auto width_it = params.FindMember("width");
      auto height_it = params.FindMember("height");
      if (width_it == params.MemberEnd() || height_it == params.MemberEnd() ||
          !width_it->value.IsInt() || !height_it->value.IsInt()) {
        return false;
      }
      int32_t width_spec = width_it->value.GetInt();
      int32_t height_spec = height_it->value.GetInt();
      bool need_layout = read_bool("needLayout", true);
      target->UpdateViewportFromHostScript(width_spec, height_spec,
                                           need_layout);
    } else {
      return false;
    }

    if (callback) {
      callback(std::nullopt, std::nullopt);
    }
    return true;
  }

  std::optional<std::string> Query(const std::string& key) const override {
    std::shared_ptr<NodeHostScriptViewTarget> target;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      target = target_;
    }
    if (!target) {
      return std::nullopt;
    }
    if (key == "debugRouterSessionId") {
      int32_t session_id = target->GetDebugRouterSessionId();
      return session_id > 0 ? std::to_string(session_id) : "null";
    }
    return std::nullopt;
  }

  void Invalidate() override {
    std::lock_guard<std::mutex> lock(mutex_);
    target_.reset();
  }

 private:
  mutable std::mutex mutex_;
  std::shared_ptr<NodeHostScriptViewTarget> target_;
};

lepus::Value DispatchViewEvent(InterceptKind kind, lepus::Value request,
                               base::LynxEntityId view_id,
                               std::optional<bool> from_script = std::nullopt) {
  auto provider = Interceptor::Current({kind}, Interceptor::Domain::kUI);
  if (!provider) {
    return lepus::Value();
  }
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty(kViewId, lepus::Value(std::to_string(view_id)));
  if (from_script.has_value()) {
    event.SetProperty(kOrigin,
                      lepus::Value(*from_script ? "host-script" : "host"));
  }
  event.SetProperty(kRequest, std::move(request));
  auto result = provider->Dispatch(kind, event);
  return result.failed ? lepus::Value() : std::move(result.patch);
}

}  // namespace

bool HostScriptLoadRequest::CanStart() const {
  const auto elapsed = std::chrono::steady_clock::now() - started_;
  return state_.load() == State::kPending &&
         std::chrono::duration<double, std::milli>(elapsed).count() <
             timeout_ms_;
}

bool HostScriptLoadRequest::TryCommit() {
  State pending = State::kPending;
  return CanStart() &&
         state_.compare_exchange_strong(pending, State::kCommitting);
}

bool HostScriptLoadRequest::Cancel() {
  State pending = State::kPending;
  return state_.compare_exchange_strong(pending, State::kCancelled);
}

void NodeHostScript::Install(std::string resource_root) {
  if (ProcessRuntime::IsInstalled()) return;
  State().resource_root = std::move(resource_root);
  HostScriptModuleInterceptor::Register();
  ProcessRuntime::MarkInstalled();
}

bool NodeHostScript::IsInstalled() { return ProcessRuntime::IsInstalled(); }

void NodeHostScript::LoadScript(
    std::string source, std::string url, HostScriptThread thread,
    std::shared_ptr<HostScriptLoadRequest> request,
    std::function<void(std::string error)> completion) {
  auto domain = ToDomain(thread);
  if (!domain) {
    if (completion) {
      completion(lynx::shell::kHostScriptErrInvalidDomain);
    }
    return;
  }
  auto ui_runner = base::UIThread::GetRunner();
  if (!ui_runner) {
    if (completion) {
      completion("HSR runtime is not connected");
    }
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(
      ui_runner, [source = std::move(source), url = std::move(url),
                  domain = *domain, request = std::move(request),
                  completion = std::move(completion)]() mutable {
        if (!PrepareOnUIThread()) {
          if (completion) {
            completion(ProcessRuntime::IsInstalled()
                           ? "HSR_INIT_FAILED"
                           : "HSR runtime is not connected");
          }
          return;
        }
        std::string resolved_url =
            url.empty() ? "host-script://main.js" : std::move(url);
        ProcessRuntime::GetInstance().LoadScript(
            std::move(source), std::move(resolved_url),
            [completion =
                 std::move(completion)](ProcessRuntime::Result result) {
              if (!completion) {
                return;
              }
              if (result.success) {
                completion("");
              } else {
                completion(result.error.empty() ? "HSR_LOAD_FAILED"
                                                : result.error);
              }
            },
            domain,
            [request = std::move(request)](ProcessRuntime::LoadStage stage) {
              return stage == ProcessRuntime::LoadStage::kStart
                         ? request->CanStart()
                         : request->TryCommit();
            });
      });
}

void NodeHostScript::Evaluate(
    std::string expression, std::string url, HostScriptThread thread,
    bool debug, std::shared_ptr<HostScriptLoadRequest> request,
    std::function<void(HostScriptEvalResult)> completion) {
  auto domain = ToDomain(thread);
  if (!domain) {
    if (completion) {
      HostScriptEvalResult res;
      res.error = lynx::shell::kHostScriptErrInvalidDomain;
      completion(std::move(res));
    }
    return;
  }
  auto ui_runner = base::UIThread::GetRunner();
  if (!ui_runner) {
    if (completion) {
      HostScriptEvalResult res;
      res.error = "HSR runtime is not connected";
      completion(std::move(res));
    }
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(
      ui_runner, [expression = std::move(expression), url = std::move(url),
                  domain = *domain, debug, request = std::move(request),
                  completion = std::move(completion)]() mutable {
        if (!PrepareOnUIThread()) {
          if (completion) {
            HostScriptEvalResult res;
            res.error = ProcessRuntime::IsInstalled()
                            ? "HSR_INIT_FAILED"
                            : "HSR runtime is not connected";
            completion(std::move(res));
          }
          return;
        }
        std::string resolved_url =
            url.empty() ? "host-script://eval.js" : std::move(url);
        ProcessRuntime::GetInstance().Evaluate(
            domain, expression.empty() ? "void 0;" : std::move(expression),
            std::move(resolved_url),
            [completion =
                 std::move(completion)](ProcessRuntime::Result result) {
              if (!completion) {
                return;
              }
              HostScriptEvalResult out;
              out.success = result.success;
              out.has_value = result.has_value;
              out.value_json = std::move(result.value_json);
              out.error = std::move(result.error);
              completion(std::move(out));
            },
            debug,
            [request = std::move(request)]() {
              return !request || request->CanStart();
            });
      });
}

void NodeHostScript::RegisterView(
    std::shared_ptr<NodeHostScriptViewTarget> target) {
  if (!target || !PrepareOnUIThread()) {
    return;
  }
  const base::LynxEntityId view_id = target->GetViewId();
  if (view_id < 0) {
    return;
  }
  ProcessRuntime::GetInstance().InitializeBindings();
  auto proxy = std::make_shared<NodeLynxViewProxy>(std::move(target));
  if (LynxViewRegistry::GetInstance().Register(
          view_id, std::move(proxy),
          {{lynx::shell::kHostScriptKeyUrl, "\"\""}})) {
    Interceptor::RegisterView(view_id);
  }
}

void NodeHostScript::UpdateViewUrl(base::LynxEntityId view_id,
                                   const std::string& url) {
  if (view_id < 0) {
    return;
  }
  auto& registry = LynxViewRegistry::GetInstance();
  if (!registry.IsRegistered(view_id)) {
    return;
  }
  Interceptor::UpdateViewUrl(view_id, url);
  registry.SetProperty(view_id, lynx::shell::kHostScriptKeyUrl,
                       EncodeJsonString(url));
}

void NodeHostScript::NotifyViewLifecycle(base::LynxEntityId view_id,
                                         const std::string& event, int32_t code,
                                         const std::string& message) {
  if (view_id < 0 || event.empty()) {
    return;
  }
  LynxViewRegistry::GetInstance().NotifyLifecycle(view_id, event, code,
                                                  message);
}

void NodeHostScript::UnregisterView(base::LynxEntityId view_id) {
  if (view_id < 0) {
    return;
  }
  auto& registry = LynxViewRegistry::GetInstance();
  if (!registry.IsRegistered(view_id)) {
    return;
  }
  registry.Unregister(view_id);
  Interceptor::DestroyView(view_id);
  Interceptor::ClearViewUrl(view_id);
}

HostScriptLoadTemplateResult NodeHostScript::BeforeLoadTemplate(
    base::LynxEntityId view_id, std::string& url, std::vector<uint8_t>& bytes,
    std::string& initial_data, std::string& global_props, bool from_script) {
  HostScriptLoadTemplateResult outcome;
  if (view_id < 0 || !Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kLoadTemplate},
                            Interceptor::Domain::kUI)) {
    return outcome;
  }
  lepus::Value original_source(lepus::Dictionary::Create());
  original_source.SetProperty(kKind,
                              lepus::Value(bytes.empty() ? "url" : "bytes"));
  if (!bytes.empty()) {
    original_source.SetProperty(
        kSize, lepus::Value(static_cast<int64_t>(bytes.size())));
  }
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty(kUrl, lepus::Value(url));
  request.SetProperty(kSource, original_source);
  if (!initial_data.empty()) {
    auto parsed = lepus::jsonValueTolepusValue(initial_data.c_str());
    if (parsed.IsTable()) {
      request.SetProperty(kInitialData, std::move(parsed));
    }
  }
  if (!global_props.empty()) {
    auto parsed = lepus::jsonValueTolepusValue(global_props.c_str());
    if (parsed.IsTable()) {
      request.SetProperty(kGlobalProps, std::move(parsed));
    }
  }
  auto patch = DispatchViewEvent(InterceptKind::kLoadTemplate,
                                 std::move(request), view_id, from_script);
  if (!patch.IsTable()) {
    return outcome;
  }
  for (const auto& [key, value] : *patch.Table()) {
    if (key == kUrl && value.IsString()) {
      url = value.StdString();
    } else if (key == kInitialData) {
      initial_data = (value.IsNil() || value.IsUndefined())
                         ? ""
                         : SerializeLepusJson(value);
    } else if (key == kGlobalProps) {
      global_props = (value.IsNil() || value.IsUndefined())
                         ? ""
                         : SerializeLepusJson(value);
    } else if (key == kSource && value.IsTable() && value != original_source) {
      auto kind = value.GetProperty(kKind);
      if (!kind.IsString()) {
        continue;
      }
      if (kind.StdString() == "bytes") {
        auto next_bytes = value.GetProperty(kBytes);
        if (next_bytes.IsByteArray() && next_bytes.ByteArray() &&
            next_bytes.ByteArray()->GetLength() > 0) {
          const auto* ptr = next_bytes.ByteArray()->GetPtr();
          bytes.assign(ptr, ptr + next_bytes.ByteArray()->GetLength());
          outcome.fetch_url = false;
        }
      } else if (kind.StdString() == "url") {
        outcome.fetch_url = true;
      }
    }
  }
  return outcome;
}

void NodeHostScript::BeforeUpdateMetaData(base::LynxEntityId view_id,
                                          std::string& update_data,
                                          std::string& global_props,
                                          bool from_script) {
  if (view_id < 0 || !Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kUpdateMetaData},
                            Interceptor::Domain::kUI)) {
    return;
  }
  lepus::Value request(lepus::Dictionary::Create());
  if (!update_data.empty()) {
    auto parsed = lepus::jsonValueTolepusValue(update_data.c_str());
    if (parsed.IsTable()) {
      request.SetProperty(kUpdateData, std::move(parsed));
    }
  }
  if (!global_props.empty()) {
    auto parsed = lepus::jsonValueTolepusValue(global_props.c_str());
    if (parsed.IsTable()) {
      request.SetProperty(kGlobalProps, std::move(parsed));
    }
  }
  auto patch = DispatchViewEvent(InterceptKind::kUpdateMetaData,
                                 std::move(request), view_id, from_script);
  if (!patch.IsTable()) {
    return;
  }
  for (const auto& [key, value] : *patch.Table()) {
    if (key == kUpdateData) {
      update_data = (value.IsNil() || value.IsUndefined())
                        ? ""
                        : SerializeLepusJson(value);
    } else if (key == kGlobalProps) {
      global_props = (value.IsNil() || value.IsUndefined())
                         ? ""
                         : SerializeLepusJson(value);
    }
  }
}

void NodeHostScript::BeforeUpdateViewport(base::LynxEntityId view_id,
                                          int32_t& width_spec,
                                          int32_t& height_spec) {
  if (view_id < 0 || !Interceptor::IsEnabled() ||
      !Interceptor::Current({InterceptKind::kUpdateViewport},
                            Interceptor::Domain::kUI)) {
    return;
  }
  lepus::Value request(lepus::Dictionary::Create());
  request.SetProperty(kWidth, lepus::Value(width_spec));
  request.SetProperty(kHeight, lepus::Value(height_spec));
  auto patch = DispatchViewEvent(InterceptKind::kUpdateViewport,
                                 std::move(request), view_id, true);
  if (!patch.IsTable()) {
    return;
  }
  auto next_width = patch.GetProperty(kWidth);
  if (next_width.IsNumber()) {
    width_spec = static_cast<int32_t>(next_width.Number());
  }
  auto next_height = patch.GetProperty(kHeight);
  if (next_height.IsNumber()) {
    height_spec = static_cast<int32_t>(next_height.Number());
  }
}

}  // namespace node
}  // namespace lynx
