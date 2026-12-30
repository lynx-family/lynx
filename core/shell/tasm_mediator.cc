// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/tasm_mediator.h"

#include <utility>

#include "base/include/fml/make_copyable.h"
#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_event.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/runtime/common/bindings/event/context_proxy.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/lepus/tasks/lepus_callback_manager.h"
#include "core/services/performance/js_blocking_monitor/js_blocking_monitor.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/services/watch_dog/watch_dog.h"
#include "core/shell/common/shell_trace_event_def.h"
#include "core/shell/lynx_actor_specialization.h"
#include "core/shell/runtime/bts/bts_runtime_mediator.h"

namespace lynx {
namespace shell {

TasmMediator::TasmMediator(
    const std::shared_ptr<LynxActor<NativeFacade>>& facade_actor,
    const std::shared_ptr<LynxCardCacheDataManager>& card_cached_data_mgr,
    const std::shared_ptr<LynxActor<tasm::LayoutContext>>& layout_actor,
    std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
    const std::shared_ptr<LynxActor<tasm::performance::PerformanceController>>&
        perf_actor)
    : facade_actor_(facade_actor),
      layout_actor_(layout_actor),
      perf_actor_(perf_actor),
      card_cached_data_mgr_(card_cached_data_mgr),
      tasm_platform_invoker_(std::move(tasm_platform_invoker)) {}

TasmMediator::~TasmMediator() { StopVsync(); }

void TasmMediator::StopVsync() {
  if (vsync_monitor_) {
    vsync_monitor_->StopVSync();
  }
}

void TasmMediator::OnDataUpdated() {
  facade_actor_->Act([](auto& facade) { facade->OnDataUpdated(); });
}

void TasmMediator::StartRecording(const lepus::Value& value) {
  facade_actor_->ActSync(
      [value = lepus::Value::ShallowCopy(value)](auto& facade) mutable {
        facade->StartRecording(value);
      });
}

void TasmMediator::StopRecording(const lepus::Value& value) {
  facade_actor_->ActSync(
      [value = lepus::Value::ShallowCopy(value)](auto& facade) mutable {
        facade->StopRecording(value);
      });
}

void TasmMediator::OnPageUpdated(bool is_first_screen) {
  facade_actor_->Act([is_first_screen](auto& facade) {
    facade->OnPageChanged(is_first_screen);
  });
}

void TasmMediator::OnTasmFinishByNative() {
  facade_actor_->Act([](auto& facade) { facade->OnTasmFinishByNative(); });
}

void TasmMediator::OnTemplateLoaded(const std::string& url) {
  facade_actor_->Act([url](auto& facade) { facade->OnTemplateLoaded(url); });
}

void TasmMediator::OnSSRHydrateFinished(const std::string& url) {
  facade_actor_->Act(
      [url](auto& facade) { facade->OnSSRHydrateFinished(url); });
}

void TasmMediator::OnErrorOccurred(base::LynxError error) {
  facade_actor_->ActAsync(
      [error = std::move(error)](auto& facade) { facade->ReportError(error); });
}
void TasmMediator::TriggerLepusngGc(base::closure func) {
  // TODO: the api will be implemented for performance in the future.
  (void)func;
}

void TasmMediator::OnDynamicComponentPerfReady(const lepus::Value& perf_info) {
  facade_actor_->Act([perf_info](auto& facade) {
    facade->OnDynamicComponentPerfReady(perf_info);
  });

  // Make sure that event send after JSPrepared.
  static constexpr const char kOnDynamicComponentPerf[] =
      "onDynamicComponentPerf";
  engine_actor_->ActAsync([this, perf_info](auto& engine) {
    auto arguments = lepus::CArray::Create();
    arguments->emplace_back(BASE_STATIC_STRING(kOnDynamicComponentPerf));
    arguments->push_back(perf_info);
    CallJSFunction("GlobalEventEmitter", "trigger",
                   lepus::Value(std::move(arguments)));
  });
}

void TasmMediator::OnConfigUpdated(const lepus::Value& data) {
  facade_actor_->Act([data](auto& facade) { facade->OnConfigUpdated(data); });
}

void TasmMediator::OnShouldSendEventToMainThreadChanged(
    bool should_send_event_to_main_thread) {
  should_send_event_to_main_thread_ = should_send_event_to_main_thread;
  facade_actor_->ActAsync([should_send_event_to_main_thread](auto& facade) {
    facade->OnShouldSendEventToMainThreadChanged(
        should_send_event_to_main_thread);
  });
  const bool enable = should_send_event_to_main_thread ||
                      should_enable_air_performance_callback_;
  if (perf_actor_) {
    perf_actor_->ActAsync([enable](auto& performance) mutable {
      performance->SetEnableMainThreadCallback(enable);
    });
  }
}

void TasmMediator::CallPlatformCallbackWithValue(
    const std::shared_ptr<PlatformCallBackHolder>& callback,
    const lepus::Value& value) {
  facade_actor_->Act([callback, value](auto& facade) {
    facade->InvokePlatformCallBackWithValue(callback, value);
  });
}

void TasmMediator::RemovePlatformCallback(
    const std::shared_ptr<shell::PlatformCallBackHolder>& callback) {
  facade_actor_->Act(
      [callback](auto& facade) { facade->RemovePlatformCallBack(callback); });
}

void TasmMediator::OnPageConfigDecoded(
    const std::shared_ptr<tasm::PageConfig>& config) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_MEDIATOR_CALL_ON_PAGE_CONFIG_DECODED);
  tasm_platform_invoker_->OnPageConfigDecoded(config);
  // MTS and BTS rAF use separate VSync monitors. The MTS monitor may not
  // exist yet, so retain the preference for its lazy initialization.
  enable_high_refresh_rate_ = config->GetPreferredFps() == "high";
  if (enable_high_refresh_rate_ && vsync_monitor_) {
    vsync_monitor_->SetHighRefreshRate();
  }
  if (runtime_actor_ && enable_high_refresh_rate_) {
    runtime_actor_->Act([](auto& runtime) {
      auto* mediator = static_cast<BTSRuntimeMediator*>(runtime->GetDelegate());
      if (mediator) {
        mediator->SetVSyncHighRefreshRate();
      }
    });
  }
  should_enable_air_performance_callback_ =
      config->GetLynxAirMode() == tasm::CompileOptionAirMode::AIR_MODE_STRICT ||
      config->GetLynxAirMode() == tasm::CompileOptionAirMode::AIR_MODE_FIBER;
  const bool enable = should_send_event_to_main_thread_ ||
                      should_enable_air_performance_callback_;
  if (perf_actor_) {
    perf_actor_->ActAsync([enable](auto& performance) mutable {
      performance->SetEnableMainThreadCallback(enable);
    });
  }
}

void TasmMediator::OnRunPipelineFinished() {
  tasm_platform_invoker_->OnRunPipelineFinished();
}

void TasmMediator::SetTiming(tasm::Timing timing) {
  if (page_options_.IsEmbeddedBaseModeOn()) {
    for (const auto& timing_entry : timing.timings_) {
      if (timing_entry.first != tasm::timing::kLoadBundleEnd) {
        continue;
      }
      const auto timing_key = timing_entry.first;
      const auto timestamp_us = timing_entry.second;
      facade_actor_->ActAsync(
          [timing_key, timestamp_us,
           pipeline_id = timing.pipeline_id_](auto& facade) {
            facade->SetEmbeddedTiming(timing_key, timestamp_us, pipeline_id);
          });
      break;
    }
    return;
  }
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync(
      [timing = std::move(timing)](auto& performance) mutable {
        performance->GetTimingHandler().SetTiming(std::move(timing));
      });
}

void TasmMediator::BindPipelineIDWithTimingFlag(
    const tasm::PipelineID& pipeline_id,
    const tasm::timing::TimingFlag& timing_flag) {
  if (!perf_actor_) {
    return;
  }
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, TIMING_BIND_PIPELINE_ID_WITH_TIMING_FLAG,
      [&pipeline_id, timing_flag](lynx::perfetto::EventContext ctx) {
        ctx.event()->add_debug_annotations("pipeline_id", pipeline_id);
        ctx.event()->add_debug_annotations("timing_flag", timing_flag);
      });
  perf_actor_->ActAsync([pipeline_id, timing_flag](auto& performance) {
    performance->GetTimingHandler().BindPipelineIDWithTimingFlag(pipeline_id,
                                                                 timing_flag);
  });
}

void TasmMediator::OnPipelineStart(
    const tasm::PipelineID& pipeline_id,
    const tasm::PipelineOrigin& pipeline_origin,
    tasm::timing::TimestampUs pipeline_start_timestamp) {
  if (!perf_actor_) {
    return;
  }
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, TIMING_PIPELINE_START,
      [&pipeline_id, &pipeline_origin,
       pipeline_start_timestamp](lynx::perfetto::EventContext ctx) {
        ctx.event()->add_debug_annotations("pipeline_id", pipeline_id);
        ctx.event()->add_debug_annotations("pipeline_origin", pipeline_origin);
        ctx.event()->add_debug_annotations(
            "pipeline_start_timestamp",
            std::to_string(pipeline_start_timestamp));
      });
  perf_actor_->ActAsync([pipeline_id, pipeline_origin,
                         pipeline_start_timestamp](auto& performance) {
    performance->GetTimingHandler().OnPipelineStart(
        pipeline_id, pipeline_origin, pipeline_start_timestamp);
  });
}

void TasmMediator::ResetMediatorActor(
    const std::shared_ptr<LynxActor<tasm::LayoutContext>>& layout_actor,
    const std::shared_ptr<LynxActor<NativeFacade>>& facade_actor,
    const std::shared_ptr<LynxActor<tasm::performance::PerformanceController>>&
        perf_actor) {
  layout_actor_ = layout_actor;
  facade_actor_ = facade_actor;
  perf_actor_ = perf_actor;
}

lepus::Value TasmMediator::TriggerLepusMethod(const std::string& method_name,
                                              const lepus::Value& arguments) {
  return tasm_platform_invoker_->TriggerLepusMethod(method_name, arguments);
}

void TasmMediator::TriggerLepusMethodAsync(const std::string& method_name,
                                           const lepus::Value& arguments,
                                           bool is_air) {
  if (is_air) {
    tasm_platform_invoker_->TriggerLepusMethodAsync(method_name, arguments);
    return;
  }
  facade_actor_->Act([method_name, safe_arguments = lepus::Value::ShallowCopy(
                                       arguments)](auto& facade) {
    facade->TriggerLepusMethodAsync(method_name, safe_arguments);
  });
}

void TasmMediator::LepusInvokeUIMethod(
    std::vector<int32_t> ui_impl_ids, const std::string& method,
    const lepus::Value& params, runtime::MTSRuntime* context,
    std::unique_ptr<lepus::Value> callback_closure) {
  auto callback_manager = context->GetCallbackManager();
  auto task_id =
      callback_manager->CacheTask(context, std::move(callback_closure));
  auto value_impl = std::make_unique<pub::ValueImplLepus>(params);
  auto prop_bundle = prop_bundle_creator_->CreatePropBundle();
  prop_bundle->SetProps(*value_impl);
  InvokeUIMethod(tasm::LynxGetUIResult(std::move(ui_impl_ids), 0, ""), method,
                 std::move(prop_bundle),
                 runtime::js::ApiCallBack(static_cast<int>(task_id)));
}

void TasmMediator::NotifyJSUpdatePageData() {
  if (!runtime_actor_) {
    return;
  }

  uint64_t trace_flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_MEDIATOR_NOTIFY_JS_UPDATE_PAGE_DATA,
              [trace_flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(trace_flow_id);
                ctx.event()->add_debug_annotations(
                    kTaskName, kJSTaskNotifyJSUpdatePageData);
              });
  // if there also has a "UpdateDataByJS" task pending in tasm thread, do
  // nothing,  "UpdateNativeData" will call "NotifyJSUpdatePageData" again
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([card_cached_data_mgr = card_cached_data_mgr_,
                            trace_flow_id,
                            enqueue_info](auto& runtime) mutable {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    if (card_cached_data_mgr->GetTaskCount() <= 0) {
      runtime->NotifyJSUpdatePageData(trace_flow_id);
    }
  });
}

void TasmMediator::OnCardConfigDataChanged(const lepus::Value& data) {
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_CARD_CONFIG_DATA_CHANGED,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(
                    kTaskName, kJSTaskOnCardConfigDataChanged);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([enqueue_info,
                            safe_data = lepus_value::ShallowCopy(data),
                            flow_id](auto& runtime) {
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_ON_CARD_CONFIG_DATA_CHANGED,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->OnCardConfigDataChanged(safe_data);
    runtime->NotifyJSUpdateCardConfigData();
  });
}

void TasmMediator::InitVSyncMonitorIfNeeded() {
  if (!vsync_monitor_) {
    vsync_monitor_ =
        vsync_monitor_platform_impl_
            ? std::make_shared<base::VSyncMonitor>(vsync_monitor_platform_impl_)
            : base::VSyncMonitor::Create(lynx::tasm::LynxEnv::GetInstance()
                                             .EnableAnimationVsyncOnUIThread());
    vsync_monitor_->BindTaskRunner(GetLepusTimedTaskRunner());
    vsync_monitor_->BindToCurrentThread();
    vsync_monitor_->Init();
    if (enable_high_refresh_rate_) {
      vsync_monitor_->SetHighRefreshRate();
    }
  }
}

void TasmMediator::ReportElementMemoryInfo(int64_t mem_size_bytes,
                                           int element_count) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync([mem_size_bytes, element_count](auto& performance) {
    tasm::performance::MemoryRecord record;
    record.category_ = tasm::performance::kCategoryTasmElement;
    record.size_bytes_ = mem_size_bytes;
    record.instance_count_ = element_count;
    performance->GetMemoryMonitor().UpdateMemoryUsage(std::move(record));
  });
}

void TasmMediator::OnRuntimeGC(
    std::unordered_map<std::string, std::string> mem_info) {
  if (!perf_actor_) {
    return;
  }
  perf_actor_->ActAsync([memory_info =
                             std::move(mem_info)](auto& performance) mutable {
    tasm::performance::MemoryRecord record;
    record.size_bytes_ = std::stoll(memory_info[runtime::kRawRuntimeHeapSize]);
    record.category_ = tasm::performance::kCategoryMTSEngine;
    record.detail_ =
        std::make_unique<std::unordered_map<std::string, std::string>>(
            std::move(memory_info));
    performance->GetMemoryMonitor().UpdateMemoryUsage(
        std::move(record),
        memory_info.find(runtime::kForceReportMemoryInfo) != memory_info.end());
  });
}

void TasmMediator::RequestVsync(
    uintptr_t id, base::MoveOnlyClosure<void, int64_t, int64_t> callback) {
  InitVSyncMonitorIfNeeded();
  vsync_monitor_->ScheduleVSyncSecondaryCallback(id, std::move(callback));
}

void TasmMediator::ScheduleUIOperationFlush() {
  if (ui_operation_flush_scheduled_) {
    return;
  }
  ui_operation_flush_scheduled_ = true;
  engine_actor_->ActAsync([this](auto& engine) {
    ui_operation_flush_scheduled_ = false;
    auto* tasm = engine->GetTasm();
    // Element layout skips the actor's usual painting flush.
    if (tasm->GetPageOptions().IsLayoutInElementModeOn()) {
      tasm->page_proxy()->element_manager()->painting_context()->Flush();
    }
  });
}

std::string TasmMediator::TranslateResourceForTheme(
    const std::string& res_id, const std::string& theme_key) {
  return tasm_platform_invoker_->TranslateResourceForTheme(res_id, theme_key);
}

void TasmMediator::GetI18nResource(const std::string& channel,
                                   const std::string& fallback_url) {
  tasm_platform_invoker_->GetI18nResource(channel, fallback_url);
}

void TasmMediator::OnJSSourcePrepared(
    tasm::TasmRuntimeBundle bundle, const lepus::Value& global_props,
    const std::string& page_name, tasm::PackageInstanceDSL dsl,
    tasm::PackageInstanceBundleModuleMode bundle_module_mode,
    const std::string& url,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options,
    uint64_t trace_flow_id) {
  if (!runtime_actor_) {
    return;
  }
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([enqueue_info, bundle = std::move(bundle),
                            global_props, page_name, dsl, bundle_module_mode,
                            url, pipeline_options,
                            trace_flow_id](auto& runtime) mutable {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    runtime->OnJSSourcePrepared(std::move(bundle), global_props, page_name, dsl,
                                bundle_module_mode, url, pipeline_options,
                                trace_flow_id);
  });
}

void TasmMediator::CallJSApiCallback(runtime::js::ApiCallBack callback) {
  if (!runtime_actor_) {
    return;
  }
  // We should use TRACE_EVENT_FLOW_BEGIN0 instead of TRACE_EVENT here, because
  // we want to trace the whole flow of the ApiCallBack, not just the begin and
  // end of the ApiCallBack.
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_MEDIATOR_CALL_JS_API_CALLBACK,
              [=](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(callback.trace_flow_id());
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskCallJSApiCallback);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync(
      [callback = std::move(callback), enqueue_info](auto& runtime) mutable {
        runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
        runtime->CallJSApiCallback(std::move(callback));
      });
}

void TasmMediator::CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                              const lepus::Value& value,
                                              bool persist) {
  if (!runtime_actor_) {
    return;
  }
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              TASM_MEDIATOR_CALL_JS_API_CALLBACK_WITH_VALUE,
              [=](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(callback.trace_flow_id());
                ctx.event()->add_debug_annotations(
                    kTaskName, kJSTaskCallJSApiCallbackWithValue);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([callback = std::move(callback),
                            safe_value = lepus_value::ShallowCopy(value),
                            persist, enqueue_info](auto& runtime) mutable {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    runtime->CallJSApiCallbackWithValue(std::move(callback), safe_value,
                                        persist);
  });
}

void TasmMediator::RemoveJSApiCallback(runtime::js::ApiCallBack callback) {
  if (!runtime_actor_) {
    return;
  }
  runtime_actor_->Act([callback = std::move(callback)](auto& runtime) mutable {
    runtime->EraseJSApiCallback(std::move(callback));
  });
}

void TasmMediator::CallJSFunction(const std::string& module_id,
                                  const std::string& method_id,
                                  const lepus::Value& arguments) {
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_CALL_JS_FUNCTION,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskCallJSFunction);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([module_id, method_id,
                            safe_value = lepus_value::ShallowCopy(arguments),
                            enqueue_info, flow_id](auto& runtime) {
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_CALL_JS_FUNCTION,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->CallJSFunction(module_id, method_id, safe_value);
  });
}

void TasmMediator::DeliverIntersectionObservers(
    tasm::IntersectionObserverNotifications notifications) {
  if (runtime_actor_) {
    runtime_actor_->ActAsync(
        [notifications = std::move(notifications)](auto& runtime) mutable {
          runtime->DeliverIntersectionObservers(std::move(notifications));
        });
  }
}

void TasmMediator::OnJSAppReload(
    tasm::TemplateData data,
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options) {
  if (page_options_.IsFragmentLayerRender() && engine_actor_ &&
      engine_actor_->Impl()) {
    engine_actor_->Impl()->ResetIntersectionObservers();
  }
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_JS_APP_RELOAD,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskOnJSAppReload);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([data = std::move(data), pipeline_options,
                            enqueue_info, flow_id](auto& runtime) mutable {
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_ON_JS_APP_RELOAD,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->OnAppReload(std::move(data), pipeline_options);
  });
}

void TasmMediator::OnLifecycleEvent(const lepus::Value& args) {
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeOnLifecycleEvent,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(args));
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_LIFE_CYCLE_EVENT,
              [&event](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(event->TraceFlowId());
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskDispatchMessageEvent);
              });
  DispatchMessageEvent(std::move(event));
}

void TasmMediator::OnDataUpdatedByNative(tasm::TemplateData data,
                                         const bool reset) {
  // if the incoming value is read_only, it's unnecessary to clone.
  card_cached_data_mgr_->AddCardCacheData(
      std::move(data), reset ? CacheDataType::RESET : CacheDataType::UPDATE);
  NotifyJSUpdatePageData();
}

void TasmMediator::OnI18nResourceChanged(const std::string& msg) {
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_I18N_RESOURCE_CHANGED,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(
                    kTaskName, kJSTaskOnI18nResourceChanged);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([msg, enqueue_info, flow_id](auto& runtime) {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_ON_I18N_RESOURCE_CHANGED,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->I18nResourceChanged(msg);
  });
}

void TasmMediator::OnComponentDecoded(tasm::TasmRuntimeBundle bundle) {
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_COMPONENT_DECODED,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskOnComponentDecoded);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->ActAsync([bundle = std::move(bundle), enqueue_info,
                            flow_id](auto& runtime) mutable {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_ON_COMPONENT_DECODED,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->OnComponentDecoded(std::move(bundle));
  });
}

fml::RefPtr<fml::TaskRunner> TasmMediator::GetLepusTimedTaskRunner() {
  return engine_actor_->GetRunner();
}

std::unordered_map<int32_t, tasm::LayoutInfoArray>
TasmMediator::GetSubTreeLayoutInfo(int32_t root_id, tasm::Viewport viewport) {
  return layout_actor_->ActSync([root_id, viewport](auto& layout) {
    return layout->GetSubTreeLayoutInfo(root_id, viewport);
  });
}

void TasmMediator::SetRootOnLayout(int32_t id) {
  layout_actor_->ActLite([id](auto& layout) { layout->SetRoot(id); });
}

void TasmMediator::OnUpdateDataWithoutChange() {
  facade_actor_->Act([](auto& facade) { facade->OnUpdateDataWithoutChange(); });
}

void TasmMediator::OnUpdateViewport(float width, int width_mode, float height,
                                    int height_mode, bool need_layout) {
  layout_actor_->Act([width, width_mode, height, height_mode,
                      need_layout](auto& layout) {
    layout->UpdateViewport(width, width_mode, height, height_mode, need_layout);
  });
}

void TasmMediator::UpdateLynxEnvForLayoutThread(tasm::LynxEnvConfig env) {
  layout_actor_->ActLite(
      [env](auto& layout) { layout->UpdateLynxEnvForLayoutThread(env); });
}

// delegate for class element
void TasmMediator::CreateLayoutNode(int32_t id, const base::String& tag) {
  layout_actor_->ActLite(
      [id, tag](auto& layout) { layout->CreateLayoutNode(id, tag); });
}

void TasmMediator::UpdateLayoutNodeFontSize(int32_t id,
                                            double cur_node_font_size,
                                            double root_node_font_size,
                                            double font_scale) {
  layout_actor_->ActLite(
      [id, cur_node_font_size, root_node_font_size, font_scale](auto& layout) {
        layout->UpdateLayoutNodeFontSize(id, cur_node_font_size,
                                         root_node_font_size, font_scale);
      });
}

void TasmMediator::InsertLayoutNode(int32_t parent_id, int32_t child_id,
                                    int index) {
  layout_actor_->ActLite([parent_id, child_id, index](auto& layout) {
    layout->InsertLayoutNode(parent_id, child_id, index);
  });
}

void TasmMediator::SendAnimationEvent(const std::string& type, int tag,
                                      const lepus::Value& dict) {
  engine_actor_->ActLite([arguments = dict, tag, type](auto& engine) {
    engine->SendCustomEvent(type, tag, arguments, "params");
  });
}

void TasmMediator::SendNativeCustomEvent(const std::string& name, int tag,
                                         const lepus::Value& param_value,
                                         const std::string& param_name) {
  engine_actor_->ActLite([name, tag, param_value, param_name](auto& engine) {
    engine->SendCustomEvent(name, tag, param_value, param_name);
  });
};

void TasmMediator::InsertLayoutNodeBefore(int32_t parent_id, int32_t child_id,
                                          int32_t ref_id) {
  layout_actor_->ActLite([parent_id, child_id, ref_id](auto& layout) {
    layout->InsertLayoutNodeBefore(parent_id, child_id, ref_id);
  });
}

void TasmMediator::RemoveLayoutNode(int32_t parent_id, int32_t child_id) {
  layout_actor_->ActLite([parent_id, child_id](auto& layout) {
    layout->RemoveLayoutNode(parent_id, child_id);
  });
}
void TasmMediator::DestroyLayoutNode(int32_t id) {
  layout_actor_->ActLite([id](auto& layout) { layout->DestroyLayoutNode(id); });
}

void TasmMediator::UpdateLayoutNodeStyle(int32_t id, tasm::CSSPropertyID css_id,
                                         const tasm::CSSValue& value) {
  layout_actor_->ActLite([id, css_id, value](auto& layout) {
    layout->UpdateLayoutNodeStyle(id, css_id, value);
  });
}

void TasmMediator::ResetLayoutNodeStyle(int32_t id,
                                        tasm::CSSPropertyID css_id) {
  layout_actor_->ActLite(
      [id, css_id](auto& layout) { layout->ResetLayoutNodeStyle(id, css_id); });
}

void TasmMediator::UpdateLayoutNodeAttribute(int32_t id,
                                             starlight::LayoutAttribute key,
                                             const lepus::Value& value) {
  // The value passed in here may be a JSValue.
  // Using JSValue in the Layout thread may cause potential UAF issues.
  // The purpose of calling lepus_value::ShallowCopy is
  // to get a cloned object that is not a JSValue.
  // This is a temporary solution. The long-term solution should be
  // to save the attribute with LepusValue during the
  // renderer_functions.SetAttributeTo process.
  layout_actor_->ActLite(
      [id, key, safe_value = lepus_value::ShallowCopy(value)](auto& layout) {
        layout->UpdateLayoutNodeAttribute(id, key, safe_value);
      });
}

void TasmMediator::SetFontFaces(const tasm::CSSFontFaceRuleMap& fontfaces) {
  layout_actor_->Act(
      [fontfaces](auto& layout) { layout->SetFontFaces(fontfaces); });
}

void TasmMediator::UpdateLayoutNodeByBundle(
    int32_t id, std::unique_ptr<tasm::LayoutBundle> bundle) {
  layout_actor_->ActLite(
      [id, bundle = std::move(bundle)](auto& layout) mutable {
        layout->UpdateLayoutNodeByBundle(id, std::move(bundle));
      });
}

void TasmMediator::UpdateLayoutNodeProps(
    int32_t id, const fml::RefPtr<tasm::PropBundle>& props) {
  layout_actor_->ActLite(
      [id, props](auto& layout) { layout->UpdateLayoutNodeProps(id, props); });
}

void TasmMediator::MarkLayoutDirty(int32_t id) {
  layout_actor_->ActLite([id](auto& layout) { layout->MarkDirty(id); });
}

void TasmMediator::AttachLayoutNodeType(
    int32_t id, const base::String& tag, bool allow_inline,
    const fml::RefPtr<tasm::PropBundle>& props) {
  layout_actor_->ActLite([id, tag, allow_inline, props](auto& layout) {
    layout->AttachLayoutNodeType(id, tag, allow_inline, props);
  });
}

void TasmMediator::InvokeUIMethod(tasm::LynxGetUIResult ui_result,
                                  const std::string& method,
                                  fml::RefPtr<tasm::PropBundle> params,
                                  runtime::js::ApiCallBack callback) {
  if (invoke_ui_method_func_ != nullptr) {
    invoke_ui_method_func_(std::move(ui_result), method, std::move(params),
                           std::move(callback));
    return;
  }
  facade_actor_->Act([ui_result = std::move(ui_result), method,
                      params = std::move(params),
                      callback = std::move(callback)](auto& facade) mutable {
    TRACE_EVENT(
        LYNX_TRACE_CATEGORY, NATIVE_FACADE_INVOKE_UI_METHOD,
        [flow_id = callback.trace_flow_id()](lynx::perfetto::EventContext ctx) {
          ctx.event()->add_flow_ids(flow_id);
        });
    facade->InvokeUIMethod(ui_result, method, std::move(params),
                           std::move(callback));
  });
}

void TasmMediator::InvokeUIMethod(tasm::LynxGetUIResult ui_result,
                                  const std::string& method,
                                  const pub::Value& params,
                                  runtime::js::ApiCallBack callback) {
  const auto& ui_impl_ids = ui_result.UiImplIds();
  if (ui_impl_ids.empty()) {
    CallJSApiCallbackWithValue(
        std::move(callback),
        tasm::LynxGetUIResult(
            std::move(const_cast<std::vector<int32_t>&>(ui_impl_ids)),
            tasm::LynxGetUIResult::UNKNOWN, "No node in the input parameter")
            .StatusAsLepusValue());
    return;
  }

  int32_t ui_impl_id = ui_impl_ids[0];
  auto painting_context = engine_actor_->Impl()
                              ->GetTasm()
                              ->page_proxy()
                              ->element_manager()
                              ->painting_context();

  painting_context->Invoke(
      ui_impl_id, method, params,
      fml::MakeCopyable([this, cb = std::move(callback)](
                            int32_t code, const pub::Value& data) {
        auto result_dict = lepus::Dictionary::Create();
        BASE_STATIC_STRING_DECL(kCode, "code");
        BASE_STATIC_STRING_DECL(kData, "data");
        result_dict->SetValue(kCode, code);
        result_dict->SetValue(kData,
                              pub::ValueUtils::ConvertValueToLepusValue(data));
        CallJSApiCallbackWithValue(cb, lepus::Value(result_dict));
      }));
}

void TasmMediator::SetPageConfigForLayoutThread(
    const std::shared_ptr<tasm::PageConfig>& config) {
  layout_actor_->Act(
      [config](auto& layout) { layout->SetPageConfigForLayoutThread(config); });
}

void TasmMediator::OnTemplateBundleReady(tasm::LynxTemplateBundle bundle) {
  facade_actor_->ActAsync([bundle = std::move(bundle)](auto& facade) mutable {
    facade->OnTemplateBundleReady(std::move(bundle));
  });
}

TasmMediator::ResponseDispatcher TasmMediator::GetResponseDispatcher() {
  return [weak_actor = std::weak_ptr<LynxActor<LynxEngine>>(engine_actor_)](
             base::closure closure) {
    if (auto actor = weak_actor.lock()) {
      actor->Act([closure = std::move(closure)](auto&) { closure(); });
    }
  };
}

void TasmMediator::RecycleTemplateBundle(
    std::unique_ptr<tasm::LynxBinaryRecyclerDelegate> recycler) {
  // post a task to async thread, which will greedy decode the incomplete bundle
  // and then recycle the bundle
  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [weak_actor = std::weak_ptr<LynxActor<NativeFacade>>(facade_actor_),
       recycler = std::move(recycler)]() mutable {
        recycler->CompleteDecode();
        auto facade_actor = weak_actor.lock();
        if (facade_actor) {
          facade_actor->ActAsync(
              [bundle = recycler->GetCompleteTemplateBundle()](
                  auto& facade) mutable {
                facade->OnTemplateBundleReady(std::move(bundle));
              });
        }
      },
      base::ConcurrentTaskType::NORMAL_PRIORITY);
}

event::DispatchEventResult TasmMediator::DispatchMessageEvent(
    fml::RefPtr<runtime::MessageEvent> event) {
  auto copy_event = runtime::MessageEvent::ShallowCopy(*event);
  if (event->IsSendingToJSThread()) {
    if (runtime_actor_) {
      auto enqueue_info =
          tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
      runtime_actor_->Act([message_event = std::move(copy_event),
                           enqueue_info](auto& runtime) mutable {
        runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
        runtime->OnReceiveMessageEvent(std::move(message_event));
      });
    }
  } else if (event->IsSendingToUIThread()) {
    facade_actor_->Act(
        [message_event = std::move(copy_event)](auto& facade) mutable {
          facade->OnReceiveMessageEvent(std::move(message_event));
        });
  } else {
    return {event::EventCancelType::kCanceledBeforeDispatch, false};
  }
  return {event::EventCancelType::kNotCanceled, true};
}

void TasmMediator::OnGlobalPropsUpdated(const lepus::Value& props) {
  if (!runtime_actor_) {
    return;
  }
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, TASM_ON_GLOBAL_PROPS_UPDATED,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskOnGlobalPropsUpdated);
              });
  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  runtime_actor_->Act([props = lepus::Value::ShallowCopy(props), enqueue_info,
                       flow_id](auto& runtime) {
    runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
    (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                    // warning.
    TRACE_EVENT(LYNX_TRACE_CATEGORY, RUNTIME_ON_GLOBAL_PROPS_UPDATED,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_terminating_flow_ids(flow_id);
                });
    runtime->OnGlobalPropsUpdated(props);
  });
}

void TasmMediator::OnEventCapture(long target_id, bool is_catch,
                                  int64_t event_id) {
  facade_actor_->Act([target_id, is_catch, event_id](auto& facade) {
    facade->OnEventCapture(target_id, is_catch, event_id);
  });
}

void TasmMediator::OnEventBubble(long target_id, bool is_catch,
                                 int64_t event_id) {
  facade_actor_->Act([target_id, is_catch, event_id](auto& facade) {
    facade->OnEventBubble(target_id, is_catch, event_id);
  });
}

void TasmMediator::OnEventFire(long target_id, bool is_stop, int64_t event_id) {
  facade_actor_->Act([target_id, is_stop, event_id](auto& facade) {
    facade->OnEventFire(target_id, is_stop, event_id);
  });
}

void TasmMediator::RequestLayout(
    const std::shared_ptr<tasm::PipelineOptions>& options) {
  layout_actor_->Act(
      [options](auto& layout) { layout->DispatchLayoutUpdates(options); });
}

void TasmMediator::OnLynxEvent(const lepus::Value& event_detail) {
  facade_actor_->Act([event_detail = lepus::Value::ShallowCopy(event_detail)](
                         auto& facade) { facade->OnLynxEvent(event_detail); });
}

}  // namespace shell
}  // namespace lynx
