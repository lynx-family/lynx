// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_platform_registry.h"

#include <algorithm>
#include <utility>

#include "core/shell/host_script/runtime/host_script_constants.h"

namespace lynx::shell {

HostScriptPlatformRegistry& HostScriptPlatformRegistry::GetInstance() {
  // Intentionally leaked: platform threads may emit events during exit.
  static auto* registry = new HostScriptPlatformRegistry();
  return *registry;
}

void HostScriptPlatformRegistry::SetUIRunner(
    fml::RefPtr<fml::TaskRunner> runner) {
  std::lock_guard<std::mutex> lock(mutex_);
  ui_runner_ = std::move(runner);
}

void HostScriptPlatformRegistry::SetProxy(
    std::shared_ptr<HostScriptPlatformProxy> proxy) {
  std::lock_guard<std::mutex> lock(mutex_);
  proxy_ = std::move(proxy);
}

std::optional<std::string> HostScriptPlatformRegistry::Query(
    const std::string& key, const std::string& params_json) const {
  std::shared_ptr<HostScriptPlatformProxy> proxy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    proxy = proxy_;
  }
  return proxy ? proxy->Query(key, params_json) : std::nullopt;
}

bool HostScriptPlatformRegistry::Dispatch(
    std::string op, PlatformCommandPayload payload, Guard guard,
    HostScriptPlatformProxy::CommandCallback callback) {
  fml::RefPtr<fml::TaskRunner> runner;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ui_runner_ || !proxy_) return false;
    runner = ui_runner_;
  }
  runner->PostTask([this, op = std::move(op), payload = std::move(payload),
                    guard = std::move(guard),
                    callback = std::move(callback)]() mutable {
    if (guard && !guard()) {
      if (callback) callback(kHostScriptErrInvalidState, std::nullopt);
      return;
    }
    std::shared_ptr<HostScriptPlatformProxy> proxy;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      proxy = proxy_;
    }
    if (!proxy) {
      if (callback) callback(kHostScriptErrInvalidState, std::nullopt);
      return;
    }
    if (!proxy->Dispatch(op, std::move(payload), callback) && callback) {
      callback(kHostScriptErrUnsupportedCommand, std::nullopt);
    }
  });
  return true;
}

void HostScriptPlatformRegistry::EmitEvent(std::string type,
                                           std::string payload_json) {
  if (type.empty()) return;
  HostScriptPlatformEvent event{std::move(type), std::move(payload_json)};
  std::vector<std::shared_ptr<Observer>> live;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    observers_.erase(std::remove_if(observers_.begin(), observers_.end(),
                                    [&live](const auto& weak) {
                                      auto locked = weak.lock();
                                      if (locked)
                                        live.push_back(std::move(locked));
                                      return weak.expired();
                                    }),
                     observers_.end());
  }
  for (const auto& observer : live) observer->OnPlatformEvent(event);
}

void HostScriptPlatformRegistry::AddObserver(
    const std::shared_ptr<Observer>& observer) {
  std::lock_guard<std::mutex> lock(mutex_);
  observers_.push_back(observer);
}

void HostScriptPlatformRegistry::RemoveObserver(const Observer* observer) {
  std::lock_guard<std::mutex> lock(mutex_);
  observers_.erase(std::remove_if(observers_.begin(), observers_.end(),
                                  [observer](const auto& weak) {
                                    auto locked = weak.lock();
                                    return !locked || locked.get() == observer;
                                  }),
                   observers_.end());
}

}  // namespace lynx::shell
