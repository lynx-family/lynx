// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FIBER_COMPOSE_VIEW_H_
#define CORE_RENDERER_DOM_FIBER_COMPOSE_VIEW_H_

#include <optional>
#include <utility>

#include "core/renderer/dom/element.h"

namespace lynx {
namespace tasm {

// Engine-thread entry point for isolated FLR view trees. Only the producer
// knows modifier order. One Box describes one resolved physical boundary in
// layout units, with physical edges and an auto size for each omitted axis.
class ComposeView final {
 public:
  struct Box {
    std::optional<float> width;
    std::optional<float> height;
    float left{0};
    float top{0};
    float right{0};
    float bottom{0};
    // A modifier frame passes its minimum constraints to its content.
    bool propagate_min_constraints{false};
  };

  static std::optional<ComposeView> Create(ElementManager* manager,
                                           const Box& box);

  // Replace the full box. Invalid input leaves the previous layout intact.
  bool Update(const Box& box);
  bool InsertBefore(const ComposeView& child, const ComposeView* before);
  bool Remove(const ComposeView& child);

  // Publish layout results into the isolated root's Fragment tree. Returns
  // false for a clean root or a child whose constraints come from its parent.
  bool Layout();

  const Element& element() const { return *element_; }

 private:
  explicit ComposeView(fml::RefPtr<Element> element)
      : element_(std::move(element)) {}
  void CommitBox(const Box& box);

  fml::RefPtr<Element> element_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FIBER_COMPOSE_VIEW_H_
