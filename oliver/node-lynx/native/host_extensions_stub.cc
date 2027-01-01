// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "oliver/node-lynx/native/host_module_view.h"

namespace lynx::node {

bool HostModuleView::SupportsCanvas() { return false; }

void HostModuleView::ConfigureCanvas(lynx_view_builder_t*, bool) {}

std::shared_ptr<runtime::ExtensionModuleFactory>
HostModuleView::CreateExtensions(const ExtensionMap&) {
  return nullptr;
}

}  // namespace lynx::node
