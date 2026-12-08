// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/interceptor.h"

#include <array>
#include <atomic>
#include <iterator>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "base/include/log/logging.h"
#include "base/include/no_destructor.h"
#include "base/include/value/base_string.h"
#include "base/include/value/table.h"

namespace lynx::shell {
namespace {
// Native calls keep a weak reference to the provider selected at call start.
class RealmInterceptors final : public Interceptor {
 public:
  RealmInterceptors(std::weak_ptr<Interceptor> observer,
                    std::weak_ptr<Interceptor> tool)
      : observer_(std::move(observer)), tool_(std::move(tool)) {}

  bool IsAttached() const override {
    return Active(observer_) || Active(tool_);
  }
  bool HasHandlers(InterceptKind kind) const override {
    return Handles(observer_, kind) || Handles(tool_, kind);
  }
  InterceptResult Dispatch(InterceptKind kind,
                           const lepus::Value& event) override {
    if (auto observer = Handles(observer_, kind))
      observer->Dispatch(kind, event);
    if (auto tool = Handles(tool_, kind)) return tool->Dispatch(kind, event);
    return {};
  }
  void ReportError(const std::string& message) override {
    if (auto tool = Active(tool_)) tool->ReportError(message);
  }

 private:
  static std::shared_ptr<Interceptor> Active(
      const std::weak_ptr<Interceptor>& slot) {
    auto provider = slot.lock();
    return provider && provider->IsAttached() ? provider : nullptr;
  }
  static std::shared_ptr<Interceptor> Handles(
      const std::weak_ptr<Interceptor>& slot, InterceptKind kind) {
    auto provider = Active(slot);
    return provider && provider->HasHandlers(kind) ? provider : nullptr;
  }
  const std::weak_ptr<Interceptor> observer_;
  const std::weak_ptr<Interceptor> tool_;
};

struct RealmSlots {
  std::weak_ptr<Interceptor> observer;
  std::weak_ptr<Interceptor> tool;
  std::shared_ptr<RealmInterceptors> pair;
  void Refresh() {
    pair = !observer.expired()
               ? std::make_shared<RealmInterceptors>(observer, tool)
               : nullptr;
  }
  std::shared_ptr<Interceptor> Current() const {
    if (pair) return pair;
    return tool.lock();
  }
};
thread_local std::array<RealmSlots, kHostScriptDomainCount> current;
constexpr size_t kKinds = static_cast<size_t>(InterceptKind::kCount);
struct State {
  std::array<std::array<std::atomic<size_t>, kKinds>, kHostScriptDomainCount>
      handlers{};
  std::atomic<size_t> providers{0};
  std::atomic<uint64_t> failures{0};
  std::mutex mutex;
  std::unordered_map<base::LynxEntityId, size_t> views;
  std::unordered_map<base::LynxEntityId, std::string> view_urls;
};
State& GetState() {
  static base::NoDestructor<State> state;
  return *state;
}
std::atomic<size_t>& HandlerCount(InterceptKind kind,
                                  Interceptor::Domain domain) {
  return GetState()
      .handlers[HostScriptDomainIndex(domain)][static_cast<size_t>(kind)];
}
}  // namespace

const char* Interceptor::Name(InterceptKind kind) {
  static constexpr const char* names[] = {
      "view.created",     "view.loadTemplate",   "view.updateMetaData",
      "jsb.call",         "jsb.result",          "jsb.callback",
      "view.create",      "view.updateViewport", "resource.fetch",
      "jsb.resolveModule"};
  static_assert(std::size(names) == kKinds);
  return names[static_cast<size_t>(kind)];
}

bool Interceptor::Attach(const std::shared_ptr<Interceptor>& provider,
                         Domain domain) {
  return Attach(provider, domain, false);
}

bool Interceptor::Attach(const std::shared_ptr<Interceptor>& provider,
                         Domain domain, bool observer_only) {
  auto& realms = current[HostScriptDomainIndex(domain)];
  auto& slot = observer_only ? realms.observer : realms.tool;
  if (!provider || provider->attached_ || !slot.expired()) return false;
  slot = provider;
  provider->attached_ = true;
  realms.Refresh();
  ++GetState().providers;
  return true;
}

void Interceptor::Detach(const Interceptor* provider) {
  if (!provider || !provider->attached_) return;
  for (auto& realms : current) {
    if (realms.observer.lock().get() == provider) {
      realms.observer.reset();
      realms.Refresh();
    } else if (realms.tool.lock().get() == provider) {
      realms.tool.reset();
      realms.Refresh();
    }
  }
  const_cast<Interceptor*>(provider)->attached_ = false;
  --GetState().providers;
}

std::shared_ptr<Interceptor> Interceptor::Current(
    std::initializer_list<InterceptKind> kinds, Domain domain) {
  if (auto provider = current[HostScriptDomainIndex(domain)].Current()) {
    if (!provider->IsAttached()) return nullptr;
    for (auto kind : kinds)
      if (provider->HasHandlers(kind)) return provider;
    return nullptr;
  }
  auto& handlers = GetState().handlers[HostScriptDomainIndex(domain)];
  for (auto kind : kinds) {
    if (!handlers[static_cast<size_t>(kind)].load()) continue;
    ReportCoverageGap(
        kind, "No interceptor environment on the calling thread/domain");
    break;
  }
  return nullptr;
}

bool Interceptor::HasResourceFetchHandler(base::LynxEntityId view) {
  return IsEnabled() &&
         HandlerCount(InterceptKind::kResourceFetch, Domain::kUI).load() != 0 &&
         IsViewAlive(view);
}

InterceptResult Interceptor::DispatchResourceFetch(base::LynxEntityId view,
                                                   std::string url,
                                                   std::string resource_type) {
  if (!HasResourceFetchHandler(view)) return {};
  auto provider = Current({InterceptKind::kResourceFetch}, Domain::kUI);
  if (!provider) return {};
  BASE_STATIC_STRING_DECL(kViewId, "viewId");
  BASE_STATIC_STRING_DECL(kRequest, "request");
  BASE_STATIC_STRING_DECL(kUrl, "url");
  BASE_STATIC_STRING_DECL(kResourceType, "resourceType");
  lepus::Value detail(lepus::Dictionary::Create());
  detail.SetProperty(kUrl, lepus::Value(std::move(url)));
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty(kViewId, lepus::Value(std::to_string(view)));
  event.SetProperty(kRequest, std::move(detail));
  event.SetProperty(kResourceType, lepus::Value(std::move(resource_type)));
  return provider->Dispatch(InterceptKind::kResourceFetch, event);
}

void Interceptor::HandlerAdded(InterceptKind kind, Domain domain) {
  ++HandlerCount(kind, domain);
}
void Interceptor::HandlerRemoved(InterceptKind kind, Domain domain) {
  --HandlerCount(kind, domain);
}
bool Interceptor::IsEnabled() { return GetState().providers.load() != 0; }
uint64_t Interceptor::FailureCount() { return GetState().failures.load(); }
void Interceptor::ReportCoverageGap(InterceptKind kind, const char* reason) {
  ++GetState().failures;
  LOGE("Interceptor " << Name(kind) << ": " << reason);
  // Reporting must not enter a different execution domain.
}

void Interceptor::RegisterView(base::LynxEntityId view) {
  if (view < 0) return;
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  ++state.views[view];
}
void Interceptor::DestroyView(base::LynxEntityId view) {
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  auto entry = state.views.find(view);
  if (entry != state.views.end() && --entry->second == 0)
    state.views.erase(entry);
}
bool Interceptor::IsViewAlive(base::LynxEntityId view) {
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  return state.views.count(view) != 0;
}

void Interceptor::UpdateViewUrl(base::LynxEntityId view, std::string url) {
  if (view < 0) return;
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.view_urls.insert_or_assign(view, std::move(url));
}

void Interceptor::ClearViewUrl(base::LynxEntityId view) {
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.view_urls.erase(view);
}

std::string Interceptor::ViewUrl(base::LynxEntityId view) {
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  auto entry = state.view_urls.find(view);
  return entry == state.view_urls.end() ? std::string() : entry->second;
}
}  // namespace lynx::shell
