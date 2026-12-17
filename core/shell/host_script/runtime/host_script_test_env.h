// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_TEST_ENV_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_TEST_ENV_H_

#include <memory>
#include <string>
#include <utility>

#include "base/include/fml/task_runner.h"
#include "core/runtime/common/napi/napi_environment.h"
#include "core/runtime/common/napi/napi_runtime_proxy_quickjs.h"
#include "core/shell/host_script/runtime/host_script_bridge.h"
#include "quickjs/include/quickjs.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::shell {

// Framework and tool contexts share one QuickJS runtime.
class HostScriptTestEnv {
 public:
  explicit HostScriptTestEnv(const fml::RefPtr<fml::TaskRunner>& runner)
      : fw_env_(Attach(fw_environment_, fw_context_, runner)),
        env_(Attach(environment_, context_, runner)) {}

  ~HostScriptTestEnv() {
    if (provider_) provider_->Uninstall();
    provider_.reset();
    environment_.Detach();
    fw_environment_.Detach();
    LEPUS_FreeContext(context_);
    LEPUS_FreeContext(fw_context_);
    LEPUS_FreeRuntime(runtime_);
  }

  void Install(HostScriptBridge::Domain domain = HostScriptBridge::Domain::kUI,
               HostScriptBridge::Guard guard = {},
               fml::RefPtr<fml::TaskRunner> runner = nullptr) {
    HostScriptBridge::Config cfg;
    cfg.domain = domain;
    cfg.enable_interceptor = true;
    cfg.alive = std::move(guard);
    cfg.runner = std::move(runner);
    provider_ = HostScriptBridge::Create(fw_env_, std::move(cfg));
    ASSERT_NE(provider_, nullptr);
    ASSERT_TRUE(provider_->Activate());
    ASSERT_TRUE(provider_->Bootstrap());
    ASSERT_TRUE(provider_->AttachTool(1, env_));
    provider_->CommitTool(1);
  }

  void Script(const char* source) {
    Napi::ContextScope context(env_);
    Napi::HandleScope scope(env_);
    env_.RunScript(source);
    ASSERT_FALSE(env_.IsExceptionPending());
  }

  std::string EvalString(const char* source) {
    Napi::ContextScope context(env_);
    Napi::HandleScope scope(env_);
    auto result = env_.RunScript(source);
    EXPECT_FALSE(env_.IsExceptionPending());
    return result.ToString().Utf8Value();
  }

  void DrainJobs() {
    LEPUSContext* pending_context = nullptr;
    int status;
    while ((status = LEPUS_ExecutePendingJob(runtime_, &pending_context)) > 0) {
    }
    ASSERT_EQ(status, 0);
  }

 protected:
  LEPUSRuntime* runtime_ = LEPUS_NewRuntime();

 private:
  using NapiEnvironment = runtime::js::NapiEnvironment;
  static Napi::Env Attach(NapiEnvironment& owner, LEPUSContext* context,
                          const fml::RefPtr<fml::TaskRunner>& runner) {
    auto proxy = runtime::js::NapiRuntimeProxyQuickjs::Create(
        context, std::make_shared<runtime::js::DelegateObserver>(runner));
    auto env = proxy->Env();
    owner.SetRuntimeProxy(std::move(proxy));
    owner.Attach();
    return env;
  }

  LEPUSContext* fw_context_ = LEPUS_NewContext(runtime_);
  LEPUSContext* context_ = LEPUS_NewContext(runtime_);
  NapiEnvironment fw_environment_{
      std::make_unique<NapiEnvironment::Delegate>()};
  NapiEnvironment environment_{std::make_unique<NapiEnvironment::Delegate>()};

 protected:
  Napi::Env fw_env_;
  Napi::Env env_;
  std::shared_ptr<HostScriptBridge> provider_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_TEST_ENV_H_
