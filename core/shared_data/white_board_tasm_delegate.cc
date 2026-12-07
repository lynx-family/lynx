// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shared_data/white_board_tasm_delegate.h"

#include <string>
#include <utility>

#include "base/include/lynx_actor.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/runtime/common/bindings/event/context_proxy.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/shared_data/lynx_white_board.h"
#include "core/shell/lynx_engine.h"

namespace lynx {
namespace tasm {

WhiteBoardTasmDelegate::WhiteBoardTasmDelegate(
    TemplateAssembler* tasm, const std::shared_ptr<WhiteBoard>& white_board)
    : WhiteBoardDelegate(white_board), tasm_(tasm) {
  if (tasm_) {
    AddEventListeners(
        tasm->GetContextProxy(runtime::ContextProxy::Type::kJSContext));
  }
}

void WhiteBoardTasmDelegate::CallLepusCallbackWithValue(
    const lepus::Value& closure, const lepus::Value& param) {
  if (tasm_) {
    tasm_->TriggerLepusClosure(closure, param);
  }
}

void WhiteBoardTasmDelegate::SetEngineActor(
    std::weak_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor) {
  std::lock_guard<std::mutex> lock(engine_actor_mutex_);
  engine_actor_ = std::move(engine_actor);
}

template <typename Task>
void WhiteBoardTasmDelegate::DispatchJSCallback(Task task) {
  std::shared_ptr<shell::LynxActor<shell::LynxEngine>> actor;
  {
    std::lock_guard<std::mutex> lock(engine_actor_mutex_);
    actor = engine_actor_.lock();
  }
  if (actor) {
    // WhiteBoard invokes listeners while holding its listener lock.
    actor->ActAsync([task = std::move(task)](auto& engine) mutable {
      auto* tasm = engine->GetTasm();
      if (tasm && !tasm->destroyed()) {
        task(*tasm);
      }
    });
  }
}

void WhiteBoardTasmDelegate::CallJSApiCallbackWithValue(
    runtime::js::ApiCallBack callback, const lepus::Value& param) {
  DispatchJSCallback([callback = std::move(callback),
                      value = lepus::Value::ShallowCopy(param)](
                         TemplateAssembler& tasm) mutable {
    // Session storage subscriptions can notify the same callback repeatedly.
    tasm.GetDelegate().CallJSApiCallbackWithValue(std::move(callback), value,
                                                  true);
  });
}

void WhiteBoardTasmDelegate::RemoveJSApiCallback(
    runtime::js::ApiCallBack callback) {
  DispatchJSCallback(
      [callback = std::move(callback)](TemplateAssembler& tasm) mutable {
        tasm.GetDelegate().RemoveJSApiCallback(std::move(callback));
      });
}

void WhiteBoardTasmDelegate::CallPlatformCallbackWithValue(
    const std::shared_ptr<lynx::shell::PlatformCallBackHolder>& callback,
    const lepus::Value& value) {
  callback->InvokeWithValue(value);
}

void WhiteBoardTasmDelegate::RemovePlatformCallback(
    const std::shared_ptr<lynx::shell::PlatformCallBackHolder>& callback) {
  tasm_->GetDelegate().RemovePlatformCallback(callback);
}
}  // namespace tasm
}  // namespace lynx
