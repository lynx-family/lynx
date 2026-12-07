// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_AGENT_AGENT_DEFINES_H_
#define DEVTOOL_LYNX_DEVTOOL_AGENT_AGENT_DEFINES_H_

// Declares a responder-based CDP method handler. The second argument contains
// only the request params and is null when params are omitted. The including
// translation unit must make lynx::devtool::CDPResponder visible (e.g. via
// cdp_domain_agent_base.h).
#define DECLARE_DEVTOOL_CDP_METHOD(methodName)                       \
  void methodName(                                                   \
      const std::shared_ptr<lynx::devtool::CDPResponder>& responder, \
      const Json::Value& params)

#endif  // DEVTOOL_LYNX_DEVTOOL_AGENT_AGENT_DEFINES_H_
