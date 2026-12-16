// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_HARMONY_LYNX_CANVAS_MODULE_H_
#define PLATFORM_EMBEDDER_HARMONY_LYNX_CANVAS_MODULE_H_

#include <memory>
#include <string>

#include "core/public/lynx_extension_delegate.h"

namespace lynx {
namespace tasm::harmony {
class UIDelegateHarmony;
}  // namespace tasm::harmony
namespace embedder {

class HarmonyCanvasModule : public pub::LynxExtensionDelegate {
 public:
  virtual void OnTemplateLoad(std::string url) = 0;
};

using HarmonyCanvasModuleFactory = std::unique_ptr<HarmonyCanvasModule> (*)(
    tasm::harmony::UIDelegateHarmony*,
    const std::shared_ptr<shell::LynxActor<shell::BTSRuntime>>&);

// Installed by the platform SDK at library load, before creating views.
void RegisterHarmonyCanvasModuleFactory(HarmonyCanvasModuleFactory factory);

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_HARMONY_LYNX_CANVAS_MODULE_H_
