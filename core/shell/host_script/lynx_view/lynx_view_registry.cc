// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/lynx_view/lynx_view_registry.h"

#include <algorithm>
#include <utility>

#include "core/shell/host_script/runtime/host_script_constants.h"

namespace lynx {
namespace shell {

LynxViewRegistry& LynxViewRegistry::GetInstance() {
  // Intentionally leaked: platform threads may report Views during exit.
  static auto* registry = new LynxViewRegistry();
  return *registry;
}

void LynxViewRegistry::SetUIRunner(fml::RefPtr<fml::TaskRunner> runner) {
  std::lock_guard<std::mutex> lock(mutex_);
  ui_runner_ = std::move(runner);
}

bool LynxViewRegistry::Register(
    base::LynxEntityId view, std::shared_ptr<LynxViewRefProxy> proxy,
    std::unordered_map<std::string, std::string> initial_properties) {
  if (view < 0 || !proxy) return false;
  uint64_t generation = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (views_.count(view) != 0) return false;
    generation = ++next_generation_;
    views_.emplace(view, Record{generation, std::move(proxy),
                                std::move(initial_properties)});
  }
  // Inserted before broadcasting, so a concurrent List() either includes the
  // View or precedes this notification; subscribers deduplicate the overlap.
  Broadcast({LynxViewEvent::Type::kCreated, view, generation});
  return true;
}

void LynxViewRegistry::Unregister(base::LynxEntityId view) {
  std::shared_ptr<LynxViewRefProxy> proxy;
  uint64_t generation = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (found == views_.end()) return;
    generation = found->second.generation;
    proxy = std::move(found->second.proxy);
    views_.erase(found);
  }
  proxy->Invalidate();
  Broadcast({LynxViewEvent::Type::kDestroyed, view, generation});
}

void LynxViewRegistry::SetProperty(base::LynxEntityId view, std::string key,
                                   std::string value_json) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (auto found = views_.find(view); found != views_.end()) {
    found->second.properties.insert_or_assign(std::move(key),
                                              std::move(value_json));
  }
}

void LynxViewRegistry::NotifyLifecycle(base::LynxEntityId view,
                                       std::string name, int32_t code,
                                       std::string message) {
  uint64_t generation = GetGeneration(view);
  if (generation == 0) return;
  Broadcast({LynxViewEvent::Type::kLifecycle, view, generation, std::move(name),
             code, std::move(message)});
}

bool LynxViewRegistry::IsRegistered(base::LynxEntityId view,
                                    uint64_t expected_generation) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto found = views_.find(view);
  if (found == views_.end()) return false;
  return expected_generation == 0 ||
         found->second.generation == expected_generation;
}

uint64_t LynxViewRegistry::GetGeneration(base::LynxEntityId view) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto found = views_.find(view);
  return found != views_.end() ? found->second.generation : 0;
}

std::optional<std::string> LynxViewRegistry::Query(
    base::LynxEntityId view, const std::string& key,
    uint64_t expected_generation) const {
  std::shared_ptr<LynxViewRefProxy> proxy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (found == views_.end()) return std::nullopt;
    if (expected_generation != 0 &&
        found->second.generation != expected_generation) {
      return std::nullopt;
    }
    auto cached = found->second.properties.find(key);
    if (cached != found->second.properties.end()) return cached->second;
    proxy = found->second.proxy;
  }
  return proxy ? proxy->Query(key) : std::nullopt;
}

std::vector<LynxViewRegistry::Entry> LynxViewRegistry::List() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<Entry> entries;
  entries.reserve(views_.size());
  for (const auto& [view, record] : views_) {
    entries.push_back({view, record.generation});
  }
  // Replay in creation order; engine identities increase monotonically.
  std::sort(entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.view < b.view; });
  return entries;
}

bool LynxViewRegistry::PostCommand(base::LynxEntityId view, std::string op,
                                   ViewCommandPayload payload, Guard guard,
                                   LynxViewRefProxy::CommandCallback callback,
                                   uint64_t expected_generation) {
  fml::RefPtr<fml::TaskRunner> runner;
  uint64_t binding_generation = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (!ui_runner_ || found == views_.end()) return false;
    if (expected_generation != 0 &&
        found->second.generation != expected_generation) {
      return false;
    }
    runner = ui_runner_;
    binding_generation = found->second.generation;
  }
  runner->PostTask([this, view, binding_generation, op = std::move(op),
                    payload = std::move(payload), guard = std::move(guard),
                    callback = std::move(callback)]() mutable {
    if (guard && !guard()) {
      if (callback) callback(kHostScriptErrInvalidState, std::nullopt);
      return;
    }
    std::shared_ptr<LynxViewRefProxy> proxy;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      auto found = views_.find(view);
      // The platform may rebind the same render ID to a different View.
      if (found != views_.end() &&
          found->second.generation == binding_generation) {
        proxy = found->second.proxy;
      }
    }
    if (!proxy) {
      if (callback) callback(kHostScriptErrInvalidState, std::nullopt);
      return;
    }
    if (!proxy->DispatchCommand(op, std::move(payload), callback) && callback) {
      callback(kHostScriptErrUnsupportedCommand, std::nullopt);
    }
  });
  return true;
}

void LynxViewRegistry::AddObserver(const std::shared_ptr<Observer>& observer) {
  std::lock_guard<std::mutex> lock(mutex_);
  observers_.push_back(observer);
}

void LynxViewRegistry::RemoveObserver(const Observer* observer) {
  std::lock_guard<std::mutex> lock(mutex_);
  observers_.erase(std::remove_if(observers_.begin(), observers_.end(),
                                  [observer](const auto& weak) {
                                    auto locked = weak.lock();
                                    return !locked || locked.get() == observer;
                                  }),
                   observers_.end());
}

void LynxViewRegistry::Broadcast(const LynxViewEvent& event) {
  std::vector<std::shared_ptr<Observer>> observers;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& weak : observers_)
      if (auto observer = weak.lock()) observers.push_back(std::move(observer));
  }
  for (const auto& observer : observers) observer->OnViewEvent(event);
}

}  // namespace shell
}  // namespace lynx
