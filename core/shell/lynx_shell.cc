// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/lynx_shell.h"

#include <cstring>
#include <utility>

#include "base/include/fml/thread.h"
#include "base/include/no_destructor.h"
#include "base/trace/native/trace_controller.h"
#include "core/base/threading/thread_merger.h"
#include "core/base/trace/trace_event_def.h"
#include "core/public/jsb/native_module_factory.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/dom/vdom/radon/node_select_options.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/resource/lazy_bundle/lazy_bundle_loader.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "core/runtime/js/js_bundle_holder.h"
#include "core/runtime/js/js_realm_manager.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/feature_count/feature_counter.h"
#include "core/services/feature_count/global_feature_counter.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/services/performance/memory_monitor/memory_monitor.h"
#include "core/services/recorder/record.h"
#include "core/services/recorder/recorder_controller.h"
#include "core/services/timing_handler/timing_constants_deprecated.h"
#include "core/services/watch_dog/watch_dog.h"
#include "core/shared_data/lynx_white_board.h"
#include "core/shared_data/white_board_tasm_delegate.h"
#include "core/shell/common/shell_trace_event_def.h"
#include "core/shell/list_engine_proxy_impl.h"
#include "core/shell/lynx_engine_wrapper.h"
#include "core/shell/lynx_entity_id_generator.h"
#include "core/shell/runtime/bts/bts_runtime_mediator.h"
#include "core/shell/runtime/bts/bts_runtime_standalone_helper.h"
#include "core/shell/tasm_operation_queue_async.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "lynx_clay/native_painting_context_clay.h"

namespace lynx {
namespace shell {

namespace {

tasm::ContextProxyInLepus* FindMTSGlobalEventTarget(LynxEngine* engine,
                                                    const std::string& name) {
  auto* tasm = engine ? engine->GetTasm() : nullptr;
  auto* proxy =
      tasm ? tasm->GetContextProxy(runtime::ContextProxy::Type::kNative)
           : nullptr;
  return proxy && proxy->HasEventListener(name) ? proxy : nullptr;
}

template <typename MakeParams>
void DispatchGlobalEventToMTS(LynxActor<LynxEngine>& actor,
                              const std::string& name, MakeParams make_params) {
  actor.Act([name, make_params = std::move(make_params)](auto& engine) mutable {
    auto* target = FindMTSGlobalEventTarget(engine.get(), name);
    if (!target) {
      return;
    }
    auto args = lepus::CArray::Create();
    args->emplace_back(name);
    args->emplace_back(make_params());
    target->DispatchEvent(fml::MakeRefCounted<runtime::MessageEvent>(
        name, runtime::ContextProxy::Type::kNative,
        runtime::ContextProxy::Type::kCoreContext,
        std::make_unique<pub::ValueImplLepus>(lepus_value(std::move(args)))));
  });
}

bool DoAsyncHydration(base::ThreadStrategyForRendering strategy,
                      const ShellOption& option) {
  return !base::IsEngineAsync(strategy) &&
         !option.enable_vsync_aligned_msg_loop_ &&
         (tasm::Config::TrialAsyncHydration() ||
          option.enable_async_hydration_);
}

base::ThreadStrategyForRendering MapThreadStrategyForTemporaryAsync(
    base::ThreadStrategyForRendering main_strategy,
    bool enable_async_hydration) {
  if (enable_async_hydration) {
    return base::ToAsyncEngineStrategy(main_strategy);
  }
  return main_strategy;
}

// for async hydration.
void UnmergeToAsyncEngineIfNeeded(
    base::ThreadStrategyForRendering current_strategy,
    base::TaskRunnerManufactor& runners,
    std::shared_ptr<shell::DynamicUIOperationQueue>& ui_operation_queue,
    bool need_transfer_queue = true) {
  if (runners.GetTASMTaskRunner()->RunsTasksOnCurrentThread()) {
    fml::MessageLoopTaskQueues::GetInstance()->Unmerge(
        runners.GetUITaskRunner()->GetTaskQueueId(),
        runners.GetTASMTaskRunner()->GetTaskQueueId());
    if (need_transfer_queue) {
      ui_operation_queue->Transfer(
          base::ToAsyncEngineStrategy(current_strategy));
    }
    LOGI("Unmerge engine and ui thread, engine task runner id:"
         << runners.GetTASMTaskRunner()->GetTaskQueueId());
  }
}

// Limit the number of Engine releases in asynchronous threads.
bool TryIncrementAsyncDestroyCounter(std::atomic<int>& counter) {
  int current = counter.load();
  int max_limit = tasm::LynxEnv::GetInstance().EnableAsyncDestroyEngine();
  while (current < max_limit) {
    if (counter.compare_exchange_weak(current, current + 1)) {
      return true;
    }
  }
  return false;
}

void DecrementAsyncDestroyCounter(std::atomic<int>& counter) {
  int current = counter.load();
  while (current > 0 && !counter.compare_exchange_weak(current, current - 1)) {
  }
}

void InvokePlatformCallbackAndRemove(
    const std::shared_ptr<LynxActor<NativeFacade>>& facade_actor,
    std::shared_ptr<PlatformCallBackHolder> callback, lepus::Value value) {
  if (facade_actor == nullptr || callback == nullptr) {
    return;
  }
  facade_actor->Act([callback = std::move(callback),
                     value = std::move(value)](auto& facade) mutable {
    facade->InvokePlatformCallBackWithValue(callback, value);
    facade->RemovePlatformCallBack(callback);
  });
}

void UpdateMemoryQueryActors(
    int32_t instance_id,
    const std::shared_ptr<LynxActor<LynxEngine>>& engine_actor,
    const std::shared_ptr<LynxActor<BTSRuntime>>& runtime_actor) {
  tasm::performance::GlobalMemoryMonitor::GetInstance().WithInstance(
      instance_id, [engine = std::weak_ptr<LynxActor<LynxEngine>>(engine_actor),
                    runtime = std::weak_ptr<LynxActor<BTSRuntime>>(
                        runtime_actor)](auto& state) {
        state.engine_actor = engine;
        state.runtime_actor = runtime;
      });
}

void UpdateGenericInfoOfThreadMode(int32_t instance_id,
                                   base::ThreadStrategyForRendering strategy) {
  tasm::report::EventTracker::UpdateGenericInfo(instance_id, "thread_mode",
                                                static_cast<int64_t>(strategy));
}

}  // namespace

int32_t LynxShell::NextInstanceId() {
  static base::NoDestructor<std::atomic<int32_t>> id{0};
  return (*id)++;
}

LynxShell::LynxShell(base::ThreadStrategyForRendering strategy,
                     const ShellOption& shell_option)
    : runners_(MapThreadStrategyForTemporaryAsync(
                   strategy, DoAsyncHydration(strategy, shell_option)),
               // Multi tasm thread is necessary for auto concurrency or async
               // hydrations, beacause they have to merge the tasm runner to ui.
               shell_option.enable_multi_tasm_thread_ ||
                   DoAsyncHydration(strategy, shell_option),
               shell_option.enable_multi_layout_thread_,
               shell_option.enable_vsync_aligned_msg_loop_,
               // TODO(heshan,huangweiwu): the async_thread_cache config
               // conflicts with thread merge now.
               shell_option.enable_multi_tasm_thread_ &&
                   !DoAsyncHydration(strategy, shell_option),
               shell_option.enable_js_, shell_option.js_group_thread_name_),
      instance_id_(shell_option.instance_id_ != kUnknownInstanceId
                       ? shell_option.instance_id_
                       : NextInstanceId()),
      log_context_{shell_option.view_id_, base::kUnavailableLynxEntityId,
                   base::kUnavailableLynxEntityId},
      enable_runtime_(shell_option.enable_js_),
      tasm_operation_queue_(
          strategy == base::ThreadStrategyForRendering::ALL_ON_UI ||
                  strategy == base::ThreadStrategyForRendering::MOST_ON_TASM
              ? std::make_shared<TASMOperationQueue>()
              : std::make_shared<TASMOperationQueueAsync>()),
      ui_operation_queue_(std::make_shared<shell::DynamicUIOperationQueue>(
          strategy, runners_.GetUITaskRunner(), instance_id_)),
      enable_async_hydration_(DoAsyncHydration(strategy, shell_option)),
      current_strategy_(strategy),
      js_group_thread_name_(shell_option.js_group_thread_name_),
      enable_js_group_thread_(shell_option.enable_js_group_thread_),
      page_options_(shell_option.page_options_) {
  LOGI("LynxShell create, this:" << this);
  tasm::performance::GlobalMemoryMonitor::GetInstance().OnInstanceCreated(
      instance_id_, tasm::performance::MemoryNowMs(),
      [disabled = !enable_runtime_, destroyed = is_destroyed_](auto& state) {
        state.bts_disabled = disabled;
        state.shell_destroyed = destroyed;
      });
  page_options_.SetInstanceID(instance_id_);
  ui_operation_queue_->SetPageOptions(page_options_);
  engine_thread_switch_ = std::make_shared<EngineThreadSwitch>(
      runners_.GetUITaskRunner(), runners_.GetTASMTaskRunner(),
      ui_operation_queue_);
  if (DoAsyncHydration(strategy, shell_option)) {
    base::ThreadMerger::Merge(runners_.GetUITaskRunner().get(),
                              runners_.GetTASMTaskRunner().get());
    ui_operation_queue_->Transfer(current_strategy_);
  }
  UpdateGenericInfoOfThreadMode(instance_id_, current_strategy_);
}

LynxShell::~LynxShell() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_DESTRUCTOR,
              [instance_id = instance_id_](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations(INSTANCE_ID,
                                                   std::to_string(instance_id));
              });
  LOGI("LynxShell release, this:" << this);
  Destroy();
}

void LynxShell::PublishLogContextToNonEngineHolders(
    const base::LogContext& context) {
  if (context.runtime_id != base::kUnavailableLynxEntityId && runtime_actor_) {
    runtime_actor_->ActLite(
        [context](auto& runtime) { runtime->SetLogContext(context); });
  }
  if (perf_controller_actor_) {
    perf_controller_actor_->ActLite(
        [context](auto& controller) { controller->SetLogContext(context); });
  }
  if (facade_actor_) {
    facade_actor_->ActLite(
        [context](auto& facade) { facade->OnLogContextUpdated(context); });
  }
}

void LynxShell::PublishLogContextIfReady() {
  const auto context = log_context_;
  if (context.engine_id == base::kUnavailableLynxEntityId ||
      (enable_runtime_ &&
       context.runtime_id == base::kUnavailableLynxEntityId)) {
    return;
  }
  if (engine_actor_) {
    engine_actor_->ActLite(
        [context](auto& engine) { engine->SetLogContext(context); });
  }
  if (layout_actor_) {
    layout_actor_->ActLite(
        [context](auto& layout) { layout->SetLogContext(context); });
  }
  PublishLogContextToNonEngineHolders(context);
}

void LynxShell::PrepareEngineHandoff() {
  const auto current = log_context_;
  if (current.engine_id == base::kUnavailableLynxEntityId) {
    return;
  }

  log_context_.engine_id = base::kUnavailableLynxEntityId;
  PublishLogContextToNonEngineHolders(log_context_);

  base::LogContext engine_context;
  engine_context.engine_id = current.engine_id;
  if (engine_actor_) {
    engine_actor_->ActLite([engine_context](auto& engine) {
      engine->SetLogContext(engine_context);
    });
  }
  if (layout_actor_) {
    layout_actor_->ActLite([engine_context](auto& layout) {
      layout->SetLogContext(engine_context);
    });
  }
}

void LynxShell::BuildLynxEngine(
    std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
    std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl> platform_layout_context,
    std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context) {
  // Clay provides the page binding; Lynx owns the FLR adapter.
  if (painting_context) {
    if (auto page = painting_context->CreateRecordedPageContext()) {
      painting_context = tasm::CreateNativePaintingContextClay(
          std::move(painting_context), nullptr, nullptr, std::move(page));
    }
  }
  if (platform_layout_context) {
    platform_layout_context->SetLynxShell(this);
  }
  log_context_.engine_id = GenerateLynxEntityId();
  const auto engine_context = log_context_;
  BuildLayoutActor(engine_context, !page_options_.IsLayoutInElementModeOn()
                                       ? std::move(platform_layout_context)
                                       : nullptr);
  BuildEngineActor(engine_context, std::move(tasm_platform_invoker),
                   page_options_.IsLayoutInElementModeOn()
                       ? std::move(platform_layout_context)
                       : nullptr,
                   std::move(painting_context));
}

void LynxShell::BuildLayoutActor(
    const base::LogContext& engine_context,
    std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl>
        platform_layout_context) {
  // create layout actor
  std::unique_ptr<LayoutMediator> layout_mediator;

  if (engine_build_options_.force_layout_on_background_thread_) {
    layout_result_manager_ = std::make_shared<LayoutResultManager>();

    layout_mediator =
        std::make_unique<lynx::shell::LayoutMediator>(layout_result_manager_);
  } else {
    layout_mediator =
        std::make_unique<lynx::shell::LayoutMediator>(tasm_operation_queue_);
  }

  layout_mediator->SetPageOptions(page_options_);
  layout_mediator_ = layout_mediator.get();
  layout_actor_ = std::make_shared<LynxActor<tasm::LayoutContext>>(
      std::make_unique<lynx::tasm::LayoutContext>(
          engine_context, std::move(layout_mediator),
          std::move(platform_layout_context),
          engine_build_options_.lynx_env_config_, page_options_),
      runners_.GetLayoutTaskRunner(), instance_id_);
}

void LynxShell::BuildEngineActor(
    const base::LogContext& engine_context,
    std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
    std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl> platform_layout_context,
    std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context) {
  auto tasm_mediator = std::make_unique<TasmMediator>(
      facade_actor_, card_cached_data_mgr_, layout_actor_,
      std::move(tasm_platform_invoker), perf_controller_actor_);
  tasm_mediator->SetPageOptions(page_options_);
  tasm_mediator->SetVSyncMonitorPlatformImpl(
      engine_build_options_.vsync_monitor_platform_impl_);
  tasm_mediator_ = tasm_mediator.get();
  auto element_manager = std::make_unique<lynx::tasm::ElementManager>(
      std::move(painting_context), tasm_mediator.get(),
      engine_build_options_.lynx_env_config_, page_options_, instance_id_,
      engine_build_options_.element_manager_vsync_monitor_,
      std::move(platform_layout_context));
  // Currently, tasm_mediator serves as the implementation of both
  // TemplateAssembler::Delegate and TemplateAssembler::LayoutScheduler,
  // so here passes *tasm_mediator twice.
  // TODO(chennengshi) : We may refactor LayoutScheduler's implementation as a
  // new instance rather than tasm_mediator when LayoutScheduler is more
  // complex.
  auto tasm = std::make_unique<lynx::tasm::TemplateAssembler>(
      *tasm_mediator, std::move(element_manager), tasm_mediator.get(),
      instance_id_, engine_build_options_.enable_unified_pipeline_,
      page_options_);
  tasm->SetEnableBTSRuntime(enable_runtime_);
  // TODO(songshourui.null): Replace SetRecordID with LogContext.
  tasm->SetRecordID(reinterpret_cast<int64_t>(this));
  tasm->SetEnableLayoutOnly(engine_build_options_.enable_layout_only_);
  if (engine_build_options_.lazy_bundle_loader_ != nullptr) {
    tasm->SetLazyBundleLoader(engine_build_options_.lazy_bundle_loader_);
  }
  if (engine_build_options_.white_board_ == nullptr) {
    engine_build_options_.white_board_ = std::make_shared<tasm::WhiteBoard>();
  }
  tasm->SetWhiteBoard(engine_build_options_.white_board_);
  if (!engine_build_options_.locale_.empty()) {
    tasm->SetLocale(engine_build_options_.locale_);
  }
  tasm->EnablePreUpdateData(engine_build_options_.enable_pre_update_data_);
  auto lynx_engine = std::make_unique<lynx::shell::LynxEngine>(
      std::move(tasm), std::move(tasm_mediator), card_cached_data_mgr_,
      engine_context, instance_id_);
  engine_actor_ = std::make_shared<LynxActor<LynxEngine>>(
      std::move(lynx_engine), runners_.GetTASMTaskRunner(), instance_id_);
  BindWhiteBoardEngineActor();
}

void LynxShell::BindWhiteBoardEngineActor() {
  auto* tasm = engine_actor_->Impl()->GetTasm();
  if (!tasm) {
    return;
  }
  if (const auto& white_board_delegate = tasm->GetWhiteBoardDelegate()) {
    auto* tasm_delegate =
        static_cast<tasm::WhiteBoardTasmDelegate*>(white_board_delegate.get());
    tasm_delegate->SetEngineActor(engine_actor_);
  }
}

void LynxShell::OnLynxEngineBuilt(
    std::shared_ptr<tasm::PropBundleCreator> prop_bundle_creator,
    std::unique_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager) {
  UpdateMemoryQueryActors(instance_id_, engine_actor_, runtime_actor_);
  tasm_mediator_->SetEngineActor(engine_actor_);
  if (perf_mediator_) {
    perf_mediator_->SetEngineActor(engine_actor_);
  }
  if (timing_mediator_) {
    timing_mediator_->SetEngineActor(engine_actor_);
  }
  if (engine_build_options_.lazy_bundle_loader_ != nullptr) {
    engine_build_options_.lazy_bundle_loader_->SetEngineActor(engine_actor_);
  }
  list_engine_proxy_ =
      std::make_shared<shell::ListEngineProxyImpl>(engine_actor_);

  engine_actor_->Impl()->SetOperationQueue(tasm_operation_queue_);
  prop_bundle_creator_ = std::move(prop_bundle_creator);

  auto tasm = engine_actor_->Impl()->GetTasm();
  if (tasm == nullptr) {
    return;
  }

  // TODO(songshourui.null): Use LogContext to avoid extra ActLite/Act calls
  // solely for propagating record IDs.
  const int64_t record_id = reinterpret_cast<int64_t>(this);
  engine_actor_->ActLite(
      [record_id](auto& engine) { engine->SetRecordID(record_id); });
  layout_actor_->ActLite(
      [record_id](auto& layout) { layout->SetRecordId(record_id); });
  if (native_module_manager != nullptr) {
    native_module_manager->SetRecordID(record_id);
  }
  RECORD(ThreadStrategy, GetLogContextSnapshot(),
         static_cast<int32_t>(current_strategy_), record_id, enable_runtime_);

  ui_operation_queue_->SetErrorCallback(
      [facade_actor = facade_actor_](base::LynxError error) {
        facade_actor->Act([error = std::move(error)](auto& facade) mutable {
          facade->ReportError(error);
        });
      });

  auto& element_manager = tasm->page_proxy()->element_manager();
  element_manager->SetEnableNewAnimatorRadon(
      engine_build_options_.enable_new_animator_);
  element_manager->SetEnableNativeListFromShell(
      engine_build_options_.enable_native_list_);
  element_manager->SetPropBundleCreator(prop_bundle_creator_);
  element_manager->SetThreadStrategy(current_strategy_);
  if (element_manager->vsync_monitor()) {
    element_manager->vsync_monitor()->BindTaskRunner(
        runners_.GetTASMTaskRunner());
  }

  auto* painting_context = element_manager->painting_context();
  painting_context->SetUIOperationQueue(ui_operation_queue_);
  if (painting_context->impl()) {
    painting_context->impl()->SetInstanceId(instance_id_);
  }
  painting_context->SetPerfActor(perf_controller_actor_);

  layout_mediator_->Init(engine_actor_, facade_actor_, perf_controller_actor_,
                         element_manager->node_manager(),
                         element_manager->catalyzer());

  if (native_module_manager != nullptr) {
    native_module_manager->SetEngineActor(engine_actor_);
    native_module_manager->SetFacadeActor(facade_actor_);
    tasm->CreateModuleManager(std::move(native_module_manager));
  }

  engine_actor_->ActLite([paused = paused_](auto& engine) {
    engine->Init();
    engine->SetPaused(paused);
  });

  if (engine_build_options_.use_invoke_ui_method_func_) {
    shell::InvokeUIMethodFunction invoke_ui_method_func =
        [painting_context](lynx::tasm::LynxGetUIResult ui_result,
                           const std::string& method,
                           fml::RefPtr<lynx::tasm::PropBundle> params,
                           lynx::runtime::js::ApiCallBack callback) {
          painting_context->InvokeUIMethod(ui_result.UiImplIds()[0], method,
                                           std::move(params), callback.id());
        };
    tasm_mediator_->SetInvokeUIMethodFunction(std::move(invoke_ui_method_func));
  }
  if (runtime_actor_) {
    tasm_mediator_->SetRuntimeActor(runtime_actor_);
    layout_mediator_->SetRuntimeActor(runtime_actor_);
    runtime_actor_->ActAsync(
        [facade_actor = facade_actor_, engine_actor = engine_actor_,
         card_cached_data_mgr = card_cached_data_mgr_,
         page_options = page_options_,
         prop_bundle_creator = prop_bundle_creator_](auto& runtime) mutable {
          if (!runtime) {
            return;
          }
          runtime->SetPageOptions(page_options);
          auto* delegate = runtime->GetDelegate();
          if (!delegate) {
            return;
          }
          delegate->SetPropBundleCreator(prop_bundle_creator);
          static_cast<BTSRuntimeMediator*>(delegate)->AttachToLynxShell(
              facade_actor, engine_actor, card_cached_data_mgr);
        });
  }
  PublishLogContextIfReady();
}

void LynxShell::RebuildLynxEngine(
    std::unique_ptr<lynx::tasm::LayoutCtxPlatformImpl> layout_context,
    std::unique_ptr<lynx::tasm::PaintingCtxPlatformImpl> painting_context,
    std::unique_ptr<TasmPlatformInvoker> tasm_platform_invoker,
    std::unique_ptr<lynx::pub::LynxNativeModuleManager> native_module_manager) {
  BuildLynxEngine(std::move(tasm_platform_invoker), std::move(layout_context),
                  std::move(painting_context));
  OnLynxEngineBuilt(prop_bundle_creator_, std::move(native_module_manager));
}

void LynxShell::ReattachLynxEngineWrapper(LynxEngineWrapper* engine_wrapper) {
  engine_wrapper->BindShell(this);
  UpdateMemoryQueryActors(instance_id_, engine_actor_, runtime_actor_);
  PublishLogContextIfReady();
}

void LynxShell::Destroy() {
  if (is_destroyed_->exchange(true)) {
    return;
  }
  const auto memory_exit_time = tasm::performance::MemoryNowMs();
  LOGI("LynxShell Destroy, this:" << this);

  tasm::performance::GlobalMemoryMonitor::GetInstance().OnInstanceDestroyed(
      instance_id_, memory_exit_time);

  RECORD(Remove, GetLogContextSnapshot(), reinterpret_cast<int64_t>(this));

  if (perf_controller_actor_) {
    perf_controller_actor_->ActAsync(
        [instance_id = instance_id_,
         memory_exit_time](auto& performance_controller) {
          if (performance_controller) {
            // Only bound which scheduled points were due. Destruction sends
            // saved sample statistics, never an exit memory measurement, so
            // runtime teardown does not have to wait for this actor.
            performance_controller->GetMemoryMonitor().SetExitTime(
                memory_exit_time);
          }
          performance_controller = nullptr;
          // Flush the saved summary and any pending scheduled events.
          // PerformanceController has no actor mixin to do this automatically.
          tasm::report::EventTracker::Flush(instance_id);
        });
  }

  facade_actor_->Act([instance_id = instance_id_](auto& facade) {
    facade = nullptr;
    tasm::report::FeatureCounter::Instance()->ClearAndReport(instance_id);
  });

  static std::atomic<int32_t> async_destroy_counter{0};
  if (TryIncrementAsyncDestroyCounter(async_destroy_counter)) {
    DetachEngineFromUIThread();
  }

  engine_actor_->Act(
      [instance_id = instance_id_,
       bind_with_engine_wrapper = bind_with_engine_wrapper_](auto& engine) {
        auto tasm = engine->GetTasm();
        auto native_context_proxy =
            tasm ? tasm->GetContextProxy(runtime::ContextProxy::Type::kNative)
                 : nullptr;
        if (native_context_proxy != nullptr &&
            native_context_proxy->HasEventListener(
                runtime::kMessageEventTypeDestroyLifetime)) {
          auto coreContextEvent = fml::MakeRefCounted<runtime::MessageEvent>(
              runtime::kMessageEventTypeDestroyLifetime,
              runtime::ContextProxy::Type::kNative,
              runtime::ContextProxy::Type::kCoreContext,
              std::make_unique<pub::ValueImplLepus>(lepus::Value(instance_id)));
          native_context_proxy->DispatchEvent(std::move(coreContextEvent));
        }
        if (!bind_with_engine_wrapper) {
          // if shell is bind with engine wrapper, engine is released by engine
          // wrapper.
          engine = nullptr;
        }
        tasm::report::FeatureCounter::Instance()->ClearAndReport(instance_id);
        DecrementAsyncDestroyCounter(async_destroy_counter);
      });

  layout_actor_->Act(
      [instance_id = instance_id_,
       bind_with_engine_wrapper = bind_with_engine_wrapper_](auto& layout) {
        if (!bind_with_engine_wrapper) {
          // if shell is bind with engine wrapper, layout is released by engine
          // wrapper.
          layout = nullptr;
        }
        tasm::report::FeatureCounter::Instance()->ClearAndReport(instance_id);
      });
  if (runtime_actor_) {
    runtime_actor_->ActAsync(
        [instance_id = runtime_actor_->GetInstanceId()](auto& runtime) {
          DestroyRuntime(instance_id, runtime);
        });

#if ENABLE_TRACE_PERFETTO
    // Execute after runtime destroyed.
    if (trace::TraceController::Instance()->GetMemoryTraceConfig()) {
      lynx::base::NotificationCallback::Notify(
          LYNX_TRACE_MEMORY_PLUGIN_GC_NOTIFICATION, 0);
    }
#endif
  }

  if (enable_async_hydration_) {
    {
      std::unique_lock<std::mutex> merge_lock(tasm_merge_mutex_);
      tasm_merge_cv_.wait(merge_lock,
                          [this] { return !need_wait_for_merge_.load(); });
    }
    UnmergeToAsyncEngineIfNeeded(current_strategy_, runners_,
                                 ui_operation_queue_, false);
  }
  ui_operation_queue_->Destroy();
  tasm::report::GlobalFeatureCounter::ClearAndReport(instance_id_);
}

void LynxShell::InitRuntime(
    const std::string& group_id,
    const std::shared_ptr<lynx::pub::LynxResourceLoader>& resource_loader,
    const std::shared_ptr<lynx::pub::LynxNativeModuleManager>&
        native_module_manager,
    const std::function<void(const std::shared_ptr<LynxActor<BTSRuntime>>&)>&
        on_runtime_actor_created,
    std::vector<std::string> preload_js_paths, uint32_t runtime_flags,
    const std::string& code_cache_source_url,
    const std::shared_ptr<base::VSyncMonitorPlatformImpl>&
        vsync_monitor_platform_impl,
    std::string monitoring_group_label) {
  [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_INIT_RUNTIME,
              [flow_id](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_flow_ids(flow_id);
                ctx.event()->add_debug_annotations(kTaskName,
                                                   kJSTaskInitRuntime);
              });
  const int64_t record_id = reinterpret_cast<int64_t>(this);
  // TODO(songshourui.null): Use LogContext to avoid extra ActLite/Act calls
  // solely for propagating record IDs.
  layout_actor_->ActLite(
      [record_id](auto& layout) { layout->SetRecordId(record_id); });
  if (native_module_manager != nullptr) {
    native_module_manager->SetRecordID(record_id);
  }
  RECORD(ThreadStrategy, GetLogContextSnapshot(),
         static_cast<int32_t>(current_strategy_), record_id, enable_runtime_);
  std::shared_ptr<base::VSyncMonitor> vsync_monitor;
  if (vsync_monitor_platform_impl) {
    vsync_monitor =
        std::make_shared<base::VSyncMonitor>(vsync_monitor_platform_impl);
  } else {
    vsync_monitor = base::VSyncMonitor::Create();
  }
  fml::RefPtr<fml::TaskRunner> js_task_runner;
  js_task_runner = runners_.GetJSTaskRunner();
  auto external_resource_loader =
      std::make_unique<ExternalResourceLoader>(resource_loader);
  auto external_resource_loader_ptr = external_resource_loader.get();
  auto delegate = std::make_unique<BTSRuntimeMediator>(
      facade_actor_, engine_actor_, perf_controller_actor_,
      card_cached_data_mgr_, js_task_runner,
      std::move(external_resource_loader));
  // TODO(songshourui.null): Replace SetRecordID with LogContext.
  delegate->SetRecordID(record_id);
  delegate->SetPropBundleCreator(prop_bundle_creator_);
  delegate->SetLazyBundleLoader(engine_build_options_.lazy_bundle_loader_);
  auto* delegate_raw_ptr = delegate.get();
  tasm_mediator_->SetPropBundleCreator(prop_bundle_creator_);
  auto runtime_context = log_context_;
  runtime_context.runtime_id = GenerateLynxEntityId();
  log_context_ = runtime_context;
  auto runtime = std::make_unique<BTSRuntime>(
      group_id, runtime_context, instance_id_, std::move(delegate),
      code_cache_source_url, runtime_flags, page_options_);
  runtime->SetMonitoringGroupLabel(std::move(monitoring_group_label));
  runtime->SetPageOptions(page_options_);
  runtime->SetPaused(paused_);
  runtime_actor_ = std::make_shared<LynxActor<BTSRuntime>>(
      std::move(runtime), js_task_runner, instance_id_, enable_runtime_);
  UpdateMemoryQueryActors(instance_id_, engine_actor_, runtime_actor_);
  delegate_raw_ptr->set_vsync_monitor(vsync_monitor, runtime_actor_);
  PublishLogContextIfReady();

  OnRuntimeCreate();
  on_runtime_actor_created(runtime_actor_);
  external_resource_loader_ptr->SetRuntimeActor(runtime_actor_);
  tasm_mediator_->SetRuntimeActor(runtime_actor_);
  layout_mediator_->SetRuntimeActor(runtime_actor_);

  if (timing_mediator_ != nullptr) {
    timing_mediator_->SetRuntimeActor(runtime_actor_);
  }
  if (perf_mediator_) {
    perf_mediator_->SetRuntimeActor(runtime_actor_);
  }

  // TODO(songshourui.null): Use LogContext to avoid extra ActLite/Act calls
  // solely for propagating record IDs.
  runtime_actor_->Act([record_id](std::unique_ptr<BTSRuntime>& runtime) {
    runtime->SetRecordId(record_id);
  });

  auto enqueue_info = tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
  start_js_runtime_task_ =
      [native_module_manager, preload_js_paths = std::move(preload_js_paths),
       runtime_observer = runtime_observer_, vsync_monitor,
       weak_js_bundle_holder = GetWeakJsBundleHolder(), enqueue_info,
       flow_id](std::unique_ptr<BTSRuntime>& runtime) mutable {
        runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
        (void)flow_id;  // Explicitly reference `flow_id` to suppress the
                        // compiler warning.
        TRACE_EVENT(LYNX_TRACE_CATEGORY, INIT_RUNTIME,
                    [flow_id](lynx::perfetto::EventContext ctx) {
                      ctx.event()->add_terminating_flow_ids(flow_id);
                    });
        vsync_monitor->BindToCurrentThread();
        vsync_monitor->Init();
        runtime->Init(native_module_manager, runtime_observer,
                      std::move(preload_js_paths));
        runtime->SetJsBundleHolder(weak_js_bundle_holder);
      };

  if ((runtime_flags & LynxRuntimeFlags::PENDING_JS_TASK) == 0) {
    runtime_actor_->ActAsync(std::move(start_js_runtime_task_));
  }
}

void LynxShell::AttachRuntime() {
  if (runtime_creation_context_) {
    auto context = log_context_;
    context.runtime_id = runtime_creation_context_->runtime_id;
    log_context_ = context;
    runtime_creation_context_.reset();
    PublishLogContextIfReady();
  }

  OnRuntimeCreate();

  // TODO(huzhanbo.luc): support TestBench
  tasm_mediator_->SetPropBundleCreator(prop_bundle_creator_);
  tasm_mediator_->SetRuntimeActor(runtime_actor_);
  layout_mediator_->SetRuntimeActor(runtime_actor_);
  // timing_mediator_ will be handled inside
  // BTSRuntimeMediator::AttachToLynxShell

  if (runtime_actor_) {
    [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
    TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_ATTACH_RUNTIME,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_flow_ids(flow_id);
                  ctx.event()->add_debug_annotations(kTaskName,
                                                     kJSTaskAttachRuntime);
                });

    auto enqueue_info =
        tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
    runtime_actor_->ActAsync(
        [facade_actor = facade_actor_, engine_actor = engine_actor_,
         card_cached_data_mgr = card_cached_data_mgr_,
         weak_js_bundle_holder = GetWeakJsBundleHolder(),
         lazy_bundle_loader = engine_build_options_.lazy_bundle_loader_,
         paused = paused_, enqueue_info, flow_id](auto& runtime) mutable {
          runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
          (void)flow_id;  // Explicitly reference `flow_id` to suppress the
                          // compiler warning.
          TRACE_EVENT(LYNX_TRACE_CATEGORY, ATTACH_RUNTIME,
                      [flow_id](lynx::perfetto::EventContext ctx) {
                        ctx.event()->add_terminating_flow_ids(flow_id);
                      });

          // A standalone runtime can allocate its slot and bind its VM before
          // the Shell registers the page with the memory monitor.
          auto* rt = runtime->GetJSRuntimeWeak().Lock();
          if (auto vm = rt ? rt->getSharedVM() : nullptr) {
            const auto id = runtime->GetPageOptions().GetInstanceID();
            const auto slot = fml::MessageLoop::GetCurrent()
                                  .GetTaskRunner()
                                  ->GetInstanceMemorySlotInfo(id);
            tasm::performance::GlobalMemoryMonitor::GetInstance().WithInstance(
                id, [weak = std::weak_ptr<runtime::js::VMInstance>(vm),
                     ptr = vm.get(), type = vm->GetRuntimeType(),
                     group = runtime->GetGroupId(), slot](auto& page) {
                  if (weak.expired()) return;
                  if (!page.bts_known) {
                    page.group_id = group;
                    page.bts_runtime_type = type;
                    page.bts_vm = ptr;
                    page.bts_known = true;
                  }
                  if (!page.slot_allocated_at_ms && slot.allocated_at_ms) {
                    page.slot = slot.slot;
                    page.slot_allocated_at_ms = slot.allocated_at_ms;
                  }
                });
          }
          runtime->TransitionToFullRuntime();
          runtime->SetJsBundleHolder(weak_js_bundle_holder);
          static_cast<BTSRuntimeMediator*>(runtime->GetDelegate())
              ->SetLazyBundleLoader(lazy_bundle_loader);
          runtime->SetPaused(paused);
          static_cast<BTSRuntimeMediator*>(runtime->GetDelegate())
              ->AttachToLynxShell(std::move(facade_actor),
                                  std::move(engine_actor),
                                  std::move(card_cached_data_mgr));
        });
  }
}

void LynxShell::StartJsRuntime() {
  if (!IsDestroyed() && start_js_runtime_task_ != nullptr && runtime_actor_) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_START_JS_RUNTIME);
    runtime_actor_->ActAsync(std::move(start_js_runtime_task_));
  }
}

#ifdef OS_ANDROID
void LynxShell::PageOutJSRuntimeMemory() {
  if (!IsDestroyed() && runtime_actor_) {
    runtime_actor_->ActAsync([](std::unique_ptr<BTSRuntime>& runtime) {
      auto* js_runtime = runtime->GetJSRuntimeWeak().Lock();
      if (js_runtime) {
        lynx::runtime::JSRealmManager::Instance()->PageOutJSRuntimeMemory(
            runtime->GetGroupId(), js_runtime->getEnableNewShareGroup());
      }
    });
  }
}
#endif

void LynxShell::DestroyRuntime(int32_t instance_id,
                               std::unique_ptr<BTSRuntime>& runtime) {
  runtime = nullptr;
  tasm::report::FeatureCounter::Instance()->ClearAndReport(instance_id);
  fml::MessageLoop::GetCurrent().GetTaskRunner()->RemoveInstanceMemorySlot(
      instance_id);
}

bool LynxShell::IsDestroyed() { return is_destroyed_->load(); }

void LynxShell::ResetNativeUpdateDataOrderForLoad(
    const std::shared_ptr<tasm::PipelineOptions>& pipeline_options) {
  // Pre-load updates without a real pipeline can leave the native order ahead
  // of the first load. Element layout always enables this fix.
  if (!page_options_.IsLayoutInElementModeOn() &&
      !tasm::LynxEnv::GetInstance().FixResetNativeUpdateDataOrderForLoad()) {
    return;
  }
  ui_operation_queue_->ResetNativeUpdateDataOrder();
  pipeline_options->native_update_data_order_ = 0;
}

void LynxShell::ResetShouldSendEventToMainThread() {
  facade_actor_->ActLite(
      [](auto& facade) { facade->OnShouldSendEventToMainThreadChanged(true); });
}

void LynxShell::SetUrl(const std::string& url) {
  url_ = url;
  tasm::performance::GlobalMemoryMonitor::GetInstance().WithInstance(
      instance_id_, [url](auto& state) { state.SetUrl(url); });
}

void LynxShell::LoadTemplate(
    const std::string& url, std::vector<uint8_t> source,
    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  LoadTemplate(url,
               std::make_shared<const std::vector<uint8_t>>(std::move(source)),
               std::move(pipeline_options), template_data);
}

void LynxShell::LoadTemplate(
    const std::string& url, std::shared_ptr<const std::vector<uint8_t>> source,
    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  SetUrl(url);
  ResetShouldSendEventToMainThread();

  // TODO(zhangkaijie.9): remove pipeline_option and create it in TemplateRender
  if (!pipeline_options) {
    pipeline_options = std::make_shared<tasm::PipelineOptions>();
    pipeline_options->need_timestamps = true;
    pipeline_options->pipeline_origin = tasm::timing::kLoadBundle;
    OnPipelineStart(pipeline_options->pipeline_id,
                    pipeline_options->pipeline_origin,
                    pipeline_options->pipeline_start_timestamp);
  }

  ResetNativeUpdateDataOrderForLoad(pipeline_options);

  bool need_to_merge_back = false;
  if (hydration_pending_ && enable_async_hydration_) {
    LOGI("Do async hydration for ssr, url=" << url);
    UnmergeToAsyncEngineIfNeeded(current_strategy_, runners_,
                                 ui_operation_queue_);
    need_to_merge_back = true;
    need_wait_for_merge_ = true;
  }

  EnsureTemplateDataThreadSafe(template_data);
  hydration_pending_ = false;
  if (perf_controller_actor_) {
    perf_controller_actor_->ActAsync([url](auto& performance) {
      performance->GetTimingHandler().SetURL(url);
    });
  }
  engine_actor_->Act([url, source = std::move(source), template_data,
                      pipeline_options = std::move(pipeline_options),
                      need_to_merge_back,
                      tasm_runner = runners_.GetTASMTaskRunner().get(),
                      weak_ui_queue =
                          std::weak_ptr<shell::DynamicUIOperationQueue>(
                              ui_operation_queue_),
                      current_strategy = current_strategy_,
                      &need_wait_for_merge = need_wait_for_merge_,
                      &tasm_merge_cv = tasm_merge_cv_](auto& engine) mutable {
    engine->LoadTemplate(url, std::move(source), template_data,
                         std::move(pipeline_options));
    if (need_to_merge_back) {
      // FIXME(heshan,zhixuan,liting):After each engine_actor's task is
      // completed, the afterInvoke() is executed.Within this
      // function, the flush() of the ui_queue is called on the TASM
      // thread, while the transfer() of the ui_queue is called on the UI
      // thread at the same time.That can result in mutiple threads to
      // reading and writing to the same variable.
      //
      // To avoid this issue,
      // tasks are now posted by tasm_runner to avoid running flush() and
      // Transfer() at the same time.
      //
      // We need refactor this code in the future.
      tasm_runner->PostTask([tasm_runner, weak_ui_queue, current_strategy,
                             &need_wait_for_merge, &tasm_merge_cv]() {
        fml::MessageLoopTaskQueues::GetInstance()->Merge(
            base::UIThread::GetRunner()->GetTaskQueueId(),
            tasm_runner->GetTaskQueueId());
        need_wait_for_merge = false;
        tasm_merge_cv.notify_all();
        LOGI(
            "Engine thread is merged backed to ui thread, engine task runner "
            "id::"
            << tasm_runner->GetTaskQueueId());
        base::UIThread::GetRunner()->PostEmergencyTask([weak_ui_queue,
                                                        current_strategy] {
          if (auto ui_queue = weak_ui_queue.lock()) {
            ui_queue->Transfer(current_strategy);
            LOGI("UI op queue back to thread strategy:" << current_strategy);
          }
        });
      });
    }
  });

  RegisterNotificationCallbacks();
}

void LynxShell::LoadTemplateBundle(
    const std::string& url, tasm::LynxTemplateBundle template_bundle,
    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  SetUrl(url);
  ResetShouldSendEventToMainThread();

  // TODO(zhangkaijie.9): remove pipeline_option and create it in TemplateRender
  if (!pipeline_options) {
    pipeline_options = std::make_shared<tasm::PipelineOptions>();
    pipeline_options->need_timestamps = true;
    pipeline_options->pipeline_origin = tasm::timing::kLoadBundle;
    OnPipelineStart(pipeline_options->pipeline_id,
                    pipeline_options->pipeline_origin,
                    pipeline_options->pipeline_start_timestamp);
  }

  ResetNativeUpdateDataOrderForLoad(pipeline_options);

  EnsureTemplateDataThreadSafe(template_data);
  engine_actor_->Act(
      [url, template_bundle = std::move(template_bundle), template_data,
       pipeline_options = std::move(pipeline_options)](auto& engine) mutable {
        engine->LoadTemplateBundle(url, std::move(template_bundle),
                                   template_data, std::move(pipeline_options));
      });

  RegisterNotificationCallbacks();
}

void LynxShell::RegisterNotificationCallbacks() {
  if (!memory_pressure_callback_) {
    memory_pressure_callback_ = std::make_unique<base::NotificationCallback>(
        base::NotificationCallback::CallbackList{
            {tasm::performance::kUIMemoryRefreshNotification,
             [id = instance_id_, facade = facade_actor_](const std::string&,
                                                         intptr_t target) {
               if (target == id) {
                 // Notify is synchronous; collect outside the notification
                 // center lock on this instance's UI runner.
                 facade->ActAsync(
                     [id](auto& ui) { ui->RequestUIMemoryRefresh(id); });
               }
             }},
            {base::MEMORY_PRESSURE_NOTIFICATION,
             [engine_actor = engine_actor_](const std::string& tag,
                                            intptr_t data) {
               auto level = static_cast<base::MemoryPressureLevel>(data);
               engine_actor->Act([level](auto& engine) {
                 TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_TRIGGER_VM_GC);
                 engine->TriggerVmGC();

                 auto core_event = fml::MakeRefCounted<runtime::MessageEvent>(
                     runtime::kMessageEventTypeOnLowMemory,
                     runtime::ContextProxy::Type::kNative,
                     runtime::ContextProxy::Type::kCoreContext,
                     std::make_unique<pub::ValueImplLepus>(
                         lepus::Value(static_cast<int>(level))));
                 (void)engine->DispatchMessageEvent(std::move(core_event));

                 auto js_event = fml::MakeRefCounted<runtime::MessageEvent>(
                     runtime::kMessageEventTypeOnLowMemory,
                     runtime::ContextProxy::Type::kNative,
                     runtime::ContextProxy::Type::kJSContext,
                     std::make_unique<pub::ValueImplLepus>(
                         lepus::Value(static_cast<int>(level))));
                 (void)engine->DispatchMessageEvent(std::move(js_event));
               });
             }}
#if ENABLE_TRACE_PERFETTO
            ,
            {runtime::kTakeVMSnapshotByUrl,
             [this](const std::string& tag, [[maybe_unused]] intptr_t data) {
               intptr_t* payload = reinterpret_cast<intptr_t*>(data);
               const char* url = reinterpret_cast<const char*>(payload[0]);
               if (this->url_ != url) {
                 return;
               }
               const char* type = reinterpret_cast<const char*>(payload[1]);
               if (std::strncmp(type, "bts_", 4) == 0) {
                 if (!this->runtime_actor_) {
                   LOGE("No runtime actor");
                   return;
                 }
                 runtime_actor_->Act([instance_id = instance_id_,
                                      type = std::string(type)](auto& rt) {
                   if (!rt) return;
                   auto bts_js_executor = rt->GetJSExecutor();
                   if (bts_js_executor) {
                     auto bts_rt = bts_js_executor->GetJSRuntime().Lock();
                     if (bts_rt) {
                       auto context = bts_rt->getSharedContext();
                       if (!context) {
                         LOGE("No context for BTS snapshot");
                         return;
                       }
                       int32_t slot = fml::JSMemoryTrackSlotType::Unknown;
                       if (type == "bts_page") {
                         slot = fml::MessageLoop::GetCurrent()
                                    .GetTaskRunner()
                                    ->GetInstanceMemorySlot(instance_id);
                         if (!fml::IsValidInstanceSlot(slot)) {
                           LOGE("No valid memory slot for instance");
                           return;
                         }
                       }
                       intptr_t payload[4] = {
                           reinterpret_cast<intptr_t>(context.get()),
                           reinterpret_cast<intptr_t>(type.c_str()),
                           instance_id, slot};
                       base::NotificationCallback::Notify(
                           runtime::kBTSTakeVMSnapshot,
                           reinterpret_cast<intptr_t>(payload));
                     }
                   }
                 });
               } else if (std::strcmp(type, "mts") == 0) {
                 this->engine_actor_->Act([&](auto& engine) {
                   auto default_entry = engine->GetTasm()->FindTemplateEntry(
                       tasm::DEFAULT_ENTRY_NAME);
                   if (default_entry) {
                     auto mts_vm = default_entry->GetVm();
                     if (mts_vm) {
                       std::string identifier =
                           "mts_instance/" + std::to_string(this->instance_id_);
                       intptr_t payload[2] = {
                           reinterpret_cast<intptr_t>(mts_vm->GetMTSContext()),
                           reinterpret_cast<intptr_t>(identifier.c_str())};
                       base::NotificationCallback::Notify(
                           runtime::kMTSTakeVMSnapshot,
                           reinterpret_cast<intptr_t>(payload));
                     }
                   }
                 });
               }
             }},
            {LYNX_ON_TRACE_BEGIN_NOTIFICATION,
             [this](const std::string& tag, [[maybe_unused]] intptr_t data) {
               // Add trace record to supplement information about pages that
               // existed before the trace started.
               if (this->perf_controller_actor_) {
                 this->perf_controller_actor_->ActAsync([](auto& performance) {
                   performance->GetMemoryMonitor().OnTraceBegin();
                 });
               }

               this->engine_actor_->Act([&](auto& engine) {
                 auto default_entry = engine->GetTasm()->FindTemplateEntry(
                     tasm::DEFAULT_ENTRY_NAME);
                 if (default_entry) {
                   auto mts_vm = default_entry->GetVm();
                   if (mts_vm) {
                     TRACE_EVENT_INSTANT(
                         LYNX_TRACE_CATEGORY, LYNX_PAGE_USES_MTS_VM,
                         "instance_id", this->instance_id_, "url", this->url_,
                         "desc",
                         mts_vm->GetMTSContext()->GetDebugDescription());
                     base::NotificationCallback::Notify(
                         runtime::kMTSReportMemoryInfo, 0);
                   }
                 }
               });
               if (this->runtime_actor_) {
                 this->runtime_actor_->Act([&](auto& rt) {
                   const auto& group_id = rt->GetGroupId();
                   auto bts_js_executor = rt->GetJSExecutor();
                   if (bts_js_executor) {
                     auto bts_rt = bts_js_executor->GetJSRuntime().Lock();
                     if (bts_rt) {
                       TRACE_EVENT_INSTANT(
                           LYNX_TRACE_CATEGORY, LYNX_PAGE_USES_BTS_VM,
                           "group_id", group_id, "monitoring_group_label",
                           bts_rt->getMonitoringGroupLabel(), "instance_id",
                           this->instance_id_, "url", this->url_, "desc",
                           bts_rt->getSharedVM()->GetDebugDescription(), "ptr",
                           bts_rt->getSharedVM().get(), "slot",
                           fml::MessageLoop::GetCurrent()
                               .GetTaskRunner()
                               ->GetCurrentAllocSlot());
                       base::NotificationCallback::Notify(
                           runtime::kBTSReportMemoryInfo, 0);
                     }
                   }
                 });
               }
             }}
#endif
        });
  }
}

void LynxShell::LoadLynxML(
    const std::string& url, std::string source,
    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  SetUrl(url);
  if (!pipeline_options) {
    pipeline_options = std::make_shared<tasm::PipelineOptions>();
    pipeline_options->need_timestamps = true;
    pipeline_options->pipeline_origin = tasm::timing::kLoadBundle;
    OnPipelineStart(pipeline_options->pipeline_id,
                    pipeline_options->pipeline_origin,
                    pipeline_options->pipeline_start_timestamp);
  }

  EnsureTemplateDataThreadSafe(template_data);
  engine_actor_->Act(
      [url, source = std::move(source), template_data,
       pipeline_options = std::move(pipeline_options)](auto& engine) mutable {
        engine->LoadLynxML(url, std::move(source), template_data,
                           std::move(pipeline_options));
      });

  RegisterNotificationCallbacks();
}

void LynxShell::MarkDirty() {
  if (IsDestroyed()) {
    return;
  }
  ui_operation_queue_->MarkDirty();
}

void LynxShell::Flush() {
  if (IsDestroyed()) {
    return;
  }
  ui_operation_queue_->Flush();
}

void LynxShell::ForceFlush() {
  if (IsDestroyed()) {
    return;
  }
  ui_operation_queue_->ForceFlush();
}

void LynxShell::SetEnableUIFlush(bool enable_ui_flush) {
  if (IsDestroyed()) {
    return;
  }
  LOGI("LynxShell SetEnableUIFlush:" << enable_ui_flush);
  ui_operation_queue_->SetEnableFlush(enable_ui_flush);
  SetAnimationsPending(!enable_ui_flush);
}

void LynxShell::SetContextHasAttached() {
  engine_actor_->Act([](auto& engine) { engine->SetContextHasAttached(); });
};

void LynxShell::LoadSSRData(
    const std::string& url, std::vector<uint8_t> source,
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  SetUrl(url);
  tasm::report::EventTracker::UpdateGenericInfo(instance_id_, "enable_ssr",
                                                int64_t{1});
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->need_timestamps = true;
  // TODO(kechenglong): should find a better pipeline_origin name?
  pipeline_options->pipeline_origin = tasm::timing::kLoadSSRData;
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);
  hydration_pending_ = true;
  EnsureTemplateDataThreadSafe(template_data);
  engine_actor_->Act(
      [source = std::move(source), template_data,
       pipeline_options = std::move(pipeline_options)](auto& engine) mutable {
        engine->LoadSSRData(std::move(source), template_data,
                            std::move(pipeline_options));
      });

  RegisterNotificationCallbacks();
}

void LynxShell::UpdateDataByParsedData(
    const std::shared_ptr<tasm::TemplateData>& data, bool is_reuse_engine) {
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->is_reuse_engine = is_reuse_engine;
  if (is_reuse_engine) {
    pipeline_options->pipeline_origin = tasm::timing::kLoadBundle;
    pipeline_options->need_timestamps = true;
  } else {
    pipeline_options->pipeline_origin = tasm::timing::kUpdateTriggeredByNative;
  }
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);
  if (is_reuse_engine) {
    // A reused engine skips LoadTemplate. The remaining setup stages, including
    // loadBackground and paintEnd, are collected by the existing pipeline.
    SetTiming(pipeline_options->pipeline_start_timestamp,
              tasm::timing::kLoadBundleStart, pipeline_options->pipeline_id);
    SetTiming(pipeline_options->pipeline_start_timestamp,
              tasm::timing::kLoadBundleEnd, pipeline_options->pipeline_id);
  }

  EnsureTemplateDataThreadSafe(data);
  auto order = ui_operation_queue_->UpdateNativeUpdateDataOrder();
  engine_actor_->Act([data, order,
                      pipeline_options =
                          std::move(pipeline_options)](auto& engine) mutable {
    engine->UpdateDataByParsedData(data, order, std::move(pipeline_options));
  });
}

void LynxShell::UpdateMetaData(const std::shared_ptr<tasm::TemplateData>& data,
                               const lepus::Value& global_props,
                               LynxUpdateMode update_mode) {
  RECORD(UpdateMetaData, GetLogContextSnapshot(), data, global_props,
         reinterpret_cast<int64_t>(this));
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = tasm::timing::kUpdateTriggeredByNative;
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);
  EnsureTemplateDataThreadSafe(data);
  auto global_props_thread_safe = EnsureGlobalPropsThreadSafe(global_props);
  auto order = ui_operation_queue_->UpdateNativeUpdateDataOrder();
  engine_actor_->Act(
      [data, global_props_thread_safe, order, update_mode,
       pipeline_options = std::move(pipeline_options)](auto& engine) {
        engine->UpdateMetaData(data, global_props_thread_safe, order,
                               update_mode, std::move(pipeline_options));
      });
}

void LynxShell::ResetDataByParsedData(
    const std::shared_ptr<tasm::TemplateData>& data) {
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = tasm::timing::kUpdateTriggeredByNative;
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);

  EnsureTemplateDataThreadSafe(data);
  auto order = ui_operation_queue_->UpdateNativeUpdateDataOrder();
  engine_actor_->Act(
      [data, order,
       pipeline_options = std::move(pipeline_options)](auto& engine) {
        engine->ResetDataByParsedData(data, order, std::move(pipeline_options));
      });
}

void LynxShell::SetSessionStorageItem(
    const std::string& key, const std::shared_ptr<tasm::TemplateData>& data) {
  engine_actor_->Act([key, data](auto& engine) {
    engine->SetClientSessionStorage(std::move(key), data->GetValue());
  });
}

void LynxShell::GetSessionStorageItem(
    const std::string& key, std::unique_ptr<shell::PlatformCallBack> callback) {
  auto callback_holder = facade_actor_->ActSync(
      [callback = std::move(callback)](auto& facade) mutable {
        return facade->CreatePlatformCallBackHolder(std::move(callback));
      });
  engine_actor_->Act([key, callback_holder = std::move(callback_holder)](
                         auto& engine) mutable {
    engine->GetClientSessionStorage(key, std::move(callback_holder));
  });
}

int32_t LynxShell::SubscribeSessionStorage(
    const std::string& key, std::unique_ptr<shell::PlatformCallBack> callback) {
  auto callback_holder = facade_actor_->ActSync(
      [callback = std::move(callback)](auto& facade) mutable {
        return facade->CreatePlatformCallBackHolder(std::move(callback));
      });
  int32_t id = callback_holder->id();
  engine_actor_->Act([key, callback_holder = std::move(callback_holder)](
                         auto& engine) mutable {
    engine->SubscribeClientSessionStorage(key, std::move(callback_holder));
  });
  return id;
}

void LynxShell::UnSubscribeSessionStorage(const std::string& key,
                                          double callback_id) {
  engine_actor_->Act([key, callback_id](auto& engine) {
    engine->UnsubscribeClientSessionStorage(std::move(key), callback_id);
  });
}

void LynxShell::ReloadTemplate(
    const std::shared_ptr<tasm::TemplateData>& data,
    std::shared_ptr<tasm::PipelineOptions> pipeline_options,
    const lepus::Value& global_props) {
  // TODO(zhangkaijie.9): remove pipeline_option and create it in TemplateRender
  if (!pipeline_options) {
    ResetTimingBeforeReload();
    pipeline_options = std::make_shared<tasm::PipelineOptions>();
    pipeline_options->need_timestamps = true;
    pipeline_options->is_reload_template = true;
    pipeline_options->pipeline_origin = tasm::timing::kReloadBundleFromNative;
    OnPipelineStart(pipeline_options->pipeline_id,
                    pipeline_options->pipeline_origin,
                    pipeline_options->pipeline_start_timestamp);
  }

  EnsureTemplateDataThreadSafe(data);
  auto global_props_thread_safe = EnsureGlobalPropsThreadSafe(global_props);
  auto order = ui_operation_queue_->UpdateNativeUpdateDataOrder();
  engine_actor_->Act(
      [data, global_props_thread_safe, order,
       pipeline_options = std::move(pipeline_options)](auto& engine) {
        engine->ReloadTemplate(data, global_props_thread_safe, order,
                               std::move(pipeline_options));
      });
}

void LynxShell::UpdateConfig(const lepus::Value& config) {
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = tasm::timing::kUpdateTriggeredByNative;
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);
  engine_actor_->Act(
      [config, pipeline_options = std::move(pipeline_options)](auto& engine) {
        engine->UpdateConfig(config, std::move(pipeline_options));
      });
}

void LynxShell::UpdateGlobalProps(const lepus::Value& global_props) {
  auto pipeline_options = std::make_shared<tasm::PipelineOptions>();
  pipeline_options->pipeline_origin = tasm::timing::kUpdateGlobalProps;
  OnPipelineStart(pipeline_options->pipeline_id,
                  pipeline_options->pipeline_origin,
                  pipeline_options->pipeline_start_timestamp);
  auto global_props_thread_safe = EnsureGlobalPropsThreadSafe(global_props);
  engine_actor_->Act(
      [global_props_thread_safe,
       pipeline_options = std::move(pipeline_options)](auto& engine) {
        engine->UpdateGlobalProps(global_props_thread_safe,
                                  std::move(pipeline_options));
      });
}

void LynxShell::UpdateViewport(float width, int32_t width_mode, float height,
                               int32_t height_mode, bool need_layout) {
  RECORD(ViewPort, GetLogContextSnapshot(), height_mode, width_mode, height,
         width, height, width, tasm::Config::pixelRatio(),
         reinterpret_cast<int64_t>(this));
  TRACE_EVENT_INSTANT(
      LYNX_TRACE_CATEGORY, LYNX_SHELL_UPDATE_VIEWPORT,
      [&](lynx::perfetto::EventContext ctx) {
        std::string view_port_info_str =
            base::FormatString("size: %.1f, %.1f; mode: %d, %d", width, height,
                               width_mode, height_mode);
        ctx.event()->add_debug_annotations("viewport", view_port_info_str);
      });
  engine_actor_->Act([width, width_mode, height, height_mode,
                      need_layout](auto& engine) {
    engine->UpdateViewport(width, width_mode, height, height_mode, need_layout);
  });
}

void LynxShell::UpdateScreenMetrics(float width, float height,
                                    float device_pixel_ratio) {
  engine_actor_->Act([runtime_actor = runtime_actor_, width, height,
                      device_pixel_ratio](auto& engine) {
    float prev_device_pixel_ratio = engine->GetTasm()->GetDevicePixelRatio();
    engine->UpdateScreenMetrics(width, height, device_pixel_ratio);

    // update BTS `SystemInfo.pixelRatio` if needed
    if (prev_device_pixel_ratio != device_pixel_ratio && runtime_actor) {
      runtime_actor->ActAsync([device_pixel_ratio](auto& runtime) {
        std::string js_str =
            base::FormatString("SystemInfo.pixelRatio=%f;", device_pixel_ratio);
        runtime->EvaluateScript(tasm::kGlobalLynx, std::move(js_str),
                                runtime::js::ApiCallBack());
      });
    }
  });
}

void LynxShell::UpdateFontScale(float scale) {
  engine_actor_->Act([scale](auto& engine) { engine->UpdateFontScale(scale); });
}

void LynxShell::UpdateColorScheme(int scheme, bool use_act_lite) {
  auto update_color_scheme = [scheme](auto& engine) {
    engine->UpdateColorScheme(scheme);
  };
  if (use_act_lite) {
    engine_actor_->ActLite(std::move(update_color_scheme));
  } else {
    engine_actor_->Act(std::move(update_color_scheme));
  }
}

void LynxShell::SetFontScale(float scale) {
  engine_actor_->ActLite(
      [scale](auto& engine) { engine->SetFontScale(scale); });
}

void LynxShell::SetPlatformConfig(std::string platform_config_json_string) {
  engine_actor_->Act([json_string = std::move(platform_config_json_string)](
                         auto& engine) mutable {
    engine->SetPlatformConfig(std::move(json_string));
  });
}

void LynxShell::SyncFetchLayoutResult() {
  if (layout_result_manager_ == nullptr) {
    engine_actor_->Act([](auto& engine) { engine->SyncFetchLayoutResult(); });
    return;
  }

  // TODO(klaxxi): Merge the similar logic with that in method
  // LayoutImmediatelyWithUpdatedViewport.
  DCHECK(runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  DCHECK(runners_.GetTASMTaskRunner()->RunsTasksOnCurrentThread());
  DCHECK(!runners_.GetLayoutTaskRunner()->RunsTasksOnCurrentThread());

  auto layout_runner = runners_.GetLayoutTaskRunner();
  auto layout_loop = layout_runner->GetLoop();

  auto ui_loop = runners_.GetUITaskRunner()->GetLoop();

  // First, consume all potentially pending onLayoutAfter tasks,
  // as ResumeLayout does not necessarily retrigger the layout afterward,
  // also ensuring proper sequencing.
  layout_result_manager_->RunOnLayoutAfterTasks();

  // Second, pause the layout to prevent multiple layout triggers
  // while consuming pending tasks in the layout queue.
  layout_actor_->Impl()->PauseLayout();

  // Third, bind the layout queue to the current thread and
  // clear all pending tasks in the layout queue.
  layout_runner->Bind(ui_loop, true);

  // Fourth, resume the layout.
  // If there is a pending layout, it will be retriggered here.
  layout_actor_->Impl()->ResumeLayout();

  // Fifth, rebind the layout queue to the background thread.
  layout_runner->UnBind();

  layout_loop->PostTask(
      [layout_runner, layout_loop]() { layout_runner->Bind(layout_loop); },
      fml::TimePoint::Now(), fml::TaskSourceGrade::kEmergency);
}

void LynxShell::LayoutImmediatelyWithUpdatedViewport(float width,
                                                     int32_t width_mode,
                                                     float height,
                                                     int32_t height_mode) {
  DCHECK(layout_result_manager_ != nullptr);

  DCHECK(runners_.GetUITaskRunner()->RunsTasksOnCurrentThread());
  DCHECK(runners_.GetTASMTaskRunner()->RunsTasksOnCurrentThread());
  DCHECK(!runners_.GetLayoutTaskRunner()->RunsTasksOnCurrentThread());

  auto layout_runner = runners_.GetLayoutTaskRunner();
  auto layout_loop = layout_runner->GetLoop();

  auto ui_loop = runners_.GetUITaskRunner()->GetLoop();

  // First, consume all potentially pending onLayoutAfter tasks,
  // as ResumeLayout does not necessarily retrigger the layout afterward,
  // also ensuring proper sequencing.
  layout_result_manager_->RunOnLayoutAfterTasks();

  // Second, pause the layout, as a layout must always be retriggered
  // after updateViewport, making any layout triggered while consuming
  // pending tasks in the layout queue redundant.
  layout_actor_->Impl()->PauseLayout();

  // Third, bind the layout queue to the current thread and
  // clear all pending tasks in the layout queue.
  layout_runner->Bind(ui_loop, true);

  // Fourth, update the viewport and resume the layout,
  // which will retrigger the layout here.
  UpdateViewport(width, width_mode, height, height_mode);

  layout_actor_->Impl()->ResumeLayout();

  // Fifth, rebind the layout queue to the background thread.
  layout_runner->UnBind();

  layout_loop->PostTask(
      [layout_runner, layout_loop]() { layout_runner->Bind(layout_loop); },
      fml::TimePoint::Now(), fml::TaskSourceGrade::kEmergency);
}

void LynxShell::SendCustomEvent(const std::string& name, int32_t tag,
                                const lepus::Value& params,
                                const std::string& params_name) {
  engine_actor_->Act([name, tag, params, params_name](auto& engine) {
    engine->SendCustomEvent(name, tag, params, params_name);
  });
}

void LynxShell::SendGestureEvent(int32_t tag, int32_t gesture_id,
                                 std::string name, const lepus::Value& params) {
  engine_actor_->Act([tag, gesture_id, name, params](auto& engine) {
    engine->SendGestureEvent(tag, gesture_id, name, params);
  });
}

void LynxShell::SendTouchEvent(const std::string& name, int32_t tag, float x,
                               float y, float client_x, float client_y,
                               float page_x, float page_y) {
  tasm::EventInfo info(tag, x, y, client_x, client_y, page_x, page_y);
  engine_actor_->Act([name, info = std::move(info)](auto& engine) mutable {
    (void)engine->SendTouchEvent(name, info);
  });
}

void LynxShell::SendBubbleEvent(const std::string& name, int32_t tag,
                                lepus::DictionaryPtr dict) {
  engine_actor_->Act([name, tag, &dict](auto& engine) {
    engine->SendBubbleEvent(name, tag, dict);
  });
}

void LynxShell::SendSsrGlobalEvent(const std::string& name,
                                   const lepus_value& params) {
  if (!runtime_actor_) {
    return;
  }
  runtime_actor_->ActAsync([name, params](auto& runtime) {
    runtime->SendSsrGlobalEvent(name, params);
  });
}

bool LynxShell::MayHaveMTSGlobalEventListener(const std::string& name) const {
  if (!engine_actor_->CanRunNow()) {
    return true;
  }
  return FindMTSGlobalEventTarget(engine_actor_->Impl(), name) != nullptr;
}

void LynxShell::SendGlobalEventToMTS(const std::string& name,
                                     const lepus_value& params) {
  DispatchGlobalEventToMTS(*engine_actor_, name, [params]() {
    return lepus_value::ShallowCopy(params);
  });
}

void LynxShell::SendGlobalEventToMTS(
    const std::string& name, base::MoveOnlyClosure<lepus_value> make_params) {
  DispatchGlobalEventToMTS(*engine_actor_, name, std::move(make_params));
}

void LynxShell::SendGlobalEventToLepus(const std::string& name,
                                       const lepus_value& params) {
  engine_actor_->Act([name, params](auto& engine) {
    engine->SendGlobalEventToLepus(name, params);
  });
}

void LynxShell::TriggerEventBus(const std::string& name,
                                const lepus_value& params) {
  engine_actor_->Act(
      [name, params](auto& engine) { engine->TriggerEventBus(name, params); });
}

std::unique_ptr<lepus_value> LynxShell::GetCurrentData() {
  return engine_actor_->ActSync(
      [](auto& engine) { return engine->GetCurrentData(); });
}

const lepus::Value LynxShell::GetPageDataByKey(std::vector<std::string> keys) {
  return engine_actor_->ActSync([keys = std::move(keys)](auto& engine) mutable {
    return engine->GetPageDataByKey(std::move(keys));
  });
}

void LynxShell::GetPageDataByKeyAsync(
    std::vector<std::string> keys, std::unique_ptr<PlatformCallBack> callback) {
  if (!callback) {
    return;
  }
  if (IsDestroyed() || engine_actor_ == nullptr) {
    callback->InvokeWithValue(lepus::Value());
    return;
  }
  engine_actor_->Act([keys = std::move(keys),
                      callback = std::move(callback)](auto& engine) mutable {
    callback->InvokeWithValue(engine->GetPageDataByKey(std::move(keys)));
  });
}

// TODO(heshan): change this method to be private
tasm::ListNode* LynxShell::GetListNode(int32_t tag) {
  // ensure on engine thread
  DCHECK(engine_actor_->CanRunNow());

  return engine_actor_->Impl()->GetListNode(tag);
}

void LynxShell::RenderListChild(int32_t tag, uint32_t index,
                                int64_t operation_id) {
  auto* list_node = GetListNode(tag);
  if (list_node != nullptr) {
    list_node->RenderComponentAtIndex(index, operation_id);
  }
}

void LynxShell::UpdateListChild(int32_t tag, uint32_t sign, uint32_t index,
                                int64_t operation_id) {
  auto* list_node = GetListNode(tag);
  if (list_node != nullptr) {
    list_node->UpdateComponent(sign, index, operation_id);
  }
}

void LynxShell::RemoveListChild(int32_t tag, uint32_t sign) {
  auto* list_node = GetListNode(tag);
  if (list_node != nullptr) {
    list_node->RemoveComponent(sign);
  }
}

int32_t LynxShell::ObtainListChild(int32_t tag, uint32_t index,
                                   int64_t operation_id,
                                   bool enable_reuse_notification) {
  auto* list_node = GetListNode(tag);
  if (list_node == nullptr) {
    return -1;
  }
  return list_node->ComponentAtIndex(index, operation_id,
                                     enable_reuse_notification);
}

void LynxShell::RecycleListChild(int32_t tag, uint32_t sign) {
  auto* list_node = GetListNode(tag);
  if (list_node != nullptr) {
    list_node->EnqueueComponent(sign);
  }
}

void LynxShell::ScrollByListContainer(int32_t tag, float offset_x,
                                      float offset_y, float original_x,
                                      float original_y) {
  engine_actor_->Act(
      [tag, offset_x, offset_y, original_x, original_y](auto& engine) {
        engine->ScrollByListContainer(tag, offset_x, offset_y, original_x,
                                      original_y);
      });
}

void LynxShell::ScrollToPosition(int32_t tag, int index, float offset,
                                 int align, bool smooth) {
  engine_actor_->Act([tag, index, offset, align, smooth](auto& engine) {
    engine->ScrollToPosition(tag, index, offset, align, smooth);
  });
}

void LynxShell::ScrollStopped(int32_t tag) {
  engine_actor_->Act([tag](auto& engine) { engine->ScrollStopped(tag); });
}

void LynxShell::AssembleListPlatformInfo(
    int32_t tag, base::MoveOnlyClosure<void, tasm::ListNode*> assembler) {
  auto* list_node = GetListNode(tag);
  if (list_node != nullptr) {
    assembler(list_node);
  }
}

// TODO(heshan): For auto concurrency, add a sub-queue to process async tasks of
// the list. This will prevent dirty data caused by client update data
// triggering list rendering.
void LynxShell::LoadListNode(int32_t tag, uint32_t index, int64_t operationId,
                             bool enable_reuse_notification) {
  engine_actor_->ActAsync([tag, index, operationId,
                           enable_reuse_notification](auto& engine) {
    tasm::ListNode* listNode = engine->GetListNode(tag);
    if (listNode) {
      listNode->ComponentAtIndex(index, operationId, enable_reuse_notification);
    }
  });
}

void LynxShell::EnqueueListNode(int32_t tag, uint32_t component_tag) {
  engine_actor_->ActAsync([tag, component_tag](auto& engine) {
    tasm::ListNode* listNode = engine->GetListNode(tag);
    if (listNode) {
      listNode->EnqueueComponent(component_tag);
    }
  });
}

void LynxShell::SetElementVsyncPaused(bool paused) {
  if (IsDestroyed() || !engine_actor_) {
    return;
  }
  engine_actor_->Act([paused](auto& engine) {
    if (auto* tasm = engine->GetTasm()) {
      tasm->SetElementVsyncPaused(paused);
    }
  });
}

void LynxShell::OnEnterForeground() {
  if (IsDestroyed()) {
    return;
  }
  SetElementVsyncPaused(false);
  if (app_state_ == AppState::kForeground) {
    return;
  }
  app_state_ = AppState::kForeground;
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeOnAppEnterForeground,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value()));
  tasm_mediator_->DispatchMessageEvent(std::move(event));
  if (engine_actor_) {
    engine_actor_->Act([](auto& engine) {
      auto* tasm = engine->GetTasm();
      if (!tasm || !tasm->ShouldSendEventToMainThread()) {
        return;
      }
      auto lepus_event = fml::MakeRefCounted<runtime::MessageEvent>(
          runtime::kMessageEventTypeOnAppEnterForeground,
          runtime::ContextProxy::Type::kNative,
          runtime::ContextProxy::Type::kCoreContext,
          std::make_unique<pub::ValueImplLepus>(lepus::Value()));
      engine->OnReceiveMessageEvent(std::move(lepus_event));
    });
  }
}

void LynxShell::OnEnterBackground() {
  if (IsDestroyed()) {
    return;
  }
  SetElementVsyncPaused(true);
  if (app_state_ == AppState::kBackground) {
    return;
  }
  app_state_ = AppState::kBackground;
  auto event = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::kMessageEventTypeOnAppEnterBackground,
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(lepus::Value()));
  tasm_mediator_->DispatchMessageEvent(std::move(event));
  if (engine_actor_) {
    engine_actor_->Act([](auto& engine) {
      auto* tasm = engine->GetTasm();
      if (!tasm || !tasm->ShouldSendEventToMainThread()) {
        return;
      }
      auto lepus_event = fml::MakeRefCounted<runtime::MessageEvent>(
          runtime::kMessageEventTypeOnAppEnterBackground,
          runtime::ContextProxy::Type::kNative,
          runtime::ContextProxy::Type::kCoreContext,
          std::make_unique<pub::ValueImplLepus>(lepus::Value()));
      engine->OnReceiveMessageEvent(std::move(lepus_event));
    });
  }
}

void LynxShell::Pause() { SetPaused(true); }

void LynxShell::Resume() { SetPaused(false); }

void LynxShell::SetPaused(bool paused) {
  if (IsDestroyed() || paused_ == paused) {
    return;
  }
  LOGI("LynxShell::SetPaused, paused: " << paused << " this:" << this);
  paused_ = paused;
  if (engine_actor_) {
    engine_actor_->Act([paused](auto& engine) { engine->SetPaused(paused); });
  }
  if (runtime_actor_) {
    runtime_actor_->Act(
        [paused](auto& runtime) { runtime->SetPaused(paused); });
  }
}

void LynxShell::UpdateI18nResource(const std::string& key,
                                   const std::string& new_data) {
  engine_actor_->Act([key, new_data](auto& engine) {
    engine->UpdateI18nResource(key, new_data);
  });
}

std::unordered_map<std::string, std::string> LynxShell::GetAllJsSource() {
  return engine_actor_->ActSync(
      [](auto& engine) { return engine->GetAllJsSource(); });
}

void LynxShell::GetAllJsSourceAsync(
    std::unique_ptr<PlatformCallBack> callback) {
  if (!callback) {
    return;
  }
  if (IsDestroyed() || engine_actor_ == nullptr) {
    callback->InvokeWithValue(lepus::Value(lepus::Dictionary::Create()));
    return;
  }
  engine_actor_->Act([callback = std::move(callback)](auto& engine) mutable {
    auto source = engine->GetAllJsSource();
    auto dict = lepus::Dictionary::Create();
    for (const auto& [key, value] : source) {
      dict->SetValue(base::String(key), lepus::Value(base::String(value)));
    }
    callback->InvokeWithValue(lepus::Value(std::move(dict)));
  });
}

void LynxShell::TakeHeapSnapshot(std::string output_path,
                                 runtime::HeapSnapshotCallback callback,
                                 const std::string& type) {
  auto request = std::make_unique<runtime::HeapSnapshotRequest>(
      std::move(output_path), std::move(callback));
  if (type != "mts" && type != "bts_page" && type != "bts_vm") {
    request->Fail("Invalid type");
    return;
  }
  if (IsDestroyed()) {
    request->Fail("View destroyed");
    return;
  }
  if (type == "mts") {
    if (!engine_actor_) {
      request->Fail("MTS unavailable");
      return;
    }
    engine_actor_->ActAsync([request = std::move(request)](auto& engine) {
      auto entry =
          engine->GetTasm()->FindTemplateEntry(tasm::DEFAULT_ENTRY_NAME);
      auto vm = entry ? entry->GetVm() : nullptr;
      auto* context = vm ? vm->GetMTSContext() : nullptr;
      if (!context) {
        request->Fail("MTS unavailable");
        return;
      }
      const char* error = nullptr;
      auto snapshot = context->TakeHeapSnapshot(error);
      request->Finish(std::move(snapshot), error);
    });
  } else {
    if (!enable_runtime_ || !runtime_actor_) {
      request->Fail("BTS unavailable");
      return;
    }
    runtime_actor_->ActAsync([request = std::move(request),
                              page_only = type == "bts_page"](auto& runtime) {
      const char* error = nullptr;
      auto snapshot = runtime->TakeHeapSnapshot(page_only, error);
      request->Finish(std::move(snapshot), error);
    });
  }
}

void LynxShell::GetLynxElementRootSignAsync(
    std::unique_ptr<shell::PlatformCallBack> callback) {
  if (!callback) {
    return;
  }
  auto callback_holder = facade_actor_->ActSync(
      [callback = std::move(callback)](auto& facade) mutable {
        return facade->CreatePlatformCallBackHolder(std::move(callback));
      });
  if (IsDestroyed() || engine_actor_ == nullptr) {
    InvokePlatformCallbackAndRemove(
        facade_actor_, std::move(callback_holder),
        lepus::Value(static_cast<int32_t>(tasm::kInvalidImplId)));
    return;
  }
  auto facade_actor = facade_actor_;
  engine_actor_->Act([facade_actor,
                      callback_holder =
                          std::move(callback_holder)](auto& engine) mutable {
    InvokePlatformCallbackAndRemove(
        facade_actor, std::move(callback_holder),
        lepus::Value(static_cast<int32_t>(engine->GetLynxElementRootSign())));
  });
}

void LynxShell::GetLynxElementTreeAsJSONStringAsync(
    int32_t sign, std::unique_ptr<shell::PlatformCallBack> callback) {
  if (!callback) {
    return;
  }
  auto callback_holder = facade_actor_->ActSync(
      [callback = std::move(callback)](auto& facade) mutable {
        return facade->CreatePlatformCallBackHolder(std::move(callback));
      });
  if (IsDestroyed() || engine_actor_ == nullptr ||
      sign == tasm::kInvalidImplId) {
    InvokePlatformCallbackAndRemove(facade_actor_, std::move(callback_holder),
                                    lepus::Value(""));
    return;
  }
  auto facade_actor = facade_actor_;
  engine_actor_->Act(
      [facade_actor, sign,
       callback_holder = std::move(callback_holder)](auto& engine) mutable {
        InvokePlatformCallbackAndRemove(
            facade_actor, std::move(callback_holder),
            lepus::Value(engine->GetLynxElementTreeAsJSONString(sign)));
      });
}

tasm::TemplateAssembler* LynxShell::GetTasm() {
  return engine_actor_->Impl()->GetTasm();
}

tasm::LynxGetUIResult LynxShell::GetLynxUI(
    const tasm::NodeSelectRoot& root, const tasm::NodeSelectOptions& options) {
  return engine_actor_->Impl()->GetLynxUI(root, options);
}

void LynxShell::RunOnTasmThread(std::function<void(void)>&& task) {
  engine_actor_->Act([task = std::move(task)](auto& engine) { task(); });
}

void LynxShell::AttachEngineToUIThread() {
  RECORD(SwitchEngineFromUIThread, GetLogContextSnapshot(), true,
         reinterpret_cast<int64_t>(this));
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_ATTACH_ENGINE_TO_UI_THREAD);
  if (tasm::LynxEnv::GetInstance().EnableQuickJsThreadChecker()) {
    engine_actor_->ActEmergency([](auto& engine) {
      // To enable MTS runtime tid check;
      engine->GetTasm()->BindMTSRuntimeThread();
    });
  }
  if (engine_thread_switch_) {
    switch (current_strategy_) {
      case base::ThreadStrategyForRendering::MOST_ON_TASM:
        current_strategy_ = base::ThreadStrategyForRendering::ALL_ON_UI;
        break;
      case base::ThreadStrategyForRendering::MULTI_THREADS:
        current_strategy_ = base::ThreadStrategyForRendering::PART_ON_LAYOUT;
        break;
      default:
        return;
    }
    engine_thread_switch_->AttachEngineToUIThread();
    OnThreadStrategyUpdated();
  }
}

void LynxShell::DetachEngineFromUIThread() {
  RECORD(SwitchEngineFromUIThread, GetLogContextSnapshot(), false,
         reinterpret_cast<int64_t>(this));
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_DETACH_ENGINE_TO_UI_THREAD);
  if (tasm::LynxEnv::GetInstance().EnableQuickJsThreadChecker()) {
    engine_actor_->Act([](auto& engine) {
      // To enable MTS runtime tid check;
      engine->GetTasm()->BindMTSRuntimeThread();
    });
  }
  if (engine_thread_switch_) {
    switch (current_strategy_) {
      case base::ThreadStrategyForRendering::ALL_ON_UI:
        current_strategy_ = base::ThreadStrategyForRendering::MOST_ON_TASM;
        break;
      case base::ThreadStrategyForRendering::PART_ON_LAYOUT:
        current_strategy_ = base::ThreadStrategyForRendering::MULTI_THREADS;
        break;
      default:
        return;
    }

    if (!engine_thread_switch_->HasSetEngineLoop()) {
      engine_thread_switch_->SetEngineLoop(runners_.GetTASMLoop());
    }
    engine_thread_switch_->DetachEngineFromUIThread();
    OnThreadStrategyUpdated();
  }
}

void LynxShell::OnThreadStrategyUpdated() {
  UpdateGenericInfoOfThreadMode(instance_id_, current_strategy_);
  runners_.OnThreadStrategyUpdated(current_strategy_);
  if (perf_controller_actor_) {
    perf_controller_actor_->ActAsync(
        [current_strategy = current_strategy_](auto& performance) {
          performance->GetTimingHandler().SetThreadStrategy(current_strategy);
        });
  }
  engine_actor_->Act([current_strategy = current_strategy_](auto& engine) {
    engine->GetTasm()->page_proxy()->element_manager()->SetThreadStrategy(
        current_strategy);
  });
}

uint32_t LynxShell::ThreadStrategy() { return current_strategy_; }

void LynxShell::EnsureTemplateDataThreadSafe(
    const std::shared_ptr<tasm::TemplateData>& template_data) {
  // need clone template data if consumed by tasm thread
  if (template_data != nullptr && !(engine_actor_->CanRunNow())) {
    template_data->CloneValue();
  }
}

lepus::Value LynxShell::EnsureGlobalPropsThreadSafe(
    const lepus::Value& global_props) {
  // need clone global props if consumed by tasm thread
  TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_ENSURE_GLOBAL_PROPS_THREAD_SAFE);
  if (!(engine_actor_->CanRunNow())) {
    return lynx::lepus::Value::Clone(global_props);
  } else {
    return global_props;
  }
}

void LynxShell::PreloadLazyBundles(std::vector<std::string> urls) {
  engine_actor_->Act([urls = std::move(urls)](auto& engine) {
    engine->PreloadLazyBundles(urls);
  });
}

void LynxShell::RegisterLazyBundle(std::string url,
                                   tasm::LynxTemplateBundle bundle) {
  engine_actor_->Act(
      [url = std::move(url), bundle = std::move(bundle)](auto& engine) mutable {
        engine->InsertLynxTemplateBundle(url, std::move(bundle));
      });
}

void LynxShell::SetEnableBytecode(bool enable,
                                  std::string bytecode_source_url) {
  if (!runtime_actor_) {
    return;
  }
  runtime_actor_->ActAsync([enable, bytecode_source_url = std::move(
                                        bytecode_source_url)](auto& runtime) {
    runtime->SetEnableBytecode(enable, bytecode_source_url);
  });
}

void LynxShell::SetPageOptions(const tasm::PageOptions& page_options) {
  engine_actor_->ActLite([page_options](auto& engine) {
    const auto tasm = engine->GetTasm();
    if (tasm) {
      tasm->SetPageOptions(page_options);
    }
  });
  if (runtime_actor_) {
    [[maybe_unused]] uint64_t flow_id = TRACE_FLOW_ID();
    TRACE_EVENT(LYNX_TRACE_CATEGORY, LYNX_SHELL_SET_PAGE_OPTIONS,
                [flow_id](lynx::perfetto::EventContext ctx) {
                  ctx.event()->add_flow_ids(flow_id);
                  ctx.event()->add_debug_annotations(kTaskName,
                                                     kJSTaskSetPageOptions);
                });

    auto enqueue_info =
        tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
    runtime_actor_->Act([page_options, enqueue_info, flow_id](auto& runtime) {
      runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
      (void)flow_id;  // Explicitly reference `flow_id` to suppress the compiler
                      // warning.
      TRACE_EVENT(LYNX_TRACE_CATEGORY, SET_PAGE_OPTIONS,
                  [flow_id](lynx::perfetto::EventContext ctx) {
                    ctx.event()->add_terminating_flow_ids(flow_id);
                  });
      runtime->SetPageOptions(page_options);
    });
  }
  layout_actor_->ActLite(
      [page_options](auto& layout) { layout->SetPageOptions(page_options); });
  ui_operation_queue_->SetPageOptions(page_options);
}

void LynxShell::SetAnimationsPending(bool need_pending_ui_op) {
  engine_actor_->ActLite([need_pending_ui_op](auto& engine) {
    engine->SetAnimationsPending(need_pending_ui_op);
  });
}

void LynxShell::DispatchMessageEvent(fml::RefPtr<runtime::MessageEvent> event) {
  if (event->IsSendingToUIThread()) {
    facade_actor_->Act([event = std::move(event)](auto& facade) mutable {
      facade->OnReceiveMessageEvent(std::move(event));
    });
  } else if (event->IsSendingToCoreThread()) {
    engine_actor_->Act([event = std::move(event)](auto& engine) mutable {
      engine->OnReceiveMessageEvent(std::move(event));
    });
  } else if (event->IsSendingToJSThread()) {
    if (runtime_actor_) {
      auto enqueue_info =
          tasm::performance::JSBlockingMonitor::MarkJSTaskEnqueue();
      runtime_actor_->Act([event = std::move(event),
                           enqueue_info](auto& runtime) mutable {
        runtime->GetDelegate()->AddJSBlockingTime(enqueue_info.enqueue_time);
        runtime->OnReceiveMessageEvent(std::move(event));
      });
    }
  }
}

// Timing related function.
void LynxShell::SetTiming(uint64_t us_timestamp,
                          tasm::timing::TimestampKey timing_key,
                          tasm::PipelineID pipeline_id) const {
  if (!perf_controller_actor_) {
    return;
  }
  perf_controller_actor_->ActAsync(
      [us_timestamp, timing_key = std::move(timing_key),
       pipeline_id = std::move(pipeline_id)](auto& performance) mutable {
        performance->GetTimingHandler().SetTiming(timing_key, us_timestamp,
                                                  pipeline_id);
      });
}

LYNX_EXPORT_FOR_DEVTOOL const lepus::Value LynxShell::GetAllTimingInfo() const {
  if (!perf_controller_actor_) {
    return lepus::Value();
  }
  return perf_controller_actor_->ActSync([](auto& performance) {
    auto all_timing_info = performance->GetTimingHandler().GetAllTimingInfo();
    lepus::Value lepus_all_info =
        pub::ValueUtils::ConvertValueToLepusValue(*all_timing_info);

    return lepus_all_info;
  });
}

LYNX_EXPORT_FOR_DEVTOOL const lepus::Value LynxShell::GetAllPerformanceEntries()
    const {
  if (!perf_controller_actor_) {
    return lepus::Value();
  }
  return perf_controller_actor_->ActSync([](auto& performance) {
    auto all_performance_entries = performance->GetAllPerformanceEntries();
    return pub::ValueUtils::ConvertValueToLepusValue(*all_performance_entries);
  });
}

void LynxShell::SetSSRTimingData(std::string url, uint64_t data_size) const {
  if (!perf_controller_actor_) {
    return;
  }
  perf_controller_actor_->ActAsync(
      [url = std::move(url), data_size](auto& performance) {
        performance->GetTimingHandler().SetSSRTimingData(url, data_size);
      });
}

void LynxShell::ClearPipelineTimingInfo() const {
  if (!perf_controller_actor_) {
    return;
  }
  perf_controller_actor_->ActAsync([](auto& performance) {
    performance->GetTimingHandler().ClearPipelineTimingInfo();
  });
}

void LynxShell::OnPipelineStart(
    const tasm::PipelineID& pipeline_id,
    const tasm::PipelineOrigin& pipeline_origin,
    tasm::timing::TimestampUs pipeline_start_timestamp) {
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
  if (perf_controller_actor_) {
    perf_controller_actor_->ActAsync(
        [pipeline_id, pipeline_origin,
         pipeline_start_timestamp](auto& performance) {
          performance->GetTimingHandler().OnPipelineStart(
              pipeline_id, pipeline_origin, pipeline_start_timestamp);
        });
  }
}

void LynxShell::ResetTimingBeforeReload() const {
  if (!perf_controller_actor_) {
    return;
  }
  perf_controller_actor_->ActAsync(
      [](auto& performance) { performance->ResetStateBeforeReload(); });
}

void LynxShell::SetInspectorElementObserver(
    const std::shared_ptr<tasm::InspectorElementObserver>&
        inspector_element_observer) {
  engine_actor_->ActLite([inspector_element_observer](auto& engine) {
    engine->SetInspectorElementObserver(inspector_element_observer);
  });
}

void LynxShell::SetInspectorAnimationObserver(
    const std::shared_ptr<tasm::InspectorAnimationObserver>&
        inspector_animation_observer) {
  engine_actor_->ActLite([inspector_animation_observer](auto& engine) {
    engine->SetInspectorAnimationObserver(inspector_animation_observer);
  });
}

void LynxShell::SetHierarchyObserver(
    const std::shared_ptr<tasm::HierarchyObserver>& hierarchy_observer) {
  layout_actor_->Act([hierarchy_observer](auto& layout) {
    layout->SetHierarchyObserver(hierarchy_observer);
  });
}

void LynxShell::OnRuntimeCreate() {
  if (runtime_actor_) {
    runtime_actor_->Act([](auto& runtime) { runtime->OnRuntimeActorCreate(); });
  }
}

std::weak_ptr<runtime::js::JsBundleHolder> LynxShell::GetWeakJsBundleHolder() {
  auto tasm = GetTasm();
  return tasm ? tasm->GetJsBundleHolder() : nullptr;
}

}  // namespace shell
}  // namespace lynx
