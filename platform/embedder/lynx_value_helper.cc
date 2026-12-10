// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstring>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "platform/embedder/public/capi/lynx_memory_capi.h"
#include "platform/embedder/public/capi/lynx_value_helper_capi.h"
#include "third_party/rapidjson/memorystream.h"
#include "third_party/rapidjson/reader.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace embedder {
namespace {

constexpr size_t kMaxJsonDepth = 256;

class JsonValueHandler
    : public rapidjson::BaseReaderHandler<rapidjson::UTF8<>, JsonValueHandler> {
 public:
  bool Null() { return Add(lepus::Value()); }
  bool Bool(bool value) { return Add(lepus::Value(value)); }
  bool Int(int value) {
    // RapidJSON emits Int(0) for -0 and Uint(0) for 0.
    return Double(value == 0 ? -0.0 : static_cast<double>(value));
  }
  bool Uint(unsigned value) { return Double(value); }
  bool Int64(int64_t value) { return Double(static_cast<double>(value)); }
  bool Uint64(uint64_t value) { return Double(static_cast<double>(value)); }
  bool Double(double value) { return Add(lepus::Value(value)); }
  bool String(const char* text, rapidjson::SizeType size, bool) {
    return Add(lepus::Value(base::String(text, size)));
  }
  bool Key(const char* text, rapidjson::SizeType size, bool) {
    stack_.back().key = base::String(text, size);
    return true;
  }
  bool StartArray() { return Start(lepus::Value(lepus::CArray::Create())); }
  bool StartObject() {
    return Start(lepus::Value(lepus::Dictionary::Create()));
  }
  bool EndArray(rapidjson::SizeType) { return End(); }
  bool EndObject(rapidjson::SizeType) { return End(); }

  void CopyResult(lynx_value* result) const {
    root_.DupValue();
    *result = root_.value();
  }

 private:
  struct Frame {
    lepus::Value container;
    base::String key;
  };

  bool Start(lepus::Value container) {
    if (stack_.size() == kMaxJsonDepth) {
      return false;
    }
    stack_.push_back({std::move(container), {}});
    return true;
  }

  bool End() {
    auto container = std::move(stack_.back().container);
    stack_.pop_back();
    return Add(std::move(container));
  }

  bool Add(lepus::Value value) {
    if (stack_.empty()) {
      root_ = std::move(value);
    } else {
      auto& frame = stack_.back();
      if (frame.container.IsArray()) {
        frame.container.Array()->emplace_back(std::move(value));
      } else {
        frame.container.Table()->SetValue(frame.key, std::move(value));
      }
    }
    return true;
  }

  lepus::Value root_;
  std::vector<Frame> stack_;
};

using JsonWriter = rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>,
                                     rapidjson::UTF8<>, rapidjson::CrtAllocator,
                                     rapidjson::kWriteValidateEncodingFlag>;

bool WriteString(JsonWriter& writer, std::string_view text) {
  return text.size() <= std::numeric_limits<rapidjson::SizeType>::max() &&
         writer.String(text.data(),
                       static_cast<rapidjson::SizeType>(text.size()));
}

bool WriteJson(JsonWriter& writer, const lepus::Value& value, size_t depth) {
  switch (value.value().type) {
    case lynx_value_null:
      return writer.Null();
    case lynx_value_bool:
      return writer.Bool(value.Bool());
    case lynx_value_int32:
      return writer.Int(value.Int32());
    case lynx_value_uint32:
      return writer.Uint(value.UInt32());
    case lynx_value_int64:
      return writer.Int64(value.Int64());
    case lynx_value_uint64:
      return writer.Uint64(value.UInt64());
    case lynx_value_double:
      return writer.Double(value.Double());
    case lynx_value_string:
      return WriteString(writer, value.StringView());
    case lynx_value_array: {
      if (depth == kMaxJsonDepth) {
        return false;
      }
      writer.StartArray();
      auto array = value.Array();
      for (size_t i = 0; i < array->size(); ++i) {
        if (!WriteJson(writer, array->get(i), depth + 1)) {
          return false;
        }
      }
      return writer.EndArray();
    }
    case lynx_value_map: {
      if (depth == kMaxJsonDepth) {
        return false;
      }
      writer.StartObject();
      for (const auto& [key, child] : *value.Table()) {
        if (!WriteString(writer, key.str()) ||
            !WriteJson(writer, child, depth + 1)) {
          return false;
        }
      }
      return writer.EndObject();
    }
    default:
      return false;
  }
}

}  // namespace
}  // namespace embedder
}  // namespace lynx

LYNX_EXTERN_C lynx_api_status lynx_value_parse_json_utf8(const uint8_t* bytes,
                                                         size_t size,
                                                         lynx_value* result) {
  if (!bytes || size == 0 || !result) {
    return lynx_api_invalid_arg;
  }
  rapidjson::MemoryStream stream(reinterpret_cast<const char*>(bytes), size);
  rapidjson::Reader reader;
  lynx::embedder::JsonValueHandler handler;
  constexpr unsigned kParseFlags = rapidjson::kParseValidateEncodingFlag |
                                   rapidjson::kParseFullPrecisionFlag |
                                   rapidjson::kParseIterativeFlag;
  if (!reader.Parse<kParseFlags>(stream, handler) || stream.Tell() != size) {
    return lynx_api_invalid_arg;
  }
  handler.CopyResult(result);
  return lynx_api_ok;
}

LYNX_EXTERN_C lynx_api_status lynx_value_stringify_json_utf8(lynx_value value,
                                                             char** result,
                                                             size_t* size) {
  if (!result || !size || value.type == lynx_value_extended) {
    return lynx_api_invalid_arg;
  }
  rapidjson::StringBuffer buffer;
  lynx::embedder::JsonWriter writer(buffer);
  if (!lynx::embedder::WriteJson(writer, lynx::lepus::Value(nullptr, value),
                                 0)) {
    return lynx_api_invalid_arg;
  }
  auto* json = static_cast<char*>(lynx_malloc(buffer.GetSize() + 1));
  if (!json) {
    return lynx_api_failed;
  }
  std::memcpy(json, buffer.GetString(), buffer.GetSize() + 1);
  *result = json;
  *size = buffer.GetSize();
  return lynx_api_ok;
}
