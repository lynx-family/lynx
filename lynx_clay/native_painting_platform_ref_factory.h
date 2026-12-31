// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_NATIVE_PAINTING_PLATFORM_REF_FACTORY_H_
#define LYNX_CLAY_NATIVE_PAINTING_PLATFORM_REF_FACTORY_H_

#include <memory>

#include "core/base/lynx_export.h"
#include "core/renderer/ui_wrapper/painting/native_painting_platform.h"

namespace lynx::tasm {

class RecordedPageContext;

// Creates Core's native painting platform ref bound to one recorded page and
// the Clay view-ref that receives mounted/detached views.
// Kept as a single exported facade instead of exporting the concrete ref's
// internal methods to integration libraries.
LYNX_EXPORT std::shared_ptr<NativePaintingPlatformRef>
CreateRecordedNativePaintingPlatformRef(
    std::shared_ptr<RecordedPageContext> page_context,
    std::shared_ptr<PaintingCtxPlatformRef> view_ref);

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_NATIVE_PAINTING_PLATFORM_REF_FACTORY_H_
