// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_DESKTOP_UI_DELEGATE_H_
#define LYNX_CLAY_DESKTOP_UI_DELEGATE_H_

#include <memory>

#include "clay/lynx_adaptor/ui_delegate_clay.h"
#include "core/public/page_options.h"

namespace lynx::tasm {

// Choose the painting implementation at the same time as the shell mode.
std::unique_ptr<UIDelegateClay> CreateDesktopUIDelegate(
    clay::ViewContext* view,
    std::unique_ptr<runtime::NativeModuleFactory> modules, EmbeddedMode mode);

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_DESKTOP_UI_DELEGATE_H_
