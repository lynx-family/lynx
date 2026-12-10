// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_CSS_NG_SELECTOR_LYNX_CSS_SELECTOR_CODEC_H_
#define CORE_RENDERER_CSS_NG_SELECTOR_LYNX_CSS_SELECTOR_CODEC_H_

#include "base/include/value/base_value.h"
#include "style/selector/lynx_css_selector.h"
#include "style/selector/lynx_css_selector_list.h"

namespace lynx {
namespace css {

// Core-side Lepus serialization/deserialization for LynxCSSSelector and
// LynxCSSSelectorList, preserving the existing template binary Lepus array
// wire format while keeping LynxStyle itself free of Lepus dependencies.
void DecodeSelectorFromLepus(LynxCSSSelector& selector,
                             const lepus_value& value);

lepus_value EncodeSelectorToLepus(const LynxCSSSelector& selector);

LynxCSSSelectorList DecodeSelectorListFromLepus(const lepus_value& value);

lepus_value EncodeSelectorListToLepus(const LynxCSSSelectorList& selector_list);

lepus_value EncodeSelectorListToLepus(const LynxCSSSelector* first);

}  // namespace css
}  // namespace lynx

#endif  // CORE_RENDERER_CSS_NG_SELECTOR_LYNX_CSS_SELECTOR_CODEC_H_
