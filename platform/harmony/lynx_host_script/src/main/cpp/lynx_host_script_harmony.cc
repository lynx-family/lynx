// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_host_script/src/main/cpp/lynx_host_script_harmony.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/include/log/logging.h"
#include "base/include/platform/harmony/napi_util.h"
#include "base/include/value/table.h"
#include "core/base/lynx_export.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/shell/host_script/lynx_view/lynx_view_ref_proxy.h"
#include "core/shell/host_script/lynx_view/lynx_view_registry.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "core/shell/host_script/runtime/process_runtime_standalone.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_template_renderer.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_host_script/src/main/cpp/process_runtime_harmony.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace harmony {
namespace {

struct BridgeEnvState {
  napi_env env = nullptr;
  napi_ref dispatch_command_ref = nullptr;
};

// Only the active environment owns the bridge. A queued completion must not
// acquire a replacement environment, even if N-API reuses the same addresses.
std::shared_ptr<BridgeEnvState>& GetBridgeState() {
  static std::shared_ptr<BridgeEnvState> state;
  return state;
}

void OnEnvCleanup(void* data) {
  static_cast<std::shared_ptr<BridgeEnvState>*>(data)->reset();
}

bool CanBindDispatcher(napi_env env) {
  const auto& state = GetBridgeState();
  return !state || state->env == env;
}

bool IsDispatcherBound(napi_env env) {
  const auto& state = GetBridgeState();
  return state && state->env == env && state->dispatch_command_ref != nullptr;
}

bool BindDispatcher(napi_env env, napi_value fn) {
  auto& state = GetBridgeState();
  if (state && state->env != env) return false;
  if (!state) {
    if (napi_add_env_cleanup_hook(env, OnEnvCleanup, &state) != napi_ok) {
      return false;
    }
    state = std::make_shared<BridgeEnvState>();
    state->env = env;
  }
  napi_ref ref = nullptr;
  if (napi_create_reference(env, fn, 1, &ref) != napi_ok) return false;
  if (state->dispatch_command_ref) {
    napi_delete_reference(env, state->dispatch_command_ref);
  }
  state->dispatch_command_ref = ref;
  return true;
}

using ScriptResult = shell::ProcessRuntime::Result;

shell::ProcessRuntime::Completion BindCompletion(
    napi_env env, napi_value fn,
    void (*reply)(napi_env, napi_value, const ScriptResult&)) {
  const auto& state = GetBridgeState();
  if (!state || state->env != env) {
    napi_throw_error(env, nullptr,
                     "Host Script is not installed in this environment");
    return {};
  }
  napi_ref ref = nullptr;
  if (napi_create_reference(env, fn, 1, &ref) != napi_ok) return {};
  return [owner = std::weak_ptr<BridgeEnvState>(state), ref,
          reply](ScriptResult result) {
    auto bridge = owner.lock();
    if (!bridge) return;
    base::NapiHandleScope scope(bridge->env);
    napi_value callback = nullptr;
    napi_get_reference_value(bridge->env, ref, &callback);
    napi_delete_reference(bridge->env, ref);
    if (callback) reply(bridge->env, callback, result);
  };
}

// Script completions can arrive on runtime threads. N-API callbacks run on UI.
shell::ProcessRuntime::Completion PostToUIThread(
    shell::ProcessRuntime::Completion completion) {
  return [completion = std::move(completion)](ScriptResult result) mutable {
    fml::TaskRunner::RunNowOrPostTask(base::UIThread::GetRunner(),
                                      [completion = std::move(completion),
                                       result = std::move(result)]() mutable {
                                        completion(std::move(result));
                                      });
  };
}

bool IsFunction(napi_env env, napi_value value) {
  napi_valuetype type = napi_undefined;
  return value && napi_typeof(env, value, &type) == napi_ok &&
         type == napi_function;
}

std::string EncodeJsonString(const std::string& value) {
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
  return {buffer.GetString(), buffer.GetSize()};
}

bool ParseDomainArg(int32_t thread_id, shell::ProcessRuntime::Domain* out) {
  switch (thread_id) {
    case 0:
      *out = shell::ProcessRuntime::Domain::kBTS;
      return true;
    case 1:
      *out = shell::ProcessRuntime::Domain::kMTS;
      return true;
    case 2:
      *out = shell::ProcessRuntime::Domain::kUI;
      return true;
    default:
      return false;
  }
}

class HarmonyLynxViewRefProxy final : public shell::LynxViewRefProxy {
 public:
  explicit HarmonyLynxViewRefProxy(base::LynxEntityId view_id)
      : view_id_(view_id) {}

  bool DispatchCommand(const std::string& op, shell::ViewCommandPayload payload,
                       CommandCallback callback) override {
    if (invalidated_.load(std::memory_order_acquire)) {
      return false;
    }
    const auto& state = GetBridgeState();
    if (!state || !state->dispatch_command_ref) {
      return false;
    }
    napi_env env = state->env;
    base::NapiHandleScope scope(env);
    napi_value dispatch_fn = nullptr;
    if (napi_get_reference_value(env, state->dispatch_command_ref,
                                 &dispatch_fn) != napi_ok ||
        !dispatch_fn) {
      return false;
    }
    napi_value argv[4] = {nullptr};
    napi_create_int64(env, view_id_, &argv[0]);
    napi_create_string_utf8(env, op.data(), op.size(), &argv[1]);
    napi_create_string_utf8(env, payload.params_json.data(),
                            payload.params_json.size(), &argv[2]);
    if (!payload.binary.empty()) {
      void* buf_data = nullptr;
      if (napi_create_arraybuffer(env, payload.binary.size(), &buf_data,
                                  &argv[3]) == napi_ok &&
          buf_data) {
        std::memcpy(buf_data, payload.binary.data(), payload.binary.size());
      } else {
        napi_get_undefined(env, &argv[3]);
      }
    } else {
      napi_get_undefined(env, &argv[3]);
    }
    napi_value undefined = nullptr;
    napi_get_undefined(env, &undefined);
    napi_value js_result = nullptr;
    if (napi_call_function(env, undefined, dispatch_fn, 4, argv, &js_result) !=
        napi_ok) {
      return false;
    }
    bool dispatched = false;
    napi_get_value_bool(env, js_result, &dispatched);
    if (dispatched && callback) {
      callback(std::nullopt, std::nullopt);
    }
    return dispatched;
  }

  std::optional<std::string> Query(const std::string& key) const override {
    if (invalidated_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    if (key == "debugRouterSessionId") {
      return "null";
    }
    return std::nullopt;
  }

  void Invalidate() override {
    invalidated_.store(true, std::memory_order_release);
  }

 private:
  const base::LynxEntityId view_id_;
  std::atomic<bool> invalidated_{false};
};

tasm::harmony::UIOwner* UnwrapUIOwner(napi_env env, napi_value js_owner) {
  if (!js_owner) return nullptr;
  tasm::harmony::UIOwner* owner = nullptr;
  if (napi_unwrap(env, js_owner, reinterpret_cast<void**>(&owner)) != napi_ok) {
    return nullptr;
  }
  return owner;
}

tasm::harmony::UIBase* FindUIByTestTag(tasm::harmony::UIBase* root,
                                       const std::string& test_tag) {
  if (!root || test_tag.empty()) return nullptr;
  std::deque<tasm::harmony::UIBase*> queue;
  queue.push_back(root);
  while (!queue.empty()) {
    auto* current = queue.front();
    queue.pop_front();
    if (!current) continue;
    if (current->TestTag() == test_tag) {
      return current;
    }
    for (auto* child : current->ChildrenRef()) {
      if (child) queue.push_back(child);
    }
  }
  return nullptr;
}

napi_value BuildElementTreeNode(napi_env env, tasm::harmony::UIBase* ui) {
  napi_value obj = nullptr;
  napi_create_object(env, &obj);
  napi_value id_val = nullptr;
  napi_create_int32(env, ui->Sign(), &id_val);
  napi_set_named_property(env, obj, "id", id_val);

  const auto& test_tag = ui->TestTag();
  napi_value tag_val = nullptr;
  napi_create_string_utf8(env, test_tag.data(), test_tag.size(), &tag_val);
  napi_set_named_property(env, obj, "testTag", tag_val);

  const auto& text = ui->AccessibilityLabel();
  napi_value text_val = nullptr;
  napi_create_string_utf8(env, text.data(), text.size(), &text_val);
  napi_set_named_property(env, obj, "text", text_val);

  const auto& children = ui->ChildrenRef();
  napi_value children_arr = nullptr;
  napi_create_array_with_length(env, children.size(), &children_arr);
  uint32_t idx = 0;
  for (auto* child : children) {
    if (!child) continue;
    napi_set_element(env, children_arr, idx++,
                     BuildElementTreeNode(env, child));
  }
  napi_set_named_property(env, obj, "children", children_arr);
  return obj;
}

void SetDoubleProp(napi_env env, napi_value obj, const char* key, double val) {
  napi_value num = nullptr;
  napi_create_double(env, val, &num);
  napi_set_named_property(env, obj, key, num);
}

napi_value NativeInstall(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

  bool commit = true;
  if (argc >= 1) {
    napi_get_value_bool(env, args[0], &commit);
  }
  const bool can_bind = !commit || (argc >= 2 && IsFunction(env, args[1]) &&
                                    CanBindDispatcher(env));
  const bool ok = can_bind && shell::InstallHarmonyHostScriptRuntime(commit) &&
                  (!commit || BindDispatcher(env, args[1]));
  napi_value result = nullptr;
  napi_get_boolean(env, ok, &result);
  return result;
}

napi_value NativeIsInstalled(napi_env env, napi_callback_info) {
  napi_value result = nullptr;
  napi_get_boolean(
      env, shell::ProcessRuntime::IsInstalled() && IsDispatcherBound(env),
      &result);
  return result;
}

napi_value NativeRegisterView(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc >= 2) {
    int64_t view_id = -1;
    napi_get_value_int64(env, args[0], &view_id);
    std::string url = base::NapiUtil::ConvertToString(env, args[1]);
    if (view_id >= 0) {
      shell::Interceptor::UpdateViewUrl(view_id, url);
      shell::LynxViewRegistry::GetInstance().Register(
          view_id, std::make_shared<HarmonyLynxViewRefProxy>(view_id),
          {{shell::kHostScriptKeyUrl, EncodeJsonString(url)}});
    }
  }
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  return undefined;
}

napi_value NativeUnregisterView(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc >= 1) {
    int64_t view_id = -1;
    napi_get_value_int64(env, args[0], &view_id);
    if (view_id >= 0) {
      shell::Interceptor::ClearViewUrl(view_id);
      shell::LynxViewRegistry::GetInstance().Unregister(view_id);
    }
  }
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  return undefined;
}

napi_value NativeUpdateViewUrl(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc >= 2) {
    int64_t view_id = -1;
    napi_get_value_int64(env, args[0], &view_id);
    std::string url = base::NapiUtil::ConvertToString(env, args[1]);
    if (view_id >= 0) {
      shell::Interceptor::UpdateViewUrl(view_id, url);
      shell::LynxViewRegistry::GetInstance().SetProperty(
          view_id, shell::kHostScriptKeyUrl, EncodeJsonString(url));
    }
  }
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  return undefined;
}

napi_value NativeNotifyView(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  if (argc >= 4) {
    int64_t view_id = -1;
    int32_t code = 0;
    napi_get_value_int64(env, args[0], &view_id);
    std::string event = base::NapiUtil::ConvertToString(env, args[1]);
    napi_get_value_int32(env, args[2], &code);
    std::string message = base::NapiUtil::ConvertToString(env, args[3]);
    if (view_id >= 0) {
      shell::LynxViewRegistry::GetInstance().NotifyLifecycle(
          view_id, std::move(event), code, std::move(message));
    }
  }
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  return undefined;
}

void ReplyLoadScript(napi_env env, napi_value fn, const ScriptResult& result) {
  napi_value arg = nullptr;
  if (result.success) {
    napi_get_null(env, &arg);
  } else {
    const std::string& err =
        result.error.empty() ? std::string("LOAD_SCRIPT_FAILED") : result.error;
    napi_create_string_utf8(env, err.data(), err.size(), &arg);
  }
  napi_value recv = nullptr;
  napi_get_undefined(env, &recv);
  napi_call_function(env, recv, fn, 1, &arg, nullptr);
}

napi_value NativeLoadScript(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  if (argc < 4 || !IsFunction(env, args[3])) {
    return undefined;
  }
  std::string source = base::NapiUtil::ConvertToString(env, args[0]);
  std::string url = base::NapiUtil::ConvertToString(env, args[1]);
  int32_t thread_id = 0;
  napi_get_value_int32(env, args[2], &thread_id);
  auto completion = BindCompletion(env, args[3], ReplyLoadScript);
  if (!completion) return undefined;

  shell::ProcessRuntime::Domain domain;
  if (!ParseDomainArg(thread_id, &domain)) {
    ScriptResult error;
    error.error = shell::kHostScriptErrInvalidDomain;
    completion(std::move(error));
    return undefined;
  }

  if (!shell::CheckStandaloneHostScriptReady(completion)) return undefined;
  shell::LoadHostScriptRuntime(std::move(source), std::move(url),
                               PostToUIThread(std::move(completion)), domain);
  return undefined;
}

void ReplyEvaluate(napi_env env, napi_value fn, const ScriptResult& result) {
  napi_value argv[2] = {nullptr};
  if (result.success) {
    if (result.has_value) {
      napi_create_string_utf8(env, result.value_json.data(),
                              result.value_json.size(), &argv[0]);
    } else {
      napi_get_null(env, &argv[0]);
    }
    napi_get_null(env, &argv[1]);
  } else {
    napi_get_null(env, &argv[0]);
    const std::string& err =
        result.error.empty() ? std::string("EVALUATE_FAILED") : result.error;
    napi_create_string_utf8(env, err.data(), err.size(), &argv[1]);
  }
  napi_value recv = nullptr;
  napi_get_undefined(env, &recv);
  napi_call_function(env, recv, fn, 2, argv, nullptr);
}

napi_value NativeEvaluate(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  if (argc < 4 || !IsFunction(env, args[3])) {
    return undefined;
  }
  std::string source = base::NapiUtil::ConvertToString(env, args[0]);
  std::string url = base::NapiUtil::ConvertToString(env, args[1]);
  int32_t thread_id = 0;
  napi_get_value_int32(env, args[2], &thread_id);
  auto completion = BindCompletion(env, args[3], ReplyEvaluate);
  if (!completion) return undefined;

  shell::ProcessRuntime::Domain domain;
  if (!ParseDomainArg(thread_id, &domain)) {
    ScriptResult error;
    error.error = shell::kHostScriptErrInvalidDomain;
    completion(std::move(error));
    return undefined;
  }

  if (!shell::CheckStandaloneHostScriptReady(completion)) return undefined;
  shell::EvaluateHostScriptRuntime(domain, std::move(source), std::move(url),
                                   PostToUIThread(std::move(completion)));
  return undefined;
}

napi_value NativeGetViewGeometry(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  napi_value null_val = nullptr;
  napi_get_null(env, &null_val);
  if (argc < 1) return null_val;

  auto* owner = UnwrapUIOwner(env, args[0]);
  auto* root = owner ? owner->GetRootUI() : nullptr;
  if (!root) return null_val;

  float screen_rect[4] = {0.f, 0.f, root->width_, root->height_};
  root->GetBoundingClientRect(screen_rect, true);

  napi_value obj = nullptr;
  napi_create_object(env, &obj);
  SetDoubleProp(env, obj, "widthVp", root->width_);
  SetDoubleProp(env, obj, "heightVp", root->height_);
  SetDoubleProp(env, obj, "screenXVp", screen_rect[0]);
  SetDoubleProp(env, obj, "screenYVp", screen_rect[1]);
  return obj;
}

napi_value NativeGetElementByTestTag(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  napi_value null_val = nullptr;
  napi_get_null(env, &null_val);
  if (argc < 2) return null_val;

  auto* owner = UnwrapUIOwner(env, args[0]);
  auto* root = owner ? owner->GetRootUI() : nullptr;
  std::string test_tag = base::NapiUtil::ConvertToString(env, args[1]);
  auto* ui = FindUIByTestTag(root, test_tag);
  if (!ui) return null_val;

  float border_box[4] = {0.f, 0.f, ui->width_, ui->height_};
  ui->GetBoundingClientRect(border_box, false);

  napi_value obj = nullptr;
  napi_create_object(env, &obj);
  napi_value id_val = nullptr;
  napi_create_int32(env, ui->Sign(), &id_val);
  napi_set_named_property(env, obj, "id", id_val);

  const auto& actual_tag = ui->TestTag();
  napi_value tag_val = nullptr;
  napi_create_string_utf8(env, actual_tag.data(), actual_tag.size(), &tag_val);
  napi_set_named_property(env, obj, "testTag", tag_val);

  const auto& text = ui->AccessibilityLabel();
  napi_value text_val = nullptr;
  napi_create_string_utf8(env, text.data(), text.size(), &text_val);
  napi_set_named_property(env, obj, "text", text_val);

  SetDoubleProp(env, obj, "leftVp", border_box[0]);
  SetDoubleProp(env, obj, "topVp", border_box[1]);
  SetDoubleProp(env, obj, "rightVp", border_box[2]);
  SetDoubleProp(env, obj, "bottomVp", border_box[3]);
  SetDoubleProp(env, obj, "borderLeftVp", ui->GetBorderLeftWidth());
  SetDoubleProp(env, obj, "borderTopVp", ui->GetBorderTopWidth());
  SetDoubleProp(env, obj, "borderRightVp", ui->GetBorderRightWidth());
  SetDoubleProp(env, obj, "borderBottomVp", ui->GetBorderBottomWidth());
  SetDoubleProp(env, obj, "widthVp", ui->width_);
  SetDoubleProp(env, obj, "heightVp", ui->height_);
  return obj;
}

napi_value NativeGetElementTree(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value args[1] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  napi_value null_val = nullptr;
  napi_get_null(env, &null_val);
  if (argc < 1) return null_val;

  auto* owner = UnwrapUIOwner(env, args[0]);
  auto* root = owner ? owner->GetRootUI() : nullptr;
  if (!root) return null_val;

  return BuildElementTreeNode(env, root);
}

// Returns whether a UI node matching `test_tag` exists and triggers a
// best-effort `scrollIntoView` on it. Non-scrollable trees still return true
// when the element exists so callers can distinguish missing elements from
// elements that do not have a scrollable ancestor.
napi_value NativeScrollIntoView(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  bool found = false;
  if (argc >= 2) {
    auto* owner = UnwrapUIOwner(env, args[0]);
    auto* root = owner ? owner->GetRootUI() : nullptr;
    std::string test_tag = base::NapiUtil::ConvertToString(env, args[1]);
    auto* ui = FindUIByTestTag(root, test_tag);
    if (ui) {
      found = true;
      auto options = lepus::Dictionary::Create();
      options->SetValue("behavior", std::string("auto"));
      options->SetValue("block", std::string("center"));
      options->SetValue("inline", std::string("center"));
      auto params = lepus::Dictionary::Create();
      params->SetValue("scrollIntoViewOptions", lepus::Value(options));
      ui->InvokeMethod("scrollIntoView", lepus::Value(params),
                       [](int32_t, const lepus::Value&) {});
    }
  }
  napi_value result = nullptr;
  napi_get_boolean(env, found, &result);
  return result;
}

napi_value NativeEmulateTouch(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4] = {nullptr};
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  bool dispatched = false;
  if (argc >= 4 && args[0]) {
    napi_value js_renderer = nullptr;
    if (napi_get_named_property(env, args[0], "renderer", &js_renderer) ==
            napi_ok &&
        js_renderer) {
      LynxTemplateRenderer* renderer = nullptr;
      if (napi_unwrap(env, js_renderer, reinterpret_cast<void**>(&renderer)) ==
              napi_ok &&
          renderer) {
        std::string event_type = base::NapiUtil::ConvertToString(env, args[1]);
        double x_px = 0.0;
        double y_px = 0.0;
        napi_get_value_double(env, args[2], &x_px);
        napi_get_value_double(env, args[3], &y_px);
        devtool::LynxDevToolProxy* proxy = renderer;
        if (proxy->GetActualScreenshotMode() == "fullscreen") {
          const auto rect = proxy->GetRectToWindow();
          if (rect.size() >= 2) {
            x_px += rect[0];
            y_px += rect[1];
          }
        }
        // HSR and GetRectToWindow use physical pixels. DevTool takes vp and
        // applies the display density when injecting the touch.
        const double density = proxy->GetScreenScaleFactor();
        proxy->EmulateTouch(event_type,
                            static_cast<int>(std::llround(x_px / density)),
                            static_cast<int>(std::llround(y_px / density)),
                            "left", 0.f, 0.f, 0, 1);
        dispatched = true;
      }
    }
  }
  napi_value result = nullptr;
  napi_get_boolean(env, dispatched, &result);
  return result;
}

}  // namespace

napi_value InitLynxHostScriptHarmony(napi_env env, napi_value exports) {
  napi_property_descriptor properties[] = {
      {"nativeInstall", nullptr, NativeInstall, nullptr, nullptr, nullptr,
       napi_default, nullptr},
      {"nativeIsInstalled", nullptr, NativeIsInstalled, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeRegisterView", nullptr, NativeRegisterView, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeUnregisterView", nullptr, NativeUnregisterView, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeUpdateViewUrl", nullptr, NativeUpdateViewUrl, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeNotifyView", nullptr, NativeNotifyView, nullptr, nullptr, nullptr,
       napi_default, nullptr},
      {"nativeLoadScript", nullptr, NativeLoadScript, nullptr, nullptr, nullptr,
       napi_default, nullptr},
      {"nativeEvaluate", nullptr, NativeEvaluate, nullptr, nullptr, nullptr,
       napi_default, nullptr},
      {"nativeGetViewGeometry", nullptr, NativeGetViewGeometry, nullptr,
       nullptr, nullptr, napi_default, nullptr},
      {"nativeGetElementByTestTag", nullptr, NativeGetElementByTestTag, nullptr,
       nullptr, nullptr, napi_default, nullptr},
      {"nativeGetElementTree", nullptr, NativeGetElementTree, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeScrollIntoView", nullptr, NativeScrollIntoView, nullptr, nullptr,
       nullptr, napi_default, nullptr},
      {"nativeEmulateTouch", nullptr, NativeEmulateTouch, nullptr, nullptr,
       nullptr, napi_default, nullptr},
  };
  napi_define_properties(
      env, exports, sizeof(properties) / sizeof(properties[0]), properties);
  return exports;
}

}  // namespace harmony
}  // namespace lynx
