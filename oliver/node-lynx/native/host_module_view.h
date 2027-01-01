// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef OLIVER_NODE_LYNX_NATIVE_HOST_MODULE_VIEW_H_
#define OLIVER_NODE_LYNX_NATIVE_HOST_MODULE_VIEW_H_

#include <memory>

#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_priv.h"

namespace lynx::node {

struct NativeModuleBridgeState;

// A windowless view with Node-owned module factories. Keep the view at a
// stable address for LynxViewClients, which also handles renderer resets.
struct HostModuleView {
  HostModuleView(lynx_view_builder_t* builder,
                 const std::shared_ptr<NativeModuleBridgeState>& bridge);
  ~HostModuleView();

  static bool SupportsCanvas();
  static void ConfigureCanvas(lynx_view_builder_t* builder, bool enabled);

  lynx_view_t view;

 private:
  using ExtensionMap = decltype(lynx_view_builder_t::extension_modules_);
  std::shared_ptr<runtime::ExtensionModuleFactory> CreateExtensions(
      const ExtensionMap& modules);
  std::shared_ptr<runtime::ExtensionModuleFactory> extensions_;
};

}  // namespace lynx::node

#endif  // OLIVER_NODE_LYNX_NATIVE_HOST_MODULE_VIEW_H_
