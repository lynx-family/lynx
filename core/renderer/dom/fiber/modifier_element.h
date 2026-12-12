// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FIBER_MODIFIER_ELEMENT_H_
#define CORE_RENDERER_DOM_FIBER_MODIFIER_ELEMENT_H_

#include <memory>

#include "core/renderer/dom/element.h"

namespace lynx {
namespace tasm {

class ElementManager;

// A physical box boundary introduced by a Compose Modifier. It participates in
// the normal Fiber child tree and uses view rendering in Fragment Layer mode.
class ModifierElement : public Element {
 public:
  explicit ModifierElement(ElementManager* manager);
  ~ModifierElement() override = default;

  bool is_modifier() const override { return true; }
  bool is_view() const override { return true; }
  void SetupFragmentBehavior(Fragment* fragment) override;
  void AttachToElementManager(
      ElementManager* manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager,
      bool keep_element_id) override;

  fml::RefPtr<Element> CloneElement(bool clone_resolved_props) const override {
    return WithSimpleStyle<ModifierElement>::Clone(*this, clone_resolved_props);
  }

 private:
  friend class WithSimpleStyle<ModifierElement>;
  void OnNodeAdded(Element* child) override;

  ModifierElement(const ModifierElement& element, bool clone_resolved_props)
      : Element(element, clone_resolved_props) {}
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FIBER_MODIFIER_ELEMENT_H_
