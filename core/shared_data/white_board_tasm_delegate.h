// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHARED_DATA_WHITE_BOARD_TASM_DELEGATE_H_
#define CORE_SHARED_DATA_WHITE_BOARD_TASM_DELEGATE_H_

#include <memory>
#include <mutex>
#include <string>

#include "core/shared_data/white_board_delegate.h"

namespace lynx {
namespace shell {
class LynxEngine;
template <typename T>
class LynxActor;
}  // namespace shell
namespace tasm {

class WhiteBoardTasmDelegate : public WhiteBoardDelegate {
 public:
  WhiteBoardTasmDelegate(TemplateAssembler* tasm,
                         const std::shared_ptr<WhiteBoard>& white_board);

  ~WhiteBoardTasmDelegate() override = default;

  void SetEngineActor(
      std::weak_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor);

  void CallLepusCallbackWithValue(const lepus::Value& closure,
                                  const lepus::Value& param) override;

  void CallJSApiCallbackWithValue(runtime::js::ApiCallBack callback,
                                  const lepus::Value& param) override;
  void RemoveJSApiCallback(runtime::js::ApiCallBack callback) override;

  void CallPlatformCallbackWithValue(
      const std::shared_ptr<lynx::shell::PlatformCallBackHolder>& callback,
      const lepus::Value& value) override;

  void RemovePlatformCallback(
      const std::shared_ptr<lynx::shell::PlatformCallBackHolder>& callback)
      override;

  WhiteBoardTasmDelegate(const WhiteBoardTasmDelegate&) = delete;
  WhiteBoardTasmDelegate& operator=(const WhiteBoardTasmDelegate&) = delete;

 private:
  template <typename Task>
  void DispatchJSCallback(Task task);

  std::mutex engine_actor_mutex_;
  std::weak_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor_;
  TemplateAssembler* tasm_{nullptr};
};
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_SHARED_DATA_WHITE_BOARD_TASM_DELEGATE_H_
