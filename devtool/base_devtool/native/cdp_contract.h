// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_BASE_DEVTOOL_NATIVE_CDP_CONTRACT_H_
#define DEVTOOL_BASE_DEVTOOL_NATIVE_CDP_CONTRACT_H_

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "devtool/base_devtool/native/public/base_devtool_export.h"
#include "devtool/base_devtool/native/public/message_sender.h"

namespace lynx {
namespace devtool {
namespace cdp_contract {

enum class Status { kValid, kMismatch, kUnknown, kSkipped };

Status CheckParams(std::string_view method, const Json::Value& params);
std::shared_ptr<MessageSender> ObserveRequest(
    const std::shared_ptr<MessageSender>& sender, int64_t id,
    std::string_view method, const Json::Value& request);
Status ObserveEvent(const std::string& type, const Json::Value& message);
Status ObserveEvent(const std::string& type, const std::string& message);

// The delegate selects a concrete engine and target. A shared engine
// can serve more than one view. Never use a frontend id alone.
BASE_DEVTOOL_EXPORT void Remember(const std::weak_ptr<void>& delegate, int view,
                                  int id, std::string_view method);
BASE_DEVTOOL_EXPORT Status ObserveReply(const std::weak_ptr<void>& delegate,
                                        int view, int id,
                                        const std::string& reply);
BASE_DEVTOOL_EXPORT void Invalidate(const std::weak_ptr<void>& delegate,
                                    int view);

}  // namespace cdp_contract
}  // namespace devtool
}  // namespace lynx
#endif  // DEVTOOL_BASE_DEVTOOL_NATIVE_CDP_CONTRACT_H_
