// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef OLIVER_NODE_LYNX_NATIVE_NODE_LYNX_HOST_SCRIPT_H_
#define OLIVER_NODE_LYNX_NATIVE_NODE_LYNX_HOST_SCRIPT_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/include/log/log_context.h"

namespace lynx {
namespace node {

enum class HostScriptThread : int32_t {
  kBTS = 0,
  kMTS = 1,
  kUI = 2,
};

struct HostScriptEvalResult {
  bool success = false;
  bool has_value = false;
  std::string value_json;
  std::string error;
};

struct HostScriptLoadTemplateResult {
  bool fetch_url = false;
};

class HostScriptLoadRequest {
 public:
  explicit HostScriptLoadRequest(double timeout_ms) : timeout_ms_(timeout_ms) {}

  bool CanStart() const;
  bool TryCommit();
  bool Cancel();

 private:
  enum class State { kPending, kCommitting, kCancelled };
  const std::chrono::steady_clock::time_point started_ =
      std::chrono::steady_clock::now();
  const double timeout_ms_;
  std::atomic<State> state_{State::kPending};
};

// Non-owning bridge from HSR View commands and property queries back to a live
// node-lynx view. Dispatch methods run on the UI thread; GetViewId and
// GetDebugRouterSessionId may be called from any HSR domain thread.
class NodeHostScriptViewTarget {
 public:
  virtual ~NodeHostScriptViewTarget() = default;

  virtual base::LynxEntityId GetViewId() const = 0;
  virtual int32_t GetDebugRouterSessionId() const = 0;

  virtual void LoadTemplateFromHostScript(
      std::string url, std::vector<uint8_t> bytes, std::string initial_data,
      std::string global_props, std::string processor, bool read_only) = 0;
  virtual void LoadUrlFromHostScript(std::string url, std::string initial_data,
                                     std::string global_props) = 0;
  virtual void UpdateMetaDataFromHostScript(std::string update_data,
                                            std::string global_props) = 0;
  virtual void ReloadTemplateFromHostScript(std::string data,
                                            std::string global_props) = 0;
  virtual void SendGlobalEventFromHostScript(std::string name,
                                             std::string params_json) = 0;
  virtual void UpdateViewportFromHostScript(int32_t width_spec,
                                            int32_t height_spec,
                                            bool need_layout) = 0;
};

// Process-wide Host Script Runtime controller for node-lynx.
// Kept isolated from <node_api.h> so PrimJS N-API headers used by HSR never
// collide with Node.js N-API headers.
class NodeHostScript {
 public:
  // Call on the Node.js main thread (UI thread) after FML UIThread::Init().
  static void Install(std::string resource_root);
  static bool IsInstalled();

  static void LoadScript(std::string source, std::string url,
                         HostScriptThread thread,
                         std::shared_ptr<HostScriptLoadRequest> request,
                         std::function<void(std::string error)> completion);
  static void Evaluate(std::string expression, std::string url,
                       HostScriptThread thread, bool debug,
                       std::shared_ptr<HostScriptLoadRequest> request,
                       std::function<void(HostScriptEvalResult)> completion);

  // View lifecycle and UI-domain interception hooks.
  static void RegisterView(std::shared_ptr<NodeHostScriptViewTarget> target);
  static void UpdateViewUrl(base::LynxEntityId view_id, const std::string& url);
  static void NotifyViewLifecycle(base::LynxEntityId view_id,
                                  const std::string& event, int32_t code = 0,
                                  const std::string& message = {});
  static void UnregisterView(base::LynxEntityId view_id);

  static HostScriptLoadTemplateResult BeforeLoadTemplate(
      base::LynxEntityId view_id, std::string& url, std::vector<uint8_t>& bytes,
      std::string& initial_data, std::string& global_props, bool from_script);
  static void BeforeUpdateMetaData(base::LynxEntityId view_id,
                                   std::string& update_data,
                                   std::string& global_props, bool from_script);
  static void BeforeUpdateViewport(base::LynxEntityId view_id,
                                   int32_t& width_spec, int32_t& height_spec);
};

}  // namespace node
}  // namespace lynx

#endif  // OLIVER_NODE_LYNX_NATIVE_NODE_LYNX_HOST_SCRIPT_H_
