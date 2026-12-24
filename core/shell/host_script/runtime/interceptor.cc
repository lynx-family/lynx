// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/interceptor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/no_destructor.h"
#include "base/include/value/base_string.h"
#include "base/include/value/table.h"
#include "core/shell/host_script/runtime/host_script_constants.h"

namespace lynx::shell {
namespace {
thread_local std::array<std::weak_ptr<Interceptor>, kHostScriptDomainCount>
    current;
constexpr size_t kKinds = static_cast<size_t>(InterceptKind::kCount);
struct State {
  std::array<std::array<std::atomic<size_t>, kKinds>, kHostScriptDomainCount>
      handlers{};
  std::atomic<size_t> providers{0};
  std::atomic<uint64_t> failures{0};
  std::atomic<bool> tracing_enabled{true};
  std::mutex mutex;
  std::unordered_map<base::LynxEntityId, size_t> views;
  std::unordered_map<base::LynxEntityId, std::string> view_urls;
  std::vector<std::weak_ptr<Interceptor>> attached_providers;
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
  auto& slot = current[HostScriptDomainIndex(domain)];
  if (!provider || provider->IsAttached() || !slot.expired()) return false;
  slot = provider;
  provider->attached_.store(true, std::memory_order_release);
  {
    auto& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.attached_providers.push_back(provider);
  }
  ++GetState().providers;
  return true;
}

void Interceptor::Detach(const Interceptor* provider) {
  if (!provider || !const_cast<Interceptor*>(provider)->attached_.exchange(
                       false, std::memory_order_acq_rel)) {
    return;
  }
  for (auto& slot : current) {
    if (slot.lock().get() == provider) slot.reset();
  }
  {
    auto& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto& list = state.attached_providers;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [provider](const std::weak_ptr<Interceptor>& w) {
                                auto sp = w.lock();
                                return !sp || sp.get() == provider;
                              }),
               list.end());
  }
  --GetState().providers;
}

std::shared_ptr<Interceptor> Interceptor::Current(
    std::initializer_list<InterceptKind> kinds, Domain domain) {
  if (auto provider = current[HostScriptDomainIndex(domain)].lock();
      provider && provider->IsAttached()) {
    for (auto kind : kinds)
      if (provider->HasHandlers(kind) || provider->IsTraceEnabled(kind))
        return provider;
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

bool Interceptor::IsTracingEnabled() {
  return GetState().tracing_enabled.load(std::memory_order_acquire);
}

void Interceptor::SetTracingEnabled(bool enabled) {
  GetState().tracing_enabled.store(enabled, std::memory_order_release);
}

bool Interceptor::ShouldDispatchResourceFetch(base::LynxEntityId view) {
  if (!IsEnabled() || !IsViewAlive(view)) return false;
  if (HandlerCount(InterceptKind::kResourceFetch, Domain::kUI).load() != 0) {
    return true;
  }
  if (!IsTracingEnabled()) return false;
  auto& state = GetState();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (const auto& weak : state.attached_providers) {
    if (auto provider = weak.lock();
        provider && provider->IsAttached() &&
        provider->IsTraceEnabled(InterceptKind::kResourceFetch)) {
      return true;
    }
  }
  return false;
}

namespace {
lepus::Value MakeResourceFetchEvent(base::LynxEntityId view, std::string url,
                                    std::string resource_type) {
  const auto kViewId = BASE_STATIC_STRING(kHostScriptKeyViewId);
  const auto kRequest = BASE_STATIC_STRING(kHostScriptKeyRequest);
  const auto kUrl = BASE_STATIC_STRING(kHostScriptKeyUrl);
  BASE_STATIC_STRING_DECL(kResourceType, "resourceType");
  lepus::Value detail(lepus::Dictionary::Create());
  detail.SetProperty(kUrl, lepus::Value(std::move(url)));
  lepus::Value event(lepus::Dictionary::Create());
  event.SetProperty(kViewId, lepus::Value(std::to_string(view)));
  event.SetProperty(kRequest, std::move(detail));
  event.SetProperty(kResourceType, lepus::Value(std::move(resource_type)));
  return event;
}
}  // namespace

InterceptResult Interceptor::DispatchResourceFetch(base::LynxEntityId view,
                                                   std::string url,
                                                   std::string resource_type) {
  if (!HasResourceFetchHandler(view)) {
    ObserveResourceFetch(view, std::move(url), std::move(resource_type));
    return {};
  }
  auto provider = Current({InterceptKind::kResourceFetch}, Domain::kUI);
  if (!provider) return {};
  return provider->Dispatch(
      InterceptKind::kResourceFetch,
      MakeResourceFetchEvent(view, std::move(url), std::move(resource_type)));
}

void Interceptor::ObserveResourceFetch(base::LynxEntityId view, std::string url,
                                       std::string resource_type) {
  if (!IsEnabled() || !IsTracingEnabled() || !IsViewAlive(view)) return;
  auto provider = Current({InterceptKind::kResourceFetch}, Domain::kUI);
  if (!provider) return;
  provider->RecordPassiveTrace(
      InterceptKind::kResourceFetch,
      MakeResourceFetchEvent(view, std::move(url), std::move(resource_type)));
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
  std::vector<std::shared_ptr<Interceptor>> to_notify;
  {
    auto& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto entry = state.views.find(view);
    if (entry != state.views.end() && --entry->second == 0) {
      state.views.erase(entry);
      auto& list = state.attached_providers;
      for (auto it = list.begin(); it != list.end();) {
        if (auto sp = it->lock()) {
          to_notify.push_back(std::move(sp));
          ++it;
        } else {
          it = list.erase(it);
        }
      }
    }
  }
  for (const auto& provider : to_notify) {
    if (provider->IsAttached()) provider->OnViewDestroyed(view);
  }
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
