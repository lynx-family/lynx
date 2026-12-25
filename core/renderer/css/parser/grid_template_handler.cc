// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/parser/grid_template_handler.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/string/string_utils.h"
#include "base/include/value/array.h"
#include "core/renderer/css/parser/length_handler.h"
#include "core/renderer/css/unit_handler.h"

namespace lynx {
namespace tasm {
namespace GridTemplateHandler {

namespace {
// "repeat()" string size.
constexpr size_t kRepeatFunMinSize = 8;
constexpr size_t kMinmaxFunMinSize = 8;
constexpr const char* kValueRepeat = "repeat";
constexpr const char* kValueMinmax = "minmax";
constexpr const char* kValueErrorMessage =
    "value must be a string or percentage array:%d";

bool ParserTrackListLength(std::string_view track,
                           const fml::RefPtr<lepus::CArray>& array,
                           const CSSParserConfigs& configs) {
  CSSValue value;
  const lepus::Value input{std::string(track)};
  if (!LengthHandler::Process(input, value, configs)) {
    return false;
  }

  array->emplace_back(value.GetValue());
  array->emplace_back(static_cast<int32_t>(value.GetPattern()));
  return true;
}

bool ParserTrackListMinmaxFunc(std::string_view minmax_str,
                               const fml::RefPtr<lepus::CArray>& array,
                               const CSSParserConfigs& configs) {
  if (!base::BeginsWith(minmax_str, "minmax(") || minmax_str.back() != ')') {
    return false;
  }

  minmax_str.remove_prefix(kMinmaxFunMinSize - 1);  // "minmax("
  minmax_str.remove_suffix(1);                      // ")"
  const auto comma = minmax_str.find(',');
  if (comma == std::string_view::npos || comma != minmax_str.rfind(',')) {
    return false;
  }

  const auto min = base::TrimToStringView(minmax_str.substr(0, comma));
  const auto max = base::TrimToStringView(minmax_str.substr(comma + 1));
  array->emplace_back(static_cast<int32_t>(CSSFunctionType::MINMAX));
  array->emplace_back(static_cast<int32_t>(CSSValuePattern::ENUM));
  return ParserTrackListLength(min, array, configs) &&
         ParserTrackListLength(max, array, configs);
}

bool ParserTrackListValue(std::string_view track_list,
                          const fml::RefPtr<lepus::CArray>& array,
                          const CSSParserConfigs& configs) {
  std::vector<std::string_view> tracks;
  base::SplitStringBySpaceOutOfBrackets(track_list, tracks);

  for (auto track : tracks) {
    const bool parsed = base::BeginsWith(track, kValueMinmax)
                            ? ParserTrackListMinmaxFunc(track, array, configs)
                            : ParserTrackListLength(track, array, configs);
    if (!parsed) {
      return false;
    }
  }
  return true;
}

std::optional<CSSValue> ResolveRepeatFuncFill(std::string_view fill_param) {
  // Accept trailing text after a decimal repeat count for compatibility.
  const auto count =
      std::max(std::strtoll(std::string(fill_param).c_str(), nullptr, 10), 0LL);
  if (count <= INT32_MAX) {
    return CSSValue(static_cast<int32_t>(count), CSSValuePattern::NUMBER);
  }
  return std::nullopt;
}

bool ResolveRepeatFunc(std::string_view repeat_func,
                       const fml::RefPtr<lepus::CArray>& array,
                       const CSSParserConfigs& configs) {
  if (!base::BeginsWith(repeat_func, "repeat(") || repeat_func.back() != ')') {
    return false;
  }
  repeat_func.remove_prefix(kRepeatFunMinSize - 1);  // "repeat("
  repeat_func.remove_suffix(1);                      // ")"

  const auto comma = repeat_func.find(',');
  if (comma == std::string_view::npos) {
    return false;
  }

  auto fill = ResolveRepeatFuncFill(repeat_func.substr(0, comma));
  if (!fill) {
    return false;
  }
  // For compatibility, a zero count skips this group but keeps adjacent tracks.
  // TODO: Parse auto-fill and auto-fit as enums in ResolveRepeatFuncFill.
  if (fill->IsNumber() && fill->GetValue().Int32() == 0) {
    return true;
  }

  auto tracks = lepus::CArray::Create();
  if (!ParserTrackListValue(repeat_func.substr(comma + 1), tracks, configs) ||
      tracks->size() == 0) {
    return false;
  }

  // Expand integer repeats here so older SDKs can read precompiled CSS.
  if (fill->IsNumber()) {
    const int32_t count = fill->GetValue().Int32();
    for (int32_t i = 0; i < count; ++i) {
      for (size_t j = 0; j < tracks->size(); ++j) {
        array->emplace_back(tracks->get(j));
      }
    }
    return true;
  }

  // Enum repeat counts depend on layout, so keep one copy of the track list.
  auto repeat = lepus::CArray::Create();
  repeat->emplace_back(fill->GetValue());
  repeat->emplace_back(static_cast<int32_t>(fill->GetPattern()));
  repeat->emplace_back(std::move(tracks));
  array->emplace_back(static_cast<int32_t>(CSSFunctionType::REPEAT));
  array->emplace_back(static_cast<int32_t>(CSSValuePattern::ENUM));
  array->emplace_back(std::move(repeat));
  array->emplace_back(static_cast<int32_t>(CSSValuePattern::ARRAY));
  return true;
}
}  // namespace

HANDLER_IMPL() {
  if (!input.IsString()) {
    return false;
  }

  auto array = lepus::CArray::Create();
  auto input_view = input.StringView();
  while (!input_view.empty()) {
    const auto repeat_pos = input_view.find(kValueRepeat);
    CSS_HANDLER_FAIL_IF_NOT(
        ParserTrackListValue(input_view.substr(0, repeat_pos), array, configs),
        configs.enable_css_strict_mode, kValueErrorMessage, key)
    if (repeat_pos == std::string_view::npos) {
      break;
    }

    input_view.remove_prefix(repeat_pos);
    int depth = 1;
    size_t end = kRepeatFunMinSize - 1;
    for (; end < input_view.size(); ++end) {
      if (input_view[end] == '(') {
        ++depth;
      } else if (input_view[end] == ')' && --depth == 0) {
        break;
      }
    }
    if (depth != 0) {
      return false;
    }

    const size_t repeat_size = end + 1;
    CSS_HANDLER_FAIL_IF_NOT(
        ResolveRepeatFunc(input_view.substr(0, repeat_size), array, configs),
        configs.enable_css_strict_mode, kValueErrorMessage, key)
    input_view.remove_prefix(repeat_size);
  }

  output.emplace_or_assign(key, std::move(array));
  return true;
}

HANDLER_REGISTER_IMPL() {
  array[kPropertyIDGridTemplateColumns] = &Handle;
  array[kPropertyIDGridTemplateRows] = &Handle;
  array[kPropertyIDGridAutoColumns] = &Handle;
  array[kPropertyIDGridAutoRows] = &Handle;
}

}  // namespace GridTemplateHandler
}  // namespace tasm
}  // namespace lynx
