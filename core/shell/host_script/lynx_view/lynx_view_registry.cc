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
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!views_
             .emplace(view,
                      Record{std::move(proxy), std::move(initial_properties)})
             .second)
      return false;
  }
  // Inserted before broadcasting, so a concurrent List() either includes the
  // View or precedes this notification; subscribers deduplicate the overlap.
  Broadcast({LynxViewEvent::Type::kCreated, view});
  return true;
}

void LynxViewRegistry::Unregister(base::LynxEntityId view) {
  std::shared_ptr<LynxViewRefProxy> proxy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (found == views_.end()) return;
    proxy = std::move(found->second.proxy);
    views_.erase(found);
  }
  proxy->Invalidate();
  Broadcast({LynxViewEvent::Type::kDestroyed, view});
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
  if (!IsRegistered(view)) return;
  Broadcast({LynxViewEvent::Type::kLifecycle, view, std::move(name), code,
             std::move(message)});
}

bool LynxViewRegistry::IsRegistered(base::LynxEntityId view) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return views_.count(view) != 0;
}

std::optional<std::string> LynxViewRegistry::Query(
    base::LynxEntityId view, const std::string& key) const {
  std::shared_ptr<LynxViewRefProxy> proxy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (found == views_.end()) return std::nullopt;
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
  for (const auto& [view, record] : views_) entries.push_back({view});
  // Replay in creation order; engine identities increase monotonically.
  std::sort(entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.view < b.view; });
  return entries;
}

bool LynxViewRegistry::PostCommand(base::LynxEntityId view, std::string op,
                                   ViewCommandPayload payload, Guard guard,
                                   LynxViewRefProxy::CommandCallback callback) {
  return PostToView(
      view, std::move(guard), std::move(callback),
      [op = std::move(op), payload = std::move(payload)](
          LynxViewRefProxy& proxy,
          LynxViewRefProxy::CommandCallback cb) mutable {
        if (!proxy.DispatchCommand(op, std::move(payload), cb) && cb) {
          cb(kHostScriptErrUnsupportedCommand, std::nullopt);
        }
      });
}

bool LynxViewRegistry::PostCapture(base::LynxEntityId view,
                                   ViewObservationRequest request, Guard guard,
                                   LynxViewRefProxy::CommandCallback callback) {
  if (!callback || (request.node_id && *request.node_id < 0)) return false;
  return PostToView(
      view, std::move(guard), std::move(callback),
      [request](const LynxViewRefProxy& proxy,
                LynxViewRefProxy::CommandCallback cb) {
        auto result = proxy.Capture(request);
        using Status = ViewObservationResult::Status;
        if (result.status == Status::kUnsupported) {
          cb(kHostScriptErrObservationUnsupported, std::nullopt);
        } else if (result.status == Status::kTooLarge ||
                   result.json.size() > 1024 * 1024) {
          cb(kHostScriptErrObservationTooLarge, std::nullopt);
        } else if (result.status != Status::kOk || result.json.empty()) {
          cb(kHostScriptErrObservationUnavailable, std::nullopt);
        } else {
          cb(std::nullopt, std::move(result.json));
        }
      });
}

bool LynxViewRegistry::PostToView(base::LynxEntityId view, Guard guard,
                                  LynxViewRefProxy::CommandCallback callback,
                                  ViewTask task) {
  fml::RefPtr<fml::TaskRunner> runner;
  std::shared_ptr<LynxViewRefProxy> proxy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = views_.find(view);
    if (!ui_runner_ || found == views_.end()) return false;
    runner = ui_runner_;
    proxy = found->second.proxy;
  }
  runner->PostTask([this, view, proxy = std::move(proxy),
                    task = std::move(task), guard = std::move(guard),
                    callback = std::move(callback)]() mutable {
    bool current;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      auto found = views_.find(view);
      current = found != views_.end() && found->second.proxy == proxy;
    }
    if (!current || (guard && !guard())) {
      if (callback) callback(kHostScriptErrInvalidState, std::nullopt);
      return;
    }
    task(*proxy, std::move(callback));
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
