// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_CUSTOM_UI_FACTORY_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_CUSTOM_UI_FACTORY_H_

#include <node_api.h>

#include <atomic>
#include <memory>
#include <string>

namespace lynx::tasm::harmony {
class LynxContext;
class UIBase;
class ShadowNode;

// The native node owns the binding and unbinds it on the UI thread.
class BehaviorContextBinding {
 public:
  static std::unique_ptr<BehaviorContextBinding> Bind(napi_env env,
                                                      napi_value receiver,
                                                      LynxContext* context);
  static std::shared_ptr<LynxContext> GetContext(napi_env env,
                                                 napi_value receiver);
  ~BehaviorContextBinding();

  void MarkDestroyed() { destroyed_ = true; }

 private:
  BehaviorContextBinding(napi_env env, LynxContext* context);

  std::weak_ptr<LynxContext> context_;
  napi_env env_;
  napi_ref receiver_ = nullptr;
  std::atomic<bool> destroyed_{false};
};

class CustomUIFactory {
 public:
  static void Init(napi_env env, napi_value exports);
  static std::shared_ptr<CustomUIFactory> Create(napi_env env, napi_ref args);
  ~CustomUIFactory();
  void SetEnableSyncXElementRegistry();
  int GetNodeType(const std::string& tag) const;
  UIBase* CreateUI(LynxContext* context, int sign, const std::string& tag);
  ShadowNode* CreateShadowNode(LynxContext* context, int sign,
                               const std::string& tag);
  void CreateNodeContent(UIBase* ui);

 private:
  explicit CustomUIFactory(napi_env env) : env_(env) {}
  napi_env env_;
  napi_ref factory_ = nullptr;
  napi_ref ui_context_ = nullptr;
};

}  // namespace lynx::tasm::harmony
#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_CUSTOM_UI_FACTORY_H_
