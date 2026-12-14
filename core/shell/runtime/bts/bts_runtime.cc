// Copyright 2017 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/shell/runtime/bts/bts_runtime.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

#include "base/include/debug/lynx_assert.h"
#include "base/include/fml/make_copyable.h"
#include "base/include/fml/message_loop.h"
#include "base/include/log/logging.h"
#include "base/include/timer/time_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/public/jsb/extension_module_factory.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/tasm/i18n/i18n.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/common/bindings/event/context_proxy.h"
#include "core/runtime/js/js_executor.h"
#include "core/runtime/js/js_realm_manager.h"
#include "core/runtime/js/lynx_api_handler.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/js/template_delegate.h"
#include "core/runtime/js/utils.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/runtime/trace/runtime_trace_event_def.h"
#include "core/services/long_task_timing/long_task_monitor.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/shared_data/lynx_white_board.h"
#include "core/template_bundle/template_codec/ttml_constant.h"
#include "core/value_wrapper/value_impl_piper.h"

#if ENABLE_NAPI_BINDING
#include "core/runtime/common/napi/napi_environment.h"
#include "core/runtime/js/napi/napi_loader_js.h"
#endif
#include "core/runtime/js/bindings/modules/module_delegate.h"
#include "core/services/recorder/record.h"

#ifdef USE_PRIMJS_NAPI
#include "third_party/napi/include/primjs_napi_defines.h"
#endif

// BINARY_KEEP_SOURCE_FILE
namespace lynx {
namespace shell {

void SetRuntimeFlags(uint32_t& flags, bool enable, LynxRuntimeFlags flag) {
  if (enable) {
    flags |= flag;
  } else {
    flags &= ~flag;
  }
}

uint32_t CalcRuntimeFlags(bool force_reload_core_js, bool use_quickjs_engine,
                          bool pending_js_task, bool enable_user_bytecode,
                          bool enable_new_share_group,
                          bool* enable_js_group_thread,
                          bool* pending_core_js_load) {
  uint32_t flags = LynxRuntimeFlags::INIT;
  SetRuntimeFlags(flags, force_reload_core_js,
                  LynxRuntimeFlags::FORCE_RELOAD_CORE_JS);
  SetRuntimeFlags(flags, use_quickjs_engine,
                  LynxRuntimeFlags::FORCE_USE_LIGHT_WEIGHT_JS_ENGINE);
  SetRuntimeFlags(flags, pending_js_task, LynxRuntimeFlags::PENDING_JS_TASK);
  SetRuntimeFlags(flags, enable_user_bytecode,
                  LynxRuntimeFlags::ENABLE_USER_BYTECODE);
  SetRuntimeFlags(flags, enable_new_share_group,
                  LynxRuntimeFlags::ENABLE_NEW_SHARE_GROUP);
  if (enable_js_group_thread != nullptr) {
    SetRuntimeFlags(flags, *enable_js_group_thread,
                    LynxRuntimeFlags::ENABLE_JS_GROUP_THREAD);
  }
  if (pending_core_js_load != nullptr) {
    SetRuntimeFlags(flags, *pending_core_js_load,
                    LynxRuntimeFlags::PENDING_CORE_JS_LOAD);
  }
  return flags;
}

namespace {

constexpr uint32_t LynxRuntimeFlagsMask = 0xFFFFFFFF;

class JSRuntimeDelegateImpl : public runtime::js::JSRuntimeDelegate {
 public:
  explicit JSRuntimeDelegateImpl(BTSRuntime* runtime) : runtime_(runtime) {}
  ~JSRuntimeDelegateImpl() override = default;

  std::shared_ptr<runtime::js::Buffer> GetBytecode(
      const std::string& url) override {
    auto* delegate = runtime_->GetDelegate();
    return delegate ? delegate->LoadBytecode(url) : nullptr;
  }

  void OnJSIException(const runtime::js::JSIException& exception) override {
    if (is_handling_exception_) {
      return;
    }
    is_handling_exception_ = true;
    if (!destroyed_) {
      runtime_->OnJSIException(exception);
    }
    is_handling_exception_ = false;
  }

#if ENABLE_TRACE_PERFETTO
  void OnTimeoutException(
      std::string message,
      std::unordered_map<std::string, std::string> info) override {
    constexpr uint64_t kTimeoutErrorReportIntervalMs = 3 * 60 * 1000;
    const uint64_t now_ms = base::CurrentSystemTimeMilliseconds();
    if (last_timeout_error_report_ms_ != 0 &&
        now_ms - last_timeout_error_report_ms_ <
            kTimeoutErrorReportIntervalMs) {
      return;
    }
    last_timeout_error_report_ms_ = now_ms;

    base::LynxError error(error::E_BTS_RUNTIME_ERROR_EXECUTE_TIMEOUT_ERROR,
                          std::move(message), "", base::LynxErrorLevel::Warn);
    for (auto& it : info) {
      error.AddContextInfo(it.first, it.second);
    }
    runtime_->OnErrorOccurred(std::move(error));
  }
#endif

  void Destroy() override { destroyed_ = true; }

 private:
  bool destroyed_ = false;
  bool is_handling_exception_ = false;
#if ENABLE_TRACE_PERFETTO
  uint64_t last_timeout_error_report_ms_ = 0;
#endif

  BTSRuntime* const runtime_;
};

}  // namespace

thread_local std::string* BTSRuntime::js_core_source_ = nullptr;

BTSRuntime::BTSRuntime(const std::string& group_id,
                       const base::LogContext& initial_context,
                       int32_t instance_id,
                       std::unique_ptr<runtime::TemplateDelegate> delegate,
                       const std::string& bytecode_source_url,
                       uint32_t runtime_flags,
                       const tasm::PageOptions& page_options)
    : log_context_(initial_context),
      group_id_(group_id),
      instance_id_(instance_id),
      delegate_(std::move(delegate)),
      bytecode_source_url_(bytecode_source_url),
      runtime_flags_(runtime_flags & LynxRuntimeFlagsMask),
      lifecycle_observer_(
          std::make_unique<runtime::RuntimeLifecycleObserverImpl>()),
      page_options_(page_options) {
  delegate_->SetLogContext(log_context_);
  cached_tasks_.reserve(8);
#if OS_IOS
  is_running_foreground_ = std::make_shared<bool>(false);
#endif
}

BTSRuntime::~BTSRuntime() { Destroy(); }

void BTSRuntime::SetLogContext(const base::LogContext& context) {
  log_context_ = context;
  delegate_->SetLogContext(context);
  if (js_executor_) {
    js_executor_->SetLogContext(context);
  }
}

void BTSRuntime::SetMonitoringGroupLabel(std::string monitoring_group_label) {
  monitoring_group_label_ = std::move(monitoring_group_label);
}

void BTSRuntime::Init(
    const std::shared_ptr<lynx::pub::LynxNativeModuleManager>&
        native_module_manager,
    const std::shared_ptr<runtime::js::InspectorRuntimeObserverNG>&
        runtime_observer,
    std::vector<std::string> preload_js_paths) {
  LOGI(log_context_ << " Init LynxRuntime group_id:" << group_id_
                    << " this:" << this);

  tasm::TimingCollector::Scope<runtime::TemplateDelegate> scope(
      delegate_.get());
  lifecycle_observer_->OnRuntimeInit(GetRuntimeId());
  // Create JSI ModuleManager
  std::shared_ptr<lynx::runtime::js::LynxModuleManager> module_manager;
  if (native_module_manager->Type() ==
      pub::LynxNativeModuleManager::ManagerType::NATIVE) {
    module_manager = std::make_shared<lynx::runtime::js::LynxModuleManager>(
        std::move(*native_module_manager));
    module_manager->initBindingPtr(module_manager, module_manager->delegate_);
  } else if (native_module_manager->Type() ==
             pub::LynxNativeModuleManager::ManagerType::JSI) {
    module_manager = std::static_pointer_cast<runtime::js::LynxModuleManager>(
        native_module_manager);
  } else {
    delegate_->OnErrorOccurred(
        base::LynxError(error::E_BTS_RUNTIME_ERROR,
                        "NativeModule: module manager type is not supported"));
  }
  if (module_manager && cached_native_factories_.size() > 0) {
    for (auto&& module : cached_native_factories_) {
      module_manager->SetModuleFactory(std::move(module));
    }
    cached_native_factories_.clear();
  }
  runtime_delegate_ = std::make_shared<JSRuntimeDelegateImpl>(this);
  js_executor_ = std::make_unique<lynx::runtime::js::JSExecutor>(
      group_id_, module_manager, runtime_observer,
      runtime_flags_ & LynxRuntimeFlags::FORCE_USE_LIGHT_WEIGHT_JS_ENGINE);
  js_executor_->SetLogContext(log_context_);

  InitExecutor(!(runtime_flags_ & LynxRuntimeFlags::PENDING_CORE_JS_LOAD),
               std::move(preload_js_paths));
  LOGI(log_context_ << " js_runtime_type:"
                    << static_cast<int32_t>(js_executor_->getJSRuntimeType())
                    << " this:" << this);

#if ENABLE_NAPI_BINDING
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY_VITALS, PREPARE_NAPI_ENV);
  PrepareNapiEnvironment();
  PrepareRestrictedNapiEnvironment();
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY_VITALS);
#endif

  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, CREATE_AND_LOAD_APP);
  app_ = js_executor_->createNativeAppInstance(
      GetRuntimeId(), delegate_.get(), runtime_delegate_,
      std::make_unique<runtime::LynxApiHandler>(), page_options_);
  app_->SetRecordId(record_id_);
  if (paused_) {
    app_->Pause();
  }
  LOGI(log_context_ << " LynxRuntime:" << this << " create APP " << app_.get());
  AddEventListeners();

  if ((runtime_flags_ & LynxRuntimeFlags::PENDING_CORE_JS_LOAD) == 0) {
    UpdateState(State::kJsCoreLoaded);
  }
}

void BTSRuntime::InitExecutor(bool is_full_runtime,
                              std::vector<std::string> preload_js_paths) {
  tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadCoreStart);
  TRACE_EVENT_BEGIN(LYNX_TRACE_CATEGORY_VITALS, LYNX_JS_LOAD_CORE);
  auto preload_js_sources_getter =
      [&, preload_js_paths = std::move(preload_js_paths), is_full_runtime]()
      -> std::vector<
          std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>> {
    std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>
        preload_js_sources;
    TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
                BTS_RUNTIME_PRELOAD_JS_SOURCES_GETTER, "is_full_runtime",
                is_full_runtime);
    if (is_full_runtime) {
      ReadCoreJS(preload_js_sources);
    }
    ReadPreloadJSSource(std::move(preload_js_paths), preload_js_sources);
    return preload_js_sources;
  };
  runtime::js::JSRuntimeExternalParams create_params{};
  create_params.runtime_id = GetRuntimeId();
  create_params.group_id = group_id_;
  create_params.monitoring_group_label = std::move(monitoring_group_label_);
#if ENABLE_TRACE_PERFETTO
  create_params.enable_js_call_timeout_guard =
      tasm::LynxEnv::GetInstance().IsLynxDebugEnabled();
  create_params.js_call_timeout_ms = 20000;
#endif
  create_params.enable_user_bytecode =
      (runtime_flags_ & LynxRuntimeFlags::ENABLE_USER_BYTECODE);
  create_params.enable_new_share_group =
      (runtime_flags_ & LynxRuntimeFlags::ENABLE_NEW_SHARE_GROUP);
  create_params.bytecode_source_url = bytecode_source_url_;
  create_params.delegate = runtime_delegate_;

  // FIXME(wangboyong):invoke before decode...in fact in 1.4
  // here NeedGlobalConsole always return true...
  // bool need_console = delegate_->NeedGlobalConsole();
  js_executor_->loadPreJSBundle(std::move(preload_js_sources_getter), true,
                                create_params, page_options_);
  js_executor_->SetObserver(delegate_.get());
  TRACE_EVENT_END(LYNX_TRACE_CATEGORY_VITALS);
  tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadCoreEnd);
}

void BTSRuntime::TransitionToFullRuntime() {
  if ((runtime_flags_ & LynxRuntimeFlags::PENDING_CORE_JS_LOAD) == 0) {
    return;
  }
  runtime_flags_ &= ~LynxRuntimeFlags::PENDING_CORE_JS_LOAD;
  auto* rt = GetJSRuntimeWeak().Lock();
  if (!rt) {
    return;
  }
  std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>
      preload_js_sources;
  ReadCoreJS(preload_js_sources);
  if (!runtime::JSRealmManager::IsSingleJSContext(group_id_)) {
    auto* realm = runtime::JSRealmManager::Instance()->GetSharedRealm(
        group_id_, runtime_flags_ & LynxRuntimeFlags::ENABLE_NEW_SHARE_GROUP);
    if (realm != nullptr) {
      realm->EnsureCoreJSLoaded(*rt, preload_js_sources);
    }
  } else {
    // load the lynx_core.js (single context has no shared realm entry)
    runtime::js::EvaluatePreloadSources(*rt, preload_js_sources);
  }
  UpdateState(State::kJsCoreLoaded);
}

void BTSRuntime::SetJsBundleHolder(
    const std::weak_ptr<runtime::js::JsBundleHolder>& weak_js_bundle_holder) {
  if (app_) {
    app_->SetJsBundleHolder(weak_js_bundle_holder);
  }
}

void BTSRuntime::ReadPreloadJSSource(
    std::vector<std::string> preload_js_paths,
    std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>&
        ret) {
  for (auto&& path : preload_js_paths) {
    std::string res = delegate_->LoadJSSource(path);
    if (res.length() > 0) {
      RECORD(PreloadScript, GetLogContext(), path, res, record_id_);
      ret.emplace_back(
          std::move(path),
          std::make_shared<runtime::js::StringBuffer>(std::move(res)));
    }
  }
}

void BTSRuntime::ReadCoreJS(
    std::vector<std::pair<std::string, std::shared_ptr<runtime::js::Buffer>>>&
        ret) {
  if (!js_core_source_ || js_core_source_->length() <= 0 ||
      (runtime_flags_ & LynxRuntimeFlags::FORCE_RELOAD_CORE_JS)) {
    delete js_core_source_;
    static constexpr const char* core_js_name = "assets://lynx_core.js";
    js_core_source_ = new std::string(delegate_->LoadJSSource(core_js_name));
    if (js_core_source_->empty()) {
      LOGE(log_context_ << "Empty core script: " << core_js_name);
      return;
    }
    delegate_->OnCoreJSUpdated(*js_core_source_);
  }
  ret.emplace_back(
      runtime::kLynxCoreJSName,
      std::make_shared<runtime::js::StringRefBuffer>(*js_core_source_));
}

void BTSRuntime::UpdateState(State state) {
  state_ = state;
  switch (state_) {
    case State::kJsCoreLoaded: {
      OnJsCoreLoaded();
      break;
    }
    case State::kSsrRuntimeReady: {
      OnSsrRuntimeReady();
      break;
    }
    case State::kRuntimeReady: {
      TRACE_EVENT_INSTANT(LYNX_TRACE_CATEGORY_VITALS, TIME_TO_INTERACTIVE);
      OnRuntimeReady();
      break;
    }
    default: {
      // TODO
      LOGE(log_context_ << " unknown runtime state.");
      break;
    }
  }
}

#if ENABLE_NAPI_BINDING
void BTSRuntime::PrepareNapiEnvironment() {
  napi_environment_ = std::make_unique<runtime::js::NapiEnvironment>(
      std::make_unique<runtime::js::NapiLoaderJS>(
          std::to_string(GetRuntimeId()),
          [this](Napi::Env env, Napi::Object& lynx) {
            this->NotifyRuntimeReady(
                static_cast<void*>(static_cast<napi_env>(env)),
                static_cast<void*>(static_cast<napi_value>(lynx)));
          }));
  auto runtime = GetJSRuntimeWeak();
  auto* raw_runtime = runtime.Lock();
  auto delegate_observer = std::make_shared<runtime::js::DelegateObserver>(
      fml::MessageLoop::GetCurrent().GetTaskRunner());
  auto proxy = raw_runtime == nullptr
                   ? nullptr
                   : runtime::js::NapiRuntimeProxy::Create(
                         *raw_runtime, std::move(delegate_observer));
  if (proxy) {
    proxy->SetJSRuntime(std::move(runtime));
    LOGI(log_context_ << " napi attaching with proxy: " << proxy.get());
    napi_environment_->SetRuntimeProxy(std::move(proxy));
    napi_environment_->Attach();
  }
  RegisterNapiModules();
}

// What is a restricted napi environment?
// A restricted napi environment refers to a NAPI environment where some
// interfaces are not allowed to be called (e.g., napi_run_script,
// napi_get_global). The purpose of this is to prevent users from
// inappropriately using these interfaces in their custom modules, which could
// lead to instability in the Lynx script runtime (especially in the case of
// multiple pages sharing a js context). These disabled APIs are not essential
// for users to implement custom modules. Therefore, users can still provide
// complete native capabilities to JS in their custom modules.
void BTSRuntime::PrepareRestrictedNapiEnvironment() {
  // Create a restricted environment with an dummy delegate.
  napi_restricted_environment_ = std::make_unique<runtime::js::NapiEnvironment>(
      std::make_unique<runtime::js::NapiEnvironment::Delegate>());
  auto runtime = GetJSRuntimeWeak();
  auto* raw_runtime = runtime.Lock();
  auto delegate_observer = std::make_shared<runtime::js::DelegateObserver>(
      fml::MessageLoop::GetCurrent().GetTaskRunner());
  std::unique_ptr<runtime::js::RestrictedNapiRuntimeProxyDecorator> proxy;
  if (raw_runtime != nullptr) {
    auto base_proxy = runtime::js::NapiRuntimeProxy::Create(
        *raw_runtime, std::move(delegate_observer));
    if (base_proxy) {
      base_proxy->SetJSRuntime(std::move(runtime));
      proxy =
          std::make_unique<runtime::js::RestrictedNapiRuntimeProxyDecorator>(
              std::move(base_proxy));
    }
  }
  LOGI(log_context_ << " napi attaching with restricted proxy: "
                    << proxy.get());
  if (proxy != nullptr) {
    napi_restricted_environment_->SetRuntimeProxy(std::move(proxy));
    napi_restricted_environment_->Attach();
  }
}

void BTSRuntime::RegisterNapiModules() {
  LOGI(log_context_ << " napi registering module");
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS,
              RUNTIME_LIFECYCLE_OBSERVER_RUNTIME_ATTACH);
  napi_env env = static_cast<napi_env>(napi_environment_->proxy()->Env());
  auto* js_runtime = GetJSRuntimeWeak().Lock();
  const char* runtime_type =
      js_runtime ? lynx::runtime::js::JSRuntimeTypeToString(js_runtime->type())
                 : "";
  lifecycle_observer_->OnRuntimeAttach(static_cast<void*>(env), runtime_type);
  auto& factory = js_executor_->GetModuleManager()->GetExtensionModuleFactory();
  if (factory) {
    factory->OnRuntimeAttach(static_cast<void*>(env),
                             delegate_->GetVSyncObserver());
  }
}

void BTSRuntime::NotifyRuntimeReady(void* env, void* lynx) {
  auto& factory = js_executor_->GetModuleManager()->GetExtensionModuleFactory();
  if (factory) {
    factory->OnRuntimeReady(env, lynx, template_url_);
  }
}

#endif

void BTSRuntime::Call(base::closure func) { QueueOrExecTask(std::move(func)); }

void BTSRuntime::TryLoadSsrScript(const std::string& ssr_script) {
  if (ssr_script.empty() &&
      (state_ != State::kJsCoreLoaded && state_ != State::kNotStarted &&
       state_ != State::kSsrRuntimeReady)) {
    return;
  }
  auto task = [this, ssr_script = std::move(ssr_script)]() {
    app_->SetupSsrJsEnv();
    app_->LoadSsrScript(ssr_script);
    UpdateState(State::kSsrRuntimeReady);
  };
  if (state_ == State::kSsrRuntimeReady || state_ == State::kJsCoreLoaded) {
    task();
  } else if (state_ == State::kNotStarted) {
    js_core_state_tasks_.emplace_back(std::move(task));
  }
}

void BTSRuntime::OnSsrRuntimeReady() {
  if (state_ != State::kSsrRuntimeReady) {
    return;
  }
  LOGI(log_context_ << " lynx ssr runtime ready");
  for (const auto& task : ssr_global_event_cached_tasks_) {
    task();
  }
  ssr_global_event_cached_tasks_.clear();
}

void BTSRuntime::CallJSFunction(const std::string& module_id,
                                const std::string& method_id,
                                const lepus::Value& arguments) {
  LynxFatal(arguments.IsArrayOrJSArray(), error::E_BTS_RUNTIME_ERROR,
            "the arguments should be array when CallJSFunction!");
  QueueOrExecTask([this, module_id, method_id, arguments]() {
    auto* js_runtime = GetJSRuntimeWeak().Lock();
    if (!js_runtime) {
      LOGE(log_context_ << " js_runtime is nullptr!");
      return;
    }
    runtime::js::Scope scope(*js_runtime);
    auto array =
        runtime::js::arrayFromLepus(*js_runtime, *(arguments.Array().get()));
    if (!array) {
      js_runtime->reportJSIException(
          BUILD_JSI_NATIVE_EXCEPTION("CallJSFunction fail! Reason: Transfer "
                                     "lepus value to js value fail."));
      return;
    }
    CallFunction(module_id, method_id, *array);
  });
}

void BTSRuntime::CallJSCallback(
    const std::shared_ptr<runtime::js::ModuleCallback>& callback,
    int64_t id_to_delete) {
  uint64_t callback_thread_switch_end = base::CurrentSystemTimeMilliseconds();
  if (id_to_delete != runtime::js::ModuleCallback::kInvalidCallbackId) {
    callbacks_.erase(id_to_delete);
  }

  if (callback == nullptr) {
    return;
  }

  auto iterator = callbacks_.find(callback->callback_id());
  if (iterator == callbacks_.end()) {
    if (callback->timing_collector_ != nullptr) {
      callback->timing_collector_->OnErrorOccurred(
          runtime::js::NativeModuleStatusCode::FAILURE);
    }
    return;
  }
  uint64_t callback_call_start_time = base::CurrentSystemTimeMilliseconds();
  js_executor_->invokeCallback(callback, &iterator->second);
  if (callback->interception_pending) return;
  callback->ReportLynxErrors(delegate_.get());
  LOGV(log_context_
       << " LynxModule, LynxRuntime::CallJSCallback did invoke callback, id: "
       << callback->callback_id());
  callbacks_.erase(iterator);

  if (callback->timing_collector_ != nullptr) {
    callback->timing_collector_->EndCallCallback(callback_thread_switch_end,
                                                 callback_call_start_time);
  }
}

int64_t BTSRuntime::RegisterJSCallbackFunction(runtime::js::Function func) {
  int64_t index = ++callback_id_index_;
  callbacks_.emplace(index, std::move(func));
  return index;
}

void BTSRuntime::CallJSApiCallback(runtime::js::ApiCallBack callback) {
  if (state_ == State::kDestroying) {
    return;
  }
  if (!callback.IsValid()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_CALL_JS_API_CALLBACK,
              [&](lynx::perfetto::EventContext ctx) {
                auto* debug = ctx.event()->add_debug_annotations();
                debug->set_name(CALLBACK_ID);
                debug->set_string_value(std::to_string(callback.id()));
                ctx.event()->add_terminating_flow_ids(callback.trace_flow_id());
              });
  app_->InvokeApiCallBack(std::move(callback));
}

void BTSRuntime::CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                            const lepus::Value& value,
                                            bool persist) {
  if (state_ == State::kDestroying) {
    return;
  }
  if (!callback.IsValid()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_CALL_JS_API_CALLBACK_WITH_VALUE,
              [&](lynx::perfetto::EventContext ctx) {
                auto* debug = ctx.event()->add_debug_annotations();
                debug->set_name(CALLBACK_ID);
                debug->set_string_value(std::to_string(callback.id()));
                ctx.event()->add_terminating_flow_ids(callback.trace_flow_id());
              });
  app_->InvokeApiCallBackWithValue(std::move(callback), value, persist);
}

void BTSRuntime::CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                            runtime::js::Value value) {
  if (state_ == State::kDestroying) {
    return;
  }
  if (!callback.IsValid()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_CALL_JS_API_CALLBACK_WITH_VALUE,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations(
                    CALLBACK_ID, std::to_string(callback.id()));
                ctx.event()->add_terminating_flow_ids(callback.trace_flow_id());
              });
  app_->InvokeApiCallBackWithValue(std::move(callback), std::move(value));
}

void BTSRuntime::EraseJSApiCallback(runtime::js::ApiCallBack callback) {
  if (state_ == State::kDestroying) {
    return;
  }

  if (!callback.IsValid()) {
    return;
  }

  app_->EraseApiCallBack(std::move(callback));
}

void BTSRuntime::CallIntersectionObserver(int32_t observer_id,
                                          int32_t callback_id,
                                          runtime::js::Value data) {
  QueueOrExecTask(
      [this, observer_id, callback_id, data = std::move(data)]() mutable {
        app_->OnIntersectionObserverEvent(observer_id, callback_id,
                                          std::move(data));
      });
}

void BTSRuntime::CallFunction(const std::string& module_id,
                              const std::string& method_id,
                              const runtime::js::Array& arguments) {
  if (state_ == State::kDestroying) {
    return;
  }
  auto* js_runtime = GetJSRuntimeWeak().Lock();
  if (!js_runtime) {
    LOGW(log_context_ << " js_runtime is nullptr!");
    return;
  }
  RECORD_OPTIONAL(module_id == "GlobalEventEmitter", GlobalEvent,
                  GetLogContext(), module_id, method_id, arguments, js_runtime,
                  record_id_);
  // GlobalEventEmitter.emit already receives the JSModule argument shape
  // [name, params]. Snapshot it for CoreContext without replacing the original
  // JS call, since standalone runtimes do not have a CoreContext target.
  std::optional<lepus_value> lepus_arguments;
  if (module_id == "GlobalEventEmitter" && method_id == "emit") {
    lepus_arguments = app_->ParseJSValueToLepusValue(
        runtime::js::Value(*js_runtime, arguments), PAGE_GROUP_ID);
  }
  app_->CallFunction(module_id, method_id, arguments);
  if (lepus_arguments) {
    const auto& event_args = lepus_arguments->Array();
    app_->RecordGlobalEvent(event_args->get(0).StdString(), event_args->get(1));
    auto core_context_event = fml::MakeRefCounted<runtime::MessageEvent>(
        runtime::kMessageEventTypeGlobalEvent,
        runtime::ContextProxy::Type::kNative,
        runtime::ContextProxy::Type::kCoreContext,
        std::make_unique<pub::ValueImplLepus>(std::move(*lepus_arguments)));
    delegate_->DispatchMessageEvent(std::move(core_context_event));
  }
}

void BTSRuntime::FlushJSBTiming(runtime::js::NativeModuleInfo timing) {
  delegate_->FlushJSBTiming(std::move(timing));
}

void BTSRuntime::ProcessGlobalEventForSsr(const std::string& name,
                                          const lepus::Value& info) {
  auto infoArray = lepus::CArray::Create();
  infoArray->emplace_back(lepus::Value::ShallowCopy(info));
  SendSsrGlobalEvent(name, lepus::Value(std::move(infoArray)));

  if (info.IsTable()) {
    BASE_STATIC_STRING_DECL(kFromSSRCache, "from_ssr_cache");
    info.Table()->SetValue(kFromSSRCache, true);
  }
}

void BTSRuntime::SendSsrGlobalEvent(const std::string& name,
                                    const lepus::Value& info) {
  if (name.length() <= 0 || state_ == State::kDestroying ||
      state_ == State::kRuntimeReady) {
    return;
  }

  if (state_ == State::kSsrRuntimeReady) {
    app_->SendSsrGlobalEvent(name, info);
  } else {
    ssr_global_event_cached_tasks_.emplace_back(
        [this, name, info] { app_->SendSsrGlobalEvent(name, info); });
  }
}

void BTSRuntime::OnJSSourcePrepared(
    tasm::TasmRuntimeBundle bundle, const lepus::Value& global_props,
    const std::string& page_name, tasm::PackageInstanceDSL dsl,
    tasm::PackageInstanceBundleModuleMode bundle_module_mode,
    const std::string& url,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    uint64_t trace_flow_id) {
  if (js_app_load_state_ != JsAppLoadState::kLoadedByParallelEval) {
    init_global_props_ = global_props;
  }
  if (state_ != State::kJsCoreLoaded && state_ != State::kNotStarted &&
      state_ != State::kSsrRuntimeReady) {
    return;
  }
  auto task = [this, bundle = std::move(bundle), dsl, bundle_module_mode, url,
               pipeline_options, trace_flow_id]() mutable {
    tasm::timing::LongTaskMonitor::Scope long_task_scope(
        page_options_, tasm::timing::kLoadJSTask, url);
    tasm::TimingCollector::Scope<runtime::TemplateDelegate> scope(
        delegate_.get(), pipeline_options);
    LOGI(log_context_ << " lynx runtime loadApp");
    template_url_ = url;
    // TODO(huzhanbo): This is needed by Lynx Network now, will be removed
    // after we fully switch to it.
    js_executor_->SetUrl(url);

    tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadBackgroundStart);
    // We should set enable_circular_data_check flag to js runtime ahead of load
    // app_service.js, so we can check all js data updated if necessary.
    auto* js_runtime = GetJSRuntimeWeak().Lock();
    if (js_runtime) {
      // If devtool is enabled, enable circular data check always.
      bool enable_circular_data_check =
          (bundle.enable_circular_data_check ||
           tasm::LynxEnv::GetInstance().IsDevToolEnabled() ||
           page_options_.GetDebuggable());
      js_runtime->SetCircularDataCheckFlag(enable_circular_data_check);
      LOGI(log_context_ << " [LynxRuntime] circular data check flag: "
                        << enable_circular_data_check);
      // set enable_js_binding_api_throw_exception
      js_runtime->SetEnableJsBindingApiThrowException(
          bundle.enable_js_binding_api_throw_exception);

      if (js_executor_->GetRuntimeObserver() != nullptr) {
        js_runtime->SetSourceUrlPrefix(
            js_executor_->GetRuntimeObserver()->GetTag());
      }
    }
    // bind icu for js env
    if (bundle.enable_bind_icu) {
#if ENABLE_NAPI_BINDING
      if (runtime::JSRealmManager::IsSingleJSContext(group_id_)) {
        Napi::Env env = napi_environment_->proxy()->Env();
        tasm::I18n::Bind(
            reinterpret_cast<intptr_t>(static_cast<napi_env>(env)));
      } else {
        if (tasm::LynxEnv::GetInstance().GetBoolEnv(
                tasm::LynxEnv::Key::ENABLE_SHARE_CONTEXT_ICU, false)) {
          auto* realm = runtime::JSRealmManager::Instance()->GetSharedRealm(
              group_id_,
              runtime_flags_ & LynxRuntimeFlags::ENABLE_NEW_SHARE_GROUP);
          if (realm) {
            auto napi_environment = realm->GetNapiEnvironment();
            if (napi_environment) {
              LOGI(log_context_ << " register icu on shared context.");
              tasm::I18n::Bind(reinterpret_cast<intptr_t>(
                  static_cast<napi_env>(napi_environment->proxy()->Env())));
            }
          }
        } else {
          delegate_->OnErrorOccurred(base::LynxError(
              error::E_BTS_RUNTIME_ERROR,
              "enable_bind_icu is not supported in shared context env"));
        }
      }
#endif
    }
    if (js_app_load_state_ == JsAppLoadState::kNotLoaded) {
      app_->LoadApp(std::move(bundle), init_global_props_, dsl,
                    bundle_module_mode, url, trace_flow_id);
      js_app_load_state_ = JsAppLoadState::kLoadedByJsPrepare;
    }
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadBackgroundEnd);

    UpdateState(State::kRuntimeReady);
  };
  if (state_ == State::kSsrRuntimeReady || state_ == State::kJsCoreLoaded) {
    task();
  } else if (state_ == State::kNotStarted) {
    js_core_state_tasks_.emplace_back(std::move(task));
  }
}

void BTSRuntime::Destroy() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, BTS_RUNTIME_DESTROY, INSTANCE_ID,
              instance_id_);

  if (state_ == State::kNotStarted || state_ == State::kDestroying) {
    return;
  }

  LOGI(log_context_ << " LynxRuntime::Destroy this:" << this);
  state_ = State::kDestroying;

  // Firstly, clear all JSB callbacks that registered before destroy.
  callbacks_.clear();
  cached_tasks_.clear();
  ssr_global_event_cached_tasks_.clear();

  // Destroy app when js_executor_ exists and its runtime is valid, as well as
  // the app_ object exists. These procedures remains the same for Lynx stand
  // alone mode, as the js_executor_ and its runtime must be valid to destroy
  // the app_ object. But in shared context mode, we must check the validity of
  // the JSRuntime in case it is release by its shell owner or other Lynx
  // instance.
  auto* js_runtime = GetJSRuntimeWeak().Lock();
  if (js_runtime && js_runtime->Valid()) {
    auto native_context_proxy =
        app_->GetOrCreateContextProxyImpl(runtime::ContextProxy::Type::kNative);
    if (native_context_proxy != nullptr &&
        native_context_proxy->HasEventListener(
            runtime::kMessageEventTypeDestroyLifetime)) {
      auto jsContextEvent = fml::MakeRefCounted<runtime::MessageEvent>(
          runtime::kMessageEventTypeDestroyLifetime,
          runtime::ContextProxy::Type::kNative,
          runtime::ContextProxy::Type::kJSContext,
          std::make_unique<pub::ValueImplPiper>(
              *js_runtime,
              runtime::js::Value(*js_runtime,
                                 runtime::js::String::createFromUtf8(
                                     *js_runtime, app_->GetAppGUID()))));
      native_context_proxy->DispatchEvent(std::move(jsContextEvent));
    } else {
      app_->CallDestroyLifetimeFun();
    }
    js_runtime->SetRuntimeDelegate(nullptr);
    // After reloading, the old LynxRuntime may be destroyed later than the new
    // LynxRuntime is created, and the inspector-related object
    // InspectorClientNG is a thread-local singleton, in this case, the members
    // it maintaines will be damaged, so that we need to call DestroyInspector()
    // now.
    js_runtime->DestroyInspector();
  }

  DestroyAppAndNapi();
  js_executor_->SetObserver(nullptr);
  js_executor_->Destroy();
  js_executor_ = nullptr;
}

void BTSRuntime::DestroyAppAndNapi() {
  LOGI(log_context_ << " LynxRuntime::DestroyAppAndNapi this:" << this);
  // Releasing app_ runs App teardown before NAPI detaches.
  app_->Destroy();
  app_ = nullptr;
#if ENABLE_NAPI_BINDING
  lifecycle_observer_->OnRuntimeDetach();
  auto& factory = js_executor_->GetModuleManager()->GetExtensionModuleFactory();
  if (factory) {
    factory->OnRuntimeDetach();
  }
  // Detach napi environments in reverse order.
  if (napi_restricted_environment_) {
    LOGI(log_context_ << " restricted napi detaching runtime");
    napi_restricted_environment_->Detach();
    napi_restricted_environment_.reset();
  }
  if (napi_environment_) {
    LOGI(log_context_ << " napi detaching runtime");
    napi_environment_->Detach();
    napi_environment_.reset();
  }
#endif
}

void BTSRuntime::OnAppReload(
    tasm::TemplateData data,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options) {
  QueueOrExecTask([this, data = std::move(data), pipeline_options]() mutable {
    tasm::TimingCollector::Scope<runtime::TemplateDelegate> scope(
        delegate_.get(), pipeline_options);
    // when reloadTemplate, we will use OnAppReload to mock
    // SETUP_LOAD_CORE_START & SETUP_LOAD_CORE_END timing.
    // we already have ReloadBundleEntry now, so we mark ReloadBackground here.
    // and we will remove the LoadCore mock and the LoadBackground polyfill
    // after onTimingSetup goes offline.
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadCoreStart);
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kLoadCoreEnd);
    tasm::TimingCollector::Instance()->Mark(
        tasm::timing::kReloadBackgroundStart);
    app_->OnAppReload(std::move(data));
    tasm::TimingCollector::Instance()->Mark(tasm::timing::kReloadBackgroundEnd);
  });
}

void BTSRuntime::EvaluateScript(const std::string& url, std::string script,
                                runtime::js::ApiCallBack callback) {
  QueueOrExecTask([this, url, script = std::move(script), callback]() mutable {
    app_->EvaluateScript(url, std::move(script), callback);
  });
}

void BTSRuntime::OnScriptLoaded(const std::string& url, std::string script,
                                std::string error,
                                runtime::js::ApiCallBack callback) {
  QueueOrExecAppTask([this, url, script = std::move(script),
                      error = std::move(error), callback]() mutable {
    app_->OnScriptLoaded(url, std::move(script), std::move(error), callback);
  });
}

void BTSRuntime::EvaluateScriptStandalone(
    std::string url, runtime::js::JsContent script,
    std::shared_ptr<const runtime::js::JsBundle> bundle,
    tasm::PackageInstanceDSL runtime_type, uint64_t trace_flow_id) {
  LOGI(log_context_ << " EvaluateScriptStandalone, url: " << url);
  if (state_ != State::kJsCoreLoaded) {
    delegate_->OnErrorOccurred(base::LynxError(
        error::E_BTS_RUNTIME_ERROR,
        "call evaluateJavaScript on invalid state, will be ignored"));
    return;
  }
  if (js_app_load_state_ != JsAppLoadState::kNotLoaded) {
    delegate_->OnErrorOccurred(base::LynxError(
        error::E_BTS_RUNTIME_ERROR,
        "call evaluateJavaScript after app is loaded, will be ignored"));
    return;
  }

  tasm::report::EventTracker::OnEvent(
      [url](tasm::report::MoveOnlyEvent& event) {
        event.SetName("lynxsdk_background_runtime_evaluate_script");
        event.SetProps("script_url", url);
      });

  // We can safely access app_ here. `EvaluateScriptStandalone`
  // can only be used in LynxBackgroundRuntime. Runtime init is enqueued before
  // evaluate tasks, so the app_ is already created.
  app_->OnStandaloneScriptAdded(url, std::move(script), bundle);
  app_->LoadApp(tasm::TasmRuntimeBundle(), init_global_props_, runtime_type,
                tasm::PackageInstanceBundleModuleMode::RETURN_BY_FUNCTION_MODE,
                url, trace_flow_id);
  const bool should_mark_app_loaded =
      runtime_type == tasm::PackageInstanceDSL::TT;
  if (should_mark_app_loaded) {
    js_app_load_state_ = JsAppLoadState::kLoadedByParallelEval;
  }
  delegate_->OnEvaluateJavaScriptEnd(url);
}

void BTSRuntime::I18nResourceChanged(const std::string& msg) {
  QueueOrExecTask([this, msg] { app_->I18nResourceChanged(msg); });
}

void BTSRuntime::NotifyJSUpdatePageData(uint64_t trace_flow_id) {
  QueueOrExecTask([this, trace_flow_id]() mutable {
    app_->NotifyUpdatePageData(trace_flow_id);
  });
  return;
}

void BTSRuntime::NotifyJSUpdateCardConfigData() {
  if (state_ != State::kRuntimeReady) {
    return;
  }

  app_->NotifyUpdateCardConfigData();
}

void BTSRuntime::OnJsCoreLoaded() {
  if (state_ == State::kDestroying) {
    return;
  }
  for (const auto& task : js_core_state_tasks_) {
    task();
  }
  js_core_state_tasks_.clear();
}

void BTSRuntime::OnRuntimeReady() {
  if (state_ == State::kDestroying) {
    return;
  }

  LOGI(log_context_ << " lynx runtime ready");
  delegate_->OnRuntimeReady();

  for (const auto& task : cached_tasks_) {
    task();
  }
  cached_tasks_.clear();

  // TODO(liyanbo.monster): delete this when jsc crash fixed.
#if OS_IOS
  auto* js_rt_for_type = js_executor_->GetJSRuntime().Lock();
  if (js_rt_for_type != nullptr &&
      js_rt_for_type->type() == runtime::js::JSRuntimeType::jsc) {
    auto task_runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
    task_runner->PostDelayedTask(
        fml::MakeCopyable(
            [is_foreground = std::weak_ptr<bool>(is_running_foreground_),
             url = template_url_]() mutable {
              auto lock_is_foreground = is_foreground.lock();
              if (lock_is_foreground && !(*lock_is_foreground)) {
                tasm::report::EventTracker::OnEvent(
                    [url = std::move(url)](tasm::report::MoveOnlyEvent& event) {
                      event.SetName("lynxsdk_bts_load_type");
                      event.SetProps("template_url", url);
                      event.SetProps("is_preload", 1);
                    });
              }
            }),
        fml::TimeDelta::FromMilliseconds(2000));
  }
#endif
}

void BTSRuntime::AddEventListeners() {
  auto core_context_proxy = app_->GetOrCreateContextProxyImpl(
      runtime::ContextProxy::Type::kCoreContext);
  if (core_context_proxy != nullptr) {
    core_context_proxy->AddEventListener(
        runtime::kMessageEventTypeOnAppEnterForeground,
        std::make_unique<event::ClosureEventListener>(
            [this](lepus::Value args) {
              lifecycle_observer_->OnAppEnterForeground();
#if OS_IOS
              *is_running_foreground_ = true;
#endif  // OS_IOS
            }));
    core_context_proxy->AddEventListener(
        runtime::kMessageEventTypeOnAppEnterBackground,
        std::make_unique<event::ClosureEventListener>(
            [this](lepus::Value args) {
              lifecycle_observer_->OnAppEnterBackground();
            }));
  }

  auto js_context_proxy = app_->GetOrCreateContextProxyImpl(
      runtime::ContextProxy::Type::kJSContext);

  if (js_context_proxy != nullptr) {
    delegate_->AddEventListenersToWhiteBoard(js_context_proxy);
  }
}

void BTSRuntime::OnJSIException(const runtime::js::JSIException& exception) {
  LOGE(log_context_ << " BTSRuntime::OnJSIException code:"
                    << exception.errorCode());
  if (state_ == State::kDestroying || !app_) {
    if (delegate_) {
      auto error = base::LynxError(
          exception.errorCode(),
          std::string("report js exception directly: ") + exception.message());
      error.AddCallStack(exception.stack());
      delegate_->OnErrorOccurred(std::move(error));
    }
    return;
  }
  // JSI Exception is from native, we should send it to JSSDK. JSSDK will format
  // the error and send it to native for reporting error.
  if (app_) {
    app_->OnAppJSError(exception);
  }
}

// issue: #1510
void BTSRuntime::OnModuleMethodInvoked(const std::string& module,
                                       const std::string& method,
                                       int32_t code) {
  delegate_->OnModuleMethodInvoked(module, method, code);
}

base::UnsafeWeakPtr<runtime::js::Runtime> BTSRuntime::GetJSRuntimeWeak() {
  return js_executor_ ? js_executor_->GetJSRuntime()
                      : base::UnsafeWeakPtr<runtime::js::Runtime>();
}

std::unique_ptr<runtime::js::Buffer> BTSRuntime::TakeHeapSnapshot(
    bool page_only, const char*& error) {
  do {
    if (state_ == State::kNotStarted || state_ == State::kDestroying ||
        js_executor_ == nullptr) {
      break;
    }
    auto* js_runtime = GetJSRuntimeWeak().Lock();
    if (js_runtime == nullptr || !js_runtime->Valid()) break;
    auto vm = js_runtime->getSharedVM();
    if (!vm) break;
    int32_t slot = -1;
    if (page_only && !runtime::JSRealmManager::IsSingleJSContext(group_id_)) {
      slot =
          fml::MessageLoop::GetCurrent().GetTaskRunner()->GetInstanceMemorySlot(
              page_options_.GetInstanceID());
      if (!fml::IsValidInstanceSlot(slot)) {
        error = "Slot unavailable";
        return nullptr;
      }
    }
    return vm->TakeHeapSnapshot(slot, error);
  } while (false);
  error = "BTS unavailable";
  return nullptr;
}

int64_t BTSRuntime::GenerateRuntimeId() {
  static std::atomic<int64_t> current_id_;
  return ++current_id_;
}

void BTSRuntime::SetEnableBytecode(bool enable,
                                   const std::string& bytecode_source_url) {
  QueueOrExecAppTask([this, enable, bytecode_source_url]() {
    LOGI(log_context_ << " LynxRuntime::SetEnableBytecode, enable: " << enable
                      << " bytecode_source_url: " << bytecode_source_url);
    if (auto* rt = GetJSRuntimeWeak().Lock()) {
      rt->SetEnableUserBytecode(enable);
      rt->SetBytecodeSourceUrl(bytecode_source_url);
    }
  });
}

void BTSRuntime::SetPageOptions(const tasm::PageOptions& page_options) {
  page_options_ = page_options;
  if (app_) {
    app_->SetPageOptions(page_options);
  }
}

void BTSRuntime::SetPaused(bool paused) {
  LOGI(log_context_ << " LynxRuntime::SetPaused, paused: " << paused);
  paused_ = paused;
  if (!app_) {
    return;
  }
  if (paused) {
    app_->Pause();
  } else {
    app_->Resume();
  }
}

void BTSRuntime::OnReceiveMessageEvent(
    fml::RefPtr<runtime::MessageEvent> event) {
  if (state_ == State::kDestroying) {
    return;
  }

  if (OnReceiveMessageEventForSSR(*event)) {
    return;
  }

  QueueOrExecTask([this, event = std::move(event)]() mutable {
    auto proxy = app_->GetOrCreateContextProxyImpl(event->GetOriginType());
    if (proxy != nullptr) {
      proxy->DispatchEvent(std::move(event));
    }
  });
}

void BTSRuntime::OnSetPresetData(lepus::Value data) {
  // We can safely access app_ here. `EvaluateScriptStandalone`
  // can only be used in LynxBackgroundRuntime which will
  // never use pending JS so the app_ is always created.
  app_->OnSetPresetData(std::move(data));
}

void BTSRuntime::OnGlobalPropsUpdated(const lepus::Value& props) {
  // If app is not started, set updated globalProps as init props to reduce
  // updating times
  if (state_ == State::kNotStarted &&
      js_app_load_state_ != JsAppLoadState::kLoadedByParallelEval) {
    init_global_props_ = props;
  } else {
    auto event = fml::MakeRefCounted<runtime::MessageEvent>(
        runtime::kMessageEventTypeNotifyGlobalPropsUpdated,
        runtime::ContextProxy::Type::kCoreContext,
        runtime::ContextProxy::Type::kJSContext,
        std::make_unique<pub::ValueImplLepus>(props));
    OnReceiveMessageEvent(std::move(event));
  }
}

void BTSRuntime::OnComponentDecoded(tasm::TasmRuntimeBundle bundle) {
  QueueOrExecTask([this, bundle = std::move(bundle)]() mutable {
    app_->OnComponentDecoded(std::move(bundle));
  });
}

void BTSRuntime::OnCardConfigDataChanged(const lepus::Value& data) {
  QueueOrExecAppTask(
      [this, data]() mutable { app_->OnCardConfigDataChanged(data); });
}

bool BTSRuntime::OnReceiveMessageEventForSSR(
    const runtime::MessageEvent& event) {
  // TODO(liyanbo.monster): refactor state and this.
  // SSR state is different.
  auto args = pub::ValueUtils::ConvertValueToLepusValue(*event.message());
  if (event.type() == runtime::kMessageEventTypeOnSsrScriptReady) {
    TryLoadSsrScript(args.StdString());
    return true;
  }
  if (state_ == State::kSsrRuntimeReady &&
      event.type() == runtime::kMessageEventTypeSendGlobalEvent) {
    if (args.IsArray() && args.Array()->size() == 2) {
      auto args_array = args.Array();
      const auto& name = args_array->get(0).StdString();
      auto params = args_array->get(1);
      // There are two ways to trigger global events, the first one is triggered
      // by native, and the other is triggered by LynxContext. Here we process
      // SSR global events for the first way. Global events from LynxContext are
      // processed in LynxTemplateRender.
      ProcessGlobalEventForSsr(name, params);
    } else {
      // args format is error, abort message dispatch.
      return true;
    }
  }
  return false;
}

void BTSRuntime::QueueOrExecTask(base::closure&& task) {
  if (state_ == State::kDestroying) {
    return;
  }
  if (state_ == State::kRuntimeReady) {
    task();
  } else {
    cached_tasks_.emplace_back(std::move(task));
  }
}

void BTSRuntime::QueueOrExecAppTask(base::closure&& task) {
  if (state_ == State::kDestroying) {
    return;
  }
  if (state_ == State::kNotStarted) {
    js_core_state_tasks_.emplace_back(std::move(task));
  } else {
    task();
  }
}

void BTSRuntime::AddLifecycleListener(
    std::unique_ptr<runtime::RuntimeLifecycleListenerDelegate> listener) {
  if (listener &&
      listener->Type() ==
          runtime::RuntimeLifecycleListenerDelegate::DelegateType::PART &&
      !runtime::JSRealmManager::IsSingleJSContext(group_id_)) {
    auto* realm = runtime::JSRealmManager::Instance()->GetSharedRealm(
        group_id_, runtime_flags_ & LynxRuntimeFlags::ENABLE_NEW_SHARE_GROUP);
    if (realm) {
      realm->AddLifecycleListener(std::move(listener));
    }
  } else {
    lifecycle_observer_->AddEventListener(std::move(listener));
  }
}

void BTSRuntime::AddModuleFactory(
    std::unique_ptr<runtime::NativeModuleFactory> native_factory) {
  if (js_executor_) {
    auto& module_manager = js_executor_->GetModuleManager();
    if (module_manager) {
      module_manager->SetModuleFactory(std::move(native_factory));
      return;
    }
  }
  cached_native_factories_.push_back(std::move(native_factory));
}

void BTSRuntime::OnRuntimeActorCreate() {
  lifecycle_observer_->OnRuntimeCreate(GetVSyncObserver());
}

}  // namespace shell
}  // namespace lynx

#ifdef USE_PRIMJS_NAPI
#include "third_party/napi/include/primjs_napi_undefs.h"
#endif
