// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/ng/selector/lynx_css_selector_codec.h"

#include <cstdint>
#include <memory>
#include <utility>

#include "base/include/value/array.h"

namespace lynx {
namespace css {

void DecodeSelectorFromLepus(LynxCSSSelector& s, const lepus_value& value) {
  if (!value.IsArray()) {
    return;
  }
  const auto& arr = value.Array();
  const uint32_t bit = arr->get(0).UInt32();
  s.SetRelation(static_cast<LynxCSSSelector::RelationType>(bit & 0xf));
  s.SetMatch(static_cast<LynxCSSSelector::MatchType>((bit >> 4) & 0xf));
  s.SetPseudoType(static_cast<LynxCSSSelector::PseudoType>((bit >> 8) & 0xff));
  s.SetLastInSelectorList(((bit >> 16) & 1) != 0);
  s.SetLastInTagHistory(((bit >> 17) & 1) != 0);
  const bool has_extra_data = ((bit >> 18) & 1) != 0;
  s.SetTagImplicit(((bit >> 19) & 1) != 0);

  s.UpdateSpecificity(arr->get(1).UInt32());
  if (has_extra_data) {
    const auto& extra_arr = arr->get(2).Array();
    const auto& v = extra_arr->get(0).StdString();
    auto extra_data = std::make_unique<LynxCSSSelectorExtraData>(v);
    extra_data->match_type_ = static_cast<LynxCSSSelectorExtraData::MatchType>(
        extra_arr->get(1).UInt32());
    const auto& bits = extra_arr->get(2).Array();
    if (extra_data->match_type_ == LynxCSSSelectorExtraData::MatchType::kNth) {
      extra_data->bits_.nth_.a_ = bits->get(0).Int32();
      extra_data->bits_.nth_.b_ = bits->get(1).Int32();
    } else if (extra_data->match_type_ ==
               LynxCSSSelectorExtraData::MatchType::kAttr) {
      extra_data->bits_.attr_.attribute_match_ =
          static_cast<LynxCSSSelector::AttributeMatchType>(
              bits->get(0).UInt32());
      extra_data->bits_.attr_.is_case_sensitive_attribute_ =
          bits->get(1).Bool();
    } else if (extra_data->match_type_ ==
               LynxCSSSelectorExtraData::MatchType::kHas) {
      extra_data->bits_.has_.contains_pseudo_ = bits->get(0).Bool();
      extra_data->bits_.has_.contains_complex_logical_combinations_ =
          bits->get(1).Bool();
    }

    extra_data->attribute_ = extra_arr->get(3).StdString();
    extra_data->argument_ = extra_arr->get(4).StdString();
    if (extra_arr->get(5).IsArray()) {
      auto nested_list = DecodeSelectorListFromLepus(extra_arr->get(5));
      extra_data->selector_list_ =
          std::make_unique<LynxCSSSelectorList>(std::move(nested_list));
    }
    s.SetExtraData(std::move(extra_data));
  } else {
    s.SetValue(arr->get(2).StdString());
  }
}

lepus_value EncodeSelectorToLepus(const LynxCSSSelector& s) {
  auto arr = lepus::CArray::Create();

  uint32_t bit = 0;
  bit |= static_cast<uint32_t>(s.Relation());
  bit |= static_cast<uint32_t>(s.Match()) << 4;
  bit |= static_cast<uint32_t>(s.GetPseudoType()) << 8;
  bit |= static_cast<uint32_t>(s.IsLastInSelectorList() ? 1 : 0) << 16;
  bit |= static_cast<uint32_t>(s.IsLastInTagHistory() ? 1 : 0) << 17;
  bit |= static_cast<uint32_t>(s.HasExtraData() ? 1 : 0) << 18;
  bit |= static_cast<uint32_t>(s.IsTagImplicit() ? 1 : 0) << 19;

  arr->emplace_back(bit);
  arr->emplace_back(s.Specificity());
  if (const LynxCSSSelectorExtraData* extra_data = s.ExtraData()) {
    auto extra_arr = lepus::CArray::Create();
    extra_arr->emplace_back(extra_data->value_);
    extra_arr->emplace_back(static_cast<uint32_t>(extra_data->match_type_));

    {
      auto bits = lepus::CArray::Create();
      if (extra_data->match_type_ ==
          LynxCSSSelectorExtraData::MatchType::kNth) {
        bits->emplace_back(extra_data->NthAValue());
        bits->emplace_back(extra_data->NthBValue());
      } else if (extra_data->match_type_ ==
                 LynxCSSSelectorExtraData::MatchType::kAttr) {
        bits->emplace_back(
            static_cast<uint32_t>(extra_data->bits_.attr_.attribute_match_));
        bits->emplace_back(
            extra_data->bits_.attr_.is_case_sensitive_attribute_);
      } else if (extra_data->match_type_ ==
                 LynxCSSSelectorExtraData::MatchType::kHas) {
        bits->emplace_back(extra_data->bits_.has_.contains_pseudo_);
        bits->emplace_back(
            extra_data->bits_.has_.contains_complex_logical_combinations_);
      }
      extra_arr->emplace_back(std::move(bits));
    }

    extra_arr->emplace_back(extra_data->attribute_);
    extra_arr->emplace_back(extra_data->argument_);
    if (s.SelectorList()) {
      extra_arr->emplace_back(EncodeSelectorListToLepus(*s.SelectorList()));
    } else {
      extra_arr->emplace_back(false);
    }

    arr->emplace_back(std::move(extra_arr));
  } else {
    arr->emplace_back(s.Value());
  }

  return lepus_value(std::move(arr));
}

LynxCSSSelectorList DecodeSelectorListFromLepus(const lepus_value& value) {
  if (!value.IsArray()) {
    return {};
  }
  const auto& selector_list_arr = value.Array();
  const size_t flattened_size = selector_list_arr->size();
  if (flattened_size == 0) {
    return {};
  }
  auto selector_array = std::make_unique<LynxCSSSelector[]>(flattened_size);
  for (size_t i = 0; i < flattened_size; ++i) {
    DecodeSelectorFromLepus(selector_array[i], selector_list_arr->get(i));
  }
  return LynxCSSSelectorList::FromDecoded(std::move(selector_array),
                                          flattened_size);
}

lepus_value EncodeSelectorListToLepus(
    const LynxCSSSelectorList& selector_list) {
  return EncodeSelectorListToLepus(selector_list.First());
}

lepus_value EncodeSelectorListToLepus(const LynxCSSSelector* first) {
  auto selector_list_arr = lepus::CArray::Create();
  const LynxCSSSelector* current = first;
  while (current) {
    selector_list_arr->emplace_back(EncodeSelectorToLepus(*current));
    if (current->IsLastInTagHistory() && current->IsLastInSelectorList()) {
      break;
    }
    ++current;
  }
  return lepus_value(std::move(selector_list_arr));
}

}  // namespace css
}  // namespace lynx
