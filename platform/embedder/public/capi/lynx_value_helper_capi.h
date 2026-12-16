// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_

#include "base/include/value/lynx_value_types.h"
#include "lynx_export.h"

LYNX_EXTERN_C_BEGIN

// Parses exactly size bytes of UTF-8 JSON using Lynx's native number types.
// The result owns one reference; release it with lynx_value_remove_reference.
// On failure, result is unchanged.
LYNX_CAPI_EXPORT lynx_api_status lynx_value_parse_json_utf8(
    const uint8_t* bytes, size_t size, lynx_value* result);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_
