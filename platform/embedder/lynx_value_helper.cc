// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <string>

#include "base/include/string/string_utils.h"
#include "base/include/value/base_value.h"
#include "core/runtime/lepus/json_parser.h"
#include "platform/embedder/public/capi/lynx_value_helper_capi.h"
#include "third_party/rapidjson/document.h"

LYNX_EXTERN_C lynx_api_status lynx_value_parse_json_utf8(const uint8_t* bytes,
                                                         size_t size,
                                                         lynx_value* result) {
  if (!bytes || !size || !result || !lynx::base::IsValidUtf8(bytes, size)) {
    return lynx_api_invalid_arg;
  }
  const std::string input(reinterpret_cast<const char*>(bytes), size);
  rapidjson::StringStream stream(input.c_str());
  rapidjson::Document document;
  if (document.ParseStream(stream).HasParseError() || stream.Tell() != size) {
    return lynx_api_invalid_arg;
  }
  const auto value = lynx::lepus::jsonValueTolepusValue(document);
  value.DupValue();
  *result = value.value();
  return lynx_api_ok;
}
