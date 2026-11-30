// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_BACKGROUND_RUNTIME_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_BACKGROUND_RUNTIME_CAPI_H_

#include <stdbool.h>

#include "lynx_export.h"

LYNX_EXTERN_C_BEGIN

typedef struct lynx_group_t lynx_group_t;
typedef struct lynx_generic_resource_fetcher_t lynx_generic_resource_fetcher_t;
typedef struct lynx_template_data_t lynx_template_data_t;
typedef struct lynx_background_runtime_t lynx_background_runtime_t;

// Starts a standalone JS runtime on the group's JS runner. Call on the UI
// thread. Group, fetcher and global props are borrowed for this call.
LYNX_CAPI_EXPORT lynx_background_runtime_t* lynx_background_runtime_create(
    lynx_group_t* group, lynx_generic_resource_fetcher_t* fetcher,
    lynx_template_data_t* global_props, bool enable_bytecode,
    const char* bytecode_source_url);

// Releases the caller's reference on the UI thread.
LYNX_CAPI_EXPORT void lynx_background_runtime_release(
    lynx_background_runtime_t* runtime);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_BACKGROUND_RUNTIME_CAPI_H_
