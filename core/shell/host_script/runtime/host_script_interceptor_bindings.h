// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_

#include <memory>
#include <string>
#include <utility>

#include "core/shell/host_script/runtime/host_script_bridge.h"
#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx::shell {

// Enables HSR interceptor, Views, and local resources on the domain's
// persistent Framework bridge.
class HostScriptInterceptorBindings final
    : public ProcessRuntime::RuntimeBindings {
 public:
  static std::unique_ptr<ProcessRuntime::RuntimeBindings> Create(
      ProcessRuntime::Domain domain) {
    if (HostScriptDomainIndex(domain) >= kHostScriptDomainCount) return nullptr;
    return std::unique_ptr<ProcessRuntime::RuntimeBindings>(
        new HostScriptInterceptorBindings({}));
  }

  static ProcessRuntime::BindingFactory CreateFactory(
      std::string resource_root, HostScriptBridge::Guard resource_access = {}) {
    return [root = std::move(resource_root),
            access = std::move(resource_access)](ProcessRuntime::Domain) {
      return std::unique_ptr<ProcessRuntime::RuntimeBindings>(
          new HostScriptInterceptorBindings(root, access));
    };
  }

  bool Attach(base::UnsafeWeakPtr<runtime::js::Runtime>,
              fml::RefPtr<fml::TaskRunner>,
              ProcessRuntime::RealmAccess access) override {
    if (access.is_framework && access.bridge) {
      access.bridge->EnableInterceptor(resource_root_, resource_access_);
    }
    return true;
  }

 private:
  explicit HostScriptInterceptorBindings(
      std::string resource_root, HostScriptBridge::Guard resource_access = {})
      : resource_root_(std::move(resource_root)),
        resource_access_(std::move(resource_access)) {}

  std::string resource_root_;
  HostScriptBridge::Guard resource_access_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_
