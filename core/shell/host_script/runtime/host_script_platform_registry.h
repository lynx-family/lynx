// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_PLATFORM_REGISTRY_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_PLATFORM_REGISTRY_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "base/include/fml/task_runner.h"

namespace lynx::shell {

struct PlatformCommandPayload {
  std::string params_json;
  std::vector<uint8_t> binary;
  bool has_binary = false;
};

struct PlatformCommandResult {
  std::string result_json;
  std::vector<uint8_t> binary;
  bool has_binary = false;
};

struct HostScriptPlatformEvent {
  std::string type;
  std::string payload_json;
};

// Platform-provided generic host handler for process-level capabilities
// (queries, commands, and events) exposed to the Framework Realm.
class HostScriptPlatformProxy {
 public:
  using CommandCallback =
      std::function<void(std::optional<std::string> error,
                         std::optional<PlatformCommandResult> result)>;

  virtual ~HostScriptPlatformProxy() = default;

  // Synchronous query from any Host Script thread; returns a JSON-encoded
  // value, or std::nullopt when unhandled.
  virtual std::optional<std::string> Query(const std::string& key,
                                           const std::string& params_json) = 0;

  // Runs on the platform UI runner. Returns whether the op was accepted;
  // implementations invoke callback only when returning true.
  virtual bool Dispatch(const std::string& op, PlatformCommandPayload payload,
                        CommandCallback callback) = 0;
};

// Process-wide generic platform channel shared across Host Script domains.
class HostScriptPlatformRegistry {
 public:
  class Observer {
   public:
    virtual ~Observer() = default;
    virtual void OnPlatformEvent(const HostScriptPlatformEvent& event) = 0;
  };

  using Guard = std::function<bool()>;

  static HostScriptPlatformRegistry& GetInstance();

  void SetUIRunner(fml::RefPtr<fml::TaskRunner> runner);
  void SetProxy(std::shared_ptr<HostScriptPlatformProxy> proxy);

  std::optional<std::string> Query(const std::string& key,
                                   const std::string& params_json) const;

  // Queues a platform command to the UI runner. Returns whether accepted.
  bool Dispatch(std::string op, PlatformCommandPayload payload, Guard guard,
                HostScriptPlatformProxy::CommandCallback callback = {});

  // Broadcasts a platform event to every observing Host Script domain.
  void EmitEvent(std::string type, std::string payload_json = "{}");

  void AddObserver(const std::shared_ptr<Observer>& observer);
  void RemoveObserver(const Observer* observer);

 private:
  HostScriptPlatformRegistry() = default;

  mutable std::mutex mutex_;
  fml::RefPtr<fml::TaskRunner> ui_runner_;
  std::shared_ptr<HostScriptPlatformProxy> proxy_;
  std::vector<std::weak_ptr<Observer>> observers_;
};

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_PLATFORM_REGISTRY_H_
