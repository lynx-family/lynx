// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FIBER_ELEMENT_SIMPLE_STYLE_H_
#define CORE_RENDERER_DOM_FIBER_ELEMENT_SIMPLE_STYLE_H_

#include <memory>
#include <optional>

#include "base/include/auto_create_optional.h"
#include "core/renderer/simple_styling/simple_style_node.h"
#include "core/renderer/simple_styling/style_object.h"
#include "core/renderer/starlight/style/css_type.h"

namespace lynx::tasm {

class Element;

// Dynamic style objects bind to this stable address, not to the DOM node.
class ElementSimpleStyle final : public style::SimpleStyleNode {
 public:
  explicit ElementSimpleStyle(Element& element);
  void Resolve();
  void CloneCommittedTo(ElementSimpleStyle& target,
                        bool clone_resolved_props) const;
  void SetStyleObjects(
      std::unique_ptr<style::StyleObject*, style::StyleObjectArrayDeleter>
          object_list) override;

  void UpdateSimpleStyles(const tasm::StyleMap& style_map) override;
  void UpdateSimpleStyles(tasm::StyleMap&& style_map) override;
  void UpdateStaticAndDynamicSimpleStyles(
      tasm::StyleMap&& style_map, tasm::StyleMap&& dynamic_style_map) override;
  void UpdateDynamicSimpleStyles(tasm::StyleMap&& style_map) override;
  void ResetSimpleStyle(const tasm::CSSPropertyID id,
                        const tasm::CSSValue& value) override;
  void ResetSimpleStyle(const tasm::CSSPropertyID id) override;

  void ReplaceDynamicSimpleStyles(
      style::DynamicStyleObjectRef new_style_object);
  void AddDynamicSimpleStyles(tasm::StyleMap&& new_styles);
  void RemoveDynamicSimpleStyleKV(tasm::CSSPropertyID id);
  void AddDynamicSimpleStyleKV(tasm::CSSPropertyID id, tasm::CSSValue&& value);

 private:
  void ApplySimpleStyleWithoutTail(const tasm::CSSPropertyID id,
                                   const tasm::CSSValue& value);
  void RecordSimpleStyleDirection(const tasm::CSSValue& value);
  void CommitSimpleStyleDirection();
  void ApplySimpleStylesWithoutTail(const tasm::StyleMap& style_map);
  void ApplyDynamicSimpleStylesWithoutTail();
  void MarkSimpleStyleDirty(uint32_t dirty_bits);

  void FinalizeSimpleStyleUpdate();
  Element& element_;
  std::optional<starlight::DirectionType> simple_style_direction_;
  base::auto_create_optional<StyleMap> parsed_dynamic_styles_map_;
  std::unique_ptr<style::StyleObject*, style::StyleObjectArrayDeleter>
      style_objects_{nullptr};
  std::unique_ptr<style::StyleObject*, style::StyleObjectArrayDeleter>
      last_style_objects_{nullptr};
  style::DynamicStyleObjectRef dynamic_simple_object_{nullptr};
};

}  // namespace lynx::tasm
#endif  // CORE_RENDERER_DOM_FIBER_ELEMENT_SIMPLE_STYLE_H_
