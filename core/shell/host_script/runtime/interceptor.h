// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_INTERCEPTOR_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_INTERCEPTOR_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>

#include "base/include/log/log_context.h"
#include "base/include/value/base_value.h"
#include "core/base/lynx_export.h"
#include "core/shell/host_script/runtime/host_script_domain.h"

namespace lynx::shell {

enum class InterceptKind {
  kCreated,
  kLoadTemplate,
  kUpdateMetaData,
  kCall,
  kResult,
  kCallback,
  kCreate,
  kUpdateViewport,
  kResourceFetch,
  kResolveModule,
  kCount
};

// Decisions and callback completions stay on the owning thread.
struct InterceptResult;
using InterceptCompletion = std::function<void(InterceptResult)>;
struct InterceptResult {
  // Only explicitly changed fields are returned. The caller commits them once.
  lepus::Value patch;
  lepus::Value mock;
  bool failed = false;
  bool cancelled = false;
  // Start waiting once the native callback registrations are ready.
  std::function<void(InterceptCompletion)> pending;
  // A replay module is callable while the resolver subscription is active.
  std::weak_ptr<const void> subscription;
};

// Optional thread-affine extension. Only callback delivery may be deferred.
// No JS engine dependency.
class LYNX_EXPORT Interceptor {
 public:
  using Domain = HostScriptDomain;
  virtual ~Interceptor() = default;
  virtual void Uninstall() { Detach(this); }
  virtual bool HasHandlers(InterceptKind kind) const = 0;
  virtual bool IsTraceEnabled(InterceptKind kind) const { return false; }
  virtual InterceptResult Dispatch(InterceptKind kind,
                                   const lepus::Value& event) = 0;
  virtual void RecordPassiveTrace(InterceptKind kind,
                                  const lepus::Value& event) {}
  virtual void ReportError(const std::string& message) = 0;
  // Monotonic script-generation identifier for providers that hot-replace
  // tools.
  virtual uint64_t Generation() const { return 0; }
  virtual bool MatchesGeneration(uint64_t g) const { return Generation() == g; }
  virtual InterceptResult DispatchForGeneration(InterceptKind k,
                                                const lepus::Value& e,
                                                uint64_t g) {
    return MatchesGeneration(g) ? Dispatch(k, e) : InterceptResult{};
  }
  // Invoked when the last native render registration for `view` disappears.
  virtual void OnViewDestroyed(base::LynxEntityId view) {}

  // Each domain may attach one active provider. Call sites must name the
  // execution domain; platform entries default to UI.
  static bool Attach(const std::shared_ptr<Interceptor>& provider,
                     Domain domain = Domain::kUI);
  bool IsAttached() const { return attached_.load(std::memory_order_acquire); }
  static void Detach(const Interceptor* provider);
  // Select one provider for a call with multiple observation stages. Report
  // missing coverage at most once, using the first registered stage.
  static std::shared_ptr<Interceptor> Current(
      std::initializer_list<InterceptKind> kinds, Domain domain);
  static bool HasResourceFetchHandler(base::LynxEntityId view);
  static bool ShouldDispatchResourceFetch(base::LynxEntityId view);
  static bool IsTracingEnabled();
  static void SetTracingEnabled(bool enabled);
  // Dispatch on UI, rechecking the View and handler after any thread hop.
  static InterceptResult DispatchResourceFetch(base::LynxEntityId view,
                                               std::string url,
                                               std::string resource_type);
  // Record a passive resource.fetch trace on UI without running handlers.
  static void ObserveResourceFetch(base::LynxEntityId view, std::string url,
                                   std::string resource_type);
  static void HandlerAdded(InterceptKind kind, Domain domain = Domain::kUI);
  static void HandlerRemoved(InterceptKind kind, Domain domain = Domain::kUI);
  static bool IsEnabled();
  static void ReportCoverageGap(InterceptKind kind, const char* reason);
  static uint64_t FailureCount();

  // Track liveness without owning a View or allocating another identity.
  // Registrations are counted, so a replaced engine may register first.
  static void RegisterView(base::LynxEntityId view);
  static void DestroyView(base::LynxEntityId view);
  static bool IsViewAlive(base::LynxEntityId view);

  // The current load URL follows the renderer's identity across shell
  // replacements.
  static void UpdateViewUrl(base::LynxEntityId view, std::string url);
  static void ClearViewUrl(base::LynxEntityId view);
  static std::string ViewUrl(base::LynxEntityId view);

  static const char* Name(InterceptKind kind);

 private:
  std::atomic<bool> attached_{false};
};

}  // namespace lynx::shell
#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_INTERCEPTOR_H_
