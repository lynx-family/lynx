// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REF_PROXY_H_
#define CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REF_PROXY_H_

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lynx {
namespace shell {

// Thread-safe generic payload for View write/action commands. Structured
// parameters travel as UTF-8 JSON alongside optional raw binary bytes.
struct ViewCommandPayload {
  std::string params_json;
  std::vector<uint8_t> binary;
};

// One read on the platform UI thread, scoped to the registered View. A node
// id requests details for that node instead of traversing the whole tree.
struct ViewObservationRequest {
  enum class Kind { kUITree };
  Kind kind;
  std::optional<int32_t> node_id;
};

// Owned, detached snapshot. No live platform handles cross the UI boundary.
struct ViewObservationResult {
  enum class Status { kOk, kUnsupported, kUnavailable, kTooLarge };
  Status status;
  std::string json;
};

// A non-owning, platform-specific proxy for a platform-created LynxView, held
// by LynxViewRegistry. Write operations run synchronously on the platform UI
// thread and report asynchronous failures and lifecycle through the registry.
class LynxViewRefProxy {
 public:
  using CommandCallback =
      std::function<void(std::optional<std::string> error,
                         std::optional<std::string> result_json)>;

  virtual ~LynxViewRefProxy() = default;

  // Unlike Query, this may traverse the renderer and must run on its UI
  // thread. Providers expose only the requested read-only projection.
  virtual ViewObservationResult Capture(const ViewObservationRequest&) const {
    return {ViewObservationResult::Status::kUnsupported, {}};
  }

  // Unified write/action entry point executed on the platform UI thread.
  // Returns true when accepted/dispatched by a live platform View.
  virtual bool DispatchCommand(const std::string& op,
                               ViewCommandPayload payload,
                               CommandCallback callback = {}) = 0;

  // Unified read entry point callable from any Host Script domain thread.
  // Returns a JSON-encoded property value, or nullopt when unsupported or
  // unavailable.
  virtual std::optional<std::string> Query(const std::string& key) const {
    return std::nullopt;
  }

  virtual void Invalidate() = 0;
};

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_LYNX_VIEW_LYNX_VIEW_REF_PROXY_H_
