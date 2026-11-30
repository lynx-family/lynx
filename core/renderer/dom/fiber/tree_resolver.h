// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FIBER_TREE_RESOLVER_H_
#define CORE_RENDERER_DOM_FIBER_TREE_RESOLVER_H_

#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <utility>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/value/base_string.h"
#include "base/include/value/table.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/fiber/generated_elements_result.h"

namespace lynx {
namespace tasm {

class ElementManager;
class CSSStyleSheetManager;

class TreeResolver {
 public:
  // Representing depth levels of cloning operations.
  enum class CloningDepth {
    kSingle = 0,     // Clone only the current element.
    kTemplateScope,  // Clone the current template scope.
    kTree,           // Clone the entire subtree.
  };

  static constexpr uint32_t kWorkUnitSize = 16;
  static constexpr uint32_t kLocalQueueSizeInMainThread = 32;
  static constexpr uint32_t kLocalQueueSizeInWorker = 0;

  static void NotifyNodeInserted(Element* insertion_point, Element* node);
  static void NotifyNodeRemoved(Element* insertion_point, Element* node);

  static void AttachChildToTargetParentForWrapper(Element* parent,
                                                  Element* child,
                                                  Element* ref_node);
  static void AttachChildToTargetContainerRecursive(Element* parent,
                                                    Element* child,
                                                    Element* wrapper);

  /**
   *  find the Real parent for a wrapper parent
   * @param parent the parent in the Element tree
   * @param child  current child node
   * @param ref the ref node to be inserted before, null means to append to the
   * end
   * @return return the real parent and the index in LayoutNode tree
   */
  static std::pair<Element*, int> FindParentForChildForWrapper(Element* parent,
                                                               Element* child,
                                                               Element* ref);
  static int GetLayoutIndexForChildForWrapper(Element* parent, Element* child);

  static size_t GetLayoutChildrenCountForWrapper(Element* node);

  static void RemoveFromParentForWrapperChild(Element* parent, Element* child);

  static Element* FindFirstChildOrSiblingAsRefNode(Element* ref);

  static void RemoveChildRecursively(Element* parent, Element* child);

  static Element* FindTheRealParent(Element* node);

  static fml::RefPtr<lepus::Dictionary> GetTemplateParts(
      const fml::RefPtr<Element>& template_element);

  static bool IsTemplateEventAttribute(const base::String& key);
  static bool IsTemplateGestureAttribute(const base::String& key);

  // Apply template dynamic/spread attributes on top of the static attributes
  // initialized by FromElementInfo. The overload with previous slots rebuilds
  // template attributes after clearing keys that used to come from spread
  // slots.
  static void ApplyTemplateAttributesToElement(
      Element* element, const lepus::Value& attribute_slots);
  static void ApplyTemplateAttributesToElement(
      Element* element, const lepus::Value& previous_attribute_slots,
      const lepus::Value& attribute_slots,
      std::optional<uint32_t> updated_slot_index = std::nullopt);
  static void ApplyTemplateNonEventAttributesToElement(
      Element* element, const lepus::Value& attribute_slots);
  static void ApplyTemplateNonEventAttributesToElement(
      Element* element, const lepus::Value& previous_attribute_slots,
      const lepus::Value& attribute_slots);
  static void ApplyTemplateEventAttributesToElement(
      Element* element, const lepus::Value& attribute_slots);
  static void ApplyStaticTemplateEventAttributesToElement(Element* element);

  // Construct element tree according to the element-template info.
  static base::Vector<fml::RefPtr<Element>> FromTemplateInfo(
      const ElementTemplateInfo& info);

  // Construct the detached single-root tree used by the new Element Template
  // create path. Slot target tables are returned together with the root in one
  // aggregate result so async workers do not mutate the logical owner directly.
  // When initial_attribute_slots is provided, non-event attribute slots are
  // applied as part of preparation.
  static GeneratedElementsResult GenerateElementsFromTemplateInfo(
      const ElementTemplateInfo& info,
      const lepus::Value* initial_attribute_slots = nullptr);

  // Attach a detached compiled Element Template subtree to manager in a single
  // traversal, propagating CSS scope, element manager bindings, JS event
  // listeners, and parent component unique IDs together.
  static void InitCompiledElementTree(
      Element* element, int64_t pid, ElementManager* manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager,
      int32_t inherited_css_id);

  static void InitElementTree(
      fml::RefPtr<Element>& elements, int64_t pid, ElementManager* manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager);

  static lepus::Value InitElementTree(
      base::Vector<fml::RefPtr<Element>>&& elements, int64_t pid,
      ElementManager* manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager);

  // Clone the elements and attach it to the current page's element manager
  // recursively.
  static fml::RefPtr<Element> CloneElements(
      const fml::RefPtr<Element>& root,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager,
      bool clone_resolved_props, CloningDepth cloning_depth);

  // Clone the elements recursively but not yet attached to the current page's
  // element manager. The cloned element needs to be attached to an element
  // manager before it can be used.
  static fml::RefPtr<Element> CloneElementRecursively(
      const Element* element, bool clone_resolved_props);

  static void AttachRootToElementManager(
      const fml::RefPtr<Element>& root, ElementManager* element_manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager,
      bool keep_element_id);

  static void AttachToElementManagerRecursively(
      Element& element, ElementManager* manager,
      const std::shared_ptr<CSSStyleSheetManager>& style_manager,
      bool keep_element_id);

  static void TraverseDom(Element* root, uint32_t work_unit_size);

 protected:
  static void GetPartsRecursively(const fml::RefPtr<Element>& root,
                                  fml::RefPtr<lepus::Dictionary>& parts_map);

  // Construct element according to the element info.
  static fml::RefPtr<Element> FromElementInfo(int64_t parent_component_id,
                                              const ElementInfo& info);
  static fml::RefPtr<Element> FromElementInfo(
      int64_t parent_component_id, const ElementInfo& info,
      GeneratedElementsResult* generated);

 private:
  static std::list<ParallelFlushReturn> StyleTrees(
      std::list<Element*>& discovered, uint32_t work_unit_size);

  static void DistributeStyleTreesTask(std::list<Element*> discovered,
                                       uint32_t work_unit_size);

  static void DistributeOneChunkStyleTreesTask(std::list<Element*> discovered,
                                               uint32_t work_unit_size);
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FIBER_TREE_RESOLVER_H_
