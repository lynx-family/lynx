// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_devtool/src/main/cpp/embedder_devtool_injector.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "base/include/no_destructor.h"
#include "core/public/devtool/lynx_devtool_proxy.h"
#include "core/public/jsb/native_module_factory.h"
#include "core/renderer/tasm/config.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/js/bindings/modules/lynx_module_manager.h"
#include "devtool/embedder/core/debug_bridge_embedder.h"
#include "devtool/embedder/core/inspector_owner_embedder.h"
#include "devtool/embedder/core/lynx_devtool_set_module.h"
#include "platform/embedder/lynx_devtool/lynx_devtool_provider.h"
#include "platform/harmony/lynx_devtool/src/main/cpp/devtool_env_harmony.h"

namespace lynx {
namespace devtool {
namespace {

class HarmonyEmbedderDevTool final : public embedder::EmbedderDevTool {
 public:
  explicit HarmonyEmbedderDevTool(LynxDevToolProxy* proxy)
      : owner_(std::make_shared<InspectorOwnerEmbedder>()) {
    owner_->Init(proxy, owner_);
  }
  ~HarmonyEmbedderDevTool() override { owner_->DetachProxy(); }
  LynxInspectorOwner* GetInspectorOwner() override { return owner_.get(); }
  void SetInputEventTarget(
      const std::shared_ptr<input::InputEventTarget>& target) override {
    owner_->SetInputEventTarget(target);
  }

 private:
  std::shared_ptr<InspectorOwnerEmbedder> owner_;
};

class HarmonyEmbedderDevToolInjector final
    : public embedder::EmbedderDevToolProvider {
 public:
  static HarmonyEmbedderDevToolInjector& GetInstance() {
    static base::NoDestructor<HarmonyEmbedderDevToolInjector> instance;
    return *instance;
  }

  void SetAppInfo(const char* name, const char* value) override {
    DebugBridgeEmbedder::GetInstance().SetAppInfo(
        {{name ? name : "", value ? value : ""}});
  }

  void SetDevToolEnabled(bool enabled) override {
    if (enabled) {
      SetAppInfo("sdkVersion", tasm::Config::GetCurrentLynxVersion().c_str());
    }
    auto& env = DevToolEnvHarmony::GetInstance();
    const std::string key = tasm::LynxEnv::kLynxDevToolEnable;
    env.SetSwitch(key, enabled, DevToolEnvHarmony::NeedPersistent(key));

    auto& lifecycle = tasm::DevToolLifecycle::GetInstance();
    if (!enabled) {
      lifecycle.OnDisabled();
      return;
    }
    if (!lifecycle.IsAttached()) {
      lifecycle.OnAttached();
    }
    if (!lifecycle.IsEnabled()) {
      lifecycle.OnEnabled();
    }
    if (!lifecycle.IsInitialized()) {
      lifecycle.OnInitialized();
    }
  }

  bool IsDevToolEnabled() override {
    return DevToolEnvHarmony::GetInstance().GetSwitch(
        tasm::LynxEnv::kLynxDevToolEnable);
  }

  // The Harmony DebugRouter HAR does not expose its listener port.
  int GetLocalPort() override { return -1; }

  bool ConnectDevTool(const char* url) override {
    if (!IsDevToolEnabled()) {
      return false;
    }
    return DebugBridgeEmbedder::GetInstance().Enable(url ? url : "", {});
  }

  void SetOpenCardCallback(lynx_env_open_card_callback callback,
                           void* callback_context) override {
    if (!callback) {
      DebugBridgeEmbedder::GetInstance().SetOpenCardCallback(nullptr);
      return;
    }
    DebugBridgeEmbedder::GetInstance().SetOpenCardCallback(
        [callback, callback_context](const std::string& url) {
          callback(callback_context, url.c_str());
        });
  }

  void SetCloseCardCallback(lynx_env_close_card_callback callback,
                            void* callback_context) override {
    if (!callback) {
      DebugBridgeEmbedder::GetInstance().SetCloseCardCallback(nullptr);
      return;
    }
    DebugBridgeEmbedder::GetInstance().SetCloseCardCallback(
        [callback, callback_context]() { callback(callback_context); });
  }

  void SetLogBoxEnabled(bool enabled) override {
    auto& env = DevToolEnvHarmony::GetInstance();
    const std::string key = tasm::LynxEnv::kLynxEnableLogBox;
    env.SetSwitch(key, enabled, DevToolEnvHarmony::NeedPersistent(key));
  }

  bool IsLogBoxEnabled() override {
    return DevToolEnvHarmony::GetInstance().GetSwitch(
        tasm::LynxEnv::kLynxEnableLogBox);
  }

  std::unique_ptr<embedder::EmbedderDevTool> Create(
      LynxDevToolProxy* proxy) override {
    return IsDevToolEnabled() ? std::make_unique<HarmonyEmbedderDevTool>(proxy)
                              : nullptr;
  }

  void InitializeModuleManager(
      runtime::js::LynxModuleManager* manager) override {
    auto factory = std::make_unique<runtime::NativeModuleFactory>();
    factory->Register(LynxDevToolSetModule::GetName(),
                      LynxDevToolSetModule::Create);
    manager->SetModuleFactory(std::move(factory));
  }

 private:
  friend class base::NoDestructor<HarmonyEmbedderDevToolInjector>;

  HarmonyEmbedderDevToolInjector() = default;
};

}  // namespace

void RegisterHarmonyEmbedderDevToolProvider() {
  embedder::RegisterEmbedderDevToolProvider(
      &HarmonyEmbedderDevToolInjector::GetInstance());
}

}  // namespace devtool
}  // namespace lynx
