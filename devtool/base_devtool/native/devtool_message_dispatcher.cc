// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/base_devtool/native/public/devtool_message_dispatcher.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/include/log/logging.h"
#include "devtool/base_devtool/native/cdp_contract.h"
#include "devtool/base_devtool/native/public/cdp_domain_agent_base.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/message_sender.h"
#include "third_party/jsoncpp/include/json/reader.h"

namespace lynx {
namespace devtool {

void DevToolMessageDispatcher::DispatchMessage(
    const std::shared_ptr<MessageSender>& sender, const std::string& type,
    const std::string& msg) {
  Json::Value root;
  Json::Reader reader;
  if (!reader.parse(msg, root, false)) {
    return;
  }
  DispatchJsonMessage(sender, type, root);
}

void DevToolMessageDispatcher::DispatchCDPMessage(
    const std::shared_ptr<MessageSender>& sender, const Json::Value& msg) {
  // The top-level CDP message must be a JSON object. JsonCpp's isMember() and
  // operator[] assert unless the value is object or null, so guard before
  // touching any member: a valid but non-object root (e.g. [], "str", 1) is an
  // invalid request, not something we can extract an id or method from. There
  // is no id to echo back here, so the error response id stays null.
  if (!msg.isObject()) {
    auto responder = std::make_shared<CDPResponder>(sender, std::nullopt);
    responder->SendError(CDPErrorCode::InvalidRequest,
                         "Message must be a JSON object");
    return;
  }

  // A CDP command must carry an integer "id". When it is missing or not an
  // integer we cannot echo it back, so the error response id stays null. This
  // matches Chromium's crdtp::Dispatchable, which rejects such a message with
  // InvalidRequest instead of dispatching it.
  std::optional<int64_t> id;
  if (msg.isMember("id") && msg["id"].isInt64()) {
    id = msg["id"].asInt64();
  }

  if (!id.has_value()) {
    CDPResponder(sender, id)
        .SendError(CDPErrorCode::InvalidRequest,
                   "Message must have integer 'id' property");
    return;
  }

  // "method" must be present and be a string.
  if (!msg.isMember("method") || !msg["method"].isString()) {
    CDPResponder(sender, id)
        .SendError(CDPErrorCode::InvalidRequest,
                   "Message must have string 'method' property");
    return;
  }

  // "params" is optional and may be null; otherwise it must be an object.
  if (msg.isMember("params") && !msg["params"].isNull() &&
      !msg["params"].isObject()) {
    CDPResponder(sender, id)
        .SendError(CDPErrorCode::InvalidRequest,
                   "Params must be an object or null");
    return;
  }

  const std::string method = msg["method"].asString();
  const std::string domain = method.substr(0, method.find(kDomainDot));

  std::shared_lock<std::shared_mutex> lock(agent_mutex_);
  auto iter = agent_map_.find(domain);
  if (iter == agent_map_.end()) {
    CDPResponder(sender, id)
        .SendError(CDPErrorCode::MethodNotFound,
                   "'" + method + "' wasn't found");
    return;
  }

  auto responder = [&] {
    if constexpr (ENABLE_CDP_CONTRACT) {
      return std::make_shared<CDPResponder>(
          cdp_contract::ObserveRequest(sender, *id, method, msg), id);
    }
    return std::make_shared<CDPResponder>(sender, id);
  }();

  // Hand the responder down to the agent. New agents fill it directly; legacy
  // agents fall back to the sender-based CallMethod via the base class default.
  iter->second->CallMethod(responder, msg);
}

void DevToolMessageDispatcher::DispatchJsonMessage(
    const std::shared_ptr<MessageSender>& sender, const std::string& type,
    const Json::Value& msg) {
  if (type == "CDP") {
    DispatchCDPMessage(sender, msg);
    return;
  }
  std::shared_lock<std::shared_mutex> lock(handler_mutex_);
  auto it = handler_map_.find(type);
  if (it != handler_map_.end()) {
    it->second->handle(sender, type, msg);
    return;
  }
}

// TODO(zhoumingsong.smile): Add a task_runner for devtool, at now use
// DebugRouter Thread
void DevToolMessageDispatcher::RegisterMessageHandler(
    const std::string& type, std::unique_ptr<DevToolMessageHandler>&& handler) {
  std::unique_lock<std::shared_mutex> lock(handler_mutex_);
  auto it = handler_map_.find(type);
  if (it != handler_map_.end()) {
    LOGI("RegisterMessageHandler has exists:" << it->first);
  }
  handler_map_[type] = std::move(handler);
}

void DevToolMessageDispatcher::UnregisterMessageHandler(
    const std::string& type) {
  std::unique_lock<std::shared_mutex> lock(handler_mutex_);
  handler_map_.erase(type);
}

void DevToolMessageDispatcher::RegisterAgent(
    const std::string& agent_name,
    std::unique_ptr<CDPDomainAgentBase>&& agent) {
  std::unique_lock<std::shared_mutex> lock(agent_mutex_);
  agent_map_.emplace(agent_name, std::move(agent));
}

CDPDomainAgentBase* DevToolMessageDispatcher::GetAgent(
    const std::string& agent_name) {
  std::shared_lock<std::shared_mutex> lock(agent_mutex_);
  auto iter = agent_map_.find(agent_name);
  if (iter == agent_map_.end()) {
    return nullptr;
  } else {
    return iter->second.get();
  }
}

}  // namespace devtool
}  // namespace lynx
