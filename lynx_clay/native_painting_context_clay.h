// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_
#define LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_

#include <memory>

#include "base/include/fml/task_runner.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"

namespace lynx::tasm {

// Wrap the context created by the Clay delegate, keeping its component ref and
// proxy bindings intact. The host supplies a fresh binding for each page and
// must detach the previous binding before reusing the page. The factory creates
// PlatformRendererImpl instances. All arguments are required. The shell binds
// the UI operation queue before painting. Image painting is not available yet.
std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::unique_ptr<PaintingCtxPlatformImpl> clay_context,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    fml::RefPtr<fml::TaskRunner> ui_runner);

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_
