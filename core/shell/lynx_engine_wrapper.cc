// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/lynx_engine_wrapper.h"

#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/shell/lynx_shell.h"
namespace lynx {
namespace shell {

void LynxEngineWrapper::SetupCore(
    const base::LogContext &log_context,
    const std::shared_ptr<lynx::shell::LynxActor<lynx::shell::LynxEngine>>
        &engine_actor,
    const std::shared_ptr<lynx::shell::LynxActor<lynx::tasm::LayoutContext>>
        &layout_actor,
    lynx::shell::TasmMediator *tasm_mediator,
    lynx::shell::LayoutMediator *layout_mediator) {
  this->engine_actor_ = engine_actor;
  this->layout_actor_ = layout_actor;
  this->tasm_mediator_ = tasm_mediator;
  this->layout_mediator_ = layout_mediator;
  this->engine_context_.engine_id = log_context.engine_id;
  has_init_ = true;
}

void LynxEngineWrapper::BindShell(lynx::shell::LynxShell *shell) {
  // Drain pending engine updates while the old layout actor is still valid.
  // These updates can enqueue layout tasks that must finish before handoff.
  this->engine_actor_->ActSync([](auto &) {});

  // Transfer the layout actor first so all layout tasks from the previous
  // shell finish while its engine actor is still available. A finishing
  // layout task may post OnLayoutAfter work to the engine actor; transferring
  // the engine actor first would leave that work on an actor whose impl has
  // already been moved.
  shell->layout_actor_ = this->layout_actor_->TransferToNewActor(
      shell->runners_.GetLayoutTaskRunner());
  shell->engine_actor_ = this->engine_actor_->TransferToNewActor(
      shell->runners_.GetTASMTaskRunner());
  shell->log_context_.engine_id = engine_context_.engine_id;
  shell->tasm_mediator_ = this->tasm_mediator_;
  shell->layout_mediator_ = this->layout_mediator_;
  shell->tasm_mediator_->ResetMediatorActor(shell->layout_actor_,
                                            shell->facade_actor_,
                                            shell->perf_controller_actor_);
  auto tasm = shell->engine_actor_->Impl()->GetTasm();
  if (tasm) {
    const bool enable_bts = shell->enable_runtime_;
    auto *tasm_mediator = shell->tasm_mediator_;
    shell->engine_actor_->Act([enable_bts, tasm_mediator](auto &engine) {
      auto *tasm = engine->GetTasm();
      if (!tasm) {
        return;
      }
      tasm->SetEnableBTSRuntime(enable_bts);
      tasm_mediator->OnShouldSendEventToMainThreadChanged(
          tasm->ShouldSendEventToMainThread());
    });
    auto *painting = tasm->page_proxy()->element_manager()->painting_context();
    painting->SetUIOperationQueue(shell->ui_operation_queue_);
    if (shell->page_options_.IsFragmentLayerRender()) {
      if (auto ref = painting->GetNativePlatformRef()) {
        ref->SetLynxEngineActorForPlatformContextRef(shell->engine_actor_);
      }
    }
  }
  shell->BindWhiteBoardEngineActor();
  this->engine_actor_ = shell->engine_actor_;
  this->layout_actor_ = shell->layout_actor_;
  // A cache hit can skip the template load that normally registers these
  // callbacks.
  shell->RegisterNotificationCallbacks();
}

void LynxEngineWrapper::DetachEngine() {}

void LynxEngineWrapper::DestroyEngine() {
  if (engine_actor_) {
    engine_actor_->Act([](auto &engine) { engine = nullptr; });
  }

  if (layout_actor_) {
    layout_actor_->Act([](auto &layout) { layout = nullptr; });
  }
}

}  // namespace shell
}  // namespace lynx
