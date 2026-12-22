// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REGISTRY_H_
#define CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REGISTRY_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/include/fml/task_runner.h"
#include "base/include/log/log_context.h"
#include "core/shell/host_script/lynx_view/lynx_view_ref_proxy.h"

namespace lynx {
namespace shell {

struct LynxViewEvent {
  enum class Type { kCreated, kLifecycle, kDestroyed };
  Type type;
  base::LynxEntityId view;
  // Lifecycle name, such as loadSuccess or error.
  std::string name;
  int32_t code = 0;
  std::string message;
};

// Process-wide record of operable platform Views, keyed by the engine View
// identity. It outlives every Host Script context and never owns a View: the
// platform proxy keeps a weak reference and the platform unregisters it on
// destruction. Render-only Views are never registered here.
class LynxViewRegistry {
 public:
  struct Entry {
    base::LynxEntityId view;
  };

  // Receives events on the reporting thread. Implementations post them to
  // their own owner and never run script inline.
  class Observer {
   public:
    virtual ~Observer() = default;
    virtual void OnViewEvent(const LynxViewEvent& event) = 0;
  };

  using Guard = std::function<bool()>;

  static LynxViewRegistry& GetInstance();

  // The platform UI runner. Commands are always posted there, never inlined.
  void SetUIRunner(fml::RefPtr<fml::TaskRunner> runner);

  // Platform UI thread. A View registers once; a repeated id is ignored.
  // Optional initial_properties seed cached JSON-encoded values for Query().
  bool Register(
      base::LynxEntityId view, std::shared_ptr<LynxViewRefProxy> proxy,
      std::unordered_map<std::string, std::string> initial_properties = {});
  // Invalidates the proxy immediately, then reports destruction once.
  void Unregister(base::LynxEntityId view);
  // Updates a cached JSON-encoded property value for fast synchronous Query().
  void SetProperty(base::LynxEntityId view, std::string key,
                   std::string value_json);
  void NotifyLifecycle(base::LynxEntityId view, std::string name,
                       int32_t code = 0, std::string message = {});

  bool IsRegistered(base::LynxEntityId view) const;
  // Reads a JSON-encoded property value from cached properties first, then
  // falls back to LynxViewRefProxy::Query(key) outside the registry lock.
  std::optional<std::string> Query(base::LynxEntityId view,
                                   const std::string& key) const;
  std::vector<Entry> List() const;

  // Posts a read against this exact registration. No command or interceptor
  // is invoked for a capture, including when a provider is unavailable.
  bool PostCapture(base::LynxEntityId view, ViewObservationRequest request,
                   Guard guard, LynxViewRefProxy::CommandCallback callback);

  // Returns whether the command was accepted. On the UI runner it is skipped
  // when the guard fails or the View was unregistered meanwhile.
  bool PostCommand(base::LynxEntityId view, std::string op,
                   ViewCommandPayload payload, Guard guard,
                   LynxViewRefProxy::CommandCallback callback = {});

  void AddObserver(const std::shared_ptr<Observer>& observer);
  void RemoveObserver(const Observer* observer);

 private:
  struct Record {
    std::shared_ptr<LynxViewRefProxy> proxy;
    std::unordered_map<std::string, std::string> properties;
  };
  LynxViewRegistry() = default;
  using ViewTask =
      std::function<void(LynxViewRefProxy&, LynxViewRefProxy::CommandCallback)>;
  bool PostToView(base::LynxEntityId view, Guard guard,
                  LynxViewRefProxy::CommandCallback callback, ViewTask task);
  void Broadcast(const LynxViewEvent& event);

  mutable std::mutex mutex_;
  fml::RefPtr<fml::TaskRunner> ui_runner_;
  std::unordered_map<base::LynxEntityId, Record> views_;
  std::vector<std::weak_ptr<Observer>> observers_;
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REGISTRY_H_
