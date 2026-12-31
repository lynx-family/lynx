// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_
#define LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_

#include <memory>
#include <utility>

#include "clay/lynx_adaptor/recorded_page_clay.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

namespace lynx::tasm {

std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::shared_ptr<ClayViewOperations> components,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    std::shared_ptr<RecordedPageContext> page_context,
    decltype(&NativePaintingCtxPlatformRef::Create) create_tree =
        &NativePaintingCtxPlatformRef::Create);

// Factory passed to the Clay delegate on Android and iOS.
inline std::unique_ptr<PaintingCtxPlatformImpl>
CreateClayFragmentPaintingContext(
    std::shared_ptr<ClayViewOperations> components,
    std::shared_ptr<RecordedPageContext> page_context) {
  return CreateNativePaintingContextClay(std::move(components), nullptr,
                                         nullptr, std::move(page_context));
}

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_NATIVE_PAINTING_CONTEXT_CLAY_H_
