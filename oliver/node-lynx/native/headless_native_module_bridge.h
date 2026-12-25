// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef OLIVER_NODE_LYNX_NATIVE_HEADLESS_NATIVE_MODULE_BRIDGE_H_
#define OLIVER_NODE_LYNX_NATIVE_HEADLESS_NATIVE_MODULE_BRIDGE_H_

#include <node_api.h>

#include <functional>
#include <memory>

namespace lynx::runtime {
class NativeModuleFactory;
}

namespace lynx::runtime::js {
class LynxModuleManager;
}  // namespace lynx::runtime::js

namespace lynx::node {

struct NativeModuleBridgeState;

// `module_methods` lists the callable methods as [[module, ...methods], ...].
std::shared_ptr<NativeModuleBridgeState> CreateNativeModuleBridge(
    napi_env env, napi_value native_modules, napi_value module_methods,
    napi_value mts_methods, std::function<bool()> runs_on_node_thread,
    std::function<void(std::function<void()>)> post_to_node_thread);

void InstallMtsModules(const std::shared_ptr<NativeModuleBridgeState>& bridge,
                       runtime::NativeModuleFactory& factory);
void InstallBtsModules(
    const std::shared_ptr<NativeModuleBridgeState>& bridge,
    const std::shared_ptr<runtime::js::LynxModuleManager>& manager);
void ResetNativeModuleBridge(
    const std::shared_ptr<NativeModuleBridgeState>& bridge);
bool IsInvokingMtsModule(
    const std::shared_ptr<NativeModuleBridgeState>& bridge);

void DestroyNativeModuleBridge(
    const std::shared_ptr<NativeModuleBridgeState>& bridge);

}  // namespace lynx::node

#endif  // OLIVER_NODE_LYNX_NATIVE_HEADLESS_NATIVE_MODULE_BRIDGE_H_
