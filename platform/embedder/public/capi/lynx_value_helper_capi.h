// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_
#define PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_

#include "base/include/value/lynx_value_types.h"
#include "lynx_export.h"

LYNX_EXTERN_C_BEGIN

// Parses UTF-8 JSON from exactly size bytes. Numbers become doubles. The
// result owns one reference; release it with lynx_value_remove_reference.
// At most 256 nested containers are supported. On failure, result is unchanged.
LYNX_CAPI_EXPORT lynx_api_status lynx_value_parse_json_utf8(
    const uint8_t* bytes, size_t size, lynx_value* result);

// Serializes a borrowed native value to UTF-8 JSON. On success, result is
// NUL-terminated, size excludes the terminator, and the caller must free result
// with lynx_free. Only null, booleans, finite numbers, strings, arrays and maps
// are supported, with at most 256 nested containers. On failure, both outputs
// are unchanged.
LYNX_CAPI_EXPORT lynx_api_status
lynx_value_stringify_json_utf8(lynx_value value, char** result, size_t* size);

LYNX_EXTERN_C_END

#endif  // PLATFORM_EMBEDDER_PUBLIC_CAPI_LYNX_VALUE_HELPER_CAPI_H_
