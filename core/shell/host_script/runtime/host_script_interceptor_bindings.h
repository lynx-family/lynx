// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_

#include <memory>
#include <string>

#include "core/shell/host_script/runtime/process_runtime.h"

namespace lynx {
namespace runtime {
namespace js {
class NapiEnvironment;
}  // namespace js
}  // namespace runtime
namespace shell {

class HostScriptInterceptor;
class HostScriptLynxViews;
class HostScriptResources;

// Owns one process runtime context's N-API environment, interceptor, LynxView
// proxies and resource reader. Replacing the context releases them all.
class HostScriptInterceptorBindings final
    : public ProcessRuntime::RuntimeBindings {
 public:
  // Returns null for a domain without interceptable events.
  static std::unique_ptr<ProcessRuntime::RuntimeBindings> Create(
      ProcessRuntime::Domain domain);
  // The platform supplies the resource root; scripts cannot change it.
  static ProcessRuntime::BindingFactory CreateFactory(
      std::string resource_root);
  ~HostScriptInterceptorBindings() override;

  // Failing to install leaves the context usable without interception.
  bool Attach(base::UnsafeWeakPtr<runtime::js::Runtime> runtime,
              fml::RefPtr<fml::TaskRunner> runner,
              ProcessRuntime::RealmAccess access) override;
  bool Activate() override;
  void Deactivate() override;

 private:
  explicit HostScriptInterceptorBindings(ProcessRuntime::Domain domain,
                                         std::string resource_root = {});

  ProcessRuntime::Domain domain_;
  std::string resource_root_;
  std::shared_ptr<HostScriptResources> resources_;
  std::unique_ptr<runtime::js::NapiEnvironment> napi_;
  std::shared_ptr<HostScriptLynxViews> views_;
  std::shared_ptr<HostScriptInterceptor> provider_;
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_INTERCEPTOR_BINDINGS_H_
