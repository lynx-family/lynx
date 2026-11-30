// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_

#include "lynx_export.h"

LYNX_EXTERN_C_BEGIN

// Pass the borrowed LynxShell pointer from LynxView.getLynxShellHandle(). Call
// synchronously on the UI thread and obtain a fresh handle for each callback.
// Returns NULL until the view has attached SharedImage output. Retain the
// returned sink before keeping it or passing it to another thread.
LYNX_CAPI_EXPORT void* lynx_view_get_shared_image_sink(void* user_data);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_PLATFORM_VIEW_CAPI_H_
